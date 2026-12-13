/*
 * CInkBackpackWindow.h, part of VCMI engine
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
class CArtifact;
class CArtifactInstance;
class CGHeroInstance;
VCMI_LIB_NAMESPACE_END

class CButton;

/// 水墨武侠储物袋整屏（概念图 04，2026-12-14）。gameWindows.json 有 "backpack"."ink" 时，修士界面的储物袋键改开这一页
/// （修士交换窗里的储物袋仍是原版，那里要两位修士的法器栏联动）。页面：
///  * 左栏：切换修士（上一位 / 下一位）、圆头像、名字、流派境界与武力体魄、全身立绘与身上九件（冠佩披衣履、兵副戒戒）、杂佩五格；
///  * 中栏：品级筛选（全部 / 凡器 / 灵器 / 宝器 / 仙器）、按部位分类的竖排页签（带件数）、8×6 格（格下写名，按品级分色）、
///    格数、翻页、三个整理键（按售价 / 按部位 / 按品级排）；
///  * 右栏：选中那件的详情（部位 · 品级、名、所属套装与已有件数、大图、部位 / 品级 / 套装 / 售价四格、功效说明、
///    套装各件、与身上同部位那件的对比、出处短文）、拆解 / 合炼 / 丢弃、主键“穿戴”或“卸下”与一句后果。
/// 交互是“点选 + 主键”：点格子或身上的法宝选中它（右键看原版说明），再点穿戴（同部位已有时互换，换下的回储物袋）或卸下。
/// 概念图里的“新”角标、锁、置顶、出售、交给没有数据或不在此处发生，不做；整理键按引擎现有的三种排序。
/// 布局读 gameWindows.json "backpack"."ink"（整屏，逻辑像素），各节点见 cpp 里各 buildXxx 的注释；文字 vcmi.inkBag.*。
class CInkBackpackWindow final : public CWindowObject, public IArtifactsHolder
{
public:
	/// 有水墨布局时开水墨页并返回 true；否则返回 false，调用方照旧开原版
	static bool open(const CGHeroInstance * hero);
	explicit CInkBackpackWindow(const CGHeroInstance * hero);
	~CInkBackpackWindow();
	/// 法器动了（穿戴、卸下、合炼、丢弃、排序回来）：按现有选择整页重建
	void updateArtifacts() override;

private:
	const CGHeroInstance * hero;
	int category = 0;                                   ///< 0 全部，1～9 兵刃、副器、冠、衣披、履、佩、戒、杂佩、杂物
	int grade = -1;                                     ///< -1 全部，0～3 凡器、灵器、宝器、仙器
	int page = 0;
	ArtifactPosition selected = ArtifactPosition::PRE_FIRST; ///< 选中的格（身上的槽或储物袋位置）
	std::shared_ptr<bool> alive;
	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::shared_ptr<CButton> mainButton;

	void build();
	void buildHero();
	void buildWorn();
	void buildFilters();
	void buildGrid();
	void buildDetail();

	/// 储物袋里按当前分类、品级筛出的位置
	std::vector<ArtifactPosition> filtered() const;
	/// 选中格里的法宝（没有返回 nullptr）
	const CArtifactInstance * selectedArtifact() const;
	/// 储物袋里这件穿到哪一格：先找空着的可穿槽，都占着时取第一个可互换的；穿不上返回 PRE_FIRST
	ArtifactPosition equipTarget(const CArtifactInstance * art) const;
	/// 热区 / 法器格点击：改选择（change）后整页重建；窗口已关则什么都不做（回调排在这一轮事件之后）
	std::function<void()> selecting(std::function<void()> change);
	void switchHero(int delta);
	void equipOrRemove();
	void assemble(bool doAssemble);
	void discard();
};
