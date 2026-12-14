/*
 * GUIClasses.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowObject.h"
#include "../../lib/ResourceSet.h"
#include "../widgets/Images.h"
#include "../widgets/IVideoHolder.h"

class CGHeroInstance;
class CGObjectInstance;
class CGDwelling;
class IMarket;
class MetaString;

class CPlayerInterface;
class CButton;
class CControllerActionButton;
class LRClickableArea;
class CreatureCostBox;
class CCreaturePic;
class CMinorResDataBar;
class MoraleLuckBox;
class CHeroArea;
class CSlider;
class CComponentBox;
class CTextInput;
class CListBox;
class CLabelGroup;
class CGStatusBar;
class CTextBox;
class CGarrisonInt;
class CGarrisonSlot;
class CHeroArea;
class CAnimImage;
class CFilledTexture;
class IImage;
class VideoWidget;
class VideoWidgetOnce;
class GraphicalPrimitiveCanvas;
class TransparentFilledRectangle;
class CSecSkillPlace;

enum class EUserEvent;

/// Recruitment window where you can recruit creatures
class CRecruitmentWindow : public CStatusbarWindow
{
	class CCreatureCard : public CIntObject, public std::enable_shared_from_this<CCreatureCard>
	{
		CRecruitmentWindow * owner;
		std::shared_ptr<CCreaturePic> animation;
		bool selected;
		// 水墨版：阶位格底 + 头像 + 名 + 可招数，选中框
		std::vector<std::shared_ptr<CIntObject>> inkParts;
		std::shared_ptr<CPicture> inkSelection;

	public:
		const CCreature * creature;
		si32 amount;

		void select(bool on);

		CCreatureCard(CRecruitmentWindow * window, const CCreature * crea, int totalAmount);

		void clickPressed(const Point & cursorPosition) override;
		void showPopupWindow(const Point & cursorPosition) override;
		void showAll(Canvas & to) override;
	};

	std::function<void(CreatureID,int)> onRecruit; //void (int ID, int amount) <-- call to recruit creatures
	std::function<void()> onClose;

	int level;
	const CArmedInstance * dst;

	std::shared_ptr<CCreatureCard> selected;
	std::vector<std::shared_ptr<CCreatureCard>> cards;

	std::shared_ptr<CSlider> slider;
	std::shared_ptr<CButton> maxButton;
	std::shared_ptr<CButton> buyButton;
	std::shared_ptr<CButton> cancelButton;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> availableValue;
	std::shared_ptr<CLabel> toRecruitValue;
	std::shared_ptr<CLabel> availableTitle;
	std::shared_ptr<CLabel> toRecruitTitle;
	std::shared_ptr<CreatureCostBox> costPerTroopValue;
	std::shared_ptr<CreatureCostBox> totalCostValue;

	void select(std::shared_ptr<CCreatureCard> card);
	void buy();
	void sliderMoved(int to);
	static ImagePath getRecruitmentBackground(const CGDwelling * dwelling, int level);

	/// 水墨武侠版（概念图 36a）：布局 townWindows.json "recruit"."ink" 为节点时启用，各键见 GUIClasses.cpp 的 inkRecruitLayout
	bool ink = false;
	std::vector<std::shared_ptr<CIntObject>> inkParts;  ///< 随选中兵种、滑条位置重建的部分
	std::shared_ptr<CButton> inkClose;
	void updateInk();
	std::string inkTitle() const;

	void showAll(Canvas & to) override;
public:
	const CGDwelling * const dwelling;
	CRecruitmentWindow(const CGDwelling * Dwelling, int Level, const CArmedInstance * Dst, const std::function<void(CreatureID,int)> & Recruit, const std::function<void()> & onClose, int y_offset = 0);
	void availableCreaturesChanged();
	void close() override;
};

/// Split window where creatures can be split up into two single unit stacks
class CSplitWindow : public CWindowObject
{
	std::function<void(int, int)> callback;
	int leftAmount;
	int rightAmount;

	int leftMin;
	int rightMin;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CSlider> slider;
	std::shared_ptr<CCreaturePic> animLeft;
	std::shared_ptr<CCreaturePic> animRight;
	std::shared_ptr<CButton> ok;
	std::shared_ptr<CButton> cancel;
	std::shared_ptr<CTextInput> leftInput;
	std::shared_ptr<CTextInput> rightInput;

	/// 水墨武侠版（概念图 38）：布局 gameWindows.json "split"."ink" 为节点时启用
	bool ink = false;
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	std::array<std::shared_ptr<CButton>, 3> inkChips; ///< 分 1、对半、留 1
	std::shared_ptr<CButton> inkClose;
	void updateInkChips();
	void applyPreset(int preset);

	void setAmountText(std::string text, bool left);
	void setAmount(int value, bool left);
	void sliderMoved(int value);
	void apply();

public:
	/**
	 * creature - displayed creature
	 * callback(leftAmount, rightAmount) - function to call on close
	 * leftMin, rightMin - minimal amount of creatures in each stack
	 * leftAmount, rightAmount - amount of creatures in each stack
	 */
	CSplitWindow(const CCreature * creature, std::function<void(int, int)> callback, int leftMin, int rightMin, int leftAmount, int rightAmount);
};

