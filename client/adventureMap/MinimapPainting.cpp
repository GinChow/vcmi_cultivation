/*
 * MinimapPainting.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "MinimapPainting.h"

#include "../GameEngine.h"
#include "../widgets/WidgetLayout.h"
#include "render/Canvas.h"
#include "render/IScreenHandler.h"

#include "../../lib/TerrainHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGObjectInstance.h"
#include "../../lib/mapping/CMap.h"

#include <tbb/parallel_for.h>

namespace
{
using Plane = std::vector<float>;

/// 贴图、立牌的尺寸都是按 72 格的地图定的；别的大小按边长等比放缩
constexpr float referenceSize = 72.0f;
/// 地面先按两倍算，再缩一半，线条才不出锯齿
constexpr int supersample = 2;

struct Color3
{
	float r;
	float g;
	float b;

	Color3 operator*(float k) const { return {r * k, g * k, b * k}; }
	Color3 operator*(const Color3 & o) const { return {r * o.r, g * o.g, b * o.b}; }
	Color3 operator+(const Color3 & o) const { return {r + o.r, g + o.g, b + o.b}; }
};

Color3 mix(const Color3 & a, const Color3 & b, float t)
{
	return a * (1.0f - t) + b * t;
}

constexpr Color3 inkLine = {51, 68, 63};
constexpr Color3 farHaze = {220, 228, 214};
constexpr Color3 bareSilk = {216, 216, 169.3f}; ///< 没画完处的底色：绢色略偏绿

/// 地面材质：图集里第几块、再乘什么颜色
struct MaterialLook
{
	const char * key;
	int tile;
	Color3 tone;
};

constexpr std::array<MaterialLook, MinimapTerrain::MATERIALS_COUNT> materialLooks = {{
	{"grass", 0, {1.0f, 1.04f, 0.92f}},
	{"dirt", 2, {1.03f, 1.0f, 0.92f}},
	{"snow", 3, {1.0f, 1.0f, 1.0f}},
	{"sand", 4, {1.0f, 1.0f, 1.0f}},
	{"lava", 5, {0.80f, 0.74f, 0.74f}},
	{"swamp", 6, {0.92f, 1.0f, 0.96f}},
	{"rough", 7, {1.0f, 1.0f, 1.0f}},
	{"subterra", 7, {0.84f, 0.86f, 0.98f}},
	{"water", 9, {1.02f, 1.12f, 1.10f}},
	{"rock", 10, {0.52f, 0.56f, 0.66f}},
}};

constexpr int lightGrassTile = 1;
constexpr int streamTile = 8;
constexpr int materialColumns = 4;
constexpr int materialRows = 3;
/// 整张地图横着铺几块材质
constexpr float materialRepeat = 2.3f;

const std::set<std::string> mountainTypes = {"mountain", "grassHills", "volcano", "outcropping", "rock", "mound", "dirtHills", "hills"};
const std::set<std::string> treeTypes = {"oakTrees", "pineTrees", "trees", "willowTrees", "yuccaTrees", "deadVegetation", "shrub", "mangroves", "mandrake", "log", "stump", "mushrooms"};
const std::set<std::string> lakeTypes = {"lake", "riverDelta"};

float clamp01(float v)
{
	return std::clamp(v, 0.0f, 1.0f);
}

/// 三遍加权方框模糊的一遍：半径 radius 的方框，两端各多半个像素，权重 edge（Gwosdek 等，Extended Box Blur）
struct BoxKernel
{
	int radius;
	float edge;
	float scale;

	explicit BoxKernel(float sigma)
	{
		const float variance = sigma * sigma / 3.0f;
		radius = static_cast<int>(std::floor((std::sqrt(12.0f * variance + 1.0f) - 1.0f) * 0.5f));
		const float r = static_cast<float>(radius);
		edge = (2 * r + 1) * (r * (r + 1) - 3 * variance) / (6 * (variance - (r + 1) * (r + 1)));
		scale = 1.0f / (2 * r + 1 + 2 * edge);
	}
};

/// 高斯模糊，横竖可以不同；图边按最外一圈延伸
void blur(Plane & plane, int width, int height, float sigmaX, float sigmaY)
{
	static constexpr int passes = 3;
	static constexpr int block = 64;
	Plane other(plane.size());

	if(sigmaX > 0.2f)
	{
		const BoxKernel kernel(sigmaX);
		tbb::parallel_for(0, height, [&](int y)
		{
			float * a = plane.data() + static_cast<size_t>(y) * width;
			float * b = other.data() + static_cast<size_t>(y) * width;
			const auto at = [width](const float * row, int x) { return row[std::clamp(x, 0, width - 1)]; };
			for(int pass = 0; pass < passes; ++pass)
			{
				float sum = 0;
				for(int i = -kernel.radius; i <= kernel.radius; ++i)
					sum += at(a, i);
				for(int x = 0; x < width; ++x)
				{
					b[x] = (sum + kernel.edge * (at(a, x - kernel.radius - 1) + at(a, x + kernel.radius + 1))) * kernel.scale;
					sum += at(a, x + kernel.radius + 1) - at(a, x - kernel.radius);
				}
				std::swap(a, b);
			}
			// 奇数遍之后结果在 other 那边
			std::copy(a, a + width, plane.data() + static_cast<size_t>(y) * width);
		});
	}

	if(sigmaY > 0.2f)
	{
		const BoxKernel kernel(sigmaY);
		tbb::parallel_for(0, (width + block - 1) / block, [&](int column)
		{
			const int first = column * block;
			const int count = std::min(block, width - first);
			float * a = plane.data();
			float * b = other.data();
			const auto row = [&](float * data, int y) { return data + static_cast<size_t>(std::clamp(y, 0, height - 1)) * width + first; };
			std::array<float, block> sum;
			for(int pass = 0; pass < passes; ++pass)
			{
				sum.fill(0);
				for(int i = -kernel.radius; i <= kernel.radius; ++i)
				{
					const float * source = row(a, i);
					for(int x = 0; x < count; ++x)
						sum[x] += source[x];
				}
				for(int y = 0; y < height; ++y)
				{
					const float * before = row(a, y - kernel.radius - 1);
					const float * leaving = row(a, y - kernel.radius);
					const float * entering = row(a, y + kernel.radius + 1);
					float * target = row(b, y);
					for(int x = 0; x < count; ++x)
					{
						target[x] = (sum[x] + kernel.edge * (before[x] + entering[x])) * kernel.scale;
						sum[x] += entering[x] - leaving[x];
					}
				}
				std::swap(a, b);
			}
			for(int y = 0; y < height; ++y)
				std::copy(row(a, y), row(a, y) + count, plane.data() + static_cast<size_t>(y) * width + first);
		});
	}
}

/// 一团团深浅的噪声，0~1，团块大小约 scale 像素。同一个种子每次一样
Plane noise(int width, int height, float scaleX, float scaleY, uint32_t seed)
{
	const int columns = static_cast<int>(width / scaleX) + 4;
	const int rows = static_cast<int>(height / scaleY) + 4;
	std::mt19937 random(seed);
	Plane lattice(static_cast<size_t>(columns) * rows);
	for(float & value : lattice)
		value = static_cast<float>(random() & 0xFFFFFF) / static_cast<float>(0xFFFFFF);

	struct Weights
	{
		int first;
		std::array<float, 4> w;
	};
	// Catmull-Rom 插值，格点平滑相接
	const auto weigh = [](float position, int limit)
	{
		const int cell = static_cast<int>(std::floor(position));
		const float t = position - static_cast<float>(cell);
		Weights result;
		result.first = std::clamp(cell, 0, limit - 4);
		result.w = {((-t + 2) * t - 1) * t * 0.5f, ((3 * t - 5) * t * t + 2) * 0.5f, ((-3 * t + 4) * t + 1) * t * 0.5f, (t - 1) * t * t * 0.5f};
		return result;
	};

	std::vector<Weights> across(width);
	for(int x = 0; x < width; ++x)
		across[x] = weigh(static_cast<float>(x) / scaleX, columns);

	Plane stretched(static_cast<size_t>(width) * rows);
	tbb::parallel_for(0, rows, [&](int y)
	{
		const float * source = lattice.data() + static_cast<size_t>(y) * columns;
		for(int x = 0; x < width; ++x)
		{
			const Weights & k = across[x];
			stretched[static_cast<size_t>(y) * width + x] = source[k.first] * k.w[0] + source[k.first + 1] * k.w[1] + source[k.first + 2] * k.w[2] + source[k.first + 3] * k.w[3];
		}
	});

	Plane result(static_cast<size_t>(width) * height);
	tbb::parallel_for(0, height, [&](int y)
	{
		const Weights k = weigh(static_cast<float>(y) / scaleY, rows);
		const float * source = stretched.data() + static_cast<size_t>(k.first) * width;
		float * target = result.data() + static_cast<size_t>(y) * width;
		for(int x = 0; x < width; ++x)
		{
			const float value = source[x] * k.w[0] + source[x + width] * k.w[1] + source[x + 2 * width] * k.w[2] + source[x + 3 * width] * k.w[3];
			target[x] = clamp01((value - 0.5f) * 1.4f + 0.5f);
		}
	});
	return result;
}

/// 一张读进内存的贴图，没乘透明度
struct Pixels
{
	Point size;
	std::vector<uint32_t> argb;

	explicit Pixels(const ImagePath & path)
	{
		if(!Canvas::readImagePixels(path, size, argb))
		{
			size = Point(1, 1);
			argb.assign(1, 0xFF808080u);
		}
	}

	Color3 color(int x, int y) const
	{
		const uint32_t value = argb[static_cast<size_t>(y) * size.x + x];
		return {static_cast<float>((value >> 16) & 0xFF), static_cast<float>((value >> 8) & 0xFF), static_cast<float>(value & 0xFF)};
	}

	float alpha(int x, int y) const
	{
		return static_cast<float>(argb[static_cast<size_t>(y) * size.x + x] >> 24) / 255.0f;
	}
};

/// 12 块地面材质；每块左右、上下来回镜像着铺，接缝处不断
class MaterialSheet
{
	Pixels pixels;
	int tileWidth;
	int tileHeight;

	static int mirror(int value, int period)
	{
		const int wrapped = value % (2 * period);
		return wrapped < period ? wrapped : 2 * period - 1 - wrapped;
	}

public:
	explicit MaterialSheet(const ImagePath & path)
		: pixels(path)
		, tileWidth(std::max(1, pixels.size.x / materialColumns))
		, tileHeight(std::max(1, pixels.size.y / materialRows))
	{
	}

	/// x、y：地图归一坐标
	Color3 sample(int tile, float x, float y) const
	{
		if(pixels.size.x < materialColumns)
			return pixels.color(0, 0);

		// 各块错开取，不同材质的斑纹不会对在一起
		const float u = x * materialRepeat * static_cast<float>(tileWidth) + static_cast<float>(85 * tile);
		const float v = y * materialRepeat * static_cast<float>(tileHeight) + static_cast<float>(45 * tile);
		const int column = static_cast<int>(u);
		const int row = static_cast<int>(v);
		const float fx = u - static_cast<float>(column);
		const float fy = v - static_cast<float>(row);
		const int left = (tile % materialColumns) * tileWidth;
		const int top = (tile / materialColumns) * tileHeight;
		const int x0 = left + mirror(column, tileWidth);
		const int x1 = left + mirror(column + 1, tileWidth);
		const int y0 = top + mirror(row, tileHeight);
		const int y1 = top + mirror(row + 1, tileHeight);
		return mix(mix(pixels.color(x0, y0), pixels.color(x1, y0), fx), mix(pixels.color(x0, y1), pixels.color(x1, y1), fx), fy);
	}
};

/// 这一格有没有某种地物；图外算没有
std::function<bool(int, int)> featureTest(const MinimapTerrain & terrain, uint8_t feature)
{
	return [&terrain, feature](int x, int y)
	{
		return x >= 0 && y >= 0 && x < terrain.size && y < terrain.size && (terrain.feature[terrain.index(x, y)] & feature);
	};
}

struct Pick
{
	int x;
	int y;
	float density; ///< 四周同类有多密，0~1
};

/// 在一片格子（has 说了算）里撒点：先挑四周同类最密的，彼此至少隔 spacing 格
std::vector<Pick> pick(int size, const std::function<bool(int, int)> & has, float spacing, uint32_t seed)
{
	struct Candidate
	{
		Pick pick;
		uint32_t order;
	};

	std::mt19937 random(seed);
	std::vector<Candidate> candidates;
	for(int y = 0; y < size; ++y)
		for(int x = 0; x < size; ++x)
		{
			if(!has(x, y))
				continue;
			int same = 0;
			for(int dy = -1; dy <= 1; ++dy)
				for(int dx = -2; dx <= 2; ++dx)
					same += has(x + dx, y + dy);
			candidates.push_back({{x, y, static_cast<float>(same) / 15.0f}, static_cast<uint32_t>(random())});
		}
	std::sort(candidates.begin(), candidates.end(), [](const Candidate & a, const Candidate & b)
	{
		return std::tie(b.pick.density, a.order) < std::tie(a.pick.density, b.order);
	});

	std::vector<Pick> result;
	for(const Candidate & candidate : candidates)
	{
		const bool apart = std::all_of(result.begin(), result.end(), [&](const Pick & other)
		{
			const float dx = static_cast<float>(candidate.pick.x - other.x);
			const float dy = static_cast<float>(candidate.pick.y - other.y) / 0.72f;
			return dx * dx + dy * dy >= spacing * spacing;
		});
		if(apart)
			result.push_back(candidate.pick);
	}
	return result;
}

/// 把河、路的格子连成线，画成圆头的粗线：值是盖住的程度
Plane drawLines(const MinimapTerrain & terrain, uint8_t feature, float thickness, int width, int height)
{
	Plane result(static_cast<size_t>(width) * height);
	const float tileX = static_cast<float>(width) / static_cast<float>(terrain.size);
	const float tileY = static_cast<float>(height) / static_cast<float>(terrain.size);
	const float half = thickness * 0.5f;

	const auto has = featureTest(terrain, feature);
	const auto stroke = [&](float ax, float ay, float bx, float by)
	{
		const int left = std::max(0, static_cast<int>((std::min(ax, bx) - half) * tileX) - 1);
		const int right = std::min(width - 1, static_cast<int>((std::max(ax, bx) + half) * tileX) + 1);
		const int top = std::max(0, static_cast<int>((std::min(ay, by) - half) * tileY) - 1);
		const int bottom = std::min(height - 1, static_cast<int>((std::max(ay, by) + half) * tileY) + 1);
		const float dx = bx - ax;
		const float dy = by - ay;
		const float length = std::max(dx * dx + dy * dy, 1e-6f);
		for(int y = top; y <= bottom; ++y)
			for(int x = left; x <= right; ++x)
			{
				const float px = (static_cast<float>(x) + 0.5f) / tileX - ax;
				const float py = (static_cast<float>(y) + 0.5f) / tileY - ay;
				const float t = clamp01((px * dx + py * dy) / length);
				const float distance = std::hypot(px - dx * t, py - dy * t);
				float & value = result[static_cast<size_t>(y) * width + x];
				value = std::max(value, clamp01((half - distance) * tileY + 0.5f));
			}
	};

	for(int y = 0; y < terrain.size; ++y)
		for(int x = 0; x < terrain.size; ++x)
		{
			if(!has(x, y))
				continue;
			const float cx = static_cast<float>(x) + 0.5f;
			const float cy = static_cast<float>(y) + 0.5f;
			if(has(x + 1, y))
				stroke(cx, cy, cx + 1, cy);
			if(has(x, y + 1))
				stroke(cx, cy, cx, cy + 1);
			// 斜着挨上的才连斜线
			if(has(x + 1, y + 1) && !has(x + 1, y) && !has(x, y + 1))
				stroke(cx, cy, cx + 1, cy + 1);
			if(has(x - 1, y + 1) && !has(x - 1, y) && !has(x, y + 1))
				stroke(cx, cy, cx - 1, cy + 1);
		}
	return result;
}

/// 四个点对四个点的单应：u、v → x、y
std::array<float, 9> homography(const std::array<std::pair<float, float>, 4> & from, const std::array<std::pair<float, float>, 4> & to)
{
	std::array<std::array<double, 9>, 8> m{};
	for(int i = 0; i < 4; ++i)
	{
		const double u = from[i].first;
		const double v = from[i].second;
		const double x = to[i].first;
		const double y = to[i].second;
		m[2 * i] = {u, v, 1, 0, 0, 0, -x * u, -x * v, x};
		m[2 * i + 1] = {0, 0, 0, u, v, 1, -y * u, -y * v, y};
	}
	for(int column = 0; column < 8; ++column)
	{
		int best = column;
		for(int row = column + 1; row < 8; ++row)
			if(std::abs(m[row][column]) > std::abs(m[best][column]))
				best = row;
		std::swap(m[column], m[best]);
		for(int row = 0; row < 8; ++row)
		{
			if(row == column)
				continue;
			const double factor = m[row][column] / m[column][column];
			for(int k = column; k < 9; ++k)
				m[row][k] -= factor * m[column][k];
		}
	}
	std::array<float, 9> result{};
	for(int i = 0; i < 8; ++i)
		result[i] = static_cast<float>(m[i][8] / m[i][i]);
	result[8] = 1;
	return result;
}

/// 按行列铺好的网格的三角形编号
void addGridIndices(std::vector<int> & indices, int columns, int rows)
{
	for(int row = 0; row + 1 < rows; ++row)
		for(int column = 0; column + 1 < columns; ++column)
		{
			const int corner = row * columns + column;
			for(const int index : {corner, corner + 1, corner + columns, corner + 1, corner + columns + 1, corner + columns})
				indices.push_back(index);
		}
}

void addQuad(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const std::array<std::pair<float, float>, 4> & corners, const MinimapScrollStyle::Sprite & sprite, const MinimapView & view, float shade, float alpha)
{
	const int first = static_cast<int>(vertices.size());
	const std::array<std::pair<float, float>, 4> uv = {{{sprite.u0, sprite.v0}, {sprite.u1, sprite.v0}, {sprite.u1, sprite.v1}, {sprite.u0, sprite.v1}}};
	for(int i = 0; i < 4; ++i)
		vertices.push_back({view.x + corners[i].first * view.unit, view.y + corners[i].second * view.unit, uv[i].first, uv[i].second, shade, alpha, 0});
	for(const int index : {0, 1, 2, 0, 2, 3})
		indices.push_back(first + index);
}

/// 落脚点在 (x, y)、本体宽 bodyWidth 的一件（画布单位）
void addSprite(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const MinimapScrollStyle::Sprite & sprite, const MinimapScrollStyle::Sprite & shape, float x, float y, float bodyWidth, const MinimapView & view, float shade, float alpha)
{
	// shape 给大小和落脚点，sprite 给画面：雾色剪影和本体同样大
	const float width = bodyWidth / shape.body;
	const float height = width * static_cast<float>(shape.h) / static_cast<float>(std::max(1, shape.w));
	const float left = x - width * shape.axis;
	const float top = y - height * shape.foot;
	addQuad(vertices, indices, {{{left, top}, {left + width, top}, {left + width, top + height}, {left, top + height}}}, sprite, view, shade, alpha);
}
}

const MinimapScrollStyle::Sprite * MinimapScrollStyle::sprite(const std::string & name) const
{
	const auto found = sprites.find(name);
	return found == sprites.end() ? nullptr : &found->second;
}

std::shared_ptr<const MinimapScrollStyle> MinimapScrollStyle::get()
{
	static const std::shared_ptr<const MinimapScrollStyle> loaded = []() -> std::shared_ptr<const MinimapScrollStyle>
	{
		const JsonNode & config = WidgetLayout::cached("config/widgets/minimapScroll.json");
		if(!config["scroll"].isStruct() || !config["cards"].isStruct())
			return nullptr;

		const auto number = [](const JsonNode & node) { return static_cast<float>(node.Float()); };
		auto style = std::make_shared<MinimapScrollStyle>();

		const JsonNode & scroll = config["scroll"];
		style->scrollImage = ImagePath::fromJson(scroll["image"]);
		style->shadowImage = ImagePath::fromJson(scroll["shadow"]);
		for(size_t i = 0; i < style->corners.size(); ++i)
			style->corners[i] = {number(scroll["corners"][i][0]), number(scroll["corners"][i][1])};
		style->marginSide = number(scroll["margin"][0]);
		style->marginTop = number(scroll["margin"][1]);
		style->marginBottom = number(scroll["margin"][2]);
		style->scrollWidth = number(scroll["unitsPerWidth"]);
		style->scrollAspect = number(scroll["aspect"]);
		style->scrollFront = number(scroll["front"]);

		const JsonNode & ground = config["ground"];
		style->silkImage = ImagePath::fromJson(ground["silk"]);
		style->materialImage = ImagePath::fromJson(ground["material"]);
		style->groundWidth = static_cast<int>(ground["width"].Integer());
		style->groundHeight = static_cast<int>(ground["height"].Integer());
		style->padX = static_cast<int>(ground["padX"].Integer());
		style->padY = static_cast<int>(ground["padY"].Integer());

		const JsonNode & camera = config["camera"];
		style->tilt = number(camera["tilt"]);
		style->squash = number(camera["squash"]);
		style->nod = number(camera["nod"]);
		style->sway = number(camera["sway"]);

		const JsonNode & cards = config["cards"];
		style->cardsImage = ImagePath::fromJson(cards["image"]);
		style->cardsWidth = static_cast<int>(cards["width"].Integer());
		style->cardsHeight = static_cast<int>(cards["height"].Integer());
		for(const auto & [name, node] : cards["items"].Struct())
		{
			Sprite sprite;
			sprite.x = static_cast<int>(node["rect"][0].Integer());
			sprite.y = static_cast<int>(node["rect"][1].Integer());
			sprite.w = static_cast<int>(node["rect"][2].Integer());
			sprite.h = static_cast<int>(node["rect"][3].Integer());
			sprite.u0 = static_cast<float>(sprite.x) / static_cast<float>(style->cardsWidth);
			sprite.v0 = static_cast<float>(sprite.y) / static_cast<float>(style->cardsHeight);
			sprite.u1 = static_cast<float>(sprite.x + sprite.w) / static_cast<float>(style->cardsWidth);
			sprite.v1 = static_cast<float>(sprite.y + sprite.h) / static_cast<float>(style->cardsHeight);
			sprite.width = number(node["width"]);
			if(node["body"].isNumber())
				sprite.body = number(node["body"]);
			if(node["foot"].isNumber())
				sprite.foot = number(node["foot"]);
			if(node["axis"].isNumber())
				sprite.axis = number(node["axis"]);
			style->sprites.emplace(name, sprite);
		}
		return style;
	}();
	return loaded;
}

/// 城挤得多的图上，宗门、旗、印一起收小：按城到最近一座城的距离取中位数
static float measureTowns(const MinimapTerrain & terrain)
{
	if(terrain.towns.size() < 2)
		return 1.0f;
	std::vector<float> nearest;
	for(size_t i = 0; i < terrain.towns.size(); ++i)
	{
		float distance = std::numeric_limits<float>::max();
		for(size_t j = 0; j < terrain.towns.size(); ++j)
			if(i != j)
				distance = std::min(distance, std::hypot(terrain.towns[i].first - terrain.towns[j].first, (terrain.towns[i].second - terrain.towns[j].second) * 1.2f));
		nearest.push_back(distance);
	}
	std::nth_element(nearest.begin(), nearest.begin() + nearest.size() / 2, nearest.end());
	static constexpr float roomy = 13.0f; // 72 格的图上隔这么远就不挤
	return std::clamp(nearest[nearest.size() / 2] / (roomy * static_cast<float>(terrain.size) / referenceSize), 0.5f, 1.0f);
}

MinimapTerrain MinimapTerrain::read(const CMap & map, int level)
{
	MinimapTerrain result;
	result.width = map.width;
	result.height = map.height;
	result.size = std::max(map.width, map.height);
	result.left = (result.size - result.width) / 2;
	result.top = (result.size - result.height) / 2;
	result.level = level;
	result.material.assign(static_cast<size_t>(result.size) * result.size, OUTSIDE);
	result.feature.assign(result.material.size(), 0);

	// 按地形配置的键名对材质；模组另加的地形按水、岩、地下归到最像的一种
	std::map<const TerrainType *, uint8_t> known;
	const auto materialOf = [&known](const TerrainType * terrain)
	{
		const auto found = known.find(terrain);
		if(found != known.end())
			return found->second;
		uint8_t material = terrain->isWater() ? WATER : terrain->isRock() ? ROCK : terrain->isUnderground() ? SUBTERRA : GRASS;
		const std::string key = terrain->getJsonKey();
		const std::string name = key.substr(key.find(':') + 1);
		for(size_t i = 0; i < materialLooks.size(); ++i)
			if(name == materialLooks[i].key)
				material = static_cast<uint8_t>(i);
		known.emplace(terrain, material);
		return material;
	};

	size_t undergroundTiles = 0;
	for(int y = 0; y < map.height; ++y)
		for(int x = 0; x < map.width; ++x)
		{
			const TerrainTile & tile = map.getTile(int3(x, y, level));
			const size_t index = result.index(x + result.left, y + result.top);
			const uint8_t material = materialOf(tile.getTerrain());
			result.material[index] = material;
			undergroundTiles += material == SUBTERRA || material == ROCK;
			if(tile.hasRoad())
				result.feature[index] |= ROAD;
			if(tile.hasRiver())
				result.feature[index] |= RIVER;
		}
	result.underground = undergroundTiles * 2 > static_cast<size_t>(map.width) * map.height;

	// 岩层只在靠近通道的地方立山；深处是一片暗石，看得出哪里走得过去
	static constexpr int rockRim = 3;
	for(int y = 0; y < map.height; ++y)
		for(int x = 0; x < map.width; ++x)
		{
			const size_t index = result.index(x + result.left, y + result.top);
			if(result.material[index] != ROCK)
				continue;
			bool nearPassage = false;
			for(int dy = std::max(0, y - rockRim); !nearPassage && dy <= std::min(map.height - 1, y + rockRim); ++dy)
				for(int dx = std::max(0, x - rockRim); !nearPassage && dx <= std::min(map.width - 1, x + rockRim); ++dx)
					nearPassage = result.material[result.index(dx + result.left, dy + result.top)] != ROCK;
			if(nearPassage)
				result.feature[index] |= MOUNTAIN;
		}

	for(const CGObjectInstance * object : map.getObjects())
	{
		if(!object || object->anchorPos().z != level)
			continue;

		if(object->ID == Obj::TOWN || object->ID == Obj::RANDOM_TOWN)
		{
			const int3 door = object->visitablePos();
			result.towns.emplace_back(static_cast<float>(door.x + result.left) + 0.5f, static_cast<float>(door.y + result.top) + 1.0f);
			continue;
		}

		const std::string type = object->getTypeName();
		const uint8_t feature = lakeTypes.count(type) ? LAKE : mountainTypes.count(type) ? MOUNTAIN : treeTypes.count(type) ? TREE : 0;
		if(!feature)
			continue;
		for(const int3 & tile : object->getBlockedPos())
			if(map.isInTheMap(tile))
				result.feature[result.index(tile.x + result.left, tile.y + result.top)] |= feature;
	}

	// 一格只算一种：水 > 山 > 树
	for(uint8_t & feature : result.feature)
	{
		if(feature & LAKE)
			feature &= ~(MOUNTAIN | TREE);
		if(feature & MOUNTAIN)
			feature &= ~TREE;
	}
	return result;
}

MinimapCamera::MinimapCamera(const MinimapScrollStyle & style, int size, float frontWidth, float lookX, float lookY)
	: size(static_cast<float>(size))
	, tilt(style.tilt + style.nod * lookY)
	, squash(style.squash)
	, front(1.0f / (1.0f - tilt * squash))
	, half(frontWidth * 0.5f / front)
	, drift(lookX * style.sway * 3.0f)
{
}

float MinimapCamera::scaleAt(float y) const
{
	return 1.0f / (1.0f - tilt * squash * (2.0f * y / size - 1.0f));
}

float MinimapCamera::tileAt(float y) const
{
	return scaleAt(y) * half * 2.0f / size;
}

float MinimapCamera::nearness(float y) const
{
	return 1.0f + 0.25f * (scaleAt(y) - 1.0f);
}

std::pair<float, float> MinimapCamera::toCanvas(float x, float y) const
{
	const float k = scaleAt(y);
	return {half * (k * (2.0f * x / size - 1.0f) - (k - front) * drift), squash * half * (k * (2.0f * y / size - 1.0f) - front)};
}

std::pair<float, float> MinimapCamera::toMap(float canvasX, float canvasY) const
{
	const float v = canvasY / (squash * half) + front;
	const float k = std::max(1.0f + tilt * squash * v, 0.05f);
	return {((canvasX / half + (k - front) * drift) / k + 1.0f) * size * 0.5f, (v / k + 1.0f) * size * 0.5f};
}

MinimapPainting::MinimapPainting(std::shared_ptr<const MinimapScrollStyle> styleToUse, MinimapTerrain terrainToPaint)
	: style(std::move(styleToUse))
	, terrain(std::move(terrainToPaint))
	, explored(terrain.material.size(), 0)
	, townScale(measureTowns(terrain))
{
	placeCards();
	placeFarHills();
	paintBase();
}

MinimapPainting::~MinimapPainting() = default;

std::pair<float, float> MinimapPainting::place(float mapX, float mapY) const
{
	return {mapX + static_cast<float>(terrain.left), mapY + static_cast<float>(terrain.top)};
}

/// 归并：几座主峰、次峰与小岗补在中间，林子在山外。几百件障碍收成几十块立牌
void MinimapPainting::placeCards()
{
	const float unit = static_cast<float>(terrain.size) / referenceSize;
	std::mt19937 random(4);
	const auto roll = [&random]() { return static_cast<float>(random() & 0xFFFFFF) / static_cast<float>(0x1000000); };
	const auto choose = [&](std::initializer_list<const char *> names) { return std::string(*(names.begin() + static_cast<size_t>(roll() * static_cast<float>(names.size())))); };

	// 宗门正面和本体处不摆山、树，两侧可以靠近
	const auto clearOfTowns = [&](int x, int y, float fullRadius)
	{
		const float radius = fullRadius * townScale;
		return std::all_of(terrain.towns.begin(), terrain.towns.end(), [&](const std::pair<float, float> & town)
		{
			const float dx = (static_cast<float>(x) - town.first + 0.5f) / (radius * 1.15f);
			const float dy = (static_cast<float>(y) - town.second + 1.0f + 0.4f * unit) / radius;
			return dx * dx + dy * dy > unit * unit;
		});
	};

	const float left = static_cast<float>(terrain.left);
	const float right = static_cast<float>(terrain.left + terrain.width);
	const float top = static_cast<float>(terrain.top);
	const float bottom = static_cast<float>(terrain.top + terrain.height);

	const auto add = [&](const std::string & name, int x, int y, float scale)
	{
		const bool flipped = roll() < 0.5f;
		const std::string key = name + (flipped ? "<" : "");
		const auto * sprite = style->sprite(key);
		if(!sprite)
			return;
		MinimapCard card;
		card.sprite = sprite;
		card.haze = style->sprite(key + "~");
		card.width = sprite->width * scale * unit * (0.94f + 0.12f * roll()) * (static_cast<float>(y) - top < 3 * unit ? 0.74f : 1.0f);
		card.x = std::clamp(static_cast<float>(x) + 0.5f, left + card.width * 0.34f, right - card.width * 0.34f);
		card.y = std::clamp(static_cast<float>(y) + 1.1f, top + 2.2f * unit, bottom - 0.4f);
		card.cell = static_cast<int>(terrain.index(std::clamp(static_cast<int>(card.x), 0, terrain.size - 1), std::clamp(static_cast<int>(card.y - 0.5f), 0, terrain.size - 1)));
		cards.push_back(card);
	};

	struct Placed
	{
		int x;
		int y;
		float reach;
	};
	std::vector<Placed> mountains;
	const auto clearOfPeaks = [&](int x, int y)
	{
		return std::all_of(mountains.begin(), mountains.end(), [&](const Placed & other)
		{
			const float dx = static_cast<float>(x - other.x) / 1.25f;
			const float dy = static_cast<float>(y - other.y) / 0.8f;
			return dx * dx + dy * dy > 5.6f * 5.6f * unit * unit;
		});
	};
	const auto materialAt = [&](int x, int y) { return terrain.material[terrain.index(x, y)]; };

	std::vector<Pick> peaks;
	for(const Pick & at : pick(terrain.size, featureTest(terrain, MinimapTerrain::MOUNTAIN), 10.5f * unit, 7))
		if(at.density > 0.5f && clearOfTowns(at.x, at.y, 6.6f))
		{
			peaks.push_back(at);
			mountains.push_back({at.x, at.y, 1.5f});
		}
	std::vector<Pick> hills;
	for(const Pick & at : pick(terrain.size, featureTest(terrain, MinimapTerrain::MOUNTAIN), 5.2f * unit, 7))
		if(at.density > 0.2f && clearOfTowns(at.x, at.y, 5.2f) && clearOfPeaks(at.x, at.y))
			hills.push_back(at);

	const bool cave = terrain.underground;
	for(const Pick & at : peaks)
	{
		const uint8_t material = materialAt(at.x, at.y);
		const std::string name = material == MinimapTerrain::SNOW ? "snow2"
			: material == MinimapTerrain::LAVA ? "lava2"
			: cave ? choose({"u-range", "u-three", "u-twin", "u-three", "u-range", "u-fall"})
			: choose({"range", "three", "twin", "three", "range", "fall"});
		add(name, at.x, at.y, cave ? 1.15f : 1.55f); // 地下的山画小些，让出通道
	}
	for(const Pick & at : hills)
	{
		const uint8_t material = materialAt(at.x, at.y);
		const std::string name = material == MinimapTerrain::SNOW ? "snow1"
			: material == MinimapTerrain::LAVA ? "lava1"
			: at.density > 0.4f ? (cave ? choose({"u-twin", "u-pillar", "u-three", "u-stal8"}) : choose({"twin", "peak", "three", "pinepeak"}))
			: (cave ? choose({"u-knoll", "u-stal3", "u-rubble"}) : choose({"knoll", "ridge", "twin"}));
		add(name, at.x, at.y, cave ? 0.72f : 0.86f);
		mountains.push_back({at.x, at.y, 0.9f});
	}

	for(const Pick & at : pick(terrain.size, featureTest(terrain, MinimapTerrain::TREE), 4.5f * unit, 11))
	{
		const bool besideMountain = std::any_of(mountains.begin(), mountains.end(), [&](const Placed & other)
		{
			return std::abs(static_cast<float>(at.x - other.x)) < 3.4f * unit * other.reach && std::abs(static_cast<float>(at.y - other.y)) < 2.0f * unit * other.reach;
		});
		if(at.density < 0.2f || besideMountain || !clearOfTowns(at.x, at.y, 4.6f))
			continue;

		const uint8_t material = materialAt(at.x, at.y);
		const float chance = roll();
		std::string name;
		if(material == MinimapTerrain::LAVA)
			name = "dead";
		else if(cave)
			name = choose({"u-ling8", "u-ling2", "u-stal3", "u-ling8", "u-crystal"});
		else if(material == MinimapTerrain::SWAMP)
			name = chance < 0.4f ? "reed" : "leaf3";
		else if(material == MinimapTerrain::SNOW)
			name = "pine3";
		else if(chance < 0.10f)
			name = "maple";
		else if(chance < 0.17f || (material == MinimapTerrain::DIRT && chance < 0.4f))
			name = "gold";
		else if(at.density > 0.5f)
			name = choose({"leaf8", "pine8", "leaf6"});
		else
			name = choose({"leaf3", "leaf6", "pine3", "leaf2"});
		add(name, at.x, at.y, 1.0f);
	}

	std::stable_sort(cards.begin(), cards.end(), [](const MinimapCard & a, const MinimapCard & b) { return a.y < b.y; });
}

void MinimapPainting::placeFarHills()
{
	const float unit = static_cast<float>(terrain.size) / referenceSize;
	std::mt19937 random(5);
	const auto roll = [&random]() { return static_cast<float>(random() & 0xFFFFFF) / static_cast<float>(0x1000000); };
	static const std::array<std::string, 4> names = {"far-three", "far-range", "far-ridge", "far-twin"};

	// 四边留出山的一半，不压到绫边和卷筒上
	const float edge = 6.0f * unit;
	const float limit = static_cast<float>(terrain.size);
	const auto inside = [&](int x, int y)
	{
		return static_cast<float>(x) >= edge && static_cast<float>(x) < limit - edge && static_cast<float>(y) >= edge && static_cast<float>(y) < limit - 1.0f;
	};
	for(const Pick & at : pick(terrain.size, inside, 11.0f * unit, 9))
	{
		const auto * sprite = style->sprite(names[static_cast<size_t>(roll() * 4)]);
		const float width = (9.0f + 4.0f * roll()) * unit;
		if(!sprite)
			continue;
		MinimapCard card;
		card.sprite = sprite;
		card.x = static_cast<float>(at.x) + 0.5f;
		card.y = static_cast<float>(at.y) + 1.0f;
		card.width = width;
		farHills.push_back(card);
	}
	std::stable_sort(farHills.begin(), farHills.end(), [](const MinimapCard & a, const MinimapCard & b) { return a.y < b.y; });
}

void MinimapPainting::paintBase()
{
	const int finalWidth = style->groundWidth - 2 * style->padX;
	const int finalHeight = style->groundHeight - 2 * style->padY;
	const int width = finalWidth * supersample;
	const int height = finalHeight * supersample;
	const size_t area = static_cast<size_t>(width) * height;
	const float size = static_cast<float>(terrain.size);
	const float tileX = static_cast<float>(width) / size;
	const float tileY = static_cast<float>(height) / size;
	const float unit = size / referenceSize;
	// 大图上一格很小：线条、软边按边长的平方根放宽，不至于细得看不见
	const float ease = std::sqrt(unit);
	const auto soften = [&](Plane & plane, float tiles) { blur(plane, width, height, tiles * tileX, tiles * tileY); };
	const auto cloudy = [&](float tiles, uint32_t seed) { return noise(width, height, tiles * tileX, tiles * tileY, seed); };
	const auto cellOf = [&](int x, int y) { return terrain.index(std::min(terrain.size - 1, static_cast<int>(static_cast<float>(x) / tileX)), std::min(terrain.size - 1, static_cast<int>(static_cast<float>(y) / tileY))); };

	const MaterialSheet sheet(style->materialImage);
	const Plane large = cloudy(8.0f * unit, 5);
	const Plane medium = cloudy(1.3f * ease, 6);

	// 地形边界揉弯，不露方格
	std::vector<uint8_t> label(area);
	{
		const Plane bendX = cloudy(1.6f * ease, 1);
		const Plane bendY = cloudy(1.6f * ease, 2);
		tbb::parallel_for(0, height, [&](int y)
		{
			for(int x = 0; x < width; ++x)
			{
				const size_t at = static_cast<size_t>(y) * width + x;
				const float mapX = static_cast<float>(x) / tileX + (bendX[at] - 0.5f) * 1.8f * ease;
				const float mapY = static_cast<float>(y) / tileY + (bendY[at] - 0.5f) * 1.8f * ease;
				const int cellX = std::clamp(static_cast<int>(mapX), terrain.left, terrain.left + terrain.width - 1);
				const int cellY = std::clamp(static_cast<int>(mapY), terrain.top, terrain.top + terrain.height - 1);
				label[at] = terrain.material[terrain.index(cellX, cellY)];
			}
		});
	}

	const auto labelPlane = [&](auto && matches, float tiles)
	{
		Plane plane(area);
		tbb::parallel_for(0, height, [&](int y)
		{
			for(size_t at = static_cast<size_t>(y) * width; at < static_cast<size_t>(y + 1) * width; ++at)
				plane[at] = matches(label[at]) ? 1.0f : 0.0f;
		});
		soften(plane, tiles);
		return plane;
	};
	const auto featurePlane = [&](uint8_t feature, float tiles)
	{
		Plane plane(area);
		tbb::parallel_for(0, height, [&](int y)
		{
			for(int x = 0; x < width; ++x)
				plane[static_cast<size_t>(y) * width + x] = (terrain.feature[cellOf(x, y)] & feature) ? 1.0f : 0.0f;
		});
		soften(plane, tiles);
		return plane;
	};

	std::array<bool, MinimapTerrain::MATERIALS_COUNT> present{};
	for(const uint8_t material : label)
		present[material] = true;

	std::array<Plane, MinimapTerrain::MATERIALS_COUNT> weights;
	for(size_t i = 0; i < weights.size(); ++i)
		if(present[i])
			weights[i] = labelPlane([i](uint8_t value) { return value == i; }, 0.10f * ease);

	// 交界处一圈水渍
	Plane wash(area);
	tbb::parallel_for(1, height, [&](int y)
	{
		for(int x = 1; x < width; ++x)
		{
			const size_t at = static_cast<size_t>(y) * width + x;
			wash[at] = (label[at] != label[at - 1] ? 0.55f * tileX * ease : 0.0f) + (label[at] != label[at - width] ? 0.55f * tileY * ease : 0.0f);
		}
	});
	soften(wash, 0.22f * ease);

	const Plane mountain = featurePlane(MinimapTerrain::MOUNTAIN, 1.5f * unit);
	const Plane forest = featurePlane(MinimapTerrain::TREE, 0.9f * unit);
	const Plane bare = labelPlane([](uint8_t value) { return value == MinimapTerrain::SNOW || value == MinimapTerrain::LAVA || value == MinimapTerrain::WATER; }, 0.3f * ease);
	const Plane sea = present[MinimapTerrain::WATER] ? labelPlane([](uint8_t value) { return value == MinimapTerrain::WATER; }, 0.45f * ease) : Plane();

	// 地势：山区垫高，照右上来的光算明暗
	Plane relief(area);
	tbb::parallel_for(0, height, [&](int y)
	{
		for(size_t at = static_cast<size_t>(y) * width; at < static_cast<size_t>(y + 1) * width; ++at)
			relief[at] = mountain[at] + (medium[at] - 0.5f) * 0.05f + (large[at] - 0.5f) * 0.55f;
	});
	soften(relief, 0.35f * ease);

	const Plane rough = cloudy(1.1f * ease, 13);
	const auto roughen = [&](Plane plane, float tiles)
	{
		soften(plane, tiles);
		tbb::parallel_for(0, height, [&](int y)
		{
			for(size_t at = static_cast<size_t>(y) * width; at < static_cast<size_t>(y + 1) * width; ++at)
				plane[at] += (rough[at] - 0.5f) * 0.12f;
		});
		return plane;
	};
	const Plane road = roughen(drawLines(terrain, MinimapTerrain::ROAD, 0.85f * ease, width, height), 0.5f * ease);
	const Plane river = roughen(drawLines(terrain, MinimapTerrain::RIVER, 1.35f * ease, width, height), 0.5f * ease);
	const Plane lake = roughen(featurePlane(MinimapTerrain::LAKE, 0), 0.8f * ease);

	const int shadeX = static_cast<int>(0.30f * tileX * ease);
	const int shadeY = static_cast<int>(0.42f * tileY * ease);
	const Color3 mountainTint = terrain.underground ? Color3{0.70f, 0.74f, 0.88f} : Color3{0.62f, 0.82f, 0.80f};
	const Color3 mountainWash = terrain.underground ? Color3{98, 92, 118} : Color3{138, 123, 78};

	std::vector<Color3> picture(area);
	tbb::parallel_for(0, height, [&](int y)
	{
		const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
		for(int x = 0; x < width; ++x)
		{
			const size_t at = static_cast<size_t>(y) * width + x;
			const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);

			Color3 color = {0, 0, 0};
			float total = 0;
			for(size_t i = 0; i < weights.size(); ++i)
			{
				if(weights[i].empty() || weights[i][at] < 0.004f)
					continue;
				Color3 texture = sheet.sample(materialLooks[i].tile, u, v);
				if(i == MinimapTerrain::GRASS)
					texture = mix(texture, sheet.sample(lightGrassTile, u, v), clamp01((large[at] - 0.42f) * 3.2f) * 0.75f);
				color = color + texture * materialLooks[i].tone * weights[i][at];
				total += weights[i][at];
			}
			color = color * (1.0f / std::max(total, 0.001f));
			color = color * (1.0f - 0.20f * clamp01(wash[at]));

			// 山脚罩石绿、略带赭；林子底下压深
			const float foothill = clamp01(mountain[at] * 1.5f - 0.15f) * (1.0f - bare[at] * 0.8f) * 0.52f;
			color = mix(color, color * mountainTint * 0.72f + mountainWash * 0.28f, foothill);
			const float shade = clamp01(forest[at] * 1.3f - 0.2f) * (1.0f - bare[at]);
			color = color * Color3{1.0f - 0.26f * shade, 1.0f - 0.12f * shade, 1.0f - 0.16f * shade};

			const float slopeX = (relief[at + (x + 1 < width ? 1 : 0)] - relief[at - (x > 0 ? 1 : 0)]) * 0.5f * tileX;
			const float slopeY = (relief[at + (y + 1 < height ? width : 0)] - relief[at - (y > 0 ? width : 0)]) * 0.5f * tileY;
			const float lit = std::clamp((-slopeX * 0.72f + slopeY * 0.70f) * 1.5f * ease, -1.0f, 1.0f);
			color = color * (1.0f + lit * (lit > 0 ? 0.22f : 0.34f)) + Color3{26, 22, 6} * std::max(lit, 0.0f);

			color = color * (1.0f - clamp01((road[at] - 0.30f) * 9.0f) * 0.30f);
			color = mix(color, {243, 226, 180}, clamp01((road[at] - 0.40f) * 9.0f) * 0.9f);

			const auto water = [&](const Plane & field, float threshold)
			{
				const float f = field[at];
				if(f < threshold - 0.20f)
					return;
				color = mix(color, {217, 196, 142}, clamp01((f - (threshold - 0.20f)) * 8.0f) * 0.45f); // 浅滩
				color = mix(color, inkLine, clamp01((f - (threshold - 0.07f)) * 14.0f) * 0.8f);          // 墨线岸
				const float body = clamp01((f - threshold) * 14.0f);
				if(body <= 0)
					return;
				const float deep = clamp01((f - threshold) * 2.0f);
				Color3 stream = sheet.sample(streamTile, u, v) * Color3{0.86f * (1 - deep * 0.42f), 1 - deep * 0.20f, 1.05f * (1 - deep * 0.10f)};
				// 右上岸的影子落进水里
				const size_t bank = static_cast<size_t>(std::max(0, y - shadeY)) * width + std::min(width - 1, x + shadeX);
				stream = stream * (1.0f - clamp01(1.0f - field[bank] / threshold) * 0.55f);
				stream = mix(stream, {252, 252, 252}, clamp01(1.0f - std::abs(f - (threshold + 0.13f)) * 22.0f) * 0.7f);
				color = mix(color, stream, body);
			};
			water(river, 0.33f);
			water(lake, 0.36f);

			if(!sea.empty())
			{
				struct Shore
				{
					float level;
					float sharpness;
					Color3 color;
					float strength;
				};
				static constexpr std::array<Shore, 4> shores = {{
					{0.36f, 9, {234, 217, 168}, 0.7f},
					{0.50f, 13, {51, 68, 63}, 0.75f},
					{0.63f, 13, {255, 255, 255}, 0.8f},
					{0.80f, 11, {255, 255, 255}, 0.35f},
				}};
				for(const Shore & shore : shores)
					color = mix(color, shore.color, clamp01(1.0f - std::abs(sea[at] - shore.level) * shore.sharpness) * shore.strength);
			}
			picture[at] = color;
		}
	});

	base.resize(static_cast<size_t>(finalWidth) * finalHeight * 3);
	tbb::parallel_for(0, finalHeight, [&](int y)
	{
		for(int x = 0; x < finalWidth; ++x)
		{
			Color3 sum = {0, 0, 0};
			for(int dy = 0; dy < supersample; ++dy)
				for(int dx = 0; dx < supersample; ++dx)
					sum = sum + picture[static_cast<size_t>(y * supersample + dy) * width + x * supersample + dx];
			sum = sum * (1.0f / static_cast<float>(supersample * supersample));
			float * target = base.data() + (static_cast<size_t>(y) * finalWidth + x) * 3;
			target[0] = std::clamp(sum.r, 0.0f, 255.0f);
			target[1] = std::clamp(sum.g, 0.0f, 255.0f);
			target[2] = std::clamp(sum.b, 0.0f, 255.0f);
		}
	});

	const float finalTileX = static_cast<float>(finalWidth) / size;
	const float finalTileY = static_cast<float>(finalHeight) / size;
	fogNoise = noise(finalWidth, finalHeight, 1.7f * ease * finalTileX, 1.7f * ease * finalTileY, 21);
	const Plane fine = noise(finalWidth, finalHeight, 0.5f * ease * finalTileX, 0.5f * ease * finalTileY, 22);
	for(size_t i = 0; i < fogNoise.size(); ++i)
		fogNoise[i] = (fogNoise[i] - 0.5f) * 0.50f + (fine[i] - 0.5f) * 0.22f;
}

/// 立牌的投影：剪影压扁、往左下倒，脚底再垫一小片
void MinimapPainting::paintShadow()
{
	const int width = style->groundWidth - 2 * style->padX;
	const int height = style->groundHeight - 2 * style->padY;
	const float tileX = static_cast<float>(width) / static_cast<float>(terrain.size);
	const float tileY = static_cast<float>(height) / static_cast<float>(terrain.size);
	const float ease = std::sqrt(static_cast<float>(terrain.size) / referenceSize);
	static constexpr float flatten = 0.46f;
	static constexpr float lean = 0.55f;

	static const Pixels sheet(style->cardsImage);

	shadow.assign(static_cast<size_t>(width) * height, 0.0f);
	const auto cast = [&](const MinimapCard & card)
	{
		if(!card.visible || !card.sprite)
			return;
		const auto & sprite = *card.sprite;
		const float cardWidth = card.width / sprite.body;
		const float cardHeight = cardWidth * static_cast<float>(sprite.h) / static_cast<float>(sprite.w);
		const float base = card.y + 0.36f * cardHeight;
		const float left = card.x - cardWidth * 0.5f;

		const int x0 = std::max(0, static_cast<int>((left - lean * cardHeight) * tileX));
		const int x1 = std::min(width - 1, static_cast<int>((left + cardWidth) * tileX) + 1);
		const int y0 = std::max(0, static_cast<int>((card.y - 0.14f * cardWidth) * tileY));
		const int y1 = std::min(height - 1, static_cast<int>(base * tileY) + 1);
		for(int y = y0; y <= y1; ++y)
			for(int x = x0; x <= x1; ++x)
			{
				const float mapX = (static_cast<float>(x) + 0.5f) / tileX;
				const float mapY = (static_cast<float>(y) + 0.5f) / tileY;
				float value = 0;

				const float sourceY = (base - mapY) / flatten;
				const float sourceX = mapX - left + lean * (cardHeight - sourceY);
				if(sourceY >= 0 && sourceY < cardHeight && sourceX >= 0 && sourceX < cardWidth)
				{
					const int px = sprite.x + std::min(sprite.w - 1, static_cast<int>(sourceX / cardWidth * static_cast<float>(sprite.w)));
					const int py = sprite.y + std::min(sprite.h - 1, static_cast<int>(sourceY / cardHeight * static_cast<float>(sprite.h)));
					if(px < sheet.size.x && py < sheet.size.y)
						value = sheet.alpha(px, py);
				}
				const float ex = (mapX - card.x) / (card.width * 0.50f);
				const float ey = (mapY - card.y + card.width * 0.03f) / (card.width * 0.11f);
				if(ex * ex + ey * ey < 1.0f)
					value = std::max(value, 0.9f);

				float & target = shadow[static_cast<size_t>(y) * width + x];
				target = std::max(target, value);
			}
	};
	for(const MinimapCard & card : cards)
		cast(card);
	for(const MinimapCard & card : townCards)
		cast(card);
	blur(shadow, width, height, 0.30f * ease * tileX, 0.30f * ease * tileY);
	shadowDirty = false;
}

std::vector<uint32_t> MinimapPainting::paintGround()
{
	const int mapWidth = style->groundWidth - 2 * style->padX;
	const int mapHeight = style->groundHeight - 2 * style->padY;
	const float tileX = static_cast<float>(mapWidth) / static_cast<float>(terrain.size);
	const float tileY = static_cast<float>(mapHeight) / static_cast<float>(terrain.size);
	const float ease = std::sqrt(static_cast<float>(terrain.size) / referenceSize);
	static const Pixels silk(style->silkImage);
	const bool silkFits = silk.size == Point(style->groundWidth, style->groundHeight);

	Plane seen(static_cast<size_t>(mapWidth) * mapHeight);
	if(!hidden)
	{
		for(int y = 0; y < mapHeight; ++y)
		{
			const int cellY = std::min(terrain.size - 1, static_cast<int>((static_cast<float>(y) + 0.5f) / tileY));
			for(int x = 0; x < mapWidth; ++x)
				seen[static_cast<size_t>(y) * mapWidth + x] = explored[terrain.index(std::min(terrain.size - 1, static_cast<int>((static_cast<float>(x) + 0.5f) / tileX)), cellY)] ? 1.0f : 0.0f;
		}
		blur(seen, mapWidth, mapHeight, 0.75f * ease * tileX, 0.75f * ease * tileY);
	}

	const auto mirror = [](int value, int limit) { return std::clamp(value < 0 ? -1 - value : value >= limit ? 2 * limit - 1 - value : value, 0, limit - 1); };

	std::vector<uint32_t> result(static_cast<size_t>(style->groundWidth) * style->groundHeight);
	tbb::parallel_for(0, style->groundHeight, [&](int y)
	{
		const int mapY = mirror(y - style->padY, mapHeight);
		const float haze = clamp01((0.40f - static_cast<float>(y - style->padY) / static_cast<float>(mapHeight)) / 0.40f) * 0.20f;
		for(int x = 0; x < style->groundWidth; ++x)
		{
			const size_t at = static_cast<size_t>(mapY) * mapWidth + mirror(x - style->padX, mapWidth);

			// 没探索 = 还没画：边上是化开的淡彩，毛边只在交界处起
			const float cover = seen[at] + fogNoise[at] * std::min({1.0f, seen[at] * 6.0f, (1.0f - seen[at]) * 4.0f});
			float alpha = clamp01((cover - 0.34f) * 3.4f);
			if(alpha <= 0)
				continue;

			Color3 color = {base[at * 3], base[at * 3 + 1], base[at * 3 + 2]};
			color = color * (1.0f - shadow[at] * 0.56f) + Color3{23, 51, 47} * (shadow[at] * 0.30f);
			color = mix(color, bareSilk, clamp01((0.78f - cover) * 2.4f) * 0.45f);
			color = mix(color, farHaze, haze);
			if(silkFits)
			{
				// 绢丝的明暗透进画里；画的边也在这张图里
				color = color * silk.color(x, y) * (1.0f / 128.0f);
				alpha *= silk.alpha(x, y);
			}
			const auto channel = [alpha](float value) { return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 255.0f) * alpha)); };
			result[static_cast<size_t>(y) * style->groundWidth + x] = static_cast<uint32_t>(std::lround(alpha * 255.0f)) << 24 | channel(color.r) << 16 | channel(color.g) << 8 | channel(color.b);
		}
	});
	return result;
}

/// 宗门立牌多宽（图块）：小图上别缩得认不出，城挤的图上收小
float MinimapPainting::townWidth(const MinimapScrollStyle::Sprite & sprite) const
{
	return sprite.width * std::max(static_cast<float>(terrain.size) / referenceSize, 0.9f) * townScale;
}

bool MinimapPainting::isExplored(float x, float y) const
{
	if(hidden)
		return false;
	const int cellX = std::clamp(static_cast<int>(x), 0, terrain.size - 1);
	const int cellY = std::clamp(static_cast<int>(y), 0, terrain.size - 1);
	return explored[terrain.index(cellX, cellY)] != 0;
}

bool MinimapPainting::refreshVisibility(bool animated)
{
	bool changed = false;
	const auto show = [&](MinimapCard & card, bool visible)
	{
		changed |= card.visible != visible;
		card.visible = visible;
		if(!animated)
			card.shown = visible ? 1.0f : 0.0f;
	};
	for(MinimapCard & card : cards)
		show(card, !hidden && explored[card.cell]);
	for(MinimapCard & card : townCards)
		show(card, !hidden && explored[card.cell]);

	// 淡墨远山四周都没探过才画
	const float unit = static_cast<float>(terrain.size) / referenceSize;
	for(MinimapCard & hill : farHills)
	{
		bool untouched = true;
		if(!hidden)
			for(int y = std::max(0, static_cast<int>(hill.y - 4 * unit)); untouched && y <= std::min(terrain.size - 1, static_cast<int>(hill.y + 2 * unit)); ++y)
				for(int x = std::max(0, static_cast<int>(hill.x - 5 * unit)); untouched && x <= std::min(terrain.size - 1, static_cast<int>(hill.x + 5 * unit)); ++x)
					untouched = !explored[terrain.index(x, y)];
		hill.visible = untouched;
		if(!animated)
			hill.shown = untouched ? 1.0f : 0.0f;
	}
	return changed;
}

void MinimapPainting::setExplored(std::vector<uint8_t> visible, bool animated)
{
	assert(visible.size() == explored.size());
	groundDirty |= visible != explored;
	explored = std::move(visible);
	shadowDirty |= refreshVisibility(animated);
	groundDirty |= shadowDirty;
}

void MinimapPainting::setExplored(const std::vector<std::pair<int3, bool>> & tiles)
{
	bool changed = false;
	for(const auto & [tile, visible] : tiles)
	{
		if(tile.z != terrain.level || tile.x < 0 || tile.y < 0 || tile.x >= terrain.width || tile.y >= terrain.height)
			continue;
		uint8_t & cell = explored[terrain.index(tile.x + terrain.left, tile.y + terrain.top)];
		changed |= (cell != 0) != visible;
		cell = visible;
	}
	if(!changed)
		return;
	groundDirty = true;
	shadowDirty |= refreshVisibility(true);
}

void MinimapPainting::setHidden(bool on)
{
	if(hidden == on)
		return;
	hidden = on;
	groundDirty = true;
	shadowDirty |= refreshVisibility(false);
}

void MinimapPainting::setTowns(const std::vector<Town> & towns)
{
	std::vector<MinimapCard> updated;
	for(const Town & town : towns)
	{
		const auto * sprite = style->sprite(town.sprite);
		if(!sprite)
			continue;
		MinimapCard card;
		card.sprite = sprite;
		card.haze = style->sprite(town.sprite + "~");
		card.x = town.x;
		card.y = town.y;
		card.width = townWidth(*sprite);
		card.cell = static_cast<int>(terrain.index(std::clamp(static_cast<int>(town.x), 0, terrain.size - 1), std::clamp(static_cast<int>(town.y - 0.5f), 0, terrain.size - 1)));
		card.visible = !hidden && explored[card.cell];
		card.shown = card.visible ? 1.0f : 0.0f;
		updated.push_back(card);
	}
	const auto same = [](const MinimapCard & a, const MinimapCard & b) { return a.sprite == b.sprite && a.x == b.x && a.y == b.y; };
	if(updated.size() == townCards.size() && std::equal(updated.begin(), updated.end(), townCards.begin(), same))
		return;
	townCards = std::move(updated);
	std::stable_sort(townCards.begin(), townCards.end(), [](const MinimapCard & a, const MinimapCard & b) { return a.y < b.y; });
	shadowDirty = true;
	groundDirty = true;
}

void MinimapPainting::tick(uint32_t msPassed)
{
	static constexpr float appearMs = 450.0f;
	const float step = static_cast<float>(msPassed) / appearMs;
	for(auto * list : {&cards, &townCards, &farHills})
		for(MinimapCard & card : *list)
			card.shown = std::clamp(card.shown + (card.visible ? step : -step), 0.0f, 1.0f);
}

void MinimapPainting::draw(Canvas & to, const MinimapCamera & camera, const MinimapView & view, float shade)
{
	const int scaling = std::max(1, ENGINE->screenHandler().getScalingFactor());
	const Point logical((style->groundWidth + scaling - 1) / scaling, (style->groundHeight + scaling - 1) / scaling);
	if(!ground)
		ground = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(logical));
	if(groundDirty)
	{
		if(shadowDirty)
			paintShadow();
		ground->writePixels(Point(style->groundWidth, style->groundHeight), paintGround());
		groundDirty = false;
	}

	std::vector<CanvasMeshVertex> vertices;
	std::vector<int> indices;

	static constexpr int columns = 9;
	static constexpr int rows = 15;
	const float mapWidth = static_cast<float>(style->groundWidth - 2 * style->padX);
	const float mapHeight = static_cast<float>(style->groundHeight - 2 * style->padY);
	const float size = static_cast<float>(terrain.size);
	for(int row = 0; row < rows; ++row)
		for(int column = 0; column < columns; ++column)
		{
			const float px = static_cast<float>(style->groundWidth) * static_cast<float>(column) / (columns - 1);
			const float py = static_cast<float>(style->groundHeight) * static_cast<float>(row) / (rows - 1);
			const auto at = camera.toCanvas((px - static_cast<float>(style->padX)) / mapWidth * size, (py - static_cast<float>(style->padY)) / mapHeight * size);
			vertices.push_back({view.x + at.first * view.unit, view.y + at.second * view.unit, px / static_cast<float>(logical.x * scaling), py / static_cast<float>(logical.y * scaling), shade, 1, 0});
		}
	addGridIndices(indices, columns, rows);
	to.drawCanvasMesh(*ground, vertices, indices, Point(0, 0), 255);

	vertices.clear();
	indices.clear();
	const auto stand = [&](const MinimapCard & card)
	{
		if(card.shown <= 0 || !card.sprite)
			return;
		const auto at = camera.toCanvas(card.x, card.y);
		const float width = card.width * camera.tileAt(card.y);
		addSprite(vertices, indices, *card.sprite, *card.sprite, at.first, at.second, width, view, shade, card.shown);
		const float haze = std::max(0.0f, (0.40f - card.y / size) / 0.40f) * 0.20f;
		if(card.haze && haze > 0.01f)
			addSprite(vertices, indices, *card.haze, *card.sprite, at.first, at.second, width, view, shade, card.shown * haze);
	};
	auto town = townCards.begin();
	for(const MinimapCard & card : cards)
	{
		for(; town != townCards.end() && town->y <= card.y; ++town)
			stand(*town);
		stand(card);
	}
	for(; town != townCards.end(); ++town)
		stand(*town);
	for(const MinimapCard & hill : farHills)
		stand(hill);
	to.drawMesh(style->cardsImage, CanvasMeshBlend::NORMAL, vertices, indices, Point(0, 0), 255);
}

MinimapScroll::MinimapScroll(std::shared_ptr<const MinimapScrollStyle> styleToUse)
	: style(std::move(styleToUse))
{
	const float left = -style->marginSide;
	const float right = 1.0f + style->marginSide;
	const float top = -style->marginTop;
	const float bottom = 1.0f + style->marginBottom;
	imageToMap = homography(style->corners, {{{left, top}, {right, top}, {right, bottom}, {left, bottom}}});
}

void MinimapScroll::drawPart(Canvas & to, const ImagePath & image, const MinimapCamera & camera, int size, const MinimapView & view, float shade, bool frontOnly) const
{
	static constexpr int columns = 11;
	static constexpr int groundRows = 13;
	const float frontRow = style->corners[2].second;
	const float unitsPerRow = style->scrollWidth * style->scrollAspect; // 贴图整高合几个画布单位
	const auto frontLeft = camera.toCanvas(-style->marginSide * static_cast<float>(size), (1.0f + style->marginBottom) * static_cast<float>(size));

	// 画心那一段按透视铺；前沿以下是正立面，单独按比例贴，不跟着歪
	std::vector<std::pair<float, float>> rows; // 贴图里的高度、透明度
	if(frontOnly)
	{
		static constexpr float softness = 1.2f;
		rows.emplace_back(frontRow + (style->scrollFront - softness) / unitsPerRow, 0.0f);
		rows.emplace_back(frontRow + (style->scrollFront + softness) / unitsPerRow, 1.0f);
	}
	else
	{
		for(int row = 0; row < groundRows; ++row)
			rows.emplace_back(frontRow * static_cast<float>(row) / (groundRows - 1), 1.0f);
	}
	rows.emplace_back(1.0f, 1.0f);

	std::vector<CanvasMeshVertex> vertices;
	std::vector<int> indices;
	for(const auto & [v, alpha] : rows)
		for(int column = 0; column < columns; ++column)
		{
			const float u = static_cast<float>(column) / (columns - 1);
			std::pair<float, float> at;
			if(v <= frontRow + 1e-5f)
			{
				const float w = imageToMap[6] * u + imageToMap[7] * v + imageToMap[8];
				at = camera.toCanvas((imageToMap[0] * u + imageToMap[1] * v + imageToMap[2]) / w * static_cast<float>(size), (imageToMap[3] * u + imageToMap[4] * v + imageToMap[5]) / w * static_cast<float>(size));
			}
			else
				at = {frontLeft.first + (u - style->corners[3].first) * style->scrollWidth, frontLeft.second + (v - frontRow) * unitsPerRow};
			vertices.push_back({view.x + at.first * view.unit, view.y + at.second * view.unit, u, v, shade, alpha, 0});
		}
	addGridIndices(indices, columns, static_cast<int>(rows.size()));
	to.drawMesh(image, CanvasMeshBlend::NORMAL, vertices, indices, Point(0, 0), 255);
}

void MinimapScroll::drawBody(Canvas & to, const MinimapCamera & camera, int size, const MinimapView & view, float shade) const
{
	drawPart(to, style->shadowImage, camera, size, view, 1.0f, false);
	drawPart(to, style->scrollImage, camera, size, view, shade, false);
}

void MinimapScroll::drawFront(Canvas & to, const MinimapCamera & camera, int size, const MinimapView & view, float shade) const
{
	drawPart(to, style->scrollImage, camera, size, view, shade, true);
}

void MinimapScroll::addMark(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const std::string & name, float x, float y, float scale, const MinimapView & view, float shade) const
{
	if(const auto * sprite = style->sprite(name))
		addSprite(vertices, indices, *sprite, *sprite, x, y, sprite->width * scale, view, shade, 1.0f);
}

void MinimapScroll::addFrame(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const std::array<std::pair<float, float>, 4> & corners, const MinimapView & view, float alpha) const
{
	const auto * line = style->sprite("line");
	const auto * ink = style->sprite("ink");
	const auto * fill = style->sprite("fill");
	if(!line || !ink || !fill)
		return;

	// 截面贴图正中一点就是这支笔的颜色；粗细和软边由网格自己给，缩放多少都不出锯齿
	const auto solid = [](MinimapScrollStyle::Sprite sprite)
	{
		sprite.u0 = sprite.u1 = (sprite.u0 + sprite.u1) * 0.5f;
		sprite.v0 = sprite.v1 = (sprite.v0 + sprite.v1) * 0.5f;
		return sprite;
	};

	using Position = std::pair<float, float>;
	struct Direction
	{
		float x;
		float y;
	};
	const auto towards = [](const Position & from, const Position & to) -> Direction
	{
		const float length = std::max(std::hypot(to.first - from.first, to.second - from.second), 0.001f);
		return {(to.first - from.first) / length, (to.second - from.second) / length};
	};

	/// 一个折点：位置，和沿这里往外让 1 个单位要挪多少
	struct Joint
	{
		Position at;
		Direction outward;
	};
	struct Stop
	{
		float offset;
		float alpha;
	};
	const auto strip = [&](const std::vector<Joint> & joints, bool closed, const std::vector<Stop> & stops, const MinimapScrollStyle::Sprite & color)
	{
		const int first = static_cast<int>(vertices.size());
		const int across = static_cast<int>(stops.size());
		for(const Joint & joint : joints)
			for(const Stop & stop : stops)
				vertices.push_back({view.x + (joint.at.first + joint.outward.x * stop.offset) * view.unit, view.y + (joint.at.second + joint.outward.y * stop.offset) * view.unit, color.u0, color.v0, 1.0f, stop.alpha * alpha, 0});
		const int count = static_cast<int>(joints.size());
		for(int i = 0; i + (closed ? 0 : 1) < count; ++i)
			for(int k = 0; k + 1 < across; ++k)
			{
				const int a = first + i * across + k;
				const int b = first + (i + 1) % count * across + k;
				for(const int index : {a, a + 1, b, a + 1, b + 1, b})
					indices.push_back(index);
			}
	};

	// 四角顺时针，边的外侧在行进方向左手
	std::array<Direction, 4> edges;
	std::array<Direction, 4> normals;
	for(size_t i = 0; i < 4; ++i)
	{
		edges[i] = towards(corners[i], corners[(i + 1) % 4]);
		normals[i] = {edges[i].y, -edges[i].x};
	}
	std::vector<Joint> ring;
	for(size_t i = 0; i < 4; ++i)
	{
		const Direction & before = normals[(i + 3) % 4];
		const Direction & after = normals[i];
		const float widen = 1.0f / std::max(0.2f, 1.0f + before.x * after.x + before.y * after.y);
		ring.push_back({corners[i], {(before.x + after.x) * widen, (before.y + after.y) * widen}});
	}

	// 屏幕上一个像素合几个画布单位
	const float pixel = 1.0f / (view.unit * static_cast<float>(std::max(1, ENGINE->screenHandler().getScalingFactor())));
	const auto pen = [&](float half) -> std::vector<Stop>
	{
		const float soft = pixel * 0.5f;
		return {{-half - soft, 0}, {-half + soft, 1}, {half - soft, 1}, {half + soft, 0}};
	};
	static constexpr float inkHalf = 3.6f;
	std::vector<Stop> shadow;
	for(int i = -4; i <= 4; ++i)
	{
		const float t = static_cast<float>(i) / 4.0f;
		const float inside = 1.0f - std::abs(t);
		shadow.push_back({t * inkHalf, inside * inside * (3.0f - 2.0f * inside) * 0.8f});
	}

	addQuad(vertices, indices, corners, solid(*fill), view, 1.0f, 0.05f * alpha);
	strip(ring, true, shadow, solid(*ink));
	strip(ring, true, pen(0.95f), solid(*line));

	// 四角加粗一小段
	for(size_t i = 0; i < 4; ++i)
	{
		const size_t previous = (i + 3) % 4;
		const float before = std::min(11.0f, 0.3f * std::hypot(corners[i].first - corners[previous].first, corners[i].second - corners[previous].second));
		const float after = std::min(11.0f, 0.3f * std::hypot(corners[(i + 1) % 4].first - corners[i].first, corners[(i + 1) % 4].second - corners[i].second));
		strip({
			{{corners[i].first - edges[previous].x * before, corners[i].second - edges[previous].y * before}, normals[previous]},
			ring[i],
			{{corners[i].first + edges[i].x * after, corners[i].second + edges[i].y * after}, normals[i]}},
			false, pen(1.75f), solid(*line));
	}
}

void MinimapScroll::drawMarks(Canvas & to, const std::vector<CanvasMeshVertex> & vertices, const std::vector<int> & indices) const
{
	to.drawMesh(style->cardsImage, CanvasMeshBlend::NORMAL, vertices, indices, Point(0, 0), 255);
}
