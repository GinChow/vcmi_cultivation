/*
 * CInkSpellWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowObject.h"
#include "../../lib/constants/EntityIdentifiers.h"

VCMI_LIB_NAMESPACE_BEGIN
class CGHeroInstance;
class CSpell;
VCMI_LIB_NAMESPACE_END

class CButton;
class CPlayerInterface;

/// 水墨武侠功法玉册整屏（概念图 16，2026-12-14）。gameWindows.json 有 "spellbook"."ink" 时，大地图、斗法、修士界面、
/// 宗门里打开功法玉册都改开这一页（斗法快捷栏“选一门功法填进格子”仍用旧书，那里要“显示全部功法”的勾选）。页面：
///  * 顶栏：返回、题字、修士与场合（斗法第几轮 / 行旅日期 / 宗门中），右上灵力 现有 / 上限；
///  * 左栏：圆头像、名字、流派境界，火风水土四系造诣（级别与本页签里的门数），点一行即只看该系（再点回到全部）；
///  * 中栏：斗法 / 行旅页签（带门数）、全 / 火 / 风 / 水 / 土 筛选签、每页 8 行的功法列表（品级框图标、名、系别 · 造诣 · 一句说明、灵力），翻页；
///  * 右栏：选中那门的大图、名、标签、造诣说明、本级说明、四级对照表（未修 / 初级 / 中级 / 高级，伤害类写各级伤害）与各级灵力、
///    范围六角图与作用对象、灵力消耗 / 次数 / 预计伤害或功法威力、此刻能否施展的一句；右下“合上”“施展”。
/// 交互：点一行选中（右键看原版说明），双击或数字键 1～8 直接施展；← → 翻页，↑ ↓ 换选，A / C / Tab 换页签。
/// 施展规则同旧书：斗法功法只在斗法中、行旅功法只在自己回合的大地图上，宗门里只能看；灵力不够或此刻施展不了时“施展”变灰并写明原因。
/// 布局读 gameWindows.json "spellbook"."ink"（整屏，逻辑像素），各节点见 cpp 里各 buildXxx 的注释；文字 vcmi.inkSpell.*。
class CInkSpellWindow final : public CWindowObject
{
public:
	/// 有水墨布局时开水墨页并返回 true；否则返回 false，调用方照旧开原版
	static bool open(const CGHeroInstance * hero, CPlayerInterface * owner, bool battleTab);
	/// 打开功法玉册：有水墨布局开水墨页，否则开原版法术书（各处“打开法术书”都走这里）
	static void show(const CGHeroInstance * hero, CPlayerInterface * owner, bool battleTab);
	/// 这位修士在斗法（battle）或行旅页有没有功法；开窗前选页用
	static bool hasSpells(const CGHeroInstance * hero, bool battle);
	CInkSpellWindow(const CGHeroInstance * hero, CPlayerInterface * owner, bool battleTab);
	~CInkSpellWindow();

	void keyPressed(EShortcut key) override;
	void wheelScrolled(int distance) override;

private:
	const CGHeroInstance * hero;
	CPlayerInterface * owner;
	bool battleTab;                                ///< true 斗法页签，false 行旅页签
	/// 功法模式（修仙英雄 + 布局有 "technique" 节，P5 第二轮 2026-12-15）：不画四系造诣、筛选签、“诸系”“一阶”标签和四级对照，
	/// 右栏改写灵力、冷却、射程、作用（取自法术 battleEffects.technique），斗法功法的范围图按功法半径画
	bool techniqueMode = false;
	SpellSchool school = SpellSchool::ANY;         ///< 筛选：ANY 全部，否则只看这一系
	int page = 0;
	SpellID selected = SpellID::NONE;
	SpellID lastClicked = SpellID::NONE;           ///< 双击判定：上次点的那门与时刻
	uint64_t lastClickTime = 0;
	std::shared_ptr<bool> alive;
	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::shared_ptr<CButton> castButton;

	void build();
	void buildHero();
	void buildTabs();
	void buildList();
	void buildDetail();

	/// 本修士在某页签（斗法 / 行旅）里能用的功法，按某系筛（ANY 不筛），按阶、系、名排好
	std::vector<const CSpell *> spellList(bool battle, SpellSchool filter) const;
	/// 当前页签与筛选下的列表
	std::vector<const CSpell *> currentList() const;
	const CSpell * selectedSpell() const;
	/// 某系造诣 0～3（未修 / 初级 / 中级 / 高级），算上“诸系”加成
	int schoolLevel(SpellSchool which) const;
	/// 此刻施展不了的原因；能施展时返回空
	std::string castProblem(const CSpell * spell) const;
	/// 点中某门：已选中且在双击间隔内就施展，否则改选
	void clickSpell(const CSpell * spell);
	/// 选中并施展（施展不了时只改选、让右栏写明原因）
	void castSpell(const CSpell * spell);
	void switchTab(bool battle);
	void movePage(int delta);
	void moveSelection(int delta);
	/// 记下页签与筛选、页码（下次打开接着看）
	void saveState() const;
	/// 热区回调：窗口还在才改状态并整页重建（CInkHotspot 的回调排在这一轮事件之后）
	std::function<void()> selecting(std::function<void()> change);
};
