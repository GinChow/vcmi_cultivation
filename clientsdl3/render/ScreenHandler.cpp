/*
 * ScreenHandler.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "ScreenHandler.h"
#include "GpuResources.h"
#include "InkCurtain.h"
#include "MapLayerCompositor.h"

#include "SDL_Extensions.h"

#include "CMT.h"
#include "../events/NotificationHandler.h"
#include "GameEngine.h"
#include "GameInstance.h"
#include "CServerHandler.h"
#include "GameChatHandler.h"
#include "gui/CursorHandler.h"
#include "gui/WindowHandler.h"
#include "Canvas.h"
#include "SDLImage.h"
#include "render/IRenderHandler.h"

#include "lib/CConfigHandler.h"
#include "lib/GameConstants.h"
#include "lib/constants/StringConstants.h"
#include "lib/VCMIDirs.h"
#include "lib/texts/MetaString.h"
#include "lib/texts/TextOperations.h"

#include <vstd/DateUtils.h>

#ifdef VCMI_ANDROID
#include "lib/CAndroidVMHelper.h"
#endif

#ifdef VCMI_IOS
#	include "ios/utils.h"
#endif

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

static constexpr Point heroes3Resolution = Point(800, 600);

/// SDL3 identifies displays by opaque ID's while our settings store a plain index
static SDL_DisplayID displayIndexToID(int displayIndex)
{
	int displaysCount = 0;
	SDL_DisplayID * displays = SDL_GetDisplays(&displaysCount);

	SDL_DisplayID result = 0;
	if (displays && displayIndex >= 0 && displayIndex < displaysCount)
		result = displays[displayIndex];

	SDL_free(displays);

	if (result == 0)
		result = SDL_GetPrimaryDisplay();

	return result;
}

[[maybe_unused]] static int displayIDToIndex(SDL_DisplayID displayID)
{
	int displaysCount = 0;
	SDL_DisplayID * displays = SDL_GetDisplays(&displaysCount);

	int result = -1;
	for (int i = 0; displays && i < displaysCount; ++i)
		if (displays[i] == displayID)
			result = i;

	SDL_free(displays);
	return result;
}

std::tuple<int, int> ScreenHandler::getSupportedScalingRange() const
{
	// H3 resolution, any resolution smaller than that is not correctly supported
	static constexpr Point minResolution = heroes3Resolution;
	// arbitrary limit on *downscaling*. Allow some downscaling, if requested by user. Should be generally limited to 100+ for all but few devices
	static constexpr double minimalScaling = 50;

	Point availableResolution = getAvailableResolution();

	double maximalScalingWidth = 100.0 * availableResolution.x / minResolution.x;
	double maximalScalingHeight = 100.0 * availableResolution.y / minResolution.y;
	double maximalScaling = std::min(maximalScalingWidth, maximalScalingHeight);

	return { minimalScaling, maximalScaling };
}

Rect ScreenHandler::convertLogicalPointsToWindow(const Rect & input) const
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	// SDL_GetRenderScale no longer reflects the logical presentation in SDL3, so let the
	// renderer convert - interface coordinates have to be in its (upscaled) space first.
	int scaling = getScalingFactor();

	float x0;
	float y0;
	float x1;
	float y1;

	SDL_RenderCoordinatesToWindow(renderer, input.x * scaling, input.y * scaling, &x0, &y0);
	SDL_RenderCoordinatesToWindow(renderer, (input.x + input.w) * scaling, (input.y + input.h) * scaling, &x1, &y1);

	Rect result;
	result.x = x0;
	result.y = y0;
	result.w = x1 - x0;
	result.h = y1 - y0;

	return result;
}

int ScreenHandler::getInterfaceScalingPercentage() const
{
	auto [minimalScaling, maximalScaling] = getSupportedScalingRange();

	int userScaling = settings["video"]["resolution"]["scaling"].Integer();

	if (userScaling == 0) // autodetection
	{
#ifdef VCMI_MOBILE
		// for mobiles - stay at maximum scaling unless we have large screen
		// might be better to check screen DPI / physical dimensions, but way more complex, and may result in different edge cases, e.g. chromebooks / tv's
		int preferredMinimalScaling = 200;
#else
		// for PC - avoid downscaling if possible
		int preferredMinimalScaling = 100;
#endif
		// prefer a little below maximum - to give space for extended UI
		int preferredMaximalScaling = maximalScaling * 10 / 12;
		userScaling = std::max(std::min(maximalScaling, preferredMinimalScaling), preferredMaximalScaling);
	}

	int scaling = std::clamp(userScaling, minimalScaling, maximalScaling);
	return scaling;
}

float ScreenHandler::getPixelDensity() const
{
#ifdef VCMI_MOBILE
	return 1.0f;
#else
	float density = mainWindow ? SDL_GetWindowPixelDensity(mainWindow) : 0.0f;
	return density > 0.0f ? density : 1.0f;
#endif
}

Point ScreenHandler::getAvailableResolution() const
{
	Point renderResolution = getRenderResolution();
	float density = getPixelDensity();
	Point windowResolution(std::lround(renderResolution.x / density), std::lround(renderResolution.y / density));

	double reservedAreaWidth = settings["video"]["reservedWidth"].Float();
	if(windowResolution.x < windowResolution.y) // reserved in portrait mode
		return Point(windowResolution.x, windowResolution.y * (1 - reservedAreaWidth));
	return Point(windowResolution.x * (1 - reservedAreaWidth), windowResolution.y);
}

Point ScreenHandler::getPreferredLogicalResolution() const
{
	int scaling = getInterfaceScalingPercentage();
	Point logicalResolution = getAvailableResolution() * 100.0 / scaling;

	// a window smaller than this in one axis keeps that axis at the limit, while the other
	// still follows the window - so the map gains space instead of the view being refused
	logicalResolution.x = std::max(logicalResolution.x, heroes3Resolution.x);
	logicalResolution.y = std::max(logicalResolution.y, heroes3Resolution.y);

	return logicalResolution;
}

int ScreenHandler::getScalingFactor() const
{
	switch (upscalingFilter)
	{
		case EUpscalingFilter::NONE: return 1;
		case EUpscalingFilter::XBRZ_2:
		case EUpscalingFilter::XBRZ_2_RCAS: return 2;
		case EUpscalingFilter::XBRZ_3:
		case EUpscalingFilter::XBRZ_3_RCAS: return 3;
		case EUpscalingFilter::XBRZ_4:
		case EUpscalingFilter::XBRZ_4_RCAS: return 4;
	}

	throw std::runtime_error("invalid upscaling filter");
}

bool ScreenHandler::isSharpeningEnabled() const
{
	switch (upscalingFilter)
	{
		case EUpscalingFilter::XBRZ_2_RCAS:
		case EUpscalingFilter::XBRZ_3_RCAS:
		case EUpscalingFilter::XBRZ_4_RCAS:
			return true;
		default:
			return false;
	}
}

float ScreenHandler::getSharpeningStrength() const
{
	return settings["video"]["upscalingFilterSharpness"].Float();
}

Point ScreenHandler::getLogicalResolution() const
{
	return Point(screen->w, screen->h) / getScalingFactor();
}

Point ScreenHandler::getRenderResolution() const
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	assert(renderer != nullptr);

	Point result;
	// not the "current" size - that one reports the letterboxed logical area, not the window
	SDL_GetRenderOutputSize(renderer, &result.x, &result.y);

	return result;
}

Point ScreenHandler::getPreferredWindowResolution() const
{
	if (getPreferredWindowMode() == EWindowMode::FULLSCREEN_BORDERLESS_WINDOWED)
	{
		SDL_Rect bounds;
		if (SDL_GetDisplayBounds(displayIndexToID(getPreferredDisplayIndex()), &bounds))
			return Point(bounds.w, bounds.h);
	}

	const JsonNode & video = settings["video"];
	int width = video["resolution"]["width"].Integer();
	int height = video["resolution"]["height"].Integer();

	return Point(width, height);
}

int ScreenHandler::getPreferredDisplayIndex() const
{
#ifdef VCMI_MOBILE
	// Assuming no multiple screens on Android / ios?
	return 0;
#else
	if (mainWindow != nullptr)
	{
		int result = displayIDToIndex(SDL_GetDisplayForWindow(mainWindow));
		if (result >= 0)
			return result;
	}

	return settings["video"]["displayIndex"].Integer();
#endif
}

EWindowMode ScreenHandler::getPreferredWindowMode() const
{
#ifdef VCMI_MOBILE
	// On Android / ios game will always render to screen size
	return EWindowMode::FULLSCREEN_BORDERLESS_WINDOWED;
#else
	const JsonNode & video = settings["video"];
	bool fullscreen = video["fullscreen"].Bool() && !settings["session"]["manualBattle"].Bool();
	bool realFullscreen = settings["video"]["realFullscreen"].Bool();

	if (!fullscreen)
		return EWindowMode::WINDOWED;

	if (realFullscreen)
		return EWindowMode::FULLSCREEN_EXCLUSIVE;
	else
		return EWindowMode::FULLSCREEN_BORDERLESS_WINDOWED;
#endif
}

/// Fills in the metadata SDL3 uses for OS integration (About dialogs, window manager
/// tooltips, crash reporters, etc). Must run before SDL_Init to take effect everywhere.
static void setApplicationMetadata()
{
	const char * appIdentifier = VCMIDirs::appIdentifier().c_str();

	SDL_SetAppMetadata(GameConstants::VCMI_PROJECT_NAME, GameConstants::VCMI_VERSION, appIdentifier);

	auto time = std::time(nullptr);
	std::tm tm = vstd::safeLocalTime(time);
	std::string copyright = "Copyright (C) 2007-" + std::to_string(tm.tm_year + 1900) + " VCMI dev team";
	std::string version = std::string("VCMI ") + GameConstants::VCMI_VERSION;

	SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, GameConstants::VCMI_PROJECT_NAME);
	SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING, version.c_str());
	SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING, appIdentifier);
	SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_CREATOR_STRING, "VCMI Team");
	SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_COPYRIGHT_STRING, copyright.c_str());
	SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_URL_STRING, "https://vcmi.eu");
	SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING, "game");
}

ScreenHandler::ScreenHandler()
	: mapCompositor(std::make_unique<MapLayerCompositor>())
{
	setApplicationMetadata();

	// NOTE: SDL3 is always per-monitor DPI aware, so the Windows-specific
	// SDL_HINT_WINDOWS_DPI_AWARENESS of SDL2 has no equivalent here
	if(settings["video"]["allowPortrait"].Bool())
		SDL_SetHint(SDL_HINT_ORIENTATIONS, "Portrait PortraitUpsideDown LandscapeLeft LandscapeRight");
	else
		SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");

#ifdef VCMI_IOS
	if(!settings["general"]["ignoreMuteSwitch"].Bool())
		SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "AVAudioSessionCategoryAmbient");
#endif

	if(!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD))
	{
		logGlobal->error("Something was wrong: %s", SDL_GetError());
		exit(-1);
	}

	const auto & logCallback = [](void * userdata, int category, SDL_LogPriority priority, const char * message)
	{
		logGlobal->debug("SDL(category %d; priority %d) %s", category, priority, message);
	};

	SDL_SetLogOutputFunction(logCallback, nullptr);

#ifdef VCMI_ANDROID
	// manually setting egl pixel format, as a possible solution for sdl2<->android problem
	// https://bugzilla.libsdl.org/show_bug.cgi?id=2291
	SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 5);
	SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 6);
	SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 5);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
#endif // VCMI_ANDROID

	validateSettings();
	recreateWindowAndScreenBuffers();
}

void ScreenHandler::recreateWindowAndScreenBuffers()
{
	destroyScreenBuffers();

	if(mainWindow == nullptr)
		initializeWindow();
	else
		updateWindowState();

	initializeScreenBuffers();

	if(!settings["session"]["headless"].Bool() && settings["general"]["notifications"].Bool())
	{
		NotificationHandler::init(mainWindow);
	}
}

void ScreenHandler::updateWindowState()
{
#ifndef VCMI_MOBILE
	int displayIndex = getPreferredDisplayIndex();

	switch(getPreferredWindowMode())
	{
		case EWindowMode::FULLSCREEN_EXCLUSIVE:
		{
			// for some reason, VCMI fails to switch from FULLSCREEN_BORDERLESS_WINDOWED to FULLSCREEN_EXCLUSIVE directly
			// Switch to windowed mode first to avoid this bug
			SDL_SetWindowFullscreen(mainWindow, false);

			SDL_DisplayID displayID = displayIndexToID(displayIndex);
			Point resolution = getPreferredWindowResolution();

			SDL_DisplayMode mode;
			if (SDL_GetClosestFullscreenDisplayMode(displayID, resolution.x, resolution.y, 0.0f, false, &mode))
				SDL_SetWindowFullscreenMode(mainWindow, &mode);

			SDL_SetWindowPosition(mainWindow, SDL_WINDOWPOS_UNDEFINED_DISPLAY(displayID), SDL_WINDOWPOS_UNDEFINED_DISPLAY(displayID));
			SDL_SetWindowFullscreen(mainWindow, true);

			break;
		}
		case EWindowMode::FULLSCREEN_BORDERLESS_WINDOWED:
		{
			SDL_DisplayID displayID = displayIndexToID(displayIndex);
			// a null fullscreen mode means borderless fullscreen at desktop resolution
			SDL_SetWindowFullscreenMode(mainWindow, nullptr);
			SDL_SetWindowPosition(mainWindow, SDL_WINDOWPOS_UNDEFINED_DISPLAY(displayID), SDL_WINDOWPOS_UNDEFINED_DISPLAY(displayID));
			SDL_SetWindowFullscreen(mainWindow, true);
			break;
		}
		case EWindowMode::WINDOWED:
		{
			Point resolution = getPreferredWindowResolution();
			SDL_SetWindowFullscreen(mainWindow, false);
			SDL_SetWindowSize(mainWindow, resolution.x, resolution.y);
			break;
		}
	}

	// SDL3 applies these asynchronously on some backends, so the caller would size the
	// screen buffers for the previous window - letterboxing them into the new one
	SDL_SyncWindow(mainWindow);
#endif
}

void ScreenHandler::initializeWindow()
{
	mainWindow = createWindow();

	if(mainWindow == nullptr)
	{
		const char * error = SDL_GetError();
		Point dimensions = getPreferredWindowResolution();

		std::string messagePattern = "Failed to create SDL Window of size %d x %d. Reason: %s";
		std::string message = boost::str(boost::format(messagePattern) % dimensions.x % dimensions.y % error);

		handleFatalError(message, true);
	}

	// create first available renderer if no preferred one is set
	std::string preferredDriver = getPreferredRenderingDriver();
	GpuResources::get().setRenderer(SDL_CreateRenderer(mainWindow, preferredDriver.empty() ? nullptr : preferredDriver.c_str()));

	if(GpuResources::get().renderer() == nullptr)
	{
		const char * error = SDL_GetError();
		std::string messagePattern = "Failed to create SDL renderer. Reason: %s";
		std::string message = boost::str(boost::format(messagePattern) % error);
		handleFatalError(message, true);
	}

	SDL_SetRenderVSync(GpuResources::get().renderer(), settings["video"]["vsync"].Bool() ? 1 : SDL_RENDERER_VSYNC_DISABLED);

	selectUpscalingFilter();
	selectDownscalingFilter();

	logGlobal->info("Created renderer %s", SDL_GetRendererName(GpuResources::get().renderer()));
}

EUpscalingFilter ScreenHandler::loadUpscalingFilter() const
{
	static const std::map<std::string, EUpscalingFilter> upscalingFilterTypes =
	{
		{"auto", EUpscalingFilter::AUTO },
		{"none", EUpscalingFilter::NONE },
		{"xbrz2", EUpscalingFilter::XBRZ_2 },
		{"xbrz2rcas", EUpscalingFilter::XBRZ_2_RCAS },
		{"xbrz3", EUpscalingFilter::XBRZ_3 },
		{"xbrz3rcas", EUpscalingFilter::XBRZ_3_RCAS },
		{"xbrz4", EUpscalingFilter::XBRZ_4 },
		{"xbrz4rcas", EUpscalingFilter::XBRZ_4_RCAS }
	};

	auto filterName = settings["video"]["upscalingFilter"].String();
	auto filter = upscalingFilterTypes.count(filterName) ? upscalingFilterTypes.at(filterName) : EUpscalingFilter::AUTO;

	if (filter != EUpscalingFilter::AUTO)
		return filter;

	// else - autoselect
	Point outputResolution = getRenderResolution();
	Point logicalResolution = getPreferredLogicalResolution();

	float scaleX = static_cast<float>(outputResolution.x) / logicalResolution.x;
	float scaleY = static_cast<float>(outputResolution.x) / logicalResolution.x;
	float scaling = std::min(scaleX, scaleY);
	int systemMemoryMb = SDL_GetSystemRAM();

	if (scaling <= 1.001f)
		return EUpscalingFilter::NONE; // running at original resolution or even lower than that - no need for xbrz

	if (systemMemoryMb <= 4096)
		return EUpscalingFilter::NONE; // xbrz2 may use ~1.0 - 1.5 Gb of RAM and has notable CPU cost - avoid on low-spec hardware

	// Only using xbrz2 for autoselection.
	// Higher options may have high system requirements and should be only selected explicitly by player
	return EUpscalingFilter::XBRZ_2;
}

void ScreenHandler::selectUpscalingFilter()
{
	upscalingFilter	= loadUpscalingFilter();
	logGlobal->debug("Selected upscaling filter %d", static_cast<int>(upscalingFilter));
}

void ScreenHandler::selectDownscalingFilter()
{
	// SDL3 replaced the global SDL_HINT_RENDER_SCALE_QUALITY hint with a per-renderer default
	static const std::map<std::string, SDL_ScaleMode> scaleModes =
	{
		{"nearest", SDL_SCALEMODE_NEAREST },
		{"linear",  SDL_SCALEMODE_LINEAR },
		{"best",    SDL_SCALEMODE_LINEAR }
	};

	auto filterName = settings["video"]["downscalingFilter"].String();
	auto scaleMode = scaleModes.count(filterName) ? scaleModes.at(filterName) : SDL_SCALEMODE_LINEAR;

	SDL_SetDefaultTextureScaleMode(GpuResources::get().renderer(), scaleMode);
	logGlobal->debug("Selected downscaling filter %s", filterName);
}

void ScreenHandler::initializeScreenBuffers()
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	auto logicalSize = getPreferredLogicalResolution() * getScalingFactor();
	SDL_SetRenderLogicalPresentation(renderer, logicalSize.x, logicalSize.y, SDL_LOGICAL_PRESENTATION_LETTERBOX);

	screen = SDL_CreateSurface(logicalSize.x, logicalSize.y, SDL_PIXELFORMAT_ARGB8888);
	if(nullptr == screen)
	{
		logGlobal->error("Unable to create surface %dx%d with %d bpp: %s", logicalSize.x, logicalSize.y, 32, SDL_GetError());
		throw std::runtime_error("Unable to create surface");
	}
	//No blending for screen itself. Required for proper cursor rendering.
	SDL_SetSurfaceBlendMode(screen, SDL_BLENDMODE_NONE);

	screenTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, logicalSize.x, logicalSize.y);
	GpuResources::get().noteTextureCreated(screenTexture, TextureStatCategory::SCREEN);

	if(nullptr == screenTexture)
	{
		logGlobal->error("Unable to create screen texture");
		logGlobal->error(SDL_GetError());
		throw std::runtime_error("Unable to create screen texture");
	}

	initializeLayerTextures(logicalSize);
	buffersRenderResolution = getRenderResolution();

	clearScreen();
}

SDL_Window * ScreenHandler::createWindowImpl(Point dimensions, uint64_t flags, bool center)
{
	SDL_DisplayID displayID = displayIndexToID(getPreferredDisplayIndex());
	int positionFlags = center ? SDL_WINDOWPOS_CENTERED_DISPLAY(displayID) : SDL_WINDOWPOS_UNDEFINED_DISPLAY(displayID);

	// unlike SDL2, SDL3 rejects a window of zero size even in fullscreen modes
	if (dimensions.x <= 0 || dimensions.y <= 0)
	{
		SDL_Rect bounds;
		if (SDL_GetDisplayBounds(displayID, &bounds))
			dimensions = Point(bounds.w, bounds.h);
		else
			dimensions = heroes3Resolution;
	}

	// SDL3 no longer takes the position on creation, it has to be applied afterwards
	SDL_Window * result = SDL_CreateWindow(GameConstants::VCMI_PROJECT_NAME_VERSIONED, dimensions.x, dimensions.y, flags);

	if (result != nullptr)
		SDL_SetWindowPosition(result, positionFlags, positionFlags);

	return result;
}

SDL_Window * ScreenHandler::createWindow()
{
#ifndef VCMI_MOBILE
	Point dimensions = getPreferredWindowResolution();

	switch(getPreferredWindowMode())
	{
		// without SDL_WINDOW_HIGH_PIXEL_DENSITY a Retina display gets a point-sized framebuffer
		// that the OS upscales, which blurs text even with xBRZ upscaling
		case EWindowMode::FULLSCREEN_EXCLUSIVE:
			return createWindowImpl(dimensions, SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY, false);

		case EWindowMode::FULLSCREEN_BORDERLESS_WINDOWED:
			// with no fullscreen mode set, SDL_WINDOW_FULLSCREEN is borderless at desktop resolution
			return createWindowImpl(Point(), SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY, false);

		case EWindowMode::WINDOWED:
			return createWindowImpl(dimensions, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, true);

		default:
			return nullptr;
	}
#endif

#ifdef VCMI_IOS
	SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "1");
	SDL_SetHint(SDL_HINT_RETURN_KEY_HIDES_IME, "1");

	uint64_t windowFlags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIGH_PIXEL_DENSITY;
	SDL_Window * result = createWindowImpl(Point(), windowFlags | SDL_WINDOW_METAL, false);

	if(result != nullptr)
		return result;

	logGlobal->warn("Metal unavailable, using OpenGLES");
	return createWindowImpl(Point(), windowFlags, false);
#endif

#ifdef VCMI_ANDROID
	// without the fullscreen flag SDL reports the window as leaving fullscreen once it is
	// created, and its Android backend answers that by showing the system bars again
	return createWindowImpl(Point(), SDL_WINDOW_RESIZABLE | SDL_WINDOW_FULLSCREEN, false);
#endif
}

bool ScreenHandler::onScreenResize(bool keepWindowResolution)
{
	if (keepWindowResolution)
	{
		// SDL reports one window change as up to two events, so the second one asks to rebuild
		// buffers that already match the window - doing so would only flicker
		if (screen != nullptr && getRenderResolution() == buffersRenderResolution)
			return false;

		// the stored resolution is the windowed one in points, as SDL_CreateWindow takes it,
		// so neither a fullscreen window nor the render size in pixels may overwrite it
		if (getPreferredWindowMode() == EWindowMode::WINDOWED)
		{
			Point res;
			SDL_GetWindowSize(mainWindow, &res.x, &res.y);

			Settings video = settings.write["video"];
			video["resolution"]["width"].Integer() = res.x;
			video["resolution"]["height"].Integer() = res.y;
		}

		// Only recreate buffers (no window changes!)
		destroyScreenBuffers();
		initializeScreenBuffers();
	}
	else
	{
		// Apply settings change (may resize window / change fullscreen)
		recreateWindowAndScreenBuffers();
	}

	return true;
}

void ScreenHandler::validateSettings()
{
#ifndef VCMI_MOBILE
	{
		int displayIndex = settings["video"]["displayIndex"].Integer();
		int displaysCount = 0;
		SDL_free(SDL_GetDisplays(&displaysCount));

		if (displayIndex >= displaysCount)
		{
			Settings writer = settings.write["video"]["displayIndex"];
			writer->Float() = 0;
		}
	}

	if (getPreferredWindowMode() == EWindowMode::WINDOWED)
	{
		//we only check that our desired window size fits on screen
		int displayIndex = getPreferredDisplayIndex();
		Point resolution = getPreferredWindowResolution();

		const SDL_DisplayMode * mode = SDL_GetDesktopDisplayMode(displayIndexToID(displayIndex));

		if (mode != nullptr)
		{
			if(resolution.x > mode->w || resolution.y > mode->h)
			{
				Settings writer = settings.write["video"]["resolution"];
				writer["width"].Float() = mode->w;
				writer["height"].Float() = mode->h;
			}
		}
	}

	if (getPreferredWindowMode() == EWindowMode::FULLSCREEN_EXCLUSIVE)
	{
		auto legalOptions = getSupportedResolutions();
		Point selectedResolution = getPreferredWindowResolution();

		if(!vstd::contains(legalOptions, selectedResolution))
		{
			// resolution selected for fullscreen mode is not supported by display
			// try to find current display resolution and use it instead as "reasonable default"
			const SDL_DisplayMode * mode = SDL_GetDesktopDisplayMode(displayIndexToID(getPreferredDisplayIndex()));

			if (mode != nullptr)
			{
				Settings writer = settings.write["video"]["resolution"];
				writer["width"].Float() = mode->w;
				writer["height"].Float() = mode->h;
			}
		}
	}
#endif
}

std::string ScreenHandler::getPreferredRenderingDriver() const
{
	std::string result;
	const JsonNode & video = settings["video"];

	int driversCount = SDL_GetNumRenderDrivers();
	std::string preferredDriverName = video["driver"].String();

	logGlobal->info("Found %d render drivers", driversCount);

	for(int it = 0; it < driversCount; it++)
	{
		const char * driver = SDL_GetRenderDriver(it);
		if (driver != nullptr)
		{
			std::string driverName(driver);

			if(!preferredDriverName.empty() && driverName == preferredDriverName)
			{
				result = driverName;
				logGlobal->info("\t%s (active)", driverName);
			}
			else
				logGlobal->info("\t%s", driverName);
		}
		else
			logGlobal->info("\t(error)");
	}
	return result;
}

void ScreenHandler::destroyScreenBuffers()
{
	if(nullptr != screen)
	{
		SDL_DestroySurface(screen);
		screen = nullptr;
	}

	if(nullptr != screenTexture)
	{
		SDL_DestroyTexture(screenTexture);
		screenTexture = nullptr;
	}

	if(nullptr != screenTarget)
	{
		SDL_DestroyTexture(screenTarget);
		screenTarget = nullptr;
	}

	for(SDL_Texture *& layer : layerTextures)
	{
		if(nullptr != layer)
		{
			SDL_DestroyTexture(layer);
			layer = nullptr;
		}
	}

	// the layers are gone, so a canvas handed out for one of them would draw nowhere
	gpuRenderingSupported = false;
}

void ScreenHandler::clearLayer(size_t index)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	// the bottom layer is what everything else is composited onto, so it stays opaque;
	// the layers above it must start transparent to let it show through
	const bool bottom = index == 0;

	SDL_SetRenderTarget(renderer, layerTextures[index]);
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, bottom ? 255 : 0);
	SDL_RenderClear(renderer);
}

void ScreenHandler::initializeLayerTextures(const Point & logicalSize)
{
	// whatever was registered referred to canvases sized for the previous resolution
	presentedCanvases = {};

	SDL_Renderer * renderer = GpuResources::get().renderer();

	// The software driver supports render targets too, but rasterizes them on the CPU -
	// going through textures there is slower than the surface blitting it would replace.
	const std::string driver = SDL_GetRendererName(renderer);
	if(driver == "software")
	{
		logGlobal->info("Software renderer in use - keeping the surface rendering path");
		return;
	}

	// every SDL3 renderer can render to a texture, so unlike SDL2 there is nothing to probe for
	for(size_t i = 0; i < layerTextures.size(); ++i)
	{
		layerTextures[i] = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, logicalSize.x, logicalSize.y);
		GpuResources::get().noteTextureCreated(layerTextures[i], TextureStatCategory::SCREEN);

		if(nullptr == layerTextures[i])
		{
			logGlobal->error("Unable to create render target for GPU layer %d: %s", static_cast<int>(i), SDL_GetError());
			return;
		}

		SDL_SetTextureBlendMode(layerTextures[i], i == 0 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
		clearLayer(i);
	}

	SDL_SetRenderTarget(renderer, nullptr);

	// the layers are drawn first and the software screen is blended over them, so the screen
	// texture must stop being opaque for them to show through its transparent holes
	SDL_SetTextureBlendMode(screenTexture, SDL_BLENDMODE_BLEND);

	screenTarget = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, logicalSize.x, logicalSize.y);
	GpuResources::get().noteTextureCreated(screenTarget, TextureStatCategory::SCREEN);

	if(nullptr == screenTarget)
	{
		logGlobal->error("Unable to create the screen render target: %s", SDL_GetError());
		return;
	}

	// composited over the layers, so it must blend and start out fully transparent
	SDL_SetTextureBlendMode(screenTarget, SDL_BLENDMODE_BLEND);
	SDL_SetRenderTarget(renderer, screenTarget);
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);
	SDL_SetRenderTarget(renderer, nullptr);

	gpuRenderingSupported = true;
	logGlobal->info("GPU rendering enabled, using driver '%s'", driver);
}

void ScreenHandler::destroyWindow()
{
	if(nullptr != GpuResources::get().renderer())
	{
		presentedCanvases = {};
		// 着色器和采样器属于渲染器的 GPU 设备，必须赶在渲染器之前释放
		mapCompositor->release();
		GpuResources::get().destroyRenderer();
	}

	if(nullptr != mainWindow)
	{
		SDL_DestroyWindow(mainWindow);
		mainWindow = nullptr;
	}
}

ScreenHandler::~ScreenHandler()
{
	if(settings["general"]["notifications"].Bool())
		NotificationHandler::destroy();

	destroyScreenBuffers();
	destroyWindow();
	SDL_Quit();
}

void ScreenHandler::clearScreen()
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
	SDL_RenderClear(renderer);
	SDL_RenderPresent(renderer);
}

Canvas ScreenHandler::getScreenCanvas() const
{
	if(isGpuRenderingEnabled())
		return Canvas::createFromRenderTarget(screenTarget, getLogicalResolution(), CanvasScalingPolicy::AUTO);

	return Canvas::createFromSurface(screen, CanvasScalingPolicy::AUTO);
}

bool ScreenHandler::isGpuRenderingEnabled() const
{
	// no GPU path with the software driver, nor with a colour scheme - that needs a shader
	return gpuRenderingSupported && colorScheme == ColorScheme::NONE;
}

Canvas ScreenHandler::getLayerCanvas(GpuRenderLayer layer)
{
	const size_t index = static_cast<size_t>(layer);

	layerActive.at(index) = true;
	layerReleasedMask &= ~(1u << index);

	// this layer is drawn the ordinary way from now on
	presentedCanvases.at(index) = PresentedCanvas{};

	return Canvas::createFromRenderTarget(layerTextures.at(index), getLogicalResolution(), CanvasScalingPolicy::AUTO);
}

void ScreenHandler::releaseLayer(GpuRenderLayer layer)
{
	layerReleasedMask |= 1u << static_cast<size_t>(layer);
}

void ScreenHandler::clearReleasedLayers()
{
	// Windows are deactivated when closed and when merely covered, so this runs before the
	// redraw and getLayerCanvas() takes the request back if the owner draws again.
	const uint32_t released = layerReleasedMask.exchange(0);

	if(released == 0)
		return;

	for(size_t i = 0; i < layerTextures.size(); ++i)
	{
		if(!layerTextures[i] || (released & (1u << i)) == 0)
			continue;

		clearLayer(i);
		layerActive[i] = false;
	}

	SDL_SetRenderTarget(GpuResources::get().renderer(), nullptr);
}

/// 建一张透明的渲染目标纹理，失败时返回空
static SDL_Texture * createClearRenderTarget(const Point & pixels)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();
	SDL_Texture * target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, pixels.x, pixels.y);
	GpuResources::get().noteTextureCreated(target, TextureStatCategory::TARGET);

	if(!target)
	{
		logGlobal->error("Failed to create %dx%d render target: %s - falling back to software", pixels.x, pixels.y, SDL_GetError());
		return nullptr;
	}

	SDL_SetTextureBlendMode(target, SDL_BLENDMODE_BLEND);

	// a fresh render target holds undefined contents - start it transparent so that
	// blending the first sprites onto it produces the same result as the surface path
	SDL_Texture * previousTarget = SDL_GetRenderTarget(renderer);
	SDL_SetRenderTarget(renderer, target);
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);
	SDL_SetRenderTarget(renderer, previousTarget);
	return target;
}

Canvas ScreenHandler::createOffscreenCanvas(const Point & size, int detail) const
{
	// the software driver rasterizes a render target on the CPU, which is slower than the
	// surface blitting it would replace - the same reason the layers stay on surfaces there
	if(!isGpuRenderingEnabled())
		return Canvas(size, CanvasScalingPolicy::AUTO);

	SDL_Texture * target = createClearRenderTarget(size * getScalingFactor() * detail);
	if(!target)
		return Canvas(size, CanvasScalingPolicy::AUTO);

	return Canvas::createOwningRenderTarget(target, size, CanvasScalingPolicy::AUTO, detail);
}

Canvas ScreenHandler::createScreenPixelCanvas(const Point & size, int imageDetail) const
{
	if(!isGpuRenderingEnabled())
		return Canvas(size, CanvasScalingPolicy::AUTO);

	// 整帧（逻辑分辨率 × 界面倍数）在窗口上留边后实际占的矩形（物理像素）。逻辑显示区跟着渲染目标走，要在窗口上问
	SDL_Renderer * renderer = GpuResources::get().renderer();
	SDL_Texture * previousTarget = SDL_GetRenderTarget(renderer);
	SDL_SetRenderTarget(renderer, nullptr);
	int frameWidth = 0;
	int frameHeight = 0;
	SDL_RendererLogicalPresentation presentation = SDL_LOGICAL_PRESENTATION_DISABLED;
	SDL_GetRenderLogicalPresentation(renderer, &frameWidth, &frameHeight, &presentation);
	SDL_FRect presented = {0.0f, 0.0f, 0.0f, 0.0f};
	SDL_GetRenderLogicalPresentationRect(renderer, &presented);
	SDL_SetRenderTarget(renderer, previousTarget);

	// 问不到（没设逻辑显示区）就按界面倍数建，同普通画布
	const bool known = frameWidth > 0 && frameHeight > 0 && presented.w > 0.0f && presented.h > 0.0f;

	// 一个逻辑点在窗口上合几个像素（横竖可能差一点：SDL 留边时把宽度取了整）
	const float scaleX = known ? presented.w / static_cast<float>(frameWidth) * static_cast<float>(getScalingFactor()) : static_cast<float>(getScalingFactor());
	const float scaleY = known ? presented.h / static_cast<float>(frameHeight) * static_cast<float>(getScalingFactor()) : static_cast<float>(getScalingFactor());
	const Point pixels(std::max(1, static_cast<int>(std::lround(size.x * scaleX))), std::max(1, static_cast<int>(std::lround(size.y * scaleY))));

	SDL_Texture * target = createClearRenderTarget(pixels);
	if(!target)
		return Canvas(size, CanvasScalingPolicy::AUTO);

	return Canvas::createOwningScreenPixelTarget(target, size, pixels, imageDetail);
}

int ScreenHandler::maxOffscreenCanvasSize() const
{
	if(!isGpuRenderingEnabled())
		return INT_MAX;

	SDL_PropertiesID properties = SDL_GetRendererProperties(GpuResources::get().renderer());
	return static_cast<int>(SDL_GetNumberProperty(properties, SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0));
}

void ScreenHandler::updateScreenTexture()
{
	// A window change SDL applied late leaves the buffers sized for the previous window,
	// which the renderer then letterboxes into the current one. Events alone do not catch
	// every such case, so the size is reconciled once per frame instead.
	if(screen != nullptr && getRenderResolution() != buffersRenderResolution)
	{
		ENGINE->onScreenResize(true, true);
		return;
	}

	// windows drew straight into screenTarget, so there is no surface to upload
	if(isGpuRenderingEnabled())
		return;

	if(colorScheme == ColorScheme::NONE)
	{
		SDL_UpdateTexture(screenTexture, nullptr, screen->pixels, screen->pitch);
		return;
	}

	SDL_Surface * screenScheme = SDL_DuplicateSurface(screen);
	if(colorScheme == ColorScheme::GRAYSCALE)
		CSDL_Ext::convertToGrayscale(screenScheme, Rect(0, 0, screen->w, screen->h));
	else if(colorScheme == ColorScheme::H2_SCHEME)
		CSDL_Ext::convertToH2Scheme(screenScheme, Rect(0, 0, screen->w, screen->h));
	SDL_UpdateTexture(screenTexture, nullptr, screenScheme->pixels, screenScheme->pitch);
	SDL_DestroySurface(screenScheme);
}

void ScreenHandler::flushRenderCommands()
{
	SDL_FlushRenderer(GpuResources::get().renderer());
}

void ScreenHandler::presentFromCanvas(GpuRenderLayer layer, const Canvas & source, const std::vector<PresentedRegion> & regions)
{
	const size_t index = static_cast<size_t>(layer);

	PresentedCanvas & presented = presentedCanvases.at(index);

	presented.source = source.getRenderTargetTexture();
	presented.regions = presented.source ? regions : std::vector<PresentedRegion>{};

	// 单层登记：清掉上一次 presentMapLayers() 留下的其余图层，source 本身就是完整画面
	presented.objects = nullptr;
	presented.sway = nullptr;
	presented.overlay = nullptr;
	presented.waterMask = nullptr;
	presented.windMask = nullptr;
	presented.relief = nullptr;
	presented.splat = nullptr;
	presented.decorations = nullptr;

	// What is registered here is drawn instead of the layer, so the layer has to stop being
	// composited - otherwise whatever it held last stays on screen on top of it. Only while it is
	// still active, so that this does not clear an already empty layer every frame.
	if(layerActive.at(index))
		releaseLayer(layer);
}

void ScreenHandler::clearPresentedCanvas(GpuRenderLayer layer)
{
	presentedCanvases.at(static_cast<size_t>(layer)) = PresentedCanvas{};

	// 地图缓存的画布马上要换掉，合成器里绑着它们的渲染状态也就作废了
	if(layer == GpuRenderLayer::MAP)
		mapCompositor->forgetInputs();
}

void ScreenHandler::setMapDepthField(const std::vector<uint8_t> & distances, const Point & size)
{
	mapCompositor->setDepthField(distances, size);
}

void ScreenHandler::setMapVegetationField(const std::vector<uint8_t> & rgba, const Point & size)
{
	mapCompositor->setVegetationField(rgba, size);
}

void ScreenHandler::startMapBirdFlock(float x, float y, float directionX, float directionY)
{
	mapCompositor->startBirdFlock(x, y, directionX, directionY);
}

void ScreenHandler::setMapAtmosphereField(const std::vector<uint8_t> & rgba, const Point & size)
{
	mapCompositor->setAtmosphereField(rgba, size);
}

void ScreenHandler::setMapTerrainField(const std::vector<uint8_t> & rgba, const Point & size)
{
	mapCompositor->setTerrainField(rgba, size);
}

void ScreenHandler::setMapTerrainMaterials(const std::vector<uint8_t> & png)
{
	mapCompositor->setTerrainMaterials(png);
}

void ScreenHandler::setMapRiverField(const std::vector<uint8_t> & rgba, const std::vector<uint8_t> & second, const Point & size, int texelsPerTile, float acrossTiles)
{
	mapCompositor->setRiverField(rgba, second, size, texelsPerTile, acrossTiles);
}

void ScreenHandler::setMapRiverStrip(const std::vector<uint8_t> & png, const std::vector<uint8_t> & flowPng)
{
	mapCompositor->setRiverStrip(png, flowPng);
}

void ScreenHandler::setMapDayProgress(int day, std::optional<float> dayProgress)
{
	mapCompositor->setDayProgress(day, dayProgress);
}

void ScreenHandler::setMapObjectEffects(const MapObjectEffects & effects)
{
	mapCompositor->setObjectEffects(effects);
}

void ScreenHandler::setMapFogField(const std::vector<uint8_t> & rgba, const Point & size)
{
	mapCompositor->setFogField(rgba, size);
}

void ScreenHandler::setCurtain(const ScreenCurtain & newCurtain)
{
	curtain = newCurtain;
}

void ScreenHandler::setMapUnderground(bool underground)
{
	mapCompositor->setUnderground(underground);
}

/// presentMapLayers() 登记的大地图图层，整理成合成器要的输入
template<typename Presented>
static MapLayerCompositor::Inputs mapCompositorInputs(const Presented & presented)
{
	MapLayerCompositor::Inputs inputs;
	inputs.ground = presented.source;
	inputs.objects = presented.objects;
	inputs.sway = presented.sway;
	inputs.overlay = presented.overlay;
	inputs.waterMask = presented.waterMask;
	inputs.windMask = presented.windMask;
	inputs.relief = presented.relief;
	inputs.splat = presented.splat;
	inputs.slots = presented.slots;
	inputs.worldOrigin = presented.worldOrigin;
	inputs.slotOrigin = presented.slotOrigin;
	inputs.tileSize = presented.tileSize;
	inputs.viewArea = presented.viewArea;
	inputs.projection = presented.projection;
	return inputs;
}

bool ScreenHandler::isMapLayeringSupported() const
{
	// 着色器建不起来时退回原版单层缓存：分层时覆盖层不画原版迷雾（云由着色器画），没有着色器就会露出迷雾下的地图
	return isGpuRenderingEnabled()
		&& settings["video"]["mapEffects"].Bool()
		&& MapLayerCompositor::isShaderPathAvailable(GpuResources::get().renderer())
		&& !mapCompositor->isShaderBroken();
}

void ScreenHandler::presentMapLayers(const Canvas & ground, const MapLayerSet & layers, const std::vector<PresentedRegion> & regions)
{
	presentFromCanvas(GpuRenderLayer::MAP, ground, regions);

	PresentedCanvas & presented = presentedCanvases.at(static_cast<size_t>(GpuRenderLayer::MAP));
	presented.objects = layers.objects ? layers.objects->getRenderTargetTexture() : nullptr;
	presented.sway = layers.sway ? layers.sway->getRenderTargetTexture() : nullptr;
	presented.overlay = layers.overlay ? layers.overlay->getRenderTargetTexture() : nullptr;
	presented.waterMask = layers.waterMask ? layers.waterMask->getRenderTargetTexture() : nullptr;
	presented.windMask = layers.windMask ? layers.windMask->getRenderTargetTexture() : nullptr;
	presented.relief = layers.relief ? layers.relief->getRenderTargetTexture() : nullptr;
	presented.splat = layers.splat ? layers.splat->getRenderTargetTexture() : nullptr;
	presented.slots = layers.slots;
	presented.worldOrigin = layers.worldOrigin;
	presented.slotOrigin = layers.slotOrigin;
	presented.projection = layers.projection;
	presented.tileSize = layers.tileSize;
	presented.viewArea = layers.viewArea;
	presented.decorations = layers.decorations ? layers.decorations->getRenderTargetTexture() : nullptr;

	// 缺任何一层都没法分层合成，只能不画，免得只显示地面、物件全丢
	if(!presented.objects || !presented.sway || !presented.overlay || !presented.waterMask || !presented.windMask || !presented.relief || !presented.splat)
	{
		logGlobal->error("Map layers are not all GPU render targets - map not drawn this frame");
		presented = PresentedCanvas{};
	}
}

void ScreenHandler::presentScreenTexture()
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	// a layer may still be bound from rendering into it
	SDL_SetRenderTarget(renderer, nullptr);

	{
		GpuResources::get().processPendingTextureDestruction();
	}

	composeFrame();
	ENGINE->cursor().render();
	SDL_RenderPresent(renderer);
}

void ScreenHandler::composeFrame() const
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	// 大地图分层合成要先把水面遮罩缩小成几级小图、把整幅地图画进离屏图再做辉光（见 MapLayerCompositor::prepare），
	// 这些都要切换渲染目标，所以放在往窗口上画任何东西之前
	const PresentedCanvas & map = presentedCanvases[static_cast<size_t>(GpuRenderLayer::MAP)];
	if(map.objects && !map.regions.empty())
		mapCompositor->prepare(renderer, mapCompositorInputs(map), map.regions);
	if(curtain.visible())
	{
		const Point size = getLogicalResolution();
		prepareInkCurtain(renderer, curtain, size.x, size.y);
	}

	// the draw color is left over from whatever was rendered last, and this clear also
	// covers the letterbox bars around the reserved area
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
	SDL_RenderClear(renderer);

	for(size_t i = 0; i < layerTextures.size(); ++i)
	{
		// The canvas registered for this layer comes first, so that whatever the layer itself
		// holds still lands on top of it. This is the copy that would otherwise have been made
		// into the layer in the middle of the frame, where reading a render target makes a tiling
		// GPU resolve it and, on some drivers, stalls every process on the device.
		const PresentedCanvas & presented = presentedCanvases[i];

		// This draw carries the same downscale the layer would have been composited with, so it
		// needs that filter too - nearest drops rows of the map, shifting as the view scrolls.
		SDL_ScaleMode presentedScaleMode = SDL_SCALEMODE_LINEAR;
		if(!presented.regions.empty())
			SDL_GetDefaultTextureScaleMode(renderer, &presentedScaleMode);

		// 大地图分层：地面、静止与摇摆物件、覆盖物和两张遮罩交给合成器，一次画完（含水面、风场特效）
		if(presented.objects && !presented.regions.empty())
		{
			mapCompositor->compose(renderer, mapCompositorInputs(presented), presented.regions, presentedScaleMode);

			// 察看世界的标记：画进透明画布时已是预乘 alpha，按预乘贴上，图标半透明的纸边才不会发暗
			if(presented.decorations)
			{
				SDL_FRect to = CSDL_Ext::toSDLFloat(presented.viewArea);
				SDL_SetTextureBlendMode(presented.decorations, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
				SDL_SetTextureScaleMode(presented.decorations, presentedScaleMode);
				if(!SDL_RenderTexture(renderer, presented.decorations, nullptr, &to))
					logGlobal->error("Failed to compose map decorations: %s", SDL_GetError());
			}
		}
		else
		{
			for(const PresentedRegion & region : presented.regions)
			{
				SDL_SetTextureBlendMode(presented.source, SDL_BLENDMODE_NONE);
				SDL_SetTextureScaleMode(presented.source, presentedScaleMode);

				SDL_FRect from = CSDL_Ext::toSDLFloat(region.source);
				SDL_FRect to = CSDL_Ext::toSDLFloat(region.target);

				if(!SDL_RenderTexture(renderer, presented.source, &from, &to))
					logGlobal->error("Failed to compose a presented canvas region: %s", SDL_GetError());
			}
		}

		if(layerTextures[i] && layerActive[i])
			SDL_RenderTexture(renderer, layerTextures[i], nullptr, nullptr);
	}

	SDL_RenderTexture(renderer, isGpuRenderingEnabled() ? screenTarget : screenTexture, nullptr, nullptr);

	if(curtain.visible())
	{
		const Point size = getLogicalResolution();
		drawInkCurtain(renderer, curtain, size.x, size.y);
	}
}

std::vector<Point> ScreenHandler::getSupportedResolutions() const
{
	int displayID = getPreferredDisplayIndex();
	return getSupportedResolutions(displayID);
}

std::vector<Point> ScreenHandler::getSupportedResolutions( int displayIndex) const
{
	//NOTE: this method is never called on Android/iOS, only on desktop systems

	std::vector<Point> result;

	int modesCount = 0;
	SDL_DisplayMode ** modes = SDL_GetFullscreenDisplayModes(displayIndexToID(displayIndex), &modesCount);

	for (int i = 0; modes && i < modesCount; ++i)
		result.push_back(Point(modes[i]->w, modes[i]->h));

	SDL_free(modes);

	std::ranges::sort(result, [](const auto & left, const auto & right)
	{
		return left.x * left.y < right.x * right.y;
	});

	// erase potential duplicates, e.g. resolutions with different framerate / bits per pixel
	result.erase(std::ranges::unique(result).end(), result.end());

	return result;
}

bool ScreenHandler::hasFocus()
{
	SDL_WindowFlags flags = SDL_GetWindowFlags(mainWindow);
	return flags & SDL_WINDOW_INPUT_FOCUS;
}

void ScreenHandler::flashWindowIfUnfocused()
{
	// SDL window functions are main thread only, but notifications arrive on the network thread
	if(!ENGINE->amIGuiThread())
	{
		ENGINE->dispatchMainThread([](){ ENGINE->screenHandler().flashWindowIfUnfocused(); });
		return;
	}

	if(hasFocus())
		return;

	SDL_FlashWindow(mainWindow, SDL_FLASH_UNTIL_FOCUSED);
}

void ScreenHandler::setColorScheme(ColorScheme scheme)
{
	if(colorScheme == scheme)
		return;

	colorScheme = scheme;

	// this switches the whole client between the GPU and the surface path, so anything
	// already drawn into a layer has to be dropped and repainted from scratch
	for(size_t i = 0; i < layerTextures.size(); ++i)
		releaseLayer(static_cast<GpuRenderLayer>(i));

	ENGINE->windows().totalRedraw();
}

void ScreenHandler::setTaskbarProgress(TaskbarProgress state, float value)
{
	if(!ENGINE->amIGuiThread())
	{
		ENGINE->dispatchMainThread([state, value](){ ENGINE->screenHandler().setTaskbarProgress(state, value); });
		return;
	}

#if SDL_VERSION_ATLEAST(3, 4, 0)
	switch (state)
	{
		case TaskbarProgress::HIDDEN:
			SDL_SetWindowProgressState(mainWindow, SDL_PROGRESS_STATE_NONE);
			break;
		case TaskbarProgress::INDETERMINATE:
			SDL_SetWindowProgressState(mainWindow, SDL_PROGRESS_STATE_INDETERMINATE);
			break;
		case TaskbarProgress::NORMAL:
			SDL_SetWindowProgressState(mainWindow, SDL_PROGRESS_STATE_NORMAL);
			SDL_SetWindowProgressValue(mainWindow, std::clamp(value, 0.f, 1.f));
			break;
	}
#endif
}

namespace
{
/// 源图上 area（像素）居中裁成 size 的宽高比
SDL_Rect centeredCrop(const Rect & area, const Point & size)
{
	SDL_Rect crop = {area.x, area.y, area.w, area.h};
	const double aspect = static_cast<double>(size.x) / size.y;
	if(crop.w > crop.h * aspect)
	{
		const int width = static_cast<int>(crop.h * aspect);
		crop.x += (crop.w - width) / 2;
		crop.w = width;
	}
	else
	{
		const int height = static_cast<int>(crop.w / aspect);
		crop.y += (crop.h - height) / 2;
		crop.h = height;
	}
	return crop;
}
}

bool ScreenHandler::exportMapView(const boost::filesystem::path & path, const Point & size) const
{
	if(size.x <= 0 || size.y <= 0)
		return false;

	SDL_Surface * captured = nullptr;
	Rect area(Point(0, 0), getLogicalResolution());

	if(isGpuRenderingEnabled())
	{
		// 只合成地图层（和 composeFrame 里地图那一步相同），界面层不画，所以截出来没有面板和弹窗
		const PresentedCanvas & map = presentedCanvases[static_cast<size_t>(GpuRenderLayer::MAP)];
		if(!map.objects || map.regions.empty())
			return false;

		area = map.regions.front().target;
		for(const PresentedRegion & region : map.regions)
			area = area.include(region.target);

		SDL_Renderer * renderer = GpuResources::get().renderer();
		Canvas frame = createOffscreenCanvas(getLogicalResolution());
		SDL_SetRenderTarget(renderer, frame.getRenderTargetTexture());
		mapCompositor->prepare(renderer, mapCompositorInputs(map), map.regions);
		SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
		SDL_RenderClear(renderer);
		SDL_ScaleMode scaleMode = SDL_SCALEMODE_LINEAR;
		SDL_GetDefaultTextureScaleMode(renderer, &scaleMode);
		mapCompositor->compose(renderer, mapCompositorInputs(map), map.regions, scaleMode);
		captured = SDL_RenderReadPixels(renderer, nullptr);
		SDL_SetRenderTarget(renderer, nullptr);
	}
	else if(screen)
		captured = SDL_DuplicateSurface(screen);

	if(!captured)
		return false;

	// 区域若是逻辑坐标（落在逻辑分辨率之内）而离屏图按渲染分辨率建，要乘上倍率；已是像素坐标时不再放大
	const Point logical = getLogicalResolution();
	const bool logicalUnits = area.x + area.w <= logical.x + 1 && area.y + area.h <= logical.y + 1;
	const double scale = logicalUnits ? static_cast<double>(captured->w) / logical.x : 1.0;
	const Rect pixelArea(static_cast<int>(area.x * scale), static_cast<int>(area.y * scale), static_cast<int>(area.w * scale), static_cast<int>(area.h * scale));
	const SDL_Rect crop = centeredCrop(pixelArea.intersect(Rect(0, 0, captured->w, captured->h)), size);

	bool saved = false;
	if(SDL_Surface * cropped = SDL_CreateSurface(crop.w, crop.h, SDL_PIXELFORMAT_ARGB8888))
	{
		SDL_BlitSurface(captured, &crop, cropped, nullptr);
		if(SDL_Surface * scaled = SDL_ScaleSurface(cropped, size.x, size.y, SDL_SCALEMODE_LINEAR))
		{
			saved = IMG_SavePNG(scaled, TextOperations::filesystemPathToUtf8(path).c_str());
			SDL_DestroySurface(scaled);
		}
		SDL_DestroySurface(cropped);
	}
	SDL_DestroySurface(captured);
	if(!saved)
		logGlobal->warn("Failed to export map view to %s: %s", TextOperations::filesystemPathToUtf8(path), SDL_GetError());
	return saved;
}

void ScreenHandler::screenShot() const
{
	const boost::filesystem::path outPath = VCMIDirs::get().userExtractedPath() / "screenshots";
	boost::filesystem::create_directories(outPath);
	const boost::filesystem::path filePath = outPath / ("screenshot-" + vstd::getDateTimeISO8601Basic(std::time(nullptr)) + ".png");

	if(isGpuRenderingEnabled())
	{
		// windows draw into screenTarget on this path, so the surface is empty - read back a composed frame
		SDL_Renderer * renderer = GpuResources::get().renderer();
		Canvas frame = createOffscreenCanvas(getLogicalResolution());

		SDL_SetRenderTarget(renderer, frame.getRenderTargetTexture());
		composeFrame();
		SDL_Surface * pixels = SDL_RenderReadPixels(renderer, nullptr);
		SDL_SetRenderTarget(renderer, nullptr);

		IMG_SavePNG(pixels, TextOperations::filesystemPathToUtf8(filePath).c_str());
		SDL_DestroySurface(pixels);
	}
	else
	{
		auto img = std::make_shared<SDLImageShared>(screen);
		img->exportBitmap(filePath, nullptr);
	}

	MetaString txt;
	txt.appendTextID("vcmi.client.screenShot");
	txt.replaceRawString(TextOperations::filesystemPathToUtf8(filePath));
	if(GAME->interface())
		GAME->server().getGameChat().sendMessageGameplay(txt.toString(&GAME->translator()));
}
