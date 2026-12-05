/*
 * CBattleInfoCallbackTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../../lib/battle/CBattleInfoCallback.h"
#include "../../lib/bonuses/BonusParameters.h"
#include "../../lib/battle/CUnitState.h"

#include <vstd/RNG.h>

#include "mock/mock_BonusBearer.h"
#include "mock/mock_battle_IBattleState.h"
#include "mock/mock_battle_Unit.h"
#include "mock/mock_scripting_Pool.h"

using namespace battle;
using namespace testing;

class UnitFake : public UnitMock
{
private:
	std::shared_ptr<CUnitState> state;

public:
	UnitFake()
	{
		state.reset(new CUnitStateDetached(this, this));
	}

	void addNewBonus(const std::shared_ptr<Bonus> & b)
	{
		bonusFake.addNewBonus(b);
	}

	void addCreatureAbility(BonusType bonusType)
	{
		addNewBonus(
			std::make_shared<Bonus>(
				BonusDuration::PERMANENT,
				bonusType,
				BonusSource::CREATURE_ABILITY,
				0,
				CreatureID(0)));
	}

	void makeAlive()
	{
		EXPECT_CALL(*this, alive()).WillRepeatedly(Return(true));
		EXPECT_CALL(*this, isValidTarget(_)).WillRepeatedly(Return(true));
	}

	void makeDead()
	{
		EXPECT_CALL(*this, alive()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, isGhost()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, isValidTarget(_)).WillRepeatedly(Return(false));
	}

	void setupPoisition(BattleHex pos)
	{
		EXPECT_CALL(*this, getPosition()).WillRepeatedly(Return(pos));
	}

	void makeDoubleWide()
	{
		EXPECT_CALL(*this, doubleWide()).WillRepeatedly(Return(true));
	}

	void makeWarMachine()
	{
		addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SIEGE_WEAPON, BonusSource::CREATURE_ABILITY, 1, BonusSourceID()));
	}

	bool isHypnotized() const override
	{
		return hasBonusOfType(BonusType::HYPNOTIZED);
	}

	bool isInvincible() const override
	{
		return hasBonusOfType(BonusType::INVINCIBLE);
	}

	void redirectBonusesToFake()
	{
		ON_CALL(*this, getAllBonuses(_, _)).WillByDefault(Invoke(&bonusFake, &BonusBearerMock::getAllBonuses));
		ON_CALL(*this, getTreeVersion()).WillByDefault(Invoke(&bonusFake, &BonusBearerMock::getTreeVersion));
	}

	void expectAnyBonusSystemCall()
	{
		EXPECT_CALL(*this, getAllBonuses(_, _)).Times(AtLeast(0));
		EXPECT_CALL(*this, getTreeVersion()).Times(AtLeast(0));
	}

	void setDefaultExpectations()
	{
		EXPECT_CALL(*this, unitSlot()).WillRepeatedly(Return(SlotID(0)));
		EXPECT_CALL(*this, creatureIndex()).WillRepeatedly(Return(0));
	}

	void setDefaultState()
	{
		EXPECT_CALL(*this, isClone()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, isCaster()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, acquireState()).WillRepeatedly(Return(state));
	}
private:
	BonusBearerMock bonusFake;
};

class UnitsFake
{
public:
	std::vector<std::shared_ptr<UnitFake>> allUnits;

	UnitFake & add(BattleSide side)
	{
		auto * unit = new UnitFake();
		EXPECT_CALL(*unit, unitSide()).WillRepeatedly(Return(side));
		unit->setDefaultExpectations();

		allUnits.emplace_back(unit);
		return *allUnits.back().get();
	}

	Units getUnitsIf(UnitFilter predicate) const
	{
		Units ret;

		for(auto & unit : allUnits)
		{
			if(predicate(unit.get()))
				ret.push_back(unit.get());
		}
		return ret;
	}

	void setDefaultBonusExpectations()
	{
		for(auto & unit : allUnits)
		{
			unit->redirectBonusesToFake();
			unit->expectAnyBonusSystemCall();
		}
	}
};

class CBattleInfoCallbackTest : public Test
{
public:
	class TestSubject : public CBattleInfoCallback
	{
	public:

		const IBattleInfo * battle = nullptr;
		scripting::Pool * pool;

		TestSubject(scripting::Pool * p)
			: CBattleInfoCallback(),
			pool(p)
		{
		}

		const IBattleInfo * getBattle() const override
		{
			return battle;
		}

		std::optional<PlayerColor> getPlayerID() const override
		{
			return std::nullopt;
		}
	};

	StrictMock<scripting::PoolMock> pool;

	TestSubject subject;

	BattleStateMock battleMock;
	UnitsFake unitsFake;

	CBattleInfoCallbackTest()
		: pool(),
		subject(&pool)
	{

	}

	void startBattle()
	{
		subject.battle = &battleMock;
	}

	void redirectUnitsToFake()
	{
		ON_CALL(battleMock, getUnitsIf(_)).WillByDefault(Invoke(&unitsFake, &UnitsFake::getUnitsIf));
	}
};

class AttackableHexesTest : public CBattleInfoCallbackTest
{
public:
	UnitFake & addRegularMelee(BattleHex hex, BattleSide side)
	{
		auto & unit = unitsFake.add(side);

		unit.makeAlive();
		unit.setDefaultState();
		unit.setupPoisition(hex);
		unit.redirectBonusesToFake();

		return unit;
	}

	UnitFake & addCerberi(BattleHex hex, BattleSide side)
	{
		auto & unit = addRegularMelee(hex, side);

		unit.addCreatureAbility(BonusType::THREE_HEADED_ATTACK);
		unit.makeDoubleWide();

		return unit;
	}

	UnitFake & addDragon(BattleHex hex, BattleSide side)
	{
		auto & unit = addRegularMelee(hex, side);

		unit.addCreatureAbility(BonusType::TWO_HEX_ATTACK_BREATH);
		unit.makeDoubleWide();

		return unit;
	}

	UnitFake & addLongWeaponUnit(BattleHex hex, BattleSide side)
	{
		auto & unit = addRegularMelee(hex, side);
		unit.addCreatureAbility(BonusType::LONG_WEAPON);
		return unit;
	}

	UnitFake & addLongWeaponDoubleWide(BattleHex hex, BattleSide side)
	{
		auto & unit = addLongWeaponUnit(hex, side);
		unit.makeDoubleWide();
		return unit;
	}

	Units getAttackedUnits(UnitFake & attacker, UnitFake & defender, BattleHex defenderHex)
	{
		startBattle();
		redirectUnitsToFake();
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::ATTACKER))).WillRepeatedly(Return(PlayerColor(0)));
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::DEFENDER))).WillRepeatedly(Return(PlayerColor(1)));

		return subject.getAttackedBattleUnits(
			&attacker, &defender,
			defenderHex, false,
			attacker.getPosition(),
			defender.getPosition());
	}
};

///// getAttackableHexes tests

TEST_F(AttackableHexesTest, getAttackableHexes_SingleWideAttacker_SingleWideDefender)
{
	UnitFake & attacker = addRegularMelee(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		89,
		91,
		106,
		107
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, getAttackableHexes_SingleWideAttacker_DoubleWideDefender)
{
	UnitFake & attacker = addRegularMelee(60, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		74,
		89,
		92,
		106,
		107,
		108
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, getAttackableHexes_DoubleWideAttacker_SingleWideDefender)
{
	UnitFake & attacker = addDragon(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		74,
		89,
		92,
		106,
		107,
		108
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, getAttackableHexes_DoubleWideAttacker_DoubleWideDefender)
{
	UnitFake & attacker = addDragon(60, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		74,
		75,
		89,
		93,
		106,
		107,
		108,
		109
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, LongWeaponCanAttackWithOneEmptyHexGap)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_EQ(subject.fromWhichHexAttack(&attacker, defender.getPosition(), BattleHex::LEFT), attacker.getPosition());
	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponCanBeDisabledForManualAttack)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();

	const BattleHex adjacentAttackHex = defender.getPosition().cloneInDirection(BattleHex::LEFT);
	EXPECT_EQ(subject.fromWhichHexAttack(&attacker, defender.getPosition(), BattleHex::LEFT, false), adjacentAttackHex);
}

TEST_F(AttackableHexesTest, LongWeaponRequiresEmptyMiddleHex)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	const BattleHex middleHex = attacker.getPosition().cloneInDirection(BattleHex::RIGHT);
	UnitFake & blocker = addRegularMelee(middleHex, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(middleHex.cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	(void)blocker;

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_FALSE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponCanAttackOverCorpseInMiddleHex)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	const BattleHex middleHex = attacker.getPosition().cloneInDirection(BattleHex::RIGHT);
	UnitFake & corpse = addRegularMelee(middleHex, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(middleHex.cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	corpse.makeDead();

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponDoubleWideCanAttackWithOneEmptyHexGap)
{
	UnitFake & attacker = addLongWeaponDoubleWide(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_EQ(subject.fromWhichHexAttack(&attacker, defender.getPosition(), BattleHex::LEFT), attacker.getPosition());
	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponDoubleWideFallsBackToAdjacentReachableHexWhenLongHexIsUnavailable)
{
	UnitFake & attacker = addLongWeaponDoubleWide(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	const BattleHex expectedAttackHex = defender.getPosition().cloneInDirection(BattleHex::LEFT);
	EXPECT_EQ(subject.fromWhichHexAttack(&attacker, defender.getPosition(), BattleHex::LEFT), expectedAttackHex);
}

TEST_F(AttackableHexesTest, LongWeaponSingleWideInvalidDirectionReturnsInvalidHex)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);

	startBattle();
	redirectUnitsToFake();

	EXPECT_NO_THROW(
	{
		const BattleHex attackFrom = subject.fromWhichHexAttack(&attacker, BattleHex(0), BattleHex::LEFT);
		EXPECT_EQ(attackFrom, BattleHex::INVALID);
	});
}

// 修仙改动（2026-12-06）：原版这里抛异常；直线普攻能隔格出手后，AI 推算反击时会拿够不着的一方来算，
// 改成不相邻就没有多格目标、返回空
TEST_F(AttackableHexesTest, LongWeaponSingleWideGetAttackedUnitsFromGapIsEmpty)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	Units attacked;
	EXPECT_NO_THROW(attacked = getAttackedUnits(attacker, defender, defender.getPosition()));
	EXPECT_TRUE(attacked.empty());
}

//// CERBERI 3-HEADED ATTACKS

TEST_F(AttackableHexesTest, CerberiAttackerRight)
{
	//    #
	// X A D
	//    #
	UnitFake & attacker = addCerberi(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerTopRight)
{
	//  # D
	// X A #
	//
	UnitFake & attacker = addCerberi(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerTopMiddle)
{
	// # D #
	//  X A
	//
	UnitFake & attacker = addCerberi(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerTopLeft)
{
	//  D #
	// # X A
	//
	UnitFake & attacker = addCerberi(40, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerLeft)
{
	//  #
	// D X A
	//  #
	UnitFake & attacker = addCerberi(40, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

//// DRAGON BREATH AS ATTACKER

TEST_F(AttackableHexesTest, DragonRightRegular_RightHorithontalBreath)
{
	// X A D #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(36, BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(37, BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonBottomRightHead_BottomRightBreathFromHead)
{
	// X A
	//    D X		target D
	//     #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonVerticalDownHead_VerticalDownBreathFromHead)
{
	// X A
	//  D X		target D
	//     #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonVerticalDownHead_VerticalRightBreathFromHead)
{
	// X A
	//  D X		target X
	//     #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonVerticalDownBack_VerticalDownBreath)
{
	//  X A
	// D X		target X
	//  #
	UnitFake & attacker = addDragon(37, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonHeadBottomRight_BottomRightBreathFromHead)
{
	//  X A
	// D X		target D
	//  #
	UnitFake & attacker = addDragon(37, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonLeftBottomDragonBackToBack_LeftBottomBreathFromBackHex)
{
	//    X A
	// D X		target X
	//  #
	UnitFake & attacker = addDragon(8, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT).cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

//// DRAGON BREATH AS DEFENDER

TEST_F(AttackableHexesTest, DragonDragonVerticalDownHeadReverse_VerticalDownBreathFromHead)
{
	//   A X
	//  X D		target D
	// #
	UnitFake & attacker = addDragon(36, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::ATTACKER);
	UnitFake & next = addRegularMelee(defender.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::ATTACKER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonVerticalDownDragonBackReverse_VerticalDownBreath)
{
	// A X
	//  X D		target X
	//   #
	UnitFake & attacker = addDragon(36, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::ATTACKER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::ATTACKER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonRightBottomDragonHeadReverse_RightBottomBreathFromHeadHex)
{
	// A X
	//  X D		target D
	UnitFake & attacker = addDragon(36, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::ATTACKER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::ATTACKER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DefenderPositionOverride_BreathCountsHypoteticDefenderPosition)
{
	// # N
	//  X D		target D
	//   A X
	UnitFake & attacker = addDragon(35, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(8, BattleSide::ATTACKER);
	UnitFake & next = addDragon(1, BattleSide::ATTACKER);

	startBattle();
	redirectUnitsToFake();

	auto attacked = subject.getAttackedBattleUnits(
		&attacker,
		&defender,
		19,
		false,
		attacker.getPosition(),
		19);

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

class BattleFinishedTest : public CBattleInfoCallbackTest
{
public:
	void expectBattleNotFinished()
	{
		auto ret = subject.battleIsFinished();
		EXPECT_FALSE(ret);
	}

	void expectBattleDraw()
	{
		auto ret = subject.battleIsFinished();

		EXPECT_TRUE(ret);
		EXPECT_EQ(*ret, BattleSide::NONE);
	}

	void expectBattleWinner(BattleSide side)
	{
		auto ret = subject.battleIsFinished();

		EXPECT_TRUE(ret);
		EXPECT_EQ(*ret, side);
	}

	void expectBattleLooser(BattleSide side)
	{
		auto ret = subject.battleIsFinished();

		EXPECT_TRUE(ret);
		EXPECT_NE(*ret, side);
	}

	void setDefaultExpectations()
	{
		redirectUnitsToFake();
		unitsFake.setDefaultBonusExpectations();
		EXPECT_CALL(battleMock, getUnitsIf(_)).Times(1);
	}
};

TEST_F(BattleFinishedTest, NoBattleThrows)
{
	EXPECT_THROW(subject.battleIsFinished(), std::logic_error);
}

TEST_F(BattleFinishedTest, EmptyBattleIsDraw)
{
	setDefaultExpectations();
	startBattle();
	expectBattleDraw();
}

TEST_F(BattleFinishedTest, LastAliveUnitWins)
{
	UnitFake & unit = unitsFake.add(BattleSide::DEFENDER);
	unit.makeAlive();
	unit.setDefaultState();

	setDefaultExpectations();
	startBattle();
	expectBattleWinner(BattleSide::DEFENDER);
}

TEST_F(BattleFinishedTest, TwoUnitsContinueFight)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	unit1.makeAlive();

	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	unit2.makeAlive();

	setDefaultExpectations();
	startBattle();

	expectBattleNotFinished();
}

TEST_F(BattleFinishedTest, LastWarMachineNotWins)
{
	UnitFake & unit = unitsFake.add(BattleSide::ATTACKER);
	unit.makeAlive();
	unit.makeWarMachine();
	unit.setDefaultState();

	setDefaultExpectations();
	startBattle();

	expectBattleLooser(BattleSide::ATTACKER);
}

TEST_F(BattleFinishedTest, LastWarMachineLoose)
{
	try
	{
		UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
		unit1.makeAlive();
		unit1.setDefaultState();

		UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
		unit2.makeAlive();
		unit2.makeWarMachine();
		unit2.setDefaultState();

		setDefaultExpectations();
		startBattle();

		expectBattleWinner(BattleSide::ATTACKER);
	}
	catch(const std::exception & e)
	{
		logGlobal->error(e.what());
	}
}

class BattleMatchOwnerTest : public CBattleInfoCallbackTest
{
public:
	void setDefaultExpectations()
	{
		redirectUnitsToFake();
		unitsFake.setDefaultBonusExpectations();

		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::ATTACKER))).WillRepeatedly(Return(PlayerColor(0)));
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::DEFENDER))).WillRepeatedly(Return(PlayerColor(1)));
	}
};

TEST_F(BattleMatchOwnerTest, normalToSelf)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit1, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit1, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToSelf)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit1, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit1, false));
}

TEST_F(BattleMatchOwnerTest, normalToNormalAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToNormalAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, normalToHypnotizedAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToHypnotizedAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}


TEST_F(BattleMatchOwnerTest, normalToNormalEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToNormalEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, normalToHypnotizedEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToHypnotizedEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

///// 修仙普攻形状（ATTACK_SHAPE，2026-12-06 · Claude）
/// 参照格 93 = (8,5)：右边依次 94、95、96；FAN 1 朝右打 76、94、110

class AttackShapeCallbackTest : public AttackableHexesTest
{
public:
	UnitFake & addShaped(BattleHex hex, BattleSide side, EAttackShape kind, int size)
	{
		auto & unit = addRegularMelee(hex, side);
		auto bonus = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::ATTACK_SHAPE, BonusSource::CREATURE_ABILITY, size, CreatureID(0));
		bonus->parameters = std::make_shared<BonusParameters>(static_cast<int32_t>(kind));
		unit.addNewBonus(bonus);
		return unit;
	}

	void prepare()
	{
		startBattle();
		redirectUnitsToFake();
		ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::ATTACKER))).WillRepeatedly(Return(PlayerColor(0)));
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::DEFENDER))).WillRepeatedly(Return(PlayerColor(1)));
	}

	static bool hasUnit(const Units & units, const battle::Unit * unit)
	{
		return std::find(units.begin(), units.end(), unit) != units.end();
	}
};

TEST_F(AttackShapeCallbackTest, lineReachesTargetsOnStraightLineOnly)
{
	UnitFake & attacker = addShaped(93, BattleSide::ATTACKER, EAttackShape::LINE, 2);
	UnitFake & twoAway = addRegularMelee(95, BattleSide::DEFENDER);
	UnitFake & threeAway = addRegularMelee(96, BattleSide::DEFENDER);
	UnitFake & offLine = addRegularMelee(112, BattleSide::DEFENDER);
	prepare();

	EXPECT_TRUE(subject.isMeleeAttackPossible(&attacker, &twoAway));
	EXPECT_FALSE(subject.isMeleeAttackPossible(&attacker, &threeAway));
	EXPECT_FALSE(subject.isMeleeAttackPossible(&attacker, &offLine));
}

TEST_F(AttackShapeCallbackTest, linePiercesEnemiesAndSparesFriends)
{
	UnitFake & attacker = addShaped(93, BattleSide::ATTACKER, EAttackShape::LINE, 3);
	UnitFake & friendInFront = addRegularMelee(94, BattleSide::ATTACKER);
	UnitFake & enemyMiddle = addRegularMelee(95, BattleSide::DEFENDER);
	UnitFake & target = addRegularMelee(96, BattleSide::DEFENDER);
	UnitFake & beyond = addRegularMelee(97, BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, target, target.getPosition());
	EXPECT_TRUE(hasUnit(attacked, &target));
	EXPECT_TRUE(hasUnit(attacked, &enemyMiddle));
	EXPECT_FALSE(hasUnit(attacked, &friendInFront));
	EXPECT_FALSE(hasUnit(attacked, &beyond));
}

TEST_F(AttackShapeCallbackTest, fanHitsThreeFrontEnemies)
{
	UnitFake & attacker = addShaped(93, BattleSide::ATTACKER, EAttackShape::FAN, 1);
	UnitFake & upper = addRegularMelee(76, BattleSide::DEFENDER);
	UnitFake & target = addRegularMelee(94, BattleSide::DEFENDER);
	UnitFake & lower = addRegularMelee(110, BattleSide::DEFENDER);
	UnitFake & behind = addRegularMelee(92, BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, target, target.getPosition());
	EXPECT_TRUE(hasUnit(attacked, &upper));
	EXPECT_TRUE(hasUnit(attacked, &target));
	EXPECT_TRUE(hasUnit(attacked, &lower));
	EXPECT_FALSE(hasUnit(attacked, &behind));
}

TEST_F(AttackShapeCallbackTest, aroundHitsEveryAdjacentEnemy)
{
	UnitFake & attacker = addShaped(93, BattleSide::ATTACKER, EAttackShape::AROUND, 1);
	UnitFake & target = addRegularMelee(94, BattleSide::DEFENDER);
	UnitFake & behind = addRegularMelee(92, BattleSide::DEFENDER);
	UnitFake & far = addRegularMelee(96, BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, target, target.getPosition());
	EXPECT_TRUE(hasUnit(attacked, &target));
	EXPECT_TRUE(hasUnit(attacked, &behind));
	EXPECT_FALSE(hasUnit(attacked, &far));
}

TEST_F(AttackShapeCallbackTest, retaliationNeedsDefenderReach)
{
	UnitFake & spear = addShaped(93, BattleSide::ATTACKER, EAttackShape::LINE, 2);
	UnitFake & farTarget = addRegularMelee(95, BattleSide::DEFENDER);
	UnitFake & nearTarget = addRegularMelee(110, BattleSide::DEFENDER);
	UnitFake & otherSpear = addShaped(91, BattleSide::DEFENDER, EAttackShape::LINE, 2);
	prepare();

	// 隔一格出手：普通近战够不着，不反击；相邻时照常反击；对方也是直线 2 格时能隔格反击
	EXPECT_FALSE(subject.battleCanRetaliateReach(&farTarget, &spear));
	EXPECT_TRUE(subject.battleCanRetaliateReach(&nearTarget, &spear));
	EXPECT_TRUE(subject.battleCanRetaliateReach(&otherSpear, &spear));
}

TEST_F(AttackShapeCallbackTest, lineAttacksInPlaceWhenTargetInReach)
{
	UnitFake & attacker = addShaped(93, BattleSide::ATTACKER, EAttackShape::LINE, 2);
	UnitFake & target = addRegularMelee(95, BattleSide::DEFENDER);
	prepare();

	EXPECT_EQ(subject.fromWhichHexAttack(&attacker, target.getPosition(), BattleHex::LEFT), attacker.getPosition());

	const auto origin = subject.battleGetShapeAttackOrigin(&attacker, &target);
	ASSERT_TRUE(origin.has_value());
	EXPECT_EQ(origin->first, attacker.getPosition());
	EXPECT_EQ(origin->second, BattleHex::RIGHT);
}

TEST_F(AttackShapeCallbackTest, lineTargetableHexesFormAStar)
{
	UnitFake & attacker = addShaped(93, BattleSide::ATTACKER, EAttackShape::LINE, 2);
	prepare();

	const auto targetable = subject.battleGetMeleeTargetableHexes(&attacker);
	EXPECT_EQ(targetable.size(), 12);
	EXPECT_TRUE(targetable.contains(BattleHex(95)));
	EXPECT_TRUE(targetable.contains(BattleHex(128)));
	EXPECT_FALSE(targetable.contains(BattleHex(112)));
}

TEST_F(AttackShapeCallbackTest, lineAttackPositionsIncludeHexesTwoAway)
{
	UnitFake & attacker = addShaped(60, BattleSide::ATTACKER, EAttackShape::LINE, 2);
	UnitFake & target = addRegularMelee(96, BattleSide::DEFENDER);
	prepare();

	const auto positions = subject.battleGetMeleeAttackPositions(&attacker, &target);
	EXPECT_TRUE(positions.contains(BattleHex(95)));  // 相邻
	EXPECT_TRUE(positions.contains(BattleHex(94)));  // 同一行隔一格
	EXPECT_TRUE(positions.contains(BattleHex(98)));  // 另一侧隔一格
	EXPECT_FALSE(positions.contains(BattleHex(96)));
}
