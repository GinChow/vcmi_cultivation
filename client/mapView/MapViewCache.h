/*
 * MapViewCache.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/Point.h"
#include "../../lib/Rect.h"
#include "../../lib/int3.h"

#include "render/IScreenHandler.h"

class ObjectInstanceID;
class CGHeroInstance;
class CGObjectInstance;

class IImage;
class CAnimation;
class Canvas;
class MapRenderer;
class IMapRendererContext;
class MapViewModel;

/// Class responsible for rendering of entire map view
/// uses rendering parameters provided by owner class
class MapViewCache
{
	struct TileChecksum
	{
		int tileX = std::numeric_limits<int>::min();
		int tileY = std::numeric_limits<int>::min();
		std::array<uint8_t, 9> checksum{}; ///< 即 MapRenderer::TileChecksum

		bool operator==(const TileChecksum & other) const
		{
			return tileX == other.tileX && tileY == other.tileY && checksum == other.checksum;
		}
	};

	boost::multi_array<TileChecksum, 2> terrainChecksum;
	boost::multi_array<bool, 2> tilesUpToDate;

	/// Animation-step bookkeeping of update(): tiles dirtied this frame and the previous one,
	/// tiles redrawn so far, this frame's share, and whether the previous frame left some waiting
	int animatedTilesDirty = 0;
	int animatedTilesDirtyBefore = 0;
	int animatedTilesRedrawn = 0;
	int animatedTileRedrawBudget = 0;
	bool drainingAnimationBurst = false;

	Point cachedSize;
	Point cachedPosition;
	int cachedLevel;
	bool overlayWasVisible;

	std::shared_ptr<MapViewModel> model;

	/// Whether this cache may allocate GPU render targets
	bool useGpuLayer;

	/// Whether the canvases below are GPU backed. A colour scheme moves the whole client to the
	/// surface path, and a cache built for one path cannot be drawn onto the other.
	bool canvasesOnGpu = false;

	/// Whether the terrain cache was last built at native tile size, rather than the bounded,
	/// ready-scaled size used when that would exceed the driver's maximum texture size
	bool cachedAtNativeSize = false;

	/// Size the cache canvas was created for - at native tile size it follows the zoom level
	Point cachedCanvasDimensions;

	/// Set by update(), cleared by render(). Lets a caller that already filled the cache
	/// this frame skip doing it again, which would re-checksum every visible tile.
	bool updatedThisFrame = false;

	/// Tiles the cache was filled for, to detect a scroll between the update and the draw
	Rect updatedTilesRect;

	std::unique_ptr<Canvas> terrain;
	std::unique_ptr<Canvas> terrainTransition;
	std::unique_ptr<MapRenderer> mapRenderer;

	/// 图集：缓存存的是缩小过的图块时（缩放到图块小于 16 像素），图块先按原尺寸画进这里，再缩小拷进缓存。
	/// GPU 上一次放 atlasTilesPerSide² 块，一批只切两次渲染目标；逐块画进单格再拷，缩小视野时会掉到 10 FPS。
	/// 软件表面的缩放拷贝只能整张拷，所以那时图集只有一格。
	std::unique_ptr<Canvas> atlas;
	/// 32 × 32 格：缩到全图时一层几千个图块，每批多装些，切换渲染目标（每次都要新开渲染通道）的次数就少（2026-11-18 由 16 加大）
	static constexpr int atlasTilesPerSide = 32;
	int atlasCapacity = 1;

	/// 分层模式（2026-11-17，大地图水面特效、风场摇摆）。开启时 terrain 只存地面层，静止物件、摇摆物件、覆盖物、
	/// 水面遮罩、风场遮罩各存一张与它布局相同的画布，合成屏幕时由屏幕处理器的着色器一次叠好（见 presentMapLayers）。
	/// 只在着色器可用、缓存正好是 槽位数 × 图块尺寸、且不是灰度视图（拼图地图）时开启。
	bool wantLayers = false;
	bool layered = false;

	/// 已交给屏幕处理器的离岸距离图对应的地图层（地上、地下）；-1 表示还没给过
	int depthFieldLevel = -1;

	/// 分层时给屏幕处理器一张当前地图层的离岸距离图（海面的浅滩、近海、深海靠它分出来）
	void sendDepthField(const std::shared_ptr<IMapRendererContext> & context);

	/// 植被粒子（2026-11-17）：分层时给屏幕处理器一张当前地图层的植被场——每个图块落叶、飞花多少（按树种乘地形系数）、
	/// 萤火虫多少（按地形，靠近植物或水的地方多），着色器据此放粒子；同时记下每个图块栖鸟的多少，惊鸟时用
	void sendVegetationField(const std::shared_ptr<IMapRendererContext> & context);

	/// 雾与云海（2026-11-17）：分层时给屏幕处理器一张当前地图层的雾云场——每个图块生雾多少（山脚、林地、水边、沼泽浓）、
	/// 山腰绕云多少（山和火山周围），都向四周晕开几个图块，着色器据此让流动的雾和云海只在这些地方浓起来
	void sendAtmosphereField(const std::shared_ptr<IMapRendererContext> & context);

	/// 当前地图层每个图块栖鸟的多少（0~1，已乘地形系数），按行存放
	std::vector<float> birdRoosts;
	Point roostMapSize;

	/// 惊鸟：英雄每走一步由 MapViewController 记下（可能在网络线程上），渲染线程在 update() 里处理
	std::mutex heroStepsMutex;
	std::vector<int3> pendingHeroSteps;

	/// 最近飞起过鸟群的地方和时间：同一片林子一阵子内不再飞起
	std::vector<std::pair<int3, std::chrono::steady_clock::time_point>> recentFlocks;

	/// 下一次“没人惊动、林子里自己飞起一群鸟”的时间
	std::chrono::steady_clock::time_point nextAmbientFlock;
	std::mt19937 birdRandom;

	/// 处理英雄走过的格子和偶尔自己飞起的鸟群（只在分层时）
	void updateBirds(const std::shared_ptr<IMapRendererContext> & context);
	float roostAt(const int3 & tile) const;
	bool flockedRecently(const int3 & tile, std::chrono::steady_clock::time_point now) const;
	/// 让 roost 图块的树上飞起一群鸟，朝 (directionX, directionY) 飞走
	void launchFlock(const int3 & roost, float directionX, float directionY, std::chrono::steady_clock::time_point now);
	std::unique_ptr<Canvas> objectLayer;
	/// 物件层、摇摆层比界面倍数再细几倍（2026-12-16，摇摆层 2026-12-18）：屏幕上一个图块的像素多过界面倍数那档贴图时为 2（3 倍图的界面下即 6 倍，
	/// 用模组的 Sprites6x，没有的物件平滑拉大），否则为 1。其余各层不变：合成着色器按比例取样，层与层的像素数可以不同
	int objectDetail = 1;
	/// cards：物件四层是不是与地图视图同大的屏幕空间画布（立牌透视）
	int wantedObjectDetail(bool cards) const;
	/// 立牌透视时物件层、摇摆层按窗口实际显示的像素建（2026-12-27，见 IScreenHandler::createScreenPixelCanvas），
	/// 图仍按 objectDetail 取。窗口的像素数变了（拖窗口、换屏幕）要重建，所以记下建的时候窗口多大
	Point cardOutputSize;

	/// 立牌透视（2026-12-22）：开启时物件、摇摆、风场遮罩、起伏四层不再按图块缓存，每帧把一屏物件整件画成与地图视图同大的四张图（见 drawCards），
	/// 地面类的层照旧按图块缓存（范围按透视加宽）、合成时按反算的地面坐标取样
	bool cardMode = false;
	Point cardCanvasSize;
	/// 想要的俯仰：环境变量 VCMI_MAP_PARALLAX，没给为 0.2。实际用多少还看是否分层、图块多大（见 MapViewModel::getParallax）
	float parallaxTilt = 0.2f;
	/// 把一屏物件画进四张屏幕空间的物件层（只在 cardMode 时）
	void drawCards(const std::shared_ptr<IMapRendererContext> & context);

	/// 预读（2026-12-22）：按镜头这一阵挪动的速度，把约 0.6 秒后要露出来的那片格子里的物件交给后台先解码
	void prefetchAhead(const std::shared_ptr<IMapRendererContext> & context);
	struct PrefetchMotion
	{
		bool valid = false;
		int level = 0;
		float x = 0.0f; ///< 上一帧镜头（图块）
		float y = 0.0f;
		float velocityX = 0.0f; ///< 平滑后的速度（图块/秒）
		float velocityY = 0.0f;
		std::chrono::steady_clock::time_point time;
	} prefetchMotion;
	struct CardStats
	{
		int frames = 0;
		size_t cards = 0;
		double seconds = 0.0;
	} cardStats;
	struct FrameStats
	{
		int frames = 0;
		std::chrono::steady_clock::time_point since;
		/// 上一帧的时刻、这 5 秒里最慢的一帧、超过 33 毫秒（掉到 30 帧以下）的帧数
		std::chrono::steady_clock::time_point last;
		double worst = 0.0;
		int slow = 0;
	} frameStats;
	std::unique_ptr<Canvas> swayLayer;
	std::unique_ptr<Canvas> overlayLayer;
	std::unique_ptr<Canvas> waterMaskLayer;
	std::unique_ptr<Canvas> windMaskLayer;
	std::unique_ptr<Canvas> reliefLayer;
	std::unique_ptr<Canvas> splatLayer;
	/// 缩小图块时不画的四层（摇摆、风场遮罩、起伏、地形分布）是否已在这批画布上清过：画布新建后内容不定，清一次之后就一直是空的
	bool liteLayersCleared = false;

	/// 地表材质（2026-11-17）：分层时给屏幕处理器一张当前地图层的地形场（每个图块属于哪套地表材质），
	/// 以及模组提供的材质图集（只给一次）。合成着色器据此按世界坐标铺地表材质
	void sendTerrainField(const std::shared_ptr<IMapRendererContext> & context);
	bool terrainMaterialsSent = false;

	/// 留白勾水纹的河（2026-12-06）：分层时给屏幕处理器一张当前地图层的河道坐标场（沿每条河平滑后的中线，
	/// 每个纹素离中线多远、顺着河走了多远），以及模组提供的河带贴图（只给一次）。合成器据此把河带沿河铺开
	void sendRiverField(const std::shared_ptr<IMapRendererContext> & context);
	bool riverStripSent = false;
	float riverStripPeriod = 0.0f; ///< 河带贴图一周期多少图块（读 MapRiver.png 的宽高，见 sendRiverField）；没有河带为 0

	/// 英雄蹚水（2026-12-19）：交给合成器的河道坐标场在这里留一份（两层，编码同 IScreenHandler::setMapRiverField），
	/// 按英雄脚落的位置查是不是踩在河水里、水往哪流。level 是哪一层地图；texelsPerTile 为 0 表示这一层没有河
	struct RiverWaterField
	{
		std::array<std::vector<uint8_t>, 2> rgba;
		Point size;
		int texelsPerTile = 0;
		int level = -1;
	};
	RiverWaterField riverWater;
	/// 一点上的河水：water 为 0 不在水里、1 在河带的水面上（岸边过渡），flowX、flowY 是水流方向（单位向量；不在水里为 0）
	struct WaterHere
	{
		float water = 0.0f;
		float flowX = 0.0f;
		float flowY = 0.0f;
	};
	/// (x, y)（地图坐标，图块）处的河水
	WaterHere riverWaterAt(float x, float y, int level) const;

	/// 昼夜（2026-11-18）：把本方这一天的进度（见 IMapRendererContext::dayProgress）交给屏幕处理器推动太阳。
	/// 要查每个英雄的行动力上限，所以每 0.25 秒才算一次，太阳本身在合成器里平滑地走
	void sendDayProgress(const std::shared_ptr<IMapRendererContext> & context);
	std::chrono::steady_clock::time_point nextDayProgress;

	/// 物件带出的逐帧效果（2026-11-18 由局部光扩充）：每帧从可见窗口外加一圈（光能照进来的距离）里看得见的物件收集
	///   局部光：城镇灯笼、营火、灯塔、传送门和神殿的法光、熔岩装饰、英雄的火把；
	///   宝物闪光：宝箱、神器、资源、潘多拉魔盒、卷轴、漂流物；炊烟：城镇屋顶；
	///   英雄：走在沙地、雪地上踩出脚印（蹄印），草地上踩倒一溜草、踢起草屑（trackHero），走在沙、泥、雪、灰上扬尘，
	///   蹚过河水泛起涟漪、溅起水花；
	///   鼠标悬停的物件：单独画成一张小画布（updateHighlight）。
	/// 都交给屏幕处理器（setMapObjectEffects）。走地图缓存每个图块的物件表，物件拿走、英雄走动都跟得上
	void sendObjectEffects(const std::shared_ptr<IMapRendererContext> & context);
	MapObjectEffects objectEffects;
	/// 上一次收集的时刻（算英雄的速度用）
	std::chrono::steady_clock::time_point lastEffectsTime;

	/// 英雄怎么走（2026-12-18）：模组按英雄的地图动画给 config/mapGaits/<动画名>.json（"print": "shoe" 是步行，
	/// 可选 "stride"、"gauge"、"feet" 覆盖下面的值），没有这个文件的是原版骑马英雄，留一对对马蹄印
	struct HeroGait
	{
		MapFootprint::Shape shape = MapFootprint::Shape::HOOF;
		float stride = 0.42f; ///< 每走多远（图块）踩一个印：骑马是一对蹄印，步行是一只脚（左右交替）
		float gauge = 0.0f;   ///< 左右脚离走的那条线多远（图块）；一对蹄印自带左右，为 0
		float feet = 0.25f;   ///< 脚踩在英雄站的图块中心往下多远（图块）
	};
	/// 按地图动画名记下读过的步态（每个动画名只读一次文件）
	std::unordered_map<std::string, HeroGait> heroGaits;
	const HeroGait & gaitOf(const CGHeroInstance * hero);

	/// 英雄走过的路：上一帧在哪、离上一个印走了多远、下一脚是左是右，按物件编号记；
	/// 脚是不是在河水里（踩进水的那一下溅一大片）、站在水里不动多久了（隔一会儿泛一圈涟漪）
	struct HeroTrail
	{
		float x = 0.0f;
		float y = 0.0f;
		float since = 0.0f;
		int foot = 1;
		std::chrono::steady_clock::time_point seen;
		bool wet = false;
		float calm = 0.0f;
	};
	std::unordered_map<int, HeroTrail> heroTrails;
	/// 踩下的印：在哪一层、什么时候踩的（浓淡按时间算）
	struct Footprint
	{
		MapFootprint print;
		int level = 0;
		std::chrono::steady_clock::time_point made;
	};
	std::deque<Footprint> footprints;
	/// 最近一秒里落下的几脚（踢草屑用），编号一直往上加
	struct Footfall
	{
		MapFootfall fall;
		int level = 0;
		std::chrono::steady_clock::time_point made;
	};
	std::deque<Footfall> footfalls;
	uint32_t footfallSerial = 0;
	/// 英雄这一帧在 (x, y)（站的图块中心加上走路动画的偏移，地图坐标）：记下走过的路，按步幅踩印、扬尘
	void trackHero(const std::shared_ptr<IMapRendererContext> & context, const CGHeroInstance * hero, float x, float y, float dt, std::chrono::steady_clock::time_point now);
	/// 落下一脚（印的中点在 (x, y)）：看脚下是什么地，留印、踢草屑；在河水里泛涟漪、溅水
	void plantFoot(const std::shared_ptr<IMapRendererContext> & context, const HeroGait & gait, float x, float y, int level, float dirX, float dirY, int hero, std::chrono::steady_clock::time_point now);
	/// 河面上 (x, y) 处泛一圈涟漪，顺着 water 的流向漂
	void addRipple(float x, float y, int level, const WaterHere & water, MapFootprint::Ripple ripple, std::chrono::steady_clock::time_point now);
	/// 记下落下的一脚（粒子那边按它踢草屑、溅水）
	void addFootfall(float x, float y, int level, float dirX, float dirY, int hero, MapFootfall::Kind kind, std::chrono::steady_clock::time_point now);
	/// 蹚水声（2026-12-19）：模组 Sounds/ 里 MAPWADE0、MAPWADE1…（水里走的每一脚）、MAPSPLS0、MAPSPLS1…（踩进水的那一脚），
	/// 每种随机放一个、不连着放同一个；走的每一脚最密每 wadeSoundGap 秒一声；没有这些文件就不出声。
	/// 和行走的脚步声循环（HeroMovementController）叠着放
	void playWadeSound(MapFootfall::Kind kind, std::chrono::steady_clock::time_point now);
	/// 每种有几个文件（第一次放时查，-1 为还没查）、上一次放的是第几个
	std::array<int, 2> wadeSoundCount = {-1, -1};
	std::array<int, 2> wadeSoundLast = {-1, -1};
	std::chrono::steady_clock::time_point wadeSoundAt;
	uint32_t wadeSoundSeed = 0x9e3779b9u;
	/// 去掉淡完的印、过时的落脚，把当前地图层看得见的交给 objectEffects
	void collectFootprints(const Rect & tiles, std::chrono::steady_clock::time_point now);

	/// 鼠标悬停的物件（2026-11-18）：编号（-1 为没有）与描边颜色，由冒险地图界面在 GUI 线程上设置
	std::atomic<int> hoveredObject{-1};
	std::atomic<uint8_t> hoveredTone{0};
	/// 鼠标指着的、英雄走过去会开打的图块（2026-12-11），x、y、z 各占 12、12、8 位；-1 为没有
	std::atomic<int> hoveredBattleTile{-1};
	/// 悬停物件单独画成的画布（透明底，四周留 highlightMargin 像素给光晕），上一次画的是哪件、什么时候画的、什么时候移上去的
	std::unique_ptr<Canvas> highlightCanvas;
	Point highlightCanvasSize;
	int highlightDrawnObject = -1;
	std::chrono::steady_clock::time_point highlightDrawnAt;
	std::chrono::steady_clock::time_point highlightSince;
	/// 画布重画了几次（交给合成器，见 MapHighlight::revision）
	uint32_t highlightRevision = 0;
	/// 把悬停的物件画进 highlightCanvas，填好 objectEffects.highlight。guardian 是该提示警戒圈的野怪（可为空）：
	/// 鼠标指着它守的格子时描它；鼠标没指着别的东西、只是路线终点在它的警戒圈里时也描它
	void updateHighlight(const std::shared_ptr<IMapRendererContext> & context, const CGObjectInstance * guardian, std::chrono::steady_clock::time_point now);

	/// 野怪的警戒圈（2026-12-11）：鼠标指到、或当前英雄的路线终点落在会触发战斗的格子上时，返回会打起来的那只野怪，没有则为空。
	/// 只看本方回合、看得见的野怪
	const CGObjectInstance * findGuardian(const std::shared_ptr<IMapRendererContext> & context) const;
	/// 填好 objectEffects.guardZone：哪些格要在地上晕朱砂（走不进去的、迷雾里的、水陆不同的不算），并淡入淡出
	void updateGuardZone(const std::shared_ptr<IMapRendererContext> & context, const CGObjectInstance * guardian, float dt);
	int guardZoneObject = -1;
	int guardZoneLevel = 0;
	/// 去重：大物件占好几个图块，每个图块的物件表里都有它。litStamp[物件编号] 等于 litFrame 就是这一帧已经看过。
	/// 缩到全图时一帧要看几千个图块，线性查找去重要两毫秒（2026-11-18 实测），所以用按编号的标记
	std::vector<uint32_t> litStamp;
	uint32_t litFrame = 0;

	/// 水墨云海迷雾（2026-11-18；2026-11-20 起察看世界也算）：分层并且由合成器直接画到屏幕上时（不需要自己的图层），覆盖层不画原版的黑色迷雾，
	/// 改由合成器按云雾场画流动的云（见 MapRenderer::setCloudFog）。云雾场每个图块一个像素：
	///   R 云的浓度（在迷雾里为 1，揭开后慢慢降到 0，已按缓入缓出取好），G 正在散开的程度（散到一半最大，平时 0，着色器据此让云翻卷、往外推），
	///   B 在冒险法术射程外（原版画成纯黑，云也压暗）。
	/// 可见窗口里的图块每帧从校验值读迷雾状态（updateTile），窗口外的每帧轮着查几行（看不见那里，变了直接定格，不放动画）。
	/// 揭开的图块按离原先看得见的地方远近依次散开，云就像被从已探索的地方往外推开；重新被迷雾盖住时立即为 1，
	/// 否则那一瞬间完全盖住的图块地面是空的（只画覆盖层），会露出黑块
	std::vector<uint8_t> fogHidden;      ///< 0 看得见、1 在迷雾里、2 在迷雾里且在法术射程外
	std::vector<float> fogAmount;        ///< 云的浓度 0~1（未缓动）
	std::vector<float> fogDelay;         ///< 揭开后还要等多少秒才开始散
	std::vector<int> fogAnimating;       ///< 正在散开（或等着散开）的图块下标
	std::vector<int> fogRevealed;        ///< 这一帧刚揭开的图块下标，advanceFog() 里排好先后再放进 fogAnimating
	std::vector<uint8_t> fogRgba;        ///< 编码好的云雾场
	Point fogSize;
	int fogLevel = -1;
	int fogScanRow = 0;                  ///< 窗口外轮查到第几行
	bool fogDirty = false;               ///< 云雾场这一帧变了，要交给屏幕处理器
	std::chrono::steady_clock::time_point fogClock;
	/// 拍传送过渡的快照时用原版迷雾：快照是画进普通画布的，没有合成器画云
	bool forceOriginalFog = false;
	/// 这一帧的覆盖层是按云雾模式画的
	bool cloudFogActive = false;

	/// 换了地图层（或第一次）：整层查一遍迷雾，直接定格，不放动画
	void resetFogField(const std::shared_ptr<IMapRendererContext> & context);
	/// 可见窗口里的图块这一帧的迷雾状态（updateTile 从校验值读出）
	void noteFogState(const int3 & tile, uint8_t hidden);
	/// 窗口外每帧轮着查几行：别的英雄、盟友在别处揭开的地方，滚过去时不该再看到云散开
	void scanFogOffscreen(const std::shared_ptr<IMapRendererContext> & context);
	/// 推进散开的动画，云雾场变了就交给屏幕处理器
	void advanceFog();
	/// 按 fogAmount、fogHidden 重新编码一个图块
	void encodeFogTile(size_t index);

	/// Canvas of the given logical size, drawing onto a GPU render target when this view
	/// uses the GPU layer and onto a plain surface otherwise
	std::unique_ptr<Canvas> createCanvas(const Point & size, int detail = 1) const;

	/// Allocates the canvases on first use. Deferred out of the constructor because that
	/// runs on the network thread, where creating a texture would steal the GL context
	void ensureCanvases();

	std::shared_ptr<CAnimation> iconsStorage;

	/// 察看世界（含侦察类法术）的地图标记层（2026-11-20）：地图照常分层交给合成器（才有水墨迷雾），
	/// 城镇、英雄、矿等图标画进这张与地图视图同大的透明画布，合成完地图后盖上去。不在察看世界时释放
	std::unique_ptr<Canvas> decorationLayer;
	/// 把当前视野里图块的标记画到 target（target 与地图视图同大、左上角对齐）
	void drawImageOverlay(const std::shared_ptr<IMapRendererContext> & context, Canvas & target);
	/// 察看世界时重画标记层并返回它；不需要标记时释放它、返回空
	const Canvas * updateDecorationLayer(const std::shared_ptr<IMapRendererContext> & context);

	void updateTile(const std::shared_ptr<IMapRendererContext> & context, const int3 & coordinates);

	/// 本帧要重画的图块。先在 updateTile() 里收集，等所有图块判断完再批量画：
	/// 每换一张目标画布，gpu 渲染器就要结束并新开一个渲染通道，逐块轮流换画布会慢到个位数帧率。
	struct PendingTile
	{
		int3 coordinates;
		TileChecksum checksum;
		/// 分层模式下要重画的层，位掩码，第 n 位对应 MapTileLayer 值为 n 的层。
		/// 只有物件动画换帧时只重画物件层，缩到最小时满屏的树、旗子才不会每次都把四层全重画一遍
		uint8_t layers;
		/// 完全被迷雾盖住（算校验值时顺带得出）：分层时除了覆盖层（云雾模式下连覆盖层）都是空的
		bool fullyHidden;
	};
	std::vector<PendingTile> pendingTiles;

	/// 把 pendingTiles 画完再记下各图块的校验值：分层时按 地面、水面遮罩、物件、摇摆物件、风场遮罩、起伏层、地形分布、覆盖 一层一层画，
	/// 不分层时整块画进 terrain；缓存存缩小图块时经图集分批中转
	void drawPendingLayers(const std::shared_ptr<IMapRendererContext> & context);

	/// 把缓存中的一块区域画到 target 上；分层模式下依次叠上地面、物件、摇摆物件、覆盖物（没有水面、风场特效，
	/// 摇摆物件一律叠在静止物件之上，站在树前的英雄这时会被树盖住；只在文字覆盖、传送过渡这类短暂画面里用到）
	void drawCachedArea(Canvas & target, const Rect & cacheArea, const Point & position, const Point & size) const;

	/// Walks the visible window of the cache. Because tiles are stored wrapped around on both
	/// axes it falls into at most four bands, each contiguous in the cache and on screen.
	void forEachCachedBand(const std::function<void(const Rect & cacheArea, const Point & targetPosition, const Point & targetSize)> & visit) const;

	/// Copies the entire cached tile window onto the target in as few blits as possible. Used
	/// when every tile has to be repainted anyway, above all while the view is scrolling.
	void renderCachedTiles(Canvas & target);

	std::shared_ptr<IImage> getOverlayImageForTile(const std::shared_ptr<IMapRendererContext> & context, const int3 & coordinates);

public:
	/// useGpuLayer must match how the owning view presents itself: a view drawn into the
	/// software screen cannot read from a GPU-backed cache
	MapViewCache(const std::shared_ptr<MapViewModel> & model, bool useGpuLayer);
	~MapViewCache();

	/// invalidates cache of specified object
	void invalidate(const std::shared_ptr<IMapRendererContext> & context, const ObjectInstanceID & object);

	/// 英雄走到了 tile（看得见的一步）：只记下，下一帧在渲染线程上决定要不要惊起附近树林里的鸟。可在任何线程调用
	void noteHeroStep(const int3 & tile);

	/// 鼠标悬停在哪件物件上（-1 为没有），描边用什么颜色（2026-11-18）。下一帧画描边
	/// battleTile：鼠标指着的、英雄走过去会开打的图块，没有时为 (-1, -1, -1)
	void setHoveredObject(int objectID, MapHighlight::Tone tone, const int3 & battleTile);

	/// updates internal terrain cache according to provided time delta
	/// True when update() already ran this frame and the view still shows the same tiles. A scroll
	/// in between brings tiles into view whose cache slots were never filled for them.
	bool isUpdatedThisFrame() const;

	void update(const std::shared_ptr<IMapRendererContext> & context);

	/// renders updated terrain cache onto provided canvas
	void render(const std::shared_ptr<IMapRendererContext> & context, Canvas & target, bool fullRedraw);

	/// Hands the visible window of the cache to the screen handler, to be drawn onto the screen
	/// while the frame is composed rather than copied into a layer now. Only valid when nothing
	/// has to be drawn on top of the terrain - see needsOwnLayer(). targetArea is in screen pixels.
	/// 分层时察看世界的标记也在这里画好、随地图一起交出去（见 decorationLayer）
	void present(const std::shared_ptr<IMapRendererContext> & context, const Rect & targetArea);

	/// Whether this frame draws anything over the terrain, which needs a layer of its own
	bool needsOwnLayer(const std::shared_ptr<IMapRendererContext> & context) const;

	/// renders an entire map level at native tile size, without the hero path and debug overlays, into a PNG
	void exportMapLevel(const std::shared_ptr<IMapRendererContext> & context, int level, const boost::filesystem::path & path);

	/// creates snapshot of current view and stores it into internal canvas
	/// used for view transition, e.g. Dimension Door spell or teleporters (Subterra gates / Monolith)
	void createTransitionSnapshot(const std::shared_ptr<IMapRendererContext> & context);
};
