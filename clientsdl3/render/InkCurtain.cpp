/*
 * InkCurtain.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkCurtain.h"

#include "Canvas.h"
#include "GpuResources.h"

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_render.h>

namespace
{
/// 片元着色器，接口约定同 BattleLight：颜色在 locn0、纹理坐标在 locn1，texture(0) 是 SDL 绑的占位图，不取样
const char * const curtainShaderSource = R"CURTAINMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 frame;  // xy：画面大小（逻辑像素）；z：墨晕开的进度 0~1；w：墨化开的进度 0~1
	float4 origin; // xy：落墨的位置（逻辑像素）；z：这一场的随机种子
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

static inline float hash(float2 p)
{
	p = fract(p * float2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

static inline float noise(float2 p)
{
	float2 cell = floor(p);
	float2 f = p - cell;
	f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	return mix(mix(hash(cell), hash(cell + float2(1, 0)), f.x), mix(hash(cell + float2(0, 1)), hash(cell + float2(1, 1)), f.x), f.y);
}

static inline float fbm(float2 p)
{
	float sum = 0.0;
	float weight = 0.5;
	for(int i = 0; i < 5; i++)
	{
		sum += weight * noise(p);
		p = float2(0.8 * p.x - 0.6 * p.y, 0.6 * p.x + 0.8 * p.y) * 2.03 + 7.1;
		weight *= 0.5;
	}
	return sum / 0.97;
}

/// 从 center 到最远一角的距离
static inline float farthest(float2 center, float2 size)
{
	return length(max(center, size - center));
}

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> unusedTex [[texture(0)]], sampler unusedSmp [[sampler(0)]])
{
	float2 size = P.frame.xy;
	float2 pixel = in.uv * size;
	float unit = size.y / 600.0; // 花纹按画面高度定大小，窗口大小变了样子不变
	float2 q = pixel / unit + P.origin.z * 173.0;

	// 墨在水里走的纹路：先把坐标扭一下，再取噪声，边缘就成一缕一缕
	float2 warp = float2(fbm(q / 120.0), fbm(q / 120.0 + 31.7)) - 0.5;
	float broad = fbm(q / 170.0 + warp * 1.6) - 0.5;
	float fine = fbm(q / 34.0 + warp * 3.0) - 0.5;

	// 1. 晕开：离落墨处越远越晚染到。淡墨走在前头，浓墨跟在后面
	float away = length(pixel - P.origin.xy) / farthest(P.origin.xy, size);
	// 落墨处的纹路收小，第一滴才压得准
	float ragged = 0.22 + 0.78 * smoothstep(0.0, 0.45, away);
	float front = away + (broad * 0.62 + fine * 0.14) * ragged;
	float reach = mix(0.06, 1.36, P.frame.z);
	float wash = smoothstep(reach, reach - 0.13, front);
	float dense = smoothstep(reach - 0.10, reach - 0.27, front);
	// 淡墨最外沿积一道深一点的水痕
	float rim = wash * (1.0 - smoothstep(reach - 0.05, reach - 0.12, front));
	wash *= smoothstep(0.0, 0.08, P.frame.z);
	dense *= smoothstep(0.0, 0.08, P.frame.z);
	float covered = max(dense, wash * (0.50 + 0.22 * fine) + rim * 0.16);
	covered = max(covered, smoothstep(0.88, 1.0, P.frame.z)); // 收尾一定盖严

	// 2. 化开：从画面中间往四边褪，浓的先散，留一层淡墨最后走
	float2 middle = size * float2(0.5, 0.56);
	float2 offset = (pixel - middle) * float2(0.82, 1.0);
	float outward = length(offset) / farthest(middle, size);
	float opening = outward + broad * 0.95 + fine * 0.20;
	float open = mix(-0.40, 1.34, P.frame.w);
	float thick = smoothstep(open + 0.02, open + 0.26, opening);
	float thin = smoothstep(open - 0.30, open + 0.06, opening);
	float left = max(thick, thin * (0.42 + 0.25 * fine));
	left = max(left, 1.0 - smoothstep(0.0, 0.10, P.frame.w)) * (1.0 - smoothstep(0.88, 1.0, P.frame.w));

	float alpha = saturate(min(covered, left));

	// 3. 墨色：不是死黑，浓处偏暖黑，淡处透一点青灰，盖满时隐约还有纹路
	float3 deep = float3(0.055, 0.054, 0.058);
	float3 pale = float3(0.150, 0.158, 0.170);
	float tone = saturate(0.5 + broad * 1.3 + fine * 0.35);
	float3 ink = mix(deep, pale, tone * 0.55 + (1.0 - alpha) * 0.35);
	// 压掉大片渐变上的色带
	ink += (hash(pixel + 3.7) - 0.5) / 255.0;

	main0_out out;
	out.color = float4(saturate(ink), alpha);
	return out;
}
)CURTAINMSL";

/// 题字：texture(0) 是画好的一整张（预乘 alpha）。像一笔从左扫到右那样写出来，前沿拖着一道道笔毛；散的时候跟着水洇开
const char * const titleShaderSource = R"TITLEMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 frame; // xy：题字的大小（逻辑像素）；z：写出来的进度；w：洇散的进度
	float4 extra; // x：这一场的随机种子
};

struct main0_in
{
	float4 color [[user(locn0)]];
	float2 uv [[user(locn1)]];
};

struct main0_out
{
	float4 color [[color(0)]];
};

static inline float hash(float2 p)
{
	p = fract(p * float2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

static inline float noise(float2 p)
{
	float2 cell = floor(p);
	float2 f = p - cell;
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(hash(cell), hash(cell + float2(1, 0)), f.x), mix(hash(cell + float2(0, 1)), hash(cell + float2(1, 1)), f.x), f.y);
}

static inline float cloud(float2 p)
{
	return noise(p) * 0.55 + noise(p * 2.1 + 5.3) * 0.28 + noise(p * 4.3 + 11.9) * 0.17;
}

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> titleTex [[texture(0)]], sampler titleSmp [[sampler(0)]])
{
	float2 pixel = in.uv * P.frame.xy;
	float2 q = pixel + P.extra.x * 97.0;
	float gone = P.frame.w;

	// 洇散：字先在水里化开发虚、被水纹带着走，浓处晚一点淡，整片慢慢没进墨里
	float2 drift = float2(cloud(q / 60.0), cloud(q / 60.0 + 23.0)) - 0.5;
	float2 at = in.uv + drift * gone * gone * float2(0.10, 0.18);
	float2 spread = 1.0 / P.frame.xy * (gone * 15.0);
	float4 title = titleTex.sample(titleSmp, at);
	if(gone > 0.0)
	{
		title *= 0.2;
		for(int i = 0; i < 8; ++i)
		{
			float angle = 0.785398 * float(i) + 0.3;
			float2 way = float2(cos(angle), sin(angle)) * spread;
			title += titleTex.sample(titleSmp, at + way) * 0.06 + titleTex.sample(titleSmp, at + way * 0.5) * 0.04;
		}
	}

	// 写出来：前沿是斜着的一缕缕笔毛，粗细不一，越往前越稀
	float slant = q.y + q.x * 0.16;
	float bristle = noise(float2(q.x / 120.0, slant / 7.0)) * 0.6 + noise(float2(q.x / 60.0, slant / 2.2)) * 0.4 - 0.5;
	float front = in.uv.x + bristle * 0.13 + (cloud(q / 60.0) - 0.5) * 0.16;
	float reach = mix(-0.20, 1.40, P.frame.z);
	float written = smoothstep(reach, reach - 0.22, front);

	float hold = cloud(q / 70.0 + drift);
	float left = smoothstep(mix(-0.62, 0.95, gone), mix(0.05, 1.55, gone), hold + 0.12);

	main0_out out;
	out.color = title * written * left;
	return out;
}
)TITLEMSL";

struct CurtainUniforms
{
	float frame[4];
	float origin[4];
};

/// 随渲染器一起重建；渲染器换过以后旧指针只丢掉，不释放（设备已经没了）
struct CurtainResources
{
	uint32_t generation = 0;
	bool unavailable = false;
	SDL_GPUShader * shader = nullptr;
	SDL_GPURenderState * state = nullptr;
	SDL_GPUShader * titleShader = nullptr;
	SDL_GPURenderState * titleState = nullptr;
	SDL_Texture * placeholder = nullptr; ///< 1×1，只为让 SDL 走带纹理坐标的那条管线
	SDL_Texture * image = nullptr;       ///< 这一帧的墨幕，窗口一半大
	bool ready = false;                  ///< image 里是这一帧的
};

SDL_GPUShader * createShader(SDL_GPUDevice * device, const char * source)
{
	SDL_GPUShaderCreateInfo shaderInfo;
	SDL_zero(shaderInfo);
	shaderInfo.entrypoint = "main0";
	shaderInfo.format = SDL_GPU_SHADERFORMAT_MSL;
	shaderInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
	shaderInfo.num_uniform_buffers = 1;
	shaderInfo.num_samplers = 1;
	shaderInfo.code = reinterpret_cast<const Uint8 *>(source);
	shaderInfo.code_size = std::strlen(source);
	return SDL_CreateGPUShader(device, &shaderInfo);
}

SDL_GPURenderState * createState(SDL_Renderer * renderer, SDL_GPUShader * shader)
{
	if(!shader)
		return nullptr;
	SDL_GPURenderStateCreateInfo stateInfo;
	SDL_zero(stateInfo);
	stateInfo.fragment_shader = shader;
	return SDL_CreateGPURenderState(renderer, &stateInfo);
}

bool prepareShader(CurtainResources & own, SDL_Renderer * renderer)
{
	if(own.generation != GpuResources::get().generation())
	{
		own = CurtainResources();
		own.generation = GpuResources::get().generation();
	}
	if(own.unavailable)
		return false;
	if(own.state)
		return true;

	own.unavailable = true; // 下面一路顺利才改回来
	auto * device = static_cast<SDL_GPUDevice *>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
	if(!device || !(SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL))
		return false;

	own.placeholder = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, 1);
	const uint32_t white = 0xffffffff;
	if(own.placeholder)
	{
		SDL_UpdateTexture(own.placeholder, nullptr, &white, sizeof(white));
		SDL_SetTextureBlendMode(own.placeholder, SDL_BLENDMODE_NONE);
	}

	own.shader = createShader(device, curtainShaderSource);
	own.titleShader = createShader(device, titleShaderSource);
	own.state = createState(renderer, own.shader);
	own.titleState = createState(renderer, own.titleShader);
	if(!own.state || !own.titleState || !own.placeholder)
	{
		logGlobal->error("Failed to set up the ink curtain shaders: %s - fading to black instead", SDL_GetError());
		return false;
	}
	own.unavailable = false;
	return true;
}
bool prepareImage(CurtainResources & own, SDL_Renderer * renderer)
{
	int width = 0;
	int height = 0;
	SDL_GetCurrentRenderOutputSize(renderer, &width, &height);
	width = std::max(1, width / 2);
	height = std::max(1, height / 2);
	if(own.image && own.image->w == width && own.image->h == height)
		return true;

	if(own.image)
		SDL_DestroyTexture(own.image);
	own.image = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, width, height);
	if(own.image)
	{
		SDL_SetTextureScaleMode(own.image, SDL_SCALEMODE_LINEAR);
		SDL_SetTextureBlendMode(own.image, SDL_BLENDMODE_BLEND);
	}
	return own.image != nullptr;
}

CurtainResources own;

/// 题字按窗口的实际像素画（字要锐），只算它自己那一块
void drawTitle(SDL_Renderer * renderer, const ScreenCurtain & curtain, float width, float height)
{
	SDL_Texture * texture = curtain.title ? curtain.title->getRenderTargetTexture() : nullptr;
	if(!texture || curtain.titleIn <= 0.0f || curtain.titleOut >= 1.0f)
		return;

	SDL_Rect view;
	SDL_GetRenderViewport(renderer, &view);
	const Rect area = curtain.title->getRenderArea();
	const float titleHeight = curtain.titleWidth * area.h / area.w;
	const float scaleX = view.w / width;
	const float scaleY = view.h / height;
	const SDL_FRect target = {
		(curtain.titleX - curtain.titleWidth * curtain.titleScale / 2) * scaleX,
		(curtain.titleY - titleHeight * curtain.titleScale / 2) * scaleY,
		curtain.titleWidth * curtain.titleScale * scaleX,
		titleHeight * curtain.titleScale * scaleY
	};
	const CurtainUniforms uniforms = {
		{curtain.titleWidth, titleHeight, curtain.titleIn, curtain.titleOut},
		{curtain.seed, 0.0f, 0.0f, 0.0f}
	};
	SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
	SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
	SDL_SetGPURenderStateFragmentUniforms(own.titleState, 0, &uniforms, sizeof(uniforms));
	SDL_SetGPURenderState(renderer, own.titleState);
	SDL_RenderTexture(renderer, texture, nullptr, &target);
	SDL_SetGPURenderState(renderer, nullptr);
}
}

void prepareInkCurtain(SDL_Renderer * renderer, const ScreenCurtain & curtain, float width, float height)
{
	own.ready = false;
	if(!prepareShader(own, renderer) || !prepareImage(own, renderer))
		return;

	const CurtainUniforms uniforms = {
		{width, height, curtain.cover, curtain.open},
		{curtain.originX, curtain.originY, curtain.seed, 0.0f}
	};
	SDL_Texture * output = SDL_GetRenderTarget(renderer);
	SDL_SetRenderTarget(renderer, own.image);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);
	SDL_SetGPURenderStateFragmentUniforms(own.state, 0, &uniforms, sizeof(uniforms));
	SDL_SetGPURenderState(renderer, own.state);
	own.ready = SDL_RenderTexture(renderer, own.placeholder, nullptr, nullptr);
	SDL_SetGPURenderState(renderer, nullptr);
	SDL_SetRenderTarget(renderer, output);
}

void drawInkCurtain(SDL_Renderer * renderer, const ScreenCurtain & curtain, float width, float height)
{
	if(own.ready)
	{
		SDL_RenderTexture(renderer, own.image, nullptr, nullptr);
		drawTitle(renderer, curtain, width, height);
		return;
	}
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	SDL_SetRenderDrawColor(renderer, 18, 18, 20, static_cast<Uint8>(255 * std::clamp(std::min(curtain.cover, 1.0f - curtain.open), 0.0f, 1.0f)));
	SDL_RenderFillRect(renderer, nullptr);
}