/// Raised up level window where you can select one out of two skills
class CLevelWindow : public CWindowObject
{
	std::shared_ptr<CHeroArea> portrait;
	std::shared_ptr<CButton> ok;
	std::shared_ptr<CLabel> mainTitle;
	std::shared_ptr<CLabel> levelTitle;
	std::shared_ptr<CAnimImage> skillIcon;
	std::shared_ptr<CLabel> skillValue;

	std::shared_ptr<CComponentBox> box; //skills to select
	QuestionID questionID;
	CPlayerInterface * owner = nullptr; ///< interface that was asked; in hotseat it may not be the current one
	bool moreLevelsFollow = false; ///< window stays open for the next level instead of closing on selection

	int skillViewOffset = 0;
	std::shared_ptr<CButton> buttonLeft;
	std::shared_ptr<CButton> buttonRight;

	std::vector<SecondarySkill> skills;
	std::vector<SecondarySkill> sortedSkills;
	const CGHeroInstance * hero;

	void selectionChanged(unsigned to);
	void initLevelUpData(CPlayerInterface * askedInterface, const CGHeroInstance * heroInstance, const std::vector<SecondarySkill> & availableSkills, bool moreLevels, QuestionID question);
	void createLevelUpControls(PrimarySkill pskill);
	void createSkillBox();
	void submitSelection();
	void answer(ui32 selection);

	/// 水墨修为精进（概念图 18）：gameWindows.json "levelUp"."ink" 是对象时整屏一条墨带，立绘、四维（加的那项标 +1）、
	/// 功法卡片（点选、右键看说明，多于三门翻页）、“领悟”键；原版的技能框、头像、确定键都不建
	bool ink = false;
	int inkSelected = -1;          ///< 当前页里选中的第几张卡；-1 未选
	PrimarySkill inkSkill;         ///< 这一级加的主属性
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	std::shared_ptr<bool> inkAlive = std::make_shared<bool>(true);  ///< 延后执行的点击回调凭它判断窗口还在不在
	void buildInk();

public:
	CLevelWindow(CPlayerInterface * askedInterface, const CGHeroInstance *hero, PrimarySkill pskill, const std::vector<SecondarySkill> &skills, bool moreLevels, QuestionID question);
	~CLevelWindow() override;
	void updateLevelUpData(CPlayerInterface * askedInterface, const CGHeroInstance * heroInstance, PrimarySkill pskill, const std::vector<SecondarySkill> & availableSkills, bool moreLevels, QuestionID question);

	void close() override;

private:
	bool selectionSubmitted = false;
};

/// Town portal, castle gate window
class CObjectListWindow : public CWindowObject
{
	class CItem : public CIntObject
	{
		CObjectListWindow * owner;
		std::shared_ptr<CLabel> text;
		std::shared_ptr<CPicture> border;
		std::shared_ptr<CPicture> icon;
		/// 水墨版的行：行底、缩略图、宗门签、驻军、路程等（见 buildInk）
		std::vector<std::shared_ptr<CIntObject>> inkParts;
		ColorRGBA inkColor;
		ColorRGBA inkSelectedColor;
		void buildInk(const std::string & text, int imgIndex);
	public:
		const size_t index;
		CItem(CObjectListWindow * owner, size_t id, std::string text);

