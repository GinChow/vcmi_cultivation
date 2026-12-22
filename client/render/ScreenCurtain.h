/*
 * ScreenCurtain.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

class Canvas;

/// 盖在整个画面（地图、战场、所有窗口）最上面的墨幕，只让出鼠标指针（2026-12-22，进战斗的过场，见 BattleCurtain）
struct ScreenCurtain
{
	float cover = 0.0f;   ///< 墨晕开的进度，0 没有墨，1 盖满
	float open = 0.0f;    ///< 墨化开的进度，0 盖着，1 散尽
	float originX = 0.0f; ///< 落墨的位置（界面逻辑像素）
	float originY = 0.0f;
	float seed = 0.0f;    ///< 花纹的随机种子，0~1，每一场不同

	/// 压在墨上的题字（大字、落款、朱印画好的一整张，透明底），没有就是空
	const Canvas * title = nullptr;
	float titleX = 0.0f;  ///< 题字中心（界面逻辑像素）
	float titleY = 0.0f;
	float titleWidth = 0.0f; ///< 不放大时的宽，高按画布的比例
	float titleScale = 1.0f;
	float titleIn = 0.0f; ///< 从左往右写出来的进度，0~1
	float titleOut = 0.0f; ///< 洇散的进度，0~1

	bool visible() const { return cover > 0.0f && open < 1.0f; }
};
