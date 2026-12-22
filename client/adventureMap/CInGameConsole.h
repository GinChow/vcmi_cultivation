/*
 * CInGameConsole.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"

class InkChatOverlay;

class CInGameConsole : public CIntObject
{
private:
	struct TextState
	{
		std::string text;
		uint32_t timeOnScreen;
	};

	/// Currently visible texts in the overlay
	std::vector<TextState> texts;

	/// previously entered texts, for up/down arrows to work
	std::vector<std::string> previouslyEntered;

	/// displayed entry from previouslyEntered - if none it's -1
	int prevEntDisp;

	/// timeout for new texts (in ms)
	static constexpr int defaultTimeout = 10000;

	/// how many texts can be displayed simultaneously
	static constexpr int maxDisplayedTexts = 10;

	std::weak_ptr<IStatusBar> currentStatusBar;
	std::string enteredText;

	/// 模组给了墨笔样式时的消息与输入行；为空时是原版的绿字
	std::unique_ptr<InkChatOverlay> ink;

	/// 正在输入、而且输入行由控制台自己画时为真：大地图上画在地图区左下角，不借用右栏状态栏；
	/// 战斗里有墨笔样式时也自己画，否则仍写进战斗日志栏
	bool ownInputLine = false;

	/// Returns true if console is active and player is currently entering text
	bool isEnteringText() const;

	/// 控制台此刻铺在大地图上（大地图激活时把 pos 设成自己的整屏区域，战斗里是战场区域）
	bool onAdventureMap() const;
	/// 自己画的输入行在哪里（逻辑坐标）
	Rect ownInputArea() const;
	/// 没有墨笔样式时，大地图地图区左下角的输入行位置
	Rect adventureInputArea() const;
	/// 开始 / 结束接收文字：大地图上自己开文本输入（输入法候选框跟着输入行），别处交给当前状态栏
	void beginInputTarget();
	void endInputTarget();
	/// 画大地图左下角的输入框：宣纸底、泥金边、左侧石绿签条、墨色字，放不下时只显示末尾
	void drawInputLine(Canvas & to, const Rect & area) const;

	void showRecentChatHistory();
	void addMessageSilent(const std::string & timeFormatted, const std::string & senderName, const std::string & messageText);
public:
	void addMessage(const std::string & timeFormatted, const std::string & senderName, const std::string & messageText);

	void tick(uint32_t msPassed) override;
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
	void deactivate() override;
	void keyPressed(EShortcut key) override;
	void textInputted(const std::string & enteredText) override;
	void textEdited(const std::string & enteredText) override;
	bool captureThisKey(EShortcut key) override;

	void startEnteringText();
	void endEnteringText(bool processEnteredText);
	void refreshEnteredText();

	CInGameConsole();
	~CInGameConsole();
};
