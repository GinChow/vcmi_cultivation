/*
 * InkConnectWidgets.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkConnectWidgets.h"

#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/IImage.h"

#include "../../lib/json/JsonNode.h"

InkConnectStatus::InkConnectStatus(const JsonNode & config)
	: CIntObject(TIME, WidgetLayout::point(config, Point()))
	, config(config)
{
	OBJECT_CONSTRUCTION;
	background = std::make_shared<CPicture>(ImagePath::fromJson(config["image"]), Point());
	pos.w = background->pos.w;
	pos.h = background->pos.h;
}

void InkConnectStatus::setState(State state, const std::string & title, const std::string & note)
{
	OBJECT_CONSTRUCTION;

	const JsonNode & spinnerConfig = config["spinner"];
	spinnerTime = 0;
	if(state == State::CONNECTING)
		spinner = std::make_shared<CAnimImage>(AnimationPath::fromJson(spinnerConfig["image"]), 0, 0, spinnerConfig["x"].Integer(), spinnerConfig["y"].Integer());
	else
		spinner.reset();

	const int x = config[spinner ? "textX" : "idleTextX"].Integer();
	const JsonNode & titleConfig = config["title"];
	const JsonNode & noteConfig = config["note"];
	titleLabel = std::make_shared<CLabel>(x, titleConfig["y"].Integer(), WidgetLayout::font(titleConfig["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
		WidgetLayout::color(titleConfig[state == State::FAILED ? "failedColor" : "color"], Colors::WHITE), title);
	noteLabel = std::make_shared<CLabel>(x, noteConfig["y"].Integer(), WidgetLayout::font(noteConfig["font"], FONT_TINY), ETextAlignment::TOPLEFT,
		WidgetLayout::color(noteConfig["color"], Colors::WHITE), note);

	redraw();
}

void InkConnectStatus::tick(uint32_t msPassed)
{
	if(!spinner || spinner->size() == 0)
		return;

	const uint32_t period = std::max<uint32_t>(config["spinner"]["period"].Integer(), 1);
	const size_t previousFrame = spinnerTime * spinner->size() / period;
	spinnerTime = (spinnerTime + msPassed) % period;
	const size_t frame = spinnerTime * spinner->size() / period;
	if(frame == previousFrame)
		return;

	spinner->setFrame(frame);
	redraw();
}

InkConnectInput::InkConnectInput(const JsonNode & config)
	: CTextInput(
		Rect(config["x"].Integer() + config["padding"].Integer(), config["y"].Integer(), config["w"].Integer() - config["padding"].Integer() * 2, config["h"].Integer()),
		Point(-static_cast<int>(config["padding"].Integer()), 0),
		ImagePath::fromJson(config["image"]))
	, focusImage(ImagePath::fromJson(config["focus"]))
	, padding(config["padding"].Integer())
	, config(config)
{
	setFont(WidgetLayout::font(config["font"], FONT_SMALL));
	setColor(WidgetLayout::color(config["color"], Colors::WHITE));
	// 基类构造时已经拿到焦点，那时还轮不到本类的 onFocusGot
	refreshDecoration();
}

void InkConnectInput::refreshDecoration()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & hint = config["placeholder"];
	if(hint.isStruct() && !hasFocus() && getText().empty())
		placeholder = std::make_shared<CLabel>(0, pos.h / 2, WidgetLayout::font(hint["font"], FONT_SMALL), ETextAlignment::CENTERLEFT,
			WidgetLayout::color(hint["color"], Colors::WHITE), hint["text"].String());
	else
		placeholder.reset();

	if(hasFocus())
		focusFrame = std::make_shared<CPicture>(focusImage, Point(-padding, 0), EImageBlitMode::COLORKEY);
	else
		focusFrame.reset();
	redraw();
}

void InkConnectInput::onFocusGot()
{
	CTextInput::onFocusGot();
	refreshDecoration();
}

void InkConnectInput::onFocusLost()
{
	CTextInput::onFocusLost();
	refreshDecoration();
}
