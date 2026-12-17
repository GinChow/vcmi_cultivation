/*
 * MapObjectRig.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "MapObjectRig.h"

#include "render/Canvas.h"

#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"

#include <numbers>

namespace
{

constexpr float tau = 2.0f * std::numbers::pi_v<float>;

/// 树枝从根到梢分这么多档算“晚多少”，中间按比例取。梢头外面还留一成半
constexpr int branchLags = 12;
constexpr float branchReach = 1.15f;

/// 起伏图 B 通道每个逻辑像素的高度差：建筑的高度按立绘的一半算、1 对应 4 个图块（地形模组 relief.py 的 building、HEIGHT_RANGE）
constexpr float reliefPerPixel = 0.5f / 32.0f / 4.0f;
/// 起伏图 B 通道最低也有这么多，着色器靠它认出是建筑（export_mod.py 的 BUILDING_HEIGHT_FLOOR 除以 4 个图块）
constexpr float reliefFloor = 0.1f / 4.0f;

struct Wind
{
	float gust; ///< 风力 0~1
	float sway; ///< 来回摆 −1~1
};

/// 一阵阵的风：一轮三个来回，强弱有起伏，不是匀速钟摆。各谐波取整数周，首尾相接
Wind windAt(float phase, float lag)
{
	const float t = tau * (phase - lag);
	const float gust = 0.62f + 0.24f * std::sin(t + 0.5f) + 0.14f * std::sin(2 * t + 2.0f);
	return {gust, gust * (0.72f * std::sin(3 * t) + 0.28f * std::sin(5 * t + 1.1f))};
}

/// 灯火的明暗，−1~1，平均为 0。which 是哪一盏：每盏错开，不会一起亮一起暗
float beatAt(float phase, const std::array<float, 3> & beat, float which)
{
	const float shift = tau * which;
	return 0.65f * std::sin(tau * beat[0] * phase + beat[2] + shift) + 0.35f * std::sin(tau * beat[1] * phase + 2.3f * beat[2] + 2 * shift);
}

float smooth01(float x)
{
	x = std::clamp(x, 0.0f, 1.0f);
	return x * x * (3 - 2 * x);
}

/// 把一点绕中心转过去（弧度）
void turnAround(float & x, float & y, float centerX, float centerY, float by)
{
	const float dx = x - centerX;
	const float dy = y - centerY;
	x = centerX + std::cos(by) * dx - std::sin(by) * dy;
	y = centerY + std::sin(by) * dx + std::cos(by) * dy;
}

std::vector<float> evenly(float from, float to, int cells)
{
	std::vector<float> result;
	for(int i = 0; i <= cells; ++i)
		result.push_back(from + (to - from) * static_cast<float>(i) / static_cast<float>(cells));
	return result;
}

Rect rectOf(const JsonNode & node)
{
	return Rect(node[0].Integer(), node[1].Integer(), node[2].Integer(), node[3].Integer());
}

}

float MapObjectRig::Sway::at(float phase, float late) const
{
	const std::complex<float> turn = std::polar(1.0f, tau * (phase - late));
	std::complex<float> power = 1.0f;
	float result = 0;
	for(const auto & wave : waves)
	{
		power *= turn;
		result += (wave * power).real();
	}
	return result;
}

MapObjectRig::Sway MapObjectRig::makeSway(float hz, float damp, float late) const
{
	Sway result;
	const float own = tau * hz;
	for(size_t k = 0; k < gale.size(); ++k)
	{
		const float pace = tau * static_cast<float>(k + 1) / period;
		const std::complex<float> response = own * own / std::complex<float>(own * own - pace * pace, 2 * damp * own * pace);
		result.waves.push_back(gale[k] * response * std::polar(1.0f, -pace * late));
	}

	constexpr int samples = 512;
	float most = 0;
	for(int i = 0; i < samples; ++i)
		most = std::max(most, std::abs(result.at(static_cast<float>(i) / samples)));
	for(auto & wave : result.waves)
		wave /= std::max(most, 1e-6f);
	return result;
}

void MapObjectRig::loadBranch(Part & part, const JsonNode & entry) const
{
	const auto swayOf = [this](const JsonNode & node)
	{
		return makeSway(static_cast<float>(node["hz"].Float()), static_cast<float>(node["damp"].Float()), static_cast<float>(node["late"].Float()));
	};

	part.drag = static_cast<float>(entry["drag"].Float()) / period;
	part.hanging = entry["hanging"].Bool();

	struct Zone
	{
		float x, y, size;
	};
	std::vector<Zone> zones; // 小梢：梢心和管多大一圈；各股：横向中心和多宽
	if(part.kind == Kind::BRANCH)
	{
		part.sways.push_back(swayOf(entry));
		for(const JsonNode & tip : entry["tips"].Vector())
		{
			const Zone zone{static_cast<float>(tip["x"].Float()), static_cast<float>(tip["y"].Float()), 0};
			part.tips.push_back({static_cast<float>(tip["rootX"].Float()), static_cast<float>(tip["rootY"].Float()), static_cast<float>(tip["amplitude"].Float()) * tau / 360.0f});
			zones.push_back({zone.x, zone.y, std::hypot(zone.x - part.tips.back().rootX, zone.y - part.tips.back().rootY)});
			part.sways.push_back(swayOf(tip));
		}
	}
	else
	{
		for(const JsonNode & way : entry["ways"].Vector())
		{
			zones.push_back({static_cast<float>(way["x"].Float()), 0, static_cast<float>(way["width"].Float())});
			part.sways.push_back(swayOf(way));
		}
	}

	// STRAND 拴住的那条线：从左到右几个点连起来，两头外面照端点的高低
	const JsonVector & line = entry["line"].Vector();
	const auto lineAt = [&line](float x)
	{
		const auto point = [&line](size_t i) { return std::pair(static_cast<float>(line[i][0].Float()), static_cast<float>(line[i][1].Float())); };
		if(x <= point(0).first)
			return point(0).second;
		for(size_t i = 1; i < line.size(); ++i)
		{
			const auto [fromX, fromY] = point(i - 1);
			const auto [toX, toY] = point(i);
			if(x < toX)
				return std::lerp(fromY, toY, (x - fromX) / (toX - fromX));
		}
		return point(line.size() - 1).second;
	};

	// 网格：贴图等分成格，空格子（grid 里写 0）不要
	const JsonVector & grid = entry["grid"].Vector();
	const int rows = static_cast<int>(grid.size());
	const int columns = rows ? static_cast<int>(grid[0].String().size()) : 0;
	std::map<std::pair<int, int>, int> placed;
	const auto nodeAt = [&](int row, int column)
	{
		const auto [it, isNew] = placed.emplace(std::pair(row, column), static_cast<int>(part.nodes.size()));
		if(!isNew)
			return it->second;

		const float texelX = static_cast<float>(part.source.w) * static_cast<float>(column) / static_cast<float>(columns);
		const float texelY = static_cast<float>(part.source.h) * static_cast<float>(row) / static_cast<float>(rows);
		BranchNode node{};
		node.x = part.x + texelX / part.texelScale;
		node.y = part.y + texelY / part.texelScale;
		node.u = (static_cast<float>(part.source.x) + texelX) / static_cast<float>(atlasSize.x);
		node.v = (static_cast<float>(part.source.y) + texelY) / static_cast<float>(atlasSize.y);

		if(part.kind == Kind::BRANCH)
		{
			node.along = std::min(std::hypot(node.x - part.pivotX, node.y - part.pivotY) / part.height, branchReach);
			node.bend = std::pow(node.along, 0.7f) * std::pow(std::min(node.along / 0.18f, 1.0f), 1.2f);
			for(size_t i = 0; i < zones.size(); ++i) // 离梢心越近越听它的，靠近梢根又收回来
			{
				const float far = std::hypot(node.x - zones[i].x, node.y - zones[i].y) / (zones[i].size * 0.95f);
				const float fromRoot = std::hypot(node.x - part.tips[i].rootX, node.y - part.tips[i].rootY) / zones[i].size;
				part.shares.push_back(std::exp(-far * far * far * far) * std::min(fromRoot, 1.3f));
			}
		}
		else
		{
			const float down = (node.y - lineAt(node.x)) * (part.hanging ? 1.0f : -1.0f);
			node.along = std::clamp(down / part.height, 0.0f, branchReach);
			node.bend = std::pow(node.along, part.stiff);
			float total = 0;
			const size_t first = part.shares.size();
			for(const Zone & zone : zones) // 相邻两股平滑过渡
			{
				const float far = (node.x - zone.x) / zone.size;
				part.shares.push_back(std::exp(-far * far) + 1e-6f);
				total += part.shares.back();
			}
			for(size_t i = first; i < part.shares.size(); ++i)
				part.shares[i] /= total;
		}
		part.nodes.push_back(node);
		return it->second;
	};

	for(int row = 0; row < rows; ++row)
	{
		const std::string & cells = grid[row].String();
		for(int column = 0; column < columns; ++column)
		{
			if(cells[column] == '0')
				continue;
			for(const auto & [down, right] : {std::pair(0, 0), {0, 1}, {1, 1}, {0, 0}, {1, 1}, {1, 0}})
				part.indices.push_back(nodeAt(row + down, column + right));
		}
	}
}

std::shared_ptr<MapObjectRig> MapObjectRig::load(const std::string & animationName)
{
	const JsonPath path = JsonPath::builtin("SPRITES/" + animationName + "_RIG");
	if(animationName.empty() || !CResourceHandler::get()->existsResource(path))
		return nullptr;

	const JsonNode file(path);
	const JsonNode & config = file["rig"];

	auto rig = std::make_shared<MapObjectRig>();
	rig->atlas = ImagePath::builtin(config["atlas"].String());
	rig->atlasSize = Point(config["atlasSize"][0].Integer(), config["atlasSize"][1].Integer());
	rig->period = static_cast<float>(config["period"].Float());
	rig->interval = std::max<uint32_t>(1, config["interval"].Integer());
	for(size_t i = 0; i < rig->toImage.size(); ++i)
		rig->toImage[i] = static_cast<float>(config["toImage"][i].Float());

	for(const JsonNode & wave : config["wind"].Vector())
		rig->gale.push_back(std::polar(static_cast<float>(wave[0].Float()), static_cast<float>(wave[1].Float())));

	static const std::map<std::string, Kind> kinds = {
		{"swing", Kind::SWING}, {"cloth", Kind::CLOTH}, {"curtain", Kind::CURTAIN}, {"frames", Kind::FRAMES}, {"light", Kind::LIGHT},
		{"halo", Kind::HALO}, {"still", Kind::STILL}, {"flag", Kind::FLAG}, {"awning", Kind::AWNING},
		{"branch", Kind::BRANCH}, {"strand", Kind::STRAND}
	};

	for(const JsonNode & entry : config["parts"].Vector())
	{
		const auto number = [&entry](const char * name, float fallback = 0.0f)
		{
			return entry[name].isNull() ? fallback : static_cast<float>(entry[name].Float());
		};

		Part part;
		part.kind = kinds.at(entry["kind"].String());
		part.source = rectOf(entry["source"]);
		part.texelScale = number("texelScale", 1.0f);
		part.x = number("x");
		part.y = number("y");
		part.pivotX = number("pivotX");
		part.pivotY = number("pivotY");
		part.width = number("width");
		part.height = number("height");
		part.amplitude = number("amplitude");
		part.lag = number("lag");
		part.seed = number("seed");
		part.soft = number("soft");
		part.cut = number("cut", 1.0f);
		part.glow = number("glow");
		part.lift = number("lift");
		part.turn = number("turn");
		part.gust = number("gust");
		part.wave = number("wave");
		part.fold = number("fold");
		part.sway = number("sway", 0.85f);
		part.toLeft = entry["toLeft"].Bool();
		part.cover = number("cover");
		part.frontFrom = number("frontFrom", 0.0f);
		part.frontTo = number("frontTo", 1.0f);
		for(const JsonNode & y : entry["topEdge"].Vector())
			part.topEdge.push_back(static_cast<float>(y.Float()));
		for(const JsonNode & y : entry["bottomEdge"].Vector())
			part.bottomEdge.push_back(static_cast<float>(y.Float()));
		part.stiff = number("stiff", 1.0f);
		part.hang = number("hang");
		part.rest = number("rest");
		part.strips = number("strips");
		part.wall = number("wall");
		part.panels = std::max(1, static_cast<int>(number("panels", 1.0f)));
		part.which = number("which");
		part.floor = number("floor");
		part.ceiling = number("ceiling", std::numeric_limits<float>::max());
		part.frames = static_cast<int>(number("frames"));
		part.columns = std::max(1, static_cast<int>(number("columns", 1.0f)));
		part.hold = entry["hold"].Bool();
		part.ground = number("ground");
		for(size_t i = 0; i < part.edges.size() && !entry["edges"].isNull(); ++i)
			part.edges[i] = static_cast<float>(entry["edges"][i].Float());
		for(size_t i = 0; i < part.beat.size() && !entry["beat"].isNull(); ++i)
			part.beat[i] = static_cast<float>(entry["beat"][i].Float());
		part.cycles = std::max(1, static_cast<int>(number("cycles", 1.0f)));
		if(part.kind == Kind::BRANCH || part.kind == Kind::STRAND)
			rig->loadBranch(part, entry);
		rig->parts.push_back(part);
	}

	// 活动范围：把一轮里各个时刻的形状都算一遍，取最大的外框。图块只有碰到它才要跟着重画
	constexpr int samples = 96;
	for(int i = 0; i < samples; ++i)
	{
		const auto meshes = rig->makePose(static_cast<float>(i) / samples);
		for(size_t k = 0; k < meshes.size(); ++k)
			rig->parts[k].area = i == 0 ? meshes[k].area : rig->parts[k].area.include(meshes[k].area);
	}
	return rig;
}

bool MapObjectRig::touches(const Rect & area) const
{
	return std::ranges::any_of(parts, [&area](const Part & part) { return part.kind != Kind::STILL && part.area.intersectionTest(area); });
}

uint32_t MapObjectRig::stepAt(uint32_t clock, uint32_t seed) const
{
	// 满屏的建筑都在同一个节拍上换步（动作的相位照旧各自错开，见 phaseAt）。重画一次要切三张整屏的图层（物件、遮挡、起伏），
	// 时间花在切图层上，画一座和画一百座差不多；换步时刻错开的话几乎每一帧都得切，满屏时帧率少两成（2026-12-18 实测）
	static constexpr uint32_t beat = 30;
	return clock / beat * beat / interval;
}

float MapObjectRig::phaseAt(uint32_t step, uint32_t seed) const
{
	// 同一种建筑摆到哪一步也错开（黄金分割，相邻编号差得最远）
	const double seconds = static_cast<double>(step) * interval / 1000.0;
	const double turns = seconds / period + seed * 0.6180339887;
	return static_cast<float>(turns - std::floor(turns));
}

void MapObjectRig::draw(Canvas & target, const Rect & area, uint32_t step, uint32_t seed, uint8_t alpha, CanvasMeshBlend layer)
{
	Pose & pose = poses[seed];
	if(pose.step != step)
	{
		pose.meshes = makePose(phaseAt(step, seed));
		pose.step = step;
	}

	for(const Mesh & mesh : pose.meshes)
	{
		// 照在墙上的灯光不是东西，不进遮罩
		if(!mesh.area.intersectionTest(area) || (layer != CanvasMeshBlend::NORMAL && mesh.blend == CanvasMeshBlend::LIGHT))
			continue;
		target.drawMesh(atlas, layer == CanvasMeshBlend::NORMAL ? mesh.blend : layer, mesh.vertices, mesh.indices, Point(0, 0) - area.topLeft(), alpha);
	}
}

std::vector<MapObjectRig::Mesh> MapObjectRig::makePose(float whole) const
{
	std::vector<Mesh> result;
	for(const Part & part : parts)
	{
		const float turns = whole * static_cast<float>(part.cycles);
		const float phase = turns - std::floor(turns);
		switch(part.kind)
		{
			case Kind::SWING:
				result.push_back(makeSwing(part, phase));
				break;
			case Kind::CLOTH:
			case Kind::FLAG:
				result.push_back(makeCloth(part, phase));
				break;
			case Kind::AWNING:
				result.push_back(makeAwning(part, phase));
				break;
			case Kind::CURTAIN:
				result.push_back(makeCurtain(part, phase));
				break;
			case Kind::FRAMES:
				result.push_back(makeFrames(part, phase));
				break;
			case Kind::LIGHT:
				result.push_back(makeLight(part, phase));
				break;
			case Kind::HALO:
				result.push_back(makeHalo(part, phase));
				break;
			case Kind::STILL:
				result.push_back(makeStill(part));
				break;
			case Kind::BRANCH:
			case Kind::STRAND:
				result.push_back(makeBranch(part, phase));
				break;
		}
		finish(result.back(), part);
	}
	return result;
}

void MapObjectRig::addGrid(Mesh & mesh, const Part & part, const std::vector<float> & xs, const std::vector<float> & ys, const std::function<Placed(float, float)> & place) const
{
	const int base = static_cast<int>(mesh.vertices.size());
	const int columns = static_cast<int>(xs.size());

	for(float y : ys)
	{
		for(float x : xs)
		{
			const Placed to = place(x, y);
			CanvasMeshVertex vertex;
			vertex.x = toImage[0] * to.x + toImage[1] * to.y + toImage[2];
			vertex.y = toImage[3] * to.x + toImage[4] * to.y + toImage[5];
			vertex.u = (static_cast<float>(part.source.x) + (x - part.x) * part.texelScale) / static_cast<float>(atlasSize.x);
			vertex.v = (static_cast<float>(part.source.y) + (y - part.y) * part.texelScale) / static_cast<float>(atlasSize.y);
			vertex.shade = to.shade;
			mesh.vertices.push_back(vertex);
		}
	}

	for(int row = 0; row + 1 < static_cast<int>(ys.size()); ++row)
	{
		for(int column = 0; column + 1 < columns; ++column)
		{
			const int corner = base + row * columns + column;
			for(int offset : {0, 1, columns + 1, 0, columns + 1, columns})
				mesh.indices.push_back(corner + offset);
		}
	}
}

void MapObjectRig::finish(Mesh & mesh, const Part & part)
{
	if(mesh.vertices.empty())
		return;

	for(CanvasMeshVertex & vertex : mesh.vertices)
		vertex.height = std::clamp((part.ground - vertex.y) * reliefPerPixel, reliefFloor, 1.0f);

	const auto [left, right] = std::ranges::minmax(mesh.vertices | std::views::transform(&CanvasMeshVertex::x));
	const auto [top, bottom] = std::ranges::minmax(mesh.vertices | std::views::transform(&CanvasMeshVertex::y));
	const Point corner(static_cast<int>(std::floor(left)), static_cast<int>(std::floor(top)));
	mesh.area = Rect(corner, Point(static_cast<int>(std::ceil(right)), static_cast<int>(std::ceil(bottom))) - corner);
}

MapObjectRig::Mesh MapObjectRig::makeSwing(const Part & part, float phase) const
{
	const float sway = windAt(phase, part.lag).sway;
	const float later = windAt(phase, part.lag + 0.06f).sway;
	const float angle = part.amplitude * sway * tau / 360.0f;
	const float tail = part.soft * (later - 0.5f * sway) * tau / 360.0f;
	const float tailY = part.pivotY + part.cut * part.height;
	const float shade = 1.0f + part.glow * (beatAt(phase, part.beat, part.which) + part.lift);

	const float narrow = 1.0f - part.turn * (0.5f - 0.5f * std::cos(tau * phase + 0.8f));

	const float right = part.x + static_cast<float>(part.source.w) / part.texelScale;
	const float bottom = part.y + static_cast<float>(part.source.h) / part.texelScale;

	// 穗子从 cut 处起另外再弯一点：那里多放几行，弯得圆
	std::vector<float> rows = {part.y};
	if(part.soft != 0.0f && tailY > part.y && tailY < bottom)
		for(float y : evenly(tailY, bottom, 4))
			rows.push_back(y);
	else
		rows.push_back(bottom);

	Mesh mesh;
	addGrid(mesh, part, {part.x, right}, rows, [&](float x, float y) -> Placed
	{
		if(y > tailY && bottom > tailY)
			turnAround(x, y, part.pivotX, tailY, tail);
		x = part.pivotX + (x - part.pivotX) * narrow;
		turnAround(x, y, part.pivotX, part.pivotY, angle);
		return {x, y, shade};
	});
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeCloth(const Part & part, float phase) const
{
	// 一节节接着走，每节长度不变，所以不会被拉长；越往下角度越大、越晚，风是一道波传下去的
	constexpr int segments = 32;
	std::array<float, segments + 1> shiftX{};
	std::array<float, segments + 1> placeY{};
	const float segment = part.height / segments;
	const float twist = tau * part.seed;
	const bool isFlag = part.kind == Kind::FLAG;
	const float lean = isFlag ? -1.0f : 1.0f; // 旗：风大时往上抬，风小时垂下来
	const auto belowHook = [&part](float down) { return std::clamp((down - part.hang) / (1.0f - part.hang), 0.0f, 1.0f); };

	for(int i = 1; i <= segments; ++i)
	{
		const float down = belowHook(static_cast<float>(i) / segments);
		const Wind wind = windAt(phase, part.lag + 0.11f * down / part.stiff);
		const float wave = part.wave * std::sin(tau * (4 * phase - down / part.stiff) - twist);
		const float bend = part.stiff > 1.5f ? 0.25f + 0.75f * down : std::pow(down, 0.9f);
		const float angle = bend * (part.amplitude * (lean * part.gust * (wind.gust - 0.62f) * 1.6f + part.sway * wind.sway + wave) + part.rest) * tau / 360.0f;
		shiftX[i] = shiftX[i - 1] + segment * std::sin(angle);
		placeY[i] = placeY[i - 1] + segment * std::cos(angle);
	}
	if(part.wall > 0.0f)
	{
		for(int i = 1; i <= segments; ++i)
		{
			if(shiftX[i] > 0.0f)
				shiftX[i] = part.wall * std::tanh(shiftX[i] / part.wall);
			shiftX[i] -= part.wall * static_cast<float>(i) / segments;
		}
	}

	const float right = part.x + static_cast<float>(part.source.w) / part.texelScale;
	const float bottom = part.y + static_cast<float>(part.source.h) / part.texelScale;
	const float ripple = 0.018f * part.amplitude / 9.0f * part.height * part.wave * 1.4f / part.stiff;

	// 旗转成“杆在上、飘的一头朝下”，照布来算，算完再转回去
	const float side = part.toLeft ? -1.0f : 1.0f;
	const float before = isFlag ? (part.toLeft ? right - part.pivotX : part.pivotX - part.x) : part.pivotY - part.y;
	const float beyond = isFlag ? (part.toLeft ? part.pivotX - part.x : right - part.pivotX) : bottom - part.pivotY;
	std::vector<float> alongs = {-before};
	for(float along : evenly(0.0f, part.height, segments))
		alongs.push_back(along);
	alongs.push_back(std::max(beyond, part.height));

	std::vector<float> columns = evenly(part.x, right, 6);
	std::vector<float> rows;
	if(isFlag)
	{
		columns.clear();
		for(float along : alongs)
			columns.push_back(part.pivotX + side * along);
		rows = evenly(part.y, bottom, 6);
	}
	else
	{
		for(float along : alongs)
			rows.push_back(part.pivotY + along);
	}

	Mesh mesh;
	addGrid(mesh, part, columns, rows, [&](float x, float y) -> Placed
	{
		const float along = isFlag ? side * (x - part.pivotX) : y - part.pivotY; // 离挂着的那条边多远
		if(along <= 0.0f)
			return {x, y, 1.0f};

		const float position = std::min(along / segment, static_cast<float>(segments));
		const int index = std::min(static_cast<int>(position), segments - 1);
		const float inside = position - static_cast<float>(index);
		const float length = std::min(along / part.height, 1.0f);
		const float down = belowHook(length);
		const float shift = std::lerp(shiftX[index], shiftX[index + 1], inside);
		const float place = std::lerp(placeY[index], placeY[index + 1], inside) + std::max(0.0f, along - part.height);

		// 布面翻动：横向每个位置再差一点相位，左右边一前一后；朝光那面亮、背光那面暗，跟着波走
		const float across = (isFlag ? y - part.pivotY : x - part.pivotX) / std::max(part.width, 1.0f);
		const float turn = tau * (4 * phase - 1.15f * down - 0.55f * across) - twist;
		const float torn = part.strips > 0.0f ? 0.012f * part.height * smooth01((length - part.strips) / (1.0f - part.strips)) : 0.0f;
		const float sideways = shift + (ripple * std::pow(down, 1.1f) + torn) * std::sin(turn);
		const float shade = 1.0f + part.fold * smooth01(down * 1.6f) * std::cos(turn);
		if(isFlag)
			return {part.pivotX + side * place, y + sideways, shade};
		return {x + sideways, part.pivotY + place, shade};
	});
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeAwning(const Part & part, float phase) const
{
	// 四角不动，前檐两头绑着、中间最松，布面上有波纹斜着走过。只有上下动，每列各算各的
	Mesh mesh;
	const int columns = static_cast<int>(std::min(part.topEdge.size(), part.bottomEdge.size()));
	if(columns < 2)
		return mesh;

	const float right = part.x + static_cast<float>(part.source.w) / part.texelScale;
	const float bottom = part.y + static_cast<float>(part.source.h) / part.texelScale;

	// 布的左右两边外面各多放一列，毛边才不会被切掉
	std::vector<float> xs = evenly(part.pivotX, part.pivotX + part.width, columns - 1);
	xs.insert(xs.begin(), part.x);
	xs.push_back(right);

	const auto heightAt = [columns](const std::vector<float> & edge, float across)
	{
		const float position = across * static_cast<float>(columns - 1);
		const int index = std::min(static_cast<int>(position), columns - 2);
		return std::lerp(edge[index], edge[index + 1], position - static_cast<float>(index));
	};

	constexpr int cells = 10;
	for(int row = -1; row <= cells + 1; ++row)
	{
		for(float x : xs)
		{
			const float across = std::clamp((x - part.pivotX) / part.width, 0.0f, 1.0f);
			const float top = heightAt(part.topEdge, across);
			const float deep = std::max(heightAt(part.bottomEdge, across) - top, 1.0f);
			const float y = row < 0 ? part.y : (row > cells ? bottom : top + deep * static_cast<float>(row) / cells);

			const Wind wind = windAt(phase, part.lag + 0.05f * across);
			const float loose = std::pow(std::max(0.0f, std::sin(tau / 2 * std::clamp((across - part.frontFrom) / (part.frontTo - part.frontFrom), 0.0f, 1.0f))), 1.5f);
			const float middle = std::pow(std::max(0.0f, std::sin(tau / 2 * across)), 1.2f);

			// 幅度是按摆到的地方定的，从布上这一点反过来找它落在哪儿，来回试几次就准了
			float toY = y;
			float shade = 1.0f;
			for(int attempt = 0; attempt < 4; ++attempt)
			{
				const float down = (toY - top) / deep;
				const float inside = std::clamp(down, 0.0f, 1.0f);
				const float front = loose * inside;
				const float inner = middle * 4 * inside * (1 - inside);
				const float turn = tau * (4 * phase - 0.9f * across - 0.6f * down + part.seed);
				toY = y + part.amplitude * part.height * (front * std::pow(inside, 0.3f) * (wind.sway - 0.9f * (wind.gust - 0.62f)) + part.wave * (0.6f * front + 0.7f * inner) * std::sin(turn));
				shade = 1.0f + part.fold * std::max(inner, front) * std::cos(turn);
			}

			CanvasMeshVertex vertex;
			vertex.x = toImage[0] * x + toImage[1] * toY + toImage[2];
			vertex.y = toImage[3] * x + toImage[4] * toY + toImage[5];
			vertex.u = (static_cast<float>(part.source.x) + (x - part.x) * part.texelScale) / static_cast<float>(atlasSize.x);
			vertex.v = (static_cast<float>(part.source.y) + (y - part.y) * part.texelScale) / static_cast<float>(atlasSize.y);
			vertex.shade = shade;
			mesh.vertices.push_back(vertex);
		}
	}

	const int width = static_cast<int>(xs.size());
	for(int row = 0; row < cells + 2; ++row)
		for(int column = 0; column + 1 < width; ++column)
			for(int offset : {0, 1, width + 1, 0, width + 1, width})
				mesh.indices.push_back(row * width + column + offset);
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeCurtain(const Part & part, float phase) const
{
	const float left = part.pivotX;
	const float right = part.pivotX + part.width;
	const auto topAt = [&part](float x) { return part.edges[0] * x + part.edges[1]; };
	const auto bottomAt = [&part](float x) { return part.edges[2] * x + part.edges[3]; };
	const float length = bottomAt((left + right) / 2) - topAt((left + right) / 2);
	const float sheetRight = part.x + static_cast<float>(part.source.w) / part.texelScale;

	/// 第 j 幅在离顶边 down 成的地方偏多少、亮多少
	const auto panelAt = [&](int j, float down, float within)
	{
		const Wind wind = windAt(phase, part.lag + 0.05f * static_cast<float>(j) + 0.06f * down);
		const float swing = part.amplitude * tau / 360.0f * (0.8f * wind.sway + 0.35f * (wind.gust - 0.62f) + 0.3f * std::sin(tau * (4 * phase - 0.5f * down) + 1.9f * static_cast<float>(j)));
		const float shade = 1.0f + part.fold * down * std::sin(tau * (4 * phase - 0.6f * down - 0.5f * within) + 1.9f * static_cast<float>(j));
		return std::pair(length * std::pow(down, 1.35f) * swing, shade);
	};

	Mesh mesh;
	constexpr int perPanel = 4;
	const std::vector<float> downs = {-0.12f, 0.0f, 0.15f, 0.3f, 0.45f, 0.6f, 0.75f, 0.9f, 1.0f, 1.15f};
	const float panelWidth = part.width / static_cast<float>(part.panels);

	// 相邻两幅的偏移在接缝两侧各三成宽里过渡，布不会裂开；网格的行顺着门帘上下两条斜边
	std::vector<float> xs = {part.x};
	for(int j = 0; j < part.panels * perPanel; ++j)
		xs.push_back(left + panelWidth * static_cast<float>(j) / perPanel);
	xs.push_back(right);
	xs.push_back(sheetRight);

	const int columns = static_cast<int>(xs.size());
	for(float down : downs)
	{
		for(float x : xs)
		{
			const float inside = std::clamp(x, left, right);
			const float y = topAt(inside) + down * (bottomAt(inside) - topAt(inside));
			const float position = std::clamp((inside - left) / panelWidth, 0.0f, static_cast<float>(part.panels) - 0.001f);
			const int j = static_cast<int>(position);
			const float within = position - static_cast<float>(j);
			const float depth = std::max(down, 0.0f);

			auto [shift, shade] = panelAt(j, depth, within);
			const int neighbour = within < 0.3f ? j - 1 : (within > 0.7f ? j + 1 : j);
			if(neighbour != j && neighbour >= 0 && neighbour < part.panels)
			{
				const float share = 0.5f * (1.0f - smooth01((within < 0.5f ? within : 1.0f - within) / 0.3f));
				const auto [otherShift, otherShade] = panelAt(neighbour, depth, neighbour < j ? 1.0f : 0.0f);
				shift = std::lerp(shift, otherShift, share);
				shade = std::lerp(shade, otherShade, share);
			}

			// 两头挨着门柱，别穿过去
			const float edge = std::min(smooth01((inside - left) / 14.0f), smooth01((right - inside) / 14.0f));
			const float toX = x + shift * (0.35f + 0.65f * edge);
			const float toY = y - 0.35f * std::abs(shift);

			CanvasMeshVertex vertex;
			vertex.x = toImage[0] * toX + toImage[1] * toY + toImage[2];
			vertex.y = toImage[3] * toX + toImage[4] * toY + toImage[5];
			vertex.u = (static_cast<float>(part.source.x) + (x - part.x) * part.texelScale) / static_cast<float>(atlasSize.x);
			vertex.v = (static_cast<float>(part.source.y) + (y - part.y) * part.texelScale) / static_cast<float>(atlasSize.y);
			vertex.shade = shade;
			mesh.vertices.push_back(vertex);
		}
	}
	for(int row = 0; row + 1 < static_cast<int>(downs.size()); ++row)
		for(int column = 0; column + 1 < columns; ++column)
			for(int offset : {0, 1, columns + 1, 0, columns + 1, columns})
				mesh.indices.push_back(row * columns + column + offset);
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeFrames(const Part & part, float phase) const
{
	// 相邻两帧叠着画，后一帧按走到哪儿渐渐显出来，五六帧一秒的烟也不一跳一跳；hold 的只画当前这一帧。
	// 两张半透明的图叠在一起比一张透，前一帧要少减一点，总的浓淡才不变：不透明的（cover 为 1）前一帧原样垫底
	const float position = phase * static_cast<float>(part.frames);
	const int current = static_cast<int>(position) % part.frames;
	const float blend = position - std::floor(position);

	Mesh mesh;
	for(int i = 0; i < (part.hold ? 1 : 2); ++i)
	{
		const int frame = (current + i) % part.frames;
		Part cell = part;
		cell.source.x += frame % part.columns * part.source.w;
		cell.source.y += frame / part.columns * part.source.h;
		const size_t first = mesh.vertices.size();
		addGrid(mesh, cell, {part.x, part.x + static_cast<float>(part.source.w) / part.texelScale}, {part.y, part.y + static_cast<float>(part.source.h) / part.texelScale},
			[](float x, float y) -> Placed { return {x, y, 1.0f}; });
		for(size_t k = first; k < mesh.vertices.size(); ++k)
			mesh.vertices[k].alpha = part.hold ? 1.0f : (i == 0 ? (1.0f - blend) / (1.0f - part.cover * blend) : blend);
	}
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeLight(const Part & part, float phase) const
{
	// 本体底图是按灯火最暗时画的，这里按现在亮多少往上加
	const float light = std::max(0.0f, std::min(beatAt(phase, part.beat, part.which) + part.lift, part.ceiling) - part.floor) * part.amplitude;

	Mesh mesh;
	mesh.blend = CanvasMeshBlend::LIGHT;
	addGrid(mesh, part, {part.x, part.x + static_cast<float>(part.source.w) / part.texelScale}, {part.y, part.y + static_cast<float>(part.source.h) / part.texelScale},
		[light](float x, float y) -> Placed { return {x, y, light}; });
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeHalo(const Part & part, float phase) const
{
	// 贴图按最亮（1.4 倍）存，这里往下减，透明度才不会超过 1
	constexpr float brightest = 1.4f;
	const float angle = part.amplitude * windAt(phase, part.lag).sway * tau / 360.0f;
	const float light = std::clamp(0.75f + 0.45f * (beatAt(phase, part.beat, part.which) + part.lift), 0.0f, brightest);

	Mesh mesh = makeStill(part);
	for(CanvasMeshVertex & vertex : mesh.vertices)
		vertex.alpha = light / brightest;

	// 光圈比部件大得多，转动只当作跟着挂点平移：部件中心移到哪儿，光圈就移到哪儿
	float centerX = part.x + static_cast<float>(part.source.w) / part.texelScale / 2;
	float centerY = part.y + static_cast<float>(part.source.h) / part.texelScale / 2;
	const float fromX = centerX;
	const float fromY = centerY;
	turnAround(centerX, centerY, part.pivotX, part.pivotY, angle);
	for(CanvasMeshVertex & vertex : mesh.vertices)
	{
		vertex.x += toImage[0] * (centerX - fromX) + toImage[1] * (centerY - fromY);
		vertex.y += toImage[3] * (centerX - fromX) + toImage[4] * (centerY - fromY);
	}
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeStill(const Part & part) const
{
	Mesh mesh;
	addGrid(mesh, part, {part.x, part.x + static_cast<float>(part.source.w) / part.texelScale}, {part.y, part.y + static_cast<float>(part.source.h) / part.texelScale},
		[](float x, float y) -> Placed { return {x, y, 1.0f}; });
	return mesh;
}

MapObjectRig::Mesh MapObjectRig::makeBranch(const Part & part, float phase) const
{
	// 先把每档“晚多少”的偏摆算好，各点按离根多远取中间值
	const auto tableOf = [&part, phase](const Sway & sway)
	{
		std::array<float, branchLags> table{};
		for(int i = 0; i < branchLags; ++i)
			table[i] = sway.at(phase, part.drag * branchReach * static_cast<float>(i) / (branchLags - 1));
		return table;
	};
	const auto lookUp = [](const std::array<float, branchLags> & table, float along)
	{
		const float position = along / branchReach * (branchLags - 1);
		const int index = std::min(static_cast<int>(position), branchLags - 2);
		return std::lerp(table[index], table[index + 1], position - static_cast<float>(index));
	};

	std::vector<std::array<float, branchLags>> tables;
	std::vector<float> tipAngles;
	if(part.kind == Kind::BRANCH)
	{
		tables.push_back(tableOf(part.sways[0]));
		for(size_t i = 0; i < part.tips.size(); ++i)
			tipAngles.push_back(part.sways[i + 1].at(phase) * part.tips[i].amplitude);
	}
	else
	{
		for(const Sway & sway : part.sways)
			tables.push_back(tableOf(sway));
	}

	Mesh mesh;
	mesh.indices = part.indices;
	mesh.vertices.reserve(part.nodes.size());
	const size_t shareCount = part.kind == Kind::BRANCH ? part.tips.size() : part.sways.size();
	for(size_t n = 0; n < part.nodes.size(); ++n)
	{
		const BranchNode & node = part.nodes[n];
		const float * shares = part.shares.data() + n * shareCount;
		float toX = node.x;
		float toY = node.y;
		if(part.kind == Kind::BRANCH)
		{
			const float angle = lookUp(tables[0], node.along) * node.bend * part.amplitude * tau / 360.0f;
			toX -= (node.y - part.pivotY) * angle;
			toY += (node.x - part.pivotX) * angle;
			for(size_t i = 0; i < shareCount; ++i)
			{
				toX -= (node.y - part.tips[i].rootY) * tipAngles[i] * shares[i];
				toY += (node.x - part.tips[i].rootX) * tipAngles[i] * shares[i];
			}
		}
		else
		{
			float shift = 0;
			for(size_t i = 0; i < shareCount; ++i)
				shift += lookUp(tables[i], node.along) * shares[i];
			shift *= node.bend * part.amplitude;
			toX += shift;
			toY += std::abs(shift) * (part.hanging ? -0.12f : 0.12f);
		}

		CanvasMeshVertex vertex;
		vertex.x = toImage[0] * toX + toImage[1] * toY + toImage[2];
		vertex.y = toImage[3] * toX + toImage[4] * toY + toImage[5];
		vertex.u = node.u;
		vertex.v = node.v;
		mesh.vertices.push_back(vertex);
	}
	return mesh;
}
