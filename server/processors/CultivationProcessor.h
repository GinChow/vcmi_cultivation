/*
 * CultivationProcessor.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/cultivation/CultivationState.h"
#include "../../lib/ResourceSet.h"

VCMI_LIB_NAMESPACE_BEGIN
class CGTownInstance;
class CArmedInstance;
class CGHeroInstance;
struct HeroCultivationState;
class CultivationRules;
struct CultivationAction;
class MetaString;
VCMI_LIB_NAMESPACE_END

class CGameHandler;

/// 修仙宗门玩法的服务器端（2026-11-30，Claude）：唯一改修仙状态的地方。
/// - 开局：给每座修仙城分配灵脉（主城 = 开局英雄流派的五行），按规则表重设起始资源，开局英雄的流派记为已研究炼气。
/// - 每天：推进修炼院批次（到期升境、按阶段扣费、缺资源暂停）、推进藏经阁研究；电脑玩家按简单规则托管培养和研究。
/// - 每周期：清零坊市额度，刷新散修池。
/// - 处理玩家请求 CultivationAction。
/// 状态变化一律整体打包成 SetTownCultivation、SetSectCultivation 发给客户端。
class CultivationProcessor : boost::noncopyable
{
	CGameHandler * gameHandler;

	/// 成长妖兽群的刷出日（不进存档；读档后地图上已有的群在下个刷新日按当天补记）
	std::map<ObjectInstanceID, int> growthGroupDays;

public:
	explicit CultivationProcessor(CGameHandler * gameHandler);

	/// 新的一天（NewTurn 已经应用之后调用）
	void onNewTurn(bool firstTurn, bool newWeek);
	/// 玩家请求；返回 false 表示请求不合法（已向客户端报错）
	bool handleAction(const CultivationAction & action);
	/// 坊市交易：按规则表把购买量限制在本周期剩余额度内，返回允许买入的单位数（-1 表示不限）
	int marketRemaining(PlayerColor player, int marketCount, GameResID resource) const;
	/// 坊市交易完成后记账
	void recordMarketAcquisition(PlayerColor player, GameResID resource, int amount);

	// ---- 英雄修为（2026-12-14，《英雄技能体系 v0.1》5.2） ----
	/// 修仙英雄是否走修为规则（是则经验不再进原版经验表）
	bool heroCultivates(const CGHeroInstance * hero) const;
	/// 经验按当前境界折算成修为；满 100 后溢出作废。战斗、学识之石、宝箱、知识之树都走这里
	void grantCultivation(const CGHeroInstance * hero, TExpType experience);
	/// 英雄打赢了野外妖兽（战斗确认后、妖兽移除前）：成长妖兽群按规则表另发陨铁（每家整局有上限）
	void onWildVictory(const CGHeroInstance * hero, const CArmedInstance * monster);
	/// 英雄在大地图上移动过：本回合不再算静修
	void onHeroMoved(const CGHeroInstance * hero);
	/// 解雇英雄：闭关作废（投入不退），免得进酒馆后被别家招走时带着闭关状态直接突破
	void onHeroDismissed(const CGHeroInstance * hero);
	/// 开始闭关：检查、扣费、本回合移动力清零；返回 false 表示不满足条件（不报错）
	bool startSeclusion(const CGHeroInstance * hero, const CGTownInstance * town);

private:
	std::shared_ptr<const CultivationRules> rules() const;

	void initializeGame(bool firstTurn);
	/// 回合开始时在本宗城镇（来访或驻守）的英雄，阵亡的肉身免费复原（复原要收费的指挥官仍走原版回城询问）
	void reviveHeroBodies();
	void initializeSect(PlayerColor player);
	void assignVeins(bool firstTurn);
	void resetMarketQuotas();
	void refreshMercenaries(const CGTownInstance * town);
	void advanceResearch(PlayerColor player);
	void advanceTown(const CGTownInstance * town);
	void autoManage(PlayerColor player);
	/// 新回合：闭关倒数与突破、静修、灵力日志
	void advanceHeroes(PlayerColor player);
	void breakthrough(const CGHeroInstance * hero);
	/// 成长妖兽群（2026-12-14 境界节奏方案 S1）：刷新日在各中立区移除老群、补刷新群
	void spawnGrowthGroups();
	void sendHero(const CGHeroInstance * hero, const HeroCultivationState & state, int level = 0);

	bool startTraining(const CGTownInstance * town, const CArmedInstance * army, SlotID slot, int count, CreatureID target, bool transfer);
	bool cancelTraining(const CGTownInstance * town, int index);
	bool collectFinished(const CGTownInstance * town, int index);
	bool startResearch(const CGTownInstance * town, int school);
	bool hireMercenary(const CGTownInstance * town, const CArmedInstance * army, int index, int count);

	/// 把练成或招来的部队放回城里（驻守英雄或驻军，其次来访英雄）；没有空位返回 false
	bool placeInTown(const CGTownInstance * town, const CreatureID & creature, int count);
	/// 先付本阶段费用再开始；资源从 available 里扣（调用方统一结算）
	bool tryStartStage(const CGTownInstance * town, CultivationBatch & batch, ResourceSet & available, int & freeQueues, int & freePeople);

	void sendTown(const CGTownInstance * town, const TownCultivationState & state);
	void sendSect(PlayerColor player, const SectCultivationState & state);
	void notify(PlayerColor player, const MetaString & text);
};
