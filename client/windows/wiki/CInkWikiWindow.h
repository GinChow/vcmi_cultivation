/*
 * CInkWikiWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../CWindowObject.h"
#include "WikiWindow.h"

class CLabel;
class CTextInput;
class CCreature;

/// 水墨武侠百科（概念图 29，2026-12-14 · Claude）。布局读 gameWindows.json "wiki"."ink"，整屏：
/// 左栏九类（名词、宗门、修士、兵种、妖兽、法宝、法术、功法、地形）与条数；中栏搜索框，
/// 兵种页是“流派 × 境界”网格（上排流派签筛选：全部看六流派各一格，选一个流派看它的三条分支），其余类是图标格子分页；
/// 右栏是选中条目的详情（形象、名字与签、数值、特性或说明、出处与点化后、上一条下一条）。
/// 只收修仙玩法的内容：修仙规则未启用、或要跳到的条目不在这里（原版兵种、模组说明等）时 open() 返回假，由调用方开原版百科。
class CInkWikiWindow : public CWindowObject
{
public:
	/// 左栏的类，顺序同布局 "categories"
	enum class Kind { GLOSSARY, SCHOOL, HERO, CREATURE, BEAST, ARTIFACT, SPELL, SKILL, TERRAIN, COUNT };

	struct Entry
	{
		Kind kind = Kind::GLOSSARY;
		int id = -1; ///< 兵种、修士、法宝、法术、功法、地形的序号；宗门是流派序号；名词是条目下标
		std::string key; ///< 实体 JSON 键（外部按 WikiEntryKey 跳转时对照）
		std::string name;
		std::string subtitle;
		std::string text; ///< 名词正文
		std::string search; ///< 搜索时比对的拼合文字
	};

	/// 能开水墨版就开并返回真；target 给了但不在水墨版收录范围里时返回假
	static bool open(std::optional<WikiEntryKey> target = std::nullopt);

	explicit CInkWikiWindow(std::optional<std::pair<Kind, int>> target);
	~CInkWikiWindow() override;

private:
	std::shared_ptr<bool> alive;
	std::array<std::vector<Entry>, static_cast<size_t>(Kind::COUNT)> entries;
	Kind category = Kind::CREATURE;
	std::array<int, static_cast<size_t>(Kind::COUNT)> selected{}; ///< 各类选中的条目下标（切类时保留）
	int page = 0;
	int school = 0; ///< 兵种页的流派签：0 全部
	std::string query;

	std::vector<std::shared_ptr<CIntObject>> parts; ///< 每次 build() 重建的件
	std::vector<std::shared_ptr<CIntObject>> fixedParts; ///< 常驻件（返回键）
	std::shared_ptr<CTextInput> searchInput;
	std::shared_ptr<CLabel> searchHint;

	/// 收集各类条目（构造时一次）
	void collect();
	/// 全部重建（切类、选条目、翻页、搜索后）
	void build();
	void buildCategories();
	void buildCreatureGrid();
	void buildTiles();
	void buildDetail();
	void detailCreature(const Entry & entry);
	void detailHero(const Entry & entry);
	void detailArtifact(const Entry & entry);
	void detailSpell(const Entry & entry);
	void detailSkill(const Entry & entry);
	void detailTerrain(const Entry & entry);
	void detailSchool(const Entry & entry);
	void detailGlossary(const Entry & entry);

	/// 当前类按搜索词筛过的条目下标
	std::vector<int> filtered() const;
	/// 选中某类的某条（下标为 entries 里的位置）
	void select(Kind kind, int index);
	/// 兵种按序号找条目下标（兵种、妖兽两类），找不到返回 {COUNT, -1}
	std::pair<Kind, int> findCreature(int creatureId) const;
	/// 点击回调统一延后到主线程下一轮执行（重建会销毁正在回调的按钮），窗口关了就不执行
	std::function<void()> guarded(std::function<void()> action);

	// 详情区的共用件
	/// 名字、印（sealKey 取布局 detail.seal.images 里的图，空则不画印、说明左移）、说明
	void addTitle(const std::string & title, const std::string & sealKey, const std::string & caption);
	void addStats(const std::vector<std::pair<std::string, std::string>> & stats);
	/// 特性（名 + 说明）逐条排，后面接一段正文；超出区域的截断，右键看全文
	void addTraits(const std::string & heading, const std::vector<std::pair<std::string, std::string>> & traits, const std::string & body);
	void addCreatureCard(const JsonNode & node, const std::string & heading, const CCreature * creature, const std::string & line);
	void addNavButtons(const std::string & prevText, std::function<void()> prev, const std::string & nextText, std::function<void()> next);
	void addFigureIcon(std::shared_ptr<IImage> image, int frameGrade = -1);
};
