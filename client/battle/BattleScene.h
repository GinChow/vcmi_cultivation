/*
 * BattleScene.h, part of VCMI engine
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
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/json/JsonNode.h"
#include "render/CanvasMesh.h"

class BattleRenderer;
class Canvas;
class IImage;

/// 2.5D 战场（2026-12-21，battle-scene-25d）：格子逻辑仍用原来那张平面战场的像素坐标（下称“平面坐标”，
/// 与 BattleFieldController::hexPositionLocal 同一套），画的时候才过一架固定的针孔相机：
/// 地面、格子按透视铺，兵种、障碍物、树石是立在地面上的牌子，按脚下那一行的远近缩放；鼠标落点反算回平面坐标再查格子。
///
/// 配置在 config/battleScenes.json，键是战场底图名（与 battleWindow2.json 的 desk.wide 相同）；没写的战场照旧用平面画法。
class BattleScene
{
public:
	/// 这块战场（或宗门）有没有配场景
	static bool exists(const ImagePath & battlefield);
	/// 开战前把这块战场（或宗门）和这一场的障碍物要用的图都读好；随后 create 同一块战场就不用再读。哪个线程都行
	static void prepare(const ImagePath & battlefield, const std::vector<std::string> & obstacleImages);
	/// 有配置、后端画得了网格时返回场景，否则返回空
	static std::unique_ptr<BattleScene> create(const ImagePath & battlefield, const Point & screenSize);

	~BattleScene();

	/// 平面坐标 → 屏幕（逻辑像素）
	Point toScreen(const Point & flat) const;

	/// 人数牌挂在屏幕哪里：纵列在透视下斜着排，前一排的人会压住后一排的牌，所以越靠两边越往场中间让（camera.badgeLean）
	Point badgeAnchor(const Point & flat) const;
	/// 屏幕 → 平面坐标。落在地平线以上的点返回战场外很远的位置
	Point toFlat(const Point & screen) const;
	/// 平面坐标里一块矩形投到屏幕上的外接框
	Rect toScreen(const Rect & flat) const;

	/// 脚踩在平面第 footY 行的立牌：把按平面坐标画的图变到屏幕上
	CanvasImageTransform billboard(float footY) const;
	/// 立牌上的一点（弹道起止点等）落在屏幕哪里
	Point onBillboard(const Point & flat, float footY) const;
	/// 同一块立牌投在地面上的影子（画进半尺寸的影子画布）
	CanvasImageTransform shadow(float footY) const;

	/// 根部立在平面 (x, y) 的一张图（底边中点对到根部）：本体、投在地上的影子（画进半尺寸的影子画布）
	CanvasImageTransform standing(const Point & size, float x, float y, float scale) const;
	CanvasImageTransform standShadow(const Point & size, float x, float y, float scale) const;
	float width() const { return static_cast<float>(screen.x); }
	/// 攻城场景里护山大阵的配置，没有就是空
	const JsonNode & siegeConfig() const { return siege; }

	/// 平躺在地上的障碍物（水洼、碎石）画进地面层，其余当立牌
	bool liesOnGround(const std::string & obstacleImage) const;
	/// 整张贴在固定位置的障碍物默认平躺（折弯的长条），写在 standingObstacles 里的大件（叠石、巨草）立起来
	bool standsTall(const std::string & obstacleImage) const;

	/// 会动的障碍物（火、水、岩浆、祥云、草）：有没有 config/battleObstacles/<图名>.json，头一次问到时读进来
	bool hasMotion(const std::string & obstacleImage) const;
	/// 画一件会动的障碍物：to 把图上的逻辑像素变到画布上；at 是它在平面上的列，同样两件错开着动、阵风也按它先后吹到
	void paintMotion(Canvas & canvas, const std::string & obstacleImage, const CanvasImageTransform & to, float at, uint8_t alpha) const;
	/// 它投在地上的影子：只有本体，火和水不投影
	void paintMotionShadow(Canvas & canvas, const std::string & obstacleImage, const CanvasImageTransform & to, float at) const;

	/// 震屏时整个画面的偏移
	void setShake(const Point & offset) { shake = offset; }
	void tick(uint32_t msPassed);

	/// 每帧的画布：格子、贴地的东西按平面坐标画进 groundCanvas；影子画进 shadowCanvas；其余画进 sceneCanvas（屏幕坐标）
	Canvas & groundCanvas();
	Canvas & shadowCanvas();
	Canvas & sceneCanvas();

	void paintBackdrop();      ///< 天空远山
	void paintGround();        ///< 地面（攻城时大阵的弧顶画在它和远景之间）
	void paintGroundOverlay(); ///< 把 groundCanvas 按透视铺到地面上
	void paintContact(const Point & flat, float width); ///< 脚下一团淡墨（接触阴影），画进 groundCanvas
	void paintShadows();       ///< 景物的影子也画进 shadowCanvas，再整张压到地面上
	void collectProps(BattleRenderer & renderer); ///< 场上的树石，和兵种一起按行排
	void present(Canvas & target); ///< 过光影着色器贴到战场层

private:
	/// 随风弯：根不动，越往上弯得越多。幅度都是图上的逻辑像素
	struct Wind
	{
		float amplitude = 0; ///< 梢头左右走多少
		float bob = 0;       ///< 两侧枝头上下点多少
		float stem = 0;      ///< 从根往上这一截（占高）不动
		float rate = 1;      ///< 摆得多快（弧度每秒）：大树慢、草快
		float ripple = 0;    ///< 从左到右差多少相位：草丛的叶子前后错开，树是 0，整棵一起动
		float phase = 0;
	};
	/// 远景层里画在一起的一棵树：只有树冠那一圈跟着弯，外面的山石、坡地不动
	struct Tree
	{
		Wind wind;
		float x = 0; ///< 根在哪一列（算阵风吹到的先后）
		struct Pull
		{
			int vertex;
			float lean; ///< 左右弯的份量
			float bob;  ///< 上下点的份量，左侧为负、右侧为正
		};
		std::vector<Pull> pulls;
	};
	/// 会流动、会明暗的一小片（烟柱、岩浆、水、岩缝的光）：原画抠下来的小图，按网格推着走。
	/// 同一片画两遍、错开半轮、此消彼长，推到头就悄悄换回来，所以一直在流又看不到跳。
	/// 数据由 battle-scene-25d-2026-12-21/tools/flows.py 生成，公式与那边的 advance、beat 逐条对应
	struct Flow
	{
		struct Node
		{
			float x, y;   ///< 静止时在小图上的位置（逻辑像素）
			float pushX;  ///< 一轮里被推多远
			float pushY;
			float late;   ///< 比别处晚几成，免得整片一起换
			float along;  ///< 沿流向走了多远，亮波顺着它走
			float heat;   ///< 明暗的份量
		};
		float period = 4; ///< 一轮几秒
		float glow = 0;   ///< 明暗幅度
		float pitch = 60; ///< 一道亮波多长
		float speed = 0;  ///< 亮波每秒走多远
		std::vector<Node> nodes;
	};
	/// 会弯、会涌的一片（火苗、祥云、草、破布）：图只画一遍，格点各自绕着原位走，所以线条不会重影。
	/// 数据由 battle-obstacles-inkcolor-2026-12-20/tools/anim.py 生成，公式与那边的 swell 逐条对应
	struct Swell
	{
		struct Node
		{
			float x, y;  ///< 静止时在图上的位置（逻辑像素）
			float lean;  ///< 被风推着左右走多少（草、布）
			float swayX; ///< 自己左右、上下涌多少（火、云）
			float swayY;
			float late;  ///< 比根部晚多少（弧度）：越往火梢越晚，波就往上走
			float heat;  ///< 明暗的份量
		};
		float rate = 1; ///< 涌得多快（弧度每秒）
		float glow = 0; ///< 明暗幅度
		Wind wind;      ///< 只用 rate：草摆得多快
		std::vector<Node> nodes;
	};
	/// 逐张画好的一片（火焰）：所有张排在一张大图里，到点换下一张。火的形状每刻都不同，推网格做不出来。
	/// 数据由 battle-obstacles-inkcolor-2026-12-20/tools/firevideo.py、anim.py 生成
	struct Frames
	{
		int count = 0;   ///< 一轮几张
		int columns = 1; ///< 大图一行几张
		float rate = 12; ///< 每秒换几张
		Point cell;      ///< 一张占多大（大图像素），四周各含 1 像素空边，免得和邻张串色
		Point sheet;     ///< 大图多大
	};
	/// 远景的一层：屏幕坐标。山石不动；云雾用 drift 飘；画着树的层用 trees 弯树冠；烟、岩浆这种小片用 flow
	struct Layer
	{
		std::shared_ptr<IImage> image;
		ImagePath texture; ///< 有 trees、flow 或 swell 时按网格画的大图
		Point size;        ///< 图有多大（逻辑像素）
		float x = 0;
		float y = 0;
		float drift = 0;   ///< 每秒往右飘多少（云雾），飘出屏幕从另一边回来
		uint8_t alpha = 255;
		std::vector<Tree> trees;
		Flow flow;
		Swell swell;
		Frames frames;
		std::vector<CanvasMeshVertex> vertices; ///< 静止时的网格，图上的逻辑像素
		std::vector<int> indices;
	};
	/// 立在场外地面上的景物：x、y 是根部的平面坐标
	struct Prop
	{
		std::shared_ptr<IImage> image;
		ImagePath texture; ///< 会随风弯的才有：按网格画的大图
		ImagePath ember;   ///< 石缝里的红光：和本体一样大、只留发光处的图，盖在本体上慢慢明暗
		float emberGlow = 0;
		Wind wind;
		float x = 0;
		float y = 0;
		float scale = 1;
		bool shadow = true;
		uint8_t alpha = 255;
	};

	BattleScene(const JsonNode & config, const Point & screenSize);

	/// 多线程把这块战场的图都读好，并留在内存里，换别的战场时才放：同一种地形接着打不用重读
	static std::set<ImagePath> preload(const JsonNode & config, const std::set<ImagePath> & extraMeshes);

	/// 平面第 y 行：屏幕行与缩放倍数
	void row(float y, float & screenY, float & factor) const;
	/// 平面坐标里的一块矩形按透视铺开的网格；贴图坐标铺满 0~1（逐格仿射，分得够细就看不出折）。
	/// 最靠后的 fade 个平面像素渐渐透出后面的远景
	void buildMesh(const Rect & area, float fade, std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices) const;

	static Wind readWind(const JsonNode & config, float phase);
	void readTrees(const JsonNode & config, Layer & layer) const;
	void readFlow(const JsonNode & config, Layer & layer) const;
	void readSwell(const JsonNode & config, Layer & layer) const;
	void readFrames(const JsonNode & config, Layer & layer) const;
	/// 会动的障碍物的各片，头一片是本体；没有配置的也记下一条空的，免得每帧去找文件
	const std::vector<Layer> & motion(const std::string & obstacleImage) const;
	/// 屏幕第 x 列此刻的风力 0~1：一阵一阵从左往右吹过去
	float gust(float x) const;
	/// 梢头此刻偏到哪（约 -0.6~1.1，顺风为正）
	float lean(const Wind & wind, float x, float along) const;
	/// 弯好的景物网格（顶点已套上 to）；shade 为 0 就是影子的黑色剪影
	std::vector<CanvasMeshVertex> bend(const Prop & prop, const CanvasImageTransform & to, float shade) const;
	void paintLayer(Canvas & canvas, const Layer & layer) const;
	/// to 把小图上的逻辑像素变到画布上；at 见 paintMotion
	void paintFlow(Canvas & canvas, const Layer & layer, const CanvasImageTransform & to, const Point & offset, float at, uint8_t alpha) const;
	void paintSwell(Canvas & canvas, const Layer & layer, const CanvasImageTransform & to, float at, float shade, uint8_t alpha) const;
	void paintFrames(Canvas & canvas, const Layer & layer, const CanvasImageTransform & to, float at, uint8_t alpha) const;

	Point screen;
	Point shake;
	float seconds = 0;

	// 相机：俯角的正弦余弦、到战场中心的距离、中心那行的倍数与屏幕行
	float sine = 0;
	float cosine = 1;
	float distance = 1;
	float zoom = 1;
	float centerRow = 0;
	float badgeLean = 0;
	float centerColumn = 0; ///< 战场中线在屏幕哪一列（两边界面宽窄不同，可以略偏）

	float shadowRight = 0.9f; ///< 影子方向：每 1 高度往右、往远处各走多少
	float shadowAway = 0.4f;
	float shadowAlpha = 0.35f;
	float backdropScale = 1; ///< 远景按 1067×600 的屏幕配的，别的分辨率等比放大、后缘对齐
	std::shared_ptr<IImage> contact;

	std::set<ImagePath> meshImages; ///< 按网格画的大图，离场也留着
	ImagePath groundImage;
	Rect groundArea;
	std::vector<Layer> layers;
	std::vector<Prop> props;
	std::vector<std::string> flatObstacles;
	std::vector<std::string> standingObstacles;
	mutable std::map<std::string, std::vector<Layer>> motions;
	CanvasSceneLight light;
	JsonNode siege;

	std::unique_ptr<Canvas> ground;
	std::unique_ptr<Canvas> shadows;
	std::unique_ptr<Canvas> scene;
	std::vector<CanvasMeshVertex> groundVertices;
	std::vector<int> groundIndices;
	std::vector<CanvasMeshVertex> overlayVertices;
	std::vector<int> overlayIndices;
	std::vector<int> bendIndices; ///< bend 的网格，每件景物都一样
};
