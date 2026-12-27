/*
 * ScreenHandler.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "lib/Point.h"
#include "IScreenHandler.h"

struct SDL_Texture;
struct SDL_Window;
struct SDL_Renderer;
struct SDL_Surface;

class MapLayerCompositor;

enum class EWindowMode
{
	// game runs in a window that covers part of the screen
	WINDOWED,
	// game runs in a 'window' that always covers entire screen and uses unmodified desktop resolution
	// The only mode that is available on mobile devices
	FULLSCREEN_BORDERLESS_WINDOWED,
	// game runs in a fullscreen mode with resolution selected by player
	FULLSCREEN_EXCLUSIVE
};

enum class EUpscalingFilter
{
	AUTO, // used only for loading from config, replaced with autoselected value on init
	NONE,
	//BILINEAR, // TODO?
	//BICUBIC, // TODO?
	XBRZ_2,
	XBRZ_2_RCAS, // xBRZ followed by an FSR RCAS sharpen pass, done in software on the same buffer
	XBRZ_3,
	XBRZ_3_RCAS,
	XBRZ_4,
	XBRZ_4_RCAS,
	// NOTE: xbrz also provides x5 and x6 filters, but those would require high-end gaming PC's due to huge memory usage with no visible gain
};

/// This class is responsible for management of game window and its main rendering surface
class ScreenHandler final : public IScreenHandler
{
	SDL_Window * mainWindow = nullptr;
	SDL_Texture * screenTexture = nullptr;

	/// Render target every window draws into while the GPU path is active. Replaces
	/// uploading `screen` each frame; `screen` stays allocated for screenshots and sizing.
	SDL_Texture * screenTarget = nullptr;

	/// Render targets composited under screenTexture, in GpuRenderLayer order
	std::array<SDL_Texture *, static_cast<size_t>(GpuRenderLayer::COUNT)> layerTextures = {};

	/// What presentFromCanvas() registered per layer: regions of an offscreen canvas drawn while
	/// the frame is composed, in place of that layer's own content. Kept across frames, like the
	/// layer textures themselves.
	struct PresentedCanvas
	{
		SDL_Texture * source = nullptr;
		std::vector<PresentedRegion> regions;

		/// presentMapLayers() 登记的其余图层；为空时 source 就是完整画面，按原样绘制
		SDL_Texture * objects = nullptr;
		SDL_Texture * sway = nullptr;
		SDL_Texture * overlay = nullptr;
		SDL_Texture * waterMask = nullptr;
		SDL_Texture * windMask = nullptr;
		SDL_Texture * relief = nullptr;
		SDL_Texture * splat = nullptr;
		Point slots;
		Point worldOrigin;
		Point slotOrigin;
		int tileSize = 32;
		Rect viewArea;
		MapProjection projection; ///< 见 MapLayerSet::projection
		/// 合成完地图后按预乘 alpha 贴到 viewArea 的标记层（见 MapLayerSet::decorations），可为空
		SDL_Texture * decorations = nullptr;
	};
	std::array<PresentedCanvas, static_cast<size_t>(GpuRenderLayer::COUNT)> presentedCanvases;

	/// 合成大地图分层（水面着色器）。composeFrame() 是 const，但着色器资源要在第一次合成时按需创建
	std::unique_ptr<MapLayerCompositor> mapCompositor;

	/// 盖在最上面的墨幕，只在主线程读写
	ScreenCurtain curtain;

	/// Whether a layer currently holds content that should be composited
	std::array<bool, static_cast<size_t>(GpuRenderLayer::COUNT)> layerActive = {};

	/// Bitmask of layers whose owner is gone. Written from any thread, drained at the start
	/// of the next frame, which is where the layer may actually be cleared.
	std::atomic<uint32_t> layerReleasedMask{0};
	SDL_Surface * screen = nullptr;

	/// Window size the buffers above were built for. SDL applies window changes
	/// asynchronously, so it can differ from the window we are actually drawing into.
	Point buffersRenderResolution;

	EUpscalingFilter upscalingFilter = EUpscalingFilter::AUTO;
	ColorScheme colorScheme = ColorScheme::NONE;

	/// False when the driver rasterizes on the CPU, where routing draws through render
	/// targets is slower than blitting surfaces
	bool gpuRenderingSupported = false;

	/// Render pixels per window point; 1 on mobile, where interface scaling is defined in pixels
	float getPixelDensity() const;

	/// Window area in points that is available to the interface, without the reserved area
	Point getAvailableResolution() const;

	/// Dimensions of target surfaces/textures, this value is what game logic views as screen size
	Point getPreferredLogicalResolution() const;

	/// Dimensions of output window, if different from logicalResolution SDL will perform scaling
	/// This value is what player views as window size
	Point getPreferredWindowResolution() const;

	EWindowMode getPreferredWindowMode() const;

	/// Returns index of display on which window should be created
	int getPreferredDisplayIndex() const;

	/// Returns name of rendering driver preferred by player or empty string if no preference
	std::string getPreferredRenderingDriver() const;

	/// Creates SDL window with specified parameters
	SDL_Window * createWindowImpl(Point dimensions, uint64_t flags, bool center);

	/// Creates SDL window using OS-specific settings & user-specific config
	SDL_Window * createWindow();

	/// Manages window and SDL renderer
	void initializeWindow();
	void destroyWindow();

	/// Manages surfaces & textures used for
	void initializeScreenBuffers();

	/// Creates the layer render targets
	void initializeLayerTextures(const Point & logicalSize);

	/// Clears one layer to its initial state; the bottom layer is opaque, the rest transparent
	void clearLayer(size_t index);

	/// Draws the layers and the screen target into the current render target, without cursor
	void composeFrame() const;
	void destroyScreenBuffers();

	/// Updates state (e.g. position) of game window after resolution/fullscreen change
	void updateWindowState();

	/// Initializes or reiniitalizes all screen state
	void recreateWindowAndScreenBuffers();

	/// Performs validation of settings and updates them to valid values if necessary
	void validateSettings();

	EUpscalingFilter loadUpscalingFilter() const;

	void selectDownscalingFilter();
	void selectUpscalingFilter();
public:

	/// Creates and initializes screen, window and SDL state
	ScreenHandler();
	~ScreenHandler();

	/// Updates and potentially recreates target screen to match selected fullscreen status
	bool onScreenResize(bool keepWindowResolution) final;

	/// Fills screen with black color, erasing any existing content
	void clearScreen() final;

	/// Dimensions of render output, usually same as window size except for high-DPI screens on macOS / iOS
	Point getRenderResolution() const final;

	/// Window has focus
	bool hasFocus() final;

	Point getLogicalResolution() const final;

	int getScalingFactor() const final;

	bool isSharpeningEnabled() const final;

	float getSharpeningStrength() const final;

	int getInterfaceScalingPercentage() const final;

	Canvas getScreenCanvas() const final;

	bool isGpuRenderingEnabled() const final;
	Canvas getLayerCanvas(GpuRenderLayer layer) final;
	void releaseLayer(GpuRenderLayer layer) final;
	void clearReleasedLayers() final;
	Canvas createOffscreenCanvas(const Point & size, int detail = 1) const final;
	Canvas createScreenPixelCanvas(const Point & size, int imageDetail) const final;
	int maxOffscreenCanvasSize() const final;
	void flushRenderCommands() final;
	void presentFromCanvas(GpuRenderLayer layer, const Canvas & source, const std::vector<PresentedRegion> & regions) final;
	void clearPresentedCanvas(GpuRenderLayer layer) final;
	bool isMapLayeringSupported() const final;
	void presentMapLayers(const Canvas & ground, const MapLayerSet & layers, const std::vector<PresentedRegion> & regions) final;
	void setMapDepthField(const std::vector<uint8_t> & distances, const Point & size) final;
	void setMapVegetationField(const std::vector<uint8_t> & rgba, const Point & size) final;
	void startMapBirdFlock(float x, float y, float directionX, float directionY) final;
	void setMapAtmosphereField(const std::vector<uint8_t> & rgba, const Point & size) final;
	void setMapTerrainField(const std::vector<uint8_t> & rgba, const Point & size) final;
	void setMapTerrainMaterials(const std::vector<uint8_t> & png) final;
	void setMapRiverField(const std::vector<uint8_t> & rgba, const std::vector<uint8_t> & second, const Point & size, int texelsPerTile, float acrossTiles) final;
	void setMapRiverStrip(const std::vector<uint8_t> & png, const std::vector<uint8_t> & flowPng) final;
	void setMapDayProgress(int day, std::optional<float> dayProgress) final;
	void setMapObjectEffects(const MapObjectEffects & effects) final;
	void setMapFogField(const std::vector<uint8_t> & rgba, const Point & size) final;
	void setMapUnderground(bool underground) final;
	void setCurtain(const ScreenCurtain & curtain) final;
	void updateScreenTexture() final;
	void presentScreenTexture() final;

	std::vector<Point> getSupportedResolutions() const final;
	std::vector<Point> getSupportedResolutions(int displayIndex) const;
	std::tuple<int, int> getSupportedScalingRange() const final;
	Rect convertLogicalPointsToWindow(const Rect & input) const final;

	void screenShot() const final;
	bool exportMapView(const boost::filesystem::path & path, const Point & size) const final;

	void setColorScheme(ColorScheme filter) final;

	void setTaskbarProgress(TaskbarProgress state, float value) final;

	void flashWindowIfUnfocused() final;
};
