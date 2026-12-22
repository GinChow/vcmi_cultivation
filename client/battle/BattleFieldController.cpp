/*
 * BattleFieldController.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleFieldController.h"
#include "../windows/cultivation/CultivationWindows.h"

#include "BattleActionsController.h"
#include "BattleEffectsController.h"
#include "BattleInterface.h"
#include "BattleHero.h"
#include "BattleObstacleController.h"
#include "BattleProjectileController.h"
#include "CreatureAnimation.h"
#include "BattleRenderer.h"
#include "BattleScene.h"
#include "BattleSiegeController.h"
#include "BattleStacksController.h"
#include "BattleWard.h"
#include "BattleTheme.h"
#include "BattleWindow.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/CInGameConsole.h"
#include "render/CAnimation.h"
#include "../gui/CursorHandler.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"

#include "../../lib/BattleFieldHandler.h"
#include "../../lib/CConfigHandler.h"
#include "../../lib/CStack.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/spells/ISpellMechanics.h"
#include "../../lib/spells/Problem.h"
#include "../../lib/spells/CSpell.h"

namespace HexMasks
{
	// mask definitions that has set to 1 the edges present in the hex edges highlight image
	/*
	    /\
	   0  1
	  /    \
	 |      |
	 5      2
	 |      |
	  \    /
	   4  3
	    \/
	*/
	enum HexEdgeMasks {
		empty                 = 0b000000, // empty used when wanting to keep indexes the same but no highlight should be displayed
		topLeft               = 0b000001,
		topRight              = 0b000010,
		right                 = 0b000100,
		bottomRight           = 0b001000,
		bottomLeft            = 0b010000,
		left                  = 0b100000,
						  
		top                   = 0b000011,
		bottom                = 0b011000,
		topRightHalfCorner    = 0b000110,
		bottomRightHalfCorner = 0b001100,
		bottomLeftHalfCorner  = 0b110000,
		topLeftHalfCorner     = 0b100001,

		rightTopAndBottom     = 0b001010, // special case, right half can be drawn instead of only top and bottom
		leftTopAndBottom      = 0b010001, // special case, left half can be drawn instead of only top and bottom
						  
		rightHalf             = 0b001110,
		leftHalf              = 0b110001,
						  
		topRightCorner        = 0b000111,
		bottomRightCorner     = 0b011100,
		bottomLeftCorner      = 0b111000,
		topLeftCorner         = 0b100011
	};
}

/// predefined offsets for earthquake screen shake, matching H3 behavior
static const std::array<Point, 17> earthquakeShakeOffsets = {{
	{ 0,  0},
	{ 2,  2},
	{ 4,  1},
	{ 3, -2},
	{ 0, -6},
	{ 2, -2},
	{-1,  3},
	{-5,  4},
	{-8,  6},
	{-5,  4},
	{-8,  6},
	{-4,  2},
	{-1,  1},
	{-3, -3},
	{-5, -7},
	{-7, -5},
	{-2, -3},
}};

static const std::map<int, int> hexEdgeMaskToFrameIndex =
{
    { HexMasks::empty, 0 },
    { HexMasks::topLeft, 1 },
    { HexMasks::topRight, 2 },
    { HexMasks::right, 3 },
    { HexMasks::bottomRight, 4 },
    { HexMasks::bottomLeft, 5 },
    { HexMasks::left, 6 },
    { HexMasks::top, 7 },
    { HexMasks::bottom, 8 },
    { HexMasks::topRightHalfCorner, 9 },
    { HexMasks::bottomRightHalfCorner, 10 },
    { HexMasks::bottomLeftHalfCorner, 11 },
    { HexMasks::topLeftHalfCorner, 12 },
    { HexMasks::rightTopAndBottom, 13 },
    { HexMasks::leftTopAndBottom, 14 },
    { HexMasks::rightHalf, 13 },
    { HexMasks::leftHalf, 14 },
    { HexMasks::topRightCorner, 15 },
    { HexMasks::bottomRightCorner, 16 },
    { HexMasks::bottomLeftCorner, 17 },
    { HexMasks::topLeftCorner, 18 }
};

/// 平面战场底图的大小（逻辑像素），原版和模组的都一样
static const Point flatFieldSize(800, 556);

BattleFieldController::BattleFieldController(BattleInterface & owner, bool sceneComing):
	owner(owner)
{
	OBJECT_CONSTRUCTION;

	//preparing cells and hexes
	cellBorder = ENGINE->renderHandler().loadImage(ImagePath::builtin("CCELLGRD.BMP"), EImageBlitMode::COLORKEY);
	cellShade = ENGINE->renderHandler().loadImage(ImagePath::builtin("CCELLSHD.BMP"), EImageBlitMode::SIMPLE);
	// 移动范围的描边、点选遮罩、悬停底色（模拟器那套青玉格子）：模组里有这几张图就用，没有就按原版。
	// 战斗模拟器的 cultivation 与游戏里的 cultivation-battle 都提供，不再要求 jadeTheme
	const auto optionalCellImage = [](const std::string & name) -> std::shared_ptr<IImage>
	{
		const auto path = ImagePath::builtin(name);
		if(!CResourceHandler::get()->existsResource(path.addPrefix("DATA/")) && !CResourceHandler::get()->existsResource(path.addPrefix("SPRITES/")))
			return nullptr;
		return ENGINE->renderHandler().loadImage(path, EImageBlitMode::SIMPLE);
	};
	cellActiveBorder = optionalCellImage("cultivation/ui/jade/hex-active-border");
	// Picking uses an opaque mask independently of the translucent range overlay.
	cellHitMask = optionalCellImage("cultivation/ui/jade/hex-hit");
	if(!cellHitMask)
		cellHitMask = cellShade;
	cellHoverShade = optionalCellImage("cultivation/ui/jade/hex-hover");
	if(!cellHoverShade)
		cellHoverShade = cellShade;
	// 亮边格子：界面模组在 battleWindow2.json 的 theme.images 里给 hexRange（范围格底色）、hexRangeBorder（范围格描边，
	// 比格子四周各宽 2 像素）、hexHover（悬停格）、hexHoverBorder（悬停格外沿亮边）、hexEnemy / hexEnemyBorder（敌方可攻击格）。
	// 只换画法；点选仍按 cellHitMask，格子尺寸仍按 cellShade
	const auto themedCell = [](const std::string & key, std::shared_ptr<IImage> fallback) -> std::shared_ptr<IImage>
	{
		const auto & node = BattleTheme::config()["theme"]["images"][key];
		if(node.isNull())
			return fallback;
		return ENGINE->renderHandler().loadImage(ImagePath::fromJson(node), EImageBlitMode::SIMPLE);
	};
	cellRangeShade = themedCell("hexRange", cellShade);
	cellActiveBorder = themedCell("hexRangeBorder", cellActiveBorder);
	cellHoverShade = themedCell("hexHover", cellHoverShade);
	cellHoverBorder = themedCell("hexHoverBorder", nullptr);
	cellEnemyShade = themedCell("hexEnemy", nullptr);
	cellEnemyBorder = themedCell("hexEnemyBorder", nullptr);
	cellAttackShade = themedCell("hexAttack", cellRangeShade);
	cellAttackBorder = themedCell("hexAttackBorder", cellActiveBorder);
	cellSpellShade = themedCell("hexSpell", cellRangeShade);
	cellReachShade = themedCell("hexReach", cellAttackShade); // 功法射程（P5）
	cellReachBorder = themedCell("hexReachBorder", cellAttackBorder);
	cellSpellBorder = themedCell("hexSpellBorder", cellActiveBorder);
	keepRegionEdges();
	rangeEdges = loadRegionEdges("Range");
	attackEdges = loadRegionEdges("Attack");
	spellEdges = loadRegionEdges("Spell");
	reachEdges = loadRegionEdges("Reach");
	threatEdges = loadRegionEdges("Threat");
	threatReachEdges = loadRegionEdges("ThreatReach");
	allyEdges = loadRegionEdges("Ally");
	allyReachEdges = loadRegionEdges("AllyReach");
	cellThreatShade = themedCell("hexThreat", nullptr);
	cellThreatReachShade = themedCell("hexThreatReach", nullptr);
	cellAllyShade = themedCell("hexAlly", nullptr);
	cellAllyReachShade = themedCell("hexAllyReach", nullptr);
	cellUnitMovementHighlight = ENGINE->renderHandler().loadImage(ImagePath::builtin("UnitMovementHighlight.PNG"), EImageBlitMode::COLORKEY);
	cellUnitMaxMovementHighlight = ENGINE->renderHandler().loadImage(ImagePath::builtin("UnitMaxMovementHighlight.PNG"), EImageBlitMode::COLORKEY);

	rangedFullDamageLimitImages = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("battle/rangeHighlights/rangeHighlightsGreen.json"), EImageBlitMode::COLORKEY);
	shootingRangeLimitImages = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("battle/rangeHighlights/rangeHighlightsRed.json"), EImageBlitMode::COLORKEY);

	if(!owner.siegeController)
	{
		auto bfieldType = owner.getBattle()->battleGetBattlefieldType();

		if(bfieldType == BattleField::NONE)
			logGlobal->error("Invalid battlefield returned for current battle");
		else
			backgroundPath = bfieldType.getInfo()->graphics;
	}
	else
		backgroundPath = owner.siegeController->getBattleBackgroundName();

	// 场景铺开后会改成整块屏幕，这里只用来排平面战场的位置
	const Point fieldSize = sceneComing ? flatFieldSize : backgroundImage()->dimensions();
	pos.w = fieldSize.x;
	pos.h = fieldSize.y;

	updateAccessibleHexes();
	addUsedEvents(LCLICK | SHOW_POPUP | MOVE | TIME | GESTURE);
}

