/*
 * CInkMarketWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkMarketWindow.h"

#include "CMarketWindow.h"
#include "InkTownWidgets.h"
#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../widgets/Slider.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../widgets/markets/CMarketBase.h"
#include "../adventureMap/InkHud.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CPlayerState.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/callback/Calendar.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/IMarket.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
/// 本次运行里做过的兑换与赠予（存档不带），右栏“今日成交”“往来”回看用
struct InkMarketRecord
{
	PlayerColor owner;
	int day = 0;
	bool gift = false;
	PlayerColor receiver;
	GameResID give;
	int giveAmount = 0;
	GameResID got;
	int gotAmount = 0;
};

std::vector<InkMarketRecord> & inkMarketRecords()
{
	static std::vector<InkMarketRecord> records;
	return records;
}

/// 坊市水墨布局：townWindows.json "market"."ink"（概念图 34 / 34b，整屏，逻辑像素）。
/// "background"、"back"、"leave"、"deal"{"swap","gift"}（两种模式的主键动画）、"title"、"subtitle"；
/// "tabs"{"x","y","step","w","h","image"(选中底),"label"{"x","y","font","color","dimColor"}}；
/// "giveTitle"、"getTitle"、"giftTitle"；"grid"{"x"[我出, 换得],"y","stepX","stepY","columns","w","h","slot","slotSelected",
///   "icon"{"x","y","size"},"name"{"dy","font","color"},"value"{"dy","font","color","rateColor","dimColor"}}；
/// "swapGlyph"、"giftGlyph"（两格之间的 ⇄ / → 图）、"rateNote"、"giftNote"；
/// "players"{"x","y","stepX","w","h","card","cardSelected","strips"[8],"avatars"[8],"avatar"{"x","y","size"},"avatarChar"{"font","color"},
///   "name"{"y","font","color","selectedColor","dimColor"},"sub"{"y","font","color"},"tag"{"y","w","h","images"{"ally","enemy","lost"},"font","colors"{同}},
///   "compact"{"h","stepY","card","cardSelected","name"{"y"},"tag"{"y"}},"none"}；
/// "box"{"giveIcon","getIcon"{"x","y","size"},"getAvatar"{"x","y"},"giveNumber"、"getNumber"{"x"(中心),"y","font","color","giftColor"},
///   "giveNote"、"getNote"、"rate"{"x"(中心),"y","font","color","hintColor"},"slider"{"x","y","w","skin"},"ticks"{"x","y","w","font","color","capColor"},"fewest","most"}；
/// "side"{"title","rows"{"x","valueX","y","step","max","font","color","valueColor","currentColor","highlight"{"image","x","dy"}},"note"{"x","y","w","h","font","color"},
///   "line","recordsTitle","records"{"x","y","step","max","font","color","dimColor"}}；
/// "pact"{"title","bar"{"x","y"},"bars"[8],"name","desc","note"{"x","y","w","h"},"line","recordsTitle","records"{"x","y","step","dateDy","textDy","max","dateFont","dateColor","font","color","dimColor"}}
const JsonNode & inkLayout()
{
	return marketLayout()["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkMarket." + key);
}

std::shared_ptr<CLabel> inkLabel(const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, EFonts fallback = FONT_SMALL,
	const Point & offset = Point(), const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

int inkInt(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(node.Integer()) : fallback;
}

/// 千分位（20,000）
std::string thousands(int value)
{
	std::string digits = std::to_string(std::abs(value));
	for(int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
		digits.insert(i, ",");
	return digits;
}

std::string resourceName(GameResID resource)
{
	return resource.toResource()->getNameTranslated();
}

std::shared_ptr<IImage> resourceIcon(GameResID resource)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("RESOUR82"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
}

std::string firstCharacter(const std::string & text)
{
	if(text.empty())
		return text;
	return text.substr(0, std::min(text.size(), TextOperations::getUnicodeCharacterSize(text[0])));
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

std::shared_ptr<const CultivationRules> cultivationRules()
{
	return CultivationRules::get(GAME->interface()->cb->getSettings());
}
}

bool CInkMarketWindow::open(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode)
{
	if(!inkLayout().isStruct() || (mode != EMarketMode::RESOURCE_RESOURCE && mode != EMarketMode::RESOURCE_PLAYER))
		return false;
	ENGINE->windows().createAndPushWindow<CInkMarketWindow>(market, hero, onClosed, mode);
	return true;
}

CInkMarketWindow::CInkMarketWindow(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode)
	: CWindowObject(PLAYER_COLORED, ImagePath::fromJson(inkLayout()["background"]))
	, market(market)
	, hero(hero)
	, onClosed(onClosed)
	, mode(mode)
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();

	// 灵石在前，其余按资源表顺序；修仙规则不许经坊市流转的（如陨铁）不列
	const auto rules = cultivationRules();
	resources.push_back(GameResID(GameResID::GOLD));
	for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		if(resource != GameResID::GOLD && !(rules->enabled && rules->noTrade.count(resource)))
			resources.push_back(resource);

	// 页签：兑换、赠予只在自家宗门或地图坊市；其余模式要有来访修士（同原版换模式键的条件）
	const auto * town = dynamic_cast<const CGTownInstance *>(market);
	const bool ownMarket = !town || town->getOwner() == GAME->interface()->playerID;
	for(auto tabMode : {EMarketMode::RESOURCE_RESOURCE, EMarketMode::RESOURCE_PLAYER, EMarketMode::RESOURCE_ARTIFACT, EMarketMode::ARTIFACT_RESOURCE, EMarketMode::CREATURE_RESOURCE})
	{
		if(!market->allowsTrade(tabMode))
			continue;
		const bool resourceMode = tabMode == EMarketMode::RESOURCE_RESOURCE || tabMode == EMarketMode::RESOURCE_PLAYER;
		if(resourceMode ? ownMarket : hero != nullptr)
			tabs.push_back(tabMode);
	}
	if(std::find(tabs.begin(), tabs.end(), mode) == tabs.end())
		tabs.insert(tabs.begin(), mode);

	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(inkText("leave")),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	const JsonNode & leaveNode = layout["leave"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(leaveNode, Point()), AnimationPath::fromJson(leaveNode["image"]), CButton::tooltip(inkText("leave")),
		[this](){ close(); }));
	fixed.push_back(inkLabel(layout["title"], inkText("title"), ETextAlignment::TOPLEFT, FONT_BIG));

	build();
}

CInkMarketWindow::~CInkMarketWindow()
{
	*alive = false;
}

void CInkMarketWindow::close()
{
	// 先摘下回调再关：关窗可能销毁本窗口，回调又可能开别的窗口，只能跑一次
	auto callback = std::exchange(onClosed, nullptr);
	CWindowObject::close();
	if(callback)
		callback();
}

void CInkMarketWindow::updateResources()
{
	lots = 0;
	build();
}

void CInkMarketWindow::build()
{
	OBJECT_CONSTRUCTION;
	slider.reset();
	deal.reset();
	fewest.reset();
	most.reset();
	giveNumber.reset();
	giveNote.reset();
	getNumber.reset();
	getNote.reset();
	middleTick.reset();
	maxTick.reset();
	parts.clear();

	const JsonNode & layout = inkLayout();
	if(mode == EMarketMode::RESOURCE_RESOURCE)
		parts.push_back(inkLabel(layout["subtitle"], format("subtitleSwap", {}, {market->getMarketEfficiency()})));
	else
		parts.push_back(inkLabel(layout["subtitle"], inkText("subtitleGift")));

	buildTabs();
	buildGive();
	if(mode == EMarketMode::RESOURCE_RESOURCE)
	{
		buildGet();
		buildSideSwap();
	}
	else
	{
		buildPlayers();
		buildSidePact();
	}
	buildBox();
	updateBox();
	redraw();
}

std::function<void()> CInkMarketWindow::selecting(std::function<void()> change)
{
	// 热区回调排在这一轮事件之后才跑（CInkHotspot），到时先确认窗口还在
	std::weak_ptr<bool> token = alive;
	return [this, token, change]()
	{
		if(auto live = token.lock(); live && *live)
		{
			change();
			lots = 0;
			build();
		}
	};
}

std::string CInkMarketWindow::tabName(EMarketMode tabMode) const
{
	switch(tabMode)
	{
		case EMarketMode::RESOURCE_RESOURCE: return inkText("tab.swap");
		case EMarketMode::RESOURCE_PLAYER: return inkText("tab.gift");
		case EMarketMode::RESOURCE_ARTIFACT: return inkText("tab.artifactBuy");
		case EMarketMode::ARTIFACT_RESOURCE: return inkText("tab.artifactSell");
		case EMarketMode::CREATURE_RESOURCE: return inkText("tab.creature");
		default: return {};
	}
}

/// 左栏页签：选中的垫墨刷底、亮字，其余暗字可点
void CInkMarketWindow::buildTabs()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & node = inkLayout()["tabs"];
	const Point origin = WidgetLayout::point(node, Point());
	const Point size(inkInt(node["w"], 128), inkInt(node["h"], 34));
	for(size_t i = 0; i < tabs.size(); ++i)
	{
		const Point at = origin + Point(0, inkInt(node["step"], 43) * static_cast<int>(i));
		const bool on = tabs[i] == mode;
		if(on)
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["image"]), at));
		parts.push_back(inkLabel(node["label"], tabName(tabs[i]), ETextAlignment::TOPLEFT, FONT_MEDIUM, at, on ? node["label"]["color"] : node["label"]["dimColor"]));
		if(!on)
		{
			const EMarketMode target = tabs[i];
			std::weak_ptr<bool> token = alive;
			parts.push_back(std::make_shared<CInkHotspot>(Rect(at, size), [this, token, target]()
			{
				if(auto live = token.lock(); live && *live)
					switchMode(target);
			}, nullptr, tabName(target)));
		}
	}
}

/// “我出”：资源格（选中金框）、图标、名、现有数；点格选中
void CInkMarketWindow::buildGive()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & grid = layout["grid"];
	parts.push_back(inkLabel(layout["giveTitle"], inkText("give"), ETextAlignment::TOPLEFT, FONT_MEDIUM));
	const int columns = std::max(1, inkInt(grid["columns"], 4));
	const Point origin(inkInt(grid["x"][0]), inkInt(grid["y"]));
	const Point slotSize(inkInt(grid["w"], 56), inkInt(grid["h"], 71));
	const JsonNode & icon = grid["icon"];
	for(size_t i = 0; i < resources.size(); ++i)
	{
		const GameResID resource = resources[i];
		const Point at = origin + Point(inkInt(grid["stepX"], 62) * static_cast<int>(i % columns), inkInt(grid["stepY"], 83) * static_cast<int>(i / columns));
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(resource == bid ? grid["slotSelected"] : grid["slot"]), at));
		const int iconSize = inkInt(icon["size"], 36);
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(resource), Rect(at + WidgetLayout::point(icon, Point()), Point(iconSize, iconSize)), false));
		const int cx = at.x + slotSize.x / 2;
		parts.push_back(std::make_shared<CLabel>(cx, at.y + inkInt(grid["name"]["dy"]), WidgetLayout::font(grid["name"]["font"], FONT_TINY), ETextAlignment::TOPCENTER,
			WidgetLayout::color(grid["name"]["color"], Colors::WHITE), resourceName(resource)));
		parts.push_back(std::make_shared<CLabel>(cx, at.y + inkInt(grid["value"]["dy"]), WidgetLayout::font(grid["value"]["font"], FONT_SMALL), ETextAlignment::TOPCENTER,
			WidgetLayout::color(grid["value"]["color"], Colors::WHITE), thousands(owned(resource))));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, slotSize), selecting([this, resource](){ bid = resource; }), nullptr, resourceName(resource)));
	}
}

/// “换得”：同样的资源格，数一栏写以所出资源换它的比价（出 : 得），自己换自己、规则不许换的写“—”，本期额度用完的比价变暗
void CInkMarketWindow::buildGet()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & grid = layout["grid"];
	parts.push_back(inkLabel(layout["getTitle"], inkText("get"), ETextAlignment::TOPLEFT, FONT_MEDIUM));
	if(auto glyph = InkHud::Sprite::read(layout["swapGlyph"]).create())
		parts.push_back(glyph);
	const int columns = std::max(1, inkInt(grid["columns"], 4));
	const Point origin(inkInt(grid["x"][1]), inkInt(grid["y"]));
	const Point slotSize(inkInt(grid["w"], 56), inkInt(grid["h"], 71));
	const JsonNode & icon = grid["icon"];
	const JsonNode & value = grid["value"];
	for(size_t i = 0; i < resources.size(); ++i)
	{
		const GameResID resource = resources[i];
		const Point at = origin + Point(inkInt(grid["stepX"], 62) * static_cast<int>(i % columns), inkInt(grid["stepY"], 83) * static_cast<int>(i / columns));
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(resource == want ? grid["slotSelected"] : grid["slot"]), at));
		const int iconSize = inkInt(icon["size"], 36);
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(resource), Rect(at + WidgetLayout::point(icon, Point()), Point(iconSize, iconSize)), false));
		const int cx = at.x + slotSize.x / 2;
		parts.push_back(std::make_shared<CLabel>(cx, at.y + inkInt(grid["name"]["dy"]), WidgetLayout::font(grid["name"]["font"], FONT_TINY), ETextAlignment::TOPCENTER,
			WidgetLayout::color(grid["name"]["color"], Colors::WHITE), resourceName(resource)));
		if(bid != GameResID::NONE)
		{
			int give = 0;
			int get = 0;
			std::string text = inkText("dash");
			const JsonNode * color = &value["dimColor"];
			if(offerFor(bid, resource, give, get))
			{
				text = thousands(give) + " : " + thousands(get);
				color = capRemaining(resource) == 0 ? &value["dimColor"] : &value["rateColor"];
			}
			parts.push_back(std::make_shared<CLabel>(cx, at.y + inkInt(value["dy"]), WidgetLayout::font(value["font"], FONT_SMALL), ETextAlignment::TOPCENTER,
				WidgetLayout::color(*color, Colors::WHITE), text));
		}
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, slotSize), selecting([this, resource](){ want = resource; }), nullptr, resourceName(resource)));
	}
	if(bid != GameResID::NONE)
		parts.push_back(inkLabel(layout["rateNote"], format("rateNote", {resourceName(bid)}), ETextAlignment::TOPLEFT, FONT_TINY));
}

std::vector<PlayerColor> CInkMarketWindow::giftPlayers() const
{
	std::vector<PlayerColor> players;
	const auto & cb = GAME->interface()->cb;
	for(auto player = PlayerColor(0); player < PlayerColor::PLAYER_LIMIT_I; player++)
	{
		if(player == GAME->interface()->playerID)
			continue;
		const EPlayerStatus status = cb->getPlayerStatus(player, false);
		if(status == EPlayerStatus::INGAME || status == EPlayerStatus::LOSER)
			players.push_back(player);
	}
	return players;
}

std::string CInkMarketWindow::playerName(PlayerColor player) const
{
	return inkText("player." + std::to_string(player.getNum()));
}

/// “送给”：各家卡片（色条、圆印、名、掌事人、盟友 / 敌 / 已出局签），三家以内用高卡，多了改成三列矮卡；出局的不能选
void CInkMarketWindow::buildPlayers()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & node = layout["players"];
	parts.push_back(inkLabel(layout["giftTitle"], inkText("giftTo"), ETextAlignment::TOPLEFT, FONT_MEDIUM));
	if(auto glyph = InkHud::Sprite::read(layout["giftGlyph"]).create())
		parts.push_back(glyph);
	parts.push_back(inkLabel(layout["giftNote"], inkText("giftNoteGrid"), ETextAlignment::TOPLEFT, FONT_TINY));

	const auto players = giftPlayers();
	if(players.empty())
	{
		parts.push_back(inkLabel(node["none"], inkText("noPlayers"), ETextAlignment::TOPLEFT, FONT_SMALL));
		return;
	}
	const auto & cb = GAME->interface()->cb;
	const bool compact = players.size() > 3;
	const JsonNode & compactNode = node["compact"];
	const Point origin = WidgetLayout::point(node, Point());
	const int w = inkInt(node["w"], 81);
	const int h = compact ? inkInt(compactNode["h"], 60) : inkInt(node["h"], 154);
	const JsonNode & tag = node["tag"];
	for(size_t i = 0; i < players.size(); ++i)
	{
		const PlayerColor player = players[i];
		const Point at = compact
			? origin + Point(inkInt(node["stepX"], 87) * static_cast<int>(i % 3), inkInt(compactNode["stepY"], 66) * static_cast<int>(i / 3))
			: origin + Point(inkInt(node["stepX"], 87) * static_cast<int>(i), 0);
		const bool lost = cb->getPlayerStatus(player, false) == EPlayerStatus::LOSER;
		const bool on = player == receiver;
		const JsonNode & cardSource = compact ? compactNode : node;
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(on ? cardSource["cardSelected"] : cardSource["card"]), at));
		if(player.getNum() < static_cast<int>(node["strips"].Vector().size()))
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["strips"].Vector()[player.getNum()]), at));

		const std::string name = playerName(player);
		const int cx = at.x + w / 2;
		if(!compact)
		{
			const JsonNode & avatar = node["avatar"];
			if(player.getNum() < static_cast<int>(node["avatars"].Vector().size()))
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["avatars"].Vector()[player.getNum()]), at + WidgetLayout::point(avatar, Point())));
			const int size = inkInt(avatar["size"], 51);
			const Point center = at + WidgetLayout::point(avatar, Point()) + Point(size / 2, size / 2);
			parts.push_back(std::make_shared<CLabel>(center.x, center.y, WidgetLayout::font(node["avatarChar"]["font"], FONT_BIG), ETextAlignment::CENTER,
				WidgetLayout::color(node["avatarChar"]["color"], Colors::WHITE), firstCharacter(name)));
			const auto & settings = cb->getStartInfo()->getIthPlayersSettings(player);
			const std::string sub = settings.isControlledByHuman() && !settings.name.empty() ? settings.name : inkText("ai");
			parts.push_back(std::make_shared<CLabel>(cx, at.y + inkInt(node["sub"]["y"]), WidgetLayout::font(node["sub"]["font"], FONT_TINY), ETextAlignment::TOPCENTER,
				WidgetLayout::color(node["sub"]["color"], Colors::WHITE), sub));
		}
		const JsonNode & nameNode = node["name"];
		const int nameY = compact ? inkInt(compactNode["name"]["y"]) : inkInt(nameNode["y"]);
		parts.push_back(std::make_shared<CLabel>(cx, at.y + nameY, WidgetLayout::font(compact ? compactNode["name"]["font"] : nameNode["font"], FONT_MEDIUM), ETextAlignment::TOPCENTER,
			WidgetLayout::color(lost ? nameNode["dimColor"] : (on ? nameNode["selectedColor"] : nameNode["color"]), Colors::WHITE), name));

		const std::string relation = lost ? "lost" : (cb->getPlayerRelations(GAME->interface()->playerID, player) == PlayerRelations::ALLIES ? "ally" : "enemy");
		const int tagY = compact ? inkInt(compactNode["tag"]["y"]) : inkInt(tag["y"]);
		const Point tagSize(inkInt(tag["w"], 31), inkInt(tag["h"], 12));
		const Point tagAt(at.x + (w - tagSize.x) / 2, at.y + tagY);
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(tag["images"][relation]), tagAt));
		parts.push_back(std::make_shared<CLabel>(tagAt.x + tagSize.x / 2, tagAt.y + tagSize.y / 2, WidgetLayout::font(tag["font"], FONT_TINY), ETextAlignment::CENTER,
			WidgetLayout::color(tag["colors"][relation], Colors::WHITE), inkText("tag." + relation)));
		if(!lost)
		{
			parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(w, h)), selecting([this, player](){ receiver = player; }), nullptr, name));
		}
	}
}

/// 成交框：双方大图、数与说明、比价或提示、滑条与刻度、最少 / 最多、主键
void CInkMarketWindow::buildBox()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & box = layout["box"];
	const bool gift = mode == EMarketMode::RESOURCE_PLAYER;

	if(bid != GameResID::NONE)
	{
		const JsonNode & icon = box["giveIcon"];
		const int size = inkInt(icon["size"], 61);
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(bid), Rect(WidgetLayout::point(icon, Point()), Point(size, size)), false));
	}
	if(!gift && want != GameResID::NONE)
	{
		const JsonNode & icon = box["getIcon"];
		const int size = inkInt(icon["size"], 61);
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(want), Rect(WidgetLayout::point(icon, Point()), Point(size, size)), false));
	}
	if(gift && receiver.isValidPlayer())
	{
		const JsonNode & players = layout["players"];
		const JsonNode & avatar = box["getAvatar"];
		const Point at = WidgetLayout::point(avatar, Point());
		if(receiver.getNum() < static_cast<int>(players["avatars"].Vector().size()))
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(players["avatars"].Vector()[receiver.getNum()]), at));
		const int size = inkInt(players["avatar"]["size"], 51);
		parts.push_back(std::make_shared<CLabel>(at.x + size / 2, at.y + size / 2, WidgetLayout::font(players["avatarChar"]["font"], FONT_BIG), ETextAlignment::CENTER,
			WidgetLayout::color(players["avatarChar"]["color"], Colors::WHITE), firstCharacter(playerName(receiver))));
	}

	int give = 0;
	int get = 0;
	const bool ready = currentOffer(give, get);
	const JsonNode & rate = box["rate"];
	std::string rateText;
	if(gift)
		rateText = inkText(ready ? "giftRate" : "giftHint");
	else
		rateText = ready ? format("rate", {}, {give, get}) : inkText("pickHint");
	parts.push_back(inkLabel(rate, rateText, ETextAlignment::TOPCENTER, FONT_SMALL, Point(), ready ? rate["color"] : rate["hintColor"]));

	giveNumber = inkLabel(box["giveNumber"], "", ETextAlignment::TOPCENTER, FONT_BIG, Point(), gift ? box["giveNumber"]["giftColor"] : box["giveNumber"]["color"]);
	giveNote = inkLabel(box["giveNote"], "", ETextAlignment::TOPCENTER, FONT_TINY);
	getNumber = inkLabel(box["getNumber"], "", ETextAlignment::TOPCENTER, FONT_BIG);
	getNote = inkLabel(box["getNote"], "", ETextAlignment::TOPCENTER, FONT_TINY);

	const int maximum = maxLots();
	const JsonNode & sliderNode = box["slider"];
	std::weak_ptr<bool> token = alive;
	slider = std::make_shared<CSlider>(WidgetLayout::point(sliderNode, Point()), inkInt(sliderNode["w"], 256), [this, token](int to)
	{
		if(auto live = token.lock(); live && *live)
		{
			lots = to;
			updateBox();
		}
	}, 0, std::max(1, maximum), std::min(lots, maximum), Orientation::HORIZONTAL);
	WidgetLayout::applySliderSkin(slider, sliderNode["skin"]);
	slider->block(maximum <= 0);

	const JsonNode & ticks = box["ticks"];
	const Point tickAt = WidgetLayout::point(ticks, Point());
	const int tickW = inkInt(ticks["w"], 256);
	const EFonts tickFont = WidgetLayout::font(ticks["font"], FONT_TINY);
	const ColorRGBA tickColor = WidgetLayout::color(ticks["color"], Colors::WHITE);
	parts.push_back(std::make_shared<CLabel>(tickAt.x, tickAt.y, tickFont, ETextAlignment::TOPLEFT, tickColor, "0"));
	middleTick = std::make_shared<CLabel>(tickAt.x + tickW / 2, tickAt.y, tickFont, ETextAlignment::TOPCENTER, tickColor, "");
	maxTick = std::make_shared<CLabel>(tickAt.x + tickW, tickAt.y, tickFont, ETextAlignment::TOPRIGHT, tickColor, "");

	const JsonNode & fewestNode = box["fewest"];
	fewest = std::make_shared<CButton>(WidgetLayout::point(fewestNode, Point()), AnimationPath::fromJson(fewestNode["image"]), CButton::tooltip(inkText("fewest")), [this]()
	{
		if(slider)
			slider->scrollTo(std::min(1, maxLots()));
	});
	const JsonNode & mostNode = box["most"];
	most = std::make_shared<CButton>(WidgetLayout::point(mostNode, Point()), AnimationPath::fromJson(mostNode["image"]), CButton::tooltip(inkText("most")), [this]()
	{
		if(slider)
			slider->scrollTo(maxLots());
	}, EShortcut::MARKET_MAX_AMOUNT);
	fewest->block(maximum <= 0);
	most->block(maximum <= 0);

	const JsonNode & dealNode = layout["deal"];
	deal = std::make_shared<CButton>(WidgetLayout::point(dealNode, Point()), AnimationPath::fromJson(gift ? dealNode["gift"] : dealNode["swap"]),
		CButton::tooltip(inkText(gift ? "gift" : "deal")), [this](){ makeDeal(); }, EShortcut::MARKET_DEAL);
}

void CInkMarketWindow::updateBox()
{
	if(!giveNumber)
		return;
	const bool gift = mode == EMarketMode::RESOURCE_PLAYER;
	int give = 0;
	int get = 0;
	const bool ready = currentOffer(give, get);
	const int giveAmount = lots * give;
	const int getAmount = lots * get;

	giveNumber->setText(bid == GameResID::NONE ? "" : (giveAmount > 0 ? "−" + thousands(giveAmount) : "0"));
	giveNote->setText(bid == GameResID::NONE ? "" : format("left", {resourceName(bid), thousands(owned(bid) - giveAmount)}));
	if(!ready)
	{
		getNumber->setText("");
		getNote->setText("");
	}
	else if(gift)
	{
		getNumber->setText("+" + thousands(getAmount));
		getNote->setText(format("giftGets", {playerName(receiver), resourceName(bid)}));
	}
	else
	{
		getNumber->setText("+" + thousands(getAmount));
		getNote->setText(format("gets", {resourceName(want), thousands(owned(want) + getAmount)}));
	}

	const int maximum = maxLots();
	maxTick->setText(thousands(maximum * std::max(1, give)));
	const JsonNode & ticks = inkLayout()["box"]["ticks"];
	const int cap = (!gift && want != GameResID::NONE) ? capRemaining(want) : -1;
	if(cap == 0)
	{
		middleTick->setColor(WidgetLayout::color(ticks["capColor"], Colors::WHITE));
		middleTick->setText(inkText("capUsed"));
	}
	else if(cap > 0)
	{
		middleTick->setColor(WidgetLayout::color(ticks["capColor"], Colors::WHITE));
		middleTick->setText(format("capLeft", {thousands(cap)}));
	}
	else
	{
		middleTick->setColor(WidgetLayout::color(ticks["color"], Colors::WHITE));
		middleTick->setText(inkText("drag"));
	}

	deal->block(lots <= 0 || !ready || !GAME->interface()->makingTurn);
}

/// 右栏（兑换）：坊市座数与稀有互换比价（相同比价的座数并成一行，当前座数高亮）、说明、今日成交
void CInkMarketWindow::buildSideSwap()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & side = inkLayout()["side"];
	parts.push_back(inkLabel(side["title"], inkText("rowsTitle"), ETextAlignment::TOPLEFT, FONT_TINY));

	const auto rules = cultivationRules();
	const JsonNode & rows = side["rows"];
	if(rules->enabled && !rules->marketRates.empty())
	{
		struct Group
		{
			int first;
			int last;
			int rareSwap;
		};
		std::vector<Group> groups;
		for(size_t i = 0; i < rules->marketRates.size(); ++i)
		{
			const int count = static_cast<int>(i) + 1;
			const int swap = rules->marketRates[i].rareSwap;
			if(!groups.empty() && groups.back().rareSwap == swap)
				groups.back().last = count;
			else
				groups.push_back({count, count, swap});
		}
		const int current = std::clamp(market->getMarketEfficiency(), 1, static_cast<int>(rules->marketRates.size()));
		const int shown = std::min(static_cast<int>(groups.size()), inkInt(rows["max"], 6));
		for(int i = 0; i < shown; ++i)
		{
			const Group & group = groups[i];
			const bool lastGroup = i == static_cast<int>(groups.size()) - 1;
			const bool isCurrent = current >= group.first && current <= group.last;
			const int y = inkInt(rows["y"]) + inkInt(rows["step"], 25) * i;
			if(isCurrent)
			{
				const JsonNode & highlight = rows["highlight"];
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(highlight["image"]), Point(inkInt(highlight["x"]), y + inkInt(highlight["dy"]))));
			}
			std::string label;
			if(lastGroup && group.first > 1)
				label = format("countMore", {}, {group.first});
			else if(group.first == group.last)
				label = format("count", {}, {group.first});
			else
				label = format("countRange", {}, {group.first, group.last});
			const EFonts font = WidgetLayout::font(rows["font"], FONT_SMALL);
			parts.push_back(std::make_shared<CLabel>(inkInt(rows["x"]), y, font, ETextAlignment::TOPLEFT,
				WidgetLayout::color(isCurrent ? rows["currentColor"] : rows["color"], Colors::WHITE), label));
			parts.push_back(std::make_shared<CLabel>(inkInt(rows["valueX"]), y, font, ETextAlignment::TOPLEFT,
				WidgetLayout::color(isCurrent ? rows["currentColor"] : rows["valueColor"], Colors::WHITE), format("ratio", {}, {group.rareSwap})));
		}
	}

	const JsonNode & note = side["note"];
	parts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(note, Rect(0, 0, 233, 40)), WidgetLayout::font(note["font"], FONT_TINY), ETextAlignment::TOPLEFT,
		WidgetLayout::color(note["color"], Colors::WHITE), inkText("sideNote")));
	if(auto line = InkHud::Sprite::read(side["line"]).create())
		parts.push_back(line);
	parts.push_back(inkLabel(side["recordsTitle"], inkText("today"), ETextAlignment::TOPLEFT, FONT_TINY));

	const JsonNode & records = side["records"];
	const int today = GAME->interface()->cb->getCalendar().getCurrentDay();
	int row = 0;
	const auto & all = inkMarketRecords();
	for(auto it = all.rbegin(); it != all.rend() && row < inkInt(records["max"], 6); ++it)
	{
		if(it->gift || it->owner != GAME->interface()->playerID || it->day != today)
			continue;
		parts.push_back(std::make_shared<CLabel>(inkInt(records["x"]), inkInt(records["y"]) + inkInt(records["step"], 20) * row, WidgetLayout::font(records["font"], FONT_SMALL),
			ETextAlignment::TOPLEFT, WidgetLayout::color(records["color"], Colors::WHITE),
			format("recordSwap", {resourceName(it->give), thousands(it->giveAmount), resourceName(it->got), thousands(it->gotAmount)})));
		++row;
	}
	if(row == 0)
		parts.push_back(std::make_shared<CLabel>(inkInt(records["x"]), inkInt(records["y"]), WidgetLayout::font(records["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(records["dimColor"], Colors::WHITE), inkText("noRecord")));
}

/// 右栏（赠予）：与所选一家的盟约（色条、同盟 / 为敌 / 已出局、一句说明）、送出须知、往来（只记本方送出的）
void CInkMarketWindow::buildSidePact()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & pact = inkLayout()["pact"];
	const auto & cb = GAME->interface()->cb;
	parts.push_back(inkLabel(pact["title"], inkText("pact"), ETextAlignment::TOPLEFT, FONT_TINY));
	if(receiver.isValidPlayer())
	{
		if(receiver.getNum() < static_cast<int>(pact["bars"].Vector().size()))
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(pact["bars"].Vector()[receiver.getNum()]), WidgetLayout::point(pact["bar"], Point())));
		std::string relation = "enemy";
		if(cb->getPlayerStatus(receiver, false) == EPlayerStatus::LOSER)
			relation = "lost";
		else if(cb->getPlayerRelations(GAME->interface()->playerID, receiver) == PlayerRelations::ALLIES)
			relation = "ally";
		parts.push_back(inkLabel(pact["name"], format("pact." + relation, {playerName(receiver)}), ETextAlignment::TOPLEFT, FONT_MEDIUM));
		parts.push_back(inkLabel(pact["desc"], inkText("pactDesc." + relation), ETextAlignment::TOPLEFT, FONT_TINY));
	}
	else
		parts.push_back(inkLabel(pact["name"], inkText("pickPlayer"), ETextAlignment::TOPLEFT, FONT_MEDIUM, Point(), pact["name"]["dimColor"]));

	const JsonNode & note = pact["note"];
	parts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(note, Rect(0, 0, 233, 40)), WidgetLayout::font(note["font"], FONT_TINY), ETextAlignment::TOPLEFT,
		WidgetLayout::color(note["color"], Colors::WHITE), inkText("giftNote")));
	if(auto line = InkHud::Sprite::read(pact["line"]).create())
		parts.push_back(line);
	parts.push_back(inkLabel(pact["recordsTitle"], inkText("history"), ETextAlignment::TOPLEFT, FONT_TINY));

	const JsonNode & records = pact["records"];
	int row = 0;
	const auto & all = inkMarketRecords();
	for(auto it = all.rbegin(); it != all.rend() && row < inkInt(records["max"], 3); ++it)
	{
		if(!it->gift || it->owner != GAME->interface()->playerID || (receiver.isValidPlayer() && it->receiver != receiver))
			continue;
		const int y = inkInt(records["y"]) + inkInt(records["step"], 39) * row;
		const Calendar calendar = cb->getCalendar(it->day);
		parts.push_back(std::make_shared<CLabel>(inkInt(records["x"]), y + inkInt(records["dateDy"]), WidgetLayout::font(records["dateFont"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(records["dateColor"], Colors::WHITE), format("date", {}, {(calendar.getMonth() - 1) % 12 + 1, calendar.getWeek()})));
		const std::string text = receiver.isValidPlayer()
			? format("recordGift", {resourceName(it->give), thousands(it->giveAmount)})
			: format("recordGiftTo", {playerName(it->receiver), resourceName(it->give), thousands(it->giveAmount)});
		parts.push_back(std::make_shared<CLabel>(inkInt(records["x"]), y + inkInt(records["textDy"]), WidgetLayout::font(records["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(records["color"], Colors::WHITE), text));
		++row;
	}
	if(row == 0)
		parts.push_back(std::make_shared<CLabel>(inkInt(records["x"]), inkInt(records["y"]), WidgetLayout::font(records["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(records["dimColor"], Colors::WHITE), inkText("noHistory")));
}

int CInkMarketWindow::owned(GameResID resource) const
{
	return GAME->interface()->cb->getResourceAmount(resource);
}

bool CInkMarketWindow::offerFor(GameResID a, GameResID b, int & give, int & get) const
{
	if(a == GameResID::NONE || b == GameResID::NONE || a == b)
		return false;
	// 修仙规则不许经坊市换的资源（market->getOffer 遇到时会退回原版公式，这里先拦下）
	const auto rules = cultivationRules();
	if(rules->enabled && (rules->noTrade.count(a) || rules->noTrade.count(b)))
		return false;
	return market->getOffer(a.getNum(), b.getNum(), give, get, EMarketMode::RESOURCE_RESOURCE) && give > 0 && get > 0;
}

bool CInkMarketWindow::currentOffer(int & give, int & get) const
{
	if(mode == EMarketMode::RESOURCE_PLAYER)
	{
		give = 1;
		get = 1;
		return bid != GameResID::NONE && receiver.isValidPlayer();
	}
	give = 0;
	get = 0;
	return offerFor(bid, want, give, get);
}

int CInkMarketWindow::capRemaining(GameResID resource) const
{
	const auto rules = cultivationRules();
	if(!rules->enabled)
		return -1;
	const int cap = CultivationLogic::marketCap(*rules, market->getMarketEfficiency(), resource);
	if(cap < 0)
		return -1;
	int acquired = 0;
	if(const PlayerState * state = GAME->interface()->cb->getPlayerState(GAME->interface()->playerID, false))
	{
		auto it = state->cultivation.marketAcquired.find(resource);
		if(it != state->cultivation.marketAcquired.end())
			acquired = it->second;
	}
	return std::max(0, cap - acquired);
}

int CInkMarketWindow::maxLots() const
{
	int give = 0;
	int get = 0;
	if(!currentOffer(give, get))
		return 0;
	int result = owned(bid) / give;
	if(mode == EMarketMode::RESOURCE_RESOURCE)
	{
		const int cap = capRemaining(want);
		if(cap >= 0)
			result = std::min(result, cap / get);
	}
	return std::max(0, result);
}

void CInkMarketWindow::switchMode(EMarketMode newMode)
{
	if(newMode == EMarketMode::RESOURCE_RESOURCE || newMode == EMarketMode::RESOURCE_PLAYER)
	{
		mode = newMode;
		want = GameResID::NONE;
		receiver = PlayerColor::CANNOT_DETERMINE;
		lots = 0;
		build();
		return;
	}
	// 其余模式交给原版窗口：关窗回调移交过去，本页关掉时不再触发
	auto callback = std::exchange(onClosed, nullptr);
	const IMarket * marketPtr = market;
	const CGHeroInstance * heroPtr = hero;
	CWindowObject::close();
	ENGINE->windows().createAndPushWindow<CMarketWindow>(marketPtr, heroPtr, callback, newMode);
}

void CInkMarketWindow::makeDeal()
{
	int give = 0;
	int get = 0;
	if(lots <= 0 || !currentOffer(give, get))
		return;
	const auto & cb = GAME->interface()->cb;
	InkMarketRecord record;
	record.owner = GAME->interface()->playerID;
	record.day = cb->getCalendar().getCurrentDay();
	record.give = bid;
	record.giveAmount = give * lots;

	if(mode == EMarketMode::RESOURCE_RESOURCE)
	{
		record.got = want;
		record.gotAmount = get * lots;
		cb->trade(market->getObjInstanceID(), EMarketMode::RESOURCE_RESOURCE, bid, want, give * lots, hero);
		inkMarketRecords().push_back(record);
		if(slider)
			slider->scrollTo(0);
		return;
	}

	record.gift = true;
	record.receiver = receiver;
	const ObjectInstanceID marketId = market->getObjInstanceID();
	const GameResID resource = bid;
	const PlayerColor target = receiver;
	const int amount = lots;
	const CGHeroInstance * heroPtr = hero;
	std::weak_ptr<bool> token = alive;
	auto send = [this, token, record, marketId, resource, target, amount, heroPtr]()
	{
		GAME->interface()->cb->trade(marketId, EMarketMode::RESOURCE_PLAYER, resource, target, amount, heroPtr);
		inkMarketRecords().push_back(record);
		if(auto live = token.lock(); live && *live && slider)
			slider->scrollTo(0);
	};
	if(cb->getPlayerRelations(GAME->interface()->playerID, receiver) == PlayerRelations::ENEMIES)
		GAME->interface()->showYesNoDialog(format("confirmEnemy", {playerName(receiver), resourceName(bid), thousands(amount)}), send, nullptr);
	else
		send();
}
