/*
 * CMainMenu.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CMainMenu.h"

#include "../../lib/network/NetworkDiscovery.h"
#include "CCampaignScreen.h"
#include "CHighScoreScreen.h"
#include "CreditsScreen.h"
#include "InkConnectWidgets.h"
#include "InkMultiplayerWidgets.h"

#include "../lobby/CBonusSelection.h"
#include "../lobby/CSelectionBase.h"
#include "../lobby/CLobbyScreen.h"
#include "../lobby/InkSaveInfo.h"
#include "media/IMusicPlayer.h"
#include "media/IVideoPlayer.h"
#include "../gui/CursorHandler.h"
#include "../windows/GUIClasses.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "events/InputHandler.h"
#include "../gui/ShortcutHandler.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "render/Canvas.h"
#include "../globalLobby/GlobalLobbyLoginWindow.h"
#include "../globalLobby/GlobalLobbyClient.h"
#include "../globalLobby/GlobalLobbyWindow.h"
#include "../widgets/CComponent.h"
#include "../widgets/Buttons.h"
#include "../widgets/CTextInput.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/ObjectLists.h"
#include "../widgets/TextControls.h"
#include "../widgets/Images.h"
#include "../widgets/WidgetLayout.h"
#include "../widgets/VideoWidget.h"
#include "../windows/InfoWindows.h"
#include "../windows/wiki/WikiWindow.h"
#include "../windows/wiki/CInkWikiWindow.h"
#include "../windows/settings/SettingsMainWindow.h"
#include "../windows/settings/KeyBindingsWindow.h"
#include "render/CanvasImage.h"
#include "render/IRenderHandler.h"
#include "render/IFont.h"
#include "../CServerHandler.h"

#include "../CPlayerInterface.h"
#include "../Client.h"
#include "../CMT.h"

#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/campaign/CampaignHandler.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/filesystem/CCompressedStream.h"
#include "../../lib/mapping/CMapInfo.h"
#include "../../lib/modding/CModHandler.h"
#include "../../lib/VCMIDirs.h"
#include "../../lib/CStopWatch.h"
#include "../../lib/CThreadHelper.h"
#include "../../lib/CConfigHandler.h"
#include "../../lib/GameConstants.h"
#include "../../lib/CRandomGenerator.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/json/JsonUtils.h"
#include "../../lib/StartInfo.h"
#include "../../lib/TerrainHandler.h"
#include "../../lib/callback/EditorCallback.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/mapping/CMapService.h"
#include "../../lib/rmg/CMapGenOptions.h"
#include "../../lib/serializer/CLoadFile.h"
#include "../../lib/texts/TextOperations.h"

#include <vcmi/Faction.h>
#include <vcmi/FactionService.h>
#include <vcmi/HeroType.h>
#include <vcmi/HeroTypeService.h>


ISelectionScreenInfo * SEL = nullptr;

CMenuScreen::CMenuScreen(const JsonNode & configNode)
	: CWindowObject(BORDERED), config(configNode)
{
	addUsedEvents(KEYBOARD);

	for(const JsonNode & node : config["items"].Vector())
		menuNameToEntry.push_back(node["name"].String());

	//Hardcoded entry
	menuNameToEntry.push_back("credits");

	buildMenu();
}

void CMenuScreen::buildMenu()
{
	OBJECT_CONSTRUCTION;

	const auto& bgConfig = config["background"];
	if (bgConfig.isVector())
		background = std::make_shared<CPicture>(ImagePath::fromJson(*RandomGeneratorUtil::nextItem(bgConfig.Vector(), CRandomGenerator::getDefault())));

	if (bgConfig.isString())
		background = std::make_shared<CPicture>(ImagePath::fromJson(bgConfig));

	if(config["scalable"].Bool())
		background->scaleTo(ENGINE->screenDimensions());

	pos = background->center();

	for (const JsonNode& node : config["images"].Vector())
	{
		auto image = std::make_shared<CPicture>(ImagePath::fromJson(*RandomGeneratorUtil::nextItem(node["name"].Vector(), CRandomGenerator::getDefault())), adjustNegativeCoordinate(node["x"].Integer(), node["y"].Integer()));
		images.push_back(image);
	}

	if(config["lastSave"].isStruct())
	{
		const auto & cardConfig = config["lastSave"];
		lastSaveCard = std::make_shared<CLastSaveCard>(cardConfig, adjustNegativeCoordinate(cardConfig["x"].Integer(), cardConfig["y"].Integer()));
	}

	if(!config["video"].isNull())
	{
		Point videoPosition = adjustNegativeCoordinate(config["video"]["x"].Integer(), config["video"]["y"].Integer());
		videoPlayer = std::make_shared<VideoWidget>(videoPosition, VideoPath::fromJson(config["video"]["name"]), false);
	}

	tabs = std::make_shared<CTabbedInt>(std::bind(&CMenuScreen::createTab, this, _1));
	if(config["video"].isNull())
		tabs->setRedrawParent(true);

	// 被别的窗口盖住时的压暗图：不作为子控件（平时不画），铺满菜单窗口
	coveredOverlay.reset();
	if(config["covered"]["overlay"].isString())
	{
		coveredOverlay = std::make_shared<CPicture>(ImagePath::fromJson(config["covered"]["overlay"]), Point(0, 0));
		// 从挂上的父控件摘下来。战斗模拟器（--battle-scenario）启动时主菜单在网络线程上构建，
		// 新建控件挂到哪个父控件看的是全局的 createdObj 栈，可能挂到别处：按 this 摘会抛“Wrong child object”闪退
		if(coveredOverlay->parent)
			coveredOverlay->parent->removeChild(coveredOverlay.get());
		coveredOverlay->scaleTo(Point(pos.w, pos.h));
		coveredOverlay->moveTo(pos.topLeft());
	}
}

void CMenuScreen::onScreenResize()
{
	// deactivate before rebuilding, otherwise activate() of new children bypasses virtual dispatch
	bool wasActive = isActive();
	if(wasActive)
		deactivate();

	size_t activeTab = tabs->getActive();

	tabs.reset();
	videoPlayer.reset();
	images.clear();
	lastSaveCard.reset();
	background.reset();

	buildMenu();
	tabs->setActive(activeTab);

	if(wasActive)
		activate();
}

std::shared_ptr<CIntObject> CMenuScreen::createTab(size_t index)
{
	if(config["items"].Vector().size() == index)
		return std::make_shared<CreditsScreen>(this->pos);
	else
		return std::make_shared<CMenuEntry>(this, config["items"].Vector()[index]);
}

void CMenuScreen::show(Canvas & to)
{
	// TODO: avoid excessive redraws
	showAll(to);
}

void CMenuScreen::showAll(Canvas & to)
{
	// 大厅、征途选择、英名录等 800×600 窗口叠在铺满全屏的菜单上时，四周露出来的只应是压暗的画，
	// 不能露出半截菜单按钮和题签
	if(coveredOverlay && background && ENGINE->windows().isCoveredByWindow(this))
	{
		background->showAll(to);
		coveredOverlay->showAll(to);
		return;
	}
	CIntObject::showAll(to);
}

void CMenuScreen::activate()
{
	// 从对局回到主菜单时存档卡换成刚存下的那份
	if(lastSaveCard)
		lastSaveCard->refresh();
	CIntObject::activate();
}

void CMenuScreen::switchToTab(size_t index)
{
	tabs->setActive(index);
}

void CMenuScreen::switchToTab(std::string name)
{
	switchToTab(vstd::find_pos(menuNameToEntry, name));
}

size_t CMenuScreen::getActiveTab() const
{
	return tabs->getActive();
}
void CMenuScreen::keyPressed(EShortcut key)
{
	if(key == EShortcut::ADVENTURE_OPEN_WIKI && !CInkWikiWindow::open())
		ENGINE->windows().createAndPushWindow<WikiWindow>(WikiWindow::Style::BLUE);
}
//function for std::string -> std::function conversion for main menu
static std::function<void()> genCommand(CMenuScreen * menu, std::vector<std::string> menuType, const std::string & string)
{
	static const std::vector<std::string> commandType = {"to", "campaigns", "start", "load", "exit", "highscores", "wiki",
		"settings", "keybindings", "continue"};

	static const std::vector<std::string> gameType = {"single", "multi", "campaign", "tutorial", "battle"};

	std::list<std::string> commands;
	boost::split(commands, string, boost::is_any_of("\t "));

	if(!commands.empty())
	{
		size_t index = std::find(commandType.begin(), commandType.end(), commands.front()) - commandType.begin();
		commands.pop_front();
		if(index > 3 || !commands.empty())
		{
			switch(index)
			{
			case 0: //to - switch to another tab, if such tab exists
			{
				size_t index2 = std::find(menuType.begin(), menuType.end(), commands.front()) - menuType.begin();
				if(index2 != menuType.size())
					return std::bind((void(CMenuScreen::*)(size_t))&CMenuScreen::switchToTab, menu, index2);
				break;
			}
			case 1: //open campaign selection window
			{
				return std::bind(&CMainMenu::openCampaignScreen, GAME->mainmenu(), commands.front());
				break;
			}
			case 2: //start
			{
				switch(std::find(gameType.begin(), gameType.end(), commands.front()) - gameType.begin())
				{
				case 0:
					return []() { CMainMenu::openLobby(ESelectionScreen::newGame, true, {}, ELoadMode::NONE, false); };
				case 1:
					return []() { ENGINE->windows().createAndPushWindow<CMultiMode>(ESelectionScreen::newGame); };
				case 2:
					return []() { CMainMenu::openLobby(ESelectionScreen::campaignList, true, {}, ELoadMode::NONE, false); };
				case 3:
					return []() { CMainMenu::startTutorial(); };
				case 4:
					return []() { CMainMenu::openLobby(ESelectionScreen::newGame, true, {}, ELoadMode::NONE, true); };
				}
				break;
			}
			case 3: //load
			{
				switch(std::find(gameType.begin(), gameType.end(), commands.front()) - gameType.begin())
				{
				case 0:
					return []() { CMainMenu::openLobby(ESelectionScreen::loadGame, true, {}, ELoadMode::SINGLE, false); };
				case 1:
					return []() { ENGINE->windows().createAndPushWindow<CMultiMode>(ESelectionScreen::loadGame); };
				case 2:
					return []() { CMainMenu::openLobby(ESelectionScreen::loadGame, true, {}, ELoadMode::CAMPAIGN, false); };
				case 3:
					return []() { CMainMenu::openLobby(ESelectionScreen::loadGame, true, {}, ELoadMode::TUTORIAL, false); };

				}
			}
			break;
			case 4: //exit
			{
				return []() { CInfoWindow::showYesNoDialog(LIBRARY->generaltexth->allTexts[69], std::vector<std::shared_ptr<CComponent>>(), [](){GAME->onShutdownRequested(false);}, 0, PlayerColor(1)); };
			}
			break;
			case 5: //highscores
			{
				return []() { CMainMenu::openHighScoreScreen(); };
			}
			case 6: //wiki
			{
				return []() { if(!CInkWikiWindow::open()) ENGINE->windows().createAndPushWindow<WikiWindow>(WikiWindow::Style::BLUE); };
			}
			case 7: //settings：主菜单左下“设置”圆章（2026-12-14）
			{
				return []() { CMainMenu::openSettings(); };
			}
			case 8: //keybindings：主菜单左下“快捷键”圆章
			{
				return []() { CMainMenu::openKeyBindings(); };
			}
			case 9: //continue：“继续征程”，读最新的存档直接开局
			{
				return []() { CMainMenu::continueLatestSave(); };
			}
			}
		}
	}
	logGlobal->error("Failed to parse command: %s", string);
	return std::function<void()>();
}

std::shared_ptr<CButton> CMenuEntry::createButton(CMenuScreen * parent, const JsonNode & button)
{
	std::function<void()> command = genCommand(parent, parent->menuNameToEntry, button["command"].String());

	std::pair<std::string, std::string> help;
	if(!button["help"].isNull())
	{
		if(button["help"].isNumber() && button["help"].Float() > 0)
			help = LIBRARY->generaltexth->zelp[(size_t)button["help"].Float()];
		if(button["help"].isString() && !button["help"].String().empty())
		{
			// 文本 ID 就翻译；模组直接写的说明文字（水墨武侠主菜单的圆章，2026-12-14）原样用
			const std::string & text = button["help"].String();
			help = {"", LIBRARY->generaltexth->identifierExists(TextIdentifier(text)) ? LIBRARY->generaltexth->translate(text) : text};
		}
	}	

	Point point = adjustNegativeCoordinate(button["x"].Integer(), button["y"].Integer());
	EShortcut shortcut = ENGINE->shortcuts().findShortcut(button["shortcut"].String());

	if (shortcut == EShortcut::NONE && !button["shortcut"].String().empty())
		logGlobal->warn("Unknown shortcut '%s' found when loading main menu config!", button["shortcut"].String());

	auto result = std::make_shared<CButton>(point, AnimationPath::fromJson(button["name"]), help, command, shortcut);

	if (button["center"].Bool())
		result->moveBy(Point(-result->pos.w/2, -result->pos.h/2));

	return result;
}

CMenuEntry::CMenuEntry(CMenuScreen * parent, const JsonNode & config)
{
	OBJECT_CONSTRUCTION;
	setRedrawParent(true);
	pos = parent->pos;

	for(const JsonNode & node : config["images"].Vector())
		images.push_back(CMainMenu::createPicture(node));

	for (const JsonNode& node : config["buttons"].Vector())
	{
		auto tokens = node["command"].String().find(' ');
		std::pair<std::string, std::string> commandParts = {
			node["command"].String().substr(0, tokens),
			(tokens == std::string::npos) ? "" : node["command"].String().substr(tokens + 1)
		};

		if (commandParts.first == "campaigns")
		{
			const auto& campaign = CMainMenuConfig::get().getCampaigns()[commandParts.second];

			if (!campaign.isStruct())
			{
				logGlobal->warn("Campaign set %s not found", commandParts.second);
				continue;
			}

			bool fileExists = false;
			for (const auto& item : campaign["items"].Vector())
			{
				std::string filename = item["file"].String();

				if (CResourceHandler::get()->existsResource(ResourcePath(filename, EResType::CAMPAIGN)))
				{
					fileExists = true;
					break; 
				}
			}

			if (!fileExists)
			{
				logGlobal->warn("No valid files found for campaign set %s", commandParts.second);
				continue;
			}
		}

		buttons.push_back(createButton(parent, node));
		buttons.back()->setHoverable(true);
		buttons.back()->setRedrawParent(true);
	}
}

CMainMenuConfig::CMainMenuConfig()
	: campaignSets(JsonUtils::assembleFromFiles("config/campaignSets.json"))
	, config(JsonPath::builtin("config/mainmenu.json"))
{
	if (!config["scenario-selection"].isStruct())
		// Fallback for 1.6 mods
		if (config["game-select"].Vector().empty())
			handleFatalError("The main menu configuration file mainmenu.json is invalid or corrupted. Please check the file for errors, verify your mod setup, or reinstall VCMI to resolve the issue.", false);
}

const CMainMenuConfig & CMainMenuConfig::get()
{
	static const CMainMenuConfig config;
	return config;
}

const JsonNode & CMainMenuConfig::getConfig() const
{
	return config;
}

const JsonNode & CMainMenuConfig::getCampaigns() const
{
	return campaignSets;
}

CMainMenu::CMainMenu()
{
	pos.w = ENGINE->screenDimensions().x;
	pos.h = ENGINE->screenDimensions().y;

	menu = std::make_shared<CMenuScreen>(CMainMenuConfig::get().getConfig()["window"]);
	OBJECT_CONSTRUCTION;

	const auto& bgConfig = CMainMenuConfig::get().getConfig()["backgroundAround"];

	if (bgConfig.isString())
		backgroundAroundMenu = std::make_shared<CFilledTexture>(ImagePath::fromJson(bgConfig), pos);
	else
		backgroundAroundMenu = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), pos);
}

CMainMenu::~CMainMenu() = default;

void CMainMenu::playIntroVideos()
{
	auto playVideo = [](std::string video, bool rim, float scaleFactor, std::function<void(bool)> cb){
		if(ENGINE->video().open(VideoPath::builtin(video), scaleFactor))
			ENGINE->windows().createAndPushWindow<VideoWindow>(VideoPath::builtin(video), rim ? ImagePath::builtin("INTRORIM") : ImagePath::builtin(""), true, scaleFactor, [cb](bool skipped){ cb(skipped); });
		else
			cb(true);
	};

	playVideo("3DOLOGO.SMK", false, 1.25, [playVideo, this](bool skipped){
		if(!skipped)
			playVideo("NWCLOGO.SMK", false, 2, [playVideo, this](bool skipped){
				if(!skipped)
					playVideo("H3INTRO.SMK", true, 1, [this](bool skipped){
						playMusic();
					});
				else
					playMusic();
			});
		else
			playMusic();
	});
}

void CMainMenu::playMusic()
{
	ENGINE->music().playMusic(AudioPath::builtin("Music/MainMenu"), true, true);
}

void CMainMenu::activate()
{
	// check if screen was resized while main menu was inactive - e.g. in gameplay mode
	if (pos.dimensions() != ENGINE->screenDimensions())
	{
		onScreenResize();
		menu->onScreenResize();
	}

	CIntObject::activate();
}

void CMainMenu::onScreenResize()
{
	pos.w = ENGINE->screenDimensions().x;
	pos.h = ENGINE->screenDimensions().y;

	backgroundAroundMenu->pos = pos;
}

void CMainMenu::makeActiveInterface()
{
	ENGINE->windows().pushWindow(GAME->mainmenu());
	ENGINE->windows().pushWindow(menu);
	menu->switchToTab(menu->getActiveTab());
}

void CMainMenu::openLobby(ESelectionScreen screenType, bool host, const std::vector<std::string> & names, ELoadMode loadMode, bool battleMode, bool hotseatMode, std::string server, ui16 port)
{
	GAME->server().resetStateForLobby(screenType == ESelectionScreen::newGame ? EStartMode::NEW_GAME : EStartMode::LOAD_GAME, screenType, EServerMode::LOCAL, names);
	GAME->server().loadMode = loadMode;
	GAME->server().hotseatMode = hotseatMode;
	GAME->server().battleMode = battleMode;

	ENGINE->windows().createAndPushWindow<CSimpleJoinScreen>(host, server, port);
}

void CMainMenu::openCampaignLobby(const std::string & campaignFileName, std::string campaignSet)
{
	auto ourCampaign = CampaignHandler::getCampaign(campaignFileName);
	ourCampaign->campaignSet = campaignSet;
	openCampaignLobby(ourCampaign);
}

void CMainMenu::openCampaignLobby(std::shared_ptr<CampaignState> campaign)
{
	GAME->server().resetStateForLobby(EStartMode::CAMPAIGN, ESelectionScreen::campaignList, EServerMode::LOCAL, {});
	GAME->server().campaignStateToSend = campaign;
	ENGINE->windows().createAndPushWindow<CSimpleJoinScreen>();
}

void CMainMenu::openCampaignScreen(std::string name)
{
	auto const & config = CMainMenuConfig::get().getCampaigns();

	if(!vstd::contains(config.Struct(), name))
	{
		logGlobal->error("Unknown campaign set: %s", name);
		return;
	}

	ENGINE->windows().createAndPushWindow<CCampaignScreen>(config, name);
}

void CMainMenu::startTutorial()
{
	ResourcePath tutorialMap("Maps/Tutorial.tut", EResType::MAP);
	if(!CResourceHandler::get()->existsResource(tutorialMap))
	{
		CInfoWindow::showInfoDialog(LIBRARY->generaltexth->translate("core.genrltxt.742"), std::vector<std::shared_ptr<CComponent>>(), PlayerColor(1));
		return;
	}
		
	auto mapInfo = std::make_shared<CMapInfo>();
	mapInfo->mapInit(tutorialMap.getName());
	CMainMenu::openLobby(ESelectionScreen::newGame, true, {}, ELoadMode::NONE, false);
	GAME->server().startMapAfterConnection(mapInfo);
}

void CMainMenu::openHighScoreScreen()
{
	ENGINE->windows().createAndPushWindow<CHighScoreScreen>(CHighScoreScreen::HighScorePage::SCENARIO);
	return;
}

void CMainMenu::continueLatestSave()
{
	const std::string save = CLastSaveCard::findLatestSave();
	if(save.empty())
		return;

	// 和命令行 --testsave 同一条路（CServerHandler::debugStartTest），只是保留本机玩家的座次，不交给电脑代打。
	// 它要等大厅窗口出现再发开局，期间会睡眠轮询，所以放到后台线程，界面线程照常跑
	logGlobal->info("Continue from latest save: %s", save);
	std::thread([save]()
	{
		setThreadName("continueSave");
		GAME->server().debugStartTest(save, true, true);
	}).detach();
}

void CMainMenu::openSettings()
{
	ENGINE->windows().createAndPushWindow<SettingsMainWindow>();
}

void CMainMenu::openKeyBindings()
{
	ENGINE->windows().createAndPushWindow<KeyBindingsWindow>();
}

std::string CLastSaveCard::findLatestSave(std::time_t * time)
{
	// 存档目录可能在启动之后才有新文件（刚玩完一局回来），先刷新这一段的文件索引
	CResourceHandler::get()->updateFilteredFiles([](const std::string & mount)
	{
		return boost::algorithm::starts_with(mount, "SAVES/");
	});
	const auto files = CResourceHandler::get()->getFilteredFiles([](const ResourcePath & ident)
	{
		return ident.getType() == EResType::SAVEGAME;
	});

	std::string best;
	std::time_t bestTime = 0;
	for(const auto & file : files)
	{
		const std::time_t t = CResourceHandler::get()->getLastWriteTime(file);
		if(best.empty() || t > bestTime)
		{
			best = file.getName();
			bestTime = t;
		}
	}
	if(time)
		*time = bestTime;
	return best;
}

namespace
{
/// 存档的舆图缩略：存档里记的原舆图文件还在（不是随机图、不是征途）就按地形色画一张，读不出来返回空
std::shared_ptr<CanvasImage> createSaveMinimap(const StartInfo & startInfo)
{
	if(startInfo.createRandomMap() || startInfo.campState || startInfo.fileURI.empty())
		return nullptr;
	const ResourcePath res(startInfo.fileURI, EResType::MAP);
	if(!CResourceHandler::get()->existsResource(res))
		return nullptr;
	try
	{
		CMapService mapService;
		std::unique_ptr<CMap> map;
		auto cb = std::make_unique<EditorCallback>(map.get());
		map = mapService.loadMap(res, cb.get());
		auto image = ENGINE->renderHandler().createImage(Point(map->width, map->height), CanvasScalingPolicy::IGNORE);
		auto canvas = image->getCanvas();
		for(int y = 0; y < map->height; ++y)
			for(int x = 0; x < map->width; ++x)
			{
				const TerrainTile & tile = map->getTile(int3(x, y, 0));
				const bool blocked = tile.blocked() && !tile.visitable();
				const ColorRGBA c = blocked ? tile.getTerrain()->minimapBlocked : tile.getTerrain()->minimapUnblocked;
				// 原版小地图色很深（草地 0,66,0），水墨卡上像一块黑绿：和宣纸色对半调，成旧舆图的淡彩
				const ColorRGBA paper(233, 223, 198);
				auto mix = [](uint8_t a, uint8_t b) { return static_cast<uint8_t>((a * 11 + b * 9) / 20); };
				canvas.drawPoint(Point(x, y), ColorRGBA(mix(c.r, paper.r), mix(c.g, paper.g), mix(c.b, paper.b)));
			}
		return image;
	}
	catch(const std::exception & e)
	{
		logGlobal->warn("Failed to build preview for save map %s: %s", startInfo.fileURI, e.what());
		return nullptr;
	}
}

std::string relativeTime(const JsonNode & texts, std::time_t when)
{
	const auto age = std::max<long long>(0, static_cast<long long>(std::time(nullptr) - when));
	auto fill = [](const std::string & pattern, long long value)
	{
		return boost::str(boost::format(pattern) % value);
	};
	if(age < 60)
		return texts["justNow"].String();
	if(age < 3600)
		return fill(texts["minutes"].String(), age / 60);
	if(age < 86400)
		return fill(texts["hours"].String(), age / 3600);
	if(age < 86400 * 30)
		return fill(texts["days"].String(), age / 86400);
	return TextOperations::getFormattedDateTimeLocal(when);
}
}

CLastSaveCard::CLastSaveCard(const JsonNode & config, const Point & position)
	: CIntObject(0, position), config(config)
{
	OBJECT_CONSTRUCTION;
	if(config["background"].isString())
	{
		background = std::make_shared<CPicture>(ImagePath::fromJson(config["background"]), Point(0, 0));
		pos.w = background->pos.w;
		pos.h = background->pos.h;
	}

	const int textWidth = config["textWidth"].isNumber() ? config["textWidth"].Integer() : 0;
	auto makeLabel = [textWidth](const JsonNode & node, EFonts fallback)
	{
		return std::make_shared<CLabel>(node["x"].Integer(), node["y"].Integer(), WidgetLayout::font(node["font"], fallback),
			ETextAlignment::TOPLEFT, WidgetLayout::color(node["color"], Colors::WHITE), "", textWidth);
	};
	title = makeLabel(config["title"], FONT_SMALL);
	line1 = makeLabel(config["line1"], FONT_TINY);
	line2 = makeLabel(config["line2"], FONT_TINY);

	const auto & b = config["button"];
	if(b.isStruct())
	{
		std::pair<std::string, std::string> help = {"", b["help"].String()};
		button = std::make_shared<CButton>(Point(b["x"].Integer(), b["y"].Integer()), AnimationPath::fromJson(b["name"]), help,
			[](){ CMainMenu::continueLatestSave(); }, ENGINE->shortcuts().findShortcut(b["shortcut"].String()));
		button->setHoverable(true);
		button->setRedrawParent(true);
	}
	refresh();
}

void CLastSaveCard::refresh()
{
	std::time_t time = 0;
	const std::string save = findLatestSave(&time);
	if(initialized && save == shownSave && time == shownTime)
		return;
	initialized = true;
	shownSave = save;
	shownTime = time;

	OBJECT_CONSTRUCTION;
	const auto & texts = config["texts"];
	const auto & pv = config["preview"];
	const Rect previewRect(pv["x"].Integer(), pv["y"].Integer(), pv["w"].Integer(), pv["h"].Integer());
	preview.reset();

	if(save.empty())
	{
		title->setText(texts["noSave"].String());
		line1->setText("");
		line2->setText("");
		if(button)
			button->block(true);
		redraw();
		return;
	}
	if(button)
		button->block(false);

	std::string mapName;
	std::string who;
	std::shared_ptr<IImage> minimap;
	try
	{
		CLoadFile lf(*CResourceHandler::get()->getResourceName(ResourcePath(save, EResType::SAVEGAME)), nullptr);
		CMapHeader mapHeader;
		StartInfo startInfo;
		lf.load(mapHeader);
		lf.load(startInfo);
		mapName = mapHeader.name.toString(&GAME->translator());
		for(const auto & [color, player] : startInfo.playerInfos)
		{
			if(!player.isControlledByHuman())
				continue;
			std::vector<std::string> parts;
			if(player.hero.hasValue())
				parts.push_back(LIBRARY->heroTypes()->getById(player.hero)->getNameTranslated());
			if(player.castle.hasValue())
				parts.push_back(LIBRARY->factions()->getById(player.castle)->getNameTranslated());
			who = boost::algorithm::join(parts, " · ");
			break;
		}
		minimap = createSaveMinimap(startInfo);
	}
	catch(const std::exception & e)
	{
		logGlobal->warn("Failed to read save header %s: %s", save, e.what());
	}

	// 存档名：取文件名（不含目录），自动存档换成 texts.autosave
	std::string saveName = save.substr(save.find_last_of('/') + 1);
	if(boost::algorithm::istarts_with(saveName, "Autosave"))
		saveName = texts["autosave"].String();

	// 放不下的尾巴换成省略号（CLabel 的 maxWidth 只会硬截）
	const int width = config["textWidth"].isNumber() ? static_cast<int>(config["textWidth"].Integer()) : 0;
	auto fit = [width](const std::shared_ptr<CLabel> & label, std::string text)
	{
		const auto & font = ENGINE->renderHandler().loadFont(label->font);
		if(width > 0 && font->getStringWidth(text) > width)
		{
			while(!text.empty() && font->getStringWidth(text + "…") > width)
				TextOperations::trimRightUnicode(text);
			boost::algorithm::trim_right(text);
			text += "…";
		}
		label->setText(text);
	};
	// 存档旁注里有存档时截的大地图缩略图（水墨载入页同一张）就用它，比按舆图地形拼的小图像样
	if(const ImagePath thumb = InkSaveInfo::thumbnail(save, InkSaveInfo::read(save)); !thumb.empty())
		if(auto image = ENGINE->renderHandler().loadImage(thumb, EImageBlitMode::OPAQUE))
			minimap = image;

	fit(title, mapName.empty() ? saveName : mapName);
	fit(line1, who.empty() ? saveName : who);
	fit(line2, relativeTime(texts, time) + (who.empty() ? "" : " · " + saveName));

	if(minimap)
	{
		auto picture = std::make_shared<CPicture>(minimap, previewRect.topLeft());
		// 等比放大到盖满缩略框，居中裁掉多出的一边
		const Point size = minimap->dimensions();
		const double scale = std::max(double(previewRect.w) / size.x, double(previewRect.h) / size.y);
		const Point scaled(std::ceil(size.x * scale), std::ceil(size.y * scale));
		picture->scaleTo(scaled);
		picture->srcRect = Rect((scaled.x - previewRect.w) / 2, (scaled.y - previewRect.h) / 2, previewRect.w, previewRect.h);
		picture->pos.w = previewRect.w;
		picture->pos.h = previewRect.h;
		preview = picture;
	}
	else if(pv["fallback"].isString())
		preview = std::make_shared<CPicture>(ImagePath::fromJson(pv["fallback"]), previewRect.topLeft());

	// 缩略图建在子控件末尾（最上层），把文字和按钮再挪回它上面
	if(preview)
	{
		moveChildForeground(title.get());
		moveChildForeground(line1.get());
		moveChildForeground(line2.get());
		if(button)
			moveChildForeground(button.get());
	}
	redraw();
}

std::shared_ptr<CPicture> CMainMenu::createPicture(const JsonNode & config)
{
	return std::make_shared<CPicture>(ImagePath::fromJson(config["name"]), (int)config["x"].Float(), (int)config["y"].Float());
}

CMultiMode::CMultiMode(ESelectionScreen ScreenType)
	: screenType(ScreenType)
{
	const JsonNode & inkLayout = InkMultiplayer::layout("mode");
	if(inkLayout.isStruct())
		buildInk(inkLayout);
	else
		buildOriginal();
}

void CMultiMode::buildOriginal()
{
	OBJECT_CONSTRUCTION;

	background = std::make_shared<CPicture>(ImagePath::builtin("MuPopUpCustom"));
	pos = background->center(); //center, window has size of bg graphic

	const auto& multiplayerConfig = CMainMenuConfig::get().getConfig()["multiplayer"];
	if (multiplayerConfig.isVector() && !multiplayerConfig.Vector().empty())
		picture = std::make_shared<CPicture>(ImagePath::fromJson(*RandomGeneratorUtil::nextItem(multiplayerConfig.Vector(), CRandomGenerator::getDefault())), 16, 77);

	textTitle = std::make_shared<CTextBox>("", Rect(7, 18, 440, 50), 0, FONT_BIG, ETextAlignment::CENTER, Colors::WHITE);
	textTitle->setText(LIBRARY->generaltexth->zelp[263].second);

	auto addresses = ServerDiscovery::ipAddresses();
	textTitleIp = std::make_shared<CTextBox>("", Rect(7, 38, 440, 50), 0, FONT_TINY, ETextAlignment::CENTER, Colors::WHITE);
	textTitleIp->setText(LIBRARY->generaltexth->translate("vcmi.mainMenu.ipAddress") + ": " + (addresses.empty() ? LIBRARY->generaltexth->translate("vcmi.mainMenu.ipAddressUnknown") : (addresses.front() + ":" + std::to_string(GAME->server().getLocalPort()))));

	statusBar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(7, 423, 440, 18), 7, 423));

	buttonHotseat = std::make_shared<CButton>(Point(373, 78 + 57 * 0), AnimationPath::builtin("MUBHOT.DEF"), LIBRARY->generaltexth->zelp[266], std::bind(&CMultiMode::hostTCP, this, EShortcut::MAIN_MENU_HOTSEAT), EShortcut::MAIN_MENU_HOTSEAT);
	buttonLobby = std::make_shared<CButton>(Point(373, 78 + 57 * 1), AnimationPath::builtin("MUBONL.DEF"), LIBRARY->generaltexth->zelp[265], std::bind(&CMultiMode::openLobby, this), EShortcut::MAIN_MENU_LOBBY);

	buttonHost = std::make_shared<CButton>(Point(373, 78 + 57 * 2), AnimationPath::builtin("MUBHOST.DEF"), CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.mainMenu.hostTCP"), ""), std::bind(&CMultiMode::hostTCP, this, EShortcut::MAIN_MENU_HOST_GAME), EShortcut::MAIN_MENU_HOST_GAME);
	buttonJoin = std::make_shared<CButton>(Point(373, 78 + 57 * 3), AnimationPath::builtin("MUBJOIN.DEF"), CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.mainMenu.joinTCP"), ""), std::bind(&CMultiMode::joinTCP, this, EShortcut::MAIN_MENU_JOIN_GAME), EShortcut::MAIN_MENU_JOIN_GAME);

	buttonCancel = std::make_shared<CButton>(Point(373, 380), AnimationPath::builtin("MUBCANC.DEF"), LIBRARY->generaltexth->zelp[288], [this](){ close();}, EShortcut::GLOBAL_CANCEL);
}

void CMultiMode::buildInk(const JsonNode & layout)
{
	OBJECT_CONSTRUCTION;

	// 同主菜单：底图铺满整屏，其余按左上角摆，负坐标从右、下边算
	background = std::make_shared<CPicture>(ImagePath::fromJson(layout["background"]));
	background->scaleTo(ENGINE->screenDimensions());
	pos = background->center();

	auto place = [this](const JsonNode & node)
	{
		return adjustNegativeCoordinate(node["x"].Integer(), node["y"].Integer());
	};
	for(const JsonNode & node : layout["images"].Vector())
		inkImages.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["image"]), place(node)));
	const JsonNode & subtitle = layout["subtitle"];
	inkImages.push_back(std::make_shared<CPicture>(ImagePath::fromJson(subtitle[screenType == ESelectionScreen::loadGame ? "loadGame" : "newGame"]), place(subtitle)));

	const JsonNode & addressConfig = layout["address"];
	const JsonNode & addressText = addressConfig["text"];
	const auto addresses = ServerDiscovery::ipAddresses();
	std::string address = addressConfig["unknown"].String();
	if(!addresses.empty())
	{
		address = addressConfig["format"].String();
		boost::replace_first(address, "%s", addresses.front());
		boost::replace_first(address, "%s", std::to_string(GAME->server().getLocalPort()));
	}
	inkImages.push_back(std::make_shared<CPicture>(ImagePath::fromJson(addressConfig["image"]), place(addressConfig)));
	inkAddress = WidgetLayout::TextStyle::read(addressText, {}).create(address, place(addressConfig));

	auto button = [&layout, &place](const std::string & key, const std::function<void()> & callback, EShortcut shortcut)
	{
		const JsonNode & node = layout[key];
		auto result = std::make_shared<CButton>(place(node), AnimationPath::fromJson(node["image"]), CButton::tooltip("", node["help"].String()), callback, shortcut);
		result->setHoverable(true);
		return result;
	};
	buttonHotseat = button("hotseat", std::bind(&CMultiMode::hostTCP, this, EShortcut::MAIN_MENU_HOTSEAT), EShortcut::MAIN_MENU_HOTSEAT);
	buttonHost = button("host", std::bind(&CMultiMode::hostTCP, this, EShortcut::MAIN_MENU_HOST_GAME), EShortcut::MAIN_MENU_HOST_GAME);
	buttonJoin = button("join", std::bind(&CMultiMode::joinTCP, this, EShortcut::MAIN_MENU_JOIN_GAME), EShortcut::MAIN_MENU_JOIN_GAME);
	buttonLobby = button("lobby", std::bind(&CMultiMode::openLobby, this), EShortcut::MAIN_MENU_LOBBY);
	buttonCancel = button("back", [this](){ close(); }, EShortcut::GLOBAL_CANCEL);

	// 道号：改一下存一下。输入框一建好就会抢焦点，先放掉，免得一进页就在打字、快捷键失灵
	playerName = std::make_shared<InkConnectInput>(layout["name"]);
	playerName->setText(getPlayersNames().front());
	playerName->removeFocus();
	playerName->setCallback(std::bind(&CMultiMode::onNameChange, this, _1));

	// 压暗图不挂在本页下面，理由同 CMenuScreen::buildMenu
	inkCovered = std::make_shared<CPicture>(ImagePath::fromJson(layout["covered"]), Point(0, 0));
	if(inkCovered->parent)
		inkCovered->parent->removeChild(inkCovered.get());
	inkCovered->scaleTo(pos.dimensions());
	inkCovered->moveTo(pos.topLeft());
}

void CMultiMode::onScreenResize()
{
	if(!inkCovered)
	{
		WindowBase::onScreenResize();
		return;
	}

	// 整页跟着屏幕大小重排；先停用再重建，理由同 CMenuScreen::onScreenResize
	const bool wasActive = isActive();
	if(wasActive)
		deactivate();

	playerName.reset();
	buttonHotseat.reset();
	buttonLobby.reset();
	buttonHost.reset();
	buttonJoin.reset();
	buttonCancel.reset();
	inkAddress.reset();
	inkImages.clear();
	inkCovered.reset();
	background.reset();
	buildInk(InkMultiplayer::layout("mode"));

	if(wasActive)
		activate();
}

void CMultiMode::show(Canvas & to)
{
	// 水墨整页的按钮、输入框是半透明的，只重画自己会越叠越深，所以每帧整页重画（同主菜单）
	if(inkCovered)
		showAll(to);
	else
		WindowBase::show(to);
}

void CMultiMode::showAll(Canvas & to)
{
	if(!inkCovered || !ENGINE->windows().isCoveredByWindow(this))
	{
		WindowBase::showAll(to);
		return;
	}

	// 填名字等小弹窗盖着时整页压暗；开局页只有 800 宽，两侧会露出半截题字和纸条，那时只留背景（同 CMenuScreen::showAll）
	if(ENGINE->windows().findWindows<CLobbyScreen>().empty())
		WindowBase::showAll(to);
	else
		background->showAll(to);
	inkCovered->showAll(to);
}

void CMultiMode::openLobby()
{
	close();
	GAME->server().getGlobalLobby().activateInterface();
}

void CMultiMode::hostTCP(EShortcut shortcut)
{
	openPlayers(shortcut, true);
}

void CMultiMode::joinTCP(EShortcut shortcut)
{
	openPlayers(shortcut, false);
}

void CMultiMode::openPlayers(EShortcut shortcut, bool host)
{
	const auto savedScreenType = screenType;
	if(!inkCovered)
		close();
	ENGINE->windows().createAndPushWindow<CMultiPlayers>(getPlayersNames(), savedScreenType, host, ELoadMode::MULTI, shortcut);
}

std::vector<std::string> CMultiMode::getPlayersNames()
{
	std::vector<std::string> playerNames;

	std::string playerNameStr = settings["general"]["playerName"].String();
	if (playerNameStr == "Player")
		playerNameStr = LIBRARY->generaltexth->translate("core.genrltxt.434");
	playerNames.push_back(playerNameStr);

	for (const auto & playerName : settings["general"]["multiPlayerNames"].Vector())
	{
		const std::string &nameStr = playerName.String();
		if (!nameStr.empty())
		{
			playerNames.push_back(nameStr);
		}
	}

	return playerNames;
}

void CMultiMode::onNameChange(std::string newText)
{
	// 删空时存回默认名 "Player"（显示时译成“玩家”），不然进局是个没名字的玩家
	Settings name = settings.write["general"]["playerName"];
	name->String() = newText.empty() ? "Player" : newText;
}

JoinScreen::JoinScreen(ESelectionScreen ScreenType, const std::vector<std::string> & PlayerNames) :
	screenType(ScreenType), playerNames(PlayerNames)
{
	const JsonNode & inkLayout = InkMultiplayer::layout("servers");
	if(inkLayout.isStruct())
		buildInk(inkLayout);
	else
		buildOriginal();

	serverDiscovery = GAME->server().getNetworkHandler().createServerDiscovery(*this);
	serverDiscovery->start();
}

void JoinScreen::buildOriginal()
{
	OBJECT_CONSTRUCTION;

	background = std::make_shared<CPicture>(ImagePath::builtin("MuPopUpCustom"));
	pos = background->center(); //center, window has size of bg graphic

	textTitle = std::make_shared<CTextBox>("", Rect(7, 18, 440, 50), 0, FONT_BIG, ETextAlignment::CENTER, Colors::WHITE);
	textTitle->setText(LIBRARY->generaltexth->translate("vcmi.mainMenu.chooseAvailableServers"));

	statusBar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(7, 423, 440, 18), 7, 423));

	buttonSearch = std::make_shared<CButton>(Point(373, 78 + 57 * 0), AnimationPath::builtin("MUBSRCH.DEF"), LIBRARY->generaltexth->zelp[273], [this](){ joinServer(); }, EShortcut::MAIN_MENU_JOIN_GAME);
	buttonCancel = std::make_shared<CButton>(Point(373, 380), AnimationPath::builtin("MUBCANC.DEF"), LIBRARY->generaltexth->zelp[288], [this](){ close();}, EShortcut::GLOBAL_CANCEL);
}

void JoinScreen::buildInk(const JsonNode & layout)
{
	OBJECT_CONSTRUCTION;

	background = std::make_shared<CPicture>(ImagePath::fromJson(layout["background"]));
	pos = background->center();

	inkStatus = std::make_shared<InkConnectStatus>(layout["status"]);
	inkStatus->setState(InkConnectStatus::State::CONNECTING, InkMultiplayer::text(layout, "searching"), InkMultiplayer::text(layout, "searchingNote"));
	buttonSearch = std::make_shared<CButton>(WidgetLayout::point(layout["confirm"], Point()), AnimationPath::fromJson(layout["confirm"]["image"]),
		LIBRARY->generaltexth->zelp[273], [this](){ joinServer(); }, EShortcut::MAIN_MENU_JOIN_GAME);
	buttonCancel = std::make_shared<CButton>(WidgetLayout::point(layout["cancel"], Point()), AnimationPath::fromJson(layout["cancel"]["image"]),
		LIBRARY->generaltexth->zelp[288], [this](){ close(); }, EShortcut::GLOBAL_CANCEL);
	buttonSearch->setHoverable(true);
	buttonCancel->setHoverable(true);
}

void JoinScreen::joinServer(const std::string & address, ui16 port)
{
	const auto savedScreenType = screenType;
	const auto savedPlayerNames = playerNames;
	const std::string savedAddress = address; // 关窗会销毁本窗和按钮里存的参数
	close();
	CMainMenu::openLobby(savedScreenType, false, savedPlayerNames, ELoadMode::MULTI, false, false, savedAddress, port);
}

JoinScreen::~JoinScreen()
{
	if(serverDiscovery)
		serverDiscovery->abort();
}

void JoinScreen::onServerDiscovered(const DiscoveredServer & server)
{
	ENGINE->dispatchMainThread([this, server]()
	{
		const JsonNode & inkLayout = InkMultiplayer::layout("servers");
		if(inkStatus)
			addInkServer(inkLayout, server);
		else
			addOriginalServer(server);
	});
}

void JoinScreen::addOriginalServer(const DiscoveredServer & server)
{
	OBJECT_CONSTRUCTION;

	if(buttonsJoin.size() >= 12)
		return; //max 12 servers displayed

	auto button = std::make_shared<CButton>(Point(174, 114 + buttonsJoin.size() * 25), AnimationPath::builtin("GSPBUT2.DEF"), CButton::tooltip(), [this, server]{ joinServer(server.address, server.port); });
	button->setTextOverlay(LIBRARY->generaltexth->translate("vcmi.mainMenu.join"), FONT_SMALL, Colors::WHITE);
	buttonsJoin.push_back(button);
	labelsJoin.push_back(std::make_shared<CLabel>(107, 124 + labelsJoin.size() * 25, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, server.address + ":" + std::to_string(server.port)));
	redraw();
}

void JoinScreen::addInkServer(const JsonNode & layout, const DiscoveredServer & server)
{
	OBJECT_CONSTRUCTION;

	const auto & slots = layout["slots"].Vector();
	if(buttonsJoin.size() >= slots.size())
		return;

	const JsonNode & row = layout["row"];
	auto button = std::make_shared<CButton>(WidgetLayout::point(slots[buttonsJoin.size()], Point()), AnimationPath::fromJson(row["image"]), CButton::tooltip(),
		[this, server]{ joinServer(server.address, server.port); });
	// 地址写在按钮的叠层里：换状态时按钮连字一起重画
	auto text = std::make_shared<InkTextRow>(row["label"]);
	text->addText("text", server.address + " : " + std::to_string(server.port));
	button->setOverlay(text);
	button->setHoverable(true);
	buttonsJoin.push_back(button);

	inkStatus->setState(InkConnectStatus::State::CONNECTING, InkMultiplayer::text(layout, "found", {std::to_string(buttonsJoin.size())}), InkMultiplayer::text(layout, "foundNote"));
	redraw();
}

CMultiPlayers::CMultiPlayers(const std::vector<std::string>& playerNames, ESelectionScreen ScreenType, bool Host, ELoadMode LoadMode, EShortcut shortcut)
	: host(Host), hotseat(shortcut == EShortcut::MAIN_MENU_HOTSEAT), loadMode(LoadMode), screenType(ScreenType)
{
	const JsonNode & inkLayout = InkMultiplayer::layout("players");
	if(inkLayout.isStruct())
		buildInk(inkLayout);
	else
		buildOriginal(shortcut);

	for(int i = 0; i < playerNames.size(); i++)
	{
		inputNames[i]->setText(playerNames[i]);
	}

	buttonOk->block(hotseat && countEnteredNames() < 2);
#ifndef VCMI_MOBILE
	inputNames[0]->giveFocus();
#endif
	refreshInk();
}

void CMultiPlayers::buildOriginal(EShortcut shortcut)
{
	OBJECT_CONSTRUCTION;
	background = std::make_shared<CPicture>(ImagePath::builtin("MUHOTSEA.bmp"));
	pos = background->center(); //center, window has size of bg graphic

	std::string textTitleValue;
	std::string textSubtitleValue;
	std::string hotseatText = LIBRARY->generaltexth->allTexts[446];
	std::vector<std::string> hotseatLines;
	boost::split(hotseatLines, hotseatText, boost::is_any_of("\n"));
	if(hotseatLines.size() > 1)
	{
		textSubtitleValue = hotseatLines[1];
	}

	switch (shortcut)
	{
	case EShortcut::MAIN_MENU_HOTSEAT:
		textTitleValue = hotseatLines.empty() ? hotseatText : hotseatLines.front();
		break;
	case EShortcut::MAIN_MENU_HOST_GAME:
		textTitleValue = LIBRARY->generaltexth->translate("vcmi.mainMenu.hostTCP");
		break;
	case EShortcut::MAIN_MENU_JOIN_GAME:
		textTitleValue = LIBRARY->generaltexth->translate("vcmi.mainMenu.joinTCP");
		break;
	}

	textTitle = std::make_shared<CTextBox>(textTitleValue, Rect(25, 10, 315, 30), 0, FONT_BIG, ETextAlignment::CENTER, Colors::WHITE);
	textSubtitle = std::make_shared<CTextBox>(textSubtitleValue, Rect(25, 40, 315, 35), 0, FONT_BIG, ETextAlignment::CENTER, Colors::WHITE);

	for(int i = 0; i < inputNames.size(); i++)
	{
		inputNames[i] = std::make_shared<CTextInput>(Rect(60, 85 + i * 30, 280, 16), background->getSurface());
		inputNames[i]->setCallback(std::bind(&CMultiPlayers::onChange, this, _1));
	}

	buttonOk = std::make_shared<CButton>(Point(95, 338), AnimationPath::builtin("MUBCHCK.DEF"), LIBRARY->generaltexth->zelp[560], std::bind(&CMultiPlayers::enterSelectionScreen, this), EShortcut::GLOBAL_ACCEPT);
	buttonCancel = std::make_shared<CButton>(Point(205, 338), AnimationPath::builtin("MUBCANC.DEF"), LIBRARY->generaltexth->zelp[561], [this](){ close();}, EShortcut::GLOBAL_CANCEL);
	statusBar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(7, 381, 348, 18), 7, 381));
}

void CMultiPlayers::buildInk(const JsonNode & layout)
{
	OBJECT_CONSTRUCTION;
	background = std::make_shared<CPicture>(ImagePath::fromJson(layout["backgrounds"][hotseat ? "hotseat" : (host ? "host" : "join")]));
	pos = background->center();

	for(size_t i = 0; i < inputNames.size(); i++)
	{
		inkSeats.push_back(std::make_shared<InkSeat>(layout["seats"][i]));
		inputNames[i] = inkSeats.back()->input;
		inputNames[i]->setCallback(std::bind(&CMultiPlayers::onChange, this, _1));
	}

	buttonOk = std::make_shared<CButton>(WidgetLayout::point(layout["confirm"], Point()), AnimationPath::fromJson(layout["confirm"]["image"]),
		LIBRARY->generaltexth->zelp[560], std::bind(&CMultiPlayers::enterSelectionScreen, this), EShortcut::GLOBAL_ACCEPT);
	buttonCancel = std::make_shared<CButton>(WidgetLayout::point(layout["cancel"], Point()), AnimationPath::fromJson(layout["cancel"]["image"]),
		LIBRARY->generaltexth->zelp[561], [this](){ close(); }, EShortcut::GLOBAL_CANCEL);
	buttonOk->setHoverable(true);
	buttonCancel->setHoverable(true);
	inkHint = WidgetLayout::label(layout["hint"], Point(), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE);
}

void CMultiPlayers::refreshInk()
{
	if(!inkHint)
		return;

	for(const auto & seat : inkSeats)
		seat->refresh();

	const JsonNode & layout = InkMultiplayer::layout("players");
	const size_t count = countEnteredNames();
	const std::string next = host ? (screenType == ESelectionScreen::loadGame ? "loadGame" : "newGame") : "join";
	if(hotseat && count < 2)
		inkHint->setText(InkMultiplayer::text(layout, "few"));
	else if(count == 0)
		inkHint->setText(InkMultiplayer::text(layout, "none"));
	else
		inkHint->setText(InkMultiplayer::text(layout, "seated", {std::to_string(count), InkMultiplayer::text(layout, next)}));
}

size_t CMultiPlayers::countEnteredNames() const
{
	return std::count_if(inputNames.begin(), inputNames.end(), [](const auto & playerName)
	{
		return playerName->getText().length();
	});
}

void CMultiPlayers::onChange(std::string newText)
{
	buttonOk->block(hotseat && countEnteredNames() < 2);
	refreshInk();
}

void CMultiPlayers::enterSelectionScreen()
{
	std::vector<std::string> playerNames;
	for(auto playerName : inputNames)
	{
		if (playerName->getText().length())
			playerNames.push_back(playerName->getText());
	}

	Settings playerName = settings.write["general"]["playerName"];
	Settings multiPlayerNames = settings.write["general"]["multiPlayerNames"];
	multiPlayerNames->Vector().clear();
	if (!playerNames.empty())
	{
		playerName->String() = playerNames.front();
		for (auto playerNameIt = playerNames.begin()+1; playerNameIt != playerNames.end(); playerNameIt++)
		{
			multiPlayerNames->Vector().push_back(JsonNode(*playerNameIt));
		}
	}
	else
	{
		// Without the check the saving crashes directly.
		// When empty reset the player's name to the default one. This enables deleting players,
		// by just deleting the names, otherwise some UI element should have been added.
		playerName->String() = "Player";
	}

	if(hotseat && playerNames.size() < 2)
		return;

	if(!host)
	{
		auto savedScreenType = screenType;
		auto savedPlayerNames = playerNames;
		close();
		ENGINE->windows().createAndPushWindow<JoinScreen>(savedScreenType, savedPlayerNames);
		return;
	}
	CMainMenu::openLobby(screenType, host, playerNames, loadMode, false, hotseat);
}

namespace
{
bool hostsLocalServer(bool host)
{
	return host && !settings["session"]["donotstartserver"].Bool();
}

const JsonNode & inkConnectConfig()
{
	return CMainMenuConfig::get().getConfig()["serverConnect"];
}

/// 水墨连接弹窗的布局；模组没给时为空节点
const JsonNode & inkConnectLayout(bool startsLocalServer)
{
	return inkConnectConfig()[startsLocalServer ? "starting" : "join"];
}
}

CSimpleJoinScreen::CSimpleJoinScreen(bool host, const std::string & server, ui16 port)
	: CWindowObject(SHADOW_DISABLED, ImagePath::fromJson(inkConnectLayout(hostsLocalServer(host))["background"]))
	, startsLocalServer(hostsLocalServer(host))
{
	OBJECT_CONSTRUCTION;

	const JsonNode & inkLayout = inkConnectLayout(startsLocalServer);
	if(inkLayout.isStruct())
		buildInk(inkLayout, host);
	else if(!ENGINE->isRoeData())
		buildOriginal(host);

	if(startsLocalServer)
	{
		startConnection();
		return;
	}

	if(inputAddress)
	{
		inputAddress->setCallback(std::bind(&CSimpleJoinScreen::onChange, this, _1));
		inputPort->setCallback(std::bind(&CSimpleJoinScreen::onChange, this, _1));
		inputPort->setFilterNumber(0, 65535);
		inputAddress->giveFocus();
	}

	if(!server.empty())
	{
		inputAddress->setText(server);
		inputPort->setText(std::to_string(port));
		connectToServer();
	}
}

void CSimpleJoinScreen::buildOriginal(bool host)
{
	background = std::make_shared<CPicture>(ImagePath::builtin("MUDIALOG.bmp")); // address background
	pos = background->center(); //center, window has size of bg graphic (x,y = 396,278 w=232 h=212)

	textTitle = std::make_shared<CTextBox>("", Rect(20, 10, 205, 50), 0, FONT_BIG, ETextAlignment::CENTER, Colors::WHITE);
	textTitle->setText(LIBRARY->generaltexth->translate(startsLocalServer ? "vcmi.mainMenu.serverConnecting" : "vcmi.mainMenu.serverAddressEnter"));
	inputAddress = std::make_shared<CTextInput>(Rect(25, 68, 175, 16), background->getSurface());
	inputPort = std::make_shared<CTextInput>(Rect(25, 115, 175, 16), background->getSurface());
	inputAddress->setText(host ? GAME->server().getLocalHostname() : GAME->server().getRemoteHostname());
	inputPort->setText(std::to_string(host ? GAME->server().getLocalPort() : GAME->server().getRemotePort()));

	buttonOk = std::make_shared<CButton>(Point(26, 142), AnimationPath::builtin("MUBCHCK.DEF"), LIBRARY->generaltexth->zelp[560], std::bind(&CSimpleJoinScreen::connectToServer, this), EShortcut::GLOBAL_ACCEPT);
	buttonOk->block(startsLocalServer || inputAddress->getText().empty() || inputPort->getText().empty());
	buttonCancel = std::make_shared<CButton>(Point(142, 142), AnimationPath::builtin("MUBCANC.DEF"), LIBRARY->generaltexth->zelp[561], std::bind(&CSimpleJoinScreen::leaveScreen, this), EShortcut::GLOBAL_CANCEL);
	statusBar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(7, 186, 218, 18), 7, 186));
}

void CSimpleJoinScreen::buildInk(const JsonNode & layout, bool host)
{
	inkStatus = std::make_shared<InkConnectStatus>(layout["status"]);
	buttonCancel = std::make_shared<CButton>(WidgetLayout::point(layout["cancel"], Point()), AnimationPath::fromJson(layout["cancel"]["image"]),
		LIBRARY->generaltexth->zelp[561], std::bind(&CSimpleJoinScreen::leaveScreen, this), EShortcut::GLOBAL_CANCEL);
	buttonCancel->setHoverable(true);

	if(startsLocalServer)
	{
		setInkStatus("starting", "local", true);
		return;
	}

	inputAddress = std::make_shared<InkConnectInput>(layout["address"]);
	inputPort = std::make_shared<InkConnectInput>(layout["port"]);
	inputAddress->setText(host ? GAME->server().getLocalHostname() : GAME->server().getRemoteHostname());
	inputPort->setText(std::to_string(host ? GAME->server().getLocalPort() : GAME->server().getRemotePort()));

	buttonOk = std::make_shared<CButton>(WidgetLayout::point(layout["confirm"], Point()), AnimationPath::fromJson(layout["confirm"]["image"]),
		LIBRARY->generaltexth->zelp[560], std::bind(&CSimpleJoinScreen::connectToServer, this), EShortcut::GLOBAL_ACCEPT);
	buttonOk->setHoverable(true);
	buttonOk->block(inputAddress->getText().empty() || inputPort->getText().empty());
	setInkStatus("idle", "idleNote", false);
}

void CSimpleJoinScreen::setInkStatus(const std::string & titleKey, const std::string & noteKey, bool spinning, bool failed)
{
	if(!inkStatus)
		return;

	// 文字里的 %s 依次是地址、端口（没有 %s 的照原样）
	const std::string address = inputAddress ? inputAddress->getText() : GAME->server().getLocalHostname();
	const std::string port = inputPort ? inputPort->getText() : std::to_string(GAME->server().getLocalPort());
	auto text = [&address, &port](const std::string & key)
	{
		std::string result = inkConnectConfig()["texts"][key].String();
		boost::replace_first(result, "%s", address);
		boost::replace_first(result, "%s", port);
		return result;
	};
	const auto state = spinning ? InkConnectStatus::State::CONNECTING : (failed ? InkConnectStatus::State::FAILED : InkConnectStatus::State::IDLE);
	inkStatus->setState(state, text(titleKey), text(noteKey));
}

void CSimpleJoinScreen::connectToServer()
{
	connecting = true;
	if(textTitle)
		textTitle->setText(LIBRARY->generaltexth->translate("vcmi.mainMenu.serverConnecting"));
	if(buttonOk)
		buttonOk->block(true);
	if(inputAddress)
	{
		inputAddress->removeFocus();
		inputPort->removeFocus();
	}
	ENGINE->input().stopTextInput();
	setInkStatus("connecting", "connectingNote", true);

	startConnection(inputAddress ? inputAddress->getText() : "", inputPort ? static_cast<ui16>(std::stoul(inputPort->getText())) : 0);
}

bool CSimpleJoinScreen::showConnectionFailed()
{
	connecting = false;
	if(textTitle)
		textTitle->setText(LIBRARY->generaltexth->translate("vcmi.mainMenu.serverAddressEnter"));
	if(buttonOk)
		buttonOk->block(inputAddress->getText().empty() || inputPort->getText().empty());
	setInkStatus("failed", "failedNote", false, true);
	return inkStatus != nullptr;
}

void CSimpleJoinScreen::leaveScreen()
{
	if(textTitle)
		textTitle->setText(LIBRARY->generaltexth->translate("vcmi.mainMenu.serverClosing"));
	GAME->server().setState(EClientState::CONNECTION_CANCELLED);
	close();
}

void CSimpleJoinScreen::onChange(const std::string & newText)
{
	if(connecting)
		return;
	if(buttonOk)
		buttonOk->block(inputAddress->getText().empty() || inputPort->getText().empty());
	setInkStatus("idle", "idleNote", false);
}

void CSimpleJoinScreen::startConnection(const std::string & addr, ui16 port)
{
	if(addr.empty())
	{
		GAME->server().startLocalServerAndConnect(false);
	}
	else
	{
		// Show lobby preview before fully connecting as a player
		GAME->server().startLobbyPreview(addr, port, [addr, port]()
		{
			GAME->server().connectToServer(addr, port);
		});
	}
}

namespace
{
const JsonNode & loadingConfig()
{
	return CMainMenuConfig::get().getConfig()["loading"];
}

bool loadingScreenIsScalable()
{
	return loadingConfig().isStruct() && loadingConfig()["scalable"].Bool();
}
}

CLoadingScreen::CLoadingScreen()
	: CLoadingScreen(getBackground())
{
}

CLoadingScreen::CLoadingScreen(ImagePath background)
	// 整屏载入画面不要窗口底图（背景由 buildScalableBackground 等比铺满），也不要窗口投影
	: CWindowObject(loadingScreenIsScalable() ? (BORDERED | SHADOW_DISABLED) : BORDERED, loadingScreenIsScalable() ? ImagePath() : background)
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(TIME);

	ENGINE->music().stopMusic(5000);

	const auto& conf = loadingConfig();

	if(loadingScreenIsScalable())
		buildScalableBackground(background);
	else
	{
		const auto& backgroundConfig = conf["background"];
		if (!backgroundConfig.Vector().empty())
			backimg = std::make_shared<CPicture>(ImagePath::fromJson(*RandomGeneratorUtil::nextItem(backgroundConfig.Vector(), CRandomGenerator::getDefault())));
	}

	for (const JsonNode& node : conf["images"].Vector())
	{
		// 负坐标从窗口右/下边算（整屏画面上题签、落款这类贴边的图用）；原版只用正坐标，不受影响
		auto image = std::make_shared<CPicture>(ImagePath::fromJson(*RandomGeneratorUtil::nextItem(node["name"].Vector(), CRandomGenerator::getDefault())), adjustNegativeCoordinate(node["x"].Integer(), node["y"].Integer()));
		images.push_back(image);
	}

	buildInkProgress(conf["progress"]);
	buildTexts(conf);

	const auto& loadframeConfig = conf["loadframe"];
	if (loadframeConfig.isStruct())
	{
		loadFrame = std::make_shared<CPicture>(
			ImagePath::fromJson(*RandomGeneratorUtil::nextItem(loadframeConfig["name"].Vector(), CRandomGenerator::getDefault())),
			loadframeConfig["x"].Integer(),
			loadframeConfig["y"].Integer()
			);
	}

	const auto& loadbarConfig = conf["loadbar"];
	if (loadbarConfig.isStruct())
	{
		AnimationPath loadbarPath = AnimationPath::fromJson(*RandomGeneratorUtil::nextItem(loadbarConfig["name"].Vector(), CRandomGenerator::getDefault()));
		const int posx = loadbarConfig["x"].Integer();
		const int posy = loadbarConfig["y"].Integer();
		const int blockSize = loadbarConfig["size"].Integer();
		const int blocksAmount = loadbarConfig["amount"].Integer();
		for (int i = 0; i < blocksAmount; ++i) 
		{
			progressBlocks.push_back(std::make_shared<CAnimImage>(loadbarPath, i, 0, posx + i * blockSize, posy));
			progressBlocks.back()->deactivate();
			progressBlocks.back()->visible = false;
		}
	}
}

CLoadingScreen::~CLoadingScreen()
{
}

void CLoadingScreen::buildScalableBackground(const ImagePath & background)
{
	OBJECT_CONSTRUCTION;

	// 窗口铺满整屏；先定好 pos，后面建的子控件坐标就都是屏幕坐标
	pos = Rect(Point(0, 0), ENGINE->screenDimensions());

	if(background.empty())
		return;

	// 背景等比放大到刚好盖满屏幕、居中，多出的一边裁掉（不像主菜单那样拉伸变形：
	// 征途自带的 4:3 载入图放到宽屏上也不会被压扁）
	backimg = std::make_shared<CPicture>(background, Point(0, 0));
	const Point imageSize = backimg->pos.dimensions();
	if(imageSize.x <= 0 || imageSize.y <= 0)
		return;

	const double scale = std::max(double(pos.w) / imageSize.x, double(pos.h) / imageSize.y);
	const Point scaledSize(static_cast<int>(std::ceil(imageSize.x * scale)), static_cast<int>(std::ceil(imageSize.y * scale)));
	backimg->scaleTo(scaledSize);
	backimg->moveTo(Point(pos.x + (pos.w - scaledSize.x) / 2, pos.y + (pos.h - scaledSize.y) / 2));
}

void CLoadingScreen::buildInkProgress(const JsonNode & config)
{
	if(!config.isStruct() || !config["fill"].isString())
		return;

	OBJECT_CONSTRUCTION;

	// {"y": 中线（负数从底边算）, "x": 相对水平居中的偏移, "track": 淡墨槽, "fill": 浓墨笔, "tip": 笔尖光,
	//  "start"/"end": 进度 0 与满时墨笔露到图内哪个 x, "smoothing": 平滑时间常数（毫秒）,
	//  "tipAnchor": 笔尖光图里对准前沿的列（缺省为图正中）, "trailStart": 笔尖光左端最远拖到墨笔图的哪个 x}
	progressCenterY = adjustNegativeCoordinate(0, config["y"].Integer()).y;
	const int offsetX = config["x"].Integer();

	// "left"：槽左边贴屏幕左边这么远（水墨武侠载入画面的通栏细进度条，2026-12-14）；不给时槽与墨笔各自水平居中
	const bool leftAligned = config["left"].isNumber();
	const int left = static_cast<int>(config["left"].Integer());
	progressFillInset = static_cast<int>(config["fillInset"].Integer());
	auto centered = [this, offsetX, leftAligned, left](const std::shared_ptr<CPicture> & picture)
	{
		const int x = leftAligned ? left : (pos.w - picture->pos.w) / 2 + offsetX;
		picture->moveTo(Point(pos.x + x, pos.y + progressCenterY - picture->pos.h / 2));
	};

	if(config["track"].isString())
	{
		progressTrack = std::make_shared<CPicture>(ImagePath::fromJson(config["track"]), Point(0, 0));
		centered(progressTrack);
	}

	progressFill = std::make_shared<CPicture>(ImagePath::fromJson(config["fill"]), Point(0, 0));
	centered(progressFill);
	if(leftAligned)
		progressFill->moveBy(Point(progressFillInset, 0));

	if(config["tip"].isString())
		progressTip = std::make_shared<CPicture>(ImagePath::fromJson(config["tip"]), Point(0, 0));

	const int fillWidth = progressFill->pos.w;
	progressStart = std::clamp<int>(config["start"].isNumber() ? config["start"].Integer() : 0, 0, fillWidth);
	progressEnd = std::clamp<int>(config["end"].isNumber() ? config["end"].Integer() : fillWidth, progressStart, fillWidth);
	progressSmoothing = config["smoothing"].isNumber() ? static_cast<float>(config["smoothing"].Float()) : 0.f;
	if(progressTip)
		progressTipAnchor = std::clamp<int>(config["tipAnchor"].isNumber() ? config["tipAnchor"].Integer() : progressTip->pos.w / 2, 0, progressTip->pos.w);
	progressTrailStart = std::clamp<int>(config["trailStart"].Integer(), 0, fillWidth);
}

void CLoadingScreen::buildTexts(const JsonNode & config)
{
	OBJECT_CONSTRUCTION;

	// 状态字与提示都水平居中，"y" 是文字中线（负数从底边算）
	// "align": "left" 时 (x, y) 是文字左上角（负数从右 / 下边算），给了 "width" 就按这么宽折行；
	// 不给 align 时照旧水平居中、"x" 是相对屏幕中线的偏移、"y" 是文字中线
	auto makeLabel = [this](const JsonNode & node, EFonts defaultFont, const std::string & text) -> std::shared_ptr<CLabel>
	{
		const EFonts font = WidgetLayout::font(node["font"], defaultFont);
		const ColorRGBA color = WidgetLayout::color(node["color"], Colors::WHITE);
		if(node["align"].String() == "left")
		{
			const Point at = adjustNegativeCoordinate(node["x"].Integer(), node["y"].Integer());
			if(node["width"].isNumber())
				return std::make_shared<CMultiLineLabel>(Rect(at.x, at.y, node["width"].Integer(), node["height"].isNumber() ? node["height"].Integer() : 40),
					font, ETextAlignment::TOPLEFT, color, text);
			return std::make_shared<CLabel>(at.x, at.y, font, ETextAlignment::TOPLEFT, color, text);
		}
		const Point center(pos.w / 2 + static_cast<int>(node["x"].Integer()), adjustNegativeCoordinate(0, node["y"].Integer()).y);
		return std::make_shared<CLabel>(center.x, center.y, font, ETextAlignment::CENTER, color, text);
	};

	const auto & status = config["status"];
	if(status.isStruct())
	{
		statusText = status["text"].String();
		statusPercent = status["percent"].Bool();
		// 状态字与百分比之间的分隔（隶书字库没有小号间隔点，“·”会画成大圆点，模组可换成“……”之类）
		statusSeparator = status["separator"].isString() ? status["separator"].String() : " · ";
		statusLabel = makeLabel(status, FONT_BIG, statusText);
	}

	// "percent"：百分比单独一个标签，状态字就只写 "status".text
	const auto & percent = config["percent"];
	if(percent.isStruct())
	{
		statusPercent = false;
		percentSuffix = percent["suffix"].String();
		percentLabel = makeLabel(percent, FONT_BIG, "0" + percentSuffix);
	}

	const auto & hint = config["hint"];
	if(hint.isStruct() && !hint["texts"].Vector().empty())
	{
		const std::string & text = RandomGeneratorUtil::nextItem(hint["texts"].Vector(), CRandomGenerator::getDefault())->String();
		hintLabel = makeLabel(hint, FONT_SMALL, hint["prefix"].String() + text);
	}

	buildMapName(config["mapName"]);
	updateInkProgress();
}

void CLoadingScreen::buildMapName(const JsonNode & config)
{
	if(!config.isStruct() || !GAME->server().mi)
		return;

	OBJECT_CONSTRUCTION;
	// 舆图名竖排：一字一个标签，(x, y) 是第一个字的上沿中点，往下每字 "step"；空格和半角符号跳过，最多 "maxChars" 个字
	const std::string name = GAME->server().mi->getNameTranslated(&GAME->translator());
	const Point start = adjustNegativeCoordinate(config["x"].Integer(), config["y"].Integer());
	const int step = config["step"].isNumber() ? config["step"].Integer() : 30;
	const size_t maxChars = config["maxChars"].isNumber() ? config["maxChars"].Integer() : 8;
	const EFonts font = WidgetLayout::font(config["font"], FONT_BIG);
	const ColorRGBA color = WidgetLayout::color(config["color"], Colors::WHITE);
	for(size_t i = 0; i < name.size() && mapNameLabels.size() < maxChars;)
	{
		const size_t size = std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(name[i]));
		const std::string ch = name.substr(i, size);
		i += size;
		if(size == 1 && !std::isalnum(static_cast<unsigned char>(ch[0])))
			continue;
		const int y = start.y + static_cast<int>(mapNameLabels.size()) * step;
		mapNameLabels.push_back(std::make_shared<CLabel>(start.x, y, font, ETextAlignment::TOPCENTER, color, ch));
	}
}

bool CLoadingScreen::updateInkProgress()
{
	bool changed = false;

	const int percent = static_cast<int>(std::round(shownProgress * 100.f));
	if(statusLabel && statusPercent && percent != shownPercent)
	{
		shownPercent = percent;
		statusLabel->setText(statusText + statusSeparator + std::to_string(percent) + "%");
		changed = true;
	}
	if(percentLabel && percent != shownPercent)
	{
		shownPercent = percent;
		percentLabel->setText(std::to_string(percent) + percentSuffix);
		changed = true;
	}

	if(!progressFill)
		return changed;

	// 至少露一个像素：起笔处总有一点墨
	const int width = std::max(1, progressStart + static_cast<int>(std::round((progressEnd - progressStart) * shownProgress)));
	if(width == shownFillWidth)
		return changed;

	shownFillWidth = width;
	progressFill->srcRect = Rect(0, 0, width, progressFill->pos.h);
	if(progressTip)
	{
		// 笔尖光的 tipAnchor 列对准墨笔前沿；拖在后面的青色余光不越过起笔处（进度刚开始时余光比露出的墨长）
		const int left = progressFill->pos.x + width - progressTipAnchor;
		const int cut = std::clamp(progressFill->pos.x + progressTrailStart - left, 0, progressTip->pos.w - 1);
		progressTip->srcRect = Rect(cut, 0, progressTip->pos.w - cut, progressTip->pos.h);
		progressTip->moveTo(Point(left + cut, pos.y + progressCenterY - progressTip->pos.h / 2));
	}
	return true;
}

void CLoadingScreen::tick(uint32_t msPassed)
{
	if(!progressBlocks.empty())
	{
		int status = float(get()) / 255.f * progressBlocks.size();

		for(int i = 0; i < status; ++i)
		{
			progressBlocks.at(i)->activate();
			progressBlocks.at(i)->visible = true;
		}
	}

	if(progressFill || statusPercent || percentLabel)
	{
		const float target = float(get()) / 255.f;
		if(finished())
		{
			// 服务器建完对局：剩下的一段在 finishCatchUp 毫秒里匀速走完（之后网络线程占着界面锁搭大地图，画面停在满格）
			constexpr float finishCatchUp = 120.f;
			if(finishStartProgress < 0.f)
				finishStartProgress = shownProgress;
			if(progressSmoothing <= 0.f)
				shownProgress = 1.f;
			else
				shownProgress = std::min(1.f, shownProgress + (1.f - finishStartProgress) * float(msPassed) / finishCatchUp);
		}
		else if(progressSmoothing <= 0.f || target < shownProgress)
			shownProgress = target;
		else if(msPassed > 0)
		{
			shownProgress += (target - shownProgress) * (1.f - std::exp(-float(msPassed) / progressSmoothing));
			if(target - shownProgress < 0.002f)
				shownProgress = target;
		}

		if(updateInkProgress())
			redraw();
	}
}

void CLoadingScreen::showAll(Canvas & to)
{
	CWindowObject::showAll(to);

	// 原版一格格的进度块没有平滑，完成时画一次就算满格
	if(finished() && (shownProgress >= 1.f || !(progressFill || statusPercent || percentLabel)))
		completeShown = true;
}

bool CLoadingScreen::waitUntilShownComplete(std::chrono::milliseconds timeout) const
{
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	while(!completeShown && std::chrono::steady_clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
	return completeShown;
}

ImagePath CLoadingScreen::getBackground()
{
	ImagePath fname = ImagePath::builtin("loadbar");
	const auto & conf = CMainMenuConfig::get().getConfig()["loading"];

	if(conf.isStruct())
	{
		if(conf["background"].isVector())
			return ImagePath::fromJson(*RandomGeneratorUtil::nextItem(conf["background"].Vector(), CRandomGenerator::getDefault()));
		
		if(conf["background"].isString())
			return ImagePath::fromJson(conf["background"]);
		
		return fname;
	}
	
	if(conf.isVector() && !conf.Vector().empty())
		return ImagePath::fromJson(*RandomGeneratorUtil::nextItem(conf.Vector(), CRandomGenerator::getDefault()));
	
	return fname;
}
