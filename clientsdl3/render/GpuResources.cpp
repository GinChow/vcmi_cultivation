/*
 * GpuResources.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "GpuResources.h"

#include <SDL3/SDL.h>

GpuResources & GpuResources::get()
{
	static GpuResources instance;
	return instance;
}

void GpuResources::setRenderer(SDL_Renderer * renderer)
{
	mainRenderer = renderer;
}

void GpuResources::destroyRenderer()
{
	if(!mainRenderer)
		return;

	SDL_DestroyRenderer(mainRenderer);
	mainRenderer = nullptr;

	// every texture created from the old renderer is now dangling - the upload texture went with
	// it, and the generation tells every other owner to drop its pointer instead of freeing it
	uploadTexture = nullptr;
	++rendererGeneration;

	// anything still queued here was also created from the old renderer and is dangling too;
	// destroying it now would touch a texture that no longer exists, so just drop the queue
	std::lock_guard lock(pendingTextureMutex);
	pendingTextureDestruction.clear();
}

SDL_Texture * GpuResources::acquireUploadTexture(const Point & size)
{
	const bool sameRenderer = uploadTexture && uploadTextureGeneration == rendererGeneration;

	if(sameRenderer && uploadTextureSize.x >= size.x && uploadTextureSize.y >= size.y)
		return uploadTexture;

	// never shrink - a smaller region can always be uploaded into a corner of a larger texture
	const Point wanted = sameRenderer ? Point(std::max(size.x, uploadTextureSize.x), std::max(size.y, uploadTextureSize.y)) : size;

	SDL_Texture * created = SDL_CreateTexture(mainRenderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, wanted.x, wanted.y);

	if(!created)
		return nullptr;

	// textures of a destroyed renderer are gone with it and must not be touched
	if(sameRenderer)
		SDL_DestroyTexture(uploadTexture);

	uploadTexture = created;
	uploadTextureSize = wanted;
	uploadTextureGeneration = rendererGeneration;

	return uploadTexture;
}

void GpuResources::destroyTextureDeferred(SDL_Texture * texture)
{
	if(!texture)
		return;

	std::lock_guard lock(pendingTextureMutex);
	pendingTextureDestruction.push_back(texture);
}

size_t GpuResources::processPendingTextureDestruction()
{
	std::lock_guard lock(pendingTextureMutex);

	const size_t destroyed = pendingTextureDestruction.size();

	for(SDL_Texture * texture : pendingTextureDestruction)
		SDL_DestroyTexture(texture);

	pendingTextureDestruction.clear();

	return destroyed;
}

void GpuResources::renderTexture(SDL_Texture * texture, const SDL_FRect & source, const SDL_FRect & target, bool flipX, bool flipY) const
{
	if(!imageTransform)
	{
		const auto flipMode = static_cast<SDL_FlipMode>((flipX ? SDL_FLIP_HORIZONTAL : 0) | (flipY ? SDL_FLIP_VERTICAL : 0));
		if(flipMode == SDL_FLIP_NONE)
			SDL_RenderTexture(mainRenderer, texture, &source, &target);
		else
			SDL_RenderTextureRotated(mainRenderer, texture, &source, &target, 0.0, nullptr, flipMode);
		return;
	}

	const CanvasImageTransform & to = *imageTransform;
	const auto place = [&to](float x, float y)
	{
		return SDL_FPoint{to.xx * x + to.xy * y + to.x0, to.yx * x + to.yy * y + to.y0};
	};
	// 翻转就是贴图的左右（上下）两边对调着落
	const float left = flipX ? target.x + target.w : target.x;
	const float right = flipX ? target.x : target.x + target.w;
	const float top = flipY ? target.y + target.h : target.y;
	const float bottom = flipY ? target.y : target.y + target.h;
	const SDL_FPoint origin = place(left, top);
	const SDL_FPoint rightTop = place(right, top);
	const SDL_FPoint leftBottom = place(left, bottom);
	SDL_RenderTextureAffine(mainRenderer, texture, &source, &origin, &rightTop, &leftBottom);
}
