/*
 * MapRendererContextState.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "MapRendererContext.h"

#include "MapRendererContextState.h"
#include "mapHandler.h"

#include "../Client.h"
#include "../CPlayerInterface.h"
#include "../adventureMap/AdventureMapInterface.h"
#include "../adventureMap/AdventureState.h"
#include "../CServerHandler.h"
#include "../PlayerLocalState.h"
#include "../GameInstance.h"

#include "../../lib/Point.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/battle/IBattleState.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/pathfinder/CGPathNode.h"
#include "../../lib/spells/ISpellMechanics.h"
#include "../../lib/spells/adventure/AdventureSpellEffect.h"
#include "../../lib/spells/CSpell.h"

static std::string getAiHeroRoleDebugText(const MapRendererBaseContext::MapObjectsList & objects, const MapRendererBaseContext & context)
{
	if(!GAME->server().client)
		return {};

	for(const auto objectID : objects)
	{
		const auto * hero = dynamic_cast<const CGHeroInstance *>(context.getObject(objectID));
		if(!hero || !hero->getOwner().isValidPlayer())
			continue;

		auto interfaceIt= GAME->server().client->playerint.find(hero->getOwner());
		if(interfaceIt == GAME->server().client->playerint.end())
			return {};

		if(!interfaceIt->second)
			continue;

		auto text = interfaceIt->second->heroRoleDebugText(hero);
		if(!text.empty())
			return text;
	}

	return {};
}

static ColorRGBA getAiHeroDebugColor(const std::string & text)
{
	if(text == "MAIN/ARMY" || text == "ARMY")
		return { 255, 0, 0 };
	if(text == "MAIN")
		return { 255, 96, 160 };
	if(text == "SCOUT/ARMY")
		return { 192, 80, 0 };
	return { 255, 192, 96 };
}

static ColorRGBA getObjectOverlayColor(const CGObjectInstance * object)
{
	if(object->getOwner() == GAME->interface()->playerID)
		return { 0, 192, 0};

	if(GAME->interface()->cb->getPlayerRelations(object->getOwner(), GAME->interface()->playerID) == PlayerRelations::ALLIES)
		return { 0, 128, 255};

	if(object->getOwner().isValidPlayer() || object->ID == MapObjectID::MONSTER)
		return { 255, 0, 0};

	auto hero = GAME->interface()->localState->getCurrentHero();
	if(hero ? object->wasVisited(hero) : object->wasVisited(GAME->interface()->playerID))
		return { 160, 160, 160 };

	return { 255, 192, 0 };
}

MapRendererBaseContext::MapRendererBaseContext(const MapRendererContextState & viewState)
	: viewState(viewState)
{
}

uint32_t MapRendererBaseContext::getObjectRotation(ObjectInstanceID objectID) const
{
	const CGObjectInstance * obj = getObject(objectID);

	if(obj->ID == Obj::HERO)
	{
		const auto * hero = dynamic_cast<const CGHeroInstance *>(obj);
		return hero->moveDir;
	}

	if(obj->ID == Obj::BOAT)
	{
		const auto * boat = dynamic_cast<const CGBoat *>(obj);

		if(boat->getBoardedHero())
			return boat->getBoardedHero()->moveDir;
		return boat->direction;
	}
	return 0;
}

int3 MapRendererBaseContext::getMapSize() const
{
	return GAME->interface()->cb->getMapSize();
}

bool MapRendererBaseContext::isInMap(const int3 & coordinates) const
{
	return GAME->interface()->cb->isInTheMap(coordinates);
}

bool MapRendererBaseContext::isVisible(const int3 & coordinates) const
{
	if(settingsSessionSpectate)
		return GAME->interface()->cb->isInTheMap(coordinates);
	else
		return GAME->interface()->cb->isVisible(coordinates);
}

bool MapRendererBaseContext::isActiveHero(const CGObjectInstance * obj) const
{
	if(obj->ID == Obj::HERO)
	{
		assert(dynamic_cast<const CGHeroInstance *>(obj) != nullptr);
		if(GAME->interface()->localState->getCurrentHero() != nullptr)
		{
			if(obj->id == GAME->interface()->localState->getCurrentHero()->id)
				return true;
		}
	}

	return false;
}

std::pair<int, std::optional<float>> MapRendererBaseContext::dayProgress() const
{
	// 哪一天：AI 回合可能一眨眼就过去，合成器未必看得到中间的夜里，所以靠“换了一天”来重新从早上算
	const int day = GAME->interface()->cb->getCalendar().getCurrentDay() * PlayerColor::PLAYER_LIMIT_I + GAME->interface()->playerID.getNum();

	// 回合状态看冒险地图界面：makingTurn 在别家回合里也会为了弹对话框临时置真，用它会让夜里闪一下白天
	if(!adventureInt)
		return {day, 0.0f};

	switch(adventureInt->getState())
	{
		case EAdventureState::AI_PLAYER_TURN:
		case EAdventureState::HOTSEAT_WAIT:
			return {day, std::nullopt};
		case EAdventureState::NOT_INITIALIZED:
			return {day, 0.0f};
		default:
			break;
	}

	// 一天过了多少 = 醒着的英雄已用掉的行动力占总行动力的比例。只看选中的英雄的话，切换英雄时天色会跳；
	// 睡着的英雄不算，否则留在城里睡觉的英雄会让太阳永远落不下去
	double remaining = 0.0;
	double total = 0.0;
	for(const CGHeroInstance * hero : GAME->interface()->localState->getWanderingHeroes())
	{
		if(GAME->interface()->localState->isHeroSleeping(hero))
			continue;
		const int limit = hero->movementPointsLimit();
		if(limit <= 0)
			continue;
		total += limit;
		remaining += std::clamp(hero->movementPointsRemaining(), 0, limit);
	}

	if(total <= 0.0)
		return {day, 0.0f};
	return {day, static_cast<float>(1.0 - remaining / total)};
}

int MapRendererBaseContext::attackedMonsterDirection(const CGObjectInstance * wanderingMonster) const
{
	if(wanderingMonster->ID != Obj::MONSTER)
		return -1;

	for(const auto & battle : GAME->interface()->cb->getActiveBattles())
	{
		if(wanderingMonster->pos != battle.second->getBattle()->getLocation())
			continue;

		// hero is gone once the battle is being torn down, while the map is still drawn
		const auto * attacker = battle.second->getBattle()->getSideHero(BattleSide::ATTACKER);
		if(attacker)
			return attacker->moveDir;
	}

	return -1;
}

bool MapRendererBaseContext::tileAnimated(const int3 & coordinates) const
{
	return false;
}

const TerrainTile & MapRendererBaseContext::getMapTile(const int3 & coordinates) const
{
	return GAME->map().getMap()->getTile(coordinates);
}

const MapRendererBaseContext::MapObjectsList & MapRendererBaseContext::getObjects(const int3 & coordinates) const
{
	assert(isInMap(coordinates));
	return viewState.objects[coordinates];
}

const CGObjectInstance * MapRendererBaseContext::getObject(ObjectInstanceID objectID) const
{
	return GAME->map().getMap()->getObject(objectID);
}

const CGPath * MapRendererBaseContext::currentPath() const
{
	return nullptr;
}

size_t MapRendererBaseContext::objectGroupIndex(ObjectInstanceID objectID) const
{
	static const std::array<size_t, 9> idleGroups = {0, 13, 0, 1, 2, 3, 4, 15, 14};
	return idleGroups[getObjectRotation(objectID)];
}

Point MapRendererBaseContext::objectImageOffset(ObjectInstanceID objectID, const int3 & coordinates) const
{
	const CGObjectInstance * object = getObject(objectID);
	int3 offsetTiles(object->anchorPos() - coordinates);
	return Point(offsetTiles) * Point(32, 32) + Point(MapRendererContextState::imageShift(object), 0);
}

double MapRendererBaseContext::objectTransparency(ObjectInstanceID objectID, const int3 & coordinates) const
{
	const CGObjectInstance * object = getObject(objectID);

	if(object->ID == Obj::HERO)
	{
		const auto * hero = dynamic_cast<const CGHeroInstance *>(object);

		if(hero->isGarrisoned())
			return 0;

		if(hero->inBoat())
			return 0;
	}
	return 1;
}

size_t MapRendererBaseContext::objectImageIndex(ObjectInstanceID objectID, size_t groupSize) const
{
	return 0;
}

uint32_t MapRendererBaseContext::objectClock() const
{
	return 0;
}

size_t MapRendererBaseContext::terrainImageIndex(size_t groupSize) const
{
	return 0;
}

size_t MapRendererBaseContext::overlayImageIndex(const int3 & coordinates) const
{
	return std::numeric_limits<size_t>::max();
}

MapTextOverlay MapRendererBaseContext::overlayText(const int3 & coordinates) const
{
	return {};
}

double MapRendererBaseContext::viewTransitionProgress() const
{
	return 0;
}

bool MapRendererBaseContext::filterGrayscale() const
{
	return false;
}

bool MapRendererBaseContext::showRoads() const
{
	return true;
}

bool MapRendererBaseContext::showRivers() const
{
	return true;
}

bool MapRendererBaseContext::showBorder() const
{
	return false;
}

bool MapRendererBaseContext::showImageOverlay() const
{
	return false;
}

bool MapRendererBaseContext::showTextOverlay() const
{
	return false;
}

bool MapRendererBaseContext::showGrid() const
{
	return false;
}

bool MapRendererBaseContext::showVisitable() const
{
	return false;
}

bool MapRendererBaseContext::showBlocked() const
{
	return false;
}

bool MapRendererBaseContext::showInvisible() const
{
	return false;
}

bool MapRendererBaseContext::showSpellRange(const int3 & position) const
{
	return false;
}

MapRendererAdventureContext::MapRendererAdventureContext(const MapRendererContextState & viewState)
	: MapRendererBaseContext(viewState)
{
}

const CGPath * MapRendererAdventureContext::currentPath() const
{
	const auto * hero = GAME->interface()->localState->getCurrentHero();

	if(!hero)
		return nullptr;

	if(!GAME->interface()->localState->hasPath(hero))
		return nullptr;

	return &GAME->interface()->localState->getPath(hero);
}

size_t MapRendererAdventureContext::objectImageIndex(ObjectInstanceID objectID, size_t groupSize) const
{
	assert(groupSize > 0);

	if(!settingsAdventureObjectAnimation || objectAnimationPaused)
		return 0;

	if(groupSize == 0)
		return 0;

	// usign objectID for frameCounter to add pseudo-random element per-object.
	// Without it, animation of multiple visible objects of the same type will always be in sync
	size_t baseFrameTime = 180;

	// Offsetting the clock as well as the frame staggers *when* each object advances - with only
	// the frame offset the whole visible map goes dirty at once every 180 ms.
	size_t timeOffset = objectID.getNum() * 97 % baseFrameTime;
	size_t frameCounter = (animationTime + timeOffset) / baseFrameTime + objectID.getNum();
	size_t frameIndex = frameCounter % groupSize;
	return frameIndex;
}

uint32_t MapRendererAdventureContext::objectClock() const
{
	return settingsAdventureObjectAnimation && !objectAnimationPaused ? animationTime : 0;
}

size_t MapRendererAdventureContext::terrainImageIndex(size_t groupSize) const
{
	if(!settingsAdventureTerrainAnimation)
		return 0;

	size_t baseFrameTime = 180;
	size_t frameCounter = animationTime / baseFrameTime;
	size_t frameIndex = frameCounter % groupSize;
	return frameIndex;
}

MapTextOverlay MapRendererAdventureContext::overlayText(const int3 & coordinates) const
{
	if(!isVisible(coordinates))
		return {};

	const auto & tile = getMapTile(coordinates);

	if(!tile.visitable())
		return {};

	if(settingShowAiHeroOverlay && !settingTextOverlay)
	{
		auto text = getAiHeroRoleDebugText(tile.visitableObjects, *this);
		if(!text.empty())
		{
			auto color = getAiHeroDebugColor(text);
			return { std::move(text), color };
		}

		return {};
	}

	const auto * object = getObject(tile.visitableObjects.back());

	if(object->ID == Obj::EVENT)
		return {};

	return { object->getObjectName().toString(&GAME->translator()), getObjectOverlayColor(object) };
}

bool MapRendererAdventureContext::showBorder() const
{
	return true;
}

bool MapRendererAdventureContext::showGrid() const
{
	return settingShowGrid;
}

bool MapRendererAdventureContext::showVisitable() const
{
	return settingShowVisitable;
}

bool MapRendererAdventureContext::showBlocked() const
{
	return settingShowBlocked;
}

bool MapRendererAdventureContext::showInvisible() const
{
	return settingShowInvisible;
}

bool MapRendererAdventureContext::showTextOverlay() const
{
	return settingTextOverlay || settingShowAiHeroOverlay;
}

bool MapRendererAdventureContext::showSpellRange(const int3 & position) const
{
	auto hero = GAME->interface()->localState->getCurrentHero();
	auto spell = GAME->interface()->localState->getCurrentSpell();

	if (!hero || !spell.hasValue())
		return false;

	const auto * spellEffect = spell.toSpell()->getAdventureMechanics().getEffectAs<AdventureSpellRangedEffect>(hero);
	return !spellEffect->isTargetInRange(GAME->interface()->cb.get(), hero, position);
}

MapRendererAdventureTransitionContext::MapRendererAdventureTransitionContext(const MapRendererContextState & viewState)
	: MapRendererAdventureContext(viewState)
{
}

double MapRendererAdventureTransitionContext::viewTransitionProgress() const
{
	return progress;
}

MapRendererAdventureFadingContext::MapRendererAdventureFadingContext(const MapRendererContextState & viewState)
	: MapRendererAdventureContext(viewState)
{
}

bool MapRendererAdventureFadingContext::tileAnimated(const int3 & coordinates) const
{
	if(!isInMap(coordinates))
		return false;

	auto objects = getObjects(coordinates);
	if(vstd::contains(objects, target))
		return true;

	return false;
}

double MapRendererAdventureFadingContext::objectTransparency(ObjectInstanceID objectID, const int3 & coordinates) const
{
	if(objectID == target)
		return progress;

	return MapRendererAdventureContext::objectTransparency(objectID, coordinates);
}

MapRendererAdventureMovingContext::MapRendererAdventureMovingContext(const MapRendererContextState & viewState)
	: MapRendererAdventureContext(viewState)
{
}

size_t MapRendererAdventureMovingContext::objectGroupIndex(ObjectInstanceID objectID) const
{
	if(target == objectID)
	{
		static const std::array<size_t, 9> moveGroups = {0, 10, 5, 6, 7, 8, 9, 12, 11};
		return moveGroups[getObjectRotation(objectID)];
	}
	return MapRendererAdventureContext::objectGroupIndex(objectID);
}

bool MapRendererAdventureMovingContext::tileAnimated(const int3 & coordinates) const
{
	if(!isInMap(coordinates))
		return false;

	auto objects = getObjects(coordinates);
	if(vstd::contains(objects, target))
		return true;

	return false;
}

Point MapRendererAdventureMovingContext::objectImageOffset(ObjectInstanceID objectID, const int3 & coordinates) const
{
	if(target == objectID)
	{
		int3 offsetTilesFrom = tileFrom - coordinates;
		int3 offsetTilesDest = tileDest - coordinates;

		Point offsetPixelsFrom = Point(offsetTilesFrom) * Point(32, 32);
		Point offsetPixelsDest = Point(offsetTilesDest) * Point(32, 32);

		Point result = vstd::lerp(offsetPixelsFrom, offsetPixelsDest, progress);

		return result;
	}

	return MapRendererAdventureContext::objectImageOffset(objectID, coordinates);
}

size_t MapRendererAdventureMovingContext::objectImageIndex(ObjectInstanceID objectID, size_t groupSize) const
{
	if(target != objectID)
		return MapRendererAdventureContext::objectImageIndex(objectID, groupSize);

	// 一个移动循环固定 400 毫秒（原版 8 帧 × 50 毫秒），帧数多的动画在这 400 毫秒里均分：
	// 原版 8 帧的英雄、船和旗帜完全不变；模组可以给更多帧让走路更顺，而迈步节奏仍和每格 150 毫秒的移动对得上，脚不打滑
	// （2026-11-22，修仙大地图步行英雄每个方向 16 帧）
	constexpr uint64_t cycleTime = 8 * 50;
	size_t frameIndex = static_cast<uint64_t>(animationTime) * groupSize / cycleTime % groupSize;
	return frameIndex;
}

size_t MapRendererWorldViewContext::selectOverlayImageForObject(const ObjectPosInfo & object) const
{
	size_t ownerIndex = PlayerColor::PLAYER_LIMIT.getNum() * static_cast<size_t>(EWorldViewIcon::ICONS_PER_PLAYER);

	if(object.owner.isValidPlayer())
		ownerIndex = object.owner.getNum() * static_cast<size_t>(EWorldViewIcon::ICONS_PER_PLAYER);

	switch(object.id)
	{
		case Obj::MONOLITH_ONE_WAY_ENTRANCE:
		case Obj::MONOLITH_ONE_WAY_EXIT:
		case Obj::MONOLITH_TWO_WAY:
			return ownerIndex + static_cast<size_t>(EWorldViewIcon::TELEPORT);
		case Obj::SUBTERRANEAN_GATE:
			return ownerIndex + static_cast<size_t>(EWorldViewIcon::GATE);
		case Obj::ARTIFACT:
			return ownerIndex + static_cast<size_t>(EWorldViewIcon::ARTIFACT);
		case Obj::TOWN:
			return ownerIndex + static_cast<size_t>(EWorldViewIcon::TOWN);
		case Obj::HERO:
			return ownerIndex + static_cast<size_t>(EWorldViewIcon::HERO);
		case Obj::MINE:
			return ownerIndex + static_cast<size_t>(EWorldViewIcon::MINE_WOOD) + object.subId;
		case Obj::RESOURCE:
			return ownerIndex + static_cast<size_t>(EWorldViewIcon::RES_WOOD) + object.subId;
	}
	return std::numeric_limits<size_t>::max();
}

MapRendererWorldViewContext::MapRendererWorldViewContext(const MapRendererContextState & viewState)
	: MapRendererBaseContext(viewState)
{
}

bool MapRendererWorldViewContext::showImageOverlay() const
{
	return true;
}

size_t MapRendererWorldViewContext::overlayImageIndex(const int3 & coordinates) const
{
	if(!isVisible(coordinates))
		return std::numeric_limits<size_t>::max();

	for(const auto & objectID : getObjects(coordinates))
	{
		const auto * object = getObject(objectID);

		if(!object || !object->visitableAt(coordinates))
			continue;

		ObjectPosInfo info(object);

		size_t iconIndex = selectOverlayImageForObject(info);

		if(iconIndex != std::numeric_limits<size_t>::max())
			return iconIndex;
	}

	return std::numeric_limits<size_t>::max();
}

MapRendererSpellViewContext::MapRendererSpellViewContext(const MapRendererContextState & viewState)
	: MapRendererWorldViewContext(viewState)
{
}

double MapRendererSpellViewContext::objectTransparency(ObjectInstanceID objectID, const int3 & coordinates) const
{
	if(showAllTerrain)
	{
		if(getObject(objectID)->isVisitable() && !MapRendererWorldViewContext::isVisible(coordinates))
			return 0;
	}

	return MapRendererWorldViewContext::objectTransparency(objectID, coordinates);
}

bool MapRendererSpellViewContext::isVisible(const int3 & coordinates) const
{
	if(showAllTerrain)
		return isInMap(coordinates);
	return MapRendererBaseContext::isVisible(coordinates);
}

size_t MapRendererSpellViewContext::overlayImageIndex(const int3 & coordinates) const
{
	for(const auto & entry : additionalOverlayIcons)
	{
		if(entry.pos != coordinates)
			continue;

		size_t iconIndex = selectOverlayImageForObject(entry);

		if(iconIndex != std::numeric_limits<size_t>::max())
			return iconIndex;
	}

	if (MapRendererBaseContext::isVisible(coordinates))
		return MapRendererWorldViewContext::overlayImageIndex(coordinates);
	else
		return std::numeric_limits<size_t>::max();
}

bool MapRendererPeekContext::filterGrayscale() const
{
	return true;
}

const CGPath * MapRendererPeekContext::currentPath() const
{
	// 小窥里不画英雄的路线箭头
	return nullptr;
}

MapRendererPuzzleMapContext::MapRendererPuzzleMapContext(const MapRendererContextState & viewState)
	: MapRendererBaseContext(viewState)
{
}

MapRendererPuzzleMapContext::~MapRendererPuzzleMapContext() = default;

const CGPath * MapRendererPuzzleMapContext::currentPath() const
{
	return grailPos.get();
}

double MapRendererPuzzleMapContext::objectTransparency(ObjectInstanceID objectID, const int3 & coordinates) const
{
	const auto * object = getObject(objectID);

	if(!object)
		return 0;

	if(object->isVisitable())
		return 0;

	if(object->ID == Obj::HOLE)
		return 0;

	return MapRendererBaseContext::objectTransparency(objectID, coordinates);
}

bool MapRendererPuzzleMapContext::isVisible(const int3 & coordinates) const
{
	return GAME->interface()->cb->isInTheMap(coordinates);
}

bool MapRendererPuzzleMapContext::filterGrayscale() const
{
	return true;
}

bool MapRendererPuzzleMapContext::showRoads() const
{
	return false;
}

bool MapRendererPuzzleMapContext::showRivers() const
{
	return false;
}