BattleFieldController::~BattleFieldController() = default;

const std::shared_ptr<IImage> & BattleFieldController::backgroundImage()
{
	if(!background)
		background = ENGINE->renderHandler().loadImage(backgroundPath, EImageBlitMode::OPAQUE);
	return background;
}

bool BattleFieldController::enableScene(const ImagePath & battlefield, const Rect & area)
{
	if(owner.siegeController)
		owner.siegeController->sceneChanged(nullptr); // 大阵引用着旧场景，先拆
	scene.reset();
	if(!usesGpuLayer())
		return false;

	scene = BattleScene::create(battlefield, area.dimensions());
	if(owner.siegeController)
		owner.siegeController->sceneChanged(scene.get());
	// 带格子的底图在平面和场景两种画法下内容不同，换了就重建
	backgroundWithHexes.reset();
	backgroundNeedsRebuild = true;
	if(!scene)
		return false;

	moveTo(area.topLeft());
	pos.w = area.w;
	pos.h = area.h;
	return true;
}

Point BattleFieldController::onGround(const Point & flat) const
{
	return scene ? scene->toScreen(flat) : flat;
}

Point BattleFieldController::onUnit(const Point & flat, int footY) const
{
	return scene ? scene->onBillboard(flat, static_cast<float>(footY)) : flat;
}

void BattleFieldController::startShakeAnimation()
{
	shakeFrameTotal = 17 * std::clamp(static_cast<int>(4.0f - AnimationControls::getAnimationSpeedFactor()), 1, 3);
	shakeFrameCounter = 0;
	shakeOffset = earthquakeShakeOffsets[0];
}

void BattleFieldController::updateShake()
{
	if (shakeFrameCounter >= shakeFrameTotal)
	{
		shakeOffset = Point(0, 0);
		return;
	}

	shakeFrameCounter++;
	if (shakeFrameCounter < shakeFrameTotal)
		shakeOffset = earthquakeShakeOffsets[shakeFrameCounter % earthquakeShakeOffsets.size()];
	else
		shakeOffset = Point(0, 0);
}

void BattleFieldController::activate()
{
	GAME->interface()->cingconsole->pos = this->pos;
	CIntObject::activate();
}

void BattleFieldController::createHeroes()
{
	OBJECT_CONSTRUCTION;

	// create heroes as part of our constructor for correct positioning inside battlefield
	if(owner.attackingHeroInstance)
		owner.attackingHero = std::make_shared<BattleHero>(owner, owner.attackingHeroInstance, false);

	if(owner.defendingHeroInstance)
		owner.defendingHero = std::make_shared<BattleHero>(owner, owner.defendingHeroInstance, true);
}

void BattleFieldController::gesture(bool on, const Point & initialPosition, const Point & finalPosition)
{
	if (!on && pos.isInside(finalPosition))
		clickPressed(finalPosition);
}

void BattleFieldController::gesturePanning(const Point & initialPosition, const Point & currentPosition, const Point & lastUpdateDistance)
{
	Point distance = currentPosition - initialPosition;

	if (distance.length() < settings["battle"]["swipeAttackDistance"].Float())
		hoveredHex = getHexAtPosition(initialPosition);
	else
		hoveredHex = BattleHex::INVALID;

	currentAttackOriginPoint = currentPosition;

	if (pos.isInside(initialPosition))
		owner.actionsController->onHexHovered(getHoveredHex());
}

void BattleFieldController::mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance)
{
	currentAttackOriginPoint = cursorPosition;

	// hex rects of the bottom rows extend under the command panel, so only treat the cursor as hovering a hex
	// when it is actually over the battlefield - otherwise hovering the panel leaks a unit range highlight.
	// This handler is also invoked when the cursor is over the battle queue: in that case keep the cursor and
	// status bar in sync with the queue-hovered stack, so that pointing at the queue is equivalent to pointing
	// at the stack on the battlefield.
	if (pos.isInside(cursorPosition) && !(coveredAt && coveredAt(cursorPosition)))
	{
		hoveredHex = getHexAtPosition(cursorPosition);
		owner.actionsController->onHexHovered(getHoveredHex());
	}
	else if (const CStack * queueStack = getQueueHoveredStack())
	{
		hoveredHex = BattleHex::INVALID;
		owner.actionsController->onHexHovered(queueStack->getPosition());
	}
	else
	{
		hoveredHex = BattleHex::INVALID;
		owner.actionsController->onHoverEnded();
	}
}

void BattleFieldController::clickPressed(const Point & cursorPosition)
{
	// a click on the battlefield cancels ongoing auto-combat (H3 behavior)
	if(owner.curInt->isAutoFightOn)
	{
		owner.curInt->isAutoFightOn = false;
		return;
	}

	BattleHex selectedHex = getHoveredHex();

	if (selectedHex != BattleHex::INVALID)
		owner.actionsController->onHexLeftClicked(selectedHex);
}

void BattleFieldController::showPopupWindow(const Point & cursorPosition)
{
	BattleHex selectedHex = getHoveredHex();

	if (selectedHex != BattleHex::INVALID)
		owner.actionsController->onHexRightClicked(selectedHex);
}

void BattleFieldController::renderScene(Canvas & target)
{
	scene->setShake(shakeOffset);
	scene->paintBackdrop();
	auto * ward = owner.siegeController ? owner.siegeController->getWard() : nullptr;
	if(ward)
		ward->paintDome(scene->sceneCanvas());
	scene->paintGround();

	// 贴在地上的：格子、水洼碎石、脚下的接触影，按平面坐标画好再整张铺到地面上
	Canvas & ground = scene->groundCanvas();
	if(ward || owner.obstacleController->hasLivingGround())
	{
		// 会动的水塘、岩浆池，阵盘和禁制带单独铺一遍：下面画格子是整张盖上去的，画在同一张上会被抹掉
		ground.clear(Colors::TRANSPARENCY);
		owner.obstacleController->showLivingGround(ground);
		if(ward)
			owner.siegeController->showWardGround(ground);
		scene->paintGroundOverlay();
	}
	ground.clear(Colors::TRANSPARENCY);
	showBackground(ground);
	owner.stacksController->showContactShadows(*scene);
	scene->paintGroundOverlay();

	// 影子先凑成一张全黑剪影再整张压下去，几个人的影子叠在一起不会越叠越黑
	Canvas & shadows = scene->shadowCanvas();
	shadows.clear(Colors::TRANSPARENCY);
	owner.obstacleController->showShadows(shadows);
	owner.stacksController->showShadows(shadows);
	if(ward)
		ward->paintShadows(shadows);
	scene->paintShadows();

	Canvas & canvas = scene->sceneCanvas();
	if(backgroundOverlay)
		backgroundOverlay(canvas);

	BattleRenderer renderer(owner);
	scene->collectProps(renderer);
	renderer.execute(canvas);
	owner.projectilesController->render(canvas);

	scene->present(target);
}

