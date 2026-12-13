/*
 * CResDataBar.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../gui/TextAlignment.h"
#include "../render/Colors.h"
#include "../render/EFont.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/ResourceSet.h"

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

/// 资源栏文字样式（大地图布局里 adventureResourceDateBar 的 "style"）；不写时同原版：小号白字、“月: 1, 周: 1, 日: 1”
struct ResDataBarStyle
{
	EFonts font = FONT_SMALL;
	ColorRGBA color = Colors::WHITE;
	bool groupDigits = false;          ///< 数字每三位加逗号（20,000）
	EFonts dateFont = FONT_SMALL;
	ColorRGBA dateColor = Colors::WHITE;
	ETextAlignment dateAlignment = ETextAlignment::TOPLEFT;
	bool seasonDate = false;           ///< 日期写成“春　一月　第一周　第三日”
	bool dateFromRight = false;        ///< 日期 x 从栏右缘往左量（栏宽取布局 area，铺满屏宽时日期贴右）
	std::optional<Point> income;       ///< 每日灵石进项（“日进 +1,500”）的位置
	EFonts incomeFont = FONT_SMALL;
	ColorRGBA incomeLabelColor = Colors::WHITE;
	ColorRGBA incomeColor = Colors::WHITE;

	static ResDataBarStyle fromJson(const JsonNode & node);
};

/// Resources bar which shows information about how many gold, crystals,... you have
/// Current date is displayed too
class CResDataBar : public CIntObject
{
	std::string buildDateString();

	std::shared_ptr<CPicture> background;

	std::map<GameResID, Point> resourcePositions;
	std::optional<Point> datePosition;
	ResDataBarStyle style;

	std::string formatNumber(int value) const;

public:

	/// For dynamically-sized UI windows, e.g. adventure map interface
	CResDataBar(const ImagePath & imageName, const Point & position);

	/// For fixed-size UI windows, e.g. CastleInterface
	CResDataBar(const ImagePath & defname, int x, int y, int offx, int offy, int resdist, int datedist);

	void setDatePosition(const Point & position);
	void setStyle(const ResDataBarStyle & newStyle);
	/// 栏宽改为给定值（默认取底图宽）；日期从右缘量时以此为准
	void setWidth(int width);
	/// 本方每日进项（城镇、矿、加成，已按让子折算），资源栏右键框与“日进”共用
	static TResources dailyIncome();
	void setResourcePosition(const GameResID & resource, const Point & position);

	void setPlayerColor(PlayerColor player);
	void showPopupWindow(const Point & cursorPosition) override;
	void showAll(Canvas & to) override;
};

