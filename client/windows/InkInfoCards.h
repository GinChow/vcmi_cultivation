/*
 * InkInfoCards.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "InfoWindows.h"
#include "../render/Colors.h"

struct MinimapStyle;

/// 水墨武侠右键卡（概念图 13b、44c，2026-12-15）：大地图各种物件与一般说明文字的右键浮窗，都是同一张深墨纸、
/// 上沿一道颜色（妖兽朱砂、法宝按品级、宗门与修士按各家颜色）。模组给了 config/widgets/infoCards.json 才用，否则保持原版窗口
namespace InkInfoCards
{
	bool enabled();
	/// 大地图物件的右键卡；传送阵、封印、天碑这些带小地图的返回空，照旧走各自的窗口（外观用 CInkCardPaper）
	std::shared_ptr<WindowBase> forObject(const Point & position, const CGObjectInstance * object);
	/// 一段说明文字，可带图标：开头独占一行的 {标题} 写成题字；只带一件法宝时排成法宝卡
	std::shared_ptr<WindowBase> forText(const Point & position, const std::string & text, const std::vector<std::shared_ptr<CComponent>> & components);
	/// 卡上的一种字样（infoCards.json "styles" 的键）
	std::shared_ptr<CLabel> label(const std::string & style, const Point & at, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, int maxWidth = 0);
	/// 原版把短注写在括号里（“（未访问）”），独占一行时括号多余，去掉
	std::string withoutBrackets(const std::string & line);
	/// 描小地图框的颜色
	ColorRGBA frameColor();
	/// 右键窗口里小地图的配色（infoCards.json "minimap"，格式同大地图布局里小地图的 "style"）
	std::shared_ptr<const MinimapStyle> minimapStyle();
}

/// 卡片的底：深墨纸拉伸铺满、外沿细线与投影，上沿一道颜色（stripe 透明时不画）
class CInkCardPaper : public CIntObject
{
	std::shared_ptr<CFilledTexture> texture;
	ColorRGBA stripe;

public:
	explicit CInkCardPaper(const Point & size, const ColorRGBA & stripe = Colors::TRANSPARENCY);
	void resize(const Point & size);
	void showAll(Canvas & to) override;
};
