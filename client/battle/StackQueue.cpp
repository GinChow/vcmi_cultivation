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
#include "../widgets/WidgetLayout.h"
#include "../adventureMap/InkHud.h"
#include "../widgets/TextControls.h"
#include "../windows/CCreatureWindow.h"
#include "../windows/InfoWindows.h"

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

StackQueue::StackQueue(BattleInterface & owner, const JsonNode & queue, int leftLimit, int deskTop)
	: owner(owner)
	, desk(true)
	, column(queue["layout"].String() == "column")
	, deskStyle(queue)
	, embedded(true)
{
	OBJECT_CONSTRUCTION;

	const Point card = BattleDeskJson::point(queue["card"]);
	const Point active = BattleDeskJson::point(queue["cardActive"]);
	const Point plaque = BattleDeskJson::point(queue["round"]);
	const int gap = queue["gap"].Integer();
	const int top = queue["y"].Integer();
	const int screenWidth = ENGINE->screenDimensions().x;

	// 最多插三块轮次牌（当前轮 + 后面两轮），其余位置全给头像卡；竖排时卡片按没有轮次牌算足，放不下的 updateDesk 不显示
	static constexpr int plaqueCount = 3;
	if(column)
	{
		const int width = std::max({card.x, active.x, plaque.x});
		const int right = queue["right"].isNumber() ? static_cast<int>(queue["right"].Integer()) : 8;
		deskArea = Rect(screenWidth - right - width, top, width, std::max(active.y, deskTop - 6 - top));
		deskCapacity = std::clamp(1 + (deskArea.h - active.y) / (card.y + gap), 1, 19);
	}
	else
	{
		deskArea = Rect(leftLimit, top, screenWidth - 8 - leftLimit, active.y);
		const int forCards = deskArea.w - active.x - gap - plaqueCount * (plaque.x + gap);
		deskCapacity = std::clamp(1 + forCards / (card.x + gap), 1, 19);
	}

	pos = deskArea;

	// 换位滑动的时长（毫秒）：离场的先滑出，其余再补位、新来的同时滑进
	const auto & slide = queue["slide"];
	if(slide["leaveMs"].isNumber())
		leaveMs = std::max<int>(1, slide["leaveMs"].Integer());
	if(slide["moveMs"].isNumber())
		moveMs = std::max<int>(1, slide["moveMs"].Integer());
	addUsedEvents(TIME);
}

Point StackQueue::offscreenOffset(const Point & at, const Point & size) const
{
	// 竖排贴着屏幕右边，往右滑出屏幕；横排在战场顶上，往上滑出屏幕
	if(column)
		return Point(ENGINE->screenDimensions().x + 4 - at.x, 0);
	return Point(0, -(at.y + size.y + 4));
}

