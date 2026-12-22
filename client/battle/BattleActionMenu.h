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
 * gameConfig 的 combat.splitMoveAndAction 打开时，一个单位的行动分两步：可以先走（走完还留在本次行动里，出手前
 * 还能在这次行动的原范围里改走，Esc 走回出发格），再从菜单里选主要行动；也可以不走、原地选。
 * 菜单在轮到己方单位时弹在它身后（攻方单位在左、守方单位在右），四个键竖排：
 *   攻击 —— 进入“原地出手”选目标（只能打站在原地够得着的敌人，攻击形状见 lib/battle/AttackShape.h），右键或 Esc 回到菜单；
 *   施法 —— 修士肉身打开功法谱施展功法，会法术的兵种进入兵种法术选目标；都不会时变灰；
 *   防御 —— 防御并结束本次行动；
 *   等待 —— 本轮稍后再行动；走过之后变灰（移动后不能等待）。
 * 攻击、施法、防御都是“出手”，出手即结束本次行动。原版的快捷操作照旧：点可走的格子就走，点敌人就走过去打。
 * "actionMenu" 写了 "entries" 就按它排四个行动键（2026-12-21，用户定“攻击、功法、道具、待机”）：
 *   道具（item）—— 斗法中用随身法宝；法宝的主动效果还没做，先常灰，悬停写明尚未开放；
 *   没有 defend 的菜单里，待机（wait）兼管收尾：还能等就是等待（本轮稍后再行动），走过或已经等过就原地防守、
 *   结束本次行动，免得走完没有键可点。
 * 不写 "entries" 还是攻 / 法 / 守 / 待。
 * 布阵阶段换成两枚：下一队 / 结束布阵（书案上原来的防御、待机、布阵长键都去掉了，快捷键照旧）。
 * 还能走却没走就点“防御”，菜单换成确认：一枚“尚未移动”的题签 + 确认防守 / 返回（2026-12-07；Esc 也是返回，
 * 改走一步或轮到别人时自动收起）。快捷键 D 仍直接防御。
 *
 * 外观读 battleWindow2.json "desk" 段里的 "actionMenu"（键图，字烘焙在图里，帧序 常态 / 按下 / 禁用 / 悬停；
 * "key" 是四枚行动键的大小，"wideKey" 是布阵、确认那几枚宽键的大小）；没有键图时按纯色块加字画。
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
		ITEM,
		WAIT,
		TACTIC_NEXT,
		TACTIC_END,
		CONFIRM_NOTE,
		CONFIRM_DEFEND,
		CONFIRM_BACK
	};

	/// 四个键按下后各做什么（由战斗窗给）
	struct Callbacks
	{
		std::function<void()> attack;
		std::function<void()> cast;
		std::function<void()> defend;
		std::function<void()> wait;
		std::function<void()> tacticNext;
		std::function<void()> tacticEnd;
		/// 施法键能不能按（修士肉身能施功法，或兵种会法术）
		std::function<bool()> canCast;
	};

	/// config 是 "desk" 段里的 "actionMenu"（可为空）
	BattleActionMenu(BattleInterface & owner, const JsonNode & config, Callbacks callbacks);

	/// 菜单显示着、且点落在菜单上：战场不处理这一点的悬停和点击
	bool covers(const Point & position) const;

	/// Esc：正在确认防御就收起确认、回到行动键，返回 true；否则不动，返回 false
	bool cancelConfirm();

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
	/// 同一时刻只显示一组键
	enum class EGroup
	{
		ACTIONS,        ///< 攻 / 法 / 守 / 待，或 actionMenu.entries 列的几枚
		TACTICS,        ///< 布阵：下一队 / 结束布阵
		CONFIRM_DEFEND  ///< 没走就点了防御：尚未移动（题签）/ 确认防守 / 返回
	};

	struct Entry
	{
		EEntry id;
		EGroup group = EGroup::ACTIONS;
		std::string label;   ///< 没有键图时画的字
		std::string help;    ///< 悬停时状态栏的说明
		std::shared_ptr<CAnimation> image;
		std::function<void()> action;
		bool enabled = true;
		bool caption = false; ///< 只是题签：不能点、不响应悬停，只画常态帧
		bool shown = false;   ///< 属于当前显示的那一组
		Rect area;           ///< 屏幕坐标
	};

	BattleInterface & owner;
	Callbacks callbacks;
	std::vector<Entry> entries;

	Point keySize = Point(24, 24);
	Point wideKeySize = Point(58, 24);
	int gap = 1;
	int offset = 2;   ///< 离单位所占格子的水平间距
	int lift = 34;    ///< 菜单竖直中线比单位格子中线高多少（单位的身子画在格子上方）

	bool visible = false;
	/// 正在确认防御的单位（没有就是不在确认）
	std::optional<uint32_t> confirmingUnit;
	int hoveredIndex = -1;
	int pressedIndex = -1;
	std::string statusText;

	/// 该不该显示：开了两步回合、轮到己方单位（或布阵中）、不在施法选目标 / 原地出手选目标 / 托管里
	bool shouldShow(const CStack * stack) const;
	/// 菜单里没有“防御”键：待机兼管结束行动
	bool waitEndsTurn = false;
	/// 这个单位还能“等待”（本轮没等过、也没走过）
	static bool canWait(const CStack * stack);
	/// “待机”键：能等就等，否则（waitEndsTurn）原地防守结束行动
	void waitPressed();
	/// 按当前单位重算位置和各键能不能按
	void refresh();
	/// 当前该显示哪一组
	EGroup currentGroup(const CStack * stack) const;
	/// “防御”键：还能走却没走时先弹确认，否则直接防御
	void defendPressed();
	/// 这个单位本次行动还没走、而且走得动（没走就防御要确认）
	static bool couldStillMove(const CStack * stack);
	void layout(const CStack * stack);
	int entryAt(const Point & position) const;
	void setHovered(int index);
	void paint(Canvas & to) const;
	bool paintsOnLayer() const;
};
