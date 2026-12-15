/*
 * InkMultiplayerWidgets.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkMultiplayerWidgets.h"

#include "CMainMenu.h"
#include "InkConnectWidgets.h"

#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"

#include "../../lib/json/JsonNode.h"

namespace InkMultiplayer
{
const JsonNode & layout(const std::string & window)
{
	return CMainMenuConfig::get().getConfig()["multiplayerInk"][window];
}

std::string text(const JsonNode & layout, const std::string & key, const std::vector<std::string> & replacements)
{
	// 按模板里的位置逐个换，换进去的名字里就算带 %s 也不会被当成占位
	const std::string & pattern = layout["texts"][key].String();
	std::string result;
	size_t from = 0;
	for(const auto & replacement : replacements)
	{
		const size_t mark = pattern.find("%s", from);
		if(mark == std::string::npos)
			break;
		result += pattern.substr(from, mark - from) + replacement;
		from = mark + 2;
	}
	return result + pattern.substr(from);
}
}

InkSeat::InkSeat(const JsonNode & config)
	: config(config)
{
	OBJECT_CONSTRUCTION;
	createSeal();
	input = std::make_shared<InkConnectInput>(config["input"]);
}

void InkSeat::createSeal()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & sealConfig = config["seal"];
	seal = std::make_shared<CPicture>(ImagePath::fromJson(sealConfig[sealFilled ? "filled" : "empty"]), WidgetLayout::point(sealConfig, Point()));
}

void InkSeat::refresh()
{
	const bool filled = !input->getText().empty();
	if(filled != sealFilled)
	{
		sealFilled = filled;
		createSeal();
		seal->redraw();
	}
	input->refreshDecoration();
}

InkTextRow::InkTextRow(const JsonNode & config)
	: config(config)
{
	OBJECT_CONSTRUCTION;
	pos.w = config["w"].Integer();
	pos.h = config["h"].Integer();
	if(config["image"].isString())
		background = std::make_shared<CPicture>(ImagePath::fromJson(config["image"]), Point());
}

void InkTextRow::addText(const std::string & part, const std::string & text, const std::string & colorKey)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & style = config[part];
	labels.push_back(std::make_shared<CLabel>(style["x"].Integer(), style["y"].Integer(), WidgetLayout::font(style["font"], FONT_SMALL),
		WidgetLayout::alignment(style["alignment"], ETextAlignment::TOPLEFT), WidgetLayout::color(style[colorKey], Colors::WHITE), text, style["maxWidth"].Integer()));
}
