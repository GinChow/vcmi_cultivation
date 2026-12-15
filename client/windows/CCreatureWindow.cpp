/*
 * CCreatureWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CCreatureWindow.h"
#include "cultivation/CultivationWindows.h"
#include "wiki/WikiWindow.h"
#include "wiki/CInkWikiWindow.h"
#include "CStackExperienceDetailsWindow.h"

#include <vcmi/spells/Spell.h>
#include <vcmi/spells/Service.h>

#include "../CPlayerInterface.h"
#include "render/Canvas.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/CComponentHolder.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../adventureMap/InkHud.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "InkTownWidgets.h"
#include "../widgets/ObjectLists.h"
#include "../widgets/WidgetLayout.h"
#include "CMessage.h"
#include "GUIClasses.h"
#include "InfoWindows.h"
#include "../gui/WindowHandler.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../battle/BattleInterface.h"

#include "../../lib/CBonusTypeHandler.h"
#include "../../lib/CStack.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/bonuses/Propagators.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/artifact/ArtifactUtils.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/gameState/CGameState.h"
#include "../../lib/gameState/UpgradeInfo.h"
#include "../../lib/networkPacks/ArtifactLocation.h"
#include "../../lib/spells/CSpell.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"
#include "../../lib/texts/Languages.h"
#include "../../lib/json/JsonNode.h"

/// 弟子详情（兵种信息）窗口的模组布局：gameWindows.json 的 "creature" 节，没有时为空节点、一律按原版。
/// "style": 外观 JSON 路径（格式同 config/widgets/infoWindow.json：底纹、八块边框、边距、正文 {} 高亮色），给了就用它画底纹和外框、不画原版金边；
/// "colors": 原版写死字色换色（见 WidgetLayout::remapColor）；"bonusSource": 特性来源字色与框色、"outline": false 不描黑边；
/// "buttons": {"dismiss", "exit", "upgrade"} 换图换位（见 WidgetLayout::applyButton）
static const JsonNode & creatureLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["creature"];
}

/// 布局 "style" 指的外观；没给或文件不存在时 nullptr（原版棕底金边）
static const InfoWindowStyle * creatureStyle()
{
	const JsonNode & style = creatureLayout()["style"];
	if(!style.isString())
		return nullptr;
	const InfoWindowStyle & loaded = CMessage::namedStyle(style.String());
	return loaded.custom ? &loaded : nullptr;
}

/// 自带外观时不画原版金边、不要矩形投影（外框画在窗口外沿）
static int creatureWindowOptions(int options)
{
	if(creatureStyle())
		return (options & ~CWindowObject::BORDERED) | CWindowObject::SHADOW_DISABLED;
	return options;
}

static ColorRGBA creatureColor(const ColorRGBA & original)
{
	return WidgetLayout::remapColor(creatureLayout()["colors"], original);
}


class UnitView
{
public:
	// helper structs
	struct CommanderLevelInfo
	{
		std::vector<ui32> skills;
	};
	struct StackDismissInfo
	{
		std::function<void()> callback;
	};
	struct StackUpgradeInfo
	{
		StackUpgradeInfo() = delete;
		StackUpgradeInfo(const UpgradeInfo & upgradeInfo)
			: info(upgradeInfo)
		{ }
		UpgradeInfo info;
		std::function<void(CreatureID)> callback;
	};

	// pointers to permanent objects in game state
	const CCreature * creature;
	const CCommanderInstance * commander;
	const CStackInstance * stackNode;
	const CStack * stack;
	const CGHeroInstance * owner;

	// temporary objects which should be kept as copy if needed
	std::optional<CommanderLevelInfo> levelupInfo;
	std::optional<StackDismissInfo> dismissInfo;
	std::optional<StackUpgradeInfo> upgradeInfo;

	// misc fields
	unsigned int creatureCount;
	bool popupWindow;

	UnitView()
		: creature(nullptr),
		commander(nullptr),
		stackNode(nullptr),
		stack(nullptr),
		owner(nullptr),
		creatureCount(0),
		popupWindow(false)
	{
	}

	std::string getName() const
	{
		if(commander)
			return commander->getType()->getNameSingularTranslated();
		else
			return creature->getNamePluralTranslated();
	}
private:

};

CCommanderSkillIcon::CCommanderSkillIcon(std::shared_ptr<CIntObject> object_, bool isMasterAbility_, std::function<void()> callback)
	: object(),
	  isMasterAbility(isMasterAbility_),
	  isSelected(false),
	  callback(callback)
{
	pos = object_->pos;
	this->isMasterAbility = isMasterAbility_;
	setObject(object_);
}

void CCommanderSkillIcon::setObject(std::shared_ptr<CIntObject> newObject)
{
	if(object)
		removeChild(object.get());
	object = newObject;
	addChild(object.get());
	object->moveTo(pos.topLeft());
	redraw();
}

void CCommanderSkillIcon::clickPressed(const Point & cursorPosition)
{
	callback();
	select();
}

void CCommanderSkillIcon::select()
{
	isSelected = true;
	redraw();
}

void CCommanderSkillIcon::deselect()
{
	isSelected = false;
	redraw();
}

bool CCommanderSkillIcon::getIsMasterAbility()
{
	return isMasterAbility;
}

void CCommanderSkillIcon::show(Canvas &to)
{
	CIntObject::show(to);

	if(isMasterAbility && isSelected)
		to.drawBorder(pos, Colors::YELLOW, 2);
}

static ImagePath skillToFile(int skill, int level, bool selected)
{
	// FIXME: is this a correct handling?
	// level 0 = skill not present, use image with "no" suffix
	// level 1-5 = skill available, mapped to images indexed as 0-4
	// selecting skill means that it will appear one level higher (as if already upgraded)
	std::string file = "zvs/Lib1.res/_";
	switch (skill)
	{
		case ECommander::ATTACK:
			file += "AT";
			break;
		case ECommander::DEFENSE:
			file += "DF";
			break;
		case ECommander::HEALTH:
			file += "HP";
			break;
		case ECommander::DAMAGE:
			file += "DM";
			break;
		case ECommander::SPEED:
			file += "SP";
			break;
		case ECommander::SPELL_POWER:
			file += "MP";
			break;
	}
	std::string suffix;
	if (selected)
		level++; // UI will display resulting level
	if (level == 0)
		suffix = "no"; //not available - no number
	else
		suffix = std::to_string(level-1);
	if (selected)
		suffix += "="; //level-up highlight

	return ImagePath::builtin(file + suffix + ".bmp");
}

CStackWindow::CWindowSection::CWindowSection(CStackWindow * stackWindow, const ImagePath & backgroundPath, int yOffset)
	: stackWindow(stackWindow)
{
	pos.y += yOffset;
	OBJECT_CONSTRUCTION;
	if(!backgroundPath.empty())
	{
		background = std::make_shared<CPicture>(backgroundPath);
		pos.w = background->pos.w;
		pos.h = background->pos.h;
	}
}

CStackWindow::ActiveSpellsSection::ActiveSpellsSection(CStackWindow * owner, int yOffset)
	: CWindowSection(owner, ImagePath::builtin("stackWindow/spell-effects"), yOffset)
{
	static const Point firstPos(6, 2); // position of 1st spell box
	static const Point offset(54, 0);  // offset of each spell box from previous

	OBJECT_CONSTRUCTION;

	const CStack * battleStack = stackWindow->info->stack;

	assert(battleStack); // Section should be created only for battles

	//spell effects
	int printed=0; //how many effect pics have been printed
	std::vector<SpellID> spells = battleStack->activeSpells();
	for(SpellID effect : spells)
	{
		const spells::Spell * spell = LIBRARY->spells()->getById(effect);

		//not all effects have graphics (for eg. Acid Breath)
		//for modded spells iconEffect is added to SpellInt.def
		const bool hasGraphics = (effect < SpellID::THUNDERBOLT) || (effect >= SpellID::AFTER_LAST);

		if (hasGraphics)
		{
			auto spellBonuses = battleStack->getBonuses(Selector::source(BonusSource::SPELL_EFFECT, BonusSourceID(effect)));
			if (spellBonuses->empty())
				throw std::runtime_error("Failed to find effects for spell " + effect.toSpell()->getJsonKey());

			int duration = spellBonuses->front()->turnsRemain;
			std::string preferredLanguage = LIBRARY->generaltexth->getPreferredLanguage();

			MetaString spellText;
			spellText.appendTextID(spell->getDescriptionTextID(0)); // TODO: select correct mastery level?
			spellText.appendRawString("\n");
			spellText.appendTextID(Languages::getPluralFormTextID( preferredLanguage, duration, "vcmi.battleResultsWindow.spellDurationRemaining"));
			spellText.replaceNumber(duration);
			std::string spellDescription = spellText.toString(&GAME->translator());

			spellIcons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("SpellInt"), effect + 1, 0, firstPos.x + offset.x * printed, firstPos.y + offset.y * printed));
			labels.push_back(std::make_shared<CLabel>(firstPos.x + offset.x * printed + 46, firstPos.y + offset.y * printed + 36, EFonts::FONT_TINY, ETextAlignment::BOTTOMRIGHT, Colors::WHITE, std::to_string(duration)));
			clickableAreas.push_back(std::make_shared<LRClickableAreaWText>(Rect(firstPos + offset * printed, Point(50, 38)), spellDescription, spellDescription));
			if(++printed >= 8) // interface limit reached
				break;
		}
	}
}

CStackWindow::BonusLineSection::BonusLineSection(CStackWindow * owner, size_t lineIndex)
	: CWindowSection(owner, ImagePath::builtin("stackWindow/bonus-effects"), 0)
{
	OBJECT_CONSTRUCTION;

	static const std::array<Point, 2> offset =
	{
		Point(6, 2),
		Point(214, 2)
	};

	auto drawBonusSource = [this](int leftRight, Point p, BonusInfo & bi)
	{
		std::map<BonusSource, ColorRGBA> bonusColors = {
			{BonusSource::ARTIFACT,          Colors::GREEN},
			{BonusSource::ARTIFACT_INSTANCE, Colors::GREEN},
			{BonusSource::CREATURE_ABILITY,  Colors::YELLOW},
			{BonusSource::SPELL_EFFECT,      Colors::ORANGE},
			{BonusSource::SECONDARY_SKILL,   Colors::PURPLE},
			{BonusSource::HERO_SPECIAL,      Colors::PURPLE},
			{BonusSource::STACK_EXPERIENCE,  Colors::CYAN},
			{BonusSource::COMMANDER,         Colors::CYAN},
		};

		std::map<BonusSource, std::string> bonusNames = {
			{BonusSource::ARTIFACT,          LIBRARY->generaltexth->translate("vcmi.bonusSource.artifact")},
			{BonusSource::ARTIFACT_INSTANCE, LIBRARY->generaltexth->translate("vcmi.bonusSource.artifact")},
			{BonusSource::CREATURE_ABILITY,  LIBRARY->generaltexth->translate("vcmi.bonusSource.creature")},
			{BonusSource::SPELL_EFFECT,      LIBRARY->generaltexth->translate("vcmi.bonusSource.spell")},
			{BonusSource::SECONDARY_SKILL,   LIBRARY->generaltexth->translate("vcmi.bonusSource.hero")},
			{BonusSource::HERO_SPECIAL,      LIBRARY->generaltexth->translate("vcmi.bonusSource.hero")},
			{BonusSource::STACK_EXPERIENCE,  LIBRARY->generaltexth->translate("vcmi.bonusSource.experience")},
			{BonusSource::COMMANDER,         LIBRARY->generaltexth->translate("vcmi.bonusSource.commander")},
		};

		auto c = bonusColors.count(bi.bonusSource) ? bonusColors[bi.bonusSource] : ColorRGBA(192, 192, 192);
		std::string t = bonusNames.count(bi.bonusSource) ? bonusNames[bi.bonusSource] : LIBRARY->generaltexth->translate("vcmi.bonusSource.other");
		int maxLen = 50;
		EFonts f = FONT_TINY;
		Point pText = p + Point(4, 38);

		// 布局 "bonusSource": {"colors": {"artifact"/"creature"/"spell"/"hero"/"experience"/"commander"/"other": [r,g,b]}, "outline": false}
		const JsonNode & sourceLayout = creatureLayout()["bonusSource"];
		static const std::map<BonusSource, std::string> sourceKeys = {
			{BonusSource::ARTIFACT, "artifact"}, {BonusSource::ARTIFACT_INSTANCE, "artifact"}, {BonusSource::CREATURE_ABILITY, "creature"},
			{BonusSource::SPELL_EFFECT, "spell"}, {BonusSource::SECONDARY_SKILL, "hero"}, {BonusSource::HERO_SPECIAL, "hero"},
			{BonusSource::STACK_EXPERIENCE, "experience"}, {BonusSource::COMMANDER, "commander"}};
		const std::string sourceKey = sourceKeys.count(bi.bonusSource) ? sourceKeys.at(bi.bonusSource) : "other";
		c = WidgetLayout::color(sourceLayout["colors"][sourceKey], c);

		// 1px Black border
		if(sourceLayout["outline"].isNull() || sourceLayout["outline"].Bool())
		{
			bonusSource[leftRight].push_back(std::make_shared<CLabel>(pText.x - 1, pText.y, f, ETextAlignment::TOPLEFT, Colors::BLACK, t, maxLen));
			bonusSource[leftRight].push_back(std::make_shared<CLabel>(pText.x + 1, pText.y, f, ETextAlignment::TOPLEFT, Colors::BLACK, t, maxLen));
			bonusSource[leftRight].push_back(std::make_shared<CLabel>(pText.x, pText.y - 1, f, ETextAlignment::TOPLEFT, Colors::BLACK, t, maxLen));
			bonusSource[leftRight].push_back(std::make_shared<CLabel>(pText.x, pText.y + 1, f, ETextAlignment::TOPLEFT, Colors::BLACK, t, maxLen));
		}
		bonusSource[leftRight].push_back(std::make_shared<CLabel>(pText.x, pText.y, f, ETextAlignment::TOPLEFT, c, t, maxLen));

		frame[leftRight] = std::make_shared<GraphicalPrimitiveCanvas>(Rect(p.x, p.y, 52, 52));
		frame[leftRight]->addRectangle(Point(0, 0), Point(52, 52), c);
	};

	for(size_t leftRight : {0, 1})
	{
		auto position = offset[leftRight];
		size_t bonusIndex = lineIndex * 2 + leftRight;

		if(stackWindow->activeBonuses.size() > bonusIndex)
		{
			BonusInfo & bi = stackWindow->activeBonuses[bonusIndex];
			if (!bi.imagePath.empty())
				icon[leftRight] = std::make_shared<CPicture>(bi.imagePath, position.x, position.y);

			description[leftRight] = std::make_shared<CMultiLineLabel>(Rect(position.x + 60, position.y, 137, 50), FONT_TINY, ETextAlignment::TOPLEFT, creatureColor(Colors::WHITE), bi.description);
			// 特性名写在 {} 里：原版黄字，换成外观的高亮色（纸底上黄字看不清）
			if(const auto * style = creatureStyle())
				description[leftRight]->highlightColor = style->highlightColor;
			drawBonusSource(leftRight, Point(position.x - 1, position.y - 1), bi);
		}
	}
}

CStackWindow::BonusesSection::BonusesSection(CStackWindow * owner, int yOffset, std::optional<size_t> preferredSize):
	CWindowSection(owner, {}, yOffset)
{
	OBJECT_CONSTRUCTION;

	// size of single image for an item
	static const int itemHeight = 59;

	size_t totalSize = (owner->activeBonuses.size() + 1) / 2;
	size_t visibleSize = preferredSize.value_or(std::min<size_t>(3, totalSize));

	pos.w = owner->pos.w;
	pos.h = itemHeight * (int)visibleSize;

	auto onCreate = [=](size_t index) -> std::shared_ptr<CIntObject>
	{
		return std::make_shared<BonusLineSection>(owner, index);
	};

	lines = std::make_shared<CListBox>(onCreate, Point(0, 0), Point(0, itemHeight), visibleSize, totalSize, 0, totalSize > 3 ? 1 : 0, Rect(pos.w - 15, 0, pos.h, pos.h));
	lines->onScroll = [owner](){ owner->redraw(); };
}

CStackWindow::ButtonsSection::ButtonsSection(CStackWindow * owner, int yOffset)
	: CWindowSection(owner, ImagePath::builtin("stackWindow/button-panel"), yOffset)
{
	OBJECT_CONSTRUCTION;

	if(stackWindow->info->dismissInfo && stackWindow->info->dismissInfo->callback)
	{
		auto onDismiss = [this]()
		{
			stackWindow->info->dismissInfo->callback();
			stackWindow->close();
		};
		auto onClick = [=] ()
		{
			GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->allTexts[12], onDismiss, nullptr);
		};
		dismiss = std::make_shared<CButton>(Point(5, 5),AnimationPath::builtin("IVIEWCR2.DEF"), LIBRARY->generaltexth->zelp[445], onClick, EShortcut::HERO_DISMISS);
		WidgetLayout::applyButton(dismiss, creatureLayout()["buttons"]["dismiss"]);
	}

	if(stackWindow->info->upgradeInfo && !stackWindow->info->commander)
	{
		// used space overlaps with commander switch button
		// besides - should commander really be upgradeable?

		auto & upgradeInfo = stackWindow->info->upgradeInfo.value();
		const size_t buttonsToCreate = std::min<size_t>(upgradeInfo.info.size(), upgrade.size());

		for(size_t buttonIndex = 0; buttonIndex < buttonsToCreate; buttonIndex++)
		{
			TResources totalCost = upgradeInfo.info.getAvailableUpgradeCosts().at(buttonIndex) * stackWindow->info->creatureCount;

			auto onUpgrade = [this, upgradeInfo, buttonIndex]()
			{
				upgradeInfo.callback(upgradeInfo.info.getAvailableUpgrades().at(buttonIndex));
				stackWindow->close();
			};
			auto onClick = [totalCost, onUpgrade]()
			{
				std::vector<std::shared_ptr<CComponent>> resComps;
				for(TResources::nziterator i(totalCost); i.valid(); i++)
				{
					resComps.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE, i->resType, i->resVal));
				}

				if(GAME->interface()->cb->getResourceAmount().canAfford(totalCost))
				{
					const std::string textID = totalCost.empty()
						? "vcmi.upgrade.freeConfirm"
						: "core.genrltxt.207";
					GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->translate(textID), onUpgrade, nullptr, resComps);
				}
				else
				{
					GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[314], resComps);
				}
			};
			// Center upgrade buttons between Dismiss and Exit, leaving unused space for touch snapping.
			const int upgradeButtonX = 202 - (static_cast<int>(buttonsToCreate) - 1) * 28 + static_cast<int>(buttonIndex) * 56;

			auto upgradeBtn = std::make_shared<CButton>(Point(upgradeButtonX, 5), WidgetLayout::animation(creatureLayout()["buttons"]["upgrade"]["image"], AnimationPath::builtin("stackWindow/upgradeButton")), LIBRARY->generaltexth->zelp[446], onClick);

			upgradeBtn->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), LIBRARY->creh->objects[upgradeInfo.info.getAvailableUpgrades()[buttonIndex]]->getIconIndex()));

			if(buttonsToCreate == 1) // single upgrade available
				upgradeBtn->assignedKey = EShortcut::RECRUITMENT_UPGRADE;

			upgrade[buttonIndex] = upgradeBtn;
		}
	}

	if(stackWindow->info->commander)
	{
		for(size_t buttonIndex = 0; buttonIndex < 2; buttonIndex++)
		{
			std::string btnIDs[2] = { "showSkills", "showBonuses" };
			auto onSwitch = [buttonIndex, this]()
			{
				logAnim->debug("Switch %d->%d", stackWindow->activeTab, buttonIndex);

				stackWindow->switchButtons[stackWindow->activeTab]->enable();
				stackWindow->commanderTab->setActive(buttonIndex);
				stackWindow->switchButtons[buttonIndex]->disable();
				stackWindow->redraw(); // FIXME: enable/disable don't redraw screen themselves
			};

			std::string tooltipText = "vcmi.creatureWindow." + btnIDs[buttonIndex];
			stackWindow->switchButtons[buttonIndex] = std::make_shared<CButton>(Point(342, 5), AnimationPath::builtin("stackWindow/upgradeButton"), CButton::tooltipLocalized(tooltipText), onSwitch);
			stackWindow->switchButtons[buttonIndex]->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("stackWindow/switchModeIcons"), buttonIndex));
		}
		stackWindow->switchButtons[stackWindow->activeTab]->disable();
	}

	exit = std::make_shared<CButton>(Point(382, 5), AnimationPath::builtin("hsbtns.def"), LIBRARY->generaltexth->zelp[447], [this](){ stackWindow->submitSelection(); }, EShortcut::GLOBAL_RETURN);
	WidgetLayout::applyButton(exit, creatureLayout()["buttons"]["exit"]);
}

CStackWindow::CommanderMainSection::CommanderMainSection(CStackWindow * owner, int yOffset)
	: CWindowSection(owner, ImagePath::builtin("stackWindow/commander-bg"), yOffset)
{
	OBJECT_CONSTRUCTION;

	auto getSkillPos = [](int index)
	{
		return Point(10 + 80 * (index%3), 20 + 80 * (index/3));
	};

	auto getSkillImage = [this](int skillIndex)
	{
		bool selected = ((stackWindow->selectedSkill == skillIndex) && stackWindow->info->levelupInfo );
		return skillToFile(skillIndex, stackWindow->info->commander->secondarySkills[skillIndex], selected);
	};

	auto getSkillDescription = [this](int skillIndex) -> std::string
	{
		return stackWindow->getCommanderSkillDescription(skillIndex, stackWindow->info->commander->secondarySkills[skillIndex]);
	};

	for(int index = ECommander::ATTACK; index <= ECommander::SPELL_POWER; ++index)
	{
		Point skillPos = getSkillPos(index);

		auto icon = std::make_shared<CCommanderSkillIcon>(std::make_shared<CPicture>(getSkillImage(index), skillPos.x, skillPos.y), false, [=]()
		{
			GAME->interface()->showInfoDialog(getSkillDescription(index));
		});

		icon->text = getSkillDescription(index); //used to handle right click description via LRClickableAreaWText::ClickRight()

		if(stackWindow->selectedSkill == index)
			stackWindow->selectedIcon = icon;

		if(stackWindow->info->levelupInfo && vstd::contains(stackWindow->info->levelupInfo->skills, index)) // can be upgraded - enable selection switch
		{
			if(stackWindow->selectedSkill == index)
				stackWindow->setSelection(index, icon);

			icon->callback = [this, index, icon]()
			{
				stackWindow->setSelection(index, icon);
			};
		}

		skillIcons.push_back(icon);
	}

	auto getArtifactPos = [](int index)
	{
		return Point(269 + 52 * (index % 3), 22 + 52 * (index / 3));
	};

	for(auto equippedArtifact : stackWindow->info->commander->artifactsWorn)
	{
		Point artPos = getArtifactPos(equippedArtifact.first);
		const auto commanderArt = equippedArtifact.second.getArt();
		assert(commanderArt);
		auto artPlace = std::make_shared<CCommanderArtPlace>(artPos, stackWindow->info->owner, equippedArtifact.first, commanderArt->getTypeId());
		artifacts.push_back(artPlace);
	}

	if(stackWindow->info->levelupInfo)
	{
		static constexpr ui32 commanderAbilitySkillOffset = 100;

		abilitiesBackground = std::make_shared<CPicture>(ImagePath::builtin("stackWindow/commander-abilities.png"));
		abilitiesBackground->moveBy(Point(0, pos.h));

		std::vector<ui32> abilitySkills;
		abilitySkills.reserve(stackWindow->info->levelupInfo->skills.size());
		for(ui32 skillID : stackWindow->info->levelupInfo->skills)
		{
			if(skillID >= commanderAbilitySkillOffset)
				abilitySkills.push_back(skillID);
		}
		size_t abilitiesCount = abilitySkills.size();

		auto onCreate = [this, abilitySkills](size_t index)->std::shared_ptr<CIntObject>
		{
			if(index >= abilitySkills.size())
				return nullptr;

			const ui32 skillID = abilitySkills[index];
			const auto bonuses = LIBRARY->creh->skillRequirements[skillID - commanderAbilitySkillOffset].first;
			const CStackInstance * stack = stackWindow->info->commander;
			auto icon = std::make_shared<CCommanderSkillIcon>(std::make_shared<CPicture>(stack->bonusToGraphics(bonuses[0])), true, [](){});
			icon->callback = [this, skillID, icon]()
			{
				stackWindow->setSelection(skillID, icon);
			};
			std::string abilityDescription;
			for(size_t i = 0; i < bonuses.size(); i++)
			{
				if(!abilityDescription.empty())
					abilityDescription += "\n";

				abilityDescription += LIBRARY->bth->bonusToString(bonuses[i]);
			}

			icon->hoverText = abilityDescription;
			icon->text = abilityDescription;

			if(stackWindow->selectedSkill == static_cast<si32>(skillID))
				stackWindow->setSelection(skillID, icon);

			return icon;
		};

		abilities = std::make_shared<CListBox>(onCreate, Point(38, 3+pos.h), Point(63, 0), 6, abilitiesCount);
		abilities->onScroll = [owner](){ owner->redraw(); };

		leftBtn = std::make_shared<CButton>(Point(10,  pos.h + 6), AnimationPath::builtin("hsbtns3.def"), CButton::tooltip(), [this](){ abilities->moveToPrev(); }, EShortcut::MOVE_LEFT);
		rightBtn = std::make_shared<CButton>(Point(411, pos.h + 6), AnimationPath::builtin("hsbtns5.def"), CButton::tooltip(), [this](){ abilities->moveToNext(); }, EShortcut::MOVE_RIGHT);

		if(abilitiesCount <= 6)
		{
			leftBtn->block(true);
			rightBtn->block(true);
		}

		pos.h += abilitiesBackground->pos.h;
	}
}

CStackWindow::MainSection::MainSection(CStackWindow * owner, int yOffset, bool showExp, bool showArt)
	: CWindowSection(owner, getBackgroundName(showExp, showArt), yOffset)
{
	OBJECT_CONSTRUCTION;

	statNames =
	{
		LIBRARY->generaltexth->translate("core.priskill.0"), //ATTACK
		LIBRARY->generaltexth->translate("core.priskill.1"),//DEFENCE
		LIBRARY->generaltexth->allTexts[198],//SHOTS
		LIBRARY->generaltexth->allTexts[199],//DAMAGE

		LIBRARY->generaltexth->allTexts[388],//HEALTH
		LIBRARY->generaltexth->allTexts[200],//HEALTH_LEFT
		LIBRARY->generaltexth->zelp[441].first,//SPEED
		LIBRARY->generaltexth->allTexts[399]//MANA
	};

	statFormats =
	{
		"%d (%d)",
		"%d (%d)",
		"%d (%d)",
		"%d - %d",

		"%d (%d)",
		"%d (%d)",
		"%d (%d)",
		"%d (%d)"
	};

	animation = std::make_shared<CCreaturePic>(5, 41, stackWindow->info->creature);
	if(stackWindow->info->commander && !stackWindow->info->commander->alive)
	{
		deadCommanderOverlay = std::make_shared<CPicture>(ImagePath::builtin("stackWindow/dead-commander-overlay.png"));
		deadCommanderOverlay->needRefresh = true;
		deadCommanderOverlay->moveTo(Point(animation->pos.x + (animation->pos.w - deadCommanderOverlay->pos.w) / 2, animation->pos.y + (animation->pos.h - deadCommanderOverlay->pos.h) / 2));
	}
	{
		const CCreature * cre = stackWindow->info->creature;
		animationArea = std::make_shared<LRClickableArea>(Rect(5, 41, 100, 130), [cre]()
		{
			if(cre && !CInkWikiWindow::open(WikiEntryKey{WikiCategory::CREATURE, cre->getJsonKey()}))
				ENGINE->windows().createAndPushWindow<WikiWindow>(
					WikiWindow::Style::BROWN,
					WikiEntryKey{WikiCategory::CREATURE, cre->getJsonKey()});
		}, [&]{
			if(!stackWindow->info->creature->getDescriptionTranslated().empty())
				CRClickPopup::createAndPush(stackWindow->info->creature->getDescriptionTranslated());
		});
	}


	if(stackWindow->info->stackNode != nullptr && stackWindow->info->commander == nullptr)
	{
		//normal stack, not a commander and not non-existing stack (e.g. recruitment dialog)
		animation->setAmount(stackWindow->info->creatureCount);
	}

	name = std::make_shared<CLabel>(215, 13, FONT_SMALL, ETextAlignment::CENTER, creatureColor(Colors::YELLOW),
		stackWindow->info->getName() + (stackWindow->info->commander && !stackWindow->info->commander->alive ? (" {red|(" + LIBRARY->generaltexth->translate("vcmi.battleWindow.killed") + ")}") : "")
	);

	const CStack* battleStack = stackWindow->info->stack;

	static const std::array<std::string, 8> iconNames = {
		"stackWindow/iconAttack", "stackWindow/iconDefense", "stackWindow/iconShots", "stackWindow/iconDamage",
		"stackWindow/iconHealth", "stackWindow/iconHealthLeft", "stackWindow/iconSpeed", "stackWindow/iconMana"
	};
	static const std::array<int, 8> iconY = {
		31, 49, 69, 88, 107, 126, 144, 164
	};
	for(int i = 0; i < 8; i++)
		statIcons[i] = std::make_shared<CPicture>(ImagePath::builtin(iconNames[i]), 117, iconY[i]);

	morale = std::make_shared<MoraleLuckBox>(true, Rect(Point(321, 32), Point(42, 42) ));
	luck = std::make_shared<MoraleLuckBox>(false,  Rect(Point(375, 32), Point(42, 42) ));

	if(battleStack != nullptr) // in battle
	{
		addStatLabel(EStat::ATTACK, stackWindow->info->creature->getAttack(battleStack->isShooter()), battleStack->getAttack(battleStack->isShooter()));
		addStatLabel(EStat::DEFENCE, stackWindow->info->creature->getDefense(battleStack->isShooter()), battleStack->getDefense(battleStack->isShooter()));
		addStatLabel(EStat::DAMAGE, battleStack->getMinDamage(battleStack->isShooter()), battleStack->getMaxDamage(battleStack->isShooter()));
		addStatLabel(EStat::HEALTH, stackWindow->info->creature->getMaxHealth(), battleStack->getMaxHealth());
		addStatLabel(EStat::SPEED, stackWindow->info->creature->getMovementRange(), battleStack->getMovementRange());

		if(battleStack->isShooter())
			addStatLabel(EStat::SHOTS, battleStack->shots.total(), battleStack->shots.available());
		if(battleStack->isCaster())
			addStatLabel(EStat::MANA, battleStack->casts.total(), battleStack->casts.available());
		addStatLabel(EStat::HEALTH_LEFT, battleStack->getFirstHPleft());

		morale->set(battleStack);
		luck->set(battleStack);
	}
	else
	{
		const bool shooter = stackWindow->info->stackNode->hasBonusOfType(BonusType::SHOOTER) && stackWindow->info->stackNode->valOfBonuses(BonusType::SHOTS);
		const bool caster = stackWindow->info->stackNode->valOfBonuses(BonusType::CASTS);

		addStatLabel(EStat::ATTACK, stackWindow->info->creature->getAttack(shooter), stackWindow->info->stackNode->getAttack(shooter));
		addStatLabel(EStat::DEFENCE, stackWindow->info->creature->getDefense(shooter), stackWindow->info->stackNode->getDefense(shooter));
		addStatLabel(EStat::DAMAGE, stackWindow->info->stackNode->getMinDamage(shooter), stackWindow->info->stackNode->getMaxDamage(shooter));
		addStatLabel(EStat::HEALTH, stackWindow->info->creature->getMaxHealth(), stackWindow->info->stackNode->getMaxHealth());
		addStatLabel(EStat::SPEED, stackWindow->info->creature->getMovementRange(), stackWindow->info->stackNode->getMovementRange());

		if(shooter)
			addStatLabel(EStat::SHOTS, stackWindow->info->stackNode->valOfBonuses(BonusType::SHOTS));
		if(caster)
			addStatLabel(EStat::MANA, stackWindow->info->stackNode->valOfBonuses(BonusType::CASTS));

		morale->set(stackWindow->info->stackNode);
		luck->set(stackWindow->info->stackNode);
	}

	if(showExp)
	{
		const CStackInstance * stack = stackWindow->info->stackNode;
		Point pos = showArt ? Point(321, 111) : Point(349, 111);
		if(stackWindow->info->commander)
		{
			const CCommanderInstance * commander = stackWindow->info->commander;
			expRankIcon = std::make_shared<CAnimImage>(AnimationPath::builtin("PSKIL42"), 4, 0, pos.x, pos.y);

			auto area = std::make_shared<LRClickableAreaWTextComp>(Rect(pos.x, pos.y, 44, 44), ComponentType::EXPERIENCE);
			expArea = area;
			MetaString expText;
			if(commander->level >= commander->cb->getHeroLevelLimit())
			{
				expText.appendTextID("core.genrltxt.1"); //can gain no more XP
				expText.replaceRawString(commander->name);
			}
			else
			{
				expText.appendTextID("core.genrltxt.2");
				expText.replaceNumber(commander->level);
				expText.replaceNumber(LIBRARY->heroh->reqExp(commander->level + 1));
				expText.replaceNumber(commander->getAverageExperience());
			}

			area->text = expText.toString(&GAME->translator());
			area->component.value = commander->getExpRank();
		}
		else
		{
			expRankIcon = std::make_shared<CAnimImage>(AnimationPath::builtin("stackWindow/levels"), stack->getExpRank(), 0, pos.x - 1, pos.y - 2);
			expArea = std::make_shared<LRClickableArea>(Rect(pos.x - 1, pos.y, 44, 44),
				[this]()
				{
					stackWindow->showStackExperienceDetailsWindow();
				},
				[this]()
				{
					stackWindow->showStackExperienceDetailsWindow();
				});
		}
		expLabel = std::make_shared<CLabel>(
				pos.x + 20, pos.y + 55, FONT_SMALL, ETextAlignment::CENTER, creatureColor(Colors::WHITE),
				TextOperations::formatMetric(stack->getAverageExperience(), 6));
	}

	if(showArt)
	{
		Point pos = showExp ? Point(373, 109) : Point(347, 109);
		// ALARMA: do not refactor this into a separate function
		// otherwise, artifact icon is drawn near the hero's portrait
		// this is really strange
		auto art = stackWindow->info->stackNode->getArt(ArtifactPosition::CREATURE_SLOT);
		if(art)
		{
			stackWindow->stackArtifact = std::make_shared<CArtPlace>(pos, art->getTypeId());
			stackWindow->stackArtifact->setShowPopupCallback([](CComponentHolder & artPlace, const Point & cursorPosition)
				{
					artPlace.LRClickableAreaWTextComp::showPopupWindow(cursorPosition);
				});
			if(stackWindow->info->owner)
			{
				stackWindow->stackArtifactButton = std::make_shared<CButton>(
						Point(pos.x , pos.y + 47), AnimationPath::builtin("stackWindow/cancelButton"),
						CButton::tooltipLocalized("vcmi.creatureWindow.returnArtifact"),	[this]()
				{
					stackWindow->removeStackArtifact(ArtifactPosition::CREATURE_SLOT);
				});
			}
		}
	}
}


ImagePath CStackWindow::MainSection::getBackgroundName(bool showExp, bool showArt)
{
	if(showExp && showArt)
		return ImagePath::builtin("stackWindow/info-panel-2");
	else if(showExp || showArt)
		return ImagePath::builtin("stackWindow/info-panel-1");
	else
		return ImagePath::builtin("stackWindow/info-panel-0");
}

void CStackWindow::MainSection::addStatLabel(EStat index, int64_t value1, int64_t value2)
{
	const auto title = statNames.at(static_cast<size_t>(index));
	stats.push_back(std::make_shared<CLabel>(145, 32 + (int)index*19, FONT_SMALL, ETextAlignment::TOPLEFT, creatureColor(Colors::WHITE), title));

	const bool useRange = value1 != value2;

	MetaString value = MetaString::createFromRawString(useRange ? statFormats.at(static_cast<size_t>(index)) : "%d");
	value.replaceNumber(value1);
	if(useRange)
		value.replaceNumber(value2);

	stats.push_back(std::make_shared<CLabel>(307, 48 + static_cast<int>(index) * 19, FONT_SMALL, ETextAlignment::BOTTOMRIGHT, creatureColor(Colors::WHITE), value.toString(&GAME->translator())));
}

void CStackWindow::MainSection::addStatLabel(EStat index, int64_t value)
{
	addStatLabel(index, value, value);
}

CStackWindow::CStackWindow(const CStack * stack, bool popup)
	: CWindowObject(creatureWindowOptions(BORDERED | (popup ? RCLICK_POPUP : 0))),
	info(std::make_unique<UnitView>())
{
	info->stack = stack;
	info->stackNode = stack->base;
	info->commander = dynamic_cast<const CCommanderInstance*>(stack->base);
	info->creature = stack->unitType();
	info->creatureCount = stack->getCount();
	info->popupWindow = popup;
	init();
}

CStackWindow::CStackWindow(const CCreature * creature, bool popup)
	: CWindowObject(creatureWindowOptions(BORDERED | (popup ? RCLICK_POPUP : 0))),
	info(std::make_unique<UnitView>())
{
	info->creature = creature;
	info->popupWindow = popup;
	init();
}

CStackWindow::CStackWindow(const CStackInstance * stack, bool popup)
	: CWindowObject(creatureWindowOptions(BORDERED | (popup ? RCLICK_POPUP : 0))),
	info(std::make_unique<UnitView>())
{
	info->stackNode = stack;
	info->creature = stack->getCreature();
	info->creatureCount = stack->getCount();
	info->popupWindow = popup;
	info->owner = dynamic_cast<const CGHeroInstance *> (stack->getArmy());
	init();
}

CStackWindow::CStackWindow(const CStackInstance * stack, std::function<void()> dismiss, const UpgradeInfo & upgradeInfo, std::function<void(CreatureID)> callback)
	: CWindowObject(creatureWindowOptions(BORDERED)),
	info(std::make_unique<UnitView>())
{
	info->stackNode = stack;
	info->creature = stack->getCreature();
	info->creatureCount = stack->getCount();

	if(upgradeInfo.canUpgrade())
	{
		info->upgradeInfo = std::make_optional(UnitView::StackUpgradeInfo(upgradeInfo));
		info->upgradeInfo->callback = callback;
	}

	info->dismissInfo = std::make_optional(UnitView::StackDismissInfo());
	info->dismissInfo->callback = dismiss;
	info->owner = dynamic_cast<const CGHeroInstance *> (stack->getArmy());
	init();
}

CStackWindow::CStackWindow(const CCommanderInstance * commander, bool popup)
	: CWindowObject(creatureWindowOptions(BORDERED | (popup ? RCLICK_POPUP : 0))),
	info(std::make_unique<UnitView>())
{
	info->stackNode = commander;
	info->creature = commander->getCreature();
	info->commander = commander;
	info->creatureCount = 1;
	info->popupWindow = popup;
	info->owner = dynamic_cast<const CGHeroInstance *> (commander->getArmy());
	init();
}

CStackWindow::CStackWindow(CPlayerInterface * askedInterface, const CCommanderInstance * commander, const std::vector<ui32> & skills, bool moreLevels, QuestionID question)
	: CWindowObject(creatureWindowOptions(BORDERED)),
	info(std::make_unique<UnitView>())
{
	initCommanderLevelUpData(askedInterface, commander, skills, moreLevels, question);
	init();
}

CStackWindow::~CStackWindow()
{
	*inkAlive = false;
}

void CStackWindow::initCommanderLevelUpData(CPlayerInterface * askedInterface, const CCommanderInstance * commander, const std::vector<ui32> & skills, bool moreLevels, QuestionID question)
{
	owner = askedInterface;
	moreLevelsFollow = moreLevels;
	owner->showingDialog->setBusy();
	selectionSubmitted = false;
	questionID = question;

	info->stackNode = commander;
	info->creature = commander->getCreature();
	info->commander = commander;
	info->creatureCount = 1;
	info->levelupInfo = std::make_optional(UnitView::CommanderLevelInfo());
	info->levelupInfo->skills = skills;
	info->owner = dynamic_cast<const CGHeroInstance *> (commander->getArmy());
}

bool CStackWindow::isCommanderLevelUpDialog() const
{
	return info && info->commander && info->levelupInfo.has_value();
}

void CStackWindow::submitSelection()
{
    if(!selectionSubmitted && questionID.hasValue())
	{
		if(info->levelupInfo)
		{
			if(info->levelupInfo->skills.empty())
				answer(0);
			else
				answer(vstd::find_pos(info->levelupInfo->skills, selectedSkill));
		}

		selectionSubmitted = true;
		owner->showingDialog->setFree();
	}

	// Before a further level the window stays open, so that the chain reuses it instead of flickering.
	// The last one closes at once: a window pushed above it, e.g. a conquered garrison, would block it
	if(!questionID.hasValue() || !moreLevelsFollow)
		close();
}

void CStackWindow::answer(ui32 selection)
{
	if(questionID.hasValue())
		owner->cb->selectionMade(selection, questionID);
}

void CStackWindow::close()
{
	if(!selectionSubmitted && info->levelupInfo && !info->levelupInfo->skills.empty())
		return;

	CWindowObject::close();
}

/// 兵种详情水墨布局：gameWindows.json "creature"."ink"（概念图 37，窗口内逻辑像素）。
/// "background"、"popupBackground"（右键浮窗，无按钮行）、"close"、"title"、"subtitle"{"dx","y"}；"stage"、"anim"{"x","y","w","h","clipX","clipY","wideShift"}、"count"、"caption"；
/// "stats"{"x","y","step","label","value"{"x","dy"},"bonus"{"dx","color","minusColor"},"note"{"x","dy"}}；"moraleLuck"{"y","x"[2],"size","images"[2],"char","name","value","desc"}；
/// "line"、"traits"{"title","x"[2],"y","step","icon","name"{"dx","dy"},"desc"{"dx","dy","w"},"pager"}、"status"{"title","x","y","step","icon"{"w","h"},"name","rounds"}；
/// "buttons"{"dismiss","upgrade"{"x","y","step","image","font","color"},"ok","wiki"}
static const JsonNode & inkCreatureLayout()
{
	return creatureLayout()["ink"];
}

static std::string inkCreatureText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkCreature." + key);
}

static std::shared_ptr<CLabel> inkCreatureLabel(const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, EFonts fallback = FONT_SMALL,
	const Point & offset = Point(), int maxWidth = 0, const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), alignment,
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text, maxWidth);
}

static int inkTextWidth(const JsonNode & node, const std::string & text, EFonts fallback)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(node["font"], fallback))->getStringWidth(text));
}

/// 道心 / 气运：数值，与“不受影响”（亡魂、机关等）
static std::pair<int, bool> inkMoraleLuck(const AFactionMember * node, bool morale)
{
	if(!node)
		return {0, false};
	TConstBonusListPtr modifiers = std::make_shared<const BonusList>();
	const int value = morale ? node->moraleValAndBonusList(modifiers) : node->luckValAndBonusList(modifiers);
	if(morale && (node->unaffectedByMorale() || node->getBonusBearer()->hasBonusOfType(BonusType::NO_MORALE)))
		return {0, true};
	if(!morale && node->getBonusBearer()->hasBonusOfType(BonusType::NO_LUCK))
		return {0, true};
	return {value, false};
}

/// 道心 / 气运的一句话：按游戏设置里的骰子算出百分比
static std::string inkMoraleLuckLine(int value, bool unaffected, bool morale)
{
	if(unaffected)
		return inkCreatureText(morale ? "moraleUnaffected" : "luckUnaffected");
	if(value == 0)
		return inkCreatureText("neutral");
	const auto & settings = LIBRARY->engineSettings();
	const auto chances = settings->getVector(morale ? (value > 0 ? EGameSettings::COMBAT_GOOD_MORALE_CHANCE : EGameSettings::COMBAT_BAD_MORALE_CHANCE)
		: (value > 0 ? EGameSettings::COMBAT_GOOD_LUCK_CHANCE : EGameSettings::COMBAT_BAD_LUCK_CHANCE));
	const int dice = settings->getInteger(morale ? EGameSettings::COMBAT_MORALE_DICE_SIZE : EGameSettings::COMBAT_LUCK_DICE_SIZE);
	if(chances.empty() || dice <= 0)
		return inkCreatureText("neutral");
	const int index = std::min<int>(std::abs(value), static_cast<int>(chances.size())) - 1;
	const int percent = static_cast<int>(std::lround(chances[index] * 100.0 / dice));
	MetaString line = MetaString::createFromRawString(inkCreatureText(std::string(morale ? "morale" : "luck") + (value > 0 ? "Up" : "Down")));
	line.replaceNumber(percent);
	return line.toString(&GAME->translator());
}

/// 特性文案拆成名与说明：“{名}说明” 或 “名\n说明”
static std::pair<std::string, std::string> inkSplitTrait(const std::string & text)
{
	std::string name;
	std::string rest = text;
	if(!rest.empty() && rest.front() == '{')
	{
		const auto close = rest.find('}');
		if(close != std::string::npos)
		{
			name = rest.substr(1, close - 1);
			rest = rest.substr(close + 1);
		}
	}
	else if(const auto newline = rest.find('\n'); newline != std::string::npos)
	{
		name = rest.substr(0, newline);
		rest = rest.substr(newline + 1);
	}
	// 去掉开头的换行、空格、冒号（全角冒号按整个字符比，别按字节拆坏汉字）
	const std::string fullColon = "：";
	while(!rest.empty())
	{
		if(rest.front() == '\n' || rest.front() == ' ' || rest.front() == ':')
			rest.erase(rest.begin());
		else if(rest.compare(0, fullColon.size(), fullColon) == 0)
			rest.erase(0, fullColon.size());
		else
			break;
	}
	std::replace(rest.begin(), rest.end(), '\n', ' ');
	if(name.empty())
		std::swap(name, rest);
	return {name, rest};
}

/// 特性说明折成至多两行，仍放不下的末尾写省略号（右键弹出整段）
static std::vector<std::string> inkTraitLines(const JsonNode & node, const std::string & text, int width)
{
	constexpr size_t maxLines = 2;
	const std::string ellipsis = "…";
	std::vector<std::string> lines = CMessage::breakText(text, width, WidgetLayout::font(node["font"], FONT_TINY));
	if(lines.size() > maxLines)
	{
		lines.resize(maxLines);
		std::string & last = lines.back();
		while(!last.empty() && inkTextWidth(node, last + ellipsis, FONT_TINY) > width)
			TextOperations::trimRightUnicode(last);
		last += ellipsis;
	}
	return lines;
}

/// 肉身是哪位修士：按修为成长的英雄没有统领的等级、专长、法宝，水墨版照普通单位写、题字写修士本人；其他统领返回空（走原版段落）
static const CGHeroInstance * cultivatorOf(const CCommanderInstance * commander)
{
	const auto * hero = commander ? dynamic_cast<const CGHeroInstance *>(commander->getArmy()) : nullptr;
	return CultivationUI::heroCultivates(hero) ? hero : nullptr;
}

size_t CStackWindow::inkTraitsPerPage() const
{
	// 战斗里右栏是身上状态，特性只占左栏；战斗外两栏都排特性
	const JsonNode & traits = inkCreatureLayout()["traits"];
	const size_t perColumn = static_cast<size_t>(traits[info->popupWindow ? "popupRows" : "rows"].Integer());
	return info->stack ? perColumn : perColumn * 2;
}

void CStackWindow::wheelScrolled(int distance)
{
	if(!ink)
		return;
	const size_t perPage = inkTraitsPerPage();
	const size_t pages = perPage ? (activeBonuses.size() + perPage - 1) / perPage : 1;
	if(pages < 2)
		return;
	const size_t next = distance < 0 ? std::min(inkTraitPage + 1, pages - 1) : (inkTraitPage ? inkTraitPage - 1 : 0);
	if(next == inkTraitPage)
		return;
	inkTraitPage = next;
	buildInkTraits();
	redraw();
}

void CStackWindow::buildInkTraits()
{
	OBJECT_CONSTRUCTION;
	inkTraits.clear();
	const JsonNode & traits = inkCreatureLayout()["traits"];
	inkTraits.push_back(inkCreatureLabel(traits["title"], inkCreatureText("traits"), ETextAlignment::TOPLEFT, FONT_TINY));
	if(activeBonuses.empty())
	{
		inkTraits.push_back(inkCreatureLabel(traits["none"], inkCreatureText("none"), ETextAlignment::TOPLEFT, FONT_TINY));
		return;
	}
	const size_t perPage = inkTraitsPerPage();
	const size_t perColumn = static_cast<size_t>(traits[info->popupWindow ? "popupRows" : "rows"].Integer());
	const size_t pages = (activeBonuses.size() + perPage - 1) / perPage;
	const int step = static_cast<int>(traits["step"].Integer());
	const int iconSize = static_cast<int>(traits["icon"].Integer());
	const JsonNode & nameNode = traits["name"];
	const JsonNode & descNode = traits["desc"];
	const int lineStep = static_cast<int>(descNode["lineStep"].isNull() ? 11 : descNode["lineStep"].Integer());
	// 一条图标都没有时不留图标那一格，文字顶到栏左边
	const bool anyIcon = std::ranges::any_of(activeBonuses, [](const BonusInfo & bonus){ return !bonus.imagePath.empty(); });
	const int indent = anyIcon ? 0 : static_cast<int>(nameNode["dx"].Integer());
	const int textWidth = static_cast<int>(descNode["w"].Integer()) + indent;
	int rowY = 0;
	for(size_t slot = 0; slot < perPage; ++slot)
	{
		const size_t index = inkTraitPage * perPage + slot;
		if(index >= activeBonuses.size())
			break;
		const BonusInfo & bonus = activeBonuses[index];
		if(slot % perColumn == 0)
			rowY = static_cast<int>(traits["y"].Integer());
		const Point at(static_cast<int>(traits["x"].Vector()[slot / perColumn].Integer()), rowY);
		if(!bonus.imagePath.empty())
			inkTraits.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(bonus.imagePath, EImageBlitMode::COLORKEY), Rect(at, Point(iconSize, iconSize))));
		const auto [name, description] = inkSplitTrait(bonus.description);
		inkTraits.push_back(inkCreatureLabel(nameNode, name, ETextAlignment::TOPLEFT, FONT_SMALL,
			at + Point(static_cast<int>(nameNode["dx"].Integer()) - indent, static_cast<int>(nameNode["dy"].Integer())) - WidgetLayout::point(nameNode, Point()), textWidth));
		// 一行写不下的折成两行，下面的特性跟着往下让
		const auto lines = inkTraitLines(descNode, description, textWidth);
		for(size_t line = 0; line < lines.size(); ++line)
			inkTraits.push_back(inkCreatureLabel(descNode, lines[line], ETextAlignment::TOPLEFT, FONT_TINY,
				at + Point(static_cast<int>(descNode["dx"].Integer()) - indent, static_cast<int>(descNode["dy"].Integer()) + static_cast<int>(line) * lineStep) - WidgetLayout::point(descNode, Point())));
		const int rowHeight = step + std::max(0, static_cast<int>(lines.size()) - 1) * lineStep;
		rowY += rowHeight;
		// 悬停看整句、右键弹出整段
		const std::string full = bonus.description;
		inkTraits.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(static_cast<int>(descNode["dx"].Integer() + descNode["w"].Integer()), rowHeight - 2)), nullptr,
			[full]() { CRClickPopup::createAndPush(full); }, name));
	}
	if(pages > 1)
	{
		// 翻页：‹ 1 / 2 ›，滚轮也能翻
		const JsonNode & pager = traits["pager"];
		MetaString text = MetaString::createFromRawString(inkCreatureText("pager"));
		text.replaceNumber(static_cast<int>(inkTraitPage + 1));
		text.replaceNumber(static_cast<int>(pages));
		// 战斗里特性只占左栏，页码跟着靠到左栏，别落在“身上状态”那一栏上
		const Point right(static_cast<int>(pager[info->stack ? "battleX" : "x"].Integer()), static_cast<int>(pager["y"].Integer()));
		auto label = inkCreatureLabel(pager, text.toString(&GAME->translator()), ETextAlignment::TOPRIGHT, FONT_TINY, right - WidgetLayout::point(pager, Point()));
		inkTraits.push_back(label);
		std::weak_ptr<bool> token = inkAlive;
		const int width = inkTextWidth(pager, text.toString(&GAME->translator()), FONT_TINY);
		inkTraits.push_back(std::make_shared<CInkHotspot>(Rect(right.x - width - 4, right.y - 3, width / 2 + 4, 16), [this, token]()
		{
			auto live = token.lock();
			if(live && *live)
				wheelScrolled(1);
		}));
		inkTraits.push_back(std::make_shared<CInkHotspot>(Rect(right.x - width / 2, right.y - 3, width / 2 + 4, 16), [this, token]()
		{
			auto live = token.lock();
			if(live && *live)
				wheelScrolled(-1);
		}));
	}
}

void CStackWindow::initInk()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkCreatureLayout();
	const bool popup = info->popupWindow;
	const CCreature * creature = info->creature;
	const CStack * battleStack = info->stack;
	const CGHeroInstance * cultivator = cultivatorOf(info->commander);
	auto background = std::make_shared<CPicture>(ImagePath::fromJson(popup ? layout["popupBackground"] : layout["background"]), 0, 0);
	pos.w = background->pos.w;
	pos.h = background->pos.h;
	inkParts.push_back(background);
	std::weak_ptr<bool> token = inkAlive;

	// 标题：兵名；副题：谁麾下、几名（单看兵种时写“兵种图谱”）；修士本人写姓名与境界、流派
	const JsonNode & titleNode = layout["title"];
	const std::string title = cultivator ? GAME->translator().translate(cultivator->getNameTextID()) : creature->getNameSingularTranslated();
	inkParts.push_back(inkCreatureLabel(titleNode, title, ETextAlignment::TOPLEFT, FONT_BIG));
	std::vector<std::string> subtitleParts;
	if(cultivator)
	{
		subtitleParts = {CultivationUI::heroLevelText(cultivator), CultivationUI::gradeSchoolLine(cultivator)};
		if(!info->commander->alive)
			subtitleParts.push_back(LIBRARY->generaltexth->translate("vcmi.battleWindow.killed"));
	}
	if(info->owner && !cultivator)
	{
		MetaString under = MetaString::createFromRawString(inkCreatureText("under"));
		under.replaceRawString(GAME->translator().translate(info->owner->getNameTextID()));
		subtitleParts.push_back(under.toString(&GAME->translator()));
	}
	if(info->creatureCount > 0 && !cultivator)
	{
		MetaString count = MetaString::createFromRawString(inkCreatureText("count"));
		count.replaceNumber(static_cast<int>(info->creatureCount));
		subtitleParts.push_back(count.toString(&GAME->translator()));
	}
	if(subtitleParts.empty())
		subtitleParts.push_back(inkCreatureText("codex"));
	std::string subtitle;
	for(const auto & part : subtitleParts)
		subtitle += (subtitle.empty() ? "" : inkCreatureText("separator")) + part;
	const JsonNode & subtitleNode = layout["subtitle"];
	inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(titleNode["x"].Integer()) + inkTextWidth(titleNode, title, FONT_BIG) + static_cast<int>(subtitleNode["dx"].Integer()),
		static_cast<int>(subtitleNode["y"].Integer()), WidgetLayout::font(subtitleNode["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(subtitleNode["color"], Colors::WHITE), subtitle));
	if(!popup)
	{
		const JsonNode & closeNode = layout["close"];
		inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(closeNode, Point(0, 0)), AnimationPath::fromJson(closeNode["image"]), CButton::tooltip(), [this]() { close(); }, EShortcut::GLOBAL_CANCEL));
	}

	// 左：底光 + 战斗动画、人数、“几阶 · 近战 / 远程 · 飞行”
	if(auto stage = InkHud::Sprite::read(layout["stage"]).create())
		inkParts.push_back(stage);
	const JsonNode & animNode = layout["anim"];
	if(!creature->animDefName.empty())
	{
		auto anim = std::make_shared<CCreatureAnim>(static_cast<int>(animNode["x"].Integer()), static_cast<int>(animNode["y"].Integer()), creature->animDefName);
		anim->clipRect(static_cast<int>(animNode["clipX"].Integer()) - (creature->isDoubleWide() ? static_cast<int>(animNode["wideShift"].Integer()) : 0), static_cast<int>(animNode["clipY"].Integer()),
			static_cast<int>(animNode["w"].Integer()), static_cast<int>(animNode["h"].Integer()));
		anim->startPreview(creature->hasBonusOfType(BonusType::SIEGE_WEAPON));
		inkParts.push_back(anim);
	}
	const IBonusBearer * bearer = battleStack ? static_cast<const IBonusBearer *>(battleStack) : static_cast<const IBonusBearer *>(info->stackNode);
	const bool shooter = battleStack ? battleStack->isShooter() : (bearer->hasBonusOfType(BonusType::SHOOTER) && bearer->valOfBonuses(BonusType::SHOTS));
	const bool caster = battleStack ? battleStack->isCaster() : bearer->valOfBonuses(BonusType::CASTS) > 0;
	const unsigned int shownCount = battleStack ? battleStack->getCount() : info->creatureCount;
	if(shownCount > 0 && !cultivator)
		inkParts.push_back(inkCreatureLabel(layout["count"], "×" + std::to_string(shownCount), ETextAlignment::TOPLEFT, FONT_BIG));
	{
		std::string caption = cultivator ? inkCreatureText("body") : creature->warMachine.hasValue() ? inkCreatureText("machine") : WidgetLayout::chineseNumber(creature->getLevel()) + inkCreatureText("tier");
		caption += inkCreatureText("separator") + inkCreatureText(shooter ? "ranged" : "melee");
		if(creature->hasBonusOfType(BonusType::FLYING))
			caption += inkCreatureText("separator") + inkCreatureText("flying");
		if(creature->isDoubleWide())
			caption += inkCreatureText("separator") + inkCreatureText("doubleWide");
		inkParts.push_back(inkCreatureLabel(layout["caption"], caption, ETextAlignment::TOPCENTER, FONT_TINY));
	}

	// 右上：六项数值（底值 + 加成）与来历
	const JsonNode & stats = layout["stats"];
	struct Row
	{
		std::string label;
		std::string value;
		int bonus = 0;
		std::string note;
	};
	const auto & owner = info->owner;
	const std::string ownerName = owner ? GAME->translator().translate(owner->getNameTextID()) : std::string();
	auto heroNote = [&](int skill, int bonus)
	{
		if(!owner || bonus <= 0)
			return std::string();
		MetaString line = MetaString::createFromRawString(inkCreatureText(skill == 0 ? "noteAttack" : "noteDefense"));
		line.replaceRawString(ownerName);
		return line.toString(&GAME->translator());
	};
	std::vector<Row> rows;
	{
		// 修士的底值由四维、境界算出（兵种表里是占位数），加成只算战斗里临时得来的
		const int baseAttack = cultivator ? info->stackNode->getAttack(shooter) : creature->getAttack(shooter);
		const int attack = battleStack ? battleStack->getAttack(shooter) : info->stackNode->getAttack(shooter);
		rows.push_back({inkCreatureText("stat.attack"), std::to_string(attack), attack - baseAttack, heroNote(0, attack - baseAttack)});
		const int baseDefense = cultivator ? info->stackNode->getDefense(shooter) : creature->getDefense(shooter);
		const int defense = battleStack ? battleStack->getDefense(shooter) : info->stackNode->getDefense(shooter);
		rows.push_back({inkCreatureText("stat.defense"), std::to_string(defense), defense - baseDefense, heroNote(1, defense - baseDefense)});
		const int minDamage = battleStack ? battleStack->getMinDamage(shooter) : info->stackNode->getMinDamage(shooter);
		const int maxDamage = battleStack ? battleStack->getMaxDamage(shooter) : info->stackNode->getMaxDamage(shooter);
		rows.push_back({inkCreatureText("stat.damage"), minDamage == maxDamage ? std::to_string(minDamage) : std::to_string(minDamage) + "–" + std::to_string(maxDamage), 0, ""});
		const int baseHealth = cultivator ? info->stackNode->getMaxHealth() : creature->getMaxHealth();
		const int health = battleStack ? battleStack->getMaxHealth() : info->stackNode->getMaxHealth();
		std::string healthNote = inkCreatureText("healthFull");
		if(battleStack)
		{
			MetaString left = MetaString::createFromRawString(inkCreatureText(battleStack->getCount() > 1 ? "healthLeft" : "healthLeftOne"));
			left.replaceNumber(battleStack->getFirstHPleft());
			left.replaceNumber(health);
			healthNote = left.toString(&GAME->translator());
		}
		rows.push_back({inkCreatureText("stat.health"), std::to_string(health), health - baseHealth, healthNote});
		const int baseSpeed = cultivator ? info->stackNode->getMovementRange() : creature->getMovementRange();
		const int speed = battleStack ? battleStack->getMovementRange() : info->stackNode->getMovementRange();
		rows.push_back({inkCreatureText("stat.speed"), std::to_string(speed), speed - baseSpeed, ""});
		if(cultivator)
			rows.push_back({inkCreatureText("stat.mana"), std::to_string(cultivator->mana) + " / " + std::to_string(cultivator->manaLimit()), 0, ""});
		else if(shooter)
		{
			const int total = battleStack ? battleStack->shots.total() : bearer->valOfBonuses(BonusType::SHOTS);
			const int available = battleStack ? battleStack->shots.available() : total;
			rows.push_back({inkCreatureText("stat.shots"), battleStack ? std::to_string(available) + " / " + std::to_string(total) : std::to_string(total), 0, ""});
		}
		else if(caster)
		{
			const int total = battleStack ? battleStack->casts.total() : bearer->valOfBonuses(BonusType::CASTS);
			const int available = battleStack ? battleStack->casts.available() : total;
			rows.push_back({inkCreatureText("stat.mana"), battleStack ? std::to_string(available) + " / " + std::to_string(total) : std::to_string(total), 0, ""});
		}
		else
			rows.push_back({inkCreatureText("stat.mana"), inkCreatureText("dash"), 0, inkCreatureText("noCast")});
	}
	const JsonNode & label = stats["label"];
	const JsonNode & value = stats["value"];
	const JsonNode & bonusNode = stats["bonus"];
	const JsonNode & note = stats["note"];
	for(size_t i = 0; i < rows.size(); ++i)
	{
		const int y = static_cast<int>(stats["y"].Integer()) + static_cast<int>(i) * static_cast<int>(stats["step"].Integer());
		const Row & row = rows[i];
		inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(stats["x"].Integer()), y, WidgetLayout::font(label["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(label["color"], Colors::WHITE), row.label));
		const int valueX = static_cast<int>(value["x"].Integer());
		const int valueY = y + static_cast<int>(value["dy"].Integer());
		inkParts.push_back(std::make_shared<CLabel>(valueX, valueY, WidgetLayout::font(value["font"], FONT_SMALL), ETextAlignment::TOPLEFT, WidgetLayout::color(value["color"], Colors::WHITE), row.value));
		if(row.bonus != 0)
			inkParts.push_back(std::make_shared<CLabel>(valueX + inkTextWidth(value, row.value, FONT_SMALL) + static_cast<int>(bonusNode["dx"].Integer()), valueY + static_cast<int>(bonusNode["dy"].Integer()),
				WidgetLayout::font(bonusNode["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(row.bonus > 0 ? bonusNode["color"] : bonusNode["minusColor"], Colors::WHITE),
				(row.bonus > 0 ? "+" : "−") + std::to_string(std::abs(row.bonus))));
		if(!row.note.empty())
			inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(note["x"].Integer()), y + static_cast<int>(note["dy"].Integer()), WidgetLayout::font(note["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(note["color"], Colors::WHITE), row.note));
	}

	// 道心、气运两枚圆印：字、数值、一句话（士气、运气停用或布局里没有 "moraleLuck" 时不画，英雄技能体系 P5）
	const JsonNode & moraleLuck = layout["moraleLuck"];
	const AFactionMember * member = battleStack ? static_cast<const AFactionMember *>(battleStack) : static_cast<const AFactionMember *>(info->stackNode);
	const int moraleLuckCount = moraleLuck.isStruct() && !CultivationUI::moraleLuckHidden() ? 2 : 0;
	for(int i = 0; i < moraleLuckCount; ++i)
	{
		const bool morale = i == 0;
		const auto [amount, unaffected] = inkMoraleLuck(member, morale);
		const int x = static_cast<int>(moraleLuck["x"].Vector()[i].Integer());
		const int y = static_cast<int>(moraleLuck["y"].Integer());
		const int size = static_cast<int>(moraleLuck["size"].Integer());
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(moraleLuck["images"].Vector()[i]), Point(x, y)));
		const JsonNode & charNode = moraleLuck["char"];
		inkParts.push_back(std::make_shared<CLabel>(x + size / 2, y + size / 2, WidgetLayout::font(charNode["font"], FONT_MEDIUM), ETextAlignment::CENTER,
			WidgetLayout::color(charNode["color"], Colors::WHITE), inkCreatureText(morale ? "moraleChar" : "luckChar")));
		const JsonNode & nameNode = moraleLuck["name"];
		const JsonNode & valueNode = moraleLuck["value"];
		const std::string name = inkCreatureText(morale ? "morale" : "luck");
		const std::string number = unaffected ? inkCreatureText("dash") : (amount > 0 ? "+" : amount < 0 ? "−" : "") + std::to_string(std::abs(amount));
		const int nameWidth = inkTextWidth(nameNode, name, FONT_SMALL);
		const int numberWidth = inkTextWidth(valueNode, number, FONT_SMALL);
		const int lineX = x + size / 2 - (nameWidth + 4 + numberWidth) / 2;
		const int lineY = y + size + static_cast<int>(nameNode["dy"].Integer());
		inkParts.push_back(std::make_shared<CLabel>(lineX, lineY, WidgetLayout::font(nameNode["font"], FONT_SMALL), ETextAlignment::TOPLEFT, WidgetLayout::color(nameNode["color"], Colors::WHITE), name));
		inkParts.push_back(std::make_shared<CLabel>(lineX + nameWidth + 4, lineY, WidgetLayout::font(valueNode["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(amount < 0 ? valueNode["minusColor"] : amount > 0 ? valueNode["color"] : valueNode["zeroColor"], Colors::WHITE), number));
		const JsonNode & descNode = moraleLuck["desc"];
		inkParts.push_back(std::make_shared<CLabel>(x + size / 2, y + size + static_cast<int>(descNode["dy"].Integer()), WidgetLayout::font(descNode["font"], FONT_TINY), ETextAlignment::TOPCENTER,
			WidgetLayout::color(descNode["color"], Colors::WHITE), inkMoraleLuckLine(amount, unaffected, morale)));
	}

	if(auto line = InkHud::Sprite::read(layout["line"]).create())
		inkParts.push_back(line);

	// 战斗里右栏：身上状态（法术图标、名、余几回合）
	if(battleStack)
	{
		const JsonNode & status = layout["status"];
		inkParts.push_back(inkCreatureLabel(status["title"], inkCreatureText("status"), ETextAlignment::TOPLEFT, FONT_TINY));
		const auto spells = battleStack->activeSpells();
		const size_t maxRows = static_cast<size_t>(status[popup ? "popupRows" : "rows"].Integer());
		size_t shown = 0;
		size_t hiddenCount = 0;
		const int x = static_cast<int>(status["x"].Integer());
		int y = static_cast<int>(status["y"].Integer());
		const int step = static_cast<int>(status["step"].Integer());
		const JsonNode & icon = status["icon"];
		const auto roundsText = [](int turns)
		{
			MetaString rounds = MetaString::createFromRawString(inkCreatureText("rounds"));
			rounds.replaceNumber(turns);
			return rounds.toString(&GAME->translator());
		};

		// 功法、招式、丹符留下的限时加成（护盾、破绽、剑痕、封灵……）：名字右边写余几回合，下面写效果；它们不再列进左栏特性
		std::vector<BonusInfo> timed;
		std::erase_if(activeBonuses, [&timed](const BonusInfo & bonus)
		{
			if(bonus.turns > 0)
				timed.push_back(bonus);
			return bonus.turns > 0;
		});
		const JsonNode & effectDesc = status["desc"];
		// 同特性：都没有图标时文字顶到栏左边
		const bool anyIcon = std::ranges::any_of(timed, [](const BonusInfo & bonus){ return !bonus.imagePath.empty(); });
		const int indent = anyIcon ? 0 : static_cast<int>(effectDesc["x"].Integer());
		const int lineStep = static_cast<int>(effectDesc["lineStep"].Integer());
		for(const BonusInfo & bonus : timed)
		{
			if(shown == maxRows)
			{
				++hiddenCount;
				continue;
			}
			const Point at(x, y);
			const int iconSize = static_cast<int>(icon["w"].Integer());
			if(!bonus.imagePath.empty())
				inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(bonus.imagePath, EImageBlitMode::COLORKEY), Rect(at, Point(iconSize, iconSize))));
			const auto [name, description] = inkSplitTrait(bonus.description);
			inkParts.push_back(inkCreatureLabel(status["name"], name, ETextAlignment::TOPLEFT, FONT_SMALL, at - Point(indent, 0)));
			inkParts.push_back(inkCreatureLabel(status["turns"], roundsText(bonus.turns), ETextAlignment::TOPRIGHT, FONT_TINY, at));
			const auto lines = inkTraitLines(effectDesc, description, static_cast<int>(effectDesc["w"].Integer()) + indent);
			for(size_t line = 0; line < lines.size(); ++line)
				inkParts.push_back(inkCreatureLabel(effectDesc, lines[line], ETextAlignment::TOPLEFT, FONT_TINY, at + Point(-indent, static_cast<int>(line) * lineStep)));
			const int rowHeight = step + std::max(0, static_cast<int>(lines.size()) - 1) * lineStep;
			const std::string full = bonus.description;
			inkParts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(static_cast<int>(status["w"].Integer()), rowHeight - 2)), nullptr,
				[full]() { CRClickPopup::createAndPush(full); }, name));
			y += rowHeight;
			++shown;
		}
		for(SpellID effect : spells)
		{
			const bool hasGraphics = (effect < SpellID::THUNDERBOLT) || (effect >= SpellID::AFTER_LAST);
			if(!hasGraphics)
				continue;
			auto spellBonuses = battleStack->getBonuses(Selector::source(BonusSource::SPELL_EFFECT, BonusSourceID(effect)));
			if(spellBonuses->empty())
				continue;
			if(shown == maxRows)
			{
				++hiddenCount;
				continue;
			}
			auto image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SpellInt"), effect + 1, 0, EImageBlitMode::COLORKEY);
			inkParts.push_back(std::make_shared<CCoverImage>(image, Rect(x, y, static_cast<int>(icon["w"].Integer()), static_cast<int>(icon["h"].Integer())), false, 0.5));
			const JsonNode & nameNode = status["name"];
			inkParts.push_back(inkCreatureLabel(nameNode, effect.toSpell()->getNameTranslated(), ETextAlignment::TOPLEFT, FONT_SMALL, Point(x, y)));
			inkParts.push_back(inkCreatureLabel(status["rounds"], roundsText(spellBonuses->front()->turnsRemain), ETextAlignment::TOPLEFT, FONT_TINY, Point(x, y)));
			const std::string description = effect.toSpell()->getDescriptionTranslated(0);
			inkParts.push_back(std::make_shared<CInkHotspot>(Rect(x, y, static_cast<int>(status["w"].Integer()), step - 2), nullptr,
				[description]() { CRClickPopup::createAndPush(description); }, effect.toSpell()->getNameTranslated()));
			y += step;
			++shown;
		}
		if(hiddenCount > 0)
		{
			MetaString more = MetaString::createFromRawString(inkCreatureText("more"));
			more.replaceNumber(static_cast<int>(hiddenCount));
			inkParts.push_back(inkCreatureLabel(status["more"], more.toString(&GAME->translator()), ETextAlignment::TOPRIGHT, FONT_TINY));
		}
		if(shown == 0)
			inkParts.push_back(inkCreatureLabel(status["none"], inkCreatureText("none"), ETextAlignment::TOPLEFT, FONT_TINY));
	}
	buildInkTraits();

	// 底行：遣散、点化、百科、确定（右键浮窗没有）
	if(!popup)
	{
		const JsonNode & buttons = layout["buttons"];
		if(info->dismissInfo && info->dismissInfo->callback)
		{
			const JsonNode & dismissNode = buttons["dismiss"];
			auto onDismiss = [this]()
			{
				info->dismissInfo->callback();
				close();
			};
			inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(dismissNode, Point(0, 0)), AnimationPath::fromJson(dismissNode["image"]), LIBRARY->generaltexth->zelp[445],
				[onDismiss]() { GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->allTexts[12], onDismiss, nullptr); }, EShortcut::HERO_DISMISS));
		}
		const JsonNode & upgradeNode = buttons["upgrade"];
		const Point upgradeAt = WidgetLayout::point(upgradeNode, Point(0, 0));
		const EFonts upgradeFont = WidgetLayout::font(upgradeNode["font"], FONT_SMALL);
		const ColorRGBA upgradeColor = WidgetLayout::color(upgradeNode["color"], Colors::WHITE);
		if(info->upgradeInfo && info->upgradeInfo->info.canUpgrade())
		{
			auto & upgradeInfo = info->upgradeInfo.value();
			const auto & targets = upgradeInfo.info.getAvailableUpgrades();
			const size_t count = std::min<size_t>(targets.size(), 2);
			for(size_t index = 0; index < count; ++index)
			{
				const TResources totalCost = upgradeInfo.info.getAvailableUpgradeCosts().at(index) * info->creatureCount;
				auto onUpgrade = [this, index]()
				{
					auto & current = info->upgradeInfo.value();
					current.callback(current.info.getAvailableUpgrades().at(index));
					close();
				};
				auto onClick = [totalCost, onUpgrade]()
				{
					std::vector<std::shared_ptr<CComponent>> resComps;
					for(TResources::nziterator i(totalCost); i.valid(); i++)
						resComps.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE, i->resType, i->resVal));
					if(GAME->interface()->cb->getResourceAmount().canAfford(totalCost))
						GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->translate(totalCost.empty() ? "vcmi.upgrade.freeConfirm" : "core.genrltxt.207"), onUpgrade, nullptr, resComps);
					else
						GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[314], resComps);
				};
				auto button = std::make_shared<CButton>(upgradeAt + Point(static_cast<int>(index) * static_cast<int>(upgradeNode["step"].Integer()), 0), AnimationPath::fromJson(upgradeNode["image"]),
					LIBRARY->generaltexth->zelp[446], onClick, count == 1 ? EShortcut::RECRUITMENT_UPGRADE : EShortcut::NONE);
				std::string text = inkCreatureText("upgrade");
				if(count > 1)
					text += inkCreatureText("separator") + LIBRARY->creh->objects[targets[index]]->getNameSingularTranslated();
				button->setTextOverlay(text, upgradeFont, upgradeColor);
				inkParts.push_back(button);
			}
		}
		else if(!creature->upgrades.empty() && !info->commander)
		{
			// 这一兵种能点化、但此处没有点化台
			auto button = std::make_shared<CButton>(upgradeAt, AnimationPath::fromJson(upgradeNode["image"]), CButton::tooltip(inkCreatureText("upgradeNeed")), [](){});
			button->setTextOverlay(inkCreatureText("upgradeNeed"), upgradeFont, upgradeColor);
			button->block(true);
			inkParts.push_back(button);
		}
		// 修士肉身不是可招的兵种，百科里没有这一条
		if(!cultivator)
		{
			const JsonNode & wiki = buttons["wiki"];
			inkParts.push_back(inkCreatureLabel(wiki, inkCreatureText("wiki"), ETextAlignment::TOPLEFT, FONT_TINY));
			const std::string key = creature->getJsonKey();
			inkParts.push_back(std::make_shared<CInkHotspot>(WidgetLayout::rect(wiki, Rect(0, 0, 40, 14)), [key]()
			{
				if(!CInkWikiWindow::open(WikiEntryKey{WikiCategory::CREATURE, key}))
					ENGINE->windows().createAndPushWindow<WikiWindow>(WikiWindow::Style::BROWN, WikiEntryKey{WikiCategory::CREATURE, key});
			}, nullptr, inkCreatureText("wikiHint")));
		}
		const JsonNode & okNode = buttons["ok"];
		inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(okNode, Point(0, 0)), AnimationPath::fromJson(okNode["image"]), LIBRARY->generaltexth->zelp[447],
			[this]() { close(); }, EShortcut::GLOBAL_ACCEPT));
	}
	addUsedEvents(WHEEL);
	pos = center(pos);
}

void CStackWindow::init()
{
	OBJECT_CONSTRUCTION;

	{
		// 水墨版接普通兵和修士肉身（其他统领、兵种经验、兵种法宝仍走原版段落）
		const bool showArt = GAME->interface() && GAME->interface()->cb->getSettings().getBoolean(EGameSettings::MODULE_STACK_ARTIFACT) && info->commander == nullptr && info->stackNode;
		const bool showExp = ((GAME->interface() && GAME->interface()->cb->getSettings().getBoolean(EGameSettings::MODULE_STACK_EXPERIENCE)) || info->commander != nullptr) && info->stackNode;
		ink = inkCreatureLayout().isStruct() && (info->commander ? cultivatorOf(info->commander) && !info->levelupInfo : !showArt && !showExp);
	}
	if(ink)
	{
		if(!info->stackNode)
		{
			fakeNode = std::make_unique<CStackInstance>(nullptr, info->creature->getId(), 1, true);
			info->stackNode = fakeNode.get();
		}
		selectedIcon = nullptr;
		selectedSkill = -1;
		activeTab = 0;
		initBonusesList();
		initInk();
		addUsedEvents(KEYBOARD);
		return;
	}

	const InfoWindowStyle * style = creatureStyle();
	backgroundTexture = std::make_shared<CFilledTexture>(style ? style->background : ImagePath::builtin("DIBOXBCK"), pos);

	if(!info->stackNode)
	{
		//does not contain any propagated bonuses
		fakeNode = std::make_unique<CStackInstance>(nullptr, info->creature->getId(), 1, true);
		info->stackNode = fakeNode.get();
	}

	selectedIcon = nullptr;
	selectedSkill = -1;
	if(info->levelupInfo && !info->levelupInfo->skills.empty())
		selectedSkill = info->levelupInfo->skills.front();

	activeTab = 0;

	initBonusesList();
	initSections();

	backgroundTexture->pos = pos;
	addUsedEvents(KEYBOARD);
}

void CStackWindow::showAll(Canvas & to)
{
	CWindowObject::showAll(to);
	if(ink)
		return;
	if(const auto * style = creatureStyle())
		CMessage::drawInfoWindowBorder(*style, GAME->interface() ? GAME->interface()->playerID : PlayerColor(1), to, pos.x, pos.y, pos.w, pos.h);
}

void CStackWindow::keyPressed(EShortcut key)
{
	if(key == EShortcut::ADVENTURE_OPEN_WIKI && info->creature && !CInkWikiWindow::open(WikiEntryKey{WikiCategory::CREATURE, info->creature->getJsonKey()}))
		ENGINE->windows().createAndPushWindow<WikiWindow>(
			WikiWindow::Style::BROWN,
			WikiEntryKey{WikiCategory::CREATURE, info->creature->getJsonKey()});
}

void CStackWindow::initBonusesList()
{
	const IBonusBearer * bonusSource = info->stack
	? static_cast<const IBonusBearer*>(info->stack)  // Use CStack in battle
	: static_cast<const IBonusBearer*>(info->stackNode);  // Use CStackInstance outside of battle

	auto bonusToString = [bonusSource](const std::shared_ptr<Bonus> & bonus) -> std::string
	{
		if(!bonus->description.empty())
			return bonus->description.toString(&GAME->translator());
		else
			return LIBRARY->getBth()->bonusToString(bonus, bonusSource);
	};

	BonusList receivedBonuses = *bonusSource->getBonuses(Selector::all);
	BonusList abilities = info->creature->getExportedBonusList();

	// remove all bonuses that are not propagated away
	// such bonuses should be present in received bonuses, and if not - this means that they are behind inactive limiter, such as inactive stack experience bonuses
	abilities.remove_if([](const Bonus* b){ return b->propagator == nullptr;});

	const auto & bonusSortingPredicate = [bonusToString](const std::shared_ptr<Bonus> & v1, const std::shared_ptr<Bonus> & v2){
		if (v1->source != v2->source)
		{
			int priorityV1 = v1->source == BonusSource::CREATURE_ABILITY ? -1 : static_cast<int>(v1->source);
			int priorityV2 = v2->source == BonusSource::CREATURE_ABILITY ? -1 : static_cast<int>(v2->source);
			return priorityV1 < priorityV2;
		}
		else
			return bonusToString(v1) < bonusToString(v2);
	};

	receivedBonuses.remove_if([](const Bonus* b)
	{
		return !LIBRARY->bth->shouldPropagateDescription(b->type);
	});

	std::vector<BonusList> groupedBonuses;
	while (!receivedBonuses.empty())
	{
		auto currentBonus = receivedBonuses.front();

		const auto & sameBonusPredicate = [currentBonus](const std::shared_ptr<Bonus> & b)
		{
			return currentBonus->type == b->type && currentBonus->subtype == b->subtype;
		};

		groupedBonuses.emplace_back();

		std::copy_if(receivedBonuses.begin(), receivedBonuses.end(), std::back_inserter(groupedBonuses.back()), sameBonusPredicate);
		receivedBonuses.remove_if(Selector::typeSubtype(currentBonus->type, currentBonus->subtype));
		// FIXME: potential edge case: unit has ability that is propagated away (and needs to be displayed), but also receives same bonus from someplace else
		abilities.remove_if(Selector::typeSubtype(currentBonus->type, currentBonus->subtype));
	}

	// Add any remaining abilities of this unit that don't affect it at the moment, such as abilities that are propagated away, e.g. to other side in combat
	BonusList visibleBonuses = abilities;

	for (auto & group : groupedBonuses)
	{
		// Try to find the bonus in the group that represents the final effect in the best way.
		std::sort(group.begin(), group.end(), bonusSortingPredicate);

		BonusList groupIndepMin = group;
		BonusList groupIndepMax = group;
		BonusList groupNoMinMax = group;
		BonusList groupBaseOnly = group;

		groupIndepMin.remove_if([](const Bonus * b) { return b->valType != BonusValueType::INDEPENDENT_MIN; });
		groupIndepMax.remove_if([](const Bonus * b) { return b->valType != BonusValueType::INDEPENDENT_MAX; });
		groupNoMinMax.remove_if([](const Bonus * b) { return b->valType == BonusValueType::INDEPENDENT_MAX || b->valType == BonusValueType::INDEPENDENT_MIN; });
		groupBaseOnly.remove_if([](const Bonus * b) { return b->valType != BonusValueType::ADDITIVE_VALUE && b->valType != BonusValueType::BASE_NUMBER; });

		int valIndepMin = groupIndepMin.totalValue();
		int valIndepMax = groupIndepMax.totalValue();
		int valNoMinMax = groupNoMinMax.totalValue();

		BonusList usedGroup;

		if (!groupIndepMin.empty() && valNoMinMax != valIndepMin)
			usedGroup = groupIndepMin; // bonus value was limited due to INDEPENDENT_MIN bonus -> show this bonus
		else if (!groupIndepMax.empty() && valNoMinMax != valIndepMax)
			usedGroup = groupIndepMax; // bonus value was limited due to INDEPENDENT_MAX bonus -> show this bonus
		else if (!groupBaseOnly.empty())
			usedGroup = groupNoMinMax; // bonus value is not limited and has bonuses other than percent to base / percent to all - show first non-independent bonus

		// It is possible that empty group was selected. For example, there is only INDEPENDENT effect with value of 0, which does not actually has any effect on this unit
		// For example, orb of vulnerability on unit without any resistances
		if (!usedGroup.empty())
			visibleBonuses.push_back(usedGroup.front());
	}

	std::sort(visibleBonuses.begin(), visibleBonuses.end(), bonusSortingPredicate);

	BonusInfo bonusInfo;
	for(auto b : visibleBonuses)
	{
		bonusInfo.description = bonusToString(b);
		//FIXME: we possibly use fakeNode, which does not have the correct bonus value
		bonusInfo.imagePath = info->stackNode->bonusToGraphics(b);
		bonusInfo.bonusSource = b->source;
		bonusInfo.turns = (b->duration & BonusDuration::N_TURNS) && b->source != BonusSource::SPELL_EFFECT ? b->turnsRemain : 0;

		//if it's possible to give any description or image for this kind of bonus
		if(!bonusInfo.description.empty() && !b->hidden)
			activeBonuses.push_back(bonusInfo);
	}
}

void CStackWindow::initSections()
{
	OBJECT_CONSTRUCTION;

	bool showArt = GAME->interface() && GAME->interface()->cb->getSettings().getBoolean(EGameSettings::MODULE_STACK_ARTIFACT) && info->commander == nullptr && info->stackNode;
	bool showExp = ((GAME->interface() && GAME->interface()->cb->getSettings().getBoolean(EGameSettings::MODULE_STACK_EXPERIENCE)) || info->commander != nullptr) && info->stackNode;

	mainSection = std::make_shared<MainSection>(this, pos.h, showExp, showArt);

	pos.w = mainSection->pos.w;
	pos.h += mainSection->pos.h;

	if(info->stack) // in battle
	{
		activeSpellsSection = std::make_shared<ActiveSpellsSection>(this, pos.h);
		pos.h += activeSpellsSection->pos.h;
	}

	if(info->commander)
	{
		auto onCreate = [this](size_t index) -> std::shared_ptr<CIntObject>
		{
			auto obj = switchTab(index);

			if(obj)
				obj->enable();
			return obj;
		};

		auto deactivateObj = [=](std::shared_ptr<CIntObject> obj)
		{
			obj->disable();
		};

		commanderMainSection = std::make_shared<CommanderMainSection>(this, 0);

		auto size = std::make_optional<size_t>((info->levelupInfo) ? 4 : 3);
		commanderBonusesSection = std::make_shared<BonusesSection>(this, 0, size);
		deactivateObj(commanderBonusesSection);

		commanderTab = std::make_shared<CTabbedInt>(onCreate, Point(0, pos.h), 0);

		pos.h += commanderMainSection->pos.h;
	}

	if(!info->commander && !activeBonuses.empty())
	{
		bonusesSection = std::make_shared<BonusesSection>(this, pos.h);
		pos.h += bonusesSection->pos.h;
	}

	if(!info->popupWindow)
	{
		buttonsSection = std::make_shared<ButtonsSection>(this, pos.h);
		pos.h += buttonsSection->pos.h;
		//FIXME: add status bar to image?
	}
	updateShadow();
	pos = center(pos);
}

void CStackWindow::showStackExperienceDetailsWindow()
{
	// Requires a real stack and an active interface/callback for preview calculations.
	if(!info->stackNode || !GAME->interface())
		return;

	auto detailsWindow = std::make_shared<StackExperienceDetailsWindow>(info->stackNode, info->creature);
	ENGINE->windows().pushWindow(std::static_pointer_cast<IShowActivatable>(detailsWindow));
}

std::string CStackWindow::getCommanderSkillDescription(int skillIndex, int skillLevel)
{
	constexpr std::array skillNames = {
		"attack",
		"defence",
		"health",
		"damage",
		"speed",
		"magic"
	};

	std::string textID = TextIdentifier("vcmi", "commander", "skill", skillNames.at(skillIndex), skillLevel).get();

	return LIBRARY->generaltexth->translate(textID);
}

void CStackWindow::setSelection(si32 newSkill, std::shared_ptr<CCommanderSkillIcon> newIcon)
{
	auto getSkillDescription = [this](int skillIndex, bool selected) -> std::string
	{
		if(selected)
			return getCommanderSkillDescription(skillIndex, info->commander->secondarySkills[skillIndex] + 1); //upgrade description
		else
			return getCommanderSkillDescription(skillIndex, info->commander->secondarySkills[skillIndex]);
	};

	auto getSkillImage = [this](int skillIndex)
	{
		bool selected = ((selectedSkill == skillIndex) && info->levelupInfo );
		return skillToFile(skillIndex, info->commander->secondarySkills[skillIndex], selected);
	};

	OBJECT_CONSTRUCTION;
	int oldSelection = selectedSkill; // update selection
	selectedSkill = newSkill;

	if(selectedIcon && oldSelection < 100) // recreate image on old selection, only for skills
		selectedIcon->setObject(std::make_shared<CPicture>(getSkillImage(oldSelection)));

	if(selectedIcon)
	{
		if(!selectedIcon->getIsMasterAbility()) //unlike WoG, in VCMI master skill descriptions are taken from bonus descriptions
		{
			selectedIcon->text = getSkillDescription(oldSelection, false); //update previously selected icon's message to existing skill level
		}
		selectedIcon->deselect();
	}

	selectedIcon = newIcon; // update new selection
	if(newSkill < 100)
	{
		newIcon->setObject(std::make_shared<CPicture>(getSkillImage(newSkill)));
		if(!newIcon->getIsMasterAbility())
		{
			newIcon->text = getSkillDescription(newSkill, true); //update currently selected icon's message to show upgrade description
		}
	}
	newIcon->select();
}

std::shared_ptr<CIntObject> CStackWindow::switchTab(size_t index)
{
	std::shared_ptr<CIntObject> ret;
	switch(index)
	{
	case 0:
		{
			activeTab = 0;
			ret = commanderMainSection;
		}
		break;
	case 1:
		{
			activeTab = 1;
			ret = commanderBonusesSection;
		}
		break;
	default:
		break;
	}

	return ret;
}

void CStackWindow::removeStackArtifact(ArtifactPosition pos)
{
	auto art = info->stackNode->getArt(ArtifactPosition::CREATURE_SLOT);
	if(!art)
	{
		logGlobal->error("Attempt to remove missing artifact");
		return;
	}
	const auto slot = ArtifactUtils::getArtBackpackPosition(info->owner, art->getTypeId());
	if(slot != ArtifactPosition::PRE_FIRST)
	{
		auto artLoc = ArtifactLocation(info->owner->id, pos);
		artLoc.creature = info->stackNode->getArmy()->findStack(info->stackNode);
		GAME->interface()->cb->swapArtifacts(artLoc, ArtifactLocation(info->owner->id, slot));
		stackArtifactButton.reset();
		stackArtifact.reset();
		redraw();
	}
}
