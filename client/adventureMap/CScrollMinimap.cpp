/*
 * CScrollMinimap.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CScrollMinimap.h"

#include "AdventureMapInterface.h"

#include "../CPlayerInterface.h"
#include "../CServerHandler.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../PlayerLocalState.h"
#include "../widgets/Images.h"
#include "../mapView/mapHandler.h"
#include "render/Canvas.h"
#include "render/IScreenHandler.h"

#include "../../lib/callback/CCallback.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/ObjectTemplate.h"
#include "../../lib/mapping/CMap.h"

#include <tbb/parallel_for.h>

namespace
{
/// 离目标还差多少，按时间常数慢慢追
float approach(float value, float target, float msPassed, float timeConstant)
{
	return target + (value - target) * std::exp(-msPassed / timeConstant);
}

constexpr float enemyTurnShade = 0.62f;
constexpr float referenceSize = 72.0f;
}

bool CScrollMinimap::available()
{
	return MinimapScrollStyle::get() && ENGINE->screenHandler().isGpuRenderingEnabled();
}

std::string CScrollMinimap::colorName(const PlayerColor & player)
{
	static const std::array<std::string, PlayerColor::PLAYER_LIMIT_I> names = {"red", "blue", "tan", "green", "orange", "purple", "teal", "pink"};
	return player.isValidPlayer() ? names[player.getNum()] : "neutral";
}

CScrollMinimap::CScrollMinimap(const Rect & position, std::shared_ptr<const MinimapScrollStyle> styleToUse)
	: CMinimap(position)
	, style(styleToUse)
	, scroll(std::move(styleToUse))
{
	// 基类按地图的长宽比缩过，这里要布局给的整块
	pos.x = aiShield->pos.x;
	pos.y = aiShield->pos.y;
	pos.w = position.w;
	pos.h = position.h;

	const auto started = std::chrono::steady_clock::now();
	const CMap & map = *GAME->map().getMap();
	std::vector<MinimapTerrain> terrains;
	for(int level = 0; level < map.levels(); ++level)
		terrains.push_back(MinimapTerrain::read(map, level));

	levels.resize(terrains.size());
	tbb::parallel_for(size_t(0), terrains.size(), [&](size_t level)
	{
		levels[level] = std::make_unique<MinimapPainting>(style, std::move(terrains[level]));
	});

	logGlobal->info("Scroll minimap painted: %d level(s) of %dx%d in %d ms", static_cast<int>(map.levels()), map.width, map.height, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());

	towns = map.getObjects<CGTownInstance>();
	for(const CGObjectInstance * object : map.getObjects())
	{
		if(!object || !object->asOwnable() || object->ID == Obj::TOWN || object->ID == Obj::HERO || object->ID == Obj::PRISON)
			continue;
		const int3 door = object->visitablePos();
		if(!map.isInTheMap(door))
			continue;
		const auto at = levels.at(door.z)->place(static_cast<float>(door.x) + 0.5f, static_cast<float>(door.y) + 1.0f);
		flaggedPlaces.push_back({object->id, door.z, at.first, at.second});
	}
	update();
}

CScrollMinimap::~CScrollMinimap() = default;

MinimapPainting * CScrollMinimap::painting() const
{
	return currentLevel >= 0 && currentLevel < static_cast<int>(levels.size()) ? levels[currentLevel].get() : nullptr;
}

/// 画布单位就按前沿宽 418 定（工具链里的横卷），换成布局给的宽度
static constexpr float frontUnits = 418.0f;

MinimapView CScrollMinimap::view() const
{
	return {static_cast<float>(pos.x) + static_cast<float>(pos.w) * 0.5f, static_cast<float>(pos.y + pos.h), static_cast<float>(pos.w) / frontUnits};
}

MinimapCamera CScrollMinimap::camera() const
{
	return MinimapCamera(*style, painting()->getTerrain().size, frontUnits, lookX, lookY);
}

void CScrollMinimap::update()
{
	const int3 mapSize = GAME->interface()->cb->getMapSize();
	for(const auto & level : levels)
	{
		const MinimapTerrain & terrain = level->getTerrain();
		std::vector<uint8_t> visible(static_cast<size_t>(terrain.size) * terrain.size, 0);
		for(int y = 0; y < mapSize.y; ++y)
			for(int x = 0; x < mapSize.x; ++x)
				visible[terrain.index(x + terrain.left, y + terrain.top)] = GAME->interface()->cb->isVisible(int3(x, y, terrain.level));
		level->setExplored(std::move(visible), false);
	}
	heroMarks.clear();
	refreshHeroes(0);
	refreshTowns();
}

void CScrollMinimap::updateTiles(const FowTilesType & positions)
{
	std::vector<std::pair<int3, bool>> tiles;
	tiles.reserve(positions.size());
	for(const int3 & tile : positions)
		tiles.emplace_back(tile, GAME->interface()->cb->isVisible(tile));
	for(const auto & level : levels)
		level->setExplored(tiles);
}

/// 宗门的山随流派和档次换（外观模板 sect-<派><档>，见 CGTownInstance::updateAppearance）；不是山的城画成山门楼阁
const std::string & CScrollMinimap::townSprite(const CGTownInstance & town) const
{
	static const std::string gate = "gate";
	return town.appearance && style->sprite(town.appearance->stringID) ? town.appearance->stringID : gate;
}

void CScrollMinimap::refreshTowns()
{
	std::vector<std::vector<MinimapPainting::Town>> placed(levels.size());
	for(const CGTownInstance * town : towns)
	{
		const int3 door = town->visitablePos();
		if(door.z < 0 || door.z >= static_cast<int>(levels.size()))
			continue;
		const auto at = levels[door.z]->place(static_cast<float>(door.x) + 0.5f, static_cast<float>(door.y) + 1.0f);
		placed[door.z].push_back({at.first, at.second, townSprite(*town)});
	}
	for(size_t level = 0; level < levels.size(); ++level)
		levels[level]->setTowns(placed[level]);
}

void CScrollMinimap::onMapViewMoved(const Rect & visibleArea, int mapLevel)
{
	currentLevel = std::clamp(mapLevel, 0, static_cast<int>(levels.size()) - 1);

	// 开局就弹出剧情窗时，要等关掉才有第一次 animate，先按平铺的范围摆一个
	if(!groundViewKnown)
	{
		groundView.centerX = static_cast<float>(visibleArea.x) + static_cast<float>(visibleArea.w) * 0.5f;
		groundView.centerY = static_cast<float>(visibleArea.y) + static_cast<float>(visibleArea.h) * 0.5f;
		groundView.halfWidth = static_cast<float>(visibleArea.w) * 0.5f;
		groundView.halfHeight = static_cast<float>(visibleArea.h) * 0.5f;
	}
}

void CScrollMinimap::refreshCovered()
{
	for(const auto & level : levels)
		level->setHidden(covered);
}

void CScrollMinimap::setAIRadar(bool on)
{
	enemyTurn = on;
	// 一台机器上几个人轮着玩：别人的回合里不给看自己探过的地方
	covered = on && GAME->server().howManyPlayerInterfaces() > 1;
	refreshCovered();
	if(!on)
		update();
}

void CScrollMinimap::setHotseatWait()
{
	enemyTurn = true;
	covered = true;
	refreshCovered();
}

void CScrollMinimap::animate(uint32_t msPassed, const MapGroundView & newView)
{
	groundView = newView;
	groundViewKnown = true;
	const float ms = static_cast<float>(msPassed);
	const MinimapPainting * current = painting();
	if(!current)
		return;

	const auto center = current->place(groundView.centerX, groundView.centerY);
	const float size = static_cast<float>(current->getTerrain().size);
	const float targetX = std::clamp(center.first / size * 2.0f - 1.0f, -1.0f, 1.0f);
	const float targetY = std::clamp(center.second / size * 2.0f - 1.0f, -1.0f, 1.0f);
	if(!lookKnown)
	{
		lookX = targetX;
		lookY = targetY;
		lookKnown = true;
	}
	else if(!pressed && !enemyTurn)
	{
		static constexpr float followMs = 220.0f;
		lookX = approach(lookX, targetX, ms, followMs);
		lookY = approach(lookY, targetY, ms, followMs);
	}

	static constexpr float fadeMs = 160.0f;
	shade = approach(shade, enemyTurn ? enemyTurnShade : 1.0f, ms, fadeMs);
	frameAlpha = approach(frameAlpha, enemyTurn ? 0.0f : 1.0f, ms, fadeMs);
	for(const auto & level : levels)
		level->tick(msPassed);

	// 宗门升档、换派不会另外通知小地图，隔一会儿看一眼
	static constexpr uint32_t townCheckMs = 500;
	sinceTownCheck += msPassed;
	if(sinceTownCheck >= townCheckMs)
	{
		sinceTownCheck = 0;
		refreshTowns();
	}

	refreshHeroes(ms);
}

void CScrollMinimap::refreshHeroes(float msPassed)
{
	std::map<ObjectInstanceID, HeroMark> marks;
	for(const PlayerColor & player : PlayerColor::ALL_PLAYERS())
	{
		if(GAME->interface()->cb->getPlayerStatus(player, false) != EPlayerStatus::INGAME)
			continue;
		for(const CGHeroInstance * hero : GAME->interface()->cb->getHeroes(player))
		{
			const int3 tile = hero->visitablePos();
			if(tile.z < 0 || tile.z >= static_cast<int>(levels.size()) || hero->isGarrisoned())
				continue;
			const auto at = levels[tile.z]->place(static_cast<float>(tile.x) + 0.5f, static_cast<float>(tile.y) + 0.4f);
			HeroMark mark{tile.z, at.first, at.second};
			const auto known = heroMarks.find(hero->id);
			// 一格一格走的补中间位置；传送、换层直接过去
			static constexpr float jump = 3.0f;
			static constexpr float stepMs = 90.0f;
			if(known != heroMarks.end() && known->second.level == mark.level && std::hypot(known->second.x - mark.x, known->second.y - mark.y) < jump)
			{
				mark.x = approach(known->second.x, mark.x, msPassed, stepMs);
				mark.y = approach(known->second.y, mark.y, msPassed, stepMs);
			}
			marks.emplace(hero->id, mark);
		}
	}
	heroMarks = std::move(marks);
}

void CScrollMinimap::addMarks(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const MinimapCamera & camera) const
{
	const MinimapPainting & current = *painting();
	const float size = static_cast<float>(current.getTerrain().size);
	// 大图上矿多，小旗收小些，不盖住山水
	const float pennon = std::clamp(std::sqrt(referenceSize / size), 0.6f, 1.0f);
	// 城挤的图上旗和印也收些，但比宗门收得少，还要看得清颜色
	const float crowded = std::sqrt(current.getTownScale());
	const auto place = view();

	for(const FlaggedPlace & flagged : flaggedPlaces)
	{
		if(flagged.level != currentLevel || !current.isExplored(flagged.x, flagged.y - 0.5f))
			continue;
		const CGObjectInstance * object = GAME->interface()->cb->getObj(flagged.id, false);
		if(!object || !object->getOwner().isValidPlayer())
			continue;
		const auto at = camera.toCanvas(flagged.x, flagged.y);
		scroll.addMark(vertices, indices, "pen-" + colorName(object->getOwner()), at.first, at.second, pennon * camera.nearness(flagged.y), place, shade);
	}

	std::vector<std::pair<float, float>> townPlaces;
	for(const CGTownInstance * town : towns)
	{
		const int3 door = town->visitablePos();
		if(door.z != currentLevel)
			continue;
		const auto spot = current.place(static_cast<float>(door.x) + 0.5f, static_cast<float>(door.y) + 1.0f);
		if(!current.isExplored(spot.first, spot.second - 0.5f))
			continue;
		townPlaces.push_back(spot);
		const auto at = camera.toCanvas(spot.first, spot.second);
		const auto * card = style->sprite(townSprite(*town));
		const float width = card ? current.townWidth(*card) * camera.tileAt(spot.second) : 0.0f;
		const bool owned = town->getOwner().isValidPlayer();
		static constexpr float unowned = 0.7f;
		scroll.addMark(vertices, indices, "flag-" + colorName(town->getOwner()), at.first + width * 0.30f, at.second - width * 0.50f, (owned ? 1.0f : unowned) * crowded * camera.nearness(spot.second), place, shade);
	}

	const PlayerColor self = GAME->interface()->playerID;
	const CGHeroInstance * selected = GAME->interface()->localState->getCurrentHero();
	// 自己的压在别家的上面，选中的在最上面
	for(int pass = 0; pass < 3; ++pass)
		for(const auto & [id, mark] : heroMarks)
		{
			if(mark.level != currentLevel)
				continue;
			const auto * hero = GAME->interface()->cb->getHero(id);
			if(!hero || !current.isExplored(mark.x, mark.y))
				continue;
			const bool own = hero->getOwner() == self;
			const bool isSelected = selected && selected->id == id;
			if((isSelected ? 2 : own ? 1 : 0) != pass)
				continue;
			auto at = camera.toCanvas(mark.x, mark.y);
			// 站在宗门门口时往旁边让一让，不挡山门
			const bool atTown = std::any_of(townPlaces.begin(), townPlaces.end(), [&](const std::pair<float, float> & town)
			{
				return std::abs(mark.x - town.first) < 2.5f && std::abs(mark.y - town.second + 1.0f) < 3.0f;
			});
			if(atTown)
			{
				static constexpr float asideX = 25.0f;
				static constexpr float asideY = 5.0f;
				// 贴着图边的宗门往里让，不压到卷筒上
				const bool nearLeftEdge = camera.toMap(at.first - asideX * 1.3f, at.second).first < 0;
				at.first += (nearLeftEdge ? asideX : -asideX) * camera.scaleAt(mark.y);
				at.second += asideY * camera.scaleAt(mark.y);
			}
			static constexpr float foreign = 0.87f;
			scroll.addMark(vertices, indices, "pin-" + colorName(hero->getOwner()) + (isSelected ? "*" : ""), at.first, at.second, (own ? 1.0f : foreign) * crowded * camera.nearness(mark.y), place, shade);
		}
}

void CScrollMinimap::addViewFrame(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const MinimapCamera & camera) const
{
	if(frameAlpha < 0.01f)
		return;
	const MinimapPainting & current = *painting();
	const float size = static_cast<float>(current.getTerrain().size);
	const auto center = current.place(groundView.centerX, groundView.centerY);
	// 主视野透视后看到的地面是上宽下窄的；小地图上只留三成，免得和画轴自己的透视打架
	static constexpr float keystone = 0.3f;
	static constexpr float overhang = 0.6f;
	const auto corner = [&](float sx, float sy)
	{
		const float k = 1.0f + groundView.tilt * sy;
		const float widen = 1.0f + (k - 1.0f) * keystone;
		const float limit = overhang * size / referenceSize;
		return camera.toCanvas(
			std::clamp(center.first + sx * groundView.halfWidth / widen, -limit, size + limit),
			std::clamp(center.second + sy * groundView.halfHeight / (groundView.squash * k), -limit, size + limit));
	};
	scroll.addFrame(vertices, indices, {{corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1)}}, view(), frameAlpha);
}

void CScrollMinimap::showAll(Canvas & to)
{
	MinimapPainting * current = painting();
	if(!current || !to.canDrawMesh())
		return;

	const MinimapCamera at = camera();
	const MinimapView place = view();
	const int size = current->getTerrain().size;
	scroll.drawBody(to, at, size, place, shade);
	current->draw(to, at, place, shade);
	scroll.drawFront(to, at, size, place, shade);
	if(covered)
		return;

	std::vector<CanvasMeshVertex> vertices;
	std::vector<int> indices;
	addViewFrame(vertices, indices, at);
	addMarks(vertices, indices, at);
	scroll.drawMarks(to, vertices, indices);
}

void CScrollMinimap::centerMapAt(const Point & cursorPosition)
{
	const MinimapPainting * current = painting();
	if(!current || enemyTurn)
		return;
	const MinimapView place = view();
	const MinimapTerrain & terrain = current->getTerrain();
	const auto at = camera().toMap((static_cast<float>(cursorPosition.x) - place.x) / place.unit, (static_cast<float>(cursorPosition.y) - place.y) / place.unit);
	adventureInt->centerOnTile(int3(
		std::clamp(static_cast<int>(std::floor(at.first)) - terrain.left, 0, terrain.width - 1),
		std::clamp(static_cast<int>(std::floor(at.second)) - terrain.top, 0, terrain.height - 1),
		terrain.level));
}

void CScrollMinimap::clickPressed(const Point & cursorPosition)
{
	pressed = true;
	centerMapAt(cursorPosition);
}

void CScrollMinimap::clickReleased(const Point & cursorPosition)
{
	pressed = false;
}

void CScrollMinimap::clickCancel(const Point & cursorPosition)
{
	pressed = false;
}

void CScrollMinimap::mouseDragged(const Point & cursorPosition, const Point & lastUpdateDistance)
{
	centerMapAt(cursorPosition);
}

void CScrollMinimap::gesturePanning(const Point & initialPosition, const Point & currentPosition, const Point & lastUpdateDistance)
{
	if(pos.isInside(currentPosition))
		centerMapAt(currentPosition);
}
