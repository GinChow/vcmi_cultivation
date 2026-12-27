/*
 * BattleLight.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleLight.h"

#include "GpuResources.h"

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_render.h>

namespace
{
/// 片元着色器，接口约定同 MapLayerCompositor：颜色在 locn0、纹理坐标在 locn1，texture(0) 是 SDL 绑的场景，
/// texture(1)、texture(2) 是缩到 1/4、1/16 的场景（虚化、光晕用）
const char * const lightShaderSource = R"LIGHTMSL(
#include <metal_stdlib>
using namespace metal;

struct Params
{
	float4 frame;  // xy：画面大小（逻辑像素）；z：地面后缘所在行；w：秒
	float4 place;  // xy：太阳的屏幕位置；z：地面平面像素在中间那行合多少屏幕像素；w：光晕
	float4 sun;    // rgb：阳光；w：光柱
	float4 shade;  // rgb：背光；w：冷暖分离
	float4 haze;   // rgb：远雾；w：雾量
	float4 extra;  // x：云影；y：暗角；z：远景虚化；w：近沿虚化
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

static inline float3 tent(texture2d<float> tex, sampler smp, float2 uv, float2 step)
{
	return 0.25 * (tex.sample(smp, uv + step * float2(-1, -1)).rgb + tex.sample(smp, uv + step * float2(1, -1)).rgb
		+ tex.sample(smp, uv + step * float2(-1, 1)).rgb + tex.sample(smp, uv + step * float2(1, 1)).rgb);
}

fragment main0_out main0(main0_in in [[stage_in]], constant Params & P [[buffer(0)]],
	texture2d<float> sceneTex [[texture(0)]], sampler sceneSmp [[sampler(0)]],
	texture2d<float> softTex [[texture(1)]], sampler softSmp [[sampler(1)]],
	texture2d<float> wideTex [[texture(2)]], sampler wideSmp [[sampler(2)]])
{
	float2 uv = in.uv;
	float2 pixel = uv * P.frame.xy;
	float horizon = P.frame.z;
	float time = P.frame.w;
	float3 color = sceneTex.sample(sceneSmp, uv).rgb;

	// 1. 景深：远景和画面最下沿略虚，中间打斗的地方始终清楚
	float3 soft = tent(softTex, softSmp, uv, 1.2 / float2(softTex.get_width(), softTex.get_height()));
	float far = (1.0 - smoothstep(horizon - 26.0, horizon + 6.0, pixel.y)) * P.extra.z;
	float near = smoothstep(P.frame.y - 16.0, P.frame.y, pixel.y) * P.extra.w;
	color = mix(color, soft, saturate(max(far, near)));

	// 2. 地面云影：按透视还原到地面上取噪声，近处大、远处扁
	float below = max(pixel.y - horizon, 0.0);
	float onGround = smoothstep(0.0, 40.0, below);
	float depth = 260.0 / (below + 190.0);
	float2 ground = float2((pixel.x - P.frame.x * 0.5) * depth, depth * 620.0) / max(P.place.z, 0.1);
	float2 wind = float2(time * 7.0, time * 1.5);
	float cloud = noise((ground + wind) / 190.0) * 0.65 + noise((ground + wind * 1.3) / 80.0 + 17.0) * 0.35;
	float lit = mix(1.0, smoothstep(0.34, 0.62, cloud), P.extra.x * onGround);
	color *= mix(P.shade.rgb, float3(1.0), lit);

	// 3. 迎光一侧暖、背光一侧冷；暗部偏冷、亮部偏暖
	float2 center = P.frame.xy * 0.5;
	float2 toSun = normalize(P.place.xy - center);
	float side = dot((pixel - center) / P.frame.xy, toSun) + 0.5;
	float lum = dot(color, float3(0.299, 0.587, 0.114));
	float warm = saturate(side * 0.75 + (lum - 0.45) * 0.6);
	color *= mix(float3(1.0), mix(P.shade.rgb, P.sun.rgb, warm), P.shade.w);

	// 4. 远处的雾：后缘最浓，往前几排淡掉
	float distant = 1.0 - smoothstep(-6.0, 150.0, pixel.y - horizon);
	float above = smoothstep(-120.0, 0.0, pixel.y - horizon);
	float drift = 0.75 + 0.5 * noise(float2(pixel.x / 210.0 - time * 0.03, pixel.y / 60.0));
	color = mix(color, P.haze.rgb, saturate(P.haze.w * distant * distant * (0.45 + 0.55 * above) * drift));

	// 5. 光柱：从太阳那一点散开，几道宽窄不一、慢慢变
	float2 ray = pixel - P.place.xy;
	float angle = atan2(ray.y, ray.x);
	float reach = length(ray) / P.frame.x;
	float shafts = noise(float2(angle * 6.0 + time * 0.03, 3.0)) * 0.72 + noise(float2(angle * 13.0 - time * 0.045, 9.0)) * 0.28;
	// 几乎垂直落下的那几道压掉：太阳正下方会成一条竖直的硬边
	shafts *= smoothstep(0.02, 0.30, ray.x / max(ray.y, 1.0));
	// 光柱在远景和场子后半截最显，到近处化进地面，不盖住前排的人
	shafts = smoothstep(0.26, 0.92, shafts) * smoothstep(1.15, 0.12, reach) * smoothstep(0.95, 0.25, uv.y);
	float3 glow = P.sun.rgb * shafts * P.sun.w;
	color += glow * (1.0 - 0.75 * saturate(color));

	// 6. 光晕
	float3 wide = tent(wideTex, wideSmp, uv, 1.0 / float2(wideTex.get_width(), wideTex.get_height()));
	float bright = smoothstep(0.62, 0.95, dot(wide, float3(0.299, 0.587, 0.114)));
	color += wide * bright * P.place.w * (1.0 - saturate(color));

	// 7. 暗角
	float2 q = (uv - 0.5) * float2(2.0, 1.8);
	color *= 1.0 - P.extra.y * smoothstep(0.75, 1.75, length(q));

	main0_out out;
	out.color = float4(saturate(color), 1.0);
	return out;
}
)LIGHTMSL";

struct LightUniforms
{
	float frame[4];
	float place[4];
	float sun[4];
	float shade[4];
	float haze[4];
	float extra[4];
};

/// 1/2、1/4、1/8、1/16：逐级线性缩小就是一次次 2×2 平均
constexpr size_t levelCount = 4;

/// 随渲染器一起重建；渲染器换过以后旧指针只丢掉，不释放（设备已经没了）
struct LightResources
{
	uint32_t generation = 0;
	bool unavailable = false;
	int width = 0;
	int height = 0;
	SDL_GPUShader * shader = nullptr;
	SDL_GPUSampler * sampler = nullptr;
	SDL_GPURenderState * state = nullptr;
	std::array<SDL_Texture *, levelCount> levels = {};
};

SDL_GPUDevice * deviceOf(SDL_Renderer * renderer)
{
	return static_cast<SDL_GPUDevice *>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
}

SDL_GPUTexture * gpuTextureOf(SDL_Texture * texture)
{
	return static_cast<SDL_GPUTexture *>(SDL_GetPointerProperty(SDL_GetTextureProperties(texture), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
}

bool prepare(LightResources & own, SDL_Renderer * renderer, SDL_Texture * scene)
{
	if(own.generation != GpuResources::get().generation())
	{
		own = LightResources();
		own.generation = GpuResources::get().generation();
	}
	if(own.unavailable)
		return false;

	SDL_GPUDevice * device = deviceOf(renderer);
	if(!device || !(SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL))
	{
		own.unavailable = true;
		return false;
	}

	if(!own.shader)
	{
		SDL_GPUShaderCreateInfo shaderInfo;
		SDL_zero(shaderInfo);
		shaderInfo.entrypoint = "main0";
		shaderInfo.format = SDL_GPU_SHADERFORMAT_MSL;
		shaderInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
		shaderInfo.num_uniform_buffers = 1;
		shaderInfo.num_samplers = 3;
		shaderInfo.code = reinterpret_cast<const Uint8 *>(lightShaderSource);
		shaderInfo.code_size = std::strlen(lightShaderSource);
		own.shader = SDL_CreateGPUShader(device, &shaderInfo);

		SDL_GPUSamplerCreateInfo samplerInfo;
		SDL_zero(samplerInfo);
		samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
		samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
		samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		own.sampler = SDL_CreateGPUSampler(device, &samplerInfo);
		if(!own.shader || !own.sampler)
		{
			logGlobal->error("Failed to set up the battle light shader: %s - drawing the battle scene without it", SDL_GetError());
			own.unavailable = true;
			return false;
		}
	}

	if(own.state && own.width == scene->w && own.height == scene->h)
		return true;

	if(own.state)
		SDL_DestroyGPURenderState(own.state);
	own.state = nullptr;
	int width = scene->w;
	int height = scene->h;
	for(SDL_Texture *& level : own.levels)
	{
		if(level)
			SDL_DestroyTexture(level);
		width = std::max(1, (width + 1) / 2);
		height = std::max(1, (height + 1) / 2);
		level = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, width, height);
		GpuResources::get().noteTextureCreated(level, TextureStatCategory::BATTLE);
		if(!level)
		{
			own.unavailable = true;
			return false;
		}
		SDL_SetTextureScaleMode(level, SDL_SCALEMODE_LINEAR);
		SDL_SetTextureBlendMode(level, SDL_BLENDMODE_NONE);
	}

	std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {};
	bindings[0].texture = gpuTextureOf(own.levels[1]);
	bindings[0].sampler = own.sampler;
	bindings[1].texture = gpuTextureOf(own.levels[3]);
	bindings[1].sampler = own.sampler;
	SDL_GPURenderStateCreateInfo stateInfo;
	SDL_zero(stateInfo);
	stateInfo.fragment_shader = own.shader;
	stateInfo.num_sampler_bindings = static_cast<Sint32>(bindings.size());
	stateInfo.sampler_bindings = bindings.data();
	own.state = SDL_CreateGPURenderState(renderer, &stateInfo);
	if(!own.state)
	{
		logGlobal->error("Failed to create the battle light render state: %s - drawing the battle scene without it", SDL_GetError());
		own.unavailable = true;
		return false;
	}
	own.width = scene->w;
	own.height = scene->h;
	return true;
}
}

bool drawBattleLight(SDL_Renderer * renderer, SDL_Texture * scene, const SDL_FRect & target, const CanvasSceneLight & light, float pixelsPerPoint)
{
	static LightResources own;
	if(!prepare(own, renderer, scene))
		return false;

	// 逐级缩小。目标虽然整张都会盖满，仍要先清（SDL 才能换一块新纹理画，不必等上一帧读完，见 MapLayerCompositor::renderFrame）
	SDL_Texture * output = SDL_GetRenderTarget(renderer);
	SDL_SetTextureScaleMode(scene, SDL_SCALEMODE_LINEAR);
	SDL_SetTextureBlendMode(scene, SDL_BLENDMODE_NONE);
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
	SDL_Texture * source = scene;
	for(SDL_Texture * level : own.levels)
	{
		SDL_SetRenderTarget(renderer, level);
		SDL_RenderClear(renderer);
		SDL_RenderTexture(renderer, source, nullptr, nullptr);
		source = level;
	}
	SDL_SetRenderTarget(renderer, output);

	const LightUniforms uniforms = {
		{scene->w / pixelsPerPoint, scene->h / pixelsPerPoint, light.horizon, light.time},
		{light.sunX, light.sunY, light.groundScale, light.bloom},
		{light.sun[0], light.sun[1], light.sun[2], light.beams},
		{light.shade[0], light.shade[1], light.shade[2], light.grade},
		{light.haze[0], light.haze[1], light.haze[2], light.hazeAmount},
		{light.clouds, light.vignette, light.blurFar, light.blurNear}
	};
	SDL_SetGPURenderStateFragmentUniforms(own.state, 0, &uniforms, sizeof(uniforms));
	SDL_SetGPURenderState(renderer, own.state);
	const bool drawn = SDL_RenderTexture(renderer, scene, nullptr, &target);
	SDL_SetGPURenderState(renderer, nullptr);
	return drawn;
}
