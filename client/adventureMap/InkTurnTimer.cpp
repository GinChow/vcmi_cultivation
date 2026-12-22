/*
 * InkTurnTimer.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkTurnTimer.h"

#include "InkHud.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/Canvas.h"
#include "render/Colors.h"
#include "render/Graphics.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CPlayerState.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/texts/CGeneralTextHandler.h"

namespace
{
const std::string layoutFile = "config/widgets/matchOverlay.json";

std::string text(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkTimer." + key);
}

template<typename ... Args>
std::string formatted(const std::string & key, const Args & ... args)
{
	boost::format result(text(key));
	(result % ... % args);
	return result.str();
}

const TurnTimerInfo & timerSettings()
{
	return GAME->interface()->cb->getStartInfo()->turnTimerInfo;
}

/// 几池时间按先后走：本手、斗法、回合、备用。剩余会并进下一池的两池合成一个数写
struct Pool
{
	std::string name;
	int left = 0;
	int limit = 0;
};

std::vector<Pool> battlePools(const TurnTimerInfo & timer, const TurnTimerInfo & limits)
{
	if(limits.accumulatingUnitTimer)
		return {{"battle", timer.unitTimer + timer.battleTimer, limits.unitTimer + limits.battleTimer}};
	return {{"unit", timer.unitTimer, limits.unitTimer}, {"battle", timer.battleTimer, limits.battleTimer}};
}

std::vector<Pool> turnPools(const TurnTimerInfo & timer, const TurnTimerInfo & limits)
{
	if(limits.accumulatingTurnTimer)
		return {{"turn", timer.turnTimer + timer.baseTimer, limits.turnTimer + limits.baseTimer}};
	return {{"turn", timer.turnTimer, limits.turnTimer}, {"base", timer.baseTimer, limits.baseTimer}};
}

/// 正在走的是第一个还有剩的池；都走完了就停在最后一个设过限时的池上
size_t currentPool(const std::vector<Pool> & pools)
{
	size_t lastUsed = 0;
	for(size_t i = 0; i < pools.size(); ++i)
	{
		if(pools[i].left > 0)
			return i;
		if(pools[i].limit > 0)
			lastUsed = i;
	}
	return lastUsed;
}

/// 时间的字色：没在走 = 暗；时间快到 = 朱红；最后几秒一秒一换
ColorRGBA timeColor(const JsonNode & style, const JsonNode & timers, bool counting, int totalMs)
{
	if(!counting)
		return WidgetLayout::color(style["idleColor"], Colors::WHITE);
	if(totalMs <= timers["urgentMs"].Integer() && (totalMs / 1000) % 2 == 0)
		return WidgetLayout::color(style["urgentColor"], Colors::WHITE);
	if(totalMs <= timers["lowMs"].Integer())
		return WidgetLayout::color(style["lowColor"], Colors::WHITE);
	return WidgetLayout::color(style["color"], Colors::WHITE);
}

/// 计时牌每帧整块重画，改字时不要自己先画一遍（被别的窗口盖住时会画到窗口上面）
std::shared_ptr<CLabel> makeLabel(const JsonNode & node, const Point & offset = Point())
{
	auto label = WidgetLayout::TextStyle::read(node, {}).create("", offset);
	label->setAutoRedraw(false);
	return label;
}

void setLabel(const std::shared_ptr<CLabel> & label, const std::string & value, const ColorRGBA & color)
{
	label->setColor(color);
	label->setText(value);
}
}

const JsonNode & inkTimerLayout()
{
	return WidgetLayout::cached(layoutFile)["timer"];
}

// ---------------- 余时线 ----------------

InkTimeBar::InkTimeBar(const JsonNode & node)
	: track(ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["track"]), EImageBlitMode::COLORKEY))
	, fill(ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["fill"]), EImageBlitMode::COLORKEY))
	, lowFill(ENGINE->renderHandler().loadImage(ImagePath::fromJson(node["lowFill"]), EImageBlitMode::COLORKEY))
{
	pos += WidgetLayout::point(node, Point());
	pos.w = track->dimensions().x;
	pos.h = track->dimensions().y;
}

void InkTimeBar::set(double newRatio, bool isLow)
{
	ratio = std::clamp(newRatio, 0.0, 1.0);
	low = isLow;
}

void InkTimeBar::showAll(Canvas & to)
{
	to.draw(track, pos.topLeft());
	const int width = static_cast<int>(std::lround(pos.w * ratio));
	if(width > 0)
		to.draw(low ? lowFill : fill, pos.topLeft(), Rect(0, 0, width, pos.h));
}

// ---------------- 大地图计时牌 ----------------

InkTurnTimerPanel::InkTurnTimerPanel()
	: CIntObject(TIME)
	, layout(inkTimerLayout())
	, self(PlayerColor::CANNOT_DETERMINE)
{
	recActions &= ~DEACTIVATE;

	const JsonNode & config = layout["adventure"];
	pos.w = config["width"].Integer();
	pos += Point(ENGINE->screenDimensions().x - config["right"].Integer() - pos.w, config["top"].Integer());
	refresh();
}

std::vector<PlayerColor> InkTurnTimerPanel::humanPlayers() const
{
	std::vector<PlayerColor> result;
	const auto & callback = *GAME->interface()->cb;
	for(const auto & [player, settings] : callback.getStartInfo()->playerInfos)
		if(settings.isControlledByHuman() && callback.getPlayerStatus(player, false) == EPlayerStatus::INGAME)
			result.push_back(player);
	return result;
}

void InkTurnTimerPanel::build(const std::vector<PlayerColor> & players)
{
	OBJECT_CONSTRUCTION;

	rows.clear();
	parts.clear();
	self = GAME->interface()->playerID;

	const JsonNode & config = layout["adventure"];
	int rowY = config["rowY"].Integer();
	for(const auto & player : players)
	{
		const bool own = player == self;
		const JsonNode & node = config[own ? "own" : "row"];
		const Point at = WidgetLayout::point(node, Point()) + Point(0, own ? 0 : rowY);
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["image"]), at));

		const Point labelOffset(0, own ? 0 : rowY);

		Row row;
		row.title = makeLabel(node[own ? "title" : "name"], labelOffset);
		row.state = makeLabel(node["state"], labelOffset);
		row.time = makeLabel(node["time"], labelOffset);
		if(own)
		{
			row.bar = std::make_shared<InkTimeBar>(node["bar"]);
		}
		else
		{
			const JsonNode & flag = node["flag"];
			const auto & colors = layout["playerColors"].Vector();
			const ColorRGBA house = player.getNum() < colors.size() ? WidgetLayout::color(colors[player.getNum()], graphics->playerColors[player.getNum()]) : graphics->playerColors[player.getNum()];
			const Point flagAt = WidgetLayout::point(flag, Point()) + Point(0, rowY);
			const int size = flag["size"].Integer();
			parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(flagAt, Point(size, size)), house));
			row.title->setText(GAME->interface()->cb->getStartInfo()->playerInfos.at(player).name);
			rowY += config["rowStep"].Integer();
		}
		rows[player] = row;
	}
	// 占的地方一直到最后一行，这块上面的点击不落到地图
	pos.h = rows.size() > 1 ? rowY : config["rowY"].Integer();
}

void InkTurnTimerPanel::refresh()
{
	const auto & callback = *GAME->interface()->cb;
	const auto & limits = timerSettings();
	const auto players = humanPlayers();

	const bool sameRows = self == GAME->interface()->playerID && players.size() == rows.size()
		&& std::ranges::all_of(players, [this](const PlayerColor & player){ return rows.count(player) != 0; });
	if(!sameRows)
		build(players);

	const int today = callback.getCalendar().getCurrentDay();
	for(auto & [player, row] : rows)
	{
		const bool own = player == self;
		const JsonNode & node = layout["adventure"][own ? "own" : "row"];
		auto timer = callback.getPlayerTurnTime(player);

		const bool making = callback.isPlayerMakingTurn(player);
		if(making)
			lastActedDay[player] = today;
		const bool ended = lastActedDay.count(player) ? lastActedDay[player] == today : timer.isTurnEnded;

		std::string state = "waiting";
		if(timer.isBattle)
			state = "battle";
		else if(making)
			state = timer.isActive ? "acting" : "paused";
		else if(ended)
			state = "ended";

		// 还没轮到的一家写的是轮到时会有多少，不是上一回合剩下的零头
		if(state == "waiting")
			timer.turnTimer = limits.turnTimer;

		auto pools = turnPools(timer, limits);
		if(timer.isBattle)
		{
			auto inBattle = battlePools(timer, limits);
			pools.insert(pools.begin(), inBattle.begin(), inBattle.end());
		}
		const Pool & pool = pools[currentPool(pools)];
		const bool counting = state == "acting" || state == "battle";
		const int total = timer.valueMs();

		const JsonNode & stateNode = node["state"];
		std::string stateText = text("state." + state);
		if(state == "acting") // 别家那一行窄，只写余力
			stateText = own ? formatted("state.moves", stateText, timer.remainingMovementPointsPercent) : formatted("state.rowMoves", timer.remainingMovementPointsPercent);
		setLabel(row.state, stateText,
			WidgetLayout::color(stateNode["colors"][state], Colors::WHITE));
		setLabel(row.time, TurnTimeAlarm::clockText(pool.left), timeColor(node["time"], layout, counting, total));

		if(!own)
			continue;
		if(pool.name == "base" && counting)
			row.title->setText(formatted("onReserve", text("title")));
		else if(pool.name != "base" && timer.baseTimer > 0 && !limits.accumulatingTurnTimer)
			row.title->setText(formatted("reserve", text("title"), TurnTimeAlarm::clockText(timer.baseTimer)));
		else
			row.title->setText(text("title"));
		row.bar->set(pool.limit > 0 ? static_cast<double>(pool.left) / pool.limit : 0, counting && total <= layout["lowMs"].Integer());
		alarm.update(callback.getPlayerTurnTime(player).valueMs());
	}
}

void InkTurnTimerPanel::tick(uint32_t msPassed)
{
	refresh();
}

void InkTurnTimerPanel::show(Canvas & to)
{
	showAll(to);
}

// ---------------- 斗法计时条 ----------------

InkBattleClock::InkBattleClock(const std::string & side, PlayerColor player, std::function<bool()> counting, bool withAlarm)
	: CIntObject(TIME)
	, config(inkTimerLayout()["battle"][side])
	, player(player)
	, isCounting(std::move(counting))
	, alarm(withAlarm ? std::make_unique<TurnTimeAlarm>() : nullptr)
{
	OBJECT_CONSTRUCTION;

	const Point screen = ENGINE->screenDimensions();
	const Point size(config["width"].Integer(), config["height"].Integer());
	// 贴着屏幕边摆（整案模式战斗窗就是整屏）：给了 right / bottom 就从右边、下边量
	pos = Rect(config["right"].isNull() ? config["left"].Integer() : screen.x - config["right"].Integer() - size.x,
		config["bottom"].isNull() ? config["top"].Integer() : screen.y - config["bottom"].Integer() - size.y, size.x, size.y);

	background = std::make_shared<CPicture>(ImagePath::fromJson(config["image"]), Point(0, 0));
	title = makeLabel(config["title"]);
	time = makeLabel(config["time"]);
	rest = makeLabel(config["rest"]);
	refresh();
}

void InkBattleClock::refresh()
{
	const auto & timer = GAME->interface()->cb->getPlayerTurnTime(player);
	const auto & limits = timerSettings();

	auto pools = battlePools(timer, limits);
	const auto onMap = turnPools(timer, limits);
	pools.insert(pools.end(), onMap.begin(), onMap.end());
	const Pool & pool = pools[currentPool(pools)];

	const bool counting = isCounting();
	const int total = timer.valueMs();
	const ColorRGBA dim = WidgetLayout::color(config["time"]["idleColor"], Colors::WHITE);

	setLabel(title, text("clock." + pool.name), counting ? WidgetLayout::color(config["title"]["color"], Colors::WHITE) : dim);
	setLabel(time, TurnTimeAlarm::clockText(pool.left), timeColor(config["time"], inkTimerLayout(), counting, total));
	rest->setText(total > pool.left ? formatted("rest", TurnTimeAlarm::clockText(total - pool.left)) : "");

	if(alarm)
		alarm->update(total);
}

void InkBattleClock::tick(uint32_t msPassed)
{
	refresh();
}
