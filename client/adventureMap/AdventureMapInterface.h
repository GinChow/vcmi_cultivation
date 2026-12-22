/*
 * AdventureMapInterface.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "AdventureMapShortcuts.h"

#include "../../lib/int3.h"

class CGObjectInstance;
class CGHeroInstance;
class CGTownInstance;
class CArmedInstance;
class IShipyard;
struct CGPathNode;
struct ObjectPosInfo;
struct Component;
class int3;
using FowTilesType = std::set<int3>;

class CButton;
class IImage;
class CAnimImage;
class CGStatusBar;
class AdventureMapWidget;
class MapView;
class CResDataBar;
class CHeroList;
class CTownList;
class CInfoBar;
class CMinimap;
class MapAudioPlayer;
class MapFloatingTexts;
enum class EAdventureState;

struct MapDrawingInfo;

/// That's a huge class which handles general adventure map actions and
/// shows the right menu(questlog, spellbook, end turn,..) from where you
/// can get to the towns and heroes.
class AdventureMapInterface : public CIntObject
{
private:
	/// currently acting player
	PlayerColor currentPlayerID;

	/// if true, cursor was changed to scrolling and must be reset back once scroll is over
	bool scrollingWasActive;

	/// if true, then scrolling was blocked via ctrl and should not restart until player move cursor outside scrolling area
	bool scrollingWasBlocked;

	/// map scrolling shortcuts that are currently held by player
	std::set<EShortcut> heldScrollShortcuts;

	/// state of Ctrl, Alt and Shift keys, only ever compared for changes
	using KeyboardModifiers = std::tuple<bool, bool, bool>;

	/// keyboard modifiers that were held when scrolling shortcut was pressed
	KeyboardModifiers heldScrollModifiers;

	/// how much should the background dimmed, when windows are on the top
	int backgroundDimLevel;

	/// spell for which player is selecting target, or nullptr if none
	const CSpell *spellBeingCasted;

	/// tile the map view is centered on, kept up to date by onMapViewMoved
	int3 mapViewCenter;

	/// number of other players whose turn has already started since our own last turn ended,
	/// used to show how close we are to our own turn coming back around
	int enemyTurnsCompletedThisRound = 0;

	std::shared_ptr<MapAudioPlayer> mapAudio;
	std::shared_ptr<AdventureMapWidget> widget;
	std::shared_ptr<AdventureMapShortcuts> shortcuts;
	std::shared_ptr<CIntObject> watches;

	/// 英雄头顶的拾取飘字（2026-12-04）
	std::unique_ptr<MapFloatingTexts> floatingTexts;

	/// 上一帧有没有飘字：软件渲染下飘完后还要整张重画一帧，擦掉最后的残影
	bool floatingTextsWereActive = false;

	/// 画飘字：只在普通地图视图（本方行动）里画，察看世界等缩小视图里格子位置对不上
	void renderFloatingTexts(Canvas & to);

private:
	void setState(EAdventureState state);

	/// updates active state of game window whenever game state changes
	void adjustActiveness();

	/// check and if necessary reacts on scrolling by moving cursor to screen edge
	void handleMapScrollingUpdate(uint32_t msPassed);

	void showMoveDetailsInStatusbar(const CGHeroInstance & hero, const CGPathNode & pathNode);

	const CGObjectInstance *getActiveObject(const int3 &tile);

	/// exits currently opened world view mode and returns to normal map
	void exitCastingMode();

	/// casts current spell at specified location
	void performSpellcasting(const int3 & castTarget);

	/// performs clientside validation of valid targets for adventure spells
	bool isValidAdventureSpellTarget(int3 targetPosition) const;

	/// dim interface if some windows opened
	void dim(Canvas & to);

	/// exits disembark mode
	void exitDisembarkMode();

	/// performs disembark to specified location
	void performDisembark(const int3 & destTarget);

	/// scrolls map using held scrolling shortcuts
	void handleKeyboardScrollingUpdate(uint32_t timePassed);

	/// keyboard modifiers that are currently held
	static KeyboardModifiers currentKeyboardModifiers();

	/// checks if tile is a valid disembark target
	bool isValidDisembarkTarget(int3 targetPosition) const;
protected:
	/// CIntObject interface implementation

	void activate() override;
	void deactivate() override;

	void tick(uint32_t msPassed) override;
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;

	void keyPressed(EShortcut key) override;
	void keyReleased(EShortcut key) override;

	void onScreenResize() override;

public:
	/// 冒险地图此刻的状态（本方行动、等别家、AI 行动……）。大地图昼夜按它判断是不是本方回合
	EAdventureState getState() const;

	AdventureMapInterface();
	~AdventureMapInterface() override;

	/// Provides access to the shortcut/action registry (callbacks + enabled states)
	AdventureMapShortcuts & getAdventureShortcuts() const { return *shortcuts; }

	void hotkeyAbortCastingMode();
	void hotkeyExitWorldView();
	void hotkeyEndingTurn();
	void hotkeyNextTown();
	void hotkeySwitchMapLevel();
	void hotkeyZoom(int delta, bool useDeadZone);
	void hotkeyScreenshotWholeMap();

	/// Called by PlayerInterface when specified player is ready to start his turn
	void onHotseatWaitStarted(PlayerColor playerID);

	/// Called by PlayerInterface when AI or remote human player starts his turn
	void onEnemyTurnStarted(PlayerColor playerID, bool isHuman);

	/// Called when another player starts his turn while local player is still making his own (simultaneous turns)
	void onParallelTurnStarted(PlayerColor playerID);

	/// Called by PlayerInterface when local human player starts his turn
	void onPlayerTurnStarted(PlayerColor playerID);

	/// Called by PlayerInterface when interface should be switched to specified player without starting turn
	void onCurrentPlayerChanged(PlayerColor playerID);

	/// Called by PlayerInterface when specific map tile changed and must be updated on minimap
	void onMapTilesChanged(std::optional<FowTilesType> positions);

	/// Called by PlayerInterface when hero starts movement
	void onHeroMovementStarted(const CGHeroInstance * hero);

	/// Called by PlayerInterface when hero state changed and hero list must be updated
	void onHeroChanged(const CGHeroInstance * hero);

	/// Called by PlayerInterface when town state changed and town list must be updated
	void onTownChanged(const CGTownInstance * town);

	/// Called when currently selected object changes
	void onSelectionChanged(const CArmedInstance *sel);

	/// Called when town order changes
	void onTownOrderChanged();

	/// Called when hero order changes
	void onHeroOrderChanged();

	/// Called when map audio should be paused, e.g. on combat or town screen access
	void onAudioPaused();

	/// Called when map audio should be resume, opposite to onPaused
	void onAudioResumed();

	/// Requests to display provided information inside infobox
	void showInfoBoxMessage(const std::vector<Component> & components, std::string message, int timer);

	/// 拾取资源时在当前英雄头顶飘字（2026-12-04）。组件不全是资源、不在普通地图视图、没有当前英雄
	/// 或英雄不在视野里时不飘，返回 false，由调用方照旧放进信息栏
	bool showPickupFloatingText(const std::vector<Component> & components);

	/// Changes position on map to center selected location
	void centerOnTile(int3 on);
	/// 屏幕上这一点压着大地图浮件（水墨武侠界面地图铺满整屏，浮件下面的地图不接事件）
	bool isHudAt(const Point & position) const;
	void centerOnObject(const CGObjectInstance *obj);

	/// tile the map view is currently centered on
	int3 getMapViewCenter() const;

	/// called by MapView whenever currently visible area changes
	/// visibleArea describes now visible map section measured in tiles
	void onMapViewMoved(const Rect & visibleArea, int mapLevel);

	/// called by MapView whenever tile is clicked
	void onTileLeftClicked(const int3 & targetPosition);

	/// called by MapView whenever tile is hovered
	void onTileHovered(const int3 & targetPosition);

	/// called by MapView whenever tile is clicked
	void onTileRightClicked(const int3 & mapPos);

	/// called by spell window when spell to cast has been selected
	void enterCastingMode(const CSpell * sp);

	/// returns area of screen covered by terrain (main game area)
	Rect terrainAreaPixels() const;

	/// 地图上一格现在画在屏幕的哪里；不是正在显示的那一层时返回空矩形
	Rect tileScreenArea(const int3 & tile) const;

	/// opens world view at default scale
	void openWorldView();

	/// opens world view at specific scale
	void openWorldView(int tileSize);

	/// opens world view with specific info, e.g. after View Earth/Air is shown
	void openWorldView(const std::vector<ObjectPosInfo>& objectPositions, bool showTerrain);

	/// update state of buttons
	void updateActiveState();

	/// called by shortcut handler to enter disembark mode
	void enterDisembarkMode();
};

extern std::shared_ptr<AdventureMapInterface> adventureInt;
