// 2026-12-14 · Claude。城被攻打时，城里闭关的英雄自动出关守城（《英雄技能体系 v0.1》5.2、9.4；引擎改造方案 P2 遗留的实跑验证）。
// 用小地图实走一遍：敌方英雄走进城门 → 攻城战开始前，城里的闭关英雄出关（闭关回合清零、闭关城清空），修为保留，并发出 9.4 的提示。
#include "StdInc.h"

#include "../mock/GameHandlerTestServer.h"
#include "../mock/TinyMapGameTest.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../server/CGameHandler.h"

class CultivationSiegeTest : public TinyMapGameTest
{
protected:
	Services * gameServices() override { return LIBRARY; }
};

TEST_F(CultivationSiegeTest, secludedHeroLeavesSeclusionWhenTownIsAttacked)
{
	const PlayerColor defenderPlayer(0);
	const PlayerColor attackerPlayer(1);
	const int3 townPos(10, 10, 0);
	const int3 entrance(8, 10, 0);

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.playerActive(defenderPlayer)
		.playerActive(attackerPlayer)
		.town(townPos, FactionID::CASTLE, defenderPlayer)
		.hero(int3(9, 10, 0), HeroTypeID(0), defenderPlayer)   // 站在城门上，是城里的访问英雄
		.hero(int3(9, 11, 0), HeroTypeID(1), attackerPlayer);  // 城门正下方一格
	startWithMap(std::move(builder));

	auto * town = findAll<CGTownInstance>().front();
	auto * secluded = findHeroByOwner(defenderPlayer);
	auto * attacker = findHeroByOwner(attackerPlayer);
	ASSERT_NE(secluded, nullptr);
	ASSERT_NE(attacker, nullptr);
	ASSERT_EQ(town->getVisitingHero(), secluded);

	// 直接把守城英雄置为闭关中（闭关的开始流程另有测试），修为 100
	secluded->cultivation.progress = 100;
	secluded->cultivation.seclusionTurns = 3;
	secluded->cultivation.seclusionTurnsLeft = 2;
	secluded->cultivation.seclusionTown = town->id;
	ASSERT_TRUE(secluded->cultivation.inSeclusion());

	GameHandlerTestServer server(gameState(), attackerPlayer);
	CGameHandler gameHandler(server, gameState());

	ASSERT_TRUE(gameHandler.moveHero(attacker->id, attacker->convertFromVisitablePos(entrance), EMovementMode::STANDARD, false, attackerPlayer, EPathfindingLayer::LAND));

	// 攻城战开始，守城英雄已经出关：闭关回合清零、闭关城清空，修为保留
	EXPECT_NE(gameState()->getBattle(attackerPlayer), nullptr);
	EXPECT_FALSE(secluded->cultivation.inSeclusion());
	EXPECT_EQ(secluded->cultivation.seclusionTurnsLeft, 0);
	EXPECT_EQ(secluded->cultivation.seclusionTurns, 0);
	EXPECT_EQ(secluded->cultivation.seclusionTown, ObjectInstanceID());
	EXPECT_EQ(secluded->cultivation.progress, 100);
}