		void select(bool on);
		void clickPressed(const Point & cursorPosition) override;
		void clickDouble(const Point & cursorPosition) override;
		void showPopupWindow(const Point & cursorPosition) override;
	};

	std::function<void(int)> onSelect;//called when OK button is pressed, returns id of selected item.
	std::shared_ptr<CIntObject> titleWidget;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> descr;
	std::function<std::shared_ptr<IImage>(size_t)> imageLoader;

	std::shared_ptr<CListBox> list;
	std::shared_ptr<CControllerActionButton> ok;
	std::shared_ptr<CControllerActionButton> exit;
	bool controllerActionPromptsConfigured = false;

	std::shared_ptr<CTextInput> searchBox;
	std::shared_ptr<TransparentFilledRectangle> searchBoxRectangle;
	std::shared_ptr<CLabel> searchBoxDescription;

	std::vector< std::pair<int, std::string> > items; //all items present in list
	std::vector< std::pair<int, std::string> > itemsVisible; //visible items present in list

	/// 水墨版（gameWindows.json "objectList"."ink"，概念图 28）：有缩略图的列表（地图物件、带图的项）用 "rich"，其余用 "plain"
	bool ink = false;
	bool inkRich = false;
	std::vector<int> objectIds; ///< 按地图物件建的列表：各项的物件编号（缩略图、驻军、路程从这里取）
	std::shared_ptr<CButton> inkClose;
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	const JsonNode & inkNode() const;
	void setupInk(bool rich);
	void initInk(const std::string & _title, const std::string & _descr, bool searchBoxEnabled);
	/// 确定键上的字：全是宗门时写“前往某某”，否则“确定”
	void updateInkOk();

	void init(std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, bool searchBoxEnabled, bool blue);
	void trimTextIfTooWide(std::string & text, bool preserveCountSuffix) const; // trim item's text to fit within window's width
	void updateControllerCursorVisibility();
	void itemsSearchCallback(const std::string & text);
	void exitPressed();
public:
	size_t selected;//index of currently selected item

	std::function<void()> onExit;//optional exit callback
	std::function<void(int)> onPopup;//optional popup callback
	std::function<void(int)> onClicked;//optional if clicked on item callback

	/// Callback will be called when OK button is pressed, returns id of selected item. initState = initially selected item
	/// Image can be nullptr
	///item names will be taken from map objects
	CObjectListWindow(const std::vector<int> &_items, std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, const std::function<void(int)> & Callback, size_t initialSelection = 0, std::vector<std::shared_ptr<IImage>> images = {}, bool searchBoxEnabled = false, bool blue = false);
	CObjectListWindow(const std::vector<std::string> &_items, std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, const std::function<void(int)> & Callback, size_t initialSelection = 0, std::vector<std::shared_ptr<IImage>> images = {}, bool searchBoxEnabled = false, bool blue = false);
	CObjectListWindow(const std::vector<std::string> &_items, std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, const std::function<void(int)> & Callback, size_t initialSelection, const std::function<std::shared_ptr<IImage>(size_t)> & _imageLoader, bool searchBoxEnabled = false, bool blue = false);
	/// Creates a lazy loader that loads and caches small hero portraits (PortraitsSmall) on demand.
	static std::function<std::shared_ptr<IImage>(size_t)> makeLazyHeroPortraitLoader(std::vector<int32_t> iconIndices);
	void setControllerActionPrompts(const std::string & acceptActionText, const std::string & cancelActionText);
	void activate() override;
	void deactivate() override;

	std::shared_ptr<CIntObject> genItem(size_t index);
	void elementSelected();//call callback and close this window
	void changeSelection(size_t which);
	void keyPressed(EShortcut key) override;
};

class CTavernWindow : public CStatusbarWindow
{
	std::function<void()> onWindowClosed;

public:
	class HeroPortrait : public CIntObject
	{
	public:
		std::string hoverName;
		std::string description; // "XXX is a level Y ZZZ with N artifacts"
		const CGHeroInstance * h;

