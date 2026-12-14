/*
 * CInkKeyBindingsWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../CWindowObject.h"
#include "../../../lib/json/JsonNode.h"

class CTextInput;

/// 水墨快捷键整屏（概念图 30）：按场景分组的两栏键帽表，每项一主一备，点键帽就地改键。
/// 布局读 gameWindows.json "keyBindings"."ink"；没有这节时 open() 返回 false，由调用方开原版 KeyBindingsWindow。
class CInkKeyBindingsWindow final : public CWindowObject
{
public:
	/// 开水墨快捷键窗；布局缺失时返回 false
	static bool open();
	CInkKeyBindingsWindow();
	~CInkKeyBindingsWindow();

private:
	/// 一组键：组名（翻译键）+ 键位 id
	struct Group
	{
		std::string title;
		std::vector<std::string> ids;
	};
	/// 一个场景：页签上的名字 + 分组
	struct Scene
	{
		std::string key;
		std::vector<Group> groups;
	};
	/// 表里摆好的一项：标题或一行键
	struct Placed
	{
		int page = 0;
		int column = 0;
		int y = 0;
		std::string title; ///< 标题行写字；键行为空
		std::string id;    ///< 键行的键位 id
		int scene = 0;     ///< 键行所属场景（判同键用）
	};

	std::vector<Scene> scenes;
	JsonNode defaults; ///< 出厂键位（keyboard 一节），判“新改出的同键”与恢复默认用
	int scene = 0;
	int page = 0;
	std::string search;
	std::string editId; ///< 正在改的键位，空为没在改
	int editSlot = -1;  ///< 0 主键、1 备用键

	std::shared_ptr<bool> alive;
	std::shared_ptr<CTextInput> searchInput;
	std::shared_ptr<CIntObject> searchHint;
	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;

	std::function<void()> guarded(std::function<void()> action);
	void loadScenes();
	void build();
	void buildScenes();
	void buildList();
	void buildRow(const Placed & row, const Point & at, const std::map<std::string, std::string> & clashes);
	void buildKeyCap(const std::string & id, int slot, const std::vector<std::string> & keys, const Point & at, bool clash);
	std::vector<Placed> layoutRows(int & pages) const;

	std::string displayName(const std::string & id) const;
	std::string displayKey(const std::string & key) const;
	static std::vector<std::string> keysOf(const JsonNode & node);
	std::vector<std::string> currentKeys(const std::string & id) const;
	std::map<std::string, std::string> findClashes(const std::vector<Placed> & rows) const;

	void startEdit(const std::string & id, int slot);
	void finishEdit(const std::string & keyName);
	void writeKeys(const std::string & id, const std::vector<std::string> & keys);
	void resetScene();
	void openSettingsTab(int index);
};
