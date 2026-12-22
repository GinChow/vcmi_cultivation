/*
 * InkTurnTimer.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "TurnTimerWidget.h"
#include "../gui/CIntObject.h"
#include "../../lib/constants/EntityIdentifiers.h"

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

class CLabel;
class CPicture;
class IImage;

/// 墨笔样式的计时牌布局（config/widgets/matchOverlay.json 的 "timer" 一节）；模组没给时是空节点，仍用 TurnTimerWidget
const JsonNode & inkTimerLayout();

/// 余时线：一张空槽、一张满格，按比例从左露出一段；时间快到时换一张满格
class InkTimeBar : public CIntObject
{
	std::shared_ptr<IImage> track;
	std::shared_ptr<IImage> fill;
	std::shared_ptr<IImage> lowFill;
	double ratio = 1;
	bool low = false;

public:
	explicit InkTimeBar(const JsonNode & node);
	void set(double newRatio, bool isLow);
	void showAll(Canvas & to) override;
};

/// 大地图右上角的计时牌：自己一行大字带余时线，别家的真人各占一小行。
/// 被别的窗口盖住时照样走（提示音不能停），和原版计时牌一样
class InkTurnTimerPanel : public CIntObject
{
	struct Row
	{
		std::shared_ptr<CLabel> title;
		std::shared_ptr<CLabel> state;
		std::shared_ptr<CLabel> time;
		std::shared_ptr<InkTimeBar> bar;
	};

	const JsonNode & layout;
	TurnTimeAlarm alarm;
	PlayerColor self;                          ///< 大字那一行写的是谁；同屏轮换时跟着换
	std::map<PlayerColor, Row> rows;
	std::map<PlayerColor, int> lastActedDay;   ///< 这一家最近一次动身是哪一天，用来分清“待动身”和“已收手”
	std::vector<std::shared_ptr<CIntObject>> parts;

	std::vector<PlayerColor> humanPlayers() const;
	void build(const std::vector<PlayerColor> & players);
	void refresh();

	void tick(uint32_t msPassed) override;
	void show(Canvas & to) override;

public:
	InkTurnTimerPanel();
};

/// 斗法里一方的计时条：大字是正在走的那一池时间，旁边小字是其余后备之和；没轮到这一方时变暗
class InkBattleClock : public CIntObject
{
	const JsonNode & config;
	PlayerColor player;
	std::function<bool()> isCounting;
	std::unique_ptr<TurnTimeAlarm> alarm;

	std::shared_ptr<CPicture> background;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> time;
	std::shared_ptr<CLabel> rest;

	void refresh();
	void tick(uint32_t msPassed) override;

public:
	/// side："own" 或 "foe"；counting 返回此刻是不是这一方在走表；withAlarm 为真时由它响提示音（没有大地图计时牌的对局）
	InkBattleClock(const std::string & side, PlayerColor player, std::function<bool()> counting, bool withAlarm);
};
