/*
 * BattleWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../gui/InterfaceObjectConfigurable.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/battle/CBattleInfoCallback.h"
#include "../../lib/battle/PossiblePlayerBattleAction.h"

class CStack;
class MetaString;
class CGTownInstance;

class CButton;
class BattleInterface;
class BattleConsole;
class BattleRenderer;
class StackQueue;
class HeroInfoBasicPanel;
class StackInfoBasicPanel;
class QuickSpellPanel;
class UnitActionPanel;
class BattleDesk;
class BattleDeskBackdrop;
class BattleEnemyBanner;
class BattleLogScroll;
class BattleActionMenu;

/// GUI object that handles functionality of panel at the bottom of combat screen
class BattleWindow : public InterfaceObjectConfigurable
{
	BattleInterface & owner;
	bool jadeTheme = false;
	bool horizontalQuickSpells = false;

	/// 整案模式（2026-12-04）：布局 JSON 有 "desk" 段时战斗窗铺满全屏，底部书案、左上卷轴战报、顶上出手顺序，
	/// 战场按原大放在水平正中、底边压进书案，四周画宽幅底图（见 BattleDesk.h）
	bool deskMode = false;
	JsonNode deskConfig;
	/// 战场底图整张的尺寸（战场控件的高度在整案模式下截到书案上沿，这里记原图大小）
	Point fieldImageSize;
	std::shared_ptr<BattleDesk> desk;
	std::shared_ptr<BattleEnemyBanner> enemyBanner; ///< 水墨书案的右上角对手题签（desk.enemy）
	std::shared_ptr<BattleLogScroll> logScroll;
	std::unique_ptr<BattleDeskBackdrop> backdrop;
	/// 书案上代码建的按钮（系统方键、防御 / 待机、布阵的两枚长键、功法谱），重建时按名字摘掉
	std::vector<std::string> deskButtonNames;

	/// 修仙两步回合的行动菜单（攻击 / 施法 / 防御 / 等待，见 BattleActionMenu.h）
	std::shared_ptr<BattleActionMenu> actionMenu;
	void createActionMenu();
	/// 菜单“施法”：修士肉身打开功法谱，会法术的兵种进入兵种法术选目标
	void castFromMenu();
	bool canCastFromMenu() const;

	void createDesk();
	void createDeskButtons();
	void addDeskButton(const std::string & name, const Point & position, const JsonNode & image, const std::string & help, EShortcut key);

	std::shared_ptr<StackQueue> queue;
	std::shared_ptr<BattleConsole> console;
	std::shared_ptr<HeroInfoBasicPanel> attackerHeroWindow;
	std::shared_ptr<HeroInfoBasicPanel> defenderHeroWindow;
	std::shared_ptr<StackInfoBasicPanel> attackerStackWindow;
	std::shared_ptr<StackInfoBasicPanel> defenderStackWindow;

	std::shared_ptr<QuickSpellPanel> quickSpellWindow;
	std::shared_ptr<UnitActionPanel> unitActionWindow;

	std::shared_ptr<CIntObject> attackerTimerWidget;
	std::shared_ptr<CIntObject> defenderTimerWidget;

	/// button press handling functions
	void bOptionsf();
	void bSurrenderf();
	void bFleef();

	/// true if the player's hero in this battle is essential to the scenario, so losing it (retreat/surrender) ends the game
	bool ownHeroLossEndsScenario() const;
	void bAutofightf();
	void bSpellf();
	void bWaitf();
	void bDefencef();
	/// Esc：退出施法 / 原地出手选目标；都没开时撤回这次行动走过的一段（见 undoWalk）
	void bCancelf();
	/// 修仙两步回合：单位走过一段、还没出手且那一段没触发东西时，走回出发格（恢复成没走过）；做了返回 true
	bool undoWalk();
	void bConsoleUpf();
	void bConsoleDownf();
	void bTacticNextStack();
	void bTacticPhaseEnd();
	void bOpenActiveUnit();
	void bOpenHoveredUnit();

	/// functions for handling actions after they were confirmed by popup window
	void reallyFlee();
	void reallySurrender(bool allowMarketplaceOffer = true, bool marketplaceSaleFailed = false);
	void offerMarketplaceForSurrender();
	bool canOfferMarketplaceForSurrender() const;
	const CGTownInstance * findTownWithMarketplace() const;
	
	void useSpellIfPossible(int slot);

	/// flip battle queue visibility to opposite
	void toggleQueueVisibility();
	void createQueue();

	/// flip a boolean battle display setting (hex grid / mouse shadow / movement shadow)
	void toggleBattleSetting(const std::string & name);

	/// flip visibility of the hovered-stack info panel
	void toggleStackInfoWindowsVisibility();

	void toggleStickyHeroWindowsVisibility();
	void toggleStickyQuickSpellVisibility();
	void createStickyHeroInfoWindows();
	void createQuickSpellWindow();
	void createTimerInfoWindows();
	/// 整案模式的墨笔计时条：自己的贴书案左上沿，对手的挂在题签下面，只给走表的真人一方
	void createInkClocks();

	std::shared_ptr<BattleConsole> buildBattleConsole(const JsonNode &) const;

	bool onlyOnePlayerHuman;

	bool hasSpaceForQuickActions() const;
	bool quickActionsPanelActive() const;
	bool placeInfoWindowsOutside() const;
	/// 逻辑宽 1010～1049：两侧放不下“修士浮窗 + 侧面板”并排，改成上下叠放（见 setPositionCompactSides）
	bool compactSidePanels() const;
	void setPositionCompactSides();

public:
	BattleWindow(BattleInterface & owner );
	~BattleWindow();

	/// 整案模式（书案底栏、卷轴战报）
	bool isDeskMode() const { return deskMode; }
	/// 这一场要用的 2.5D 场景名，用不了就是空。town 是守的城（野战为空）
	static ImagePath plannedScene(const CGTownInstance * town, const BattleField & battlefield);
	/// 一句战报转成字：整案模式交给卷轴按配色上色，否则原样
	std::string formatBattleLog(const MetaString & line) const;
	/// 打开整份战报大窗口（点卷轴画心、点底部说明栏都走这里）：整案模式开青金大窗口（desk.logWindow），否则原版
	void showBattleLogWindow() const;

	/// Closes window once battle finished
	void close();

	/// Toggle StackQueue visibility
	void hideQueue();
	void showQueue();

	/// Toggle permanent hero info windows visibility (HD mod feature)
	void hideStickyHeroWindows();
	void showStickyHeroWindows();

	/// Toggle permanent quickspell windows visibility
	void hideStickyQuickSpellWindow();
	void showStickyQuickSpellWindow();

	/// Event handler for netpack changing hero mana points
	void heroManaPointsChanged(const CGHeroInstance * hero);

	/// block all UI elements when player is not allowed to act, e.g. during enemy turn
	void blockUI(bool on);

	/// Refresh queue after turn order changes
	void updateQueue();

	// Set positions for hero & stack info window
	void setPositionInfoWindow();

	/// Refresh sticky variant of hero info window after spellcast, side same as in BattleSpellCast::side
	void updateHeroInfoWindow(uint8_t side, const InfoAboutHero & hero);

	/// Refresh sticky variant of hero info window after spellcast, side same as in BattleSpellCast::side
	void updateStackInfoWindow(const CStack * stack);

	/// Get mouse-hovered battle queue unit ID if any found
	std::optional<uint32_t> getQueueHoveredUnitId();

	void activate() override;
	void deactivate() override;
	void keyPressed(EShortcut key) override;
	bool captureThisKey(EShortcut key) override;
	void clickPressed(const Point & cursorPosition) override;
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
	void onScreenResize() override;

	/// Toggle UI to displaying tactics phase
	void tacticPhaseStarted();

	/// Toggle UI to displaying battle log in place of tactics UI
	void tacticPhaseEnded();

	/// Set possible alternative options to fill unit actions panel
	void setPossibleActions(const std::vector<PossiblePlayerBattleAction> & allActions);

	/// ends battle with autocombat
	void endWithAutocombat();
};

