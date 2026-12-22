/*
 * QuickSpellPanel.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "QuickSpellPanel.h"

#include "BattleDesk.h"
#include "BattleFieldController.h"
#include "BattleInterface.h"
#include "BattleWindow.h"
#include "BattleTheme.h"

#include "../GameEngine.h"
#include "events/InputHandler.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../windows/CSpellWindow.h"
#include "../windows/InfoWindows.h"
#include "../adventureMap/InkHud.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "../windows/cultivation/CultivationWindows.h"
#include "../widgets/CComponent.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/json/JsonUtils.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/spells/CSpellHandler.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../GameInstance.h"

QuickSpellPanel::QuickSpellPanel(BattleInterface & owner, bool twoColumns)
	: CIntObject(0)
	, owner(owner)
	, columns(twoColumns ? 2 : 1)
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(LCLICK | SHOW_POPUP | MOVE | INPUT_MODE_CHANGE);

	jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();
	horizontal = jadeTheme && ENGINE->screenDimensions().y >= 720;
	// 两列时 6 行：最后一格顶在 7 + 50×5，格高 40，下留 7
	pos = horizontal ? Rect(0, 0, 800, 60) : (columns == 2 ? Rect(0, 0, 102, 304) : Rect(0, 0, 52, 600));
	// 主题键 "panelTexture"（底纹）、"panelBorder"（描边色）
	background = std::make_shared<CFilledTexture>(BattleTheme::image("panelTexture", jadeTheme ? "cultivation/ui/jade/texture" : "DIBOXBCK"), pos);
	rect = std::make_shared<TransparentFilledRectangle>(Rect(0, 0, pos.w + 1, pos.h + 1), ColorRGBA(0, 0, 0, 0), BattleTheme::color("panelBorder", jadeTheme ? ColorRGBA(201, 205, 190, 0) : ColorRGBA(241, 216, 120, 255)));

	create();
}

QuickSpellPanel::QuickSpellPanel(BattleInterface & owner, const JsonNode & center, int slots)
	: CIntObject(0)
	, owner(owner)
	, desk(true)
	, deskStyle(center)
	, deskSlots(std::clamp(slots, 0, QUICKSPELL_SLOTS))
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(LCLICK | SHOW_POPUP | MOVE | INPUT_MODE_CHANGE);

	const Rect slot = BattleDeskJson::rect(center["slots"]);
	const int pitch = center["pitch"].Integer();
	pos = Rect(pos.topLeft(), Point(std::max(0, deskSlots * pitch - (pitch - slot.w)), slot.h));

	create();
}

namespace
{
/// 修仙英雄（按修为成长）：快捷栏只列已领悟的主动功法，按功法格排位，不读存档里的快捷设置（P5 第二轮，2026-12-15）
bool techniqueBar(const CGHeroInstance * hero)
{
	return hero && CultivationUI::heroCultivates(hero);
}

/// 功法格右键：功法说明浮窗（修仙英雄不换快捷功法，格子按领悟顺序固定）
void popupTechnique(SpellID id)
{
	if(id.hasValue())
		CRClickPopup::createAndPush(id.toSpell()->getDescriptionTranslated(0), std::make_shared<CComponent>(ComponentType::SPELL, id));
}
}

std::vector<std::tuple<SpellID, bool>> QuickSpellPanel::getSpells() const
{
	if(const auto * hero = owner.getBattle()->battleGetMyHero(); techniqueBar(hero))
	{
		const auto techniques = CultivationUI::techniqueSpells(hero);
		std::vector<std::tuple<SpellID, bool>> ret;
		for(int i = 0; i < QUICKSPELL_SLOTS; i++)
			ret.push_back(std::make_tuple(i < static_cast<int>(techniques.size()) ? techniques[i] : SpellID(SpellID::NONE), false));
		return ret;
	}

	std::vector<SpellID> spellIds;
	std::vector<bool> spellIdsFromSetting;
	for(int i = 0; i < QUICKSPELL_SLOTS; i++)
	{
		std::string spellIdentifier = persistentStorage["quickSpell"][std::to_string(i)].String();
		SpellID id;
		try
		{
			id = SpellID::decode(spellIdentifier);
		}
		catch(const IdentifierResolutionException &)
		{
			id = SpellID::NONE;
		}
		spellIds.push_back(id);
		spellIdsFromSetting.push_back(id != SpellID::NONE);
	}

	// autofill empty slots with spells if possible
	const auto * hero = owner.getBattle()->battleGetMyHero();
	for(int i = 0; i < QUICKSPELL_SLOTS; i++)
	{
		if(spellIds[i] != SpellID::NONE)
			continue;

		for(const auto & availableSpellID : LIBRARY->spellh->getDefaultAllowed())
		{
			const auto * availableSpell = availableSpellID.toSpell();
			if(!availableSpell->isAdventure() && !availableSpell->isCreatureAbility() && hero->canCastThisSpell(availableSpell) && !vstd::contains(spellIds, availableSpell->getId()))
			{
				spellIds[i] = availableSpell->getId();
				break;
			}
		}
	}

	std::vector<std::tuple<SpellID, bool>> ret;
	for(int i = 0; i < QUICKSPELL_SLOTS; i++)
		ret.push_back(std::make_tuple(spellIds[i], spellIdsFromSetting[i]));
	return ret;
}

void QuickSpellPanel::create()
{
	OBJECT_CONSTRUCTION;

	labels.clear();
	badges.clear();
	buttons.clear();
	buttonsDisabled.clear();
	buttonsIsAutoGenerated.clear();

	// 整案模式没有修士、没有功法书也照样摆出功法格（全部盖灰）
	if(desk)
	{
		createDesk();
		return;
	}

	const auto * hero = owner.getBattle()->battleGetMyHero();
	if(!hero)
	{
		redraw();
		return;
	}

	auto spells = getSpells();
	if(horizontal)
	{
		labels.push_back(std::make_shared<CLabel>(48, 25, EFonts::FONT_MEDIUM, ETextAlignment::CENTER, ColorRGBA(243, 240, 231), LIBRARY->generaltexth->translate("cultivation.battle.skills")));
		labels.push_back(std::make_shared<CLabel>(750, 25, EFonts::FONT_TINY, ETextAlignment::CENTER, ColorRGBA(154, 176, 161), LIBRARY->generaltexth->translate("cultivation.battle.skillsHint")));
	}
	for(int i = 0; i < QUICKSPELL_SLOTS; i++)
	{
		SpellID id;
		const Point slot = horizontal ? Point(100 + 50 * i, 2) : Point(2 + 50 * (i % columns), 7 + 50 * (i / columns));
		bool fromSettings;
		std::tie(id, fromSettings) = spells[i];

		std::string hoverText;
		if(id.hasValue())
		{
			MetaString tooltip;
			tooltip.appendTextID("core.genrltxt.26");
			tooltip.replaceName(id);
			hoverText = tooltip.toString(&GAME->translator());
		}
		else
			hoverText = LIBRARY->generaltexth->translate(techniqueBar(hero) ? "vcmi.battleWindow.quickSpell.techniqueEmpty" : "vcmi.battleWindow.quickSpell.emptySlot");

		const auto & callback = [this, id, hero]()
		{
			if(id.hasValue() && id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero))
				owner.castThisSpell(id);
		};

		auto button = std::make_shared<CButton>(slot, BattleTheme::animation("quickSpellButton", jadeTheme ? "cultivation/ui/jade/skill" : "spellint"), CButton::tooltip(hoverText), callback);
		if(!jadeTheme || id != SpellID::NONE)
			button->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("spellint"), id != SpellID::NONE ? id.num + 1 : 0));
		if(techniqueBar(hero))
			button->addPopupCallback([id](){ popupTechnique(id); });
		else
			button->addPopupCallback([this, i, hero](){
				ENGINE->input().hapticFeedback();
				ENGINE->windows().createAndPushWindow<CSpellWindow>(hero, owner.curInt.get(), true, [i](SpellID spell){ changeSelectedSpell(i, spell); });
			});

		if(fromSettings)
			buttonsIsAutoGenerated.push_back(std::make_shared<TransparentFilledRectangle>(Rect(slot.x + 43, slot.y + 30, 4, 4), jadeTheme ? ColorRGBA(154, 176, 161) : Colors::ORANGE));

		if(!id.hasValue() || !id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero))
		{
			buttonsDisabled.push_back(std::make_shared<TransparentFilledRectangle>(Rect(slot.x, slot.y, 48, jadeTheme ? 40 : 36), jadeTheme ? ColorRGBA(16, 22, 22, 145) : ColorRGBA(7, 18, 20, 172)));
		}
		if(ENGINE->input().getCurrentInputMode() == InputMode::KEYBOARD_AND_MOUSE)
			labels.push_back(std::make_shared<CLabel>(slot.x + 5, slot.y + 3, EFonts::FONT_TINY, ETextAlignment::TOPLEFT, jadeTheme ? ColorRGBA(243, 240, 231) : Colors::WHITE, keyBindingsConfig["keyboard"]["battleSpellShortcut" + std::to_string(i)].String()));

		if(horizontal && id.hasValue())
			labels.push_back(std::make_shared<CLabel>(slot.x + 24, slot.y + 49, EFonts::FONT_CALLI, ETextAlignment::CENTER, ColorRGBA(243, 240, 231), id.toSpell()->getNameTranslated(), 48));

		buttons.push_back(button);
	}

	redraw();
}

void QuickSpellPanel::createDesk()
{
	// 书案上的功法格：青瓷格（常态 / 按下 / 禁用 / 悬停四帧），格里功法小图，左上角快捷键、右下角灵力消耗；
	// 施展不了的格子盖一层半透明纸色
	const auto * hero = owner.getBattle()->battleGetMyHero();
	// 没有修士（野怪一方）时格子全空；有修士没功法书时照常读快捷功法，但都施展不了
	const bool canCast = hero != nullptr && hero->canCastSpells();
	const auto spells = hero ? getSpells() : std::vector<std::tuple<SpellID, bool>>(QUICKSPELL_SLOTS, std::make_tuple(SpellID(SpellID::NONE), false));
	const Rect slot = BattleDeskJson::rect(deskStyle["slots"]);
	const int pitch = deskStyle["pitch"].Integer();
	const auto & colors = deskStyle["colors"];
	const auto keyColor = BattleDeskJson::color(colors["key"], ColorRGBA(96, 78, 52));
	const auto costColor = BattleDeskJson::color(colors["cost"], ColorRGBA(30, 96, 92));
	const auto disabledColor = BattleDeskJson::color(colors["disabled"], ColorRGBA(96, 92, 84, 120));
	const auto slotImage = AnimationPath::fromJson(deskStyle["slotImage"]);
	// 功法小图（原版 48×36）缩到格里，上留快捷键、下留消耗
	const Point icon(slot.w - 6, (slot.w - 6) * 3 / 4);

	for(int i = 0; i < deskSlots; i++)
	{
		const Point at(i * pitch, 0);
		SpellID id;
		bool fromSettings;
		std::tie(id, fromSettings) = spells[i];

		std::string hoverText;
		if(id.hasValue())
		{
			MetaString tooltip;
			tooltip.appendTextID("core.genrltxt.26");
			tooltip.replaceName(id);
			hoverText = tooltip.toString(&GAME->translator());
		}
		else
			hoverText = LIBRARY->generaltexth->translate(techniqueBar(hero) ? "vcmi.battleWindow.quickSpell.techniqueEmpty" : "vcmi.battleWindow.quickSpell.emptySlot");

		const bool castable = canCast && id.hasValue() && id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero);
		const auto & callback = [this, id, hero, canCast]()
		{
			if(canCast && id.hasValue() && id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero))
				owner.castThisSpell(id);
		};

		auto button = std::make_shared<CButton>(at, slotImage, CButton::tooltip(hoverText), callback);
		button->setHoverable(true);
		// 水墨书案（iconRect）：功法图按给定框放，不再按原版 4:3 缩。
		// 修仙英雄的功法用玉册里那张方图（法术 iconBook），按 techniqueIconRect 放（没写时在格里居中、四边留 6）
		const auto & iconRect = deskStyle["iconRect"];
		const bool techniques = techniqueBar(hero);
		if(id.hasValue() && techniques)
		{
			const int side = std::min(slot.w, slot.h) - 12;
			const auto & square = deskStyle["techniqueIconRect"];
			const Rect iconArea = square.isVector() ? BattleDeskJson::rect(square) : Rect((slot.w - side) / 2, (slot.h - side) / 2, side, side);
			// 两侧布局（roundIcon，2026-12-21）：功法图裁成圆放进圆格
			if(deskStyle["roundIcon"].Bool())
				button->setOverlay(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("spells"), id.num, 0, EImageBlitMode::COLORKEY), iconArea, true));
			else
				button->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("spells"), id.num, iconArea));
		}
		else if(id.hasValue())
			button->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("spellint"), id.num + 1,
				iconRect.isVector() ? BattleDeskJson::rect(iconRect) : Rect(0, 0, icon.x, icon.y)));
		if(techniques)
			button->addPopupCallback([id](){ popupTechnique(id); });
		else if(canCast)
		{
			button->addPopupCallback([this, i, hero](){
				ENGINE->input().hapticFeedback();
				ENGINE->windows().createAndPushWindow<CSpellWindow>(hero, owner.curInt.get(), true, [i](SpellID spell){ changeSelectedSpell(i, spell); });
			});
		}
		buttons.push_back(button);

		// 施展不了：圆格（disabledImage）压一枚半透明暗圆，方格盖一层纸色
		const auto & disabledImage = deskStyle["disabledImage"];
		if(!castable && disabledImage.isString())
			badges.push_back(std::make_shared<CPicture>(ImagePath::fromJson(disabledImage), at));
		else if(!castable)
			buttonsDisabled.push_back(std::make_shared<TransparentFilledRectangle>(Rect(at.x + 1, at.y + 1, slot.w - 2, slot.h - 2), disabledColor));

		if(ENGINE->input().getCurrentInputMode() == InputMode::KEYBOARD_AND_MOUSE)
		{
			const std::string key = keyBindingsConfig["keyboard"]["battleSpellShortcut" + std::to_string(i)].String();
			const auto & keyBadge = deskStyle["keyBadge"];
			if(keyBadge.isStruct())
			{
				// 两侧布局：快捷键写在左上角一枚小墨圆里
				auto disk = std::make_shared<CPicture>(ImagePath::fromJson(keyBadge["image"]), at + WidgetLayout::point(keyBadge, Point()));
				const Point center = disk->pos.center() - pos.topLeft();
				badges.push_back(disk);
				labels.push_back(std::make_shared<CLabel>(center.x, center.y, WidgetLayout::font(keyBadge["font"], FONT_TINY), ETextAlignment::CENTER, keyColor, key));
			}
			else
				labels.push_back(std::make_shared<CLabel>(at.x + 4, at.y + 1, EFonts::FONT_TINY, ETextAlignment::TOPLEFT, keyColor, key));
		}

		if(id.hasValue() && hero)
		{
			const int cost = owner.getBattle()->battleGetSpellCost(id.toSpell(), hero);
			const auto & badge = deskStyle["costBadge"];
			if(badge.isStruct())
			{
				// 水墨书案：灵力消耗写在格子左下角压出的一枚青色小牌上
				auto plate = std::make_shared<CPicture>(ImagePath::fromJson(badge["image"]), at + WidgetLayout::point(badge, Point()));
				const Point center = plate->pos.center() - pos.topLeft();
				badges.push_back(plate);
				labels.push_back(std::make_shared<CLabel>(center.x, center.y, WidgetLayout::font(badge["font"], FONT_TINY), ETextAlignment::CENTER, costColor, std::to_string(cost)));
			}
			else
				labels.push_back(std::make_shared<CLabel>(at.x + slot.w - 4, at.y + slot.h - 2, EFonts::FONT_TINY, ETextAlignment::BOTTOMRIGHT, costColor, std::to_string(cost)));
		}
	}

	redraw();
}

void QuickSpellPanel::changeSelectedSpell(int i, SpellID spell)
{
	//NOTE: this is static method - since QuickSpellPanel can be re-created while spellbook is open breaking any pointers!
	Settings configID = persistentStorage.write["quickSpell"][std::to_string(i)];
	configID->String() = spell == SpellID::NONE ? "" : spell.toSpell()->identifier;

	for (auto battleWindow : ENGINE->windows().findWindows<BattleWindow>())
		battleWindow->updateQueue(); // also recreates quick spell panel, if exists
}

void QuickSpellPanel::show(Canvas & to)
{
	// 整案模式整窗每帧重画，不用自己补
	if(desk)
	{
		CIntObject::show(to);
		return;
	}

	// the battlefield erases its own area every frame, so only a panel above it must repaint
	if(owner.fieldController && pos.intersectionTest(owner.fieldController->pos))
		showAll(to);
	CIntObject::show(to);
}

void QuickSpellPanel::inputModeChanged(InputMode modi)
{
	create();
	redraw();
}
