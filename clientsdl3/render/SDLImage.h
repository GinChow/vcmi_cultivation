/*
 * SDLImage.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "IImage.h"
#include "lib/Point.h"

class JsonNode;

class CDefFile;

struct SDL_Surface;
struct SDL_Palette;
struct SDL_Texture;
struct SDL_Renderer;

/*
 * Wrapper around SDL_Surface
 */
class SDLImageShared final : public ISharedImage, public std::enable_shared_from_this<SDLImageShared>, boost::noncopyable
{
	//Surface without empty borders
	SDL_Surface * surf = nullptr;

	SDL_Palette * originalPalette = nullptr;
	//size of left and top borders
	Point margins;
	//total size including borders
	Point fullSize;

	std::atomic_bool upscalingInProgress = false;
	bool asyncUpscale = true;

	/// Set when the source surface already holds color multiplied by its alpha, as compositing
	/// onto a transparent surface leaves it - such a texture must not be multiplied a second time
	bool premultipliedAlpha = false;

	/// 普通纹理：照 surf 原样上传（颜色没乘 alpha）。调色板图只有这一份；无调色板的图平常不建它，
	/// 只在“不混合直接覆盖”（OPAQUE）画一张带半透明像素的图时才建：预乘过的颜色在那种画法下会变暗
	mutable SDL_Texture * texture = nullptr;
	/// Palette the texture was built with, and the renderer generation it belongs to. The
	/// palette is mutated in place (recoloring, overlay pulses, ...), so its own pointer never
	/// changes - SDL_Palette::version is what actually tells a stale build from a current one.
	mutable SDL_Palette * texturePalette = nullptr;
	mutable uint32_t texturePaletteVersion = 0;
	mutable uint32_t textureGeneration = 0;

	/// 预乘纹理：颜色已乘 alpha。无调色板的图平常只有这一份（2026-12-27 合并，原先普通画法、平滑拉伸各建一份）：
	/// 平滑拉伸必须用它（普通纹理的透明像素颜色是 0，线性取样会在轮廓上带出一圈黑边），普通画法换成预乘混合，结果和普通纹理一样
	mutable SDL_Texture * premultipliedTexture = nullptr;
	mutable uint32_t premultipliedTextureGeneration = 0;
	SDL_Texture * getPremultipliedTexture() const;

	/// 有没有不完全不透明的像素（含色键）：-1 还没查，只在 OPAQUE 画法时才查一次
	mutable int8_t translucency = -1;
	bool hasTranslucentPixels() const;

	/// Frees the cached textures unless the renderer that owned them is already gone
	void dropTexture() const;
	/// 只放掉普通纹理（调色板变了要重建它时用），预乘纹理不受影响
	void dropStraightTexture() const;

	// Keep the original palette, in order to do color switching operation
	void savePalette();

	void optimizeSurface();

public:
	//Load image from def file
	SDLImageShared(const CDefFile *data, size_t frame, size_t group=0);
	//Load from bitmap file
	SDLImageShared(const ImagePath & filename, bool optimizeImage=true);
	//Create using existing surface, extraRef will increase refcount on SDL_Surface
	SDLImageShared(SDL_Surface * from, bool premultipliedAlpha = false);
	~SDLImageShared();

	/// Creates image at specified scaling factor from source image
	static std::shared_ptr<SDLImageShared> createScaled(const SDLImageShared * from, int integerScaleFactor, EScalingAlgorithm algorithm);

	void scaledDraw(SDL_Surface * where, SDL_Palette * palette, const Point & scaling, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode) const override;
	void draw(SDL_Surface * where, SDL_Palette * palette, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode) const override;
	bool drawTexture(SDL_Renderer * renderer, SDL_Palette * palette, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode, const ImageFlip & flip) const override;
	bool scaledDrawTexture(SDL_Renderer * renderer, SDL_Palette * palette, const Point & scaleTo, const Point & dest, const Rect * src, const ColorRGBA & colorMultiplier, uint8_t alpha, EImageBlitMode mode, const ImageFlip & flip, bool smooth) const override;

	/// Returns a GPU texture holding this image, or nullptr if one cannot be created.
	/// Owned by this image; never destroy the returned pointer.
	/// 这是普通纹理（颜色没乘 alpha）；画图时无调色板的图走预乘纹理，见 scaledDrawTexture()
	SDL_Texture * getTexture(SDL_Palette * palette) const;

	/// 无调色板的图因为 OPAQUE 画半透明图而另建普通纹理的次数（诊断用，VCMI_MEMSTATS 打出来）
	static std::atomic<int> straightFallbackBuilds;

	void exportBitmap(const boost::filesystem::path & path, SDL_Palette * palette) const override;
	Point dimensions() const override;
	bool isTransparent(const Point & coords) const override;
	Rect contentRect() const override;

	bool isLoading() const override;
	size_t bytesUsed() const override;
	void setAsyncUpscale(bool on) override;
	bool getAsyncUpscale() const override;

	const SDL_Palette * getPalette() const override;

	[[nodiscard]] std::shared_ptr<const ISharedImage> horizontalFlip() const override;
	[[nodiscard]] std::shared_ptr<const ISharedImage> verticalFlip() const override;
	[[nodiscard]] std::shared_ptr<const ISharedImage> scaleInteger(int factor, SDL_Palette * palette, EImageBlitMode blitMode) const override;
	[[nodiscard]] std::shared_ptr<const ISharedImage> scaleTo(const Point & size, SDL_Palette * palette) const override;

	std::shared_ptr<SDLImageShared> drawShadow(bool doSheer) const;
	std::shared_ptr<SDLImageShared> drawOutline(const ColorRGBA & color, int thickness) const;

	void setMargins(const Point & newMargins);
	void setFullSize(const Point & newSize);

	friend class SDLImageLoader;
};
