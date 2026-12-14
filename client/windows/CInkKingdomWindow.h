/*
 * CInkKingdomWindow.h, part of VCMI engine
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
class CGTownInstance;
class CArmedInstance;
VCMI_LIB_NAMESPACE_END

/// 水墨总览（概念图 19a、19b，2026-12-14 · Claude），整屏，左栏页签切换两页，右栏常驻“产业”：
/// - 修士页：每位修士一条（一页 4 条），头像、名字、流派境界、所在（城中驻守 / 来访，野外写地貌，没行动力转朱砂）、
///   四维、灵力与行动条、身上法宝（最多 9 件）、麾下 7 格、功法（最多 4 门，多的写“+N”）；
/// - 宗门页：每座宗门一条（一页 3 条），城景、名字与阵营印、大殿与城防几阶、驻守（修士头像与麾下）、来访修士、
///   每日灵石、可招（每级现可招与每周增长，没建的灰掉写“未建”）；
/// - 产业：每种资源的矿脉数、每日进项、库存，下写每日灵石收入与宗门数、修士数、日子。
/// 点一条选中，再点一次打开修士界面 / 宗门界面；回到本窗时整页重建。
/// 布局读 gameWindows.json "kingdom"."ink"（逻辑像素，按 1067×600 整屏摆）；没有这节时调用方照旧开原版。
class CInkKingdomWindow final : public CWindowObject
{
public:
	/// 有水墨布局时开水墨总览并返回 true；否则什么都不做
	static bool open();

	CInkKingdomWindow();
	~CInkKingdomWindow();

	/// 从修士 / 宗门界面回来：数据可能变了，整页重建
	void activate() override;

private:
	enum class Page { HEROES, TOWNS };

	Page page = Page::HEROES;
	int heroPage = 0;
	int townPage = 0;
	ObjectInstanceID selectedHero;
	ObjectInstanceID selectedTown;
	std::shared_ptr<bool> alive;

	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;

	std::function<void()> guarded(std::function<void()> action);

	void build();
	void buildHeader();
	void buildTabs();
	void buildHeroes();
	void buildHeroRow(const CGHeroInstance * hero, const Point & at, bool selected);
	void buildTowns();
	void buildTownRow(const CGTownInstance * town, const Point & at, bool selected);
	void buildArmy(const CArmedInstance * army, const JsonNode & node, const Point & at);
	void buildPager(int current, int pages, const std::function<void(int)> & turn);
	void buildEstate();
};
