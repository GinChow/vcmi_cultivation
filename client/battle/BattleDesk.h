/*
 * BattleDesk.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"
#include "render/EFont.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/json/JsonNode.h"

/*
 * 战斗界面「整案」模式（修仙模组，2026-12-04，Claude Code）。
 *
 * battleWindow2.json 里有 "desk" 段时，战斗窗铺满全屏：战场 800×556 按原大放在水平正中、底边压进书案；
 * 四周露出的地方画宽幅战场底图（BattleDeskBackdrop）；屏幕底部一条宣纸黄书案（BattleDesk）：
 * 左段修士卡（头像探出案沿、气血、灵力、攻防法识、道心气运小印），中段功法谱 + 快捷功法格 + 法宝格，
 * 右段单兵动作方键、系统方键、防御 / 待机长键（方键与功法格是 BattleWindow 建的按钮，书案只管底和修士卡）。
 * 左上角是半透明卷轴战报（BattleLogScroll），顶上是书案样式的出手顺序（StackQueue 的整案样式）。
 *
 * 整案模式下战斗窗每帧整窗重画（底图 → 战场 → 书案 → 其余子控件），子控件不必各自维护重画区域；
 * 只有战场是 GPU 单独一层、屏幕层在战场处挖洞，盖在战场上的半透明件（卷轴）要画进战场那一层，见 BattleLogScroll。
 */

class BattleInterface;
class CAnimImage;
class CAnimation;
class CPicture;
class CLabel;
class CHoverableArea;
class Canvas;
class IImage;
class CGHeroInstance;

/// 读 "desk" 段里的数组小工具
namespace BattleDeskJson
{
	/// [x, y]
	Point point(const JsonNode & node);
	/// [x, y, w, h]
	Rect rect(const JsonNode & node);
	/// [r, g, b] 或 [r, g, b, a]；缺省时用 fallback
	ColorRGBA color(const JsonNode & node, const ColorRGBA & fallback);
}

namespace BattleDeskDraw
{
	/// 左对齐、竖直居中画一行字。Canvas::drawText 不认 CENTERLEFT（GPU 下当成左上角、软件渲染下不画），按行高自己算
	void textLeftCentered(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text);
	/// 同上，但认 {#RRGGBB|…} 颜色标记（同 CTextContainer：括号里没有颜色的按 color 画），一段一段接着画
	void richTextLeftCentered(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text);
}

/// 宽幅战场底图：补画出来的宽幅图（逻辑 1200×640，战场在 fieldAt）按战场在屏幕上的位置贴满整屏。
/// 战场四周的边各自按屏宽 / 屏高处理：屏幕留的边比图上的边窄就从靠战场一侧裁，宽就把图上那条边拉伸过去，
/// 所以战场外沿和底图始终接得上（底图在战场范围里那块就是合成时配过色的战场本身）。
/// 没有宽幅图的战场（原版地形、攻城）平铺底纹。
/// sepia 是同一布局左边一条的去色暖褐版，卷轴战报画心底下用它代替底图（宣纸透光）。
class BattleDeskBackdrop
{
	struct Piece
	{
		Rect source; ///< 宽幅图里的区域（逻辑像素）
		Rect target; ///< 屏幕上的区域
	};

	ImagePath widePath;
	ImagePath sepiaPath;
	ImagePath texturePath;
	mutable std::shared_ptr<IImage> texture; ///< 平铺底纹，要画时才读
	Point wideSize;
	int sepiaWidth = 0;
	std::vector<Piece> pieces;       ///< 底图：战场四周几块
	std::vector<Piece> sepiaPieces;  ///< 去色版：四周几块加战场那块

	/// 两张图先画进离屏画布再按区域缩放拷贝；GPU 资源只能在画的时候（界面线程）建
	mutable std::unique_ptr<Canvas> wideCanvas;
	mutable std::unique_ptr<Canvas> sepiaCanvas;
	mutable bool canvasOnGpu = false;

	void ensureCanvases() const;
	void paintPieces(Canvas & to, const std::vector<Piece> & list, const Canvas & source, int sourceWidth, const Rect & clip, const Point & shift) const;

public:
	/// wide：布局 JSON "wide" 表里这块战场的一项（可为空）；field：战场整张图在屏幕上的位置（含压在书案下的部分）
	BattleDeskBackdrop(const JsonNode & wide, const ImagePath & fallbackTexture, const Rect & field, const Point & screen);
	~BattleDeskBackdrop();

