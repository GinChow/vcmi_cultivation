/*
 * CInkBlackMarketWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkBlackMarketWindow.h"

#include "InfoWindows.h"
#include "InkTownWidgets.h"
#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../adventureMap/InkHud.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/GameSettings.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/callback/Calendar.h"
#include "../../lib/entities/artifact/ArtifactUtils.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/artifact/CArtifactInstance.h"
#include "../../lib/entities/artifact/EArtifactClass.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGMarket.h"
#include "../../lib/mapObjects/IMarket.h"
#include "../../lib/networkPacks/ArtifactLocation.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

namespace
{
/// 游商密市水墨布局：gameWindows.json "blackMarket"."ink"（概念图 46，整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["blackMarket"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkBlackMarket." + key);
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(std::lround(node.Float())) : fallback;
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & offset = Point(), ETextAlignment alignment = ETextAlignment::TOPLEFT,
	const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

std::shared_ptr<CMultiLineLabel> paragraph(const JsonNode & node, const std::string & text, const Point & offset = Point())
{
	return std::make_shared<CMultiLineLabel>(Rect(WidgetLayout::point(node, Point()) + offset, Point(number(node["w"], 200), number(node["h"], 40))),
		WidgetLayout::font(node["font"], FONT_TINY), WidgetLayout::alignment(node["alignment"], ETextAlignment::TOPLEFT), WidgetLayout::color(node["color"], Colors::WHITE), text);
}

std::string thousands(int64_t value)
{
	std::string digits = std::to_string(value < 0 ? -value : value);
	for(int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
		digits.insert(i, ",");
	return value < 0 ? "-" + digits : digits;
}

std::string format(const std::string & key, const std::vector<std::string> & strings, const std::vector<int> & numbers = {})
{
	MetaString text = MetaString::createFromRawString(inkText(key));
	for(const auto & s : strings)
		text.replaceRawString(s);
	for(int n : numbers)
		text.replaceNumber(n);
	return text.toString(&GAME->translator());
}

/// 品级：凡器 0、灵器 1、宝器 2、仙器 3、奇物（特殊）4（与储物袋、祭坛同一分法）
int gradeOf(const CArtifact * type)
{
	switch(type->aClass)
	{
		case EArtifactClass::ART_TREASURE: return 0;
		case EArtifactClass::ART_MINOR: return 1;
		case EArtifactClass::ART_MAJOR: return 2;
		case EArtifactClass::ART_RELIC: return 3;
		default: return 4;
	}
}

const JsonNode & pick(const JsonNode & list, int index)
{
	static const JsonNode empty;
	const auto & vector = list.Vector();
	return index >= 0 && index < static_cast<int>(vector.size()) ? vector[index] : empty;
}

std::shared_ptr<IImage> artifactIcon(const CArtifact * type)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("artifact"), type->getIconIndex(), 0, EImageBlitMode::COLORKEY);
}

std::shared_ptr<IImage> resourceIcon(GameResID resource)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("RESOUR82"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
}

/// 法宝功效：模组说明写成“{名}”、空行、“部位 · 品级　功效”、再几行功效，右栏上面已有名字与部位品级，
/// 这里去掉抬头与“部位 · 品级”（同一行全角空格后的功效留下）；原版那种“{名}”、空行、一段说明的只去掉抬头
std::string effectText(const CArtifact * type)
{
	std::vector<std::string> lines;
	boost::split(lines, type->getDescriptionTranslated(), boost::is_any_of("\n"));
	size_t first = 0;
	if(first < lines.size() && boost::starts_with(lines[first], "{") && boost::ends_with(lines[first], "}"))
		first++;
	while(first < lines.size() && boost::trim_copy(lines[first]).empty())
		first++;
	std::vector<std::string> body(lines.begin() + std::min(first, lines.size()), lines.end());
	static const std::string wideSpace = "\u3000";
	if(!body.empty() && body.front().find(" · ") != std::string::npos)
	{
		const size_t cut = body.front().find(wideSpace);
		if(cut != std::string::npos)
			body.front() = boost::trim_copy(body.front().substr(cut + wideSpace.size()));
		else
			body.erase(body.begin());
	}
	return boost::trim_copy(boost::join(body, "\n"));
}

/// 能穿的第一个身上槽（不算储物袋）；穿不了返回 PRE_FIRST
ArtifactPosition firstWornSlot(const CArtifact * type)
{
	const auto & possible = type->getPossibleSlots();
	const auto it = possible.find(ArtBearer::HERO);
	if(it == possible.end())
		return ArtifactPosition::PRE_FIRST;
	for(const auto & slot : it->second)
		if(ArtifactUtils::isSlotEquipment(slot))
			return slot;
	return ArtifactPosition::PRE_FIRST;
}

/// “部位 · 品级”，部位与品级文字和储物袋共用（vcmi.inkBag.slot.* / grade.*）
std::string slotGradeText(const CArtifact * type)
{
	const ArtifactPosition slot = firstWornSlot(type);
	const std::string slotText = LIBRARY->generaltexth->translate(slot == ArtifactPosition::PRE_FIRST ? std::string("vcmi.inkBag.slot.none")
		: "vcmi.inkBag.slot." + std::to_string(slot.num));
	return slotText + " · " + LIBRARY->generaltexth->translate("vcmi.inkBag.grade." + std::to_string(gradeOf(type)));
}

/// 买下后要穿到哪一格：先找空着的能穿槽，没有就找能换下的（锁住的组合件槽不算）；穿不了返回 PRE_FIRST（同储物袋“穿上”）
ArtifactPosition equipTarget(const CGHeroInstance * hero, const CArtifact * type)
{
	const auto & possible = type->getPossibleSlots();
	const auto it = possible.find(ArtBearer::HERO);
	if(it == possible.end())
		return ArtifactPosition::PRE_FIRST;
	const auto & unmovable = ArtifactUtils::unmovableSlots();
	ArtifactPosition swapSlot = ArtifactPosition::PRE_FIRST;
	for(const auto & slot : it->second)
	{
		if(!ArtifactUtils::isSlotEquipment(slot) || std::find(unmovable.begin(), unmovable.end(), slot) != unmovable.end())
			continue;
		if(!type->canBePutAt(hero, slot, true))
			continue;
		if(hero->isPositionFree(slot))
			return slot;
		const auto * info = hero->getSlot(slot);
		if(swapSlot == ArtifactPosition::PRE_FIRST && info && !info->locked)
			swapSlot = slot;
	}
	return swapSlot;
}
}

bool CInkBlackMarketWindow::open(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode)
{
	if(!inkLayout().isStruct() || mode != EMarketMode::RESOURCE_ARTIFACT || !dynamic_cast<const CGBlackMarket *>(market))
		return false;
	ENGINE->windows().createAndPushWindow<CInkBlackMarketWindow>(market, hero, onClosed);
	return true;
}

CInkBlackMarketWindow::CInkBlackMarketWindow(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed)
	: CWindowObject(PLAYER_COLORED, ImagePath::fromJson(inkLayout()["background"]))
	, market(market)
	, hero(hero)
	, onClosed(onClosed)
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_RETURN));
	const JsonNode & leaveNode = layout["leave"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(leaveNode, Point()), AnimationPath::fromJson(leaveNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	build();
}

CInkBlackMarketWindow::~CInkBlackMarketWindow()
{
	*alive = false;
}

std::function<void()> CInkBlackMarketWindow::guarded(std::function<void()> action)
{
	std::weak_ptr<bool> token = alive;
	return [token, action]()
	{
		if(auto live = token.lock(); live && *live)
			action();
	};
}

std::vector<ArtifactID> CInkBlackMarketWindow::shelf() const
{
	if(const auto * blackMarket = dynamic_cast<const CGBlackMarket *>(market))
		return blackMarket->artifacts;
	return {};
}

int CInkBlackMarketWindow::priceOf(const ArtifactID & id) const
{
	int price = 0;
	int amount = 0;
	market->getOffer(GameResID(EGameResID::GOLD).getNum(), id.getNum(), price, amount, EMarketMode::RESOURCE_ARTIFACT);
	return price;
}

void CInkBlackMarketWindow::updateResources()
{
	settlePending();
	build();
}

void CInkBlackMarketWindow::updateArtifacts()
{
	settlePending();
	build();
}

void CInkBlackMarketWindow::updateGarrisons()
{
	settlePending();
	build();
}

bool CInkBlackMarketWindow::holdsGarrison(const CArmedInstance * army)
{
	return army == hero;
}

void CInkBlackMarketWindow::tick(uint32_t msPassed)
{
	if(settlePending())
		build();
}

void CInkBlackMarketWindow::close()
{
	auto callback = onClosed;
	CWindowObject::close();
	if(callback)
		callback();
}

void CInkBlackMarketWindow::build()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	const auto goods = shelf();
	// 选中的卖掉了（或还没选）：改选第一件还在的
	if(selected < 0 || selected >= static_cast<int>(goods.size()) || goods[selected] == ArtifactID::NONE)
	{
		selected = -1;
		for(int i = 0; i < static_cast<int>(goods.size()); ++i)
			if(goods[i] != ArtifactID::NONE)
			{
				selected = i;
				break;
			}
	}
	buildStock();
	buildShelf();
	buildDetail();
	redraw();
}

/// 标题旁换货日子与左栏宗门库房各项资源
void CInkBlackMarketWindow::buildStock()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	// 换货周期按规则读：0 = 开局那批卖完不补
	const int period = GAME->interface()->cb->getSettings().getInteger(EGameSettings::MARKETS_BLACK_MARKET_RESTOCK_PERIOD);
	if(period > 0)
	{
		const int day = GAME->interface()->cb->getCalendar().getCurrentDay();
		const int left = period - (day - 1) % period;
		// 一月 4 周 28 日：周期正好一个月就写“每月初一换货”，别的周期照写几日
		const bool monthly = period == 28;
		parts.push_back(label(layout["subtitle"], monthly ? format("subtitleMonthly", {}, {left}) : format("subtitle", {}, {period, left})));
		parts.push_back(label(layout["shelfNote"], inkText("shelfNote")));
		parts.push_back(paragraph(layout["footnote"], inkText("footnote")));
	}
	else
	{
		parts.push_back(label(layout["subtitle"], inkText("subtitleOnce")));
		parts.push_back(label(layout["shelfNote"], inkText("shelfNoteOnce")));
		parts.push_back(paragraph(layout["footnote"], inkText("footnoteOnce")));
	}

	const JsonNode & stock = layout["stock"];
	const int iconSize = number(stock["size"], 19);
	const auto & order = stock["order"].Vector();
	const int cols = number(stock["cols"], 2);
	const int count = static_cast<int>(LIBRARY->resourceTypeHandler->getAllObjects().size());
	int index = 0;
	for(const auto & entry : order)
	{
		const GameResID resource(static_cast<int>(entry.Integer()));
		if(resource.getNum() >= count)
			continue;
		const Point at(number(stock["x"]) + number(stock["stepX"]) * (index % cols), number(stock["y"]) + static_cast<int>(std::lround(stock["stepY"].Float() * (index / cols))));
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(resource), Rect(at, Point(iconSize, iconSize)), false));
		parts.push_back(label(stock["name"], resource.toResource()->getNameTranslated(), at));
		const JsonNode & valueColor = resource == EGameResID::GOLD ? stock["value"]["goldColor"] : stock["value"]["color"];
		parts.push_back(label(stock["value"], thousands(GAME->interface()->cb->getResourceAmount(resource)), at, ETextAlignment::TOPLEFT, valueColor));
		index++;
	}
}

/// 货架 4×2：每格法宝图、名字（按品级上色）、部位品级、灵石价；买走的写“已售”，灵石不够的价钱转朱砂
void CInkBlackMarketWindow::buildShelf()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & cards = inkLayout()["cards"];
	const auto goods = shelf();
	const int cols = number(cards["cols"], 4);
	const int width = number(cards["w"], 100);
	const int gold = GAME->interface()->cb->getResourceAmount(EGameResID::GOLD);
	for(int i = 0; i < static_cast<int>(goods.size()) && i < cols * number(cards["rows"], 2); ++i)
	{
		const Point at(number(cards["x"]) + static_cast<int>(std::lround(cards["stepX"].Float() * (i % cols))),
			number(cards["y"]) + static_cast<int>(std::lround(cards["stepY"].Float() * (i / cols))));
		const bool sold = goods[i] == ArtifactID::NONE;
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(i == selected ? cards["on"] : cards["off"]), at));
		const JsonNode & icon = cards["icon"];
		const Point iconAt = at + WidgetLayout::point(icon, Point());
		const int size = number(icon["size"], 61);
		const int inset = number(icon["inset"], 4);
		const Point center(at.x + width / 2, at.y);
		if(sold)
		{
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(icon["sold"]), iconAt));
			parts.push_back(label(cards["sold"], inkText("sold"), center, ETextAlignment::TOPCENTER));
			parts.push_back(label(cards["soldNote"], inkText("soldNote"), center, ETextAlignment::TOPCENTER));
			continue;
		}
		const CArtifact * type = goods[i].toArtifact();
		const int grade = gradeOf(type);
		const JsonNode & frame = pick(icon["frames"], grade);
		if(frame.isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), iconAt));
		parts.push_back(std::make_shared<CCoverImage>(artifactIcon(type), Rect(iconAt + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		parts.push_back(label(cards["name"], type->getNameTranslated(), center, ETextAlignment::TOPCENTER, pick(cards["name"]["colors"], grade)));
		parts.push_back(label(cards["kind"], slotGradeText(type), center, ETextAlignment::TOPCENTER));

		// 价钱：灵石图 + 数，整组居中；不够时转朱砂并注一行
		const int price = priceOf(goods[i]);
		const bool short_ = price > gold;
		const JsonNode & priceNode = cards["price"];
		const int coin = number(priceNode["size"], 17);
		auto value = label(priceNode, thousands(price), Point(), ETextAlignment::TOPLEFT, short_ ? priceNode["shortColor"] : (i == selected ? priceNode["selectedColor"] : priceNode["color"]));
		const int gap = number(priceNode["gap"], 3);
		const int rowW = coin + gap + static_cast<int>(value->getWidth());
		const int left = center.x - rowW / 2;
		const int y = at.y + number(priceNode["y"]);
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(EGameResID::GOLD), Rect(Point(left, y), Point(coin, coin)), false));
		value->moveTo(pos.topLeft() + Point(left + coin + gap, y + number(priceNode["textDy"])));
		parts.push_back(value);
		if(short_)
			parts.push_back(label(cards["short"], inkText("short"), center, ETextAlignment::TOPCENTER));

		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(width, number(cards["h"], 156))),
			guarded([this, i]()
			{
				if(selected == i)
					return;
				selected = i;
				build();
			}),
			[type]()
			{
				CRClickPopup::createAndPush(type->getDescriptionTranslated(), std::make_shared<CComponent>(ComponentType::ARTIFACT, type->getId()));
			}));
	}
}

/// 右栏：选中那件的大图、名字、部位品级、套装、功效；和身上同部位那件比；价钱与买后余；“买下即穿上”；“买下”
void CInkBlackMarketWindow::buildDetail()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & detail = layout["detail"];
	const auto goods = shelf();
	const int gold = GAME->interface()->cb->getResourceAmount(EGameResID::GOLD);

	const JsonNode & buyNode = layout["buy"];
	auto buyButton = std::make_shared<CButton>(WidgetLayout::point(buyNode, Point()), AnimationPath::fromJson(buyNode["image"]), CButton::tooltip(),
		guarded([this](){ buy(); }), EShortcut::MARKET_DEAL);
	parts.push_back(buyButton);

	if(selected < 0)
	{
		buyButton->block(true);
		parts.push_back(paragraph(detail["empty"], inkText("allSold")));
		return;
	}
	const CArtifact * type = goods[selected].toArtifact();
	const int grade = gradeOf(type);

	// 大图、名字、部位品级、套装
	const JsonNode & icon = detail["icon"];
	const Point iconAt = WidgetLayout::point(icon, Point());
	const int size = number(icon["size"], 72);
	const int inset = number(icon["inset"], 5);
	if(const JsonNode & frame = pick(icon["frames"], grade); frame.isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), iconAt));
	parts.push_back(std::make_shared<CCoverImage>(artifactIcon(type), Rect(iconAt + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
	parts.push_back(label(detail["name"], type->getNameTranslated(), Point(), ETextAlignment::TOPLEFT, pick(detail["name"]["colors"], grade)));
	parts.push_back(label(detail["kind"], slotGradeText(type)));
	if(!type->getPartOf().empty())
	{
		const CArtifact * set = *type->getPartOf().begin();
		parts.push_back(label(detail["set"], format("set", {set->getNameTranslated()}, {static_cast<int>(set->getConstituents().size())})));
	}
	parts.push_back(paragraph(detail["description"], effectText(type)));

	// 和身上比：修士头像、现穿那件（或空着 / 穿不了），下写买下后会怎样
	const JsonNode & compare = detail["compare"];
	const JsonNode & faceNode = compare["face"];
	const int faceSize = number(faceNode["size"], 31);
	if(auto face = InkHud::loadRoundFace(faceNode["dir"].String(), hero))
		parts.push_back(std::make_shared<CCoverImage>(face, Rect(WidgetLayout::point(faceNode, Point()), Point(faceSize, faceSize)), true));
	const std::string heroName = GAME->translator().translate(hero->getNameTextID());
	const ArtifactPosition target = equipTarget(hero, type);
	const CArtifactInstance * worn = target != ArtifactPosition::PRE_FIRST ? hero->getArt(target) : nullptr;
	const int cap = LIBRARY->engineSettings()->getInteger(EGameSettings::HEROES_BACKPACK_CAP);
	const int freeCells = cap > 0 ? cap - static_cast<int>(hero->artifactsInBackpack.size()) : -1;
	std::string outcome;
	if(target == ArtifactPosition::PRE_FIRST)
	{
		parts.push_back(label(compare["who"], format("wearNone", {heroName})));
		outcome = inkText("outcomeBag");
	}
	else if(!worn)
	{
		parts.push_back(label(compare["who"], format("wearEmpty", {heroName})));
		outcome = wear ? inkText("outcomeFree") : inkText("outcomeBag");
	}
	else
	{
		parts.push_back(label(compare["who"], format("wearing", {heroName})));
		const JsonNode & wornIcon = compare["icon"];
		const Point wornAt = WidgetLayout::point(wornIcon, Point());
		const int wornSize = number(wornIcon["size"], 36);
		const int wornInset = number(wornIcon["inset"], 3);
		const CArtifact * wornType = worn->getType();
		if(const JsonNode & frame = pick(wornIcon["frames"], gradeOf(wornType)); frame.isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), wornAt));
		parts.push_back(std::make_shared<CCoverImage>(artifactIcon(wornType), Rect(wornAt + Point(wornInset, wornInset), Point(wornSize - wornInset * 2, wornSize - wornInset * 2))));
		parts.push_back(label(compare["name"], wornType->getNameTranslated(), Point(), ETextAlignment::TOPLEFT, pick(compare["name"]["colors"], gradeOf(wornType))));
		parts.push_back(label(compare["kind"], slotGradeText(wornType)));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(wornAt, Point(wornSize, wornSize)), [](){}, [wornType]()
		{
			CRClickPopup::createAndPush(wornType->getDescriptionTranslated(), std::make_shared<CComponent>(ComponentType::ARTIFACT, wornType->getId()));
		}));
		if(!wear)
			outcome = inkText("outcomeBag");
		else if(freeCells < 0)
			outcome = format("outcomeSwapFree", {wornType->getNameTranslated()});
		else
			outcome = format("outcomeSwap", {wornType->getNameTranslated()}, {std::max(0, freeCells - 1)});
	}
	parts.push_back(paragraph(compare["outcome"], outcome));

	// 价钱与买后余
	const JsonNode & priceNode = detail["price"];
	const int price = priceOf(goods[selected]);
	const bool short_ = price > gold;
	const int coin = number(priceNode["size"], 22);
	parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(EGameResID::GOLD), Rect(WidgetLayout::point(priceNode, Point()), Point(coin, coin)), false));
	parts.push_back(label(priceNode["value"], thousands(price), Point(), ETextAlignment::TOPLEFT, short_ ? priceNode["value"]["shortColor"] : priceNode["value"]["color"]));
	parts.push_back(label(priceNode["after"], short_ ? format("lack", {thousands(price - gold)}) : format("after", {thousands(gold - price)}), Point(), ETextAlignment::TOPLEFT,
		short_ ? priceNode["after"]["shortColor"] : priceNode["after"]["color"]));

	// 买下即穿上（穿不了的法宝不给勾）
	const JsonNode & wearNode = detail["wear"];
	const bool wearable = target != ArtifactPosition::PRE_FIRST;
	parts.push_back(paragraph(wearNode["hint"], inkText(wearable ? "wearHint" : "wearHintNone")));
	if(wearable)
	{
		const Point boxAt = WidgetLayout::point(wearNode, Point());
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(wear ? wearNode["on"] : wearNode["off"]), boxAt));
		parts.push_back(label(wearNode["label"], inkText("wear")));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(boxAt, Point(number(wearNode["w"], 90), number(wearNode["h"], 14))),
			guarded([this]()
			{
				wear = !wear;
				build();
			}), [](){}));
	}

	buyButton->block(short_ || !type->canBePutAt(hero) || !GAME->interface()->makingTurn);
}

void CInkBlackMarketWindow::buy()
{
	const auto goods = shelf();
	if(selected < 0 || selected >= static_cast<int>(goods.size()) || goods[selected] == ArtifactID::NONE)
		return;
	const ArtifactID id = goods[selected];
	if(!id.toArtifact()->canBePutAt(hero))
		return;
	// 记下买之前身上与储物袋已有的，到账后认出新的那件
	before.clear();
	for(const auto & [slot, info] : hero->artifactsWorn)
		if(info.getArt())
			before.insert(info.getArt()->getId());
	for(const auto & info : hero->artifactsInBackpack)
		if(info.getArt())
			before.insert(info.getArt()->getId());
	pending = id;
	addUsedEvents(TIME);
	GAME->interface()->cb->trade(market->getObjInstanceID(), EMarketMode::RESOURCE_ARTIFACT, GameResID(EGameResID::GOLD), id, 1, hero);
}

/// 买下的那件到账后按“买下即穿上”挪位：要穿而落在储物袋就换上身（原来那件进储物袋），不穿而自动穿上了就卸回储物袋
bool CInkBlackMarketWindow::settlePending()
{
	if(pending == ArtifactID::NONE)
		return false;
	const CArtifactInstance * arrived = nullptr;
	auto check = [&](const CArtifactInstance * art)
	{
		if(!arrived && art && art->getTypeId() == pending && !before.count(art->getId()))
			arrived = art;
	};
	for(const auto & [slot, info] : hero->artifactsWorn)
		check(info.getArt());
	for(const auto & info : hero->artifactsInBackpack)
		check(info.getArt());
	if(!arrived)
		return false;
	pending = ArtifactID::NONE;
	before.clear();
	removeUsedEvents(TIME);
	const ArtifactPosition at = hero->getArtPos(arrived);
	if(wear && ArtifactUtils::isSlotBackpack(at))
	{
		const ArtifactPosition target = equipTarget(hero, arrived->getType());
		if(target != ArtifactPosition::PRE_FIRST)
			GAME->interface()->cb->swapArtifacts(ArtifactLocation(hero->id, at), ArtifactLocation(hero->id, target));
	}
	else if(!wear && ArtifactUtils::isSlotEquipment(at))
	{
		const ArtifactPosition to(ArtifactPosition::BACKPACK_START + static_cast<int>(hero->artifactsInBackpack.size()));
		GAME->interface()->cb->swapArtifacts(ArtifactLocation(hero->id, at), ArtifactLocation(hero->id, to));
	}
	return true;
}
