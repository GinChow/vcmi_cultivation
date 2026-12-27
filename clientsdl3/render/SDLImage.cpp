/*
 * SDLImage.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "SDLImage.h"
#include "GpuResources.h"
#include "RenderHandler.h"

#include "SDLImageLoader.h"
#include "SDLImageScaler.h"
#include "SDL_Extensions.h"

#include "render/ColorFilter.h"
#include "render/CBitmapHandler.h"
#include "render/CDefFile.h"
#include "CMT.h"
#include "GameEngine.h"
#include "IScreenHandler.h"

#include "lib/AsyncRunner.h"
#include "lib/CConfigHandler.h"
#include "lib/texts/TextOperations.h"

#include <tbb/parallel_for.h>

#include <SDL3_image/SDL_image.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_version.h>

class SDLImageLoader;

/// 画进大地图遮罩画布时用的自定义混合模式（2026-11-17，大地图风场摇摆、光影，含义见 MapMaskBlend）。
/// 摇摆参数图：RGB 照常按 alpha 叠加（纹理已预乘时源因子取 1），A 乘以 (1 − alpha)；
/// 遮挡剪影：RGB 原样保留，A 按 alpha 叠加；
/// 清零剪影：RGB 乘以 (1 − alpha)（源颜色不计），A 按 alpha 叠加。SDL3 的 gpu 渲染器支持任意组合的混合因子（2026-11-17 实测）；
/// 特殊地面覆盖度：RGB、A 都乘以 (1 − alpha)（2026-11-19）
static SDL_BlendMode mapMaskBlendMode(ImageBlendOverride blendOverride, bool premultipliedAlpha)
{
	if(blendOverride == ImageBlendOverride::MASK_OCCLUDER)
	{
		static const SDL_BlendMode occluder = SDL_ComposeCustomBlendMode(
			SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
			SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
		return occluder;
	}

	if(blendOverride == ImageBlendOverride::MASK_CUTOUT)
	{
		static const SDL_BlendMode cutout = SDL_ComposeCustomBlendMode(
			SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
			SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
		return cutout;
	}

	if(blendOverride == ImageBlendOverride::MASK_SPECIAL_GROUND)
	{
		static const SDL_BlendMode specialGround = SDL_ComposeCustomBlendMode(
			SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
			SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
		return specialGround;
	}

	static const SDL_BlendMode swayStraight = SDL_ComposeCustomBlendMode(
		SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
	static const SDL_BlendMode swayPremultiplied = SDL_ComposeCustomBlendMode(
		SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
	return premultipliedAlpha ? swayPremultiplied : swayStraight;
}

int IImage::width() const
{
	return dimensions().x;
}

int IImage::height() const
{
	return dimensions().y;
}

SDLImageShared::SDLImageShared(const CDefFile * data, size_t frame, size_t group)
	: margins(0, 0),
	fullSize(0, 0)
{
	SDLImageLoader loader(this);
	data->loadFrame(frame, group, loader);

	savePalette();
}

SDLImageShared::SDLImageShared(SDL_Surface * from, bool premultipliedAlpha)
	: margins(0, 0),
	fullSize(0, 0),
	premultipliedAlpha(premultipliedAlpha)
{
	surf = from;
	if (surf == nullptr)
		return;

	savePalette();

	surf->refcount++;
	fullSize.x = surf->w;
	fullSize.y = surf->h;
}

SDLImageShared::SDLImageShared(const ImagePath & filename, bool optimizeImage)
	: margins(0, 0),
	fullSize(0, 0)
{
	surf = BitmapHandler::loadBitmap(filename);

	if(surf == nullptr)
	{
		logGlobal->error("Error: failed to load image %s", filename.getOriginalName());
		return;
	}
	else
	{
		savePalette();
		fullSize.x = surf->w;
		fullSize.y = surf->h;

		if(optimizeImage)
			optimizeSurface();
	}
}

void SDLImageShared::scaledDraw(SDL_Surface * where, SDL_Palette * palette, const Point & scaleTo, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode) const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return;

	Rect sourceRect(0, 0, surf->w, surf->h);
	Point destShift(0, 0);
	Point destScale = Point(surf->w, surf->h) * scaleTo / dimensions();
	Point marginsScaled = margins * scaleTo / dimensions();

	if(src)
	{
		Rect srcUnscaled(Point(src->topLeft() * dimensions() / scaleTo), Point(src->dimensions() * dimensions() / scaleTo));

		if(srcUnscaled.x < margins.x)
			destShift.x += marginsScaled.x - src->x;

		if(srcUnscaled.y < margins.y)
			destShift.y += marginsScaled.y - src->y;

		sourceRect = Rect(srcUnscaled).intersect(Rect(margins.x, margins.y, surf->w, surf->h));

		destScale.x = std::min(destScale.x, sourceRect.w * scaleTo.x / dimensions().x);
		destScale.y = std::min(destScale.y, sourceRect.h * scaleTo.y / dimensions().y);

		sourceRect -= margins;
	}
	else
		destShift = marginsScaled;

	destShift += dest;

	SDL_SetSurfaceColorMod(surf, colorMultiplier.r, colorMultiplier.g, colorMultiplier.b);
	SDL_SetSurfaceAlphaMod(surf, alpha);

	if (alpha != SDL_ALPHA_OPAQUE || (mode != EImageBlitMode::OPAQUE && CSDL_Ext::getFormat(surf)->Amask != 0))
		SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_BLEND);
	else
		SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_NONE);

	if (palette && CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, palette);

	SDL_Rect srcRect = CSDL_Ext::toSDL(sourceRect);
	SDL_Rect dstRect = CSDL_Ext::toSDL(Rect(destShift, destScale));

	if (sourceRect.dimensions() * scaleTo / dimensions() != destScale)
		logGlobal->info("???");

	SDL_Surface * tempSurface = SDL_ConvertSurface(surf, where->format);
	bool result = SDL_BlitSurfaceScaled(tempSurface, &srcRect, where, &dstRect, SDL_SCALEMODE_NEAREST);

	SDL_DestroySurface(tempSurface);
	if (!result)
		logGlobal->error("SDL_BlitSurfaceScaled failed! %s", SDL_GetError());

	if (CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, originalPalette);
}

std::atomic<int> SDLImageShared::straightFallbackBuilds = 0;

void SDLImageShared::dropTexture() const
{
	dropStraightTexture();

	if(premultipliedTexture && premultipliedTextureGeneration == GpuResources::get().generation())
		GpuResources::get().destroyTextureDeferred(premultipliedTexture);

	premultipliedTexture = nullptr;
}

void SDLImageShared::dropStraightTexture() const
{
	// destroying the renderer already destroyed everything it owned, so a stale
	// generation means the pointer must be dropped rather than freed
	if(texture && textureGeneration == GpuResources::get().generation())
		GpuResources::get().destroyTextureDeferred(texture);

	texture = nullptr;
}

SDL_Texture * SDLImageShared::getPremultipliedTexture() const
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	if(upscalingInProgress || surf == nullptr || renderer == nullptr)
		return nullptr;

	if(premultipliedTexture && premultipliedTextureGeneration == GpuResources::get().generation())
		return premultipliedTexture;

	premultipliedTexture = nullptr;

	// 已预乘的（文字）和没有透明通道、也没有色键的图，原样上传就是预乘的，省掉一次转换
	if(premultipliedAlpha || (!SDL_ISPIXELFORMAT_ALPHA(surf->format) && !SDL_SurfaceHasColorKey(surf)))
		premultipliedTexture = SDL_CreateTextureFromSurface(renderer, surf);
	else if(SDL_Surface * premultiplied = SDL_ConvertSurface(surf, SDL_PIXELFORMAT_ARGB8888))
	{
		if(SDL_PremultiplySurfaceAlpha(premultiplied, false))
			premultipliedTexture = SDL_CreateTextureFromSurface(renderer, premultiplied);
		SDL_DestroySurface(premultiplied);
	}
	GpuResources::get().noteTextureCreated(premultipliedTexture, TextureStatCategory::SMOOTH);

	if(premultipliedTexture == nullptr)
		logGlobal->error("Failed to create a premultiplied texture from image! %s", SDL_GetError());

	premultipliedTextureGeneration = GpuResources::get().generation();
	return premultipliedTexture;
}

bool SDLImageShared::hasTranslucentPixels() const
{
	if(translucency >= 0)
		return translucency != 0;

	// 色键在上传时变成全透明像素，所以带色键的图要看有没有像素正好是色键（放大过的地面图块等只是带着色键标记，
	// 实际一个色键像素也没有）；有透明通道的看 alpha 是不是都满。
	// 认不出的格式、要加锁的（RLE）表面按有半透明算：照旧建普通纹理，画面不会错，只是多一份
	const bool alphaChannel = SDL_ISPIXELFORMAT_ALPHA(surf->format);
	const bool colorKeyed = SDL_SurfaceHasColorKey(surf);
	const SDL_PixelFormatDetails * details = SDL_GetPixelFormatDetails(surf->format);

	bool found = false;
	if(!alphaChannel && !colorKeyed)
		found = false;
	else if(details == nullptr || SDL_MUSTLOCK(surf))
		found = true;
	else
	{
		Uint32 key = 0;
		if(colorKeyed)
			SDL_GetSurfaceColorKey(surf, &key);
		const auto rowAt = [this](int y){ return static_cast<const uint8_t *>(surf->pixels) + static_cast<size_t>(y) * surf->pitch; };

		if(details->bytes_per_pixel == 4)
		{
			// 色键只比 RGB（不看 alpha 和没用到的那 8 位），宁可多认几个
			const Uint32 colorBits = details->Rmask | details->Gmask | details->Bmask;
			for(int y = 0; y < surf->h && !found; ++y)
			{
				const auto * row = reinterpret_cast<const uint32_t *>(rowAt(y));
				for(int x = 0; x < surf->w && !found; ++x)
					found = (colorKeyed && ((row[x] ^ key) & colorBits) == 0) || (alphaChannel && (row[x] & details->Amask) != details->Amask);
			}
		}
		else if(!alphaChannel && (surf->format == SDL_PIXELFORMAT_RGB24 || surf->format == SDL_PIXELFORMAT_BGR24))
		{
			// 三字节格式按字节比：RGB24 依次是 R、G、B，BGR24 反过来
			Uint8 r = 0, g = 0, b = 0;
			SDL_GetRGB(key, details, nullptr, &r, &g, &b);
			const bool rgbOrder = surf->format == SDL_PIXELFORMAT_RGB24;
			const Uint8 first = rgbOrder ? r : b;
			const Uint8 last = rgbOrder ? b : r;
			for(int y = 0; y < surf->h && !found; ++y)
			{
				const uint8_t * row = rowAt(y);
				for(int x = 0; x < surf->w && !found; ++x)
					found = row[x * 3] == first && row[x * 3 + 1] == g && row[x * 3 + 2] == last;
			}
		}
		else
			found = true;
	}

	translucency = found ? 1 : 0;
	return found;
}

SDL_Texture * SDLImageShared::getTexture(SDL_Palette * palette) const
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	if(upscalingInProgress || surf == nullptr || renderer == nullptr)
		return nullptr;

	// an upscaled image is plain RGBA - the palette never reaches its texture, so keying the
	// cache on it would rebuild the texture for every instance that shares the image
	SDL_Palette * effectivePalette = CSDL_Ext::getPalette(surf) ? palette : nullptr;

	// effectivePalette is mutated in place by its owner (overlay/effect colors, recoloring, ...),
	// so the pointer alone does not tell a stale build from a current one - its SDL-maintained
	// version does, since every actual color change goes through SDL_SetPaletteColors()
	const uint32_t effectivePaletteVersion = effectivePalette ? effectivePalette->version : 0;

	if(texture && textureGeneration == GpuResources::get().generation() && texturePalette == effectivePalette && texturePaletteVersion == effectivePaletteVersion)
		return texture;

	dropStraightTexture();

	if(effectivePalette)
		SDL_SetSurfacePalette(surf, palette);

	texture = SDL_CreateTextureFromSurface(renderer, surf);
	GpuResources::get().noteTextureCreated(texture, TextureStatCategory::IMAGE);

	if(CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, originalPalette);

	if(texture == nullptr)
		logGlobal->error("Failed to create texture from image! %s", SDL_GetError());

	texturePalette = effectivePalette;
	texturePaletteVersion = effectivePaletteVersion;
	textureGeneration = GpuResources::get().generation();

	return texture;
}

bool SDLImageShared::scaledDrawTexture(SDL_Renderer * renderer, SDL_Palette * palette, const Point & scaleTo, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode, const ImageFlip & flip, bool smooth) const
{
	if(upscalingInProgress)
		return false;

	// 整张透明的图在 optimizeSurface() 裁掉透明边后没有表面：没什么可画，算画好了。
	// 返回 false 会让画布退回“画进临时表面再上传”的路径，那条路同样画不出东西，却每次都上传一张纹理、
	// 打断批处理（2026-11-17：一批全透明的接触阴影让滚屏掉到 20 多帧）
	if(!surf)
		return true;

	// 遮罩层有自己的混合方式，不走平滑；带调色板的图颜色会变，也照旧
	// 套着仿射变换（2.5D 战场）时贴图不再逐像素对齐，也要平滑
	const auto & transform = GpuResources::get().getImageTransform();
	const ImageBlendOverride blendOverride = GpuResources::get().getImageBlendOverride();
	const bool paletted = CSDL_Ext::getPalette(surf) != nullptr;
	const bool smoothDraw = (smooth || transform) && !paletted && blendOverride == ImageBlendOverride::NONE;
	// 不混合、直接覆盖目标像素
	const bool overwrite = !smoothDraw && blendOverride == ImageBlendOverride::NONE && alpha == SDL_ALPHA_OPAQUE && mode == EImageBlitMode::OPAQUE;
	// 无调色板的图只用预乘纹理（2026-12-27）。调色板图颜色随调色板变，仍用普通纹理；
	// 直接覆盖时预乘过的颜色会变暗，所以图里有半透明像素才另建普通纹理（已预乘的文字本来就是预乘的，不用）
	const bool straight = paletted || (overwrite && !premultipliedAlpha && hasTranslucentPixels());
	if(straight && !paletted && texture == nullptr)
	{
		static const bool logFallback = std::getenv("VCMI_MEMSTATS") != nullptr;
		if(logFallback && straightFallbackBuilds < 12)
			logGlobal->info("MEMSTATS straight fallback %dx%d %s colorkey=%d", surf->w, surf->h, SDL_GetPixelFormatName(surf->format), SDL_SurfaceHasColorKey(surf) ? 1 : 0);
		++straightFallbackBuilds;
	}
	SDL_Texture * source = straight ? getTexture(palette) : getPremultipliedTexture();
	if(!source)
		return false;
	// 纹理里的颜色是否已乘 alpha
	const bool premultipliedSource = !straight || premultipliedAlpha;

	// same geometry as scaledDraw(), the GPU just does the stretching for us
	Rect sourceRect(0, 0, surf->w, surf->h);
	Point destShift(0, 0);
	Point destScale = Point(surf->w, surf->h) * scaleTo / dimensions();
	Point marginsScaled = margins * scaleTo / dimensions();

	if(src)
	{
		Rect srcUnscaled(Point(src->topLeft() * dimensions() / scaleTo), Point(src->dimensions() * dimensions() / scaleTo));

		if(srcUnscaled.x < margins.x)
			destShift.x += marginsScaled.x - src->x;

		if(srcUnscaled.y < margins.y)
			destShift.y += marginsScaled.y - src->y;

		sourceRect = Rect(srcUnscaled).intersect(Rect(margins.x, margins.y, surf->w, surf->h));

		destScale.x = std::min(destScale.x, sourceRect.w * scaleTo.x / dimensions().x);
		destScale.y = std::min(destScale.y, sourceRect.h * scaleTo.y / dimensions().y);

		sourceRect -= margins;
	}
	else
		destShift = marginsScaled;

	// mirroring moves the cropped-away margin to the opposite side. Only reached without a source
	// rectangle, which is what ScalableImageShared asks to mirror.
	if(flip.x)
		destShift.x = scaleTo.x - destScale.x - destShift.x;

	if(flip.y)
		destShift.y = scaleTo.y - destScale.y - destShift.y;

	destShift += dest;

	if(sourceRect.w <= 0 || sourceRect.h <= 0 || destScale.x <= 0 || destScale.y <= 0)
		return true;

	// 预乘的纹理要把整体透明度也乘进颜色：SDL 的预乘混合只拿 alphaMod 乘 alpha、不乘颜色（2026-12-27 gpu、metal 渲染器实测）。
	// 已预乘的文字在普通画法下原先没乘，照旧不动（半透明时偏亮，是原有的问题）
	if(!straight && (smoothDraw || !premultipliedAlpha))
		SDL_SetTextureColorMod(source, colorMultiplier.r * alpha / 255, colorMultiplier.g * alpha / 255, colorMultiplier.b * alpha / 255);
	else
		SDL_SetTextureColorMod(source, colorMultiplier.r, colorMultiplier.g, colorMultiplier.b);
	if(transform && transform->silhouette)
		SDL_SetTextureColorMod(source, 0, 0, 0);
	SDL_SetTextureAlphaMod(source, alpha);

	// Sprites must not inherit the renderer-wide scale quality: a smoothed stand-in would
	// visibly differ from the nearest-scaled xBRZ image that replaces it.
	SDL_SetTextureScaleMode(source, smoothDraw || transform ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);

	// Unlike the surface path this cannot test the alpha mask: SDL_CreateTextureFromSurface turns
	// a paletted surface's color key into real alpha, so only a truly opaque image may skip blending
	if(smoothDraw)
		SDL_SetTextureBlendMode(source, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
	else if(blendOverride != ImageBlendOverride::NONE)
		SDL_SetTextureBlendMode(source, mapMaskBlendMode(blendOverride, premultipliedSource));
	else if(!overwrite)
		SDL_SetTextureBlendMode(source, premultipliedSource ? SDL_BLENDMODE_BLEND_PREMULTIPLIED : SDL_BLENDMODE_BLEND);
	else
		SDL_SetTextureBlendMode(source, SDL_BLENDMODE_NONE);

	SDL_FRect sdlSource = CSDL_Ext::toSDLFloat(sourceRect);
	SDL_FRect sdlTarget = CSDL_Ext::toSDLFloat(Rect(destShift, destScale));

	GpuResources::get().renderTexture(source, sdlSource, sdlTarget, flip.x, flip.y);

	return true;
}

bool SDLImageShared::drawTexture(SDL_Renderer * renderer, SDL_Palette * palette, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode, const ImageFlip & flip) const
{
	// drawing at native size is the scaled path with a scale of one, and the geometry
	// there reduces exactly to the unscaled case
	return scaledDrawTexture(renderer, palette, dimensions(), dest, src, colorMultiplier, alpha, mode, flip, false);
}

void SDLImageShared::draw(SDL_Surface * where, SDL_Palette * palette, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode) const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return;

	Rect sourceRect(0, 0, surf->w, surf->h);

	Point destShift(0, 0);

	if(src)
	{
		if(src->x < margins.x)
			destShift.x += margins.x - src->x;

		if(src->y < margins.y)
			destShift.y += margins.y - src->y;

		sourceRect = Rect(*src).intersect(Rect(margins.x, margins.y, surf->w, surf->h));

		sourceRect -= margins;
	}
	else
		destShift = margins;

	destShift += dest;

	SDL_SetSurfaceColorMod(surf, colorMultiplier.r, colorMultiplier.g, colorMultiplier.b);
	SDL_SetSurfaceAlphaMod(surf, alpha);

	if (alpha != SDL_ALPHA_OPAQUE || (mode != EImageBlitMode::OPAQUE && CSDL_Ext::getFormat(surf)->Amask != 0))
		SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_BLEND);
	else
		SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_NONE);

	if (palette && CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, palette);

	if(CSDL_Ext::getPalette(surf) && mode != EImageBlitMode::OPAQUE && mode != EImageBlitMode::COLORKEY)
	{
		CSDL_Ext::blit8bppAlphaTo24bpp(surf, sourceRect, where, destShift, alpha);
	}
	else
	{
		CSDL_Ext::blitSurface(surf, sourceRect, where, destShift);
	}

	if (CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, originalPalette);
}

void SDLImageShared::optimizeSurface()
{
	assert(upscalingInProgress == false);
	if (!surf)
		return;

	SDLImageOptimizer optimizer(surf, Rect(margins, fullSize));

	optimizer.optimizeSurface(surf);
	SDL_DestroySurface(surf);

	surf = optimizer.acquireResultSurface();
	margins = optimizer.getResultDimensions().topLeft();
	fullSize = optimizer.getResultDimensions().dimensions();
}

std::shared_ptr<const ISharedImage> SDLImageShared::scaleInteger(int factor, SDL_Palette * palette, EImageBlitMode mode) const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (factor <= 0)
		throw std::runtime_error("Unable to scale by integer value of " + std::to_string(factor));

	if (!surf)
		return shared_from_this();

	if (palette && CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, palette);

	// simple heuristics to differentiate tileable UI elements from map object / combat assets
	EScalingAlgorithm algorithm;
	if (mode == EImageBlitMode::OPAQUE || mode == EImageBlitMode::COLORKEY || mode == EImageBlitMode::SIMPLE)
		algorithm = EScalingAlgorithm::XBRZ_OPAQUE;
	else
		algorithm = EScalingAlgorithm::XBRZ_ALPHA;

	auto result = SDLImageShared::createScaled(this, factor, algorithm);

	if (CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, originalPalette);

	return result;
}

std::shared_ptr<SDLImageShared> SDLImageShared::createScaled(const SDLImageShared * from, int integerScaleFactor, EScalingAlgorithm algorithm)
{
	auto self = std::make_shared<SDLImageShared>(nullptr);
	self->upscalingInProgress = true;

	auto scaler = std::make_shared<SDLImageScaler>(from->surf, Rect(from->margins, from->fullSize), true);

	const auto & scalingTask = [self, algorithm, scaler]()
	{
		scaler->scaleSurfaceIntegerFactor(ENGINE->screenHandler().getScalingFactor(), algorithm);

		if (ENGINE->screenHandler().isSharpeningEnabled())
			scaler->sharpenResult(ENGINE->screenHandler().getSharpeningStrength());

		self->surf = scaler->acquireResultSurface();
		self->fullSize = scaler->getResultDimensions().dimensions();
		self->margins = scaler->getResultDimensions().topLeft();
		self->upscalingInProgress = false;
	};

	if(settings["video"]["asyncUpscaling"].Bool() && from->getAsyncUpscale())
		ENGINE->async().run(scalingTask);
	else
		scalingTask();

	return self;
}

size_t SDLImageShared::bytesUsed() const
{
	if(surf == nullptr)
		return sizeof(SDLImageShared);

	// a surface can be shared between several images, so split its cost between the holders
	size_t pixelBytes = static_cast<size_t>(surf->h) * surf->pitch / surf->refcount;

	size_t paletteBytes = 0;
	if(SDL_Palette * palette = CSDL_Ext::getPalette(surf))
		paletteBytes = static_cast<size_t>(palette->ncolors) * sizeof(SDL_Color);

	// The texture holds the same pixels a second time, always 32 bit and belonging to this image
	// alone. It comes out of the same RAM as everything else on a mobile GPU, so leaving it out
	// would let the budget govern half of what an image really costs - and for a palette image,
	// where the surface is a quarter of the texture, closer to a fifth.
	size_t textureBytes = 0;
	if(texture != nullptr)
		textureBytes = static_cast<size_t>(surf->w) * surf->h * 4;
	if(premultipliedTexture != nullptr)
		textureBytes += static_cast<size_t>(surf->w) * surf->h * 4;

	return pixelBytes + paletteBytes + textureBytes + sizeof(SDLImageShared);
}

bool SDLImageShared::isLoading() const
{
	return upscalingInProgress;
}

void SDLImageShared::setAsyncUpscale(bool on)
{
	asyncUpscale = on;
}

bool SDLImageShared::getAsyncUpscale() const
{
	return asyncUpscale;
}

std::shared_ptr<const ISharedImage> SDLImageShared::scaleTo(const Point & size, SDL_Palette * palette) const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (palette && CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, palette);

	SDLImageScaler scaler(surf, Rect(margins, fullSize), true);

	scaler.scaleSurface(size, EScalingAlgorithm::XBRZ_ALPHA);

	auto scaled = scaler.acquireResultSurface();

	if (scaled->format && CSDL_Ext::getPalette(scaled)) // fix color keying, because SDL loses it at this point
		CSDL_Ext::setColorKey(scaled, CSDL_Ext::getPalette(scaled)->colors[0]);
	else if(scaled->format && CSDL_Ext::getFormat(scaled)->Amask)
		SDL_SetSurfaceBlendMode(scaled, SDL_BLENDMODE_BLEND);//just in case
	else
		CSDL_Ext::setDefaultColorKey(scaled);//just in case

	auto ret = std::make_shared<SDLImageShared>(scaled);
	ret->fullSize = scaler.getResultDimensions().dimensions();
	ret->margins = scaler.getResultDimensions().topLeft();

	// erase our own reference
	SDL_DestroySurface(scaled);

	if (CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, originalPalette);

	return ret;
}

void SDLImageShared::exportBitmap(const boost::filesystem::path& path, SDL_Palette * palette) const
{
	auto directory = path;
	directory.remove_filename();
	boost::filesystem::create_directories(directory);

	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return;

	if (palette && CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, palette);
	IMG_SavePNG(surf, TextOperations::filesystemPathToUtf8(path).c_str());
	if (palette && CSDL_Ext::getPalette(surf))
		SDL_SetSurfacePalette(surf, originalPalette);
}

bool SDLImageShared::isTransparent(const Point & coords) const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return true;

	Point test = coords - margins;

	if (test.x < 0 || test.y < 0 || test.x >= surf->w || test.y >= surf->h)
		return true;

	SDL_Color color = CSDL_Ext::getColor(surf, CSDL_Ext::getPixel(surf, test.x, test.y));

	bool pixelTransparent = color.a < 128;
	bool pixelCyan = (color.r == 0 && color.g == 255 && color.b == 255);

	return pixelTransparent || pixelCyan;
}

Rect SDLImageShared::contentRect() const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return Rect();

	return Rect(margins, Point(surf->w, surf->h));
}

const SDL_Palette * SDLImageShared::getPalette() const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return nullptr;
	return CSDL_Ext::getPalette(surf);
}

Point SDLImageShared::dimensions() const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	return fullSize;
}

std::shared_ptr<const ISharedImage> SDLImageShared::horizontalFlip() const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return shared_from_this();

	SDL_Surface * flipped = CSDL_Ext::horizontalFlip(surf);
	auto ret = std::make_shared<SDLImageShared>(flipped);
	ret->fullSize = fullSize;
	ret->margins.x = margins.x;
	ret->margins.y = fullSize.y - surf->h - margins.y;
	ret->fullSize = fullSize;

	// erase our own reference
	SDL_DestroySurface(flipped);

	return ret;
}

std::shared_ptr<const ISharedImage> SDLImageShared::verticalFlip() const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return shared_from_this();

	SDL_Surface * flipped = CSDL_Ext::verticalFlip(surf);
	auto ret = std::make_shared<SDLImageShared>(flipped);
	ret->fullSize = fullSize;
	ret->margins.x = fullSize.x - surf->w - margins.x;
	ret->margins.y = margins.y;
	ret->fullSize = fullSize;

	// erase our own reference
	SDL_DestroySurface(flipped);

	return ret;
}

std::shared_ptr<SDLImageShared> SDLImageShared::drawShadow(bool doSheer) const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return nullptr;

	SDL_Surface * shadow = CSDL_Ext::drawShadow(surf, doSheer);
	auto ret = std::make_shared<SDLImageShared>(shadow);
	ret->fullSize = fullSize;
	ret->margins.x = margins.x;
	ret->margins.y = margins.y;
	ret->optimizeSurface();

	// erase our own reference
	SDL_DestroySurface(shadow);

	return ret;
}

std::shared_ptr<SDLImageShared> SDLImageShared::drawOutline(const ColorRGBA & color, int thickness) const
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	if (!surf)
		return nullptr;

	SDL_Color sdlColor = { color.r, color.g, color.b, color.a };
	SDL_Surface * outline = CSDL_Ext::drawOutline(surf, sdlColor, thickness);
	auto ret = std::make_shared<SDLImageShared>(outline);
	ret->fullSize = fullSize;
	ret->margins.x = margins.x;
	ret->margins.y = margins.y;
	ret->optimizeSurface();

	// erase our own reference
	SDL_DestroySurface(outline);

	return ret;
}

void SDLImageShared::setMargins(const Point & newMargins)
{
	margins = newMargins;
}

void SDLImageShared::setFullSize(const Point & newSize)
{
	fullSize = newSize;
}

// Keep the original palette, in order to do color switching operation
void SDLImageShared::savePalette()
{
	if(upscalingInProgress)
		throw std::runtime_error("Attempt to access images that is still being loaded!");

	// For some images that don't have palette, skip this
	if(CSDL_Ext::getPalette(surf) == nullptr)
		return;

	if(originalPalette == nullptr)
		originalPalette = SDL_CreatePalette(CSDL_Ext::getPalette(surf)->ncolors);

	SDL_SetPaletteColors(originalPalette, CSDL_Ext::getPalette(surf)->colors, 0, CSDL_Ext::getPalette(surf)->ncolors);
}

SDLImageShared::~SDLImageShared()
{
	dropTexture();
	SDL_DestroySurface(surf);
	if (originalPalette)
		SDL_DestroyPalette(originalPalette);
}
