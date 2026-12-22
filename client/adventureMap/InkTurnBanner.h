/*
 * InkTurnBanner.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../../lib/constants/EntityIdentifiers.h"

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

class CLabel;
class CPicture;
class IImage;

/// 墨笔样式的等候条、报时条布局（config/widgets/matchOverlay.json 的 "turn" 一节）；模组没给时是空节点，信息栏仍用原版样子
const JsonNode & inkTurnLayout();

/// 信息栏右下角的一笔墨：右端一枚墨盘，盘左一行大字、一行小字
class InkTurnBanner : public CIntObject
{
	std::vector<std::shared_ptr<CPicture>> pictures;

protected:
	const JsonNode & layout;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> sub;

	/// area：信息栏的尺寸，整条靠它的右下角摆
	explicit InkTurnBanner(const Point & area);
	void addPicture(const JsonNode & image, const Point & position);
};

/// 轮到别家时：墨盘里沙漏漏沙，盘外笔环是那一家的旗色；对手不止一家时墨下一排小签标出各家走没走过
class InkWaitBanner : public InkTurnBanner
{
	std::vector<std::shared_ptr<IImage>> rings;
	std::shared_ptr<IImage> glass;
	PlayerColor player;
	std::set<PlayerColor> moved;

	std::vector<PlayerColor> others() const;
	void setPlayer(const PlayerColor & newPlayer);

	void showGlass(Canvas & to) const;
	void showChips(Canvas & to) const;

public:
	/// moved：自己上次收手以来动过身的各家（含正在走的）
	InkWaitBanner(const Point & area, const PlayerColor & player, const std::set<PlayerColor> & moved);
	void showAll(Canvas & to) override;
};

/// 新一天：墨盘里山头红日，写第几日；逢新的一周、一月改写第几周、几月
class InkDayBanner : public InkTurnBanner
{
public:
	explicit InkDayBanner(const Point & area);
};
