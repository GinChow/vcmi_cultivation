/*
 * CInkResearchWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkResearchWindow.h"

#include "InfoWindows.h"
#include "InkTownWidgets.h"
#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/cultivation/CultivationState.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/networkPacks/PacksForServer.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
/// 传承谱水墨布局：townWindows.json "research"."ink"（整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/townWindows.json")["research"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkResearch." + key);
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

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(std::lround(node.Float())) : fallback;
}

int textWidth(EFonts font, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & offset = Point(), ETextAlignment alignment = ETextAlignment::TOPLEFT,
	const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

std::shared_ptr<CPicture> picture(const JsonNode & image, const Point & at)
{
	return std::make_shared<CPicture>(ImagePath::fromJson(image), at);
}

/// 图按中心摆
std::shared_ptr<CPicture> centered(const JsonNode & image, const Point & center, int size)
{
	return std::make_shared<CPicture>(ImagePath::fromJson(image), center - Point(size / 2, size / 2));
}

const JsonNode & pick(const JsonNode & list, int index)
{
	static const JsonNode empty;
	if(!list.isVector())
		return empty;
	const auto & vector = list.Vector();
	return index >= 0 && index < static_cast<int>(vector.size()) ? vector[index] : empty;
}

std::string realmName(int realm)
{
	return inkText("realm." + std::to_string(std::clamp(realm, 0, 5)));
}

/// 状态在布局里的键：done / av / ing / lock
const char * stateKey(int state)
{
	static const std::array<const char *, 4> keys = {"done", "av", "ing", "lock"};
	return keys.at(std::clamp(state, 0, 3));
}

std::vector<GameResID> resourceOrder()
{
	std::vector<GameResID> order = {EGameResID::GOLD};
	for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		if(resource != EGameResID::GOLD)
			order.push_back(resource);
	return order;
}

std::shared_ptr<IImage> resourceIcon(GameResID resource)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
}

std::string turnsText(double turns)
{
	if(std::abs(turns - std::round(turns)) < 0.05)
		return std::to_string(static_cast<int>(std::lround(turns)));
	std::ostringstream out;
	out << std::fixed << std::setprecision(1) << turns;
	return out.str();
}
}

bool CInkResearchWindow::open(const CGTownInstance * town)
{
	if(!town || !inkLayout().isStruct())
		return false;
	ENGINE->windows().createAndPushWindow<CInkResearchWindow>(town);
	return true;
}

CInkResearchWindow::CInkResearchWindow(const CGTownInstance * town)
	: CWindowObject(PLAYER_COLORED, ImagePath::fromJson(inkLayout()["overview"]["background"]))
	, town(town)
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	// 默认选中：有研究中的选那派，否则第一个能立项的，再不然轮盘第一派
	const auto order = schoolOrder();
	for(const auto & [school, node] : order)
		if(running(school) && !selectedSchool)
			selectedSchool = school;
	for(const auto & [school, node] : order)
		if(!selectedSchool && schoolState(school) == NodeState::AVAILABLE)
			selectedSchool = school;
	if(!selectedSchool && !order.empty())
		selectedSchool = order.front().first;
	selectSchool(selectedSchool);
	build();
}

CInkResearchWindow::~CInkResearchWindow()
{
	*alive = false;
}

std::function<void()> CInkResearchWindow::guarded(std::function<void()> action)
{
	std::weak_ptr<bool> token = alive;
	return [token, action]()
	{
		if(auto live = token.lock(); live && *live)
			action();
	};
}

void CInkResearchWindow::activate()
{
	CWindowObject::activate();
	ENGINE->dispatchMainThread(guarded([this](){ build(); }));
}

void CInkResearchWindow::refresh()
{
	ENGINE->dispatchMainThread(guarded([this](){ build(); }));
}

void CInkResearchWindow::updateResources()
{
	refresh();
}

// ---------------- 数据 ----------------

std::vector<std::pair<int, const JsonNode *>> CInkResearchWindow::schoolOrder() const
{
	std::vector<std::pair<int, const JsonNode *>> result;
	auto r = CultivationLogic::rules(*GAME->interface()->cb);
	for(const auto & node : inkLayout()["schools"].Vector())
		for(const auto & school : r->schools)
			if(school.index > 0 && school.key == node["key"].String())
				result.emplace_back(school.index, &node);
	return result;
}

const JsonNode & CInkResearchWindow::schoolNode(int school) const
{
	static const JsonNode empty;
	for(const auto & [index, node] : schoolOrder())
		if(index == school)
			return *node;
	return empty;
}

int CInkResearchWindow::researched(int school) const
{
	const auto * sect = CultivationLogic::sect(*GAME->interface()->cb, town->getOwner());
	return sect ? sect->researchedRealm(school) : 0;
}

const CultivationResearch * CInkResearchWindow::running(int school) const
{
	if(const auto * sect = CultivationLogic::sect(*GAME->interface()->cb, town->getOwner()))
		for(const auto & project : sect->projects)
			if(project.school == school)
				return &project;
	return nullptr;
}

int CInkResearchWindow::nextRealm(int school) const
{
	return researched(school) + 1;
}

/// 已传：不超过已研究的境界；研究中：正在研究那一境；可立项：下一境且藏经阁层数、本宗修士境界都够（资源、立项槽在右栏另写）
CInkResearchWindow::NodeState CInkResearchWindow::realmState(int school, int realm) const
{
	const auto & cb = *GAME->interface()->cb;
	if(realm <= researched(school))
		return NodeState::DONE;
	if(const auto * project = running(school); project && project->realm == realm)
		return NodeState::RUNNING;
	if(realm == nextRealm(school) && realm <= CultivationLogic::maxLibraryLevel(cb, town->getOwner())
		&& realm <= CultivationLogic::researchHeroCap(cb, town->getOwner()))
		return NodeState::AVAILABLE;
	return NodeState::LOCKED;
}

CInkResearchWindow::NodeState CInkResearchWindow::schoolState(int school) const
{
	auto r = CultivationLogic::rules(*GAME->interface()->cb);
	if(running(school))
		return NodeState::RUNNING;
	const int next = nextRealm(school);
	if(next < r->realmCount() && realmState(school, next) == NodeState::AVAILABLE)
		return NodeState::AVAILABLE;
	return researched(school) > 0 ? NodeState::DONE : NodeState::LOCKED;
}

int CInkResearchWindow::turnsLeft(const CultivationResearch & project) const
{
	const int daily = CultivationLogic::researchDailyProgress(*GAME->interface()->cb, project);
	return daily > 0 ? (10000 - project.progress + daily - 1) / daily : 0;
}

int CInkResearchWindow::estimateTurns(int school, int realm) const
{
	CultivationResearch project;
	project.school = school;
	project.realm = realm;
	project.town = town->id;
	project.progress = 0;
	return turnsLeft(project);
}

/// 一派的一行状态：“已传筑基 · 金丹可立项”“已传尽”“未传”“筑基 剩 3 回合”；compact 只写一件
std::string CInkResearchWindow::statusLine(int school, bool compact) const
{
	auto r = CultivationLogic::rules(*GAME->interface()->cb);
	const int done = researched(school);
	if(done >= r->realmCount() - 1)
		return inkText("status.done");
	// 短写（竖谱左栏）：只写眼下最要紧的一件
	if(compact)
	{
		if(const auto * project = running(school))
			return format("status.ingLeft", {realmName(project->realm)}, {turnsLeft(*project)});
		if(realmState(school, done + 1) == NodeState::AVAILABLE)
			return format("status.av", {realmName(done + 1)});
		return done > 0 ? format("status.learned", {realmName(done)}) : inkText("status.none");
	}
	std::vector<std::string> pieces;
	if(done > 0)
		pieces.push_back(format("status.learned", {realmName(done)}));
	if(const auto * project = running(school))
		pieces.push_back(format("status.ingLeft", {realmName(project->realm)}, {turnsLeft(*project)}));
	else if(realmState(school, done + 1) == NodeState::AVAILABLE)
		pieces.push_back(format("status.av", {realmName(done + 1)}));
	if(pieces.empty())
		return inkText("status.none");
	std::string line = pieces.front();
	for(size_t i = 1; i < pieces.size(); ++i)
		line += inkText("status.sep") + pieces[i];
	return line;
}

void CInkResearchWindow::selectSchool(int school)
{
	auto r = CultivationLogic::rules(*GAME->interface()->cb);
	selectedSchool = school;
	// 竖谱默认看研究中那一境，否则下一境；已传尽看化神
	if(const auto * project = running(school))
		selectedRealm = project->realm;
	else
		selectedRealm = std::clamp(nextRealm(school), 1, r->realmCount() - 1);
}

void CInkResearchWindow::startResearch(int school)
{
	CultivationAction action;
	action.type = CultivationAction::EType::RESEARCH_START;
	action.town = town->id;
	action.school = school;
	GAME->interface()->cb->cultivationAction(action);
}

void CInkResearchWindow::showBranchPopup(int school, int realm, int branch)
{
	for(const auto & creature : LIBRARY->creh->objects)
	{
		if(!creature)
			continue;
		const auto identity = CreatureCultivation::of(creature.get());
		if(identity.school == school && identity.realm == realm && identity.branch == branch && !identity.spiritBeast)
		{
			CRClickPopup::createAndPush(CInfoWindow::genText(creature->getNameSingularTranslated(), creature->getDescriptionTranslated()));
			return;
		}
	}
}

// ---------------- 整页 ----------------

void CInkResearchWindow::build()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	fixed.clear();
	const JsonNode & layout = inkLayout();
	const JsonNode & viewNode = layout[view == View::OVERVIEW ? "overview" : "tree"];
	// 窗口底图是总谱的；竖谱再盖一张自己的
	if(view == View::TREE)
		fixed.push_back(picture(viewNode["background"], Point()));
	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	buildHeader();
	buildResources();
	if(view == View::OVERVIEW)
		buildOverview();
	else
		buildTree();
	redraw();
}

/// 视图页签、副标题、图例
void CInkResearchWindow::buildHeader()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const std::array<std::tuple<View, std::string, EShortcut>, 2> tabs = {{
		{View::OVERVIEW, "overview", EShortcut::MOVE_LEFT},
		{View::TREE, "tree", EShortcut::MOVE_RIGHT}}};
	for(const auto & [which, key, shortcut] : tabs)
	{
		const JsonNode & node = layout["tabs"][key];
		parts.push_back(std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(which == view ? node["on"] : node["off"]),
			CButton::tooltip(), guarded([this, which = which]()
			{
				if(view == which)
					return;
				view = which;
				ENGINE->dispatchMainThread(guarded([this](){ build(); }));
			}), shortcut));
	}
	const auto * school = CultivationLogic::rules(*GAME->interface()->cb)->school(selectedSchool);
	const std::string subtitle = view == View::OVERVIEW ? inkText("subtitle.overview") : format("subtitle.tree", {school ? school->name : ""});
	parts.push_back(label(layout["subtitle"], subtitle));
	const JsonNode & viewNode = layout[view == View::OVERVIEW ? "overview" : "tree"];
	parts.push_back(label(viewNode["legend"], inkText(view == View::OVERVIEW ? "legend.overview" : "legend.tree")));
}

/// 右上资源栏：灵石在前，其余按编号，整排靠右
void CInkResearchWindow::buildResources()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & node = inkLayout()["resources"];
	const int iconSize = number(node["icon"], 17);
	const int gap = number(node["gap"], 9);
	const EFonts font = WidgetLayout::font(node["font"], FONT_TINY);
	std::vector<std::pair<GameResID, std::string>> items;
	int total = 0;
	for(const auto & resource : resourceOrder())
	{
		const std::string amount = TextOperations::formatMetric(GAME->interface()->cb->getResourceAmount(resource), 6);
		items.emplace_back(resource, amount);
		total += iconSize + 3 + textWidth(font, amount) + gap;
	}
	int x = number(node["right"], pos.w - 12) - total + gap;
	const int y = number(node["y"], 20);
	for(const auto & [resource, amount] : items)
	{
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(resource), Rect(x, y, iconSize, iconSize), false));
		parts.push_back(std::make_shared<CLabel>(x + iconSize + 3, y + iconSize / 2, font, ETextAlignment::CENTERLEFT, WidgetLayout::color(node["color"], Colors::WHITE), amount));
		x += iconSize + 3 + textWidth(font, amount) + gap;
	}
}

void CInkResearchWindow::buildNode(const JsonNode & ringSet, const Point & center, int size, const JsonNode & icon, NodeState state, bool selected)
{
	OBJECT_CONSTRUCTION;
	const int rim = static_cast<int>(std::lround(size * 1.28));
	parts.push_back(centered(ringSet["rim"], center, rim));
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(icon), center - Point(size / 2, size / 2)));
	if(state == NodeState::AVAILABLE || state == NodeState::RUNNING)
		parts.push_back(centered(ringSet["fog"], center, static_cast<int>(std::lround(size * 1.08))));
	parts.push_back(centered(ringSet["rings"][stateKey(static_cast<int>(state))], center, static_cast<int>(std::lround(size * 1.5))));
	if(selected)
		parts.push_back(centered(ringSet["sel"], center, static_cast<int>(std::lround(size * 1.8))));
}

// ---------------- 六派总谱 ----------------

void CInkResearchWindow::buildOverview()
{
	buildWheel();
	buildOverviewPanel();
}

void CInkResearchWindow::buildWheel()
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	const JsonNode & ov = inkLayout()["overview"];
	const auto order = schoolOrder();

	// 选中流派的扇形底先画
	for(const auto & [school, node] : order)
		if(school == selectedSchool)
			parts.push_back(picture((*node)["fan"]["image"], WidgetLayout::point((*node)["fan"], Point())));

	// 中心：藏经阁层数、立项槽弧
	const auto * sect = CultivationLogic::sect(cb, town->getOwner());
	const int used = sect ? static_cast<int>(sect->projects.size()) : 0;
	const int slots = CultivationLogic::researchSlots(cb, town->getOwner());
	const int level = CultivationLogic::libraryLevel(town);
	const JsonNode & center = ov["center"];
	parts.push_back(label(center["level"], level > 0 ? format("level", {WidgetLayout::chineseNumber(level)}) : inkText("noLibrary")));
	parts.push_back(label(center["slots"], format("slots", {}, {used, slots})));
	if(slots > 0)
	{
		const JsonNode & arcs = center["arcs"][std::to_string(std::min(slots, 6))];
		for(int j = 0; j < static_cast<int>(arcs.Vector().size()); ++j)
		{
			const JsonNode & arc = arcs.Vector()[j][j < used ? "used" : "free"];
			parts.push_back(picture(arc["image"], WidgetLayout::point(arc, Point())));
		}
	}

	const int beadSize = number(ov["beadSize"], 22);
	const int nodeSize = number(ov["nodeSize"], 47);
	const int hot = number(ov["hot"], 56);
	for(const auto & [school, nodePtr] : order)
	{
		const JsonNode & node = *nodePtr;
		parts.push_back(picture(node["spoke"]["image"], WidgetLayout::point(node["spoke"], Point())));
		for(int realm = 1; realm <= 5; ++realm)
		{
			const NodeState state = realmState(school, realm);
			if(state == NodeState::LOCKED)
				continue;
			const JsonNode & seg = pick(node["segs"], realm - 1)[stateKey(static_cast<int>(state))];
			parts.push_back(picture(seg["image"], WidgetLayout::point(seg, Point())));
		}
		for(int realm = 1; realm <= 5; ++realm)
		{
			const NodeState state = realmState(school, realm);
			const JsonNode & at = pick(node["beads"], realm - 1);
			const Point bead(number(pick(at, 0)), number(pick(at, 1)));
			const JsonNode & image = state == NodeState::DONE ? node["beadDone"] : ov["bead"][stateKey(static_cast<int>(state))];
			parts.push_back(centered(image, bead, beadSize));
		}
		const NodeState state = schoolState(school);
		const Point nodeAt = WidgetLayout::point(node["node"], Point());
		const bool learned = researched(school) > 0 || state != NodeState::LOCKED;
		buildNode(ov["ring"], nodeAt, nodeSize, learned ? node["node"]["icon"] : node["node"]["iconDim"], state, school == selectedSchool);
		const auto * rule = CultivationLogic::rules(cb)->school(school);
		parts.push_back(label(node["name"], rule ? rule->name : "", Point(), ETextAlignment::TOPLEFT, researched(school) > 0 ? node["textColor"] : node["dimColor"]));
		const JsonNode & statusColor = JsonNode(std::string(state == NodeState::RUNNING ? "#F1A07A" : state == NodeState::AVAILABLE ? "#F0C36A" : "#A99D86"));
		parts.push_back(label(node["status"], statusLine(school), Point(), ETextAlignment::TOPLEFT, statusColor));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(nodeAt - Point(hot / 2, hot / 2), Point(hot, hot)), guarded([this, school = school]()
		{
			ENGINE->dispatchMainThread(guarded([this, school]()
			{
				if(selectedSchool == school)
					view = View::TREE;
				else
					selectSchool(school);
				build();
			}));
		}), nullptr, rule ? rule->name : ""));
	}
}

void CInkResearchWindow::buildOverviewPanel()
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	const auto * rule = r->school(selectedSchool);
	if(!rule)
		return;
	const JsonNode & panel = inkLayout()["overview"]["panel"];
	const JsonNode & node = schoolNode(selectedSchool);
	const std::string key = node["key"].String();
	const int next = nextRealm(selectedSchool);
	const bool allDone = next >= r->realmCount();
	const auto * project = running(selectedSchool);

	// 头像、名字、五行、状态
	parts.push_back(picture(node["icons"]["head"], WidgetLayout::point(panel["head"], Point())));
	parts.push_back(label(panel["name"], rule->name, Point(), ETextAlignment::TOPLEFT, node["textColor"]));
	{
		const JsonNode & tag = panel["element"];
		const Point at = WidgetLayout::point(tag, Point());
		const auto * sect = CultivationLogic::sect(cb, town->getOwner());
		std::string element = rule->element;
		if(element.empty() && sect && sect->spellElement >= 0 && sect->spellElement < static_cast<int>(r->elementOrder.size()))
			element = r->elementOrder[sect->spellElement];
		const GameResID main = CultivationLogic::mainResource(*r, selectedSchool, sect, town);
		const std::string text = element.empty() ? inkText("elementUnset")
			: format("element", {inkText("elementName." + element), main.hasValue() ? main.toResource()->getNameTranslated() : ""});
		parts.push_back(picture(tag["image"], at));
		parts.push_back(std::make_shared<CLabel>(at.x + number(tag["w"]) / 2, at.y + number(tag["h"]) / 2, WidgetLayout::font(tag["font"], FONT_TINY),
			ETextAlignment::CENTER, WidgetLayout::color(tag["color"], Colors::WHITE), text));
	}
	parts.push_back(label(panel["line"], statusLine(selectedSchool)));

	// 境界轨
	const JsonNode & track = panel["track"];
	const int diaSize = number(track["diaSize"], 14);
	for(int realm = 1; realm <= 5; ++realm)
	{
		const NodeState state = realmState(selectedSchool, realm);
		const Point at(number(track["x"]) + static_cast<int>(std::lround(track["step"].Float() * (realm - 1))), number(track["y"]));
		if(realm < 5)
		{
			const NodeState lineState = realmState(selectedSchool, realm + 1);
			const JsonNode & line = lineState == NodeState::DONE ? node["trackLine"] : track["line"][stateKey(static_cast<int>(lineState))];
			parts.push_back(picture(line, at + Point(number(track["lineDx"]), diaSize / 2 - 1 + number(track["lineDy"]))));
		}
		parts.push_back(picture(state == NodeState::DONE ? node["trackDia"] : track["dia"][stateKey(static_cast<int>(state))], at));
		const JsonNode & labelNode = track["label"];
		parts.push_back(std::make_shared<CLabel>(at.x + diaSize / 2, at.y + number(labelNode["dy"]), WidgetLayout::font(labelNode["font"], FONT_TINY), ETextAlignment::TOPCENTER,
			WidgetLayout::color(labelNode["colors"][stateKey(static_cast<int>(state))], Colors::WHITE), realmName(realm)));
	}
	parts.push_back(picture(panel["rule1"]["image"], WidgetLayout::point(panel["rule1"], Point())));

	// 下一境标题与说明
	const int shown = allDone ? r->realmCount() - 1 : next;
	const std::string heading = allDone ? inkText("headingDone") : format("heading", {realmName(next)});
	parts.push_back(label(panel["heading"], heading, Point(), ETextAlignment::TOPLEFT, JsonNode(std::string(allDone ? "#E9DFC6" : project ? "#F1A07A" : "#F0C36A"))));
	{
		const JsonNode & desc = panel["desc"];
		const Point headAt = WidgetLayout::point(panel["heading"], Point());
		const int x = headAt.x + textWidth(WidgetLayout::font(panel["heading"]["font"], FONT_BIG), heading) + 10;
		const std::string text = allDone ? format("descDone", {rule->name}) : format("desc." + std::to_string(next), {rule->name});
		parts.push_back(std::make_shared<CLabel>(x, WidgetLayout::point(desc, Point()).y, WidgetLayout::font(desc["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(desc["color"], Colors::WHITE), text));
	}

	// 三张分支卡
	const JsonNode & cards = panel["cards"];
	for(int b = 0; b < 3; ++b)
	{
		const Point at(number(cards["x"]) + static_cast<int>(std::lround(cards["step"].Float() * b)), number(cards["y"]));
		parts.push_back(picture(cards["card"], at));
		parts.push_back(picture(pick(node["icons"]["art"], b), at + Point(0, number(cards["artDy"]))));
		const std::string branchKey = key + ".branch." + std::to_string(b + 1);
		const JsonNode & roleColor = pick(cards["roleColors"], b);
		if(shown <= 1)
		{
			// 炼气还没分支：卡片压暗，中间写“筑基起分三条分支”
			parts.push_back(picture(cards["dim"], at + Point(0, number(cards["artDy"]))));
			parts.push_back(label(cards["name"], inkText(branchKey + ".name"), at, ETextAlignment::TOPLEFT, JsonNode(std::string("#8F8676"))));
			parts.push_back(label(cards["later"], inkText("branchLater"), at, ETextAlignment::TOPCENTER));
			continue;
		}
		const bool mastery = shown == 4;
		const std::string name = mastery ? inkText(branchKey + ".mastery") : inkText(branchKey + ".name");
		parts.push_back(label(cards["name"], name, at));
		const JsonNode & nameNode = cards["name"];
		const Point roleAt = at + WidgetLayout::point(cards["role"], Point())
			+ Point(textWidth(WidgetLayout::font(nameNode["font"], FONT_SMALL), name) + 4, 0);
		parts.push_back(std::make_shared<CLabel>(roleAt.x, roleAt.y, WidgetLayout::font(cards["role"]["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(roleColor, Colors::WHITE), mastery ? inkText("mastery") : inkText(branchKey + ".role")));
		std::string effect;
		switch(shown)
		{
			case 2: effect = inkText(branchKey + ".entry"); break;
			case 3: effect = inkText("formCore"); break;
			case 4: effect = inkText(branchKey + ".masteryShort"); break;
			default: effect = inkText("formSpirit"); break;
		}
		parts.push_back(label(cards["effect"], effect, at));
		const int school = selectedSchool;
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(number(cards["card"]["w"], 103), number(cards["card"]["h"], 113))), nullptr,
			guarded([this, school, shown, b](){ showBranchPopup(school, shown, b + 1); })));
	}

	// 此境所得
	{
		std::string gain = inkText(key + ".gain." + std::to_string(shown));
		if(gain.empty())
			gain = inkText(key + ".gate." + std::to_string(shown));
		parts.push_back(label(panel["gain"], format("gainForm", {inkText("gain"), gain})));
	}
	parts.push_back(picture(panel["rule2"]["image"], WidgetLayout::point(panel["rule2"], Point())));

	if(allDone)
	{
		parts.push_back(label(panel["condTitle"], format("descDone", {rule->name})));
	}
	else if(project)
	{
		buildProgress(panel, *project);
	}
	else
	{
		parts.push_back(label(panel["condTitle"], inkText("conditions")));
		buildConditions(panel["cond"], selectedSchool, next, 2);
		parts.push_back(label(panel["costTitle"], inkText("cost")));
		buildCost(panel["cost"], selectedSchool, next);
		buildTime(panel, selectedSchool, next);
	}

	// 展开竖谱、立项
	const JsonNode & expand = panel["expand"];
	parts.push_back(std::make_shared<CButton>(WidgetLayout::point(expand, Point()), AnimationPath::fromJson(expand["image"]), CButton::tooltip(),
		guarded([this]()
		{
			ENGINE->dispatchMainThread(guarded([this]()
			{
				view = View::TREE;
				build();
			}));
		}), EShortcut::GLOBAL_ACCEPT));
	const auto check = CultivationLogic::canStartResearch(town, selectedSchool, cb.getResourceAmount());
	buildPrimary(panel["primary"], selectedSchool, check == CultivationLogic::EResearchCheck::OK);
}

void CInkResearchWindow::buildPrimary(const JsonNode & node, int school, bool enabled)
{
	OBJECT_CONSTRUCTION;
	auto r = CultivationLogic::rules(*GAME->interface()->cb);
	const bool allDone = nextRealm(school) >= r->realmCount();
	const JsonNode & image = allDone ? node["done"] : running(school) ? node["running"] : node["research"];
	auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(image), CButton::tooltip(),
		guarded([this, school](){ startResearch(school); }), EShortcut::NONE);
	button->block(!enabled);
	parts.push_back(button);
}

/// 立项条件：逐境、藏经阁层数（全宗最高一座）、本宗修士境界（写出够格的修士）、立项槽（全宗合计）
void CInkResearchWindow::buildConditions(const JsonNode & node, int school, int realm, int columns)
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	const PlayerColor player = town->getOwner();
	struct Item
	{
		bool ok;
		std::string text;
		std::string note;
	};
	std::vector<Item> items;

	const int done = researched(school);
	if(realm <= 1)
		items.push_back({true, inkText("cond.first"), inkText("cond.firstNote")});
	else if(done >= realm - 1)
		items.push_back({true, format("cond.prev", {realmName(realm - 1)}), inkText("cond.prevNote")});
	else
		items.push_back({false, format("lock.prev", {realmName(realm - 1)}), inkText("cond.prevNote")});

	const int libraryCap = CultivationLogic::maxLibraryLevel(cb, player);
	if(libraryCap >= realm)
		items.push_back({true, format("cond.library", {WidgetLayout::chineseNumber(libraryCap)}), format("cond.libraryNote", {realmName(std::min(libraryCap, r->realmCount() - 1))})});
	else
		items.push_back({false, format("cond.libraryNeed", {WidgetLayout::chineseNumber(realm)}), libraryCap > 0 ? format("cond.library", {WidgetLayout::chineseNumber(libraryCap)}) : inkText("noLibrary")});

	const int need = r->researchHeroRequirement(realm);
	const int best = CultivationLogic::maxHeroRealm(cb, player);
	{
		std::vector<const CGHeroInstance *> qualified;
		for(const auto * hero : cb.getHeroesInfo())
			if(CultivationLogic::heroRealm(*r, hero) >= need)
				qualified.push_back(hero);
		std::sort(qualified.begin(), qualified.end(), [&r](const CGHeroInstance * a, const CGHeroInstance * b)
		{
			return CultivationLogic::heroRealm(*r, a) > CultivationLogic::heroRealm(*r, b);
		});
		const std::string text = need <= 1 ? inkText("cond.heroAny") : format("cond.hero", {realmName(need)});
		std::string note;
		if(qualified.empty())
			note = format("heroesNone", {realmName(std::max(need, 1)) + "修士"});
		else
		{
			const auto * first = qualified.front();
			note = GAME->translator().translate(first->getNameTextID()) + "（" + realmName(CultivationLogic::heroRealm(*r, first)) + "）";
			if(qualified.size() > 1)
				note += format("heroesMoreCount", {}, {static_cast<int>(qualified.size())});
		}
		items.push_back({best >= need, text, note});
	}

	const auto * sect = CultivationLogic::sect(cb, player);
	const int used = sect ? static_cast<int>(sect->projects.size()) : 0;
	const int slots = CultivationLogic::researchSlots(cb, player);
	if(running(school))
		items.push_back({true, inkText("cond.running"), format("cond.slot", {}, {used, slots})});
	else
		items.push_back({used < slots, format("cond.slot", {}, {used, slots}), inkText(used < slots ? "cond.slotFree" : "cond.slotFull")});

	const EFonts font = WidgetLayout::font(node["font"], FONT_TINY);
	const int textDx = number(node["textDx"], 18);
	for(int i = 0; i < static_cast<int>(items.size()); ++i)
	{
		const Point at(number(node["x"]) + static_cast<int>(std::lround(node["dx"].Float() * (i % columns))),
			number(node["y"]) + static_cast<int>(std::lround(node["dy"].Float() * (i / columns))));
		parts.push_back(picture(node["mark"][items[i].ok ? "ok" : "no"], at));
		const JsonNode & color = items[i].ok ? node["color"] : JsonNode(std::string("#E8806E"));
		parts.push_back(std::make_shared<CLabel>(at.x + textDx, at.y + 1, font, ETextAlignment::TOPLEFT, WidgetLayout::color(color, Colors::WHITE), items[i].text));
		parts.push_back(std::make_shared<CLabel>(at.x + textDx + textWidth(font, items[i].text) + 6, at.y + 1, font, ETextAlignment::TOPLEFT,
			WidgetLayout::color(node["noteColor"], Colors::WHITE), items[i].note));
	}
}

void CInkResearchWindow::buildCost(const JsonNode & node, int school, int realm)
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	const auto * sect = CultivationLogic::sect(cb, town->getOwner());
	const ResourceSet cost = CultivationLogic::researchCost(*r, school, realm, sect, town);
	const int iconSize = number(node["icon"], 18);
	const int perRow = std::max(1, number(node["perRow"], 3));
	const EFonts font = WidgetLayout::font(node["font"], FONT_SMALL);
	int index = 0;
	for(const auto & resource : resourceOrder())
	{
		if(!cost[resource])
			continue;
		const Point at(number(node["x"]) + static_cast<int>(std::lround(node["dx"].Float() * (index % perRow))),
			number(node["y"]) + static_cast<int>(std::lround(node["dy"].Float() * (index / perRow))));
		const int have = cb.getResourceAmount(resource);
		const bool enough = have >= cost[resource];
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(resource), Rect(at.x, at.y, iconSize, iconSize), false));
		const std::string amount = TextOperations::formatMetric(cost[resource], 6);
		parts.push_back(std::make_shared<CLabel>(at.x + iconSize + 4, at.y + iconSize / 2, font, ETextAlignment::CENTERLEFT,
			WidgetLayout::color(enough ? node["color"] : node["shortColor"], Colors::WHITE), amount));
		if(!enough)
			parts.push_back(std::make_shared<CLabel>(at.x + iconSize + 4 + textWidth(font, amount) + 3, at.y + iconSize / 2, FONT_TINY, ETextAlignment::CENTERLEFT,
				WidgetLayout::color(node["haveColor"], Colors::WHITE), "/ " + TextOperations::formatMetric(have, 6)));
		++index;
	}
}

/// 用时：在本城立项的估算回合；下一行写组成（基础、藏经阁、本流派修士驻城）；修士不在城里时提示回城可再快
void CInkResearchWindow::buildTime(const JsonNode & panel, int school, int realm)
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	if(realm <= 0 || realm >= static_cast<int>(r->research.size()))
		return;
	const auto * rule = r->school(school);
	parts.push_back(label(panel["timeTitle"], inkText("time")));
	parts.push_back(label(panel["time"], format("turns", {}, {estimateTurns(school, realm)})));

	std::vector<std::string> pieces = {format("timeBase", {turnsText(r->research[realm].turns)})};
	const int level = CultivationLogic::libraryLevel(town);
	if(level > 0 && level <= static_cast<int>(r->researchSpeedPercent.size()) && r->researchSpeedPercent[level - 1] != 0)
		pieces.push_back(format("timeLibrary", {format("level", {WidgetLayout::chineseNumber(level)})}, {r->researchSpeedPercent[level - 1]}));
	bool heroHere = false;
	for(const auto * hero : {town->getVisitingHero(), town->getGarrisonHero()})
		if(hero && CultivationLogic::heroSchool(*r, hero) == school)
			heroHere = true;
	if(heroHere)
		pieces.push_back(format("timeHero", {rule ? rule->name : ""}, {r->researchHeroBonusPercent}));
	std::string note = pieces.front();
	for(size_t i = 1; i < pieces.size(); ++i)
		note += inkText("status.sep") + pieces[i];
	parts.push_back(label(panel["timeNote"], note));

	// 提示：法修还没定五行时写会随本城灵脉定成什么；否则本流派修士不在城里时提示驻城加速
	const auto * sect = CultivationLogic::sect(cb, town->getOwner());
	std::string hint;
	if(rule && rule->element.empty() && (!sect || sect->spellElement < 0) && town->cultivation.vein >= 0 && town->cultivation.vein < static_cast<int>(r->elementOrder.size()))
	{
		const GameResID main = CultivationLogic::mainResource(*r, school, sect, town);
		hint = format("elementHint", {inkText("elementName." + r->elementOrder[town->cultivation.vein]), main.hasValue() ? main.toResource()->getNameTranslated() : ""});
	}
	else if(!heroHere && r->researchHeroBonusPercent > 0)
		hint = format("timeHint", {rule ? rule->name : ""}, {r->researchHeroBonusPercent});
	if(!hint.empty())
		parts.push_back(label(panel["hint"], hint));
}

/// 研究中：进度百分比、剩余回合、进度条、在哪座城研究
void CInkResearchWindow::buildProgress(const JsonNode & panel, const CultivationResearch & project)
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	const JsonNode & node = panel["progress"].isStruct() ? panel["progress"] : inkLayout()["tree"]["panel"]["progress"];
	// 总谱右栏没有单列进度位置：标题行放在“立项条件”处，进度条放在条件第一行
	Point offset;
	if(!panel["progress"].isStruct())
		offset = WidgetLayout::point(panel["condTitle"], Point()) - WidgetLayout::point(node["title"], Point());
	parts.push_back(label(node["title"], inkText("progress"), offset));
	parts.push_back(label(node["value"], std::to_string(project.progress / 100) + "%", offset));
	parts.push_back(label(node["left"], format("progressLeft", {}, {turnsLeft(project)}), offset));
	const Point barAt = WidgetLayout::point(node["bg"], Point()) + offset;
	parts.push_back(picture(node["bg"]["image"], barAt));
	const int width = number(node["fill"]["w"], 228);
	const int fill = std::clamp(width * project.progress / 10000, 0, width);
	if(fill > 0)
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["fill"]["image"]), Rect(0, 0, fill, 7), barAt.x, barAt.y));
	const auto * where = cb.getTown(project.town);
	parts.push_back(label(node["town"], format("progressTown", {where ? GAME->translator().translate(where->getNameTextID()) : ""}, {r->researchHeroBonusPercent}), offset));
}

// ---------------- 传承竖谱 ----------------

void CInkResearchWindow::buildTree()
{
	buildSchoolList();
	buildSlots();
	buildTreeNodes();
	buildTreePanel();
}

void CInkResearchWindow::buildSchoolList()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & list = inkLayout()["tree"]["list"];
	auto r = CultivationLogic::rules(*GAME->interface()->cb);
	const auto order = schoolOrder();
	for(int i = 0; i < static_cast<int>(order.size()); ++i)
	{
		const int school = order[i].first;
		const JsonNode & node = *order[i].second;
		const Point at(number(list["x"]), number(list["y"]) + static_cast<int>(std::lround(list["step"].Float() * i)));
		if(school == selectedSchool)
			parts.push_back(picture(list["sel"], at));
		const NodeState state = schoolState(school);
		const bool learned = researched(school) > 0;
		parts.push_back(picture(learned || state != NodeState::LOCKED ? node["icons"]["face"] : node["icons"]["faceDim"], at + WidgetLayout::point(list["face"], Point())));
		const auto * rule = r->school(school);
		parts.push_back(label(list["name"], rule ? rule->name : "", at, ETextAlignment::TOPLEFT, learned ? node["textColor"] : list["name"]["dimColor"]));
		const JsonNode & pips = list["pips"];
		for(int realm = 1; realm <= 5; ++realm)
		{
			const NodeState pipState = realmState(school, realm);
			const Point pipAt = at + Point(number(pips["x"]) + static_cast<int>(std::lround(pips["step"].Float() * (realm - 1))), number(pips["y"]));
			parts.push_back(picture(pipState == NodeState::DONE ? node["pip"] : pips[stateKey(static_cast<int>(pipState))], pipAt));
		}
		parts.push_back(label(list["status"], statusLine(school, true), at, ETextAlignment::TOPLEFT, list["status"]["colors"][stateKey(static_cast<int>(state))]));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(number(list["w"]), number(list["h"]))), guarded([this, school]()
		{
			ENGINE->dispatchMainThread(guarded([this, school]()
			{
				if(selectedSchool == school)
					return;
				selectSchool(school);
				build();
			}));
		}), nullptr, rule ? rule->name : ""));
	}
}

/// 左栏下方立项槽：研究中的排前，至多两格，余下写在计数里
void CInkResearchWindow::buildSlots()
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	const JsonNode & node = inkLayout()["tree"]["slots"];
	const auto * sect = CultivationLogic::sect(cb, town->getOwner());
	const int used = sect ? static_cast<int>(sect->projects.size()) : 0;
	const int slots = CultivationLogic::researchSlots(cb, town->getOwner());
	parts.push_back(label(node["title"], inkText("slotsTitle")));
	parts.push_back(label(node["count"], std::to_string(used) + " / " + std::to_string(slots), Point(), ETextAlignment::TOPLEFT,
		used >= slots ? node["count"]["fullColor"] : JsonNode()));
	parts.push_back(label(node["note"], inkText("slotsNote")));
	const int shown = std::min(std::max(slots, used), 2);
	for(int i = 0; i < shown; ++i)
	{
		const Point at(number(node["x"]), number(node["y"]) + static_cast<int>(std::lround(node["step"].Float() * i)));
		if(sect && i < used)
		{
			const auto & project = sect->projects[i];
			const JsonNode & schoolJson = schoolNode(project.school);
			parts.push_back(picture(node["card"], at));
			if(schoolJson["icons"]["slot"].isString())
				parts.push_back(picture(schoolJson["icons"]["slot"], at + WidgetLayout::point(node["face"], Point())));
			const auto * rule = r->school(project.school);
			parts.push_back(label(node["name"], format("slotName", {rule ? rule->name : "", realmName(project.realm)}), at));
			parts.push_back(label(node["left"], format("slotLeft", {}, {turnsLeft(project)}), at, ETextAlignment::TOPRIGHT));
			const JsonNode & bar = node["bar"];
			const int width = number(bar["w"], 101);
			const int fill = std::clamp(width * project.progress / 10000, 0, width);
			const Point barAt = at + WidgetLayout::point(bar, Point());
			if(fill > 0)
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(bar["image"]), Rect(0, 0, fill, 4), barAt.x, barAt.y));
		}
		else
		{
			parts.push_back(picture(node["empty"], at));
			parts.push_back(label(node["emptyText"], inkText("slotEmpty"), at, ETextAlignment::TOPCENTER));
		}
	}
	parts.push_back(label(node["foot"], format("leftNote", {}, {r->researchHeroBonusPercent})));
}

void CInkResearchWindow::buildTreeNodes()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & tree = inkLayout()["tree"];
	const JsonNode & node = schoolNode(selectedSchool);
	const std::string key = node["key"].String();
	const JsonNode & rows = tree["rows"];
	const auto rowY = [&rows](int realm){ return number(rows["y"][std::to_string(realm)]); };
	const int bandH = number(rows["bandH"], 89);

	// 行：研究中 / 可立项那一行铺底；境界名、状态签、门槛小字；点行选这一境
	for(int realm = 1; realm <= 5; ++realm)
	{
		const NodeState state = realmState(selectedSchool, realm);
		const int y = rowY(realm);
		if(state == NodeState::RUNNING || state == NodeState::AVAILABLE)
			parts.push_back(picture(rows["band"][state == NodeState::RUNNING ? "ing" : "av"], Point(number(rows["bandX"]), y - bandH / 2)));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(number(rows["hotX"]), y - bandH / 2, number(rows["hotW"]), bandH), guarded([this, realm]()
		{
			ENGINE->dispatchMainThread(guarded([this, realm]()
			{
				selectedRealm = realm;
				build();
			}));
		})));
	}

	// 线（在节点下面）
	const auto lineState = [this](int realm)
	{
		return realmState(selectedSchool, realm);
	};
	for(int b = 0; b < 3; ++b)
		for(int s = 0; s < 4; ++s)
		{
			const JsonNode & seg = pick(pick(tree["lines"], b), s)[stateKey(static_cast<int>(lineState(s + 2)))];
			parts.push_back(picture(seg["image"], WidgetLayout::point(seg, Point())));
		}

	for(int realm = 1; realm <= 5; ++realm)
	{
		const NodeState state = realmState(selectedSchool, realm);
		const int y = rowY(realm);
		const JsonNode & realmNode = rows["realm"];
		parts.push_back(std::make_shared<CLabel>(number(realmNode["x"]), y + number(realmNode["y"]), WidgetLayout::font(realmNode["font"], FONT_BIG), ETextAlignment::TOPLEFT,
			WidgetLayout::color(realmNode["colors"][stateKey(static_cast<int>(state))], Colors::WHITE), realmName(realm)));
		if(realm == selectedRealm)
			parts.push_back(picture(rows["marker"]["image"], Point(number(rows["marker"]["x"]) - 4, y + number(realmNode["y"]) + 7)));
		const JsonNode & tag = rows["tag"];
		const Point tagAt(number(tag["x"]), y + number(tag["dy"]));
		if(state == NodeState::LOCKED)
		{
			std::string why;
			const auto & cb = *GAME->interface()->cb;
			auto r = CultivationLogic::rules(cb);
			if(realm > nextRealm(selectedSchool))
				why = format("lock.prev", {realmName(realm - 1)});
			else if(CultivationLogic::maxLibraryLevel(cb, town->getOwner()) < realm)
				why = format("lock.library", {WidgetLayout::chineseNumber(realm)});
			else
				why = format("lock.hero", {realmName(r->researchHeroRequirement(realm))});
			parts.push_back(std::make_shared<CLabel>(number(tag["lock"]["x"]), y + number(tag["lock"]["y"]), WidgetLayout::font(tag["lock"]["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(tag["lock"]["color"], Colors::WHITE), why));
		}
		else
		{
			const std::string kind = stateKey(static_cast<int>(state));
			parts.push_back(picture(tag["images"][kind], tagAt));
			std::string text = inkText("tag." + kind);
			if(state == NodeState::RUNNING)
				text = format("tag.ing", {}, {turnsLeft(*running(selectedSchool))});
			parts.push_back(std::make_shared<CLabel>(tagAt.x + number(tag["textDx"]), tagAt.y + number(tag["textDy"]), WidgetLayout::font(tag["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(tag["colors"][kind], Colors::WHITE), text));
		}
		const JsonNode & gate = rows["gate"];
		parts.push_back(std::make_shared<CLabel>(number(gate["x"]), y + number(gate["y"]), WidgetLayout::font(gate["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(state == NodeState::LOCKED ? gate["lockColor"] : gate["color"], Colors::WHITE), inkText(key + ".gate." + std::to_string(realm))));
	}

	// 根：炼气流派入门
	{
		const JsonNode & root = tree["root"];
		const NodeState state = realmState(selectedSchool, 1);
		const Point center = WidgetLayout::point(root, Point());
		const int size = number(root["size"], 56);
		buildNode(root["ring"], center, size, state == NodeState::LOCKED ? node["icons"]["rootDim"] : node["icons"]["root"], state, selectedRealm == 1);
		const auto * rule = CultivationLogic::rules(*GAME->interface()->cb)->school(selectedSchool);
		const bool lock = state == NodeState::LOCKED;
		parts.push_back(label(root["name"], format("rootName", {rule ? rule->name : ""}), Point(), ETextAlignment::TOPLEFT, lock ? root["name"]["lockColor"] : JsonNode()));
		parts.push_back(label(root["sub"], inkText(key + ".gate.1"), Point(), ETextAlignment::TOPLEFT, lock ? root["sub"]["lockColor"] : JsonNode()));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(center - Point(size / 2, size / 2), Point(size, size)), guarded([this]()
		{
			ENGINE->dispatchMainThread(guarded([this](){ selectedRealm = 1; build(); }));
		})));
	}

	// 分支：筑基 … 化神，每境三枚
	const JsonNode & branches = tree["branches"];
	const int size = number(branches["size"], 44);
	for(int realm = 2; realm <= 5; ++realm)
	{
		const NodeState state = realmState(selectedSchool, realm);
		const bool lock = state == NodeState::LOCKED;
		const int y = rowY(realm);
		for(int b = 0; b < 3; ++b)
		{
			const Point center(number(pick(branches["x"], b)), y);
			const JsonNode & icon = pick(pick(node["icons"]["branches"], realm - 2), b);
			buildNode(branches["ring"], center, size, lock ? icon["dim"] : icon["icon"], state, realm == selectedRealm);
			const std::string branchKey = key + ".branch." + std::to_string(b + 1);
			const bool mastery = realm == 4;
			const std::string name = inkText(branchKey + (mastery ? ".mastery" : ".name"));
			const JsonNode & nameNode = branches["name"];
			const EFonts nameFont = WidgetLayout::font(nameNode["font"], FONT_SMALL);
			const Point nameAt = center + Point(number(nameNode["dx"]), number(nameNode["dy"]));
			parts.push_back(std::make_shared<CLabel>(nameAt.x, nameAt.y, nameFont, ETextAlignment::TOPLEFT,
				WidgetLayout::color(lock ? nameNode["lockColor"] : nameNode["color"], Colors::WHITE), name));
			const JsonNode & role = branches["role"];
			parts.push_back(std::make_shared<CLabel>(nameAt.x + textWidth(nameFont, name) + number(role["gap"], 4), nameAt.y + 3, WidgetLayout::font(role["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(pick(branches["colors"], b), Colors::WHITE), mastery ? inkText("mastery") : inkText(branchKey + ".role")));
			std::string sub;
			switch(realm)
			{
				case 2: sub = inkText(branchKey + ".entry"); break;
				case 3: sub = inkText("formCore"); break;
				case 4: sub = inkText(branchKey + ".masteryShort"); break;
				default: sub = inkText("formSpirit"); break;
			}
			const JsonNode & subNode = branches["sub"];
			parts.push_back(std::make_shared<CLabel>(center.x + number(subNode["dx"]), center.y + number(subNode["dy"]), WidgetLayout::font(subNode["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(lock ? subNode["lockColor"] : subNode["color"], Colors::WHITE), sub));
			const int school = selectedSchool;
			parts.push_back(std::make_shared<CInkHotspot>(Rect(center - Point(size / 2, size / 2), Point(size, size)),
				guarded([this, realm]()
				{
					ENGINE->dispatchMainThread(guarded([this, realm](){ selectedRealm = realm; build(); }));
				}),
				guarded([this, school, realm, b](){ showBranchPopup(school, realm, b + 1); })));
		}
	}
}

void CInkResearchWindow::buildTreePanel()
{
	OBJECT_CONSTRUCTION;
	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	const auto * rule = r->school(selectedSchool);
	if(!rule)
		return;
	const JsonNode & panel = inkLayout()["tree"]["panel"];
	const JsonNode & node = schoolNode(selectedSchool);
	const std::string key = node["key"].String();
	const int realm = selectedRealm;
	const NodeState state = realmState(selectedSchool, realm);
	const std::string kind = stateKey(static_cast<int>(state));

	parts.push_back(label(panel["small"], rule->name + inkText("status.sep") + inkText("ordinal." + std::to_string(realm))));
	parts.push_back(label(panel["title"], format("heading", {realmName(realm)}), Point(), ETextAlignment::TOPLEFT, panel["title"]["colors"][kind]));
	{
		const JsonNode & tag = panel["tag"];
		const Point at = WidgetLayout::point(tag, Point());
		parts.push_back(picture(tag["image"], at));
		std::string text;
		switch(state)
		{
			case NodeState::DONE: text = inkText("tagDone"); break;
			case NodeState::AVAILABLE: text = inkText("tag.av"); break;
			case NodeState::RUNNING: text = inkText("tagRunning"); break;
			default: text = inkText("status.none"); break;
		}
		parts.push_back(std::make_shared<CLabel>(at.x + number(tag["w"]) / 2, at.y + number(tag["h"]) / 2, WidgetLayout::font(tag["font"], FONT_TINY), ETextAlignment::CENTER,
			WidgetLayout::color(tag["color"], Colors::WHITE), text));
	}
	{
		const JsonNode & desc = panel["desc"];
		parts.push_back(std::make_shared<CMultiLineLabel>(Rect(WidgetLayout::point(desc, Point()), Point(number(desc["w"]), number(desc["h"]))),
			WidgetLayout::font(desc["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(desc["color"], Colors::WHITE),
			format("descLong", {rule->name, realmName(realm)})));
	}

	// 此境所得：炼气一枚流派图标，筑基起三枚分支图标；下写一行所得
	parts.push_back(label(panel["gainTitle"], inkText("gain")));
	const JsonNode & gain = panel["gain"];
	if(realm <= 1)
	{
		const Point at = WidgetLayout::point(gain, Point());
		parts.push_back(picture(node["icons"]["slot"], at));
		parts.push_back(label(gain["label"], format("rootName", {rule->name}), at, ETextAlignment::TOPCENTER));
	}
	else
	{
		for(int b = 0; b < 3; ++b)
		{
			const Point at = WidgetLayout::point(gain, Point()) + Point(static_cast<int>(std::lround(gain["step"].Float() * b)), 0);
			parts.push_back(picture(pick(pick(node["icons"]["branches"], realm - 2), b)["small"], at));
			const std::string branchKey = key + ".branch." + std::to_string(b + 1);
			parts.push_back(label(gain["label"], inkText(branchKey + (realm == 4 ? ".mastery" : ".name")), at, ETextAlignment::TOPCENTER, pick(inkLayout()["tree"]["branches"]["colors"], b)));
			const int school = selectedSchool;
			parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(34, 34)), nullptr, guarded([this, school, realm, b](){ showBranchPopup(school, realm, b + 1); })));
		}
	}
	{
		std::string text = inkText(key + ".gain." + std::to_string(realm));
		if(text.empty())
			text = inkText(key + ".gate." + std::to_string(realm));
		const JsonNode & line = panel["gainLine"];
		parts.push_back(std::make_shared<CMultiLineLabel>(Rect(WidgetLayout::point(line, Point()), Point(number(panel["desc"]["w"], 228), 26)),
			WidgetLayout::font(line["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(line["color"], Colors::WHITE), text));
	}
	parts.push_back(picture(panel["rule1"]["image"], WidgetLayout::point(panel["rule1"], Point())));

	const auto * project = running(selectedSchool);
	if(state == NodeState::DONE)
	{
		parts.push_back(label(panel["condTitle"], inkText("tagDone") + inkText("status.sep") + inkText("tagShared")));
	}
	else if(state == NodeState::RUNNING && project)
	{
		buildProgress(panel, *project);
	}
	else
	{
		parts.push_back(label(panel["condTitle"], inkText("conditions")));
		buildConditions(panel["cond"], selectedSchool, realm, 1);
		parts.push_back(label(panel["condNote"], inkText("condNote")));
		parts.push_back(picture(panel["rule2"]["image"], WidgetLayout::point(panel["rule2"], Point())));
		parts.push_back(label(panel["costTitle"], inkText("cost")));
		buildCost(panel["cost"], selectedSchool, realm);
		buildTime(panel, selectedSchool, realm);
	}

	const auto check = CultivationLogic::canStartResearch(town, selectedSchool, cb.getResourceAmount());
	buildPrimary(panel["primary"], selectedSchool, realm == nextRealm(selectedSchool) && check == CultivationLogic::EResearchCheck::OK);
}
