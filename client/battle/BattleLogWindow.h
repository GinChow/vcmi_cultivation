/*
 * BattleLogWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../windows/CWindowObject.h"

class CButton;
class CSlider;
class JsonNode;

/// 整份战报大窗口（整案战斗界面，2026-12-05）：青绿金碧底图（织锦回纹框、包角题签“战报”、角上山水，模组出图），
/// 战报按正文宽度折行后逐行画——普通行同卷轴（{#色|…} 分色、左对齐），“— 第 N 轮 —”居中淡墨、两侧泥金细线；
/// 右侧竖滑条（换皮）和滚轮翻看，打开时停在最新。布局读 battleWindow2.json 的 desk.logWindow。
/// 不是整案界面时仍用原版 BattleConsoleWindow。
class BattleLogWindow : public CWindowObject
{
	struct Line
	{
		std::string text;
		bool round = false; ///< 轮次分隔行（text 已去掉两头的“—”）
	};

	std::vector<Line> lines;
	Rect textArea; ///< 正文区，相对窗口
	int lineHeight;
	int firstLine = 0; ///< 最上面显示的是第几行
	ColorRGBA ink;
	ColorRGBA gray;
	ColorRGBA rule;
	int ruleInset; ///< 分隔行两侧泥金线离正文区左右边的距离
	int ruleGap; ///< 泥金线离“第 N 轮”字的距离

	std::shared_ptr<CSlider> slider;
	std::shared_ptr<CButton> ok;

	int capacity() const;
	void showLines(Canvas & to) const;

public:
	/// entries：战报原文，一条一句（BattleConsole::getFullEntries）；layout：desk.logWindow
	BattleLogWindow(const std::vector<std::string> & entries, const JsonNode & layout);

	void showAll(Canvas & to) override;
};
