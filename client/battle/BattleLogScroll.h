/*
 * BattleLogScroll.h, part of VCMI engine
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

class BattleInterface;
class BattleConsole;
class BattleDeskBackdrop;
class CAnimation;
class Canvas;
class IImage;
class JsonNode;
class MetaString;
#include "../../lib/json/JsonNode.h"

/// 整案模式左上角的卷轴战报（2026-12-04，Claude Code；动画与几何同 battle-hud-jade 的 scroll_log.py）。
/// 天杆 + 天头（包角牌“战报”、收展箭头、未读朱砂小印）+ 半透明宣纸画心（战报正文、滚动条）+ 地轴。
/// 点天头或地轴收起 / 展开：收起时地轴往上卷、边卷边转（地轴图按卷起进度分帧），展开时略放过头再回弹；
/// 收起后来的新战报在天头上记未读数。鼠标停在卷轴上画心变得更实，滚轮翻看旧战报，点画心打开整份战报
/// （透明战报 passThrough 下画心的点击让给战场，改为点“战报”两字打开）。
///
/// 宣纸透光：画心底下那块先换成底图的去色暖褐版（BattleDeskBackdrop::paintSepia），再盖半透明纸芯；
/// 没有宽幅底图的战场不换底，纸芯按 fallbackAlpha 画得更实。
///
/// 画法：战场是 GPU 单独一层，屏幕层在书案以上整片挖空（底图也画在战场层上），半透明的纸直接画在洞里颜色会被乘两遍 alpha 发黑，
/// 所以 GPU 合成时整个卷轴由战场那层画（BattleFieldController 的 layerUnderlay / backgroundOverlay / fieldOverlay 回调调
/// paintSepiaUnder / paintSepiaInField / paintInField），自己的 showAll 不画；软件渲染时战场里的部分由战场画，showAll 画战场外的部分。
class BattleLogScroll : public CIntObject
{
	BattleInterface & owner;
	std::shared_ptr<BattleConsole> console;
	const BattleDeskBackdrop * backdrop;
	Rect field;   ///< 战场在屏幕上露出的范围

	// 几何（逻辑像素，卷轴层左上角就是屏幕左上角）
	int x0 = 8;
	int x1 = 164;
	int rodY = 3;
	int paperY = 30;
	int length = 272;
	int edge = 4;
	int tuck = 2;
	int cap = 6;
	double diameterOpen = 13;
	double diameterShut = 16;
	int rollerCenter = 15;
	int rollerFrames = 24;
	int lineHeight = 16;
	int textTop = 8;
	int textX = 10;
	double baseAlpha = 0.55;
	double hoverAlpha = 0.88;
	uint32_t rollUpMs = 360;
	uint32_t unrollMs = 420;
	uint32_t hoverMs = 140;

	ColorRGBA ink;
	ColorRGBA gray;
	ColorRGBA track;
	ColorRGBA thumb;
	ColorRGBA sealText;

	/// 战报分色（2026-12-05）：单位名（含英雄名）、功法名、伤害数字、治疗数字；配置里没给颜色的那类不上色
	std::optional<ColorRGBA> unitColor;
	std::optional<ColorRGBA> spellColor;
	std::optional<ColorRGBA> damageColor;
	std::optional<ColorRGBA> healColor;
	/// 句子模板（文本键）里填的数字算伤害 / 算治疗；别的模板里的数字（死了几个、防御加几点）不上色
	std::set<std::string> damageTemplates;
	std::set<std::string> healTemplates;

	std::shared_ptr<IImage> head;
	std::shared_ptr<IImage> headShut;
	std::shared_ptr<IImage> paperCore;
	std::shared_ptr<IImage> paperEdge;
	std::shared_ptr<IImage> curl;
	std::shared_ptr<IImage> seal;
	std::shared_ptr<CAnimation> roller;
	/// 水墨战报（概念图 06，2026-12-14）：sepia 为 false 时画心底下不换去色暖褐（墨底直接压在战场上）；
	/// headText 段让天头收起时写最新一句、展开时写“第N轮”；lastColor 给最新一句换底色；sealAt 挪未读小印
	bool sepia = true;
	JsonNode headText;
	std::optional<ColorRGBA> lastColor;
	std::optional<Point> sealAt;
	std::optional<int> textW;   ///< 换行宽度（墨底右边有晕开的边，x1 要放宽，字不跟着放宽）
	std::optional<int> scrollX; ///< 滚动条的 x
	/// 透明战报（2026-12-19）：没有墨底，正文直接写在战场上，跟战场共用画面。
	/// passThrough 为 true 时只有天头上 headHit 那一块拦点击和悬停，正文底下的格子照常能点、能悬停（滚轮在正文上仍翻战报）；
	/// 点 titleHit（“战报”两字）打开整份战报，点天头别处收起 / 展开；textHalo 给正文、天头的字描一圈深色边，压在战场上也看得清
	bool passThrough = false;
	std::vector<Rect> headHit;   ///< [[x, y, w, h], …]，可以只给题签和收展键几小块，中间的字底下照样点得到格子
	std::optional<Rect> titleHit;
	std::optional<ColorRGBA> textHalo;
	int haloRadius = 1;

	// 状态
	bool open = true;
	double progress = 0;        ///< 卷起进度：0 全展开、1 全卷起，展开回弹时略小于 0
	double animFrom = 0;
	uint32_t animTime = 0;
	uint32_t animDuration = 0;
	bool animating = false;
	double alpha = 0.55;        ///< 当前纸芯不透明度（悬停时渐变到 hoverAlpha）
	bool hovered = false;
	int unread = 0;
	int scrollOffset = 0;       ///< 从最新一行往上翻了几行
	size_t seenEntries = 0;

	double visibleLength() const;
	double rollerDiameter() const;
	double rollerY() const;
	int shownLines() const;
	Rect headRect() const;
	Rect paperRect() const;
	Rect coreRect() const;
	Rect rollerRect() const;
	/// 卷轴战场外的部分：战场左边一条、上边一条
	std::vector<Rect> outsideField() const;
	/// 这一点落在天头能点的范围（headHit，没配就是整条天头）或地轴上
	bool hitsHead(const Point & position) const;
	/// 写一行字（leftCenter 是左端竖直居中的点）：配了 textHalo 先按 haloRadius 四周描一圈深色边；rich 为 true 时认 {#色|…} 分色标记
	void drawLine(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text, bool rich) const;

	void paint(Canvas & to) const;
	void toggle();

public:
	BattleLogScroll(BattleInterface & owner, const JsonNode & config, std::shared_ptr<BattleConsole> console, const BattleDeskBackdrop * backdrop, const Rect & field);

	/// 这一点在卷轴上（战场的点击和悬停要让给卷轴）
	bool covers(const Point & position) const;
	/// 翻看旧战报：正数往旧的翻
	void scrollBy(int lines);
	/// 每条战报换行的宽度（BattleConsole 按它拆行）
	int textWidth() const;
	/// 一句战报转成字：单位名、功法名、伤害、治疗数字包上 {#色|…}（BattleConsole 拆行、卷轴画字、整份战报窗都认这个标记）
	std::string formatLine(const MetaString & line) const;

	/// GPU 合成：由战场在画战场之前调用，在战场层的底图上把画心底下换成去色暖褐（战场里那块随后被战场盖掉，再由 paintSepiaInField 画）
	void paintSepiaUnder(Canvas & layer) const;
	/// 由战场在画完背景、画单位之前调用：画心底下换成去色暖褐（fieldCanvas 以战场左上角为原点）
	void paintSepiaInField(Canvas & fieldCanvas) const;
	/// 由战场在整层画完后调用：GPU 合成时画整个卷轴（战场层不裁），软件渲染时画落在战场里的部分（画布已裁到战场）
	void paintInField(Canvas & canvas) const;

	void showAll(Canvas & to) override;
	void tick(uint32_t msPassed) override;
	void clickPressed(const Point & cursorPosition) override;
	void wheelScrolled(int distance) override;
	void hover(bool on) override;
	bool receiveEvent(const Point & position, int eventType) const override;
};
