/*
 * CInfoBar.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/WidgetLayout.h"
#include "CConfigHandler.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/networkPacks/Component.h"

class CGHeroInstance;
class CGTownInstance;
struct Component;
class PlayerColor;

class CAnimImage;
class CShowableAnim;
class CComponent;
class CComponentBox;
class CHeroTooltip;
class CInteractableHeroTooltip;
class CTownTooltip;
class CInteractableTownTooltip;
class CLabel;
class CMultiLineLabel;
class LRClickableArea;
class InkTurnBanner;

/// 大地图信息栏布局：大地图布局 JSON 里 adventureInfobar 控件的 "layout"（纯客户端显示）。
/// 缺的项一律取原版写死的值（按 192×192 原版信息栏），所以不写 "layout" 时与原版逐像素一致。
/// 坐标都相对内容原点（信息栏左上角 + offset）。完整键名见 fromJson 的注释。
struct InfoBarLayout
{
	/// 各状态的底图："backgrounds": {"empty"|"hero"|"town"|"date"|"enemyTurn"|"gameStatus"|"components":
	/// "图片路径" 或 {"image", "x", "y"} 或 false（不要底图）}
	struct Background
	{
		ImagePath image;  ///< 为空时不画底图
		Point position;
	};

	/// 一排图标：{"x", "y", "step"}，step 写整数是横向间距，写 {"x","y"} 是逐个偏移
	struct IconRow
	{
		std::optional<int> x;          ///< 为空时按各处原版算法（如旗帜接在标签右边 4 像素）
		int y = 0;
		std::optional<Point> step;     ///< 为空时按各处原版算法（如旗帜按图宽紧挨）
	};

	Point offset;                      ///< 内容相对信息栏左上角的偏移，原版 (8,12)
	/// 只在有事要报时露面（新一天、敌方回合、拾取提示）：选中英雄/城镇与王国概况时不画、不接事件。
	/// 水墨武侠大地图用：英雄与城镇由修士卡、麾下栏显示（"transient": true）
	bool transient = false;

	Background emptyBackground;        ///< 原版无
	Background heroBackground;         ///< 原版 ADSTATHR
	Background townBackground;         ///< 原版 ADSTATCS
	Background dateBackground;         ///< 原版无（新一天动画铺满）
	Background enemyTurnBackground;    ///< 原版 ADSTATNX
	Background gameStatusBackground;   ///< 原版 ADSTATIN
	Background componentsBackground;   ///< 原版 ADSTATOT 画在 (1,0)

	/// 英雄、城镇简介：同一份 "hero" / "town" 读两遍，没写的项各按普通版、拖兵版的原版值
	HeroTooltipLayout hero;
	HeroTooltipLayout heroInteractive;
	TownTooltipLayout town;
	TownTooltipLayout townInteractive;

	std::optional<Point> dateAnimation;      ///< 新一天/新一周动画，原版 (1,0)；"animation": false 时为空（不画）
	WidgetLayout::TextStyle dateLabel;       ///< 原版 (95,31) medium 白 居中

	Point enemyBanner;                       ///< CREST58 旗，原版 (20,51)
	Point enemyHourglass;                    ///< HOURGLAS 沙漏，原版 (99,51)
	Point enemySand;                         ///< HOURSAND 沙，原版 (99,51)

	WidgetLayout::TextStyle allyLabel;       ///< 原版 (10,106) small 白 左上对齐
	WidgetLayout::TextStyle enemyLabel;      ///< 原版 (10,136) small 白 左上对齐
	IconRow allyFlags;                       ///< ITGFLAGS，原版 x = 标签右缘 + 4，y 102，按旗宽紧挨
	IconRow enemyFlags;                      ///< 原版 x = 标签右缘 + 4，y 132，按旗宽紧挨
	IconRow halls;                           ///< itmtl 四级大厅图标，原版 (6,11) 间距 42
	WidgetLayout::TextStyle hallCounts;      ///< 各级大厅数量，原版 (26,64) small 白 居中，间距跟大厅图标
	Point hallCountStep;                     ///< 原版 (42,0)

	Rect componentsArea;                     ///< 拾取提示的内容框，原版 (4,4,168,160)；有说明文字时图标排在文字下方
	std::optional<Rect> componentsText;      ///< 写了时说明文字单独放这个框（竖直居中），图标占满 componentsArea
	ColorRGBA componentsTextColor;           ///< 原版白
	std::string componentsNameTint;          ///< 说明文字里英雄名、资源名、境界名用哪套颜色（见 NameTint），原版不另上色

	static std::shared_ptr<const InfoBarLayout> fromJson(const JsonNode & config);
};

/// Info box which shows next week/day information, hold the current date
class CInfoBar : public CIntObject
{
private:
	/// 拾取提示内容框的内边距（原版写死 4）
	static constexpr int offset = 4;

	//all visible information located in one object - for ease of replacing
	class CVisibleInfo : public CIntObject
	{
	public:
		void show(Canvas & to) override;
		const InkTurnBanner * banner() const { return inkBanner.get(); }

	protected:
		std::shared_ptr<CPicture> background;
		std::list<std::shared_ptr<CIntObject>> forceRefresh;
		/// 墨笔样式的等候条 / 报时条；有它时这一状态不用底图，也只占它自己那一条地方
		std::shared_ptr<InkTurnBanner> inkBanner;

		/// 内容放在信息栏左上角 + layout.offset
		explicit CVisibleInfo(const InfoBarLayout & layout);
		/// 按布局建底图（要在派生类的 OBJECT_CONSTRUCTION 里最先调用，保证画在最底下）
		void createBackground(const InfoBarLayout::Background & config);
	};

	class EmptyVisibleInfo : public CVisibleInfo
	{
	public:
		explicit EmptyVisibleInfo(const InfoBarLayout & layout);
	};

	class VisibleHeroInfo : public CVisibleInfo
	{
		std::shared_ptr<CIntObject>      heroTooltip; //should have CHeroTooltip or CInteractableHeroTooltip;
		std::shared_ptr<LRClickableArea> wikiPortrait;
	public:
		VisibleHeroInfo(const CGHeroInstance * hero, const InfoBarLayout & layout);
	};

	class VisibleTownInfo : public CVisibleInfo
	{
		std::shared_ptr<CIntObject> townTooltip; //should have CTownTooltip or CInteractableTownTooltip;
	public:
		VisibleTownInfo(const CGTownInstance * town, const InfoBarLayout & layout);
	};

	class VisibleDateInfo : public CVisibleInfo
	{
		std::shared_ptr<CShowableAnim> animation;
		std::shared_ptr<CLabel> label;

		AnimationPath getNewDayName();
	public:
		/// area：信息栏的尺寸
		VisibleDateInfo(const InfoBarLayout & layout, const Point & area);
	};

	class VisibleEnemyTurnInfo : public CVisibleInfo
	{
		std::shared_ptr<CAnimImage> banner;
		std::shared_ptr<CShowableAnim> glass;
		std::shared_ptr<CShowableAnim> sand;
	public:
		/// moved：自己上次收手以来动过身的各家；area：信息栏的尺寸
		VisibleEnemyTurnInfo(PlayerColor player, const std::set<PlayerColor> & moved, const InfoBarLayout & layout, const Point & area);
	};

	class VisibleGameStatusInfo : public CVisibleInfo
	{
		std::shared_ptr<CLabel> allyLabel;
		std::shared_ptr<CLabel> enemyLabel;

		std::vector<std::shared_ptr<CAnimImage>> flags;
		std::vector<std::shared_ptr<CAnimImage>> hallIcons;
		std::vector<std::shared_ptr<CLabel>> hallLabels;
	public:
		explicit VisibleGameStatusInfo(const InfoBarLayout & layout);
	};

	class VisibleComponentInfo : public CVisibleInfo
	{
		std::shared_ptr<CComponentBox> comps;
		std::shared_ptr<CMultiLineLabel> text;
	public:
		struct Cache 
		{
			std::vector<Component> compsToDisplay;
			std::string message;
			int textH;
			bool tiny;
			Cache(std::vector<Component> comps, std::string msg, int textH, bool tiny):
				compsToDisplay(std::move(comps)),
				message(std::move(msg)),
				textH(textH),
				tiny(tiny)
			{}
		};
		VisibleComponentInfo(const Cache & c, const InfoBarLayout & layout): VisibleComponentInfo(c.compsToDisplay, c.message, c.textH, c.tiny, layout) {}
		VisibleComponentInfo(const std::vector<Component> & compsToDisplay, std::string message, int textH, bool tiny, const InfoBarLayout & layout);
	};

	enum class EState
	{
		EMPTY, HERO, TOWN, DATE, GAME, AITURN, COMPONENT
	};

	/// Everything VisibleHeroInfo is built from, so a hero selection that changes nothing visible -
	/// the common case during movement - can reuse the widget tree already on screen
	struct HeroInfoSource
	{
		ObjectInstanceID hero;
		InfoAboutHero info;
		bool creatureManagement = false;

		bool operator==(const HeroInfoSource & other) const = default;
	};

	std::shared_ptr<const InfoBarLayout> layout;
	std::shared_ptr<CVisibleInfo> visibleInfo;
	std::optional<HeroInfoSource> visibleHeroInfoSource;
	EState state;
	std::optional<PlayerColor> waitingFor;  ///< 正在等哪一家行动；轮到自己时为空
	std::set<PlayerColor> movedPlayers;     ///< 自己上次收手以来动过身的各家（含正在走的）
	uint32_t timerCounter;
	bool shouldPopAll = false;
	SettingsListener listener;

	std::queue<std::pair<VisibleComponentInfo::Cache, int>> componentsQueue;

	//private helper for showing components
	void showComponents(const std::vector<Component> & comps, std::string message, int textH, bool tiny, int timer);
	void pushComponents(const std::vector<Component> & comps, std::string message, int textH, bool tiny, int timer);
	void prepareComponents(const std::vector<Component> & comps, std::string message, int timer);
	void popComponents(bool remove = false);

	//removes all information about current state, deactivates timer (if any)
	void reset();

	void tick(uint32_t msPassed) override;

	void clickReleased(const Point & cursorPosition, bool lastActivated) override;
	void showPopupWindow(const Point & cursorPosition) override;
	void hover(bool on) override;

	/// 墨笔样式下还在等别家行动时，把等候条摆回来并返回 true（中途弹过提示、选中变了都要回到等候条）
	bool showWaitBanner();

	/// transient 布局下当前状态不露面
	bool hiddenNow() const;

	void playNewDaySound();
	void setTimer(uint32_t msToTrigger);
public:
	/// 尺寸取 pos（布局 JSON 的 "area"）；layout 为空时按原版布局
	explicit CInfoBar(const Rect & pos, std::shared_ptr<const InfoBarLayout> layout = nullptr);

	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
	bool receiveEvent(const Point & position, int eventType) const override;

	/// show new day/week animation
	void showDate();

	/// show components for 3 seconds. Used to display picked up resources. Can display up to 8 components
	void pushComponents(const std::vector<Component> & comps, std::string message, int timer = 3000);

	/// Remove all queued components
	void popAll();

	/// Request infobar to pop all after next InfoWindow arrives.
	void requestPopAll();

	/// print enemy turn progress
	void startEnemyTurn(PlayerColor color);

	/// 自己还在行动时别家也动了身（同时行动），只记下来
	void notePlayerTurn(PlayerColor color);

	/// 轮到自己了，不再等别家
	void startOwnTurn();

	/// reset to default view - selected object
	void showSelection();

	/// show hero\town information
	void showHeroSelection(const CGHeroInstance * hero);
	void showTownSelection(const CGTownInstance * town);

	/// for 3 seconds shows amount of town halls and players status
	void showGameStatus();

	/// check if infobar is showed something about pickups
	bool showingComponents();

	/// event handler for custom listening on game setting change
	void OnInfoBarCreatureManagementChanged();
};

