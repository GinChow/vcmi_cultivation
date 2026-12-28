/*
 * MapGroundView.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

/// 主视野此刻看到的地面（图块，带小数）：小地图的视野框、画轴小地图的视点用
struct MapGroundView
{
	float centerX = 0;
	float centerY = 0;
	float halfWidth = 0;  ///< 镜头那一行往两边各看到多少
	float halfHeight = 0; ///< 平铺时往上下各看到多少
	float tilt = 0;       ///< 见 MapParallax
	float squash = 1;
};
