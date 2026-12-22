/*
 * InkLobbyChat.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../../lib/constants/EntityIdentifiers.h"

VCMI_LIB_NAMESPACE_BEGIN
class CMapInfo;
class JsonNode;
VCMI_LIB_NAMESPACE_END

class CButton;
class CPicture;
class CTextBox;
class InkConnectInput;

/// 水墨联网大厅右栏的“叙话”页（lobby.json "inkNew"."network"）：选了哪张舆图、谁在座、聊天、抛铜钱与抽宗门。
/// 和“场景”页（InkScenarioDetail）占同一块地方，由 InfoCard 来回换
class InkLobbyChat : public CIntObject
{
	const JsonNode & layout;
	std::shared_ptr<CPicture> page;
	/// 场景名、规格、在座名单：大厅状态一变就重排
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::shared_ptr<CTextBox> log;
	std::shared_ptr<InkConnectInput> input;
	std::shared_ptr<CButton> buttonSend;
	std::vector<std::shared_ptr<CButton>> tools;
	/// 每条一行，已上好颜色
	std::deque<std::string> messages;
	/// 抽签时不放进去的宗门
	std::set<FactionID> bannedTowns;
	/// 正用着 "logs" 里的第几份尺寸（人多时名单占得多，聊天就矮）
	size_t logSize = 0;

	std::shared_ptr<CButton> addButton(const JsonNode & node, const std::string & key, const std::function<void()> & callback, EShortcut shortcut);
	void addTools();
	void addSeats(int humanSlots);
	/// 重排聊天记录；keepPosition 为 false 时翻到最后一条
	void showLog(bool keepPosition);
	void send();
	void draw(uint8_t action) const;
	void openPool();
public:
	explicit InkLobbyChat(const JsonNode & layout);

	/// title、spec 是眼下选的舆图或纯战斗；humanSlots 是这张图能坐几位真人
	void update(const std::string & title, const std::string & spec, int humanSlots);
	void addMessage(const std::string & sender, const std::string & text, const std::string & time);

	/// 光标放进输入框；收起这一页时要拿走，不然打字会落到看不见的框里
	void focusInput();
	void leaveInput();

	void keyPressed(EShortcut key) override;
	bool captureThisKey(EShortcut key) override;
};
