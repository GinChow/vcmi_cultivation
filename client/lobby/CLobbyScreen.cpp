/*
 * CLobbyScreen.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CLobbyScreen.h"

#include "CBonusSelection.h"
#include "TurnOptionsTab.h"
#include "ExtraOptionsTab.h"
#include "OptionsTab.h"
#include "RandomMapTab.h"
#include "SelectionTab.h"
#include "InkLobbyWidgets.h"
#include "BattleOnlyModeTab.h"

#include "../CServerHandler.h"
#include "../GameEngine.h"
#include "../GameChatHandler.h"
#include "../GameInstance.h"
#include "../gui/WindowHandler.h"
#include "../gui/Shortcut.h"
#include "../widgets/Buttons.h"
#include "../widgets/WidgetLayout.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../windows/InfoWindows.h"
#include "render/Colors.h"
#include "../globalLobby/GlobalLobbyClient.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/campaign/CampaignHandler.h"
#include "../../lib/mapping/CMapInfo.h"
#include "../../lib/networkPacks/PacksForLobby.h"
#include "../../lib/rmg/CMapGenOptions.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/json/JsonNode.h"

CLobbyScreen::CLobbyScreen(ESelectionScreen screenType, bool hideScreen)
	: CSelectionBase(screenType), bonusSel(nullptr)
{
	OBJECT_CONSTRUCTION;
	const bool inkNew = !inkNewLayout(screenType).isNull();
	tabSel = std::make_shared<SelectionTab>(screenType);
	curTab = tabSel;

	auto initLobby = [&]()
	{
		tabSel->callOnSelect = [this](std::shared_ptr<CMapInfo> mapInfo)
		{
			GAME->server().setMapInfo(mapInfo, nullptr);
			if(curTab != tabBattleOnlyMode)
				updateStartButtonState();
		};

		buttonSelect = std::make_shared<CButton>(Point(411, 80), AnimationPath::builtin("GSPBUTT.DEF"), LIBRARY->generaltexth->zelp[45], 0, EShortcut::LOBBY_SELECT_SCENARIO);
		buttonSelect->addCallback([this]()
		{
			toggleTab(tabSel);
			if (getMapInfo() && getMapInfo()->isRandomMap)
				GAME->server().setMapInfo(tabSel->getSelectedMapInfo());
		});

		buttonOptions = std::make_shared<CButton>(Point(411, 510), AnimationPath::builtin("GSPBUTT.DEF"), LIBRARY->generaltexth->zelp[46], std::bind(&CLobbyScreen::toggleTab, this, tabOpt), EShortcut::LOBBY_ADDITIONAL_OPTIONS);
		// 水墨开局大厅五个页签固定都有，不随界面增强开关变
		if(inkNew || settings["general"]["enableUiEnhancements"].Bool())
		{
			if(screenType == ESelectionScreen::newGame && !ENGINE->isDemoData())
				buttonBattleMode = std::make_shared<CButton>(Point(619, 80), AnimationPath::builtin("GSPButton2Arrow"), CButton::tooltip("", LIBRARY->generaltexth->translate("vcmi.lobby.battleOnlyMode.help")), [this](){
					updateAfterStateChange(); // creates tabBattleOnlyMode -> cannot created by init of object because GAME->server().isGuest() isn't valid at that point
					toggleTab(tabBattleOnlyMode);
				}, EShortcut::LOBBY_BATTLE_MODE);
			buttonExtraOptions = std::make_shared<CButton>(Point(619, 510), AnimationPath::builtin("GSPButton2Arrow"), LIBRARY->generaltexth->zelp[46], std::bind(&CLobbyScreen::toggleTab, this, tabExtraOptions), EShortcut::LOBBY_EXTRA_OPTIONS);
		}
	};
	if(!inkNew && screenType != ESelectionScreen::campaignList && isMultiplayerNetworkLobby() && !ENGINE->isRoeData())
	{
		buttonChat = std::make_shared<CButton>(Point(619, 105), AnimationPath::builtin("GSPBUT2.DEF"), LIBRARY->generaltexth->zelp[48], std::bind(&CLobbyScreen::toggleChat, this), EShortcut::LOBBY_TOGGLE_CHAT);
		buttonChat->setTextOverlay(card->showChat ? LIBRARY->generaltexth->allTexts[531] : LIBRARY->generaltexth->allTexts[532], FONT_SMALL, Colors::WHITE);
	}

	switch(screenType)
	{
	case ESelectionScreen::newGame:
	{
		tabOpt = std::make_shared<OptionsTab>();
		if(!ENGINE->isRoeData())
			tabTurnOptions = std::make_shared<TurnOptionsTab>();
		tabExtraOptions = std::make_shared<ExtraOptionsTab>();
		tabRand = std::make_shared<RandomMapTab>();
		tabRand->mapInfoChanged += std::bind(&IServerAPI::setMapInfo, &GAME->server(), _1, _2);
		if(!ENGINE->isRoeData())
		{
			buttonRMG = std::make_shared<CButton>(Point(411, 105), AnimationPath::builtin("GSPBUTT.DEF"), LIBRARY->generaltexth->zelp[47], 0, EShortcut::LOBBY_RANDOM_MAP);
			buttonRMG->addCallback([this]()
			{
				toggleTab(tabRand);
				if (getMapInfo() && !getMapInfo()->isRandomMap)
					tabRand->updateMapInfoByHost();
			});
		}

		card->iconDifficulty->addCallback(std::bind(&IServerAPI::setDifficulty, &GAME->server(), _1));

		buttonStart = std::make_shared<CButton>(Point(411, 535), AnimationPath::builtin("SCNRBEG.DEF"), LIBRARY->generaltexth->zelp[103], std::bind(&CLobbyScreen::start, this, false), EShortcut::LOBBY_BEGIN_STANDARD_GAME);
		initLobby();
		break;
	}
	case ESelectionScreen::loadGame:
	{
		tabOpt = std::make_shared<OptionsTab>();
		if(!ENGINE->isRoeData())
			tabTurnOptions = std::make_shared<TurnOptionsTab>();
		tabExtraOptions = std::make_shared<ExtraOptionsTab>();
		buttonStart = std::make_shared<CButton>(Point(411, 535), AnimationPath::builtin("SCNRLOD.DEF"), LIBRARY->generaltexth->zelp[103], std::bind(&CLobbyScreen::start, this, false), EShortcut::LOBBY_LOAD_GAME);
		initLobby();
		break;
	}
	case ESelectionScreen::campaignList:
		tabSel->callOnSelect = std::bind(&IServerAPI::setMapInfo, &GAME->server(), _1, nullptr);
		buttonStart = std::make_shared<CButton>(Point(411, 535), AnimationPath::builtin("SCNRLOD.DEF"), CButton::tooltip(), std::bind(&CLobbyScreen::start, this, true), EShortcut::LOBBY_BEGIN_CAMPAIGN);
		break;
	}

	buttonStart->block(true); // to be unblocked after map list is ready

	buttonBack = std::make_shared<CButton>(Point(581, 535), AnimationPath::builtin("SCNRBACK.DEF"), LIBRARY->generaltexth->zelp[105], [&]()
	{
		bool wasInLobbyRoom = GAME->server().inLobbyRoom();
		GAME->server().sendClientDisconnecting();
		close();

		if (wasInLobbyRoom)
			GAME->server().getGlobalLobby().activateInterface();
	}, EShortcut::GLOBAL_CANCEL);

	// 按钮换位置、换图（大厅布局 lobby.json 的 "buttons"，没写的保持原版）
	const JsonNode & buttonsLayout = lobbyLayout()["buttons"];
	const bool ink = !inkLobbyLayout(screenType).isNull();
	WidgetLayout::applyButton(buttonSelect, buttonsLayout["select"]);
	WidgetLayout::applyButton(buttonRMG, buttonsLayout["randomMap"]);
	WidgetLayout::applyButton(buttonOptions, buttonsLayout["options"]);
	WidgetLayout::applyButton(buttonExtraOptions, buttonsLayout["extraOptions"]);
	WidgetLayout::applyButton(buttonBattleMode, buttonsLayout["battleMode"]);
	WidgetLayout::applyButton(buttonChat, buttonsLayout["chat"]);
	const char * startKey = screenType == ESelectionScreen::newGame ? "startNewGame" : (screenType == ESelectionScreen::loadGame ? "startLoadGame" : "startCampaign");
	WidgetLayout::applyButton(buttonStart, buttonLayout(startKey));
	WidgetLayout::applyButton(buttonBack, buttonLayout("back"));
	if(ink)
	{
		// 水墨载入页只有存档列表：存档的选项页、附加选项页不露出来
		for(const auto & button : {buttonSelect, buttonOptions, buttonExtraOptions})
			if(button)
				button->disable();
	}
	if(inkNew)
		buildInkFrame();

	// Make sure scenario selection is centered
	// 布局写了 "contentOffset" 时不论界面增强开没开都按它平移（底图按固定位置画）；没写时保持原版
	const JsonNode & offsetLayout = lobbyLayout()["contentOffset"];
	if(!ink && !inkNew && (offsetLayout.isStruct() || settings["general"]["enableUiEnhancements"].Bool()))
	{
		if((screenType == ESelectionScreen::newGame || screenType == ESelectionScreen::loadGame) && !ENGINE->isDemoData())
		{
			const Point contentOffset = WidgetLayout::point(offsetLayout, Point(19, 0));
			for(CIntObject * child : children)
			{
				if(!child || child == background.get())
					continue;
	
				child->moveBy(contentOffset);
			}
		}
	}

	if(hideScreen) // workaround to avoid confusing players by custom campaign list displaying for a few ms -> instead of this draw a black screen while "loading"
	{
		blackScreen = std::make_shared<GraphicalPrimitiveCanvas>(Rect(Point(0, 0), pos.dimensions()));
		blackScreen->addBox(Point(0, 0), pos.dimensions(), Colors::BLACK);
	}

	onRemoteClientLobbyStateChanged();
}

void CLobbyScreen::buildInkFrame()
{
	const JsonNode & layout = inkNewLayout(screenType);
	for(const auto & [name, button] : std::map<std::string, std::shared_ptr<CButton>>{
		{"select", buttonSelect}, {"options", buttonOptions}, {"randomMap", buttonRMG}, {"extraOptions", buttonExtraOptions}, {"battleMode", buttonBattleMode}})
		WidgetLayout::applyButton(button, layout["nav"][name]);

	const JsonNode & arrow = layout["backArrow"];
	inkBackArrow = std::make_shared<CButton>(WidgetLayout::point(arrow, Point()), AnimationPath::fromJson(arrow["image"]), LIBRARY->generaltexth->zelp[105], [this]()
	{
		buttonBack->clickPressed(buttonBack->pos.center());
		buttonBack->clickReleased(buttonBack->pos.center());
	});
	inkSubtitle = WidgetLayout::label(layout["subtitle"], Point(), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE);
	inkSubtitle->setAutoRedraw(false);

	if(card->hasInkChat())
	{
		const JsonNode & tabs = layout["network"]["tabs"];
		inkScenarioTab = std::make_shared<CButton>(WidgetLayout::point(tabs["scenario"], Point()), AnimationPath::fromJson(tabs["scenario"]["image"]),
			CButton::tooltipLocalized("vcmi.inkLobby.network.scenario"), [this](){ showInkCard(false); });
		inkChatTab = std::make_shared<CButton>(WidgetLayout::point(tabs["chat"], Point()), AnimationPath::fromJson(tabs["chat"]["image"]),
			CButton::tooltipLocalized("vcmi.inkLobby.network.chat"), [this](){ showInkCard(true); });
		updateInkCardTabs();
	}

	for(const auto & button : {buttonSelect, buttonOptions, buttonRMG, buttonExtraOptions, buttonBattleMode, buttonStart, buttonBack, inkBackArrow, inkScenarioTab, inkChatTab})
		if(button)
			button->setHoverable(true);
	updateInkFrame();
}

std::string CLobbyScreen::inkModeName()
{
	if(isNetworkLobby())
		return InkLobby::text(isLobbyGuest() ? "mode.guest" : "mode.host");
	return InkLobby::text(GAME->server().loadMode == ELoadMode::MULTI ? "mode.hotseat" : "mode.single");
}

void CLobbyScreen::showInkCard(bool chat)
{
	if(chat)
		inkUnread = false;
	card->setChat(chat);
	updateInkCardTabs();
	ENGINE->windows().totalRedraw();
}

void CLobbyScreen::updateInkCardTabs()
{
	if(!inkChatTab)
		return;
	const JsonNode & tabs = inkNewLayout(screenType)["network"]["tabs"];
	inkScenarioTab->setImage(AnimationPath::fromJson(tabs["scenario"][card->showChat ? "image" : "selectedImage"]));
	inkChatTab->setImage(AnimationPath::fromJson(tabs["chat"][card->showChat ? "selectedImage" : (inkUnread ? "unreadImage" : "image")]));
}

void CLobbyScreen::addChatMessage(const std::string & sender, const std::string & text, const std::string & time)
{
	if(card->addInkMessage(sender, text, time))
	{
		if(card->showChat)
			return;
		// 正看着场景时不把人拽走，只在页签上亮一粒朱点
		inkUnread = true;
		updateInkCardTabs();
		ENGINE->windows().totalRedraw();
		return;
	}

	MetaString formatted = MetaString::createFromRawString("[%s] %s: %s");
	formatted.replaceRawString(time);
	formatted.replaceRawString(sender);
	formatted.replaceRawString(text);
	card->chat->addNewMessage(formatted.toString(&GAME->translator()));
	if(!card->showChat)
		toggleChat();
}

void CLobbyScreen::keyPressed(EShortcut key)
{
	if(key == EShortcut::LOBBY_TOGGLE_CHAT && inkChatTab)
		showInkCard(!card->showChat);
	else
		CSelectionBase::keyPressed(key);
}

void CLobbyScreen::updateInkFrame()
{
	const JsonNode & layout = inkNewLayout(screenType);
	if(layout.isNull())
		return;

	const std::vector<std::tuple<std::string, std::shared_ptr<CButton>, std::shared_ptr<CIntObject>>> pages = {
		{"select", buttonSelect, tabSel}, {"options", buttonOptions, tabOpt}, {"randomMap", buttonRMG, tabRand},
		{"extraOptions", buttonExtraOptions, tabExtraOptions}, {"battleMode", buttonBattleMode, tabBattleOnlyMode}};
	// 作客时页跟着东家翻：别的页签点不动，正开着的那页照样亮着；除了自己那一行、自己那一方，页上都只能看
	const bool guest = isLobbyGuest();
	static const std::set<std::string> guestPages = {"options", "battleMode"};
	for(const auto & [name, button, tab] : pages)
	{
		const bool current = tab && tab == curTab;
		if(button)
		{
			button->setImage(AnimationPath::fromJson(layout["nav"][name][current ? "selectedImage" : "image"]));
			if(isNetworkLobby())
				button->block(guest && !current);
		}
		if(current)
		{
			const std::string page = InkLobby::text(screenType == ESelectionScreen::loadGame && name == "select" ? "tab.save" : "tab." + name);
			inkSubtitle->setText(InkLobby::format(guest && !guestPages.count(name) ? "subtitle.hostOnly" : "subtitle", {inkModeName(), page}));
		}
	}
	if(isNetworkLobby())
		for(const std::shared_ptr<CIntObject> & tab : std::initializer_list<std::shared_ptr<CIntObject>>{tabSel, tabRand, tabExtraOptions})
			if(tab)
				tab->setInputEnabled(!guest);

	const bool battle = tabBattleOnlyMode && curTab == tabBattleOnlyMode;
	const JsonNode & start = layout["buttons"][screenType == ESelectionScreen::loadGame ? "startLoadGame" : "startNewGame"];
	buttonStart->setImage(AnimationPath::fromJson(guest ? layout["network"]["guestStart"] : start[battle ? "battleImage" : "image"]));
	card->changeSelection();
	ENGINE->windows().totalRedraw();
}

CLobbyScreen::~CLobbyScreen()
{
	// TODO: For now we always destroy whole lobby when leaving bonus selection screen
	if(GAME->server().getState() == EClientState::LOBBY_CAMPAIGN)
		GAME->server().sendClientDisconnecting();
}

bool CLobbyScreen::isMultiplayerNetworkLobby() const
{
	return isNetworkLobby();
}

bool CLobbyScreen::isMultiplayerHost() const
{
	return isMultiplayerNetworkLobby() && GAME->server().isHost();
}

bool CLobbyScreen::canStartLobbyGame() const
{
	if(GAME->server().isGuest() || GAME->server().mi == nullptr)
		return false;

	if(isMultiplayerHost() && !GAME->server().hasRemoteClientInLobby())
		return false;

	return true;
}

bool CLobbyScreen::isLanOrOnlineMultiplayerHost() const
{
	return (buttonChat || inkChatTab) && isMultiplayerHost() && (GAME->server().serverMode == EServerMode::LOCAL || GAME->server().serverMode == EServerMode::LOBBY_HOST);
}

void CLobbyScreen::updateCompatibilityNotice(size_t requiredHumanPlayers)
{
	const size_t hiddenIncompatibleMaps = tabSel->getHiddenIncompatibleMapsCount();
	if(hiddenIncompatibleMaps && screenType == ESelectionScreen::newGame && GAME->server().loadMode == ELoadMode::MULTI)
	{
		MetaString warningText;
		warningText.appendTextID("vcmi.lobby.system.hidingIncompatibleMaps");
		warningText.replaceNumber(requiredHumanPlayers);
		const std::string warningTextFormatted = warningText.toString(&GAME->translator());

		if(lastCompatibilityNotice != warningTextFormatted)
		{
			logGlobal->info("%s", warningTextFormatted);
			if(!GAME->server().hotseatMode)
				GAME->server().getGameChat().onNewLobbyMessageReceived("System", warningTextFormatted);
			lastCompatibilityNotice = warningTextFormatted;
		}
	}
	else
	{
		lastCompatibilityNotice.clear();
	}
}

void CLobbyScreen::updateHostLobbyChatState()
{
	if(!buttonChat || !isLanOrOnlineMultiplayerHost())
		return;

	buttonChat->setTextOverlay(card->showChat ? LIBRARY->generaltexth->allTexts[531] : LIBRARY->generaltexth->allTexts[532], FONT_SMALL, Colors::WHITE);

}

void CLobbyScreen::updateStartButtonState()
{
	buttonStart->block(!canStartLobbyGame());
}

void CLobbyScreen::onRemoteClientLobbyStateChanged()
{
	if(!isLanOrOnlineMultiplayerHost())
	{
		updateHostLobbyChatState();
		return;
	}

	const bool hasRemoteClient = GAME->server().hasRemoteClientInLobby();

	if(hasRemoteClient)
	{
		waitingForPlayersMessageShown = false;
	}
	else if(!waitingForPlayersMessageShown)
	{
		// Show this message exactly once per "everyone disconnected" event,
		// regardless of how many state refreshes the lobby screen performs.
		GAME->server().getGameChat().onNewLobbyMessageReceived("System", LIBRARY->generaltexth->translate("vcmi.lobby.system.waitingForPlayers"));
		waitingForPlayersMessageShown = true;
	}

	updateHostLobbyChatState();
}

void CLobbyScreen::toggleTab(std::shared_ptr<CIntObject> tab)
{
	const bool inkNew = !inkNewLayout(screenType).isNull();
	if(inkNew && tab == curTab)
	{
		// 整屏页没有“收起”这回事；正翻看生成过的旧图时，再点“选择场景”回到全部场景
		if(tab == tabSel && tabSel->showRandom)
		{
			tabSel->showRandom = false;
			tabSel->setCurrentFolder("");
			tabSel->filter(0, true);
		}
		return;
	}

	if(tab == curTab)
		GAME->server().sendGuiAction(LobbyGuiAction::NO_TAB);
	else if(tab == tabOpt)
		GAME->server().sendGuiAction(LobbyGuiAction::OPEN_OPTIONS);
	else if(tab == tabSel)
		GAME->server().sendGuiAction(LobbyGuiAction::OPEN_SCENARIO_LIST);
	else if(tab == tabRand)
		GAME->server().sendGuiAction(LobbyGuiAction::OPEN_RANDOM_MAP_OPTIONS);
	else if(tab == tabTurnOptions)
		GAME->server().sendGuiAction(LobbyGuiAction::OPEN_TURN_OPTIONS);
	else if(tab == tabExtraOptions)
		GAME->server().sendGuiAction(LobbyGuiAction::OPEN_EXTRA_OPTIONS);
	else if(tab == tabBattleOnlyMode)
		GAME->server().sendGuiAction(LobbyGuiAction::BATTLE_MODE);

	if(tab == tabBattleOnlyMode)
	{
		tabBattleOnlyMode->setStartButtonEnabled();
		card->clearSelection();
	}
	else
	{
		updateStartButtonState();
		card->changeSelection();
	}

	CSelectionBase::toggleTab(tab);
	if(inkNew)
		updateInkFrame();
}

void CLobbyScreen::start(bool campaign)
{
	if(curTab == tabBattleOnlyMode)
		tabBattleOnlyMode->startBattle();
	else if(campaign)
		startCampaign();
	else
		startScenario(false);
}

void CLobbyScreen::startCampaign()
{
	if(!GAME->server().mi)
		return;

	try {
		auto ourCampaign = CampaignHandler::getCampaign(GAME->server().mi->fileURI);
		GAME->server().setCampaignState(ourCampaign);
	}
	catch (const std::runtime_error &e)
	{
		// handle possible exception on map loading. For example campaign that contains map in unsupported format
		// for example, wog campaigns or hota campaigns without hota map support mod
		MetaString message;
		message.appendTextID("vcmi.client.errors.invalidMap");
		message.replaceRawString(e.what());

		CInfoWindow::showInfoDialog(message.toString(&GAME->translator()), {});
	}
}

void CLobbyScreen::startScenario(bool allowOnlyAI)
{
	if (tabRand && GAME->server().si->mapGenOptions)
	{
		// Save RMG settings at game start
		tabRand->saveOptions(*GAME->server().si->mapGenOptions);
	}

	// Save chosen difficulty
	Settings lastDifficulty = settings.write["general"]["lastDifficulty"];
	lastDifficulty->Integer() = getCurrentDifficulty();

	if (GAME->server().validateGameStart(allowOnlyAI))
	{
		GAME->server().sendStartGame(allowOnlyAI);
		buttonStart->block(true);
	}
}

void CLobbyScreen::toggleMode(bool host)
{
	tabSel->toggleMode();
	if(screenType == ESelectionScreen::campaignList)
	{
		buttonStart->block(!host);
		return;
	}

	// 布局的按钮图自带字时（"buttons"."bakedLabels"）不再叠原版说明字
	const bool bakedLabels = lobbyLayout()["buttons"]["bakedLabels"].Bool() || !inkNewLayout(screenType).isNull();
	auto buttonColor = host ? Colors::WHITE : Colors::ORANGE;
	if(!bakedLabels)
	{
		buttonSelect->setTextOverlay("  " + LIBRARY->generaltexth->allTexts[500], FONT_SMALL, buttonColor);
		buttonOptions->setTextOverlay(LIBRARY->generaltexth->allTexts[501], FONT_SMALL, buttonColor);

		if (buttonBattleMode)
			buttonBattleMode->setTextOverlay(LIBRARY->generaltexth->translate("vcmi.lobby.battleOnlyMode"), FONT_SMALL, buttonColor);

		if (buttonExtraOptions)
			buttonExtraOptions->setTextOverlay(LIBRARY->generaltexth->translate("vcmi.optionsTab.extraOptions.hover"), FONT_SMALL, buttonColor);

		if(buttonRMG)
			buttonRMG->setTextOverlay("  " + LIBRARY->generaltexth->allTexts[740], FONT_SMALL, buttonColor);
	}
	if(buttonRMG)
		buttonRMG->block(!host);
	buttonSelect->block(!host);
	buttonOptions->block(!host);

	if (buttonBattleMode)
		buttonBattleMode->block(!host);

	if (buttonExtraOptions)
		buttonExtraOptions->block(!host);

	if(GAME->server().mi)
	{
		tabOpt->recreate();
		tabTurnOptions->recreate();
		tabExtraOptions->recreate();
	}

	updateStartButtonState();
	updateInkFrame();
}

void CLobbyScreen::toggleChat()
{
	if(!buttonChat)
		return;

	card->toggleChat();
	if(card->showChat)
		buttonChat->setTextOverlay(LIBRARY->generaltexth->allTexts[531], FONT_SMALL, Colors::WHITE);
	else
		buttonChat->setTextOverlay(LIBRARY->generaltexth->allTexts[532], FONT_SMALL, Colors::WHITE);
}

void CLobbyScreen::updateAfterStateChange()
{
	OBJECT_CONSTRUCTION;
	onRemoteClientLobbyStateChanged();
	const bool shouldFilterByPlayerCount = screenType == ESelectionScreen::newGame && GAME->server().loadMode == ELoadMode::MULTI;
	const size_t requiredHumanPlayers = shouldFilterByPlayerCount ? std::max<size_t>(2, GAME->server().playerNames.size()) : 0;
	if(!compatibilityFilterInitialized || (shouldFilterByPlayerCount && requiredHumanPlayers != lastRequiredHumanPlayers))
	{
		tabSel->rememberCurrentSelection();
		tabSel->filter(-1, requiredHumanPlayers);
		tabSel->restoreLastSelection();
		updateCompatibilityNotice(requiredHumanPlayers);
		compatibilityFilterInitialized = true;
		lastRequiredHumanPlayers = requiredHumanPlayers;
	}

	if(!tabBattleOnlyMode)
	{
		tabBattleOnlyMode = std::make_shared<BattleOnlyModeTab>();
		tabBattleOnlyMode->setEnabled(false);

		// Make sure scenario selection is centered
		if(inkNewLayout(screenType).isNull() && settings["general"]["enableUiEnhancements"].Bool())
		{
			if((screenType == ESelectionScreen::newGame || screenType == ESelectionScreen::loadGame) && !ENGINE->isDemoData())
				tabBattleOnlyMode->moveBy(Point(19, 0));
		}

		if(GAME->server().battleMode)
			toggleTab(tabBattleOnlyMode);
	}

	if(GAME->server().isHost() && screenType == ESelectionScreen::newGame)
	{
		bool isMultiplayer = GAME->server().loadMode == ELoadMode::MULTI;
		ExtraOptionsInfo info = SEL->getStartInfo()->extraOptionsInfo;
		info.cheatsAllowed = isMultiplayer ? persistentStorage["startExtraOptions"]["multiPlayer"]["cheatsAllowed"].Bool() : !persistentStorage["startExtraOptions"]["singlePlayer"]["cheatsNotAllowed"].Bool();
		info.unlimitedReplay = persistentStorage["startExtraOptions"][isMultiplayer ? "multiPlayer" : "singlePlayer"]["unlimitedReplay"].Bool();
		info.recordGame = persistentStorage["startExtraOptions"][isMultiplayer ? "multiPlayer" : "singlePlayer"]["recordGame"].Bool();
		if(info != GAME->server().si->extraOptionsInfo)
			GAME->server().setExtraOptionsInfo(info);
	}

	if(GAME->server().mi)
	{
		if (tabOpt)
			tabOpt->recreate();
		if (tabTurnOptions)
			tabTurnOptions->recreate();
		if (tabExtraOptions)
			tabExtraOptions->recreate();
	}

	if(curTab != tabBattleOnlyMode)
	{
		updateStartButtonState();
		card->changeSelection();
	}
	else if(!inkNewLayout(screenType).isNull())
	{
		card->changeSelection(); // 难度、在座名单要跟着变
		if(isNetworkLobby())
			tabBattleOnlyMode->refreshSides();
	}

	// 水墨右栏的难度键由它自己按状态摆（见 InkScenarioDetail::addDifficulty）
	if(card->iconDifficulty && inkNewLayout(screenType).isNull())
	{
		if (screenType == ESelectionScreen::loadGame)
		{
			// When loading the game, only one button in the difficulty toggle group should be enabled, so here disable all other buttons first, then make selection
			card->iconDifficulty->setSelectedOnly(GAME->server().si->difficulty);
		}
		else
		{
			card->iconDifficulty->setSelected(GAME->server().si->difficulty);
		}
	}
	
	if(curTab && curTab == tabRand && GAME->server().si->mapGenOptions)
		tabRand->setMapGenOptions(GAME->server().si->mapGenOptions);
}

const StartInfo * CLobbyScreen::getStartInfo()
{
	return GAME->server().si.get();
}

const CMapInfo * CLobbyScreen::getMapInfo()
{
	return GAME->server().mi.get();
}
