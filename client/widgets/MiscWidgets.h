/*
 * MiscWidgets.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "CGarrisonInt.h"
#include "WidgetLayout.h"
#include "../../lib/networkPacks/Component.h"

class CGGarrison;
class CGCreature;
struct InfoAboutArmy;
struct InfoAboutHero;
struct InfoAboutTown;
class CArmedInstance;
class CGTownInstance;
class CGHeroInstance;
class AFactionMember;

class CLabel;
class CTextBox;
class CGarrisonInt;
class CCreatureAnim;
class CComponent;
class CAnimImage;
class LRClickableArea;
class TransparentFilledRectangle;

/// Shows a text by moving the mouse cursor over the object
class CHoverableArea: public virtual CIntObject
{
public:
	std::string hoverText;

	void hover (bool on) override;

	CHoverableArea();
	virtual ~CHoverableArea();
};

/// Can interact on left and right mouse clicks, plus it shows a text when by hovering over it
class LRClickableAreaWText: public CHoverableArea
{
public:
	std::string text;

	LRClickableAreaWText();
	LRClickableAreaWText(const Rect & Pos, const std::string & HoverText = "", const std::string & ClickText = "");
	virtual ~LRClickableAreaWText();
	void init();

	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;
};

/// 英雄/城镇简介（大地图信息栏、右键弹窗）的布局。
/// 各 original() 是原版写死的坐标，read() 只覆盖布局 JSON 里写了的项，所以不给布局时与原版逐像素一致。
/// 坐标都相对简介控件左上角。

/// 兵格部分：名字 + 七个兵格 + 兵数字幕。JSON：
/// "name": {文字样式}, "army": {"slots": [{"x","y"} ×7], "count": {文字样式，x/y 是相对兵格左上角的偏移}}
struct ArmyTooltipLayout
{
	WidgetLayout::TextStyle name;     ///< 原版 (66,3) small 白 左上对齐
	std::vector<Point> slots;         ///< 原版 (36,73)(72,73)(108,73)(18,122)(54,122)(90,122)(126,122)，CPRSMALL 小兵像
	WidgetLayout::TextStyle count;    ///< 原版相对兵格 (17,39) tiny 白 居中

	static const ArmyTooltipLayout & original();
	static ArmyTooltipLayout read(const JsonNode & node, const ArmyTooltipLayout & fallback);
};

/// 勾了“信息栏拖兵”（gameTweaks.infoBarCreatureManagement）时的驻军格 CGarrisonInt。JSON：
/// "garrison": {"x", "y", "layout": "oneRow"|"twoRows"|"reversedTwoRows", "interval", "count": {文字样式},
///              "secondRow": {"x","y"}（twoRows 第二行第一格相对第一行第一格，不写时按原版）}
struct GarrisonLayout
{
	Point position;                                   ///< 原版 (0,73)
	CGarrisonInt::ESlotsLayout layout;                ///< 原版 reversedTwoRows（上 3 下 4）
	int interval = 4;                                 ///< 格距，原版 4（小图标 32 宽，格心距 36）
	std::optional<WidgetLayout::TextStyle> count;     ///< 不写时 CGarrisonInt 按原版画兵数
	std::optional<Point> secondRow;                   ///< twoRows 第二行起点，不写时按原版

	static GarrisonLayout original();
	static GarrisonLayout read(const JsonNode & node, const GarrisonLayout & fallback);
};

/// 英雄简介。JSON（各键都可省）：
/// "portrait", "name", "primarySkills": {"positions": [{"x","y"} ×4], 字体/颜色/对齐/maxWidth},
/// "mana", "morale", "luck", "army", "garrison"
struct HeroTooltipLayout
{
	ArmyTooltipLayout army;                      ///< 名字 + 兵格（拖兵版只用其中的名字）
	Point portrait;                              ///< PortraitsLarge 头像，原版 (3,2)
	std::vector<Point> primarySkills;            ///< 四个主属性数字，原版 (77,60)(104,60)(132,60)(160,60)，拖兵版 y=59
	WidgetLayout::TextStyle primarySkillText;    ///< 主属性数字共用样式（position 不用），原版 small 白 居中 maxWidth 25
	WidgetLayout::TextStyle mana;                ///< 灵力，原版 (158,100) tiny 白 居中 maxWidth 30，拖兵版 y=99
	Point morale;                                ///< IMRL22，原版 (5,74)
	Point luck;                                  ///< ILCK22，原版 (5,91)
	GarrisonLayout garrison;                     ///< 拖兵版驻军格

	/// interactive = 拖兵版（CInteractableHeroTooltip）的原版坐标，与普通版差 1 像素
	static const HeroTooltipLayout & original(bool interactive = false);
	static HeroTooltipLayout read(const JsonNode & node, const HeroTooltipLayout & fallback);
};

/// 城镇简介。JSON（各键都可省）：
/// "townImage", "name", "fort", "hall", "income", "garrisonedHero", "siloResource", "siloResourcePair": [{..},{..}],
/// "marketArea": {"x","y","w","h"}, "army", "garrison"
struct TownTooltipLayout
{
	ArmyTooltipLayout army;                      ///< 名字 + 兵格（拖兵版只用其中的名字）
	Point townImage;                             ///< itpt 城镇图（本回合是否已建由图帧区分），原版 (3,2)；拖兵版百科点击区跟着它
	Point fort;                                  ///< ITMCLS 要塞/城堡图标，原版 (105,31)；拖兵版快捷招兵点击区跟着它
	Point hall;                                  ///< ITMTLS 大厅图标，原版 (67,31)；拖兵版快捷大厅点击区跟着它
	WidgetLayout::TextStyle income;              ///< 每日金币收入，原版 (157,58) tiny 白 居中
	Point garrisonedHero;                        ///< TOWNQKGH 驻城英雄标记，原版 (149,76)
	Point siloResource;                          ///< 资源仓（单种资源）SMALRES，原版 (7,81)
	std::array<Point, 2> siloResourcePair;       ///< 资源仓（木+石），原版 (7,75)(7,88)
	Rect marketArea;                             ///< 拖兵版快捷坊市点击区，原版 (143,31,30,34)
	GarrisonLayout garrison;                     ///< 拖兵版驻军格

	static const TownTooltipLayout & original(bool interactive = false);
	static TownTooltipLayout read(const JsonNode & node, const TownTooltipLayout & fallback);
};

/// base class for hero/town tooltips
class CArmyTooltip : public CIntObject
{
	std::shared_ptr<CLabel> title;
	std::vector<std::shared_ptr<CAnimImage>> icons;
	std::vector<std::shared_ptr<CLabel>> subtitles;
	void init(const InfoAboutArmy & army, const ArmyTooltipLayout & layout);
public:
	CArmyTooltip(Point pos, const InfoAboutArmy & army, const ArmyTooltipLayout & layout = ArmyTooltipLayout::original());
	CArmyTooltip(Point pos, const CArmedInstance * army, const ArmyTooltipLayout & layout = ArmyTooltipLayout::original());
};

/// base class garrison tooltips
class CGarrisonTooltip : public CIntObject
{
	std::shared_ptr<CLabel> title;
	std::vector<std::shared_ptr<CAnimImage>> icons;
	std::vector<std::shared_ptr<CLabel>> subtitles;
	void init(const InfoAboutArmy& army);
public:
	CGarrisonTooltip(Point pos, const InfoAboutArmy& army);
};

/// Class for hero tooltip. Does not have any background!
/// background for infoBox: ADSTATHR
/// background for tooltip: HEROQVBK
class CHeroTooltip : public CArmyTooltip
{
	std::shared_ptr<CAnimImage> portrait;
	std::vector<std::shared_ptr<CLabel>> labels;
	std::shared_ptr<CAnimImage> morale;
	std::shared_ptr<CAnimImage> luck;

	void init(const InfoAboutHero & hero, const HeroTooltipLayout & layout);
public:
	CHeroTooltip(Point pos, const InfoAboutHero & hero, const HeroTooltipLayout & layout = HeroTooltipLayout::original());
	CHeroTooltip(Point pos, const CGHeroInstance * hero, const HeroTooltipLayout & layout = HeroTooltipLayout::original());
};

/// Class for HD mod-like interactable infobox tooltip. Does not have any background!
class CInteractableHeroTooltip : public CIntObject
{
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CAnimImage> portrait;
	std::vector<std::shared_ptr<CLabel>> labels;
	std::shared_ptr<CAnimImage> morale;
	std::shared_ptr<CAnimImage> luck;
	std::shared_ptr<CGarrisonInt> garrison;

	void init(const InfoAboutHero & hero, const HeroTooltipLayout & layout);
public:
	CInteractableHeroTooltip(Point pos, const CGHeroInstance * hero, const HeroTooltipLayout & layout = HeroTooltipLayout::original(true));
};

/// Class for town tooltip. Does not have any background!
/// background for infoBox: ADSTATCS
/// background for tooltip: TOWNQVBK
class CTownTooltip : public CArmyTooltip
{
	std::shared_ptr<CAnimImage> fort;
	std::shared_ptr<CAnimImage> hall;
	std::shared_ptr<CAnimImage> build;
	std::shared_ptr<CLabel> income;
	std::shared_ptr<CPicture> garrisonedHero;
	std::shared_ptr<CAnimImage> res1;
	std::shared_ptr<CAnimImage> res2;

	void init(const InfoAboutTown & town, const TownTooltipLayout & layout);
public:
	CTownTooltip(Point pos, const InfoAboutTown & town, const TownTooltipLayout & layout = TownTooltipLayout::original());
	CTownTooltip(Point pos, const CGTownInstance * town, const TownTooltipLayout & layout = TownTooltipLayout::original());
};

/// Class for HD mod-like interactable infobox tooltip. Does not have any background!
class CInteractableTownTooltip : public CIntObject
{
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CAnimImage> fort;
	std::shared_ptr<CAnimImage> hall;
	std::shared_ptr<CAnimImage> build;
	std::shared_ptr<CLabel> income;
	std::shared_ptr<CPicture> garrisonedHero;
	std::shared_ptr<CAnimImage> res1;
	std::shared_ptr<CAnimImage> res2;
	std::shared_ptr<CGarrisonInt> garrison;
	
	std::shared_ptr<LRClickableArea> fastWiki;
	std::shared_ptr<LRClickableArea> fastMarket;
	std::shared_ptr<LRClickableArea> fastTownHall;
	std::shared_ptr<LRClickableArea> fastArmyPurchase;

	void init(const CGTownInstance * town, const TownTooltipLayout & layout);
public:
	CInteractableTownTooltip(Point pos, const CGTownInstance * town, const TownTooltipLayout & layout = TownTooltipLayout::original(true));
};

/// draws picture with creature on background, use Animated=true to get animation
class CCreaturePic : public CIntObject
{
private:
	std::shared_ptr<CPicture> bg;
	std::shared_ptr<CCreatureAnim> anim; //displayed animation
	std::shared_ptr<CLabel> amount;

	void show(Canvas & to) override;
public:
	CCreaturePic(int x, int y, const CCreature * cre, bool Big=true, bool Animated=true);
	void setAmount(int newAmount);
};

class CreatureTooltip : public CIntObject
{
	std::shared_ptr<CAnimImage> creatureImage;
	std::shared_ptr<CTextBox> tooltipTextbox;
	/// 头像垫板（见 setPlate），没设时为空
	std::optional<ColorRGBA> plateFill;
	ColorRGBA plateBorder;
	int platePad = 0;

	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
public:
	CreatureTooltip(Point pos, const CGCreature * creature);
	/// 头像四边外扩 pad 像素垫一块 fill 色、描一道 border 色
	void setPlate(const ColorRGBA & fill, const ColorRGBA & border, int pad);
	/// 正文底边的屏幕坐标；正文长到要滚动条时没有（框不能再收矮）
	std::optional<int> textBottom() const;
	/// 野怪右键框换成卷轴样式时用：正文换成卷轴的字色（原版写死白字，宣纸底上看不清）
	void setTextColor(const ColorRGBA & color, const ColorRGBA & highlight);
};

/// Resource bar like that at the bottom of the adventure map screen
class CMinorResDataBar : public CIntObject
{
	std::shared_ptr<CPicture> background;

	std::string buildDateString();
public:
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
	CMinorResDataBar();
	~CMinorResDataBar();
};

/// Performs an action by left-clicking on it. Opens hero window by default
class CHeroArea: public CIntObject
{
public:
	using ClickFunctor = std::function<void()>;

	CHeroArea(int x, int y, const CGHeroInstance * hero);
	/// 不画方头像、可点区改成 size 大小（上面另画圆头像时用）
	void hidePortrait(const Point & size);
	void addClickCallback(ClickFunctor callback);
	void addRClickCallback(ClickFunctor callback);
	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;
	void hover(bool on) override;
private:
	const CGHeroInstance * hero;
	std::shared_ptr<CAnimImage> portrait;
	ClickFunctor clickFunctor;
	ClickFunctor clickRFunctor;
	ClickFunctor showPopupHandler;
};

/// Can interact on left and right mouse clicks
class LRClickableAreaWTextComp: public LRClickableAreaWText
{
public:
	Component component;

	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;

	LRClickableAreaWTextComp(const Rect &Pos = Rect(0,0,0,0), ComponentType baseType = ComponentType::NONE);
	std::shared_ptr<CComponent> createComponent() const;
};

/// Opens town screen by left-clicking on it
class LRClickableAreaOpenTown: public LRClickableAreaWTextComp
{
public:
	const CGTownInstance * town;
	void clickPressed(const Point & cursorPosition) override;
	LRClickableAreaOpenTown(const Rect & Pos, const CGTownInstance * Town);
};

/// Can do action on click
class LRClickableArea: public CIntObject
{
	std::function<void()> onClick;
	std::function<void()> onPopup;
public:
	void clickPressed(const Point & cursorPosition) override;
	void showPopupWindow(const Point & cursorPosition) override;
	LRClickableArea(const Rect & Pos, std::function<void()> onClick = nullptr, std::function<void()> onPopup = nullptr);
};

class MoraleLuckBox : public LRClickableAreaWTextComp
{
	std::shared_ptr<CAnimImage> image;
	std::shared_ptr<CLabel> label;
public:
	bool morale; //true if morale, false if luck
	bool small;
	/// 换掉原版 IMRL / ILCK 图（7 帧，按 -3～+3 取帧），贴框左上角、不写数字；空时照原版（居中 + 数字）
	AnimationPath customImage;

	void set(const AFactionMember *node);

	MoraleLuckBox(bool Morale, const Rect &r, bool Small=false);
};

class SelectableSlot : public LRClickableAreaWTextComp
{
	std::shared_ptr<TransparentFilledRectangle> selection;
	bool selected;
	ColorRGBA selectionColor = ColorRGBA(229, 215, 123, 255); // 原版 Colors::YELLOW
	int selectionWidth = 1;

public:
	SelectableSlot(Rect area, Point oversize, const int width);
	SelectableSlot(Rect area, Point oversize);
	SelectableSlot(Rect area, const int width = 1);
	void selectSlot(bool on);
	bool isSelected() const;
	void setSelectionWidth(int width);
	/// 选中框颜色（原版黄色；宣纸底换皮时由布局给）
	void setSelectionColor(const ColorRGBA & color);
	void moveSelectionForeground();
};
