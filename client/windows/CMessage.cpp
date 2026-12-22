/*
 * CMessage.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "CMessage.h"

#include "../GameEngine.h"
#include "../gui/WindowHandler.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/Graphics.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/Images.h"
#include "../widgets/Slider.h"
#include "../widgets/TextControls.h"
#include "InfoWindows.h"

#include "../../lib/texts/TextOperations.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"
#include "../widgets/WidgetLayout.h"

constexpr int RIGHT_CLICK_POPUP_MIN_SIZE = 100;
constexpr int RIGHT_CLICK_POPUP_MAX_HEIGHT_TEXTONLY = 450;
constexpr int SIDE_MARGIN = 11;
constexpr int TOP_MARGIN = 20;
constexpr int BOTTOM_MARGIN = 16;
constexpr int INTERVAL_BETWEEN_BUTTONS = 18;
constexpr int INTERVAL_BETWEEN_TEXT_AND_BUTTONS = 24;
/// 左图右文的右键小框：图、字离内容区左右边和彼此的间隔
constexpr int SIDE_POPUP_MARGIN = 16;
constexpr int SIDE_POPUP_INTERVAL = 18;
/// 题签牌两端至少离内容区左右边这么远
constexpr int HEADER_SIDE_MARGIN = 14;

static std::array<std::shared_ptr<CAnimation>, PlayerColor::PLAYER_LIMIT_I> dialogBorders;
static std::array<std::vector<std::shared_ptr<IImage>>, PlayerColor::PLAYER_LIMIT_I> piecesOfBox;
/// 信息弹窗外观：说明窗与右键浮窗各一份，第一次用到时读；dispose 时释放（边框图要在渲染器关掉前放掉）
static std::optional<InfoWindowStyle> dialogStyleCache;
static std::optional<InfoWindowStyle> popupStyleCache;
/// 按文件名读的外观（namedStyle），同样 dispose 时释放
static std::map<std::string, InfoWindowStyle> namedStyleCache;

namespace
{
ColorRGBA readStyleColor(const JsonNode & node, const ColorRGBA & fallback)
{
	if(node.isString())
		return Colors::parseColor(node.String()).value_or(fallback);
	if(node.isVector() && node.Vector().size() >= 3)
	{
		const auto & v = node.Vector();
		return ColorRGBA(v[0].Integer(), v[1].Integer(), v[2].Integer(), v.size() > 3 ? v[3].Integer() : 255);
	}
	return fallback;
}

InfoWindowStyle loadInfoWindowStyle(const std::string & file)
{
	InfoWindowStyle style;
	const JsonPath path = JsonPath::builtin(file);
	if(!CResourceHandler::get()->existsResource(path))
		return style;

	const JsonNode config(path);
	style.custom = true;
	if(!config["background"].isNull())
		style.background = ImagePath::fromJson(config["background"]);
	const JsonNode & margins = config["borderMargins"];
	if(!margins.isNull())
	{
		style.marginLeft = margins["left"].Integer();
		style.marginTop = margins["top"].Integer();
		style.marginRight = margins["right"].Integer();
		style.marginBottom = margins["bottom"].Integer();
	}
	style.borderOverlap = config["borderOverlap"].Integer();
	style.textColor = readStyleColor(config["textColor"], style.textColor);
	style.highlightColor = readStyleColor(config["highlightColor"], style.highlightColor);
	style.nameTint = config["nameTint"].String();
	style.backgroundBleed = config["backgroundBleed"].Integer();
	style.backgroundStretch = config["backgroundStretch"].Bool();
	style.sidePopup = config["sidePopup"].Bool();
	if(!config["selectionColor"].isNull())
		style.selectionColor = readStyleColor(config["selectionColor"], Colors::BRIGHT_YELLOW);

	const JsonNode & component = config["component"];
	if(component.isStruct())
	{
		style.componentFill = readStyleColor(component["fill"], Colors::TRANSPARENCY);
		style.componentBorder = readStyleColor(component["border"], style.componentBorder);
		style.componentPad = component["pad"].Integer();
	}

	const JsonNode & header = config["header"];
	if(header.isStruct() && header["inline"].Bool())
	{
		style.headerInline = true;
		style.headerFont = WidgetLayout::font(header["font"], FONT_MEDIUM);
		style.headerOffset = Point(header["x"].Integer(), header["y"].Integer());
		style.headerHeight = header["height"].Integer();
		style.headerColor = readStyleColor(header["color"], style.headerColor);
		style.headerSpaced = header["spaced"].Bool();
	}
	else if(header.isStruct())
	{
		auto plates = ENGINE->renderHandler().loadAnimation(AnimationPath::fromJson(header["image"]), EImageBlitMode::COLORKEY);
		for(int j = 0; j < plates->size(0); j++)
			style.headerPlates.push_back(plates->getImage(j, 0));
		style.headerY = header["y"].Integer();
		style.headerPadding = header["padding"].Integer();
		style.headerSpaced = header["spaced"].Bool();
		style.headerColor = readStyleColor(header["color"], style.headerColor);
	}

	if(config["buttons"].isStruct())
		for(const auto & [original, replacement] : config["buttons"].Struct())
			style.buttons[AnimationPath::builtin(original).getName()] = AnimationPath::fromJson(replacement);

	auto border = ENGINE->renderHandler().loadAnimation(AnimationPath::fromJson(config["border"]), EImageBlitMode::COLORKEY);
	for(int j = 0; j < border->size(0); j++)
		style.pieces.push_back(border->getImage(j, 0));
	if(style.pieces.size() < 8)
	{
		logGlobal->error("%s: border needs 8 frames, got %d", file, style.pieces.size());
		style.pieces.clear();
	}
	return style;
}
}

AnimationPath InfoWindowStyle::replaceButton(const AnimationPath & original) const
{
	auto it = buttons.find(original.getName());
	return it == buttons.end() ? original : it->second;
}

int InfoWindowStyle::headerPlateFor(const std::string & title) const
{
	if(headerInline)
		return ENGINE->renderHandler().loadFont(headerFont)->getStringWidth(title) <= 520 ? 0 : -1;
	const int needed = ENGINE->renderHandler().loadFont(FONT_MEDIUM)->getStringWidth(title) + 2 * headerPadding;
	for(size_t i = 0; i < headerPlates.size(); ++i)
		if(headerPlates[i]->width() >= needed)
			return static_cast<int>(i);
	return -1;
}

int InfoWindowStyle::screenMargin(bool withHeader) const
{
	int result = 10;
	if(custom)
		result = std::max({result, marginLeft, marginTop, marginRight, marginBottom});
	if(withHeader)
		vstd::amax(result, -headerY);
	return result;
}

const InfoWindowStyle & CMessage::dialogStyle()
{
	if(!dialogStyleCache)
		dialogStyleCache = loadInfoWindowStyle("config/widgets/infoWindow.json");
	return *dialogStyleCache;
}

const InfoWindowStyle & CMessage::namedStyle(const std::string & file)
{
	auto it = namedStyleCache.find(file);
	if(it == namedStyleCache.end())
		it = namedStyleCache.emplace(file, loadInfoWindowStyle(file)).first;
	return it->second;
}

const InfoWindowStyle & CMessage::popupStyle()
{
	if(!popupStyleCache)
		popupStyleCache = loadInfoWindowStyle("config/widgets/popupWindow.json");
	return popupStyleCache->custom ? *popupStyleCache : dialogStyle();
}

void CMessage::init()
{
	for(int i = 0; i < PlayerColor::PLAYER_LIMIT_I; i++)
	{
		dialogBorders[i] = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("DIALGBOX"), EImageBlitMode::COLORKEY);

		for(int j = 0; j < dialogBorders[i]->size(0); j++)
		{
			auto image = dialogBorders[i]->getImage(j, 0);
			//assume blue color initially
			if(i != 1)
				image->playerColored(PlayerColor(i));
			piecesOfBox[i].push_back(image);
		}
	}
}

void CMessage::dispose()
{
	for(auto & item : dialogBorders)
		item.reset();

	// each image is also cached here in its own right, not only inside its animation above
	for(auto & item : piecesOfBox)
		item.clear();
	dialogStyleCache.reset();
	popupStyleCache.reset();
	namedStyleCache.clear();
}

namespace
{
/// text 里 offset 字节处是不是一个可以逐字断行的字：汉字、假名、全角标点。谚文按空格断词，不算在内
bool isIdeographAt(std::string_view text, size_t offset)
{
	if(offset >= text.size())
		return false;
	const ui8 lead = static_cast<ui8>(text[offset]);
	return (lead >= 0xE3 && lead <= 0xE9) || lead == 0xEF || lead == 0xF0;
}

/// text 里 offset 处的空格是不是夹在数字和量词中间（“1 回合”“2 格”），这种空格不断行
bool isUnitSpace(std::string_view text, size_t offset)
{
	return offset > 0 && offset < text.size() && text[offset] == ' '
		&& std::isdigit(static_cast<unsigned char>(text[offset - 1])) && isIdeographAt(text, offset + 1);
}

/// 逐字断行（中日韩没有空格可断）时，printable 里 offset 字节处这道字缝能不能断：
/// 不拆开一串数字 / 拉丁字母（“1360”不会断成“13”“60”），不拆开数字和量词，行首不放句读等收尾标点和名字里的间隔号
bool canBreakBetweenSymbols(const std::string & printable, size_t offset)
{
	if(offset == 0 || offset >= printable.size())
		return true;

	if(isUnitSpace(printable, offset) || isUnitSpace(printable, offset - 1))
		return false;

	size_t previous = offset - 1;
	while(previous > 0 && (static_cast<ui8>(printable[previous]) & 0xC0) == 0x80)
		previous--;
	const std::string_view before = std::string_view(printable).substr(previous, offset - previous);
	const std::string_view after = std::string_view(printable).substr(offset, TextOperations::getUnicodeCharacterSize(printable[offset]));

	static const std::array<std::string_view, 22> closing = {
		"。", "，", "、", "；", "：", "？", "！", "）", "」", "』", "】", "》", "〉", "”", "’", "…", "·", "・",
		".", ",", ";", ":"
	};
	if(std::find(closing.begin(), closing.end(), after) != closing.end())
		return false;

	const auto isAsciiWordSymbol = [](std::string_view symbol)
	{
		return symbol.size() == 1 && std::isalnum(static_cast<unsigned char>(symbol[0]));
	};
	// 正负号跟着后面的数字走（“+20%”不会断成“+”“20%”）
	const bool signedNumber = (before == "+" || before == "-") && after.size() == 1 && std::isdigit(static_cast<unsigned char>(after[0]));
	return !signedNumber && !(isAsciiWordSymbol(before) && isAsciiWordSymbol(after));
}

/// 中文里夹着空格（“需灵石 1400”）时，printable 里 offset 字节处是不是一道两边都不挨空格、至少一边是汉字的可断字缝
bool canBreakAtIdeograph(const std::string & printable, size_t offset)
{
	if(offset == 0 || offset >= printable.size() || printable[offset] == ' ' || printable[offset - 1] == ' ')
		return false;

	size_t previous = offset - 1;
	while(previous > 0 && (static_cast<ui8>(printable[previous]) & 0xC0) == 0x80)
		previous--;
	return (isIdeographAt(printable, previous) || isIdeographAt(printable, offset)) && canBreakBetweenSymbols(printable, offset);
}
}

/// State of line breaking after some symbols of the text were consumed
struct BreakTextStep
{
	size_t textPos = 0; // position in text after this step
	size_t printableSize = 0; // size of printable part of the line after this step
	size_t symbolSize = 0; // width of last consumed character, in bytes
	size_t wordBreak = std::string::npos; // last position for line break (last space character)
	bool opened = false; // set to true when opening brace is found
	bool wordBreakOpened = false; // formatting state at last possible line break
	std::string_view color; // color found
	std::string_view wordBreakColor;
};

std::vector<std::string> CMessage::breakText(std::string text, size_t maxLineWidth, EFonts font)
{
	assert(maxLineWidth != 0);
	if(maxLineWidth == 0)
		return {text};

	std::vector<std::string> ret;

	boost::algorithm::trim_right_if(text, boost::algorithm::is_any_of(std::string(" ")));

	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);

	std::vector<BreakTextStep> steps;
	std::string printableString;

	// each iteration generates one output line
	while(text.length())
	{
		steps.assign(1, BreakTextStep());
		printableString.clear();

		// consumes symbols of the line until `count` steps are known or end of line is reached
		const auto scanUntil = [&](size_t count)
		{
			while(steps.size() <= count && steps.back().textPos < text.length() && text[steps.back().textPos] != 0x0a)
			{
				BreakTextStep step = steps.back();
				size_t currPos = step.textPos;
				step.symbolSize = TextOperations::getUnicodeCharacterSize(text[currPos]);

				// candidate for line break
				if(ui8(text[currPos]) <= ui8(' ') && !isUnitSpace(text, currPos))
				{
					step.wordBreak = currPos;
					step.wordBreakOpened = step.opened;
					step.wordBreakColor = step.color;
				}

				/* We don't count braces in string length. */
				if(text[currPos] == '{')
				{
					step.opened = true;

					// color is given as "{color|text}"
					size_t colorEnd = text.find_first_of("|\r\n", currPos + 1);
					if(colorEnd != std::string::npos && text[colorEnd] == '|')
					{
						std::string_view colorText = std::string_view(text).substr(currPos + 1, colorEnd - currPos - 1);
						if(Colors::parseColor(std::string(colorText)))
						{
							step.color = std::string_view(text).substr(currPos + 1, colorText.length() + 1);
							currPos += colorText.length() + 1;
						}
					}
				}
				else if(text[currPos] == '}')
				{
					step.opened = false;
					step.color = {};
				}
				else
					printableString.append(text.data() + currPos, step.symbolSize);

				step.textPos = currPos + step.symbolSize;
				step.printableSize = printableString.size();
				steps.push_back(step);
			}
		};

		const auto isTooLong = [&](size_t stepIndex)
		{
			return fontPtr->getStringWidth(std::string_view(printableString).substr(0, steps[stepIndex].printableSize)) > maxLineWidth;
		};

		// Line ends at the first step that is too long, or at the end of line if everything fits.
		// Width only grows with every symbol, so that step is searched for instead of measuring after every symbol
		size_t fitting = 0;
		size_t lineEnd = 0;
		for(size_t probe = 16; ; probe *= 2)
		{
			scanUntil(probe);
			lineEnd = std::min(probe, steps.size() - 1);

			if(isTooLong(lineEnd))
			{
				while(fitting + 1 < lineEnd)
				{
					size_t middle = (fitting + lineEnd) / 2;
					if(isTooLong(middle))
						lineEnd = middle;
					else
						fitting = middle;
				}
				break;
			}

			fitting = lineEnd;
			if(lineEnd < probe)
				break;
		}

		const BreakTextStep & last = steps[lineEnd];
		ui32 currPos = last.textPos;
		bool opened = last.opened;
		std::string color(last.color);
		const bool tooLong = lineEnd != fitting;

		// not all line has been processed - it turned out to be too long, so erase everything after last word break
		// if string consists from a single word (or this is Chinese/Korean) - erase only last symbol to bring line back to allowed length
		if(tooLong && (text[currPos] != 0x0a))
		{
			// 最后一个空格后面若还有能断的汉字字缝就断在那里：中文夹数字时退回空格断，行会短一大截，数字还和前后的字拆开
			size_t ideographStep = last.wordBreak != std::string::npos ? lineEnd - 1 : 0;
			while(ideographStep > 0 && steps[ideographStep].textPos > last.wordBreak && !canBreakAtIdeograph(printableString, steps[ideographStep].printableSize))
				ideographStep--;

			if(ideographStep > 0 && steps[ideographStep].textPos > last.wordBreak)
			{
				currPos = steps[ideographStep].textPos;
				opened = steps[ideographStep].opened;
				color = steps[ideographStep].color;
			}
			else if(last.wordBreak != std::string::npos)
			{
				currPos = last.wordBreak;
				opened = last.wordBreakOpened;
				color = last.wordBreakColor;
			}
			else
			{
				// 逐字断：从放得下的最后一个字往前找能断的字缝（见 canBreakBetweenSymbols），行里至少留一个字；找不到照原样在最后一个字后断
				size_t breakStep = lineEnd - 1;
				while(breakStep > 1 && steps[breakStep - 1].printableSize > 0 && !canBreakBetweenSymbols(printableString, steps[breakStep].printableSize))
					breakStep--;

				if(canBreakBetweenSymbols(printableString, steps[breakStep].printableSize))
				{
					currPos = steps[breakStep].textPos;
					opened = steps[breakStep].opened;
					color = steps[breakStep].color;
				}
				else
					currPos -= last.symbolSize;
			}
		}

		//non-blank line
		if(currPos != 0)
		{
			ret.push_back(text.substr(0, currPos));

			if(opened)
				/* Close the brace for the current line. */
				ret.back() += '}';

			text.erase(0, currPos);
		}
		else if(text[currPos] == 0x0a)
		{
			ret.push_back(""); //add empty string, no extra actions needed
		}

		if(text.length() != 0 && text[0] == 0x0a)
		{
			/* Remove LF */
			text.erase(0, 1);
		}
		else
		{
			// trim only if line does not starts with LF
			// FIXME: necessary? All lines will be trimmed before returning anyway
			boost::algorithm::trim_left_if(
				text,
				[](char c)
				{
					return static_cast<unsigned char>(c) <= static_cast<unsigned char>(' ');
				}
			);
		}

		if(opened)
		{
			/* Add an opening brace for the next line. */
			if(text.length() != 0)
				text.insert(0, "{" + color);
		}
	}

	/* Trim whitespaces of every line. */
	for(auto & elem : ret)
		boost::algorithm::trim(elem);

	return ret;
}

