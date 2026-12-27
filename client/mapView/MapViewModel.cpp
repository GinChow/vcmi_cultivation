/*
 * MapViewModel.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "MapViewModel.h"

#include "../../lib/int3.h"

Point MapViewModel::getNativeTileSize()
{
	return Point(32, 32);
}

void MapViewModel::setTileSize(const Point & newValue)
{
	tileSize = newValue;
}

void MapViewModel::setCacheAtNativeSize(bool newValue)
{
	cacheAtNativeSize = newValue;
}

void MapViewModel::setViewCenter(const Point & newValue)
{
	viewCenter = newValue;
}

void MapViewModel::setViewDimensions(const Point & newValue)
{
	viewDimensions = newValue;
}

void MapViewModel::setLevel(int newLevel)
{
	mapLevel = newLevel;
}

void MapViewModel::setParallaxTilt(float newValue)
{
	parallaxTilt = std::max(0.0f, newValue);
}

/// 图块小于这么多像素时不透视；到 parallaxFullTileSize 时透视满额，中间平滑过渡，缩放时不会一下跳变。
/// 缩到很小（察看全图）时地面只剩几个像素一格，透视既看不出又会让画面上沿露出半张图
static constexpr float parallaxStartTileSize = 20.0f;
static constexpr float parallaxFullTileSize = 30.0f;

MapParallax MapViewModel::getParallax() const
{
	MapParallax result;
	const float tile = static_cast<float>(std::max(1, tileSize.y));
	const float fade = std::clamp((tile - parallaxStartTileSize) / (parallaxFullTileSize - parallaxStartTileSize), 0.0f, 1.0f);
	result.tilt = parallaxTilt * fade * fade * (3.0f - 2.0f * fade);
	result.halfHeight = std::max(1.0f, static_cast<float>(viewDimensions.y) * 0.5f / tile);
	result.centerX = static_cast<float>(viewCenter.x) / static_cast<float>(std::max(1, tileSize.x));
	result.centerY = static_cast<float>(viewCenter.y) / tile;
	return result;
}

Point MapViewModel::getSingleTileSizeUpperLimit() const
{
	// 2026-12-16 由 256 收到 64：Retina 窗口上一个图块约 182 像素，6 倍图（192 像素）正好够；再放大贴图就拉糊了
	return Point(64, 64);
}

Point MapViewModel::getSingleTileSizeLowerLimit() const
{
	// arbitrary-seleted downscaling limit
	return Point(4, 4);
}

Point MapViewModel::getSingleTileSize() const
{
	return tileSize;
}

/// Below this the unscaled cache would hold several times the pixels the window shows, since the
/// tiles keep their native size while their number grows - there it stores them ready-scaled
static constexpr int minimalNativeCacheTileSize = 16;

Point MapViewModel::getCacheTileSize() const
{
	if(!cacheAtNativeSize || tileSize.x < minimalNativeCacheTileSize || tileSize.y < minimalNativeCacheTileSize)
		return tileSize;

	return getNativeTileSize();
}

Point MapViewModel::getMapViewCenter() const
{
	return viewCenter;
}

Point MapViewModel::getPixelsVisibleDimensions() const
{
	return viewDimensions;
}

int MapViewModel::getLevel() const
{
	return mapLevel;
}

Point MapViewModel::getTilesVisibleDimensions() const
{
	// total number of potentially visible tiles is:
	// 1) number of completely visible tiles
	// 2) additional tile that might be partially visible from left/top size
	// 3) additional tile that might be partially visible from right/bottom size
	return {
		getPixelsVisibleDimensions().x / getSingleTileSize().x + 2,
		getPixelsVisibleDimensions().y / getSingleTileSize().y + 2,
	};
}

Rect MapViewModel::getTilesTotalRect() const
{
	// 平铺时屏幕左上角下的那一格（不按透视反算：小地图上的视野框、缓存的不透视排布都按它）
	const Point topLeftOffset = getMapViewCenter() - getPixelsVisibleDimensions() / 2;
	const Point firstTile(
		static_cast<int>(std::floor(static_cast<double>(topLeftOffset.x) / getSingleTileSize().x)),
		static_cast<int>(std::floor(static_cast<double>(topLeftOffset.y) / getSingleTileSize().y)));

	return Rect(firstTile, getTilesVisibleDimensions());
}

Rect MapViewModel::getCachedTilesRect() const
{
	const MapParallax parallax = getParallax();
	if(!parallax.active())
		return getTilesTotalRect();

	// 四个屏幕角反算到地面：上沿（远处）比下沿宽、往上多出许多行。先按镜头在原点算出相对镜头的范围，
	// 这样范围的大小只跟窗口和俯仰有关、不跟镜头落在格子的哪个位置走（2026-12-22：原先按绝对坐标取整，
	// 镜头挪动不到一格时列数在 36、37 间来回跳，整张地图缓存每秒重建好几次，拖地图时帧率大掉）
	MapParallax relative = parallax;
	relative.centerX = 0.0f;
	relative.centerY = 0.0f;
	const float halfWidth = static_cast<float>(viewDimensions.x) * 0.5f / static_cast<float>(std::max(1, tileSize.x));
	float left = 1e9f;
	float right = -1e9f;
	float top = 1e9f;
	float bottom = -1e9f;
	for(float sx : {-halfWidth, halfWidth})
	{
		for(float sy : {-parallax.halfHeight, parallax.halfHeight})
		{
			float x = 0.0f;
			float y = 0.0f;
			relative.screenToGround(sx, sy, x, y);
			left = std::min(left, x);
			right = std::max(right, x);
			top = std::min(top, y);
			bottom = std::max(bottom, y);
		}
	}

	// 各放一格：着色器在一点四周取样（海岸圆顺、倒影往上找岸等）最远一格左右，越出缓存的部分会被夹在边上
	// 还要盖住平铺时屏幕下的那一片：合成时仍按平铺把缓存的这片贴到屏幕上，着色器从贴上去的位置得知这是屏幕哪一点，再反算地面
	// （下沿近处放大，透视反算出的地面比平铺的少几行）。平铺那一片从屏幕左上角下的格子起、共 getTilesVisibleDimensions() 格
	const Point visibleTiles = getTilesVisibleDimensions();
	const float flatLeft = -static_cast<float>(getPixelsVisibleDimensions().x) * 0.5f / static_cast<float>(std::max(1, getSingleTileSize().x));
	const float flatTop = -static_cast<float>(getPixelsVisibleDimensions().y) * 0.5f / static_cast<float>(std::max(1, getSingleTileSize().y));
	const float spanLeft = std::min(left - 1.0f, flatLeft);
	const float spanTop = std::min(top - 1.0f, flatTop);
	const float spanRight = std::max(right + 1.0f, flatLeft + static_cast<float>(visibleTiles.x));
	const float spanBottom = std::max(bottom + 1.0f, flatTop + static_cast<float>(visibleTiles.y));

	// 起点跟着镜头取整，格数固定：连续范围再多一格，盖住它跨在两格之间的情况
	const int x0 = static_cast<int>(std::floor(parallax.centerX + spanLeft));
	const int y0 = static_cast<int>(std::floor(parallax.centerY + spanTop));
	const int width = static_cast<int>(std::ceil(spanRight - spanLeft)) + 1;
	const int height = static_cast<int>(std::ceil(spanBottom - spanTop)) + 1;
	return Rect(x0, y0, width, height);
}

int3 MapViewModel::getTileAtPoint(const Point & position) const
{
	const MapParallax parallax = getParallax();
	if(parallax.active())
	{
		// 屏幕上的点按透视反算到地面：点到的是这一点下面的那一格地（立牌上方的格子和平铺时一样归后面那一格）
		const float tileX = static_cast<float>(getSingleTileSize().x);
		const float tileY = static_cast<float>(getSingleTileSize().y);
		const float screenX = (static_cast<float>(position.x) - static_cast<float>(getPixelsVisibleDimensions().x) * 0.5f) / tileX;
		const float screenY = (static_cast<float>(position.y) - static_cast<float>(getPixelsVisibleDimensions().y) * 0.5f) / tileY;
		float mapX = 0.0f;
		float mapY = 0.0f;
		parallax.screenToGround(screenX, screenY, mapX, mapY);
		return {static_cast<int>(std::floor(mapX)), static_cast<int>(std::floor(mapY)), getLevel()};
	}

	Point topLeftOffset = getMapViewCenter() - getPixelsVisibleDimensions() / 2;

	Point absolutePosition = position + topLeftOffset;

	// NOTE: using division via double in order to use std::floor
	// which rounds to negative infinity and not towards zero (like integer division)
	return {
		static_cast<int>(std::floor(static_cast<double>(absolutePosition.x) / getSingleTileSize().x)),
		static_cast<int>(std::floor(static_cast<double>(absolutePosition.y) / getSingleTileSize().y)),
		getLevel()
	};
}

Point MapViewModel::getCacheDimensionsPixels() const
{
	// a cache at native size holds exactly the visible tiles, so it follows their number rather
	// than the window - zooming out asks for more tiles and thus for a larger canvas
	if(cacheAtNativeSize)
		return getCachedTilesRect().dimensions() * getCacheTileSize();

	return getPixelsVisibleDimensions() + getSingleTileSizeUpperLimit() * 2;
}

Rect MapViewModel::getCacheTileArea(const int3 & coordinates) const
{
	// 环形排布按缓存装着的图块数取模（透视时比可见的多）
	const Point slots = getCachedTilesRect().dimensions();
	assert(mapLevel == coordinates.z);
	assert(slots.x + coordinates.x >= 0);
	assert(slots.y + coordinates.y >= 0);

	Point tileIndex{
		(slots.x + coordinates.x % slots.x) % slots.x,
		(slots.y + coordinates.y % slots.y) % slots.y
	};

	return Rect(tileIndex * getCacheTileSize(), getCacheTileSize());
}

Rect MapViewModel::getTargetTileArea(const int3 & coordinates) const
{
	Point topLeftOffset = getMapViewCenter() - getPixelsVisibleDimensions() / 2;
	Point tilePosAbsolute = Point(coordinates) * getSingleTileSize();
	Point tilePosRelative = tilePosAbsolute - topLeftOffset;

	return Rect(tilePosRelative, getSingleTileSize());
}

Rect MapViewModel::getProjectedTileArea(const int3 & coordinates) const
{
	const MapParallax parallax = getParallax();
	if(!parallax.active())
		return getTargetTileArea(coordinates);

	// 地面上这一格的四个角投到屏幕上（透视下是梯形），取外接矩形
	const float tileX = static_cast<float>(getSingleTileSize().x);
	const float tileY = static_cast<float>(getSingleTileSize().y);
	const float halfX = static_cast<float>(getPixelsVisibleDimensions().x) * 0.5f;
	const float halfY = static_cast<float>(getPixelsVisibleDimensions().y) * 0.5f;
	float left = 1e9f;
	float right = -1e9f;
	float top = 1e9f;
	float bottom = -1e9f;
	for(int dx : {0, 1})
	{
		for(int dy : {0, 1})
		{
			float sx = 0.0f;
			float sy = 0.0f;
			parallax.groundToScreen(static_cast<float>(coordinates.x + dx), static_cast<float>(coordinates.y + dy), sx, sy);
			left = std::min(left, halfX + sx * tileX);
			right = std::max(right, halfX + sx * tileX);
			top = std::min(top, halfY + sy * tileY);
			bottom = std::max(bottom, halfY + sy * tileY);
		}
	}
	const int x0 = static_cast<int>(std::lround(left));
	const int y0 = static_cast<int>(std::lround(top));
	return Rect(x0, y0, static_cast<int>(std::lround(right)) - x0, static_cast<int>(std::lround(bottom)) - y0);
}
