/*
 * TurnTimerWidget.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "../gui/CIntObject.h"
#include "render/Colors.h"
#include "../../lib/TurnTimerInfo.h"

class CAnimImage;
class CLabel;
class CFilledTexture;
class TransparentFilledRectangle;

class PlayerColor;

/// 自己的剩余时间走到 30、20、10 秒和最后五秒时各响一声
class TurnTimeAlarm
{
	int lastSeconds = 0;

public:
	void update(int timeMs);

	/// 毫秒写成“分:秒”
	static std::string clockText(int timeMs);
};

class VerticalPercentBar : public CIntObject
{
	std::shared_ptr<TransparentFilledRectangle> back;
	std::shared_ptr<TransparentFilledRectangle> fill;
	int percent;
	ColorRGBA barColor;
	ColorRGBA barColorBackground;
	ColorRGBA borderColor;
public:
	void setPercent(int newPercent);
	void setFillColor(ColorRGBA fillColor);
	VerticalPercentBar(const Point & position, const Point & size, ColorRGBA barColor, ColorRGBA barColorBackground, ColorRGBA borderColor);
};

class TurnTimerWidget : public CIntObject
{
	TurnTimeAlarm alarm;
	bool isBattleMode;

	std::map<PlayerColor, std::shared_ptr<CLabel>> playerLabelsMain;
	std::map<PlayerColor, std::shared_ptr<CLabel>> playerLabelsBattle;
	std::map<PlayerColor, std::shared_ptr<CLabel>> playerLabelsUnit;
	std::map<PlayerColor, std::shared_ptr<VerticalPercentBar>> playerBarsMovement;
	std::map<PlayerColor, std::shared_ptr<VerticalPercentBar>> playerBarsBattle;
	std::shared_ptr<CFilledTexture> backgroundTexture;
	std::shared_ptr<TransparentFilledRectangle> backgroundBorder;

	void updateTimer(PlayerColor player, uint32_t msPassed);

	void show(Canvas & to) override;
	void tick(uint32_t msPassed) override;
	
	void updateTextLabel(PlayerColor player, const TurnTimerInfo & timer);

public:
	/// Activates adventure map mode in which widget will display timer for all players
	TurnTimerWidget(const Point & position);

	/// Activates battle mode in which timer displays only timer of specific player
	TurnTimerWidget(const Point & position, PlayerColor player);
};
