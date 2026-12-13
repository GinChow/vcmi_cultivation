/*
 * MapFloatingTexts.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "MapFloatingTexts.h"

#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/TextAlignment.h"
#include "../mapView/MapView.h"
#include "render/Canvas.h"
#include "render/EFont.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/networkPacks/Component.h"
#include "../../lib/texts/MetaString.h"

namespace
{
	// 字号与排版（逻辑像素）：大号字，图标和字之间、名称和数量之间的空隙（字体里的空格太宽，分开画），描边宽度，同一处几行飘字之间的空隙
	constexpr EFonts labelFont = FONT_BIG;
	constexpr int iconGap = 3;
	constexpr int amountGap = 4;
	constexpr int outlineWidth = 1;
	constexpr int stackGap = 2;

	// 金黄字 + 深墨描边：压在草地、雪地、水面上都看得清
	const ColorRGBA textGold(252, 224, 140, 255);
	const ColorRGBA outlineInk(36, 26, 16, 255);

	// 节奏（毫秒）：总时长、淡入、末尾淡出
	constexpr uint32_t lifetimeMs = 1700;
	constexpr uint32_t fadeInMs = 120;
	constexpr uint32_t fadeOutMs = 500;

	// 起点：字的下沿在英雄所站格上沿再往上 headAboveTile 格（大致是头顶，随缩放变）；整段往上飘 risePixels
	constexpr double headAboveTile = 0.8;
	constexpr int risePixels = 28;

	// 被新字顶上去时每秒靠拢剩余距离的比例（约 0.25 秒到位）
	constexpr double stackFollowRate = 14.0;

	/// 描边字：深墨字在八个方向各错开一格先画，金字最后压在正中
	void drawOutlinedText(Canvas & canvas, const Point & position, const std::string & text)
	{
		for(int dx = -outlineWidth; dx <= outlineWidth; ++dx)
		{
			for(int dy = -outlineWidth; dy <= outlineWidth; ++dy)
			{
				if(dx != 0 || dy != 0)
					canvas.drawText(position + Point(dx, dy), labelFont, outlineInk, ETextAlignment::TOPLEFT, text);
			}
		}
		canvas.drawText(position, labelFont, textGold, ETextAlignment::TOPLEFT, text);
	}

	uint8_t opacityAt(uint32_t ageMs)
	{
		double opacity = 1.0;

		if(ageMs < fadeInMs)
			opacity = static_cast<double>(ageMs) / fadeInMs;

		if(ageMs + fadeOutMs > lifetimeMs)
			opacity = std::min(opacity, static_cast<double>(lifetimeMs - std::min(ageMs, lifetimeMs)) / fadeOutMs);

		return static_cast<uint8_t>(std::lround(std::clamp(opacity, 0.0, 1.0) * 255));
	}

	/// 往上飘的距离：先快后慢（三次缓出）
	int riseAt(uint32_t ageMs)
	{
		const double progress = std::min(1.0, static_cast<double>(ageMs) / lifetimeMs);
		const double eased = 1.0 - std::pow(1.0 - progress, 3.0);
		return static_cast<int>(std::lround(risePixels * eased));
	}
}

MapFloatingTexts::MapFloatingTexts() = default;
MapFloatingTexts::~MapFloatingTexts() = default;

bool MapFloatingTexts::canShow(const std::vector<Component> & components)
{
	if(components.empty())
		return false;

	return std::all_of(components.begin(), components.end(), [](const Component & component)
	{
		return component.type == ComponentType::RESOURCE;
	});
}

MapFloatingTexts::Label MapFloatingTexts::createResourceLabel(const int3 & tile, const Component & component)
{
	const GameResID resource = component.subType.as<GameResID>();
	const int amount = component.value.value_or(0);

	MetaString nameText;
	nameText.appendName(resource);
	const std::string name = nameText.toString(&GAME->translator());
	const std::string amountText = (amount >= 0 ? "+" : "") + std::to_string(amount);

	// 中号资源图标（和城镇、交易窗里的同一套，模组换成了工笔图）
	const auto icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("RESOURCE"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
	const auto & font = ENGINE->renderHandler().loadFont(labelFont);

	const Point iconSize = icon ? icon->dimensions() : Point(0, 0);
	const int nameWidth = static_cast<int>(font->getStringWidth(name));
	const int amountWidth = static_cast<int>(font->getStringWidth(amountText));
	const int textHeight = static_cast<int>(font->getLineHeight());
	const int textX = (icon ? iconSize.x + iconGap : 0) + outlineWidth;

	Label label;
	label.tile = tile;
	label.size = Point(textX + nameWidth + amountGap + amountWidth + outlineWidth, std::max(iconSize.y, textHeight + 2 * outlineWidth));
	label.image = std::make_unique<Canvas>(label.size, CanvasScalingPolicy::AUTO);

	if(icon)
		label.image->draw(icon, Point(0, (label.size.y - iconSize.y) / 2));

	const int textY = (label.size.y - textHeight) / 2;
	drawOutlinedText(*label.image, Point(textX, textY), name);
	drawOutlinedText(*label.image, Point(textX + nameWidth + amountGap, textY), amountText);

	return label;
}

void MapFloatingTexts::addResources(const int3 & tile, const std::vector<Component> & components)
{
	std::vector<Label> added;
	for(const auto & component : components)
		added.push_back(createResourceLabel(tile, component));

	// 一次拾取多种资源时自下而上排开，第一种在最上面；新字直接出现在各自的位置
	int lift = 0;
	for(auto it = added.rbegin(); it != added.rend(); ++it)
	{
		it->stackLiftTarget = lift;
		it->stackLift = lift;
		lift += it->size.y + stackGap;
	}

	// 还在飘的旧字整体让出这几行的高度
	for(auto & label : labels)
		label.stackLiftTarget += lift;

	for(auto & label : added)
		labels.push_back(std::move(label));
}

void MapFloatingTexts::tick(uint32_t msPassed)
{
	const double follow = std::min(1.0, stackFollowRate * msPassed / 1000.0);

	for(auto & label : labels)
	{
		label.ageMs += msPassed;
		label.stackLift += (label.stackLiftTarget - label.stackLift) * follow;
	}

	labels.erase(std::remove_if(labels.begin(), labels.end(), [](const Label & label)
	{
		return label.ageMs >= lifetimeMs;
	}), labels.end());
}

void MapFloatingTexts::render(Canvas & to, const MapView & view) const
{
	if(labels.empty())
		return;

	CanvasClipRectGuard guard(to, view.pos);

	for(const auto & label : labels)
	{
		const auto tileArea = view.getTileScreenArea(label.tile);
		if(!tileArea)
			continue;

		const int bottom = tileArea->y
			- static_cast<int>(std::lround(tileArea->h * headAboveTile))
			- riseAt(label.ageMs)
			- static_cast<int>(std::lround(label.stackLift));

		const Point topLeft(tileArea->center().x - label.size.x / 2, bottom - label.size.y);
		to.drawOverMapHole(*label.image, topLeft, opacityAt(label.ageMs));
	}
}

bool MapFloatingTexts::empty() const
{
	return labels.empty();
}

void MapFloatingTexts::clear()
{
	labels.clear();
}
