/*
 * CursorHardware.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "CursorHardware.h"

#include "SDL_Extensions.h"
#include "SDLImageScaler.h"

#include "GameEngine.h"
#include "IScreenHandler.h"
#include "render/Colors.h"
#include "IImage.h"

#include "lib/CConfigHandler.h"

#include <SDL3/SDL_render.h>
#include <SDL3/SDL_events.h>

CursorHardware::CursorHardware():
	cursor(nullptr)
{
	SDL_HideCursor();
}

CursorHardware::~CursorHardware()
{
	if(cursor)
		SDL_DestroyCursor(cursor);
}

void CursorHardware::setVisible(bool on)
{
	ENGINE->dispatchMainThread([on]()
	{
		if (on)
			SDL_ShowCursor();
		else
			SDL_HideCursor();
	});
}

void CursorHardware::setImage(std::shared_ptr<IImage> image, const Point & pivotOffset)
{
	int videoScalingSettings = ENGINE->screenHandler().getInterfaceScalingPercentage();
	float cursorScalingSettings = settings["video"]["cursorScalingFactor"].Float();
	int cursorScalingPercent = videoScalingSettings * cursorScalingSettings;
	Point cursorDimensions = image->dimensions() * ENGINE->screenHandler().getScalingFactor();
	Point cursorDimensionsScaled = image->dimensions() * cursorScalingPercent / 100;
	// 热点和指针图同样按窗口点换算。原来这里多除了一次放大倍数，热点在图中间的指针（移动、开打、访问……）
	// 实际点到的位置会偏到图标左上角去（2026-12-15 修）
	Point pivotOffsetScaled = pivotOffset * cursorScalingPercent / 100;

	auto cursorSurface = CSDL_Ext::newSurface(cursorDimensions);

	CSDL_Ext::fillSurface(cursorSurface, CSDL_Ext::toSDL(Colors::TRANSPARENCY));

	image->draw(cursorSurface, Point(0,0), nullptr, ENGINE->screenHandler().getScalingFactor());

	SDLImageScaler scaler(cursorSurface);
	scaler.scaleSurface(cursorDimensionsScaled, EScalingAlgorithm::BILINEAR);
	SDL_Surface	* cursorSurfaceScaled = scaler.acquireResultSurface();

	// 高像素密度屏（Retina）另附一张两倍大的，系统按屏幕挑；只给按点数缩好的那张会被放大两倍显示，指针发虚
	SDLImageScaler scalerHighDensity(cursorSurface);
	scalerHighDensity.scaleSurface(cursorDimensionsScaled * 2, EScalingAlgorithm::BILINEAR);
	SDL_Surface * cursorSurfaceHighDensity = scalerHighDensity.acquireResultSurface();
	if(cursorSurfaceScaled && cursorSurfaceHighDensity && !SDL_AddSurfaceAlternateImage(cursorSurfaceScaled, cursorSurfaceHighDensity))
		logGlobal->warn("Failed to add high density cursor image! SDL says %s", SDL_GetError());

	auto oldCursor = cursor;
	cursor = SDL_CreateColorCursor(cursorSurfaceScaled, pivotOffsetScaled.x, pivotOffsetScaled.y);

	if (!cursor)
		logGlobal->error("Failed to set cursor! SDL says %s", SDL_GetError());

	SDL_DestroySurface(cursorSurface);
	SDL_DestroySurface(cursorSurfaceScaled);
	SDL_DestroySurface(cursorSurfaceHighDensity);

	ENGINE->dispatchMainThread([this, oldCursor](){
		SDL_SetCursor(cursor);

		if (oldCursor)
			SDL_DestroyCursor(oldCursor);
	});
}

void CursorHardware::setCursorPosition( const Point & newPos )
{
	//no-op
}

void CursorHardware::render()
{
	//no-op
}

void CursorHardware::update()
{
	//no-op
}
