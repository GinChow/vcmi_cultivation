/*
 * BattleUnitTurnReason.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

enum class BattleUnitTurnReason : int8_t
{
	/// Unit gained turn due to becoming first unit in turn queue
	TURN_QUEUE,
	/// Unit gained turn due to morale triggering
	MORALE,
	/// Unit (re)gained	turn due to hero casting a spell while this unit is active
	HERO_SPELLCAST,
	/// Unit gained turn due to casting a spell while having ability to cast spells without spending turn
	UNIT_SPELLCAST,
	/// Unit gained turn for automatic action, player can not select action for this unit
	AUTOMATIC_ACTION,
	/// 修仙两步回合（2026-12-06）：单位刚走完一段，留在本次行动里选主要行动（攻击 / 施法 / 防御），不能等待；
	/// 走的路上没触发任何东西时还能改走（见 CUnitState::walkOrigin）
	UNIT_WALKED,
	/// 修仙两步回合：走过的单位又走回了出发格（Esc 撤回或点回原位），恢复成刚轮到时的样子（又能等待），但不是新的一次行动
	UNIT_WALK_UNDONE
};
