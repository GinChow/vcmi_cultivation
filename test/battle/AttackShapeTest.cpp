/*
 * AttackShapeTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

// 修仙普攻形状的纯几何测试（2026-12-06 · Claude）。
// 参照格 93 = (8,5)，六个邻格依次是 75 左上、76 右上、94 右、110 右下、109 左下、92 左（见 BattleHexTest）。

#include "StdInc.h"
#include "../../lib/battle/AttackShape.h"

namespace
{
	BattleHexArray sorted(BattleHexArray hexes)
	{
		hexes.sort([](const auto & l, const auto & r) { return l < r; });
		return hexes;
	}

	BattleHexArray hexes(std::initializer_list<int> list)
	{
		BattleHexArray result;
		for(int hex : list)
			result.insert(BattleHex(hex));
		return sorted(result);
	}

	const AttackShape::BlockedPredicate nothingBlocked;
}

TEST(AttackShapeTest, singleCoversOneNeighbour)
{
	const AttackShape shape(EAttackShape::SINGLE, 1);
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, nothingBlocked)), hexes({94}));
	EXPECT_EQ(shape.reach(), 1);
	EXPECT_TRUE(shape.isPlain());
}

TEST(AttackShapeTest, aroundCoversAllSixNeighbours)
{
	const AttackShape shape(EAttackShape::AROUND, 1);
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, nothingBlocked)), hexes({75, 76, 92, 94, 109, 110}));
	EXPECT_EQ(shape.reach(), 1);
	EXPECT_FALSE(shape.isPlain());
}

TEST(AttackShapeTest, lineGoesStraight)
{
	const AttackShape shape(EAttackShape::LINE, 3);
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, nothingBlocked)), hexes({94, 95, 96}));
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::LEFT, nothingBlocked)), hexes({90, 91, 92}));
	// 斜线：93 往右下 110 (8,6)、再往右下 (9,7)=128、(9,8)=145
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::BOTTOM_RIGHT, nothingBlocked)), hexes({110, 128, 145}));
	EXPECT_EQ(shape.reach(), 3);
}

TEST(AttackShapeTest, lineStopsAtBlockedHexAndFieldEdge)
{
	const AttackShape shape(EAttackShape::LINE, 3);
	const AttackShape::BlockedPredicate wallAt95 = [](const BattleHex & hex) { return hex == BattleHex(95); };
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, wallAt95)), hexes({94}));

	// (15,5) 往右只剩 (16,5)，不会折到下一行
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(15, 5), BattleHex::RIGHT, nothingBlocked)), hexes({BattleHex(16, 5).toInt()}));
	// (0,4) 往左一格都没有
	EXPECT_TRUE(shape.coveredHexes(BattleHex(0, 4), BattleHex::LEFT, nothingBlocked).empty());
}

TEST(AttackShapeTest, fanDepthOneIsThreeFrontHexes)
{
	const AttackShape shape(EAttackShape::FAN, 1);
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, nothingBlocked)), hexes({76, 94, 110}));
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::LEFT, nothingBlocked)), hexes({75, 92, 109}));
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::TOP_RIGHT, nothingBlocked)), hexes({75, 76, 94}));
	EXPECT_EQ(shape.reach(), 1);
}

TEST(AttackShapeTest, fanDepthTwoAddsFiveHexRing)
{
	const AttackShape shape(EAttackShape::FAN, 2);
	// 第二圈：(9,3)=60、(9,4)=77、(10,5)=95、(9,6)=111、(9,7)=128
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, nothingBlocked)), hexes({76, 94, 110, 60, 77, 95, 111, 128}));
	for(const auto & hex : shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, nothingBlocked))
		EXPECT_LE(BattleHex::getDistance(BattleHex(93), hex), 2);
}

TEST(AttackShapeTest, fanDropsBlockedHexesOnly)
{
	const AttackShape shape(EAttackShape::FAN, 1);
	const AttackShape::BlockedPredicate rockAt94 = [](const BattleHex & hex) { return hex == BattleHex(94); };
	EXPECT_EQ(sorted(shape.coveredHexes(BattleHex(93), BattleHex::RIGHT, rockAt94)), hexes({76, 110}));
}

TEST(AttackShapeTest, lineDirectionToTarget)
{
	const AttackShape line3(EAttackShape::LINE, 3);
	const AttackShape line2(EAttackShape::LINE, 2);

	EXPECT_EQ(line3.directionTo(BattleHex(93), BattleHex(96), nothingBlocked), BattleHex::RIGHT);
	EXPECT_EQ(line3.directionTo(BattleHex(93), BattleHex(128), nothingBlocked), BattleHex::BOTTOM_RIGHT);
	EXPECT_FALSE(line2.directionTo(BattleHex(93), BattleHex(96), nothingBlocked).has_value());
	// 不在六条线上
	EXPECT_FALSE(line3.directionTo(BattleHex(93), BattleHex(112), nothingBlocked).has_value());
	// 中间被截断
	const AttackShape::BlockedPredicate wallAt95 = [](const BattleHex & hex) { return hex == BattleHex(95); };
	EXPECT_FALSE(line3.directionTo(BattleHex(93), BattleHex(96), wallAt95).has_value());
	EXPECT_EQ(line3.directionTo(BattleHex(93), BattleHex(94), wallAt95), BattleHex::RIGHT);
}

TEST(AttackShapeTest, otherShapesNeedAdjacentTarget)
{
	const AttackShape fan(EAttackShape::FAN, 2);
	EXPECT_EQ(fan.directionTo(BattleHex(93), BattleHex(94), nothingBlocked), BattleHex::RIGHT);
	EXPECT_FALSE(fan.directionTo(BattleHex(93), BattleHex(95), nothingBlocked).has_value());
	EXPECT_FALSE(fan.directionTo(BattleHex(93), BattleHex(93), nothingBlocked).has_value());
}

TEST(AttackShapeTest, stepDoesNotWrapRows)
{
	EXPECT_EQ(AttackShape::step(BattleHex(93), BattleHex::RIGHT), BattleHex(94));
	EXPECT_FALSE(AttackShape::step(BattleHex(16, 5), BattleHex::RIGHT).has_value());
	EXPECT_FALSE(AttackShape::step(BattleHex(0, 4), BattleHex::LEFT).has_value());
	EXPECT_FALSE(AttackShape::step(BattleHex(5, 0), BattleHex::TOP_RIGHT).has_value());
}

TEST(AttackShapeTest, namesRoundTrip)
{
	for(auto kind : {EAttackShape::SINGLE, EAttackShape::AROUND, EAttackShape::LINE, EAttackShape::FAN})
		EXPECT_EQ(AttackShape::fromName(AttackShape::toName(kind)), kind);
	EXPECT_EQ(AttackShape::fromName("LINE"), EAttackShape::LINE);
	EXPECT_FALSE(AttackShape::fromName("cone").has_value());
}
