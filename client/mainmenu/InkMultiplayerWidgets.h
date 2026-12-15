/*
 * InkMultiplayerWidgets.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

class CLabel;
class CPicture;
class InkConnectInput;

/// 多人游戏四扇水墨窗（概念图 47a、47b 与同一套深墨框）共用的小件。
/// 布局在 mainmenu.json "multiplayerInk" 的 "mode"、"players"、"servers"、"room" 四节，缺哪一节哪扇窗保持原版
namespace InkMultiplayer
{
/// 某扇窗的布局；模组没给时为空节点
const JsonNode & layout(const std::string & window);

/// 布局 "texts" 里的一条，里面的 %s 依次换成 replacements
std::string text(const JsonNode & layout, const std::string & key, const std::vector<std::string> & replacements = {});
}

/// 填名字的一个座次：座次印（有名字时上色，空座发灰）+ 输入框
class InkSeat : public CIntObject
{
	const JsonNode & config;
	std::shared_ptr<CPicture> seal;
	bool sealFilled = false;

	void createSeal();

public:
	std::shared_ptr<InkConnectInput> input;

	explicit InkSeat(const JsonNode & config);

	/// 名字改了之后调用：换印的颜色、空座提示
	void refresh();
};

/// 列表里的一行：底图 + 若干段字，各段的位置、字体、颜色由布局给
class InkTextRow : public CIntObject
{
	const JsonNode & config;
	std::shared_ptr<CPicture> background;
	std::vector<std::shared_ptr<CLabel>> labels;

public:
	/// config 形如 {"w", "h", "image", <段名>: {"x", "y", "font", "color", "alignment", "maxWidth"}}；"image" 可以不给
	explicit InkTextRow(const JsonNode & config);

	/// 写一段字；colorKey 是这一段里另给的颜色项（如 "badColor"）
	void addText(const std::string & part, const std::string & text, const std::string & colorKey = "color");
};