void BattleFieldController::renderBattlefield(Canvas & canvas, const Point & origin)
{
	if(scene)
	{
		renderScene(canvas);
		return;
	}

	Canvas clippedCanvas(canvas, Rect(origin, pos.dimensions()));

	showBackground(clippedCanvas);

	if(backgroundOverlay)
		backgroundOverlay(clippedCanvas);

	BattleRenderer renderer(owner);

	renderer.execute(clippedCanvas);

	owner.projectilesController->render(clippedCanvas);
}

void BattleFieldController::showBackground(Canvas & canvas)
{
	if (owner.stacksController->getActiveStack() != nullptr )
		showBackgroundImageWithHexes(canvas);
	else
		showBackgroundImage(canvas);

	showHighlightedHexes(canvas);
}

void BattleFieldController::showBackgroundImage(Canvas & canvas)
{
	// 2.5D 场景里地面另画，这一层只有贴在地上的东西
	if(!scene)
		canvas.draw(backgroundImage(), Point(0, 0));

	owner.obstacleController->showAbsoluteObstacles(canvas);
	if ( owner.siegeController )
		owner.siegeController->showAbsoluteObstacles(canvas);

	if (settings["battle"]["cellBorders"].Bool())
	{
		for (int i=0; i<GameConstants::BFIELD_SIZE; ++i)
		{
			if ( i % GameConstants::BFIELD_WIDTH == 0)
				continue;
			if ( i % GameConstants::BFIELD_WIDTH == GameConstants::BFIELD_WIDTH - 1)
				continue;

			canvas.draw(cellBorder, hexPositionLocal(i).topLeft());
		}
	}
}

void BattleFieldController::deactivate()
{
	// Released on deactivation rather than in the destructor, which runs after the window is
	// already gone. A window that is merely covered reclaims the layer on the next redraw.
	ENGINE->screenHandler().releaseLayer(GpuRenderLayer::BATTLE);
	CIntObject::deactivate();
}

bool BattleFieldController::usesGpuLayer() const
{
	return ENGINE->screenHandler().isGpuRenderingEnabled();
}

Rect BattleFieldController::erasedEachFrame() const
{
	return usesGpuLayer() && layerHole.w > 0 ? layerHole : pos;
}

void BattleFieldController::ensureBackgroundCanvas()
{
	const bool useGpu = usesGpuLayer();
	if(backgroundWithHexes && backgroundOnGpu == useGpu)
		return;

	backgroundOnGpu = useGpu;
	const Point size = scene ? scene->groundCanvas().getRenderArea().dimensions() / ENGINE->screenHandler().getScalingFactor() : backgroundImage()->dimensions();

	// createOffscreenCanvas already picks a render target or a plain surface depending on the backend
	backgroundWithHexes = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(size));
}

void BattleFieldController::showBackgroundImageWithHexes(Canvas & canvas)
{
	// a colour scheme change flips usesGpuLayer() without touching backgroundNeedsRebuild
	if(backgroundNeedsRebuild || backgroundOnGpu != usesGpuLayer())
		rebuildBackgroundWithHexes();

	canvas.draw(*backgroundWithHexes, Point(0, 0));
}

void BattleFieldController::redrawBackgroundWithHexes()
{
	// Only marks the background stale - callers are netpack handlers on the network thread,
	// which must not take the GL context away from the rendering thread.
	backgroundNeedsRebuild = true;
}