	bool hasWide() const { return !pieces.empty(); }
	bool hasSepia() const { return hasWide() && sepiaWidth > 0; }

	/// 画底图，只画 clip（屏幕坐标）里的部分；战场范围那块不画（战场自己画）
	void paint(Canvas & to, const Rect & clip) const;
	/// 画去色暖褐版（含战场范围那块）；clip 是 to 里的坐标，shift 把屏幕坐标换成 to 的坐标（to 以战场左上角为原点时是负的战场位置）
	void paintSepia(Canvas & to, const Rect & clip, const Point & shift) const;
};

/// 水墨书案（概念图 06）的右上角对手题签：墨刷底、圆头像与等级章、毛笔名、“对手 · 流派”、肉身气血细条。
/// 布局 JSON 的 desk.enemy 段；对面没有修士（野怪、守军）时不显示。整案模式每帧整窗重画，气血条每次画时现读
class BattleEnemyBanner : public CIntObject
{
	BattleInterface & owner;
	JsonNode config;
	const CGHeroInstance * hero = nullptr;
	std::shared_ptr<CPicture> background;
	std::shared_ptr<CPicture> under;
	std::shared_ptr<CIntObject> face;
	std::shared_ptr<CPicture> ring;
	std::shared_ptr<CPicture> levelDisk;
	std::shared_ptr<CLabel> level;
	std::shared_ptr<CLabel> name;
	std::shared_ptr<CLabel> subtitle;
	std::shared_ptr<IImage> barTrack;
	std::shared_ptr<IImage> barFill;

public:
	BattleEnemyBanner(BattleInterface & owner, const JsonNode & config);
	void showAll(Canvas & to) override;
};

/// 书案底栏：纸、上下织锦带、段间竖线、修士卡（头像框、名字流派、气血灵力条、攻防法识、道心气运小印）、
/// 中段段名（功法谱、功法、法宝；悬停说明占这一行时不画）和法宝占位格。按钮与功法格由 BattleWindow 放在书案上。
class BattleDesk : public CIntObject
{
	BattleInterface & owner;
	const JsonNode config;

	std::shared_ptr<IImage> paper;
	std::shared_ptr<IImage> bandTop;
	std::shared_ptr<IImage> bandBottom;
	std::shared_ptr<IImage> divider;
	std::shared_ptr<IImage> barTrack;
	std::shared_ptr<IImage> barHp;
	std::shared_ptr<IImage> barMana;
	std::shared_ptr<IImage> artifactSlot;

	int leftWidth = 0;
	int rightWidth = 0;
	int centerX = 0;      ///< 中段左边（相对书案）
	int spellSlots = 0;   ///< 放得下几个功法格
	int artifactSlots = 0;

	/// 修士卡显示的数值，tick 里比对，有变化才算（数值都从战斗回调现取）
	struct HeroState
	{
		std::string name;
		std::string className;
		bool hasBody = false;
		int64_t hp = 0;
		int64_t hpMax = 0;
		int mana = 0;
		int manaMax = 0;
		std::array<int, 4> stats = {};
		int morale = 0;
		int luck = 0;
		bool operator==(const HeroState &) const = default;
	};
	HeroState state;
	/// 攻防法识四组字（名、数各一段）的位置，数值变了重排；两枚小印紧跟其后
	std::vector<std::pair<int, std::string>> statTexts;
	const CGHeroInstance * hero = nullptr;
	uint32_t sinceRefresh = 0;

	std::shared_ptr<CAnimImage> portrait;
	std::shared_ptr<CPicture> portraitFrame;
	/// 水墨书案（hero 段有 faceDir，概念图 06）：圆头像、垫底墨圆、等级章；没有圆头像图的英雄退回 PortraitsLarge 裁圆
	std::shared_ptr<CPicture> inkUnder;
	std::shared_ptr<CIntObject> inkFace;
	std::shared_ptr<CPicture> inkLevelDisk;
	std::shared_ptr<CLabel> inkLevel;
	std::shared_ptr<CPicture> heroDecor;
	std::shared_ptr<IImage> tagImage;    ///< 流派签底（hero.tag.image）
	std::shared_ptr<IImage> captionLine; ///< 段名后的渐隐线（center.captions.line）
	void buildInkPortrait();
	std::shared_ptr<CAnimImage> sealMorale;
	std::shared_ptr<CAnimImage> sealLuck;
	std::shared_ptr<CHoverableArea> moraleArea;
	std::shared_ptr<CHoverableArea> luckArea;
	std::shared_ptr<CHoverableArea> hpArea;
	std::shared_ptr<CHoverableArea> manaArea;
	std::vector<std::shared_ptr<CHoverableArea>> artifactAreas;

