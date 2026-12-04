/*
 * StackQueue.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/battle/BattleHex.h"
#include "../../lib/json/JsonNode.h"
#include "../gui/CIntObject.h"

namespace battle
{
class Unit;
}

class CLabel;
class TransparentFilledRectangle;
class CAnimImage;
class CFilledTexture;
class BattleInterface;

/// Shows the stack queue
class StackQueue : public CIntObject
{
	class StackBox : public CIntObject
	{
		StackQueue * owner;
		std::optional<uint32_t> boundUnitID;

		std::shared_ptr<CPicture> background;
		std::shared_ptr<CAnimImage> icon;
		std::shared_ptr<CLabel> amount;
		std::shared_ptr<CPicture> waitIcon;
		std::shared_ptr<CPicture> defendIcon;
		std::shared_ptr<CLabel> round;
		std::shared_ptr<TransparentFilledRectangle> roundRect;
		int tabHeight = 0;

		void show(Canvas & to) override;
		void showAll(Canvas & to) override;
		void showPopupWindow(const Point & cursorPosition) override;
		void clickPressed(const Point & cursorPosition) override;
		bool isBoundUnitHighlighted() const;

		/// battlefield hex occupied by the bound stack, or BattleHex::INVALID if none
		BattleHex getBoundUnitHex() const;

	public:
		/// large：整案样式下第一格是当前出手，换大一号、朱砂框的卡图
		StackBox(StackQueue * owner, bool large = false);
		void setUnit(const battle::Unit * unit, size_t turn = 0, std::optional<ui32> currentTurn = std::nullopt);
		std::optional<uint32_t> getBoundUnitID() const;
	};

	static const int QUEUE_SIZE_BIG = 10;
	std::shared_ptr<CFilledTexture> background;
	std::vector<std::shared_ptr<StackBox>> stackBoxes;
	BattleInterface & owner;
	bool jadeTheme = false;

	/// 整案样式（2026-12-04）：书案顶上一排米色头像卡 + 石青数量牌，轮与轮之间插“第N轮”包角牌，
	/// 读布局 JSON 的 "desk"/"queue" 段；整排在 leftLimit 与屏幕右边之间按屏幕中线居中
	bool desk = false;
	JsonNode deskStyle;
	int leftLimit = 0;
	std::vector<std::shared_ptr<CPicture>> roundPlaques;
	std::vector<std::shared_ptr<CLabel>> roundLabels;
	void updateDesk();

	int32_t getSiegeShooterIconID() const;

public:
	const bool embedded;

	StackQueue(bool Embedded, BattleInterface & owner);
	/// 整案样式：queue 是 "desk"/"queue" 段，leftLimit 是卷轴战报右边（出手顺序不压卷轴）
	StackQueue(BattleInterface & owner, const JsonNode & queue, int leftLimit);
	void update();
	std::optional<uint32_t> getHoveredUnitIdIfAny() const;

	void show(Canvas & to) override;
};
