/*
 * InkChatOverlay.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkChatOverlay.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../widgets/WidgetLayout.h"
#include "../windows/CMessage.h"
#include "render/Canvas.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
const std::string layoutFile = "config/widgets/matchOverlay.json";
/// 引擎和服务器往局里发通知时用的名字
const std::string SYSTEM_SENDER = "System";
/// 不断行的空格：折行时先找空格断，用普通空格会把时间、名字孤零零留在上一行
const std::string NBSP = " ";
/// 光标一明一暗各多久
constexpr uint32_t caretHalfMs = 500;

/// 人写的字里可能有花括号，原样放进去会被当成上色标记。
/// 汉字随处可断，夹在里头的空格反而会让一行早早折掉，所以含汉字时也换成不断行的空格
std::string escaped(std::string text)
{
	boost::replace_all(text, "{", "｛");
	boost::replace_all(text, "}", "｝");
	if(std::ranges::any_of(text, [](char symbol){ return static_cast<unsigned char>(symbol) >= 0x80; }))
		boost::replace_all(text, " ", NBSP);
	return text;
}

std::string colored(const JsonNode & color, const std::string & text)
{
	return "{" + color.String() + "|" + text + "}";
}

std::shared_ptr<IImage> load(const JsonNode & node)
{
	return ENGINE->renderHandler().loadImage(ImagePath::fromJson(node), EImageBlitMode::COLORKEY);
}

int widthOf(EFonts font, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
}
}

std::unique_ptr<InkChatOverlay> InkChatOverlay::create(uint32_t lifetimeMs)
{
	const JsonNode & node = WidgetLayout::cached(layoutFile)["chat"];
	return node.isStruct() ? std::make_unique<InkChatOverlay>(node, lifetimeMs) : nullptr;
}

InkChatOverlay::InkChatOverlay(const JsonNode & layout, uint32_t lifetimeMs)
	: layout(layout)
	, inputImage(load(layout["input"]["image"]))
	, lifetimeMs(lifetimeMs)
{
	for(const auto & node : layout["clouds"].Vector())
		clouds.push_back({static_cast<int>(node["width"].Integer()), load(node["top"]), load(node["line"]), load(node["bottom"])});
	assert(!clouds.empty());
}

InkChatOverlay::~InkChatOverlay() = default;

InkChatOverlay::Line InkChatOverlay::parseLine(const std::string & text) const
{
	const JsonNode & style = layout["text"];
	const EFonts font = WidgetLayout::font(style["font"], FONT_SMALL);
	const ColorRGBA plain = WidgetLayout::color(style["color"], Colors::WHITE);

	Line result;
	int x = 0;
	const auto push = [&result, &x, font](const ColorRGBA & color, const std::string & part)
	{
		if(part.empty())
			return;
		result.push_back({color, part, x});
		x += widthOf(font, part);
	};

	// 上色标记是自己加的，只有“{#RRGGBB|字}”一种写法，不嵌套；折行时每行都各自补齐
	size_t at = 0;
	while(at < text.size())
	{
		const size_t open = text.find('{', at);
		if(open == std::string::npos)
			break;
		const size_t bar = text.find('|', open);
		const size_t close = text.find('}', open);
		if(bar == std::string::npos || close == std::string::npos || bar > close)
			break;
		push(plain, text.substr(at, open - at));
		push(Colors::parseColor(text.substr(open + 1, bar - open - 1)).value_or(plain), text.substr(bar + 1, close - bar - 1));
		at = close + 1;
	}
	push(plain, text.substr(at));
	return result;
}

void InkChatOverlay::add(const std::string & time, const std::string & sender, const std::string & text)
{
	const JsonNode & style = layout["text"];
	const EFonts font = WidgetLayout::font(style["font"], FONT_SMALL);

	std::string line = time.empty() ? "" : colored(style["timeColor"], time) + NBSP + NBSP;
	if(sender == SYSTEM_SENDER)
	{
		line += colored(style["systemColor"], escaped(text));
	}
	else
	{
		const auto & players = GAME->interface()->cb->getStartInfo()->playerInfos;
		const auto own = players.find(GAME->interface()->playerID);
		const bool mine = own != players.end() && own->second.name == sender;
		line += colored(style[mine ? "mineColor" : "nameColor"], escaped(sender)) + NBSP + NBSP + escaped(text);
	}

	Message message;
	const size_t maxLines = layout["maxLines"].Integer();
	for(const auto & part : CMessage::breakText(line, layout["maxWidth"].Integer(), font))
	{
		message.lines.push_back(parseLine(part));
		const auto & spans = message.lines.back();
		if(!spans.empty())
			message.width = std::max(message.width, spans.back().x + widthOf(font, spans.back().text));
	}
	if(message.lines.size() > maxLines)
		message.lines.resize(maxLines);
	messages.push_back(std::move(message));

	size_t total = 0;
	for(const auto & entry : messages)
		total += entry.lines.size();
	while(total > maxLines)
	{
		total -= messages.front().lines.size();
		messages.erase(messages.begin());
	}
}

void InkChatOverlay::clear()
{
	messages.clear();
}

bool InkChatOverlay::tick(uint32_t msPassed, bool entering)
{
	caretMs = (caretMs + msPassed) % (2 * caretHalfMs);
	if(entering)
		return false;

	for(auto & message : messages)
		message.ageMs += msPassed;
	const size_t before = messages.size();
	vstd::erase_if(messages, [this](const Message & message){ return message.ageMs >= lifetimeMs; });
	return messages.size() != before;
}

double InkChatOverlay::opacityOf(const Message & message) const
{
	// 软件渲染下地图不是每帧重画，淡出会越叠越糊，到时直接撤走
	const uint32_t fadeMs = ENGINE->screenHandler().isGpuRenderingEnabled() ? layout["fadeMs"].Integer() : 0;
	const uint32_t left = lifetimeMs - std::min(message.ageMs, lifetimeMs);
	return left >= fadeMs ? 1.0 : static_cast<double>(left) / fadeMs;
}

const InkChatOverlay::Cloud & InkChatOverlay::cloudFor(int textWidth) const
{
	// 墨晕右边那一截是淡出去的，字最多占到 reach 处
	const int needed = static_cast<int>((textWidth + layout["text"]["x"].Integer() - layout["cloudX"].Integer()) / layout["reach"].Float());
	for(const auto & cloud : clouds)
		if(cloud.width >= needed)
			return cloud;
	return clouds.back();
}

Rect InkChatOverlay::inputArea(bool onMap) const
{
	const JsonNode & place = layout[onMap ? "adventure" : "battle"];
	const JsonNode & input = layout["input"];
	const int height = input["height"].Integer();
	return Rect(place["left"].Integer(), ENGINE->screenDimensions().y - place["bottom"].Integer() - height, input["width"].Integer(), height);
}

void InkChatOverlay::drawMessage(Canvas & to, const Message & message, const Cloud & cloud, const Point & at) const
{
	const EFonts font = WidgetLayout::font(layout["text"]["font"], FONT_SMALL);
	const Point textAt = at + WidgetLayout::point(layout["text"], Point()) - Point(layout["cloudX"].Integer(), 0);
	const int lineHeight = layout["lineHeight"].Integer();
	for(size_t i = 0; i < message.lines.size(); ++i)
	{
		const Point down(0, static_cast<int>(i) * lineHeight);
		to.draw(cloud.line, at + down);
		for(const auto & span : message.lines[i])
			to.drawText(textAt + down + Point(span.x, 0), font, span.color, ETextAlignment::TOPLEFT, span.text);
	}
}

void InkChatOverlay::show(Canvas & to, bool onMap, const std::string & entered)
{
	const Rect input = inputArea(onMap);
	const int lineHeight = layout["lineHeight"].Integer();
	const int pad = layout["pad"].Integer();

	int width = 0;
	int lines = 0;
	for(const auto & message : messages)
	{
		width = std::max(width, message.width);
		lines += static_cast<int>(message.lines.size());
	}

	// 没在打字时不给输入行留空，几句话直接落到它的位置上
	int y = (entered.empty() ? input.bottomRight().y : input.y) - static_cast<int>(layout["gap"].Integer()) - lines * lineHeight;
	const Cloud & cloud = cloudFor(width);
	const int cloudX = input.x + static_cast<int>(layout["cloudX"].Integer());
	const auto drawEdge = [&to, cloudX](const std::shared_ptr<IImage> & image, int at, double opacity)
	{
		image->setAlpha(static_cast<uint8_t>(std::lround(255 * std::clamp(opacity, 0.0, 1.0))));
		to.draw(image, Point(cloudX, at));
	};

	// 上沿跟着最上面那句走：它淡下去时，比它浓的下一句自己的上沿同时浮出来
	double above = 0;
	for(auto & message : messages)
	{
		const double opacity = opacityOf(message);
		const Point at(cloudX, y);
		const int height = static_cast<int>(message.lines.size()) * lineHeight;
		drawEdge(cloud.top, y - pad, opacity - above);

		if(opacity >= 1)
		{
			drawMessage(to, message, cloud, at);
		}
		else
		{
			if(!message.picture || message.pictureWidth != cloud.width)
			{
				message.picture = std::make_unique<Canvas>(Point(cloud.width, height), CanvasScalingPolicy::AUTO);
				message.pictureWidth = cloud.width;
				drawMessage(*message.picture, message, cloud, Point(0, 0));
			}
			// 大地图底下是透明洞，普通混合会把颜色多乘一遍透明度，字越淡越黑
			if(onMap)
				to.drawOverMapHole(*message.picture, at, static_cast<uint8_t>(std::lround(255 * opacity)));
			else
				to.drawTransparent(*message.picture, at, opacity);
		}
		y += height;
		above = opacity;
	}
	if(!messages.empty())
		drawEdge(cloud.bottom, y, above);

	if(!entered.empty())
		drawInput(to, input, entered);
}

void InkChatOverlay::drawInput(Canvas & to, const Rect & area, const std::string & entered) const
{
	const JsonNode & node = layout["input"];
	to.draw(inputImage, area.topLeft());

	const auto style = WidgetLayout::TextStyle::read(node["text"], {});
	// 末尾的“_”是光标，这里画成一道细线
	std::string shown = entered.substr(0, entered.size() - 1);
	while(!shown.empty() && widthOf(style.font, shown) > style.maxWidth)
		shown.erase(0, std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(shown[0])));

	const Point at = area.topLeft() + style.position;
	to.drawText(at, style.font, style.color, ETextAlignment::TOPLEFT, shown);

	const int textEnd = at.x + widthOf(style.font, shown);
	if(caretMs < caretHalfMs)
		to.drawColor(Rect(textEnd + 1, area.y + 6, 1, area.h - 12), WidgetLayout::color(node["caretColor"], Colors::WHITE));

	// 右端的提示：字快打到它跟前时让开
	const auto hint = WidgetLayout::TextStyle::read(node["hint"], {});
	const std::string hintText = LIBRARY->generaltexth->translate("vcmi.inkChat.hint");
	const Point hintAt = area.topLeft() + hint.position - Point(widthOf(hint.font, hintText), 0); // 布局给的是右缘
	if(textEnd + 12 < hintAt.x)
		to.drawText(hintAt, hint.font, hint.color, ETextAlignment::TOPLEFT, hintText);
}
