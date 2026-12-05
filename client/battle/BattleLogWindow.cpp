/*
 * BattleLogWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleLogWindow.h"

#include "BattleDesk.h"

#include "../GameEngine.h"
#include "../gui/Shortcut.h"
#include "../widgets/Buttons.h"
#include "../widgets/Slider.h"
#include "../widgets/WidgetLayout.h"
#include "../windows/CMessage.h"
#include "render/Canvas.h"
#include "render/EFont.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"

#include "../../lib/json/JsonNode.h"

namespace
{
const std::string ROUND_DASH = "—";

/// 卷轴里的轮次分隔是“— 第 N 轮 —”（翻译 cultivation.battleDesk.round）；大窗口两侧改画泥金线，字只留中间一段
std::string roundLabel(std::string text)
{
	boost::algorithm::trim(text);
	while(boost::algorithm::starts_with(text, ROUND_DASH))
	{
		text.erase(0, ROUND_DASH.size());
		boost::algorithm::trim_left(text);
	}
	while(boost::algorithm::ends_with(text, ROUND_DASH))
	{
		text.erase(text.size() - ROUND_DASH.size());
		boost::algorithm::trim_right(text);
	}
	return text;
}
}

BattleLogWindow::BattleLogWindow(const std::vector<std::string> & entries, const JsonNode & layout)
	: CWindowObject(0, ImagePath::fromJson(layout["background"]))
	, textArea(BattleDeskJson::rect(layout["text"]))
	, lineHeight(std::max<int>(1, layout["lineHeight"].Integer()))
	, ink(BattleDeskJson::color(layout["colors"]["ink"], ColorRGBA(46, 36, 28)))
	, gray(BattleDeskJson::color(layout["colors"]["gray"], ColorRGBA(118, 96, 72)))
	, rule(BattleDeskJson::color(layout["colors"]["rule"], ColorRGBA(176, 138, 66, 200)))
	, ruleInset(layout["ruleInset"].Integer())
	, ruleGap(layout["ruleGap"].Integer())
{
	OBJECT_CONSTRUCTION;

	// 和卷轴同一个认法：以“—”开头的是轮次分隔；其余按正文宽度折行（颜色标记跨行续上，见 CMessage::breakText）
	for(const auto & entry : entries)
	{
		if(boost::algorithm::starts_with(entry, ROUND_DASH))
		{
			lines.push_back({roundLabel(entry), true});
			continue;
		}
		for(auto & piece : CMessage::breakText(entry, textArea.w, FONT_SMALL))
			lines.push_back({std::move(piece), false});
	}
	const int total = static_cast<int>(lines.size());
	firstLine = std::max(0, total - capacity());

	const auto & sliderLayout = layout["slider"];
	const Point sliderAt = BattleDeskJson::point(sliderLayout["position"]);
	slider = std::make_shared<CSlider>(sliderAt, sliderLayout["length"].Integer(), [this](int to)
	{
		firstLine = to;
		redraw();
	}, capacity(), total, firstLine, Orientation::VERTICAL);
	WidgetLayout::applySliderSkin(slider, sliderLayout["skin"]);
	// 滚轮在正文区和滑条上都能翻（范围相对滑条）
	const Rect wheelArea(textArea.topLeft(), Point(sliderAt.x + slider->pos.w - textArea.x, textArea.h));
	slider->setScrollBounds(wheelArea + pos.topLeft() - slider->pos.topLeft());
	if(total <= capacity())
		slider->block(true);

	const auto & okLayout = layout["ok"];
	ok = std::make_shared<CButton>(BattleDeskJson::point(okLayout["position"]), AnimationPath::fromJson(okLayout["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_ACCEPT);
}

int BattleLogWindow::capacity() const
{
	return std::max(1, textArea.h / lineHeight);
}

void BattleLogWindow::showAll(Canvas & to)
{
	CWindowObject::showAll(to);
	showLines(to);
}

void BattleLogWindow::showLines(Canvas & to) const
{
	const Rect area = textArea + pos.topLeft();
	CanvasClipRectGuard guard(to, area);
	const auto & font = ENGINE->renderHandler().loadFont(FONT_SMALL);
	const int last = std::min(static_cast<int>(lines.size()), firstLine + capacity());
	for(int i = firstLine; i < last; i++)
	{
		const auto & line = lines[i];
		const int y = area.y + (i - firstLine) * lineHeight + lineHeight / 2;
		if(!line.round)
		{
			BattleDeskDraw::richTextLeftCentered(to, Point(area.x, y), FONT_SMALL, ink, line.text);
			continue;
		}
		// 轮次分隔：字居中淡墨，两侧各一道泥金细线
		const int middle = area.x + area.w / 2;
		const int half = static_cast<int>(font->getStringWidth(line.text)) / 2;
		to.drawText(Point(middle, y), FONT_SMALL, gray, ETextAlignment::CENTER, line.text);
		const int leftFrom = area.x + ruleInset;
		const int leftTo = middle - half - ruleGap;
		const int rightFrom = middle + half + ruleGap;
		const int rightTo = area.x + area.w - ruleInset;
		if(leftTo > leftFrom)
			to.drawColorBlended(Rect(leftFrom, y, leftTo - leftFrom, 1), rule);
		if(rightTo > rightFrom)
			to.drawColorBlended(Rect(rightFrom, y, rightTo - rightFrom, 1), rule);
	}
}
