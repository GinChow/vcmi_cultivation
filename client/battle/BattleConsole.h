/*
 * BattleConsole.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../windows/CWindowObject.h"

class BattleInterface;
class CFilledTexture;
class CButton;
class TransparentFilledRectangle;
class CTextBox;

class BattleConsoleWindow : public CWindowObject
{
private:
	std::shared_ptr<CFilledTexture> backgroundTexture;
	std::shared_ptr<CButton> buttonOk;
	std::shared_ptr<TransparentFilledRectangle> textBoxBackgroundBorder;
	std::shared_ptr<CTextBox> textBox;

public:
	BattleConsoleWindow(const std::string & text);
};

/// Class which shows the console at the bottom of the battle screen and manages the text of the console
class BattleConsole : public CIntObject, public IStatusBar
{
private:
	const BattleInterface & owner;

	std::shared_ptr<CPicture> background;

	/// List of all texts added during battle, essentially - log of entire battle
	std::vector<std::string> logEntries;

	/// 整场战报原文：每次 addText 一条、不拆行（整份战报大窗口按它自己的宽度重新折行；logEntries 是按控制台或卷轴宽度拆好的）
	std::vector<std::string> fullEntries;

	/// Current scrolling position, to allow showing older entries via scroll buttons
	int scrollPosition;

	/// current hover text set on mouse move, takes priority over log entries
	std::string hoverText;

	/// current text entered via in-game console, takes priority over both log entries and hover text
	std::string consoleText;

	/// if true then we are currently entering console text
	bool enteringText;

	/// 整案模式（2026-12-04）：控件只是书案中段的一行悬停说明，战报正文由卷轴（BattleLogScroll）显示
	bool deskMode = false;
	/// 战报按这个宽度拆行（整案模式下是卷轴正文宽度），0 表示按控件宽
	int wrapWidth = 0;
	ColorRGBA statusColor = ColorRGBA(255, 255, 255);

	/// splits text into individual strings for battle log
	std::vector<std::string> splitText(const std::string & text) const;

	/// select line(s) that will be visible in UI
	std::vector<std::string> getVisibleText() const;

public:
	BattleConsole(const BattleInterface & owner, const std::shared_ptr<CPicture> & backgroundSource, const Point & objectPos, const Point & imagePos, const Point & size);
	/// 整案模式：area 是书案上悬停说明那一行（屏幕坐标），wrap 是卷轴正文宽度
	BattleConsole(const BattleInterface & owner, const Rect & area, int wrap, const ColorRGBA & textColor);

	/// 整案模式：战报按卷轴正文宽度拆行
	void setWrapWidth(int width) { wrapWidth = width; }

	/// 整场战报（已按宽度拆好行）
	const std::vector<std::string> & getLogEntries() const { return logEntries; }
	/// 整场战报原文（一条一句，没拆行）
	const std::vector<std::string> & getFullEntries() const { return fullEntries; }
	/// 正显示悬停说明或在输入控制台文字（整案模式下这时书案不画段名）
	bool hasStatusText() const { return enteringText || !hoverText.empty() || !consoleText.empty(); }

	void showAll(Canvas & to) override;
	void deactivate() override;

	void clickPressed(const Point & cursorPosition) override;

	bool addText(const std::string & text); //adds text at the last position; returns false if failed (e.g. text longer than 70 characters)
	void scrollUp(ui32 by = 1); //scrolls console up by 'by' positions
	void scrollDown(ui32 by = 1); //scrolls console up by 'by' positions

	// IStatusBar interface
	void write(const std::string & Text) override;
	void clearIfMatching(const std::string & Text) override;
	void clear() override;
	void setEnteringMode(bool on) override;
	void setEnteredText(const std::string & text) override;
};