		std::function<void()> onChoose;

		void clickPressed(const Point & cursorPosition) override;
		void clickDouble(const Point & cursorPosition) override;
		void showPopupWindow(const Point & cursorPosition) override;
		void hover (bool on) override;
		HeroPortrait(int & sel, int id, int x, int y, const CGHeroInstance * H, std::function<void()> OnChoose = nullptr);
		/// 水墨版：点击区扩到整张修士卡（窗口内坐标），不画小头像（卡上另画）
		void setInkArea(const Rect & area);

	private:
		int *_sel;
		const int _id;

		std::shared_ptr<CAnimImage> portrait;
	};

	//recruitable heroes
	std::shared_ptr<HeroPortrait> h1;
	std::shared_ptr<HeroPortrait> h2; //recruitable heroes

	int selected;//0 (left) or 1 (right)
	int oldSelected;//0 (left) or 1 (right)

	std::shared_ptr<CButton> thiefGuild;
	std::shared_ptr<CButton> cancel;
	std::shared_ptr<CButton> recruit;

	const CGObjectInstance * tavernObj;

	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> cost;
	std::shared_ptr<CLabel> heroesForHire;
	std::shared_ptr<CTextBox> heroDescription;
	std::shared_ptr<VideoWidget> videoPlayer;

	std::shared_ptr<CTextBox> rumor;

	std::shared_ptr<CLabel> inviteHero;
	std::shared_ptr<CAnimImage> inviteHeroImage;
	std::shared_ptr<LRClickableArea> inviteHeroImageArea;
	std::map<HeroTypeID, CGHeroInstance*> inviteableHeroes;
	CGHeroInstance* heroToInvite;
	void addInvite();

	/// 水墨武侠版（概念图 33）：布局 townWindows.json "tavern"."ink" 为节点时启用，各键见 GUIClasses.cpp 的 inkTavernLayout
	bool ink = false;
	std::array<std::shared_ptr<CPicture>, 2> inkCardOn;
	std::array<std::shared_ptr<CPicture>, 2> inkCardOff;
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	std::shared_ptr<CButton> inkClose;
	void buildInk(const std::string & blockReason);
	void buildInkCard(int index, const CGHeroInstance * hero);
	void updateInkSelection();

	void chooseHeroToInvite(CGHeroInstance* selectedHero, const std::map<HeroTypeID, CGHeroInstance*> & inviteableHeroes, const std::function<void(CGHeroInstance*)> & onChoose);

	CTavernWindow(const CGObjectInstance * TavernObj, const std::function<void()> & onWindowClosed);

	void close() override;
	void recruitb();
	void thievesguildb();
	void show(Canvas & to) override;
};

/// Here you can buy ships
class CShipyardWindow : public CStatusbarWindow
{
	std::shared_ptr<CPicture> bgWater;
	std::shared_ptr<CShowableAnim> bgShip;

	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> costLabel;

	std::shared_ptr<CAnimImage> woodPic;
	std::shared_ptr<CAnimImage> goldPic;
	std::shared_ptr<CLabel> woodCost;
	std::shared_ptr<CLabel> goldCost;

	std::shared_ptr<CButton> build;
	std::shared_ptr<CButton> quit;

public:
	CShipyardWindow(const TResources & cost, int state, BoatId boatType, const std::function<void()> & onBuy);
};

/// Creature transformer window
class CTransformerWindow : public CStatusbarWindow, public IGarrisonHolder
{
	class CItem : public CIntObject
	{
	public:
		int id;//position of creature in hero army
		bool left;//position of the item
		int size; //size of creature stack
		CTransformerWindow * owner;
		std::shared_ptr<CAnimImage> icon;
		std::shared_ptr<CLabel> count;

		void move();
		void clickPressed(const Point & cursorPosition) override;
		void update();
		CItem(CTransformerWindow * owner, int size, int id);
	};

	const CArmedInstance * army;//object with army for transforming (hero or town)
	const CGHeroInstance * hero;//only if we have hero in town
	const IMarket * market;//market, town garrison is used if hero == nullptr

