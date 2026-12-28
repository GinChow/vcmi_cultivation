/*
 * CMinimap.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "CMinimap.h"

#include "AdventureMapInterface.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/MouseButton.h"
#include "../gui/WindowHandler.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/Colors.h"
#include "render/Graphics.h"
#include "render/IRenderHandler.h"
#include "../widgets/Images.h"
#include "../windows/InfoWindows.h"

#include "render/IImage.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/TerrainHandler.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapping/TerrainTile.h"
#include "../../lib/texts/CGeneralTextHandler.h"

namespace
{
/// 四邻（迷雾边勾墨、揭雾后重算四邻都用）
const std::array<int3, 4> neighbourOffsets = {int3(1, 0, 0), int3(-1, 0, 0), int3(0, 1, 0), int3(0, -1, 0)};

std::optional<ColorRGBA> readStyleColor(const JsonNode & node)
{
	if(!node.isString())
		return std::nullopt;
	return Colors::parseColor(node.String());
}

ColorRGBA mixColor(const ColorRGBA & a, const ColorRGBA & b, float t)
{
	auto lerp = [t](ui8 x, ui8 y) { return static_cast<ui8>(std::lround(x + (y - x) * t)); };
	return ColorRGBA(lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), a.a);
}

bool isInMap(const int3 & pos, const int3 & mapSizes)
{
	return pos.x >= 0 && pos.y >= 0 && pos.x < mapSizes.x && pos.y < mapSizes.y;
}
}

std::shared_ptr<const MinimapStyle> MinimapStyle::fromJson(const JsonNode & config)
{
	auto result = std::make_shared<MinimapStyle>();

	if(config.isNull())
		return result;

	result->fogColor = readStyleColor(config["fogColor"]);
	result->backgroundColor = readStyleColor(config["backgroundColor"]);
	result->radarColor = readStyleColor(config["radarColor"]);
	result->fogEdgeColor = readStyleColor(config["fogEdgeColor"]);
	result->fogEdgeStrength = result->fogEdgeColor ? std::clamp(static_cast<float>(config["fogEdgeStrength"].Float()), 0.0f, 1.0f) : 0.0f;
	result->smooth = config["smooth"].Bool();

	if(config["overlay"].isString())
		result->overlay = ENGINE->renderHandler().loadImage(ImagePath::fromJson(config["overlay"]), EImageBlitMode::COLORKEY);

	// 键名可写 "grass"，也可写带模组前缀的 "core:grass"；值是 [未遮挡色, 遮挡色]
	const JsonNode & terrains = config["terrains"];
	for(const auto & terrain : LIBRARY->terrainTypeHandler->objects)
	{
		if(!terrain)
			continue;

		const std::string key = terrain->getJsonKey();
		const JsonNode * entry = &terrains[key];
		if(entry->isNull())
			entry = &terrains[key.substr(key.find(':') + 1)];
		if(!entry->isVector() || entry->Vector().size() < 2)
			continue;

		const auto unblocked = readStyleColor(entry->Vector()[0]);
		const auto blocked = readStyleColor(entry->Vector()[1]);
		if(!unblocked || !blocked)
			continue;

		const size_t index = terrain->getIndex();
		if(result->terrainColors.size() <= index)
			result->terrainColors.resize(index + 1);
		result->terrainColors[index] = std::make_pair(*unblocked, *blocked);
	}

	return result;
}

bool CMinimapInstance::touchesFog(const int3 & pos) const
{
	const int3 mapSizes = GAME->interface()->cb->getMapSize();

	for(const auto & offset : neighbourOffsets)
	{
		const int3 neighbour = pos + offset;
		if(isInMap(neighbour, mapSizes) && !GAME->interface()->cb->getTile(neighbour, false))
			return true;
	}
	return false;
}

ColorRGBA CMinimapInstance::getTileColor(const int3 & pos, bool minimapShowHeroes) const
{
	const TerrainTile * tile = GAME->interface()->cb->getTile(pos, false);

	// if tile is not visible it will be black on minimap (or the style's fog color, e.g. blank paper)
	if(!tile)
		return style->fogColor.value_or(Colors::BLACK);

	// if object at tile is owned - it will be colored as its owner
	for (const ObjectInstanceID objectID : tile->blockingObjects)
	{
		const auto * obj = GAME->interface()->cb->getObj(objectID);

		if (obj)
		{
			PlayerColor player = obj->getOwner();
			if(player == PlayerColor::NEUTRAL)
				return graphics->neutralColor;

			if (minimapShowHeroes && obj->ID == MapObjectID::HERO)
				continue;

			if (player.isValidPlayer())
				return graphics->playerColors[player.getNum()];
		}
	}

	const auto * terrain = tile->getTerrain();
	const bool blocked = tile->blocked() && !tile->visitable();
	ColorRGBA color = blocked ? terrain->minimapBlocked : terrain->minimapUnblocked;

	const size_t index = terrain->getIndex();
	if(index < style->terrainColors.size() && style->terrainColors[index])
		color = blocked ? style->terrainColors[index]->second : style->terrainColors[index]->first;

	if(style->fogEdgeStrength > 0 && touchesFog(pos))
		color = mixColor(color, *style->fogEdgeColor, style->fogEdgeStrength);

	return color;
}

void CMinimapInstance::refreshTile(const int3 &tile, bool minimapShowHeroes)
{
	if (level == tile.z)
		minimap->drawPoint(Point(tile.x, tile.y), getTileColor(tile, minimapShowHeroes));
}

void CMinimapInstance::redrawMinimap()
{
	int3 mapSizes = GAME->interface()->cb->getMapSize();
	const bool minimapShowHeroes = settings["adventure"]["minimapShowHeroes"].Bool();

	for (int y = 0; y < mapSizes.y; ++y)
		for (int x = 0; x < mapSizes.x; ++x)
			minimap->drawPoint(Point(x, y), getTileColor(int3(x, y, level), minimapShowHeroes));
}

CMinimapInstance::CMinimapInstance(const Point & position, const Point & dimensions, int Level, std::shared_ptr<const MinimapStyle> style):
	minimap(new Canvas(Point(GAME->interface()->cb->getMapSize().x, GAME->interface()->cb->getMapSize().y), CanvasScalingPolicy::IGNORE)),
	style(style ? std::move(style) : MinimapStyle::fromJson(JsonNode())),
	level(Level)
{
	pos += position;
	pos.w = dimensions.x;
	pos.h = dimensions.y;
	redrawMinimap();
}

CMinimapInstance::~CMinimapInstance() = default;

void CMinimapInstance::showAll(Canvas & to)
{
	to.drawScaled(*minimap, pos.topLeft(), pos.dimensions(), style->smooth);
}

CMinimap::CMinimap(const Rect & position, std::shared_ptr<const MinimapStyle> style)
	: CIntObject(LCLICK | SHOW_POPUP | DRAG | MOVE | GESTURE, position.topLeft())
	, heroIcon(ENGINE->renderHandler().loadImage(ImagePath::builtin("minimapIcons/hero"), EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR))
	, style(style ? std::move(style) : MinimapStyle::fromJson(JsonNode()))
	, level(0)
{
	OBJECT_CONSTRUCTION;

	double maxSideLengthSrc = std::max(GAME->interface()->cb->getMapSize().x, GAME->interface()->cb->getMapSize().y);
	double maxSideLengthDst = std::max(position.w, position.h);
	double resize = maxSideLengthSrc / maxSideLengthDst;
	Point newMinimapSize(GAME->interface()->cb->getMapSize().x/ resize, GAME->interface()->cb->getMapSize().y / resize);
	Point offset = Point((std::max(newMinimapSize.x, newMinimapSize.y) - newMinimapSize.x) / 2, (std::max(newMinimapSize.x, newMinimapSize.y) - newMinimapSize.y) / 2);

	pos.x += offset.x;
	pos.y += offset.y;
	pos.w = newMinimapSize.x;
	pos.h = newMinimapSize.y;

	aiShield = std::make_shared<CPicture>(ImagePath::builtin("AIShield"), -offset);
	aiShield->disable();
	// aiShield 只当“整块方框”用（铺底色、裁剪、纸纹定位），不画图：尺寸跟布局给的方框走，
	// 不跟 AIShield 图走，否则小地图比原图小时底色会铺出框外（水墨大地图 134 方框，2026-12-14）
	aiShield->pos.w = position.w;
	aiShield->pos.h = position.h;
}

int3 CMinimap::pixelToTile(const Point & cursorPos) const
{
	// 0 = top-left corner, 1 = bottom-right corner
	double dx = static_cast<double>(cursorPos.x) / pos.w;
	double dy = static_cast<double>(cursorPos.y) / pos.h;

	int3 mapSizes = GAME->interface()->cb->getMapSize();

	int tileX(std::round(mapSizes.x * dx));
	int tileY(std::round(mapSizes.y * dy));

	return int3(tileX, tileY, level);
}

Point CMinimap::tileToPixels(const int3 &tile) const
{
	int3 mapSizes = GAME->interface()->cb->getMapSize();

	double stepX = static_cast<double>(pos.w) / mapSizes.x;
	double stepY = static_cast<double>(pos.h) / mapSizes.y;

	int x = static_cast<int>(stepX * (tile.x + 0.5));
	int y = static_cast<int>(stepY * (tile.y + 0.5));

	return Point(x,y);
}

void CMinimap::moveAdvMapSelection(const Point & positionGlobal)
{
	int3 newLocation = pixelToTile(positionGlobal - pos.topLeft());
	adventureInt->centerOnTile(newLocation);

	if (!(adventureInt->isActive()))
		ENGINE->windows().totalRedraw(); //redraw this as well as inactive adventure map
	else
		redraw();//redraw only this
}

void CMinimap::gesturePanning(const Point & initialPosition, const Point & currentPosition, const Point & lastUpdateDistance)
{
	if (pos.isInside(currentPosition))
		moveAdvMapSelection(currentPosition);
}

void CMinimap::clickPressed(const Point & cursorPosition)
{
	moveAdvMapSelection(cursorPosition);
}

void CMinimap::showPopupWindow(const Point & cursorPosition)
{
	CRClickPopup::createAndPush(LIBRARY->generaltexth->zelp[291].second);
}

void CMinimap::hover(bool on)
{
	if(on)
		ENGINE->statusbar()->write(LIBRARY->generaltexth->zelp[291].first);
	else
		ENGINE->statusbar()->clear();
}

void CMinimap::mouseDragged(const Point & cursorPosition, const Point & lastUpdateDistance)
{
	moveAdvMapSelection(cursorPosition);
}

void CMinimap::showAll(Canvas & to)
{
	CanvasClipRectGuard guard(to, aiShield->pos);

	// The radar rectangle and the hero icons are clipped to the widget, not to the map, so on a map
	// that does not fill it they draw onto the background around it - which is solid black and has
	// to be repainted first. Locally, since the parent would redraw the whole adventure map.
	// Cheaper than working out the bands, and the minimap is drawn over it right afterwards.
	if(minimap)
		to.drawColor(aiShield->pos, style->backgroundColor.value_or(Colors::BLACK));

	CIntObject::showAll(to);

	// 纸纹叠在小地图上、英雄图标与视野框之下；每次都随小地图整块重画，半透明不会累加
	if(minimap && style->overlay)
		to.draw(style->overlay, aiShield->pos.topLeft());

	if(minimap)
	{
		int3 mapSizes = GAME->interface()->cb->getMapSize();

		Canvas clippedTarget(to, pos);

		if (settings["adventure"]["minimapShowHeroes"].Bool())
		{
			const auto & visibleHeroes = getVisibleHeroes();

			for (const auto objectID : visibleHeroes)
			{
				const auto * object = GAME->interface()->cb->getObj(objectID);

				if (object->anchorPos().z != level)
					continue;

				heroIcon->setOverlayColor(graphics->playerColors[object->getOwner().getNum()]);
				clippedTarget.draw(heroIcon, tileToPixels(object->visitablePos()) - heroIcon->dimensions() / 2);
			}
		}

		//draw radar
		Rect radar =
			{
				screenArea.x * pos.w / mapSizes.x,
				screenArea.y * pos.h / mapSizes.y,
				screenArea.w * pos.w / mapSizes.x - 1,
				screenArea.h * pos.h / mapSizes.y - 1
			};
		clippedTarget.drawBorderDashed(radar, style->radarColor.value_or(Colors::PURPLE));
	}
}

void CMinimap::update()
{
	if(aiShield->recActions & UPDATE) //AI turn is going on. There is no need to update minimap
		return;

	OBJECT_CONSTRUCTION;
	minimap = std::make_shared<CMinimapInstance>(Point(0,0), pos.dimensions(), level, style);
	redraw();
}

void CMinimap::onMapViewMoved(const Rect & visibleArea, int mapLevel)
{
	if (screenArea == visibleArea && level == mapLevel)
		return;

	screenArea = visibleArea;

	if(level != mapLevel)
	{
		level = mapLevel;
		update();
	}
	else
		redraw();
}

void CMinimap::setAIRadar(bool on)
{
	if(on)
	{
		aiShield->enable();
		minimap.reset();
	}
	else
	{
		aiShield->disable();
		update();
	}
	redraw();
}

void CMinimap::setHotseatWait()
{
	setAIRadar(true);
}

void CMinimap::animate(uint32_t msPassed, const MapGroundView & view)
{
}

std::vector<ObjectInstanceID> CMinimap::getVisibleHeroes()
{
	std::vector<ObjectInstanceID> visibleHeroes;

	for (const auto & player : PlayerColor::ALL_PLAYERS())
	{
		if (GAME->interface()->cb->getPlayerStatus(player, false) != EPlayerStatus::INGAME)
			continue;

		for (const auto & hero : GAME->interface()->cb->getHeroes(player))
			visibleHeroes.push_back(hero->id);
	}

	return visibleHeroes;
}

void CMinimap::updateTiles(const FowTilesType & positions)
{
	if(minimap)
	{
		const bool minimapShowHeroes = settings["adventure"]["minimapShowHeroes"].Bool();

		if(style->fogEdgeStrength > 0)
		{
			// 揭开迷雾会改变四邻是否贴着迷雾（勾边），四邻一起重算
			const int3 mapSizes = GAME->interface()->cb->getMapSize();
			FowTilesType withNeighbours = positions;
			for(const auto & tile : positions)
				for(const auto & offset : neighbourOffsets)
					if(isInMap(tile + offset, mapSizes))
						withNeighbours.insert(tile + offset);

			for(const auto & tile : withNeighbours)
				minimap->refreshTile(tile, minimapShowHeroes);
		}
		else
		{
			for (auto const & tile : positions)
				minimap->refreshTile(tile, minimapShowHeroes);
		}
	}

	redraw();
}
