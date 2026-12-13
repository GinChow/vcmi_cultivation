/*
 * InkRetreatWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkRetreatWindow.h"

#include "BattleInterface.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../adventureMap/InkHud.h"
#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CStack.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
const JsonNode & retreatLayout(InkRetreatWindow::Mode mode)
{
	return WidgetLayout::cached("config/widgets/battleWindow2.json")["inkRetreat"][mode == InkRetreatWindow::Mode::FLEE ? "flee" : "surrender"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkRetreat." + key);
}

/// 把 %s / %d 依次换成给定的字（MetaString 照原样替换）
std::string formatText(const std::string & key, const std::vector<std::string> & values)
{
	MetaString text = MetaString::createFromRawString(inkText(key));
	for(const auto & value : values)
		text.replaceRawString(value);
	return text.toString(&GAME->translator());
}

/// 整数加千位逗号（“20,750”）
std::string groupedNumber(int value)
{
	std::string text = std::to_string(value);
	for(int i = static_cast<int>(text.size()) - 3; i > (value < 0 ? 1 : 0); i -= 3)
		text.insert(i, ",");
	return text;
}

/// 本方参战的麾下（不算召来的、机关与箭塔），按场上顺序
std::vector<const CStack *> ownArmy(BattleInterface & owner)
{
	std::vector<const CStack *> result;
	for(const auto * stack : owner.getBattle()->battleGetStacks(CPlayerBattleCallback::ONLY_MINE))
		if(stack->alive() && stack->unitSlot().validSlot() && !stack->isClone())
			result.push_back(stack);
	return result;
}

/// 斗法里属于本方 / 对方的修士（没有时为空）
const CGHeroInstance * sideHero(BattleInterface & owner, bool mine)
{
	const PlayerColor me = owner.curInt->cb->getPlayerID().value_or(PlayerColor::NEUTRAL);
	for(const CGHeroInstance * hero : {owner.attackingHeroInstance, owner.defendingHeroInstance})
		if(hero && (hero->tempOwner == me) == mine)
			return hero;
	return nullptr;
}
}

bool InkRetreatWindow::available(Mode mode)
{
	return retreatLayout(mode)["background"].isString();
}

InkRetreatWindow::InkRetreatWindow(BattleInterface & owner, Mode mode, int cost, std::function<void()> onConfirm)
	: CWindowObject(WidgetLayout::windowOptions(retreatLayout(mode)["window"], PLAYER_COLORED), ImagePath::fromJson(retreatLayout(mode)["background"]))
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = retreatLayout(mode);

	cancelButton = std::make_shared<CButton>(WidgetLayout::point(layout["cancel"], Point()), AnimationPath::fromJson(layout["cancel"]["image"]),
		CButton::tooltipLocalized("vcmi.inkRetreat.cancel"), [this](){ close(); }, EShortcut::GLOBAL_CANCEL);
	confirmButton = std::make_shared<CButton>(WidgetLayout::point(layout["confirm"], Point()), AnimationPath::fromJson(layout["confirm"]["image"]),
		CButton::tooltipLocalized(mode == Mode::FLEE ? "vcmi.inkRetreat.flee" : "vcmi.inkRetreat.surrender"),
		[this, onConfirm]()
		{
			close();
			if(onConfirm)
				onConfirm();
		}, EShortcut::GLOBAL_ACCEPT);

	if(mode == Mode::FLEE)
		buildFlee(owner, layout);
	else
		buildSurrender(owner, layout, cost);
}

void InkRetreatWindow::buildFlee(BattleInterface & owner, const JsonNode & layout)
{
	const CGHeroInstance * hero = sideHero(owner, true);
	const std::string heroName = hero ? GAME->translator().translate(hero->getNameTextID()) : inkText("heroFallback");
	const auto army = ownArmy(owner);

	// 三行：左边是谁，右边是结果（第一、二行按好坏分色）
	const JsonNode & rows = layout["rows"];
	const std::array<std::pair<std::string, std::string>, 3> lines = {{
		{heroName, inkText("flee.hero")},
		{formatText("flee.army", {WidgetLayout::chineseNumber(static_cast<int>(army.size()))}), inkText("flee.armyLost")},
		{inkText("flee.after"), formatText("flee.afterValue", {heroName})},
	}};
	for(size_t i = 0; i < lines.size(); ++i)
	{
		const JsonNode & row = rows["lines"].Vector().at(i);
		const int y = static_cast<int>(row["y"].Integer());
		parts.push_back(std::make_shared<CLabel>(static_cast<int>(rows["keyX"].Integer()), y, WidgetLayout::font(rows["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(rows["keyColor"], Colors::WHITE), lines[i].first));
		parts.push_back(std::make_shared<CLabel>(static_cast<int>(rows["valueX"].Integer()), y, WidgetLayout::font(rows["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(row["color"], Colors::WHITE), lines[i].second));
	}

	// 一排变暗的兵种头像（居中），压一道朱线（线图按头像排宽从中间裁）
	const JsonNode & faces = layout["faces"];
	const int size = static_cast<int>(faces["size"].Integer());
	const int step = static_cast<int>(faces["step"].Integer());
	const int count = std::min(static_cast<int>(army.size()), 7);
	if(count == 0)
		return;
	const int width = size + step * (count - 1);
	const int left = static_cast<int>(faces["centerX"].Integer()) - width / 2;
	const int top = static_cast<int>(faces["y"].Integer());
	const auto & frames = faces["frames"].Vector();
	for(int i = 0; i < count; ++i)
	{
		const auto * creature = army[i]->unitType();
		const Point at(left + step * i, top);
		const int tier = InkHud::creatureTier(creature);
		if(tier < static_cast<int>(frames.size()) && frames[tier].isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), at));
		const int inset = static_cast<int>(faces["inset"].Integer());
		parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY),
			Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		if(faces["dim"].isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(faces["dim"]), at));
	}
	const JsonNode & strike = faces["strike"];
	auto strikeImage = ENGINE->renderHandler().loadImage(ImagePath::fromJson(strike["image"]), EImageBlitMode::WITH_SHADOW);
	if(strikeImage)
	{
		const int lineWidth = std::min(width + static_cast<int>(strike["overhang"].Integer()) * 2, strikeImage->width());
		const Rect source((strikeImage->width() - lineWidth) / 2, 0, lineWidth, strikeImage->height());
		parts.push_back(std::make_shared<CPicture>(strikeImage, source, left + width / 2 - lineWidth / 2, top + size / 2 - strikeImage->height() / 2));
	}
}

void InkRetreatWindow::buildSurrender(BattleInterface & owner, const JsonNode & layout, int cost)
{
	const CGHeroInstance * myHero = sideHero(owner, true);
	const CGHeroInstance * enemyHero = sideHero(owner, false);
	const std::string myName = myHero ? GAME->translator().translate(myHero->getNameTextID()) : inkText("heroFallback");

	// 传话的人：对方修士；野怪时是最强那队
	std::string speaker;
	const CCreature * speakerCreature = nullptr;
	if(enemyHero)
		speaker = GAME->translator().translate(enemyHero->getNameTextID());
	else
	{
		auto enemyStacks = owner.getBattle()->battleGetStacks(CPlayerBattleCallback::ONLY_ENEMY);
		auto strongest = vstd::maxElementByFun(enemyStacks, [](const CStack * stack){ return stack->unitType()->getAIValue(); });
		if(strongest != enemyStacks.end())
		{
			speakerCreature = (*strongest)->unitType();
			speaker = speakerCreature->getNameSingularTranslated();
		}
	}
	parts.push_back(WidgetLayout::label(layout["speaker"], Point(), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, formatText("surrender.speaker", {speaker})));

	const JsonNode & face = layout["face"];
	const int size = static_cast<int>(face["size"].Integer());
	const Point faceAt = WidgetLayout::point(face, Point());
	if(auto under = InkHud::Sprite::read(face["under"]).create())
		parts.push_back(under);
	std::shared_ptr<IImage> round = enemyHero ? InkHud::loadRoundFace(face["faceDir"].String(), enemyHero) : nullptr;
	if(round)
		parts.push_back(std::make_shared<CCoverImage>(round, Rect(faceAt, Point(size, size))));
	else
	{
		const int inner = size * 82 / 100;
		auto image = enemyHero
			? ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), enemyHero->getIconIndex(), 0, EImageBlitMode::COLORKEY)
			: (speakerCreature ? ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), speakerCreature->getIconIndex(), 0, EImageBlitMode::COLORKEY) : nullptr);
		if(image)
			parts.push_back(std::make_shared<CCoverImage>(image, Rect(faceAt + Point((size - inner) / 2, (size - inner) / 2), Point(inner, inner)), true));
	}
	if(auto ring = InkHud::Sprite::read(face["ring"]).create())
		parts.push_back(ring);

	const JsonNode & quote = layout["quote"];
	parts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(quote, Rect()), WidgetLayout::font(quote["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
		WidgetLayout::color(quote["color"], Colors::WHITE), formatText("surrender.quote", {std::to_string(cost)})));

	const int gold = owner.curInt->cb->getResourceAmount(EGameResID::GOLD);
	const JsonNode & costNode = layout["cost"];
	parts.push_back(WidgetLayout::label(costNode, Point(), FONT_MEDIUM, ETextAlignment::TOPLEFT, Colors::WHITE, "\xE2\x88\x92" + std::to_string(cost)));
	const JsonNode & haveNode = layout["have"];
	parts.push_back(std::make_shared<CLabel>(static_cast<int>(haveNode["x"].Integer()), static_cast<int>(haveNode["y"].Integer()), WidgetLayout::font(haveNode["font"], FONT_TINY),
		ETextAlignment::TOPLEFT, WidgetLayout::color(gold < cost ? haveNode["poorColor"] : haveNode["color"], Colors::WHITE),
		formatText("surrender.have", {groupedNumber(gold)})));

	const JsonNode & note = layout["note"];
	parts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(note, Rect()), WidgetLayout::font(note["font"], FONT_TINY), ETextAlignment::TOPLEFT,
		WidgetLayout::color(note["color"], Colors::WHITE), formatText(gold < cost ? "surrender.notePoor" : "surrender.note", {myName})));

	// 确认键上写“议和 · 价钱”
	const JsonNode & confirmText = layout["confirm"]["text"];
	confirmButton->setTextOverlay(formatText("surrender.confirm", {std::to_string(cost)}), WidgetLayout::font(confirmText["font"], FONT_MEDIUM),
		WidgetLayout::color(confirmText["color"], Colors::WHITE));
}
