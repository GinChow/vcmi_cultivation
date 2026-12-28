/*
 * CMapOverview.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "CMapOverview.h"

#include "../adventureMap/MinimapPreview.h"
#include "../lobby/SelectionTab.h"

#include "../GameEngine.h"
#include "../gui/WindowHandler.h"
#include "../lobby/CSelectionBase.h"
#include "../lobby/InkLobbyPopups.h"
#include "../lobby/InkLobbyWidgets.h"
#include "../widgets/CComponent.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/TextControls.h"
#include "../widgets/Slider.h"
#include "GUIClasses.h"
#include "InfoWindows.h"
#include "render/CanvasImage.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/Graphics.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/campaign/CampaignState.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/mapping/CMapService.h"
#include "../../lib/mapping/CMapInfo.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/mapping/MapFormat.h"
#include "../../lib/TerrainHandler.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/callback/EditorCallback.h"
#include "../../lib/StartInfo.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/rmg/CMapGenOptions.h"
#include "../../lib/serializer/CLoadFile.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"

/// 场景详情的布局。模组写了 "paper": {"w", "h"} 时用墨纸底（水墨小窗），不要原版金边与底纹
static JsonNode overviewConfig()
{
	return JsonNode(JsonPath::builtin("config/widgets/mapOverview.json"));
}

CMapOverview::CMapOverview(const std::string & mapName, const std::string & fileName, const std::string & date, const std::string & author, const std::string & version, const ResourcePath & resource, ESelectionScreen tabType)
	: CWindowObject(overviewConfig()["paper"].isNull() ? BORDERED | RCLICK_POPUP : RCLICK_POPUP | SHADOW_DISABLED), resource(resource), mapName(mapName), fileName(fileName), date(date), author(author), version(version), tabType(tabType)
{

	OBJECT_CONSTRUCTION;

	const JsonNode config = overviewConfig();
	if(!config["paper"].isNull())
		paper = std::make_shared<InkPaper>(Point(static_cast<int>(config["paper"]["w"].Integer()), static_cast<int>(config["paper"]["h"].Integer())));
	widget = std::make_shared<CMapOverviewWidget>(*this);
	if(paper)
		pos = paper->pos;

	updateShadow();

	center(ENGINE->getCursorPosition()); //center on mouse
#ifdef VCMI_MOBILE
	moveBy({0, -pos.h / 2});
#endif
	fitToScreen(10);
}

std::shared_ptr<CanvasImage> CMapOverviewWidget::createMinimapForLayer(std::unique_ptr<CMap> & map, int layer) const
{
	auto canvasImage = ENGINE->renderHandler().createImage(Point(map->width, map->height), CanvasScalingPolicy::IGNORE);
	auto canvas = canvasImage->getCanvas();

	if(!inkColors.isNull())
	{
		InkLobby::drawMapLayer(canvas, *map, layer, inkColors);
		return canvasImage;
	}

	for (int y = 0; y < map->height; ++y)
		for (int x = 0; x < map->width; ++x)
		{
			TerrainTile & tile = map->getTile(int3(x, y, layer));

			ColorRGBA color = tile.getTerrain()->minimapUnblocked;
			if (tile.blocked() && !tile.visitable())
				color = tile.getTerrain()->minimapBlocked;

			if(drawPlayerElements)
				// if object at tile is owned - it will be colored as its owner
				for (ObjectInstanceID objectID : tile.blockingObjects)
				{
					const auto * object = map->getObject(objectID);
					PlayerColor player = object->getOwner();
					if(player == PlayerColor::NEUTRAL)
					{
						color = graphics->neutralColor;
						break;
					}
					if (player.isValidPlayer())
					{
						color = graphics->playerColors[player.getNum()];
						break;
					}
				}

			canvas.drawPoint(Point(x, y), color);
		}
	
	return canvasImage;
}

void CMapOverviewWidget::loadMinimaps(const ResourcePath & resource)
{
	CMapService mapService;
	std::unique_ptr<CMap> map;
	try
	{
		auto cb = std::make_unique<EditorCallback>(map.get());
		map = mapService.loadMap(resource, cb.get());
	}
	catch (const std::exception & e)
	{
		logGlobal->warn("Failed to generate map preview! %s", e.what());
		return;
	}

	loadMinimaps(map);
}

void CMapOverviewWidget::loadMinimaps(std::unique_ptr<CMap> & map)
{
	if(!inkColors.isNull())
		paintings = MinimapPreview::paint(*map);
	for(int i = 0; paintings.empty() && i < map->levels(); i++)
		minimaps.push_back(createMinimapForLayer(map, i));
}

size_t CMapOverviewWidget::layersCount() const
{
	return std::max(paintings.size(), minimaps.size());
}

void CMapOverviewWidget::resizeMinimaps(int size) const
{
	for(auto & minimap : minimaps)
	{
		Point minimapRect = minimap->dimensions();
		double maxSideLengthSrc = std::max(minimapRect.x, minimapRect.y);
		double maxSideLengthDst = size;
		double resize = maxSideLengthSrc / maxSideLengthDst;
		Point newMinimapSize(minimapRect.x / resize, minimapRect.y / resize);

		minimap->scaleTo(newMinimapSize, EScalingAlgorithm::NEAREST); // for sharp-looking minimap
	}
}

std::shared_ptr<CIntObject> CMapOverviewWidget::buildLayer(size_t layer, const Rect & area) const
{
	if(!paintings.empty())
		return std::make_shared<MinimapPreviewPicture>(paintings.at(layer), area);
	return std::make_shared<CPicture>(minimaps.at(layer), area.topLeft());
}

std::shared_ptr<CIntObject> CMapOverviewWidget::buildDrawMinimap(const JsonNode & config) const
{
	logGlobal->debug("Building widget drawMinimap");

	auto rect = readRect(config["rect"]);
	auto id = config["id"].Integer();

	if(id >= layersCount())
		return nullptr;

	return buildLayer(id, rect);
}

CMapOverviewWidget::CMapOverviewWidget(CMapOverview& parent):
	InterfaceObjectConfigurable(), p(parent)
{
	drawPlayerElements = p.tabType == ESelectionScreen::newGame;

	const JsonNode config = overviewConfig();
	if(!config["paper"].isNull())
		inkColors = lobbyLayout()["inkNew"]["detail"]["preview"];

	if(settings["lobby"]["mapPreview"].Bool() && p.tabType != ESelectionScreen::campaignList)
	{
		ResourcePath res = ResourcePath(p.resource.getName(), EResType::MAP);
		std::unique_ptr<CMap> campaignMap = nullptr;
		if(p.tabType != ESelectionScreen::newGame && config["variables"]["mapPreviewForSaves"].Bool())
		{
			CLoadFile lf(*CResourceHandler::get()->getResourceName(ResourcePath(p.resource.getName(), EResType::SAVEGAME)), nullptr);
			CMapHeader mapHeader;
			StartInfo startInfo;
			lf.load(mapHeader);
			lf.load(startInfo);

			if(startInfo.campState)
				campaignMap = startInfo.campState->getMap(*startInfo.campState->currentScenario(), nullptr);
			res = ResourcePath(startInfo.fileURI, EResType::MAP);
		}
		if(!campaignMap)
			loadMinimaps(res);
		else
			loadMinimaps(campaignMap);
		
		resizeMinimaps(config["variables"]["minimapRenderSize"].Integer());
	}

	REGISTER_BUILDER("drawMinimap", &CMapOverviewWidget::buildDrawMinimap);

	addCallback("mapLayerSliderChanged", [this](int index){
		OBJECT_CONSTRUCTION;
		for (int i = 0; i < 2; i++)
		{
			auto widgetName = "minimap" + std::to_string(i + 1);
			auto wPos = widget<CIntObject>(widgetName)->pos;
			deleteWidget(widgetName);
			auto newWidget = buildLayer(index + i, Rect(wPos.topLeft() - pos.topLeft(), wPos.dimensions()));
			addWidget(widgetName, newWidget);
			addChild(newWidget.get());
		}
		setRedrawParent(true);
		redraw();
	});

	build(config);

	if(auto w = widget<CFilledTexture>("background"))
	{
		p.pos = w->pos;
	}
	if(auto w = widget<CTextBox>("fileName"))
	{
		w->setText(p.fileName);
	}
	if(auto w = widget<CLabel>("mapName"))
	{
		w->setText(p.mapName);
	}
	if(auto w = widget<CLabel>("date"))
	{
		if(p.date.empty())
		{
			ResourcePath path(p.resource.getName(), p.tabType == ESelectionScreen::campaignList ? EResType::CAMPAIGN : EResType::MAP);
			std::time_t time = CResourceHandler::get()->getLastWriteTime(path);
			w->setText(TextOperations::getFormattedDateTimeLocal(time));
		}
		else
			w->setText(p.date);
	}
	if(auto w = widget<CLabel>("author"))
	{
		w->setText(p.author.empty() ? "-" : p.author);
	}
	if(auto w = widget<CLabel>("version"))
	{
		w->setText(p.version);
	}
	if(auto w = widget<CLabel>("noUnderground"))
	{
		if(layersCount() == 0)
			w->setText("");
	}
	if(auto w = widget<CSlider>("mapLayerSlider"))
	{
		if(layersCount() <= 2)
			w->disable();
		else
			w->setAmount(layersCount());
	}
}
