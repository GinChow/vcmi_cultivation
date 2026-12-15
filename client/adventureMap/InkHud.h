/*
 * InkHud.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "../widgets/WidgetLayout.h"
#include "../../lib/json/JsonNode.h"

VCMI_LIB_NAMESPACE_BEGIN
class CArmedInstance;
class CGHeroInstance;
class CGTownInstance;
class CStackInstance;
class CCreature;
class CArtifact;
class CHero;
VCMI_LIB_NAMESPACE_END

class IImage;
class CLabel;
class CPicture;

/// 水墨武侠大地图（概念图 01）的浮件：左上修士卡、底部麾下栏、左侧行旅栏。
/// 只读展示“当前选中的英雄或城镇”和本方的进行中事项；数据变了由 AdventureMapInterface 调 refresh() 重建子控件。
/// 布局都写在大地图布局 JSON（config/widgets/adventureMap.json）各控件的节点里，坐标相对控件左上角。
class IInkHudWidget
{
public:
	virtual ~IInkHudWidget() = default;
	/// 按当前选中对象与游戏状态重建
	virtual void refresh() = 0;
};

namespace InkHud
{
/// 一张贴图：{"image", "x", "y"}；image 为空时不画
struct Sprite
{
	ImagePath image;
	Point position;

	static Sprite read(const JsonNode & node);
	/// 建一张图片控件（image 为空时返回空指针），位置 = position + offset
	std::shared_ptr<CPicture> create(const Point & offset = Point()) const;
};

/// 英雄的圆形头像：目录 dir 下、以英雄大头像路径命名（'/' 换成 '_'、去扩展名）的图；
/// 模组没给这张图（如原版英雄）时返回空，调用方改用 PortraitsLarge 裁方
std::shared_ptr<IImage> loadRoundFace(const std::string & dir, const CGHeroInstance * hero);
/// 同上，按修士类型取（大厅里还没有修士实例，如存档列表的头像）
std::shared_ptr<IImage> loadRoundFace(const std::string & dir, const CHero * type);
/// 城镇的圆形徽图：目录 dir 下 "town_<阵营名>"（阵营名去掉模组前缀）；没有时返回空
std::shared_ptr<IImage> loadRoundTown(const std::string & dir, const CGTownInstance * town);
/// 英雄“境界几层”（修仙规则开着时，如“筑基二层”），否则“第 N 级”
std::string heroRealmText(const CGHeroInstance * hero);
/// 英雄流派名（修仙规则开着时），否则职业名
std::string heroSchoolText(const CGHeroInstance * hero);
/// 兵种阶位 1～5（炼气～化神）：修仙兵种按境界，妖兽与原版兵种按等级折算；0 表示没有兵
int stackTier(const CStackInstance * stack);
/// 兵种阶位 1～5（同上，按兵种算）；空指针为 0
int creatureTier(const CCreature * creature);
/// 法器品级的布局键：treasure / minor / major / relic / special（水墨窗口按它给法器名上色）
std::string artifactClassKey(const CArtifact * artifact);
/// 建筑名去掉末尾的“汉字数字 + 阶/级/层”（“迎客峰一级”→“迎客峰”），用于列表、题签、窗口标题；没有这类后缀时原样返回
std::string buildingShortName(const std::string & name);
}

/// 一张按目标框“铺满后裁掉多余”画的图（头像取上半身）：先按宽高比放大到盖住目标框，再水平居中、从顶上裁
/// 把图放大到盖满目标框再裁（水平居中、竖直从顶上，头像露脸）。round 时只画框内切的圆（椭圆）：
/// 引擎画不了遮罩，按逻辑像素一行一段地画，圆边有 1 像素的台阶，用时外面要压一圈环盖住
class CCoverImage : public CIntObject
{
	std::shared_ptr<IImage> image;
	Rect source;
	bool round = false;
public:
	/// anchorY：竖直方向多出来的部分从哪儿裁，0 留顶上、1 留底下
	CCoverImage(std::shared_ptr<IImage> image, const Rect & target, bool round = false, double anchorY = 0.0);
	void showAll(Canvas & to) override;
};

/// 左上修士卡：圆头像 + 等级章 + 名字 + 流派签 + 境界与麾下人数 + 行动、灵力两条；选中城镇时换成城镇名、阵营、大殿阶
class CInkHeroCard : public CIntObject, public IInkHudWidget
{
	JsonNode config;
	const CGHeroInstance * hero = nullptr;
	const CGTownInstance * town = nullptr;
	Rect portraitArea; ///< 点这里打开英雄窗口 / 城镇窗口（屏幕坐标）
	std::vector<std::shared_ptr<CIntObject>> parts;

	void buildPortrait(const std::shared_ptr<IImage> & round, const std::function<std::shared_ptr<IImage>()> & fallback);
	/// 一条进度：背景图 + 按比例裁的填充图 + 右侧数值
	void buildBar(const JsonNode & node, double ratio, const std::string & value);
	void buildHero();
	void buildTown();

public:
	CInkHeroCard(const Rect & area, const JsonNode & config);
	void refresh() override;

	bool receiveEvent(const Point & position, int eventType) const override;
	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;
	void hover(bool on) override;
};

/// 底部麾下栏：当前英雄（或城镇驻军）的七个兵位，格框按阶位换色，右下角写人数。
/// 布局：slots{x,y,size,step}、frames[阶 0～5]（格底）、face{inset}、shades[阶]（盖在头像上的渐隐罩，缺省用 shade）、
/// decor（整栏装饰）、count{x,y,font,color}（相对格右下角）
class CInkArmyBar : public CIntObject, public IInkHudWidget
{
	JsonNode config;
	const CArmedInstance * army = nullptr;
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::vector<Rect> slotAreas; ///< 七个兵位的屏幕区域

	int slotAt(const Point & position) const;
public:
	CInkArmyBar(const Rect & area, const JsonNode & config);
	void refresh() override;

	bool receiveEvent(const Point & position, int eventType) const override;
	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;
	void hover(bool on) override;
	void mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance) override;
};

/// 左侧行旅栏：主线（地图胜利条件）、宗门（修炼院培养、藏经阁参悟）、支线（任务日志）各一行；可收起
/// 察看世界右栏的数目（概念图 23）：图例各类看得见几处、各灵材矿脉“我方 / 已见”。
/// 布局 config["counts"]：[{"what": "town|hero|artifact|teleport|gate|mine", "resource": 资源号（矿脉用）, "x", "y"}]，
/// 字体字色取 config 的 font / color / zeroColor；开察看世界时 refresh() 重数。
class CInkWorldViewStats : public CIntObject, public IInkHudWidget
{
	JsonNode config;
	std::vector<std::shared_ptr<CIntObject>> parts;
public:
	CInkWorldViewStats(const Rect & area, const JsonNode & config);
	void refresh() override;
};

class CInkQuestTracker : public CIntObject, public IInkHudWidget
{
	struct Entry
	{
		std::string kind;  ///< main / sect / intel / side：取 config["kinds"] 里的签图、图标、签字色
		std::string text;
		std::string right; ///< 右侧进度（0/1、余 2 日、45%）
		std::function<void()> onClick;
		std::string hover;
	};

	JsonNode config;
	std::vector<Entry> entries;
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::vector<Rect> rowAreas;
	Rect titleArea;
	Rect toggleArea;
	static bool collapsed; ///< 收起状态在本局里保持（换英雄、换回合不变）

	void collectEntries();
	int rowAt(const Point & position) const;
public:
	CInkQuestTracker(const Rect & area, const JsonNode & config);
	void refresh() override;

	bool receiveEvent(const Point & position, int eventType) const override;
	void clickPressed(const Point & cursorPosition) override;
	void hover(bool on) override;
	void mouseMoved(const Point & cursorPosition, const Point & lastUpdateDistance) override;
};
