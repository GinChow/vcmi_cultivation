/*
 * MapRenderer.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "MapRenderer.h"

#include "IMapRendererContext.h"
#include "MapObjectRig.h"
#include "MapViewModel.h"
#include "mapHandler.h"

#include "../CPlayerInterface.h"
#include "../CServerHandler.h"
#include "../GameInstance.h"
#include "../Client.h"
#include "../GameEngine.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/ICacheableAsset.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"
#include "render/Colors.h"
#include "render/Graphics.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/gameState/CGameState.h"
#include "../../lib/RiverHandler.h"
#include "../../lib/RoadHandler.h"
#include "../../lib/TerrainHandler.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/MapObjectDrawOrder.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/mapObjects/ObjectTemplate.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/mapping/TerrainTile.h"
#include "../../lib/pathfinder/CGPathNode.h"

/// 迷雾的校验值（getTileChecksum 第 7 项）：原版迷雾在法术射程外为 0xfd、完全盖住为 0xfe、半遮是图块编号（远小于这些值）；
/// 云雾模式（2026-11-18）用另外两个值，切换模式时迷雾里的图块校验值一定变化
constexpr uint8_t fogChecksumOutOfRange = 0xff - 2;
constexpr uint8_t fogChecksumCloud = 0xff - 4;
constexpr uint8_t fogChecksumCloudOutOfRange = 0xff - 5;

struct NeighborTilesInfo
{
	//567
	//3 4
	//012
	std::bitset<8> d;

	NeighborTilesInfo(IMapRendererContext & context, const int3 & pos)
	{
		auto checkTile = [&](int dx, int dy)
		{
			return context.isVisible(pos + int3(dx, dy, 0));
		};

		// sides
		d[1] = checkTile(0, +1);
		d[3] = checkTile(-1, 0);
		d[4] = checkTile(+1, 0);
		d[6] = checkTile(0, -1);

		// corners - select visible image if either corner or adjacent sides are visible
		d[0] = d[1] || d[3] || checkTile(-1, +1);
		d[2] = d[1] || d[4] || checkTile(+1, +1);
		d[5] = d[3] || d[6] || checkTile(-1, -1);
		d[7] = d[4] || d[6] || checkTile(+1, -1);
	}

	bool areAllHidden() const
	{
		return d.none();
	}

	int getBitmapID() const
	{
		//NOTE: some images have unused in VCMI pair (same blockmap but a bit different look)
		// 0-1, 2-3, 4-5, 11-13, 12-14
		static const int visBitmaps[256] = {
			-1,  34,   4,   4,  22,  23,   4,   4,  36,  36,  38,  38,  47,  47,  38,  38, //16
			 3,  25,  12,  12,   3,  25,  12,  12,   9,   9,   6,   6,   9,   9,   6,   6, //32
			35,  39,  48,  48,  41,  43,  48,  48,  36,  36,  38,  38,  47,  47,  38,  38, //48
			26,  49,  28,  28,  26,  49,  28,  28,   9,   9,   6,   6,   9,   9,   6,   6, //64
			 0,  45,  29,  29,  24,  33,  29,  29,  37,  37,   7,   7,  50,  50,   7,   7, //80
			13,  27,  44,  44,  13,  27,  44,  44,   8,   8,  10,  10,   8,   8,  10,  10, //96
			 0,  45,  29,  29,  24,  33,  29,  29,  37,  37,   7,   7,  50,  50,   7,   7, //112
			13,  27,  44,  44,  13,  27,  44,  44,   8,   8,  10,  10,   8,   8,  10,  10, //128
			15,  17,  30,  30,  16,  19,  30,  30,  46,  46,  40,  40,  32,  32,  40,  40, //144
			 2,  25,  12,  12,   2,  25,  12,  12,   9,   9,   6,   6,   9,   9,   6,   6, //160
			18,  42,  31,  31,  20,  21,  31,  31,  46,  46,  40,  40,  32,  32,  40,  40, //176
			26,  49,  28,  28,  26,  49,  28,  28,   9,   9,   6,   6,   9,   9,   6,   6, //192
			 0,  45,  29,  29,  24,  33,  29,  29,  37,  37,   7,   7,  50,  50,   7,   7, //208
			13,  27,  44,  44,  13,  27,  44,  44,   8,   8,  10,  10,   8,   8,  10,  10, //224
			 0,  45,  29,  29,  24,  33,  29,  29,  37,  37,   7,   7,  50,  50,   7,   7, //240
			13,  27,  44,  44,  13,  27,  44,  44,   8,   8,  10,  10,   8,   8,  10,  10  //256
		};

		return visBitmaps[d.to_ulong()]; // >=0 -> partial hide, <0 - full hide
	}
};

MapTileStorage::MapTileStorage(size_t capacity)
	: animations(capacity)
	, groupCounts(capacity)
{
}

void MapTileStorage::load(size_t index, const AnimationPath & filename, EImageBlitMode blitMode)
{
	for(auto & rotation : groupCounts[index])
		rotation.clear();

	auto & terrainAnimations = animations[index];

	for(auto & entry : terrainAnimations)
	{
		if (!filename.empty())
			entry = ENGINE->renderHandler().loadAnimation(filename, blitMode);
	}

	if (terrainAnimations[1])
		terrainAnimations[1]->verticalFlip();

	if (terrainAnimations[3])
		terrainAnimations[3]->verticalFlip();

	if (terrainAnimations[2])
		terrainAnimations[2]->horizontalFlip();

	if (terrainAnimations[3])
		terrainAnimations[3]->horizontalFlip();
}

std::shared_ptr<IImage> MapTileStorage::find(size_t fileIndex, size_t rotationIndex, size_t imageIndex, size_t groupIndex)
{
	const auto & animation = animations[fileIndex][rotationIndex];
	if (animation)
		return animation->getImage(imageIndex, groupIndex);
	else
		return nullptr;
}

int MapTileStorage::computeGroupCount(size_t fileIndex, size_t rotationIndex, size_t imageIndex) const
{
	const auto & animation = animations[fileIndex][rotationIndex];
	if (animation)
		for(int i = 0;; i++)
			if(animation->size(i) <= imageIndex)
				return i;
	return 1;
}

int MapTileStorage::groupCount(size_t fileIndex, size_t rotationIndex, size_t imageIndex)
{
	auto & cached = groupCounts[fileIndex][rotationIndex];

	if (cached.size() <= imageIndex)
		cached.resize(imageIndex + 1, -1);

	if (cached[imageIndex] < 0)
		cached[imageIndex] = computeGroupCount(fileIndex, rotationIndex, imageIndex);

	return cached[imageIndex];
}

MapRendererTerrain::MapRendererTerrain()
	: storage(LIBRARY->terrainTypeHandler->objects.size())
{
	logGlobal->debug("Loading map terrains");
	for(const auto & terrain : LIBRARY->terrainTypeHandler->objects)
		storage.load(terrain->getIndex(), AnimationPath::builtin(terrain->tilesFilename.getName() + (terrain->paletteAnimation.size() ? "_Shifted": "")), EImageBlitMode::OPAQUE);
	logGlobal->debug("Done loading map terrains");
}

void MapRendererTerrain::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	const TerrainTile & mapTile = context.getMapTile(coordinates);

	int32_t terrainIndex = mapTile.getTerrainID().getNum();
	int32_t imageIndex = mapTile.terView;
	int32_t rotationIndex = mapTile.extTileFlags % 4;

	int groupCount = storage.groupCount(terrainIndex, rotationIndex, imageIndex);
	const auto & image = storage.find(terrainIndex, rotationIndex, imageIndex, groupCount > 1 ? context.terrainImageIndex(groupCount) : 0);

	assert(image);
	if (!image)
	{
		logGlobal->error("Failed to find image %d for terrain %s on tile %s", imageIndex, mapTile.getTerrain()->getNameTranslated(), coordinates.toString());
		return;
	}

	target.draw(image, Point(0, 0));
}

AnimationPath tileCompanionPath(const AnimationPath & tiles, const std::string & suffix)
{
	std::string name = tiles.getName();
	if(boost::starts_with(name, "SPRITES/"))
		name = name.substr(std::string("SPRITES/").length());

	const AnimationPath path = AnimationPath::builtin("SPRITES/" + name + suffix);
	if(CResourceHandler::get()->existsResource(path) || CResourceHandler::get()->existsResource(path.toType<EResType::JSON>()))
		return path;
	return {};
}

MapRendererWaterMask::MapRendererWaterMask()
	: storage(LIBRARY->terrainTypeHandler->objects.size())
	, riverStorage(LIBRARY->riverTypeHandler->objects.size())
{
	// 遮罩是可选的：模组没提供就不画，水面也就没有特效，不报错
	for(const auto & terrain : LIBRARY->terrainTypeHandler->objects)
	{
		const AnimationPath path = terrain->isWater() ? tileCompanionPath(terrain->tilesFilename, "_MASK") : AnimationPath();
		if(!path.empty())
			storage.load(terrain->getIndex(), path, EImageBlitMode::OPAQUE);
	}

	// 河流遮罩只有清水河、泥水河：冰河结冰、岩浆河是熔岩，模组不提供
	for(const auto & river : LIBRARY->riverTypeHandler->objects)
	{
		const AnimationPath path = tileCompanionPath(river->tilesFilename, "_MASK");
		if(!path.empty())
			riverStorage.load(river->getIndex(), path, EImageBlitMode::COLORKEY);
	}
}

void MapRendererWaterMask::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	const TerrainTile & mapTile = context.getMapTile(coordinates);

	// 帧号和翻转与地形图块相同，遮罩没有动画，只取第 0 组
	const auto & image = storage.find(mapTile.getTerrainID().getNum(), mapTile.extTileFlags % 4, mapTile.terView);

	if(image)
		target.draw(image, Point(0, 0));

	// 河流遮罩叠在上面：帧号、翻转与河流图块相同（见 MapRendererRiver）
	if(context.showRivers() && mapTile.hasRiver())
	{
		const auto & riverImage = riverStorage.find(mapTile.getRiverID().getNum(), (mapTile.extTileFlags >> 2) % 4, mapTile.riverDir);
		if(riverImage)
			target.draw(riverImage, Point(0, 0));
	}
}

MapRendererTerrainSplat::MapRendererTerrainSplat()
	: storage(LIBRARY->terrainTypeHandler->objects.size())
{
	// 分布图是可选的：模组没提供就不画，那种地形照旧显示图块原画。水面图块也有（岸上的沙滩算沙地），岩石没有
	for(const auto & terrain : LIBRARY->terrainTypeHandler->objects)
	{
		if(terrain->isRock())
			continue;
		const AnimationPath path = tileCompanionPath(terrain->tilesFilename, "_SPLAT");
		if(!path.empty())
			storage.load(terrain->getIndex(), path, EImageBlitMode::OPAQUE);
	}
}

void MapRendererTerrainSplat::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	const TerrainTile & mapTile = context.getMapTile(coordinates);

	// 帧号和翻转与地形图块相同；分布图没有动画，只取第 0 组
	const auto & image = storage.find(mapTile.getTerrainID().getNum(), mapTile.extTileFlags % 4, mapTile.terView);
	if(image)
		target.draw(image, Point(0, 0));
}

uint8_t MapRendererTerrain::checksum(IMapRendererContext & context, const int3 & coordinates)
{
	const TerrainTile & mapTile = context.getMapTile(coordinates);

	if(!mapTile.getTerrain()->paletteAnimation.empty())
		return context.terrainImageIndex(250);
	return 0xff - 1;
}

MapRendererRiver::MapRendererRiver()
	: storage(LIBRARY->riverTypeHandler->objects.size())
{
	logGlobal->debug("Loading map rivers");
	for(const auto & river : LIBRARY->riverTypeHandler->objects)
		storage.load(river->getIndex(), AnimationPath::builtin(river->tilesFilename.getName() + (river->paletteAnimation.size() ? "_Shifted": "")), EImageBlitMode::COLORKEY);
	logGlobal->debug("Done loading map rivers");
}

void MapRendererRiver::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates, std::optional<MapMaskBlend> mask)
{
	const TerrainTile & mapTile = context.getMapTile(coordinates);

	if(!mapTile.hasRiver())
		return;

	int32_t terrainIndex = mapTile.getRiverID().getNum();
	int32_t imageIndex = mapTile.riverDir;
	int32_t rotationIndex = (mapTile.extTileFlags >> 2) % 4;

	int groupCount = storage.groupCount(terrainIndex, rotationIndex, imageIndex);
	const auto & image = storage.find(terrainIndex, rotationIndex, imageIndex, groupCount > 1 ? context.terrainImageIndex(groupCount) : 0);

	if(mask && image)
		target.drawMapMask(image, Point(0, 0), Rect(Point(0, 0), image->dimensions()), *mask);
	else
		target.draw(image, Point(0, 0));
}

uint8_t MapRendererRiver::checksum(IMapRendererContext & context, const int3 & coordinates)
{
	const TerrainTile & mapTile = context.getMapTile(coordinates);

	if(!mapTile.getRiver()->paletteAnimation.empty())
		return context.terrainImageIndex(250);
	return 0xff-1;
}

MapRendererRoad::MapRendererRoad()
	: storage(LIBRARY->roadTypeHandler->objects.size())
{
	logGlobal->debug("Loading map roads");
	for(const auto & road : LIBRARY->roadTypeHandler->objects)
		storage.load(road->getIndex(), road->tilesFilename, EImageBlitMode::COLORKEY);
	logGlobal->debug("Done loading map roads");
}

void MapRendererRoad::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates, std::optional<MapMaskBlend> mask)
{
	auto draw = [&](const std::shared_ptr<IImage> & image, const Point & position, const Rect & source)
	{
		if(mask && image)
			target.drawMapMask(image, position, source, *mask);
		else
			target.draw(image, position, source);
	};

	const int3 coordinatesAbove = coordinates - int3(0, 1, 0);

	if(context.isInMap(coordinatesAbove))
	{
		const TerrainTile & mapTileAbove = context.getMapTile(coordinatesAbove);
		if(mapTileAbove.hasRoad())
		{
			int32_t terrainIndex = mapTileAbove.getRoadID().getNum();
			int32_t imageIndex = mapTileAbove.roadDir;
			int32_t rotationIndex = (mapTileAbove.extTileFlags >> 4) % 4;

			const auto & image = storage.find(terrainIndex, rotationIndex, imageIndex);
			draw(image, Point(0, 0), Rect(0, 16, 32, 16));
		}
	}

	const TerrainTile & mapTile = context.getMapTile(coordinates);
	if(mapTile.hasRoad())
	{
		int32_t terrainIndex = mapTile.getRoadID().getNum();
		int32_t imageIndex = mapTile.roadDir;
		int32_t rotationIndex = (mapTile.extTileFlags >> 4) % 4;

		const auto & image = storage.find(terrainIndex, rotationIndex, imageIndex);
		draw(image, Point(0, 16), Rect(0, 0, 32, 16));
	}
}

uint8_t MapRendererRoad::checksum(IMapRendererContext & context, const int3 & coordinates)
{
	return 0;
}

MapRendererBorder::MapRendererBorder()
{
	const auto backgroundPath = ImagePath::builtin("mapBorderBackground");
	if(CResourceHandler::get()->existsResource(backgroundPath.addPrefix("DATA/")))
	{
		background = ENGINE->renderHandler().loadImage(backgroundPath, EImageBlitMode::OPAQUE);
		// 四角四边叠在底纹上，要按 alpha 画
		animation = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("EDG"), EImageBlitMode::SIMPLE);
	}
	else
		animation = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("EDG"), EImageBlitMode::OPAQUE);
}

bool MapRendererBorder::isFrameTile(IMapRendererContext & context, const int3 & tile) const
{
	const int3 size = context.getMapSize();
	return tile.x >= -1 && tile.x <= size.x && tile.y >= -1 && tile.y <= size.y;
}

void MapRendererBorder::renderBackground(Canvas & target, const int3 & coordinates)
{
	const Point period = background->dimensions();
	if(period.x <= 0 || period.y <= 0)
		return;

	const auto wrap = [](int value, int length) { return ((value % length) + length) % length; };
	const int tileSize = 32;
	// 图块可能跨过底纹图的右边、下边（周期不是 32 的倍数时），分段取
	for(int y = 0; y < tileSize;)
	{
		const int sy = wrap(coordinates.y * tileSize + y, period.y);
		const int h = std::min(tileSize - y, period.y - sy);
		for(int x = 0; x < tileSize;)
		{
			const int sx = wrap(coordinates.x * tileSize + x, period.x);
			const int w = std::min(tileSize - x, period.x - sx);
			target.draw(background, Point(x, y), Rect(sx, sy, w, h));
			x += w;
		}
		y += h;
	}
}

size_t MapRendererBorder::getIndexForTile(IMapRendererContext & context, const int3 & tile)
{
	assert(!context.isInMap(tile));

	int3 size = context.getMapSize();

	if(tile.x < -1 || tile.x > size.x || tile.y < -1 || tile.y > size.y)
		return std::abs(tile.x) % 4 + 4 * (std::abs(tile.y) % 4);

	if(tile.x == -1 && tile.y == -1)
		return 16;

	if(tile.x == size.x && tile.y == -1)
		return 17;

	if(tile.x == size.x && tile.y == size.y)
		return 18;

	if(tile.x == -1 && tile.y == size.y)
		return 19;

	if(tile.y == -1)
		return 20 + (tile.x % 4);

	if(tile.x == size.x)
		return 24 + (tile.y % 4);

	if(tile.y == size.y)
		return 28 + (tile.x % 4);

	if(tile.x == -1)
		return 32 + (tile.y % 4);

	//else - visible area, no renderable border
	assert(0);
	return 0;
}

void MapRendererBorder::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	// 原版察看世界、藏宝图里世界之外涂黑；有装裱底纹时一律画底纹和边框，与大地图一致
	if (!context.showBorder() && !background)
	{
		target.drawColor(Rect(0,0,32,32), Colors::BLACK);
		return;
	}

	if (!background)
	{
		const auto & image = animation->getImage(getIndexForTile(context, coordinates));
		target.draw(image, Point(0, 0));
		return;
	}

	renderBackground(target, coordinates);
	if (isFrameTile(context, coordinates))
		target.draw(animation->getImage(getIndexForTile(context, coordinates)), Point(0, 0));
}

uint8_t MapRendererBorder::checksum(IMapRendererContext & context, const int3 & coordinates)
{
	return 0;
}

MapRendererFow::MapRendererFow()
{
	fogOfWarFullHide = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("TSHRC"), EImageBlitMode::OPAQUE);
	fogOfWarPartialHide = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("TSHRE"), EImageBlitMode::SIMPLE);

	static const std::vector<int> rotations = {22, 15, 2, 13, 12, 16, 28, 17, 20, 19, 7, 24, 26, 25, 30, 32, 27};

	size_t size = fogOfWarPartialHide->size(0); //group size after next rotation

	for(const int rotation : rotations)
	{
		fogOfWarPartialHide->duplicateImage(0, rotation, 0);
		fogOfWarPartialHide->verticalFlip(size, 0);
		size++;
	}
}

void MapRendererFow::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const NeighborTilesInfo & neighborInfo)
{
	assert(!context.isVisible(coordinates));

	int retBitmapID = neighborInfo.getBitmapID(); // >=0 -> partial hide, <0 - full hide
	if(retBitmapID < 0)
	{
		// generate a number that is predefined for each tile,
		// but appears random to break visible pattern in large areas of fow
		// current approach (use primes as magic numbers for formula) looks to be suitable
		size_t pseudorandomNumber = ((coordinates.x * 997) ^ (coordinates.y * 1009)) / 101;
		size_t imageIndex = pseudorandomNumber % fogOfWarFullHide->size();

		if (context.showSpellRange(coordinates))
			target.drawColor(Rect(0,0,32,32), Colors::BLACK);
		else
			target.draw(fogOfWarFullHide->getImage(imageIndex), Point(0, 0));
	}
	else
	{
		target.draw(fogOfWarPartialHide->getImage(retBitmapID), Point(0, 0));
	}
}

uint8_t MapRendererFow::checksum(IMapRendererContext & context, const int3 & coordinates, const NeighborTilesInfo & neighborInfo)
{
	if (context.showSpellRange(coordinates))
		return fogChecksumOutOfRange;

	int retBitmapID = neighborInfo.getBitmapID();
	if(retBitmapID < 0)
		return 0xff - 1;
	return retBitmapID;
}

/// Heroes and boats are drawn as one image, other objects are split into shadow, body and player color layers
static bool objectIsSplitIntoLayers(const CGObjectInstance * obj)
{
	return !MapObjectDrawOrder::usesFixedDrawSlot(obj);
}

static bool objectIsFlaggable(const CGObjectInstance * obj)
{
	return obj->ID != Obj::BOAT && obj->ID != Obj::HERO && obj->getOwner() != PlayerColor::UNFLAGGABLE;
}

std::shared_ptr<CAnimation> MapRendererObjects::getBodyAnimation(const CGObjectInstance* obj)
{
	const auto & info = obj->appearance;

	//the only(?) invisible object
	if(info->id == Obj::EVENT)
		return std::shared_ptr<CAnimation>();

	if(info->animationFile.empty())
	{
		logGlobal->warn("Def name for obj (%d,%d) is empty!", info->id, info->subid);
		return std::shared_ptr<CAnimation>();
	}

	bool generateMovementGroups = (info->id == Obj::BOAT) || (info->id == Obj::HERO);

	EImageBlitMode mode = EImageBlitMode::WITH_SHADOW;
	if(objectIsSplitIntoLayers(obj))
		mode = objectIsFlaggable(obj) ? EImageBlitMode::ONLY_BODY_HIDE_FLAG_COLOR : EImageBlitMode::ONLY_BODY_IGNORE_OVERLAY;

	// Boat appearance files only contain single, unanimated image
	// proper boat animations are actually in different file
	if (info->id == Obj::BOAT)
		if(auto boat = dynamic_cast<const CGBoat*>(obj); boat && !boat->actualAnimation.empty())
			return getAnimation(boat->actualAnimation, generateMovementGroups, mode);

	return getAnimation(info->animationFile, generateMovementGroups, mode);
}

std::shared_ptr<CAnimation> MapRendererObjects::getShadowAnimation(const CGObjectInstance * obj)
{
	const auto & info = obj->appearance;

	if(!objectIsSplitIntoLayers(obj) || info->animationFile.empty())
		return nullptr;

	return getAnimation(info->animationFile, false, objectIsFlaggable(obj) ? EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR : EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION);
}

std::shared_ptr<CAnimation> MapRendererObjects::getColorOverlayAnimation(const CGObjectInstance * obj)
{
	const auto & info = obj->appearance;

	if(!objectIsSplitIntoLayers(obj) || !objectIsFlaggable(obj) || info->animationFile.empty())
		return nullptr;

	// 门前立幡的建筑（2026-12-29），本体里不再画旗
	if(!getBannerPosts(obj).empty())
		return nullptr;

	return getAnimation(info->animationFile, false, EImageBlitMode::ONLY_FLAG_COLOR);
}

std::shared_ptr<IImage> MapRendererObjects::getHeroToken(const CGObjectInstance * obj)
{
	if(obj->ID == Obj::HERO)
		return factionMarks.heroToken(obj->tempOwner);

	if(obj->ID == Obj::BOAT)
		if(const auto * boat = dynamic_cast<const CGBoat *>(obj); boat && boat->getBoardedHero())
			return factionMarks.heroToken(boat->getBoardedHero()->tempOwner);

	return nullptr;
}

const std::vector<Point> & MapRendererObjects::getBannerPosts(const CGObjectInstance * obj) const
{
	static const std::vector<Point> none;
	return objectIsSplitIntoLayers(obj) && objectIsFlaggable(obj) ? factionMarks.bannerPosts(spriteName(obj)) : none;
}

std::shared_ptr<CAnimation> MapRendererObjects::getAnimation(const AnimationPath & filename, bool generateMovementGroups, EImageBlitMode mode)
{
	const auto key = std::make_pair(filename, mode);
	auto it = animations.find(key);

	if(it != animations.end())
		return it->second;

	auto ret = ENGINE->renderHandler().loadAnimation(filename, mode);
	animations[key] = ret;

	if(generateMovementGroups)
	{
		ret->createFlippedGroup(1, 13);
		ret->createFlippedGroup(2, 14);
		ret->createFlippedGroup(3, 15);

		ret->createFlippedGroup(6, 10);
		ret->createFlippedGroup(7, 11);
		ret->createFlippedGroup(8, 12);
	}
	return ret;
}

std::shared_ptr<IImage> MapRendererObjects::getImage(const ImagePath & filename) const
{
	auto it = images.find(filename);

	if(it != images.end())
		return it->second;

	auto ret = ENGINE->renderHandler().loadImage(filename, EImageBlitMode::SIMPLE);
	images[filename] = ret;

	return ret;
}

std::shared_ptr<CAnimation> MapRendererObjects::getFlagAnimation(const CGObjectInstance* obj)
{
	// 修士身侧悬令牌（2026-12-29），不再打旗
	if(getHeroToken(obj))
		return nullptr;

	//TODO: relocate to config file?
	static const std::vector<std::string> heroFlags = {
		"AF00", "AF01", "AF02", "AF03", "AF04", "AF05", "AF06", "AF07"
	};

	if(obj->ID == Obj::HERO)
	{
		assert(dynamic_cast<const CGHeroInstance *>(obj) != nullptr);
		assert(obj->tempOwner.isValidPlayer());
		return getAnimation(AnimationPath::builtin(heroFlags[obj->tempOwner.getNum()]), true, EImageBlitMode::WITH_SHADOW);
	}

	if(obj->ID == Obj::BOAT)
	{
		const auto * boat = dynamic_cast<const CGBoat *>(obj);
		if(boat && boat->getBoardedHero() && !boat->flagAnimations[boat->getBoardedHero()->tempOwner.getNum()].empty())
			return getAnimation(boat->flagAnimations[boat->getBoardedHero()->tempOwner.getNum()], true, EImageBlitMode::WITH_SHADOW);
	}

	return nullptr;
}

std::shared_ptr<CAnimation> MapRendererObjects::getOverlayAnimation(const CGObjectInstance * obj)
{
	if(obj->ID == Obj::BOAT)
	{
		// Boats have additional animation with waves around boat
		const auto * boat = dynamic_cast<const CGBoat *>(obj);
		if(boat && boat->getBoardedHero() && !boat->overlayAnimation.empty())
			return getAnimation(boat->overlayAnimation, true, EImageBlitMode::WITH_SHADOW);
	}
	return nullptr;
}

std::shared_ptr<IImage> MapRendererObjects::getImageToRender(const IMapRendererContext & context, const CGObjectInstance * obj, const std::shared_ptr<CAnimation>& animation, bool firstFrame) const
{
	if(!animation)
		return nullptr;

	size_t groupIndex = context.objectGroupIndex(obj->id);

	if(animation->size(groupIndex) == 0)
		return nullptr;
	
	auto attackerPos = context.attackedMonsterDirection(obj);
	if(attackerPos != -1)
	{
		const auto * creature = dynamic_cast<const CArmedInstance *>(obj);
		auto const & creatureType = LIBRARY->creh->objects[creature->appearance->subid];
		auto dir = std::vector<int>({1, 2, 7, 8});
		ImagePath imgPath = std::count(dir.begin(), dir.end(), attackerPos) ? creatureType->mapAttackFromRight : creatureType->mapAttackFromLeft;
		if(!imgPath.empty())
			return getImage(imgPath);
	}

	size_t frameIndex = firstFrame ? 0 : context.objectImageIndex(obj->id, animation->size(groupIndex));

	return animation->getImage(frameIndex, groupIndex);
}

void MapRendererObjects::renderImage(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const CGObjectInstance * object, const std::shared_ptr<IImage>& image, double transparencyFactor, bool applyOwnerColor, std::optional<MapMaskBlend> mask)
{
	if(!image)
		return;

	auto transparency = static_cast<uint8_t>(std::round(255 * context.objectTransparency(object->id, coordinates) * transparencyFactor));

	if (transparency == 0)
		return;

	image->setAlpha(transparency);
	if (applyOwnerColor && object->ID != Obj::HERO) // heroes use separate image with flag instead of player-colored palette
	{
		if (object->getOwner().isValidPlayer())
			image->setOverlayColor(graphics->playerColors[object->getOwner().getNum()]);

		if (object->getOwner() == PlayerColor::NEUTRAL)
			image->setOverlayColor(graphics->neutralColor);
	}

	Point offsetPixels = context.objectImageOffset(object->id, coordinates);

	if ( offsetPixels.x < image->dimensions().x && offsetPixels.y < image->dimensions().y)
	{
		Point imagePos = image->dimensions() - offsetPixels - Point(32, 32);
		if(mask)
			target.drawMapMask(image, Point(0, 0), Rect(imagePos, Point(32, 32)), *mask);
		else
			target.draw(image, Point(0, 0), Rect(imagePos, Point(32,32)));
	}
}

Rect MapRendererObjects::tileArea(IMapRendererContext & context, const int3 & coordinates, const CGObjectInstance * object, const Point & imageSize)
{
	return Rect(imageSize - context.objectImageOffset(object->id, coordinates) - Point(32, 32), Point(32, 32));
}

void MapRendererObjects::renderBanners(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const CGObjectInstance * object, CanvasMeshBlend layer)
{
	const auto & posts = getBannerPosts(object);
	const auto & body = getObjectImages(context, object)[LAYER_BODY];
	if(posts.empty() || !body)
		return;

	const auto transparency = static_cast<uint8_t>(std::round(255 * context.objectTransparency(object->id, coordinates)));
	factionMarks.drawBanners(target, tileArea(context, coordinates, object, body->dimensions()), posts, object->getOwner(), context.objectClock(), object->id.getNum(), transparency, layer);
}

void MapRendererObjects::renderShadow(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const CGObjectInstance * object)
{
	renderImage(context, target, coordinates, object, getObjectImages(context, object)[LAYER_SHADOW], 1.0, false);
}

void MapRendererObjects::renderObject(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const CGObjectInstance * instance, double transparencyFactor, std::optional<MapMaskBlend> mask)
{
	// only the images are shared across tiles - transparency and offset stay per-tile
	const auto & images = getObjectImages(context, instance);

	// 有活动部件的建筑：底图加部件，遮挡遮罩上也是。软件画布照旧用部件静止时的整图
	if(const auto & body = getRiggedBody(instance); body.rig && (!mask || *mask == MapMaskBlend::OCCLUDER) && target.canDrawMesh())
		renderRiggedBody(context, target, coordinates, instance, body, transparencyFactor, mask ? CanvasMeshBlend::OCCLUDER : CanvasMeshBlend::NORMAL);
	else
		// player color is a layer of its own for flaggable objects, otherwise it is part of the body image
		renderImage(context, target, coordinates, instance, images[LAYER_BODY], transparencyFactor, images[LAYER_COLOR_OVERLAY] == nullptr && getBannerPosts(instance).empty(), mask);

	for(auto layer : {LAYER_COLOR_OVERLAY, LAYER_FLAG, LAYER_OVERLAY})
		renderImage(context, target, coordinates, instance, images[layer], transparencyFactor, true, mask);
	if(const auto token = getHeroToken(instance))
	{
		renderImage(context, target, coordinates, instance, token, transparencyFactor, false, mask);
		if(mask == MapMaskBlend::CUTOUT)
			renderImage(context, target, coordinates, instance, factionMarks.heroTokenRelief(), transparencyFactor, false);
	}
}

void MapRendererObjects::renderSingleObject(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const CGObjectInstance * object)
{
	renderObject(context, target, coordinates, object);
	renderBanners(context, target, coordinates, object);
}

void MapRendererObjects::renderGround(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	for(const auto & objectID : context.getObjects(coordinates))
	{
		const auto * objectInstance = context.getObject(objectID);

		if(objectInstance && MapObjectDrawOrder::isSpecialGround(objectInstance))
		{
			renderShadow(context, target, coordinates, objectInstance);
			renderObject(context, target, coordinates, objectInstance);
		}
	}
}

std::string MapRendererObjects::spriteName(const CGObjectInstance * obj)
{
	if(!obj || !obj->appearance || obj->appearance->animationFile.empty())
		return {};

	std::string name = obj->appearance->animationFile.getName();
	if(boost::starts_with(name, "SPRITES/"))
		name = name.substr(std::string("SPRITES/").length());
	return name;
}

std::shared_ptr<CAnimation> MapRendererObjects::findCompanionAnimation(std::map<std::string, std::shared_ptr<CAnimation>> & cache, const CGObjectInstance * obj, const std::string & suffix)
{
	const std::string name = spriteName(obj);
	if(name.empty())
		return nullptr;

	auto it = cache.find(name);
	if(it != cache.end())
		return it->second;

	std::shared_ptr<CAnimation> companion;
	const AnimationPath path = AnimationPath::builtin("SPRITES/" + name + suffix);
	if(CResourceHandler::get()->existsResource(path) || CResourceHandler::get()->existsResource(path.toType<EResType::JSON>()))
		companion = ENGINE->renderHandler().loadAnimation(path, EImageBlitMode::SIMPLE);

	cache[name] = companion;
	return companion;
}

const MapRendererObjects::RiggedBody & MapRendererObjects::getRiggedBody(const CGObjectInstance * obj)
{
	static const RiggedBody none;
	const std::string name = spriteName(obj);
	if(name.empty())
		return none;

	auto it = riggedBodies.find(name);
	if(it != riggedBodies.end())
		return it->second;

	RiggedBody body;
	if(ENGINE->screenHandler().isGpuRenderingEnabled())
	{
		body.rig = MapObjectRig::load(name);
		if(body.rig)
		{
			const AnimationPath path = AnimationPath::builtin("SPRITES/" + name + "_RIG");
			body.image = ENGINE->renderHandler().loadAnimation(path, EImageBlitMode::ONLY_BODY_IGNORE_OVERLAY)->getImage(0, 0);
			if(const auto relief = ENGINE->renderHandler().loadAnimation(path, EImageBlitMode::SIMPLE); relief->size(1) > 0)
				body.relief = relief->getImage(0, 1);
		}
		if(!body.image)
			body.rig = nullptr;
	}
	return riggedBodies.emplace(name, body).first->second;
}

void MapRendererObjects::renderRiggedBody(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const CGObjectInstance * object, const RiggedBody & body, double transparencyFactor, CanvasMeshBlend layer)
{
	const auto mask = layer == CanvasMeshBlend::OCCLUDER ? std::optional(MapMaskBlend::OCCLUDER) : std::nullopt;
	renderImage(context, target, coordinates, object, layer == CanvasMeshBlend::RELIEF ? body.relief : body.image, transparencyFactor, false, mask);

	const auto transparency = static_cast<uint8_t>(std::round(255 * context.objectTransparency(object->id, coordinates) * transparencyFactor));
	const Rect area = tileArea(context, coordinates, object, body.image->dimensions());
	const uint32_t seed = object->id.getNum();
	if(transparency != 0 && body.rig->touches(area))
		body.rig->draw(target, area, body.rig->stepAt(context.objectClock(), seed), seed, transparency, layer);
}

CanvasImageTransform MapRendererObjects::cardTransform(const MapCardView & view, const Card & card, const Point & imageSize) const
{
	const MapParallax & parallax = view.parallax;
	const float tile = view.tileSize;
	const float halfX = static_cast<float>(view.viewSize.x) * 0.5f;
	const float halfY = static_cast<float>(view.viewSize.y) * 0.5f;
	const float squash = parallax.squash();
	const float native = static_cast<float>(MapViewModel::getNativeTileSize().x);
	// 这张图左上角的地图坐标（图块）：各层图都与本体右下角对齐（同 renderImage）
	const float left = static_cast<float>(card.bodyCorner.x - imageSize.x) / native;
	const float top = static_cast<float>(card.bodyCorner.y - imageSize.y) / native;

	CanvasImageTransform transform;
	// 原版的阴影（自带在图里或单独一层）照画：大地图没有另投的影子
	transform.keepShadow = true;

	if(card.flat)
	{
		// 贴地物件：地面透视在物件中心处的一阶近似，整件铺在地上（纵向压扁，横向随行略有斜切）
		const float k0 = card.scale;
		const float dk = k0 * k0 * parallax.tilt * squash / parallax.halfHeight; // dk / dy
		const float qx0 = card.centerX - parallax.centerX;
		const float qy0 = card.centerY - parallax.centerY;
		transform.xx = tile * k0 / native;
		transform.xy = tile * qx0 * dk / native;
		transform.x0 = halfX + tile * (k0 * (left - parallax.centerX) + qx0 * dk * (top - parallax.centerY - qy0));
		transform.yx = 0.0f;
		transform.yy = tile * squash * (k0 + qy0 * dk) / native;
		transform.y0 = halfY + tile * (squash * k0 * qy0 + squash * (k0 + qy0 * dk) * (top - parallax.centerY - qy0));
		return transform;
	}

	// 立牌：整件等比缩放 k，脚底那一行正好落在它下面那块地面投影后的位置上；比脚底高的部分按原样竖着，不压扁
	const float k = card.scale;
	transform.xx = tile * k / native;
	transform.yy = tile * k / native;
	transform.x0 = halfX + tile * k * (left - parallax.centerX);
	transform.y0 = halfY + tile * k * (top - parallax.centerY - (1.0f - squash) * (card.footY - parallax.centerY));
	return transform;
}

void MapRendererObjects::renderCardImage(IMapRendererContext & context, Canvas & target, const MapCardView & view, const Card & card, const std::shared_ptr<IImage> & image, double transparencyFactor, bool applyOwnerColor, std::optional<MapMaskBlend> mask, float lift)
{
	if(!image)
		return;

	const auto transparency = static_cast<uint8_t>(std::round(255 * context.objectTransparency(card.object->id, card.tile) * transparencyFactor));
	if(transparency == 0)
		return;

	image->setAlpha(transparency);
	if(applyOwnerColor && card.object->ID != Obj::HERO)
	{
		if(card.object->getOwner().isValidPlayer())
			image->setOverlayColor(graphics->playerColors[card.object->getOwner().getNum()]);

		if(card.object->getOwner() == PlayerColor::NEUTRAL)
			image->setOverlayColor(graphics->neutralColor);
	}

	CanvasImageTransform transform = cardTransform(view, card, image->dimensions());
	transform.y0 += transform.yy * lift;
	CanvasImageTransformGuard guard(target, transform);
	if(mask)
		target.drawMapMask(image, Point(0, 0), Rect(Point(0, 0), image->dimensions()), *mask);
	else
		target.draw(image, Point(0, 0));
}

void MapRendererObjects::renderCardRig(IMapRendererContext & context, Canvas & target, const MapCardView & view, const Card & card, const RiggedBody & body, double transparencyFactor, CanvasMeshBlend layer)
{
	const auto mask = layer == CanvasMeshBlend::OCCLUDER ? std::optional(MapMaskBlend::OCCLUDER) : std::nullopt;
	renderCardImage(context, target, view, card, layer == CanvasMeshBlend::RELIEF ? body.relief : body.image, transparencyFactor, false, mask);

	const auto transparency = static_cast<uint8_t>(std::round(255 * context.objectTransparency(card.object->id, card.tile) * transparencyFactor));
	// 部件按底图的坐标摆（整张底图就是区域），变换与底图相同
	const Rect area(Point(0, 0), body.image->dimensions());
	const uint32_t seed = card.object->id.getNum();
	if(transparency != 0 && body.rig->touches(area))
	{
		CanvasImageTransformGuard guard(target, cardTransform(view, card, body.image->dimensions()));
		body.rig->draw(target, area, body.rig->stepAt(context.objectClock(), seed), seed, transparency, layer);
	}
}

void MapRendererObjects::renderCardBanners(IMapRendererContext & context, Canvas & target, const MapCardView & view, const Card & card, CanvasMeshBlend layer)
{
	const auto & posts = getBannerPosts(card.object);
	const auto & body = getObjectImages(context, card.object)[LAYER_BODY];
	if(posts.empty() || !body)
		return;

	const auto transparency = static_cast<uint8_t>(std::round(255 * context.objectTransparency(card.object->id, card.tile)));
	CanvasImageTransformGuard guard(target, cardTransform(view, card, body->dimensions()));
	factionMarks.drawBanners(target, Rect(Point(0, 0), body->dimensions()), posts, card.object->getOwner(), context.objectClock(), card.object->id.getNum(), transparency, layer);
}

void MapRendererObjects::renderCardObject(IMapRendererContext & context, Canvas & target, const MapCardView & view, const Card & card, double transparencyFactor, std::optional<MapMaskBlend> mask)
{
	const auto & images = getObjectImages(context, card.object);

	if(const auto & body = getRiggedBody(card.object); body.rig && (!mask || *mask == MapMaskBlend::OCCLUDER) && target.canDrawMesh())
		renderCardRig(context, target, view, card, body, transparencyFactor, mask ? CanvasMeshBlend::OCCLUDER : CanvasMeshBlend::NORMAL);
	else
		renderCardImage(context, target, view, card, images[LAYER_BODY], transparencyFactor, images[LAYER_COLOR_OVERLAY] == nullptr && getBannerPosts(card.object).empty(), mask);

	for(auto layer : {LAYER_COLOR_OVERLAY, LAYER_FLAG, LAYER_OVERLAY})
		renderCardImage(context, target, view, card, images[layer], transparencyFactor, true, mask);
	if(const auto token = getHeroToken(card.object))
	{
		const float lift = factionMarks.heroTokenLift(context.objectClock(), card.object->id.getNum());
		renderCardImage(context, target, view, card, token, transparencyFactor, false, mask, lift);
		if(mask == MapMaskBlend::CUTOUT)
			renderCardImage(context, target, view, card, factionMarks.heroTokenRelief(), transparencyFactor, false, std::nullopt, lift);
	}
}

size_t MapRendererObjects::renderCards(IMapRendererContext & context, const MapCardView & view, const MapCardTargets & targets)
{
	const MapParallax & parallax = view.parallax;
	const Rect & tiles = view.tiles;
	const float native = static_cast<float>(MapViewModel::getNativeTileSize().x);

	// 1. 找物件。完全在迷雾里的图块（自己和四周都看不见）原版不画物件，这里也不从它找；
	//    可见性先按图块查一遍放进表里，四周八格从表里读
	const int gridWidth = tiles.w + 2;
	const int gridHeight = tiles.h + 2;
	std::vector<uint8_t> visible(static_cast<size_t>(gridWidth) * gridHeight, 0);
	for(int gy = 0; gy < gridHeight; ++gy)
	{
		for(int gx = 0; gx < gridWidth; ++gx)
		{
			const int3 tile(tiles.x - 1 + gx, tiles.y - 1 + gy, view.level);
			visible[gy * gridWidth + gx] = context.isInMap(tile) && context.isVisible(tile) ? 1 : 0;
		}
	}

	const Rect screen(Point(-view.viewSize.x / 4, -view.viewSize.y / 4), view.viewSize + view.viewSize / 2);
	std::vector<Card> cards;
	std::unordered_set<int32_t> seen;
	for(int y = tiles.top(); y < tiles.bottom(); ++y)
	{
		for(int x = tiles.left(); x < tiles.right(); ++x)
		{
			const int3 tile(x, y, view.level);
			if(!context.isInMap(tile))
				continue;

			bool seenFromHere = false;
			for(int dy = 0; dy < 3 && !seenFromHere; ++dy)
				for(int dx = 0; dx < 3 && !seenFromHere; ++dx)
					seenFromHere = visible[(y - tiles.y + dy) * gridWidth + (x - tiles.x + dx)] != 0;
			if(!seenFromHere)
				continue;

			for(const auto & objectID : context.getObjects(tile))
			{
				const CGObjectInstance * object = context.getObject(objectID);
				if(!object || !seen.insert(objectID.getNum()).second)
					continue;

				// 特殊地面、湖这类水面装饰物画在地面层（仍按图块缓存）
				if(MapObjectDrawOrder::isSpecialGround(object) || getEffectKind(object).waterSurface)
					continue;

				const auto & images = getObjectImages(context, object);
				const auto & rigged = getRiggedBody(object);
				std::shared_ptr<IImage> body = rigged.rig && rigged.image ? rigged.image : images[LAYER_BODY];
				if(!body)
					body = images[LAYER_SHADOW];
				if(!body)
					continue;

				Card card;
				card.object = object;
				card.tile = tile;
				// 同 renderImage：图的右下角落在 本格 + 偏移 的右下角（偏移对每一格算出来的右下角都一样，移动中的英雄是插值后的位置）
				card.bodyCorner = Point(tile.x, tile.y) * MapViewModel::getNativeTileSize() + context.objectImageOffset(objectID, tile) + MapViewModel::getNativeTileSize();
				const Point size = body->dimensions();
				card.sortRow = static_cast<float>(card.bodyCorner.y) / native;
				const Rect content = body->contentRect();
				const int bottom = content.w > 0 && content.h > 0 ? card.bodyCorner.y - size.y + content.bottom() : card.bodyCorner.y;
				card.footY = static_cast<float>(bottom) / native;
				card.centerX = (static_cast<float>(card.bodyCorner.x) - static_cast<float>(size.x) * 0.5f) / native;
				card.centerY = (static_cast<float>(card.bodyCorner.y) - static_cast<float>(size.y) * 0.5f) / native;
				card.flat = object->appearance && object->appearance->printPriority > 0;
				card.sway = isSwaying(object);
				card.scale = parallax.scaleAt(card.flat ? card.centerY : card.footY);

				// 屏幕上的外接矩形：看不见的不画，当前英雄有没有被盖住也按它判断
				const CanvasImageTransform transform = cardTransform(view, card, size);
				float left = 1e9f;
				float right = -1e9f;
				float top = 1e9f;
				float lowest = -1e9f;
				for(int cx : {0, size.x})
				{
					for(int cy : {0, size.y})
					{
						const float px = transform.xx * static_cast<float>(cx) + transform.xy * static_cast<float>(cy) + transform.x0;
						const float py = transform.yx * static_cast<float>(cx) + transform.yy * static_cast<float>(cy) + transform.y0;
						left = std::min(left, px);
						right = std::max(right, px);
						top = std::min(top, py);
						lowest = std::max(lowest, py);
					}
				}
				card.screen = Rect(static_cast<int>(std::floor(left)), static_cast<int>(std::floor(top)),
					static_cast<int>(std::ceil(right - left)) + 1, static_cast<int>(std::ceil(lowest - top)) + 1);
				if(!card.screen.intersectionTest(screen))
					continue;

				cards.push_back(card);
			}
		}
	}

	// 2. 前后：贴地的最先；其余按本体下沿所在的行由远到近，同一行里英雄、船在后（画在上面），再按载入顺序；print priority 为负的总在最上
	const auto group = [](const Card & card)
	{
		if(card.flat)
			return 0;
		return card.object->appearance && card.object->appearance->printPriority < 0 ? 2 : 1;
	};
	std::ranges::stable_sort(cards, [&](const Card & a, const Card & b)
	{
		return std::make_tuple(group(a), a.sortRow, MapObjectDrawOrder::usesFixedDrawSlot(a.object) ? 1 : 0, a.object->id.getNum())
			< std::make_tuple(group(b), b.sortRow, MapObjectDrawOrder::usesFixedDrawSlot(b.object) ? 1 : 0, b.object->id.getNum());
	});

	// 3. 物件层：贴地物件本体 → 所有阴影（同 H3：阴影在第 0 层之上、其余本体之下，不会压暗别的物件）→ 其余本体。
	//    摇摆物件的本体另画在摇摆层（下面第 4 步）；两层分开画完，不来回切换渲染目标（每切一次 GPU 要新开一个渲染通道）
	const auto swayTarget = [&](const Card & card) { return card.sway && targets.sway; };
	for(const Card & card : cards)
	{
		if(!card.flat)
			continue;
		if(!swayTarget(card))
			renderCardObject(context, *targets.objects, view, card);
		renderCardBanners(context, *targets.objects, view, card);
	}

	for(const Card & card : cards)
		renderCardImage(context, *targets.objects, view, card, getObjectImages(context, card.object)[LAYER_SHADOW], 1.0, false);

	std::optional<size_t> activeHero;
	bool activeHeroCovered = false;
	for(size_t i = 0; i < cards.size(); ++i)
	{
		const Card & card = cards[i];
		if(card.flat)
			continue;

		if(!swayTarget(card))
			renderCardObject(context, *targets.objects, view, card);
		renderCardBanners(context, *targets.objects, view, card);

		if(context.isActiveHero(card.object))
			activeHero = i;
		else if(activeHero && card.screen.intersectionTest(cards[*activeHero].screen))
			activeHeroCovered = true;
	}

	// 同 renderTile()：当前英雄被盖住（包括被摇摆物件盖住）时在物件层最上面再画一遍半透明的他
	if(activeHeroCovered)
		renderCardObject(context, *targets.objects, view, cards[*activeHero], activeHeroTransparency);

	// 摇摆层：同样贴地的先画
	if(targets.sway)
	{
		for(const Card & card : cards)
			if(card.flat && card.sway)
				renderCardObject(context, *targets.sway, view, card);
		for(const Card & card : cards)
			if(!card.flat && card.sway)
				renderCardObject(context, *targets.sway, view, card);
	}

	// 4. 起伏层：顺序同物件层，有起伏图的画起伏图，其余画清零剪影（见 renderRelief）
	if(targets.relief)
	{
		for(const Card & card : cards)
		{
			if(const auto & body = getRiggedBody(card.object); body.relief && targets.relief->canDrawMesh())
				renderCardRig(context, *targets.relief, view, card, body, 1.0, CanvasMeshBlend::RELIEF);
			else if(getEffectKind(card.object).relief)
				renderCardImage(context, *targets.relief, view, card, getReliefAnimation(card.object)->getImage(0, 0), 1.0, false);
			else
				renderCardObject(context, *targets.relief, view, card, 1.0, MapMaskBlend::CUTOUT);
			renderCardBanners(context, *targets.relief, view, card, CanvasMeshBlend::RELIEF);
		}
		if(activeHeroCovered)
			renderCardObject(context, *targets.relief, view, cards[*activeHero], activeHeroTransparency, MapMaskBlend::CUTOUT);
	}

	// 5. 风场遮罩：摇摆物件画参数图，别的物件只在可能和摇摆物件叠在一起时画遮挡剪影（见 renderWindMask）
	if(targets.windMask)
	{
		std::vector<Rect> swaying;
		const int reach = static_cast<int>(std::ceil(view.tileSize));
		for(const Card & card : cards)
			if(card.sway)
				swaying.push_back(Rect(card.screen.topLeft() - Point(reach, reach), card.screen.dimensions() + Point(reach, reach) * 2));

		if(!swaying.empty())
		{
			for(const Card & card : cards)
			{
				if(card.sway)
				{
					if(const auto parameters = getWindMaskAnimation(card.object))
						renderCardImage(context, *targets.windMask, view, card, parameters->getImage(0, 0), 1.0, false, MapMaskBlend::SWAY_PARAMETERS);
				}
				else if(std::ranges::any_of(swaying, [&](const Rect & area) { return area.intersectionTest(card.screen); }))
					renderCardObject(context, *targets.windMask, view, card, 1.0, MapMaskBlend::OCCLUDER);
				else
					continue;
				renderCardBanners(context, *targets.windMask, view, card, CanvasMeshBlend::OCCLUDER);
			}
			if(activeHeroCovered)
				renderCardObject(context, *targets.windMask, view, cards[*activeHero], activeHeroTransparency, MapMaskBlend::OCCLUDER);
		}
	}
	return cards.size();
}

size_t MapRendererObjects::prefetchObjects(IMapRendererContext & context, const Rect & area, const Rect & skip, int level, int outputScale, bool meshDetailed, size_t maxObjects)
{
	// 近的先：按到 skip 那片的格数排
	std::vector<std::pair<int, int3>> tiles;
	for(int y = area.top(); y < area.bottom(); ++y)
	{
		for(int x = area.left(); x < area.right(); ++x)
		{
			if(x >= skip.left() && x < skip.right() && y >= skip.top() && y < skip.bottom())
				continue;
			const int3 tile(x, y, level);
			if(!context.isInMap(tile) || !context.isVisible(tile))
				continue;
			const int dx = x < skip.left() ? skip.left() - x : (x >= skip.right() ? x - skip.right() + 1 : 0);
			const int dy = y < skip.top() ? skip.top() - y : (y >= skip.bottom() ? y - skip.bottom() + 1 : 0);
			tiles.emplace_back(std::max(dx, dy), tile);
		}
	}
	std::ranges::stable_sort(tiles, [](const auto & a, const auto & b) { return a.first < b.first; });

	const uint32_t frame = ICacheableAsset::currentFrame.load(std::memory_order_relaxed);
	std::vector<ImageLocator> locators;
	size_t objects = 0;

	const auto addFrames = [&](const std::shared_ptr<CAnimation> & animation, size_t group, bool firstFrameOnly)
	{
		if(!animation)
			return;
		const size_t frames = animation->size(group);
		// 逐帧动画一轮里都要画到，最多先读 12 帧
		const size_t count = firstFrameOnly ? std::min<size_t>(frames, 1) : std::min<size_t>(frames, 12);
		for(size_t i = 0; i < count; ++i)
			locators.push_back(animation->getImageLocator(i, group));
	};

	for(const auto & [distance, tile] : tiles)
	{
		for(const auto & objectID : context.getObjects(tile))
		{
			const CGObjectInstance * object = context.getObject(objectID);
			// 英雄、船少，帧又多、随朝向换组，不预读
			if(!object || object->ID == Obj::HERO || object->ID == Obj::BOAT)
				continue;

			auto [it, inserted] = prefetchedObjects.try_emplace(objectID.getNum(), frame);
			if(!inserted)
			{
				if(frame - it->second < 300)
					continue;
				it->second = frame;
			}

			// 骨架只在已经读过时才看（第一次读骨架要在这里读本体图，不划算）
			const auto rigged = riggedBodies.find(spriteName(object));
			const bool rig = rigged != riggedBodies.end() && rigged->second.rig;
			const bool firstFrame = isFrozenBySway(object) || rig;
			const size_t group = context.objectGroupIndex(objectID);

			const bool relief = layeredEffects && objectIsSplitIntoLayers(object) && getEffectKind(object).relief;
			const auto reliefAnimation = relief ? getReliefAnimation(object) : nullptr;
			if(reliefAnimation)
			{
				addFrames(reliefAnimation, 0, true);
				if(reliefAnimation->size(1) > 0)
					addFrames(reliefAnimation, 1, true);
			}
			if(!reliefAnimation || reliefAnimation->size(1) == 0)
				addFrames(getShadowAnimation(object), group, firstFrame);
			addFrames(getBodyAnimation(object), group, firstFrame);
			addFrames(getColorOverlayAnimation(object), group, false);
			if(isSwaying(object))
				addFrames(getWindMaskAnimation(object), 0, true);

			if(rig)
			{
				Canvas::prefetchMeshTexture(rigged->second.rig->atlasPath(), false, meshDetailed);
				Canvas::prefetchMeshTexture(rigged->second.rig->atlasPath(), true, false);
			}

			if(++objects >= maxObjects)
				break;
		}
		if(objects >= maxObjects)
			break;
	}

	ENGINE->renderHandler().prefetchImages(locators, outputScale);
	return objects;
}

std::shared_ptr<CAnimation> MapRendererObjects::getWaterMaskAnimation(const CGObjectInstance * obj)
{
	return findCompanionAnimation(waterMaskAnimations, obj, "_MASK");
}

std::shared_ptr<CAnimation> MapRendererObjects::getWindMaskAnimation(const CGObjectInstance * obj)
{
	return findCompanionAnimation(windMaskAnimations, obj, "_WIND");
}

std::shared_ptr<CAnimation> MapRendererObjects::getReliefAnimation(const CGObjectInstance * obj)
{
	return findCompanionAnimation(reliefAnimations, obj, "_RELIEF");
}

void MapRendererObjects::setLayeredEffects(bool enabled)
{
	layeredEffects = enabled;
}

const MapRendererObjects::ObjectEffectKind & MapRendererObjects::getEffectKind(const CGObjectInstance * obj)
{
	static const ObjectEffectKind none;
	if(!obj)
		return none;

	auto it = effectKindCache.find(obj->id.getNum());
	if(it != effectKindCache.end())
		return it->second;

	ObjectEffectKind kind;
	kind.waterSurface = getWaterMaskAnimation(obj) != nullptr;
	kind.windParameters = getWindMaskAnimation(obj) != nullptr;
	kind.relief = getReliefAnimation(obj) != nullptr;
	return effectKindCache.emplace(obj->id.getNum(), kind).first->second;
}

bool MapRendererObjects::isSwaying(const CGObjectInstance * obj)
{
	if(!layeredEffects)
		return false;

	const auto & kind = getEffectKind(obj);
	return kind.windParameters && !kind.waterSurface;
}

bool MapRendererObjects::isFrozenBySway(const CGObjectInstance * obj)
{
	if(!isSwaying(obj))
		return false;

	const std::string name = spriteName(obj);
	auto it = swayPlaysFrames.find(name);
	if(it == swayPlaysFrames.end())
	{
		// 动画加载器只读它认识的键，"playFrames" 由这里另外读
		const JsonNode config(JsonPath::builtin("SPRITES/" + name + "_WIND"));
		it = swayPlaysFrames.emplace(name, config["playFrames"].Bool()).first;
	}
	return !it->second;
}

bool MapRendererObjects::isSelected(const CGObjectInstance * obj, MapObjectSelection selection)
{
	switch(selection)
	{
		case MapObjectSelection::ALL:
			return true;
		case MapObjectSelection::WATER_SURFACES:
			return getEffectKind(obj).waterSurface;
		case MapObjectSelection::SWAYING:
			return isSwaying(obj);
		case MapObjectSelection::OTHERS:
			return !getEffectKind(obj).waterSurface && !isSwaying(obj);
	}
	return true;
}

bool MapRendererObjects::isShadowSelected(const CGObjectInstance * obj, MapObjectSelection selection)
{
	switch(selection)
	{
		case MapObjectSelection::ALL:
			return true;
		case MapObjectSelection::WATER_SURFACES:
			return getEffectKind(obj).waterSurface;
		case MapObjectSelection::SWAYING:
			return false;
		case MapObjectSelection::OTHERS:
			return !getEffectKind(obj).waterSurface;
	}
	return true;
}

void MapRendererObjects::renderWaterMasks(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	for(const auto & objectID : context.getObjects(coordinates))
	{
		const auto * object = context.getObject(objectID);
		const auto mask = getWaterMaskAnimation(object);

		// 湖的形状不变，遮罩只有一帧；位置、透明度与本体相同
		if(mask)
			renderImage(context, target, coordinates, object, mask->getImage(0, 0), 1.0, false);
	}
}

bool MapRendererObjects::hasWaterSurface(IMapRendererContext & context, const int3 & coordinates)
{
	for(const auto & objectID : context.getObjects(coordinates))
		if(getEffectKind(context.getObject(objectID)).waterSurface)
			return true;
	return false;
}

bool MapRendererObjects::hasSwayingObject(IMapRendererContext & context, const int3 & coordinates)
{
	for(const auto & objectID : context.getObjects(coordinates))
		if(isSwaying(context.getObject(objectID)))
			return true;
	return false;
}

const MapVegetation & MapRendererObjects::getVegetation(const CGObjectInstance * obj)
{
	static const MapVegetation none;
	if(!getEffectKind(obj).windParameters)
		return none;

	const std::string name = spriteName(obj);
	auto it = vegetationConfigs.find(name);
	if(it != vegetationConfigs.end())
		return it->second;

	// 动画加载器只读它认识的键，"vegetation" 由这里另外读
	const JsonNode config(JsonPath::builtin("SPRITES/" + name + "_WIND"));
	const JsonNode & entry = config["vegetation"];

	MapVegetation vegetation;
	vegetation.leaves = static_cast<float>(entry["leaves"].Float());
	vegetation.petals = static_cast<float>(entry["petals"].Float());
	vegetation.birds = static_cast<float>(entry["birds"].Float());
	return vegetationConfigs.emplace(name, vegetation).first->second;
}

MapVegetation MapRendererObjects::vegetationAt(IMapRendererContext & context, const int3 & coordinates)
{
	MapVegetation result;
	for(const auto & objectID : context.getObjects(coordinates))
	{
		const MapVegetation & vegetation = getVegetation(context.getObject(objectID));
		result.leaves = std::max(result.leaves, vegetation.leaves);
		result.petals = std::max(result.petals, vegetation.petals);
		result.birds = std::max(result.birds, vegetation.birds);
	}
	return result;
}

MapAtmosphere MapRendererObjects::atmosphereAt(IMapRendererContext & context, const int3 & coordinates)
{
	MapAtmosphere result;
	for(const auto & objectID : context.getObjects(coordinates))
	{
		const CGObjectInstance * object = context.getObject(objectID);
		if(!getEffectKind(object).relief)
			continue;

		const std::string name = spriteName(object);
		auto it = atmosphereConfigs.find(name);
		if(it == atmosphereConfigs.end())
		{
			// 动画加载器只读它认识的键，"atmosphere" 由这里另外读
			const JsonNode config(JsonPath::builtin("SPRITES/" + name + "_RELIEF"));
			const JsonNode & entry = config["atmosphere"];

			MapAtmosphere atmosphere;
			atmosphere.mist = static_cast<float>(entry["mist"].Float());
			atmosphere.cloud = static_cast<float>(entry["cloud"].Float());
			it = atmosphereConfigs.emplace(name, atmosphere).first;
		}
		result.mist = std::max(result.mist, it->second.mist);
		result.cloud = std::max(result.cloud, it->second.cloud);
	}
	return result;
}

void MapRendererObjects::renderGroundCutouts(IMapRendererContext & context, Canvas & target, const int3 & coordinates, bool specialGround)
{
	for(const auto & objectID : context.getObjects(coordinates))
	{
		const CGObjectInstance * object = context.getObject(objectID);
		if(!object)
			continue;
		if(specialGround && MapObjectDrawOrder::isSpecialGround(object))
			renderObject(context, target, coordinates, object, 1.0, MapMaskBlend::SPECIAL_GROUND);
		else if(!specialGround && !MapObjectDrawOrder::isSpecialGround(object) && getEffectKind(object).waterSurface)
			renderObject(context, target, coordinates, object, 1.0, MapMaskBlend::CUTOUT);
	}
}

void MapRendererObjects::renderRelief(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	const CGObjectInstance * activeHero = nullptr;
	bool activeHeroCovered = false;

	// 顺序与 renderTile() 相同：起伏层每个像素记下的是最上面那件物件的法线和高度
	MapObjectDrawOrder::drawTile(context.getObjects(coordinates), coordinates,
		[&](ObjectInstanceID objectID)
		{
			return context.getObject(objectID);
		},
		[&](const CGObjectInstance * object)
		{
			return context.objectImageOffset(object->id, coordinates);
		},
		[&](const CGObjectInstance *)
		{
			// 阴影贴地，不是物件表面
		},
		[&](const CGObjectInstance * object)
		{
			// 水面装饰物画在地面层，是平的
			if(getEffectKind(object).waterSurface)
				return;

			if(context.isActiveHero(object))
				activeHero = object;
			else if(activeHero)
				activeHeroCovered = true;

			// 起伏图与本体第 0 帧对齐（摇摆物件按静止时的样子），位置、淡入淡出的透明度与本体相同；活动部件按此刻的形状
			if(const auto & body = getRiggedBody(object); body.relief && target.canDrawMesh())
				renderRiggedBody(context, target, coordinates, object, body, 1.0, CanvasMeshBlend::RELIEF);
			else if(getEffectKind(object).relief)
				renderImage(context, target, coordinates, object, getReliefAnimation(object)->getImage(0, 0), 1.0, false);
			else
				renderObject(context, target, coordinates, object, 1.0, MapMaskBlend::CUTOUT);
			renderBanners(context, target, coordinates, object, CanvasMeshBlend::RELIEF);
		});

	// 与 renderTile() 一样，当前英雄被盖住时在最上面再画一遍半透明的他
	if(activeHeroCovered)
		renderObject(context, target, coordinates, activeHero, activeHeroTransparency, MapMaskBlend::CUTOUT);
}

void MapRendererObjects::renderWindMask(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	// 没有摇摆物件的图块，着色器用不到这里的遮挡关系（树冠最多摆出几个像素，落不到别的图块的物件上）
	if(!hasSwayingObject(context, coordinates))
		return;

	const CGObjectInstance * activeHero = nullptr;
	bool activeHeroCovered = false;

	// 顺序与 renderTile() 完全相同，遮罩的 A 通道才能如实记下每个像素最上面是不是摇摆物件
	MapObjectDrawOrder::drawTile(context.getObjects(coordinates), coordinates,
		[&](ObjectInstanceID objectID)
		{
			return context.getObject(objectID);
		},
		[&](const CGObjectInstance * object)
		{
			return context.objectImageOffset(object->id, coordinates);
		},
		[&](const CGObjectInstance *)
		{
			// 阴影贴地，总在所有物件本体之下，不遮挡任何东西
		},
		[&](const CGObjectInstance * object)
		{
			// 水面装饰物画在地面层，在所有物件之下
			if(getEffectKind(object).waterSurface)
				return;

			if(context.isActiveHero(object))
				activeHero = object;
			else if(activeHero)
				activeHeroCovered = true;

			if(isSwaying(object))
			{
				// 参数图与本体第 0 帧对齐，位置、淡入淡出的透明度与本体相同
				const auto parameters = getWindMaskAnimation(object);
				renderImage(context, target, coordinates, object, parameters->getImage(0, 0), 1.0, false, MapMaskBlend::SWAY_PARAMETERS);
			}
			else
				renderObject(context, target, coordinates, object, 1.0, MapMaskBlend::OCCLUDER);
			renderBanners(context, target, coordinates, object, CanvasMeshBlend::OCCLUDER);
		});

	// 与 renderTile() 一样，当前英雄被盖住时在最上面再画一遍半透明的他
	if(activeHeroCovered)
		renderObject(context, target, coordinates, activeHero, activeHeroTransparency, MapMaskBlend::OCCLUDER);
}

void MapRendererObjects::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates, MapObjectSelection selection)
{
	const CGObjectInstance * activeHero = nullptr;
	bool activeHeroCovered = false;

	MapObjectDrawOrder::drawTile(context.getObjects(coordinates), coordinates,
		[&](ObjectInstanceID objectID)
		{
			const auto * objectInstance = context.getObject(objectID);

			assert(objectInstance);
			if(!objectInstance)
				logGlobal->error("Stray map object that isn't fading");

			return objectInstance;
		},
		[&](const CGObjectInstance * object)
		{
			return context.objectImageOffset(object->id, coordinates);
		},
		[&](const CGObjectInstance * object)
		{
			if(isShadowSelected(object, selection))
				renderShadow(context, target, coordinates, object);
		},
		[&](const CGObjectInstance * object)
		{
			const bool selected = isSelected(object, selection);

			// 摇摆物件不画在静止物件层，但它盖住当前英雄时，英雄的半透明复本仍要画在这一层
			if(context.isActiveHero(object))
			{
				if(selected)
					activeHero = object;
			}
			else if(activeHero && (selected || (selection == MapObjectSelection::OTHERS && isSwaying(object))))
				activeHeroCovered = true;

			if(selected)
				renderObject(context, target, coordinates, object);
			// 建筑本体在摇摆层时，幡仍画在这一层
			if(selected ? selection != MapObjectSelection::SWAYING : selection == MapObjectSelection::OTHERS && isSwaying(object))
				renderBanners(context, target, coordinates, object);
		});

	// Like H3, draw the active hero a second time on top of the objects that cover him,
	// so he stays visible behind obstacles - e.g. a town, or anything he flies over
	if(activeHeroCovered)
		renderObject(context, target, coordinates, activeHero, activeHeroTransparency);
}

void MapRendererObjects::prepareFrame()
{
	checksumInfoCache.clear();
	renderImageCache.clear();
	effectKindCache.clear();
	continueHeroPreload();
}

void MapRendererObjects::preloadHeroAnimations(const CGObjectInstance * hero)
{
	// 英雄的站立、行走（含引擎镜像出的西边三个方向）和旗帜动画，第一次画这个英雄时整套排进预载（2026-11-22）。
	// 动画帧原本用到才读：一个方向第一次迈步时要现场读 PNG、放大、生成投影，修仙步行英雄每方向 16 帧、
	// 外加同样帧数的背旗，用户实机走路时帧率比原版骑马英雄多掉约 20%（走过一次的方向就不掉）。
	// 按动画文件记下已预载的，原版 AH*、AF* 也一样处理（它们帧少，读一次的开销可以忽略）。
	// 2026-11-30 起不在这一帧里读完：进图第一帧要给每位英雄读几百张图，载入画面因此多停约 0.3 秒；
	// 这一帧画到的帧照旧用到就读，其余的由之后每次更新限时读一些（continueHeroPreload），玩家点下第一步前早已读完
	for(const auto & animation : {getBodyAnimation(hero), getFlagAnimation(hero)})
	{
		if(!animation || !preloadedHeroAnimations.insert(animation.get()).second)
			continue;
		for(size_t group = 0; group <= 15; ++group)
			for(size_t frame = 0; frame < animation->size(group); ++frame)
				heroPreloadQueue.push_back({animation, group, frame});
	}
}

void MapRendererObjects::continueHeroPreload()
{
	// 每次更新最多花这么久读排着的帧：读一帧（含生成投影）约半毫秒，几百帧一两秒内读完，帧率只在这一两秒里略降
	constexpr auto budget = std::chrono::milliseconds(4);
	const auto start = std::chrono::steady_clock::now();
	while(!heroPreloadQueue.empty() && std::chrono::steady_clock::now() - start < budget)
	{
		const PendingHeroFrame pending = heroPreloadQueue.front();
		heroPreloadQueue.pop_front();
		pending.animation->getImage(pending.frame, pending.group, false);
	}
}

const MapRendererObjects::ObjectImages & MapRendererObjects::getObjectImages(IMapRendererContext & context, const CGObjectInstance * object)
{
	auto it = renderImageCache.find(object->id.getNum());
	if(it != renderImageCache.end())
		return it->second;

	// Which image each layer resolves to is fixed for the whole pass: the animation clock
	// does not advance inside one, and no object can change while it runs under the lock.
	ObjectImages objectImages;
	if(object->ID == Obj::HERO)
		preloadHeroAnimations(object);
	// 开启风场时摇摆物件停在第 0 帧（风场参数图与它对齐），摇摆全交给着色器；
	// 声明了 playFrames 的照常放逐帧（水、灯、烟在帧里动，树、幡各帧不变、由着色器摇）
	// 有活动部件的建筑，本体图只用来画遮罩层，取部件静止时的那张
	const bool firstFrame = isFrozenBySway(object) || getRiggedBody(object).rig;
	// 分层时有起伏图的物件只画接触阴影（起伏图第 1 组），朝某一方向的长投影由着色器按起伏层统一算，
	// 否则原来朝左的阴影会和随时段转动的长投影叠成两道
	const auto relief = layeredEffects && objectIsSplitIntoLayers(object) && getEffectKind(object).relief ? getReliefAnimation(object) : nullptr;
	if(relief && relief->size(1) > 0)
		objectImages[LAYER_SHADOW] = relief->getImage(0, 1);
	else
		objectImages[LAYER_SHADOW] = getImageToRender(context, object, getShadowAnimation(object), firstFrame);
	objectImages[LAYER_BODY] = getImageToRender(context, object, getBodyAnimation(object), firstFrame);
	objectImages[LAYER_COLOR_OVERLAY] = getImageToRender(context, object, getColorOverlayAnimation(object));
	objectImages[LAYER_FLAG] = getImageToRender(context, object, getFlagAnimation(object));
	objectImages[LAYER_OVERLAY] = getImageToRender(context, object, getOverlayAnimation(object));

	// one image stands in for all of them, e.g. wandering monster in a fight - draw it once
	for(auto layer : {LAYER_SHADOW, LAYER_COLOR_OVERLAY})
        if(objectImages[layer] == objectImages[LAYER_BODY])
            objectImages[layer] = nullptr;

	return renderImageCache.emplace(object->id.getNum(), std::move(objectImages)).first->second;
}

const MapRendererObjects::ObjectChecksumInfo & MapRendererObjects::getChecksumInfo(IMapRendererContext & context, const CGObjectInstance * object, size_t groupIndex)
{
	const uint64_t key = (static_cast<uint64_t>(object->id.getNum()) << 32) | groupIndex;

	auto it = checksumInfoCache.find(key);
	if(it != checksumInfoCache.end())
		return it->second;

	ObjectChecksumInfo info;

	// The image index depends on the animation clock, which does not advance during a
	// single pass, so the image - and therefore its size - is fixed for the whole pass.
	// 开启风场时摇摆物件定格在第 0 帧（声明了 playFrames 的除外），动画时钟走动不会让它所在的图块重画
	const auto & base = getBodyAnimation(object);
	if(base && base->size(groupIndex) > 1 && !isFrozenBySway(object) && !getRiggedBody(object).rig)
	{
		const auto & image = base->getImage(context.objectImageIndex(object->id, base->size(groupIndex)), groupIndex);
		if(image)
		{
			info.baseAnimated = true;
			info.baseDimensions = image->dimensions();
		}
	}

	const auto & flag = getFlagAnimation(object);
	if(flag && flag->size(groupIndex) > 1)
	{
		const auto & image = flag->getImage(context.objectImageIndex(object->id, flag->size(groupIndex)), groupIndex);
		if(image)
		{
			info.flagAnimated = true;
			info.flagDimensions = image->dimensions();
		}
	}

	return checksumInfoCache.emplace(key, info).first->second;
}

uint8_t MapRendererObjects::checksum(IMapRendererContext & context, const int3 & coordinates)
{
	// objects covering one tile no longer advance their animation at the same moment, so
	// every animated one has to feed the checksum instead of just the first
	uint8_t result = 0xff-1;

	for(const auto & objectID : context.getObjects(coordinates))
	{
		const auto * objectInstance = context.getObject(objectID);

		assert(objectInstance);
		if(!objectInstance)
		{
			logGlobal->error("Stray map object that isn't fading");
			continue;
		}

		const size_t groupIndex = context.objectGroupIndex(objectInstance->id);
		const Point offsetPixels = context.objectImageOffset(objectInstance->id, coordinates);
		const auto & info = getChecksumInfo(context, objectInstance, groupIndex);

		const bool baseVisible = info.baseAnimated && offsetPixels.x < info.baseDimensions.x && offsetPixels.y < info.baseDimensions.y;
		const bool flagVisible = info.flagAnimated && offsetPixels.x < info.flagDimensions.x && offsetPixels.y < info.flagDimensions.y;

		// odd multiplier, so a frame advancing by one always changes the result
		if(baseVisible || flagVisible)
			result = result * 31 + context.objectImageIndex(objectID, 250);

		// 令牌和船身都只有一帧，动画时钟带不动重画；修士转向、上下船时要让图块重画
		if(getHeroToken(objectInstance))
			result = result * 31 + 1 + groupIndex;
	}
	return result;
}

uint8_t MapRendererObjects::rigChecksum(IMapRendererContext & context, const int3 & coordinates)
{
	uint8_t result = 0;
	for(const auto & objectID : context.getObjects(coordinates))
	{
		const auto * object = context.getObject(objectID);
		if(const auto & posts = getBannerPosts(object); !posts.empty())
		{
			if(const auto & image = getObjectImages(context, object)[LAYER_BODY])
				result = result * 31 + factionMarks.bannerState(tileArea(context, coordinates, object, image->dimensions()), posts, object->getOwner(), context.objectClock(), objectID.getNum()) % 251;
		}

		const auto & body = getRiggedBody(object);
		if(!body.rig)
			continue;

		if(body.rig->touches(tileArea(context, coordinates, object, body.image->dimensions())))
			result = result * 31 + 1 + body.rig->stepAt(context.objectClock(), objectID.getNum()) % 251;
	}
	return result;
}

MapRendererOverlay::MapRendererOverlay()
	: imageGrid(ENGINE->renderHandler().loadImage(ImagePath::builtin("debug/grid"), EImageBlitMode::COLORKEY))
	, imageBlocked(ENGINE->renderHandler().loadImage(ImagePath::builtin("debug/blocked"), EImageBlitMode::COLORKEY))
	, imageVisitable(ENGINE->renderHandler().loadImage(ImagePath::builtin("debug/visitable"), EImageBlitMode::COLORKEY))
	, imageSpellRange(ENGINE->renderHandler().loadImage(ImagePath::builtin("debug/spellRange"), EImageBlitMode::COLORKEY))
	, imageEvent(ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("AVZevnt0"), EImageBlitMode::COLORKEY)->getImage(0))
	, imageGrail(ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("AVZgrail"), EImageBlitMode::COLORKEY)->getImage(0))
	, grailPos(GAME->server().client->gameState().getMap().grailPos)
{
}

void MapRendererOverlay::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	if(context.showGrid())
		target.draw(imageGrid, Point(0,0));

	if(GAME->interface()->cb->getStartInfo()->extraOptionsInfo.cheatsAllowed && (context.showVisitable() || context.showBlocked() || context.showInvisible()))
	{
		bool blocking = false;
		bool visitable = false;

		for(const auto & objectID : context.getObjects(coordinates))
		{
			const auto * object = context.getObject(objectID);

			if(object->ID == Obj::EVENT && context.showInvisible())
				target.draw(imageEvent, Point(0,0));
			
			if(grailPos == coordinates && context.showInvisible())
				target.draw(imageGrail, Point(0,0));

			if(context.objectTransparency(objectID, coordinates) > 0 && !context.isActiveHero(object))
			{
				visitable |= object->visitableAt(coordinates);
				blocking |= object->blockingAt(coordinates);
			}
		}

		if (context.showBlocked() && blocking)
			target.draw(imageBlocked, Point(0,0));
		if (context.showVisitable() && visitable)
			target.draw(imageVisitable, Point(0,0));
	}

	if (context.showSpellRange(coordinates))
		target.draw(imageSpellRange, Point(0,0));
}

uint8_t MapRendererOverlay::checksum(IMapRendererContext & context, const int3 & coordinates)
{
	uint8_t result = 0;

	if (context.showVisitable())
		result += 1;

	if (context.showBlocked())
		result += 2;

	if (context.showGrid())
		result += 4;

	if (context.showSpellRange(coordinates))
		result += 8;

	if (context.showInvisible())
		result += 16;

	return result;
}

/// 交剑记号的编号接在 ADAG 的 50 帧后面
static constexpr size_t battleMarkOffset = 50;

/// 模组整套路线图标的编号再往后排：今天走得到、走不到各一套，每套 64 种进出方向加 1 张落脚处。
/// 最大编号 64 + 65 × 2 - 1 = 193，checksum() 只留低 8 位，不能超过 254
static constexpr size_t pathStrokeOffset = 64;
static constexpr size_t pathStrokeGoal = 64;
static constexpr size_t pathStrokeSetSize = 65;

MapRendererPath::MapRendererPath()
	: pathNodes(ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("ADAG"), EImageBlitMode::SIMPLE))
{
	const AnimationPath marks = AnimationPath::builtin("SPRITES/cultmap/path-battle");
	if(CResourceHandler::get()->existsResource(marks.toType<EResType::JSON>()))
		battleMarks = ENGINE->renderHandler().loadAnimation(marks, EImageBlitMode::SIMPLE);

	const AnimationPath strokes = AnimationPath::builtin("SPRITES/cultmap/path");
	if(CResourceHandler::get()->existsResource(strokes.toType<EResType::JSON>()))
		pathStrokes = ENGINE->renderHandler().loadAnimation(strokes, EImageBlitMode::SIMPLE);
}

size_t MapRendererPath::selectImageReachability(bool reachableToday, size_t imageIndex)
{
	const static size_t unreachableTodayOffset = 25;

	if(!reachableToday)
		return unreachableTodayOffset + imageIndex;

	return imageIndex;
}

size_t MapRendererPath::selectImageCross(bool reachableToday, const int3 & curr)
{
	if(pathStrokes)
		return pathStrokeOffset + (reachableToday ? 0 : pathStrokeSetSize) + pathStrokeGoal;

	return selectImageReachability(reachableToday, 0);
}

size_t MapRendererPath::selectImageArrow(bool reachableToday, const int3 & curr, const int3 & prev, const int3 & next)
{
	// Vector directions
	//  0   1   2
	//      |
	//  3 - 4 - 5
	//      |
	//  6   7   8
	//For example:
	//  |
	//  +->
	// is (directionToArrowIndex[7][5])
	//
	const static size_t directionToArrowIndex[9][9] = {
		{16, 17, 18, 7,  0, 19, 6,  5,  12},
		{8,  9,  18, 7,  0, 19, 6,  13, 20},
		{8,  1,  10, 7,  0, 19, 14, 21, 20},
		{24, 17, 18, 15, 0, 11, 6,  5,  4 },
		{0,  0,  0,  0,  0, 0,  0,  0,  0 },
		{8,  1,  2,  15, 0, 11, 22, 21, 20},
		{24, 17, 10, 23, 0, 3,  14, 5,  4 },
		{24, 9,  2,  23, 0, 3,  22, 13, 4 },
		{16, 1,  2,  23, 0, 3,  22, 21, 12}
	};

	size_t enterDirection = (curr.x - next.x + 1) + 3 * (curr.y - next.y + 1);
	size_t leaveDirection = (prev.x - curr.x + 1) + 3 * (prev.y - curr.y + 1);

	// 上下地层之类原地不动的一步没有方向（编号 4），按落脚处画
	if(pathStrokes && (enterDirection == 4 || leaveDirection == 4))
		return selectImageCross(reachableToday, curr);

	if(pathStrokes)
	{
		// 3×3 编号去掉中间那格，压成 0～7
		const auto compact = [](size_t direction) { return direction > 4 ? direction - 1 : direction; };
		return pathStrokeOffset + (reachableToday ? 0 : pathStrokeSetSize) + compact(enterDirection) * 8 + compact(leaveDirection);
	}

	size_t imageIndex = directionToArrowIndex[enterDirection][leaveDirection];

	return selectImageReachability(reachableToday, imageIndex);
}

void MapRendererPath::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	size_t imageID = selectImage(context, coordinates);

	if(!settings["adventure"]["showMovePath"].Bool())
		return;

	if(imageID == std::numeric_limits<size_t>::max())
		return;

	if(pathStrokes && imageID >= pathStrokeOffset)
	{
		if(imageID - pathStrokeOffset < pathStrokes->size())
			target.draw(pathStrokes->getImage(imageID - pathStrokeOffset), Point(0,0));
	}
	else if(imageID < battleMarkOffset && imageID < pathNodes->size())
		target.draw(pathNodes->getImage(imageID), Point(0,0));
	else if(battleMarks && imageID >= battleMarkOffset && imageID - battleMarkOffset < battleMarks->size())
		target.draw(battleMarks->getImage(imageID - battleMarkOffset), Point(0,0));
}

void MapRendererPath::prepareFrame(IMapRendererContext & context)
{
	cachedPath = context.currentPath();
	cachedPathTiles.clear();

	if(!cachedPath)
		return;

	cachedPathTiles.reserve(cachedPath->nodes.size());
	for(const auto & node : cachedPath->nodes)
		cachedPathTiles.push_back(node.coord);

	std::ranges::sort(cachedPathTiles);
}

size_t MapRendererPath::selectImage(IMapRendererContext & context, const int3 & coordinates)
{
	const auto & functor = [&](const CGPathNode & node)
	{
		return node.coord == coordinates;
	};

	const auto * path = cachedPath;
	if(!path)
		return std::numeric_limits<size_t>::max();

	// Nearly every tile of the view is off the path; reject those without touching the
	// node list. Tiles that pass still go through the same search as before.
	if(!std::ranges::binary_search(cachedPathTiles, coordinates))
		return std::numeric_limits<size_t>::max();

	const auto & iter = std::ranges::find_if(path->nodes, functor);

	if(iter == path->nodes.end())
		return std::numeric_limits<size_t>::max();

	bool reachableToday = iter->turns == 0;
	if(iter == path->nodes.begin())
	{
		// 走到终点会和野怪打起来：画交剑，不画叉
		if(battleMarks && iter->action == EPathNodeAction::BATTLE && GAME->interface()->cb->guardingCreaturePosition(iter->coord).isValid())
			return battleMarkOffset + (reachableToday ? 0 : 1);
		return selectImageCross(reachableToday, iter->coord);
	}

	auto next = iter + 1;
	auto prev = iter - 1;

	// start of path - current hero location
	if(next == path->nodes.end())
		return std::numeric_limits<size_t>::max();

	bool pathContinuous = iter->coord.areNeighbours(next->coord) && iter->coord.areNeighbours(prev->coord);
	bool embarking = iter->action == EPathNodeAction::EMBARK || iter->action == EPathNodeAction::DISEMBARK;

	if(pathContinuous && !embarking)
		return selectImageArrow(reachableToday, iter->coord, prev->coord, next->coord);

	return selectImageCross(reachableToday, iter->coord);
}

uint8_t MapRendererPath::checksum(IMapRendererContext & context, const int3 & coordinates)
{
	return selectImage(context, coordinates) & 0xff;
}

void MapRenderer::prepareFrame(IMapRendererContext & context)
{
	rendererPath.prepareFrame(context);
	rendererObjects.prepareFrame();
}

MapRenderer::TileChecksum MapRenderer::getTileChecksum(IMapRendererContext & context, const int3 & coordinates, bool * fullyHidden)
{
	if(fullyHidden)
		*fullyHidden = false;

	// computes basic checksum to determine whether tile needs an update
	// if any component gives different value, tile will be updated
	TileChecksum result;
	std::ranges::fill(result, std::numeric_limits<uint8_t>::max());

	if(!context.isInMap(coordinates))
	{
		result[0] = rendererBorder.checksum(context, coordinates);
		return result;
	}

	const bool visible = context.isVisible(coordinates);

	// Neighbour visibility costs eight queries and is only consulted for hidden tiles, so it is
	// skipped for the common case of a visible one - which the old code built and discarded.
	std::optional<NeighborTilesInfo> neighborInfo;
	if(!visible)
		neighborInfo.emplace(context, coordinates);

	// 云雾模式下覆盖层不画迷雾图块，迷雾的校验值只分“在迷雾里”和“在法术射程外”两种，取原版用不到的值，
	// 切换模式时迷雾里的图块校验值必然改变、覆盖层随之重画（fogStateOf 认这两种值和原版的值）
	auto fogChecksum = [&]() -> uint8_t
	{
		if(cloudFog)
			return context.showSpellRange(coordinates) ? fogChecksumCloudOutOfRange : fogChecksumCloud;
		return rendererFow.checksum(context, coordinates, *neighborInfo);
	};

	if(!visible && neighborInfo->areAllHidden())
	{
		result[7] = fogChecksum();
		if(fullyHidden)
			*fullyHidden = true;
	}
	else
	{
		result[1] = rendererTerrain.checksum(context, coordinates);
		if (context.showRivers())
			result[2] = rendererRiver.checksum(context, coordinates);
		if (context.showRoads())
			result[3] = rendererRoad.checksum(context, coordinates);
		result[4] = rendererObjects.checksum(context, coordinates);
		result[8] = rendererObjects.rigChecksum(context, coordinates);
		result[5] = rendererPath.checksum(context, coordinates);
		result[6] = rendererOverlay.checksum(context, coordinates);

		if(!visible)
			result[7] = fogChecksum();
	}
	return result;
}

MapRenderer::FogState MapRenderer::fogStateOf(const TileChecksum & checksum)
{
	switch(checksum[7])
	{
		case 0xff:
			return FogState::VISIBLE;
		case fogChecksumCloudOutOfRange:
		case fogChecksumOutOfRange:
			return FogState::HIDDEN_OUT_OF_RANGE;
		default:
			return FogState::HIDDEN;
	}
}

void MapRenderer::setCloudFog(bool enabled)
{
	cloudFog = enabled;
}

void MapRenderer::renderTile(IMapRendererContext & context, Canvas & target, const int3 & coordinates, bool withOverlays)
{
	if(!context.isInMap(coordinates))
	{
		rendererBorder.renderTile(context, target, coordinates);
		return;
	}

	const bool visible = context.isVisible(coordinates);

	std::optional<NeighborTilesInfo> neighborInfo;
	if(!visible)
		neighborInfo.emplace(context, coordinates);

	if(!visible && neighborInfo->areAllHidden())
	{
		rendererFow.renderTile(context, target, coordinates, *neighborInfo);
	}
	else
	{
		renderGroundParts(context, target, coordinates);

		rendererObjects.renderTile(context, target, coordinates);
		if(withOverlays)
		{
			rendererPath.renderTile(context, target, coordinates);
			rendererOverlay.renderTile(context, target, coordinates);
		}

		if(!visible)
			rendererFow.renderTile(context, target, coordinates, *neighborInfo);
	}
}

void MapRenderer::renderGroundParts(IMapRendererContext & context, Canvas & target, const int3 & coordinates)
{
	rendererTerrain.renderTile(context, target, coordinates);

	const bool roadsAboveGround = LIBRARY->engineSettings()->getBoolean(EGameSettings::MAP_OBJECTS_ROADS_ABOVE_SPECIAL_GROUND);

	if(roadsAboveGround)
		rendererObjects.renderGround(context, target, coordinates);

	if (context.showRivers())
		rendererRiver.renderTile(context, target, coordinates);

	if (context.showRoads())
		rendererRoad.renderTile(context, target, coordinates);

	if(!roadsAboveGround)
		rendererObjects.renderGround(context, target, coordinates);
}

bool MapRenderer::hasWaterSurface(IMapRendererContext & context, const int3 & coordinates)
{
	return context.isInMap(coordinates) && rendererObjects.hasWaterSurface(context, coordinates);
}

void MapRenderer::setLayeredEffects(bool enabled)
{
	rendererObjects.setLayeredEffects(enabled);
}

void MapRenderer::renderSingleObject(IMapRendererContext & context, Canvas & target, const int3 & coordinates, const CGObjectInstance * object)
{
	rendererObjects.renderSingleObject(context, target, coordinates, object);
}

MapAtmosphere MapRenderer::atmosphereAt(IMapRendererContext & context, const int3 & coordinates)
{
	if(!context.isInMap(coordinates))
		return {};
	return rendererObjects.atmosphereAt(context, coordinates);
}

MapVegetation MapRenderer::vegetationAt(IMapRendererContext & context, const int3 & coordinates)
{
	if(!context.isInMap(coordinates))
		return {};
	return rendererObjects.vegetationAt(context, coordinates);
}

size_t MapRenderer::renderCards(IMapRendererContext & context, const MapCardView & view, const MapCardTargets & targets)
{
	return rendererObjects.renderCards(context, view, targets);
}

size_t MapRenderer::prefetchObjects(IMapRendererContext & context, const Rect & area, const Rect & skip, int level, int outputScale, bool meshDetailed, size_t maxObjects)
{
	return rendererObjects.prefetchObjects(context, area, skip, level, outputScale, meshDetailed, maxObjects);
}

void MapRenderer::renderTileLayer(IMapRendererContext & context, Canvas & target, const int3 & coordinates, MapTileLayer layer, bool withOverlays)
{
	if(layer == MapTileLayer::ALL)
	{
		renderTile(context, target, coordinates, withOverlays);
		return;
	}

	// 地图外只有边框，画在地面层
	if(!context.isInMap(coordinates))
	{
		if(layer == MapTileLayer::GROUND)
			rendererBorder.renderTile(context, target, coordinates);
		return;
	}

	const bool visible = context.isVisible(coordinates);

	std::optional<NeighborTilesInfo> neighborInfo;
	if(!visible)
		neighborInfo.emplace(context, coordinates);

	// 完全被迷雾盖住的图块只有迷雾，画在覆盖层；地面、物件、遮罩都留空。
	// 云雾模式下覆盖层也留空：合成器按云雾场把这里整片盖成不透明的云
	if(!visible && neighborInfo->areAllHidden())
	{
		if(layer == MapTileLayer::OVERLAY && !cloudFog)
			rendererFow.renderTile(context, target, coordinates, *neighborInfo);
		return;
	}

	switch(layer)
	{
		case MapTileLayer::GROUND:
			// 湖这类水面装饰物也画在地面层，水面着色器才能扭动湖面
			renderGroundParts(context, target, coordinates);
			rendererObjects.renderTile(context, target, coordinates, MapObjectSelection::WATER_SURFACES);
			break;
		case MapTileLayer::WATER_MASK:
			rendererWaterMask.renderTile(context, target, coordinates);
			rendererObjects.renderWaterMasks(context, target, coordinates);
			break;
		case MapTileLayer::OBJECTS:
			rendererObjects.renderTile(context, target, coordinates, MapObjectSelection::OTHERS);
			break;
		case MapTileLayer::SWAY_OBJECTS:
			rendererObjects.renderTile(context, target, coordinates, MapObjectSelection::SWAYING);
			break;
		case MapTileLayer::WIND_MASK:
			rendererObjects.renderWindMask(context, target, coordinates);
			break;
		case MapTileLayer::RELIEF:
			rendererObjects.renderRelief(context, target, coordinates);
			break;
		case MapTileLayer::TERRAIN_SPLAT:
		{
			// 先画本图块的分布图，再把画在地面层上的道路、河流、贴地物件挖空：那些地方保留原画。
			// 特殊地面压低 A（覆盖度），与地面层同一个先后：H3 里它盖住道路、河流（覆盖度留着），
			// 设成道路在上面时先画它，后画的道路、河流把 A 抬回 1，道路上就不铺特殊地面的材质
			const bool roadsAboveGround = LIBRARY->engineSettings()->getBoolean(EGameSettings::MAP_OBJECTS_ROADS_ABOVE_SPECIAL_GROUND);
			rendererTerrainSplat.renderTile(context, target, coordinates);
			if(roadsAboveGround)
				rendererObjects.renderGroundCutouts(context, target, coordinates, true);
			if(context.showRivers())
				rendererRiver.renderTile(context, target, coordinates, MapMaskBlend::CUTOUT);
			if(context.showRoads())
				rendererRoad.renderTile(context, target, coordinates, MapMaskBlend::CUTOUT);
			if(!roadsAboveGround)
				rendererObjects.renderGroundCutouts(context, target, coordinates, true);
			rendererObjects.renderGroundCutouts(context, target, coordinates, false);
			break;
		}
		case MapTileLayer::OVERLAY:
			if(withOverlays)
			{
				rendererPath.renderTile(context, target, coordinates);
				rendererOverlay.renderTile(context, target, coordinates);
			}
			if(!visible && !cloudFog)
				rendererFow.renderTile(context, target, coordinates, *neighborInfo);
			break;
		case MapTileLayer::ALL:
			break; // 已在函数开头整块画完
	}
}
