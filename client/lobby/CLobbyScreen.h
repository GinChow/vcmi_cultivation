/*
 * CLobbyScreen.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CSelectionBase.h"

class CBonusSelection;
class GraphicalPrimitiveCanvas;

class CLobbyScreen final : public CSelectionBase
{
public:
	CLobbyScreen(ESelectionScreen type, bool hideScreen = false);
	~CLobbyScreen();
	void toggleTab(std::shared_ptr<CIntObject> tab) final;
	void start(bool campaign);
	void startCampaign();
	void startScenario(bool allowOnlyAI = false);
	void toggleMode(bool host);
	void toggleChat();
	/// 大厅里来了一句话（别人说的、自己说的、大厅通知）
	void addChatMessage(const std::string & sender, const std::string & text, const std::string & time);
	void keyPressed(EShortcut key) override;

	void updateAfterStateChange();
	void onRemoteClientLobbyStateChanged();

	const CMapInfo * getMapInfo() final;
	const StartInfo * getStartInfo() final;

	std::shared_ptr<CBonusSelection> bonusSel;

private:
	std::shared_ptr<CButton> buttonChat;
	/// 水墨开局大厅：左上回退箭头、“单人场景 · 选择场景”
	std::shared_ptr<CButton> inkBackArrow;
	std::shared_ptr<CLabel> inkSubtitle;
	/// 水墨联网大厅：右栏上沿的“场景”“叙话”两个页签；看着“场景”时来了新话，“叙话”亮一粒朱点
	std::shared_ptr<CButton> inkScenarioTab;
	std::shared_ptr<CButton> inkChatTab;
	bool inkUnread = false;
	std::shared_ptr<GraphicalPrimitiveCanvas> blackScreen;

	bool waitingForPlayersMessageShown = false;
	bool compatibilityFilterInitialized = false;
	size_t lastRequiredHumanPlayers = 0;
	std::string lastCompatibilityNotice;

	bool isMultiplayerNetworkLobby() const;
	bool isMultiplayerHost() const;
	bool canStartLobbyGame() const;
	bool isLanOrOnlineMultiplayerHost() const;
	void updateCompatibilityNotice(size_t requiredHumanPlayers);
	void updateHostLobbyChatState();
	void updateStartButtonState();
	/// 水墨开局大厅：页签、返回箭头、副题换成布局里的位置和图
	void buildInkFrame();
	/// 水墨开局大厅：按当前页换页签高亮、副题、主键（纯战斗写“开战”）和右栏
	void updateInkFrame();
	/// 联网大厅的身份：单人场景 / 同屏轮流 / 联机做东 / 联机作客
	static std::string inkModeName();
	void showInkCard(bool chat);
	void updateInkCardTabs();
};
