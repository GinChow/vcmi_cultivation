/*
 * BattleWard.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleWard.h"

#include "BattleRenderer.h"
#include "BattleScene.h"

#include "../GameEngine.h"
#include "render/Canvas.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/GameConstants.h"
#include "../../lib/battle/BattleHex.h"
#include "../../lib/json/JsonNode.h"

#include <numbers>

namespace
{
/// 平面战场：第 0 行格子中心、行距
constexpr float firstRow = 112;
constexpr float rowStep = 42;
/// 城门在第几行，也是弧最靠攻方的一行
constexpr float gateRow = 5;
/// 光幕前后伸到场外多远（行），远的一头接到地平线，近的一头出屏幕
constexpr int backRow = -4;
constexpr int frontRow = 18;
/// 护城河那些格子在城墙往外一格
constexpr float wardOffset = -44;
constexpr float shatterTime = 1.1f;
constexpr float rippleTime = 1.2f;
/// 砲石打在光幕多高（占全高）
constexpr float strikeHeight = 0.42f;

float number(const JsonNode & node, float fallback)
{
	return node.isNumber() ? static_cast<float>(node.Float()) : fallback;
}

ImagePath fineTexture(const JsonNode & node)
{
	return node.isString() ? ImagePath::builtin("Data3x/" + node.String()) : ImagePath();
}

float smooth(float from, float to, float value)
{
	const float t = std::clamp((value - from) / (to - from), 0.0f, 1.0f);
	return t * t * (3 - 2 * t);
}

/// 固定的杂乱数 0~1，碎片飞散用
float noise(int seed)
{
	const float value = std::sin(seed * 12.9898f) * 43758.5453f;
	return value - std::floor(value);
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

/// 能打破的光幕在哪一行（引擎的 DESTRUCTIBLE_WALL_1～4、城门）
EWallPart partOfRow(int row)
{
	switch(row)
	{
	case 1: return EWallPart::UPPER_WALL;
	case 4: return EWallPart::OVER_GATE;
	case 5: return EWallPart::GATE;
	case 7: return EWallPart::BELOW_GATE;
	case 10: return EWallPart::BOTTOM_WALL;
	default: return EWallPart::INVALID;
	}
}
}

BattleWard::BattleWard(const BattleScene & scene, const JsonNode & config, const Layout & layout):
	scene(scene),
	layout(layout)
{
	const auto & curtain = config["curtain"];
	veil = fineTexture(curtain["veil"]);
	rain = fineTexture(curtain["rain"]);
	crack = fineTexture(curtain["crack"]);
	height = number(curtain["height"], height);
	inward = number(curtain["inward"], inward);
	tile = number(curtain["tile"], tile);
	veilAlpha = number(curtain["veilAlpha"], veilAlpha);
	rainAlpha = number(curtain["rainAlpha"], rainAlpha);
	rainSpeed = number(curtain["rainSpeed"], rainSpeed);
	// 大成的光幕更厚：照满血的格数加浓
	if(layout.wallsHealth >= 3)
	{
		veilAlpha *= number(curtain["thick"], 1.35f);
		rainAlpha *= number(curtain["thick"], 1.35f);
	}
	ward = fineTexture(config["ward"]["image"]);
	wardAlpha = number(config["ward"]["alpha"], wardAlpha);
	wardWidth = number(config["ward"]["width"], wardWidth);
	gate = fineTexture(config["gate"]["image"]);
	bolt = fineTexture(config["bolt"]);

	for(int row = backRow; row <= frontRow; ++row)
	{
		Panel panel;
		panel.row = row;
		panel.part = partOfRow(row);
		panels.push_back(panel);
	}

	const auto add = [this](const JsonNode & node, EWallPart part)
	{
		Stand stand;
		stand.image = ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["image"]), EImageBlitMode::SIMPLE);
		if(!stand.image)
			return;
		stand.picture = fineTexture(node["image"]);
		stand.brokenPicture = fineTexture(node["broken"]);
		if(node["broken"].isString())
			stand.broken = ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["broken"]), EImageBlitMode::SIMPLE);
		if(node["floating"].isString())
		{
			stand.floating = fineTexture(node["floating"]);
			if(const auto image = ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["floating"]), EImageBlitMode::SIMPLE))
				stand.floatingSize = image->dimensions();
		}
		stand.floatingUp = number(node["floatingUp"], stand.image->height());
		stand.x = number(node["x"], 0);
		stand.y = number(node["y"], 0);
		stand.scale = number(node["scale"], 1);
		stand.part = part;
		stands.push_back(stand);
	};
	for(const auto & node : config["steles"].Vector())
		add(node, EWallPart::INVALID);
	if(layout.core)
		add(config["core"], EWallPart::KEEP);
	if(layout.upperTower)
		add(config["upperTower"], EWallPart::UPPER_TOWER);
	if(layout.lowerTower)
		add(config["lowerTower"], EWallPart::BOTTOM_TOWER);
}

BattleWard::~BattleWard() = default;

BattleWard::Panel * BattleWard::find(EWallPart part)
{
	const auto found = std::find_if(panels.begin(), panels.end(), [part](const Panel & panel) { return panel.part == part && part != EWallPart::INVALID; });
	return found == panels.end() ? nullptr : &*found;
}

void BattleWard::setWall(EWallPart part, EWallState state, bool shatter)
{
	const bool destroyed = state == EWallState::DESTROYED;
	for(Stand & stand : stands)
		if(stand.part == part && part != EWallPart::INVALID)
			stand.fallen = destroyed;

	Panel * panel = find(part);
	if(!panel)
		return;
	if(destroyed && !panel->broken)
		panel->shattered = shatter ? 0 : shatterTime;
	panel->broken = destroyed;
	if(layout.wallsHealth > 0)
		panel->damage = std::clamp(1.0f - static_cast<float>(state) / layout.wallsHealth, 0.0f, 1.0f);
}

void BattleWard::setGate(EGateState state)
{
	openTarget = state == EGateState::OPENED ? 1.0f : 0.0f;
	if(state == EGateState::DESTROYED)
		setWall(EWallPart::GATE, EWallState::DESTROYED, true);
}

void BattleWard::strike(EWallPart part)
{
	for(Stand & stand : stands)
		if(stand.part == part && part != EWallPart::INVALID)
			stand.lit = 1;
	if(const Panel * panel = find(part))
		ripples.push_back({static_cast<float>(panel->row), height * strikeHeight, 0});
}

void BattleWard::flash(EWallPart part)
{
	for(Stand & stand : stands)
		if(stand.part == part)
			stand.lit = 1;
}

bool BattleWard::isCurtain(EWallPart part) const
{
	return part != EWallPart::INVALID && std::any_of(panels.begin(), panels.end(), [part](const Panel & panel) { return panel.part == part; });
}

std::optional<Point> BattleWard::target(EWallPart part) const
{
	for(const Panel & panel : panels)
	{
		if(panel.part != part || part == EWallPart::INVALID)
			continue;
		CanvasMeshVertex at;
		place(at, static_cast<float>(panel.row), height * strikeHeight);
		return Point(std::lround(at.x), std::lround(at.y));
	}
	for(const Stand & stand : stands)
	{
		if(stand.part != part)
			continue;
		const CanvasImageTransform to = scene.billboard(stand.y);
		return Point(std::lround(to.xx * stand.x + to.x0), std::lround(to.yy * (stand.y - stand.image->height() * stand.scale * 0.5f) + to.y0));
	}
	return std::nullopt;
}

std::optional<Point> BattleWard::flatTarget(EWallPart part) const
{
	for(const Stand & stand : stands)
		if(stand.part == part && part != EWallPart::INVALID)
			return Point(std::lround(stand.x), std::lround(stand.y - stand.image->height() * stand.scale * 0.5f));
	return std::nullopt;
}

Point BattleWard::muzzle(EWallPart part) const
{
	for(const Stand & stand : stands)
	{
		if(stand.part != part)
			continue;
		const CanvasImageTransform to = scene.billboard(stand.y);
		return Point(std::lround(to.xx * stand.x + to.x0), std::lround(to.yy * (stand.y - stand.floatingUp * stand.scale) + to.y0));
	}
	return Point(0, 0);
}

EWallPart BattleWard::standAt(const Point & at) const
{
	for(const Stand & stand : stands)
	{
		if(stand.part == EWallPart::INVALID || stand.fallen)
			continue;
		const CanvasImageTransform to = scene.billboard(stand.y);
		const float foot = to.yy * stand.y + to.y0;
		const float half = to.xx * stand.image->width() * stand.scale / 2;
		const float tall = to.yy * std::max<float>(stand.image->height(), stand.floatingUp + stand.floatingSize.y / 2.0f) * stand.scale;
		if(std::abs(at.x - (to.xx * stand.x + to.x0)) <= half && at.y <= foot && at.y >= foot - tall)
			return stand.part;
	}
	return EWallPart::INVALID;
}

void BattleWard::setCrowd(const std::vector<Point> & feet)
{
	// 地面按俯角压扁，身后几行以内、左右没错开的人会被挡住
	constexpr float squeeze = 0.766f;
	constexpr float halfWidth = 34;
	for(Stand & stand : stands)
	{
		const float tall = stand.image->height() * stand.scale - 20;
		stand.hiding = std::any_of(feet.begin(), feet.end(), [&](const Point & foot)
		{
			const float behind = (stand.y - foot.y) * squeeze;
			return behind > 0 && behind < tall && std::abs(foot.x - stand.x) < halfWidth;
		});
	}
}

void BattleWard::tick(uint32_t msPassed)
{
	const float passed = msPassed / 1000.0f;
	seconds += passed;
	for(Ripple & ripple : ripples)
		ripple.age += passed;
	vstd::erase_if(ripples, [](const Ripple & ripple) { return ripple.age > rippleTime; });
	for(Panel & panel : panels)
		if(panel.broken)
			panel.shattered += passed;
	for(Stand & stand : stands)
	{
		stand.lit = std::max(0.0f, stand.lit - passed * 1.6f);
		const float target = stand.hiding ? 1.0f : 0.0f;
		stand.thin = stand.thin < target ? std::min(target, stand.thin + passed * 3) : std::max(target, stand.thin - passed * 3);
	}
	const float step = passed * 4;
	opened = opened < openTarget ? std::min(openTarget, opened + step) : std::max(openTarget, opened - step);
}

EWallPart BattleWard::turretPart(const BattleHex & position)
{
	switch(position.toInt())
	{
	case BattleHex::CASTLE_CENTRAL_TOWER: return EWallPart::KEEP;
	case BattleHex::CASTLE_UPPER_TOWER: return EWallPart::UPPER_TOWER;
	case BattleHex::CASTLE_BOTTOM_TOWER: return EWallPart::BOTTOM_TOWER;
	default: return EWallPart::INVALID;
	}
}

float BattleWard::lineX(float row)
{
	// 城墙的格子是一个朝攻方的尖角（第 5 行最靠外，每行退 22），把尖角修圆
	return 470.0f + 22.0f * std::sqrt((row - gateRow) * (row - gateRow) + 0.6f);
}

float BattleWard::along(float row)
{
	return (row - gateRow) * std::hypot(rowStep, 22.0f);
}

void BattleWard::place(CanvasMeshVertex & vertex, float row, float up) const
{
	const float y = firstRow + row * rowStep;
	const float rise = up / height;
	const float x = lineX(row) + inward * rise * rise;
	const CanvasImageTransform to = scene.billboard(y);
	vertex.x = to.xx * x + to.x0;
	vertex.y = to.yy * (y - up) + to.y0;
}

float BattleWard::rippled(float row, float up) const
{
	float result = 0;
	for(const Ripple & ripple : ripples)
	{
		const float away = std::hypot(along(row) - along(ripple.row), up - ripple.up);
		const float front = 230 * ripple.age;
		const float ring = (away - front) / 16;
		result += std::exp(-ring * ring) * (1 - ripple.age / rippleTime);
	}
	return result;
}

float BattleWard::strength() const
{
	int whole = 0;
	int total = 0;
	for(const Panel & panel : panels)
	{
		if(panel.part == EWallPart::INVALID || panel.part == EWallPart::GATE)
			continue;
		++total;
		whole += panel.broken ? 0 : 1;
	}
	return total ? 0.35f + 0.65f * whole / total : 1;
}

void BattleWard::paintPanel(Canvas & canvas, const Panel & panel) const
{
	if(panel.broken)
	{
		paintShards(canvas, panel);
		return;
	}

	constexpr int columns = 6;
	constexpr int rows = 14;
	static const std::vector<int> indices = gridIndices(columns, rows);
	const float clear = panel.part == EWallPart::GATE ? opened : 0;       // 阵门让开
	if(clear >= 1)
		return;

	const auto beside = [this](int row) // 旁边那片碎了，这边的断口参差地淡掉
	{
		const int index = row - backRow;
		return index >= 0 && index < static_cast<int>(panels.size()) && panels[index].broken;
	};
	const bool openBack = beside(panel.row - 1);
	const bool openFront = beside(panel.row + 1);

	std::vector<CanvasMeshVertex> base((columns + 1) * (rows + 1));
	std::vector<CanvasMeshVertex> flow(base.size());
	for(int r = 0; r <= rows; ++r)
	{
		const float v = static_cast<float>(r) / rows; // 0 顶、1 底
		const float up = height * (1 - v);
		for(int c = 0; c <= columns; ++c)
		{
			const float u = static_cast<float>(c) / columns;
			const float row = panel.row - 0.5f + u;
			const size_t index = r * (columns + 1) + c;
			const float distance = along(row);
			const float ring = rippled(row, up);
			const float breath = 1 + 0.12f * std::sin(seconds * 0.9f + distance / 70) + 0.06f * std::sin(seconds * 2.1f - distance / 38);
			float cover = 1 - clear;
			if(openBack)
				cover *= smooth(0.0f, 0.45f + 0.5f * noise(r * 7 + panel.row), u);
			if(openFront)
				cover *= smooth(0.0f, 0.45f + 0.5f * noise(r * 5 + panel.row), 1 - u);
			cover *= smooth(static_cast<float>(backRow) - 0.5f, static_cast<float>(backRow) + 1.5f, row); // 远的一头化进雾里

			CanvasMeshVertex & still = base[index];
			place(still, row, up);
			still.u = distance / tile;
			still.v = v;
			still.alpha = std::min(1.0f, cover * veilAlpha * breath * (1 - 0.35f * panel.damage) + cover * ring * 0.5f);
			still.shade = 1 + 0.5f * ring;

			CanvasMeshVertex & moving = flow[index];
			moving = still;
			moving.u = distance / (tile * 0.62f);
			moving.v = v * 0.8f - seconds * rainSpeed;
			moving.alpha = std::min(1.0f, cover * rainAlpha * smooth(0.0f, 0.25f, v) * (1 + 0.8f * ring));
		}
	}
	canvas.drawMesh(veil, CanvasMeshBlend::NORMAL, base, indices, Point(0, 0), 255);
	canvas.drawMesh(rain, CanvasMeshBlend::NORMAL, flow, indices, Point(0, 0), 255);
	if(panel.damage > 0 && !crack.empty())
		paintCracks(canvas, panel);
}

void BattleWard::paintCracks(Canvas & canvas, const Panel & panel) const
{
	// 裂纹以打中的地方为心往四周爬，爬到两边的光幕上
	constexpr int columns = 14;
	constexpr int rows = 8;
	constexpr float spread = 1.7f; // 往两边各爬几行
	static const std::vector<int> indices = gridIndices(columns, rows);
	const float strong = smooth(0.0f, 0.65f, panel.damage) * (0.9f + 0.1f * std::sin(seconds * 3.1f + panel.row));
	const float half = height * 0.46f;
	std::vector<CanvasMeshVertex> vertices;
	for(int r = 0; r <= rows; ++r)
	{
		for(int c = 0; c <= columns; ++c)
		{
			CanvasMeshVertex vertex;
			vertex.u = static_cast<float>(c) / columns;
			vertex.v = static_cast<float>(r) / rows;
			place(vertex, panel.row + spread * (2 * vertex.u - 1), std::max(0.0f, height * strikeHeight + half * (1 - 2 * vertex.v)));
			vertex.alpha = strong;
			vertex.shade = 1.1f;
			vertices.push_back(vertex);
		}
	}
	canvas.drawMesh(crack, CanvasMeshBlend::NORMAL, vertices, indices, Point(0, 0), 255);
}

void BattleWard::paintShards(Canvas & canvas, const Panel & panel) const
{
	if(panel.shattered >= shatterTime)
		return;

	constexpr int columns = 6;
	constexpr int rows = 14;
	const float t = panel.shattered / shatterTime;
	const float factor = scene.billboard(firstRow + panel.row * rowStep).xx;
	std::vector<CanvasMeshVertex> vertices;
	std::vector<int> indices;
	for(int r = 0; r < rows; ++r)
	{
		for(int c = 0; c < columns; ++c)
		{
			for(int half = 0; half < 2; ++half)
			{
				const int seed = panel.row * 911 + (r * columns + c) * 2 + half;
				// 一格切两个三角，各自飞开：从被打中的地方往外、往城里飞，再往下掉
				const std::array<std::pair<int, int>, 3> corners = half ? std::array<std::pair<int, int>, 3>{{{0, 0}, {1, 1}, {0, 1}}} : std::array<std::pair<int, int>, 3>{{{0, 0}, {1, 0}, {1, 1}}};
				std::array<CanvasMeshVertex, 3> piece;
				float centerX = 0;
				float centerY = 0;
				for(size_t i = 0; i < corners.size(); ++i)
				{
					const float u = static_cast<float>(c + corners[i].first) / columns;
					const float v = static_cast<float>(r + corners[i].second) / rows;
					const float row = panel.row - 0.5f + u;
					place(piece[i], row, height * (1 - v));
					piece[i].u = along(row) / tile;
					piece[i].v = v;
					centerX += piece[i].x / 3;
					centerY += piece[i].y / 3;
				}
				const float outward = (noise(seed) * 1.5f - 0.35f) * 95 * factor;
				const float lift = (noise(seed + 17) - 0.25f) * 80 * factor;
				const float moveX = outward * (1 - (1 - t) * (1 - t));
				const float moveY = -lift * t + 130 * factor * t * t;
				const float spin = (noise(seed + 31) - 0.5f) * 5 * t;
				const float size = (0.7f + 0.45f * noise(seed + 43)) * (1 - 0.55f * t); // 大小不一，边落边化
				for(CanvasMeshVertex & vertex : piece)
				{
					const float dx = (vertex.x - centerX) * size;
					const float dy = (vertex.y - centerY) * size;
					vertex.x = centerX + moveX + dx * std::cos(spin) - dy * std::sin(spin);
					vertex.y = centerY + moveY + dx * std::sin(spin) + dy * std::cos(spin);
					vertex.alpha = std::clamp((1 - t) * 1.25f, 0.0f, 1.0f) * (0.4f + 0.45f * noise(seed + 5));
					vertex.shade = 1.25f - 0.3f * t;
					indices.push_back(static_cast<int>(vertices.size()));
					vertices.push_back(vertex);
				}
			}
		}
	}
	canvas.drawMesh(veil, CanvasMeshBlend::NORMAL, vertices, indices, Point(0, 0), 255);
}

void BattleWard::paintDome(Canvas & canvas) const
{
	// 远景上露出大阵的弧顶：从光幕伸到地平线的那一头升起来，拱过宗门落到屏幕右边外面
	CanvasMeshVertex foot;
	place(foot, backRow, 0);
	const float radiusX = scene.width() * 0.46f;
	const float radiusY = foot.y * 0.86f;
	constexpr int columns = 40;
	constexpr int rows = 3;
	static const std::vector<int> indices = gridIndices(columns, rows);
	const float strong = strength();
	std::vector<CanvasMeshVertex> vertices;
	for(int r = 0; r <= rows; ++r)
	{
		const float v = static_cast<float>(r) / rows;
		const float shrink = 1 - 0.16f * v;
		for(int c = 0; c <= columns; ++c)
		{
			const float u = static_cast<float>(c) / columns;
			const float angle = std::numbers::pi_v<float> * (1 - u);
			CanvasMeshVertex vertex;
			vertex.x = foot.x + radiusX + radiusX * shrink * std::cos(angle);
			vertex.y = foot.y - radiusY * shrink * std::sin(angle);
			vertex.u = u * 4;
			vertex.v = 0.01f + 0.5f * v;
			vertex.alpha = strong * 0.85f * (1 - v) * smooth(0.0f, 0.12f, u) * (1 + 0.15f * std::sin(seconds * 0.8f + u * 9));
			vertices.push_back(vertex);
		}
	}
	canvas.drawMesh(veil, CanvasMeshBlend::NORMAL, vertices, indices, Point(0, 0), 255);
}

void BattleWard::paintGround(Canvas & canvas, const std::vector<int> & stepped) const
{
	if(!gate.empty())
	{
		// 阵门脚下的阵盘：平时淡淡一圈，门开时亮
		const float bright = 0.32f + 0.68f * opened;
		const Panel & panel = panels[static_cast<size_t>(gateRow) - backRow];
		const float alpha = panel.broken ? std::max(0.0f, 1 - panel.shattered) * bright : bright;
		const float turn = seconds * (0.10f + 0.5f * opened);
		const float x = lineX(gateRow) + 4;
		const float y = firstRow + gateRow * rowStep;
		constexpr float radius = 44;
		std::vector<CanvasMeshVertex> corners;
		for(const auto & [dx, dy] : {std::pair<float, float>{-1, -1}, {1, -1}, {1, 1}, {-1, 1}})
		{
			CanvasMeshVertex vertex;
			vertex.x = x + radius * (dx * std::cos(turn) - dy * std::sin(turn));
			vertex.y = y + radius * (dx * std::sin(turn) + dy * std::cos(turn));
			vertex.u = (dx + 1) / 2;
			vertex.v = (dy + 1) / 2;
			vertex.alpha = alpha;
			corners.push_back(vertex);
		}
		canvas.drawMesh(gate, CanvasMeshBlend::NORMAL, corners, {0, 1, 2, 0, 2, 3}, Point(0, 0), 255);
	}

	if(!layout.ward || ward.empty())
		return;
	constexpr int columns = 88;
	constexpr int rows = 2;
	static const std::vector<int> indices = gridIndices(columns, rows);
	std::vector<CanvasMeshVertex> vertices;
	for(int r = 0; r <= rows; ++r)
	{
		const float v = static_cast<float>(r) / rows;
		for(int c = 0; c <= columns; ++c)
		{
			const float row = -0.6f + 11.2f * c / columns;
			float lit = 0;
			for(int at : stepped)
				lit = std::max(lit, 1 - smooth(0.4f, 1.0f, std::abs(row - at)));
			const float beat = 0.5f + 0.5f * std::sin(seconds * 6.0f);
			CanvasMeshVertex vertex;
			vertex.x = lineX(row) + wardOffset + wardWidth * (v - 0.5f);
			vertex.y = firstRow + row * rowStep;
			vertex.u = along(row) / (wardWidth * 4);
			vertex.v = v;
			// 两头渐隐；门前那一格（吊桥的位置）不算禁制，断开
			vertex.alpha = smooth(-0.6f, 0.0f, row) * (1 - smooth(10.0f, 10.6f, row)) * smooth(0.35f, 0.65f, std::abs(row - gateRow));
			vertex.alpha *= std::min(1.0f, wardAlpha * (1 + 0.18f * std::sin(seconds * 1.1f - row * 0.8f)) + lit * (0.35f + 0.25f * beat));
			vertex.shade = 1 + lit * (0.35f + 0.35f * beat);
			vertices.push_back(vertex);
		}
	}
	canvas.drawMesh(ward, CanvasMeshBlend::NORMAL, vertices, indices, Point(0, 0), 255);
}

void BattleWard::paintShadows(Canvas & canvas) const
{
	for(const Stand & stand : stands)
	{
		const auto & image = stand.fallen && stand.broken ? stand.broken : stand.image;
		CanvasImageTransformGuard guard(canvas, scene.standShadow(image->dimensions(), stand.x, stand.y, stand.scale));
		canvas.draw(image, Point(0, 0));
	}
}

void BattleWard::paintStand(Canvas & canvas, const Stand & stand) const
{
	const bool ruined = stand.fallen && stand.broken;
	const Point size = (ruined ? stand.broken : stand.image)->dimensions();
	const CanvasImageTransform at = scene.standing(size, stand.x, stand.y, stand.scale);
	const float right = at.x0 + at.xx * size.x;
	const float bottom = at.y0 + at.yy * size.y;
	std::vector<CanvasMeshVertex> frame = {{at.x0, at.y0, 0, 0}, {right, at.y0, 1, 0}, {right, bottom, 1, 1}, {at.x0, bottom, 0, 1}};
	const float cover = 1 - 0.6f * stand.thin; // 身后站着人：让开，看得见人
	for(CanvasMeshVertex & corner : frame)
		corner.alpha = cover;
	canvas.drawMesh(ruined ? stand.brokenPicture : stand.picture, CanvasMeshBlend::NORMAL, frame, {0, 1, 2, 0, 2, 3}, Point(0, 0), 255);
	if(stand.fallen || stand.floating.empty())
		return;

	const CanvasImageTransform to = scene.billboard(stand.y);
	const float phase = stand.x * 0.11f;
	const float up = stand.floatingUp + 2.2f * std::sin(seconds * 1.1f + phase) + 5 * stand.lit;
	const float width = stand.floatingSize.x * stand.scale * to.xx;
	const float tall = stand.floatingSize.y * stand.scale * to.yy;
	const float x = to.xx * stand.x + to.x0;
	const float y = to.yy * (stand.y - up * stand.scale) + to.y0;
	std::vector<CanvasMeshVertex> corners = {{x - width / 2, y - tall / 2, 0, 0}, {x + width / 2, y - tall / 2, 1, 0}, {x + width / 2, y + tall / 2, 1, 1}, {x - width / 2, y + tall / 2, 0, 1}};
	for(CanvasMeshVertex & corner : corners)
		corner.shade = 1 + 0.06f * std::sin(seconds * 1.7f + phase) + 0.9f * stand.lit;
	canvas.drawMesh(stand.floating, CanvasMeshBlend::NORMAL, corners, {0, 1, 2, 0, 2, 3}, Point(0, 0), 255);
}

void BattleWard::collect(BattleRenderer & renderer) const
{
	const auto tileOfRow = [](int row)
	{
		if(row < 0)
			return BattleHex(BattleHex::HEX_BEFORE_ALL);
		if(row >= GameConstants::BFIELD_HEIGHT)
			return BattleHex(BattleHex::HEX_AFTER_ALL);
		return BattleHex(1, row);
	};
	for(const Panel & panel : panels)
		renderer.insert(EBattleFieldLayer::WALLS, tileOfRow(panel.row), [this, &panel](BattleRenderer::RendererRef canvas) { paintPanel(canvas, panel); });
	for(const Stand & stand : stands)
	{
		const int row = static_cast<int>(std::floor((stand.y - firstRow + rowStep / 2) / rowStep));
		// 阵塔站的那格后面还能站人，画在这一行的人之后
		const bool stele = stand.part == EWallPart::INVALID;
		const auto layer = stele ? EBattleFieldLayer::WALLS : EBattleFieldLayer::OBSTACLES;
		// 阵碑嵌在光幕上：等下一行那片光幕画完再画，石座才不会被斜着往前走的光幕切掉半边
		renderer.insert(layer, tileOfRow(stele ? row + 1 : row), [this, &stand](BattleRenderer::RendererRef canvas) { paintStand(canvas, stand); });
	}
}