std::string CMessage::guessHeader(const std::string & msg)
{
	size_t begin = 0;
	std::string delimiters = "{}";
	size_t start = msg.find_first_of(delimiters[0], begin);
	size_t end = msg.find_first_of(delimiters[1], start);
	if(start > msg.size() || end > msg.size())
		return "";
	return msg.substr(begin, end);
}

int CMessage::guessHeight(const std::string & txt, int width, EFonts font)
{
	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
	const auto lines = CMessage::breakText(txt, width, font);
	size_t lineHeight = fontPtr->getLineHeight();
	return lineHeight * lines.size();
}

int CMessage::getEstimatedComponentHeight(int numComps)
{
	if(numComps > 8) //Bigger than 8 components - return invalid value
		return std::numeric_limits<int>::max();
	if(numComps > 2)
		return 160; // 32px * 1 row + 20 to offset
	if(numComps > 0)
		return 118; // 118 px to offset
	return 0;
}

void CMessage::drawIWindow(CInfoWindow * ret, std::string text, PlayerColor player)
{
	// possible sizes of text boxes section of window
	// game should pick smallest one that can fit text without slider
	// or, if not possible - pick last one and use slider
	constexpr std::array textAreaSizes = {
		// FIXME: this size should only be used for single-line texts: Point(206, 72),
		Point(270, 72),
		Point(270, 136),
		Point(270, 200),
		Point(400, 136),
		Point(400, 200),
		Point(590, 200)
	};

	assert(ret && ret->text);

	// STEP 1: DETERMINE SIZE OF ALL ELEMENTS

	for(const auto & area : textAreaSizes)
	{
		ret->text->resize(area);
		if(!ret->text->slider)
			break; // suitable size found, use it
	}

	int textHeight = ret->text->pos.h;

	if(ret->text->slider)
		ret->text->slider->addUsedEvents(CIntObject::WHEEL | CIntObject::KEYBOARD);

	int buttonsWidth = 0;
	int buttonsHeight = 0;
	if(!ret->buttons.empty())
	{
		// Compute total width of buttons
		buttonsWidth = INTERVAL_BETWEEN_BUTTONS * (ret->buttons.size() - 1); // space between all buttons
		for(const auto & elem : ret->buttons) //and add buttons width
		{
			buttonsWidth += elem->pos.w;
			vstd::amax(buttonsHeight, elem->pos.h);
		}
	}

	// STEP 2: COMPUTE WINDOW SIZE

	if(ret->buttons.empty() && !ret->components)
	{
		// use more compact form for right-click popup with no buttons / components
		if(ret->text->slider)
		{
			ret->text->resize(Point(ret->text->pos.w, std::min(ret->text->label->textSize.y, RIGHT_CLICK_POPUP_MAX_HEIGHT_TEXTONLY)));
			ret->pos.w = std::max(RIGHT_CLICK_POPUP_MIN_SIZE, ret->text->pos.w + 2 * SIDE_MARGIN);
			ret->pos.h = std::max(RIGHT_CLICK_POPUP_MIN_SIZE, ret->text->pos.h + TOP_MARGIN + BOTTOM_MARGIN);
		}
		else
		{
			ret->pos.w = std::max(RIGHT_CLICK_POPUP_MIN_SIZE, ret->text->label->textSize.x + 2 * SIDE_MARGIN);
			ret->pos.h = std::max(RIGHT_CLICK_POPUP_MIN_SIZE, ret->text->label->textSize.y + TOP_MARGIN + BOTTOM_MARGIN);
		}
	}
	else
	{
		int windowContentWidth = ret->text->pos.w;
		int windowContentHeight = ret->text->pos.h;
		if(ret->components)
		{
			vstd::amax(windowContentWidth, ret->components->pos.w);
			windowContentHeight += INTERVAL_BETWEEN_TEXT_AND_BUTTONS + ret->components->pos.h;
		}
		if(!ret->buttons.empty())
		{
			vstd::amax(windowContentWidth, buttonsWidth);
			windowContentHeight += INTERVAL_BETWEEN_TEXT_AND_BUTTONS + buttonsHeight;
		}

		ret->pos.w = windowContentWidth + 2 * SIDE_MARGIN;
		ret->pos.h = windowContentHeight + TOP_MARGIN + BOTTOM_MARGIN;
	}

	if(ret->sideLayout)
	{
		const int textWidth = ret->text->slider ? ret->text->pos.w : ret->text->label->textSize.x;
		const int contentHeight = std::max(ret->components->pos.h, ret->text->slider ? ret->text->pos.h : ret->text->label->textSize.y);
		ret->pos.w = 2 * SIDE_POPUP_MARGIN + ret->components->pos.w + SIDE_POPUP_INTERVAL + textWidth;
		ret->pos.h = std::max(RIGHT_CLICK_POPUP_MIN_SIZE, contentHeight + 2 * TOP_MARGIN);
	}

	// 纸内题字：窗口加高一行题字，宽度至少放得下题字（右边再留一点空）
	const InfoWindowStyle & style = *ret->windowStyle;
	const int headerExtra = (style.headerInline && ret->headerPlate >= 0) ? style.headerHeight : 0;
	if(headerExtra)
	{
		ret->pos.h += headerExtra;
		vstd::amax(ret->pos.w, ENGINE->renderHandler().loadFont(style.headerFont)->getStringWidth(ret->headerText) + 2 * style.headerOffset.x + 24);
	}
	else if(ret->headerPlate >= 0)
		vstd::amax(ret->pos.w, style.headerPlates.at(ret->headerPlate)->width() + 2 * HEADER_SIDE_MARGIN);

	// STEP 3: MOVE ALL ELEMENTS IN PLACE

	if(ret->sideLayout)
	{
		ret->text->trimToFit();
		ret->components->moveBy(Point(SIDE_POPUP_MARGIN, (ret->pos.h - ret->components->pos.h) / 2));
		ret->text->moveBy(Point(SIDE_POPUP_MARGIN + ret->components->pos.w + SIDE_POPUP_INTERVAL, (ret->pos.h - ret->text->pos.h) / 2));
	}
	else if(ret->buttons.empty() && !ret->components)
	{
		ret->text->trimToFit();
		ret->text->center(ret->pos.center() + Point(0, headerExtra / 2));
	}
	else
	{
		if(ret->components)
			ret->components->moveBy(Point((ret->pos.w - ret->components->pos.w) / 2, headerExtra + TOP_MARGIN + ret->text->pos.h + INTERVAL_BETWEEN_TEXT_AND_BUTTONS));

		ret->text->trimToFit();
		ret->text->moveBy(Point((ret->pos.w - ret->text->pos.w) / 2, headerExtra + TOP_MARGIN + (textHeight - ret->text->pos.h) / 2 ));

		if(!ret->buttons.empty())
		{
			int buttonPosX = ret->pos.w / 2 - buttonsWidth / 2;
			int buttonPosY = ret->pos.h - BOTTOM_MARGIN - ret->buttons[0]->pos.h;

			for(const auto & elem : ret->buttons)
			{
				elem->moveBy(Point(buttonPosX, buttonPosY));
				buttonPosX += elem->pos.w + INTERVAL_BETWEEN_BUTTONS;
			}
		}
	}

	ret->backgroundTexture->pos = Rect::createAround(ret->pos, ret->windowStyle->backgroundBleed);
	ret->center();
}

