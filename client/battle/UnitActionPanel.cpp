/*
 * UnitActionPanel.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "UnitActionPanel.h"

#include "BattleInterface.h"
#include "BattleActionsController.h"
#include "BattleTheme.h"

#include "../GameEngine.h"
#include "events/InputHandler.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../windows/CSpellWindow.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/json/JsonUtils.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/spells/CSpell.h"
#include "../GameInstance.h"

/// 选中的动作按钮外框色：主题键 "unitActionSelected"，透明（alpha 为 0）时不画框，由按钮自己的选中帧表示
static std::optional<ColorRGBA> selectedBorderColor()
{
	const ColorRGBA color = BattleTheme::color("unitActionSelected", Colors::WHITE);
	if(color.a == 0)
		return std::nullopt;
	return color;
}

UnitActionPanel::UnitActionPanel(BattleInterface & owner, int height)
	: CIntObject(0)
	, owner(owner)
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(LCLICK | SHOW_POPUP | MOVE);

	pos = Rect(0, 0, 52, height);
	const bool jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();
	background = std::make_shared<CFilledTexture>(BattleTheme::image("panelTexture", jadeTheme ? "cultivation/ui/jade/texture" : "DIBOXBCK"), pos);
	rect = std::make_shared<TransparentFilledRectangle>(Rect(0, 0, pos.w + 1, pos.h + 1), ColorRGBA(0, 0, 0, 0), BattleTheme::color("panelBorder", jadeTheme ? ColorRGBA(201, 205, 190, 0) : ColorRGBA(241, 216, 120, 255)));
}

UnitActionPanel::UnitActionPanel(BattleInterface & owner, const JsonNode & right)
	: CIntObject(0)
	, owner(owner)
	, desk(true)
	, deskStyle(right)
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(LCLICK | SHOW_POPUP | MOVE);

	const int key = right["key"].Integer();
	const int pitch = right["keyPitch"].Integer();
	// 水墨书案不放移动、攻击、射击等动作键（点战场与单位旁的行动菜单就够），actionSlots 写 0
	if(right["actionSlots"].isNumber())
		deskSlots = std::max<int>(0, right["actionSlots"].Integer());
	pos = Rect(pos.topLeft(), Point(std::max(0, deskSlots * pitch - (pitch - key)), key));
}

Point UnitActionPanel::slotPosition(int index) const
{
	if(desk)
		return Point(index * deskStyle["keyPitch"].Integer(), 0);
	return Point(2, 7 + 50 * index);
}

AnimationPath UnitActionPanel::buttonImage(const std::string & deskKey) const
{
	const auto & keys = deskStyle["keys"];
	if(!keys[deskKey].isNull())
		return AnimationPath::fromJson(keys[deskKey]);
	return AnimationPath::fromJson(keys["keyBlank"]);
}

void UnitActionPanel::restoreAllActions()
{
	owner.actionsController->resetCurrentStackPossibleActions();
}

void UnitActionPanel::setActions(int buttonIndex, const std::vector<PossiblePlayerBattleAction> & filteredActions)
{
	for (const auto & button : buttons)
		if (button != buttons.at(buttonIndex))
			button->setSelectedSilent(false);

	owner.actionsController->setPriorityActions(filteredActions);
	if (filteredActions.front().spellcast())
		owner.actionsController->enterCreatureCastingMode();
	owner.actionsController->setPriorityActions(filteredActions);
}

void UnitActionPanel::testAndAddAction(const std::vector<PossiblePlayerBattleAction> & allActions, const std::vector<PossiblePlayerBattleAction::Actions> & actionFilter, const ImagePath & iconPath, const std::string & descriptionTextID, const std::string & deskKey)
{
	std::vector<PossiblePlayerBattleAction> filteredActions;

	for (const auto & action : allActions)
		if (vstd::contains(actionFilter, action.get()))
			filteredActions.push_back(action);

	if (filteredActions.empty())
		return;

	int index = buttons.size();

	const auto & callback = [this, filteredActions, index](bool isSelected){ if (isSelected) setActions(index, filteredActions); else restoreAllActions(); };

	MetaString tooltip;
	tooltip.appendTextID(descriptionTextID);

	if(desk)
	{
		// 键上的图标是烘焙好的；选中时用悬停帧（描金发亮），不另描边
		auto button = std::make_shared<CToggleButton>(slotPosition(index), buttonImage(deskKey), CButton::tooltip(tooltip.toString(&GAME->translator())), callback);
		button->setHoverable(true);
		button->setAllowDeselection(true);
		buttons.push_back(button);
		return;
	}

	const bool jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();
	auto button = std::make_shared<CToggleButton>(slotPosition(index), BattleTheme::animation("unitActionButton", jadeTheme ? "cultivation/ui/jade/action" : "battleUnitAction"), CButton::tooltip(tooltip.toString(&GAME->translator())), callback);
	button->setOverlay(std::make_shared<CPicture>(iconPath));
	button->setHighlightedBorderColor(selectedBorderColor());
	button->setAllowDeselection(true);
	buttons.push_back(button);
}

void UnitActionPanel::testAndAddSpell(const std::vector<PossiblePlayerBattleAction> & allActions, const SpellID & spellFilter)
{
	std::vector<PossiblePlayerBattleAction> filteredActions;

	for (const auto & action : allActions)
		if (action.spellcast() && action.spell() == spellFilter)
			filteredActions.push_back(action);

	if (filteredActions.empty())
		return;

	int index = buttons.size();
	const auto & callback = [this, filteredActions, index](bool isSelected){ if (isSelected) setActions(index, filteredActions); else restoreAllActions();};

	MetaString tooltip;
	tooltip.appendTextID("core.genrltxt.26");
	tooltip.replaceName(spellFilter);

	std::string hoverText = tooltip.toString(&GAME->translator());
	std::string description = spellFilter.toSpell()->getDescriptionTranslated(0);


	if(desk)
	{
		// 兵种法术：空芯键上叠功法小图
		const int key = deskStyle["key"].Integer();
		auto button = std::make_shared<CToggleButton>(slotPosition(index), buttonImage("keyBlank"), CButton::tooltip(hoverText, description), callback);
		button->setHoverable(true);
		button->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("spellint"), spellFilter.getNum() + 1, Rect(0, 0, key - 12, (key - 12) * 3 / 4)));
		buttons.push_back(button);
		return;
	}

	const bool jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();
	auto button = std::make_shared<CToggleButton>(slotPosition(index), BattleTheme::animation("unitActionButton", jadeTheme ? "cultivation/ui/jade/action" : "battleUnitAction"), CButton::tooltip(hoverText, description), callback);
	button->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("spellint"), spellFilter.getNum() + 1));
	button->setHighlightedBorderColor(selectedBorderColor());
	buttons.push_back(button);
}

void UnitActionPanel::setPossibleActions(const std::vector<PossiblePlayerBattleAction> & newActions)
{
	OBJECT_CONSTRUCTION;

	buttons.clear();

	static const std::vector actionsMove = { PossiblePlayerBattleAction::MOVE_STACK };
	static const std::vector actionsInfo = { PossiblePlayerBattleAction::CREATURE_INFO, PossiblePlayerBattleAction::HERO_INFO };
	static const std::vector actionsShoot = { PossiblePlayerBattleAction::SHOOT };
	static const std::vector actionsGenie = { PossiblePlayerBattleAction::RANDOM_GENIE_SPELL };
	static const std::vector actionsAttack = { PossiblePlayerBattleAction::ATTACK, PossiblePlayerBattleAction::WALK_AND_ATTACK };
	static const std::vector actionsReturn = { PossiblePlayerBattleAction::ATTACK_AND_RETURN };
	static const std::vector actionsAttackLongWeapon = { PossiblePlayerBattleAction::LONG_WEAPON_ATTACK };

	const bool jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();

	testAndAddAction(newActions, actionsMove, ImagePath::builtin(jadeTheme ? "cultivation/ui/jade/actionMove" : "battle/actionMove"), "vcmi.battle.action.move", "keyMove");
	testAndAddAction(newActions, actionsReturn, ImagePath::builtin(jadeTheme ? "cultivation/ui/jade/actionReturn" : "battle/actionReturn"), "vcmi.battle.action.return", "keyReturn");
	testAndAddAction(newActions, actionsAttack, ImagePath::builtin(jadeTheme ? "cultivation/ui/jade/actionAttack" : "battle/actionAttack"), "vcmi.battle.action.attack", "keyAttack");
	testAndAddAction(newActions, actionsShoot, ImagePath::builtin(jadeTheme ? "cultivation/ui/jade/actionShoot" : "battle/actionShoot"), "vcmi.battle.action.shoot", "keyShoot");
	testAndAddAction(newActions, actionsGenie, ImagePath::builtin(jadeTheme ? "cultivation/ui/jade/actionGenie" : "battle/actionGenie"), "vcmi.battle.action.genie", "keyBlank");
	testAndAddAction(newActions, actionsAttackLongWeapon, ImagePath::builtin(jadeTheme ? "cultivation/ui/jade/actionLongWeapon" : "battle/actionLongWeapon"), "vcmi.battle.action.attackLongWeapon", "keyAttack");

	std::vector<SpellID> spells;

	for (const auto & action : newActions)
		if (action.spellcast())
			spells.push_back(action.spell());


	for (const auto & spell : spells)
		testAndAddSpell(newActions, spell);

	// Not really a unit action, so place it at the end
	const size_t beforeInfo = buttons.size();
	testAndAddAction(newActions, actionsInfo, ImagePath::builtin(jadeTheme ? "cultivation/ui/jade/actionInfo" : "battle/actionInfo"), "vcmi.battle.action.info", "keyInspect");

	// 整案上排只有 deskSlots 枚键：放不下时先去掉“察看”（右键兵种同样能看），再从后往前去掉
	if(desk && static_cast<int>(buttons.size()) > deskSlots)
	{
		if(buttons.size() > beforeInfo && !buttons.empty())
			buttons.pop_back();
		if(static_cast<int>(buttons.size()) > deskSlots)
			buttons.resize(deskSlots);
	}

	redraw();
}

void UnitActionPanel::show(Canvas & to)
{
	// 整案模式整窗每帧重画
	if(desk)
	{
		CIntObject::show(to);
		return;
	}

	showAll(to);
	CIntObject::show(to);
}
