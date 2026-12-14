/*
 * CInkKeyBindingsWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkKeyBindingsWindow.h"

#include "KeyBindingsWindow.h"
#include "SettingsMainWindow.h"
#include "../InfoWindows.h"
#include "../InkTownWidgets.h"
#include "../../GameEngine.h"
#include "../../GameInstance.h"
#include "../../gui/Shortcut.h"
#include "../../gui/ShortcutHandler.h"
#include "../../gui/WindowHandler.h"
#include "../../widgets/Buttons.h"
#include "../../widgets/CTextInput.h"
#include "../../widgets/Images.h"
#include "../../widgets/TextControls.h"
#include "../../widgets/WidgetLayout.h"

#include "../../../lib/CConfigHandler.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/json/JsonUtils.h"
#include "../../../lib/texts/CGeneralTextHandler.h"
#include "../../../lib/texts/MetaString.h"

namespace
{
/// 快捷键水墨布局：gameWindows.json "keyBindings"."ink"（概念图 30，整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["keyBindings"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkKeys." + key);
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(std::lround(node.Float())) : fallback;
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & offset = Point(), ETextAlignment alignment = ETextAlignment::TOPLEFT,
	const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

std::string format(const std::string & key, const std::vector<std::string> & strings, const std::vector<int> & numbers = {})
{
	MetaString text = MetaString::createFromRawString(inkText(key));
	for(const auto & s : strings)
		text.replaceRawString(s);
	for(int n : numbers)
		text.replaceNumber(n);
	return text.toString(&GAME->translator());
}

std::string lower(std::string text)
{
	boost::algorithm::to_lower(text);
	return text;
}

/// 改键时整屏透明的接键层：接下一个按键（只按修饰键不算）；点任意处等于 Esc
class InkKeyCapture final : public CWindowObject
{
	std::function<void(const std::string &)> done;

	void finish(const std::string & keyName)
	{
		auto callback = done;
		close();
		callback(keyName);
	}

public:
	explicit InkKeyCapture(std::function<void(const std::string &)> onDone)
		: CWindowObject(0)
		, done(std::move(onDone))
	{
		pos = Rect(Point(0, 0), ENGINE->screenDimensions());
		addUsedEvents(LCLICK | SHOW_POPUP | KEY_NAME);
	}

	void keyReleased(const std::string & keyName) override
	{
		if(boost::algorithm::ends_with(keyName, "Ctrl") || boost::algorithm::ends_with(keyName, "Shift") || boost::algorithm::ends_with(keyName, "Alt"))
			return;
		finish(keyName);
	}

	void clickPressed(const Point & cursorPosition) override
	{
		finish("Escape");
	}

	void showPopupWindow(const Point & cursorPosition) override
	{
		finish("Escape");
	}
};
}

bool CInkKeyBindingsWindow::open()
{
	if(!inkLayout().isStruct())
		return false;
	ENGINE->windows().createAndPushWindow<CInkKeyBindingsWindow>();
	return true;
}

CInkKeyBindingsWindow::CInkKeyBindingsWindow()
	: CWindowObject(0, ImagePath::fromJson(inkLayout()["background"]))
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	defaults = JsonUtils::assembleFromFiles("config/keyBindingsConfig.json")["keyboard"];
	loadScenes();

	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	const JsonNode & closeNode = layout["close"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_ACCEPT));
	const JsonNode & resetNode = layout["reset"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(resetNode, Point()), AnimationPath::fromJson(resetNode["image"]),
		CButton::tooltip("", MetaString::createFromTextID("vcmi.keyBindings.reset.help").toString(&GAME->translator())), [this](){ resetScene(); }));

	// 左栏：常规、冒险地图、战斗回系统选项对应页；快捷键是本页
	const auto & sideTabs = layout["side"].Vector();
	for(size_t i = 0; i < sideTabs.size(); ++i)
	{
		const int index = static_cast<int>(i);
		fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(sideTabs[i], Point()), AnimationPath::fromJson(sideTabs[i]["image"]), CButton::tooltip(),
			[this, index]()
			{
				if(index < 3)
					openSettingsTab(index);
			}));
	}

	// 搜索框：常驻（重画时不重建，免得丢焦点）；空时显示提示字
	const JsonNode & searchNode = layout["search"];
	searchHint = label(searchNode["hint"], inkText("search"));
	searchInput = std::make_shared<CTextInput>(Rect(WidgetLayout::point(searchNode, Point()), Point(number(searchNode["w"], 200), number(searchNode["h"], 18))),
		WidgetLayout::font(searchNode["font"], FONT_SMALL), ETextAlignment::CENTERLEFT, false);
	searchInput->setColor(WidgetLayout::color(searchNode["color"], Colors::WHITE));
	std::weak_ptr<bool> token = alive;
	searchInput->setCallback([this, token](const std::string & text)
	{
		if(auto live = token.lock(); !live || !*live)
			return;
		search = text;
		page = 0;
		build();
	});
	build();
}

CInkKeyBindingsWindow::~CInkKeyBindingsWindow()
{
	*alive = false;
	ENGINE->shortcuts().reloadShortcuts();
}

std::function<void()> CInkKeyBindingsWindow::guarded(std::function<void()> action)
{
	std::weak_ptr<bool> token = alive;
	return [token, action]()
	{
		if(auto live = token.lock(); live && *live)
			action();
	};
}

/// 场景与分组读布局；配置里有、布局没列到的键归最后一个场景的“其他”
void CInkKeyBindingsWindow::loadScenes()
{
	std::set<std::string> listed;
	for(const auto & sceneNode : inkLayout()["scenes"].Vector())
	{
		Scene entry;
		entry.key = sceneNode["key"].String();
		for(const auto & groupNode : sceneNode["groups"].Vector())
		{
			Group group;
			group.title = groupNode["title"].String();
			for(const auto & id : groupNode["ids"].Vector())
			{
				group.ids.push_back(id.String());
				listed.insert(id.String());
			}
			entry.groups.push_back(group);
		}
		scenes.push_back(entry);
	}
	Group other;
	other.title = "vcmi.inkKeys.other";
	for(const auto & [id, value] : keyBindingsConfig["keyboard"].Struct())
		if(!listed.count(id))
			other.ids.push_back(id);
	if(!other.ids.empty() && !scenes.empty())
		scenes.back().groups.push_back(other);
}

void CInkKeyBindingsWindow::build()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	searchHint->setEnabled(search.empty());
	buildScenes();
	buildList();
	redraw();
}

/// 上排场景签：当前场景亮（搜索时也照亮，翻回去就是它）
void CInkKeyBindingsWindow::buildScenes()
{
	OBJECT_CONSTRUCTION;
	const auto & sceneNodes = inkLayout()["scenes"].Vector();
	for(size_t i = 0; i < sceneNodes.size() && i < scenes.size(); ++i)
	{
		const int index = static_cast<int>(i);
		const JsonNode & node = sceneNodes[i];
		parts.push_back(std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(index == scene ? node["on"] : node["off"]), CButton::tooltip(),
			guarded([this, index]()
			{
				scene = index;
				page = 0;
				editId.clear();
				if(!search.empty())
				{
					search.clear();
					searchInput->setText("");
				}
				build();
			})));
	}
}

std::vector<std::string> CInkKeyBindingsWindow::keysOf(const JsonNode & node)
{
	std::vector<std::string> keys;
	if(node.isString() && !node.String().empty())
		keys.push_back(node.String());
	else if(node.isVector())
		for(const auto & key : node.Vector())
			if(key.isString() && !key.String().empty())
				keys.push_back(key.String());
	return keys;
}

std::vector<std::string> CInkKeyBindingsWindow::currentKeys(const std::string & id) const
{
	return keysOf(keyBindingsConfig["keyboard"][id]);
}

std::string CInkKeyBindingsWindow::displayName(const std::string & id) const
{
	const std::string own = "vcmi.inkKeys.name." + id;
	if(LIBRARY->generaltexth->identifierExists(own))
		return LIBRARY->generaltexth->translate(own);
	return LIBRARY->generaltexth->translate("vcmi.keyBindings.keyBinding." + id);
}

/// 键名按布局 keyNames / keyPrefixes 换成中文叫法（组合键逐段换）
std::string CInkKeyBindingsWindow::displayKey(const std::string & key) const
{
	const JsonNode & names = inkLayout()["keyNames"];
	const JsonNode & prefixes = inkLayout()["keyPrefixes"];
	auto one = [&](const std::string & token)
	{
		if(names[token].isString())
			return names[token].String();
		for(const auto & [prefix, replacement] : prefixes.Struct())
			if(boost::algorithm::starts_with(token, prefix))
				return replacement.String() + token.substr(prefix.size());
		return token;
	};
	std::vector<std::string> tokens;
	boost::split(tokens, key, boost::is_any_of("+"));
	std::string result;
	for(size_t i = 0; i < tokens.size(); ++i)
	{
		if(tokens[i].empty())
		{
			// “Ctrl++”之类：空段就是加号本身
			result += "+";
			continue;
		}
		if(!result.empty() && result.back() != '+')
			result += "+";
		result += one(tokens[i]);
	}
	return result;
}

/// 同一场景里新改出来的同键：出厂时就同键的不算（原版本来就有按窗口区分的重键）
std::map<std::string, std::string> CInkKeyBindingsWindow::findClashes(const std::vector<Placed> & rows) const
{
	std::map<std::string, std::string> result;
	std::set<int> scenesShown;
	for(const auto & row : rows)
		if(!row.id.empty())
			scenesShown.insert(row.scene);
	for(int index : scenesShown)
	{
		std::map<std::string, std::vector<std::string>> byKey;
		for(const auto & group : scenes[index].groups)
			for(const auto & id : group.ids)
				for(const auto & key : currentKeys(id))
					byKey[key].push_back(id);
		for(const auto & [key, ids] : byKey)
		{
			for(size_t a = 0; a < ids.size(); ++a)
				for(size_t b = 0; b < ids.size(); ++b)
				{
					if(a == b || result.count(ids[a]))
						continue;
					const auto oldA = keysOf(defaults[ids[a]]);
					const auto oldB = keysOf(defaults[ids[b]]);
					const bool sharedBefore = vstd::contains(oldA, key) && vstd::contains(oldB, key);
					if(!sharedBefore)
						result[ids[a]] = displayName(ids[b]);
				}
		}
	}
	return result;
}

/// 摆表：分组按序流进两栏，栏满换栏、两栏满翻页；一组放得下一栏就不拆，放不下才拆（续栏重写组名）
std::vector<CInkKeyBindingsWindow::Placed> CInkKeyBindingsWindow::layoutRows(int & pages) const
{
	const JsonNode & list = inkLayout()["list"];
	const int top = number(list["top"], 113);
	const int bottom = number(list["bottom"], 492);
	const int headH = number(list["headH"], 27);
	const int rowH = number(list["rowH"], 29);
	const int gap = number(list["gap"], 12);
	const int noteH = number(list["noteH"], 15);
	const int columns = std::max<int>(1, list["columns"].Vector().size());

	// 先列出要显示的组（搜索时跨场景、只留搜到的键）
	struct Shown
	{
		std::string title;
		int scene;
		std::vector<std::string> ids;
	};
	std::vector<Shown> shown;
	const std::string needle = lower(search);
	for(size_t s = 0; s < scenes.size(); ++s)
	{
		if(needle.empty() && static_cast<int>(s) != scene)
			continue;
		for(const auto & group : scenes[s].groups)
		{
			Shown entry{LIBRARY->generaltexth->translate(group.title), static_cast<int>(s), {}};
			if(!needle.empty())
				entry.title = inkText("scene." + scenes[s].key) + " · " + entry.title;
			for(const auto & id : group.ids)
			{
				if(!needle.empty())
				{
					bool match = boost::algorithm::contains(lower(displayName(id)), needle);
					for(const auto & key : currentKeys(id))
						match = match || boost::algorithm::contains(lower(key), needle) || boost::algorithm::contains(lower(displayKey(key)), needle);
					if(!match)
						continue;
				}
				entry.ids.push_back(id);
			}
			if(!entry.ids.empty())
				shown.push_back(entry);
		}
	}

	std::vector<Placed> placeholder;
	for(const auto & entry : shown)
		for(const auto & id : entry.ids)
			placeholder.push_back(Placed{0, 0, 0, "", id, entry.scene});
	const auto clashes = findClashes(placeholder);
	auto heightOf = [&](const std::string & id){ return rowH + (clashes.count(id) ? noteH : 0); };

	std::vector<Placed> placed;
	int page = 0;
	int column = 0;
	int y = top;
	auto advance = [&]()
	{
		y = top;
		if(++column == columns)
		{
			column = 0;
			++page;
		}
	};
	for(const auto & entry : shown)
	{
		int groupH = headH;
		for(const auto & id : entry.ids)
			groupH += heightOf(id);
		if(y != top)
		{
			if(y + gap + groupH > bottom && groupH <= bottom - top)
				advance();
			else if(y + gap + headH + heightOf(entry.ids.front()) > bottom)
				advance();
			else
				y += gap;
		}
		placed.push_back(Placed{page, column, y, entry.title, "", entry.scene});
		y += headH;
		for(const auto & id : entry.ids)
		{
			const int height = heightOf(id);
			if(y + height > bottom)
			{
				advance();
				placed.push_back(Placed{page, column, y, entry.title, "", entry.scene});
				y += headH;
			}
			placed.push_back(Placed{page, column, y, "", id, entry.scene});
			y += height;
		}
	}
	pages = placed.empty() ? 1 : page + 1;
	return placed;
}

void CInkKeyBindingsWindow::buildList()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & list = layout["list"];
	int pages = 1;
	const auto rows = layoutRows(pages);
	page = std::clamp(page, 0, pages - 1);
	const auto clashes = findClashes(rows);
	const auto & columns = list["columns"].Vector();

	int shownRows = 0;
	for(const auto & row : rows)
	{
		if(!row.id.empty())
			shownRows++;
		if(row.page != page)
			continue;
		const Point at(number(columns[std::min<size_t>(row.column, columns.size() - 1)]), row.y);
		if(!row.title.empty())
		{
			const JsonNode & heading = list["heading"];
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(heading["image"]), at + Point(0, 3)));
			parts.push_back(label(heading["text"], row.title, at + Point(0, 3)));
			continue;
		}
		buildRow(row, at, clashes);
	}

	// 底行：改备用键时写提示，搜索时写搜到几项，平时写说明
	const JsonNode & foot = layout["footnote"];
	if(!editId.empty() && editSlot == 1)
		parts.push_back(label(foot, inkText("hint"), Point(), ETextAlignment::TOPLEFT, foot["hintColor"]));
	else if(!search.empty())
		parts.push_back(label(foot, shownRows > 0 ? format("found", {}, {shownRows}) : inkText("notFound")));
	else
		parts.push_back(label(foot, inkText("footnote")));

	if(pages > 1)
	{
		const JsonNode & pager = layout["pager"];
		auto prev = std::make_shared<CButton>(WidgetLayout::point(pager["prev"], Point()), AnimationPath::fromJson(pager["prev"]["image"]), CButton::tooltip(),
			guarded([this](){ page--; editId.clear(); build(); }), EShortcut::MOVE_PAGE_UP);
		prev->block(page <= 0);
		parts.push_back(prev);
		auto next = std::make_shared<CButton>(WidgetLayout::point(pager["next"], Point()), AnimationPath::fromJson(pager["next"]["image"]), CButton::tooltip(),
			guarded([this](){ page++; editId.clear(); build(); }), EShortcut::MOVE_PAGE_DOWN);
		next->block(page >= pages - 1);
		parts.push_back(next);
		parts.push_back(label(pager["text"], std::to_string(page + 1) + " / " + std::to_string(pages), Point(), ETextAlignment::TOPCENTER));
	}
}

void CInkKeyBindingsWindow::buildRow(const Placed & row, const Point & at, const std::map<std::string, std::string> & clashes)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & list = inkLayout()["list"];
	const bool editing = row.id == editId;
	const bool clash = clashes.count(row.id) > 0;
	if(editing)
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(list["rowEdit"]["image"]), at + WidgetLayout::point(list["rowEdit"], Point())));
	parts.push_back(label(list["name"], displayName(row.id), at, ETextAlignment::TOPLEFT, clash ? list["name"]["clashColor"] : list["name"]["color"]));
	const auto keys = currentKeys(row.id);
	buildKeyCap(row.id, 0, keys, at, clash);
	if(editing && editSlot == 0)
		parts.push_back(label(list["hint"], inkText("hint"), at));
	else
		buildKeyCap(row.id, 1, keys, at, clash);
	if(clash)
		parts.push_back(label(list["note"], format("conflict", {clashes.at(row.id)}), at));
}

void CInkKeyBindingsWindow::buildKeyCap(const std::string & id, int slot, const std::vector<std::string> & keys, const Point & at, bool clash)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & list = inkLayout()["list"];
	const JsonNode & node = slot == 0 ? list["primary"] : list["backup"];
	const JsonNode & textNode = list["keyText"];
	const Point capAt = at + WidgetLayout::point(node, Point());
	const Point size(number(node["w"], 82), number(node["h"], 21));
	const bool editing = id == editId && slot == editSlot;
	const bool has = slot < static_cast<int>(keys.size());

	std::string text;
	JsonNode color = textNode["color"];
	std::string image = "paper";
	if(editing)
	{
		text = inkText(slot == 0 ? "press" : "pressShort");
		color = textNode["editColor"];
		image = "edit";
	}
	else if(has)
	{
		text = displayKey(keys[slot]);
		if(slot == 1 && keys.size() > 2)
			text += " " + format("more", {}, {static_cast<int>(keys.size()) - 2});
		image = clash ? "clash" : "paper";
	}
	else
	{
		text = slot == 1 ? inkText("backup") : "";
		color = textNode["emptyColor"];
		image = "empty";
	}
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node[image]), capAt));
	parts.push_back(std::make_shared<CLabel>(capAt.x + size.x / 2, capAt.y + size.y / 2, WidgetLayout::font(textNode["font"], FONT_SMALL), ETextAlignment::CENTER,
		WidgetLayout::color(color, Colors::WHITE), text, size.x - 4));

	// 左键改这一格；右键看这一项挂的全部键
	parts.push_back(std::make_shared<CInkHotspot>(Rect(capAt, size),
		guarded([this, id, slot](){ startEdit(id, slot); }),
		guarded([this, id]()
		{
			std::vector<std::string> shownKeys;
			for(const auto & key : currentKeys(id))
				shownKeys.push_back(displayKey(key));
			const std::string name = displayName(id);
			CRClickPopup::createAndPush(shownKeys.empty() ? format("popupNone", {name}) : format("popup", {name, boost::join(shownKeys, "、")}));
		})));
}

void CInkKeyBindingsWindow::startEdit(const std::string & id, int slot)
{
	editId = id;
	editSlot = slot;
	build();
	std::weak_ptr<bool> token = alive;
	ENGINE->windows().createAndPushWindow<InkKeyCapture>([this, token](const std::string & keyName)
	{
		if(auto live = token.lock(); live && *live)
			finishEdit(keyName);
	});
}

/// 接到键：Esc 不改、退格清掉这一格，其余写进这一格（同一项里重复的键去掉）
void CInkKeyBindingsWindow::finishEdit(const std::string & keyName)
{
	const std::string id = editId;
	const int slot = editSlot;
	editId.clear();
	editSlot = -1;
	if(!id.empty() && keyName != "Escape")
	{
		auto keys = currentKeys(id);
		if(keyName == "Backspace")
		{
			if(slot < static_cast<int>(keys.size()))
				keys.erase(keys.begin() + slot);
		}
		else
		{
			vstd::erase_if(keys, [&keyName](const std::string & key){ return key == keyName; });
			if(slot < static_cast<int>(keys.size()))
				keys[slot] = keyName;
			else if(slot == 0)
				keys.insert(keys.begin(), keyName);
			else
				keys.push_back(keyName);
		}
		writeKeys(id, keys);
	}
	build();
}

/// 写回 keyBindingsConfig（一个键写字符串、多个或没有写数组），立刻重载生效
void CInkKeyBindingsWindow::writeKeys(const std::string & id, const std::vector<std::string> & keys)
{
	{
		Settings write = keyBindingsConfig.write["keyboard"][id];
		if(keys.size() == 1)
			write->String() = keys.front();
		else
		{
			JsonVector vector;
			for(const auto & key : keys)
				vector.emplace_back(key);
			write->Vector() = vector;
		}
	}
	ENGINE->shortcuts().reloadShortcuts();
}

/// 恢复默认：只恢复当前场景的键（先问一句）
void CInkKeyBindingsWindow::resetScene()
{
	if(scene < 0 || scene >= static_cast<int>(scenes.size()))
		return;
	const std::string name = inkText("scene." + scenes[scene].key);
	KeyBindingsWindow::askYesNo(format("resetConfirm", {name}), guarded([this]()
	{
		for(const auto & group : scenes[scene].groups)
			for(const auto & id : group.ids)
				writeKeys(id, keysOf(defaults[id]));
		editId.clear();
		build();
	}), nullptr);
}

/// 左栏回系统选项的某一页：先关本窗，再让系统选项切页
void CInkKeyBindingsWindow::openSettingsTab(int index)
{
	close();
	if(auto settingsWindow = ENGINE->windows().topWindow<SettingsMainWindow>())
		settingsWindow->selectTab(index);
}
