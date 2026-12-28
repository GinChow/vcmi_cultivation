/*
 * MapLayerCompositor.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "GpuResources.h"
#include "MapLayerCompositor.h"

#include "SDL_Extensions.h"
#include "Canvas.h"
#include "GameEngine.h"
#include "render/IRenderHandler.h"

#include "lib/CConfigHandler.h"
#include "lib/filesystem/Filesystem.h"

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

namespace
{

/// 片元着色器（MSL）。输入结构必须与 SDL gpu 渲染器内置的贴图顶点着色器对齐：
/// 颜色在 [[user(locn0)]]、纹理坐标在 [[user(locn1)]]。texture(0) 是 SDL 自己绑定的主纹理
/// （即地面层，这里不用它，因为它的采样器不能环绕取样），本类额外绑定的纹理从 texture(1) 起。
///
/// 纹理坐标 uv 指向地图缓存。缓存按图块环形存放，所以任何偏移后的坐标都先取模（wrapUV）再取样，
/// 就能越过环形接缝取到屏幕上相邻的图块。
///
/// 取样预算（每个水面像素）：全分辨率纹理约 15 次，其余在 1/8、1/16 遮罩小图、离岸距离图和 256×256 噪声图上，
/// 这些小纹理几乎都落在缓存里。不在水面、附近也没有摇摆物件的像素只取 6 次（地面、水面遮罩、物件、覆盖、风场遮罩两次）；
/// 树冠附近的像素为倒推摇摆来源再多取约 6 次风场遮罩。
/// 光影（2026-11-17）每个像素再取 3 次：起伏层、1/4 光照图（长投影由预处理着色器算好）、雾云场；
/// 有雾或云的地方另取噪声 2~8 次。
/// 昼夜与天气（2026-11-18）每个像素再取 5 次：地形场的天气通道 1 次、大块云影 3 次、阵雨 1 次（都是小纹理）；
/// 热浪、瘴气、熔岩处另取噪声 1~3 次。局部光不取样，是 uniform 里最多 32 盏灯的循环（照不到的灯第一步就跳过）。
const char * const waterShaderSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 cache;     // xy：缓存纹理像素尺寸；zw：槽位数（图块）
	float4 world;     // xy：可见窗口左上角图块的地图坐标；zw：该图块所在槽位
	float4 misc;      // x：时间（秒）；y：特效强度，0 为关闭；zw：离岸距离图尺寸（图块）
	float4 sun;       // xyz：指向太阳的方向（屏幕坐标：x 右、y 上、z 朝镜头）；w：按法线重新打光的强度
	float4 sunColor;  // rgb：阳光颜色；w：边缘光强度
	float4 shade;     // rgb：背阴处的色调；w：长投影的浓度
	float4 camera;    // xy：屏幕中心的地图坐标；z：云层的视差系数；w：云层的高度（图块）
	float4 atmos;     // x：雾的浓度；y：云海的浓度；z：这一帧之后后处理统一色调的强度（不经后处理时为 0）；w：修仙建筑保色的程度
	float4 shadowDir; // xy：离地 1 个图块的点，影子在屏幕上落出多远（图块）
	float4 grade;     // rgb：整幅画面的时段色调
	float4 terrain;   // x：地表材质强度（缩得太小时为 0）；y：一格材质铺多少图块；zw：地形场尺寸（图块）
	float4 atlas;     // xy：材质图集像素尺寸；z：一格多少像素；w：每格四周环绕边的宽度（像素）
	float4 cellMean[80]; // 材质图集每格的平均颜色（rgb）与平均高度（a），按 组 × 4 + 子材质 排（组 8、9、12~19 是特殊地面，组 10、11 是海面，不用）；个数与 MapLayerCompositor::materialSets × materialsPerSet 一致
	float4 night;     // x：天黑的程度；y：局部光显出来多少；z：夜里颜色褪掉多少；w：沙地热浪的强度
	float4 weather;   // x：大块云影的浓度；y：阵雨开关（0 或 1）
	float4 lightInfo; // x：这一帧有几盏局部光；y：有几对蹄印
	float4 lightPos[32];   // 局部光：xy 地面位置（地图坐标），z 照多远（图块），w 离地多高（图块）
	float4 lightColor[32]; // rgb 颜色乘强度（已含闪动），w 夜里空气中辉光的多少
	float4 lightGrid;      // 局部光分格：xy 第一格左上角的地图坐标，zw 一格多大（图块）
	uint4 lightCells[64];  // 16 × 16 格，每格一个 32 位掩码：第 i 位为 1 表示第 i 盏灯照得到这一格
	float4 printBox;       // 蹄印的外接矩形（地图坐标，已留出蹄印的大小）：左、上、右、下
	float4 prints[64];     // 蹄印：xy 一对蹄印的中点（地图坐标），z 走的方向（弧度），w 浓淡 + 2 × 地面（0 沙地、1 雪地）
	float4 river;          // 留白勾水纹的河：x 河道坐标场每图块几个纹素（0 为没有河）；y 河带一周期多少图块；z 河带上下边离中线多少图块；w 坐标场 R 通道 0、255 对应的离中线距离（图块）
	float4 riverTex;       // xy：河道纹理像素尺寸；zw：其中坐标场的纹素数
	float4 riverStrip;     // 河带在河道纹理里的位置：xy 左上角（像素，不含环绕列），zw 宽高（像素）
	float4 riverFlow;      // 河水流动：x 水纹顺流走过多少图块（已按一周期取模）；y 水纹层在河道纹理里的上边（像素，左边同河带）；z 流速（图块/秒，0 为没有水纹层）；
	                       // w 坐标场第二层（最近的另一条河）在河道纹理里的左边（像素，上边为 0），0 为没有第二层
	float4 guard;          // 野怪的警戒圈：xy 野怪那一格左上角的地图坐标；z 3×3 里染哪些格（第 (dy + 1) × 3 + (dx + 1) 位）；w 浓淡，0 为不画
	float4 parallax;       // 立牌透视（2026-12-22）：x 俯仰 t（0 为不透视）；y 地图视图半高 H（图块）；z 地面纵向压扁 s；w 物件四层是不是屏幕空间的（1 是）
	float4 parallaxCenter; // xy：镜头，即地图视图正中的地图坐标
	float4 objectMap;      // 物件四层是屏幕空间时：xy 左上角在缓存窗口坐标里的位置（图块，相对 world.xy）；zw 横竖各盖多少图块
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

// 缓存按图块环形存放，只装着可见窗口那一片：窗口最上一行的上方紧挨着的是窗口最下一行，不是地图上真正的上一行。
// 所以往旁边取样不能简单地环绕（那样屏幕顶部的倒影会取到屏幕底部的物件，2026-11-17 用户发现），
// 而要先换算成“窗口内的位置”（以图块为单位，0 为窗口左上角），越界的夹在窗口边上，再换算回缓存坐标
static inline float2 windowPosition(float2 uv, float2 slots, float2 slotOrigin)
{
	return fmod(uv * slots - slotOrigin + slots, slots);
}

static inline float2 windowToUV(float2 position, float2 slots, float2 slotOrigin)
{
	float2 clamped = clamp(position, float2(0.001), slots - 0.001);
	float2 uv = (clamped + slotOrigin) / slots;
	return uv - floor(uv);
}

// 立牌透视（2026-12-22，见 MapParallax.h）：地面上一点的窗口坐标 → 物件四层的坐标。
// 物件四层是屏幕空间时按透视投到屏幕上；否则它们与地面同一排布，原样返回
static inline float2 groundToObject(float2 rel, constant Params & P)
{
	if(P.parallax.w < 0.5)
		return rel;
	float2 q = P.world.xy + rel - P.parallaxCenter.xy;
	float k = 1.0 / (1.0 - P.parallax.x * P.parallax.z * q.y / P.parallax.y);
	return P.parallaxCenter.xy + float2(k * q.x, k * P.parallax.z * q.y) - P.world.xy - P.objectMap.xy;
}

// 倒影在物件四层里的取样点。q 是按地面算出的镜像点、axis 是镜面（岸）所在的行、rel 是这一点，都是窗口坐标。
// 物件四层是屏幕空间时，立着的物件在屏幕上按 k 竖着放、地面按 k·s 压扁，所以改在屏幕上按岸线翻转：
// 岸线投到屏幕上，这一点在它下方多远，镜像点就在它上方多远（再加上按地面算的水波错动）
static inline float2 mirrorToObject(float2 q, float2 rel, float axis, constant Params & P)
{
	if(P.parallax.w < 0.5)
		return q;
	float2 shore = groundToObject(float2(q.x, axis), P);
	float2 here = groundToObject(float2(q.x, rel.y), P);
	return float2(shore.x, 2.0 * shore.y - here.y + (q.y - (2.0 * axis - rel.y)));
}

// ---- 风场摇摆（2026-11-17） ----
// 树、灌木、花草画在单独的摇摆层，定格在第 0 帧；风场遮罩与它逐像素对齐：
//   R：弯曲权重（树根 0、树梢最大），G：叶片抖动，B：摇摆物件的覆盖度，三者都已按覆盖度预乘；
//   A：这一点最上面盖着不摇摆物件（英雄、山、建筑）的程度，用来在合成时排前后。
// 每个摇摆像素被吹离原位 D × 权重，D 是这一点的风（权重为 1 处的位移）。合成时倒推“哪个像素被吹到了这里”。

// 树梢在满权重、阵风最强时被吹开的距离（图块）：约 4 个原版像素。来回摆的幅度约为它的一半，
// 原版逐帧晃动只有 1 个像素，看上去生硬（2026-11-17 用户反馈）
constant float windAmplitude = 0.13;
// 叶片抖动：叶簇的位移（图块，约 0.6 个 3 倍像素）与随抖动闪亮的幅度；VCMI_MAP_TUNE 可临时改写来对照。
// 抖动是一张随位置变相位的位移场，它在空间上的变化率（位移梯度）必须远小于 1，否则相邻像素往相反方向挪、
// 画面被折叠成水波纹，放大后叶子糊成一团（2026-12-09 用户反馈“放大看全部糊在一起”）。
// 原来幅度 0.014、相位取细噪声 ×18，梯度 p95 约 1.7；12-09 改成相位取粗噪声一周、每图块 0.25，幅度 0.006，梯度 p95 约 0.09。
// 2026-12-10 用户嫌“还是整棵树都在晃”（细颤只有 0.24 个 3 倍像素，看不见；看得见的整体弯曲、叶簇摆动都是整冠同相），
// 选甲3细：细颤幅度 0.03、相位每图块 0.45（叶团约 1/8～1/4 图块）、放慢到 0.4 倍，叶团各自轻摇；树木参数图的整体弯曲另压到 0.23 倍
// （wind_masks.TREE_BEND），叶簇摆动降到 0.015。离线位移梯度 p99 约 0.42、最大约 0.89（秋林、棕榈），实机放大无折叠
constant float leafFlutter = 0.03;
constant float leafShimmer = 0.05;
constant float leafPhaseScale = 0.45; // 相位噪声的取样尺度：每图块 0.45 → 叶团约八分之一到四分之一个图块各自同相
// 叶片细颤的快慢（倍数，乘在横 9、竖 7 弧度/秒上）：2026-12-10 用户嫌“还是整棵树都在晃”，要叶团各自摆得看得见，
// 细颤幅度加大后若仍按原速就成了抖，放慢成一团团叶子轻摇（VCMI_MAP_TUNE 的 leafFlutterRate 可临时改）
constant float leafFlutterRate = 0.4;
// 叶簇摆动（2026-12-09 用户：整棵树同一幅度摇曳很假）：树叶在整体弯曲之外再摆的幅度（图块，约 4 个 3 倍像素）
// 与相位取样尺度（每图块 0.065 → 一个树冠大致一个相位，相邻的树错开）。只乘风场遮罩 G（树冠，越往梢越大）；
// 树木参数图把整体弯曲压到 0.6 倍（wind_masks.TREE_BEND），树干只随它小幅弯，摆动的大头在树冠。
// 位移梯度：相位 0.045×2π×0.065×噪声梯度 p95 9.4 ≈ 0.17，加上 G 在枝干边上陡变约 0.4，都远小于 1，不折叠画面。
// 2026-12-10 甲3细：整冠同相的这一项看着像整棵在晃，降到 0.015（原 0.045），树木整体弯曲也压到 0.23 倍，摆动的大头让给叶团细颤
constant float leafSway = 0.015;
constant float leafSwayScale = 0.065;

struct WindSample
{
	float2 bend;    // 权重为 1 处的位移（图块，窗口坐标方向）
	float strength; // 这一点的风力 0~1
};

// 风从西偏北吹来（屏幕上往右、略往下）。三层叠加：
//   1. 阵风：一张低频噪声沿风向推进，阵风扫过时风力大，林梢一片接一片地被压弯；
//   2. 摆动：每棵树按固有频率来回摆，相位随地图位置缓慢变化，相邻的树大致同步又不完全齐整；
//   3. 叶片抖动：在调用处按遮罩的 G 加上，只抖树叶不抖树干。
// 噪声都按地图坐标取样，滚动画面时风不会跟着屏幕走
static inline WindSample windAt(float2 world, float t, texture2d<float> noiseTex, sampler noiseSmp)
{
	const float2 windDir = float2(0.94, 0.34);
	float gust = noiseTex.sample(noiseSmp, (world - windDir * (t * 1.3)) * 0.045).r;
	gust = smoothstep(0.25, 0.85, gust);
	float strength = 0.3 + 0.7 * gust;

	// 相位约每两三个图块转一圈：同一树冠里几乎同相（否则树冠像果冻一样扭），隔几棵树就明显错开
	float phase = noiseTex.sample(noiseSmp, world * 0.05 + float2(0.37, 0.61)).g * 6.283;
	float swing = sin(t * 2.5 + phase) * 0.7 + sin(t * 4.1 + phase * 1.7) * 0.3;

	// 平均偏向下风、再来回摆（略过竖直位置）：风越大压得越弯、摆得也越开。
	// 俯视斜角下前后方向的摆动在屏幕上压扁成一小段竖直位移
	float bend = strength * (0.45 + 0.55 * swing);
	WindSample result;
	result.bend = float2(windDir.x, windDir.y * 0.4) * bend * windAmplitude;
	result.strength = strength;
	return result;
}

// 风场遮罩一点的弯曲权重（还原预乘）
static inline float windWeight(float4 m)
{
	return m.r / max(m.b, 0.02);
}

// ---- 光影（2026-11-17）：长投影、2D 打光、流动的雾、山腰云海 ----
// 起伏层与物件层逐像素对齐，记着最上面那件物件表面的法线（RG）和离地高度（B，预乘 alpha），
// 由地形模组 tools/relief.py 从立绘推出（法线来自单目法线估计模型，高度来自“地面线”）。
// 没有起伏图的物件（原版的城镇、英雄……）在起伏层上 RGB 为 0：当成平地，不重新打光、不投长影。

constant float reliefHeightRange = 4.0;                    // 起伏层 B = 1 对应离地 4 个图块，与 tools/relief.py 一致
constant float3 groundNormal = float3(0.0, 0.399, 0.917);   // 平地的法线：大地图约是 66° 俯视，平地朝上偏向屏幕上方（与法线模型在山脚平地处的估计一致）

struct Relief
{
	float3 normal; // 屏幕坐标：x 右、y 上、z 朝镜头
	float height;  // 离地高度（图块），已按覆盖度淡出
	float known;   // 1 为有起伏图的物件，0 为平地或没有起伏图的物件
};

static inline Relief decodeRelief(float4 r)
{
	Relief result;
	float3 enc = r.rgb / max(r.a, 0.001);
	result.known = r.a > 0.02 ? smoothstep(0.08, 0.25, enc.r + enc.g) : 0.0;
	float2 nxy = enc.rg * 2.0 - 1.0;
	float3 n = float3(nxy, sqrt(saturate(1.0 - dot(nxy, nxy))));
	result.normal = normalize(mix(groundNormal, n, result.known));
	result.height = enc.b * reliefHeightRange * result.known * saturate(r.a * 1.5);
	return result;
}

// 修仙建筑记号（2026-11-18）：模组给按修仙设定重绘的建筑配一张起伏图，R、G 存 (10, 0)/255、A 为覆盖度——
// R+G 不到 0.08，按“没有法线”处理（不按法线重新打光）；雾、云、明暗按下面的 building* 另算（2026-11-19）；
// B 是离地高度（按地面线量，建筑另加 buildingHeightFloor 底数；资源与宝物也带记号，B 为 0）：只给雾、云海、云影和墙脚压暗用，
// 长投影着色器跳过带记号的像素（建筑的影子是烘好的固定投影），记号本身不看 B。
// 真实法线不会落在 R≈0.04、G≈0 这一角（那是长度超过 1 的法线），所以这个组合只当记号用。
// 压在建筑前面、没有起伏图的物件（英雄、宝物）按清零剪影画进起伏层，会把这里的 RGB 乘掉，记号也就跟着消失
static inline float vividMark(float4 r)
{
	if(r.a < 0.02)
		return 0.0;
	float3 enc = r.rgb / r.a;
	return smoothstep(0.015, 0.028, enc.r) * (1.0 - smoothstep(0.06, 0.09, enc.r))
		* (1.0 - smoothstep(0.015, 0.03, enc.g)) * saturate(r.a * 1.5);
}

// 后处理“统一色调”（postShaderSource 第 2 步）的反变换：先在这里把建筑的颜色往反方向推，经过后处理正好回到原色，
// 工笔重彩不被收艳、压墨青、抬黑位罩灰（2026-11-18 用户反馈）。三小步倒着来：纸墨范围 → 冷暖 → 收艳。
// 常量必须与后处理着色器一致；收艳的力度取决于“收之前”的饱和度，用推回去的结果再算一遍
static inline float3 undoPostGrade(float3 y, float g, float night)
{
	const float3 lumW = float3(0.299, 0.587, 0.114);
	float3 inkFloor = float3(0.05, 0.05, 0.06) * (1.0 - 0.6 * night);
	const float3 paperTop = float3(0.97, 0.95, 0.905);
	float3 x = (y - g * inkFloor) / ((1.0 - g) + g * (paperTop - inkFloor));
	float lum = dot(x, lumW);
	float3 tint = mix(float3(0.95, 0.975, 1.02), float3(1.025, 1.0, 0.95), smoothstep(0.12, 0.7, lum));
	x /= mix(float3(1.0), tint, g);
	lum = dot(x, lumW);
	float3 z = x;
	for(int i = 0; i < 2; ++i)
	{
		float hi = max(z.r, max(z.g, z.b));
		float lo = min(z.r, min(z.g, z.b));
		float sat = (hi - lo) / max(hi, 1e-3);
		float keep = 1.0 - g * (0.08 + 0.30 * smoothstep(0.35, 0.9, sat));
		z = lum + (x - lum) / keep;
	}
	return saturate(z);
}

// ---- 修仙建筑融进场景（2026-11-19）----
// 用户嫌建筑像贴上去的：原来建筑整个跳过打光、雾、云，雾和云影飘到建筑轮廓就断，像在场景里挖了个洞；
// 地上的影子朝左（光从右来），朝左的墙却一样亮；墙脚直接切在草上。建筑没有逐像素法线，这里按剪影和地面线估。
// 第一版（只加雾云、侧光 0.16、墙脚 0.16）用户嫌不明显：最大的差别是建筑本身比周围亮一倍（白寺庙台基 0.69，周围 0.34）、
// 树冠饱和度是周围的 2～5 倍、没有深色，第一版没动这些。第二版加“明度匹配”（matchBuildingTone）并加大各项；
// 第二版雾 0.85、云海 0.75、饱和度 0.75，再加上后处理收艳全量作用，神像褪成旧照片、白亭灰成一片，第三版往回收。
// 2026-12-05 用户嫌建筑和地形、山树色调太近、抓不住重点（h3_art_design/map-readability-2026-12-05 的 A/B 对比）：
// 雾 0.75→0.3、云海 0.65→0.25、云影另加 buildingCloudShade，饱和度 0.85→1、暗部压深 0.3→0.45，后处理调色不再罩建筑（vividStrength 1）。
// “像贴上去”靠下面的侧光、墙脚、接触阴影和导出时烘的投影解决，不再靠雾云把建筑埋进环境。
// 同日定 H3 色系（见下面 groundTone）后雾、云海、云影都不再落到建筑上：深绿地面上浅色建筑要整块跳出来
constant float buildingFog = 0.0;        // 贴地的雾落到建筑上的比例：雾云只是气氛，可交互的建筑不能被埋掉
constant float buildingCloud = 0.0;      // 山腰云海盖到建筑上的比例
constant float buildingSideLight = 0.3;  // 朝太阳一侧提亮、背阴一侧压暗的幅度（太阳在正东、正西时最大）
constant float buildingFootShade = 0.3;  // 墙脚压暗：离地 0 处压这么多，往上 buildingFootHeight 个图块淡出
// 墙脚映上地面的颜色（草地偏绿、雪地偏白）。2026-12-07 用户问“建筑底部为什么发绿”后关掉（原 0.35）：12-05 地面调成饱和深绿后，
// 地面色 ÷ 亮度夹到 0.75～1.25，墙脚每点被推绿约 9%，白墙、白台基一圈薄荷绿。实机只关这一项绿就没了，墙脚压暗（上面）保留、建筑仍落地；
// 两项都关墙脚亮一大截又飘起来（h3_art_design/building-inkcolor-2026-12-06 README“建筑底部发绿”）
constant float buildingBounce = 0.0;
constant float buildingFootHeight = 0.6;
// 明度匹配：大地图是淡墨底子，亮部到 0.5～0.7 为止、暗部到 0.15；工笔建筑白墙近 0.9、最暗处 0.25～0.4，
// 整张图里只有它像在棚里打了光。亮部从 buildingKnee 起按 buildingHighlight 压缓，暗部（亮度 0.1 处最多）再压深，
// 饱和度留 buildingSaturation。只改明度结构和艳度，不改色相
constant float buildingKnee = 0.5;
// 2026-12-05 定 H3 色系后地面压成深绿，建筑反过来要比地面亮：亮部不再压（1），暗部只压 20%（原 0.45、0.45）
constant float buildingHighlight = 1.0;     // 亮部从 buildingKnee 起保留多少：1 为不压
constant float buildingShadowDepth = 0.2;   // 亮度 0.1 处压 20%，0.45 以上不压
constant float buildingSaturation = 1.0;  // 2026-12-05 起后处理的统一收艳不再作用到建筑（vividStrength 为 1），这里也不再降
// 建筑起伏图 B 的底数（图块）：导出时（export_mod.BUILDING_HEIGHT_FLOOR）整张加上，资源与宝物的 B 为 0，靠它区分两者。
// 资源与宝物也带修仙记号（保色），但它们是可交互的小物件，照旧不起雾、不加明暗
constant float buildingHeightFloor = 0.1;

// ---- 地面、装饰、建筑分层（2026-12-05）----
// 用户嫌大地图上地形、山树和建筑色调太近，抓不住重点（分析与 A/B 对比见 h3_art_design/map-readability-2026-12-05）。
// 实测地面自己就占了 30～61 的明度跨度，细节密度和建筑一样，山树的明度区间和建筑重叠。做法是“计白当黑”：
// 地面收成一条安静的窄带（纹理、坡面明暗各留一半，斑块只收明度、保住颜色），山树往淡墨灰退一档，建筑落在留白上。
// 这些值都能用环境变量 VCMI_MAP_TUNE 临时改写来做对比（见 tunedShaderSource），1 即 12-05 之前的画面。
// 同日定 H3 色系（见下面 groundTone）时纹理、斑块、缓坡明暗再收一点（原 0.5、0.65、0.5），深绿地面才是安静的一整片
constant float groundDetail = 0.35;      // 地表材质里笔触纹理（草丛、碎石）相对材质平均色的深浅起伏保留多少
constant float groundPatch = 0.5;        // 材质里大小斑块（泥斑、花草斑）和底子的明度差保留多少
constant float groundPatchColor = 1.0;   // 斑块和底子的颜色差（色相、彩度）保留多少：A/B 里连颜色一起收，泥斑全变成草绿、地面像毡子
constant float groundRelief = 0.4;       // 地表缓坡打光的明暗保留多少
constant float decorSaturation = 0.65;   // 山、树等带法线起伏图的装饰物保留多少饱和度：红枫秋叶原是全屏最艳的，朱红该留给建筑和拾取物
constant float decorTone = 0.78;         // 装饰物的明暗起伏保留多少（往 decorToneMid 收）：白顶雪山原是全屏最亮的
constant float decorToneMid = 0.45;
constant float buildingCloudShade = 0.0; // 大块云影、云层投影落到建筑上的比例（定 H3 色系后不再落，原 0.4）

// ---- H3 色系（2026-12-05，用户定稿；实验与 A/B 截图见 h3_art_design/building-cel-2026-12-05，定的是其中 O 版）----
// 用户嫌地形和建筑区分度低，要“参考原版 H3 的色系”：草地压成饱和的深绿窄带（原版 H3 草地 HSV 约 97°、0.61、0.29，
// 12-05 之前是 62°、0.25、0.49），树压成深色，山不动（当晚山又改成浅绛，见 mountainTint）；建筑、资源宝物比地面亮。地面这几项只作用在草地、泥地、灵气草甸和水面
// （见主着色器 h3Share），雪地、沙地等保持原样；草地的压暗 2026-12-11 已取消（见 groundTone），色相、饱和度照旧。都设回 1（groundHueShift、treeTint 设 0）即 12-05 上午的画面
// 2026-12-11 用户定不再压暗（原 0.62）：草地从墨绿回到鲜绿（屏幕 L* 31→46），湖河水面一起变亮。建筑、资源与脚下的 ΔE 基本没掉
// （26.8→26.1），但明度差只剩 8（原 20），改靠色相分开，所以 groundSaturation 不能跟着降（降到 1.5 ΔE 只剩 19.8）。
// 四档对比见 h3_art_design/map-ground-tone-2026-12-11
constant float groundTone = 1.0;         // 地面明度乘数，色相、彩度比例不变
constant float buildingGamma = 0.65;     // 建筑明度做 gamma：小于 1 提亮中间调，纯黑、纯白两头不动
constant float pickupGamma = 0.7;        // 资源与宝物的明度 gamma，同上
constant float groundSaturation = 2.2;   // 地面饱和度乘数（后处理还会统一收艳一截，屏幕上约是原版 H3 的六成）
constant float groundHueShift = 32.0;    // 地面色相往绿推多少度，只推 groundHueFrom 以上到青色以下的（草地），土黄的泥斑、水面不推
// 往绿推的起点（度，HSV，往上 8 度渐入）。12-05 夜用户定 36（原 48）：B 风格建筑在游戏里几乎都是低彩度暖灰褐，96 个设计里
// 31 个和脚下的褐色地面糊在一起（筛查见 h3_art_design/map-contrast-concepts-2026-12-05/out/建筑色差筛查.md）。那片褐色
// 不是泥地图块，是草地材质的“干草三叶草”大斑：色相约 49°，原来正跨在 48° 起点上，只被推了一半成了暗橄榄褐。
// 挪到 36° 后干草斑整片推成偏黄的草绿，比驿站还糊的从 11 个降到 0 个；泥地图块（约 30°）、草地里的秃土斑（约 32°）
// 基本不动，灵气草甸本来就全推。实机 A/B 见同目录 README“泥地调色实机试”（V3 即这一档）
constant float groundHueFrom = 36.0;
// 交界泥边吃多少 H3 色系（2026-12-18）：原版过渡图块的边上画的是泥地，H3 色系按泥地占比加艳，雪地、沼泽、荒地、熔岩、地下四周
// 就都描了一圈约 1 格宽的艳橙锯齿边（实机彩度 28～31，比泥地本身还艳；巡检见 h3_art_design/terrain-inkcolor-2026-12-08 README
// “八种地面实机巡检”）。紧挨真泥地图块的边照常加艳（和泥地块接得上），别处的边乘这个数：1 即原样，0 不加艳
// （12-18 用户看完实机三组对照，和图集四行调色一起定用 0）
constant float transitionDirtGrade = 0.0;
// 土色（2026-12-05 实验，默认值不改画面）：groundHueFrom 以下的暖色（泥地、秃土）按这几项调。
// 试过拉向 H3 那种铁锈红褐（soilPull=1、soilHue=22、soilSaturation=1.6）：按色差算最好，但整片红泥抢眼，没用
constant float soilHue = 30.0;           // 往哪个色相拉（度，HSV）：泥地图块的黄土色相
constant float soilPull = 0.0;           // 拉多少（0 不拉，1 全拉到 soilHue）
constant float soilSaturation = 1.0;     // 饱和度再乘多少（在 groundSaturation 之上）
constant float soilTone = 1.0;           // 明度再乘多少（在 groundTone 之上）
// 树：地面压深后灰白的水墨树丛比地面亮、和建筑抢眼。树、灌木、花丛都带风场、画在摇摆层上，山石没有风场：
// 按这一点有多少来自摇摆层区分，带修仙记号的（有风场的建筑、资源）不算。
// 2026-12-08 用户定“完全不染不压”（treeTone 0.55→1、treeTint 0.6→0）：树林改成勾勒淡彩新画（h3_art_design/terrain-inkcolor-2026-12-08）后，
// 原来的染色把秋林红黄叶、青松全染成同一种橄榄绿，新旧两版看不出区别。关掉后树比草地亮（实测明度中位 39.6 对 28.6）、色差 9.7→17.8；
// 没重画的旧树（棕榈、枯树、乱石地树丛、沼泽树）会显出原来的灰褐。改回 12-05 的 H3 色系树：treeTone 0.55、treeTint 0.6
constant float treeTone = 1.0;           // 树的明度乘数
constant float treeTint = 0.0;           // 往 treeTintHue 染色的程度（保留 HSV 明度）：B 风格的树是灰褐水墨，只放大饱和度变不成绿树
constant float treeTintHue = 90.0;       // 染色色相（度）：原版 H3 的树约 80°，偏黄绿，和 130° 的草地分开
constant float treeTintSaturation = 0.45;
// 山石（2026-12-05 夜，用户定浅绛）：用户嫌山灰白、太亮（原是全屏最亮的东西），要偏青绿或棕红、整体压暗，参考小青绿山水与浅绛山水
// （实测：小青绿的山是低彩度灰绿，Lab 明度中位约 51、彩度 8～12；浅绛是赭石亮面、彩度 20～30，暗部是明度 23 上下的墨绿）。
// 试了青绿、浅绛、上青下赭、棕红四档（h3_art_design/map-contrast-concepts-2026-12-05 README“山石调色实机试”），用户选浅绛：
// 山的明度中位 53→39，建筑框选色差略升。只作用在草地、泥地、灵气草甸上没有风场的起伏物件（山、岩石；树见上面 tree*），
// 雪山、沙漠、熔岩等的山不动。做法：明度先压暗，再按明度把亮面染 mountainHue、暗面染 mountainShadowHue
// （RGB 里混，中间调自然发灰，不会转出黄绿）；山脚（离地 mountainFootHeight 图块以下）可再往 mountainFootHue 过渡，
// 即青绿山水的“上青下赭”（默认不用）。mountainTint 设 0、mountainTone 和 mountainGamma 设 1 即 12-05 之前的山。
// 2026-12-09 起不染色（原 0.85）：山 12-08 换成勾勒淡彩新画，自带青绿、赭石和红树，染色把这些全换成同一种赭褐加墨绿，
// 用户嫌和概念图不是一个效果；实机三档（h3_art_design/terrain-inkcolor-2026-12-08/tools/mountain_ab.py）后改成“I 保色压暗、山不收色”：
// 只留下面的压暗（mountainTone、mountainGamma），收色也不给山（mountainDecor 0）。想回到浅绛：mountainTint 0.85、mountainDecor 1
constant float mountainTint = 0.0;            // 染色程度（0 不染，1 只保留明度、颜色全按下面几项）
constant float mountainHue = 22.0;            // 亮面色相（度，HSV）：赭石
constant float mountainSaturation = 0.42;     // 亮面饱和度
constant float mountainShadowHue = 150.0;     // 暗面色相：墨绿
constant float mountainShadowSaturation = 0.22;
constant float mountainFoot = 0.0;            // 山脚换色的程度（0 不分山脚）
constant float mountainFootHue = 22.0;        // 山脚色相
constant float mountainFootSaturation = 0.42;
constant float mountainFootHeight = 1.2;      // 山脚往上多高（图块）渐变成山身
// 压暗 2026-12-09 减半（原 0.85、1.15）：不染色后用户仍嫌山比概念图灰暗。实机三档（tools/mountain_tone_ab.py）山石明度中位
// 原 38、半档 43、不压 47（概念图 53）；不压时山石亮部 p90 67，超过地图其余部分的 p97 63，山会成全屏最亮的东西，所以取半档
constant float mountainTone = 0.925;          // 明度乘数
constant float mountainGamma = 1.075;         // 明度 gamma：大于 1 压暗中间调，高光留得住
// 山石吃多少上面的装饰物收色（decorSaturation、decorTone），1 是 12-09 之前（和树一样收），0 山石不收、树照收。
// 山 12-08 换成勾勒淡彩新画后自带青绿、赭石、红树，用户嫌游戏里的山和概念图不是一个效果：收色加浅绛染色把这些颜色全换掉了
// （逐级模拟见 h3_art_design/terrain-inkcolor-2026-12-08/tools/mountain_stages.py）。2026-12-09 定 0
constant float mountainDecor = 0.0;
// 河（2026-12-06，用户选“甲 留白勾水纹”，概念图与做法见 h3_art_design/river-concepts-2026-12-05）：
// 河是按图块拼的，每格河段本身画成一个 S 弯，逐格重复成规整的小波浪、拐弯是直角，水面是灰蓝的锡纸样，没有国画味。
// 改法：地图缓存按河流图块的四邻连接描出每条河的中线、平滑成圆顺的弯，给一张河道坐标场（每点离中线多远、顺着河走到第几图块，
// 见 IScreenHandler::setMapRiverField）；这里按这两个坐标把一条河带贴图（从概念图里拉直取下的那段河，含水纹、沙滩、墨岸、石块，
// 见 setMapRiverStrip）沿河贴上去。原河道（全分辨率遮罩里的河）不再当水面，按本格地形补上材质。
// 先试过只用着色器程序画（模糊遮罩估离岸距离、等值线画水纹），用户说和概念图差太多（2026-12-06）。riverInk 设 0 即原来的河
constant float riverInk = 1.0;                // 0 原来的河，1 留白勾水纹（2026-12-06 起默认）
constant float riverDebug = 0.0;              // 调试：1 河带处出河带原色，2 出 alpha（红）与有无坐标（绿）
constant float riverMist = 0.2;               // 河上留几成贴地的雾：雾按水边浓起来，整条河会被蒙成一道白烟（概念图里河面是清楚的）
constant float lakeMist = 0.2;                // 湖面上留几成贴地的雾（2026-12-06）：湖物件四周多是林地、山石，雾漫过来把青绿湖面蒙成一片暖灰，
                                              // 实机拟合出来像“乘 0.4~0.8 再加一层底色”，红通道被垫高、青绿压不下去（概念图“乙”的湖面是清透的）
constant float riverEndWidth = 0.55;          // 河宽系数低于它不再收窄、改成淡出（河尾化进烟水，不成刀尖）；与 MapViewCache 的 riverSourceWidth 一致
// 入海口（2026-12-09，用户看了验收图：入海口沙滩被切成直角、河在岸线上齐齐截断）：离海近时河带只留水面、岸淡掉，
// 河水往海里淡没。Bank 两个按“1/16 遮罩海面 3×3 平均”（岸上离海 0.75 图块以外为 0、岸线上约 0.5）；
// Fade 两个按离水边多少图块（海面着色算出的 seaD：靠岸水面图块里画着沙滩，水边比图块边往海里约 0.47 图块，斜岸还圆顺过）
constant float riverMouthBankFrom = 0.04;     // 岸开始淡（约离海 0.7 图块）
constant float riverMouthBankTo = 0.3;        // 岸淡尽（约离海 0.3 图块，海边沙滩一般有这么宽）
constant float riverMouthFadeFrom = 0.0;      // 河水过了水边多远开始淡（图块）
constant float riverMouthFadeTo = 0.3;        // 多远淡尽（淡到 0.5 时直岸上河口像一条灰舌头伸进海里，2026-12-09 实机）
// 河口喇叭口与进湖（2026-12-11，用户截图：河流进湖那头像一根灰白管子插进湖里，“需要做特殊处理”）。
// 原来进湖那头按源头收窄、停在湖边山石外，湖面上一刀切掉，河水的灰白和湖的青绿硬碰在一起。现在（MapViewCache）：
// 中线朝湖伸进湖水、最后一段放宽成喇叭口（坐标场宽度系数涨过 1，入海口也放宽一些）；这里按“宽度系数超过 1 多少”认出河口段：
//  - 两岸的沙岸、墨线淡掉，只留水面（水从山石缺口里流进去，不是一条带岸的渠插进湖里）；
//  - 水面底色染成湖水的颜色（四周湖面的地面色、照地面那样调过色），水纹、留白、白沫照旧，进了湖还看得见一缕水流；
//  - 进了湖水按离岸多深（1/8 遮罩湖面 3×3 平均，间隔 1/4 图块：水边约 0.5、离岸 0.4 图块以上为 1）淡没，不在湖边截断；
//    水纹、留白比底色淡得快（第一版按 1/16 遮罩量，湖里有小岛、量不到 1，白水纹拖成一条水舌横穿整个湖，2026-12-11 实机）
constant float riverWidthScale = 2.0;         // 坐标场 A 通道存 宽度系数 ÷ 它；与 MapViewCache 的 riverWidthScale 一致
constant float riverMouthFlare = 1.6;         // 河口放到最宽的宽度系数（进湖）；与 MapViewCache 的 riverLakeFlare 一致
constant float riverMouthBankOpen = 0.0;      // 河口段（宽度系数超过 1 的部分 ÷ 0.6）到这里两岸开始淡
constant float riverMouthBankGone = 0.25;     // 到这里淡尽（再晚沙岸跟着放宽，鼓成一大块；之后再放宽，河带两边会出坐标场的覆盖半径）
constant float riverLakeTint = 0.85;          // 河口处水面底色染成湖色的程度（0 不染）
constant float riverLakeFadeFrom = 0.5;       // 湖面 3×3 平均到多少开始淡（约在水边）
constant float riverLakeFadeTo = 0.95;        // 到多少淡尽（约离岸 0.35 图块）
constant float riverLakeDetailTo = 0.75;      // 水纹、留白到多少就淡尽（约离岸 0.15 图块）：进了湖只剩一抹淡淡的水色
// 河水流动（2026-12-09，用户：“大地图中的河流没有流动特效”）：河带拆成底色和水纹层（river-concepts 的 tools/flow.py），
// 水纹层按时间顺流平移（MapLayerCompositor 的 riverFlowSpeed），沙岸、墨岸、石块和水面底色不动；顺流坐标沿水流方向增加
// （MapViewCache 按源头 → 入海口 / 汇流处定流向）。设 0 即原来静止的河
constant float riverFlowStrength = 1.0;
// 河水流动细节（2026-12-11，用户：“河流流动的效果还是不够精细，最好能再加上一些细节”）。原来整层水纹一起平移，像传送带：
//  - 水纹边走边弯：搬水纹时取样位置加一层扭曲（按河道坐标铺、随时间慢慢变），水纹流过时这里鼓一点、那里缩一点，像水底高低不平；
//  - 河心快、两岸慢：两相位交替（流向图的常用做法）：各处按流速差在一段相位里错开，两相位一淡一浓接力，错开不会越积越多；
//  - 细碎水纹：顺流拉长的细噪声，比水纹走得快一点，水面上淡淡的明暗起伏和几点留白，水面不再是一张图在滑；
//  - 岸边白沫：贴着水边一圈留白短纹，走得比河心慢，看得出两岸水缓。
// 都只在水纹层的水面掩码里画，沙岸、墨岸不动
constant float riverFlowWarp = 0.05;          // 水纹顺流方向扭曲的幅度（图块）
constant float riverFlowWarpAcross = 0.02;    // 横向扭曲的幅度（图块）
constant float riverFlowShear = 0.35;         // 水边比河心慢几成（0 为整条一样快）
constant float riverFlowCycle = 2.5;          // 两相位交替一轮几秒：长了两岸错开得多、水纹有叠影，短了一淡一浓看得出节拍
constant float riverRipple = 0.05;            // 细碎水纹的明暗幅度（0 不画）
constant float riverGlint = 0.22;             // 细碎水纹峰顶的留白（0 不画）：随水漂走、慢慢浮现隐去，不是一闪一闪的波光
constant float riverFoam = 0.3;               // 岸边白沫浓度（0 不画）
// 河面倒影（2026-12-11，用户：“倒影效果也需要加上”）：12-06 起河是另贴的河带，原河道从水面遮罩里挖掉了，
// 水面那套倒影（第 3 步）对河不起作用。这里单独给河带的水面做：往上找河带水面的边（北岸水边），以它所在图块的上沿
// （岸上物件的底边）为镜面取物件层，随水纹晃动、带一点水色；离镜面越远越淡
constant float riverReflect = 0.6;            // 倒影浓度（0 不画）
constant float riverReflectReach = 1.6;       // 离镜面多远淡尽（图块）
// 海（2026-12-06，用户定“甲深二”：留白勾水纹 + 花青罩染六七遍，概念图与做法见 h3_art_design/sea-lake-concepts-2026-12-06）。
// 原来是湛蓝写实海（浅滩青绿 → 湛蓝 → 深蓝，加焦散、白浪、涌浪、波光），概念图对比后改成彩墨：
// 底色按岸的种类、离岸线远近查色带，乘上按地图坐标铺的浪纹（图集第 10 行，都是概念图里抠的：亮度对局部平均的比值）。
// 2026-12-07 重做（用户看对比图说“概念图跟现在改后的效果图差异太大了，重新做”）：
// - 色带分三种岸各一条（tools/sea_detail.py 按概念图离岸线的距离量中位色）：岛边（地形场的小岛标记）、窄水（seaNarrow）、大陆岸。
//   原来三张图所有岸混在一起量一条，岛边、海峡那一圈浅青灰、浅石绿被深海拉没了，实机岸边一下就是深花青蓝；
// - 近岸换笔触：岛边是一圈密的墨笔碎浪、小墨礁（图集第 3 格），大陆岸、窄水是浅水白沫网（第 4 格），按离岸远近淡入远海浪线。
//   概念图里浪线不论岸朝哪边都横着走，所以按地图坐标铺、不旋转，不顺着岸线贴（试过，竖岸上的浪线成了竖道）。
//   原来的程序撒礁石贴纸删了；
// - 浪纹发糊：图集一格 752 像素铺 2.65 图块（一图块 283 像素），缓存在缩放 32 时一图块 64 像素，没有 mipmap、缩 4 倍多取样，
//   细墨线断成一团团。图集改存原尺寸（128 像素一图块）和缩小的两级，按缓存一像素多少图块挑级（seaTexel）；
//   涟漪折射也不再扭浪纹（seaWarp），淡墨线被扭得一团团；
// - 海上的贴地雾压到两成（seaMist）、倒影和北岸岸影去掉（概念图里都没有）。
// 2026-12-07 接着改（用户“接着改”）：海峡、海湾上一道道竖着的白雾痕是云层（天上处处有的稀疏的云），不是贴地的雾
//   （先把 seaMist 改 0 试过，雾痕一点没少），改成海上不画云（seaCloud）；窄水色带按概念图海峡本身重取（见 inkSeaRampNarrow）。
// 焦散、白浪、涌浪、海上波光 2026-12-06 就去掉了，概念图里没有
constant float inkSeaLine = 1.0;              // 浪纹深浅：1 即概念图的深浅（缩放 64 以上一图块不少于 128 像素，取原尺寸那级，实机量的反差与概念图一致）
constant float inkSeaLineBlur = 1.25;         // 取缩小一半那级时（缩放 32、界面 200%）再加深多少：细墨线糊掉一些，实机量的反差补到概念图；之间按级数插
constant float inkSeaWobble = 0.5;            // 深浅分界用低频噪声扭多少图块（离岸一个图块以内不扭：概念图岸边那一圈浅水宽窄匀）
// 海岸线圆顺（2026-12-06，用户要求“海岸线改圆顺”）：海面遮罩来自水面图块的遮罩帧，岸线顺着图块拼，拐角是直角台阶；
// 概念图“甲深二”里岸线是圆顺的弧。做法见主着色器“海岸线圆顺”一段
constant float coastRound = 0.4;              // 圆角半径（图块）：在 1/8 遮罩上取两圈（这个半径和一半）平均再按 0.5 切开；0 即原来的台阶岸线
constant float coastWobble = 0.12;            // 岸线起伏（图块，单边）：圆角只削角，直岸仍是一条直线；按噪声把岸线往两边推，约一个半图块一个大弯加小弯
constant float coastInk = 0.3;                // 岸线淡墨的浓度（2026-12-07 由 0.55 减淡：概念图按离岸距离量的平均里看不出墨线，只有零星几段细墨）
constant float coastInkWidth = 0.025;         // 淡墨线宽（图块；概念图 128 像素一图块里约 3 像素），至少 0.6 个缓存像素
constant float coastWhite = 0.2;              // 水边留白线的浓度（2026-12-07 由 0.35 减淡：浅水那一圈已在色带里）
constant float coastWhiteOffset = 0.05;       // 留白线离岸线多远（图块，往海里）
constant float coastWhiteWidth = 0.025;       // 留白线宽（图块）
// 窄水：离岸距离图上中心和半径 seaNarrowRing 的一圈 8 点里最远离岸多少——海峡、小湾里附近最远也离岸不到一两个图块，
// 开阔海面的岸边往外一圈就到深处了。窄水用窄水色带、细浪纹。
// 2026-12-07 半径 2.5→1.1、seaNarrowTo 2.2→1.5：沙岸河口那条两图块宽的海峡只有三四个图块长，上头水潭、下头海湾都在 2.5 图块内，
// 一圈够到宽水，海峡中线只算两成窄水，混进大陆岸色带成了一道深沟。按离岸距离（图块边起量，2 宽的海峡里最远 1，量值 0.5）算：
// 直岸水边（沙滩让 0.3～0.47）往外 1.1 图块（8 点最坏偏 22.5°，约 1.0）量值约 1.3～1.5，不到 seaNarrowTo 就几乎不算窄水；
// 2 宽的水全算窄水、3 宽的（中线 1.5）算开阔海面（随机图整张离线模拟过，开阔海岸不多出一圈窄水）
constant float seaFine = 1.0;                 // 0 不分窄水（色带、浪纹都按大陆岸）
constant float seaNarrowRing = 1.1;           // 取一圈的半径（图块）
constant float seaNarrowFrom = 1.0;           // 附近最远离岸不到这么多（图块）全算窄水
constant float seaNarrowTo = 1.5;             // 超过这么多全算开阔海面，之间过渡
constant float inkSeaLineFine = 1.0;          // 细浪纹深浅（相对深海浪线；最后都再乘 inkSeaLine）
constant float seaNear = 1.0;                 // 近岸笔触（岛边墨笔碎浪、岸边白沫网）的浓淡；0 不换
constant float seaNearIsleTo = 0.6;           // 岛边碎浪铺到离岸多远（图块），再往外换远海浪线（分界按噪声扭 ±0.17）
constant float seaNearShoreTo = 0.45;         // 大陆岸、窄水的白沫网铺到离岸多远，再往外换细浪纹
constant float seaNearIsleInk = 1.45;         // 岛边碎浪的深浅（相对深海浪线，再乘 inkSeaLine）：拼出来的碎浪纹理本身比概念图岛边淡
constant float seaWarp = 0.0;                 // 涟漪折射扭浪纹的程度（原来 1；淡墨线被扭成一团团）
constant float seaShoreInset = 0.47;          // 水边比靠岸水面图块的边往海里让多少（图块），离岸距离图按图块边量，减掉它才是离水边多远
constant float seaLapWhite = 0.2;             // 海上拍岸白边的浓度（湖、河是 0.55）
constant float seaMist = 0.1;                 // 海上留几成贴地的雾：雾按水边浓起来，窄海峡、海湾里一团团白烟（概念图海上只有很淡的几团）
constant float seaCloud = 0.0;                // 海上留几成云层（2026-12-07）：天上处处有稀疏的云，深色海面上成了一道道竖着的白雾痕（概念图海上没有），陆地上照旧
constant float seaReflect = 0.0;              // 海面上岸上物件的倒影留几成（概念图海上没有倒影）
constant float seaBankShade = 0.0;            // 海面北岸岸影留几成（概念图紧贴岸边是浅一圈的水）
constant float seaDebug = 0.0;                // 调试：1 时海上出窄水（红）、近岸笔触权重（绿）、小岛（蓝）；2 浪纹比值；3 离岸距离
// 色带：离岸线 seaRampAt 处的海水底色（概念图成品色，用前反推后处理），按 tools/sea_detail.py 打印的值、再按实机截图校正
// （2026-12-07：岛边按海岛那张图同位置比；大陆岸、窄水按湖泊海岸、沙岸河口两张图各自的水面和离岸距离比——概念图岸线是自由画的，
//   同位置比会把沙滩当海。各段岸沙滩占水面图块宽窄不一（海岛约 0.47、随机图大陆岸约 0.3），离岸距离会差一两成图块，
//   所以大陆岸、窄水最近岸的几档取成不比外面暗：校出来先亮后暗的话，差一点就成了水里一道亮脊）
constant int seaRampNodes = 14;
constant float seaRampAt[seaRampNodes] = {0, 0.05, 0.1, 0.2, 0.3, 0.4, 0.5, 0.65, 0.8, 1, 1.25, 1.5, 2, 3};
constant float3 inkSeaRampIsle[seaRampNodes] = { // 岛边
	float3(0.455, 0.515, 0.482),
	float3(0.468, 0.540, 0.515),
	float3(0.481, 0.572, 0.544),
	float3(0.439, 0.537, 0.540),
	float3(0.396, 0.508, 0.520),
	float3(0.353, 0.468, 0.492),
	float3(0.333, 0.455, 0.484),
	float3(0.321, 0.456, 0.484),
	float3(0.302, 0.440, 0.472),
	float3(0.267, 0.413, 0.456),
	float3(0.252, 0.397, 0.444),
	float3(0.237, 0.384, 0.435),
	float3(0.232, 0.373, 0.428),
	float3(0.203, 0.345, 0.404)
};
constant float3 inkSeaRampShore[seaRampNodes] = { // 大陆岸
	float3(0.537, 0.603, 0.526),
	float3(0.537, 0.603, 0.526),
	float3(0.537, 0.603, 0.526),
	float3(0.480, 0.556, 0.498),
	float3(0.420, 0.509, 0.481),
	float3(0.334, 0.449, 0.445),
	float3(0.298, 0.428, 0.425),
	float3(0.259, 0.397, 0.412),
	float3(0.244, 0.382, 0.400),
	float3(0.228, 0.369, 0.392),
	float3(0.186, 0.325, 0.356),
	float3(0.183, 0.322, 0.348),
	float3(0.177, 0.314, 0.348),
	float3(0.174, 0.314, 0.352)
};
// 窄水（2026-12-07 接着改，按概念图沙岸河口海峡本身取）：原来按“窄水这一类、离岸多远”量中位色，概念图里这一类混进了海峡下段变宽处、
// 上段水潭和湖泊海岸画框边，量出来从岸边 139 一路深到 79，实机两图块宽的海峡就成了两边浅、中线深到 100 的一道深沟。
// 概念图那条海峡其实横着一色：近岸 (128, 142, 127)、中线 (124, 139, 127)，亮度约 130、偏灰绿；上段水潭约 (90, 112, 111)，
// 下段变宽处约 (77, 103, 105)。所以 0.5 图块以内取海峡本身的颜色、几乎拉平（贴岸两档略亮），往外渐深到变宽处的颜色
constant float3 inkSeaRampNarrow[seaRampNodes] = { // 窄水（海峡、小湾）
	float3(0.545, 0.584, 0.506),
	float3(0.525, 0.569, 0.502),
	float3(0.510, 0.561, 0.500),
	float3(0.502, 0.557, 0.498),
	float3(0.494, 0.549, 0.498),
	float3(0.490, 0.547, 0.498),
	float3(0.486, 0.545, 0.498),
	float3(0.459, 0.525, 0.486),
	float3(0.420, 0.498, 0.471),
	float3(0.380, 0.467, 0.455),
	float3(0.353, 0.447, 0.443),
	float3(0.329, 0.427, 0.431),
	float3(0.302, 0.404, 0.412),
	float3(0.302, 0.404, 0.412)
};

static inline float3 rgbToHsv(float3 c)
{
	float4 K = float4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
	float4 p = mix(float4(c.bg, K.wz), float4(c.gb, K.xy), step(c.b, c.g));
	float4 q = mix(float4(p.xyw, c.r), float4(c.r, p.yzx), step(p.x, c.r));
	float d = q.x - min(q.w, q.y);
	return float3(abs(q.z + (q.w - q.y) / (6.0 * d + 1e-10)), d / (q.x + 1e-10), q.x);
}

static inline float3 hsvToRgb(float3 c)
{
	float4 K = float4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
	float3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
	return c.z * mix(K.xxx, saturate(p - K.xxx), c.y);
}

// H3 色系的地面调色：草绿一带往绿推色相，饱和度按比例放大；groundHueFrom 以下的土色另按 soilHue 等调
static inline float3 gradeGround(float3 c)
{
	float3 h = rgbToHsv(saturate(c));
	float deg = h.x * 360.0;
	float w = smoothstep(groundHueFrom, groundHueFrom + 8.0, deg) * (1.0 - smoothstep(170.0, 190.0, deg));
	float soil = smoothstep(4.0, 12.0, deg) * (1.0 - smoothstep(groundHueFrom, groundHueFrom + 8.0, deg));
	h.x = fract((mix(deg, soilHue, soil * soilPull) + groundHueShift * w) / 360.0);
	h.y = saturate(h.y * groundSaturation * mix(1.0, soilSaturation, soil));
	h.z *= mix(1.0, soilTone, soil);
	return hsvToRgb(h);
}

// H3 色系的树：按明度染成 treeTintHue，再整体压暗。c 是不预乘的颜色
static inline float3 gradeTree(float3 c)
{
	float value = rgbToHsv(saturate(c)).z;
	float3 tinted = hsvToRgb(float3(treeTintHue / 360.0, treeTintSaturation, value));
	return mix(c, tinted, treeTint) * treeTone;
}

// 山石调色（见 mountainTint 等）：c 是不预乘的颜色，height 是离地高度（图块）
static inline float3 gradeMountain(float3 c, float height)
{
	float value = rgbToHsv(saturate(c)).z;
	float v = pow(value, mountainGamma) * mountainTone;
	float lit = smoothstep(0.25, 0.65, value);
	float3 tinted = mix(hsvToRgb(float3(mountainShadowHue / 360.0, mountainShadowSaturation, v)),
	                    hsvToRgb(float3(mountainHue / 360.0, mountainSaturation, v)), lit);
	float foot = mountainFoot * (1.0 - smoothstep(0.0, mountainFootHeight, height));
	tinted = mix(tinted, hsvToRgb(float3(mountainFootHue / 360.0, mountainFootSaturation, v)), foot);
	return mix(c * (v / max(value, 1e-3)), tinted, mountainTint);
}

// 留白勾水纹的河（见 riverInk）：按河道坐标场取河带贴图。
// 河道坐标场与河带合在一张纹理里（Metal 每阶段最多 16 个取样器，只剩一个）：左上角 P.riverTex.zw 个纹素是坐标场，
// 每图块 P.river.x 个纹素，R = 离中线的带符号距离（±P.river.w 图块对应 0~255）、G、B = 顺着河走过的图块数 × 128（16 位，
// 512 图块一圈）、A = 河宽系数（源头渐窄，0 为附近没河）；P.riverStrip 是河带在纹理里的位置（左右各多存两列环绕的内容）。
// 坐标场按纹素手动双线性插值：顺流坐标是两个字节拼的，硬件插值会把进位插坏；两条河的纹素挨着时顺流坐标不连续，
// 按顺流坐标把纹素分给各自的河（差 1.5 图块以内算同一条，地图缓存保证同一处两条河至少差 3 图块）。
// 2026-12-09 起坐标场有第二层（P.riverFlow.w，最近的另一条河）：汇流处两条河都算出来，按离两条中线的远近软过渡、水面优先，
// 不再按纹素硬切（原来汇流处是一排 1/8 图块的方块台阶）。返回河带颜色（不预乘）与 alpha；xyz 无意义时 a 为 0
struct RiverStripSample
{
	float4 color; // 河带颜色（rgb）和它盖住地面的程度（a）
	float near;   // 这里有没有河道坐标（0~1）：有的地方原河道才挖掉
	float water;  // 河带这一点是水面的程度（水纹层的水面掩码；没有水纹层时为 1，岸、水不分）
	float ripple; // 这一点顺流走着的水纹明暗（带符号，约 ±0.1，已乘水面掩码）：倒影按它晃，晃动跟着水纹往下走
	float mouth;  // 河口段的程度（0~1，按宽度系数超过 1 多少，见 riverMouthFlare）：两岸淡掉、水色染成湖色
	float3 base;  // 水面的底色（河带减去这一点的水纹，水纹层的底色）：染湖色时只换底色，流动的水纹、留白留着
};

// 一条河在这一点的坐标：2×2 纹素里属于这条河的那几个按双线性权重平均
struct RiverCoord
{
	float across; // 离中线的带符号距离（图块）
	float along;  // 顺流坐标（图块）
	float width;  // 河宽系数
	float total;  // 属于这条河的权重和（0 为附近没有这条河）
};

// 汇流处两条河软过渡的半宽（图块）：离两条中线的距离差在 ±它以内时两条河按比例混，台阶按纹素（1/8 图块）切的地方都在这一带里
constant float riverJoinBlend = 0.15;

static inline float riverAlongOf(float4 texel)
{
	return (round(texel.g * 255.0) * 256.0 + round(texel.b * 255.0)) / 128.0;
}

static inline float riverAlongGap(float a, float b)
{
	float d = a - b;
	return d - 512.0 * round(d / 512.0);
}

static inline void riverAccumulate(thread RiverCoord & c, float4 texel, float weight, float alongGap, constant Params & P)
{
	c.total += weight;
	c.across += weight * (texel.r * 2.0 - 1.0) * P.river.w;
	c.along += weight * alongGap;
	c.width += weight * texel.a * riverWidthScale;
}

static inline void riverCoordClear(thread RiverCoord & c)
{
	c.across = 0.0;
	c.along = 0.0;
	c.width = 0.0;
	c.total = 0.0;
}

// 河带横向坐标：0~1 对应离中线 −P.river.z ~ +P.river.z 图块，源头按河宽系数收窄；
// 收到 riverEndWidth 为止，再往下（中线端点之外）宽度不变、按系数淡出，河尾化进烟水里而不是收成刀尖
// 宽度系数超过 riverMouthFlare 的是进湖端点之外的淡出段（MapViewCache 的 riverLakeEndFade）：照喇叭口最宽铺，不收窄
static inline float riverStripHalfWidth(RiverCoord c, constant Params & P)
{
	return P.river.z * clamp(c.width, riverEndWidth, riverMouthFlare);
}

// 河带纹理里取一点：u 顺流（0~1 一周期）、v 横向（0~1），top 是取哪一层（河带 P.riverStrip.y 或水纹层 P.riverFlow.y）的上沿
static inline float4 riverStripTexel(float u, float v, float top, constant Params & P, texture2d<float> riverTex, sampler riverSmp)
{
	float2 px = float2(P.riverStrip.x, top) + float2(u, v) * P.riverStrip.zw;
	return riverTex.sample(riverSmp, px / P.riverTex.xy, level(0.0));
}

// 按一条河的坐标取河带（含顺流的水纹与流动细节，见 riverFlowStrength、riverFlowWarp 等）。t 为着色器时间（秒）
static inline RiverStripSample riverStripColorAt(RiverCoord c, float t, constant Params & P, texture2d<float> riverTex, sampler riverSmp,
	texture2d<float> noiseTex, sampler noiseSmp)
{
	RiverStripSample r;
	r.color = float4(0.0);
	r.near = saturate(c.total * 4.0);
	r.water = 0.0;
	r.ripple = 0.0;
	r.mouth = 0.0;
	r.base = float3(0.0);
	if(c.total <= 0.0)
		return r;
	r.mouth = saturate((c.width - 1.0) / (riverMouthFlare - 1.0));
	// 进湖端点之外：宽度系数从 riverMouthFlare 涨到 riverWidthScale 是淡出的进度
	float lakeEnd = saturate((c.width - riverMouthFlare) / (riverWidthScale - riverMouthFlare));

	float halfWidth = riverStripHalfWidth(c, P);
	float v = 0.5 + c.across / (2.0 * halfWidth);
	if(v <= 0.0 || v >= 1.0)
		return r;
	float period = P.river.y;
	float u = fract(c.along / period);
	r.color = riverStripTexel(u, v, P.riverStrip.y, P, riverTex, riverSmp);
	r.color.a *= r.near * smoothstep(0.0, riverEndWidth, c.width) * (1.0 - smoothstep(0.0, 1.0, lakeEnd));
	r.water = 1.0;
	r.base = r.color.rgb;
	if(P.riverFlow.z <= 0.0)
		return r;

	// 河水流动：颜色 = 河带(u) + (水纹(u − 顺流走过的距离) − 水纹(u)) × 水面掩码(u)。不动时就是原河带；
	// 搬来的水纹用这里的水面掩码截住，不爬上沙滩。水纹层存 128 + 水纹，两次相减偏置抵消
	float flowTop = P.riverFlow.y;
	float4 still = riverStripTexel(u, v, flowTop, P, riverTex, riverSmp);
	r.water = still.a;
	r.base = r.color.rgb - (still.rgb - 128.0 / 255.0) * still.a;
	if(riverFlowStrength <= 0.0 || still.a <= 0.002)
		return r;
	float speed = P.riverFlow.z; // 顺流每秒多少图块

	// 水边程度：河心 0、水边 1（水面大约占河带横向的 0.3~0.7）
	float bank = smoothstep(0.04, 0.2, abs(v - 0.5));

	// 1. 扭曲（riverFlowWarp）：两次取粗噪声（R、G 两路，每单位 8 格），按时间转动两路的组合，形状慢慢变、幅度不变。
	//    顺流 1/16、横向 1/4：一个起伏顺流约 2 图块、横向约半个图块；顺流 512 图块一圈正好 32 个噪声周期，绕回时不跳。
	//    水边往外渐小，搬来的水纹不会被拉上岸
	float2 nq = float2(c.along * 0.0625, c.across * 0.25);
	float2 nu = noiseTex.sample(noiseSmp, nq + float2(0.13, 0.57)).rg - 0.5;
	float2 nv = noiseTex.sample(noiseSmp, nq + float2(0.71, 0.29)).rg - 0.5;
	float spin = t * 0.3;
	float2 warp = 2.0 * still.a * float2(dot(nu, float2(cos(spin), sin(spin))) * riverFlowWarp,
		dot(nv, float2(cos(spin * 0.8 + 1.7), sin(spin * 0.8 + 1.7))) * riverFlowWarpAcross);
	float vMoved = clamp(v + warp.y / (2.0 * halfWidth), 0.0, 1.0);

	// 2. 河心快、两岸慢（riverFlowShear、riverFlowCycle）：每个相位里水边比河心少走 慢的成数 × 速度 × 相位里过去的时间，
	//    相位尽头那一份权重正好为 0、从头再来；两相位差半轮，三角形权重接力（和为 1）。
	//    相位起点按更粗的噪声错开（顺流 1/32，512 图块一圈 16 个周期），各河段不同步，免得整条河一起一淡一浓
	float lag = riverFlowShear * bank * speed * riverFlowCycle;
	float cycle = t / riverFlowCycle + noiseTex.sample(noiseSmp, nq * 0.5 + float2(0.37, 0.11)).r * 2.0;
	float4 moved = float4(0.0);
	for(int k = 0; k < 2; ++k)
	{
		float phase = fract(cycle + 0.5 * float(k));
		float weight = 1.0 - abs(2.0 * phase - 1.0);
		float shift = P.riverFlow.x - lag * (phase - 0.5) - warp.x;
		moved += weight * riverStripTexel(fract((c.along - shift) / period), vMoved, flowTop, P, riverTex, riverSmp);
	}
	r.color.rgb = saturate(r.color.rgb + (moved.rgb - still.rgb) * still.a * riverFlowStrength);
	r.ripple = dot(moved.rgb - 128.0 / 255.0, float3(0.3, 0.59, 0.11)) * still.a * riverFlowStrength;

	// 3. 细碎水纹（riverRipple、riverGlint）：B、A 两路细噪声（每单位 24 格）按顺流 1/8、横向 1/2 取，
	//    顺流一图块约 3 个、横向约 12 个，拉长成顺流的细纹。两路走得不一样快（水纹的 1.3 倍、1.05 倍），
	//    叠起来的峰顶随水漂走时慢慢浮现、隐去，是留白的几点水光而不是一闪一闪。各自按时间算位移，顺流 8 图块一个噪声周期，取模不跳
	float shiftA = fract(t * speed * 1.3 / 8.0) * 8.0;
	float shiftB = fract(t * speed * 1.05 / 8.0) * 8.0;
	float fineA = noiseTex.sample(noiseSmp, float2((c.along - shiftA) * 0.125, (c.across + warp.y) * 0.5) + float2(0.53, 0.19)).b;
	float fineB = noiseTex.sample(noiseSmp, float2((c.along - shiftB) * 0.125, c.across * 0.5) + float2(0.11, 0.83)).a;
	float3 paper = float3(0.93, 0.94, 0.90);
	r.color.rgb *= 1.0 + riverRipple * (fineA - 0.5) * 2.0 * still.a;
	float glint = smoothstep(0.64, 0.8, 0.5 * (fineA + fineB)) * still.a * (1.0 - 0.5 * bank);
	r.color.rgb = mix(r.color.rgb, paper, riverGlint * glint);

	// 4. 岸边白沫（riverFoam）：离水边 0.1 图块以内（上下各取一点水面掩码，有一点出了水就算），
	//    A 路细噪声顺流 1/4（一图块约 6 个，短短一截）、走水纹的六成快：两岸水缓。顺流 4 图块一个噪声周期
	if(riverFoam > 0.0)
	{
		float dv = 0.1 / (2.0 * halfWidth);
		float above = riverStripTexel(u, v - dv, flowTop, P, riverTex, riverSmp).a;
		float below = riverStripTexel(u, v + dv, flowTop, P, riverTex, riverSmp).a;
		float edge = saturate(1.0 - min(above, below)) * still.a;
		float shiftF = fract(t * speed * 0.6 / 4.0) * 4.0;
		float foam = noiseTex.sample(noiseSmp, float2((c.along - shiftF) * 0.25, c.across * 0.75) + float2(0.29, 0.47)).a;
		r.color.rgb = mix(r.color.rgb, paper, riverFoam * smoothstep(0.55, 0.75, foam) * edge);
	}
	return r;
}

// 这一点附近的河道坐标：a 为最近纹素第一层的那条河，b 为其余纹素里（两层）和 a 不是同一条、权重最大的那条（total 为 0 即没有）。
// 附近没有河时返回 false
static inline bool riverCoordsAt(float2 world, constant Params & P, texture2d<float> riverTex, thread RiverCoord & a, thread RiverCoord & b)
{
	riverCoordClear(a);
	riverCoordClear(b);
	if(P.river.x <= 0.0)
		return false;

	float2 q = world * P.river.x - 0.5;
	float2 base = floor(q);
	float2 f = q - base;
	int2 last = int2(P.riverTex.zw) - 1;
	bool layered = P.riverFlow.w > 0.0;
	int2 secondShift = int2(int(P.riverFlow.w), 0);
	float4 texel[8]; // 0~3 第一层（最近的河），4~7 同一位置的第二层（最近的另一条河）
	float weight[4] = {(1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y};
	int nearest = 0;
	for(int i = 0; i < 4; ++i)
	{
		int2 at = int2(base) + int2(i & 1, i >> 1);
		bool inside = all(at >= int2(0)) && all(at <= last);
		texel[i] = inside ? riverTex.read(uint2(at)) : float4(0.0);
		texel[i + 4] = inside && layered ? riverTex.read(uint2(at + secondShift)) : float4(0.0);
		// 第二层只在第一层有河的纹素上才有
		if(texel[i].a <= 0.0)
			weight[i] = 0.0;
		if(weight[i] > weight[nearest])
			nearest = i;
	}
	if(weight[nearest] <= 0.0)
		return false;

	float alongA = riverAlongOf(texel[nearest]);
	float alongB = 0.0;
	float weightB = 0.0;
	for(int k = 0; k < 8; ++k)
	{
		float w = weight[k & 3];
		if(w <= weightB || texel[k].a <= 0.0)
			continue;
		float along = riverAlongOf(texel[k]);
		if(abs(riverAlongGap(along, alongA)) > 1.5)
		{
			weightB = w;
			alongB = along;
		}
	}

	for(int k = 0; k < 8; ++k)
	{
		float w = weight[k & 3];
		if(w <= 0.0 || texel[k].a <= 0.0)
			continue;
		float along = riverAlongOf(texel[k]);
		float gapA = riverAlongGap(along, alongA);
		if(abs(gapA) <= 1.5)
			riverAccumulate(a, texel[k], w, gapA, P);
		else if(weightB > 0.0)
		{
			float gapB = riverAlongGap(along, alongB);
			if(abs(gapB) <= 1.5)
				riverAccumulate(b, texel[k], w, gapB, P);
		}
	}
	a.across /= a.total;
	a.along = alongA + a.along / a.total;
	a.width /= a.total;
	if(b.total > 0.0)
	{
		b.across /= b.total;
		b.along = alongB + b.along / b.total;
		b.width /= b.total;
	}
	return true;
}

static inline RiverStripSample riverStripAt(float2 world, float t, constant Params & P, texture2d<float> riverTex, sampler riverSmp,
	texture2d<float> noiseTex, sampler noiseSmp)
{
	RiverStripSample r;
	r.color = float4(0.0);
	r.near = 0.0;
	r.water = 0.0;
	r.ripple = 0.0;
	r.mouth = 0.0;
	r.base = float3(0.0);
	RiverCoord a;
	RiverCoord b;
	if(!riverCoordsAt(world, P, riverTex, a, b))
		return r;

	RiverStripSample sa = riverStripColorAt(a, t, P, riverTex, riverSmp, noiseTex, noiseSmp);
	if(b.total <= 0.0)
		return sa;
	RiverStripSample sb = riverStripColorAt(b, t, P, riverTex, riverSmp, noiseTex, noiseSmp);
	r.near = max(sa.near, sb.near);
	// 两条河交界：离哪条中线近归哪条，交界两侧 riverJoinBlend 图块里软过渡；
	// 水面优先：一条是水、另一条是岸时取水（支流的水冲开干流的岸，干流的水盖住支流伸进来的岸），两条都是水或都是岸时按远近混
	float ownA = smoothstep(-riverJoinBlend, riverJoinBlend, abs(b.across) - abs(a.across));
	float priorityA = saturate(ownA + sa.water * (1.0 - sb.water) * (1.0 - ownA) - sb.water * (1.0 - sa.water) * ownA);
	// 优先的那条只盖住另一条盖得到的地方：优先的河在自己的边上淡出时，底下另一条的岸照样露出来
	float coverA = sa.color.a * (priorityA + (1.0 - priorityA) * (1.0 - sb.color.a));
	float coverB = sb.color.a * ((1.0 - priorityA) + priorityA * (1.0 - sa.color.a));
	r.color.rgb = (sa.color.rgb * coverA + sb.color.rgb * coverB) / max(coverA + coverB, 1e-4);
	r.base = (sa.base * coverA + sb.base * coverB) / max(coverA + coverB, 1e-4);
	r.color.a = 1.0 - (1.0 - sa.color.a) * (1.0 - sb.color.a);
	r.water = mix(sb.water, sa.water, priorityA);
	r.ripple = mix(sb.ripple, sa.ripple, priorityA);
	r.mouth = mix(sb.mouth, sa.mouth, priorityA);
	return r;
}

// 一条河在这一点是不是水面（只看水纹层的水面掩码，不取颜色、不算流动）
static inline float riverWaterOf(RiverCoord c, constant Params & P, texture2d<float> riverTex, sampler riverSmp)
{
	if(c.total <= 0.0)
		return 0.0;
	float v = 0.5 + c.across / (2.0 * riverStripHalfWidth(c, P));
	if(v <= 0.0 || v >= 1.0)
		return 0.0;
	return riverStripTexel(fract(c.along / P.river.y), v, P.riverFlow.y, P, riverTex, riverSmp).a;
}

// 河带在这一点是不是水面（两条河处取水多的，同 riverStripAt 的水面优先）：倒影往上找北岸水边用，须有水纹层
static inline float riverWaterAt(float2 world, constant Params & P, texture2d<float> riverTex, sampler riverSmp)
{
	RiverCoord a;
	RiverCoord b;
	if(!riverCoordsAt(world, P, riverTex, a, b))
		return 0.0;
	return max(riverWaterOf(a, P, riverTex, riverSmp), riverWaterOf(b, P, riverTex, riverSmp));
}

// 起伏层在轮廓处的拆分（2026-12-18）。起伏层只有一层，建筑、英雄这些不带法线的物件压在树、山上时，轮廓那一两个像素是两边的平均：
// 法线往 (0, 0) 那一角偏，解出来是一个朝左下的假法线、记号也认不出来，于是沿着轮廓多出一圈暗边，地图放大后很显眼。
// 起伏层是预乘的：这里 = 上面那件 × 占几成 + 后面的树或山 × 剩下的，知道占几成就能减回去。
// covering 是上面那件（不预乘，记号、离地高度），natural 是后面带法线的树或山（预乘），share 是上面那件占几成
constant float reliefEdgeSplit = 1.0; // 1 拆，0 不拆（对比、量帧率用）
struct ReliefEdge
{
	float4 covering;
	float4 natural;
	float share;
};

// R + G（除以覆盖度）：修仙记号是 0.04，英雄、原版物件的剪影是 0；真实法线长度为 1，算下来最小是 (2 - 根号 2) / 2 = 0.293，
// 所以低于它的一定混进了没有法线的物件
static inline float reliefNormalSum(float4 r)
{
	return (r.r + r.g) / max(r.a, 0.001);
}

// 从起伏层的一点里减去盖在上面占 front 成的建筑、英雄：它们的 R、G 只有 0.04 或 0，取中间值；离地高度分不开，按比例留
static inline float4 withoutFront(float4 r, float front)
{
	return float4(max(r.rg - float2(0.02, 0.0) * front, 0.0), r.b * (1.0 - front), max(r.a - front, 0.0));
}

// front、frontKnown：后面是会摆的树时，风场遮罩记着前面的物件盖住几成，直接用；frontKnown 为 0 时按周围估。
// 取样点要离开两像素（近了落在同一条过渡带里），各项权重都是渐变的：硬挑一个点的话，轮廓会按像素格一块块跳
static inline ReliefEdge splitReliefEdge(float4 here, float front, float frontKnown, float2 rel, float pixel, float2 slots, float2 slotOrigin,
	texture2d<float> reliefTex, sampler reliefSmp)
{
	ReliefEdge result = {here / max(here.a, 0.001), here, 0.0};
	float sum = reliefNormalSum(here);
	if(reliefEdgeSplit < 0.5 || here.a < 0.1 || (frontKnown > 0.99 && front < 0.004))
		return result;
	if(sum < 0.045)
	{
		// 整个是建筑、英雄，不用看周围
		result.share = 1.0;
		result.natural = float4(0.0);
		return result;
	}

	const float2 ways[9] = {float2(0.0), float2(2.0, 0.0), float2(-2.0, 0.0), float2(0.0, 2.0), float2(0.0, -2.0),
		float2(1.4, 1.4), float2(-1.4, 1.4), float2(1.4, -1.4), float2(-1.4, -1.4)};
	float4 covering = float4(0.0);
	float coveringWeight = 0.0;
	float found = 0.0; // 这附近确实有不带法线的物件
	float naturalSum = 0.0;
	float naturalWeight = 0.0;
	for(int i = 0; i < 9; ++i)
	{
		float4 tap = i == 0 ? here : reliefTex.sample(reliefSmp, windowToUV(rel + ways[i] * pixel, slots, slotOrigin));
		float tapSum = reliefNormalSum(tap);
		float plain = (1.0 - smoothstep(0.045, 0.06, tapSum)) * tap.a; // 记号差一点就认不出来，只收纯的
		float lit = smoothstep(0.2, 0.8, tapSum) * tap.a;
		found = max(found, (1.0 - smoothstep(0.1, 0.29, tapSum)) * tap.a);
		covering += tap / max(tap.a, 0.001) * plain;
		coveringWeight += plain;
		naturalSum += tapSum * lit;
		naturalWeight += lit;
	}
	// 周围没有纯的（细柱子、叶尖，全是混色的像素）就当成建筑
	covering = mix(float4(10.0 / 255.0, 0.0, here.b / max(here.a, 0.001), 1.0), covering / max(coveringWeight, 0.001), smoothstep(0.0, 0.5, coveringWeight));
	naturalSum = (naturalSum + max(sum, 0.5) * 0.05) / (naturalWeight + 0.05);
	float guess = saturate((naturalSum - sum) / max(naturalSum - covering.r - covering.g, 0.2)) * saturate(found * 2.0);
	result.share = mix(guess, front, frontKnown);
	result.covering = covering;
	result.natural = withoutFront(here, here.a * result.share);
	return result;
}

// 会投影的资源（2026-12-28）：起伏图 R、G 记成 (7, 4)/255，B 和会投影的建筑一样是真实离地高度加底数。
// 长投影着色器把它和建筑一样当遮挡物；这里只用来把它和建筑（G 是 0 或 2）分开，明度、雾、云仍按资源处理
static inline float pickupCastMark(float4 r)
{
	return r.a < 0.02 ? 0.0 : smoothstep(0.0098, 0.0137, r.g / r.a);
}

// 修仙建筑的程度：有记号、且 B 不为 0（宝物为 0；会投影的资源 B 也不为 0，靠 G 分开）
static inline float buildingMark(float4 r)
{
	float encB = r.b / max(r.a, 0.001);
	return vividMark(r) * smoothstep(0.008, 0.018, encB) * (1.0 - pickupCastMark(r));
}

// 建筑实时投影（2026-12-21 试验）：起伏图 R、G 记成 (8, 2)/255 的建筑（原来是 (10, 0)），B 是按深度图标定的真实离地高度，
// 长投影着色器把它当遮挡物。R + G 不变（splitReliefEdge 按 R + G < 0.045 认“整块是建筑”），R = 0.031 仍在修仙记号的范围里
constant float buildingCastShade = 0.6;       // 会投影的建筑自己身上的建筑投影保留多少（1 = 和地面一样深）
constant float buildingCastFootScale = 0.7;   // 真实高度比原先估的高（普通建筑约 1.8 倍、主城约 1.1 倍）：墙脚压暗用的高度按这个比例折回去，建筑整体明暗大致不变
constant float buildingCastDark = 0.3;        // 建筑投影最深处把地面压到天光色的几成（树影是 0.6）
constant float buildingCastCloud = 0.3;       // 大块云影里建筑投影淡掉多少：跟着直射光淡（0.7，同树影）时影子只剩三成七，看着像没有影子（2026-12-28 用户反馈）；0 = 不受云影影响
constant float buildingCastWarp = 0.3;        // 影子边随地面起伏弯多少（树影是 1）：建筑的影子边要直一些
static inline float castsMark(float4 r)
{
	return r.a < 0.02 ? 0.0 : smoothstep(0.003, 0.006, r.g / r.a);
}

// 建筑离地高度（图块），去掉底数
static inline float buildingHeightOf(float4 r)
{
	return max(r.b / max(r.a, 0.001) * reliefHeightRange - buildingHeightFloor, 0.0) * saturate(r.a * 1.5);
}

// 起伏层上一个取样：x 是修仙建筑的程度，y 是这个取样能不能用。
// 英雄、原版物件、道路在起伏层上是清零剪影（RGB 为 0、A 有值），资源与宝物带记号但 B 为 0，都看不出后面是不是建筑，不能用：
// 当成“建筑到此为止”的话，英雄走过时建筑上会跟着一圈明暗
static inline float2 buildingProbe(float4 r)
{
	float3 enc = r.rgb / max(r.a, 0.001);
	float cutout = smoothstep(0.1, 0.3, r.a) * (1.0 - smoothstep(0.004, 0.012, enc.r + enc.g));
	float building = buildingMark(r);
	float pickup = vividMark(r) - building;
	return float2(building, 1.0 - saturate(cutout + pickup));
}

// 这一点是不是还在修仙建筑、资源宝物上（贴地阴影用）：英雄的影子画在他的图里、半透明，压到建筑上时把记号的 R 乘淡，
// vividMark 就认不出来了（2026-12-05 实机：宗门台阶上英雄影子那块被当成建筑外面，压上了阴影）。这里放宽到 R 只剩一点点
static inline float underMark(float4 r)
{
	if(r.a < 0.1)
		return 0.0;
	float3 enc = r.rgb / r.a;
	return smoothstep(0.004, 0.012, enc.r) * (1.0 - smoothstep(0.06, 0.09, enc.r))
		* (1.0 - smoothstep(0.015, 0.03, enc.g)) * smoothstep(0.1, 0.3, r.a);
}

// 这一点在建筑的哪一侧：左右各取三处看还在不在建筑上。左边是建筑、右边空着为正（靠右边），反过来为负，
// 离两边都超过 2.2 个图块为 0。三处由近到远权重递减，明暗从边上往里渐渐淡，不是一道硬边
static inline float buildingSide(float2 rel, float2 slots, float2 slotOrigin, texture2d<float> reliefTex, sampler reliefSmp)
{
	const float reach[3] = {0.5, 1.2, 2.2};
	const float weight[3] = {0.45, 0.35, 0.2};
	float side = 0.0;
	for(int i = 0; i < 3; ++i)
	{
		float2 left = buildingProbe(reliefTex.sample(reliefSmp, windowToUV(rel - float2(reach[i], 0.0), slots, slotOrigin)));
		float2 right = buildingProbe(reliefTex.sample(reliefSmp, windowToUV(rel + float2(reach[i], 0.0), slots, slotOrigin)));
		side += weight[i] * (left.x - right.x) * left.y * right.y;
	}
	return side;
}

// 明度匹配（见 buildingKnee 等）。c 是不预乘的颜色
static inline float3 matchBuildingTone(float3 c)
{
	const float3 lumW = float3(0.299, 0.587, 0.114);
	float lum = dot(c, lumW);
	float target = lum <= buildingKnee ? lum : buildingKnee + (lum - buildingKnee) * buildingHighlight;
	target *= 1.0 - buildingShadowDepth * (1.0 - smoothstep(0.1, 0.45, lum));
	target = pow(max(target, 0.0), buildingGamma);
	float3 scaled = c * (target / max(lum, 1e-3));
	return max(mix(float3(target), scaled, buildingSaturation), float3(0.0));
}

// 建筑表面的明暗：朝太阳一侧亮、背阴一侧暗（随时段换边，正午太阳在南、左右差不多），墙脚压暗并映上地面颜色。
// rgb 是预乘 alpha 的建筑颜色，ground 是这一点下面的地面颜色，height 是离地高度（图块）
static inline float3 shadeBuilding(float3 rgb, float side, float height, float3 ground, float sunlit, constant Params & P)
{
	float sideLight = 1.0 + buildingSideLight * side * P.sun.x * P.sun.w * sunlit;
	float foot = 1.0 - smoothstep(0.0, buildingFootHeight, height);
	float groundLum = max(dot(ground, float3(0.299, 0.587, 0.114)), 0.05);
	float3 bounce = clamp(ground / groundLum, float3(0.75), float3(1.25));
	float3 footTint = mix(float3(1.0), bounce, buildingBounce * foot) * (1.0 - buildingFootShade * foot);
	return rgb * sideLight * footTint;
}

// 物件按法线重新打光（颜色为预乘 alpha）。原画本身就画了明暗，所以按“相对平地”的比例调：
// 朝太阳的一面提亮、偏暖，背阴的一面压暗、偏冷，平地和没有起伏图的物件不变；
// 轮廓上朝着太阳的一圈再加一道边缘光（低太阳时更明显，像《八方旅人》的逆光描边）
// sunlit：这一点直射阳光还剩多少（大块云影里只剩散射的天光，朝向明暗就淡了）
static inline float3 relight(float3 rgb, float alpha, Relief r, float sunlit, constant Params & P)
{
	float3 L = P.sun.xyz;
	float ndl = dot(r.normal, L);
	float gdl = dot(groundNormal, L);
	const float ambient = 0.5;
	float k = (ambient + (1.0 - ambient) * saturate(ndl)) / max(ambient + (1.0 - ambient) * saturate(gdl), 0.05);
	k = clamp(k, 0.6, 1.4);
	float3 litTint = mix(P.shade.rgb, P.sunColor.rgb, saturate(ndl * 1.6 + 0.25));
	float3 refTint = mix(P.shade.rgb, P.sunColor.rgb, saturate(gdl * 1.6 + 0.25));
	// 色调只按比例轻推：清晨、傍晚阳光很暖，背阴处直接除下来会整片发蓝发紫（2026-11-17 离线预览）
	float3 tint = clamp(mix(float3(1.0), litTint / max(refTint, float3(0.05)), 0.5), float3(0.85), float3(1.15));
	float strength = P.sun.w * r.known * sunlit;
	rgb *= mix(float3(1.0), k * tint, strength);

	float2 facing = r.normal.xy / max(length(r.normal.xy), 1e-4);
	float2 toward = L.xy / max(length(L.xy), 1e-4);
	float rim = pow(saturate(1.0 - r.normal.z), 2.0) * saturate(dot(facing, toward));
	return rgb + P.sunColor.rgb * (rim * P.sunColor.w * strength * alpha);
}

// ---- 地表（2026-11-17）：打破地形贴图的重复 ----
// 地形图块要能随机拼接，每块的大块明暗都压平了，满屏是同一种细纹理，像墙纸一样重复（用户反馈视觉疲劳）。
// 这里在合成时按地图坐标加上连续的变化，跨图块不断开；并抹开图块接缝。只用于陆地，水面由水面着色器管。

// 图块接缝：每块的笔触在边上切断、深浅略有出入，铺开后能看出一张方格。贴着图块边约 9% 图块宽的一条，
// 与边对面镜像位置的颜色混合，越靠边混得越多、边上正好各半，两侧在接缝处连成一片。边对面是水的不混
static inline float3 blendTileSeams(float3 c, float2 rel, float2 slots, float2 slotOrigin,
	texture2d<float> groundTex, sampler groundSmp, texture2d<float> maskTex, sampler maskSmp)
{
	const float seam = 0.09;
	float2 cell = floor(rel);
	float2 inTile = rel - cell;
	float2 toEdge = min(inTile, 1.0 - inTile);
	float3 result = c;
	if(toEdge.x < seam)
	{
		float edge = inTile.x < 0.5 ? cell.x : cell.x + 1.0;
		float2 mirrorUV = windowToUV(float2(2.0 * edge - rel.x, rel.y), slots, slotOrigin);
		float w = 0.5 * smoothstep(seam, 0.0, toEdge.x) * (1.0 - maskTex.sample(maskSmp, mirrorUV).g);
		result = mix(result, groundTex.sample(groundSmp, mirrorUV).rgb, w);
	}
	if(toEdge.y < seam)
	{
		float edge = inTile.y < 0.5 ? cell.y : cell.y + 1.0;
		float2 mirrorUV = windowToUV(float2(rel.x, 2.0 * edge - rel.y), slots, slotOrigin);
		float w = 0.5 * smoothstep(seam, 0.0, toEdge.y) * (1.0 - maskTex.sample(maskSmp, mirrorUV).g);
		result = mix(result, groundTex.sample(groundSmp, mirrorUV).rgb, w);
	}
	return result;
}

// 大尺度变化：三层噪声给出十来个图块的大片明暗、三四个图块的斑块、一个多图块的细碎起伏，
// 另一层噪声分出干湿冷暖（干处偏暖偏浅、略褪色，湿处偏冷偏深）。amount 按地形取自雾云场的 A（岩石少，水面为 0）。
// 雪地另加顺风方向拉长的雪垄阴影（偏蓝）；岩浆地上的余烬裂缝成片地明暗起伏、慢慢呼吸
static inline float3 groundVariation(float3 c, float2 world, float t, float amount, texture2d<float> noiseTex, sampler noiseSmp)
{
	float big = noiseTex.sample(noiseSmp, world * 0.011 + float2(0.23, 0.71)).r;
	float mid = noiseTex.sample(noiseSmp, world * 0.037 + float2(0.61, 0.13)).g;
	float fine = noiseTex.sample(noiseSmp, world * 0.12 + float2(0.37, 0.89)).r;
	float light = (big - 0.5) * 0.24 + (mid - 0.5) * 0.18 + (fine - 0.5) * 0.1;
	float dry = smoothstep(0.25, 0.75, noiseTex.sample(noiseSmp, world * 0.019 + float2(0.83, 0.41)).g) * 2.0 - 1.0;

	// 雪：亮、不鲜艳的地面。雪上不加冷暖（偏黄像脏雪），只加雪垄
	float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
	float snow = smoothstep(0.68, 0.82, dot(c, float3(0.3, 0.59, 0.11))) * (1.0 - smoothstep(0.06, 0.16, sat));

	// 干湿：干处略亮、偏暖、褪色一点；湿处略暗、颜色更浓。不改色相——偏蓝偏紫在草地、碎石上都假（2026-11-17 离线对比）
	float3 v = c * (1.0 + light * amount);
	float lum = dot(v, float3(0.3, 0.59, 0.11));
	float wetness = saturate(-dry) * amount;
	float dryness = saturate(dry) * amount * (1.0 - snow);
	v = lum + (v - lum) * (1.0 + 0.3 * wetness - 0.2 * dryness);
	v *= (1.0 - 0.06 * wetness) * float3(1.0 + 0.1 * dryness, 1.0 + 0.06 * dryness, 1.0 - 0.05 * dryness);

	if(snow > 0.01)
	{
		const float2 windDir = float2(0.94, 0.34);
		float2 driftCoord = float2(dot(world, windDir) * 0.32, dot(world, float2(-windDir.y, windDir.x)) * 0.09);
		float drift = smoothstep(0.5, 0.85, noiseTex.sample(noiseSmp, driftCoord + float2(0.11, 0.57)).b);
		v = mix(v, v * float3(0.87, 0.91, 0.99), drift * 0.6 * snow * amount);
	}

	// 岩浆：发红的裂缝。热的一片裂缝亮起来、往橙黄走，冷的一片暗成深红，十几秒一呼吸
	float ember = saturate((c.r - c.b) * 3.0 - 0.6) * smoothstep(0.3, 0.55, c.r);
	if(ember > 0.01)
	{
		float heat = noiseTex.sample(noiseSmp, world * 0.05 + float2(t * 0.011, t * 0.007)).r;
		heat = smoothstep(0.25, 0.8, heat) * (0.8 + 0.2 * sin(t * 0.45 + big * 6.283));
		float3 glowing = v * (0.45 + 1.25 * heat) + float3(0.22, 0.08, 0.0) * heat * heat;
		v = mix(v, glowing, ember * amount);
	}
	return v;
}

// ---- 地表材质（2026-11-17）：按世界坐标铺的真实地表 ----
// 地形图块只告诉着色器“哪里是什么地形”（地形分布层：本地形、泥地、沙地的比重），颜色改从材质图集按地图坐标取，
// 跨图块连续、不重复。图集 8 行 × 4 列：行是材质组（与 TerrainId 0~7 一致：泥地、沙地、草地、雪地、沼泽、碎石、地下、岩浆），
// 列是该组的 4 种子材质（地形模组 tools/gen_v4.sh 生成，tools/materials.py 做成无缝并推出高度），RGB 颜色、A 高度。
// 一种地形 = 底子材质 + 成片的大斑 + 中等斑块 + 零星点缀，子材质交界按高度参差（石子、草尖先从土里露出来）；
// 再加大尺度的缓坡起伏（雪地加风吹出的雪垄），按游戏里的太阳打光，地表就有了真实的层次和光影。

// 每组的子材质覆盖率：x 大斑（第 1 列）、y 中斑（第 2 列）、z 点缀（第 3 列），w 是材质高度换成的起伏幅度（图块）。
// 按图集的行排：0~7 地形、8~9 阴煞地灵气草甸、10~11 海面浪纹（不按这里取）、12~19 另 8 种特殊地面（2026-12-18）
constant float4 setCoverage[20] = {
	float4(0.32, 0.28, 0.18, 0.10), // 泥地：黄土底，龟裂黏土、深色腐殖土、碎石浮土
	float4(0.28, 0.18, 0.14, 0.06), // 沙地：风纹细沙，粗砂贝壳、湿沙、沙丘草
	float4(0.34, 0.22, 0.20, 0.08), // 草地：茂草，干草三叶草、踩秃的土、苔藓蕨类
	float4(0.14, 0.24, 0.07, 0.08), // 雪地：粉雪，风壳雪脊（只零星几片，太多像揉皱的布）、薄雪露地、踩过的雪（灰脚印多了像脏水坑）
	float4(0.38, 0.30, 0.24, 0.08), // 沼泽：烂泥水洼，苔草墩、浅水芦苇、泥炭
	float4(0.30, 0.30, 0.16, 0.14), // 碎石：碎石坡，石板地衣、石土枯草、大石块
	float4(0.30, 0.24, 0.16, 0.12), // 地下：湿石地，碎石蘑菇、乱石、矿晶
	float4(0.34, 0.26, 0.16, 0.12), // 岩浆：玄武岩红裂缝，火山灰、绳状熔岩、硫磺焦土
	// 特殊地面（2026-11-19，tools/gen_v5.sh）：第一版 (0.32, 0.14, 0.16) 实机里几乎只剩灰烬底子，白骨残剑看不到，调高到零星可见
	float4(0.38, 0.22, 0.22, 0.10), // 阴煞地（被诅咒的大地）：灰烬死土，焦土枯草、白骨残剑、碎石纸钱
	float4(0.30, 0.20, 0.24, 0.06), // 灵气草甸（魔法平原）：玉青灵草，零星灵花、灵脉微光的苔地、灵草露珠
	float4(0.0), float4(0.0),       // 海面浪纹两行
	// 另 8 种特殊地面（2026-12-18，h3_art_design/map-decor-inkcolor-2026-12-18/tools/special.py）
	float4(0.40, 0.24, 0.34, 0.06), // 灵草地（三叶草地）：三叶灵草，白花簇、湿润深草、露珠小花（白花、小花多铺些，不然和草地分不开，12-18 实机）
	float4(0.34, 0.24, 0.18, 0.06), // 瘴雾（邪恶迷雾）：阴湿泥地罩紫雾，翻卷瘴气、腐叶黑水洼、枯枝毒菌
	float4(0.30, 0.28, 0.22, 0.03), // 顺灵风（顺风，海上）：青绿细浪，白浪花、深水风纹、零星浪沫
	float4(0.34, 0.24, 0.20, 0.10), // 地火原（火焰之地）：焦黑龟裂土，地火裂缝、火山灰余烬、小火苗
	float4(0.26, 0.30, 0.16, 0.08), // 清灵圣地（神圣之地）：玉白石板，莲纹浮雕、青苔旧石、落叶小花
	float4(0.46, 0.30, 0.32, 0.06), // 清灵溪（清澈池塘）：湿草苔藓，清潭卵石、浅溪卵石滩、小水洼（清潭、水洼多铺些，12-18 实机一块 6×4 里看不到水）
	float4(0.34, 0.26, 0.18, 0.05), // 灵云薄雾（魔法云）：薄雾草地，祥云、雾笼草地、小朵白云
	float4(0.36, 0.30, 0.20, 0.14)  // 乱石原（岩石地带）：赭灰碎石，大石岩板、砾石干草、半埋大石
};
// 靠近山脚时加多的子材质（1~3 列）：碎石、乱石这类
constant int mountainSub[20] = {3, 1, 3, 2, 3, 3, 2, 1, 3, 1, 1, 1, 3, 3, 3, 1, 3, 2, 3, 3};

// ---- 特殊地面（2026-11-19；2026-12-18 加齐 10 种）----
// 地形场 R 的低 7 位 = 地形 + 11 × 特殊地面种类，最高位是小岛（见 IScreenHandler::setMapTerrainField）。
// 种类：1 阴煞地、2 灵气草甸、3 灵草地、4 瘴雾、5 顺灵风（海上）、6 地火原、7 清灵圣地、8 清灵溪、9 灵云薄雾、10 乱石原
constant int specialKindCount = 11;
constant int specialWinds = 5;
// 各种特殊地面外轮廓那道淡墨线的深浅（阴煞地、地火原重，草地一类淡）
constant float specialInk[11] = {0.0, 1.0, 0.5, 0.45, 0.8, 0.0, 1.0, 0.6, 0.55, 0.35, 0.85};
// 各种特殊地面吃不吃 H3 色系（见 h3Share）：长在草地上的几种（灵气草甸、灵草地、清灵圣地、清灵溪、灵云薄雾）跟草地一起加艳、往绿推，
// 不然在加艳后的草地中间显得灰一截（2026-12-18 实机：灵草地整块发灰）；阴煞地、瘴雾、地火原、乱石原保持原样
constant float specialH3[11] = {0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 0.0};

static inline int fieldCode(texture2d<float> terrainTex, uint2 tile)
{
	return int(terrainTex.read(tile).r * 255.0 + 0.5);
}

// 图块的地形：0~9 与 TerrainId 一致，模组新增的地形是 15（与 2026-12-18 前的写法一致，下面的判断都按它写）
static inline int codeTerrain(int code)
{
	int t = (code & 127) % 11;
	return t == 10 ? 15 : t;
}

static inline int codeSpecial(int code)
{
	return (code & 127) / 11;
}

// 特殊地面种类 → 材质图集的行（1、2 是第 8、9 行，3~10 接在两行海面后面，第 12~19 行）
static inline int specialSet(int kind)
{
	return kind <= 2 ? 7 + kind : 9 + kind;
}

struct SpecialField
{
	float w[11]; // 每种特殊地面在这一点的比重（四周图块双线性插值），w[0] 不用
};

// 四周图块的特殊地面种类按地图坐标双线性插值（2026-11-19）：每种在其中为 1，出了边界约半个图块淡到 0。
// 阴气、灵气这些按它的浓淡画，不按图块一刀切
static inline SpecialField specialGroundField(float2 world, constant Params & P, texture2d<float> terrainTex)
{
	SpecialField field;
	for(int k = 0; k < specialKindCount; ++k)
		field.w[k] = 0.0;
	float2 p = world - 0.5;
	float2 base = floor(p);
	float2 f = p - base;
	for(int k = 0; k < 4; ++k)
	{
		float2 offset = float2(float(k & 1), float(k >> 1));
		uint2 tile = uint2(clamp(base + offset, float2(0.0), P.terrain.zw - 1.0));
		int kind = min(codeSpecial(fieldCode(terrainTex, tile)), specialKindCount - 1);
		float w = (offset.x > 0.5 ? f.x : 1.0 - f.x) * (offset.y > 0.5 ? f.y : 1.0 - f.y);
		field.w[kind] += w;
	}
	return field;
}

// ---- 图块边上材质对不上时的软过渡（2026-11-21）----
// 有的地图图块之间没按 H3 规则放过渡帧（如“H3海贼王（直播版）”：一格雪地、泥地、草地直接放在沙地中间，地面层约 3.5% 的
// 图块边两侧对不上；按规则拼的“世界”“寻找圣杯”等为 0），两边的地形分布在图块边上不连续，材质沿格线切成一个个方块
// （用户 2026-11-21 截图）。这里在图块边两侧对不上时，沿一条按噪声左右摆动的交界线把两边的材质组成软软地混过去；
// 两边对得上（正常的地图）时不起作用
constant float seamBand = 0.07;   // 软边半宽（图块）：与正常过渡帧里的交界差不多软，宽了像一团糊
constant float seamWobble = 0.24; // 交界线按噪声左右摆动的幅度（图块）；seamBand + seamWobble 要小于半个图块
constant float seamProbe = 0.03;  // 在图块边两侧贴边取样的距离（图块），要大于缓存的半个像素

// 一点的材质组成：8 个地形材质组和两个特殊地面槽位各占多少，归一到和为 1。own 是这一点所在图块的本地形（codeTerrain），
// 分布图 R 是它的比重、G 泥地、B 沙地，1 − A 是特殊地面（specialSplit 分到这一点比重最大的两种特殊地面，w[8]、w[9]，
// 各取哪一行材质见 specialSet）。总比重不到 minSum 时返回 false
static inline bool splatComposition(float4 s, int own, float2 specialSplit, float minSum, thread float * w)
{
	for(int k = 0; k < 10; ++k)
		w[k] = 0.0;
	float2 special = saturate(1.0 - s.a) * specialSplit;
	float r = own <= 7 ? s.r : 0.0;
	float sum = r + s.g + s.b + special.x + special.y;
	if(sum < minSum)
		return false;
	if(own <= 7)
		w[own] += r / sum;
	w[0] += s.g / sum;
	w[1] += s.b / sum;
	w[8] += special.x / sum;
	w[9] += special.y / sum;
	return true;
}

// 地图坐标 pos 所在图块的本地形（codeTerrain）
static inline int terrainOwnAt(float2 pos, constant Params & P, texture2d<float> terrainTex)
{
	uint2 tile = uint2(clamp(floor(pos), float2(0.0), P.terrain.zw - 1.0));
	return codeTerrain(fieldCode(terrainTex, tile));
}

static inline float2 hash22(float2 p)
{
	float3 p3 = fract(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.xx + p3.yz) * p3.zy);
}

// 图集一格里的一点：local 以格为单位，可以是任意实数（取小数部分环绕）。四周的环绕边保证线性取样跨过格边也连续
static inline float4 atlasTexel(texture2d<float> atlasTex, sampler atlasSmp, constant Params & P, int cellIndex, float2 local)
{
	float cell = P.atlas.z;
	float gutter = P.atlas.w;
	float2 origin = float2(float(cellIndex % 4), float(cellIndex / 4)) * cell + gutter;
	return atlasTex.sample(atlasSmp, (origin + fract(local) * (cell - 2.0 * gutter)) / P.atlas.xy, level(0.0));
}

// 小岛（2026-12-06）：地形场 R 的最高位，地图缓存按整块陆地的面积标（不超过 256 个图块的算岛），水面跟着离它最近的那块陆地。
// 按四周图块双线性插值，岛边与大陆岸的色带、笔触之间过渡约一个图块
static inline float isleField(float2 world, constant Params & P, texture2d<float> terrainTex)
{
	float2 p = world - 0.5;
	float2 base = floor(p);
	float2 f = p - base;
	float result = 0.0;
	for(int k = 0; k < 4; ++k)
	{
		float2 offset = float2(float(k & 1), float(k >> 1));
		uint2 tile = uint2(clamp(base + offset, float2(0.0), P.terrain.zw - 1.0));
		float w = (offset.x > 0.5 ? f.x : 1.0 - f.x) * (offset.y > 0.5 ? f.y : 1.0 - f.y);
		result += w * (int(terrainTex.read(tile).r * 255.0 + 0.5) >= 128 ? 1.0 : 0.0);
	}
	return result;
}

// 到最近陆地图块（整格方块）边的真实距离（图块）：在周围 5×5 个图块里找，2 图块以内准，找不到返回 3（2026-12-07 第四轮）。
// 离岸距离图只在图块中心有值、线性插值，两格宽的海峡里两个中心都离岸 1 格，插出来整条是平的，海峡中间（真离岸 1 格）也当贴岸；
// 这里直接量到陆地方块，海峡中间是 1。地形 8 是水面（codeTerrain）；地图外的格子不算陆地
static inline float landBoxDistance(float2 world, constant Params & P, texture2d<float> terrainTex)
{
	float2 c = floor(world);
	float best = 3.0;
	for(int dy = -2; dy <= 2; ++dy)
	{
		for(int dx = -2; dx <= 2; ++dx)
		{
			float2 t = c + float2(float(dx), float(dy));
			if(t.x < 0.0 || t.y < 0.0 || t.x > P.terrain.z - 1.0 || t.y > P.terrain.w - 1.0)
				continue;
			if(codeTerrain(fieldCode(terrainTex, uint2(t))) == 8)
				continue;
			float2 q = max(max(t - world, world - (t + 1.0)), 0.0);
			best = min(best, length(q));
		}
	}
	return best;
}

// 海面浪纹（2026-12-07）：图集最后两行（第 10、11 行）放四张无缝的浪纹（深海浪线、细浪纹、岛边碎浪、岸边白沫网），
// 第 i 张在 ((i % 2) × 2 格, 10 + i / 2 行) 处，从左上角起横排原尺寸（128 像素一图块）和缩小一半、四分之一的两级，
// 各带 seaTexPad 像素环绕的边（地形模组 tools/materials.py 的 water_row）。
// 图集没有 mipmap：缓存在缩放 32 时一图块 64 像素，按原尺寸取样就是隔一个取一个，细墨线断成一团团。
// 同日第二轮：贴图从 384 见方改成 768×512（6×4 图块）——一图块多长的浪线在 384 的拼图里被块边截断，实机一片短碎道
constant float seaTexPad = 4.0;
constant float seaTexPxPerTile = 128.0;
constant float2 seaTexSize = float2(768.0, 512.0); // 四张都是这么大，tools/sea_detail.py 的 SIZE

// 一张浪纹第 lvl 级在 uv（以这张浪纹的周期为单位）处的值；index 是第几张（0~3），sizePx 是原尺寸的宽高
// 图集相对原尺寸的倍数（2026-12-27）：小内存档图集长宽减半，格子四周环绕边（原尺寸 8 像素）跟着传进来，按它换算上面这些像素常数
static inline float atlasScale(constant Params & P)
{
	return P.atlas.w / 8.0;
}

static inline float3 seaTexel(texture2d<float> atlasTex, sampler atlasSmp, constant Params & P, int index, float2 sizePx, int lvl, float2 uv)
{
	float s = atlasScale(P);
	float pad = seaTexPad * s;
	float2 size = sizePx * s;
	float x = pad;
	for(int k = 0; k < lvl; ++k)
		x += size.x / float(1 << k) + 2.0 * pad;
	float2 origin = float2(float(index % 2) * 2.0, 10.0 + float(index / 2)) * P.atlas.z + float2(x, pad);
	return atlasTex.sample(atlasSmp, (origin + fract(uv) * (size / float(1 << lvl))) / P.atlas.xy, level(0.0)).rgb;
}

// 六边形随机铺贴（同 hexMaterial），格子按地图坐标排、几张浪纹共用：三个顶点各给一个随机错位（图块），权重按到顶点的距离
struct SeaHex
{
	float2 offset[3];
	float3 weight;
	float restore; // 按权重还原方差：Σw / √Σw²
};

static inline SeaHex seaHexAt(float2 pos, float salt)
{
	SeaHex h;
	float2 g = pos * 0.3; // 一格约 3.3 图块（第二轮 0.45：接缝多，长浪线被切短）
	float2 sk = float2(g.x - g.y * 0.57735, g.y * 1.1547);
	float2 b = floor(sk);
	float2 f = sk - b;
	bool up = f.x + f.y > 1.0;
	float3 w = up ? float3(f.x + f.y - 1.0, 1.0 - f.y, 1.0 - f.x) : float3(1.0 - f.x - f.y, f.x, f.y);
	w = pow(max(w, 0.0), 6.0); // 比地表材质收得更窄：两层墨线叠在一起就成了一团
	h.offset[0] = hash22((up ? b + 1.0 : b) + salt) * 8.0;
	h.offset[1] = hash22(b + float2(1.0, 0.0) + salt) * 8.0;
	h.offset[2] = hash22(b + float2(0.0, 1.0) + salt) * 8.0;
	float wsum = w.x + w.y + w.z;
	h.weight = w / wsum;
	h.restore = wsum / sqrt(dot(w, w));
	return h;
}

// 一张浪纹在 pos（图块）处铺好的值（比值 1 落在 0.5）。lod 是缓存一像素对应几个原尺寸纹素的 log2，相邻两级插值
static inline float3 seaInk(texture2d<float> atlasTex, sampler atlasSmp, constant Params & P, int index, float2 sizePx, float2 pos, SeaHex h, float lod)
{
	int lo = min(int(lod), 1);
	float mixHi = saturate(lod - float(lo));
	float2 periodTiles = sizePx / seaTexPxPerTile;
	float3 blended = float3(0.0);
	for(int k = 0; k < 3; ++k)
	{
		float2 uv = (pos + h.offset[k]) / periodTiles;
		float3 a = seaTexel(atlasTex, atlasSmp, P, index, sizePx, lo, uv);
		if(mixHi > 0.001)
			a = mix(a, seaTexel(atlasTex, atlasSmp, P, index, sizePx, lo + 1, uv), mixHi);
		blended += a * h.weight[k];
	}
	return 0.5 + (blended - 0.5) * h.restore;
}

// 色带：离岸线 d 图块处的底色
static inline float3 seaRamp(constant float3 * ramp, float d)
{
	d = clamp(d, 0.0, seaRampAt[seaRampNodes - 1]);
	for(int i = 1; i < seaRampNodes; ++i)
		if(d <= seaRampAt[i])
			return mix(ramp[i - 1], ramp[i], (d - seaRampAt[i - 1]) / (seaRampAt[i] - seaRampAt[i - 1]));
	return ramp[seaRampNodes - 1];
}

// 六边形随机铺贴（Heitz & Neyret 2018 的思路）：在三角网格的三个顶点上各取一个随机错位的样本，按到顶点的距离混合，
// 再按权重还原方差（不然混合处发灰发糊）。同一张材质铺满地图也看不出周期；不旋转，免得画上的光影朝向乱掉
// detail：笔触纹理相对材质平均色的起伏保留多少（地表用 groundDetail，海面用 1，水光不压）
static inline float4 hexMaterial(texture2d<float> atlasTex, sampler atlasSmp, constant Params & P, int cellIndex, float2 uv, float detail)
{
	float2 g = uv * 1.7;
	float2 sk = float2(g.x - g.y * 0.57735, g.y * 1.1547);
	float2 b = floor(sk);
	float2 f = sk - b;
	bool up = f.x + f.y > 1.0;
	float2 v0 = up ? b + 1.0 : b;
	float3 w = up ? float3(f.x + f.y - 1.0, 1.0 - f.y, 1.0 - f.x) : float3(1.0 - f.x - f.y, f.x, f.y);
	w = pow(max(w, 0.0), 4.0);
	float salt = float(cellIndex) * 7.13;
	float4 a0 = atlasTexel(atlasTex, atlasSmp, P, cellIndex, uv + hash22(v0 + salt));
	float4 a1 = atlasTexel(atlasTex, atlasSmp, P, cellIndex, uv + hash22(b + float2(1.0, 0.0) + salt));
	float4 a2 = atlasTexel(atlasTex, atlasSmp, P, cellIndex, uv + hash22(b + float2(0.0, 1.0) + salt));
	float wsum = w.x + w.y + w.z;
	float4 blended = (a0 * w.x + a1 * w.y + a2 * w.z) / wsum;
	float4 mean = P.cellMean[cellIndex];
	float4 result = mean + (blended - mean) * (wsum / sqrt(dot(w, w)));
	// 只收颜色的起伏（detail），高度（a）照旧：斑块交界、缓坡打光都靠它
	result.rgb = mean.rgb + (result.rgb - mean.rgb) * detail;
	return result;
}

// 按高度混合：子材质的覆盖度 cover 越高越能盖过底子；交界处底子里高起的颗粒先露出来，交界参差，不是一圈柔边
static inline float heightBlend(float baseHeight, float layerHeight, float cover)
{
	return smoothstep(-0.32, 0.32, (layerHeight + cover * 1.6 - 0.8) - baseHeight);
}

// 一组地表材质在地图坐标 world 处的颜色（rgb）与高度（a，0~1）。mountain：离山多近，shore：离水多近（都 0~1）
static inline float4 terrainMaterial(int set, float2 world, float mountain, float shore, constant Params & P,
	texture2d<float> atlasTex, sampler atlasSmp, texture2d<float> noiseTex, sampler noiseSmp)
{
	float2 uv = world / P.terrain.y;
	int base = set * 4;
	float4 m = hexMaterial(atlasTex, atlasSmp, P, base, uv, groundDetail);

	// 子材质分布：大斑约 6 个图块（带扭曲，边缘不圆）、中斑约 2.5 个图块、点缀不到一个图块
	float2 salt = float2(float(set) * 0.173, float(set) * 0.291);
	float2 warp = (noiseTex.sample(noiseSmp, world * 0.05 + salt + float2(0.5, 0.2)).rg - 0.5) * 1.2;
	float n1 = noiseTex.sample(noiseSmp, (world + warp) * 0.021 + salt).r;
	float n2 = noiseTex.sample(noiseSmp, (world + warp * 0.5) * 0.05 + salt + float2(0.41, 0.07)).g;
	float n3 = noiseTex.sample(noiseSmp, world * 0.07 + salt + float2(0.19, 0.63)).b;

	float3 cover = setCoverage[set].xyz;
	int bias = mountainSub[set] - 1;
	cover[bias] += mountain * 0.35;
	if(set == 1)
		cover.y += shore * 0.6; // 沙地靠水处多湿沙

	// 斑块边缘留得宽一些：覆盖度从 0 到 1 有一大段过渡，交界由高度参差决定，不是一刀切
	float3 masks = float3(smoothstep(0.84 - cover.x * 1.2, 1.12 - cover.x * 1.2, n1),
		smoothstep(0.84 - cover.y * 1.2, 1.12 - cover.y * 1.2, n2),
		smoothstep(0.88 - cover.z * 1.1, 1.08 - cover.z * 1.1, n3));

	for(int k = 0; k < 3; ++k)
	{
		if(masks[k] < 0.01)
			continue;
		float4 layer = hexMaterial(atlasTex, atlasSmp, P, base + k + 1, uv * (1.0 + 0.11 * float(k)) + float2(0.37, 0.61) * float(k + 1), groundDetail);
		// 斑块和底子的明度差按 groundPatch 收：整块按比例提亮或压暗，色相、彩度比例不变（泥斑还是土黄，只是不再比草地亮一截）；
		// 颜色差另按 groundPatchColor 往“同明度的底子色”收。高度照旧，交界的参差不变
		float3 baseMean = P.cellMean[base].rgb;
		float3 layerMean = P.cellMean[base + k + 1].rgb;
		float baseLum = max(dot(baseMean, float3(0.299, 0.587, 0.114)), 1e-3);
		float layerLum = max(dot(layerMean, float3(0.299, 0.587, 0.114)), 1e-3);
		float targetLum = baseLum + (layerLum - baseLum) * groundPatch;
		layer.rgb *= targetLum / layerLum;
		layer.rgb += (baseMean * (targetLum / baseLum) - layerMean * (targetLum / layerLum)) * (1.0 - groundPatchColor);
		m = mix(m, layer, heightBlend(m.a, layer.a, masks[k]));
	}
	return m;
}

// 流动的雾：雾云场的 G 说这里生雾多少（山脚、林地、水边、沼泽浓），两层顺风飘移的低频噪声把它撕成一缕一缕；
// 只贴着地面：可见表面离地越高雾越淡，树根、山脚埋在雾里，树冠、山峰露出来
static inline float fogAt(float2 world, float t, float mist, float height, texture2d<float> noiseTex, sampler noiseSmp)
{
	const float2 windDir = float2(0.94, 0.34);
	float f1 = noiseTex.sample(noiseSmp, (world - windDir * (t * 0.10)) * 0.085).r;
	float f2 = noiseTex.sample(noiseSmp, (world - windDir * (t * 0.17)) * 0.21 + float2(0.31, 0.67)).g;
	float wisps = smoothstep(0.3, 0.85, f1 * 0.62 + f2 * 0.38);
	return mist * (0.12 + 0.88 * wisps) * exp(-height / 0.4);
}

// 云的形状：三层噪声，大团的云块带着碎边
static inline float cloudShape(float2 p, texture2d<float> noiseTex, sampler noiseSmp)
{
	float a = noiseTex.sample(noiseSmp, p * 0.055).g;
	float b = noiseTex.sample(noiseSmp, p * 0.13 + float2(0.41, 0.17)).r;
	float c = noiseTex.sample(noiseSmp, p * 0.37 + float2(0.73, 0.29)).a;
	return a * 0.55 + b * 0.3 + c * 0.15;
}

// 只取最粗的一层：云影、迎光面这类只要大致形状的地方用，一次取样
static inline float cloudShapeCoarse(float2 p, texture2d<float> noiseTex, sampler noiseSmp)
{
	return noiseTex.sample(noiseSmp, p * 0.055).g * 0.55 + 0.225;
}

// 云量 cover 越大，云越厚、越连成片。天上处处是 0.35（稀疏的几朵），山周围到 1。
// 只在噪声高处成团、团与团之间留出大片空隙（2026-11-17 用户先嫌云太密挡东西，调稀后又说天上没有云了）
static inline float cloudDensity(float shape, float cover)
{
	return smoothstep(0.66 - 0.16 * cover, 0.84 - 0.1 * cover, shape) * smoothstep(0.0, 0.2, cover);
}

// 静止物件 s 与摇摆物件 tree（都是预乘 alpha）按前后关系叠起来：front 是盖在树前面的静止物件的覆盖度。
// 静止物件层是树前、树后两份叠在一起的，按覆盖度拆回两份再夹着树叠：前 + 树 + 后。
// 2026-12-18 前是在“树在上”“静止在上”两种叠法之间按 front 混：前面的物件半透明时（轮廓的抗锯齿边、炊烟、光晕）
// 覆盖度被乘了两遍，边缘啃掉一圈、透出后面的树
static inline float4 stackObjects(float4 s, float4 tree, float front)
{
	float4 ahead = s * min(1.0, front / max(s.a, 0.001));
	return ahead + tree * (1.0 - ahead.a) + (s - ahead) * (1.0 - tree.a);
}

// ---- 天气（2026-11-18）：大块云影、阵雨、热浪、瘴气 ----

// 大块云影的形状：一片片十几个图块大的云影顺风缓缓飘过全图（约一分钟飘过一屏），边缘被扭得不规则。
// 云本身在镜头之上看不见，只看见影子扫过地面。MapParticles::cloudShape 在 CPU 上按同一公式算阵雨落在哪，两边必须一致
static inline float bigCloudShape(float2 world, float t, texture2d<float> noiseTex, sampler noiseSmp)
{
	const float2 cloudWind = float2(0.94, 0.34);
	float2 p = world - cloudWind * (t * 0.3);
	float warp = noiseTex.sample(noiseSmp, p * 0.02 + float2(0.31, 0.77)).r;
	return noiseTex.sample(noiseSmp, p * 0.0085 + float2(warp * 0.06, 0.13)).g * 0.75
		+ noiseTex.sample(noiseSmp, p * 0.031 + float2(0.57, 0.21)).r * 0.25;
}

// 阵雨：只有一部分云下雨（另一层更慢、更大的噪声挑出来），雨下在云影最浓的那一块。与 MapParticles::showerAt 一致
static inline float showerAt(float2 world, float t, float shape, texture2d<float> noiseTex, sampler noiseSmp)
{
	const float2 cloudWind = float2(0.94, 0.34);
	float2 p = world - cloudWind * (t * 0.3);
	float rainy = noiseTex.sample(noiseSmp, p * 0.0045 + float2(0.71, 0.37)).r;
	return smoothstep(0.56, 0.66, shape) * smoothstep(0.46, 0.58, rainy);
}

// 雨点打在水面上：两层错开的网格，每格按自己的周期落一滴，打出一圈向外扩散、渐淡的涟漪，落点先溅起一个亮点。
// 落点留在格子中间，涟漪扩到最大也不出格，所以每层只看本格。rain 越大，每个周期落雨的格子越多
// pixel：一个缓存像素是多少图块，涟漪的线宽至少一个多像素
static inline float rainRipples(float2 world, float t, float rain, float pixel)
{
	const float cell = 0.5; // 图块
	float result = 0.0;
	for(int layer = 0; layer < 2; ++layer)
	{
		float2 g = world / cell + float2(0.5, 0.37) * float(layer);
		float2 id = floor(g);
		float2 f = g - id;
		float2 h = hash22(id + float(layer) * 17.0);
		float period = 0.8 + 0.7 * h.x;
		float clock = t / period + h.y;
		float cycle = floor(clock);
		float phase = clock - cycle;
		float2 drop = hash22(id * 1.7 + float2(cycle * 0.37, float(layer) * 3.1));
		if(drop.x > rain)
			continue;
		float2 center = 0.3 + 0.4 * hash22(id * 2.3 + cycle * 0.71);
		float d = length(f - center);
		float radius = 0.28 * sqrt(phase);
		float width = max(0.045, 1.6 * pixel / cell);
		float ring = (1.0 - smoothstep(0.0, width, abs(d - radius))) * (1.0 - phase) * (1.0 - phase);
		float splash = (1.0 - smoothstep(0.0, 0.07, d)) * (1.0 - smoothstep(0.0, 0.15, phase));
		result += ring + splash * 0.8;
	}
	return result;
}

// ---- 英雄走过留下的印（2026-11-18 蹄印；2026-12-18 步行修士的鞋印、草地上踩倒的草）----
// 原版骑马英雄每隔一段踩一对蹄印（左右各一个，前后错开半步）；步行英雄左右脚交替，一只一只的鞋印（前掌、后跟两个椭圆，中间收腰）。
// 沙地、雪地上是浅浅的凹坑：朝着太阳的那面坑壁背光、暗，对面的坑壁迎光、略亮，坑沿有一圈被踩出来的土（雪）；
// 印底下还有一片淡淡压暗的“踩乱的地”，一路连成一条看得出来的路（单靠几像素大的印，在有纹理的地面上看不出来，2026-11-18 实机）。
// 沙地上是偏暖的深色，雪地上是偏蓝的影子。草地上不留坑：踩倒的草顺着走向伏下去，露出浅黄的草茎，连成一溜发亮发黄的带子，
// 脚落处的草压实了、暗一些；十几秒里草弹回来，带子变窄变淡。只在印的外接矩形里的像素才找，每个印先按距离跳过。
// 参数编码（MapLayerCompositor::setObjectEffects）：z = 走向角 + 10 × 形状（0 蹄、1 鞋），w = 浓淡 + 2 × 地面（0 沙、1 雪、2 草）
constant float printSize = 1.0;      // 鞋印、蹄印整体放大多少
constant float printDepth = 0.85;    // 沙、雪上坑的深浅
constant float grassFlatten = 0.85;  // 踩倒的草提亮、发黄的程度
constant float grassFlatWidth = 0.20; // 踩倒的草的带子每只脚往两边各宽多少（图块）
constant float grassPress = 0.45;    // 脚落处压实的草变暗的程度
constant float grassStreak = 0.45;   // 伏倒的草一丝丝的明暗有多分明（0 为平涂）

// 一个椭圆坑：中心在 c 的反方向（c 是像素离坑中心的位移），沿走向、横向半轴 radius（图块）。坑里越靠中间越深，坑壁按朝向太阳明暗
static inline void printDent(float2 c, float2 dir, float2 side, float2 radius, float alpha, float2 toSun,
	thread float & dent, thread float & lit, thread float & rim)
{
	float2 q = float2(dot(c, dir) / radius.x, dot(c, side) / radius.y);
	float e = length(q);
	if(e > 1.4)
		return;
	float here = (1.0 - smoothstep(0.7, 1.0, e)) * alpha;
	float2 wall = e > 1e-3 ? -(dir * q.x + side * q.y) / e : float2(0.0);
	// 坑壁朝着太阳的程度：坑里离太阳近的一侧坑壁背光
	float facing = dot(wall, toSun) * smoothstep(0.3, 0.9, e);
	dent = max(dent, here * (0.8 - 0.2 * facing));
	lit = max(lit, here * saturate(facing) * 0.5);
	rim = max(rim, smoothstep(0.9, 1.05, e) * (1.0 - smoothstep(1.05, 1.35, e)) * alpha);
}

static inline float3 footprints(float3 color, float2 world, constant Params & P)
{
	if(any(world < P.printBox.xy) || any(world > P.printBox.zw))
		return color;

	// 太阳在地面上的方向（地图坐标 y 朝南，屏幕 y 朝上）
	float2 toSun = float2(P.sun.x, -P.sun.y);
	toSun = length(toSun) > 1e-3 ? normalize(toSun) : float2(0.0, -1.0);

	float sandDent = 0.0;
	float snowDent = 0.0;
	float grassDent = 0.0;
	float sandChurn = 0.0;
	float snowChurn = 0.0;
	float grassFlat = 0.0;
	float flatAlong = 0.0;  // 踩倒最狠的那一溜里，这个像素沿走向、横向的坐标（画伏倒的草丝）
	float flatAcross = 0.0;
	float rim = 0.0;
	float lit = 0.0;
	int count = int(P.lightInfo.y);
	for(int i = 0; i < count; ++i)
	{
		float4 fp = P.prints[i];
		float2 d = world - fp.xy;
		if(abs(d.x) > 0.4 || abs(d.y) > 0.4)
			continue;
		float ground = floor(fp.w * 0.5);
		if(ground > 2.5)
			continue; // 河里的涟漪画在河面上（waterRipples）
		float alpha = fp.w - 2.0 * ground;
		float shape = round(fp.z * 0.1);
		float angle = fp.z - 10.0 * shape;
		float2 dir = float2(cos(angle), sin(angle));
		float2 side = float2(-dir.y, dir.x);
		float along = dot(d, dir);
		float across = dot(d, side);

		if(ground > 1.5)
		{
			// 踩倒的草：顺着走向拉长的一溜，前后几步连起来；草弹回去时带子跟着变窄
			float width = grassFlatWidth * (0.55 + 0.45 * alpha);
			float flatHere = (1.0 - smoothstep(0.3, 1.0, length(float2(along / 0.42, across / width)))) * alpha;
			if(flatHere > grassFlat)
			{
				grassFlat = flatHere;
				flatAlong = along;
				flatAcross = across;
			}
		}
		else
		{
			// 踩乱的地：顺着走向拉长的一片，相邻几步连起来
			float churn = (1.0 - smoothstep(0.35, 1.0, length(float2(along / 0.30, across / 0.22)))) * alpha;
			if(ground < 0.5)
				sandChurn = max(sandChurn, churn);
			else
				snowChurn = max(snowChurn, churn);
		}

		float dent = 0.0;
		float litHere = 0.0;
		float rimHere = 0.0;
		if(shape < 0.5)
		{
			// 一对蹄印：沿走向半长 0.09、横向半宽 0.065 个图块（比真实的马蹄夸张，原版一个图块才 32 像素）
			for(int k = 0; k < 2; ++k)
			{
				float s = k == 0 ? -1.0 : 1.0;
				printDent(d - dir * (0.08 * s) - side * (0.12 * s), dir, side, float2(0.09, 0.065) * printSize, alpha, toSun, dent, litHere, rimHere);
			}
		}
		else
		{
			// 一只鞋印：前掌长圆、后跟小圆，人身量约 1.8 个图块，脚长取 0.23 个图块
			printDent(d - dir * (0.035 * printSize), dir, side, float2(0.08, 0.045) * printSize, alpha, toSun, dent, litHere, rimHere);
			printDent(d + dir * (0.075 * printSize), dir, side, float2(0.042, 0.037) * printSize, alpha, toSun, dent, litHere, rimHere);
		}
		if(ground > 1.5)
		{
			// 草地上没有坑壁的明暗、坑沿
			grassDent = max(grassDent, dent);
			continue;
		}
		// 前掌、后跟交界处一个的坑沿落在另一个坑里，不画
		rim = max(rim, rimHere * (1.0 - saturate(dent * 1.5)));
		lit = max(lit, litHere);
		if(ground > 0.5)
			snowDent = max(snowDent, dent);
		else
			sandDent = max(sandDent, dent);
	}
	// 草地、雪地的印只落在真是草、真是雪的像素上：草地图块里的泥斑、和地形交界处露出的泥土上，按沙地的坑画（2026-12-18 实机：
	// 踩痕盖到泥斑上会把泥染成黄绿色，雪地边上露出的泥土上是一团灰蓝）。绿得多的才算草，又亮又不艳的才算雪
	float leafy = saturate((color.g - max(color.r, color.b)) * 8.0);
	float snowy = saturate((min(color.r, min(color.g, color.b)) - 0.5) * 5.0) * saturate(1.0 - (max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b))) * 4.0);
	sandDent = max(sandDent, max(grassDent * (1.0 - leafy), snowDent * (1.0 - snowy)));
	sandChurn = max(sandChurn, snowChurn * (1.0 - snowy));
	grassDent *= leafy;
	grassFlat *= leafy;
	snowDent *= snowy;
	snowChurn *= snowy;

	color *= 1.0 - 0.10 * sandChurn;
	color = mix(color, color * float3(0.86, 0.90, 0.98), snowChurn * 0.6);
	color = mix(color, color * float3(0.56, 0.48, 0.40), sandDent * printDepth);
	color = mix(color, color * float3(0.62, 0.72, 0.92), snowDent * printDepth);
	color += (rim * 0.06 + lit * 0.05) * float3(1.0, 0.98, 0.94);

	// 草地：伏倒的草露出浅黄的草茎、反光更亮，顺着走向一丝丝的；脚落处压实的草暗一些。
	// 草丝在图块缩得很小时会挤成摩尔纹，按屏幕上一个像素跨过几道草丝淡掉
	float phase = flatAcross * 150.0 + sin(flatAlong * 11.0) * 1.2;
	float streak = 1.0 - grassStreak * (0.5 + 0.5 * sin(phase)) * saturate(1.0 - fwidth(phase) * 0.5);
	float grey = dot(color, float3(0.30, 0.59, 0.11));
	float3 straw = grey * float3(1.25, 1.20, 0.85) + 0.08;
	color = mix(color, straw, grassFlat * grassFlatten * streak);
	color = mix(color, color * float3(0.74, 0.80, 0.70), grassDent * grassPress);
	return color;
}

// ---- 河里的涟漪（2026-12-19）：英雄蹚水，每一脚在河面上泛开一两圈，顺着水流漂走 ----
// 印的数组里地面为 3 的是涟漪（MapViewCache::addRipple）：w = 剩下的寿命比例 + 6，z = 水流角 + 10 × (种类 + 3 × 不漂)，
// 种类 0 走着的一脚、1 踩进水的一脚（大一圈、带一团白沫）、2 站在水里不动泛的一圈（淡）。
// 画在河带上、乘水面掩码：出了水面（沙岸、墨岸）截住。外沿一道留白、里侧一道淡墨，像勾出来的水圈
constant float rippleStepLife = 1.3;     // 多久散尽（秒），与 MapViewCache 的 rippleStepLife 等一致
constant float rippleSplashLife = 1.8;
constant float rippleIdleLife = 2.4;
constant float rippleReach = 0.30;       // 最后多大（横向半径，图块）
constant float rippleSplashReach = 0.46;
constant float rippleIdleReach = 0.26;
constant float rippleSquash = 0.8;       // 俯视略扁：竖向半径是横向的几成
constant float rippleLight = 1.3;        // 外沿留白的浓度
constant float rippleInk = 0.6;          // 里侧淡墨的浓度
constant float rippleFoam = 0.8;         // 落脚处一团白沫的浓度

static inline float3 waterRipples(float3 color, float2 world, float water, constant Params & P)
{
	if(water <= 0.01 || any(world < P.printBox.xy) || any(world > P.printBox.zw))
		return color;
	float light = 0.0;
	float shade = 0.0;
	float foam = 0.0;
	int count = int(P.lightInfo.y);
	for(int i = 0; i < count; ++i)
	{
		float4 fp = P.prints[i];
		float ground = floor(fp.w * 0.5);
		if(ground < 2.5)
			continue;
		float age = 1.0 - (fp.w - 2.0 * ground);
		float code = round(fp.z * 0.1);
		float angle = fp.z - 10.0 * code;
		float still = code > 2.5 ? 1.0 : 0.0;
		float kind = code - 3.0 * still;
		float life = kind < 0.5 ? rippleStepLife : (kind < 1.5 ? rippleSplashLife : rippleIdleLife);
		float reach = kind < 0.5 ? rippleReach : (kind < 1.5 ? rippleSplashReach : rippleIdleReach);
		float strength = kind > 1.5 ? 0.45 : 1.0;
		// 顺流漂，与河面水纹一样快（P.riverFlow.z 图块/秒）
		float2 center = fp.xy + float2(cos(angle), sin(angle)) * (P.riverFlow.z * life * age * (1.0 - still));
		float2 d = world - center;
		d.y /= rippleSquash;
		float dist = length(d);
		if(dist > reach + 0.1)
			continue;
		// 两圈：第二圈晚一些起、小一些、淡一些。先快后慢地张开，越大越细越淡。
		// 圈不是正圆、一圈里有浓有淡（断续的弧），像笔勾的水纹；规整的同心圆一串排开像靶心（2026-12-19 实机）。
		// 起伏、断续的位置按印的位置取随机相位，每圈不同
		float seed = fract(sin(dot(fp.xy, float2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
		float theta = atan2(d.y, d.x);
		for(int k = 0; k < 2; ++k)
		{
			float lag = 0.28 * float(k);
			float a = saturate((age - lag) / (1.0 - lag));
			if(a <= 0.0)
				continue;
			float grow = 1.0 - (1.0 - a) * (1.0 - a);
			float wobble = 1.0 + 0.08 * sin(3.0 * theta + seed + float(k) * 2.1) + 0.04 * sin(5.0 * theta + seed * 1.7);
			float radius = mix(0.03, reach * (1.0 - 0.3 * float(k)), grow) * wobble;
			float width = 0.016 + 0.03 * grow;
			float broken = saturate(0.55 + 0.6 * sin(2.0 * theta + seed * 2.3 + float(k) * 1.9) + 0.25 * sin(7.0 * theta + seed * 0.7));
			float fade = pow(1.0 - a, 1.4) * strength * (k == 0 ? 1.0 : 0.6) * broken;
			float outer = (dist - radius) / width;
			float inner = (dist - radius + width * 1.8) / width;
			light = max(light, exp(-outer * outer) * fade);
			shade = max(shade, exp(-inner * inner) * fade);
		}
		// 落脚处一团白沫，很快散开淡掉；踩进水那一脚的大些、久些
		if(kind < 1.5)
		{
			float spread = 0.05 + (kind > 0.5 ? 0.12 : 0.07) * age;
			foam = max(foam, exp(-dist * dist / (spread * spread)) * (1.0 - smoothstep(0.0, kind > 0.5 ? 0.45 : 0.3, age)));
		}
	}
	float3 paper = float3(0.93, 0.94, 0.90);
	color = mix(color, color * float3(0.72, 0.80, 0.82), saturate(shade * rippleInk) * water);
	color = mix(color, paper, saturate(light * rippleLight + foam * rippleFoam) * water);
	return color;
}

// ---- 野怪的警戒圈（2026-12-11）：走进去会开打的格子，地上晕一层朱砂 ----
// 甲方案“朱砂淡染”（map-guard-zone-2026-12-11）：中间几乎透明，越靠边越浓，最外一道积色，边缘带一点手绘的起伏。
// 要染的格子是 3×3 里的一部分（走不进去的不染）
constant float guardFill = 0.11;    // 中间的浓度
constant float guardBleed = 0.24;   // 从边上往里晕开的浓度
constant float guardRim = 0.55;     // 最外一道积色的浓度
constant float guardRound = 0.22;   // 拐角圆多大（图块，0.5 最圆）

static inline float guardCell(int mask, int2 c)
{
	if(any(c < int2(-1)) || any(c > int2(1)))
		return 0.0;
	return float((mask >> ((c.y + 1) * 3 + c.x + 1)) & 1);
}

// 离“染的格子”的边多远（图块，里面为正，最多 reach）：格子之间在交界两侧各 reach 以内平滑过渡，
// 0.5 的等值线就是边，再反过来解出距离。reach 越小拐角越方
static inline float guardEdge(int mask, float2 p, float reach)
{
	int2 c = int2(floor(p));
	float2 w = smoothstep(float2(0.5 - reach), float2(0.5 + reach), p - float2(c));
	float f = mix(mix(guardCell(mask, c), guardCell(mask, c + int2(1, 0)), w.x),
		mix(guardCell(mask, c + int2(0, 1)), guardCell(mask, c + int2(1, 1)), w.x), w.y);
	return -2.0 * reach * sin(asin(clamp(1.0 - 2.0 * f, -1.0, 1.0)) / 3.0);
}

static inline float3 guardZone(float3 color, float2 world, float pixel, constant Params & P, texture2d<float> noiseTex, sampler noiseSmp)
{
	// 以野怪那一格的中心为原点，图块为单位
	float2 p = world - P.guard.xy - 0.5;
	if(P.guard.w <= 0.001 || any(abs(p) > float2(1.7)))
		return color;

	int mask = int(P.guard.z + 0.5);
	float d = guardEdge(mask, p, guardRound);     // 描边用：拐角紧
	float spread = guardEdge(mask, p, 0.5);       // 往里晕开用：要一直量到格子深处
	float4 big = noiseTex.sample(noiseSmp, world * 0.21 + float2(0.37, 0.81));
	float4 fine = noiseTex.sample(noiseSmp, world * 0.83 + float2(0.13, 0.59));
	float sway = (big.r - 0.5) * 0.10 + (fine.g - 0.5) * 0.035;
	d += sway;

	float soft = max(0.012, pixel);
	float alpha = guardFill + guardBleed * exp(-max(spread + sway, 0.0) / 0.21)
		+ guardRim * exp(-max(d, 0.0) / 0.026) * clamp(0.8 + 1.2 * (big.b - 0.5), 0.25, 1.2);
	alpha *= smoothstep(-soft, soft, d) * (1.0 + 0.6 * (big.a - 0.5)) * P.guard.w;
	return mix(color, float3(0.878, 0.290, 0.180), saturate(alpha));
}

// ---- 局部光（2026-11-18）：城镇灯笼、营火、法光、熔岩、英雄火把 ----
// ground：这一点在地面上的位置（物件表面已按离地高度挪回它脚下），h：离地高度，N：屏幕坐标里的法线。
// 光按三维距离衰减，按朝向加一点包裹光：朝着光的一面亮，背面也不至于全黑。halo 累加光源周围空气里的辉光。
// 只算照得到这一点的灯：CPU 把可见窗口分成 16 × 16 格，按每盏灯照到的范围记下每格有哪些灯（缩到全图时
// 每个像素都把 32 盏灯挨个看一遍，GPU 吃紧，2026-11-18 用户反馈缩放掉帧）
constant int lightGridSize = 16;

static inline float3 localLights(float2 ground, float2 screen, float h, float3 N, constant Params & P, thread float3 & halo)
{
	float3 sum = float3(0.0);
	int2 cell = clamp(int2(floor((screen - P.lightGrid.xy) / P.lightGrid.zw)), int2(0), int2(lightGridSize - 1));
	int index = cell.y * lightGridSize + cell.x;
	uint mask = P.lightCells[index >> 2][index & 3];
	while(mask != 0u)
	{
		int i = int(ctz(mask));
		mask &= mask - 1u;
		float4 lp = P.lightPos[i];
		float2 d = lp.xy - ground;
		float r = lp.z;
		if(abs(d.x) > r || abs(d.y) > r)
			continue;
		float3 L = float3(d.x, d.y, lp.w - h); // 地面坐标：x 东、y 南（屏幕往下）、z 上
		float dist = length(L);
		float fall = saturate(1.0 - (dist * dist) / (r * r));
		fall *= fall;
		float3 Ls = L.x * float3(1.0, 0.0, 0.0) - L.y * float3(0.0, 0.917, -0.399) + L.z * groundNormal;
		float wrap = saturate((dot(N, Ls / max(dist, 1e-3)) + 0.45) / 1.45);
		sum += P.lightColor[i].rgb * (fall * wrap);

		// 辉光：光源在屏幕上的位置是地面位置往上挪离地高度
		float2 g = screen - float2(lp.x, lp.y - lp.w * 0.8);
		halo += P.lightColor[i].rgb * (P.lightColor[i].w * exp(-dot(g, g) / (0.12 * r * r)));
	}
	return sum;
}

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> mainTex [[texture(0)]], sampler mainSmp [[sampler(0)]],
	texture2d<float> groundTex [[texture(1)]], sampler groundSmp [[sampler(1)]],
	texture2d<float> objectTex [[texture(2)]], sampler objectSmp [[sampler(2)]],
	texture2d<float> maskTex [[texture(3)]], sampler maskSmp [[sampler(3)]],
	texture2d<float> noiseTex [[texture(4)]], sampler noiseSmp [[sampler(4)]],
	texture2d<float> maskMid [[texture(5)]], sampler maskMidSmp [[sampler(5)]],
	texture2d<float> maskLow [[texture(6)]], sampler maskLowSmp [[sampler(6)]],
	texture2d<float> depthTex [[texture(7)]], sampler depthSmp [[sampler(7)]],
	texture2d<float> swayTex [[texture(8)]], sampler swaySmp [[sampler(8)]],
	texture2d<float> windTex [[texture(9)]], sampler windSmp [[sampler(9)]],
	texture2d<float> reliefTex [[texture(10)]], sampler reliefSmp [[sampler(10)]],
	texture2d<float> lightTex [[texture(11)]], sampler lightSmp [[sampler(11)]],
	texture2d<float> splatTex [[texture(12)]], sampler splatSmp [[sampler(12)]],
	texture2d<float> atlasTex [[texture(13)]], sampler atlasSmp [[sampler(13)]],
	texture2d<float> terrainTex [[texture(14)]], sampler terrainSmp [[sampler(14)]],
	texture2d<float> riverTex [[texture(15)]], sampler riverSmp [[sampler(15)]])
{
	float2 uv = in.uv;

	float2 slots = P.cache.zw;
	float t = P.misc.x;

	// 窗口内的位置与地图坐标（都以图块为单位）：噪声跟着地图走，滚动画面时水纹、风都不会滑动
	float2 slotOrigin = P.world.zw;
	float2 rel = windowPosition(uv, slots, slotOrigin);
	float2 world = P.world.xy + rel;

	// 立牌透视（2026-12-22）：缓存仍按平铺贴到屏幕上，所以这时的 rel、world 是“屏幕上这一点按平铺算”的坐标。
	// 物件四层是屏幕空间的，按它直接取（orel 等）；地面类各层按透视反算出这一点下面是地图哪一点，再按反算的坐标取
	float2 orel = rel;          // 物件四层（物件、摇摆、风场遮罩、起伏）与光照图的取样坐标
	float2 oslots = slots;
	float2 oorigin = slotOrigin;
	float2 ouv = uv;
	float2 oworld = P.world.xy; // 物件四层坐标 0 处的地图坐标：叶片抖动的相位按它跟着地图走
	if(P.parallax.w > 0.5)
	{
		orel = rel - P.objectMap.xy;
		oslots = max(P.objectMap.zw, float2(0.01));
		oorigin = float2(0.0);
		ouv = windowToUV(orel, oslots, oorigin);
		oworld = P.world.xy + P.objectMap.xy;
	}
	if(P.parallax.x > 0.0)
	{
		float2 p = world - P.parallaxCenter.xy;
		float k = 1.0 + P.parallax.x * p.y / P.parallax.y;
		world = P.parallaxCenter.xy + float2(p.x, p.y / P.parallax.z) / k;
		rel = world - P.world.xy;
		uv = windowToUV(rel, slots, slotOrigin);
	}

	// 世界之外是装裱的绫和隔水边框（MapRendererBorder），不带天气和光照特效，在世界边界上齐齐收住（2026-11-20）。
	// 各种场按地图坐标取样、地图外夹到边缘的值：边上是岩浆、沼泽时，熔岩红光、热浪、瘴气会铺满整片绫
	float2 beyondWorld = max(-world, world - max(P.misc.zw, float2(1.0)));
	float inWorld = 1.0 - step(0.0, max(beyondWorld.x, beyondWorld.y));

	// 地形场的天气通道（按地图坐标线性取样）：G 热浪、B 瘴气、A 熔岩红光
	float4 weatherField = terrainTex.sample(terrainSmp, world / max(P.terrain.zw, float2(1.0))) * inWorld;

	// 大块云影与阵雨（2026-11-18）。云影里直射阳光只剩一小半：地面、物件压暗偏冷，长投影、朝向明暗、水面波光都淡下去
	float cloudShade = 0.0;
	float rain = 0.0;
	if(P.weather.x * P.misc.y > 0.001)
	{
		float shape = bigCloudShape(world, t, noiseTex, noiseSmp);
		// 约三成地面在云影里；边缘收得比较利落，一眼看得出是云的影子，不是一片模糊的暗斑
		cloudShade = smoothstep(0.47, 0.55, shape) * P.weather.x * P.misc.y;
		rain = showerAt(world, t, shape, noiseTex, noiseSmp) * P.weather.y * P.misc.y;
		cloudShade *= inWorld;
		rain *= inWorld;
	}
	float sunlit = 1.0 - 0.7 * cloudShade;

	// 自发光（2026-11-18）：熔岩裂缝、水面波光、灯火的辉光有多亮，写进输出的 alpha，后处理据此做辉光（见 bloomShaderSource）
	float emission = 0.0;

	// 热浪（2026-11-18）：沙地正午、岩浆上不论早晚，地面像隔着一层晃动的热空气。只扭地面层（地表、水），
	// 物件不扭：站在沙漠里的英雄、建筑跟着晃会像画面坏了。地面这一段用扭过的坐标，算完再换回来
	float2 uvTrue = uv;
	float2 relTrue = rel;
	float2 worldTrue = world;
	float haze = weatherField.g * mix(P.night.w, 1.0, weatherField.a) * P.misc.y;
	if(haze > 0.01)
	{
		// 细碎的热纹往上飘（屏幕往上约每秒一个图块），两层不同快慢叠起来不成规则的波
		float2 h1 = noiseTex.sample(noiseSmp, world * float2(0.07, 0.05) + float2(0.0, t * 0.08)).ba;
		float2 h2 = noiseTex.sample(noiseSmp, world * float2(0.11, 0.08) + float2(0.43, t * 0.13)).ab;
		float2 shimmer = (h1 - 0.5) * 0.6 + (h2 - 0.5) * 0.4;
		rel = rel + shimmer * float2(0.035, 0.05) * haze;
		uv = windowToUV(rel, slots, slotOrigin);
		world = P.world.xy + rel;
	}
	float3 color = groundTex.sample(groundSmp, uv).rgb;

	// 这一点的风；关闭特效时不动
	WindSample wind = windAt(world, t, noiseTex, noiseSmp);
	float2 windShift = wind.bend * P.misc.y;

	float pixel = slots.x / max(P.cache.x, 1.0); // 一个缓存像素是多少图块
	// 一个输出像素是多少图块（屏幕上相邻像素的地图坐标差）。缓存是一图块 32 像素，输出按窗口点画、界面 200% 时一图块 64 像素，
	// 浪纹按 pixel 挑级就总取缩小四分之一那级，实机糊成一团团（2026-12-07 第三轮查出）。要在分支外取导数
	float screenPixel = max(length(dfdx(world)), length(dfdy(world)));

	// 水面遮罩用颜色区分水的种类：海面遮罩灰白（红绿蓝相等），湖黄色（红绿），河流和河口绿色。
	// 于是 蓝 = 海面，红 − 蓝 = 湖面，绿 − 红 = 河面，绿 = 任何水面。
	// 河很窄，只做扰动、波光和倒影；湖面平静，没有涌浪浪花、白边很淡、倒影更清楚；海面全套
	float3 maskRGB = maskTex.sample(maskSmp, uv).rgb;

	// 海岸线圆顺（2026-12-06）：在 1/8 遮罩的海（B）上取中心、半径 coastRound 和一半的两圈各 8 点平均，平均场按 0.5 切开就是新岸线——
	// 凸角削圆、凹角填圆，像把岸线按曲率抹平；直岸再按噪声起伏 coastWobble，不再是一条直线。两圈的加权差分顺便给出梯度，场值差除以梯度长就是到新岸线的距离（图块，海里为正），
	// 按它抗锯齿（一个缓存像素的过渡，原遮罩边也只有一两个像素软），后面勾岸线淡墨也用它。
	// 只改海：湖、河（遮罩 G − B）处不动，海退出来的地方在下面补成沙地（分布层 B），海涨进去的地方由水面那一段照常画海。
	// 先在 1/16 遮罩上 3×3 取点（间隔半个图块，每点双线性至少盖住 ±0.25 图块，合起来盖住 ±0.75）看附近有没有岸，没有就跳过
	float coastDist = 1e3;    // 到圆顺后岸线的距离（图块，海里为正）；不在海岸边为 1e3
	float coastRetreat = 0.0; // 原来是海、圆顺后让给岸的程度
	if(coastRound > 0.0 && P.misc.y > 0.001)
	{
		float lowMin = 1.0;
		float lowMax = 0.0;
		for(int i = 0; i < 9; ++i)
		{
			float2 o = float2(float(i % 3) - 1.0, float(i / 3) - 1.0) * 0.5;
			float v = maskLow.sample(maskLowSmp, windowToUV(rel + o, slots, slotOrigin)).b;
			lowMin = min(lowMin, v);
			lowMax = max(lowMax, v);
		}
		if(lowMax > 0.002 && lowMin < 0.998)
		{
			float sum = maskMid.sample(maskMidSmp, uv).b;
			float2 grad = float2(0.0);
			for(int i = 0; i < 8; ++i)
			{
				float a = float(i) * (M_PI_F * 0.25);
				float2 d = float2(cos(a), sin(a));
				float outer = maskMid.sample(maskMidSmp, windowToUV(rel + d * coastRound, slots, slotOrigin)).b;
				float inner = maskMid.sample(maskMidSmp, windowToUV(rel + d * (coastRound * 0.5), slots, slotOrigin)).b;
				sum += outer + inner;
				grad += d * (outer + inner);
			}
			// 线性场 s = s0 + g·x 在半径 r 的一圈 8 点上 Σ s·d = 4r·g，两圈合起来是 6·coastRound·g
			grad /= 6.0 * coastRound;
			coastDist = (sum / 17.0 - 0.5) / max(length(grad), 0.05);
			// 起伏：噪声 R、G 每单位 8 格（粗）+ 16 格（细），×0.085 约 1.5 图块一个大弯，×0.21 约 0.6 图块一个小弯
			coastDist += (noiseTex.sample(noiseSmp, world * 0.085 + float2(0.29, 0.47)).r * 0.65
				+ noiseTex.sample(noiseSmp, world * 0.21 + float2(0.71, 0.13)).g * 0.35 - 0.5) * 2.0 * coastWobble;
			float seaNew = smoothstep(-0.75, 0.75, coastDist / pixel);
			float otherWater = saturate(maskRGB.g - maskRGB.b);
			float delta = (seaNew - maskRGB.b) * (1.0 - smoothstep(0.02, 0.1, otherWater));
			coastRetreat = saturate(-delta);
			maskRGB = saturate(maskRGB + delta);
		}
	}

	// 海的窄（2026-12-06，见 seaNarrowRing）：离岸距离图（按地图坐标，屏幕外、缩放都不影响）上取中心和半径 seaNarrowRing 的一圈 8 点，
	// 一圈里最远离岸多少 → seaNarrow（1 为海峡、小湾：窄水色带、细浪纹）。离岸太远（附近不可能是窄水）就跳过
	float2 fieldScale = 1.0 / max(P.misc.zw, float2(1.0));
	float seaNarrow = 0.0;
	float seaIsle = 0.0;     // 小岛边（见 isleField），在水面那一段里算
	float seaNearShow = 0.0; // 调试用：近岸笔触的权重
	float3 seaTexShow = float3(0.5); // 调试用：浪纹比值（0.5 是 1）
	float seaDShow = 0.0;    // 离水边多少图块（海里为正；没有水面处为 0）：调试图用，河口按它往海里淡没（2026-12-09）
	float seaInkGain = inkSeaLine; // 浪纹深浅：按取的纹理级数，原尺寸 inkSeaLine，缩小一半再乘 inkSeaLineBlur
	if(maskRGB.b > 0.001)
	{
		float center = depthTex.sample(depthSmp, world * fieldScale).r * 8.0;
		if(center < seaNarrowTo + seaNarrowRing + 0.5)
		{
			float farthest = center;
			for(int i = 0; i < 8; ++i)
			{
				float a = float(i) * (M_PI_F * 0.25) + 0.39; // 错开横竖方向：岸线多是横竖的，正对着取样会忽高忽低
				farthest = max(farthest, depthTex.sample(depthSmp, (world + float2(cos(a), sin(a)) * seaNarrowRing) * fieldScale).r * 8.0);
			}
			seaNarrow = (1.0 - smoothstep(seaNarrowFrom, seaNarrowTo, farthest - 0.5)) * seaFine;
		}
	}

	// 留白勾水纹的河（见 riverInk）：原河道（全分辨率遮罩里的河）不再当水面，按陆地补上本格地形的材质，河另画在地面上
	float riverInkOn = riverInk * P.misc.y;
	RiverStripSample riverStrip;
	riverStrip.color = float4(0.0);
	riverStrip.near = 0.0;
	riverStrip.water = 0.0;
	riverStrip.ripple = 0.0;
	riverStrip.mouth = 0.0;
	riverStrip.base = float3(0.0);
	if(riverInkOn > 0.001)
		riverStrip = riverStripAt(world, t, P, riverTex, riverSmp, noiseTex, noiseSmp);
	// 只在有河道坐标的地方挖：孤零零一格的河、引擎没描出中线的河照旧显示原来的图块
	float riverOld = saturate(maskRGB.g - maskRGB.r) * riverInkOn * riverStrip.near;
	maskRGB.g -= riverOld;
	float water = maskRGB.r * P.misc.y;             // 海面和湖面
	float wet = maskRGB.g * P.misc.y;               // 任何水面
	float river = saturate(wet - water);            // 河面
	float riverShare = river / max(wet, 0.001);     // 河面在这一点水面里的比重
	float lakeShare = saturate(maskRGB.r - maskRGB.b) / max(maskRGB.g, 0.001); // 湖面的比重

	// 地表：有地形分布的地方按世界坐标铺材质、按起伏打光；其余（岩石、道路、河流、湖、没有材质的地形）抹开图块接缝，
	// 再加按地图坐标连续变化的明暗、干湿。地形的变化幅度在雾云场的 A 通道（与离岸距离图同一张，按地图坐标取样）
	// 世界之外的绫不是陆地：不然“大尺度明暗干湿”（groundVariation）会按夹到地图边缘的场在绫上铺一片片云影似的斑（2026-11-20 用户反馈）
	float land = (1.0 - saturate(maskRGB.g)) * P.misc.y * inWorld;
	float4 fieldHere = depthTex.sample(depthSmp, world / max(P.misc.zw, float2(1.0)));
	float4 splatFull = splatTex.sample(splatSmp, uv);
	// 海岸线圆顺后海退出来的地方：原来是水面图块的水，分布层没有材质，补成沙地（水面图块岸上的沙滩本来就是沙地）
	if(coastRetreat > 0.001)
		splatFull.b = max(splatFull.b, saturate(coastRetreat * 4.0));
	// 原河道处的分布层是挖空的：按四周没挖空处的组成补（离这一点 0.35、0.6 图块的两圈，只取分布层是满的点）。
	// 原来一律补成本格地形（R 通道）：入海口那格原河道横穿海边的沙滩，补成草地后沙滩被切出两道直边（2026-12-09 实机）；
	// 现在海边补成沙、内陆照旧是本格地形。R 按本格地形算（四周多是同一种地形），G 泥地、B 沙地本来就不分格
	if(riverOld > 0.001)
	{
		float3 around = float3(0.0);
		for(int i = 0; i < 16; ++i)
		{
			float a = float(i) * (M_PI_F * 0.125) + 0.2;
			float radius = (i & 1) == 0 ? 0.35 : 0.6;
			float4 s = splatTex.sample(splatSmp, windowToUV(rel + float2(cos(a), sin(a)) * radius, slots, slotOrigin));
			around += s.rgb * smoothstep(0.85, 0.98, s.r + s.g + s.b);
		}
		float aroundSum = around.r + around.g + around.b;
		float3 fill = aroundSum > 0.05 ? around / aroundSum : float3(1.0, 0.0, 0.0);
		splatFull.rgb += fill * saturate(1.0 - splatFull.r - splatFull.g - splatFull.b) * riverOld;
		splatFull.a = mix(splatFull.a, 1.0, riverOld);
	}
	float3 splat = splatFull.rgb;

	// 特殊地面（2026-11-19）：分布层的 1 − A 是它盖住这里的程度（MapMaskBlend::SPECIAL_GROUND，那里 RGB 也已按它压低），
	// 是哪一种看地形场（codeSpecial）。种类按四周图块双线性插值（specialGroundField），两种紧挨着时
	// 两种材质在交界处过渡约一个图块，不按图块切出直边。2026-12-18 起有 10 种：每一点只取比重最大的两种（三种碰在一起很少见），
	// 放进材质组成的两个槽位（comp[8]、comp[9]），各按 specialSet 取图集的行。图集里有那一行材质才铺，否则那里照旧显示它的贴图。
	// 顺灵风在海上，不进陆地材质，在水面那一段单独铺（见下面“顺灵风”）
	uint2 tile = uint2(clamp(floor(world), float2(0.0), P.terrain.zw - 1.0));
	int terrainCode = fieldCode(terrainTex, tile);
	int atlasSets = int(P.atlas.y / max(P.atlas.z, 1.0) + 0.5);
	SpecialField specialKinds = specialGroundField(world, P, terrainTex);
	int specialA = 0;
	int specialB = 0;
	float2 specialSplit = float2(0.0); // 两个槽位的比重
	float specialTotal = 0.0;
	for(int k = 1; k < specialKindCount; ++k)
	{
		float wk = specialKinds.w[k];
		if(k == specialWinds || wk < 1e-4)
			continue;
		specialTotal += wk;
		if(specialSet(k) >= atlasSets)
			continue;
		if(wk > specialSplit.x)
		{
			specialB = specialA;
			specialSplit.y = specialSplit.x;
			specialA = k;
			specialSplit.x = wk;
		}
		else if(wk > specialSplit.y)
		{
			specialB = k;
			specialSplit.y = wk;
		}
	}
	specialSplit /= max(specialTotal, 1e-3);
	float specialCoverage = saturate(1.0 - splatFull.a); // 特殊地面的贴图盖住这里多少（不分种类）
	float2 specialWeights = specialCoverage * specialSplit;
	float specialCover = specialWeights.x + specialWeights.y;
	float materialShare = saturate(splat.r + splat.g + splat.b + specialCover) * P.terrain.x * land;
	int own = codeTerrain(terrainCode);

	// 材质组成（2026-11-21）：先按本图块的分布图；图块边两侧对不上时（地图没按 H3 规则放过渡帧），沿按噪声摆动的交界线
	// 混入邻格的组成（见 seamBand）。t 是一条跨边连续的过渡场（0 全取边左/上侧、1 全取右/下侧），两侧各自取“自己 + 镜像点上的邻格”，
	// 对不上得多（gate = 1）时两侧在边上完全一致；对得上时 gate = 0，什么都不改。墨线也按混过的组成画，不再沿格线勾一道
	float comp[10];
	splatComposition(splatFull, own, specialSplit, 0.003, comp);
	if(materialShare > 0.003)
	{
		for(int axis = 0; axis < 2; ++axis)
		{
			float2 dir = axis == 0 ? float2(1.0, 0.0) : float2(0.0, 1.0);
			float coord = axis == 0 ? world.x : world.y;
			float sd = coord - round(coord); // 离最近的图块边多远：负在边的左（上）侧
			if(abs(sd) > seamBand + seamWobble)
				continue;
			// 边两侧贴边的组成差多少：两侧像素取的是同一对点，gate 在边上两侧相同
			float2 lowPos = world - dir * (sd + seamProbe);
			float2 highPos = world - dir * (sd - seamProbe);
			float lowComp[10];
			float highComp[10];
			if(!splatComposition(splatTex.sample(splatSmp, windowToUV(rel + lowPos - world, slots, slotOrigin)), terrainOwnAt(lowPos, P, terrainTex), specialSplit, 0.3, lowComp)
				|| !splatComposition(splatTex.sample(splatSmp, windowToUV(rel + highPos - world, slots, slotOrigin)), terrainOwnAt(highPos, P, terrainTex), specialSplit, 0.3, highComp))
				continue; // 边那边是水、岩石、道路这类没有材质的：不混
			float diff = 0.0;
			for(int k = 0; k < 10; ++k)
				diff += abs(lowComp[k] - highComp[k]);
			float gate = smoothstep(0.3, 0.9, diff); // diff 在 0~2 之间
			if(gate < 0.01)
				continue;
			// 交界线的摆动：约一个图块的大弯、半个图块的弯、再加零碎的小凸起（只有大弯时一条边只是斜成一条直线）
			float2 wobbleSalt = axis == 0 ? float2(0.17, 0.53) : float2(0.61, 0.29);
			float wobble = (noiseTex.sample(noiseSmp, world * 1.1 + wobbleSalt).r * 0.45
				+ noiseTex.sample(noiseSmp, world * 2.6 + wobbleSalt.yx).g * 0.35
				+ noiseTex.sample(noiseSmp, world * 5.3 + wobbleSalt * 1.7).b * 0.2 - 0.5) * 2.0 * seamWobble;
			float across = smoothstep(-seamBand, seamBand, sd + wobble);
			float share = (sd < 0.0 ? across : 1.0 - across) * gate; // 邻格占多少
			if(share < 0.005)
				continue;
			float2 mirrorPos = world - dir * (2.0 * sd);
			float neighbor[10];
			if(!splatComposition(splatTex.sample(splatSmp, windowToUV(rel + mirrorPos - world, slots, slotOrigin)), terrainOwnAt(mirrorPos, P, terrainTex), specialSplit, 0.3, neighbor))
				continue;
			for(int k = 0; k < 10; ++k)
				comp[k] = mix(comp[k], neighbor[k], share);
		}
	}
	// 墨线用的三个比重：本地形（泥地、沙地、特殊地面以外的组）、泥地、沙地
	float inkOther = comp[2] + comp[3] + comp[4] + comp[5] + comp[6] + comp[7];
	float inkDirt = comp[0];
	float inkSand = comp[1];

	// 大尺度缓坡：两层低频噪声，起伏约一个图块（与材质无关，所有像素都算，导数才连续）
	float macro = noiseTex.sample(noiseSmp, world * 0.03 + float2(0.71, 0.29)).r * 0.75
		+ noiseTex.sample(noiseSmp, world * 0.085 + float2(0.13, 0.83)).g * 0.25;
	float terrainHeight = macro * 0.9 * materialShare;
	float3 terrainColor = color;
	float snowShare = 0.0;

	if(materialShare > 0.003)
	{
		// 离山多近（雾云场的云量）、离水多近（1/16 水面遮罩在半个图块外的四点）
		float mountain = smoothstep(0.15, 0.7, fieldHere.b);
		float near = maskLow.sample(maskLowSmp, windowToUV(rel + float2(0.5, 0.0), slots, slotOrigin)).g
			+ maskLow.sample(maskLowSmp, windowToUV(rel - float2(0.5, 0.0), slots, slotOrigin)).g
			+ maskLow.sample(maskLowSmp, windowToUV(rel + float2(0.0, 0.5), slots, slotOrigin)).g
			+ maskLow.sample(maskLowSmp, windowToUV(rel - float2(0.0, 0.5), slots, slotOrigin)).g;
		float shore = smoothstep(0.05, 0.6, near * 0.25);

		// 各材质组按上面算好的组成（本地形、泥地、沙地、两种特殊地面，图块边上可能混入了邻格的本地形）混合；比重很小的组不算。
		// 水面、岩石、模组新增的地形没有材质（splatComposition 不给它们比重）
		float4 sum = float4(0.0);
		float total = 0.0;
		float detail = 0.0;
		for(int k = 0; k < 10; ++k)
		{
			if(comp[k] < 0.02)
				continue;
			int set = k < 8 ? k : specialSet(k == 8 ? specialA : specialB);
			float4 m = terrainMaterial(set, world, mountain, shore, P, atlasTex, atlasSmp, noiseTex, noiseSmp);
			sum += m * comp[k];
			total += comp[k];
			detail += (m.a - 0.5) * setCoverage[set].w * comp[k];
			if(k == 3)
				snowShare += comp[k];
		}
		if(total > 0.001)
		{
			terrainColor = sum.rgb / total;
			terrainHeight += detail / total * materialShare;
			snowShare /= total;
			// 水边湿：颜色略深、更浓
			float wetLum = dot(terrainColor, float3(0.3, 0.59, 0.11));
			terrainColor = mix(terrainColor, (wetLum + (terrainColor - wetLum) * 1.25) * 0.8, shore * 0.55);
		}
		else
			materialShare = 0.0;

		// 雪垄：风从西偏北吹来，雪垄横在风向上，按噪声断续、弯曲
		if(snowShare > 0.01)
		{
			const float2 windDir = float2(0.94, 0.34);
			float across = dot(world, float2(-windDir.y, windDir.x));
			float along = dot(world, windDir);
			float bend = noiseTex.sample(noiseSmp, world * 0.06 + float2(0.3, 0.9)).r;
			float drift = sin(across * 3.6 + bend * 7.0 + 0.6 * sin(along * 0.45)) * 0.5 + 0.5;
			drift = drift * drift * smoothstep(0.25, 0.75, noiseTex.sample(noiseSmp, world * 0.025 + float2(0.6, 0.1)).g);
			terrainHeight += drift * 0.09 * snowShare * materialShare;
		}
	}

	// 起伏打光：屏幕空间的高度导数（每 2×2 像素一组）换成地面坡度，再换到屏幕坐标里算朝向太阳的程度。导数要在分支外取
	float2 dWorld = float2(length(dfdx(world)), length(dfdy(world)));
	float2 slope = float2(dfdx(terrainHeight), dfdy(terrainHeight)) / max(dWorld, float2(1e-5));
	float splatEdgeWidth = fwidth(inkOther);
	float sandEdgeWidth = fwidth(inkDirt - inkSand);
	float specialEdgeWidth = fwidth(specialCover);
	float3 groundN = groundNormal; // 地面的法线（屏幕坐标），局部光也按它照

	if(materialShare > 0.003)
	{
		// 地面坐标（x 右、y 北、z 上）里的法线 → 屏幕坐标（与 groundNormal 同一套俯视角）
		float3 n = normalize(float3(-slope.x, slope.y, 1.0));
		float3 nScreen = n.x * float3(1.0, 0.0, 0.0) + n.y * float3(0.0, 0.917, -0.399) + n.z * groundNormal;
		groundN = normalize(mix(groundNormal, nScreen, materialShare));
		const float ambient = 0.55;
		float flat = ambient + (1.0 - ambient) * max(dot(groundNormal, P.sun.xyz), 0.05);
		float k = clamp((ambient + (1.0 - ambient) * max(dot(nScreen, P.sun.xyz), 0.0)) / flat, 0.5, 1.6);
		k = mix(1.0, k, saturate(P.sun.w * 1.2) * sunlit * groundRelief);
		float3 lit = terrainColor * k;
		// 背阴处偏冷，雪地更明显
		lit = mix(lit, lit * mix(P.shade.rgb, P.shade.rgb * float3(0.92, 0.96, 1.04), snowShare), saturate((1.0 - k) * 1.8));

		// 地形交界的淡墨线：本地形与泥地、沙地之间，泥地与沙地之间；按噪声断续，像干笔
		float breakup = smoothstep(0.25, 0.65, noiseTex.sample(noiseSmp, world * 0.9 + float2(0.7, 0.4)).b);
		float inkOwn = 1.0 - smoothstep(0.0, max(splatEdgeWidth * 1.4, 1e-4), abs(inkOther - 0.5));
		float inkDirtSand = (1.0 - smoothstep(0.0, max(sandEdgeWidth * 1.4, 1e-4), abs(inkDirt - inkSand))) * smoothstep(0.3, 0.6, inkDirt + inkSand);
		// 特殊地面的边界也勾一道（阴煞地、地火原重些，灵草地一类淡些，见 specialInk）
		float inkShade = (specialInk[specialA] * specialSplit.x + specialInk[specialB] * specialSplit.y) / max(specialSplit.x + specialSplit.y, 1e-3);
		float inkSpecial = (1.0 - smoothstep(0.0, max(specialEdgeWidth * 1.4, 1e-4), abs(specialCover - 0.5))) * inkShade;
		float ink = max(max(inkOwn * step(0.05, inkDirt + inkSand), inkDirtSand * 0.6), inkSpecial) * (0.35 + 0.65 * breakup) * 0.32;
		lit = mix(lit, float3(0.15, 0.17, 0.18), ink);

		color = mix(color, lit, materialShare);
	}

	if(land > 0.003)
	{
		// 剩下的图块原画：抹开接缝；所有陆地再加大尺度的明暗干湿（有材质处减半，材质和起伏光影已经有层次）
		float3 varied = materialShare < 0.99 ? blendTileSeams(color, rel, slots, slotOrigin, groundTex, groundSmp, maskTex, maskSmp) : color;
		varied = mix(varied, color, materialShare);
		varied = groundVariation(varied, world, t, fieldHere.a * (1.0 - 0.5 * materialShare), noiseTex, noiseSmp);
		color = mix(color, varied, land);

		// 蹄印：画在地面上，后面叠的物件（英雄自己、树）会盖住它
		if(P.lightInfo.y > 0.5)
			color = mix(color, footprints(color, world, P), land);
	}

	if(wet > 0.003)
	{
		// 开阔度：1/16 遮罩上取中心和半个图块外的四点。小图每个像素已是 16×16 的平均，
		// 所以这五次取样就相当于一个约一个图块宽的模糊。岸边约 0.5，离岸一个图块以上接近 1
		float open = maskLow.sample(maskLowSmp, uv).r * 0.4;
		open += maskLow.sample(maskLowSmp, windowToUV(rel + float2(0.55, 0.0), slots, slotOrigin)).r * 0.15;
		open += maskLow.sample(maskLowSmp, windowToUV(rel - float2(0.55, 0.0), slots, slotOrigin)).r * 0.15;
		open += maskLow.sample(maskLowSmp, windowToUV(rel + float2(0.0, 0.55), slots, slotOrigin)).r * 0.15;
		open += maskLow.sample(maskLowSmp, windowToUV(rel - float2(0.0, 0.55), slots, slotOrigin)).r * 0.15;
		float deep = smoothstep(0.62, 0.98, open);

		// 噪声：两层朝不同方向流动的低频噪声做涟漪，再加一层较细的做波光。
		// 流速约 3 秒挪过一个波纹：再慢的话开阔海面看上去是静止的（2026-11-17 用户反馈）
		float4 nA = noiseTex.sample(noiseSmp, world * 0.13 + float2(t * 0.040, t * 0.026));
		float4 nB = noiseTex.sample(noiseSmp, world * 0.31 + float2(-t * 0.034, t * 0.047));
		float4 nC = noiseTex.sample(noiseSmp, world * 0.83 + float2(t * 0.060, -t * 0.041));
		float2 ripple = (nA.rg - 0.5) * 0.6 + (nB.rg - 0.5) * 0.4;

		// 1. 折射扰动：只从水里取样，免得把岸上的沙石拖进水里
		float3 fx = color;
		//    河面窄、流得急，扰动略强一些
		float2 duv = windowToUV(rel + ripple * (0.035 + 0.035 * deep + 0.02 * riverShare), slots, slotOrigin);
		if(maskTex.sample(maskSmp, duv).g > 0.6)
			fx = groundTex.sample(groundSmp, duv).rgb;
		float texLum = dot(fx, float3(0.3, 0.59, 0.11)); // 水面贴图本身的明暗：笔触与白浪

		// 海面的笔触按地图坐标取（2026-11-21）：图集第 10 行是无缝浪纹（地形模组 tools/materials.py 的 water_row），
		// 六边形随机铺贴，代替图块原画的明暗（原画每个变体从材质不同位置切一块，海上一格一道竖缝）。
		// 2026-12-06 起是“甲深二”概念图里抠的浪纹（sea-lake-concepts-2026-12-06/tools/sea_game.py、sea_detail.py）：
		// 存的是亮度对局部平均的比值（1 落在 0.5），浪线暗、留白略亮；水光粼粼的 shimmer 去掉了，墨线不该一闪一闪。
		// 2026-12-07 起分四张、按岸的种类和离岸远近混（见 inkSeaLine 一段）。
		// 湖、河照旧用原画；靠岸一窄条（遮罩 0.5~0.8）渐变回原画；图集没有这一行时保持原样
		const int seaSet = 11; // 图集里海面占的最后一行（第 10、11 两行，见 seaTexel）
		float seaHere = saturate(maskRGB.b) / max(maskRGB.g, 0.001);
		float seaWorld = (atlasSets > seaSet ? 1.0 : 0.0) * seaHere * smoothstep(0.5, 0.8, maskRGB.r) * P.terrain.x;
		// 离岸线多远（图块）：查离岸距离图（每个图块中心离最近陆地几格，按地图坐标取样、线性插值，不看缓存，屏幕边缘、缩放都不影响）。
		// 图块中心取值，直岸线（图块边）上约 0.5，减掉它；一个图块以外按低频噪声扭一扭，免得深浅分界顺着岸线排成整齐的带子。
		// 紧贴岸边换用到圆顺后岸线的距离 coastDist：真正的岸线在水面图块里、比图块边往海里让一点，圆角处也只有它准
		// 再减 seaShoreInset：靠岸的水面图块里画着沙滩，水边在图块边往海里约 0.42 图块（2026-12-07 第三轮按调试图量），
		// 不减的话离岸 0.6 图块就当成 1 图块，近岸几档色带挤成贴岸一圈发白的窄带，再往外一下就是深海色
		float tileDistance = depthTex.sample(depthSmp, world * fieldScale).r * 8.0 - 0.5 - seaShoreInset;
		// 离岸 2 图块以内改量到陆地方块的真实距离（landBoxDistance）：两格宽的海峡里距离图整条约 0.03，原来从 coastDist 换过去，
		// 离岸距离先升到 0.2 又掉回 0.03，色带亮、暗、亮，水里多出一道岸线，海峡中间也按贴岸上色（2026-12-07 第四轮实机）
		if(seaHere > 0.001 && tileDistance < 2.5)
		{
			float box = landBoxDistance(world, P, terrainTex);
			tileDistance = mix(box - seaShoreInset, max(tileDistance, 2.0 - seaShoreInset), smoothstep(1.7, 2.0, box));
		}
		float seaD = tileDistance + (nA.g - 0.5) * inkSeaWobble * smoothstep(0.6, 1.4, tileDistance);
		// coastDist 是两圈采样按线性场估的，只在离岸约 0.25 图块以内准（直岸：真 0.1 估 0.07、真 0.2 估 0.24、真 0.3 估约 1.0），
		// 所以在 0.05～0.2 之间就换过去；原来换到 0.4，再远的那段已经跳高，水边往里约 0.25 图块有一道陡坎
		if(coastDist < 1e2)
			seaD = mix(max(coastDist, 0.0), seaD, smoothstep(0.05, 0.2, coastDist));
		seaIsle = seaHere > 0.001 ? isleField(world, P, terrainTex) : 0.0;
		float3 seaTex = float3(texLum);
		seaDShow = seaD;
		if(seaWorld > 0.003)
		{
			// 流向、流速与图块动画相同：每帧（0.18 秒）挪 (3.2, 0.8) 个 3× 像素，即每秒约 (0.185, 0.046) 个图块。
			// 近岸的碎浪、白沫网不流（贴着岸，流起来像礁石在漂）
			float2 seaPos = world + ripple * (0.035 + 0.035 * deep) * seaWarp;
			float2 flowing = seaPos + float2(0.185, 0.046) * t;
			// 输出一像素对应原尺寸几个纹素（log2）：缩放 32、界面 200% 时一图块 64 像素，取缩小一半那级
			float lod = clamp(log2(seaTexPxPerTile * atlasScale(P) * screenPixel), 0.0, 2.0);
			seaInkGain = inkSeaLine * mix(1.0, inkSeaLineBlur, saturate(lod));
			// 几张之间不交叉淡化：两层淡墨线叠在一起就成了一团（2026-12-07 实机）。按不流动的低频噪声把分界扭一扭，分界附近窄窄地换过去
			float4 jitter = noiseTex.sample(noiseSmp, world * 0.37 + float2(0.61, 0.27)) - 0.5;
			float isleSide = smoothstep(0.42, 0.58, seaIsle + jitter.r * 0.5);
			float narrowSide = smoothstep(0.42, 0.58, seaNarrow + jitter.g * 0.5);
			float dj = seaD + jitter.b * 0.35;
			float nearIsle = isleSide * (1.0 - smoothstep(seaNearIsleTo - 0.06, seaNearIsleTo + 0.06, dj)) * seaNear;
			float nearShore = (1.0 - isleSide) * (1.0 - smoothstep(seaNearShoreTo - 0.06, seaNearShoreTo + 0.06, dj)) * seaNear;
			float fine = (1.0 - isleSide) * max(narrowSide, 1.0 - smoothstep(1.2, 1.32, dj)) * (1.0 - nearShore);
			float far = saturate(1.0 - nearIsle - nearShore - fine);
			seaNearShow = nearIsle + nearShore;
			// 几张浪纹不相关，按权重直接平均反差会掉（各一半时只剩七成），按权重平方和开方还原
			SeaHex moving = seaHexAt(flowing, 3.1);
			SeaHex still = seaHexAt(seaPos, 7.7);
			float3 sum = float3(0.0);
			float squares = 0.0;
			if(far > 0.01)
			{
				sum += far * (seaInk(atlasTex, atlasSmp, P, 0, seaTexSize, flowing, moving, lod) - 0.5);
				squares += far * far;
			}
			if(fine > 0.01)
			{
				sum += fine * inkSeaLineFine * (seaInk(atlasTex, atlasSmp, P, 1, seaTexSize, flowing, moving, lod) - 0.5);
				squares += fine * fine;
			}
			if(nearIsle > 0.01)
			{
				sum += nearIsle * seaNearIsleInk * (seaInk(atlasTex, atlasSmp, P, 2, seaTexSize, seaPos, still, lod) - 0.5);
				squares += nearIsle * nearIsle;
			}
			if(nearShore > 0.01)
			{
				sum += nearShore * (seaInk(atlasTex, atlasSmp, P, 3, seaTexSize, seaPos, still, lod) - 0.5);
				squares += nearShore * nearShore;
			}
			// （原来这里还有原画 build_water 的岸边浅水提亮：向比值 1.88 拉 45%，岸边一圈发白、碎浪被抹平，2026-12-07 第三轮删掉；
			//   浅水的颜色在色带里，水边白线见 coastWhite）
			float3 ratio = 0.5 + sum / sqrt(max(squares, 1e-4));
			seaTex = mix(seaTex, ratio, seaWorld);
			seaTexShow = ratio;
			texLum = mix(texLum, dot(ratio, float3(0.3, 0.59, 0.11)), seaWorld);
		}

		// 离岸远近：near 是 1/8 遮罩（岸线外约 0.15 个图块内从 0.5 升到 1），拍岸白边用。
		// （原来还有一个由开阔度换算的 far，只给涌浪用，涌浪 2026-12-06 删了）
		float near = maskMid.sample(maskMidSmp, uv).r;

		// 2. 水色。湖、河保留原画色调，只做原来的深浅（近岸略提亮，深处压暗偏青）；
		//    海面按岸的种类、离岸远近查彩墨色带重新上色（见 inkSeaRampIsle 等）
		float seaShare = saturate(maskRGB.b) / max(maskRGB.g, 0.001);
		float3 calm = float3(0.34, 0.43, 0.50); // 倒影处压平白浪时用的平静水色
		float3 tinted = fx * mix(float3(1.05, 1.05, 1.02), float3(0.78, 0.86, 0.92), deep);
		if(seaShare > 0.001)
		{
			float3 base = mix(seaRamp(inkSeaRampShore, seaD), seaRamp(inkSeaRampNarrow, seaD), seaNarrow);
			base = mix(base, seaRamp(inkSeaRampIsle, seaD), seaIsle);

			// 浪纹：图集存的是 0.5 × 比值（比值 1 存成 0.5），乘 2 还原成比值：淡墨线压暗、留白略提亮，深浅与概念图一致
			float3 sea = base * (1.0 + (seaTex - 0.5) * 2.0 * seaInkGain);
			// 色带与浪纹都取自套过后处理统一色调的概念图：先反推一次（同河带、建筑保色），经过后处理正好回到概念图的颜色
			if(P.atmos.z > 0.001)
			{
				sea = undoPostGrade(sea, P.atmos.z, P.night.x);
				base = undoPostGrade(base, P.atmos.z, P.night.x);
			}

			tinted = mix(tinted, sea, seaShare);
			calm = mix(calm, base * 0.97, seaShare);

			// 顺灵风（2026-12-18，特殊地面种类 5，顺风）：海上一片顺风吹起的细浪。按材质图集那一行铺（specialSet），整片顺风慢慢流，
			// 盖住多少取贴图的覆盖度。原来海面颜色整片由这里重算，地面层里它的贴图在海上看不见。
			// 只取浪纹的明暗（对这一格平均明度的比值）去调海面本来的颜色，浪尖亮处再泛白沫：直接换成材质色是一块青绿贴纸，
			// 和四周深蓝的海对不上、边缘一圈硬（同日实机）
			float winds = specialKinds.w[specialWinds] * specialCoverage * seaShare;
			if(winds > 0.003 && specialSet(specialWinds) < atlasSets)
			{
				const float2 windDir = float2(0.94, 0.34);
				const float3 lumaW = float3(0.299, 0.587, 0.114);
				int windSet = specialSet(specialWinds);
				float4 m = terrainMaterial(windSet, world - windDir * (t * 0.22), 0.0, 0.0, P, atlasTex, atlasSmp, noiseTex, noiseSmp);
				// 1 是平均明度。材质取样已按 groundDetail 收过起伏，比值多在 0.8～1.2，放大 1.8 倍浪纹才看得出、浪尖才泛得起白沫
				float ripple = 1.0 + (dot(m.rgb, lumaW) / max(dot(P.cellMean[windSet * 4].rgb, lumaW), 1e-3) - 1.0) * 1.8;
				float shade = clamp(ripple, 0.75, 1.4); // 深浪那格整体暗，下限放低了整片像起风暴
				float foam = smoothstep(1.2, 1.6, ripple) * 0.6;
				const float3 foamColor = float3(0.86, 0.92, 0.90);
				float strength = winds * mix(0.6, 1.0, P.terrain.x);
				tinted = mix(tinted, mix(tinted * shade, foamColor, foam), strength);
				calm = mix(calm, mix(calm * shade, foamColor, foam), strength);
			}
		}
		fx = tinted;

		// 3. 倒影：在 1/8 遮罩上向上找岸线（任何水面的边，河岸也算），再在全分辨率遮罩上二分细化；
		//    以岸线所在图块的上沿（即岸上物件的底边）为镜面，取镜像位置的物件。
		//    只在可见窗口里找：碰到窗口上边就停，找不到岸就不画倒影（窗口外的东西缓存里没有）
		float marchStep = 1.0 / 6.0; // 图块
		int hit = 0;
		for(int i = 1; i <= 14; ++i)
		{
			float2 probe = rel - float2(0.0, marchStep * float(i));
			if(probe.y < 0.0)
				break;
			if(maskMid.sample(maskMidSmp, windowToUV(probe, slots, slotOrigin)).g < 0.5)
			{
				hit = i;
				break;
			}
		}
		if(hit > 0)
		{
			float lo = float(hit - 1);
			float hi = float(hit);
			for(int k = 0; k < 4; ++k)
			{
				float mid = 0.5 * (lo + hi);
				if(maskTex.sample(maskSmp, windowToUV(rel - float2(0.0, marchStep * mid), slots, slotOrigin)).g < 0.5)
					hi = mid;
				else
					lo = mid;
			}
			// 以下位置、距离都以图块为单位、在窗口坐标里
			float shore = rel.y - marchStep * hi;
			float axis = floor(shore + 0.02);
			float dist = rel.y - axis; // 离镜面几个图块

			// 岸影：北岸下方一窄条水面压暗，像岸的影子，把岸和水分开。河面窄，整条都在岸影里，所以减半
			float bank = 1.0 - smoothstep(0.0, 0.45, rel.y - shore);
			fx *= 1.0 - mix(0.16, 0.08, riverShare) * bank * mix(1.0, seaBankShade, seaShare);

			// 离镜面越远，倒影被水波晃得越厉害：大波纹横向错开，加一道细密的横纹抖动（相位按地图坐标，滚动时不跳）
			//    湖面平静，晃得轻一半
			float mirrorY = axis - dist;
			float sway = (ripple.x * 0.09 + sin((P.world.y + mirrorY) * 15.0 + t * 2.3) * 0.012) * (0.35 + dist) * mix(1.0, 0.5, lakeShare);
			float2 q = float2(rel.x + sway, mirrorY + ripple.y * 0.03);
			float2 qo = mirrorToObject(q, rel, axis, P); // 在物件四层里的镜像点
			// 竖向取两点平均，倒影略软，不像贴上去的硬图。树木的倒影也随风摆（只按镜像点自己的权重挪一步，够用）
			float4 r = float4(0.0);
			for(int k = 0; k < 2; ++k)
			{
				float2 qk = qo - float2(0.0, 0.04 * float(k));
				float2 quv = windowToUV(qk, oslots, oorigin);
				float4 qm = windTex.sample(windSmp, quv);
				float4 qTree = qm.b > 0.002 ? swayTex.sample(swaySmp, windowToUV(qk - windShift * windWeight(qm), oslots, oorigin)) : float4(0.0);
				r += 0.5 * stackObjects(objectTex.sample(objectSmp, quv), qTree, qm.a);
			}
			float body = smoothstep(0.45, 0.9, r.a); // 半透明的阴影不倒映，只要物件本体
			float fade = pow(1.0 - smoothstep(0.0, 2.6, dist), 1.3);
			// 镜像位置落到窗口上边之外时，缓存里没有那里的物件：在边上渐隐、出界不画
			fade *= smoothstep(0.0, 0.5, qo.y);
			float strength = body * fade * mix(1.0, seaReflect, seaShare);
			// 倒影所在处先把水面的白浪压平一些，否则倒影淹没在碎白浪里看不出来
			fx = mix(fx, calm, strength * 0.35);
			float3 reflected = r.rgb / max(r.a, 0.001);
			// 倒影带一点水色、略暗；近岸最清楚
			reflected = mix(reflected * float3(0.82, 0.86, 0.90), fx, 0.15);
			fx = mix(fx, reflected, strength * mix(0.75, 0.85, lakeShare));
		}

		// 4. 浪花（near 见第 2 步）
		float3 foamColor = float3(0.94, 0.95, 0.93);

		// 4a. 拍岸白边：贴着岸线一道白边，宽度随浪一涨一退，沿岸各处错开。
		//     阈值用噪声扭一扭、再用粗噪声断开，免得顺着直的岸线画出一条规整的直线
		float lap = 0.68 + 0.12 * sin(t * 1.3 + world.x * 1.7 - world.y * 0.9) + (nB.r - 0.5) * 0.22;
		float edge = (1.0 - smoothstep(lap - 0.12, lap + 0.05, near)) * smoothstep(0.3, 0.55, water);
		edge *= smoothstep(0.3, 0.62, nA.b) * mix(1.0, 0.4, lakeShare);
		//     彩墨海（2026-12-06）只留一道淡淡的留白：概念图岸边是浅一圈的水，没有白浪花
		fx = mix(fx, foamColor, edge * mix(0.55, seaLapWhite, seaShare));
		//     （原来的 4b 涌浪——一阵阵往岸上推、把贴图里的白浪提亮成浪花——只画在海上，彩墨海没有白浪，2026-12-06 删了）

		// 5. 波光：两层流向不同的噪声叠加后只取高值，稀疏地闪动；湖只在开阔处，河面整条都有。
		//    彩墨海上不闪（2026-12-06，概念图里没有）。要有直射阳光：云影里、夜里都暗下去
		float g = nC.b * 0.6 + nB.a * 0.4;
		float glint = smoothstep(0.66, 0.82, g) * max(deep * (1.0 - seaShare), riverShare * 0.8) * (1.0 - 0.8 * cloudShade) * (1.0 - 0.75 * P.night.x);
		fx += glint * 0.38 * float3(1.0, 0.98, 0.92);
		emission += glint * 0.9 * saturate(wet);

		// 6. 阵雨（2026-11-18）：雨点打出一圈圈涟漪；下雨处水面略灰暗
		if(rain > 0.01)
		{
			// 水面先压暗、褪色（雨云下、水面被打毛），涟漪才显得出来；原画的白浪笔触很碎，涟漪太淡会淹没在里面
			fx = mix(fx, float3(dot(fx, float3(0.3, 0.59, 0.11))) * float3(0.86, 0.91, 0.98), 0.3 * rain);
			fx += rainRipples(world, t, rain, pixel) * 0.42 * float3(0.88, 0.94, 1.0) * saturate(wet * 1.5);
		}

		color = mix(color, fx, saturate(wet));
	}

	// 岸线淡墨（2026-12-06）：圆顺后的海岸线上一道淡墨线，往海里 coastWhiteOffset 一道留白（概念图“甲深二”的岸线就是这样），
	// 按噪声断续，像干笔。河口、湖边（附近有海以外的水）不勾，免得在水和水之间画出一道线
	if(coastDist < 1e2 && (coastInk > 0.0 || coastWhite > 0.0))
	{
		float2 midHere = maskMid.sample(maskMidSmp, uv).gb;
		float keep = (1.0 - smoothstep(0.05, 0.3, midHere.x - midHere.y)) * P.misc.y;
		float breakup = smoothstep(0.2, 0.6, noiseTex.sample(noiseSmp, world * 1.7 + float2(0.37, 0.11)).g);
		float inkHalf = 0.5 * max(coastInkWidth, 0.6 * pixel);
		float inkLine = 1.0 - smoothstep(inkHalf, inkHalf + pixel, abs(coastDist));
		float whiteHalf = 0.5 * max(coastWhiteWidth, 0.6 * pixel);
		float whiteLine = 1.0 - smoothstep(whiteHalf, whiteHalf + pixel, abs(coastDist - coastWhiteOffset));
		color = mix(color, float3(0.80, 0.84, 0.80), whiteLine * coastWhite * (0.5 + 0.5 * breakup) * keep);
		color = mix(color, float3(0.16, 0.21, 0.23), inkLine * coastInk * (0.55 + 0.45 * breakup) * keep);
	}

	// 调试：1 时海上出 seaNarrow（红）、近岸笔触权重（绿）、小岛（蓝）；2 时出浪纹比值（灰，0.5 是 1）；
	// 3 时出离岸距离（每 0.1 图块一档灰，过 1 图块全白）
	if(seaDebug > 0.5 && seaDebug < 1.5 && maskRGB.b > 0.5)
		color = float3(seaNarrow, seaNearShow, seaIsle);
	if(seaDebug > 1.5 && seaDebug < 2.5 && maskRGB.b > 0.5)
		color = seaTexShow;
	if(seaDebug > 2.5 && seaDebug < 3.5 && maskRGB.b > 0.5)
		color = float3(saturate(floor(seaDShow * 10.0) / 10.0));
	// 4：陆上输出一像素多少图块（灰 0.5 是一图块 64 像素，白是 32），海上直接铺岛边碎浪贴图的原尺寸（不随机错位）
	if(seaDebug > 3.5 && maskRGB.b <= 0.5)
		color = float3(saturate(screenPixel * 32.0));
	if(seaDebug > 3.5 && maskRGB.b > 0.5)
		color = seaTexel(atlasTex, atlasSmp, P, 2, seaTexSize, 0, world / (seaTexSize / seaTexPxPerTile));

	// H3 色系（见 groundTone 等）只作用在草地、泥地、长在草地上的特殊地面（specialH3）和水面上（没有材质的岩石、模组地形也算）：
	// 原版 H3 也只有草地、泥地是深色窄带，雪地、沙地是亮的，沼泽、碎石、地下、岩浆、阴煞地也各有各的明度，保持原样。
	// 世界之外的绫不动。彩墨海（2026-12-06）也不动：色带取自概念图成品色（同河带），再压暗 0.62、加艳 2.2 倍
	// 实测海面明度只剩概念图的一半（L* 19 对 37）。湖、河原画仍吃 H3 色系
	float groundAll = 0.0;
	for(int k = 0; k < 10; ++k)
		groundAll += comp[k];
	// 泥地成分是不是交界边（见 transitionDirtGrade）：本格不是泥地时，看周围八格里有没有真泥地，离它越近越算真泥地
	float dirtGrade = 1.0;
	if(transitionDirtGrade < 1.0 && comp[0] > 0.001 && own != 0)
	{
		float nearDirt = 0.0;
		float2 cell = floor(world);
		for(int dy = -1; dy <= 1; ++dy)
		{
			for(int dx = -1; dx <= 1; ++dx)
			{
				if(dx == 0 && dy == 0)
					continue;
				float2 lo = cell + float2(dx, dy);
				if(terrainOwnAt(lo + 0.5, P, terrainTex) != 0)
					continue;
				float dist = length(max(max(lo - world, world - lo - 1.0), float2(0.0)));
				nearDirt = max(nearDirt, 1.0 - smoothstep(0.35, 0.85, dist));
			}
		}
		dirtGrade = mix(transitionDirtGrade, 1.0, nearDirt);
	}
	float h3Land = groundAll > 0.001 ? (comp[0] * dirtGrade + comp[2] + comp[8] * specialH3[specialA] + comp[9] * specialH3[specialB]) / groundAll : 1.0;
	float h3Share = saturate(mix(h3Land, 1.0, saturate(maskRGB.g)) - saturate(maskRGB.b)) * inWorld;
	if(h3Share > 0.001 && (groundTone != 1.0 || groundSaturation != 1.0 || groundHueShift != 0.0))
	{
		float3 graded = color * groundTone;
		if(groundSaturation != 1.0 || groundHueShift != 0.0)
			graded = gradeGround(graded);
		color = mix(color, graded, h3Share);
	}

	// 留白勾水纹的河画在调过色的地面上（自己的颜色不再吃 H3 色系），海、湖上不画。
	// 河带取自概念图，是套过后处理统一色调的成品色：先反推一次（同建筑保色），经过后处理正好回到概念图的颜色，
	// 不然收艳、抬黑位再来一遍，整条河褪成灰白（2026-12-06 实测：纯绿 (0,1,0) 出来是 (106,205,79)）
	// 入海口（2026-12-09）：原来河带一路铺到海边，自己的沙岸、墨线横穿海边沙滩，又被海面遮罩在岸线上齐齐截断。
	// 现在离海一个图块以内只留河带的水面（水纹层的水面掩码），岸淡掉，露出海边本来的沙滩；
	// 河水盖过岸线（岸线淡墨、白沫藏在河下）再往海里淡没，不在岸线上截断。湖（湖泊物件的水面）上照旧不画
	if(riverStrip.color.a > 0.0)
	{
		// 1/16 遮罩的海面、湖面各 3×3 取点（间隔半个图块）平均：岸上离水 0.75 图块以外为 0，水边约 0.5，离岸 0.75 图块以上为 1
		float seaAround = 0.0;
		float lakeAround = 0.0;
		for(int i = 0; i < 9; ++i)
		{
			float2 o = float2(float(i % 3) - 1.0, float(i / 3) - 1.0) * 0.5;
			float3 low = maskLow.sample(maskLowSmp, windowToUV(rel + o, slots, slotOrigin)).rgb;
			seaAround += low.b;
			lakeAround += saturate(low.r - low.b);
		}
		seaAround /= 9.0;
		lakeAround /= 9.0;
		// 离海近、或在河口段（见 riverMouthFlare），岸淡掉只留水面
		float openBank = max(smoothstep(riverMouthBankFrom, riverMouthBankTo, seaAround),
			smoothstep(riverMouthBankOpen, riverMouthBankGone, riverStrip.mouth));
		riverStrip.color.a *= mix(1.0, riverStrip.water, openBank);
		// 离水边多远（海面着色时算的 seaD，海里为正；没有水面的地方为 0）：河水盖过沙滩到水边，再往海里淡没。
		// 原来按离岸距离图（量到图块边）淡：斜岸上水边还要往外半格多，河没到水边就淡完了，河口和海之间隔一条沙
		float seaFade = 1.0 - smoothstep(riverMouthFadeFrom, riverMouthFadeTo, seaDShow);
		// 湖：进湖的河口段按离岸多深淡没（1/8 遮罩湖面 3×3，间隔 1/4 图块）；
		// 别处（河从湖边擦过、河带的岸伸到湖面上）照旧在湖面上截断
		float lake = saturate(maskRGB.r - maskRGB.b);
		float lakeMouth = smoothstep(0.0, 0.3, riverStrip.mouth);
		float lakeDeep = 0.0;
		if(lakeMouth > 0.0 && lakeAround > 0.0)
		{
			for(int i = 0; i < 9; ++i)
			{
				float2 o = float2(float(i % 3) - 1.0, float(i / 3) - 1.0) * 0.25;
				float3 mid = maskMid.sample(maskMidSmp, windowToUV(rel + o, slots, slotOrigin)).rgb;
				lakeDeep += saturate(mid.r - mid.b);
			}
			lakeDeep /= 9.0;
		}
		float lakeFade = mix(1.0 - lake, 1.0 - smoothstep(riverLakeFadeFrom, riverLakeFadeTo, lakeDeep), lakeMouth);
		riverStrip.color.a *= seaFade * lakeFade;
		float3 riverBase = riverStrip.base;
		// 进了湖水，水纹、留白、白沫（河带减去水面底色的那部分）比底色淡得快
		float lakeDetail = 1.0 - smoothstep(riverLakeFadeFrom, riverLakeDetailTo, lakeDeep) * lakeMouth;
		riverStrip.color.rgb = riverBase + (riverStrip.color.rgb - riverBase) * lakeDetail;
		if(P.atmos.z > 0.001)
		{
			riverStrip.color.rgb = undoPostGrade(riverStrip.color.rgb, P.atmos.z, P.night.x);
			riverBase = undoPostGrade(riverBase, P.atmos.z, P.night.x);
		}
		// 河口染湖色（riverLakeTint）：四周两圈（0.7、1.4 图块）各 8 点，按全分辨率遮罩的湖面加权取地面色（湖泊物件画在地面层），
		// 照地面那样调色（groundTone、gradeGround），水面底色换过去、水纹留着。附近没有湖（入海口）不染
		if(riverLakeTint > 0.0 && riverStrip.mouth > 0.01 && riverStrip.water > 0.01)
		{
			float3 lakeSum = float3(0.0);
			float lakeWeight = 0.0;
			for(int i = 0; i < 16; ++i)
			{
				float a = float(i & 7) * (M_PI_F * 0.25) + (i < 8 ? 0.0 : 0.39);
				float radius = i < 8 ? 0.7 : 1.4;
				float2 q = windowToUV(rel + float2(cos(a), sin(a)) * radius, slots, slotOrigin);
				float3 m = maskTex.sample(maskSmp, q).rgb;
				float w = saturate(m.r - m.b);
				lakeSum += groundTex.sample(groundSmp, q).rgb * w;
				lakeWeight += w;
			}
			if(lakeWeight > 0.05)
			{
				float3 lakeColor = lakeSum / lakeWeight * groundTone;
				if(groundSaturation != 1.0 || groundHueShift != 0.0)
					lakeColor = gradeGround(lakeColor);
				float tint = riverLakeTint * smoothstep(0.0, 1.0, riverStrip.mouth) * riverStrip.water * smoothstep(0.05, 0.5, lakeWeight);
				riverStrip.color.rgb += (lakeColor - riverBase) * tint;
			}
		}

		// 河面倒影（见 riverReflect）：从这一点往上找河带水面的边（北岸水边），先按 1/8 图块走、再二分细化；
		// 只在可见窗口里找，碰到窗口上边就停（窗口外的物件缓存里没有）。南北走向的河往上一直是水，找不到岸就不画
		// 找岸要往上解十几次坐标场，先看这一列上方会照到的范围（镜像点最远在上方 2 × riverReflectReach 图块）
		// 有没有物件（物件层或摇摆层的树），隔 0.4 图块取一点：一片空地就不找了（实机测：这一步省掉大半的倒影开销）
		float uprightAbove = 0.0;
		if(riverReflect > 0.0 && P.riverFlow.z > 0.0 && riverStrip.water > 0.02)
		{
			for(int k = 1; k <= 8; ++k)
			{
				float2 probeUV = windowToUV(groundToObject(rel, P) - float2(0.0, 0.4 * float(k)), oslots, oorigin);
				uprightAbove = max(uprightAbove, max(objectTex.sample(objectSmp, probeUV).a, windTex.sample(windSmp, probeUV).b));
			}
		}
		if(uprightAbove > 0.3)
		{
			float marchStep = 0.125;
			int hit = 0;
			for(int i = 1; i <= 12; ++i)
			{
				if(rel.y - marchStep * float(i) < 0.0)
					break;
				if(riverWaterAt(world - float2(0.0, marchStep * float(i)), P, riverTex, riverSmp) < 0.5)
				{
					hit = i;
					break;
				}
			}
			if(hit > 0)
			{
				float lo = float(hit - 1);
				float hi = float(hit);
				for(int k = 0; k < 4; ++k)
				{
					float mid = 0.5 * (lo + hi);
					if(riverWaterAt(world - float2(0.0, marchStep * mid), P, riverTex, riverSmp) < 0.5)
						hi = mid;
					else
						lo = mid;
				}
				// 镜面：北岸水边所在图块的上沿，即岸上物件的底边（同水面倒影的取法），按地图坐标取整
				float axis = floor(world.y - marchStep * hi + 0.02);
				float dist = world.y - axis; // 离镜面几个图块
				// 倒影随水纹晃：顺流走着的水纹（riverStrip.ripple）把倒影横向错开、一道道断开，跟着水往下走；
				// 再加一道细密的横纹抖动（相位按地图坐标，滚动时不跳）。离镜面越远晃得越厉害
				float sway = (riverStrip.ripple * 0.8 + sin((axis - dist) * 15.0 + t * 2.3) * 0.01) * (0.4 + dist);
				float2 q = float2(rel.x + sway, rel.y - 2.0 * dist + riverStrip.ripple * 0.12);
				float2 qo = mirrorToObject(q, rel, axis - P.world.y, P); // 在物件四层里的镜像点
				// 竖向取两点平均，倒影略软；树木的倒影也随风摆（同水面倒影）
				float4 mirrored = float4(0.0);
				for(int k = 0; k < 2; ++k)
				{
					float2 qk = qo - float2(0.0, 0.04 * float(k));
					float2 quv = windowToUV(qk, oslots, oorigin);
					float4 qm = windTex.sample(windSmp, quv);
					float4 qTree = qm.b > 0.002 ? swayTex.sample(swaySmp, windowToUV(qk - windShift * windWeight(qm), oslots, oorigin)) : float4(0.0);
					mirrored += 0.5 * stackObjects(objectTex.sample(objectSmp, quv), qTree, qm.a);
				}
				float body = smoothstep(0.45, 0.9, mirrored.a); // 半透明的阴影不倒映，只要物件本体
				float fade = pow(1.0 - smoothstep(0.0, riverReflectReach, dist), 1.3) * smoothstep(0.0, 0.5, qo.y);
				float strength = riverReflect * body * fade * riverStrip.water;
				// 倒影偏暗、带一点水色；水纹照旧压在上面（倒影只盖六成），水面还是在流
				float3 reflected = mirrored.rgb / max(mirrored.a, 0.001);
				reflected = mix(reflected * float3(0.80, 0.85, 0.88), riverStrip.color.rgb, 0.2);
				riverStrip.color.rgb = mix(riverStrip.color.rgb, reflected, strength);
			}
		}
		// 英雄蹚水的涟漪（2026-12-19）：只在河水上（水面掩码）
		if(P.lightInfo.y > 0.5)
			riverStrip.color.rgb = waterRipples(riverStrip.color.rgb, world, riverStrip.water, P);
		color = mix(color, riverStrip.color.rgb, riverStrip.color.a * inWorld);
	}

	// 野怪的警戒圈：画在地面（水面、河）最上面，物件会盖住它
	color = mix(color, guardZone(color, world, pixel, P, noiseTex, noiseSmp), inWorld);

	// 地面画完，换回没扭过的坐标：物件不受热浪扭曲
	uv = uvTrue;
	rel = relTrue;
	world = worldTrue;

	// 物件层、摇摆层、覆盖层都是画在透明底上的，颜色已是预乘 alpha
	float4 objects = objectTex.sample(objectSmp, ouv);
	// 起伏层：最上面那件物件表面的法线和高度。树被吹离原位时改取它原位处的值
	float4 relief = reliefTex.sample(reliefSmp, ouv);

	// 风场摇摆。附近（本点，或上风方向一个满摆幅处）有摇摆物件才算
	float4 m0 = windTex.sample(windSmp, ouv);
	float4 lead = windTex.sample(windSmp, windowToUV(orel - windShift, oslots, oorigin));
	float treeShare = 0.0;  // 这一点看得见的颜色有多少来自摇摆层（树、灌木、花丛）
	float treeCover = 0.0;  // 这一点的摇摆层有多不透明，不管前面有没有东西盖住
	float4 treeRelief = float4(0.0); // 那棵树原位处的起伏
	float treeFront = 0.0;  // 树原位处被前面的静止物件盖住几成
	float treeRock = 0.0;   // 摇摆层这一点是不是“按山石调色”的摇摆物件（见下面 treeRock 的说明）
	if(m0.b + lead.b > 0.002)
	{
		// 倒推这一点显示的是哪个摇摆像素：解 s + windShift × 权重(s) = rel。权重在物件内平滑变化，迭代两步就收敛。
		// 从两处出发：甲从本点出发，管树冠内部和背风一侧；乙从上风满摆幅处出发，管树冠伸进原本空着的地方。
		// 乙解出来的是树（覆盖度够）就用乙，否则用甲；两处都解不出来（树冠背风边缘让出的空处，或权重陡变处），
		// 退而用甲的第一步——那里落在树外就是透明，露出后面的东西，落在树内就近似拉伸一下，不会开洞
		float tolerance = 0.75 * pixel;

		float2 firstA = orel - windShift * windWeight(m0);
		float4 mA = windTex.sample(windSmp, windowToUV(firstA, oslots, oorigin));
		float2 sA = orel - windShift * windWeight(mA);
		mA = windTex.sample(windSmp, windowToUV(sA, oslots, oorigin));
		bool solvedA = length(sA + windShift * windWeight(mA) - orel) < tolerance;

		float2 sB = orel - windShift * windWeight(lead);
		float4 mB = windTex.sample(windSmp, windowToUV(sB, oslots, oorigin));
		sB = orel - windShift * windWeight(mB);
		mB = windTex.sample(windSmp, windowToUV(sB, oslots, oorigin));
		bool solvedB = mB.b > 0.02 && length(sB + windShift * windWeight(mB) - orel) < tolerance;

		float2 source = solvedB ? sB : (solvedA ? sA : firstA);
		float4 sourceMask = solvedB ? mB : mA;

		// 叶片抖动：树叶一簇一簇各自以不同相位细颤，阵风里抖得更厉害；同时随颤动微微闪亮，像叶子翻过来露出浅色的叶背。
		// 相位按树上那一点（source，不是屏幕上这一点）取：树被吹弯时叶簇带着自己的相位走，不会滑过相位场而翻腾。
		// 相位只用粗噪声（R、G），一簇之内几乎同相，叶簇之间平滑错开（见 leafFlutter 的说明）
		float leaf = sourceMask.g / max(sourceMask.b, 0.02);
		float2 leafWorld = (oworld + source) * leafPhaseScale;
		float phaseX = noiseTex.sample(noiseSmp, leafWorld + float2(0.13, 0.71)).g * 6.283;
		float phaseY = noiseTex.sample(noiseSmp, leafWorld + float2(0.58, 0.22)).r * 6.283;
		float flick = t * (9.0 * leafFlutterRate) + phaseX;
		float2 flutter = float2(sin(flick), cos(t * (7.0 * leafFlutterRate) + phaseY)) * (leafFlutter * leaf * (0.35 + 0.65 * wind.strength) * P.misc.y);

		// 叶簇摆动（2026-12-09 用户：树叶和树干的摆动幅度应该不一样）：树冠里的叶子在整体弯曲之外各自再摆，
		// 比树干快（3.4、5.3 rad/s 对整体 2.5、4.1），以顺风方向为主、略带横摆；树干、树根处遮罩 G 为 0，只随整体弯。
		// 相位按树上原位取粗噪声、每图块 leafSwayScale：一个树冠大致同相，相邻的树明显错开（梯度见 leafSway 的说明）
		float2 crownWorld = (oworld + source) * leafSwayScale;
		float swayPhase = noiseTex.sample(noiseSmp, crownWorld + float2(0.71, 0.29)).g * 6.283;
		float crossPhase = noiseTex.sample(noiseSmp, crownWorld + float2(0.19, 0.83)).r * 6.283;
		float along = sin(t * 3.4 + swayPhase) * 0.65 + sin(t * 5.3 + swayPhase * 1.6) * 0.35;
		float across = sin(t * 4.6 + crossPhase);
		const float2 swayDir = float2(0.990, 0.143); // 顺风方向在屏幕上的单位向量（同 windAt 里 bend 的方向）
		float2 leafShift = (swayDir * along + float2(-swayDir.y, swayDir.x) * (across * 0.35))
			* (leafSway * leaf * (0.3 + 0.7 * wind.strength) * P.misc.y);

		float2 shown = source + flutter - leafShift;
		float4 tree = swayTex.sample(swaySmp, windowToUV(shown, oslots, oorigin));
		tree.rgb *= 1.0 + leaf * wind.strength * leafShimmer * (0.5 + 0.5 * sin(flick)) * P.misc.y;

		objects = stackObjects(objects, tree, m0.a);

		// 看得见的树像素来自 shown，它的法线、高度也取那里（静止物件盖在上面的地方仍取本点）
		treeShare = tree.a * (1.0 - m0.a);
		treeCover = tree.a;
		if(treeShare > 0.002)
		{
			float2 shownUV = windowToUV(shown, oslots, oorigin);
			treeRelief = reliefTex.sample(reliefSmp, shownUV);
			float4 shownMask = windTex.sample(windSmp, shownUV);
			treeFront = shownMask.a;
			// 按山石调色的摇摆物件（2026-12-19）：长着树的土岗（黄土岗、青岚丘）整件进摇摆层，树冠随风摆、土岗不动（R、G 为 0），
			// 但颜色要和原来不摇摆时一样按山石调（下面的 mountainWeight），不能按树降饱和、收明暗（离线算 ΔE 中位 7～9）。
			// 记号：风场图 B 通道写 0.5（R、G 同乘，R/B、G/B 不变），起伏层与风场层同分辨率、同一份 alpha，
			// 所以两层同一点的 B / 起伏覆盖度 普通摇摆物件是 1、这类是 0.5。没有起伏图的摇摆物件起伏层照样记下覆盖度（CUTOUT），也是 1。
			// 只认摇摆层不透明处（tree.a）：半透明的树边压在别的物件上时起伏覆盖度叠了后面那件、比值也会低，不能当成记号
			treeRock = (1.0 - smoothstep(0.6, 0.8, shownMask.b / max(treeRelief.a, 0.02))) * smoothstep(0.8, 0.95, tree.a);
		}
	}
	float treeGraded = saturate(treeShare) * (1.0 - treeRock); // 按树调色的部分

	// 2D 打光：物件按法线重新打光、加边缘光（平地不变）
	// 建筑、英雄压在树、山上的轮廓处先把两边拆开，各按各的算、按占几成混（见 splitReliefEdge）
	ReliefEdge edge = splitReliefEdge(relief, m0.a, treeCover, orel, pixel, oslots, oorigin, reliefTex, reliefSmp);
	treeRelief = withoutFront(treeRelief, treeFront);
	float covered = edge.share > 0.0 ? edge.share : 1.0; // 下面的记号在这一点占几成
	Relief surface = decodeRelief(mix(edge.natural, treeRelief, saturate(treeShare / max(1.0 - edge.share, 0.05))));
	surface.known *= 1.0 - edge.share;
	relief = edge.share > 0.0 ? edge.covering * relief.a : mix(relief, treeRelief, treeShare);
	if(P.sun.w * P.misc.y > 0.001 && surface.known > 0.001)
		objects.rgb = relight(objects.rgb, objects.a, surface, sunlit, P);

	// 山石：没有风场的起伏物件，只在草地、泥地、灵气草甸上（h3Share）。下面的收色按 mountainDecor、调色按 mountainTint 等处理它
	// 按山石调色的摇摆物件（treeRock）也算在这里
	float mountainWeight = surface.known * (1.0 - treeGraded) * (1.0 - vividMark(relief) * covered) * h3Share;

	// 区分度实验：山、树等装饰物（有法线起伏图；修仙建筑、资源、宝物、英雄都没有）降饱和、收窄明暗，退成淡墨背景。
	// 山石（mountainWeight 那部分）只收 mountainDecor 成
	float decorWeight = surface.known - mountainWeight * (1.0 - mountainDecor);
	if((decorSaturation < 0.999 || decorTone < 0.999) && decorWeight > 0.001 && objects.a > 0.001)
	{
		float3 c = objects.rgb / objects.a;
		float l = dot(c, float3(0.299, 0.587, 0.114));
		float lt = decorToneMid + (l - decorToneMid) * decorTone;
		float3 toned = max(mix(float3(lt), c * (lt / max(l, 1e-3)), decorSaturation), float3(0.0));
		objects.rgb = mix(objects.rgb, toned * objects.a, decorWeight);
	}

	// H3 色系：只压树（见 treeTone），山石另见下面；有风场的修仙建筑、资源带记号，排除
	float treeWeight = treeGraded * (1.0 - vividMark(relief) * covered);
	if((treeTone != 1.0 || treeTint > 0.0) && treeWeight > 0.002 && objects.a > 0.001)
		objects.rgb = mix(objects.rgb, gradeTree(objects.rgb / objects.a) * objects.a, treeWeight);

	// 山石染成浅绛（见 mountainTint）
	if((mountainTint > 0.0 || mountainTone != 1.0 || mountainGamma != 1.0) && mountainWeight > 0.002 && objects.a > 0.001)
		objects.rgb = mix(objects.rgb, gradeMountain(objects.rgb / objects.a, surface.height) * objects.a, mountainWeight);

	// 修仙建筑：离地高度取起伏层 B，后面的雾、云海、云影、局部光都按它算；再按左右剪影和墙脚加明暗（见 shadeBuilding）。
	// 这时 color 还是建筑下面的地面，墙脚映的就是它的颜色
	float mark = vividMark(relief) * covered;         // 带修仙记号：建筑、资源与宝物（保色用）
	float building = buildingMark(relief) * covered;  // 其中的建筑
	if(building > 0.001)
	{
		float buildingHeight = buildingHeightOf(relief);
		surface.height = mix(surface.height, buildingHeight, building);
		if(P.misc.y > 0.001)
		{
			float side = buildingSide(orel, oslots, oorigin, reliefTex, reliefSmp);
			float3 toned = matchBuildingTone(objects.rgb / max(objects.a, 0.001)) * objects.a;
			float shadeHeight = buildingHeight * mix(1.0, buildingCastFootScale, castsMark(relief));
			objects.rgb = mix(objects.rgb, shadeBuilding(toned, side, shadeHeight, color, sunlit, P), building * P.misc.y);
		}
	}
	// 资源与宝物：带记号、不算建筑（宝物 B 为 0，会投影的资源见 pickupCastMark）
	float pickupShare = saturate(mark - building);
	if(pickupGamma != 1.0 && pickupShare > 0.001)
	{
		float3 c = objects.rgb / max(objects.a, 0.001);
		float l = dot(c, float3(0.299, 0.587, 0.114));
		float3 lifted = min(c * (pow(max(l, 0.0), pickupGamma) / max(l, 1e-3)), float3(1.0));
		objects.rgb = mix(objects.rgb, lifted * objects.a, pickupShare);
	}

	color = objects.rgb + color * (1.0 - objects.a);

	// 贴地阴影（见长投影预处理的 buildingFootShadow）：建筑脚下贴地的一窄条地面压暗，预处理算好放在光照图的 G 里，
	// 后面的雾、云、灯照常盖上去。只压建筑剪影外面；压在前面的英雄、野怪（起伏层上的清零剪影）跳过，
	// 英雄影子盖在建筑上的地方仍算建筑里面（underMark）
	if(P.misc.y > 0.001)
	{
		float foot = lightTex.sample(lightSmp, windowToUV(orel, oslots, oorigin)).g;
		if(foot > 0.002)
		{
			float room = (1.0 - max(mark, underMark(relief))) * buildingProbe(relief).y * inWorld;
			color *= 1.0 - foot * room * float3(1.0, 0.95, 0.85);
		}
	}

	// 长投影：预处理着色器按起伏层逐点朝太阳方向找遮挡，算在 1/4 大小的光照图上（线性取样，影子边缘自然柔和）。
	// 落在地面、湖面和矮处的物件上，偏冷色。取样位置按地图坐标上的噪声错开约 0.15 个图块，影子边缘随地面起伏弯弯曲曲；
	// 再用一层细噪声把影子打散成深浅不一的斑驳（树冠透光），不再是一整块平涂的直边长条（2026-11-17 用户反馈雪地树影假）
	float4 nShadow = noiseTex.sample(noiseSmp, world * 0.21 + float2(0.17, 0.53));
	float2 shadowWarp = (nShadow.rg - 0.5) * 0.3;
	float sunShadow = lightTex.sample(lightSmp, windowToUV(orel + shadowWarp, oslots, oorigin)).r * P.shade.w * P.misc.y;
	sunShadow *= 0.72 + 0.28 * smoothstep(0.15, 0.85, noiseTex.sample(noiseSmp, world * 0.7).b);
	// 大块云影里没有直射阳光，长投影也就淡了
	sunShadow *= sunlit * inWorld; // 世界之外是装裱的绫，不受影
	color *= mix(float3(1.0), P.shade.rgb * 0.6, sunShadow);
	// 建筑的实时投影（光照图 B）：实心的影子，不像树影那样打散成斑驳（那是树冠透光），边也只弯一点；
	// 落在会投影的建筑自己身上的只留一部分（建筑要比地面亮、跳出来）
	float castShadow = lightTex.sample(lightSmp, windowToUV(orel + shadowWarp * buildingCastWarp, oslots, oorigin)).b * P.shade.w * P.misc.y * (1.0 - buildingCastCloud * cloudShade) * inWorld;
	castShadow *= mix(1.0, buildingCastShade, mark * castsMark(relief)); // mark：会投影的建筑和资源
	color *= mix(float3(1.0), P.shade.rgb * buildingCastDark, castShadow);

	// 大块云影：整片压暗、略偏冷（天光），边缘是柔的
	color *= mix(float3(1.0), float3(0.74, 0.77, 0.86), cloudShade * mix(1.0, buildingCloudShade, building));

	// 雾云场：G 生雾多少，B 山腰绕云多少（与离岸距离图同一张，按地图坐标取样）。
	// 没有起伏图的物件（英雄、城镇、宝物、资源、船……都是可交互的）上不起雾、不盖云：雾和云只是气氛，不能挡住要点的东西。
	// 修仙建筑也可交互，但整个跳过的话雾和云影飘到轮廓就断，像贴上去的（2026-11-19）：云影照落，雾和云海打折（buildingFog、buildingCloud）
	float2 fieldSize = max(P.misc.zw, float2(1.0));
	float interactive = saturate(relief.a * 1.5) * saturate(1.0 - surface.known - building);
	float4 field = depthTex.sample(depthSmp, world / fieldSize) * P.misc.y * (1.0 - interactive);
	const float2 cloudWind = float2(0.94, 0.34);
	float cloudAltitude = P.camera.w;

	// 云量：天上处处有稀疏的云，山周围（雾云场 B）更浓；地图外、可交互物件上没有
	float inside = smoothstep(0.0, 1.0, world.x) * smoothstep(0.0, 1.0, fieldSize.x - world.x)
		* smoothstep(0.0, 1.0, world.y) * smoothstep(0.0, 1.0, fieldSize.y - world.y);
	float cloudCover = (0.35 * P.misc.y * (1.0 - interactive) + 0.65 * field.b) * inside;

	// 云影：天上的云在太阳下投下的影子，一团团随云飘过地面和山坡——雪原上白云看不出来，靠云影看出天上有云。
	// 云在高处，所以影子顺着长投影的方向错开
	if(cloudCover * P.atmos.y > 0.003)
	{
		float2 shadowSource = world - P.shadowDir.xy * cloudAltitude - float2(0.0, cloudAltitude) + P.camera.xy * P.camera.z + cloudWind * (t * 0.12);
		float shading = cloudDensity(cloudShapeCoarse(shadowSource, noiseTex, noiseSmp), cloudCover);
		color *= 1.0 - 0.25 * shading * P.atmos.y * P.sun.w * (1.0 - smoothstep(cloudAltitude - 0.3, cloudAltitude + 0.3, surface.height))
			* mix(1.0, buildingCloudShade, building);
	}

	// 流动的雾，贴着地面，在物件与粒子之间。沼泽上的雾带着黄绿的瘴气色
	float miasma = weatherField.b * P.misc.y * (1.0 - interactive);
	const float3 miasmaColor = float3(0.60, 0.70, 0.42);
	if(field.g * P.atmos.x > 0.003)
	{
		float fog = fogAt(world, t, field.g, surface.height, noiseTex, noiseSmp) * P.atmos.x * mix(1.0, buildingFog, building);
		fog *= mix(1.0, riverMist, riverStrip.color.a);
		fog *= mix(1.0, lakeMist, saturate(maskRGB.r - maskRGB.b));
		fog *= mix(1.0, seaMist, saturate(maskRGB.b));
		float3 fogColor = mix(float3(0.86, 0.89, 0.92), float3(0.86, 0.89, 0.92) * P.sunColor.rgb, 0.35);
		fogColor = mix(fogColor, miasmaColor, miasma * 0.55);
		color = mix(color, fogColor, saturate(fog));
	}

	// 瘴气（2026-11-18）：沼泽上贴地的黄绿浊气，一团团缓慢打旋、一胀一缩地呼吸，比白雾慢、比白雾稠
	if(miasma > 0.003)
	{
		float m1 = noiseTex.sample(noiseSmp, (world - cloudWind * (t * 0.05)) * 0.12 + float2(0.21, 0.66)).g;
		float m2 = noiseTex.sample(noiseSmp, world * 0.3 + float2(t * 0.012, -t * 0.019)).r;
		float swirl = smoothstep(0.35, 0.85, m1 * 0.6 + m2 * 0.4);
		float breath = 0.7 + 0.3 * sin(t * 0.35 + m1 * 6.283);
		float density = miasma * (0.2 + 0.6 * swirl) * breath * exp(-surface.height / 0.5) * 0.42;
		color = mix(color, miasmaColor * mix(float3(1.0), P.sunColor.rgb, 0.3), saturate(density));
	}

	// 阴气、灵气（2026-11-19，特殊地面）：阴煞地（被诅咒的大地）上贴地一层灰紫的淡墨，比瘴气更低、更暗、更慢，
	// 一缕缕游走，入夜更浓；灵气草甸（魔法平原）贴地泛一层很淡的玉青微光，一处处缓缓明灭。可交互物件上不画。
	// 2026-12-18 另 8 种（只在贴图盖住的地方，按 specialCoverage 收边）：瘴雾贴地翻卷灰紫浊气，地火原地缝里的地火一明一暗，
	// 清灵圣地泛淡金的光，清灵溪水潭里波光粼粼，灵云薄雾贴地飘一团团白云（顺灵风在水面那一段）
	float specialGate = P.misc.y * (1.0 - interactive);
	float2 specialField = float2(specialKinds.w[1], specialKinds.w[2]) * specialGate;
	float specialEdge = saturate(specialCoverage * 1.25) * specialGate;
	float groundOnly = exp(-surface.height / 0.25); // 只贴着地面：树冠、屋顶上不起
	if(specialKinds.w[4] * specialEdge > 0.003)
	{
		float m1 = noiseTex.sample(noiseSmp, (world - cloudWind * (t * 0.04)) * 0.1 + float2(0.47, 0.19)).r;
		float m2 = noiseTex.sample(noiseSmp, world * 0.27 + float2(t * 0.011, -t * 0.016)).b;
		float swirl = smoothstep(0.3, 0.8, m1 * 0.6 + m2 * 0.4);
		float breath = 0.75 + 0.25 * sin(t * 0.3 + m1 * 6.283);
		float density = specialKinds.w[4] * specialEdge * (0.25 + 0.6 * swirl) * breath * exp(-surface.height / 0.6) * (0.5 + 0.15 * P.night.x);
		color = mix(color, float3(0.50, 0.43, 0.58) * mix(float3(1.0), P.sunColor.rgb, 0.3), saturate(density));
	}
	if(specialKinds.w[6] * specialEdge > 0.003)
	{
		// 材质里偏橙红的地方（地缝、火苗、余烬）才是地火
		float hot = saturate((color.r - max(color.g, color.b) * 1.15) * 3.5) * specialKinds.w[6] * specialEdge * groundOnly;
		float n = noiseTex.sample(noiseSmp, world * 0.35 + float2(t * 0.02, 0.61)).g;
		float pulse = 0.65 + 0.35 * sin(t * 1.6 + n * 9.0);
		color += float3(1.0, 0.42, 0.10) * hot * pulse * (0.28 + 0.3 * P.night.x);
		emission = max(emission, hot * pulse * 1.4);
	}
	if(specialKinds.w[7] * specialEdge > 0.003)
	{
		float s1 = noiseTex.sample(noiseSmp, (world + cloudWind * (t * 0.015)) * 0.18 + float2(0.71, 0.24)).g;
		float pulse = 0.7 + 0.3 * sin(t * 0.6 + s1 * 6.283);
		float glow = specialKinds.w[7] * specialEdge * smoothstep(0.35, 0.8, s1) * pulse * groundOnly * (0.06 + 0.08 * P.night.x);
		color += float3(0.98, 0.84, 0.52) * glow;
		emission = max(emission, glow * 1.6);
	}
	if(specialKinds.w[8] * specialEdge > 0.003)
	{
		// 水潭：材质里偏青的地方；两层流向不同的噪声只取高值，稀疏地闪
		float pool = saturate((min(color.g, color.b) - color.r) * 4.0) * specialKinds.w[8] * specialEdge * groundOnly;
		float g = noiseTex.sample(noiseSmp, world * 1.7 + float2(t * 0.05, t * 0.03)).b * 0.6
			+ noiseTex.sample(noiseSmp, world * 2.3 - float2(t * 0.04, -t * 0.02)).a * 0.4;
		float glint = smoothstep(0.64, 0.8, g) * pool * (1.0 - 0.7 * cloudShade) * (1.0 - 0.75 * P.night.x);
		color += glint * 0.32 * float3(1.0, 0.98, 0.92);
		emission = max(emission, glint * 0.8);
	}
	if(specialKinds.w[9] * specialEdge > 0.003)
	{
		// 一团团白云顺风慢慢飘，云下的地面隐约透出来；比山腰云海低、薄
		float2 q = world - cloudWind * (t * 0.12);
		float shape = noiseTex.sample(noiseSmp, q * 0.16 + float2(0.13, 0.57)).g * 0.6 + noiseTex.sample(noiseSmp, q * 0.41 + float2(0.37, 0.09)).r * 0.4;
		float puff = smoothstep(0.42, 0.72, shape);
		float density = specialKinds.w[9] * specialEdge * puff * exp(-surface.height / 0.8) * 0.5;
		color = mix(color, float3(0.95, 0.95, 0.93) * mix(float3(1.0), P.sunColor.rgb, 0.35), saturate(density));
	}
	if(specialField.x > 0.003)
	{
		float y1 = noiseTex.sample(noiseSmp, (world - cloudWind * (t * 0.03)) * 0.16 + float2(0.83, 0.12)).b;
		float y2 = noiseTex.sample(noiseSmp, world * 0.42 + float2(-t * 0.015, t * 0.01)).g;
		float wisps = smoothstep(0.3, 0.8, y1 * 0.65 + y2 * 0.35);
		float density = specialField.x * (0.3 + 0.7 * wisps) * exp(-surface.height / 0.35) * (0.42 + 0.15 * P.night.x);
		float3 yinColor = float3(0.27, 0.26, 0.31) * mix(float3(1.0), P.sunColor.rgb, 0.2);
		color = mix(color, yinColor, saturate(density));
	}
	if(specialField.y > 0.003)
	{
		float s1 = noiseTex.sample(noiseSmp, (world + cloudWind * (t * 0.02)) * 0.22 + float2(0.37, 0.58)).r;
		float pulse = 0.7 + 0.3 * sin(t * 0.8 + s1 * 6.283);
		float glow = specialField.y * smoothstep(0.4, 0.8, s1) * pulse * exp(-surface.height / 0.3) * (0.07 + 0.08 * P.night.x);
		color += float3(0.45, 0.85, 0.72) * glow;
		emission = max(emission, glow * 2.0);
	}

	// 云层（山腰云海）：在离地 cloudAltitude 处。滚动地图时云层比地面移得快（视差），像离镜头更近；
	// 比云层高的山峰从云里伸出来，矮处、地面被半透明的云盖住。迎着太阳的一侧亮、背面偏灰
	if(cloudCover * P.atmos.y > 0.003)
	{
		float2 cloudPos = world + P.camera.xy * P.camera.z + cloudWind * (t * 0.12);
		float shape = cloudShape(cloudPos, noiseTex, noiseSmp);
		float density = cloudDensity(shape, cloudCover) * (1.0 - smoothstep(cloudAltitude - 0.2, cloudAltitude + 0.4, surface.height))
			* mix(1.0, buildingCloud, building);
		// 海上的云按 seaCloud 打折：离岸距离图（R，陆地 0、靠岸水面图块中心 1）从图块边到靠岸水面图块中心淡掉，
		// 淡出段落在沙滩上，水面上看不出云被岸线切开
		float overSea = smoothstep(0.5, 1.0, depthTex.sample(depthSmp, world / fieldSize).r * 8.0);
		density *= mix(1.0, seaCloud, overSea);
		if(density > 0.001)
		{
			float2 toSun = -P.shadowDir.xy / max(length(P.shadowDir.xy), 1e-3);
			float lit = saturate(0.55 + (cloudShapeCoarse(cloudPos, noiseTex, noiseSmp) - cloudShapeCoarse(cloudPos + toSun * 0.35, noiseTex, noiseSmp)) * 4.0);
			float3 cloudColor = mix(float3(0.63, 0.67, 0.75), float3(0.98, 0.97, 0.95), lit) * mix(float3(1.0), P.sunColor.rgb, 0.4);
			color = mix(color, cloudColor, density * 0.55 * P.atmos.y);
		}
	}

	// 时段色调（2026-11-18 起含夜晚）：清晨偏暖、黄昏偏橙、夜里偏蓝变暗。夜里颜色也褪一些——人眼在暗处辨不清颜色，
	// 只把亮度压暗、颜色照旧，会像一张调暗了的白天照片
	float3 albedo = color;
	float lum = dot(color, float3(0.3, 0.59, 0.11));
	color = mix(color, lum * float3(0.92, 0.97, 1.08), P.night.z * P.misc.y);
	color *= mix(float3(1.0), P.grade.rgb, P.misc.y);

	// 局部光（2026-11-18）：灯笼、营火、法光、英雄火把照亮周围的地面和物件，熔岩的红光照亮岩浆地和它旁边的地面。
	// 按上面算好的颜色（调色之前）乘光，天越暗越显眼；物件表面按它的离地高度挪回脚下再算距离，朝着光的一面更亮
	// 正午局部光显出来不到一成、几乎看不出，整段跳过（平滑地淡出，不会一下子灭掉）
	float lamps = P.night.y * smoothstep(0.08, 0.2, P.night.y) * P.misc.y * inWorld;
	float cover = saturate(objects.a);

	// 岩浆地上发红的裂缝：白天也算自发光（辉光不论早晚都有），夜里还照亮自己（见下）
	float crack = 0.0;
	float breathe = 1.0;
	if(weatherField.a > 0.003)
	{
		breathe = 0.8 + 0.2 * sin(t * 0.45 + noiseTex.sample(noiseSmp, world * 0.05).r * 6.283);
		crack = saturate((albedo.r - albedo.b) * 3.0 - 0.6) * smoothstep(0.3, 0.55, albedo.r) * (1.0 - cover) * weatherField.a * P.misc.y;
		emission += crack * breathe * (0.45 + 0.55 * P.night.x);
	}

	if(lamps > 0.001)
	{
		float h = surface.height * cover;
		float3 N = normalize(mix(groundN, surface.normal, cover));
		float3 halo = float3(0.0);
		float3 light = localLights(world + float2(0.0, h), world, h, N, P, halo) * 1.7;
		float3 glow = float3(0.0);
		if(weatherField.a > 0.003)
		{
			// 熔岩：暗红的光漫到旁边的地面和物件上；岩浆地上发红的裂缝自己发光，天黑也不暗下去（一整片都照亮会成一片粉红，2026-11-18 实机）
			light += float3(1.0, 0.32, 0.08) * (weatherField.a * breathe * 0.4);
			glow = albedo * float3(1.0, 0.7, 0.5) * (crack * breathe * 1.3);
		}
		// 亮色（雪、白墙）加光后很快冲白：按底色亮度收一些
		color += albedo * light * lamps / (1.0 + 0.6 * lum * dot(light, float3(0.33)));
		color += glow * lamps;
		float3 haloLight = halo * (P.night.x * 0.45 * P.misc.y);
		color += haloLight;
		// 灯火的辉光：光源近处才亮，后处理再把它晕开
		emission += saturate(dot(haloLight, float3(0.4)) * 1.6);
	}


	// 植被粒子（MapParticles）和覆盖层（迷雾、路径）在这一遍之后另外画上去，粒子才能夹在物件和迷雾之间。
	// alpha 是自发光的程度：这一遍直接覆盖（不混合），画进离屏图后由后处理取出来做辉光；直接画到窗口上时 alpha 用不到

	// 修仙保色：后处理会统一调色时，资源与宝物的像素先做反变换（见 undoPostGrade），建筑按 vividStrength（atmos.w）。
	// 时段色调、夜色、灯光照旧——那是光，不是调色
	if(P.atmos.z > 0.001)
	{
		float keep = mark * mix(1.0, P.atmos.w, building);
		if(keep > 0.001)
			color = mix(color, undoPostGrade(color, P.atmos.z, P.night.x), keep);
	}

	// 调试（VCMI_MAP_TUNE="riverDebug=1"）：河带处直接出河带原色（不经雾、云影、后处理前的一切叠加），2 为坐标场（R 离中线、G 顺流）
	if(riverDebug > 0.5 && riverStrip.near > 0.0)
	{
		if(riverDebug < 1.5)
			color = mix(color, riverStrip.color.rgb, riverStrip.color.a);
		else
			color = float3(riverStrip.color.a, riverStrip.near, 0.0);
	}

	main0_out out;
	out.color = float4(color, saturate(emission)) * in.color;
	return out;
}
)MSL";

/// 长投影的预处理着色器（MSL，2026-11-17）：画进 1/4 大小的光照图，R 是这一点在太阳下的遮挡程度 0~1。
/// texture(0) 是 SDL 绑定的主纹理（1/4 起伏层，不环绕，这里不用），texture(1) 是同一张起伏层、环绕取样。
///
/// 起伏层里每个物件像素有离地高度 H（由立绘推出：同一列里离物件最下沿多高），把它看成立在“地面线”上的一块竖板。
/// 一个离地 h 的点 x 朝太阳看：沿太阳方向每升高 s，它在地面上的投影朝太阳走 −d·s（d 是影子的方向与长度），
/// 在屏幕上就走到 x − (d.x, d.y + 1)·s。那里的物件表面若比射线高（且不至于高出太多、在它背后很远），这一点就在影子里。
/// 太阳总在南边（屏幕下方）一侧，影子总朝屏幕上方偏，竖板不会自己挡住自己。
/// 可见窗口外缓存里没有东西，射线走出窗口就停。影子边缘随距离变软（远处的遮挡物给出半影），远处也稍淡
const char * const shadowShaderSource = R"SHADOWMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 cache;  // xy：光照图（与 1/4 起伏层同大）的像素尺寸；zw：槽位数（图块）
	float4 window; // xy：可见窗口左上角图块所在槽位；z：起伏层 B = 1 对应的高度（图块）
	float4 sun;    // xy：离地 1 个图块的点，影子在屏幕上落出多远（图块）；z：射线最高找到多高（图块）
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

static inline float2 windowPosition(float2 uv, float2 slots, float2 slotOrigin)
{
	return fmod(uv * slots - slotOrigin + slots, slots);
}

static inline float2 windowToUV(float2 position, float2 slots, float2 slotOrigin)
{
	float2 clamped = clamp(position, float2(0.001), slots - 0.001);
	float2 uv = (clamped + slotOrigin) / slots;
	return uv - floor(uv);
}

// 建筑贴地阴影（2026-12-05 实验，默认关）：建筑脚下贴地的一窄条地面压暗，在这张 1/4 光照图上算就够，写进 G，主着色器乘上去。
// 之前试过剪影外一圈墨线和往左下错开的落影，用户看了说“会使整体画面割裂”（四周一圈都变了，像贴纸）；
// ChatGPT 的意见是阴影只留在台基贴地处，屋顶旁边的草地保持原色。所以只看头顶上方有没有建筑：
// 正上方是建筑的地面才压，屋顶两侧、上方的地面不动；资源宝物不压。实验参数 VCMI_MAP_TUNE 同样能改这里的常量
constant float buildingFootShadow = 0.0;     // 浓度（0 不画）
constant float buildingFootReach = 0.25;     // 往下伸多远（图块）：离剪影下沿越远越淡

// 建筑实时投影（2026-12-21 试验，见主着色器 castsMark）：G 记了 2/255 的建筑和山、树一样朝地上投影
constant float shadowSteps = 40.0;            // 射线分多少步找遮挡物
constant float buildingCastSplit = 0.35;      // 附近像素的脚下线差出这么多（图块），就是两件东西前后叠着的交界
constant float buildingCast = 1.0;            // 0 关掉（回到“建筑不投长影”）
constant float buildingCastFloor = 0.1;       // 起伏图 B 的底数（图块），与主着色器 buildingHeightFloor 一致
constant float buildingCastFade = 0.2;        // 过了厚度以后再过多少图块完全不挡
constant float buildingCastPenumbra = 0.04;   // 半影：每升高 1 图块再宽多少（树影 0.22）
constant float buildingCastThickness = 0.2;   // 建筑往后有多厚（图块）：射线落在看得见的表面后面这么深以内算被挡住
constant float buildingCastHeight = 1.2;      // 起伏图量的是立绘上的高度；立绘俯角 35 度，实际高度是它的 1 / cos35° = 1.22 倍
constant float buildingCastSoft = 0.05;       // 半影：根部多宽（图块）；往上再宽多少见 buildingCastPenumbra（树影是 0.06 + 0.22）
constant float buildingCastTip = 0.15;        // 影子梢比根部淡多少（树影是 0.5）

// 与主着色器 vividMark、buildingMark 相同：x 修仙记号的程度（建筑和资源宝物），y 其中建筑的程度
static inline float2 cultivationMark(float4 r)
{
	if(r.a < 0.02)
		return float2(0.0);
	float3 enc = r.rgb / r.a;
	float mark = smoothstep(0.015, 0.028, enc.r) * (1.0 - smoothstep(0.06, 0.09, enc.r))
		* (1.0 - smoothstep(0.015, 0.03, enc.g)) * saturate(r.a * 1.5);
	return float2(mark, mark * smoothstep(0.008, 0.018, enc.b) * (1.0 - smoothstep(0.0098, 0.0137, enc.g))); // G 是 4 的是会投影的资源
}

// 这里和上下左右四处的脚下线（屏幕上的位置 + 离地高度，同一件东西处处相同）相差多少图块。
// 这里自己也要比：松枝只有一格像素宽，压在酒楼前面时四周全是酒楼，只有正中是混出来的
static inline float footSpread(float2 p, float height, float2 slots, float2 slotOrigin, float2 texel, float range, texture2d<float> reliefTex, sampler reliefSmp)
{
	const float2 ways[4] = {float2(1.5, 0.0), float2(-1.5, 0.0), float2(0.0, 1.5), float2(0.0, -1.5)};
	float low = p.y + height;
	float high = low;
	for(int k = 0; k < 4; ++k)
	{
		float2 q = p + ways[k] * texel;
		float4 r = reliefTex.sample(reliefSmp, windowToUV(q, slots, slotOrigin));
		if(r.a < 0.2)
			continue; // 旁边是空地，不是另一件东西
		float foot = q.y + r.b / r.a * range;
		low = min(low, foot);
		high = max(high, foot);
	}
	return high - low;
}

struct ShadowProbe
{
	float shadow; // 山、树挡住多少
	float cast;   // 建筑、资源挡住多少
	bool near;    // 离建筑的薄板不到一步
};

// 射线升到离地 s、走到屏幕上 p 处时，被那里的物件挡住多少。stride：这一步里射线相对薄板最多走多深（图块）
static inline ShadowProbe probeRay(float2 p, float s, float receiver, float margin, float stride,
	float2 slots, float2 slotOrigin, float2 texel, float range, texture2d<float> reliefTex, sampler reliefSmp)
{
	ShadowProbe result = {0.0, 0.0, false};
	float4 c = reliefTex.sample(reliefSmp, windowToUV(p, slots, slotOrigin));
	if(c.a < 0.2)
		return result;

	float3 enc = c.rgb / c.a;
	float height = enc.b * range;
	float cover = smoothstep(0.2, 0.6, c.a);
	// 修仙建筑（R、G 记号，与主着色器 vividMark 一致）里只有 G 记了 2 或 4 的投影，其余（会飘的旗子、布条，贴地的）不当遮挡物
	float building = smoothstep(0.015, 0.028, enc.r) * (1.0 - smoothstep(0.06, 0.09, enc.r)) * (1.0 - smoothstep(0.015, 0.03, enc.g));
	float casts = building * smoothstep(0.003, 0.006, enc.g) * buildingCast;
	if(casts > 0.001)
	{
		// 剪影边缘上 casts 是半成的：只拿它打折挡住多少，高度、厚度都照实算，不然会得出半厚不厚的板子
		float caster = max(height - buildingCastFloor, 0.0) * buildingCastHeight;
		float diff = caster - (receiver + s) - margin;
		float soft = buildingCastSoft + buildingCastPenumbra * s;
		float end = buildingCastThickness + buildingCastFade;
		result.near = diff > -soft - stride && diff < end + stride;
		float occlusion = smoothstep(-soft, soft, diff) * (1.0 - smoothstep(buildingCastThickness, end, diff)) * cover * casts;
		// 踩在两件东西前后叠着的交界上（前面的山盖住后面的酒楼），高度是两件混出来的，碰上了也不算：不然影子旁边撒一片碎点
		if(occlusion > 0.01 && footSpread(p, height, slots, slotOrigin, texel, range, reliefTex, reliefSmp) <= buildingCastSplit)
			result.cast = occlusion * (1.0 - buildingCastTip * smoothstep(0.3, 1.0, s / max(caster, 0.3)));
		return result;
	}
	if(building > 0.05)
		return result;

	float diff = height - (receiver + s) - margin;
	// 半影随距离变宽：离遮挡物越远（射线升得越高）影子边越虚，影子梢也就不是一刀切的直边
	float soft = 0.06 + 0.22 * s;
	float thickness = 0.5 + 0.8 * height;
	float occlusion = smoothstep(-soft, soft, diff) * (1.0 - smoothstep(thickness, thickness + 0.4, diff)) * cover;
	// 影子靠近根部浓，外半段渐淡（天光照进来），梢部剩一半。整片一样深的长条看上去像贴上去的（2026-11-17 用户反馈雪地树影假）
	result.shadow = occlusion * (1.0 - 0.5 * smoothstep(0.3, 1.0, s / max(height, 0.3)));
	return result;
}

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> mainTex [[texture(0)]], sampler mainSmp [[sampler(0)]],
	texture2d<float> reliefTex [[texture(1)]], sampler reliefSmp [[sampler(1)]])
{
	float2 slots = P.cache.zw;
	float2 slotOrigin = P.window.xy;
	float range = P.window.z;
	float2 rel = windowPosition(in.uv, slots, slotOrigin);

	// 接收者自己的高度：物件边缘与地面混在一起，按覆盖度取平均
	float4 here = reliefTex.sample(reliefSmp, in.uv);
	float receiver = here.b * range;
	// 物件表面只接受明显更高的遮挡物投下的影子（大山的影子落在林梢上）。立绘量出的高度对连绵的山脉不准——
	// 后排峰顶从前排山脚量起，偏高——不留余量的话山脉会被自己的后排峰顶罩住
	float margin = 0.45 * smoothstep(0.02, 0.2, receiver);

	float2 march = -float2(P.sun.x, P.sun.y + 1.0);
	float reach = P.sun.z;
	float shadow = 0.0;
	float cast = 0.0;   // 建筑投下的影子单独记（写进光照图 B），主着色器另按建筑的画法合成
	float2 texel = slots / P.cache.xy;
	const int steps = int(shadowSteps);
	float previous = 0.0;
	bool nearBefore = false;
	for(int i = 1; i <= steps; ++i)
	{
		// 近处步子小（细树干、矮石头的影子不漏），远处步子大
		float s = reach * pow(float(i) / float(steps), 1.4);
		float2 p = rel + march * s;
		if(any(p < float2(0.0)) || any(p > slots))
			break;

		ShadowProbe hit = probeRay(p, s, receiver, margin, (s - previous) * 1.5, slots, slotOrigin, texel, range, reliefTex, reliefSmp);
		shadow = max(shadow, hit.shadow);
		cast = max(cast, hit.cast);
		// 建筑压成了薄板，照这个步距会漏：影子边上一排锯齿、影子里一道道条纹。快碰到时把这一步再分三段。
		// 全程加密到 96 步也干净，但整张图每个点都要多走，帧率 75 掉到 70
		if((hit.near || nearBefore) && cast < 0.98)
		{
			for(int k = 1; k < 3; ++k)
			{
				float between = mix(previous, s, float(k) / 3.0);
				ShadowProbe extra = probeRay(rel + march * between, between, receiver, margin, 0.0, slots, slotOrigin, texel, range, reliefTex, reliefSmp);
				cast = max(cast, extra.cast);
			}
		}
		nearBefore = hit.near;
		previous = s;
	}

	// 建筑贴地阴影（G）：正上方三处、左右斜上方各一处看是不是建筑，离剪影下沿越近、头顶越多处是建筑就越深
	float foot = 0.0;
	if(buildingFootShadow > 0.0)
	{
		const float3 taps[5] = {float3(0.0, 0.3, 0.3), float3(0.0, 0.65, 0.25), float3(0.0, 1.0, 0.15),
			float3(-0.5, 0.55, 0.15), float3(0.5, 0.55, 0.15)}; // x、往上多远（乘 buildingFootReach）、权重
		for(int k = 0; k < 5; ++k)
			foot += taps[k].z * cultivationMark(reliefTex.sample(reliefSmp,
				windowToUV(rel + float2(taps[k].x, -taps[k].y) * buildingFootReach, slots, slotOrigin))).y;
		foot = buildingFootShadow * saturate(foot);
	}

	main0_out out;
	out.color = float4(shadow, min(foot, 0.6), cast, 1.0);
	return out;
}
)SHADOWMSL";

/// 水墨云海迷雾（2026-11-18）：第三个片元着色器，在粒子之后画，代替原来直接叠覆盖层的那一步。
/// 主纹理就是覆盖层（路径、图标；云雾模式下没有原版迷雾），先按云雾场画云，再把覆盖层按预乘 alpha 叠在云上，输出预乘颜色。
///
/// 云雾场每个图块一个像素（R 浓度、G 正在散开的程度、B 在法术射程外），按地图坐标线性取样，四点平均抹圆，同时得出梯度（迷雾深处在哪边）。
/// 云的边缘在“浓度 + 噪声起伏”过阈值处：浓度 0.5 正好在看得见与看不见的图块交界，噪声让它不规则地鼓出、凹进，并随风缓缓流动；
/// 边缘外还有一圈半透明的薄雾慢慢淡开。完全在迷雾里的图块（地图缓存那里只有空地面）浓度为 1，不论噪声多少都是不透明的。
/// 揭开时浓度由地图缓存按离已探索处的远近依次降到 0，边缘一路退向迷雾深处；散开的程度越大，噪声扭得越厉害、打着旋、
/// 往迷雾深处推开，纸面变薄、墨边变浓往外洇——像墨被水晕开散去。
///
/// 画法是东方水墨（2026-11-18 用户嫌白色体积云没有水墨韵味，重做）：暖米色宣纸底带纤维，横向大片湿笔淡墨烟云随风流动、
/// 墨干处有水渍边；云靠淡墨烘托留白；云海里有装饰性的淡墨远山（固定在地图上）；边缘是宣纸洇墨的毛边、淡墨勾边，外面一层淡墨烟。
/// 昼夜色调与合成着色器一致，夜里纸色压暗偏青；在法术射程外的云压暗（原版画成纯黑）。
///
/// 取样：覆盖层 1 次、云雾场 5 次（小纹理）；有云的像素再取噪声十几次（256 × 256 的小纹理），远山每组 2 次。看得见的地方取完云雾场就返回。
const char * const fogShaderSource = R"FOGMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 cache;  // xy：缓存纹理像素尺寸；zw：槽位数（图块）
	float4 world;  // xy：可见窗口左上角图块的地图坐标；zw：该图块所在槽位
	float4 misc;   // x：时间（秒）；y：屏幕上一个图块多少像素；zw：云雾场尺寸（图块）
	float4 sun;    // xyz：指向太阳的方向（屏幕坐标：x 右、y 上、z 朝镜头）；w：天黑的程度
	float4 grade;  // rgb：整幅画面的时段色调；w：夜里颜色褪掉多少
	float4 style;  // x：地下（1）还是地上（0）
	float4 parallax;       // 立牌透视（见主着色器）：x 俯仰 t（0 为不透视）；y 地图视图半高 H（图块）；z 地面纵向压扁 s
	float4 parallaxCenter; // xy：镜头，即地图视图正中的地图坐标
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

static inline float2 windowPosition(float2 uv, float2 slots, float2 slotOrigin)
{
	return fmod(uv * slots - slotOrigin + slots, slots);
}

// 云雾场按地图坐标取样：图块 (x, y) 的像素中心在地图坐标 (x + 0.5, y + 0.5)，线性插值，地图外夹到边缘的值
static inline float4 fogAt(texture2d<float> fogTex, sampler fogSmp, float2 world, float2 size)
{
	return fogTex.sample(fogSmp, world / size);
}

// 云团：大团约 3.5 个图块（噪声 R），上面鼓着约 1.7 个图块的云头（G）。
// x 是云头的形状——取“鼓包”（|2n−1|，两团之间凹进去，谷底磨圆），边缘就是一个个圆鼓鼓的云头；y 是平滑的高低
static inline float2 cloudForm(texture2d<float> noiseTex, sampler noiseSmp, float2 p)
{
	float big = noiseTex.sample(noiseSmp, p * (1.0 / 28.0)).r;
	float mid = noiseTex.sample(noiseSmp, p * (1.0 / 14.0) + float2(0.71, 0.23)).g;
	float d = mid * 2.0 - 1.0;
	float puff = sqrt(d * d + 0.03) - 0.17;
	return float2(big * 0.58 + puff * 0.40, big * 0.62 + mid * 0.38);
}

static inline float2 hash22(float2 p)
{
	float3 q = fract(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
	q += dot(q, q.yzx + 33.33);
	return fract((q.xx + q.yz) * q.zy);
}

// 一组山在 q 处的墨（0~1）。id 是这组山所在的格子，cell 是格子大小，shift 是这一行横向错开多少
static inline float mountainGroup(float2 q, float2 id, float2 cell, float shift, texture2d<float> noiseTex, sampler noiseSmp)
{
	float2 a = hash22(id);
	float2 b = hash22(id + float2(17.3, 5.1));
	float2 c = hash22(id + float2(3.7, 29.9));
	if(a.x > 0.5)
		return 0.0;
	// 位置、大小都放开：有的是一座孤峰，有的是一溜矮山，山脚高低错开，不排成一行
	float x0 = (id.x + 0.2 + 0.6 * a.y) * cell.x - shift;
	float baseY = (id.y + 0.4 + 0.5 * b.x) * cell.y;
	float halfWidth = 2.2 + 4.0 * b.y;
	float height = (1.2 + 2.6 * c.x) * (0.6 + 0.4 * halfWidth / 6.2);
	float dx = (q.x - x0) / halfWidth;
	if(abs(dx) >= 1.3)
		return 0.0;
	// 主峰位置、尖锐程度随机，两侧的次峰有的有、有的没有
	float sharp = 1.1 + 0.7 * c.y;
	float main = pow(max(1.0 - abs(dx - (c.x - 0.5) * 0.5) / 0.75, 0.0), sharp);
	float left = pow(max(1.0 - abs(dx + 0.5 + 0.2 * b.x) / 0.5, 0.0), 1.3) * step(0.35, c.y) * (0.35 + 0.35 * a.y);
	float right = pow(max(1.0 - abs(dx - 0.55 - 0.2 * a.y) / 0.55, 0.0), 1.3) * step(c.y, 0.75) * (0.3 + 0.4 * b.x);
	float ridge = noiseTex.sample(noiseSmp, float2(q.x * (1.0 / 2.7), id.y * 0.37 + a.x)).g;
	float profile = max(main, max(left, right)) * (0.88 + 0.24 * ridge);
	if(profile <= 0.0)
		return 0.0;
	float top = baseY - height * profile;
	float below = q.y - top;
	if(below < -0.1)
		return 0.0;
	// 山脊一笔：轮廓处最浓，往下很快淡成一层薄墨，再淡进云里；山脚整片淡出
	float crest = smoothstep(-0.05, 0.04, below);
	float stroke = 1.0 - smoothstep(0.0, 0.18, below);
	float body = exp(-below / (0.45 + 0.35 * height * profile));
	float foot = 1.0 - smoothstep(baseY - 1.2, baseY + 0.2, q.y);
	float rub = noiseTex.sample(noiseSmp, (q - float2(x0, 0.0)) * float2(1.0 / 0.6, 1.0 / 2.4)).b;
	float m = crest * (stroke * 0.55 + body * 0.6 * (0.7 + 0.6 * rub)) * foot;
	// 远近：有的淡、有的浓一些
	return m * (0.3 + 0.45 * b.x * b.x);
}

// 远山：云海里若隐若现的淡墨山。固定在地图上（不随镜头移动），按 13 × 9 个图块分格，约一半的格子里有一组山；
// 每一行横向错开、山脚高低不一，免得排成整齐的一排。山顶最高可伸进上一行，所以每个像素看本行和下一行、左中右三格。
// 纯装饰，与迷雾下真实的地形无关；只画在完全看不见的地方，不会和看得见的地形混淆
static inline float inkMountains(float2 q, texture2d<float> noiseTex, sampler noiseSmp)
{
	const float2 cell = float2(13.0, 9.0);
	float row = floor(q.y / cell.y);
	float ink = 0.0;
	for(int j = 0; j <= 1; ++j)
	{
		float ry = row + float(j);
		float shift = fract(ry * 0.618) * cell.x;
		float home = floor((q.x + shift) / cell.x);
		for(int i = -1; i <= 1; ++i)
			ink = max(ink, mountainGroup(q, float2(home + float(i), ry), cell, shift, noiseTex, noiseSmp));
	}
	return ink;
}

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> overlayTex [[texture(0)]], sampler overlaySmp [[sampler(0)]],
	texture2d<float> fogTex [[texture(1)]], sampler fogSmp [[sampler(1)]],
	texture2d<float> noiseTex [[texture(2)]], sampler noiseSmp [[sampler(2)]])
{
	main0_out out;
	float2 world = P.world.xy + windowPosition(in.uv, P.cache.zw, P.world.zw);
	float2 overUV = in.uv;
	// 立牌透视：覆盖层（路径、原版迷雾）贴在地面上，按透视反算出这一点下面的地面再取；云雾也按那一点的地图坐标算
	if(P.parallax.x > 0.0)
	{
		float2 p = world - P.parallaxCenter.xy;
		float k = 1.0 + P.parallax.x * p.y / P.parallax.y;
		world = P.parallaxCenter.xy + float2(p.x, p.y / P.parallax.z) / k;
		float2 clamped = clamp(world - P.world.xy, float2(0.001), P.cache.zw - 0.001);
		float2 wrapped = (clamped + P.world.zw) / P.cache.zw;
		overUV = wrapped - floor(wrapped);
	}
	float4 over = overlayTex.sample(overlaySmp, overUV);
	float2 size = P.misc.zw;
	float t = P.misc.x;

	// 四点平均把按图块的场抹圆（半径不到半个图块：完全在迷雾里的图块，四个点仍只落在它四周的迷雾图块上，浓度保持 1）
	const float r = 0.45;
	float4 fe = fogAt(fogTex, fogSmp, world + float2(r, 0.0), size);
	float4 fw = fogAt(fogTex, fogSmp, world - float2(r, 0.0), size);
	float4 fs = fogAt(fogTex, fogSmp, world + float2(0.0, r), size);
	float4 fn = fogAt(fogTex, fogSmp, world - float2(0.0, r), size);
	float4 field = (fe + fw + fs + fn) * 0.25;

	// 地图外夹着边缘的值。云整片铺到世界边界、在边界上齐齐收住（抗锯齿一个屏幕像素）：世界外紧贴的一圈是边框
	// （MapRendererBorder，模组可换成装裱的隔水），原来让云在边框外一个多图块内淡掉，边上没探索时会把边框盖住（2026-11-20）
	float2 beyond = max(-world, world - size);
	float edgePixel = 1.0 / max(P.misc.y, 1.0);
	float fade = 1.0 - smoothstep(-edgePixel, 0.0, max(beyond.x, beyond.y));
	float density = field.r * fade;
	if(density <= 0.003)
	{
		out.color = over;
		return out;
	}

	float stir = field.g;  // 正在散开的程度
	float dark = field.b;  // 在法术射程外
	float2 deeper = float2(fe.r - fw.r, fs.r - fn.r) / (2.0 * r); // 指向迷雾深处
	float detail = smoothstep(7.0, 20.0, P.misc.y); // 缩得很小时细纹淡出，免得闪

	// 烟云随风缓缓流动（与树木风场同向：往右、略往下）；低频噪声扭曲取样位置，形状慢慢变化。
	// 散开时扭曲加大、打着旋，往迷雾深处推开
	float2 drift = float2(0.16, 0.05) * t;
	float2 wq = world * (1.0 / 31.0) + float2(0.37, 0.11) + t * float2(0.0021, -0.0013);
	float2 warp = float2(noiseTex.sample(noiseSmp, wq).a, noiseTex.sample(noiseSmp, wq.yx + float2(0.53, 0.29)).r) - 0.5;
	float turn = stir * 1.3;
	warp = float2x2(cos(turn), sin(turn), -sin(turn), cos(turn)) * warp * (1.0 + stir * 0.7);
	float2 p = world - drift - deeper * stir * 0.9 + warp * 2.2;

	float2 form = cloudForm(noiseTex, noiseSmp, p);
	float fine = noiseTex.sample(noiseSmp, p * (1.0 / 10.0) + float2(0.13, 0.57)).b;
	// 宣纸的纤维：洇墨的边缘顺着纤维走，是毛的，不是光滑的弧
	float fiber = noiseTex.sample(noiseSmp, world * (1.0 / 2.1) + float2(0.41, 0.83)).a * 0.6
		+ noiseTex.sample(noiseSmp, world * (1.0 / 0.8) + float2(0.17, 0.29)).b * 0.4;

	// 边缘：浓度加起伏过阈值。起伏有大团、云头和纸纤维三层，边缘是一个个云头，细看是洇开的毛边；散开时毛边更乱
	float small = noiseTex.sample(noiseSmp, p * (1.0 / 7.2) + float2(0.29, 0.83)).g * 2.0 - 1.0;
	float shape = form.x * 0.85 + (sqrt(small * small + 0.02) - 0.14) * 0.32 + (fine - 0.5) * 0.08 * detail;
	float wobble = 1.0 + stir * 0.3;
	float level = density + (shape - 0.46) * wobble + (fiber - 0.5) * (0.09 + 0.12 * stir) * detail;
	float body = smoothstep(0.42 - stir * 0.12, 0.52, level);
	// 完全在迷雾里（浓度 1，地图缓存那里只有空地面）必须不透明
	body = max(body, smoothstep(0.96, 0.995, density));
	// 边缘外一层淡墨烟，慢慢淡开
	float haze = smoothstep(0.24, 0.48, level) * (0.5 + 0.5 * fine) * 0.32;

	// ---- 画面：宣纸为底，淡墨烘出留白的云 ----
	const float3 paper = float3(0.86, 0.835, 0.78);
	const float3 inkColor = float3(0.13, 0.13, 0.14);
	float edgeZone = 1.0 - smoothstep(0.86, 0.985, density);
	float deep = smoothstep(0.9, 1.0, density); // 只在完全看不见的地方画远山、烟云的重墨

	// 烟云：横向拉长的淡墨带，随风流动；墨干处边上略聚（水渍边）
	float2 bq = float2(p.x * (1.0 / 40.0), p.y * (1.0 / 12.0));
	float bandN = noiseTex.sample(noiseSmp, bq + float2(0.13, 0.71)).r * 0.78 + noiseTex.sample(noiseSmp, bq * float2(2.3, 1.9) + float2(0.57, 0.09)).g * 0.22;
	float wash = smoothstep(0.52, 0.90, bandN);
	float pool = smoothstep(0.50, 0.56, bandN) * (1.0 - smoothstep(0.56, 0.64, bandN));
	float ink = wash * 0.2 + pool * 0.05 * detail;

	// 远山：固定在地图上。原来带视差（比地面移得慢），镜头跟着英雄走时山也跟着滑，看上去像山在动（2026-11-18 用户反馈）
	// 缩得很小时（屏幕上一个图块不到二十几个像素）远山只剩满屏的小三角，像撒了一地帐篷，淡出
	// 地下没有远山（2026-11-19 用户：地下不该有云）
	bool underground = P.style.x > 0.5;
	float hills = underground ? 0.0 : inkMountains(world, noiseTex, noiseSmp) * deep * smoothstep(16.0, 28.0, P.misc.y);

	// 云：留白。云头盖住烟云和山腰（云遮山），云头下沿勾一笔淡墨、染一点淡墨，笔触时断时续
	float cloudWhite = smoothstep(0.50, 0.72, form.x);
	float formBelow = cloudForm(noiseTex, noiseSmp, p + float2(0.0, 0.35)).x;
	float underside = smoothstep(0.0, 0.06, form.x - formBelow);
	float cloudShade = smoothstep(0.28, 0.50, form.x) * (1.0 - smoothstep(0.50, 0.62, form.x)) * underside;

	ink = ink * (1.0 - cloudWhite * 0.85) + hills * (1.0 - cloudWhite * 0.9);
	ink += cloudShade * 0.10;

	// 边缘：里侧一道淡墨（墨洇到边上聚起来的水渍），最外一笔细一些的墨边；散开时墨被水晕开，这一道变浓、往外洇
	float inner = smoothstep(0.46, 0.52, level) * (1.0 - smoothstep(0.52, 0.70, level)) * edgeZone;
	float contour = smoothstep(0.42, 0.46, level) * (1.0 - smoothstep(0.46, 0.51, level)) * edgeZone;
	ink += inner * 0.07 + contour * (0.13 + 0.25 * stir) * (0.6 + 0.4 * fiber);

	float3 color = mix(paper * (0.96 + (fiber - 0.5) * 0.08 * detail), inkColor, clamp(ink, 0.0, 0.9));

	// 地下：不是云海，是一片泼墨的幽暗——浓墨底子带宣纸纤维，上面只有横向缓缓流动、颜色略浅的墨烟，
	// 云面的大起伏只留成浓淡变化（墨分五色），没有留白的云头；边上里侧略浅，像墨洇开，最外一笔更浓的墨边
	const float3 deepInk = float3(0.15, 0.145, 0.14);
	const float3 smokeInk = float3(0.34, 0.33, 0.31);
	if(underground)
	{
		float smoke = wash * 0.55 + pool * 0.12 * detail + smoothstep(0.35, 0.75, form.y) * 0.12;
		color = mix(deepInk, smokeInk, smoke) * (0.95 + (fiber - 0.5) * 0.12 * detail);
		color = mix(color, smokeInk * 0.85, inner * 0.35);
		color = mix(color, deepInk * 0.5, contour * 0.5 * detail);
	}

	// 法术射程外压暗
	color *= 1.0 - 0.6 * dark;

	// 时段色调；夜里纸色暗下来、偏青
	color *= P.grade.rgb;
	float night = P.sun.w;
	float luma = dot(color, float3(0.299, 0.587, 0.114));
	color = mix(color, float3(luma), P.grade.w * 0.6);
	color = mix(color, color * float3(0.32, 0.35, 0.44), night);

	// 外面一圈淡墨烟是半透明的灰，正在散开的云变薄
	float3 hazeColor = (underground ? mix(deepInk, smokeInk, 0.35) : mix(paper, inkColor, 0.18)) * P.grade.rgb;
	hazeColor = mix(hazeColor, hazeColor * float3(0.32, 0.35, 0.44), night);
	float alpha = clamp(max(body, haze) * (1.0 - stir * 0.45), 0.0, 1.0);
	color = mix(hazeColor, color, body / max(max(body, haze), 1e-4));

	// 云在地上投一层淡影（光从上方来，影子落在云的下方）
	float above = fogAt(fogTex, fogSmp, world + float2(0.2, -0.42), size).r * fade;
	float shadow = smoothstep(0.42, 0.62, above + (shape - 0.46) * 0.6) * 0.22 * (1.0 - night * 0.6);

	// 预乘颜色：影子在云下，覆盖层（路径、图标）在最上
	float4 cloud = float4(color * alpha, alpha);
	cloud += float4(float3(0.03, 0.03, 0.04) * shadow, shadow) * (1.0 - alpha);
	out.color = over + cloud * (1.0 - over.a);
	return out;
}
)FOGMSL";

/// 辉光（2026-11-18）：第四个片元着色器，两种用法（Params.texel.z）。
///   0：从地图离屏图里取自发光缩成 1/4。主着色器把熔岩裂缝、水面波光、灯火辉光的自发光程度写在 alpha 里，粒子、云雾画进离屏图时
///      只会把它压低（云遮住熔岩就不再发光），所以这里取 颜色 × alpha。四个双线性取样各平均 2 × 2，合起来是 4 × 4 的平均。
///   1：把 1/4 图模糊缩成 1/16：4 × 4 个双线性取样、间隔 2 个像素、按 1:3:3:1 加权，约是 8 × 8 像素的高斯模糊。
/// 输出不透明，按覆盖画进辉光图。
const char * const bloomShaderSource = R"BLOOMMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 texel; // xy：源纹理一个像素在纹理坐标里多大；z：0 取自发光、1 模糊
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> mainTex [[texture(0)]], sampler mainSmp [[sampler(0)]])
{
	float2 px = P.texel.xy;
	float3 sum = float3(0.0);
	if(P.texel.z < 0.5)
	{
		for(int k = 0; k < 4; ++k)
		{
			float2 o = float2((k & 1) != 0 ? 1.0 : -1.0, (k & 2) != 0 ? 1.0 : -1.0);
			float4 c = mainTex.sample(mainSmp, in.uv + o * px);
			sum += c.rgb * c.a;
		}
		sum *= 0.25;
	}
	else
	{
		const float weight[4] = {1.0, 3.0, 3.0, 1.0};
		for(int j = 0; j < 4; ++j)
			for(int i = 0; i < 4; ++i)
				sum += mainTex.sample(mainSmp, in.uv + float2(float(i) * 2.0 - 3.0, float(j) * 2.0 - 3.0) * px).rgb * (weight[i] * weight[j]);
		sum *= 1.0 / 64.0;
	}
	main0_out out;
	out.color = float4(sum, 1.0);
	return out;
}
)BLOOMMSL";

/// 补物件细节的两个着色器（fitShaderSource、postShaderSource）共用的取样函数，接在各自的 Params 后面；两边的 Params 都有 map、cache
#define OBJECT_SAMPLING_MSL R"SAMPLEMSL(
// 物件细节（2026-12-16）：离屏图按窗口点数合成，Retina 上只有屏幕一半的分辨率，物件贴图再清楚也被它糊掉；
// 把合成提到全分辨率又要多算 4 倍（实测 102 → 42 FPS）。所以合成照旧，到后处理（本来就是全分辨率）再补：
// 看附近 3×3 个离屏像素，拟合“合成后的颜色 = a1 × 物件贴图颜色 + a2 × 物件覆盖度 + b”，a1 就是这里的受光、调色，a2 是背后地面的颜色；
// 再用全分辨率取的物件贴图，减去离屏图当时取到的，按 a1、a2 补上差值。盖着云雾、树的地方两者不相关，a1、a2 近于 0，自然不补。
// 随风摆的建筑（木城、灵木坊等，2026-12-18）画在摇摆层：有摇摆物件的地方再取那一层，按合成着色器的叠法（见那边的 stackObjects）叠好。
// 会摆的叶子、布这一刻在哪儿这里不知道，补了会错位，按它摆多少收掉；不动的房屋、城墙、树干照补
static inline float2 cacheUV(float2 pixel, constant Params & P)
{
	float2 tile = clamp((pixel - P.map.xy) / P.map.z, float2(0.001), P.cache.xy - 0.001);
	return (tile + P.cache.zw) / P.cache.xy;
}

static inline float4 objectAt(float2 pixel, bool swaying, constant Params & P, texture2d<float> objectTex, sampler objectSmp,
	texture2d<float> swayTex, sampler swaySmp, texture2d<float> windTex, sampler windSmp)
{
	float2 uv = cacheUV(pixel, P);
	float4 s = objectTex.sample(objectSmp, uv);
	if(!swaying)
		return s;
	float4 tree = swayTex.sample(swaySmp, uv);
	float4 ahead = s * min(1.0, windTex.sample(windSmp, uv).a / max(s.a, 0.001));
	return ahead + tree * (1.0 - ahead.a) + (s - ahead) * (1.0 - tree.a);
}

)SAMPLEMSL"

/// 补物件细节，第一步（2026-12-18 从后处理里拆出来）：在离屏图的分辨率上算好每一点的 a1、a2（见上面的说明），
/// 存成一张小图给后处理查。原先全在后处理里算，全分辨率的每个像素要取 20 次贴图，放到最大、默认缩放都掉四分之一的帧。
/// 输出：rgb 是 a2（128 为 0，每 100 为 1），a 是 a1（三个颜色合用一个，除以 1.275）；没有物件、会摆的叶子、没把握的地方都是 0
const char * const fitShaderSource = R"FITMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 frame;  // xy：离屏图尺寸（像素）
	float4 map;    // xy：可见窗口左上角图块的左上角在离屏图上的位置（像素）；z：一个图块多少像素
	float4 cache;  // xy：缓存横竖各几格；zw：环形存放的起点（格）
	float4 detail; // x 补多少；y 拟合时离得远的像素降权多快；z 增益上限；w 拟合的收缩量（越大，反差越小的地方补得越少）
	float4 sure;   // 把握低于 x 不补，高于 y 照补
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

)FITMSL" OBJECT_SAMPLING_MSL R"FITMSL(
fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> frameTex [[texture(0)]], sampler frameSmp [[sampler(0)]],
	texture2d<float> objectTex [[texture(1)]], sampler objectSmp [[sampler(1)]],
	texture2d<float> swayTex [[texture(2)]], sampler swaySmp [[sampler(2)]],
	texture2d<float> windTex [[texture(3)]], sampler windSmp [[sampler(3)]])
{
	main0_out out;
	out.color = float4(float3(128.0 / 255.0), 0.0);

	float2 center = floor(in.uv * P.frame.xy) + 0.5;
	float4 wind = windTex.sample(windSmp, cacheUV(center, P));
	bool swaying = wind.b > 0.002;
	float still = 1.0;
	if(swaying)
	{
		still = 1.0 - smoothstep(0.015, 0.06, max(wind.r, wind.g) / max(wind.b, 0.02) * (1.0 - wind.a));
		if(still < 0.004)
			return out;
	}

	float4 seen[9];
	float covered = 0.0;
	for(int i = 0; i < 9; ++i)
	{
		seen[i] = objectAt(center + float2(float(i % 3) - 1.0, float(i / 3) - 1.0), swaying, P, objectTex, objectSmp, swayTex, swaySmp, windTex, windSmp);
		covered = max(covered, seen[i].a);
	}
	if(covered < 0.004)
		return out;

	float sum = 0.0;
	float4 meanO = float4(0.0);      // 物件颜色（预乘）、覆盖度
	float3 meanF = float3(0.0);
	float3 oo = float3(0.0);
	float aa = 0.0;
	float3 oa = float3(0.0);
	float3 fo = float3(0.0);
	float3 fa = float3(0.0);
	float3 ff = float3(0.0);
	for(int i = 0; i < 9; ++i)
	{
		float2 d = float2(float(i % 3) - 1.0, float(i / 3) - 1.0);
		float3 f = frameTex.sample(frameSmp, (center + d) / P.frame.xy).rgb;
		float4 o = seen[i];
		float w = exp(-dot(d, d) * P.detail.y);
		sum += w;
		meanO += o * w;
		meanF += f * w;
		oo += o.rgb * o.rgb * w;
		aa += o.a * o.a * w;
		oa += o.rgb * o.a * w;
		fo += f * o.rgb * w;
		fa += f * o.a * w;
		ff += f * f * w;
	}
	float inv = 1.0 / sum;
	meanO *= inv;
	meanF *= inv;
	const float epsilon = P.detail.w;
	oo = oo * inv - meanO.rgb * meanO.rgb + epsilon;
	aa = aa * inv - meanO.a * meanO.a + epsilon;
	oa = oa * inv - meanO.rgb * meanO.a;
	fo = fo * inv - meanF * meanO.rgb;
	fa = fa * inv - meanF * meanO.a;
	const float3 one = float3(1.0);
	float a1 = clamp(dot(fo * aa - fa * oa, one) / max(dot(oo * aa - oa * oa, one), 1e-9), 0.0, P.detail.z);
	float3 a2 = clamp((fa - a1 * oa) / aa, -1.2, 1.2);

	// 把握：这一带颜色的起伏有几成是物件贴图说得清的。选中描边、粒子、云影的边压在建筑上时说不清，硬补会把底下的砖瓦漏到光边上
	ff = max(ff * inv - meanF * meanF, 0.0);
	float explained = dot(a1 * fo + a2 * fa, one) / (dot(ff, one) + epsilon);
	float amount = smoothstep(P.sure.x, P.sure.y, explained) * still * P.detail.x;
	out.color = float4((a2 * amount * 100.0 + 128.0) / 255.0, a1 * amount / 1.275);
	return out;
}
)FITMSL";

/// 后处理（2026-11-18）：第五个片元着色器，把地图离屏图画到窗口上，只画地图所在的矩形。
///   1. 辉光：1/4 图（四点帐篷，紧贴光源）加 1/16 图（晕得很开），亮处加得少，免得冲成一片白。
///   2. 统一色调：往水墨的设色拉——越艳的颜色收得越多（原版像素风的宝箱、资源金黄大红最艳，只能缓解），暗处偏墨青、亮处偏纸暖，
///      黑位抬成墨色、高光收成纸白（墨不会黑到发死，纸也不是纯白）。
///   3. 宣纸：纸浆厚薄不匀的云状斑、斜着的细长纤维，跟着地图走（与云雾的纸纹同一套地图坐标，滚动时纸不滑），亮处看得出纸、浓墨处盖住；
///      缩得很小时纤维小于一个像素，淡出免得闪。
///   4. 暗角：四角轻轻压暗、偏一点墨褐。
///   5. 边缘墨晕：地图边上一圈淡墨，像画到纸边时墨洇开——宽窄不匀（固定在屏幕上），里侧有一道墨聚起来的水渍边。
/// 取样：离屏图 1 次、辉光图 8 次（小纹理）、噪声 6 次、补细节的系数 1 次；有物件的地方再加 10 次。
const char * const postShaderSource = R"POSTMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 frame;  // xy：离屏图尺寸（像素）；zw：1/4 辉光图尺寸
	float4 bounds; // 地图视图露出来的矩形（离屏图像素）：左、上、宽、高
	float4 map;    // xy：可见窗口左上角图块的左上角在离屏图上的位置（像素）；z：一个图块多少像素；w：1/16 辉光图宽
	float4 world;  // xy：该图块的地图坐标；z：1/16 辉光图高；w：天黑的程度
	float4 tune;   // x：辉光强度；y：调色强度；z：宣纸纹理强度；w：暗角与墨晕强度
	float4 cache;  // xy：缓存横竖各几格；zw：环形存放的起点（格）
	float4 detail; // 补物件细节：x 补多少（0 不补）
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

static inline float3 tent(texture2d<float> tex, sampler smp, float2 uv, float2 step)
{
	return 0.25 * (tex.sample(smp, uv + step * float2(-1.0, -1.0)).rgb
		+ tex.sample(smp, uv + step * float2(1.0, -1.0)).rgb
		+ tex.sample(smp, uv + step * float2(-1.0, 1.0)).rgb
		+ tex.sample(smp, uv + step * float2(1.0, 1.0)).rgb);
}


)POSTMSL" OBJECT_SAMPLING_MSL R"POSTMSL(
// 补物件细节，第二步（第一步算系数，见 fitShaderSource）：a1、a2 查小图，再用全分辨率取的物件贴图减去离屏图当时取到的，按系数补上差值
static inline float3 withObjectDetail(float3 color, float2 uv, float2 pixel, constant Params & P, texture2d<float> frameTex, sampler frameSmp,
	texture2d<float> fitTex, sampler fitSmp, texture2d<float> objectTex, sampler objectSmp, texture2d<float> swayTex, sampler swaySmp, texture2d<float> windTex, sampler windSmp)
{
	float4 fit = fitTex.sample(fitSmp, uv);
	float3 a2 = (fit.rgb * 255.0 - 128.0) / 100.0;
	float a1 = fit.a * 1.275;
	if(a1 < 0.008 && max(abs(a2.r), max(abs(a2.g), abs(a2.b))) < 0.012) // 空地、云雾、会摆的叶子
		return color;

	bool swaying = windTex.sample(windSmp, cacheUV(pixel, P)).b > 0.002;
	float2 corner = floor(pixel - 0.5) + 0.5;
	float2 f = pixel - corner;
	float4 shown = float4(0.0); // 离屏图线性放大后，这一点里物件贴图的成分
	float3 low = float3(1.0);
	float3 high = float3(0.0);
	for(int i = 0; i < 4; ++i)
	{
		float2 step = float2(float(i & 1), float(i >> 1));
		float2 side = mix(1.0 - f, f, step);
		shown += objectAt(corner + step, swaying, P, objectTex, objectSmp, swayTex, swaySmp, windTex, windSmp) * (side.x * side.y);
		float3 c = frameTex.sample(frameSmp, (corner + step) / P.frame.xy).rgb;
		low = min(low, c);
		high = max(high, c);
	}
	float4 missing = objectAt(pixel, swaying, P, objectTex, objectSmp, swayTex, swaySmp, windTex, windSmp) - shown;
	float3 better = color + a1 * missing.rgb + a2 * missing.a;
	return clamp(better, max(low - 0.25, 0.0), high + 0.08); // 亮处收紧些：拟合不准时棱线上会冒白点
}

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> frameTex [[texture(0)]], sampler frameSmp [[sampler(0)]],
	texture2d<float> nearTex [[texture(1)]], sampler nearSmp [[sampler(1)]],
	texture2d<float> farTex [[texture(2)]], sampler farSmp [[sampler(2)]],
	texture2d<float> noiseTex [[texture(3)]], sampler noiseSmp [[sampler(3)]],
	texture2d<float> fitTex [[texture(4)]], sampler fitSmp [[sampler(4)]],
	texture2d<float> objectTex [[texture(5)]], sampler objectSmp [[sampler(5)]],
	texture2d<float> swayTex [[texture(6)]], sampler swaySmp [[sampler(6)]],
	texture2d<float> windTex [[texture(7)]], sampler windSmp [[sampler(7)]])
{
	float2 uv = in.uv;
	float2 pixel = uv * P.frame.xy;
	float3 color = frameTex.sample(frameSmp, uv).rgb;
	if(P.detail.x > 0.0)
		color = withObjectDetail(color, uv, pixel, P, frameTex, frameSmp, fitTex, fitSmp, objectTex, objectSmp, swayTex, swaySmp, windTex, windSmp);
	float night = P.world.w;

	// 1. 辉光
	float3 nearGlow = tent(nearTex, nearSmp, uv, 1.0 / P.frame.zw);
	float3 farGlow = tent(farTex, farSmp, uv, 0.75 / float2(P.map.w, P.world.z));
	float3 bloom = (nearGlow * 0.8 + farGlow * 1.4) * P.tune.x;
	color += bloom * (1.0 - 0.5 * saturate(color));

	// 2. 统一色调
	float g = P.tune.y;
	float lum = dot(color, float3(0.299, 0.587, 0.114));
	float hi = max(color.r, max(color.g, color.b));
	float lo = min(color.r, min(color.g, color.b));
	float sat = (hi - lo) / max(hi, 1e-3);
	color = mix(float3(lum), color, 1.0 - g * (0.08 + 0.30 * smoothstep(0.35, 0.9, sat)));
	float3 tint = mix(float3(0.95, 0.975, 1.02), float3(1.025, 1.0, 0.95), smoothstep(0.12, 0.7, lum));
	color *= mix(float3(1.0), tint, g);
	float3 inkFloor = float3(0.05, 0.05, 0.06) * (1.0 - 0.6 * night);
	const float3 paperTop = float3(0.97, 0.95, 0.905);
	color = mix(color, inkFloor + color * (paperTop - inkFloor), g);

	// 3. 宣纸（噪声的 R、G 通道一团约 1/12 纹理宽，B、A 约 1/36）
	float2 world = P.world.xy + (pixel - P.map.xy) / max(P.map.z, 1e-3);
	float detail = smoothstep(12.0, 26.0, P.map.z);
	float pulp = noiseTex.sample(noiseSmp, world * 0.13 + float2(0.31, 0.77)).r * 0.65
		+ noiseTex.sample(noiseSmp, world * 0.37 + float2(0.63, 0.12)).g * 0.35;
	float2 r1 = float2(dot(world, float2(0.94, 0.34)), dot(world, float2(-0.34, 0.94)));
	float2 r2 = float2(dot(world, float2(0.50, -0.87)), dot(world, float2(0.87, 0.50)));
	float f1 = noiseTex.sample(noiseSmp, r1 * float2(0.024, 0.42) + float2(0.17, 0.41)).b;
	float f2 = noiseTex.sample(noiseSmp, r2 * float2(0.030, 0.50) + float2(0.52, 0.86)).a;
	float fibers = (smoothstep(0.64, 0.80, f1) * 0.6 + smoothstep(0.66, 0.82, f2) * 0.4) * detail;
	float paperShow = mix(0.35, 1.0, smoothstep(0.15, 0.7, lum)) * P.tune.z;
	color *= 1.0 + (pulp - 0.5) * 0.08 * paperShow;
	color = mix(color, color * 0.94 + float3(0.04, 0.038, 0.034) * (1.0 - 0.7 * night), fibers * 0.7 * paperShow);

	// 4. 暗角
	float2 q = (pixel - P.bounds.xy) / max(P.bounds.zw, float2(1.0));
	float vignette = smoothstep(0.7, 1.5, length((q - 0.5) * float2(2.0, 1.85))) * P.tune.w;
	color = mix(color, color * float3(0.78, 0.74, 0.70), vignette * 0.55);

	// 5. 边缘墨晕：宽度按地图区域大小缩放（800 像素高时约 28 像素），起伏固定在屏幕上
	float edge = min(min(pixel.x - P.bounds.x, P.bounds.x + P.bounds.z - pixel.x), min(pixel.y - P.bounds.y, P.bounds.y + P.bounds.w - pixel.y));
	float scale = max(min(P.bounds.z, P.bounds.w) / 800.0, 0.25);
	float2 sp = pixel / scale;
	float ragged = (noiseTex.sample(noiseSmp, sp * (1.0 / 1400.0)).r - 0.5) * 26.0
		+ (noiseTex.sample(noiseSmp, sp * (1.0 / 420.0) + float2(0.37, 0.61)).b - 0.5) * 9.0;
	float reach = max((28.0 + ragged) * scale, 2.0);
	float wash = 1.0 - smoothstep(0.0, reach, edge);
	float ring = (edge - reach) / (2.0 * scale);
	float pool = exp(-ring * ring) * 0.6;
	float bleed = saturate((wash * wash * 0.55 + pool * 0.16) * P.tune.w);
	color = mix(color, float3(0.17, 0.16, 0.15) * (1.0 - 0.5 * night) + color * 0.25, bleed);

	main0_out out;
	out.color = float4(saturate(color), 1.0);
	return out;
}
)POSTMSL";

/// 悬停描边（2026-11-18 起，2026-12-19 改成用户选的甲方案“宣纸晕 + 墨线”）：三个片元着色器共用一套参数。
/// 主纹理先是地图缓存单独画出的悬停物件（透明底，四边形比物件大出一圈），前两遍在与它一样大的工作纹理上做闭运算：
///   第一遍（膨胀）：两圈各 16 点取最大值 → R；原 alpha → G；离轮廓的距离（八圈逐圈膨胀积出来，÷5.5）→ B
///   第二遍（腐蚀）：对 R 两圈取最小值 → 闭运算，叶缝、齿口填平，轮廓变圆顺；G、B 照抄
/// 第三遍画到地图上：闭运算外面一道有提按的墨线（闭运算按线宽再膨胀一次减去自己），外面托宣纸晕，叶缝里也铺满晕；
/// 只画在物件外，普通预乘叠加、不加色、不闪（2026-12-19 起去掉了一明一暗）。
/// 离线概念图与参数来源：h3_art_design/map-highlight-2026-12-19（tools/render.py 的 jia）。
#define HIGHLIGHT_MSL_COMMON R"HIGHLIGHTCOMMON(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 texel; // xy：纹理一个纹素在纹理坐标里多大；z：闭运算半径（纹素）；w：一个原版像素合几个纹素
	float4 halo;  // rgb：宣纸晕颜色；a：晕最浓处的不透明度
	float4 ink;   // rgb：墨线颜色；a：墨线不透明度（软边收紧的倍数见 sharp）
	float4 shape; // x：线宽（原版像素）；y：提按幅度（原版像素）；z：强度（淡入）；w：晕淡到 1/e 的距离（原版像素）
	float4 sharp; // x：墨线软边收紧的倍数（越大线越实）
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};
)HIGHLIGHTCOMMON"

const char * const highlightDilateShaderSource = HIGHLIGHT_MSL_COMMON R"HIGHLIGHTMSL(
fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> mainTex [[texture(0)]], sampler mainSmp [[sampler(0)]])
{
	float a0 = mainTex.sample(mainSmp, in.uv).a;
	float grown = a0;
	for(int k = 0; k < 16; ++k)
	{
		float angle = float(k) * (6.2831853 / 16.0);
		float2 dir = float2(cos(angle), sin(angle)) * P.texel.xy;
		grown = max(grown, mainTex.sample(mainSmp, in.uv + dir * P.texel.z).a);
		grown = max(grown, mainTex.sample(mainSmp, in.uv + dir * (P.texel.z * 0.5)).a);
	}
	// 离轮廓多远（原版像素，量到 5.5 为止）：由近到远八圈，每圈取最大值（= 膨胀到这个半径时盖没盖到），
	// 把“还没盖到”的程度按圈距积起来就是距离；直边、凸角、凹口都准，边上的半透明让它连续。相邻两圈错开半步免得出放射状条纹
	const float radii[8] = {0.5, 1.0, 1.5, 2.0, 2.75, 3.5, 4.5, 5.5};
	float distance = 0.0;
	float previous = 0.0;
	for(int ring = 0; ring < 8; ++ring)
	{
		float r = radii[ring] * P.texel.w;
		float reached = a0;
		for(int k = 0; k < 16; ++k)
		{
			float angle = (float(k) + 0.5 * float(ring & 1)) * (6.2831853 / 16.0);
			reached = max(reached, mainTex.sample(mainSmp, in.uv + float2(cos(angle), sin(angle)) * P.texel.xy * r).a);
		}
		distance += (1.0 - reached) * (radii[ring] - previous);
		previous = radii[ring];
	}
	main0_out out;
	out.color = float4(grown, a0, distance / 5.5, 1.0);
	return out;
}
)HIGHLIGHTMSL";

const char * const highlightErodeShaderSource = HIGHLIGHT_MSL_COMMON R"HIGHLIGHTMSL(
fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> mainTex [[texture(0)]], sampler mainSmp [[sampler(0)]])
{
	float4 c = mainTex.sample(mainSmp, in.uv);
	float closed = c.r;
	for(int k = 0; k < 16; ++k)
	{
		float angle = float(k) * (6.2831853 / 16.0);
		float2 dir = float2(cos(angle), sin(angle)) * P.texel.xy;
		closed = min(closed, mainTex.sample(mainSmp, in.uv + dir * P.texel.z).r);
		closed = min(closed, mainTex.sample(mainSmp, in.uv + dir * (P.texel.z * 0.5)).r);
	}
	// 闭运算不该比原轮廓小（取样圈之间漏掉的细处）：与原 alpha 取大，线只会往外让，不切进物件
	main0_out out;
	out.color = float4(max(closed, c.g), c.g, c.b, 1.0);
	return out;
}
)HIGHLIGHTMSL";

const char * const highlightShaderSource = HIGHLIGHT_MSL_COMMON R"HIGHLIGHTMSL(
fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> mainTex [[texture(0)]], sampler mainSmp [[sampler(0)]])
{
	float4 c = mainTex.sample(mainSmp, in.uv);
	float closed = c.r;
	float a0 = c.g;

	// 提按：按绕物件中心的角度，几个整数频率的正弦叠出粗细变化（一圈首尾接得上）
	float2 p = (in.uv - 0.5) / P.texel.xy;
	float theta = atan2(p.y, p.x);
	float wobble = (sin(theta * 2.0 + 1.3) / 2.0 + sin(theta * 3.0 + 4.1) / 3.0 + sin(theta * 5.0 + 2.2) / 5.0 + sin(theta * 9.0 + 5.0) / 9.0) / 1.1444;
	float width = max(P.shape.x + P.shape.y * wobble, 0.1) * P.texel.w;

	float grown = closed;
	for(int k = 0; k < 16; ++k)
	{
		float angle = float(k) * (6.2831853 / 16.0);
		float2 dir = float2(cos(angle), sin(angle)) * P.texel.xy;
		grown = max(grown, mainTex.sample(mainSmp, in.uv + dir * width).r);
		grown = max(grown, mainTex.sample(mainSmp, in.uv + dir * (width * 0.5)).r);
	}
	float outside = 1.0 - smoothstep(0.85, 1.0, a0);
	float ink = saturate((grown - closed) * P.sharp.x) * outside * P.ink.a;
	// 晕：按离轮廓的距离淡开（与概念图同一条曲线 exp(−(d/2.6)^1.4)），闭运算里（叶缝）铺满
	float distance = c.b * 5.5;
	float spread = max(closed, exp(-pow(distance / P.shape.w, 1.4)) * (1.0 - smoothstep(0.92, 1.0, c.b)));
	float halo = spread * (1.0 - a0) * P.halo.a;

	ink *= P.shape.z;
	halo *= P.shape.z;
	float alpha = ink + halo * (1.0 - ink);
	main0_out out;
	out.color = float4(P.ink.rgb * ink + P.halo.rgb * halo * (1.0 - ink), alpha);
	return out;
}
)HIGHLIGHTMSL";
#undef HIGHLIGHT_MSL_COMMON

/// 与着色器里 Params 一一对应，每项 16 字节对齐
struct MapUniforms
{
	float cache[4];
	float world[4];
	float misc[4];
	float sun[4];
	float sunColor[4];
	float shade[4];
	float camera[4];
	float atmos[4];
	float shadowDir[4];
	float grade[4];
	float terrain[4];
	float atlas[4];
	float cellMean[MapLayerCompositor::materialSets * MapLayerCompositor::materialsPerSet][4];
	float night[4];
	float weather[4];
	float lightInfo[4];
	float lightPos[MapLayerCompositor::maxLights][4];
	float lightColor[MapLayerCompositor::maxLights][4];
	float lightGrid[4];
	uint32_t lightCells[MapLayerCompositor::lightGridSize * MapLayerCompositor::lightGridSize];
	float printBox[4];
	float prints[MapLayerCompositor::maxFootprints][4];
	float river[4];
	float riverTex[4];
	float riverStrip[4];
	float riverFlow[4];
	float guard[4];
	float parallax[4];
	float parallaxCenter[4];
	float objectMap[4];
};

/// 与长投影预处理着色器的 Params 一一对应
struct ShadowUniforms
{
	float cache[4];
	float window[4];
	float sun[4];
};

/// 与云雾着色器的 Params 一一对应
struct FogUniforms
{
	float cache[4];
	float world[4];
	float misc[4];
	float sun[4];
	float grade[4];
	float style[4];
	float parallax[4];
	float parallaxCenter[4];
};

/// 云雾着色器：主纹理（覆盖层）加云雾场、噪声
constexpr Uint32 fogSamplerCount = 3;

/// 与辉光着色器的 Params 一一对应
struct BloomUniforms
{
	float texel[4];
};

/// 与后处理着色器的 Params 一一对应
struct PostUniforms
{
	float frame[4];
	float bounds[4];
	float map[4];
	float world[4];
	float tune[4];
	float cache[4];
	float detail[4];
};

/// 与 fitShaderSource 的 Params 一一对应
struct FitUniforms
{
	float frame[4];
	float map[4];
	float cache[4];
	float detail[4];
	float sure[4];
};

/// 与悬停描边着色器的 Params 一一对应
struct HighlightUniforms
{
	float texel[4];
	float halo[4];
	float ink[4];
	float shape[4];
	float sharp[4];
};

/// 后处理着色器：主纹理（离屏图）加两级辉光图、噪声、补细节的系数、物件层、摇摆层、风场遮罩
constexpr Uint32 postSamplerCount = 8;
/// 算补细节系数的着色器：主纹理（离屏图）加物件层、摇摆层、风场遮罩
constexpr Uint32 fitSamplerCount = 4;

/// 后处理的强度（2026-11-18 初版，实机调）：辉光、统一色调、宣纸纹理、暗角与边缘墨晕
constexpr float bloomStrength = 1.0f;
/// 统一色调（收艳、冷暖、纸墨范围）：2026-12-09 用户要关掉（原 0.85）。同日查“贴图发黄”时实测它不是发黄的来源（主因是时段跟回合走，
/// 见设置 video.mapSunClock），关掉后亮处偏黄不变、草地更饱和（h3_art_design/terrain-inkcolor-2026-12-08/tools/sun_ab.py）。
/// 为 0 时 undoPostGrade 原样返回，资源宝物、河带、海面的反变换自然失效，不必另改
constexpr float gradeStrength = 0.0f;
/// 修仙建筑（起伏层记号，见着色器 vividMark、buildingMark）不受统一色调影响的程度：1 为完全保住原色（2026-11-18 用户要求建筑不被调色罩灰）。
/// 2026-11-19 用户又嫌建筑像贴上去的：整张图都收艳、压墨青，只有建筑不变，就和周围不在一个色调里。第一版降到一半，
/// 第二版建筑另做明度匹配（着色器 matchBuildingTone），统一色调也照常吃，降到 0。资源与宝物照旧全保。
/// 2026-12-05 用户嫌建筑和地形色调太近：收艳、黑位抬墨把建筑的深色和颜色一起抹平了，回到 1（A/B 对比见 h3_art_design/map-readability-2026-12-05）
constexpr float vividStrength = 1.0f;
constexpr float paperStrength = 1.0f;
constexpr float frameStrength = 1.0f;

/// 大地图画面实验参数（2026-12-05，地面、装饰、建筑的区分度 A/B 对比）：环境变量 VCMI_MAP_TUNE="名=值,名=值"。
/// 名字可以是主着色器、长投影预处理着色器里任一 constant float 常量（buildingFog、groundDetail、buildingFootShadow 等），也可以是上面的
/// bloomStrength、gradeStrength、vividStrength、paperStrength、frameStrength，外加 time：着色器时间定格在这一秒，
/// 几张对比图里的云、雾、水纹停在同一刻；timeScale：着色器时钟放慢（录慢放再按原速拼视频）。不设这个变量时一切照旧
const std::map<std::string, float> & mapTuneOverrides()
{
	static const std::map<std::string, float> overrides = []()
	{
		std::map<std::string, float> result;
		const char * text = std::getenv("VCMI_MAP_TUNE");
		if(!text)
			return result;
		std::stringstream stream(text);
		std::string item;
		while(std::getline(stream, item, ','))
		{
			const auto equals = item.find('=');
			if(equals == std::string::npos)
				continue;
			const std::string name = boost::algorithm::trim_copy(item.substr(0, equals));
			try
			{
				result[name] = std::stof(item.substr(equals + 1));
			}
			catch(const std::exception &)
			{
				logGlobal->warn("VCMI_MAP_TUNE: cannot read value of '%s'", name);
			}
		}
		for(const auto & [name, value] : result)
			logGlobal->info("VCMI_MAP_TUNE: %s = %f", name, value);
		return result;
	}();
	return overrides;
}

float tunedValue(const std::string & name, float fallback)
{
	const auto & overrides = mapTuneOverrides();
	const auto found = overrides.find(name);
	return found == overrides.end() ? fallback : found->second;
}

/// 按实验参数改写着色器源码里 “constant float 名 = 值;” 的值；源码里没有的名字跳过
std::string tunedShaderSource(const char * source)
{
	std::string text(source);
	for(const auto & [name, value] : mapTuneOverrides())
	{
		const std::string key = "constant float " + name + " = ";
		const auto begin = text.find(key);
		if(begin == std::string::npos)
			continue;
		const auto valueBegin = begin + key.size();
		const auto valueEnd = text.find(';', valueBegin);
		text.replace(valueBegin, valueEnd - valueBegin, std::to_string(value));
	}
	return text;
}

/// 悬停描边（原版像素，2026-12-19 甲方案）：闭运算半径、墨线宽与提按幅度；宣纸晕的距离最远量到 5.5（着色器里写死的八圈），
/// 地图缓存给画布四周留的边（highlightMargin = 8）要比它宽
constexpr float highlightCloseRadius = 1.4f;
constexpr float highlightInkWidth = 0.5f;
constexpr float highlightInkWobble = 0.18f;

/// 着色器声明的取样器数：SDL 的主纹理加本类绑定的十五张（含离岸距离图、摇摆层、风场遮罩、起伏层、光照图、
/// 地形分布层、材质图集、地形场、河道纹理）。Metal 每个阶段最多 16 个取样器，已经用满：离岸距离图兼存雾云场，
/// 河道纹理兼存河道坐标场和河带贴图（2026-12-06）
constexpr Uint32 shaderSamplerCount = 16;

/// 河带贴图上下边离河中线多少图块，与 river-concepts 的 tools/strip.py 的 HALF_SPAN 一致：
/// 每图块多少像素 = 河带高 / (2 × riverStripHalfSpan)，一周期多少图块 = 河带宽 / 每图块像素数
constexpr float riverStripHalfSpan = 0.8f;
/// 河带左右各多存几列环绕的内容：线性取样到首尾两列时取到对面的像素，接缝处不出硬边
constexpr int riverStripWrap = 2;
/// 河水流动（2026-12-09）：水纹每秒顺流走多少图块（VCMI_MAP_TUNE 的 riverFlowSpeed 可临时改）。
/// 平缓的河：缩放 32 时每秒约 8 点，比阵风（每秒 1.3 图块）慢得多
constexpr float riverFlowSpeed = 0.25f;

/// 一格材质在地图上铺多大（图块）：图集一格 768 像素、内容 752 像素，铺 4.8 个图块（约 157 像素一块，比缓存的 96 像素细，
/// 草丛、石子与树、英雄的比例才对）
constexpr float materialCellTiles = 4.8f;
/// 屏幕上一个图块小于这么多像素时，地表材质淡出、退回图块原画（没有多级纹理，缩得太小会闪烁）
constexpr float materialFadeStart = 22.0f;
constexpr float materialFadeEnd = 40.0f;
/// 长投影预处理着色器：主纹理加一张环绕取样的 1/4 起伏层
constexpr Uint32 shadowSamplerCount = 2;

/// 起伏层 B = 1 对应的离地高度（图块），与着色器的 reliefHeightRange、地形模组 tools/relief.py 一致
constexpr float reliefHeightRange = 4.0f;
/// 长投影比太阳高度算出来的再长多少、往屏幕上方落的那一截放大多少（2026-12-28）。照实算的话固定时段 0.3 时影子只有物件高度的 0.78 倍、
/// 又几乎贴着立绘正面的方向落：正面轮廓投不到地上，只剩一块斜三角，每座建筑都一个样（用户反馈）。斜着往左上落才有各自的轮廓。
/// 只改影子：时段调早也能拉长影子，但光会发黄（12-09 用户否过）
constexpr float shadowStretch = 1.35f;
constexpr float shadowRise = 2.0f;

/// 云层离地多高（图块）：山高 2~4 个图块，云在山腰
constexpr float cloudAltitude = 1.3f;
/// 云层的视差：地图滚过 1 个图块，云层多移这么多
constexpr float cloudParallax = 0.35f;

constexpr int noiseSize = 256;

/// 可平铺的值噪声：cells×cells 的随机格点，平滑插值；坐标取模，所以纹理首尾相接无缝
float periodicValueNoise(const std::vector<float> & lattice, int cells, float u, float v)
{
	const float x = u * static_cast<float>(cells);
	const float y = v * static_cast<float>(cells);
	const int x0 = static_cast<int>(std::floor(x));
	const int y0 = static_cast<int>(std::floor(y));
	float fx = x - static_cast<float>(x0);
	float fy = y - static_cast<float>(y0);
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);

	auto at = [&](int ix, int iy)
	{
		return lattice[((iy % cells + cells) % cells) * cells + ((ix % cells + cells) % cells)];
	};

	const float top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * fx;
	const float bottom = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * fx;
	return top + (bottom - top) * fy;
}

/// 生成噪声纹理：R、G 是两路独立的低频噪声（涟漪），B、A 是两路较细的噪声（波光）。
/// 每路叠两个八度，再拉伸到 0~1 全范围（否则插值后的值挤在 0.5 附近，波光阈值很难调）。种子固定。
std::vector<uint8_t> generateNoisePixels()
{
	std::mt19937 random(20261117);
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);

	// 每个通道两个八度的格点数
	const std::array<std::array<int, 2>, 4> octaves = {{ {{8, 16}}, {{8, 16}}, {{24, 48}}, {{24, 48}} }};
	std::array<std::array<std::vector<float>, 2>, 4> lattices;

	for(size_t channel = 0; channel < 4; ++channel)
	{
		for(size_t octave = 0; octave < 2; ++octave)
		{
			const int cells = octaves[channel][octave];
			lattices[channel][octave].resize(cells * cells);
			for(float & value : lattices[channel][octave])
				value = unit(random);
		}
	}

	std::array<std::vector<float>, 4> values;
	for(size_t channel = 0; channel < 4; ++channel)
	{
		values[channel].resize(noiseSize * noiseSize);
		for(int y = 0; y < noiseSize; ++y)
		{
			for(int x = 0; x < noiseSize; ++x)
			{
				const float u = static_cast<float>(x) / noiseSize;
				const float v = static_cast<float>(y) / noiseSize;
				const float coarse = periodicValueNoise(lattices[channel][0], octaves[channel][0], u, v);
				const float fine = periodicValueNoise(lattices[channel][1], octaves[channel][1], u, v);
				values[channel][y * noiseSize + x] = coarse + 0.5f * fine;
			}
		}
	}

	std::vector<uint8_t> pixels(noiseSize * noiseSize * 4);
	for(size_t channel = 0; channel < 4; ++channel)
	{
		const auto [low, high] = std::minmax_element(values[channel].begin(), values[channel].end());
		const float range = std::max(*high - *low, 0.0001f);
		for(size_t i = 0; i < values[channel].size(); ++i)
			pixels[i * 4 + channel] = static_cast<uint8_t>(std::clamp((values[channel][i] - *low) / range * 255.0f, 0.0f, 255.0f));
	}
	return pixels;
}

/// 屏幕上一个图块多少像素（屏幕像素，含缩放倍数）
float tilePixelsOnScreen(const MapLayerCompositor::Inputs & inputs, const std::vector<PresentedRegion> & regions, float cacheWidth)
{
	if(inputs.projection.tilePixels > 0.0f)
		return inputs.projection.tilePixels;
	if(regions.empty() || regions.front().source.w <= 0 || inputs.slots.x <= 0)
		return 32.0f;
	return static_cast<float>(regions.front().target.w) / static_cast<float>(regions.front().source.w) * cacheWidth / static_cast<float>(inputs.slots.x);
}

/// worldOrigin 那一格的左上角按平铺落在屏幕上的位置（屏幕像素）。不透视时它就是第一块区域的左上角；
/// 立牌透视时缓存比屏幕大，那一格在屏幕外，由地图缓存算好传来（见 MapProjection）
std::array<float, 2> mapOriginOnScreen(const MapLayerCompositor::Inputs & inputs, const std::vector<PresentedRegion> & regions)
{
	if(inputs.projection.tilePixels > 0.0f)
		return {inputs.projection.originX, inputs.projection.originY};
	if(regions.empty())
		return {0.0f, 0.0f};
	return {static_cast<float>(regions.front().target.x), static_cast<float>(regions.front().target.y)};
}

/// 屏幕中心的地图坐标（云层视差用），按平铺从各区域在屏幕上合起来的中心推算
std::array<float, 2> screenCenterTile(const MapLayerCompositor::Inputs & inputs, const std::vector<PresentedRegion> & regions, float cacheWidth)
{
	std::array<float, 2> center = {static_cast<float>(inputs.worldOrigin.x), static_cast<float>(inputs.worldOrigin.y)};
	if(regions.empty() || regions.front().target.w <= 0 || inputs.slots.x <= 0)
		return center;

	Rect bounds = regions.front().target;
	for(const PresentedRegion & region : regions)
		bounds = bounds.include(region.target);
	const auto origin = mapOriginOnScreen(inputs, regions);
	const float tilePixels = tilePixelsOnScreen(inputs, regions, cacheWidth);
	center[0] += (static_cast<float>(bounds.center().x) - origin[0]) / tilePixels;
	center[1] += (static_cast<float>(bounds.center().y) - origin[1]) / tilePixels;
	return center;
}

/// 物件四层在屏幕上怎么摆（补物件细节用）：左上角（屏幕像素）、一个图块多少像素、横竖几格、环形存放的起点、左上角的地图坐标
struct ObjectLayerPlacement
{
	float x = 0.0f;
	float y = 0.0f;
	float tilePixels = 32.0f;
	float tilesX = 1.0f;
	float tilesY = 1.0f;
	float slotX = 0.0f;
	float slotY = 0.0f;
	float worldX = 0.0f;
	float worldY = 0.0f;
};

ObjectLayerPlacement objectLayerPlacement(const MapLayerCompositor::Inputs & inputs, const std::vector<PresentedRegion> & regions, float cacheWidth)
{
	ObjectLayerPlacement placement;
	const auto origin = mapOriginOnScreen(inputs, regions);
	placement.tilePixels = tilePixelsOnScreen(inputs, regions, cacheWidth);
	const MapProjection & projection = inputs.projection;
	if(projection.cards)
	{
		// 立牌透视：物件四层与地图视图同大、不环形存放
		placement.x = origin[0] + projection.objectOriginX * placement.tilePixels;
		placement.y = origin[1] + projection.objectOriginY * placement.tilePixels;
		placement.tilesX = projection.objectTilesX;
		placement.tilesY = projection.objectTilesY;
		placement.worldX = static_cast<float>(inputs.worldOrigin.x) + projection.objectOriginX;
		placement.worldY = static_cast<float>(inputs.worldOrigin.y) + projection.objectOriginY;
		return placement;
	}
	placement.x = origin[0];
	placement.y = origin[1];
	placement.tilesX = static_cast<float>(inputs.slots.x);
	placement.tilesY = static_cast<float>(inputs.slots.y);
	placement.slotX = static_cast<float>(inputs.slotOrigin.x);
	placement.slotY = static_cast<float>(inputs.slotOrigin.y);
	placement.worldX = static_cast<float>(inputs.worldOrigin.x);
	placement.worldY = static_cast<float>(inputs.worldOrigin.y);
	return placement;
}

SDL_GPUDevice * deviceOf(SDL_Renderer * renderer)
{
	return static_cast<SDL_GPUDevice *>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
}

SDL_GPUTexture * gpuTextureOf(SDL_Texture * texture)
{
	return static_cast<SDL_GPUTexture *>(SDL_GetPointerProperty(SDL_GetTextureProperties(texture), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
}

}

MapLayerCompositor::~MapLayerCompositor()
{
	// 后台还在解的材质图集等它解完再丢，不留悬空的线程
	if(materialsDecoding.valid())
		SDL_DestroySurface(materialsDecoding.get());

	// 渲染器应已先调用 release()；到这里还有资源说明渲染器已不在，只能放弃这些指针
	if(shader || sampler || noise || state || shadowShader)
		logGlobal->warn("Map layer compositor destroyed without release()");
}

bool MapLayerCompositor::isShaderPathAvailable(SDL_Renderer * renderer)
{
	if(!renderer)
		return false;

	const char * name = SDL_GetRendererName(renderer);
	if(!name || std::string(name) != "gpu")
		return false;

	SDL_GPUDevice * device = deviceOf(renderer);
	return device && (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL);
}

bool MapLayerCompositor::ensureShaderResources(SDL_Renderer * renderer)
{
	if(owner != renderer)
	{
		// 换了渲染器：旧资源随旧渲染器一起没了（release() 已在销毁前调用），从头再来
		shader = nullptr;
		sampler = nullptr;
		noise = nullptr;
		state = nullptr;
		clampSampler = nullptr;
		depthField.texture = nullptr;
		depthField.dirty = true;
		terrainField.texture = nullptr;
		terrainField.dirty = true;
		materialAtlas = nullptr;
		materialsDirty = true;
		riverTexture = nullptr;
		riverDirty = true;
		maskLevels = {};
		maskLevelsSourceSize = Point();
		shadowShader = nullptr;
		shadowState = nullptr;
		reliefLevels = {};
		lightMap = nullptr;
		reliefLevelsSourceSize = Point();
		boundTextures = {};
		fogShader = nullptr;
		fogState = nullptr;
		fogField.texture = nullptr;
		fogField.dirty = true;
		fogBoundTextures = {};
		frameTexture = nullptr;
		frameSize = Point();
		fitTexture = nullptr;
		frameLogicalSize = Point();
		bloomLevels = {};
		bloomShader = nullptr;
		fitShader = nullptr;
		postShader = nullptr;
		highlightShader = nullptr;
		highlightDilateShader = nullptr;
		highlightErodeShader = nullptr;
		extractState = nullptr;
		blurState = nullptr;
		fitState = nullptr;
		postState = nullptr;
		highlightState = nullptr;
		highlightDilateState = nullptr;
		highlightErodeState = nullptr;
		highlightWork = {};
		highlightWorkSize = Point();
		highlightWorkSource = nullptr;
		postBoundTextures = {};
		framePrepared = false;
		postUnavailable = false;
		shaderUnavailable = false;
		owner = renderer;
	}

	if(shaderUnavailable)
		return false;

	if(shader && shadowShader && fogShader && sampler && clampSampler && noise)
		return true;

	if(!isShaderPathAvailable(renderer))
	{
		shaderUnavailable = true;
		logGlobal->info("Map water effects need the 'gpu' render driver with MSL shader support - drawing map layers without them");
		return false;
	}

	SDL_GPUDevice * device = deviceOf(renderer);

	SDL_GPUShaderCreateInfo shaderInfo;
	SDL_zero(shaderInfo);
	const std::string mainShaderSource = tunedShaderSource(waterShaderSource);
	shaderInfo.code = reinterpret_cast<const Uint8 *>(mainShaderSource.c_str());
	shaderInfo.code_size = mainShaderSource.size();
	shaderInfo.entrypoint = "main0";
	shaderInfo.format = SDL_GPU_SHADERFORMAT_MSL;
	shaderInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
	shaderInfo.num_samplers = shaderSamplerCount;
	shaderInfo.num_uniform_buffers = 1;
	shader = SDL_CreateGPUShader(device, &shaderInfo);

	const std::string tunedShadowSource = tunedShaderSource(shadowShaderSource);
	shaderInfo.code = reinterpret_cast<const Uint8 *>(tunedShadowSource.c_str());
	shaderInfo.code_size = tunedShadowSource.size();
	shaderInfo.num_samplers = shadowSamplerCount;
	shadowShader = SDL_CreateGPUShader(device, &shaderInfo);

	shaderInfo.code = reinterpret_cast<const Uint8 *>(fogShaderSource);
	shaderInfo.code_size = std::strlen(fogShaderSource);
	shaderInfo.num_samplers = fogSamplerCount;
	fogShader = SDL_CreateGPUShader(device, &shaderInfo);

	SDL_GPUSamplerCreateInfo samplerInfo;
	SDL_zero(samplerInfo);
	samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
	samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
	samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
	// 缓存是环形存放的，噪声纹理可平铺，所以一律环绕取样
	samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
	samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
	samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
	sampler = SDL_CreateGPUSampler(device, &samplerInfo);

	// 离岸距离图按地图坐标取样，地图外夹到边缘的值
	samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	clampSampler = SDL_CreateGPUSampler(device, &samplerInfo);

	noise = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, noiseSize, noiseSize);
	GpuResources::get().noteTextureCreated(noise, TextureStatCategory::COMPOSITOR);
	if(noise)
	{
		const std::vector<uint8_t> pixels = generateNoisePixels();
		SDL_UpdateTexture(noise, nullptr, pixels.data(), noiseSize * 4);
		// 粒子要在 CPU 上算阵雨落在哪，与着色器用同一张噪声
		particles.setNoise(pixels, noiseSize);
	}

	if(!shader || !shadowShader || !fogShader || !sampler || !clampSampler || !noise || !gpuTextureOf(noise))
	{
		logGlobal->error("Failed to set up the map water shader: %s - drawing map layers without it", SDL_GetError());
		release();
		owner = renderer;
		shaderUnavailable = true;
		return false;
	}

	logGlobal->info("Map water shader ready");
	return true;
}

void MapLayerCompositor::destroyMaskLevels()
{
	for(SDL_Texture *& level : maskLevels)
	{
		if(level)
			SDL_DestroyTexture(level);
		level = nullptr;
	}
	maskLevelsSourceSize = Point();
}

bool MapLayerCompositor::ensureMaskLevels(SDL_Renderer * renderer, SDL_Texture * waterMask)
{
	float width = 0;
	float height = 0;
	SDL_GetTextureSize(waterMask, &width, &height);
	const Point sourceSize(static_cast<int>(width), static_cast<int>(height));

	if(maskLevels.back() && sourceSize == maskLevelsSourceSize)
		return true;

	destroyMaskLevels();

	// 缓存尺寸是 槽位数 × 图块像素（32 的倍数），所以每级正好减半，环形排布在各级里保持对齐
	Point size = sourceSize;
	for(SDL_Texture *& level : maskLevels)
	{
		size = Point(std::max(1, size.x / 2), std::max(1, size.y / 2));
		level = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, size.x, size.y);
		GpuResources::get().noteTextureCreated(level, TextureStatCategory::COMPOSITOR);
		if(!level)
		{
			logGlobal->error("Failed to create a %dx%d water mask level: %s", size.x, size.y, SDL_GetError());
			destroyMaskLevels();
			shaderUnavailable = true;
			return false;
		}
		SDL_SetTextureBlendMode(level, SDL_BLENDMODE_NONE);
		SDL_SetTextureScaleMode(level, SDL_SCALEMODE_LINEAR);
	}

	maskLevelsSourceSize = sourceSize;
	return true;
}

void MapLayerCompositor::destroyReliefLevels()
{
	if(shadowState)
		SDL_DestroyGPURenderState(shadowState);
	shadowState = nullptr;

	for(SDL_Texture *& level : reliefLevels)
	{
		if(level)
			SDL_DestroyTexture(level);
		level = nullptr;
	}
	if(lightMap)
		SDL_DestroyTexture(lightMap);
	lightMap = nullptr;
	reliefLevelsSourceSize = Point();
}

bool MapLayerCompositor::ensureReliefLevels(SDL_Renderer * renderer, SDL_Texture * relief)
{
	float width = 0;
	float height = 0;
	SDL_GetTextureSize(relief, &width, &height);
	const Point sourceSize(static_cast<int>(width), static_cast<int>(height));

	if(shadowState && sourceSize == reliefLevelsSourceSize)
		return true;

	destroyReliefLevels();

	auto create = [&](const Point & size)
	{
		SDL_Texture * texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, size.x, size.y);
		GpuResources::get().noteTextureCreated(texture, TextureStatCategory::COMPOSITOR);
		if(texture)
		{
			SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
			SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
		}
		else
			logGlobal->error("Failed to create a %dx%d map lighting texture: %s", size.x, size.y, SDL_GetError());
		return texture;
	};

	// 与水面遮罩一样每级减半，环形排布在各级里保持对齐
	Point size = sourceSize;
	for(SDL_Texture *& level : reliefLevels)
	{
		size = Point(std::max(1, size.x / 2), std::max(1, size.y / 2));
		level = create(size);
	}
	lightMap = create(size);

	SDL_GPUTextureSamplerBinding binding;
	SDL_zero(binding);
	binding.texture = reliefLevels.back() ? gpuTextureOf(reliefLevels.back()) : nullptr;
	binding.sampler = sampler;

	if(!reliefLevels[0] || !reliefLevels[1] || !lightMap || !binding.texture)
	{
		destroyReliefLevels();
		shaderUnavailable = true;
		return false;
	}

	SDL_GPURenderStateCreateInfo stateInfo;
	SDL_zero(stateInfo);
	stateInfo.fragment_shader = shadowShader;
	stateInfo.num_sampler_bindings = 1;
	stateInfo.sampler_bindings = &binding;
	shadowState = SDL_CreateGPURenderState(renderer, &stateInfo);
	if(!shadowState)
	{
		logGlobal->error("Failed to create the map shadow render state: %s", SDL_GetError());
		destroyReliefLevels();
		shaderUnavailable = true;
		return false;
	}

	reliefLevelsSourceSize = sourceSize;
	// 光照图换了，绑着它的合成状态也要重建
	inputsForgotten = true;
	return true;
}

void MapLayerCompositor::advanceDayClock()
{
	const uint64_t ticks = SDL_GetTicks();
	const float elapsed = dayClockTicks == 0 ? 0.0f : std::clamp(static_cast<float>(ticks - dayClockTicks) / 1000.0f, 0.0f, 0.5f);
	dayClockTicks = ticks;

	const std::string clock = settings["video"]["mapSunClock"].String();
	if(clock == "fixed")
	{
		dayPhase = std::fmod(std::clamp(static_cast<float>(settings["video"]["mapSunTime"].Float()), 0.0f, dayCycle), dayCycle);
		return;
	}
	if(clock == "cycle")
	{
		// 开局在上午
		const double seconds = std::max(1.0, settings["video"]["mapSunCycle"].Float());
		dayPhase = static_cast<float>(std::fmod(0.2 + static_cast<double>(ticks) / 1000.0 / seconds * dayCycle, static_cast<double>(dayCycle)));
		return;
	}

	// 跟着回合走：本方进度 0~1 对应刚日出（0.06）到太阳贴着地平线（0.96，最橙的时候）；不在本方回合是半夜
	float target = 1.25f;
	if(dayProgress)
		target = 0.06f + 0.9f * std::clamp(dayProgressMax, 0.0f, 1.0f);

	if(dayPhase < 0.0f)
	{
		// 刚进地图（开局、读档）：直接是此刻的天色，不从别的时段转过来
		dayPhase = target;
		return;
	}

	// 只往前走：差得多时走得快（入夜、天亮约一两秒），英雄每走一步太阳挪一点，平滑地追上
	const float ahead = std::fmod(target - dayPhase + dayCycle, dayCycle);
	if(ahead > dayCycle - 0.02f)
		return; // 目标在身后一点点（取整误差），不必绕一整天
	const float step = std::min(ahead, std::max(ahead * 2.0f, 0.06f) * elapsed);
	dayPhase = std::fmod(dayPhase + step, dayCycle);
}

MapLayerCompositor::Sun MapLayerCompositor::sunAt(float phase)
{
	constexpr float pi = 3.14159265f;

	// 白天的太阳只看 0~1 这一段：夜里太阳停在日落的位置，反正影子、打光都已淡出
	const float time = std::clamp(phase, 0.0f, 1.0f);
	const float day = std::sin(pi * time); // 清晨、傍晚为 0，正午为 1
	const float warm = std::pow(1.0f - day, 1.5f);
	const float fade = std::clamp(time / 0.04f, 0.0f, 1.0f) * std::clamp((1.0f - time) / 0.04f, 0.0f, 1.0f);
	const bool evening = time > 0.5f;

	// 太阳的高度（正为地平线上，负为地平线下）：天黑的程度、暮色都看它
	const float elevationSign = phase <= 1.0f ? day : -std::sin(pi * (phase - 1.0f) / (dayCycle - 1.0f));

	// 太阳从东走到西（地图上方是北）。方位角从正东量起、朝南为正：上午大半时间停在东边（影子朝左，落在物件旁边看得见，
	// 与原版阴影同向），正午前后很快转过南边（这时影子短、朝上，大多藏在物件背后），下午停在西边。
	// 日出、日落略偏北，影子稍朝下——物件高度按立绘打过折，不会因此自己挡住自己
	const float swing = 2.0f * time - 1.0f;
	const float azimuth = pi * (0.5f + 0.55f * (swing < 0.0f ? -1.0f : 1.0f) * std::pow(std::abs(swing), 0.45f));
	const float elevation = (14.0f + 44.0f * std::pow(day, 1.3f)) * pi / 180.0f;
	const float sunEast = std::cos(elevation) * std::cos(azimuth);
	const float sunNorth = -std::cos(elevation) * std::sin(azimuth);
	const float sunUp = std::sin(elevation);

	// 换到屏幕坐标：大地图约是 66° 俯视，屏幕“上”是北偏上、“朝镜头”是南偏上（与着色器的 groundNormal 一致）
	const float tiltSin = 0.917f;
	const float tiltCos = 0.399f;
	std::array<float, 3> direction = {sunEast, sunNorth * tiltSin + sunUp * tiltCos, -sunNorth * tiltCos + sunUp * tiltSin};
	const float length = std::hypot(direction[0], direction[1], direction[2]);
	for(float & component : direction)
		component /= length;

	// 影子朝太阳的反方向落，长度是高度除以太阳高度角的正切；太阳太低时影子会拖到屏幕外，封顶 2.4 倍
	const float shadowLength = std::min(std::cos(elevation) / std::sin(elevation) * tunedValue("shadowStretch", shadowStretch), 2.4f) * 0.85f;

	auto mixColor = [](std::array<float, 3> a, const std::array<float, 3> & b, float k)
	{
		for(size_t i = 0; i < 3; ++i)
			a[i] += (b[i] - a[i]) * k;
		return a;
	};
	auto smooth = [](float edge0, float edge1, float value)
	{
		const float k = std::clamp((value - edge0) / (edge1 - edge0), 0.0f, 1.0f);
		return k * k * (3.0f - 2.0f * k);
	};

	// 天黑的程度：太阳落到地平线下一点就开始暗，再往下是夜里
	const float night = smooth(0.08f, -0.45f, elevationSign);
	// 暮色：太阳在地平线附近那一小段（日落后、日出前），天光偏紫蓝
	const float twilight = std::exp(-std::pow((elevationSign + 0.12f) / 0.13f, 2.0f));

	Sun result;
	result.direction = direction;
	result.shadow = {-std::cos(azimuth) * shadowLength, -std::sin(azimuth) * shadowLength * tunedValue("shadowRise", shadowRise)};
	// 清晨的光淡金，黄昏的光橙红（2026-11-18：清晨偏暖、黄昏偏橙）
	result.color = mixColor({1.0f, 0.98f, 0.95f}, evening ? std::array<float, 3>{1.0f, 0.74f, 0.48f} : std::array<float, 3>{1.0f, 0.85f, 0.66f}, warm);
	result.shade = mixColor({0.80f, 0.86f, 1.0f}, {0.70f, 0.74f, 0.98f}, warm);
	std::array<float, 3> grade = mixColor({1.0f, 1.0f, 1.0f}, evening ? std::array<float, 3>{1.10f, 0.91f, 0.74f} : std::array<float, 3>{1.05f, 0.98f, 0.90f}, warm * (evening ? 0.75f : 0.55f));
	grade = mixColor(grade, {0.80f, 0.74f, 0.94f}, twilight * 0.55f);
	// 夜里：偏蓝、压暗，但地图上的东西还要看得清（等别家行动时也要看对手的英雄走到哪）
	result.grade = mixColor(grade, {0.40f, 0.48f, 0.70f}, night);
	result.relight = 0.85f * fade;
	result.rim = 0.25f + 0.45f * warm;
	result.strength = 0.8f * fade;
	result.reach = reliefHeightRange;
	result.night = night;
	result.lamps = std::clamp(0.08f + 0.92f * night + 0.3f * warm * fade, 0.0f, 1.0f);
	result.desaturate = 0.5f * night;
	result.heat = std::pow(day, 1.2f) * (1.0f - night);
	result.cloudShadow = fade * (0.45f + 0.55f * day);
	return result;
}

void MapLayerCompositor::renderLightMap(SDL_Renderer * renderer, const Inputs & inputs)
{
	if(!inputs.relief || !ensureReliefLevels(renderer, inputs.relief))
		return;

	SDL_Texture * source = inputs.relief;
	SDL_SetTextureBlendMode(source, SDL_BLENDMODE_NONE);
	SDL_SetTextureScaleMode(source, SDL_SCALEMODE_LINEAR);
	for(SDL_Texture * level : reliefLevels)
	{
		SDL_SetRenderTarget(renderer, level);
		SDL_RenderTexture(renderer, source, nullptr, nullptr);
		source = level;
	}

	float width = 0;
	float height = 0;
	SDL_GetTextureSize(lightMap, &width, &height);

	ShadowUniforms uniforms = {};
	uniforms.cache[0] = width;
	uniforms.cache[1] = height;
	// 起伏层在立牌透视时是屏幕空间的（与地图视图同大、不环形存放）
	const bool cards = inputs.projection.cards;
	uniforms.cache[2] = cards ? inputs.projection.objectTilesX : static_cast<float>(inputs.slots.x);
	uniforms.cache[3] = cards ? inputs.projection.objectTilesY : static_cast<float>(inputs.slots.y);
	uniforms.window[0] = cards ? 0.0f : static_cast<float>(inputs.slotOrigin.x);
	uniforms.window[1] = cards ? 0.0f : static_cast<float>(inputs.slotOrigin.y);
	uniforms.window[2] = reliefHeightRange;
	uniforms.sun[0] = sun.shadow[0];
	uniforms.sun[1] = sun.shadow[1];
	uniforms.sun[2] = sun.reach;

	SDL_SetRenderTarget(renderer, lightMap);
	SDL_SetGPURenderStateFragmentUniforms(shadowState, 0, &uniforms, sizeof(uniforms));
	SDL_SetGPURenderState(renderer, shadowState);
	SDL_RenderTexture(renderer, reliefLevels.back(), nullptr, nullptr);
	SDL_SetGPURenderState(renderer, nullptr);
}

void MapLayerCompositor::prepare(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions)
{
	framePrepared = false;
	if(!inputs.waterMask || !ensureShaderResources(renderer) || !ensureMaskLevels(renderer, inputs.waterMask))
		return;

	advanceDayClock();
	sun = sunAt(dayPhase);

	// 每级把上一级缩小一半：线性过滤在 2×2 像素正中取样，正好是 2×2 的平均
	SDL_Texture * previousTarget = SDL_GetRenderTarget(renderer);
	SDL_Texture * source = inputs.waterMask;
	SDL_SetTextureBlendMode(source, SDL_BLENDMODE_NONE);
	SDL_SetTextureScaleMode(source, SDL_SCALEMODE_LINEAR);

	for(SDL_Texture * level : maskLevels)
	{
		SDL_SetRenderTarget(renderer, level);
		SDL_RenderTexture(renderer, source, nullptr, nullptr);
		source = level;
	}

	renderLightMap(renderer, inputs);

	// 离屏图的像素数与窗口上逻辑画面实际占的像素相同，坐标仍用窗口的逻辑坐标（离屏图设同样的逻辑分辨率）。
	// 不能按逻辑尺寸建：逻辑尺寸含界面放大倍数（如 xbrz3 时 3081 × 1803），比窗口实际的像素多好几倍，
	// 合成着色器跟着多算好几倍，帧率从 119 掉到 64（2026-11-18 实测，M1 Pro）。要在切走渲染目标之前问
	SDL_SetRenderTarget(renderer, previousTarget);
	int logicalWidth = 0;
	int logicalHeight = 0;
	SDL_RendererLogicalPresentation presentation = SDL_LOGICAL_PRESENTATION_DISABLED;
	SDL_GetRenderLogicalPresentation(renderer, &logicalWidth, &logicalHeight, &presentation);
	SDL_FRect presented = {0.0f, 0.0f, 0.0f, 0.0f};
	SDL_GetRenderLogicalPresentationRect(renderer, &presented);
	if(logicalWidth <= 0 || logicalHeight <= 0)
	{
		SDL_GetCurrentRenderOutputSize(renderer, &logicalWidth, &logicalHeight);
		presented.w = static_cast<float>(logicalWidth);
		presented.h = static_cast<float>(logicalHeight);
	}
	// Retina 窗口（2026-11-20）：离屏图按窗口的点数建，不按物理像素——按像素建要多算 4 倍，
	// 同一场景实测 57 → 35 FPS（当时整机 GPU 已被 WindowServer 占满）。后处理那一遍仍画到全分辨率窗口、
	// 线性放大离屏图，地图清晰度与开高像素密度之前相同，界面与文字则按物理像素画
	float density = SDL_GetWindowPixelDensity(SDL_GetRenderWindow(renderer));
	if(density < 1.0f)
		density = 1.0f;
	// 丢掉的那一半分辨率，物件的由后处理按全分辨率补回来（见 withObjectDetail，2026-12-16）。
	// VCMI_MAP_TUNE 的 fullFrame=1 按物理像素建离屏图，只作对照：最清楚，但放到最大时 102 → 42 FPS
	if(tunedValue("fullFrame", 0.0f) > 0.5f)
		density = 1.0f;
	frameDensity = density;
	const Point pixels(std::max(1, static_cast<int>(std::lround(presented.w / density))), std::max(1, static_cast<int>(std::lround(presented.h / density))));

	if(!regions.empty() && ensurePostResources(renderer, inputs, pixels, Point(logicalWidth, logicalHeight)))
		renderFrame(renderer, inputs, regions);

	SDL_SetRenderTarget(renderer, previousTarget);
}

bool MapLayerCompositor::shaderReady(SDL_Renderer * renderer, const Inputs & inputs)
{
	return ensureShaderResources(renderer) && maskLevels.back() && maskLevelsSourceSize.x > 0 && lightMap
		&& ensureFieldTexture(renderer, depthField, {128, 0, 0, 255}, "sea depth")
		&& ensureFieldTexture(renderer, terrainField, {10, 0, 0, 0}, "terrain")
		&& ensureMaterialAtlas(renderer)
		&& ensureRiverTexture(renderer)
		&& inputs.splat
		&& ensureRenderState(renderer, inputs);
}

void MapLayerCompositor::destroyPostTargets()
{
	if(frameTexture)
		SDL_DestroyTexture(frameTexture);
	frameTexture = nullptr;
	if(fitTexture)
		SDL_DestroyTexture(fitTexture);
	fitTexture = nullptr;
	for(SDL_Texture *& level : bloomLevels)
	{
		if(level)
			SDL_DestroyTexture(level);
		level = nullptr;
	}
	frameSize = Point();
	frameLogicalSize = Point();
	framePrepared = false;
}

bool MapLayerCompositor::ensurePostResources(SDL_Renderer * renderer, const Inputs & inputs, const Point & size, const Point & logicalSize)
{
	if(postUnavailable || shaderUnavailable || size.x <= 0 || size.y <= 0 || logicalSize.x <= 0 || logicalSize.y <= 0)
		return false;

	if(!bloomShader || !fitShader || !postShader || !highlightShader || !highlightDilateShader || !highlightErodeShader || !extractState || !blurState || !highlightState || !highlightDilateState || !highlightErodeState)
	{
		SDL_GPUDevice * device = deviceOf(renderer);

		SDL_GPUShaderCreateInfo shaderInfo;
		SDL_zero(shaderInfo);
		shaderInfo.entrypoint = "main0";
		shaderInfo.format = SDL_GPU_SHADERFORMAT_MSL;
		shaderInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
		shaderInfo.num_uniform_buffers = 1;

		shaderInfo.code = reinterpret_cast<const Uint8 *>(bloomShaderSource);
		shaderInfo.code_size = std::strlen(bloomShaderSource);
		shaderInfo.num_samplers = 1;
		bloomShader = SDL_CreateGPUShader(device, &shaderInfo);

		shaderInfo.code = reinterpret_cast<const Uint8 *>(fitShaderSource);
		shaderInfo.code_size = std::strlen(fitShaderSource);
		shaderInfo.num_samplers = fitSamplerCount;
		fitShader = SDL_CreateGPUShader(device, &shaderInfo);

		shaderInfo.code = reinterpret_cast<const Uint8 *>(postShaderSource);
		shaderInfo.code_size = std::strlen(postShaderSource);
		shaderInfo.num_samplers = postSamplerCount;
		postShader = SDL_CreateGPUShader(device, &shaderInfo);

		shaderInfo.code = reinterpret_cast<const Uint8 *>(highlightShaderSource);
		shaderInfo.code_size = std::strlen(highlightShaderSource);
		shaderInfo.num_samplers = 1;
		highlightShader = SDL_CreateGPUShader(device, &shaderInfo);

		shaderInfo.code = reinterpret_cast<const Uint8 *>(highlightDilateShaderSource);
		shaderInfo.code_size = std::strlen(highlightDilateShaderSource);
		highlightDilateShader = SDL_CreateGPUShader(device, &shaderInfo);

		shaderInfo.code = reinterpret_cast<const Uint8 *>(highlightErodeShaderSource);
		shaderInfo.code_size = std::strlen(highlightErodeShaderSource);
		highlightErodeShader = SDL_CreateGPUShader(device, &shaderInfo);

		// 取自发光、模糊、描边只用 SDL 自己绑的主纹理，渲染状态建一次就够
		SDL_GPURenderStateCreateInfo stateInfo;
		SDL_zero(stateInfo);
		if(bloomShader)
		{
			stateInfo.fragment_shader = bloomShader;
			extractState = SDL_CreateGPURenderState(renderer, &stateInfo);
			blurState = SDL_CreateGPURenderState(renderer, &stateInfo);
		}
		if(highlightShader)
		{
			stateInfo.fragment_shader = highlightShader;
			highlightState = SDL_CreateGPURenderState(renderer, &stateInfo);
		}
		if(highlightDilateShader)
		{
			stateInfo.fragment_shader = highlightDilateShader;
			highlightDilateState = SDL_CreateGPURenderState(renderer, &stateInfo);
		}
		if(highlightErodeShader)
		{
			stateInfo.fragment_shader = highlightErodeShader;
			highlightErodeState = SDL_CreateGPURenderState(renderer, &stateInfo);
		}

		// 颜色照常按预乘 alpha 叠；alpha（自发光）只乘上 1 − 源 alpha：被粒子、云遮住多少就暗多少，不会因此发光
		emissionKeepingBlend = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
			SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);

		if(!bloomShader || !fitShader || !postShader || !highlightShader || !highlightDilateShader || !highlightErodeShader || !extractState || !blurState || !highlightState || !highlightDilateState || !highlightErodeState)
		{
			logGlobal->error("Failed to set up the map post-processing shaders: %s - drawing the map without bloom and paper", SDL_GetError());
			postUnavailable = true;
			return false;
		}
	}

	if(!frameTexture || frameSize != size || frameLogicalSize != logicalSize)
	{
		destroyPostTargets();
		const Point nearSize((size.x + 3) / 4, (size.y + 3) / 4);
		const Point farSize((nearSize.x + 3) / 4, (nearSize.y + 3) / 4);
		frameTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, size.x, size.y);
		GpuResources::get().noteTextureCreated(frameTexture, TextureStatCategory::COMPOSITOR);
		fitTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, size.x, size.y);
		GpuResources::get().noteTextureCreated(fitTexture, TextureStatCategory::COMPOSITOR);
		bloomLevels[0] = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, nearSize.x, nearSize.y);
		GpuResources::get().noteTextureCreated(bloomLevels[0], TextureStatCategory::COMPOSITOR);
		bloomLevels[1] = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, farSize.x, farSize.y);
		GpuResources::get().noteTextureCreated(bloomLevels[1], TextureStatCategory::COMPOSITOR);
		if(!frameTexture || !fitTexture || !bloomLevels[0] || !bloomLevels[1])
		{
			logGlobal->error("Failed to create the %dx%d map frame for post-processing: %s - drawing the map without it", size.x, size.y, SDL_GetError());
			destroyPostTargets();
			postUnavailable = true;
			return false;
		}
		for(SDL_Texture * texture : {frameTexture, fitTexture, bloomLevels[0], bloomLevels[1]})
		{
			SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
			SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
		}
		frameSize = size;
		frameLogicalSize = logicalSize;
		logGlobal->info("Map post-processing frame ready (%dx%d pixels for %dx%d logical)", size.x, size.y, logicalSize.x, logicalSize.y);
	}

	const std::array<SDL_Texture *, postSamplerCount - 1> wanted = {bloomLevels[0], bloomLevels[1], noise, fitTexture, inputs.objects, inputs.sway, inputs.windMask};
	const bool forgotten = postInputsForgotten.exchange(false);
	if(postState && fitState && postBoundTextures == wanted && !forgotten)
		return true;

	for(SDL_GPURenderState ** state : {&fitState, &postState})
	{
		if(*state)
			SDL_DestroyGPURenderState(*state);
		*state = nullptr;
	}
	postBoundTextures = {};

	// 顺序与后处理着色器的 texture(1)~texture(7) 对应：两级辉光图、补细节的系数不环绕，噪声可平铺，物件层、摇摆层、风场遮罩是环形存放的缓存
	std::array<SDL_GPUTextureSamplerBinding, postSamplerCount - 1> bindings = {};
	for(size_t i = 0; i < wanted.size(); ++i)
	{
		bindings[i].texture = gpuTextureOf(wanted[i]);
		bindings[i].sampler = i < bloomLevels.size() || wanted[i] == fitTexture ? clampSampler : sampler;
		if(!bindings[i].texture || !bindings[i].sampler)
			return false;
	}

	SDL_GPURenderStateCreateInfo stateInfo;
	SDL_zero(stateInfo);
	stateInfo.fragment_shader = postShader;
	stateInfo.num_sampler_bindings = static_cast<Sint32>(bindings.size());
	stateInfo.sampler_bindings = bindings.data();
	postState = SDL_CreateGPURenderState(renderer, &stateInfo);

	// 算系数的只要最后三张：物件层、摇摆层、风场遮罩
	stateInfo.fragment_shader = fitShader;
	stateInfo.num_sampler_bindings = fitSamplerCount - 1;
	stateInfo.sampler_bindings = bindings.data() + bindings.size() - (fitSamplerCount - 1);
	fitState = SDL_CreateGPURenderState(renderer, &stateInfo);
	if(!postState || !fitState)
	{
		logGlobal->error("Failed to create the map post-processing render state: %s - drawing the map without it", SDL_GetError());
		postUnavailable = true;
		return false;
	}
	postBoundTextures = wanted;
	return true;
}

void MapLayerCompositor::renderFrame(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions)
{
	if(!shaderReady(renderer, inputs))
		return;

	Rect bounds = regions.front().target;
	for(const PresentedRegion & region : regions)
		bounds = bounds.include(region.target);
	bounds = bounds.intersect(Rect(Point(0, 0), frameLogicalSize));
	if(bounds.w <= 0 || bounds.h <= 0)
		return;
	frameBounds = bounds;
	frameView = inputs.viewArea.w > 0 && inputs.viewArea.h > 0 ? inputs.viewArea.intersect(bounds) : bounds;
	if(frameView.w <= 0 || frameView.h <= 0)
		frameView = bounds;

	// 1. 整幅地图画进离屏图：地面与物件（alpha 是自发光）、粒子、悬停描边、云雾与覆盖层
	SDL_SetRenderTarget(renderer, frameTexture);
	// 每个渲染目标有自己的逻辑分辨率：与窗口相同，地图照旧按窗口的逻辑坐标画（含粒子的裁剪、视口）
	SDL_SetRenderLogicalPresentation(renderer, frameLogicalSize.x, frameLogicalSize.y, SDL_LOGICAL_PRESENTATION_STRETCH);
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);

	composeWithShader(renderer, inputs, regions, emissionKeepingBlend);
	drawHighlight(renderer, inputs, regions);
	drawOverlay(renderer, inputs, regions, emissionKeepingBlend);

	// 2. 取自发光缩成 1/4，再模糊缩成 1/16。虽然整张都会被覆盖，仍要先清：清过的目标 SDL 可以换一块新纹理来画；
	//    不清就只能接着上一帧那块画，得等上一帧画到窗口时读完它才能开画，每帧都和显示同步卡一下，帧率减半（2026-11-18 实测 120 → 64）
	float nearWidth = 0;
	float nearHeight = 0;
	SDL_GetTextureSize(bloomLevels[0], &nearWidth, &nearHeight);

	SDL_SetTextureBlendMode(frameTexture, SDL_BLENDMODE_NONE);
	const BloomUniforms extract = {{1.0f / static_cast<float>(frameSize.x), 1.0f / static_cast<float>(frameSize.y), 0.0f, 0.0f}};
	SDL_SetRenderTarget(renderer, bloomLevels[0]);
	SDL_RenderClear(renderer);
	SDL_SetGPURenderStateFragmentUniforms(extractState, 0, &extract, sizeof(extract));
	SDL_SetGPURenderState(renderer, extractState);
	SDL_RenderTexture(renderer, frameTexture, nullptr, nullptr);
	SDL_SetGPURenderState(renderer, nullptr);

	const BloomUniforms blur = {{1.0f / nearWidth, 1.0f / nearHeight, 1.0f, 0.0f}};
	SDL_SetRenderTarget(renderer, bloomLevels[1]);
	SDL_RenderClear(renderer);
	SDL_SetGPURenderStateFragmentUniforms(blurState, 0, &blur, sizeof(blur));
	SDL_SetGPURenderState(renderer, blurState);
	SDL_RenderTexture(renderer, bloomLevels[0], nullptr, nullptr);
	SDL_SetGPURenderState(renderer, nullptr);

	// 3. 补物件细节的系数：窗口的像素比离屏图多时才有得补（普通屏幕两者一样多）
	detailStrength = frameDensity > 1.05f ? tunedValue("objectDetail", 1.0f) : 0.0f;
	if(detailStrength > 0.0f)
	{
		float cacheWidth = 0;
		float cacheHeight = 0;
		SDL_GetTextureSize(inputs.ground, &cacheWidth, &cacheHeight);
		const float scaleX = static_cast<float>(frameSize.x) / static_cast<float>(frameLogicalSize.x);
		const float scaleY = static_cast<float>(frameSize.y) / static_cast<float>(frameLogicalSize.y);
		const ObjectLayerPlacement objects = objectLayerPlacement(inputs, regions, cacheWidth);
		const FitUniforms fit = {
			{static_cast<float>(frameSize.x), static_cast<float>(frameSize.y), 0.0f, 0.0f},
			{objects.x * scaleX, objects.y * scaleY, objects.tilePixels * scaleX, 0.0f},
			{objects.tilesX, objects.tilesY, objects.slotX, objects.slotY},
			{detailStrength, tunedValue("detailFalloff", 0.3f), tunedValue("detailGain", 1.25f), tunedValue("detailShrink", 0.00015f)},
			{tunedValue("detailSureFrom", 0.6f), tunedValue("detailSureTo", 0.95f), 0.0f, 0.0f}
		};
		SDL_SetRenderTarget(renderer, fitTexture);
		SDL_RenderClear(renderer);
		SDL_SetGPURenderStateFragmentUniforms(fitState, 0, &fit, sizeof(fit));
		SDL_SetGPURenderState(renderer, fitState);
		SDL_RenderTexture(renderer, frameTexture, nullptr, nullptr);
		SDL_SetGPURenderState(renderer, nullptr);
	}

	framePrepared = true;
}

void MapLayerCompositor::drawPost(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions)
{
	float cacheWidth = 0;
	float cacheHeight = 0;
	SDL_GetTextureSize(inputs.ground, &cacheWidth, &cacheHeight);
	float nearWidth = 0;
	float nearHeight = 0;
	SDL_GetTextureSize(bloomLevels[0], &nearWidth, &nearHeight);
	float farWidth = 0;
	float farHeight = 0;
	SDL_GetTextureSize(bloomLevels[1], &farWidth, &farHeight);

	PostUniforms uniforms = {};
	uniforms.frame[0] = static_cast<float>(frameSize.x);
	uniforms.frame[1] = static_cast<float>(frameSize.y);
	uniforms.frame[2] = nearWidth;
	uniforms.frame[3] = nearHeight;
	// 区域、视图矩形都在窗口的逻辑坐标里，着色器按离屏图的像素算
	const float scaleX = static_cast<float>(frameSize.x) / static_cast<float>(frameLogicalSize.x);
	const float scaleY = static_cast<float>(frameSize.y) / static_cast<float>(frameLogicalSize.y);
	uniforms.bounds[0] = static_cast<float>(frameView.x) * scaleX;
	uniforms.bounds[1] = static_cast<float>(frameView.y) * scaleY;
	uniforms.bounds[2] = static_cast<float>(frameView.w) * scaleX;
	uniforms.bounds[3] = static_cast<float>(frameView.h) * scaleY;
	// 地图坐标到离屏图：物件四层的左上角在哪、一格多少像素（不透视时就是可见窗口左上角图块起的那一片，与 MapParticles 的换算相同）
	const ObjectLayerPlacement objects = objectLayerPlacement(inputs, regions, cacheWidth);
	uniforms.map[0] = objects.x * scaleX;
	uniforms.map[1] = objects.y * scaleY;
	uniforms.map[2] = objects.tilePixels * scaleX;
	uniforms.map[3] = farWidth;
	uniforms.world[0] = objects.worldX;
	uniforms.world[1] = objects.worldY;
	uniforms.world[2] = farHeight;
	uniforms.world[3] = sun.night;
	uniforms.tune[0] = tunedValue("bloomStrength", bloomStrength);
	uniforms.tune[1] = tunedValue("gradeStrength", gradeStrength);
	uniforms.tune[2] = tunedValue("paperStrength", paperStrength);
	uniforms.tune[3] = tunedValue("frameStrength", frameStrength);
	uniforms.cache[0] = objects.tilesX;
	uniforms.cache[1] = objects.tilesY;
	uniforms.cache[2] = objects.slotX;
	uniforms.cache[3] = objects.slotY;
	uniforms.detail[0] = detailStrength;

	SDL_SetTextureBlendMode(frameTexture, SDL_BLENDMODE_NONE);
	SDL_SetGPURenderStateFragmentUniforms(postState, 0, &uniforms, sizeof(uniforms));
	SDL_SetGPURenderState(renderer, postState);
	const SDL_FRect to = CSDL_Ext::toSDLFloat(frameBounds);
	const SDL_FRect from = {to.x * scaleX, to.y * scaleY, to.w * scaleX, to.h * scaleY};
	if(!SDL_RenderTexture(renderer, frameTexture, &from, &to))
		logGlobal->error("Failed to draw the post-processed map: %s", SDL_GetError());
	SDL_SetGPURenderState(renderer, nullptr);
}

bool MapLayerCompositor::ensureHighlightWork(SDL_Renderer * renderer, const Point & size)
{
	if(highlightWork[0] && highlightWork[1] && highlightWorkSize == size)
		return true;
	destroyHighlightWork();
	for(SDL_Texture *& work : highlightWork)
	{
		work = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, size.x, size.y);
		GpuResources::get().noteTextureCreated(work, TextureStatCategory::COMPOSITOR);
		if(!work)
		{
			logGlobal->error("Failed to create the %dx%d map highlight work texture: %s", size.x, size.y, SDL_GetError());
			destroyHighlightWork();
			return false;
		}
		SDL_SetTextureScaleMode(work, SDL_SCALEMODE_LINEAR);
		SDL_SetTextureBlendMode(work, SDL_BLENDMODE_NONE);
	}
	highlightWorkSize = size;
	return true;
}

void MapLayerCompositor::destroyHighlightWork()
{
	for(SDL_Texture *& work : highlightWork)
	{
		if(work)
			SDL_DestroyTexture(work);
		work = nullptr;
	}
	highlightWorkSize = Point();
	highlightWorkSource = nullptr;
}

void MapLayerCompositor::drawHighlight(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions)
{
	const MapHighlight & highlight = effects.highlight;
	if(!highlight.canvas || highlight.strength <= 0.001f || highlight.width <= 0.0f || highlight.height <= 0.0f || regions.empty())
		return;
	SDL_Texture * texture = highlight.canvas->getRenderTargetTexture();
	if(!texture)
		return;

	float cacheWidth = 0;
	float cacheHeight = 0;
	SDL_GetTextureSize(inputs.ground, &cacheWidth, &cacheHeight);
	const float tilePixels = tilePixelsOnScreen(inputs, regions, cacheWidth);
	const auto origin = mapOriginOnScreen(inputs, regions);

	// 立牌透视时 highlight 的位置、大小已由地图缓存换算成按平铺摆放的等效值（见 MapViewCache::updateHighlight）
	SDL_FRect to;
	to.x = origin[0] + (highlight.x - static_cast<float>(inputs.worldOrigin.x)) * tilePixels;
	to.y = origin[1] + (highlight.y - static_cast<float>(inputs.worldOrigin.y)) * tilePixels;
	to.w = highlight.width * tilePixels;
	to.h = highlight.height * tilePixels;

	float textureWidth = 0;
	float textureHeight = 0;
	SDL_GetTextureSize(texture, &textureWidth, &textureHeight);
	// 画布按原版像素画（一个图块 32 像素），纹理可能按界面缩放倍数放大过
	const float texelsPerPixel = textureWidth / (highlight.width * 32.0f);
	const Point workSize(static_cast<int>(textureWidth), static_cast<int>(textureHeight));
	if(!ensureHighlightWork(renderer, workSize))
		return;

	// 中立：米白宣纸晕、浓墨线；自己：石青晕、深石青线；敌人：淡朱晕、赭朱线（颜色取自概念图 tools/render.py；
	// 2026-12-19 用户要“墨线再浓一点”：三种线色都加深约三成、不透明度到 1、软边收紧、线宽 0.42 → 0.5）
	std::array<float, 3> halo = {0.95f, 0.92f, 0.84f};
	std::array<float, 3> ink = {0.09f, 0.08f, 0.07f};
	if(highlight.tone == MapHighlight::Tone::OWN)
	{
		halo = {0.62f, 0.86f, 0.79f};
		ink = {0.05f, 0.19f, 0.17f};
	}
	else if(highlight.tone == MapHighlight::Tone::ENEMY)
	{
		halo = {0.97f, 0.76f, 0.67f};
		ink = {0.33f, 0.06f, 0.04f};
	}

	HighlightUniforms uniforms = {};
	uniforms.texel[0] = 1.0f / textureWidth;
	uniforms.texel[1] = 1.0f / textureHeight;
	uniforms.texel[2] = tunedValue("highlightClose", highlightCloseRadius) * texelsPerPixel;
	uniforms.texel[3] = texelsPerPixel;
	uniforms.halo[0] = halo[0];
	uniforms.halo[1] = halo[1];
	uniforms.halo[2] = halo[2];
	uniforms.halo[3] = tunedValue("highlightHalo", 0.62f);
	uniforms.ink[0] = ink[0];
	uniforms.ink[1] = ink[1];
	uniforms.ink[2] = ink[2];
	uniforms.ink[3] = tunedValue("highlightInk", 1.0f);
	uniforms.shape[0] = tunedValue("highlightInkWidth", highlightInkWidth);
	uniforms.shape[1] = tunedValue("highlightInkWobble", highlightInkWobble);
	uniforms.shape[2] = std::clamp(highlight.strength, 0.0f, 1.0f);
	uniforms.shape[3] = tunedValue("highlightHaloReach", 2.6f);
	uniforms.sharp[0] = tunedValue("highlightInkSharp", 3.0f);

	// 1、2. 画布变了才重算闭运算（换物件、物件动画每 0.1 秒、英雄每帧）：中途切到工作纹理画两遍，再切回离屏图
	if(highlightWorkSource != texture || highlightWorkRevision != highlight.revision)
	{
		SDL_Texture * previousTarget = SDL_GetRenderTarget(renderer);
		Uint8 drawColor[4] = {};
		SDL_GetRenderDrawColor(renderer, &drawColor[0], &drawColor[1], &drawColor[2], &drawColor[3]);
		SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);

		SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
		SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
		SDL_SetRenderTarget(renderer, highlightWork[0]);
		SDL_RenderClear(renderer);
		SDL_SetGPURenderStateFragmentUniforms(highlightDilateState, 0, &uniforms, sizeof(uniforms));
		SDL_SetGPURenderState(renderer, highlightDilateState);
		SDL_RenderTexture(renderer, texture, nullptr, nullptr);

		SDL_SetTextureBlendMode(highlightWork[0], SDL_BLENDMODE_NONE);
		SDL_SetRenderTarget(renderer, highlightWork[1]);
		SDL_RenderClear(renderer);
		SDL_SetGPURenderStateFragmentUniforms(highlightErodeState, 0, &uniforms, sizeof(uniforms));
		SDL_SetGPURenderState(renderer, highlightErodeState);
		SDL_RenderTexture(renderer, highlightWork[0], nullptr, nullptr);
		SDL_SetGPURenderState(renderer, nullptr);

		SDL_SetRenderTarget(renderer, previousTarget);
		SDL_SetRenderDrawColor(renderer, drawColor[0], drawColor[1], drawColor[2], drawColor[3]);
		highlightWorkSource = texture;
		highlightWorkRevision = highlight.revision;
	}

	// 3. 墨线 + 宣纸晕画到地图上
	SDL_SetTextureBlendMode(highlightWork[1], emissionKeepingBlend);
	SDL_SetGPURenderStateFragmentUniforms(highlightState, 0, &uniforms, sizeof(uniforms));
	SDL_SetGPURenderState(renderer, highlightState);
	if(!SDL_RenderTexture(renderer, highlightWork[1], nullptr, &to))
		logGlobal->error("Failed to draw the map highlight: %s", SDL_GetError());
	SDL_SetGPURenderState(renderer, nullptr);
}

void MapLayerCompositor::setDepthField(const std::vector<uint8_t> & distances, const Point & size)
{
	// 离岸距离在 R 通道；G、B 是雾云场（setAtmosphereField），换了尺寸就一并清掉
	if(depthField.size != size || depthField.rgba.size() != distances.size() * 4)
		depthField.rgba.assign(distances.size() * 4, 0);
	for(size_t i = 0; i < distances.size(); ++i)
		depthField.rgba[i * 4] = distances[i];
	depthField.size = size;
	depthField.dirty = true;
}

void MapLayerCompositor::setTerrainField(const std::vector<uint8_t> & rgba, const Point & size)
{
	terrainField.rgba = rgba;
	terrainField.size = size;
	terrainField.dirty = true;
	particles.setTerrainField(rgba, size);
}

void MapLayerCompositor::setRiverField(const std::vector<uint8_t> & rgba, const std::vector<uint8_t> & second, const Point & size, int texelsPerTile, float acrossTiles)
{
	riverField.rgba = rgba;
	riverSecond = second;
	riverField.size = size;
	riverTexelsPerTile = texelsPerTile;
	riverAcrossTiles = acrossTiles;
	riverDirty = true;
}

void MapLayerCompositor::setRiverStrip(const std::vector<uint8_t> & png, const std::vector<uint8_t> & flowPng)
{
	riverStripPng = png;
	riverFlowPng = flowPng;
	riverDirty = true;
}

bool MapLayerCompositor::ensureRiverTexture(SDL_Renderer * renderer)
{
	if(riverTexture && !riverDirty)
		return true;
	riverDirty = false;

	const bool hasField = riverTexelsPerTile > 0 && riverField.size.x > 0 && riverField.size.y > 0
		&& riverField.rgba.size() == static_cast<size_t>(riverField.size.x) * riverField.size.y * 4;

	// 河带很小（几百 × 几十像素），当场解码
	SDL_Surface * strip = nullptr;
	if(hasField && !riverStripPng.empty())
	{
		SDL_Surface * raw = IMG_Load_IO(SDL_IOFromConstMem(riverStripPng.data(), riverStripPng.size()), true);
		if(raw)
		{
			strip = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
			SDL_DestroySurface(raw);
		}
		if(!strip)
			logGlobal->error("Failed to decode the adventure map river strip: %s - rivers keep their tile art", SDL_GetError());
	}
	// 水纹层（河水流动）：必须与河带同尺寸，否则河照旧静止
	SDL_Surface * flow = nullptr;
	if(strip && !riverFlowPng.empty())
	{
		SDL_Surface * raw = IMG_Load_IO(SDL_IOFromConstMem(riverFlowPng.data(), riverFlowPng.size()), true);
		if(raw)
		{
			flow = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
			SDL_DestroySurface(raw);
		}
		if(!flow)
			logGlobal->error("Failed to decode the adventure map river flow layer: %s - rivers stay still", SDL_GetError());
		else if(flow->w != strip->w || flow->h != strip->h)
		{
			logGlobal->error("River flow layer is %dx%d but the river strip is %dx%d - rivers stay still", flow->w, flow->h, strip->w, strip->h);
			SDL_DestroySurface(flow);
			flow = nullptr;
		}
	}

	// 纹理布局：坐标场在左上角；第二层（最近的另一条河，有两河挨着时才有）在它右边隔两列；河带在坐标场下面隔两行
	// （线性取样取不到坐标场），左右各多 riverStripWrap 列环绕的内容；水纹层在河带下面再隔两行，左边、环绕列同河带
	Point size(1, 1);
	riverStripSize = Point();
	riverFlowTop = 0;
	riverSecondLeft = 0;
	const bool hasSecond = hasField && riverSecond.size() == riverField.rgba.size();
	if(strip)
	{
		riverStripOrigin = Point(riverStripWrap, riverField.size.y + 2);
		riverStripSize = Point(strip->w, strip->h);
		if(hasSecond)
			riverSecondLeft = riverField.size.x + 2;
		const int fieldsWidth = hasSecond ? riverSecondLeft + riverField.size.x : riverField.size.x;
		size = Point(std::max(fieldsWidth, strip->w + 2 * riverStripWrap), riverStripOrigin.y + strip->h);
		if(flow)
		{
			riverFlowTop = riverStripOrigin.y + strip->h + 2;
			size.y = riverFlowTop + flow->h;
		}
	}

	if(riverTexture)
		SDL_DestroyTexture(riverTexture);
	riverTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, size.x, size.y);
	GpuResources::get().noteTextureCreated(riverTexture, TextureStatCategory::COMPOSITOR);
	// 新纹理可能分到旧纹理的地址，绑着旧纹理的渲染状态必须重建
	inputsForgotten = true;
	if(!riverTexture)
	{
		logGlobal->error("Failed to create the %dx%d river texture: %s", size.x, size.y, SDL_GetError());
		if(strip)
			SDL_DestroySurface(strip);
		if(flow)
			SDL_DestroySurface(flow);
		shaderUnavailable = true;
		return false;
	}
	SDL_SetTextureScaleMode(riverTexture, SDL_SCALEMODE_LINEAR);
	riverTextureSize = size;

	std::vector<uint8_t> pixels(static_cast<size_t>(size.x) * size.y * 4, 0);
	if(strip)
	{
		for(int y = 0; y < riverField.size.y; ++y)
		{
			std::copy_n(riverField.rgba.data() + static_cast<size_t>(y) * riverField.size.x * 4, riverField.size.x * 4,
				pixels.data() + static_cast<size_t>(y) * size.x * 4);
			if(riverSecondLeft > 0)
				std::copy_n(riverSecond.data() + static_cast<size_t>(y) * riverField.size.x * 4, riverField.size.x * 4,
					pixels.data() + (static_cast<size_t>(y) * size.x + riverSecondLeft) * 4);
		}
		// 河带、水纹层都按行拷，左右各多拷 riverStripWrap 列环绕的内容
		auto copyWrapped = [&](SDL_Surface * surface, int top)
		{
			for(int y = 0; y < surface->h; ++y)
			{
				const uint8_t * source = static_cast<const uint8_t *>(surface->pixels) + static_cast<size_t>(y) * surface->pitch;
				uint8_t * row = pixels.data() + (static_cast<size_t>(top + y) * size.x) * 4;
				for(int x = -riverStripWrap; x < surface->w + riverStripWrap; ++x)
				{
					const int from = (x % surface->w + surface->w) % surface->w;
					std::copy_n(source + from * 4, 4, row + (riverStripWrap + x) * 4);
				}
			}
		};
		copyWrapped(strip, riverStripOrigin.y);
		SDL_DestroySurface(strip);
		if(flow)
		{
			copyWrapped(flow, riverFlowTop);
			SDL_DestroySurface(flow);
		}
	}
	SDL_UpdateTexture(riverTexture, nullptr, pixels.data(), size.x * 4);
	return true;
}

void MapLayerCompositor::setDayProgress(int day, std::optional<float> progress)
{
	// 新的一天从早上重新算；同一天里只往前走（英雄途中补了行动力，天也不会倒回早上）
	if(day != dayNumber)
		dayProgressMax = 0.0f;
	dayNumber = day;
	dayProgress = progress;
	if(progress)
		dayProgressMax = std::max(dayProgressMax, *progress);
}

void MapLayerCompositor::setObjectEffects(const MapObjectEffects & newEffects)
{
	effects = newEffects;
}

void MapLayerCompositor::setTerrainMaterials(const std::vector<uint8_t> & png)
{
	materialsPng = std::make_shared<const std::vector<uint8_t>>(png);
	materialsDirty = true;
	startMaterialsDecoding();
}

namespace
{
/// PNG 解成 RGBA32 表面；只用纯 CPU 的 SDL 调用，可以在后台线程上跑
SDL_Surface * decodeMaterialsPng(const std::vector<uint8_t> & png)
{
	if(png.empty())
		return nullptr;

	SDL_Surface * decoded = nullptr;
	SDL_Surface * raw = IMG_Load_IO(SDL_IOFromConstMem(png.data(), png.size()), true);
	if(raw)
	{
		decoded = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
		SDL_DestroySurface(raw);
	}
	if(!decoded)
		logGlobal->error("Failed to decode the adventure map terrain materials: %s", SDL_GetError());
	return decoded;
}
}

void MapLayerCompositor::startMaterialsDecoding()
{
	if(materialsDecoding.valid())
		SDL_DestroySurface(materialsDecoding.get());

	if(!materialsPng || materialsPng->empty())
		return;

	// 后台线程共用这份字节（只读）：主线程之后换掉、放掉 materialsPng 也不影响它
	materialsDecoding = std::async(std::launch::async, [png = materialsPng]()
	{
		return decodeMaterialsPng(*png);
	});
}

SDL_Surface * MapLayerCompositor::takeDecodedMaterials()
{
	if(materialsDecoding.valid())
		return materialsDecoding.get();
	if(!materialsPng)
	{
		// 字节已经放掉了（纹理建好过，现在换了渲染器要重建）：再从文件读一次
		const ResourcePath atlasPath("DATA/MAPMATERIALS", EResType::IMAGE);
		if(!CResourceHandler::get()->existsResource(atlasPath))
			return nullptr;
		auto [data, size] = CResourceHandler::get()->load(atlasPath)->readAll();
		const std::vector<uint8_t> png(data.get(), data.get() + size);
		return decodeMaterialsPng(png);
	}
	return decodeMaterialsPng(*materialsPng);
}

bool MapLayerCompositor::ensureMaterialAtlas(SDL_Renderer * renderer)
{
	if(materialAtlas && !materialsDirty)
		return true;

	if(materialAtlas)
		SDL_DestroyTexture(materialAtlas);
	materialAtlas = nullptr;
	materialsLoaded = false;
	materialsDirty = false;
	inputsForgotten = true; // 新纹理可能分到旧纹理的地址

	SDL_Surface * decoded = takeDecodedMaterials();
	materialAtlasScale = 1.0f;

	// 图集必须是 4 列 × 8~20 行的正方形格子（第 9、10 行和第 13~20 行是特殊地面的材质，第 11、12 行是海面，都可以没有）
	const int atlasRows = decoded && decoded->w >= materialsPerSet ? decoded->h / (decoded->w / materialsPerSet) : 0;
	if(decoded && (decoded->w % materialsPerSet != 0 || decoded->w / materialsPerSet * atlasRows != decoded->h
		|| atlasRows < baseMaterialSets || atlasRows > materialSets))
	{
		logGlobal->error("Adventure map terrain materials are %dx%d, expected 4 columns by 8 to 20 rows of square cells - not used", decoded->w, decoded->h);
		SDL_DestroySurface(decoded);
		decoded = nullptr;
	}

	// 小内存档（2026-12-27）：图集长宽各减半，显卡上 180 MB → 45 MB。着色器按传进去的图集尺寸、格子大小取样，不用改
	if(decoded && ENGINE->renderHandler().lowMemoryTier() && decoded->w / materialsPerSet % 2 == 0)
	{
		if(SDL_Surface * half = SDL_ScaleSurface(decoded, decoded->w / 2, decoded->h / 2, SDL_SCALEMODE_LINEAR))
		{
			SDL_DestroySurface(decoded);
			decoded = half;
			materialAtlasScale = 0.5f;
		}
	}

	if(decoded)
	{
		materialAtlas = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, decoded->w, decoded->h);
		GpuResources::get().noteTextureCreated(materialAtlas, TextureStatCategory::COMPOSITOR);
		if(materialAtlas)
		{
			SDL_UpdateTexture(materialAtlas, nullptr, decoded->pixels, decoded->pitch);
			materialAtlasSize = Point(decoded->w, decoded->h);
			materialCell = decoded->w / materialsPerSet;

			// 每格的平均颜色与高度（隔几个像素取一个就够）
			for(int set = 0; set < atlasRows; ++set)
			{
				for(int sub = 0; sub < materialsPerSet; ++sub)
				{
					std::array<double, 4> sum = {};
					int count = 0;
					for(int y = set * materialCell; y < (set + 1) * materialCell; y += 4)
					{
						const auto * row = static_cast<const uint8_t *>(decoded->pixels) + static_cast<size_t>(y) * decoded->pitch;
						for(int x = sub * materialCell; x < (sub + 1) * materialCell; x += 4)
						{
							for(size_t c = 0; c < 4; ++c)
								sum[c] += row[x * 4 + c];
							++count;
						}
					}
					for(size_t c = 0; c < 4; ++c)
						materialMeans[set * materialsPerSet + sub][c] = static_cast<float>(sum[c] / std::max(count, 1) / 255.0);
				}
			}
			materialsLoaded = true;
			logGlobal->info("Adventure map terrain materials ready (%dx%d)", decoded->w, decoded->h);
			// 纹理建好了，PNG 字节不再留着
			materialsPng.reset();
		}
		SDL_DestroySurface(decoded);
	}

	if(!materialAtlas)
	{
		// 占位：着色器照样绑一张纹理，地表材质强度为 0
		materialAtlas = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, 1, 1);
		GpuResources::get().noteTextureCreated(materialAtlas, TextureStatCategory::COMPOSITOR);
		const uint8_t pixel[4] = {0, 0, 0, 0};
		if(materialAtlas)
			SDL_UpdateTexture(materialAtlas, nullptr, pixel, 4);
	}
	if(materialAtlas)
		SDL_SetTextureScaleMode(materialAtlas, SDL_SCALEMODE_LINEAR);
	return materialAtlas != nullptr;
}

void MapLayerCompositor::setAtmosphereField(const std::vector<uint8_t> & rgba, const Point & size)
{
	if(depthField.size != size || depthField.rgba.size() != rgba.size())
	{
		depthField.rgba.assign(rgba.size(), 0);
		depthField.size = size;
	}
	for(size_t i = 0; i + 3 < rgba.size(); i += 4)
	{
		depthField.rgba[i + 1] = rgba[i + 1];
		depthField.rgba[i + 2] = rgba[i + 2];
		depthField.rgba[i + 3] = rgba[i + 3];
	}
	depthField.dirty = true;
}

void MapLayerCompositor::setUnderground(bool value)
{
	underground = value;
}

void MapLayerCompositor::setFogField(const std::vector<uint8_t> & rgba, const Point & size)
{
	fogField.rgba = rgba;
	fogField.size = size;
	fogField.dirty = true;
}

void MapLayerCompositor::setVegetationField(const std::vector<uint8_t> & rgba, const Point & size)
{
	particles.setVegetationField(rgba, size);
}

float MapLayerCompositor::shaderTime()
{
	static const float frozenTime = tunedValue("time", -1.0f);
	// timeScale：着色器时钟放慢（0.1 即十倍慢放），逐帧截图慢的时候也能录出连贯的风场、水纹动画
	static const float timeScale = tunedValue("timeScale", 1.0f);
	if(frozenTime >= 0.0f)
		return frozenTime;
	return static_cast<float>(SDL_GetTicks() % 10000000) / 1000.0f * timeScale;
}

void MapLayerCompositor::startBirdFlock(float x, float y, float directionX, float directionY)
{
	particles.startBirdFlock(x, y, directionX, directionY, shaderTime());
}

bool MapLayerCompositor::ensureFieldTexture(SDL_Renderer * renderer, TileField & field, const std::array<uint8_t, 4> & fallback, const char * name)
{
	if(field.texture && !field.dirty)
		return true;

	const bool hasField = field.size.x > 0 && field.size.y > 0 && field.rgba.size() == static_cast<size_t>(field.size.x * field.size.y) * 4;
	const Point size = hasField ? field.size : Point(1, 1);

	float width = 0;
	float height = 0;
	if(field.texture)
		SDL_GetTextureSize(field.texture, &width, &height);

	if(!field.texture || static_cast<int>(width) != size.x || static_cast<int>(height) != size.y)
	{
		if(field.texture)
			SDL_DestroyTexture(field.texture);
		field.texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, size.x, size.y);
		GpuResources::get().noteTextureCreated(field.texture, TextureStatCategory::COMPOSITOR);
		if(!field.texture)
		{
			logGlobal->error("Failed to create the %dx%d %s texture: %s", size.x, size.y, name, SDL_GetError());
			shaderUnavailable = true;
			return false;
		}
		// 新纹理可能分到旧纹理的地址，绑着旧纹理的渲染状态必须重建
		inputsForgotten = true;
		fogInputsForgotten = true;
		postInputsForgotten = true;
	}

	if(hasField)
		SDL_UpdateTexture(field.texture, nullptr, field.rgba.data(), size.x * 4);
	else
		SDL_UpdateTexture(field.texture, nullptr, fallback.data(), 4);

	field.dirty = false;
	return true;
}

void MapLayerCompositor::forgetInputs()
{
	inputsForgotten = true;
	fogInputsForgotten = true;
	postInputsForgotten = true;
	particles.forgetInputs();
}

bool MapLayerCompositor::ensureRenderState(SDL_Renderer * renderer, const Inputs & inputs)
{
	const std::array<SDL_Texture *, 14> wanted = {inputs.ground, inputs.objects, inputs.sway, inputs.waterMask, inputs.windMask, maskLevels[2], maskLevels[3], depthField.texture, inputs.relief, lightMap, inputs.splat, materialAtlas, terrainField.texture, riverTexture};

	// 缓存画布重建后，新纹理可能恰好分到旧纹理的地址，单比指针不可靠，所以还要看 forgetInputs() 的标记
	const bool forgotten = inputsForgotten.exchange(false);

	if(state && boundTextures == wanted && !forgotten)
		return true;

	if(state)
	{
		SDL_DestroyGPURenderState(state);
		state = nullptr;
	}
	boundTextures = {};

	// 顺序与着色器的 texture(1)~texture(11) 一一对应；离岸距离图按地图坐标取样、不环绕，用夹边采样器。
	// 覆盖层不在这里：粒子要夹在物件和迷雾之间，覆盖层在粒子之后另画（见 composeWithShader）
	const std::array<SDL_Texture *, 15> textures = {inputs.ground, inputs.objects, inputs.waterMask, noise, maskLevels[2], maskLevels[3], depthField.texture, inputs.sway, inputs.windMask, inputs.relief, lightMap, inputs.splat, materialAtlas, terrainField.texture, riverTexture};
	// 绑定数与纹理数一致（2026-11-17 曾只改了纹理表、绑定数还是 11：后三张没绑上，循环还写出了数组）
	std::array<SDL_GPUTextureSamplerBinding, std::tuple_size_v<decltype(textures)>> bindings = {};
	static_assert(std::tuple_size_v<decltype(textures)> + 1 == shaderSamplerCount, "纹理数要与着色器声明的取样器数（含 SDL 的主纹理）一致");

	for(size_t i = 0; i < textures.size(); ++i)
	{
		bindings[i].texture = textures[i] ? gpuTextureOf(textures[i]) : nullptr;
		// 离岸距离图、地形场按地图坐标取样、不环绕；材质图集在格子里自己环绕（四周有环绕的边），河道纹理里的河带也自带环绕列，都用夹边
		const bool clamped = textures[i] == depthField.texture || textures[i] == terrainField.texture || textures[i] == materialAtlas || textures[i] == riverTexture;
		bindings[i].sampler = clamped ? clampSampler : sampler;
		if(!bindings[i].texture)
		{
			logGlobal->error("Map compositor input %d has no GPU texture - drawing map layers without the water shader", static_cast<int>(i));
			shaderUnavailable = true;
			return false;
		}
	}

	SDL_GPURenderStateCreateInfo stateInfo;
	SDL_zero(stateInfo);
	stateInfo.fragment_shader = shader;
	stateInfo.num_sampler_bindings = static_cast<Sint32>(bindings.size());
	stateInfo.sampler_bindings = bindings.data();
	state = SDL_CreateGPURenderState(renderer, &stateInfo);

	if(!state)
	{
		// 失败一次就不再每帧重试，免得刷屏
		logGlobal->error("Failed to create the map water render state: %s - drawing map layers without it", SDL_GetError());
		shaderUnavailable = true;
		return false;
	}

	boundTextures = wanted;
	logGlobal->debug("Map water render state rebuilt");
	return true;
}

void MapLayerCompositor::compose(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions, int scaleMode)
{
	// prepare() 已把整幅地图画进离屏图：经后处理画到窗口上
	if(framePrepared && frameTexture && postState && !regions.empty())
	{
		drawPost(renderer, inputs, regions);
		framePrepared = false;
		return;
	}
	framePrepared = false;

	if(shaderReady(renderer, inputs))
		composeWithShader(renderer, inputs, regions, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
	else
		composeLayerByLayer(renderer, inputs, regions, scaleMode);

	// 覆盖层最后叠上，盖住粒子；云雾着色器只要着色器资源在就能画，合成着色器暂时没就绪（遮罩小图还没建好之类）时也画云
	drawOverlay(renderer, inputs, regions, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
}

bool MapLayerCompositor::ensureFogState(SDL_Renderer * renderer)
{
	const std::array<SDL_Texture *, 2> wanted = {fogField.texture, noise};
	const bool forgotten = fogInputsForgotten.exchange(false);
	if(fogState && fogBoundTextures == wanted && !forgotten)
		return true;

	if(fogState)
	{
		SDL_DestroyGPURenderState(fogState);
		fogState = nullptr;
	}
	fogBoundTextures = {};

	// 顺序与着色器的 texture(1)、texture(2) 对应：云雾场按地图坐标取样、不环绕；噪声可平铺、环绕
	std::array<SDL_GPUTextureSamplerBinding, fogSamplerCount - 1> bindings = {};
	bindings[0].texture = fogField.texture ? gpuTextureOf(fogField.texture) : nullptr;
	bindings[0].sampler = clampSampler;
	bindings[1].texture = noise ? gpuTextureOf(noise) : nullptr;
	bindings[1].sampler = sampler;
	if(!bindings[0].texture || !bindings[1].texture || !bindings[0].sampler || !bindings[1].sampler)
		return false;

	SDL_GPURenderStateCreateInfo stateInfo;
	SDL_zero(stateInfo);
	stateInfo.fragment_shader = fogShader;
	stateInfo.num_sampler_bindings = static_cast<Sint32>(bindings.size());
	stateInfo.sampler_bindings = bindings.data();
	fogState = SDL_CreateGPURenderState(renderer, &stateInfo);
	if(!fogState)
	{
		// 画不出云，迷雾下的地图会露出来：让屏幕处理器退回原版单层缓存（isShaderBroken）
		logGlobal->error("Failed to create the map fog render state: %s - falling back to the classic map cache", SDL_GetError());
		shaderUnavailable = true;
		return false;
	}

	fogBoundTextures = wanted;
	return true;
}

void MapLayerCompositor::drawOverlay(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions, SDL_BlendMode blendMode)
{
	const bool fogReady = !shaderUnavailable && fogShader && noise && clampSampler && sampler
		&& ensureFieldTexture(renderer, fogField, {0, 0, 0, 255}, "fog")
		&& ensureFogState(renderer);

	SDL_SetTextureBlendMode(inputs.overlay, blendMode);
	SDL_SetTextureScaleMode(inputs.overlay, SDL_SCALEMODE_LINEAR);

	if(fogReady)
	{
		float width = 0;
		float height = 0;
		SDL_GetTextureSize(inputs.overlay, &width, &height);

		FogUniforms uniforms = {};
		uniforms.cache[0] = width;
		uniforms.cache[1] = height;
		uniforms.cache[2] = static_cast<float>(inputs.slots.x);
		uniforms.cache[3] = static_cast<float>(inputs.slots.y);
		uniforms.world[0] = static_cast<float>(inputs.worldOrigin.x);
		uniforms.world[1] = static_cast<float>(inputs.worldOrigin.y);
		uniforms.world[2] = static_cast<float>(inputs.slotOrigin.x);
		uniforms.world[3] = static_cast<float>(inputs.slotOrigin.y);
		uniforms.misc[0] = shaderTime();
		uniforms.misc[1] = tilePixelsOnScreen(inputs, regions, width);
		uniforms.misc[2] = static_cast<float>(std::max(1, fogField.size.x));
		uniforms.misc[3] = static_cast<float>(std::max(1, fogField.size.y));
		for(size_t i = 0; i < 3; ++i)
		{
			uniforms.sun[i] = sun.direction[i];
			uniforms.grade[i] = sun.grade[i];
		}
		uniforms.sun[3] = sun.night;
		uniforms.grade[3] = sun.desaturate;
		uniforms.style[0] = underground ? 1.0f : 0.0f;
		const MapParallax & parallax = inputs.projection.parallax;
		uniforms.parallax[0] = parallax.active() ? parallax.tilt : 0.0f;
		uniforms.parallax[1] = parallax.halfHeight;
		uniforms.parallax[2] = parallax.squash();
		uniforms.parallaxCenter[0] = parallax.centerX;
		uniforms.parallaxCenter[1] = parallax.centerY;

		SDL_SetGPURenderStateFragmentUniforms(fogState, 0, &uniforms, sizeof(uniforms));
		SDL_SetGPURenderState(renderer, fogState);
	}

	for(const PresentedRegion & region : regions)
	{
		const SDL_FRect from = CSDL_Ext::toSDLFloat(region.source);
		const SDL_FRect to = CSDL_Ext::toSDLFloat(region.target);

		if(!SDL_RenderTexture(renderer, inputs.overlay, &from, &to))
			logGlobal->error("Failed to compose the map overlay: %s", SDL_GetError());
	}

	if(fogReady)
		SDL_SetGPURenderState(renderer, nullptr);
}

void MapLayerCompositor::composeWithShader(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions, SDL_BlendMode overlayBlend)
{
	std::vector<MapLight> & lights = effects.lights;
	float width = 0;
	float height = 0;
	SDL_GetTextureSize(inputs.ground, &width, &height);

	MapUniforms uniforms = {};
	uniforms.cache[0] = width;
	uniforms.cache[1] = height;
	uniforms.cache[2] = static_cast<float>(inputs.slots.x);
	uniforms.cache[3] = static_cast<float>(inputs.slots.y);
	uniforms.world[0] = static_cast<float>(inputs.worldOrigin.x);
	uniforms.world[1] = static_cast<float>(inputs.worldOrigin.y);
	uniforms.world[2] = static_cast<float>(inputs.slotOrigin.x);
	uniforms.world[3] = static_cast<float>(inputs.slotOrigin.y);
	const float now = shaderTime();
	uniforms.misc[0] = now;
	uniforms.misc[1] = 1.0f;
	uniforms.misc[2] = static_cast<float>(std::max(1, depthField.size.x));
	uniforms.misc[3] = static_cast<float>(std::max(1, depthField.size.y));

	// 太阳（prepare() 里算好）
	for(size_t i = 0; i < 3; ++i)
	{
		uniforms.sun[i] = sun.direction[i];
		uniforms.sunColor[i] = sun.color[i];
		uniforms.shade[i] = sun.shade[i];
		uniforms.grade[i] = sun.grade[i];
	}
	// 图块缩到 16 像素以下时地图缓存不再画起伏层（见 MapViewCache::drawPendingLayers），按法线打光、长投影都没有了：
	// 在 22 到 16 像素之间先淡出，不在那一步突然消失
	const float reliefFade = std::clamp((static_cast<float>(inputs.tileSize) - 16.0f) / 6.0f, 0.0f, 1.0f);
	uniforms.sun[3] = sun.relight * reliefFade;
	uniforms.sunColor[3] = sun.rim;
	uniforms.shade[3] = sun.strength * reliefFade;
	uniforms.shadowDir[0] = sun.shadow[0];
	uniforms.shadowDir[1] = sun.shadow[1];

	// 立牌透视（见 MapProjection、主着色器开头）
	const MapProjection & projection = inputs.projection;
	uniforms.parallax[0] = projection.parallax.active() ? projection.parallax.tilt : 0.0f;
	uniforms.parallax[1] = projection.parallax.halfHeight;
	uniforms.parallax[2] = projection.parallax.squash();
	uniforms.parallax[3] = projection.cards ? 1.0f : 0.0f;
	uniforms.parallaxCenter[0] = projection.parallax.centerX;
	uniforms.parallaxCenter[1] = projection.parallax.centerY;
	uniforms.objectMap[0] = projection.objectOriginX;
	uniforms.objectMap[1] = projection.objectOriginY;
	uniforms.objectMap[2] = projection.objectTilesX;
	uniforms.objectMap[3] = projection.objectTilesY;

	// 屏幕中心的地图坐标（云层视差用）
	const auto center = screenCenterTile(inputs, regions, width);
	uniforms.camera[0] = center[0];
	uniforms.camera[1] = center[1];
	uniforms.camera[2] = cloudParallax;
	uniforms.camera[3] = cloudAltitude;
	uniforms.atmos[0] = 0.36f; // 雾（贴地的雾气，地下也有）
	uniforms.atmos[1] = underground ? 0.0f : 0.85f; // 云（云层、山腰云海与云影都是天上的，地下没有）
	// 画进离屏图、之后经后处理统一调色时（renderFrame 传 emissionKeepingBlend），建筑先做反调色；直接画到窗口上时不调色，也就不反
	uniforms.atmos[2] = overlayBlend == emissionKeepingBlend ? tunedValue("gradeStrength", gradeStrength) : 0.0f;
	uniforms.atmos[3] = tunedValue("vividStrength", vividStrength);

	// 地表材质：按屏幕上一个图块多大淡入（缩得太小时退回图块原画）
	float materialStrength = 0.0f;
	if(materialsLoaded && !regions.empty() && regions.front().source.w > 0 && inputs.slots.x > 0)
	{
		const float tilePixels = static_cast<float>(regions.front().target.w) / static_cast<float>(regions.front().source.w) * width / static_cast<float>(inputs.slots.x);
		const float fade = std::clamp((tilePixels - materialFadeStart) / (materialFadeEnd - materialFadeStart), 0.0f, 1.0f);
		materialStrength = fade * fade * (3.0f - 2.0f * fade);
	}
	uniforms.terrain[0] = materialStrength;
	uniforms.terrain[1] = materialCellTiles;
	uniforms.terrain[2] = static_cast<float>(std::max(1, terrainField.size.x));
	uniforms.terrain[3] = static_cast<float>(std::max(1, terrainField.size.y));

	// 留白勾水纹的河：坐标场、河带都有时才画（见 ensureRiverTexture）
	const bool riverReady = riverStripSize.x > 0 && riverStripSize.y > 0;
	const float riverStripPixelsPerTile = riverReady ? static_cast<float>(riverStripSize.y) / (2.0f * riverStripHalfSpan) : 1.0f;
	uniforms.river[0] = riverReady ? static_cast<float>(riverTexelsPerTile) : 0.0f;
	uniforms.river[1] = riverReady ? static_cast<float>(riverStripSize.x) / riverStripPixelsPerTile : 1.0f;
	uniforms.river[2] = riverStripHalfSpan;
	uniforms.river[3] = riverAcrossTiles;
	uniforms.riverTex[0] = static_cast<float>(std::max(1, riverTextureSize.x));
	uniforms.riverTex[1] = static_cast<float>(std::max(1, riverTextureSize.y));
	uniforms.riverTex[2] = static_cast<float>(riverReady ? riverField.size.x : 1);
	uniforms.riverTex[3] = static_cast<float>(riverReady ? riverField.size.y : 1);
	uniforms.riverStrip[0] = static_cast<float>(riverStripOrigin.x);
	uniforms.riverStrip[1] = static_cast<float>(riverStripOrigin.y);
	uniforms.riverStrip[2] = static_cast<float>(std::max(1, riverStripSize.x));
	uniforms.riverStrip[3] = static_cast<float>(std::max(1, riverStripSize.y));
	// 河水流动：顺流走过的距离按一周期取模（着色器时间十几分钟后就上千秒，在 CPU 上按双精度算再交给着色器）
	const bool riverFlowReady = riverReady && riverFlowTop > 0;
	const double riverPeriod = std::max(1e-3, static_cast<double>(uniforms.river[1]));
	const float riverSpeed = tunedValue("riverFlowSpeed", riverFlowSpeed);
	uniforms.riverFlow[0] = riverFlowReady ? static_cast<float>(std::fmod(static_cast<double>(now) * riverSpeed, riverPeriod)) : 0.0f;
	uniforms.riverFlow[1] = static_cast<float>(riverFlowTop);
	// 流动细节（细碎水纹、白沫、两岸慢）按流速自己算位移；速度调成 0 时仍要读水纹层的水面掩码，所以至少给一个很小的正数
	uniforms.riverFlow[2] = riverFlowReady ? std::max(riverSpeed, 1e-4f) : 0.0f;
	uniforms.riverFlow[3] = riverReady ? static_cast<float>(riverSecondLeft) : 0.0f;
	uniforms.atlas[0] = static_cast<float>(std::max(1, materialAtlasSize.x));
	uniforms.atlas[1] = static_cast<float>(std::max(1, materialAtlasSize.y));
	uniforms.atlas[2] = static_cast<float>(std::max(1, materialCell));
	uniforms.atlas[3] = 8.0f * materialAtlasScale; // 每格四周环绕边的宽度（像素），原尺寸与 tools/materials.py 一致；着色器按它算图集倍数
	for(size_t i = 0; i < materialMeans.size(); ++i)
		for(size_t c = 0; c < 4; ++c)
			uniforms.cellMean[i][c] = materialMeans[i][c];

	// 昼夜与天气（prepare() 里算好的太阳）
	uniforms.night[0] = sun.night;
	uniforms.night[1] = sun.lamps;
	uniforms.night[2] = sun.desaturate;
	uniforms.night[3] = sun.heat;
	uniforms.weather[0] = underground ? 0.0f : sun.cloudShadow;
	uniforms.weather[1] = underground ? 0.0f : 1.0f; // 阵雨

	// 局部光：离屏幕中心近的优先，闪动在这里算好（每盏灯一个相位）
	const float centerX = uniforms.camera[0];
	const float centerY = uniforms.camera[1];
	const size_t lightCount = std::min(lights.size(), maxLights);
	std::partial_sort(lights.begin(), lights.begin() + lightCount, lights.end(), [&](const MapLight & a, const MapLight & b)
	{
		return std::hypot(a.x - centerX, a.y - centerY) < std::hypot(b.x - centerX, b.y - centerY);
	});
	for(size_t i = 0; i < lightCount; ++i)
	{
		const MapLight & light = lights[i];
		float flicker = 1.0f;
		switch(light.flicker)
		{
			case MapLight::Flicker::FIRE: // 火苗乱跳：几路快慢不同的正弦叠起来，听不出节拍
				flicker = 0.82f + 0.09f * std::sin(now * 9.1f + light.seed * 3.0f) + 0.06f * std::sin(now * 14.7f + light.seed * 5.3f) + 0.04f * std::sin(now * 2.3f + light.seed);
				break;
			case MapLight::Flicker::MAGIC: // 法光缓慢明灭
				flicker = 0.78f + 0.22f * std::sin(now * 1.4f + light.seed);
				break;
			case MapLight::Flicker::LAVA: // 熔岩慢慢呼吸
				flicker = 0.85f + 0.15f * std::sin(now * 0.5f + light.seed);
				break;
			case MapLight::Flicker::STEADY:
				flicker = 0.97f + 0.03f * std::sin(now * 3.1f + light.seed);
				break;
		}
		uniforms.lightPos[i][0] = light.x;
		uniforms.lightPos[i][1] = light.y;
		uniforms.lightPos[i][2] = light.radius;
		uniforms.lightPos[i][3] = light.height;
		uniforms.lightColor[i][0] = light.r * flicker;
		uniforms.lightColor[i][1] = light.g * flicker;
		uniforms.lightColor[i][2] = light.b * flicker;
		uniforms.lightColor[i][3] = light.halo * flicker;
	}
	uniforms.lightInfo[0] = static_cast<float>(lightCount);

	// 分格：可见窗口均分成 lightGridSize × lightGridSize 格，每盏灯在它可能照到的格里记一位。
	// 物件表面在它脚下的地面往上最多 reliefHeightRange 个图块处，所以往上多留这么多；辉光比照亮的范围小
	const float cellWidth = static_cast<float>(std::max(1, inputs.slots.x)) / static_cast<float>(lightGridSize);
	const float cellHeight = static_cast<float>(std::max(1, inputs.slots.y)) / static_cast<float>(lightGridSize);
	uniforms.lightGrid[0] = static_cast<float>(inputs.worldOrigin.x);
	uniforms.lightGrid[1] = static_cast<float>(inputs.worldOrigin.y);
	uniforms.lightGrid[2] = cellWidth;
	uniforms.lightGrid[3] = cellHeight;
	auto cellOf = [&](float value, float origin, float size)
	{
		return std::clamp(static_cast<int>(std::floor((value - origin) / size)), 0, lightGridSize - 1);
	};
	for(size_t i = 0; i < lightCount; ++i)
	{
		const MapLight & light = lights[i];
		const int left = cellOf(light.x - light.radius, uniforms.lightGrid[0], cellWidth);
		const int right = cellOf(light.x + light.radius, uniforms.lightGrid[0], cellWidth);
		const int top = cellOf(light.y - light.radius - reliefHeightRange, uniforms.lightGrid[1], cellHeight);
		const int bottom = cellOf(light.y + light.radius, uniforms.lightGrid[1], cellHeight);
		for(int y = top; y <= bottom; ++y)
			for(int x = left; x <= right; ++x)
				uniforms.lightCells[y * lightGridSize + x] |= 1u << i;
	}

	// 英雄走过的印：取最新的 maxFootprints 个（地图缓存按先后给），外接矩形外的像素着色器整段跳过。
	// 编码见着色器 footprints()：z = 走向角 + 10 × 形状，w = 浓淡 + 2 × 地面；
	// 河里的涟漪见 waterRipples()：z = 水流角 + 10 × (涟漪种类 + 3 × 不漂)，没有流向的（坐标场里孤零零一个纹素）原地散开
	const auto & prints = effects.footprints;
	const size_t printCount = std::min(prints.size(), maxFootprints);
	const size_t printStart = prints.size() - printCount;
	float printLeft = std::numeric_limits<float>::max();
	float printTop = std::numeric_limits<float>::max();
	float printRight = std::numeric_limits<float>::lowest();
	float printBottom = std::numeric_limits<float>::lowest();
	for(size_t i = 0; i < printCount; ++i)
	{
		const MapFootprint & print = prints[printStart + i];
		const bool water = print.ground == MapFootprint::Ground::WATER;
		const bool still = water && std::hypot(print.dirX, print.dirY) < 0.5f;
		const float code = water ? static_cast<float>(print.ripple) + (still ? 3.0f : 0.0f) : static_cast<float>(print.shape);
		uniforms.prints[i][0] = print.x;
		uniforms.prints[i][1] = print.y;
		uniforms.prints[i][2] = (still ? 0.0f : std::atan2(print.dirY, print.dirX)) + 10.0f * code;
		uniforms.prints[i][3] = std::clamp(print.alpha, 0.0f, 0.999f) + 2.0f * static_cast<float>(print.ground);
		// 踩乱的地、踩倒的草离印的中点最远约 0.42 个图块（踩倒的草的带子沿走向半长）；
		// 涟漪最大的一圈竖向半径约 0.58、再顺流漂出最多 0.6 个图块
		const float reach = water ? 1.25f : 0.46f;
		printLeft = std::min(printLeft, print.x - reach);
		printTop = std::min(printTop, print.y - reach);
		printRight = std::max(printRight, print.x + reach);
		printBottom = std::max(printBottom, print.y + reach);
	}
	uniforms.lightInfo[1] = static_cast<float>(printCount);
	uniforms.printBox[0] = printCount ? printLeft : 1.0f;
	uniforms.printBox[1] = printCount ? printTop : 1.0f;
	uniforms.printBox[2] = printCount ? printRight : 0.0f;
	uniforms.printBox[3] = printCount ? printBottom : 0.0f;

	// 野怪的警戒圈
	uniforms.guard[0] = static_cast<float>(effects.guardZone.x);
	uniforms.guard[1] = static_cast<float>(effects.guardZone.y);
	uniforms.guard[2] = static_cast<float>(effects.guardZone.cells);
	uniforms.guard[3] = std::clamp(effects.guardZone.strength, 0.0f, 1.0f);

	SDL_SetGPURenderStateFragmentUniforms(state, 0, &uniforms, sizeof(uniforms));
	SDL_SetGPURenderState(renderer, state);

	// 着色器自己输出不透明的最终颜色，所以这次绘制直接覆盖
	SDL_SetTextureBlendMode(inputs.ground, SDL_BLENDMODE_NONE);

	for(const PresentedRegion & region : regions)
	{
		const SDL_FRect from = CSDL_Ext::toSDLFloat(region.source);
		const SDL_FRect to = CSDL_Ext::toSDLFloat(region.target);

		if(!SDL_RenderTexture(renderer, inputs.ground, &from, &to))
			logGlobal->error("Failed to compose a map region with the water shader: %s", SDL_GetError());
	}

	SDL_SetGPURenderState(renderer, nullptr);

	// 植被粒子：按屏幕上一个图块多大淡入。缩到图块不足十几个像素时叶片、鸟都小于一个像素，物件动画此时也已停下
	MapParticles::Frame frame;
	frame.windMask = inputs.windMask;
	frame.sway = inputs.sway;
	frame.slots = inputs.slots;
	frame.worldOrigin = inputs.worldOrigin;
	frame.projection = inputs.projection;
	frame.slotOrigin = inputs.slotOrigin;
	frame.cacheWidth = width;
	frame.time = now;
	frame.grade = sun.grade;
	frame.night = sun.night;
	frame.sky = !underground;
	frame.objects = inputs.objects;
	frame.blendMode = overlayBlend;
	frame.sparkles = effects.sparkles;
	frame.chimneys = effects.chimneys;
	frame.dust = effects.dust;
	frame.footfalls = effects.footfalls;
	frame.heroes = effects.heroes;
	for(size_t i = 0; i < lightCount; ++i)
		if(lights[i].flicker == MapLight::Flicker::FIRE && lights[i].halo >= 0.5f)
			frame.fires.push_back({lights[i].x, lights[i].y, lights[i].height, lights[i].seed});
	if(!regions.empty() && regions.front().source.w > 0 && inputs.slots.x > 0)
	{
		const float tilePixels = static_cast<float>(regions.front().target.w) / static_cast<float>(regions.front().source.w) * width / static_cast<float>(inputs.slots.x);
		const float fade = std::clamp((tilePixels - 12.0f) / 8.0f, 0.0f, 1.0f);
		frame.strength = fade * fade * (3.0f - 2.0f * fade);
		// 天气粒子按可见图块数淡出（开销正比于它，与屏幕像素密度无关）：默认缩放约八百块，一千六百块以内全有，
		// 超过两千六百块（缩到全图）不算。缩到全图时每片雪不到一个像素，却要逐个图块算几千片（2026-11-18 用户反馈缩放掉帧）
		const float tiles = static_cast<float>(inputs.slots.x * inputs.slots.y);
		const float weatherFade = std::clamp((2600.0f - tiles) / 1000.0f, 0.0f, 1.0f);
		frame.weatherStrength = weatherFade * weatherFade * (3.0f - 2.0f * weatherFade) * frame.strength;
	}
	particles.draw(renderer, frame, regions);
	// 覆盖层（云雾、路径）随后由 compose() 叠上，盖住粒子
}

void MapLayerCompositor::composeLayerByLayer(SDL_Renderer * renderer, const Inputs & inputs, const std::vector<PresentedRegion> & regions, int scaleMode) const
{
	// 没有着色器排前后，摇摆物件一律叠在静止物件之上；覆盖层由 drawOverlay() 画
	const std::array<std::pair<SDL_Texture *, SDL_BlendMode>, 3> layers = {{
		{inputs.ground, SDL_BLENDMODE_NONE},
		{inputs.objects, SDL_BLENDMODE_BLEND_PREMULTIPLIED},
		{inputs.sway, SDL_BLENDMODE_BLEND_PREMULTIPLIED},
	}};

	for(const auto & [texture, blendMode] : layers)
	{
		SDL_SetTextureBlendMode(texture, blendMode);
		SDL_SetTextureScaleMode(texture, static_cast<SDL_ScaleMode>(scaleMode));

		for(const PresentedRegion & region : regions)
		{
			const SDL_FRect from = CSDL_Ext::toSDLFloat(region.source);
			const SDL_FRect to = CSDL_Ext::toSDLFloat(region.target);

			if(!SDL_RenderTexture(renderer, texture, &from, &to))
				logGlobal->error("Failed to compose a map layer region: %s", SDL_GetError());
		}
	}
}

void MapLayerCompositor::release()
{
	if(state)
		SDL_DestroyGPURenderState(state);

	if(owner && (shader || sampler || clampSampler))
	{
		SDL_GPUDevice * device = deviceOf(owner);
		if(device && shader)
			SDL_ReleaseGPUShader(device, shader);
		if(device && sampler)
			SDL_ReleaseGPUSampler(device, sampler);
		if(device && clampSampler)
			SDL_ReleaseGPUSampler(device, clampSampler);
	}

	if(noise)
		SDL_DestroyTexture(noise);

	destroyReliefLevels();
	if(owner && shadowShader)
	{
		SDL_GPUDevice * device = deviceOf(owner);
		if(device)
			SDL_ReleaseGPUShader(device, shadowShader);
	}
	shadowShader = nullptr;

	for(SDL_GPURenderState * postRenderState : {extractState, blurState, fitState, postState, highlightState, highlightDilateState, highlightErodeState})
		if(postRenderState)
			SDL_DestroyGPURenderState(postRenderState);
	extractState = nullptr;
	blurState = nullptr;
	fitState = nullptr;
	postState = nullptr;
	highlightState = nullptr;
	highlightDilateState = nullptr;
	highlightErodeState = nullptr;
	postBoundTextures = {};
	destroyPostTargets();
	destroyHighlightWork();
	if(owner)
	{
		SDL_GPUDevice * device = deviceOf(owner);
		for(SDL_GPUShader * postShaderObject : {bloomShader, fitShader, postShader, highlightShader, highlightDilateShader, highlightErodeShader})
			if(device && postShaderObject)
				SDL_ReleaseGPUShader(device, postShaderObject);
	}
	bloomShader = nullptr;
	fitShader = nullptr;
	postShader = nullptr;
	highlightShader = nullptr;
	highlightDilateShader = nullptr;
	highlightErodeShader = nullptr;
	postUnavailable = false;
	effects.highlight = MapHighlight{};

	if(fogState)
		SDL_DestroyGPURenderState(fogState);
	fogState = nullptr;
	if(owner && fogShader)
	{
		SDL_GPUDevice * device = deviceOf(owner);
		if(device)
			SDL_ReleaseGPUShader(device, fogShader);
	}
	fogShader = nullptr;
	fogBoundTextures = {};

	for(TileField * field : {&depthField, &terrainField, &fogField})
	{
		if(field->texture)
			SDL_DestroyTexture(field->texture);
		field->texture = nullptr;
		field->dirty = true; // 数据留着，下一个渲染器上重建纹理
	}
	if(materialAtlas)
		SDL_DestroyTexture(materialAtlas);
	materialAtlas = nullptr;
	materialsDirty = true;
	if(riverTexture)
		SDL_DestroyTexture(riverTexture);
	riverTexture = nullptr;
	riverDirty = true;
	clampSampler = nullptr;

	particles.release();

	destroyMaskLevels();

	state = nullptr;
	shader = nullptr;
	sampler = nullptr;
	noise = nullptr;
	boundTextures = {};
	owner = nullptr;
	shaderUnavailable = false;
}
