/*
 * CMapOverview.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

class CMap;
#include "CWindowObject.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../gui/InterfaceObjectConfigurable.h"

class CSlider;
class CLabel;
class CPicture;
class CFilledTexture;
class CTextBox;
class IImage;
class CanvasImage;
class Canvas;
class TransparentFilledRectangle;
enum class ESelectionScreen : ui8;

class CMapOverview;

class CMapOverviewWidget : public InterfaceObjectConfigurable
{
	CMapOverview& p;

	bool drawPlayerElements;
	JsonNode inkColors; ///< 水墨版的地形与各家颜色；空为原版小地图色
	std::vector<std::shared_ptr<CanvasImage>> minimaps;
	std::vector<std::shared_ptr<Canvas>> paintings; ///< 水墨版：和画轴小地图同一套画法，有它就不用 minimaps

	std::shared_ptr<CanvasImage> createMinimapForLayer(std::unique_ptr<CMap> & map, int layer) const;
	void loadMinimaps(const ResourcePath & resource);
	void loadMinimaps(std::unique_ptr<CMap> & map);
	size_t layersCount() const;

	void resizeMinimaps(int size) const;
	std::shared_ptr<CIntObject> buildLayer(size_t layer, const Rect & area) const;
	std::shared_ptr<CIntObject> buildDrawMinimap(const JsonNode & config) const;
public:
	CMapOverviewWidget(CMapOverview& p);
};

class CMapOverview : public CWindowObject
{
	std::shared_ptr<CIntObject> paper; ///< 水墨版的墨纸底（布局写了 "paper" 时）
	std::shared_ptr<CMapOverviewWidget> widget;

public:
	const ResourcePath resource;
	const std::string mapName;
	const std::string fileName;
	const std::string date;
	const std::string author;
	const std::string version;
	const ESelectionScreen tabType;

	CMapOverview(const std::string & mapName, const std::string & fileName, const std::string & date, const std::string & author, const std::string & version, const ResourcePath & resource, ESelectionScreen tabType);
};