void BattleFieldController::rebuildBackgroundWithHexes()
{
	backgroundNeedsRebuild = false;
	ensureBackgroundCanvas();

	const CStack *activeStack = owner.stacksController->getActiveStack();
	if(activeStack)
	{
		// 修仙两步回合：走过一段还能改走时，可走格按出发格的原范围铺；出手只能在原地（走过以后移动力为 0，可用格只剩脚下）
		attackFromHexes = owner.getBattle()->battleGetAvailableHexes(activeStack, false);
		availableHexes = activeStack->walkOrigin().isValid() ? owner.getBattle()->battleGetRewalkHexes(activeStack) : attackFromHexes;
	}
	else
	{
		availableHexes.clear();
		attackFromHexes.clear();
	}

	// prepare background graphic with hexes and shaded hexes
	if(scene)
		backgroundWithHexes->clear(Colors::TRANSPARENCY);
	else
		backgroundWithHexes->draw(backgroundImage(), Point(0,0));
	owner.obstacleController->showAbsoluteObstacles(*backgroundWithHexes);
	if(owner.siegeController)
		owner.siegeController->showAbsoluteObstacles(*backgroundWithHexes);

	BattleHexArray highlightedHexes;
	BattleHexArray attackRangeHexes;
	BattleHexArray spellHexes;
	BattleHexArray reachHexes;
	BattleHexArray enemyHexes;
	// 修仙两步回合：点了行动菜单的“攻击”，出手范围用攻击格（赭金）画站在原地够得着的范围（近战按攻击形状、远程按射程），
	// 红格只标原地就能打的敌人
	if(activeStack && owner.actionsController->attackModeActive())
	{
		BattleHexArray reach;
		if(owner.getBattle()->battleCanShoot(activeStack))
		{
			// 没有射程限制（LIMITED_SHOOTING_RANGE）的远程单位全场都打得到，不铺范围格
			const int range = activeStack->hasBonusOfType(BonusType::LIMITED_SHOOTING_RANGE) ? activeStack->getShootingRangeDistance() : -1;
			for(si16 hex = 0; hex < GameConstants::BFIELD_SIZE; hex++)
				if(BattleHex(hex).isAvailable() && BattleHex::getDistance(activeStack->getPosition(), hex) <= range && !activeStack->coversPos(hex))
					reach.insert(hex);
		}
		else
			reach = owner.getBattle()->battleGetMeleeTargetableHexes(activeStack);

		BattleHexArray targets;
		for(const auto * unit : owner.getBattle()->battleGetUnitsIf([&](const battle::Unit * u) { return u->alive() && owner.getBattle()->battleCanAttackUnit(activeStack, u); }))
		{
			const bool shootable = owner.getBattle()->battleCanShoot(activeStack, unit->getPosition());
			if(shootable || owner.getBattle()->isMeleeAttackPossible(activeStack, unit))
				for(const auto & unitHex : unit->getHexes())
					targets.insert(unitHex);
		}

		for(si16 hex = 0; hex < GameConstants::BFIELD_SIZE; hex++)
		{
			if(targets.contains(hex))
			{
				showHighlightedHex(*backgroundWithHexes, cellEnemyShade ? cellEnemyShade : cellRangeShade, hex, false);
				enemyHexes.insert(hex);
			}
			else if(reach.contains(hex))
			{
				showHighlightedHex(*backgroundWithHexes, cellAttackShade, hex, false);
				attackRangeHexes.insert(hex);
			}
		}
	}
	// 施法选目标（修士功法、兵种法术）：不画移动范围，只铺这个法术能施放的格子（全场都能放的不铺，见 spellTargetHexes）
	else if(owner.actionsController->spellTargetingActive())
	{
		spellHexes = owner.actionsController->spellTargetHexes();
		// 英雄技能体系 P5：功法（法术带 battleEffects.technique.reach）先把肉身射程内的格子铺一层射程底色（主题 hexReach，
		// 没有时用攻击格底色），按肉身占的格到该格的最近格距算，与 heroTechnique.lua 口径一致；能选的目标格再盖施法格底色
		if(activeStack)
		{
			const CSpell * spell = owner.actionsController->getCurrentSpell(BattleHex());
			for(const auto & action : owner.actionsController->getPossibleActions())
				if(!spell && action.spellcast())
					spell = action.spell().toSpell();
			const int reach = CultivationUI::techniqueReach(spell);
			if(reach > 0)
			{
				for(si16 hex = 0; hex < GameConstants::BFIELD_SIZE; hex++)
				{
					const BattleHex target(hex);
					if(!target.isAvailable() || spellHexes.contains(target) || activeStack->coversPos(target))
						continue;
					int distance = BattleHex::getDistance(activeStack->getPosition(), target);
					for(const auto & own : activeStack->getHexes())
						distance = std::min<int>(distance, BattleHex::getDistance(own, target));
					if(distance <= reach)
					{
						showHighlightedHex(*backgroundWithHexes, cellReachShade, target, false);
						reachHexes.insert(target);
					}
				}
			}
		}
		for(const auto & hex : spellHexes)
			showHighlightedHex(*backgroundWithHexes, cellSpellShade, hex, false);
	}
	// show shaded hexes for active's stack valid movement and the hexes that it can attack
	else if(activeStack && settings["battle"]["stackRange"].Bool())
	{
		auto occupiableHexes = owner.getBattle()->battleGetOccupiableHexes(availableHexes, activeStack);
		BattleHexArray attackableHexes;
		BattleHexArray enemyUnitHexes;
		for(si16 hex = 0; hex < GameConstants::BFIELD_SIZE; hex++)
		{
			const CStack * target = owner.getBattle()->battleGetStackByPos(hex, true);
			if((owner.getBattle()->battleCanAttackUnit(activeStack, target) &&
					owner.getBattle()->battleCanAttackHex(attackFromHexes, activeStack, hex)) ||
				(target && owner.getBattle()->battleCanShoot(activeStack, hex)))
			{
				attackableHexes.insert(hex);
				// 能打到的敌人整只标红（双格兵两格都红），不只是够得着的那一格
				if(target && cellEnemyShade)
					for(const auto & unitHex : target->getHexes())
						enemyUnitHexes.insert(unitHex);
			}
		}

		// 能打到的敌人另用红底红边（主题有 hexEnemy 时），其余可走、可打的格用范围格底色
		for(si16 hex = 0; hex < GameConstants::BFIELD_SIZE; hex++)
		{
			if(enemyUnitHexes.contains(hex))
			{
				showHighlightedHex(*backgroundWithHexes, cellEnemyShade, hex, false);
				enemyHexes.insert(hex);
			}
			else if(occupiableHexes.contains(hex) || attackableHexes.contains(hex))
			{
				showHighlightedHex(*backgroundWithHexes, cellRangeShade, hex, false);
				highlightedHexes.insert(hex);
			}
		}
	}

	// draw cell borders
	if(settings["battle"]["cellBorders"].Bool())
	{
		for(int i=0; i<GameConstants::BFIELD_SIZE; ++i)
		{
			if(i % GameConstants::BFIELD_WIDTH == 0)
				continue;
			if(i % GameConstants::BFIELD_WIDTH == GameConstants::BFIELD_WIDTH - 1)
				continue;

			backgroundWithHexes->draw(cellBorder, hexPositionLocal(i).topLeft());
		}
	}

	// Padded strokes are drawn after all fills so adjacent tiles cannot clip or cover them.
	// 主题给了按边画的图（笔墨格子乙版）就只沿区域外缘勾一笔、内部共用边各画一道淡线；和敌人格相邻的边留给红边画
	if(rangeEdges.valid())
		drawRegionEdges(*backgroundWithHexes, highlightedHexes, enemyHexes, rangeEdges);
	else if(cellActiveBorder)
		for(const auto & hex : highlightedHexes)
			backgroundWithHexes->draw(cellActiveBorder, hexPositionLocal(hex).topLeft() - Point(2, 2));
	if(attackEdges.valid())
		drawRegionEdges(*backgroundWithHexes, attackRangeHexes, enemyHexes, attackEdges);
	else if(cellAttackBorder)
		for(const auto & hex : attackRangeHexes)
			backgroundWithHexes->draw(cellAttackBorder, hexPositionLocal(hex).topLeft() - Point(2, 2));
	if(reachEdges.valid())
		drawRegionEdges(*backgroundWithHexes, reachHexes, spellHexes, reachEdges);
	else if(cellReachBorder)
		for(const auto & hex : reachHexes)
			backgroundWithHexes->draw(cellReachBorder, hexPositionLocal(hex).topLeft() - Point(2, 2));
	if(spellEdges.valid())
		drawRegionEdges(*backgroundWithHexes, spellHexes, BattleHexArray(), spellEdges);
	else if(cellSpellBorder)
		for(const auto & hex : spellHexes)
			backgroundWithHexes->draw(cellSpellBorder, hexPositionLocal(hex).topLeft() - Point(2, 2));
	// 红边最后画：和范围格共用的那条边以红色为准
	if(cellEnemyBorder)
		for(const auto & hex : enemyHexes)
			backgroundWithHexes->draw(cellEnemyBorder, hexPositionLocal(hex).topLeft() - Point(2, 2));
}

void BattleFieldController::keepRegionEdges()
{
	// 三百多张小图，每场都要用：头一场多线程读进来，之后一直留着
	std::vector<ImageLocator> brushes;
	const std::function<void(const JsonNode &)> collect = [&](const JsonNode & node)
	{
		if(node.isString())
			brushes.emplace_back(ImagePath::fromJson(node), EImageBlitMode::SIMPLE);
		else if(node.isVector())
			for(const auto & item : node.Vector())
				collect(item);
		else if(node.isStruct())
			for(const auto & item : node.Struct())
				collect(item.second);
	};
	for(const auto & item : BattleTheme::config()["theme"]["images"].Struct())
		if(boost::starts_with(item.first, "hex"))
			collect(item.second);
	ENGINE->renderHandler().keepImages("battleHexes", brushes);
}

BattleFieldController::RegionEdgeStyle BattleFieldController::loadRegionEdges(const std::string & kind)
{
	static const std::array<std::string, 6> names = {"topLeft", "topRight", "right", "bottomRight", "bottomLeft", "left"};
	RegionEdgeStyle style;
	const auto & images = BattleTheme::config()["theme"]["images"];
	const auto & edges = images["hex" + kind + "Edges"];
	const auto & inner = images["hex" + kind + "Inner"];
	if(!edges.isStruct())
		return style;
	for(size_t d = 0; d < names.size(); ++d)
	{
		const auto & list = edges[names[d]];
		if(!list.isVector() || list.Vector().empty())
			return RegionEdgeStyle();
		for(const auto & path : list.Vector())
			style.outline[d].push_back(ENGINE->renderHandler().loadImage(ImagePath::fromJson(path), EImageBlitMode::SIMPLE));
		if(inner.isStruct() && inner[names[d]].isString())
			style.inner[d] = ENGINE->renderHandler().loadImage(ImagePath::fromJson(inner[names[d]]), EImageBlitMode::SIMPLE);
	}
	return style;
}

namespace
{
/// 邻格（越出战场的返回无效格）。不用 BattleHex::cloneInDirection(dir, false)：它越界时 x 会绕到上一行、下一行
BattleHex neighbourHex(const BattleHex & hex, int dir)
{
	const si16 x = hex.getX();
	const si16 y = hex.getY();
	const bool odd = y % 2;
	si16 nx = x;
	si16 ny = y;
	switch(dir)
	{
		case BattleHex::TOP_LEFT: nx = odd ? x - 1 : x; ny = y - 1; break;
		case BattleHex::TOP_RIGHT: nx = odd ? x : x + 1; ny = y - 1; break;
		case BattleHex::RIGHT: nx = x + 1; break;
		case BattleHex::BOTTOM_RIGHT: nx = odd ? x : x + 1; ny = y + 1; break;
		case BattleHex::BOTTOM_LEFT: nx = odd ? x - 1 : x; ny = y + 1; break;
		case BattleHex::LEFT: nx = x - 1; break;
		default: return BattleHex();
	}
	if(nx < 0 || nx >= GameConstants::BFIELD_WIDTH || ny < 0 || ny >= GameConstants::BFIELD_HEIGHT)
		return BattleHex();
	return BattleHex(nx, ny);
}
}

