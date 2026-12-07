/*
 * WalkActionTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "BattleTestFixture.h"

#include "../../../lib/battle/BattleAction.h"

namespace
{
// creatures
constexpr int pikeman = 0; // walks 4 hexes
constexpr int griffin = 4; // flies 6 hexes
}

/// Where a WALK action leaves the unit, what stops it on the way, and which destinations the
/// server refuses. Every walk here goes along one row, where the shortest path is a straight line.
class WalkActionTest : public BattleTestFixture
{
public:
	static inline const BattleHex start = BattleHex(3, 5);
	static inline const BattleHex destination = BattleHex(6, 5);
	static inline const BattleHex halfway = BattleHex(5, 5);
};

TEST_F(WalkActionTest, unitReachesDestination)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);

	ASSERT_TRUE(act(BattleAction::makeMove(walker, destination)));
	EXPECT_EQ(walker->getPosition(), destination);
}

TEST_F(WalkActionTest, destinationOutOfReachIsRefused)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);

	EXPECT_FALSE(act(BattleAction::makeMove(walker, BattleHex(9, 5))));
	EXPECT_EQ(walker->getPosition(), start);
}

TEST_F(WalkActionTest, occupiedDestinationIsRefused)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);
	addStack(BattleSide::DEFENDER, CreatureID(pikeman), destination, 10);

	EXPECT_FALSE(act(BattleAction::makeMove(walker, destination)));
	EXPECT_EQ(walker->getPosition(), start);
}

TEST_F(WalkActionTest, quicksandOnTheWayStopsWalkingUnit)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);
	addQuicksand(halfway);

	// stepping into a trap is a legal move that ends early
	ASSERT_TRUE(act(BattleAction::makeMove(walker, destination)));
	EXPECT_EQ(walker->getPosition(), halfway);
}

TEST_F(WalkActionTest, flyingUnitPassesOverQuicksand)
{
	startGame();
	startBattle();

	CStack * flyer = addStack(BattleSide::ATTACKER, CreatureID(griffin), start, 10);
	addQuicksand(halfway);

	ASSERT_TRUE(act(BattleAction::makeMove(flyer, destination)));
	EXPECT_EQ(flyer->getPosition(), destination);
}

TEST_F(WalkActionTest, tacticsPhaseWalkDoesNotEndTurn)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), BattleHex(2, 3), 10);
	battle()->tacticDistance = 4;
	battle()->tacticsSide = BattleSide::ATTACKER;

	ASSERT_TRUE(act(BattleAction::makeMove(walker, BattleHex(4, 3))));
	EXPECT_EQ(walker->getPosition(), BattleHex(4, 3));
	EXPECT_FALSE(walker->movedThisRound);
}

// 修仙两步回合的改走（gameConfig combat.splitMoveAndAction，2026-12-06 · Claude）：
// 走过一段、还没出手时，可以在这次行动的原范围（从出发格按全额移动力算）里改走，走回出发格就恢复成没走过；
// 那一段踩到障碍之类撤不回的东西时作数，不能再改

TEST_F(WalkActionTest, walkedUnitCanMoveAgainWithinOriginalRange)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);

	ASSERT_TRUE(act(BattleAction::makeMove(walker, destination)));
	EXPECT_TRUE(walker->walkedThisTurn);
	EXPECT_EQ(walker->walkOrigin(), start);

	// (7,5) 离出发格 4 格，正好是全额移动力；离眼下的位置只有 1 格
	ASSERT_TRUE(act(BattleAction::makeMove(walker, BattleHex(7, 5))));
	EXPECT_EQ(walker->getPosition(), BattleHex(7, 5));
	EXPECT_TRUE(walker->walkedThisTurn);
	EXPECT_FALSE(walker->movedThisRound);
	EXPECT_EQ(walker->walkOrigin(), start);

	// 往回改到出发格另一边：离眼下 5 格，超过移动力，但离出发格只有 1 格
	ASSERT_TRUE(act(BattleAction::makeMove(walker, BattleHex(2, 5))));
	EXPECT_EQ(walker->getPosition(), BattleHex(2, 5));
	EXPECT_FALSE(walker->movedThisRound);
	EXPECT_EQ(walker->walkOrigin(), start);
}

TEST_F(WalkActionTest, moveBeyondOriginalRangeIsRefused)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);

	ASSERT_TRUE(act(BattleAction::makeMove(walker, destination)));
	// (8,5) 离眼下 2 格，但离出发格 5 格，超出这次行动的原范围
	EXPECT_FALSE(act(BattleAction::makeMove(walker, BattleHex(8, 5))));
	EXPECT_EQ(walker->getPosition(), destination);
	EXPECT_FALSE(walker->movedThisRound);
	EXPECT_EQ(walker->walkOrigin(), start);
}

TEST_F(WalkActionTest, walkingBackToStartUndoesTheWalk)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);

	ASSERT_TRUE(act(BattleAction::makeMove(walker, destination)));
	ASSERT_TRUE(act(BattleAction::makeMove(walker, start)));

	EXPECT_EQ(walker->getPosition(), start);
	// 撤回是瞬移回去，不再走一遍路
	ASSERT_FALSE(server.moves.empty());
	EXPECT_TRUE(server.moves.back().teleporting);
	EXPECT_EQ(server.moves.back().distance, 0);
	EXPECT_EQ(server.moves.back().tilesToMove.back(), start);
	EXPECT_FALSE(walker->walkedThisTurn);
	EXPECT_FALSE(walker->walkOrigin().isValid());
	EXPECT_FALSE(walker->movedThisRound);
	// 又能等待了
	EXPECT_TRUE(act(BattleAction::makeWait(walker)));
	EXPECT_TRUE(walker->waitedThisTurn);
}

TEST_F(WalkActionTest, walkIntoQuicksandCannotBeRevised)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);
	addQuicksand(halfway);

	ASSERT_TRUE(act(BattleAction::makeMove(walker, destination)));
	ASSERT_EQ(walker->getPosition(), halfway);
	EXPECT_TRUE(walker->walkedThisTurn);
	EXPECT_FALSE(walker->walkOrigin().isValid());

	EXPECT_FALSE(act(BattleAction::makeMove(walker, start)));
	EXPECT_EQ(walker->getPosition(), halfway);
}

TEST_F(WalkActionTest, rewalkRangeIsMeasuredFromStart)
{
	startGame();
	startBattle();

	CStack * walker = addStack(BattleSide::ATTACKER, CreatureID(pikeman), start, 10);
	ASSERT_TRUE(act(BattleAction::makeMove(walker, destination)));

	const auto hexes = battle()->battleGetRewalkHexes(walker);
	EXPECT_TRUE(hexes.contains(start));
	EXPECT_TRUE(hexes.contains(destination));
	EXPECT_TRUE(hexes.contains(BattleHex(7, 5)));
	EXPECT_TRUE(hexes.contains(BattleHex(1, 4)));
	EXPECT_FALSE(hexes.contains(BattleHex(8, 5)));
	EXPECT_EQ(battle()->toWhichHexMove(walker, BattleHex(8, 5)), BattleHex::INVALID);
	EXPECT_EQ(battle()->toWhichHexMove(walker, BattleHex(2, 5)), BattleHex(2, 5));
}
