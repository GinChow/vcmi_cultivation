/*
 * CGTownInstance.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "CGTownInstance.h"

#include "TownBuildingInstance.h"

#include "../IGameSettings.h"
#include "../bonuses/Bonus.h"
#include "../battle/IBattleInfoCallback.h"
#include "../battle/BattleLayout.h"
#include "../CConfigHandler.h"
#include "../CCreatureHandler.h"
#include "../texts/CGeneralTextHandler.h"
#include "../gameState/CGameState.h"
#include "../gameState/UpgradeInfo.h"
#include "../mapping/CCastleEvent.h"
#include "../mapping/CMap.h"
#include "../CPlayerState.h"
#include "../StartInfo.h"
#include "../TerrainHandler.h"
#include "../callback/IGameInfoCallback.h"
#include "../callback/IGameEventCallback.h"
#include "../callback/IGameRandomizer.h"
#include "../entities/building/CBuilding.h"
#include "../entities/faction/CTownHandler.h"
#include "../entities/ResourceTypeHandler.h"
#include "../mapObjectConstructors/AObjectTypeHandler.h"
#include "../mapObjectConstructors/CObjectClassesHandler.h"
#include "CGHeroInstance.h"
#include "ObjectTemplate.h"
#include "../modding/ModScope.h"
#include "../networkPacks/StackLocation.h"
#include "../networkPacks/PacksForClient.h"
#include "../networkPacks/PacksForClientBattle.h"
#include "../serializer/JsonSerializeFormat.h"
#include "../cultivation/CultivationLogic.h"
#include "../cultivation/CultivationRules.h"
#include "../cultivation/CultivationState.h"

#include <vstd/RNG.h>

int CGTownInstance::getSightRadius() const
{
	int baseValue = LIBRARY->engineSettings()->getInteger(EGameSettings::TOWNS_BASE_SCOUNTING_RANGE);
	return applyBonuses(BonusType::SIGHT_RADIUS, baseValue);
}

void CGTownInstance::setPropertyDer(ObjProperty what, ObjPropertyID identifier)
{
///this is freakin' overcomplicated solution
	switch (what)
	{
		case ObjProperty::STRUCTURE_ADD_VISITING_HERO:
			rewardableBuildings.at(identifier.getNum())->setProperty(ObjProperty::VISITORS, getVisitingHero()->id);
			break;
		case ObjProperty::STRUCTURE_CLEAR_VISITORS:
			rewardableBuildings.at(identifier.getNum())->setProperty(ObjProperty::STRUCTURE_CLEAR_VISITORS, NumericID(0));
			break;
		case ObjProperty::STRUCTURE_ADD_GARRISONED_HERO: //add garrisoned hero to visitors
			rewardableBuildings.at(identifier.getNum())->setProperty(ObjProperty::VISITORS, getGarrisonHero()->id);
			break;
		case ObjProperty::BONUS_VALUE_FIRST:
			bonusValue.first = identifier.getNum();
			break;
		case ObjProperty::BONUS_VALUE_SECOND:
			bonusValue.second = identifier.getNum();
			break;
	}
}
CGTownInstance::EFortLevel CGTownInstance::fortLevel() const //0 - none, 1 - fort, 2 - citadel, 3 - castle
{
	if (hasBuilt(BuildingID::CASTLE))
		return CASTLE;
	if (hasBuilt(BuildingID::CITADEL))
		return CITADEL;
	if (hasBuilt(BuildingID::FORT))
		return FORT;
	return NONE;
}

int CGTownInstance::hallLevel() const // -1 - none, 0 - village, 1 - town, 2 - city, 3 - capitol
{
	if (hasBuilt(BuildingID::CAPITOL))
		return 3;
	if (hasBuilt(BuildingID::CITY_HALL))
		return 2;
	if (hasBuilt(BuildingID::TOWN_HALL))
		return 1;
	if (hasBuilt(BuildingID::VILLAGE_HALL))
		return 0;
	return -1;
}

int CGTownInstance::mageGuildLevel() const
{
	if (hasBuilt(BuildingID::MAGES_GUILD_5))
		return 5;
	if (hasBuilt(BuildingID::MAGES_GUILD_4))
		return 4;
	if (hasBuilt(BuildingID::MAGES_GUILD_3))
		return 3;
	if (hasBuilt(BuildingID::MAGES_GUILD_2))
		return 2;
	if (hasBuilt(BuildingID::MAGES_GUILD_1))
		return 1;
	return 0;
}

int CGTownInstance::getHordeLevel(const int & HID)  const//HID - 0 or 1; returns creature level or -1 if that horde structure is not present
{
	return getTown()->hordeLvl.at(HID);
}

int CGTownInstance::creatureGrowth(const int & level) const
{
	return getGrowthInfo(level).totalGrowth();
}

GrowthInfo CGTownInstance::getGrowthInfo(int level) const
{
	GrowthInfo ret;

	if (level<0 || level >=getTown()->creatures.size())
		return ret;
	if (creatures[level].second.empty())
		return ret; //no dwelling

	const Creature *creature = creatures[level].second.back().toEntity(LIBRARY);
	const int base = creature->getGrowth();
	int castleBonus = 0;

	if(tempOwner.isValidPlayer())
	{
		auto * playerSettings = cb->getPlayerSettings(tempOwner);
		ret.handicapPercentage = playerSettings->handicap.percentGrowth;
	}
	else
		ret.handicapPercentage = 100;

	ret.entries.emplace_back(LIBRARY->generaltexth->allTexts[590], base); // \n\nBasic growth %d"

	if (CultivationLogic::isCultivationTown(this))
	{
		// 修仙宗门：弟子院二、三级的加产先算，护山大阵二、三阶按百分比作用于两者之和（设定：2 阶 +50%、3 阶 +100%）
		int buildingGrowth = 0;
		TConstBonusListPtr growthBonuses = getBonusesOfType(BonusType::CREATURE_GROWTH, BonusCustomSubtype::creatureLevel(level+1));
		for(const auto & b : *growthBonuses)
		{
			ret.entries.emplace_back(b->val, b->Description(cb));
			buildingGrowth += b->val;
		}
		const auto & fortPercent = CultivationLogic::rules(*cb)->fortGrowthPercent;
		int fort = static_cast<int>(fortLevel());
		if(fort > 0 && fort <= static_cast<int>(fortPercent.size()) && fortPercent[fort - 1] > 0)
		{
			BuildingID fortBuilding = fort >= 3 ? BuildingID(BuildingID::CASTLE) : (fort == 2 ? BuildingID(BuildingID::CITADEL) : BuildingID(BuildingID::FORT));
			ret.entries.emplace_back(subID, fortBuilding, (base + buildingGrowth) * fortPercent[fort - 1] / 100);
		}
		if(hasBuilt(BuildingID::GRAIL)) // 镇岳气运坛：全部周产再 +50%
			ret.entries.emplace_back(subID, BuildingID::GRAIL, ret.totalGrowth() / 2);
		return ret;
	}

	if (hasBuilt(BuildingID::CASTLE))
		ret.entries.emplace_back(subID, BuildingID::CASTLE, castleBonus = base);
	else if (hasBuilt(BuildingID::CITADEL))
		ret.entries.emplace_back(subID, BuildingID::CITADEL, castleBonus = base / 2);

	if(getTown()->hordeLvl.at(0) == level)//horde 1
		if(hasBuilt(BuildingID::HORDE_1))
			ret.entries.emplace_back(subID, BuildingID::HORDE_1, creature->getHorde());

	if(getTown()->hordeLvl.at(1) == level)//horde 2
		if(hasBuilt(BuildingID::HORDE_2))
			ret.entries.emplace_back(subID, BuildingID::HORDE_2, creature->getHorde());

	//statue-of-legion-like bonus: % to base+castle
	TConstBonusListPtr bonuses2 = getBonusesOfType(BonusType::CREATURE_GROWTH_PERCENT);
	for(const auto & b : *bonuses2)
	{
		const auto growth = b->val * (base + castleBonus) / 100;
		if (growth)
		{
			ret.entries.emplace_back(growth, b->Description(cb, growth));
		}
	}

	//other *-of-legion-like bonuses (%d to growth cumulative with grail)
	// Note: bonus uses 1-based levels (Pikeman is level 1), town list uses 0-based (Pikeman in 0-th creatures entry)
	TConstBonusListPtr bonuses = getBonusesOfType(BonusType::CREATURE_GROWTH, BonusCustomSubtype::creatureLevel(level+1));
	for(const auto & b : *bonuses)
		ret.entries.emplace_back(b->val, b->Description(cb));

	int dwellingBonus = 0;
	if(const PlayerState *p = cb->getPlayerState(tempOwner, false))
	{
		dwellingBonus = getDwellingBonus(creatures[level].second, p->getOwnedObjects());
	}
	if(dwellingBonus)
		ret.entries.emplace_back(LIBRARY->generaltexth->allTexts[591], dwellingBonus); // \nExternal dwellings %+d

	if(hasBuilt(BuildingID::GRAIL)) //grail - +50% to ALL (so far added) growth
		ret.entries.emplace_back(subID, BuildingID::GRAIL, ret.totalGrowth() / 2);

	return ret;
}

int CGTownInstance::getDwellingBonus(const std::vector<CreatureID>& creatureIds, const std::vector<const CGObjectInstance * >& dwellings) const
{
	int totalBonus = 0;
	for (const auto& dwelling : dwellings)
	{
		const auto & dwellingCreatures = dwelling->asOwnable()->providedCreatures();
		bool hasMatch = false;
		for (const auto& creature : dwellingCreatures)
			hasMatch |= vstd::contains(creatureIds, creature);

		if (hasMatch)
			totalBonus += 1;
	}
	return totalBonus;
}

TResources CGTownInstance::dailyIncome() const
{
	ResourceSet ret;

	for (GameResID k : LIBRARY->resourceTypeHandler->getAllObjects())
		ret[k] += valOfBonuses(BonusType::GENERATE_RESOURCE, BonusSubtypeID(k));

	for(const auto & p : getTown()->buildings)
	{
		BuildingID buildingUpgrade;

		for(const auto & p2 : getTown()->buildings)
		{
			if (p2.second->upgrade == p.first)
			{
				buildingUpgrade = p2.first;
			}
		}
		if (!hasBuilt(buildingUpgrade)&&(hasBuilt(p.first)))
		{
			if (CultivationLogic::isCultivationTown(this) && vstd::contains(CultivationLogic::rules(*cb)->spiritVault, p.first))
				continue;
			ret += p.second->produce;
		}
	}

	ret += CultivationLogic::spiritVaultIncome(this);

	if (!getOwner().isValidPlayer())
		return ret;

	const auto & playerSettings = cb->getPlayerSettings(getOwner());
	ret.applyHandicap(playerSettings->handicap.percentIncome);
	return ret;
}

std::vector<CreatureID> CGTownInstance::providedCreatures() const
{
	return {};
}

bool CGTownInstance::hasFort() const
{
	return hasBuilt(BuildingID::FORT);
}

bool CGTownInstance::hasCapitol() const
{
	return hasBuilt(BuildingID::CAPITOL);
}

TownFortifications CGTownInstance::fortificationsLevel() const
{
	auto result = getTown()->fortifications;

	for (auto const	& buildingID : builtBuildings)
		result += getTown()->buildings.at(buildingID)->fortifications;

	if (result.wallsHealth == 0)
		return TownFortifications();

	return result;
}

CGTownInstance::CGTownInstance(IGameInfoCallback *cb):
	CGDwelling(cb, BonusNodeType::TOWN),
	IMarket(cb),
	townAndVis(BonusNodeType::TOWN_AND_VISITOR),
	built(0),
	destroyed(0),
	identifier(0),
	alignmentToPlayer(PlayerColor::NEUTRAL),
	spellResearchCounterDay(0),
	spellResearchAcceptedCounter(0),
	spellResearchPendingRerollsCounters(GameConstants::SPELL_LEVELS, 0),
	spellResearchAllowed(true)
{
	attachTo(townAndVis);
}

CGTownInstance::~CGTownInstance() = default;

int CGTownInstance::spellsAtLevel(int level, bool checkGuild) const
{
	if(checkGuild && mageGuildLevel() < level)
		return 0;
	if(CultivationLogic::isCultivationTown(this))
		return 0; // 修仙宗门：法师公会位是藏经阁，用来研究流派，不发法术
	int ret = 6 - level; //how many spells are available at this level

	if (hasBuilt(BuildingSubID::LIBRARY))
		ret++;

	return ret;
}

bool CGTownInstance::needsLastStack() const
{
	return getGarrisonHero() != nullptr;
}

void CGTownInstance::setOwner(IGameEventCallback & gameEvents, const PlayerColor & player) const
{
	removeCapitols(gameEvents, player);
	gameEvents.setOwner(this, player);
}

void CGTownInstance::onHeroVisit(IGameEventCallback & gameEvents, const CGHeroInstance * h) const
{
	if(cb->getPlayerRelations( getOwner(), h->getOwner() ) == PlayerRelations::ENEMIES)
	{
		if(armedGarrison() || getVisitingHero())
		{
			const CGHeroInstance * defendingHero = getVisitingHero() ? getVisitingHero() : getGarrisonHero();
			const CArmedInstance * defendingArmy = defendingHero ? static_cast<const CArmedInstance*>(defendingHero) : this;
			const bool isBattleOutside = isBattleOutsideTown(defendingHero);

			if(!isBattleOutside && defendingHero && defendingHero == getVisitingHero())
				mergeGarrisonOnSiege(gameEvents);

			// 城被攻打时，城里闭关的英雄自动出关守城：本次投入作废，修为保留（《英雄技能体系 v0.1》5.2）
			for(const CGHeroInstance * secluded : {getVisitingHero(), getGarrisonHero()})
			{
				if(!secluded || !secluded->cultivation.inSeclusion())
					continue;
				logGlobal->info("Cultivation hero: %s seclusion forfeited (town %s attacked), progress %d", secluded->getNameTextID(), getNameTextID(), secluded->cultivation.progress);
				SetHeroCultivation pack;
				pack.hero = secluded->id;
				pack.state = secluded->cultivation;
				pack.state.seclusionTurnsLeft = 0;
				pack.state.seclusionTurns = 0;
				pack.state.seclusionTown = ObjectInstanceID();
				gameEvents.sendAndApply(pack);

				InfoWindow notice;
				notice.player = secluded->getOwner();
				notice.text.appendRawString("敌军来犯，");
				notice.text.appendTextID(secluded->getNameTextID());
				notice.text.appendRawString("提前出关守城，本次闭关投入作废。修为仍在，守住后可以重新闭关。");
				gameEvents.showInfoDialog(&notice);
			}

			gameEvents.startBattle(h, defendingArmy, getSightCenter(), h, defendingHero, BattleLayout::createDefaultLayout(*cb, h, defendingArmy), (isBattleOutside ? nullptr : this));
		}
		else
		{
			auto heroColor = h->getOwner();
			onTownCaptured(gameEvents, heroColor);

			if(cb->gameState().getPlayerStatus(heroColor) == EPlayerStatus::WINNER)
			{
				return; //we just won game, we do not need to perform any extra actions
				//TODO: check how does H3 behave, visiting town on victory can affect campaigns (spells learned, +1 stat building visited)
			}
			gameEvents.heroVisitCastle(this, h);
		}
	}
	else
	{
		assert(h->visitablePos() == this->visitablePos());
		gameEvents.heroVisitCastle(this, h);
		if(h->getCommander() && !h->getCommander()->alive
			&& !LIBRARY->creh->getCommanderResurrectionPrice(h->getCommander()->getCreature()).nonZero())
		{
			// 复原不收费时不必询问（修仙肉身：回到本宗城镇自动复原）
			logGlobal->info("Hero %s: free commander restored on visiting %s", h->getNameTextID(), getNameTextID());
			SetCommanderProperty property;
			property.heroid = h->id;
			property.which = SetCommanderProperty::ALIVE;
			property.amount = 1;
			gameEvents.sendAndApply(property);
		}
		else if(h->getCommander() && !h->getCommander()->alive)
		{
			BlockingDialog dialog(true, false);
			dialog.player = h->tempOwner;
			dialog.text.appendTextID("vcmi.commander.resurrectionOffer");
			dialog.components.emplace_back(ComponentType::CREATURE, h->getCommander()->getId(), h->getCommander()->getCount());
			const auto & resurrectionPrice = LIBRARY->creh->getCommanderResurrectionPrice(h->getCommander()->getCreature());
			for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
			{
				if(resurrectionPrice[resource] > 0)
					dialog.components.emplace_back(ComponentType::RESOURCE, resource, -resurrectionPrice[resource]);
			}
			gameEvents.showBlockingDialog(&dialog);
		}
		else
			offerSeclusion(gameEvents, h);
	}
}

void CGTownInstance::offerSeclusion(IGameEventCallback & gameEvents, const CGHeroInstance * h) const
{
	// 修为已满的英雄回到本宗城镇时询问是否闭关突破。电脑玩家不弹窗，钱够就直接闭关
	// （Nullkiller2 不懂闭关；回合开始时 CultivationProcessor::autoManage 还会再查一次）
	const PlayerState * owner = cb->getPlayerState(h->getOwner(), false);
	if(!owner)
		return;
	if(CultivationLogic::canStartSeclusion(h, this, owner->resources) != CultivationLogic::ESeclusionCheck::OK)
		return;
	if(!owner->isHuman())
	{
		if(CultivationLogic::aiSeclusionSafe(*cb, this, h))
			startSeclusion(gameEvents, h);
		return;
	}
	const ResourceSet cost = CultivationLogic::breakthroughCost(h, this);

	BlockingDialog dialog(true, false);
	dialog.player = h->getOwner();
	dialog.text = CultivationLogic::seclusionOfferText(h, this);
	for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		if(cost[resource] > 0)
			dialog.components.emplace_back(ComponentType::RESOURCE, resource, -cost[resource]);
	gameEvents.showBlockingDialog(&dialog);
}

void CGTownInstance::startSeclusion(IGameEventCallback & gameEvents, const CGHeroInstance * hero) const
{
	const PlayerState * owner = cb->getPlayerState(hero->getOwner(), false);
	if(!owner || CultivationLogic::canStartSeclusion(hero, this, owner->resources) != CultivationLogic::ESeclusionCheck::OK)
		return;
	const auto rules = CultivationLogic::rules(*cb);
	const ResourceSet cost = CultivationLogic::breakthroughCost(hero, this);
	const int turns = CultivationLogic::breakthroughTurns(*rules, hero);
	const int realm = CultivationLogic::heroRealm(*rules, hero);
	gameEvents.giveResources(hero->getOwner(), -cost);

	SetHeroCultivation pack;
	pack.hero = hero->id;
	pack.state = hero->cultivation;
	pack.state.seclusionTurnsLeft = turns;
	pack.state.seclusionTurns = turns;
	pack.state.seclusionTown = id;
	pack.state.quietTown = ObjectInstanceID();
	gameEvents.sendAndApply(pack);
	SetMovePoints smp(hero->id, 0);
	gameEvents.sendAndApply(smp);
	logGlobal->info("Cultivation hero: %s starts seclusion in %s for %d turns, realm %d -> %d, paid %s, day %d, owner %d, nearest enemy hero %d",
		hero->getNameTextID(), getNameTextID(), turns, realm, realm + 1, cost.toString(), cb->getCalendar().getCurrentDay(),
		hero->getOwner().getNum(), CultivationLogic::nearestEnemyHeroDistance(*cb, this));
}

void CGTownInstance::blockingDialogAnswered(IGameEventCallback & gameEvents, const CGHeroInstance * hero, int32_t answer, const JsonNode & visitState) const
{
	if(answer && (!hero->getCommander() || hero->getCommander()->alive))
	{
		startSeclusion(gameEvents, hero); // 只有闭关询问会在肉身完好时弹出
		return;
	}
	if(!answer || !hero->getCommander() || hero->getCommander()->alive)
		return;

	const auto & resurrectionPrice = LIBRARY->creh->getCommanderResurrectionPrice(hero->getCommander()->getCreature());
	if(!cb->getPlayerState(hero->tempOwner)->resources.canAfford(resurrectionPrice))
	{
		InfoWindow dialog;
		dialog.player = hero->tempOwner;
		dialog.text.appendTextID("vcmi.commander.insufficientResources");
		gameEvents.showInfoDialog(&dialog);
		return;
	}

	if(resurrectionPrice.nonZero())
		gameEvents.giveResources(hero->tempOwner, -resurrectionPrice);

	SetCommanderProperty property;
	property.heroid = hero->id;
	property.which = SetCommanderProperty::ALIVE;
	property.amount = 1;
	gameEvents.sendAndApply(property);
}

void CGTownInstance::onHeroLeave(IGameEventCallback & gameEvents, const CGHeroInstance * h) const
{
	//FIXME: find out why this issue appears on random maps
	if(getVisitingHero() == h)
	{
		gameEvents.stopHeroVisitCastle(this, h);
		logGlobal->trace("%s correctly left town %s", h->getNameTextID(), getNameTextID());
	}
	else
		logGlobal->warn("Warning, %s tries to leave the town %s but hero is not inside.", h->getNameTextID(), getNameTextID());
}

MetaString CGTownInstance::getObjectName() const
{
	if(ID == Obj::RANDOM_TOWN )
		return CGObjectInstance::getObjectName();

	MetaString result = MetaString::createFromTextID(getNameTextID());
	result.appendRawString(", ");
	result.appendTextID(getTown()->faction->getNameTextID());
	return result;
}

bool CGTownInstance::townEnvisagesBuilding(BuildingSubID::EBuildingSubID subId) const
{
	return getTown()->getBuildingType(subId) != BuildingID::NONE;
}

void CGTownInstance::initializeConfigurableBuildings(IGameRandomizer & gameRandomizer)
{
	for(const auto & kvp : getTown()->buildings)
	{
		if(kvp.second->rewardableObjectInfo.getParameters().isNull())
			continue;

		try {
			rewardableBuildings[kvp.first] = std::make_unique<TownRewardableBuildingInstance>(this, kvp.second->bid, gameRandomizer);
		}
		catch (std::runtime_error & e)
		{
			std::string buildingConfig = kvp.second->rewardableObjectInfo.getParameters().toCompactString();
			std::replace(buildingConfig.begin(), buildingConfig.end(), '\n', ' ');
			throw std::runtime_error("Failed to load rewardable building data for " + kvp.second->getJsonKey() + " Reason: " + e.what() + ", config was: " + buildingConfig);
		}
	}
}

FactionID CGTownInstance::randomizeFaction(vstd::RNG & rand)
{
	if(getOwner().isValidPlayer())
		return cb->getStartInfo()->getIthPlayersSettings(getOwner()).castle;

	if(alignmentToPlayer.isValidPlayer())
		return cb->getStartInfo()->getIthPlayersSettings(alignmentToPlayer).castle;

	std::vector<FactionID> potentialPicks;

	for (FactionID faction(0); faction < FactionID(LIBRARY->townh->size()); ++faction)
		if (LIBRARY->factions()->getById(faction)->hasTown())
			potentialPicks.push_back(faction);

	assert(!potentialPicks.empty());
	return *RandomGeneratorUtil::nextItem(potentialPicks, rand);
}

/// 两个外观的挡路格、入口格是不是一样
static bool sameFootprint(const ObjectTemplate & a, const ObjectTemplate & b)
{
	return a.getBlockedOffsets() == b.getBlockedOffsets() && a.isVisitable() == b.isVisitable()
		&& (!a.isVisitable() || a.getVisitableOffset() == b.getVisitableOffset());
}

/// 宗门的山把入口格往左挪了一格（山门画在那里）。这里出一份入口留在原版位置的：图照旧是山，只把底排的 A 换回右边一格
static std::shared_ptr<const ObjectTemplate> withOriginalEntrance(const ObjectTemplate & mountain)
{
	JsonNode node;
	mountain.writeJson(node, true);
	std::string & front = node["mask"].Vector().back().String();
	const size_t entrance = front.find('A');
	if(entrance == std::string::npos || entrance + 1 >= front.size())
		return nullptr;
	std::swap(front[entrance], front[entrance + 1]);
	node["animation"].String().clear(); // 占格文件是按动画名找的，带着名字读又会换回新占格

	auto result = std::make_shared<ObjectTemplate>();
	result->readJson(node, true);
	result->id = mountain.id;
	result->subid = mountain.subid;
	result->stringID = mountain.stringID;
	result->animationFile = mountain.animationFile;
	result->editorAnimationFile = mountain.editorAnimationFile;
	return result;
}

/// 已有的地图是按原版入口摆的，挪过去以后门前可能正好堵着（实测约 1% 的城）：
/// 新入口门前三格都站不了人、原来的入口能走，这座城就用原来的入口
static bool entranceShiftBlocked(const CMap & map, const CGTownInstance & town)
{
	auto reachable = [&](const int3 & entrance)
	{
		for(int dx = -1; dx <= 1; dx++)
		{
			const int3 front = entrance + int3(dx, 1, 0);
			if(!map.isInTheMap(front))
				continue;
			const auto & tile = map.getTile(front);
			if(tile.isLand() && tile.getTerrain()->isPassable() && (!tile.blocked() || tile.visitable()))
				return true;
		}
		return false;
	};
	const int3 entrance = town.visitablePos();
	return !reachable(entrance) && reachable(entrance + int3(1, 0, 0));
}

void CGTownInstance::pickRandomObject(IGameRandomizer & gameRandomizer)
{
	assert(ID == MapObjectID::TOWN || ID == MapObjectID::RANDOM_TOWN);
	if (ID == MapObjectID::RANDOM_TOWN)
	{
		ID = MapObjectID::TOWN;
		subID = randomizeFaction(gameRandomizer.getDefault());
	}

	assert(ID == Obj::TOWN); // just in case
	setType(ID, subID);
	randomizeArmy(getFactionID());
	updateAppearance();

	if(CultivationLogic::isCultivationTown(this) && boost::starts_with(appearance->stringID, "sect-")
		&& entranceShiftBlocked(cb->gameState().getMap(), *this))
	{
		if(auto original = withOriginalEntrance(*appearance))
		{
			cb->gameState().getMap().hideObject(this);
			appearance = original;
			cb->gameState().getMap().showObject(this);
		}
	}
}

void CGTownInstance::initObj(IGameRandomizer & gameRandomizer) ///initialize town structures
{
	blockVisit = true;

	if(townEnvisagesBuilding(BuildingSubID::PORTAL_OF_SUMMONING)) //Dungeon for example
		creatures.resize(getTown()->creatures.size() + 1);
	else
		creatures.resize(getTown()->creatures.size());

	for (int level = 0; level < getTown()->creatures.size(); level++)
	{
		BuildingID buildID = BuildingID(BuildingID::getDwellingFromLevel(level, 0));
		int upgradeNum = 0;

		for (; getTown()->buildings.count(buildID); upgradeNum++, BuildingID::advanceDwelling(buildID))
		{
			if (hasBuilt(buildID) && getTown()->creatures.at(level).size() > upgradeNum)
				creatures[level].second.push_back(getTown()->creatures[level][upgradeNum]);
		}
	}
	initializeConfigurableBuildings(gameRandomizer);
	initializeNeutralTownGarrison(gameRandomizer.getDefault());
	recreateBuildingsBonuses();
	updateAppearance();
}

void CGTownInstance::initializeNeutralTownGarrison(vstd::RNG & rand)
{
	struct RandomGuardsInfo{
		int tier;
		int chance;
		int min;
		int max;
	};

	constexpr std::array<RandomGuardsInfo, 4> randomGuards = {
		RandomGuardsInfo{ 0, 33, 8, 15 },
		RandomGuardsInfo{ 1, 33, 5,  7 },
		RandomGuardsInfo{ 2, 20, 3,  5 },
		RandomGuardsInfo{ 3, 13, 1,  3 },
	};

	// Only neutral towns may get initial garrison
	if (getOwner().isValidPlayer())
		return;

	// Only towns with garrison not set in map editor may get initial garrison
	// FIXME: H3 editor allow explicitly empty garrison, but vcmi loses this flag on load
	if (stacksCount() > 0)
		return;

	for (auto const & guard : randomGuards)
	{
		if (rand.nextInt(99) >= guard.chance)
			continue;

		CreatureID guardID;
		if (guard.tier < getTown()->creatures.size() && !getTown()->creatures[guard.tier].empty())
			guardID = getTown()->creatures[guard.tier].at(0);
		else if (CultivationLogic::isCultivationTown(this))
		{
			// 修仙宗门只有凡人一级兵营：中立城守军按境界抽（凡人、炼气、筑基、金丹），流派、分支随机
			std::vector<CreatureID> candidates;
			for(const auto & creature : LIBRARY->creh->objects)
			{
				if (!creature)
					continue;
				auto info = CreatureCultivation::of(creature.get());
				if (info.isCultivator() && info.realm == static_cast<int>(guard.tier))
					candidates.push_back(creature->getId());
			}
			if (!candidates.empty())
				guardID = candidates[rand.nextInt(0, static_cast<int>(candidates.size()) - 1)];
		}
		if (guardID == CreatureID::NONE)
			continue;
		int guardSize = rand.nextInt(guard.min, guard.max);

		putStack(getFreeSlot(), std::make_unique<CStackInstance>(cb, guardID, guardSize));
	}
}

void CGTownInstance::newTurn(IGameEventCallback & gameEvents, IGameRandomizer & gameRandomizer) const
{
	for(const auto & building : rewardableBuildings)
		building.second->newTurn(gameEvents, gameRandomizer);
		
	if(hasBuilt(BuildingSubID::BANK) && bonusValue.second > 0)
	{
		TResources res;
		res[EGameResID::GOLD] = -500;
		gameEvents.giveResources(getOwner(), res);
		gameEvents.setObjPropertyValue(id, ObjProperty::BONUS_VALUE_SECOND, bonusValue.second - 500);
	}
}

bool CGTownInstance::passableFor(PlayerColor color) const
{
	if (!armedGarrison())//empty castle - anyone can visit
		return true;
	if ( tempOwner == PlayerColor::NEUTRAL )//neutral guarded - no one can visit
		return false;

	return cb->getPlayerRelations(tempOwner, color) != PlayerRelations::ENEMIES;
}

EPathfindingLayer CGTownInstance::getBoatLayer() const
{
	return EPathfindingLayer::SAIL;
}

void CGTownInstance::getOutOffsets( std::vector<int3> &offsets ) const
{
	offsets = {int3(-1,2,0), int3(+1,2,0)};
}

CGTownInstance::EGeneratorState CGTownInstance::shipyardStatus() const
{
	if (!hasBuilt(BuildingID::SHIPYARD))
		return EGeneratorState::UNKNOWN;

	return IShipyard::shipyardStatus();
}

const IObjectInterface * CGTownInstance::getObject() const
{
	return this;
}

void CGTownInstance::mergeGarrisonOnSiege(IGameEventCallback & gameEvents) const
{
	auto getWeakestStackSlot = [&](ui64 powerLimit)
	{
		SlotID weakestSlot;

		for ( const auto & pair : getVisitingHero()->stacks)
		{
			if(powerLimit > pair.second->getPower() &&
			   (weakestSlot == SlotID() || pair.second->getPower() < getVisitingHero()->getStack(weakestSlot).getPower()))
			{
				weakestSlot = pair.first;
			}
		}

		return weakestSlot;
	};

	auto count = static_cast<int>(stacks.size());

	for(int i = 0; i < count; i++)
	{
		const auto & pair = *vstd::maxElementByFun(stacks, [&](const auto & elem)
		{
			ui64 power = elem.second->getPower();
			auto dst = getVisitingHero()->getSlotFor(elem.second->getCreatureID());
			if(dst.validSlot() && getVisitingHero()->hasStackAtSlot(dst))
				power += getVisitingHero()->getStack(dst).getPower();

			return power;
		});
		auto dst = getVisitingHero()->getSlotFor(pair.second->getCreatureID());
		if(dst.validSlot())
			gameEvents.moveStack(StackLocation(id, pair.first), StackLocation(getVisitingHero()->id, dst), -1);
		else
		{
			dst = getWeakestStackSlot(static_cast<int>(pair.second->getPower()));
			if(dst.validSlot())
				gameEvents.swapStacks(StackLocation(id, pair.first), StackLocation(getVisitingHero()->id, dst));
		}
	}
}

void CGTownInstance::removeCapitols(IGameEventCallback & gameEvents, const PlayerColor & owner) const
{
	if (hasCapitol()) // search if there's an older capitol
	{
		const PlayerState* state = cb->getPlayerState(owner); //get all towns owned by player
		for (const auto & otherTown : state->getTowns())
		{
			if (otherTown != this && otherTown->hasCapitol())
			{
				RazeStructures rs;
				rs.tid = id;
				rs.bid.insert(BuildingID::CAPITOL);
				rs.destroyed = destroyed;
				gameEvents.sendAndApply(rs);
				return;
			}
		}
	}
}

void CGTownInstance::clearArmy(IGameEventCallback & gameEvents) const
{
	while(!stacks.empty())
	{
		gameEvents.eraseStack(StackLocation(id, stacks.begin()->first), true);
	}
}

BoatId CGTownInstance::getBoatType() const
{
	return getTown()->faction->boatType;
}

int CGTownInstance::getMarketEfficiency() const
{
	if(!hasBuiltResourceMarketplace())
		return 0;

	const PlayerState *p = cb->getPlayerState(tempOwner);
	assert(p);

	int marketCount = p->valOfBonuses(BonusType::MARKETPLACE_ACCESS);

	return marketCount;
}

std::vector<TradeItemBuy> CGTownInstance::availableItemsIds(EMarketMode mode) const
{
	if(mode == EMarketMode::RESOURCE_ARTIFACT)
	{
		std::vector<TradeItemBuy> ret;
		for(const ArtifactID a : cb->gameState().getMap().townMerchantArtifacts)
			ret.push_back(a);

		return ret;
	}
	else if ( mode == EMarketMode::RESOURCE_SKILL )
	{
		for (const auto & buildingID : builtBuildings)
		{
			const auto * buildingPtr = getTown()->buildings.at(buildingID).get();
			if (vstd::contains(buildingPtr->marketModes, mode))
				return buildingPtr->marketOffer;
		}

		logMod->warn("Town has resource-skill trade but has no skills to offer!");
		return {};
	}
	else
		return IMarket::availableItemsIds(mode);
}

ObjectInstanceID CGTownInstance::getObjInstanceID() const
{
	return id;
}

void CGTownInstance::updateAppearance()
{
	const auto tile = cb->getTile(visitablePos());
	if(!tile)
	{
		logGlobal->warn("Town is misplaced at (%d, %d, %d)", visitablePos().x,
				visitablePos().y, visitablePos().z);
		return;
	}

	auto terrain = tile->getTerrainID();
	//FIXME: not the best way to do this
	auto app = getObjectHandler()->getOverride(terrain, this);

	if(!CultivationLogic::isCultivationTown(this))
	{
		if (app)
			appearance = app;
		return;
	}

	// 修仙（2026-12-22）：宗门的主城在大地图上是一座山，按“这座城算哪一派”换外观——模板 sect-<流派>，
	// 模组（cultivation-map 的 config/sectCities.json）没配这个模板就照旧用原来那三档。
	// 取法和攻城战的场景一样（BattleSiegeController::sceneName）：特色建筑等级最高的流派，再比城主研究到的境界，都没有就是第一派。
	const auto rules = CultivationLogic::rules(*cb);
	const SectCultivationState * sect = getOwner().isValidPlayer() ? CultivationLogic::sect(*cb, getOwner()) : nullptr;
	int best = 1;
	std::pair<int, int> bestRank(0, 0);
	for(int school = 1; rules->school(school); ++school)
	{
		const std::pair<int, int> rank(CultivationLogic::specialLevel(this, school), sect ? sect->researchedRealm(school) : 0);
		if(rank > bestRank)
		{
			bestRank = rank;
			best = school;
		}
	}
	if(const auto * school = rules->school(best))
	{
		// 三档跟着原来的城镇档走（filters：没建护山大阵是 village，建了仙宫是 capitol，其余 fort）：
		// 初立的山只有山门和草庐，仙宫的山罩着护山大阵的光；模组没配这一档就用中间那档
		const std::string base = "sect-" + school->key;
		const std::string tier = !app ? "" : app->stringID == "village" ? "-first" : app->stringID == "capitol" ? "-capitol" : "";
		std::shared_ptr<const ObjectTemplate> plain;
		for(const auto & candidate : getObjectHandler()->getTemplates(terrain))
		{
			if(candidate->stringID == base + tier)
			{
				plain = candidate;
				break;
			}
			if(candidate->stringID == base)
				plain = candidate;
		}
		if(plain)
			app = plain;
	}

	// 挡路格和入口格必须和现在的外观一样才换：旧存档里的城还是旧占格（ObjectTemplate::applyFootprintOverride 读存档时不调用），
	// 地图上的挡路、可访问标记是按旧占格记的，换了外观入口就对不上，这种城保持原样
	// 已经是山、只是入口留在原位的（见 pickRandomObject），换派别时也按原位的入口出一份
	if(app && appearance && !sameFootprint(*app, *appearance) && boost::starts_with(appearance->stringID, "sect-"))
		app = withOriginalEntrance(*app);
	if(app && (!appearance || sameFootprint(*app, *appearance)))
		appearance = app;
}

std::string CGTownInstance::nodeName() const
{
	return "Town at " + pos.toString();
}

void CGTownInstance::updateMoraleBonusFromArmy()
{
	auto b = getExportedBonusList().getFirst(Selector::sourceType()(BonusSource::ARMY).And(Selector::type()(BonusType::MORALE)));
	if(!b)
	{
		b = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::MORALE, BonusSource::ARMY, 0, BonusSourceID());
		addNewBonus(b);
	}

	if (getGarrisonHero())
	{
		b->val = 0;
		nodeHasChanged();
	}
	else
		CArmedInstance::updateMoraleBonusFromArmy();
}

void CGTownInstance::recreateBuildingsBonuses()
{
	BonusList bl;
	getExportedBonusList().getBonuses(bl, Selector::sourceType()(BonusSource::TOWN_STRUCTURE));

	for(const auto & b : bl)
		removeBonus(b);

	for(const auto & bid : builtBuildings)
	{
		bool bonusesReplacedByUpgrade = false;

		for(const auto & upgradeID : builtBuildings)
		{
			const auto & upgrade = getTown()->buildings.at(upgradeID);
			if (upgrade->getBase() == bid && upgrade->upgradeReplacesBonuses)
				bonusesReplacedByUpgrade = true;
		}

		// bonuses from this building are disabled and replaced by bonuses from an upgrade
		if (bonusesReplacedByUpgrade)
			continue;

		const auto & building = getTown()->buildings.at(bid);

		if(building->buildingBonuses.empty())
			continue;

		for(auto & bonus : building->buildingBonuses)
		{
			// Add copy of bonus to bonus system
			// Othervice, bonuses with player or global propagator will not stack if player has multiple towns of same faction
			auto bonusCopy = std::make_shared<Bonus>(*bonus);
			addNewBonus(bonusCopy);
		}
	}
}

void CGTownInstance::setTownHero(ObjectInstanceID & slot, CGHeroInstance * hero, bool garrisoned)
{
	if(hero)
	{
		if(slot.hasValue() || hero->getVisitedTown())
			throw std::runtime_error("Hero or town slot is already assigned");
		assert(hero->visitablePos() == visitablePos());

		hero->detachFromBonusSystem(cb->gameState());
		hero->setVisitedTown(this, garrisoned);
		hero->attachToBonusSystem(cb->gameState());
		slot = hero->id;
	}
	else if(slot.hasValue())
	{
		auto * oldHero = cb->gameState().getHero(slot);
		if(!oldHero || oldHero->getVisitedTown() != this)
			throw std::runtime_error("Town hero assignment is inconsistent");

		oldHero->detachFromBonusSystem(cb->gameState());
		oldHero->setVisitedTown(nullptr, false);
		oldHero->attachToBonusSystem(cb->gameState());
		slot = {};
	}
}

void CGTownInstance::setVisitingHero(CGHeroInstance *h)
{
	setTownHero(visitingHero, h, false);
}

void CGTownInstance::setGarrisonedHero(CGHeroInstance *h)
{
	setTownHero(garrisonHero, h, true);
	updateMoraleBonusFromArmy(); //avoid giving morale bonus for same army twice
}

const CGHeroInstance * CGTownInstance::getVisitingHero() const
{
	if (!visitingHero.hasValue())
		return nullptr;

	return cb->getHero(visitingHero);
}

const CGHeroInstance * CGTownInstance::getGarrisonHero() const
{
	if (!garrisonHero.hasValue())
		return nullptr;

	return cb->getHero(garrisonHero);
}

bool CGTownInstance::armedGarrison() const
{
	return !stacks.empty() || getGarrisonHero();
}

int CGTownInstance::getTownLevel() const
{
	// count all buildings that are not upgrades
	// H3 counts Town Hall as a structure, but not Village Hall
	// Fort/Citadel/Castle are not considered structures for arrow tower damage
	int level = 0;

	for(const auto & bid : builtBuildings)
	{	
		if(bid == BuildingID::VILLAGE_HALL || bid == BuildingID::FORT)
			continue;
		if(bid == BuildingID::TOWN_HALL || getTown()->buildings.at(bid)->upgrade == BuildingID::NONE)
			level++;
	}
	return level;
}

CBonusSystemNode & CGTownInstance::whatShouldBeAttached()
{
	return townAndVis;
}

std::string CGTownInstance::getNameTextID() const
{
	return nameTextId;
}

void CGTownInstance::setNameTextId( const std::string & newName )
{
	nameTextId = newName;
}

void CGTownInstance::setCustomName(CMap & map, const std::string & newName)
{
	// "map" prefix keeps repeated renames out of the duplicate-registration assert
	nameTextId = mapRegisterLocalizedString("map", map, TextIdentifier("map", "town", instanceName, "name"), newName);
}

const CArmedInstance * CGTownInstance::getUpperArmy() const
{
	if(getGarrisonHero())
		return getGarrisonHero();
	return this;
}

bool CGTownInstance::hasBuiltResourceMarketplace() const
{
	const auto modes = availableModes();
	return std::find(modes.begin(), modes.end(), EMarketMode::RESOURCE_RESOURCE) != modes.end();
}

bool CGTownInstance::hasBuilt(BuildingSubID::EBuildingSubID buildingID) const
{
	for(const auto & bid : builtBuildings)
	{
		if(getTown()->buildings.at(bid)->subId == buildingID)
			return true;
	}
	return false;
}

bool CGTownInstance::hasBuilt(const BuildingID & buildingID) const
{
	return vstd::contains(builtBuildings, buildingID);
}

void CGTownInstance::addBuilding(const BuildingID & buildingID)
{
	if(buildingID == BuildingID::NONE)
		return;

	builtBuildings.insert(buildingID);
}

std::set<EMarketMode> CGTownInstance::availableModes() const
{
	std::set<EMarketMode> result;
	for (const auto & buildingID : builtBuildings)
	{
		const auto * buildingPtr = getTown()->buildings.at(buildingID).get();
		result.insert(buildingPtr->marketModes.begin(), buildingPtr->marketModes.end());
	}

	return result;
}

void CGTownInstance::removeBuilding(const BuildingID & buildingID)
{
	if(!vstd::contains(builtBuildings, buildingID))
		return;

	builtBuildings.erase(buildingID);
}

void CGTownInstance::removeAllBuildings()
{
	builtBuildings.clear();
}

std::set<BuildingID> CGTownInstance::getBuildings() const
{
	return builtBuildings;
}

TResources CGTownInstance::getBuildingCost(const BuildingID & buildingID) const
{
	if (vstd::contains(getTown()->buildings, buildingID))
		return CultivationLogic::buildingCost(this, buildingID, getTown()->buildings.at(buildingID)->resources);
	else
	{
		logGlobal->error("Town %s at %s has no possible building %d!", getNameTextID(), anchorPos().toString(), buildingID.toEnum());
		return TResources();
	}

}

CBuilding::TRequired CGTownInstance::genBuildingRequirements(const BuildingID & buildID, bool deep) const
{
	const auto & building = getTown()->buildings.at(buildID);

	//TODO: find better solution to prevent infinite loops
	std::set<BuildingID> processed;

	std::function<CBuilding::TRequired::Variant(const BuildingID &)> dependTest =
	[&](const BuildingID & id) -> CBuilding::TRequired::Variant
	{
		if (getTown()->buildings.count(id) == 0)
		{
			logMod->error("Invalid building ID %d in building dependencies!", id.getNum());
			return CBuilding::TRequired::OperatorAll();
		}

		const auto & build = getTown()->buildings.at(id);
		CBuilding::TRequired::OperatorAll requirements;

		if (!hasBuilt(id))
		{
			if (deep)
				requirements.expressions.emplace_back(id);
			else
				return id;
		}

		if(!vstd::contains(processed, id))
		{
			processed.insert(id);
			if (build->upgrade != BuildingID::NONE)
				requirements.expressions.push_back(dependTest(build->upgrade));

			requirements.expressions.push_back(build->requirements.morph(dependTest));
		}
		return requirements;
	};

	CBuilding::TRequired::OperatorAll requirements;
	if (building->upgrade != BuildingID::NONE)
	{
		const auto & upgr = getTown()->buildings.at(building->upgrade);

		requirements.expressions.push_back(dependTest(upgr->bid));
		processed.clear();
	}
	requirements.expressions.push_back(building->requirements.morph(dependTest));

	CBuilding::TRequired::Variant variant(requirements);
	CBuilding::TRequired ret(variant);
	ret.minimize();
	return ret;
}

void CGTownInstance::addHeroToStructureVisitors(IGameEventCallback & gameEvents, const CGHeroInstance *h, si64 structureInstanceID ) const
{
	if(getVisitingHero() == h)
		gameEvents.setObjPropertyValue(id, ObjProperty::STRUCTURE_ADD_VISITING_HERO, structureInstanceID); //add to visitors
	else if(getGarrisonHero() == h)
		gameEvents.setObjPropertyValue(id, ObjProperty::STRUCTURE_ADD_GARRISONED_HERO, structureInstanceID); //then it must be garrisoned hero
	else
	{
		//should never ever happen
		logGlobal->error("Cannot add hero %s to visitors of structure # %d", h->getNameTextID(), structureInstanceID);
		throw std::runtime_error("unexpected hero in CGTownInstance::addHeroToStructureVisitors");
	}
}

void CGTownInstance::battleFinished(IGameEventCallback & gameEvents, const CGHeroInstance * hero, const BattleResult & result) const
{
	if(result.winner == BattleSide::ATTACKER)
	{
		clearArmy(gameEvents);
		onTownCaptured(gameEvents, hero->getOwner());
	}
}

void CGTownInstance::onTownCaptured(IGameEventCallback & gameEvents, const PlayerColor & winner) const
{
	setOwner(gameEvents, winner);
	gameEvents.changeFogOfWar(getSightCenter(), getSightRadius(), winner, ETileVisibility::REVEALED);
}

void CGTownInstance::afterAddToMap(CMap * map)
{
	map->townAddedToMap(this);
}

void CGTownInstance::afterRemoveFromMap(CMap * map)
{
	map->townRemovedFromMap(this);
}

void CGTownInstance::serializeJsonOptions(JsonSerializeFormat & handler)
{
	CGObjectInstance::serializeJsonOwner(handler);
	if(!handler.saving)
		handler.serializeEnum("tightFormation", formation, NArmyFormation::names); //for old format
	CArmedInstance::serializeJsonOptions(handler);
	handler.serializeString("name", nameTextId);

	{
		auto decodeBuilding = [this](const std::string & identifier) -> si32
		{
			auto rawId = LIBRARY->identifiers()->getIdentifier(ModScope::scopeMap(), getTown()->getBuildingScope(), identifier);

			if(rawId)
				return rawId.value();
			else
				return -1;
		};

		auto encodeBuilding = [this](si32 index) -> std::string
		{
			return getTown()->buildings.at(BuildingID(index))->getJsonKey();
		};

		const std::set<si32> standard = getTown()->getAllBuildings();//by default all buildings are allowed
		JsonSerializeFormat::LICSet buildingsLIC(standard, decodeBuilding, encodeBuilding);

		if(handler.saving)
		{
			bool customBuildings = false;

			bool hasFort = false;

			for(const BuildingID & id : forbiddenBuildings)
			{
				buildingsLIC.none.insert(id.getNum());
				customBuildings = true;
			}

			for(const BuildingID & id : builtBuildings)
			{
				if(id == BuildingID::DEFAULT)
					continue;

				const auto & building = getTown()->buildings.at(id);

				if(building->mode == CBuilding::BUILD_AUTO)
					continue;

				if(id == BuildingID::FORT)
					hasFort = true;

				buildingsLIC.all.insert(id.getNum());
				customBuildings = true;
			}

			if(customBuildings)
				handler.serializeLIC("buildings", buildingsLIC);
			else
				handler.serializeBool("hasFort",hasFort);
		}
		else
		{
			handler.serializeLIC("buildings", buildingsLIC);

			addBuilding(BuildingID::VILLAGE_HALL);

			if(buildingsLIC.none.empty() && buildingsLIC.all.empty())
			{
				addBuilding(BuildingID::DEFAULT);

				bool hasFort = false;
				handler.serializeBool("hasFort",hasFort);
				if(hasFort)
					addBuilding(BuildingID::FORT);
			}
			else
			{
				for(const si32 item : buildingsLIC.none)
					forbiddenBuildings.insert(BuildingID(item));
				for(const si32 item : buildingsLIC.all)
					addBuilding(BuildingID(item));
			}
		}
	}

	{
		handler.serializeIdArray( "possibleSpells", possibleSpells);
		handler.serializeIdArray( "obligatorySpells", obligatorySpells);

		if (!handler.saving)
		{
			// Workaround for invalid spells in	loaded map
			vstd::erase(possibleSpells, SpellID());
			vstd::erase(obligatorySpells, SpellID());
		}
	}

	{
		auto eventsHandler = handler.enterArray("events");
		eventsHandler.syncSize(events, JsonNode::JsonType::DATA_VECTOR);
		eventsHandler.serializeStruct(events);
	}
	handler.serializeId("alignmentToPlayer", alignmentToPlayer, PlayerColor::NEUTRAL);
}

const CFaction * CGTownInstance::getFaction() const
{
	return getFactionID().toFaction();
}

const CTown * CGTownInstance::getTown() const
{
	if(ID == Obj::RANDOM_TOWN)
		return LIBRARY->townh->randomFaction->town.get();

	return getFaction()->town.get();
}

FactionID CGTownInstance::getFactionID() const
{
	return FactionID(subID.getNum());
}

bool CGTownInstance::isNativeTerrain(TerrainId terrain) const
{
	return getTown()->faction->isNativeTerrain(terrain);
}

TerrainId CGTownInstance::getBattleTerrain() const
{
	// a siege takes place on the town's native terrain; NONE falls back to the map tile terrain
	const auto & nativeTerrains = getTown()->faction->nativeTerrains;
	if(nativeTerrains.empty())
		return TerrainId::NONE;

	return nativeTerrains.front();
}

ArtifactID CGTownInstance::getWarMachineInBuilding(BuildingID building) const
{
	if (builtBuildings.count(building) == 0)
		return ArtifactID::NONE;

	if (building == BuildingID::BLACKSMITH && getTown()->warMachineDeprecated.hasValue())
		return getTown()->warMachineDeprecated.toCreature()->warMachine;

	return getTown()->buildings.at(building)->warMachine;
}

bool CGTownInstance::isWarMachineAvailable(ArtifactID warMachine) const
{
	for (auto const & buildingID : builtBuildings)
		if (getTown()->buildings.at(buildingID)->warMachine == warMachine)
			return true;

	if (builtBuildings.count(BuildingID::BLACKSMITH) &&
	   getTown()->warMachineDeprecated.hasValue() &&
	   getTown()->warMachineDeprecated.toCreature()->warMachine == warMachine)
		return true;

	return false;
}

GrowthInfo::Entry::Entry(const std::string &format, int _count)
	: count(_count)
{
	MetaString formatter;
	formatter.appendRawString(format);
	formatter.replacePositiveNumber(count);

	description = formatter.toString(LIBRARY->staticTexts());
}

GrowthInfo::Entry::Entry(int subID, const BuildingID & building, int _count): count(_count)
{
	MetaString formatter;
	formatter.appendRawString("%s %+d");
	formatter.replaceTextID(FactionID(subID).toFaction()->town->buildings.at(building)->getNameTextID());
	formatter.replacePositiveNumber(count);

	description = formatter.toString(LIBRARY->staticTexts());
}

GrowthInfo::Entry::Entry(int _count, std::string fullDescription):
	count(_count),
	description(std::move(fullDescription))
{
}

int GrowthInfo::totalGrowth() const
{
	int ret = 0;
	for(const Entry &entry : entries)
		ret += entry.count;

	// always round up income - we don't want buildings to always produce zero if handicap in use
	return vstd::divideAndCeil(ret * handicapPercentage, 100);
}

void CGTownInstance::fillUpgradeInfo(UpgradeInfo & info, const CStackInstance &stack) const
{
	if (CultivationLogic::isCultivationTown(this))
	{
		// 分支切换：同流派分支在城镇整备时免费切换（流派分支 §一.1），借原版“升级”按钮，费用为 0
		for(const auto & alternative : CultivationLogic::branchAlternatives(stack.getId()))
			info.addUpgrade(alternative, stack.getType(), 0);
		return;
	}

	for(const CGTownInstance::TCreaturesSet::value_type & dwelling : creatures)
	{
		if (vstd::contains(dwelling.second, stack.getId())) //Dwelling with our creature
		{
			for(const auto & upgrID : dwelling.second)
			{
				if(vstd::contains(stack.getCreature()->upgrades, upgrID)) //possible upgrade
				{
					info.addUpgrade(upgrID, stack.getType());
				}
			}
		}
	}
}

void CGTownInstance::postDeserialize()
{
	for(auto & building : rewardableBuildings)
		building.second->town = this;

	if (getFactionID().hasValue())
	{
		vstd::erase_if(builtBuildings, [this](const BuildingID & buildID)
		{
			return getTown()->buildings.count(buildID) == 0;
		});
	}
}

std::map<BuildingID, TownRewardableBuildingInstance*> CGTownInstance::convertOldBuildings(std::vector<TownRewardableBuildingInstance*> oldVector)
{
	std::map<BuildingID, TownRewardableBuildingInstance*> result;

	for(auto & building : oldVector)
	{
		result[building->getBuildingType()] = new TownRewardableBuildingInstance(*building);
		delete building;
	}

	return result;
}
