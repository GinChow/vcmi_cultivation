/*
 * BattleStacksController.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleStacksController.h"
#include "BattleTheme.h"

#include "BattleActionsController.h"
#include "BattleAnimationClasses.h"
#include "BattleEffectsController.h"
#include "BattleFieldController.h"
#include "BattleInterface.h"
#include "BattleProjectileController.h"
#include "BattleRenderer.h"
#include "BattleScene.h"
#include "BattleSiegeController.h"
#include "BattleWindow.h"
#include "CreatureAnimation.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../gui/WindowHandler.h"
#include "media/ISoundPlayer.h"
#include "render/Canvas.h"
#include "render/CAnimation.h"
#include "render/Colors.h"
#include "render/Graphics.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/CRandomGenerator.h"
#include "../../lib/CStack.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/battle/BattleAction.h"
#include "../../lib/battle/BattleHex.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/spells/ISpellMechanics.h"
#include "../../lib/spells/CSpell.h"
#include "../../lib/texts/TextOperations.h"
#include "../GameInstance.h"

namespace
{
/// 两个单位之间最近的一对格子（2026-12-07）：offset 是 to 那格格心相对 from 那格格心的屏幕偏移
/// （格宽 44、行高 42，单位像素），distance 是格距；任一方不在战场格上时 distance 为 int 最大值
struct HexGap
{
	Point offset;
	int distance = std::numeric_limits<int>::max();
};

/// 格心横坐标（不含整片战场的平移）：偶数行比奇数行往右错半格，与 BattleFieldController::hexPositionLocal 一致
int hexCenterX(const BattleHex & hex)
{
	return 44 * hex.getX() + (hex.getY() % 2 == 0 ? 22 : 0);
}

HexGap closestHexGap(const CStack * from, const CStack * to)
{
	HexGap best;
	if(!from->getPosition().isValid() || !to->getPosition().isValid())
		return best;

	for(const auto & a : from->getHexes())
	{
		for(const auto & b : to->getHexes())
		{
			const int distance = BattleHex::getDistance(a, b);
			const Point offset(hexCenterX(b) - hexCenterX(a), 42 * (b.getY() - a.getY()));
			// 一样近的取横向差最小的那对：宁可不转身，也别转错
			if(distance < best.distance || (distance == best.distance && std::abs(offset.x) < std::abs(best.offset.x)))
				best = HexGap{offset, distance};
		}
	}
	return best;
}
}

static void onAnimationFinished(const CStack *stack, std::weak_ptr<CreatureAnimation> anim)
{
	std::shared_ptr<CreatureAnimation> animation = anim.lock();
	if(!animation)
		return;

	if (!stack->isFrozen() && animation->getType() == ECreatureAnimType::FROZEN)
		animation->setType(ECreatureAnimType::HOLDING);

	if (animation->isIdle())
	{
		const CCreature *creature = stack->unitType();

		if (stack->isFrozen())
			animation->setType(ECreatureAnimType::FROZEN);
		else
		if (animation->framesInGroup(ECreatureAnimType::MOUSEON) > 0)
		{
			if (CRandomGenerator::getDefault().nextDouble(99.0) < creature->animation.timeBetweenFidgets *10)
				animation->playOnce(ECreatureAnimType::MOUSEON);
			else
				animation->setType(ECreatureAnimType::HOLDING);
		}
		else
		{
			animation->setType(ECreatureAnimType::HOLDING);
		}
	}
	// always reset callback
	animation->onAnimationReset += std::bind(&onAnimationFinished, stack, anim);
}

std::shared_ptr<CAnimation> BattleStacksController::loadActiveUnitMarker()
{
	const auto markerPath = AnimationPath::builtin("cultivation/active-unit");
	if(!CResourceHandler::get()->existsResource(markerPath.addPrefix("SPRITES/").toType<EResType::JSON>()))
		return nullptr;

	auto marker = ENGINE->renderHandler().loadAnimation(markerPath, EImageBlitMode::SIMPLE);
	for(size_t frame = 0; frame < marker->size(0); ++frame)
		marker->getImage(frame, 0);
	return marker;
}

BattleStacksController::BattleStacksController(BattleInterface & owner):
	owner(owner),
	activeStack(nullptr),
	stackToActivate(nullptr),
	animIDhelper(0)
{
	//preparing graphics for displaying amounts of creatures
	jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();
	amountNormal     = ENGINE->renderHandler().loadImage(ImagePath::builtin("combatUnitNumberWindowDefault"), EImageBlitMode::COLORKEY);
	amountPositive   = ENGINE->renderHandler().loadImage(ImagePath::builtin("combatUnitNumberWindowPositive"), EImageBlitMode::COLORKEY);
	amountNegative   = ENGINE->renderHandler().loadImage(ImagePath::builtin("combatUnitNumberWindowNegative"), EImageBlitMode::COLORKEY);
	amountEffNeutral = ENGINE->renderHandler().loadImage(ImagePath::builtin("combatUnitNumberWindowNeutral"), EImageBlitMode::COLORKEY);

	const auto & bars = BattleTheme::config()["theme"]["unitBars"];
	unitBars = !bars.isNull();
	unitBarsOnTop = bars["onTop"].isNull() || bars["onTop"].Bool();
	if(!bars["heroEmblem"].isNull())
		heroEmblem = ENGINE->renderHandler().loadImage(ImagePath::fromJson(bars["heroEmblem"]), EImageBlitMode::SIMPLE);
	// 水墨（概念图 06）：人数写在墨刷小牌正中，条压在牌下（unitBars.layout = "stacked"）
	unitBarsStacked = bars["layout"].isString() && bars["layout"].String() == "stacked";
	if(!bars["capImage"].isNull())
		unitCap = ENGINE->renderHandler().loadImage(ImagePath::fromJson(bars["capImage"]), EImageBlitMode::COLORKEY);

	activeUnitMarker = loadActiveUnitMarker();

	std::vector<const CStack*> stacks = owner.getBattle()->battleGetAllStacks(true);
	for(const CStack * s : stacks)
	{
		stackAdded(s, true);
	}
}

BattleHex BattleStacksController::getStackCurrentPosition(const CStack * stack) const
{
	if ( !stackAnimation.at(stack->unitId())->isMoving())
		return stack->getPosition();

	if (stack->hasBonusOfType(BonusType::FLYING) && stackAnimation.at(stack->unitId())->getType() == ECreatureAnimType::MOVING )
		return BattleHex::HEX_AFTER_ALL;

	for (auto & anim : currentAnimations)
	{
		// certainly ugly workaround but fixes quite annoying bug
		// stack position will be updated only *after* movement is finished
		// before this - stack is always at its initial position. Thus we need to find
		// its current position. Which can be found only in this class
		if (StackMoveAnimation *move = dynamic_cast<StackMoveAnimation*>(anim))
		{
			if (move->stack == stack)
				return std::max(move->prevHex, move->nextHex);
		}
	}
	return stack->getPosition();
}

std::vector<const CStack *> BattleStacksController::amountLiftedStacks()
{
	// 本方回合高亮的那几个（指到的兵、攻击会波及的兵、法术会落到的兵）+ 任何时候指针所在格上的兵或出手顺序里指到的头像。
	// 判定按脚下那格（同右键说明）：我们的兵个子高，指着前排兵的上身，落到的往往是后排那格，正好就是被挡住的那块牌子
	std::vector<const CStack *> result = mouseHoveredStacks;
	if(const CStack * pointed = owner.fieldController->getHoveredStack())
		result.push_back(pointed);
	return result;
}

void BattleStacksController::collectRenderableObjects(BattleRenderer & renderer)
{
	auto stacks = owner.getBattle()->battleGetAllStacks(false);
	const auto liftedAmounts = amountLiftedStacks();

	for (auto stack : stacks)
	{
		if (stackAnimation.find(stack->unitId()) == stackAnimation.end()) //e.g. for summoned but not yet handled stacks
			continue;

		//FIXME: hack to ignore ghost stacks
		if ((stackAnimation[stack->unitId()]->getType() == ECreatureAnimType::DEAD || stackAnimation[stack->unitId()]->getType() == ECreatureAnimType::HOLDING) && stack->isGhost())
			continue;

		auto layer = stackAnimation[stack->unitId()]->isDead() ? EBattleFieldLayer::CORPSES : EBattleFieldLayer::STACKS;
		auto location = getStackCurrentPosition(stack);

		if(activeUnitMarker && activeUnitMarker->size(0) && stack->alive()
			&& !stack->isGhost() && stack == (activeStack ? activeStack : actingStack))
		{
			renderer.insert(EBattleFieldLayer::GROUND_OBSTACLES, location, [this, stack](BattleRenderer::RendererRef canvas)
			{
				auto image = activeUnitMarker->getImage(static_cast<size_t>(activeUnitMarkerFrame), 0);
				const Point center = unitGroundCenter(stack);
				std::optional<CanvasImageTransformGuard> upright;
				if(const auto * scene = owner.fieldController->getScene())
					upright.emplace(canvas, scene->billboard(static_cast<float>(center.y)));
				canvas.draw(image, center + Point(0, -4) - image->dimensions() / 2);
			});
		}

		renderer.insert(layer, location, [this, stack]( BattleRenderer::RendererRef renderer ){
			showStack(renderer, stack);
		});

		if (stackNeedsAmountBox(stack))
		{
			// 青金名牌压在所有单位之上画；脚下血条按 unitBars.onTop：压在最上，或跟原版数量框一样按所在行画（前排的人挡住后排的条）。
			// 按行画时，指到的兵（见 amountLiftedStacks）的牌临时提到最上层，被前排挡住的人数指一下就看得见
			const bool onTop = (unitBars ? unitBarsOnTop : jadeTheme) || vstd::contains(liftedAmounts, stack);
			renderer.insert(EBattleFieldLayer::STACK_AMOUNTS, onTop ? BattleHex::HEX_AFTER_ALL : location, [this, stack]( BattleRenderer::RendererRef renderer ){
				showStackAmountBox(renderer, stack);
			});
		}
	}

	// removed units are ghosts (excluded from battleGetAllStacks); keep drawing those still fading out
	for(uint32_t id : fadingStacks)
	{
		const CStack * stack = owner.getBattle()->battleGetStackByID(id, false);
		if(!stack || !stack->isGhost() || stackAnimation.find(id) == stackAnimation.end())
			continue;

		auto layer = stackAnimation[id]->isDead() ? EBattleFieldLayer::CORPSES : EBattleFieldLayer::STACKS;
		renderer.insert(layer, getStackCurrentPosition(stack), [this, stack]( BattleRenderer::RendererRef renderer ){
			showStack(renderer, stack);
		});
	}
}

void BattleStacksController::stackReset(const CStack * stack)
{
	auto iter = stackAnimation.find(stack->unitId());

	if(iter == stackAnimation.end())
	{
		logGlobal->error("Unit %d have no animation", stack->unitId());
		return;
	}

	fadingStacks.erase(stack->unitId()); // a reset/resurrect makes it eligible to fade out again if killed later

	auto animation = iter->second;

	if(stack->alive() && animation->isDeadOrDying())
	{
		owner.addToAnimationStage(EAnimationEvents::HIT, [this, stack]()
		{
			addNewAnim(new ResurrectionAnimation(owner, stack));
		});
	}
}

void BattleStacksController::stackAdded(const CStack * stack, bool instant)
{
	// Tower shooters have only their upper half visible
	static const int turretCreatureAnimationHeight = 232;

	stackFacingRight[stack->unitId()] = stack->unitSide() == BattleSide::ATTACKER; // must be set before getting stack position

	Point coords = getStackPositionAtHex(stack->getPosition(), stack);

	if(stack->initialPosition < 0) //turret
	{
		assert(owner.siegeController);

		const CCreature *turretCreature = owner.siegeController->getTurretCreature(stack->initialPosition);

		stackAnimation[stack->unitId()] = AnimationControls::getAnimation(turretCreature);
		stackAnimation[stack->unitId()]->pos.h = turretCreatureAnimationHeight;
		stackAnimation[stack->unitId()]->pos.w = stackAnimation[stack->unitId()]->getWidth();

		// FIXME: workaround for visible animation of Medusa tails (animation disabled in H3)
		if (turretCreature->getId() == CreatureID::MEDUSA )
			stackAnimation[stack->unitId()]->pos.w = 250;

		coords = owner.siegeController->getTurretCreaturePosition(stack->initialPosition);
	}
	else
	{
		stackAnimation[stack->unitId()] = AnimationControls::getAnimation(stack->unitType());
		stackAnimation[stack->unitId()]->onAnimationReset += std::bind(&onAnimationFinished, stack, stackAnimation[stack->unitId()]);
		stackAnimation[stack->unitId()]->pos.h = stackAnimation[stack->unitId()]->getHeight();
		stackAnimation[stack->unitId()]->pos.w = stackAnimation[stack->unitId()]->getWidth();
	}
	stackAnimation[stack->unitId()]->pos.x = coords.x;
	stackAnimation[stack->unitId()]->pos.y = coords.y;
	stackAnimation[stack->unitId()]->setType(ECreatureAnimType::HOLDING);

	if (!instant)
	{
		// immediately make stack transparent, giving correct shifter time to start
		setStackColorFilter(Colors::TRANSPARENCY, 0, stack, nullptr, true);

		owner.addToAnimationStage(EAnimationEvents::HIT, [this, stack]()
		{
			addNewAnim(new ColorTransformAnimation(owner, stack, "summonFadeIn", nullptr));
			if (stack->isClone())
				addNewAnim(new ColorTransformAnimation(owner, stack, "cloning", SpellID(SpellID::CLONE).toSpell() ));
		});
	}
}

void BattleStacksController::setActiveStack(const CStack *stack)
{
	if (activeStack) // update UI
		stackAnimation[activeStack->unitId()]->setBorderColor(AnimationControls::getNoBorder());

	activeStack = stack;

	activeUnitMarkerFrame = 0.f;

	owner.windowObject->blockUI(activeStack == nullptr);

	if (activeStack)
		stackAmountBoxHidden.clear();
}

bool BattleStacksController::stackNeedsAmountBox(const CStack * stack) const
{
	//do not show box for singular war machines, stacked war machines with box shown are supported as extension feature
	if(stack->hasBonusOfType(BonusType::SIEGE_WEAPON) && stack->getCount() == 1)
		return false;

	if(!stack->alive())
		return false;

	//hide box when target is going to die anyway - do not display "0 creatures"
	if(stack->getCount() == 0)
		return false;

	// if stack has any ongoing animation - hide the box
	// 脚下血条跟着动画位移走，播动作时不藏
	if (!unitBars && stackAmountBoxHidden.count(stack->unitId()))
		return false;

	return true;
}

std::shared_ptr<IImage> BattleStacksController::getStackAmountBox(const CStack * stack)
{
	std::vector<SpellID> activeSpells = stack->activeSpells();

	if ( activeSpells.empty())
		return amountNormal;

	int effectsPositivness = 0;

	for(const auto & spellID : activeSpells)
	{
		const auto * spell = spellID.toEntity(LIBRARY);
		if(spell->isPositive())
			effectsPositivness++;
		else if(spell->isNegative())
			effectsPositivness--;
	}

	if (effectsPositivness > 0)
		return amountPositive;

	if (effectsPositivness < 0)
		return amountNegative;

	return amountEffNeutral;
}

void BattleStacksController::showUnitBars(Canvas & canvas, const CStack * stack)
{
	const auto & cfg = BattleTheme::config()["theme"]["unitBars"];
	const auto number = [&cfg](const std::string & key, int fallback)
	{
		return cfg[key].isNull() ? fallback : static_cast<int>(cfg[key].Integer());
	};

	// 锚在脚下：所占格（双格兵取两格之间）的中心往下 offsetY；走动、飞行时跟着动画位移（同出手光环）
	// 2.5D 场景里牌子只跟着挪、不缩放，字始终清楚
	const auto * scene = owner.fieldController->getScene();
	const Point center = scene ? scene->badgeAnchor(unitGroundCenter(stack)) : unitGroundCenter(stack);

	const int width = stack->doubleWide() ? number("doubleWidth", 64) : number("width", 42);
	const int badgeHeight = number("badgeHeight", 12);
	const Rect group(center.x - width / 2, center.y + number("offsetY", -6), width, badgeHeight);

	const bool body = stack->unitSlot() == SlotID::COMMANDER_SLOT_PLACEHOLDER && !stack->isClone();
	const auto * hero = body ? stack->getMyHero() : nullptr;

	if(unitBarsStacked)
	{
		showUnitBarsStacked(canvas, stack, center);
		return;
	}

	// 左端小牌：英雄肉身画英雄标记；普通兵写人数，边色按身上法术的好坏（同原版数量框的四种底）
	int badgeWidth = 0;
	if(body && heroEmblem)
	{
		badgeWidth = heroEmblem->width();
		canvas.draw(heroEmblem, Point(group.x, group.y + (badgeHeight - heroEmblem->height()) / 2));
	}
	else
	{
		const auto box = getDisplayedStackAmountBox(stack);
		std::string rimKey = "badgeDefault";
		if(box == amountPositive)
			rimKey = "badgePositive";
		else if(box == amountNegative)
			rimKey = "badgeNegative";
		else if(box == amountEffNeutral)
			rimKey = "badgeNeutral";

		const std::string text = body ? "" : TextOperations::formatMetric(getDisplayedStackAmount(stack), 4);
		const auto font = ENGINE->renderHandler().loadFont(EFonts::FONT_TINY);
		badgeWidth = std::max(badgeHeight, static_cast<int>(font->getStringWidth(text)) + 2 * number("badgePadding", 3));
		const Rect badge(group.x, group.y, badgeWidth, badgeHeight);
		canvas.drawColorBlended(badge, BattleTheme::color("badgeFill", ColorRGBA(24, 30, 28, 235)));
		canvas.drawBorder(badge, BattleTheme::color(rimKey, ColorRGBA(176, 170, 160)));
		if(!text.empty())
			canvas.drawText(badge.center() + Point(0, number("badgeTextY", 0)), EFonts::FONT_TINY, BattleTheme::color("badgeText", Colors::WHITE), ETextAlignment::CENTER, text);
	}

	// 右边的条：都从左往右填。气血按开战时的人数算满格（死一个少一截），我方、敌方两种颜色；英雄肉身再加一条灵力
	auto mySide = owner.getBattle()->battleGetMySide();
	if(mySide != BattleSide::ATTACKER && mySide != BattleSide::DEFENDER)
		mySide = BattleSide::ATTACKER;
	const bool ally = stack->unitSide() == mySide;

	const int32_t count = getDisplayedStackAmount(stack);
	const int64_t health = std::max<int64_t>(0, getDisplayedStackHealth(stack));
	const int64_t healthMax = std::max<int64_t>(1, static_cast<int64_t>(stack->getMaxHealth()) * std::max(count, stack->unitBaseAmount()));
	const bool showMana = hero && hero->manaLimit() > 0;

	const int barX = group.x + badgeWidth + number("gap", 2);
	const int barW = std::max(4, group.right() - barX);
	const int hpHeight = showMana ? number("hpHeight", 4) : number("hpHeightSolo", 5);
	const int mpHeight = number("mpHeight", 3);
	const int barGap = number("barGap", 1);
	const int barsHeight = showMana ? hpHeight + barGap + mpHeight : hpHeight;
	const int barY = group.y + (badgeHeight - barsHeight) / 2;

	const auto drawBar = [&canvas](const Rect & bar, int64_t value, int64_t maximum, const ColorRGBA & fill)
	{
		// 先画一圈深色底当描边，再画已损和剩余；剩余部分顶上一像素提亮
		canvas.drawColorBlended(Rect(bar.x - 1, bar.y - 1, bar.w + 2, bar.h + 2), BattleTheme::color("barBack", ColorRGBA(16, 18, 17, 220)));
		canvas.drawColorBlended(bar, BattleTheme::color("barMissing", ColorRGBA(52, 48, 44, 230)));
		const int filled = static_cast<int>(bar.w * std::clamp<int64_t>(value, 0, maximum) / std::max<int64_t>(1, maximum));
		if(filled <= 0)
			return;
		canvas.drawColorBlended(Rect(bar.x, bar.y, filled, bar.h), fill);
		if(bar.h >= 3)
		{
			const auto lighten = [](uint8_t c) { return static_cast<uint8_t>(c + (255 - c) * 2 / 5); };
			canvas.drawColorBlended(Rect(bar.x, bar.y, filled, 1), ColorRGBA(lighten(fill.r), lighten(fill.g), lighten(fill.b), fill.a));
		}
	};

	drawBar(Rect(barX, barY, barW, hpHeight), health, healthMax,
		BattleTheme::color(ally ? "barAlly" : "barEnemy", ally ? ColorRGBA(86, 196, 120) : ColorRGBA(214, 72, 56)));
	if(showMana)
		drawBar(Rect(barX, barY + hpHeight + barGap, barW, mpHeight), hero->mana, hero->manaLimit(), BattleTheme::color("barMana", ColorRGBA(92, 194, 214)));
}

void BattleStacksController::showUnitBarsStacked(Canvas & canvas, const CStack * stack, const Point & center)
{
	const auto & cfg = BattleTheme::config()["theme"]["unitBars"];
	const auto number = [&cfg](const std::string & key, int fallback)
	{
		return cfg[key].isNull() ? fallback : static_cast<int>(cfg[key].Integer());
	};

	const Point capSize = unitCap ? unitCap->dimensions() : Point(number("width", 38), number("badgeHeight", 13));
	const Point capAt(center.x - capSize.x / 2, center.y + number("offsetY", -6));
	const bool body = stack->unitSlot() == SlotID::COMMANDER_SLOT_PLACEHOLDER && !stack->isClone();
	const auto * hero = body ? stack->getMyHero() : nullptr;

	// 墨刷小牌：英雄肉身画英雄标记；普通兵写人数，字色按身上法术的好坏（好青绿、坏朱红、两样都有泥金）
	if(body && heroEmblem)
		canvas.draw(heroEmblem, Point(center.x - heroEmblem->width() / 2, capAt.y + (capSize.y - heroEmblem->height()) / 2));
	else
	{
		const auto box = getDisplayedStackAmountBox(stack);
		std::string textKey = "badgeText";
		if(box == amountPositive)
			textKey = "badgeTextPositive";
		else if(box == amountNegative)
			textKey = "badgeTextNegative";
		else if(box == amountEffNeutral)
			textKey = "badgeTextNeutral";
		if(unitCap)
			canvas.draw(unitCap, capAt);
		const std::string text = TextOperations::formatMetric(getDisplayedStackAmount(stack), 4);
		canvas.drawText(capAt + capSize / 2 + Point(0, number("badgeTextY", 0)), EFonts::FONT_TINY,
			BattleTheme::color(textKey, BattleTheme::color("badgeText", Colors::WHITE)), ETextAlignment::CENTER, text);
	}

	// 牌下细条：气血（敌我两色），英雄肉身再加一条灵力
	auto mySide = owner.getBattle()->battleGetMySide();
	if(mySide != BattleSide::ATTACKER && mySide != BattleSide::DEFENDER)
		mySide = BattleSide::ATTACKER;
	const bool ally = stack->unitSide() == mySide;
	const int32_t count = getDisplayedStackAmount(stack);
	const int64_t health = std::max<int64_t>(0, getDisplayedStackHealth(stack));
	const int64_t healthMax = std::max<int64_t>(1, static_cast<int64_t>(stack->getMaxHealth()) * std::max(count, stack->unitBaseAmount()));
	const bool showMana = hero && hero->manaLimit() > 0;

	const int barW = stack->doubleWide() ? number("doubleBarWidth", 44) : number("barWidth", 33);
	const int barH = number("hpHeightSolo", 3);
	const int barX = center.x - barW / 2;
	int barY = capAt.y + capSize.y + number("gap", 1);
	const auto drawBar = [&canvas, barX, barW, barH](int y, int64_t value, int64_t maximum, const ColorRGBA & fill)
	{
		canvas.drawColorBlended(Rect(barX, y, barW, barH), BattleTheme::color("barBack", ColorRGBA(0, 0, 0, 140)));
		const int filled = static_cast<int>(barW * std::clamp<int64_t>(value, 0, maximum) / std::max<int64_t>(1, maximum));
		if(filled > 0)
			canvas.drawColorBlended(Rect(barX, y, filled, barH), fill);
	};
	drawBar(barY, health, healthMax, BattleTheme::color(ally ? "barAlly" : "barEnemy", ally ? ColorRGBA(111, 194, 166) : ColorRGBA(224, 122, 106)));
	if(showMana)
	{
		barY += barH + number("barGap", 1);
		drawBar(barY, hero->mana, hero->manaLimit(), BattleTheme::color("barMana", ColorRGBA(156, 198, 227)));
	}
}

void BattleStacksController::showStackAmountBox(Canvas & canvas, const CStack * stack)
{
	if(unitBars)
	{
		showUnitBars(canvas, stack);
		return;
	}

	if(stack->unitSlot() == SlotID::COMMANDER_SLOT_PLACEHOLDER && !stack->isClone())
	{
		// 肉身使用常驻名牌和生命条，普通军队仍显示人数框。
		const auto center = owner.fieldController->onGround(owner.fieldController->hexPositionLocal(stack->getPosition()).center());
		// 修仙宗门玩法的肉身名牌写英雄名（同流派英雄共用一个肉身兵种）；旧战斗模拟器仍写兵种名（宗门与境界）
		const auto * bodyHero = stack->getMyHero();
		const auto name = bodyHero && CultivationLogic::rules(*bodyHero->cb)->enabled ? GAME->translator().translate(bodyHero->getNameTextID()) : stack->unitType()->getNameSingularTranslated();
		const auto font = ENGINE->renderHandler().loadFont(EFonts::FONT_TINY);
		const int lineHeight = font->getLineHeight();
		const int nameHeight = std::max(17, lineHeight + 4);
		const int healthHeight = std::max(14, lineHeight + 2);
		const int width = std::max(100, static_cast<int>(font->getStringWidth(name)) + 30);
		const Rect plate(center.x - width / 2, center.y + 9, width, nameHeight + healthHeight + 4);
		const ColorRGBA background = jadeTheme ? ColorRGBA(32, 37, 36) : (stack->unitSide() == BattleSide::ATTACKER ? ColorRGBA(69, 20, 20) : ColorRGBA(20, 35, 69));
		const ColorRGBA accent = jadeTheme ? (stack->unitSide() == BattleSide::ATTACKER ? ColorRGBA(100, 132, 119) : ColorRGBA(164, 67, 54)) : Colors::METALLIC_GOLD;
		canvas.drawColor(plate, background);
		canvas.drawBorder(plate, accent, jadeTheme ? 1 : 2);
		canvas.drawText(Point(center.x + 7, plate.y + nameHeight / 2), EFonts::FONT_TINY, jadeTheme ? ColorRGBA(243, 240, 231) : Colors::BRIGHT_YELLOW, ETextAlignment::CENTER, name);

		// 金冠与阵营底色在缩放后仍能区分英雄、普通兵和幻象。
		const Point crown(plate.x + 5, plate.y + 5);
		const std::array<Point, 6> points = {crown + Point(0, 0), crown + Point(3, 3), crown + Point(6, -2), crown + Point(9, 3), crown + Point(12, 0), crown + Point(10, 7)};
		for(size_t i = 1; i < points.size(); ++i)
			canvas.drawLine(points[i - 1], points[i], accent, accent);
		canvas.drawLine(crown + Point(0, 0), crown + Point(2, 7), accent, accent);
		canvas.drawLine(crown + Point(2, 7), crown + Point(10, 7), accent, accent);

		const auto health = std::max<int64_t>(0, getDisplayedStackHealth(stack));
		const auto maximum = std::max<int64_t>(1, stack->getMaxHealth() * getDisplayedStackAmount(stack));
		canvas.drawColor(Rect(plate.x + 3, plate.y + nameHeight, plate.w - 6, healthHeight), Colors::BLACK);
		canvas.drawColor(Rect(plate.x + 3, plate.y + nameHeight, (plate.w - 6) * std::min(health, maximum) / maximum, healthHeight), jadeTheme ? ColorRGBA(44, 85, 68) : ColorRGBA(35, 130, 55));
		canvas.drawText(Point(center.x, plate.y + nameHeight + healthHeight / 2), EFonts::FONT_TINY, Colors::WHITE, ETextAlignment::CENTER, std::to_string(health) + "/" + std::to_string(maximum));
		return;
	}

	auto amountBG = getDisplayedStackAmountBox(stack);

	bool doubleWide = stack->doubleWide();
	bool turnedRight = facingRight(stack);
	bool attacker = stack->unitSide() == BattleSide::ATTACKER;

	BattleHex stackPos = stack->getPosition();

	// double-wide unit turned around - use opposite hex for stack label
	if (doubleWide && turnedRight != attacker)
		stackPos = stack->occupiedHex();

	BattleHex frontPos = turnedRight ?
		stackPos.cloneInDirection(BattleHex::RIGHT) :
		stackPos.cloneInDirection(BattleHex::LEFT);

	bool moveInside = !owner.fieldController->stackCountOutsideHex(frontPos);

	Point boxPosition;

	if (moveInside)
	{
		boxPosition = owner.fieldController->onGround(owner.fieldController->hexPositionLocal(stackPos).center()) + Point(-15, 1);
	}
	else
	{
		if (turnedRight)
			boxPosition = owner.fieldController->onGround(owner.fieldController->hexPositionLocal(frontPos).center()) + Point (-22, 1);
		else
			boxPosition = owner.fieldController->onGround(owner.fieldController->hexPositionLocal(frontPos).center()) + Point(-8, -14);
	}

	Point textPosition = Point(amountBG->dimensions().x/2 + boxPosition.x, boxPosition.y + amountBG->dimensions().y/2);

	int32_t displayedCount = getDisplayedStackAmount(stack);

	if(settings["battle"]["showHealthBar"].Bool())
	{
		double healthMaxType = stack->unitType()->getMaxHealth();
		double healthMaxStack = stack->getMaxHealth();
		double healthMaxRatio = std::min(healthMaxStack / healthMaxType, 1.0);
		double healthRemaining = std::max(getDisplayedStackHealth(stack) - (displayedCount - 1) * healthMaxStack, .0) * healthMaxRatio;
		Rect r(boxPosition.x, boxPosition.y - 3, amountBG->width(), 4);
		// 主题键 "healthMissing"（已损）、"healthFill"（剩余）、"healthBorder"（描边）
		canvas.drawColor(r, BattleTheme::color("healthMissing", Colors::RED));
		canvas.drawColor(Rect(r.x, r.y, (r.w / healthMaxStack) * healthRemaining, r.h), BattleTheme::color("healthFill", Colors::GREEN));
		canvas.drawBorder(r, BattleTheme::color("healthBorder", Colors::YELLOW));
	}
	canvas.draw(amountBG, boxPosition);
	canvas.drawText(textPosition, EFonts::FONT_TINY, BattleTheme::color("amountText", Colors::WHITE), ETextAlignment::CENTER, TextOperations::formatMetric(displayedCount, 4));
}

void BattleStacksController::showShadows(Canvas & canvas)
{
	const auto * scene = owner.fieldController->getScene();
	if(!scene)
		return;

	for(const auto * stack : owner.getBattle()->battleGetAllStacks(false))
	{
		const auto found = stackAnimation.find(stack->unitId());
		if(found == stackAnimation.end() || stack->isGhost() || found->second->isDeadOrDying())
			continue;

		CanvasImageTransformGuard cast(canvas, scene->shadow(static_cast<float>(found->second->pos.y + unitFootY)));
		found->second->nextFrame(canvas, Colors::TRANSPARENCY, 255, facingRight(stack));
	}
}

void BattleStacksController::showContactShadows(BattleScene & scene)
{
	for(const auto * stack : owner.getBattle()->battleGetAllStacks(false))
	{
		const auto found = stackAnimation.find(stack->unitId());
		if(found == stackAnimation.end() || stack->isGhost() || found->second->isDeadOrDying())
			continue;
		scene.paintContact(unitGroundCenter(stack), stack->doubleWide() ? 84 : 46);
	}
}

Point BattleStacksController::unitGroundCenter(const CStack * stack) const
{
	// 服务端地格尚未更新时，加上动画位移才跟得上角色移动
	Point center = owner.fieldController->hexPositionLocal(stack->getPosition()).center();
	if(stack->doubleWide())
		center = (center + owner.fieldController->hexPositionLocal(stack->occupiedHex()).center()) / 2;
	return center + stackAnimation.at(stack->unitId())->pos.topLeft() - getStackPositionAtHex(stack->getPosition(), stack);
}

void BattleStacksController::showStack(Canvas & canvas, const CStack * stack)
{
	// 2.5D 场景：单位是立在脚下那一行的牌子
	std::optional<CanvasImageTransformGuard> upright;
	if(const auto * scene = owner.fieldController->getScene())
		upright.emplace(canvas, scene->billboard(static_cast<float>(stackAnimation[stack->unitId()]->pos.y + unitFootY)));

	ColorRGBA effectColor = Colors::TRANSPARENCY;
	uint8_t transparency = 255;
	for(const auto & filter : stackFilterEffects)
	{
		if (filter.target == stack)
		{
			effectColor = filter.effectColor;
			transparency = static_cast<int>(filter.transparency) * transparency / 255;
		}
	}

	stackAnimation[stack->unitId()]->nextFrame(canvas, effectColor, transparency, facingRight(stack)); // do actual blit
}

void BattleStacksController::tick(uint32_t msPassed)
{
	if(activeUnitMarker && activeUnitMarker->size(0))
		activeUnitMarkerFrame = std::fmod(activeUnitMarkerFrame + msPassed * 0.015f, static_cast<float>(activeUnitMarker->size(0)));
	updateHoveredStacks();
	updateBattleAnimations(msPassed);
}

void BattleStacksController::initializeBattleAnimations()
{
	auto copiedVector = currentAnimations;
	for (auto & elem : copiedVector)
		if (elem && !elem->isInitialized())
			elem->tryInitialize();
}

void BattleStacksController::tickFrameBattleAnimations(uint32_t msPassed)
{
	for (auto stack : owner.getBattle()->battleGetAllStacks(true))
	{
		if (stackAnimation.find(stack->unitId()) == stackAnimation.end()) //e.g. for summoned but not yet handled stacks
			continue;

		stackAnimation[stack->unitId()]->incrementFrame(msPassed / 1000.f);
	}

	// operate on copy - to prevent potential iterator invalidation due to push_back's
	// FIXME? : remove remaining calls to addNewAnim from BattleAnimation::nextFrame (only Catapult explosion at the time of writing)

	auto copiedVector = currentAnimations;
	for (auto & elem : copiedVector)
		if (elem && elem->isInitialized())
			elem->tick(msPassed);
}

void BattleStacksController::updateBattleAnimations(uint32_t msPassed)
{
	bool hadAnimations = !currentAnimations.empty();
	initializeBattleAnimations();
	tickFrameBattleAnimations(msPassed);
	vstd::erase(currentAnimations, nullptr);

	if (currentAnimations.empty())
		owner.executeStagedAnimations();

	if (hadAnimations && currentAnimations.empty())
		owner.onAnimationsFinished();

	initializeBattleAnimations();
}

void BattleStacksController::addNewAnim(BattleAnimation *anim)
{
	if (currentAnimations.empty())
		stackAmountBoxHidden.clear();

	owner.onAnimationsStarted();
	currentAnimations.push_back(anim);

	auto stackAnimation = dynamic_cast<BattleStackAnimation*>(anim);
	if(stackAnimation)
		stackAmountBoxHidden.insert(stackAnimation->stack->unitId());
}

void BattleStacksController::stackRemoved(uint32_t stackID)
{
	if (getActiveStack() && getActiveStack()->unitId() == stackID)
		setActiveStack(nullptr);

	// guard so a repeated removal call-in won't restart the fade-out
	if (!fadingStacks.insert(stackID).second)
		return;

	auto startFade = [this, stackID]()
	{
		const CStack * stack = owner.getBattle()->battleGetStackByID(stackID, false);
		if (stack && stackAnimation.count(stackID))
			addNewAnim(new ColorTransformAnimation(owner, stack, "summonFadeOut", nullptr));
	};

	// while a spell/attack sequence is mid-flight, fade the unit together with its hit effects instead of before them
	if (owner.hasQueuedStage(EAnimationEvents::HIT))
		owner.addToAnimationStage(EAnimationEvents::HIT, startFade);
	else
		startFade();
}

void BattleStacksController::lockStackAmountBox(const CStack * stack)
{
	displayedStackSnapshot.try_emplace(stack->unitId(), DisplayedStackSnapshot{stack->getCount(), stack->getAvailableHealth(), getStackAmountBox(stack)});
}

void BattleStacksController::unlockStackAmountBox(uint32_t stackID)
{
	displayedStackSnapshot.erase(stackID);
}

int32_t BattleStacksController::getDisplayedStackAmount(const CStack * stack) const
{
	auto it = displayedStackSnapshot.find(stack->unitId());
	if(it != displayedStackSnapshot.end())
		return it->second.count;
	return stack->getCount();
}

int64_t BattleStacksController::getDisplayedStackHealth(const CStack * stack) const
{
	auto it = displayedStackSnapshot.find(stack->unitId());
	if(it != displayedStackSnapshot.end())
		return it->second.availableHealth;
	return stack->getAvailableHealth();
}

std::shared_ptr<IImage> BattleStacksController::getDisplayedStackAmountBox(const CStack * stack)
{
	auto it = displayedStackSnapshot.find(stack->unitId());
	if(it != displayedStackSnapshot.end())
		return it->second.amountBox;
	return getStackAmountBox(stack);
}

void BattleStacksController::stacksAreAttacked(std::vector<StackAttackedInfo> attackedInfos)
{
	const bool hitPlayedSynchronously = currentAnimations.empty() && !owner.hasQueuedStage(EAnimationEvents::BEFORE_HIT);
	if(!hitPlayedSynchronously)
		for(const auto & attackedInfo : attackedInfos)
			if(!attackedInfo.killed)
				lockStackAmountBox(attackedInfo.defender);

	owner.addToAnimationStage(EAnimationEvents::HIT, [this](){
		// remove any potentially erased petrification effect
		removeExpiredColorFilters();
	});

	for(auto & attackedInfo : attackedInfos)
	{
		if (!attackedInfo.attacker)
			continue;

		// In H3, attacked stack will not reverse on ranged attack
		if (attackedInfo.indirectAttack)
			continue;

		// Another type of indirect attack - dragon breath
		if (!owner.getBattle()->isMeleeAttackPossible(attackedInfo.attacker, attackedInfo.defender))
			continue;

		// 挨打的一方要不要转身（2026-12-07 修订）：原版照 H3 规则，攻方站在左上、左、左下三格都算“身后”就转身，
		// 隔格的招式形状目标也一律当身后。我们的立绘比原版宽，攻方从斜后方半格扑来时爪牙、兵刃其实伸到了守方身前，
		// 守方再转身就成了背对来招格挡（用户 12-07 实机看到）。改按最近一对格子的屏幕方位：
		// 攻方在身后、且横向比竖向离得远才转身（同一行正后方；隔一行时横向差一格半及以上）；斜后方半格、正上正下都保持原朝向。
		const HexGap gap = closestHexGap(attackedInfo.defender, attackedInfo.attacker);
		const int behind = facingRight(attackedInfo.defender) ? -gap.offset.x : gap.offset.x;
		bool needsReverse = gap.distance != std::numeric_limits<int>::max() && behind > std::abs(gap.offset.y);

		// FIXME: this check is better, however not usable since stacksAreAttacked is called after net pack is applied - petrification is already removed
		// if (needsReverse && !attackedInfo.defender->isFrozen())
		if (needsReverse &&
		   stackAnimation[attackedInfo.defender->unitId()]->getType() != ECreatureAnimType::FROZEN &&
		   !attackedInfo.defender->hasBonusOfType(BonusType::VULNERABLE_FROM_BACK))
		{
			owner.addToAnimationStage(EAnimationEvents::MOVEMENT, [this, attackedInfo]()
			{
				addNewAnim(new ReverseAnimation(owner, attackedInfo.defender, attackedInfo.defender->getPosition()));
			});
		}
	}

	for(auto & attackedInfo : attackedInfos)
	{
		bool useDeathAnim   = attackedInfo.killed;
		bool useDefenceAnim = attackedInfo.defender->defending && !attackedInfo.indirectAttack && !attackedInfo.killed;

		EAnimationEvents usedEvent = useDefenceAnim ? EAnimationEvents::ATTACK : EAnimationEvents::HIT;

		owner.addToAnimationStage(usedEvent, [this, attackedInfo, useDeathAnim, useDefenceAnim]()
		{
			unlockStackAmountBox(attackedInfo.defender->unitId());

			if (useDeathAnim)
				addNewAnim(new DeathAnimation(owner, attackedInfo.defender, attackedInfo.indirectAttack));
			else if(useDefenceAnim)
				addNewAnim(new DefenceAnimation(owner, attackedInfo.defender));
			else
				addNewAnim(new HittedAnimation(owner, attackedInfo.defender));

			if (attackedInfo.spellEffect != SpellID::NONE)
			{
				auto spell = attackedInfo.spellEffect.toSpell();
				if (!spell->getCastSound().empty())
					ENGINE->sound().playSound(spell->getCastSound());


				owner.displaySpellEffect(spell, attackedInfo.defender->getPosition());
			}
		});
	}

	for (auto & attackedInfo : attackedInfos)
	{
		if (attackedInfo.killed && attackedInfo.defender->summoned)
		{
			owner.addToAnimationStage(EAnimationEvents::AFTER_HIT, [this, attackedInfo](){
				stackRemoved(attackedInfo.defender->unitId());
			});
		}
	}
	// While a spell cast is queued/playing, let it drive and batch the hit stage (endAction does the final
	// sync) so per-unit damage packs (e.g. chain lightning) play together instead of one-by-one. In that case
	// the displayed count is held by the snapshot above until each hit plays, so deferring is purely about
	// animation ordering and no longer affects when the number visually drops.
	if(hitPlayedSynchronously)
	{
		owner.executeStagedAnimations();
		owner.waitForAnimations();
	}
}

void BattleStacksController::stackTeleported(const CStack *stack, const BattleHexArray & destHex, int distance)
{
	assert(destHex.size() > 0);
	//owner.checkForAnimations(); // NOTE: at this point spellcast animations were added, but not executed

	owner.addToAnimationStage(EAnimationEvents::HIT, [this, stack](){
		addNewAnim( new ColorTransformAnimation(owner, stack, "teleportFadeOut", nullptr) );
	});

	owner.addToAnimationStage(EAnimationEvents::AFTER_HIT, [this, stack, destHex](){
		stackAnimation[stack->unitId()]->pos.moveTo(getStackPositionAtHex(destHex.back(), stack));
		addNewAnim( new ColorTransformAnimation(owner, stack, "teleportFadeIn", nullptr) );
	});

	// animations will be executed by spell
}

void BattleStacksController::stackReturned(const CStack * stack, const BattleHex & origin)
{
	owner.checkForAnimations();
	// 出发前站着时就是本方默认朝向（每次行动结束都会转回去），先定朝向再算位置：位置随朝向偏移
	stackFacingRight[stack->unitId()] = stack->unitSide() == BattleSide::ATTACKER;
	stackAnimation[stack->unitId()]->pos.moveTo(getStackPositionAtHex(origin, stack));
}

void BattleStacksController::stackMoved(const CStack *stack, const BattleHexArray & destHex, int distance)
{
	assert(destHex.size() > 0);
	owner.checkForAnimations();

	if(shouldRotate(stack, stack->getPosition(), destHex[0]))
	{
		owner.addToAnimationStage(EAnimationEvents::ROTATE, [&]()
		{
			addNewAnim(new ReverseAnimation(owner, stack, stack->getPosition()));
		});
	}

	owner.addToAnimationStage(EAnimationEvents::MOVE_START, [&]()
	{
		addNewAnim(new MovementStartAnimation(owner, stack));
	});

	if (!stack->hasBonus(Selector::typeSubtype(BonusType::FLYING, BonusCustomSubtype::movementTeleporting)))
	{
		owner.addToAnimationStage(EAnimationEvents::MOVEMENT, [&]()
		{
			addNewAnim(new MovementAnimation(owner, stack, destHex, distance));
		});
	}

	owner.addToAnimationStage(EAnimationEvents::MOVE_END, [&]()
	{
		addNewAnim(new MovementEndAnimation(owner, stack, destHex.back()));
	});

	owner.executeStagedAnimations();
	owner.waitForAnimations();
}

bool BattleStacksController::shouldAttackFacingRight(const CStack * attacker, const CStack * defender)
{
	bool mustReverse = owner.getBattle()->isToReverse(attacker, defender);

	if (attacker->unitSide() == BattleSide::ATTACKER)
		return !mustReverse;
	else
		return mustReverse;
}

void BattleStacksController::stackAttacking( const StackAttackInfo & info )
{
	owner.checkForAnimations();

	auto attacker    = info.attacker;
	auto defender    = info.defender;
	auto tile        = info.tile;
	auto spellEffect = info.spellEffect;
	bool needsReverse = false;

	const bool longWeaponMelee = attacker->hasBonusOfType(BonusType::LONG_WEAPON) && !owner.getBattle()->isMeleeAttackPossible(attacker, defender);

	if (info.indirectAttack || longWeaponMelee)
	{
		needsReverse = shouldRotate(attacker, attacker->position, info.tile);
	}
	else if (defender && closestHexGap(attacker, defender).distance > 1)
	{
		// 招式形状（直线、扇形）打到隔格的目标（2026-12-07）：原版 isToReverse 只认相邻格，隔格一律当“身后”，
		// 出手的一方会背对目标出招。这里按左右位置朝向目标，目标在正上正下就保持原朝向
		const int dx = closestHexGap(attacker, defender).offset.x;
		needsReverse = (dx < 0 && facingRight(attacker)) || (dx > 0 && !facingRight(attacker));
	}
	else
	{
		needsReverse = shouldAttackFacingRight(attacker, defender) != facingRight(attacker);
	}

	if (needsReverse)
	{
		owner.addToAnimationStage(EAnimationEvents::MOVEMENT, [this, attacker]()
		{
			addNewAnim(new ReverseAnimation(owner, attacker, attacker->getPosition()));
		});
	}

	if(info.lucky)
	{
		owner.addToAnimationStage(EAnimationEvents::BEFORE_HIT, [this, attacker, info]() {
			owner.appendBattleLog(info.attacker->generalMessage(-45));
			owner.effectsController->displayEffect(EBattleEffect::GOOD_LUCK, AudioPath::builtin("GOODLUCK"), attacker->getPosition());
		});
	}

	if(info.unlucky)
	{
		owner.addToAnimationStage(EAnimationEvents::BEFORE_HIT, [this, attacker, info]() {
			owner.appendBattleLog(info.attacker->generalMessage(-44));
			owner.effectsController->displayEffect(EBattleEffect::BAD_LUCK, AudioPath::builtin("BADLUCK"), attacker->getPosition());
		});
	}

	if(info.deathBlow)
	{
		if (defender)
		{
			owner.addToAnimationStage(EAnimationEvents::BEFORE_HIT, [this, defender, info]() {
				owner.appendBattleLog(info.attacker->generalMessage(365));
				owner.effectsController->displayEffect(EBattleEffect::DEATH_BLOW, AudioPath::builtin("DEATHBLO"), defender->getPosition());
			});
		}

		for(auto elem : info.secondaryDefender)
		{
			owner.addToAnimationStage(EAnimationEvents::BEFORE_HIT, [this, elem]() {
				owner.effectsController->displayEffect(EBattleEffect::DEATH_BLOW, elem->getPosition());
			});
		}
	}

	owner.addToAnimationStage(EAnimationEvents::ATTACK, [this, attacker, tile, defender, info]()
	{
		if (info.indirectAttack)
		{
			addNewAnim(new ShootingAnimation(owner, attacker, tile, defender));
		}
		else
		{
			addNewAnim(new MeleeAttackAnimation(owner, attacker, tile, defender, info.playCustomAnimation));
		}
	});

	if (info.spellEffect != SpellID::NONE)
	{
		owner.addToAnimationStage(EAnimationEvents::HIT, [this, spellEffect, tile]()
		{
			owner.displaySpellHit(spellEffect.toSpell(), tile);
		});
	}

	//return, animation playback will be handled by stacksAreAttacked
}

bool BattleStacksController::shouldRotate(const CStack * stack, const BattleHex & oldPos, const BattleHex & nextHex) const
{
	Point begPosition = getStackPositionAtHex(oldPos,stack);
	Point endPosition = getStackPositionAtHex(nextHex, stack);

	if((begPosition.x > endPosition.x) && facingRight(stack))
		return true;
	else if((begPosition.x < endPosition.x) && !facingRight(stack))
		return true;

	return false;
}

void BattleStacksController::endAction(const BattleAction & action)
{
	owner.checkForAnimations();

	//check if we should reverse stacks
	TStacks stacks = owner.getBattle()->battleGetStacks(CPlayerBattleCallback::MINE_AND_ENEMY);

	for (const CStack *s : stacks)
	{
		bool shouldFaceRight  = s && s->unitSide() == BattleSide::ATTACKER;

		if (s && facingRight(s) != shouldFaceRight && s->alive() && stackAnimation[s->unitId()]->isIdle())
		{
			addNewAnim(new ReverseAnimation(owner, s, s->getPosition()));
		}
	}
	owner.executeStagedAnimations();
	owner.waitForAnimations();

	stackAmountBoxHidden.clear();
	displayedStackSnapshot.clear();
	actingStack = nullptr;

	owner.windowObject->blockUI(activeStack == nullptr);
	removeExpiredColorFilters();
}

void BattleStacksController::startAction(const BattleAction & action)
{
	actingStack = action.isUnitAction() ? owner.getBattle()->battleGetStackByID(action.stackNumber) : (activeStack ? activeStack : stackToActivate);
	// if timer run out and we did not act in time - deactivate current stack
	setActiveStack(nullptr);
	removeExpiredColorFilters();
}

void BattleStacksController::stackActivated(const CStack *stack)
{
	stackToActivate = stack;
	owner.waitForAnimations();
	logAnim->debug("Activating next stack");
	owner.activateStack();
}

void BattleStacksController::deactivateStack()
{
	if (!activeStack) {
		return;
	}
	stackToActivate = activeStack;
	setActiveStack(nullptr);
}

void BattleStacksController::activateStack()
{
	if ( !currentAnimations.empty())
		return;

	if ( !stackToActivate)
		return;

	owner.trySetActivePlayer(stackToActivate->unitOwner());

	setActiveStack(stackToActivate);
	stackToActivate = nullptr;

	const CStack * s = getActiveStack();
	if(!s)
		return;
}

const CStack* BattleStacksController::getActiveStack() const
{
	return activeStack;
}

bool BattleStacksController::facingRight(const CStack * stack) const
{
	return stackFacingRight.at(stack->unitId());
}

Point BattleStacksController::getStackPositionAtHex(const BattleHex & hexNum, const CStack * stack) const
{
	Point ret(-500, -500); //returned value
	if(stack && stack->initialPosition < 0) //creatures in turrets
		return owner.siegeController->getTurretCreaturePosition(stack->initialPosition);

	static const Point basePos(-189, -139); // position of creature in topleft corner
	static const int imageShiftX = 29; // X offset to base pos for facing right stacks, negative for facing left

	ret.x = basePos.x + 22 * ( (hexNum.getY() + 1)%2 ) + 44 * hexNum.getX();
	ret.y = basePos.y + 42 * hexNum.getY();

	if (stack)
	{
		if(facingRight(stack))
			ret.x += imageShiftX;
		else
			ret.x -= imageShiftX;

		//shifting position for double - hex creatures
		if(stack->doubleWide())
		{
			if(stack->unitSide() == BattleSide::ATTACKER)
			{
				if(facingRight(stack))
					ret.x -= 44;
			}
			else
			{
				if(!facingRight(stack))
					ret.x += 44;
			}
		}
	}
	//returning
	return ret;
}

void BattleStacksController::setStackColorFilter(const ColorRGBA & effectColor, uint8_t transparency, const CStack * target, const CSpell * source, bool persistent)
{
	for (auto & filter : stackFilterEffects)
	{
		if (filter.target == target && filter.source == source)
		{
			filter.effectColor = effectColor;
			filter.transparency	= transparency;
			filter.persistent = persistent;
			return;
		}
	}
	stackFilterEffects.push_back({ target, source, effectColor, transparency, persistent });
}

void BattleStacksController::removeExpiredColorFilters()
{
	vstd::erase_if(stackFilterEffects, [&](const BattleStackFilterEffect & filter)
	{
		if (!filter.persistent)
		{
			if (filter.source && !filter.target->hasBonus(Selector::source(BonusSource::SPELL_EFFECT, BonusSourceID(filter.source->id))))
				return true;
			if (filter.effectColor == Colors::TRANSPARENCY && filter.transparency == 255)
				return true;
		}
		return false;
	});
}

void BattleStacksController::updateHoveredStacks()
{
	auto newStacks = selectHoveredStacks();

	// info panel follows the stack directly under the cursor; the highlight set may hold extra
	// stacks from a multi-hex attack preview, which must not suppress it
	const CStack * newInfoStack = newStacks.empty() ? nullptr : newStacks.front();
	const CStack * oldInfoStack = mouseHoveredStacks.empty() ? nullptr : mouseHoveredStacks.front();
	if(newInfoStack != oldInfoStack)
		owner.windowObject->updateStackInfoWindow(newInfoStack);

	for(const auto * stack : mouseHoveredStacks)
	{
		if (vstd::contains(newStacks, stack))
			continue;

		stackAnimation[stack->unitId()]->setBorderColor(AnimationControls::getNoBorder());
	}

	for(const auto * stack : newStacks)
	{
		if (vstd::contains(mouseHoveredStacks, stack))
			continue;

		stackAnimation[stack->unitId()]->setBorderColor(AnimationControls::getBlueBorder());
		if (stackAnimation[stack->unitId()]->framesInGroup(ECreatureAnimType::MOUSEON) > 0 && stack->alive() && !stack->isFrozen())
			stackAnimation[stack->unitId()]->playOnce(ECreatureAnimType::MOUSEON);
	}

	if(mouseHoveredStacks != newStacks)
		ENGINE->windows().totalRedraw(); //fix for frozen stack info window and blue border in action bar

	mouseHoveredStacks = newStacks;
}

std::vector<const CStack *> BattleStacksController::selectHoveredStacks()
{
	// only allow during our turn - do not try to highlight creatures while they are in the middle of actions
	if (!activeStack)
		return {};

	if(owner.hasAnimations())
		return {};

	auto hoveredQueueUnitId = owner.windowObject->getQueueHoveredUnitId();
	if(hoveredQueueUnitId.has_value())
	{
		return { owner.getBattle()->battleGetStackByID(hoveredQueueUnitId.value(), true) };
	}

	auto hoveredHex = owner.fieldController->getHoveredHex();

	if (!hoveredHex.isValid())
		return {};

	const spells::Caster *caster = nullptr;
	const CSpell *spell = nullptr;

	spells::Mode mode = owner.actionsController->getCurrentCastMode();
	spell = owner.actionsController->getCurrentSpell(hoveredHex);
	caster = owner.actionsController->getCurrentSpellcaster();

	//casting spell or in explicit spellcasting mode that also handles SPELL_LIKE_ATTACK
	if(caster && spell && (owner.actionsController->currentActionSpellcasting(hoveredHex) || owner.actionsController->creatureSpellcastingModeActive()))
	{
		spells::Target target;
		target.emplace_back(hoveredHex);

		spells::BattleCast event(owner.getBattle().get(), caster, mode, spell);
		auto mechanics = spell->battleMechanics(&event);
		return mechanics->getAffectedStacks(target);
	}

	std::vector<const CStack *> stacks;
	auto target = owner.getBattle()->battleGetStackByPos(hoveredHex, true);
	if(!target)
		return {};
	stacks.push_back(target);

	// affected units by multi-hex attacks
	if(owner.getBattle()->battleCanAttackHex(activeStack, hoveredHex) && owner.getBattle()->battleCanAttackUnit(activeStack, target))
	{
		const bool allowLongWeapon = owner.actionsController->currentActionUsesLongWeapon(hoveredHex);
		BattleHex fromHex = owner.getBattle()->fromWhichHexAttack(activeStack, hoveredHex, owner.fieldController->selectAttackDirection(hoveredHex), allowLongWeapon);
		auto stackHexes = owner.getBattle()->battleGetAttackedHexes(activeStack, hoveredHex, fromHex);
		for(auto & stackHex : stackHexes)
		{
			const CStack * const stack = owner.getBattle()->battleGetStackByPos(stackHex, true);
			if(stack)
				stacks.push_back(stack);
		}
	}
	return stacks;
}

const std::vector<uint32_t> BattleStacksController::getHoveredStacksUnitIds() const
{
	auto result = std::vector<uint32_t>();
	for(const auto * stack : mouseHoveredStacks)
	{
		result.push_back(stack->unitId());
	}

	return result;
}
