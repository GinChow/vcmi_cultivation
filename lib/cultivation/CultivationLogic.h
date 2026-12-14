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

#include "../texts/MetaString.h"
#include "CultivationRules.h"
#include "CultivationState.h"

VCMI_LIB_NAMESPACE_BEGIN

class IGameInfoCallback;
class CGTownInstance;
class CGHeroInstance;
class CCreature;
class CArmedInstance;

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
	/// 功法解锁表里 fromRealm..toRealm（含两端）各境界的功法（《英雄技能体系》第三节），按境界顺序
	static std::vector<SecondarySkill> heroTechniques(const CultivationRules & rules, int school, int fromRealm, int toRealm);
	static int maxHeroRealm(const IGameInfoCallback & cb, PlayerColor player);
	/// 本宗英雄能撑起的研究境界上限：要求英雄境界（research.realmHeroReq，没配时为境界 − heroRealmBonus）不超过英雄最高境界的最高一境（研究资格还要再和藏经阁取小）
	static int researchHeroCap(const IGameInfoCallback & cb, PlayerColor player);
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

	// ---- 英雄修为、闭关、肉身（2026-12-14，《英雄技能体系 v0.1》第五节） ----
	/// 肉身数值（【英雄】§二）：攻击、生命、防御、法力 P、灵力上限
	struct HeroBodyStats
	{
		int attack = 0;
		int hp = 0;
		int defense = 0;
		double power = 0;
		int mana = 0;
	};
	/// 按境界与四维（武力 / 体魄 / 神识 / 灵蕴）算肉身数值；单元测试直接用这个
	static HeroBodyStats heroBodyStats(const CultivationRules & rules, int realm, const std::array<int, 4> & stats, int school = 0);
	/// 英雄当前的肉身数值（四维含法器加成）
	static HeroBodyStats heroBodyStats(const CultivationRules & rules, const CGHeroInstance * hero);
	/// 这名英雄是否按修为规则成长（规则启用了英雄修为，且职业属于某个流派）
	static bool heroCultivates(const CultivationRules & rules, const CGHeroInstance * hero);
	/// 英雄所在的本宗城镇（来访或驻守、城属于英雄的主人、按修仙规则经营）；不在则为空
	static const CGTownInstance * heroSectTown(const CGHeroInstance * hero);
	/// 当前境界每点修为所需经验
	static int heroExpPerPoint(const CultivationRules & rules, int realm);
	/// S3：野外妖兽的这个单位还给不给该境界英雄经验（英雄境界 − 妖兽境界 ≥ wild.expRealmGap 时不给；不知道境界的照给）
	static bool wildUnitGivesExp(const CultivationRules & rules, int heroRealm, const CCreature * creature);
	/// 悟道碑对这名英雄无效（境界高于 heroes.learningStoneMaxRealm）：不给修为、不记次数
	static bool learningStoneBlocked(const CultivationRules & rules, const CGHeroInstance * hero);
	/// 打败这支野外妖兽能给这名英雄多少点修为（S3 作废的单位不算、不超过本境界剩下的修为；闭关中、修为已满为 0；不含学识加成）
	static int wildCultivationGain(const CultivationRules & rules, const CGHeroInstance * hero, const CArmedInstance * monster);
	/// 是不是成长妖兽群（兵种在规则表 wild.growth.species 里，S1）
	static bool isGrowthGroup(const CArmedInstance * monster);
	/// 成长妖兽群的境界（各单位境界的最高值）；不是成长群返回 -1
	static int growthGroupRealm(const CArmedInstance * monster);
	/// 这家打赢这群成长妖兽能拿到的陨铁（规则表该境界的掉落，扣掉本家已拿到的、不超过上限）
	static int growthYuntieReward(const IGameInfoCallback & cb, PlayerColor player, const CArmedInstance * monster);

	enum class ESeclusionCheck : int8_t
	{
		OK,
		NOT_CULTIVATOR,
		ALREADY_IN_SECLUSION,
		MAX_REALM,
		PROGRESS_NOT_FULL,
		NOT_IN_SECT_TOWN,
		NO_RESOURCES
	};
	/// 突破到下一境界的闭关费用（主资源按英雄流派换成具体资源）与回合
	static ResourceSet breakthroughCost(const CGHeroInstance * hero, const CGTownInstance * town);
	/// 离这座城最近的敌方英雄（同一层，按格的切比雪夫距离）；没有时 -1。闭关日志用，看电脑是不是在前线吃紧时闭关（P4）
	static int nearestEnemyHeroDistance(const IGameInfoCallback & cb, const CGTownInstance * town);
	/// 电脑玩家闭关前的前线检查（城被打就得出关，闭关费用作废）：AI_SECLUSION_ENEMY_DISTANCE 格内有敌方英雄、
	/// 且它的军队不弱于守城一方（闭关英雄的军队 + 城中驻军）的 AI_SECLUSION_ENEMY_STRENGTH_PERCENT% 时先不闭关，之后的回合再试。
	/// 只带几个兵的侦察英雄不算，免得前线附近的城长期闭不了关
	static constexpr int AI_SECLUSION_ENEMY_DISTANCE = 10;
	static constexpr int AI_SECLUSION_ENEMY_STRENGTH_PERCENT = 50;
	static bool aiSeclusionSafe(const IGameInfoCallback & cb, const CGTownInstance * town, const CGHeroInstance * hero);
	static int breakthroughTurns(const CultivationRules & rules, const CGHeroInstance * hero);
	static ESeclusionCheck canStartSeclusion(const CGHeroInstance * hero, const CGTownInstance * town, const ResourceSet & available);
	/// 招贤价格（灵石 + 英雄本流派主资源）；规则未启用英雄修为时为原版 2500 灵石
	/// 境界名（凡人 … 化神）
	static std::string realmName(int realm);
	/// 闭关确认框文字（《英雄技能体系 v0.1》9.4“开始闭关确认”）
	static MetaString seclusionOfferText(const CGHeroInstance * hero, const CGTownInstance * town);
	static ResourceSet heroRecruitCost(const IGameInfoCallback & cb, PlayerColor player, const CGHeroInstance * hero);
};

VCMI_LIB_NAMESPACE_END
