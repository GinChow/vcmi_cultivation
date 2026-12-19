/*
 * CInkResearchWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowObject.h"
#include "../gui/CIntObject.h"

VCMI_LIB_NAMESPACE_BEGIN
class CGTownInstance;
struct CultivationResearch;
VCMI_LIB_NAMESPACE_END

/// 藏经阁 · 传承谱水墨整屏（概念图 inherit-tree-2026-12-19 第二、三轮，2026-12-19 · Claude），两种看法：
/// - 六派总谱：中心藏经阁与立项槽弧，六条辐条（线色 = 流派五行色）各五颗境界珠，外圈流派图标；
///   右栏是选中流派的境界轨、下一境三张分支卡、此境所得、立项条件、所需、用时，“展开竖谱”“立项”两键；
/// - 传承竖谱：左栏六派与立项槽，中栏五境 × 三分支（线色 = 分支：输出朱砂、抗伤石青、辅助石绿），右栏选中一境的详情与“立项”。
/// 点流派节点选中，再点一次进竖谱；竖谱里右键分支节点看那一境的分支弟子说明。
/// 研究规则照 CultivationLogic（逐境、藏经阁层数取全宗最高、修士境界、立项槽全宗合计、资源）；
/// 布局读 townWindows.json "research"."ink"（逻辑像素，按 1067×600 整屏摆）；没有这节时调用方照旧开原来的研究窗口。
class CInkResearchWindow final : public CWindowObject, public IMarketHolder
{
public:
	/// 有水墨布局时开水墨传承谱并返回 true；否则什么都不做
	static bool open(const CGTownInstance * town);

	explicit CInkResearchWindow(const CGTownInstance * town);
	~CInkResearchWindow();

	/// 宗门研究状态变了（立项、完成、进度）：整页重建
	void refresh();
	void updateResources() override;
	void activate() override;

private:
	enum class View { OVERVIEW, TREE };
	enum class NodeState { DONE, AVAILABLE, RUNNING, LOCKED };

	const CGTownInstance * town;
	View view = View::OVERVIEW;
	int selectedSchool = 0; ///< 流派序号（规则表下标）
	int selectedRealm = 1; ///< 竖谱选中的一境（1 炼气 … 5 化神）
	std::shared_ptr<bool> alive;

	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;

	std::function<void()> guarded(std::function<void()> action);

	/// 布局里 "schools" 的顺序（轮盘顺序：剑 符 兽 丹 体 法），对应规则表流派序号；规则表里没有的跳过
	std::vector<std::pair<int, const JsonNode *>> schoolOrder() const;
	const JsonNode & schoolNode(int school) const;
	int researched(int school) const;
	const CultivationResearch * running(int school) const;
	NodeState realmState(int school, int realm) const;
	/// 这一派眼下的总状态：研究中 > 可立项 > 已传 > 未及
	NodeState schoolState(int school) const;
	/// 下一境（已传尽时为 realmCount）
	int nextRealm(int school) const;
	int turnsLeft(const CultivationResearch & project) const;
	/// 估算在本城立项某境要多少回合
	int estimateTurns(int school, int realm) const;
	std::string statusLine(int school, bool compact = false) const;

	void selectSchool(int school);
	void build();
	void buildHeader();
	void buildResources();
	void buildOverview();
	void buildWheel();
	void buildOverviewPanel();
	void buildTree();
	void buildSchoolList();
	void buildSlots();
	void buildTreeNodes();
	void buildTreePanel();

	/// 立项条件（四项）；左上角坐标与列数取自 node
	void buildConditions(const JsonNode & node, int school, int realm, int columns);
	/// 所需资源：不够的标红并写持有数
	void buildCost(const JsonNode & node, int school, int realm);
	/// 用时：估算回合 + 组成 + 提示
	void buildTime(const JsonNode & panel, int school, int realm);
	void buildProgress(const JsonNode & node, const CultivationResearch & project);
	void buildPrimary(const JsonNode & node, int school, bool enabled);
	/// 节点：底盘、图标、雾、状态环、选中环（都按中心摆）
	void buildNode(const JsonNode & ringSet, const Point & center, int size, const JsonNode & icon, NodeState state, bool selected);
	void showBranchPopup(int school, int realm, int branch);
	void startResearch(int school);
};
