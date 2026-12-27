/*
 * MapObjectRig.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "render/CanvasMesh.h"

#include "../../lib/Rect.h"
#include "../../lib/filesystem/ResourcePath.h"

#include <complex>

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

class Canvas;

/// 大地图建筑的活动部件（2026-12-16，Live2D 式）：建筑本体只有一张静态图（部件拆走、底下补好），灯笼、旗、门帘各是一小块贴图，
/// 这里按一阵阵的风算出每一刻的形状，用网格画到本体上，代替一座建筑 28 张整图的逐帧动画。
/// 烟、树这类摆不出来的，只在它那一小块放逐帧：烟相邻两帧之间淡入淡出；树、水这类盖住底图的一帧帧直接换（hold）。
///
/// 数据来自模组的 SPRITES/<动画名>_RIG.json：它本身是只有一帧的动画（本体底图），另带 "rig" 一项，
/// 由 h3_art_design/building-rig-2026-12-17/tools/export.py 生成。摆法的公式与 skill nb3-live2d 的 rig.py 逐条对应。
class MapObjectRig
{
public:
	/// 动画名（不带 SPRITES/ 前缀）没有骨架数据时返回空
	static std::shared_ptr<MapObjectRig> load(const std::string & animationName);

	/// 部件活动时会不会碰到图上这块区域（逻辑像素，以建筑图左上角为原点）
	bool touches(const Rect & area) const;

	/// 动画时钟（毫秒）走到第几步。同一步内形状不变，图块不用重画
	uint32_t stepAt(uint32_t clock, uint32_t seed) const;

	/// 把活动部件画到图块上。area 是图块在建筑图上的区域，它的左上角落在 target 的原点
	/// layer 为 OCCLUDER、RELIEF 时画的是部件在遮挡遮罩、起伏层上的剪影，形状与本体上的是同一步
	void draw(Canvas & target, const Rect & area, uint32_t step, uint32_t seed, uint8_t alpha, CanvasMeshBlend layer = CanvasMeshBlend::NORMAL);

	/// 部件图集的路径（预读用，2026-12-22）
	const ImagePath & atlasPath() const { return atlas; }

private:
	enum class Kind : uint8_t
	{
		SWING,   ///< 绕挂点摆的硬东西（灯笼、铃、令牌），底下的穗子多摆一点
		CLOTH,   ///< 上边固定的布（旗、幡、绸带），从上往下一节节接着走
		FLAG,    ///< 侧边绑在竖杆上的旗，波从杆子往飘的那头传
		AWNING,  ///< 四边绑在架子上的棚布，前檐中间一鼓一塌
		CURTAIN, ///< 门帘，分成几幅各摆各的
		FRAMES,  ///< 一小块逐帧图（烟、火、水）
		HALO,    ///< 灯笼、令牌身后的一圈淡光，跟着它一起摆、一起明暗
		STILL,   ///< 不动的遮挡物（旗杆），盖在布的前面
		LIGHT,   ///< 灯火照在墙柱上的明暗：把本体按一张淡淡的光斑图调亮
		BRANCH,  ///< 树上的一丛花叶，绕自己的枝根弯：根上硬，越往梢头走得越多，里面还有几枝小梢各自抖
		STRAND   ///< 一头拴在一条线上的：垂藤、气根往下垂，竹子、花丛从地上长，分几股各摆各的
	};

	/// 一根枝条怎么晃：风是一轮里的几道谐波，枝条当弹簧，每道谐波过一遍弹簧就知道被放大多少、慢多少。已归一到最大偏 1，首尾必然相接
	struct Sway
	{
		std::vector<std::complex<float>> waves; ///< 第 k 项一轮走 k + 1 个来回

		/// phase 是走到一轮的几成，late 是再晚几成
		float at(float phase, float late = 0) const;
	};

	/// BRANCH、STRAND 网格上的一点。离根多远、听哪枝小梢的都不随时间变，读取时算好
	struct BranchNode
	{
		float x, y;   ///< 静止时在摆放图上的位置
		float u, v;   ///< 贴图坐标
		float along;  ///< 从根到梢走到几成
		float bend;   ///< 这里弯得动多少
	};

	/// BRANCH 里的一枝小梢，绕自己的根另外抖
	struct Tip
	{
		float rootX, rootY;
		float amplitude; ///< 弧度
	};

	/// 部件的摆法与尺寸。长度单位是摆放图的像素，由 toImage 换算到建筑图
	struct Part
	{
		Kind kind = Kind::SWING;
		Rect source;              ///< 在图集里的位置
		float texelScale = 1.0f;  ///< 一个摆放图像素合几个图集像素
		float x = 0, y = 0;       ///< 图集那一块的左上角在摆放图上的位置
		float pivotX = 0, pivotY = 0, width = 0, height = 0;
		float amplitude = 0;      ///< 幅度（度）
		float lag = 0, seed = 0;
		// SWING
		float soft = 0, cut = 1, glow = 0, lift = 0;
		float turn = 0;           ///< 左右微微转身：横向最多收窄几成
		// CLOTH、FLAG。旗就是横过来的布：pivotX 是杆子那条边，width 是旗的高矮，height 是从杆子到梢头多长
		float gust = 0, wave = 0, fold = 0;
		float sway = 0.85f;       ///< 来回摆占多少
		bool toLeft = false;      ///< 旗往左飘
		float stiff = 1;          ///< 越大越像一整块硬板（挂画）
		float hang = 0;           ///< 上面这几成是钩子、链子，不动
		float rest = 0;           ///< 没风时就偏着几度
		float strips = 0;         ///< 从几成往下撕成几条，各飘各的；0 为不撕
		float wall = 0;           ///< 外侧紧挨画布边：整条往里斜这么多，往右软软收住；0 为不管
		// AWNING
		float frontFrom = 0, frontTo = 1; ///< 前檐从布宽几成到几成是松的
		std::vector<float> topEdge, bottomEdge; ///< 上、下两条边在各列的高低，各列从左到右等距排在 width 里
		// CURTAIN
		int panels = 1;
		std::array<float, 4> edges{}; ///< 上、下两条边的直线：y = a·x + b
		// 灯火的节奏（SWING、LIGHT）
		std::array<float, 3> beat{};
		float which = 0, floor = 0;
		float ceiling = 0;        ///< LIGHT：亮到这里为止，再亮归下一段（一次最多加亮一倍，明暗差得多的灯分两段）
		// FRAMES
		int frames = 0, columns = 1;
		bool hold = false;        ///< 一帧帧直接换，不淡入淡出：不透明的画面叠两帧，边缘会半透
		float cover = 0;          ///< 淡入淡出时这块图大致多不透明（水 1，烟按浓淡）：两帧叠着画，总的浓淡才不变
		// BRANCH（pivot 是枝根，amplitude 是梢头最多弯几度）、STRAND（amplitude 是梢头最多走几个像素）
		float drag = 0;           ///< 梢头比根晚几成
		bool hanging = false;     ///< STRAND：往下垂；不垂就是从地上往上长
		std::vector<Sway> sways;  ///< BRANCH：整丛的，再加每枝小梢的；STRAND：每股的
		std::vector<Tip> tips;
		std::vector<BranchNode> nodes;
		std::vector<float> shares; ///< 每个点听每枝小梢（每股）多少，按点一排排放
		std::vector<int> indices;

		int cycles = 1;           ///< 一轮里自己重复几遍：树一轮 10 秒，同一座建筑的水、灯还是 5 秒一遍
		float ground = 0;         ///< 部件脚下的地面线（建筑图逻辑像素的纵坐标）：起伏层上的离地高度从这里往上量
		Rect area;                ///< 活动范围，建筑图逻辑像素
	};

	struct Mesh
	{
		CanvasMeshBlend blend = CanvasMeshBlend::NORMAL;
		Rect area;
		std::vector<CanvasMeshVertex> vertices;
		std::vector<int> indices;
	};

	struct Pose
	{
		uint32_t step = std::numeric_limits<uint32_t>::max();
		std::vector<Mesh> meshes;
	};

	ImagePath atlas;
	Point atlasSize;
	std::array<float, 6> toImage{}; ///< 摆放图像素 → 建筑图逻辑像素
	float period = 5.04f;           ///< 一轮多少秒
	uint32_t interval = 33;         ///< 一步多少毫秒
	std::vector<std::complex<float>> gale; ///< 吹到树上的风，一轮里的各道谐波
	std::vector<Part> parts;
	/// 每座建筑这一步的形状：一座建筑盖着好几个图块，只算一次
	std::map<uint32_t, Pose> poses;

	float phaseAt(uint32_t step, uint32_t seed) const;
	std::vector<Mesh> makePose(float whole) const;
	Mesh makeSwing(const Part & part, float phase) const;
	Mesh makeCloth(const Part & part, float phase) const;
	Mesh makeAwning(const Part & part, float phase) const;
	Mesh makeCurtain(const Part & part, float phase) const;
	Mesh makeFrames(const Part & part, float phase) const;
	Mesh makeLight(const Part & part, float phase) const;
	Mesh makeHalo(const Part & part, float phase) const;
	Mesh makeStill(const Part & part) const;
	Mesh makeBranch(const Part & part, float phase) const;

	/// 固有快慢 hz（每秒几个来回）、阻尼 damp 的枝条，风晚到 late 秒
	Sway makeSway(float hz, float damp, float late) const;
	void loadBranch(Part & part, const JsonNode & entry) const;

	/// 一块矩形网格：columns × rows 格，顶点由 place(x, y) 给出落点和明暗（x、y 是摆放图坐标）
	struct Placed
	{
		float x, y, shade;
	};
	void addGrid(Mesh & mesh, const Part & part, const std::vector<float> & xs, const std::vector<float> & ys, const std::function<Placed(float, float)> & place) const;
	static void finish(Mesh & mesh, const Part & part);
};
