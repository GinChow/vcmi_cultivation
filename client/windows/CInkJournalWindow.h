/*
 * CInkJournalWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowObject.h"
#include "../../lib/int3.h"
#include "../../lib/gameState/QuestInfo.h"
#include "../../lib/networkPacks/Component.h"

VCMI_LIB_NAMESPACE_BEGIN
class CGTownInstance;
VCMI_LIB_NAMESPACE_END

class CButton;

/// 水墨武侠行旅札记整屏（概念图 17，2026-12-14）。gameWindows.json 有 "journal"."ink" 时，任务日志与剧情纪事都改开这一页：
///  * 顶栏：返回、题字、一句“进行中 N · 已完成 M”；
///  * 左栏三页：进行中 / 已完成 / 纪事（没有条目的页是灰的）；
///  * 中栏按组列条目，组头是彩墨条（主线 / 宗门 / 悬赏 / 支线；已完成、纪事各一组），每行一个色点、名字、右边一句（步数、剩几日、进度）；
///    主线 = 地图胜利条件；宗门 = 修炼院在培养的批次、藏经阁在参悟的功法；悬赏 = 有期限的任务；支线 = 其余任务；
///  * 右栏：选中条目的题字与分组签、委托人、说明、目标（文字勾选行，任务则列出要交的东西）、期限或败局条件、奖励、位置小地图与一句方位；
///    右下“标在地图”（地图移过去并合上）与“前往”（修士设好去那里的路并合上；宗门条目进宗门，主线条目看剧情说明）。
/// 交互：点行选中，滚轮或 ↑ ↓ 换行，Esc / 回车合上。布局读 "journal"."ink"（整屏，逻辑像素），文字 vcmi.inkJournal.*。
class CInkJournalWindow final : public CWindowObject
{
public:
	enum class ETab { ACTIVE, DONE, EVENTS };

	/// 有水墨布局时开水墨页并返回 true；否则返回 false，调用方照旧开原版
	static bool open(ETab tab);
	/// 有水墨布局（gameWindows.json "journal"."ink"）
	static bool available();
	explicit CInkJournalWindow(ETab tab);
	~CInkJournalWindow();

	void keyPressed(EShortcut key) override;
	void wheelScrolled(int distance) override;

private:
	struct Entry
	{
		std::string kind;                ///< main / sect / bounty / side / done / event：决定分组、色点、分组签
		std::string title;
		std::string right;
		bool rightAlert = false;         ///< 右边那句用警示色（剩几日）
		std::string giverLabel;          ///< “委托” / “舆图” / “宗门”
		std::string giver;
		std::string description;
		std::vector<std::pair<std::string, bool>> goals;   ///< 文字目标与是否已达成
		std::vector<Component> goalComponents;             ///< 任务要交的东西（有时代替文字目标）
		std::string noteLabel;           ///< “期限” / “败局”
		std::string note;
		std::vector<Component> rewards;
		int3 tile = int3(-1, -1, -1);
		const CGTownInstance * town = nullptr;
		std::string place;               ///< 位置一句的地名
		bool longText = false;           ///< 纪事：说明占满目标区
	};

	ETab tab;
	std::vector<Entry> entries;
	int selected = -1;
	int listFirst = 0;                   ///< 中栏从第几项（组头和行都算一项）画起
	int doneCount = 0;
	int activeCount = 0;
	int eventCount = 0;
	std::shared_ptr<bool> alive;
	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;

	void collect();
	void collectActive();
	void collectDone();
	void collectEvents();
	Entry questEntry(const QuestInfo & info, const std::string & kind) const;
	void describeLocation(Entry & entry) const;

	void build();
	void buildNav();
	void buildList();
	void buildDetail();
	void select(int index);
	void deferred(std::function<void()> change);
	void markOnMap();
	void goThere();
};