void StackQueue::updateDesk()
{
	OBJECT_CONSTRUCTION;

	std::vector<battle::Units> queueData;
	owner.getBattle()->battleGetTurnOrder(queueData, deskCapacity, 0);

	const Point card = BattleDeskJson::point(deskStyle["card"]);
	const Point active = BattleDeskJson::point(deskStyle["cardActive"]);
	const Point plaque = BattleDeskJson::point(deskStyle["round"]);
	const int gap = deskStyle["gap"].Integer();

	// 先按相对位置排一遍（轮次牌、卡片），再整体挪到位：横排沿 x 排、竖着在当前出手卡的高度里居中；竖排沿 y 排、横着在列宽里居中
	struct Planned
	{
		int64_t unitId; ///< 轮次牌为 -1
		uint32_t round;
		const battle::Unit * unit;
		size_t turn;
		bool large;
		Point size;
		Point at; ///< 相对整排左上角
	};
	std::vector<Planned> plan;
	int cursor = 0;
	// 竖排时这一件连同必须跟在它后面的东西（extent 高）要放得下，放不下返回空；横排的卡数在构造时已按屏宽算好
	const auto place = [&](const Point & size, int extent) -> std::optional<Point>
	{
		if(column && cursor + extent > deskArea.h)
			return std::nullopt;
		const Point at = column ? Point((deskArea.w - size.x) / 2, cursor) : Point(cursor, (active.y - size.y) / 2);
		cursor += (column ? size.y : size.x) + gap;
		return at;
	};

	static constexpr size_t plaqueCount = 3;
	size_t plaques = 0;
	size_t cards = 0;
	// 轮次牌后面至少还要放得下一张卡，不然不插
	const auto addPlaque = [&](uint32_t roundNumber) -> bool
	{
		if(plaques >= plaqueCount)
			return false;
		const auto at = place(plaque, plaque.y + gap + (cards == 0 ? active.y : card.y));
		if(!at)
			return false;
		plan.push_back({-1, roundNumber, nullptr, 0, false, plaque, *at});
		plaques++;
		return true;
	};

	// 开头一块是当前这一轮（布阵阶段还没开轮，不插）
	if(owner.round > 0)
		addPlaque(owner.round);

	bool full = false;
	for(size_t turn = 0; turn < queueData.size() && !full; turn++)
	{
		for(size_t unitIndex = 0; unitIndex < queueData[turn].size(); unitIndex++)
		{
			const uint32_t roundNumber = owner.round + static_cast<uint32_t>(turn);
			if(cards >= static_cast<size_t>(deskCapacity) || (turn > 0 && unitIndex == 0 && !addPlaque(roundNumber)))
			{
				full = true;
				break;
			}
			const bool large = cards == 0;
			const Point size = large ? active : card;
			const auto at = place(size, size.y);
			if(!at)
			{
				full = true;
				break;
			}
			const auto * unit = queueData[turn][unitIndex];
			plan.push_back({static_cast<int64_t>(unit->unitId()), roundNumber, unit, turn, large, size, *at});
			cards++;
		}
	}

	// 竖排贴在右边一列的顶上；横排按屏幕中线居中，左边不压卷轴、右边留 8
	const int total = std::max(0, cursor - gap);
	if(column)
		pos = Rect(deskArea.x, deskArea.y, deskArea.w, total);
	else
	{
		const int screenWidth = ENGINE->screenDimensions().x;
		const int left = std::max(deskArea.x, std::min(screenWidth / 2 - total / 2, screenWidth - 8 - total));
		pos = Rect(left, deskArea.y, total, active.y);
	}

	const auto sameKey = [](const DeskItem & item, const Planned & planned)
	{
		return !item.leaving && item.unitId == planned.unitId && item.round == planned.round;
	};

	// 补位要等离场的滑完：还在滑出的剩多久，这次又有新离场的就再等一整拍
	int hold = 0;
	for(const auto & item : deskItems)
		if(item.leaving && item.duration > 0)
			hold = std::max(hold, item.delay + item.duration - item.elapsed);

	// 不再排着的（出手完、阵亡、这一轮过了的轮次牌）开始滑出
	bool newLeaving = false;
	for(auto & item : deskItems)
	{
		if(item.leaving || std::any_of(plan.begin(), plan.end(), [&](const Planned & planned){ return sameKey(item, planned); }))
			continue;
		item.leaving = true;
		item.from = item.shown;
		item.to = item.shown + offscreenOffset(item.shown, Point(item.widget->pos.w, item.widget->pos.h));
		item.delay = 0;
		item.elapsed = 0;
		item.duration = leaveMs;
		item.widget->setInputEnabled(false);
		newLeaving = true;
	}
	if(newLeaving)
		hold = std::max(hold, leaveMs);

	std::vector<DeskItem> next;
	for(const auto & planned : plan)
	{
		const Point target = pos.topLeft() + planned.at;
		const auto found = std::find_if(deskItems.begin(), deskItems.end(), [&](const DeskItem & item){ return sameKey(item, planned); });
		DeskItem item;
		if(found != deskItems.end())
		{
			// 还在队里：数量可能变了；位置或大小卡变了就从现在画着的地方滑过去（正在滑、目标没变的不打断）
			item = *found;
			if(item.box)
				item.box->setUnit(planned.unit, planned.turn);
			if(item.to != target || item.wantLarge != planned.large)
			{
				item.from = item.shown;
				item.to = target;
				item.wantLarge = planned.large;
				item.delay = hold;
				item.elapsed = 0;
				item.duration = moveMs;
			}
		}
		else
		{
			// 新排进来的：第一次排直接到位，之后从屏幕外滑进来
			item.unitId = planned.unitId;
			item.round = planned.round;
			item.wantLarge = planned.large;
			if(planned.unitId < 0)
				item.widget = std::make_shared<RoundPlaque>(deskStyle, planned.round);
			else
			{
				item.box = std::make_shared<StackBox>(this, planned.large);
				item.box->setUnit(planned.unit, planned.turn);
				item.widget = item.box;
			}
			item.to = target;
			item.from = deskPlaced ? target + offscreenOffset(target, planned.size) : target;
			item.shown = item.from;
			item.delay = hold;
			item.elapsed = 0;
			item.duration = deskPlaced ? moveMs : 0;
		}
		if(item.duration == 0)
		{
			item.shown = item.to;
			if(item.box && item.box->isLarge() != item.wantLarge)
				item.box->setLarge(item.wantLarge);
		}
		item.widget->moveTo(item.shown);
		next.push_back(item);
	}
	// 滑出中的留到滑完（tick 里删）
	for(const auto & item : deskItems)
		if(item.leaving)
			next.push_back(item);

	deskItems = std::move(next);
	deskPlaced = true;
	redraw();
}

