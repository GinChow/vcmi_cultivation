/*
 * SeclusionBehavior.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "SeclusionBehavior.h"
#include "../AIGateway.h"
#include "../AIUtility.h"
#include "../Goals/StayAtTown.h"
#include "../Goals/Composition.h"
#include "../Goals/ExecuteHeroChain.h"
#include "../Engine/Nullkiller.h"
#include "../../../lib/cultivation/CultivationLogic.h"
#include "../../../lib/cultivation/CultivationRules.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/CGTownInstance.h"

namespace NK2AI
{

using namespace Goals;

std::string SeclusionBehavior::toString() const
{
	return "SeclusionBehavior";
}

bool SeclusionBehavior::readyForBreakthrough(const Nullkiller * aiNk, const CGHeroInstance * hero)
{
	if(!hero)
		return false;
	const auto rules = CultivationLogic::rules(*aiNk->cc);
	if(!rules->heroCultivationEnabled() || !CultivationLogic::heroCultivates(*rules, hero) || hero->cultivation.inSeclusion())
		return false;
	if(CultivationLogic::heroRealm(*rules, hero) + 1 >= std::min<int>(rules->realmCount(), rules->heroBreakthrough.size()))
		return false;
	return hero->cultivation.progress >= rules->heroMaxProgress;
}

std::optional<TResources> SeclusionBehavior::breakthroughCost(const Nullkiller * aiNk, const CGHeroInstance * hero, const CGTownInstance * town)
{
	if(!town || town->getOwner() != aiNk->playerID || !CultivationLogic::isCultivationTown(town))
		return std::nullopt;
	return CultivationLogic::breakthroughCost(hero, town);
}

TResources SeclusionBehavior::reservation(const Nullkiller * aiNk)
{
	const auto rules = CultivationLogic::rules(*aiNk->cc);
	const CGHeroInstance * best = nullptr;
	for(const auto * hero : aiNk->cc->getHeroesInfo())
	{
		if(!readyForBreakthrough(aiNk, hero))
			continue;
		if(!best || CultivationLogic::heroRealm(*rules, hero) > CultivationLogic::heroRealm(*rules, best))
			best = hero;
	}
	if(!best)
		return TResources();
	for(const auto * town : aiNk->cc->getTownsInfo())
		if(auto cost = breakthroughCost(aiNk, best, town))
			return *cost;
	return TResources();
}

TResources SeclusionBehavior::breakthroughDemand(const Nullkiller * aiNk)
{
	const auto rules = CultivationLogic::rules(*aiNk->cc);
	if(!rules->heroCultivationEnabled())
		return TResources();
	const CGHeroInstance * best = nullptr;
	for(const auto * hero : aiNk->cc->getHeroesInfo())
	{
		if(!CultivationLogic::heroCultivates(*rules, hero) || hero->cultivation.inSeclusion())
			continue;
		if(CultivationLogic::heroRealm(*rules, hero) + 1 >= std::min<int>(rules->realmCount(), rules->heroBreakthrough.size()))
			continue;
		if(hero->cultivation.progress * 100 < rules->heroMaxProgress * NEAR_FULL_PERCENT)
			continue;
		if(!best || CultivationLogic::heroRealm(*rules, hero) > CultivationLogic::heroRealm(*rules, best)
			|| (CultivationLogic::heroRealm(*rules, hero) == CultivationLogic::heroRealm(*rules, best) && hero->cultivation.progress > best->cultivation.progress))
			best = hero;
	}
	if(!best)
		return TResources();
	for(const auto * town : aiNk->cc->getTownsInfo())
	{
		if(auto cost = breakthroughCost(aiNk, best, town))
		{
			TResources demand = *cost;
			if(readyForBreakthrough(aiNk, best))
			{
				demand -= aiNk->cc->getResourceAmount();
				demand.positive();
			}
			return demand;
		}
	}
	return TResources();
}

bool SeclusionBehavior::townThreatened(const Nullkiller * aiNk, const CGTownInstance * town)
{
	const auto & threat = aiNk->dangerHitMap->getTileThreat(town->visitablePos()).fastestDanger;
	return threat.danger > 0 && threat.turn <= 1;
}

bool SeclusionBehavior::wantsToStay(const Nullkiller * aiNk, const CGHeroInstance * hero, const CGTownInstance * town)
{
	return hero->getVisitedTown() != town || townThreatened(aiNk, town);
}

Goals::TGoalVec SeclusionBehavior::decompose(const Nullkiller * aiNk) const
{
	// 修为已满、钱够的英雄回本宗城镇停一回合，回合开始时 CultivationProcessor::autoManage 让它闭关（或进城时直接闭关）。
	// 任务在 PriorityEvaluator 的 SECLUSION 档评分：只让“眼前能拿下的城和英雄”“马上要被打的城”排在它前面
	Goals::TGoalVec tasks;
	const auto resources = aiNk->cc->getResourceAmount();
	std::vector<AIPath> paths;

	for(const auto * town : aiNk->cc->getTownsInfo())
	{
		bool anyReady = false;
		for(const auto * hero : aiNk->cc->getHeroesInfo())
		{
			auto cost = breakthroughCost(aiNk, hero, town);
			if(readyForBreakthrough(aiNk, hero) && cost && resources.canAfford(*cost) && wantsToStay(aiNk, hero, town))
				anyReady = true;
		}
		if(!anyReady)
			continue;

		aiNk->pathfinder->calculatePathInfo(paths, town->visitablePos());
		for(auto & path : paths)
		{
			const CGHeroInstance * hero = path.targetHero;
			auto cost = breakthroughCost(aiNk, hero, town);
			if(!readyForBreakthrough(aiNk, hero) || !cost || !resources.canAfford(*cost) || !wantsToStay(aiNk, hero, town))
				continue;
			// 只走英雄本人（exchangeCount 1 = 只有自己，不经他人接力），路上没有挡路的守卫，城门口没人
			if(path.getFirstBlockedAction() || path.exchangeCount > 1 || path.heroArmy != hero)
				continue;
			if(town->getVisitingHero() && town->getVisitingHero() != hero)
				continue;

			Composition seclusion;
			seclusion.addNextSequence({sptr(ExecuteHeroChain(path)), sptr(StayAtTown(town, path))});
			tasks.push_back(sptr(seclusion));
		}
	}

	return tasks;
}

}
