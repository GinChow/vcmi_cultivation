/*
 * CInkJournalWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkJournalWindow.h"

#include "CMessage.h"
#include "InfoWindows.h"
#include "InkTownWidgets.h"
#include "../CPlayerInterface.h"
#include "../PlayerLocalState.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/AdventureMapInterface.h"
#include "../adventureMap/AdventureOptions.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../mapView/MapView.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/callback/Calendar.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/gameState/ScenarioEventJournalEntry.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/Quest.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/pathfinder/CGPathNode.h"
#include "../../lib/rewardable/Configuration.h"
#include "../../lib/mapObjects/CRewardableObject.h"
#include "../../lib/rewardable/Reward.h"
#include "../../lib/CCreatureHandler.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
/// 行旅札记水墨布局：gameWindows.json "journal"."ink"（概念图 17，整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["journal"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkJournal." + key);
}

/// 文字条目里的 %s / %d 依次填（MetaString 规则：两类各按出现顺序）
std::string format(const std::string & key, const std::vector<std::string> & strings, const std::vector<int> & numbers = {})
{
	MetaString text = MetaString::createFromRawString(inkText(key));
	for(const auto & s : strings)
		text.replaceRawString(s);
	for(int n : numbers)
		text.replaceNumber(n);
	return text.toString(&GAME->translator());
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(std::lround(node.Float())) : fallback;
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & offset = Point(), const JsonNode & colorNode = JsonNode())
{
	const Point at = Point(number(node["x"]), number(node["y"])) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], ETextAlignment::TOPLEFT),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

int textWidth(EFonts font, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
}

/// 一行放不下时按字裁掉（碑楷没有省略号字形，直接裁）
std::string fitWidth(EFonts font, const std::string & text, int width)
{
	const auto fontPtr = ENGINE->renderHandler().loadFont(font);
	if(static_cast<int>(fontPtr->getStringWidth(text)) <= width)
		return text;
	std::string result;
	size_t i = 0;
	while(i < text.size())
	{
		const size_t len = std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(text[i]));
		const std::string next = result + text.substr(i, len);
		if(static_cast<int>(fontPtr->getStringWidth(next)) > width)
			break;
		result = next;
		i += len;
	}
	return result;
}

/// 第几日（从 0 起）写成“第 M 月 W 周 D 日”的三个数
std::array<int, 3> calendarOf(int day)
{
	day = std::max(0, day);
	return {day / 28 + 1, day % 28 / 7 + 1, day % 7 + 1};
}

/// 条目在中栏里的一项：组头或一行
struct ListItem
{
	int entry = -1;     ///< 行：entries 下标；组头为 -1
	std::string kind;
	int count = 0;      ///< 组头：这组几条
};

std::vector<ListItem> listItems(const std::vector<std::string> & kinds)
{
	std::vector<ListItem> items;
	for(size_t i = 0; i < kinds.size(); ++i)
	{
		if(i == 0 || kinds[i] != kinds[i - 1])
		{
			ListItem header;
			header.kind = kinds[i];
			header.count = static_cast<int>(std::count(kinds.begin(), kinds.end(), kinds[i]));
			items.push_back(header);
		}
		ListItem row;
		row.entry = static_cast<int>(i);
		row.kind = kinds[i];
		items.push_back(row);
	}
	return items;
}
}

bool CInkJournalWindow::available()
{
	return inkLayout().isStruct();
}

bool CInkJournalWindow::open(ETab tab)
{
	if(!available())
		return false;
	ENGINE->windows().createAndPushWindow<CInkJournalWindow>(tab);
	return true;
}

CInkJournalWindow::CInkJournalWindow(ETab tab)
	: CWindowObject(WidgetLayout::windowOptions(inkLayout()["window"], PLAYER_COLORED), ImagePath::fromJson(inkLayout()["background"]))
	, tab(tab)
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	addUsedEvents(KEYBOARD | WHEEL);
	const JsonNode & layout = inkLayout();

	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]),
		CButton::tooltip(inkText("back")), [this](){ close(); }, EShortcut::GLOBAL_CANCEL));

	collect();
	build();
}

CInkJournalWindow::~CInkJournalWindow()
{
	*alive = false;
}

void CInkJournalWindow::deferred(std::function<void()> change)
{
	// 排到这一轮事件之后再跑：按钮回调里整页重建会删掉按钮自己
	std::weak_ptr<bool> token = alive;
	ENGINE->dispatchMainThread([this, token, change]()
	{
		if(auto live = token.lock(); live && *live)
		{
			change();
			build();
		}
	});
}

// ---------------------------------------------------------------- 条目

void CInkJournalWindow::collect()
{
	// 三页的条数都要（顶栏那句和左栏灰不灰），当前页的条目留在 entries
	collectDone();
	doneCount = static_cast<int>(entries.size());
	collectEvents();
	eventCount = static_cast<int>(entries.size());
	collectActive();
	activeCount = static_cast<int>(entries.size());
	if(tab == ETab::DONE)
		collectDone();
	else if(tab == ETab::EVENTS)
		collectEvents();
	selected = entries.empty() ? -1 : 0;
	listFirst = 0;
}

void CInkJournalWindow::describeLocation(Entry & entry) const
{
	const CGHeroInstance * hero = GAME->interface()->localState->getCurrentHero();
	if(!entry.tile.isValid() || !hero)
		return;
	const int3 from = hero->visitablePos();
	const int dx = entry.tile.x - from.x;
	const int dy = entry.tile.y - from.y;
	std::string dir;
	if(std::abs(dy) * 2 >= std::abs(dx))
		dir += dy < 0 ? "n" : "s";
	if(std::abs(dx) * 2 >= std::abs(dy))
		dir += dx < 0 ? "w" : "e";
	if(dx == 0 && dy == 0)
		dir = "here";

	CGPath path;
	const auto paths = GAME->interface()->getPathsInfo(hero);
	if(paths && paths->getPath(path, entry.tile) && !path.nodes.empty())
	{
		const int steps = static_cast<int>(path.nodes.size()) - 1;
		const int days = path.lastNode().turns + 1;
		if(entry.right.empty())
			entry.right = format("steps", {inkText("dir." + dir)}, {steps});
		entry.place = entry.place.empty() ? format("stepsDays", {inkText("dir." + dir)}, {steps, days})
			: entry.place + inkText("separator") + format("stepsDays", {inkText("dir." + dir)}, {steps, days});
	}
	else if(entry.right.empty())
		entry.right = inkText("unknown");
}

CInkJournalWindow::Entry CInkJournalWindow::questEntry(const QuestInfo & info, const std::string & kind) const
{
	auto * cb = GAME->interface()->cb.get();
	const Quest * quest = info.getQuest(cb);
	const auto * object = info.getObject(cb);
	Entry entry;
	entry.kind = kind;

	// 名字：同任务日志（%s 填发布人或任务所在物件名）
	MetaString text;
	quest->getQuestlogText(cb, text, false);
	std::string giver;
	if(info.hasObjectInstance())
	{
		const auto * source = object ? object->asQuestSource() : nullptr;
		giver = source ? source->getQuestGiverName() : "";
		if(!giver.empty())
		{
			MetaString toSeer;
			toSeer.appendTextID("core.genrltxt.347");
			toSeer.replaceTextID(giver);
			text.replaceRawString(toSeer.toString(&GAME->translator()));
			giver = GAME->translator().translate(giver);
		}
		else if(object)
			text.replaceRawString(object->getObjectName().toString(&GAME->translator()));
	}
	entry.title = text.toString(&GAME->translator());
	entry.giverLabel = inkText("giver");
	entry.giver = !giver.empty() ? giver : (object ? object->getObjectName().toString(&GAME->translator()) : std::string());

	MetaString visit;
	quest->getVisitText(cb, visit, entry.goalComponents, true);
	entry.description = visit.toString(&GAME->translator());

	const int today = cb->getCalendar().getCurrentDay();
	if(quest->lastDay >= 0 && !quest->isCompleted)
	{
		const auto date = calendarOf(quest->lastDay);
		const int left = std::max(0, quest->lastDay - today + 1);
		entry.noteLabel = inkText("deadline");
		entry.note = format("deadlineText", {}, {date[0], date[1], date[2], left});
		entry.right = format("daysLeft", {}, {left});
		entry.rightAlert = true;
	}
	if(quest->isCompleted)
		entry.right = inkText("doneRight");

	// 奖励：任务来源物件给的东西（先知小屋）
	if(const auto * rewardable = dynamic_cast<const CRewardableObject *>(object))
	{
		const CGHeroInstance * hero = GAME->interface()->localState->getCurrentHero();
		for(const auto & visitInfo : rewardable->configuration.info)
		{
			visitInfo.reward.loadComponents(entry.rewards, hero);
			if(!entry.rewards.empty())
				break;
		}
	}

	if(object)
	{
		entry.tile = object->visitablePos();
		entry.place = object->getObjectName().toString(&GAME->translator());
	}
	describeLocation(entry);
	return entry;
}

void CInkJournalWindow::collectActive()
{
	entries.clear();
	auto * cb = GAME->interface()->cb.get();
	const auto * header = cb->getMapHeader();

	// 主线：地图的胜利条件，败局条件写在期限那行
	Entry main;
	main.kind = "main";
	main.title = header->victoryMessage.toString(&GAME->translator());
	main.giverLabel = inkText("map");
	main.giver = header->name.toString(&GAME->translator());
	main.description = header->description.toString(&GAME->translator());
	main.goals.emplace_back(main.title, false);
	main.noteLabel = inkText("defeat");
	main.note = header->defeatMessage.toString(&GAME->translator());
	entries.push_back(main);

	// 宗门：修炼院在培养的批次、藏经阁在参悟的功法（同大地图行旅栏）
	const auto rules = CultivationRules::get(cb->getSettings());
	for(const auto * town : GAME->interface()->localState->getOwnedTowns())
	{
		const std::string townName = GAME->translator().translate(town->getNameTextID());
		for(const auto & batch : town->cultivation.batches)
		{
			Entry entry;
			entry.kind = "sect";
			MetaString text = MetaString::createFromTextID("vcmi.inkHud.quest.train");
			text.replaceRawString(townName);
			text.replaceRawString(batch.target.toCreature()->getNamePluralTranslated());
			entry.title = text.toString(&GAME->translator());
			entry.right = batch.stagePaid ? format("daysLeft", {}, {batch.turnsLeft}) : LIBRARY->generaltexth->translate("vcmi.inkHud.paused");
			entry.giverLabel = inkText("sect");
			entry.giver = townName;
			entry.description = inkText("trainDesc");
			const std::string current = batch.current.hasValue() ? batch.current.toCreature()->getNamePluralTranslated() : std::string();
			entry.goals.emplace_back(format("trainEnter", {current}, {batch.count}), true);
			entry.goals.emplace_back(batch.stagePaid ? format("trainStage", {}, {batch.turnsLeft}) : inkText("trainPaused"), false);
			entry.goals.emplace_back(format("trainDone", {batch.target.toCreature()->getNamePluralTranslated(), townName}), false);
			entry.town = town;
			entry.tile = town->visitablePos();
			entry.place = townName;
			describeLocation(entry);
			entries.push_back(entry);
		}
	}
	if(const PlayerState * player = cb->getPlayerState(GAME->interface()->playerID, false))
	{
		for(const auto & project : player->cultivation.projects)
		{
			const auto * school = rules->school(project.school);
			if(!school)
				continue;
			Entry entry;
			entry.kind = "sect";
			MetaString text = MetaString::createFromTextID("vcmi.inkHud.quest.research");
			text.replaceRawString(school->name);
			text.replaceRawString(LIBRARY->generaltexth->translate("vcmi.inkHud.realm." + std::to_string(project.realm)));
			entry.title = text.toString(&GAME->translator());
			entry.right = std::to_string(std::clamp(project.progress / 100, 0, 100)) + "%";
			entry.giverLabel = inkText("sect");
			entry.description = format("researchDesc", {school->name});
			entry.goals.emplace_back(format("researchProgress", {}, {std::clamp(project.progress / 100, 0, 100)}), false);
			if(const auto * town = cb->getTown(project.town))
			{
				entry.town = town;
				entry.giver = GAME->translator().translate(town->getNameTextID());
				entry.tile = town->visitablePos();
				entry.place = entry.giver;
				describeLocation(entry);
			}
			entries.push_back(entry);
		}
	}

	// 悬赏（有期限）在前，支线在后
	std::vector<Entry> bounty;
	std::vector<Entry> side;
	for(const auto & info : cb->getMyQuests())
	{
		if(!info.isDisplayable(cb))
			continue;
		const Quest * quest = info.getQuest(cb);
		if(!quest || quest->isCompleted)
			continue;
		if(quest->lastDay >= 0)
			bounty.push_back(questEntry(info, "bounty"));
		else
			side.push_back(questEntry(info, "side"));
	}
	entries.insert(entries.end(), bounty.begin(), bounty.end());
	entries.insert(entries.end(), side.begin(), side.end());
}

void CInkJournalWindow::collectDone()
{
	entries.clear();
	auto * cb = GAME->interface()->cb.get();
	for(const auto & info : cb->getMyQuests())
	{
		if(!info.isDisplayable(cb))
			continue;
		const Quest * quest = info.getQuest(cb);
		if(!quest || !quest->isCompleted)
			continue;
		Entry entry = questEntry(info, "done");
		entry.right = inkText("doneRight");
		entries.push_back(entry);
	}
}

void CInkJournalWindow::collectEvents()
{
	entries.clear();
	// 新的在前
	const auto journal = GAME->interface()->cb->getMyScenarioEventJournal();
	for(auto it = journal.rbegin(); it != journal.rend(); ++it)
	{
		Entry entry;
		entry.kind = "event";
		const auto date = calendarOf(static_cast<int>(it->day) - 1);
		const std::string dateText = format("date", {}, {date[0], date[1], date[2]});
		entry.description = it->message.toString(&GAME->translator());
		// 行名：说明的第一句
		std::string first = entry.description;
		for(const char * stop : {"\n", "。", "！", "？"})
		{
			const auto at = first.find(stop);
			if(at != std::string::npos)
				first = first.substr(0, at);
		}
		entry.title = first.empty() ? dateText : first;
		entry.right = dateText;
		entry.giverLabel = inkText("when");
		entry.giver = dateText;
		entry.rewards = it->components;
		entry.tile = it->location;
		entry.longText = true;
		describeLocation(entry);
		entry.right = dateText;
		entries.push_back(entry);
	}
}

// ---------------------------------------------------------------- 画面

void CInkJournalWindow::build()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	const JsonNode & layout = inkLayout();
	parts.push_back(label(layout["subtitle"], format("subtitle", {}, {activeCount, doneCount})));
	buildNav();
	buildList();
	buildDetail();
	redraw();
}

void CInkJournalWindow::buildNav()
{
	const JsonNode & nav = inkLayout()["nav"];
	const auto & tabs = nav["tabs"].Vector();
	const int counts[] = {activeCount, doneCount, eventCount};
	for(size_t i = 0; i < tabs.size() && i < 3; ++i)
	{
		const ETab which = static_cast<ETab>(i);
		const bool on = which == tab;
		const Point at = WidgetLayout::point(nav, Point()) + Point(0, static_cast<int>(i) * number(nav["step"]));
		auto button = std::make_shared<CButton>(at, AnimationPath::fromJson(tabs[i][on ? "on" : "off"]),
			CButton::tooltip(inkText("tab." + std::to_string(i))), [this, which]()
			{
				deferred([this, which]()
				{
					tab = which;
					collect();
				});
			});
		button->block(!on && counts[i] == 0);
		parts.push_back(button);
	}
}

void CInkJournalWindow::buildList()
{
	const JsonNode & list = inkLayout()["list"];
	const JsonNode & headerNode = list["header"];
	const JsonNode & rowNode = list["row"];
	const int x = number(list["x"]);
	const int bottom = number(list["bottom"]);
	int y = number(list["y"]);

	if(entries.empty())
	{
		parts.push_back(label(list["empty"], inkText("empty." + std::to_string(static_cast<int>(tab)))));
		return;
	}

	std::vector<std::string> kinds;
	for(const auto & entry : entries)
		kinds.push_back(entry.kind);
	const auto items = listItems(kinds);
	listFirst = std::clamp(listFirst, 0, std::max(0, static_cast<int>(items.size()) - 1));

	for(size_t k = listFirst; k < items.size(); ++k)
	{
		const ListItem & item = items[k];
		const bool header = item.entry < 0;
		const int height = number(header ? headerNode["h"] : rowNode["h"]);
		if(y + height > bottom)
			break;
		if(header)
		{
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(headerNode["images"][item.kind]), x, y));
			parts.push_back(label(headerNode["count"], std::to_string(item.count), Point(x, y)));
			y += number(headerNode["step"]);
			continue;
		}

		const Entry & entry = entries[item.entry];
		const bool on = item.entry == selected;
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(on ? rowNode["selected"] : rowNode["image"]), x, y));
		const JsonNode & dot = rowNode["dots"][entry.kind];
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(dot), x + number(rowNode["dot"]["x"]), y + number(rowNode["dot"]["y"])));
		const JsonNode & textNode = rowNode["text"];
		const EFonts font = WidgetLayout::font(textNode["font"], FONT_SMALL);
		parts.push_back(label(textNode, fitWidth(font, entry.title, number(textNode["maxWidth"], 190)), Point(x, y),
			on ? textNode["selectedColor"] : textNode["color"]));
		const JsonNode & rightNode = rowNode["right"];
		parts.push_back(label(rightNode, fitWidth(WidgetLayout::font(rightNode["font"], FONT_TINY), entry.right, number(rightNode["maxWidth"], 90)), Point(x, y),
			entry.rightAlert ? rightNode["alertColor"] : rightNode["color"]));
		const int index = item.entry;
		parts.push_back(std::make_shared<CInkHotspot>(Rect(x, y, number(list["w"]), height), [this, index](){ select(index); }, nullptr, entry.title));

		y += number(rowNode["step"]);
		if(k + 1 < items.size() && items[k + 1].entry < 0)
			y += number(list["groupGap"]);
	}
}

void CInkJournalWindow::buildDetail()
{
	const JsonNode & layout = inkLayout();
	const JsonNode & detail = layout["detail"];
	const Entry * entry = selected >= 0 && selected < static_cast<int>(entries.size()) ? &entries[selected] : nullptr;

	auto addButton = [this](const JsonNode & node, const AnimationPath & image, const std::string & hint, std::function<void()> onClick, bool enabled)
	{
		auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point()), image, CButton::tooltip(hint), onClick);
		button->block(!enabled);
		parts.push_back(button);
	};
	const bool canMark = entry && entry->tile.isValid();
	addButton(layout["mark"], AnimationPath::fromJson(layout["mark"]["image"]), inkText("markHint"), [this](){ markOnMap(); }, canMark);
	const bool isMain = entry && entry->kind == "main";
	const bool canGo = entry && (isMain || entry->town || (entry->tile.isValid() && GAME->interface()->localState->getCurrentHero()));
	addButton(layout["go"], AnimationPath::fromJson(layout["go"][isMain ? "detailImage" : "image"]), inkText(isMain ? "detailHint" : "goHint"), [this](){ goThere(); }, canGo);

	if(!entry)
		return;

	// 题字（太长换小一号的毛笔字，再长就裁）与分组签
	const JsonNode & titleNode = detail["title"];
	const int titleMax = number(titleNode["maxWidth"], 400);
	EFonts titleFont = WidgetLayout::font(titleNode["font"], FONT_BIG);
	if(textWidth(titleFont, entry->title) > titleMax)
		titleFont = WidgetLayout::font(titleNode["smallFont"], FONT_MEDIUM);
	const std::string titleText = fitWidth(titleFont, entry->title, titleMax);
	const Point titleAt = WidgetLayout::point(titleNode, Point());
	const int titleDy = titleFont == WidgetLayout::font(titleNode["font"], FONT_BIG) ? 0 : number(titleNode["smallDy"]);
	parts.push_back(std::make_shared<CLabel>(titleAt.x, titleAt.y + titleDy, titleFont, ETextAlignment::TOPLEFT, WidgetLayout::color(titleNode["color"], Colors::WHITE), titleText));
	const JsonNode & tagNode = detail["tag"];
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(tagNode["images"][entry->kind]),
		titleAt.x + textWidth(titleFont, titleText) + number(tagNode["gap"]), number(tagNode["y"])));

	// 委托人
	const JsonNode & giverNode = detail["giver"];
	const bool hasGiver = !entry->giver.empty();
	if(hasGiver)
	{
		parts.push_back(label(giverNode["label"], entry->giverLabel));
		parts.push_back(label(giverNode["name"], fitWidth(WidgetLayout::font(giverNode["name"]["font"], FONT_SMALL), entry->giver, number(giverNode["name"]["maxWidth"], 500))));
	}

	// 说明（纪事占满目标区）
	const JsonNode & descNode = detail["description"];
	Rect descRect = WidgetLayout::rect(entry->longText ? detail["long"] : descNode, Rect());
	if(!hasGiver && !entry->longText)
	{
		descRect.y = number(descNode["yNoGiver"]);
		descRect.h += number(descNode["y"]) - descRect.y;
	}
	// 只画放得下的整行；放不下时末行收尾，右键说明区看全文
	const EFonts descFont = WidgetLayout::font(descNode["font"], FONT_SMALL);
	const int lineHeight = std::max<int>(1, ENGINE->renderHandler().loadFont(descFont)->getLineHeight());
	const size_t maxLines = std::max(1, descRect.h / lineHeight);
	auto lines = CMessage::breakText(entry->description, descRect.w, descFont);
	const bool overflow = lines.size() > maxLines;
	if(overflow)
	{
		lines.resize(maxLines);
		lines.back() = fitWidth(descFont, lines.back(), descRect.w - textWidth(descFont, inkText("more"))) + inkText("more");
	}
	std::string shown;
	for(const auto & line : lines)
		shown += (shown.empty() ? "" : "\n") + line;
	parts.push_back(std::make_shared<CMultiLineLabel>(Rect(descRect.x, descRect.y, descRect.w, static_cast<int>(maxLines) * lineHeight), descFont,
		ETextAlignment::TOPLEFT, WidgetLayout::color(descNode["color"], Colors::WHITE), shown));
	if(overflow)
	{
		const std::string full = entry->description;
		parts.push_back(std::make_shared<CInkHotspot>(descRect, nullptr, [full](){ CRClickPopup::createAndPush(full); }, inkText("moreHint")));
	}

	const JsonNode & rules = detail["rules"];
	const JsonNode & labels = detail["labels"];
	if(!entry->longText)
	{
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rules["image"]), number(rules["x"]), number(rules["y"][0])));
		parts.push_back(label(labels["goals"], inkText("goals")));

		// 目标：文字勾选行，或要交的东西
		const JsonNode & goals = detail["goals"];
		if(!entry->goalComponents.empty())
		{
			std::vector<std::shared_ptr<CComponent>> widgets;
			for(const auto & component : entry->goalComponents)
				widgets.push_back(std::make_shared<CComponent>(component, CComponent::small));
			auto box = std::make_shared<CComponentBox>(std::move(widgets), WidgetLayout::rect(goals["components"], Rect()));
			box->setTextColor(WidgetLayout::color(goals["text"]["color"], Colors::WHITE));
			parts.push_back(box);
		}
		else
		{
			const Point first = WidgetLayout::point(goals, Point());
			const JsonNode & goalText = goals["text"];
			const bool allDone = entry->kind == "done";
			for(size_t i = 0; i < entry->goals.size() && i < 3; ++i)
			{
				const bool done = allDone || entry->goals[i].second;
				const Point at = first + Point(0, static_cast<int>(i) * number(goals["step"]));
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(done ? goals["boxDone"] : goals["box"]), at.x, at.y + number(goals["boxDy"])));
				const EFonts font = WidgetLayout::font(goalText["font"], FONT_SMALL);
				parts.push_back(label(goalText, fitWidth(font, entry->goals[i].first, number(goalText["maxWidth"], 470)), at, done ? goalText["doneColor"] : goalText["color"]));
			}
		}

		// 期限 / 败局
		if(!entry->note.empty())
		{
			const JsonNode & noteNode = detail["note"];
			parts.push_back(label(noteNode["label"], entry->noteLabel));
			parts.push_back(label(noteNode["value"], fitWidth(WidgetLayout::font(noteNode["value"]["font"], FONT_TINY), entry->note, number(noteNode["value"]["maxWidth"], 460))));
		}
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rules["image"]), number(rules["x"]), number(rules["y"][1])));
	}

	// 奖励
	if(!entry->rewards.empty())
	{
		parts.push_back(label(labels["rewards"], inkText("rewards")));
		std::vector<std::shared_ptr<CComponent>> widgets;
		for(const auto & component : entry->rewards)
			widgets.push_back(std::make_shared<CComponent>(component, CComponent::small));
		auto box = std::make_shared<CComponentBox>(std::move(widgets), WidgetLayout::rect(detail["rewards"], Rect()));
		box->setTextColor(WidgetLayout::color(detail["rewards"]["color"], Colors::WHITE));
		parts.push_back(box);
	}

	// 位置：以那一格为中心的一小块大地图（照迷雾画）、中心一圈朱砂环、底部压暗与一句方位；没有确切去处时只写一句
	const JsonNode & mapNode = detail["map"];
	parts.push_back(label(labels["place"], inkText("place")));
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(mapNode["frame"]["image"]), number(mapNode["frame"]["x"]), number(mapNode["frame"]["y"])));
	const Rect viewRect = WidgetLayout::rect(mapNode["view"], Rect());
	if(!entry->tile.isValid())
	{
		parts.push_back(std::make_shared<CLabel>(viewRect.center().x, viewRect.center().y, WidgetLayout::font(mapNode["none"]["font"], FONT_TINY), ETextAlignment::CENTER,
			WidgetLayout::color(mapNode["none"]["color"], Colors::WHITE), inkText("noPlace")));
		return;
	}
	parts.push_back(std::make_shared<MapPeekView>(viewRect.topLeft(), viewRect.dimensions(), entry->tile, number(mapNode["tileSize"], 24)));
	const JsonNode & ring = mapNode["ring"];
	const int ringSize = number(ring["size"], 39);
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(ring["image"]), viewRect.center().x - ringSize / 2, viewRect.center().y - ringSize / 2));
	const JsonNode & caption = mapNode["caption"];
	if(!entry->place.empty())
	{
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(mapNode["shade"]["image"]), number(mapNode["shade"]["x"]), number(mapNode["shade"]["y"])));
		parts.push_back(label(caption, fitWidth(WidgetLayout::font(caption["font"], FONT_TINY), entry->place, number(caption["maxWidth"], 256))));
	}
}

void CInkJournalWindow::select(int index)
{
	if(index < 0 || index >= static_cast<int>(entries.size()) || index == selected)
		return;
	deferred([this, index](){ selected = index; });
}

void CInkJournalWindow::markOnMap()
{
	if(selected < 0 || selected >= static_cast<int>(entries.size()) || !entries[selected].tile.isValid())
		return;
	const int3 tile = entries[selected].tile;
	close();
	if(adventureInt)
		adventureInt->centerOnTile(tile);
}

void CInkJournalWindow::goThere()
{
	if(selected < 0 || selected >= static_cast<int>(entries.size()))
		return;
	const Entry entry = entries[selected];
	if(entry.kind == "main")
	{
		AdventureOptions::showScenarioInfo();
		return;
	}
	close();
	if(entry.town)
	{
		GAME->interface()->openTownWindow(entry.town);
		return;
	}
	const CGHeroInstance * hero = GAME->interface()->localState->getCurrentHero();
	if(!hero || !entry.tile.isValid() || !adventureInt)
		return;
	// 修士设好去那里的路（走不到就只把地图移过去）
	if(GAME->interface()->localState->setPath(hero, entry.tile, EPathfindingLayer::AUTO))
		adventureInt->onHeroChanged(hero);
	adventureInt->centerOnTile(entry.tile);
}

void CInkJournalWindow::keyPressed(EShortcut key)
{
	if(key == EShortcut::GLOBAL_RETURN || key == EShortcut::GLOBAL_ACCEPT)
	{
		close();
		return;
	}
	if(entries.empty())
		return;
	int next = selected;
	if(key == EShortcut::MOVE_UP)
		next = std::max(0, selected - 1);
	else if(key == EShortcut::MOVE_DOWN)
		next = std::min(static_cast<int>(entries.size()) - 1, selected + 1);
	else
		return;
	if(next == selected)
		return;
	// 选中的行滚进视野：按“行前面有几项”粗算
	std::vector<std::string> kinds;
	for(const auto & e : entries)
		kinds.push_back(e.kind);
	const auto items = listItems(kinds);
	int itemIndex = 0;
	for(size_t k = 0; k < items.size(); ++k)
		if(items[k].entry == next)
			itemIndex = static_cast<int>(k);
	deferred([this, next, itemIndex]()
	{
		selected = next;
		if(itemIndex < listFirst)
			listFirst = std::max(0, itemIndex - 1);
		else if(itemIndex > listFirst + 9)
			listFirst = itemIndex - 9;
	});
}

void CInkJournalWindow::wheelScrolled(int distance)
{
	std::vector<std::string> kinds;
	for(const auto & e : entries)
		kinds.push_back(e.kind);
	const int total = static_cast<int>(listItems(kinds).size());
	const int next = std::clamp(listFirst - distance, 0, std::max(0, total - 4));
	if(next == listFirst)
		return;
	deferred([this, next](){ listFirst = next; });
}
