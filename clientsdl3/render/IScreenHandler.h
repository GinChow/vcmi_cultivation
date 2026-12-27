/*
 * IScreenHandler.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "lib/constants/Enumerations.h"
#include "render/MapParallax.h"
#include "lib/Rect.h"
#include "render/ScreenCurtain.h"

class Point;
class Rect;

class Canvas;

/// GPU layers composited under the software screen, in draw order. Each is screen sized;
/// a layer is transparent wherever its owner has not drawn.
enum class GpuRenderLayer : uint8_t
{
	MAP,
	BATTLE,

	COUNT
};

/// State of the OS taskbar/dock progress indicator (Windows taskbar, macOS dock, Linux launchers)
enum class TaskbarProgress : uint8_t
{
	/// No progress indicator shown
	HIDDEN,
	/// Busy indicator with no known completion fraction
	INDETERMINATE,
	/// Indicator filled to a known completion fraction, in range [0, 1]
	NORMAL
};

/// One region of an offscreen canvas, drawn onto the screen while the frame is composed
struct PresentedRegion
{
	Rect source; ///< within the canvas
	Rect target; ///< in screen pixels
};

/// 大地图分层合成时，地面层以外交给屏幕的几张缓存画布与对位参数（2026-11-17，大地图水面特效）。
///
/// 这几张画布与地面层布局完全相同：按图块环形存放（地图 x 列的图块放在第 x mod 槽位宽 个槽位，行同理），
/// 所以合成着色器把纹理坐标取模就能越过环形接缝，取到屏幕上相邻的图块。
/// 地图在屏幕上怎么摆（2026-12-22，立牌透视）：合成器、粒子、悬停描边换算地图坐标都按它
struct MapProjection
{
	MapParallax parallax;        ///< tilt 为 0 时不透视（地面平铺）
	float originX = 0.0f;        ///< worldOrigin 那一格的左上角按平铺落在屏幕上的位置（屏幕像素，含缩放倍数）
	float originY = 0.0f;
	float tilePixels = 0.0f;     ///< 平铺时一个图块在屏幕上多少像素；0 表示照旧从第一块区域推算
	bool cards = false;          ///< 物件、摇摆、风场遮罩、起伏四层是屏幕空间的（与地图视图同大，见 MapViewCache::drawCards）
	float objectOriginX = 0.0f;  ///< 那四层左上角在缓存窗口坐标里的位置（图块，相对 worldOrigin）
	float objectOriginY = 0.0f;
	float objectTilesX = 0.0f;   ///< 那四层横竖各盖多少图块
	float objectTilesY = 0.0f;
};

struct MapLayerSet
{
	const Canvas * objects = nullptr;   ///< 不摇摆的地图物件（含所有阴影、英雄、旗帜），透明底，预乘 alpha
	const Canvas * sway = nullptr;      ///< 随风摇摆的物件本体（树、灌木、花草），透明底，预乘 alpha
	const Canvas * overlay = nullptr;   ///< 行军路径、覆盖图标、战争迷雾，透明底，预乘 alpha
	const Canvas * waterMask = nullptr; ///< 水面遮罩，R 通道 1 为水、0 为岸
	const Canvas * windMask = nullptr;  ///< 风场遮罩：RGB 为摇摆物件的弯曲权重、叶片抖动、覆盖度（预乘），A 为上面盖着不摇摆物件的程度
	const Canvas * relief = nullptr;    ///< 起伏层：RG 为物件表面法线、B 为离地高度（预乘），A 为物件本体覆盖度；RGB 为 0 处是没有起伏图的物件
	const Canvas * splat = nullptr;     ///< 地形分布层：RGB 为本地形、泥地、沙地的比重（见 MapRendererTerrainSplat），之和不足 1 处保留图块原画
	Point slots;       ///< 缓存的图块槽位数（宽、高）
	Point worldOrigin; ///< 可见窗口左上角图块的地图坐标
	Point slotOrigin;  ///< 该图块在缓存中的槽位
	int tileSize = 32; ///< 屏幕上一个图块的大小（界面像素，不含缩放倍数）。不到 16 时摇摆层、风场遮罩、起伏层、地形分布层是空的
	Rect viewArea;     ///< 地图视图在屏幕上的矩形（屏幕像素）。各区域会伸出它半个图块（被界面盖住），暗角、边缘墨晕按它画
	/// 盖在合成好的地图上的标记（察看世界的城镇、英雄、矿等图标，2026-11-20）：与地图视图同大，透明底，预乘 alpha，
	/// 不经着色器（不吃迷雾、色调、辉光），合成完地图后原样贴到 viewArea。为空表示没有
	const Canvas * decorations = nullptr;
	MapProjection projection;
};

/// 大地图上的一盏局部光（2026-11-18，大地图光照）：城镇的灯笼、营火、灯塔、传送门和神殿的法光、熔岩、英雄手里的火把。
/// 由地图缓存每帧从可见的物件收集，合成着色器按它照亮周围的地面和物件；天越暗越明显，正午几乎看不出
struct MapLight
{
	/// 光的种类，决定怎么闪：火光跳动、法光缓慢明灭、熔岩慢慢呼吸、灯笼几乎不动
	enum class Flicker : uint8_t
	{
		STEADY,
		FIRE,
		MAGIC,
		LAVA
	};

	float x = 0.0f;      ///< 光源在地面上的位置（地图坐标，以图块为单位，可带小数）
	float y = 0.0f;
	float height = 0.5f; ///< 离地多高（图块），越高照得越开、物件顶上也亮
	float radius = 2.0f; ///< 照多远（图块），之外为 0
	float r = 1.0f;      ///< 颜色乘强度
	float g = 0.7f;
	float b = 0.4f;
	float halo = 0.0f;   ///< 夜里光源周围空气里的一团辉光，0~1
	Flicker flicker = Flicker::STEADY;
	float seed = 0.0f;   ///< 闪动的相位，每盏灯不同
};

/// 会隔一会儿闪一道光的宝物、资源（2026-11-18，大地图交互反馈）：宝箱、神器、资源堆、潘多拉魔盒、卷轴、漂流物。
/// 光点落在物件画面里随机的一点（粒子着色器查物件层，落在透明处的不画）
struct MapSparkle
{
	float x = 0.0f;          ///< 物件画面中心（地图坐标，图块）
	float y = 0.0f;
	float halfWidth = 0.35f; ///< 光点可能落的范围（图块）
	float halfHeight = 0.35f;
	float seed = 0.0f;       ///< 相位与落点的随机种子，每件物件不同
};

/// 冒炊烟的地方（2026-11-18）：城镇屋顶。烟从 (x, y) 往上 height 个图块处冒出，顺风飘散
struct MapChimney
{
	float x = 0.0f;
	float y = 0.0f;
	float height = 1.0f;
	float seed = 0.0f;
};

/// 英雄走过留下的印（2026-11-18 蹄印；2026-12-18 加步行修士的鞋印、草地上踩倒的草；2026-12-19 加河里的涟漪）。
/// 地图缓存记下英雄走过的位置，按时间算好浓淡
struct MapFootprint
{
	/// 印在什么地上：沙地、雪地踩出坑；草地不留坑，踩倒一溜草，十几秒里回弹；
	/// 河水里不留印，泛开一两圈涟漪、顺流漂走，一两秒散尽（合成器画在河面上，出了水面就截住）
	enum class Ground : uint8_t
	{
		SAND,
		SNOW,
		GRASS,
		WATER
	};

	/// 什么样的印：原版骑马英雄一对马蹄印（中点在两蹄之间）；步行英雄一只鞋印（左右脚交替，中点就在这只脚上）
	enum class Shape : uint8_t
	{
		HOOF,
		SHOE
	};

	/// 哪种涟漪（只对 WATER）：走着每一脚一圈；刚踩进水那一脚大一圈、带一团白沫；站在水里不动时隔一会儿泛一圈淡的
	enum class Ripple : uint8_t
	{
		STEP,
		SPLASH,
		IDLE
	};

	float x = 0.0f;      ///< 印的中点（地图坐标，图块）
	float y = 0.0f;
	float dirX = 1.0f;   ///< 走的方向（单位向量，地图坐标）；WATER 是水流的方向，涟漪顺着它漂
	float dirY = 0.0f;
	float alpha = 1.0f;  ///< 浓淡：刚踩下为 1，慢慢淡到 0；WATER 是剩下的寿命比例（按时间线性降，合成器据此算涟漪多大）
	Ground ground = Ground::SAND;
	Shape shape = Shape::HOOF;
	Ripple ripple = Ripple::STEP;
};

/// 英雄这一帧落下的一脚（2026-12-18）：草地上踢起几片草屑；河里溅起几滴水（2026-12-19）。
/// 编号一直往上加，同一脚合成器多画几帧也只踢一次
struct MapFootfall
{
	/// 踢起什么：草屑；蹚水时溅几滴；刚踩进水那一脚溅一大片
	enum class Kind : uint8_t
	{
		GRASS,
		WADE,
		SPLASH
	};

	float x = 0.0f;     ///< 落脚处（地图坐标，图块）
	float y = 0.0f;
	float dirX = 1.0f;  ///< 走的方向（单位向量，地图坐标）
	float dirY = 0.0f;
	/// 谁落的脚（英雄编号）：溅起的水珠跟着这个英雄走（MapObjectEffects::heroes）
	int hero = -1;
	uint32_t serial = 0;
	Kind kind = Kind::GRASS;
};

/// 正在走的英雄脚下（2026-11-18）：扬起尘土、雪沫。速度为 0 时不起尘
struct MapDustSource
{
	/// 扬起什么：沙尘、泥土、雪沫、火山灰、草屑
	enum class Kind : uint8_t
	{
		SAND,
		DIRT,
		SNOW,
		ASH,
		GRASS
	};

	float x = 0.0f;  ///< 脚下的地面位置（地图坐标，图块）
	float y = 0.0f;
	float vx = 0.0f; ///< 这一帧的速度（图块/秒）
	float vy = 0.0f;
	Kind kind = Kind::SAND;
	int id = 0;      ///< 英雄的物件编号：同一个英雄每帧的尘土接着上一帧算
};

/// 鼠标悬停的物件（2026-11-18）：地图缓存把它单独画进一张小画布（透明底），合成器按画布的 alpha 描边。
/// 2026-12-19 起是“宣纸晕 + 墨线”（用户选的甲方案）：沿平滑后的轮廓一道有提按的墨线，外面托一层宣纸晕，不再发光
struct MapHighlight
{
	/// 描边的色调：自己的（石青晕、深石青线）、中立的宝物与建筑（米白宣纸晕、浓墨线）、敌人（淡朱晕、赭朱线）
	enum class Tone : uint8_t
	{
		NEUTRAL,
		OWN,
		ENEMY
	};

	const Canvas * canvas = nullptr; ///< 物件单独画成的画布；为空表示没有悬停的物件
	float x = 0.0f;                  ///< 画布左上角的地图坐标（图块）
	float y = 0.0f;
	float width = 0.0f;              ///< 画布在地图上的大小（图块）
	float height = 0.0f;
	Tone tone = Tone::NEUTRAL;
	float strength = 1.0f;           ///< 刚移上去时淡入
	uint32_t revision = 0;           ///< 画布每重画一次加一：合成器据此判断要不要重算平滑轮廓
};

/// 野怪的警戒圈（2026-12-11）：走进野怪四周一圈就会开打，鼠标指到那里、或路线终点落在那里时，合成器在地上晕一层朱砂
struct MapGuardZone
{
	int x = 0;             ///< 野怪那一格的地图坐标（图块）
	int y = 0;
	uint16_t cells = 0;    ///< 以野怪为中心的 3×3 里染哪些格：第 (dy + 1) × 3 + (dx + 1) 位
	float strength = 0.0f; ///< 淡入淡出，0 为不画
};

/// 地图缓存每帧从看得见的物件收集、交给合成器的东西（2026-11-18）：局部光、宝物闪光、炊烟、脚印、扬尘、悬停描边
/// 这一帧看得见的英雄脚下在哪（2026-12-19）：溅起的水珠跟着英雄挪，英雄走它跟着走、英雄停下它也不再往前冲
struct MapHeroSpot
{
	int hero = -1;
	float x = 0.0f; ///< 脚下（地图坐标，图块）
	float y = 0.0f;
};

struct MapObjectEffects
{
	std::vector<MapLight> lights;
	std::vector<MapSparkle> sparkles;
	std::vector<MapChimney> chimneys;
	std::vector<MapFootprint> footprints;
	std::vector<MapDustSource> dust;
	std::vector<MapFootfall> footfalls; ///< 最近落下的几脚（草地上的），按编号从旧到新
	std::vector<MapHeroSpot> heroes;
	MapHighlight highlight;
	MapGuardZone guardZone;
};

class IScreenHandler
{
public:
	virtual ~IScreenHandler() = default;

	/// Updates window state after fullscreen state has been changed in settings
	virtual bool onScreenResize(bool keepWindowResolution) = 0;

	/// Fills screen with black color, erasing any existing content
	virtual void clearScreen() = 0;

	/// Returns canvas that can be used to display objects on screen
	virtual Canvas getScreenCanvas() const = 0;

	/// Synchronizes internal screen texture. Screen canvas may not be modified during this call
	virtual void updateScreenTexture() = 0;

	/// Presents screen texture on the screen
	virtual void presentScreenTexture() = 0;

	/// Returns list of resolutions supported by current screen
	virtual std::vector<Point> getSupportedResolutions() const = 0;

	/// Returns <min, max> range of possible values for screen scaling percentage
	virtual std::tuple<int, int> getSupportedScalingRange() const = 0;

	/// Converts provided rect from logical coordinates into coordinates within window, accounting for scaling and viewport
	virtual Rect convertLogicalPointsToWindow(const Rect & input) const = 0;

	/// Dimensions of render output
	virtual Point getRenderResolution() const = 0;

	/// Dimensions of logical output. Can be different if scaling is used
	virtual Point getLogicalResolution() const = 0;

	virtual int getInterfaceScalingPercentage() const = 0;

	virtual int getScalingFactor() const = 0;

	/// True when the selected upscaling filter also applies an FSR RCAS sharpen pass
	virtual bool isSharpeningEnabled() const = 0;

	/// Strength of the FSR RCAS sharpen pass, in AMD's own convention (0 = strongest)
	virtual float getSharpeningStrength() const = 0;

	virtual void screenShot() const = 0;

	/// 把大地图画面（只取地图层，不含界面）居中裁成 size 的宽高比、缩到 size 存成 PNG；做存档缩略图用。
	/// 地图层还没画过（或不在大地图上）时返回 false
	virtual bool exportMapView(const boost::filesystem::path & path, const Point & size) const = 0;

	/// Window has focus
	virtual bool hasFocus() = 0;

	virtual void setColorScheme(ColorScheme scheme) = 0;

	/// True when GPU layers are available, i.e. the driver granted us render targets
	virtual bool isGpuRenderingEnabled() const = 0;

	/// Canvas drawing into one of the GPU layers. Only valid while GPU rendering is active.
	/// Requesting it marks the layer as having content to composite.
	virtual Canvas getLayerCanvas(GpuRenderLayer layer) = 0;

	/// Gives a layer back once its owner is gone, so that its last frame stops showing
	/// through. Safe to call from any thread; acted on at the start of the next frame.
	virtual void releaseLayer(GpuRenderLayer layer) = 0;

	/// Clears any layer released since the last frame. Must run before windows redraw, so
	/// that an owner that is merely covered rather than gone can reclaim its layer.
	virtual void clearReleasedLayers() = 0;

	/// Offscreen canvas of the given logical size. Drawn by the GPU where this backend
	/// supports it, into a plain surface otherwise. The canvas owns whatever backs it.
	/// detail 大于 1 时像素比界面缩放倍数再细 detail 倍（大地图放大时的物件层）
	virtual Canvas createOffscreenCanvas(const Point & size, int detail = 1) const = 0;

	/// 按窗口上实际显示的像素建的离屏画布（2026-12-27，立牌透视的物件层、摇摆层）：Retina 上一个逻辑点合 2.84 个像素这类，不是界面倍数的整数倍。
	/// 后处理按窗口像素直接读这两层补物件细节，画布与窗口一像素对一像素才不会被线性取样抹软。
	/// 画上来的图按比界面倍数细 imageDetail 倍取，再缩到画布像素（见 Canvas::imageDetail）
	virtual Canvas createScreenPixelCanvas(const Point & size, int imageDetail) const = 0;

	/// Largest render target the GPU driver will create, in pixels along one dimension.
	/// A caller sizing an offscreen canvas from map or window state should stay under this,
	/// rather than rely on the surface fallback createOffscreenCanvas takes on failure.
	virtual int maxOffscreenCanvasSize() const = 0;

	/// Hands everything drawn so far to the GPU instead of leaving it queued. Lets drawing
	/// that a later pass reads back start early, rather than stalling on the first read.
	virtual void flushRenderCommands() = 0;

	/// Sets the OS taskbar/dock progress indicator, mirroring the adventure map's own
	/// hourglass while another player (AI or hotseat) is taking their turn. value is only
	/// used when state is NORMAL, and must be in range [0, 1].
	virtual void setTaskbarProgress(TaskbarProgress state, float value) = 0;

	/// Flashes the window's taskbar/dock entry if it does not currently have focus, so that
	/// a notification is not missed while the game is in the background. No-op if focused.
	virtual void flashWindowIfUnfocused() = 0;

	/// Draws parts of an offscreen canvas onto the screen while the frame is composed, in place of
	/// the given layer, instead of copying them into that layer during the frame.
	///
	/// Reading a render target in the middle of a frame makes a tiling GPU resolve it right then.
	/// On some Android drivers that reorganises memory and stalls every process on the device for
	/// a fifth of a second; the same read costs nothing once the frame is being handed over.
	///
	/// What is registered here replaces the previous registration and stays until it is replaced,
	/// or clearPresentedCanvas() is called - a layer keeps its content across frames, and a window
	/// opening over the map must not blank it. The layer it stands in for stops being composited.
	virtual void presentFromCanvas(GpuRenderLayer layer, const Canvas & source, const std::vector<PresentedRegion> & regions) = 0;

	/// Forgets what presentFromCanvas() registered. Must be called before the canvas it refers to
	/// is destroyed, since only the caller knows when that happens.
	virtual void clearPresentedCanvas(GpuRenderLayer layer) = 0;

	/// 能否用着色器分层合成大地图：要求 GPU 层可用、渲染驱动为 gpu 且接受 MSL 着色器，
	/// 并且设置 video.mapEffects 打开。不满足时大地图照旧单层缓存，没有水面特效。
	virtual bool isMapLayeringSupported() const = 0;

	/// 与 presentFromCanvas(GpuRenderLayer::MAP, ...) 相同，但 ground 只含地面层：合成这一帧时，
	/// 由水面着色器处理地面里的水，再把物件层、覆盖层按预乘 alpha 叠上去。各画布的生命周期要求同上。
	virtual void presentMapLayers(const Canvas & ground, const MapLayerSet & layers, const std::vector<PresentedRegion> & regions) = 0;

	/// 海面的离岸距离图：distances 按行存放 size.x × size.y 个地图图块，0 为陆地，255 为离岸 8 个图块及以上。
	/// 水面着色器据此给海面分出浅滩、近海、深海。换地图或切换地上地下时由地图缓存调用
	virtual void setMapDepthField(const std::vector<uint8_t> & distances, const Point & size) = 0;

	/// 植被粒子场（2026-11-17）：rgba 按行存放 size.x × size.y 个地图图块，R 落叶、G 飞花、B 萤火虫、
	/// A 落叶飞花能飘到这里的程度。着色器据此放粒子；换地图或切换地上地下时由地图缓存调用，同时清掉还在飞的鸟群
	virtual void setMapVegetationField(const std::vector<uint8_t> & rgba, const Point & size) = 0;

	/// 惊起一群鸟：从地图坐标 (x, y)（以图块为单位，可带小数）的树上飞起，朝 (directionX, directionY) 飞走。
	/// 同时最多几群，再多就顶掉最早的一群
	virtual void startMapBirdFlock(float x, float y, float directionX, float directionY) = 0;

	/// 雾云场（2026-11-17）：rgba 按行存放 size.x × size.y 个地图图块，G 生雾多少、B 山腰绕云多少，
	/// A 地表大尺度明暗、干湿变化的幅度（按地形，水面为 0）；R 不用。
	/// 着色器据此让流动的雾只在山脚、林地、水边浓起来，云海只绕着山。换地图或切换地上地下时由地图缓存调用
	virtual void setMapAtmosphereField(const std::vector<uint8_t> & rgba, const Point & size) = 0;

	/// 地形场（2026-11-17，2026-11-18 加天气）：rgba 按行存放 size.x × size.y 个地图图块。
	/// R 的低 7 位是 地形 + 11 × 特殊地面种类（2026-12-18 起）。地形是 TerrainId 0~9：泥地、沙地、草地、雪地、沼泽、碎石、地下、岩浆、水、岩石
	/// （0~7 也是地表材质组），10 为模组新增的地形；特殊地面种类 0~10（2026-11-19 起：0 没有，1 被诅咒的大地，2 魔法平原，
	/// 2026-12-18 加 3 三叶草地，4 邪恶迷雾，5 顺风，6 火焰之地，7 神圣之地，8 清澈池塘，9 魔法云，10 岩石地带；材质图集的行见合成着色器 specialSet）。
	/// 最高位是小岛标记（2026-12-06：这格是小岛，或离它最近的陆地是小岛，着色器据此给岛边的海换岛边色带与墨笔碎浪）；
	/// G 热浪多少（沙地、岩浆），B 瘴气多少（沼泽），A 熔岩的红光照到这里多少，三者都向四周晕开一两个图块。
	/// 换地图或切换地上地下时由地图缓存调用
	virtual void setMapTerrainField(const std::vector<uint8_t> & rgba, const Point & size) = 0;

	/// 大地图的时段（2026-11-18）：day 标出是哪一天（换了就是新的一天，从早上重新算）；dayProgress 是本方这一天过了多少，
	/// 0 为刚开始行动、1 为本方英雄的行动力都已用完，为空表示不在本方回合（等其他玩家、AI 行动），大地图入夜。
	/// 设置 video.mapSunClock 为 turn 时由它推动太阳，地图缓存每 0.25 秒调用一次
	virtual void setMapDayProgress(int day, std::optional<float> dayProgress) = 0;

	/// 这一帧可见范围里物件带出的效果（见 MapObjectEffects），地图缓存每帧调用。
	/// 局部光多于合成器能处理的盏数时只用离屏幕中心最近的；悬停描边的画布要活到下一次调用
	virtual void setMapObjectEffects(const MapObjectEffects & effects) = 0;

	/// 地表材质图集（2026-11-17）：模组提供的 PNG 文件内容，8 行（材质组）× 4 列（子材质），RGB 颜色、A 高度。只给一次
	virtual void setMapTerrainMaterials(const std::vector<uint8_t> & png) = 0;

	/// 河道坐标场（2026-12-06，留白勾水纹的河）：rgba 按行存放 size.x × size.y 个纹素，每图块 texelsPerTile × texelsPerTile 个，
	/// 只描有水面遮罩的河（清水河、泥水河）。R 离河中线的带符号距离（0、255 对应 −acrossTiles、+acrossTiles 图块，
	/// 顺着河走时左手为负），G、B 顺着河走过的图块数 × 128（16 位，高字节在 G，512 图块一圈），A 河宽系数 ÷ 2（源头渐窄；2026-12-11 起河口放宽成喇叭口会超过 1，所以按 0~2 存；0 为附近没有河）。
	/// 合成器据此把河带贴图（setMapRiverStrip）沿河铺开，盖掉原来的河图块。换地图层时由地图缓存调用。
	/// 2026-12-09 起顺流坐标沿水流方向增加（源头 → 入海口 / 汇流处），河带水纹层按它顺流平移。
	/// second（2026-12-09，可为空）是同尺寸的第二层：每个纹素记最近的另一条河（汇流处、两河挨近处才有，其余 A 为 0），
	/// 合成器据此在两河交界软过渡（只有一层时交界按纹素硬切，汇流处成一排方块台阶）。两层里同一处的两条河顺流坐标至少差 3 图块
	virtual void setMapRiverField(const std::vector<uint8_t> & rgba, const std::vector<uint8_t> & second, const Point & size, int texelsPerTile, float acrossTiles) = 0;

	/// 河带贴图（2026-12-06）：模组提供的 PNG 文件内容（DATA/MAPRIVER），一段拉直、首尾无缝的河（RGBA，不预乘），
	/// 横向顺着河、纵向上下边离河中线各 0.8 图块。没有它就照旧画原来的河。只给一次。
	/// flowPng（2026-12-09，河水流动）是同尺寸的水纹层（DATA/MAPRIVERFLOW，river-concepts 的 tools/flow.py）：
	/// RGB = 128 + 水纹（河带减去水面底色，每通道带符号），A = 水面掩码。合成器让水纹顺流平移，沙岸、墨岸、石块不动；
	/// 为空或尺寸不符时河照旧静止
	virtual void setMapRiverStrip(const std::vector<uint8_t> & png, const std::vector<uint8_t> & flowPng) = 0;

	/// 云雾场（2026-11-18，水墨云海迷雾）：rgba 按行存放 size.x × size.y 个地图图块，R 云的浓度（在迷雾里为 255，揭开后慢慢降到 0），
	/// G 正在散开的程度（散到一半最大），B 为 255 表示在冒险法术射程外（云压暗）。分层合成时覆盖层不画原版迷雾，由合成器据此画云。
	/// 换地图层时整张给一次，之后迷雾变化、云在散开时由地图缓存每帧调用
	virtual void setMapFogField(const std::vector<uint8_t> & rgba, const Point & size) = 0;

	/// 当前显示的地图层是不是地下（2026-11-19）：地下没有天，合成器不画云层、云影、阵雨和雨雪，水墨迷雾改成泼墨的幽暗。
	/// 换地图层时由地图缓存调用
	virtual void setMapUnderground(bool underground) = 0;

	/// 盖在整个画面最上面的墨幕（见 ScreenCurtain），一直画到换下一次为止；不可见的就不画
	virtual void setCurtain(const ScreenCurtain & curtain) = 0;
};
