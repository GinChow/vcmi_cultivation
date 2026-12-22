/*
 * CSelectionBase.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../mainmenu/CMainMenu.h"

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

class CMapInfo;
struct StartInfo;
struct PlayerInfo;

class CButton;
class CTextBox;
class CTextInput;
class CAnimImage;
class CToggleGroup;
class RandomMapTab;
class OptionsTab;
class TurnOptionsTab;
class ExtraOptionsTab;
class SelectionTab;
class BattleOnlyModeTab;
class InfoCard;
class CChatBox;
class PvPBox;
class TownSelector;
class CLabel;
class CSlider;
class CFlagBox;
class CLabelGroup;
class TransparentFilledRectangle;
class FilledTexturePlayerColored;
class LRClickableArea;
class InkSaveDetail;
class InkScenarioDetail;
class InkLobbyChat;

/// 大厅布局（模组换皮用）：config/widgets/lobby.json，没有这个文件时返回空节点，大厅保持原版排布。
/// 只读一次；字段见各处 WidgetLayout 调用的默认值（信息卡位置与字色、各按钮位置与图、场景列表字色与滑条等）。
const JsonNode & lobbyLayout();
/// 水墨载入 / 保存页布局（lobby.json "ink"，只用于载入、保存两种画面，布局里有 "background" 才算数），不用时为空节点
const JsonNode & inkLobbyLayout(ESelectionScreen type);
/// 水墨开局大厅布局（lobby.json "inkNew"，概念图 10a～10e：场景、玩家、随机图、规则、纯战斗五页整屏），新游戏都用它；
/// 联网读档也用这一套，有几件不同（题字、页签、存档列表），写在 "load" 里叠上去。不用时为空节点
const JsonNode & inkNewLayout(ESelectionScreen type);
/// 联网对局的大厅（做东建房、登门加入、论道台的房间）；热座不算
bool isNetworkLobby();
/// 在别人做东的联网大厅里作客：舆图、规则、难度都由东家定
bool isLobbyGuest();

class ISelectionScreenInfo
{
public:
	ESelectionScreen screenType;

	ISelectionScreenInfo(ESelectionScreen ScreenType = ESelectionScreen::unknown);
	virtual ~ISelectionScreenInfo();
	virtual const CMapInfo * getMapInfo() = 0;
	virtual const StartInfo * getStartInfo() = 0;

	virtual int getCurrentDifficulty();
	virtual PlayerInfo getPlayerInfo(PlayerColor color);

	/// 水墨保存页选“新存档”时右栏显示的当前这局：旁注与说明（其余画面为空）
	virtual const JsonNode * inkLiveMeta() { return nullptr; }

};

/// The actual map selection screen which consists of the options and selection tab
class CSelectionBase : public CWindowObject, public ISelectionScreenInfo
{
public:
	std::shared_ptr<InfoCard> card;

	std::shared_ptr<CButton> buttonSelect;
	std::shared_ptr<CButton> buttonRMG;
	std::shared_ptr<CButton> buttonOptions;
	std::shared_ptr<CButton> buttonBattleMode;
	std::shared_ptr<CButton> buttonExtraOptions;
	std::shared_ptr<CButton> buttonStart;
	std::shared_ptr<CButton> buttonBack;

	/// 按钮布局：水墨载入/保存页读 lobby.json "ink"."buttons"，其余读 "buttons"
	const JsonNode & buttonLayout(const std::string & name) const;
	std::shared_ptr<CButton> buttonSimturns;

	std::vector<std::shared_ptr<CPicture>> images;

	std::shared_ptr<SelectionTab> tabSel;
	std::shared_ptr<OptionsTab> tabOpt;
	std::shared_ptr<TurnOptionsTab> tabTurnOptions;
	std::shared_ptr<ExtraOptionsTab> tabExtraOptions;
	std::shared_ptr<RandomMapTab> tabRand;
	std::shared_ptr<BattleOnlyModeTab> tabBattleOnlyMode;
	std::shared_ptr<CIntObject> curTab;

	CSelectionBase(ESelectionScreen type);
	virtual void toggleTab(std::shared_ptr<CIntObject> tab);
	void keyPressed(EShortcut key) override;
};

class InfoCard : public CIntObject
{
	std::shared_ptr<CPicture> playerListBg;
	std::shared_ptr<CPicture> background;

	std::shared_ptr<CAnimImage> iconsVictoryCondition;
	std::shared_ptr<CAnimImage> iconsLossCondition;
	std::shared_ptr<CAnimImage> iconsMapSizes;

	std::shared_ptr<CLabel> labelSaveDate;
	std::shared_ptr<CLabel> labelMapSize;
	std::shared_ptr<CLabel> labelScenarioName;
	std::shared_ptr<CLabel> labelScenarioDescription;
	std::shared_ptr<CLabel> labelVictoryCondition;
	std::shared_ptr<CLabel> labelLossCondition;
	std::shared_ptr<CLabel> labelMapDiff;
	std::shared_ptr<CLabel> labelPlayerDifficulty;
	std::shared_ptr<CLabel> labelRating;
	std::shared_ptr<CLabel> labelCampaignDescription;

	std::shared_ptr<CLabel> mapName;
	std::shared_ptr<CTextBox> mapDescription;
	std::shared_ptr<CLabel> labelDifficulty;
	std::shared_ptr<CLabel> labelDifficultyPercent;
	std::shared_ptr<CLabel> labelVictoryConditionText;
	std::shared_ptr<CLabel> labelLossConditionText;

	std::shared_ptr<CLabelGroup> labelGroupPlayers;
	std::shared_ptr<CButton> buttonInvitePlayers;
	std::shared_ptr<CButton> buttonOpenGlobalLobby;

	std::shared_ptr<PvPBox> pvpBox;
	/// 水墨载入/保存页的右栏（有它时原版信息卡的部件全藏起）
	std::shared_ptr<InkSaveDetail> inkDetail;
	void showInkDetail();
	/// 水墨开局大厅的右栏（有它时原版信息卡的部件全藏起）
	std::shared_ptr<InkScenarioDetail> inkScenario;
	/// 联网大厅右栏的“叙话”页，和 inkScenario 同占一处，showChat 为真时露它
	std::shared_ptr<InkLobbyChat> inkChat;
	std::string battleField;
	ImagePath battleFieldImage;
	void showInkScenario();
	void updateInkChat(bool battle);
	/// 水墨大厅右键各家归属：分队浮窗
	static void showInkTeams();
public:

	bool showChat;
	std::shared_ptr<CChatBox> chat;
	std::shared_ptr<CFlagBox> flagbox;

	std::shared_ptr<CToggleGroup> iconDifficulty;

	InfoCard();
	void disableLabelRedraws();
	void changeSelection();
	void clearSelection();
	void toggleChat();
	void setChat(bool activateChat);
	/// 水墨开局大厅：纯战斗选了哪片战场（右栏显示它的图和名字）
	void setBattleField(const std::string & name, const ImagePath & image);
	/// 水墨联网大厅：来了一句话。没有“叙话”页时返回 false，由原版聊天框去写
	bool addInkMessage(const std::string & sender, const std::string & text, const std::string & time);
	bool hasInkChat() const { return inkChat != nullptr; }
};

class CChatBox : public CIntObject
{
public:
	std::shared_ptr<CTextBox> chatHistory;
	std::shared_ptr<CTextInput> inputBox;
	std::shared_ptr<TransparentFilledRectangle> inputBackground;

	CChatBox(const Rect & rect);

	void keyPressed(EShortcut key) override;
	bool captureThisKey(EShortcut key) override;
	void addNewMessage(const std::string & text);
};

class PvPBox : public CIntObject
{
	std::shared_ptr<FilledTexturePlayerColored> backgroundTexture;
	std::shared_ptr<TransparentFilledRectangle> backgroundBorder;
	
	std::shared_ptr<TownSelector> townSelector;

	std::shared_ptr<CButton> buttonFlipCoin;
	std::shared_ptr<CButton> buttonRandomTown;
	std::shared_ptr<CButton> buttonRandomTownVs;
	std::shared_ptr<CButton> buttonHandicap;
public:
	PvPBox(const Rect & rect);
};

class TownSelector : public CIntObject
{
	std::map<FactionID, std::shared_ptr<CAnimImage>> towns;
	std::map<FactionID, std::shared_ptr<LRClickableArea>> townsArea;
	std::shared_ptr<CSlider> slider;

	void sliderMove(int slidPos);
	void updateListItems();

public:
	std::map<FactionID, bool> townsEnabled;

	TownSelector(const Point & loc);
};

class CFlagBox : public CIntObject
{
	std::shared_ptr<CLabel> labelAllies;
	std::shared_ptr<CLabel> labelEnemies;
	std::vector<std::shared_ptr<CAnimImage>> flagsAllies;
	std::vector<std::shared_ptr<CAnimImage>> flagsEnemies;

public:
	CFlagBox(const Rect & rect);
	void recreate();
	void showPopupWindow(const Point & cursorPosition) override;
	void showTeamsPopup();

	class CFlagBoxTooltipBox : public CWindowObject
	{
		std::shared_ptr<CLabel> labelTeamAlignment;
		std::shared_ptr<CLabelGroup> labelGroupTeams;
		std::vector<std::shared_ptr<CAnimImage>> iconsFlags;
	public:
		CFlagBoxTooltipBox();
	};
};

extern ISelectionScreenInfo * SEL;
