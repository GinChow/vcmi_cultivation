/*
 * InkSaveInfo.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/json/JsonNode.h"

VCMI_LIB_NAMESPACE_BEGIN
class CMapInfo;
struct StartInfo;
VCMI_LIB_NAMESPACE_END

/// 存档旁注（水墨载入/保存页用）：大厅里读存档只拿得到地图头和开局设置，修士等级、时日、灵石都要进局才知道，
/// 所以存档时客户端在存档旁边另写一份 <名>.ink.json，并截一张大地图缩略图 <名>.ink<时间戳>.png（文件名带时间戳，
/// 覆盖存档后图片缓存不会拿到旧图）。旁注只是显示用的附件，删掉不影响读档。
/// 旁注字段：hero {type, name, level, school, realm}、town（首座宗门名）、date {day, month, week, dayOfWeek}、
/// towns、heroes、heroesMax、gold、lost（已出局的玩家色下标）、thumb（缩略图文件名）。
namespace InkSaveInfo
{
	constexpr int THUMB_WIDTH = 480;
	constexpr int THUMB_HEIGHT = 270;

	/// 本地玩家这一局此刻的情形（大地图里调用）
	JsonNode describeCurrentGame();

	/// 截一张大地图缩略图存在存档目录根下当临时图，返回资源名（"Saves/_inklive…"，截不到时为空）。
	/// 保存页打开时调用：截完要在列表刷新存档目录之前，虚拟文件系统才找得到它
	std::string captureLiveThumbnail();

	/// 删掉临时缩略图（保存页关掉、没存档时）
	void discardLiveThumbnail(const std::string & live);

	/// 存档请求发出后写旁注。savePath 是发给服务器的存档路径（"Saves/<目录>/<名>"，不带扩展名）；
	/// liveThumbnail 非空时把这张临时图挪成缩略图，否则当场截一张；meta 为空时取 describeCurrentGame()
	void write(const std::string & savePath, const std::string & liveThumbnail = "", JsonNode meta = JsonNode());

	/// 读列表里一份存档（CMapInfo::fileURI）的旁注，没有时为空节点
	JsonNode read(const std::string & fileURI);

	/// 旁注里缩略图的资源路径（没有时为空路径）
	ImagePath thumbnail(const std::string & fileURI, const JsonNode & meta);

	/// 删档前先删旁注和缩略图（服务器删档后目录空了才会连目录一起删）
	void remove(const std::string & fileURI);

	/// 清掉存档已经不在的旁注、缩略图和残留的临时图（自动存档轮换会删旧档）
	void pruneOrphans();

	/// 存档文件名是否自动存档
	bool isAutosave(const std::string & fileURI);

	/// 存档文件名（不含目录）
	std::string fileStem(const std::string & fileURI);

	/// “第 3 月 2 周 4 日”：旁注里有时日就用，自动存档没有旁注时从文件名（Autosave-月周日）推
	std::string dateText(const std::string & fileURI, const JsonNode & meta);

	/// 列表右侧的存档时间：今天 21:48 / 昨天 08:10 / 12-11 23:40
	std::string writeTimeText(std::time_t when);
}
