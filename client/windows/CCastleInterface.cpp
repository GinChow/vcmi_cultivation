/*
 * CCastleInterface.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "../../lib/json/JsonNode.h"
#include "CCastleInterface.h"
#include "CInkResearchWindow.h"
#include "cultivation/CultivationWindows.h"
#include "../../lib/cultivation/CultivationLogic.h"

#include "CHeroWindow.h"
#include "CMarketWindow.h"
#include "CInkMarketWindow.h"
#include "InfoWindows.h"
#include "GUIClasses.h"
#include "QuickRecruitmentWindow.h"
#include "CCreatureWindow.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../PlayerLocalState.h"

#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "events/InputHandler.h"
#include "media/IMusicPlayer.h"
#include "media/ISoundPlayer.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/CComponent.h"
#include "../widgets/CGarrisonInt.h"
#include "../widgets/CTextInput.h"
#include "../widgets/Buttons.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../widgets/RadialMenu.h"
#include "../widgets/CExchangeController.h"
#include "render/Canvas.h"
#include "render/IScreenHandler.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "../adventureMap/InkHud.h"
#include "InkTownWidgets.h"
#include "CSpellWindow.h"
#include "CInkSpellWindow.h"
#include "render/CAnimation.h"
#include "render/ColorFilter.h"
#include "render/IFont.h"
#include "../adventureMap/AdventureMapInterface.h"
#include "../adventureMap/CList.h"
#include "../adventureMap/CResDataBar.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/CSoundBase.h"
#include "../../lib/CCreatureHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/GameConstants.h"
#include "../../lib/gameState/UpgradeInfo.h"
#include "../../lib/StartInfo.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/campaign/CampaignState.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/building/CBuilding.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/TownBuildingInstance.h"
#include "../../lib/spells/CSpell.h"
#include "../../lib/entities/faction/SectTownIcons.h"
#include "wiki/WikiWindow.h"

static bool useCompactCreatureBox()
{
	return settings["gameTweaks"]["compactTownCreatureInfo"].Bool();
}

static bool useAvailableAmountAsCreatureLabel()
{
	return settings["gameTweaks"]["availableCreaturesAsDwellingLabel"].Bool();
}

struct UpgradableSlotsResult
{
	bool isCreatureUpgradePossible;
	bool canAffordAny;
	bool canAffordAll;
	TResources totalCosts;
	std::vector<std::pair<SlotID, UpgradeInfo>> upgradeInfos;
};

static UpgradableSlotsResult getUpgradableSlots(const CArmedInstance *obj)
{
	std::vector<std::pair<SlotID, UpgradeInfo>> upgradeInfos;
	for(const auto & slot : obj->Slots())
	{
		auto upgradeInfo = std::make_pair(slot.first, UpgradeInfo(slot.second->getCreatureID()));
		GAME->interface()->cb->fillUpgradeInfo(slot.second->getArmy(), slot.first, upgradeInfo.second);
		bool canUpgrade = obj->tempOwner == GAME->interface()->playerID && upgradeInfo.second.canUpgrade();
		if(canUpgrade)
			upgradeInfos.push_back(upgradeInfo);
	}

	std::sort(upgradeInfos.begin(), upgradeInfos.end(), [&](const std::pair<SlotID, UpgradeInfo> & lhs, const std::pair<SlotID, UpgradeInfo> & rhs) {
		return lhs.second.oldID.toCreature()->getLevel() > rhs.second.oldID.toCreature()->getLevel();
	});
	bool hasCreaturesToUpgrade = !upgradeInfos.empty();

	TResources costs;
	std::vector<SlotID> slotInfosToDelete;
	for(const auto & upgradeInfo : upgradeInfos)
	{
		TResources upgradeCosts = upgradeInfo.second.getUpgradeCosts() * obj->Slots().at(upgradeInfo.first)->getCount();
		if(GAME->interface()->cb->getResourceAmount().canAfford(costs + upgradeCosts))
			costs += upgradeCosts;
		else
			slotInfosToDelete.push_back(upgradeInfo.first);
	}
	upgradeInfos.erase(std::remove_if(upgradeInfos.begin(), upgradeInfos.end(), [&slotInfosToDelete](const auto& item) {
		return std::count(slotInfosToDelete.begin(), slotInfosToDelete.end(), item.first);
	}), upgradeInfos.end());

	return UpgradableSlotsResult { hasCreaturesToUpgrade, !upgradeInfos.empty(), slotInfosToDelete.empty(), costs, upgradeInfos };
}

static std::string getUpgradeAllConfirmationTextID(const UpgradableSlotsResult & upgradableSlots)
{
	if(!upgradableSlots.canAffordAll)
		return "vcmi.townWindow.upgradeAll.notAllUpgradable";

	if(upgradableSlots.totalCosts.empty())
		return "vcmi.upgrade.freeConfirm";

	return "core.genrltxt.207";
}

static void upgradeAllCreatures(const CArmedInstance *obj, const UpgradableSlotsResult & upgradableSlots)
{
	if(!upgradableSlots.canAffordAny)
	{
		GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.townWindow.upgradeAll.notUpgradable"));
		return;
	}

	std::vector<std::shared_ptr<CComponent>> resComps;
	for(TResources::nziterator i(upgradableSlots.totalCosts); i.valid(); i++)
		resComps.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE, i->resType, i->resVal));
	// Free upgrades have no resource components, so only add a separator when costs are present.
	if(!resComps.empty())
		resComps.back()->newLine = true;
	for(auto & upgradeInfo : upgradableSlots.upgradeInfos)
		resComps.push_back(std::make_shared<CComponent>(ComponentType::CREATURE, upgradeInfo.second.getUpgrade(), obj->Slots().at(upgradeInfo.first)->getCount()));

	const std::string textID = getUpgradeAllConfirmationTextID(upgradableSlots);

	GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->translate(textID), [upgradableSlots, obj](){
		for(auto & upgradeInfo : upgradableSlots.upgradeInfos)
			GAME->interface()->cb->upgradeCreature(obj, upgradeInfo.first, upgradeInfo.second.getUpgrade());
	}, nullptr, resComps);
}

/// 宗门各窗口的布局（模组换皮用）：config/widgets/townWindows.json，没有时各窗口保持原版
static const JsonNode & townLayout(const std::string & window)
{
	return WidgetLayout::cached("config/widgets/townWindows.json")[window];
}

static ColorRGBA townColor(const std::string & window, const ColorRGBA & original)
{
	return WidgetLayout::remapColor(townLayout(window)["colors"], original);
}

CSpellResearchDialog::CSpellResearchDialog(const std::string & textToShow, const std::vector<std::shared_ptr<CComponent>> & comps, const CGTownInstance * town, SpellID oldSpell, bool canAfford)
	: CWindowObject(PLAYER_COLORED_BORDERED_STATUSBAR, ImagePath::builtin("spellResearchDialog"))
{
	OBJECT_CONSTRUCTION;

	const int sideMargin = 22;
	const int sideMarginComp = 36;
	const int titleY = 40;
	const int textTop = 50;
	const int textHeight = 90;
	const int statusbarHeight = 26;
	const int gapBeforeStatusbar = 12;
	const int componentsTop = 150;

	const std::string titleText = LIBRARY->generaltexth->translate("vcmi.spellResearch.title");
	title = std::make_shared<CLabel>(pos.w / 2, titleY, FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, titleText);
	description = std::make_shared<CTextBox>(textToShow, Rect(sideMargin, textTop, pos.w - 2 * sideMargin, textHeight), 0, FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE);
	components = std::make_shared<CComponentBox>(comps, Rect(sideMarginComp, componentsTop, pos.w - 2 * sideMarginComp, 0));

	const int buttonY = 468 - statusbarHeight - gapBeforeStatusbar - 32;
	const int buttonSpacing = 16;
	const int totalButtonsWidth = 3 * 80 + 2 * buttonSpacing;
	int buttonX = (pos.w - totalButtonsWidth) / 2;

	acceptButton = std::make_shared<CButton>(Point(buttonX, buttonY), AnimationPath::builtin("settingsWindow/button80"), CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.spellResearch.research"), ""), [this](){ close(); }, EShortcut::GLOBAL_ACCEPT);
	acceptButton->setBorderColor(Colors::METALLIC_GOLD);
	acceptButton->setOverlay(std::make_shared<CPicture>(ImagePath::builtin("spellResearch/accept")));
	acceptButton->addCallback([town, oldSpell](){ GAME->interface()->cb->spellResearch(town, oldSpell, true); });
	acceptButton->setEnabled(canAfford);
	acceptButton->addPopupCallback([](){ CRClickPopup::createAndPush(LIBRARY->generaltexth->translate("vcmi.spellResearch.research")); });

	buttonX += 80 + buttonSpacing;
	rerollButton = std::make_shared<CButton>(Point(buttonX, buttonY), AnimationPath::builtin("settingsWindow/button80"), CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.spellResearch.skip"), ""), [this](){ close(); });
	rerollButton->setBorderColor(Colors::METALLIC_GOLD);
	rerollButton->setOverlay(std::make_shared<CPicture>(ImagePath::builtin("spellResearch/reroll")));
	rerollButton->addCallback([town, oldSpell](){ GAME->interface()->cb->spellResearch(town, oldSpell, false); });
	rerollButton->setEnabled(canAfford);
	rerollButton->addPopupCallback([](){ CRClickPopup::createAndPush(LIBRARY->generaltexth->translate("vcmi.spellResearch.skip")); });

	buttonX += 80 + buttonSpacing;
	closeButton = std::make_shared<CButton>(Point(buttonX, buttonY), AnimationPath::builtin("settingsWindow/button80"), CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.spellResearch.abort"), ""), [this](){ close(); }, EShortcut::GLOBAL_CANCEL);
	closeButton->setBorderColor(Colors::METALLIC_GOLD);
	closeButton->setOverlay(std::make_shared<CPicture>(ImagePath::builtin("spellResearch/close")));
	closeButton->addPopupCallback([](){ CRClickPopup::createAndPush(LIBRARY->generaltexth->translate("vcmi.spellResearch.abort")); });

	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));
}

CBuildingRect::CBuildingRect(CCastleBuildings * Par, const CGTownInstance * Town, const CStructure * Str)
	: CShowableAnim(0, 0, Str->defName, CShowableAnim::BASE, BUILDING_FRAME_TIME),
	  owner(Par),
	  town(Town),
	  str(Str),
	  border(nullptr),
	  area(nullptr),
	  stateTimeCounter(BUILD_ANIMATION_FINISHED_TIMEPOINT)
{
	addUsedEvents(LCLICK | SHOW_POPUP | MOVE | HOVER | TIME);
	pos.x += str->pos.x;
	pos.y += str->pos.y;

	// special animation frame manipulation for castle shipyard with and without ship
	// done due to .def used in special way, not to animate building - first image is for shipyard without citadel moat, 2nd image is for including moat
	if(Town->getFactionID() == FactionID::CASTLE && Str->building && (Str->building->bid == BuildingID::SHIPYARD || Str->building->bid == BuildingID::SHIP))
	{
		if(Town->hasBuilt(BuildingID::CITADEL))
		{
			this->first = 1;
			this->frame = 1;
		}
		else
			this->last = 0;
	}

	// special animation frame manipulation for dungeon Mana Vortex with and without Mage Guild 5
	// done due to .def used in special way, not to animate building - first image is for shipyard without citadel moat, 2nd image is for including moat
	if(Town->getFactionID() == FactionID::DUNGEON && Str->building && Str->building->bid == BuildingID::SPECIAL_2)
	{
		if(Town->hasBuilt(BuildingID::MAGES_GUILD_5))
		{
			this->first = 10;
			this->frame = 10;
		}
		else
			this->last = 9;
	}

	if(!str->borderName.empty())
		border = ENGINE->renderHandler().loadImage(str->borderName, EImageBlitMode::COLORKEY);

	if(!str->areaName.empty())
		area = ENGINE->renderHandler().loadImage(str->areaName, EImageBlitMode::SIMPLE);

	if(!str->highlightName.empty())
		highlight = ENGINE->renderHandler().loadImage(str->highlightName, EImageBlitMode::SIMPLE);
}

const CBuilding * CBuildingRect::getBuilding()
{
	if (!str->building)
		return nullptr;

	if (str->hiddenUpgrade) // hidden upgrades, e.g. hordes - return base (dwelling for hordes)
		return town->getTown()->buildings.at(str->building->getBase()).get();

	return str->building;
}

bool CBuildingRect::operator<(const CBuildingRect & p2) const
{
	return (str->pos.z) < (p2.str->pos.z);
}

void CBuildingRect::hover(bool on)
{
	if (!area)
		return;

	if(on)
	{
		if(! owner->selectedBuilding //no building hovered
		  || (*owner->selectedBuilding)<(*this)) //or we are on top
		{
			owner->selectedBuilding = this;
			ENGINE->statusbar()->write(getSubtitle());
		}
	}
	else
	{
		if(owner->selectedBuilding == this)
		{
			owner->selectedBuilding = nullptr;
			ENGINE->statusbar()->clear();
		}
	}
}

void CBuildingRect::clickPressed(const Point & cursorPosition)
{
	if(getBuilding() && area && (owner->selectedBuilding==this))
	{
		auto building = getBuilding();
		if(owner->onBuildingClicked && owner->onBuildingClicked(building))
			return;
		owner->buildingClicked(building->bid);
	}
}

void CBuildingRect::showPopupWindow(const Point & cursorPosition)
{
	if((!area) || (this!=owner->selectedBuilding) || getBuilding() == nullptr)
		return;

	BuildingID bid = getBuilding()->bid;
	const CBuilding *bld = town->getTown()->buildings.at(bid).get();
	if (!bid.isDwelling())
	{
		CRClickPopup::createAndPush(CInfoWindow::genText(bld->getNameTranslated(), bld->getDescriptionTranslated()),
									std::make_shared<CComponent>(ComponentType::BUILDING, BuildingTypeUniqueID(bld->town->faction->getId(), bld->bid)));
	}
	else
	{
		int level = BuildingID::getLevelIndexFromDwelling(bid);
		ENGINE->windows().createAndPushWindow<CDwellingInfoBox>(owner->pos.x+owner->pos.w / 2, owner->pos.y+owner->pos.h  /2, town, level);
	}
}

void CBuildingRect::show(Canvas & to)
{
	uint32_t stageDelay = BUILDING_APPEAR_TIMEPOINT;

	bool showTextOverlay = (ENGINE->isKeyboardAltDown() || ENGINE->input().getNumTouchFingers() == 2) && settings["general"]["enableOverlay"].Bool();

	if(stateTimeCounter < BUILDING_APPEAR_TIMEPOINT)
	{
		setAlpha(255 * stateTimeCounter / stageDelay);
		CShowableAnim::show(to);
	}
	else
	{
		setAlpha(255);
		CShowableAnim::show(to);
	}

	if(border && stateTimeCounter > BUILDING_APPEAR_TIMEPOINT)
	{
		if(stateTimeCounter >= BUILD_ANIMATION_FINISHED_TIMEPOINT)
		{
			if((owner->selectedBuilding == this && !highlight) || showTextOverlay)
				to.draw(border, pos.topLeft());
			return;
		}

		auto darkBorder = ColorFilter::genRangeShifter(0.f, 0.f, 0.f, 0.5f, 0.5f, 0.5f );
		auto lightBorder = ColorFilter::genRangeShifter(0.f, 0.f, 0.f, 2.0f, 2.0f, 2.0f );
		auto baseBorder = ColorFilter::genEmptyShifter();

		float progress = float(stateTimeCounter % stageDelay) / stageDelay;

		if (stateTimeCounter < BUILDING_WHITE_BORDER_TIMEPOINT)
			border->adjustPalette(ColorFilter::genInterpolated(lightBorder, darkBorder, progress), 0);
		else
		if (stateTimeCounter < BUILDING_YELLOW_BORDER_TIMEPOINT)
			border->adjustPalette(ColorFilter::genInterpolated(darkBorder, baseBorder, progress), 0);
		else
			border->adjustPalette(baseBorder, 0);

		to.draw(border, pos.topLeft());
	}
}

void CBuildingRect::tick(uint32_t msPassed)
{
	CShowableAnim::tick(msPassed);
	stateTimeCounter += msPassed;
}

void CBuildingRect::showAll(Canvas & to)
{
	if (stateTimeCounter == 0)
		return;

	CShowableAnim::showAll(to);
	if(!isActive() && owner->selectedBuilding == this && border && !highlight)
		to.draw(border, pos.topLeft());
}

std::string CBuildingRect::getSubtitle()//hover text for building
{
	if (!getBuilding())
		return "";

	auto bid = getBuilding()->bid;

	if (!bid.isDwelling())//non-dwellings - only building name
		return town->getTown()->buildings.at(getBuilding()->bid)->getNameTranslated();
	else//dwellings - recruit %creature%
	{
		int level = BuildingID::getLevelIndexFromDwelling(getBuilding()->bid);
		auto & availableCreatures = town->creatures[level].second;
		if(availableCreatures.size())
		{
			int creaID = availableCreatures.back();//taking last of available creatures
			return LIBRARY->generaltexth->allTexts[16] + " " + LIBRARY->creh->objects.at(creaID)->getNamePluralTranslated();
		}
		else
		{
			logGlobal->warn("Dwelling with id %d offers no creatures!", bid);
			return "#ERROR#";
		}
	}
}

void CBuildingRect::mouseMoved (const Point & cursorPosition, const Point & lastUpdateDistance)
{
	hover(true);
}

bool CBuildingRect::receiveEvent(const Point & position, int eventType) const
{
	if(owner->isBlocked(position))
		return false;

	// 放大画面时子控件都还按原图坐标摆，先把屏幕坐标反算回去
	const Point at = owner->toScene(position);
	if (!pos.isInside(at.x, at.y))
		return false;

	if(area && area->isTransparent(at - pos.topLeft()))
		return false;

	return CIntObject::receiveEvent(at, eventType);
}

CDwellingInfoBox::CDwellingInfoBox(int centerX, int centerY, const CGTownInstance * Town, int level)
	: CWindowObject(WidgetLayout::windowOptions(townLayout("dwellingInfo"), RCLICK_POPUP), ImagePath::builtin("CRTOINFO"), Point(centerX, centerY))
{
	OBJECT_CONSTRUCTION;
	background->setPlayerColor(Town->tempOwner);

	const CCreature * creature = Town->creatures.at(level).second.back().toCreature();

	// 布局 townWindows.json 的 "dwellingInfo"：titleColor 兵种名、colors 换其余白字
	title = std::make_shared<CLabel>(80, 30, FONT_SMALL, ETextAlignment::CENTER, WidgetLayout::color(townLayout("dwellingInfo")["titleColor"], Colors::WHITE), creature->getNamePluralTranslated());
	animation = std::make_shared<CCreaturePic>(30, 44, creature, true, true);

	std::string text = std::to_string(Town->creatures.at(level).first);
	available = std::make_shared<CLabel>(80,190, FONT_SMALL, ETextAlignment::CENTER, townColor("dwellingInfo", Colors::WHITE), LIBRARY->generaltexth->allTexts[217] + text);
	costPerTroop = std::make_shared<CLabel>(80, 227, FONT_SMALL, ETextAlignment::CENTER, townColor("dwellingInfo", Colors::WHITE), LIBRARY->generaltexth->allTexts[346]);

	for (auto & i : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		auto res = static_cast<EGameResID>(i);
		if(creature->getRecruitCost(res))
		{
			resPicture.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("RESOURCE"), i, 0, 0, 0));
			resAmount.push_back(std::make_shared<CLabel>(0,0, FONT_SMALL, ETextAlignment::CENTER, townColor("dwellingInfo", Colors::WHITE), std::to_string(creature->getRecruitCost(res))));
		}
	}

	int posY = 238;
	int posX = pos.w/2 - (int)resAmount.size() * 25 + 5;
	for (size_t i=0; i<resAmount.size(); i++)
	{
		resPicture[i]->moveBy(Point(posX, posY));
		resAmount[i]->moveBy(Point(posX+16, posY+43));
		posX += 50;
	}
}

CDwellingInfoBox::~CDwellingInfoBox() = default;

CHeroGSlot::CHeroGSlot(int x, int y, int updown, const CGHeroInstance * h, HeroSlots * Owner)
{
	OBJECT_CONSTRUCTION;

	owner = Owner;
	pos.x += x;
	pos.y += y;
	pos.w = 58;
	pos.h = 64;
	if(Owner->inkStyle.isStruct())
		pos.w = pos.h = static_cast<int>(Owner->inkStyle["size"].Integer());
	upg = updown;

	portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), 0, 0, 0, 0);
	portrait->visible = false;

	flag = std::make_shared<CAnimImage>(AnimationPath::builtin("CREST58"), 0, 0, 0, 0);
	flag->visible = false;

	selection = std::make_shared<CAnimImage>(AnimationPath::builtin("TWCRPORT"), 1, 0);
	selection->visible = false;

	set(h);

	addUsedEvents(LCLICK | SHOW_POPUP | GESTURE | HOVER);
}

CHeroGSlot::~CHeroGSlot() = default;

void CHeroGSlot::gesture(bool on, const Point & initialPosition, const Point & finalPosition)
{
	if(!on)
		return;

	const CArmedInstance *obj = hero;
	if(upg == 0 && !obj)
		obj = owner->town->getUpperArmy();
	if(!obj)
		return;

	auto upgradableSlots = getUpgradableSlots(obj);
	auto upgradeAll = [obj, upgradableSlots](){ upgradeAllCreatures(obj, upgradableSlots); };

	if (!settings["input"]["radialWheelGarrisonSwipe"].Bool())
		return;

	if(!hero)
	{
		if(upgradableSlots.isCreatureUpgradePossible)
		{
			std::vector<RadialMenuConfig> menuElements = {
				{ RadialMenuConfig::ITEM_WW, true, "upgradeCreatures", "vcmi.radialWheel.upgradeCreatures", [upgradeAll](){ upgradeAll(); } },
			};
			ENGINE->windows().createAndPushWindow<RadialMenu>(pos.center(), menuElements);
		}
		return;
	}

	std::shared_ptr<CHeroGSlot> other = upg ? owner->garrisonedHero : owner->visitingHero;

	bool twoHeroes = hero && other->hero;

	ObjectInstanceID heroId = hero->id;
	ObjectInstanceID heroOtherId = twoHeroes ? other->hero->id : ObjectInstanceID::NONE;

	std::vector<RadialMenuConfig> menuElements = {
		{ RadialMenuConfig::ITEM_NW, twoHeroes, "moveTroops", "vcmi.radialWheel.heroGetArmy", [heroId, heroOtherId](){CExchangeController(heroId, heroOtherId).moveArmy(false, std::nullopt);} },
		{ RadialMenuConfig::ITEM_NE, twoHeroes, "stackSplitDialog", "vcmi.radialWheel.heroSwapArmy", [heroId, heroOtherId](){CExchangeController(heroId, heroOtherId).swapArmy();} },
		{ RadialMenuConfig::ITEM_EE, twoHeroes, "tradeHeroes", "vcmi.radialWheel.heroExchange", [heroId, heroOtherId](){GAME->interface()->showHeroExchange(heroId, heroOtherId);} },
		{ RadialMenuConfig::ITEM_SW, twoHeroes, "moveArtifacts", "vcmi.radialWheel.heroGetArtifacts", [heroId, heroOtherId](){CExchangeController(heroId, heroOtherId).moveArtifacts(false, true, true);} },
		{ RadialMenuConfig::ITEM_SE, twoHeroes, "swapArtifacts", "vcmi.radialWheel.heroSwapArtifacts", [heroId, heroOtherId](){CExchangeController(heroId, heroOtherId).swapArtifacts(true, true);} }
	};
	RadialMenuConfig upgradeSlot = { RadialMenuConfig::ITEM_WW, true, "upgradeCreatures", "vcmi.radialWheel.upgradeCreatures", [upgradeAll](){ upgradeAll(); } };
	RadialMenuConfig dismissSlot = { RadialMenuConfig::ITEM_WW, true, "dismissHero", "vcmi.radialWheel.heroDismiss", [this](){ GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->allTexts[22], [this](){ GAME->interface()->cb->dismissHero(hero); }, nullptr); } };

	if(upgradableSlots.isCreatureUpgradePossible)
		menuElements.push_back(upgradeSlot);
	else
		menuElements.push_back(dismissSlot);

	ENGINE->windows().createAndPushWindow<RadialMenu>(pos.center(), menuElements);
}

void CHeroGSlot::hover(bool on)
{
	if(!on)
	{
		ENGINE->statusbar()->clear();
		return;
	}
	std::shared_ptr<CHeroGSlot> other = upg ? owner->garrisonedHero : owner->visitingHero;
	MetaString temp;
	if(hero)
	{
		if(isSelected())//view NNN
		{
			temp.appendTextID("core.tcommand.4");
			temp.replaceTextID(hero->getNameTextID());
		}
		else if(other->hero && other->isSelected())//exchange
		{
			temp.appendTextID("core.tcommand.7");
			temp.replaceTextID(hero->getNameTextID());
			temp.replaceTextID(other->hero->getNameTextID());
		}
		else// select NNN (in ZZZ)
		{
			if(upg)//down - visiting
				temp.appendTextID("core.tcommand.32");
			else //up - garrison
				temp.appendTextID("core.tcommand.12");

			temp.replaceTextID(hero->getNameTextID());
		}
	}
	else //we are empty slot
	{
		if(other->isSelected() && other->hero) //move NNNN
		{
			temp.appendTextID("core.tcommand.6");
			temp.replaceTextID(other->hero->getNameTextID());
		}
		else //empty
		{
			temp.appendTextID("core.genrltxt.507");
		}
	}
	if(!temp.empty())
		ENGINE->statusbar()->write(temp.toString(&GAME->translator()));
}

void CHeroGSlot::clickPressed(const Point & cursorPosition)
{
	std::shared_ptr<CHeroGSlot> other = upg ? owner->garrisonedHero : owner->visitingHero;

	owner->garr->setSplittingMode(false);
	owner->garr->selectSlot(nullptr);

	if(hero && isSelected())
	{
		setHighlight(false);

		if(other->hero && !ENGINE->isKeyboardShiftDown())
			GAME->interface()->showHeroExchange(hero->id, other->hero->id);
		else
			GAME->interface()->openHeroWindow(hero);
	}
	else if(other->hero && other->isSelected())
	{
		owner->swapArmies();
	}
	else if(hero)
	{
		setHighlight(true);
		owner->garr->selectSlot(nullptr);
		redraw();
	}

	//refresh statusbar
	hover(false);
	hover(true);
}

void CHeroGSlot::showPopupWindow(const Point & cursorPosition)
{
	if(hero)
	{
		ENGINE->windows().createAndPushWindow<CInfoBoxPopup>(pos.center(), hero);
	}
}

void CHeroGSlot::deactivate()
{
	selection->visible = false;
	CIntObject::deactivate();
}

bool CHeroGSlot::inkMode() const
{
	return owner->inkStyle.isStruct();
}

bool CHeroGSlot::isSelected() const
{
	if(inkMode())
		return inkSelected;
	return selection->visible;
}

void CHeroGSlot::setHighlight(bool on)
{
	if(inkMode())
	{
		inkSelected = on;
		if(inkSelection)
			inkSelection->setEnabled(on);
		redraw();
	}
	else
		selection->visible = on;

	if(owner->garrisonedHero->hero && owner->visitingHero->hero) //two heroes in town
	{
		for(auto & elem : owner->garr->splitButtons) //splitting enabled when slot highlighted
			elem->block(!on);
	}
}

void CHeroGSlot::set(const CGHeroInstance * newHero)
{
	OBJECT_CONSTRUCTION;

	hero = newHero;

	selection->visible = false;
	portrait->visible = false;
	flag->visible = false;

	if(inkMode())
	{
		// 水墨：衬底 + 圆头像（模组没给圆图时用大头像裁）+ 外环；无人的驻守位画空位图
		const JsonNode & style = owner->inkStyle;
		const int size = static_cast<int>(style["size"].Integer());
		inkParts.clear();
		inkSelected = false;
		if(newHero)
		{
			if(auto under = InkHud::Sprite::read(style["under"]).create())
				inkParts.push_back(under);
			auto face = InkHud::loadRoundFace(style["faceDir"].String(), newHero);
			if(!face)
				face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), newHero->getIconIndex(), 0, EImageBlitMode::COLORKEY);
			const int inset = style["face"]["inset"].isNumber() ? static_cast<int>(style["face"]["inset"].Integer()) : 0;
			inkParts.push_back(std::make_shared<CCoverImage>(face, Rect(Point(inset, inset), Point(size - inset * 2, size - inset * 2)), true));
			const auto & rings = style["ring"].Vector();
			if(upg < static_cast<int>(rings.size()))
				if(auto ring = InkHud::Sprite::read(rings[upg]).create())
					inkParts.push_back(ring);
		}
		else if(auto empty = InkHud::Sprite::read(style["empty"]).create())
			inkParts.push_back(empty);
		if(!inkSelection && style["selection"]["image"].isString())
			inkSelection = InkHud::Sprite::read(style["selection"]).create();
		if(inkSelection)
		{
			inkSelection->disable();
			vstd::erase(children, inkSelection.get());
			children.push_back(inkSelection.get());
		}
		redraw();
		return;
	}

	if(newHero)
	{
		portrait->visible = true;
		portrait->setFrame(newHero->getIconIndex());
	}
	else if(!upg && owner->showEmpty) //up garrison
	{
		flag->visible = true;
		flag->setFrame(GAME->interface()->castleInt->town->getOwner().getNum());
	}
}

HeroSlots::HeroSlots(const CGTownInstance * Town, Point garrPos, Point visitPos, std::shared_ptr<CGarrisonInt> Garrison, bool ShowEmpty):
	showEmpty(ShowEmpty),
	town(Town),
	garr(Garrison)
{
	OBJECT_CONSTRUCTION;
	garrisonPosition = garrPos;
	visitingPosition = visitPos;
	garrisonedHero = std::make_shared<CHeroGSlot>(garrPos.x, garrPos.y, 0, town->getGarrisonHero(), this);
	visitingHero = std::make_shared<CHeroGSlot>(visitPos.x, visitPos.y, 1, town->getVisitingHero(), this);
}

HeroSlots::~HeroSlots() = default;

void HeroSlots::setInkStyle(const JsonNode & style)
{
	OBJECT_CONSTRUCTION;
	inkStyle = style;
	garrisonedHero = std::make_shared<CHeroGSlot>(garrisonPosition.x, garrisonPosition.y, 0, town->getGarrisonHero(), this);
	visitingHero = std::make_shared<CHeroGSlot>(visitingPosition.x, visitingPosition.y, 1, town->getVisitingHero(), this);
	redraw();
}

void HeroSlots::update()
{
	garrisonedHero->set(town->getGarrisonHero());
	visitingHero->set(town->getVisitingHero());
}

void HeroSlots::swapArmies()
{
	bool allow = true;

	//moving hero out of town - check if it is allowed
	if (town->getGarrisonHero())
	{
		if (!town->getVisitingHero() && GAME->interface()->cb->howManyHeroes(false) >= GAME->interface()->cb->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP))
		{
			MetaString text = MetaString::createFromTextID("core.genrltxt.18"); //You already have %d adventuring heroes under your command.
			text.replaceNumber(GAME->interface()->cb->howManyHeroes(false));

			GAME->interface()->showInfoDialog(text.toString(&GAME->translator()), std::vector<std::shared_ptr<CComponent>>(), soundBase::sound_todo);
			allow = false;
		}
		else if (town->getGarrisonHero()->stacksCount() == 0)
		{
			//This hero has no creatures.  A hero must have creatures before he can brave the dangers of the countryside.
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("core.genrltxt.19"), {}, soundBase::sound_todo);
			allow = false;
		}
	}

	if(!town->getGarrisonHero() && town->getVisitingHero()) //visiting => garrison, merge armies: town army => hero army
	{
		if(!town->getVisitingHero()->canBeMergedWith(*town))
		{
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[275], std::vector<std::shared_ptr<CComponent>>(), soundBase::sound_todo);
			allow = false;
		}
	}

	garrisonedHero->setHighlight(false);
	visitingHero->setHighlight(false);

	if (allow)
		GAME->interface()->cb->swapGarrisonHero(town);
}

CCastleBuildings::CCastleBuildings(const CGTownInstance* Town):
	town(Town),
	pinnedStructure(nullptr),
	highlightTime(0),
	selectedBuilding(nullptr)
{
	OBJECT_CONSTRUCTION;
	addUsedEvents(TIME | LCLICK);

	background = std::make_shared<CPicture>(town->getTown()->clientInfo.townBackground, Point(0,0), EImageBlitMode::OPAQUE);
	background->needRefresh = true;
	pos.w = background->pos.w;
	pos.h = background->pos.h;

	recreate();
}

CCastleBuildings::~CCastleBuildings() = default;

void CCastleBuildings::recreate()
{
	selectedBuilding = nullptr;
	OBJECT_CONSTRUCTION;

	buildings.clear();
	groups.clear();

	//Generate buildings list

	auto buildingsCopy = town->getBuildings();// a bit modified copy of built buildings

	if(town->hasBuilt(BuildingID::SHIPYARD))
	{
		auto bayPos = town->bestLocation();
		if(!bayPos.isValid())
			logGlobal->warn("Shipyard in non-coastal town!");
		std::vector <const CGObjectInstance *> vobjs = GAME->interface()->cb->getVisitableObjs(bayPos, false);
		//there is visitable obj at shipyard output tile and it's a boat or hero (on boat)
		if(!vobjs.empty() && (vobjs.front()->ID == Obj::BOAT || vobjs.front()->ID == Obj::HERO))
		{
			buildingsCopy.insert(BuildingID::SHIP);
		}
	}

	for(const auto & structure : town->getTown()->clientInfo.structures)
	{
		if(!structure->building)
		{
			buildings.push_back(std::make_shared<CBuildingRect>(this, town, structure.get()));
			continue;
		}
		if(vstd::contains(buildingsCopy, structure->building->bid))
		{
			groups[structure->building->getBase()].push_back(structure.get());
		}
	}

	for(auto & entry : groups)
	{
		const CBuilding * build = town->getTown()->buildings.at(entry.first).get();

		const CStructure * toAdd = *std::ranges::max_element(entry.second, [=](const CStructure * a, const CStructure * b)
		{
			return build->getDistance(a->building->bid) < build->getDistance(b->building->bid);
		});

		buildings.push_back(std::make_shared<CBuildingRect>(this, town, toAdd));
	}

	const auto & buildSorter = [](const CIntObject * a, const CIntObject * b)
	{
		auto b1 = dynamic_cast<const CBuildingRect *>(a);
		auto b2 = dynamic_cast<const CBuildingRect *>(b);

		if(!b1 && !b2)
			return intptr_t(a) < intptr_t(b);
		if(b1 && !b2)
			return false;
		if(!b1 && b2)
			return true;

		return (*b1)<(*b2);
	};

	std::ranges::sort(children, buildSorter); //TODO: create building in blit order
}

void CCastleBuildings::drawOverlays(Canvas & to, std::vector<std::shared_ptr<CBuildingRect>> buildingRects)
{
	std::vector<Rect> textRects;
	for(auto & buildingRect : buildingRects)
	{
		if(!buildingRect->border)
			continue;

		auto building = buildingRect->getBuilding();
		if (!building)
			continue;
		auto bid = building->bid;

		auto overlay = town->getTown()->buildings.at(bid)->getNameTranslated();
		const auto & font = ENGINE->renderHandler().loadFont(FONT_TINY);

		auto backColor = Colors::GREEN; // Other
		if(bid.isDwelling())
			backColor = Colors::PURPLE; // dwelling

		auto contentRect = buildingRect->border->contentRect();
		if(contentRect.w <= 0 || contentRect.h <= 0)
			continue; // border image has no visible content (e.g. fully transparent), nothing to label
		auto center = Rect(buildingRect->pos.x + contentRect.x, buildingRect->pos.y + contentRect.y, contentRect.w, contentRect.h).center();
		Point dimensions(font->getStringWidth(overlay), font->getLineHeight());
		Rect textRect = Rect(center - dimensions / 2, dimensions).resize(2);

		while(!pos.resize(-5).isInside(Point(textRect.topLeft().x, textRect.center().y)))
			textRect.x++;
		while(!pos.resize(-5).isInside(Point(textRect.topRight().x, textRect.center().y)))
			textRect.x--;
		while(std::any_of(textRects.begin(), textRects.end(), [textRect](Rect existingTextRect) { return existingTextRect.resize(3).intersectionTest(textRect); }))
			textRect.y++;
		textRects.push_back(textRect);

		to.drawColor(textRect, backColor);
		to.drawBorder(textRect, Colors::BRIGHT_YELLOW);
		to.drawText(textRect.center(), EFonts::FONT_TINY, Colors::BLACK, ETextAlignment::CENTER, overlay);
	}
}

std::shared_ptr<CBuildingRect> CCastleBuildings::findRect(const CStructure * structure) const
{
	for(const auto & rect : buildings)
		if(rect->str == structure)
			return rect;
	return nullptr;
}

const CStructure * CCastleBuildings::displayedStructure(const CBuilding * building) const
{
	// 先找正好显示这个建筑的结构，再找同一升级链（同一基础建筑）的结构
	for(const auto & rect : buildings)
		if(rect->str->building && (rect->str->building->bid == building->bid || (rect->getBuilding() && rect->getBuilding()->bid == building->bid)))
			return rect->str;
	for(const auto & rect : buildings)
		if(rect->getBuilding() && rect->getBuilding()->getBase() == building->getBase())
			return rect->str;
	return nullptr;
}

void CCastleBuildings::pinStructure(const CStructure * structure)
{
	pinnedStructure = structure;
	pinnedGlow.reset();
	pinnedGhost.reset();
	highlightTime = 0;

	if(!structure)
		return;

	if(!structure->highlightName.empty())
		pinnedGlow = ENGINE->renderHandler().loadImage(structure->highlightName, EImageBlitMode::SIMPLE);
	else if(!structure->borderName.empty())
		pinnedGlow = ENGINE->renderHandler().loadImage(structure->borderName, EImageBlitMode::COLORKEY);

	// 未建建筑：在原址画半透明虚影。不在任何 OBJECT_CONSTRUCTION 作用域里创建，因此不会成为子控件
	if(!findRect(structure) && !structure->defName.empty())
		pinnedGhost = std::make_shared<CShowableAnim>(pos.x + structure->pos.x, pos.y + structure->pos.y, structure->defName, CShowableAnim::BASE, CBuildingRect::BUILDING_FRAME_TIME, 0, 150);
}

const CStructure * CCastleBuildings::getPinnedStructure() const
{
	return pinnedStructure;
}

void CCastleBuildings::setBlockedArea(const Rect & blocked)
{
	blockedArea = blocked;
}

bool CCastleBuildings::isBlocked(const Point & cursorPosition) const
{
	if(coveredAt && coveredAt(cursorPosition))
		return true;
	return blockedArea.w > 0 && blockedArea.h > 0 && blockedArea.isInside(cursorPosition);
}

void CCastleBuildings::setSceneView(const Rect & target, bool dim)
{
	sceneTarget = target;
	dimPinned = dim;
	sceneCanvas.reset();
}

Point CCastleBuildings::toScene(const Point & screen) const
{
	if(sceneTarget.w <= 0 || sceneTarget.h <= 0)
		return screen;
	const double sx = static_cast<double>(pos.w) / sceneTarget.w;
	const double sy = static_cast<double>(pos.h) / sceneTarget.h;
	return pos.topLeft() + Point(static_cast<int>(std::floor((screen.x - sceneTarget.x) * sx)), static_cast<int>(std::floor((screen.y - sceneTarget.y) * sy)));
}

Point CCastleBuildings::fromScene(const Point & native) const
{
	if(sceneTarget.w <= 0 || sceneTarget.h <= 0)
		return native;
	const double sx = static_cast<double>(sceneTarget.w) / pos.w;
	const double sy = static_cast<double>(sceneTarget.h) / pos.h;
	return sceneTarget.topLeft() + Point(static_cast<int>(std::lround((native.x - pos.x) * sx)), static_cast<int>(std::lround((native.y - pos.y) * sy)));
}

bool CCastleBuildings::receiveEvent(const Point & position, int eventType) const
{
	if(sceneTarget.w <= 0 || sceneTarget.h <= 0)
		return CIntObject::receiveEvent(position, eventType);
	return sceneTarget.isInside(position) && !isBlocked(position);
}

void CCastleBuildings::clickPressed(const Point & cursorPosition)
{
	if(isBlocked(cursorPosition))
		return;
	// 水墨宗门：点到建筑由建筑自己处理；点空处交给回调（收起情境菜单），不清固定选中
	if(onEmptyClick)
	{
		if(!selectedBuilding)
			onEmptyClick();
		return;
	}
	// 在城镇画面里点任何地方都取消列表的固定选中（点到建筑时建筑自己会处理进入）
	if(!pinnedStructure)
		return;
	pinStructure(nullptr);
	if(onPinCleared)
		onPinCleared();
}

void CCastleBuildings::tick(uint32_t msPassed)
{
	highlightTime += msPassed;
	if(pinnedGhost)
		pinnedGhost->tick(msPassed);
}

void CCastleBuildings::drawGlow(Canvas & to, const Rect & buildingPos, const std::shared_ptr<IImage> & image, uint8_t alpha) const
{
	if(!image)
		return;
	// 光晕图可以比建筑大，按尺寸居中对齐到建筑上
	Point offset = (image->dimensions() - buildingPos.dimensions()) / 2;
	image->setAlpha(alpha);
	to.draw(image, buildingPos.topLeft() - offset);
}

void CCastleBuildings::drawHighlights(Canvas & to)
{
	CanvasClipRectGuard guard(to, pos);

	bool pinnedVisible = pinnedStructure && pinnedGlow && pinnedGlow->contentRect().w > 0 && pinnedGlow->contentRect().h > 0;
	if(pinnedVisible)
	{
		// 呼吸：1.6 秒一个周期，透明度在 165–255 之间
		constexpr uint32_t period = 1600;
		double phase = double(highlightTime % period) / period;
		auto alpha = static_cast<uint8_t>(165 + 90 * (0.5 - 0.5 * std::cos(2 * M_PI * phase)));

		if(dimPinned)
			to.drawColorBlended(pos, ColorRGBA(12, 14, 20, 110));
		if(auto rect = findRect(pinnedStructure))
		{
			rect->CShowableAnim::show(to);
			drawGlow(to, rect->pos, pinnedGlow, alpha);
		}
		else if(pinnedGhost)
		{
			pinnedGhost->show(to);
			drawGlow(to, pinnedGhost->pos, pinnedGlow, alpha);
		}
	}

	// 鼠标悬停：只加光晕，不压暗
	if(selectedBuilding && selectedBuilding->highlight && selectedBuilding->str != pinnedStructure)
		drawGlow(to, selectedBuilding->pos, selectedBuilding->highlight, 210);
}

void CCastleBuildings::drawScaledScene(Canvas & to)
{
	// 离屏画布从屏幕原点盖到画面右下角，子控件照旧按自己的（原图）坐标画；再把画面那一块放大贴到目标区域
	const Point need = pos.bottomRight();
	if(!sceneCanvas || sceneCanvas->getRenderArea().dimensions() != need * ENGINE->screenHandler().getScalingFactor())
		sceneCanvas = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(need));

	CIntObject::show(*sceneCanvas);
	drawHighlights(*sceneCanvas);
	bool showTextOverlay = (ENGINE->isKeyboardAltDown() || ENGINE->input().getNumTouchFingers() == 2) && settings["general"]["enableOverlay"].Bool();
	if(showTextOverlay)
		drawOverlays(*sceneCanvas, buildings);

	Canvas source(*sceneCanvas, pos);
	to.drawScaled(source, sceneTarget.topLeft(), sceneTarget.dimensions(), true);
}

void CCastleBuildings::showAll(Canvas & to)
{
	if(sceneTarget.w > 0 && sceneTarget.h > 0)
	{
		drawScaledScene(to);
		return;
	}
	CIntObject::showAll(to);
	drawHighlights(to);
}

void CCastleBuildings::show(Canvas & to)
{
	if(sceneTarget.w > 0 && sceneTarget.h > 0)
	{
		drawScaledScene(to);
		return;
	}
	CIntObject::show(to);
	drawHighlights(to);

	bool showTextOverlay = (ENGINE->isKeyboardAltDown() || ENGINE->input().getNumTouchFingers() == 2) && settings["general"]["enableOverlay"].Bool();
	if(showTextOverlay)
		drawOverlays(to, buildings);
}

void CCastleBuildings::addBuilding(BuildingID building)
{
	//FIXME: implement faster method without complete recreation of town
	BuildingID base = town->getTown()->buildings.at(building)->getBase();

	recreate();

	auto & structures = groups.at(base);

	for(auto buildingRect : buildings)
	{
		if(vstd::contains(structures, buildingRect->str))
		{
			//reset animation
			if(structures.size() == 1)
				buildingRect->stateTimeCounter = 0; // transparency -> fully visible stage
			else
				buildingRect->stateTimeCounter = CBuildingRect::BUILDING_APPEAR_TIMEPOINT; // already in fully visible stage
			break;
		}
	}
}

void CCastleBuildings::removeBuilding(BuildingID building)
{
	//FIXME: implement faster method without complete recreation of town
	recreate();
}

const CGHeroInstance * CCastleBuildings::getHero()
{
	if(town->getVisitingHero())
		return town->getVisitingHero();
	else
		return town->getGarrisonHero();
}

void CCastleBuildings::buildingClicked(BuildingID building)
{
	std::vector<BuildingID> buildingsToTest;

	for(BuildingID buildingToEnter = building;;)
	{
		const auto &b = town->getTown()->buildings.find(buildingToEnter)->second;

		buildingsToTest.push_back(buildingToEnter);
		if (!b->upgrade.hasValue())
			break;

		buildingToEnter = b->upgrade;
	}

	for(BuildingID buildingToEnter : std::views::reverse(buildingsToTest))
	{
		if (buildingTryActivateCustomUI(buildingToEnter, building))
			return;
	}

	enterBuilding(building);
}

bool CCastleBuildings::buildingTryActivateCustomUI(BuildingID buildingToTest, BuildingID buildingTarget)
{
	logGlobal->trace("You've clicked on %d", (int)buildingToTest.toEnum());
	const auto & b = town->getTown()->buildings.at(buildingToTest);

	// 修仙宗门：修炼院开培养窗口，藏经阁（法师公会位）开研究窗口
	if (CultivationLogic::isCultivationTown(town) && town->getOwner() == GAME->interface()->playerID)
	{
		auto cultivation = CultivationLogic::rules(*GAME->interface()->cb);
		if (vstd::contains(cultivation->trainingHall, buildingToTest))
		{
			ENGINE->windows().createAndPushWindow<CultivationTrainingWindow>(town);
			return true;
		}
		if (vstd::contains(cultivation->library, buildingToTest))
		{
			// 藏经阁：有水墨传承谱布局时开整屏传承谱（2026-12-19），否则开原来的研究窗口
			if(!CInkResearchWindow::open(town))
				ENGINE->windows().createAndPushWindow<CultivationResearchWindow>(town);
			return true;
		}
	}

	if (town->getWarMachineInBuilding(buildingToTest).hasValue())
	{
		enterBlacksmith(buildingTarget, town->getWarMachineInBuilding(buildingToTest));
		return true;
	}

	if (!b->marketModes.empty())
	{
		switch (*b->marketModes.begin())
		{
			case EMarketMode::CREATURE_UNDEAD:
				ENGINE->windows().createAndPushWindow<CTransformerWindow>(town, getHero(), nullptr);
				return true;

			case EMarketMode::RESOURCE_SKILL:
				if (getHero())
					ENGINE->windows().createAndPushWindow<CUniversityWindow>(getHero(), buildingTarget, town, nullptr);
				return true;

			case EMarketMode::RESOURCE_RESOURCE:
				// can't use allied marketplace
				if (town->getOwner() == GAME->interface()->playerID)
				{
					if(!CInkMarketWindow::open(town, getHero(), nullptr, *b->marketModes.begin()))
						ENGINE->windows().createAndPushWindow<CMarketWindow>(town, getHero(), nullptr, *b->marketModes.begin());
					return true;
				}
				else
					return false;
			default:
				if(getHero())
					ENGINE->windows().createAndPushWindow<CMarketWindow>(town, getHero(), nullptr, *b->marketModes.begin());
				else
				{
					MetaString message = MetaString::createFromTextID("core.genrltxt.273"); //Only visiting heroes may use the %s.
					message.replaceTextID(b->getNameTextID());
					GAME->interface()->showInfoDialog(message.toString(&GAME->translator()));
				}
				return true;
		}
	}

	if (town->rewardableBuildings.count(buildingToTest) && town->getTown()->buildings.at(buildingToTest)->manualHeroVisit)
	{
		enterRewardable(buildingToTest);
		return true;
	}

	if (buildingToTest.isDwelling())
	{
		enterDwelling((BuildingID::getLevelIndexFromDwelling(buildingToTest)));
		return true;
	}
	else
	{
		switch(buildingToTest.toEnum())
		{
		case BuildingID::MAGES_GUILD_1:
		case BuildingID::MAGES_GUILD_2:
		case BuildingID::MAGES_GUILD_3:
		case BuildingID::MAGES_GUILD_4:
		case BuildingID::MAGES_GUILD_5:
				enterMagesGuild();
				return true;

		case BuildingID::TAVERN:
				GAME->interface()->showTavernWindow(town, nullptr, QuestionID::NONE);
				return true;

		case BuildingID::SHIPYARD:
				if(town->shipyardStatus() == IBoatGenerator::GOOD)
				{
					GAME->interface()->showShipyardDialog(town);
					return true;
				}
				else if(town->shipyardStatus() == IBoatGenerator::BOAT_ALREADY_BUILT)
				{
					GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[51]);
					return true;
				}
				return false;

		case BuildingID::FORT:
		case BuildingID::CITADEL:
		case BuildingID::CASTLE:
				ENGINE->windows().createAndPushWindow<CFortScreen>(town);
				return true;

		case BuildingID::VILLAGE_HALL:
		case BuildingID::CITY_HALL:
		case BuildingID::TOWN_HALL:
		case BuildingID::CAPITOL:
				enterTownHall();
				return true;

		case BuildingID::SHIP:
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[51]); //Cannot build another boat
			return true;

		case BuildingID::SPECIAL_1:
		case BuildingID::SPECIAL_2:
		case BuildingID::SPECIAL_3:
		case BuildingID::SPECIAL_4:
				switch (b->subId)
				{
				case BuildingSubID::MYSTIC_POND:
						enterFountain(buildingToTest, b->subId, buildingTarget);
						return true;

				case BuildingSubID::CASTLE_GATE:
						if (GAME->interface()->makingTurn)
						{
							enterCastleGate(buildingToTest);
							return true;
						}
						return false;

				case BuildingSubID::PORTAL_OF_SUMMONING:
						if (town->creatures[town->getTown()->creatures.size()].second.empty())//No creatures
							GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("core.tcommand.30"));
						else
							enterDwelling(town->getTown()->creatures.size());
						return true;

				case BuildingSubID::BANK:
						enterBank(buildingTarget);
						return true;
				}
		}
	}

	for (auto const & bonus : b->buildingBonuses)
	{
		if (bonus->type == BonusType::THIEVES_GUILD_ACCESS)
		{
			enterAnyThievesGuild();
			return true;
		}
	}
	return false;
}

void CCastleBuildings::enterRewardable(BuildingID building)
{
	if (town->getVisitingHero() == nullptr)
	{
		MetaString message;
		message.appendTextID("core.genrltxt.273"); // only visiting heroes may visit %s
		message.replaceTextID(town->getTown()->buildings.at(building)->getNameTextID());

		GAME->interface()->showInfoDialog(message.toString(&GAME->translator()));
	}
	else
	{
		if (town->rewardableBuildings.at(building)->wasVisited(town->getVisitingHero()))
			enterBuilding(building);
		else
			GAME->interface()->cb->visitTownBuilding(town, building);
	}
}

void CCastleBuildings::enterBlacksmith(BuildingID building, ArtifactID artifactID)
{
	const CGHeroInstance *hero = town->getVisitingHero();
	if(!hero)
	{
		MetaString message = MetaString::createFromTextID("core.genrltxt.273"); //Only visiting heroes may use the %s.
		message.replaceTextID(town->getTown()->buildings.at(building)->getNameTextID());
		GAME->interface()->showInfoDialog(message.toString(&GAME->translator()));
		return;
	}
	auto art = artifactID.toArtifact();

	int price = art->getPrice();
	ArtifactID existingArtifact = hero->getReplacedWarMachine(artifactID);

	bool canAfford = GAME->interface()->cb->getResourceAmount(EGameResID::GOLD) >= price;
	bool hasSameMachine = existingArtifact.hasValue() && existingArtifact == artifactID;
	bool possible = canAfford && !hasSameMachine;

	ENGINE->windows().createAndPushWindow<CBlacksmithDialog>(possible, artifactID, existingArtifact, hero->id);
}

void CCastleBuildings::enterBuilding(BuildingID building)
{
	std::vector<std::shared_ptr<CComponent>> comps(1, std::make_shared<CComponent>(ComponentType::BUILDING, BuildingTypeUniqueID(town->getFactionID(), building)));
	GAME->interface()->showInfoDialog( town->getTown()->buildings.find(building)->second->getDescriptionTranslated(), comps);
}

void CCastleBuildings::enterCastleGate(BuildingID building)
{
	if (!town->getVisitingHero())
	{
		GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[126]);
		return;//only visiting hero can use castle gates
	}
	std::vector <int> availableTowns;
	std::vector<std::shared_ptr<IImage>> images;
	std::vector <const CGTownInstance*> Towns = GAME->interface()->localState->getOwnedTowns();
	for(auto & Town : Towns)
	{
		const CGTownInstance *t = Town;
		if (t->id != this->town->id && t->getVisitingHero() == nullptr && //another town, empty and this is
			t->getFactionID() == town->getFactionID() && //the town of the same faction
			t->hasBuilt(BuildingSubID::CASTLE_GATE)) //and the town has a castle gate
		{
			availableTowns.push_back(t->id.getNum());//add to the list
			if(settings["general"]["enableUiEnhancements"].Bool())
			{
				auto image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("ITPA"), SectTownIcons::frame(t, false) + 2, 0, EImageBlitMode::OPAQUE);
				image->scaleTo(Point(35, 23), EScalingAlgorithm::NEAREST);
				images.push_back(image);
			}
		}
	}

	auto gateIcon = std::make_shared<CAnimImage>(town->getTown()->clientInfo.buildingsIcons, building.getNum());//will be deleted by selection window
	auto wnd = std::make_shared<CObjectListWindow>(availableTowns, gateIcon, LIBRARY->generaltexth->translate("core.jktext.40"), LIBRARY->generaltexth->translate("core.jktext.41"), [availableTowns](int index){
		GAME->interface()->castleInt->castleTeleport(availableTowns[index]);
	}, 0, images);
	wnd->onPopup = [availableTowns](int index) { CRClickPopup::createAndPush(GAME->interface()->cb->getObjInstance(ObjectInstanceID(availableTowns[index])), ENGINE->getCursorPosition()); };
	ENGINE->windows().pushWindow(wnd);
}

void CCastleBuildings::enterDwelling(int level)
{
	if (level < 0 || level >= town->creatures.size() || town->creatures[level].second.empty())
	{
		assert(0);
		logGlobal->error("Attempt to enter into invalid dwelling of level %d in town %s (%s)", level, GAME->translator().translate(town->getNameTextID()), town->getFaction()->getNameTranslated());
		return;
	}

	auto recruitCb = [this, level](CreatureID id, int count)
	{
		GAME->interface()->cb->recruitCreatures(town, town->getUpperArmy(), id, count, level);
	};
	ENGINE->windows().createAndPushWindow<CRecruitmentWindow>(town, level, town->getUpperArmy(), recruitCb, nullptr, -87);
}

void CCastleBuildings::enterToTheQuickRecruitmentWindow()
{
	const auto beginIt = town->creatures.cbegin();
	const auto afterLastIt = town->creatures.size() > town->getTown()->creatures.size()
		? std::next(beginIt, town->getTown()->creatures.size())
		: town->creatures.cend();
	const auto hasSomeoneToRecruit = std::any_of(beginIt, afterLastIt,
		[](const auto & creatureInfo) { return creatureInfo.first > 0; });
	if(hasSomeoneToRecruit)
		ENGINE->windows().createAndPushWindow<QuickRecruitmentWindow>(town, pos);
	else
		CInfoWindow::showInfoDialog(LIBRARY->generaltexth->translate("vcmi.townHall.noCreaturesToRecruit"), {});
}

void CCastleBuildings::enterFountain(const BuildingID & building, BuildingSubID::EBuildingSubID subID, BuildingID upgrades)
{
	std::vector<std::shared_ptr<CComponent>> comps(1, std::make_shared<CComponent>(ComponentType::BUILDING, BuildingTypeUniqueID(town->getFactionID(), building)));
	MetaString descr = MetaString::createFromTextID(town->getTown()->buildings.at(building)->getDescriptionTextID());

	bool isMysticPondOrItsUpgrade = subID == BuildingSubID::MYSTIC_POND
		|| (upgrades != BuildingID::NONE
			&& town->getTown()->buildings.at(BuildingID(upgrades))->subId == BuildingSubID::MYSTIC_POND);

	if(upgrades != BuildingID::NONE && upgrades != building)
	{
		descr.appendRawString("\n\n");
		descr.appendTextID(town->getTown()->buildings.at(BuildingID(upgrades))->getDescriptionTextID());
	}

	if(isMysticPondOrItsUpgrade) //for vanila Rampart like towns
	{
		descr.appendRawString("\n\n");
		if(town->bonusValue.first == 0) //Mystic Pond produced nothing;
			descr.appendTextID("core.genrltxt.677");
		else //Mystic Pond produced something;
		{
			descr.appendTextID("core.genrltxt.678");
			descr.replaceName(GameResID(town->bonusValue.first));
			descr.replaceNumber(town->bonusValue.second);
		}
	}
	GAME->interface()->showInfoDialog(descr.toString(&GAME->translator()), comps);
}

void CCastleBuildings::enterMagesGuild()
{
	const CGHeroInstance *hero = getHero();

	// hero doesn't have spellbok
	// or it is not our turn and we can't make actions
	// 修仙宗门的藏经阁不卖法术书（《英雄技能体系 v0.1》B2），直接进藏经阁
	if(hero && !hero->hasSpellbook() && GAME->interface()->makingTurn && !CultivationLogic::isCultivationTown(town))
	{
		if(hero->isCampaignYog())
		{
			// "Yog has given up magic in all its forms..."
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[736]);
		}
		else if(GAME->interface()->cb->getResourceAmount(EGameResID::GOLD) < 500) //not enough gold to buy spellbook
		{
			openMagesGuild();
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[213]);
		}
		else
		{
			CFunctionList<void()> onYes = [this](){ openMagesGuild(); };
			CFunctionList<void()> onNo = onYes;
			onYes += [hero](){ GAME->interface()->cb->buyArtifact(hero, ArtifactID::SPELLBOOK); };
			std::vector<std::shared_ptr<CComponent>> components(1, std::make_shared<CComponent>(ComponentType::ARTIFACT, ArtifactID(ArtifactID::SPELLBOOK)));

			GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->allTexts[214], onYes, onNo, components);
		}
	}
	else
	{
		openMagesGuild();
	}
}

void CCastleBuildings::enterTownHall()
{
	if(town->getVisitingHero() && town->getVisitingHero()->hasArt(ArtifactID::GRAIL) &&
		!town->hasBuilt(BuildingID::GRAIL)) //hero has grail, but town does not have it
	{
		if(!vstd::contains(town->forbiddenBuildings, BuildingID::GRAIL))
		{
			GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->allTexts[597], //Do you wish this to be the permanent home of the Grail?
										[&](){ GAME->interface()->cb->buildBuilding(town, BuildingID::GRAIL); },
										[&](){ openTownHall(); });
		}
		else
		{
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[673]);
			assert(ENGINE->windows().topWindow<CInfoWindow>() != nullptr);
			ENGINE->windows().topWindow<CInfoWindow>()->buttons[0]->addCallback(std::bind(&CCastleBuildings::openTownHall, this));
		}
	}
	else
	{
		openTownHall();
	}
}

void CCastleBuildings::openMagesGuild()
{
	auto mageGuildBackground = GAME->interface()->castleInt->town->getTown()->clientInfo.guildBackground;
	assert(mageGuildBackground.size() == 1 || mageGuildBackground.size() == GAME->interface()->castleInt->town->getTown()->mageLevel);
	auto selectedMageGuildBackground = mageGuildBackground.size() == 1 ? mageGuildBackground[0] : mageGuildBackground[town->mageGuildLevel() - 1];

	ENGINE->windows().createAndPushWindow<CMageGuildScreen>(GAME->interface()->castleInt, selectedMageGuildBackground);
}

void CCastleBuildings::openTownHall()
{
	// 水墨营建页（townWindows.json "hall"."ink"）：只在宗门主界面里开，要用它的建筑画面
	const JsonNode & inkHall = townLayout("hall")["ink"];
	if(inkHall.isStruct() && GAME->interface()->castleInt)
	{
		ENGINE->windows().createAndPushWindow<CInkHallWindow>(GAME->interface()->castleInt, town, inkHall);
		return;
	}
	ENGINE->windows().createAndPushWindow<CHallInterface>(town);
}

void CCastleBuildings::enterAnyThievesGuild()
{
	std::vector<const CGTownInstance*> towns = GAME->interface()->cb->getTownsInfo(true);
	for(auto & ownedTown : towns)
	{
		if(ownedTown->hasBuilt(BuildingID::TAVERN))
		{
			GAME->interface()->showThievesGuildWindow(ownedTown);
			return;
		}
	}
	GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.adventureMap.noTownWithTavern"));
}

void CCastleBuildings::enterBank(BuildingID building)
{
	std::vector<std::shared_ptr<CComponent>> components;
	if(town->bonusValue.second > 0)
	{
		components.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE_PER_DAY, GameResID(GameResID::GOLD), -500));
		GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.townStructure.bank.payBack"), components);
	}
	else{
	
		components.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE, GameResID(GameResID::GOLD), 2500));
		GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->translate("vcmi.townStructure.bank.borrow"), [this, building](){ GAME->interface()->cb->visitTownBuilding(town, building); }, nullptr, components);
	}
}

void CCastleBuildings::enterAnyMarket()
{
	if(town->hasBuilt(BuildingID::MARKETPLACE))
	{
		if(!CInkMarketWindow::open(town, nullptr, nullptr, EMarketMode::RESOURCE_RESOURCE))
			ENGINE->windows().createAndPushWindow<CMarketWindow>(town, nullptr, nullptr, EMarketMode::RESOURCE_RESOURCE);
		return;
	}

	std::vector<const CGTownInstance*> towns = GAME->interface()->cb->getTownsInfo(true);
	for(auto & town : towns)
	{
		if(town->hasBuilt(BuildingID::MARKETPLACE))
		{
			if(!CInkMarketWindow::open(town, nullptr, nullptr, EMarketMode::RESOURCE_RESOURCE))
				ENGINE->windows().createAndPushWindow<CMarketWindow>(town, nullptr, nullptr, EMarketMode::RESOURCE_RESOURCE);
			return;
		}
	}
	GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.adventureMap.noTownWithMarket"));
}

CCreaInfo::CCreaInfo(Point position, const CGTownInstance * Town, int Level, bool compact, bool _showAvailable):
	town(Town),
	level(Level),
	showAvailable(_showAvailable)
{
	OBJECT_CONSTRUCTION;
	pos += position;

	if(town->creatures.size() <= level || town->creatures[level].second.empty())
	{
		level = -1;
		return;//No creature
	}
	addUsedEvents(LCLICK | SHOW_POPUP | HOVER);

	creature = town->creatures[level].second.back();

	picture = std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), creature.toEntity(LIBRARY)->getIconIndex(), 0, 8, 0);

	std::string value;
	if(showAvailable)
		value = std::to_string(town->creatures[level].first);
	else
		value = std::string("+") + std::to_string(town->creatureGrowth(level));

	// 布局 "screen"."creatureTextColor"：增长 / 可招数字的颜色（青金面板的格子是浅色，要用深色字）
	const ColorRGBA textColor = WidgetLayout::color(townLayout("screen")["creatureTextColor"], Colors::WHITE);
	if(compact)
	{
		label = std::make_shared<CLabel>(40, 32, FONT_TINY, ETextAlignment::BOTTOMRIGHT, textColor, value);
		pos.x += 8;
		pos.w = 32;
		pos.h = 32;
	}
	else
	{
		label = std::make_shared<CLabel>(24, 40, FONT_SMALL, ETextAlignment::CENTER, textColor, value);
		pos.w = 48;
		pos.h = 48;
	}
}

void CCreaInfo::update()
{
	if(label)
	{
		std::string value;
		if(showAvailable)
			value = std::to_string(town->creatures[level].first);
		else
			value = std::string("+") + std::to_string(town->creatureGrowth(level));

		if(value != label->getText())
			label->setText(value);
	}
}

void CCreaInfo::hover(bool on)
{
	MetaString message;
	if(settings["general"]["enableUiEnhancements"].Bool())
	{
		const auto available = town->creatures[level].first;
		message.appendTextID("vcmi.townWindow.availableCreatures");
		message.replaceNumber(available);
		message.replaceName(creature, available);
		message.replaceNumber(town->creatureGrowth(level));
	}
	else
	{
		message.appendTextID("core.genrltxt.588");
		message.replaceNameSingular(creature);
	}

	if(on)
	{
		ENGINE->statusbar()->write(message.toString(&GAME->translator()));
	}
	else
	{
		ENGINE->statusbar()->clearIfMatching(message.toString(&GAME->translator()));
	}
}

void CCreaInfo::clickPressed(const Point & cursorPosition)
{
	if(ENGINE->isKeyboardCtrlDown() || ENGINE->isKeyboardAltDown()) // fast buy (HD mod)
	{
		for(int i=0; i<town->creatures.size(); i++)
		{
			if(level >= 0 && i != level)
				continue;

			si32 amount = town->creatures[i].first;
			auto creatureId = ENGINE->isKeyboardCtrlDown() ? town->creatures[i].second.back() : town->creatures[i].second.front();
			si32 maxAmount = creatureId.toCreature()->maxAmount(GAME->interface()->cb->getResourceAmount());
			vstd::amin(maxAmount, amount);

			if(maxAmount > 0)
				GAME->interface()->cb->recruitCreatures(town, town->getUpperArmy(), creatureId, maxAmount, level);
			return;
		}
	}

	int offset = GAME->interface()->castleInt? (-87) : 0;
	auto recruitCb = [this](CreatureID id, int count)
	{
		GAME->interface()->cb->recruitCreatures(town, town->getUpperArmy(), id, count, level);
	};
	ENGINE->windows().createAndPushWindow<CRecruitmentWindow>(town, level, town->getUpperArmy(), recruitCb, nullptr, offset);
}

std::string CCreaInfo::genGrowthText()
{
	GrowthInfo gi = town->getGrowthInfo(level);
	MetaString descr;
	descr.appendTextID("core.genrltxt.589");
	descr.replaceNameSingular(creature);
	descr.replaceNumber(gi.totalGrowth());

	for(const GrowthInfo::Entry & entry : gi.entries)
	{
		descr.appendEOL();
		descr.appendRawString(entry.description);
	}

	return descr.toString(&GAME->translator());
}

void CCreaInfo::showPopupWindow(const Point & cursorPosition)
{
	if (showAvailable)
		ENGINE->windows().createAndPushWindow<CDwellingInfoBox>(ENGINE->screenDimensions().x / 2, ENGINE->screenDimensions().y / 2, town, level);
	else
		CRClickPopup::createAndPush(genGrowthText(), std::make_shared<CComponent>(ComponentType::CREATURE, creature));
}

bool CCreaInfo::getShowAvailable()
{
	return showAvailable;
}

CTownInfo::CTownInfo(int posX, int posY, const CGTownInstance * Town, bool townHall)
	: town(Town),
	building(nullptr)
{
	OBJECT_CONSTRUCTION;
	addUsedEvents(SHOW_POPUP | HOVER);
	pos.x += posX;
	pos.y += posY;
	int buildID;

	if(townHall)
	{
		buildID = 10 + town->hallLevel();
		picture = std::make_shared<CAnimImage>(AnimationPath::builtin("ITMTL.DEF"), town->hallLevel());
	}
	else
	{
		buildID = 6 + town->fortLevel();
		if(buildID == 6)
			return;//FIXME: suspicious statement, fix or comment
		picture = std::make_shared<CAnimImage>(AnimationPath::builtin("ITMCL.DEF"), town->fortLevel()-1);
	}
	building = town->getTown()->buildings.at(BuildingID(buildID)).get();
	pos = picture->pos;
}

void CTownInfo::hover(bool on)
{
	if(on)
	{
		if(building )
			ENGINE->statusbar()->write(building->getNameTranslated());
	}
	else
	{
		ENGINE->statusbar()->clear();
	}
}

void CTownInfo::showPopupWindow(const Point & cursorPosition)
{
	if(building)
	{
		auto c =  std::make_shared<CComponent>(ComponentType::BUILDING, BuildingTypeUniqueID(building->town->faction->getId(), building->bid));
		CRClickPopup::createAndPush(CInfoWindow::genText(building->getNameTranslated(), building->getDescriptionTranslated()), c);
	}
}


namespace
{
	// 建筑列表的配色：与水墨画面搭配的暗底暖金；布局 townWindows.json 的 "buildingList"."colors" 可逐项改
	ColorRGBA listColor(const char * key, const ColorRGBA & fallback)
	{
		return WidgetLayout::color(townLayout("buildingList")["colors"][key], fallback);
	}
	const ColorRGBA LIST_BACKGROUND(26, 24, 22, 255);
	const ColorRGBA LIST_FRAME(150, 122, 64, 255);
	const ColorRGBA LIST_TITLE(240, 220, 160, 255);
	const ColorRGBA LIST_HEADER(160, 140, 100, 255);
	const ColorRGBA LIST_BUILT(235, 230, 220, 255);
	const ColorRGBA LIST_AVAILABLE(240, 200, 90, 255);
	const ColorRGBA LIST_LOCKED(130, 125, 118, 255);
	const ColorRGBA LIST_HOVER(58, 50, 38, 255);
	const ColorRGBA LIST_SELECTED(110, 82, 30, 255);
	const ColorRGBA LIST_SELECTED_FRAME(240, 200, 110, 255);

	std::string listText(const std::string & key)
	{
		return LIBRARY->generaltexth->translate("vcmi.townWindow.buildingList." + key);
	}

	// 0：已建；1：可建造（含缺资源、今日已建过）；2：未解锁
	int entryGroup(const CTownBuildingList::Entry & entry)
	{
		if(entry.built)
			return 0;
		if(entry.state == EBuildingState::ALLOWED || entry.state == EBuildingState::NO_RESOURCES || entry.state == EBuildingState::CANT_BUILD_TODAY)
			return 1;
		return 2;
	}

	ColorRGBA entryColor(const CTownBuildingList::Entry & entry)
	{
		switch(entryGroup(entry))
		{
			case 0: return listColor("built", LIST_BUILT);
			case 1: return listColor("available", LIST_AVAILABLE);
			default: return listColor("locked", LIST_LOCKED);
		}
	}

	std::string entryBadge(const CTownBuildingList::Entry & entry)
	{
		if(entry.built)
			return entry.next && entry.state == EBuildingState::ALLOWED ? listText("badge.upgrade") : "";
		switch(entry.state)
		{
			case EBuildingState::ALLOWED: return listText("badge.build");
			case EBuildingState::NO_RESOURCES: return listText("badge.noResources");
			case EBuildingState::CANT_BUILD_TODAY: return listText("badge.builtToday");
			default: return "";
		}
	}
}

CTownBuildingList::CItem::CItem(CTownBuildingList * owner, size_t index, const Rect & position):
	CIntObject(LCLICK | HOVER | SHOW_POPUP, position.topLeft()),
	owner(owner),
	index(index)
{
	OBJECT_CONSTRUCTION;
	pos.w = position.w;
	pos.h = position.h;

	const auto & entry = owner->entries.at(index);
	const JsonNode & listLayout = townLayout("buildingList");
	const int indent = listLayout["itemIndent"].isNull() ? 8 : listLayout["itemIndent"].Integer();
	// 布局 "badgeReserve"：名字右边给“可建 / 今日已建”留的宽度（条目收窄后可以少留一点，免得名字被截断）
	const int badgeReserve = listLayout["badgeReserve"].isNull() ? 44 : listLayout["badgeReserve"].Integer();
	name = std::make_shared<CLabel>(indent, pos.h / 2, FONT_SMALL, ETextAlignment::CENTERLEFT, entryColor(entry), entry.building->getNameTranslated(), pos.w - badgeReserve - indent);
	auto badgeText = entryBadge(entry);
	if(!badgeText.empty())
		badge = std::make_shared<CLabel>(pos.w - 6, pos.h / 2, FONT_TINY, ETextAlignment::CENTERRIGHT, entryColor(entry), badgeText);
}

void CTownBuildingList::CItem::hover(bool on)
{
	if(on)
		ENGINE->statusbar()->write(owner->statusText(owner->entries.at(index)));
	else
		ENGINE->statusbar()->clear();
	redraw();
}

void CTownBuildingList::CItem::clickPressed(const Point & cursorPosition)
{
	// 第一次点：高亮；再点同一行：进入建筑或打开建造确认框
	if(owner->selected == static_cast<int>(index))
		owner->activateEntry(static_cast<int>(index));
	else
		owner->select(static_cast<int>(index));
}

void CTownBuildingList::CItem::showPopupWindow(const Point & cursorPosition)
{
	const auto & entry = owner->entries.at(index);
	if(entry.built)
	{
		auto c = std::make_shared<CComponent>(ComponentType::BUILDING, BuildingTypeUniqueID(entry.building->town->faction->getId(), entry.building->bid));
		CRClickPopup::createAndPush(CInfoWindow::genText(entry.building->getNameTranslated(), entry.building->getDescriptionTranslated()), c);
	}
	else
		ENGINE->windows().createAndPushWindow<CBuildWindow>(owner->town, entry.building, entry.state, true);
}

void CTownBuildingList::CItem::showAll(Canvas & to)
{
	// 有列表底图时：常态不填色（露出底图），悬停、选中用半透明色叠上去；没有底图时同原来，整块填色
	const bool skinned = owner->background != nullptr;
	const auto fill = [&](const ColorRGBA & color)
	{
		if(skinned)
			to.drawColorBlended(pos, color);
		else
			to.drawColor(pos, color);
	};
	if(owner->selected == static_cast<int>(index))
	{
		fill(listColor("selected", LIST_SELECTED));
		to.drawBorder(pos, listColor("selectedFrame", LIST_SELECTED_FRAME));
	}
	else if(isHovered())
		fill(listColor("hover", LIST_HOVER));
	else if(!skinned)
		to.drawColor(pos, listColor("background", LIST_BACKGROUND));
	CIntObject::showAll(to);
}

CTownBuildingList::CToggle::CToggle(CTownBuildingList * owner, const Rect & position):
	CIntObject(LCLICK | HOVER, position.topLeft()),
	owner(owner)
{
	OBJECT_CONSTRUCTION;
	pos.w = position.w;
	pos.h = position.h;
	label = std::make_shared<CLabel>(pos.w / 2, pos.h / 2, FONT_SMALL, ETextAlignment::CENTER, listColor("title", LIST_TITLE), listText("toggle.open"));
}

void CTownBuildingList::CToggle::clickPressed(const Point & cursorPosition)
{
	owner->setExpanded(!owner->expanded);
	label->setText(listText(owner->expanded ? "toggle.close" : "toggle.open"));
}

void CTownBuildingList::CToggle::hover(bool on)
{
	if(on)
		ENGINE->statusbar()->write(listText("title"));
	else
		ENGINE->statusbar()->clear();
}

void CTownBuildingList::CToggle::showAll(Canvas & to)
{
	to.drawColor(pos, listColor("background", LIST_BACKGROUND));
	to.drawBorder(pos, listColor("frame", LIST_FRAME));
	CIntObject::showAll(to);
}

CTownBuildingList::CTownBuildingList(const CGTownInstance * town, CCastleBuildings * scene, const Rect & panel, bool overlay):
	CIntObject(0, panel.topLeft()),
	town(town),
	scene(scene),
	overlayMode(overlay),
	expanded(!overlay),
	selected(-1)
{
	pos.w = panel.w;
	pos.h = panel.h;

	if(overlayMode)
	{
		OBJECT_CONSTRUCTION;
		toggle = std::make_shared<CToggle>(this, Rect(4, 4, 56, 20));
	}
	else if(townLayout("buildingList")["background"].isString())
	{
		OBJECT_CONSTRUCTION;
		background = std::make_shared<CPicture>(ImagePath::fromJson(townLayout("buildingList")["background"]), Point(0, 0));
	}

	scene->onPinCleared = [this](){ onPinCleared(); };
	update();
	setExpanded(expanded);
}

void CTownBuildingList::collectEntries()
{
	entries = collect(town, scene);
	std::stable_sort(entries.begin(), entries.end(), [](const Entry & a, const Entry & b)
	{
		return entryGroup(a) < entryGroup(b);
	});
}

std::vector<CTownBuildingList::Entry> CTownBuildingList::collect(const CGTownInstance * town, const CCastleBuildings * scene)
{
	std::vector<Entry> entries;
	for(const auto & row : town->getTown()->clientInfo.hallSlots)
	{
		for(const auto & slot : row)
		{
			// 与大殿建造窗口相同的规则：取槽位中第一个未建的普通建筑；已建的记录最高一档
			Entry entry;
			entry.slot = slot;
			for(const auto & bid : slot)
			{
				if(!bid.hasValue() || !town->getTown()->buildings.count(bid))
					continue;
				const CBuilding * current = town->getTown()->buildings.at(bid).get();
				if(town->hasBuilt(bid))
				{
					entry.building = current;
					entry.built = true;
				}
				else if(current->mode == CBuilding::BUILD_NORMAL)
				{
					if(entry.built)
						entry.next = current;
					else
						entry.building = current;
					break;
				}
			}
			if(!entry.building)
				continue;

			const CBuilding * stateTarget = entry.built ? entry.next : entry.building;
			if(stateTarget)
				entry.state = GAME->interface()->cb->canBuildStructure(town, stateTarget->bid);
			if(entry.state >= EBuildingState::BUILDING_ERROR)
				entry.state = EBuildingState::FORBIDDEN;

			if(entry.built)
				entry.structure = scene->displayedStructure(entry.building);
			else
			{
				for(const auto & structure : town->getTown()->clientInfo.structures)
				{
					if(structure->building && structure->building->bid == entry.building->bid && !structure->hiddenUpgrade)
					{
						entry.structure = structure.get();
						break;
					}
				}
			}
			entries.push_back(entry);
		}
	}
	return entries;
}

void CTownBuildingList::rebuildItems()
{
	OBJECT_CONSTRUCTION;
	title.reset();
	headerIcons.clear();
	headers.clear();
	items.clear();
	const JsonNode & listLayout = townLayout("buildingList");
	// 布局 "itemInset"：条目（悬停 / 选中框）离列表左右边的距离；"headerX"：小标题（或小标题前小图）的横坐标。
	// 底图边框比原版宽时用它们把条目和小标题收进边框里面（只在非浮层模式用，浮层没有底图边框）
	const int itemInset = (!overlayMode && !listLayout["itemInset"].isNull()) ? listLayout["itemInset"].Integer() : 4;
	const int headerStart = (!overlayMode && !listLayout["headerX"].isNull()) ? listLayout["headerX"].Integer() : 8;

	const int titleHeight = overlayMode ? 30 : 32;
	const int headerHeight = 18;
	const int groupGap = 6;
	int groups = 0;
	for(int g = 0; g < 3; ++g)
		if(std::any_of(entries.begin(), entries.end(), [g](const Entry & e){ return entryGroup(e) == g; }))
			++groups;
	// 行高默认 20，条目太多时压缩，保证整列放得下
	int available = pos.h - titleHeight - groups * (headerHeight + groupGap) - 4;
	int rowHeight = entries.empty() ? 20 : std::clamp(available / static_cast<int>(entries.size()), 14, 20);

	if(!overlayMode)
		title = std::make_shared<CLabel>(pos.w / 2, 16, FONT_MEDIUM, ETextAlignment::CENTER, listColor("title", LIST_TITLE), listText("title"));

	static const std::array<std::string, 3> headerKeys = { "built", "available", "locked" };
	int y = titleHeight;
	int lastGroup = -1;
	for(size_t i = 0; i < entries.size(); ++i)
	{
		int group = entryGroup(entries[i]);
		if(group != lastGroup)
		{
			if(lastGroup != -1)
				y += groupGap;
			int headerX = headerStart;
			if(!overlayMode && listLayout["headerBullet"].isString())
			{
				auto bullet = std::make_shared<CPicture>(ImagePath::fromJson(listLayout["headerBullet"]), Point(headerStart, 0));
				bullet->moveBy(Point(0, y + (headerHeight - bullet->pos.h) / 2));
				headerX += bullet->pos.w + 4;
				headerIcons.push_back(bullet);
			}
			headers.push_back(std::make_shared<CLabel>(headerX, y + headerHeight / 2, FONT_TINY, ETextAlignment::CENTERLEFT, listColor("header", LIST_HEADER), listText(headerKeys[group])));
			y += headerHeight;
			lastGroup = group;
		}
		items.push_back(std::make_shared<CItem>(this, i, Rect(itemInset, y, pos.w - 2 * itemInset, rowHeight)));
		if(background)
			items.back()->setRedrawParent(true); // 半透明悬停色要连底图一起重画，不然越叠越深
		y += rowHeight;
	}
}

void CTownBuildingList::update()
{
	// 记住当前选中的槽位，重建后按槽位找回
	std::vector<BuildingID> selectedSlot;
	if(selected >= 0 && selected < static_cast<int>(entries.size()))
		selectedSlot = entries[selected].slot;

	collectEntries();
	rebuildItems();

	selected = -1;
	for(size_t i = 0; i < entries.size(); ++i)
		if(!selectedSlot.empty() && entries[i].slot == selectedSlot)
			selected = static_cast<int>(i);

	if(selected >= 0)
		scene->pinStructure(entries[selected].structure);
	else if(scene->getPinnedStructure())
		scene->pinStructure(nullptr);

	setExpanded(expanded);
}

void CTownBuildingList::setExpanded(bool on)
{
	expanded = on;
	if(background)
		background->setEnabled(expanded);
	if(title)
		title->setEnabled(expanded);
	for(auto & icon : headerIcons)
		icon->setEnabled(expanded);
	for(auto & header : headers)
		header->setEnabled(expanded);
	for(auto & item : items)
		item->setEnabled(expanded);

	if(overlayMode)
		scene->setBlockedArea(expanded ? pos : toggle->pos);
	redraw();
}

void CTownBuildingList::select(int index)
{
	selected = index;
	scene->pinStructure(entries.at(index).structure);
	ENGINE->statusbar()->write(statusText(entries.at(index)));
	redraw();
}

void CTownBuildingList::activateEntry(int index)
{
	const auto & entry = entries.at(index);
	if(entry.built)
		scene->buildingClicked(entry.building->bid);
	else
		ENGINE->windows().createAndPushWindow<CBuildWindow>(town, entry.building, entry.state, false);
}

void CTownBuildingList::onPinCleared()
{
	selected = -1;
	redraw();
}

std::string CTownBuildingList::statusText(const Entry & entry) const
{
	if(entry.built)
	{
		MetaString text = MetaString::createFromTextID("vcmi.townWindow.buildingList.hint.enter");
		text.replaceRawString(entry.building->getNameTranslated());
		return text.toString(&GAME->translator());
	}

	// 未建：沿用大殿窗口的状态提示
	MetaString text;
	if(entry.state == EBuildingState::PREREQUIRES || entry.state == EBuildingState::MISSING_BASE)
		text.appendTextID("core.hallinfo.5");
	else if(entry.state == EBuildingState::CANT_BUILD_TODAY)
		text.appendTextID("core.genrltxt.223");
	else
		text.appendTextID("core.hallinfo", static_cast<int>(entry.state));
	text.replaceTextID(entry.building->getNameTextID());
	return text.toString(&GAME->translator());
}

void CTownBuildingList::activate()
{
	// 从市场、建造框等子窗口回来时资源可能变了，重新计算可建状态
	update();
	CIntObject::activate();
}

void CTownBuildingList::showAll(Canvas & to)
{
	if(expanded && !background)
	{
		to.drawColor(pos, listColor("background", LIST_BACKGROUND));
		to.drawBorder(pos, listColor("frame", LIST_FRAME));
	}
	CIntObject::showAll(to);
}

void CTownBuildingList::show(Canvas & to)
{
	// 浮层模式下城镇画面每帧重绘，列表也必须每帧画在上面
	if(overlayMode)
		showAll(to);
	else
		CIntObject::show(to);
}

CCastleInterface::CCastleInterface(const CGTownInstance * Town, const CGTownInstance * from):
	CWindowObject(WidgetLayout::windowOptions(townLayout("screen"), PLAYER_COLORED | BORDERED)),
	town(Town)
{
	OBJECT_CONSTRUCTION;

	GAME->interface()->castleInt = this;
	addUsedEvents(KEYBOARD);

	const JsonNode & screenLayout = townLayout("screen");
	inkScreen = screenLayout["ink"].Bool();

	builds = std::make_shared<CCastleBuildings>(town);

	bool listBesideWindow = false;
	constexpr int listOutside = CTownBuildingList::PANEL_WIDTH + CTownBuildingList::PANEL_GAP + 14; // 14：窗口描边宽度
	if(inkScreen)
	{
		// 水墨整屏：窗口按布局尺寸（默认 1067×600）居中，画面放大铺在上部，其余界面件浮在画面上
		const Rect size = WidgetLayout::rect(screenLayout["size"], Rect(0, 0, 1067, 600));
		pos.w = size.w;
		pos.h = size.h;
		center();
		updateShadow();
	}
	else
	{
		panel = std::make_shared<CPicture>(ImagePath::builtin("TOWNSCRN"), 0, builds->pos.h);
		panel->setPlayerColor(GAME->interface()->playerID);
		pos.w = panel->pos.w;
		pos.h = builds->pos.h + panel->pos.h;
		center();

		// 建筑列表：屏幕够宽放在窗口左外侧（窗口整体右移让两者一起居中），否则收成画面左上角的浮层
		listBesideWindow = ENGINE->screenDimensions().x >= pos.w + 28 + listOutside;
		if(listBesideWindow)
			moveBy(Point(listOutside / 2, 0));
		updateShadow();
	}

	// 四周底纹：铺满整屏、排在最先画（child 的坐标按窗口原点算，所以用负偏移落到屏幕左上角）
	if(screenLayout["around"].isString())
	{
		around = std::make_shared<CFilledTexture>(ImagePath::fromJson(screenLayout["around"]),
			Rect(-pos.x, -pos.y, ENGINE->screenDimensions().x, ENGINE->screenDimensions().y));
		vstd::erase(children, around.get());
		children.insert(children.begin(), around.get());
	}
	// 窗口外框：{"image", "x", "y"}（窗口坐标，通常是负值，贴在窗口外沿），紧接四周底纹之后画，压在其余控件下面
	if(screenLayout["frame"]["image"].isString())
	{
		const JsonNode & frameLayout = screenLayout["frame"];
		frame = std::make_shared<CPicture>(ImagePath::fromJson(frameLayout["image"]), WidgetLayout::point(frameLayout, Point(-8, -8)));
		vstd::erase(children, frame.get());
		children.insert(children.begin() + (around ? 1 : 0), frame.get());
	}

	if(inkScreen)
	{
		// 画面：{"x","y","w","h"}（缺省铺满窗口宽、按原图比例定高），"dimPinned"：选中建筑时是否压暗其余部分
		const JsonNode & sceneLayout = screenLayout["scene"];
		const Rect sceneRect = WidgetLayout::rect(sceneLayout, Rect(0, 0, pos.w, pos.w * builds->pos.h / std::max(1, builds->pos.w)));
		builds->setSceneView(sceneRect + pos.topLeft(), sceneLayout["dimPinned"].Bool());
		// 顶栏、底栏等底图：[{"image","x","y"}]，压在驻军格、按钮下面
		for(const auto & node : screenLayout["backdrop"].Vector())
			if(auto picture = InkHud::Sprite::read(node).create())
				inkBackdrop.push_back(picture);
	}

	// 底部面板各控件的位置可由布局 "screen" 改（窗口坐标；不写时为原版位置）。
	// "garrisonOffset" 是下排（来访修士的兵）相对上排（驻守）的偏移，给负值即可把来访排到驻守上面
	const int garrisonGap = screenLayout["garrisonGap"].isNumber() ? static_cast<int>(screenLayout["garrisonGap"].Integer()) : 4;
	garr = std::make_shared<CGarrisonInt>(WidgetLayout::point(screenLayout["garrison"], Point(305, 387)), garrisonGap, WidgetLayout::point(screenLayout["garrisonOffset"], Point(0,96)), town->getUpperArmy(), town->getVisitingHero());
	garr->setRedrawParent(true);
	// 水墨兵格（格底按阶位换色、头像裁上半身），写法同大地图麾下栏
	if(screenLayout["garrisonSlots"].isStruct())
		garr->setInkStyle(screenLayout["garrisonSlots"]);

	heroes = std::make_shared<HeroSlots>(town, WidgetLayout::point(screenLayout["garrisonHero"], Point(241, 387)), WidgetLayout::point(screenLayout["visitingHero"], Point(241, 483)), garr, true);
	if(screenLayout["heroSlots"].isStruct())
		heroes->setInkStyle(screenLayout["heroSlots"]);

	// 城镇名（可改名）：{"x","y","w","h","font","color"}；"fonts" 为字体候选（由大到小），取第一个放得下名字的
	const JsonNode & titleLayout = screenLayout["title"];
	const std::string townName = GAME->translator().translate(town->getNameTextID());
	EFonts titleFont = WidgetLayout::font(titleLayout["font"], FONT_MEDIUM);
	const int titleWidth = WidgetLayout::rect(titleLayout, Rect(83, 386, 140, 20)).w;
	for(const auto & candidate : titleLayout["fonts"].Vector())
	{
		titleFont = WidgetLayout::font(candidate, titleFont);
		if(static_cast<int>(ENGINE->renderHandler().loadFont(titleFont)->getStringWidth(townName)) <= titleWidth)
			break;
	}
	title = std::make_shared<CTextInputWithConfirm>(WidgetLayout::rect(titleLayout, Rect(83, 386, 140, 20)), titleFont, ETextAlignment::TOPLEFT, townName, true, [this](){ 
		std::string name = title->getText();
		std::string originalName = LIBRARY->generaltexth->translate(town->getNameTextID());
		if(name == originalName)
			name = ""; // use textID again
		GAME->interface()->cb->setTownName(town, name);
	});
	if(!titleLayout["color"].isNull())
		title->setColor(WidgetLayout::color(titleLayout["color"], Colors::WHITE));
	if(town->tempOwner != GAME->interface()->playerID) // disable changing for allied towns
		title->deactivate();
	const Point incomePos = WidgetLayout::point(screenLayout["income"], Point(195, 443));
	income = std::make_shared<CLabel>(incomePos.x, incomePos.y, FONT_SMALL, ETextAlignment::CENTER, WidgetLayout::color(screenLayout["incomeColor"], Colors::WHITE));
	const Point portraitPos = WidgetLayout::point(screenLayout["portrait"], Point(15, 387));
	icon = std::make_shared<CAnimImage>(AnimationPath::builtin("ITPT"), 0, 0, portraitPos.x, portraitPos.y);

	exit = std::make_shared<CButton>(Point(744, 544), AnimationPath::builtin("TSBTNS"), CButton::tooltip(LIBRARY->generaltexth->translate("core.tcommand.8")), [&](){close();}, EShortcut::GLOBAL_RETURN);
	exit->setImageOrder(4, 5, 6, 7);

	auto split = std::make_shared<CButton>(Point(744, 382), AnimationPath::builtin("TSBTNS"), CButton::tooltip(LIBRARY->generaltexth->translate("core.tcommand.3")), [this]() { garr->splitClick(); }, EShortcut::HERO_ARMY_SPLIT);
	garr->addSplitBtn(split);

	if(inkScreen)
	{
		// 按钮：{"x","y","image","text"（翻译键）,"font","color"}，位置按窗口坐标（拆分键已挂到驻军控件下，不能按父控件量）
		const auto inkButton = [this](const std::shared_ptr<CButton> & button, const JsonNode & node)
		{
			if(!node.isStruct())
				return;
			if(node["image"].isString())
				button->setImage(AnimationPath::fromJson(node["image"]));
			button->moveTo(pos.topLeft() + WidgetLayout::point(node, button->pos.topLeft() - pos.topLeft()));
			if(node["hidden"].Bool())
				button->disable();
			if(node["text"].isString())
				button->setTextOverlay(LIBRARY->generaltexth->translate(node["text"].String()), WidgetLayout::font(node["font"], FONT_MEDIUM), WidgetLayout::color(node["color"], Colors::WHITE));
		};
		inkButton(exit, screenLayout["exit"]);
		inkButton(split, screenLayout["split"]);
		// 驻守、来访互换（原版点修士头像换，这里另给一枚“换”键）
		swapButton = std::make_shared<CButton>(Point(0, 0), AnimationPath::builtin("TSBTNS"), CButton::tooltipLocalized("vcmi.inkTown.swap"), [this](){ heroes->swapArmies(); });
		inkButton(swapButton, screenLayout["swap"]);

		// 状态栏：{"x","y","w","h","font","color"}，没有底图
		const JsonNode & barLayout = screenLayout["statusbar"];
		auto statusArea = std::make_shared<CIntObject>();
		statusArea->pos = WidgetLayout::rect(barLayout, Rect(9, 582, 1049, 16)) + pos.topLeft();
		statusbar = CGStatusBar::create(statusArea, WidgetLayout::font(barLayout["font"], FONT_SMALL), ETextAlignment::CENTER, WidgetLayout::color(barLayout["color"], Colors::WHITE));

		// 资源栏：{"image","x","y","resources"{键:{"x","y"}},"date"{"x","y"},"style"{…ResDataBarStyle}}
		const JsonNode & resLayout = screenLayout["resources"];
		resdatabar = std::make_shared<CResDataBar>(ImagePath::fromJson(resLayout["image"]), WidgetLayout::point(resLayout, Point(0, 0)) + pos.topLeft());
		for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		{
			const JsonNode & node = resLayout["resources"][resource.toResource()->getJsonKey()];
			if(node.isStruct())
				resdatabar->setResourcePosition(resource, WidgetLayout::point(node, Point(0, 0)));
		}
		if(resLayout["fillWidth"].isNumber())
			resdatabar->setWidth(static_cast<int>(resLayout["fillWidth"].Integer()));
		if(resLayout["date"].isStruct())
			resdatabar->setDatePosition(WidgetLayout::point(resLayout["date"], Point(0, 0)));
		resdatabar->setStyle(ResDataBarStyle::fromJson(resLayout["style"]));
		resdatabar->setPlayerColor(GAME->interface()->playerID);
	}
	else
	{
		Rect barRect(9, 182, 732, 18);
		auto statusbarBackground = std::make_shared<CPicture>(panel->getSurface(), barRect, 9, 555);
		statusbar = CGStatusBar::create(statusbarBackground);
		statusbar->setTextColor(WidgetLayout::color(screenLayout["statusColor"], Colors::WHITE));
		resdatabar = std::make_shared<CResDataBar>(ImagePath::builtin("ARESBAR"), 3, 575, 37, 3, 84, 78);
	}

	townlist = std::make_shared<CTownList>(3, Rect(Point(743, 414), Point(48, 128)), Point(1,16), Point(0, 32), GAME->interface()->localState->getOwnedTowns().size() );
	townlist->setScrollUpButton( std::make_shared<CButton>( Point(744, 414), AnimationPath::builtin("IAM014"), CButton::tooltipLocalized("core.help.306"), 0));
	townlist->setScrollDownButton( std::make_shared<CButton>( Point(744, 526), AnimationPath::builtin("IAM015"), CButton::tooltipLocalized("core.help.307"), 0));

	if(from)
		townlist->select(from);

	townlist->select(town); //this will scroll list to select current town
	townlist->onSelect = std::bind(&CCastleInterface::townChange, this);

	if(inkScreen)
	{
		// 城镇名单只留给上下键切换宗门用，不显示；原版底栏的城镇头像、收入也不显示（左栏另写）
		townlist->disable();
		icon->disable();
		income->disable();
		ink = std::make_shared<CInkTownScreen>(this, town, builds.get(), screenLayout, nullptr, from != nullptr);
		// 左右栏、竖匾压在画面和底图上、驻军格与按钮下面（城镇名输入框在左栏上）
		vstd::erase(children, ink.get());
		auto after = inkBackdrop.empty() ? std::find(children.begin(), children.end(), builds.get())
			: std::find(children.begin(), children.end(), inkBackdrop.back().get());
		children.insert(after == children.end() ? children.begin() : after + 1, ink.get());
	}
	else if(listBesideWindow)
		buildingList = std::make_shared<CTownBuildingList>(town, builds.get(), Rect(-listOutside, 0, CTownBuildingList::PANEL_WIDTH, pos.h), false);
	else
		buildingList = std::make_shared<CTownBuildingList>(town, builds.get(), Rect(0, 0, CTownBuildingList::PANEL_WIDTH, pos.h), true);

	recreateIcons();
	if (!from)
		adventureInt->onAudioPaused();
	ENGINE->music().playMusicFromSet("faction", town->getFaction()->getJsonKey(), true, false);
}

CCastleInterface::~CCastleInterface()
{
	// resume map audio if:
	// adventureInt exists (may happen on exiting client with open castle interface)
	// castleInt has not been replaced (happens on switching between towns inside castle interface)
	if (adventureInt && GAME->interface()->castleInt == this)
		adventureInt->onAudioResumed();
	if(GAME->interface()->castleInt == this)
		GAME->interface()->castleInt = nullptr;
}

void CCastleInterface::updateArtifacts()
{
	// handle equipping / unequipping Legion pieces
	for(auto creatureInfoBox : creainfo)
		creatureInfoBox->update();
}

void CCastleInterface::updateGarrisons()
{
	garr->setArmy(town->getUpperArmy(), EGarrisonType::UPPER);
	garr->setArmy(town->getVisitingHero(), EGarrisonType::LOWER);
	garr->recreateSlots();
	heroes->update();
	if(ink)
		ink->refresh();

	redraw();
}

void CCastleInterface::show(Canvas & to)
{
	// 水墨整屏：画面每帧重画、浮件压在画面上，整窗每帧都要重画
	if(inkScreen)
		showAll(to);
	else
		CWindowObject::show(to);
}

bool CCastleInterface::holdsGarrison(const CArmedInstance * army)
{
	return army == town || army == town->getUpperArmy() || army == town->getVisitingHero();
}

void CCastleInterface::close()
{
	if(town->tempOwner == GAME->interface()->playerID) //we may have opened window for an allied town
	{
		if(town->getVisitingHero() && town->getVisitingHero()->tempOwner == GAME->interface()->playerID)
			GAME->interface()->localState->setSelection(town->getVisitingHero());
		else
			GAME->interface()->localState->setSelection(town);
	}
	CWindowObject::close();
}

void CCastleInterface::castleTeleport(int where)
{
	const CGTownInstance * dest = GAME->interface()->cb->getTown(ObjectInstanceID(where));
	GAME->interface()->localState->setSelection(town->getVisitingHero());//according to assert(ho == adventureInt->selection) in the eraseCurrentPathOf
	GAME->interface()->cb->teleportHero(town->getVisitingHero(), dest);
	GAME->interface()->localState->erasePath(town->getVisitingHero());
}

void CCastleInterface::townChange()
{
	//TODO: do not recreate window
	const CGTownInstance * dest = GAME->interface()->localState->getOwnedTown(townlist->getSelectedIndex());
	const CGTownInstance * town = this->town;// "this" is going to be deleted
	if ( dest == town )
		return;
	close();
	ENGINE->windows().createAndPushWindow<CCastleInterface>(dest, town);
}

void CCastleInterface::addBuilding(BuildingID bid)
{
	if (town->getTown()->buildings.at(bid)->mode != CBuilding::BUILD_AUTO)
		ENGINE->sound().playSound(soundBase::newBuilding);

	deactivate();
	builds->addBuilding(bid);
	if(buildingList)
		buildingList->update();
	recreateIcons();
	if(ink)
		ink->refresh();
	activate();
	redraw();
}

void CCastleInterface::removeBuilding(BuildingID bid)
{
	deactivate();
	builds->removeBuilding(bid);
	if(buildingList)
		buildingList->update();
	recreateIcons();
	if(ink)
		ink->refresh();
	activate();
	redraw();
}

class TownRadialArea : public CIntObject
{
	const CGTownInstance * town;
	CCastleInterface * owner;
public:
	TownRadialArea(const Rect & Pos, const CGTownInstance * Town, CCastleBuildings * Builds, CCastleInterface * Owner)
		: CIntObject(GESTURE), town(Town), owner(Owner)
	{
		pos = Pos + pos.topLeft();
	}

	void gesture(bool on, const Point & initialPosition, const Point & finalPosition) override
	{
		if(!on)
			return;

		if (!settings["input"]["radialWheelGarrisonSwipe"].Bool())
			return;

		auto isMarketAvailable = [this](){
			if(town->hasBuilt(BuildingID::MARKETPLACE))
				return true;
			for(const auto & t : GAME->interface()->cb->getTownsInfo(true))
				if(t->hasBuilt(BuildingID::MARKETPLACE))
					return true;
			return false;
		};

		std::vector<RadialMenuConfig> menuElements = {
			{ RadialMenuConfig::ITEM_NW, true, "openTavern", "vcmi.radialWheel.openTavern", [this](){
				owner->keyPressed(EShortcut::TOWN_OPEN_TAVERN);
			}, !town->hasBuilt(BuildingID::TAVERN)},
			{ RadialMenuConfig::ITEM_NE, true, "openMageGuild", "vcmi.radialWheel.openMageGuild", [this](){
				owner->keyPressed(EShortcut::TOWN_OPEN_MAGE_GUILD);
			}, !town->hasBuilt(BuildingID::MAGES_GUILD_1)},
			{ RadialMenuConfig::ITEM_SW, true, "openBlacksmith", "vcmi.radialWheel.openBlacksmith", [this](){
				owner->keyPressed(EShortcut::TOWN_OPEN_BLACKSMITH);
			}, !town->getWarMachineInBuilding(BuildingID::BLACKSMITH).hasValue()},
			{ RadialMenuConfig::ITEM_SE, true, "openMarketplace", "vcmi.radialWheel.openMarketplace", [this](){
				owner->keyPressed(EShortcut::TOWN_OPEN_MARKET);
			}, !isMarketAvailable()},
			{ RadialMenuConfig::ITEM_EE, true, "openShipyard", "vcmi.radialWheel.openShipyard", [this](){
				owner->keyPressed(EShortcut::TOWN_OPEN_SHIPYARD);
			}, !town->hasBuilt(BuildingID::SHIPYARD)},
			{ RadialMenuConfig::ITEM_WW, true, "openCastle", "vcmi.radialWheel.openCastle", [this](){
				owner->keyPressed(EShortcut::TOWN_OPEN_FORT);
			}, !(town->fortLevel() > CGTownInstance::NONE)},
		};
		ENGINE->windows().createAndPushWindow<RadialMenu>(finalPosition, menuElements);
	}
};

void CCastleInterface::recreateIcons()
{
	OBJECT_CONSTRUCTION;
	size_t iconIndex = SectTownIcons::frame(town, town->built >= GAME->interface()->cb->getSettings().getInteger(EGameSettings::TOWNS_BUILDINGS_PER_TURN_CAP));

	icon->setFrame(iconIndex);
	TResources townIncome = town->dailyIncome();
	income->setText(std::to_string(townIncome[EGameResID::GOLD]));
	// 水墨整屏不用原版底栏的大殿、城防、市场小图和八格兵种增长（左栏、底栏另有）
	if(inkScreen)
		return;

	const JsonNode & screenLayout = townLayout("screen");
	const Point hallPos = WidgetLayout::point(screenLayout["hall"], Point(80, 413));
	const Point fortPos = WidgetLayout::point(screenLayout["fort"], Point(122, 413));
	hall = std::make_shared<CTownInfo>(hallPos.x, hallPos.y, town, true);
	fort = std::make_shared<CTownInfo>(fortPos.x, fortPos.y, town, false);

	fastTownHall = std::make_shared<CButton>(hallPos, AnimationPath::builtin("castleInterfaceQuickAccess"), CButton::tooltip(), [this](){ builds->enterTownHall(); }, EShortcut::TOWN_OPEN_HALL);
	fastTownHall->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("ITMTL"), town->hallLevel()));

	int imageIndex = town->fortLevel() == CGTownInstance::EFortLevel::NONE ? 3 : town->fortLevel() - 1;
	fastArmyPurchase = std::make_shared<CButton>(fortPos, AnimationPath::builtin("castleInterfaceQuickAccess"), CButton::tooltip(), [this](){ builds->enterToTheQuickRecruitmentWindow(); }, EShortcut::TOWN_OPEN_RECRUITMENT);
	fastArmyPurchase->setOverlay(std::make_shared<CAnimImage>(AnimationPath::builtin("itmcl"), imageIndex));

	fastMarket = std::make_shared<LRClickableArea>(WidgetLayout::rect(screenLayout["market"], Rect(163, 410, 64, 42)), [this]() { builds->enterAnyMarket(); });
	{
		const std::string factionKey = town->getTown()->faction->getJsonKey();
		fastWiki = std::make_shared<LRClickableArea>(Rect(WidgetLayout::point(screenLayout["portrait"], Point(15, 387)), Point(58, 64)), [factionKey]()
		{
			ENGINE->windows().createAndPushWindow<WikiWindow>(
				WikiWindow::Style::BROWN,
				WikiEntryKey{WikiCategory::TOWN, factionKey});
		}, [this]{
			if(!town->getFaction()->getDescriptionTranslated().empty())
				CRClickPopup::createAndPush(town->getFaction()->getDescriptionTranslated());
		});
	}

	townRadialArea = std::make_shared<TownRadialArea>(WidgetLayout::rect(screenLayout["radialArea"], Rect(15, 387, 213, 66)), town, builds.get(), this);

	creainfo.clear();

	bool compactCreatureInfo = useCompactCreatureBox();
	bool useAvailableCreaturesForLabel = useAvailableAmountAsCreatureLabel();

	// 八格兵种增长：{"x","y"} 第一格，"step" 同排相邻格的间距，"rowStep" 两排的间距，每排 4 格
	const JsonNode & creaLayout = screenLayout["creatures"];
	const Point creaOrigin = WidgetLayout::point(creaLayout, Point(14, 459));
	const Point creaStep = WidgetLayout::point(creaLayout["step"], Point(55, 0));
	const Point creaRowStep = WidgetLayout::point(creaLayout["rowStep"], Point(0, 48));
	for(int row = 0; row < 2; row++)
		for(int i = 0; i < 4; i++)
			creainfo.push_back(std::make_shared<CCreaInfo>(creaOrigin + creaStep * i + creaRowStep * row, town, i + 4 * row, compactCreatureInfo, useAvailableCreaturesForLabel));
}

void CCastleInterface::keyPressed(EShortcut key)
{
	switch(key)
	{
	case EShortcut::MOVE_UP:
		townlist->selectPrev();
		break;
	case EShortcut::MOVE_DOWN:
		townlist->selectNext();
		break;
	case EShortcut::TOWN_OPEN_FORT:
		if(town->fortLevel() > CGTownInstance::NONE)
			ENGINE->windows().createAndPushWindow<CFortScreen>(town);
		break;
	case EShortcut::TOWN_OPEN_MARKET:
		builds->enterAnyMarket();
		break;
	case EShortcut::TOWN_OPEN_MAGE_GUILD:
		if(town->hasBuilt(BuildingID::MAGES_GUILD_1))
			builds->enterMagesGuild();
		break;
	case EShortcut::TOWN_OPEN_BLACKSMITH:
	{
		auto warMachine = town->getWarMachineInBuilding(BuildingID::BLACKSMITH);
		if(warMachine.hasValue())
			builds->buildingTryActivateCustomUI(BuildingID::BLACKSMITH, BuildingID::BLACKSMITH);
		break;
	}
	case EShortcut::TOWN_OPEN_SHIPYARD:
		if(town->hasBuilt(BuildingID::SHIPYARD))
			GAME->interface()->showShipyardDialog(town);
		break;
	case EShortcut::TOWN_OPEN_THIEVES_GUILD:
		break;
	case EShortcut::TOWN_OPEN_HERO_EXCHANGE:
		if (town->getVisitingHero() && town->getGarrisonHero())
			GAME->interface()->showHeroExchange(town->getVisitingHero()->id, town->getGarrisonHero()->id);
		break;
	case EShortcut::TOWN_OPEN_HERO:
		if (town->getVisitingHero())
			GAME->interface()->openHeroWindow(town->getVisitingHero());
		else if (town->getGarrisonHero())
			GAME->interface()->openHeroWindow(town->getGarrisonHero());
		break;
	case EShortcut::TOWN_OPEN_VISITING_HERO:
		if (town->getVisitingHero())
			GAME->interface()->openHeroWindow(town->getVisitingHero());
		break;
	case EShortcut::TOWN_OPEN_GARRISONED_HERO:
		if (town->getGarrisonHero())
			GAME->interface()->openHeroWindow(town->getGarrisonHero());
		break;
	case EShortcut::TOWN_SWAP_ARMIES:
		heroes->swapArmies();
		break;
	case EShortcut::TOWN_UPGRADE_GARRISON:
	{
		auto upgradableSlots = getUpgradableSlots(town->getUpperArmy());
		if(upgradableSlots.isCreatureUpgradePossible)
			upgradeAllCreatures(town->getUpperArmy(), upgradableSlots);
		break;
	}
	case EShortcut::TOWN_UPGRADE_VISITING:
	{
		const auto *visitingHero = town->getVisitingHero();
		if(visitingHero)
		{
			auto upgradableSlots = getUpgradableSlots(visitingHero);
			if(upgradableSlots.isCreatureUpgradePossible)
				upgradeAllCreatures(visitingHero, upgradableSlots);
		}
		break;
	}
	case EShortcut::TOWN_OPEN_TAVERN:
		if(town->hasBuilt(BuildingID::TAVERN))
			GAME->interface()->showTavernWindow(town, nullptr, QuestionID::NONE);
		break;
	case EShortcut::ADVENTURE_OPEN_WIKI:
		ENGINE->windows().createAndPushWindow<WikiWindow>(
			WikiWindow::Style::BROWN,
			WikiEntryKey{WikiCategory::TOWN, town->getTown()->faction->getJsonKey()});
		break;
	default:
		break;
	}
}

void CCastleInterface::creaturesChangedEventHandler()
{
	for(auto creatureInfoBox : creainfo)
	{
		if(creatureInfoBox->getShowAvailable())
		{
			creatureInfoBox->update();
		}
	}
	if(ink)
		ink->refresh();
}

CHallInterface::CBuildingBox::CBuildingBox(int x, int y, const CGTownInstance * Town, const CBuilding * Building):
	town(Town),
	building(Building)
{
	OBJECT_CONSTRUCTION;
	addUsedEvents(LCLICK | SHOW_POPUP | HOVER);
	pos.x += x;
	pos.y += y;
	pos.w = 154;
	pos.h = 92;

	state = GAME->interface()->cb->canBuildStructure(town, building->bid);

	constexpr std::array panelIndex =
	{
		3, 3, 3, 0, 0, 2, 2, 1, 2, 2,  3,  3
	};
	constexpr std::array iconIndex =
	{
		-1, -1, -1, 0, 0, 1, 2, -1, 1, 1, -1, -1
	};

	const JsonNode & hallLayout = townLayout("hall");
	if(hallLayout["boxFrame"].isString())
		frame = std::make_shared<CPicture>(ImagePath::fromJson(hallLayout["boxFrame"]), WidgetLayout::point(hallLayout["boxFrameOffset"], Point(-6, -6)));
	icon = std::make_shared<CAnimImage>(town->getTown()->clientInfo.buildingsIcons, building->bid.getNum(), 0, 2, 2);
	header = std::make_shared<CAnimImage>(AnimationPath::builtin("TPTHBAR"), panelIndex[static_cast<int>(state)], 0, 1, 73);
	if(iconIndex[static_cast<int>(state)] >=0)
		mark = std::make_shared<CAnimImage>(AnimationPath::builtin("TPTHCHK"), iconIndex[static_cast<int>(state)], 0, 136, 56);
	name = std::make_shared<CLabel>(78, 81, FONT_SMALL, ETextAlignment::CENTER, townColor("hall", Colors::WHITE), building->getNameTranslated(), 150);

	//todo: add support for all possible states
	if(state >= EBuildingState::BUILDING_ERROR)
		state = EBuildingState::FORBIDDEN;
}

void CHallInterface::CBuildingBox::hover(bool on)
{
	if(on)
	{
		MetaString toPrint;
		if(state==EBuildingState::PREREQUIRES || state == EBuildingState::MISSING_BASE)
			toPrint.appendTextID("core.hallinfo.5");
		else if(state==EBuildingState::CANT_BUILD_TODAY)
			toPrint.appendTextID("core.genrltxt.223");
		else
			toPrint.appendTextID("core.hallinfo", static_cast<int>(state));
		toPrint.replaceTextID(building->getNameTextID());
		ENGINE->statusbar()->write(toPrint.toString(&GAME->translator()));
	}
	else
	{
		ENGINE->statusbar()->clear();
	}
}

void CHallInterface::CBuildingBox::clickPressed(const Point & cursorPosition)
{
	ENGINE->windows().createAndPushWindow<CBuildWindow>(town,building,state,0);
}

void CHallInterface::CBuildingBox::showPopupWindow(const Point & cursorPosition)
{
	ENGINE->windows().createAndPushWindow<CBuildWindow>(town,building,state,1);
}

CHallInterface::CHallInterface(const CGTownInstance * Town):
	// 布局可给统一底图（原版每个阵营一张、格子框画在底图里）
	CWindowObject(WidgetLayout::windowOptions(townLayout("hall"), PLAYER_COLORED | BORDERED), WidgetLayout::image(townLayout("hall")["background"], Town->getTown()->clientInfo.hallBackground)),
	town(Town)
{
	OBJECT_CONSTRUCTION;

	resdatabar = std::make_shared<CMinorResDataBar>();
	resdatabar->moveBy(pos.topLeft(), true);
	Rect barRect(5, 556, 740, 18);

	auto statusbarBackground = std::make_shared<CPicture>(background->getSurface(), barRect, 5, 556);
	statusbar = CGStatusBar::create(statusbarBackground);

	title = std::make_shared<CLabel>(399, 12, FONT_MEDIUM, ETextAlignment::CENTER, WidgetLayout::color(townLayout("hall")["titleColor"], Colors::WHITE), town->getTown()->buildings.at(BuildingID(town->hallLevel()+BuildingID::VILLAGE_HALL))->getNameTranslated());
	exit = std::make_shared<CButton>(Point(748, 556), AnimationPath::builtin("TPMAGE1.DEF"), CButton::tooltip(LIBRARY->generaltexth->translate("core.hallinfo.8")), [&](){close();}, EShortcut::GLOBAL_RETURN);

	auto & boxList = town->getTown()->clientInfo.hallSlots;
	boxes.resize(boxList.size());
	for(size_t row=0; row<boxList.size(); row++) //for each row
	{
		for(size_t col=0; col<boxList[row].size(); col++) //for each box
		{
			const CBuilding * building = nullptr;
			for(auto & buildingID : boxList[row][col])//we are looking for the first not built structure
			{
				if (!buildingID.hasValue())
				{
					logMod->warn("Invalid building ID found in hallSlots of town '%s'", town->getFaction()->getJsonKey() );
					continue;
				}

				const CBuilding * current = town->getTown()->buildings.at(buildingID).get();
				if(town->hasBuilt(buildingID))
				{
					building = current;
				}
				else
				{
					if(current->mode == CBuilding::BUILD_NORMAL)
					{
						building = current;
						break;
					}
				}
			}
			int posX = pos.w/2 - (int)boxList[row].size()*154/2 - ((int)boxList[row].size()-1)*20 + 194*(int)col;
			int posY = 35 + 104*(int)row;

			if(building)
				boxes[row].push_back(std::make_shared<CBuildingBox>(posX, posY, town, building));
		}
	}
}

CBuildWindow::CBuildWindow(const CGTownInstance *Town, const CBuilding * Building, EBuildingState state, bool rightClick):
	CWindowObject(WidgetLayout::windowOptions(townLayout("build"), PLAYER_COLORED | (rightClick ? RCLICK_POPUP : 0)), ImagePath::builtin("TPUBUILD")),
	town(Town),
	building(Building)
{
	OBJECT_CONSTRUCTION;

	background->srcRect = Rect(0, 0, 395, 520); // fix white line under image (error in original resource) -> original height is 521 -> fixes #6492
	pos.h = 520;
	updateShadow();

	icon = std::make_shared<CAnimImage>(town->getTown()->clientInfo.buildingsIcons, building->bid.getNum(), 0, 125, 50);
	auto statusbarBackground = std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26);
	statusbar = CGStatusBar::create(statusbarBackground);

	MetaString nameString;
	nameString.appendTextID("core.hallinfo.7");
	nameString.replaceTextID(building->getNameTextID());

	const JsonNode & buildLayout = townLayout("build");
	statusbar->setTextColor(WidgetLayout::color(buildLayout["statusColor"], Colors::WHITE));
	name = std::make_shared<CLabel>(197, 30, FONT_MEDIUM, ETextAlignment::CENTER, WidgetLayout::color(buildLayout["titleColor"], Colors::WHITE), nameString.toString(&GAME->translator()));
	description = std::make_shared<CTextBox>(building->getDescriptionTranslated(), Rect(33, 135, 329, 67), 0, FONT_MEDIUM, ETextAlignment::CENTER, townColor("build", Colors::WHITE));
	stateText = std::make_shared<CTextBox>(getTextForState(state), Rect(33, 216, 329, 67), 0, FONT_SMALL, ETextAlignment::CENTER, townColor("build", Colors::WHITE));

	//Create components for all required resources
	std::vector<std::shared_ptr<CComponent>> components;
	const ResourceSet buildingCost = town->getBuildingCost(building->bid); // 修仙城另含本城灵脉稀有

	for(GameResID i : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		if(buildingCost[i])
		{
			MetaString message;
			int resourceAmount = GAME->interface()->cb->getResourceAmount(i);
			bool canAfford = resourceAmount >= buildingCost[i];

			if(!canAfford && state != EBuildingState::ALREADY_PRESENT && settings["general"]["enableUiEnhancements"].Bool())
			{
				message.appendRawString("{H3Red|%d}/%d");
				message.replaceNumber(resourceAmount);
			}
			else
				message.appendRawString("%d");

			message.replaceNumber(buildingCost[i]);
			components.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE, i, message.toString(&GAME->translator()), CComponent::small));
		}
	}

	cost = std::make_shared<CComponentBox>(components, Rect(25, 300, pos.w - 50, 130));
	if(!buildLayout["colors"]["white"].isNull())
		cost->setTextColor(townColor("build", Colors::WHITE));

	if(!rightClick)
	{	//normal window

		MetaString tooltipYes;
		tooltipYes.appendTextID("core.genrltxt.595");
		tooltipYes.replaceTextID(building->getNameTextID());

		MetaString tooltipNo;
		tooltipNo.appendTextID("core.genrltxt.596");
		tooltipNo.replaceTextID(building->getNameTextID());

		// 布局 "buttonBorder": false 时不画金边；"buy"、"cancel" 可换位置和图
		const bool buttonBorder = buildLayout["buttonBorder"].isNull() || buildLayout["buttonBorder"].Bool();
		buy = std::make_shared<CButton>(Point(45, 446), AnimationPath::builtin("IBUY30"), CButton::tooltip(tooltipYes.toString(&GAME->translator())), [&](){ buyFunc(); }, EShortcut::GLOBAL_ACCEPT);
		if(buttonBorder)
			buy->setBorderColor(Colors::METALLIC_GOLD);
		buy->block(state != EBuildingState::ALLOWED || GAME->interface()->playerID != town->tempOwner || !GAME->interface()->makingTurn);

		cancel = std::make_shared<CButton>(Point(290, 445), AnimationPath::builtin("ICANCEL"), CButton::tooltip(tooltipNo.toString(&GAME->translator())), [&](){ close();}, EShortcut::GLOBAL_CANCEL);
		if(buttonBorder)
			cancel->setBorderColor(Colors::METALLIC_GOLD);
		WidgetLayout::applyButton(buy, buildLayout["buy"]);
		WidgetLayout::applyButton(cancel, buildLayout["cancel"]);
	}
}

void CBuildWindow::buyFunc()
{
	GAME->interface()->cb->buildBuilding(town,building->bid);
	ENGINE->windows().popWindows(2); //we - build window and hall screen
}

std::string CBuildWindow::getTextForState(EBuildingState state)
{
	MetaString ret;
	if(state < EBuildingState::ALLOWED)
		ret.appendTextID("core.hallinfo", static_cast<int>(state));
	switch (state)
	{
	case EBuildingState::ALREADY_PRESENT:
	case EBuildingState::CANT_BUILD_TODAY:
	case EBuildingState::NO_RESOURCES:
		ret.replaceTextID(building->getNameTextID());
		break;
	case EBuildingState::ALLOWED:
		return GAME->translator().translate("core.genrltxt.219"); //all prereq. are met
	case EBuildingState::PREREQUIRES:
		{
			auto toStr = [&](const BuildingID build) -> std::string
			{
				return town->getTown()->buildings.at(build)->getNameTranslated();
			};

			ret.clear();
			ret.appendTextID("core.genrltxt.52");
			ret.appendEOL();
			ret.appendRawString(town->genBuildingRequirements(building->bid).toString(toStr));
			break;
		}
	case EBuildingState::MISSING_BASE:
		{
			ret.clear();
			ret.appendTextID("vcmi.townHall.missingBase");
			ret.replaceTextID(town->getTown()->buildings.at(building->upgrade)->getNameTextID());
			break;
		}
	}
	return ret.toString(&GAME->translator());
}

LabeledValue::LabeledValue(Rect size, std::string name, std::string descr, int min, int max)
{
	OBJECT_CONSTRUCTION;
	pos.x+=size.x;
	pos.y+=size.y;
	pos.w = size.w;
	pos.h = size.h;
	init(name, descr, min, max);
}

LabeledValue::LabeledValue(Rect size, std::string name, std::string descr, int val)
{
	OBJECT_CONSTRUCTION;
	pos.x+=size.x;
	pos.y+=size.y;
	pos.w = size.w;
	pos.h = size.h;
	init(name, descr, val, val);
}

void LabeledValue::init(std::string nameText, std::string descr, int min, int max)
{
	addUsedEvents(HOVER);
	hoverText = descr;
	std::string valueText;
	if(min && max)
	{
		valueText = std::to_string(min);
		if(min != max)
			valueText += '-' + std::to_string(max);
	}
	name = std::make_shared<CLabel>(3, 0, FONT_SMALL, ETextAlignment::TOPLEFT, townColor("fort", Colors::WHITE), nameText);
	value = std::make_shared<CLabel>(pos.w-3, pos.h-2, FONT_SMALL, ETextAlignment::BOTTOMRIGHT, townColor("fort", Colors::WHITE), valueText);
}

void LabeledValue::hover(bool on)
{
	if(on)
	{
		ENGINE->statusbar()->write(hoverText);
	}
	else
	{
		ENGINE->statusbar()->clear();
	}
}

/// 兵谱列几行：城里各阶居所（召唤门有兵时多一行），最多 8
static ui32 fortRowCount(const CGTownInstance * town)
{
	ui32 fortSize = static_cast<ui32>(town->creatures.size());
	if(fortSize > town->getTown()->creatures.size() && town->creatures.back().second.empty())
		fortSize--;
	return std::min(fortSize, static_cast<ui32>(GameConstants::CREATURES_PER_TOWN)); // for 8 creatures + portal of summoning
}

/// 某阶的兵种：已建取最高一级的兵，没建取本阶第一种
static const CCreature * fortCreature(const CGTownInstance * town, int level)
{
	if(!town->creatures.at(level).second.empty()) // built
		return town->creatures.at(level).second.back().toCreature();
	if(level < static_cast<int>(town->getTown()->creatures.size()) && !town->getTown()->creatures.at(level).empty()) // there are creatures on this level
		return town->getTown()->creatures.at(level).front().toCreature();
	return nullptr;
}

/// 某阶的居所：已建的最高一级，没建取第一级；召唤门那一行取召唤门
static const CBuilding * fortBuilding(const CGTownInstance * town, int level)
{
	BuildingID myID = BuildingID(BuildingID::getDwellingFromLevel(level, 0));

	if (level == town->getTown()->creatures.size())
		return town->getTown()->getSpecialBuilding(BuildingSubID::PORTAL_OF_SUMMONING);

	if (!town->getTown()->buildings.count(myID))
		return nullptr;

	const CBuilding * build = town->getTown()->buildings.at(myID).get();
	while (town->getTown()->buildings.count(myID))
	{
		if (town->hasBuilt(myID))
			build = town->getTown()->buildings.at(myID).get();
		BuildingID::advanceDwelling(myID);
	}

	return build;
}

/// 兵谱水墨布局：townWindows.json "fort"."ink"（概念图 32，整屏，逻辑像素）。
/// "background"、"back"、"title"、"subtitle"、"statusbar"、"footnote"；"head"{"y","columns"{键: x},"font","color"}、"headLine"；
/// "rows"{"x","y","step","maxHeight","highlight","line"{"image","dy"},"face"{"x","y","size","inset","frames"[阶位]},"name"{"x","y","font","color","selectedColor","dimColor"},
/// "sub"{"x","y","font","color","levelColor"},"stats"{"y","font","color","dimColor"},"growth"{"color"},"available"{"y","font","color"},"unbuilt"{"y","font","color"}}；
/// "detail"{"stage","anim"{"x","y","w","h","clipX","clipY"},"name","growthTitle","growth"{"x","right","y","step","area","font","color","valueColor","valueFont"},
/// "line","total"{"x","right","y","font","color","valueFont","valueColor"},"price"{"x","y","icon","font","color","valueColor"},"wiki"}；"quick"、"recruit" 两键
static const JsonNode & inkFortLayout()
{
	return townLayout("fort")["ink"];
}

static std::string inkFortText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkFort." + key);
}

static std::shared_ptr<CLabel> inkFortLabel(const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, EFonts fallback = FONT_SMALL,
	const Point & offset = Point(), const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

CFortScreen::~CFortScreen()
{
	*inkAlive = false;
}

void CFortScreen::buildInkFixed()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkFortLayout();

	const JsonNode & backNode = layout["back"];
	exit = std::make_shared<CButton>(WidgetLayout::point(backNode, Point(0, 0)), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(LIBRARY->generaltexth->allTexts[593]),
		[this](){ close(); }, EShortcut::GLOBAL_RETURN);
	const JsonNode & quickNode = layout["quick"];
	auto quick = std::make_shared<CButton>(WidgetLayout::point(quickNode, Point(0, 0)), AnimationPath::fromJson(quickNode["image"]), CButton::tooltip(inkFortText("quick")), [this]()
	{
		if(GAME->interface()->castleInt)
			GAME->interface()->castleInt->builds->enterToTheQuickRecruitmentWindow();
	});
	inkFixed.push_back(quick);

	inkFixed.push_back(inkFortLabel(layout["title"], inkFortText("title"), ETextAlignment::TOPLEFT, FONT_BIG));
	int dwellings = 0;
	for(ui32 i = 0; i < fortRowCount(inkTown); ++i)
		if(!inkTown->creatures[i].second.empty())
			++dwellings;
	auto calendar = GAME->interface()->cb->getCalendar();
	MetaString subtitle = MetaString::createFromRawString(inkFortText(dwellings ? "subtitle" : "subtitleNone"));
	subtitle.replaceRawString(GAME->translator().translate(inkTown->getNameTextID()));
	if(dwellings)
		subtitle.replaceRawString(WidgetLayout::chineseNumber(dwellings));
	subtitle.replaceRawString(WidgetLayout::chineseNumber((calendar.getMonth() - 1) % 12 + 1));
	subtitle.replaceRawString(WidgetLayout::chineseNumber(calendar.getWeek()));
	subtitle.replaceRawString(WidgetLayout::chineseNumber(calendar.getDayOfWeek()));
	inkFixed.push_back(inkFortLabel(layout["subtitle"], subtitle.toString(&GAME->translator())));

	// 表头：兵种 · 居所、五项数值、每周、可招
	const JsonNode & head = layout["head"];
	for(const auto & [key, x] : head["columns"].Struct())
	{
		inkFixed.push_back(std::make_shared<CLabel>(static_cast<int>(x.Integer()), static_cast<int>(head["y"].Integer()), WidgetLayout::font(head["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(head["color"], Colors::WHITE), inkFortText("head." + key)));
	}
	if(auto line = InkHud::Sprite::read(layout["headLine"]).create())
		inkFixed.push_back(line);
	inkFixed.push_back(inkFortLabel(layout["footnote"], inkFortText("footnote"), ETextAlignment::TOPLEFT, FONT_TINY));

	const JsonNode & bar = layout["statusbar"];
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), WidgetLayout::rect(bar, Rect(0, 0, 400, 16)), bar["x"].Integer(), bar["y"].Integer()));
	statusbar->setTextColor(WidgetLayout::color(bar["color"], Colors::WHITE));
}

void CFortScreen::buildInkRows()
{
	OBJECT_CONSTRUCTION;
	inkRows.clear();
	const JsonNode & rows = inkFortLayout()["rows"];
	const int count = static_cast<int>(fortRowCount(inkTown));
	const int x0 = static_cast<int>(rows["x"].Integer());
	const int step = std::min<int>(static_cast<int>(rows["step"].Integer()), count ? static_cast<int>(rows["maxHeight"].Integer()) / count : 0);
	const JsonNode & stats = rows["stats"];
	const auto & columns = inkFortLayout()["head"]["columns"];
	std::weak_ptr<bool> token = inkAlive;
	for(int level = 0; level < count; ++level)
	{
		const CCreature * creature = fortCreature(inkTown, level);
		const CBuilding * building = fortBuilding(inkTown, level);
		if(!creature)
			continue;
		const int y = static_cast<int>(rows["y"].Integer()) + level * step;
		const bool built = !inkTown->creatures[level].second.empty();
		const bool selected = level == inkSelected;
		if(selected)
			if(auto highlight = InkHud::Sprite::read(rows["highlight"]).create(Point(0, y)))
				inkRows.push_back(highlight);
		if(level + 1 < count)
			inkRows.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rows["line"]["image"]), Point(x0, y + static_cast<int>(rows["line"]["dy"].Integer()))));

		// 阶位格 + 头像
		const JsonNode & face = rows["face"];
		const Point faceAt(static_cast<int>(face["x"].Integer()), y + static_cast<int>(face["y"].Integer()));
		const int size = static_cast<int>(face["size"].Integer());
		const int tier = InkHud::creatureTier(creature);
		const auto & frames = face["frames"].Vector();
		if(tier < static_cast<int>(frames.size()) && frames[tier].isString())
			inkRows.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), faceAt));
		const int inset = static_cast<int>(face["inset"].Integer());
		auto portrait = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		inkRows.push_back(std::make_shared<CCoverImage>(portrait, Rect(faceAt + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));

		// 兵名、“几阶 · 居所 几级”
		const JsonNode & name = rows["name"];
		inkRows.push_back(inkFortLabel(name, creature->getNameSingularTranslated(), ETextAlignment::TOPLEFT, FONT_MEDIUM, Point(0, y),
			!built ? name["dimColor"] : selected ? name["selectedColor"] : name["color"]));
		const JsonNode & sub = rows["sub"];
		MetaString subText = MetaString::createFromRawString(inkFortText("sub"));
		subText.replaceRawString(WidgetLayout::chineseNumber(level + 1));
		subText.replaceRawString(building ? InkHud::buildingShortName(building->getNameTranslated()) : std::string());
		const std::string subString = subText.toString(&GAME->translator());
		inkRows.push_back(inkFortLabel(sub, subString, ETextAlignment::TOPLEFT, FONT_TINY, Point(0, y)));
		if(built && building)
		{
			// 居所几级：本阶第几次升级
			int upgrade = 0;
			for(BuildingID id = BuildingID(BuildingID::getDwellingFromLevel(level, 0)); inkTown->getTown()->buildings.count(id); BuildingID::advanceDwelling(id))
			{
				if(id == building->bid)
					break;
				++upgrade;
			}
			const int width = static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(sub["font"], FONT_TINY))->getStringWidth(subString));
			inkRows.push_back(inkFortLabel(sub, WidgetLayout::chineseNumber(upgrade + 1) + inkFortText("grade"), ETextAlignment::TOPLEFT, FONT_TINY, Point(width + 4, y), sub["levelColor"]));
		}

		// 五项数值、每周、可招
		const EFonts statFont = WidgetLayout::font(stats["font"], FONT_SMALL);
		const ColorRGBA statColor = WidgetLayout::color(built ? stats["color"] : stats["dimColor"], Colors::WHITE);
		const int statY = y + static_cast<int>(stats["y"].Integer());
		const std::vector<std::pair<std::string, std::string>> values = {
			{"attack", std::to_string(creature->getAttack(false))},
			{"defense", std::to_string(creature->getDefense(false))},
			{"damage", std::to_string(creature->getMinDamage(false)) + "–" + std::to_string(creature->getMaxDamage(false))},
			{"health", std::to_string(creature->getMaxHealth())},
			{"speed", std::to_string(creature->valOfBonuses(BonusType::STACKS_SPEED))},
		};
		for(const auto & [key, value] : values)
			inkRows.push_back(std::make_shared<CLabel>(static_cast<int>(columns[key].Integer()), statY, statFont, ETextAlignment::TOPLEFT, statColor, value));
		inkRows.push_back(std::make_shared<CLabel>(static_cast<int>(columns["weekly"].Integer()), statY, statFont, ETextAlignment::TOPLEFT,
			WidgetLayout::color(built ? rows["growth"]["color"] : stats["dimColor"], Colors::WHITE), "+" + std::to_string(inkTown->creatureGrowth(level))));
		if(built)
		{
			const JsonNode & available = rows["available"];
			inkRows.push_back(std::make_shared<CLabel>(static_cast<int>(columns["available"].Integer()), y + static_cast<int>(available["y"].Integer()), WidgetLayout::font(available["font"], FONT_MEDIUM),
				ETextAlignment::TOPLEFT, WidgetLayout::color(available["color"], Colors::WHITE), std::to_string(inkTown->creatures[level].first)));
		}
		else
		{
			const JsonNode & unbuilt = rows["unbuilt"];
			inkRows.push_back(std::make_shared<CLabel>(static_cast<int>(columns["available"].Integer()), y + static_cast<int>(unbuilt["y"].Integer()), WidgetLayout::font(unbuilt["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(unbuilt["color"], Colors::WHITE), inkFortText("unbuilt")));
		}

		// 点行选中看右栏，再点已选中的行开招收；右键看兵种详情
		MetaString hint = MetaString::createFromTextID("core.tcommand.21"); // Recruit %s
		hint.replaceNamePlural(creature->getId());
		inkRows.push_back(std::make_shared<CInkHotspot>(Rect(x0, y, static_cast<int>(rows["w"].Integer()), step - 2), [this, token, level, built]()
		{
			auto live = token.lock();
			if(!live || !*live)
				return;
			if(inkSelected == level)
			{
				if(built && GAME->interface()->castleInt)
					GAME->interface()->castleInt->builds->enterDwelling(level);
				return;
			}
			inkSelected = level;
			buildInkRows();
			buildInkDetail();
			redraw();
		}, [creature]()
		{
			ENGINE->windows().createAndPushWindow<CStackWindow>(creature, true);
		}, hint.toString(&GAME->translator())));
	}
}

void CFortScreen::buildInkDetail()
{
	OBJECT_CONSTRUCTION;
	inkDetail.clear();
	inkRecruit.reset();
	const JsonNode & layout = inkFortLayout();
	const JsonNode & detail = layout["detail"];
	const CCreature * creature = fortCreature(inkTown, inkSelected);
	if(!creature)
		return;
	const bool built = !inkTown->creatures[inkSelected].second.empty();

	// 兵种立像：底光 + 战斗动画（裁出站姿一块）
	if(auto stage = InkHud::Sprite::read(detail["stage"]).create())
		inkDetail.push_back(stage);
	const JsonNode & animNode = detail["anim"];
	if(!creature->animDefName.empty())
	{
		auto anim = std::make_shared<CCreatureAnim>(static_cast<int>(animNode["x"].Integer()), static_cast<int>(animNode["y"].Integer()), creature->animDefName);
		anim->clipRect(static_cast<int>(animNode["clipX"].Integer()) - (creature->isDoubleWide() ? static_cast<int>(animNode["wideShift"].Integer()) : 0), static_cast<int>(animNode["clipY"].Integer()),
			static_cast<int>(animNode["w"].Integer()), static_cast<int>(animNode["h"].Integer()));
		anim->startPreview(creature->hasBonusOfType(BonusType::SIEGE_WEAPON));
		inkDetail.push_back(anim);
	}
	inkDetail.push_back(inkFortLabel(detail["name"], creature->getNameSingularTranslated(), ETextAlignment::TOPCENTER, FONT_BIG));

	// 本周增长：各来源一行，合计
	inkDetail.push_back(inkFortLabel(detail["growthTitle"], inkFortText("growthTitle"), ETextAlignment::TOPLEFT, FONT_TINY));
	const JsonNode & growth = detail["growth"];
	const GrowthInfo info = inkTown->getGrowthInfo(inkSelected);
	if(info.entries.empty())
	{
		inkDetail.push_back(inkFortLabel(growth, inkFortText(built ? "growthNone" : "growthUnbuilt"), ETextAlignment::TOPLEFT, FONT_SMALL, Point(), growth["dimColor"]));
	}
	else
	{
		const int step = std::min<int>(static_cast<int>(growth["step"].Integer()), static_cast<int>(growth["area"].Integer()) / static_cast<int>(info.entries.size()));
		for(size_t i = 0; i < info.entries.size(); ++i)
		{
			const int y = static_cast<int>(growth["y"].Integer()) + static_cast<int>(i) * step;
			// 来源说明的文案末尾自带数（“基本生长率45”），右边另有一列数，这里去掉
			std::string description = info.entries[i].description;
			while(!description.empty() && std::strchr("0123456789+- ", description.back()))
				description.pop_back();
			inkDetail.push_back(std::make_shared<CLabel>(static_cast<int>(growth["x"].Integer()), y, WidgetLayout::font(growth["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
				WidgetLayout::color(growth["color"], Colors::WHITE), description, static_cast<int>(growth["right"].Integer() - growth["x"].Integer()) - 40));
			const int count = info.entries[i].count;
			inkDetail.push_back(std::make_shared<CLabel>(static_cast<int>(growth["right"].Integer()), y, WidgetLayout::font(growth["valueFont"], FONT_SMALL), ETextAlignment::TOPRIGHT,
				WidgetLayout::color(growth["valueColor"], Colors::WHITE), (i > 0 && count > 0 ? "+" : "") + std::to_string(count)));
		}
	}
	if(auto line = InkHud::Sprite::read(detail["line"]).create())
		inkDetail.push_back(line);
	const JsonNode & total = detail["total"];
	inkDetail.push_back(inkFortLabel(total, inkFortText("total")));
	inkDetail.push_back(std::make_shared<CLabel>(static_cast<int>(total["right"].Integer()), static_cast<int>(total["y"].Integer()) - 1, WidgetLayout::font(total["valueFont"], FONT_MEDIUM),
		ETextAlignment::TOPRIGHT, WidgetLayout::color(total["valueColor"], Colors::WHITE), std::to_string(inkTown->creatureGrowth(inkSelected))));

	// 单价：各资源图标 + 数
	const JsonNode & price = detail["price"];
	inkDetail.push_back(inkFortLabel(price, inkFortText("price"), ETextAlignment::TOPLEFT, FONT_TINY));
	{
		const int iconSize = static_cast<int>(price["icon"].Integer());
		const EFonts font = WidgetLayout::font(price["valueFont"], FONT_SMALL);
		int x = static_cast<int>(price["valueX"].Integer());
		const int y = static_cast<int>(price["y"].Integer()) - 3;
		const TResources cost = creature->getFullRecruitCost();
		for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		{
			if(!cost[resource])
				continue;
			auto icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
			inkDetail.push_back(std::make_shared<CCoverImage>(icon, Rect(x, y, iconSize, iconSize)));
			const std::string value = std::to_string(cost[resource]);
			inkDetail.push_back(std::make_shared<CLabel>(x + iconSize + 3, y + iconSize / 2, font, ETextAlignment::CENTERLEFT, WidgetLayout::color(price["valueColor"], Colors::WHITE), value));
			x += iconSize + 3 + static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(value)) + 10;
		}
	}
	// “百科 ›”：兵种详情窗
	const JsonNode & wiki = detail["wiki"];
	inkDetail.push_back(inkFortLabel(wiki, inkFortText("wiki"), ETextAlignment::TOPLEFT, FONT_TINY));
	inkDetail.push_back(std::make_shared<CInkHotspot>(WidgetLayout::rect(wiki, Rect(0, 0, 40, 14)), [creature]()
	{
		ENGINE->windows().createAndPushWindow<CStackWindow>(creature, true);
	}, nullptr, inkFortText("wikiHint")));

	// 招收键：开这一阶居所的招收窗；没建不可按
	const JsonNode & recruitNode = layout["recruit"];
	const int level = inkSelected;
	inkRecruit = std::make_shared<CButton>(WidgetLayout::point(recruitNode, Point(0, 0)), AnimationPath::fromJson(recruitNode["image"]), CButton::tooltip(inkFortText("recruit")), [level]()
	{
		if(GAME->interface()->castleInt)
			GAME->interface()->castleInt->builds->enterDwelling(level);
	}, EShortcut::GLOBAL_ACCEPT);
	inkRecruit->block(!built);
}

CFortScreen::CFortScreen(const CGTownInstance * town):
	CWindowObject(inkFortLayout().isStruct() ? PLAYER_COLORED : WidgetLayout::windowOptions(townLayout("fort"), PLAYER_COLORED | BORDERED),
		inkFortLayout().isStruct() ? ImagePath::fromJson(inkFortLayout()["background"]) : getBgName(town))
{
	OBJECT_CONSTRUCTION;
	ui32 fortSize = fortRowCount(town);

	if(inkFortLayout().isStruct())
	{
		ink = true;
		inkTown = town;
		// 默认选中第一个已建的居所
		for(ui32 i = 0; i < fortSize; ++i)
			if(!town->creatures[i].second.empty())
			{
				inkSelected = static_cast<int>(i);
				break;
			}
		buildInkFixed();
		buildInkRows();
		buildInkDetail();
		return;
	}

	const auto & fortBuilding = town->getTown()->buildings.at(BuildingID(town->fortLevel()+6));
	title = std::make_shared<CLabel>(400, 12, FONT_BIG, ETextAlignment::CENTER, WidgetLayout::color(townLayout("fort")["titleColor"], Colors::WHITE), fortBuilding->getNameTranslated());

	MetaString exitText = MetaString::createFromTextID("core.castinfo.6"); // Exit %s
	exitText.replaceTextID(fortBuilding->getNameTextID());
	exit = std::make_shared<CButton>(Point(748, 556), AnimationPath::builtin("TPMAGE1"), CButton::tooltip(exitText.toString(&GAME->translator())), [&](){ close(); }, EShortcut::GLOBAL_RETURN);

	std::vector<Point> positions =
	{
		Point(10,  22), Point(404, 22),
		Point(10, 155), Point(404,155),
		Point(10, 288), Point(404,288)
	};

	if(fortSize == GameConstants::CREATURES_PER_TOWN)
	{
		positions.push_back(Point(10, 421));
		positions.push_back(Point(404,421));
	}
	else
	{
		positions.push_back(Point(206,421));
	}

	for(ui32 i=0; i<fortSize; i++)
	{
		BuildingID buildingID;
		if(fortSize == town->getTown()->creatures.size())
		{
			BuildingID buildID = BuildingID(BuildingID::getDwellingFromLevel(i, 0));

			for(; town->getBuildings().count(buildID); BuildingID::advanceDwelling(buildID))
			{
				if(town->hasBuilt(buildID))
					buildingID = buildID;
			}
		}
		else
		{
			buildingID = BuildingID::SPECIAL_3;
		}

		recAreas.push_back(std::make_shared<RecruitArea>(positions[i].x, positions[i].y, town, i));
	}

	resdatabar = std::make_shared<CMinorResDataBar>();
	resdatabar->moveBy(pos.topLeft(), true);

	Rect barRect(4, 554, 740, 18);

	auto statusbarBackground = std::make_shared<CPicture>(background->getSurface(), barRect, 4, 554);
	statusbar = CGStatusBar::create(statusbarBackground);
}

ImagePath CFortScreen::getBgName(const CGTownInstance * town)
{
	if(fortRowCount(town) == GameConstants::CREATURES_PER_TOWN)
		return ImagePath::builtin("TPCASTL8");
	else
		return ImagePath::builtin("TPCASTL7");
}

void CFortScreen::creaturesChangedEventHandler()
{
	if(ink)
	{
		buildInkRows();
		buildInkDetail();
		redraw();
	}
	for(auto & elem : recAreas)
		elem->creaturesChangedEventHandler();

	GAME->interface()->castleInt->creaturesChangedEventHandler();
}

CFortScreen::RecruitArea::RecruitArea(int posX, int posY, const CGTownInstance * Town, int Level):
	town(Town),
	level(Level),
	availableCount(nullptr)
{
	OBJECT_CONSTRUCTION;
	pos.x +=posX;
	pos.y +=posY;
	pos.w = 386;
	pos.h = 126;

	if(!town->creatures[level].second.empty())
		addUsedEvents(LCLICK | HOVER);//Activate only if dwelling is present

	addUsedEvents(SHOW_POPUP);

	icons = std::make_shared<CPicture>(ImagePath::builtin("TPCAINFO"), 261, 3);

	if(getMyBuilding() != nullptr)
	{
		buildingIcon = std::make_shared<CAnimImage>(town->getTown()->clientInfo.buildingsIcons, getMyBuilding()->bid, 0, 4, 21);
		buildingName = std::make_shared<CLabel>(78, 101, FONT_SMALL, ETextAlignment::CENTER, townColor("fort", Colors::WHITE), getMyBuilding()->getNameTranslated(), 152);

		if(town->hasBuilt(getMyBuilding()->bid))
		{
			ui32 available = town->creatures[level].first;
			std::string availableText = LIBRARY->generaltexth->allTexts[217]+ std::to_string(available);
			availableCount = std::make_shared<CLabel>(78, 119, FONT_SMALL, ETextAlignment::CENTER, townColor("fort", Colors::WHITE), availableText);
		}
	}

	if(getMyCreature() != nullptr)
	{
		MetaString hoverTextMessage = MetaString::createFromTextID("core.tcommand.21"); // Recruit %s
		hoverTextMessage.replaceNamePlural(getMyCreature()->getId());
		hoverText = hoverTextMessage.toString(&GAME->translator());
		new CCreaturePic(159, 4, getMyCreature(), false);
		new CLabel(78,  11, FONT_SMALL, ETextAlignment::CENTER, townColor("fort", Colors::WHITE), getMyCreature()->getNamePluralTranslated(), 152);

		Rect sizes(287, 4, 96, 18);
		values.push_back(std::make_shared<LabeledValue>(sizes, LIBRARY->generaltexth->allTexts[190], LIBRARY->generaltexth->translate("core.castinfo.0"), getMyCreature()->getAttack(false)));
		sizes.y+=20;
		values.push_back(std::make_shared<LabeledValue>(sizes, LIBRARY->generaltexth->allTexts[191], LIBRARY->generaltexth->translate("core.castinfo.1"), getMyCreature()->getDefense(false)));
		sizes.y+=21;
		values.push_back(std::make_shared<LabeledValue>(sizes, LIBRARY->generaltexth->allTexts[199], LIBRARY->generaltexth->translate("core.castinfo.2"), getMyCreature()->getMinDamage(false), getMyCreature()->getMaxDamage(false)));
		sizes.y+=20;
		values.push_back(std::make_shared<LabeledValue>(sizes, LIBRARY->generaltexth->allTexts[388], LIBRARY->generaltexth->translate("core.castinfo.3"), getMyCreature()->getMaxHealth()));
		sizes.y+=21;
		values.push_back(std::make_shared<LabeledValue>(sizes, LIBRARY->generaltexth->allTexts[193], LIBRARY->generaltexth->translate("core.castinfo.4"), getMyCreature()->valOfBonuses(BonusType::STACKS_SPEED)));
		sizes.y+=20;
		values.push_back(std::make_shared<LabeledValue>(sizes, LIBRARY->generaltexth->allTexts[194], LIBRARY->generaltexth->translate("core.castinfo.5"), town->creatureGrowth(level)));
	}
}

const CCreature * CFortScreen::RecruitArea::getMyCreature()
{
	return fortCreature(town, level);
}

const CBuilding * CFortScreen::RecruitArea::getMyBuilding()
{
	return fortBuilding(town, level);
}

void CFortScreen::RecruitArea::hover(bool on)
{
	if(on)
		ENGINE->statusbar()->write(hoverText);
	else
		ENGINE->statusbar()->clear();
}

void CFortScreen::RecruitArea::creaturesChangedEventHandler()
{
	if(availableCount)
	{
		std::string availableText = LIBRARY->generaltexth->allTexts[217] + std::to_string(town->creatures[level].first);
		availableCount->setText(availableText);
	}
}

void CFortScreen::RecruitArea::clickPressed(const Point & cursorPosition)
{
	GAME->interface()->castleInt->builds->enterDwelling(level);
}

void CFortScreen::RecruitArea::showPopupWindow(const Point & cursorPosition)
{
	if (getMyCreature() != nullptr)
		ENGINE->windows().createAndPushWindow<CStackWindow>(getMyCreature(), true);
}

/// 藏经阁水墨布局：townWindows.json "mageGuild"."ink"（概念图 35，整屏，逻辑像素）。
/// "background"、"back"、"title"、"subtitle"、"building"{"x","y","w","h","caption"}、"statusbar"{"x","y","w","h","color"}；
/// "rows"{"y","step","labelX","labelDY","lineX","lineW","lineDY","line","lock"{"image","x","dy","text"},"cardX","cardDY","maxStep","right"}；
/// "card"{"w","h","images"{学派},"selected"{"image","x","y"},"name","seal"{"images"{学派},"x","y","w","h","font","color"},"cost"}；
/// "detail"{"name","nameColors"{学派},"tags"{"x","y","w","h","gap","images"{学派、plain、red},"font","colors"},"description","masteryTitle",
/// "mastery"{"x","y","step","label","text","cost","highlight"},"rule","heroTitle","hero"{"portrait","frame","name","status","line","note","none"}}；
/// "book"、"leave" 两键
static const JsonNode & inkGuildLayout()
{
	return townLayout("mageGuild")["ink"];
}

static std::string inkGuildText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkGuild." + key);
}

static std::shared_ptr<CLabel> inkGuildLabel(const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, EFonts fallback = FONT_SMALL, const Point & offset = Point(), int maxWidth = 0)
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(node["color"], Colors::WHITE), text, maxWidth);
}

/// 功法的学派键：四系全有为 all，否则按火、水、土、风取第一个
static std::string inkSpellSchool(const CSpell * spell)
{
	const bool fire = spell->hasSchool(SpellSchool::FIRE);
	const bool water = spell->hasSchool(SpellSchool::WATER);
	const bool earth = spell->hasSchool(SpellSchool::EARTH);
	const bool air = spell->hasSchool(SpellSchool::AIR);
	if((fire && water && earth && air) || !(fire || water || earth || air))
		return "all";
	return fire ? "fire" : water ? "water" : earth ? "earth" : "air";
}

CMageGuildScreen::CMageGuildScreen(CCastleInterface * owner, const ImagePath & imagename)
	: CWindowObject(inkGuildLayout().isStruct() ? PLAYER_COLORED : WidgetLayout::windowOptions(townLayout("mageGuild"), BORDERED),
		inkGuildLayout().isStruct() ? ImagePath::fromJson(inkGuildLayout()["background"]) : WidgetLayout::image(townLayout("mageGuild")["background"], imagename)), townId(owner->town->id)
{
	OBJECT_CONSTRUCTION;

	if(inkGuildLayout().isStruct())
	{
		ink = true;
		buildInkFixed(owner);
		updateSpells(townId);
		return;
	}

	auto guildWindow = owner->town->getTown()->clientInfo.guildWindow;
	assert(guildWindow.size() == 1 || guildWindow.size() == GAME->interface()->castleInt->town->getTown()->mageLevel);
	auto selectedGuildWindow = guildWindow.size() == 1 ? guildWindow[0] : guildWindow[owner->town->mageGuildLevel() - 1];

	auto windowPosition = owner->town->getTown()->clientInfo.guildWindowPosition;
	if(windowPosition == Point(0, 0)) // TODO: remove legacy for compatibility
		windowPosition = Point(332, 76);
	// 布局 "hideWindow": true 时不画阵营的行会小图（统一底图自带楼阁）
	if(!townLayout("mageGuild")["hideWindow"].Bool())
		window = std::make_shared<CPicture>(selectedGuildWindow, windowPosition.x, windowPosition.y);

	resdatabar = std::make_shared<CMinorResDataBar>();
	resdatabar->moveBy(pos.topLeft(), true);

	Rect barRect(7, 556, 737, 18);

	auto statusbarBackground = std::make_shared<CPicture>(background->getSurface(), barRect, 7, 556);
	statusbar = CGStatusBar::create(statusbarBackground);

	exit = std::make_shared<CButton>(Point(748, 556), AnimationPath::builtin("TPMAGE1.DEF"), CButton::tooltip(LIBRARY->generaltexth->allTexts[593]), [&](){ close(); }, EShortcut::GLOBAL_RETURN);

	updateSpells(townId);
}

CMageGuildScreen::~CMageGuildScreen()
{
	*inkAlive = false;
}

const CGHeroInstance * CMageGuildScreen::inkHero() const
{
	const CGTownInstance * town = GAME->interface()->cb->getTown(townId);
	if(town->getVisitingHero())
		return town->getVisitingHero();
	return town->getGarrisonHero();
}

void CMageGuildScreen::buildInkFixed(CCastleInterface * owner)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkGuildLayout();
	const CGTownInstance * town = owner->town;

	const JsonNode & backNode = layout["back"];
	exit = std::make_shared<CButton>(WidgetLayout::point(backNode, Point(0, 0)), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(LIBRARY->generaltexth->allTexts[593]),
		[this](){ close(); }, EShortcut::GLOBAL_RETURN);
	const JsonNode & leaveNode = layout["leave"];
	auto leave = std::make_shared<CButton>(WidgetLayout::point(leaveNode, Point(0, 0)), AnimationPath::fromJson(leaveNode["image"]), CButton::tooltip(LIBRARY->generaltexth->allTexts[593]),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL);
	inkFixed.push_back(leave);

	inkFixed.push_back(inkGuildLabel(layout["title"], inkGuildText("title"), ETextAlignment::TOPLEFT, FONT_BIG));
	MetaString subtitle = MetaString::createFromRawString(inkGuildText("subtitle"));
	subtitle.replaceRawString(WidgetLayout::chineseNumber(town->mageGuildLevel()));
	inkFixed.push_back(inkGuildLabel(layout["subtitle"], subtitle.toString(&GAME->translator())));

	// 楼阁图：已建的最高一层藏经阁的建筑画
	const JsonNode & building = layout["building"];
	std::shared_ptr<IImage> picture;
	for(const auto & structure : town->getTown()->clientInfo.structures)
	{
		if(!structure->building || structure->defName.empty() || !town->hasBuilt(structure->building->bid))
			continue;
		if(structure->building->getBase() == BuildingID::MAGES_GUILD_1)
			picture = ENGINE->renderHandler().loadImage(structure->defName, 0, 0, EImageBlitMode::COLORKEY);
	}
	if(picture)
		inkFixed.push_back(std::make_shared<CInkFitImage>(picture, WidgetLayout::rect(building, Rect(0, 0, 160, 340)), false));
	MetaString caption = MetaString::createFromRawString(inkGuildText("caption"));
	caption.replaceRawString(GAME->translator().translate(town->getNameTextID()));
	caption.replaceRawString(WidgetLayout::chineseNumber(town->mageGuildLevel()));
	inkFixed.push_back(inkGuildLabel(building["caption"], caption.toString(&GAME->translator()), ETextAlignment::TOPCENTER, FONT_TINY));

	const JsonNode & bar = layout["statusbar"];
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), WidgetLayout::rect(bar, Rect(0, 0, 400, 16)), bar["x"].Integer(), bar["y"].Integer()));
	statusbar->setTextColor(WidgetLayout::color(bar["color"], Colors::WHITE));
}

void CMageGuildScreen::buildInk()
{
	OBJECT_CONSTRUCTION;
	inkParts.clear();
	const JsonNode & layout = inkGuildLayout();
	const CGTownInstance * town = GAME->interface()->cb->getTown(townId);
	const int levels = town->getTown()->mageLevel;
	const int built = town->mageGuildLevel();

	const JsonNode & rows = layout["rows"];
	const JsonNode & card = layout["card"];
	const int cardW = static_cast<int>(card["w"].Integer());
	const int cardH = static_cast<int>(card["h"].Integer());
	std::weak_ptr<bool> token = inkAlive;
	for(int level = levels; level >= 1; --level)
	{
		const int rowY = static_cast<int>(rows["y"].Integer()) + (levels - level) * static_cast<int>(rows["step"].Integer());
		const bool open = level <= built;
		const JsonNode & label = rows["label"];
		inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(rows["labelX"].Integer()), rowY + static_cast<int>(rows["labelDY"].Integer()),
			WidgetLayout::font(label["font"], FONT_MEDIUM), ETextAlignment::TOPLEFT, WidgetLayout::color(open ? label["color"] : label["dimColor"], Colors::WHITE),
			WidgetLayout::chineseNumber(level) + inkGuildText("floor")));
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rows["line"]), Point(static_cast<int>(rows["lineX"].Integer()), rowY + static_cast<int>(rows["lineDY"].Integer()))));
		if(!open)
		{
			// 未开的层：暗框 + 需营建哪一层
			const JsonNode & lock = rows["lock"];
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(lock["image"]), Point(static_cast<int>(lock["x"].Integer()), rowY + static_cast<int>(lock["dy"].Integer()))));
			const BuildingID guild(BuildingID::MAGES_GUILD_1 + level - 1);
			std::string need;
			if(town->getTown()->buildings.count(guild))
				need = town->getTown()->buildings.at(guild)->getNameTranslated();
			MetaString line = MetaString::createFromRawString(inkGuildText("locked"));
			line.replaceRawString(need);
			inkParts.push_back(inkGuildLabel(lock["text"], line.toString(&GAME->translator()), ETextAlignment::CENTERLEFT, FONT_SMALL, Point(0, rowY)));
			continue;
		}

		const size_t count = level - 1 < static_cast<int>(town->spells.size()) ? std::min<size_t>(town->spellsAtLevel(level, false), town->spells[level - 1].size()) : 0;
		if(count == 0)
		{
			inkParts.push_back(inkGuildLabel(rows["lock"]["text"], inkGuildText("noSpells"), ETextAlignment::CENTERLEFT, FONT_SMALL, Point(0, rowY)));
			continue;
		}
		const int cardX = static_cast<int>(rows["cardX"].Integer());
		const int right = static_cast<int>(rows["right"].Integer());
		const int step = count > 1 ? std::min<int>(static_cast<int>(rows["maxStep"].Integer()), (right - cardX - cardW) / static_cast<int>(count - 1)) : 0;
		for(size_t j = 0; j < count; ++j)
		{
			const CSpell * spell = town->spells[level - 1][j].toSpell();
			if(!spell)
				continue;
			const Point at(cardX + static_cast<int>(j) * step, rowY + static_cast<int>(rows["cardDY"].Integer()));
			const std::string school = inkSpellSchool(spell);
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(card["images"][school]), at));
			if(spell == inkSelected)
				if(auto selectedFrame = InkHud::Sprite::read(card["selected"]).create(at))
					inkParts.push_back(selectedFrame);
			inkParts.push_back(inkGuildLabel(card["name"], spell->getNameTranslated(), ETextAlignment::TOPLEFT, FONT_MEDIUM, at, cardW - static_cast<int>(card["name"]["x"].Integer()) - 4));
			const JsonNode & seal = card["seal"];
			const Point sealAt = at + WidgetLayout::point(seal, Point());
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(seal["images"][school]), sealAt));
			inkParts.push_back(std::make_shared<CLabel>(sealAt.x + static_cast<int>(seal["w"].Integer()) / 2, sealAt.y + static_cast<int>(seal["h"].Integer()) / 2,
				WidgetLayout::font(seal["font"], FONT_SMALL), ETextAlignment::CENTER, WidgetLayout::color(seal["color"], Colors::WHITE), inkGuildText("seal." + school)));
			MetaString cost = MetaString::createFromRawString(inkGuildText("cost"));
			cost.replaceNumber(spell->getCost(0));
			inkParts.push_back(inkGuildLabel(card["cost"], cost.toString(&GAME->translator()), ETextAlignment::CENTERLEFT, FONT_SMALL, at));
			// 点卡选中看右栏；右键看功法说明
			inkParts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(cardW, cardH)), [this, token, spell]()
			{
				auto live = token.lock();
				if(!live || !*live || inkSelected == spell)
					return;
				inkSelected = spell;
				buildInk();
				buildInkDetail();
				redraw();
			}, [spell]()
			{
				CRClickPopup::createAndPush(spell->getDescriptionTranslated(0), std::make_shared<CComponent>(ComponentType::SPELL, spell->id));
			}, spell->getNameTranslated()));
		}
	}
}

void CMageGuildScreen::buildInkDetail()
{
	OBJECT_CONSTRUCTION;
	inkDetail.clear();
	inkBook.reset();
	const JsonNode & detail = inkGuildLayout()["detail"];
	const CGTownInstance * town = GAME->interface()->cb->getTown(townId);
	const CGHeroInstance * hero = inkHero();
	if(!inkSelected)
	{
		inkDetail.push_back(inkGuildLabel(detail["empty"], inkGuildText("empty")));
		return;
	}
	const CSpell * spell = inkSelected;
	const std::string school = inkSpellSchool(spell);

	// 名、标签（学派、层、伤害 / 增益 / 减益）
	const JsonNode & nameNode = detail["name"];
	const Point nameAt = WidgetLayout::point(nameNode, Point());
	inkDetail.push_back(std::make_shared<CLabel>(nameAt.x, nameAt.y, WidgetLayout::font(nameNode["font"], FONT_BIG), ETextAlignment::TOPLEFT,
		WidgetLayout::color(detail["nameColors"][school], Colors::WHITE), spell->getNameTranslated()));
	{
		const JsonNode & tags = detail["tags"];
		std::vector<std::pair<std::string, std::string>> items = {{school, inkGuildText("school." + school)},
			{"plain", WidgetLayout::chineseNumber(spell->getLevel()) + inkGuildText("floor")}};
		if(spell->isDamage())
			items.emplace_back("red", inkGuildText("kind.damage"));
		else if(spell->isPositive())
			items.emplace_back("plain", inkGuildText("kind.positive"));
		else if(spell->isNegative())
			items.emplace_back("red", inkGuildText("kind.negative"));
		const int w = static_cast<int>(tags["w"].Integer());
		const int h = static_cast<int>(tags["h"].Integer());
		int x = static_cast<int>(tags["x"].Integer());
		const int y = static_cast<int>(tags["y"].Integer());
		for(const auto & [style, label] : items)
		{
			inkDetail.push_back(std::make_shared<CPicture>(ImagePath::fromJson(tags["images"][style]), Point(x, y)));
			inkDetail.push_back(std::make_shared<CLabel>(x + w / 2, y + h / 2, WidgetLayout::font(tags["font"], FONT_TINY), ETextAlignment::CENTER,
				WidgetLayout::color(tags["colors"][style], Colors::WHITE), label));
			x += w + static_cast<int>(tags["gap"].Integer());
		}
	}

	// 说明：按来访修士的造诣（无修士按无造诣）
	const int mastery = hero ? hero->getSpellSchoolLevel(spell) : -1;
	const JsonNode & description = detail["description"];
	inkDetail.push_back(std::make_shared<CTextBox>(spell->getDescriptionTranslated(std::max(0, mastery)), WidgetLayout::rect(description, Rect(0, 0, 230, 40)), -1,
		WidgetLayout::font(description["font"], FONT_SMALL), ETextAlignment::TOPLEFT, WidgetLayout::color(description["color"], Colors::WHITE)));

	// 四档造诣：档名、该档说明（截成一行）、耗灵；来访修士所在一档高亮
	MetaString masteryTitle = MetaString::createFromRawString(inkGuildText("masteryTitle"));
	masteryTitle.replaceRawString(inkGuildText("school." + school));
	inkDetail.push_back(inkGuildLabel(detail["masteryTitle"], masteryTitle.toString(&GAME->translator()), ETextAlignment::TOPLEFT, FONT_TINY));
	const JsonNode & rows = detail["mastery"];
	for(int level = 0; level < 4; ++level)
	{
		const Point at = WidgetLayout::point(rows, Point()) + Point(0, level * static_cast<int>(rows["step"].Integer()));
		const bool current = level == mastery;
		if(current)
			if(auto highlight = InkHud::Sprite::read(rows["highlight"]).create(at))
				inkDetail.push_back(highlight);
		const JsonNode & label = rows["label"];
		inkDetail.push_back(std::make_shared<CLabel>(at.x + static_cast<int>(label["x"].Integer()), at.y + static_cast<int>(label["y"].Integer()), WidgetLayout::font(label["font"], FONT_MEDIUM),
			ETextAlignment::CENTERLEFT, WidgetLayout::color(current ? label["currentColor"] : label["color"], Colors::WHITE), inkGuildText("mastery." + std::to_string(level))));
		const JsonNode & line = rows["text"];
		inkDetail.push_back(std::make_shared<CLabel>(at.x + static_cast<int>(line["x"].Integer()), at.y + static_cast<int>(line["y"].Integer()), WidgetLayout::font(line["font"], FONT_TINY),
			ETextAlignment::CENTERLEFT, WidgetLayout::color(current ? line["currentColor"] : line["color"], Colors::WHITE), spell->getDescriptionTranslated(level), static_cast<int>(line["w"].Integer())));
		const JsonNode & cost = rows["cost"];
		inkDetail.push_back(std::make_shared<CLabel>(at.x + static_cast<int>(cost["x"].Integer()), at.y + static_cast<int>(cost["y"].Integer()), WidgetLayout::font(cost["font"], FONT_SMALL),
			ETextAlignment::CENTERRIGHT, WidgetLayout::color(cost["color"], Colors::WHITE), std::to_string(spell->getCost(level))));
	}
	if(auto rule = InkHud::Sprite::read(detail["rule"]).create())
		inkDetail.push_back(rule);

	// 来访修士：头像、名、是否已参悟、本系造诣与本阁已悟几门、参悟不了的原因
	inkDetail.push_back(inkGuildLabel(detail["heroTitle"], inkGuildText("heroTitle"), ETextAlignment::TOPLEFT, FONT_TINY));
	const JsonNode & heroNode = detail["hero"];
	if(!hero)
	{
		inkDetail.push_back(inkGuildLabel(heroNode["none"], inkGuildText("noHero"), ETextAlignment::TOPLEFT, FONT_SMALL));
	}
	else
	{
		const JsonNode & portrait = heroNode["portrait"];
		auto face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("portraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		inkDetail.push_back(std::make_shared<CCoverImage>(face, WidgetLayout::rect(portrait, Rect(0, 0, 39, 39))));
		if(auto frame = InkHud::Sprite::read(heroNode["frame"]).create())
			inkDetail.push_back(frame);
		const std::string heroName = GAME->translator().translate(hero->getNameTextID());
		const JsonNode & heroLabel = heroNode["name"];
		inkDetail.push_back(inkGuildLabel(heroLabel, heroName));
		const bool known = hero->spellbookContainsSpell(spell->id);
		const JsonNode & status = heroNode["status"];
		const int statusX = static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(heroLabel["font"], FONT_SMALL))->getStringWidth(heroName)) + 8;
		inkDetail.push_back(std::make_shared<CLabel>(static_cast<int>(heroLabel["x"].Integer()) + statusX, static_cast<int>(heroLabel["y"].Integer()) + static_cast<int>(status["dy"].Integer()),
			WidgetLayout::font(status["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(known ? status["knownColor"] : status["unknownColor"], Colors::WHITE),
			inkGuildText(known ? "known" : "unknown")));
		int total = 0;
		int learned = 0;
		for(int level = 0; level < town->mageGuildLevel() && level < static_cast<int>(town->spells.size()); ++level)
			for(size_t j = 0; j < std::min<size_t>(town->spellsAtLevel(level + 1, false), town->spells[level].size()); ++j)
			{
				++total;
				if(hero->spellbookContainsSpell(town->spells[level][j]))
					++learned;
			}
		MetaString line = MetaString::createFromRawString(inkGuildText("heroLine"));
		line.replaceRawString(inkGuildText("school." + school));
		line.replaceRawString(inkGuildText("masteryName." + std::to_string(std::max(0, mastery))));
		line.replaceNumber(total);
		line.replaceNumber(learned);
		inkDetail.push_back(inkGuildLabel(heroNode["line"], line.toString(&GAME->translator()), ETextAlignment::TOPLEFT, FONT_TINY));
		std::string note;
		if(!hero->hasSpellbook())
			note = inkGuildText("noBook");
		else if(!known && !hero->canLearnSpell(spell))
			note = inkGuildText("cannotLearn");
		if(!note.empty())
		{
			MetaString noteLine = MetaString::createFromRawString(note);
			noteLine.replaceRawString(heroName);
			noteLine.replaceRawString(spell->getNameTranslated());
			const JsonNode & noteNode = heroNode["note"];
			inkDetail.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(noteNode, Rect(0, 0, 230, 40)), WidgetLayout::font(noteNode["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(noteNode["color"], Colors::WHITE), noteLine.toString(&GAME->translator())));
		}
	}

	// 功法玉册键：看来访修士的法术书
	const JsonNode & bookNode = inkGuildLayout()["book"];
	inkBook = std::make_shared<CButton>(WidgetLayout::point(bookNode, Point(0, 0)), AnimationPath::fromJson(bookNode["image"]), CButton::tooltip(inkGuildText("book")), [hero]()
	{
		if(hero && hero->hasSpellbook())
			CInkSpellWindow::show(hero, GAME->interface(), false);
	});
	inkBook->block(!hero || !hero->hasSpellbook());
}

void CMageGuildScreen::updateSpells(ObjectInstanceID tID)
{
	if(tID != townId)
		return;

	if(ink)
	{
		// 默认选中已开最高一层的第一门
		const CGTownInstance * town = GAME->interface()->cb->getTown(townId);
		if(!inkSelected)
			for(int level = town->mageGuildLevel(); level >= 1 && !inkSelected; --level)
				if(level - 1 < static_cast<int>(town->spells.size()) && !town->spells[level - 1].empty() && town->spellsAtLevel(level, false) > 0)
					inkSelected = town->spells[level - 1][0].toSpell();
		buildInk();
		buildInkDetail();
		redraw();
		return;
	}

	OBJECT_CONSTRUCTION;

	spells.clear();
	emptyScrolls.clear();

	const CGTownInstance * town = GAME->interface()->cb->getTown(townId);

	auto positions = town->getTown()->clientInfo.guildSpellPositions;
	// 布局 "spellPositions"：[[{x,y}, ...] 每层一组]，给了就代替阵营配置（统一底图上功法格的位置）
	const JsonNode & layoutPositions = townLayout("mageGuild")["spellPositions"];
	if(layoutPositions.isVector())
	{
		positions.clear();
		for(const auto & row : layoutPositions.Vector())
		{
			positions.emplace_back();
			for(const auto & cell : row.Vector())
				positions.back().push_back(WidgetLayout::point(cell, Point()));
		}
	}
	if(!positions.size()) // TODO: remove legacy for compatibility
		positions =
		{
			{Point(222,445), Point(312,445), Point(402,445), Point(520,445), Point(610,445), Point(700,445)},
			{Point(48,53),   Point(48,147),  Point(48,241),  Point(48,335),  Point(48,429)},
			{Point(570,82),  Point(672,82),  Point(570,157), Point(672,157)},
			{Point(183,42),  Point(183,148), Point(183,253)},
			{Point(491,325), Point(591,325)}
		};

	for(uint32_t i=0; i<town->getTown()->mageLevel; i++)
	{
		uint32_t spellCount = town->spellsAtLevel(i+1,false); //spell at level with -1 hmmm?
		for(uint32_t j=0; j<spellCount; j++)
		{
			if (town->hasBuilt(BuildingSubID::AURORA_BOREALIS))
			{
				std::string auroraBorealisName = town->getTown()->getSpecialBuilding(BuildingSubID::AURORA_BOREALIS)->getNameTranslated();

				auroraBorealisScrolls.push_back(std::make_shared<ScrollAllSpells>(positions[i][j], auroraBorealisName));
			}
			else if(i<town->mageGuildLevel() && town->spells[i].size()>j)
			{
				spells.push_back(std::make_shared<Scroll>(positions[i][j], town->spells[i][j].toSpell(), townId));
			}
			else
				emptyScrolls.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("TPMAGES.DEF"), 1, 0, positions[i][j].x, positions[i][j].y));
		}
	}

	redraw();
}

CMageGuildScreen::ScrollAllSpells::ScrollAllSpells(Point position, const std::string & buildingName)
{
	constexpr int auroraBorealisImageIndex = 70;

	OBJECT_CONSTRUCTION;
	pos += position;
	image = std::make_shared<CAnimImage>(AnimationPath::builtin("SPELLSCR"), auroraBorealisImageIndex);
	pos = image->pos;

	MetaString description;
	description.appendTextID("core.genrltxt.714");
	description.replaceRawString(buildingName);

	text = std::make_shared<LRClickableAreaWText>(Rect(Point(), pos.dimensions()), description.toString(&GAME->translator()), description.toString(&GAME->translator()) );
}

CMageGuildScreen::Scroll::Scroll(Point position, const CSpell *Spell, ObjectInstanceID townId)
	: spell(Spell), townId(townId)
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(LCLICK | SHOW_POPUP | HOVER);
	pos += position;
	image = std::make_shared<CAnimImage>(AnimationPath::builtin("SPELLSCR"), spell->id.getNum());
	pos = image->pos;
}

void CMageGuildScreen::Scroll::clickPressed(const Point & cursorPosition)
{
	const CGTownInstance * town = GAME->interface()->cb->getTown(townId);
	if(GAME->interface()->cb->getSettings().getBoolean(EGameSettings::TOWNS_SPELL_RESEARCH) && town->spellResearchAllowed)
	{
		int level = -1;
		for(int i = 0; i < town->spells.size(); i++)
			if(vstd::find_pos(town->spells[i], spell->id) != -1)
				level = i;
				
		if(town->spellResearchCounterDay >= GAME->interface()->cb->getSettings().getValue(EGameSettings::TOWNS_SPELL_RESEARCH_PER_DAY).Vector()[level].Float())
		{
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.spellResearch.comeAgain"));
			return;
		}

		ResourceSet costBase;
		costBase.resolveFromJson(GAME->interface()->cb->getSettings().getValue(EGameSettings::TOWNS_SPELL_RESEARCH_COST).Vector()[level]);
		double pastResearchesCostMultiplier = GAME->interface()->cb->getSettings().getValue(EGameSettings::TOWNS_SPELL_RESEARCH_COST_MULTIPLIER_PER_RESEARCH).Vector()[level].Float();
		double pastRerollsCostMultiplier = GAME->interface()->cb->getSettings().getValue(EGameSettings::TOWNS_SPELL_RESEARCH_COST_MULTIPLIER_PER_REROLL).Vector()[level].Float();
		double pastResearchesCurrentMultiplier = std::pow(pastResearchesCostMultiplier, town->spellResearchAcceptedCounter);
		double pastRerollsCurrentMultiplier = std::pow(pastRerollsCostMultiplier, town->spellResearchPendingRerollsCounters[level]);
		ResourceSet cost = costBase.multipliedBy(pastResearchesCurrentMultiplier * pastRerollsCurrentMultiplier);

		std::vector<std::shared_ptr<CComponent>> resComps;

		int index = town->spellsAtLevel(level, false);
		if (index >= town->spells[level].size())
		{
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.spellResearch.noMoreSpells"));
			return;
		}
		auto newSpell = town->spells[level].at(index);
		resComps.push_back(std::make_shared<CComponent>(ComponentType::SPELL, spell->id));
		resComps.push_back(std::make_shared<CComponent>(ComponentType::SPELL, newSpell));
		resComps.back()->newLine = true;
		for(TResources::nziterator i(cost); i.valid(); i++)
		{
			resComps.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE, i->resType, i->resVal, CComponent::ESize::medium));
		}

		MetaString text;
		text.appendTextID(GAME->interface()->cb->getResourceAmount().canAfford(cost) ? "vcmi.spellResearch.pay" : "vcmi.spellResearch.canNotAfford");
		text.replaceTokenTextID("%SPELL1", spell->id.toSpell()->getNameTextID());
		text.replaceTokenTextID("%SPELL2", newSpell.toSpell()->getNameTextID());
		auto temp = std::make_shared<CSpellResearchDialog>(text.toString(&GAME->translator()), resComps, town, spell->id, GAME->interface()->cb->getResourceAmount().canAfford(cost));

		ENGINE->windows().pushWindow(temp);
	}
	else
		GAME->interface()->showInfoDialog(spell->getDescriptionTranslated(0), std::make_shared<CComponent>(ComponentType::SPELL, spell->id));
}

void CMageGuildScreen::Scroll::showPopupWindow(const Point & cursorPosition)
{
	CRClickPopup::createAndPush(spell->getDescriptionTranslated(0), std::make_shared<CComponent>(ComponentType::SPELL, spell->id));
}

void CMageGuildScreen::Scroll::hover(bool on)
{
	if(on)
		ENGINE->statusbar()->write(spell->getNameTranslated());
	else
		ENGINE->statusbar()->clear();

}

CBlacksmithDialog::CBlacksmithDialog(bool possible, ArtifactID aid, ArtifactID existingArtifact, ObjectInstanceID hid):
	CWindowObject(PLAYER_COLORED, ImagePath::builtin("TPSMITH"))
{
	OBJECT_CONSTRUCTION;

	Rect barRect(8, pos.h - 26, pos.w - 16, 19);

	auto statusbarBackground = std::make_shared<CPicture>(background->getSurface(), barRect, 8, pos.h - 26);
	statusbar = CGStatusBar::create(statusbarBackground);

	animBG = std::make_shared<CPicture>(ImagePath::builtin("TPSMITBK"), 64, 50);
	animBG->needRefresh = true;

	const CCreature * creature = aid.toArtifact()->getWarMachine().toCreature();
	anim = std::make_shared<CCreatureAnim>(64, 50, creature->animDefName);
	anim->clipRect(113,125,200,150);

	MetaString titleString;
	titleString.appendTextID("core.genrltxt.274");
	titleString.replaceTextID(creature->getNameSingularTextID());

	MetaString buyText;
	buyText.appendTextID("core.genrltxt.595");
	buyText.replaceTextID(creature->getNameSingularTextID());

	MetaString cancelText;
	cancelText.appendTextID("core.genrltxt.596");
	cancelText.replaceTextID(creature->getNameSingularTextID());

	std::string costString = std::to_string(aid.toEntity(LIBRARY)->getPrice());

	title = std::make_shared<CLabel>(165, 28, FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, titleString.toString(&GAME->translator()));
	costText = std::make_shared<CLabel>(165, 218, FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, LIBRARY->generaltexth->translate("core.jktext.43"));
	costValue = std::make_shared<CLabel>(165, 292, FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, costString);
	buy = std::make_shared<CButton>(Point(42, 312), AnimationPath::builtin("IBUY30.DEF"), CButton::tooltip(buyText.toString(&GAME->translator())), [&](){ close(); }, EShortcut::GLOBAL_ACCEPT);
	cancel = std::make_shared<CButton>(Point(224, 312), AnimationPath::builtin("ICANCEL.DEF"), CButton::tooltip(cancelText.toString(&GAME->translator())), [&](){ close(); }, EShortcut::GLOBAL_CANCEL);

	if(possible)
	{
		if (existingArtifact.hasValue())
		{
			MetaString message;
			message.appendTextID("vcmi.townWindow.blacksmith.replaceWarMachine");
			message.replaceName(existingArtifact);
			message.replaceName(aid);

			buy->addCallback([=](){
				GAME->interface()->showYesNoDialog(
					message.toString(&GAME->translator()),
					[hid, aid](){ GAME->interface()->cb->buyArtifact(GAME->interface()->cb->getHero(hid),aid); },
					nullptr);
			});

		}
		else
			buy->addCallback([hid, aid](){ GAME->interface()->cb->buyArtifact(GAME->interface()->cb->getHero(hid),aid); });
	}
	else
		buy->block(true);

	costIcon = std::make_shared<CAnimImage>(AnimationPath::builtin("RESOURCE"), GameResID(EGameResID::GOLD).getNum(), 0, 148, 244);
}
