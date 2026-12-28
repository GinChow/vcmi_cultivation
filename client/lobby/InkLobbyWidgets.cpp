/*
 * InkLobbyWidgets.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkLobbyWidgets.h"

#include "InkSaveInfo.h"
#include "InkSaveWidgets.h"
#include "SelectionTab.h"

#include "../adventureMap/MinimapPreview.h"
#include "../CServerHandler.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/InkHud.h"
#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/Slider.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/Canvas.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CPlayerState.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/TerrainHandler.h"
#include "../../lib/callback/EditorCallback.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGObjectInstance.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/mapping/CMapInfo.h"
#include "../../lib/mapping/CMapService.h"
#include "../../lib/mapping/MapFormat.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

namespace
{
/// 选中后停这么久再读图（毫秒）
constexpr uint32_t PREVIEW_DELAY = 120;
/// 原版寻常的取胜、落败条件图标号（见 CMapHeader）
constexpr int NORMAL_VICTORY = 11;
constexpr int NORMAL_DEFEAT = 3;

std::string withoutScope(const std::string & key)
{
	return key.substr(key.find(':') + 1);
}

int textWidth(EFonts font, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
}

std::string twoDigits(int value)
{
	return (value < 10 ? "0" : "") + std::to_string(value);
}

/// 列表里的日期：今年的写月日，往年的带年份
std::string listDate(std::time_t time)
{
	if(time <= 0)
		return {};
	const std::tm date = *std::localtime(&time);
	const std::time_t nowTime = std::time(nullptr);
	const std::tm now = *std::localtime(&nowTime);
	const std::string dayText = twoDigits(date.tm_mon + 1) + "-" + twoDigits(date.tm_mday);
	return date.tm_year == now.tm_year ? dayText : std::to_string(date.tm_year + 1900) + "-" + dayText;
}

bool isGeneratedMap(const std::string & fileURI)
{
	return boost::algorithm::icontains(fileURI, "RandomMaps/");
}

bool isSave(const CMapInfo & info)
{
	return info.scenarioOptionsOfSave != nullptr;
}

const std::array<std::string, 5> DIFFICULTY_PERCENTS = {"80%", "100%", "130%", "160%", "200%"};

const std::string & difficultyPercent(int level)
{
	return DIFFICULTY_PERCENTS.at(std::clamp(level, 0, static_cast<int>(DIFFICULTY_PERCENTS.size()) - 1));
}

int playersOn(const CMapHeader & header)
{
	int count = 0;
	for(const auto & player : header.players)
		if(player.canHumanPlay || player.canComputerPlay)
			++count;
	return count;
}
}

std::string InkLobby::text(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkLobby." + key);
}

std::string InkLobby::format(const std::string & key, const std::vector<std::string> & values)
{
	MetaString text = MetaString::createFromTextID("vcmi.inkLobby." + key);
	for(const auto & value : values)
		text.replaceRawString(value);
	return text.toString(&GAME->translator());
}

std::string InkLobby::mapSizeName(int width, int height)
{
	static const std::map<int, std::string> names = {
		{CMapHeader::MAP_SIZE_SMALL, "s"}, {CMapHeader::MAP_SIZE_MIDDLE, "m"}, {CMapHeader::MAP_SIZE_LARGE, "l"}, {CMapHeader::MAP_SIZE_XLARGE, "xl"},
		{CMapHeader::MAP_SIZE_HUGE, "h"}, {CMapHeader::MAP_SIZE_XHUGE, "xh"}, {CMapHeader::MAP_SIZE_GIANT, "g"}};
	const auto it = width == height ? names.find(width) : names.end();
	return text("size." + (it == names.end() ? std::string("c") : it->second));
}

std::string InkLobby::formatName(EMapFormat format)
{
	switch(format)
	{
	case EMapFormat::ROE: return text("format.roe");
	case EMapFormat::AB: return text("format.ab");
	case EMapFormat::SOD: return text("format.sod");
	case EMapFormat::CHR: return text("format.chr");
	case EMapFormat::WOG: return text("format.wog");
	case EMapFormat::HOTA: return text("format.hota");
	case EMapFormat::VCMI: return text("format.vcmi");
	default: return {};
	}
}

std::string InkLobby::saveTitle(const CMapInfo & info)
{
	if(!InkSaveInfo::isAutosave(info.fileURI))
		return InkSaveInfo::fileStem(info.fileURI);
	const std::string name = LIBRARY->generaltexth->translate("vcmi.inkSave.tag.autosave");
	const std::string date = InkSaveInfo::dateText(info.fileURI, JsonNode());
	return date.empty() ? name : format("spec.save", {name, date});
}

std::string InkLobby::scenarioName(const CMapInfo & info)
{
	return info.isRandomMap ? text("random") : info.getNameTranslated(&GAME->translator());
}

std::string InkLobby::chatSpec(const CMapInfo & info, int difficulty)
{
	if(isSave(info))
		return format("network.spec.save", {saveTitle(info), difficultyPercent(difficulty)});
	const CMapHeader & header = *info.mapHeader;
	return format("network.spec", {mapSizeName(header.width, header.height), std::to_string(header.width), std::to_string(header.height), std::to_string(playersOn(header)), difficultyPercent(difficulty)});
}

std::shared_ptr<CPicture> InkLobby::picture(const JsonNode & node, const std::string & variant)
{
	const JsonNode & image = !variant.empty() && node[variant].isString() ? node[variant] : node["image"];
	return std::make_shared<CPicture>(ImagePath::fromJson(image), WidgetLayout::point(node, Point()));
}

void InkLobby::addFace(std::vector<std::shared_ptr<CIntObject>> & parts, const JsonNode & node, const CHero * hero, const Point & at)
{
	const int size = static_cast<int>(node["size"].Integer());
	if(node["under"].isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["under"]), at));
	if(!hero)
		return;
	const int inset = size * 9 / 100;
	const Rect target(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2));
	if(auto round = InkHud::loadRoundFace(node["faceDir"].String(), hero))
		parts.push_back(std::make_shared<CCoverImage>(round, target));
	else if(auto portrait = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->imageIndex, 0, EImageBlitMode::COLORKEY))
		parts.push_back(std::make_shared<CCoverImage>(portrait, target, true));
}

void InkLobby::drawMapLayer(Canvas & to, const CMap & map, int level, const JsonNode & colorsNode)
{
	const ColorRGBA neutral = WidgetLayout::color(colorsNode["neutralColor"], ColorRGBA(132, 132, 132));
	std::vector<ColorRGBA> players;
	for(const auto & node : colorsNode["playerColors"].Vector())
		players.push_back(WidgetLayout::color(node, neutral));

	// 一种地形一对颜色：能走的、被挡住的；布局里没写的用地形自带的小地图色
	std::map<TerrainId, std::pair<ColorRGBA, ColorRGBA>> terrains;
	const auto colorsOf = [&colorsNode, &terrains](const TerrainType & terrain) -> const std::pair<ColorRGBA, ColorRGBA> &
	{
		const auto it = terrains.find(terrain.getId());
		if(it != terrains.end())
			return it->second;
		const auto & node = colorsNode["terrains"][withoutScope(terrain.getJsonKey())].Vector();
		auto colors = std::make_pair(terrain.minimapUnblocked, terrain.minimapBlocked);
		if(node.size() == 2)
			colors = {WidgetLayout::color(node[0], colors.first), WidgetLayout::color(node[1], colors.second)};
		return terrains.emplace(terrain.getId(), colors).first->second;
	};

	for(int y = 0; y < map.height; ++y)
		for(int x = 0; x < map.width; ++x)
		{
			const TerrainTile & tile = map.getTile(int3(x, y, level));
			const auto & colors = colorsOf(*tile.getTerrain());
			ColorRGBA color = tile.blocked() && !tile.visitable() ? colors.second : colors.first;
			for(const ObjectInstanceID objectID : tile.blockingObjects)
			{
				const auto * object = map.getObject(objectID);
				const PlayerColor owner = object ? object->getOwner() : PlayerColor::UNFLAGGABLE;
				if(owner.isValidPlayer() && owner.getNum() < static_cast<int>(players.size()))
					color = players[owner.getNum()];
				else if(owner == PlayerColor::NEUTRAL)
					color = neutral;
				else
					continue;
				break;
			}
			to.drawPoint(Point(x, y), color);
		}
}

// ---------------------------------------------------------------- 场景列表行

InkScenarioRow::InkScenarioRow(const JsonNode & layout, const Point & position)
	: CIntObject(0, position)
	, layout(layout)
{
	pos.w = static_cast<int>(layout["w"].Integer());
	pos.h = static_cast<int>(layout["h"].Integer());
	setRedrawParent(true);
}

std::shared_ptr<CLabel> InkScenarioRow::addLabel(const JsonNode & node, const std::string & text, bool selected)
{
	const JsonNode & color = selected && !node["selectedColor"].isNull() ? node["selectedColor"] : node["color"];
	auto label = WidgetLayout::label(node, Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE, text);
	label->color = WidgetLayout::color(color, Colors::WHITE);
	parts.push_back(label);
	return label;
}

void InkScenarioRow::addTag(const std::string & text, const JsonNode & style, int x)
{
	const JsonNode & tag = layout["tag"];
	const auto font = WidgetLayout::font(tag["font"], FONT_TINY);
	const int padding = static_cast<int>(tag["padding"].Integer());
	const int y = static_cast<int>(tag["y"].Integer());
	const int width = textWidth(font, text) + padding * 2;
	// 名字太长、放不下整枚签时不写签
	if(x + width > tag["right"].Integer())
		return;
	auto left = std::make_shared<CPicture>(ImagePath::fromJson(style["left"]), Point(x, y));
	const int cap = left->pos.w;
	auto middle = std::make_shared<CPicture>(ImagePath::fromJson(style["middle"]), Point(x + cap, y));
	middle->scaleTo(Point(std::max(1, width - cap * 2), middle->pos.h));
	auto right = std::make_shared<CPicture>(ImagePath::fromJson(style["right"]), Point(x + width - cap, y));
	const Point center(x + width / 2, y + left->pos.h / 2);
	parts.insert(parts.end(), {left, middle, right});
	parts.push_back(std::make_shared<CLabel>(center.x, center.y, font, ETextAlignment::CENTER, WidgetLayout::color(style["color"], Colors::WHITE), text));
}

void InkScenarioRow::update(const ElementInfo * info, bool odd, bool selected, size_t folderCount)
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	if(!info || (!info->isFolder && !info->mapHeader))
		return;

	if(selected || odd)
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(layout[selected ? "selected" : "odd"]), Point()));

	if(info->isFolder)
	{
		const bool up = boost::algorithm::starts_with(info->folderName, "..");
		parts.push_back(InkLobby::picture(layout[up ? "up" : "folder"]));
		addLabel(layout["folderName"], up ? InkLobby::text("folder.up") : info->folderName, selected);
		if(!up)
			addLabel(layout["note"], InkLobby::format(SEL->screenType == ESelectionScreen::loadGame ? "folder.noteSave" : "folder.note", {std::to_string(folderCount)}), selected);
		return;
	}

	const CMapHeader & header = *info->mapHeader;
	addLabel(layout["players"], std::to_string(info->amountOfPlayersOnMap) + "/" + std::to_string(info->amountOfHumanControllablePlayers), selected);
	addLabel(layout["size"], InkLobby::mapSizeName(header.width, header.height), selected);
	const auto name = addLabel(layout["name"], isSave(*info) ? InkLobby::saveTitle(*info) : info->name, selected);
	if(!isSave(*info) && isGeneratedMap(info->fileURI))
	{
		const int nameWidth = std::min<int>(static_cast<int>(name->getWidth()), static_cast<int>(layout["name"]["maxWidth"].Integer()));
		addTag(InkLobby::text("tag.random"), layout["tag"]["random"], static_cast<int>(layout["name"]["x"].Integer() + nameWidth + layout["tag"]["gap"].Integer()));
	}
	if(!layout["format"].isNull())
		addLabel(layout["format"], InkLobby::formatName(header.version), selected);
	parts.push_back(InkLobby::picture(layout["victory"], header.victoryIconIndex == NORMAL_VICTORY ? "" : "special"));
	parts.push_back(InkLobby::picture(layout["defeat"], header.defeatIconIndex == NORMAL_DEFEAT ? "" : "special"));
	addLabel(layout["date"], listDate(info->lastWrite), selected);
}

// ---------------------------------------------------------------- 舆图预览

InkMapPreview::InkMapPreview(const JsonNode & layout)
	: CIntObject(TIME, WidgetLayout::point(layout, Point()))
	, layout(layout)
{
	pos.w = static_cast<int>(layout["w"].Integer());
	pos.h = static_cast<int>(layout["h"].Integer());
	setRedrawParent(true);
	if(layout["veil"].isString())
		veil = ENGINE->renderHandler().loadImage(ImagePath::fromJson(layout["veil"]), EImageBlitMode::COLORKEY);
	if(layout["random"].isString())
		unknown = ENGINE->renderHandler().loadImage(ImagePath::fromJson(layout["random"]), EImageBlitMode::COLORKEY);
}

void InkMapPreview::setMap(const std::string & mapURI)
{
	if(mapURI == fileURI)
		return;
	fileURI = mapURI;
	waited = 0;
	const auto it = cache.find(fileURI);
	layers = it == cache.end() ? nullptr : &it->second;
}

void InkMapPreview::tick(uint32_t msPassed)
{
	if(fileURI.empty() || layers)
		return;
	waited += msPassed;
	if(waited < PREVIEW_DELAY)
		return;
	const auto start = std::chrono::steady_clock::now();
	layers = &cache.emplace(fileURI, loadLayers(fileURI)).first->second;
	const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	logGlobal->debug("Lobby map preview of %s took %d ms", fileURI, static_cast<int>(elapsed));
	redraw();
}

InkMapPreview::Layers InkMapPreview::loadLayers(const std::string & mapURI) const
{
	Layers result;
	std::unique_ptr<CMap> map;
	try
	{
		CMapService service;
		EditorCallback callback(nullptr);
		map = service.loadMap(ResourcePath(mapURI, EResType::MAP), &callback);

		result = MinimapPreview::paint(*map);
		for(int level = 0; result.empty() && level < map->levels(); ++level)
		{
			auto canvas = std::make_shared<Canvas>(Point(map->width, map->height), CanvasScalingPolicy::IGNORE);
			InkLobby::drawMapLayer(*canvas, *map, level, layout);
			result.push_back(canvas);
		}
	}
	catch(const std::exception & e)
	{
		logGlobal->warn("Failed to draw lobby map preview of %s: %s", mapURI, e.what());
		result.clear();
	}
	return result;
}

void InkMapPreview::showAll(Canvas & to)
{
	if(fileURI.empty())
		return;
	to.drawColor(pos, WidgetLayout::color(layout["paper"], Colors::BLACK));
	if(layers && !layers->empty())
	{
		// 先把第一层放大铺满、压暗当衬底，再把各层的整图并排摆在中间（最多两层：地上、地下）
		const auto & ground = *layers->front();
		const Point size = ground.getRenderArea().dimensions();
		const double cover = std::max(static_cast<double>(pos.w) / size.x, static_cast<double>(pos.h) / size.y);
		const Point coverSize(static_cast<int>(std::ceil(size.x * cover)), static_cast<int>(std::ceil(size.y * cover)));
		{
			CanvasClipRectGuard guard(to, pos);
			to.drawScaled(ground, pos.topLeft() + (pos.dimensions() - coverSize) / 2, coverSize, true);
		}
		if(veil)
			to.draw(veil, pos.topLeft());

		const int inset = static_cast<int>(layout["inset"].Integer());
		const int gap = static_cast<int>(layout["gap"].Integer());
		const int count = std::min<int>(static_cast<int>(layers->size()), 2);
		const Point box((pos.w - inset * 2 - gap * (count - 1)) / count, pos.h - inset * 2);
		const double fit = std::min(static_cast<double>(box.x) / size.x, static_cast<double>(box.y) / size.y);
		const Point mapSize(static_cast<int>(size.x * fit), static_cast<int>(size.y * fit));
		Point at = pos.topLeft() + Point((pos.w - mapSize.x * count - gap * (count - 1)) / 2, (pos.h - mapSize.y) / 2);
		for(int i = 0; i < count; ++i)
		{
			to.drawScaled(*(*layers)[i], at, mapSize, true);
			to.drawBorder(Rect(at - Point(1, 1), mapSize + Point(2, 2)), WidgetLayout::color(layout["frameColor"], Colors::WHITE));
			if(count > 1)
			{
				const JsonNode & label = layout["label"];
				const std::string name = InkLobby::text("layer." + std::to_string(i));
				const EFonts font = WidgetLayout::font(label["font"], FONT_TINY);
				// 画在绢上的用墨字；按格涂色的底子深，用浅字加黑影
				const bool onSilk = MinimapPreview::available();
				if(onSilk) // 垫一小块绢色，免得字和左上角的旗子叠在一起
				{
					const auto & face = ENGINE->renderHandler().loadFont(font);
					to.drawColorBlended(Rect(at, Point(static_cast<int>(face->getStringWidth(name)) + 7, static_cast<int>(face->getLineHeight()) + 3)), WidgetLayout::color(label["silkBack"], ColorRGBA(238, 226, 196, 225)));
				}
				else
					to.drawText(at + Point(4, 3), font, Colors::BLACK, ETextAlignment::TOPLEFT, name);
				const ColorRGBA color = onSilk ? WidgetLayout::color(label["silkColor"], ColorRGBA(58, 48, 38)) : WidgetLayout::color(label["color"], Colors::WHITE);
				to.drawText(at + Point(3, 2), font, color, ETextAlignment::TOPLEFT, name);
			}
			at.x += mapSize.x + gap;
		}
	}
	else if(layers && unknown)
		to.draw(unknown, pos.topLeft());
	CIntObject::showAll(to);
}

// ---------------------------------------------------------------- 右栏

InkScenarioDetail::InkScenarioDetail(const JsonNode & layout)
	: layout(layout)
{
	OBJECT_CONSTRUCTION;
	page = InkLobby::picture(layout["page"]);

	const JsonNode & node = layout["difficulty"];
	difficulty = std::make_shared<CToggleGroup>(nullptr);
	const auto & images = node["images"].Vector();
	for(size_t i = 0; i < images.size(); ++i)
		difficulty->addToggle(static_cast<int>(i), std::make_shared<CToggleButton>(WidgetLayout::point(node, Point()) + Point(static_cast<int>(node["step"].Integer() * i), 0),
			AnimationPath::fromJson(images[i]), LIBRARY->generaltexth->zelp[24 + i]));

	mapPreview = std::make_shared<InkMapPreview>(layout["preview"]);
}

void InkScenarioDetail::clear()
{
	parts.clear();
	description.reset();
	mapPreview->setMap("");
}

void InkScenarioDetail::addText(const JsonNode & node, const std::string & text)
{
	// 一行写得下的竖直居中在框里，写不下的换行
	const Rect area = WidgetLayout::rect(node, Rect());
	const auto font = WidgetLayout::font(node["font"], FONT_TINY);
	const auto color = WidgetLayout::color(node["color"], Colors::WHITE);
	if(area.h == 0 || textWidth(font, text) <= area.w)
		parts.push_back(std::make_shared<CLabel>(area.x, area.y + area.h / 2, font, ETextAlignment::CENTERLEFT, color, text));
	else
		parts.push_back(std::make_shared<CMultiLineLabel>(area, font, ETextAlignment::TOPLEFT, color, text));
}

void InkScenarioDetail::setDescription(const std::string & text)
{
	const JsonNode & node = layout["description"];
	description = std::make_shared<CTextBox>(text, WidgetLayout::rect(node, Rect()), CSlider::BROWN, WidgetLayout::font(node["font"], FONT_TINY),
		ETextAlignment::TOPLEFT, WidgetLayout::color(node["color"], Colors::WHITE));
	if(description->slider)
		WidgetLayout::applySliderSkin(description->slider, node["slider"]);
}

void InkScenarioDetail::addConditions(const std::string & victory, bool specialVictory, const std::string & defeat, bool specialDefeat)
{
	parts.push_back(InkLobby::picture(layout["victory"]["icon"], specialVictory ? "special" : ""));
	addText(layout["victory"]["text"], victory);
	parts.push_back(InkLobby::picture(layout["defeat"]["icon"], specialDefeat ? "special" : ""));
	addText(layout["defeat"]["text"], defeat);
}

void InkScenarioDetail::addFlags(const StartInfo & startInfo)
{
	const JsonNode & node = layout["flags"];
	const auto & images = node["images"].Vector();
	const Point origin = WidgetLayout::point(node, Point());
	const int step = static_cast<int>(node["step"].Integer());
	const int labelGap = static_cast<int>(node["labelGap"].Integer());

	std::vector<PlayerColor> allies;
	std::vector<PlayerColor> enemies;
	const PlayerColor mine = GAME->server().myFirstColor();
	for(const auto & [color, player] : startInfo.playerInfos)
		(color == mine || GAME->server().getPlayerTeamId(color) == GAME->server().getPlayerTeamId(mine) ? allies : enemies).push_back(color);

	const auto addRow = [&](const std::string & label, const std::vector<PlayerColor> & colors, int x)
	{
		const JsonNode & style = node["labelStyle"];
		parts.push_back(std::make_shared<CLabel>(x, origin.y + node["labelDy"].Integer(), WidgetLayout::font(style["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(style["color"], Colors::WHITE), label));
		x += labelGap;
		for(const auto & color : colors)
		{
			if(color.getNum() >= 0 && color.getNum() < static_cast<int>(images.size()))
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(images[color.getNum()]), Point(x, origin.y)));
			x += step;
		}
		return x;
	};

	// 盟友一排排完再排敌人；盟友少时敌人从固定的地方起，多时顺着往右让
	const int alliesEnd = addRow(InkLobby::text("ally"), allies, origin.x);
	const int enemiesX = std::max<int>(static_cast<int>(node["enemyX"].Integer()), alliesEnd + static_cast<int>(node["gap"].Integer()));
	const int enemiesEnd = addRow(InkLobby::text("enemy"), enemies, enemiesX);
	parts.push_back(std::make_shared<LRClickableArea>(Rect(origin.x, origin.y - 3, enemiesEnd - origin.x, static_cast<int>(node["size"].Integer()) + 6), nullptr, [this]()
	{
		if(onFlagsPopup)
			onFlagsPopup();
	}));
}

void InkScenarioDetail::addDifficulty(int level, const std::string & note)
{
	difficulty->setSelected(level);
	const bool loading = SEL->screenType == ESelectionScreen::loadGame;
	const bool guest = isLobbyGuest();
	for(const auto & [id, toggle] : difficulty->buttons)
		if(const auto button = std::dynamic_pointer_cast<CToggleButton>(toggle))
		{
			button->block((loading || guest) && id != level);
			if(id == level)
				button->setSelectedSilent(true);
		}
	parts.push_back(WidgetLayout::label(layout["difficulty"]["percent"], Point(), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, difficultyPercent(level)));
	parts.push_back(WidgetLayout::label(layout["note"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE,
		loading ? InkLobby::text("difficulty.locked") : (guest ? InkLobby::text("difficulty.guest") : note)));
}

void InkScenarioDetail::addPreview(const CMapInfo & info)
{
	const JsonNode & node = layout["preview"];
	if(isSave(info))
	{
		// 存档旁的缩略图；别家的存档在本机找不到，用备用图
		if(auto thumbnail = InkSave::createThumbnail(info.fileURI, InkSaveInfo::read(info.fileURI), node["save"], WidgetLayout::rect(node, Rect())))
			parts.push_back(thumbnail);
	}
	else if(info.isRandomMap)
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["random"]), WidgetLayout::point(node, Point())));
	else
		mapPreview->setMap(info.fileURI);
}

std::string InkScenarioDetail::specOf(const CMapInfo & info) const
{
	const CMapHeader & header = *info.mapHeader;
	const std::string size = InkLobby::mapSizeName(header.width, header.height);
	if(isSave(info))
		return InkLobby::format("spec.save", {InkLobby::saveTitle(info), size});
	const std::string levels = header.levels() > 2 ? InkLobby::format("levels.more", {std::to_string(header.levels())}) : InkLobby::text(header.levels() == 2 ? "levels.two" : "levels.one");
	std::vector<std::string> spec = {size, std::to_string(header.width), std::to_string(header.height), std::to_string(playersOn(header)), levels};
	if(!info.isRandomMap)
		spec.push_back(GAME->translator().translate("core.arraytxt", 142 + vstd::to_underlying(header.difficulty)));
	return InkLobby::format(info.isRandomMap ? "spec.random" : "spec", spec);
}

void InkScenarioDetail::showScenario(const CMapInfo * info, const StartInfo * startInfo, int difficultyLevel)
{
	OBJECT_CONSTRUCTION;
	clear();
	if(!info || !info->mapHeader)
	{
		const std::string key = isLobbyGuest() ? "network.noMap" : (SEL->screenType == ESelectionScreen::loadGame ? "noSave" : "noMap");
		parts.push_back(WidgetLayout::label(layout["empty"]["title"], Point(), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::text(key)));
		parts.push_back(WidgetLayout::label(layout["empty"]["note"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::text(key + ".note")));
		addDifficulty(difficultyLevel, InkLobby::text("difficulty.note"));
		redraw();
		return;
	}

	const CMapHeader & header = *info->mapHeader;
	addPreview(*info);
	parts.push_back(WidgetLayout::label(layout["name"], Point(), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::scenarioName(*info)));
	parts.push_back(WidgetLayout::label(layout["spec"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, specOf(*info)));

	std::string text = info->getDescriptionTranslated(&GAME->translator());
	boost::algorithm::trim(text);
	setDescription(text.empty() ? InkLobby::text("noDescription") : text);

	addConditions(header.victoryMessage.toString(&GAME->translator()), header.victoryIconIndex != NORMAL_VICTORY,
		header.defeatMessage.toString(&GAME->translator()), header.defeatIconIndex != NORMAL_DEFEAT);
	if(startInfo)
		addFlags(*startInfo);
	addDifficulty(difficultyLevel, InkLobby::text("difficulty.note"));
	redraw();
}

void InkScenarioDetail::showBattle(const std::string & field, const ImagePath & fieldImage, int difficultyLevel)
{
	OBJECT_CONSTRUCTION;
	clear();
	const JsonNode & preview = layout["preview"];
	const Rect area = WidgetLayout::rect(preview, Rect());
	if(auto image = fieldImage.empty() ? nullptr : ENGINE->renderHandler().loadImage(fieldImage, EImageBlitMode::OPAQUE))
		parts.push_back(std::make_shared<CCoverImage>(image, area));
	else
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(preview["battle"]), area.topLeft()));
	if(preview["captionShade"].isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(preview["captionShade"]), area.topLeft()));
	auto caption = WidgetLayout::label(preview["caption"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::format("battle.field", {field}));
	caption->moveBy(area.topLeft());
	parts.push_back(caption);

	parts.push_back(WidgetLayout::label(layout["name"], Point(), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::text("battle.name")));
	parts.push_back(WidgetLayout::label(layout["spec"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::text("battle.spec")));
	setDescription(InkLobby::text("battle.text"));
	addConditions(InkLobby::text("battle.victory"), false, InkLobby::text("battle.defeat"), false);
	addDifficulty(difficultyLevel, InkLobby::text("battle.note"));
	redraw();
}
