/*
 * MapRendererContext.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "MapRendererContextState.h"

#include "IMapRendererContext.h"
#include "mapHandler.h"

#include "../CPlayerInterface.h"
#include "../GameInstance.h"
#include "../adventureMap/AdventureMapInterface.h"

#include "../../lib/callback/CCallback.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/MapObjectDrawOrder.h"
#include "../../lib/mapObjects/ObjectTemplate.h"
#include "../../lib/mapping/CMap.h"

#include <tbb/parallel_for.h>

static const CGObjectInstance * getMapObject(ObjectInstanceID id)
{
	//FIXME: remove mh access
	return GAME->map().getMap()->getObject(id);
}

int MapRendererContextState::imageShift(const CGObjectInstance * object)
{
	if(!object || object->ID != Obj::MONSTER || !object->appearance)
		return 0;

	// 每件野怪每帧要问好几次，JSON 只读一次；建地图时会从几个线程同时问
	static std::mutex mutex;
	static std::unordered_map<std::string, int> shifts;

	const std::string & name = object->appearance->animationFile.getName();
	std::lock_guard lock(mutex);
	if(const auto it = shifts.find(name); it != shifts.end())
		return it->second;

	int shift = 0;
	const JsonPath path = object->appearance->animationFile.addPrefix("SPRITES/").toType<EResType::JSON>();
	if(CResourceHandler::get()->existsResource(path))
		shift = std::clamp(static_cast<int>(JsonNode(path)["mapShiftX"].Integer()), 0, 32);
	return shifts.emplace(name, shift).first->second;
}

/// 物件的图画不画到这一格上：模板里可见的格，加上图往右挪过的野怪伸进去的那一列
static bool isDrawnAt(const CGObjectInstance * object, const int3 & tile)
{
	return object->coveringAt(tile) || (MapRendererContextState::imageShift(object) > 0 && object->coveringAt(tile - int3(1, 0, 0)));
}

MapRendererContextState::MapRendererContextState()
	: objects(GAME->interface()->cb->getMapSize())
	, orderedObjects(GAME->interface()->cb->getMapSize())
{
	logGlobal->debug("Loading map objects");

	for(const auto & obj : GAME->map().getMap()->getObjects())
		stampObject(obj, false);

	const int3 mapSize = GAME->interface()->cb->getMapSize();

	// order of objects on a tile depends only on objects of that tile, so every tile can be ordered on its own
	tbb::parallel_for(0, mapSize.z * mapSize.x, [&](int column)
	{
		for(int y = 0; y < mapSize.y; ++y)
			orderTile(int3(column % mapSize.x, y, column / mapSize.x));
	});

	logGlobal->debug("Done loading map objects");
}

void MapRendererContextState::orderTile(const int3 & tile)
{
	const CMap & map = *GAME->map().getMap();

	MapObjectsList loadOrder;
	std::swap(loadOrder, orderedObjects[tile]);

	auto & ordered = orderedObjects[tile];
	ordered.reserve(loadOrder.size());

	for(const auto & objectID : loadOrder)
		ordered.insert(MapObjectDrawOrder::findInsertPosition(ordered, map, map.getObject(objectID), tile, [&](ObjectInstanceID id) { return map.getObject(id); }), objectID);

	updateVisibleObjects(tile);
}

void MapRendererContextState::updateVisibleObjects(const int3 & tile)
{
	boost::container::small_vector<ObjectInstanceID, 8> visible;

	for(const auto & objectID : orderedObjects[tile])
	{
		const auto * object = getMapObject(objectID);

		if(object && isDrawnAt(object, tile))
			visible.push_back(objectID);
	}

	for(const auto & objectID : objects[tile])
	{
		const auto * object = getMapObject(objectID);

		if(object && MapObjectDrawOrder::usesFixedDrawSlot(object))
			visible.push_back(objectID);
	}

	objects[tile].assign(visible.begin(), visible.end());
}

void MapRendererContextState::addObject(const CGObjectInstance * obj)
{
	stampObject(obj, true);
}

void MapRendererContextState::stampObject(const CGObjectInstance * obj, bool orderTiles)
{
	if(!obj)
		return;

	for(int fx = imageShift(obj) > 0 ? -1 : 0; fx < obj->getWidth(); ++fx)
	{
		for(int fy = 0; fy < obj->getHeight(); ++fy)
		{
			int3 currTile(obj->anchorPos().x - fx, obj->anchorPos().y - fy, obj->anchorPos().z);

			if(!GAME->interface()->cb->isInTheMap(currTile))
				continue;

			if(MapObjectDrawOrder::usesFixedDrawSlot(obj))
			{
				if(obj->coveringAt(currTile))
				{
					objects[currTile].push_back(obj->id);
					usedTiles[obj->id].push_back(currTile);
				}
				continue;
			}

			// like in H3 every cell of the object takes part in ordering, even if nothing is drawn there
			const CMap & map = *GAME->map().getMap();
			auto & ordered = orderedObjects[currTile];
			usedTiles[obj->id].push_back(currTile);

			if(!orderTiles)
			{
				ordered.push_back(obj->id);
				continue;
			}

			ordered.insert(MapObjectDrawOrder::findInsertPosition(ordered, map, obj, currTile, [&](ObjectInstanceID id) { return map.getObject(id); }), obj->id);

			if(isDrawnAt(obj, currTile))
				updateVisibleObjects(currTile);
		}
	}
}

void MapRendererContextState::addMovingObject(const CGObjectInstance * object, const int3 & tileFrom, const int3 & tileDest)
{
	int xFrom = std::min(tileFrom.x, tileDest.x) - object->getWidth();
	int xDest = std::max(tileFrom.x, tileDest.x);
	int yFrom = std::min(tileFrom.y, tileDest.y) - object->getHeight();
	int yDest = std::max(tileFrom.y, tileDest.y);

	for(int x = xFrom; x <= xDest; ++x)
	{
		for(int y = yFrom; y <= yDest; ++y)
		{
			int3 currTile(x, y, object->anchorPos().z);

			if(GAME->interface()->cb->isInTheMap(currTile))
			{
				// only heroes and boats move, and those are not ordered
				objects[currTile].push_back(object->id);
				usedTiles[object->id].push_back(currTile);
			}
		}
	}
}

void MapRendererContextState::removeObject(const CGObjectInstance * object)
{
	for (const auto & usedTile : usedTiles[object->id])
	{
		vstd::erase(orderedObjects[usedTile], object->id);
		vstd::erase(objects[usedTile], object->id);
	}

	usedTiles.erase(object->id);
}
