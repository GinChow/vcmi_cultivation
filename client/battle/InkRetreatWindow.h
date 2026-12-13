/*
 * InkRetreatWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../windows/CWindowObject.h"

class BattleInterface;
class CButton;

/// 斗法里“遁走”“议和”的水墨确认框（概念图 41）。布局在 battleWindow2.json 的 "inkRetreat"（"flee" / "surrender" 两节），
/// 没有这节时 BattleWindow 照旧弹是否框。
/// 遁走：深墨框，题字、问句画在底图上；三行（修士 → 退出战场，麾下几队 → 全部失散，之后 → 可去客栈重招），
/// 一排变暗的麾下兵种头像压一道朱线；左“再战”右“遁走”。
/// 议和：浅纸框，“某某传话”、对方圆头像（野怪为最强那队的兵种头像）、对方的话（含价钱）、−价钱与现有灵石、两行后果；左“再战”右“议和 · 价钱”。
class InkRetreatWindow : public CWindowObject
{
public:
	enum class Mode { FLEE, SURRENDER };

	/// 布局里有这一节时才用水墨框
	static bool available(Mode mode);

	/// cost 只在议和时用；onConfirm 在点了“遁走” / “议和”关窗后调用
	InkRetreatWindow(BattleInterface & owner, Mode mode, int cost, std::function<void()> onConfirm);

private:
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::shared_ptr<CButton> cancelButton;
	std::shared_ptr<CButton> confirmButton;

	void buildFlee(BattleInterface & owner, const JsonNode & layout);
	void buildSurrender(BattleInterface & owner, const JsonNode & layout, int cost);
};
