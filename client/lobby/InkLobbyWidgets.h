/*
 * InkLobbyWidgets.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../../lib/filesystem/ResourcePath.h"

VCMI_LIB_NAMESPACE_BEGIN
class CHero;
class CMap;
class CMapInfo;
class JsonNode;
struct StartInfo;
enum class EMapFormat : uint8_t;
VCMI_LIB_NAMESPACE_END

class Canvas;
class CLabel;
class CPicture;
class CTextBox;
class CToggleGroup;
class ElementInfo;
class IImage;

/// 水墨开局大厅（概念图 10a～10e，lobby.json "inkNew"）的零件：场景列表行、右栏场景信息、舆图预览
namespace InkLobby
{
	/// vcmi.inkLobby.<key> 的译文
	std::string text(const std::string & key);
	/// 同上，依次代入 %s
	std::string format(const std::string & key, const std::vector<std::string> & values);
	/// 舆图大小的叫法：小、中、大、特大、巨、宏、瀚，其余为“自定”
	std::string mapSizeName(int width, int height);
	/// 舆图出自哪一版：原版、末刃、死影……
	std::string formatName(EMapFormat format);

	/// 右栏标题：场景名；生成的随机舆图写“随机舆图”
	std::string scenarioName(const CMapInfo & info);
	/// “叙话”页顶上那行：大小、人数、本局难度（存档写存档名）
	std::string chatSpec(const CMapInfo & info, int difficulty);
	/// 存档叫什么：自动存档写“自动存档”加时日，其余是存档名
	std::string saveTitle(const CMapInfo & info);

	/// 按 node 贴一张图：{"x","y","image"}，variant 给了且布局里有时用那张（如特殊胜负条件的金印）
	std::shared_ptr<CPicture> picture(const JsonNode & node, const std::string & variant = "");
	/// 按布局的地形、各家颜色画一层舆图，一格一点；colors 见 lobby.json "inkNew"."detail"."preview"
	void drawMapLayer(Canvas & to, const CMap & map, int level, const JsonNode & colors);
	/// 圆头像：垫底圆（node "under"）+ 圆脸（node "faceDir"，没有圆图时把大头像裁圆），直径 node "size"
	void addFace(std::vector<std::shared_ptr<CIntObject>> & parts, const JsonNode & node, const CHero * hero, const Point & at);
}

/// 场景列表的一行：人数、大小、名字（带签）、版本、胜败印、日期；文件夹行只有图标、名字、场景数。
/// 行本身不单独重画，由列表整页重画
class InkScenarioRow : public CIntObject
{
	const JsonNode & layout;
	std::vector<std::shared_ptr<CIntObject>> parts;

	std::shared_ptr<CLabel> addLabel(const JsonNode & node, const std::string & text, bool selected);
	void addTag(const std::string & text, const JsonNode & style, int x);
public:
	InkScenarioRow(const JsonNode & layout, const Point & position);

	/// info 为空时清空（列表不满一页）；odd 隔行垫底；folderCount 是文件夹里的场景数
	void update(const ElementInfo * info, bool odd, bool selected, size_t folderCount);
};

/// 舆图预览：按真实地形画的小图。读图要一会儿，选中后停一下再读（按住方向键翻列表时不卡），读过的留着
class InkMapPreview : public CIntObject
{
	const JsonNode & layout;
	using Layers = std::vector<std::shared_ptr<Canvas>>;
	std::map<std::string, Layers> cache;
	std::string fileURI;
	const Layers * layers = nullptr;
	std::shared_ptr<IImage> veil;
	/// 本机没有这张舆图（东家自己的图）时画的那张
	std::shared_ptr<IImage> unknown;
	uint32_t waited = 0;

	Layers loadLayers(const std::string & mapURI) const;
public:
	explicit InkMapPreview(const JsonNode & layout);

	/// 换一张舆图；空串为不画
	void setMap(const std::string & mapURI);

	void tick(uint32_t msPassed) override;
	void showAll(Canvas & to) override;
};

/// 右栏：预览、场景名、规格、说明、胜败条件、各家归属、难度
class InkScenarioDetail : public CIntObject
{
	const JsonNode & layout;
	std::shared_ptr<CPicture> page;
	std::shared_ptr<InkMapPreview> mapPreview;
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::shared_ptr<CTextBox> description;

	void addText(const JsonNode & node, const std::string & text);
	void setDescription(const std::string & text);
	void addPreview(const CMapInfo & info);
	std::string specOf(const CMapInfo & info) const;
	void addConditions(const std::string & victory, bool specialVictory, const std::string & defeat, bool specialDefeat);
	void addFlags(const StartInfo & startInfo);
	/// 难度键与下面那行小字；续局、作客时改不了，另写原因
	void addDifficulty(int difficulty, const std::string & note);
	void clear();
public:
	std::shared_ptr<CToggleGroup> difficulty;
	/// 右键各家归属：看分队
	std::function<void()> onFlagsPopup;

	explicit InkScenarioDetail(const JsonNode & layout);

	/// info 为空时写“未选场景”
	void showScenario(const CMapInfo * info, const StartInfo * startInfo, int difficultyLevel);
	/// 纯战斗：field 是战场名，fieldImage 是战场图（空时用布局给的备用图）
	void showBattle(const std::string & field, const ImagePath & fieldImage, int difficultyLevel);
};
