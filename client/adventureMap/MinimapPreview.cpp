/*
 * MinimapPreview.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "MinimapPreview.h"

#include "CScrollMinimap.h"
#include "MinimapPainting.h"

#include "../GameEngine.h"
#include "render/Canvas.h"
#include "render/IScreenHandler.h"

#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/ObjectTemplate.h"
#include "../../lib/mapping/CMap.h"

#include <tbb/parallel_for.h>

namespace
{
constexpr float frontUnits = 418.0f; ///< 画布单位，同画轴小地图
constexpr int previewWidth = 240;    ///< 整张多宽（逻辑像素），用的时候都是缩小
constexpr int sideMargin = 6;
constexpr int topMargin = 22;        ///< 最北边的山、旗要探出去一截
constexpr int bottomMargin = 8;
constexpr ColorRGBA silkColor(236, 222, 190);

std::shared_ptr<Canvas> paintLevel(const CMap & map, MinimapPainting & painting, const MinimapScrollStyle & style)
{
	const MinimapTerrain & terrain = painting.getTerrain();
	const float size = static_cast<float>(terrain.size);

	// 平着看，不带透视：预览有直边的框，歪着放反而别扭
	MinimapScrollStyle flat = style;
	flat.tilt = 0;
	flat.nod = 0;
	flat.sway = 0;
	const MinimapCamera camera(flat, terrain.size, frontUnits, 0, 0);

	const int mapWidth = previewWidth - 2 * sideMargin;
	const Point area(previewWidth, static_cast<int>(static_cast<float>(mapWidth) * style.squash) + topMargin + bottomMargin);
	const MinimapView view{static_cast<float>(previewWidth) * 0.5f, static_cast<float>(area.y - bottomMargin), static_cast<float>(mapWidth) / frontUnits};
	auto canvas = std::make_shared<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(area));
	canvas->drawColor(Rect(Point(0, 0), area), silkColor);

	std::vector<MinimapPainting::Town> towns;
	std::vector<CanvasMeshVertex> vertices;
	std::vector<int> indices;
	const MinimapScroll scroll(std::make_shared<MinimapScrollStyle>(style));
	const float crowded = std::sqrt(painting.getTownScale());

	for(const CGObjectInstance * object : map.getObjects())
	{
		if(!object || object->anchorPos().z != terrain.level)
			continue;
		const int3 door = object->visitablePos();
		const auto spot = painting.place(static_cast<float>(door.x) + 0.5f, static_cast<float>(door.y) + 1.0f);
		const auto at = camera.toCanvas(spot.first, spot.second);
		const PlayerColor owner = object->getOwner();

		if(object->ID == Obj::TOWN || object->ID == Obj::RANDOM_TOWN)
		{
			// 流派开局才定，图上没写明的先画成山门
			const std::string look = object->appearance && style.sprite(object->appearance->stringID) ? object->appearance->stringID : "gate";
			towns.push_back({spot.first, spot.second, look});
			const float width = painting.townWidth(*style.sprite(look)) * camera.tileAt(spot.second);
			if(owner.isValidPlayer())
				scroll.addMark(vertices, indices, "flag-" + CScrollMinimap::colorName(owner), at.first + width * 0.30f, at.second - width * 0.50f, crowded, view, 1);
		}
		else if(owner.isValidPlayer() && (object->ID == Obj::HERO || object->ID == Obj::RANDOM_HERO || object->ID == Obj::HERO_PLACEHOLDER))
			scroll.addMark(vertices, indices, "pin-" + CScrollMinimap::colorName(owner), at.first, at.second, crowded, view, 1);
		else if(owner.isValidPlayer() && object->asOwnable())
			scroll.addMark(vertices, indices, "pen-" + CScrollMinimap::colorName(owner), at.first, at.second, std::clamp(std::sqrt(72.0f / size), 0.6f, 1.0f), view, 1);
	}

	// 长宽不等的图，多出来的两边留白绢
	std::vector<uint8_t> visible(terrain.material.size());
	std::transform(terrain.material.begin(), terrain.material.end(), visible.begin(), [](uint8_t material) { return material != MinimapTerrain::OUTSIDE; });
	painting.setExplored(std::move(visible), false);
	painting.setTowns(towns);
	painting.draw(*canvas, camera, view, 1);
	scroll.drawMarks(*canvas, vertices, indices);
	return canvas;
}
}

bool MinimapPreview::available()
{
	return CScrollMinimap::available();
}

std::vector<std::shared_ptr<Canvas>> MinimapPreview::paint(const CMap & map)
{
	std::vector<std::shared_ptr<Canvas>> result;
	if(!available())
		return result;

	const auto style = MinimapScrollStyle::get();
	std::vector<MinimapTerrain> terrains;
	for(int level = 0; level < map.levels(); ++level)
		terrains.push_back(MinimapTerrain::read(map, level));

	std::vector<std::unique_ptr<MinimapPainting>> paintings(terrains.size());
	tbb::parallel_for(size_t(0), terrains.size(), [&](size_t level)
	{
		paintings[level] = std::make_unique<MinimapPainting>(style, std::move(terrains[level]));
	});
	for(const auto & painting : paintings)
		result.push_back(paintLevel(map, *painting, *style));
	return result;
}

MinimapPreviewPicture::MinimapPreviewPicture(std::shared_ptr<Canvas> paintingToShow, const Rect & area)
	: CIntObject(0, area.topLeft())
	, painting(std::move(paintingToShow))
{
	pos.w = area.w;
	pos.h = area.h;
	setRedrawParent(true);
}

void MinimapPreviewPicture::showAll(Canvas & to)
{
	const Point size = painting->getRenderArea().dimensions();
	const double fit = std::min(static_cast<double>(pos.w) / size.x, static_cast<double>(pos.h) / size.y);
	const Point fitted(static_cast<int>(size.x * fit), static_cast<int>(size.y * fit));
	to.drawScaled(*painting, pos.topLeft() + (pos.dimensions() - fitted) / 2, fitted, true);
}
