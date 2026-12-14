/*
 * CAdventureMapWidget.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/InterfaceObjectConfigurable.h"

class CHeroList;
class CTownList;
class CMinimap;
class MapView;
class CInfoBar;
class IImage;
class AdventureMapShortcuts;
class IInkHudWidget;
enum class EAdventureState;

/// Internal class of AdventureMapInterface that contains actual UI elements
class AdventureMapWidget : public InterfaceObjectConfigurable
{
	int mapLevel;
	/// temporary stack of sizes of currently building widgets
	std::vector<Rect> subwidgetSizes;

	/// list of images on which player-colored palette will be applied
	std::vector<ImagePath> playerColoredImages;

	/// Widgets that require access from adventure map
	std::shared_ptr<CHeroList> heroList;
	std::shared_ptr<CTownList> townList;
	std::shared_ptr<CMinimap> minimap;
	std::shared_ptr<MapView> mapView;
	std::shared_ptr<CInfoBar> infoBar;

	std::shared_ptr<AdventureMapShortcuts> shortcuts;

	/// 水墨武侠浮件（修士卡、麾下栏、行旅栏）：选中对象或游戏状态变了要重建
	std::vector<std::shared_ptr<IInkHudWidget>> inkWidgets;
	/// 压在地图上的浮件（布局里容器写 "blocksMap": true 的子控件）：它们接事件的地方地图不再接点击、悬停、滚轮
	std::vector<std::weak_ptr<CIntObject>> mapBlockers;

	/// Default image name for the "other" map layer button, read from widget config
	std::string defaultLayerOtherImage;
	/// Whether the "other" map layer button uses small rendering
	bool defaultLayerOtherGenerateSmall = false;

	Rect readTargetArea(const JsonNode & source);
	Rect readSourceArea(const JsonNode & source, const JsonNode & sourceCommon);
	Rect readArea(const JsonNode & source, const Rect & boundingBox);

	std::shared_ptr<CIntObject> buildInfobox(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMapImage(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMapButton(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMapContainer(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMapGameArea(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMapHeroList(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMapIcon(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMapTownList(const JsonNode & input);
	std::shared_ptr<CIntObject> buildMinimap(const JsonNode & input);
	std::shared_ptr<CIntObject> buildResourceDateBar(const JsonNode & input);
	std::shared_ptr<CIntObject> buildStatusBar(const JsonNode & input);
	std::shared_ptr<CIntObject> buildTexturePlayerColored(const JsonNode &);
	std::shared_ptr<CIntObject> buildResourceAdditional(const JsonNode &);
	std::shared_ptr<CIntObject> buildHeroCard(const JsonNode & input);
	std::shared_ptr<CIntObject> buildArmyBar(const JsonNode & input);
	std::shared_ptr<CIntObject> buildQuestTracker(const JsonNode & input);
	std::shared_ptr<CIntObject> buildWorldViewStats(const JsonNode & input);

	void setPlayerChildren(CIntObject * widget, const PlayerColor & player);
	void updateActiveStateChildren(CIntObject * widget);

	void updateMapLayerButtonsHelp();
	void updateMapLayerButtonIcon();
public:
	explicit AdventureMapWidget( std::shared_ptr<AdventureMapShortcuts> shortcuts );

	std::shared_ptr<CHeroList> getHeroList();
	std::shared_ptr<CTownList> getTownList();
	std::shared_ptr<CMinimap> getMinimap();
	std::shared_ptr<MapView> getMapView();
	std::shared_ptr<CInfoBar> getInfoBar();

	void setPlayerColor(const PlayerColor & player);

	void onMapViewMoved(const Rect & visibleArea, int mapLevel);
	void updateActiveState();

	/// 重建水墨武侠浮件（选中变化、英雄或城镇变化、新回合时调）
	void refreshInkHud();
	/// 屏幕上这一点是不是压着一个浮件（地图铺满整屏时，浮件下面的地图不接事件）
	bool blocksMapAt(const Point & position) const;
};

/// Small helper class that provides ownership for shared_ptr's of child elements
class CAdventureMapContainerWidget : public CIntObject
{
	friend class AdventureMapWidget;
	std::vector<std::shared_ptr<CIntObject>> ownedChildren;
	std::string disableCondition;
};

class CAdventureMapOverlayWidget : public CAdventureMapContainerWidget
{
public:
	void show(Canvas & to) override;
};

/// Small helper class that provides player-colorable icon using animation file
class CAdventureMapIcon : public CIntObject
{
	std::shared_ptr<CAnimImage> image;

	size_t index;
	size_t iconsPerPlayer;
public:
	CAdventureMapIcon(const Point & position, const AnimationPath & image, size_t index, size_t iconsPerPlayer);

	void setPlayerColor(const PlayerColor & player);
};
