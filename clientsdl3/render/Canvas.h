/*
 * Canvas.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "gui/TextAlignment.h"
#include "lib/Rect.h"
#include "lib/Color.h"
#include "lib/filesystem/ResourcePath.h"
#include "render/CanvasMesh.h"

struct SDL_Surface;
struct SDL_Texture;
class IImage;
class IVideoInstance;
enum EFonts : int8_t;

enum class CanvasScalingPolicy
{
	AUTO,  // automatically scale canvas operations by global scaling factor
	IGNORE // disable any scaling processing. Scaling factor will be set to 1

};

/// 往大地图的遮罩画布上画图的方式（2026-11-17，大地图风场摇摆、光影）。
/// 风场遮罩（见 MapRendererObjects::renderWindMask）的 RGB 存摇摆物件的风场参数（预乘 alpha），
/// A 存“此处最上面盖着的是不摇摆的物件”的程度；起伏层（见 MapRendererObjects::renderRelief）
/// 的 RGB 存法线和高度（预乘 alpha），A 存物件本体的覆盖度：
enum class MapMaskBlend : uint8_t
{
	/// 摇摆物件的参数图：RGB 按 alpha 叠上去；A 乘以 (1 − alpha)，即这里改由摇摆物件在最上面
	SWAY_PARAMETERS,
	/// 不摇摆物件的剪影：RGB 不动（下面摇摆物件的参数保留，树从它背后摆出来时还要用）；
	/// A 叠上它的 alpha，即这里最上面盖着它
	OCCLUDER,
	/// 没有起伏图的物件（原版的城镇、英雄、矿……）在起伏层上的剪影：RGB 按 alpha 清零、A 按 alpha 叠上，
	/// 即这里最上面是一件“不知道起伏”的物件。着色器把 RGB 为 0 的地方当成平地，不重新打光、也不投长影
	CUTOUT,
	/// 特殊地面（被诅咒的大地、魔法平原……）在地形分布层上的覆盖度（2026-11-19）：RGB 与 A 都乘以 (1 − alpha)。
	/// 分布层清成不透明的黑、图块和其余剪影都不降低 A，所以 1 − A 就是特殊地面盖住这里的程度，
	/// 合成着色器按它铺特殊地面的材质（见 MapRendererObjects::renderGroundCutouts）
	SPECIAL_GROUND
};

/// Class that represents surface for drawing on
class Canvas
{
	friend class CanvasClipRectGuard;

	/// Upscaler awareness. Must be first member for initialization
	CanvasScalingPolicy scalingPolicy;

	/// Target surface. Null when this canvas draws onto a GPU render target instead.
	SDL_Surface * surface;

	/// GPU render target this canvas draws onto, or null for the software path.
	/// The caller owns it; the canvas only references it.
	SDL_Texture * renderTarget = nullptr;

	/// Whether this canvas has to destroy renderTarget. Only the canvas handed out by
	/// the screen handler owns it; copies and clipped views never do.
	bool ownsRenderTarget = false;

	/// GpuResources generation renderTarget was created under; deferred destruction only
	/// queues it when this still matches, same as SDLImage/CanvasImage do for their textures
	uint32_t renderTargetGeneration = 0;

	/// 这张画布比界面缩放倍数再细几倍（2026-12-16，大地图放大时物件层用 2，即 3 倍图的界面下按 6 倍画）
	int detail = 1;

	/// 画上来的图按比界面倍数细几倍取（2026-12-27）。平时同 detail；立牌透视的物件层画布按窗口实际像素建，
	/// 图仍取 6 倍高清那一档（imageDetail 2），在 CanvasImageTransformGuard 里缩到画布像素：省下原来细 2 倍那张画布四分之三的显存，清晰度不丢
	int imageDetail = 1;

	/// 按窗口实际像素建的画布（createOwningScreenPixelTarget）一个逻辑点合几个像素，不是整数；0 表示就是 getScalingFactor()。
	/// 这种画布只用来套着仿射变换画图、画部件网格和整张清空、整张读出，按整数倍数换算的那些画法（文字、线、色块、子画布）不要用在它上面
	float pixelScaleX = 0.0f;
	float pixelScaleY = 0.0f;

	/// Current rendering area, all rendering operations will be moved into selected area
	Rect renderArea;

	/// constructs canvas using existing surface. Caller maintains ownership on the surface
	explicit Canvas(SDL_Surface * surface, CanvasScalingPolicy scalingPolicy);

	/// constructs canvas drawing onto a GPU render target. Caller maintains ownership
	Canvas(SDL_Texture * renderTarget, const Point & size, CanvasScalingPolicy scalingPolicy, bool ownsRenderTarget = false, int detail = 1);

	/// 自带表面的画布，比界面缩放倍数再细 detail 倍（给 drawViaScratchSurface 用）
	Canvas(const Point & size, CanvasScalingPolicy scalingPolicy, int detail);

	/// Makes the renderer draw onto this canvas' target, if it is not already doing so
	void bindRenderTarget() const;

	/// GPU counterpart of the canvas-to-canvas blits. blendMode is an SDL_BlendMode,
	/// kept untyped so that this header does not have to pull in SDL
	void copyFromCanvas(const Canvas & image, const Rect & targetArea, uint32_t blendMode, uint8_t alpha, bool linear = false);

	/// Fallback for content that has no texture of its own: renders it into a scratch
	/// surface through the software path, then uploads that onto this canvas' target
	void drawViaScratchSurface(const Point & pos, const Point & size, const std::function<void(SDL_Surface *)> & render);

	/// copy constructor
	Canvas(const Canvas & other);

	Point transformPos(const Point & input);
	Point transformSize(const Point & input);

	/// 图的落点：按取图倍数换算（imageDetail 与 detail 相同时就是 transformPos）。换算到画布像素由仿射变换完成
	Point imagePos(const Point & input);

public:
	Canvas & operator = (const Canvas & other) = delete;
	Canvas & operator = (Canvas && other) = delete;

	/// move constructor
	Canvas(Canvas && other);

	/// creates canvas that only covers specified subsection of a surface
	Canvas(const Canvas & other, const Rect & clipRect);

	/// constructs canvas of specified size
	explicit Canvas(const Point & size, CanvasScalingPolicy scalingPolicy);

	/// constructs canvas using existing surface. Caller maintains ownership on the surface
	/// Compatibility method. AVOID USAGE. To be removed once SDL abstraction layer is finished.
	static Canvas createFromSurface(SDL_Surface * surface, CanvasScalingPolicy scalingPolicy);

	/// constructs canvas drawing onto a GPU render target of the given size in logical units
	static Canvas createFromRenderTarget(SDL_Texture * renderTarget, const Point & size, CanvasScalingPolicy scalingPolicy);

	/// Same, but the returned canvas destroys the render target when it dies
	static Canvas createOwningRenderTarget(SDL_Texture * renderTarget, const Point & size, CanvasScalingPolicy scalingPolicy, int detail = 1);

	/// 同上，但渲染目标是 pixels 大（窗口上实际显示的像素，见 IScreenHandler::createScreenPixelCanvas），图按比界面倍数细 imageDetail 倍取
	static Canvas createOwningScreenPixelTarget(SDL_Texture * renderTarget, const Point & size, const Point & pixels, int imageDetail);

	/// True when this canvas draws with the GPU rather than into a surface
	bool isRenderTarget() const { return renderTarget != nullptr; }

	/// The texture this canvas draws onto, for the screen handler to read from while it composes
	/// the frame. Null for a surface-backed canvas.
	SDL_Texture * getRenderTargetTexture() const { return renderTarget; }

	~Canvas();

	/// if set to true, drawing this canvas onto another canvas will use alpha channel information
	void applyTransparency(bool on);

	/// applies grayscale filter onto current image
	void applyGrayscale();

	/// renders image onto this canvas at specified position
	void draw(const std::shared_ptr<IImage>& image, const Point & pos);
	void draw(const IImage& image, const Point & pos);

	void draw(IVideoInstance & video, const Point & pos);

	/// renders section of image bounded by sourceRect at specified position
	void draw(const std::shared_ptr<IImage>& image, const Point & pos, const Rect & sourceRect);

	/// renders another canvas onto this canvas
	void draw(const Canvas &image, const Point & pos);

	/// renders another canvas onto this canvas with transparency
	void drawTransparent(const Canvas & image, const Point & pos, double transparency);

	/// 把一张直通 alpha、画在透明底上的小图按整体不透明度 alpha 叠进大地图的地图区（大地图飘字用，2026-12-04）。
	/// GPU 合成时屏幕层在地图上方每帧挖一个全透明的洞，整层再按直通 alpha 叠到地图上：普通混合写进洞里会得到 (rgb·a, a)，
	/// 合成时颜色又乘一遍 a，淡出时整块发黑。这里按预乘公式写入，洞里得到 (rgb, a·alpha)，合成一次正好。
	/// 只该画在地图区里（洞外是不透明界面，预乘写法会偏亮）；软件表面没有洞，按普通 alpha 混合
	void drawOverMapHole(const Canvas & image, const Point & pos, uint8_t alpha);

	/// renders another canvas onto this canvas with scaling
	/// smooth：放大时线性插值（小地图水墨样式用，格子边晕开），默认最近邻
	void drawScaled(const Canvas &image, const Point & pos, const Point & targetSize, bool smooth = false);

	/// 把一张画在透明底上的图层（颜色已是预乘 alpha，例如大地图分层缓存的物件层）缩放叠到本画布上
	void drawLayerPremultiplied(const Canvas & image, const Point & pos, const Point & targetSize);

	/// 与 draw(image, pos, sourceRect) 相同，但按 blend 画进大地图的遮罩画布（风场遮罩、起伏层，见 MapMaskBlend）。
	/// 只用于 GPU 画布（这些画布只在大地图分层时存在）；软件表面上按普通方式画
	void drawMapMask(const std::shared_ptr<IImage> & image, const Point & pos, const Rect & sourceRect, MapMaskBlend blend);

	/// 画一片带贴图的网格（2026-12-16，大地图建筑的活动部件，见 MapObjectRig）：顶点加上 offset 后是本画布的逻辑坐标，超出本画布的部分裁掉。
	/// 贴图按路径在显存里留一份，平滑取样。只能画在 GPU 画布上（canDrawMesh）
	bool canDrawMesh() const;
	void drawMesh(const ImagePath & texture, CanvasMeshBlend blend, const std::vector<CanvasMeshVertex> & vertices, const std::vector<int> & indices, const Point & offset, uint8_t alpha);

	/// 放掉 drawMesh 为某个目录（例如 "Data3x/"）下的图留的贴图，下次再画会重新读；keep 里的留着。2.5D 战场离场时用，哪个线程调都行
	static void releaseMeshTextures(const std::string & folder, const std::set<ImagePath> & keep = {});
	/// 多线程先把 drawMesh 要用的图解好码，第一次画时只剩上传显存。已经在显存里的跳过
	static void prepareMeshTextures(const std::set<ImagePath> & textures);

	/// 预读（2026-12-22）：这张图集快要画到了，后台先把文件解好（不建贴图）。渲染线程上调
	static void prefetchMeshTexture(const ImagePath & texture, bool silhouette, bool detailed);
	/// 丢掉预读区里放了太久没人取的；诊断用的计数
	static void expirePrefetchedMeshTextures(uint32_t maxAgeFrames = 600);
	static std::string meshPrefetchStats();

	/// 把另一张画布当贴图，按网格铺到本画布上（2026-12-21，2.5D 战场的格子层、影子层，见 BattleScene）。
	/// image 从透明底画起，颜色已是预乘 alpha；贴图坐标 0~1 对应 image 的整个绘制区。只能画在 GPU 画布上
	void drawCanvasMesh(const Canvas & image, const std::vector<CanvasMeshVertex> & vertices, const std::vector<int> & indices, const Point & offset, uint8_t alpha);

	/// 把一块算好的像素写进这张画布的左上角（2026-12-28，画轴小地图的地面，见 MinimapPainting）：size 是像素数，不是逻辑坐标；
	/// 颜色按 0xAARRGGBB、已乘透明度。画布比它大时其余部分不动
	void writePixels(const Point & size, const std::vector<uint32_t> & argb);
	/// 把一张图按原像素读进内存（0xAARRGGBB，没乘透明度），读不到返回 false。只用处理器，哪个线程调都行
	static bool readImagePixels(const ImagePath & path, Point & size, std::vector<uint32_t> & argb);

	/// 把画好的整张场景（与本画布同尺寸、从 0,0 起）过一遍光影着色器贴过来，着色器用不了时原样贴
	void drawLit(const Canvas & scene, const CanvasSceneLight & light);

	/// 一次把 image 的多块区域缩放拷到本画布（覆盖，不混合）：每项是 {image 内的区域, 本画布内的目标区域}，逻辑坐标。
	/// GPU 上合成一次几何绘制，免得逐块拷贝时每块都要重设一遍纹理状态、单独提交（大地图缩到最小时每帧要拷上千块）
	void drawScaledBatch(const Canvas & image, const std::vector<std::pair<Rect, Rect>> & regions);

	/// renders single pixels with specified color
	void drawPoint(const Point & dest, const ColorRGBA & color);

	/// renders continuous, 1-pixel wide line with color gradient
	void drawLine(const Point & from, const Point & dest, const ColorRGBA & colorFrom, const ColorRGBA & colorDest);

	/// renders rectangular, solid-color border in specified location
	void drawBorder(const Rect & target, const ColorRGBA & color, int width = 1);

	/// renders rectangular, dashed border in specified location
	void drawBorderDashed(const Rect & target, const ColorRGBA & color);

	/// renders single line of text with specified parameters
	void drawText(const Point & position, const EFonts & font, const ColorRGBA & colorDest, ETextAlignment alignment, const std::string & text );

	/// renders multiple lines of text with specified parameters
	void drawText(const Point & position, const EFonts & font, const ColorRGBA & colorDest, ETextAlignment alignment, const std::vector<std::string> & text );

	/// fills selected area with solid color
	void drawColor(const Rect & target, const ColorRGBA & color);

	/// fills selected area with blended color
	void drawColorBlended(const Rect & target, const ColorRGBA & color);

	/// 整张画布填成纯色（2026-11-20，察看世界地图标记层）。画布是整张 GPU 渲染目标时用 SDL_RenderClear：
	/// 每帧整张重画的渲染目标要这样清，SDL 才能换一张新纹理来画，不必等上一帧读它的那一遍画完；否则同 drawColor
	void clear(const ColorRGBA & color);

	/// fills canvas with texture
	void fillTexture(const std::shared_ptr<IImage>& image);

	int getScalingFactor() const;

	/// 画上来的图按几倍取（见 imageDetail）；与画布像素的倍数不同时，图先按这个倍数落点，再由仿射变换缩到画布像素
	int getImageScalingFactor() const;

	/// 一个逻辑点合画布的几个像素：按窗口实际像素建的画布不是整数，其余同 getScalingFactor()
	float getPixelScaleX() const;
	float getPixelScaleY() const;

	/// get the render area
	Rect getRenderArea() const;

	/// get pixel color
	ColorRGBA getPixel(const Point & position) const;
};

class CanvasClipRectGuard : boost::noncopyable
{
	SDL_Surface * surf;
	Rect oldRect;

	/// Set when the guarded canvas draws on the GPU, where clipping is renderer state
	/// rather than a property of the target
	bool onRenderTarget = false;
	bool hadClipRect = false;

	/// The guarded canvas, so its target can be rebound before the clip is restored
	const Canvas * guarded = nullptr;

public:
	CanvasClipRectGuard(Canvas & canvas, const Rect & rect);
	~CanvasClipRectGuard();
};

/// 作用期内画到 canvas 上的图都套上这个仿射变换（2026-12-21，2.5D 战场，见 BattleScene）。
/// 变换按画布的逻辑坐标写；可以嵌套，析构时恢复外面那一层
class CanvasImageTransformGuard : boost::noncopyable
{
	std::optional<CanvasImageTransform> previous;

public:
	CanvasImageTransformGuard(Canvas & canvas, const CanvasImageTransform & transform);
	~CanvasImageTransformGuard();
};
