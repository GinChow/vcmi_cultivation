/*
 * ScalableImage.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "ScalableImage.h"

#include "GpuResources.h"
#include "SDLImage.h"
#include "SDL_Extensions.h"

#include "GameEngine.h"

#include "render/ColorFilter.h"
#include "render/Colors.h"
#include "render/Graphics.h"
#include "render/IRenderHandler.h"
#include "RenderHandler.h"
#include "IScreenHandler.h"
#include "CanvasImage.h"

#include "lib/constants/EntityIdentifiers.h"

#include <SDL3/SDL_surface.h>

//First 8 colors in def palette used for transparency
static constexpr std::array<SDL_Color, 8> sourcePalette = {{
	{0,   255, 255, SDL_ALPHA_OPAQUE},
	{255, 150, 255, SDL_ALPHA_OPAQUE},
	{255, 100, 255, SDL_ALPHA_OPAQUE},
	{255, 50,  255, SDL_ALPHA_OPAQUE},
	{255, 0,   255, SDL_ALPHA_OPAQUE},
	{255, 255, 0,   SDL_ALPHA_OPAQUE},
	{180, 0,   255, SDL_ALPHA_OPAQUE},
	{0,   255, 0,   SDL_ALPHA_OPAQUE}
}};

static constexpr std::array<ColorRGBA, 8> targetPalette = {{
	{0, 0, 0, 0  }, // 0 - transparency                  ( used in most images )
	{0, 0, 0, 64 }, // 1 - shadow border                 ( used in battle, adventure map def's )
	{0, 0, 0, 64 }, // 2 - shadow border                 ( used in fog-of-war def's )
	{0, 0, 0, 128}, // 3 - shadow body                   ( used in fog-of-war def's )
	{0, 0, 0, 128}, // 4 - shadow body                   ( used in battle, adventure map def's )
	{0, 0, 0, 0  }, // 5 - selection / owner flag        ( used in battle, adventure map def's )
	{0, 0, 0, 128}, // 6 - shadow body   below selection ( used in battle def's )
	{0, 0, 0, 64 }  // 7 - shadow border below selection ( used in battle def's )
}};

static ui8 mixChannels(ui8 c1, ui8 c2, ui8 a1, ui8 a2)
{
	return c1*a1 / 256 + c2*a2*(255 - a1) / 256 / 256;
}

static ColorRGBA addColors(const ColorRGBA & base, const ColorRGBA & over)
{
	return ColorRGBA(
		mixChannels(over.r, base.r, over.a, base.a),
		mixChannels(over.g, base.g, over.a, base.a),
		mixChannels(over.b, base.b, over.a, base.a),
		static_cast<ui8>(over.a + base.a * (255 - over.a) / 256)
		);
}
static bool colorsSimilar (const SDL_Color & lhs, const SDL_Color & rhs)
{
	// it seems that H3 does not requires exact match to replace colors -> (255, 103, 255) gets interpreted as shadow
	// exact logic is not clear and requires extensive testing with image editing
	// potential reason is that H3 uses 16-bit color format (565 RGB bits), meaning that 3 least significant bits are lost in red and blue component
	static const int threshold = 8;

	int diffR = static_cast<int>(lhs.r) - rhs.r;
	int diffG = static_cast<int>(lhs.g) - rhs.g;
	int diffB = static_cast<int>(lhs.b) - rhs.b;
	int diffA = static_cast<int>(lhs.a) - rhs.a;

	return std::abs(diffR) < threshold && std::abs(diffG) < threshold && std::abs(diffB) < threshold && std::abs(diffA) < threshold;
}

ScalableImageParameters::ScalableImageParameters(const SDL_Palette * originalPalette, EImageBlitMode blitMode)
{
	if (originalPalette)
	{
		palette = SDL_CreatePalette(256);
		SDL_SetPaletteColors(palette, originalPalette->colors, 0, originalPalette->ncolors);
		preparePalette(originalPalette, blitMode);
	}
}

ScalableImageParameters::~ScalableImageParameters()
{
	if (palette)
		SDL_DestroyPalette(palette);
}

void ScalableImageParameters::preparePalette(const SDL_Palette * originalPalette, EImageBlitMode blitMode)
{
	switch(blitMode)
	{
		case EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR:
		case EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION:
		case EImageBlitMode::ONLY_FLAG_COLOR:
		case EImageBlitMode::ONLY_SELECTION:
			adjustPalette(originalPalette, blitMode, ColorFilter::genAlphaShifter(0), 0);
			break;
		case EImageBlitMode::GRAYSCALE_BODY_HIDE_SELECTION:
			adjustPalette(originalPalette, blitMode, ColorFilter::genMuxerShifter( { 0.299, 0.587, 0.114, 0}, { 0.299, 0.587, 0.114, 0}, { 0.299, 0.587, 0.114, 0}, 1), 0);
			break;

	}

	switch(blitMode)
	{
		case EImageBlitMode::SIMPLE:
		case EImageBlitMode::WITH_SHADOW:
		case EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR:
		case EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION:
		case EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR:
		case EImageBlitMode::WITH_SHADOW_AND_SELECTION:
			setShadowTransparency(originalPalette, 1.0);
			break;
		case EImageBlitMode::ONLY_BODY_HIDE_SELECTION:
		case EImageBlitMode::ONLY_BODY_HIDE_FLAG_COLOR:
		case EImageBlitMode::ONLY_BODY_IGNORE_OVERLAY:
		case EImageBlitMode::ONLY_FLAG_COLOR:
		case EImageBlitMode::ONLY_SELECTION:
		case EImageBlitMode::GRAYSCALE_BODY_HIDE_SELECTION:
			setShadowTransparency(originalPalette, 0.0);
			break;
	}

	switch(blitMode)
	{
		case EImageBlitMode::ONLY_FLAG_COLOR:
		case EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR:
			setOverlayColor(originalPalette, Colors::WHITE_TRUE, false);
			break;
		case EImageBlitMode::ONLY_SELECTION:
		case EImageBlitMode::WITH_SHADOW_AND_SELECTION:
			setOverlayColor(originalPalette, Colors::WHITE_TRUE, true);
			break;
		case EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR:
		case EImageBlitMode::ONLY_BODY_HIDE_FLAG_COLOR:
			setOverlayColor(originalPalette, Colors::TRANSPARENCY, false);
			break;
		case EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION:
		case EImageBlitMode::ONLY_BODY_HIDE_SELECTION:
		case EImageBlitMode::GRAYSCALE_BODY_HIDE_SELECTION:
			setOverlayColor(originalPalette, Colors::TRANSPARENCY, true);
			break;
	}
}

void ScalableImageParameters::setOverlayColor(const SDL_Palette * originalPalette, const ColorRGBA & color, bool includeShadow)
{
	// SDL_SetPaletteColors, not a direct write to colors[] - it bumps SDL_Palette::version,
	// which is how a cached GPU texture notices this palette changed under it
	SDL_Color overlayColor = CSDL_Ext::toSDL(addColors(targetPalette[5], color));
	SDL_SetPaletteColors(palette, &overlayColor, 5, 1);

	if (includeShadow)
	{
		for (int i : {6,7})
		{
			SDL_Color shadowColor = CSDL_Ext::toSDL(addColors(targetPalette[i], color));
			SDL_SetPaletteColors(palette, &shadowColor, i, 1);
		}
	}
}

void ScalableImageParameters::shiftPalette(const SDL_Palette * originalPalette, uint32_t firstColorID, uint32_t colorsToMove, uint32_t distanceToMove)
{
	std::vector<SDL_Color> shifterColors(colorsToMove);

	for(uint32_t i=0; i<colorsToMove; ++i)
		shifterColors[(i+distanceToMove)%colorsToMove] = originalPalette->colors[firstColorID + i];

	SDL_SetPaletteColors(palette, shifterColors.data(), firstColorID, colorsToMove);
}

void ScalableImageParameters::setShadowTransparency(const SDL_Palette * originalPalette, float factor)
{
	ColorRGBA shadow50(0, 0, 0, 128 * factor);
	ColorRGBA shadow25(0, 0, 0,  64 * factor);

	std::array<SDL_Color, 5> colorsSDL = {
		originalPalette->colors[0],
		originalPalette->colors[1],
		originalPalette->colors[2],
		originalPalette->colors[3],
		originalPalette->colors[4]
	};

	// seems to be used unconditionally
	colorsSDL[0] = CSDL_Ext::toSDL(Colors::TRANSPARENCY);
	colorsSDL[1] = CSDL_Ext::toSDL(shadow25);
	colorsSDL[4] = CSDL_Ext::toSDL(shadow50);

	// seems to be used only if color matches
	if (colorsSimilar(originalPalette->colors[2], sourcePalette[2]))
		colorsSDL[2] = CSDL_Ext::toSDL(shadow25);

	if (colorsSimilar(originalPalette->colors[3], sourcePalette[3]))
		colorsSDL[3] = CSDL_Ext::toSDL(shadow50);

	// 2026-12-01：少数原版图把透明青色放在特殊色区的其他位置，例如草地战场的池塘障碍物 OBGRS01.DEF
	// （0 号黑、1 号白、2 号青，背景全是 2 号），按上面的规则 2 号保持原色，池塘带一整块青色方底。
	// H3 只拿纯青色当透明色，所以特殊色区里的纯青色一律透明
	for (size_t i = 1; i < colorsSDL.size(); ++i)
		if (originalPalette->colors[i].r == 0 && originalPalette->colors[i].g == 255 && originalPalette->colors[i].b == 255)
			colorsSDL[i] = CSDL_Ext::toSDL(Colors::TRANSPARENCY);

	SDL_SetPaletteColors(palette, colorsSDL.data(), 0, colorsSDL.size());
}

void ScalableImageParameters::adjustPalette(const SDL_Palette * originalPalette, EImageBlitMode blitMode, const ColorFilter & shifter, uint32_t colorsToSkipMask)
{
	// If shadow is enabled, following colors must be skipped unconditionally
	if (blitMode == EImageBlitMode::WITH_SHADOW || blitMode == EImageBlitMode::WITH_SHADOW_AND_SELECTION || blitMode == EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR)
		colorsToSkipMask |= (1 << 0) + (1 << 1) + (1 << 4);

	// Note: here we skip first colors in the palette that are predefined in H3 images
	for(int i = 0; i < palette->ncolors; i++)
	{
		if (i < std::size(sourcePalette) && colorsSimilar(sourcePalette[i], originalPalette->colors[i]))
			continue;

		if(i < std::numeric_limits<uint32_t>::digits && ((colorsToSkipMask >> i) & 1) == 1)
			continue;

		// SDL_SetPaletteColors, not a direct write to colors[] - it bumps SDL_Palette::version,
		// which is how a cached GPU texture notices this palette changed under it
		SDL_Color shiftedColor = CSDL_Ext::toSDL(shifter.shiftColor(CSDL_Ext::fromSDL(originalPalette->colors[i])));
		SDL_SetPaletteColors(palette, &shiftedColor, i, 1);
	}
}

ScalableImageShared::ScalableImageShared(const SharedImageLocator & locator, const std::shared_ptr<const ISharedImage> & baseImage)
	:locator(locator)
{
	scaled[1].body[0] = baseImage;
	assert(scaled[1].body[0] != nullptr);

	loadScaledImages(std::min(ENGINE->screenHandler().getScalingFactor(), locator.maxScale), PlayerColor::CANNOT_DETERMINE);
}

Point ScalableImageShared::dimensions() const
{
	return scaled[1].body[0]->dimensions();
}

void ScalableImageShared::exportBitmap(const boost::filesystem::path & path, const ScalableImageParameters & parameters) const
{
	scaled[1].body[0]->exportBitmap(path, parameters.palette);
}

bool ScalableImageShared::isTransparent(const Point & coords) const
{
	return scaled[1].body[0]->isTransparent(coords);
}

Rect ScalableImageShared::contentRect() const
{
	return scaled[1].body[0]->contentRect();
}

const ScalableImageShared::ImageType & ScalableImageShared::selectFlipped(FlippedImages & images, const ScalableImageParameters & parameters)
{
	int index = 0;

	if (parameters.flipVertical)
	{
		if (!images[index|1])
			images[index|1] = images[index]->verticalFlip();

		index |= 1;
	}

	if (parameters.flipHorizontal)
	{
		if (!images[index|2])
			images[index|2] = images[index]->horizontalFlip();

		index |= 2;
	}

	return images[index];
}

bool ScalableImageShared::anyVariantLoading(int scalingFactor, const ScalableImageParameters & parameters, bool overlayVisible) const
{
	const auto & variant = scaled.at(scalingFactor);

	const auto isLoading = [](const ImageType & image){ return image && image->isLoading(); };

	if (parameters.player != PlayerColor::CANNOT_DETERMINE && isLoading(variant.playerColored.at(1 + parameters.player.getNum())))
		return true;

	// 这一帧不画描边层时，描边还在放大也不用等它
	return isLoading(variant.shadow.at(0)) || isLoading(variant.body.at(0)) || (overlayVisible && isLoading(variant.overlay.at(0))) || isLoading(variant.bodyGrayscale.at(0));
}

template<typename DrawScaled, typename DrawNative>
bool ScalableImageShared::forEachLayer(int scalingFactor, const ScalableImageParameters & parameters, bool mirrorWhileDrawing, const DrawScaled & drawScaled, const DrawNative & drawNative)
{
	// either the caller mirrors as it draws and gets the plain image, or it gets a mirrored copy
	const ImageFlip flip = mirrorWhileDrawing ? ImageFlip{parameters.flipVertical, parameters.flipHorizontal} : ImageFlip{};

	// 模组帧图的 maxScale 限定最多加载到几倍图（模拟器的武侠角色只给到 2 倍，3 倍是没裁过的整张画布）：
	// 取不超过它的那一档，再拉伸到屏幕倍数去画。drawScaled 按屏幕倍数（调用方传进来的 scalingFactor）计算目标尺寸
	const int outputScale = scalingFactor;
	// 大地图放大时物件层比界面倍数更细：照界面倍数取图，另看有没有高清的那一档
	const int interfaceScale = ENGINE->screenHandler().getScalingFactor();
	const bool detailed = outputScale > interfaceScale && outputScale < scalingSize;
	scalingFactor = std::min({scalingFactor, interfaceScale, locator.maxScale});
	const uint8_t overlayAlpha = static_cast<int>(parameters.alphaValue) * parameters.ovelayColorMultiplier.a / 255;
	const bool overlayVisible = overlayAlpha != ColorRGBA::ALPHA_TRANSPARENT;
	const auto & drawLayer = [&](const ImageType & image, const ColorRGBA & color, uint8_t alpha, const ImageFlip & layerFlip)
	{
		return scalingFactor == outputScale ? drawNative(image, color, alpha, layerFlip) : drawScaled(image, color, alpha, layerFlip);
	};

	// something is being drawn from us again after the memory cache gave us up - build back what
	// it takes. The upscale runs on a worker, so the check below stands in until it lands.
	markDrawn();

	if(variantsReleased)
	{
		variantsReleased = false;
		++rebuiltTotal;
		loadScaledImages(scalingFactor, parameters.player);
		// 缓存放掉以后别处还拿着它（地图物件的动画一直留着），重建的放大版要重新记进缓存，否则从此不受上限管
		ENGINE->renderHandler().retainImage(locator, shared_from_this());
	}

	// 选中描边（悬停兵种时的轮廓）第一次要画时才加载
	if(overlayVisible && !scaled[scalingFactor].selectionOverlayPrepared
		&& (locator.layer == EImageBlitMode::ONLY_SELECTION || locator.layer == EImageBlitMode::WITH_SHADOW_AND_SELECTION))
	{
		scaled[scalingFactor].selectionOverlayPrepared = true;
		scaled[scalingFactor].overlay[0] = loadOrGenerateImage(EImageBlitMode::ONLY_SELECTION, scalingFactor, PlayerColor::CANNOT_DETERMINE, scaled[1].overlay[0]);
	}

	const auto & pick = [&](FlippedImages & images) -> const ImageType &
	{
		return mirrorWhileDrawing ? images[0] : selectFlipped(images, parameters);
	};

	if (anyVariantLoading(scalingFactor, parameters, overlayVisible))
	{
		// upscaling is still running - the 1x image is stretched to stand in for it
		RenderHandler::notifyPlaceholderDrawn();

		bool drawn = drawScaled(pick(scaled[1].body), parameters.colorMultiplier, parameters.alphaValue, flip);

		if (parameters.effectColorMultiplier.a != ColorRGBA::ALPHA_TRANSPARENT)
			drawn = drawScaled(pick(scaled[1].body), parameters.effectColorMultiplier, parameters.alphaValue, flip) && drawn;

		return drawn;
	}

	auto & variant = scaled.at(scalingFactor);
	bool drawn = true;

	if(detailed && !scaled[outputScale].detailPrepared)
		loadDetailImages(outputScale);

	// 高清的那一档就是画布的倍数，直接画
	const auto & drawDetail = [&](FlippedImages & images, const ColorRGBA & color, uint8_t alpha)
	{
		return drawNative(pick(images), color, alpha, flip);
	};

	// 2.5D 战场的立牌（套着仿射变换）另把影子投到地面上，图里自带的斜影不画；投影时只要本体的剪影
	const auto & transform = GpuResources::get().getImageTransform();
	const bool silhouette = transform && transform->silhouette;

	if (variant.shadow.at(0) && (!transform || transform->keepShadow))
		drawn = drawLayer(pick(variant.shadow), Colors::WHITE_TRUE, parameters.alphaValue, flip) && drawn;

	if (parameters.player != PlayerColor::CANNOT_DETERMINE && variant.playerColored.at(1 + parameters.player.getNum()))
	{
		// the player-coloured variant has never been mirrored - keep it that way here
		drawn = drawLayer(variant.playerColored.at(1 + parameters.player.getNum()), Colors::WHITE_TRUE, parameters.alphaValue, ImageFlip{}) && drawn;
	}
	else
	{
		if (detailed && scaled[outputScale].body.at(0))
			drawn = drawDetail(scaled[outputScale].body, parameters.colorMultiplier, parameters.alphaValue) && drawn;
		else if (variant.body.at(0))
			drawn = drawLayer(pick(variant.body), parameters.colorMultiplier, parameters.alphaValue, flip) && drawn;

		if (!silhouette && variant.bodyGrayscale.at(0) && parameters.effectColorMultiplier.a != ColorRGBA::ALPHA_TRANSPARENT)
			drawn = drawLayer(pick(variant.bodyGrayscale), parameters.effectColorMultiplier, parameters.alphaValue, flip) && drawn;
	}

	if (silhouette)
		return drawn;

	if (overlayVisible && detailed && scaled[outputScale].overlay.at(0))
		drawn = drawDetail(scaled[outputScale].overlay, parameters.ovelayColorMultiplier, overlayAlpha) && drawn;
	else if (overlayVisible && variant.overlay.at(0))
		drawn = drawLayer(pick(variant.overlay), parameters.ovelayColorMultiplier, overlayAlpha, flip) && drawn;

	return drawn;
}

void ScalableImageShared::draw(SDL_Surface * where, const Point & dest, const Rect * src, const ScalableImageParameters & parameters, int scalingFactor)
{
	forEachLayer(scalingFactor, parameters, false,
		[&](const ImageType & image, const ColorRGBA & color, uint8_t alpha, const ImageFlip &)
		{
			image->scaledDraw(where, parameters.palette, dimensions() * scalingFactor, dest, src, color, alpha, locator.layer);
			return true;
		},
		[&](const ImageType & image, const ColorRGBA & color, uint8_t alpha, const ImageFlip &)
		{
			image->draw(where, parameters.palette, dest, src, color, alpha, locator.layer);
			return true;
		});
}

bool ScalableImageShared::drawTexture(SDL_Renderer * renderer, const Point & dest, const Rect * src, const ScalableImageParameters & parameters, int scalingFactor)
{
	// mirroring during the draw needs the whole image: a source rectangle would have to be
	// mirrored along with it, so those keep taking the mirrored copy
	const bool mirrorWhileDrawing = src == nullptr;
	// 画到比界面倍数更细的画布上时，没有高清图的物件平滑拉大，和原来由合成器线性放大的样子一致
	const bool smooth = scalingFactor > ENGINE->screenHandler().getScalingFactor();

	return forEachLayer(scalingFactor, parameters, mirrorWhileDrawing,
		[&](const ImageType & image, const ColorRGBA & color, uint8_t alpha, const ImageFlip & flip)
		{
			return image->scaledDrawTexture(renderer, parameters.palette, dimensions() * scalingFactor, dest, src, color, alpha, locator.layer, flip, smooth);
		},
		[&](const ImageType & image, const ColorRGBA & color, uint8_t alpha, const ImageFlip & flip)
		{
			return image->drawTexture(renderer, parameters.palette, dest, src, color, alpha, locator.layer, flip);
		});
}

std::atomic<int64_t> ScalableImageShared::releasedTotal{0};
std::atomic<int64_t> ScalableImageShared::rebuiltTotal{0};

void ScalableImageShared::setPermanent(bool on)
{
	permanent = on;
}

void ScalableImageShared::releaseMemory()
{
	if(permanent)
		return;

	// The source at scale 1 stays: everything else is generated from it, and dropping it would
	// turn a rebuild into a file decode. The rest - upscales, mirrored copies, player colours,
	// grayscale - is what actually weighs, and it can all be made again.
	std::shared_ptr<const ISharedImage> source = scaled[1].body[0];

	for(ScaledImage & variant : scaled)
		variant = ScaledImage{};

	scaled[1].body[0] = source;
	variantsReleased = true;
	++releasedTotal;
}

size_t ScalableImageShared::bytesUsed() const
{
	// an image that cannot be flipped hands out itself for every flip, so the same instance
	// can sit in several slots - count it once
	std::set<const ISharedImage *> counted;
	size_t result = sizeof(ScalableImageShared);

	const auto & account = [&counted, &result](const ImageType & image)
	{
		if(image && counted.insert(image.get()).second)
			result += image->bytesUsed();
	};

	for(const auto & variant : scaled)
	{
		for(const auto & group : {variant.shadow, variant.body, variant.overlay, variant.bodyGrayscale})
			for(const auto & image : group)
				account(image);

		for(const auto & image : variant.playerColored)
			account(image);
	}

	return result;
}

const SDL_Palette * ScalableImageShared::getPalette() const
{
	return scaled[1].body[0]->getPalette();
}

std::shared_ptr<ScalableImageInstance> ScalableImageShared::createImageReference()
{
	return std::make_shared<ScalableImageInstance>(shared_from_this(), locator.layer);
}

ScalableImageInstance::ScalableImageInstance(const std::shared_ptr<ScalableImageShared> & image, EImageBlitMode blitMode)
	:image(image)
	,parameters(image->getPalette(), blitMode)
	,blitMode(blitMode)
{
	assert(image);
}

void ScalableImageInstance::scaleTo(const Point & size, EScalingAlgorithm algorithm)
{
	scaledImage = nullptr;

	auto newScaledImage = ENGINE->renderHandler().createImage(dimensions(), CanvasScalingPolicy::AUTO);

	newScaledImage->getCanvas().draw(*this, Point(0, 0));
	newScaledImage->scaleTo(size, algorithm);
	scaledImage = newScaledImage;
}

void ScalableImageInstance::exportBitmap(const boost::filesystem::path & path) const
{
	image->exportBitmap(path, parameters);
}

bool ScalableImageInstance::isTransparent(const Point & coords) const
{
	return image->isTransparent(coords);
}

Rect ScalableImageInstance::contentRect() const
{
	return image->contentRect();
}

Point ScalableImageInstance::dimensions() const
{
	if (scaledImage)
		return scaledImage->dimensions();
	return image->dimensions();
}

void ScalableImageInstance::setAlpha(uint8_t value)
{
	parameters.alphaValue = value;
}

void ScalableImageInstance::draw(SDL_Surface * where, const Point & pos, const Rect * src, int scalingFactor) const
{
	if (scaledImage)
		scaledImage->draw(where, pos, src, scalingFactor);
	else
		image->draw(where, pos, src, parameters, scalingFactor);
}

bool ScalableImageInstance::drawTexture(SDL_Renderer * renderer, const Point & pos, const Rect * src, int scalingFactor) const
{
	// 缩放过的实例是一张 CanvasImage：交给它建一次纹理并缓存。原来这里直接返回 false，画布每帧都退回
	// “新建临时表面、CPU 混合、整张上传”的路径（2026-11-28：铺满屏幕的主菜单背景因此只有 95 FPS）
	if (scaledImage)
		return scaledImage->drawTexture(renderer, pos, src, scalingFactor);

	return image->drawTexture(renderer, pos, src, parameters, scalingFactor);
}

void ScalableImageInstance::setOverlayColor(const ColorRGBA & color)
{
	parameters.ovelayColorMultiplier = color;

	if (parameters.palette)
		parameters.setOverlayColor(image->getPalette(), color, blitMode == EImageBlitMode::WITH_SHADOW_AND_SELECTION);
}

void ScalableImageInstance::setEffectColor(const ColorRGBA & color)
{
	parameters.effectColorMultiplier = color;

	if (parameters.palette)
	{
		const auto grayscaleFilter = ColorFilter::genMuxerShifter( { 0.299, 0.587, 0.114, 0}, { 0.299, 0.587, 0.114, 0}, { 0.299, 0.587, 0.114, 0}, 1);
		const auto effectStrengthFilter = ColorFilter::genRangeShifter( 0, 0, 0, color.r / 255.f, color.g / 255.f, color.b / 255.f);
		const auto effectFilter = ColorFilter::genCombined(grayscaleFilter, effectStrengthFilter);
		const auto effectiveFilter = ColorFilter::genInterpolated(ColorFilter::genEmptyShifter(), effectFilter, color.a / 255.f);

		parameters.adjustPalette(image->getPalette(), blitMode, effectiveFilter, 0);
	}

	if (color.a != ColorRGBA::ALPHA_TRANSPARENT)
		image->prepareEffectImage();
}

void ScalableImageInstance::playerColored(const PlayerColor & player)
{
	parameters.player = player;

	if (parameters.palette)
		parameters.playerColored(player);

	image->preparePlayerColoredImage(player);
}

void ScalableImageParameters::playerColored(PlayerColor playerColor)
{
	graphics->setPlayerPalette(palette, playerColor);
}

void ScalableImageInstance::shiftPalette(uint32_t firstColorID, uint32_t colorsToMove, uint32_t distanceToMove)
{
	if (parameters.palette)
		parameters.shiftPalette(image->getPalette(),firstColorID, colorsToMove, distanceToMove);
}

void ScalableImageInstance::adjustPalette(const ColorFilter & shifter, uint32_t colorsToSkipMask)
{
	if (parameters.palette)
		parameters.adjustPalette(image->getPalette(), blitMode, shifter, colorsToSkipMask);
}

void ScalableImageInstance::horizontalFlip()
{
	parameters.flipHorizontal = !parameters.flipHorizontal;
}

void ScalableImageInstance::verticalFlip()
{
	parameters.flipVertical = !parameters.flipVertical;
}

std::optional<EImageBlitMode> ScalableImageShared::bodyModeFor(EImageBlitMode layer)
{
	switch(layer)
	{
		case EImageBlitMode::OPAQUE:
		case EImageBlitMode::COLORKEY:
		case EImageBlitMode::SIMPLE:
			return layer;
		case EImageBlitMode::WITH_SHADOW_AND_SELECTION:
		case EImageBlitMode::ONLY_BODY_HIDE_SELECTION:
			return EImageBlitMode::ONLY_BODY_HIDE_SELECTION;
		case EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR:
		case EImageBlitMode::ONLY_BODY_HIDE_FLAG_COLOR:
			return EImageBlitMode::ONLY_BODY_HIDE_FLAG_COLOR;
		case EImageBlitMode::WITH_SHADOW:
		case EImageBlitMode::ONLY_BODY_IGNORE_OVERLAY:
			return EImageBlitMode::ONLY_BODY_IGNORE_OVERLAY;
		default:
			return std::nullopt;
	}
}

std::optional<EImageBlitMode> ScalableImageShared::shadowModeFor(EImageBlitMode layer)
{
	switch(layer)
	{
		case EImageBlitMode::WITH_SHADOW:
		case EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION:
		case EImageBlitMode::WITH_SHADOW_AND_SELECTION:
			return EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION;
		case EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR:
		case EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR:
			return EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR;
		default:
			return std::nullopt;
	}
}

std::optional<EImageBlitMode> ScalableImageShared::overlayModeFor(EImageBlitMode layer)
{
	switch(layer)
	{
		case EImageBlitMode::ONLY_FLAG_COLOR:
		case EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR:
			return EImageBlitMode::ONLY_FLAG_COLOR;
		// 选中描边不在这里加载：forEachLayer() 第一次要画描边时才加载
		default:
			return std::nullopt;
	}
}

ImageLocator ScalableImageShared::makeLoadingLocator(const SharedImageLocator & base, EImageBlitMode mode, int8_t scalingFactor, PlayerColor color)
{
	ImageLocator loadingLocator;

	loadingLocator.image = base.image;
	loadingLocator.defFile = base.defFile;
	loadingLocator.generateShadow = base.generateShadow;
	loadingLocator.generateOverlay = base.generateOverlay;
	loadingLocator.fullSize = base.fullSize;
	loadingLocator.margins = base.margins;
	loadingLocator.defFrame = base.defFrame;
	loadingLocator.defGroup = base.defGroup;
	loadingLocator.layer = mode;
	loadingLocator.scalingFactor = scalingFactor;
	loadingLocator.playerColored = color;
	return loadingLocator;
}

ImageLocator ScalableImageShared::makeDetailLocator(const SharedImageLocator & base, EImageBlitMode mode, int8_t scalingFactor)
{
	ImageLocator detailLocator;
	detailLocator.image = base.image;
	detailLocator.defFile = base.defFile;
	detailLocator.fullSize = base.fullSize;
	detailLocator.margins = base.margins;
	detailLocator.defFrame = base.defFrame;
	detailLocator.defGroup = base.defGroup;
	detailLocator.scalingFactor = scalingFactor;
	detailLocator.layer = mode;
	return detailLocator;
}

std::vector<ImageLocator> ScalableImageShared::plannedScaledLocators(const SharedImageLocator & base, int8_t scalingFactor)
{
	// 同 loadScaledImages()（不带玩家色）：本体、影子、玩家旗各一张，只算“文件里正好有这一档”的那次读取
	std::vector<ImageLocator> result;
	for(const auto & mode : {bodyModeFor(base.layer), shadowModeFor(base.layer), overlayModeFor(base.layer)})
		if(mode)
			result.push_back(makeLoadingLocator(base, *mode, scalingFactor, PlayerColor::CANNOT_DETERMINE));
	return result;
}

std::vector<ImageLocator> ScalableImageShared::plannedDetailLocators(const SharedImageLocator & base, int8_t scalingFactor)
{
	// 同 loadDetailImages()
	std::vector<ImageLocator> result;
	switch(base.layer)
	{
		case EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION:
		case EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR:
		case EImageBlitMode::ONLY_SELECTION:
			break;
		case EImageBlitMode::ONLY_FLAG_COLOR:
			result.push_back(makeDetailLocator(base, EImageBlitMode::ONLY_FLAG_COLOR, scalingFactor));
			break;
		case EImageBlitMode::WITH_SHADOW_AND_FLAG_COLOR:
			result.push_back(makeDetailLocator(base, EImageBlitMode::ONLY_FLAG_COLOR, scalingFactor));
			result.push_back(makeDetailLocator(base, EImageBlitMode::ONLY_BODY_HIDE_FLAG_COLOR, scalingFactor));
			break;
		default:
			result.push_back(makeDetailLocator(base, EImageBlitMode::ONLY_BODY_IGNORE_OVERLAY, scalingFactor));
			break;
	}
	return result;
}

bool ScalableImageShared::needsScaledImages(int8_t scalingFactor) const
{
	return variantsReleased || (scalingFactor > 1 && scalingFactor < scalingSize && scaled[scalingFactor].body[0] == nullptr);
}

bool ScalableImageShared::needsDetailImages(int8_t scalingFactor) const
{
	return scalingFactor > 0 && scalingFactor < scalingSize && (variantsReleased || !scaled[scalingFactor].detailPrepared);
}

std::shared_ptr<const ISharedImage> ScalableImageShared::loadOrGenerateImage(EImageBlitMode mode, int8_t scalingFactor, PlayerColor color, ImageType upscalingSource) const
{
	ImageLocator loadingLocator = makeLoadingLocator(locator, mode, scalingFactor, color);

	// best case - requested image is already available in filesystem
	auto loadedFullMatchImage = ENGINE->renderHandler().loadScaledImage(loadingLocator);
	if (loadedFullMatchImage)
		return loadedFullMatchImage;

	// optional images for 1x resolution - only try load them, don't attempt to generate
	bool optionalImage =
		mode == EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR ||
		mode == EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION ||
		mode == EImageBlitMode::ONLY_FLAG_COLOR ||
		mode == EImageBlitMode::ONLY_SELECTION ||
		mode == EImageBlitMode::GRAYSCALE_BODY_HIDE_SELECTION ||
		color != PlayerColor::CANNOT_DETERMINE;

	if (scalingFactor == 1)
	{
		// this block should never be called for 'body' layer - that image is loaded unconditionally before construction
		assert(optionalImage);
		return nullptr;
	}

	// alternatively, find largest pre-scaled image, load it and rescale to desired scaling
	for (int8_t scaling = static_cast<int8_t>(locator.maxScale); scaling > 0; --scaling)
	{
		loadingLocator.scalingFactor = scaling;
		auto loadedImage = ENGINE->renderHandler().loadScaledImage(loadingLocator);
		if (loadedImage)
		{
			if (scaling == 1)
			{
				if (optionalImage)
				{
					ScalableImageParameters parameters(getPalette(), mode);
					return loadedImage->scaleInteger(scalingFactor, parameters.palette, mode);
				}
			}
			else
			{
				Point targetSize = scaled[1].body[0]->dimensions() * scalingFactor;
				return loadedImage->scaleTo(targetSize, nullptr);
			}
		}
	}

	// a true-color image has no palette to recolor, so its player-colored variant is the plain
	// image - which may come pre-scaled, unlike the upscaled 1x copy generated below
	if (color != PlayerColor::CANNOT_DETERMINE && !getPalette())
		return loadOrGenerateImage(mode, scalingFactor, PlayerColor::CANNOT_DETERMINE, scaled[1].body[0]);

	// 真彩色图没有调色板，没法从本体里分出影子、玩家旗、选中描边：哪个倍数都没有这一层的文件（-SHADOW、-OVERLAY），
	// 就是没有这一层。不能退回去放大本体，否则本体会被当成影子再画一遍，或整张按占领方颜色染色
	const bool separateLayerOnly =
		mode == EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR ||
		mode == EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION ||
		mode == EImageBlitMode::ONLY_FLAG_COLOR ||
		mode == EImageBlitMode::ONLY_SELECTION;
	if (separateLayerOnly && !getPalette())
		return nullptr;

	ScalableImageParameters parameters(getPalette(), mode);
	// if all else fails - use base (presumably, indexed) image and convert it to desired form
	if (color != PlayerColor::CANNOT_DETERMINE && parameters.palette)
		parameters.playerColored(color);

	if (upscalingSource)
		return upscalingSource->scaleInteger(scalingFactor, parameters.palette, mode);
	else
		return scaled[1].body[0]->scaleInteger(scalingFactor, parameters.palette, mode);
}

void ScalableImageShared::loadScaledImages(int8_t scalingFactor, PlayerColor color)
{
	// 各层用哪种模式见 bodyModeFor() 等，预读（plannedScaledLocators）照同一张表
	const auto bodyMode = bodyModeFor(locator.layer);

	if (scaled[scalingFactor].body[0] == nullptr && scalingFactor != 1 && bodyMode)
		scaled[scalingFactor].body[0] = loadOrGenerateImage(*bodyMode, scalingFactor, PlayerColor::CANNOT_DETERMINE, scaled[1].body[0]);

	if (color != PlayerColor::CANNOT_DETERMINE && scaled[scalingFactor].playerColored[1+color.getNum()] == nullptr && bodyMode)
		scaled[scalingFactor].playerColored[1+color.getNum()] = loadOrGenerateImage(*bodyMode, scalingFactor, color, scaled[1].playerColored[1+color.getNum()]);

	if (const auto shadowMode = shadowModeFor(locator.layer); scaled[scalingFactor].shadow[0] == nullptr && shadowMode)
		scaled[scalingFactor].shadow[0] = loadOrGenerateImage(*shadowMode, scalingFactor, PlayerColor::CANNOT_DETERMINE, scaled[1].shadow[0]);

	if (const auto overlayMode = overlayModeFor(locator.layer); scaled[scalingFactor].overlay[0] == nullptr && overlayMode)
		scaled[scalingFactor].overlay[0] = loadOrGenerateImage(*overlayMode, scalingFactor, PlayerColor::CANNOT_DETERMINE, scaled[1].overlay[0]);
}

void ScalableImageShared::loadDetailImages(int8_t scalingFactor)
{
	ScaledImage & variant = scaled.at(scalingFactor);
	variant.detailPrepared = true;

	// 读哪几张见 plannedDetailLocators()，预读照同一张表
	for(const ImageLocator & detailLocator : plannedDetailLocators(locator, scalingFactor))
	{
		ImageType image = ENGINE->renderHandler().loadScaledImage(detailLocator);
		if(detailLocator.layer == EImageBlitMode::ONLY_FLAG_COLOR)
			variant.overlay[0] = image;
		else
			variant.body[0] = image;
	}
}

void ScalableImageShared::preparePlayerColoredImage(PlayerColor color)
{
	loadScaledImages(std::min(ENGINE->screenHandler().getScalingFactor(), locator.maxScale), color);
}

void ScalableImageShared::prepareEffectImage()
{
	int scalingFactor = std::min(ENGINE->screenHandler().getScalingFactor(), locator.maxScale);

	if (scaled[scalingFactor].bodyGrayscale[0] == nullptr)
	{
		switch(locator.layer)
		{
			case EImageBlitMode::WITH_SHADOW_AND_SELECTION:
				scaled[scalingFactor].bodyGrayscale[0] = loadOrGenerateImage(EImageBlitMode::GRAYSCALE_BODY_HIDE_SELECTION, scalingFactor, PlayerColor::CANNOT_DETERMINE, scaled[1].bodyGrayscale[0]);
				break;
			default:
				break;
		}
	}
}
