/*
 * TextControls.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "TextControls.h"

#include "Slider.h"
#include "Images.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../windows/CMessage.h"
#include "../windows/InfoWindows.h"
#include "../adventureMap/CInGameConsole.h"
#include "events/InputHandler.h"
#include "render/Canvas.h"
#include "render/Graphics.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"

#include "../../lib/texts/TextOperations.h"

#ifdef VCMI_ANDROID
#include "lib/CAndroidVMHelper.h"
#endif

std::string CLabel::visibleText()
{
	return text;
}

void CLabel::showAll(Canvas & to)
{
	CIntObject::showAll(to);

	if(!visibleText().empty())
		blitLine(to, pos, visibleText());

}

CLabel::CLabel(int x, int y, EFonts Font, ETextAlignment Align, const ColorRGBA & Color, const std::string & Text, int maxWidth)
	: CTextContainer(Align, Font, Color), text(Text), maxWidth(maxWidth)
{
	setRedrawParent(true);
	autoRedraw = true;
	pos.x += x;
	pos.y += y;
	pos.w = pos.h = 0;

	trimText();

	if(alignment == ETextAlignment::TOPLEFT) // causes issues for MIDDLE
	{
		const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
		pos.w = fontPtr->getStringWidth(visibleText().c_str());
		pos.h = fontPtr->getLineHeight();
	}
}

Point CLabel::getBorderSize()
{
	return Point(0, 0);
}

std::string CLabel::getText()
{
	return text;
}

void CLabel::setAutoRedraw(bool value)
{
	autoRedraw = value;
}

void CLabel::setText(const std::string & Txt)
{
	assert(TextOperations::isValidUnicodeString(Txt));

	text = Txt;
	
	trimText();

	if(autoRedraw)
	{
		if(background || !parent)
			redraw();
		else
			parent->redraw();
	}
}

void CLabel::clear()
{
	text.clear();

	if(autoRedraw)
	{
		if(background || !parent)
			redraw();
		else
			parent->redraw();
	}
}

void CLabel::setMaxWidth(int width)
{
	maxWidth = width;
}

void CLabel::trimText()
{
	if(maxWidth > 0)
	{
		const auto & fontPtr = ENGINE->renderHandler().loadFont(font);

		while (fontPtr->getStringWidth(visibleText().c_str()) > maxWidth)
			TextOperations::trimRightUnicode(text);
	}
}

void CLabel::setColor(const ColorRGBA & Color)
{
	color = Color;
	if(autoRedraw)
	{
		if(background || !parent)
			redraw();
		else
			parent->redraw();
	}
}

size_t CLabel::getWidth()
{
	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
	return fontPtr->getStringWidth(visibleText());
}

CMultiLineLabel::CMultiLineLabel(Rect position, EFonts Font, ETextAlignment Align, const ColorRGBA & Color, const std::string & Text) :
	CLabel(position.x, position.y, Font, Align, Color, Text),
	visibleSize(0, 0, position.w, position.h)
{
	pos.w = position.w;
	pos.h = position.h;
	splitText(Text, true);
}

void CMultiLineLabel::setVisibleSize(Rect visibleSize, bool redrawElement)
{
	this->visibleSize = visibleSize;
	if(redrawElement)
		redraw();
}

void CMultiLineLabel::scrollTextBy(int distance)
{
	scrollTextTo(visibleSize.y + distance);
}

void CMultiLineLabel::scrollTextTo(int distance, bool redrawAfterScroll)
{
	Rect size = visibleSize;
	size.y = distance;
	setVisibleSize(size, redrawAfterScroll);
}

void CMultiLineLabel::setText(const std::string & Txt)
{
	splitText(Txt, false); //setText used below can handle redraw
	CLabel::setText(Txt);
}

std::vector<std::string> CMultiLineLabel::getLines()
{
	return lines;
}

const std::string delimiters = "{}";

namespace
{
/// 一行字里颜色相同的一段
struct TextPiece
{
	std::string text;
	bool highlighted = false;        // 在 {} 里
	std::optional<ColorRGBA> color;  // {#RRGGBB|字} 指定的颜色，没写时用标签的高亮色
};

/// 按 {高亮}、{#RRGGBB|指定颜色} 拆成几段，标记本身去掉
std::vector<TextPiece> splitMarkup(const std::string & text)
{
	std::vector<TextPiece> pieces;
	bool highlighted = false;
	for(size_t begin = 0; begin <= text.size(); highlighted = !highlighted)
	{
		const size_t end = std::min(text.find(delimiters[highlighted ? 1 : 0], begin), text.size());
		TextPiece piece{text.substr(begin, end - begin), highlighted, std::nullopt};
		const size_t bar = highlighted ? piece.text.find('|') : std::string::npos;
		if(bar != std::string::npos)
		{
			piece.color = Colors::parseColor(piece.text.substr(0, bar));
			if(piece.color)
				piece.text.erase(0, bar + 1);
		}
		if(!piece.text.empty())
			pieces.push_back(std::move(piece));
		begin = end + 1;
	}
	return pieces;
}

std::string printedText(const std::vector<TextPiece> & pieces)
{
	std::string result;
	for(const auto & piece : pieces)
		result += piece.text;
	return result;
}
}

int CTextContainer::getDelimitersWidth(EFonts font, std::string text)
{
	// 量整行去掉标记前后的宽度差。标记拆开单独量再减会多减（字距、取整），一行标记越多差得越远
	const auto f = ENGINE->renderHandler().loadFont(font);
	return static_cast<int>(f->getStringWidth(text)) - static_cast<int>(f->getStringWidth(printedText(splitMarkup(text))));
}

void CTextContainer::blitLine(Canvas & to, Rect destRect, std::string what)
{
	const auto f = ENGINE->renderHandler().loadFont(font);
	Point where = destRect.topLeft();

	const auto pieces = splitMarkup(what);
	const int printedWidth = static_cast<int>(f->getStringWidth(printedText(pieces)));

	// input is rect in which given text should be placed
	// calculate proper position for top-left corner of the text

	if(alignment == ETextAlignment::TOPLEFT || alignment == ETextAlignment::CENTERLEFT  || alignment == ETextAlignment::BOTTOMLEFT)
		where.x += getBorderSize().x;

	if(alignment == ETextAlignment::CENTER || alignment == ETextAlignment::TOPCENTER || alignment == ETextAlignment::BOTTOMCENTER)
		where.x += (destRect.w - printedWidth) / 2;

	if(alignment == ETextAlignment::TOPRIGHT || alignment == ETextAlignment::BOTTOMRIGHT || alignment == ETextAlignment::CENTERRIGHT)
		where.x += getBorderSize().x + destRect.w - printedWidth;

	if(alignment == ETextAlignment::TOPLEFT || alignment == ETextAlignment::TOPCENTER || alignment == ETextAlignment::TOPRIGHT)
		where.y += getBorderSize().y;

	if(alignment == ETextAlignment::CENTERLEFT || alignment == ETextAlignment::CENTER || alignment == ETextAlignment::CENTERRIGHT)
		where.y += (destRect.h - static_cast<int>(f->getLineHeight())) / 2;

	if(alignment == ETextAlignment::BOTTOMLEFT || alignment == ETextAlignment::BOTTOMCENTER || alignment == ETextAlignment::BOTTOMRIGHT)
		where.y += getBorderSize().y + destRect.h - static_cast<int>(f->getLineHeight());

	// 每段的起点按前面已画的整串字量，逐段累加会攒下取整误差，行尾就超出断行时算的宽度
	std::string printed;
	for(const auto & piece : pieces)
	{
		const Point at = where + Point(static_cast<int>(f->getStringWidth(printed)), 0);
		to.drawText(at, font, piece.highlighted ? piece.color.value_or(highlightColor) : color, ETextAlignment::TOPLEFT, piece.text);
		printed += piece.text;
	}
}

CTextContainer::CTextContainer(ETextAlignment alignment, EFonts font, ColorRGBA color) :
	alignment(alignment),
	font(font),
	color(color)
{
}

void CMultiLineLabel::showAll(Canvas & to)
{
	CIntObject::showAll(to);

	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);

	// calculate which lines should be visible
	int totalLines = static_cast<int>(lines.size());
	int beginLine = visibleSize.y;
	int endLine = getTextLocation().h + visibleSize.y;

	if(beginLine < 0)
		beginLine = 0;
	else
		beginLine /= fontPtr->getLineHeight();

	if(endLine < 0)
		endLine = 0;
	else
		endLine /= fontPtr->getLineHeight();
	endLine++;

	// and where they should be displayed
	Point lineStart = getTextLocation().topLeft() - visibleSize + Point(0, beginLine * fontPtr->getLineHeight());
	Point lineSize = Point(getTextLocation().w, fontPtr->getLineHeight());

	CanvasClipRectGuard guard(to, getTextLocation());

	for(int i = beginLine; i < std::min(totalLines, endLine); i++)
	{
		if(!lines[i].empty()) //non-empty line
			blitLine(to, Rect(lineStart, lineSize), lines[i]);

		lineStart.y += fontPtr->getLineHeight();
	}
}

void CMultiLineLabel::splitText(const std::string & Txt, bool redrawAfter)
{
	lines.clear();

	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
	int lineHeight = fontPtr->getLineHeight();

	lines = CMessage::breakText(Txt, pos.w, font);

	textSize.y = lineHeight * (int)lines.size();
	textSize.x = 0;
	for(const std::string & line : lines)
		vstd::amax(textSize.x, static_cast<int>(fontPtr->getStringWidth(line)) - getDelimitersWidth(font, line)); // 高亮标记不画出来，不算宽度
	if(redrawAfter)
		redraw();
}

Rect CMultiLineLabel::getTextLocation()
{
	// this method is needed for vertical alignment alignment of text
	// when height of available text is smaller than height of widget
	// in this case - we should add proper offset to display text at required position
	if(pos.h <= textSize.y)
		return pos;

	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
	Point textSizeComputed(pos.w, fontPtr->getLineHeight() * lines.size()); //FIXME: how is this different from textSize member?
	Point textOffset(pos.w - textSizeComputed.x, pos.h - textSizeComputed.y);

	switch(alignment)
	{
	case ETextAlignment::TOPLEFT:      return Rect(pos.topLeft(), textSizeComputed);
	case ETextAlignment::TOPCENTER:    return Rect(pos.topLeft(), textSizeComputed);
	case ETextAlignment::CENTER:       return Rect(pos.topLeft() + textOffset / 2, textSizeComputed);
	case ETextAlignment::CENTERLEFT:   return Rect(pos.topLeft() + Point(0, textOffset.y / 2), textSizeComputed);
	case ETextAlignment::CENTERRIGHT:  return Rect(pos.topLeft() + Point(textOffset.x, textOffset.y / 2), textSizeComputed);
	case ETextAlignment::BOTTOMRIGHT:  return Rect(pos.topLeft() + textOffset, textSizeComputed);
	case ETextAlignment::BOTTOMCENTER: return Rect(pos.topLeft() + Point(textOffset.x / 2, textOffset.y), textSizeComputed);
	case ETextAlignment::TOPRIGHT:     return Rect(pos.topLeft() + Point(textOffset.x, 0), textSizeComputed);
	case ETextAlignment::BOTTOMLEFT:   return Rect(pos.topLeft() + Point(0, textOffset.y), textSizeComputed);
	}
	assert(0);
	return Rect();
}

CLabelGroup::CLabelGroup(EFonts Font, ETextAlignment Align, const ColorRGBA & Color)
	: font(Font), align(Align), color(Color)
{
}

void CLabelGroup::add(int x, int y, const std::string & text)
{
	OBJECT_CONSTRUCTION;
	labels.push_back(std::make_shared<CLabel>(x, y, font, align, color, text));
}

size_t CLabelGroup::currentSize() const
{
	return labels.size();
}

CTextBox::CTextBox(std::string Text, const Rect & rect, int SliderStyle, EFonts Font, ETextAlignment Align, const ColorRGBA & Color) :
	sliderStyle(SliderStyle),
	slider(nullptr)
{
	OBJECT_CONSTRUCTION;
	label = std::make_shared<CMultiLineLabel>(rect, Font, Align, Color);

	setRedrawParent(true);
	pos.x += rect.x;
	pos.y += rect.y;
	pos.h = rect.h;
	pos.w = rect.w;

	assert(pos.w >= 40); //we need some space
	setText(Text);
}

void CTextBox::sliderMoved(int to)
{
	label->scrollTextTo(to);
}

void CTextBox::trimToFit()
{
	if (slider)
		return;

	pos.w = label->textSize.x;
	pos.h = label->textSize.y;
	label->pos.w = label->textSize.x;
	label->pos.h = label->textSize.y;
}

void CTextBox::resize(Point newSize)
{
	pos.w = newSize.x;
	pos.h = newSize.y;
	label->pos.w = pos.w;
	label->pos.h = pos.h;

	slider.reset();
	setText(label->getText()); // force refresh
}

void CTextBox::setText(const std::string & text)
{
	label->pos.w = pos.w; // reset to default before textSize.y check
	label->setText(text);
	if(label->textSize.y <= label->pos.h && slider)
	{
		// slider is no longer needed
		slider.reset();
		label->scrollTextTo(0);
	}
	else if(slider)
	{
		// decrease width again if slider still used
		label->pos.w = pos.w - 16;
		assert(label->pos.w > 0);
		label->setText(text);
		slider->setAmount(label->textSize.y);
	}
	else if(label->textSize.y > label->pos.h)
	{
		// create slider and update widget
		label->pos.w = pos.w - 16;
		assert(label->pos.w > 0);
		label->setText(text);
		const auto & fontPtr = ENGINE->renderHandler().loadFont(label->font);

		OBJECT_CONSTRUCTION;
		slider = std::make_shared<CSlider>(Point(pos.w - 16, 0), pos.h, std::bind(&CTextBox::sliderMoved, this, _1),
			label->pos.h, label->textSize.y, 0, Orientation::VERTICAL, CSlider::EStyle(sliderStyle));
		slider->setScrollStep(fontPtr->getLineHeight());
		slider->setPanningStep(1);
		slider->setInertiaEnabled(true);
		slider->setScrollBounds(pos - slider->pos.topLeft());
		// The redraw triggered by label->setText() above fired before the slider
		// was created, so the slider would not appear until the next interaction.
		// Force a redraw now that the slider exists.
		redraw();
	}
}

void CGStatusBar::setEnteringMode(bool on)
{
	consoleText.clear();

	if (on)
	{
		//assert(enteringText == false);
		alignment = ETextAlignment::TOPLEFT;
		ENGINE->input().startTextInput(pos);
		setText(consoleText);
	}
	else
	{
		//assert(enteringText == true);
		alignment = defaultAlignment;
		ENGINE->input().stopTextInput();
		setText(hoverText);
	}
	enteringText = on;
}

void CGStatusBar::setEnteredText(const std::string & text)
{
	assert(enteringText == true);
	consoleText = text;
	setText(text);
}

void CGStatusBar::write(const std::string & Text)
{
	hoverText = Text;

	if (enteringText == false)
		setText(hoverText);
}

void CGStatusBar::clearIfMatching(const std::string & Text)
{
	if (hoverText == Text)
		clear();
}

void CGStatusBar::clear()
{
	write({});
}

CGStatusBar::CGStatusBar(std::shared_ptr<CIntObject> background_, EFonts Font, ETextAlignment Align, const ColorRGBA & Color)
	: CLabel(background_->pos.x, background_->pos.y, Font, Align, Color, "", background_->pos.w)
	, enteringText(false)
	, defaultAlignment(Align)
{
	addUsedEvents(LCLICK);

	background = background_;
	addChild(background.get());
	pos = background->pos;
	getBorderSize();
	autoRedraw = false;
}

CGStatusBar::CGStatusBar(int x, int y)
	: CLabel(x, y, FONT_SMALL, ETextAlignment::CENTER)
	, enteringText(false)
	, defaultAlignment(ETextAlignment::CENTER)
{
	 // without background
	addUsedEvents(LCLICK);
}

CGStatusBar::CGStatusBar(int x, int y, const ImagePath & name, int maxw)
	: CLabel(x, y, FONT_SMALL, ETextAlignment::CENTER)
	, enteringText(false)
	, defaultAlignment(ETextAlignment::CENTER)
{
	addUsedEvents(LCLICK);

	OBJECT_CONSTRUCTION;

	auto backgroundImage = std::make_shared<CPicture>(name);
	background = backgroundImage;
	pos = background->pos;

	if((unsigned)maxw < (unsigned)pos.w) //(insigned)-1 > than any correct value of pos.w
	{
		//execution of this block when maxw is incorrect breaks text centralization (issue #3151)
		vstd::amin(pos.w, maxw);
		backgroundImage->srcRect = Rect(0, 0, maxw, pos.h);
	}
	autoRedraw = false;
}

CGStatusBar::~CGStatusBar()
{
	assert(ENGINE->statusbar().get() != this);
}

void CGStatusBar::show(Canvas & to)
{
	showAll(to);
}

void CGStatusBar::clickPressed(const Point & cursorPosition)
{
	if(GAME->interface() && GAME->interface()->cingconsole->isActive())
		GAME->interface()->cingconsole->startEnteringText();
}

void CGStatusBar::activate()
{
	ENGINE->setStatusbar(shared_from_this());
	CIntObject::activate();
}

void CGStatusBar::deactivate()
{
	ENGINE->setStatusbar(nullptr);

	if (enteringText)
		GAME->interface()->cingconsole->endEnteringText(false);

	CIntObject::deactivate();
}

Point CGStatusBar::getBorderSize()
{
	//Width of borders where text should not be printed
	static const Point borderSize(5, 1);

	switch(alignment)
	{
	case ETextAlignment::TOPLEFT:     return Point(borderSize.x, borderSize.y);
	case ETextAlignment::TOPCENTER:   return Point(pos.w / 2, borderSize.y);
	case ETextAlignment::CENTER:      return Point(pos.w / 2, pos.h / 2);
	case ETextAlignment::BOTTOMRIGHT: return Point(pos.w - borderSize.x, pos.h - borderSize.y);
	// 布局 JSON 可把状态栏改成靠左/靠右（竖直居中）：左右各留 borderSize.x 的边。
	// blitLine 对靠右对齐是“加上边距再加宽度减字宽”，所以靠右时边距取负
	case ETextAlignment::CENTERLEFT:  return Point(borderSize.x, 0);
	case ETextAlignment::CENTERRIGHT: return Point(-borderSize.x, 0);
	case ETextAlignment::TOPRIGHT:    return Point(-borderSize.x, borderSize.y);
	}
	assert(0);
	return Point();
}
