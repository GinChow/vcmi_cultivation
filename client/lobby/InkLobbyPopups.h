/*
 * InkLobbyPopups.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/TextAlignment.h"
#include "../windows/CWindowObject.h"

VCMI_LIB_NAMESPACE_BEGIN
class CFaction;
class CHero;
class HeroTypeID;
class JsonNode;
VCMI_LIB_NAMESPACE_END

class CButton;
class CFilledTexture;
class CLabel;
class CSlider;
class InkConnectInput;

/// 水墨开局大厅里弹出的小窗（概念图 44a～44d，lobby.json "inkNew"."popup"）：
/// 墨纸底、修士 / 宗门 / 奖励的说明卡、右键浮窗、名册（选修士、选宗门、选奖励共用）
namespace InkLobby
{
	/// 小窗的字体、颜色、按钮图；模组没有提供水墨大厅时为空节点
	const JsonNode & popupStyle();
	/// 右键看修士：有水墨小窗时开墨卡，否则开原版的英雄总览
	void showHeroPopup(const HeroTypeID & hero);
	/// 窗口选项：墨纸底自带细边与投影，不要原版金边和矩形投影
	int windowOptions(int options);
	/// 按小窗的字样写一行字；style 是 popupStyle() 里的键
	std::shared_ptr<CLabel> popupLabel(const std::string & style, const Point & at, ETextAlignment alignment, const std::string & text, int maxWidth = 0);
	/// “确认”“取消”等现成的纸条按钮，key 是 popupStyle() 里的键
	std::shared_ptr<CButton> popupButton(const std::string & key, const Point & at, const std::function<void()> & callback, EShortcut shortcut);
	/// 一家的颜色
	ColorRGBA playerColor(const PlayerColor & player);
}

/// 墨纸底：整张暗纹纸拉伸铺满，外沿一圈细线与投影（与右键说明浮窗同一张纸）
class InkPaper : public CIntObject
{
	std::shared_ptr<CFilledTexture> texture;
public:
	explicit InkPaper(const Point & size);
	void resize(const Point & size);
	void showAll(Canvas & to) override;
};

/// 说明卡：自上而下排，排完 pos.h 就是实际高度。右键浮窗整窗一张，名册右边一张
class InkCard : public CIntObject
{
public:
	using Parts = std::vector<std::shared_ptr<CIntObject>>;
	/// 在给定的方框里画图标
	using IconPainter = std::function<void(Parts &, const Rect &)>;

	InkCard(const Point & at, int width);

	void showHero(const CHero & hero);
	void showFaction(const CFaction & faction);
	/// 图标、名字、小字，下面一段说明（最多 maxLines 行，开头的“{标题}”会去掉）
	void showNote(const IconPainter & icon, const std::string & title, const std::string & subtitle, const std::string & text, int maxLines = 6);
	/// 一条画面加名字，用来看战场
	void showScene(const ImagePath & image, const std::string & title, const std::string & subtitle);
	/// 画 file 第 frame 帧的图标
	static IconPainter iconPainter(const AnimationPath & file, int frame);
	/// 画一张图片（路径节点）
	static IconPainter imagePainter(const JsonNode & image);
	/// 各队的名字与所属各家
	void showTeams(const std::string & title, const std::vector<std::pair<std::string, std::vector<PlayerColor>>> & teams);

private:
	Parts parts;

	/// 在 (x, y) 写一段会换行的字，最多 maxLines 行（再多以“……”收住），返回占的高度
	int addText(const std::string & style, const Point & at, int width, const std::string & text, int maxLines);
	void addLabel(const std::string & style, const Point & at, ETextAlignment alignment, const std::string & text, int maxWidth = 0);
	void addFrame(const Rect & area);
	void addLine(int y);
	/// 一行图标：左边小标题，图标带名字与小注
	struct Item
	{
		AnimationPath file;
		int frame;
		std::string name;
		std::string note;
	};
	int addItems(int y, const std::string & label, const std::vector<Item> & items);
	static std::vector<Item> armyOf(const CHero & hero);
	static std::vector<Item> skillsOf(const CHero & hero);
	static std::vector<Item> spellsOf(const CHero & hero);
};

/// 右键浮窗：一张说明卡，跟着光标开
class InkCardPopup : public CWindowObject
{
	std::shared_ptr<InkPaper> paper;
	std::shared_ptr<InkCard> card;
public:
	/// fill 往卡上写内容，width 是卡宽
	InkCardPopup(int width, const std::function<void(InkCard &)> & fill);
};

/// 名册里的一格
struct InkChoice
{
	std::string name;
	/// 不能选的原因（写在压暗的图标上）；空为可选
	std::string blocked;
	InkCard::IconPainter icon;
	std::function<void(InkCard &)> card;
	/// 右键另开一扇窗；空为把说明卡开成浮窗
	std::function<void()> popup;
};

/// 名册：左边一格格图标，右边是点中那一格的说明；格子多到要滚动时带搜索框。
/// 单选时点“选定”或双击才算数；多选时点一下放进、再点一下拿出，“确定”一次交回全部
class InkPicker : public CWindowObject
{
	class Cell;

	const JsonNode & layout;
	std::vector<InkChoice> choices;
	std::function<void(const std::set<int> &)> onChoose;
	const bool multiple;
	/// 右边说明卡写的那一项
	int current;
	std::set<int> picked;
	/// 搜索过后还留着的各项
	std::vector<int> shown;

	std::shared_ptr<InkPaper> paper;
	std::vector<std::shared_ptr<CIntObject>> widgets;
	std::vector<std::shared_ptr<Cell>> cells;
	std::shared_ptr<InkConnectInput> search;
	std::shared_ptr<CSlider> slider;
	std::shared_ptr<InkCard> card;
	std::shared_ptr<CLabel> hint;
	std::shared_ptr<CButton> buttonOk;

	InkPicker(const JsonNode & layout, const std::string & title, const std::string & subtitle, std::vector<InkChoice> choices, std::set<int> picked, bool multiple, std::function<void(const std::set<int> &)> onChoose);
	void addSlider(int rows);
	void buildCells();
	void filter(const std::string & text);
	void click(int index);
	void showCurrent();
	void choose();
	void showPopup(int index) const;
	void notFocusedClick() override;
public:
	/// 单选。layout 是 popupStyle()["picker"] 里的一份尺寸
	InkPicker(const JsonNode & layout, const std::string & title, const std::string & subtitle, std::vector<InkChoice> choices, int selected, std::function<void(int)> onChoose);
	/// 多选
	InkPicker(const JsonNode & layout, const std::string & title, const std::string & subtitle, std::vector<InkChoice> choices, std::set<int> picked, std::function<void(const std::set<int> &)> onChoose);
};
