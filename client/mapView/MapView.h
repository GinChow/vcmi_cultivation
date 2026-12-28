/*
 * MapView.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "MapGroundView.h"
#include "../gui/CIntObject.h"
#include "../../lib/int3.h"
#include "render/IScreenHandler.h"

struct ObjectPosInfo;
class CGObjectInstance;

class Canvas;
class MapViewActions;
class MapViewController;
class MapViewModel;
class MapViewCache;

/// Internal class that contains logic shared between all map views
class BasicMapView : public CIntObject
{
protected:
	std::shared_ptr<MapViewModel> model;
	std::shared_ptr<MapViewCache> tilesCache;
	std::shared_ptr<MapViewController> controller;

	std::shared_ptr<MapViewModel> createModel(const Point & dimensions) const;

	/// Only the adventure map owns a layer - the puzzle map draws into its window's target
	const bool gpuLayerEligible;

	void render(Canvas & target, bool fullUpdate);

	/// Draws the map into the GPU layer instead of into the screen surface
	void renderGpu(bool fullUpdate);

public:
	bool needFullUpdate;

	BasicMapView(const Point & offset, const Point & dimensions, bool useGpuLayer);
	~BasicMapView() override;

	void tick(uint32_t msPassed) override;
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
};

/// Main class that represents visible section of adventure map
/// Contains all public interface of view and translates calls to internal model
class MapView : public BasicMapView
{
	std::shared_ptr<MapViewActions> actions;

	std::vector<std::pair<uint32_t, Point>> swipeHistory;
	double postSwipeAngle = 0.0;
	double postSwipeSpeed = 0.0;

	int postSwipeCatchIntervalMs;
	const double postSwipeSlowdownSpeed = 0.006;
	const double postSwipeMinimalSpeed = 0.1;

	void postSwipe(uint32_t msPassed);

public:
	void tick(uint32_t msPassed) override;
	void show(Canvas & to) override;

	MapView(const Point & offset, const Point & dimensions);

	/// Moves current view to another level, preserving position
	void onMapLevelSwitched();

	/// Moves current view by specified distance in pixels
	void onMapScrolled(const Point & distance);

	/// Moves current view to specified position, in pixels
	void onMapSwiped(const Point & viewPosition);

	/// Moves current view to specified tile
	void onCenteredTile(const int3 & tile);

	/// Moves current view to specified object
	void onCenteredObject(const CGObjectInstance * target);

	/// Switches view to "View Earth" / "View Air" mode, displaying downscaled map with overlay
	void onViewSpellActivated(uint32_t tileSize, const std::vector<ObjectPosInfo> & objectPositions, bool showTerrain);

	/// Switches view to downscaled View World
	void onViewWorldActivated(uint32_t tileSize);

	/// Changes zoom level / tile size of current view by specified factor
	void onMapZoomLevelChanged(int stepsChange, bool useDeadZone);

	/// Switches view from View World mode back to standard view
	void onViewMapActivated();

	/// Saves every level of the whole map, fog included but without the hero path and debug overlays, and reports the files in chat
	void exportScreenshot();

	/// 鼠标悬停在哪件物件上（空为没有），描边用什么颜色（2026-11-18，大地图交互反馈）。
	/// battleTile：鼠标指着的、英雄走过去会开打的图块（2026-12-11，见 MapViewCache::updateGuardZone），不会开打时不给
	void onObjectHovered(const CGObjectInstance * object, MapHighlight::Tone tone, const int3 & battleTile = int3(-1, -1, -1));

	/// 某格此刻在屏幕上的区域（逻辑坐标，随滚动、缩放变化）；不在当前显示的这一层时为空。
	/// 给贴着地图上某处画的界面元素定位，例如拾取资源时英雄头顶的飘字（2026-12-04）
	std::optional<Rect> getTileScreenArea(const int3 & tile) const;

	MapGroundView getGroundView() const;
};

/// 一小块静止的大地图（2026-12-14，行旅札记“位置”栏）：按迷雾画地形与物件（整块转灰，见 MapRendererPeekContext），以给定格为中心、按给定格宽缩放；
/// 不响应点击与拖动，不占大地图的 GPU 图层（画在所在窗口里）
class MapPeekView : public BasicMapView
{
public:
	MapPeekView(const Point & offset, const Point & dimensions, const int3 & tileToCenter, int tileSize);
	/// 静止画面：只在整窗重画时画一次，不逐帧重画（逐帧重画会盖掉压在上面的标记与地名）
	void show(Canvas & to) override;
};

/// Main class that represents map view for puzzle map
class PuzzleMapView : public BasicMapView
{
public:
	PuzzleMapView(const Point & offset, const Point & dimensions, const int3 & tileToCenter);
};
