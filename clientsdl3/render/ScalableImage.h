/*
 * ScalableImage.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "IImage.h"
#include "render/ICacheableAsset.h"
#include "render/ImageLocator.h"
#include "render/Colors.h"

#include "lib/Color.h"

struct SDL_Palette;

class ScalableImageInstance;
class CanvasImage;

struct ScalableImageParameters : boost::noncopyable
{
	SDL_Palette * palette = nullptr;

	ColorRGBA colorMultiplier = Colors::WHITE_TRUE;
	ColorRGBA ovelayColorMultiplier = Colors::WHITE_TRUE;
	ColorRGBA effectColorMultiplier = Colors::TRANSPARENCY;

	PlayerColor player = PlayerColor::CANNOT_DETERMINE;
	uint8_t alphaValue = 255;

	bool flipVertical = false;
	bool flipHorizontal = false;

	ScalableImageParameters(const SDL_Palette * originalPalette, EImageBlitMode blitMode);
	~ScalableImageParameters();

	void setShadowTransparency(const SDL_Palette * originalPalette, float factor);
	void shiftPalette(const SDL_Palette * originalPalette, uint32_t firstColorID, uint32_t colorsToMove, uint32_t distanceToMove);
	void playerColored(PlayerColor player);
	void setOverlayColor(const SDL_Palette * originalPalette, const ColorRGBA & color, bool includeShadow);
	void preparePalette(const SDL_Palette * originalPalette, EImageBlitMode blitMode);
	void adjustPalette(const SDL_Palette * originalPalette, EImageBlitMode blitMode, const ColorFilter & shifter, uint32_t colorsToSkipMask);
};

class ScalableImageShared final : public ICacheableAsset, public std::enable_shared_from_this<ScalableImageShared>, boost::noncopyable
{
	static constexpr int scalingSize = 7; // 0-4 为界面倍数，6 为大地图放大时的高清图（Sprites6x）。TODO: switch to 1-4 since there is no '0' scaling
	static constexpr int maxFlips = 4;

	using ImageType = std::shared_ptr<const ISharedImage>;
	using FlippedImages = std::array<ImageType, maxFlips>;
	using PlayerColoredImages = std::array<ImageType, PlayerColor::PLAYER_LIMIT_I + 1>; // all valid colors+neutral

	struct ScaledImage
	{
		/// Upscaled shadow of our image, may be null
		FlippedImages shadow;

		/// Upscaled main part of our image, may be null
		FlippedImages body;

		/// Upscaled overlay (player color, selection highlight) of our image, may be null
		FlippedImages overlay;
		/// 选中描边（悬停兵种时的轮廓）按需加载过没有：平时不画就不加载，省下兵种每帧一张描边图的内存
		bool selectionOverlayPrepared = false;
		/// 高清图（Sprites6x）找过没有：多数物件没有，找一次就记住
		bool detailPrepared = false;

		/// Upscaled grayscale version of body, for special effects in combat (e.g clone / petrify / berserk)
		FlippedImages bodyGrayscale;

		/// player-colored images of this particular scale, mostly for UI. These are never flipped in h3
		PlayerColoredImages playerColored;
	};

	/// 1x-4x images. body for 1x scaling is guaranteed to be loaded
	std::array<ScaledImage, scalingSize> scaled;

	/// Locator of this image, for loading additional (e.g. upscaled) images
	const SharedImageLocator locator;

	/// Set when releaseMemory() dropped the generated variants. The next draw builds them again,
	/// standing in with the stretched 1x image until that finishes.
	bool variantsReleased = false;

	/// If set, releaseMemory() keeps everything
	std::atomic<bool> permanent = false;

	std::shared_ptr<const ISharedImage> loadOrGenerateImage(EImageBlitMode mode, int8_t scalingFactor, PlayerColor color, ImageType upscalingSource) const;

	/// Picks the variant matching the requested flips, generating it on first use
	static const ImageType & selectFlipped(FlippedImages & images, const ScalableImageParameters & parameters);

	/// Walks the composed layers back to front: drawScaled while an upscale is pending, drawNative
	/// otherwise. Both take (const ImageType &, const ColorRGBA &, uint8_t, const ImageFlip &) -> bool, conjoined.
	template<typename DrawScaled, typename DrawNative>
	bool forEachLayer(int scalingFactor, const ScalableImageParameters & parameters, bool mirrorWhileDrawing, const DrawScaled & drawScaled, const DrawNative & drawNative);

	/// True while any variant needed for this draw is still being upscaled, in which case
	/// only the 1x image may be used
	bool anyVariantLoading(int scalingFactor, const ScalableImageParameters & parameters, bool overlayVisible) const;

	void loadScaledImages(int8_t scalingFactor, PlayerColor color);
	/// 第一次画到比界面倍数更细的画布上时，读高清的本体、玩家旗（没有文件就留空）。影子本来就虚，不另做高清
	void loadDetailImages(int8_t scalingFactor);

public:
	ScalableImageShared(const SharedImageLocator & locator, const std::shared_ptr<const ISharedImage> & baseImage);

	Point dimensions() const;
	void exportBitmap(const boost::filesystem::path & path, const ScalableImageParameters & parameters) const;
	bool isTransparent(const Point & coords) const;
	Rect contentRect() const;
	void draw(SDL_Surface * where, const Point & dest, const Rect * src, const ScalableImageParameters & parameters, int scalingFactor);
	bool drawTexture(SDL_Renderer * renderer, const Point & dest, const Rect * src, const ScalableImageParameters & parameters, int scalingFactor);

	const SDL_Palette * getPalette() const;

	/// Estimated memory footprint, for cache accounting
	size_t bytesUsed() const override;
	void releaseMemory() override;

	/// Makes the image keep all its variants when cache drops it
	void setPermanent(bool on);

	std::shared_ptr<ScalableImageInstance> createImageReference();

	void prepareEffectImage();
	void preparePlayerColoredImage(PlayerColor color);
};

class ScalableImageInstance final : public IImage
{
	friend class ScalableImageShared;

	std::shared_ptr<ScalableImageShared> image;
	std::shared_ptr<CanvasImage> scaledImage;

	ScalableImageParameters parameters;
	EImageBlitMode blitMode;

public:
	ScalableImageInstance(const std::shared_ptr<ScalableImageShared> & image, EImageBlitMode blitMode);

	void scaleTo(const Point & size, EScalingAlgorithm algorithm) override;
	void exportBitmap(const boost::filesystem::path & path) const override;
	bool isTransparent(const Point & coords) const override;
	Rect contentRect() const override;
	Point dimensions() const override;
	void setAlpha(uint8_t value) override;
	void draw(SDL_Surface * where, const Point & pos, const Rect * src, int scalingFactor) const override;
	bool drawTexture(SDL_Renderer * renderer, const Point & pos, const Rect * src, int scalingFactor) const override;
	void setOverlayColor(const ColorRGBA & color) override;
	void setEffectColor(const ColorRGBA & color) override;
	void playerColored(const PlayerColor & player) override;
	void shiftPalette(uint32_t firstColorID, uint32_t colorsToMove, uint32_t distanceToMove) override;
	void adjustPalette(const ColorFilter & shifter, uint32_t colorsToSkipMask) override;

	void horizontalFlip();
	void verticalFlip();
};

