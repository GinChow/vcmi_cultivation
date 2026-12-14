/*
 * SeclusionBehavior.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
// 2026-12-14 · Claude。修仙英雄回城闭关（《英雄技能体系 v0.1》5.2，引擎改造方案 P4）。
// 修为满了的英雄要回本宗城镇（自己的修仙城镇）才能闭关突破；Nullkiller2 原来不知道这件事，英雄满修为后在外面一待几十天。
// 这里给“走到城里并停下”的任务（StayAtTown），由 PriorityEvaluator 按突破的价值打分；英雄进城时服务器替电脑开始闭关
// （CGTownInstance::onHeroVisit），回合开始时站在城里的也会补上（CultivationProcessor::autoManage）。
#pragma once

#include "lib/GameLibrary.h"
#include "../Goals/CGoal.h"
#include "../AIUtility.h"

VCMI_LIB_NAMESPACE_BEGIN
class CGHeroInstance;
class CGTownInstance;
VCMI_LIB_NAMESPACE_END

namespace NK2AI
{
namespace Goals
{
	class SeclusionBehavior : public CGoal<SeclusionBehavior>
	{
	public:
		SeclusionBehavior()
			:CGoal(SECLUSION_BEHAVIOR)
		{
		}

		TGoalVec decompose(const Nullkiller * aiNk) const override;
		std::string toString() const override;

		bool operator==(const SeclusionBehavior & other) const override
		{
			return true;
		}

		/// 修为已满、还能往上突破、不在闭关中的英雄
		static bool readyForBreakthrough(const Nullkiller * aiNk, const CGHeroInstance * hero);
		/// 这名英雄在这座城闭关突破的费用（城不是本方修仙城镇时返回空）
		static std::optional<TResources> breakthroughCost(const Nullkiller * aiNk, const CGHeroInstance * hero, const CGTownInstance * town);
		/// 回合开始时为突破预留的资源：境界最高的一名待突破英雄的费用（一次只攒一份，免得把建设全停掉）
		static TResources reservation(const Nullkiller * aiNk);
		/// 修为达到 NEAR_FULL_PERCENT% 就开始为突破攒材料
		static constexpr int NEAR_FULL_PERCENT = 70;
		/// 突破材料的需求（加进 BuildAnalyzer 的“需要的资源”）：境界最高的修为已满或快满的英雄的闭关费用。
		/// 已满的那名英雄的费用已被 reservation 锁住（不算可用资源），这里只补上总量还缺的部分；快满的按全额
		static TResources breakthroughDemand(const Nullkiller * aiNk);
		/// 这座城下一回合内会被敌人打到（DangerHitMap）。待突破的英雄已经在城里时留下守城，等敌人走了服务器再让它闭关
		static bool townThreatened(const Nullkiller * aiNk, const CGTownInstance * town);
		/// 这名英雄回这座城闭关值得做：不在城里，或者在城里但城马上要被打（留下守城）
		static bool wantsToStay(const Nullkiller * aiNk, const CGHeroInstance * hero, const CGTownInstance * town);
	};
}
}