	std::shared_ptr<CLabel> titleLeft;
	std::shared_ptr<CLabel> titleRight;
	std::shared_ptr<CTextBox> helpLeft;
	std::shared_ptr<CTextBox> helpRight;

	std::vector<std::shared_ptr<CItem>> items;

	std::shared_ptr<CButton> all;
	std::shared_ptr<CButton> convert;
	std::shared_ptr<CButton> cancel;

	std::function<void()> onWindowClosed;
public:

	void makeDeal();
	void addAll();
	void close() override;
	void updateGarrisons() override;
	bool holdsGarrison(const CArmedInstance * army) override;
	CTransformerWindow(const IMarket * _market, const CGHeroInstance * _hero, const std::function<void()> & onWindowClosed);
};

class CUniversityWindow final : public CStatusbarWindow, public IMarketHolder
{
	class CItem final : public CIntObject
	{
		std::shared_ptr<CSecSkillPlace> skill;
		std::shared_ptr<CPicture> topBar;
		std::shared_ptr<CPicture> bottomBar;
		std::shared_ptr<CLabel> name;
		std::shared_ptr<CLabel> level;
	public:
		SecondarySkill ID;//id of selected skill
		CUniversityWindow * owner;

		void update();
		CItem(CUniversityWindow * _parent, int _ID, int X, int Y);
	};

	const CGHeroInstance * hero;
	const IMarket * market;

	std::vector<std::shared_ptr<CItem>> items;

	std::shared_ptr<CButton> cancel;
	std::shared_ptr<CIntObject> titlePic;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CTextBox> clerkSpeech;

	std::function<void()> onWindowClosed;

	/// 水墨版（概念图 25，gameWindows.json "university"."ink"）：一窗里选功法、看说明、学习
	bool ink = false;
	BuildingID inkBuilding;
	SecondarySkill inkSelected = SecondarySkill::NONE;
	std::shared_ptr<bool> inkAlive = std::make_shared<bool>(true);
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	void buildInk();

public:
	static ImagePath getUniversityBackground(size_t skillCount);
	static ImagePath getUniversityConfirmBackground(int costElements);
	static int getUniversityItemPosX(size_t itemIndex, size_t skillCount, int windowWidth);
	CUniversityWindow(const CGHeroInstance * _hero, BuildingID building, const IMarket * _market, const std::function<void()> & onWindowClosed);
	const CGHeroInstance * getHero() const;

	void makeDeal(SecondarySkill skill);
	void close() override;

	// IMarketHolder impl
	void updateSecondarySkills() override;
};

/// Confirmation window for University
class CUnivConfirmWindow final : public CStatusbarWindow
{
	std::shared_ptr<CTextBox> clerkSpeech;
	std::shared_ptr<CLabel> name;
	std::shared_ptr<CLabel> level;
	std::shared_ptr<CAnimImage> icon;

	CUniversityWindow * owner;
	std::shared_ptr<CButton> confirm;
	std::shared_ptr<CButton> cancel;

	std::shared_ptr<CAnimImage> costIcon;
	std::shared_ptr<CLabel> cost;

	void makeDeal(SecondarySkill skill);

public:
	CUnivConfirmWindow(CUniversityWindow * PARENT, SecondarySkill SKILL, bool available);
};

/// Garrison window where you can take creatures out of the hero to place it on the garrison
class CGarrisonWindow : public CStatusbarWindow, public IGarrisonHolder
{
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CAnimImage> banner;
	std::shared_ptr<CAnimImage> portrait;

	std::shared_ptr<CGarrisonInt> garr;
	/// 水墨版（gameWindows.json "garrison"."ink"）另画的字、图
	std::vector<std::shared_ptr<CIntObject>> inkParts;

	void buildInk(const CArmedInstance * up, const CGHeroInstance * down, bool removableUnits, const MetaString & customTitle);

public:
	std::shared_ptr<CButton> quit;
	/// 水墨版右上角的关闭键（没有时为空）：调用方要给它挂上与“确定”同样的结束回调
	std::shared_ptr<CButton> closeButton;

	CGarrisonWindow(const CArmedInstance * up, const CGHeroInstance * down, bool removableUnits, const MetaString & customTitle);

	void updateGarrisons() override;
	bool holdsGarrison(const CArmedInstance * army) override;
};

