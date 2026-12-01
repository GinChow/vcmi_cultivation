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
#include "../../lib/filesystem/ResourcePath.h"

struct SDL_Surface;
class IImage;
class CInfoWindow;
class CComponent;
class Canvas;

/// 通用信息弹窗（CInfoWindow、CSelWindow、右键说明文字）的外观。
/// 模组提供 config/widgets/infoWindow.json 时启用（custom = true），否则各项保持原版：
/// 棕色底纹 DIBOXBCK、玩家色边框 DIALGBOX、白字黄色高亮、原版按钮。
/// 城镇界面开着时另读 config/widgets/townInfoWindow.json（同样的格式，宗门里的弹窗用青绿金碧，大地图上仍是宣纸卷轴）。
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
	/// 按钮动画替换表：原版名（大写、不带扩展名）→ 模组动画
	std::map<std::string, AnimationPath> buttons;
	/// 边框 8 块（custom 且布局给了 border 才有）
	std::vector<std::shared_ptr<IImage>> pieces;

	AnimationPath replaceButton(const AnimationPath & original) const;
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
	/// 画信息弹窗边框：x、y、w、h 是内容区（窗口 pos），边框按外观里的边距画在外面
	static void drawInfoWindowBorder(PlayerColor playerColor, Canvas & to, int x, int y, int w, int h);
	static void drawInfoWindowBorder(const InfoWindowStyle & style, PlayerColor playerColor, Canvas & to, int x, int y, int w, int h);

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
