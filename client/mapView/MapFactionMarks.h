/*
 * MapFactionMarks.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "MapObjectRig.h"

#include "../../lib/Point.h"
#include "../../lib/constants/EntityIdentifiers.h"

class IImage;

/// 大地图上区分势力的标识（2026-12-29），一家一色一图：修士身侧悬一枚鎏金令牌，占下的建筑门前立门幡、无主不立。
/// 图和插幡的位置都来自模组的 config/mapMarks.json，由 h3_art_design/faction-mark-2026-12-28/tools/export_marks.py 生成；
/// 没有这份配置，或者配置里没写到的建筑，照旧用原版的旗
class MapFactionMarks
{
public:
	MapFactionMarks();

	/// 这位玩家的令牌：和英雄动画一样大的一张图，右下角对齐着画，不随朝向翻转。没有配置时为空
	std::shared_ptr<IImage> heroToken(const PlayerColor & player);

	/// 令牌在起伏层上的记号（八家同一张）：按建筑保住颜色。修士本人在起伏层上是清零剪影，跟着地面一起压暗，令牌不能跟着暗
	std::shared_ptr<IImage> heroTokenRelief();

	/// 令牌此刻浮高多少（原版像素，向下为正）
	float heroTokenLift(uint32_t clock, uint32_t seed) const;

	/// 这座建筑门前插幡的地方：幡杆脚在建筑图上的位置（原版像素）。按动画名（不带 SPRITES/）找，没有配置的为空
	const std::vector<Point> & bannerPosts(const std::string & animationName) const;

	/// 把一座建筑的幡画到图块上。area 是图块在建筑图上的区域，它的左上角落在 target 的原点。
	/// layer 为 OCCLUDER、RELIEF 时画的是幡在遮挡遮罩、起伏层上的剪影，形状与本体上的是同一步
	void drawBanners(Canvas & target, const Rect & area, const std::vector<Point> & posts, const PlayerColor & player, uint32_t clock, uint32_t seed, uint8_t alpha, CanvasMeshBlend layer);

	/// 图块上的幡走到第几步、是谁家的，没有幡时为 0：变了图块才要重画
	uint32_t bannerState(const Rect & area, const std::vector<Point> & posts, const PlayerColor & player, uint32_t clock, uint32_t seed);

private:
	/// 一家的幡：随风飘的布，和它静止时的一张图（软件画布、贴图还没读好时用）
	struct Banner
	{
		std::shared_ptr<MapObjectRig> rig; ///< 坐标以幡杆脚为原点
		std::shared_ptr<IImage> still;
		bool loaded = false;
	};

	std::string tokenPath;
	std::string tokenReliefPath;
	std::string bannerPath;
	float liftAmount = 0;
	float liftPeriod = 1;
	Point bannerFoot; ///< 幡杆脚在静止图上的位置
	std::map<std::string, std::vector<Point>> posts;
	std::array<std::shared_ptr<IImage>, PlayerColor::PLAYER_LIMIT_I> tokens;
	std::shared_ptr<IImage> tokenRelief;
	std::array<Banner, PlayerColor::PLAYER_LIMIT_I> banners;

	Banner & bannerOf(const PlayerColor & player);

	/// 同一座建筑的几面幡各飘各的
	static uint32_t bannerSeed(uint32_t seed, size_t index);
};
