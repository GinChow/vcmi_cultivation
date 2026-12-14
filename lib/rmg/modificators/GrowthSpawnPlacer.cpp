/*
 * GrowthSpawnPlacer.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "GrowthSpawnPlacer.h"
#include "ObjectManager.h"
#include "TreasurePlacer.h"
#include "RoadPlacer.h"
#include "ObstaclePlacer.h"
#include "../RmgMap.h"
#include "../RmgPath.h"
#include "../CMapGenerator.h"
#include "../Functions.h"
#include "../../GameLibrary.h"
#include "../../mapObjects/CGObjectInstance.h"
#include "../../mapObjectConstructors/AObjectTypeHandler.h"
#include "../../mapObjectConstructors/CObjectClassesHandler.h"
#include "../../modding/IdentifierStorage.h"
#include "../../modding/ModScope.h"
#include "../../mapObjects/MiscObjects.h"
#include "../TileInfo.h"

#include <vstd/RNG.h>

namespace
{
constexpr const char * MARKER_TYPE = "growthSpawnPoint";
// 离区里物件（含守军）的格数：11.1 要求 5，放不满时退到 4、3
constexpr std::array<int, 3> OBJECT_DISTANCES = {5, 4, 3};
// 刷新点之间的格数：11.1 要求 6，放不满时退到 5、4
constexpr std::array<int, 3> SPACINGS = {6, 5, 4};
constexpr int BORDER_DISTANCE = 3; // 离区边界（关口、相邻区的物件）至少这么多格
constexpr int CLEARING_RADIUS = 3; // 刷新点周围这么多格内留空地（不放宝物、障碍），之后放的物件离刷新点至少 CLEARING_RADIUS + 1 格
}

void GrowthSpawnPlacer::init()
{
	// 宝物堆之前放：先占好刷新点和周围空地，宝物、障碍再填剩下的地方（放在宝物之后会挤得只剩 1–3 个）
	DEPENDENCY(ObjectManager);
	DEPENDENCY(RoadPlacer);
	POSTFUNCTION(TreasurePlacer);
	POSTFUNCTION(ObstaclePlacer);
}

const std::vector<int3> & GrowthSpawnPlacer::getPoints() const
{
	return points;
}

char GrowthSpawnPlacer::dump(const int3 & t)
{
	if(vstd::contains(points, t))
		return 'G';
	return Modificator::dump(t);
}

void GrowthSpawnPlacer::process()
{
	const int wanted = zone.getGrowthSpawnPoints();
	if(wanted <= 0)
		return;

	const auto typeId = LIBRARY->identifiers()->getIdentifier(ModScope::scopeMap(), "object", MARKER_TYPE, true);
	if(!typeId)
	{
		logGlobal->error("Growth spawn points: object type %s not found, zone %d gets no points", MARKER_TYPE, zone.getId());
		return;
	}
	const MapObjectID markerId(*typeId);
	const std::string subtypeName = "zone" + std::to_string(zone.getId());
	const auto subId = LIBRARY->identifiers()->getIdentifier(ModScope::scopeMap(), LIBRARY->objtypeh->getJsonKey(markerId), subtypeName, true);
	if(!subId)
	{
		logGlobal->error("Growth spawn points: %s has no subtype %s", MARKER_TYPE, subtypeName);
		return;
	}
	const auto handler = LIBRARY->objtypeh->getHandlerFor(markerId, MapObjectSubID(*subId));

	rmg::Area roads;
	if(auto * rp = zone.getModificator<RoadPlacer>())
		roads = rp->getRoads();

	rmg::Area used;
	rmg::Area open;
	rmg::Area border;
	{
		Zone::Lock lock(zone.areaMutex);
		used = zone.areaUsed().get();
		open = zone.areaPossible().get() + zone.freePaths().get();
		border.assign(zone.area()->getBorder());
	}
	// 物件占的格在 used 里；放物件时留在通路上的入口格从 used 拿掉了，这里补回所有物件的入口
	if(auto * manager = zone.getModificator<ObjectManager>())
		used.unite(manager->getVisitableArea());

	auto candidatesFor = [&](int objectDistance)
	{
		std::vector<int3> result;
		for(const auto & tile : open.getTilesVector())
		{
			if(roads.contains(tile) || used.contains(tile) || !map.isOnMap(tile))
				continue;
			const auto * terrain = map.getTile(tile).getTerrain();
			if(!terrain->isPassable() || !terrain->isLand())
				continue;
			if(!used.empty() && used.distanceSqr(tile) < objectDistance * objectDistance)
				continue;
			if(!border.empty() && border.distanceSqr(tile) < BORDER_DISTANCE * BORDER_DISTANCE)
				continue;
			result.push_back(tile);
		}
		return result;
	};

	// 最远点采样：第一个随机，之后每次取离已选点最远的候选，要求 ≥ spacing
	auto sample = [&](const std::vector<int3> & candidates, int spacing, std::vector<int3> & chosen)
	{
		std::vector<int3> pool = candidates;
		if(chosen.empty() && !pool.empty())
			chosen.push_back(*RandomGeneratorUtil::nextItem(pool, zone.getRand()));
		while(static_cast<int>(chosen.size()) < wanted)
		{
			int bestDist = -1;
			int3 best;
			for(const auto & tile : pool)
			{
				int nearest = std::numeric_limits<int>::max();
				for(const auto & p : chosen)
					nearest = std::min(nearest, static_cast<int>(tile.dist2dSQ(p)));
				if(nearest > bestDist)
				{
					bestDist = nearest;
					best = tile;
				}
			}
			if(bestDist < spacing * spacing)
				break;
			chosen.push_back(best);
		}
	};

	std::vector<int3> chosen;
	int usedDistance = OBJECT_DISTANCES.front();
	int usedSpacing = SPACINGS.front();
	for(size_t level = 0; level < OBJECT_DISTANCES.size() && static_cast<int>(chosen.size()) < wanted; ++level)
	{
		usedDistance = OBJECT_DISTANCES[level];
		usedSpacing = SPACINGS[level];
		sample(candidatesFor(usedDistance), usedSpacing, chosen);
	}

	for(const auto & tile : chosen)
	{
		// 刷新点必须走得到：连到区里的主通路，路过的格和刷新点本身都不再填障碍
		bool connected = false;
		{
			Zone::Lock lock(zone.areaMutex);
			if(zone.freePaths()->contains(tile))
				connected = true;
		}
		if(!connected)
		{
			auto path = zone.searchPath(tile, false);
			if(!path.valid())
			{
				logGlobal->warn("Growth spawn points: zone %d tile %s unreachable, skipped", zone.getId(), tile.toString());
				continue;
			}
			zone.connectPath(path);
		}
		{
			Zone::Lock lock(zone.areaMutex);
			// 刷新点和周围一圈空地：从“可放物件”里拿掉、记成通路，宝物堆和障碍都不会占
			for(const auto & near : open.getTilesVector())
			{
				if(near.dist2dSQ(tile) > CLEARING_RADIUS * CLEARING_RADIUS || !zone.areaPossible()->contains(near))
					continue;
				const auto * terrain = map.getTile(near).getTerrain();
				if(!terrain->isPassable())
					continue;
				zone.areaPossible()->erase(near);
				zone.freePaths()->add(near);
				map.setOccupied(near, ETileType::FREE);
			}
			zone.areaPossible()->erase(tile);
			zone.freePaths()->add(tile);
			map.setOccupied(tile, ETileType::FREE);
		}

		auto marker = handler->create(map.mapInstance->cb, nullptr);
		const auto templates = handler->getTemplates();
		if(templates.empty())
		{
			logGlobal->error("Growth spawn points: %s has no template", subtypeName);
			break;
		}
		marker->appearance = templates.front();
		marker->setAnchorPos(tile); // 模板 1 × 1，锚点就是这一格
		map.getMapProxy()->insertObject(marker);
		points.push_back(tile);
	}

	logGlobal->info("Growth spawn points: zone %d placed %d/%d (object distance %d, spacing %d)",
		zone.getId(), static_cast<int>(points.size()), wanted, usedDistance, usedSpacing);
	if(static_cast<int>(points.size()) < wanted)
		logGlobal->warn("Growth spawn points: zone %d only %d of %d points", zone.getId(), static_cast<int>(points.size()), wanted);
}
