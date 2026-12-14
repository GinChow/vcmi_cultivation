/*
 * CultivationProcessor.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CultivationProcessor.h"

#include "../CGameHandler.h"
#include "../../lib/callback/GameRandomizer.h"
#include "../../lib/CCreatureHandler.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/CSkillHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/mapObjectConstructors/AObjectTypeHandler.h"
#include "../../lib/mapObjectConstructors/CObjectClassesHandler.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/gameState/CGameState.h"
#include "../../lib/mapObjects/CGCreature.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/army/CCommanderInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/networkPacks/PacksForClient.h"
#include "../../lib/networkPacks/PacksForServer.h"
#include "../../lib/networkPacks/StackLocation.h"

#include <vstd/RNG.h>

namespace
{
/// 按流派、境界、分支找兵种（分支 0 表示不分支，即炼气）
CreatureID findCultivator(int school, int realm, int branch)
{
	for(const auto & creature : LIBRARY->creh->objects)
	{
		if(!creature)
			continue;
		auto info = CreatureCultivation::of(creature.get());
		if(info.isCultivator() && info.school == school && info.realm == realm && (realm < 2 || info.branch == branch))
			return creature->getId();
	}
	return CreatureID::NONE;
}

std::string realmName(int realm)
{
	static const std::vector<std::string> names = {"凡人", "炼气", "筑基", "金丹", "元婴", "化神"};
	return realm >= 0 && realm < static_cast<int>(names.size()) ? names[realm] : std::to_string(realm);
}

/// 资源够付几份 unit（unit 里为 0 的资源不限制）
int affordableCount(const ResourceSet & available, const ResourceSet & unit, int upper)
{
	int result = upper;
	for(GameResID res : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		if(unit[res] <= 0)
			continue;
		result = std::min<int>(result, available[res] / unit[res]);
	}
	return std::max(0, result);
}
}

CultivationProcessor::CultivationProcessor(CGameHandler * gameHandler)
	: gameHandler(gameHandler)
{
}

std::shared_ptr<const CultivationRules> CultivationProcessor::rules() const
{
	return CultivationRules::get(gameHandler->gameInfo().getSettings());
}

void CultivationProcessor::onNewTurn(bool firstTurn, bool newWeek)
{
	auto r = rules();
	if(!r->enabled)
		return;
	// 纯战斗地图（--battle-scenario）没有宗门经营；发开局资源会触发胜负检查，纯战斗地图一检查就直接结束对局
	if(gameHandler->gameInfo().getMapHeader()->battleOnly)
		return;

	initializeGame(firstTurn);

	if(newWeek && !firstTurn)
		resetMarketQuotas();

	const auto & towns = gameHandler->gameState().getMap().getAllTowns();
	if(newWeek)
	{
		for(const auto & townID : towns)
			refreshMercenaries(gameHandler->gameInfo().getTown(townID));
	}

	for(const auto & [color, state] : gameHandler->gameState().players)
		if(color.isValidPlayer() && state.status == EPlayerStatus::INGAME)
			advanceResearch(color);

	for(const auto & townID : towns)
		advanceTown(gameHandler->gameInfo().getTown(townID));

	reviveHeroBodies();

	if(r->heroCultivationEnabled())
	{
		for(const auto & [color, state] : gameHandler->gameState().players)
			if(color.isValidPlayer() && state.status == EPlayerStatus::INGAME)
			{
				advanceHeroes(color);
				// 跑局核对用：每家每天的城镇、英雄数（看城池失守，P4）
				logGlobal->info("Cultivation player: %d day %d towns %d heroes %d", color.getNum(), gameHandler->gameInfo().getCalendar().getCurrentDay(),
					static_cast<int>(state.getTowns().size()), static_cast<int>(state.getHeroes().size()));
			}
	}

	if(r->heroCultivationEnabled())
		spawnGrowthGroups();

	if(r->aiAutoManage)
	{
		for(const auto & [color, state] : gameHandler->gameState().players)
			if(color.isValidPlayer() && state.status == EPlayerStatus::INGAME && !state.isHuman())
				autoManage(color);
	}
}

void CultivationProcessor::reviveHeroBodies()
{
	for(const auto & [color, state] : gameHandler->gameState().players)
	{
		if(!color.isValidPlayer() || state.status != EPlayerStatus::INGAME)
			continue;
		for(const CGHeroInstance * hero : state.getHeroes())
		{
			const auto * commander = hero->getCommander();
			if(!commander || commander->alive)
				continue;
			const auto * town = hero->getVisitedTown();
			if(!town || town->getOwner() != color)
				continue;
			if(LIBRARY->creh->getCommanderResurrectionPrice(commander->getCreature()).nonZero())
				continue;
			logGlobal->info("Cultivation: body of hero %s restored at turn start in %s", hero->getNameTextID(), town->getNameTextID());
			SetCommanderProperty property;
			property.heroid = hero->id;
			property.which = SetCommanderProperty::ALIVE;
			property.amount = 1;
			gameHandler->sendAndApply(property);
		}
	}
}

void CultivationProcessor::initializeGame(bool firstTurn)
{
	auto r = rules();
	for(const auto & [color, state] : gameHandler->gameState().players)
	{
		if(!color.isValidPlayer())
			continue;
		if(!state.cultivation.initialized)
			initializeSect(color);
		if(firstTurn && r->hasStartingResources)
		{
			// 开局资源按设定（灵石 20,000、灵木灵矿各 200、五行稀有各 80、陨铁 0，×10 计量），不分难度
			SetResources sr;
			sr.mode = ChangeValueMode::ABSOLUTE;
			sr.player = color;
			sr.res = r->startingResources;
			gameHandler->sendAndApply(sr);
		}
	}
	assignVeins(firstTurn);
}

void CultivationProcessor::initializeSect(PlayerColor player)
{
	auto r = rules();
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	if(!ps)
		return;

	SectCultivationState sect = ps->cultivation;
	sect.researched.assign(r->schools.size(), 0);

	// 开局英雄的流派默认已研究炼气（设定 §六）；没有英雄或职业不属于任何流派时按剑修
	auto heroes = ps->getHeroes();
	int mainSchool = heroes.empty() ? 0 : CultivationLogic::heroSchool(*r, heroes.front());
	if(!r->school(mainSchool))
		mainSchool = 1;
	if(mainSchool < static_cast<int>(sect.researched.size()))
		sect.researched[mainSchool] = 1;

	// 开局主城灵脉 = 开局英雄流派的五行；法修英雄自选五行（灰盒先随机）
	auto & rng = gameHandler->getRandomGenerator();
	int mainElement = r->schoolElement(mainSchool, -1);
	if(mainElement < 0)
	{
		mainElement = rng.nextInt(0, static_cast<int>(r->elementOrder.size()) - 1);
		sect.spellElement = mainElement;
	}

	for(const auto * town : ps->getTowns())
	{
		if(!CultivationLogic::isCultivationTown(town))
			continue;
		if(town->cultivation.vein < 0)
		{
			TownCultivationState state = town->cultivation;
			state.vein = mainElement;
			sendTown(town, state);
		}
		break; // 只有第一座城算主城
	}

	sect.initialized = true;
	logGlobal->info("Cultivation: player %s initialized, main school %d, spell element %d", player.toString(), mainSchool, sect.spellElement);
	sendSect(player, sect);
}

void CultivationProcessor::assignVeins(bool firstTurn)
{
	auto r = rules();
	auto & rng = gameHandler->getRandomGenerator();
	for(const auto & townID : gameHandler->gameState().getMap().getAllTowns())
	{
		const CGTownInstance * town = gameHandler->gameInfo().getTown(townID);
		if(!CultivationLogic::isCultivationTown(town) || town->cultivation.vein >= 0 || r->elementOrder.empty())
			continue;
		TownCultivationState state = town->cultivation;
		state.vein = rng.nextInt(0, static_cast<int>(r->elementOrder.size()) - 1);
		logGlobal->info("Cultivation: town %d gets vein %d", town->id.getNum(), state.vein);
		sendTown(town, state);
	}
}

void CultivationProcessor::resetMarketQuotas()
{
	for(const auto & [color, state] : gameHandler->gameState().players)
	{
		if(!color.isValidPlayer() || state.cultivation.marketAcquired.empty())
			continue;
		SectCultivationState sect = state.cultivation;
		sect.marketAcquired.clear();
		sendSect(color, sect);
	}
}

void CultivationProcessor::refreshMercenaries(const CGTownInstance * town)
{
	if(!CultivationLogic::isCultivationTown(town))
		return;
	auto r = rules();
	int level = CultivationLogic::guestPeakLevel(town);
	auto & rng = gameHandler->getRandomGenerator();

	// 散修流派随机，每周期一刷，未招满的不累积（设定 §五「散修」）
	std::vector<CultivationMercenary> pool;
	if(level > 0)
	{
		for(const auto & merc : r->mercenaries)
		{
			if(merc.guestPeakLevel > level || merc.pool <= 0)
				continue;
			std::vector<int> schools;
			for(const auto & s : r->schools)
				if(s.index > 0)
					schools.push_back(s.index);
			if(schools.empty())
				continue;
			int school = schools[rng.nextInt(0, static_cast<int>(schools.size()) - 1)];
			int branch = merc.realm >= 2 ? rng.nextInt(1, 3) : 0;
			CreatureID creature = findCultivator(school, merc.realm, branch);
			if(creature == CreatureID::NONE)
				continue;
			pool.push_back({creature, merc.pool, merc.price});
		}
	}

	TownCultivationState state = town->cultivation;
	state.mercenaries = pool;
	sendTown(town, state);
}

void CultivationProcessor::advanceResearch(PlayerColor player)
{
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	if(!ps || ps->cultivation.projects.empty())
		return;

	auto r = rules();
	SectCultivationState sect = ps->cultivation;
	std::vector<CultivationResearch> remaining;
	for(auto project : sect.projects)
	{
		project.progress += CultivationLogic::researchDailyProgress(gameHandler->gameInfo(), project);
		if(project.progress >= 10000)
		{
			if(project.school < static_cast<int>(sect.researched.size()))
				sect.researched[project.school] = std::max(sect.researched[project.school], project.realm);
			const auto * s = r->school(project.school);
			logGlobal->info("Cultivation: player %s finished research school %d realm %d", player.toString(), project.school, project.realm);
			notify(player, MetaString::createFromRawString("藏经阁：" + (s ? s->name : std::string("流派")) + realmName(project.realm) + "研究完成，修炼院可以培养到这一境界了。"));
		}
		else
			remaining.push_back(project);
	}
	sect.projects = remaining;
	sendSect(player, sect);
}

bool CultivationProcessor::tryStartStage(const CGTownInstance * town, CultivationBatch & batch, ResourceSet & available, int & freeQueues, int & freePeople)
{
	bool transfer = batch.kind == CultivationBatch::EKind::TRANSFER;
	CreatureID next = transfer ? batch.target : CultivationLogic::nextStep(batch.current, batch.target);
	if(next == CreatureID::NONE)
		return false;
	if(freeQueues <= 0 || freePeople < batch.count)
		return false;

	ResourceSet cost = transfer ? CultivationLogic::transferCost(town, next, batch.count) : CultivationLogic::stageCost(town, next, batch.count);
	if(!available.canAfford(cost))
		return false;

	available -= cost;
	logGlobal->info("Cultivation: town %d stage %s -> %s x%d paid %s", town->id.getNum(), batch.current.toEntity(LIBRARY)->getJsonKey(), next.toEntity(LIBRARY)->getJsonKey(), batch.count, cost.toString());
	int turns = transfer ? CultivationLogic::transferTurns(town, next) : CultivationLogic::stageTurns(town, next);
	batch.stagePaid = true;
	batch.turnsLeft = turns;
	batch.stageTurns = turns;
	freeQueues -= 1;
	freePeople -= batch.count;
	return true;
}

void CultivationProcessor::advanceTown(const CGTownInstance * town)
{
	if(!CultivationLogic::isCultivationTown(town))
		return;
	if(town->cultivation.batches.empty() && town->cultivation.finished.empty())
		return;

	PlayerColor owner = town->getOwner();
	TownCultivationState state = town->cultivation;
	bool changed = false;

	// 1. 进行中的阶段过一回合；到期就升一境
	for(auto & batch : state.batches)
	{
		if(!batch.stagePaid)
			continue;
		batch.turnsLeft -= 1;
		changed = true;
		if(batch.turnsLeft > 0)
			continue;
		batch.current = batch.kind == CultivationBatch::EKind::TRANSFER ? batch.target : CultivationLogic::nextStep(batch.current, batch.target);
		batch.stagePaid = false;
		batch.turnsLeft = 0;
		batch.stageTurns = 0;
	}

	// 2. 练成的放回城里；放不下就暂存
	std::vector<CultivationBatch> ongoing;
	for(auto & batch : state.batches)
	{
		if(batch.stagePaid || batch.current != batch.target)
		{
			ongoing.push_back(batch);
			continue;
		}
		changed = true;
		logGlobal->info("Cultivation: town %d batch finished %s x%d", town->id.getNum(), batch.current.toEntity(LIBRARY)->getJsonKey(), batch.count);
		if(owner.isValidPlayer() && placeInTown(town, batch.current, batch.count))
		{
			MetaString text;
			text.appendTextID(town->getNameTextID());
			text.appendRawString("修炼院：" + std::to_string(batch.count) + " 名");
			text.appendNamePlural(batch.current);
			text.appendRawString("出关。");
			notify(owner, text);
		}
		else
			state.finished.emplace_back(batch.current, batch.count);
	}
	state.batches = ongoing;

	// 3. 暂存的再试一次
	std::vector<std::pair<CreatureID, int32_t>> stillWaiting;
	for(const auto & item : state.finished)
	{
		if(owner.isValidPlayer() && placeInTown(town, item.first, item.second))
			changed = true;
		else
			stillWaiting.push_back(item);
	}
	state.finished = stillWaiting;

	// 4. 未开始（含暂停）的批次按顺序尝试开新阶段：有空队列、在修名额、资源才开
	if(owner.isValidPlayer())
	{
		const PlayerState * ps = gameHandler->gameInfo().getPlayerState(owner, false);
		ResourceSet available = ps ? ps->resources : ResourceSet();
		ResourceSet before = available;
		auto usage = CultivationLogic::trainingUsage(town);
		int activeQueues = 0;
		int activePeople = 0;
		for(const auto & batch : state.batches)
		{
			if(batch.stagePaid)
			{
				activeQueues += 1;
				activePeople += batch.count;
			}
		}
		int freeQueues = usage.maxQueues - activeQueues;
		int freePeople = usage.maxPeople - activePeople;
		for(auto & batch : state.batches)
		{
			if(!batch.stagePaid && tryStartStage(town, batch, available, freeQueues, freePeople))
				changed = true;
		}
		ResourceSet spent = before - available;
		if(!spent.empty())
			gameHandler->giveResources(owner, -spent);
	}

	if(changed)
		sendTown(town, state);
}

bool CultivationProcessor::placeInTown(const CGTownInstance * town, const CreatureID & creature, int count)
{
	std::vector<const CArmedInstance *> armies = {town->getUpperArmy()};
	if(town->getVisitingHero())
		armies.push_back(town->getVisitingHero());
	for(const auto * army : armies)
	{
		if(!army)
			continue;
		SlotID slot = army->getSlotFor(creature);
		if(slot.validSlot())
			return gameHandler->addToSlot(StackLocation(army->id, slot), creature.toCreature(), count);
	}
	return false;
}

bool CultivationProcessor::handleAction(const CultivationAction & action)
{
	auto r = rules();
	if(!r->enabled)
		return gameHandler->complain("修仙规则未启用");
	const CGTownInstance * town = gameHandler->gameInfo().getTown(action.town);
	if(!CultivationLogic::isCultivationTown(town))
		return gameHandler->complain("不是修仙宗门的城镇");
	if(town->getOwner() != action.player)
		return gameHandler->complain("不是自己的城镇");

	const CArmedInstance * army = nullptr;
	if(action.army.hasValue())
	{
		army = dynamic_cast<const CArmedInstance *>(gameHandler->gameInfo().getObj(action.army, false));
		bool inTown = army == town || army == town->getVisitingHero() || army == town->getGarrisonHero();
		if(!army || !inTown || army->getOwner() != action.player)
			return gameHandler->complain("部队不在这座城里");
	}

	switch(action.type)
	{
		case CultivationAction::EType::TRAIN_START:
			return army ? startTraining(town, army, action.slot, action.count, action.creature, false) : gameHandler->complain("没有指定部队");
		case CultivationAction::EType::TRANSFER_START:
			return army ? startTraining(town, army, action.slot, action.count, action.creature, true) : gameHandler->complain("没有指定部队");
		case CultivationAction::EType::TRAIN_CANCEL:
			return cancelTraining(town, action.index);
		case CultivationAction::EType::TRAIN_COLLECT:
			return collectFinished(town, action.index);
		case CultivationAction::EType::RESEARCH_START:
			return startResearch(town, action.school);
		case CultivationAction::EType::HIRE_MERCENARY:
			return hireMercenary(town, army, action.index, action.count);
		case CultivationAction::EType::START_SECLUSION:
		{
			const auto * hero = dynamic_cast<const CGHeroInstance *>(army);
			if(!hero)
				return gameHandler->complain("没有指定英雄");
			if(CultivationLogic::canStartSeclusion(hero, town, gameHandler->gameInfo().getPlayerState(action.player)->resources) != CultivationLogic::ESeclusionCheck::OK)
				return gameHandler->complain("不满足闭关条件");
			return startSeclusion(hero, town);
		}
		case CultivationAction::EType::END_SECLUSION:
		{
			const auto * hero = dynamic_cast<const CGHeroInstance *>(army);
			if(!hero || !hero->cultivation.inSeclusion())
				return gameHandler->complain("英雄不在闭关");
			HeroCultivationState state = hero->cultivation;
			logGlobal->info("Cultivation hero: %s seclusion forfeited (left early), progress %d", hero->getNameTextID(), state.progress);
			state.seclusionTurnsLeft = 0;
			state.seclusionTurns = 0;
			state.seclusionTown = ObjectInstanceID();
			sendHero(hero, state);
			return true;
		}
	}
	return gameHandler->complain("未知的修仙请求");
}

bool CultivationProcessor::startTraining(const CGTownInstance * town, const CArmedInstance * army, SlotID slot, int count, CreatureID target, bool transfer)
{
	if(!army->hasStackAtSlot(slot))
		return gameHandler->complain("该位置没有部队");
	const auto & stack = army->getStack(slot);
	if(count <= 0 || count > stack.getCount())
		return gameHandler->complain("人数不对");
	if(army->stacksCount() == 1 && count == stack.getCount() && army->needsLastStack())
		return gameHandler->complain("英雄至少要留一支部队");

	CreatureID from = stack.getId();
	PlayerColor owner = town->getOwner();
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(owner);

	CultivationBatch batch;
	batch.kind = transfer ? CultivationBatch::EKind::TRANSFER : CultivationBatch::EKind::TRAIN;
	batch.current = from;
	batch.target = target;
	batch.count = count;

	if(transfer)
	{
		if(!vstd::contains(CultivationLogic::transferTargets(town, from), target))
			return gameHandler->complain("不能转修到这个流派");
	}
	else
	{
		auto check = CultivationLogic::canStartTraining(town, from, target, count, ps->resources);
		if(check != CultivationLogic::ETrainingCheck::OK)
			return gameHandler->complain("不能开始培养，原因代码 " + std::to_string(static_cast<int>(check)));
	}

	auto usage = CultivationLogic::trainingUsage(town);
	int freeQueues = usage.maxQueues - usage.queues;
	int freePeople = usage.maxPeople - usage.people;
	ResourceSet available = ps->resources;
	if(!tryStartStage(town, batch, available, freeQueues, freePeople))
		return gameHandler->complain("修炼院没有空队列、在修名额不足，或资源不够");

	StackLocation location(army->id, slot);
	if(count == stack.getCount())
		gameHandler->eraseStack(location, true);
	else
		gameHandler->changeStackCount(location, -count, ChangeValueMode::RELATIVE);

	gameHandler->giveResources(owner, available - ps->resources);

	TownCultivationState state = town->cultivation;
	state.batches.push_back(batch);
	sendTown(town, state);
	return true;
}

bool CultivationProcessor::cancelTraining(const CGTownInstance * town, int index)
{
	TownCultivationState state = town->cultivation;
	if(index < 0 || index >= static_cast<int>(state.batches.size()))
		return gameHandler->complain("没有这个批次");

	CultivationBatch batch = state.batches[index];
	state.batches.erase(state.batches.begin() + index);

	if(batch.stagePaid && rules()->refundOnCancel)
	{
		bool transfer = batch.kind == CultivationBatch::EKind::TRANSFER;
		CreatureID next = transfer ? batch.target : CultivationLogic::nextStep(batch.current, batch.target);
		ResourceSet refund = transfer ? CultivationLogic::transferCost(town, next, batch.count) : CultivationLogic::stageCost(town, next, batch.count);
		gameHandler->giveResources(town->getOwner(), refund);
	}

	// 已完成的境界不倒退：以当前境界回到城里
	if(!placeInTown(town, batch.current, batch.count))
		state.finished.emplace_back(batch.current, batch.count);
	sendTown(town, state);
	return true;
}

bool CultivationProcessor::collectFinished(const CGTownInstance * town, int index)
{
	TownCultivationState state = town->cultivation;
	if(index < 0 || index >= static_cast<int>(state.finished.size()))
		return gameHandler->complain("没有这项");
	auto item = state.finished[index];
	if(!placeInTown(town, item.first, item.second))
		return gameHandler->complain("城里没有空位");
	state.finished.erase(state.finished.begin() + index);
	sendTown(town, state);
	return true;
}

bool CultivationProcessor::startResearch(const CGTownInstance * town, int school)
{
	auto r = rules();
	PlayerColor owner = town->getOwner();
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(owner);
	auto check = CultivationLogic::canStartResearch(town, school, ps->resources);
	if(check != CultivationLogic::EResearchCheck::OK)
		return gameHandler->complain("不能立项研究，原因代码 " + std::to_string(static_cast<int>(check)));

	SectCultivationState sect = ps->cultivation;
	if(sect.researched.size() < r->schools.size())
		sect.researched.resize(r->schools.size(), 0);
	// 法修在宗门首次研究时选定五行，之后的培养与研究都消耗该资源（设定 §二）；灰盒按立项所在城的灵脉
	const auto * s = r->school(school);
	if(s && s->element.empty() && sect.spellElement < 0)
		sect.spellElement = std::max(0, town->cultivation.vein);

	int realm = sect.researchedRealm(school) + 1;
	ResourceSet cost = CultivationLogic::researchCost(*r, school, realm, &sect, town);
	if(!ps->resources.canAfford(cost))
		return gameHandler->complain("资源不够");

	CultivationResearch project;
	project.school = school;
	project.realm = realm;
	project.town = town->id;
	project.progress = 0;
	sect.projects.push_back(project);
	logGlobal->info("Cultivation: player %s starts research school %d realm %d in town %d, cost %s", owner.toString(), school, realm, town->id.getNum(), cost.toString());

	gameHandler->giveResources(owner, -cost);
	sendSect(owner, sect);
	return true;
}

bool CultivationProcessor::hireMercenary(const CGTownInstance * town, const CArmedInstance * army, int index, int count)
{
	TownCultivationState state = town->cultivation;
	if(index < 0 || index >= static_cast<int>(state.mercenaries.size()))
		return gameHandler->complain("没有这项散修");
	auto & merc = state.mercenaries[index];
	if(count <= 0 || count > merc.count)
		return gameHandler->complain("人数不对");

	ResourceSet cost;
	cost[GameResID::GOLD] = merc.price * count;
	PlayerColor owner = town->getOwner();
	if(!gameHandler->gameInfo().getPlayerState(owner)->resources.canAfford(cost))
		return gameHandler->complain("灵石不够");

	bool placed = false;
	if(army)
	{
		SlotID slot = army->getSlotFor(merc.creature);
		if(slot.validSlot())
			placed = gameHandler->addToSlot(StackLocation(army->id, slot), merc.creature.toCreature(), count);
	}
	if(!placed)
		placed = placeInTown(town, merc.creature, count);
	if(!placed)
		return gameHandler->complain("没有空位放散修");

	gameHandler->giveResources(owner, -cost);
	merc.count -= count;
	sendTown(town, state);
	return true;
}

int CultivationProcessor::marketRemaining(PlayerColor player, int marketCount, GameResID resource) const
{
	auto r = rules();
	if(!r->enabled)
		return -1;
	int cap = CultivationLogic::marketCap(*r, marketCount, resource);
	if(cap < 0)
		return -1;
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	int acquired = 0;
	if(ps)
	{
		auto it = ps->cultivation.marketAcquired.find(resource);
		if(it != ps->cultivation.marketAcquired.end())
			acquired = it->second;
	}
	return std::max(0, cap - acquired);
}

void CultivationProcessor::recordMarketAcquisition(PlayerColor player, GameResID resource, int amount)
{
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	if(!ps || amount <= 0)
		return;
	SectCultivationState sect = ps->cultivation;
	sect.marketAcquired[resource] += amount;
	sendSect(player, sect);
}

void CultivationProcessor::autoManage(PlayerColor player)
{
	// 电脑玩家的最小托管（方案第七节）：Nullkiller2 不懂修炼院和藏经阁，由服务器按简单规则代办
	auto r = rules();
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	if(!ps)
		return;

	// 闭关：修为已满、回合开始时站在本宗城镇的英雄，钱够就闭关突破（P2）；附近有够强的敌方英雄时先不闭关（P4，aiSeclusionSafe）
	if(r->heroCultivationEnabled())
	{
		for(const auto * hero : ps->getHeroes())
		{
			const CGTownInstance * town = CultivationLogic::heroSectTown(hero);
			const PlayerState * fresh = gameHandler->gameInfo().getPlayerState(player, false);
			if(town && CultivationLogic::canStartSeclusion(hero, town, fresh->resources) == CultivationLogic::ESeclusionCheck::OK
				&& CultivationLogic::aiSeclusionSafe(gameHandler->gameInfo(), town, hero))
				startSeclusion(hero, town);
		}
	}

	// 预留突破费用（境界节奏方案，2026-12-14）：修为 ≥ 70% 的最高境界英雄下一次突破的费用，研究、建修炼院、培养都只用扣掉这部分后的资源，
	// 免得主资源、陨铁先被练兵和研究花掉（与 Nullkiller2 的 SeclusionBehavior::breakthroughDemand 同口径）
	ResourceSet reserve;
	if(r->heroCultivationEnabled())
	{
		const CGHeroInstance * reserveHero = nullptr;
		for(const auto * hero : ps->getHeroes())
		{
			if(!heroCultivates(hero) || hero->cultivation.inSeclusion() || hero->cultivation.progress * 100 < r->heroMaxProgress * 70)
				continue;
			const int realm = CultivationLogic::heroRealm(*r, hero);
			if(realm + 1 >= r->realmCount())
				continue;
			if(!reserveHero || realm > CultivationLogic::heroRealm(*r, reserveHero)
				|| (realm == CultivationLogic::heroRealm(*r, reserveHero) && hero->cultivation.progress > reserveHero->cultivation.progress))
				reserveHero = hero;
		}
		const CGTownInstance * reserveTown = reserveHero ? CultivationLogic::heroSectTown(reserveHero) : nullptr;
		for(const auto * town : ps->getTowns())
			if(!reserveTown && CultivationLogic::isCultivationTown(town))
				reserveTown = town;
		if(reserveHero && reserveTown)
		{
			reserve = CultivationLogic::breakthroughCost(reserveHero, reserveTown);
			logGlobal->info("Cultivation: AI %s day %d reserves %s for %s breakthrough (realm %d, progress %d)", player.toString(),
				gameHandler->gameInfo().getCalendar().getCurrentDay(), reserve.toString(), reserveHero->getNameTextID(),
				CultivationLogic::heroRealm(*r, reserveHero), reserveHero->cultivation.progress);
		}
	}
	auto spendable = [&]()
	{
		ResourceSet available = gameHandler->gameInfo().getPlayerState(player, false)->resources - reserve;
		available.positive();
		return available;
	};

	// 研究：先研究本宗英雄的流派，其次已经起步的流派
	std::vector<int> priorities;
	for(const auto * hero : ps->getHeroes())
	{
		int school = CultivationLogic::heroSchool(*r, hero);
		if(school > 0 && !vstd::contains(priorities, school))
			priorities.push_back(school);
	}
	for(const auto & s : r->schools)
		if(s.index > 0 && ps->cultivation.researchedRealm(s.index) > 0 && !vstd::contains(priorities, s.index))
			priorities.push_back(s.index);

	for(const auto * town : ps->getTowns())
	{
		if(!CultivationLogic::isCultivationTown(town) || CultivationLogic::libraryLevel(town) <= 0)
			continue;
		for(int school : priorities)
		{
			if(CultivationLogic::canStartResearch(town, school, spendable()) == CultivationLogic::EResearchCheck::OK)
			{
				startResearch(town, school);
				break;
			}
		}
	}

	int preferredSchool = priorities.empty() ? 1 : priorities.front();

	// 建造：Nullkiller2 不认识修炼院的价值；研究进度领先修炼院等级时，先把修炼院升上去（占当天的建造次数）
	int researchedMax = 0;
	for(const auto & s : r->schools)
		if(s.index > 0)
			researchedMax = std::max(researchedMax, ps->cultivation.researchedRealm(s.index));
	for(const auto * town : ps->getTowns())
	{
		if(!CultivationLogic::isCultivationTown(town))
			continue;
		int level = CultivationLogic::trainingHallLevel(town);
		if(level >= researchedMax || level >= static_cast<int>(r->trainingHall.size()))
			continue;
		BuildingID next = r->trainingHall[level];
		if(gameHandler->gameState().canBuildStructure(town, next) == EBuildingState::ALLOWED
			&& (spendable() * 6 / 10).canAfford(town->getBuildingCost(next)))
		{
			logGlobal->info("Cultivation: AI %s builds training hall level %d in town %d", player.toString(), level + 1, town->id.getNum());
			gameHandler->buildStructure(town->id, next);
		}
	}

	// 培养：城里境界最低、人数最多的部队练一个阶段；最多花掉当前资源的六成
	for(const auto * town : ps->getTowns())
	{
		if(!CultivationLogic::isCultivationTown(town) || CultivationLogic::trainingHallLevel(town) <= 0)
			continue;
		const CArmedInstance * army = town->getUpperArmy();
		for(int attempt = 0; attempt < 3; ++attempt)
		{
			auto usage = CultivationLogic::trainingUsage(town);
			int freePeople = usage.maxPeople - usage.people;
			if(usage.queues >= usage.maxQueues || freePeople <= 0)
				break;

			SlotID bestSlot;
			CreatureID bestTarget;
			int bestRealm = 99;
			int bestCount = 0;
			for(const auto & [slot, stack] : army->Slots())
			{
				CreatureID from = stack->getId();
				auto info = CreatureCultivation::of(from);
				if(info.realm < 0 || info.spiritBeast)
					continue;
				CreatureID target;
				std::vector<CreatureID> nextOptions;
				for(const auto & candidate : CultivationLogic::trainingTargets(town, from))
					if(CreatureCultivation::of(candidate).realm == info.realm + 1)
						nextOptions.push_back(candidate);
				if(nextOptions.empty())
					continue;
				// 凡人练本宗主流派；炼气按城与境界轮换分支，免得全宗一条分支
				for(const auto & option : nextOptions)
				{
					auto o = CreatureCultivation::of(option);
					if(info.realm == 0 && o.school == preferredSchool)
						target = option;
					if(info.realm >= 1 && o.branch == 1 + (town->id.getNum() + info.realm) % 3)
						target = option;
				}
				if(target == CreatureID::NONE)
					target = nextOptions.front();
				if(info.realm < bestRealm || (info.realm == bestRealm && stack->getCount() > bestCount))
				{
					bestSlot = slot;
					bestTarget = target;
					bestRealm = info.realm;
					bestCount = stack->getCount();
				}
			}
			if(!bestSlot.validSlot())
				break;

			ResourceSet budget = spendable() * 6 / 10;
			ResourceSet unitCost = CultivationLogic::stageCost(town, bestTarget, 1);
			int count = std::min(bestCount, freePeople);
			if(army->stacksCount() == 1 && army->needsLastStack())
				count = std::min(count, bestCount - 1);
			count = affordableCount(budget, unitCost, count);
			if(count <= 0)
				break;
			if(!startTraining(town, army, bestSlot, count, bestTarget, false))
				break;
		}
	}
}

// ---- 英雄修为（2026-12-14，《英雄技能体系 v0.1》5.2） ----

bool CultivationProcessor::heroCultivates(const CGHeroInstance * hero) const
{
	return CultivationLogic::heroCultivates(*rules(), hero);
}

/// 经验折修为（战斗、悟道碑、静修共用）：带上次折剩的经验，满 100 后多出来的作废（5.2 实现细则 2）。返回作废的经验
static TExpType applyCultivationExperience(const CultivationRules & r, int perPoint, HeroCultivationState & state, TExpType experience)
{
	if(state.inSeclusion() || state.progress >= r.heroMaxProgress)
		return experience;
	const int before = state.progress;
	const TExpType pool = state.expRemainder + experience;
	const TExpType points = pool / perPoint;
	TExpType wasted = 0;
	state.progress = static_cast<int32_t>(std::min<TExpType>(r.heroMaxProgress, state.progress + points));
	state.expRemainder = pool % perPoint;
	if(state.progress >= r.heroMaxProgress)
	{
		wasted = pool - static_cast<TExpType>(state.progress - before) * perPoint;
		state.expRemainder = 0;
	}
	return wasted;
}

void CultivationProcessor::grantCultivation(const CGHeroInstance * hero, TExpType experience)
{
	auto r = rules();
	if(!heroCultivates(hero) || experience <= 0)
		return;
	HeroCultivationState state = hero->cultivation;
	const int realm = CultivationLogic::heroRealm(*r, hero);
	const int perPoint = CultivationLogic::heroExpPerPoint(*r, realm);
	const int before = state.progress;
	if(state.inSeclusion() || state.progress >= r->heroMaxProgress)
	{
		logGlobal->info("Cultivation hero: %s gains %d exp -> +0 progress (%d/%d), realm %d, per point %d, remainder %d, wasted %d",
			hero->getNameTextID(), experience, state.progress, r->heroMaxProgress, realm, perPoint, state.expRemainder, experience);
		return;
	}
	const TExpType wasted = applyCultivationExperience(*r, perPoint, state, experience);
	logGlobal->info("Cultivation hero: %s gains %d exp -> +%d progress (%d/%d), realm %d, per point %d, remainder %d, wasted %d",
		hero->getNameTextID(), experience, state.progress - before, state.progress, r->heroMaxProgress, realm, perPoint, state.expRemainder, wasted);
	sendHero(hero, state);
}

namespace
{
/// 成长妖兽群的分区。
/// 正式地图模板（2026-12-14）：随机图在中立区放了刷新点物件 growthSpawnPoint（子类型 zoneN = 模板区 id），按它分区、只在刷新点上刷（markerMode）。
/// 没有刷新点时（测试模板“修仙骨架 2-4 人”、旧地图）用运行期近似：
/// 把“相邻两家主城之间的地带”当中立区：每家主城取最近的两家为邻居，邻居对就是一个区；
/// 某格最近的两座主城正好是一对邻居、离两边的距离差不超过两城距离的 30%、离最近主城也不少于两城距离的 30%，就算这个区
struct GrowthZones
{
	std::vector<int3> homes;
	std::vector<std::pair<int, int>> pairs;
	bool markerMode = false;
	std::vector<int> markerZoneIds; ///< 第 i 个区对应的模板区 id
	std::vector<std::vector<int3>> markers; ///< 每个区的刷新点

	static bool isMarker(const CGObjectInstance * object)
	{
		if(!object)
			return false;
		std::string key = LIBRARY->objtypeh->getJsonKey(object->ID);
		const auto colon = key.rfind(':');
		if(colon != std::string::npos)
			key = key.substr(colon + 1);
		return key == "growthSpawnPoint";
	}

	explicit GrowthZones(const CMap & map)
	{
		for(const auto & object : map.objects)
		{
			if(!isMarker(object.get()))
				continue;
			const std::string sub = object->getObjectHandler()->getSubTypeName();
			int zoneId = -1;
			if(sub.size() > 4 && sub.compare(0, 4, "zone") == 0)
				zoneId = std::atoi(sub.c_str() + 4);
			auto it = std::find(markerZoneIds.begin(), markerZoneIds.end(), zoneId);
			if(it == markerZoneIds.end())
			{
				markerZoneIds.push_back(zoneId);
				markers.emplace_back();
				it = std::prev(markerZoneIds.end());
			}
			markers[it - markerZoneIds.begin()].push_back(object->visitablePos());
		}
		markerMode = !markers.empty();
		for(const auto & player : map.players)
			if(player.hasMainTown && player.posOfMainTown.isValid())
				homes.push_back(player.posOfMainTown);
		if(markerMode)
			return;
		for(int a = 0; a < static_cast<int>(homes.size()); ++a)
		{
			std::vector<std::pair<double, int>> others;
			for(int b = 0; b < static_cast<int>(homes.size()); ++b)
				if(b != a)
					others.emplace_back(homes[a].dist2d(homes[b]), b);
			std::sort(others.begin(), others.end());
			for(size_t i = 0; i < others.size() && i < 2; ++i)
			{
				auto pair = std::minmax(a, others[i].second);
				if(!vstd::contains(pairs, std::make_pair(pair.first, pair.second)))
					pairs.emplace_back(pair.first, pair.second);
			}
		}
	}

	int count() const
	{
		return markerMode ? static_cast<int>(markers.size()) : static_cast<int>(pairs.size());
	}

	std::string label(int zone) const
	{
		if(markerMode)
			return "template zone " + std::to_string(markerZoneIds[zone]) + ", markers " + std::to_string(markers[zone].size());
		return std::to_string(pairs[zone].first) + "-" + std::to_string(pairs[zone].second);
	}

	int zoneOf(const int3 & pos) const
	{
		if(markerMode)
		{
			// 成长群刷在刷新点上，取最近刷新点所在的区
			int best = -1;
			double bestDist = 0;
			for(int zone = 0; zone < static_cast<int>(markers.size()); ++zone)
				for(const auto & m : markers[zone])
				{
					if(m.z != pos.z)
						continue;
					const double d = pos.dist2d(m);
					if(best < 0 || d < bestDist)
					{
						best = zone;
						bestDist = d;
					}
				}
			return best;
		}
		if(homes.size() < 2)
			return -1;
		int first = -1;
		int second = -1;
		for(int i = 0; i < static_cast<int>(homes.size()); ++i)
		{
			if(homes[i].z != pos.z)
				continue;
			const double d = pos.dist2d(homes[i]);
			if(first < 0 || d < pos.dist2d(homes[first]))
			{
				second = first;
				first = i;
			}
			else if(second < 0 || d < pos.dist2d(homes[second]))
				second = i;
		}
		if(first < 0 || second < 0)
			return -1;
		auto key = std::minmax(first, second);
		auto it = std::find(pairs.begin(), pairs.end(), std::make_pair(key.first, key.second));
		if(it == pairs.end())
			return -1;
		const double span = homes[first].dist2d(homes[second]);
		const double near = pos.dist2d(homes[first]);
		const double far = pos.dist2d(homes[second]);
		if(far - near > span * 0.3 || near < span * 0.3)
			return -1;
		return static_cast<int>(it - pairs.begin());
	}
};
}

void CultivationProcessor::spawnGrowthGroups()
{
	auto r = rules();
	const auto & growth = r->wildGrowth;
	const int day = gameHandler->gameInfo().getCalendar().getCurrentDay();
	if(!growth.spawnDay(day))
		return;
	const CMap & map = gameHandler->gameState().getMap();
	const GrowthZones zones(map);
	if(zones.count() == 0)
	{
		logGlobal->warn("Cultivation growth: day %d, no neutral zones (main towns %d)", day, static_cast<int>(zones.homes.size()));
		return;
	}

	std::set<CreatureID> growthCreatures;
	for(const auto & versions : growth.species)
		growthCreatures.insert(versions.begin(), versions.end());

	// 现有的群：认领地图上成长妖兽版本的怪物（读档后的群按今天补记刷出日）
	std::vector<const CGCreature *> monsters;
	std::map<ObjectInstanceID, int> live;
	for(const auto * monster : map.getObjects<CGCreature>())
	{
		monsters.push_back(monster);
		if(!growthCreatures.count(monster->getCreatureID()))
			continue;
		auto it = growthGroupDays.find(monster->id);
		live[monster->id] = it == growthGroupDays.end() ? day : it->second;
	}
	growthGroupDays = live;

	// 1. 移除已存在 ≥ maxAge 回合的群
	std::vector<int> removed(zones.count(), 0);
	for(const auto & [id, spawned] : live)
	{
		if(day - spawned < growth.maxAge)
			continue;
		const auto * monster = dynamic_cast<const CGCreature *>(gameHandler->gameInfo().getObj(id, false));
		if(!monster)
			continue;
		const int zone = zones.zoneOf(monster->visitablePos());
		logGlobal->info("Cultivation growth: day %d zone %d remove %s x%d at %s, spawned day %d", day, zone,
			monster->getCreatureID().toCreature()->getJsonKey(), monster->getStackCount(SlotID(0)), monster->visitablePos().toString(), spawned);
		if(zone >= 0)
			removed[zone]++;
		gameHandler->removeObject(monster, PlayerColor::NEUTRAL);
		growthGroupDays.erase(id);
	}

	// 2. 候选格：可通行空地、不在路上、周围 8 格都是空地且没有怪物看守，离城址 / 矿 / 物件入口 / 传送门等固定物件 ≥ objectDistance，
	//    离其他怪物 ≥ 3 格（不和守军的看守范围重叠），离其他成长妖兽群 ≥ spacing
	std::vector<int3> fixedObjects;
	for(const auto & object : map.objects)
		if(object && object->isVisitable() && !object->isRemovable() && object->ID != Obj::HERO)
			fixedObjects.push_back(object->visitablePos());
	std::vector<int3> groupPositions;
	std::vector<int3> otherMonsters;
	for(const auto * monster : monsters)
	{
		if(!gameHandler->gameInfo().getObj(monster->id, false))
			continue;
		if(growthGroupDays.count(monster->id))
			groupPositions.push_back(monster->visitablePos());
		else
			otherMonsters.push_back(monster->visitablePos());
	}
	auto openTile = [&](const int3 & pos)
	{
		if(!map.isInTheMap(pos))
			return false;
		const TerrainTile & tile = map.getTile(pos);
		return tile.isLand() && tile.getTerrain()->isPassable() && !tile.blocked() && !tile.visitable()
			&& !gameHandler->gameInfo().guardingCreaturePosition(pos).isValid();
	};
	auto farFrom = [](const int3 & pos, const std::vector<int3> & points, int distance)
	{
		for(const auto & p : points)
			if(p.z == pos.z && pos.dist2d(p) < distance)
				return false;
		return true;
	};
	// 测试图（随机图模板）物件很密，严格条件下几乎没有格子；严格格用完后退一档：离固定物件 ≥ fallbackObjectDistance、不要求周围 8 格全空
	std::vector<std::vector<int3>> strict(zones.count());
	std::vector<std::vector<int3>> relaxed(zones.count());
	// 各区逐条筛掉的格数（跑局看候选格够不够）：区内格、空地不在路上且离其他怪物够远、离固定物件 ≥ 退一档距离、严格（周围 8 格空且离固定物件够远）
	std::vector<std::array<int, 4>> filterCounts(zones.count(), {0, 0, 0, 0});
	if(zones.markerMode)
	{
		// 正式地图：只用刷新点。刷新点本身空着、没被守军看着才算（严格格）；没有退一档
		for(int zone = 0; zone < zones.count(); ++zone)
			for(const auto & pos : zones.markers[zone])
			{
				auto & counts = filterCounts[zone];
				counts[0]++;
				if(!openTile(pos))
					continue;
				counts[1]++;
				counts[2]++;
				counts[3]++;
				strict[zone].push_back(pos);
			}
	}
	else for(int z = 0; z < map.levels(); ++z)
		for(int x = 1; x < map.width - 1; ++x)
			for(int y = 1; y < map.height - 1; ++y)
			{
				const int3 pos(x, y, z);
				const int zone = zones.zoneOf(pos);
				if(zone < 0)
					continue;
				auto & counts = filterCounts[zone];
				counts[0]++;
				if(map.getTile(pos).hasRoad() || !openTile(pos) || !farFrom(pos, otherMonsters, 3))
					continue;
				counts[1]++;
				if(!farFrom(pos, fixedObjects, growth.fallbackObjectDistance))
					continue;
				counts[2]++;
				bool open = farFrom(pos, fixedObjects, growth.objectDistance);
				for(int dx = -1; dx <= 1 && open; ++dx)
					for(int dy = -1; dy <= 1 && open; ++dy)
						open = openTile(pos + int3(dx, dy, 0));
				if(open)
				{
					counts[3]++;
					strict[zone].push_back(pos);
				}
				else
					relaxed[zone].push_back(pos);
			}

	// 3. 各区补刷：min(每次群数, 上限 − 现存)
	auto & rand = gameHandler->getRandomGenerator();
	const auto * band = growth.bandFor(day);
	for(int zone = 0; zone < zones.count(); ++zone)
	{
		int alive = 0;
		for(const auto & pos : groupPositions)
			if(zones.zoneOf(pos) == zone)
				alive++;
		const int wanted = std::max(0, std::min(growth.groupsPerSpawn, growth.zoneCap - alive));
		RandomGeneratorUtil::randomShuffle(strict[zone], rand);
		RandomGeneratorUtil::randomShuffle(relaxed[zone], rand);
		std::vector<int3> tiles = strict[zone];
		tiles.insert(tiles.end(), relaxed[zone].begin(), relaxed[zone].end());
		int spawned = 0;
		int spawnedRelaxed = 0;
		for(size_t index = 0; index < tiles.size(); ++index)
		{
			const int3 pos = tiles[index];
			if(spawned >= wanted || !band || band->realms.empty())
				break;
			if(!farFrom(pos, groupPositions, growth.spacing))
				continue;
			int total = 0;
			for(const auto & [realm, weight] : band->realms)
				total += weight;
			int roll = rand.nextInt(0, std::max(0, total - 1));
			int realm = band->realms.front().first;
			for(const auto & [rr, weight] : band->realms)
			{
				if(roll < weight)
				{
					realm = rr;
					break;
				}
				roll -= weight;
			}
			const auto & versions = growth.species[rand.nextInt(0, static_cast<int>(growth.species.size()) - 1)];
			if(realm < 1 || realm > static_cast<int>(versions.size()))
				continue;
			const CreatureID creature = versions[realm - 1];
			const CCreature * type = creature.toCreature();
			const double standardHp = realm < static_cast<int>(r->realmStandard.size()) ? r->realmStandard[realm].hp : 0;
			int units = type->getMaxHealth() > 0 ? static_cast<int>(std::lround(growth.hpMultiplier * standardHp / type->getMaxHealth())) : growth.minUnits;
			units = std::clamp(units + rand.nextInt(-1, 1), growth.minUnits, growth.maxUnits);

			auto object = gameHandler->createNewObject(pos, Obj::MONSTER, creature);
			auto monster = std::dynamic_pointer_cast<CGCreature>(object);
			if(!monster)
				continue;
			// 桀骜：不逃、不投靠（驯灵引擎还没有）；不随周增长；奖励只有金钱
			monster->neverFlees = true;
			monster->notGrowingTeam = true;
			monster->joiningPercentage = 0;
			monster->initialCharacter = CGCreature::Character::SAVAGE;
			monster->gainedArtifact = ArtifactID::NONE;
			// 陨铁不放在妖兽身上：打赢时按击败方本局已拿的量另发（有上限，见 onWildVictory）
			monster->resources[EGameResID::GOLD] = growth.goldFor(realm);
			monster->addToSlot(SlotID(0), std::make_unique<CStackInstance>(&gameHandler->gameInfo(), creature, units));
			gameHandler->newObject(object, PlayerColor::NEUTRAL);
			growthGroupDays[monster->id] = day;
			groupPositions.push_back(pos);
			spawned++;
			const bool isRelaxed = index >= strict[zone].size();
			spawnedRelaxed += isRelaxed ? 1 : 0;
			logGlobal->info("Cultivation growth: day %d zone %d spawn %s x%d realm %d at %s, gold %d, yuntie %d%s%s", day, zone,
				type->getJsonKey(), units, realm, pos.toString(), growth.goldFor(realm), growth.yuntieFor(realm), isRelaxed ? ", relaxed" : "",
				zones.markerMode ? ", marker" : "");
		}
		const auto & counts = filterCounts[zone];
		logGlobal->info("Cultivation growth: day %d zone %d (%s) alive %d removed %d spawned %d (relaxed %d), candidates strict %d relaxed %d (zone tiles %d, free %d)",
			day, zone, zones.label(zone), alive, removed[zone], spawned, spawnedRelaxed,
			counts[3], counts[2] - counts[3], counts[0], counts[1]);
	}
}

void CultivationProcessor::onWildVictory(const CGHeroInstance * hero, const CArmedInstance * monster)
{
	if(!hero || !monster || !CultivationLogic::isGrowthGroup(monster))
		return;
	auto r = rules();
	const PlayerColor player = hero->getOwner();
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	if(!ps)
		return;
	const int realm = CultivationLogic::growthGroupRealm(monster);
	const int drop = r->wildGrowth.yuntieFor(realm);
	if(drop <= 0)
		return;
	const int amount = CultivationLogic::growthYuntieReward(gameHandler->gameInfo(), player, monster);
	SectCultivationState state = ps->cultivation;
	if(amount > 0)
	{
		ResourceSet reward;
		reward[r->wildGrowth.yuntieResource] = amount;
		gameHandler->giveResources(player, reward);
		state.growthYuntie += amount;
		sendSect(player, state);
	}
	logGlobal->info("Cultivation growth yuntie: player %d hero %s day %d, realm %d, +%d (drop %d, total %d/%d)", player.getNum(), hero->getNameTextID(),
		gameHandler->gameInfo().getCalendar().getCurrentDay(), realm, amount, drop, state.growthYuntie, r->wildGrowth.yuntieCap);
}

void CultivationProcessor::onHeroDismissed(const CGHeroInstance * hero)
{
	if(!hero || !hero->cultivation.inSeclusion())
		return;
	HeroCultivationState state = hero->cultivation;
	logGlobal->info("Cultivation hero: %s seclusion forfeited (dismissed), progress %d", hero->getNameTextID(), state.progress);
	state.seclusionTurnsLeft = 0;
	state.seclusionTurns = 0;
	state.seclusionTown = ObjectInstanceID();
	sendHero(hero, state);
}

void CultivationProcessor::onHeroMoved(const CGHeroInstance * hero)
{
	if(!hero || !hero->cultivation.quietTown.hasValue())
		return;
	HeroCultivationState state = hero->cultivation;
	state.quietTown = ObjectInstanceID();
	sendHero(hero, state);
}

bool CultivationProcessor::startSeclusion(const CGHeroInstance * hero, const CGTownInstance * town)
{
	auto r = rules();
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(hero->getOwner(), false);
	if(!ps || CultivationLogic::canStartSeclusion(hero, town, ps->resources) != CultivationLogic::ESeclusionCheck::OK)
		return false;
	const ResourceSet cost = CultivationLogic::breakthroughCost(hero, town);
	const int turns = CultivationLogic::breakthroughTurns(*r, hero);
	const int realm = CultivationLogic::heroRealm(*r, hero);
	gameHandler->giveResources(hero->getOwner(), -cost);
	HeroCultivationState state = hero->cultivation;
	state.seclusionTurnsLeft = turns;
	state.seclusionTurns = turns;
	state.seclusionTown = town->id;
	state.quietTown = ObjectInstanceID();
	logGlobal->info("Cultivation hero: %s starts seclusion in %s for %d turns, realm %d -> %d, paid %s, day %d, owner %d, nearest enemy hero %d",
		hero->getNameTextID(), town->getNameTextID(), turns, realm, realm + 1, cost.toString(), gameHandler->gameInfo().getCalendar().getCurrentDay(),
		hero->getOwner().getNum(), CultivationLogic::nearestEnemyHeroDistance(gameHandler->gameInfo(), town));
	sendHero(hero, state);
	{ SetMovePoints smp(hero->id, 0); gameHandler->sendAndApply(smp); }
	return true;
}

void CultivationProcessor::advanceHeroes(PlayerColor player)
{
	auto r = rules();
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	if(!ps)
		return;
	for(const CGHeroInstance * hero : ps->getHeroes())
	{
		if(!heroCultivates(hero))
			continue;
		const CGTownInstance * sectTown = CultivationLogic::heroSectTown(hero);
		HeroCultivationState state = hero->cultivation;
		bool changed = false;

		if(state.inSeclusion())
		{
			state.seclusionTurnsLeft -= 1;
			changed = true;
			if(state.seclusionTurnsLeft <= 0)
			{
				state.seclusionTurnsLeft = 0;
				sendHero(hero, state);
				breakthrough(hero);
				state = hero->cultivation;
				changed = false;
			}
			else
			{
				logGlobal->info("Cultivation hero: %s seclusion %d turns left", hero->getNameTextID(), state.seclusionTurnsLeft);
				{ SetMovePoints smp(hero->id, 0); gameHandler->sendAndApply(smp); }
			}
		}
		else if(state.quietTown.hasValue() && sectTown && sectTown->id == state.quietTown && (r->heroQuietExp > 0 || r->heroQuietGain > 0))
		{
			// 静修：上一回合开始时就在这座本宗城镇，整回合没有移动（5.2）。
			// 按经验给（heroQuietExp，境界节奏方案 Q1）时和战斗经验同样折算：带余数，满 100 作废
			const int before = state.progress;
			const int realm = CultivationLogic::heroRealm(*r, hero);
			const int perPoint = CultivationLogic::heroExpPerPoint(*r, realm);
			TExpType wasted = 0;
			if(r->heroQuietExp > 0)
				wasted = applyCultivationExperience(*r, perPoint, state, r->heroQuietExp);
			else
				state.progress = std::min(r->heroMaxProgress, state.progress + r->heroQuietGain);
			if(state.progress != before || wasted > 0)
			{
				logGlobal->info("Cultivation hero: %s quiet +%d progress (%d/%d), exp %d, realm %d, per point %d, remainder %d, wasted %d", hero->getNameTextID(),
					state.progress - before, state.progress, r->heroMaxProgress, r->heroQuietExp, realm, perPoint, state.expRemainder, static_cast<int>(wasted));
				changed = true;
			}
		}

		const ObjectInstanceID quiet = (sectTown && !state.inSeclusion()) ? sectTown->id : ObjectInstanceID();
		if(state.quietTown != quiet)
		{
			state.quietTown = quiet;
			changed = true;
		}
		if(changed)
			sendHero(hero, state);

		// 修为已满、还能突破时记下这家现在付不付得起闭关费用、缺什么（跑局统计“满修为缺材料”，境界节奏方案）
		std::string afford;
		if(!hero->cultivation.inSeclusion() && hero->cultivation.progress >= r->heroMaxProgress
			&& CultivationLogic::heroRealm(*r, hero) + 1 < std::min<int>(r->realmCount(), r->heroBreakthrough.size()))
		{
			const PlayerState * owner = gameHandler->gameInfo().getPlayerState(hero->getOwner(), false);
			for(const auto * town : owner ? owner->getTowns() : std::vector<const CGTownInstance *>())
			{
				if(!CultivationLogic::isCultivationTown(town))
					continue;
				ResourceSet missing = CultivationLogic::breakthroughCost(hero, town) - owner->resources;
				missing.positive();
				afford = missing.empty() ? " afford 1" : " afford 0 missing " + missing.toString();
				break;
			}
		}
		logGlobal->info("Cultivation hero: %s day %d realm %d progress %d/%d mana %d/%d sectTown %d seclusion %d stats %d/%d/%d/%d owner %d%s",
			hero->getNameTextID(), gameHandler->gameInfo().getCalendar().getCurrentDay(), CultivationLogic::heroRealm(*r, hero), hero->cultivation.progress, r->heroMaxProgress,
			hero->mana, hero->manaLimit(), sectTown ? 1 : 0, hero->cultivation.seclusionTurnsLeft,
			// 四维记英雄自身的（不含法宝等临时来源）：法宝当天捡到 / 交出时，突破核对不会被它干扰（P4）
			hero->getBasePrimarySkillValue(PrimarySkill::ATTACK), hero->getBasePrimarySkillValue(PrimarySkill::DEFENSE),
			hero->getBasePrimarySkillValue(PrimarySkill::SPELL_POWER), hero->getBasePrimarySkillValue(PrimarySkill::KNOWLEDGE), hero->getOwner().getNum(), afford);
	}
}

void CultivationProcessor::breakthrough(const CGHeroInstance * hero)
{
	auto r = rules();
	const int points = r->breakthroughPoints(hero->getHeroTypeID());
	std::array<int32_t, 4> rolled = {};
	for(int i = 0; i < points; ++i)
		rolled[gameHandler->randomizer->rollPrimarySkillForLevelup(hero).getNum()] += 1;
	for(int g = 0; g < 4; ++g)
		if(rolled[g] != 0)
			gameHandler->changePrimSkill(hero, PrimarySkill(g), rolled[g], ChangeValueMode::RELATIVE);

	HeroCultivationState state = hero->cultivation;
	state.progress = 0;
	state.expRemainder = 0;
	state.seclusionTurnsLeft = 0;
	state.seclusionTurns = 0;
	state.seclusionTown = ObjectInstanceID();
	state.lastPoints = rolled;
	const int newLevel = static_cast<int>(hero->level) + r->heroLevelsPerRealm;
	sendHero(hero, state, newLevel);
	const int realm = CultivationLogic::heroRealm(*r, hero);
	logGlobal->info("Cultivation hero: %s breakthrough to realm %d, day %d, points %d/%d/%d/%d, stats %d/%d/%d/%d",
		hero->getNameTextID(), realm, gameHandler->gameInfo().getCalendar().getCurrentDay(), rolled[0], rolled[1], rolled[2], rolled[3],
		hero->getBasePrimarySkillValue(PrimarySkill::ATTACK), hero->getBasePrimarySkillValue(PrimarySkill::DEFENSE),
		hero->getBasePrimarySkillValue(PrimarySkill::SPELL_POWER), hero->getBasePrimarySkillValue(PrimarySkill::KNOWLEDGE));

	// 突破自动学会新境界的功法（《英雄技能体系》第三节、E6）
	std::vector<SecondarySkill> learned;
	for(const auto & skill : CultivationLogic::heroTechniques(*r, CultivationLogic::heroSchool(*r, hero), realm, realm))
	{
		if(hero->getSecSkillLevel(skill) > 0)
			continue;
		gameHandler->changeSecSkill(hero, skill, MasteryLevel::BASIC, ChangeValueMode::ABSOLUTE);
		learned.push_back(skill);
		logGlobal->info("Cultivation hero: %s learned technique %s (realm %d)", hero->getNameTextID(), skill.toSkill()->getJsonKey(), realm);
	}

	// %s突破%s！四维 +%d（%s）。领悟功法：%s。（9.4；没有新功法时省略后半句）
	static const std::array<std::string, 4> statNames = {"武力", "体魄", "神识", "灵蕴"};
	std::string detail;
	for(int g = 0; g < 4; ++g)
		if(rolled[g] != 0)
			detail += (detail.empty() ? "" : "、") + statNames[g] + " +" + std::to_string(rolled[g]);
	MetaString text;
	text.appendTextID(hero->getNameTextID());
	text.appendRawString("突破" + CultivationLogic::realmName(realm) + "！四维 +" + std::to_string(points) + "（" + detail + "）。");
	if(!learned.empty())
	{
		text.appendRawString("领悟功法：");
		for(size_t i = 0; i < learned.size(); ++i)
		{
			if(i > 0)
				text.appendRawString("、");
			text.appendTextID(learned[i].toSkill()->getNameTextID());
		}
		text.appendRawString("。");
	}
	notify(hero->getOwner(), text);
}

void CultivationProcessor::sendHero(const CGHeroInstance * hero, const HeroCultivationState & state, int level)
{
	SetHeroCultivation pack;
	pack.hero = hero->id;
	pack.state = state;
	pack.level = level;
	gameHandler->sendAndApply(pack);
}

void CultivationProcessor::sendTown(const CGTownInstance * town, const TownCultivationState & state)
{
	SetTownCultivation pack;
	pack.town = town->id;
	pack.state = state;
	gameHandler->sendAndApply(pack);
}

void CultivationProcessor::sendSect(PlayerColor player, const SectCultivationState & state)
{
	SetSectCultivation pack;
	pack.player = player;
	pack.state = state;
	gameHandler->sendAndApply(pack);
}

void CultivationProcessor::notify(PlayerColor player, const MetaString & text)
{
	const PlayerState * ps = gameHandler->gameInfo().getPlayerState(player, false);
	if(!ps || !ps->isHuman())
		return;
	InfoWindow iw;
	iw.player = player;
	iw.text = text;
	gameHandler->sendAndApply(iw);
}