	std::function<bool()> statusShown;

	/// 两侧布局（desk.layout = "sides"，2026-12-21，概念图 r3-1）：不画底栏书案，本控件就是左栏（desk.side 给屏幕上的框），
	/// 修士卡、功法 4、心法 3、法宝 3 竖排；坐标仍按 hero / center 段写，原点是左栏左上角。右栏只有出手顺序和四枚圆章
	bool sides = false;
	/// 有没有修士卡（头像、气血灵力、四维）。两侧布局不写 desk.hero 就整张不要：左栏只剩战报和功能键（2026-12-21 用户定）
	bool heroCard = true;
	void buildHeroCard();
	struct PlacedImage
	{
		std::shared_ptr<IImage> image;
		Point at; ///< 屏幕坐标
	};
	std::vector<PlacedImage> washes;       ///< 栏底淡晕（desk.wash，屏幕坐标），半透明，GPU 合成时画进战场层
	std::vector<PlacedImage> sideCaptions; ///< “心法”“法宝”段名条（center.sideCaptions，字已画在图里）
	std::vector<std::shared_ptr<CIntObject>> passiveParts; ///< 心法格：框、圆裁图标、悬停 / 右键热区
	std::optional<ColorRGBA> textHalo;     ///< 修士卡文字描边（hero.halo）：深字配浅晕，浅地深地都看得清
	void buildPassives();
	void drawText(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text) const;

	HeroState readHeroState() const;
	void applyHeroState();
	/// 排攻防法识一行，小印挪到字后面（屏幕坐标）
	void layoutStats();
	void drawBar(Canvas & to, const Point & at, const std::shared_ptr<IImage> & fill, int64_t value, int64_t maximum, const std::string & text) const;
	/// 水墨书案：条右边写“当前/上限”（上限灰）
	void drawBarValue(Canvas & to, const Point & at, int64_t value, int64_t maximum) const;
	/// 水墨书案：段名写在格子上方，后接一道渐隐线
	void drawCaption(Canvas & to, const Point & at, const std::string & text, int lineRight) const;
	/// 一行紧凑书案（captions.beside）：段名竖排在格子左边，每字一行、整列竖直居中在 middleY，列宽 width、右缘对 right
	void drawCaptionBeside(Canvas & to, int right, int width, int middleY, const std::string & text) const;
	std::vector<std::shared_ptr<IImage>> artifactImages;

public:
	BattleDesk(BattleInterface & owner, const JsonNode & config);

	/// 中段、右段各处的屏幕坐标
	Point bookPosition() const;
	Point spellSlotsPosition() const;
	Point actionKeysPosition() const;
	Point systemKeysPosition() const;
	/// 右段左上角（屏幕坐标），水墨书案的键按它摆。两侧布局是屏幕右下角那块，right.anchor 写 "left" 时挪到左下角
	Point rightPanelPosition() const;
	int visibleSpellSlots() const { return spellSlots; }
	/// 悬停说明一行（中段段名那一行）
	Rect statusArea() const;
	/// 头像框探出案沿的部分（盖在战场上，点击不能落到格子上）
	Rect portraitArea() const;
	/// 两侧布局：右栏出手顺序排到这里为止（圆章在右下角时到圆章上沿，圆章在左边时到屏幕底留 queue.bottom）；底栏书案时是书案上沿
	int queueBottom() const;
	bool sideLayout() const { return sides; }
	/// 两侧布局：栏底淡晕画进战场层（屏幕层在战场处挖了洞，半透明件画在屏幕层颜色会乘两遍 alpha）
	void paintOnLayer(Canvas & to) const;

	/// 悬停说明一行有字时不画段名
	void setStatusShown(std::function<bool()> callback) { statusShown = std::move(callback); }
	/// 立刻按当前一方的修士重读修士卡（热座对战两边轮流操作，修士卡跟着换）
	void refresh();

	void showAll(Canvas & to) override;
	void tick(uint32_t msPassed) override;
};