namespace
{
/// 用 8 块拼框：四边平铺、四角压在上面（各块尺寸可以不同）；
/// overlap > 0 时四边平铺段各向两端多画 overlap 像素，伸进四角底下，由四角内侧的渐隐和它交叉过渡
void drawBoxPieces(const std::vector<std::shared_ptr<IImage>> & box, Canvas & to, int w, int h, int x, int y, int overlap = 0);
}

void CMessage::drawInfoWindowBorder(PlayerColor playerColor, Canvas & to, int x, int y, int w, int h)
{
	drawInfoWindowBorder(dialogStyle(), playerColor, to, x, y, w, h);
}

void CMessage::drawInfoWindowBorder(const InfoWindowStyle & style, PlayerColor playerColor, Canvas & to, int x, int y, int w, int h)
{
	if(style.custom && !style.pieces.empty())
	{
		drawBoxPieces(style.pieces, to, w + style.marginLeft + style.marginRight, h + style.marginTop + style.marginBottom,
			x - style.marginLeft, y - style.marginTop, style.borderOverlap);
		return;
	}
	drawBorder(playerColor, to, w + 28, h + 29, x - 14, y - 15);
}

void CMessage::drawInfoWindowHeader(const InfoWindowStyle & style, Canvas & to, const Rect & content, int plate, const std::string & title)
{
	if(style.headerInline)
	{
		if(plate >= 0)
			to.drawText(content.topLeft() + style.headerOffset, style.headerFont, style.headerColor, ETextAlignment::TOPLEFT, title);
		return;
	}
	if(plate < 0 || plate >= static_cast<int>(style.headerPlates.size()))
		return;
	const auto & image = style.headerPlates[plate];
	const Point corner(content.x + (content.w - image->width()) / 2, content.y + style.headerY);
	to.draw(image, corner);
	to.drawText(corner + image->dimensions() / 2, FONT_MEDIUM, style.headerColor, ETextAlignment::CENTER, title);
}

