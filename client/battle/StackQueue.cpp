/*
 * StackQueue.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "StackQueue.h"
#include "BattleDesk.h"
#include "BattleTheme.h"

#include "BattleActionsController.h"
#include "BattleFieldController.h"
#include "BattleInterface.h"
#include "BattleSiegeController.h"
#include "BattleStacksController.h"

#include "../GameEngine.h"
#include "../gui/WindowHandler.h"
#include "render/Canvas.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../windows/CCreatureWindow.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/CStack.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/texts/TextOperations.h"

StackQueue::StackQueue(bool Embedded, BattleInterface & owner)
	: owner(owner)
	, embedded(Embedded)
{
	OBJECT_CONSTRUCTION;
	jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();

	uint32_t queueSize = QUEUE_SIZE_BIG;

	if(embedded)
	{
		int32_t queueSmallOutsideYOffset = 65;
		bool queueSmallOutside = settings["battle"]["queueSmallOutside"].Bool() && (pos.y - queueSmallOutsideYOffset) >= 0;
		queueSize = std::clamp(static_cast<int>(settings["battle"]["queueSmallSlots"].Float()), 1, queueSmallOutside ? ENGINE->screenDimensions().x / 41 : 19);

		pos.w = queueSize * 41;
		pos.h = 49;
		pos.x += parent->pos.w/2 - pos.w/2;
		pos.y += queueSmallOutside ? -queueSmallOutsideYOffset : 10;
	}
	else
	{
		pos.w = 800;
		pos.h = jadeTheme ? 60 : 85;
		pos.x += 0;
		pos.y -= pos.h;

		background = std::make_shared<CFilledTexture>(BattleTheme::image("panelTexture", jadeTheme ? "cultivation/ui/jade/texture" : "DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	}

	stackBoxes.resize(queueSize);
	for (int i = 0; i < stackBoxes.size(); i++)
	{
		stackBoxes[i] = std::make_shared<StackBox>(this);
		stackBoxes[i]->moveBy(Point(1 + (embedded ? 41 : 80) * i, 0));
	}
}

StackQueue::StackQueue(BattleInterface & owner, const JsonNode & queue, int leftLimit)
	: owner(owner)
	, desk(true)
	, deskStyle(queue)
	, leftLimit(leftLimit)
	, embedded(true)
{
	OBJECT_CONSTRUCTION;

	const Point card = BattleDeskJson::point(queue["card"]);
	const Point active = BattleDeskJson::point(queue["cardActive"]);
	const Point plaque = BattleDeskJson::point(queue["round"]);
	const int gap = queue["gap"].Integer();
	const int width = ENGINE->screenDimensions().x - 8 - leftLimit;

	// 最多插三块轮次牌（当前轮 + 后面两轮），其余位置全给头像卡
	static constexpr int plaqueCount = 3;
	const int forCards = width - active.x - gap - plaqueCount * (plaque.x + gap);
	const int queueSize = std::clamp(1 + forCards / (card.x + gap), 1, 19);

	pos = Rect(leftLimit, queue["y"].Integer(), width, active.y);

	for(int i = 0; i < plaqueCount; i++)
	{
		auto picture = std::make_shared<CPicture>(ImagePath::fromJson(queue["roundImage"]), Point(0, 0));
		auto label = std::make_shared<CLabel>(0, 0, FONT_SMALL, ETextAlignment::CENTER, BattleDeskJson::color(queue["colors"]["round"], ColorRGBA(240, 224, 178)));
		picture->disable();
		label->disable();
		roundPlaques.push_back(picture);
		roundLabels.push_back(label);
	}

	stackBoxes.resize(queueSize);
	for(int i = 0; i < queueSize; i++)
		stackBoxes[i] = std::make_shared<StackBox>(this, i == 0);
}

void StackQueue::updateDesk()
{
	std::vector<battle::Units> queueData;
	owner.getBattle()->battleGetTurnOrder(queueData, stackBoxes.size(), 0);

	const Point card = BattleDeskJson::point(deskStyle["card"]);
	const Point active = BattleDeskJson::point(deskStyle["cardActive"]);
	const Point plaque = BattleDeskJson::point(deskStyle["round"]);
	const int gap = deskStyle["gap"].Integer();

	// 先按相对位置排一遍（轮次牌、卡片），再整体挪到居中位置
	struct Item
	{
		CIntObject * object;
		Point at;
	};
	std::vector<Item> items;
	size_t plaqueIndex = 0;
	int x = 0;
	const auto addPlaque = [&](uint32_t roundNumber) -> bool
	{
		if(plaqueIndex >= roundPlaques.size())
			return false;
		roundLabels[plaqueIndex]->setText(boost::str(boost::format(LIBRARY->generaltexth->translate("cultivation.battleDesk.queueRound")) % roundNumber));
		items.push_back({roundPlaques[plaqueIndex].get(), Point(x, (active.y - plaque.y) / 2)});
		items.push_back({roundLabels[plaqueIndex].get(), Point(x + plaque.x / 2, active.y / 2)});
		roundPlaques[plaqueIndex]->enable();
		roundLabels[plaqueIndex]->enable();
		plaqueIndex++;
		x += plaque.x + gap;
		return true;
	};

	// 开头一块是当前这一轮（布阵阶段还没开轮，不插）
	if(owner.round > 0)
		addPlaque(owner.round);

	size_t boxIndex = 0;
	bool full = false;
	for(size_t turn = 0; turn < queueData.size() && !full; turn++)
	{
		for(size_t unitIndex = 0; unitIndex < queueData[turn].size() && boxIndex < stackBoxes.size(); unitIndex++)
		{
			if(turn > 0 && unitIndex == 0 && !addPlaque(owner.round + turn))
			{
				full = true;
				break;
			}
			auto & box = stackBoxes[boxIndex];
			box->setUnit(queueData[turn][unitIndex], turn);
			box->enable();
			const Point size = boxIndex == 0 ? active : card;
			items.push_back({box.get(), Point(x, (active.y - size.y) / 2)});
			x += size.x + gap;
			boxIndex++;
		}
	}

	for(; boxIndex < stackBoxes.size(); boxIndex++)
	{
		stackBoxes[boxIndex]->setUnit(nullptr);
		stackBoxes[boxIndex]->disable();
	}
	for(; plaqueIndex < roundPlaques.size(); plaqueIndex++)
	{
		roundPlaques[plaqueIndex]->disable();
		roundLabels[plaqueIndex]->disable();
	}

	// 整排按屏幕中线居中，左边不压卷轴、右边留 8
	const int total = std::max(0, x - gap);
	const int screenWidth = ENGINE->screenDimensions().x;
	const int left = std::max(leftLimit, std::min(screenWidth / 2 - total / 2, screenWidth - 8 - total));
	pos = Rect(left, pos.y, total, active.y);
	for(const auto & item : items)
		item.object->moveTo(pos.topLeft() + item.at);
}

void StackQueue::show(Canvas & to)
{
	// the battlefield erases its own area every frame, so only a queue above it must repaint
	if(embedded && owner.fieldController && pos.intersectionTest(owner.fieldController->pos))
		showAll(to);
	CIntObject::show(to);
}

void StackQueue::update()
{
	if(desk)
	{
		updateDesk();
		return;
	}

	std::vector<battle::Units> queueData;

	owner.getBattle()->battleGetTurnOrder(queueData, stackBoxes.size(), 0);

	size_t boxIndex = 0;
	ui32 tmpTurn = -1;

	for(size_t turn = 0; turn < queueData.size() && boxIndex < stackBoxes.size(); turn++)
	{
		for(size_t unitIndex = 0; unitIndex < queueData[turn].size() && boxIndex < stackBoxes.size(); boxIndex++, unitIndex++)
		{
			ui32 currentTurn = owner.round + turn;
			stackBoxes[boxIndex]->setUnit(queueData[turn][unitIndex], turn, tmpTurn != currentTurn && owner.round != 0 && (!embedded || tmpTurn != -1) ? (std::optional<ui32>)currentTurn : std::nullopt);
			tmpTurn = currentTurn;
		}
	}

	for(; boxIndex < stackBoxes.size(); boxIndex++)
		stackBoxes[boxIndex]->setUnit(nullptr);

	redraw();
}

int32_t StackQueue::getSiegeShooterIconID() const
{
	return owner.siegeController->getSiegedTown()->getFactionID().getNum();
}

std::optional<uint32_t> StackQueue::getHoveredUnitIdIfAny() const
{
	for(const auto & stackBox : stackBoxes)
	{
		if(stackBox->isHovered())
		{
			return stackBox->getBoundUnitID();
		}
	}

	return std::nullopt;
}

StackQueue::StackBox::StackBox(StackQueue * owner, bool large)
	: CIntObject(LCLICK | SHOW_POPUP | HOVER)
	, owner(owner)
{
	OBJECT_CONSTRUCTION;

	if(owner->desk)
	{
		// 整案样式：卡片图里已画好米色头像底、泥金框（当前出手朱砂框）和石青数量牌，头像、数量由这里叠上去
		const auto & style = owner->deskStyle;
		background = std::make_shared<CPicture>(ImagePath::fromJson(large ? style["cardActiveImage"] : style["cardImage"]), Point(0, 0));
		pos.w = background->pos.w;
		pos.h = background->pos.h;
		tabHeight = large ? 14 : 13;
		const int iconSize = pos.w - 6;
		icon = std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), 0, Rect(3, 3, iconSize, iconSize));
		amount = std::make_shared<CLabel>(pos.w / 2, pos.h - tabHeight / 2, FONT_SMALL, ETextAlignment::CENTER, BattleDeskJson::color(style["colors"]["amount"], ColorRGBA(243, 236, 214)));
		return;
	}
	background = std::make_shared<CPicture>(ImagePath::builtin(owner->jadeTheme ? (owner->embedded ? "cultivation/ui/jade/queue-small" : "cultivation/ui/jade/queue") : (owner->embedded ? "StackQueueSmall" : "StackQueueLarge")));

	pos.w = background->pos.w;
	pos.h = background->pos.h;

	if(owner->embedded)
	{
		icon = std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), 0, 0, 5, 2);
		amount = std::make_shared<CLabel>(pos.w/2, pos.h - 7, FONT_SMALL, ETextAlignment::CENTER, owner->jadeTheme ? ColorRGBA(243, 240, 231) : Colors::WHITE);
		roundRect = std::make_shared<TransparentFilledRectangle>(Rect(0, 0, 2, 48), ColorRGBA(0, 0, 0, 255), ColorRGBA(0, 255, 0, 255));
	}
	else
	{
		icon = std::make_shared<CAnimImage>(AnimationPath::builtin("TWCRPORT"), 0, 0, 9, 1);
		if(owner->jadeTheme)
		{
			icon->setScale(Point(40, 42));
			icon->moveBy(Point(11, 3));
		}
		amount = std::make_shared<CLabel>(pos.w/2, pos.h - 8, owner->jadeTheme ? FONT_SMALL : FONT_MEDIUM, ETextAlignment::CENTER, owner->jadeTheme ? ColorRGBA(243, 240, 231) : Colors::WHITE);
		roundRect = std::make_shared<TransparentFilledRectangle>(Rect(0, 0, 15, 18), ColorRGBA(0, 0, 0, 255), ColorRGBA(241, 216, 120, 255));
		round = std::make_shared<CLabel>(6, 9, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE);

		Point iconPos(pos.w - 16, pos.h - 16);

		defendIcon = std::make_shared<CPicture>(ImagePath::builtin("battle/QueueDefend"), iconPos);
		waitIcon = std::make_shared<CPicture>(ImagePath::builtin("battle/QueueWait"), iconPos);

		defendIcon->setEnabled(false);
		waitIcon->setEnabled(false);
	}
	roundRect->disable();
}

void StackQueue::StackBox::setUnit(const battle::Unit * unit, size_t turn, std::optional<ui32> currentTurn)
{
	if(owner->desk)
	{
		boundUnitID = unit ? std::optional<uint32_t>(unit->unitId()) : std::nullopt;
		icon->visible = unit != nullptr;
		if(unit)
		{
			icon->setFrame(unit->creatureIconIndex(), 0);
			if(unit->isTurret())
				icon->setFrame(owner->getSiegeShooterIconID(), 1);
			amount->setText(TextOperations::formatMetric(unit->getCount(), 4));
		}
		else
			amount->setText("");
		return;
	}

	if(unit)
	{
		boundUnitID = unit->unitId();
		background->setPlayerColor(unit->unitOwner());
		icon->visible = true;

		// temporary code for mod compatibility:
		// first, set icon that should definitely exist (arrow tower icon in base vcmi mod)
		// second, try to switch to icon that should be provided by mod
		// if mod is not up to date and does have arrow tower icon yet - second setFrame call will fail and retain previously set image
		// for 1.2 release & later next line should be moved into 'else' block
		icon->setFrame(unit->creatureIconIndex(), 0);
		if(unit->isTurret())
			icon->setFrame(owner->getSiegeShooterIconID(), 1);

		roundRect->setEnabled(currentTurn.has_value());
		if(!owner->embedded)
			round->setEnabled(currentTurn.has_value());

		amount->setText(TextOperations::formatMetric(unit->getCount(), 4));
		if(currentTurn && !owner->embedded)
		{
			std::string tmp = std::to_string(*currentTurn);
			const auto & font = ENGINE->renderHandler().loadFont(FONT_SMALL);
			int len = font->getStringWidth(tmp);
			roundRect->pos.w = len + 6;
			round->pos = Rect(roundRect->pos.center().x, roundRect->pos.center().y, 0, 0);
			round->setText(tmp);
		}

		if(!owner->embedded)
		{
			bool defended = unit->defended(turn) || (turn > 0 && unit->defended(turn - 1));
			bool waited = unit->waited(turn) && !defended;

			defendIcon->setEnabled(defended);
			waitIcon->setEnabled(waited);
		}
	}
	else
	{
		boundUnitID = std::nullopt;
		background->setPlayerColor(PlayerColor::NEUTRAL);
		icon->visible = false;
		icon->setFrame(0);
		amount->setText("");
		if(!owner->embedded)
		{
			defendIcon->setEnabled(false);
			waitIcon->setEnabled(false);
		}
	}
}

std::optional<uint32_t> StackQueue::StackBox::getBoundUnitID() const
{
	return boundUnitID;
}

bool StackQueue::StackBox::isBoundUnitHighlighted() const
{
	const auto * active = owner->owner.stacksController->getActiveStack();
	if(owner->jadeTheme && active && owner->stackBoxes.front().get() == this && boundUnitID == active->unitId())
		return true;
	auto unitIdsToHighlight = owner->owner.stacksController->getHoveredStacksUnitIds();
	return vstd::contains(unitIdsToHighlight, getBoundUnitID());
}

void StackQueue::StackBox::showAll(Canvas & to)
{
	CIntObject::showAll(to);

	if(owner->desk)
	{
		// 数量牌上沿一道细线标阵营；悬停（或战场上悬停到这一队）时描一圈泥金
		if(boundUnitID)
		{
			const auto * unit = owner->owner.getBattle()->battleGetUnitByID(*boundUnitID);
			if(unit)
			{
				const auto & colors = owner->deskStyle["colors"];
				const auto side = unit->unitSide() == BattleSide::ATTACKER ? BattleDeskJson::color(colors["attacker"], ColorRGBA(100, 160, 140)) : BattleDeskJson::color(colors["defender"], ColorRGBA(196, 84, 64));
				to.drawColor(Rect(pos.x + 3, pos.y + pos.h - tabHeight - 3, pos.w - 6, 2), side);
			}
			if(vstd::contains(owner->owner.stacksController->getHoveredStacksUnitIds(), *boundUnitID))
				to.drawBorder(pos, ColorRGBA(236, 204, 132), 2);
		}
		return;
	}

	if(owner->jadeTheme && boundUnitID)
	{
		const auto * unit = owner->owner.getBattle()->battleGetUnitByID(*boundUnitID);
		if(unit)
			to.drawColor(Rect(pos.x + 5, pos.y + pos.h - 17, pos.w - 10, 2), unit->unitSide() == BattleSide::ATTACKER ? ColorRGBA(100, 132, 119) : ColorRGBA(164, 67, 54));
	}

	if(isBoundUnitHighlighted())
		to.drawBorder(background->pos, BattleTheme::color("queueActive", owner->jadeTheme ? ColorRGBA(164, 67, 54) : Colors::CYAN), 2);
}

void StackQueue::StackBox::show(Canvas & to)
{
	CIntObject::show(to);

	if(isBoundUnitHighlighted())
		to.drawBorder(background->pos, BattleTheme::color("queueActive", owner->jadeTheme ? ColorRGBA(164, 67, 54) : Colors::CYAN), 2);
}

BattleHex StackQueue::StackBox::getBoundUnitHex() const
{
	if(!boundUnitID.has_value())
		return BattleHex::INVALID;

	const auto * unit = owner->owner.getBattle()->battleGetUnitByID(*boundUnitID);
	if(!unit || !unit->alive())
		return BattleHex::INVALID;

	return unit->getPosition();
}

void StackQueue::StackBox::clickPressed(const Point & cursorPosition)
{
	// clicking a stack in the queue is equivalent to clicking it on the battlefield
	BattleHex hex = getBoundUnitHex();

	if(hex.isValid())
		owner->owner.actionsController->onHexLeftClicked(hex);
}

void StackQueue::StackBox::showPopupWindow(const Point & cursorPosition)
{
	// right-clicking a stack in the queue is equivalent to right-clicking it on the battlefield
	BattleHex hex = getBoundUnitHex();

	if(hex.isValid())
		owner->owner.actionsController->onHexRightClicked(hex);
}
