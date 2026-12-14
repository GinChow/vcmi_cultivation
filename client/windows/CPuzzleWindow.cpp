/*
 * CPuzzleWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CPuzzleWindow.h"
#include "../widgets/WidgetLayout.h"

#include "../CPlayerInterface.h"
#include "../adventureMap/CResDataBar.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/TextAlignment.h"
#include "../gui/Shortcut.h"
#include "../mapView/MapView.h"
#include "../PlayerLocalState.h"
#include "render/ColorFilter.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "media/ISoundPlayer.h"
#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"

#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/faction/CFaction.h"
#include "../../lib/entities/faction/CTownHandler.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/StartInfo.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/pathfinder/CGPathNode.h"
#include "../../lib/texts/MetaString.h"


/// 藏宝图布局：gameWindows.json 的 "puzzle" 节（模组换皮用）——窗口选项、关闭按钮位置与图、标题位置与字色、
/// 是否画舆图外那圈 3 像素黑框。没有布局文件时按原版。
static const JsonNode & puzzleLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["puzzle"];
}

/// 水墨整屏版布局（概念图 21，逻辑像素）：没有这节时按原版 / 青绿版
static const JsonNode & puzzleInk()
{
	return puzzleLayout()["ink"];
}

static std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkPuzzle." + key);
}

/// 按亮度把颜色映射到 dark..light 之间（拼块转纸色 / 金色用）
static ColorFilter toneFilter(const JsonNode & dark, const JsonNode & light)
{
	const ColorRGBA d = WidgetLayout::color(dark, ColorRGBA(90, 70, 48));
	const ColorRGBA l = WidgetLayout::color(light, ColorRGBA(227, 214, 184));
	auto channel = [](uint8_t lo, uint8_t hi)
	{
		const float span = (hi - lo) / 255.f;
		return std::array<float, 4>{0.30f * span, 0.59f * span, 0.11f * span, lo / 255.f};
	};
	const auto r = channel(d.r, l.r);
	const auto g = channel(d.g, l.g);
	const auto b = channel(d.b, l.b);
	return ColorFilter::genMuxerShifter({r[0], r[1], r[2], r[3]}, {g[0], g[1], g[2], g[3]}, {b[0], b[1], b[2], b[3]}, 1.f);
}

CPuzzleWindow::CPuzzleWindow(const int3 & GrailPos, double discoveredRatio)
	: CWindowObject(puzzleInk().isStruct() ? PLAYER_COLORED : WidgetLayout::windowOptions(puzzleLayout()["window"], PLAYER_COLORED | BORDERED),
		puzzleInk().isStruct() ? ImagePath::fromJson(puzzleInk()["background"]) : ImagePath::builtin("PUZZLE")),
	grailPos(GrailPos),
	currentAlpha(ColorRGBA::ALPHA_OPAQUE)
{
	OBJECT_CONSTRUCTION;

	ENGINE->sound().playSound(soundBase::OBELISK);
	if(puzzleInk().isStruct())
	{
		initInk(discoveredRatio);
		return;
	}

	quitb = std::make_shared<CButton>(Point(670, 538), AnimationPath::builtin("IOK6432.DEF"), CButton::tooltip(LIBRARY->generaltexth->allTexts[599]), std::bind(&CPuzzleWindow::close, this), EShortcut::GLOBAL_RETURN);
	quitb->setBorderColor(Colors::METALLIC_GOLD);
	const auto & layout = puzzleLayout();
	if(layout["quit"].isStruct())
	{
		quitb->setBorderColor(std::nullopt);
		WidgetLayout::applyButton(quitb, layout["quit"]);
	}

	mapView = std::make_shared<PuzzleMapView>(Point(8,8), Point(592, 544), grailPos);
	mapView->needFullUpdate = true;

	logo = std::make_shared<CPicture>(ImagePath::builtin("PUZZLOGO"), 607, 3);
	title = WidgetLayout::label(layout["title"], Point(700, 95), FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->allTexts[463]);
	resDataBar = std::make_shared<CResDataBar>(ImagePath::builtin("ARESBAR.bmp"), 3, 575, 32, 2, 85, 85);

	FactionID faction = GAME->interface()->cb->getStartInfo()->playerInfos.find(GAME->interface()->playerID)->second.castle;

	auto & puzzleMap = faction.toFaction()->puzzleMap;

	for(auto & elem : puzzleMap)
	{
		const SPuzzleInfo & info = elem;

		auto piece = std::make_shared<CPicture>(info.filename, info.position.x + 1, info.position.y);
		piece->needRefresh = true;

		//piece that will slowly disappear
		if(info.whenUncovered <= GameConstants::PUZZLE_MAP_PIECES * discoveredRatio)
		{
			piecesToRemove.push_back(piece);
			piece->recActions = piece->recActions & ~SHOWALL;
		}
		else
		{
			visiblePieces.push_back(piece);
		}
	}

	if(layout["mapBorder"].isNull() || layout["mapBorder"].Bool())
	{
		border = std::make_shared<GraphicalPrimitiveCanvas>(Rect(Point(6,6), Point(596, 548)));
		for(int i = 0; i < 3; i++)
			border->addRectangle(Point(i, i), Point(border->pos.w - i * 2, border->pos.h - i * 2), Colors::BLACK);
	}
}

void CPuzzleWindow::initInk(double discoveredRatio)
{
	const JsonNode & ink = puzzleInk();
	const auto closeHint = CButton::tooltip(LIBRARY->generaltexth->allTexts[599]);
	const JsonNode & backNode = ink["back"];
	inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), closeHint,
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	const JsonNode & closeNode = ink["close"];
	quitb = std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), closeHint,
		[this](){ close(); }, EShortcut::GLOBAL_RETURN);

	// 舆图：原版拼图的尺寸（拼块坐标按它定），转灰后压一层纸色；地图逐帧重画，压在上面的都要逐帧画
	const JsonNode & mapNode = ink["map"];
	const Point mapAt = WidgetLayout::point(mapNode, Point(40, 52));
	mapView = std::make_shared<PuzzleMapView>(mapAt, Point(592, 544), grailPos);
	mapView->needFullUpdate = true;
	if(mapNode["tint"].isString())
	{
		mapTint = std::make_shared<CPicture>(ImagePath::fromJson(mapNode["tint"]), mapAt);
		mapTint->needRefresh = true;
	}

	// 拼块：原版拼图块按亮度转成纸色；下一块会揭开的转金色。原版拼块的坐标相对窗口、地图在 (8, 8)，这里平移到 mapAt
	const FactionID faction = GAME->interface()->cb->getStartInfo()->playerInfos.find(GAME->interface()->playerID)->second.castle;
	const auto & puzzleMap = faction.toFaction()->puzzleMap;
	const double uncovered = GameConstants::PUZZLE_MAP_PIECES * discoveredRatio;
	int next = std::numeric_limits<int>::max();
	for(const auto & info : puzzleMap)
		if(info.whenUncovered > uncovered)
			next = std::min<int>(next, info.whenUncovered);
	const JsonNode & pieces = ink["pieces"];
	const ColorFilter paper = toneFilter(pieces["dark"], pieces["light"]);
	const ColorFilter gold = toneFilter(pieces["nextDark"], pieces["nextLight"]);
	const Point shift = mapAt - Point(7, 8);
	for(const auto & info : puzzleMap)
	{
		auto image = ENGINE->renderHandler().loadImage(info.filename, EImageBlitMode::COLORKEY);
		// 原版拼块是调色板图，按亮度换色；模组换上的整幅水墨拼块（真彩图）保持原样
		image->adjustPalette(info.whenUncovered == next ? gold : paper, 0);
		auto piece = std::make_shared<CPicture>(image, shift + info.position);
		piece->needRefresh = true;
		if(info.whenUncovered <= uncovered)
		{
			piecesToRemove.push_back(piece);
			piece->recActions = piece->recActions & ~SHOWALL;
		}
		else
			visiblePieces.push_back(piece);
	}
	// 下一块会揭开的：块中心压一枚金圈（压在拼块之上，随拼块逐帧画）
	for(const auto & info : puzzleMap)
	{
		if(info.whenUncovered != next || !pieces["nextMark"].isString())
			continue;
		const Point size = ENGINE->renderHandler().loadImage(info.filename, EImageBlitMode::COLORKEY)->dimensions();
		auto mark = std::make_shared<CPicture>(ImagePath::fromJson(pieces["nextMark"]), Point());
		mark->moveTo(shift + info.position + size / 2 - Point(mark->pos.w, mark->pos.h) / 2 + pos.topLeft());
		mark->needRefresh = true;
		inkParts.push_back(mark);
	}

	buildInkObelisks(discoveredRatio);
}

void CPuzzleWindow::buildInkObelisks(double discoveredRatio)
{
	const JsonNode & side = puzzleInk()["side"];
	auto * cb = GAME->interface()->cb.get();

	// 已知的观星石碑（见过的都在客户端），本方参悟过的排前面
	std::vector<const CGObjectInstance *> visited;
	int unvisitedKnown = 0;
	const int3 size = cb->getMapSize();
	for(int z = 0; z < size.z; ++z)
		for(int y = 0; y < size.y; ++y)
			for(int x = 0; x < size.x; ++x)
				for(const auto * object : cb->getVisitableObjs(int3(x, y, z), false))
				{
					if(object->ID != Obj::OBELISK || object->visitablePos() != int3(x, y, z))
						continue;
					if(object->wasVisited(GAME->interface()->playerID))
						visited.push_back(object);
					else
						++unvisitedKnown;
				}
	const int visitedCount = static_cast<int>(visited.size());
	// 总数：参悟过的 / 揭开比例（比例为 0 时只知道见过的）
	const int total = discoveredRatio > 0 ? static_cast<int>(std::lround(visitedCount / discoveredRatio)) : visitedCount + unvisitedKnown;
	const int percent = static_cast<int>(std::lround(discoveredRatio * 100));

	auto label = [](const JsonNode & node, const std::string & text, const Point & offset = Point())
	{
		return std::make_shared<CLabel>(static_cast<int>(node["x"].Float()) + offset.x, static_cast<int>(node["y"].Float()) + offset.y,
			WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], ETextAlignment::TOPLEFT),
			WidgetLayout::color(node["color"], Colors::WHITE), text);
	};
	auto format = [](const std::string & key, std::vector<int> numbers, std::vector<std::string> strings = {})
	{
		MetaString text = MetaString::createFromRawString(inkText(key));
		for(const auto & s : strings)
			text.replaceRawString(s);
		for(int n : numbers)
			text.replaceNumber(n);
		return text.toString(&GAME->translator());
	};

	inkParts.push_back(label(puzzleInk()["subtitle"], total > 0 ? format("subtitle", {visitedCount, total}) : inkText("subtitleNone")));
	inkParts.push_back(label(side["title"], inkText("title")));

	// 参悟进度槽：每座一个，参悟过的点亮（座数太多时不画槽）
	const JsonNode & slots = side["slots"];
	if(total > 0 && total <= static_cast<int>(slots["max"].Float()))
		for(int i = 0; i < total; ++i)
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(i < visitedCount ? slots["on"] : slots["off"]),
				static_cast<int>(slots["x"].Float() + i * slots["step"].Float()), static_cast<int>(slots["y"].Float())));

	const JsonNode & count = side["count"];
	inkParts.push_back(label(count["value"], std::to_string(visitedCount)));
	const int valueWidth = static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(count["value"]["font"], FONT_MEDIUM))->getStringWidth(std::to_string(visitedCount)));
	inkParts.push_back(label(count["rest"], total > 0 ? format("countRest", {total, percent}) : format("countRestNone", {percent}), Point(valueWidth, 0)));

	// 已参悟的各座：其一、其二……与离当前修士的方位、步数
	const JsonNode & list = side["list"];
	const int rows = static_cast<int>(list["rows"].Float());
	const CGHeroInstance * hero = GAME->interface()->localState->getCurrentHero();
	const auto paths = hero ? GAME->interface()->getPathsInfo(hero) : nullptr;
	int y = static_cast<int>(list["y"].Float());
	const int x = static_cast<int>(list["x"].Float());
	for(int i = 0; i < visitedCount && i < rows; ++i)
	{
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(list["mark"]["image"]), x + static_cast<int>(list["mark"]["dx"].Float()), y + static_cast<int>(list["mark"]["dy"].Float())));
		inkParts.push_back(label(list["name"], inkText("ordinal." + std::to_string(std::min(i, 9))), Point(0, y)));
		std::string where;
		CGPath path;
		if(paths && paths->getPath(path, visited[i]->visitablePos()) && !path.nodes.empty())
		{
			const int3 from = hero->visitablePos();
			const int3 to = visited[i]->visitablePos();
			const int dx = to.x - from.x;
			const int dy = to.y - from.y;
			std::string dir;
			if(std::abs(dy) * 2 >= std::abs(dx))
				dir += dy < 0 ? "n" : "s";
			if(std::abs(dx) * 2 >= std::abs(dy))
				dir += dx < 0 ? "w" : "e";
			where = format("where", {static_cast<int>(path.nodes.size()) - 1}, {LIBRARY->generaltexth->translate("vcmi.inkJournal.dir." + dir)});
		}
		else
			where = inkText("visited");
		inkParts.push_back(label(list["where"], where, Point(0, y)));
		y += static_cast<int>(list["step"].Float());
	}
	if(visitedCount > rows)
	{
		inkParts.push_back(label(list["more"], format("more", {visitedCount - rows}), Point(0, y)));
		y += static_cast<int>(list["step"].Float());
	}
	const int missing = std::max(0, total - visitedCount);
	const JsonNode & remain = side["remain"];
	std::string remainText;
	if(total == 0)
		remainText = inkText("noneSeen");
	else if(missing > 0)
		remainText = format("missing", {missing});
	else
		remainText = inkText("allFound");
	inkParts.push_back(label(remain, remainText, Point(0, y)));   // 接在列表下面（remain 的 y 是相对偏移）

	// 分隔线、说明与脚注接在“还有几座”下面（各节点的 y 都是相对这一行的偏移；揭开比例满了脚注说宝藏已现）
	const JsonNode & rule = side["rule"];
	inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rule["image"]), static_cast<int>(rule["x"].Float()), y + static_cast<int>(rule["y"].Float())));
	const JsonNode & note = side["note"];
	inkParts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(note, Rect()) + Point(0, y), WidgetLayout::font(note["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
		WidgetLayout::color(note["color"], Colors::WHITE), inkText("note")));
	const JsonNode & foot = side["foot"];
	inkParts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(foot, Rect()) + Point(0, y), WidgetLayout::font(foot["font"], FONT_TINY), ETextAlignment::TOPLEFT,
		WidgetLayout::color(foot["color"], Colors::WHITE), inkText(discoveredRatio >= 1.0 ? "footDone" : "foot")));
}

void CPuzzleWindow::showAll(Canvas & to)
{
	CWindowObject::showAll(to);
}

void CPuzzleWindow::show(Canvas & to)
{
	constexpr int animSpeed = 2;

	if(currentAlpha < animSpeed)
	{
		piecesToRemove.clear();
	}
	else
	{
		//update disappearing puzzles
		for(auto & piece : piecesToRemove)
			piece->setAlpha(currentAlpha);
		currentAlpha -= animSpeed;
	}
	CWindowObject::show(to);

	// 水墨版地图上压着半透明的纸色，地图得每帧整张重画，否则纸色一帧帧叠上去会把地图盖死
	if(mapView->needFullUpdate && piecesToRemove.empty() && !mapTint)
		mapView->needFullUpdate = false;
}