void StackQueue::tick(uint32_t msPassed)
{
	if(!desk)
		return;

	bool finishedLeaving = false;
	for(auto & item : deskItems)
	{
		if(item.duration == 0)
			continue;
		item.elapsed += static_cast<int>(msPassed);
		const int t = item.elapsed - item.delay;
		if(t < 0)
			continue;
		// 补位的卡一动起来就换成大卡 / 普通卡：按卡心对齐，宽度变了不往一边歪
		if(item.box && !item.leaving && item.box->isLarge() != item.wantLarge)
		{
			const int oldWidth = item.box->pos.w;
			item.box->setLarge(item.wantLarge);
			const int shift = (oldWidth - item.box->pos.w) / 2;
			item.from.x += shift;
			item.shown.x += shift;
		}
		const double k = std::min(1.0, static_cast<double>(t) / item.duration);
		// 离场越滑越快，补位、入场先快后慢
		const double eased = item.leaving ? k * k : 1 - (1 - k) * (1 - k) * (1 - k);
		item.shown = Point(item.from.x + static_cast<int>(std::lround((item.to.x - item.from.x) * eased)),
						   item.from.y + static_cast<int>(std::lround((item.to.y - item.from.y) * eased)));
		item.widget->moveTo(item.shown);
		if(k >= 1)
		{
			item.duration = 0;
			finishedLeaving |= item.leaving;
		}
	}
	if(finishedLeaving)
		vstd::erase_if(deskItems, [](const DeskItem & item){ return item.leaving && item.duration == 0; });
}

void StackQueue::show(Canvas & to)
{
	// the battlefield erases its area every frame (in desk mode on GPU: everything above the desk), so a queue inside it must repaint
	if(embedded && owner.fieldController && pos.intersectionTest(owner.fieldController->erasedEachFrame()))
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
	for(const auto & item : deskItems)
		if(item.box && !item.leaving && item.box->isHovered())
			return item.box->getBoundUnitID();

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
		largeCard = large;
		buildDesk();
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

void StackQueue::StackBox::buildInk()
{
	OBJECT_CONSTRUCTION;
	// 水墨出手顺序（概念图 06）：卡片就是一枚圆头像，外压阵营色环；当前出手的大一号，再套一圈朱砂旋环
	amount.reset();
	icon.reset();
	background.reset();
	inkFace.reset();
	inkRing.reset();
	inkActive.reset();

	const auto & style = owner->deskStyle;
	const auto & ink = style["ink"];
	const Point size = BattleDeskJson::point(largeCard ? style["cardActive"] : style["card"]);
	pos.w = size.x;
	pos.h = size.y;
	if(!boundUnitID)
		return;

	const int inset = ink["faceInset"].Integer();
	std::shared_ptr<IImage> face;
	if(iconGroup == 0)
		face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), iconFrame, 0, EImageBlitMode::COLORKEY);
	if(!face)
		face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("CPRSMALL"), iconFrame, iconGroup, EImageBlitMode::COLORKEY);
	background = InkHud::Sprite::read(ink["under"]).create();
	inkFace = std::make_shared<CCoverImage>(face, Rect(inset, inset, size.x - 2 * inset, size.y - 2 * inset), true);

	// 环色分敌我（不分攻守）：己方青绿、对方朱红
	const bool ally = unitSide == owner->owner.getBattle()->battleGetMySide();
	const auto & ringNode = ink[largeCard ? (ally ? "allyRingActive" : "enemyRingActive") : (ally ? "allyRing" : "enemyRing")];
	if(ringNode.isString())
		inkRing = std::make_shared<CPicture>(ImagePath::fromJson(ringNode), Point(0, 0));
	if(largeCard && ink["activeRing"].isStruct())
	{
		inkActive = std::make_shared<CPicture>(ImagePath::fromJson(ink["activeRing"]["image"]), WidgetLayout::point(ink["activeRing"], Point()));
	}

	const auto & amountNode = ink["amount"];
	amount = std::make_shared<CLabel>(size.x + amountNode["x"].Integer(), size.y + amountNode["y"].Integer(), WidgetLayout::font(amountNode["font"], FONT_SMALL),
		ETextAlignment::BOTTOMRIGHT, WidgetLayout::color(amountNode["color"], Colors::WHITE), amountText);
}