void BattleFieldController::drawRegionEdges(Canvas & canvas, const BattleHexArray & region, const BattleHexArray & skip, const RegionEdgeStyle & style,
	bool withInner, bool closeAtFieldEdge)
{
	for(const auto & hex : region)
	{
		const Point pos = hexPositionLocal(hex).topLeft() - Point(2, 2);
		for(int d = 0; d < 6; ++d)
		{
			const BattleHex other = neighbourHex(hex, d);
			if(other.isValid() && region.contains(other))
			{
				// 共用边只由一侧画（往右、右下、左下看的那格），不叠两层
				if(withInner && (d == BattleHex::RIGHT || d == BattleHex::BOTTOM_RIGHT || d == BattleHex::BOTTOM_LEFT) && style.inner[d])
					canvas.draw(style.inner[d], pos);
			}
			else if(!closeAtFieldEdge && !(other.isValid() && other.isAvailable()))
			{
				continue;
			}
			else if(!(other.isValid() && skip.contains(other)))
			{
				// 外缘：同一方向的几种笔意按格号挑，整片看下来每条边不一样，同一格每帧挑到的不变
				const auto & variants = style.outline[d];
				canvas.draw(variants[(hex.toInt() * 7 + d * 5) % variants.size()], pos);
			}
		}
	}
}

void BattleFieldController::showHighlightedHex(Canvas & canvas, std::shared_ptr<IImage> highlight, const BattleHex & hex, bool darkBorder)
{
	Point hexPos = hexPositionLocal(hex).topLeft();

	canvas.draw(highlight, hexPos);
	if(!darkBorder && settings["battle"]["cellBorders"].Bool())
		canvas.draw(cellBorder, hexPos);
}

BattleHexArray BattleFieldController::getHighlightedHexesForActiveStack()
{
	if(!owner.stacksController->getActiveStack())
		return BattleHexArray();

	if(!settings["battle"]["stackRange"].Bool())
		return BattleHexArray();

	auto hoveredHex = getHoveredHex();

	return owner.getBattle()->battleGetAttackedHexes(owner.stacksController->getActiveStack(), hoveredHex);
}

BattleHexArray BattleFieldController::getMovementRangeForHoveredStack()
{
	if (!owner.stacksController->getActiveStack())
		return BattleHexArray();

	if (!settings["battle"]["movementHighlightOnHover"].Bool() && !ENGINE->isKeyboardShiftDown())
		return BattleHexArray();

	auto hoveredStack = getHoveredStack();
	return hoveredStack ? owner.getBattle()->battleGetOccupiableHexes(hoveredStack, true) : BattleHexArray();
}

BattleHexArray BattleFieldController::getHighlightedHexesForSpellRange()
{
	BattleHexArray result;
	auto hoveredHex = getHoveredHex();

	const spells::Caster *caster = nullptr;
	const CSpell *spell = nullptr;

	spells::Mode mode = owner.actionsController->getCurrentCastMode();
	spell = owner.actionsController->getCurrentSpell(hoveredHex);
	caster = owner.actionsController->getCurrentSpellcaster();

	if(caster && spell) //when casting spell
	{
		// printing shaded hex(es)
		spells::BattleCast event(owner.getBattle().get(), caster, mode, spell);
		auto shadedHexes = spell->battleMechanics(&event)->rangeInHexes(hoveredHex);

		for(const BattleHex & shadedHex : shadedHexes)
		{
			if((shadedHex.getX() != 0) && (shadedHex.getX() != GameConstants::BFIELD_WIDTH - 1))
				result.insert(shadedHex);
		}
	}
	return result;
}

BattleHexArray BattleFieldController::getHighlightedHexesForMovementTarget()
{
	const CStack * stack = owner.stacksController->getActiveStack();
	auto hoveredHex = getHoveredHex();

	if(!stack)
		return {};

	// 原地出手（菜单“攻击”或走过一段之后）没有“走到哪一格”可预览；
	// 走过一段还能改走时，悬停空格照样预览改走到哪
	if(owner.actionsController->attackInPlaceOnly())
	{
		if(owner.actionsController->attackModeActive() || !stack->walkOrigin().isValid())
			return {};
		const auto rewalkHex = owner.getBattle()->toWhichHexMove(availableHexes, stack, hoveredHex);
		if(!rewalkHex.isValid() || rewalkHex == stack->getPosition())
			return {};
		if(stack->doubleWide())
			return {rewalkHex, stack->occupiedHex(rewalkHex)};
		return {rewalkHex};
	}

	auto hoveredStack = owner.getBattle()->battleGetStackByPos(hoveredHex, false);

	bool canReach = owner.getBattle()->battleCanAttackHex(attackFromHexes, stack, hoveredHex);
	bool canAttack = canReach && (owner.getBattle()->battleCanAttackUnit(stack, hoveredStack));
	bool adjacentSpellCaster = stack->hasBonusOfType(BonusType::ADJACENT_SPELLCASTER) && stack->canCast();
	bool canCastAdjacentSpell = false;
	if (canReach && adjacentSpellCaster && hoveredStack)
	{
		spells::Mode mode = owner.actionsController->getCurrentCastMode();
		auto * spell = owner.actionsController->getCurrentSpell(hoveredHex);
		auto * caster = owner.actionsController->getCurrentSpellcaster();
		if(caster && spell)
		{
			spells::Target target;
			target.emplace_back(hoveredStack);
			target.emplace_back(hoveredHex);

			spells::BattleCast event(owner.getBattle().get(), caster, mode, spell);
			canCastAdjacentSpell = spell->battleMechanics(&event)->canBeCastAt(target);
		}
	}

	if(canAttack || canCastAdjacentSpell)
	{
		const bool allowLongWeapon = owner.actionsController->currentActionUsesLongWeapon(hoveredHex);
		BattleHex fromHex = owner.getBattle()->fromWhichHexAttack(stack, hoveredHex, selectAttackDirection(hoveredHex), allowLongWeapon);
		assert(fromHex.isValid());
		if(stack->doubleWide())
			return {fromHex, stack->occupiedHex(fromHex)};

		return {fromHex};
	}

	auto toHex = owner.getBattle()->toWhichHexMove(availableHexes, stack, hoveredHex);
	if (!toHex.isValid())
		return {};
	
	if (stack->doubleWide())
		return {toHex, stack->occupiedHex(toHex)};
	else
		return {toHex};
}

// Range limit highlight helpers

BattleHexArray BattleFieldController::getRangeHexes(const BattleHex & sourceHex, uint8_t distance) const
{
	BattleHexArray rangeHexes;

	if (!settings["battle"]["rangeLimitHighlightOnHover"].Bool() && !ENGINE->isKeyboardShiftDown())
		return rangeHexes;

	// get only battlefield hexes that are within the given distance
	for(auto i = 0; i < GameConstants::BFIELD_SIZE; i++)
	{
		BattleHex hex(i);
		if(hex.isAvailable() && BattleHex::getDistance(sourceHex, hex) <= distance)
			rangeHexes.insert(hex);
	}

	return rangeHexes;
}

BattleHexArray BattleFieldController::getRangeLimitHexes(const BattleHex & sourceHex, const BattleHexArray & rangeHexes, uint8_t distanceToLimit) const
{
	BattleHexArray rangeLimitHexes;

	// from range hexes get only the ones at the limit
	for(auto & hex : rangeHexes)
	{
		if(BattleHex::getDistance(sourceHex, hex) == distanceToLimit)
			rangeLimitHexes.insert(hex);
	}

	return rangeLimitHexes;
}

