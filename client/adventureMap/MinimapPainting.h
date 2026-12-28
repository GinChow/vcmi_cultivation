/*
 * MinimapPainting.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "render/CanvasMesh.h"
#include "../../lib/Point.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/int3.h"

VCMI_LIB_NAMESPACE_BEGIN
class CMap;
class JsonNode;
VCMI_LIB_NAMESPACE_END

class Canvas;

/// 画轴小地图（2026-12-28，Claude Code，见 h3_art_design/minimap-parallax-2026-12-28/README.md）的画法部分：
/// 一幅画在绢上的青绿山水地图，地面按透视铺在画轴上，山、林、宗门是一块块立牌，和大地图的立牌透视（MapParallax）同一个意思。
/// 这里只管“画什么、画在哪”，不碰游戏状态；数据从 MinimapTerrain 来，所以大地图和选图预览可以共用。
///
/// 坐标：
///   地图归一到边长 size 格的正方形（不是正方形的地图居中，四周当没画），点写成 (x, y) 格；
///   画布单位：画轴前沿正中在 (0, 0)，y 向下；前沿的地图宽 frontWidth 个单位。最后由 MinimapView::unit 换成逻辑像素

/// 画法用到的贴图排布与尺寸，读自 config/widgets/minimapScroll.json（tools/export.py 生成）。贴图在模组里，没有这份文件时不启用
class MinimapScrollStyle
{
public:
	struct Sprite
	{
		float u0 = 0;
		float v0 = 0;
		float u1 = 0;
		float v1 = 0;
		int x = 0; ///< 在图集里的像素位置（投影取轮廓用）
		int y = 0;
		int w = 0;
		int h = 0;
		float width = 0;  ///< 立牌：本体宽几格（72 格的地图上）；旗、印：本体宽几个画布单位
		float body = 1;   ///< 本体占整张贴图宽的比例（其余是光晕）
		float foot = 1;   ///< 落脚点在贴图里的高度比例
		float axis = 0.5; ///< 落脚点在贴图里的横向比例
	};

	ImagePath scrollImage;
	ImagePath shadowImage;
	ImagePath silkImage;
	ImagePath materialImage;
	ImagePath cardsImage;

	std::array<std::pair<float, float>, 4> corners; ///< 画心四角（左上、右上、右下、左下）在画轴贴图里的位置（0~1）
	float marginSide = 0;   ///< 画心比地图多出来的边，占地图边长的比例
	float marginTop = 0;
	float marginBottom = 0;
	float scrollWidth = 0;  ///< 画轴贴图整宽合几个画布单位
	float scrollAspect = 1; ///< 贴图高 / 宽
	float scrollFront = 0;  ///< 前沿以下多少单位起是压在山前面的绫边

	int groundWidth = 0; ///< 地面贴图像素，含四周 padX、padY
	int groundHeight = 0;
	int padX = 0;
	int padY = 0;

	float tilt = 0;   ///< 俯仰，同 MapParallax::tilt
	float squash = 1; ///< 地面纵向压扁
	float nod = 0;    ///< 主视野往下看时俯仰多几分
	float sway = 0;   ///< 主视野左右挪时远处偏多少

	int cardsWidth = 0;
	int cardsHeight = 0;
	std::map<std::string, Sprite> sprites;

	/// 取图集里的一件，没有时返回空
	const Sprite * sprite(const std::string & name) const;
	/// 模组给了排布文件时返回，否则为空。只读一次
	static std::shared_ptr<const MinimapScrollStyle> get();
};

/// 从地图上抽出来的、小地图要用的东西（一层）
struct MinimapTerrain
{
	enum Material : uint8_t
	{
		GRASS, DIRT, SNOW, SAND, LAVA, SWAMP, ROUGH, SUBTERRA, WATER, ROCK,
		MATERIALS_COUNT,
		OUTSIDE = 255 ///< 正方形里不属于地图的格
	};

	enum Feature : uint8_t
	{
		ROAD = 1,
		RIVER = 2,
		LAKE = 4,
		MOUNTAIN = 8,
		TREE = 16
	};

	int size = 0;   ///< 正方形边长（格），即地图较长的一边
	int left = 0;   ///< 地图左上角在正方形里的位置
	int top = 0;
	int width = 0;
	int height = 0;
	int level = 0;
	bool underground = false;
	std::vector<uint8_t> material; ///< size×size
	std::vector<uint8_t> feature;
	std::vector<std::pair<float, float>> towns; ///< 宗门落脚点：立牌底边正中

	size_t index(int x, int y) const { return static_cast<size_t>(y) * size + x; }
	static MinimapTerrain read(const CMap & map, int level);
};

/// 这一刻从哪儿看：远沿随主视野左右偏一点，前沿钉住不动
class MinimapCamera
{
	float size;
	float tilt;
	float squash;
	float front; ///< 前沿的放大倍数
	float half;  ///< 放大倍数为 1 处，半张地图合几个画布单位
	float drift;

public:
	/// lookX、lookY：主视野正中在地图上的位置，-1~1
	MinimapCamera(const MinimapScrollStyle & style, int size, float frontWidth, float lookX, float lookY);

	/// 地图 y 处的放大倍数
	float scaleAt(float y) const;
	/// 地图 y 处一格合几个画布单位
	float tileAt(float y) const;
	/// 相对前沿的放大倍数差不多就是远近，旗、印的大小按它微调
	float nearness(float y) const;
	std::pair<float, float> toCanvas(float x, float y) const;
	std::pair<float, float> toMap(float canvasX, float canvasY) const;
};

/// 立着的一件：山、树、宗门
struct MinimapCard
{
	const MinimapScrollStyle::Sprite * sprite = nullptr;
	const MinimapScrollStyle::Sprite * haze = nullptr; ///< 同样大小的雾色剪影，越远叠得越重
	float x = 0;     ///< 落脚点（格）
	float y = 0;
	float width = 0; ///< 本体宽几格
	int cell = 0;    ///< 看这一格探没探过，决定画不画
	float shown = 0; ///< 0~1，刚揭开时慢慢显出来
	bool visible = false;
};

/// 画的时候的摆放：前沿正中在哪、一个画布单位合几个逻辑像素
struct MinimapView
{
	float x = 0;
	float y = 0;
	float unit = 1;
};

/// 一层地图的一幅画：地面贴图 + 立牌
class MinimapPainting : boost::noncopyable
{
	std::shared_ptr<const MinimapScrollStyle> style;
	MinimapTerrain terrain;
	std::vector<MinimapCard> cards;     ///< 山、林，按 y 排好
	std::vector<MinimapCard> townCards; ///< 宗门，外观会变（宗门升档），由 setTowns 换
	std::vector<MinimapCard> farHills;  ///< 没探索的地方的淡墨远山

	std::vector<float> base;      ///< 没盖迷雾、没投影的地面颜色，RGB 交错，(groundWidth-2padX)×(groundHeight-2padY)
	std::vector<float> fogNoise;  ///< 迷雾边的毛糙
	std::vector<float> shadow;    ///< 立牌投影
	std::vector<uint8_t> explored;
	float townScale; ///< 城挤得多的图上宗门收小，1 为原大
	std::unique_ptr<Canvas> ground;
	bool shadowDirty = true;
	bool groundDirty = true;
	bool hidden = false; ///< 整幅只剩白绢（热座换人时）

	void placeCards();
	void placeFarHills();
	void paintBase();
	void paintShadow();
	std::vector<uint32_t> paintGround();
	bool refreshVisibility(bool animated);

public:
	MinimapPainting(std::shared_ptr<const MinimapScrollStyle> style, MinimapTerrain terrain);
	~MinimapPainting();

	const MinimapTerrain & getTerrain() const { return terrain; }
	/// 正方形里的位置：地图格 → 本画的格
	std::pair<float, float> place(float mapX, float mapY) const;

	/// 整层重给：visible[y*size+x] 非 0 为探索过（正方形坐标）。animated：新露出来的立牌慢慢显出来
	void setExplored(std::vector<uint8_t> visible, bool animated);
	/// 只改几格（地图坐标）
	void setExplored(const std::vector<std::pair<int3, bool>> & tiles);
	bool isExplored(float x, float y) const;
	float getTownScale() const { return townScale; }
	/// 宗门立牌画多宽（图块）
	float townWidth(const MinimapScrollStyle::Sprite & sprite) const;
	void setHidden(bool on);

	struct Town
	{
		float x;
		float y;
		std::string sprite;
	};
	void setTowns(const std::vector<Town> & towns);

	/// 立牌显出来的动画
	void tick(uint32_t msPassed);

	/// 画地面和立牌（画轴的绫边另由 MinimapScroll 压上去）。shade：1 为原样，对手回合压暗
	void draw(Canvas & to, const MinimapCamera & camera, const MinimapView & view, float shade);
};

/// 画轴本体，以及贴在地图上的旗、印、视野框
class MinimapScroll
{
	std::shared_ptr<const MinimapScrollStyle> style;
	std::array<float, 9> imageToMap; ///< 画轴贴图位置 → 地图归一坐标的单应

	void drawPart(Canvas & to, const ImagePath & image, const MinimapCamera & camera, int size, const MinimapView & view, float shade, bool frontOnly) const;

public:
	explicit MinimapScroll(std::shared_ptr<const MinimapScrollStyle> style);

	/// 影子和整根画轴，先于地面画
	void drawBody(Canvas & to, const MinimapCamera & camera, int size, const MinimapView & view, float shade) const;
	/// 前沿的绫边和下面的卷筒、流苏，压在山前面
	void drawFront(Canvas & to, const MinimapCamera & camera, int size, const MinimapView & view, float shade) const;

	/// 贴一个旗或印：(x, y) 是落脚点（画布单位），scale 是大小倍数
	void addMark(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const std::string & name, float x, float y, float scale, const MinimapView & view, float shade) const;
	/// 视野框：四角按顺时针给（画布单位）
	void addFrame(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const std::array<std::pair<float, float>, 4> & corners, const MinimapView & view, float alpha) const;
	void drawMarks(Canvas & to, const std::vector<CanvasMeshVertex> & vertices, const std::vector<int> & indices) const;
};
