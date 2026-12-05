/*
 * BattleActionMenu.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../../lib/json/JsonNode.h"

class BattleInterface;
class CAnimation;
class Canvas;
class CStack;

/*
 * 修仙两步回合的行动菜单（2026-12-06 · Claude）。
 *
 * gameConfig 的 combat.splitMoveAndAction 打开时，一个单位的行动分两步：可以先走一段（走完还留在本次行动里），
 * 再从菜单里选主要行动；也可以不走、原地选。菜单在轮到己方单位时弹在它身后（攻方单位在左、守方单位在右），
 * 四个键竖排：
 *   攻击 —— 进入“原地出手”选目标（只能打站在原地够得着的敌人，攻击形状见 lib/battle/AttackShape.h），右键或 Esc 回到菜单；
 *   施法 —— 修士肉身打开功法谱施展功法，会法术的兵种进入兵种法术选目标；都不会时变灰；
 *   防御 —— 防御并结束本次行动；
 *   等待 —— 本轮稍后再行动；走过之后变灰（移动后不能等待）。
 * 攻击、施法、防御都是“出手”，出手即结束本次行动。原版的快捷操作照旧：点可走的格子就走，点敌人就走过去打。
 *
 * 外观读 battleWindow2.json "desk" 段里的 "actionMenu"（四枚键图，字烘焙在图里，帧序 常态 / 按下 / 禁用 / 悬停）；
 * 没有时按纯色块加字画。
 *
 * 画法同卷轴战报：GPU 合成时战场是单独一层、屏幕层在战场处挖洞，半透明的键边画在洞里会发黑，
 * 所以 GPU 合成时由战场层调 paintOnLayer 画，自己的 showAll 不画；软件渲染时自己画。
 */
class BattleActionMenu : public CIntObject
{
public:
	enum class EEntry
	{
		ATTACK,
		CAST,
		DEFEND,
		WAIT
	};

	/// 四个键按下后各做什么（由战斗窗给）
	struct Callbacks
	{
		std::function<void()> attack;
		std::function<void()> cast;
		std::function<void()> defend;
		std::function<void()> wait;
		/// 施法键能不能按（修士肉身能施功法，或兵种会法术）
		std::function<bool()> canCast;
	};

	/// config 是 "desk" 段里的 "actionMenu"（可为空）
	BattleActionMenu(BattleInterface & owner, const JsonNode & config, Callbacks callbacks);

	/// 菜单显示着、且点落在菜单上：战场不处理这一点的悬停和点击
	bool covers(const Point & position) const;

	/// GPU 合成时由战场层调用（屏幕坐标）
	void paintOnLayer(Canvas & to) const;

	void tick(uint32_t msPassed) override;
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
	void mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance) override;
	void clickPressed(const Point & cursorPosition) override;
	void clickReleased(const Point & cursorPosition) override;
	void clickCancel(const Point & cursorPosition) override;
	void hover(bool on) override;

private:
	struct Entry
	{
		EEntry id;
		std::string label;   ///< 没有键图时画的字
		std::string help;    ///< 悬停时状态栏的说明
		std::shared_ptr<CAnimation> image;
		std::function<void()> action;
		bool enabled = true;
		Rect area;           ///< 屏幕坐标
	};

	BattleInterface & owner;
	Callbacks callbacks;
	std::vector<Entry> entries;

	Point keySize = Point(72, 28);
	int gap = 3;
	int offset = 6;   ///< 离单位所占格子的水平间距
	int lift = 34;    ///< 菜单竖直中线比单位格子中线高多少（单位的身子画在格子上方）

	bool visible = false;
	int hoveredIndex = -1;
	int pressedIndex = -1;
	std::string statusText;

	/// 该不该显示：开了两步回合、轮到己方单位、不在布阵 / 施法选目标 / 原地出手选目标 / 托管里
	bool shouldShow(const CStack * stack) const;
	/// 按当前单位重算位置和各键能不能按
	void refresh();
	void layout(const CStack * stack);
	int entryAt(const Point & position) const;
	void setHovered(int index);
	void paint(Canvas & to) const;
	bool paintsOnLayer() const;
};
