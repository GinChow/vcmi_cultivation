/*
 * CultivationLogic.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CultivationLogic.h"

#include "../CCreatureHandler.h"
#include "../CPlayerState.h"
#include "../GameLibrary.h"
#include "../entities/ResourceTypeHandler.h"
#include "../callback/IGameInfoCallback.h"
#include "../mapObjects/CGCreature.h"
#include "../mapObjects/CGHeroInstance.h"
#include "../mapObjects/CGTownInstance.h"

VCMI_LIB_NAMESPACE_BEGIN

namespace
{
int percentOf(int value, int percent)
{
	return value * percent / 100;
}

/// 向上取整的百分比（主资源打折后不能凭空少付）
int percentOfCeil(int value, int percent)
{
	return (value * percent + 99) / 100;
}

const CGTownInstance * townOrNull(const IGameInfoCallback & cb, ObjectInstanceID id)
{
	return id.hasValue() ? cb.getTown(id) : nullptr;
}
}

CultivationLogic::RulesPtr CultivationLogic::rules(const IGameInfoCallback & cb)
{
	return CultivationRules::get(cb.getSettings());
}

bool CultivationLogic::isCultivationTown(const CGTownInstance * town)
{
	if(!town || !town->cb || !town->getFactionID().hasValue())
		return false;
	return rules(*town->cb)->appliesTo(town->getFactionID());
}

int CultivationLogic::chainLevel(const CGTownInstance * town, const std::vector<BuildingID> & chain)
{
	int level = 0;
	for(size_t i = 0; i < chain.size(); ++i)
		if(chain[i] != BuildingID::NONE && town->hasBuilt(chain[i]))
			level = static_cast<int>(i) + 1;
	return level;
}

int CultivationLogic::trainingHallLevel(const CGTownInstance * town)
{
	return chainLevel(town, rules(*town->cb)->trainingHall);
}

int CultivationLogic::libraryLevel(const CGTownInstance * town)
{
	return chainLevel(town, rules(*town->cb)->library);
}

int CultivationLogic::spiritVaultLevel(const CGTownInstance * town)
{
	return chainLevel(town, rules(*town->cb)->spiritVault);
}

int CultivationLogic::guestPeakLevel(const CGTownInstance * town)
{
	return chainLevel(town, rules(*town->cb)->guestPeak);
}

std::set<int> CultivationLogic::specialSchools(const CGTownInstance * town)
{
	std::set<int> result;
	auto r = rules(*town->cb);
	for(const auto & [building, school] : r->specialSchool)
		if(town->hasBuilt(building))
			result.insert(school);
	return result;
}

int CultivationLogic::specialLevel(const CGTownInstance * town, int school)
{
	auto r = rules(*town->cb);
	const auto * s = r->school(school);
	if(!s)
		return 0;
	return chainLevel(town, s->specialBuildings);
}

bool CultivationLogic::specialBuildingAllowed(const CGTownInstance * town, const BuildingID & building)
{
	if(!isCultivationTown(town))
		return true;
	auto r = rules(*town->cb);
	auto it = r->specialSchool.find(building);
	if(it == r->specialSchool.end())
		return true;
	auto built = specialSchools(town);
	return built.count(it->second) || static_cast<int>(built.size()) < r->specialLimit;
}

ResourceSet CultivationLogic::buildingCost(const CGTownInstance * town, const BuildingID & building, const ResourceSet & baseCost)
{
	if(!isCultivationTown(town))
		return baseCost;
	auto r = rules(*town->cb);
	ResourceSet cost = baseCost;
	auto it = r->veinCost.find(building);
	if(it != r->veinCost.end())
	{
		// 灵脉未分配（只会出现在地图编辑器等开局前的场合）时按金脉估价
		int vein = std::max(0, town->cultivation.vein);
		GameResID res = r->elementResource(vein);
		if(res != GameResID::NONE)
			cost[res] += it->second;
	}
	return cost;
}

ResourceSet CultivationLogic::spiritVaultIncome(const CGTownInstance * town)
{
	ResourceSet income;
	if(!isCultivationTown(town))
		return income;
	auto r = rules(*town->cb);
	int level = spiritVaultLevel(town);
	if(level <= 0 || level > static_cast<int>(r->spiritVaultPerTurn.size()))
		return income;
	GameResID res = r->elementResource(town->cultivation.vein);
	if(res != GameResID::NONE)
		income[res] += r->spiritVaultPerTurn[level - 1];
	return income;
}

const SectCultivationState * CultivationLogic::sect(const IGameInfoCallback & cb, PlayerColor player)
{
	if(!player.isValidPlayer())
		return nullptr;
	const PlayerState * ps = cb.getPlayerState(player, false);
	return ps ? &ps->cultivation : nullptr;
}

int CultivationLogic::heroSchool(const CultivationRules & rules, const CGHeroInstance * hero)
{
	if(!hero)
		return 0;
	return rules.schoolOfHeroClass(hero->getHeroClassID());
}

int CultivationLogic::heroRealm(const CultivationRules & rules, const CGHeroInstance * hero)
{
	if(!hero)
		return 0;
	int maxRealm = std::max(1, rules.realmCount() - 1);
	int realm = 1 + (static_cast<int>(hero->level) - 1) / rules.heroLevelsPerRealm;
	return std::clamp(realm, 1, maxRealm);
}

int CultivationLogic::maxHeroRealm(const IGameInfoCallback & cb, PlayerColor player)
{
	const PlayerState * ps = cb.getPlayerState(player, false);
	if(!ps)
		return 0;
	auto r = rules(cb);
	int result = 0;
	for(const auto * hero : ps->getHeroes())
		result = std::max(result, heroRealm(*r, hero));
	return result;
}

int CultivationLogic::researchHeroCap(const IGameInfoCallback & cb, PlayerColor player)
{
	const int realm = maxHeroRealm(cb, player);
	if(realm <= 0)
		return 0;
	auto r = rules(cb);
	int cap = 0;
	for(int research = 1; research < r->realmCount(); ++research)
		if(r->researchHeroRequirement(research) <= realm)
			cap = research;
	return cap;
}

int CultivationLogic::maxLibraryLevel(const IGameInfoCallback & cb, PlayerColor player)
{
	const PlayerState * ps = cb.getPlayerState(player, false);
	if(!ps)
		return 0;
	int result = 0;
	for(const auto * town : ps->getTowns())
		if(isCultivationTown(town))
			result = std::max(result, libraryLevel(town));
	return result;
}

int CultivationLogic::researchSlots(const IGameInfoCallback & cb, PlayerColor player)
{
	const PlayerState * ps = cb.getPlayerState(player, false);
	if(!ps)
		return 0;
	auto r = rules(cb);
	int result = 0;
	for(const auto * town : ps->getTowns())
	{
		if(!isCultivationTown(town))
			continue;
		int level = libraryLevel(town);
		if(level > 0 && level <= static_cast<int>(r->researchProjects.size()))
			result += r->researchProjects[level - 1];
	}
	return result;
}

GameResID CultivationLogic::mainResource(const CultivationRules & rules, int school, const SectCultivationState * sect, const CGTownInstance * town)
{
	int spellElement = sect ? sect->spellElement : -1;
	if(spellElement < 0 && town)
		spellElement = town->cultivation.vein;
	return rules.schoolResource(school, spellElement);
}

std::vector<CreatureID> CultivationLogic::trainingPath(const CreatureID & from, const CreatureID & target)
{
	// 升级链按境界单调递增、分叉只在凡人和炼气，广度优先找最短路
	std::map<CreatureID, CreatureID> parent;
	std::deque<CreatureID> queue;
	queue.push_back(from);
	parent[from] = CreatureID::NONE;
	while(!queue.empty())
	{
		CreatureID current = queue.front();
		queue.pop_front();
		if(current == target)
			break;
		for(const auto & next : current.toCreature()->upgrades)
		{
			if(parent.count(next))
				continue;
			parent[next] = current;
			queue.push_back(next);
		}
	}
	if(!parent.count(target) || from == target)
		return {};

	std::vector<CreatureID> path;
	for(CreatureID c = target; c != from; c = parent.at(c))
		path.push_back(c);
	std::reverse(path.begin(), path.end());
	return path;
}

CreatureID CultivationLogic::nextStep(const CreatureID & from, const CreatureID & target)
{
	auto path = trainingPath(from, target);
	return path.empty() ? CreatureID::NONE : path.front();
}

std::vector<CreatureID> CultivationLogic::trainingTargets(const CGTownInstance * town, const CreatureID & from)
{
	std::vector<CreatureID> result;
	if(!isCultivationTown(town))
		return result;
	int hallLevel = trainingHallLevel(town);
	if(hallLevel <= 0)
		return result;
	const SectCultivationState * s = sect(*town->cb, town->getOwner());

	std::set<CreatureID> visited;
	std::deque<CreatureID> queue = {from};
	while(!queue.empty())
	{
		CreatureID current = queue.front();
		queue.pop_front();
		for(const auto & next : current.toCreature()->upgrades)
		{
			if(visited.count(next))
				continue;
			visited.insert(next);
			auto info = CreatureCultivation::of(next);
			if(!info.isCultivator() || info.realm > hallLevel)
				continue;
			if(s && s->researchedRealm(info.school) < info.realm)
				continue;
			result.push_back(next);
			queue.push_back(next);
		}
	}
	return result;
}

ResourceSet CultivationLogic::stageCost(const CGTownInstance * town, const CreatureID & next, int count)
{
	ResourceSet cost;
	auto r = rules(*town->cb);
	auto info = CreatureCultivation::of(next);
	if(info.realm <= 0 || info.realm >= r->realmCount())
		return cost;

	const auto & stage = r->stages[info.realm];
	cost = stage.cost * count;
	GameResID mainRes = mainResource(*r, info.school, sect(*town->cb, town->getOwner()), town);
	int main = stage.mainCost * count;

	if(specialLevel(town, info.school) >= 2)
	{
		cost[GameResID::GOLD] = percentOf(cost[GameResID::GOLD], 100 - r->specialCostPercent);
		main = percentOfCeil(main, 100 - r->specialCostPercent);
	}
	if(mainRes != GameResID::NONE)
		cost[mainRes] += main;
	return cost;
}

int CultivationLogic::stageTurns(const CGTownInstance * town, const CreatureID & next)
{
	auto r = rules(*town->cb);
	auto info = CreatureCultivation::of(next);
	if(info.realm <= 0 || info.realm >= r->realmCount())
		return 0;

	const auto & stage = r->stages[info.realm];
	int base = stage.cultivateTurns + stage.breakthroughTurns;
	int reduction = 0;
	if(specialLevel(town, info.school) >= 1)
	{
		reduction += r->specialTurnPercent;
		const SectCultivationState * s = sect(*town->cb, town->getOwner());
		int element = r->schoolElement(info.school, s ? s->spellElement : town->cultivation.vein);
		if(element >= 0 && element == town->cultivation.vein)
			reduction += r->veinTurnPercent;
	}
	double turns = base * (100.0 - reduction) / 100.0;
	int result = r->roundNearest ? static_cast<int>(std::floor(turns + 0.5)) : static_cast<int>(std::ceil(turns));
	return std::max(r->minStageTurns, result);
}

ResourceSet CultivationLogic::totalTrainingCost(const CGTownInstance * town, const CreatureID & from, const CreatureID & target, int count)
{
	ResourceSet total;
	for(const auto & step : trainingPath(from, target))
		total += stageCost(town, step, count);
	return total;
}

int CultivationLogic::totalTrainingTurns(const CGTownInstance * town, const CreatureID & from, const CreatureID & target)
{
	int total = 0;
	for(const auto & step : trainingPath(from, target))
		total += stageTurns(town, step);
	return total;
}

CultivationLogic::TrainingUsage CultivationLogic::trainingUsage(const CGTownInstance * town)
{
	TrainingUsage usage;
	auto r = rules(*town->cb);
	int level = trainingHallLevel(town);
	if(level > 0 && level <= static_cast<int>(r->trainingQueues.size()))
		usage.maxQueues = r->trainingQueues[level - 1];
	if(level > 0 && level <= static_cast<int>(r->trainingCapacity.size()))
		usage.maxPeople = r->trainingCapacity[level - 1];
	for(const auto & batch : town->cultivation.batches)
	{
		if(!batch.active())
			continue;
		usage.queues += 1;
		usage.people += batch.count;
	}
	return usage;
}

CultivationLogic::ETrainingCheck CultivationLogic::canStartTraining(const CGTownInstance * town, const CreatureID & from, const CreatureID & target, int count, const ResourceSet & available)
{
	if(!isCultivationTown(town))
		return ETrainingCheck::NOT_CULTIVATION_TOWN;
	if(trainingHallLevel(town) <= 0)
		return ETrainingCheck::NO_TRAINING_HALL;
	if(count <= 0)
		return ETrainingCheck::BAD_COUNT;
	if(!vstd::contains(trainingTargets(town, from), target))
	{
		auto info = CreatureCultivation::of(target);
		if(nextStep(from, target) == CreatureID::NONE || !info.isCultivator())
			return ETrainingCheck::NOT_REACHABLE;
		if(info.realm > trainingHallLevel(town))
			return ETrainingCheck::HALL_LEVEL_TOO_LOW;
		return ETrainingCheck::NOT_RESEARCHED;
	}
	auto usage = trainingUsage(town);
	if(usage.queues >= usage.maxQueues)
		return ETrainingCheck::NO_FREE_QUEUE;
	if(usage.people + count > usage.maxPeople)
		return ETrainingCheck::NO_CAPACITY;
	if(!available.canAfford(stageCost(town, nextStep(from, target), count)))
		return ETrainingCheck::NO_RESOURCES;
	return ETrainingCheck::OK;
}

std::vector<CreatureID> CultivationLogic::transferTargets(const CGTownInstance * town, const CreatureID & from)
{
	std::vector<CreatureID> result;
	if(!isCultivationTown(town))
		return result;
	auto source = CreatureCultivation::of(from);
	if(!source.isCultivator() || source.realm <= 0 || source.realm > trainingHallLevel(town))
		return result;
	const SectCultivationState * s = sect(*town->cb, town->getOwner());
	for(const auto & creature : LIBRARY->creh->objects)
	{
		if(!creature)
			continue;
		auto info = CreatureCultivation::of(creature.get());
		if(!info.isCultivator() || info.realm != source.realm || info.school == source.school)
			continue;
		if(s && s->researchedRealm(info.school) < info.realm)
			continue;
		result.push_back(creature->getId());
	}
	return result;
}

ResourceSet CultivationLogic::transferCost(const CGTownInstance * town, const CreatureID & target, int count)
{
	ResourceSet cost;
	auto r = rules(*town->cb);
	auto info = CreatureCultivation::of(target);
	if(info.realm <= 0 || info.realm >= static_cast<int>(r->transfer.size()))
		return cost;
	const auto & stage = r->transfer[info.realm];
	cost = stage.cost * count;
	GameResID mainRes = mainResource(*r, info.school, sect(*town->cb, town->getOwner()), town);
	if(mainRes != GameResID::NONE)
		cost[mainRes] += stage.mainCost * count;
	return cost;
}

int CultivationLogic::transferTurns(const CGTownInstance * town, const CreatureID & target)
{
	auto r = rules(*town->cb);
	auto info = CreatureCultivation::of(target);
	if(info.realm <= 0 || info.realm >= static_cast<int>(r->transfer.size()))
		return 0;
	return std::max(r->minStageTurns, r->transfer[info.realm].turns);
}

std::vector<CreatureID> CultivationLogic::branchAlternatives(const CreatureID & creature)
{
	std::vector<CreatureID> result;
	auto source = CreatureCultivation::of(creature);
	if(!source.isCultivator() || source.branch <= 0)
		return result;
	for(const auto & other : LIBRARY->creh->objects)
	{
		if(!other || other->getId() == creature)
			continue;
		auto info = CreatureCultivation::of(other.get());
		if(info.isCultivator() && info.school == source.school && info.realm == source.realm && info.branch > 0 && info.branch != source.branch)
			result.push_back(other->getId());
	}
	return result;
}

ResourceSet CultivationLogic::researchCost(const CultivationRules & rules, int school, int realm, const SectCultivationState * sect, const CGTownInstance * town)
{
	ResourceSet cost;
	if(realm <= 0 || realm >= static_cast<int>(rules.research.size()))
		return cost;
	const auto & stage = rules.research[realm];
	cost = stage.cost;
	GameResID mainRes = mainResource(rules, school, sect, town);
	if(mainRes != GameResID::NONE)
		cost[mainRes] += stage.mainCost;
	return cost;
}

CultivationLogic::EResearchCheck CultivationLogic::canStartResearch(const CGTownInstance * town, int school, const ResourceSet & available)
{
	if(!isCultivationTown(town))
		return EResearchCheck::NOT_CULTIVATION_TOWN;
	if(libraryLevel(town) <= 0)
		return EResearchCheck::NO_LIBRARY;
	auto r = rules(*town->cb);
	if(!r->school(school))
		return EResearchCheck::UNKNOWN_SCHOOL;

	const IGameInfoCallback & cb = *town->cb;
	PlayerColor player = town->getOwner();
	const SectCultivationState * s = sect(cb, player);
	int realm = (s ? s->researchedRealm(school) : 0) + 1;
	if(realm >= r->realmCount())
		return EResearchCheck::ALL_RESEARCHED;
	if(maxLibraryLevel(cb, player) < realm)
		return EResearchCheck::LIBRARY_LEVEL_TOO_LOW;
	if(researchHeroCap(cb, player) < realm)
		return EResearchCheck::HERO_REALM_TOO_LOW;
	if(s)
	{
		for(const auto & project : s->projects)
			if(project.school == school)
				return EResearchCheck::ALREADY_RESEARCHING;
		if(static_cast<int>(s->projects.size()) >= researchSlots(cb, player))
			return EResearchCheck::NO_FREE_SLOT;
	}
	if(!available.canAfford(researchCost(*r, school, realm, s, town)))
		return EResearchCheck::NO_RESOURCES;
	return EResearchCheck::OK;
}

int CultivationLogic::researchDailyProgress(const IGameInfoCallback & cb, const CultivationResearch & project)
{
	auto r = rules(cb);
	if(project.realm <= 0 || project.realm >= static_cast<int>(r->research.size()))
		return 0;
	double baseTurns = std::max(0.1, r->research[project.realm].turns);
	int speed = 0;
	const CGTownInstance * town = townOrNull(cb, project.town);
	if(town)
	{
		int level = libraryLevel(town);
		if(level > 0 && level <= static_cast<int>(r->researchSpeedPercent.size()))
			speed += r->researchSpeedPercent[level - 1];
		// 本流派英雄驻城（来访或驻守）时再加速
		for(const auto * hero : {town->getVisitingHero(), town->getGarrisonHero()})
		{
			if(hero && heroSchool(*r, hero) == project.school)
			{
				speed += r->researchHeroBonusPercent;
				break;
			}
		}
	}
	return static_cast<int>(std::ceil(10000.0 * (100 + speed) / 100.0 / baseTurns));
}

int CultivationLogic::marketCap(const CultivationRules & rules, int marketCount, const GameResID & resource)
{
	if(rules.noTrade.count(resource))
		return 0;
	const auto & rate = rules.marketRate(marketCount);
	if(rules.rareResources.count(resource))
		return rate.rareCap;
	if(rules.basicResources.count(resource))
		return rate.basicCap;
	return -1;
}

// ---- 英雄修为、闭关、肉身 ----

CultivationLogic::HeroBodyStats CultivationLogic::heroBodyStats(const CultivationRules & rules, int realm, const std::array<int, 4> & stats, int school)
{
	HeroBodyStats result;
	if(rules.realmStandard.empty())
		return result;
	realm = std::clamp(realm, 0, static_cast<int>(rules.realmStandard.size()) - 1);
	const auto & standard = rules.realmStandard[realm];
	const auto & f = rules.heroBody;
	const auto roundHalfUp = [](double x){ return static_cast<int>(std::floor(x + 0.5 + 1e-9)); };
	const double compensation = f.compensationFor(school, realm); // 低境界补偿（按流派 × 境界）只乘攻击、生命、法力三个基准，防御、灵力不乘
	result.attack = roundHalfUp(standard.attack * f.attackScale * compensation * (1.0 + f.attackPercent / 100.0 * stats[0]));
	result.hp = roundHalfUp(standard.hp * f.hpScale * compensation * (1.0 + f.hpPercent / 100.0 * stats[1]));
	result.defense = std::max(0, roundHalfUp(standard.defense) + stats[1] + f.defenseOffset);
	result.power = standard.attack * f.powerScale * compensation * (1.0 + f.powerPercent / 100.0 * stats[2]);
	result.mana = rules.heroManaBase + rules.heroManaPerPoint * stats[3];
	return result;
}

CultivationLogic::HeroBodyStats CultivationLogic::heroBodyStats(const CultivationRules & rules, const CGHeroInstance * hero)
{
	if(!hero)
		return {};
	std::array<int, 4> stats = {};
	for(int i = 0; i < 4; ++i)
		stats[i] = hero->getPrimSkillLevel(PrimarySkill(i));
	return heroBodyStats(rules, heroRealm(rules, hero), stats, heroSchool(rules, hero));
}

std::vector<SecondarySkill> CultivationLogic::heroTechniques(const CultivationRules & rules, int school, int fromRealm, int toRealm)
{
	std::vector<SecondarySkill> result;
	auto it = rules.heroTechniques.find(school);
	if(it == rules.heroTechniques.end())
		return result;
	for(const auto & [realm, skills] : it->second)
		if(realm >= fromRealm && realm <= toRealm)
			result.insert(result.end(), skills.begin(), skills.end());
	return result;
}

bool CultivationLogic::heroCultivates(const CultivationRules & rules, const CGHeroInstance * hero)
{
	return hero && rules.heroCultivationEnabled() && heroSchool(rules, hero) > 0;
}

const CGTownInstance * CultivationLogic::heroSectTown(const CGHeroInstance * hero)
{
	if(!hero)
		return nullptr;
	const CGTownInstance * town = hero->getVisitedTown();
	if(!town || town->getOwner() != hero->getOwner() || !isCultivationTown(town))
		return nullptr;
	return town;
}

int CultivationLogic::heroExpPerPoint(const CultivationRules & rules, int realm)
{
	if(rules.heroExpPerPoint.empty())
		return 1;
	realm = std::clamp(realm, 0, static_cast<int>(rules.heroExpPerPoint.size()) - 1);
	return std::max(1, rules.heroExpPerPoint[realm]);
}

bool CultivationLogic::wildUnitGivesExp(const CultivationRules & rules, int heroRealm, const CCreature * creature)
{
	if(!creature)
		return true;
	const int gap = rules.wildExpRealmGapFor(creature->getId());
	if(gap <= 0)
		return true;
	const int realm = rules.wildRealmOf(creature);
	return realm < 0 || heroRealm - realm < gap;
}

int CultivationLogic::wildCultivationGain(const CultivationRules & rules, const CGHeroInstance * hero, const CArmedInstance * monster)
{
	if(!monster || !heroCultivates(rules, hero))
		return 0;
	const auto & state = hero->cultivation;
	if(state.inSeclusion() || state.progress >= rules.heroMaxProgress)
		return 0;
	const int realm = heroRealm(rules, hero);
	int64_t exp = 0;
	for(const auto & [slot, stack] : monster->Slots())
	{
		const CCreature * creature = stack->getCreature();
		if(creature && wildUnitGivesExp(rules, realm, creature))
			exp += static_cast<int64_t>(creature->getMaxHealth()) * stack->getCount();
	}
	const int64_t points = (exp + state.expRemainder) / heroExpPerPoint(rules, realm);
	return static_cast<int>(std::min<int64_t>(points, rules.heroMaxProgress - state.progress));
}

bool CultivationLogic::learningStoneBlocked(const CultivationRules & rules, const CGHeroInstance * hero)
{
	return rules.heroLearningStoneMaxRealm >= 0 && heroCultivates(rules, hero) && heroRealm(rules, hero) > rules.heroLearningStoneMaxRealm;
}

int CultivationLogic::growthGroupRealm(const CArmedInstance * monster)
{
	// 看怪物对象本身的兵种（战斗结算后部队可能已经清空），成长妖兽群一群只有一种
	const auto * creature = dynamic_cast<const CGCreature *>(monster);
	if(!creature || !creature->cb)
		return -1;
	// 只认规则表里成长妖兽群的兵种：正式地图模板的守军（guard*）也带境界标记，但不是成长群
	if(!rules(*creature->cb)->wildGrowth.isGrowthCreature(creature->getCreatureID()))
		return -1;
	return CreatureCultivation::of(creature->getCreatureID()).realm;
}

bool CultivationLogic::isGrowthGroup(const CArmedInstance * monster)
{
	return growthGroupRealm(monster) >= 0;
}

int CultivationLogic::growthYuntieReward(const IGameInfoCallback & cb, PlayerColor player, const CArmedInstance * monster)
{
	const int realm = growthGroupRealm(monster);
	if(realm < 0)
		return 0;
	auto r = rules(cb);
	const int drop = r->wildGrowth.yuntieFor(realm);
	if(drop <= 0 || r->wildGrowth.yuntieResource == GameResID::NONE)
		return 0;
	if(r->wildGrowth.yuntieCap <= 0)
		return drop;
	const SectCultivationState * state = sect(cb, player);
	const int got = state ? state->growthYuntie : 0;
	return std::clamp(r->wildGrowth.yuntieCap - got, 0, drop);
}

ResourceSet CultivationLogic::breakthroughCost(const CGHeroInstance * hero, const CGTownInstance * town)
{
	ResourceSet result;
	if(!hero)
		return result;
	auto r = rules(*hero->cb);
	const int target = heroRealm(*r, hero) + 1;
	if(target <= 0 || target >= static_cast<int>(r->heroBreakthrough.size()))
		return result;
	const auto & stage = r->heroBreakthrough[target];
	result = stage.cost;
	const int school = heroSchool(*r, hero);
	GameResID mainRes = mainResource(*r, school, sect(*hero->cb, hero->getOwner()), town);
	if(stage.mainCost > 0 && mainRes != GameResID::NONE)
		result[mainRes] += stage.mainCost;
	return result;
}

int CultivationLogic::breakthroughTurns(const CultivationRules & rules, const CGHeroInstance * hero)
{
	const int target = heroRealm(rules, hero) + 1;
	if(target <= 0 || target >= static_cast<int>(rules.heroBreakthrough.size()))
		return 0;
	return std::max(1, rules.heroBreakthrough[target].turns);
}

CultivationLogic::ESeclusionCheck CultivationLogic::canStartSeclusion(const CGHeroInstance * hero, const CGTownInstance * town, const ResourceSet & available)
{
	if(!hero)
		return ESeclusionCheck::NOT_CULTIVATOR;
	auto r = rules(*hero->cb);
	if(!heroCultivates(*r, hero))
		return ESeclusionCheck::NOT_CULTIVATOR;
	if(hero->cultivation.inSeclusion())
		return ESeclusionCheck::ALREADY_IN_SECLUSION;
	if(heroRealm(*r, hero) + 1 >= std::min<int>(r->realmCount(), r->heroBreakthrough.size()))
		return ESeclusionCheck::MAX_REALM;
	if(hero->cultivation.progress < r->heroMaxProgress)
		return ESeclusionCheck::PROGRESS_NOT_FULL;
	if(!town || heroSectTown(hero) != town)
		return ESeclusionCheck::NOT_IN_SECT_TOWN;
	if(!available.canAfford(breakthroughCost(hero, town)))
		return ESeclusionCheck::NO_RESOURCES;
	return ESeclusionCheck::OK;
}

int CultivationLogic::nearestEnemyHeroDistance(const IGameInfoCallback & cb, const CGTownInstance * town)
{
	if(!town)
		return -1;
	const int3 at = town->visitablePos();
	int best = -1;
	for(const auto & color : PlayerColor::ALL_PLAYERS())
	{
		const PlayerState * ps = cb.getPlayerState(color, false);
		if(!ps || cb.getPlayerRelations(color, town->getOwner()) != PlayerRelations::ENEMIES)
			continue;
		for(const auto * hero : ps->getHeroes())
		{
			const int3 pos = hero->visitablePos();
			if(pos.z != at.z)
				continue;
			const int d = std::max(std::abs(pos.x - at.x), std::abs(pos.y - at.y));
			if(best < 0 || d < best)
				best = d;
		}
	}
	return best;
}

bool CultivationLogic::aiSeclusionSafe(const IGameInfoCallback & cb, const CGTownInstance * town, const CGHeroInstance * hero)
{
	// 2026-12-14 P4：80 天三局里，开始闭关时 10 格内有敌方英雄的 9 次中 3 次被迫出关，其余 37 次中 2 次
	if(!town || !hero)
		return true;
	const int3 at = town->visitablePos();
	const uint64_t defenders = hero->getArmyStrength() + town->getArmyStrength();
	for(const auto & color : PlayerColor::ALL_PLAYERS())
	{
		const PlayerState * ps = cb.getPlayerState(color, false);
		if(!ps || cb.getPlayerRelations(color, town->getOwner()) != PlayerRelations::ENEMIES)
			continue;
		for(const auto * enemy : ps->getHeroes())
		{
			const int3 pos = enemy->visitablePos();
			if(pos.z != at.z || std::max(std::abs(pos.x - at.x), std::abs(pos.y - at.y)) > AI_SECLUSION_ENEMY_DISTANCE)
				continue;
			if(enemy->getArmyStrength() * 100 >= defenders * AI_SECLUSION_ENEMY_STRENGTH_PERCENT)
				return false;
		}
	}
	return true;
}

std::string CultivationLogic::realmName(int realm)
{
	static const std::vector<std::string> names = {"凡人", "炼气", "筑基", "金丹", "元婴", "化神"};
	return realm >= 0 && realm < static_cast<int>(names.size()) ? names[realm] : std::to_string(realm);
}

MetaString CultivationLogic::seclusionOfferText(const CGHeroInstance * hero, const CGTownInstance * town)
{
	// 闭关突破%s：需灵石 %d%s，闭关 %d 回合，期间不能出城。提前出关，本次投入作废。是否开始？
	// 按意思分行，费用每行两样，免得数字和名目被拆到两行
	auto r = rules(*hero->cb);
	const ResourceSet cost = breakthroughCost(hero, town);
	MetaString text;
	text.appendTextID(hero->getNameTextID());
	text.appendRawString("闭关突破" + realmName(heroRealm(*r, hero) + 1) + "：\n需灵石 " + std::to_string(cost[EGameResID::GOLD]));
	int listed = 1;
	for(GameResID res : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		if(res == EGameResID::GOLD || cost[res] <= 0)
			continue;
		text.appendRawString(listed % 2 == 0 ? "、\n" : "、");
		text.appendName(res);
		text.appendRawString(" " + std::to_string(cost[res]));
		++listed;
	}
	text.appendRawString("，\n闭关 " + std::to_string(breakthroughTurns(*r, hero)) + " 回合，期间不能出城。\n提前出关，本次投入作废。\n\n是否开始？");
	return text;
}

ResourceSet CultivationLogic::heroRecruitCost(const IGameInfoCallback & cb, PlayerColor player, const CGHeroInstance * hero)
{
	ResourceSet result;
	auto r = rules(cb);
	if(!hero || !heroCultivates(*r, hero))
	{
		result[EGameResID::GOLD] = GameConstants::HERO_GOLD_COST;
		return result;
	}
	result = r->heroRecruitCost;
	GameResID mainRes = mainResource(*r, heroSchool(*r, hero), sect(cb, player), nullptr);
	if(r->heroRecruitMain > 0 && mainRes != GameResID::NONE)
		result[mainRes] += r->heroRecruitMain;
	return result;
}

VCMI_LIB_NAMESPACE_END
