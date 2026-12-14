/*
 * CultivationState.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../constants/EntityIdentifiers.h"

VCMI_LIB_NAMESPACE_BEGIN

/// 修炼院里的一个批次（2026-11-30，Claude）。部队开始培养时离开驻军或英雄部队，进入批次；到期后回到本城驻军。
/// 一个批次可以跨多个境界（直接指定最终目标），资源按阶段在每阶段开始时扣除；扣不到就暂停，暂停的批次不占队列和在修人数。
struct DLL_LINKAGE CultivationBatch
{
	enum class EKind : int8_t
	{
		TRAIN = 0, ///< 逐境培养
		TRANSFER = 1 ///< 转修：境界保留，换成另一流派同境界的兵种
	};

	EKind kind = EKind::TRAIN;
	CreatureID current; ///< 当前兵种（已完成的境界）
	CreatureID target; ///< 最终目标
	int32_t count = 0;
	bool stagePaid = false; ///< 当前阶段的费用是否已扣
	int32_t turnsLeft = 0; ///< 当前阶段剩余回合（已扣费时有效）
	int32_t stageTurns = 0; ///< 当前阶段总回合，用于显示进度

	bool active() const { return stagePaid; }

	template <typename Handler> void serialize(Handler & h)
	{
		h & kind;
		h & current;
		h & target;
		h & count;
		h & stagePaid;
		h & turnsLeft;
		h & stageTurns;
	}
};

/// 散修池的一项：本周期迎客峰里可以招的散修
struct DLL_LINKAGE CultivationMercenary
{
	CreatureID creature;
	int32_t count = 0;
	int32_t price = 0; ///< 每人灵石

	template <typename Handler> void serialize(Handler & h)
	{
		h & creature;
		h & count;
		h & price;
	}
};

/// 一座城的修仙状态
struct DLL_LINKAGE TownCultivationState
{
	int32_t vein = -1; ///< 灵脉五行序号（金木水火土 0–4），-1 表示尚未分配
	std::vector<CultivationBatch> batches;
	/// 已经练成、但驻军没有空位暂时放不回去的部队
	std::vector<std::pair<CreatureID, int32_t>> finished;
	std::vector<CultivationMercenary> mercenaries;

	template <typename Handler> void serialize(Handler & h)
	{
		h & vein;
		h & batches;
		h & finished;
		h & mercenaries;
	}
};

/// 藏经阁里一个进行中的研究
struct DLL_LINKAGE CultivationResearch
{
	int32_t school = 0;
	int32_t realm = 0; ///< 研究的目标境界
	ObjectInstanceID town; ///< 立项所在城（速度取这座城的藏经阁和驻城英雄）
	int32_t progress = 0; ///< 万分比，满 10000 完成

	template <typename Handler> void serialize(Handler & h)
	{
		h & school;
		h & realm;
		h & town;
		h & progress;
	}
};

/// 一名英雄的修仙状态（2026-12-14，Claude，《英雄技能体系 v0.1》5.2）。境界 = 英雄等级（规则表 heroLevelsPerRealm = 1）。
struct DLL_LINKAGE HeroCultivationState
{
	int32_t progress = 0; ///< 本境界修为 0–100
	int64_t expRemainder = 0; ///< 折算修为后剩下、不够 1 点的经验
	int32_t seclusionTurnsLeft = 0; ///< 闭关剩余回合；0 表示不在闭关
	int32_t seclusionTurns = 0; ///< 本次闭关总回合，显示进度用
	ObjectInstanceID seclusionTown; ///< 闭关所在城
	/// 静修：上一个回合开始时所在的本宗城镇；这期间英雄一移动就清空（见 CGameHandler::moveHero）
	ObjectInstanceID quietTown;
	/// 最近一次突破（或招入）加到各项四维的点数（武力 / 体魄 / 神识 / 灵蕴），洗髓池重新分配用
	std::array<int32_t, 4> lastPoints = {};

	bool inSeclusion() const { return seclusionTurnsLeft > 0; }

	template <typename Handler> void serialize(Handler & h)
	{
		h & progress;
		h & expRemainder;
		h & seclusionTurnsLeft;
		h & seclusionTurns;
		h & seclusionTown;
		h & quietTown;
		h & lastPoints;
	}
};

/// 一个宗门（玩家）的修仙状态
struct DLL_LINKAGE SectCultivationState
{
	/// 各流派已研究到的境界，下标 = 流派序号（0 不用）；0 表示一境都没研究
	std::vector<int32_t> researched;
	std::vector<CultivationResearch> projects;
	/// 法修所选五行序号，-1 表示还没选
	int32_t spellElement = -1;
	/// 本周期经坊市获得的各资源数量（每周期第 1 回合清零）
	std::map<GameResID, int32_t> marketAcquired;
	bool initialized = false;
	/// 整局从成长妖兽群拿到的陨铁（有上限，见规则表 wild.growth.yuntieCap）
	int32_t growthYuntie = 0;

	int32_t researchedRealm(int school) const
	{
		if(school <= 0 || school >= static_cast<int>(researched.size()))
			return 0;
		return researched[school];
	}

	template <typename Handler> void serialize(Handler & h)
	{
		h & researched;
		h & projects;
		h & spellElement;
		h & marketAcquired;
		h & initialized;
		if(h.hasFeature(Handler::Version::SECT_GROWTH_YUNTIE))
			h & growthYuntie;
	}
};

VCMI_LIB_NAMESPACE_END
