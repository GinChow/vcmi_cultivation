/*
 * Canvas.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "Canvas.h"
#include "BattleLight.h"
#include "GpuResources.h"

#include "GameEngine.h"
#include "../media/IVideoPlayer.h"
#include "render/IRenderHandler.h"
#include "IScreenHandler.h"
#include "SDL_Extensions.h"
#include "render/Colors.h"
#include "render/CBitmapHandler.h"
#include "IImage.h"
#include "render/Graphics.h"
#include "render/IFont.h"

#include "CMT.h"
#include "render/SDLImage.h"
#include "render/TextTextureCache.h"

#include "../../lib/filesystem/Filesystem.h"

#include <SDL3/SDL_surface.h>
#include <tbb/parallel_for.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_render.h>

/// Reports a problem in the GPU render path once per distinct message, so that a failure
/// happening every frame cannot flood the log. All draw calls run on the main thread under
/// the interface mutex, so this needs no locking of its own.
static void logGpuIssueOnce(const std::string & message)
{
	static std::set<std::string> reported;

	if(reported.insert(message).second)
		logGlobal->error("GPU render path: %s", message);
}

Canvas::Canvas(SDL_Surface * surface, CanvasScalingPolicy scalingPolicy):
	scalingPolicy(scalingPolicy),
	surface(surface),
	renderArea(0,0, surface->w, surface->h)
{
	surface->refcount++;
}

Canvas::Canvas(const Canvas & other):
	scalingPolicy(other.scalingPolicy),
	surface(other.surface),
	renderTarget(other.renderTarget),
	detail(other.detail),
	renderArea(other.renderArea)
{
	if(surface)
		surface->refcount++;
}

Canvas::Canvas(Canvas && other):
	scalingPolicy(other.scalingPolicy),
	surface(other.surface),
	renderTarget(other.renderTarget),
	ownsRenderTarget(other.ownsRenderTarget),
	renderTargetGeneration(other.renderTargetGeneration),
	detail(other.detail),
	renderArea(other.renderArea)
{
	// ownership of a render target moves; the source must not destroy it any more
	other.ownsRenderTarget = false;

	if(surface)
		surface->refcount++;
}

Canvas::Canvas(const Canvas & other, const Rect & newClipRect):
	Canvas(other)
{
	Rect scaledClipRect( transformPos(newClipRect.topLeft()), transformPos(newClipRect.dimensions()));
	renderArea = other.renderArea.intersect(scaledClipRect + other.renderArea.topLeft());
}

Canvas::Canvas(const Point & size, CanvasScalingPolicy scalingPolicy):
	Canvas(size, scalingPolicy, 1)
{
}

Canvas::Canvas(const Point & size, CanvasScalingPolicy scalingPolicy, int detail):
	scalingPolicy(scalingPolicy),
	surface(nullptr),
	detail(detail),
	renderArea(Point(0,0), size * getScalingFactor())
{
	surface = CSDL_Ext::newSurface(size * getScalingFactor());
	CSDL_Ext::fillSurface(surface, CSDL_Ext::toSDL(Colors::TRANSPARENCY) );
	SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_NONE);
}
int Canvas::getScalingFactor() const
{
	if (scalingPolicy == CanvasScalingPolicy::IGNORE)
		return 1;
	return ENGINE->screenHandler().getScalingFactor() * detail;
}

Point Canvas::transformPos(const Point & input)
{
	return renderArea.topLeft() + input * getScalingFactor();
}

Point Canvas::transformSize(const Point & input)
{
	return input * getScalingFactor();
}

Canvas::Canvas(SDL_Texture * renderTarget, const Point & size, CanvasScalingPolicy scalingPolicy, bool ownsRenderTarget, int detail):
	scalingPolicy(scalingPolicy),
	surface(nullptr),
	renderTarget(renderTarget),
	ownsRenderTarget(ownsRenderTarget),
	renderTargetGeneration(GpuResources::get().generation()),
	detail(detail),
	renderArea(Point(0, 0), size * getScalingFactor())
{
}

Canvas Canvas::createFromSurface(SDL_Surface * surface, CanvasScalingPolicy scalingPolicy)
{
	return Canvas(surface, scalingPolicy);
}

Canvas Canvas::createFromRenderTarget(SDL_Texture * renderTarget, const Point & size, CanvasScalingPolicy scalingPolicy)
{
	return Canvas(renderTarget, size, scalingPolicy);
}

Canvas Canvas::createOwningRenderTarget(SDL_Texture * renderTarget, const Point & size, CanvasScalingPolicy scalingPolicy, int detail)
{
	return Canvas(renderTarget, size, scalingPolicy, true, detail);
}

/// Uploads one region of a surface into the shared texture, which then holds it at its origin.
/// Returns nullptr when the surface is not in the format our canvases use.
static SDL_Texture * uploadSurfaceRegion(SDL_Surface * surface, const Rect & area)
{
	if(surface->format != SDL_PIXELFORMAT_ARGB8888 || area.w <= 0 || area.h <= 0)
		return nullptr;

	SDL_Texture * texture = GpuResources::get().acquireUploadTexture(area.dimensions());

	if(!texture)
		return nullptr;

	static constexpr int bytesPerPixel = 4;
	const SDL_Rect destination{0, 0, area.w, area.h};
	const auto * pixels = static_cast<const uint8_t *>(surface->pixels) + static_cast<size_t>(area.y) * surface->pitch + static_cast<size_t>(area.x) * bytesPerPixel;

	if(!SDL_UpdateTexture(texture, &destination, pixels, surface->pitch))
		return nullptr;

	return texture;
}

void Canvas::bindRenderTarget() const
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	// switching targets flushes the batch, so only do it when it actually changes
	if(SDL_GetRenderTarget(renderer) != renderTarget)
		if(!SDL_SetRenderTarget(renderer, renderTarget))
			logGpuIssueOnce(std::string("SDL_SetRenderTarget failed: ") + SDL_GetError());
}

void Canvas::copyFromCanvas(const Canvas & image, const Rect & targetArea, uint32_t blendMode, uint8_t alpha, bool linear)
{
	const SDL_ScaleMode scaleMode = linear ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
	SDL_Renderer * renderer = GpuResources::get().renderer();

	bindRenderTarget();

	SDL_FRect source = CSDL_Ext::toSDLFloat(image.renderArea);
	SDL_FRect target = CSDL_Ext::toSDLFloat(targetArea);

	// A surface-backed source has no texture of its own - upload it once for this copy, so
	// windows composing into plain surfaces can be drawn onto a GPU target at all.
	if(!image.renderTarget)
	{
		SDL_Texture * shared = uploadSurfaceRegion(image.surface, image.renderArea);

		// an unexpected surface format still has to go through a conversion of its own
		SDL_Texture * uploaded = shared ? shared : SDL_CreateTextureFromSurface(renderer, image.surface);

		if(!uploaded)
		{
			logGpuIssueOnce(std::string("failed to upload a surface-backed canvas: ") + SDL_GetError());
			return;
		}

		// the shared texture received only the requested region, placed at its origin
		if(shared)
			source = CSDL_Ext::toSDLFloat(Rect(Point(0, 0), image.renderArea.dimensions()));

		SDL_SetTextureBlendMode(uploaded, static_cast<SDL_BlendMode>(blendMode));
		SDL_SetTextureAlphaMod(uploaded, alpha);
		// 套着仿射变换时（2.5D 战场），还没有贴图的图从这里走，落点同样要变换
		const auto & transform = GpuResources::get().getImageTransform();
		SDL_SetTextureScaleMode(uploaded, transform ? SDL_SCALEMODE_LINEAR : scaleMode);
		const uint8_t tint = transform && transform->silhouette ? 0 : 255;
		SDL_SetTextureColorMod(uploaded, tint, tint, tint);

		GpuResources::get().renderTexture(uploaded, source, target, false, false);
		SDL_SetTextureColorMod(uploaded, 255, 255, 255);

		if(!shared)
			SDL_DestroyTexture(uploaded);

		return;
	}

	SDL_SetTextureBlendMode(image.renderTarget, static_cast<SDL_BlendMode>(blendMode));
	SDL_SetTextureAlphaMod(image.renderTarget, alpha);
	// matches SDL_BlitSurfaceScaled on the surface path; see the note in SDLImageShared
	SDL_SetTextureScaleMode(image.renderTarget, scaleMode);

	if(!SDL_RenderTexture(renderer, image.renderTarget, &source, &target))
		logGpuIssueOnce(std::string("SDL_RenderTexture failed: ") + SDL_GetError());

	SDL_SetTextureAlphaMod(image.renderTarget, SDL_ALPHA_OPAQUE);
}

void Canvas::applyTransparency(bool on)
{
	if (on)
		SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_BLEND);
	else
		SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_NONE);
}

void Canvas::applyGrayscale()
{
	if(renderTarget)
		return; // no GPU equivalent; only the puzzle map needs this and it stays software

	CSDL_Ext::convertToGrayscale(surface, renderArea);
}

Canvas::~Canvas()
{
	if(surface)
		SDL_DestroySurface(surface);

	// owners are released on whichever thread drops them, and a texture may only be
	// destroyed on the rendering thread
	if(ownsRenderTarget && renderTarget && renderTargetGeneration == GpuResources::get().generation())
		GpuResources::get().destroyTextureDeferred(renderTarget);
}

void Canvas::drawViaScratchSurface(const Point & pos, const Point & size, const std::function<void(SDL_Surface *)> & render)
{
	if(size.x <= 0 || size.y <= 0)
		return;

	Canvas scratch(size, scalingPolicy, detail);
	render(scratch.surface);

	// copyFromCanvas uploads a surface-backed source for us
	copyFromCanvas(scratch, Rect(transformPos(pos), scratch.renderArea.dimensions()), SDL_BLENDMODE_BLEND, SDL_ALPHA_OPAQUE);
}

void Canvas::draw(IVideoInstance & video, const Point & pos)
{
	if(renderTarget)
	{
		bindRenderTarget();

		// only a video opened while the GPU path was active decodes into a texture
		if(!video.renderFrame(transformPos(pos)))
			drawViaScratchSurface(pos, video.size(), [&video](SDL_Surface * target){ video.show(Point(0, 0), target); });
		return;
	}

	video.show(pos, surface);
}

void Canvas::draw(const IImage& image, const Point & pos)
{
	if(renderTarget)
	{
		bindRenderTarget();

		// an image that is still upscaling, or that the driver refused, has no texture yet
		if(!image.drawTexture(GpuResources::get().renderer(), transformPos(pos), nullptr, getScalingFactor()))
			drawViaScratchSurface(pos, image.dimensions(), [&](SDL_Surface * target){ image.draw(target, Point(0, 0), nullptr, getScalingFactor()); });
		return;
	}

	image.draw(surface, transformPos(pos), nullptr, getScalingFactor());
}

void Canvas::draw(const std::shared_ptr<IImage>& image, const Point & pos)
{
	assert(image);
	if (!image)
		return;

	if(renderTarget)
	{
		bindRenderTarget();
		if(!image->drawTexture(GpuResources::get().renderer(), transformPos(pos), nullptr, getScalingFactor()))
			drawViaScratchSurface(pos, image->dimensions(), [&](SDL_Surface * target){ image->draw(target, Point(0, 0), nullptr, getScalingFactor()); });
		return;
	}

	image->draw(surface, transformPos(pos), nullptr, getScalingFactor());
}

void Canvas::draw(const std::shared_ptr<IImage>& image, const Point & pos, const Rect & sourceRect)
{
	Rect realSourceRect = sourceRect * getScalingFactor();
	assert(image);
	if (!image)
		return;

	if(renderTarget)
	{
		bindRenderTarget();
		if(!image->drawTexture(GpuResources::get().renderer(), transformPos(pos), &realSourceRect, getScalingFactor()))
			drawViaScratchSurface(pos, sourceRect.dimensions(), [&](SDL_Surface * target){ image->draw(target, Point(0, 0), &realSourceRect, getScalingFactor()); });
		return;
	}

	image->draw(surface, transformPos(pos), &realSourceRect, getScalingFactor());
}

void Canvas::draw(const Canvas & image, const Point & pos)
{
	if(renderTarget)
	{
		copyFromCanvas(image, Rect(transformPos(pos), image.renderArea.dimensions()), SDL_BLENDMODE_NONE, SDL_ALPHA_OPAQUE);
		return;
	}

	CSDL_Ext::blitSurface(image.surface, image.renderArea, surface, transformPos(pos));
}

void Canvas::drawTransparent(const Canvas & image, const Point & pos, double transparency)
{
	if(renderTarget)
	{
		copyFromCanvas(image, Rect(transformPos(pos), image.renderArea.dimensions()), SDL_BLENDMODE_BLEND, 255 * transparency);
		return;
	}

	SDL_BlendMode oldMode;

	SDL_GetSurfaceBlendMode(image.surface, &oldMode);
	SDL_SetSurfaceBlendMode(image.surface, SDL_BLENDMODE_BLEND);
	SDL_SetSurfaceAlphaMod(image.surface, 255 * transparency);
	CSDL_Ext::blitSurface(image.surface, image.renderArea, surface, transformPos(pos));
	SDL_SetSurfaceAlphaMod(image.surface, 255);
	SDL_SetSurfaceBlendMode(image.surface, oldMode);
}

void Canvas::drawOverMapHole(const Canvas & image, const Point & pos, uint8_t alpha)
{
	if(renderTarget)
	{
		// 预乘公式 dst = src + dst·(1 − srcA)，透明度调制只乘 alpha 不乘颜色：洞里 dst 为 0，结果是 (rgb, a·alpha)
		copyFromCanvas(image, Rect(transformPos(pos), image.renderArea.dimensions()), SDL_BLENDMODE_BLEND_PREMULTIPLIED, alpha);
		return;
	}

	drawTransparent(image, pos, alpha / 255.0);
}

void Canvas::drawScaled(const Canvas & image, const Point & pos, const Point & targetSize, bool smooth)
{
	// SDL_BlitSurfaceScaled is a software scaler - expensive on large areas.
	Rect targetArea(transformPos(pos), transformSize(targetSize));

	if(renderTarget)
	{
		copyFromCanvas(image, targetArea, SDL_BLENDMODE_NONE, SDL_ALPHA_OPAQUE, smooth);
		return;
	}

	SDL_Rect targetRect = CSDL_Ext::toSDL(targetArea);
	SDL_BlitSurfaceScaled(image.surface, nullptr, surface, &targetRect, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
}

void Canvas::drawScaledBatch(const Canvas & image, const std::vector<std::pair<Rect, Rect>> & regions)
{
	if(regions.empty())
		return;

	// 软件表面没有批量绘制，逐块拷
	if(!renderTarget || !image.renderTarget)
	{
		for(const auto & [from, to] : regions)
			drawScaled(Canvas(image, from), to.topLeft(), to.dimensions());
		return;
	}

	SDL_Renderer * renderer = GpuResources::get().renderer();
	bindRenderTarget();

	float textureWidth = 0;
	float textureHeight = 0;
	SDL_GetTextureSize(image.renderTarget, &textureWidth, &textureHeight);

	std::vector<SDL_Vertex> vertices;
	std::vector<int> indices;
	vertices.reserve(regions.size() * 4);
	indices.reserve(regions.size() * 6);

	const SDL_FColor white = {1.0f, 1.0f, 1.0f, 1.0f};
	for(const auto & [from, to] : regions)
	{
		// 与 copyFromCanvas 相同的像素换算：源区域按 image 的缩放倍数，目标区域按本画布的
		const Rect source = from * image.getScalingFactor() + image.renderArea.topLeft();
		const Rect target(transformPos(to.topLeft()), transformSize(to.dimensions()));

		const float x0 = static_cast<float>(target.x);
		const float y0 = static_cast<float>(target.y);
		const float x1 = static_cast<float>(target.x + target.w);
		const float y1 = static_cast<float>(target.y + target.h);
		const float u0 = static_cast<float>(source.x) / textureWidth;
		const float v0 = static_cast<float>(source.y) / textureHeight;
		const float u1 = static_cast<float>(source.x + source.w) / textureWidth;
		const float v1 = static_cast<float>(source.y + source.h) / textureHeight;

		const int base = static_cast<int>(vertices.size());
		vertices.push_back({{x0, y0}, white, {u0, v0}});
		vertices.push_back({{x1, y0}, white, {u1, v0}});
		vertices.push_back({{x1, y1}, white, {u1, v1}});
		vertices.push_back({{x0, y1}, white, {u0, v1}});
		for(int offset : {0, 1, 2, 0, 2, 3})
			indices.push_back(base + offset);
	}

	// 与 drawScaled 相同：覆盖写入，最近邻缩放
	SDL_SetTextureBlendMode(image.renderTarget, SDL_BLENDMODE_NONE);
	SDL_SetTextureScaleMode(image.renderTarget, SDL_SCALEMODE_NEAREST);

	if(!SDL_RenderGeometry(renderer, image.renderTarget, vertices.data(), static_cast<int>(vertices.size()), indices.data(), static_cast<int>(indices.size())))
		logGpuIssueOnce(std::string("SDL_RenderGeometry failed for a batched canvas copy: ") + SDL_GetError());
}

void Canvas::drawLayerPremultiplied(const Canvas & image, const Point & pos, const Point & targetSize)
{
	Rect targetArea(transformPos(pos), transformSize(targetSize));

	if(renderTarget)
	{
		copyFromCanvas(image, targetArea, SDL_BLENDMODE_BLEND_PREMULTIPLIED, SDL_ALPHA_OPAQUE);
		return;
	}

	// 软件表面上不会有预乘图层（大地图分层只在 GPU 路径启用），这里按普通 alpha 混合，只为接口完整
	SDL_BlendMode oldMode;
	SDL_GetSurfaceBlendMode(image.surface, &oldMode);
	SDL_SetSurfaceBlendMode(image.surface, SDL_BLENDMODE_BLEND);
	SDL_Rect sourceRect = CSDL_Ext::toSDL(image.renderArea);
	SDL_Rect targetRect = CSDL_Ext::toSDL(targetArea);
	SDL_BlitSurfaceScaled(image.surface, &sourceRect, surface, &targetRect, SDL_SCALEMODE_NEAREST);
	SDL_SetSurfaceBlendMode(image.surface, oldMode);
}

void Canvas::drawMapMask(const std::shared_ptr<IImage> & image, const Point & pos, const Rect & sourceRect, MapMaskBlend blend)
{
	// 混合方式由图片自己在绘制时设到纹理上，所以这里只登记覆盖方式，画完立刻撤销
	if(renderTarget)
	{
		switch(blend)
		{
			case MapMaskBlend::SWAY_PARAMETERS:
				GpuResources::get().setImageBlendOverride(ImageBlendOverride::MASK_SWAY_PARAMETERS);
				break;
			case MapMaskBlend::OCCLUDER:
				GpuResources::get().setImageBlendOverride(ImageBlendOverride::MASK_OCCLUDER);
				break;
			case MapMaskBlend::CUTOUT:
				GpuResources::get().setImageBlendOverride(ImageBlendOverride::MASK_CUTOUT);
				break;
			case MapMaskBlend::SPECIAL_GROUND:
				GpuResources::get().setImageBlendOverride(ImageBlendOverride::MASK_SPECIAL_GROUND);
				break;
		}
	}

	draw(image, pos, sourceRect);

	GpuResources::get().setImageBlendOverride(ImageBlendOverride::NONE);
}

/// drawMesh 留着的贴图，键是（图、是否剪影、是否要高清图集）。画图在渲染线程上，战场离场释放可能在别的线程上，读写都要锁
struct MeshTexture
{
	SDL_Texture * texture = nullptr;
	uint32_t generation = 0;
};
static std::map<std::tuple<ImagePath, bool, bool>, MeshTexture> meshTextures;
/// 解好码、还没上传的图（prepareMeshTextures），上传后就删
static std::map<ImagePath, SDL_Surface *> decodedMeshImages;
static std::mutex meshTexturesMutex;

/// 读一张图并把颜色乘好透明度，读不到返回空
static SDL_Surface * loadPremultiplied(const ImagePath & source, bool silhouette)
{
	SDL_Surface * raw = BitmapHandler::loadBitmap(source);
	SDL_Surface * premultiplied = raw ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_ARGB8888) : nullptr;
	SDL_DestroySurface(raw);
	if(premultiplied && silhouette)
	{
		for(int y = 0; y < premultiplied->h; ++y)
		{
			auto * row = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(premultiplied->pixels) + static_cast<size_t>(y) * premultiplied->pitch);
			for(int x = 0; x < premultiplied->w; ++x)
				row[x] |= 0x00FFFFFFu;
		}
	}
	if(premultiplied && !SDL_PremultiplySurfaceAlpha(premultiplied, false))
	{
		SDL_DestroySurface(premultiplied);
		return nullptr;
	}
	return premultiplied;
}

/// drawMesh 用的贴图：颜色先乘好透明度（平滑取样时轮廓不带黑边），按路径各留一份。调用前要先锁 meshTexturesMutex。
/// silhouette 为真时是同一张图的白色剪影，颜色全由顶点给（起伏层用）。
/// detailed：画到比界面倍数更细的画布上（大地图放大时的物件层），模组在 Sprites6x 的同一路径下有高清图集就用它：
/// 排布和原图集一样、只是整张放大，顶点的贴图坐标是 0~1，不用改；没有就照旧用原图集
static SDL_Texture * meshTexture(const ImagePath & path, bool silhouette, bool detailed)
{
	MeshTexture & entry = meshTextures[{path, silhouette, detailed}];
	if(entry.generation == GpuResources::get().generation())
		return entry.texture;

	// 渲染器重建过，旧纹理已随它一起销毁
	entry.generation = GpuResources::get().generation();
	entry.texture = nullptr;

	ImagePath source = path;
	if(detailed)
	{
		static const std::string commonFolder = "SPRITES/";
		const std::string name = path.getName();
		const ImagePath fine = boost::starts_with(name, commonFolder) ? ImagePath::builtin("SPRITES6X/" + name.substr(commonFolder.size())) : ImagePath();
		if(fine.empty() || !CResourceHandler::get()->existsResource(fine))
		{
			entry.texture = meshTexture(path, silhouette, false);
			return entry.texture;
		}
		source = fine;
	}

	SDL_Surface * premultiplied = nullptr;
	const auto decoded = silhouette ? decodedMeshImages.end() : decodedMeshImages.find(source);
	if(decoded != decodedMeshImages.end())
	{
		premultiplied = decoded->second;
		decodedMeshImages.erase(decoded);
	}
	else
		premultiplied = loadPremultiplied(source, silhouette);

	if(premultiplied)
		entry.texture = SDL_CreateTextureFromSurface(GpuResources::get().renderer(), premultiplied);
	if(entry.texture)
		SDL_SetTextureScaleMode(entry.texture, SDL_SCALEMODE_LINEAR);
	else
		logGpuIssueOnce("cannot load mesh texture " + source.getOriginalName());

	SDL_DestroySurface(premultiplied);
	return entry.texture;
}

void Canvas::prepareMeshTextures(const std::set<ImagePath> & textures)
{
	std::vector<ImagePath> pending;
	{
		std::lock_guard lock(meshTexturesMutex);
		for(const auto & path : textures)
		{
			const auto found = meshTextures.find({path, false, false});
			const bool uploaded = found != meshTextures.end() && found->second.texture && found->second.generation == GpuResources::get().generation();
			if(!uploaded && !decodedMeshImages.count(path))
				pending.push_back(path);
		}
	}

	// 解码时不占锁，画图的线程照常画
	std::vector<SDL_Surface *> decoded(pending.size(), nullptr);
	tbb::parallel_for(size_t(0), pending.size(), [&](size_t i)
	{
		decoded[i] = loadPremultiplied(pending[i], false);
	});

	std::lock_guard lock(meshTexturesMutex);
	for(size_t i = 0; i < pending.size(); ++i)
		if(decoded[i] && !decodedMeshImages.emplace(pending[i], decoded[i]).second)
			SDL_DestroySurface(decoded[i]);
}

/// 起伏图 R 通道里修仙建筑的记号，与合成着色器 vividMark、地形模组 export_mod.py 的 VIVID_MARK 一致
static constexpr float reliefBuildingMark = 10.0f / 255.0f;

bool Canvas::canDrawMesh() const
{
	return renderTarget != nullptr;
}

void Canvas::releaseMeshTextures(const std::string & folder, const std::set<ImagePath> & keep)
{
	const std::string prefix = boost::to_upper_copy(folder);
	std::set<SDL_Texture *> released; // 没有高清图集时两个键指着同一张贴图，只能放一次

	std::lock_guard lock(meshTexturesMutex);
	std::erase_if(decodedMeshImages, [&prefix, &keep](const auto & item)
	{
		if(!boost::starts_with(item.first.getName(), prefix) || keep.count(item.first))
			return false;
		SDL_DestroySurface(item.second);
		return true;
	});
	std::erase_if(meshTextures, [&prefix, &released, &keep](const auto & item)
	{
		if(!boost::starts_with(std::get<0>(item.first).getName(), prefix) || keep.count(std::get<0>(item.first)))
			return false;
		// 渲染器重建过的，贴图已随旧渲染器销毁，只删记录
		if(item.second.texture && item.second.generation == GpuResources::get().generation())
			released.insert(item.second.texture);
		return true;
	});

	for(SDL_Texture * texture : released)
		GpuResources::get().destroyTextureDeferred(texture);
}

void Canvas::drawMesh(const ImagePath & texture, CanvasMeshBlend blend, const std::vector<CanvasMeshVertex> & vertices, const std::vector<int> & indices, const Point & offset, uint8_t alpha)
{
	if(!renderTarget || vertices.empty() || indices.empty())
		return;

	SDL_Texture * source = nullptr;
	{
		std::lock_guard lock(meshTexturesMutex);
		source = meshTexture(texture, blend == CanvasMeshBlend::RELIEF, detail > 1);
	}
	if(!source)
		return;

	SDL_Renderer * renderer = GpuResources::get().renderer();
	bindRenderTarget();

	const float scale = static_cast<float>(getScalingFactor());
	const float originX = static_cast<float>(renderArea.x) + static_cast<float>(offset.x) * scale;
	const float originY = static_cast<float>(renderArea.y) + static_cast<float>(offset.y) * scale;
	const float opacity = static_cast<float>(alpha) / 255.0f;

	std::vector<SDL_Vertex> converted;
	converted.reserve(vertices.size());
	for(const CanvasMeshVertex & vertex : vertices)
	{
		const float cover = vertex.alpha * opacity;
		const float color = vertex.shade * cover; // 贴图颜色已乘透明度，整体透明度也要乘进颜色
		const SDL_FColor tint = blend == CanvasMeshBlend::RELIEF
			? SDL_FColor{reliefBuildingMark * cover, 0.0f, vertex.height * cover, cover}
			: SDL_FColor{color, color, color, cover};
		converted.push_back({{originX + vertex.x * scale, originY + vertex.y * scale}, tint, {vertex.u, vertex.v}});
	}

	// 底色 ×（1 + 贴图颜色 × 明暗），透明度不动
	static const SDL_BlendMode light = SDL_ComposeCustomBlendMode(
		SDL_BLENDFACTOR_DST_COLOR, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
	// 颜色不动，透明度照常叠加
	static const SDL_BlendMode occluder = SDL_ComposeCustomBlendMode(
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
		SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
	switch(blend)
	{
		case CanvasMeshBlend::LIGHT:
			SDL_SetTextureBlendMode(source, light);
			break;
		case CanvasMeshBlend::OCCLUDER:
			SDL_SetTextureBlendMode(source, occluder);
			break;
		default:
			SDL_SetTextureBlendMode(source, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
			break;
	}

	const SDL_Rect clip = CSDL_Ext::toSDL(renderArea);
	SDL_SetRenderClipRect(renderer, &clip);
	if(!SDL_RenderGeometry(renderer, source, converted.data(), static_cast<int>(converted.size()), indices.data(), static_cast<int>(indices.size())))
		logGpuIssueOnce(std::string("SDL_RenderGeometry failed for a mesh: ") + SDL_GetError());
	SDL_SetRenderClipRect(renderer, nullptr);
}

void Canvas::drawCanvasMesh(const Canvas & image, const std::vector<CanvasMeshVertex> & vertices, const std::vector<int> & indices, const Point & offset, uint8_t alpha)
{
	if(!renderTarget || !image.renderTarget || vertices.empty() || indices.empty())
		return;

	SDL_Renderer * renderer = GpuResources::get().renderer();
	bindRenderTarget();

	float textureWidth = 1;
	float textureHeight = 1;
	SDL_GetTextureSize(image.renderTarget, &textureWidth, &textureHeight);

	const float scale = static_cast<float>(getScalingFactor());
	const float originX = static_cast<float>(renderArea.x) + static_cast<float>(offset.x) * scale;
	const float originY = static_cast<float>(renderArea.y) + static_cast<float>(offset.y) * scale;
	const float opacity = static_cast<float>(alpha) / 255.0f;

	std::vector<SDL_Vertex> converted;
	converted.reserve(vertices.size());
	for(const CanvasMeshVertex & vertex : vertices)
	{
		const float cover = vertex.alpha * opacity;
		const float color = vertex.shade * cover;
		const float u = (image.renderArea.x + vertex.u * image.renderArea.w) / textureWidth;
		const float v = (image.renderArea.y + vertex.v * image.renderArea.h) / textureHeight;
		converted.push_back({{originX + vertex.x * scale, originY + vertex.y * scale}, SDL_FColor{color, color, color, cover}, {u, v}});
	}

	SDL_SetTextureBlendMode(image.renderTarget, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
	SDL_SetTextureScaleMode(image.renderTarget, SDL_SCALEMODE_LINEAR);

	const SDL_Rect clip = CSDL_Ext::toSDL(renderArea);
	SDL_SetRenderClipRect(renderer, &clip);
	if(!SDL_RenderGeometry(renderer, image.renderTarget, converted.data(), static_cast<int>(converted.size()), indices.data(), static_cast<int>(indices.size())))
		logGpuIssueOnce(std::string("SDL_RenderGeometry failed for a canvas mesh: ") + SDL_GetError());
	SDL_SetRenderClipRect(renderer, nullptr);
}

void Canvas::drawLit(const Canvas & scene, const CanvasSceneLight & light)
{
	if(renderTarget && scene.renderTarget && light.enabled)
	{
		bindRenderTarget();
		const SDL_FRect target = CSDL_Ext::toSDLFloat(Rect(renderArea.topLeft(), scene.renderArea.dimensions()));
		if(drawBattleLight(GpuResources::get().renderer(), scene.renderTarget, target, light, static_cast<float>(scene.getScalingFactor())))
			return;
	}
	draw(scene, Point(0, 0));
}

void Canvas::drawPoint(const Point & dest, const ColorRGBA & color)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	Point point = transformPos(dest);

	if(renderTarget)
	{
		bindRenderTarget();
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
		SDL_RenderPoint(renderer, point.x, point.y);
		return;
	}
	CSDL_Ext::putPixelWithoutRefreshIfInSurf(surface, point.x, point.y, color.r, color.g, color.b, color.a);
}

void Canvas::drawLine(const Point & from, const Point & dest, const ColorRGBA & colorFrom, const ColorRGBA & colorDest)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	if(renderTarget)
	{
		bindRenderTarget();
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

		const Point start = transformPos(from);
		const Point end = transformPos(dest);

		// SDL draws a line in a single color, so approximate the gradient with segments -
		// these are hairlines, so the banding is not visible
		static constexpr int segments = 16;
		for(int i = 0; i < segments; ++i)
		{
			const auto blend = [i](uint8_t a, uint8_t b){ return static_cast<uint8_t>(a + (b - a) * i / (segments - 1)); };

			Point segmentFrom = start + (end - start) * i / segments;
			Point segmentTo = start + (end - start) * (i + 1) / segments;

			SDL_SetRenderDrawColor(renderer, blend(colorFrom.r, colorDest.r), blend(colorFrom.g, colorDest.g), blend(colorFrom.b, colorDest.b), blend(colorFrom.a, colorDest.a));
			SDL_RenderLine(renderer, segmentFrom.x, segmentFrom.y, segmentTo.x, segmentTo.y);
		}
		return;
	}

	CSDL_Ext::drawLine(surface, transformPos(from), transformPos(dest), CSDL_Ext::toSDL(colorFrom), CSDL_Ext::toSDL(colorDest), getScalingFactor());
}

void Canvas::drawBorder(const Rect & target, const ColorRGBA & color, int width)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	Rect realTarget = target * getScalingFactor() + renderArea.topLeft();

	if(renderTarget)
	{
		bindRenderTarget();
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);

		for(int i = 0; i < width * getScalingFactor(); ++i)
		{
			SDL_FRect ring = CSDL_Ext::toSDLFloat(realTarget.resize(-i));
			SDL_RenderRect(renderer, &ring);
		}
		return;
	}

	CSDL_Ext::drawBorder(surface, realTarget.x, realTarget.y, realTarget.w, realTarget.h, CSDL_Ext::toSDL(color), width * getScalingFactor());
}

void Canvas::drawBorderDashed(const Rect & target, const ColorRGBA & color)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	Rect realTarget = target * getScalingFactor() + renderArea.topLeft();

	if(renderTarget)
	{
		// SDL has no dashed primitive; approximate with alternating short segments
		bindRenderTarget();
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);

		const auto dashedLine = [&](Point from, Point to)
		{
			static constexpr int dash = 4;
			const int length = std::max(std::abs(to.x - from.x), std::abs(to.y - from.y));

			for(int i = 0; i < length; i += dash * 2)
			{
				Point a = from + (to - from) * i / std::max(1, length);
				Point b = from + (to - from) * std::min(i + dash, length) / std::max(1, length);
				SDL_RenderLine(renderer, a.x, a.y, b.x, b.y);
			}
		};

		dashedLine(realTarget.topLeft(),    realTarget.topRight());
		dashedLine(realTarget.bottomLeft(), realTarget.bottomRight());
		dashedLine(realTarget.topLeft(),    realTarget.bottomLeft());
		dashedLine(realTarget.topRight(),   realTarget.bottomRight());
		return;
	}

	CSDL_Ext::drawLineDashed(surface, realTarget.topLeft(),    realTarget.topRight(),    CSDL_Ext::toSDL(color));
	CSDL_Ext::drawLineDashed(surface, realTarget.bottomLeft(), realTarget.bottomRight(), CSDL_Ext::toSDL(color));
	CSDL_Ext::drawLineDashed(surface, realTarget.topLeft(),    realTarget.bottomLeft(),  CSDL_Ext::toSDL(color));
	CSDL_Ext::drawLineDashed(surface, realTarget.topRight(),   realTarget.bottomRight(), CSDL_Ext::toSDL(color));
}

void Canvas::drawText(const Point & position, const EFonts & font, const ColorRGBA & colorDest, ETextAlignment alignment, const std::string & text )
{
	if(renderTarget)
	{
		// The font stack writes glyphs into a surface, which a render target cannot accept,
		// so the string is rasterized once and drawn as a texture from then on
		auto image = GpuResources::get().textCache().getImage(font, colorDest, text);

		if(image)
		{
			bindRenderTarget();
			Point topLeft = transformPos(position) + TextTextureCache::getAlignmentOffset(font, alignment, text);
			if(!image->drawTexture(GpuResources::get().renderer(), nullptr, topLeft, nullptr, Colors::WHITE_TRUE, SDL_ALPHA_OPAQUE, EImageBlitMode::SIMPLE, ImageFlip{}))
				logGpuIssueOnce("rendered text has no texture representation");
		}
		return;
	}

	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);

	switch (alignment)
	{
	case ETextAlignment::TOPLEFT:      return fontPtr->renderTextLeft  (surface, text, colorDest, transformPos(position));
	case ETextAlignment::TOPCENTER:    return fontPtr->renderTextCenter(surface, text, colorDest, transformPos(position));
	case ETextAlignment::CENTER:       return fontPtr->renderTextCenter(surface, text, colorDest, transformPos(position));
	case ETextAlignment::BOTTOMRIGHT:  return fontPtr->renderTextRight (surface, text, colorDest, transformPos(position));
	}
}

void Canvas::drawText(const Point & position, const EFonts & font, const ColorRGBA & colorDest, ETextAlignment alignment, const std::vector<std::string> & text )
{
	if(renderTarget)
	{
		// reuse the single-line GPU path per line, stepping down by the font's line height
		const auto & fontPtrGpu = ENGINE->renderHandler().loadFont(font);
		Point linePosition = position;

		for(const auto & line : text)
		{
			drawText(linePosition, font, colorDest, alignment, line);
			linePosition.y += fontPtrGpu->getLineHeight();
		}
		return;
	}

	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);

	switch (alignment)
	{
	case ETextAlignment::TOPLEFT:      return fontPtr->renderTextLinesLeft  (surface, text, colorDest, transformPos(position));
	case ETextAlignment::TOPCENTER:    return fontPtr->renderTextLinesCenter(surface, text, colorDest, transformPos(position));
	case ETextAlignment::CENTER:       return fontPtr->renderTextLinesCenter(surface, text, colorDest, transformPos(position));
	case ETextAlignment::BOTTOMRIGHT:  return fontPtr->renderTextLinesRight (surface, text, colorDest, transformPos(position));
	}
}

void Canvas::drawColor(const Rect & target, const ColorRGBA & color)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	Rect realTarget = target * getScalingFactor() + renderArea.topLeft();

	if(renderTarget)
	{
		bindRenderTarget();
		SDL_FRect rect = CSDL_Ext::toSDLFloat(realTarget);
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
		SDL_RenderFillRect(renderer, &rect);
		return;
	}

	CSDL_Ext::fillRect(surface, realTarget, CSDL_Ext::toSDL(color));
}

void Canvas::drawColorBlended(const Rect & target, const ColorRGBA & color)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	Rect realTarget = target * getScalingFactor() + renderArea.topLeft();

	if(renderTarget)
	{
		bindRenderTarget();
		SDL_FRect rect = CSDL_Ext::toSDLFloat(realTarget);
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
		SDL_RenderFillRect(renderer, &rect);
		return;
	}

	CSDL_Ext::fillRectBlended(surface, realTarget, CSDL_Ext::toSDL(color));
}

void Canvas::clear(const ColorRGBA & color)
{
	if(renderTarget)
	{
		float width = 0;
		float height = 0;
		SDL_GetTextureSize(renderTarget, &width, &height);

		// SDL_RenderClear 不管视口和裁剪、清的是整张纹理，所以只有画布正好是整张纹理时才能用
		if(renderArea == Rect(0, 0, static_cast<int>(width), static_cast<int>(height)))
		{
			SDL_Renderer * renderer = GpuResources::get().renderer();

			bindRenderTarget();
			SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
			SDL_RenderClear(renderer);
			return;
		}
	}

	drawColor(Rect(Point(0, 0), renderArea.dimensions() / getScalingFactor()), color);
}

void Canvas::fillTexture(const std::shared_ptr<IImage>& image)
{
	assert(image);
	if (!image)
		return;
		
	Rect imageArea(Point(0, 0), image->dimensions());
	const Point area = renderArea.dimensions();

	for (int y=0; y < area.y; y+= imageArea.h)
	{
		for (int x=0; x < area.x; x+= imageArea.w)
		{
			Point at(renderArea.x + x * getScalingFactor(), renderArea.y + y * getScalingFactor());

			if(renderTarget)
			{
				bindRenderTarget();
				image->drawTexture(GpuResources::get().renderer(), at, nullptr, getScalingFactor());
			}
			else
				image->draw(surface, at, nullptr, getScalingFactor());
		}
	}
}

Rect Canvas::getRenderArea() const
{
	return renderArea;
}

ColorRGBA Canvas::getPixel(const Point & position) const
{
	if(renderTarget)
	{
		// readback stalls the GPU, but this is only used by occasional hit testing
		bindRenderTarget();

		SDL_Rect probe{ position.x, position.y, 1, 1 };
		SDL_Surface * pixel = SDL_RenderReadPixels(GpuResources::get().renderer(), &probe);

		if(!pixel)
		{
			logGpuIssueOnce(std::string("SDL_RenderReadPixels failed: ") + SDL_GetError());
			return ColorRGBA(0, 0, 0, 0);
		}

		SDL_Color read = CSDL_Ext::getColor(pixel, CSDL_Ext::getPixel(pixel, 0, 0));
		SDL_DestroySurface(pixel);
		return ColorRGBA(read.r, read.g, read.b, read.a);
	}

	SDL_Color color = CSDL_Ext::getColor(surface, CSDL_Ext::getPixel(surface, position.x, position.y));
	return ColorRGBA(color.r, color.g, color.b, color.a);
}

/// Rect::intersect reports "no overlap at all" as a negative rect, which SDL reads as a request
/// to stop clipping - clamp it, so a widget scrolled out of its viewport draws nothing.
static SDL_Rect toClipRect(const Rect & rect)
{
	SDL_Rect result = CSDL_Ext::toSDL(rect);

	result.w = std::max(0, result.w);
	result.h = std::max(0, result.h);

	return result;
}

CanvasClipRectGuard::CanvasClipRectGuard(Canvas & canvas, const Rect & rect): surf(canvas.surface)
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	const Rect scaled = rect * ENGINE->screenHandler().getScalingFactor();

	if(canvas.isRenderTarget())
	{
		// Clipping is renderer state and survives a target switch, so the destructor has to rebind
		// the canvas before undoing the clip.
		onRenderTarget = true;
		guarded = &canvas;
		canvas.bindRenderTarget();

		// An active clip may well be empty, so only SDL_RenderClipEnabled separates it from having
		// none - going by the rectangle would discard the clip this guard is nested in
		SDL_Rect previous{};
		hadClipRect = SDL_RenderClipEnabled(renderer) && SDL_GetRenderClipRect(renderer, &previous);

		// the clip is in target pixels, so it has to carry the canvas' own offset
		const Rect area = Rect(scaled.topLeft() + canvas.renderArea.topLeft(), scaled.dimensions()).intersect(canvas.renderArea);
		oldRect = hadClipRect ? CSDL_Ext::fromSDL(previous) : area;

		SDL_Rect clip = toClipRect(hadClipRect ? oldRect.intersect(area) : area);
		SDL_SetRenderClipRect(renderer, &clip);
		return;
	}

	CSDL_Ext::getClipRect(surf, oldRect);
	CSDL_Ext::setClipRect(surf, oldRect.intersect(scaled));
}

CanvasClipRectGuard::~CanvasClipRectGuard()
{
	SDL_Renderer * renderer = GpuResources::get().renderer();

	if(onRenderTarget)
	{
		// the clip belongs to whichever target is bound, so restore it on ours
		if(guarded)
			guarded->bindRenderTarget();

		if(hadClipRect)
		{
			SDL_Rect restored = toClipRect(oldRect);
			SDL_SetRenderClipRect(renderer, &restored);
		}
		else
			SDL_SetRenderClipRect(renderer, nullptr);
		return;
	}

	CSDL_Ext::setClipRect(surf, oldRect);
}

CanvasImageTransformGuard::CanvasImageTransformGuard(Canvas & canvas, const CanvasImageTransform & transform):
	previous(GpuResources::get().getImageTransform())
{
	// 换算成渲染目标的像素：图的落点是 原点 + 逻辑坐标 × 倍数
	const float scale = static_cast<float>(canvas.getScalingFactor());
	const float originX = static_cast<float>(canvas.getRenderArea().x);
	const float originY = static_cast<float>(canvas.getRenderArea().y);
	CanvasImageTransform inPixels = transform;
	inPixels.x0 = originX + transform.x0 * scale - transform.xx * originX - transform.xy * originY;
	inPixels.y0 = originY + transform.y0 * scale - transform.yx * originX - transform.yy * originY;
	GpuResources::get().setImageTransform(inPixels);
}

CanvasImageTransformGuard::~CanvasImageTransformGuard()
{
	GpuResources::get().setImageTransform(previous);
}
