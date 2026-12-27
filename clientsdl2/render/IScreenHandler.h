/*
 * IScreenHandler.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "lib/constants/Enumerations.h"
#include "lib/Rect.h"
#include "render/ScreenCurtain.h"

class Point;
class Rect;

class Canvas;

/// One region of an offscreen canvas. Unused here; client code is shared between backends.
struct PresentedRegion
{
	Rect source;
	Rect target;
};

/// 大地图分层合成的额外图层。本后端不支持（没有着色器），只因客户端代码两套后端共用而声明。
struct MapLayerSet
{
	const Canvas * objects = nullptr;
	const Canvas * sway = nullptr;
	const Canvas * overlay = nullptr;
	const Canvas * waterMask = nullptr;
	const Canvas * windMask = nullptr;
	const Canvas * relief = nullptr;
	const Canvas * splat = nullptr;
	Point slots;
	Point worldOrigin;
	Point slotOrigin;
	int tileSize = 32;
};

/// 大地图的局部光（含义见 SDL3 后端的同名结构）。本后端没有着色器，只因客户端代码两套后端共用而声明。
struct MapLight
{
	enum class Flicker : uint8_t
	{
		STEADY,
		FIRE,
		MAGIC,
		LAVA
	};

	float x = 0.0f;
	float y = 0.0f;
	float height = 0.5f;
	float radius = 2.0f;
	float r = 1.0f;
	float g = 0.7f;
	float b = 0.4f;
	float halo = 0.0f;
	Flicker flicker = Flicker::STEADY;
	float seed = 0.0f;
};

/// GPU layers composited under the software screen. This backend has none, but client code
/// is shared between backends and names them.
enum class GpuRenderLayer : uint8_t
{
	MAP,
	BATTLE,

	COUNT
};

/// State of the OS taskbar/dock progress indicator. SDL2 has no cross-platform equivalent
/// of SDL3's window progress API, so this backend never actually shows one.
enum class TaskbarProgress : uint8_t
{
	HIDDEN,
	INDETERMINATE,
	NORMAL
};

class IScreenHandler
{
public:
	virtual ~IScreenHandler() = default;

	/// Updates window state after fullscreen state has been changed in settings
	virtual bool onScreenResize(bool keepWindowResolution) = 0;

	/// Fills screen with black color, erasing any existing content
	virtual void clearScreen() = 0;

	/// Returns canvas that can be used to display objects on screen
	virtual Canvas getScreenCanvas() const = 0;

	/// Synchronizes internal screen texture. Screen canvas may not be modified during this call
	virtual void updateScreenTexture() = 0;

	/// Presents screen texture on the screen
	virtual void presentScreenTexture() = 0;

	/// Returns list of resolutions supported by current screen
	virtual std::vector<Point> getSupportedResolutions() const = 0;

	/// Returns <min, max> range of possible values for screen scaling percentage
	virtual std::tuple<int, int> getSupportedScalingRange() const = 0;

	/// Converts provided rect from logical coordinates into coordinates within window, accounting for scaling and viewport
	virtual Rect convertLogicalPointsToWindow(const Rect & input) const = 0;

	/// Dimensions of render output
	virtual Point getRenderResolution() const = 0;

	/// Dimensions of logical output. Can be different if scaling is used
	virtual Point getLogicalResolution() const = 0;

	virtual int getInterfaceScalingPercentage() const = 0;

	virtual int getScalingFactor() const = 0;

	/// True when the selected upscaling filter also applies an FSR RCAS sharpen pass
	virtual bool isSharpeningEnabled() const = 0;

	/// Strength of the FSR RCAS sharpen pass, in AMD's own convention (0 = strongest)
	virtual float getSharpeningStrength() const = 0;

	virtual void screenShot() const = 0;

	/// 把大地图画面（只取地图层，不含界面）居中裁成 size 的宽高比、缩到 size 存成 PNG；做存档缩略图用。
	/// 地图层还没画过（或不在大地图上）时返回 false
	virtual bool exportMapView(const boost::filesystem::path & path, const Point & size) const = 0;

	/// Window has focus
	virtual bool hasFocus() = 0;

	virtual void setColorScheme(ColorScheme scheme) = 0;

	/// This backend renders in software only; there are no GPU layers to draw into
	virtual bool isGpuRenderingEnabled() const { return false; }

	/// Unreachable here - callers must gate on isGpuRenderingEnabled(), which is always false
	virtual Canvas getLayerCanvas(GpuRenderLayer layer) = 0;

	void releaseLayer(GpuRenderLayer) {}
	void clearReleasedLayers() {}

	/// 软件后端不画墨幕，进战斗照旧直接切
	void setCurtain(const ScreenCurtain &) {}

	/// Offscreen canvas of the given logical size, always a software surface in this backend
	/// detail 只有 SDL3 版用（大地图放大时的物件层），本后端忽略
	virtual Canvas createOffscreenCanvas(const Point & size, int detail = 1) const = 0;

	/// SDL3 版按窗口实际像素建、给立牌透视的物件层用；本后端同 createOffscreenCanvas
	virtual Canvas createScreenPixelCanvas(const Point & size, int imageDetail) const = 0;

	/// A software surface has no GPU-imposed size limit
	int maxOffscreenCanvasSize() const { return INT_MAX; }

	/// No GPU drawing happens in this backend, so there is nothing queued to hand over
	void flushRenderCommands() {}

	void setTaskbarProgress(TaskbarProgress state, float value) {}

	/// SDL2 has no cross-platform equivalent of SDL3's window flash API
	void flashWindowIfUnfocused() {}

	/// This backend composes in software, so there is no separate present to defer a copy to
	void presentFromCanvas(GpuRenderLayer, const Canvas &, const std::vector<PresentedRegion> &) {}
	void clearPresentedCanvas(GpuRenderLayer) {}

	/// SDL2 的渲染器不能挂自定义着色器，大地图始终单层缓存
	bool isMapLayeringSupported() const { return false; }
	void presentMapLayers(const Canvas &, const MapLayerSet &, const std::vector<PresentedRegion> &) {}
	void setMapDepthField(const std::vector<uint8_t> &, const Point &) {}
	void setMapVegetationField(const std::vector<uint8_t> &, const Point &) {}
	void startMapBirdFlock(float, float, float, float) {}
	void setMapAtmosphereField(const std::vector<uint8_t> &, const Point &) {}
	void setMapTerrainField(const std::vector<uint8_t> &, const Point &) {}
	void setMapTerrainMaterials(const std::vector<uint8_t> &) {}
	void setMapRiverField(const std::vector<uint8_t> &, const std::vector<uint8_t> &, const Point &, int, float) {}
	void setMapRiverStrip(const std::vector<uint8_t> &, const std::vector<uint8_t> &) {}
	void setMapDayProgress(int, std::optional<float>) {}
	void setMapLights(const std::vector<MapLight> &) {}
};
