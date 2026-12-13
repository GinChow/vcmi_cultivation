/*
 * MapFloatingTexts.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/int3.h"
#include "../../lib/Point.h"

struct Component;
class Canvas;
class MapView;

/// 大地图飘字（2026-12-04）：拾取资源堆时在英雄头顶冒出“资源图标 名称 +数量”，往上飘、最后淡出，
/// 代替原来塞进右栏信息栏的拾取提示。每行字预先画成一张小图，跟着所在格换算屏幕位置，地图滚动、缩放时不脱位。
class MapFloatingTexts
{
	struct Label
	{
		/// 预先画好的一行：图标 + 描边字，直通 alpha
		std::unique_ptr<Canvas> image;
		/// 小图的逻辑尺寸
		Point size;
		/// 头顶所在的格（英雄站的格）
		int3 tile;
		/// 已显示的时间（毫秒）
		uint32_t ageMs = 0;
		/// 被后来的飘字顶上去的高度（逻辑像素），每帧朝 stackLiftTarget 靠拢，免得一下跳上去
		double stackLift = 0;
		int stackLiftTarget = 0;
	};

	std::vector<Label> labels;

	/// 画一行资源飘字：资源中号图标 + “名称 +数量”，字带一圈深墨描边，压在任何地形上都看得清
	static Label createResourceLabel(const int3 & tile, const Component & component);

public:
	MapFloatingTexts();
	~MapFloatingTexts();

	/// 能不能画成飘字：组件非空且全是资源（资源堆拾取）
	static bool canShow(const std::vector<Component> & components);

	/// 在 tile 头顶为每个资源加一行飘字；正在飘的旧字被往上顶一行，不和新字叠在一起
	void addResources(const int3 & tile, const std::vector<Component> & components);

	/// 推进动画，删掉飘完的
	void tick(uint32_t msPassed);

	/// 画到地图区里（裁在地图视图范围内）；所在格不在当前层的不画
	void render(Canvas & to, const MapView & view) const;

	bool empty() const;
	void clear();
};
