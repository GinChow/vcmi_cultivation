/*
 * BattleObstacleController.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleObstacleController.h"

#include "BattleInterface.h"
#include "BattleFieldController.h"
#include "BattleAnimationClasses.h"
#include "BattleStacksController.h"
#include "BattleRenderer.h"
#include "BattleScene.h"
#include "CreatureAnimation.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "media/ISoundPlayer.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/IRenderHandler.h"

#include "../../lib/battle/CObstacleInstance.h"
#include "../../lib/ObstacleHandler.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/serializer/JsonDeserializer.h"

// how long a removed "usual" obstacle takes to fade out, in ms
static constexpr uint32_t obstacleFadeDuration = 500;

// 战场第一行格子的上沿和行距（逻辑像素），整张贴的障碍物按它算踩在哪一行
static constexpr int firstRowTop = 86;
static constexpr int rowHeight = 42;

uint8_t BattleObstacleController::FadingObstacle::alpha() const
{
	if(!started)
		return 255;
	return static_cast<uint8_t>(std::clamp(1.f - static_cast<float>(elapsed) / obstacleFadeDuration, 0.f, 1.f) * 255);
}

BattleObstacleController::BattleObstacleController(BattleInterface & owner):
	owner(owner),
	timePassed(0.f)
{
	auto obst = owner.getBattle()->battleGetAllObstacles();
	for(auto & elem : obst)
	{
		if ( elem->obstacleType == CObstacleInstance::MOAT )
			continue; // handled by siege controller;
		loadObstacleImage(*elem);
	}
}

void BattleObstacleController::loadObstacleImage(const CObstacleInstance & oi)
{
	AnimationPath animationName = oi.getAnimation();
	appearances[oi.uniqueID] = appearanceOf(oi);

	if (oi.obstacleType == CObstacleInstance::ABSOLUTE_OBSTACLE)
	{
		// obstacle uses single bitmap image for animations
		obstacleImages[oi.uniqueID] = ENGINE->renderHandler().loadImage(animationName.toType<EResType::IMAGE>(), EImageBlitMode::SIMPLE);
	}
	else
	{
		obstacleAnimations[oi.uniqueID] = ENGINE->renderHandler().loadAnimation(animationName, EImageBlitMode::SIMPLE);
		obstacleImages[oi.uniqueID] = obstacleAnimations[oi.uniqueID]->getImage(0);
	}

	// cache the render position so a fade-out after removal matches where the obstacle was actually drawn
	if(obstacleImages[oi.uniqueID])
		obstaclePositions[oi.uniqueID] = getObstaclePosition(obstacleImages[oi.uniqueID], oi);
}

void BattleObstacleController::obstacleRemoved(const ObstacleChanges & oi)
{
	auto & obstacle = oi.data["obstacle"];

	if (obstacle.isStruct())
	{
		AnimationPath animationPath;
		JsonDeserializer ser(nullptr, obstacle);
		ser.serializeStruct("removalAnimation", animationPath);
		if(animationPath.empty()) // magical obstacles without a dedicated removal effect reuse their appear animation
			ser.serializeStruct("appearAnimation", animationPath);

		if(!animationPath.empty())
		{
			auto animation = ENGINE->renderHandler().loadAnimation(animationPath, EImageBlitMode::SIMPLE);
			auto first = animation->getImage(0, 0);
			if(first)
			{
				Point whereTo = getObstaclePosition(first, obstacle);
				//AFAIK, in H3 there is no sound of obstacle removal
				owner.stacksController->addNewAnim(new EffectAnimation(owner, animationPath, whereTo, obstacle["position"].Integer(), 0, true));
				obstacleAnimations.erase(oi.id);
				obstacleImages.erase(oi.id);
				obstaclePositions.erase(oi.id);
				owner.waitForAnimations();
				return;
			}
		}
		else if(obstacleImages.count(oi.id) && obstacleImages[oi.id])
		{
			// "usual" obstacles (rock/tree) have no removal animation - fade their sprite out instead.
			// hold at full opacity until the removing spell's hit stage so fade and spell effect coincide
			FadingObstacle fade;
			fade.image = obstacleImages[oi.id];
			fade.pos = obstaclePositions.count(oi.id) ? obstaclePositions[oi.id] : getObstaclePosition(obstacleImages[oi.id], obstacle);
			fade.hex = BattleHex(static_cast<si16>(obstacle["position"].Integer()));
			fade.id = oi.id;
			fade.appearance = appearances[oi.id];
			fade.started = !owner.hasQueuedStage(EAnimationEvents::HIT);
			fadingObstacles.push_back(fade);

			if(!fade.started)
			{
				auto obstacleId = oi.id;
				owner.addToAnimationStage(EAnimationEvents::HIT, [this, obstacleId](){
					for(auto & f : fadingObstacles)
						if(f.id == obstacleId)
							f.started = true;
				});
			}
		}
	}
	else
	{
		logGlobal->error("I don't know how to animate removal of this obstacle");
	}

	// fade-out path (and error/no-op paths) run without a blocking animation, so no waitForAnimations here
	obstacleAnimations.erase(oi.id);
	obstacleImages.erase(oi.id);
	obstaclePositions.erase(oi.id);
}

void BattleObstacleController::obstaclePlaced(const std::shared_ptr<const CObstacleInstance> & oi)
{
	auto side = owner.getBattle()->playerToSide(owner.curInt->playerID);

	// second animation from the same spell - enqueue it
	if(oi->visibleForSide(side, owner.getBattle()->battleHasNativeStack(side)))
		obstaclePlacementQueue.push_back(oi);

	placeNextObstacle();
}

void BattleObstacleController::placeNextObstacle()
{
	if(placingObstacle || obstaclePlacementQueue.empty())
		return;

	auto oi = obstaclePlacementQueue.front();
	obstaclePlacementQueue.erase(obstaclePlacementQueue.begin());

	auto animation = ENGINE->renderHandler().loadAnimation(oi->getAppearAnimation(), EImageBlitMode::SIMPLE);
	auto first = animation->getImage(0, 0);
	if(!first)
	{
		placeNextObstacle();
		return;
	}

	Point whereTo = getObstaclePosition(first, *oi);
	ENGINE->sound().playSound( oi->getAppearSound() );

	placingObstacle = true;
	auto effect = new EffectAnimation(owner, oi->getAppearAnimation(), whereTo, oi->pos);
	effect->onFinished = [this, oi]()
	{
		loadObstacleImage(*oi);
		placingObstacle = false;
		placeNextObstacle();
	};
	owner.stacksController->addNewAnim(effect);
}

void BattleObstacleController::showAbsoluteObstacles(Canvas & canvas)
{
	//Blit absolute obstacles
	for(auto & obstacle : owner.getBattle()->battleGetAllObstacles())
	{
		if(livesOnGround(*obstacle))
			continue;

		if(obstacle->obstacleType == CObstacleInstance::ABSOLUTE_OBSTACLE && !standsUpright(*obstacle))
		{
			auto img = getObstacleImage(*obstacle);
			if(img)
				canvas.draw(img, Point(obstacle->getInfo().width, obstacle->getInfo().height));
		}

		if (obstacle->obstacleType == CObstacleInstance::USUAL)
		{
			if (obstacle->getInfo().isForegroundObstacle || standsUpright(*obstacle))
				continue;

			auto img = getObstacleImage(*obstacle);
			if(img)
			{
				Point p = getObstaclePosition(img, *obstacle);
				canvas.draw(img, p);
			}
		}
	}
}

BattleObstacleController::Appearance BattleObstacleController::appearanceOf(const CObstacleInstance & obstacle)
{
	Appearance result;
	result.absolute = obstacle.obstacleType == CObstacleInstance::ABSOLUTE_OBSTACLE;
	if(result.absolute || obstacle.obstacleType == CObstacleInstance::USUAL)
		result.image = obstacle.getInfo().animation.getOriginalName();
	return result;
}

bool BattleObstacleController::standsUpright(const Appearance & appearance) const
{
	const auto * scene = owner.fieldController->getScene();
	if(!scene || appearance.image.empty())
		return false;
	return appearance.absolute ? scene->standsTall(appearance.image) : !scene->liesOnGround(appearance.image);
}

bool BattleObstacleController::standsUpright(const CObstacleInstance & obstacle) const
{
	return standsUpright(appearanceOf(obstacle));
}

bool BattleObstacleController::livesOnGround(const CObstacleInstance & obstacle) const
{
	const auto * scene = owner.fieldController->getScene();
	const Appearance appearance = appearanceOf(obstacle);
	return scene && !appearance.image.empty() && !standsUpright(appearance) && scene->hasMotion(appearance.image);
}

bool BattleObstacleController::fadesOnGround(const FadingObstacle & fade) const
{
	return owner.fieldController->getScene() && !fade.appearance.image.empty() && !standsUpright(fade.appearance);
}

bool BattleObstacleController::hasLivingGround() const
{
	const auto obstacles = owner.getBattle()->battleGetAllObstacles();
	return std::any_of(obstacles.begin(), obstacles.end(), [this](const auto & obstacle) { return livesOnGround(*obstacle); })
		|| std::any_of(fadingObstacles.begin(), fadingObstacles.end(), [this](const auto & fade) { return fadesOnGround(fade); });
}

void BattleObstacleController::showLivingGround(Canvas & canvas) const
{
	const auto * scene = owner.fieldController->getScene();
	const auto paint = [scene, &canvas](const std::string & image, const Point & position, uint8_t alpha)
	{
		CanvasImageTransform lying;
		lying.x0 = position.x;
		lying.y0 = position.y;
		scene->paintMotion(canvas, image, lying, position.x, alpha);
	};

	for(const auto & obstacle : owner.getBattle()->battleGetAllObstacles())
	{
		const auto position = obstaclePositions.find(obstacle->uniqueID);
		if(position != obstaclePositions.end() && livesOnGround(*obstacle))
			paint(obstacle->getInfo().animation.getOriginalName(), position->second, 255);
	}

	for(const auto & fade : fadingObstacles)
	{
		if(!fadesOnGround(fade))
			continue;
		if(scene->hasMotion(fade.appearance.image))
		{
			paint(fade.appearance.image, fade.pos, fade.alpha());
			continue;
		}
		fade.image->setAlpha(fade.alpha());
		canvas.draw(fade.image, fade.pos);
	}
}

void BattleObstacleController::drawUpright(Canvas & canvas, const std::shared_ptr<IImage> & image, const Point & position, const Appearance & appearance, uint8_t alpha) const
{
	const auto * scene = owner.fieldController->getScene();
	if(scene && !appearance.image.empty() && scene->hasMotion(appearance.image))
	{
		CanvasImageTransform to = scene->billboard(position.y + image->height());
		to.x0 += to.xx * position.x;
		to.y0 += to.yy * position.y;
		scene->paintMotion(canvas, appearance.image, to, position.x, alpha);
		return;
	}

	std::optional<CanvasImageTransformGuard> upright;
	if(scene)
		upright.emplace(canvas, scene->billboard(position.y + image->height()));
	image->setAlpha(alpha);
	canvas.draw(image, position);
}

void BattleObstacleController::showShadows(Canvas & canvas)
{
	const auto * scene = owner.fieldController->getScene();
	if(!scene)
		return;

	for(const auto & obstacle : owner.getBattle()->battleGetAllObstacles())
	{
		if(!standsUpright(*obstacle))
			continue;
		auto image = getObstacleImage(*obstacle);
		if(!image)
			continue;
		const Point position = getObstaclePosition(image, *obstacle);
		const std::string name = appearanceOf(*obstacle).image;
		if(scene->hasMotion(name))
		{
			CanvasImageTransform to = scene->shadow(position.y + image->height());
			to.x0 += to.xx * position.x + to.xy * position.y;
			to.y0 += to.yx * position.x + to.yy * position.y;
			scene->paintMotionShadow(canvas, name, to, position.x);
			continue;
		}
		CanvasImageTransformGuard cast(canvas, scene->shadow(position.y + image->height()));
		canvas.draw(image, position);
	}
}

void BattleObstacleController::collectRenderableObjects(BattleRenderer & renderer)
{
	for (auto obstacle : owner.getBattle()->battleGetAllObstacles())
	{
		if (obstacle->obstacleType == CObstacleInstance::ABSOLUTE_OBSTACLE && !standsUpright(*obstacle))
			continue;

		if (obstacle->obstacleType == CObstacleInstance::MOAT)
			continue;

		if (obstacle->obstacleType == CObstacleInstance::USUAL && !obstacle->getInfo().isForegroundObstacle && !standsUpright(*obstacle))
			continue;

		// passable obstacles (quicksand, landmine, ...) share their hex with a standing
		// creature and must draw below it; blocking obstacles stay above via row ordering
		auto layer = obstacle->blocksTiles() ? EBattleFieldLayer::OBSTACLES : EBattleFieldLayer::GROUND_OBSTACLES;

		// 整张贴的大件没有落点格，按它踩在哪一行排前后
		BattleHex hex = obstacle->pos;
		if(obstacle->obstacleType == CObstacleInstance::ABSOLUTE_OBSTACLE)
			if(const auto image = getObstacleImage(*obstacle))
				hex = BattleHex(GameConstants::BFIELD_WIDTH / 2, std::clamp((getObstaclePosition(image, *obstacle).y + image->height() - firstRowTop) / rowHeight, 0, GameConstants::BFIELD_HEIGHT - 1));

		// 立着的普通障碍物：落点格可能在它下面一行（绳堆、树桩那类），按真正占住的最靠前一行排，才不会盖住站在前面的人
		if(obstacle->obstacleType == CObstacleInstance::USUAL && standsUpright(*obstacle))
		{
			int row = -1;
			for(const auto & tile : obstacle->getBlockedTiles())
				row = std::max<int>(row, tile.getY());
			if(row >= 0)
				hex = BattleHex(hex.getX(), row);
		}

		renderer.insert(layer, hex, [this, obstacle]( BattleRenderer::RendererRef canvas ){
			auto img = getObstacleImage(*obstacle);
			if(img)
				drawUpright(canvas, img, getObstaclePosition(img, *obstacle), appearanceOf(*obstacle), 255);
		});
	}

	for(const auto & fade : fadingObstacles)
	{
		if(fadesOnGround(fade))
			continue; // 见 showLivingGround
		renderer.insert(EBattleFieldLayer::OBSTACLES, fade.hex, [this, fade](BattleRenderer::RendererRef canvas){
			drawUpright(canvas, fade.image, fade.pos, fade.appearance, fade.alpha());
		});
	}
}

void BattleObstacleController::tick(uint32_t msPassed)
{
	timePassed += msPassed / 1000.f;
	int framesCount = timePassed * AnimationControls::getObstaclesSpeed();

	for(auto & animation : obstacleAnimations)
	{
		int frameIndex = framesCount % animation.second->size(0);
		obstacleImages[animation.first] = animation.second->getImage(frameIndex, 0);
	}

	for(auto & fade : fadingObstacles)
		if(fade.started)
			fade.elapsed += msPassed;
	vstd::erase_if(fadingObstacles, [](const FadingObstacle & f){ return f.started && f.elapsed >= obstacleFadeDuration; });
}

std::shared_ptr<IImage> BattleObstacleController::getObstacleImage(const CObstacleInstance & oi)
{
	// obstacle is not loaded yet, don't show anything
	if (obstacleImages.count(oi.uniqueID) == 0)
		return nullptr;

	return obstacleImages[oi.uniqueID];
}

Point BattleObstacleController::getObstaclePosition(std::shared_ptr<IImage> image, const CObstacleInstance & obstacle)
{
	if(obstacle.obstacleType == CObstacleInstance::ABSOLUTE_OBSTACLE)
		return Point(obstacle.getInfo().width, obstacle.getInfo().height);

	Rect r = owner.fieldController->hexPositionLocal(obstacle.pos);
	return r.bottomLeft() - Point(0, obstacle.getAnimationYOffset(image->height()));
}

Point BattleObstacleController::getObstaclePosition(std::shared_ptr<IImage> image, const JsonNode & obstacle)
{
	Rect r = owner.fieldController->hexPositionLocal(obstacle["position"].Integer());
	return r.bottomLeft() - Point(0, image->height());
}
