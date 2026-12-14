/*
 * InkSaveWidgets.h, part of VCMI engine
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
class CMapInfo;
class JsonNode;
struct StartInfo;
VCMI_LIB_NAMESPACE_END

/// 水墨载入/保存页（概念图 12a/12b）的两件：列表里的存档卡片、右栏存档详情。布局在 lobby.json "ink"，
/// 存档的修士、时日、灵石、缩略图读存档旁注（InkSaveInfo），没有旁注的旧存档按开局设置尽量补。
namespace InkSave
{
	/// 存档里由人操控的那家的开局修士名（没有旁注时代替“执掌”）
	std::string humanHeroName(const StartInfo * startInfo);

	/// 卡片标签上的存档名：自动存档、和舆图名一样的存档为空；以舆图名开头的去掉舆图名
	std::string saveLabel(const CMapInfo & info);

	/// 缩略图：旁注里的那张，没有时用布局给的备用图
	std::shared_ptr<CIntObject> createThumbnail(const std::string & fileURI, const JsonNode & meta, const JsonNode & fallback, const Rect & target);
}

/// 列表里的一张存档卡：缩略图 + 圆头像、舆图名 + 标签（自动存档 / 存档名）、修士 · 等级 · 时日、右侧存档时间
class InkSaveRow : public CIntObject
{
	const JsonNode & layout;
	std::vector<std::shared_ptr<CIntObject>> parts;

	void addTag(const std::string & text, const JsonNode & style, int x);
public:
	InkSaveRow(const JsonNode & layout, const Point & position);

	/// info 为空时清空（列表不满一页）；meta 是这份存档的旁注
	void update(const CMapInfo * info, const JsonNode & meta, bool selected);
};

/// 右栏：大缩略图、舆图名、规模行、执掌 / 时日 / 宗门 / 灵石四行、各家头像与色条（出局的压“败”）、说明
class InkSaveDetail : public CIntObject
{
	const JsonNode & layout;
	std::vector<std::shared_ptr<CIntObject>> parts;
public:
	InkSaveDetail(const JsonNode & layout);

	/// info 为空时清空；startInfo 是这份存档的开局设置（保存页的“当前这局”用游戏里的），note 是底部说明
	void show(const CMapInfo * info, const JsonNode & meta, const StartInfo * startInfo, const std::string & note);
};
