/*
 * CultivationRules.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../constants/EntityIdentifiers.h"
#include "../ResourceSet.h"

VCMI_LIB_NAMESPACE_BEGIN

class IGameSettings;
class JsonNode;
class CCreature;

/// 修仙宗门玩法的规则表（2026-11-30，Claude）。
/// 数据来源：游戏设置 cultivation.rules（cultivation-core 模组的 mod.json，由 tools/core_gen/gen.py 从设定数值表生成）。
/// 设定依据：《城镇经营与资源体系 v0.3》《流派分支 v0.1》；方案见 battle_hero3/documents/2026-11-30-流派分支与城镇经营-引擎改造方案.md。
/// 约定：
/// - 境界序号 0 凡人、1 炼气、2 筑基、3 金丹、4 元婴、5 化神；流派序号 1–6，0 表示无流派；分支序号 1–3。
/// - 费用里的 main 是“该流派主资源”，由调用方按流派（法修按宗门所选五行）换成具体资源。
/// - 灵石以外资源按 ×10 计量，规则表里的数字已经换算好，引擎不再乘。
/// 规则未启用（enabled 为假）时，所有调用方都必须保持原版行为。
class DLL_LINKAGE CultivationRules
{
public:
	struct School
	{
		int index = 0;
		std::string key;
		std::string name;
		/// 五行键（metal/wood/water/fire/earth）；法修为空，主资源在宗门首次研究时选定
		std::string element;
		std::vector<BuildingID> specialBuildings; ///< 特色建筑 Lv1、Lv2
		std::set<HeroClassID> heroClasses; ///< 属于本流派的英雄职业
		std::vector<std::string> branches;
	};

	/// 修炼院单个境界阶段：到达该境界需要的每人费用与回合
	struct Stage
	{
		ResourceSet cost; ///< 不含主资源
		int mainCost = 0; ///< 每人主资源
		int cultivateTurns = 0; ///< 修为积累回合
		int breakthroughTurns = 0; ///< 突破闭关回合
	};

	struct ResearchStage
	{
		ResourceSet cost;
		int mainCost = 0;
		double turns = 0; ///< 基础回合数
	};

	struct TransferStage
	{
		ResourceSet cost; ///< 每人灵石
		int mainCost = 0; ///< 每人新流派主资源
		int turns = 0;
	};

	struct Mercenary
	{
		int realm = 0;
		int price = 0; ///< 每人灵石
		int pool = 0; ///< 每周期池子人数
		int guestPeakLevel = 1; ///< 需要的迎客峰等级
	};

	struct MarketRate
	{
		int buyBasic = 0; ///< 买 1 单位基础资源的灵石
		int buyRare = 0;
		int sellBasic = 0; ///< 卖 1 单位基础资源得到的灵石
		int sellRare = 0;
		int rareSwap = 1; ///< 稀有互换：几单位换 1 单位
		int basicToRare = 1; ///< 基础换稀有：几单位换 1 单位
		int rareCap = 0; ///< 每周期每种稀有资源经坊市获得的上限
		int basicCap = 0; ///< 每周期每种基础资源买入的上限
	};

	bool enabled = false;
	std::string fingerprint;
	std::set<FactionID> factions;
	int resourceScale = 1;
	std::map<std::string, GameResID> elements; ///< 五行键 → 资源
	std::vector<std::string> elementOrder; ///< 五行键的固定顺序（灵脉序号 = 下标）
	std::vector<School> schools; ///< 下标 = 流派序号，[0] 为空
	int heroLevelsPerRealm = 5;
	/// 英雄（2026-12-01 用户试玩反馈）：英雄本人以“肉身”上场，肉身借 VCMI 指挥官实现（由模组的英雄职业 commander 指定兵种）
	bool hideBattleHeroes = false; ///< 战场两侧不画英雄形象
	bool heroBodyLevels = true; ///< 为假时肉身不走指挥官升级：不弹选技能窗口、不加每级属性
	std::vector<HeroTypeID> startingHeroes; ///< 具名宗主：随机开局英雄优先给人类玩家，电脑玩家尽量不抽到

	/// 英雄修为与突破（2026-12-14，《英雄技能体系 v0.1》第五、六节）。heroExpPerPoint 为空表示不启用（英雄保持原版经验与升级）
	struct HeroBreakthrough
	{
		ResourceSet cost; ///< 不含主资源
		int mainCost = 0; ///< 英雄本流派主资源
		int turns = 0; ///< 闭关回合
	};
	struct RealmStandard
	{
		double attack = 0;
		double hp = 0;
		double defense = 0;
	};
	struct HeroBodyFormula
	{
		double attackScale = 5;
		double attackPercent = 4;
		double hpScale = 8;
		double hpPercent = 5;
		double powerScale = 6;
		double powerPercent = 4;
		int defenseOffset = -10;
		/// 低境界补偿（《英雄技能体系》5.1）：流派编号 → 下标 = 境界，乘在攻击、生命、法力 P 三个基准上；
		/// 键 0 = 没单独配的流派共用；没配的流派、境界一律 1.0
		std::map<int, std::vector<double>> compensation;
		double compensationFor(int school, int realm) const
		{
			auto it = compensation.find(school);
			if(it == compensation.end())
				it = compensation.find(0);
			if(it == compensation.end() || realm < 0 || realm >= static_cast<int>(it->second.size()))
				return 1.0;
			return it->second[realm];
		}
	};
	std::vector<int> heroExpPerPoint; ///< 每点修为所需经验，下标 = 境界
	int heroMaxProgress = 100;
	int heroQuietGain = 0; ///< 静修：整回合留在本宗城镇，每回合给的修为点（quietExp 为 0 时用）
	int heroQuietExp = 0; ///< 静修按经验给：每回合这么多经验，按当前境界的每点经验折成修为（2026-12-14 境界节奏方案 Q1）；0 = 用 heroQuietGain
	int heroLevelRewardProgress = 25; ///< 原版“升一级”类奖励（知识之树等）每级折成多少修为
	/// 悟道碑（learningStone）只对这个境界及以下的英雄给修为；更高境界访问无效果、不记次数；-1 = 不限（2026-12-14 境界节奏方案第七节 P4：只给炼气、筑基）
	int heroLearningStoneMaxRealm = -1;
	std::vector<HeroBreakthrough> heroBreakthrough; ///< 突破到该境界的费用与闭关回合，下标 = 目标境界
	int heroRecruitRealm = 1;
	ResourceSet heroRecruitCost; ///< 招贤费用（不含主资源）
	int heroRecruitMain = 0;
	std::map<std::string, int> heroGradePoints; ///< 品阶 → 招入点数
	int heroBreakthroughPoints = 5;
	std::map<std::string, int> heroBreakthroughPointsByGrade;
	std::map<HeroTypeID, std::string> heroGrades;
	std::map<HeroTypeID, std::array<int, 4>> heroFixedStats; ///< 具名英雄的固定炼气四维
	int heroManaBase = 0; ///< 灵力上限 = base + perPoint × 灵蕴；perPoint 为 0 时保持原版
	int heroManaPerPoint = 0;
	std::vector<RealmStandard> realmStandard; ///< 下标 = 境界
	HeroBodyFormula heroBody;
	/// 功法解锁表（《英雄技能体系》第三节）：流派 → 境界 → 二级技能（功法）。招入给齐当前境界及以下，突破补上新境界
	std::map<int, std::map<int, std::vector<SecondarySkill>>> heroTechniques;

	bool heroCultivationEnabled() const { return enabled && !heroExpPerPoint.empty(); }
	/// 品阶；没写的返回空串
	std::string heroGrade(HeroTypeID hero) const;
	/// 招入时的四维点数（品阶点数；没有品阶按 0）
	int recruitPoints(HeroTypeID hero) const;
	/// 每次突破的四维点数
	int breakthroughPoints(HeroTypeID hero) const;
	ResourceSet startingResources;
	bool hasStartingResources = false;

	std::vector<BuildingID> trainingHall; ///< 修炼院 1–5 级
	std::vector<BuildingID> library; ///< 藏经阁 1–5 级
	std::vector<BuildingID> spiritVault; ///< 灵物库 1–2 级
	std::vector<BuildingID> guestPeak; ///< 迎客峰 1–2 级
	int specialLimit = 3; ///< 每城特色建筑流派数上限
	std::map<BuildingID, int> veinCost; ///< 建筑额外的本城灵脉稀有资源
	std::map<BuildingID, int> specialSchool; ///< 特色建筑 → 流派序号

	std::vector<int> spiritVaultPerTurn;
	bool recruitCarryOver = true;
	std::vector<int> fortGrowthPercent; ///< 护山大阵 1–3 阶的招收加成（百分比），作用于弟子院全部周产

	std::vector<Stage> stages; ///< 下标 = 境界
	std::vector<int> trainingQueues; ///< 修炼院 1–5 级的队列数
	std::vector<int> trainingCapacity; ///< 修炼院 1–5 级的在修人数
	int specialTurnPercent = 0;
	int veinTurnPercent = 0;
	int specialCostPercent = 0;
	bool roundNearest = true;
	int minStageTurns = 1;
	bool refundOnCancel = false;

	std::vector<ResearchStage> research; ///< 下标 = 境界（[0] 为空）
	std::vector<int> researchSpeedPercent; ///< 藏经阁 1–5 级
	std::vector<int> researchProjects; ///< 藏经阁 1–5 级
	int researchHeroBonusPercent = 0;
	int researchHeroRealmBonus = 0; ///< 研究资格 = min(本宗英雄最高境界 + 这个数, 藏经阁)（2026-12-14 境界节奏方案 R1 取 1）；realmHeroReq 有值时不用
	/// 研究各境界要求本宗英雄至少到的境界，下标 = 研究的境界，-1 = 没配、用 heroRealmBonus（规则表 research.realmHeroReq：{"spirit": "core", ...}；2026-12-14 用户拍板：研究化神只要金丹英雄，其余仍是低一境）
	std::vector<int> researchRealmHeroReq;
	/// 研究某境界要求的英雄境界
	int researchHeroRequirement(int realm) const
	{
		if(realm >= 0 && realm < static_cast<int>(researchRealmHeroReq.size()) && researchRealmHeroReq[realm] >= 0)
			return researchRealmHeroReq[realm];
		return realm - researchHeroRealmBonus;
	}

	std::vector<TransferStage> transfer; ///< 下标 = 境界（[0] 为空）
	std::vector<Mercenary> mercenaries;

	int awakeningLastDay = 0;
	int awakeningMultiplier = 1;

	/// 成长妖兽群（2026-12-14 境界节奏方案 S1，《大地图野外与奇遇》11.1）
	struct WildGrowth
	{
		struct Band
		{
			int fromDay = 0;
			std::vector<std::pair<int, int>> realms; ///< (境界, 权重)
		};
		int firstDay = 0;
		int interval = 7;
		int groupsPerSpawn = 0; ///< 0 = 不刷
		int zoneCap = 6;
		int maxAge = 14;
		int minUnits = 8;
		int maxUnits = 10;
		int hpMultiplier = 9;
		int objectDistance = 5;
		int fallbackObjectDistance = 2; ///< 严格候选格用完后退一档的距离
		int spacing = 6;
		std::vector<Band> realmTable;
		std::vector<int> gold; ///< 下标 = 境界
		std::vector<int> yuntie; ///< 打赢给的陨铁，下标 = 境界（《野外》11.1：只有元婴档掉，每群 10）
		int yuntieCap = 0; ///< 每家整局从成长妖兽群最多拿这么多陨铁；0 = 不限
		GameResID yuntieResource = GameResID::NONE;
		std::vector<std::vector<CreatureID>> species; ///< 每种的境界版本，下标 0 = 炼气
		/// 修为防刷的例外：打成长妖兽群时，比英雄低这么多个境界及以上的单位才不给经验（第七节 P3：2）；没配时同 wildExpRealmGap
		int expRealmGap = -1;

		bool enabled() const { return groupsPerSpawn > 0 && firstDay > 0 && !species.empty() && !realmTable.empty(); }
		/// 某天刷新用的境界档（fromDay 不超过该天的最后一档）；没有返回 nullptr
		const Band * bandFor(int day) const;
		/// 某天是不是刷新日
		bool spawnDay(int day) const { return enabled() && day >= firstDay && (day - firstDay) % std::max(1, interval) == 0; }
		int goldFor(int realm) const { return realm >= 0 && realm < static_cast<int>(gold.size()) ? gold[realm] : 0; }
		int yuntieFor(int realm) const { return realm >= 0 && realm < static_cast<int>(yuntie.size()) ? yuntie[realm] : 0; }
		/// 是不是成长妖兽群用的兵种（species 表里的境界版本）。2026-12-14 正式地图模板：守军另有一套带境界标记的兵种，不能再凭境界标记认成长群
		bool isGrowthCreature(const CreatureID & creature) const
		{
			for(const auto & versions : species)
				if(vstd::contains(versions, creature))
					return true;
			return false;
		}
	};
	/// 修为防刷（S3，2026-12-14 第七节 P3 收紧为 1）：打败比英雄低这么多个境界及以上的野外妖兽，该单位不给这名英雄经验；0 = 不限。
	/// 成长妖兽群用 wildGrowth.expRealmGap
	int wildExpRealmGap = 0;
	/// 某个野外妖兽单位用哪一个境界差：成长妖兽群的兵种用 wildGrowth.expRealmGap，其余（守军、游荡野怪等）用 wildExpRealmGap
	int wildExpRealmGapFor(const CreatureID & creature) const
	{
		if(wildGrowth.expRealmGap >= 0 && wildGrowth.isGrowthCreature(creature))
			return wildGrowth.expRealmGap;
		return wildExpRealmGap;
	}
	/// 不带境界标记的野外妖兽（占位妖兽）的境界（名录常见境界）
	std::map<CreatureID, int> wildCreatureRealm;
	WildGrowth wildGrowth;
	/// 野外妖兽的境界：带境界标记的看标记，否则查 wildCreatureRealm；都没有返回 -1
	int wildRealmOf(const CCreature * creature) const;

	std::vector<MarketRate> marketRates; ///< 下标 = 坊市数 − 1
	std::set<GameResID> noTrade;
	std::set<GameResID> basicResources;
	std::set<GameResID> rareResources;

	bool aiAutoManage = true; ///< 电脑玩家的培养、研究由服务器按简单规则托管

	CultivationRules() = default;
	explicit CultivationRules(const JsonNode & config);

	/// 取当前游戏设置里的规则表（按设置对象缓存，规则表带 fingerprint 校验）
	static std::shared_ptr<const CultivationRules> get(const IGameSettings & settings);

	bool appliesTo(FactionID faction) const;

	/// 境界数（含凡人）
	int realmCount() const { return static_cast<int>(stages.size()); }
	const School * school(int index) const;
	/// 某流派的主资源；法修传入宗门所选五行（未选为 NONE）
	GameResID schoolResource(int schoolIndex, int spellElement) const;
	GameResID elementResource(int elementIndex) const;
	int elementIndex(const std::string & key) const;
	/// 特色建筑的五行序号（灵脉相合判断用）；法修看宗门所选五行
	int schoolElement(int schoolIndex, int spellElement) const;
	int schoolOfHeroClass(HeroClassID heroClass) const;
	const MarketRate & marketRate(int marketCount) const;
};

/// 兵种在修仙规则下的身份，读自兵种的标签加成（CULTIVATION_SCHOOL、CULTIVATION_REALM、CULTIVATION_BRANCH、CULTIVATION_SPIRIT_BEAST）
struct DLL_LINKAGE CreatureCultivation
{
	int school = 0;
	int realm = -1; ///< -1 表示不是修仙兵种
	int branch = 0;
	bool spiritBeast = false;

	bool isCultivator() const { return realm >= 0 && !spiritBeast; }

	static CreatureCultivation of(const CCreature * creature);
	static CreatureCultivation of(const CreatureID & creature);
};

VCMI_LIB_NAMESPACE_END