void CMessage::drawBorder(PlayerColor playerColor, Canvas & to, int w, int h, int x, int y)
{
	if(playerColor.isSpectator())
		playerColor = PlayerColor(1);
	drawBoxPieces(piecesOfBox.at(playerColor.getNum()), to, w, h, x, y);
}

namespace
{
void drawBoxPieces(const std::vector<std::shared_ptr<IImage>> & box, Canvas & to, int w, int h, int x, int y, int overlap)
{

	// Note: this code assumes that the corner dimensions are all the same.

	// Horizontal borders
	int start_x = x + box[0]->width() - overlap;
	const int stop_x = x + w - box[1]->width() + overlap;
	const int bottom_y = y + h - box[7]->height() + 1;
	while(start_x < stop_x)
	{

		// Top border
		to.draw(box[6], Point(start_x, y), Rect(0, 0, std::min(box[6]->width(), stop_x - start_x), box[6]->height()));
		// Bottom border
		to.draw(box[7], Point(start_x, bottom_y), Rect(0, 0, std::min(box[7]->width(), stop_x - start_x), box[7]->height()));

		start_x += box[6]->width();
	}

	// Vertical borders
	int start_y = y + box[0]->height() - overlap;
	const int stop_y = y + h - box[2]->height() + 1 + overlap;
	const int right_x = x + w - box[5]->width();
	while(start_y < stop_y)
	{

		// Left border
		to.draw(box[4], Point(x, start_y), Rect(0, 0, box[4]->width(), std::min(box[4]->height(), stop_y - start_y)));
		// Right border
		to.draw(box[5], Point(right_x, start_y), Rect(0, 0, box[5]->width(), std::min(box[5]->height(), stop_y - start_y)));

		start_y += box[4]->height();
	}

	//corners
	to.draw(box[0], Point(x, y));
	to.draw(box[1], Point(x + w - box[1]->width(), y));
	to.draw(box[2], Point(x, y + h - box[2]->height() + 1));
	to.draw(box[3], Point(x + w - box[3]->width(), y + h - box[3]->height() + 1));
}
}