bool BattleFieldController::isHexInRangeLimit(const BattleHex & hex, const BattleHexArray & rangeLimitHexes, int * hexIndexInRangeLimit) const
{
	bool  hexInRangeLimit = false;

	if(!rangeLimitHexes.empty())
	{
		auto pos = std::find(rangeLimitHexes.begin(), rangeLimitHexes.end(), hex);
		*hexIndexInRangeLimit = std::distance(rangeLimitHexes.begin(), pos);
		hexInRangeLimit = pos != rangeLimitHexes.end();
	}

	return hexInRangeLimit;
}

std::vector<std::vector<BattleHex::EDir>> BattleFieldController::getOutsideNeighbourDirectionsForLimitHexes(
	const BattleHexArray & wholeRangeHexes, const BattleHexArray & rangeLimitHexes) const
{
	std::vector<std::vector<BattleHex::EDir>> output;

	if(wholeRangeHexes.empty())
		return output;

	for(const auto & hex : rangeLimitHexes)
	{
		// get all neighbours and their directions
		
		const BattleHexArray & neighbouringTiles = hex.getAllNeighbouringTiles();

		std::vector<BattleHex::EDir> outsideNeighbourDirections;

		// for each neighbour add to output only the valid ones and only that are not found in range Hexes
		for(auto direction = 0; direction < 6; direction++)
		{
			if(!neighbouringTiles[direction].isAvailable())
				continue;

			if(!wholeRangeHexes.contains(neighbouringTiles[direction]))
				outsideNeighbourDirections.push_back(BattleHex::EDir(direction)); // push direction
		}

		output.push_back(outsideNeighbourDirections);
	}

	return output;
}

std::vector<std::shared_ptr<IImage>> BattleFieldController::calculateRangeLimitHighlightImages(std::vector<std::vector<BattleHex::EDir>> hexesNeighbourDirections, std::shared_ptr<CAnimation> limitImages)
{
	std::vector<std::shared_ptr<IImage>> output; // if no image is to be shown an empty image is still added to help with traverssing the range

	if(hexesNeighbourDirections.empty())
		return output;

	for(auto & directions : hexesNeighbourDirections)
	{
		std::bitset<6> mask;
		
		// convert directions to mask
		for(auto direction : directions)
			mask.set(direction);

		uint8_t imageKey = static_cast<uint8_t>(mask.to_ulong());
		output.push_back(limitImages->getImage(hexEdgeMaskToFrameIndex.at(imageKey)));
	}

	return output;
}

void BattleFieldController::calculateRangeLimitAndHighlightImages(uint8_t distance, std::shared_ptr<CAnimation> rangeLimitImages, BattleHexArray & rangeLimitHexes, std::vector<std::shared_ptr<IImage>> & rangeLimitHexesHighlights)
{
		BattleHexArray rangeHexes = getRangeHexes(hoveredHex, distance);
		rangeLimitHexes = getRangeLimitHexes(hoveredHex, rangeHexes, distance);
		std::vector<std::vector<BattleHex::EDir>> rangeLimitNeighbourDirections = getOutsideNeighbourDirectionsForLimitHexes(rangeHexes, rangeLimitHexes);
		rangeLimitHexesHighlights = calculateRangeLimitHighlightImages(rangeLimitNeighbourDirections, rangeLimitImages);
}

BattleHexArray BattleFieldController::getAttackReachForHoveredStack(const CStack * stack, const BattleHexArray & movementRange)
{
	BattleHexArray reach;
	if(!stack || movementRange.empty())
		return reach;

	const auto battle = owner.getBattle();
	const bool shoots = battle->battleCanShoot(stack);
	const bool limitedRange = stack->hasBonusOfType(BonusType::LIMITED_SHOOTING_RANGE);
	if(shoots && !limitedRange)
		return reach;

	// 能站的格（不含双格单位的尾格）+ 原地；两步回合里走完还能出手，所以每个落脚处都算
	BattleHexArray positions = battle->battleGetAvailableHexes(stack, true);
	positions.insert(stack->getPosition());
	const int range = shoots ? stack->getShootingRangeDistance() : 0;
	for(const auto & pos : positions)
	{
		for(const auto & hex : battle->battleGetMeleeTargetableHexes(stack, pos))
			reach.insert(hex);
		if(range > 0)
			for(si16 hex = 0; hex < GameConstants::BFIELD_SIZE; hex++)
				if(BattleHex::getDistance(pos, hex) <= range)
					reach.insert(hex);
	}

	BattleHexArray result;
	for(const auto & hex : reach)
		if(hex.isAvailable() && !movementRange.contains(hex) && !stack->coversPos(hex))
			result.insert(hex);
	return result;
}

