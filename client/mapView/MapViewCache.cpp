/*
 * MapViewCache.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "MapViewCache.h"

#include "IMapRendererContext.h"
#include "MapRenderer.h"
#include "MapRendererContextState.h"
#include "MapViewModel.h"
#include "mapHandler.h"

#include "render/CAnimation.h"
#include "render/CanvasImage.h"
#include "render/Canvas.h"
#include "render/IImage.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"
#include "render/Graphics.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "render/IScreenHandler.h"
#include "media/ISoundPlayer.h"
#include "../widgets/TextControls.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/RiverHandler.h"
#include "../../lib/TerrainHandler.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/filesystem/PngStripWriter.h"
#include "../../lib/int3.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGObjectInstance.h"
#include "../../lib/mapObjects/ObjectTemplate.h"
#include "../../lib/mapObjects/MapObjectDrawOrder.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/mapping/TerrainTile.h"
#include "../../lib/pathfinder/CGPathNode.h"

MapViewCache::~MapViewCache()
{
	// the canvases go with this object, so nothing may be left pointing at them
	ENGINE->screenHandler().clearPresentedCanvas(GpuRenderLayer::MAP);
	// 悬停描边的画布也随之销毁
	ENGINE->screenHandler().setMapObjectEffects(MapObjectEffects{});
}

MapViewCache::MapViewCache(const std::shared_ptr<MapViewModel> & model, bool useGpuLayer)
	: model(model)
	, useGpuLayer(useGpuLayer)
	, cachedLevel(0)
	, overlayWasVisible(false)
	, mapRenderer(new MapRenderer())
	, birdRandom(std::random_device{}())
	, iconsStorage(ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("VwSymbol"), EImageBlitMode::COLORKEY))
{
	Point visibleSize = model->getTilesVisibleDimensions();
	terrainChecksum.resize(boost::extents[visibleSize.x][visibleSize.y]);
	tilesUpToDate.resize(boost::extents[visibleSize.x][visibleSize.y]);

	// 立牌透视的俯仰：0 关掉；试过 0.2（近处是远处的 1.5 倍）。超过 0.6 地面压得太扁
	if(const char * value = std::getenv("VCMI_MAP_PARALLAX"))
		parallaxTilt = std::clamp(std::strtof(value, nullptr), 0.0f, 0.6f);
}

std::unique_ptr<Canvas> MapViewCache::createCanvas(const Point & size, int detail) const
{
	// a view drawn into the software screen cannot read from a GPU-backed cache
	if(canvasesOnGpu)
		return std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(size, detail));

	return std::make_unique<Canvas>(size, CanvasScalingPolicy::AUTO);
}

int MapViewCache::wantedObjectDetail(bool cards) const
{
	// 高清图只做了 6 倍一档，即 3 倍图的界面下再细 2 倍
	static constexpr int detailedInterfaceScale = 3;
	static constexpr int detailMultiplier = 2;

	const int scaling = ENGINE->screenHandler().getScalingFactor();
	if(scaling != detailedInterfaceScale)
		return 1;

	// 小内存档不用 6 倍高清图：一张图、一张部件图集都是 3 倍的四倍大，物件层画布也跟着大四倍（2026-12-27）
	if(ENGINE->renderHandler().lowMemoryTier())
		return 1;

	// 屏幕上一个图块占多少物理像素（Retina 窗口按物理像素算）
	const Point logical = ENGINE->screenHandler().getLogicalResolution();
	const Point physical = ENGINE->screenHandler().getRenderResolution();
	if(logical.x <= 0 || logical.y <= 0)
		return 1;
	const double pixelsPerPoint = std::min(static_cast<double>(physical.x) / logical.x, static_cast<double>(physical.y) / logical.y);
	const double tilePixels = model->getSingleTileSize().x * pixelsPerPoint;
	const int texels = MapViewModel::getNativeTileSize().x * scaling;

	// 留一成余量：默认缩放差不多正好一比一，不必换。
	// 2026-12-27 试过提到 1.5 倍：每格 40、48 改用 3 倍图，总内存只少 0.2 GB（缓存腾出的地方又装满了），带高清图的建筑却明显变软，没采用
	if(tilePixels <= texels * 1.1)
		return 1;

	// 立牌透视时物件层画布按窗口实际像素建（见 ensureCanvases），不会超限；否则与缓存同大、要按 6 倍建
	if(cards)
		return detailMultiplier;
	const Point size = model->getTilesVisibleDimensions() * MapViewModel::getNativeTileSize() * scaling * detailMultiplier;
	const int limit = ENGINE->screenHandler().maxOffscreenCanvasSize();
	return size.x <= limit && size.y <= limit ? detailMultiplier : 1;
}

void MapViewCache::ensureCanvases()
{
	const bool useGpu = useGpuLayer && ENGINE->screenHandler().isGpuRenderingEnabled();

	// On the GPU the cache normally keeps its tiles unscaled and scales them while blitting,
	// which spares the per-tile render target the scaling used to go through. But that texture
	// follows the number of visible tiles, which on a fully zoomed out Giant map can ask for
	// more pixels than the driver allows - so it falls back to the bounded, ready-scaled size,
	// same as the non-GPU path, rather than risk an oversized render target.
	const Point nativeSizeDimensions = model->getCachedTilesRect().dimensions() * model->getCacheTileSize();
	const int maxCanvasSize = ENGINE->screenHandler().maxOffscreenCanvasSize();
	const bool nativeSizeFits = nativeSizeDimensions.x <= maxCanvasSize && nativeSizeDimensions.y <= maxCanvasSize;
	const bool cacheAtNativeSize = useGpu && nativeSizeFits;

	model->setCacheAtNativeSize(cacheAtNativeSize);

	const Point cacheDimensions = model->getCacheDimensionsPixels();

	// only the native cache changes size during play - it follows the number of visible tiles,
	// while the ready-scaled one is measured from the window and stays as it was
	const bool dimensionsStale = cacheAtNativeSize && cachedCanvasDimensions != cacheDimensions;

	// 分层合成的着色器靠纹理坐标取模越过环形接缝，所以缓存必须正好是 槽位数 × 图块尺寸。
	// GPU 缓存都满足这一点（缩得很小时存的是缩小的图块，但仍按槽位排列）；退回窗口大小的缓存则不满足
	const bool useLayers = wantLayers && cacheAtNativeSize;
	// 立牌透视：物件四层改成与地图视图同大、每帧整屏重画
	const bool useCards = useLayers && model->getParallax().active();
	const Point cardSize = model->getPixelsVisibleDimensions();
	const int useDetail = useLayers ? wantedObjectDetail(useCards) : 1;
	const Point outputSize = useCards ? ENGINE->screenHandler().getRenderResolution() : Point();

	if(terrain && canvasesOnGpu == useGpu && cachedAtNativeSize == cacheAtNativeSize && !dimensionsStale && layered == useLayers && objectDetail == useDetail
		&& cardOutputSize == outputSize && cardMode == useCards && (!useCards || cardCanvasSize == cardSize))
		return;

	// Must run on the rendering thread: this object is constructed while handling a
	// netpack, and creating a texture there would move the GL context off the GUI thread
	// what the screen handler was told to draw refers to the canvas about to be replaced
	ENGINE->screenHandler().clearPresentedCanvas(GpuRenderLayer::MAP);

	canvasesOnGpu = useGpu;
	cachedAtNativeSize = cacheAtNativeSize;
	cachedCanvasDimensions = cacheDimensions;

	atlasCapacity = canvasesOnGpu ? atlasTilesPerSide * atlasTilesPerSide : 1;
	atlas = createCanvas(MapViewModel::getNativeTileSize() * (canvasesOnGpu ? atlasTilesPerSide : 1));
	terrain = createCanvas(cacheDimensions);
	terrainTransition = createCanvas(model->getPixelsVisibleDimensions());

	layered = useLayers;
	objectDetail = useDetail;
	cardOutputSize = outputSize;
	cardMode = useCards;
	cardCanvasSize = cardSize;
	liteLayersCleared = false;
	// 标记层按需在 present() 里重建（窗口、缩放倍数可能变了）
	decorationLayer.reset();
	if(layered)
	{
		// 立牌透视时物件四层在屏幕空间，与地图视图同大；否则与缓存同大、同一环形排布
		const Point objectSize = cardMode ? cardSize : cacheDimensions;
		if(cardMode && canvasesOnGpu)
		{
			// 立牌透视：与地图视图同大，按窗口实际显示的像素建（Retina 下 3018×1704）。后处理按窗口像素直接读这两层补物件细节，
			// 一像素对一像素才不被线性取样抹软；6 倍图缩着画进来，只取样一次。原来按 6 倍建（6378×3600），两张多占 130 MB 显存（2026-12-27）
			objectLayer = std::make_unique<Canvas>(ENGINE->screenHandler().createScreenPixelCanvas(objectSize, objectDetail));
			swayLayer = std::make_unique<Canvas>(ENGINE->screenHandler().createScreenPixelCanvas(objectSize, objectDetail));
		}
		else
		{
			objectLayer = createCanvas(objectSize, objectDetail);
			swayLayer = createCanvas(objectSize, objectDetail);
		}
		overlayLayer = createCanvas(cacheDimensions);
		waterMaskLayer = createCanvas(cacheDimensions);
		windMaskLayer = createCanvas(objectSize);
		reliefLayer = createCanvas(objectSize);
		splatLayer = createCanvas(cacheDimensions);
		const Point objectPixels = objectLayer->getRenderArea().dimensions();
		logGlobal->info("Map cache uses separate layers for water, wind and lighting effects (%dx%d, object detail %d, object layer %dx%d, cards %d)", cacheDimensions.x, cacheDimensions.y, objectDetail, objectPixels.x, objectPixels.y, cardMode ? 1 : 0);
	}
	else
	{
		objectLayer.reset();
		swayLayer.reset();
		overlayLayer.reset();
		waterMaskLayer.reset();
		windMaskLayer.reset();
		reliefLayer.reset();
		splatLayer.reset();
	}

	// the new canvases are empty, so nothing cached about the old ones still holds
	std::fill_n(terrainChecksum.data(), terrainChecksum.num_elements(), TileChecksum{});
	std::fill_n(tilesUpToDate.data(), tilesUpToDate.num_elements(), false);
}

std::shared_ptr<IImage> MapViewCache::getOverlayImageForTile(const std::shared_ptr<IMapRendererContext> & context, const int3 & coordinates)
{
	size_t imageIndex = context->overlayImageIndex(coordinates);

	if(imageIndex < iconsStorage->size())
		return iconsStorage->getImage(imageIndex);
	return nullptr;
}

void MapViewCache::invalidate(const std::shared_ptr<IMapRendererContext> & context, const ObjectInstanceID & object)
{
	for(size_t cacheY = 0; cacheY < terrainChecksum.shape()[1]; ++cacheY)
	{
		for(size_t cacheX = 0; cacheX < terrainChecksum.shape()[0]; ++cacheX)
		{
			auto & entry = terrainChecksum[cacheX][cacheY];

			int3 tile(entry.tileX, entry.tileY, cachedLevel);

			if(context->isInMap(tile) && vstd::contains(context->getObjects(tile), object))
				entry = TileChecksum{};
		}
	}
}

/// Terrain animation is unstaggered, so every animated tile goes dirty on the same frame. Drawing
/// them all at once overruns the frame, so the burst is spread over this many frames.
static constexpr int animationCatchUpFrames = 4;

/// Smallest share a frame redraws. The share follows the number of dirty tiles, so it only grows
/// past this when a step dirties more than the old fixed cap could serve before the next one.
static constexpr int animationRedrawShareMinimum = 64;

/// 分层模式下各层在 PendingTile::layers 里的位
static constexpr uint8_t tileLayerBit(MapTileLayer layer)
{
	return static_cast<uint8_t>(1u << static_cast<uint8_t>(layer));
}
/// 物件变了要重画的层：静止物件、摇摆物件、记着它们前后关系的风场遮罩和起伏层总是一起变
static constexpr uint8_t objectTileLayers = tileLayerBit(MapTileLayer::OBJECTS) | tileLayerBit(MapTileLayer::SWAY_OBJECTS) | tileLayerBit(MapTileLayer::WIND_MASK) | tileLayerBit(MapTileLayer::RELIEF);
/// 地面变了（不只是动画换帧）要重画的遮罩层：水面遮罩、地形分布
static constexpr uint8_t groundMaskLayers = tileLayerBit(MapTileLayer::WATER_MASK) | tileLayerBit(MapTileLayer::TERRAIN_SPLAT);
static constexpr uint8_t allTileLayers = tileLayerBit(MapTileLayer::GROUND) | groundMaskLayers | objectTileLayers | tileLayerBit(MapTileLayer::OVERLAY);

/// Indices of the terrain and river components of MapRenderer::getTileChecksum()
static constexpr size_t terrainChecksumIndex = 1;
static constexpr size_t riverChecksumIndex = 2;

/// Whether the two checksums differ in nothing but the terrain animation
static bool differsOnlyInTerrainAnimation(const MapRenderer::TileChecksum & before, const MapRenderer::TileChecksum & after)
{
	for(size_t i = 0; i < before.size(); ++i)
		if(before[i] != after[i] && i != terrainChecksumIndex && i != riverChecksumIndex)
			return false;

	return true;
}

void MapViewCache::updateTile(const std::shared_ptr<IMapRendererContext> & context, const int3 & coordinates)
{
	int cacheX = (terrainChecksum.shape()[0] + coordinates.x) % terrainChecksum.shape()[0];
	int cacheY = (terrainChecksum.shape()[1] + coordinates.y) % terrainChecksum.shape()[1];

	auto & oldCacheEntry = terrainChecksum[cacheX][cacheY];
	TileChecksum newCacheEntry;

	newCacheEntry.tileX = coordinates.x;
	newCacheEntry.tileY = coordinates.y;
	bool fullyHidden = false;
	newCacheEntry.checksum = mapRenderer->getTileChecksum(*context, coordinates, &fullyHidden);

	// 云雾场：可见窗口里的图块每帧都要算校验值，迷雾状态顺便从里面读出来
	if(layered)
	{
		const MapRenderer::FogState fog = MapRenderer::fogStateOf(newCacheEntry.checksum);
		noteFogState(coordinates, fog == MapRenderer::FogState::VISIBLE ? 0 : (fog == MapRenderer::FogState::HIDDEN ? 1 : 2));
	}

	if(cachedLevel == coordinates.z && oldCacheEntry == newCacheEntry && !context->tileAnimated(coordinates))
		return;

	// only an animation step may wait - a scrolled-in or genuinely changed tile is drawn now
	const bool holdsSameTile = oldCacheEntry.tileX == coordinates.x && oldCacheEntry.tileY == coordinates.y;
	const bool animationOnly = cachedLevel == coordinates.z && holdsSameTile
		&& !context->tileAnimated(coordinates)
		&& differsOnlyInTerrainAnimation(oldCacheEntry.checksum, newCacheEntry.checksum);

	if(animationOnly)
	{
		++animatedTilesDirty;

		if(animatedTilesRedrawn >= animatedTileRedrawBudget)
			return;

		++animatedTilesRedrawn;
	}

	// 分层时算出哪些层真的变了：校验值第 0~3 项是地图边缘、地形、河流、道路（地面层），第 4 项是物件（三个物件层），
	// 第 5~7 项是路径、覆盖图标、战争迷雾（覆盖层）。换了图块、换了地图层或图块被标记为动画中时整块重画
	uint8_t layers = allTileLayers;
	if(holdsSameTile && cachedLevel == coordinates.z && !context->tileAnimated(coordinates))
	{
		const auto & before = oldCacheEntry.checksum;
		const auto & after = newCacheEntry.checksum;
		auto changed = [&](size_t index) { return before[index] != after[index]; };

		layers = 0;
		// 只是地形、河流动画换帧时只重画地面层；其他地面变化（如迷雾揭开、地形改变）还要重画水面遮罩和地形分布
		if(changed(0) || changed(1) || changed(2) || changed(3))
			layers |= animationOnly ? tileLayerBit(MapTileLayer::GROUND) : tileLayerBit(MapTileLayer::GROUND) | groundMaskLayers;
		if(changed(4))
		{
			layers |= objectTileLayers;
			// 湖这类水面装饰物画在地面层（地形分布层上挖空），它们换帧时这两层也要重画
			if(layered && mapRenderer->hasWaterSurface(*context, coordinates))
				layers |= tileLayerBit(MapTileLayer::GROUND) | tileLayerBit(MapTileLayer::TERRAIN_SPLAT);
		}
		// 活动部件：遮挡遮罩、起伏层也按部件此刻的形状画，要一起换
		if(changed(8))
			layers |= tileLayerBit(MapTileLayer::OBJECTS) | tileLayerBit(MapTileLayer::WIND_MASK) | tileLayerBit(MapTileLayer::RELIEF);
		if(changed(5) || changed(6) || changed(7))
			layers |= tileLayerBit(MapTileLayer::OVERLAY);
		if(layers == 0)
			layers = allTileLayers;
	}

	// 先记下，等这一帧的图块都判断完，再在 drawPendingLayers() 里批量画
	pendingTiles.push_back({coordinates, newCacheEntry, layers, fullyHidden});
}

void MapViewCache::drawPendingLayers(const std::shared_ptr<IMapRendererContext> & context)
{
	if(pendingTiles.empty())
		return;

	// 每个图块用到的替身图次数（还没放大好的图）。A tile drawn from a stretched stand-in is not final:
	// leaving its checksum empty keeps it out of the cache, so it is drawn again until the upscale it waits for has finished.
	std::vector<uint32_t> placeholders(pendingTiles.size(), 0);

	std::vector<std::pair<MapTileLayer, Canvas *>> passes;
	if(layered && cardMode)
		// 立牌透视：物件四层每帧由 drawCards() 整屏画，不进图块缓存
		passes = {
			{MapTileLayer::GROUND, terrain.get()},
			{MapTileLayer::WATER_MASK, waterMaskLayer.get()},
			{MapTileLayer::TERRAIN_SPLAT, splatLayer.get()},
			{MapTileLayer::OVERLAY, overlayLayer.get()}
		};
	else if(layered)
		passes = {
			{MapTileLayer::GROUND, terrain.get()},
			{MapTileLayer::WATER_MASK, waterMaskLayer.get()},
			{MapTileLayer::OBJECTS, objectLayer.get()},
			{MapTileLayer::SWAY_OBJECTS, swayLayer.get()},
			{MapTileLayer::WIND_MASK, windMaskLayer.get()},
			{MapTileLayer::RELIEF, reliefLayer.get()},
			{MapTileLayer::TERRAIN_SPLAT, splatLayer.get()},
			{MapTileLayer::OVERLAY, overlayLayer.get()}
		};
	else
		passes = {{MapTileLayer::ALL, terrain.get()}};

	const Point nativeTileSize = MapViewModel::getNativeTileSize();
	const Point cacheTileSize = model->getCacheTileSize();

	// 缓存按原尺寸存图块时直接画进去；存缩小图块时先成批画进图集，再成批缩小拷进缓存
	const bool direct = cacheTileSize == nativeTileSize;
	auto atlasCell = [&](size_t slot)
	{
		return Rect(Point(static_cast<int>(slot) % atlasTilesPerSide, static_cast<int>(slot) / atlasTilesPerSide) * nativeTileSize, nativeTileSize);
	};

	// 缩放时每一步都要把可见的图块全部重画，各层累计起来每个图块十几次绘制，缩到全图时几千个图块要五六十毫秒
	// （2026-11-18 用户反馈缩放掉帧）。省掉其中的固定开销：
	//  1. 整张缓存都要重画时整层清一次，不再每个图块单独清（每次清色都是一次绘制）；图集每批也只清一次；
	//  2. 完全在迷雾里的图块只有覆盖层有东西，每个图块只判断一次，其余各层不再逐层去算四周的可见性；
	//  3. 缓存存缩小图块时（图块不到 16 像素），摇摆层、风场遮罩、起伏层、地形分布层不画、保持清空——
	//     这么小时树摆不到一个像素，长投影、地表材质也已淡出（见 MapLayerCompositor），树改画回物件层（update() 里关了分层特效）
	const Rect tilesRect = model->getCachedTilesRect();
	const bool fullRedraw = pendingTiles.size() >= static_cast<size_t>(tilesRect.w) * static_cast<size_t>(tilesRect.h);
	const bool lite = layered && !direct;
	auto skippedWhenLite = [](MapTileLayer layer)
	{
		return layer == MapTileLayer::SWAY_OBJECTS || layer == MapTileLayer::WIND_MASK || layer == MapTileLayer::RELIEF || layer == MapTileLayer::TERRAIN_SPLAT;
	};

	// 完全在迷雾里的图块（算校验值时已顺带判断）：分层时除覆盖层外各层都是空的
	auto hidden = [&](size_t i) { return layered && pendingTiles[i].fullyHidden; };

	for(const auto & [layer, canvas] : passes)
	{
		// 槽位里还留着上一个图块的内容，先清空：水面遮罩、地形分布清成不透明的黑（不是水、不铺材质），其余（含风场遮罩、起伏层）清成透明
		const bool opaqueMask = layer == MapTileLayer::WATER_MASK || layer == MapTileLayer::TERRAIN_SPLAT;
		const ColorRGBA clearColor = opaqueMask ? ColorRGBA(0, 0, 0, 255) : ColorRGBA(0, 0, 0, 0);

		std::vector<size_t> tiles;
		for(size_t i = 0; i < pendingTiles.size(); ++i)
			if(layer == MapTileLayer::ALL || (pendingTiles[i].layers & tileLayerBit(layer)))
				tiles.push_back(i);

		// 整层都要重画：整张清一次，各图块就不必再清（图集模式下拷进来的图块是覆盖写入，本来就不用清缓存）。
		// 缩小图块时不画的层清过一次就不再清
		const bool wholeLayer = fullRedraw && tiles.size() == pendingTiles.size();
		const bool alreadyEmpty = lite && skippedWhenLite(layer) && liteLayersCleared;
		if(wholeLayer && !alreadyEmpty)
			canvas->drawColor(Rect(Point(0, 0), canvas->getRenderArea().dimensions() / canvas->getScalingFactor()), clearColor);

		// 缩小图块时不画的层：新建的画布整张清一次，之后什么都不往里画，一直是空的（滚动时槽位换了图块也不用清）
		if(lite && skippedWhenLite(layer))
		{
			if(!liteLayersCleared && !wholeLayer)
				canvas->drawColor(Rect(Point(0, 0), canvas->getRenderArea().dimensions() / canvas->getScalingFactor()), clearColor);
			continue;
		}

		// 整层重画时完全在迷雾里的图块不用碰：整张已经清过，它们各层本来就是空的（云雾模式下覆盖层也是空的，云由合成器画）。
		// 原来它们照样占图集的格子、照样逐块拷回缓存，迷雾盖住大半屏时缩放一步要多出好几批图集中转和渲染目标切换（2026-11-18 用户反馈迷雾多时缩放掉帧）
		if(wholeLayer)
			std::erase_if(tiles, [&](size_t i) { return hidden(i) && (layer != MapTileLayer::OVERLAY || cloudFogActive); });

		const size_t batch = direct ? tiles.size() : static_cast<size_t>(atlasCapacity);
		for(size_t begin = 0; begin < tiles.size(); begin += batch)
		{
			const size_t end = std::min(tiles.size(), begin + batch);

			// 图集这一批用到的格子整片清一次
			if(!direct)
			{
				const int rows = static_cast<int>((end - begin + atlasTilesPerSide - 1) / atlasTilesPerSide);
				atlas->drawColor(Rect(0, 0, nativeTileSize.x * atlasTilesPerSide, nativeTileSize.y * rows), clearColor);
			}

			for(size_t k = begin; k < end; ++k)
			{
				const PendingTile & tile = pendingTiles[tiles[k]];
				Canvas target = direct ? Canvas(*canvas, model->getCacheTileArea(tile.coordinates)) : Canvas(*atlas, atlasCell(k - begin));
				if(direct && !wholeLayer)
					target.drawColor(Rect(Point(0, 0), nativeTileSize), clearColor);

				// 完全在迷雾里的图块，除了覆盖层都是空的（云雾模式下覆盖层也是空的）
				if(hidden(tiles[k]) && (layer != MapTileLayer::OVERLAY || cloudFogActive))
					continue;

				const uint32_t placeholdersBefore = ENGINE->renderHandler().getPlaceholderDrawCount();
				mapRenderer->renderTileLayer(*context, target, tile.coordinates, layer, true);
				placeholders[tiles[k]] += ENGINE->renderHandler().getPlaceholderDrawCount() - placeholdersBefore;
			}

			if(direct)
				continue;

			// 整批一次缩小拷进缓存
			std::vector<std::pair<Rect, Rect>> copies;
			copies.reserve(end - begin);
			for(size_t k = begin; k < end; ++k)
				copies.emplace_back(atlasCell(k - begin), model->getCacheTileArea(pendingTiles[tiles[k]].coordinates));
			canvas->drawScaledBatch(*atlas, copies);
		}

		// 拼图地图整体变灰（只在不分层时出现）
		if(context->filterGrayscale())
			for(size_t i : tiles)
				Canvas(*canvas, model->getCacheTileArea(pendingTiles[i].coordinates)).applyGrayscale();
	}
	if(lite)
		liteLayersCleared = true;
	else
		liteLayersCleared = false; // 回到原尺寸后这几层又要画了，下次缩小时重新清

	for(size_t i = 0; i < pendingTiles.size(); ++i)
	{
		const PendingTile & tile = pendingTiles[i];
		const int cacheX = (terrainChecksum.shape()[0] + tile.coordinates.x) % terrainChecksum.shape()[0];
		const int cacheY = (terrainChecksum.shape()[1] + tile.coordinates.y) % terrainChecksum.shape()[1];

		terrainChecksum[cacheX][cacheY] = placeholders[i] ? TileChecksum{} : tile.checksum;
		tilesUpToDate[cacheX][cacheY] = false;
	}

	pendingTiles.clear();
}

void MapViewCache::sendDepthField(const std::shared_ptr<IMapRendererContext> & context)
{
	const int3 mapSize = context->getMapSize();
	const int level = model->getLevel();
	const int width = mapSize.x;
	const int height = mapSize.y;

	// 倒角距离变换：陆地为 0，水面取到最近陆地图块的距离（直走 1、斜走 √2），两遍扫描。
	// 地图外不算陆地，所以贴着地图边的大海也是深海
	constexpr float unreachable = 1e6f;
	constexpr float diagonal = 1.41421356f;
	std::vector<float> distance(static_cast<size_t>(width * height), unreachable);
	auto at = [&](int x, int y) -> float & { return distance[static_cast<size_t>(y * width + x)]; };

	for(int y = 0; y < height; ++y)
		for(int x = 0; x < width; ++x)
			if(!context->getMapTile(int3(x, y, level)).getTerrain()->isWater())
				at(x, y) = 0;

	for(int y = 0; y < height; ++y)
	{
		for(int x = 0; x < width; ++x)
		{
			float & d = at(x, y);
			if(x > 0)
				d = std::min(d, at(x - 1, y) + 1);
			if(y > 0)
				d = std::min(d, at(x, y - 1) + 1);
			if(x > 0 && y > 0)
				d = std::min(d, at(x - 1, y - 1) + diagonal);
			if(x + 1 < width && y > 0)
				d = std::min(d, at(x + 1, y - 1) + diagonal);
		}
	}

	for(int y = height - 1; y >= 0; --y)
	{
		for(int x = width - 1; x >= 0; --x)
		{
			float & d = at(x, y);
			if(x + 1 < width)
				d = std::min(d, at(x + 1, y) + 1);
			if(y + 1 < height)
				d = std::min(d, at(x, y + 1) + 1);
			if(x + 1 < width && y + 1 < height)
				d = std::min(d, at(x + 1, y + 1) + diagonal);
			if(x > 0 && y + 1 < height)
				d = std::min(d, at(x - 1, y + 1) + diagonal);
		}
	}

	// 编码：0~255 对应 0~8 个图块，再远都算 8
	std::vector<uint8_t> encoded(distance.size());
	for(size_t i = 0; i < distance.size(); ++i)
		encoded[i] = static_cast<uint8_t>(std::round(std::min(distance[i], 8.0f) / 8.0f * 255.0f));

	ENGINE->screenHandler().setMapDepthField(encoded, Point(width, height));
	depthFieldLevel = level;
}

/// 各地形上植被粒子的系数（2026-11-17）：落叶、飞花、萤火虫、栖鸟。按地形类型放粒子就靠这张表
struct TerrainParticles
{
	float leaves;
	float petals;
	float fireflies;
	float birds;
};

static TerrainParticles terrainParticles(const TerrainId & terrain)
{
	switch(terrain.getNum())
	{
		case ETerrainId::GRASS:
			return {1.0f, 1.0f, 0.12f, 1.0f};
		case ETerrainId::DIRT:
			return {1.0f, 0.8f, 0.06f, 1.0f};
		case ETerrainId::SWAMP: // 沼泽萤火虫最多
			return {0.8f, 0.5f, 1.0f, 0.8f};
		case ETerrainId::ROUGH:
			return {0.8f, 0.6f, 0.04f, 0.8f};
		case ETerrainId::SAND:
			return {0.6f, 0.5f, 0.0f, 0.4f};
		case ETerrainId::SNOW: // 雪地没有花，鸟也少
			return {0.4f, 0.0f, 0.0f, 0.6f};
		case ETerrainId::SUBTERRANEAN: // 地下没有鸟，洞里飘些萤光
			return {0.3f, 0.2f, 0.5f, 0.0f};
		case ETerrainId::LAVA:
			return {0.2f, 0.0f, 0.0f, 0.0f};
		case ETerrainId::WATER:
		case ETerrainId::ROCK:
			return {0.0f, 0.0f, 0.0f, 0.0f};
		default: // 模组新增的地形
			return {0.6f, 0.5f, 0.05f, 0.6f};
	}
}

void MapViewCache::sendVegetationField(const std::shared_ptr<IMapRendererContext> & context)
{
	const int3 mapSize = context->getMapSize();
	const int level = model->getLevel();
	const int width = mapSize.x;
	const int height = mapSize.y;
	const size_t count = static_cast<size_t>(width * height);
	auto index = [&](int x, int y) { return static_cast<size_t>(y * width + x); };

	std::vector<float> leaves(count, 0.0f);
	std::vector<float> petals(count, 0.0f);
	std::vector<float> fireflies(count, 0.0f);
	std::vector<uint8_t> lively(count, 0); // 有植物或水
	birdRoosts.assign(count, 0.0f);

	for(int y = 0; y < height; ++y)
	{
		for(int x = 0; x < width; ++x)
		{
			const int3 tile(x, y, level);
			const TerrainTile & mapTile = context->getMapTile(tile);
			const TerrainParticles terrain = terrainParticles(mapTile.getTerrainID());
			const MapVegetation vegetation = mapRenderer->vegetationAt(*context, tile);
			const size_t i = index(x, y);

			leaves[i] = vegetation.leaves * terrain.leaves;
			petals[i] = vegetation.petals * terrain.petals;
			fireflies[i] = terrain.fireflies;
			// 地下没有鸟（地下的草地、树林也一样）
			birdRoosts[i] = level > 0 ? 0.0f : vegetation.birds * terrain.birds;
			lively[i] = mapTile.getTerrain()->isWater() || vegetation.leaves + vegetation.petals + vegetation.birds > 0.0f;
		}
	}

	auto encode = [](float value) { return static_cast<uint8_t>(std::round(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };

	std::vector<uint8_t> rgba(count * 4, 0);
	for(int y = 0; y < height; ++y)
	{
		for(int x = 0; x < width; ++x)
		{
			// 萤火虫贴着植物和水：周围一圈都空旷的地方只剩十分之一
			bool nearLife = false;
			// 风往右下吹，落叶、飞花从左上方两个图块之内飘来
			float reach = 0.0f;
			for(int dy = -2; dy <= 1; ++dy)
			{
				for(int dx = -2; dx <= 1; ++dx)
				{
					const int nx = x + dx;
					const int ny = y + dy;
					if(nx < 0 || ny < 0 || nx >= width || ny >= height)
						continue;
					if(std::abs(dx) <= 1 && std::abs(dy) <= 1)
						nearLife = nearLife || lively[index(nx, ny)];
					if(dx <= 0 && dy <= 0)
						reach = std::max(reach, leaves[index(nx, ny)] + petals[index(nx, ny)]);
				}
			}

			const size_t i = index(x, y);
			rgba[i * 4 + 0] = encode(leaves[i]);
			rgba[i * 4 + 1] = encode(petals[i]);
			rgba[i * 4 + 2] = encode(fireflies[i] * (nearLife ? 1.0f : 0.1f));
			rgba[i * 4 + 3] = encode(reach);
		}
	}

	ENGINE->screenHandler().setMapVegetationField(rgba, Point(width, height));
	roostMapSize = Point(width, height);
	recentFlocks.clear();
}

/// 各地形自己生雾的多少（2026-11-17）：沼泽水汽最重，雪原、地下有些薄雾；水面只在岸边起雾（见 sendAtmosphereField），
/// 开阔海面上一团团白雾像脏斑（2026-11-17 实机）；山脚、林地的雾来自物件的 atmosphere 参数
static float terrainMist(const TerrainId & terrain)
{
	switch(terrain.getNum())
	{
		case ETerrainId::SWAMP:
			return 0.75f;
		case ETerrainId::WATER:
			return 0.0f;
		case ETerrainId::SNOW:
		case ETerrainId::SUBTERRANEAN:
			return 0.25f;
		case ETerrainId::GRASS:
		case ETerrainId::DIRT:
			return 0.08f;
		default:
			return 0.0f;
	}
}

/// 各地形地表大尺度变化（明暗、干湿冷暖）的幅度（2026-11-17）：地形图块为了无缝拼接把每块的大块明暗压平了，
/// 由合成着色器按地图坐标连续地加回来。水面另有水面着色器，岩石（虚空、崖壁）少加
static float terrainVariation(const TerrainId & terrain)
{
	switch(terrain.getNum())
	{
		case ETerrainId::WATER:
			return 0.0f;
		case ETerrainId::ROCK:
			return 0.4f;
		case ETerrainId::SNOW:
			return 0.85f;
		default:
			return 1.0f;
	}
}

/// 按图块的场做盒式模糊：每遍沿 x、y 各模糊一次，半径 radius 个图块，地图外按边上的值算。做两遍近似高斯
static void blurTileField(std::vector<float> & field, int width, int height, int radius, int passes)
{
	auto index = [&](int x, int y) { return static_cast<size_t>(y * width + x); };
	std::vector<float> line;
	for(int pass = 0; pass < passes; ++pass)
	{
		for(int axis = 0; axis < 2; ++axis)
		{
			const int length = axis == 0 ? width : height;
			const int lines = axis == 0 ? height : width;
			line.resize(static_cast<size_t>(length));
			for(int l = 0; l < lines; ++l)
			{
				for(int k = 0; k < length; ++k)
					line[static_cast<size_t>(k)] = field[axis == 0 ? index(k, l) : index(l, k)];
				for(int k = 0; k < length; ++k)
				{
					float sum = 0.0f;
					for(int d = -radius; d <= radius; ++d)
						sum += line[static_cast<size_t>(std::clamp(k + d, 0, length - 1))];
					field[axis == 0 ? index(k, l) : index(l, k)] = sum / static_cast<float>(2 * radius + 1);
				}
			}
		}
	}
}

void MapViewCache::sendAtmosphereField(const std::shared_ptr<IMapRendererContext> & context)
{
	const int3 mapSize = context->getMapSize();
	const int level = model->getLevel();
	const int width = mapSize.x;
	const int height = mapSize.y;
	const size_t count = static_cast<size_t>(width * height);
	auto index = [&](int x, int y) { return static_cast<size_t>(y * width + x); };

	std::vector<float> mist(count, 0.0f);
	std::vector<float> cloud(count, 0.0f);
	std::vector<float> variation(count, 0.0f);
	for(int y = 0; y < height; ++y)
	{
		for(int x = 0; x < width; ++x)
		{
			const int3 tile(x, y, level);
			const MapAtmosphere atmosphere = mapRenderer->atmosphereAt(*context, tile);
			const size_t i = index(x, y);
			mist[i] = std::max(atmosphere.mist, terrainMist(context->getMapTile(tile).getTerrainID()));
			cloud[i] = atmosphere.cloud;
			variation[i] = terrainVariation(context->getMapTile(tile).getTerrainID());

			// 水边：水陆相邻的图块起一层薄雾（两边都算），开阔水面不起
			const bool water = context->getMapTile(tile).getTerrain()->isWater();
			bool shore = false;
			for(int dy = -1; dy <= 1 && !shore; ++dy)
				for(int dx = -1; dx <= 1 && !shore; ++dx)
				{
					const int3 neighbour(x + dx, y + dy, level);
					shore = context->isInMap(neighbour) && context->getMapTile(neighbour).getTerrain()->isWater() != water;
				}
			if(shore)
				mist[i] = std::max(mist[i], 0.3f);
		}
	}

	// 向四周晕开：雾漫出两三个图块，云绕着山铺得更开。可分离的盒式模糊各做两遍，近似高斯；
	// 取模糊值与原值的较大者再略降，山脚、林中仍最浓，边缘渐淡
	auto spread = [&](std::vector<float> & field, int radius, float keep)
	{
		std::vector<float> blurred = field;
		blurTileField(blurred, width, height, radius, 2);
		for(size_t i = 0; i < count; ++i)
			field[i] = std::max(blurred[i] * 1.6f, field[i] * keep);
	};
	spread(mist, 2, 0.85f);
	spread(cloud, 2, 0.9f); // 云只贴着山，不往外铺太远


	// 最外一圈图块清零：着色器按地图坐标取样、地图外夹到边缘的值，不清零的话雾和云会铺满地图外的黑边（2026-11-17 实机）
	for(int y = 0; y < height; ++y)
	{
		for(int x = 0; x < width; ++x)
		{
			if(x == 0 || y == 0 || x == width - 1 || y == height - 1)
			{
				mist[index(x, y)] = 0.0f;
				cloud[index(x, y)] = 0.0f;
			}
		}
	}

	auto encode = [](float value) { return static_cast<uint8_t>(std::round(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
	std::vector<uint8_t> rgba(count * 4, 0);
	for(size_t i = 0; i < count; ++i)
	{
		rgba[i * 4 + 1] = encode(mist[i]);
		rgba[i * 4 + 2] = encode(cloud[i]);
		rgba[i * 4 + 3] = encode(variation[i]);
	}
	ENGINE->screenHandler().setMapAtmosphereField(rgba, Point(width, height));
}

/// 特殊地面的种类（2026-11-19；2026-12-18 加齐另 8 种）：1 被诅咒的大地（修仙版“阴煞地”），2 魔法平原（“灵气草甸”），
/// 3 三叶草地（灵草地），4 邪恶迷雾（瘴雾），5 顺风（顺灵风，在海上），6 火焰之地（地火原），7 神圣之地（清灵圣地），
/// 8 清澈池塘（清灵溪），9 魔法云（灵云薄雾），10 岩石地带（乱石原）。着色器按种类取材质图集的行（MapLayerCompositor 的 specialSet），
/// 粒子按种类放鬼火、灵光、余烬、瘴气。不是特殊地面、或是模组新加的特殊地面为 0，照旧只显示它的贴图
static uint8_t specialGroundKind(const CGObjectInstance * object)
{
	if(!object || !MapObjectDrawOrder::isSpecialGround(object))
		return 0;
	switch(object->ID.getNum())
	{
		case Obj::CURSED_GROUND1:
		case Obj::CURSED_GROUND2:
			return 1;
		case Obj::MAGIC_PLAINS1:
		case Obj::MAGIC_PLAINS2:
			return 2;
		case Obj::CLOVER_FIELD:
			return 3;
		case Obj::EVIL_FOG:
			return 4;
		case Obj::FAVORABLE_WINDS:
			return 5;
		case Obj::FIERY_FIELDS:
			return 6;
		case Obj::HOLY_GROUNDS:
			return 7;
		case Obj::LUCID_POOLS:
			return 8;
		case Obj::MAGIC_CLOUDS:
			return 9;
		case Obj::ROCKLANDS:
			return 10;
		default:
			return 0;
	}
}

/// 地形场 R 的低 7 位：地形 + 11 × 特殊地面种类（见 IScreenHandler::setMapTerrainField）
static constexpr uint8_t terrainFieldOther = 10;
static constexpr uint8_t specialGroundFiery = 6;

void MapViewCache::sendTerrainField(const std::shared_ptr<IMapRendererContext> & context)
{
	// 材质图集只读一次：模组 Content/Data/MapMaterials.png（地形模组 tools/materials.py 生成），没有就不铺地表材质
	if(!terrainMaterialsSent)
	{
		terrainMaterialsSent = true;
		const ResourcePath atlasPath("DATA/MAPMATERIALS", EResType::IMAGE);
		if(CResourceHandler::get()->existsResource(atlasPath))
		{
			auto [data, size] = CResourceHandler::get()->load(atlasPath)->readAll();
			ENGINE->screenHandler().setMapTerrainMaterials(std::vector<uint8_t>(data.get(), data.get() + size));
		}
		else
			logGlobal->info("No adventure map terrain materials (DATA/MAPMATERIALS) - terrain keeps its tile art");
	}

	// R 低 7 位 = 地形 + 11 × 特殊地面种类（2026-12-18 起；原来低四位地形、高四位的低三位种类，只放得下 7 种，另 8 种特殊地面加不进来）。
	// 地形：0~7 依次是泥地、沙地、草地、雪地、沼泽、碎石、地下、岩浆（与 TerrainId 的编号、材质图集的行一致，
	// 着色器只给这几种铺地表材质），8 水面、9 岩石，10 为模组新增的地形，照旧显示图块原画。粒子按它放飘雪、余烬、瘴气、雨丝。
	// 特殊地面种类 0~10（2026-11-19 起）：盖在这个图块上的特殊地面（specialGroundKind，有几块取最上面那块）。
	// 盖住多少由地形分布层的 A 逐像素给出（MapMaskBlend::SPECIAL_GROUND），这里只说是哪一种：着色器按种类取材质图集的行，
	// 并按四周图块的种类插值出阴气、灵气、瘴雾、地火这些的浓淡；粒子按它放鬼火、灵光、余烬、瘴气。
	// R 最高位（2026-12-06）：小岛标记。这一格是小岛（连成一块的陆地不超过 smallIslandTiles 个图块），或是离它最近的陆地是小岛的水面。
	// 着色器按它给小岛四周的海换岛边色带、墨笔碎浪，大陆岸用另一套（MapLayerCompositor 的 isleField；2026-12-06 起初是撒墨礁）
	// G、B、A（2026-11-18，按地形的天气）：热浪（沙地、岩浆）、瘴气（沼泽）、熔岩照到这里的红光，都向四周晕开，
	// 着色器按地图坐标线性取样，所以地形交界处是渐变，不是按图块一刀切
	const int3 mapSize = context->getMapSize();
	const int level = model->getLevel();
	const int width = mapSize.x;
	const int height = mapSize.y;
	const size_t count = static_cast<size_t>(width * height);

	std::vector<uint8_t> rgba(count * 4, 0);
	std::vector<float> heat(count, 0.0f);
	std::vector<float> miasma(count, 0.0f);
	std::vector<float> lava(count, 0.0f);
	for(int y = 0; y < height; ++y)
	{
		for(int x = 0; x < width; ++x)
		{
			const int3 tile(x, y, level);
			const int id = context->getMapTile(tile).getTerrainID().getNum();
			const size_t i = static_cast<size_t>(y * width + x);
			uint8_t special = 0;
			for(const auto & objectID : context->getObjects(tile))
			{
				const uint8_t kind = specialGroundKind(context->getObject(objectID));
				if(kind != 0)
					special = kind; // 列表按画的先后排，最后一块在最上面
			}
			const uint8_t terrainCode = id >= ETerrainId::DIRT && id <= ETerrainId::ROCK ? static_cast<uint8_t>(id) : terrainFieldOther;
			rgba[i * 4] = static_cast<uint8_t>(terrainCode + 11 * special);
			heat[i] = id == ETerrainId::SAND ? 0.7f : (id == ETerrainId::LAVA ? 1.0f : 0.0f);
			miasma[i] = id == ETerrainId::SWAMP ? 1.0f : 0.0f;
			lava[i] = id == ETerrainId::LAVA ? 1.0f : 0.0f;
			// 地火原（2026-12-18）：地缝里的地火也有热浪、照亮四周，只是比岩浆地弱
			if(special == specialGroundFiery)
			{
				heat[i] = std::max(heat[i], 0.5f);
				lava[i] = std::max(lava[i], 0.45f);
			}
		}
	}

	// 小岛标记：陆地按上下左右连成块、数面积；水面从全部陆地同时一圈圈往外扩（八个方向），先扩到的那块就是离它最近的陆地。
	// 面积界线按测试图定（2026-12-06）：群岛图的岛 9～66 格、大块陆地 945 格起；随机图的岛 4～8 格、大陆 432 格起
	constexpr int smallIslandTiles = 256;
	std::vector<int> landBlock(count, -1);
	std::vector<int> blockTiles;
	std::vector<size_t> frontier;
	auto isLand = [&](size_t i) { return !context->getMapTile(int3(static_cast<int>(i % width), static_cast<int>(i / width), level)).getTerrain()->isWater(); };
	for(size_t start = 0; start < count; ++start)
	{
		if(landBlock[start] >= 0 || !isLand(start))
			continue;
		const int block = static_cast<int>(blockTiles.size());
		blockTiles.push_back(0);
		frontier.assign(1, start);
		landBlock[start] = block;
		while(!frontier.empty())
		{
			const size_t i = frontier.back();
			frontier.pop_back();
			++blockTiles[block];
			const int x = static_cast<int>(i % width);
			const int y = static_cast<int>(i / width);
			for(const auto & [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}})
			{
				if(x + dx < 0 || y + dy < 0 || x + dx >= width || y + dy >= height)
					continue;
				const size_t j = static_cast<size_t>((y + dy) * width + x + dx);
				if(landBlock[j] < 0 && isLand(j))
				{
					landBlock[j] = block;
					frontier.push_back(j);
				}
			}
		}
	}
	std::vector<int> nearestBlock = landBlock;
	std::vector<size_t> ring;
	for(size_t i = 0; i < count; ++i)
		if(landBlock[i] >= 0)
			ring.push_back(i);
	while(!ring.empty())
	{
		std::vector<size_t> next;
		for(const size_t i : ring)
		{
			const int x = static_cast<int>(i % width);
			const int y = static_cast<int>(i / width);
			for(int dy = -1; dy <= 1; ++dy)
			{
				for(int dx = -1; dx <= 1; ++dx)
				{
					if(x + dx < 0 || y + dy < 0 || x + dx >= width || y + dy >= height)
						continue;
					const size_t j = static_cast<size_t>((y + dy) * width + x + dx);
					if(nearestBlock[j] < 0)
					{
						nearestBlock[j] = nearestBlock[i];
						next.push_back(j);
					}
				}
			}
		}
		ring.swap(next);
	}
	for(size_t i = 0; i < count; ++i)
		if(nearestBlock[i] >= 0 && blockTiles[nearestBlock[i]] <= smallIslandTiles)
			rgba[i * 4] |= 0x80;

	// 热浪、瘴气只漫出约一个图块；熔岩的红光照得远一些，约一个半图块。取模糊值与原值的较大者，地形内部保持满值
	std::vector<float> heatSpread = heat;
	std::vector<float> miasmaSpread = miasma;
	std::vector<float> lavaSpread = lava;
	blurTileField(heatSpread, width, height, 1, 1);
	blurTileField(miasmaSpread, width, height, 1, 2);
	blurTileField(lavaSpread, width, height, 1, 2);

	auto encode = [](float value) { return static_cast<uint8_t>(std::round(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
	for(size_t i = 0; i < count; ++i)
	{
		rgba[i * 4 + 1] = encode(std::max(heatSpread[i] * 1.3f, heat[i]));
		rgba[i * 4 + 2] = encode(std::max(miasmaSpread[i] * 1.4f, miasma[i]));
		rgba[i * 4 + 3] = encode(std::max(lavaSpread[i] * 1.5f, lava[i]));
	}
	ENGINE->screenHandler().setMapTerrainField(rgba, Point(width, height));
}

/// ---- 留白勾水纹的河（2026-12-06）：河道坐标场，含义见 IScreenHandler::setMapRiverField ----
/// 河不再按图块画：合成器把概念图里抽出来的一段河（河带贴图）沿着河的中线铺开。中线按河图块的中心连成折线，
/// 再平滑成圆顺的弯（原来每格一个 S 弯、拐弯是直角，用户说“弯弯曲曲的不太合理”）

/// 坐标场每图块几个纹素：缩放 32 时一图块 32 点，中线按 8 个纹素一图块插值已足够圆顺。地图太大时减少，纹理不超过 4096
constexpr int riverFieldTexelsMax = 8;
constexpr int riverFieldSizeMax = 4096;
/// 离中线最多描多远（图块）：河带上下边离中线 0.8 图块（tools/strip.py 的 HALF_SPAN），再留一点
constexpr float riverFieldReach = 1.0f;
/// 中线重采样的间距（图块）
constexpr float riverSampleStep = 0.125f;
/// 拉普拉斯平滑：每次把点往左右邻点的中点拉 λ，相当于沿河 σ = 间距 × √(次数 × λ) ≈ 0.7 图块的高斯。
/// 拐弯圆成约一图块半径的弧；斜着走的阶梯（相邻图块错开半格）只剩约 0.02 图块的起伏
constexpr int riverSmoothPasses = 64;
constexpr float riverSmoothLambda = 0.5f;
/// 入海口的中线往水里多伸多远（图块）。合成器让河水盖过水边、按离水边的距离往海里淡没（2026-12-09），
/// 水边在靠岸水面图块里约 0.47 图块（那一窄条画着沙滩），斜岸圆顺后还要再往外；原来 0.75 在斜岸上河没到水边就淡完了，
/// 河口和海之间隔一条沙（2026-12-09 斜岸验收图）
constexpr float riverMouthReach = 1.3f;
/// 进湖的河口（2026-12-11）：中线从末格中心朝湖多伸多远（图块）。湖泊物件四周一圈是山石，湖水离占格边还有半个多图块
/// （AVLlk1g0 实测：末格中心到湖水约 1.2 图块），原来那头按源头收窄、停在山石外面，像一根灰白管子插在湖边。
/// 伸进湖水的那截由合成器按离岸多深淡没（湖心方向多伸一点不怕：湖水里的河带只剩水纹，淡得很快）
constexpr float riverLakeReach = 1.6f;
/// 进湖那头端点之外多远淡没（图块）。这一段不收窄：宽度系数存成 riverLakeFlare 到 riverWidthScale 之间（淡出的进度），
/// 合成器照喇叭口最宽铺、按进度淡透明度。原来和源头一样宽度一路降到 0：河带跟着收窄，在湖里收成一条尖舌头，
/// 降到 1 以下合成器又不当它是河口，沙岸冒出来成一小块白（2026-12-11 实机）
constexpr float riverLakeEndFade = 0.4f;
/// 河口（进湖、入海）最后一段放宽成喇叭口：到端点宽度系数涨到这么多倍，从端点往回 riverMouthFlareLength 图块开始涨。
/// 合成器按“宽度系数超过 1 多少”认出河口段（两岸淡掉、水色染成湖色），与它的 riverMouthFlare 一致
constexpr float riverLakeFlare = 1.6f;
constexpr float riverSeaFlare = 1.35f;
constexpr float riverMouthFlareLength = 1.8f;
/// 两水洲（河口物件，2026-12-18）把河分成两股入海（“二水中分”）：分汊点在入口格下游第一格的格心，
/// 两股到海边时各离原中线这么多图块。河带连岸约 0.56 图块宽，两股中间夹出一道约 0.25 图块的洲，两水洲的图在上面画沙洲、芦苇。
/// 不靠放宽一条河口：合成器把宽度系数超过 1.6 的当成进湖后的淡出段，放宽后两岸又淡掉，只剩中间约 0.36 图块的水，夹不下沙洲
constexpr float riverDeltaSpread = 0.4f;
/// 河带贴图离河中线 ±这么多图块（与 MapLayerCompositor 的 riverStripHalfSpan、river-concepts 的 strip.py HALF_SPAN 一致），
/// 用来按 MapRiver.png 的宽高算一周期多少图块
constexpr float riverStripHalfSpan = 0.8f;
/// 两水洲那段取河带的哪里：河带首尾接缝那一截（strip.py 按最小差异剪缝，现在那张贴图接缝处约 1.5 图块是沙、没有水）
/// 落在两水洲上时，分汊那几格的水整段不见（2026-12-18 实机）。按周期对齐，分汊点往下游这么多图块落在河带正中（离接缝最远）
constexpr float riverDeltaPhaseLead = 1.15f;
/// 坐标场 A 通道存 宽度系数 ÷ 它（河口放宽后会超过 1）；与合成器着色器的 riverWidthScale 一致
constexpr float riverWidthScale = 2.0f;
/// 源头：往下多长一段由窄变宽（图块）、源头的宽度系数。
/// 与合成器着色器的 riverEndWidth 一致：宽度系数低于它的部分着色器不再收窄、改成淡出
constexpr float riverSourceTaper = 1.5f;
constexpr float riverSourceWidth = 0.55f;
/// 中线端点之外多远淡没（图块）。宽度系数在这一段降到 0，着色器把低于 riverEndWidth 的部分当透明度用，
/// 河尾就化进烟水里，不收成刀尖（2026-12-06 实机：只收宽度时，河流进湖那头仍像刀尖）
constexpr float riverEndFade = 0.7f;
/// 支流停在汇流处的那一端（干流中线上）往回多远淡没（图块）：干流水面半宽约 0.25 图块，支流的水一直伸进干流水面、
/// 到中线淡尽，交给干流（2026-12-09；端点之外不写，否则第二层里支流穿过干流、着色器把它画成一根针）
constexpr float riverJunctionFade = 0.3f;
/// 端点外侧不许写的规矩（汇流端、首尾两头，见 rasterizeRiverLine）只管离那一端弧长这么多图块以内的线段。
/// 外侧是从端点起的半平面，无限大：河尾朝着自己的上游收（绕回来、最后几格往回走），整段上游都落在端点外侧，
/// 原来一个纹素都不写，坐标场缺一大段，那里露出原版河图块（2026-12-18 用户截图：同一条河一半新河带、一半原版）。
/// 要挡的只是端点附近那几段短线段越过端点写进去的纹素，它们离端点都在坐标场覆盖半径（1 图块）上下
constexpr float riverEndPlaneArcReach = 2.0f * riverFieldReach;
/// 顺流坐标按 1/128 图块存成 16 位，512 图块一圈（合成器的着色器按同样的一圈取模）
constexpr float riverAlongScale = 128.0f;
constexpr float riverAlongWrap = 512.0f;

struct RiverPoint
{
	float x;
	float y;
};

/// 描好的一条河：中线（地图坐标，图块中心是 x + 0.5）、是否首尾相接成环、两端是不是源头、入海口、汇流处，
/// 以及水往哪头流（flowReversed：从结尾流向开头）
struct RiverLine
{
	std::vector<RiverPoint> points;
	bool closed = false;
	bool sourceAtStart = false;
	bool sourceAtEnd = false;
	bool mouthAtStart = false;
	bool mouthAtEnd = false;
	bool junctionAtStart = false;
	bool junctionAtEnd = false;
	bool lakeAtStart = false; ///< 这一端流进（或流出）湖泊物件：中线已朝湖伸出 riverLakeReach，不按源头收窄
	bool lakeAtEnd = false;
	bool deltaSplit = false; ///< 在两水洲里分成两股（见 riverDeltaSpread）：两股都记下分汊点，顺流坐标按它对齐河带中段
	RiverPoint splitAt{0.0f, 0.0f};
	bool flowReversed = false;
};

/// 河水流动（2026-12-09）：一端有多“像下游”。入海口最像，汇进干流的汇流处其次，流进湖泊物件的那头再次，源头最不像；
/// 水从分低的一头流向分高的一头（支流汇进干流、湖水经河入海，都按这个顺序），两头一样时不定（按描线方向，即朝东或朝南）。
static int riverDownstreamRank(bool mouth, bool junction, bool lake)
{
	if(mouth)
		return 3;
	if(junction)
		return 2;
	return lake ? 1 : 0;
}

static float riverSmoothstep(float edge0, float edge1, float x)
{
	const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

/// 按图块把一层地图上的河描成一条条中线（只描有水面遮罩的河：清水河、泥水河。合成器靠遮罩挖掉原来的河道，
/// 冰河、岩浆河照旧显示图块）。河图块按上下左右相连（与画河的 CDrawRoadsOperation 一致）。
/// 度不为 2 的图块（源头、入海口、汇流处）之间是一段，没有这种图块的环是一圈；汇流处把方向最接近一条直线的两段接起来，
/// 干流穿过汇流处不拐折，支流在汇流处图块中心收尾。源头渐窄；入海口往水里多伸一点
static std::vector<RiverLine> traceRiverLines(const IMapRendererContext & context, int width, int height, int level)
{
	const size_t count = static_cast<size_t>(width) * height;

	std::vector<uint8_t> maskedRiver(LIBRARY->riverTypeHandler->objects.size(), 0);
	for(const auto & river : LIBRARY->riverTypeHandler->objects)
		maskedRiver[river->getIndex()] = !tileCompanionPath(river->tilesFilename, "_MASK").empty();

	std::vector<uint8_t> isRiver(count, 0);
	std::vector<uint8_t> isWater(count, 0);
	for(int y = 0; y < height; ++y)
	{
		for(int x = 0; x < width; ++x)
		{
			const TerrainTile & tile = context.getMapTile(int3(x, y, level));
			const size_t i = static_cast<size_t>(y) * width + x;
			isWater[i] = tile.isWater();
			const int river = tile.hasRiver() ? tile.getRiverID().getNum() : -1;
			isRiver[i] = river >= 0 && river < static_cast<int>(maskedRiver.size()) && maskedRiver[river];
		}
	}

	// 方向 0 右、1 下、2 左、3 上；相反方向是 (d + 2) % 4
	static constexpr std::array<int, 4> stepX = {1, 0, -1, 0};
	static constexpr std::array<int, 4> stepY = {0, 1, 0, -1};
	auto neighbour = [&](int i, int d) -> int
	{
		const int x = i % width + stepX[d];
		const int y = i / width + stepY[d];
		return x >= 0 && y >= 0 && x < width && y < height ? y * width + x : -1;
	};
	std::vector<uint8_t> cutEdges(count, 0); // 断开的相连（按方向的位），见下面 2×2 一段
	auto riverNeighbour = [&](int i, int d) -> int
	{
		const int n = neighbour(i, d);
		return n >= 0 && isRiver[n] && !(cutEdges[i] & (1 << d)) ? n : -1;
	};
	std::vector<uint8_t> degree(count, 0);
	for(size_t i = 0; i < count; ++i)
		if(isRiver[i])
			for(int d = 0; d < 4; ++d)
				degree[i] += riverNeighbour(static_cast<int>(i), d) >= 0;

	// 2×2 四格都是河（对角台阶走的干流，内角挨着一条支流；宽河口）：四格两两相连围成一个小环，
	// 环上多出来的那一边会描成一条一格长的河，三条河挤在一处，坐标场只有两层，交界处缺出纹素大小的方块（2026-12-09 斜岸验收图）。
	// 每个这样的小环断开一边：只断两头都是汇流处（度至少 3）的边，断了谁都不会变成断头；几条可断时取断后两头走得最直的
	auto straightAfterCut = [&](int i, int cutDirection) -> int
	{
		if(degree[i] != 3)
			return 0;
		int first = -1;
		for(int d = 0; d < 4; ++d)
		{
			if(d == cutDirection || riverNeighbour(i, d) < 0)
				continue;
			if(first < 0)
				first = d;
			else
				return d == (first + 2) % 4 ? 1 : 0;
		}
		return 0;
	};
	for(int y = 0; y + 1 < height; ++y)
	{
		for(int x = 0; x + 1 < width; ++x)
		{
			const int a = y * width + x;
			// 环上四条边：左上往右、左上往下、右上往下、左下往右
			const std::array<std::pair<int, int>, 4> edges = {{{a, 0}, {a, 1}, {a + 1, 1}, {a + width, 0}}};
			bool ring = true;
			for(const auto & [tile, d] : edges)
				ring = ring && isRiver[tile] && riverNeighbour(tile, d) >= 0;
			if(!ring)
				continue;
			int best = -1;
			int bestScore = -1;
			for(int e = 0; e < 4; ++e)
			{
				const auto [tile, d] = edges[e];
				const int other = neighbour(tile, d);
				if(degree[tile] < 3 || degree[other] < 3)
					continue;
				const int score = straightAfterCut(tile, d) + straightAfterCut(other, (d + 2) % 4);
				if(score > bestScore)
				{
					bestScore = score;
					best = e;
				}
			}
			if(best < 0)
				continue;
			const auto [tile, d] = edges[best];
			const int other = neighbour(tile, d);
			cutEdges[tile] |= 1 << d;
			cutEdges[other] |= 1 << ((d + 2) % 4);
			--degree[tile];
			--degree[other];
		}
	}

	// 一段段走出来：图块之间的每条边只走一次
	struct Segment
	{
		std::vector<int> tiles;
		bool closed = false;
	};
	std::vector<Segment> segments;
	std::vector<uint8_t> usedEdges(count, 0);
	auto walk = [&](int start, int d)
	{
		Segment segment;
		segment.tiles.push_back(start);
		int current = start;
		for(;;)
		{
			const int next = riverNeighbour(current, d);
			usedEdges[current] |= 1 << d;
			usedEdges[next] |= 1 << ((d + 2) % 4);
			segment.tiles.push_back(next);
			if(next == start)
			{
				segment.closed = true;
				break;
			}
			if(degree[next] != 2)
				break;
			int nextDirection = -1;
			for(int k = 0; k < 4 && nextDirection < 0; ++k)
				if(!(usedEdges[next] & (1 << k)) && riverNeighbour(next, k) >= 0)
					nextDirection = k;
			if(nextDirection < 0)
				break;
			current = next;
			d = nextDirection;
		}
		segments.push_back(std::move(segment));
	};
	for(size_t i = 0; i < count; ++i)
		if(isRiver[i] && degree[i] != 2)
			for(int d = 0; d < 4; ++d)
				if(!(usedEdges[i] & (1 << d)) && riverNeighbour(static_cast<int>(i), d) >= 0)
					walk(static_cast<int>(i), d);
	for(size_t i = 0; i < count; ++i)
		if(isRiver[i] && degree[i] == 2 && usedEdges[i] == 0)
			for(int d = 0; d < 4; ++d)
				if(riverNeighbour(static_cast<int>(i), d) >= 0)
				{
					walk(static_cast<int>(i), d);
					break;
				}

	auto centre = [&](int i) { return RiverPoint{i % width + 0.5f, i / width + 0.5f}; };

	// 两水洲（河口物件 riverDelta，2026-12-18）：随机图把河停在入口格，物件占入口格下游 2 格陆地 + 1 格海面的 3×3
	// （engine/lib/rmg/modificators/RiverPlacer.cpp 的 deltaTemplates；图右下角对齐锚点格）。原来河在入口格按源头收窄，
	// 后面接物件自己画的分汊水道，颜色、宽窄都接不上。现在记下各个两水洲的 3×3，河端正前方落在里面时中线一直伸进海里，
	// 按入海口画；两水洲的图只画河口里的沙洲、芦苇，水面留空
	std::vector<int3> deltaAnchors;
	for(int y = 0; y < height; ++y)
		for(int x = 0; x < width; ++x)
			for(const auto & id : context.getObjects(int3(x, y, level)))
			{
				const CGObjectInstance * object = context.getObject(id);
				if(object && object->ID == Obj::RIVER_DELTA && !vstd::contains(deltaAnchors, object->anchorPos()))
					deltaAnchors.push_back(object->anchorPos());
			}
	auto underDelta = [&](int i)
	{
		const int x = i % width;
		const int y = i / width;
		for(const int3 & a : deltaAnchors)
			if(x <= a.x && x >= a.x - 2 && y <= a.y && y >= a.y - 2)
				return true;
		return false;
	};

	// 汇流处：每段的一端（end 0 是开头、1 是结尾）离开汇流处的方向，取往里第二个图块，比只看相邻图块准
	auto leaving = [&](int segment, int end) -> RiverPoint
	{
		const auto & tiles = segments[segment].tiles;
		const int steps = std::min<int>(2, static_cast<int>(tiles.size()) - 1);
		const RiverPoint from = centre(end == 0 ? tiles.front() : tiles.back());
		const RiverPoint to = centre(end == 0 ? tiles[steps] : tiles[tiles.size() - 1 - steps]);
		const float length = std::max(1e-3f, std::hypot(to.x - from.x, to.y - from.y));
		return {(to.x - from.x) / length, (to.y - from.y) / length};
	};
	std::map<int, std::vector<int>> junctionEnds; // 汇流处图块 → 停在那里的段端（段 × 2 + 端）
	for(size_t s = 0; s < segments.size(); ++s)
	{
		if(segments[s].closed)
			continue;
		if(degree[segments[s].tiles.front()] >= 3)
			junctionEnds[segments[s].tiles.front()].push_back(static_cast<int>(s) * 2);
		if(degree[segments[s].tiles.back()] >= 3)
			junctionEnds[segments[s].tiles.back()].push_back(static_cast<int>(s) * 2 + 1);
	}
	std::vector<std::array<int, 2>> link(segments.size(), {-1, -1});
	for(auto & [tile, ends] : junctionEnds)
	{
		for(;;)
		{
			// 在还没接上的段端里找方向最接近相反（一进一出接成直线）的一对，夹角大于 120° 才接
			float bestDot = -0.5f;
			int bestA = -1;
			int bestB = -1;
			for(size_t a = 0; a < ends.size(); ++a)
			{
				for(size_t b = a + 1; b < ends.size(); ++b)
				{
					const int ea = ends[a];
					const int eb = ends[b];
					if(link[ea / 2][ea % 2] >= 0 || link[eb / 2][eb % 2] >= 0)
						continue;
					const RiverPoint da = leaving(ea / 2, ea % 2);
					const RiverPoint db = leaving(eb / 2, eb % 2);
					const float dot = da.x * db.x + da.y * db.y;
					if(dot < bestDot)
					{
						bestDot = dot;
						bestA = ea;
						bestB = eb;
					}
				}
			}
			if(bestA < 0)
				break;
			link[bestA / 2][bestA % 2] = bestB;
			link[bestB / 2][bestB % 2] = bestA;
		}
	}

	// 顺着接好的段走成一条条河：先从没接上的段端出发（有头有尾的河），剩下的都是环
	std::vector<uint8_t> segmentUsed(segments.size(), 0);
	std::vector<RiverLine> lines;
	auto follow = [&](int first, int enterEnd)
	{
		std::vector<int> tiles;
		bool closed = segments[first].closed;
		int segment = first;
		int end = enterEnd;
		for(;;)
		{
			segmentUsed[segment] = 1;
			const auto & own = segments[segment].tiles;
			const size_t n = own.size();
			for(size_t k = tiles.empty() ? 0 : 1; k < n; ++k)
				tiles.push_back(end == 0 ? own[k] : own[n - 1 - k]);
			const int next = link[segment][1 - end];
			if(next < 0)
				break;
			if(segmentUsed[next / 2])
			{
				closed = true;
				break;
			}
			segment = next / 2;
			end = next % 2;
		}
		if(closed && tiles.size() > 1 && tiles.front() == tiles.back())
			tiles.pop_back();
		if(tiles.size() < 2)
			return;

		RiverLine line;
		line.closed = closed && tiles.size() >= 3;
		for(int tile : tiles)
			line.points.push_back(centre(tile));
		if(!line.closed)
		{
			// 两端：挨着水（或出了地图）的是入海口，往水里伸；只连着一个河图块的其余端点是源头；停在汇流处的端点不动
			for(int side = 0; side < 2; ++side)
			{
				const int tile = side == 0 ? tiles.front() : tiles.back();
				const int inner = side == 0 ? tiles[1] : tiles[tiles.size() - 2];
				if(degree[tile] != 1)
				{
					// 停在汇流处的一端（支流汇进干流）：中线不动，只记下来定流向
					if(degree[tile] >= 3)
						(side == 0 ? line.junctionAtStart : line.junctionAtEnd) = true;
					continue;
				}
				int outward = 0;
				for(int d = 0; d < 4; ++d)
					if(neighbour(tile, d) == inner)
						outward = (d + 2) % 4;
				int mouth = -1;
				const int ahead = neighbour(tile, outward);
				// 正前方是两水洲：顺着去向数过它盖住的陆地，数到海（最多 3 格）就按入海口从最后一格陆地往海里伸
				int deltaLand = 0;
				if(ahead >= 0 && !isWater[ahead] && underDelta(ahead))
				{
					int t = ahead;
					int k = 0;
					while(t >= 0 && !isWater[t] && k < 3)
					{
						++k;
						t = neighbour(t, outward);
					}
					if(t < 0 || isWater[t])
						deltaLand = k;
				}
				if(deltaLand > 0)
				{
					// 分成两股（见 riverDeltaSpread）：这条河过了分汊点拐向一侧、到海边再往海里伸 riverMouthReach；
					// 另一股另起一条河，开头停在分汊点、记作汇流端（同支流汇进干流的画法：从干流里慢慢长出来，两层坐标场软过渡），
					// 拐向另一侧入海。流向照旧按两端定：汇流端比入海口更像上游，水从分汊点流向海
					const RiverPoint c = centre(tile);
					const RiverPoint forward{static_cast<float>(stepX[outward]), static_cast<float>(stepY[outward])};
					const RiverPoint across{-forward.y, forward.x};
					auto at = [&](float ahead, float aside)
					{
						return RiverPoint{c.x + forward.x * ahead + across.x * aside, c.y + forward.y * ahead + across.y * aside};
					};
					const float land = static_cast<float>(deltaLand);
					const float split = std::min(1.0f, land - 0.5f);
					for(const RiverPoint & p : {at(split, 0.0f), at(land, -riverDeltaSpread), at(land + riverMouthReach, -riverDeltaSpread)})
					{
						if(side == 0)
							line.points.insert(line.points.begin(), p);
						else
							line.points.push_back(p);
					}
					(side == 0 ? line.mouthAtStart : line.mouthAtEnd) = true;
					line.deltaSplit = true;
					line.splitAt = at(split, 0.0f);
					RiverLine branch;
					branch.points = {at(split, 0.0f), at(land, riverDeltaSpread), at(land + riverMouthReach, riverDeltaSpread)};
					branch.junctionAtStart = true;
					branch.mouthAtEnd = true;
					branch.deltaSplit = true;
					branch.splitAt = line.splitAt;
					lines.push_back(std::move(branch));
					continue;
				}
				if(ahead < 0 || isWater[ahead])
					mouth = outward;
				for(int d = 0; d < 4 && mouth < 0; ++d)
				{
					const int n = neighbour(tile, d);
					if(n >= 0 && isWater[n])
						mouth = d;
				}
				if(mouth >= 0)
				{
					const RiverPoint c = centre(tile);
					const RiverPoint out{c.x + stepX[mouth] * riverMouthReach, c.y + stepY[mouth] * riverMouthReach};
					if(side == 0)
						line.points.insert(line.points.begin(), out);
					else
						line.points.push_back(out);
					(side == 0 ? line.mouthAtStart : line.mouthAtEnd) = true;
				}
				else
				{
					// 挨着湖泊物件（本格或八邻格上有湖的占格）：是河口不是源头——中线朝湖伸进湖水，不收窄（2026-12-11）；
					// 朝哪个湖格伸：取和河的去向（outward）夹角最小的那个，正前方是湖就直着伸，湖在侧面就拐过去；
					// 湖只在斜后方（河从湖边流开）不算：往回伸会折出一个钩，照旧按源头收窄
					const int3 at(tile % width, tile / width, level);
					float bestScore = -2.0f;
					RiverPoint toLake{0.0f, 0.0f};
					for(int oy = -1; oy <= 1; ++oy)
					{
						for(int ox = -1; ox <= 1; ++ox)
						{
							const int3 around = at + int3(ox, oy, 0);
							if((ox == 0 && oy == 0) || around.x < 0 || around.y < 0 || around.x >= width || around.y >= height)
								continue;
							bool lakeHere = false;
							for(const ObjectInstanceID & id : context.getMapTile(around).blockingObjects)
							{
								const CGObjectInstance * object = context.getObject(id);
								if(object && (object->ID == Obj::LAKE || object->ID == Obj::FROZEN_LAKE || object->ID == Obj::LAVA_LAKE))
									lakeHere = true;
							}
							if(!lakeHere)
								continue;
							const float length = std::hypot(static_cast<float>(ox), static_cast<float>(oy));
							const RiverPoint dir{ox / length, oy / length};
							const float score = dir.x * stepX[outward] + dir.y * stepY[outward];
							if(score > -0.01f && score > bestScore)
							{
								bestScore = score;
								toLake = dir;
							}
						}
					}
					if(bestScore > -2.0f)
					{
						const RiverPoint c = centre(tile);
						const RiverPoint in{c.x + toLake.x * riverLakeReach, c.y + toLake.y * riverLakeReach};
						if(side == 0)
							line.points.insert(line.points.begin(), in);
						else
							line.points.push_back(in);
						(side == 0 ? line.lakeAtStart : line.lakeAtEnd) = true;
					}
					else
						(side == 0 ? line.sourceAtStart : line.sourceAtEnd) = true;
				}
			}
		}
		lines.push_back(std::move(line));
	};
	for(size_t s = 0; s < segments.size(); ++s)
	{
		if(segmentUsed[s] || segments[s].closed)
			continue;
		if(link[s][0] < 0)
			follow(static_cast<int>(s), 0);
		else if(link[s][1] < 0)
			follow(static_cast<int>(s), 1);
	}
	for(size_t s = 0; s < segments.size(); ++s)
		if(!segmentUsed[s])
			follow(static_cast<int>(s), 0);

	// 每条河重采样成等距的点、平滑；朝西走的倒过来（河带上边是概念图里的北岸，东西向的河北岸朝上才对）
	for(RiverLine & line : lines)
	{
		std::vector<RiverPoint> corners = line.points;
		if(line.closed)
			corners.push_back(corners.front());
		std::vector<RiverPoint> points;
		for(size_t i = 0; i + 1 < corners.size(); ++i)
		{
			const RiverPoint a = corners[i];
			const RiverPoint b = corners[i + 1];
			const int steps = std::max(1, static_cast<int>(std::ceil(std::hypot(b.x - a.x, b.y - a.y) / riverSampleStep - 1e-3f)));
			for(int k = 0; k < steps; ++k)
				points.push_back({a.x + (b.x - a.x) * k / steps, a.y + (b.y - a.y) * k / steps});
		}
		if(!line.closed)
			points.push_back(corners.back());

		const size_t n = points.size();
		std::vector<RiverPoint> smoothed(points);
		for(int pass = 0; pass < riverSmoothPasses && n >= 3; ++pass)
		{
			for(size_t i = 0; i < n; ++i)
			{
				if(!line.closed && (i == 0 || i + 1 == n))
					continue;
				const RiverPoint & before = points[(i + n - 1) % n];
				const RiverPoint & after = points[(i + 1) % n];
				smoothed[i].x = points[i].x + riverSmoothLambda * ((before.x + after.x) * 0.5f - points[i].x);
				smoothed[i].y = points[i].y + riverSmoothLambda * ((before.y + after.y) * 0.5f - points[i].y);
			}
			std::swap(points, smoothed);
		}

		const float dx = points.back().x - points.front().x;
		const float dy = points.back().y - points.front().y;
		if(!line.closed && (dx < -1e-3f || (std::abs(dx) <= 1e-3f && dy < 0.0f)))
		{
			std::reverse(points.begin(), points.end());
			std::swap(line.sourceAtStart, line.sourceAtEnd);
			std::swap(line.mouthAtStart, line.mouthAtEnd);
			std::swap(line.junctionAtStart, line.junctionAtEnd);
			std::swap(line.lakeAtStart, line.lakeAtEnd);
		}
		// 中线方向只管河带朝向（北岸朝上），水流方向另记：开头比结尾更像下游时，水从结尾流向开头
		line.flowReversed = !line.closed
			&& riverDownstreamRank(line.mouthAtStart, line.junctionAtStart, line.lakeAtStart)
				> riverDownstreamRank(line.mouthAtEnd, line.junctionAtEnd, line.lakeAtEnd);
		line.points = std::move(points);
	}
	return lines;
}

/// 河道坐标场的两层（2026-12-09）：第一层每个纹素记离它最近的那条河，第二层记最近的另一条河（汇流处、两河挨近处才有）。
/// 原来只有一层，汇流处每个纹素只归一条河，着色器在两河交界按纹素硬切，出一排 1/8 图块的方块台阶；
/// 有了第二层，着色器在交界两侧都能算出两条河，按离两条中线的远近软过渡、水面优先（支流的水冲开干流的岸）
struct RiverFieldLayers
{
	std::array<std::vector<float>, 2> distance; ///< 离这条河中线多远（图块）；没有河时为 riverFieldReach
	std::array<std::vector<int>, 2> line;       ///< 第几条河；没有为 −1
	std::array<std::vector<uint8_t>, 2> rgba;   ///< 编码好的纹素（含义见 IScreenHandler::setMapRiverField）

	explicit RiverFieldLayers(size_t texels)
	{
		for(int layer = 0; layer < 2; ++layer)
		{
			distance[layer].assign(texels, riverFieldReach);
			line[layer].assign(texels, -1);
			rgba[layer].assign(texels * 4, 0);
		}
	}

	/// 这条河的这个距离能不能进这个纹素：同一条河只比第一层，别的河要比第二层近
	bool accepts(size_t index, int lineIndex, float d) const
	{
		return d < (line[0][index] == lineIndex ? distance[0][index] : distance[1][index]);
	}

	void put(int layer, size_t index, int lineIndex, float d, const uint8_t * texel)
	{
		distance[layer][index] = d;
		line[layer][index] = lineIndex;
		std::copy_n(texel, 4, rgba[layer].data() + index * 4);
	}

	/// 第一层让给新来的河，原来的挪到第二层（第二层原有的那条更远，丢掉）
	void demote(size_t index)
	{
		if(line[0][index] >= 0)
			put(1, index, line[0][index], distance[0][index], rgba[0].data() + index * 4);
	}

	void offer(size_t index, int lineIndex, float d, const uint8_t * texel)
	{
		if(line[0][index] == lineIndex)
		{
			if(d < distance[0][index])
				put(0, index, lineIndex, d, texel);
			return;
		}
		if(d < distance[0][index])
		{
			demote(index);
			put(0, index, lineIndex, d, texel);
		}
		else if(d < distance[1][index])
			put(1, index, lineIndex, d, texel);
	}
};

/// 把一条河的中线画进坐标场：每个纹素记离它最近的那段中线（两层的含义见 RiverFieldLayers）
static void rasterizeRiverLine(const RiverLine & line, int lineIndex, float alongOffset, int texelsPerTile, const Point & fieldSize,
	RiverFieldLayers & field)
{
	const auto & points = line.points;
	const size_t n = points.size();
	if(n < 2)
		return;
	std::vector<float> arc(n, 0.0f);
	for(size_t i = 1; i < n; ++i)
		arc[i] = arc[i - 1] + std::hypot(points[i].x - points[i - 1].x, points[i].y - points[i - 1].y);
	const float total = arc.back();

	const size_t segmentCount = line.closed ? n : n - 1;
	const float texel = 1.0f / static_cast<float>(texelsPerTile);

	// 停在汇流处的一端：过了端点、朝外的那一侧一个纹素都不写（中间几段按端点夹出来的半圆也算）。
	// 原来只有一层时干流占着那些纹素，看不出来；有了第二层，支流在干流里多出一个半圆和一根针（2026-12-09 实机）
	struct EndPlane
	{
		bool active = false;
		RiverPoint at;
		RiverPoint outward;
	};
	auto endPlane = [&](bool junction, size_t endIndex, size_t innerIndex)
	{
		EndPlane plane;
		const float dx = points[endIndex].x - points[innerIndex].x;
		const float dy = points[endIndex].y - points[innerIndex].y;
		const float length = std::hypot(dx, dy);
		if(!junction || line.closed || length < 1e-5f)
			return plane;
		plane.active = true;
		plane.at = points[endIndex];
		plane.outward = RiverPoint{dx / length, dy / length};
		return plane;
	};
	const EndPlane planes[2] = {endPlane(line.junctionAtStart, 0, 1), endPlane(line.junctionAtEnd, n - 1, n - 2)};
	// 两头端点之外只归首、尾那一段写（按直线延长、宽度淡出）。原来中间的线段也把那里当成自己的侧边写进去：
	// 平滑后末端是一串很短的线段，端点正前方的纹素离它们的端点不远，离中线的距离按到端点算、左右符号却在中线上来回翻，
	// 插值出来是中线上一根不淡出的细线——每个源头尖上都有一根小竖桩，进湖的河口伸进湖里后这根线戳在湖中间（2026-12-11 实机）
	const EndPlane caps[2] = {endPlane(true, 0, 1), endPlane(true, n - 1, n - 2)};
	auto beyondCap = [&](const EndPlane & plane, float x, float y)
	{
		return plane.active && (x - plane.at.x) * plane.outward.x + (y - plane.at.y) * plane.outward.y > 0.0f;
	};
	for(size_t i = 0; i < segmentCount; ++i)
	{
		const RiverPoint a = points[i];
		const RiverPoint b = points[(i + 1) % n];
		const float length = std::hypot(b.x - a.x, b.y - a.y);
		if(length < 1e-5f)
			continue;
		const RiverPoint dir{(b.x - a.x) / length, (b.y - a.y) / length};
		const bool firstSegment = !line.closed && i == 0;
		const bool lastSegment = !line.closed && i + 1 == segmentCount;
		// 端点外侧的规矩只管离那一端不远的线段（见 riverEndPlaneArcReach）；环没有端点，两头的半平面本来就不生效
		const bool nearStart = !line.closed && arc[i] < riverEndPlaneArcReach;
		const bool nearEnd = !line.closed && total - arc[i + 1] < riverEndPlaneArcReach;
		auto beyondJunction = [&](float x, float y)
		{
			return (nearStart && beyondCap(planes[0], x, y)) || (nearEnd && beyondCap(planes[1], x, y));
		};

		const int left = std::max(0, static_cast<int>(std::floor((std::min(a.x, b.x) - riverFieldReach) * texelsPerTile)));
		const int right = std::min(fieldSize.x - 1, static_cast<int>(std::ceil((std::max(a.x, b.x) + riverFieldReach) * texelsPerTile)));
		const int top = std::max(0, static_cast<int>(std::floor((std::min(a.y, b.y) - riverFieldReach) * texelsPerTile)));
		const int bottom = std::min(fieldSize.y - 1, static_cast<int>(std::ceil((std::max(a.y, b.y) + riverFieldReach) * texelsPerTile)));
		for(int ty = top; ty <= bottom; ++ty)
		{
			for(int tx = left; tx <= right; ++tx)
			{
				const float qx = (tx + 0.5f) * texel - a.x;
				const float qy = (ty + 0.5f) * texel - a.y;
				const float t = qx * dir.x + qy * dir.y;
				const float clamped = std::clamp(t, 0.0f, length);
				const float distance = std::hypot(qx - dir.x * clamped, qy - dir.y * clamped);
				const size_t index = static_cast<size_t>(ty) * fieldSize.x + tx;
				if(distance >= riverFieldReach || !field.accepts(index, lineIndex, distance))
					continue;
				if(beyondJunction((tx + 0.5f) * texel, (ty + 0.5f) * texel))
					continue;
				if((!firstSegment && nearStart && beyondCap(caps[0], (tx + 0.5f) * texel, (ty + 0.5f) * texel))
					|| (!lastSegment && nearEnd && beyondCap(caps[1], (tx + 0.5f) * texel, (ty + 0.5f) * texel)))
					continue;

				// 离中线的带符号距离：顺着河走左手为负。端点之外按直线延长，宽度收尖（停在汇流处的一端上面已经跳过）
				const float side = dir.x * qy - dir.y * qx;
				float overshoot = 0.0f;
				if(firstSegment && t < 0.0f)
					overshoot = -t;
				if(lastSegment && t > length)
					overshoot = t - length;
				const float across = overshoot > 0.0f ? side : std::copysign(distance, side);
				const float position = arc[i] + (overshoot > 0.0f ? t : clamped);

				float widthFactor = 1.0f;
				if(line.sourceAtStart)
					widthFactor *= riverSourceWidth + (1.0f - riverSourceWidth) * riverSmoothstep(0.0f, riverSourceTaper, std::max(position, 0.0f));
				if(line.sourceAtEnd)
					widthFactor *= riverSourceWidth + (1.0f - riverSourceWidth) * riverSmoothstep(0.0f, riverSourceTaper, std::max(total - position, 0.0f));
				// 河口放宽成喇叭口：离端点（进湖的伸到湖水里、入海的伸到海里）riverMouthFlareLength 图块以内渐宽，端点之外保持最宽
				auto flare = [&](bool lake, bool sea, float fromEnd)
				{
					const float most = lake ? riverLakeFlare : sea ? riverSeaFlare : 1.0f;
					return 1.0f + (most - 1.0f) * (1.0f - riverSmoothstep(0.0f, riverMouthFlareLength, fromEnd));
				};
				widthFactor *= flare(line.lakeAtStart, line.mouthAtStart, position);
				widthFactor *= flare(line.lakeAtEnd, line.mouthAtEnd, total - position);
				const bool overshootIntoLake = (firstSegment && t < 0.0f && line.lakeAtStart) || (lastSegment && t > length && line.lakeAtEnd);
				if(overshootIntoLake)
				{
					if(overshoot >= riverLakeEndFade)
						continue;
					widthFactor = riverLakeFlare + (riverWidthScale - riverLakeFlare) * overshoot / riverLakeEndFade;
				}
				else
					widthFactor *= 1.0f - riverSmoothstep(0.0f, riverEndFade, overshoot);
				if(line.junctionAtStart)
					widthFactor *= riverSmoothstep(0.0f, riverJunctionFade, position);
				if(line.junctionAtEnd)
					widthFactor *= riverSmoothstep(0.0f, riverJunctionFade, total - position);
				if(widthFactor < 0.01f)
					continue;

				// 顺流坐标沿水流方向增加（合成器让河带的水纹往顺流坐标大的一头走）：水从结尾流向开头的河倒着数，
				// 河带随之左右翻过来，上下（北岸朝上）不变
				const float downstream = line.flowReversed ? total - position : position;
				float along = std::fmod(alongOffset + downstream, riverAlongWrap);
				if(along < 0.0f)
					along += riverAlongWrap;
				const uint32_t code = static_cast<uint32_t>(std::lround(along * riverAlongScale)) & 0xFFFF;
				const uint8_t texelCode[4] = {
					static_cast<uint8_t>(std::lround(std::clamp(across / riverFieldReach * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f)),
					static_cast<uint8_t>(code >> 8),
					static_cast<uint8_t>(code & 0xFF),
					static_cast<uint8_t>(std::clamp<long>(std::lround(widthFactor / riverWidthScale * 255.0f), 1, 255))};
				field.offer(index, lineIndex, distance, texelCode);
			}
		}
	}
}

void MapViewCache::sendRiverField(const std::shared_ptr<IMapRendererContext> & context)
{
	// 河带贴图只读一次：模组 Content/Data/MapRiver.png（river-concepts 的 tools/strip.py 从概念图里抽出来），没有就照旧画原来的河；
	// 水纹层 MapRiverFlow.png（tools/flow.py，2026-12-09 河水流动）没有时河照旧静止
	if(!riverStripSent)
	{
		riverStripSent = true;
		auto readData = [](const char * name) -> std::vector<uint8_t>
		{
			const ResourcePath path(name, EResType::IMAGE);
			if(!CResourceHandler::get()->existsResource(path))
				return {};
			auto [data, size] = CResourceHandler::get()->load(path)->readAll();
			return std::vector<uint8_t>(data.get(), data.get() + size);
		};
		std::vector<uint8_t> strip = readData("DATA/MAPRIVER");
		// PNG 文件头 IHDR 里的宽高（第 16～23 字节，大端）：一周期 = 宽 ÷ 每图块像素数（高 ÷ 2 × riverStripHalfSpan），同合成器
		if(strip.size() >= 24 && strip[1] == 'P' && strip[2] == 'N' && strip[3] == 'G')
		{
			auto be32 = [&](size_t at) { return (uint32_t(strip[at]) << 24) | (uint32_t(strip[at + 1]) << 16) | (uint32_t(strip[at + 2]) << 8) | uint32_t(strip[at + 3]); };
			const uint32_t stripWidth = be32(16);
			const uint32_t stripHeight = be32(20);
			if(stripWidth > 0 && stripHeight > 0)
				riverStripPeriod = static_cast<float>(stripWidth) * 2.0f * riverStripHalfSpan / static_cast<float>(stripHeight);
		}
		if(!strip.empty())
		{
			std::vector<uint8_t> flow = readData("DATA/MAPRIVERFLOW");
			if(flow.empty())
				logGlobal->info("No adventure map river flow layer (DATA/MAPRIVERFLOW) - rivers stay still");
			ENGINE->screenHandler().setMapRiverStrip(strip, flow);
		}
		else
			logGlobal->info("No adventure map river strip (DATA/MAPRIVER) - rivers keep their tile art");
	}

	const int3 mapSize = context->getMapSize();
	const int texelsPerTile = std::clamp(riverFieldSizeMax / std::max({mapSize.x, mapSize.y, 1}), 1, riverFieldTexelsMax);
	std::vector<RiverLine> lines;
	if(context->showRivers())
		lines = traceRiverLines(*context, mapSize.x, mapSize.y, model->getLevel());
	if(lines.empty())
	{
		ENGINE->screenHandler().setMapRiverField({}, {}, Point(), 0, riverFieldReach);
		riverWater = RiverWaterField();
		riverWater.level = model->getLevel();
		return;
	}

	const Point fieldSize(mapSize.x * texelsPerTile, mapSize.y * texelsPerTile);
	const size_t texels = static_cast<size_t>(fieldSize.x) * fieldSize.y;
	for(size_t i = 0; i < lines.size(); ++i)
	{
		const RiverLine & line = lines[i];
		const RiverPoint & from = line.flowReversed ? line.points.back() : line.points.front();
		const RiverPoint & to = line.flowReversed ? line.points.front() : line.points.back();
		logGlobal->debug("Map river %d: flows from (%.1f, %.1f) to (%.1f, %.1f)%s", static_cast<int>(i), from.x, from.y, to.x, to.y, line.closed ? " (loop)" : "");
	}

	// 每条河的顺流坐标错开一段，相邻的河不在同一处重复同一段河带。着色器靠顺流坐标分辨挨着的纹素是不是同一条河
	// （差 1.5 图块以内算同一条），所以两条河在汇流处的顺流坐标不能凑巧挨近：画完查一遍两层都有河的纹素，
	// 挨得近的那对里把编号大的那条再错开一段重画（几次就够，一条河只在几处挨着别的河）
	auto alongOf = [](const uint8_t * texel) { return static_cast<float>((texel[1] << 8) | texel[2]) / riverAlongScale; };
	std::vector<float> offsets(lines.size());
	for(size_t i = 0; i < lines.size(); ++i)
		offsets[i] = 3.71f * static_cast<float>(i) + 1.3f;
	// 两水洲的两股：分汊点往下游 riverDeltaPhaseLead 落在河带正中（见该常数）。两股相位相同、顺流坐标错开整数个周期，
	// 着色器才不会把挨着的两股当成同一条河（顺流坐标差 1.5 图块以内算同一条）；下面错开重画时也只挪整周期
	auto isPhased = [&](size_t i) { return lines[i].deltaSplit && riverStripPeriod > 0.0f; };
	for(size_t i = 0; i < lines.size(); ++i)
	{
		if(!isPhased(i))
			continue;
		const RiverLine & line = lines[i];
		float arc = 0.0f;
		float splitArc = 0.0f;
		float best = std::numeric_limits<float>::max();
		for(size_t k = 0; k < line.points.size(); ++k)
		{
			if(k > 0)
				arc += std::hypot(line.points[k].x - line.points[k - 1].x, line.points[k].y - line.points[k - 1].y);
			const float d = std::hypot(line.points[k].x - line.splitAt.x, line.points[k].y - line.splitAt.y);
			if(d < best)
			{
				best = d;
				splitArc = arc;
			}
		}
		const float downstream = line.flowReversed ? arc - splitArc : splitArc;
		float offset = riverStripPeriod * 0.5f - riverDeltaPhaseLead - downstream;
		offset -= riverStripPeriod * std::floor(offset / riverStripPeriod);
		offsets[i] = offset + riverStripPeriod * static_cast<float>(1 + i % 11);
	}
	std::unique_ptr<RiverFieldLayers> field;
	for(int attempt = 0; attempt < 6; ++attempt)
	{
		field = std::make_unique<RiverFieldLayers>(texels);
		for(size_t i = 0; i < lines.size(); ++i)
			rasterizeRiverLine(lines[i], static_cast<int>(i), offsets[i], texelsPerTile, fieldSize, *field);
		std::set<int> clashing;
		for(size_t t = 0; t < texels; ++t)
		{
			if(field->line[1][t] < 0)
				continue;
			float d = alongOf(field->rgba[0].data() + t * 4) - alongOf(field->rgba[1].data() + t * 4);
			d -= riverAlongWrap * std::round(d / riverAlongWrap);
			if(std::abs(d) < 3.0f)
				clashing.insert(std::max(field->line[0][t], field->line[1][t]));
		}
		if(clashing.empty())
			break;
		for(int i : clashing)
			offsets[i] += isPhased(i) ? riverStripPeriod : 7.3f;
	}

	// 没有一处两河挨着时第二层整张为空，不交给合成器（省一张坐标场大小的纹理）
	const bool twoRivers = std::any_of(field->line[1].begin(), field->line[1].end(), [](int l) { return l >= 0; });
	ENGINE->screenHandler().setMapRiverField(field->rgba[0], twoRivers ? field->rgba[1] : std::vector<uint8_t>(), fieldSize, texelsPerTile, riverFieldReach);

	// 英雄蹚水时查脚下是不是河水（riverWaterAt）：合成器那份已经拷走，这里直接接过来
	riverWater.rgba[0] = std::move(field->rgba[0]);
	riverWater.rgba[1] = twoRivers ? std::move(field->rgba[1]) : std::vector<uint8_t>();
	riverWater.size = fieldSize;
	riverWater.texelsPerTile = texelsPerTile;
	riverWater.level = model->getLevel();
}

/// 河带里哪一段是水（2026-12-19）：按 MapRiverFlow.png 的水面掩码逐行平均量的，宽度系数为 1 时离中线（带符号，同坐标场）
/// −0.36～−0.26 图块渐入、+0.06～+0.16 图块渐出（水面偏在中线左手一侧，两边是沙岸、墨岸）。河宽按宽度系数放缩，同合成器铺河带
static constexpr float riverWaterInFrom = -0.36f;
static constexpr float riverWaterInTo = -0.26f;
static constexpr float riverWaterOutFrom = 0.06f;
static constexpr float riverWaterOutTo = 0.16f;

static float smoothstepCpu(float edge0, float edge1, float x)
{
	const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

MapViewCache::WaterHere MapViewCache::riverWaterAt(float x, float y, int level) const
{
	WaterHere here;
	const int perTile = riverWater.texelsPerTile;
	if(perTile <= 0 || level != riverWater.level)
		return here;
	const int tx = static_cast<int>(std::floor(x * static_cast<float>(perTile)));
	const int ty = static_cast<int>(std::floor(y * static_cast<float>(perTile)));
	if(tx < 1 || ty < 1 || tx >= riverWater.size.x - 1 || ty >= riverWater.size.y - 1)
		return here;
	const int index = ty * riverWater.size.x + tx;
	for(const std::vector<uint8_t> & rgba : riverWater.rgba)
	{
		if(rgba.empty())
			continue;
		const uint8_t * texel = rgba.data() + static_cast<size_t>(index) * 4;
		if(texel[3] == 0)
			continue;
		// 解码同合成器着色器的 riverAccumulate、riverStripHalfWidth：源头收窄到 riverSourceWidth 为止、河口放宽到 riverLakeFlare 为止，
		// 再往外（河尾、进湖端点之外）是淡出段
		const float width = static_cast<float>(texel[3]) / 255.0f * riverWidthScale;
		const float across = (static_cast<float>(texel[0]) / 255.0f * 2.0f - 1.0f) * riverFieldReach;
		const float unit = across / std::clamp(width, riverSourceWidth, riverLakeFlare);
		float water = smoothstepCpu(riverWaterInFrom, riverWaterInTo, unit) * (1.0f - smoothstepCpu(riverWaterOutFrom, riverWaterOutTo, unit));
		water *= smoothstepCpu(0.0f, riverSourceWidth, width) * (1.0f - smoothstepCpu(riverLakeFlare, riverWidthScale, width));
		if(water <= here.water)
			continue;
		here.water = water;

		// 水往哪流：顺流坐标沿水流方向增加，取左右、上下相邻纹素的差；只认同一条河的（顺流坐标差 1.5 图块以内，同着色器）
		auto alongAt = [&](int i) { return static_cast<float>((rgba[i * 4 + 1] << 8) | rgba[i * 4 + 2]) / riverAlongScale; };
		const float center = alongAt(index);
		auto gapTo = [&](int i) -> float
		{
			if(rgba[static_cast<size_t>(i) * 4 + 3] == 0)
				return 0.0f;
			float d = alongAt(i) - center;
			d -= riverAlongWrap * std::round(d / riverAlongWrap);
			return std::abs(d) < 1.5f ? d : 0.0f;
		};
		const float gx = gapTo(index + 1) - gapTo(index - 1);
		const float gy = gapTo(index + riverWater.size.x) - gapTo(index - riverWater.size.x);
		const float length = std::hypot(gx, gy);
		here.flowX = length > 1e-4f ? gx / length : 0.0f;
		here.flowY = length > 1e-4f ? gy / length : 0.0f;
	}
	return here;
}

/// 云雾散开（2026-11-18）：揭开后多少秒散尽；揭开的图块按离原先看得见的地方的步数依次开始，每一步晚这么多秒，最多排这么多步；
/// 另有每个图块固定的随机延迟，免得一整圈同时散
constexpr float fogRevealSeconds = 1.6f;
constexpr float fogRevealStepDelay = 0.07f;
constexpr int fogRevealMaxSteps = 14;
constexpr float fogRevealJitter = 0.22f;

void MapViewCache::resetFogField(const std::shared_ptr<IMapRendererContext> & context)
{
	const int3 mapSize = context->getMapSize();
	fogLevel = model->getLevel();
	fogSize = Point(mapSize.x, mapSize.y);

	const size_t count = static_cast<size_t>(fogSize.x) * static_cast<size_t>(fogSize.y);
	fogHidden.assign(count, 0);
	fogAmount.assign(count, 0.0f);
	fogDelay.assign(count, 0.0f);
	fogRgba.assign(count * 4, 0);
	fogAnimating.clear();
	fogRevealed.clear();
	fogScanRow = 0;

	for(int y = 0; y < fogSize.y; ++y)
	{
		for(int x = 0; x < fogSize.x; ++x)
		{
			const size_t i = static_cast<size_t>(y) * static_cast<size_t>(fogSize.x) + static_cast<size_t>(x);
			const bool hidden = !context->isVisible(int3(x, y, fogLevel));
			fogHidden[i] = hidden ? 1 : 0;
			fogAmount[i] = hidden ? 1.0f : 0.0f;
			encodeFogTile(i);
		}
	}

	fogDirty = true;
	fogClock = std::chrono::steady_clock::now();
}

void MapViewCache::encodeFogTile(size_t index)
{
	const float amount = std::clamp(fogAmount[index], 0.0f, 1.0f);
	const float eased = amount * amount * (3.0f - 2.0f * amount);
	// 散开的程度：还没开始散（浓度 1）和散尽（0）时为 0，散到一半最大
	const float activity = fogHidden[index] == 0 ? std::sin(static_cast<float>(M_PI) * (1.0f - amount)) : 0.0f;

	uint8_t * pixel = fogRgba.data() + index * 4;
	pixel[0] = static_cast<uint8_t>(std::round(eased * 255.0f));
	pixel[1] = static_cast<uint8_t>(std::round(std::clamp(activity, 0.0f, 1.0f) * 255.0f));
	pixel[2] = fogHidden[index] == 2 ? 255 : 0;
	pixel[3] = 255;
}

void MapViewCache::noteFogState(const int3 & tile, uint8_t hidden)
{
	if(tile.z != fogLevel || tile.x < 0 || tile.y < 0 || tile.x >= fogSize.x || tile.y >= fogSize.y)
		return;

	const size_t i = static_cast<size_t>(tile.y) * static_cast<size_t>(fogSize.x) + static_cast<size_t>(tile.x);
	const uint8_t before = fogHidden[i];
	if(before == hidden)
		return;

	fogHidden[i] = hidden;
	if(hidden != 0)
	{
		// 重新被迷雾盖住：云立即补满（还在散的由 advanceFog() 从列表里拿掉）
		fogAmount[i] = 1.0f;
		fogDelay[i] = 0.0f;
	}
	else
	{
		fogRevealed.push_back(static_cast<int>(i));
	}

	encodeFogTile(i);
	fogDirty = true;
}

void MapViewCache::scanFogOffscreen(const std::shared_ptr<IMapRendererContext> & context)
{
	if(fogSize.x <= 0 || fogSize.y <= 0)
		return;

	// 每帧约两千个图块：最大的地图（256 × 256）约半分钟查完一遍，窗口里的图块不在这里查
	const Rect view = model->getCachedTilesRect();
	const int rows = std::clamp(2048 / fogSize.x, 1, fogSize.y);
	for(int r = 0; r < rows; ++r)
	{
		const int y = fogScanRow;
		fogScanRow = (fogScanRow + 1) % fogSize.y;

		for(int x = 0; x < fogSize.x; ++x)
		{
			if(view.isInside(x, y))
				continue;

			const size_t i = static_cast<size_t>(y) * static_cast<size_t>(fogSize.x) + static_cast<size_t>(x);
			const bool hidden = !context->isVisible(int3(x, y, fogLevel));
			if(hidden == (fogHidden[i] != 0))
				continue;

			// 看不见那里，直接定格；法术射程只在可见窗口里有意义，这里不查
			fogHidden[i] = hidden ? 1 : 0;
			fogAmount[i] = hidden ? 1.0f : 0.0f;
			fogDelay[i] = 0.0f;
			encodeFogTile(i);
			fogDirty = true;
		}
	}
}

void MapViewCache::advanceFog()
{
	const auto now = std::chrono::steady_clock::now();
	// 卡顿、切出窗口回来时不一下子跳完
	const float elapsed = std::min(std::chrono::duration<float>(now - fogClock).count(), 0.1f);
	fogClock = now;

	if(!fogRevealed.empty())
	{
		// 这一帧刚揭开的图块里，挨着原先就看得见的为第 0 步，往外一步步排：云就从已探索的地方往外被推开。
		// 不和看得见的地方相连的（如远处的瞭望塔揭开一片）都算第 0 步。steps 与 fogRevealed 一一对应，-1 为还没排到
		const int width = fogSize.x;
		const int height = fogSize.y;
		std::vector<int> steps(fogRevealed.size(), -1);
		std::unordered_map<int, size_t> slot;
		slot.reserve(fogRevealed.size() * 2);
		for(size_t k = 0; k < fogRevealed.size(); ++k)
			slot[fogRevealed[k]] = k;

		auto forNeighbours = [&](int index, const auto & visit)
		{
			const int x = index % width;
			const int y = index / width;
			for(int dy = -1; dy <= 1; ++dy)
				for(int dx = -1; dx <= 1; ++dx)
					if((dx != 0 || dy != 0) && x + dx >= 0 && y + dy >= 0 && x + dx < width && y + dy < height)
						visit((y + dy) * width + x + dx);
		};

		std::vector<int> frontier;
		for(size_t k = 0; k < fogRevealed.size(); ++k)
		{
			bool touchesKnown = false;
			forNeighbours(fogRevealed[k], [&](int neighbour)
			{
				if(fogHidden[neighbour] == 0 && !slot.count(neighbour))
					touchesKnown = true;
			});
			if(touchesKnown)
			{
				steps[k] = 0;
				frontier.push_back(fogRevealed[k]);
			}
		}
		for(size_t head = 0; head < frontier.size(); ++head)
		{
			const int step = steps[slot[frontier[head]]];
			forNeighbours(frontier[head], [&](int neighbour)
			{
				auto it = slot.find(neighbour);
				if(it != slot.end() && steps[it->second] < 0)
				{
					steps[it->second] = step + 1;
					frontier.push_back(neighbour);
				}
			});
		}

		for(size_t k = 0; k < fogRevealed.size(); ++k)
		{
			const int index = fogRevealed[k];
			if(fogHidden[index] != 0)
				continue;
			const uint32_t hash = static_cast<uint32_t>(index) * 2654435761u;
			const float jitter = static_cast<float>((hash >> 16) & 1023u) / 1023.0f;
			fogDelay[index] = static_cast<float>(std::min(std::max(steps[k], 0), fogRevealMaxSteps)) * fogRevealStepDelay + jitter * fogRevealJitter;
			// 散到一半又被盖上、再揭开的图块可能还在列表里
			if(std::find(fogAnimating.begin(), fogAnimating.end(), index) == fogAnimating.end())
				fogAnimating.push_back(index);
		}
		fogRevealed.clear();
	}

	for(size_t k = 0; k < fogAnimating.size();)
	{
		const int index = fogAnimating[k];
		float step = elapsed;
		if(fogHidden[index] == 0 && fogDelay[index] > 0.0f)
		{
			fogDelay[index] -= step;
			if(fogDelay[index] > 0.0f)
			{
				++k;
				continue;
			}
			step = -fogDelay[index];
			fogDelay[index] = 0.0f;
		}

		if(fogHidden[index] == 0)
		{
			fogAmount[index] = std::max(0.0f, fogAmount[index] - step / fogRevealSeconds);
			encodeFogTile(index);
			fogDirty = true;
		}

		// 散尽或又被盖上：拿出列表（与最后一个对调）
		if(fogHidden[index] != 0 || fogAmount[index] <= 0.0f)
		{
			fogAnimating[k] = fogAnimating.back();
			fogAnimating.pop_back();
		}
		else
			++k;
	}

	if(fogDirty)
	{
		ENGINE->screenHandler().setMapFogField(fogRgba, fogSize);
		fogDirty = false;
	}
}

void MapViewCache::sendDayProgress(const std::shared_ptr<IMapRendererContext> & context)
{
	const auto now = std::chrono::steady_clock::now();
	if(now < nextDayProgress)
		return;
	nextDayProgress = now + std::chrono::milliseconds(250);
	const auto [day, progress] = context->dayProgress();
	ENGINE->screenHandler().setMapDayProgress(day, progress);
}

/// 一类物件的光（2026-11-18）：颜色已乘强度。灯笼、火把偏橙，熔岩偏红，法光偏青紫
struct LightProfile
{
	float height;
	float radius;
	float r;
	float g;
	float b;
	float halo;
	MapLight::Flicker flicker;
};

static std::optional<LightProfile> lightProfile(const CGObjectInstance * object)
{
	using Flicker = MapLight::Flicker;
	switch(object->ID.getNum())
	{
		case Obj::TOWN: // 满城灯火：光源在城中央、挂得高，罩住整座城
			return LightProfile{1.4f, 4.6f, 0.98f, 0.68f, 0.36f, 0.35f, Flicker::STEADY};
		case Obj::CAMPFIRE:
			return LightProfile{0.4f, 2.6f, 1.25f, 0.70f, 0.28f, 0.65f, Flicker::FIRE};
		case Obj::PILLAR_OF_FIRE:
			return LightProfile{1.2f, 3.0f, 1.30f, 0.72f, 0.26f, 0.7f, Flicker::FIRE};
		case Obj::FIERY_FIELDS:
			return LightProfile{0.3f, 2.4f, 0.95f, 0.48f, 0.17f, 0.35f, Flicker::FIRE};
		case Obj::LIGHTHOUSE:
			return LightProfile{2.5f, 5.0f, 1.10f, 0.95f, 0.64f, 0.6f, Flicker::STEADY};
		case Obj::LAVA_FLOW:
		case Obj::LAVA_LAKE:
			return LightProfile{0.2f, 2.4f, 1.00f, 0.36f, 0.10f, 0.4f, Flicker::LAVA};
		case Obj::VOLCANO:
			return LightProfile{1.5f, 3.2f, 1.10f, 0.40f, 0.11f, 0.5f, Flicker::LAVA};
		case Obj::MONOLITH_ONE_WAY_ENTRANCE:
		case Obj::MONOLITH_ONE_WAY_EXIT:
		case Obj::MONOLITH_TWO_WAY:
			return LightProfile{0.8f, 2.3f, 0.42f, 0.60f, 0.95f, 0.55f, Flicker::MAGIC};
		case Obj::SUBTERRANEAN_GATE:
			return LightProfile{0.6f, 2.2f, 0.56f, 0.42f, 0.88f, 0.45f, Flicker::MAGIC};
		case Obj::MAGIC_WELL:
		case Obj::MAGIC_SPRING:
			return LightProfile{0.4f, 2.0f, 0.30f, 0.55f, 0.78f, 0.45f, Flicker::MAGIC};
		case Obj::SHRINE_OF_MAGIC_INCANTATION:
		case Obj::SHRINE_OF_MAGIC_GESTURE:
		case Obj::SHRINE_OF_MAGIC_THOUGHT:
			return LightProfile{0.8f, 2.0f, 0.54f, 0.39f, 0.75f, 0.4f, Flicker::MAGIC};
		case Obj::STAR_AXIS:
		case Obj::SCHOOL_OF_MAGIC:
		case Obj::LIBRARY_OF_ENLIGHTENMENT:
			return LightProfile{1.0f, 2.2f, 0.40f, 0.40f, 0.62f, 0.3f, Flicker::MAGIC};
		case Obj::TAVERN:
		case Obj::TEMPLE:
		case Obj::SANCTUARY:
			return LightProfile{0.8f, 2.2f, 0.75f, 0.52f, 0.30f, 0.25f, Flicker::STEADY};
		case Obj::MINE:
		case Obj::GARRISON:
		case Obj::BORDER_GATE:
		case Obj::BORDERGUARD:
			return LightProfile{0.8f, 1.8f, 0.62f, 0.40f, 0.19f, 0.25f, Flicker::FIRE};
		case Obj::HERO: // 英雄举着火把：夜里能看清自己的英雄在哪
			return LightProfile{0.7f, 2.4f, 0.72f, 0.46f, 0.23f, 0.35f, Flicker::FIRE};
		default:
			return std::nullopt;
	}
}

/// 会隔一会儿闪一道光的宝物、资源
static bool isSparkling(const CGObjectInstance * object)
{
	switch(object->ID.getNum())
	{
		case Obj::RESOURCE:
		case Obj::ARTIFACT:
		case Obj::TREASURE_CHEST:
		case Obj::PANDORAS_BOX:
		case Obj::SPELL_SCROLL:
		case Obj::SEA_CHEST:
		case Obj::FLOTSAM:
		case Obj::OCEAN_BOTTLE:
			return true;
		default:
			return false;
	}
}

/// 城镇屋顶冒不冒炊烟（画法见 MapParticles::buildSmoke）。2026-12-16 用户要求关掉
static constexpr bool townSmoke = false;

/// 印多久淡完（秒）：风把沙地上的吹平得快，雪地上的留得久，从 footprintFadeStart 起开始淡；
/// 草地上踩倒的草十几秒就弹回来，踩下几秒后就开始淡（2026-12-18）
static constexpr float footprintFadeStart = 20.0f;
static constexpr float sandFootprintLife = 40.0f;
static constexpr float snowFootprintLife = 60.0f;
static constexpr float grassFootprintFadeStart = 3.0f;
static constexpr float grassFootprintLife = 14.0f;
/// 最多记这么多个印（所有地图层合计），再多就去掉最早的
static constexpr size_t maxStoredFootprints = 200;
/// 步行英雄的默认步态（2026-12-18 量过六位修士的行走帧：脚底在画布最下一行附近、水平居中，即站的图块下沿正中）。
/// 行走循环固定 400 毫秒、每格 150 毫秒，画面上一步要跨 1.3 个图块（脚本来就在滑），照着画面落脚印会稀得连不成路，
/// 所以按人的身量定步幅：半个图块一步、两脚各离中线 0.07 个图块
static constexpr float shoeStride = 0.5f;
static constexpr float shoeGauge = 0.07f;
static constexpr float shoeFeet = 0.42f;
/// 落脚的记录留多久（秒）：粒子那边按编号认，只要不漏掉就行
static constexpr float footfallKeep = 1.0f;
/// 河里的涟漪（2026-12-19）多久散尽（秒）：走着的一脚、踩进水的一脚、站着不动泛的一圈。
/// 合成器着色器按剩下的寿命比例算涟漪多大、漂了多远，与它的 rippleStepLife 等一致
static constexpr float rippleStepLife = 1.3f;
static constexpr float rippleSplashLife = 1.8f;
static constexpr float rippleIdleLife = 2.4f;
/// 站在水里不动时隔多久泛一圈（秒）；停下后先等这么多的六成（走着的涟漪还没散）
static constexpr float idleRippleEvery = 2.0f;
/// 脚下河水多少算踩在水里（riverWaterAt 的 water；水边过渡带的一半）
static constexpr float wetThreshold = 0.5f;

/// 物件在地图上的落点：可访问物件取入口格；不可访问的（熔岩流、火山、熔岩湖这类装饰）没有入口格，
/// 问 visitablePos() 每次都会写一条 DEBUG 日志——每帧收集光源时熔岩在视野附近就是每秒几千行
/// （2026-11-19 日志两小时涨到 40 MB），所以改取锚点格
static int3 objectSpot(const CGObjectInstance * object)
{
	return object->isVisitable() ? object->visitablePos() : object->anchorPos();
}

void MapViewCache::sendObjectEffects(const std::shared_ptr<IMapRendererContext> & context)
{
	// 光最远照 5 个图块：可见窗口外这一圈里的光也能照进来
	constexpr int reach = 5;
	const int level = model->getLevel();
	const Rect tiles = model->getCachedTilesRect();

	const auto now = std::chrono::steady_clock::now();
	float dt = 0.0f;
	if(lastEffectsTime != std::chrono::steady_clock::time_point{})
		dt = std::clamp(std::chrono::duration<float>(now - lastEffectsTime).count(), 0.0f, 0.25f);
	lastEffectsTime = now;

	objectEffects.lights.clear();
	objectEffects.sparkles.clear();
	objectEffects.chimneys.clear();
	objectEffects.dust.clear();
	objectEffects.heroes.clear();
	++litFrame;
	for(int y = tiles.top() - reach; y < tiles.bottom() + reach; ++y)
	{
		for(int x = tiles.left() - reach; x < tiles.right() + reach; ++x)
		{
			const int3 tile(x, y, level);
			if(!context->isInMap(tile))
				continue;

			for(const ObjectInstanceID & objectID : context->getObjects(tile))
			{
				if(objectID.getNum() < 0)
					continue;
				const auto id = static_cast<size_t>(objectID.getNum());
				if(id >= litStamp.size())
					litStamp.resize(id + 64, 0);
				if(litStamp[id] == litFrame)
					continue;
				litStamp[id] = litFrame;

				const CGObjectInstance * object = context->getObject(objectID);
				if(!object)
					continue;
				const std::optional<LightProfile> profile = lightProfile(object);
				const bool sparkling = isSparkling(object);
				const bool town = object->ID == Obj::TOWN;
				if(!profile && !sparkling && !town)
					continue;

				// 光源放在物件占地的中央；英雄放在他站的格子上，走路时跟着动画平滑移动
				float centerX = 0.0f;
				float centerY = 0.0f;
				int3 lookout = objectSpot(object);
				const CGHeroInstance * hero = nullptr;
				std::set<int3> blocked;
				if(object->ID == Obj::HERO)
				{
					hero = dynamic_cast<const CGHeroInstance *>(object);
					if(!hero || hero->isGarrisoned())
						continue;
					const int3 anchor = object->anchorPos();
					const Point moving = context->objectImageOffset(objectID, anchor);
					const int3 standing = object->visitablePos() - anchor;
					centerX = static_cast<float>(anchor.x + standing.x) + 0.5f + static_cast<float>(moving.x) / 32.0f;
					centerY = static_cast<float>(anchor.y + standing.y) + 0.5f + static_cast<float>(moving.y) / 32.0f;
				}
				else
				{
					blocked = object->getBlockedPos();
					if(blocked.empty())
					{
						centerX = static_cast<float>(lookout.x) + 0.5f;
						centerY = static_cast<float>(lookout.y) + 0.5f;
					}
					else
					{
						for(const int3 & position : blocked)
						{
							centerX += static_cast<float>(position.x);
							centerY += static_cast<float>(position.y);
						}
						centerX = centerX / static_cast<float>(blocked.size()) + 0.5f;
						centerY = centerY / static_cast<float>(blocked.size()) + 0.5f;
					}
					if(!object->isVisitable())
						lookout = int3(static_cast<int>(centerX), static_cast<int>(centerY), level);
				}

				// 迷雾里的不画：光照到看得见的地方会暴露藏着的城镇、营火，炊烟、闪光、蹄印也一样
				if(!context->isInMap(lookout) || !context->isVisible(lookout))
					continue;

				if(profile)
				{
					MapLight light;
					light.x = centerX;
					light.y = centerY;
					light.height = profile->height;
					light.radius = profile->radius;
					light.r = profile->r;
					light.g = profile->g;
					light.b = profile->b;
					light.halo = profile->halo;
					light.flicker = profile->flicker;
					light.seed = static_cast<float>(objectID.getNum() % 97) * 0.61f;
					objectEffects.lights.push_back(light);
				}

				if(hero)
					trackHero(context, hero, centerX, centerY, dt, now);

				if(sparkling)
				{
					// 宝物、资源的画面就在它站的那一格里，略偏上
					MapSparkle sparkle;
					sparkle.x = static_cast<float>(lookout.x) + 0.5f;
					sparkle.y = static_cast<float>(lookout.y) + 0.4f;
					sparkle.halfWidth = 0.36f;
					sparkle.halfHeight = 0.36f;
					sparkle.seed = static_cast<float>(objectID.getNum() % 211) * 0.37f;
					objectEffects.sparkles.push_back(sparkle);
				}

				if(townSmoke && town && !blocked.empty())
				{
					// 炊烟从城里最上一排房子的屋顶冒出：两三处，在占地范围里左右错开
					int left = std::numeric_limits<int>::max();
					int right = std::numeric_limits<int>::min();
					int top = std::numeric_limits<int>::max();
					for(const int3 & position : blocked)
					{
						left = std::min(left, position.x);
						right = std::max(right, position.x);
						top = std::min(top, position.y);
					}
					const float width = static_cast<float>(right - left + 1);
					const int count = width >= 4.0f ? 3 : 2;
					for(int i = 0; i < count; ++i)
					{
						// 只在占地中间六成里：两边的占地常是城墙外的空地、树林
						const float share = 0.2f + 0.6f * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
						const float jitter = static_cast<float>((objectID.getNum() * 7 + i * 13) % 10) / 10.0f - 0.5f;
						MapChimney chimney;
						chimney.x = static_cast<float>(left) + width * share + jitter * 0.4f;
						chimney.y = static_cast<float>(top) + 0.5f;
						chimney.height = 0.9f + 0.3f * static_cast<float>((objectID.getNum() + i * 5) % 4) / 3.0f;
						chimney.seed = static_cast<float>(objectID.getNum() % 89) * 1.3f + static_cast<float>(i) * 7.1f;
						objectEffects.chimneys.push_back(chimney);
					}
				}
			}
		}
	}

	// 走出视野、或者没了的英雄，过一会儿就不再记他走到哪了
	std::erase_if(heroTrails, [&](const auto & entry) { return now - entry.second.seen > std::chrono::seconds(2); });

	collectFootprints(tiles, now);
	const CGObjectInstance * guardian = findGuardian(context);
	updateHighlight(context, guardian, now);
	updateGuardZone(context, guardian, dt);

	ENGINE->screenHandler().setMapObjectEffects(objectEffects);
}

void MapViewCache::trackHero(const std::shared_ptr<IMapRendererContext> & context, const CGHeroInstance * hero, float x, float y, float dt, std::chrono::steady_clock::time_point now)
{
	const int id = hero->id.getNum();
	objectEffects.heroes.push_back({id, x, y + gaitOf(hero).feet});
	const auto known = heroTrails.find(id);
	// 第一次看见、或者一下子挪了一个多图块（传送、换了地图层、重新载入）：从这里重新开始记，不画中间
	if(known == heroTrails.end() || std::hypot(x - known->second.x, y - known->second.y) > 1.5f)
	{
		heroTrails[id] = HeroTrail{x, y, 0.0f, 1, now};
		return;
	}

	HeroTrail & trail = known->second;
	const float fromX = trail.x;
	const float fromY = trail.y;
	const float moveX = x - fromX;
	const float moveY = y - fromY;
	const float moved = std::hypot(moveX, moveY);
	const float vx = dt > 0.0f ? moveX / dt : 0.0f;
	const float vy = dt > 0.0f ? moveY / dt : 0.0f;
	trail.x = x;
	trail.y = y;
	trail.seen = now;

	// 坐船的不沾地；飞着的（天使之翼、飞行术）也不
	if(hero->inBoat() || hero->hasBonusOfType(BonusType::FLYING_MOVEMENT))
	{
		trail.since = 0.0f;
		return;
	}

	const HeroGait & gait = gaitOf(hero);
	const int level = hero->visitablePos().z;
	const int3 tile(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y + gait.feet)), level);
	if(!context->isInMap(tile))
		return;
	const TerrainTile & ground = context->getMapTile(tile);
	const TerrainId terrain = ground.getTerrainID();
	const bool road = ground.hasRoad();

	// 蹚水（2026-12-19）：按脚落的位置查河水，不按站的图块（脚画在图块下沿：顺着东西向的河走时脚在南岸上，不溅水）。
	// 路过河当是石桥、踏石，不算。踩进水的那一下溅一大片、泛一大圈；站在水里不动，隔一会儿泛一圈淡的
	const float speed = std::hypot(vx, vy);
	const WaterHere water = road ? WaterHere() : riverWaterAt(x, y + gait.feet, level);
	const bool wet = water.water > wetThreshold;
	if(wet && !trail.wet && speed > 0.3f)
	{
		addRipple(x, y + gait.feet, level, water, MapFootprint::Ripple::SPLASH, now);
		addFootfall(x, y + gait.feet, level, vx / speed, vy / speed, id, MapFootfall::Kind::SPLASH, now);
		playWadeSound(MapFootfall::Kind::SPLASH, now);
	}
	trail.wet = wet;
	if(wet && speed < 0.05f)
	{
		trail.calm += dt;
		if(trail.calm >= idleRippleEvery)
		{
			trail.calm -= idleRippleEvery;
			addRipple(x, y + gait.feet, level, water, MapFootprint::Ripple::IDLE, now);
		}
	}
	else
		trail.calm = idleRippleEvery * 0.4f;

	// 扬尘：走路时才有；路上是夯实的土路，扬的是一点泥土。草地不扬尘，落脚时踢起几片草屑（plantFoot）；水里不扬尘
	if(speed > 0.3f && !wet)
	{
		std::optional<MapDustSource::Kind> kind;
		if(road)
			kind = MapDustSource::Kind::DIRT;
		else if(terrain == TerrainId::SAND)
			kind = MapDustSource::Kind::SAND;
		else if(terrain == TerrainId::DIRT || terrain == TerrainId::ROUGH || terrain == TerrainId::SUBTERRANEAN)
			kind = MapDustSource::Kind::DIRT;
		else if(terrain == TerrainId::SNOW)
			kind = MapDustSource::Kind::SNOW;
		else if(terrain == TerrainId::LAVA)
			kind = MapDustSource::Kind::ASH;

		if(kind)
		{
			MapDustSource source;
			source.x = x;
			source.y = y + gait.feet;
			source.vx = vx;
			source.vy = vy;
			source.kind = *kind;
			source.id = id;
			objectEffects.dust.push_back(source);
		}
	}

	// 印：每走 stride 落一脚，落点按这一帧走过的线段插值（帧率低时间距也匀）。步行左右脚交替，往两边各偏 gauge
	if(moved < 1e-4f)
		return;
	const float dirX = moveX / moved;
	const float dirY = moveY / moved;
	float travelled = 0.0f;
	while(trail.since + (moved - travelled) >= gait.stride)
	{
		travelled += gait.stride - trail.since;
		trail.since = 0.0f;
		trail.foot = -trail.foot;
		const float side = gait.gauge * static_cast<float>(trail.foot);
		const float printX = fromX + dirX * travelled - dirY * side;
		const float printY = fromY + dirY * travelled + dirX * side + gait.feet;
		plantFoot(context, gait, printX, printY, level, dirX, dirY, id, now);
	}
	trail.since += moved - travelled;
}

void MapViewCache::plantFoot(const std::shared_ptr<IMapRendererContext> & context, const HeroGait & gait, float x, float y, int level, float dirX, float dirY,
	int hero, std::chrono::steady_clock::time_point now)
{
	const int3 tile(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)), level);
	if(!context->isInMap(tile))
		return;
	const TerrainTile & ground = context->getMapTile(tile);
	// 路上是夯实的，不留印（路过河当是石桥、踏石，也不溅水）
	if(ground.hasRoad())
		return;

	// 河水里：不留印（河面盖在地面上，印也看不见），泛一圈涟漪、溅几滴水
	const WaterHere water = riverWaterAt(x, y, level);
	if(water.water > wetThreshold)
	{
		addRipple(x, y, level, water, MapFootprint::Ripple::STEP, now);
		addFootfall(x, y, level, dirX, dirY, hero, MapFootfall::Kind::WADE, now);
		playWadeSound(MapFootfall::Kind::WADE, now);
		return;
	}

	std::optional<MapFootprint::Ground> kind;
	const TerrainId terrain = ground.getTerrainID();
	if(terrain == TerrainId::SAND)
		kind = MapFootprint::Ground::SAND;
	else if(terrain == TerrainId::SNOW)
		kind = MapFootprint::Ground::SNOW;
	else if(terrain == TerrainId::GRASS)
		kind = MapFootprint::Ground::GRASS;
	if(!kind)
		return;

	Footprint footprint;
	footprint.print.x = x;
	footprint.print.y = y;
	footprint.print.dirX = dirX;
	footprint.print.dirY = dirY;
	footprint.print.ground = *kind;
	footprint.print.shape = gait.shape;
	footprint.level = level;
	footprint.made = now;
	footprints.push_back(footprint);
	while(footprints.size() > maxStoredFootprints)
		footprints.pop_front();

	if(*kind == MapFootprint::Ground::GRASS)
		addFootfall(x, y, level, dirX, dirY, hero, MapFootfall::Kind::GRASS, now);
}

void MapViewCache::addRipple(float x, float y, int level, const WaterHere & water, MapFootprint::Ripple ripple, std::chrono::steady_clock::time_point now)
{
	Footprint footprint;
	footprint.print.x = x;
	footprint.print.y = y;
	footprint.print.dirX = water.flowX;
	footprint.print.dirY = water.flowY;
	footprint.print.ground = MapFootprint::Ground::WATER;
	footprint.print.ripple = ripple;
	footprint.level = level;
	footprint.made = now;
	footprints.push_back(footprint);
	while(footprints.size() > maxStoredFootprints)
		footprints.pop_front();
}

void MapViewCache::addFootfall(float x, float y, int level, float dirX, float dirY, int hero, MapFootfall::Kind kind, std::chrono::steady_clock::time_point now)
{
	Footfall footfall;
	footfall.fall.x = x;
	footfall.fall.y = y;
	footfall.fall.dirX = dirX;
	footfall.fall.dirY = dirY;
	footfall.fall.hero = hero;
	footfall.fall.serial = ++footfallSerial;
	footfall.fall.kind = kind;
	footfall.level = level;
	footfall.made = now;
	footfalls.push_back(footfall);
}

namespace
{
/// 蹚水声：走的每一脚最密隔多少秒一声（默认每格 150 毫秒、一格两步，每一脚都放太密，哗啦声连成一片）；
/// 踩进水的那一声之后多久不放走的那一声（它自己有 0.7 秒的尾音）
constexpr float wadeSoundGap = 0.22f;
constexpr float splashSoundHold = 0.35f;
constexpr int maxWadeSounds = 8;
}

void MapViewCache::playWadeSound(MapFootfall::Kind kind, std::chrono::steady_clock::time_point now)
{
	const bool splash = kind == MapFootfall::Kind::SPLASH;
	const int slot = splash ? 1 : 0;
	const std::string stem = splash ? "MAPSPLS" : "MAPWADE";
	if(wadeSoundCount[slot] < 0)
	{
		wadeSoundCount[slot] = 0;
		while(wadeSoundCount[slot] < maxWadeSounds
			&& CResourceHandler::get()->existsResource(AudioPath::builtin(stem + std::to_string(wadeSoundCount[slot])).addPrefix("SOUNDS/")))
			++wadeSoundCount[slot];
	}
	const int count = wadeSoundCount[slot];
	if(count == 0)
		return;

	const float since = std::chrono::duration<float>(now - wadeSoundAt).count();
	if(!splash && since < wadeSoundGap)
		return;
	wadeSoundAt = splash ? now + std::chrono::milliseconds(static_cast<int>((splashSoundHold - wadeSoundGap) * 1000.0f)) : now;

	// 随机挑一个，不和上一次同一个
	wadeSoundSeed = wadeSoundSeed * 1664525u + 1013904223u;
	int pick = static_cast<int>((wadeSoundSeed >> 8) % static_cast<uint32_t>(count));
	if(count > 1 && pick == wadeSoundLast[slot])
		pick = (pick + 1) % count;
	wadeSoundLast[slot] = pick;
	ENGINE->sound().playSound(AudioPath::builtin(stem + std::to_string(pick)));
}

const MapViewCache::HeroGait & MapViewCache::gaitOf(const CGHeroInstance * hero)
{
	// 动画名与 HeroMovementController 找专用脚步声时一样取（去掉 SPRITES/ 前缀）
	std::string anim = hero->appearance ? hero->appearance->animationFile.getName() : std::string();
	if(boost::starts_with(anim, "SPRITES/"))
		anim = anim.substr(std::string("SPRITES/").length());

	const auto known = heroGaits.find(anim);
	if(known != heroGaits.end())
		return known->second;

	HeroGait gait;
	const JsonPath path = JsonPath::builtin("config/mapGaits/" + anim);
	if(!anim.empty() && CResourceHandler::get()->existsResource(path))
	{
		const JsonNode node(path);
		if(node["print"].String() == "shoe")
		{
			gait.shape = MapFootprint::Shape::SHOE;
			gait.stride = shoeStride;
			gait.gauge = shoeGauge;
			gait.feet = shoeFeet;
		}
		if(node["stride"].isNumber())
			gait.stride = std::clamp(static_cast<float>(node["stride"].Float()), 0.15f, 2.0f);
		if(node["gauge"].isNumber())
			gait.gauge = std::clamp(static_cast<float>(node["gauge"].Float()), 0.0f, 0.5f);
		if(node["feet"].isNumber())
			gait.feet = std::clamp(static_cast<float>(node["feet"].Float()), -0.5f, 0.5f);
		logGlobal->debug("Hero map gait %s: %s, stride %.2f, gauge %.2f, feet %.2f", anim, node["print"].String(), gait.stride, gait.gauge, gait.feet);
	}
	return heroGaits.emplace(anim, gait).first->second;
}

void MapViewCache::collectFootprints(const Rect & tiles, std::chrono::steady_clock::time_point now)
{
	auto fadeStartOf = [](const Footprint & footprint)
	{
		return footprint.print.ground == MapFootprint::Ground::GRASS ? grassFootprintFadeStart : footprintFadeStart;
	};
	auto lifeOf = [](const Footprint & footprint)
	{
		switch(footprint.print.ground)
		{
			case MapFootprint::Ground::SNOW:
				return snowFootprintLife;
			case MapFootprint::Ground::GRASS:
				return grassFootprintLife;
			case MapFootprint::Ground::WATER:
				return footprint.print.ripple == MapFootprint::Ripple::SPLASH ? rippleSplashLife
					: (footprint.print.ripple == MapFootprint::Ripple::IDLE ? rippleIdleLife : rippleStepLife);
			default:
				return sandFootprintLife;
		}
	};
	std::erase_if(footprints, [&](const Footprint & footprint)
	{
		return std::chrono::duration<float>(now - footprint.made).count() > lifeOf(footprint);
	});

	objectEffects.footprints.clear();
	const int level = model->getLevel();
	for(const Footprint & footprint : footprints)
	{
		if(footprint.level != level)
			continue;
		// 只要可见窗口附近的（合成器最多画 maxFootprints 个，取最新的）
		if(footprint.print.x < static_cast<float>(tiles.left() - 1) || footprint.print.x > static_cast<float>(tiles.right() + 1)
			|| footprint.print.y < static_cast<float>(tiles.top() - 1) || footprint.print.y > static_cast<float>(tiles.bottom() + 1))
			continue;
		const float age = std::chrono::duration<float>(now - footprint.made).count();
		const float life = lifeOf(footprint);
		MapFootprint print = footprint.print;
		if(print.ground == MapFootprint::Ground::WATER)
		{
			// 涟漪：剩下的寿命比例，合成器据此算多大、漂多远、多淡
			print.alpha = std::clamp(1.0f - age / life, 0.0f, 1.0f);
		}
		else
		{
			const float fadeStart = fadeStartOf(footprint);
			const float fade = std::clamp((age - fadeStart) / (life - fadeStart), 0.0f, 1.0f);
			print.alpha = (1.0f - fade) * (1.0f - fade);
		}
		objectEffects.footprints.push_back(print);
	}

	// 落脚：留最近一秒的，粒子那边按编号只踢一次草屑、溅一次水
	std::erase_if(footfalls, [&](const Footfall & footfall) { return std::chrono::duration<float>(now - footfall.made).count() > footfallKeep; });
	objectEffects.footfalls.clear();
	for(const Footfall & footfall : footfalls)
		if(footfall.level == level)
			objectEffects.footfalls.push_back(footfall.fall);
}

void MapViewCache::setHoveredObject(int objectID, MapHighlight::Tone tone, const int3 & battleTile)
{
	hoveredObject = objectID;
	hoveredTone = static_cast<uint8_t>(tone);
	hoveredBattleTile = battleTile.isValid() ? battleTile.x | battleTile.y << 12 | battleTile.z << 24 : -1;
}

const CGObjectInstance * MapViewCache::findGuardian(const std::shared_ptr<IMapRendererContext> & context) const
{
	if(!canvasesOnGpu || !GAME->interface() || !GAME->interface()->makingTurn)
		return nullptr;

	const CMap & map = *GAME->map().getMap();
	const auto guardianOf = [&](const int3 & tile) -> const CGObjectInstance *
	{
		if(tile.z != model->getLevel() || !context->isInMap(tile))
			return nullptr;

		const int3 position = map.guardingCreaturePosition(tile);
		if(!context->isInMap(position) || !context->isVisible(position))
			return nullptr;

		for(const auto & objectID : context->getMapTile(position).visitableObjects)
		{
			const auto * object = context->getObject(objectID);
			if(object && object->ID == Obj::MONSTER)
				return object;
		}
		return nullptr;
	};

	const int hovered = hoveredBattleTile;
	if(hovered >= 0)
		if(const auto * guardian = guardianOf(int3(hovered & 0xfff, hovered >> 12 & 0xfff, hovered >> 24)))
			return guardian;

	// 路线的终点在 nodes 的最前面
	const CGPath * path = context->currentPath();
	if(path && !path->nodes.empty() && path->nodes.front().action == EPathNodeAction::BATTLE)
		return guardianOf(path->nodes.front().coord);

	return nullptr;
}

void MapViewCache::updateGuardZone(const std::shared_ptr<IMapRendererContext> & context, const CGObjectInstance * guardian, float dt)
{
	// 淡入、淡出各用多久（秒）
	constexpr float fadeIn = 0.15f;
	constexpr float fadeOut = 0.12f;

	MapGuardZone & zone = objectEffects.guardZone;
	if(!guardian)
	{
		zone.strength = guardZoneLevel == model->getLevel() ? std::max(0.0f, zone.strength - dt / fadeOut) : 0.0f;
		if(zone.strength == 0.0f)
			guardZoneObject = -1;
		return;
	}

	// 换了一只野怪就重新淡入
	if(guardZoneObject != guardian->id.getNum())
		zone.strength = 0.0f;
	guardZoneObject = guardian->id.getNum();
	guardZoneLevel = model->getLevel();

	// 与 CMap::guardingCreaturePosition 同一套规则：野怪四周 8 格，水陆相同，野怪够得着（建筑只能从前面进的入口，背后的野怪够不着）
	const CMap & map = *GAME->map().getMap();
	const int3 center = guardian->visitablePos();
	const bool water = context->getMapTile(center).isWater();
	zone.x = center.x;
	zone.y = center.y;
	zone.cells = 0;
	for(int dy = -1; dy <= 1; ++dy)
	{
		for(int dx = -1; dx <= 1; ++dx)
		{
			const int3 tile = center + int3(dx, dy, 0);
			if(!context->isInMap(tile) || !context->isVisible(tile))
				continue;

			const TerrainTile & info = context->getMapTile(tile);
			const bool enterable = info.entrableTerrain() && (!info.blocked() || info.visitable()) && info.isWater() == water;
			if(tile == center || (enterable && map.checkForVisitableDir(center, &info, tile)))
				zone.cells |= 1u << ((dy + 1) * 3 + (dx + 1));
		}
	}
	zone.strength = std::min(1.0f, zone.strength + dt / fadeIn);
}

/// 悬停描边画布四周留的边（原版像素），要比合成器描边的宣纸晕半径（highlightHaloReach）宽
static constexpr int highlightMargin = 8;

void MapViewCache::updateHighlight(const std::shared_ptr<IMapRendererContext> & context, const CGObjectInstance * guardian, std::chrono::steady_clock::time_point now)
{
	MapHighlight & highlight = objectEffects.highlight;
	const bool showGuardian = guardian && (hoveredBattleTile >= 0 || hoveredObject < 0);
	const int id = showGuardian ? guardian->id.getNum() : hoveredObject.load();
	const CGObjectInstance * object = id >= 0 && canvasesOnGpu ? context->getObject(ObjectInstanceID(id)) : nullptr;
	if(object && (object->anchorPos().z != model->getLevel() || !context->isInMap(objectSpot(object)) || !context->isVisible(objectSpot(object))))
		object = nullptr;

	if(!object)
	{
		highlight = MapHighlight{};
		highlightDrawnObject = -1;
		return;
	}

	const int3 anchor = object->anchorPos();
	const int width = std::max(1, object->getWidth());
	const int height = std::max(1, object->getHeight());
	// 图往右挪过的野怪会伸进右邻格
	const int extra = MapRendererContextState::imageShift(object) > 0 ? 1 : 0;
	const Point size((width + extra) * 32 + highlightMargin * 2, height * 32 + highlightMargin * 2);

	if(!highlightCanvas || highlightCanvasSize != size)
	{
		highlightCanvas = createCanvas(size);
		highlightCanvasSize = size;
		highlightDrawnObject = -1;
	}

	if(id != highlightDrawnObject)
		highlightSince = now;

	// 换了物件就重画；同一件每 0.1 秒重画一次跟上旗子、物件动画，英雄每帧重画（走路时画面在动）
	if(id != highlightDrawnObject || object->ID == Obj::HERO || now - highlightDrawnAt > std::chrono::milliseconds(100))
	{
		highlightCanvas->drawColor(Rect(Point(0, 0), size), ColorRGBA(0, 0, 0, 0));
		for(int ty = 0; ty < height; ++ty)
		{
			for(int tx = 0; tx < width + extra; ++tx)
			{
				const int3 tile(anchor.x - (width - 1) + tx, anchor.y - (height - 1) + ty, anchor.z);
				// 平铺时伸出地图的部分本来就不画（图外只画边框）；立牌透视整件画出来、可以高出地图上沿，描边也要整件
				if(!context->isInMap(tile) && !cardMode)
					continue;
				Canvas part(*highlightCanvas, Rect(highlightMargin + tx * 32, highlightMargin + ty * 32, 32, 32));
				mapRenderer->renderSingleObject(*context, part, tile, object);
			}
		}
		highlightDrawnObject = id;
		highlightDrawnAt = now;
		++highlightRevision;
	}

	const float margin = static_cast<float>(highlightMargin) / 32.0f;
	highlight.canvas = highlightCanvas.get();
	highlight.x = static_cast<float>(anchor.x - (width - 1)) - margin;
	highlight.y = static_cast<float>(anchor.y - (height - 1)) - margin;
	highlight.width = static_cast<float>(width + extra) + 2.0f * margin;
	highlight.height = static_cast<float>(height) + 2.0f * margin;
	// 立牌透视：描边画布按这件物件的立牌摆（整件缩放 k、脚底钉在地面上），换算成合成器按平铺摆放时的等效地图坐标
	if(const MapParallax parallax = model->getParallax(); cardMode && parallax.active())
	{
		const float footY = static_cast<float>(anchor.y + 1);
		const float k = parallax.scaleAt(footY);
		const float lift = (1.0f - parallax.squash()) * (footY - parallax.centerY);
		highlight.x = parallax.centerX + k * (highlight.x - parallax.centerX);
		highlight.y = parallax.centerY + k * (highlight.y - parallax.centerY - lift);
		highlight.width *= k;
		highlight.height *= k;
	}
	highlight.tone = showGuardian ? MapHighlight::Tone::ENEMY : static_cast<MapHighlight::Tone>(hoveredTone.load());
	highlight.revision = highlightRevision;
	// 移上去 0.15 秒内淡入
	highlight.strength = std::clamp(std::chrono::duration<float>(now - highlightSince).count() / 0.15f, 0.0f, 1.0f);
}

void MapViewCache::noteHeroStep(const int3 & tile)
{
	std::lock_guard lock(heroStepsMutex);
	// 只留最近几步：渲染停了很久（如打开了别的窗口）时不必一下子惊起一串
	if(pendingHeroSteps.size() >= 8)
		pendingHeroSteps.erase(pendingHeroSteps.begin());
	pendingHeroSteps.push_back(tile);
}

float MapViewCache::roostAt(const int3 & tile) const
{
	if(tile.x < 0 || tile.y < 0 || tile.x >= roostMapSize.x || tile.y >= roostMapSize.y)
		return 0.0f;
	return birdRoosts[static_cast<size_t>(tile.y * roostMapSize.x + tile.x)];
}

/// 一片林子飞起过鸟之后，这么久之内、这么近的树上不再飞起
static constexpr auto flockCooldown = std::chrono::seconds(25);
static constexpr int flockCooldownRadius = 3;

bool MapViewCache::flockedRecently(const int3 & tile, std::chrono::steady_clock::time_point now) const
{
	for(const auto & [place, when] : recentFlocks)
		if(now - when < flockCooldown && std::abs(place.x - tile.x) <= flockCooldownRadius && std::abs(place.y - tile.y) <= flockCooldownRadius)
			return true;
	return false;
}

void MapViewCache::launchFlock(const int3 & roost, float directionX, float directionY, std::chrono::steady_clock::time_point now)
{
	// 从图块中间偏上起飞：栖鸟的图块大多是树冠
	ENGINE->screenHandler().startMapBirdFlock(static_cast<float>(roost.x) + 0.5f, static_cast<float>(roost.y) + 0.3f, directionX, directionY);
	recentFlocks.emplace_back(roost, now);
}

void MapViewCache::updateBirds(const std::shared_ptr<IMapRendererContext> & context)
{
	const auto now = std::chrono::steady_clock::now();
	std::erase_if(recentFlocks, [&](const auto & entry) { return now - entry.second >= flockCooldown; });

	std::vector<int3> steps;
	{
		std::lock_guard lock(heroStepsMutex);
		steps.swap(pendingHeroSteps);
	}

	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	const int level = model->getLevel();

	// 1. 英雄走到树林边：两格内有鸟栖的树，七成机会惊起一群，背着英雄飞走
	for(const int3 & step : steps)
	{
		if(step.z != level || unit(birdRandom) > 0.7f)
			continue;

		std::optional<int3> roost;
		float best = 0.0f;
		for(int dy = -2; dy <= 2; ++dy)
		{
			for(int dx = -2; dx <= 2; ++dx)
			{
				const int3 tile = step + int3(dx, dy, 0);
				const float strength = roostAt(tile);
				if(strength < 0.2f || !context->isInMap(tile) || !context->isVisible(tile) || flockedRecently(tile, now))
					continue;

				const float score = strength * (0.5f + 0.5f * unit(birdRandom));
				if(score > best)
				{
					best = score;
					roost = tile;
				}
			}
		}
		if(!roost)
			continue;

		// 背着英雄飞，方向随机偏一点；正好落在英雄脚下时随便挑个方向
		float directionX = static_cast<float>(roost->x - step.x);
		float directionY = static_cast<float>(roost->y - step.y);
		float angle = std::hypot(directionX, directionY) > 0.1f ? std::atan2(directionY, directionX) : unit(birdRandom) * 6.2832f;
		angle += (unit(birdRandom) - 0.5f) * 1.0f;
		launchFlock(*roost, std::cos(angle), std::sin(angle), now);
	}

	// 2. 没人惊动时，林子里也偶尔自己飞起一群（顺着风飞），地图看上去才是活的
	if(nextAmbientFlock == std::chrono::steady_clock::time_point{})
		nextAmbientFlock = now + std::chrono::seconds(8 + static_cast<int>(unit(birdRandom) * 12.0f));

	if(now < nextAmbientFlock)
		return;

	nextAmbientFlock = now + std::chrono::seconds(18 + static_cast<int>(unit(birdRandom) * 22.0f));

	std::vector<int3> candidates;
	const Rect tiles = model->getCachedTilesRect();
	for(int y = tiles.top(); y < tiles.bottom(); ++y)
	{
		for(int x = tiles.left(); x < tiles.right(); ++x)
		{
			const int3 tile(x, y, level);
			if(roostAt(tile) >= 0.5f && context->isInMap(tile) && context->isVisible(tile) && !flockedRecently(tile, now))
				candidates.push_back(tile);
		}
	}
	if(candidates.empty())
		return;

	const int3 roost = candidates[std::min(candidates.size() - 1, static_cast<size_t>(unit(birdRandom) * static_cast<float>(candidates.size())))];
	const float angle = std::atan2(0.34f, 0.94f) + (unit(birdRandom) - 0.5f) * 2.4f;
	launchFlock(roost, std::cos(angle), std::sin(angle), now);
}

void MapViewCache::drawCachedArea(Canvas & target, const Rect & cacheArea, const Point & position, const Point & size) const
{
	const Canvas ground(*terrain, cacheArea);

	if(model->getCacheTileSize() == model->getSingleTileSize())
		target.draw(ground, position);
	else
		target.drawScaled(ground, position, size);

	if(!layered)
		return;

	// 立牌透视时物件层是屏幕空间的，由 renderCachedTiles() 整张盖上
	if(!cardMode)
	{
		target.drawLayerPremultiplied(Canvas(*objectLayer, cacheArea), position, size);
		target.drawLayerPremultiplied(Canvas(*swayLayer, cacheArea), position, size);
	}
	target.drawLayerPremultiplied(Canvas(*overlayLayer, cacheArea), position, size);
}

void MapViewCache::update(const std::shared_ptr<IMapRendererContext> & context)
{
	// 测试用：每 5 秒在日志里记一次大地图的平均帧率，透视、平铺用同一把尺子比
	{
		const auto now = std::chrono::steady_clock::now();
		if(frameStats.frames == 0)
		{
			frameStats.since = now;
			frameStats.worst = 0.0;
			frameStats.slow = 0;
		}
		else
		{
			const double frame = std::chrono::duration<double>(now - frameStats.last).count();
			frameStats.worst = std::max(frameStats.worst, frame);
			if(frame > 1.0 / 30.0)
				++frameStats.slow;
		}
		frameStats.last = now;
		++frameStats.frames;
		const double seconds = std::chrono::duration<double>(now - frameStats.since).count();
		if(seconds >= 5.0)
		{
			logGlobal->info("Map frames: %.1f fps (cards %d) slow %d worst %.0f ms", (frameStats.frames - 1) / seconds, cardMode ? 1 : 0, frameStats.slow, frameStats.worst * 1000.0);
			frameStats.frames = 0;
		}
	}

	// 拼图地图要整体变灰，水面特效会在灰图上加回颜色，所以灰度视图不分层
	wantLayers = useGpuLayer && !context->filterGrayscale() && ENGINE->screenHandler().isMapLayeringSupported();

	// 立牌透视只在交给合成器画（分层、不要自己的图层：文字覆盖、传送过渡时没有合成器）时开
	model->setParallaxTilt(wantLayers && !needsOwnLayer(context) ? parallaxTilt : 0.0f);
	ensureCanvases();
	if(!layered && model->getParallax().active())
	{
		model->setParallaxTilt(0.0f);
		ensureCanvases();
	}

	// 分层才有着色器做风场和光影：这时树木定格在第 0 帧、画进摇摆层，有起伏图的物件只画接触阴影；否则照原来逐帧晃动、画原来的阴影。
	// 缓存存缩小图块（图块不到 16 像素）时也按不分层画物件：摇摆层、风场、起伏层这时不画（见 drawPendingLayers）
	mapRenderer->setLayeredEffects(layered && model->getCacheTileSize() == MapViewModel::getNativeTileSize());

	// 云雾迷雾：只有交给合成器直接画到屏幕上时才有着色器画云；文字覆盖、传送过渡（以及不分层时的察看世界）要自己的图层（见 render()），
	// 那时覆盖层照旧画原版迷雾。切换时迷雾里的图块校验值会变，覆盖层随之重画
	cloudFogActive = layered && !forceOriginalFog && !needsOwnLayer(context);
	mapRenderer->setCloudFog(cloudFogActive);

	if(layered)
	{
		const int3 mapSize = context->getMapSize();
		if(fogLevel != model->getLevel() || fogSize != Point(mapSize.x, mapSize.y))
			resetFogField(context);
		else
			scanFogOffscreen(context);
	}

	if(layered && depthFieldLevel != model->getLevel())
	{
		// 地图只有地上（0）、地下（1）两层
		ENGINE->screenHandler().setMapUnderground(model->getLevel() > 0);
		sendDepthField(context);
		sendVegetationField(context);
		sendAtmosphereField(context);
		sendTerrainField(context);
		sendRiverField(context);
	}

	if(layered)
	{
		updateBirds(context);
		sendDayProgress(context);
		sendObjectEffects(context);
	}

	Rect dimensions = model->getCachedTilesRect();
	bool mapResized = cachedSize != model->getSingleTileSize();

	if(mapResized || dimensions.w != terrainChecksum.shape()[0] || dimensions.h != terrainChecksum.shape()[1])
	{
		boost::multi_array<TileChecksum, 2> newCache;
		newCache.resize(boost::extents[dimensions.w][dimensions.h]);
		terrainChecksum.resize(boost::extents[dimensions.w][dimensions.h]);
		terrainChecksum = newCache;
	}

	if(mapResized || dimensions.w != tilesUpToDate.shape()[0] || dimensions.h != tilesUpToDate.shape()[1])
	{
		boost::multi_array<bool, 2> newCache;
		newCache.resize(boost::extents[dimensions.w][dimensions.h]);
		tilesUpToDate.resize(boost::extents[dimensions.w][dimensions.h]);
		tilesUpToDate = newCache;
	}

	// Refresh whatever the renderer can resolve once instead of per tile
	mapRenderer->prepareFrame(*context);

	const int share = std::max(animationRedrawShareMinimum, (animatedTilesDirtyBefore + animationCatchUpFrames - 1) / animationCatchUpFrames);

	// within a burst the share may only grow - the dirty count falls as tiles are drawn
	animatedTileRedrawBudget = drainingAnimationBurst ? std::max(animatedTileRedrawBudget, share) : share;
	animatedTilesRedrawn = 0;
	animatedTilesDirty = 0;

	for(int y = dimensions.top(); y < dimensions.bottom(); ++y)
		for(int x = dimensions.left(); x < dimensions.right(); ++x)
			updateTile(context, {x, y, model->getLevel()});

	drawPendingLayers(context);

	if(cardMode)
		drawCards(context);

	prefetchAhead(context);

	if(layered)
		advanceFog();

	drainingAnimationBurst = animatedTilesDirty > animatedTilesRedrawn;
	animatedTilesDirtyBefore = animatedTilesDirty;

	cachedSize = model->getSingleTileSize();
	cachedLevel = model->getLevel();
	updatedTilesRect = dimensions;
	updatedThisFrame = true;
}

bool MapViewCache::isUpdatedThisFrame() const
{
	return updatedThisFrame
		&& updatedTilesRect == model->getCachedTilesRect()
		&& cachedSize == model->getSingleTileSize()
		&& cachedLevel == model->getLevel();
}

void MapViewCache::forEachCachedBand(const std::function<void(const Rect &, const Point &, const Point &)> & visit) const
{
	// 屏幕上平铺时的那片图块；缓存的环形排布按它装着的图块数（立牌透视时比屏幕上的多，见 MapViewModel::getCachedTilesRect）
	const Rect tilesRect = model->getTilesTotalRect();
	const Point slots = model->getCachedTilesRect().dimensions();
	const Point tileSize = model->getSingleTileSize();
	const Point cacheTileSize = model->getCacheTileSize();
	const int width = std::min(tilesRect.w, slots.x);
	const int height = std::min(tilesRect.h, slots.y);

	if(width <= 0 || height <= 0 || slots.x <= 0 || slots.y <= 0)
		return;

	// Screen position of the tile in the top left corner of the visible window, always within
	// one tile of the origin since the view may be scrolled by a fraction of a tile.
	const Point origin = model->getTargetTileArea(int3(tilesRect.x, tilesRect.y, model->getLevel())).topLeft();

	// Position of that same tile inside the cache, which stores tiles wrapped around
	// on both axes (tile x lives at slot x modulo the slot count).
	const int firstSlotX = ((tilesRect.x % slots.x) + slots.x) % slots.x;
	const int firstSlotY = ((tilesRect.y % slots.y) + slots.y) % slots.y;

	// Because of the wrapping the visible window is split into at most two bands per axis - so
	// at most four rectangles, each contiguous both in the cache and on screen.
	const int firstColumns = std::min(width, slots.x - firstSlotX);
	const int firstRows = std::min(height, slots.y - firstSlotY);
	const std::array<std::pair<int, int>, 2> columns = {{ // {first slot, slot count}
		{firstSlotX, firstColumns},
		{0, width - firstColumns}
	}};
	const std::array<std::pair<int, int>, 2> rows = {{
		{firstSlotY, firstRows},
		{0, height - firstRows}
	}};

	int offsetX = 0;
	for(const auto & column : columns)
	{
		int offsetY = 0;
		for(const auto & row : rows)
		{
			if(column.second > 0 && row.second > 0)
			{
				Rect cacheArea(
					column.first * cacheTileSize.x,
					row.first * cacheTileSize.y,
					column.second * cacheTileSize.x,
					row.second * cacheTileSize.y);

				Point targetPosition = origin + Point(offsetX * tileSize.x, offsetY * tileSize.y);
				Point targetSize(column.second * tileSize.x, row.second * tileSize.y);

				visit(cacheArea, targetPosition, targetSize);
			}
			offsetY += row.second;
		}
		offsetX += column.second;
	}
}

void MapViewCache::renderCachedTiles(Canvas & target)
{
	forEachCachedBand([&](const Rect & cacheArea, const Point & targetPosition, const Point & targetSize)
	{
		drawCachedArea(target, cacheArea, targetPosition, targetSize);
	});

	// 立牌透视（只在传送过渡的快照里走到这里）：地面是平铺的，物件整张盖上，前后略有错位，过渡时一闪而过
	if(layered && cardMode)
	{
		const Point size = model->getPixelsVisibleDimensions();
		target.drawLayerPremultiplied(*objectLayer, Point(0, 0), size);
		target.drawLayerPremultiplied(*swayLayer, Point(0, 0), size);
	}
}

void MapViewCache::prefetchAhead(const std::shared_ptr<IMapRendererContext> & context)
{
	static const bool disabled = std::getenv("VCMI_MAP_NO_PREFETCH") != nullptr; // 测试对照用
	if(disabled || !terrain)
		return;

	const auto now = std::chrono::steady_clock::now();
	const Point tile = model->getSingleTileSize();
	const Point center = model->getMapViewCenter();
	const float x = static_cast<float>(center.x) / static_cast<float>(std::max(1, tile.x));
	const float y = static_cast<float>(center.y) / static_cast<float>(std::max(1, tile.y));
	const int level = model->getLevel();

	PrefetchMotion & motion = prefetchMotion;
	if(motion.valid && motion.level == level)
	{
		const float seconds = std::chrono::duration<float>(now - motion.time).count();
		if(seconds > 0.0f && seconds < 0.5f)
		{
			// 镜头一帧帧挪，速度按约 0.2 秒的窗口平滑
			const float blend = std::min(1.0f, seconds / 0.2f);
			motion.velocityX += ((x - motion.x) / seconds - motion.velocityX) * blend;
			motion.velocityY += ((y - motion.y) / seconds - motion.velocityY) * blend;
		}
		else
		{
			motion.velocityX = 0.0f;
			motion.velocityY = 0.0f;
		}
	}
	else
	{
		motion.velocityX = 0.0f;
		motion.velocityY = 0.0f;
	}
	motion.valid = true;
	motion.level = level;
	motion.x = x;
	motion.y = y;
	motion.time = now;

	// 停着或慢慢挪时不预读：猜不出方向，读了多半白读
	if(std::hypot(motion.velocityX, motion.velocityY) < 1.0f || ENGINE->renderHandler().prefetchSaturated())
		return;

	// 往前看 0.6 秒，最多半屏
	const Rect visible = model->getCachedTilesRect();
	const Rect drawn(visible.x - 1, visible.y, visible.w + 2, visible.h + 2); // 同 drawCards 找物件的范围
	const int dx = std::clamp(static_cast<int>(std::lround(motion.velocityX * 0.6f)), -visible.w / 2, visible.w / 2);
	const int dy = std::clamp(static_cast<int>(std::lround(motion.velocityY * 0.6f)), -visible.h / 2, visible.h / 2);
	if(dx == 0 && dy == 0)
		return;

	const Rect ahead(drawn.x + dx, drawn.y + dy, drawn.w, drawn.h);
	const int outputScale = objectLayer ? objectLayer->getImageScalingFactor() : terrain->getScalingFactor();
	mapRenderer->prefetchObjects(*context, ahead, drawn, level, outputScale, objectDetail > 1, 16);
}

void MapViewCache::drawCards(const std::shared_ptr<IMapRendererContext> & context)
{
	for(Canvas * canvas : {objectLayer.get(), swayLayer.get(), windMaskLayer.get(), reliefLayer.get()})
		canvas->clear(ColorRGBA(0, 0, 0, 0));

	MapCardView view;
	view.parallax = model->getParallax();
	view.tileSize = static_cast<float>(model->getSingleTileSize().x);
	view.viewSize = model->getPixelsVisibleDimensions();
	// 缓存装着的图块再往左右、下各放一行：脚底在屏幕下沿外、身子伸进屏幕的物件也要找到
	const Rect cached = model->getCachedTilesRect();
	view.tiles = Rect(cached.x - 1, cached.y, cached.w + 2, cached.h + 2);
	view.level = model->getLevel();

	MapCardTargets targets;
	targets.objects = objectLayer.get();
	targets.sway = swayLayer.get();
	targets.windMask = windMaskLayer.get();
	targets.relief = reliefLayer.get();

	// 测试用：每 240 帧在日志里记一次平均每帧画了几件、CPU 花了多少（只是发出绘制命令的时间，不含 GPU）
	const auto started = std::chrono::steady_clock::now();
	const size_t count = mapRenderer->renderCards(*context, view, targets);
	cardStats.seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
	cardStats.cards += count;
	if(++cardStats.frames >= 240)
	{
		logGlobal->info("Map cards: %.1f objects, %.2f ms per frame", static_cast<double>(cardStats.cards) / cardStats.frames, cardStats.seconds * 1000.0 / cardStats.frames);
		cardStats = {};
	}
}

void MapViewCache::present(const std::shared_ptr<IMapRendererContext> & context, const Rect & targetArea)
{
	ensureCanvases();

	// The cache is handed over rather than copied here: reading this render target in the middle
	// of a frame makes a tiling GPU resolve it right then, which on some Android drivers stalls
	// every process on the device. Drawn while the frame is composed, the same read is free.
	const int scaling = ENGINE->screenHandler().getScalingFactor();
	std::vector<PresentedRegion> regions;

	forEachCachedBand([&](const Rect & cacheArea, const Point & targetPosition, const Point & targetSize)
	{
		// The cache canvas holds its pixels at the scaling factor, so the region inside its
		// texture is not the logical rectangle. Letting the canvas work it out keeps this
		// identical to what the blit into a layer would have read.
		const Canvas band(*terrain, cacheArea);

		regions.push_back({band.getRenderArea(), Rect(targetArea.topLeft() + targetPosition * scaling, targetSize * scaling)});
	});

	if(layered)
	{
		// 着色器要知道缓存的环形排布：槽位数，以及可见窗口左上角图块是哪个、放在哪个槽位
		const Rect tilesRect = model->getCachedTilesRect();
		const Point slots = tilesRect.dimensions();

		MapLayerSet layers;
		layers.objects = objectLayer.get();
		layers.sway = swayLayer.get();
		layers.overlay = overlayLayer.get();
		layers.waterMask = waterMaskLayer.get();
		layers.windMask = windMaskLayer.get();
		layers.relief = reliefLayer.get();
		layers.splat = splatLayer.get();
		layers.slots = slots;
		layers.worldOrigin = tilesRect.topLeft();
		layers.slotOrigin = Point(((tilesRect.x % slots.x) + slots.x) % slots.x, ((tilesRect.y % slots.y) + slots.y) % slots.y);
		layers.tileSize = model->getSingleTileSize().x;
		layers.viewArea = targetArea;
		layers.decorations = updateDecorationLayer(context);

		// 屏幕上的地图坐标：worldOrigin 那一格按平铺落在哪、一格多少像素（立牌透视时那一格在屏幕外，不能再从第一块区域推算）
		const Point tile = model->getSingleTileSize();
		const Point viewTopLeft = model->getMapViewCenter() - model->getPixelsVisibleDimensions() / 2; // 地图视图左上角的世界像素
		MapProjection & projection = layers.projection;
		projection.parallax = model->getParallax();
		projection.originX = static_cast<float>(targetArea.x + (tilesRect.x * tile.x - viewTopLeft.x) * scaling);
		projection.originY = static_cast<float>(targetArea.y + (tilesRect.y * tile.y - viewTopLeft.y) * scaling);
		projection.tilePixels = static_cast<float>(tile.x * scaling);
		projection.cards = cardMode;
		projection.objectOriginX = static_cast<float>(viewTopLeft.x) / static_cast<float>(tile.x) - static_cast<float>(tilesRect.x);
		projection.objectOriginY = static_cast<float>(viewTopLeft.y) / static_cast<float>(tile.y) - static_cast<float>(tilesRect.y);
		projection.objectTilesX = static_cast<float>(model->getPixelsVisibleDimensions().x) / static_cast<float>(tile.x);
		projection.objectTilesY = static_cast<float>(model->getPixelsVisibleDimensions().y) / static_cast<float>(tile.y);

		ENGINE->screenHandler().presentMapLayers(*terrain, layers, regions);
	}
	else
	{
		ENGINE->screenHandler().presentFromCanvas(GpuRenderLayer::MAP, *terrain, regions);
	}

	// the whole window was handed over, so nothing is waiting to be drawn from the cache
	std::fill_n(tilesUpToDate.data(), tilesUpToDate.num_elements(), true);

	cachedPosition = model->getMapViewCenter();
	overlayWasVisible = false;
	updatedThisFrame = false;
}

bool MapViewCache::needsOwnLayer(const std::shared_ptr<IMapRendererContext> & context) const
{
	// 察看世界的标记在分层时另画一张标记层、合成完地图后盖上（见 decorationLayer），地图照常交给合成器，迷雾才是水墨云；
	// 不分层时没有合成器，仍和原版一样画进自己的图层
	return (context->showImageOverlay() && !layered) || context->showTextOverlay() || !vstd::isAlmostZero(context->viewTransitionProgress());
}

void MapViewCache::drawImageOverlay(const std::shared_ptr<IMapRendererContext> & context, Canvas & target)
{
	// 立牌透视时屏幕上露出的地面比平铺时多，标记按透视摆到格子上
	Rect dimensions = model->getCachedTilesRect();

	for(int y = dimensions.top(); y < dimensions.bottom(); ++y)
	{
		for(int x = dimensions.left(); x < dimensions.right(); ++x)
		{
			int3 tile(x, y, model->getLevel());
			auto overlay = getOverlayImageForTile(context, tile);

			if(overlay)
			{
				Rect targetRect = model->getProjectedTileArea(tile);
				Point position = targetRect.center() - overlay->dimensions() / 2;
				target.draw(overlay, position);
			}
		}
	}
}

const Canvas * MapViewCache::updateDecorationLayer(const std::shared_ptr<IMapRendererContext> & context)
{
	if(!context->showImageOverlay())
	{
		decorationLayer.reset();
		return nullptr;
	}

	// 与地图视图同大；窗口大小、缩放倍数变了就重建
	const Point size = model->getPixelsVisibleDimensions();
	if(!decorationLayer || decorationLayer->getRenderArea().dimensions() != size * decorationLayer->getScalingFactor())
		decorationLayer = createCanvas(size);

	// 图标按普通 alpha 混合画进透明底，结果正好是预乘 alpha（屏幕处理器按预乘贴上）。每帧整张重画，所以要整张清
	decorationLayer->clear(ColorRGBA(0, 0, 0, 0));
	drawImageOverlay(context, *decorationLayer);

	return decorationLayer.get();
}

void MapViewCache::render(const std::shared_ptr<IMapRendererContext> & context, Canvas & target, bool fullRedraw)
{
	ensureCanvases();

	// 这条路径不经合成器，没有云：若这一帧的缓存是按云雾模式填的（例如 tick 之后才打开世界视图），覆盖层里没有迷雾，
	// 先按原版迷雾重填一遍，免得完全盖住的图块露出空地面
	if(cloudFogActive)
		update(context);

	bool mapMoved = (cachedPosition != model->getMapViewCenter());
	bool textOverlayVisible = context->showTextOverlay();
	bool overlayVisible = context->showImageOverlay() || textOverlayVisible;
	bool overlayVisibilityChanged = overlayVisible != overlayWasVisible;
	// redraw text overlay backgrounds; track dirty overlay tiles if this becomes expensive.
	bool lazyUpdate = !textOverlayVisible && !overlayVisibilityChanged && !mapMoved && !fullRedraw && vstd::isAlmostZero(context->viewTransitionProgress());

	Rect dimensions = model->getTilesTotalRect();

	if(lazyUpdate)
	{
		// Only the handful of tiles that actually changed need repainting
		for(int y = dimensions.top(); y < dimensions.bottom(); ++y)
		{
			for(int x = dimensions.left(); x < dimensions.right(); ++x)
			{
				int cacheX = (terrainChecksum.shape()[0] + x) % terrainChecksum.shape()[0];
				int cacheY = (terrainChecksum.shape()[1] + y) % terrainChecksum.shape()[1];
				int3 tile(x, y, model->getLevel());

				if(tilesUpToDate[cacheX][cacheY])
					continue;

				Rect targetRect = model->getTargetTileArea(tile);
				drawCachedArea(target, model->getCacheTileArea(tile), targetRect.topLeft(), targetRect.dimensions());

				if (!fullRedraw)
					tilesUpToDate[cacheX][cacheY] = true;
			}
		}
	}
	else
	{
		// Every tile has to be repainted - copy the whole cached window at once
		// instead of issuing one blit per tile.
		renderCachedTiles(target);

		if (!fullRedraw)
			std::fill_n(tilesUpToDate.data(), tilesUpToDate.num_elements(), true);
	}

	if(context->showImageOverlay())
		drawImageOverlay(context, target);

	if(textOverlayVisible)
	{
		const auto & font = ENGINE->renderHandler().loadFont(FONT_TINY);

		for(int y = dimensions.top(); y < dimensions.bottom(); ++y)
		{
			for(int x = dimensions.left(); x < dimensions.right(); ++x)
			{
				int3 tile(x, y, model->getLevel());
				auto overlay = context->overlayText(tile);

				if(!overlay.text.empty())
				{
					Rect targetRect = model->getTargetTileArea(tile);
					Point position = targetRect.center();
					if (x % 2 == 0)
						position.y += targetRect.h / 4;
					else
						position.y -= targetRect.h / 4;

					Point dimensions(font->getStringWidth(overlay.text), font->getLineHeight());
					Rect textRect = Rect(position - dimensions / 2, dimensions).resize(2);

					target.drawColor(textRect, overlay.color);
					target.drawBorder(textRect, Colors::BRIGHT_YELLOW);
					target.drawText(position, EFonts::FONT_TINY, Colors::BLACK, ETextAlignment::CENTER, overlay.text);
				}
			}
		}
	}

	if(!vstd::isAlmostZero(context->viewTransitionProgress()))
		target.drawTransparent(*terrainTransition, Point(0, 0), 1.0 - context->viewTransitionProgress());

	cachedPosition = model->getMapViewCenter();
	overlayWasVisible = overlayVisible;
	updatedThisFrame = false;
}

void MapViewCache::exportMapLevel(const std::shared_ptr<IMapRendererContext> & context, int level, const boost::filesystem::path & path)
{
	const int3 mapSize = context->getMapSize();
	const Point tileSize = MapViewModel::getNativeTileSize();

	// rendered and written a few rows of tiles at a time, the whole map is too big for memory
	constexpr int stripHeight = 8;

	PngStripWriter writer(path, mapSize.x * tileSize.x, mapSize.y * tileSize.y);
	std::vector<uint8_t> pixels;

	mapRenderer->prepareFrame(*context);

	for(int stripY = 0; stripY < mapSize.y; stripY += stripHeight)
	{
		const int rows = std::min(stripHeight, mapSize.y - stripY);

		// ignores the screen scaling, which would multiply the size of an already huge image
		CanvasImage image(Point(mapSize.x, rows) * tileSize, CanvasScalingPolicy::IGNORE);
		Canvas target = image.getCanvas();

		for(int y = 0; y < rows; ++y)
		{
			for(int x = 0; x < mapSize.x; ++x)
			{
				Canvas tile(target, Rect(Point(x, y) * tileSize, tileSize));
				mapRenderer->renderTile(*context, tile, int3(x, stripY + y, level), false);
			}
		}

		if(context->filterGrayscale())
			target.applyGrayscale();

		image.readPixelsRGBA(pixels);
		writer.writeRows(pixels.data(), rows * tileSize.y);
	}
	writer.finish();
}

void MapViewCache::createTransitionSnapshot(const std::shared_ptr<IMapRendererContext> & context)
{
	// 快照画进普通画布、过渡时淡出，没有合成器画云，所以这一次覆盖层画原版迷雾
	forceOriginalFog = true;
	update(context);
	render(context, *terrainTransition, true);
	forceOriginalFog = false;
}
