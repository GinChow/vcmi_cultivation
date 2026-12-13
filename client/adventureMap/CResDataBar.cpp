/*
 * CResDataBar.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CResDataBar.h"

#include "../CPlayerInterface.h"
#include "render/Canvas.h"
#include "render/Colors.h"
#include "render/EFont.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/TextAlignment.h"
#include "../widgets/Images.h"
#include "render/IRenderHandler.h"
#include "render/IFont.h"
#include "../widgets/WidgetLayout.h"
#include "../widgets/CComponent.h"
#include "../windows/InfoWindows.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/ResourceSet.h"
#include "../../lib/StartInfo.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/mapObjects/IOwnableObject.h"
#include "../../lib/networkPacks/Component.h"

CResDataBar::CResDataBar(const ImagePath & imageName, const Point & position)
{
	addUsedEvents(SHOW_POPUP);

	pos.x += position.x;
	pos.y += position.y;

	OBJECT_CONSTRUCTION;
	background = std::make_shared<CPicture>(imageName, 0, 0);
	background->setPlayerColor(GAME->interface()->playerID);

	pos.w = background->pos.w;
	pos.h = background->pos.h;
}

CResDataBar::CResDataBar(const ImagePath & defname, int x, int y, int offx, int offy, int resdist, int datedist):
	CResDataBar(defname, Point(x,y))
{
	for (int i = 0; i < 7 ; i++)
		resourcePositions[GameResID(i)] = Point( offx + resdist*i, offy );

	datePosition = resourcePositions[EGameResID::GOLD] + Point(datedist, 0);
}

void CResDataBar::setDatePosition(const Point & position)
{
	datePosition = position;
}

void CResDataBar::setResourcePosition(const GameResID & resource, const Point & position)
{
	resourcePositions[resource] = position;
}

ResDataBarStyle ResDataBarStyle::fromJson(const JsonNode & node)
{
	ResDataBarStyle style;
	if(!node.isStruct())
		return style;
	style.font = WidgetLayout::font(node["font"], style.font);
	style.color = WidgetLayout::color(node["color"], style.color);
	style.groupDigits = node["groupDigits"].Bool();
	const JsonNode & date = node["date"];
	style.dateFont = WidgetLayout::font(date["font"], style.dateFont);
	style.dateColor = WidgetLayout::color(date["color"], style.dateColor);
	style.dateAlignment = WidgetLayout::alignment(date["alignment"], style.dateAlignment);
	style.seasonDate = date["season"].Bool();
	style.dateFromRight = date["fromRight"].Bool();
	const JsonNode & income = node["income"];
	if(income.isStruct())
	{
		style.income = WidgetLayout::point(income, Point());
		style.incomeFont = WidgetLayout::font(income["font"], style.incomeFont);
		style.incomeLabelColor = WidgetLayout::color(income["labelColor"], style.incomeLabelColor);
		style.incomeColor = WidgetLayout::color(income["color"], style.incomeColor);
	}
	return style;
}

void CResDataBar::setStyle(const ResDataBarStyle & newStyle)
{
	style = newStyle;
}

void CResDataBar::setWidth(int width)
{
	pos.w = width;
}

std::string CResDataBar::formatNumber(int value) const
{
	std::string digits = std::to_string(std::abs(value));
	if(style.groupDigits)
		for(int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
			digits.insert(i, ",");
	return value < 0 ? "-" + digits : digits;
}

TResources CResDataBar::dailyIncome()
{
	ResourceSet income;
	auto playerState = GAME->interface()->cb->getPlayerState(GAME->interface()->playerID);
	auto playerSettings = GAME->interface()->cb->getPlayerSettings(GAME->interface()->playerID);
	for(auto & k : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		income += playerState->valOfBonuses(BonusType::RESOURCES_CONSTANT_BOOST, BonusSubtypeID(k));
		income += playerState->valOfBonuses(BonusType::RESOURCES_TOWN_MULTIPLYING_BOOST, BonusSubtypeID(k)) * playerState->getTowns().size();
	}
	TResources incomeHandicapped = income;
	incomeHandicapped.applyHandicap(playerSettings->handicap.percentIncome);
	for(auto & mapObject : playerState->getOwnedObjects())
		incomeHandicapped += mapObject->asOwnable()->dailyIncome();
	return incomeHandicapped;
}

std::string CResDataBar::buildDateString()
{
	auto calendar = GAME->interface()->cb->getCalendar();

	if(style.seasonDate)
	{
		// 一年四季、每季三个月：1～3 月为春……；月、周、日写汉字
		const int month = calendar.getMonth();
		MetaString date = MetaString::createFromTextID("vcmi.inkHud.date");
		date.replaceTextID("vcmi.inkHud.season." + std::to_string(((month - 1) / 3) % 4));
		date.replaceRawString(WidgetLayout::chineseNumber((month - 1) % 12 + 1));
		date.replaceRawString(WidgetLayout::chineseNumber(calendar.getWeek()));
		date.replaceRawString(WidgetLayout::chineseNumber(calendar.getDayOfWeek()));
		return date.toString(&GAME->translator());
	}

	MetaString date;
	date.appendTextID("vcmi.adventureMap.dateFormat");
	date.replaceTokenTextID("%MONTH", "core.genrltxt.62");
	date.replaceTokenNumber("%MONTHNUMBER", calendar.getMonth());
	date.replaceTokenTextID("%WEEK", "core.genrltxt.63");
	date.replaceTokenNumber("%WEEKNUMBER", calendar.getWeek());
	date.replaceTokenTextID("%DAY", "core.genrltxt.64");
	date.replaceTokenNumber("%DAYNUMBER", calendar.getDayOfWeek());

	return date.toString(&GAME->translator());
}

void CResDataBar::showAll(Canvas & to)
{
	CIntObject::showAll(to);

	//TODO: all this should be labels, but they require proper text update on change
	for (auto & entry : resourcePositions)
	{
		std::string text = formatNumber(GAME->interface()->cb->getResourceAmount(entry.first));

		to.drawText(pos.topLeft() + entry.second, style.font, style.color, ETextAlignment::TOPLEFT, text);
	}

	if (datePosition)
	{
		Point at = *datePosition;
		if(style.dateFromRight)
			at.x = pos.w - at.x;
		to.drawText(pos.topLeft() + at, style.dateFont, style.dateColor, style.dateAlignment, buildDateString());
	}

	if(style.income)
	{
		// “日进 +1,500”：签字一色、数字一色，数字接在签字后
		const std::string label = LIBRARY->generaltexth->translate("vcmi.inkHud.income");
		const Point at = pos.topLeft() + *style.income;
		to.drawText(at, style.incomeFont, style.incomeLabelColor, ETextAlignment::TOPLEFT, label);
		const int labelWidth = static_cast<int>(ENGINE->renderHandler().loadFont(style.incomeFont)->getStringWidth(label + "　"));
		to.drawText(at + Point(labelWidth, 0), style.incomeFont, style.incomeColor, ETextAlignment::TOPLEFT, "+" + formatNumber(dailyIncome()[EGameResID::GOLD]));
	}
}

void CResDataBar::setPlayerColor(PlayerColor player)
{
	background->setPlayerColor(player);
}

void CResDataBar::showPopupWindow(const Point & cursorPosition)
{
	if((cursorPosition.x - pos.x) > 600)
		return;

	// only daily income
	TResources incomeHandicapped = dailyIncome();

	std::vector<std::shared_ptr<CComponent>> comp;
	for (auto & i : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		std::string text = std::to_string(GAME->interface()->cb->getResourceAmount(i));
		if(incomeHandicapped[i])
			text += "\n{lightgreen|(+" + std::to_string(incomeHandicapped[i]) + ")}";
		comp.push_back(std::make_shared<CComponent>(ComponentType::RESOURCE, i, text));
	}

	CRClickPopup::createAndPush(LIBRARY->generaltexth->translate("core.genrltxt.270"), comp);
}
