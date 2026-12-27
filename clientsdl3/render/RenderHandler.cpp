/*
 * RenderHandler.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "RenderHandler.h"

#include <SDL3/SDL_cpuinfo.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_events.h>

#include "GpuResources.h"
#include "../../client/filters/xBRZ/xbrz.h"
#include "Canvas.h"

#include "SDLImage.h"
#include "ScalableImage.h"
#include "FontChain.h"

#include "GameEngine.h"

#include "render/AssetGenerator.h"
#include "render/CAnimation.h"
#include "CanvasImage.h"
#include "render/CDefFile.h"
#include "render/Colors.h"
#include "render/ColorFilter.h"
#include "IScreenHandler.h"
#include "render/hdEdition/HdImageLoader.h"

#include "lib/AsyncRunner.h"
#include "lib/CConfigHandler.h"
#include "lib/CThreadHelper.h"
#include "lib/ExceptionsCommon.h"
#include "lib/VCMIDirs.h"
#include "lib/constants/StringConstants.h"
#include "lib/entities/building/CBuilding.h"
#include "lib/entities/faction/CTown.h"
#include "lib/entities/faction/CTownHandler.h"
#include "lib/filesystem/Filesystem.h"
#include "lib/json/JsonUtils.h"

#include <vcmi/ArtifactService.h>
#include <vcmi/CreatureService.h>
#include <vcmi/Entity.h>
#include <vcmi/FactionService.h>
#include <vcmi/HeroTypeService.h>
#include <vcmi/Services.h>
#include <vcmi/SkillService.h>
#include <vcmi/spells/Service.h>
#include <vcmi/ResourceTypeService.h>

#include <tbb/parallel_for.h>

std::atomic<uint32_t> RenderHandler::placeholderDraws{0};


/// 按设备内存分档（2026-12-27）。图片缓存上限只管“已经滑出屏幕、还留着备用”的那部分，
/// 屏幕上正在用的不受它管，所以小内存设备另外要把每张图做小（low：不用 6 倍高清图、地面材质图集减半），
/// 并且缩短护住“刚画过”的帧数，免得快速拖动时缓存长期超出上限。
/// 测试用环境变量：VCMI_MEMORY_TIER=mobile|desktop 当作手机或电脑，VCMI_MEMORY_RAM=<MiB> 当作这么多内存
struct MemoryTier
{
	size_t systemMiB = 0;
	bool mobile = false;
	bool low = false;
	size_t budgetBytes = 0;
	uint32_t protectedFrames = 120;
};

static const MemoryTier & memoryTier()
{
	static const MemoryTier tier = []()
	{
		MemoryTier result;
#ifdef VCMI_MOBILE
		result.mobile = true;
#endif
		if(const char * forced = std::getenv("VCMI_MEMORY_TIER"))
			result.mobile = std::string(forced) == "mobile";

		result.systemMiB = static_cast<size_t>(SDL_GetSystemRAM());
		if(const char * forcedRam = std::getenv("VCMI_MEMORY_RAM"))
			result.systemMiB = static_cast<size_t>(std::max(256, std::atoi(forcedRam)));

		constexpr size_t mib = 1024 * 1024;
		const size_t systemBytes = result.systemMiB * mib;
		if(result.mobile)
		{
			// 手机：系统随时会杀掉占得多的 app（iOS 没有交换区），缓存只给内存的 1/32，最多 256 MB；
			// 8 GB 以下的算小内存档
			result.budgetBytes = std::clamp<size_t>(systemBytes / 32, 64 * mib, 256 * mib);
			result.low = result.systemMiB < 7 * 1024;
		}
		else
		{
			// 电脑：内存的 1/16，最多 1 GB（16 GB 及以上就是 1 GB）；8 GB 以下算小内存档
			result.budgetBytes = std::clamp<size_t>(systemBytes / 16, 128 * mib, 1024 * mib);
			result.low = result.systemMiB < 7 * 1024;
		}
		result.protectedFrames = result.low ? 20 : 120;
		return result;
	}();
	return tier;
}

/// Cache budget in bytes: the configured size in MiB, or by memory tier
static size_t assetCacheBudget()
{
	if(int configured = settings["video"]["assetCacheSize"].Integer(); configured > 0)
		return static_cast<size_t>(configured) * 1024 * 1024;

	return memoryTier().budgetBytes;
}

void RenderHandler::notifyPlaceholderDrawn()
{
	++placeholderDraws;
}

uint32_t RenderHandler::getPlaceholderDrawCount() const
{
	return placeholderDraws;
}

void RenderHandler::pauseReclaim(bool pause)
{
	reclaimPauses += pause ? 1 : -1;
}

void RenderHandler::reclaimEvictedAssets()
{
	const uint32_t frame = ++ICacheableAsset::currentFrame;
	retainedAssets.newFrame();

	// 别的线程正在界面锁外读图、备图（pauseReclaim）：这时什么都不放
	if(reclaimPauses > 0)
		return;

	if(frame % 30 == 0)
	{
		expirePrefetched();
		Canvas::expirePrefetchedMeshTextures();
	}

	// 内存告急过去一分钟，恢复正常上限
	if(pressureUntil != 0 && SDL_GetTicks() > pressureUntil)
	{
		pressureUntil = 0;
		retainedAssets.setBudget(normalBudget);
	}

	firePressureTestHook();

	for(const auto & asset : retainedAssets.takeEvicted())
		asset->releaseMemory();

	logMemoryStats();
}

void RenderHandler::retainImage(const SharedImageLocator & key, const std::shared_ptr<ICacheableAsset> & asset)
{
	retainedAssets.store(key, asset);
}

void RenderHandler::retainAsset(const std::string & key, const std::shared_ptr<ICacheableAsset> & asset)
{
	retainedAssets.store(key, asset);
}

/// 诊断（2026-12-22）：VCMI_MEMSTATS=1 时每 5 秒写一行，看缓存记的账和实际存着的图、各类显卡贴图差多少
void RenderHandler::logMemoryStats()
{
	static const bool enabled = std::getenv("VCMI_MEMSTATS") != nullptr;
	if(!enabled)
		return;

	static uint64_t lastLog = 0;
	const uint64_t now = SDL_GetTicks();
	if(now - lastLog < 5000)
		return;
	lastLog = now;

	const auto cache = retainedAssets.stats();

	size_t aliveImages = 0;
	size_t aliveBytes = 0;
	{
		std::lock_guard lock(imageCacheMutex);
		for(const auto & entry : imageFiles)
		{
			if(auto image = entry.second.lock())
			{
				++aliveImages;
				aliveBytes += image->bytesUsed();
			}
		}
	}

	const auto mib = [](int64_t bytes){ return static_cast<double>(bytes) / 1024.0 / 1024.0; };
	const auto tex = [](TextureStatCategory c){ return GpuResources::get().textureStats(c); };
	const auto image = tex(TextureStatCategory::IMAGE);
	const auto target = tex(TextureStatCategory::TARGET);
	const auto screen = tex(TextureStatCategory::SCREEN);
	const auto comp = tex(TextureStatCategory::COMPOSITOR);
	const auto battle = tex(TextureStatCategory::BATTLE);
	const auto smooth = tex(TextureStatCategory::SMOOTH);
	const auto mesh = tex(TextureStatCategory::MESH);
	const auto canvas = tex(TextureStatCategory::CANVAS_IMAGE);

	logGlobal->info("MEMSTATS prefetch queued=%d built=%d stored=%d taken=%d expired=%d bytes=%.1f tasks=%d | mesh %s",
		static_cast<int>(prefetchQueued.load()), static_cast<int>(prefetchBuilt.load()), static_cast<int>(prefetchStored.load()),
		static_cast<int>(prefetchTaken.load()), static_cast<int>(prefetchExpired.load()), mib(GpuResources::get().prefetchedBytes()),
		prefetchTasks.load(), Canvas::meshPrefetchStats().c_str());
	logGlobal->info("MEMSTATS t=%d cache entries=%d used=%.1f measured=%.1f budget=%.0f evicted=%d | images alive=%d bytes=%.1f untracked=%.1f released=%d rebuilt=%d | tex image=%d/%.1f smooth=%d/%.1f mesh=%d/%.1f canvas=%d/%.1f target=%d/%.1f screen=%d/%.1f comp=%d/%.1f battle=%d/%.1f pending=%d straightFallback=%d",
		static_cast<int>(now / 1000),
		static_cast<int>(cache.entries), mib(cache.usedBytes), mib(cache.measuredBytes), mib(cache.budgetBytes), static_cast<int>(cache.evictedTotal),
		static_cast<int>(aliveImages), mib(aliveBytes), mib(static_cast<int64_t>(aliveBytes) - static_cast<int64_t>(cache.measuredBytes)),
		static_cast<int>(ScalableImageShared::releasedTotal.load()), static_cast<int>(ScalableImageShared::rebuiltTotal.load()),
		static_cast<int>(image.first), mib(image.second), static_cast<int>(smooth.first), mib(smooth.second),
		static_cast<int>(mesh.first), mib(mesh.second), static_cast<int>(canvas.first), mib(canvas.second),
		static_cast<int>(target.first), mib(target.second), static_cast<int>(screen.first), mib(screen.second),
		static_cast<int>(comp.first), mib(comp.second), static_cast<int>(battle.first), mib(battle.second),
		static_cast<int>(GpuResources::get().pendingTextureCount()), SDLImageShared::straightFallbackBuilds.load());
}

RenderHandler::RenderHandler()
	:assetGenerator(std::make_unique<AssetGenerator>())
{
	const size_t budget = assetCacheBudget();
	const MemoryTier & tier = memoryTier();

	normalBudget = budget;
	// 小内存档：xBRZ 放大不建 64 MB 的查找表
	xbrz::setDistanceTableAllowed(!tier.low);
	retainedAssets.setBudget(budget);
	retainedAssets.setProtectedFrames(tier.protectedFrames);
	// 预读区最多占缓存上限的八分之一：取走的就转进缓存记账
	GpuResources::get().setPrefetchCap(static_cast<int64_t>(budget / 8));

	logGlobal->info("Asset cache budget: %d MiB (%s, %d MiB RAM%s)", static_cast<int>(budget / 1024 / 1024), tier.mobile ? "mobile" : "desktop",
		static_cast<int>(tier.systemMiB), tier.low ? ", low memory tier" : "");
}

RenderHandler::~RenderHandler()
{
	// 后台的预读任务还拿着 this：等它们做完
	while(prefetchTasks.load() > 0)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

std::shared_ptr<CDefFile> RenderHandler::getAnimationFile(const AnimationPath & path)
{
	AnimationPath actualPath = boost::starts_with(path.getName(), "SPRITES") ? path : path.addPrefix("SPRITES/");

	{
		std::lock_guard lock(animationCacheMutex);
		auto it = animationFiles.find(actualPath);

		if (it != animationFiles.end())
		{
			auto locked = it->second.lock();
			if (locked)
			{
				retainedAssets.store(actualPath, locked);
				return locked;
			}
		}
	}

	if (!CResourceHandler::get()->existsResource(actualPath))
		return nullptr;

	auto result = std::make_shared<CDefFile>(actualPath);

	auto entries = result->getEntries();
	
	{
		std::lock_guard lock(animationCacheMutex);
		for(const auto& entry : entries)
			for(size_t i = 0; i < entry.second; ++i)
				animationSpriteDefs[actualPath][entry.first][i] = {result->getName(i, entry.first), result->getFrameInfo(i, entry.first)};

		animationFiles[actualPath] = result;
	}

	retainedAssets.store(actualPath, result);
	
	return result;
}

std::pair<std::string, CDefFile::SSpriteDef> RenderHandler::getAnimationSpriteDef(const AnimationPath & path, int frame, int group)
{
	AnimationPath actualPath = boost::starts_with(path.getName(), "SPRITES") ? path : path.addPrefix("SPRITES/");

	std::lock_guard lock(animationCacheMutex);
	return animationSpriteDefs[actualPath][group][frame];
}

ImagePath RenderHandler::getAnimationFrameName(const AnimationPath & path, int frame, int group)
{
	auto info = getAnimationSpriteDef(path, frame, group);

	auto frameName = info.first;
	boost::iterator_range<std::string::iterator> sub = boost::find_first(frameName, ".");
	if(!sub.empty())
		frameName = std::string(frameName.begin(), sub.begin());
	boost::to_upper(frameName);

	return ImagePath::builtin(frameName);
}

void RenderHandler::initFromJson(AnimationLayoutMap & source, const JsonNode & config, EImageBlitMode mode) const
{
	std::string basepath;
	basepath = config["basepath"].String();

	JsonNode base;
	base["margins"] = config["margins"];
	base["width"] = config["width"];
	base["height"] = config["height"];
	// 最多加载到几倍图（见 ScalableImageShared::forEachLayer）
	base["maxScale"] = config["maxScale"];

	for(const JsonNode & group : config["sequences"].Vector())
	{
		size_t groupID = group["group"].Integer();//TODO: string-to-value conversion("moving" -> MOVING)
		source[groupID].clear();

		for(const JsonNode & frame : group["frames"].Vector())
		{
			JsonNode toAdd = frame;
			JsonUtils::inherit(toAdd, base);
			toAdd["file"].String() = basepath + frame.String();
			if(group["generateShadow"].isNumber())
				toAdd["generateShadow"].Integer() = group["generateShadow"].Integer();
			if(group["generateOverlay"].isNumber())
				toAdd["generateOverlay"].Integer() = group["generateOverlay"].Integer();
			source[groupID].emplace_back(toAdd, mode);
		}
	}

	for(const JsonNode & node : config["images"].Vector())
	{
		size_t group = node["group"].Integer();
		size_t frame = node["frame"].Integer();

		if (source[group].size() <= frame)
			source[group].resize(frame+1);

		JsonNode toAdd = node;
		JsonUtils::inherit(toAdd, base);

		if (toAdd.Struct().count("file"))
			toAdd["file"].String() = basepath + node["file"].String();

		if (toAdd.Struct().count("defFile"))
			toAdd["defFile"].String() = basepath + node["defFile"].String();

		source[group][frame] = ImageLocator(toAdd, mode);
	}
}

RenderHandler::AnimationLayoutMap & RenderHandler::getAnimationLayout(const AnimationPath & path, int scalingFactor, EImageBlitMode mode)
{
	static constexpr std::array scaledSpritesPath = {
		"", // 0x
		"SPRITES/",
		"SPRITES2X/",
		"SPRITES3X/",
		"SPRITES4X/",
		"", // 5x
		"SPRITES6X/", // 大地图放大时的高清图（2026-12-16）
	};

	std::string pathString = path.getName();

	if (boost::starts_with(pathString, "SPRITES/"))
		pathString = pathString.substr(std::string("SPRITES/").length());

	AnimationPath actualPath = AnimationPath::builtin(scaledSpritesPath.at(scalingFactor) + pathString);

	std::lock_guard lock(animationLayoutMutex);
	auto it = animationLayouts.find(actualPath);

	if (it != animationLayouts.end() && (settings["video"]["useHdTextures"].Bool() || scalingFactor == 1))
		return it->second;

	AnimationLayoutMap result;

	auto defFile = getAnimationFile(actualPath);
	if(defFile)
	{
		const std::map<size_t, size_t> defEntries = defFile->getEntries();

		for (const auto & defEntry : defEntries)
			result[defEntry.first].resize(defEntry.second);
	}

	applyJsonConfigs(result, actualPath, mode);

	animationLayouts[actualPath] = result;
	return animationLayouts[actualPath];
}

int RenderHandler::getScalingFactor() const
{
	return ENGINE->screenHandler().getScalingFactor();
}

ImageLocator RenderHandler::getLocatorForAnimationFrame(const AnimationPath & path, int frame, int group, int scaling, EImageBlitMode mode)
{
	std::lock_guard lock(animationLayoutMutex);
	const auto & layout = getAnimationLayout(path, scaling, mode);
	if (!layout.count(group))
		return ImageLocator();

	if (frame >= layout.at(group).size())
		return ImageLocator();

	const auto & locator = layout.at(group).at(frame);
	if (locator.image || locator.defFile)
	{
		// 布局按路径缓存，模组 JSON 帧记的是第一次加载时的模式。缓存的和本次请求的都是像素格式模式
		// （不透明、透明色、简单）时按本次请求，免得先被不透明模式加载过的真彩色图之后都不做混合（见 CAnimation::getImageLocator）
		const auto pixelFormatOnly = [](EImageBlitMode m){ return m == EImageBlitMode::OPAQUE || m == EImageBlitMode::COLORKEY || m == EImageBlitMode::SIMPLE; };
		ImageLocator result = locator;
		if(pixelFormatOnly(result.layer) && pixelFormatOnly(mode))
			result.layer = mode;
		return result;
	}

	return ImageLocator(path, frame, group, mode);
}

std::shared_ptr<ScalableImageShared> RenderHandler::loadImageImpl(const ImageLocator & locator)
{
	{
		std::lock_guard lock(imageCacheMutex);
		auto it = imageFiles.find(locator);
		if (it != imageFiles.end())
		{
			auto locked = it->second.lock();
			if (locked)
			{
				retainedAssets.store(locator, locked);
				return locked;
			}
		}
	}

	auto sdlImage = loadImageFromFileUncached(locator);
	// 动画 JSON 给了整张画布尺寸（width、height）时，帧图是裁过透明边的小图，margins 是它在画布上的左上角：
	// 摆回画布原位，否则各帧都贴在画布左上角（模拟器的武侠角色就是这样存的）
	if(locator.fullSize.x > 0 && locator.fullSize.y > 0)
	{
		auto bitmap = std::dynamic_pointer_cast<SDLImageShared>(sdlImage);
		if(bitmap)
		{
			bitmap->setMargins(bitmap->contentRect().topLeft() + locator.margins);
			bitmap->setFullSize(locator.fullSize);
		}
	}
	auto scaledImage = std::make_shared<ScalableImageShared>(locator, sdlImage);

	storeCachedImage(locator, scaledImage);
	return scaledImage;
}

std::shared_ptr<ISharedImage> RenderHandler::loadImageFromFileUncached(const ImageLocator & locator)
{
	if(locator.image)
	{
		auto imagePath = *locator.image;
		auto imagePathSprites = imagePath.addPrefix("SPRITES/");
		auto imagePathData = imagePath.addPrefix("DATA/");

		if(CResourceHandler::get()->existsResource(imagePathSprites))
			return std::make_shared<SDLImageShared>(imagePathSprites);

		if(CResourceHandler::get()->existsResource(imagePathData))
			return std::make_shared<SDLImageShared>(imagePathData);

		if(CResourceHandler::get()->existsResource(imagePath))
			return std::make_shared<SDLImageShared>(imagePath);

		auto generated = assetGenerator->generateImage(imagePath);
		if (generated)
		{
			generated->setAsyncUpscale(false); // do not async upscale base image for generated images -> fixes #6201
			return generated;
		}

		logGlobal->error("Failed to load image '%s'", locator.image->getOriginalName().c_str());
		return std::make_shared<SDLImageShared>(ImagePath::builtin("DEFAULT"));
	}

	if(locator.defFile)
	{
		auto defFile = getAnimationFile(*locator.defFile);
		if(defFile && defFile->hasFrame(locator.defFrame, locator.defGroup))
		{
			auto img = std::make_shared<SDLImageShared>(defFile.get(), locator.defFrame, locator.defGroup);

			auto pathForDefFrame = getAnimationFrameName(*locator.defFile, locator.defFrame, locator.defGroup);
			if(hdImageLoader->exists(pathForDefFrame))
				img->setAsyncUpscale(false); // avoids flickering graphics when hd textures are enabled

			return img;
		}
		else
		{
			logGlobal->error("Frame %d in group %d not found in file: %s", 
				locator.defFrame, locator.defGroup, locator.defFile->getName().c_str());
			return std::make_shared<SDLImageShared>(ImagePath::builtin("DEFAULT"));
		}
	}

	throw std::runtime_error("Invalid image locator received!");
}

void RenderHandler::preloadPaletteShiftedFrames()
{
	const auto & tiles = assetGenerator->getPaletteShiftedFrames();
	std::vector<std::vector<std::shared_ptr<ScalableImageShared>>> loaded(tiles.size());

	// One task takes all frames of a tile: those are drawn from the same source image, which can't be used by several threads at once
	tbb::parallel_for(size_t(0), tiles.size(), [&](size_t tile)
	{
		for(ImageLocator locator : tiles[tile])
		{
			locator.scalingFactor = getScalingFactor();
			loaded[tile].push_back(loadImageImpl(locator));

			// cache must not drop upscaled frames - they would be made again by the frame that draws them
			loaded[tile].back()->setPermanent(true);
		}
	});

	paletteShiftedFrames.clear();
	for(const auto & tile : loaded)
		paletteShiftedFrames.insert(paletteShiftedFrames.end(), tile.begin(), tile.end());
}

void RenderHandler::storeCachedImage(const ImageLocator & locator, std::shared_ptr<ScalableImageShared> image)
{
	{
		std::lock_guard lock(imageCacheMutex);
		imageFiles[locator] = image;
	}
	retainedAssets.store(locator, image);
}

RenderHandler::PrefetchKey RenderHandler::prefetchKey(const ImageLocator & locator)
{
	return PrefetchKey{static_cast<const SharedImageLocator &>(locator), locator.playerColored, locator.scalingFactor};
}

std::shared_ptr<SDLImageShared> RenderHandler::loadScaledImage(const ImageLocator & locator)
{
	// 预读过的直接拿走：后台已经照同一个定位读好了（见 storePrefetched）
	{
		std::lock_guard lock(prefetchMutex);
		if(!prefetchedImages.empty())
		{
			auto it = prefetchedImages.find(prefetchKey(locator));
			if(it != prefetchedImages.end())
			{
				std::shared_ptr<SDLImageShared> image = std::move(it->second.image);
				GpuResources::get().addPrefetchBytes(-it->second.bytes);
				prefetchedImages.erase(it);
				++prefetchTaken;
				return image;
			}
		}
	}
	return loadScaledImageUncached(locator);
}

void RenderHandler::storePrefetched(const ImageLocator & locator)
{
	const PrefetchKey key = prefetchKey(locator);
	{
		std::lock_guard lock(prefetchMutex);
		if(prefetchedImages.count(key) || !GpuResources::get().prefetchHasRoom())
			return;
	}

	std::shared_ptr<SDLImageShared> image = loadScaledImageUncached(locator);
	if(!image)
		return;

	// 只有表面（贴图要等画到时才建），重量就是表面
	const auto bytes = static_cast<int64_t>(image->bytesUsed());
	std::lock_guard lock(prefetchMutex);
	if(prefetchedImages.count(key))
		return;
	prefetchedImages[key] = PrefetchedImage{std::move(image), bytes, ICacheableAsset::currentFrame.load(std::memory_order_relaxed)};
	GpuResources::get().addPrefetchBytes(bytes);
	++prefetchStored;
}

void RenderHandler::runPrefetchJob(const PrefetchJob & job)
{
	// 从没读过的：照 loadImage 原样读进来、登记进缓存。构造时就读好界面倍数的放大图（见 ScalableImageShared 构造函数）
	if(job.base)
	{
		loadImageImpl(job.locator);
		++prefetchBuilt;
	}

	if(job.scaled)
		for(const ImageLocator & locator : ScalableImageShared::plannedScaledLocators(job.locator, job.scale))
			storePrefetched(locator);

	if(job.detail)
		for(const ImageLocator & locator : ScalableImageShared::plannedDetailLocators(job.locator, job.outputScale))
			storePrefetched(locator);

	std::lock_guard lock(prefetchMutex);
	prefetchPending.erase(job.locator);
}

size_t RenderHandler::prefetchImages(const std::vector<ImageLocator> & locators, int outputScale)
{
	if(locators.empty() || prefetchSaturated())
		return 0;

	const int interfaceScale = getScalingFactor();
	const bool detailed = outputScale > interfaceScale && outputScale < 7;

	std::vector<PrefetchJob> jobs;
	for(const ImageLocator & requested : locators)
	{
		// 同 loadImage()：没给倍数的按界面倍数；"文件:组:帧" 这种写法少见，不预读
		ImageLocator locator = requested;
		if(locator.scalingFactor == 0)
			locator.scalingFactor = interfaceScale;
		if(locator.image && locator.image->getOriginalName().find(':') != std::string::npos)
			continue;

		PrefetchJob job;
		job.locator = locator;
		job.scale = static_cast<int8_t>(std::min({outputScale, interfaceScale, locator.maxScale}));
		job.outputScale = static_cast<int8_t>(outputScale);

		std::shared_ptr<ScalableImageShared> alive;
		{
			std::lock_guard lock(imageCacheMutex);
			auto it = imageFiles.find(locator);
			if(it != imageFiles.end())
				alive = it->second.lock();
		}

		if(!alive)
		{
			job.base = true;
			job.detail = detailed;
		}
		else
		{
			// 渲染线程上，和画图读写的是同一些成员，可以直接看
			job.scaled = alive->needsScaledImages(job.scale);
			job.detail = detailed && alive->needsDetailImages(job.outputScale);
		}

		if(!job.base && !job.scaled && !job.detail)
			continue;

		{
			std::lock_guard lock(prefetchMutex);
			if(!prefetchPending.insert(locator).second)
				continue;
		}
		jobs.push_back(std::move(job));
	}

	if(jobs.empty())
		return 0;

	prefetchQueued += static_cast<int64_t>(jobs.size());
	++prefetchTasks;
	ENGINE->async().run([this, jobs = std::move(jobs)]()
	{
		for(const PrefetchJob & job : jobs)
			runPrefetchJob(job);
		--prefetchTasks;
	});
	return jobs.size();
}

bool RenderHandler::prefetchSaturated() const
{
	return prefetchTasks.load() >= 3 || !GpuResources::get().prefetchHasRoom() || SDL_GetTicks() < prefetchPausedUntil;
}

bool RenderHandler::lowMemoryTier() const
{
	return memoryTier().low;
}

void RenderHandler::onMemoryPressure(bool background)
{
	const auto before = retainedAssets.stats();
	const uint64_t now = SDL_GetTicks();

	// 预读区全丢，半分钟内不再预读
	expirePrefetched(0);
	Canvas::expirePrefetchedMeshTextures(0);
	prefetchPausedUntil = now + 30000;

	size_t released = 0;
	if(background)
	{
		// 切到后台：系统先杀占得多的后台 app。屏幕上的也放掉，回来再读（回来时会卡一下）
		released = retainedAssets.trim(0, std::nullopt);
	}
	else
	{
		// 内存紧张：一分钟内上限减半，只护住最近两帧画过的（屏幕上的）
		const size_t reduced = std::max<size_t>(normalBudget / 2, 32 * 1024 * 1024);
		pressureUntil = now + 60000;
		retainedAssets.setBudget(reduced);
		released = retainedAssets.trim(reduced, 2);
	}

	// 别的线程正在界面锁外备图（pauseReclaim）时先不放，留给备完后的下一帧放
	if(reclaimPauses == 0)
		for(const auto & asset : retainedAssets.takeEvicted())
			asset->releaseMemory();

	// 切到后台时可能不再出帧，显卡贴图要在这里就还掉；平时下一次出帧时会还
	if(background)
		GpuResources::get().processPendingTextureDestruction();

	const auto after = retainedAssets.stats();
	logGlobal->info("Memory pressure (%s): released %d assets, cache %.1f -> %.1f MiB", background ? "background" : "low memory",
		static_cast<int>(released), before.usedBytes / 1048576.0, after.usedBytes / 1048576.0);
}

void RenderHandler::firePressureTestHook()
{
	// 测试用：VCMI_TEST_MEMORY_PRESSURE=<文件路径>。这个文件出现时读它的内容（bg 当作切到后台，否则当作内存紧张），
	// 删掉文件，再假装系统发来对应的事件，走正常的事件处理。每 30 帧看一次
	static const char * path = std::getenv("VCMI_TEST_MEMORY_PRESSURE");
	if(!path || ICacheableAsset::currentFrame.load(std::memory_order_relaxed) % 30 != 0 || !boost::filesystem::exists(path))
		return;
	std::string content;
	{
		std::ifstream file(path);
		std::getline(file, content);
	}
	boost::filesystem::remove(path);
	SDL_Event event{};
	event.type = content.find("bg") != std::string::npos ? SDL_EVENT_DID_ENTER_BACKGROUND : SDL_EVENT_LOW_MEMORY;
	SDL_PushEvent(&event);
}

void RenderHandler::expirePrefetched(uint32_t maxAgeFrames)
{
	// 约 10 秒没人取的：多半是猜错了方向，丢掉。SDLImageShared 还没有贴图，哪个线程放都行
	const uint32_t now = ICacheableAsset::currentFrame.load(std::memory_order_relaxed);
	std::lock_guard lock(prefetchMutex);
	std::erase_if(prefetchedImages, [&](const auto & item)
	{
		if(maxAgeFrames > 0 && now - item.second.frame < maxAgeFrames)
			return false;
		GpuResources::get().addPrefetchBytes(-item.second.bytes);
		++prefetchExpired;
		return true;
	});
}

std::shared_ptr<SDLImageShared> RenderHandler::loadScaledImageUncached(const ImageLocator & locator)
{
	static constexpr std::array scaledDataPath = {
		"", // 0x
		"DATA/",
		"DATA2X/",
		"DATA3X/",
		"DATA4X/",
		"", // 5x
		"DATA6X/",
	};

	static constexpr std::array scaledSpritesPath = {
		"", // 0x
		"SPRITES/",
		"SPRITES2X/",
		"SPRITES3X/",
		"SPRITES4X/",
		"", // 5x
		"SPRITES6X/", // 大地图放大时的高清图（2026-12-16）
	};

	ImagePath pathToLoad;
	Point defMargins(0, 0);
	Point defFullSize(0, 0);

	if(locator.defFile)
	{
		auto remappedLocator = getLocatorForAnimationFrame(*locator.defFile, locator.defFrame, locator.defGroup, locator.scalingFactor, locator.layer);
		// we expect that .def's are only used for 1x data, upscaled assets should use standalone images
		if (!remappedLocator.image)
		{
			if(!settings["video"]["useHdTextures"].Bool() || locator.scalingFactor == 1)
				return nullptr;

			if(!CResourceHandler::get("core")->existsResource(*locator.defFile)) // HD mod supports only core
				return nullptr;

			auto info = getAnimationSpriteDef(*locator.defFile, locator.defFrame, locator.defGroup);
			defMargins = Point(info.second.leftMargin, info.second.topMargin);
			defFullSize = Point(info.second.fullWidth, info.second.fullHeight);

			auto pathForDefFrame = getAnimationFrameName(*locator.defFile, locator.defFrame, locator.defGroup);
			if(hdImageLoader->exists(pathForDefFrame))
				pathToLoad = pathForDefFrame;
		}
		else
			pathToLoad = *remappedLocator.image;
	}

	if(locator.image)
		pathToLoad = *locator.image;

	if (pathToLoad.empty())
		return nullptr;

	std::string imagePathString = pathToLoad.getName();
	auto imagePathOriginal = ImagePath::builtin(imagePathString);

	bool generateShadow = locator.generateShadow && (*locator.generateShadow) != SharedImageLocator::ShadowMode::SHADOW_NONE;
	bool generateOverlay = locator.generateOverlay && (*locator.generateOverlay) != SharedImageLocator::OverlayMode::OVERLAY_NONE;
	bool isShadow = locator.layer == EImageBlitMode::ONLY_SHADOW_HIDE_SELECTION || locator.layer == EImageBlitMode::ONLY_SHADOW_HIDE_FLAG_COLOR;
	bool isOverlay = locator.layer == EImageBlitMode::ONLY_FLAG_COLOR || locator.layer == EImageBlitMode::ONLY_SELECTION;
	bool optimizeImage = !(isShadow && generateShadow) && !(isOverlay && generateOverlay); // images needs to expanded
	bool overlay = isOverlay && !generateOverlay;
	bool shadow = isShadow && !generateShadow;

	if(overlay)
		imagePathString += "-OVERLAY";
	if(shadow)
		imagePathString += "-SHADOW";
	if(locator.playerColored.isValidPlayer())
		imagePathString += "-" + boost::to_upper_copy(std::string(GameConstants::PLAYER_COLOR_NAMES[locator.playerColored.getNum()]));
	if(locator.playerColored == PlayerColor::NEUTRAL)
		imagePathString += "-NEUTRAL";

	auto imagePath = ImagePath::builtin(imagePathString);
	auto imagePathSprites = ImagePath::builtin(imagePathString).addPrefix(scaledSpritesPath.at(locator.scalingFactor));
	auto imagePathData = ImagePath::builtin(imagePathString).addPrefix(scaledDataPath.at(locator.scalingFactor));

	// 高清图只认 Sprites6x 里的文件：没有就返回空，由调用方拉大界面倍数那张，不退回原尺寸的图
	if(locator.scalingFactor > 4 && !CResourceHandler::get()->existsResource(imagePathSprites))
		return nullptr;

	std::shared_ptr<SDLImageShared> img = nullptr;

	if(!img && CResourceHandler::get()->existsResource(imagePathSprites) && (settings["video"]["useHdTextures"].Bool() || locator.scalingFactor == 1))
		img = std::make_shared<SDLImageShared>(imagePathSprites, optimizeImage);
	if(!img && CResourceHandler::get()->existsResource(imagePathData) && (settings["video"]["useHdTextures"].Bool() || locator.scalingFactor == 1))
		img = std::make_shared<SDLImageShared>(imagePathData, optimizeImage);
	if(!img && hdImageLoader->exists(imagePathOriginal) && settings["video"]["useHdTextures"].Bool() && locator.scalingFactor > 1)
	{
		if((!isOverlay || !isShadow) || overlay || shadow)
			img = hdImageLoader->getImage(imagePathOriginal, defFullSize, defMargins, shadow, overlay);
	}
	// 存档目录里的图（存档缩略图）只有一份原尺寸：高倍数时不能把它当成高倍图，要退回下面按 1 倍图放大
	const bool unscaledOnly = boost::starts_with(imagePathString, "SAVES/");
	if(!img && (locator.scalingFactor == 1 || !unscaledOnly) && CResourceHandler::get()->existsResource(imagePath))
		img = std::make_shared<SDLImageShared>(imagePath, optimizeImage);
	if(!img && locator.scalingFactor == 1)
		img = std::dynamic_pointer_cast<SDLImageShared>(assetGenerator->generateImage(imagePath));

	if(img)
	{
		// 裁过透明边的帧图摆回画布原位，画布尺寸与边距按这一档倍数放大（同 loadImageImpl）
		if(locator.fullSize.x > 0 && locator.fullSize.y > 0)
		{
			img->setMargins(img->contentRect().topLeft() + locator.margins * locator.scalingFactor);
			img->setFullSize(locator.fullSize * locator.scalingFactor);
		}

		// TODO: Performance improvement - Run algorithm on optimized ("trimmed") images
		// Not implemented yet because different frame image sizes seems to cause wobbeling shadow -> needs a way around this
		if(isShadow && generateShadow)
			img = img->drawShadow((*locator.generateShadow) == SharedImageLocator::ShadowMode::SHADOW_SHEAR);
		if(isOverlay && generateOverlay && (*locator.generateOverlay) == SharedImageLocator::OverlayMode::OVERLAY_OUTLINE)
			img = img->drawOutline(Colors::WHITE, 1);

		if(locator.scalingFactor == 1)
			img->setAsyncUpscale(false); // no base image, needs to be done in sync
	}

	return img;
}

ImageLocator RenderHandler::resolveLocator(const ImageLocator & locator) const
{
	ImageLocator adjustedLocator = locator;

	if(locator.image)
	{
		std::vector<std::string> splitted;
		boost::split(splitted, (*locator.image).getOriginalName(), boost::is_any_of(":"));
		if(splitted.size() == 3)
		{
			// allows image from def file with following filename (first group, then frame): "deffile.def:0:5"
			adjustedLocator.defFile = AnimationPath::builtin(splitted[0]);
			adjustedLocator.defGroup = std::stoi(splitted[1]);
			adjustedLocator.defFrame = std::stoi(splitted[2]);
			adjustedLocator.image = std::nullopt;
		}
	}

	if (adjustedLocator.scalingFactor == 0)
		adjustedLocator.scalingFactor = getScalingFactor();

	return adjustedLocator;
}

void RenderHandler::keepImages(const std::string & group, const std::vector<ImageLocator> & locators)
{
	// 同一张图只派一个线程去读
	std::map<SharedImageLocator, ImageLocator> unique;
	for(const auto & locator : locators)
	{
		const ImageLocator resolved = resolveLocator(locator);
		unique.emplace(resolved, resolved);
	}

	std::vector<ImageLocator> pending;
	for(const auto & item : unique)
		pending.push_back(item.second);

	std::vector<std::shared_ptr<ScalableImageShared>> loaded(pending.size());
	tbb::parallel_for(size_t(0), pending.size(), [&](size_t i)
	{
		loaded[i] = loadImageImpl(pending[i]);
	});

	std::vector<std::shared_ptr<ScalableImageShared>> previous;
	{
		std::lock_guard lock(keptImagesMutex);
		previous.swap(keptImages[group]);
		keptImages[group] = loaded;

		const std::set<std::shared_ptr<ScalableImageShared>> kept(loaded.begin(), loaded.end());
		for(const auto & image : previous)
			if(!kept.count(image))
				image->setPermanent(false);
		for(const auto & image : loaded)
			image->setPermanent(true);
	}
}

std::shared_ptr<IImage> RenderHandler::loadImage(const ImageLocator & locator)
{
	std::shared_ptr<ScalableImageInstance> result = loadImageImpl(resolveLocator(locator))->createImageReference();

	if (locator.horizontalFlip)
		result->horizontalFlip();
	if (locator.verticalFlip)
		result->verticalFlip();

	return result;
}

std::shared_ptr<IImage> RenderHandler::loadImage(const AnimationPath & path, int frame, int group, EImageBlitMode mode)
{
	ImageLocator locator = getLocatorForAnimationFrame(path, frame, group, 1, mode);
	if (!locator.empty())
		return loadImage(locator);
	else
	{
		logGlobal->error("Failed to load non-existing image");
		return loadImage(ImageLocator(ImagePath::builtin("DEFAULT"), mode));
	}
}

std::shared_ptr<IImage> RenderHandler::loadImage(const ImagePath & path, EImageBlitMode mode)
{
	auto name = path.getOriginalName();
	
	std::vector<std::string> splitted;
	boost::split(splitted, name, boost::is_any_of(":"));
	if(splitted.size() == 3)
	{
		// allows image from def file with following filename (first group, then frame): "deffile.def:0:5"
		ImageLocator locator = getLocatorForAnimationFrame(AnimationPath::builtin(splitted[0]), std::stoi(splitted[2]), std::stoi(splitted[1]), 1, mode);
		return loadImage(locator);
	}

	ImageLocator locator(path, mode);
	return loadImage(locator);
}

std::shared_ptr<CanvasImage> RenderHandler::createImage(const Point & size, CanvasScalingPolicy scalingPolicy)
{
	return std::make_shared<CanvasImage>(size, scalingPolicy);
}

std::shared_ptr<CAnimation> RenderHandler::loadAnimation(const AnimationPath & path, EImageBlitMode mode)
{
	std::lock_guard lock(animationLayoutMutex);
	return std::make_shared<CAnimation>(path, getAnimationLayout(path, 1, mode), mode);
}

void RenderHandler::addImageListEntries(const EntityService * service)
{
	service->forEachBase([this](const Entity * entity, bool & stop)
	{
		entity->registerIcons([this](size_t index, size_t group, const std::string & listName, const std::string & imageName)
		{
			if (imageName.empty())
				return;

			auto & layout = getAnimationLayout(AnimationPath::builtin("SPRITES/" + listName), 1, EImageBlitMode::COLORKEY);

			JsonNode entry;
			entry["file"].String() = imageName;

			if (index >= layout[group].size())
				layout[group].resize(index + 1);

			layout[group][index] = ImageLocator(entry, EImageBlitMode::SIMPLE);
		});
	});
}

static void detectOverlappingBuildings(RenderHandler * renderHandler, const Faction * factionBase)
{
	if (!factionBase->hasTown())
		return;

	auto faction = dynamic_cast<const CFaction*>(factionBase);

	for (const auto & left : faction->town->clientInfo.structures)
	{
		for (const auto & right : faction->town->clientInfo.structures)
		{
			if (left->identifier <= right->identifier)
				continue; // only a<->b comparison is needed, not a<->a or b<->a

			if (left->building && right->building && left->building->getBase() == right->building->getBase())
			{
				if (left->pos.z != right->pos.z)
					logMod->warn("Town %s: Upgrades of same building have different z-index: '%s' and '%s'", faction->getJsonKey(), left->identifier, right->identifier);

				continue; // upgrades of the same buildings are expected to overlap
			}

			if (left->pos.z != right->pos.z)
				continue; // buildings already have different z-index and have well-defined overlap logic

			auto leftImage = renderHandler->loadImage(left->defName, 0, 0, EImageBlitMode::COLORKEY);
			auto rightImage = renderHandler->loadImage(right->defName, 0, 0, EImageBlitMode::COLORKEY);

			Rect leftRect( left->pos.x, left->pos.y, leftImage->width(), leftImage->height());
			Rect rightRect( right->pos.x, right->pos.y, rightImage->width(), rightImage->height());

			Rect intersection = leftRect.intersect(rightRect);

			Point intersectionPosition;
			bool intersectionFound = false;

			for (int y = 0; y < intersection.h && !intersectionFound; ++y)
			{
				for (int x = 0; x < intersection.w && !intersectionFound; ++x)
				{
					Point leftPoint = Point(x,y) - leftRect.topLeft() + intersection.topLeft();
					Point rightPoint = Point(x,y) - rightRect.topLeft() + intersection.topLeft();

					if (!leftImage->isTransparent(leftPoint) && !rightImage->isTransparent(rightPoint))
					{
						intersectionFound = true;
						intersectionPosition = intersection.topLeft() + Point(x,y);
					}
				}
			}

			if (intersectionFound)
				logMod->warn("Town %s: Detected overlapping buildings '%s' and '%s' at (%d, %d) with same z-index!", faction->getJsonKey(), left->identifier, right->identifier, intersectionPosition.x, intersectionPosition.y);
		}
	}
};

void RenderHandler::onLibraryLoadingFinished(const Services * services)
{
	hdImageLoader = std::make_unique<HdImageLoader>(); // needs to initialize after class construction because we need loaded screenHandler for getScalingFactor()

	assert(animationLayouts.empty());
	assetGenerator->initialize();
	updateGeneratedAssets();
	// 战斗模拟器（--battle-scenario）不进大地图，不用预载地形、河流的调色板动画帧
	if(!settings["session"]["manualBattle"].Bool())
		preloadPaletteShiftedFrames();

	addImageListEntries(services->creatures());
	addImageListEntries(services->heroTypes());
	addImageListEntries(services->artifacts());
	addImageListEntries(services->factions());
	addImageListEntries(services->spells());
	addImageListEntries(services->skills());
	addImageListEntries(services->resources());

	if (settings["mods"]["validation"].String() == "full")
	{
		services->factions()->forEach([this](const Faction * factionBase, bool & stop)
		{
			detectOverlappingBuildings(this, factionBase);
		});
	}
}

std::shared_ptr<const IFont> RenderHandler::loadFont(EFonts font)
{
	if (fonts.count(font))
		return fonts.at(font);

	const int8_t index = static_cast<int8_t>(font);
	logGlobal->debug("Loading font %d", static_cast<int>(index));

	auto configList = CResourceHandler::get()->getResourcesWithName(JsonPath::builtin("config/fonts.json"));
	std::shared_ptr<FontChain> loadedFont = std::make_shared<FontChain>();
	std::string bitmapPath;

	for(auto & loader : configList)
	{
		auto stream = loader->load(JsonPath::builtin("config/fonts.json"));
		auto textData = std::make_unique<ui8[]>(stream->getSize());
		stream->read(textData.get(), stream->getSize());
		const JsonNode config(reinterpret_cast<const std::byte*>(textData.get()), stream->getSize(), "config/fonts.json");
		const JsonVector & bmpConf = config["bitmap"].Vector();
		const JsonNode   & ttfConf = config["trueType"];

		bitmapPath = bmpConf[index].String();
		if (!ttfConf[bitmapPath].isNull())
			loadedFont->addTrueTypeFont(ttfConf[bitmapPath], !config["lowPriority"].Bool());
	}
	// bitmap font may be corrupt or unreadable; fall back to already-added TrueType fonts rather than aborting
	try
	{
		loadedFont->addBitmapFont(bitmapPath);
	}
	catch (const std::exception & e)
	{
		logGlobal->error("Failed to load bitmap font '%s': %s", bitmapPath, e.what());
	}

	fonts[font] = loadedFont;
	return loadedFont;
}

void RenderHandler::exportGeneratedAssets()
{
	for (const auto & entry : assetGenerator->generateAllImages())
		entry.second->exportBitmap(VCMIDirs::get().userDataPath() / "Generated" / (entry.first.getOriginalName() + ".png"), nullptr);
}

std::shared_ptr<AssetGenerator> RenderHandler::getAssetGenerator()
{
	return assetGenerator;
}

void RenderHandler::applyJsonConfigs(AnimationLayoutMap & layout, const AnimationPath & path, EImageBlitMode mode) const
{
	auto jsonResource = path.toType<EResType::JSON>();
	auto configList = CResourceHandler::get()->getResourcesWithName(jsonResource);

	for(auto & loader : configList)
	{
		auto stream = loader->load(jsonResource);
		auto textData = std::make_unique<ui8[]>(stream->getSize());
		stream->read(textData.get(), stream->getSize());

		const JsonNode config(reinterpret_cast<const std::byte*>(textData.get()), stream->getSize(), path.getOriginalName());

		initFromJson(layout, config, mode);
	}
}

void RenderHandler::updateGeneratedAssets()
{
	for(const auto & [key, value] : assetGenerator->generateAllAnimations())
	{
		// mods may replace a generated animation (e.g. palette-shifted water "*_SHIFTED") with a json of the same name
		AnimationLayoutMap layout = value;
		applyJsonConfigs(layout, key, EImageBlitMode::SIMPLE);
		animationLayouts[key] = layout;
	}
}
