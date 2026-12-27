/*
 * IRenderHandler.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "ImageLocator.h"

class Services;

struct SDL_Surface;

class IFont;
class IImage;
class CAnimation;
class CanvasImage;
class SDLImageShared;
class AssetGenerator;
class ICacheableAsset;
enum class EImageBlitMode : uint8_t;
enum class CanvasScalingPolicy;
enum EFonts : int8_t;

class IRenderHandler : public boost::noncopyable
{
public:
	virtual ~IRenderHandler() = default;

	/// Must be called once LIBRARY loading is over to initialize icons
	virtual void onLibraryLoadingFinished(const Services * services) = 0;

	/// Loads image using given path
	virtual std::shared_ptr<IImage> loadImage(const ImageLocator & locator) = 0;
	virtual std::shared_ptr<IImage> loadImage(const ImagePath & path, EImageBlitMode mode) = 0;
	virtual std::shared_ptr<IImage> loadImage(const AnimationPath & path, int frame, int group, EImageBlitMode mode) = 0;

	/// Loads single upscaled image without auto-scaling support
	virtual std::shared_ptr<SDLImageShared> loadScaledImage(const ImageLocator & locator) = 0;

	/// Creates image which can be used as target for drawing on
	virtual std::shared_ptr<CanvasImage> createImage(const Point & size, CanvasScalingPolicy scalingPolicy) = 0;

	/// Loads animation using given path
	virtual std::shared_ptr<CAnimation> loadAnimation(const AnimationPath & path, EImageBlitMode mode) = 0;

	/// Returns font with specified identifer
	virtual std::shared_ptr<const IFont> loadFont(EFonts font) = 0;

	virtual void exportGeneratedAssets() = 0;

	virtual std::shared_ptr<AssetGenerator> getAssetGenerator() = 0;

	virtual void updateGeneratedAssets() = 0;

	/// Counts draws that fell back to the stretched stand-in of an unfinished upscale. A tile
	/// whose count did not move was drawn from final images.
	virtual uint32_t getPlaceholderDrawCount() const = 0;

	/// Hands assets the memory cache gave up back what they can rebuild. Rendering thread only,
	/// since freeing an image touches the same data a draw would read.
	virtual void reclaimEvictedAssets() {}
	/// 别的线程在界面锁外读图、备图期间先不回收，免得主线程正好在放同一张图的数据。开始时必须拿着界面锁；可以套着用
	virtual void pauseReclaim(bool pause) {}

	/// 多线程把一批图读进内存，并以 group 为名一直留着（内存缓存清不掉），到同名的下一批来替换为止。
	/// 之后按同样的定位去取就直接命中。不支持的后端什么都不做，调用方照旧一张张读
	virtual void keepImages(const std::string & group, const std::vector<ImageLocator> & locators) {}

	/// 交给内存缓存记账（2026-12-22）：缓存放掉后又被画到、重建了的图（按图的定位键），
	/// 以及图以外的显卡资源（按字符串键，如 drawMesh 的部件图集）。不交的话它们不受缓存上限管
	virtual void retainImage(const SharedImageLocator & key, const std::shared_ptr<ICacheableAsset> & asset) {}
	virtual void retainAsset(const std::string & key, const std::shared_ptr<ICacheableAsset> & asset) {}

	/// 预读（2026-12-22）：这些图快要画到了。渲染线程上调：挑出还没读过、或被缓存放掉了的，交给后台线程先解码，
	/// 显卡贴图仍在第一次画到时才建。outputScale 是要画到的画布倍数（比界面倍数细时另读高清图）。返回交出去几张
	virtual size_t prefetchImages(const std::vector<ImageLocator> & locators, int outputScale) { return 0; }
	/// 小内存档（2026-12-27，见 RenderHandler 的 memoryTier）：不用 6 倍高清图、地面材质图集减半
	virtual bool lowMemoryTier() const { return false; }
	/// 系统报内存紧张（background 为 false）或已切到后台（true）时调：收缩图片缓存、丢掉预读。在主线程上调
	virtual void onMemoryPressure(bool background) {}
	/// 后台还排着不少预读、或预读区快满了：这时不必再找要预读的
	virtual bool prefetchSaturated() const { return true; }
};
