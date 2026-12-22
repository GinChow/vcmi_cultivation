/*
 * BattleFieldController.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/battle/BattleHexArray.h"
#include "../../lib/Point.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../gui/CIntObject.h"

class CStack;
class Rect;

class BattleHero;
class BattleScene;
class CAnimation;
class Canvas;
class IImage;
class BattleInterface;

/// Handles battlefield grid as well as rendering of background layer of battle interface
class BattleFieldController : public CIntObject
{
	BattleInterface & owner;

	/// 平面战场的底图。2.5D 场景用不着它，所以真要画时才读（见 backgroundImage）
	ImagePath backgroundPath;
	std::shared_ptr<IImage> background;
	const std::shared_ptr<IImage> & backgroundImage();
	std::shared_ptr<IImage> cellBorder;
	std::shared_ptr<IImage> cellActiveBorder;
	std::shared_ptr<IImage> cellUnitMovementHighlight;
	std::shared_ptr<IImage> cellUnitMaxMovementHighlight;
	std::shared_ptr<IImage> cellShade;
	std::shared_ptr<IImage> cellHitMask;
	std::shared_ptr<IImage> cellHoverShade;
	/// 2026-12-05 亮边格子（battleWindow2.json 的 theme.images 有对应键时才换）：
	/// 范围格底色、悬停格外沿的亮边、敌方可攻击格的红底与红边。没写的键保持模组图 / 原版图，敌方格不另画
	std::shared_ptr<IImage> cellRangeShade;
	std::shared_ptr<IImage> cellHoverBorder;
	std::shared_ptr<IImage> cellEnemyShade;
	std::shared_ptr<IImage> cellEnemyBorder;
	/// 2026-12-07 菜单“攻击”之后的出手范围、施法选目标时能施放的格子，各用一套底色和描边，不和移动范围同色
	/// （theme.images 的 hexAttack / hexAttackBorder、hexSpell / hexSpellBorder；没写时退回范围格那套）
	std::shared_ptr<IImage> cellAttackShade;
	std::shared_ptr<IImage> cellAttackBorder;
	std::shared_ptr<IImage> cellSpellShade;
	std::shared_ptr<IImage> cellReachShade; ///< 功法射程底色（英雄技能体系 P5，主题 hexReach）
	std::shared_ptr<IImage> cellReachBorder; ///< 功法射程描边（主题 hexReachBorder）
	std::shared_ptr<IImage> cellSpellBorder;
	/// 2026-12-19 笔墨格子（乙 外缘一笔）：范围类格子改按“边”画。theme.images 的 hex<种>Edges 给六个方向的外缘单边图
	/// （每个方向几种笔意，按格号挑），hex<种>Inner 给区域内部共用边的淡线（只用右、右下、左下三个方向，每条边只画一次）。
	/// 种 = Range（移动范围）、Attack（攻击范围）、Spell（施法格）、Reach（功法射程）；没写 Edges 时照旧每格画描边图
	struct RegionEdgeStyle
	{
		std::array<std::vector<std::shared_ptr<IImage>>, 6> outline; ///< 下标 = BattleHex::EDir（左上、右上、右、右下、左下、左）
		std::array<std::shared_ptr<IImage>, 6> inner;
		bool valid() const { return !outline[0].empty(); }
	};
	RegionEdgeStyle rangeEdges;
	RegionEdgeStyle attackEdges;
	RegionEdgeStyle spellEdges;
	RegionEdgeStyle reachEdges;
	/// 2026-12-20 指到单位时它这回合走得到的格（Threat 敌方 / Ally 己方）和再往外打得到的一圈（ThreatReach / AllyReach）
	/// 也按边画：theme.images 有 hexThreatEdges 等键时，移动范围铺一层薄底色（hexThreat / hexAlly）、外缘一笔 + 内部淡线，
	/// 攻击范围铺更淡的底色（hexThreatReach / hexAllyReach）、只勾外缘；没写时照旧每格铺 UnitMovementHighlight
	RegionEdgeStyle threatEdges;
	RegionEdgeStyle threatReachEdges;
	RegionEdgeStyle allyEdges;
	RegionEdgeStyle allyReachEdges;
	std::shared_ptr<IImage> cellThreatShade;
	std::shared_ptr<IImage> cellThreatReachShade;
	std::shared_ptr<IImage> cellAllyShade;
	std::shared_ptr<IImage> cellAllyReachShade;
	std::shared_ptr<CAnimation> rangedFullDamageLimitImages;
	std::shared_ptr<CAnimation> shootingRangeLimitImages;

	/// Canvas that contains background, hex grid (if enabled), absolute obstacles and movement range of active stack
	std::unique_ptr<Canvas> backgroundWithHexes;

	/// Whether backgroundWithHexes was built as a GPU render target; compared against usesGpuLayer()
	/// on each rebuild since a colour-scheme change can flip GPU rendering mid-battle
	bool backgroundOnGpu = false;

	/// 整案模式在矮屏上（屏高不到 640）战场顶边伸出屏幕：Canvas 子画布会被裁进屏幕、原点跟着挪，整片战场就往下错开。
	/// 这时战场先画进与战场同大的离屏画布，再整张贴到屏幕上（离屏画布也要在界面线程建）
	std::unique_ptr<Canvas> fieldCanvas;
	bool fieldCanvasOnGpu = false;

	/// 2.5D 战场（2026-12-21）：有场景时战场控件铺满屏幕，画面过场景的相机，见 BattleScene
	std::unique_ptr<BattleScene> scene;
	/// 有场景时的整套画法：远景、地面、格子、影子、立牌、弹道，最后过光影贴到 target
	void renderScene(Canvas & target);
	/// 战场露在屏幕外（pos 有负坐标）时走离屏画布
	bool needsFieldCanvas() const;
	/// 把战场画到 target（屏幕层或 GPU 战场层，屏幕坐标），按需绕道离屏画布
	void renderFieldTo(Canvas & target);

	/// Allocates backgroundWithHexes on first use, or recreates it if the GPU/software mode changed.
	/// Deferred out of the constructor, which runs on the network thread where creating a render
	/// target would steal the GL context
	void ensureBackgroundCanvas();

	/// True while the battlefield draws into the GPU layer rather than the screen surface
	bool usesGpuLayer() const;

	/// Set when the background is stale; the rebuild itself must happen at paint time
	bool backgroundNeedsRebuild = true;

	void rebuildBackgroundWithHexes();

	/// direction which will be used to perform attack with current cursor position
	Point currentAttackOriginPoint;

	/// hex currently under mouse hover
	BattleHex hoveredHex;

	/// hexes to which the currently active stack can move (for double-wide units only the head is considered)
	BattleHexArray availableHexes;
	/// 当前单位出手时能站的格子；两步回合里走过一段以后只剩脚下（availableHexes 则是改走范围）
	BattleHexArray attackFromHexes;

	/// hexes that when in front of a unit cause it's amount box to move back
	std::array<bool, GameConstants::BFIELD_SIZE> stackCountOutsideHexes;

	void showHighlightedHex(Canvas & to, std::shared_ptr<IImage> highlight, const BattleHex & hex, bool darkBorder);
	/// 读 theme.images 的 hex<kind>Edges / hex<kind>Inner；六个方向缺任何一个就返回空样式（退回每格描边）
	static RegionEdgeStyle loadRegionEdges(const std::string & kind);
	/// 给一片格子按边勾线：邻格不在 region 里的边画外缘单边图（邻格在 skip 里的跳过，由那边自己的描边画），
	/// 邻格也在 region 里的共用边由左边、上面那格画内部淡线。withInner = false 不画内部淡线；
	/// closeAtFieldEdge = false 时战场边上（邻格出界或是两侧不能站的列）不勾，用于射程边界这种“线”而不是“片”
	void drawRegionEdges(Canvas & canvas, const BattleHexArray & region, const BattleHexArray & skip, const RegionEdgeStyle & style,
		bool withInner = true, bool closeAtFieldEdge = true);
	/// 指到的单位这回合打得到、但走不到的格：从它能站的每一格（含原地）按攻击形状够得着的格，远程有射程限制时再加射程内的格；
	/// 远程没有射程限制（全场都打得到）时返回空，不画这一圈
	BattleHexArray getAttackReachForHoveredStack(const CStack * stack, const BattleHexArray & movementRange);

	BattleHexArray getHighlightedHexesForActiveStack();
	BattleHexArray getMovementRangeForHoveredStack();
	BattleHexArray getHighlightedHexesForSpellRange();
	BattleHexArray getHighlightedHexesForMovementTarget();

	// Range limit highlight helpers

	/// get all hexes within a certain distance of given hex
	BattleHexArray getRangeHexes(const BattleHex & sourceHex, uint8_t distance) const;

	/// get only hexes at the limit of a range
	BattleHexArray getRangeLimitHexes(const BattleHex & hoveredHex, const BattleHexArray & hexRange, uint8_t distanceToLimit) const;

	/// calculate if a hex is in range limit and return its index in range
	bool isHexInRangeLimit(const BattleHex & hex, const BattleHexArray & rangeLimitHexes, int * hexIndexInRangeLimit) const;

	/// get an array that has for each hex in range, an array with all directions where an outside neighbour hex exists
	std::vector<std::vector<BattleHex::EDir>> getOutsideNeighbourDirectionsForLimitHexes(const BattleHexArray & rangeHexes, const BattleHexArray & rangeLimitHexes) const;

	/// calculates what image to use as range limit, depending on the direction of neighbours
	/// a mask is used internally to mark the directions of all neighbours
	/// based on this mask the corresponding image is selected
	std::vector<std::shared_ptr<IImage>> calculateRangeLimitHighlightImages(std::vector<std::vector<BattleHex::EDir>> hexesNeighbourDirections, std::shared_ptr<CAnimation> limitImages);

	/// calculates all hexes for a range limit and what images to be shown as highlight for each of the hexes
	void calculateRangeLimitAndHighlightImages(uint8_t distance, std::shared_ptr<CAnimation> rangeLimitImages, BattleHexArray & rangeLimitHexes, std::vector<std::shared_ptr<IImage>> & rangeLimitHexesHighlights);

	void showBackground(Canvas & canvas);
	void showBackgroundImage(Canvas & canvas);
	void showBackgroundImageWithHexes(Canvas & canvas);
	void showHighlightedHexes(Canvas & canvas);
	void updateAccessibleHexes();

	BattleHex getHexAtPosition(Point hoverPosition);

	/// Checks whether selected pixel is transparent, uses local coordinates of a hex
	bool isPixelInHex(Point const & position);
	size_t selectBattleCursor(const BattleHex & myNumber);

	void gesture(bool on, const Point & initialPosition, const Point & finalPosition) override;
	void gesturePanning(const Point & initialPosition, const Point & currentPosition, const Point & lastUpdateDistance) override;
	void mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance) override;
	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;
	void activate() override;
	void deactivate() override;

	void showAll(Canvas & to) override;
	void show(Canvas & to) override;
	void tick(uint32_t msPassed) override;

	bool receiveEvent(const Point & position, int eventType) const override;

public:
	/// 把格子的笔墨图一次读好并留在内存里
	static void keepRegionEdges();
	/// sceneComing：随后会换上 2.5D 场景，平面底图先不读
	BattleFieldController(BattleInterface & owner, bool sceneComing);
	~BattleFieldController();

	/// 这块战场配了 2.5D 场景就启用（见 BattleScene::create），战场控件改成铺满 area；没配时返回 false，照旧画平面战场
	bool enableScene(const ImagePath & battlefield, const Rect & area);
	/// 启用中的 2.5D 场景；平面战场返回空
	const BattleScene * getScene() const { return scene.get(); }
	/// 平面坐标里地面上的一点落在战场画面哪里；没有场景时原样返回
	Point onGround(const Point & flat) const;
	/// 站在第 footY 行的人身上的一点落在战场画面哪里；没有场景时原样返回
	Point onUnit(const Point & flat, int footY) const;

	void createHeroes();

	void redrawBackgroundWithHexes();
	/// origin：战场左上角在 canvas 里的位置（直接画到屏幕时是 pos 加震屏偏移，画进离屏画布时是 0,0）
	void renderBattlefield(Canvas & canvas, const Point & origin);

	/// Returns position of hex relative to owner (BattleInterface)
	Rect hexPositionLocal(const BattleHex & hex) const;

	/// Returns position of hex relative to game window
	Rect hexPositionAbsolute(const BattleHex & hex) const;

	/// Returns ID of currently hovered hex or BattleHex::INVALID if none
	BattleHex getHoveredHex();

	/// Returns the currently hovered stack
	const CStack* getHoveredStack();

	/// Returns the stack hovered in the battle queue, or nullptr if none is hovered there
	const CStack* getQueueHoveredStack() const;

	/// returns true if stack should render its stack count image in default position - outside own hex
	bool stackCountOutsideHex(const BattleHex & number) const;

	BattleHex::EDir selectAttackDirection(const BattleHex & myNumber) const;

	/// starts screen shake effect (used by earthquake spell)
	void startShakeAnimation();

	/// 整案模式（2026-12-04）：换掉战场底图（宽幅底图合成时配过色的那一块，和四周接得上）
	void replaceBackground(const ImagePath & image);

	/// 整案模式：画完战场背景（格子、障碍、范围）后、画单位前调用；fieldCanvas 以战场左上角为原点（随震屏移动）。
	/// 卷轴战报用它把画心底下换成去色暖褐（宣纸透光）
	std::function<void(Canvas & fieldCanvas)> backgroundOverlay;
	/// 整案模式：战场整层画完后调用，canvas 是屏幕坐标。GPU 合成时 canvas 是战场层、不裁（卷轴整个画在这层上，
	/// 半透明的纸画在屏幕层的洞里颜色会乘两遍 alpha）；软件渲染时 canvas 是屏幕、裁到战场（战场外的部分卷轴自己画）
	std::function<void(Canvas & canvas)> fieldOverlay;
	/// 整案模式：GPU 合成时屏幕层挖洞的范围（空就是战场本身）。
	/// 屏幕层按直通 alpha 叠在战场层上，洞边经非整数缩放取样成半透明后颜色被乘两遍，战场两侧会各有一条暗线；
	/// 所以整案模式把宽幅底图、卷轴战报都画进战场层，洞挖到书案上沿，战场边上就没有洞边了
	Rect layerHole;
	/// 整案模式（GPU）：画战场之前在战场层上先画的东西（宽幅底图、卷轴画心下的去色暖褐）；layer 是战场层，屏幕坐标
	std::function<void(Canvas & layer)> layerUnderlay;
	/// 整案模式：战场上被界面件（卷轴、出手顺序、探出案沿的头像）盖住的点，点击和悬停不落到格子上
	std::function<bool(const Point & position)> coveredAt;
	/// 每帧被战场抹掉重画的屏幕范围：GPU 合成时是屏幕层的洞（整案模式挖到书案上沿、铺满屏宽），软件渲染时是战场本身。
	/// 压在这里面的界面件每帧要自己整个重画，不然画一次就被抹掉
	Rect erasedEachFrame() const;

private:
	void updateShake();

	/// current shake offset and animation progress
	Point shakeOffset;
	int shakeFrameCounter = 0;
	int shakeFrameTotal = 0;
};