void StackQueue::StackBox::buildDesk()
{
	if(owner->deskStyle["ink"].isStruct())
	{
		buildInk();
		return;
	}
	OBJECT_CONSTRUCTION;
	// 卡片图里已画好米色头像底、泥金框（当前出手朱砂框）和石青数量牌，头像、数量由这里叠上去；换大小卡时旧的整套拆掉重建
	amount.reset();
	icon.reset();
	background.reset();

	const auto & style = owner->deskStyle;
	background = std::make_shared<CPicture>(ImagePath::fromJson(largeCard ? style["cardActiveImage"] : style["cardImage"]), Point(0, 0));
	pos.w = background->pos.w;
	pos.h = background->pos.h;
	tabHeight = largeCard ? 14 : 13;
	const int iconSize = pos.w - 6;
	icon = std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), 0, Rect(3, 3, iconSize, iconSize));
	icon->visible = boundUnitID.has_value();
	if(boundUnitID)
		icon->setFrame(iconFrame, iconGroup);
	amount = std::make_shared<CLabel>(pos.w / 2, pos.h - tabHeight / 2, FONT_SMALL, ETextAlignment::CENTER, BattleDeskJson::color(style["colors"]["amount"], ColorRGBA(243, 236, 214)), amountText);
}

void StackQueue::StackBox::setLarge(bool value)
{
	if(value == largeCard)
		return;
	largeCard = value;
	buildDesk();
	redraw();
}

bool StackQueue::StackBox::isLarge() const
{
	return largeCard;
}

StackQueue::RoundPlaque::RoundPlaque(const JsonNode & style, uint32_t round)
{
	OBJECT_CONSTRUCTION;
	picture = std::make_shared<CPicture>(ImagePath::fromJson(style["roundImage"]), Point(0, 0));
	pos.w = picture->pos.w;
	pos.h = picture->pos.h;
	// 水墨样式写“第二轮”（中文数字），原样式写阿拉伯数字
	const std::string number = style["ink"].isStruct() ? WidgetLayout::chineseNumber(static_cast<int>(round)) : std::to_string(round);
	const std::string text = boost::str(boost::format(LIBRARY->generaltexth->translate("cultivation.battleDesk.queueRound")) % number);
	label = std::make_shared<CLabel>(pos.w / 2, pos.h / 2, WidgetLayout::font(style["roundFont"], FONT_SMALL), ETextAlignment::CENTER,
		BattleDeskJson::color(style["colors"]["round"], ColorRGBA(240, 224, 178)), text);
}

void StackQueue::StackBox::setUnit(const battle::Unit * unit, size_t turn, std::optional<ui32> currentTurn)
{
	if(owner->desk)
	{
		boundUnitID = unit ? std::optional<uint32_t>(unit->unitId()) : std::nullopt;
		if(icon)
			icon->visible = unit != nullptr;
		if(unit)
		{
			iconFrame = unit->creatureIconIndex();
			iconGroup = 0;
			if(unit->isTurret())
			{
				iconFrame = owner->getSiegeShooterIconID();
				iconGroup = 1;
			}
			if(icon)
				icon->setFrame(iconFrame, iconGroup);
			amountText = TextOperations::formatMetric(unit->getCount(), 4);
			unitSide = unit->unitSide();
		}
		else
		{
			amountText.clear();
			unitSide.reset();
		}
		if(owner->deskStyle["ink"].isStruct())
		{
			buildInk();
			redraw();
			return;
		}
		amount->setText(amountText);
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
	if(owner->jadeTheme && active && !owner->stackBoxes.empty() && owner->stackBoxes.front().get() == this && boundUnitID == active->unitId())
		return true;
	auto unitIdsToHighlight = owner->owner.stacksController->getHoveredStacksUnitIds();
	return vstd::contains(unitIdsToHighlight, getBoundUnitID());
}

void StackQueue::StackBox::showAll(Canvas & to)
{
	CIntObject::showAll(to);

	if(owner->desk && owner->deskStyle["ink"].isStruct())
	{
		// 水墨样式：阵营已由色环标出；悬停（或战场上悬停到这一队）时压一圈泥金环
		const auto & hover = owner->deskStyle["ink"]["hoverRing"];
		if(boundUnitID && hover.isString() && vstd::contains(owner->owner.stacksController->getHoveredStacksUnitIds(), *boundUnitID))
		{
			auto ring = ENGINE->renderHandler().loadImage(ImagePath::fromJson(hover), EImageBlitMode::COLORKEY);
			ring->scaleTo(pos.dimensions(), EScalingAlgorithm::BILINEAR);
			to.draw(ring, pos.topLeft());
		}
		return;
	}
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

	if(owner->desk && owner->deskStyle["ink"].isStruct())
		return;
	if(background && isBoundUnitHighlighted())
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
	else if(hex.isTower() && owner->owner.siegeController) // 箭楼站在格子外面，弹出和右键城上箭楼一样的说明
		CRClickPopup::createAndPush(owner->owner.siegeController->getTowersInfoText());
}