void BattleFieldController::showHighlightedHexes(Canvas & canvas)
{
	BattleHexArray rangedFullDamageLimitHexes;
	BattleHexArray shootingRangeLimitHexes;

	std::vector<std::shared_ptr<IImage>> rangedFullDamageLimitHexesHighlights;
	std::vector<std::shared_ptr<IImage>> shootingRangeLimitHexesHighlights;

	BattleHexArray hoveredStackMovementRangeHexes = getMovementRangeForHoveredStack();
	BattleHexArray hoveredSpellHexes = getHighlightedHexesForSpellRange();
	BattleHexArray hoveredMoveHexes  = getHighlightedHexesForMovementTarget();

	BattleHex hoveredHex = getHoveredHex();
	BattleHexArray hoveredMouseHex = hoveredHex.isAvailable() ? BattleHexArray({ hoveredHex }) : BattleHexArray();

	const CStack * hoveredStack = getHoveredStack();
	if(!hoveredStack && hoveredHex == BattleHex::INVALID)
		return;

	// 2026-12-20 笔墨格子：指到的单位按敌我挑一套按边画的样式（主题没写 hexThreatEdges / hexAllyEdges 时照旧每格铺图）
	const bool hoveredIsEnemy = hoveredStack && hoveredStack->unitSide() != owner.getBattle()->battleGetMySide();
	const RegionEdgeStyle & moveStyle = hoveredIsEnemy ? threatEdges : allyEdges;
	const RegionEdgeStyle & reachStyle = hoveredIsEnemy ? threatReachEdges : allyReachEdges;
	const auto moveShade = hoveredIsEnemy ? cellThreatShade : cellAllyShade;
	const auto reachShade = hoveredIsEnemy ? cellThreatReachShade : cellAllyReachShade;
	const bool brushMovement = moveStyle.valid() && moveShade;
	BattleHexArray hoveredStackReachHexes;
	BattleHexArray brushFullDamageRange;
	BattleHexArray brushShootingRange;
	if(brushMovement)
	{
		// 指到正在出手的单位：它的行动范围已经画在底图里，不再叠一层
		if(hoveredStack && hoveredStack == owner.stacksController->getActiveStack() && settings["battle"]["stackRange"].Bool())
			hoveredStackMovementRangeHexes.clear();
		if(reachStyle.valid() && reachShade)
			hoveredStackReachHexes = getAttackReachForHoveredStack(hoveredStack, hoveredStackMovementRangeHexes);
	}

	// 射程边界（按住 Shift 或开了 rangeLimitHighlightOnHover）：笔墨格子下改成沿边界勾一笔，满伤射程淡赭、最远射程按敌我
	if(hoveredStack && hoveredStack->isShooter() && brushMovement && reachEdges.valid() && reachStyle.valid())
	{
		brushFullDamageRange = getRangeHexes(hoveredStack->getPosition(), hoveredStack->getRangedFullDamageDistance());
		brushShootingRange = getRangeHexes(hoveredStack->getPosition(), hoveredStack->getShootingRangeDistance());
	}
	// skip range limit calculations if unit hovered is not a shooter
	else if(hoveredStack && hoveredStack->isShooter())
	{
		// calculate array with highlight images for ranged full damage limit
		auto rangedFullDamageDistance = hoveredStack->getRangedFullDamageDistance();
		calculateRangeLimitAndHighlightImages(rangedFullDamageDistance, rangedFullDamageLimitImages, rangedFullDamageLimitHexes, rangedFullDamageLimitHexesHighlights);

		// calculate array with highlight images for shooting range limit
		auto shootingRangeDistance = hoveredStack->getShootingRangeDistance();
		calculateRangeLimitAndHighlightImages(shootingRangeDistance, shootingRangeLimitImages, shootingRangeLimitHexes, shootingRangeLimitHexesHighlights);
	}

	bool useSpellRangeForMouse = hoveredHex != BattleHex::INVALID
		&& (owner.actionsController->currentActionSpellcasting(getHoveredHex())
			|| owner.actionsController->creatureSpellcastingModeActive()); //at least shooting with SPELL_LIKE_ATTACK can operate in spellcasting mode without being actual spellcast
	bool useMoveRangeForMouse = !hoveredMoveHexes.empty() || !settings["battle"]["mouseShadow"].Bool();


	BattleHexArray hoveredMouseHexes;
	if(hoveredHex != BattleHex::INVALID && owner.actionsController->currentActionWalkAndCast(getHoveredHex()))
	{
		hoveredMouseHexes = hoveredSpellHexes;
		for(const auto & hex : useMoveRangeForMouse ? hoveredMoveHexes : hoveredMouseHex)
		{
			hoveredMouseHexes.insert(hex);
		}
	}
	else
	{
		hoveredMouseHexes = useSpellRangeForMouse
			? hoveredSpellHexes
			: ( useMoveRangeForMouse ? hoveredMoveHexes : hoveredMouseHex);
	}

	// 修仙攻击形状：悬停在能打的敌人上时，把这一击盖到的格子一并压暗（直线贯穿、扇形、周身）
	if(hoveredHex != BattleHex::INVALID && !useSpellRangeForMouse)
	{
		for(const auto & hex : owner.actionsController->attackShapePreview(hoveredHex))
			hoveredMouseHexes.insert(hex);
	}

	for(int hex = 0; hex < GameConstants::BFIELD_SIZE; ++hex)
	{
		bool stackMovement = hoveredStackMovementRangeHexes.contains(hex);
		bool mouse = hoveredMouseHexes.contains(hex);

		// calculate if hex is Ranged Full Damage Limit and its position in highlight array
		int hexIndexInRangedFullDamageLimit = 0;
		bool hexInRangedFullDamageLimit = isHexInRangeLimit(hex, rangedFullDamageLimitHexes, &hexIndexInRangedFullDamageLimit);

		// calculate if hex is Shooting Range Limit and its position in highlight array
		int hexIndexInShootingRangeLimit = 0;
		bool hexInShootingRangeLimit = isHexInRangeLimit(hex, shootingRangeLimitHexes, &hexIndexInShootingRangeLimit);

		if(brushMovement)
		{
			// 笔墨格子：先铺底色（移动范围薄、攻击范围更淡），线条等底色都铺完再按边画
			if(stackMovement)
				canvas.draw(moveShade, hexPositionLocal(hex).topLeft());
			else if(hoveredStackReachHexes.contains(hex))
				canvas.draw(reachShade, hexPositionLocal(hex).topLeft());
			if(mouse)
				showHighlightedHex(canvas, cellHoverShade, hex, true);
		}
		else
		{
			if(stackMovement && mouse) // area where hovered stackMovement can move shown with highlight. Because also affected by mouse cursor, shade as well
			{
				showHighlightedHex(canvas, cellUnitMovementHighlight, hex, false);
				showHighlightedHex(canvas, cellHoverShade, hex, true);
			}
			if(!stackMovement && mouse) // hexes affected only at mouse cursor shown as shaded
			{
				showHighlightedHex(canvas, cellHoverShade, hex, true);
			}
			if(stackMovement && !mouse) // hexes where hovered stackMovement can move shown with highlight
			{
				showHighlightedHex(canvas, cellUnitMovementHighlight, hex, false);
			}
		}
		if(hexInRangedFullDamageLimit)
		{
			showHighlightedHex(canvas, rangedFullDamageLimitHexesHighlights[hexIndexInRangedFullDamageLimit], hex, false);
		}
		if(hexInShootingRangeLimit)
		{
			showHighlightedHex(canvas, shootingRangeLimitHexesHighlights[hexIndexInShootingRangeLimit], hex, false);
		}
	}

	if(brushMovement)
	{
		// 攻击范围只勾外缘（和移动范围相接的那圈由移动范围的线画），移动范围外缘一笔 + 内部淡线
		drawRegionEdges(canvas, hoveredStackReachHexes, hoveredStackMovementRangeHexes, reachStyle);
		drawRegionEdges(canvas, hoveredStackMovementRangeHexes, BattleHexArray(), moveStyle);
		drawRegionEdges(canvas, brushFullDamageRange, BattleHexArray(), reachEdges, false, false);
		drawRegionEdges(canvas, brushShootingRange, BattleHexArray(), reachStyle, false, false);
	}

	// 悬停格外沿的亮边比格子宽，等所有底色画完再画，免得被相邻格盖住
	if(cellHoverBorder)
		for(const auto & hex : hoveredMouseHexes)
			canvas.draw(cellHoverBorder, hexPositionLocal(hex).topLeft() - Point(2, 2));
}

Rect BattleFieldController::hexPositionLocal(const BattleHex & hex) const
{
	int x = 14 + ((hex.getY())%2==0 ? 22 : 0) + 44*hex.getX();
	int y = 86 + 42 *hex.getY();
	int w = cellShade->width();
	int h = cellShade->height();
	return Rect(x, y, w, h);
}

Rect BattleFieldController::hexPositionAbsolute(const BattleHex & hex) const
{
	if(scene)
		return scene->toScreen(hexPositionLocal(hex)) + pos.topLeft();
	return hexPositionLocal(hex) + pos.topLeft();
}

bool BattleFieldController::isPixelInHex(Point const & position)
{
	return !cellHitMask->isTransparent(position);
}

BattleHex BattleFieldController::getHoveredHex()
{
	// if mouse is not over the battlefield itself but over a stack in the battle queue,
	// treat the position of that stack as the hovered hex so that pointing at the queue
	// is equivalent to pointing at the stack on the battlefield
	if(hoveredHex == BattleHex::INVALID)
	{
		if(const CStack * queueStack = getQueueHoveredStack())
			return queueStack->getPosition();
	}

	return hoveredHex;
}

const CStack* BattleFieldController::getQueueHoveredStack() const
{
	if(!owner.windowObject->getQueueHoveredUnitId().has_value())
		return nullptr;

	for(const CStack * stack : owner.getBattle()->battleGetAllStacks())
		if(stack->unitId() == *owner.windowObject->getQueueHoveredUnitId())
			return stack;

	return nullptr;
}

const CStack* BattleFieldController::getHoveredStack()
{
	const CStack* hoveredStack = owner.getBattle()->battleGetStackByPos(hoveredHex, true);

	if(const CStack * queueStack = getQueueHoveredStack())
		hoveredStack = queueStack;

	return hoveredStack;
}

