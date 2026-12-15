/*
 * InkHud.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkHud.h"
#include "../windows/cultivation/CultivationWindows.h"

#include "AdventureMapInterface.h"
#include "../CPlayerInterface.h"
#include "../PlayerLocalState.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/WindowHandler.h"
#include "render/Canvas.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../windows/CCreatureWindow.h"
#include "../windows/InfoWindows.h"
#include "AdventureOptions.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/faction/CFaction.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/gameState/QuestInfo.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/mapObjects/army/CStackInstance.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/mapObjects/Quest.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/CCreatureHandler.h"

namespace
{
/// 文字控件：按 {"x","y","font","color","alignment","maxWidth"} 建，位置再加 offset
std::shared_ptr<CLabel> makeLabel(const JsonNode & node, const std::string & text, const Point & offset,
	EFonts font, const ColorRGBA & color, ETextAlignment alignment = ETextAlignment::TOPLEFT)
{
	return WidgetLayout::label(node, WidgetLayout::point(node, Point()) + offset, font, alignment, color, text);
}

/// 同 RenderHandler 找图的顺序：Sprites、Data 下都算
bool resourceExists(const std::string & path)
{
	const auto image = ImagePath::builtin(path);
	return CResourceHandler::get()->existsResource(image.addPrefix("SPRITES/")) || CResourceHandler::get()->existsResource(image.addPrefix("DATA/"));
}

/// 去掉模组前缀（"cultivation-core:castle" → "castle"）
std::string withoutScope(const std::string & key)
{
	auto colon = key.find(':');
	return colon == std::string::npos ? key : key.substr(colon + 1);
}

std::string translated(const std::string & id)
{
	return LIBRARY->generaltexth->translate(id);
}

std::shared_ptr<const CultivationRules> cultivationRules()
{
	return CultivationRules::get(GAME->interface()->cb->getSettings());
}
}

InkHud::Sprite InkHud::Sprite::read(const JsonNode & node)
{
	Sprite result;
	if(node.isString())
		result.image = ImagePath::fromJson(node);
	else if(node.isStruct() && !node["image"].isNull())
	{
		result.image = ImagePath::fromJson(node["image"]);
		result.position = WidgetLayout::point(node, Point());
	}
	return result;
}

std::shared_ptr<CPicture> InkHud::Sprite::create(const Point & offset) const
{
	if(image.empty())
		return nullptr;
	return std::make_shared<CPicture>(image, position + offset);
}

std::shared_ptr<IImage> InkHud::loadRoundFace(const std::string & dir, const CGHeroInstance * hero)
{
	if(!hero)
		return nullptr;
	return loadRoundFace(dir, hero->getPortraitSource().toHeroType());
}

std::shared_ptr<IImage> InkHud::loadRoundFace(const std::string & dir, const CHero * type)
{
	if(dir.empty() || !type || type->portraitLarge.empty())
		return nullptr;

	std::string name = type->portraitLarge;
	auto dot = name.rfind('.');
	if(dot != std::string::npos)
		name.erase(dot);
	boost::replace_all(name, "/", "_");
	const std::string path = dir + name;
	if(!resourceExists(path))
		return nullptr;
	return ENGINE->renderHandler().loadImage(ImagePath::builtin(path), EImageBlitMode::COLORKEY);
}

std::shared_ptr<IImage> InkHud::loadRoundTown(const std::string & dir, const CGTownInstance * town)
{
	if(dir.empty() || !town || !town->getFaction())
		return nullptr;
	const std::string path = dir + "town_" + withoutScope(town->getFaction()->getJsonKey());
	if(!resourceExists(path))
		return nullptr;
	return ENGINE->renderHandler().loadImage(ImagePath::builtin(path), EImageBlitMode::COLORKEY);
}

std::string InkHud::heroRealmText(const CGHeroInstance * hero)
{
	const auto rules = cultivationRules();
	if(!rules->enabled)
	{
		MetaString text = MetaString::createFromTextID("vcmi.inkHud.level");
		text.replaceNumber(hero->level);
		return text.toString(&GAME->translator());
	}
	const int realm = CultivationLogic::heroRealm(*rules, hero);
	// 英雄技能体系 P5：按修为成长的修士只写境界（一境一级，不再分层），修为满了写“· 圆满”，闭关中写“· 闭关”
	if(CultivationLogic::heroCultivates(*rules, hero))
	{
		const std::string name = translated("vcmi.inkHud.realm." + std::to_string(realm));
		const bool top = realm + 1 >= std::min<int>(rules->realmCount(), rules->heroBreakthrough.size());
		const char * state = hero->cultivation.inSeclusion() ? "vcmi.inkHud.realmSeclusion"
			: (!top && hero->cultivation.progress >= rules->heroMaxProgress ? "vcmi.inkHud.realmFull" : nullptr);
		if(!state)
			return name;
		MetaString text = MetaString::createFromTextID(state);
		text.replaceRawString(name);
		return text.toString(&GAME->translator());
	}
	const int layer = (static_cast<int>(hero->level) - 1) % rules->heroLevelsPerRealm + 1;
	return translated("vcmi.inkHud.realm." + std::to_string(realm)) + WidgetLayout::chineseNumber(layer) + translated("vcmi.inkHud.layer");
}

std::string InkHud::artifactClassKey(const CArtifact * artifact)
{
	switch(artifact->aClass)
	{
		case EArtifactClass::ART_TREASURE: return "treasure";
		case EArtifactClass::ART_MINOR: return "minor";
		case EArtifactClass::ART_MAJOR: return "major";
		case EArtifactClass::ART_RELIC: return "relic";
		default: return "special";
	}
}

std::string InkHud::heroSchoolText(const CGHeroInstance * hero)
{
	const auto rules = cultivationRules();
	if(rules->enabled)
	{
		if(const auto * school = rules->school(rules->schoolOfHeroClass(hero->getHeroClassID())))
			return school->name;
	}
	return hero->getHeroClass()->getNameTranslated();
}

int InkHud::stackTier(const CStackInstance * stack)
{
	return stack ? creatureTier(stack->getCreature()) : 0;
}

std::string InkHud::buildingShortName(const std::string & name)
{
	static const std::string numerals = "一二三四五六七八九十";
	for(const std::string suffix : {"阶", "级", "层"})
	{
		if(!boost::algorithm::ends_with(name, suffix))
			continue;
		const std::string stem = name.substr(0, name.size() - suffix.size());
		size_t cut = stem.size();
		// 汉字数字在 UTF-8 里各占 3 字节，按整字往前剥
		while(cut > 3)
		{
			const size_t at = numerals.find(stem.substr(cut - 3, 3));
			if(at == std::string::npos || at % 3 != 0)
				break;
			cut -= 3;
		}
		if(cut < stem.size())
			return stem.substr(0, cut);
	}
	return name;
}

int InkHud::creatureTier(const CCreature * creature)
{
	if(!creature)
		return 0;
	const auto cultivation = CreatureCultivation::of(creature);
	if(cultivation.isCultivator() && cultivation.realm >= 1)
		return std::clamp(cultivation.realm, 1, 5);
	// 凡人、妖兽与原版兵种按等级折算：1～2 级算炼气，往上每级一阶
	return std::clamp(creature->getLevel() - 1, 1, 5);
}

CCoverImage::CCoverImage(std::shared_ptr<IImage> picture, const Rect & target, bool roundShape, double anchorY)
	: image(std::move(picture))
	, round(roundShape)
{
	pos = target + pos.topLeft();
	if(!image)
		return;
	const Point size = image->dimensions();
	if(size.x <= 0 || size.y <= 0)
		return;
	// 放大到盖住目标框（取较大的缩放比），水平居中裁、竖直默认从顶上裁（头像露脸）
	const double scale = std::max(static_cast<double>(target.w) / size.x, static_cast<double>(target.h) / size.y);
	const Point scaled(std::max(target.w, static_cast<int>(std::lround(size.x * scale))), std::max(target.h, static_cast<int>(std::lround(size.y * scale))));
	if(scaled != size)
		image->scaleTo(scaled, EScalingAlgorithm::BILINEAR);
	source = Rect((scaled.x - target.w) / 2, static_cast<int>(std::lround((scaled.y - target.h) * anchorY)), target.w, target.h);
}

void CCoverImage::showAll(Canvas & to)
{
	if(!image)
		return;
	if(!round)
	{
		to.draw(image, pos.topLeft(), source);
		return;
	}
	const double rx = source.w / 2.0;
	const double ry = source.h / 2.0;
	for(int y = 0; y < source.h; ++y)
	{
		const double dy = (y + 0.5 - ry) / ry;
		if(std::abs(dy) >= 1.0)
			continue;
		const double half = rx * std::sqrt(1.0 - dy * dy);
		const int x0 = static_cast<int>(std::lround(rx - half));
		const int x1 = static_cast<int>(std::lround(rx + half));
		if(x1 > x0)
			to.draw(image, pos.topLeft() + Point(x0, y), Rect(source.x + x0, source.y + y, x1 - x0, 1));
	}
}

// ---------------- 修士卡 ----------------

CInkHeroCard::CInkHeroCard(const Rect & area, const JsonNode & layout)
	: CIntObject(LCLICK | SHOW_POPUP | HOVER)
	, config(layout)
{
	pos = area;
	refresh();
}

void CInkHeroCard::buildPortrait(const std::shared_ptr<IImage> & round, const std::function<std::shared_ptr<IImage>()> & fallback)
{
	const JsonNode & node = config["portrait"];
	const int size = node["size"].Integer();
	portraitArea = Rect(pos.topLeft() + WidgetLayout::point(node, Point()), Point(size, size));

	if(auto under = InkHud::Sprite::read(config["under"]).create())
		parts.push_back(under);
	if(round)
		parts.push_back(std::make_shared<CCoverImage>(round, portraitArea - pos.topLeft()));
	else
	{
		// 没有圆脸图：方头像缩到圆框内接正方形（约 0.72 倍直径）里，免得四角露出环外
		const int inner = size * 72 / 100;
		const Rect box(portraitArea.topLeft() - pos.topLeft() + Point((size - inner) / 2, (size - inner) / 2), Point(inner, inner));
		parts.push_back(std::make_shared<CCoverImage>(fallback(), box));
	}
	if(auto ring = InkHud::Sprite::read(config["ring"]).create())
		parts.push_back(ring);
}

void CInkHeroCard::buildBar(const JsonNode & node, double ratio, const std::string & value)
{
	if(node.isNull())
		return;
	const Point at = WidgetLayout::point(node, Point());
	if(auto back = InkHud::Sprite::read(node["back"]).create(at))
		parts.push_back(back);
	const ImagePath fillPath = ImagePath::fromJson(node["fill"]);
	if(!fillPath.empty() && ratio > 0)
	{
		auto fill = ENGINE->renderHandler().loadImage(fillPath, EImageBlitMode::COLORKEY);
		const Point size = fill->dimensions();
		const int width = std::clamp(static_cast<int>(std::lround(size.x * std::min(1.0, ratio))), 1, size.x);
		parts.push_back(std::make_shared<CPicture>(fill, Rect(0, 0, width, size.y), at.x, at.y));
	}
	parts.push_back(makeLabel(node["value"], value, Point(), FONT_TINY, Colors::WHITE));
}

void CInkHeroCard::buildHero()
{
	buildPortrait(InkHud::loadRoundFace(config["faceDir"].String(), hero), [this]()
	{
		return ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY);
	});

	if(auto decor = InkHud::Sprite::read(config["heroDecor"]).create())
		parts.push_back(decor);

	// 等级章：圆章图居中写等级数
	const JsonNode & levelNode = config["level"];
	if(auto disk = InkHud::Sprite::read(levelNode).create())
	{
		parts.push_back(disk);
		JsonNode textNode = levelNode;
		textNode["x"].Integer() = disk->pos.x - pos.x + disk->pos.w / 2;
		textNode["y"].Integer() = disk->pos.y - pos.y + disk->pos.h / 2;
		parts.push_back(makeLabel(textNode, CultivationUI::realmShort(hero), Point(), FONT_SMALL, Colors::WHITE, ETextAlignment::CENTER)); // 修士写境界首字（P5）
	}

	auto name = makeLabel(config["name"], GAME->translator().translate(hero->getNameTextID()), Point(), FONT_BIG, Colors::WHITE);
	parts.push_back(name);

	// 流派签：接在名字右边 gap 像素，图上居中写流派名
	const JsonNode & tagNode = config["tag"];
	const ImagePath tagImage = ImagePath::fromJson(tagNode["image"]);
	if(!tagImage.empty())
	{
		const int nameRight = name->pos.x - pos.x + static_cast<int>(name->getWidth());
		auto tag = std::make_shared<CPicture>(tagImage, Point(nameRight + tagNode["gap"].Integer(), tagNode["y"].Integer()));
		parts.push_back(tag);
		JsonNode textNode = tagNode;
		textNode["x"].Integer() = tag->pos.x - pos.x + tag->pos.w / 2;
		textNode["y"].Integer() = tag->pos.y - pos.y + tag->pos.h / 2;
		parts.push_back(makeLabel(textNode, InkHud::heroSchoolText(hero), Point(), FONT_TINY, Colors::WHITE, ETextAlignment::CENTER));
	}

	int soldiers = 0;
	for(const auto & slot : hero->Slots())
		soldiers += slot.second->getCount();
	MetaString info = MetaString::createFromTextID("vcmi.inkHud.heroLine");
	info.replaceRawString(InkHud::heroRealmText(hero));
	info.replaceNumber(soldiers);
	parts.push_back(makeLabel(config["info"], info.toString(&GAME->translator()), Point(), FONT_SMALL, Colors::WHITE));

	const int moveLimit = std::max(1, hero->movementPointsLimit());
	const double moveRatio = static_cast<double>(hero->movementPointsRemaining()) / moveLimit;
	buildBar(config["bars"]["move"], moveRatio, std::to_string(static_cast<int>(std::lround(std::min(1.0, moveRatio) * 100))) + "%");

	const int manaLimit = std::max(1, hero->manaLimit());
	buildBar(config["bars"]["mana"], static_cast<double>(hero->mana) / manaLimit, std::to_string(hero->mana) + "/" + std::to_string(hero->manaLimit()));
}

void CInkHeroCard::buildTown()
{
	buildPortrait(InkHud::loadRoundTown(config["faceDir"].String(), town), [this]()
	{
		const auto & icons = town->getTown()->clientInfo.icons;
		const bool capped = town->built >= GAME->interface()->cb->getSettings().getInteger(EGameSettings::TOWNS_BUILDINGS_PER_TURN_CAP);
		return ENGINE->renderHandler().loadImage(AnimationPath::builtin("ITPT"), icons[town->hasFort()][capped], 0, EImageBlitMode::COLORKEY);
	});

	if(auto decor = InkHud::Sprite::read(config["townDecor"]).create())
		parts.push_back(decor);

	auto name = makeLabel(config["name"], GAME->translator().translate(town->getNameTextID()), Point(), FONT_BIG, Colors::WHITE);
	parts.push_back(name);

	const JsonNode & tagNode = config["tag"];
	const ImagePath tagImage = ImagePath::fromJson(tagNode["image"]);
	if(!tagImage.empty() && town->getFaction())
	{
		const int nameRight = name->pos.x - pos.x + static_cast<int>(name->getWidth());
		auto tag = std::make_shared<CPicture>(tagImage, Point(nameRight + tagNode["gap"].Integer(), tagNode["y"].Integer()));
		parts.push_back(tag);
		JsonNode textNode = tagNode;
		textNode["x"].Integer() = tag->pos.x - pos.x + tag->pos.w / 2;
		textNode["y"].Integer() = tag->pos.y - pos.y + tag->pos.h / 2;
		parts.push_back(makeLabel(textNode, town->getFaction()->getNameTranslated(), Point(), FONT_TINY, Colors::WHITE, ETextAlignment::CENTER));
	}

	int soldiers = 0;
	for(const auto & slot : town->Slots())
		soldiers += slot.second->getCount();
	MetaString info = MetaString::createFromTextID("vcmi.inkHud.townLine");
	info.replaceRawString(WidgetLayout::chineseNumber(std::max(0, town->hallLevel()) + 1));
	info.replaceNumber(soldiers);
	parts.push_back(makeLabel(config["info"], info.toString(&GAME->translator()), Point(), FONT_SMALL, Colors::WHITE));
}

void CInkHeroCard::refresh()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	portraitArea = Rect();
	hero = GAME->interface()->localState->getCurrentHero();
	town = hero ? nullptr : GAME->interface()->localState->getCurrentTown();

	if(hero)
		buildHero();
	else if(town)
		buildTown();
	redraw();
}

bool CInkHeroCard::receiveEvent(const Point & position, int eventType) const
{
	// 只有头像与文字一带接点击，四周的墨晕不挡地图
	return (hero || town) && CIntObject::receiveEvent(position, eventType);
}

void CInkHeroCard::clickPressed(const Point & cursorPosition)
{
	if(!portraitArea.isInside(cursorPosition))
		return;
	if(hero)
		GAME->interface()->openHeroWindow(hero);
	else if(town)
		GAME->interface()->openTownWindow(town);
}

void CInkHeroCard::showPopupWindow(const Point & cursorPosition)
{
	if(hero)
		CRClickPopup::createAndPush(hero, cursorPosition);
	else if(town)
		CRClickPopup::createAndPush(town, cursorPosition);
}

void CInkHeroCard::hover(bool on)
{
	if(!on)
	{
		ENGINE->statusbar()->clear();
		return;
	}
	if(hero)
		ENGINE->statusbar()->write(GAME->translator().translate(hero->getNameTextID()) + " · " + InkHud::heroRealmText(hero));
	else if(town)
		ENGINE->statusbar()->write(GAME->translator().translate(town->getNameTextID()));
}

// ---------------- 麾下栏 ----------------

CInkArmyBar::CInkArmyBar(const Rect & area, const JsonNode & layout)
	: CIntObject(LCLICK | SHOW_POPUP | HOVER | MOVE)
	, config(layout)
{
	pos = area;
	refresh();
}

void CInkArmyBar::refresh()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	slotAreas.clear();
	army = GAME->interface()->localState->getCurrentArmy();

	const JsonNode & slots = config["slots"];
	const Point first = WidgetLayout::point(slots, Point());
	const int size = slots["size"].Integer();
	const Point step = slots["step"].isStruct() ? WidgetLayout::point(slots["step"], Point()) : Point(slots["step"].Integer(), 0);
	const auto & frames = config["frames"].Vector();
	const JsonNode & insetNode = config["face"]["inset"];
	const int inset = insetNode.isNumber() ? insetNode.Integer() : 0;

	if(auto decor = InkHud::Sprite::read(config["decor"]).create())
		parts.push_back(decor);

	for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
	{
		const Point at = first + step * i;
		slotAreas.emplace_back(pos.topLeft() + at, Point(size, size));
		const CStackInstance * stack = army ? army->getStackPtr(SlotID(i)) : nullptr;
		const int tier = InkHud::stackTier(stack);
		if(tier < static_cast<int>(frames.size()) && frames[tier].isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), at));
		if(!stack)
			continue;
		auto face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), stack->getCreature()->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		parts.push_back(std::make_shared<CCoverImage>(face, Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		// 头像下半渐隐进阶位色：按阶取 shades[阶]（同色格底图的下半截），没写时用统一的 shade
		const auto & shades = config["shades"].Vector();
		const JsonNode & shadeNode = tier < static_cast<int>(shades.size()) ? shades[tier] : config["shade"];
		if(auto shade = InkHud::Sprite::read(shadeNode).create(at))
			parts.push_back(shade);
		const JsonNode & countNode = config["count"];
		const Point countAt = at + Point(size, size) + WidgetLayout::point(countNode, Point(-4, -3));
		parts.push_back(std::make_shared<CLabel>(countAt.x, countAt.y, WidgetLayout::font(countNode["font"], FONT_SMALL), ETextAlignment::BOTTOMRIGHT,
			WidgetLayout::color(countNode["color"], Colors::WHITE), std::to_string(stack->getCount())));
	}
	redraw();
}

int CInkArmyBar::slotAt(const Point & position) const
{
	for(size_t i = 0; i < slotAreas.size(); ++i)
		if(slotAreas[i].isInside(position))
			return static_cast<int>(i);
	return -1;
}

bool CInkArmyBar::receiveEvent(const Point & position, int eventType) const
{
	// 只有兵位接事件，格间缝隙与底下的墨晕不挡地图
	return army && slotAt(position) >= 0;
}

void CInkArmyBar::clickPressed(const Point & cursorPosition)
{
	if(const auto * hero = dynamic_cast<const CGHeroInstance *>(army))
		GAME->interface()->openHeroWindow(hero);
	else if(const auto * town = dynamic_cast<const CGTownInstance *>(army))
		GAME->interface()->openTownWindow(town);
}

void CInkArmyBar::showPopupWindow(const Point & cursorPosition)
{
	const int slot = slotAt(cursorPosition);
	if(slot < 0 || !army)
		return;
	if(const CStackInstance * stack = army->getStackPtr(SlotID(slot)))
		ENGINE->windows().createAndPushWindow<CStackWindow>(stack, true);
}

void CInkArmyBar::hover(bool on)
{
	if(!on)
		ENGINE->statusbar()->clear();
}

void CInkArmyBar::mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance)
{
	const int slot = slotAt(cursorPosition);
	const CStackInstance * stack = (slot >= 0 && army) ? army->getStackPtr(SlotID(slot)) : nullptr;
	if(stack)
		ENGINE->statusbar()->write(stack->getCreature()->getNamePluralTranslated() + " × " + std::to_string(stack->getCount()));
	else
		ENGINE->statusbar()->clear();
}

// ---------------- 行旅栏 ----------------

bool CInkQuestTracker::collapsed = false;

CInkQuestTracker::CInkQuestTracker(const Rect & area, const JsonNode & layout)
	: CIntObject(LCLICK | HOVER | MOVE)
	, config(layout)
{
	pos = area;
	refresh();
}

void CInkQuestTracker::collectEntries()
{
	entries.clear();
	auto * cb = GAME->interface()->cb.get();
	const auto rules = cultivationRules();

	// 主线：地图的胜利条件；点开剧情说明
	Entry main;
	main.kind = "main";
	main.text = cb->getMapHeader()->victoryMessage.toString(&GAME->translator());
	main.onClick = []() { AdventureOptions::showScenarioInfo(); };
	main.hover = main.text;
	entries.push_back(main);

	// 宗门：各城修炼院里正在培养的批次、藏经阁里正在参悟的功法
	for(const auto * town : GAME->interface()->localState->getOwnedTowns())
	{
		for(const auto & batch : town->cultivation.batches)
		{
			Entry entry;
			entry.kind = "sect";
			MetaString text = MetaString::createFromTextID("vcmi.inkHud.quest.train");
			text.replaceRawString(GAME->translator().translate(town->getNameTextID()));
			text.replaceRawString(batch.target.toCreature()->getNamePluralTranslated());
			entry.text = text.toString(&GAME->translator());
			if(batch.stagePaid)
			{
				MetaString right = MetaString::createFromTextID("vcmi.inkHud.daysLeft");
				right.replaceNumber(batch.turnsLeft);
				entry.right = right.toString(&GAME->translator());
			}
			else
				entry.right = translated("vcmi.inkHud.paused");
			entry.onClick = [town]() { GAME->interface()->openTownWindow(town); };
			entry.hover = entry.text;
			entries.push_back(entry);
		}
	}
	if(const PlayerState * player = cb->getPlayerState(GAME->interface()->playerID, false))
	{
		for(const auto & project : player->cultivation.projects)
		{
			const auto * school = rules->school(project.school);
			if(!school)
				continue;
			Entry entry;
			entry.kind = "sect";
			MetaString text = MetaString::createFromTextID("vcmi.inkHud.quest.research");
			text.replaceRawString(school->name);
			text.replaceRawString(translated("vcmi.inkHud.realm." + std::to_string(project.realm)));
			entry.text = text.toString(&GAME->translator());
			entry.right = std::to_string(std::clamp(project.progress / 100, 0, 100)) + "%";
			const auto * town = cb->getTown(project.town);
			if(town)
				entry.onClick = [town]() { GAME->interface()->openTownWindow(town); };
			entry.hover = entry.text;
			entries.push_back(entry);
		}
	}

	// 支线：任务日志里还没完成的任务；点了把地图移到任务所在
	const int today = cb->getCalendar().getCurrentDay();
	for(const auto & info : cb->getMyQuests())
	{
		if(!info.isDisplayable(cb))
			continue;
		const Quest * quest = info.getQuest(cb);
		if(!quest || quest->isCompleted)
			continue;
		Entry entry;
		entry.kind = "side";
		const auto * object = info.getObject(cb);
		// 同任务日志窗（CQuestLog::getItemText）：任务说明里的 %s 填发布人或任务所在物件名
		MetaString text;
		quest->getQuestlogText(cb, text, false);
		if(info.hasObjectInstance())
		{
			const auto * source = object ? object->asQuestSource() : nullptr;
			const std::string giver = source ? source->getQuestGiverName() : "";
			if(!giver.empty())
			{
				MetaString toSeer;
				toSeer.appendTextID("core.genrltxt.347");
				toSeer.replaceTextID(giver);
				text.replaceRawString(toSeer.toString(&GAME->translator()));
			}
			else if(object)
				text.replaceRawString(object->getObjectName().toString(&GAME->translator()));
		}
		entry.text = text.toString(&GAME->translator());
		if(quest->lastDay >= 0)
		{
			MetaString right = MetaString::createFromTextID("vcmi.inkHud.daysLeft");
			right.replaceNumber(std::max(0, quest->lastDay - today + 1));
			entry.right = right.toString(&GAME->translator());
		}
		if(object)
		{
			const int3 tile = object->visitablePos();
			entry.onClick = [tile]() { adventureInt->centerOnTile(tile); };
		}
		entry.hover = entry.text;
		entries.push_back(entry);
	}
}

void CInkQuestTracker::refresh()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	rowAreas.clear();
	collectEntries();

	if(auto title = InkHud::Sprite::read(config["title"]).create())
	{
		parts.push_back(title);
		titleArea = title->pos;
	}
	const JsonNode & toggle = config["toggle"];
	if(auto icon = InkHud::Sprite::read(collapsed ? toggle["collapsed"] : toggle["expanded"]).create(WidgetLayout::point(toggle, Point())))
	{
		parts.push_back(icon);
		toggleArea = icon->pos;
	}

	int bottom = std::max(titleArea.y + titleArea.h, toggleArea.y + toggleArea.h) - pos.y;
	if(!collapsed)
	{
		const JsonNode & rows = config["rows"];
		const Point first = WidgetLayout::point(rows, Point());
		const int step = rows["step"].Integer();
		const int width = rows["width"].Integer();
		const int height = rows["height"].Integer();
		const size_t maxRows = rows["max"].isNumber() ? rows["max"].Integer() : 4;
		const JsonNode & textNode = config["text"];
		const JsonNode & labelNode = config["label"];
		const JsonNode & rightNode = config["right"];

		for(size_t i = 0; i < entries.size() && i < maxRows; ++i)
		{
			const Entry & entry = entries[i];
			const JsonNode & kind = config["kinds"][entry.kind];
			const Point at = first + Point(0, step * static_cast<int>(i));
			rowAreas.emplace_back(pos.topLeft() + at, Point(width, height));
			if(kind["strip"].isString())
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(kind["strip"]), at));
			if(auto icon = InkHud::Sprite::read(kind["icon"]).create(at))
				parts.push_back(icon);

			const Point labelAt = at + WidgetLayout::point(labelNode, Point());
			auto label = std::make_shared<CLabel>(labelAt.x, labelAt.y, WidgetLayout::font(labelNode["font"], FONT_SMALL), ETextAlignment::CENTERLEFT,
				WidgetLayout::color(kind["labelColor"], Colors::YELLOW), kind["label"].String());
			parts.push_back(label);

			const int textX = label->pos.x - pos.x + static_cast<int>(label->getWidth()) + textNode["gap"].Integer();
			const int rightWidth = entry.right.empty() ? 0 : rightNode["width"].Integer();
			const int textWidth = std::max(10, at.x + width - rightWidth - textX - 4);
			auto text = std::make_shared<CLabel>(textX, labelAt.y, WidgetLayout::font(textNode["font"], FONT_SMALL), ETextAlignment::CENTERLEFT,
				WidgetLayout::color(textNode["color"], Colors::WHITE), entry.text, textWidth);
			parts.push_back(text);

			if(!entry.right.empty())
			{
				const Point rightAt = at + Point(width, 0) + WidgetLayout::point(rightNode, Point(-8, 0));
				parts.push_back(std::make_shared<CLabel>(rightAt.x, labelAt.y, WidgetLayout::font(rightNode["font"], FONT_TINY), ETextAlignment::CENTERRIGHT,
					WidgetLayout::color(rightNode["color"], Colors::WHITE), entry.right));
			}
			bottom = std::max(bottom, at.y + height);
		}
	}
	// 收起时只占题头一行，底下的地图照常能点
	pos.h = bottom;
	redraw();
}

int CInkQuestTracker::rowAt(const Point & position) const
{
	for(size_t i = 0; i < rowAreas.size(); ++i)
		if(rowAreas[i].isInside(position))
			return static_cast<int>(i);
	return -1;
}

bool CInkQuestTracker::receiveEvent(const Point & position, int eventType) const
{
	return titleArea.isInside(position) || toggleArea.isInside(position) || rowAt(position) >= 0;
}

void CInkQuestTracker::clickPressed(const Point & cursorPosition)
{
	if(toggleArea.isInside(cursorPosition))
	{
		collapsed = !collapsed;
		refresh();
		return;
	}
	if(titleArea.isInside(cursorPosition))
	{
		GAME->interface()->showQuestLog();
		return;
	}
	const int row = rowAt(cursorPosition);
	if(row >= 0 && row < static_cast<int>(entries.size()) && entries[row].onClick)
		entries[row].onClick();
}

void CInkQuestTracker::hover(bool on)
{
	if(!on)
		ENGINE->statusbar()->clear();
}

void CInkQuestTracker::mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance)
{
	if(toggleArea.isInside(cursorPosition))
		ENGINE->statusbar()->write(translated(collapsed ? "vcmi.inkHud.expand" : "vcmi.inkHud.collapse"));
	else if(titleArea.isInside(cursorPosition))
		ENGINE->statusbar()->write(translated("vcmi.inkHud.openQuestLog"));
	else
	{
		const int row = rowAt(cursorPosition);
		if(row >= 0 && row < static_cast<int>(entries.size()))
			ENGINE->statusbar()->write(entries[row].hover);
		else
			ENGINE->statusbar()->clear();
	}
}

CInkWorldViewStats::CInkWorldViewStats(const Rect & area, const JsonNode & layout)
	: config(layout)
{
	pos = area;
	refresh();
}

void CInkWorldViewStats::refresh()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	if(!GAME->interface() || !GAME->interface()->cb)
		return;
	auto * cb = GAME->interface()->cb.get();
	const PlayerColor me = GAME->interface()->playerID;

	// 与察看世界地图上画图标的归类一致（MapRendererWorldViewContext::selectOverlayImageForObject）
	std::map<std::string, int> seen;
	std::map<int, int> minesSeen;
	std::map<int, int> minesOurs;
	for(const auto * object : cb->getAllVisitableObjs())
	{
		const auto id = object->ID;
		if(id == Obj::TOWN)
			seen["town"]++;
		else if(id == Obj::HERO)
			seen["hero"]++;
		else if(id == Obj::ARTIFACT)
			seen["artifact"]++;
		else if(id == Obj::MONOLITH_ONE_WAY_ENTRANCE || id == Obj::MONOLITH_ONE_WAY_EXIT || id == Obj::MONOLITH_TWO_WAY)
			seen["teleport"]++;
		else if(id == Obj::SUBTERRANEAN_GATE)
			seen["gate"]++;
		else if(id == Obj::MINE)
		{
			if(const auto * mine = dynamic_cast<const CGMine *>(object))
			{
				minesSeen[mine->producedResource.getNum()]++;
				if(mine->getOwner() == me)
					minesOurs[mine->producedResource.getNum()]++;
			}
		}
	}

	const EFonts font = WidgetLayout::font(config["font"], FONT_SMALL);
	for(const auto & node : config["counts"].Vector())
	{
		const std::string what = node["what"].String();
		std::string text;
		bool zero = false;
		if(what == "mine")
		{
			const int resource = static_cast<int>(node["resource"].Integer());
			const int total = minesSeen[resource];
			const int ours = minesOurs[resource];
			zero = total == 0;
			text = total == 0 && node["dashWhenNone"].Bool() ? "—" : std::to_string(ours) + " / " + std::to_string(total);
		}
		else
		{
			const int total = seen[what];
			zero = total == 0;
			text = std::to_string(total);
		}
		const Point at = pos.topLeft() + WidgetLayout::point(node, Point());
		parts.push_back(std::make_shared<CLabel>(at.x - pos.x, at.y - pos.y, font, ETextAlignment::TOPRIGHT,
			WidgetLayout::color(zero ? config["zeroColor"] : config["color"], Colors::WHITE), text));
	}
	redraw();
}

