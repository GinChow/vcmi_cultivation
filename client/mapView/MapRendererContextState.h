/*
 * MapRendererContext.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/GameConstants.h"
#include "../../lib/mapping/MapTilesStorage.h"
#include "../../lib/int3.h"

#include <boost/container/small_vector.hpp>

struct ObjectPosInfo;
class CGObjectInstance;

class IMapRendererContext;

// from VwSymbol.def
enum class EWorldViewIcon
{
	TOWN = 0,
	HERO = 1,
	ARTIFACT = 2,
	TELEPORT = 3,
	GATE = 4,
	MINE_WOOD = 5,
	MINE_MERCURY = 6,
	MINE_STONE = 7,
	MINE_SULFUR = 8,
	MINE_CRYSTAL = 9,
	MINE_GEM = 10,
	MINE_GOLD = 11,
	RES_WOOD = 12,
	RES_MERCURY = 13,
	RES_STONE = 14,
	RES_SULFUR = 15,
	RES_CRYSTAL = 16,
	RES_GEM = 17,
	RES_GOLD = 18,

	ICONS_PER_PLAYER = 19,
	ICONS_TOTAL = 19 * 9 // 8 players + neutral set at the end
};

struct MapRendererContextState
{
public:
	MapRendererContextState();

	using MapObject = ObjectInstanceID;
	using MapObjectsList = std::vector<MapObject>;
	using ObjectTilesList = boost::container::small_vector<int3, 16>;

	/// Objects drawn on every tile. Ordered like in H3, apart from heroes and boats that are put last
	MapTilesStorage<MapObjectsList> objects;

	/// Objects on every tile of their footprint, drawn or not, ordered by draw layer - the way H3 keeps them.
	/// Heroes and boats are not part of it
	MapTilesStorage<MapObjectsList> orderedObjects;
	std::map<ObjectInstanceID, ObjectTilesList> usedTiles;

	void addObject(const CGObjectInstance * object);
	void addMovingObject(const CGObjectInstance * object, const int3 & tileFrom, const int3 & tileDest);
	void removeObject(const CGObjectInstance * object);

	/// 野怪的地图图往右挪多少（原版像素，0～32，2026-12-11）：动画 JSON 里的 "mapShiftX"。
	/// 野怪的图占 2×2 格、站在右下那格；动作幅度大的妖兽导图时被画布右边挤得偏左，看不清站在哪一格，用它挪回自己那格正中。
	/// 挪过之后图会伸进右邻一列格子，那一列也要登记这件物件（见 stampObject）
	static int imageShift(const CGObjectInstance * object);

private:
	void updateVisibleObjects(const int3 & tile);

	/// Puts object on every tile of its footprint. Without `orderTiles` tiles are left in order of stamping, for orderTile()
	void stampObject(const CGObjectInstance * object, bool orderTiles);

	/// Orders objects of a tile that were stamped onto it without ordering
	void orderTile(const int3 & tile);
};