BattleHex BattleFieldController::getHexAtPosition(Point hoverPos)
{
	// 没画出来的英雄形象不占地方，底下的格子照常悬停、点击
	if (owner.attackingHero && owner.attackingHero->shown())
	{
		if (owner.attackingHero->pos.isInside(hoverPos))
			return BattleHex::HERO_ATTACKER;
	}

	if (owner.defendingHero && owner.defendingHero->shown())
	{
		if (owner.defendingHero->pos.isInside(hoverPos))
			return BattleHex::HERO_DEFENDER;
	}

	// 操作投石车时，指到阵塔、主阵眼的图上就算指到它那一格：图立得高，脚下那一格常常被挡着
	if(const auto * ward = scene && owner.siegeController ? owner.siegeController->getWard() : nullptr)
	{
		const CStack * activeStack = owner.stacksController->getActiveStack();
		if(activeStack && activeStack->hasBonusOfType(BonusType::CATAPULT))
		{
			const EWallPart part = ward->standAt(hoverPos - pos.topLeft());
			if(part != EWallPart::INVALID)
				return owner.getBattle()->wallPartToBattleHex(part);
		}
	}

	// 2.5D 场景：光标先反算回平面坐标，再按原来的格子遮罩查
	const Point flatPos = scene ? scene->toFlat(hoverPos - pos.topLeft()) : hoverPos - pos.topLeft();
	for (int h = 0; h < GameConstants::BFIELD_SIZE; ++h)
	{
		Rect hexPosition = hexPositionLocal(h);

		if (!hexPosition.isInside(flatPos))
			continue;

		if (isPixelInHex(flatPos - hexPosition.topLeft()))
			return h;
	}

	return BattleHex::INVALID;
}

BattleHex::EDir BattleFieldController::selectAttackDirection(const BattleHex & myNumber) const
{
	auto attacker = owner.stacksController->getActiveStack();
	assert(attacker);

	// When the target is pointed at through the battle queue there is no meaningful mouse
	// position on the battlefield to derive an approach direction from, so the raw cursor
	// position would always yield the same corner. Instead, pretend the cursor sits on the
	// attacker: the nearest-test-point logic below then selects the attack-from hex closest
	// to the attacker, which is what a player usually wants when simply saying "attack that
	// stack".
	Point originPoint = currentAttackOriginPoint;
	if(!pos.isInside(originPoint) && getQueueHoveredStack() != nullptr)
		originPoint = hexPositionAbsolute(attacker->getPosition()).center();

	const BattleHexArray & neighbours = myNumber.getAllNeighbouringTiles();
	// For each valid direction, select position to test against
	std::array<Point, 8> testPoint;
	testPoint.fill(Point::makeInvalid());

	for (size_t i = 0; i < 6; ++i)
		if (owner.getBattle()->battleCanAttackHex(attackFromHexes, attacker, myNumber, BattleHex::EDir(i)))
			testPoint[i] = hexPositionAbsolute(neighbours[i]).center();

	// For bottom/top directions select central point, but move it a bit away from true center to reduce zones allocated to them
	if (owner.getBattle()->battleCanAttackHex(attackFromHexes, attacker, myNumber, BattleHex::EDir(6)))
		testPoint[6] = (hexPositionAbsolute(neighbours[0]).center() + hexPositionAbsolute(neighbours[1]).center()) / 2 + Point(0, -5);

	if (owner.getBattle()->battleCanAttackHex(attackFromHexes, attacker, myNumber, BattleHex::EDir(7)))
		testPoint[7] = (hexPositionAbsolute(neighbours[3]).center() + hexPositionAbsolute(neighbours[4]).center()) / 2 + Point(0,  5);

	// Compute distance between tested position & cursor position and pick nearest
	int nearestDistance = std::numeric_limits<int>::max();
	size_t nearest = -1;

	for (size_t i = 0; i < 8; ++i)
	{
		if (testPoint[i].isValid())
		{
			int distance = (testPoint[i].y - originPoint.y)*(testPoint[i].y - originPoint.y) + (testPoint[i].x - originPoint.x)*(testPoint[i].x - originPoint.x);
			if (nearest == -1 || distance < nearestDistance)
			{
				nearestDistance = distance;
				nearest = i;
			}
		}
	}

	if (nearest == -1)
		// Zero available tiles to attack from
		logGlobal->error("Error: cannot find a hex to attack hex %d from!", myNumber);
	return BattleHex::EDir(nearest);
}

void BattleFieldController::updateAccessibleHexes()
{
	auto accessibility = owner.getBattle()->getAccessibility();

	for(int i = 0; i < accessibility.size(); i++)
		stackCountOutsideHexes[i] = (accessibility[i] == EAccessibility::ACCESSIBLE || (accessibility[i] == EAccessibility::SIDE_COLUMN));
}

bool BattleFieldController::stackCountOutsideHex(const BattleHex & number) const
{
	return stackCountOutsideHexes[number.toInt()];
}

void BattleFieldController::showAll(Canvas & to)
{
	show(to);
}

void BattleFieldController::tick(uint32_t msPassed)
{
	updateShake();
	updateAccessibleHexes();
	if(scene)
		scene->tick(msPassed);
	if(owner.siegeController)
		owner.siegeController->tick(msPassed);
	owner.stacksController->tick(msPassed);
	owner.obstacleController->tick(msPassed);
	owner.projectilesController->tick(msPassed);
}

void BattleFieldController::show(Canvas & to)
{
	if(usesGpuLayer())
	{
		// the battlefield is composited from its own GPU layer, so the software screen only
		// has to stop covering it. Safe from any thread - it only writes into the surface.
		to.drawColor(layerHole.w > 0 ? layerHole : pos, ColorRGBA(0, 0, 0, 0));

		// a redraw arriving from another thread is queued by CIntObject::redraw() and reaches us
		// from the next frame instead, so by here the GL context is ours
		assert(ENGINE->amIGuiThread());

		Canvas layer = ENGINE->screenHandler().getLayerCanvas(GpuRenderLayer::BATTLE);
		if(layerUnderlay)
			layerUnderlay(layer);

		{
			CanvasClipRectGuard guard(layer, pos);
			renderFieldTo(layer);
		}

		if(fieldOverlay)
			fieldOverlay(layer);

		if (isActive() && isGesturing() && getHoveredHex() != BattleHex::INVALID)
		{
			CanvasClipRectGuard guard(layer, pos);
			layer.draw(ENGINE->cursor().getCurrentImage(), hexPositionAbsolute(getHoveredHex()).center() - ENGINE->cursor().getPivotOffset());
		}

		return;
	}

	CanvasClipRectGuard guard(to, pos);

	renderFieldTo(to);

	if(fieldOverlay)
		fieldOverlay(to);

	if (isActive() && isGesturing() && getHoveredHex() != BattleHex::INVALID)
		to.draw(ENGINE->cursor().getCurrentImage(), hexPositionAbsolute(getHoveredHex()).center() - ENGINE->cursor().getPivotOffset());
}

bool BattleFieldController::needsFieldCanvas() const
{
	return pos.x < 0 || pos.y < 0;
}

void BattleFieldController::renderFieldTo(Canvas & target)
{
	if(!needsFieldCanvas())
	{
		fieldCanvas.reset();
		renderBattlefield(target, pos.topLeft() + shakeOffset);
		return;
	}

	// 离屏画布与战场露出的部分同大；震屏偏移在贴回去时加，离屏里每帧都由不透明底图整张盖满，不必先清
	const bool gpu = usesGpuLayer();
	if(!fieldCanvas || fieldCanvasOnGpu != gpu || fieldCanvas->getRenderArea().dimensions() != pos.dimensions() * ENGINE->screenHandler().getScalingFactor())
	{
		fieldCanvasOnGpu = gpu;
		fieldCanvas = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(pos.dimensions()));
	}

	renderBattlefield(*fieldCanvas, Point(0, 0));
	target.draw(*fieldCanvas, pos.topLeft() + shakeOffset);
}

bool BattleFieldController::receiveEvent(const Point & position, int eventType) const
{
	if (eventType == HOVER)
		return true;
	// 整案模式：卷轴、出手顺序盖住的地方点击归它们
	if(coveredAt && coveredAt(position))
		return false;
	return CIntObject::receiveEvent(position, eventType);
}

void BattleFieldController::replaceBackground(const ImagePath & image)
{
	auto replacement = ENGINE->renderHandler().loadImage(image, EImageBlitMode::OPAQUE);
	if(!replacement)
		return;
	background = replacement;
	backgroundPath = image;
	backgroundNeedsRebuild = true;
	// 带格子的离屏底图下次画的时候按新图重建（建离屏画布要在界面线程）
	backgroundWithHexes.reset();
}
