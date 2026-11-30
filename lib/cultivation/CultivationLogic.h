/*
 * CultivationLogic.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CultivationRules.h"
#include "CultivationState.h"

VCMI_LIB_NAMESPACE_BEGIN

class IGameInfoCallback;
class CGTownInstance;
class CGHeroInstance;
class CCreature;

/// 修仙宗门玩法的计算（2026-11-30，Claude）：只读游戏状态、不改状态，服务器、客户端和城镇对象共用。
/// 改状态的地方在服务器 CultivationProcessor，靠网络包 SetTownCultivation、SetSectCultivation 同步到客户端。
class DLL_LINKAGE CultivationLogic
{
public:
	using RulesPtr = std::shared_ptr<const CultivationRules>;

	static RulesPtr rules(const IGameInfoCallback & cb);
	/// 这座城是否按修仙规则经营（规则启用且阵营在 factions 里）
	static bool isCultivationTown(const CGTownInstance * town);

	// ---- 建筑 ----
	/// 一条建造线里已建成的最高等级，1 起；一级都没建为 0
	static int chainLevel(const CGTownInstance * town, const std::vector<BuildingID> & chain);
	static int trainingHallLevel(const CGTownInstance * town);
	static int libraryLevel(const CGTownInstance * town);
	static int spiritVaultLevel(const CGTownInstance * town);
	static int guestPeakLevel(const CGTownInstance * town);
	/// 已建特色建筑（至少 Lv1）对应的流派
	static std::set<int> specialSchools(const CGTownInstance * town);
	/// 本城某流派特色建筑等级（0–2）
	static int specialLevel(const CGTownInstance * town, int school);
	/// 特色建筑每城限 3 个流派：这座建筑能不能再建
	static bool specialBuildingAllowed(const CGTownInstance * town, const BuildingID & building);
	/// 建筑的实际造价：配置造价 + 本城灵脉稀有 + 法修观法台的所选五行
	static ResourceSet buildingCost(const CGTownInstance * town, const BuildingID & building, const ResourceSet & baseCost);
	/// 灵物库按本城灵脉产出的每回合资源
	static ResourceSet spiritVaultIncome(const CGTownInstance * town);

	// ---- 宗门与英雄 ----
	static const SectCultivationState * sect(const IGameInfoCallback & cb, PlayerColor player);
	static int heroSchool(const CultivationRules & rules, const CGHeroInstance * hero);
	/// 英雄境界：骨架按等级推，每 heroLevelsPerRealm 级一境，Lv1 为炼气，封顶化神
	static int heroRealm(const CultivationRules & rules, const CGHeroInstance * hero);
	static int maxHeroRealm(const IGameInfoCallback & cb, PlayerColor player);
	static int maxLibraryLevel(const IGameInfoCallback & cb, PlayerColor player);
	static int researchSlots(const IGameInfoCallback & cb, PlayerColor player);
	/// 流派主资源；法修用宗门所选五行，未选时用本城灵脉
	static GameResID mainResource(const CultivationRules & rules, int school, const SectCultivationState * sect, const CGTownInstance * town);

	// ---- 修炼院培养 ----
	struct TrainingUsage
	{
		int queues = 0;
		int people = 0;
		int maxQueues = 0;
		int maxPeople = 0;
	};

	enum class ETrainingCheck : int8_t
	{
		OK,
		NOT_CULTIVATION_TOWN,
		NO_TRAINING_HALL,
		NOT_REACHABLE, ///< 目标不在升级链上
		HALL_LEVEL_TOO_LOW,
		NOT_RESEARCHED,
		NO_FREE_QUEUE,
		NO_CAPACITY,
		NO_RESOURCES,
		BAD_COUNT
	};

	/// 从 from 出发、在这座城能练到的所有最终目标（受修炼院等级和研究进度限制）
	static std::vector<CreatureID> trainingTargets(const CGTownInstance * town, const CreatureID & from);
	/// 升级链上从 from 走向 target 的下一步兵种；走不到返回 NONE
	static CreatureID nextStep(const CreatureID & from, const CreatureID & target);
	/// 从 from 到 target 途经的每个兵种（不含 from，含 target）
	static std::vector<CreatureID> trainingPath(const CreatureID & from, const CreatureID & target);
	/// 培养到 next 这一阶段 count 人的费用（特色建筑 Lv2 灵石与主资源 −15%）
	static ResourceSet stageCost(const CGTownInstance * town, const CreatureID & next, int count);
	/// 培养到 next 这一阶段的回合数（修为 + 闭关；特色建筑 Lv1 −20%，灵脉相合再 −10%）
	static int stageTurns(const CGTownInstance * town, const CreatureID & next);
	static ResourceSet totalTrainingCost(const CGTownInstance * town, const CreatureID & from, const CreatureID & target, int count);
	static int totalTrainingTurns(const CGTownInstance * town, const CreatureID & from, const CreatureID & target);
	static TrainingUsage trainingUsage(const CGTownInstance * town);
	/// 开始一个新批次前的检查：第一阶段要有空队列、在修名额和资源
	static ETrainingCheck canStartTraining(const CGTownInstance * town, const CreatureID & from, const CreatureID & target, int count, const ResourceSet & available);

	// ---- 转修 ----
	static std::vector<CreatureID> transferTargets(const CGTownInstance * town, const CreatureID & from);
	static ResourceSet transferCost(const CGTownInstance * town, const CreatureID & target, int count);
	static int transferTurns(const CGTownInstance * town, const CreatureID & target);

	// ---- 分支切换 ----
	/// 同流派、同境界的其他分支
	static std::vector<CreatureID> branchAlternatives(const CreatureID & creature);

	// ---- 藏经阁研究 ----
	enum class EResearchCheck : int8_t
	{
		OK,
		NOT_CULTIVATION_TOWN,
		NO_LIBRARY,
		UNKNOWN_SCHOOL,
		ALL_RESEARCHED,
		LIBRARY_LEVEL_TOO_LOW,
		HERO_REALM_TOO_LOW,
		ALREADY_RESEARCHING,
		NO_FREE_SLOT,
		NO_RESOURCES
	};

	static ResourceSet researchCost(const CultivationRules & rules, int school, int realm, const SectCultivationState * sect, const CGTownInstance * town);
	static EResearchCheck canStartResearch(const CGTownInstance * town, int school, const ResourceSet & available);
	/// 立项每天的进度（万分比）
	static int researchDailyProgress(const IGameInfoCallback & cb, const CultivationResearch & project);

	// ---- 坊市 ----
	/// 每周期经坊市获得某资源的上限；-1 不限，0 不能交易
	static int marketCap(const CultivationRules & rules, int marketCount, const GameResID & resource);
};

VCMI_LIB_NAMESPACE_END
