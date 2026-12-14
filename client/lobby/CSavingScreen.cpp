/*
 * CSavingScreen.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "CSavingScreen.h"
#include "../widgets/WidgetLayout.h"
#include "../../lib/json/JsonNode.h"
#include "SelectionTab.h"
#include "InkSaveInfo.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../widgets/Buttons.h"
#include "../widgets/CTextInput.h"

#include "../../lib/callback/CCallback.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/StartInfo.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/filesystem/SavegamePath.h"
#include "../../lib/mapping/CMapInfo.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/GameLibrary.h"

CSavingScreen::CSavingScreen()
	: CSelectionBase(ESelectionScreen::saveGame)
{
	OBJECT_CONSTRUCTION;
	center(pos);
	localMi = std::make_shared<CMapInfo>();
	localMi->mapHeader = std::unique_ptr<CMapHeader>(new CMapHeader(*GAME->interface()->cb->getMapHeader()));

	tabSel = std::make_shared<SelectionTab>(screenType);
	tabSel->curFolder = SavegamePath::getGameDirectoryName(
		*GAME->interface()->cb->getStartInfo(),
		*GAME->interface()->cb->getMapHeader());
	tabSel->callOnSelect = std::bind(&CSavingScreen::changeSelection, this, _1);
	if(tabSel->isInk())
	{
		// 水墨保存页：先截当前大地图（列表读存档目录前截，虚拟文件系统才收得进这张图），右栏“新存档”显示这一局
		liveThumbnail = InkSaveInfo::captureLiveThumbnail();
		liveMeta["meta"] = InkSaveInfo::describeCurrentGame();
		if(!liveThumbnail.empty())
			liveMeta["meta"]["thumb"].String() = InkSaveInfo::fileStem(liveThumbnail) + ".png";
		liveMap = localMi;
		liveMap->fileURI = "Saves/_current"; // 缩略图按存档目录根找临时图
		tabSel->callOnNewSave = [this]()
		{
			localMi = liveMap;
			card->changeSelection();
			card->redraw();
		};
	}
	tabSel->toggleMode();
	curTab = tabSel;

	buttonStart = std::make_shared<CButton>(Point(411, 535), AnimationPath::builtin("SCNRSAV.DEF"), LIBRARY->generaltexth->zelp[103], std::bind(&CSavingScreen::saveGame, this), EShortcut::LOBBY_SAVE_GAME);
	WidgetLayout::applyButton(buttonStart, buttonLayout("save"));

	if(tabSel->isInk())
		tabSel->selectNewSave();

	GAME->interface()->gamePause(true);
}

const JsonNode * CSavingScreen::inkLiveMeta()
{
	return tabSel && tabSel->isInk() && tabSel->isNewSaveSelected() ? &liveMeta : nullptr;
}

const CMapInfo * CSavingScreen::getMapInfo()
{
	return localMi.get();
}

const StartInfo * CSavingScreen::getStartInfo()
{
	if (localMi)
		return localMi->scenarioOptionsOfSave.get();
	return GAME->interface()->cb->getStartInfo();
}

void CSavingScreen::changeSelection(std::shared_ptr<CMapInfo> to)
{
	if(localMi == to)
		return;

	localMi = to;
	card->changeSelection();
	card->redraw();
}

void CSavingScreen::close()
{
	InkSaveInfo::discardLiveThumbnail(liveThumbnail);
	liveThumbnail.clear();
	GAME->interface()->gamePause(false);
	CSelectionBase::close();
}

void CSavingScreen::saveGame()
{
	if(!(tabSel && tabSel->inputName && tabSel->inputName->getText().size()))
		return;

	std::string folder = tabSel->curFolder;
	if(tabSel->isInk() && !tabSel->isNewSaveSelected())
	{
		// 水墨保存页点了已有的存档：存进那份存档所在的局目录（列表不分目录，可能是别的局）
		if(const auto selected = tabSel->getSelectedMapInfo())
		{
			const std::string & uri = selected->originalFileURI.empty() ? selected->fileURI : selected->originalFileURI;
			const auto slash = uri.find_last_of('/');
			const auto first = uri.find('/');
			if(slash != std::string::npos && first != std::string::npos)
				folder = slash > first ? uri.substr(first + 1, slash - first) : std::string();
		}
	}
	std::string path = "Saves/" + folder + tabSel->inputName->getText();

	auto overWrite = [this, path]() -> void
	{
		tabSel->rememberSave(path);
		GAME->interface()->cb->save(path, true);
		if(tabSel->isInk())
		{
			// 旁注、缩略图跟着存档写（临时截图挪过去，下面 close 就不再删它）
			InkSaveInfo::write(path, liveThumbnail, liveMeta["meta"]);
			liveThumbnail.clear();
		}
		close();
	};

	auto confirmOverwrite = [this, path, overWrite]()
	{
		if(CResourceHandler::get("local")->existsResource(ResourcePath(path, EResType::SAVEGAME)))
		{
			MetaString hlp = MetaString::createFromTextID("core.genrltxt.493"); //%s exists. Overwrite?
			hlp.replaceRawString(tabSel->inputName->getText());
			GAME->interface()->showYesNoDialog(hlp.toString(&GAME->translator()), overWrite, nullptr);
		}
		else
		{
			overWrite();
		}
	};

	if(SavegamePath::isAutosaveName(tabSel->inputName->getText()))
	{
		const std::string warning = LIBRARY->generaltexth->translate("vcmi.savingScreen.autosaveNameWarning");
		GAME->interface()->showYesNoDialog(warning, confirmOverwrite, nullptr);
	}
	else
		confirmOverwrite();
}
