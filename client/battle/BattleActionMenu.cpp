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
	if(!config["gap"].isNull())
		gap = config["gap"].Integer();
	if(!config["offset"].isNull())
		offset = config["offset"].Integer();
	if(!config["lift"].isNull())
		lift = config["lift"].Integer();

	const auto makeEntry = [&](EEntry id, const std::string & name, std::function<void()> action)
	{
		Entry entry;
		entry.id = id;
		entry.label = translated("vcmi.battle.menu." + name);
		entry.help = translated("vcmi.battle.menu." + name + ".help");
		entry.action = std::move(action);
		const JsonNode & image = config["images"][name];
		if(image.isString())
			entry.image = ENGINE->renderHandler().loadAnimation(AnimationPath::fromJson(image), EImageBlitMode::COLORKEY);
		entries.push_back(std::move(entry));
	};

	makeEntry(EEntry::ATTACK, "attack", this->callbacks.attack);
	makeEntry(EEntry::CAST, "cast", this->callbacks.cast);
	makeEntry(EEntry::DEFEND, "defend", this->callbacks.defend);
	makeEntry(EEntry::WAIT, "wait", this->callbacks.wait);

	pos = Rect();
	addUsedEvents(LCLICK | HOVER | MOVE | TIME);
}

bool BattleActionMenu::shouldShow(const CStack * stack) const
{
	if(!stack || !LIBRARY->engineSettings()->getBoolean(EGameSettings::COMBAT_SPLIT_MOVE_AND_ACTION))
		return false;
	if(owner.isInTacticsMode() || owner.openingPlaying() || owner.curInt->isAutoFightOn)
		return false;

	const auto & actions = owner.actionsController;
	return !actions->heroSpellcastingModeActive() && !actions->creatureSpellcastingModeActive() && !actions->attackModeActive();
}

void BattleActionMenu::layout(const CStack * stack)
{
	const auto & field = owner.fieldController;

	// 单位占的格子（双格单位两格合起来）
	Rect unitArea = field->hexPositionAbsolute(stack->getPosition());
	if(stack->doubleWide())
		unitArea = unitArea.include(field->hexPositionAbsolute(stack->occupiedHex()));

	const int count = static_cast<int>(entries.size());
	const Point size(keySize.x, count * keySize.y + (count - 1) * gap);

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
	for(int i = 0; i < count; ++i)
		entries[i].area = Rect(Point(x, y + i * (keySize.y + gap)), keySize);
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
		return;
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
				entry.enabled = !stack->waitedThisTurn && !stack->walkedThisTurn;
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
		if(entries[i].area.isInside(position))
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
		const bool hovered = static_cast<int>(i) == hoveredIndex;
		const bool pressed = static_cast<int>(i) == pressedIndex && hovered;

		size_t frame = FRAME_NORMAL;
		if(!entry.enabled)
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

		// 没有键图：石青底、泥金边、米色字（禁用时灰）
		const ColorRGBA face = !entry.enabled ? ColorRGBA(92, 96, 92, 230) : (hovered ? ColorRGBA(46, 112, 106, 240) : ColorRGBA(30, 86, 82, 235));
		const ColorRGBA rim = entry.enabled ? ColorRGBA(196, 160, 86, 255) : ColorRGBA(140, 136, 126, 255);
		const ColorRGBA ink = entry.enabled ? ColorRGBA(242, 232, 206, 255) : ColorRGBA(176, 172, 164, 255);
		const Point shift = pressed ? Point(0, 1) : Point(0, 0);
		to.drawColor(entry.area, face);
		to.drawBorder(entry.area, rim, 1);
		to.drawText(entry.area.center() + shift, EFonts::FONT_SMALL, ink, ETextAlignment::CENTER, entry.label);
	}
}
