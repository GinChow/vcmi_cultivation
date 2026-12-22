/*
 * BattleActionMenu.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleActionMenu.h"

#include "BattleActionsController.h"
#include "BattleFieldController.h"
#include "BattleInterface.h"
#include "BattleStacksController.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/CursorHandler.h"
#include "../gui/WindowHandler.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/Colors.h"
#include "render/EFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"

#include "../../lib/CStack.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/texts/CGeneralTextHandler.h"

namespace
{
	/// 键图的帧序（同 jade_kit.button_frames）
	constexpr size_t FRAME_NORMAL = 0;
	constexpr size_t FRAME_PRESSED = 1;
	constexpr size_t FRAME_DISABLED = 2;
	constexpr size_t FRAME_HOVER = 3;

	std::string translated(const std::string & key)
	{
		return LIBRARY->generaltexth->translate(key);
	}
}

BattleActionMenu::BattleActionMenu(BattleInterface & owner, const JsonNode & config, Callbacks callbacks)
	: owner(owner)
	, callbacks(std::move(callbacks))
{
	if(config["key"].isVector() && config["key"].Vector().size() >= 2)
		keySize = Point(config["key"][0].Integer(), config["key"][1].Integer());
	if(config["wideKey"].isVector() && config["wideKey"].Vector().size() >= 2)
		wideKeySize = Point(config["wideKey"][0].Integer(), config["wideKey"][1].Integer());
	if(!config["gap"].isNull())
		gap = config["gap"].Integer();
	if(!config["offset"].isNull())
		offset = config["offset"].Integer();
	if(!config["lift"].isNull())
		lift = config["lift"].Integer();

	const auto makeEntry = [&](EEntry id, const std::string & name, std::function<void()> action, EGroup group = EGroup::ACTIONS, bool caption = false)
	{
		Entry entry;
		entry.id = id;
		entry.group = group;
		entry.caption = caption;
		entry.label = translated("vcmi.battle.menu." + name);
		entry.help = translated("vcmi.battle.menu." + name + ".help");
		entry.action = std::move(action);
		const JsonNode & image = config["images"][name];
		if(image.isString())
			entry.image = ENGINE->renderHandler().loadAnimation(AnimationPath::fromJson(image), EImageBlitMode::COLORKEY);
		entries.push_back(std::move(entry));
	};

	// 行动键的名目和次序：actionMenu.entries，没写就是攻 / 法 / 守 / 待
	std::vector<std::string> names;
	for(const auto & name : config["entries"].Vector())
		names.push_back(name.String());
	if(names.empty())
		names = {"attack", "cast", "defend", "wait"};
	waitEndsTurn = !vstd::contains(names, "defend");
	for(const auto & name : names)
	{
		if(name == "attack")
			makeEntry(EEntry::ATTACK, name, this->callbacks.attack);
		else if(name == "cast")
			makeEntry(EEntry::CAST, name, this->callbacks.cast);
		else if(name == "defend")
			makeEntry(EEntry::DEFEND, name, [this]() { defendPressed(); });
		else if(name == "item")
			makeEntry(EEntry::ITEM, name, nullptr);
		else if(name == "wait")
			makeEntry(EEntry::WAIT, name, [this]() { waitPressed(); });
		else
			logGlobal->warn("battle actionMenu: unknown entry '%s'", name);
	}
	makeEntry(EEntry::TACTIC_NEXT, "tacticNext", this->callbacks.tacticNext, EGroup::TACTICS);
	makeEntry(EEntry::TACTIC_END, "tacticEnd", this->callbacks.tacticEnd, EGroup::TACTICS);
	makeEntry(EEntry::CONFIRM_NOTE, "confirmNote", nullptr, EGroup::CONFIRM_DEFEND, true);
	makeEntry(EEntry::CONFIRM_DEFEND, "confirmDefend", [this]()
	{
		confirmingUnit.reset();
		if(this->callbacks.defend)
			this->callbacks.defend();
	}, EGroup::CONFIRM_DEFEND);
	makeEntry(EEntry::CONFIRM_BACK, "confirmBack", [this]() { confirmingUnit.reset(); }, EGroup::CONFIRM_DEFEND);

	pos = Rect();
	addUsedEvents(LCLICK | HOVER | MOVE | TIME);
}

bool BattleActionMenu::shouldShow(const CStack * stack) const
{
	if(!stack || !LIBRARY->engineSettings()->getBoolean(EGameSettings::COMBAT_SPLIT_MOVE_AND_ACTION))
		return false;
	if(owner.openingPlaying() || owner.curInt->isAutoFightOn)
		return false;
	if(owner.isInTacticsMode())
		return true;

	const auto & actions = owner.actionsController;
	return !actions->heroSpellcastingModeActive() && !actions->creatureSpellcastingModeActive() && !actions->attackModeActive();
}

bool BattleActionMenu::couldStillMove(const CStack * stack)
{
	return stack && !stack->walkedThisTurn && stack->canMove() && stack->getMovementRange(0) > 0;
}

bool BattleActionMenu::canWait(const CStack * stack)
{
	return stack && !stack->waitedThisTurn && !stack->walkedThisTurn;
}

void BattleActionMenu::waitPressed()
{
	const CStack * stack = owner.stacksController->getActiveStack();
	if(waitEndsTurn && stack && !canWait(stack))
	{
		if(callbacks.defend)
			callbacks.defend();
		return;
	}
	if(callbacks.wait)
		callbacks.wait();
}

BattleActionMenu::EGroup BattleActionMenu::currentGroup(const CStack * stack) const
{
	if(owner.isInTacticsMode())
		return EGroup::TACTICS;
	if(confirmingUnit && stack && stack->unitId() == *confirmingUnit)
		return EGroup::CONFIRM_DEFEND;
	return EGroup::ACTIONS;
}

void BattleActionMenu::defendPressed()
{
	const CStack * stack = owner.stacksController->getActiveStack();
	if(couldStillMove(stack))
	{
		confirmingUnit = stack->unitId();
		return;
	}
	if(callbacks.defend)
		callbacks.defend();
}

bool BattleActionMenu::cancelConfirm()
{
	if(!confirmingUnit)
		return false;
	confirmingUnit.reset();
	setHovered(-1);
	refresh();
	return true;
}

void BattleActionMenu::layout(const CStack * stack)
{
	const auto & field = owner.fieldController;

	// 单位占的格子（双格单位两格合起来）
	Rect unitArea = field->hexPositionAbsolute(stack->getPosition());
	if(stack->doubleWide())
		unitArea = unitArea.include(field->hexPositionAbsolute(stack->occupiedHex()));

	// 只排当前这一组：平时四枚单字行动键；布阵、确认防御用宽键
	const EGroup group = currentGroup(stack);
	const Point key = group == EGroup::ACTIONS ? keySize : wideKeySize;
	int count = 0;
	for(auto & entry : entries)
	{
		entry.shown = entry.group == group;
		if(entry.shown)
			++count;
	}
	const Point size(key.x, count * key.y + std::max(0, count - 1) * gap);

	// 菜单只能落在每帧重画的范围里（GPU 合成时画在战场层上，洞外会被屏幕层盖住）
	const Rect bounds = field->erasedEachFrame().intersect(Rect(Point(0, 0), ENGINE->screenDimensions()));

	// 默认放在单位身后（攻方面朝右，菜单在左；守方反之），身后放不下就放身前
	const bool behindIsLeft = stack->unitSide() == BattleSide::ATTACKER;
	const int leftX = unitArea.x - offset - size.x;
	const int rightX = unitArea.right() + offset;
	int x = behindIsLeft ? leftX : rightX;
	if(x < bounds.x || x + size.x > bounds.right())
		x = behindIsLeft ? rightX : leftX;
	x = std::clamp(x, bounds.x, std::max(bounds.x, bounds.right() - size.x));

	int y = unitArea.center().y - lift - size.y / 2;
	y = std::clamp(y, bounds.y, std::max(bounds.y, bounds.bottom() - size.y));

	pos = Rect(Point(x, y), size);
	int row = 0;
	for(auto & entry : entries)
	{
		entry.area = entry.shown ? Rect(Point(x, y + row * (key.y + gap)), key) : Rect();
		if(entry.shown)
			++row;
	}
}

void BattleActionMenu::refresh()
{
	const CStack * stack = owner.stacksController->getActiveStack();
	const bool show = shouldShow(stack);

	if(!show)
	{
		if(visible)
		{
			visible = false;
			pos = Rect();
			setHovered(-1);
			pressedIndex = -1;
		}
		confirmingUnit.reset();
		return;
	}

	// 确认只对点“防御”的那一次有效：轮到别人、已经走了（点格子改走）就收起
	if(confirmingUnit && (stack->unitId() != *confirmingUnit || !couldStillMove(stack)))
	{
		confirmingUnit.reset();
		setHovered(-1);
	}

	visible = true;
	layout(stack);

	for(auto & entry : entries)
	{
		switch(entry.id)
		{
			case EEntry::ATTACK:
				entry.enabled = stack->isMeleeAttacker() || stack->isShooter();
				break;
			case EEntry::CAST:
				entry.enabled = callbacks.canCast && callbacks.canCast();
				break;
			case EEntry::DEFEND:
				entry.enabled = true;
				break;
			case EEntry::WAIT:
				entry.enabled = waitEndsTurn || canWait(stack);
				break;
			case EEntry::ITEM:
				entry.enabled = false; // 法宝的主动效果还没做
				break;
			case EEntry::TACTIC_NEXT:
			case EEntry::TACTIC_END:
			case EEntry::CONFIRM_NOTE:
			case EEntry::CONFIRM_DEFEND:
			case EEntry::CONFIRM_BACK:
				entry.enabled = true;
				break;
		}
	}
}

void BattleActionMenu::tick(uint32_t msPassed)
{
	refresh();
}

bool BattleActionMenu::covers(const Point & position) const
{
	return visible && pos.isInside(position);
}

int BattleActionMenu::entryAt(const Point & position) const
{
	if(!visible)
		return -1;
	for(size_t i = 0; i < entries.size(); ++i)
		if(entries[i].shown && !entries[i].caption && entries[i].area.isInside(position))
			return static_cast<int>(i);
	return -1;
}

void BattleActionMenu::setHovered(int index)
{
	if(index == hoveredIndex)
		return;
	hoveredIndex = index;

	if(!statusText.empty())
		ENGINE->statusbar()->clearIfMatching(statusText);
	statusText.clear();

	if(index >= 0)
	{
		const auto & entry = entries[index];
		statusText = entry.enabled ? entry.help : entry.label + " - " + translated("vcmi.battle.menu.unavailable");
		// 走过之后“等待”变灰：说明还能改走、Esc 撤回（那一段碰过机关的则已作数）
		const CStack * stack = owner.stacksController->getActiveStack();
		if(entry.id == EEntry::WAIT && !entry.enabled && stack && stack->walkedThisTurn)
			statusText = translated(stack->walkOrigin().isValid() ? "vcmi.battle.menu.walked" : "vcmi.battle.menu.walkCommitted");
		// 待机兼管收尾：不能再等时换成“结束本次行动”的说明，还能改走的顺带说一句
		if(entry.id == EEntry::WAIT && waitEndsTurn && stack && !canWait(stack))
			statusText = translated(stack->walkedThisTurn && stack->walkOrigin().isValid() ? "vcmi.battle.menu.wait.endWalked" : "vcmi.battle.menu.wait.end");
		if(entry.id == EEntry::ITEM && !entry.enabled)
			statusText = entry.help;
		ENGINE->statusbar()->write(statusText);
		ENGINE->cursor().set(Cursor::Combat::POINTER);
	}
}

void BattleActionMenu::mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance)
{
	setHovered(entryAt(cursorPosition));
}

void BattleActionMenu::hover(bool on)
{
	if(!on)
		setHovered(-1);
}

void BattleActionMenu::clickPressed(const Point & cursorPosition)
{
	const int index = entryAt(cursorPosition);
	pressedIndex = (index >= 0 && entries[index].enabled) ? index : -1;
}

void BattleActionMenu::clickReleased(const Point & cursorPosition)
{
	const int index = entryAt(cursorPosition);
	const int pressed = pressedIndex;
	pressedIndex = -1;
	if(index < 0 || index != pressed || !entries[index].enabled || !entries[index].action)
		return;

	setHovered(-1);
	// 动作里可能结束本次行动（菜单随之收起），先拷一份再调
	const auto action = entries[index].action;
	action();
	refresh();
}

void BattleActionMenu::clickCancel(const Point & cursorPosition)
{
	pressedIndex = -1;
}

bool BattleActionMenu::paintsOnLayer() const
{
	return ENGINE->screenHandler().isGpuRenderingEnabled();
}

void BattleActionMenu::paintOnLayer(Canvas & to) const
{
	if(paintsOnLayer())
		paint(to);
}

void BattleActionMenu::show(Canvas & to)
{
	// 战场每帧把自己那块抹掉重画，菜单压在战场上，软件渲染时也要每帧画
	if(!paintsOnLayer())
		paint(to);
}

void BattleActionMenu::showAll(Canvas & to)
{
	if(!paintsOnLayer())
		paint(to);
}

void BattleActionMenu::paint(Canvas & to) const
{
	if(!visible)
		return;

	for(size_t i = 0; i < entries.size(); ++i)
	{
		const auto & entry = entries[i];
		if(!entry.shown)
			continue;
		const bool hovered = static_cast<int>(i) == hoveredIndex;
		const bool pressed = static_cast<int>(i) == pressedIndex && hovered;

		size_t frame = FRAME_NORMAL;
		if(entry.caption)
			frame = FRAME_NORMAL;
		else if(!entry.enabled)
			frame = FRAME_DISABLED;
		else if(pressed)
			frame = FRAME_PRESSED;
		else if(hovered)
			frame = FRAME_HOVER;

		if(entry.image)
		{
			auto image = entry.image->getImage(frame, 0, false);
			if(!image && frame == FRAME_HOVER)
				image = entry.image->getImage(FRAME_NORMAL);
			if(image)
			{
				to.draw(image, entry.area.topLeft());
				continue;
			}
		}

		// 没有键图：题签只写泥金字；键是石青底、泥金边、米色字（禁用时灰）
		if(entry.caption)
		{
			to.drawText(entry.area.center(), EFonts::FONT_SMALL, ColorRGBA(222, 186, 112, 255), ETextAlignment::CENTER, entry.label);
			continue;
		}
		const ColorRGBA face = !entry.enabled ? ColorRGBA(92, 96, 92, 230) : (hovered ? ColorRGBA(46, 112, 106, 240) : ColorRGBA(30, 86, 82, 235));
		const ColorRGBA rim = entry.enabled ? ColorRGBA(196, 160, 86, 255) : ColorRGBA(140, 136, 126, 255);
		const ColorRGBA ink = entry.enabled ? ColorRGBA(242, 232, 206, 255) : ColorRGBA(176, 172, 164, 255);
		const Point shift = pressed ? Point(0, 1) : Point(0, 0);
		to.drawColor(entry.area, face);
		to.drawBorder(entry.area, rim, 1);
		to.drawText(entry.area.center() + shift, EFonts::FONT_SMALL, ink, ETextAlignment::CENTER, entry.label);
	}
}
