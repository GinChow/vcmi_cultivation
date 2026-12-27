/*
 * MapViewModel.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/Rect.h"
#include "render/MapParallax.h"

class MapViewModel
{
	Point tileSize;
	Point viewCenter;
	Point viewDimensions;

	int mapLevel = 0;

	/// 立牌透视的俯仰（见 MapParallax），0 为平铺。图块缩小时 getParallax() 再按图块大小收到 0
	float parallaxTilt = 0.0f;

	/// Whether the cache stores its tiles unscaled and scales them while blitting
	bool cacheAtNativeSize = false;

public:
	/// size a tile is rendered at before any scaling
	static Point getNativeTileSize();

	void setTileSize(const Point & newValue);
	void setCacheAtNativeSize(bool newValue);
	void setViewCenter(const Point & newValue);
	void setViewDimensions(const Point & newValue);
	void setLevel(int newLevel);
	void setParallaxTilt(float newValue);

	/// 这一刻的立牌透视（镜头、半屏高、实际俯仰）。不透视时 tilt 为 0
	MapParallax getParallax() const;

	/// returns maximal possible size for a single tile
	Point getSingleTileSizeUpperLimit() const;

	/// returns minimal possible size for a single tile
	Point getSingleTileSizeLowerLimit() const;

	/// returns current size of map tile in pixels
	Point getSingleTileSize() const;

	/// returns size a map tile occupies in the cache, which is its native size when the cache
	/// scales while blitting and the on-screen size otherwise
	Point getCacheTileSize() const;

	/// returns center point of map view, in Map coordinates
	Point getMapViewCenter() const;

	/// returns total number of visible tiles
	Point getTilesVisibleDimensions() const;

	/// returns rect encompassing all visible tiles
	Rect getTilesTotalRect() const;

	/// 地图缓存装着的图块：不透视时同 getTilesTotalRect()；透视时画面上沿露出的远处更宽更多，按四个屏幕角反算出的地面范围再各放一格
	Rect getCachedTilesRect() const;

	/// returns required area in pixels of cache canvas
	Point getCacheDimensionsPixels() const;

	/// returns actual player-visible area
	Point getPixelsVisibleDimensions() const;

	/// returns area covered by specified tile in map cache
	Rect getCacheTileArea(const int3 & coordinates) const;

	/// returns area covered by specified tile in target view
	Rect getTargetTileArea(const int3 & coordinates) const;

	/// 图块在屏幕上实际落在哪（透视时是地面上那一格投影后的外接矩形；不透视时同 getTargetTileArea）
	Rect getProjectedTileArea(const int3 & coordinates) const;

	/// returns tile under specified position in target view
	int3 getTileAtPoint(const Point & position) const;

	/// returns currently visible map level
	int getLevel() const;
};
