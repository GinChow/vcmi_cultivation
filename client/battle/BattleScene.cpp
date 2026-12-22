/*
 * BattleScene.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleScene.h"

#include "BattleRenderer.h"

#include "../GameEngine.h"
#include "render/Canvas.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"

#include "../../lib/GameConstants.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"

#include <numbers>

#include <tbb/parallel_invoke.h>

namespace
{
/// 配置里的屏幕坐标（远景、镜头中心行）都按这个大小写
const Point referenceScreen(1067, 600);
/// 平面战场可站格子（第 1～15 列、11 行）的中心
constexpr float fieldCenterX = 388.0f;
constexpr float fieldCenterY = 322.0f;
/// 平面战场的行距是 42，格宽 44 的正六角该是 38.1：还原成正六角再投影，格子才不会前后拉长
constexpr float rowScale = 38.1f / 42.0f;
/// 格子层的平面范围：最右下一格到 (785, 558)
const Rect overlayArea(0, 0, 800, 566);
/// 随风弯的景物切成多少格
constexpr int bendColumns = 8;
constexpr int bendRows = 12;
/// 远景里树所在层的网格边长
constexpr int layerCell = 8;
constexpr int firstRowTop = 86;
constexpr int rowStep = 42;

float number(const JsonNode & node, float fallback)
{
	return node.isNumber() ? static_cast<float>(node.Float()) : fallback;
}

/// 按网格画的图不走界面倍数那套，直接用 3 倍大图
const std::string fineFolder = "Data3x/";

ImagePath fineTexture(const JsonNode & node)
{
	return ImagePath::builtin(fineFolder + node.String());
}

/// 障碍物的图名里有没有名单上的哪一个
bool listed(const std::vector<std::string> & names, const std::string & image)
{
	const std::string upper = boost::to_upper_copy(image);
	return std::any_of(names.begin(), names.end(), [&upper](const std::string & name) { return boost::contains(upper, name); });
}

/// 障碍物图名里最后一段：cultivation/obstacles-ink/ObFFs00.json → OBFFS00
std::string obstacleStem(const std::string & image)
{
	const size_t from = image.find_last_of('/') + 1; // 没有斜杠时 npos + 1 正好是 0
	return boost::to_upper_copy(image.substr(from, image.find('.', from) - from));
}

/// 图上一点套上变换落在哪
void place(CanvasMeshVertex & vertex, const CanvasImageTransform & to, float x, float y)
{
	vertex.x = to.xx * x + to.xy * y + to.x0;
	vertex.y = to.yx * x + to.yy * y + to.y0;
}

std::vector<int> gridIndices(int columns, int rows)
{
	std::vector<int> indices;
	for(int r = 0; r < rows; ++r)
	{
		for(int c = 0; c < columns; ++c)
		{
			const int corner = r * (columns + 1) + c;
			for(int offset : {0, 1, columns + 2, 0, columns + 2, columns + 1})
				indices.push_back(corner + offset);
		}
	}
	return indices;
}

void readColor(const JsonNode & node, float (&color)[3])
{
	for(size_t i = 0; i < 3 && i < node.Vector().size(); ++i)
		color[i] = static_cast<float>(node.Vector()[i].Float());
}
}

/// 全部场景的配置，读一次就留着（换模组要重开游戏，不会过期）
static const JsonNode & sceneConfigs()
{
	static const JsonNode configs = []()
	{
		const auto path = JsonPath::builtin("config/battleScenes.json");
		return CResourceHandler::get()->existsResource(path) ? JsonNode(path) : JsonNode();
	}();
	return configs;
}

static const JsonNode * findScene(const ImagePath & battlefield)
{
	if(!battlefield.empty())
		for(const auto & entry : sceneConfigs().Struct())
			if(ImagePath::builtin(entry.first) == battlefield)
				return &entry.second;
	return nullptr;
}

bool BattleScene::exists(const ImagePath & battlefield)
{
	return findScene(battlefield) != nullptr;
}

std::unique_ptr<BattleScene> BattleScene::create(const ImagePath & battlefield, const Point & screenSize)
{
	const JsonNode * config = findScene(battlefield);
	if(!config)
		return nullptr;

	std::unique_ptr<BattleScene> result(new BattleScene(*config, screenSize));
	logGlobal->info("2.5D battle scene '%s' ready: %d backdrop layers, %d props", battlefield.getOriginalName(), result->layers.size(), result->props.size());
	return result;
}

/// prepare 替下一场备好的网格贴图里，不属于战场本身的那些（障碍物、护山大阵）。场景建好以前别放掉
static std::set<ImagePath> preparedMeshes;

/// 护山大阵的配置里到处是图名，整个翻一遍
static void collectImages(const JsonNode & node, std::vector<ImagePath> & plain, std::set<ImagePath> & meshes)
{
	if(node.isString() && node.String().find('/') != std::string::npos)
	{
		plain.push_back(ImagePath::fromJson(node));
		meshes.insert(fineTexture(node));
	}
	else if(node.isVector())
		for(const auto & item : node.Vector())
			collectImages(item, plain, meshes);
	else if(node.isStruct())
		for(const auto & item : node.Struct())
			collectImages(item.second, plain, meshes);
}

void BattleScene::prepare(const ImagePath & battlefield, const std::vector<std::string> & obstacleImages)
{
	const JsonNode * config = findScene(battlefield);
	if(!config)
		return;

	preparedMeshes.clear();
	for(const auto & image : obstacleImages)
	{
		const auto path = JsonPath::builtin("config/battleObstacles/" + obstacleStem(image) + ".json");
		if(!CResourceHandler::get()->existsResource(path))
			continue;
		const JsonNode obstacle(path);
		for(const auto & part : obstacle["parts"].Vector())
			preparedMeshes.insert(fineTexture(part["image"]));
	}
	std::vector<ImagePath> siegeImages;
	collectImages((*config)["siege"], siegeImages, preparedMeshes);
	std::vector<ImageLocator> plain;
	for(const auto & image : siegeImages)
		if(CResourceHandler::get()->existsResource(image.addPrefix("DATA/")) || CResourceHandler::get()->existsResource(image.addPrefix("SPRITES/"))) // 光幕那几张只有大图
			plain.emplace_back(image, EImageBlitMode::SIMPLE);
	ENGINE->renderHandler().keepImages("battleSiege", plain); // 野战时是空的，正好把上一场攻城的放掉
	preload(*config, preparedMeshes);
}

std::set<ImagePath> BattleScene::preload(const JsonNode & config, const std::set<ImagePath> & extraMeshes)
{
	std::set<ImagePath> meshImages;
	std::vector<ImageLocator> images;
	const auto addImage = [&images](const JsonNode & node)
	{
		if(node.isString())
			images.emplace_back(ImagePath::fromJson(node), EImageBlitMode::SIMPLE);
	};

	meshImages.insert(ImagePath::fromJson(config["ground"]["image"]));
	for(const auto & node : config["backdrop"].Vector())
	{
		addImage(node["image"]);
		if(!node["trees"].Vector().empty() || node["flow"].isStruct())
			meshImages.insert(fineTexture(node["image"]));
	}
	for(const auto & node : config["props"].Vector())
	{
		addImage(node["image"]);
		if(node["wind"].isStruct())
			meshImages.insert(fineTexture(node["image"]));
		if(node["ember"].isString())
			meshImages.insert(fineTexture(node["ember"]));
	}
	addImage(config["shadow"]["contact"]);

	std::set<ImagePath> needed = meshImages;
	needed.insert(extraMeshes.begin(), extraMeshes.end());
	Canvas::releaseMeshTextures(fineFolder, needed); // 上一场留着的，换了战场就放掉
	tbb::parallel_invoke(
		[&images]() { ENGINE->renderHandler().keepImages("battleScene", images); },
		[&needed]() { Canvas::prepareMeshTextures(needed); });
	return meshImages;
}

BattleScene::BattleScene(const JsonNode & config, const Point & screenSize):
	screen(screenSize)
{
	meshImages = preload(config, preparedMeshes);
	preparedMeshes.clear();

	const float scale = std::min(static_cast<float>(screen.x) / referenceScreen.x, static_cast<float>(screen.y) / referenceScreen.y);

	// 相机：俯角、前后排大小比（最前一排 ÷ 最后一排）、中间那行的倍数、中间那行离屏幕底多远
	const auto & camera = config["camera"];
	const float pitch = number(camera["pitch"], 50) * std::numbers::pi_v<float> / 180.0f;
	const float ratio = number(camera["ratio"], 1.38f);
	sine = std::sin(pitch);
	cosine = std::cos(pitch);
	distance = 216.0f * cosine * (ratio + 1) / (ratio - 1);
	zoom = number(camera["zoom"], 1.06f) * scale;
	centerRow = static_cast<float>(screen.y) - (referenceScreen.y - number(camera["centerRow"], 378)) * scale;
	centerColumn = screen.x / 2.0f + number(camera["shiftX"], 0) * scale;
	badgeLean = number(camera["badgeLean"], 0.05);

	const auto & groundConfig = config["ground"];
	groundImage = ImagePath::fromJson(groundConfig["image"]);
	const auto & area = groundConfig["area"].Vector();
	if(area.size() == 4)
		groundArea = Rect(area[0].Integer(), area[1].Integer(), area[2].Integer(), area[3].Integer());
	buildMesh(groundArea, number(groundConfig["fade"], 0), groundVertices, groundIndices);
	buildMesh(overlayArea, 0, overlayVertices, overlayIndices);

	backdropScale = std::max(static_cast<float>(screen.x) / referenceScreen.x, scale);
	bendIndices = gridIndices(bendColumns, bendRows);
	for(const auto & node : config["backdrop"].Vector())
	{
		Layer layer;
		layer.image = ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["image"]), EImageBlitMode::SIMPLE);
		if(layer.image)
			layer.size = layer.image->dimensions();
		layer.x = number(node["x"], 0);
		layer.y = number(node["y"], 0);
		layer.drift = number(node["drift"], 0);
		layer.alpha = static_cast<uint8_t>(255 * number(node["alpha"], 1));
		if(layer.image && !node["trees"].Vector().empty())
		{
			layer.texture = fineTexture(node["image"]);
			readTrees(node["trees"], layer);
		}
		else if(layer.image && node["flow"].isStruct())
		{
			layer.texture = fineTexture(node["image"]);
			readFlow(node["flow"], layer);
		}
		layers.push_back(std::move(layer));
	}

	for(const auto & node : config["props"].Vector())
	{
		Prop prop;
		prop.image = ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["image"]), EImageBlitMode::SIMPLE);
		prop.x = number(node["x"], 0);
		prop.y = number(node["y"], 0);
		prop.scale = number(node["scale"], 1);
		prop.shadow = !node["shadow"].isBool() || node["shadow"].Bool();
		prop.alpha = static_cast<uint8_t>(255 * number(node["alpha"], 1));
		if(node["wind"].isStruct())
		{
			prop.texture = fineTexture(node["image"]);
			prop.wind = readWind(node["wind"], prop.x * 0.73f + prop.y * 1.31f);
		}
		if(node["ember"].isString())
		{
			prop.ember = fineTexture(node["ember"]);
			prop.emberGlow = number(node["emberGlow"], 0.35f);
		}
		props.push_back(prop);
	}
	std::stable_sort(props.begin(), props.end(), [](const Prop & left, const Prop & right) { return left.y < right.y; });

	for(const auto & node : config["flatObstacles"].Vector())
		flatObstacles.push_back(boost::to_upper_copy(node.String()));
	for(const auto & node : config["standingObstacles"].Vector())
		standingObstacles.push_back(boost::to_upper_copy(node.String()));

	siege = config["siege"];

	const auto & shadow = config["shadow"];
	shadowRight = number(shadow["right"], shadowRight);
	shadowAway = number(shadow["away"], shadowAway);
	shadowAlpha = number(shadow["alpha"], shadowAlpha);
	if(!shadow["contact"].isNull())
		contact = ENGINE->renderHandler().loadImage(ImagePath::fromJson(shadow["contact"]), EImageBlitMode::SIMPLE);

	const auto & lightConfig = config["light"];
	light.enabled = lightConfig.isStruct();
	float horizonFactor = 1;
	row(static_cast<float>(groundArea.y), light.horizon, horizonFactor);
	light.groundScale = zoom;
	if(light.enabled)
	{
		const auto & sun = lightConfig["sunPosition"].Vector();
		if(sun.size() == 2)
		{
			light.sunX = screen.x * static_cast<float>(sun[0].Float());
			light.sunY = screen.y * static_cast<float>(sun[1].Float());
		}
		readColor(lightConfig["sun"], light.sun);
		readColor(lightConfig["shade"], light.shade);
		readColor(lightConfig["haze"], light.haze);
		light.hazeAmount = number(lightConfig["hazeAmount"], 0);
		light.beams = number(lightConfig["beams"], 0);
		light.clouds = number(lightConfig["clouds"], 0);
		light.bloom = number(lightConfig["bloom"], 0);
		light.vignette = number(lightConfig["vignette"], 0);
		light.grade = number(lightConfig["grade"], 0);
		light.blurFar = number(lightConfig["blurFar"], 0);
		light.blurNear = number(lightConfig["blurNear"], 0);
	}
}

BattleScene::~BattleScene()
{
	// 障碍物、攻城大阵的网格贴图只有这一场用，不放掉就会一场场攒在显存里；战场自己的图留到换战场
	Canvas::releaseMeshTextures(fineFolder, meshImages);
}

void BattleScene::row(float y, float & screenY, float & factor) const
{
	const float depth = (fieldCenterY - y) * rowScale; // 从中间那行往远处走了多少
	factor = zoom * distance / (distance + depth * cosine);
	screenY = centerRow - depth * sine * factor;
}

void BattleScene::buildMesh(const Rect & area, float fade, std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices) const
{
	constexpr int columns = 24;
	constexpr int rows = 32;
	for(int r = 0; r <= rows; ++r)
	{
		const float v = static_cast<float>(r) / rows;
		float screenY = 0;
		float factor = 1;
		row(area.y + area.h * v, screenY, factor);
		for(int c = 0; c <= columns; ++c)
		{
			const float u = static_cast<float>(c) / columns;
			CanvasMeshVertex vertex;
			vertex.x = centerColumn + (area.x + area.w * u - fieldCenterX) * factor;
			vertex.y = screenY;
			vertex.u = u;
			vertex.v = v;
			vertex.alpha = fade > 0 ? std::clamp(area.h * v / fade, 0.0f, 1.0f) : 1.0f;
			vertices.push_back(vertex);
		}
	}
	indices = gridIndices(columns, rows);
}

Point BattleScene::toScreen(const Point & flat) const
{
	return onBillboard(flat, static_cast<float>(flat.y));
}

Point BattleScene::badgeAnchor(const Point & flat) const
{
	const Point at = toScreen(flat);
	return Point(at.x + static_cast<int>(std::lround((centerColumn + shake.x - at.x) * badgeLean)), at.y);
}

Point BattleScene::onBillboard(const Point & flat, float footY) const
{
	const CanvasImageTransform to = billboard(footY);
	return Point(std::lround(to.xx * flat.x + to.x0), std::lround(to.yy * flat.y + to.y0));
}

Rect BattleScene::toScreen(const Rect & flat) const
{
	// 前边比后边宽，左右以前边为准
	const Point backLeft = toScreen(flat.topLeft());
	const Point backRight = toScreen(flat.topRight());
	const Point frontLeft = toScreen(flat.bottomLeft());
	const Point frontRight = toScreen(flat.bottomRight());
	const int left = std::min(backLeft.x, frontLeft.x);
	const int right = std::max(backRight.x, frontRight.x);
	return Rect(left, backLeft.y, right - left, frontLeft.y - backLeft.y);
}

Point BattleScene::toFlat(const Point & position) const
{
	const float up = centerRow + shake.y - position.y;
	const float reach = sine * zoom * distance - up * cosine;
	if(reach <= 1.0f)
		return Point(-10000, -10000);
	const float depth = up * distance / reach;
	const float factor = zoom * distance / (distance + depth * cosine);
	if(factor <= 0.01f)
		return Point(-10000, -10000);
	return Point(std::lround(fieldCenterX + (position.x - shake.x - centerColumn) / factor), std::lround(fieldCenterY - depth / rowScale));
}

CanvasImageTransform BattleScene::billboard(float footY) const
{
	float screenY = 0;
	float factor = 1;
	row(footY, screenY, factor);
	CanvasImageTransform result;
	result.xx = factor;
	result.yy = factor;
	result.x0 = centerColumn - fieldCenterX * factor + shake.x;
	result.y0 = screenY - footY * factor + shake.y;
	return result;
}

CanvasImageTransform BattleScene::shadow(float footY) const
{
	// 立牌上高 h 的一点，影子落在地面往右 h·shadowRight、往远处 h·shadowAway；h = footY − y
	const CanvasImageTransform upright = billboard(footY);
	const float factor = upright.xx;
	const float footRow = upright.yy * footY + upright.y0;
	CanvasImageTransform result;
	result.silhouette = true;
	result.xx = factor;
	result.xy = -factor * shadowRight;
	result.x0 = upright.x0 + factor * shadowRight * footY;
	result.yx = 0;
	result.yy = factor * shadowAway * sine;
	result.y0 = footRow - result.yy * footY;
	// 影子画布是半尺寸的
	for(float * value : {&result.xx, &result.xy, &result.x0, &result.yx, &result.yy, &result.y0})
		*value *= 0.5f;
	return result;
}

bool BattleScene::liesOnGround(const std::string & obstacleImage) const
{
	return listed(flatObstacles, obstacleImage);
}

bool BattleScene::standsTall(const std::string & obstacleImage) const
{
	return listed(standingObstacles, obstacleImage);
}

void BattleScene::tick(uint32_t msPassed)
{
	seconds += msPassed / 1000.0f;
}

Canvas & BattleScene::groundCanvas()
{
	if(!ground)
		ground = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(overlayArea.bottomRight()));
	return *ground;
}

Canvas & BattleScene::shadowCanvas()
{
	if(!shadows)
		shadows = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas((screen + Point(1, 1)) / 2));
	return *shadows;
}

Canvas & BattleScene::sceneCanvas()
{
	if(!scene)
		scene = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(screen));
	return *scene;
}

void BattleScene::paintBackdrop()
{
	Canvas & canvas = sceneCanvas();
	canvas.clear(ColorRGBA(0, 0, 0, 255));

	for(const Layer & layer : layers)
		if(layer.image)
			paintLayer(canvas, layer);
}

void BattleScene::paintGround()
{
	sceneCanvas().drawMesh(groundImage, CanvasMeshBlend::NORMAL, groundVertices, groundIndices, shake, 255);
}

void BattleScene::paintLayer(Canvas & canvas, const Layer & layer) const
{
	// 远景按后缘对齐：参考屏幕上后缘那一行的位置（配置里 y 以它为 0，往上为负）
	const float width = layer.image->width() * backdropScale;
	float left = layer.x * backdropScale + (screen.x - referenceScreen.x * backdropScale) / 2;
	if(layer.drift != 0)
	{
		const float span = screen.x + width;
		left = std::fmod(left + layer.drift * backdropScale * seconds + width, span);
		left = (left < 0 ? left + span : left) - width;
	}
	const float top = light.horizon + layer.y * backdropScale;

	CanvasImageTransform transform;
	transform.xx = backdropScale;
	transform.yy = backdropScale;
	transform.x0 = left;
	transform.y0 = top;

	if(!layer.flow.nodes.empty())
	{
		paintFlow(canvas, layer, transform, shake, 0, layer.alpha);
		return;
	}

	if(!layer.trees.empty())
	{
		std::vector<CanvasMeshVertex> vertices = layer.vertices;
		for(const Tree & tree : layer.trees)
		{
			const float bent = tree.wind.amplitude * lean(tree.wind, tree.x, 0);
			const float force = tree.wind.bob * (0.3f + 0.7f * gust(tree.x));
			const float leftTip = force * std::sin(seconds * tree.wind.rate * 1.7f + tree.wind.phase);
			const float rightTip = force * std::sin(seconds * tree.wind.rate * 1.5f + tree.wind.phase * 1.9f + 2.0f);
			for(const Tree::Pull & pull : tree.pulls)
			{
				vertices[pull.vertex].x += bent * pull.lean;
				vertices[pull.vertex].y += pull.bob < 0 ? -pull.bob * leftTip : pull.bob * rightTip;
			}
		}
		for(CanvasMeshVertex & vertex : vertices)
		{
			vertex.x = left + vertex.x * backdropScale;
			vertex.y = top + vertex.y * backdropScale;
		}
		canvas.drawMesh(layer.texture, CanvasMeshBlend::NORMAL, vertices, layer.indices, shake, layer.alpha);
		return;
	}

	transform.x0 += shake.x;
	transform.y0 += shake.y;
	CanvasImageTransformGuard guard(canvas, transform);
	layer.image->setAlpha(layer.alpha);
	canvas.draw(layer.image, Point(0, 0));
}

void BattleScene::paintFlow(Canvas & canvas, const Layer & layer, const CanvasImageTransform & to, const Point & offset, float at, uint8_t alpha) const
{
	const Flow & flow = layer.flow;
	const float width = layer.size.x;
	const float height = layer.size.y;
	const float early = at * 0.013f;
	constexpr float turn = 2 * std::numbers::pi_v<float>;

	std::vector<CanvasMeshVertex> vertices(flow.nodes.size());
	for(const float half : {0.0f, 0.5f})
	{
		for(size_t i = 0; i < flow.nodes.size(); ++i)
		{
			const Flow::Node & node = flow.nodes[i];
			const float walked = seconds / flow.period + node.late + half + early;
			const float phase = walked - std::floor(walked);
			// 小图不动、取色的位置往上游挪，看起来就是颜色往下游走。越过图边会从另一头绕回来，所以夹住
			CanvasMeshVertex & vertex = vertices[i];
			place(vertex, to, node.x, node.y);
			vertex.u = std::clamp((node.x - node.pushX * (phase - 0.5f)) / width, 0.0f, 1.0f);
			vertex.v = std::clamp((node.y - node.pushY * (phase - 0.5f)) / height, 0.0f, 1.0f);
			vertex.alpha = std::min(1.0f, 1.5f * (1 - std::abs(2 * phase - 1)));

			const float wave = turn * (node.along - seconds * flow.speed) / flow.pitch;
			const float beat = 0.6f * std::sin(wave + 4 * node.late) + 0.4f * std::sin(wave * 0.37f + seconds * 1.9f + 7 * node.late);
			vertex.shade = 1 + flow.glow * node.heat * beat;
		}
		canvas.drawMesh(layer.texture, CanvasMeshBlend::NORMAL, vertices, layer.indices, offset, alpha);
	}
}

void BattleScene::paintSwell(Canvas & canvas, const Layer & layer, const CanvasImageTransform & to, float at, float shade, uint8_t alpha) const
{
	const Swell & swell = layer.swell;
	const float time = seconds * swell.rate + at * 0.031f;

	std::vector<CanvasMeshVertex> vertices(swell.nodes.size());
	for(size_t i = 0; i < swell.nodes.size(); ++i)
	{
		const Swell::Node & node = swell.nodes[i];
		// 两道长短不同的波叠着走，左右和上下不同步，格点就绕着小圈，不会来回直着抖
		const float across = 0.7f * std::sin(time - node.late) + 0.3f * std::sin(2.3f * time - 1.7f * node.late + 1.3f);
		const float along = 0.7f * std::sin(0.8f * time - 1.1f * node.late + 2.0f) + 0.3f * std::sin(1.9f * time - 0.6f * node.late);
		float x = node.x + node.swayX * across;
		if(node.lean != 0)
			x += node.lean * lean(swell.wind, at + node.x, node.late);
		CanvasMeshVertex & vertex = vertices[i];
		place(vertex, to, x, node.y + node.swayY * along);
		vertex.u = node.x / layer.size.x;
		vertex.v = node.y / layer.size.y;
		vertex.shade = shade * (1 + swell.glow * node.heat * along);
	}
	canvas.drawMesh(layer.texture, CanvasMeshBlend::NORMAL, vertices, layer.indices, Point(0, 0), alpha);
}

void BattleScene::paintFrames(Canvas & canvas, const Layer & layer, const CanvasImageTransform & to, float at, uint8_t alpha) const
{
	const Frames & frames = layer.frames;
	// 同样的火石各从不同的一张起，不会几堆火一起窜
	const int turn = static_cast<int>(std::floor(seconds * frames.rate + at * 0.37f)) % frames.count;
	const int shown = turn < 0 ? turn + frames.count : turn; // 靠左边画的障碍物 at 可能是负的
	const float left = static_cast<float>(shown % frames.columns * frames.cell.x + 1) / frames.sheet.x;
	const float top = static_cast<float>(shown / frames.columns * frames.cell.y + 1) / frames.sheet.y;
	const float wide = static_cast<float>(frames.cell.x - 2) / frames.sheet.x;
	const float high = static_cast<float>(frames.cell.y - 2) / frames.sheet.y;

	std::vector<CanvasMeshVertex> vertices(4);
	for(int i = 0; i < 4; ++i)
	{
		const int right = i % 2;
		const int bottom = i / 2;
		place(vertices[i], to, static_cast<float>(layer.size.x * right), static_cast<float>(layer.size.y * bottom));
		vertices[i].u = left + wide * right;
		vertices[i].v = top + high * bottom;
	}
	canvas.drawMesh(layer.texture, CanvasMeshBlend::NORMAL, vertices, layer.indices, Point(0, 0), alpha);
}

const std::vector<BattleScene::Layer> & BattleScene::motion(const std::string & obstacleImage) const
{
	const std::string stem = obstacleStem(obstacleImage);
	const auto found = motions.find(stem);
	if(found != motions.end())
		return found->second;

	std::vector<Layer> & parts = motions[stem];
	const auto path = JsonPath::builtin("config/battleObstacles/" + stem + ".json");
	if(!CResourceHandler::get()->existsResource(path))
		return parts;

	const JsonNode config(path);
	for(const auto & node : config["parts"].Vector())
	{
		Layer layer;
		layer.texture = fineTexture(node["image"]);
		const auto & size = node["size"].Vector();
		if(size.size() != 2)
			continue;
		layer.size = Point(size[0].Integer(), size[1].Integer());
		layer.x = number(node["x"], 0);
		layer.y = number(node["y"], 0);
		if(node["flow"].isStruct())
			readFlow(node["flow"], layer);
		else if(node["frames"].isStruct())
			readFrames(node["frames"], layer);
		else
			readSwell(node["swell"], layer);
		parts.push_back(std::move(layer));
	}
	logGlobal->info("2.5D battle scene: obstacle '%s' moves in %d parts", stem, parts.size());
	return parts;
}

bool BattleScene::hasMotion(const std::string & obstacleImage) const
{
	return !motion(obstacleImage).empty();
}

void BattleScene::paintMotion(Canvas & canvas, const std::string & obstacleImage, const CanvasImageTransform & to, float at, uint8_t alpha) const
{
	for(const Layer & part : motion(obstacleImage))
	{
		CanvasImageTransform placed = to;
		placed.x0 += to.xx * part.x + to.xy * part.y;
		placed.y0 += to.yx * part.x + to.yy * part.y;
		if(!part.flow.nodes.empty())
			paintFlow(canvas, part, placed, Point(0, 0), at, alpha);
		else if(part.frames.count > 0)
			paintFrames(canvas, part, placed, at + part.x, alpha);
		else
			paintSwell(canvas, part, placed, at + part.x, 1, alpha);
	}
}

void BattleScene::paintMotionShadow(Canvas & canvas, const std::string & obstacleImage, const CanvasImageTransform & to, float at) const
{
	const auto & parts = motion(obstacleImage);
	if(!parts.empty())
		paintSwell(canvas, parts.front(), to, at, 0, 255);
}

BattleScene::Wind BattleScene::readWind(const JsonNode & config, float phase)
{
	Wind wind;
	wind.amplitude = number(config["amplitude"], 0);
	wind.bob = number(config["bob"], 0);
	wind.stem = number(config["stem"], 0);
	wind.rate = number(config["rate"], 1);
	wind.ripple = number(config["ripple"], 0);
	wind.phase = phase;
	return wind;
}

void BattleScene::readFlow(const JsonNode & config, Layer & layer) const
{
	const int columns = std::max(1, static_cast<int>(config["columns"].Integer()));
	const int rows = std::max(1, static_cast<int>(config["rows"].Integer()));
	const auto & points = config["points"].Vector(); // 每个格点五个数：推多远（横、竖）、晚几成、沿流向多远、明暗份量
	const size_t count = static_cast<size_t>(columns + 1) * (rows + 1);
	if(points.size() != count * 5)
	{
		logGlobal->warn("2.5D battle scene: flow of '%s' needs %d numbers, got %d", layer.texture.getOriginalName(), count * 5, points.size());
		return;
	}

	Flow & flow = layer.flow;
	flow.period = std::max(0.1f, number(config["period"], flow.period));
	flow.glow = number(config["glow"], 0);
	flow.pitch = std::max(1.0f, number(config["pitch"], flow.pitch));
	flow.speed = number(config["speed"], 0);
	for(size_t i = 0; i < count; ++i)
	{
		const auto value = [&](size_t offset) { return static_cast<float>(points[i * 5 + offset].Float()); };
		Flow::Node node;
		node.x = static_cast<float>(layer.size.x) * (i % (columns + 1)) / columns;
		node.y = static_cast<float>(layer.size.y) * (i / (columns + 1)) / rows;
		node.pushX = value(0);
		node.pushY = value(1);
		node.late = value(2);
		node.along = value(3);
		node.heat = value(4);
		flow.nodes.push_back(node);
	}
	layer.indices = gridIndices(columns, rows);
}

void BattleScene::readFrames(const JsonNode & config, Layer & layer) const
{
	const auto pair = [&config](const std::string & name) { const auto & value = config[name].Vector(); return value.size() == 2 ? Point(value[0].Integer(), value[1].Integer()) : Point(0, 0); };
	Frames & frames = layer.frames;
	frames.columns = std::max(1, static_cast<int>(config["columns"].Integer()));
	frames.rate = number(config["rate"], frames.rate);
	frames.cell = pair("cell");
	frames.sheet = pair("sheet");
	if(frames.cell.x > 2 && frames.cell.y > 2 && frames.sheet.x > 0 && frames.sheet.y > 0)
		frames.count = static_cast<int>(config["count"].Integer());
	else
		logGlobal->warn("2.5D battle scene: frames of '%s' have no usable cell or sheet size", layer.texture.getOriginalName());
	layer.indices = gridIndices(1, 1);
}

void BattleScene::readSwell(const JsonNode & config, Layer & layer) const
{
	const int columns = std::max(1, static_cast<int>(config["columns"].Integer()));
	const int rows = std::max(1, static_cast<int>(config["rows"].Integer()));
	const auto & points = config["points"].Vector(); // 每个格点五个数：风推多少、左右涌、上下涌、晚多少、明暗份量；不写就是不动的本体
	const size_t count = static_cast<size_t>(columns + 1) * (rows + 1);
	const bool still = points.size() != count * 5;
	if(still && !points.empty())
		logGlobal->warn("2.5D battle scene: swell of '%s' needs %d numbers, got %d", layer.texture.getOriginalName(), count * 5, points.size());

	Swell & swell = layer.swell;
	swell.rate = number(config["rate"], swell.rate);
	swell.glow = number(config["glow"], 0);
	swell.wind.rate = number(config["wind"], swell.wind.rate);
	swell.wind.ripple = 1;
	for(size_t i = 0; i < count; ++i)
	{
		const auto value = [&](size_t offset) { return still ? 0.0f : static_cast<float>(points[i * 5 + offset].Float()); };
		Swell::Node node;
		node.x = static_cast<float>(layer.size.x) * (i % (columns + 1)) / columns;
		node.y = static_cast<float>(layer.size.y) * (i / (columns + 1)) / rows;
		node.lean = value(0);
		node.swayX = value(1);
		node.swayY = value(2);
		node.late = value(3);
		node.heat = value(4);
		swell.nodes.push_back(node);
	}
	layer.indices = gridIndices(columns, rows);
}

void BattleScene::readTrees(const JsonNode & config, Layer & layer) const
{
	const Point size = layer.image->dimensions();
	const int columns = std::max(1, size.x / layerCell);
	const int rows = std::max(1, size.y / layerCell);
	for(int r = 0; r <= rows; ++r)
	{
		for(int c = 0; c <= columns; ++c)
		{
			CanvasMeshVertex vertex;
			vertex.u = static_cast<float>(c) / columns;
			vertex.v = static_cast<float>(r) / rows;
			vertex.x = size.x * vertex.u;
			vertex.y = size.y * vertex.v;
			layer.vertices.push_back(vertex);
		}
	}
	layer.indices = gridIndices(columns, rows);

	// 每棵树：root 根部，crown 树冠椭圆（中心、半宽、半高）。圈里份量满、圈边淡到 0；越高越多
	std::vector<float> covered(layer.vertices.size(), 0);
	for(const auto & node : config.Vector())
	{
		const auto & root = node["root"].Vector();
		const auto & crown = node["crown"].Vector();
		if(root.size() != 2 || crown.size() != 4)
			continue;
		const float rootX = root[0].Float();
		const float rootY = root[1].Float();
		const float centerX = crown[0].Float();
		const float centerY = crown[1].Float();
		const float halfWidth = crown[2].Float();
		const float halfHeight = crown[3].Float();

		Tree tree;
		tree.wind = readWind(node["wind"], rootX * 0.37f);
		tree.x = rootX;
		for(size_t i = 0; i < layer.vertices.size(); ++i)
		{
			const CanvasMeshVertex & vertex = layer.vertices[i];
			const float away = std::hypot((vertex.x - centerX) / halfWidth, (vertex.y - centerY) / halfHeight);
			const float height = std::clamp((rootY - vertex.y) / (rootY - centerY + halfHeight), 0.0f, 1.0f);
			float weight = std::clamp((1.35f - away) / 0.45f, 0.0f, 1.0f);
			weight = std::min(weight * weight * (3 - 2 * weight), 1.0f - covered[i]); // 两棵树叠着的地方归先写的
			if(weight <= 0 || height <= 0)
				continue;
			covered[i] += weight;
			const float side = std::clamp((vertex.x - rootX) / halfWidth, -1.2f, 1.2f);
			tree.pulls.push_back({static_cast<int>(i), weight * std::pow(height, 1.6f), weight * height * side * std::abs(side)});
		}
		layer.trees.push_back(std::move(tree));
	}
}

float BattleScene::gust(float x) const
{
	const float at = seconds * 0.55f - x / 260.0f;
	return std::clamp(0.45f + 0.30f * std::sin(at) + 0.25f * std::sin(at * 2.3f + 1.7f), 0.0f, 1.0f);
}

float BattleScene::lean(const Wind & wind, float x, float along) const
{
	const float force = gust(x);
	const float beat = seconds * wind.rate + wind.phase + along * wind.ripple;
	return 0.5f * force + (0.2f + 0.4f * force) * (0.8f * std::sin(beat) + 0.2f * std::sin(beat * 2.1f + 0.9f));
}

std::vector<CanvasMeshVertex> BattleScene::bend(const Prop & prop, const CanvasImageTransform & to, float shade) const
{
	const float width = prop.image->width();
	const float height = prop.image->height();
	const Wind & wind = prop.wind;
	const float force = wind.bob * (0.3f + 0.7f * gust(prop.x));
	const float leftTip = force * std::sin(seconds * wind.rate * 1.7f + wind.phase);
	const float rightTip = force * std::sin(seconds * wind.rate * 1.5f + wind.phase * 1.9f + 2.0f);

	std::vector<CanvasMeshVertex> vertices;
	vertices.reserve((bendColumns + 1) * (bendRows + 1));
	for(int r = 0; r <= bendRows; ++r)
	{
		const float v = static_cast<float>(r) / bendRows;
		const float rise = std::max(0.0f, (1 - v - wind.stem) / (1 - wind.stem));
		const float curve = std::pow(rise, 1.6f);
		for(int c = 0; c <= bendColumns; ++c)
		{
			const float u = static_cast<float>(c) / bendColumns;
			const float side = u * 2 - 1;
			const float x = width * u + wind.amplitude * curve * lean(wind, prop.x, u);
			const float y = height * v + rise * side * side * (side < 0 ? leftTip : rightTip);
			CanvasMeshVertex vertex;
			vertex.x = to.xx * x + to.xy * y + to.x0;
			vertex.y = to.yx * x + to.yy * y + to.y0;
			vertex.u = u;
			vertex.v = v;
			vertex.shade = shade;
			vertices.push_back(vertex);
		}
	}
	return vertices;
}

void BattleScene::paintGroundOverlay()
{
	sceneCanvas().drawCanvasMesh(groundCanvas(), overlayVertices, overlayIndices, shake, 255);
}

void BattleScene::paintContact(const Point & flat, float width)
{
	if(!contact)
		return;
	CanvasImageTransform transform;
	transform.xx = width / contact->width();
	transform.yy = transform.xx;
	transform.x0 = flat.x - width / 2;
	transform.y0 = flat.y - contact->height() * transform.yy / 2;
	CanvasImageTransformGuard guard(groundCanvas(), transform);
	groundCanvas().draw(contact, Point(0, 0));
}

CanvasImageTransform BattleScene::standing(const Point & size, float x, float y, float scale) const
{
	CanvasImageTransform result = billboard(y);
	const float footX = result.xx * x + result.x0;
	const float footY = result.yy * y + result.y0;
	result.xx *= scale;
	result.yy *= scale;
	result.x0 = footX - result.xx * size.x / 2;
	result.y0 = footY - result.yy * size.y;
	return result;
}

CanvasImageTransform BattleScene::standShadow(const Point & size, float x, float y, float scale) const
{
	// 以图的底边中点为根，按景物自己的倍数缩放
	const CanvasImageTransform upright = standing(size, x, y, scale);
	const float footX = upright.xx * size.x / 2 + upright.x0;
	const float footY = upright.yy * size.y + upright.y0;
	CanvasImageTransform cast;
	cast.silhouette = true;
	cast.xx = upright.xx;
	cast.xy = -upright.yy * shadowRight;
	cast.yy = upright.yy * shadowAway * sine;
	cast.x0 = footX - cast.xx * size.x / 2 - cast.xy * size.y;
	cast.y0 = footY - cast.yy * size.y;
	for(float * value : {&cast.xx, &cast.xy, &cast.x0, &cast.yy, &cast.y0})
		*value *= 0.5f;
	return cast;
}

void BattleScene::paintShadows()
{
	Canvas & canvas = shadowCanvas();
	for(const Prop & prop : props)
	{
		if(!prop.image || !prop.shadow)
			continue;
		const CanvasImageTransform cast = standShadow(prop.image->dimensions(), prop.x, prop.y, prop.scale);
		if(!prop.texture.empty())
		{
			canvas.drawMesh(prop.texture, CanvasMeshBlend::NORMAL, bend(prop, cast, 0), bendIndices, Point(0, 0), 255);
			continue;
		}
		CanvasImageTransformGuard guard(canvas, cast);
		canvas.draw(prop.image, Point(0, 0));
	}

	const float width = static_cast<float>(screen.x + screen.x % 2);
	const float height = static_cast<float>(screen.y + screen.y % 2);
	const std::vector<CanvasMeshVertex> corners = {{0, 0, 0, 0}, {width, 0, 1, 0}, {width, height, 1, 1}, {0, height, 0, 1}};
	sceneCanvas().drawCanvasMesh(canvas, corners, {0, 1, 2, 0, 2, 3}, Point(0, 0), static_cast<uint8_t>(255 * shadowAlpha));
}

void BattleScene::collectProps(BattleRenderer & renderer)
{
	for(const Prop & prop : props)
	{
		if(!prop.image)
			continue;
		const int hexRow = static_cast<int>(std::floor((prop.y - firstRowTop) / rowStep));
		BattleHex tile = BattleHex::HEX_BEFORE_ALL;
		if(hexRow >= GameConstants::BFIELD_HEIGHT)
			tile = BattleHex::HEX_AFTER_ALL;
		else if(hexRow >= 0)
			tile = BattleHex(1, hexRow);
		renderer.insert(EBattleFieldLayer::STACKS, tile, [this, &prop](BattleRenderer::RendererRef canvas)
		{
			const CanvasImageTransform to = standing(prop.image->dimensions(), prop.x, prop.y, prop.scale);
			if(!prop.texture.empty())
			{
				canvas.drawMesh(prop.texture, CanvasMeshBlend::NORMAL, bend(prop, to, 1), bendIndices, Point(0, 0), prop.alpha);
			}
			else
			{
				CanvasImageTransformGuard guard(canvas, to);
				prop.image->setAlpha(prop.alpha);
				canvas.draw(prop.image, Point(0, 0));
			}
			if(!prop.ember.empty())
			{
				const float phase = prop.x * 0.73f + prop.y * 1.31f;
				const float beat = 0.6f * std::sin(seconds * 1.1f + phase) + 0.4f * std::sin(seconds * 2.3f + phase * 1.7f);
				canvas.drawMesh(prop.ember, CanvasMeshBlend::NORMAL, bend(prop, to, 1 + prop.emberGlow * beat), bendIndices, Point(0, 0), prop.alpha);
			}
		});
	}
}

void BattleScene::present(Canvas & target)
{
	light.time = seconds;
	target.drawLit(sceneCanvas(), light);
}
