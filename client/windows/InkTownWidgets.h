/*
 * InkTownWidgets.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CCastleInterface.h"
#include "../../lib/json/JsonNode.h"

class CButton;
class CLabel;
class CPicture;
class CTextBox;
class IImage;

/// 按目标框画一张图：先裁到图里不透明内容的外接框，再按 fit（整张放进框、居中）或 cover（盖满框、居中裁）缩放。
/// 宗门画面上建筑的缩略图都用它从建筑原图取，换阵营不必另出缩略图（2026-12-14）
class CInkFitImage : public CIntObject
{
	std::shared_ptr<IImage> image;
	Rect source;
	Point offset;
public:
	CInkFitImage(std::shared_ptr<IImage> image, const Rect & target, bool cover);
	void showAll(Canvas & to) override;
};

/// 一块可点的区域：左键、右键、悬停各一个回调（悬停时状态栏写 hint）
class CInkHotspot : public CIntObject
{
	std::function<void()> onClick;
	std::function<void()> onPopup;
	std::string hint;
public:
	CInkHotspot(const Rect & area, std::function<void()> onClick, std::function<void()> onPopup = nullptr, std::string hint = "");
	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;
	void hover(bool on) override;
};

/// 水墨武侠宗门整屏（概念图 02 / 02b，2026-12-14）。城镇窗口布局 "screen"."ink" 为 true 时由 CCastleInterface 建，
/// 管城镇画面之上的全部浮件和“选中建筑”这一份状态：
///  * 左栏：宗门名 + 阵营印 + 一行概况 + 一行数据、五个页签（全部 / 修行 / 事务 / 招收 / 城防）、按大殿槽位列出的建筑
///    （缩略图、名、级、状态签：可营建 / 已圆满 / 今日已营建 / 缺资源 / 需某建筑），滚轮翻；可收起成屏左缘的“建筑”边签；
///  * 右栏：选中建筑的画、名牌、本级 → 下一级、说明、效果对比（兵种与增长、每日产出、功法品阶）、营建所需与缺口、营建 / 进入两键；
///    可收起成屏右缘的“详情”边签，收起后点画面上的建筑改为在建筑旁弹情境菜单（02b）；
///  * 画面上已建建筑的竖匾（等级圆标、竖排名、可升时 ▲），点匾同点建筑；
///  * 底栏：五枚快捷入口（营建、招收、坊市、藏经阁、客栈）与“本周可招”。
/// 选中规则：点一下（画面、竖匾或列表）选中并在右栏显示；再点同一处进入建筑（未建的打开建造框）。
/// 布局读 townWindows.json 的 "screen"（坐标相对窗口左上角，逻辑像素），各节点见 buildXxx 的注释。
class CInkTownScreen : public CIntObject
{
	CCastleInterface * owner;
	const CGTownInstance * town;
	CCastleBuildings * scene;
	JsonNode config;

	std::vector<CTownBuildingList::Entry> entries;
	int selected = -1;
	int tab = 0;
	int scroll = 0;
	bool leftCollapsed = false;
	bool rightCollapsed = false;
	bool menuShown = false;

	// 各块的子控件分组重建
	std::vector<std::shared_ptr<CIntObject>> sideParts;
	std::vector<std::shared_ptr<CIntObject>> detailParts;
	std::vector<std::shared_ptr<CIntObject>> plaqueParts;
	std::vector<std::shared_ptr<CIntObject>> menuParts;
	std::vector<std::shared_ptr<CIntObject>> bottomParts;
	std::vector<std::shared_ptr<CIntObject>> tabParts;
	std::vector<std::shared_ptr<CIntObject>> edgeParts;

	/// 营建页（概念图 31）：同一套数据与右栏，左边换成状态筛选 + 分组建筑卡；布局 "mode": "hall"
	bool hall = false;
	int hallFilter = 0;
	int hallScroll = 0;
	std::vector<std::shared_ptr<CIntObject>> gridParts;
	/// 营建页关窗（返回键、营建后）
	std::function<void()> onDone;
	struct GridRow
	{
		int group = -1;           ///< config grid.groups 下标
		bool first = false;       ///< 本组第一行（画竖排组名）
		int groupRows = 1;        ///< 本组共几行（组名旁的朱线长度）
		std::vector<int> items;   ///< entries 下标
	};
	std::vector<GridRow> gridRows() const;
	int hallStatus(const CTownBuildingList::Entry & entry) const;
	void buildGrid();

	Rect leftArea;  ///< 左栏展开时挡住画面的区域（屏幕坐标）
	Rect rightArea; ///< 右栏
	Rect menuArea;  ///< 情境菜单 + 说明卡
	std::vector<Rect> plaqueAreas;
	std::vector<Rect> fixedAreas; ///< 顶栏、底栏等一直挡画面的区域
	std::vector<Rect> edgeAreas;  ///< 收起后的边签

	/// 列表里一行：小标题（entry < 0）或建筑
	struct ListRow
	{
		int entry = -1;
		std::string header;
	};
	std::vector<ListRow> listRows() const;

	int entryCategory(const CTownBuildingList::Entry & entry) const;
	int entryIndexFor(const CBuilding * building) const;
	int levelOf(const CBuilding * building) const;
	std::string levelText(const CTownBuildingList::Entry & entry) const;
	std::string requirementName(const CBuilding * building) const;
	const CBuilding * buildTarget(const CTownBuildingList::Entry & entry) const;
	std::shared_ptr<IImage> structureImage(const CTownBuildingList::Entry & entry) const;
	std::shared_ptr<IImage> structureImage(const CStructure * structure) const;
	const CStructure * anyStructure(BuildingID building) const;
	Point plaqueAnchor(const CBuildingRect & rect) const;

	void buildSide();
	void buildDetail();
	void buildPlaques();
	void buildMenu();
	void buildBottom();
	void buildEdgeTabs();

	void select(int index);
	void activate(int index);
	void construct(int index);
	void showInfo(int index);
	void clickBuilding(int index);
	void setCollapsed(bool left, bool collapsed);
	bool coveredAt(const Point & position) const;

	std::string text(const std::string & key) const;

	/// 本屏还在不在：热区的左键回调排到事件分发之后才跑，跑时窗口可能已关
	std::shared_ptr<bool> alive = std::make_shared<bool>(true);
	/// 建一块热区，左键回调只在本屏还在时执行
	std::shared_ptr<CInkHotspot> hotspot(const Rect & area, std::function<void()> onClick, std::function<void()> onPopup, const std::string & hint);

public:
	/// onDone 只在营建页用：关窗。
	/// keepPanels：宗门之间上下键切换（新窗口顶替旧窗口）时为 true，沿用切换前左右栏的收起状态；从大地图进城为 false，两栏都收起
	CInkTownScreen(CCastleInterface * owner, const CGTownInstance * town, CCastleBuildings * scene, const JsonNode & config, std::function<void()> onDone = nullptr, bool keepPanels = false);
	~CInkTownScreen();

	/// 建筑、资源、驻军变了以后重算列表、右栏、竖匾、底栏
	void refresh();

	void wheelScrolled(int distance) override;
	bool receiveEvent(const Point & position, int eventType) const override;
	void showAll(Canvas & to) override;
};

/// 水墨营建页（概念图 31）：整屏，顶部返回键、标题“营建”、宗门名与资源；下面是营建模式的 CInkTownScreen。
/// 布局 townWindows.json "hall"."ink"："background" 整屏底图、"back" 返回键、"title"/"subtitle"、"resources"{"x","y","icon","gap","font","color"}、
/// "screen" 交给 CInkTownScreen 的营建页布局（"mode": "hall"）
class CInkHallWindow : public CWindowObject
{
	std::shared_ptr<CButton> back;
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::shared_ptr<CInkTownScreen> screen;
public:
	CInkHallWindow(CCastleInterface * owner, const CGTownInstance * town, const JsonNode & layout);
};
