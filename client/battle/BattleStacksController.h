/*
 * BattleStacksController.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/Color.h"

class BattleHex;
class BattleHexArray;
class BattleAction;
class CStack;
class CSpell;
class SpellID;
class Point;

struct StackAttackedInfo;
struct StackAttackInfo;

class ColorFilter;
class Canvas;
class BattleInterface;
class BattleAnimation;
class CreatureAnimation;
class BattleAnimation;
class BattleRenderer;
class BattleScene;
class IImage;
class CAnimation;

struct BattleStackFilterEffect
{
	const CStack * target;
	const CSpell * source;
	ColorRGBA effectColor;
	uint8_t transparency;
	bool persistent;
};

/// Class responsible for handling stacks in battle
/// Handles ordering of stacks animation
/// As well as rendering of stacks, their amount boxes
/// And any other effect applied to stacks
class BattleStacksController
{
	BattleInterface & owner;
	bool jadeTheme = false;

	std::shared_ptr<IImage> amountNormal;
	std::shared_ptr<IImage> amountNegative;
	std::shared_ptr<IImage> amountPositive;
	std::shared_ptr<IImage> amountEffNeutral;
	/// 2026-12-05 脚下血条：battleWindow2.json 的 theme.unitBars 有内容时，代替原版数量框和肉身名牌——
	/// 脚下一排左对齐：左端小牌（普通兵写人数，英雄肉身画英雄标记 heroEmblem），右边气血条，英雄再加一条灵力条
	bool unitBars = false;
	/// unitBars.onTop：true 压在所有单位之上画（总看得见，但同一列下两行那个兵的头会顶在条上）；false 按所在行画，前排的人挡住后排的条
	bool unitBarsOnTop = true;
	std::shared_ptr<IImage> heroEmblem;
	/// 2026-12-14 水墨（unitBars.layout = "stacked"，概念图 06）：人数写在墨刷小牌 capImage 正中，细条压在牌下居中
	bool unitBarsStacked = false;
	std::shared_ptr<IImage> unitCap;
	std::shared_ptr<CAnimation> activeUnitMarker;
	float activeUnitMarkerFrame = 0.f;
	const CStack * actingStack = nullptr;

	/// currently displayed animations <anim, initialized>
	std::vector<BattleAnimation *> currentAnimations;

	/// currently active color effects on stacks, in order of their addition (which corresponds to their apply order)
	std::vector<BattleStackFilterEffect> stackFilterEffects;

	/// animations of creatures from fighting armies (order by BattleInfo's stacks' ID)
	std::map<int32_t, std::shared_ptr<CreatureAnimation>> stackAnimation;

	/// <creatureID, if false reverse creature's animation> //TODO: move it to battle callback
	std::map<int, bool> stackFacingRight;

	/// Stacks have amount box hidden due to ongoing animations
	std::set<int> stackAmountBoxHidden;

	/// units already given a removal fade-out, so a second removal call-in doesn't restart it
	std::set<uint32_t> fadingStacks;

	/// values shown for a stack while its hit animation is staged but has not played yet
	struct DisplayedStackSnapshot
	{
		int32_t count;
		int64_t availableHealth;
		std::shared_ptr<IImage> amountBox;
	};
	std::map<uint32_t, DisplayedStackSnapshot> displayedStackSnapshot;

	/// currently active stack; nullptr - no one
	const CStack *activeStack;

	/// stacks or their battle queue images below mouse pointer (multiple stacks possible while spellcasting), used for border animation
	std::vector<const CStack *> mouseHoveredStacks;

	///when animation is playing, we should wait till the end to make the next stack active; nullptr of none
	const CStack *stackToActivate;

	/// for giving IDs for animations
	ui32 animIDhelper;

	bool stackNeedsAmountBox(const CStack * stack) const;
	void showStackAmountBox(Canvas & canvas, const CStack * stack);
	void showUnitBars(Canvas & canvas, const CStack * stack);
	void showUnitBarsStacked(Canvas & canvas, const CStack * stack, const Point & center);
	BattleHex getStackCurrentPosition(const CStack * stack) const;
	/// 单位脚下所占格的中心（平面坐标），走动、飞行时跟着动画位移
	Point unitGroundCenter(const CStack * stack) const;

	void lockStackAmountBox(const CStack * stack);
	void unlockStackAmountBox(uint32_t stackID);
	int32_t getDisplayedStackAmount(const CStack * stack) const;
	int64_t getDisplayedStackHealth(const CStack * stack) const;
	std::shared_ptr<IImage> getDisplayedStackAmountBox(const CStack * stack);

	std::shared_ptr<IImage> getStackAmountBox(const CStack * stack);

	void removeExpiredColorFilters();

	void initializeBattleAnimations();
	void tickFrameBattleAnimations(uint32_t msPassed);

	void updateBattleAnimations(uint32_t msPassed);

	std::vector<const CStack *> selectHoveredStacks();
	/// 2026-12-19 人数牌按行画时要提到最上层的兵：指到的兵（脚下那格或出手顺序头像），本方回合再加攻击 / 法术会波及的兵
	std::vector<const CStack *> amountLiftedStacks();

	bool shouldAttackFacingRight(const CStack * attacker, const CStack * defender);

public:
	/// 当前行动者脚下的光圈动画，每帧都读好；模组没有就是空
	static std::shared_ptr<CAnimation> loadActiveUnitMarker();
	BattleStacksController(BattleInterface & owner);

	bool shouldRotate(const CStack * stack, const BattleHex & oldPos, const BattleHex & nextHex) const;
	bool facingRight(const CStack * stack) const;

	void stackReset(const CStack * stack);
	void stackAdded(const CStack * stack, bool instant); //new stack appeared on battlefield
	void stackRemoved(uint32_t stackID); //stack disappeared from batlefiled
	void stackActivated(const CStack *stack); //active stack has been changed
	void stackMoved(const CStack *stack, const BattleHexArray & destHex, int distance); //stack with id number moved to destHex
	void stackTeleported(const CStack *stack, const BattleHexArray & destHex, int distance); //stack with id number moved to destHex
	/// 修仙两步回合撤回移动：单位立刻回到出发格、朝向回到本方默认（不播动画）
	void stackReturned(const CStack * stack, const BattleHex & origin);
	void stacksAreAttacked(std::vector<StackAttackedInfo> attackedInfos); //called when a certain amount of stacks has been attacked
	void stackAttacking(const StackAttackInfo & info); //called when stack with id ID is attacking something on hex dest

	void startAction(const BattleAction & action);
	void endAction(const BattleAction & action);

	void deactivateStack(); //copy activeStack to stackToActivate, then set activeStack to nullptr to temporary disable current stack

	void activateStack(); //copy stackToActivate to activeStack to enable controls of the stack

	void setActiveStack(const CStack *stack);

	void showAliveStack(Canvas & canvas, const CStack * stack);
	void showStack(Canvas & canvas, const CStack * stack);

	void updateHoveredStacks();

	void collectRenderableObjects(BattleRenderer & renderer);

	/// 单位画布里脚底所在的行（450×400 的画布，兵种出图时脚底都对在这一行）：单位位置加上它就是脚踩在平面第几行
	static constexpr int unitFootY = 254;

	/// 2.5D 场景：活着的单位投在地上的影子（画进场景的影子画布）
	void showShadows(Canvas & canvas);
	/// 2.5D 场景：脚下一团淡墨，人才像踩在地上
	void showContactShadows(BattleScene & scene);

	/// Adds new color filter effect targeting stack
	/// Effect will last as long as stack is affected by specified spell (unless effect is persistent)
	/// If effect from same (target, source) already exists, it will be updated
	void setStackColorFilter(const ColorRGBA & effect, uint8_t transparency, const CStack * target, const CSpell *source, bool persistent);
	void addNewAnim(BattleAnimation *anim); //adds new anim to pendingAnims

	const CStack* getActiveStack() const;
	const std::vector<uint32_t> getHoveredStacksUnitIds() const;

	void tick(uint32_t msPassed);

	/// returns position of animation needed to place stack in specific hex
	Point getStackPositionAtHex(const BattleHex & hexNum, const CStack * creature) const;

	friend class BattleAnimation; // for exposing pendingAnims/creAnims/creDir to animations
};
