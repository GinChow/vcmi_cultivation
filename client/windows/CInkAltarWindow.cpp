/*
 * CInkAltarWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkAltarWindow.h"

#include "InfoWindows.h"
#include "InkTownWidgets.h"
#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/Slider.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../adventureMap/InkHud.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/entities/artifact/ArtifactUtils.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/artifact/CArtifactInstance.h"
#include "../../lib/entities/artifact/EArtifactClass.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/IMarket.h"
#include "../../lib/networkPacks/ArtifactLocation.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

namespace
{
/// 祭坛水墨布局：gameWindows.json "altar"."ink"（概念图 27，整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["altar"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkAltar." + key);
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(node.Float()) : fallback;
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & offset = Point(), ETextAlignment alignment = ETextAlignment::TOPLEFT,
	const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

std::string thousands(int64_t value)
{
	std::string digits = std::to_string(value < 0 ? -value : value);
	for(int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
		digits.insert(i, ",");
	return digits;
}

/// 品级：凡器 0、灵器 1、宝器 2、仙器 3、奇物（特殊）4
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

std::shared_ptr<IImage> creatureFace(const CCreature * creature)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
}

/// 某一级对应的境界字样（与大地图修士栏同一算法：每境若干层）；没开修仙规则时写“几级”
std::string levelText(int level)
{
	const auto rules = CultivationRules::get(GAME->interface()->cb->getSettings());
	if(!rules->enabled)
	{
		MetaString text = MetaString::createFromTextID("vcmi.inkHud.level");
		text.replaceNumber(level);
		return text.toString(&GAME->translator());
	}
	const int maxRealm = std::max(1, rules->realmCount() - 1);
	const int realm = std::clamp(1 + (level - 1) / rules->heroLevelsPerRealm, 1, maxRealm);
	const int layer = (level - 1) % rules->heroLevelsPerRealm + 1;
	return LIBRARY->generaltexth->translate("vcmi.inkHud.realm." + std::to_string(realm)) + WidgetLayout::chineseNumber(layer)
		+ LIBRARY->generaltexth->translate("vcmi.inkHud.layer");
}

std::string colored(const JsonNode & color, const std::string & text)
{
	return color.isString() ? "{" + color.String() + "|" + text + "}" : text;
}
}

bool CInkAltarWindow::open(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode)
{
	if(!inkLayout().isStruct() || (mode != EMarketMode::ARTIFACT_EXP && mode != EMarketMode::CREATURE_EXP))
		return false;
	ENGINE->windows().createAndPushWindow<CInkAltarWindow>(market, hero, onClosed, mode);
	return true;
}

CInkAltarWindow::CInkAltarWindow(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode)
	: CWindowObject(PLAYER_COLORED, ImagePath::fromJson(inkLayout()["background"]))
	, market(market)
	, hero(hero)
	, onClosed(onClosed)
	, mode(mode)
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

CInkAltarWindow::~CInkAltarWindow()
{
	*alive = false;
}

std::function<void()> CInkAltarWindow::guarded(std::function<void()> action)
{
	std::weak_ptr<bool> token = alive;
	return [token, action]()
	{
		if(auto live = token.lock(); live && *live)
			action();
	};
}

bool CInkAltarWindow::allowed(EMarketMode which) const
{
	if(!market->allowsTrade(which))
		return false;
	if(which == EMarketMode::ARTIFACT_EXP)
		return hero->getAlignment() != EAlignment::EVIL;
	if(which == EMarketMode::CREATURE_EXP)
		return hero->getAlignment() != EAlignment::GOOD;
	return false;
}

int64_t CInkAltarWindow::artifactExp(const ArtifactID & id) const
{
	int bid = 0;
	int exp = 0;
	market->getOffer(id.getNum(), 0, bid, exp, EMarketMode::ARTIFACT_EXP);
	return hero->calculateXp(exp);
}

int64_t CInkAltarWindow::creatureExp(const CreatureID & id) const
{
	int bid = 0;
	int exp = 0;
	market->getOffer(id.getNum(), 0, bid, exp, EMarketMode::CREATURE_EXP);
	return hero->calculateXp(exp);
}

int64_t CInkAltarWindow::totalExp() const
{
	if(mode == EMarketMode::ARTIFACT_EXP)
	{
		int64_t sum = 0;
		for(const auto & id : placed)
			if(const auto * art = hero->getArtByInstanceId(id))
				sum += artifactExp(art->getTypeId());
		return sum;
	}
	// 献兵：先合计原始修为再按悟性加成（同原版）
	int64_t raw = 0;
	for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
	{
		if(!units[i] || !hero->getStackPtr(SlotID(i)))
			continue;
		int bid = 0;
		int exp = 0;
		market->getOffer(hero->getStackPtr(SlotID(i))->getCreatureID().getNum(), 0, bid, exp, EMarketMode::CREATURE_EXP);
		raw += static_cast<int64_t>(exp) * units[i];
	}
	return hero->calculateXp(raw);
}

int CInkAltarWindow::placedCount() const
{
	if(mode == EMarketMode::ARTIFACT_EXP)
		return static_cast<int>(placed.size());
	int sum = 0;
	for(int value : units)
		sum += value;
	return sum;
}

void CInkAltarWindow::build()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	for(auto & value : rowValues)
		value.reset();
	buildTabs();
	if(mode == EMarketMode::ARTIFACT_EXP)
		buildArtifacts();
	else
		buildCreatures();
	buildSummary();
	redraw();
}

/// 左栏两枚页签：当前页亮，另一页能用时可点（邪道修士献不了法宝、正道修士献不了兵卒，那页灰掉）
void CInkAltarWindow::buildTabs()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & tabs = inkLayout()["tabs"];
	const std::array<std::tuple<EMarketMode, std::string, EShortcut>, 2> list = {{
		{EMarketMode::ARTIFACT_EXP, "art", EShortcut::MARKET_ARTIFACT_EXPERIENCE},
		{EMarketMode::CREATURE_EXP, "creature", EShortcut::MARKET_CREATURE_EXPERIENCE}}};
	for(const auto & [which, key, shortcut] : list)
	{
		const JsonNode & node = tabs[key];
		const bool on = which == mode;
		auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(on ? node["on"] : node["off"]), CButton::tooltip(),
			guarded([this, which = which]()
			{
				if(mode == which)
					return;
				mode = which;
				page = 0;
				build();
			}), shortcut);
		button->block(!on && !allowed(which));
		parts.push_back(button);
	}
}

/// 法宝页：储物袋里的法宝 6×4 格，格下修为；放上的压暗写“已放上”，献不了的压暗写“献不了”
void CInkAltarWindow::buildArtifacts()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	// 放上记录里去掉已不在储物袋的
	vstd::erase_if(placed, [this](const ArtifactInstanceID & id)
	{
		const auto * art = hero->getArtByInstanceId(id);
		return !art || !ArtifactUtils::isSlotBackpack(hero->getArtPos(art));
	});

	std::vector<const CArtifactInstance *> arts;
	for(const auto & slot : hero->artifactsInBackpack)
		if(slot.getArt())
			arts.push_back(slot.getArt());

	MetaString head = MetaString::createFromTextID("vcmi.inkAltar.artHead");
	head.replaceNumber(static_cast<int>(arts.size()));
	parts.push_back(label(layout["head"], head.toString(&GAME->translator())));
	const JsonNode & noteNode = layout["note"];
	parts.push_back(std::make_shared<CMultiLineLabel>(Rect(WidgetLayout::point(noteNode, Point()), Point(number(noteNode["w"], 344), number(noteNode["h"], 30))),
		WidgetLayout::font(noteNode["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(noteNode["color"], Colors::WHITE), inkText("artNote")));

	const JsonNode & grid = layout["grid"];
	const int cols = number(grid["cols"], 6);
	const int perPage = cols * number(grid["rows"], 4);
	const int pages = std::max(1, (static_cast<int>(arts.size()) + perPage - 1) / perPage);
	page = std::clamp(page, 0, pages - 1);
	const int size = number(grid["size"], 49);
	const int inset = number(grid["inset"], 3);
	if(arts.empty())
		parts.push_back(label(grid["empty"], inkText("artEmpty")));
	for(int i = page * perPage; i < static_cast<int>(arts.size()) && i < (page + 1) * perPage; ++i)
	{
		const auto * art = arts[i];
		const CArtifact * type = art->getType();
		const int index = i - page * perPage;
		const Point at(number(grid["x"]) + static_cast<int>(std::lround(grid["stepX"].Float() * (index % cols))),
			number(grid["y"]) + static_cast<int>(std::lround(grid["stepY"].Float() * (index / cols))));
		const bool tradable = type->isTradable();
		const bool isPlaced = vstd::contains(placed, art->getId());
		const JsonNode & frame = pick(grid["frames"], gradeOf(type));
		if(frame.isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), at));
		parts.push_back(std::make_shared<CCoverImage>(artifactIcon(type), Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		const Point center(at.x + size / 2, at.y);
		if(isPlaced || !tradable)
		{
			parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(at, Point(size, size)), WidgetLayout::color(grid["dim"], ColorRGBA(21, 19, 15, 180))));
			if(isPlaced)
				parts.push_back(label(grid["mark"], inkText("placed"), center, ETextAlignment::TOPCENTER));
		}
		const JsonNode & expNode = grid["exp"];
		parts.push_back(label(expNode, tradable ? "+" + thousands(artifactExp(type->getId())) : inkText("cannot"), center, ETextAlignment::TOPCENTER,
			isPlaced || !tradable ? expNode["dimColor"] : expNode["color"]));
		const ArtifactInstanceID id = art->getId();
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(size, size)),
			tradable ? guarded([this, id](){ toggleArtifact(id); }) : std::function<void()>(),
			[type]()
			{
				CRClickPopup::createAndPush(type->getDescriptionTranslated(), std::make_shared<CComponent>(ComponentType::ARTIFACT, type->getId()));
			}, type->getNameTranslated()));
	}
	if(pages > 1)
	{
		const JsonNode & pager = grid["pager"];
		auto prev = std::make_shared<CButton>(WidgetLayout::point(pager["prev"], Point()), AnimationPath::fromJson(pager["prev"]["image"]), CButton::tooltip(),
			guarded([this](){ page--; build(); }), EShortcut::MOVE_LEFT);
		prev->block(page == 0);
		auto next = std::make_shared<CButton>(WidgetLayout::point(pager["next"], Point()), AnimationPath::fromJson(pager["next"]["image"]), CButton::tooltip(),
			guarded([this](){ page++; build(); }), EShortcut::MOVE_RIGHT);
		next->block(page + 1 >= pages);
		parts.push_back(prev);
		parts.push_back(next);
		parts.push_back(label(pager["text"], std::to_string(page + 1) + " / " + std::to_string(pages), Point(), ETextAlignment::TOPCENTER));
	}
}

/// 兵卒页：麾下每队一行（兵格、名字、每名修为、滑条、献几 / 共几）
void CInkAltarWindow::buildCreatures()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	int stacks = 0;
	for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
	{
		const auto * stack = hero->getStackPtr(SlotID(i));
		if(!stack)
			units[i] = 0;
		else
		{
			stacks++;
			units[i] = std::min(units[i], stack->getCount());
		}
	}
	MetaString head = MetaString::createFromTextID("vcmi.inkAltar.creatureHead");
	head.replaceNumber(stacks);
	parts.push_back(label(layout["head"], head.toString(&GAME->translator())));
	const JsonNode & noteNode = layout["note"];
	parts.push_back(std::make_shared<CMultiLineLabel>(Rect(WidgetLayout::point(noteNode, Point()), Point(number(noteNode["w"], 344), number(noteNode["h"], 30))),
		WidgetLayout::font(noteNode["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(noteNode["color"], Colors::WHITE), inkText("creatureNote")));

	const JsonNode & rows = layout["rows"];
	const JsonNode & face = rows["face"];
	const int size = number(face["size"], 36);
	const int inset = number(face["inset"], 2);
	int row = 0;
	for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
	{
		const auto * stack = hero->getStackPtr(SlotID(i));
		if(!stack)
			continue;
		const CCreature * creature = stack->getCreature();
		const Point at(number(rows["x"]), number(rows["y"]) + number(rows["step"], 41) * row);
		const JsonNode & frame = pick(face["frames"], InkHud::creatureTier(creature));
		if(frame.isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), at));
		parts.push_back(std::make_shared<CCoverImage>(creatureFace(creature), Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(size, size)), nullptr, [stack]()
		{
			CRClickPopup::createAndPush(stack->getCreature()->getNamePluralTranslated(), std::make_shared<CComponent>(ComponentType::CREATURE, stack->getCreatureID(), stack->getCount()));
		}));
		parts.push_back(label(rows["name"], creature->getNamePluralTranslated(), at));
		MetaString each = MetaString::createFromTextID("vcmi.inkAltar.each");
		each.replaceRawString(thousands(creatureExp(creature->getId())));
		parts.push_back(label(rows["each"], each.toString(&GAME->translator()), at));

		const JsonNode & sliderNode = rows["slider"];
		auto slider = std::make_shared<CSlider>(at + WidgetLayout::point(sliderNode, Point()), number(sliderNode["w"], 133), [this, i](int to)
		{
			setUnits(i, to, true);
		}, 0, std::max(1, stack->getCount()), units[i], Orientation::HORIZONTAL);
		WidgetLayout::applySliderSkin(slider, pick(sliderNode["skins"], row));
		parts.push_back(slider);
		const JsonNode & valueNode = rows["value"];
		rowValues[i] = label(valueNode, std::to_string(units[i]) + " / " + std::to_string(stack->getCount()), Point(0, at.y), ETextAlignment::TOPRIGHT);
		parts.push_back(rowValues[i]);
		row++;
	}
}

/// 祭台、合计、右栏与献祭键（拖滑条时只重建这一块）
void CInkAltarWindow::buildSummary()
{
	OBJECT_CONSTRUCTION;
	summary.clear();
	const JsonNode & layout = inkLayout();
	const bool artMode = mode == EMarketMode::ARTIFACT_EXP;
	const int64_t gain = totalExp();
	const int count = placedCount();
	shownLevel = hero->level;

	// 祭台环：放上的依次摆进几个位，点它取回
	const JsonNode & ring = layout["ring"];
	const auto & slots = ring["slots"].Vector();
	const int size = number(ring["size"], 49);
	const int inset = number(ring["inset"], 3);
	int index = 0;
	auto addRing = [&](const JsonNode & frame, std::shared_ptr<IImage> image, std::function<void()> onClick, std::function<void()> onPopup, int amount)
	{
		if(index >= static_cast<int>(slots.size()))
			return;
		const Point at = WidgetLayout::point(slots[index], Point());
		index++;
		if(auto glow = InkHud::Sprite::read(ring["glow"]).create(at))
			summary.push_back(glow);
		if(frame.isString())
			summary.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), at));
		summary.push_back(std::make_shared<CCoverImage>(image, Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		if(amount > 0)
			summary.push_back(std::make_shared<CLabel>(at.x + size - 3, at.y + size - 2, WidgetLayout::font(ring["count"]["font"], FONT_SMALL), ETextAlignment::BOTTOMRIGHT,
				WidgetLayout::color(ring["count"]["color"], Colors::WHITE), std::to_string(amount)));
		summary.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(size, size)), onClick, onPopup));
	};
	if(artMode)
	{
		for(const auto & id : placed)
		{
			const auto * art = hero->getArtByInstanceId(id);
			if(!art)
				continue;
			const CArtifact * type = art->getType();
			addRing(pick(ring["frames"], gradeOf(type)), artifactIcon(type), guarded([this, id](){ toggleArtifact(id); }), [type]()
			{
				CRClickPopup::createAndPush(type->getDescriptionTranslated(), std::make_shared<CComponent>(ComponentType::ARTIFACT, type->getId()));
			}, 0);
		}
	}
	else
	{
		for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
		{
			const auto * stack = hero->getStackPtr(SlotID(i));
			if(!stack || !units[i])
				continue;
			addRing(pick(ring["creatureFrames"], InkHud::creatureTier(stack->getCreature())), creatureFace(stack->getCreature()),
				guarded([this, i](){ units[i] = 0; build(); }), nullptr, units[i]);
		}
	}

	// 献上几件 · 得修为 +N（整句居中）
	const JsonNode & sum = layout["sum"];
	MetaString sumText = MetaString::createFromTextID(artMode ? "vcmi.inkAltar.sumArt" : "vcmi.inkAltar.sumCreature");
	sumText.replaceNumber(count);
	auto sumLabel = std::make_shared<CLabel>(0, number(sum["y"]), WidgetLayout::font(sum["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
		WidgetLayout::color(sum["color"], Colors::WHITE), sumText.toString(&GAME->translator()));
	auto sumValue = std::make_shared<CLabel>(0, number(sum["y"]) + number(sum["valueDy"]), WidgetLayout::font(sum["valueFont"], FONT_MEDIUM), ETextAlignment::TOPLEFT,
		WidgetLayout::color(sum["valueColor"], Colors::WHITE), "+" + thousands(gain));
	const int gap = number(sum["gap"], 8);
	const int width = static_cast<int>(sumLabel->getWidth()) + gap + static_cast<int>(sumValue->getWidth());
	const int left = number(sum["cx"]) - width / 2;
	sumLabel->moveTo(pos.topLeft() + Point(left, number(sum["y"])));
	sumValue->moveTo(pos.topLeft() + Point(left + static_cast<int>(sumLabel->getWidth()) + gap, number(sum["y"]) + number(sum["valueDy"])));
	summary.push_back(sumLabel);
	summary.push_back(sumValue);

	const JsonNode & takeNode = layout["takeBack"];
	auto take = std::make_shared<CButton>(WidgetLayout::point(takeNode, Point()), AnimationPath::fromJson(takeNode["image"]), CButton::tooltip(),
		guarded([this](){ takeAllBack(); }));
	take->block(count == 0);
	summary.push_back(take);
	const JsonNode & fillNode = layout[artMode ? "fillArt" : "fillCreature"];
	auto fill = std::make_shared<CButton>(WidgetLayout::point(fillNode, Point()), AnimationPath::fromJson(fillNode["image"]), CButton::tooltip(),
		guarded([this](){ fillAll(); }), EShortcut::MARKET_SACRIFICE_ALL);
	summary.push_back(fill);

	// 右栏：修士
	const JsonNode & heroNode = layout["hero"];
	const JsonNode & faceNode = heroNode["face"];
	const int faceSize = number(faceNode["size"], 53);
	if(auto face = InkHud::loadRoundFace(faceNode["dir"].String(), hero))
		summary.push_back(std::make_shared<CCoverImage>(face, Rect(WidgetLayout::point(faceNode, Point()), Point(faceSize, faceSize)), true));
	summary.push_back(label(heroNode["name"], GAME->translator().translate(hero->getNameTextID())));
	MetaString line = MetaString::createFromTextID("vcmi.inkAltar.heroLine");
	line.replaceRawString(InkHud::heroSchoolText(hero));
	line.replaceRawString(levelText(static_cast<int>(hero->level)));
	summary.push_back(label(heroNode["line"], line.toString(&GAME->translator())));

	// 修为条：本层已有（青）+ 献后（金）
	const auto & heroh = LIBRARY->heroh;
	const int64_t levelStart = heroh->reqExp(hero->level);
	const int64_t levelEnd = heroh->reqExp(hero->level + 1);
	const int64_t span = std::max<int64_t>(1, levelEnd - levelStart);
	const int64_t into = std::clamp<int64_t>(hero->exp - levelStart, 0, span);
	const JsonNode & bar = layout["bar"];
	const Point barAt = WidgetLayout::point(bar, Point());
	const int barW = number(bar["w"], 189);
	const int barH = number(bar["h"], 7);
	summary.push_back(std::make_shared<CPicture>(ImagePath::fromJson(bar["track"]), barAt));
	const int curW = static_cast<int>(barW * into / span);
	const int gainW = static_cast<int>(barW * std::min<int64_t>(span, into + gain) / span) - curW;
	if(gainW > 0)
		summary.push_back(std::make_shared<CPicture>(ImagePath::fromJson(bar["gain"]), Rect(curW, 0, gainW, barH), barAt.x + curW, barAt.y));
	if(curW > 0)
		summary.push_back(std::make_shared<CPicture>(ImagePath::fromJson(bar["cur"]), Rect(0, 0, curW, barH), barAt.x, barAt.y));
	const JsonNode & barText = layout["barText"];
	std::string progress = thousands(into) + " / " + thousands(span);
	if(gain > 0)
	{
		MetaString after = MetaString::createFromTextID("vcmi.inkAltar.gain");
		after.replaceRawString(thousands(gain));
		progress += "  " + colored(barText["gainColor"], after.toString(&GAME->translator()));
	}
	summary.push_back(label(barText, progress));

	// 献后境界与说明
	const int levelAfter = static_cast<int>(heroh->level(hero->exp + gain));
	const int levels = std::max(0, levelAfter - static_cast<int>(hero->level));
	const JsonNode & levelNode = layout["level"];
	std::string levelLine = levelText(static_cast<int>(hero->level));
	if(gain > 0)
		levelLine += colored(levelNode["arrowColor"], " → ") + colored(levelNode["toColor"], levelText(levelAfter));
	summary.push_back(label(levelNode, levelLine));
	std::string note;
	if(gain <= 0)
		note = inkText(artMode ? "noteArt" : "noteCreature");
	else if(levels == 0)
	{
		MetaString text = MetaString::createFromTextID("vcmi.inkAltar.noteStay");
		text.replaceRawString(thousands(levelEnd - hero->exp - gain));
		note = text.toString(&GAME->translator());
	}
	else if(levels == 1)
		note = inkText("noteOne");
	else
	{
		MetaString text = MetaString::createFromTextID("vcmi.inkAltar.noteMany");
		text.replaceRawString(WidgetLayout::chineseNumber(levels));
		text.replaceRawString(WidgetLayout::chineseNumber(levels));
		note = text.toString(&GAME->translator());
	}
	const JsonNode & noteNode = layout["levelNote"];
	summary.push_back(std::make_shared<CMultiLineLabel>(Rect(WidgetLayout::point(noteNode, Point()), Point(number(noteNode["w"], 200), number(noteNode["h"], 40))),
		WidgetLayout::font(noteNode["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(noteNode["color"], Colors::WHITE), note));

	// 放上的清单
	const JsonNode & list = layout["list"];
	const int maxRows = number(list["max"], 9);
	int row = 0;
	int more = 0;
	auto addRow = [&](const std::string & name, const JsonNode & color, int64_t exp)
	{
		if(row >= maxRows)
		{
			more++;
			return;
		}
		const Point offset(0, number(list["step"], 22) * row);
		summary.push_back(label(list, name, offset, ETextAlignment::TOPLEFT, color));
		summary.push_back(std::make_shared<CLabel>(number(list["valueX"]), number(list["y"]) + offset.y + number(list["valueDy"]), WidgetLayout::font(list["valueFont"], FONT_TINY),
			ETextAlignment::TOPRIGHT, WidgetLayout::color(list["valueColor"], Colors::WHITE), "+" + thousands(exp)));
		row++;
	};
	if(artMode)
	{
		for(const auto & id : placed)
			if(const auto * art = hero->getArtByInstanceId(id))
				addRow(art->getType()->getNameTranslated(), pick(list["colors"], gradeOf(art->getType())), artifactExp(art->getTypeId()));
	}
	else
	{
		for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
		{
			const auto * stack = hero->getStackPtr(SlotID(i));
			if(!stack || !units[i])
				continue;
			MetaString name = MetaString::createFromTextID("vcmi.inkAltar.listCreature");
			name.replaceRawString(stack->getCreature()->getNamePluralTranslated());
			name.replaceNumber(units[i]);
			addRow(name.toString(&GAME->translator()), list["creatureColor"], creatureExp(stack->getCreatureID()) * units[i]);
		}
	}
	if(row == 0)
		summary.push_back(label(list["none"], inkText("listNone")));
	if(more > 0)
	{
		MetaString text = MetaString::createFromTextID("vcmi.inkAltar.listMore");
		text.replaceNumber(more);
		summary.push_back(label(list["more"], text.toString(&GAME->translator()), Point(0, number(list["step"], 22) * row)));
	}

	const JsonNode & dealNode = layout["deal"];
	auto deal = std::make_shared<CButton>(WidgetLayout::point(dealNode, Point()), AnimationPath::fromJson(dealNode["image"]), CButton::tooltip(),
		guarded([this](){ sacrifice(); }), EShortcut::MARKET_DEAL);
	deal->block(count == 0 || !GAME->interface()->makingTurn);
	summary.push_back(deal);
	redraw();
}

void CInkAltarWindow::toggleArtifact(const ArtifactInstanceID & id)
{
	if(vstd::contains(placed, id))
		vstd::erase(placed, id);
	else
		placed.push_back(id);
	build();
}

/// 设某队献上几名；麾下至少留一名（要留时最后一名不让献）
void CInkAltarWindow::setUnits(int slot, int value, bool fromSlider)
{
	const auto * stack = hero->getStackPtr(SlotID(slot));
	if(!stack)
		return;
	int othersLeft = 0;
	for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
		if(i != slot && hero->getStackPtr(SlotID(i)))
			othersLeft += hero->getStackCount(SlotID(i)) - units[i];
	const int cap = stack->getCount() - (hero->needsLastStack() && othersLeft == 0 ? 1 : 0);
	units[slot] = std::clamp(value, 0, std::max(0, cap));
	if(rowValues[slot])
		rowValues[slot]->setText(std::to_string(units[slot]) + " / " + std::to_string(stack->getCount()));
	if(fromSlider && units[slot] != value)
	{
		// 滑到底被留下的那一名挡回：把滑块拉回来（拖动中不重建滑条本身）
		for(const auto & part : parts)
			if(auto slider = std::dynamic_pointer_cast<CSlider>(part); slider && slider->getAmount() == stack->getCount() && slider->getValue() == value)
				slider->scrollTo(units[slot]);
	}
	buildSummary();
}

void CInkAltarWindow::takeAllBack()
{
	placed.clear();
	units.fill(0);
	build();
}

/// 法宝页：凡器全放（能献的凡器都放上）；兵卒页：全部献上（要留时第一队留一名）
void CInkAltarWindow::fillAll()
{
	if(mode == EMarketMode::ARTIFACT_EXP)
	{
		for(const auto & slot : hero->artifactsInBackpack)
		{
			const auto * art = slot.getArt();
			if(art && art->getType()->isTradable() && gradeOf(art->getType()) == 0 && !vstd::contains(placed, art->getId()))
				placed.push_back(art->getId());
		}
	}
	else
	{
		std::optional<int> first;
		for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
			if(hero->getStackPtr(SlotID(i)))
			{
				units[i] = hero->getStackCount(SlotID(i));
				if(!first)
					first = i;
			}
		if(first && hero->needsLastStack())
			units[*first]--;
	}
	build();
}

/// 献祭：法宝按储物袋位置从后往前挪进祭坛储物格（免得前面挪走后后面的位置变了），再一并成交；兵卒直接成交
void CInkAltarWindow::sacrifice()
{
	auto & cb = GAME->interface()->cb;
	if(mode == EMarketMode::ARTIFACT_EXP)
	{
		std::vector<std::pair<ArtifactPosition, ArtifactInstanceID>> moves;
		for(const auto & id : placed)
			if(const auto * art = hero->getArtByInstanceId(id))
			{
				const ArtifactPosition position = hero->getArtPos(art);
				if(ArtifactUtils::isSlotBackpack(position))
					moves.emplace_back(position, id);
			}
		if(moves.empty())
			return;
		std::sort(moves.begin(), moves.end(), [](const auto & a, const auto & b) { return a.first.num > b.first.num; });
		std::vector<TradeItemSell> items;
		for(const auto & [position, id] : moves)
		{
			cb->swapArtifacts(ArtifactLocation(hero->id, position), ArtifactLocation(market->getObjInstanceID(), ArtifactPosition::ALTAR));
			items.push_back(id);
		}
		cb->trade(market->getObjInstanceID(), EMarketMode::ARTIFACT_EXP, items, std::vector<TradeItemBuy>(), std::vector<ui32>(), hero);
		placed.clear();
	}
	else
	{
		std::vector<TradeItemSell> items;
		std::vector<ui32> counts;
		for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
			if(units[i] > 0 && hero->getStackPtr(SlotID(i)))
			{
				items.push_back(SlotID(i));
				counts.push_back(units[i]);
			}
		if(items.empty())
			return;
		cb->trade(market->getObjInstanceID(), EMarketMode::CREATURE_EXP, items, std::vector<TradeItemBuy>(), counts, hero);
		units.fill(0);
	}
	build();
}

void CInkAltarWindow::updateArtifacts()
{
	build();
}

void CInkAltarWindow::updateExperience()
{
	buildSummary();
}

void CInkAltarWindow::updateSecondarySkills()
{
	buildSummary();
}

void CInkAltarWindow::activate()
{
	CWindowObject::activate();
	if(shownLevel != hero->level)
		ENGINE->dispatchMainThread(guarded([this](){ buildSummary(); }));
}

void CInkAltarWindow::updateGarrisons()
{
	build();
}

bool CInkAltarWindow::holdsGarrison(const CArmedInstance * army)
{
	return army == hero;
}

void CInkAltarWindow::close()
{
	// 万一有法宝挪进了祭坛储物格却没成交，关窗前放回修士身上（同原版离开时）
	if(const auto * storage = market->getArtifactsStorage(); storage && !storage->artifactsInBackpack.empty())
		GAME->interface()->cb->bulkMoveArtifacts(market->getObjInstanceID(), hero->id, false, true, true);
	auto callback = std::exchange(onClosed, nullptr);
	CWindowObject::close();
	if(callback)
		callback();
}