/// Hill fort is the building where you can upgrade units
class CHillFortWindow : public CStatusbarWindow, public IGarrisonHolder
{
private:

	enum class State { UNAFFORDABLE, ALREADY_UPGRADED, MAKE_UPGRADE, EMPTY, UNAVAILABLE };
	static constexpr std::size_t slotsCount = 7;
	//todo: configurable resource support
	static constexpr std::size_t resCount = 7;

	const CGObjectInstance * fort;
	const CGHeroInstance * hero;

	std::shared_ptr<CLabel> title;
	std::shared_ptr<CHeroArea> heroPic;

	std::array<std::shared_ptr<CAnimImage>, resCount> totalIcons;
	std::array<std::shared_ptr<CLabel>, resCount> totalLabels;

	std::array<std::shared_ptr<CButton>, slotsCount> upgrade;//upgrade single creature
	std::array<State, slotsCount + 1> currState;//current state of slot - to avoid calls to getState or updating buttons

	//there is a place for only 2 resources per slot
	std::array< std::array<std::shared_ptr<CAnimImage>, 2>, slotsCount> slotIcons;
	std::array< std::array<std::shared_ptr<CLabel>, 2>, slotsCount> slotLabels;

	std::shared_ptr<CButton> upgradeAll;
	std::shared_ptr<CButton> quit;

	std::shared_ptr<CGarrisonInt> garr;

	/// 水墨版（概念图 26，gameWindows.json "hillFort"."ink"）
	bool ink = false;
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	void buildInk();

	std::string getDefForSlot(SlotID slot);
	std::string getTextForSlot(SlotID slot);

	void makeDeal(SlotID slot);//-1 for upgrading all creatures
	State getState(SlotID slot);
public:
	CHillFortWindow(const CGHeroInstance * visitor, const CGObjectInstance * object);
	void updateGarrisons() override;//update buttons after garrison changes
	bool holdsGarrison(const CArmedInstance * army) override;
};

struct SThievesGuildInfo;

class CThievesGuildWindow : public CStatusbarWindow
{
	const CGObjectInstance * owner;

	std::shared_ptr<CButton> exitb;
	std::shared_ptr<CMinorResDataBar> resdatabar;

	std::vector<std::shared_ptr<CLabel>> rowHeaders;
	std::vector<std::shared_ptr<CAnimImage>> columnBackgrounds;
	std::vector<std::shared_ptr<CLabel>> columnHeaders;
	std::vector<std::shared_ptr<CAnimImage>> columnHeaderIcons;
	std::vector<std::shared_ptr<CAnimImage>> cells;

	std::vector<std::shared_ptr<CPicture>> banners;
	std::vector<std::shared_ptr<CAnimImage>> bestHeroes;
	std::vector<std::shared_ptr<CLabel>> primSkillHeaders;
	std::vector<std::shared_ptr<LRClickableArea>> primSkillHeadersArea;
	std::vector<std::shared_ptr<CLabel>> primSkillValues;
	std::vector<std::shared_ptr<CAnimImage>> bestCreatures;
	std::vector<std::shared_ptr<CLabel>> personalities;

	/// 水墨整屏版（概念图 22）：gameWindows.json "thievesGuild"."ink" 有时用
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	void buildInk(const SThievesGuildInfo & tgi);
public:
	CThievesGuildWindow(const CGObjectInstance * _owner);
};

class VideoWindow : public CWindowObject, public IVideoHolder
{
	std::shared_ptr<VideoWidgetOnce> videoPlayer;
	std::shared_ptr<CFilledTexture> backgroundAroundWindow;
	std::shared_ptr<GraphicalPrimitiveCanvas> blackBackground;
	bool showBackground;

	std::function<void(bool)> closeCb;

	void onVideoPlaybackFinished() override;
	void exit(bool skipped);
public:
	VideoWindow(const VideoPath & video, const ImagePath & rim, bool showBackground, float scaleFactor, const std::function<void(bool)> & closeCb);

	void clickPressed(const Point & cursorPosition) override;
	void keyPressed(EShortcut key) override;
	void notFocusedClick() override;
	void showAll(Canvas & to) override;
};
