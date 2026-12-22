/*
 * InkTurnBanner.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkTurnBanner.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/Canvas.h"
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
	return LIBRARY->generaltexth->translate("vcmi.inkTurn." + key);
}

std::string formatted(const std::string & key, const std::string & value)
{
	return (boost::format(text(key)) % value).str();
}

/// 整条每帧重画，改字时不要自己先画一遍
std::shared_ptr<CLabel> makeLabel(const JsonNode & node)
{
	auto label = WidgetLayout::TextStyle::read(node, {}).create("");
	label->setAutoRedraw(false);
	return label;
}

std::shared_ptr<IImage> load(const JsonNode & node)
{
	return ENGINE->renderHandler().loadImage(ImagePath::fromJson(node), EImageBlitMode::COLORKEY);
}

/// 沙漏按墙上的钟走，各家接连动身、等候条重建时不会从头漏起
int64_t elapsedMs()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

const JsonNode & inkTurnLayout()
{
	return WidgetLayout::cached(layoutFile)["turn"];
}

InkTurnBanner::InkTurnBanner(const Point & area)
	: layout(inkTurnLayout())
{
	OBJECT_CONSTRUCTION;

	pos.w = layout["width"].Integer();
	pos.h = layout["height"].Integer();
	pos += area - Point(layout["right"].Integer() + pos.w, layout["bottom"].Integer() + pos.h);

	addPicture(layout["stroke"]["image"], WidgetLayout::point(layout["stroke"], Point()));
	addPicture(layout["disk"]["image"], WidgetLayout::point(layout["disk"], Point()));
	title = makeLabel(layout["title"]);
	sub = makeLabel(layout["sub"]);
}

void InkTurnBanner::addPicture(const JsonNode & image, const Point & position)
{
	OBJECT_CONSTRUCTION;
	auto picture = std::make_shared<CPicture>(ImagePath::fromJson(image), position);
	// CPicture 默认接左键，会抢在信息栏前接住点击
	picture->removeUsedEvents(LCLICK);
	pictures.push_back(picture);
}

// ---------------- 等候条 ----------------

InkWaitBanner::InkWaitBanner(const Point & area, const PlayerColor & player, const std::set<PlayerColor> & moved)
	: InkTurnBanner(area)
	, glass(load(layout["glass"]["image"]))
	, moved(moved)
{
	for(const auto & node : layout["rings"].Vector())
		rings.push_back(load(node));
	setPlayer(player);
}

std::vector<PlayerColor> InkWaitBanner::others() const
{
	// 按出手先后排：先是排在自己后面的各家，再绕回次日排在自己前面的
	std::vector<PlayerColor> result;
	const PlayerColor self = GAME->interface()->playerID;
	const int first = self.isValidPlayer() ? self.getNum() + 1 : 0;
	for(int i = 0; i < PlayerColor::PLAYER_LIMIT_I; ++i)
	{
		const PlayerColor other((first + i) % PlayerColor::PLAYER_LIMIT_I);
		if(other != self && GAME->interface()->cb->getPlayerStatus(other, false) == EPlayerStatus::INGAME)
			result.push_back(other);
	}
	return result;
}

void InkWaitBanner::setPlayer(const PlayerColor & newPlayer)
{
	player = newPlayer;

	const auto & callback = *GAME->interface()->cb;
	const auto & infos = callback.getStartInfo()->playerInfos;
	const bool human = infos.count(player) && infos.at(player).isControlledByHuman();
	const bool ally = callback.getPlayerRelations(GAME->interface()->playerID, player) != PlayerRelations::ENEMIES;

	if(human && !infos.at(player).name.empty())
		title->setText(infos.at(player).name);
	else
		title->setText(LIBRARY->generaltexth->translate("vcmi.inkCard.owner." + std::to_string(player.getNum())));
	sub->setText(formatted("state", text(ally ? "kind.ally" : human ? "kind.human" : "kind.computer")));
}

void InkWaitBanner::showAll(Canvas & to)
{
	// 同时行动时各家陆续收手，没有新的“动身”通知，得自己换到还在走的那一家
	const auto & callback = *GAME->interface()->cb;
	if(!callback.isPlayerMakingTurn(player))
	{
		for(const auto & other : others())
		{
			if(callback.isPlayerMakingTurn(other))
			{
				setPlayer(other);
				break;
			}
		}
	}

	InkTurnBanner::showAll(to);
	if(player.isValidPlayer() && player.getNum() < rings.size())
		to.draw(rings[player.getNum()], pos.topLeft() + WidgetLayout::point(layout["disk"], Point()));
	showGlass(to);
	showChips(to);
}

void InkWaitBanner::showGlass(Canvas & to) const
{
	const JsonNode & node = layout["glass"];
	const int size = node["size"].Integer();
	const int columns = node["columns"].Integer();
	const int frame = elapsedMs() / node["frameMs"].Integer() % node["frames"].Integer();
	to.draw(glass, pos.topLeft() + WidgetLayout::point(node, Point()), Rect(frame % columns * size, frame / columns * size, size, size));
}

void InkWaitBanner::showChips(Canvas & to) const
{
	const auto players = others();
	if(players.size() < 2)
		return;

	const JsonNode & node = layout["chips"];
	const Point size(node["w"].Integer(), node["h"].Integer());
	const int step = size.x + node["gap"].Integer();
	const ColorRGBA back = WidgetLayout::color(node["back"], Colors::BLACK);
	const auto & colors = node["colors"].Vector();

	Point at = pos.topLeft() + Point(node["right"].Integer() - step * static_cast<int>(players.size()) + node["gap"].Integer(), node["y"].Integer());
	for(const auto & other : players)
	{
		ColorRGBA color = WidgetLayout::color(colors[other.getNum()], Colors::WHITE);
		if(other != player && !GAME->interface()->cb->isPlayerMakingTurn(other))
			color.a = node[moved.count(other) ? "doneAlpha" : "waitAlpha"].Integer();
		to.drawColorBlended(Rect(at - Point(1, 1), size + Point(2, 2)), back);
		to.drawColorBlended(Rect(at, size), color);
		at.x += step;
	}
}

// ---------------- 报时条 ----------------

InkDayBanner::InkDayBanner(const Point & area)
	: InkTurnBanner(area)
{
	addPicture(layout["dawn"], WidgetLayout::point(layout["disk"], Point()));

	const auto calendar = GAME->interface()->cb->getCalendar();
	const bool newWeek = calendar.getDayOfWeek() == 1;
	const bool newMonth = newWeek && calendar.getWeek() == 1;
	const std::string unit = newMonth ? "month" : newWeek ? "week" : "day";
	const int number = newMonth ? calendar.getMonth() : newWeek ? calendar.getWeek() : calendar.getDayOfWeek();
	title->setText(formatted(unit + ".title", WidgetLayout::chineseNumber(number)));
	sub->setText(text(unit + ".sub"));
}
