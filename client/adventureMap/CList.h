/*
 * CList.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../widgets/Scrollable.h"
#include "../../lib/FunctionList.h"
#include "../../lib/filesystem/ResourcePath.h"

#include "InkHud.h"

class CGHeroInstance;
class CGTownInstance;

class CListBox;
class CButton;
class CAnimImage;
class IImage;

/// 名册项换样式（水墨武侠大地图，概念图 01）：布局 JSON 名册控件的 "itemStyle"，不写时按原版。
/// 英雄项：垫底图 + 圆头像 + 框；城镇项：垫底图 + 城镇图 + 框 + 大殿阶 + 城名。坐标都相对项左上角
struct ListItemStyle
{
	Point size;               ///< 一项（点击区）的尺寸
	Rect face;                ///< 头像 / 城镇图的位置
	std::string faceDir;      ///< 圆形头像目录（InkHud::loadRoundFace / loadRoundTown），没有圆图时取原版头像铺满裁切
	InkHud::Sprite under;     ///< 头像底下垫的图
	InkHud::Sprite frame;     ///< 盖在头像上的框
	std::vector<InkHud::Sprite> levelUnder; ///< 城镇项按大殿阶（0 村～3 都城）换垫底格，写了时代替 under
	InkHud::Sprite selection; ///< 选中时盖的框
	InkHud::Sprite empty;     ///< 空位
	std::optional<WidgetLayout::TextStyle> name;  ///< 城镇名
	std::optional<WidgetLayout::TextStyle> level; ///< 城镇大殿阶（“四阶”）

	/// node 不是对象时返回空（按原版）
	static std::shared_ptr<const ListItemStyle> fromJson(const JsonNode & node);
};

/// Base UI Element for hero\town lists
class CList : public Scrollable
{
protected:
	class CListItem : public CIntObject, public std::enable_shared_from_this<CListItem>
	{
		std::shared_ptr<CIntObject> selection;
	public:
		CList * owner;

		CListItem(CList * owner);
		~CListItem();

		void showPopupWindow(const Point & cursorPosition) override;
		void clickPressed(const Point & cursorPosition) override;
		void hover(bool on) override;
		void onSelect(bool on);

		/// create object with selection rectangle
		virtual std::shared_ptr<CIntObject> genSelection()=0;
		/// reaction on item selection (e.g. enable selection border)
		/// NOTE: item may be deleted in selected state
		virtual void select(bool on)=0;
		/// open item (town or hero screen)
		virtual void open()=0;
		/// show right-click tooltip
		virtual void showTooltip()=0;
		/// get hover text for status bar
		virtual std::string getHoverText()=0;
	};

private:
	const size_t size;
	void select(std::shared_ptr<CListItem> which);
	friend class CListItem;

	std::shared_ptr<CButton> scrollUp;
	std::shared_ptr<CButton> scrollDown;

	/// 名册底图（布局 JSON 的 "background"）；为空时按原版整块涂黑
	std::shared_ptr<IImage> background;

	/// 有底图时，子控件自己重画要改为连带整张名册重画（先铺底图），
	/// 否则底图透明处会留下旧项、旧选中框、按钮旧状态的残影
	void redrawWithList(CIntObject * child) const;

	void scrollBy(int distance) override;
	void scrollPrev() override;
	void scrollNext() override;

protected:
	std::shared_ptr<CListBox> listBox;
	/// 换样式时不为空；此时名册不涂黑底（浮在地图上）
	std::shared_ptr<const ListItemStyle> itemStyle;

	CList(int size, Rect widgetDimensions, std::shared_ptr<const ListItemStyle> style = nullptr);

	void createList(Point firstItemPosition, Point itemPositionDelta, size_t listAmount);

	virtual std::shared_ptr<CIntObject> createItem(size_t index) = 0;

	/// should be called when list is invalidated
	void update();

public:
	//for selection\deselection
	std::shared_ptr<CListItem> selected;

	/// functions that will be called when selection changes
	CFunctionList<void()> onSelect;

	/// return index of currently selected element
	int getSelectedIndex();
	/// 名册项样式（布局 "itemStyle"），按原版时为空
	const ListItemStyle * getItemStyle() const { return itemStyle.get(); }

	void setScrollUpButton(std::shared_ptr<CButton> button);
	void setScrollDownButton(std::shared_ptr<CButton> button);

	/// 换底图：贴在名册左上角、按图原样（不平铺）画，代替整块涂黑
	void setBackground(const ImagePath & image);


	/// set of methods to switch selection
	void selectIndex(int which);
	void selectNext();
	void selectPrev();

	void showAll(Canvas & to) override;
};

/// List of heroes which is shown at the right of the adventure map screen
class CHeroList	: public CList
{
	/// Empty hero item used as placeholder for unused entries in list
	class CEmptyHeroItem : public CIntObject
	{
		std::shared_ptr<CAnimImage> movement;
		std::shared_ptr<CAnimImage> mana;
		std::shared_ptr<CPicture> portrait;
		std::shared_ptr<CPicture> styled;
	public:
		explicit CEmptyHeroItem(const ListItemStyle * style = nullptr);
	};

	class CHeroItem : public CListItem
	{
		std::shared_ptr<CAnimImage> movement;
		std::shared_ptr<CAnimImage> mana;
		std::shared_ptr<CAnimImage> portrait;
		/// 换样式时的各层（垫底、圆头像、框）
		std::vector<std::shared_ptr<CIntObject>> styled;
	public:
		const CGHeroInstance * const hero;

		CHeroItem(CHeroList * parent, const CGHeroInstance * hero);

		std::shared_ptr<CIntObject> genSelection() override;
		void update();
		void select(bool on) override;
		void open() override;
		void showTooltip() override;
		void gesture(bool on, const Point & initialPosition, const Point & finalPosition) override;
		void keyPressed(EShortcut key) override;
		std::string getHoverText() override;
	};

	std::shared_ptr<CIntObject> createItem(size_t index);
public:
	CHeroList(int visibleItemsCount, Rect widgetPosition, Point firstItemOffset, Point itemOffsetDelta, size_t initialItemsCount, std::shared_ptr<const ListItemStyle> style = nullptr);

	/// Select specific hero and scroll if needed
	void select(const CGHeroInstance * hero = nullptr);

	/// Update hero. Will add or remove it from the list if needed
	void updateElement(const CGHeroInstance * hero);

	/// Update all heroes
	void updateWidget();
};

/// List of towns which is shown at the right of the adventure map screen or in the town screen
class CTownList	: public CList
{
	class CTownItem : public CListItem
	{
		std::shared_ptr<CAnimImage> picture;
		/// 换样式时的各层（垫底、城镇图、框、大殿阶、城名）
		std::vector<std::shared_ptr<CIntObject>> styled;
		void buildStyled();
	public:
		const CGTownInstance * const town;

		CTownItem(CTownList *parent, const CGTownInstance * town);

		std::shared_ptr<CIntObject> genSelection() override;
		void update();
		void select(bool on) override;
		void forceSelect();
		void open() override;
		void showTooltip() override;
		void gesture(bool on, const Point & initialPosition, const Point & finalPosition) override;
		void keyPressed(EShortcut key) override;
		std::string getHoverText() override;
	};

	std::shared_ptr<CIntObject> createItem(size_t index) override;
public:
	CTownList(int visibleItemsCount, Rect widgetPosition, Point firstItemOffset, Point itemOffsetDelta, size_t initialItemsCount, std::shared_ptr<const ListItemStyle> style = nullptr);

	/// Select specific town and scroll if needed
	void select(const CGTownInstance * town = nullptr);

	/// Update town. Will add or remove it from the list if needed
	void updateElement(const CGTownInstance * town);

	/// Update all towns
	void updateWidget();

	/// Refresh currently selected town if any selected
	void refreshSelected();
};

