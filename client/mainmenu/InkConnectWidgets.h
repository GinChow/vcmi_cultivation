/*
 * InkConnectWidgets.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../widgets/CTextInput.h"

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

class CAnimImage;
class CLabel;
class CPicture;

/// 水墨连接弹窗（概念图 47c）的两件：状态栏、描金边的输入框。布局在 mainmenu.json "serverConnect"，见 CSimpleJoinScreen

/// 状态栏：不透明底图 + 转圈 + 一句状态 + 一行小字。转圈时每帧只重画这一块
class InkConnectStatus : public CIntObject
{
	const JsonNode & config;
	std::shared_ptr<CPicture> background;
	std::shared_ptr<CAnimImage> spinner;
	std::shared_ptr<CLabel> titleLabel;
	std::shared_ptr<CLabel> noteLabel;
	uint32_t spinnerTime = 0;

public:
	enum class State { IDLE, CONNECTING, FAILED };

	explicit InkConnectStatus(const JsonNode & config);

	/// 换状态与两行字；只有 CONNECTING 有转圈，没有转圈时文字靠左
	void setState(State state, const std::string & title, const std::string & note);

	void tick(uint32_t msPassed) override;
};

/// 输入框：底图由布局给，得到焦点时盖一层描金边；布局给了 "placeholder" 时，没填字又没有焦点就显示那句提示
class InkConnectInput : public CTextInput
{
	ImagePath focusImage;
	int padding;
	const JsonNode & config;
	std::shared_ptr<CPicture> focusFrame;
	std::shared_ptr<CLabel> placeholder;

	void onFocusGot() override;
	void onFocusLost() override;

public:
	explicit InkConnectInput(const JsonNode & config);

	/// 按焦点和有没有字重摆描金边、提示；用 setText 改过字之后要自己调一次
	void refreshDecoration();
};
