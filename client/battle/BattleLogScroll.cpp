/*
 * BattleLogScroll.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleLogScroll.h"

#include "BattleConsole.h"
#include "BattleDesk.h"
#include "BattleInterface.h"
#include "BattleWindow.h"

#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/WindowHandler.h"
#include "../widgets/WidgetLayout.h"
#include "render/CAnimation.h"
#include "render/Colors.h"
#include "render/Canvas.h"
#include "render/EFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/mapObjects/CGHeroInstance.h"

namespace
{
int readInt(const JsonNode & node, int fallback)
{
	return node.isNull() ? fallback : static_cast<int>(node.Integer());
}

double readFloat(const JsonNode & node, double fallback)
{
	return node.isNull() ? fallback : node.Float();
}

/// 同 scroll_log.ease_in_out
double easeInOut(double t)
{
	return t < 0.5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2;
}

/// 同 scroll_log.ease_out_back：末尾回弹，s=0.55 时纸多放出约 2.8 逻辑像素再收回（画心图多留了 6）
double easeOutBack(double t, double s = 0.55)
{
	t -= 1;
	return 1 + t * t * ((s + 1) * t + s);
}

/// 去掉 {#色|…} 分色标记只留字（拆法同 BattleDeskDraw::richTextLeftCentered），描边时整句按一种颜色画
std::string plainText(const std::string & text)
{
	std::string result;
	size_t at = 0;
	while(at < text.size())
	{
		const size_t open = text.find('{', at);
		result += text.substr(at, (open == std::string::npos ? text.size() : open) - at);
		if(open == std::string::npos)
			break;

		const size_t close = text.find('}', open + 1);
		const size_t innerEnd = close == std::string::npos ? text.size() : close;
		std::string inner = text.substr(open + 1, innerEnd - open - 1);
		const size_t bar = inner.find('|');
		if(bar != std::string::npos && Colors::parseColor(inner.substr(0, bar)))
			inner = inner.substr(bar + 1);
		result += inner;
		at = close == std::string::npos ? text.size() : close + 1;
	}
	return result;
}
}

BattleLogScroll::BattleLogScroll(BattleInterface & owner, const JsonNode & config, std::shared_ptr<BattleConsole> console, const BattleDeskBackdrop * backdrop, const Rect & field)
	: CIntObject(LCLICK | HOVER | WHEEL | TIME)
	, owner(owner)
	, console(std::move(console))
	, backdrop(backdrop)
	, field(field)
{
	x0 = readInt(config["x0"], x0);
	x1 = readInt(config["x1"], x1);
	rodY = readInt(config["rodY"], rodY);
	paperY = readInt(config["paperY"], paperY);
	length = readInt(config["length"], length);
	edge = readInt(config["edge"], edge);
	tuck = readInt(config["tuck"], tuck);
	cap = readInt(config["cap"], cap);
	diameterOpen = readFloat(config["dOpen"], diameterOpen);
	diameterShut = readFloat(config["dShut"], diameterShut);
	rollerCenter = readInt(config["rollerCenter"], rollerCenter);
	rollerFrames = readInt(config["rollerFrames"], rollerFrames);
	lineHeight = readInt(config["lineHeight"], lineHeight);
	textTop = readInt(config["textTop"], textTop);
	textX = readInt(config["textX"], textX);
	rollUpMs = readInt(config["rollUpMs"], rollUpMs);
	unrollMs = readInt(config["unrollMs"], unrollMs);
	hoverMs = readInt(config["hoverMs"], hoverMs);
	hoverAlpha = readFloat(config["hoverAlpha"], hoverAlpha);
	sepia = config["sepia"].isNull() || config["sepia"].Bool();
	headText = config["headText"];
	if(config["sealAt"].isVector())
		sealAt = BattleDeskJson::point(config["sealAt"]);
	if(config["textW"].isNumber())
		textW = static_cast<int>(config["textW"].Integer());
	if(config["scrollX"].isNumber())
		scrollX = static_cast<int>(config["scrollX"].Integer());
	passThrough = config["passThrough"].Bool();
	for(const auto & area : config["headHit"].Vector())
		headHit.push_back(BattleDeskJson::rect(area));
	if(config["titleHit"].isVector())
		titleHit = BattleDeskJson::rect(config["titleHit"]);
	haloRadius = std::max(0, readInt(config["haloRadius"], haloRadius));
	// 没有去色暖褐底时纸芯直接盖在彩色战场上，画得更实才压得住（水墨墨底不换底，按 alpha 画）
	baseAlpha = !sepia || (backdrop && backdrop->hasSepia()) ? readFloat(config["alpha"], baseAlpha) : readFloat(config["fallbackAlpha"], 0.8);
	hoverAlpha = std::max(hoverAlpha, baseAlpha);
	alpha = baseAlpha;

	const auto & colors = config["colors"];
	ink = BattleDeskJson::color(colors["ink"], ColorRGBA(46, 36, 28));
	gray = BattleDeskJson::color(colors["gray"], ColorRGBA(118, 96, 72));
	track = BattleDeskJson::color(colors["scrollTrack"], ColorRGBA(206, 170, 104, 170));
	thumb = BattleDeskJson::color(colors["scrollThumb"], ColorRGBA(38, 92, 96, 235));
	sealText = BattleDeskJson::color(colors["sealText"], ColorRGBA(250, 238, 214));

	const auto optionalColor = [&colors](const std::string & key) -> std::optional<ColorRGBA>
	{
		if(colors[key].isNull())
			return std::nullopt;
		return BattleDeskJson::color(colors[key], ColorRGBA(0, 0, 0));
	};
	unitColor = optionalColor("unit");
	spellColor = optionalColor("spell");
	damageColor = optionalColor("damage");
	healColor = optionalColor("heal");
	lastColor = optionalColor("last");
	textHalo = optionalColor("textHalo");
	for(const auto & textID : config["damageTemplates"].Vector())
		damageTemplates.insert(textID.String());
	for(const auto & textID : config["healTemplates"].Vector())
		healTemplates.insert(textID.String());

	const auto load = [&config](const std::string & key)
	{
		return ENGINE->renderHandler().loadImage(ImagePath::fromJson(config[key]), EImageBlitMode::COLORKEY);
	};
	head = load("head");
	headShut = load("headShut");
	paperCore = ENGINE->renderHandler().loadImage(ImagePath::fromJson(config["paperCore"]), EImageBlitMode::OPAQUE);
	paperEdge = load("paperEdge");
	curl = load("curl");
	seal = load("seal");
	roller = ENGINE->renderHandler().loadAnimation(AnimationPath::fromJson(config["roller"]), EImageBlitMode::COLORKEY);

	const Point region = BattleDeskJson::point(config["region"]);
	pos = Rect(0, 0, region.x, region.y);

	seenEntries = this->console->getLogEntries().size();
}

double BattleLogScroll::visibleLength() const
{
	return length * (1 - progress);
}

double BattleLogScroll::rollerDiameter() const
{
	return diameterOpen + (diameterShut - diameterOpen) * std::clamp(progress, 0.0, 1.0);
}

double BattleLogScroll::rollerY() const
{
	return paperY + visibleLength() + rollerDiameter() / 2 - tuck;
}

int BattleLogScroll::shownLines() const
{
	return std::max(1, (length - textTop - 8) / lineHeight);
}

int BattleLogScroll::textWidth() const
{
	if(textW)
		return *textW;
	return x1 - x0 - textX - edge - 8;
}

Rect BattleLogScroll::headRect() const
{
	return Rect(x0 - 3, rodY, x1 - x0 + 6, paperY + 2 - rodY);
}

Rect BattleLogScroll::paperRect() const
{
	return Rect(x0, paperY, x1 - x0, std::max(0, static_cast<int>(std::lround(visibleLength()))));
}

Rect BattleLogScroll::coreRect() const
{
	const Rect paper = paperRect();
	return Rect(paper.x + edge, paper.y + 1, paper.w - 2 * edge, std::max(0, paper.h - 1));
}

Rect BattleLogScroll::rollerRect() const
{
	const double d = rollerDiameter();
	return Rect(x0 - cap - 1, static_cast<int>(std::floor(rollerY() - d / 2)), x1 - x0 + 2 * cap + 2, static_cast<int>(std::ceil(d)) + 1);
}

std::vector<Rect> BattleLogScroll::outsideField() const
{
	std::vector<Rect> result;
	const Rect region(0, 0, pos.w, pos.h);
	if(field.x > 0)
	{
		const Rect left = Rect(0, 0, field.x, pos.h).intersect(region);
		if(left.w > 0 && left.h > 0)
			result.push_back(left);
	}
	if(field.y > 0)
	{
		const Rect top = Rect(field.x, 0, field.w, field.y).intersect(region);
		if(top.w > 0 && top.h > 0)
			result.push_back(top);
	}
	return result;
}

bool BattleLogScroll::hitsHead(const Point & position) const
{
	if(headHit.empty() ? headRect().isInside(position) : std::any_of(headHit.begin(), headHit.end(), [&position](const Rect & area) { return area.isInside(position); }))
		return true;
	// 没有地轴（水墨战报直径都是 0）时不留那条 1 像素高的点击带
	return (diameterOpen > 0 || diameterShut > 0) && rollerRect().isInside(position);
}

bool BattleLogScroll::covers(const Point & position) const
{
	if(hitsHead(position))
		return true;
	// 透明战报：正文底下的格子归战场
	if(passThrough)
		return false;
	const Rect paper = paperRect();
	return paper.h > 0 && paper.isInside(position);
}

void BattleLogScroll::drawLine(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text, bool rich) const
{
	if(textHalo && haloRadius > 0)
	{
		// 四周各挪 1～haloRadius 像素先画一遍深色字，叠出一圈边（GPU 文字缓存按字和颜色存，同一句只渲染一次）
		const std::string plain = rich ? plainText(text) : text;
		for(int dy = -haloRadius; dy <= haloRadius; ++dy)
			for(int dx = -haloRadius; dx <= haloRadius; ++dx)
				if(dx != 0 || dy != 0)
					BattleDeskDraw::textLeftCentered(to, leftCenter + Point(dx, dy), font, *textHalo, plain);
	}
	if(rich)
		BattleDeskDraw::richTextLeftCentered(to, leftCenter, font, color, text);
	else
		BattleDeskDraw::textLeftCentered(to, leftCenter, font, color, text);
}

void BattleLogScroll::scrollBy(int lines)
{
	const int total = static_cast<int>(console->getLogEntries().size());
	scrollOffset = std::clamp(scrollOffset + lines, 0, std::max(0, total - shownLines()));
}

void BattleLogScroll::toggle()
{
	open = !open;
	animFrom = progress;
	animTime = 0;
	animDuration = std::max<uint32_t>(1, open ? unrollMs : rollUpMs);
	animating = true;
	if(open)
		unread = 0;
}

void BattleLogScroll::paint(Canvas & to) const
{
	const Rect paper = paperRect();
	if(paper.h > 0)
	{
		const int height = std::min(paper.h, paperCore->dimensions().y);
		paperCore->setAlpha(static_cast<uint8_t>(std::clamp(alpha, 0.0, 1.0) * 255));
		to.draw(paperCore, paper.topLeft(), Rect(0, 0, paper.w, height));
		to.draw(paperEdge, paper.topLeft(), Rect(0, 0, paper.w, height));

		{
			CanvasClipRectGuard guard(to, Rect(paper.x + edge, paper.y + 1, paper.w - 2 * edge, height - 1));

			// 正文：一屏放 shownLines 行，默认停在最新（最下面）
			const auto & entries = console->getLogEntries();
			const int total = static_cast<int>(entries.size());
			const int shown = shownLines();
			const int last = total - scrollOffset;
			const int first = std::max(0, last - shown);
			// 回合分隔居中在正文那一栏（墨底右边晕开的边不算）
			const int middle = x0 + textX + textWidth() / 2;
			for(int i = first; i < last; i++)
			{
				const auto & line = entries[i];
				const int y = paperY + textTop + (i - first) * lineHeight + lineHeight / 2;
				// 回合分隔“— 第 N 轮 —”居中、灰字
				if(boost::algorithm::starts_with(line, "—"))
				{
					if(textHalo && haloRadius > 0)
						for(int dy = -haloRadius; dy <= haloRadius; ++dy)
							for(int dx = -haloRadius; dx <= haloRadius; ++dx)
								if(dx != 0 || dy != 0)
									to.drawText(Point(middle + dx, y + dy), FONT_SMALL, *textHalo, ETextAlignment::CENTER, line);
					to.drawText(Point(middle, y), FONT_SMALL, gray, ETextAlignment::CENTER, line);
				}
				else
					drawLine(to, Point(x0 + textX, y), FONT_SMALL, i == total - 1 && lastColor ? *lastColor : ink, line, true);
			}

			// 滚动条：泥金细轨 + 石青滑块
			if(total > shown)
			{
				const int x = scrollX ? *scrollX : x1 - edge - 4;
				const int top = paperY + 8;
				const int bottom = paperY + length - 8;
				const int rail = bottom - top;
				const int thumbHeight = std::max(8, rail * shown / total);
				const int thumbBottom = bottom - (rail - thumbHeight) * scrollOffset / std::max(1, total - shown);
				to.drawColorBlended(Rect(x, top, 1, rail), track);
				to.drawColorBlended(Rect(x - 1, thumbBottom - thumbHeight, 3, thumbHeight), thumb);
			}
		}

		// 纸快卷进轴里的那几像素弯过去压暗
		const int curlHeight = curl->dimensions().y;
		if(height > curlHeight)
			to.draw(curl, Point(paper.x, paper.y + height - curlHeight));
	}

	// 天杆 + 天头（收起后箭头朝下）
	const bool shut = progress >= 0.999;
	to.draw(shut ? headShut : head, Point(0, 0));
	if(headText.isStruct())
	{
		// 水墨天头：收起时写最新一句（裁到给定宽度），展开时写当前轮次；
		// 没配 latest 时收起、展开都写轮次（透明战报：天头两种状态一模一样，收起时只换箭头）
		const auto & entries = console->getLogEntries();
		const auto & latest = headText["latest"];
		const auto & round = headText["round"];
		if(shut && latest.isStruct() && !entries.empty())
		{
			const Point at = BattleDeskJson::point(latest["at"]);
			CanvasClipRectGuard guard(to, Rect(at.x - haloRadius, 0, latest["width"].Integer() + 2 * haloRadius, paperY));
			drawLine(to, at, WidgetLayout::font(latest["font"], FONT_SMALL), BattleDeskJson::color(latest["color"], ink), entries.back(), true);
		}
		else if((!shut || !latest.isStruct()) && owner.round > 0 && round.isStruct())
		{
			const std::string text = boost::str(boost::format(LIBRARY->generaltexth->translate("cultivation.battleDesk.queueRound")) % WidgetLayout::chineseNumber(static_cast<int>(owner.round)));
			drawLine(to, BattleDeskJson::point(round["at"]), WidgetLayout::font(round["font"], FONT_SMALL), BattleDeskJson::color(round["color"], gray), text, false);
		}
	}
	if(unread > 0)
	{
		const Point sealSize = seal->dimensions();
		const Rect h = headRect();
		const Point at = sealAt ? *sealAt : Point(x1 - 36, h.y + (paperY - h.y) / 2 + 1 - sealSize.y / 2);
		to.draw(seal, at);
		to.drawText(at + Point(sealSize.x / 2, sealSize.y / 2), FONT_TINY, sealText, ETextAlignment::CENTER, std::to_string(std::min(unread, 99)));
	}

	// 地轴（含投影）：按卷起进度取帧，轴面纹理跟着转
	const int frame = std::clamp(static_cast<int>(std::lround(std::clamp(progress, 0.0, 1.0) * rollerFrames)), 0, rollerFrames);
	if(auto image = roller->getImage(frame))
		to.draw(image, Point(0, static_cast<int>(std::lround(rollerY() - rollerCenter))));
}

void BattleLogScroll::paintSepiaInField(Canvas & fieldCanvas) const
{
	if(!backdrop || !sepia)
		return;
	const Rect area = coreRect().intersect(field);
	if(area.w <= 0 || area.h <= 0)
		return;
	// fieldCanvas 以战场左上角为原点
	const Point origin = field.topLeft();
	backdrop->paintSepia(fieldCanvas, area - origin, Point(0, 0) - origin);
}

void BattleLogScroll::paintSepiaUnder(Canvas & layer) const
{
	const Rect core = coreRect();
	if(backdrop && sepia && core.w > 0 && core.h > 0)
		backdrop->paintSepia(layer, core, Point(0, 0));
}

void BattleLogScroll::paintInField(Canvas & canvas) const
{
	paint(canvas);
}

void BattleLogScroll::showAll(Canvas & to)
{
	// GPU 合成时整个卷轴画在战场层上（见类说明）
	if(ENGINE->screenHandler().isGpuRenderingEnabled())
		return;

	const Rect core = coreRect();
	for(const auto & area : outsideField())
	{
		CanvasClipRectGuard guard(to, area);
		if(backdrop && sepia && core.h > 0)
			backdrop->paintSepia(to, core.intersect(area), Point(0, 0));
		paint(to);
	}
}

void BattleLogScroll::tick(uint32_t msPassed)
{
	// 新战报：收起时记未读；往上翻着看时保持看的那几行不动
	const size_t total = console->getLogEntries().size();
	if(total > seenEntries)
	{
		const int added = static_cast<int>(total - seenEntries);
		if(!open)
			unread += added;
		if(scrollOffset > 0)
			scrollOffset += added;
		seenEntries = total;
	}
	else if(total < seenEntries)
		seenEntries = total;

	if(animating)
	{
		animTime += msPassed;
		const double t = std::min(1.0, static_cast<double>(animTime) / animDuration);
		progress = open ? animFrom * (1 - easeOutBack(t)) : animFrom + (1 - animFrom) * easeInOut(t);
		if(t >= 1)
		{
			animating = false;
			progress = open ? 0 : 1;
		}
	}

	const double target = hovered ? hoverAlpha : baseAlpha;
	const double step = (hoverAlpha - baseAlpha) * msPassed / std::max<uint32_t>(1, hoverMs);
	if(alpha < target)
		alpha = std::min(target, alpha + std::max(step, 0.001));
	else if(alpha > target)
		alpha = std::max(target, alpha - std::max(step, 0.001));
}

void BattleLogScroll::clickPressed(const Point & cursorPosition)
{
	// “战报”两字：打开整份战报（透明战报的画心点击让给了战场，整份战报从这里开）
	if(titleHit && titleHit->isInside(cursorPosition))
	{
		if(owner.makingTurn() && !owner.openingPlaying())
			owner.windowObject->showBattleLogWindow();
		return;
	}

	if(hitsHead(cursorPosition))
	{
		toggle();
		return;
	}

	// 点画心：打开整份战报（同原版点战报栏）；透明战报的画心不拦点击，到不了这里
	if(!passThrough && owner.makingTurn() && !owner.openingPlaying())
		owner.windowObject->showBattleLogWindow();
}

void BattleLogScroll::wheelScrolled(int distance)
{
	scrollBy(distance > 0 ? 2 : -2);
}

void BattleLogScroll::hover(bool on)
{
	hovered = on;
	const auto hint = LIBRARY->generaltexth->translate("cultivation.battleDesk.logToggle");
	if(on)
		ENGINE->statusbar()->write(hint);
	else
		ENGINE->statusbar()->clearIfMatching(hint);
}

bool BattleLogScroll::receiveEvent(const Point & position, int eventType) const
{
	// 透明战报：点击、悬停只认天头（正文底下归战场），滚轮在正文上仍翻战报（战场不用滚轮）
	if(passThrough && eventType == WHEEL)
	{
		const Rect paper = paperRect();
		return hitsHead(position) || (paper.h > 0 && paper.isInside(position));
	}
	return covers(position);
}

std::string BattleLogScroll::formatLine(const MetaString & line) const
{
	// 英雄名：法术书里写的是英雄自己的文本键（地图上改过名的是另一个键），按这场两位英雄认
	const auto isHeroName = [this](const std::string & textID)
	{
		return (owner.attackingHeroInstance && owner.attackingHeroInstance->getNameTextID() == textID)
			|| (owner.defendingHeroInstance && owner.defendingHeroInstance->getNameTextID() == textID);
	};

	return line.toString(&GAME->translator(), [&](const MetaString::Insertion & insertion, const std::string & value) -> std::string
	{
		std::optional<ColorRGBA> color;
		if(insertion.number)
		{
			if(damageTemplates.count(insertion.templateID))
				color = damageColor;
			else if(healTemplates.count(insertion.templateID))
				color = healColor;
		}
		else if(boost::algorithm::starts_with(insertion.textID, "creatures.") || boost::algorithm::starts_with(insertion.textID, "hero.")
			|| insertion.textID == "core.genrltxt.42" || insertion.textID == "core.genrltxt.43" || isHeroName(insertion.textID))
			color = unitColor; // 42、43 是没点名时的“生物”
		else if(boost::algorithm::starts_with(insertion.textID, "spell."))
			color = spellColor;

		if(!color || value.empty())
			return value;
		return "{" + Colors::colorToHexString(*color) + "|" + value + "}";
	});
}

