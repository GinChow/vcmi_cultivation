/*
 * InkTownWidgets.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkTownWidgets.h"

#include "CCastleInterface.h"
#include "InfoWindows.h"
#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/InkHud.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/CTextInput.h"
#include "../gui/Shortcut.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/Canvas.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/entities/building/CBuilding.h"
#include "../../lib/entities/faction/CFaction.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
	/// 页签：0 全部、1 修行、2 事务、3 招收、4 城防；条目分类同页签 1～4
	constexpr int TAB_COUNT = 5;

	ColorRGBA readColor(const JsonNode & node, const ColorRGBA & fallback)
	{
		return WidgetLayout::color(node["color"], fallback);
	}

	/// {"x","y","font","alignment","color"} 的标签；位置相对 base
	std::shared_ptr<CLabel> makeLabel(const JsonNode & node, const Point & base, const std::string & text, EFonts font, ETextAlignment alignment, const ColorRGBA & color, int maxWidth = 0)
	{
		const Point at = base + WidgetLayout::point(node, Point(0, 0));
		const int width = node["maxWidth"].isNumber() ? static_cast<int>(node["maxWidth"].Integer()) : maxWidth;
		return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], font), WidgetLayout::alignment(node["alignment"], alignment),
			readColor(node, color), text, width);
	}

	/// 一个 UTF-8 字符一段
	std::vector<std::string> splitCharacters(const std::string & text)
	{
		std::vector<std::string> result;
		for(size_t i = 0; i < text.size();)
		{
			const size_t length = std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(text[i]));
			result.push_back(text.substr(i, length));
			i += length;
		}
		return result;
	}

	/// 建筑名去掉末尾的“一级 / 二阶 / 三层”：本模组的建筑名带等级，列表、竖匾、详情另写等级
	std::string shortName(const CBuilding * building)
	{
		return InkHud::buildingShortName(building->getNameTranslated());
	}

	int textWidth(EFonts font, const std::string & text)
	{
		return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
	}

	/// 画面上有没有这座建筑：没有画面的条目（宗门渡口、船、铁匠铺等）按城镇画面导出脚本 export_vcmi.py 的约定，
	/// 点击区是 1×1 的全透明图（永远点不中）。这些不挂竖匾（否则匾落在画面左上角，2026-12-20 实机看到建了渡口的“宗门渡口”），
	/// 情境菜单也不往它那里排
	bool hasScenePicture(const CBuildingRect & rect)
	{
		if(!rect.area)
			return false;
		const Point size = rect.area->dimensions();
		return size.x > 1 || size.y > 1 || !rect.area->isTransparent(Point(0, 0));
	}
}

// ---------------- 小件 ----------------

CInkFitImage::CInkFitImage(std::shared_ptr<IImage> picture, const Rect & target, bool cover)
	: image(std::move(picture))
{
	pos = target + pos.topLeft();
	if(!image)
		return;
	Rect content = image->contentRect();
	if(content.w <= 0 || content.h <= 0)
		content = Rect(Point(0, 0), image->dimensions());
	const double sx = static_cast<double>(target.w) / content.w;
	const double sy = static_cast<double>(target.h) / content.h;
	const double scale = cover ? std::max(sx, sy) : std::min(sx, sy);
	const Point full = image->dimensions();
	const Point scaled(std::max(1, static_cast<int>(std::lround(full.x * scale))), std::max(1, static_cast<int>(std::lround(full.y * scale))));
	if(scaled != full)
		image->scaleTo(scaled, EScalingAlgorithm::BILINEAR);
	const Rect scaledContent(static_cast<int>(std::lround(content.x * scale)), static_cast<int>(std::lround(content.y * scale)),
		static_cast<int>(std::lround(content.w * scale)), static_cast<int>(std::lround(content.h * scale)));
	if(cover)
	{
		// 盖满：内容居中，超出目标框的部分裁掉
		source = Rect(scaledContent.x + (scaledContent.w - target.w) / 2, scaledContent.y + (scaledContent.h - target.h) / 2, target.w, target.h);
		offset = Point(0, 0);
	}
	else
	{
		source = scaledContent;
		offset = Point((target.w - scaledContent.w) / 2, (target.h - scaledContent.h) / 2);
	}
}

void CInkFitImage::showAll(Canvas & to)
{
	if(image)
		to.draw(image, pos.topLeft() + offset, source);
}

CInkHotspot::CInkHotspot(const Rect & area, std::function<void()> click, std::function<void()> popup, std::string hintText)
	: CIntObject(LCLICK | SHOW_POPUP | HOVER)
	, onClick(std::move(click))
	, onPopup(std::move(popup))
	, hint(std::move(hintText))
{
	pos = area + pos.topLeft();
}

void CInkHotspot::clickPressed(const Point & cursorPosition)
{
	// 回调多半会重建整组控件（连同本热区），放到这一轮事件分发之后再跑：
	// 分发时按地址判断接收者还在不在，分发中删掉再新建的控件可能顶到旧地址、白收一次点击
	if(onClick)
		ENGINE->dispatchMainThread(onClick);
}

void CInkHotspot::showPopupWindow(const Point & cursorPosition)
{
	if(onPopup)
		onPopup();
}

void CInkHotspot::hover(bool on)
{
	if(hint.empty())
		return;
	if(on)
		ENGINE->statusbar()->write(hint);
	else
		ENGINE->statusbar()->clear();
}

// ---------------- 宗门整屏 ----------------

namespace
{
/// 最近一次的左右栏收起状态：只给宗门之间切换时沿用（切换是关旧窗开新窗，状态不在窗口里）
bool lastLeftCollapsed = true;
bool lastRightCollapsed = true;
}

CInkTownScreen::CInkTownScreen(CCastleInterface * castle, const CGTownInstance * Town, CCastleBuildings * Scene, const JsonNode & layout, std::function<void()> done, bool keepPanels)
	: CIntObject(WHEEL)
	, owner(castle)
	, town(Town)
	, scene(Scene)
	, config(layout)
	, onDone(std::move(done))
{
	pos = owner->pos;
	hall = config["mode"].String() == "hall";

	for(const auto & node : config["blocks"].Vector())
		fixedAreas.push_back(WidgetLayout::rect(node, Rect()) + pos.topLeft());

	// 营建页是另一扇窗：画面属于宗门主界面，不接它的回调。
	// 各块没有不透明底（底图是窗口的），重建后要连窗口底一起重画，不然旧卡、旧字留在底下
	if(hall)
	{
		setRedrawParent(true);
		refresh();
		return;
	}

	// 从大地图进城默认收起左右两栏，先看整幅宗门画面（2026-12-20 用户定）；宗门之间切换沿用切换前的状态。
	// 城镇名输入框属于左栏，跟着收起（同 setCollapsed）
	leftCollapsed = keepPanels ? lastLeftCollapsed : true;
	rightCollapsed = keepPanels ? lastRightCollapsed : true;
	lastLeftCollapsed = leftCollapsed;
	lastRightCollapsed = rightCollapsed;
	owner->title->setEnabled(!leftCollapsed);

	scene->coveredAt = [this](const Point & position){ return coveredAt(position); };
	scene->onBuildingClicked = [this](const CBuilding * building)
	{
		const int index = entryIndexFor(building);
		if(index < 0)
			return false;
		clickBuilding(index);
		return true;
	};
	scene->onEmptyClick = [this]()
	{
		if(!menuShown)
			return;
		menuShown = false;
		buildMenu();
	};

	refresh();
}

CInkTownScreen::~CInkTownScreen()
{
	*alive = false;
}

std::shared_ptr<CInkHotspot> CInkTownScreen::hotspot(const Rect & area, std::function<void()> onClick, std::function<void()> onPopup, const std::string & hint)
{
	std::function<void()> guarded;
	if(onClick)
	{
		std::weak_ptr<bool> token = alive;
		guarded = [token, onClick]()
		{
			auto live = token.lock();
			if(live && *live)
				onClick();
		};
	}
	return std::make_shared<CInkHotspot>(area, guarded, onPopup, hint);
}

std::string CInkTownScreen::text(const std::string & key) const
{
	return LIBRARY->generaltexth->translate("vcmi.inkTown." + key);
}

bool CInkTownScreen::coveredAt(const Point & position) const
{
	for(const auto & area : fixedAreas)
		if(area.isInside(position))
			return true;
	if(!leftCollapsed && leftArea.isInside(position))
		return true;
	if(!rightCollapsed && rightArea.isInside(position))
		return true;
	if(menuShown && menuArea.isInside(position))
		return true;
	for(const auto & area : plaqueAreas)
		if(area.isInside(position))
			return true;
	for(const auto & area : edgeAreas)
		if(area.isInside(position))
			return true;
	return false;
}

bool CInkTownScreen::receiveEvent(const Point & position, int eventType) const
{
	// 自己只接滚轮（翻左栏列表 / 营建页的建筑卡）；各行、各键是子控件，各自接事件
	if(eventType == WHEEL && hall)
		return WidgetLayout::rect(config["grid"]["area"], Rect()).isInside(position - pos.topLeft());
	if(eventType != WHEEL || leftCollapsed)
		return false;
	return WidgetLayout::rect(config["side"]["list"]["area"], Rect()).isInside(position - pos.topLeft());
}

void CInkTownScreen::wheelScrolled(int distance)
{
	if(hall)
	{
		const int rows = static_cast<int>(gridRows().size());
		const int visible = static_cast<int>(config["grid"]["visibleRows"].Integer());
		const int next = std::clamp(hallScroll + (distance < 0 ? 1 : -1), 0, std::max(0, rows - visible));
		if(next == hallScroll)
			return;
		hallScroll = next;
		buildGrid();
		redraw();
		return;
	}
	const int rows = static_cast<int>(listRows().size());
	const int visible = config["side"]["list"]["visible"].isNumber() ? static_cast<int>(config["side"]["list"]["visible"].Integer()) : 12;
	const int next = std::clamp(scroll + (distance < 0 ? 1 : -1), 0, std::max(0, rows - visible));
	if(next == scroll)
		return;
	scroll = next;
	buildSide();
	redraw();
}

void CInkTownScreen::showAll(Canvas & to)
{
	CIntObject::showAll(to);
}

// ---------------- 数据 ----------------

int CInkTownScreen::entryCategory(const CTownBuildingList::Entry & entry) const
{
	// 按整条升级链的根判断：已建到二级的“弟子院二级”（模组自定义编号）也算兵营
	const BuildingID base = entry.building->getBase();
	if(base.isDwelling() || base == BuildingID::HORDE_1 || base == BuildingID::HORDE_2)
		return 3;
	if(base == BuildingID::FORT)
		return 4;
	if(base == BuildingID::MAGES_GUILD_1)
		return 1;
	// 原版特色建筑、模组自定义建筑（编号 100 起：修炼院、各流派特色建筑）里不是交易所的算修行
	const bool special = base == BuildingID::SPECIAL_1 || base == BuildingID::SPECIAL_2 || base == BuildingID::SPECIAL_3 || base == BuildingID::SPECIAL_4
		|| base.getNum() >= 100;
	if(special && entry.building->marketModes.empty())
		return 1;
	return 2;
}

std::vector<CInkTownScreen::ListRow> CInkTownScreen::listRows() const
{
	// 全部：先“宗门事务”（事务 + 城防），后“修行之所”（修行 + 招收）；其余页签只列本类
	std::vector<ListRow> rows;
	const auto addGroup = [&](const std::string & header, const std::function<bool(int)> & accept)
	{
		bool first = true;
		for(size_t i = 0; i < entries.size(); ++i)
		{
			if(!accept(entryCategory(entries[i])))
				continue;
			if(first && !header.empty())
				rows.push_back({-1, header});
			first = false;
			rows.push_back({static_cast<int>(i), ""});
		}
	};
	if(tab == 0)
	{
		addGroup(text("group.affairs"), [](int c){ return c == 2 || c == 4; });
		addGroup(text("group.practice"), [](int c){ return c == 1 || c == 3; });
	}
	else
		addGroup("", [this](int c){ return c == tab; });
	return rows;
}

int CInkTownScreen::entryIndexFor(const CBuilding * building) const
{
	if(!building)
		return -1;
	for(size_t i = 0; i < entries.size(); ++i)
		if(vstd::contains(entries[i].slot, building->bid))
			return static_cast<int>(i);
	for(size_t i = 0; i < entries.size(); ++i)
		if(entries[i].building->getBase() == building->getBase())
			return static_cast<int>(i);
	return -1;
}

int CInkTownScreen::levelOf(const CBuilding * building) const
{
	const auto & base = town->getTown()->buildings.at(building->getBase());
	return base->getDistance(building->bid) + 1;
}

std::string CInkTownScreen::levelText(const CTownBuildingList::Entry & entry) const
{
	if(!entry.built)
		return text("level.none");
	const BuildingID base = entry.building->getBase();
	std::string key = "level.other";
	if(base == BuildingID::VILLAGE_HALL)
		key = "level.hall";
	else if(base == BuildingID::FORT)
		key = "level.fort";
	else if(entryCategory(entry) == 1 && base == BuildingID::MAGES_GUILD_1)
		key = "level.guild";
	MetaString result = MetaString::createFromRawString(text(key));
	result.replaceRawString(WidgetLayout::chineseNumber(levelOf(entry.building)));
	return result.toString(&GAME->translator());
}

std::string CInkTownScreen::requirementName(const CBuilding * building) const
{
	const auto state = GAME->interface()->cb->canBuildStructure(town, building->bid);
	if(state == EBuildingState::MISSING_BASE && building->upgrade != BuildingID::NONE)
		return town->getTown()->buildings.at(building->upgrade)->getNameTranslated();
	auto requirements = town->genBuildingRequirements(building->bid);
	auto missing = requirements.getFulfillmentCandidates([this](const BuildingID & id){ return town->hasBuilt(id); });
	if(missing.empty())
		return "";
	return town->getTown()->buildings.at(missing.front())->getNameTranslated();
}

const CBuilding * CInkTownScreen::buildTarget(const CTownBuildingList::Entry & entry) const
{
	return entry.built ? entry.next : entry.building;
}

const CStructure * CInkTownScreen::anyStructure(BuildingID building) const
{
	for(const auto & structure : town->getTown()->clientInfo.structures)
		if(structure->building && structure->building->bid == building && !structure->defName.empty())
			return structure.get();
	return nullptr;
}

std::shared_ptr<IImage> CInkTownScreen::structureImage(const CStructure * structure) const
{
	if(!structure || structure->defName.empty())
		return nullptr;
	return ENGINE->renderHandler().loadImage(structure->defName, 0, 0, EImageBlitMode::COLORKEY);
}

std::shared_ptr<IImage> CInkTownScreen::structureImage(const CTownBuildingList::Entry & entry) const
{
	if(auto image = structureImage(entry.structure))
		return image;
	if(auto image = structureImage(anyStructure(entry.building->bid)))
		return image;
	// 画面上没有这座建筑：退回大殿窗口的建筑图标
	return ENGINE->renderHandler().loadImage(town->getTown()->clientInfo.buildingsIcons, entry.building->bid.getNum(), 0, EImageBlitMode::COLORKEY);
}

Point CInkTownScreen::plaqueAnchor(const CBuildingRect & rect) const
{
	// 竖匾顶边中点：布局 plaques.positions[结构名] 有写就用（窗口坐标），否则取建筑点击区不透明部分的顶边中点
	const JsonNode & fixed = config["plaques"]["positions"][rect.str->identifier];
	if(fixed.isStruct())
		return pos.topLeft() + WidgetLayout::point(fixed, Point(0, 0));
	Rect content(Point(0, 0), rect.pos.dimensions());
	if(rect.area)
	{
		const Rect areaContent = rect.area->contentRect();
		if(areaContent.w > 0 && areaContent.h > 0)
			content = areaContent;
	}
	const Point native = rect.pos.topLeft() + Point(content.x + content.w / 2, content.y);
	return scene->fromScene(native) + WidgetLayout::point(config["plaques"]["offset"], Point(0, 0));
}

// ---------------- 选中与操作 ----------------

void CInkTownScreen::refresh()
{
	std::vector<BuildingID> selectedSlot;
	if(selected >= 0 && selected < static_cast<int>(entries.size()))
		selectedSlot = entries[selected].slot;

	entries = CTownBuildingList::collect(town, scene);

	selected = -1;
	for(size_t i = 0; i < entries.size(); ++i)
		if(!selectedSlot.empty() && entries[i].slot == selectedSlot)
			selected = static_cast<int>(i);
	// 默认选中大殿
	if(selected < 0)
		for(size_t i = 0; i < entries.size(); ++i)
			if(entries[i].building->getBase() == BuildingID::VILLAGE_HALL)
				selected = static_cast<int>(i);
	if(selected < 0 && !entries.empty())
		selected = 0;

	if(hall)
	{
		buildGrid();
		buildDetail();
		redraw();
		return;
	}

	if(selected >= 0)
		scene->pinStructure(entries[selected].structure);

	const int rows = static_cast<int>(listRows().size());
	const int visible = config["side"]["list"]["visible"].isNumber() ? static_cast<int>(config["side"]["list"]["visible"].Integer()) : 12;
	scroll = std::clamp(scroll, 0, std::max(0, rows - visible));

	buildSide();
	buildDetail();
	buildPlaques();
	buildMenu();
	buildBottom();
	buildEdgeTabs();
	redraw();
}

void CInkTownScreen::select(int index)
{
	if(index < 0 || index >= static_cast<int>(entries.size()))
		return;
	selected = index;
	if(hall)
	{
		buildGrid();
		buildDetail();
		redraw();
		return;
	}
	scene->pinStructure(entries[index].structure);

	// 选中的不在当前页签里就回到“全部”，并把它翻进可见范围
	auto rows = listRows();
	auto found = std::find_if(rows.begin(), rows.end(), [index](const ListRow & row){ return row.entry == index; });
	if(found == rows.end())
	{
		tab = 0;
		rows = listRows();
		found = std::find_if(rows.begin(), rows.end(), [index](const ListRow & row){ return row.entry == index; });
	}
	const int visible = config["side"]["list"]["visible"].isNumber() ? static_cast<int>(config["side"]["list"]["visible"].Integer()) : 12;
	if(found != rows.end())
	{
		const int row = static_cast<int>(found - rows.begin());
		if(row < scroll)
			scroll = row;
		else if(row >= scroll + visible)
			scroll = row - visible + 1;
	}

	buildSide();
	buildDetail();
	buildPlaques();
	buildMenu();
	redraw();
}

void CInkTownScreen::clickBuilding(int index)
{
	// 右栏收起时点建筑弹情境菜单；展开时第一下选中、再点同一座进入
	if(rightCollapsed)
	{
		menuShown = true;
		select(index);
		return;
	}
	if(index == selected)
		activate(index);
	else
		select(index);
}

void CInkTownScreen::activate(int index)
{
	// 营建页：再点一下看说明（营建走右栏的营建键）
	if(hall)
	{
		showInfo(index);
		return;
	}
	const auto & entry = entries.at(index);
	if(entry.built)
		scene->buildingClicked(entry.building->bid);
	else
		ENGINE->windows().createAndPushWindow<CBuildWindow>(town, entry.building, entry.state, false);
}

void CInkTownScreen::construct(int index)
{
	const auto & entry = entries.at(index);
	const CBuilding * target = buildTarget(entry);
	if(!target || entry.state != EBuildingState::ALLOWED)
		return;
	GAME->interface()->cb->buildBuilding(town, target->bid);
	// 营建页：每日只能营建一处，建了就回宗门主界面（同原版大殿）
	if(hall && onDone)
		onDone();
}

void CInkTownScreen::showInfo(int index)
{
	const auto & entry = entries.at(index);
	auto component = std::make_shared<CComponent>(ComponentType::BUILDING, BuildingTypeUniqueID(entry.building->town->faction->getId(), entry.building->bid));
	CRClickPopup::createAndPush(CInfoWindow::genText(entry.building->getNameTranslated(), entry.building->getDescriptionTranslated()), component);
}

void CInkTownScreen::setCollapsed(bool left, bool collapsed)
{
	if(left)
		leftCollapsed = collapsed;
	else
	{
		rightCollapsed = collapsed;
		menuShown = false;
	}
	lastLeftCollapsed = leftCollapsed;
	lastRightCollapsed = rightCollapsed;
	// 城镇名（可改名的输入框）属于左栏
	if(left)
		owner->title->setEnabled(!collapsed);
	buildSide();
	buildDetail();
	buildPlaques();
	buildMenu();
	buildEdgeTabs();
	redraw();
}

// ---------------- 左栏 ----------------

void CInkTownScreen::buildSide()
{
	OBJECT_CONSTRUCTION;
	sideParts.clear();
	tabParts.clear();
	const JsonNode & side = config["side"];
	leftArea = WidgetLayout::rect(side["area"], Rect()) + pos.topLeft();
	if(leftCollapsed)
		return;

	if(auto background = InkHud::Sprite::read(side["background"]).create())
		sideParts.push_back(background);

	// 阵营印：方印底 + 一个字（布局 seal.texts[阵营名]，缺省取阵营名第一个字）
	const JsonNode & seal = side["seal"];
	if(auto sealImage = InkHud::Sprite::read(seal).create())
		sideParts.push_back(sealImage);
	{
		std::string factionKey = town->getFaction()->getJsonKey();
		if(auto colon = factionKey.find(':'); colon != std::string::npos)
			factionKey = factionKey.substr(colon + 1);
		std::string sealText = seal["texts"][factionKey].isString() ? seal["texts"][factionKey].String() : "";
		if(sealText.empty())
		{
			auto chars = splitCharacters(town->getFaction()->getNameTranslated());
			if(!chars.empty())
				sealText = chars.front();
		}
		sideParts.push_back(makeLabel(seal["label"], Point(0, 0), sealText, FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE));
	}

	// 一行概况：宗门几阶 · 阵营名
	{
		MetaString line = MetaString::createFromRawString(text("subtitle"));
		line.replaceRawString(WidgetLayout::chineseNumber(town->hallLevel() + 1));
		line.replaceRawString(town->getFaction()->getNameTranslated());
		sideParts.push_back(makeLabel(side["subtitle"], Point(0, 0), line.toString(&GAME->translator()), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE));
	}
	// 一行数据：灵脉（每日灵石）、弟子（驻守 + 来访的兵数）、营建（已建槽位 / 全部槽位）
	{
		int disciples = 0;
		for(const CArmedInstance * army : { static_cast<const CArmedInstance *>(town->getUpperArmy()), static_cast<const CArmedInstance *>(town->getVisitingHero()) })
			if(army)
				for(const auto & slot : army->Slots())
					disciples += slot.second->getCount();
		const int built = static_cast<int>(std::count_if(entries.begin(), entries.end(), [](const auto & e){ return e.built; }));
		MetaString line = MetaString::createFromRawString(text("stats"));
		line.replaceRawString(TextOperations::formatMetric(town->dailyIncome()[EGameResID::GOLD], 6));
		line.replaceNumber(disciples);
		line.replaceNumber(built);
		line.replaceNumber(static_cast<int>(entries.size()));
		sideParts.push_back(makeLabel(side["stats"], Point(0, 0), line.toString(&GAME->translator()), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE));
	}
	if(auto rule = InkHud::Sprite::read(side["rule"]).create())
		sideParts.push_back(rule);

	// 收起键
	{
		const JsonNode & toggle = side["toggle"];
		if(auto image = InkHud::Sprite::read(toggle).create())
			sideParts.push_back(image);
		sideParts.push_back(hotspot(WidgetLayout::rect(toggle["area"], Rect()), [this](){ setCollapsed(true, true); }, nullptr, text("collapse.side")));
	}

	// 页签
	const JsonNode & tabs = side["tabs"];
	const Point tabOrigin = WidgetLayout::point(tabs, Point(0, 0));
	const int tabStep = static_cast<int>(tabs["step"].Integer());
	const Point tabSize(static_cast<int>(tabs["w"].Integer()), static_cast<int>(tabs["h"].Integer()));
	for(int i = 0; i < TAB_COUNT; ++i)
	{
		const Point at = tabOrigin + Point(tabStep * i, 0);
		if(i == tab)
			if(auto active = InkHud::Sprite::read(tabs["active"]).create(at))
				tabParts.push_back(active);
		const bool on = i == tab;
		tabParts.push_back(std::make_shared<CLabel>(at.x + tabSize.x / 2, at.y + tabSize.y / 2, WidgetLayout::font(tabs["font"], FONT_MEDIUM), ETextAlignment::CENTER,
			WidgetLayout::color(on ? tabs["activeColor"] : tabs["color"], Colors::WHITE), text("tab." + std::to_string(i))));
		// 热区宽取页签步距：页签底图比步距宽，热区重叠会一次点中两个
		tabParts.push_back(hotspot(Rect(at, Point(std::min(tabSize.x, tabStep), tabSize.y)), [this, i]()
		{
			if(tab == i)
				return;
			tab = i;
			scroll = 0;
			buildSide();
			redraw();
		}, nullptr, text("tab." + std::to_string(i))));
	}

	// 列表
	const JsonNode & list = side["list"];
	const Rect listArea = WidgetLayout::rect(list["area"], Rect());
	const int rowHeight = static_cast<int>(list["rowHeight"].Integer());
	const int headerHeight = static_cast<int>(list["headerHeight"].Integer());
	const auto rows = listRows();
	const JsonNode & thumb = list["thumb"];
	const Rect thumbRect = WidgetLayout::rect(thumb, Rect(0, 0, 30, 20));
	const JsonNode & badge = list["badge"];
	const Point badgeSize(static_cast<int>(badge["w"].Integer()), static_cast<int>(badge["h"].Integer()));
	const int badgeRight = static_cast<int>(badge["right"].Integer());

	int y = listArea.y;
	int shown = 0;
	for(size_t r = scroll; r < rows.size(); ++r)
	{
		const auto & row = rows[r];
		const int height = row.entry < 0 ? headerHeight : rowHeight;
		if(y + height > listArea.y + listArea.h)
			break;
		if(row.entry < 0)
		{
			sideParts.push_back(makeLabel(list["header"], Point(listArea.x, y + height / 2), row.header, FONT_TINY, ETextAlignment::CENTERLEFT, Colors::WHITE));
			y += height;
			++shown;
			continue;
		}

		const int index = row.entry;
		const auto & entry = entries[index];
		const Rect rowRect(listArea.x, y, listArea.w, rowHeight);
		const bool on = index == selected;
		const bool dim = !entry.built;

		if(on)
			if(auto highlight = InkHud::Sprite::read(list["selected"]).create(rowRect.topLeft()))
				sideParts.push_back(highlight);

		// 缩略图：格框 + 建筑原图（取不透明部分盖满）
		if(auto frame = InkHud::Sprite::read(thumb["frame"]).create(rowRect.topLeft()))
			sideParts.push_back(frame);
		sideParts.push_back(std::make_shared<CInkFitImage>(structureImage(entry), thumbRect + rowRect.topLeft(), true));
		if(dim)
			if(auto veil = InkHud::Sprite::read(thumb["veil"]).create(rowRect.topLeft()))
				sideParts.push_back(veil);

		// 名 + 级
		const JsonNode & nameNode = list["name"];
		const std::string name = shortName(entry.building);
		const EFonts nameFont = WidgetLayout::font(nameNode["font"], FONT_SMALL);
		const Point nameAt = rowRect.topLeft() + Point(static_cast<int>(nameNode["x"].Integer()), rowHeight / 2);
		sideParts.push_back(std::make_shared<CLabel>(nameAt.x, nameAt.y, nameFont, ETextAlignment::CENTERLEFT,
			WidgetLayout::color(dim ? nameNode["dimColor"] : nameNode["color"], Colors::WHITE), name));
		const JsonNode & levelNode = list["level"];
		const int levelX = nameAt.x + textWidth(nameFont, name) + static_cast<int>(levelNode["gap"].Integer());
		sideParts.push_back(std::make_shared<CLabel>(levelX, nameAt.y, WidgetLayout::font(levelNode["font"], FONT_TINY), ETextAlignment::CENTERLEFT,
			readColor(levelNode, Colors::WHITE), levelText(entry)));

		// 状态签：可营建（绿）、已圆满（金）、今日已营建（赭）；缺资源、需某建筑写字
		std::string badgeKey;
		std::string badgeText;
		if(entry.built && !entry.next)
			badgeKey = "max";
		else if(entry.state == EBuildingState::ALLOWED)
			badgeKey = "build";
		else if(entry.state == EBuildingState::CANT_BUILD_TODAY)
			badgeKey = "today";
		else if(entry.state == EBuildingState::NO_RESOURCES)
			badgeKey = "noResources";
		else if(entry.state == EBuildingState::PREREQUIRES || entry.state == EBuildingState::MISSING_BASE)
		{
			badgeKey = "require";
			const CBuilding * target = buildTarget(entry);
			const std::string need = target ? requirementName(target) : "";
			MetaString line = MetaString::createFromRawString(text("badge.require"));
			line.replaceRawString(need);
			badgeText = need.empty() ? "" : line.toString(&GAME->translator());
		}
		if(!badgeKey.empty())
		{
			if(badgeText.empty() && badgeKey != "require")
				badgeText = text("badge." + badgeKey);
			const Rect badgeRect(rowRect.x + rowRect.w - badgeRight - badgeSize.x, rowRect.y + (rowHeight - badgeSize.y) / 2, badgeSize.x, badgeSize.y);
			const JsonNode & image = badge["images"][badgeKey];
			if(image.isString())
				sideParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(image), badgeRect.topLeft()));
			const bool plate = image.isString();
			const Point textAt = plate ? badgeRect.center() : Point(badgeRect.x + badgeRect.w, badgeRect.y + badgeRect.h / 2);
			sideParts.push_back(std::make_shared<CLabel>(textAt.x, textAt.y, WidgetLayout::font(badge["font"], FONT_TINY),
				plate ? ETextAlignment::CENTER : ETextAlignment::CENTERRIGHT, WidgetLayout::color(badge["colors"][badgeKey], Colors::WHITE), badgeText));
		}

		// 点：第一下选中，再点进入
		std::string hint = name;
		if(!badgeText.empty())
			hint += "　·　" + badgeText;
		sideParts.push_back(hotspot(rowRect, [this, index]()
		{
			if(index == selected)
				activate(index);
			else
				select(index);
		}, [this, index](){ showInfo(index); }, hint));
		y += rowHeight;
		++shown;
	}

	// 翻页刻度：列表放不下时在右缘画一道细槽 + 墨块
	const int total = static_cast<int>(rows.size());
	if(shown < total && list["track"].isStruct())
	{
		const JsonNode & track = list["track"];
		const Rect trackRect(listArea.x + listArea.w + static_cast<int>(track["x"].Integer()), listArea.y, static_cast<int>(track["w"].Integer()), listArea.h);
		auto knobHeight = std::max(12, trackRect.h * shown / std::max(1, total));
		auto knobY = trackRect.y + (trackRect.h - knobHeight) * scroll / std::max(1, total - shown);
		auto trackPart = std::make_shared<CFilledTexture>(ImagePath::fromJson(track["image"]), trackRect);
		sideParts.push_back(trackPart);
		sideParts.push_back(std::make_shared<CFilledTexture>(ImagePath::fromJson(track["knob"]), Rect(trackRect.x, knobY, trackRect.w, knobHeight)));
	}
}

// ---------------- 营建页的建筑卡 ----------------

int CInkTownScreen::hallStatus(const CTownBuildingList::Entry & entry) const
{
	// 1 可营建（含今日已营建）、2 已圆满、3 缺资源、4 前置未成
	if(entry.built && !entry.next)
		return 2;
	if(entry.state == EBuildingState::ALLOWED || entry.state == EBuildingState::CANT_BUILD_TODAY)
		return 1;
	if(entry.state == EBuildingState::NO_RESOURCES)
		return 3;
	return 4;
}

std::vector<CInkTownScreen::GridRow> CInkTownScreen::gridRows() const
{
	const JsonNode & grid = config["grid"];
	const int columns = std::max<int>(1, static_cast<int>(grid["columns"].Integer()));
	std::vector<GridRow> rows;
	const auto & groups = grid["groups"].Vector();
	for(size_t g = 0; g < groups.size(); ++g)
	{
		std::vector<int> members;
		for(size_t i = 0; i < entries.size(); ++i)
			if(entryCategory(entries[i]) == groups[g]["category"].Integer() && (hallFilter == 0 || hallStatus(entries[i]) == hallFilter))
				members.push_back(static_cast<int>(i));
		const int count = (static_cast<int>(members.size()) + columns - 1) / columns;
		for(int r = 0; r < count; ++r)
		{
			GridRow row;
			row.group = static_cast<int>(g);
			row.first = r == 0;
			row.groupRows = count;
			row.items.assign(members.begin() + r * columns, members.begin() + std::min<int>((r + 1) * columns, static_cast<int>(members.size())));
			rows.push_back(row);
		}
	}
	return rows;
}

void CInkTownScreen::buildGrid()
{
	OBJECT_CONSTRUCTION;
	gridParts.clear();
	const JsonNode & grid = config["grid"];

	// 状态筛选：全部 / 可营建 / 已圆满 / 缺资源 / 前置未成，右边写件数
	const JsonNode & filters = grid["filters"];
	const Point filterOrigin = WidgetLayout::point(filters, Point(0, 0));
	const int filterStep = static_cast<int>(filters["step"].Integer());
	const Point filterSize(static_cast<int>(filters["w"].Integer()), static_cast<int>(filters["h"].Integer()));
	for(int f = 0; f < 5; ++f)
	{
		const Point at = filterOrigin + Point(0, f * filterStep);
		const bool on = f == hallFilter;
		if(on)
			if(auto active = InkHud::Sprite::read(filters["active"]).create(at))
				gridParts.push_back(active);
		const int count = f == 0 ? static_cast<int>(entries.size())
			: static_cast<int>(std::count_if(entries.begin(), entries.end(), [this, f](const auto & e){ return hallStatus(e) == f; }));
		gridParts.push_back(std::make_shared<CLabel>(at.x + static_cast<int>(filters["textX"].Integer()), at.y + filterSize.y / 2, WidgetLayout::font(filters["font"], FONT_MEDIUM),
			ETextAlignment::CENTERLEFT, WidgetLayout::color(on ? filters["activeColor"] : filters["color"], Colors::WHITE), text("filter." + std::to_string(f))));
		gridParts.push_back(std::make_shared<CLabel>(at.x + static_cast<int>(filters["countRight"].Integer()), at.y + filterSize.y / 2, WidgetLayout::font(filters["countFont"], FONT_TINY),
			ETextAlignment::CENTERRIGHT, WidgetLayout::color(on ? filters["countActiveColor"] : filters["countColor"], Colors::WHITE), std::to_string(count)));
		if(on)
			if(auto mark = InkHud::Sprite::read(filters["mark"]).create(at))
				gridParts.push_back(mark);
		gridParts.push_back(hotspot(Rect(at, filterSize), [this, f]()
		{
			if(hallFilter == f)
				return;
			hallFilter = f;
			hallScroll = 0;
			buildGrid();
			redraw();
		}, nullptr, text("filter." + std::to_string(f))));
	}
	gridParts.push_back(makeLabel(grid["legend"], Point(0, 0), text("legend"), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE));

	// 建筑卡：按组分行，组名竖排在左，朱线标出本组范围
	const auto rows = gridRows();
	const Rect area = WidgetLayout::rect(grid["area"], Rect());
	const int visible = static_cast<int>(grid["visibleRows"].Integer());
	hallScroll = std::clamp(hallScroll, 0, std::max(0, static_cast<int>(rows.size()) - visible));
	const JsonNode & card = grid["card"];
	const Point cardSize(static_cast<int>(card["w"].Integer()), static_cast<int>(card["h"].Integer()));
	const int stepX = static_cast<int>(grid["stepX"].Integer());
	const int stepY = static_cast<int>(grid["stepY"].Integer());
	const int groupGap = static_cast<int>(grid["groupGap"].Integer());
	const JsonNode & groupTitle = grid["groupTitle"];
	const JsonNode & groupLine = grid["groupLine"];
	int y = area.y;
	if(rows.empty())
		gridParts.push_back(makeLabel(grid["empty"], Point(0, 0), text("filter.empty"), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE));
	for(int r = hallScroll; r < static_cast<int>(rows.size()) && r < hallScroll + visible; ++r)
	{
		const auto & row = rows[r];
		if(row.first && r != hallScroll)
			y += groupGap;
		if(row.first || r == hallScroll)
		{
			// 组名竖排（一字一行），朱线从本行顶到本组末行底（只画可见部分）
			const std::string title = text("group." + std::to_string(grid["groups"].Vector()[row.group]["category"].Integer()));
			const auto chars = splitCharacters(title);
			const int charStep = static_cast<int>(groupTitle["step"].Integer());
			for(size_t i = 0; i < chars.size(); ++i)
				gridParts.push_back(std::make_shared<CLabel>(static_cast<int>(groupTitle["x"].Integer()) + pos.x, y + static_cast<int>(groupTitle["y"].Integer()) + static_cast<int>(i) * charStep + pos.y,
					WidgetLayout::font(groupTitle["font"], FONT_MEDIUM), ETextAlignment::TOPCENTER, WidgetLayout::color(groupTitle["color"], Colors::WHITE), chars[i]));
			int rowsLeft = 0;
			for(int k = r; k < static_cast<int>(rows.size()) && k < hallScroll + visible && rows[k].group == row.group; ++k)
				++rowsLeft;
			const int lineHeight = rowsLeft * stepY - (stepY - cardSize.y);
			gridParts.push_back(std::make_shared<CFilledTexture>(ImagePath::fromJson(groupLine["image"]), Rect(static_cast<int>(groupLine["x"].Integer()), y, static_cast<int>(groupLine["w"].Integer()), lineHeight)));
		}
		for(size_t c = 0; c < row.items.size(); ++c)
		{
			const int index = row.items[c];
			const auto & entry = entries[index];
			const Point origin(area.x + static_cast<int>(c) * stepX, y);
			const bool on = index == selected;
			const int status = hallStatus(entry);
			const bool locked = status == 4;
			if(auto background = InkHud::Sprite::read(on ? card["on"] : card["off"]).create(origin))
				gridParts.push_back(background);
			const JsonNode & picture = card["picture"];
			gridParts.push_back(std::make_shared<CInkFitImage>(structureImage(entry), WidgetLayout::rect(picture, Rect(0, 0, 100, 56)) + origin, true));
			if(auto fade = InkHud::Sprite::read(picture["fade"]).create(origin))
				gridParts.push_back(fade);
			if(locked)
				if(auto veil = InkHud::Sprite::read(picture["veil"]).create(origin))
					gridParts.push_back(veil);

			// 名 + 级
			const JsonNode & nameNode = card["name"];
			const std::string name = shortName(entry.building);
			const EFonts nameFont = WidgetLayout::font(nameNode["font"], FONT_SMALL);
			const Point nameAt = origin + WidgetLayout::point(nameNode, Point());
			gridParts.push_back(std::make_shared<CLabel>(nameAt.x, nameAt.y, nameFont, ETextAlignment::CENTERLEFT,
				WidgetLayout::color(locked ? nameNode["dimColor"] : nameNode["color"], Colors::WHITE), name));
			const JsonNode & levelNode = card["level"];
			gridParts.push_back(std::make_shared<CLabel>(nameAt.x + textWidth(nameFont, name) + static_cast<int>(levelNode["gap"].Integer()), nameAt.y,
				WidgetLayout::font(levelNode["font"], FONT_TINY), ETextAlignment::CENTERLEFT, readColor(levelNode, Colors::WHITE), levelText(entry)));

			// 状态：签（可营建绿、已圆满金、今日已营建赭）或字（缺某资源几、需某建筑）
			const JsonNode & badge = card["badge"];
			const Point badgeAt = origin + WidgetLayout::point(badge, Point());
			std::string badgeKey;
			std::string badgeText;
			if(status == 2)
				badgeKey = "max";
			else if(entry.state == EBuildingState::ALLOWED)
				badgeKey = "build";
			else if(entry.state == EBuildingState::CANT_BUILD_TODAY)
				badgeKey = "today";
			else if(status == 3)
			{
				badgeKey = "noResources";
				const CBuilding * target = buildTarget(entry);
				if(target)
				{
					const ResourceSet cost = town->getBuildingCost(target->bid);
					for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
					{
						const int have = GAME->interface()->cb->getResourceAmount(resource);
						if(cost[resource] <= have)
							continue;
						MetaString line = MetaString::createFromRawString(text("badge.short"));
						line.replaceRawString(resource.toResource()->getNameTranslated());
						line.replaceNumber(cost[resource] - have);
						badgeText = line.toString(&GAME->translator());
						break;
					}
				}
			}
			else
			{
				badgeKey = "require";
				const CBuilding * target = buildTarget(entry);
				const std::string need = target ? requirementName(target) : "";
				MetaString line = MetaString::createFromRawString(text("badge.require"));
				line.replaceRawString(need);
				badgeText = need.empty() ? text("badge.forbidden") : line.toString(&GAME->translator());
			}
			if(badgeText.empty())
				badgeText = text("badge." + badgeKey);
			const JsonNode & plate = badge["images"][badgeKey];
			if(plate.isString())
			{
				auto plateImage = std::make_shared<CPicture>(ImagePath::fromJson(plate), badgeAt);
				gridParts.push_back(plateImage);
				gridParts.push_back(std::make_shared<CLabel>(badgeAt.x + plateImage->pos.w / 2, badgeAt.y + plateImage->pos.h / 2, WidgetLayout::font(badge["font"], FONT_TINY),
					ETextAlignment::CENTER, WidgetLayout::color(badge["colors"][badgeKey], Colors::WHITE), badgeText));
			}
			else
				gridParts.push_back(std::make_shared<CLabel>(badgeAt.x + 3, badgeAt.y + static_cast<int>(badge["h"].Integer()) / 2, WidgetLayout::font(badge["font"], FONT_TINY),
					ETextAlignment::CENTERLEFT, WidgetLayout::color(badge["colors"][badgeKey], Colors::WHITE), badgeText));

			gridParts.push_back(hotspot(Rect(origin, cardSize), [this, index]()
			{
				if(index == selected)
					activate(index);
				else
					select(index);
			}, [this, index](){ showInfo(index); }, name + "　·　" + badgeText));
		}
		y += stepY;
	}

	// 翻页刻度
	if(static_cast<int>(rows.size()) > visible && grid["track"].isStruct())
	{
		const JsonNode & track = grid["track"];
		const Rect trackRect = WidgetLayout::rect(track, Rect());
		const int total = static_cast<int>(rows.size());
		const int knobHeight = std::max(12, trackRect.h * visible / total);
		const int knobY = trackRect.y + (trackRect.h - knobHeight) * hallScroll / std::max(1, total - visible);
		gridParts.push_back(std::make_shared<CFilledTexture>(ImagePath::fromJson(track["image"]), trackRect));
		gridParts.push_back(std::make_shared<CFilledTexture>(ImagePath::fromJson(track["knob"]), Rect(trackRect.x, knobY, trackRect.w, knobHeight)));
	}
}

// ---------------- 右栏 ----------------

void CInkTownScreen::buildDetail()
{
	OBJECT_CONSTRUCTION;
	detailParts.clear();
	const JsonNode & detail = config["detail"];
	rightArea = WidgetLayout::rect(detail["area"], Rect()) + pos.topLeft();
	if(rightCollapsed || selected < 0)
		return;

	const auto & entry = entries[selected];
	const CBuilding * target = buildTarget(entry);
	const CBuilding * shownBuilding = entry.building;

	if(auto background = InkHud::Sprite::read(detail["background"]).create())
		detailParts.push_back(background);
	if(detail["toggle"].isStruct())
	{
		const JsonNode & toggle = detail["toggle"];
		if(auto image = InkHud::Sprite::read(toggle).create())
			detailParts.push_back(image);
		detailParts.push_back(hotspot(WidgetLayout::rect(toggle["area"], Rect()), [this](){ setCollapsed(false, true); }, nullptr, text("collapse.detail")));
	}

	// 建筑画：浅纸框 + 建筑原图盖满
	const JsonNode & picture = detail["picture"];
	if(auto frame = InkHud::Sprite::read(picture["frame"]).create())
		detailParts.push_back(frame);
	detailParts.push_back(std::make_shared<CInkFitImage>(structureImage(entry), WidgetLayout::rect(picture, Rect(0, 0, 200, 100)), true));
	if(!entry.built)
		if(auto veil = InkHud::Sprite::read(picture["veil"]).create())
			detailParts.push_back(veil);

	// 名牌 + 级（本级 → 下一级）
	if(auto plaque = InkHud::Sprite::read(detail["plaque"]).create())
		detailParts.push_back(plaque);
	detailParts.push_back(makeLabel(detail["name"], Point(0, 0), shortName(shownBuilding), FONT_BIG, ETextAlignment::CENTERLEFT, Colors::WHITE));
	{
		std::string line = levelText(entry);
		if(target)
		{
			CTownBuildingList::Entry next = entry;
			next.building = target;
			next.built = true;
			MetaString change = MetaString::createFromRawString(text("levelChange"));
			change.replaceRawString(levelText(entry));
			change.replaceRawString(levelText(next));
			line = change.toString(&GAME->translator());
		}
		detailParts.push_back(makeLabel(detail["level"], Point(0, 0), line, FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE));
	}

	// 说明：营建目标的说明（已圆满时本级的）
	{
		const JsonNode & node = detail["description"];
		const CBuilding * described = target ? target : shownBuilding;
		detailParts.push_back(std::make_shared<CTextBox>(described->getDescriptionTranslated(), WidgetLayout::rect(node, Rect(0, 0, 200, 60)), 0,
			WidgetLayout::font(node["font"], FONT_SMALL), ETextAlignment::TOPLEFT, readColor(node, Colors::WHITE)));
	}

	// 效果对比：兵种与每周可招（兵营）、每日产出（大殿等）、功法品阶（藏经阁）
	struct Effect
	{
		std::shared_ptr<IImage> icon;
		std::string label;
		std::string before;
		std::string after;
		bool better = false;
	};
	std::vector<Effect> effects;
	if(shownBuilding->getBase().isDwelling())
	{
		const BuildingID dwelling = shownBuilding->getBase();
		const int level = BuildingID::getLevelIndexFromDwelling(dwelling);
		const auto & tier = town->getTown()->creatures.at(level);
		const auto creatureFor = [&tier](const CBuilding * building) -> const CCreature *
		{
			if(!building)
				return nullptr;
			// 模组自定义编号的兵营升级（如“弟子院二级”）不换兵种：按升级链根上的兵营算
			const BuildingID dwellingId = building->bid.isDwelling() ? building->bid : building->getBase();
			if(!dwellingId.isDwelling())
				return nullptr;
			const size_t upgrade = BuildingID::getUpgradeNoFromDwelling(dwellingId);
			return upgrade < tier.size() ? tier[upgrade].toCreature() : nullptr;
		};
		const CCreature * before = entry.built ? creatureFor(shownBuilding) : nullptr;
		const CCreature * after = target ? creatureFor(target) : before;
		const CCreature * faceOf = after ? after : before;
		Effect kind;
		if(faceOf)
			kind.icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), faceOf->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		kind.label = text("effect.creature");
		kind.before = before ? before->getNamePluralTranslated() : text("none");
		kind.after = after ? after->getNamePluralTranslated() : text("none");
		kind.better = before != after;
		effects.push_back(kind);
		// 每周可招：已建的写当前增长；未建的写兵种基础增长（已建的升级加成要等建好才算得出，不写猜的数）
		Effect growth;
		growth.label = text("effect.growth");
		const int growthBefore = entry.built ? town->creatureGrowth(level) : 0;
		const int growthAfter = entry.built ? growthBefore : (after ? after->getGrowth() : 0);
		growth.before = std::to_string(growthBefore);
		growth.after = std::to_string(growthAfter);
		growth.better = growthAfter > growthBefore;
		if(!entry.built || !target)
			effects.push_back(growth);
	}
	if(target)
	{
		const TResources before = entry.built ? shownBuilding->produce : TResources();
		for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		{
			if(target->produce[resource] == before[resource])
				continue;
			Effect produce;
			produce.icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
			MetaString label = MetaString::createFromRawString(text("effect.produce"));
			label.replaceRawString(resource.toResource()->getNameTranslated());
			produce.label = label.toString(&GAME->translator());
			produce.before = std::to_string(before[resource]);
			produce.after = std::to_string(target->produce[resource]);
			produce.better = target->produce[resource] > before[resource];
			effects.push_back(produce);
		}
		if(target->getBase() == BuildingID::MAGES_GUILD_1)
		{
			Effect guild;
			guild.label = text("effect.guild");
			guild.before = entry.built ? WidgetLayout::chineseNumber(levelOf(shownBuilding)) : text("none");
			guild.after = WidgetLayout::chineseNumber(levelOf(target));
			guild.better = true;
			effects.push_back(guild);
		}
	}

	const JsonNode & effectNode = detail["effects"];
	int effectBottom = static_cast<int>(effectNode["y"].Integer());
	if(!effects.empty())
	{
		detailParts.push_back(makeLabel(effectNode["title"], Point(0, 0), text(target ? "effects" : "effectsMax"), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE));
		if(auto rule = InkHud::Sprite::read(effectNode["rule"]).create())
			detailParts.push_back(rule);
		const Point origin = WidgetLayout::point(effectNode, Point(0, 0));
		const int width = static_cast<int>(effectNode["w"].Integer());
		const int rowHeight = static_cast<int>(effectNode["rowHeight"].Integer());
		const int iconSize = static_cast<int>(effectNode["icon"].Integer());
		const EFonts font = WidgetLayout::font(effectNode["font"], FONT_SMALL);
		const int beforeRight = static_cast<int>(effectNode["beforeRight"].Integer());
		for(size_t i = 0; i < effects.size(); ++i)
		{
			const auto & effect = effects[i];
			const Point at = origin + Point(0, static_cast<int>(i) * rowHeight);
			if(effect.icon)
				detailParts.push_back(std::make_shared<CCoverImage>(effect.icon, Rect(at + Point(0, (rowHeight - iconSize) / 2), Point(iconSize, iconSize))));
			detailParts.push_back(std::make_shared<CLabel>(at.x + iconSize + 6, at.y + rowHeight / 2, font, ETextAlignment::CENTERLEFT, readColor(effectNode, Colors::WHITE), effect.label));
			if(target)
			{
				detailParts.push_back(std::make_shared<CLabel>(at.x + width - beforeRight, at.y + rowHeight / 2, font, ETextAlignment::CENTERRIGHT,
					WidgetLayout::color(effectNode["beforeColor"], Colors::WHITE), effect.before));
				const std::string after = effect.better ? effect.after + " " + text("better") : effect.after;
				detailParts.push_back(std::make_shared<CLabel>(at.x + width, at.y + rowHeight / 2, font, ETextAlignment::CENTERRIGHT,
					WidgetLayout::color(effect.better ? effectNode["betterColor"] : effectNode["afterColor"], Colors::WHITE), after));
			}
			else
				detailParts.push_back(std::make_shared<CLabel>(at.x + width, at.y + rowHeight / 2, font, ETextAlignment::CENTERRIGHT,
					WidgetLayout::color(effectNode["afterColor"], Colors::WHITE), effect.before));
		}
		effectBottom = origin.y + static_cast<int>(effects.size()) * rowHeight;
	}

	// 营建所需：紧跟在效果对比下面
	const JsonNode & costNode = detail["cost"];
	const int costTop = effects.empty() ? static_cast<int>(effectNode["y"].Integer()) - static_cast<int>(costNode["titleGap"].Integer())
		: effectBottom + static_cast<int>(costNode["gap"].Integer());
	const Point costOrigin(static_cast<int>(costNode["x"].Integer()), costTop);
	std::string hintKey;
	std::string shortage;
	if(target)
	{
		detailParts.push_back(makeLabel(costNode["title"], costOrigin, text("cost"), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE));
		if(auto rule = InkHud::Sprite::read(costNode["rule"]).create(costOrigin))
			detailParts.push_back(rule);
		const ResourceSet cost = town->getBuildingCost(target->bid);
		const int iconSize = static_cast<int>(costNode["icon"].Integer());
		const EFonts font = WidgetLayout::font(costNode["font"], FONT_SMALL);
		const int itemsY = costOrigin.y + static_cast<int>(costNode["itemsY"].Integer());
		int x = costOrigin.x;
		for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		{
			if(!cost[resource])
				continue;
			const int have = GAME->interface()->cb->getResourceAmount(resource);
			const bool enough = have >= cost[resource];
			auto icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
			detailParts.push_back(std::make_shared<CInkFitImage>(icon, Rect(x, itemsY, iconSize, iconSize), false));
			const std::string amount = TextOperations::formatMetric(cost[resource], 6);
			detailParts.push_back(std::make_shared<CLabel>(x + iconSize + 3, itemsY + iconSize / 2, font, ETextAlignment::CENTERLEFT,
				WidgetLayout::color(enough ? costNode["color"] : costNode["shortColor"], Colors::WHITE), amount));
			x += iconSize + 3 + textWidth(font, amount) + static_cast<int>(costNode["spacing"].Integer());
			if(!enough && shortage.empty())
			{
				MetaString line = MetaString::createFromRawString(text("shortage"));
				line.replaceRawString(resource.toResource()->getNameTranslated());
				line.replaceNumber(have);
				shortage = line.toString(&GAME->translator());
			}
		}
		switch(entry.state)
		{
			case EBuildingState::ALLOWED: hintKey = "hint.allowed"; break;
			case EBuildingState::NO_RESOURCES: hintKey = "hint.allowed"; break;
			case EBuildingState::CANT_BUILD_TODAY: hintKey = "hint.today"; break;
			case EBuildingState::PREREQUIRES:
			case EBuildingState::MISSING_BASE: hintKey = "hint.require"; break;
			default: hintKey = "hint.forbidden"; break;
		}
		const int shortageY = itemsY + iconSize + static_cast<int>(costNode["shortageGap"].Integer());
		int lineY = shortageY;
		if(!shortage.empty())
		{
			detailParts.push_back(makeLabel(costNode["shortage"], Point(costOrigin.x, lineY), shortage, FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE));
			lineY += static_cast<int>(costNode["lineStep"].Integer());
		}
		MetaString hint = MetaString::createFromRawString(text(hintKey));
		if(hintKey == "hint.require")
			hint.replaceRawString(requirementName(target));
		detailParts.push_back(makeLabel(costNode["hint"], Point(costOrigin.x, lineY), hint.toString(&GAME->translator()), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE));
	}
	else
		detailParts.push_back(makeLabel(costNode["hint"], costOrigin, text("hint.max"), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE));

	// 营建、进入两键
	const auto makeButton = [this](const JsonNode & node, const std::string & hint, std::function<void()> action, bool blocked)
	{
		if(!node.isStruct())
			return;
		auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point(0, 0)), AnimationPath::fromJson(node["image"]), CButton::tooltip(hint), action);
		if(node["text"].isString())
			button->setTextOverlay(text(node["text"].String()), WidgetLayout::font(node["font"], FONT_MEDIUM), WidgetLayout::color(node["color"], Colors::WHITE));
		button->block(blocked);
		detailParts.push_back(button);
	};
	const int index = selected;
	const bool canBuild = target && entry.state == EBuildingState::ALLOWED && GAME->interface()->playerID == town->tempOwner && GAME->interface()->makingTurn;
	MetaString buildHint = MetaString::createFromRawString(text("hint.build"));
	buildHint.replaceRawString(target ? target->getNameTranslated() : shownBuilding->getNameTranslated());
	makeButton(detail["build"], buildHint.toString(&GAME->translator()), [this, index](){ construct(index); }, !canBuild);
	MetaString enterHint = MetaString::createFromRawString(text("hint.enter"));
	enterHint.replaceRawString(shortName(shownBuilding));
	makeButton(detail["enter"], enterHint.toString(&GAME->translator()), [this, index](){ activate(index); }, !entry.built);
}

// ---------------- 竖匾 ----------------

void CInkTownScreen::buildPlaques()
{
	OBJECT_CONSTRUCTION;
	plaqueParts.clear();
	plaqueAreas.clear();
	const JsonNode & node = config["plaques"];
	if(!node.isStruct())
		return;

	const int width = static_cast<int>(node["w"].Integer());
	const int top = static_cast<int>(node["top"].Integer());
	const int bottom = static_cast<int>(node["bottom"].Integer());
	const int charStep = static_cast<int>(node["charStep"].Integer());
	const int markHeight = static_cast<int>(node["markH"].Integer());
	const int maxChars = node["maxChars"].isNumber() ? static_cast<int>(node["maxChars"].Integer()) : 5;
	const EFonts font = WidgetLayout::font(node["font"], FONT_MEDIUM);

	std::set<BuildingID> done;
	for(const auto & rect : scene->buildingRects())
	{
		const CBuilding * building = rect->getBuilding();
		if(!building || !hasScenePicture(*rect))
			continue;
		if(!done.insert(building->getBase()).second)
			continue;
		const int index = entryIndexFor(building);
		if(index < 0)
			continue;
		const auto & entry = entries[index];
		const bool on = index == selected;
		const bool mark = entry.built && entry.next && entry.state == EBuildingState::ALLOWED;

		auto chars = splitCharacters(shortName(building));
		if(static_cast<int>(chars.size()) > maxChars)
			chars.resize(maxChars);
		const int count = static_cast<int>(chars.size());
		const int height = top + count * charStep + bottom + (mark ? markHeight : 0);
		const Point anchor = plaqueAnchor(*rect) - pos.topLeft();
		const Rect area(anchor.x - width / 2, anchor.y, width, height);
		// 被展开的左右栏盖住的竖匾不画（也不能挡住栏里的点击）
		const Rect onScreen = area + pos.topLeft();
		if((!leftCollapsed && leftArea.intersectionTest(onScreen)) || (!rightCollapsed && rightArea.intersectionTest(onScreen)))
			continue;

		// 匾身：按字数、有无 ▲、是否选中取图（plaque-<字数>-<0|1>-<0|1>.png）
		const std::string body = boost::str(boost::format("%s-%d-%d-%d.png") % node["image"].String() % count % (mark ? 1 : 0) % (on ? 1 : 0));
		plaqueParts.push_back(std::make_shared<CPicture>(ImagePath::builtin(body), area.topLeft() + WidgetLayout::point(node["bodyOffset"], Point(0, 0))));
		for(int i = 0; i < count; ++i)
			plaqueParts.push_back(std::make_shared<CLabel>(area.x + width / 2, area.y + top + i * charStep + charStep / 2, font, ETextAlignment::CENTER,
				WidgetLayout::color(on ? node["onColor"] : node["color"], Colors::WHITE), chars[i]));
		if(mark && node["mark"].isStruct())
		{
			const JsonNode & markNode = node["mark"];
			plaqueParts.push_back(std::make_shared<CLabel>(area.x + width / 2, area.y + top + count * charStep + markHeight / 2, WidgetLayout::font(markNode["font"], FONT_TINY),
				ETextAlignment::CENTER, readColor(markNode, Colors::WHITE), text("plaque.mark")));
		}
		// 顶上的等级圆标
		const JsonNode & disk = node["disk"];
		if(auto diskImage = InkHud::Sprite::read(disk).create(area.topLeft()))
		{
			plaqueParts.push_back(diskImage);
			const Point center = diskImage->pos.center() - pos.topLeft();
			plaqueParts.push_back(std::make_shared<CLabel>(center.x, center.y, WidgetLayout::font(disk["font"], FONT_SMALL), ETextAlignment::CENTER,
				readColor(disk, Colors::WHITE), std::to_string(levelOf(building))));
		}
		const Rect hit = area.resize(2);
		std::string hint = shortName(building) + "　·　" + levelText(entry);
		plaqueParts.push_back(hotspot(hit, [this, index](){ clickBuilding(index); }, [this, index](){ showInfo(index); }, hint));
		plaqueAreas.push_back(hit + pos.topLeft());
	}
}

// ---------------- 情境菜单（右栏收起时） ----------------

void CInkTownScreen::buildMenu()
{
	OBJECT_CONSTRUCTION;
	menuParts.clear();
	menuArea = Rect();
	if(!menuShown || selected < 0)
		return;
	const JsonNode & node = config["menu"];
	const auto & entry = entries[selected];
	const int index = selected;

	struct Item
	{
		std::string label;
		std::string note;
		std::function<void()> action;
		bool enabled = true;
	};
	std::vector<Item> items;
	if(entry.built)
	{
		const BuildingID bid = entry.building->bid;
		if(bid.isDwelling())
		{
			const int level = BuildingID::getLevelIndexFromDwelling(bid);
			MetaString note = MetaString::createFromRawString(text("menu.recruitCount"));
			note.replaceNumber(town->creatures.at(level).first);
			items.push_back({text("menu.recruit"), note.toString(&GAME->translator()), [this, index](){ activate(index); }});
		}
		else
		{
			MetaString label = MetaString::createFromRawString(text("menu.enter"));
			label.replaceRawString(shortName(entry.building));
			items.push_back({label.toString(&GAME->translator()), "", [this, index](){ activate(index); }});
		}
	}
	if(const CBuilding * target = buildTarget(entry))
	{
		CTownBuildingList::Entry next = entry;
		next.building = target;
		next.built = true;
		MetaString label = MetaString::createFromRawString(text(entry.built ? "menu.upgrade" : "menu.build"));
		label.replaceRawString(entry.built ? levelText(next) : target->getNameTranslated());
		const bool allowed = entry.state == EBuildingState::ALLOWED && GAME->interface()->makingTurn;
		items.push_back({label.toString(&GAME->translator()), "", [this, index](){ construct(index); }, allowed});
	}
	items.push_back({text("menu.info"), "", [this, index](){ showInfo(index); }});

	// 菜单排在选中建筑竖匾右边；竖匾没有（未建）时排在画面上建筑的位置旁
	Point anchor = WidgetLayout::point(node["fallback"], Point(600, 200));
	for(const auto & rect : scene->buildingRects())
		if(rect->getBuilding() && entryIndexFor(rect->getBuilding()) == index && hasScenePicture(*rect))
			anchor = plaqueAnchor(*rect) - pos.topLeft();
	const Point itemSize(static_cast<int>(node["w"].Integer()), static_cast<int>(node["h"].Integer()));
	const int gap = static_cast<int>(node["gap"].Integer());
	Point origin = anchor + WidgetLayout::point(node["offset"], Point(40, 0));
	const JsonNode & card = node["card"];
	const Point cardSize(static_cast<int>(card["w"].Integer()), static_cast<int>(card["h"].Integer()));
	const int totalHeight = static_cast<int>(items.size()) * (itemSize.y + gap) + cardSize.y;
	// 放不下就往左、往上挪，保证整块在画面里
	const Rect bounds = WidgetLayout::rect(node["bounds"], Rect(0, 0, pos.w, pos.h));
	if(origin.x + std::max(itemSize.x, cardSize.x) > bounds.x + bounds.w)
		origin.x = anchor.x - static_cast<int>(node["offset"]["x"].Integer()) - std::max(itemSize.x, cardSize.x);
	origin.y = std::clamp(origin.y, bounds.y, std::max(bounds.y, bounds.y + bounds.h - totalHeight));

	for(size_t i = 0; i < items.size(); ++i)
	{
		const auto & item = items[i];
		const Rect area(origin + Point(0, static_cast<int>(i) * (itemSize.y + gap)), itemSize);
		const bool first = i == 0;
		if(auto plate = InkHud::Sprite::read(first ? node["itemOn"] : node["item"]).create(area.topLeft()))
			menuParts.push_back(plate);
		const EFonts font = WidgetLayout::font(node["font"], FONT_MEDIUM);
		const ColorRGBA color = WidgetLayout::color(item.enabled ? node["color"] : node["disabledColor"], Colors::WHITE);
		if(item.note.empty())
			menuParts.push_back(std::make_shared<CLabel>(area.center().x, area.center().y, font, ETextAlignment::CENTER, color, item.label));
		else
		{
			const EFonts noteFont = WidgetLayout::font(node["noteFont"], FONT_TINY);
			const int total = textWidth(font, item.label) + 6 + textWidth(noteFont, item.note);
			const int left = area.center().x - total / 2;
			menuParts.push_back(std::make_shared<CLabel>(left, area.center().y, font, ETextAlignment::CENTERLEFT, color, item.label));
			menuParts.push_back(std::make_shared<CLabel>(left + textWidth(font, item.label) + 6, area.center().y, noteFont, ETextAlignment::CENTERLEFT,
				WidgetLayout::color(node["noteColor"], Colors::WHITE), item.note));
		}
		if(item.enabled)
		{
			auto action = item.action;
			menuParts.push_back(hotspot(area, [this, action]()
			{
				menuShown = false;
				buildMenu();
				redraw();
				action();
			}, nullptr, item.label));
		}
	}

	// 说明卡：建筑名 · 级 + 说明
	const Point cardAt = origin + Point(0, static_cast<int>(items.size()) * (itemSize.y + gap));
	if(auto cardImage = InkHud::Sprite::read(card).create(cardAt))
		menuParts.push_back(cardImage);
	{
		std::string title = shortName(entry.building) + "　·　" + levelText(entry);
		menuParts.push_back(makeLabel(card["title"], cardAt, title, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE));
		const JsonNode & body = card["text"];
		const CBuilding * described = buildTarget(entry) ? buildTarget(entry) : entry.building;
		menuParts.push_back(std::make_shared<CTextBox>(described->getDescriptionTranslated(), WidgetLayout::rect(body, Rect(8, 24, cardSize.x - 16, cardSize.y - 30)) + cardAt, 0,
			WidgetLayout::font(body["font"], FONT_TINY), ETextAlignment::TOPLEFT, readColor(body, Colors::WHITE)));
	}
	menuArea = Rect(origin, Point(std::max(itemSize.x, cardSize.x), totalHeight)) + pos.topLeft();
}

// ---------------- 底栏 ----------------

void CInkTownScreen::buildBottom()
{
	OBJECT_CONSTRUCTION;
	bottomParts.clear();

	// 行名（驻守、来访）
	for(const auto & label : config["rowLabels"].Vector())
		bottomParts.push_back(makeLabel(label, Point(0, 0), text(label["text"].String()), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE));

	// 快捷入口：圆盘（可叠建筑缩略图）+ 名；建筑没建时灰掉
	const JsonNode & shortcuts = config["shortcuts"];
	const Point origin = WidgetLayout::point(shortcuts, Point(0, 0));
	const int step = static_cast<int>(shortcuts["step"].Integer());
	const auto & items = shortcuts["items"].Vector();
	for(size_t i = 0; i < items.size(); ++i)
	{
		const JsonNode & item = items[i];
		const Point at = origin + Point(step * static_cast<int>(i), 0);
		const std::string action = item["action"].String();
		BuildingID building = BuildingID::NONE;
		std::function<void()> callback;
		bool available = true;
		if(action == "hall")
		{
			building = BuildingID(BuildingID::VILLAGE_HALL + town->hallLevel());
			callback = [this](){ scene->enterTownHall(); };
		}
		else if(action == "recruit")
		{
			building = BuildingID::DWELL_LVL_1;
			callback = [this](){ scene->enterToTheQuickRecruitmentWindow(); };
		}
		else if(action == "market")
		{
			building = BuildingID::MARKETPLACE;
			available = town->hasBuilt(BuildingID::MARKETPLACE);
			callback = [this](){ scene->enterAnyMarket(); };
		}
		else if(action == "mageGuild")
		{
			building = BuildingID(BuildingID::MAGES_GUILD_1 + std::max(0, town->mageGuildLevel() - 1));
			available = town->hasBuilt(BuildingID::MAGES_GUILD_1);
			callback = [this](){ scene->buildingClicked(BuildingID(BuildingID::MAGES_GUILD_1 + std::max(0, town->mageGuildLevel() - 1))); };
		}
		else if(action == "tavern")
		{
			building = BuildingID::TAVERN;
			available = town->hasBuilt(BuildingID::TAVERN);
			callback = [this](){ GAME->interface()->showTavernWindow(town, nullptr, QuestionID::NONE); };
		}
		if(auto plate = InkHud::Sprite::read(item["plate"]).create(at))
			bottomParts.push_back(plate);
		// 布局给了 "thumb" 才在圆盘上叠建筑缩略图；没给时圆盘图自带图案
		const CStructure * structure = nullptr;
		if(!shortcuts["thumb"].isNull() && building != BuildingID::NONE && town->getTown()->buildings.count(building))
		{
			const CBuilding * shown = town->getTown()->buildings.at(building).get();
			structure = scene->displayedStructure(shown);
			if(!structure)
				structure = anyStructure(building);
		}
		if(auto image = structureImage(structure))
			bottomParts.push_back(std::make_shared<CInkFitImage>(image, WidgetLayout::rect(shortcuts["thumb"], Rect(8, 8, 50, 38)) + at, false));
		if(!available)
			if(auto veil = InkHud::Sprite::read(shortcuts["veil"]).create(at))
				bottomParts.push_back(veil);
		const std::string label = text(item["label"].String());
		const JsonNode & labelNode = shortcuts["label"];
		const Point labelAt = at + WidgetLayout::point(labelNode, Point(0, 0));
		bottomParts.push_back(std::make_shared<CLabel>(labelAt.x, labelAt.y, WidgetLayout::font(labelNode["font"], FONT_SMALL), ETextAlignment::CENTER,
			WidgetLayout::color(available ? labelNode["color"] : labelNode["dimColor"], Colors::WHITE), label));
		const Rect hit(at, Point(static_cast<int>(shortcuts["w"].Integer()), static_cast<int>(shortcuts["h"].Integer())));
		bottomParts.push_back(hotspot(hit, available ? callback : std::function<void()>(), nullptr, label));
	}

	// 本周可招：已建兵营的兵种头像 + 可招人数 + 名，点头像打开该兵营
	const JsonNode & weekly = config["weekly"];
	if(!weekly.isStruct())
		return;
	bottomParts.push_back(makeLabel(weekly["title"], Point(0, 0), text("weekly.title"), FONT_MEDIUM, ETextAlignment::TOPLEFT, Colors::WHITE));
	{
		const int day = GAME->interface()->cb->getCalendar().getDayOfWeek();
		MetaString note = MetaString::createFromRawString(text("weekly.note"));
		note.replaceRawString(WidgetLayout::chineseNumber(8 - day));
		bottomParts.push_back(makeLabel(weekly["note"], Point(0, 0), note.toString(&GAME->translator()), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE));
	}
	const Point first = WidgetLayout::point(weekly, Point(0, 0));
	const int size = static_cast<int>(weekly["size"].Integer());
	const int weeklyStep = static_cast<int>(weekly["step"].Integer());
	const int maxShown = static_cast<int>(weekly["max"].Integer());
	const auto & frames = weekly["frames"].Vector();
	const int inset = static_cast<int>(weekly["inset"].Integer());
	int shown = 0;
	std::string names;
	for(int level = 0; level < static_cast<int>(town->creatures.size()) && shown < maxShown; ++level)
	{
		const auto & tier = town->creatures[level];
		if(tier.second.empty())
			continue;
		const CCreature * creature = tier.second.back().toCreature();
		const int available = tier.first;
		const Point at = first + Point(weeklyStep * shown, 0);
		// 格底按阶位换色：修仙兵种按境界，其余按等级折算（同 InkHud::stackTier）
		const auto cultivation = CreatureCultivation::of(creature);
		const int realm = cultivation.isCultivator() && cultivation.realm >= 1 ? std::clamp(cultivation.realm, 1, 5) : std::clamp(creature->getLevel() - 1, 1, 5);
		if(realm < static_cast<int>(frames.size()) && frames[realm].isString())
			bottomParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[realm]), at));
		auto face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		bottomParts.push_back(std::make_shared<CCoverImage>(face, Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		if(available == 0)
			if(auto veil = InkHud::Sprite::read(weekly["veil"]).create(at))
				bottomParts.push_back(veil);
		const JsonNode & count = weekly["count"];
		const Point countAt = at + Point(size, size) + WidgetLayout::point(count, Point(-3, -2));
		bottomParts.push_back(std::make_shared<CLabel>(countAt.x, countAt.y, WidgetLayout::font(count["font"], FONT_SMALL), ETextAlignment::BOTTOMRIGHT, readColor(count, Colors::WHITE), std::to_string(available)));
		MetaString hint = MetaString::createFromRawString(text("weekly.hint"));
		hint.replaceRawString(creature->getNamePluralTranslated());
		hint.replaceNumber(available);
		bottomParts.push_back(hotspot(Rect(at, Point(size, size)), [this, level](){ scene->enterDwelling(level); }, nullptr, hint.toString(&GAME->translator())));
		const JsonNode & nameNode = weekly["names"];
		const Point nameAt = at + Point(size / 2, 0) + WidgetLayout::point(nameNode, Point(0, size + 4));
		bottomParts.push_back(std::make_shared<CLabel>(nameAt.x, nameAt.y, WidgetLayout::font(nameNode["font"], FONT_TINY), ETextAlignment::TOPCENTER, readColor(nameNode, Colors::WHITE),
			creature->getNamePluralTranslated(), weeklyStep - 2));
		++shown;
	}

	// 招收：快速招收窗
	const JsonNode & recruit = config["quickRecruit"];
	if(recruit.isStruct())
	{
		auto button = std::make_shared<CButton>(WidgetLayout::point(recruit, Point(0, 0)), AnimationPath::fromJson(recruit["image"]), CButton::tooltip(text("hint.quickRecruit")),
			[this](){ scene->enterToTheQuickRecruitmentWindow(); }, EShortcut::TOWN_OPEN_RECRUITMENT);
		if(recruit["text"].isString())
			button->setTextOverlay(text(recruit["text"].String()), WidgetLayout::font(recruit["font"], FONT_MEDIUM), WidgetLayout::color(recruit["color"], Colors::WHITE));
		bottomParts.push_back(button);
	}
}

// ---------------- 收起后的边签 ----------------

void CInkTownScreen::buildEdgeTabs()
{
	OBJECT_CONSTRUCTION;
	// 边签：收起时出现、展开时消失
	edgeParts.clear();
	edgeAreas.clear();
	static const std::array<std::pair<const char *, bool>, 2> sides = {{ {"left", true}, {"right", false} }};
	for(const auto & [key, left] : sides)
	{
		const JsonNode & node = config["edgeTabs"][key];
		const bool collapsed = left ? leftCollapsed : rightCollapsed;
		if(!collapsed || !node.isStruct())
			continue;
		const Rect area = WidgetLayout::rect(node["area"], Rect());
		if(auto image = InkHud::Sprite::read(node).create())
			edgeParts.push_back(image);
		// 边签字可以画在图里（不写 text），也可以由引擎竖排写
		auto chars = node["text"].isString() ? splitCharacters(text(node["text"].String())) : std::vector<std::string>();
		const JsonNode & label = node["label"];
		const Point start = WidgetLayout::point(label, Point(area.x + area.w / 2, area.y + 12));
		const int step = static_cast<int>(label["step"].Integer());
		for(size_t i = 0; i < chars.size(); ++i)
			edgeParts.push_back(std::make_shared<CLabel>(start.x, start.y + step * static_cast<int>(i), WidgetLayout::font(label["font"], FONT_MEDIUM), ETextAlignment::CENTER,
				readColor(label, Colors::WHITE), chars[i]));
		const bool isLeft = left;
		edgeParts.push_back(hotspot(area, [this, isLeft](){ setCollapsed(isLeft, false); }, nullptr, text(isLeft ? "expand.side" : "expand.detail")));
		// 边签也挡画面
		edgeAreas.push_back(area + pos.topLeft());
	}
}

// ---------------- 营建页窗口 ----------------

CInkHallWindow::CInkHallWindow(CCastleInterface * owner, const CGTownInstance * town, const JsonNode & layout)
	: CWindowObject(PLAYER_COLORED, ImagePath::fromJson(layout["background"]))
{
	OBJECT_CONSTRUCTION;
	const auto text = [](const std::string & key){ return LIBRARY->generaltexth->translate("vcmi.inkTown." + key); };

	const JsonNode & backNode = layout["back"];
	back = std::make_shared<CButton>(WidgetLayout::point(backNode, Point(0, 0)), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(text("hall.back")),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL);
	parts.push_back(makeLabel(layout["title"], Point(0, 0), text("hall.title"), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE));
	MetaString subtitle = MetaString::createFromRawString(text("hall.subtitle"));
	subtitle.replaceRawString(GAME->translator().translate(town->getNameTextID()));
	parts.push_back(makeLabel(layout["subtitle"], Point(0, 0), subtitle.toString(&GAME->translator()), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE));

	// 资源：灵石在前，其余按编号
	const JsonNode & resources = layout["resources"];
	const int iconSize = static_cast<int>(resources["icon"].Integer());
	const EFonts font = WidgetLayout::font(resources["font"], FONT_SMALL);
	int x = static_cast<int>(resources["x"].Integer());
	const int y = static_cast<int>(resources["y"].Integer());
	std::vector<GameResID> order = {EGameResID::GOLD};
	for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		if(resource != EGameResID::GOLD)
			order.push_back(resource);
	for(const auto & resource : order)
	{
		auto icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
		parts.push_back(std::make_shared<CInkFitImage>(icon, Rect(x, y, iconSize, iconSize), false));
		const std::string amount = TextOperations::formatMetric(GAME->interface()->cb->getResourceAmount(resource), 6);
		parts.push_back(std::make_shared<CLabel>(x + iconSize + 3, y + iconSize / 2, font, ETextAlignment::CENTERLEFT, WidgetLayout::color(resources["color"], Colors::WHITE), amount));
		x += iconSize + 3 + textWidth(font, amount) + static_cast<int>(resources["gap"].Integer());
	}

	// 营建页本体；营建后、返回时关窗（排到事件分发之后，免得关窗时还在按钮回调里）
	screen = std::make_shared<CInkTownScreen>(owner, town, owner->builds.get(), layout["screen"], [this]()
	{
		ENGINE->dispatchMainThread([this](){ close(); });
	});
}
