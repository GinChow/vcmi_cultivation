/*
 * RenderHandler.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "MemoryBudgetedCache.h"
#include "render/IRenderHandler.h"
#include "render/CDefFile.h"

class EntityService;

class CDefFile;
class SDLImageShared;
class ScalableImageShared;
class AssetGenerator;
class HdImageLoader;

class RenderHandler final : public IRenderHandler
{
	/// Bumped on every draw that had to use a stand-in for an unfinished upscale
	static std::atomic<uint32_t> placeholderDraws;

	using AnimationLayoutMap = std::map<size_t, std::vector<ImageLocator>>;

	std::map<AnimationPath, std::map<int, std::map<int, std::pair<std::string, CDefFile::SSpriteDef>>>> animationSpriteDefs;
	std::map<AnimationPath, std::weak_ptr<CDefFile>> animationFiles;

	/// The weak maps only find an asset while somebody else still holds it. This keeps the
	/// most recently used ones alive so they are not decoded again on the next frame.
	MemoryBudgetedCache retainedAssets;
	std::map<AnimationPath, AnimationLayoutMap> animationLayouts;
	std::map<SharedImageLocator, std::weak_ptr<ScalableImageShared>> imageFiles;
	std::map<EFonts, std::shared_ptr<const IFont>> fonts;
	std::shared_ptr<AssetGenerator> assetGenerator;
	std::shared_ptr<HdImageLoader> hdImageLoader;
	
	std::mutex animationCacheMutex;

	/// Recursive, since layout is returned by reference and has to stay locked while the caller reads it
	std::recursive_mutex animationLayoutMutex;
	std::mutex imageCacheMutex;

	std::pair<std::string, CDefFile::SSpriteDef> getAnimationSpriteDef(const AnimationPath & path, int frame, int group);
	ImagePath getAnimationFrameName(const AnimationPath & path, int frame, int group);
	std::shared_ptr<CDefFile> getAnimationFile(const AnimationPath & path);
	AnimationLayoutMap & getAnimationLayout(const AnimationPath & path, int scalingFactor, EImageBlitMode mode);
	void initFromJson(AnimationLayoutMap & layout, const JsonNode & config, EImageBlitMode mode) const;
	void applyJsonConfigs(AnimationLayoutMap & layout, const AnimationPath & path, EImageBlitMode mode) const;

	void addImageListEntry(size_t index, size_t group, const std::string & listName, const std::string & imageName);
	void addImageListEntries(const EntityService * service);
	void storeCachedImage(const ImageLocator & locator, std::shared_ptr<ScalableImageShared> image);

	std::shared_ptr<ScalableImageShared> loadImageImpl(const ImageLocator & config);

	/// Generates and upscales all frames of palette-animated terrains and rivers, which is too slow to do when such tile is first drawn
	void preloadPaletteShiftedFrames();

	std::vector<std::shared_ptr<ScalableImageShared>> paletteShiftedFrames;

	/// 有几处正在界面锁外备图（pauseReclaim）
	std::atomic<int> reclaimPauses = 0;

	/// keepImages 留着的图，按组名
	std::map<std::string, std::vector<std::shared_ptr<ScalableImageShared>>> keptImages;
	std::mutex keptImagesMutex;

	/// 补全定位："deffile.def:0:5" 这种写法拆开，没指定倍数的用界面倍数
	ImageLocator resolveLocator(const ImageLocator & locator) const;

	std::shared_ptr<ISharedImage> loadImageFromFileUncached(const ImageLocator & locator);

	ImageLocator getLocatorForAnimationFrame(const AnimationPath & path, int frame, int group, int scaling, EImageBlitMode mode);

	int getScalingFactor() const;

	/// 预读（2026-12-22）。预读区按读图定位对号：与 loadScaledImage 收到的定位一模一样才算
	struct PrefetchKey
	{
		SharedImageLocator shared;
		PlayerColor player;
		int8_t scale;
		bool operator<(const PrefetchKey & other) const
		{
			if(scale != other.scale)
				return scale < other.scale;
			if(player != other.player)
				return player < other.player;
			return shared < other.shared;
		}
	};
	struct PrefetchedImage
	{
		std::shared_ptr<SDLImageShared> image;
		int64_t bytes = 0;
		uint32_t frame = 0;
	};
	/// 交给后台的一张：base 从没读过（连本体带界面倍数的放大图一起读）；scaled 被缓存放掉了（放大图解进预读区）；detail 要高清图
	struct PrefetchJob
	{
		ImageLocator locator;
		int8_t scale = 1;
		int8_t outputScale = 1;
		bool base = false;
		bool scaled = false;
		bool detail = false;
	};
	std::mutex prefetchMutex;
	std::map<PrefetchKey, PrefetchedImage> prefetchedImages;
	/// 已交给后台、还没做完的（按本体定位），免得同一张排两次
	std::set<SharedImageLocator> prefetchPending;
	std::atomic<int> prefetchTasks{0};
	std::atomic<int64_t> prefetchQueued{0};
	std::atomic<int64_t> prefetchBuilt{0};
	std::atomic<int64_t> prefetchStored{0};
	std::atomic<int64_t> prefetchTaken{0};
	std::atomic<int64_t> prefetchExpired{0};

	static PrefetchKey prefetchKey(const ImageLocator & locator);
	/// 后台线程上：照原样读这一档文件，放进预读区
	void storePrefetched(const ImageLocator & locator);
	void runPrefetchJob(const PrefetchJob & job);
	/// 渲染线程上：丢掉放了太久没人取的
	/// 丢掉放了 maxAgeFrames 帧以上没人取的；0 是全丢
	void expirePrefetched(uint32_t maxAgeFrames = 600);

	/// 内存分档后的正常上限；内存告急时临时减半，到 pressureUntil（毫秒）再恢复
	size_t normalBudget = 0;
	uint64_t pressureUntil = 0;
	/// 内存告急后这段时间（毫秒）不预读
	uint64_t prefetchPausedUntil = 0;
	/// 测试用：VCMI_TEST_MEMORY_PRESSURE，见 reclaimEvictedAssets
	void firePressureTestHook();

	/// 原来的 loadScaledImage：照定位挑文件、读进来
	std::shared_ptr<SDLImageShared> loadScaledImageUncached(const ImageLocator & locator);

public:
	/// Records that a draw used a stand-in for an image that is still being upscaled
	static void notifyPlaceholderDrawn();

	uint32_t getPlaceholderDrawCount() const override;
	void reclaimEvictedAssets() override;
	void pauseReclaim(bool pause) override;
	void keepImages(const std::string & group, const std::vector<ImageLocator> & locators) override;
	void retainImage(const SharedImageLocator & key, const std::shared_ptr<ICacheableAsset> & asset) override;
	void retainAsset(const std::string & key, const std::shared_ptr<ICacheableAsset> & asset) override;
	void logMemoryStats();
	size_t prefetchImages(const std::vector<ImageLocator> & locators, int outputScale) override;
	bool prefetchSaturated() const override;
	bool lowMemoryTier() const override;
	void onMemoryPressure(bool background) override;

	RenderHandler();
	~RenderHandler();

	// IRenderHandler implementation
	void onLibraryLoadingFinished(const Services * services) override;

	std::shared_ptr<IImage> loadImage(const ImageLocator & locator) override;
	std::shared_ptr<IImage> loadImage(const ImagePath & path, EImageBlitMode mode) override;
	std::shared_ptr<IImage> loadImage(const AnimationPath & path, int frame, int group, EImageBlitMode mode) override;

	std::shared_ptr<SDLImageShared> loadScaledImage(const ImageLocator & locator) override;

	std::shared_ptr<CAnimation> loadAnimation(const AnimationPath & path, EImageBlitMode mode) override;

	std::shared_ptr<CanvasImage> createImage(const Point & size, CanvasScalingPolicy scalingPolicy) override;

	/// Returns font with specified identifer
	std::shared_ptr<const IFont> loadFont(EFonts font) override;

	void exportGeneratedAssets() override;

	std::shared_ptr<AssetGenerator> getAssetGenerator() override;
	void updateGeneratedAssets() override;
};
