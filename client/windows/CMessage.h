/*
 * CMessage.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "render/EFont.h"
#include "render/Colors.h"
#include "../../lib/GameConstants.h"
#include "../../lib/Rect.h"
#include "../../lib/filesystem/ResourcePath.h"

struct SDL_Surface;
class IImage;
class CInfoWindow;
class CComponent;
class Canvas;

/// 通用信息弹窗（CInfoWindow、CSelWindow、右键说明文字）的外观。
/// 模组提供 config/widgets/infoWindow.json 时启用（custom = true），否则各项保持原版：
/// 棕色底纹 DIBOXBCK、玩家色边框 DIALGBOX、白字黄色高亮、原版按钮。
/// 城镇界面开着时另读 config/widgets/townInfoWindow.json（同样的格式）。
struct InfoWindowStyle
{
	bool custom = false;
	/// 平铺在弹窗内容区的底纹
	ImagePath background = ImagePath::builtin("DiBoxBck");
	/// 边框 8 块（与 DIALGBOX 同序：左上、右上、左下、右下、左、右、上、下），边框画在内容区外面这几个像素里
	int marginLeft = 14;
	int marginTop = 15;
	int marginRight = 14;
	int marginBottom = 14;
	/// 四边平铺段伸到四角底下的像素：四角内侧做渐隐，盖在平铺段上交叉过渡，
	/// 平铺段在右、下两端被截在任意位置时也接得上（原版 0：平铺段止于角块边）
	int borderOverlap = 0;
	ColorRGBA textColor = Colors::WHITE;
	/// 正文里 {} 括起来的字
	ColorRGBA highlightColor = Colors::YELLOW;
	/// 纸芯从内容区往外多铺的像素（布局 "backgroundBleed"）：边框块里侧只画半透明的暗边、泥金线时，底下要有纸
	int backgroundBleed = 0;
	/// 底纹拉伸铺满（布局 "backgroundStretch"）：整张带晕染、毛边的纸，不平铺（水墨武侠弹窗，2026-12-14）
	bool backgroundStretch = false;
	/// 题字写在纸内左上角（布局 "header": {"inline": true, "font", "x", "y", "height", "color"}），不用题签牌：
	/// 正文开头独占一行的 {标题} 提出来用 font 写在内容区 (x, y)，正文整体下移 height
	bool headerInline = false;
	EFonts headerFont = FONT_MEDIUM;
	Point headerOffset;
	int headerHeight = 0;
	/// 骑缝题签（布局 "header"：{"image", "y", "padding", "color", "spaced"}）：正文开头独占一行的 {标题} 提到窗口上沿正中的牌上。
	/// image 是同一块牌由窄到宽的几帧，取装得下标题的最窄一帧；y 是牌顶离内容区上沿的像素（负数在窗外），
	/// padding 是字两侧至少留的空，spaced 为真时汉字之间加一个空格宽的字距
	std::vector<std::shared_ptr<IImage>> headerPlates;
	int headerY = 0;
	int headerPadding = 0;
	bool headerSpaced = false;
	ColorRGBA headerColor = Colors::YELLOW;
	/// 组件图标的垫板（布局 "component"：{"fill", "border", "pad"}）：图标四边外扩 pad 像素垫一块 fill 色、描一道 border 色
	std::optional<ColorRGBA> componentFill;
	ColorRGBA componentBorder = Colors::METALLIC_GOLD;
	int componentPad = 0;
	/// 可选组件的选中框颜色（布局 "selectionColor"），不给时用原版亮黄
	std::optional<ColorRGBA> selectionColor;
	/// 没有按钮、只带一张图的右键小框改成左图右文（布局 "sidePopup"）
	bool sidePopup = false;
	/// 按钮动画替换表：原版名（大写、不带扩展名）→ 模组动画
	std::map<std::string, AnimationPath> buttons;
	/// 边框 8 块（custom 且布局给了 border 才有）
	std::vector<std::shared_ptr<IImage>> pieces;

	AnimationPath replaceButton(const AnimationPath & original) const;
	/// 装得下这个标题的最窄一块题签牌的序号，没有题签布局或标题太长时 -1
	int headerPlateFor(const std::string & title) const;
	/// 边框、题签从内容区最多伸出去多少像素（原版 10）：右键小框贴着屏幕边时按它留边
	int screenMargin(bool withHeader) const;
};

/// Class which draws formatted text messages and generates chat windows
class CMessage
{
	/// Draw simple dialog box (borders and background only)
	static SDL_Surface * drawDialogBox(int w, int h, PlayerColor playerColor = PlayerColor(1));

public:
	/// Draw border on exiting surface
	static void drawBorder(PlayerColor playerColor, Canvas & to, int w, int h, int x, int y);

	/// 信息弹窗外观（第一次用到时读布局 JSON，此后不变）：大地图等处的默认外观
	static const InfoWindowStyle & infoWindowStyle();
	/// 城镇里的信息弹窗外观（townInfoWindow.json；模组没给时 custom = false）
	static const InfoWindowStyle & townInfoWindowStyle();
	/// 按文件读一份外观（格式同 infoWindow.json），按文件名缓存，dispose 时释放；文件不存在时 custom = false。
	/// 自带边框的窗口用（兵种详情窗读 gameWindows.json 的 creature.style）
	static const InfoWindowStyle & namedStyle(const std::string & file);
	/// 新开弹窗该用的外观：有城镇界面开着且模组给了城镇外观时用城镇外观，否则用默认外观。
	/// 弹窗在构造时取一次并一直用它（关城镇界面前弹窗总是先关）
	static const InfoWindowStyle & dialogStyle();
	/// 右键浮窗（没有按钮的说明框、野怪右键框）的外观：模组给了 config/widgets/popupWindow.json 就用它（水墨武侠深墨浮窗，
	/// 2026-12-14），否则同 dialogStyle
	static const InfoWindowStyle & popupStyle();
	/// 画信息弹窗边框：x、y、w、h 是内容区（窗口 pos），边框按外观里的边距画在外面
	static void drawInfoWindowBorder(PlayerColor playerColor, Canvas & to, int x, int y, int w, int h);
	static void drawInfoWindowBorder(const InfoWindowStyle & style, PlayerColor playerColor, Canvas & to, int x, int y, int w, int h);
	/// 画骑缝题签：content 是内容区（窗口 pos），plate 是牌的序号（见 InfoWindowStyle::headerPlateFor）
	static void drawInfoWindowHeader(const InfoWindowStyle & style, Canvas & to, const Rect & content, int plate, const std::string & title);

	static void drawIWindow(CInfoWindow * ret, std::string text, PlayerColor player);

	/// split text in lines
	static std::vector<std::string> breakText(std::string text, size_t maxLineWidth, EFonts font);

	/// Try to guess a header of a message
	static std::string guessHeader(const std::string & msg);

	/// For convenience
	static int guessHeight(const std::string & string, int width, EFonts fnt);

	static int getEstimatedComponentHeight(int numComps);
	/// constructor
	static void init();
	/// destructor
	static void dispose();
};
