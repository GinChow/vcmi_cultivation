/*
 * AttackShape.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "BattleHex.h"
#include "BattleHexArray.h"

namespace battle
{
	class Unit;
}

/// 修仙战斗：单位普攻的范围形状（2026-12-06 · Claude）。
///
/// 参照《侠客风云传》“施放距离 + 范围”的做法：一次普攻先定一个朝向（六角格六个方向之一，
/// 由玩家点的主目标决定），再按形状算出打到哪些格。形状由单位身上的 ATTACK_SHAPE 奖励给出：
///   addInfo 写形状名（single / around / line / fan），val 写长度（直线）或深度（扇形）。
/// 没有这个奖励的单位按原版规则：只打相邻一格的主目标。
/// 远程单位不用这个形状，射程走原版 SHOOTER + LIMITED_SHOOTING_RANGE。
///
/// 只伤敌军：形状覆盖到的友军不受伤（《战斗系统设定》S06 默认敌对伤害不伤友军）。
/// 只有被点中的主目标会反击，且要攻击者落在主目标自己的普攻够得着的范围里（设定 4.1）。
enum class EAttackShape : int8_t
{
	SINGLE, ///< 相邻单体：只打朝向上相邻的一格（原版近战）
	AROUND, ///< 周身：一次打身边一圈的全部敌人
	LINE,   ///< 直线贯穿：沿朝向打 size 格，线上敌人全挨打；单位不挡线，实体障碍、城墙、关着的城门截断
	FAN     ///< 扇形：以朝向为中线、左右各偏一个方向的 120° 扇面，深 size 格（size = 1 即前方三格）
};

class DLL_LINKAGE AttackShape
{
public:
	/// 判断某格会不会截断直线（由调用方按战场障碍给出）
	using BlockedPredicate = std::function<bool(const BattleHex &)>;

	EAttackShape kind = EAttackShape::SINGLE;
	/// 直线长度或扇形深度，至少 1
	int size = 1;

	AttackShape() = default;
	AttackShape(EAttackShape kind, int size);

	/// 读单位身上的 ATTACK_SHAPE 奖励（有多个时取覆盖最远的那个）；没有就是相邻单体
	static AttackShape of(const battle::Unit * unit);

	/// JSON 里的形状名 ↔ 形状；名字不认识时返回空
	static std::optional<EAttackShape> fromName(const std::string & name);
	static std::string toName(EAttackShape kind);

	/// 普攻最远能打到几格外（只有直线超过 1）
	int reach() const;
	/// 是否就是原版的相邻单体
	bool isPlain() const;

	/// 从 origin 朝 direction 出手时，形状覆盖的格子（不含 origin 自身）。
	/// 直线遇到 blocked 的格子就停（该格不算）；扇形、周身里 blocked 的格子直接剔除。
	BattleHexArray coveredHexes(const BattleHex & origin, BattleHex::EDir direction, const BlockedPredicate & blocked) const;

	/// target 能不能当从 origin 出手的主目标：直线要求在六个方向之一的同一条线上、reach 格之内且中间没被截断；
	/// 其余形状要求相邻。能就返回出手朝向。
	std::optional<BattleHex::EDir> directionTo(const BattleHex & origin, const BattleHex & target, const BlockedPredicate & blocked) const;

	/// 往 direction 走一格；出了战场返回空（不像 BattleHex::cloneInDirection(dir, false) 那样折到下一行）
	static std::optional<BattleHex> step(const BattleHex & from, BattleHex::EDir direction);
};
