/*
 * AttackShape.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "AttackShape.h"

#include "Unit.h"
#include "../bonuses/BonusParameters.h"
#include "../bonuses/BonusList.h"
#include "../bonuses/BonusSelector.h"

namespace
{
	/// 六角格的轴向坐标：a = x + y / 2，b = y。在这套坐标里六个方向都是固定位移，
	/// 走出战场也不会像偏移坐标那样折到相邻一行，扇形这类要绕圈走的形状才算得准。
	struct Axial
	{
		int a;
		int b;
	};

	Axial toAxial(const BattleHex & hex)
	{
		return { hex.getX() + hex.getY() / 2, hex.getY() };
	}

	std::optional<BattleHex> fromAxial(const Axial & pos)
	{
		const int y = pos.b;
		const int x = pos.a - y / 2;
		if(y < 0 || y >= GameConstants::BFIELD_HEIGHT || x < 0 || x >= GameConstants::BFIELD_WIDTH)
			return std::nullopt;
		return BattleHex(x, y);
	}

	/// 与 BattleHex::moveInDirection 一致的位移（奇数行在画面上右移半格）
	Axial offset(BattleHex::EDir direction)
	{
		switch(direction)
		{
			case BattleHex::TOP_LEFT:     return { -1, -1 };
			case BattleHex::TOP_RIGHT:    return {  0, -1 };
			case BattleHex::RIGHT:        return {  1,  0 };
			case BattleHex::BOTTOM_RIGHT: return {  1,  1 };
			case BattleHex::BOTTOM_LEFT:  return {  0,  1 };
			case BattleHex::LEFT:         return { -1,  0 };
			default:                      return {  0,  0 };
		}
	}

	Axial move(const Axial & from, BattleHex::EDir direction, int steps)
	{
		const Axial delta = offset(direction);
		return { from.a + delta.a * steps, from.b + delta.b * steps };
	}

	/// 顺时针转 turns 个方向（负数逆时针）；六个方向按 TOP_LEFT…LEFT 顺时针排列
	BattleHex::EDir rotate(BattleHex::EDir direction, int turns)
	{
		return static_cast<BattleHex::EDir>(((static_cast<int>(direction) + turns) % 6 + 6) % 6);
	}

	/// 形状大致覆盖几格，单位身上有多个形状时挑覆盖最大的
	int coverageWeight(const AttackShape & shape)
	{
		switch(shape.kind)
		{
			case EAttackShape::AROUND: return 6;
			case EAttackShape::LINE:   return shape.size;
			case EAttackShape::FAN:    return shape.size * (shape.size + 2); // 每圈 2r+1 格，累加
			default:                   return 1;
		}
	}
}

AttackShape::AttackShape(EAttackShape kind, int size)
	: kind(kind)
	, size(std::max(1, size))
{
}

AttackShape AttackShape::of(const battle::Unit * unit)
{
	AttackShape best;
	if(!unit)
		return best;

	static const std::string cachingString = "type_ATTACK_SHAPE";
	static const auto selector = Selector::type()(BonusType::ATTACK_SHAPE);
	const auto bonuses = unit->getBonuses(selector, cachingString);

	for(const auto & bonus : *bonuses)
	{
		const int code = bonus->parameters ? bonus->parameters->toNumber() : 0;
		if(code < static_cast<int>(EAttackShape::SINGLE) || code > static_cast<int>(EAttackShape::FAN))
			continue;

		AttackShape candidate(static_cast<EAttackShape>(code), bonus->val);
		if(coverageWeight(candidate) >= coverageWeight(best))
			best = candidate;
	}
	return best;
}

std::optional<EAttackShape> AttackShape::fromName(const std::string & name)
{
	static const std::map<std::string, EAttackShape> names = {
		{ "single", EAttackShape::SINGLE },
		{ "around", EAttackShape::AROUND },
		{ "line",   EAttackShape::LINE },
		{ "fan",    EAttackShape::FAN },
	};

	auto it = names.find(boost::algorithm::to_lower_copy(name));
	if(it == names.end())
		return std::nullopt;
	return it->second;
}

std::string AttackShape::toName(EAttackShape kind)
{
	switch(kind)
	{
		case EAttackShape::AROUND: return "around";
		case EAttackShape::LINE:   return "line";
		case EAttackShape::FAN:    return "fan";
		default:                   return "single";
	}
}

int AttackShape::reach() const
{
	return kind == EAttackShape::LINE ? size : 1;
}

bool AttackShape::isPlain() const
{
	return kind == EAttackShape::SINGLE;
}

std::optional<BattleHex> AttackShape::step(const BattleHex & from, BattleHex::EDir direction)
{
	if(!from.isValid() || direction < BattleHex::TOP_LEFT || direction > BattleHex::LEFT)
		return std::nullopt;
	return fromAxial(move(toAxial(from), direction, 1));
}

BattleHexArray AttackShape::coveredHexes(const BattleHex & origin, BattleHex::EDir direction, const BlockedPredicate & blocked) const
{
	BattleHexArray result;
	if(!origin.isValid())
		return result;

	const auto isBlocked = [&blocked](const BattleHex & hex)
	{
		return blocked && blocked(hex);
	};

	const Axial start = toAxial(origin);

	switch(kind)
	{
		case EAttackShape::AROUND:
		{
			for(auto dir : BattleHex::hexagonalDirections())
			{
				auto hex = fromAxial(move(start, dir, 1));
				if(hex && !isBlocked(*hex))
					result.insert(*hex);
			}
			break;
		}
		case EAttackShape::LINE:
		{
			for(int distance = 1; distance <= size; ++distance)
			{
				auto hex = fromAxial(move(start, direction, distance));
				if(!hex || isBlocked(*hex))
					break;
				result.insert(*hex);
			}
			break;
		}
		case EAttackShape::FAN:
		{
			// 第 r 圈：从左边线（朝向逆时针一格）上的角点出发，先往朝向顺时针一格的方向走 r 步到中线角点，
			// 再往顺时针两格的方向走 r 步到右边线角点，一共 2r + 1 格
			const auto leftEdge = rotate(direction, -1);
			const auto firstLeg = rotate(direction, 1);
			const auto secondLeg = rotate(direction, 2);
			for(int ring = 1; ring <= size; ++ring)
			{
				Axial cursor = move(start, leftEdge, ring);
				for(int i = 0; i <= 2 * ring; ++i)
				{
					auto hex = fromAxial(cursor);
					if(hex && !isBlocked(*hex))
						result.insert(*hex);
					cursor = move(cursor, i < ring ? firstLeg : secondLeg, 1);
				}
			}
			break;
		}
		default:
		{
			auto hex = fromAxial(move(start, direction, 1));
			if(hex && !isBlocked(*hex))
				result.insert(*hex);
			break;
		}
	}

	return result;
}

std::optional<BattleHex::EDir> AttackShape::directionTo(const BattleHex & origin, const BattleHex & target, const BlockedPredicate & blocked) const
{
	if(!origin.isValid() || !target.isValid() || origin == target)
		return std::nullopt;

	if(kind != EAttackShape::LINE)
	{
		const auto dir = BattleHex::mutualPosition(origin, target);
		if(dir == BattleHex::NONE)
			return std::nullopt;
		return dir;
	}

	const Axial start = toAxial(origin);
	for(auto dir : BattleHex::hexagonalDirections())
	{
		for(int distance = 1; distance <= size; ++distance)
		{
			auto hex = fromAxial(move(start, dir, distance));
			if(!hex)
				break;
			if(*hex == target)
				return dir;
			if(blocked && blocked(*hex))
				break;
		}
	}
	return std::nullopt;
}
