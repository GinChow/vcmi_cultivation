/*
 * BattleDesk.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleDesk.h"

#include "BattleInterface.h"

#include "../GameEngine.h"
#include "../GameInstance.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/Colors.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"
#include "../widgets/Images.h"
#include "../widgets/MiscWidgets.h"

#include "../../lib/CStack.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"

namespace BattleDeskJson
{
Point point(const JsonNode & node)
{
	const auto & v = node.Vector();
	if(v.size() < 2)
		return Point(0, 0);
	return Point(v[0].Integer(), v[1].Integer());
}

Rect rect(const JsonNode & node)
{
	const auto & v = node.Vector();
	if(v.size() < 4)
		return Rect();
	return Rect(v[0].Integer(), v[1].Integer(), v[2].Integer(), v[3].Integer());
}

ColorRGBA color(const JsonNode & node, const ColorRGBA & fallback)
{
	const auto & v = node.Vector();
	if(v.size() < 3)
		return fallback;
	return ColorRGBA(v[0].Integer(), v[1].Integer(), v[2].Integer(), v.size() > 3 ? v[3].Integer() : 255);
}
}

void BattleDeskDraw::textLeftCentered(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text)
{
	const int height = static_cast<int>(ENGINE->renderHandler().loadFont(font)->getLineHeight());
	to.drawText(Point(leftCenter.x, leftCenter.y - height / 2), font, color, ETextAlignment::TOPLEFT, text);
}

void BattleDeskDraw::richTextLeftCentered(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text)
{
	const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
	const int top = leftCenter.y - static_cast<int>(fontPtr->getLineHeight()) / 2;
	int x = leftCenter.x;

	const auto drawPiece = [&](const std::string & piece, const ColorRGBA & pieceColor)
	{
		if(piece.empty())
			return;
		to.drawText(Point(x, top), font, pieceColor, ETextAlignment::TOPLEFT, piece);
		x += static_cast<int>(fontPtr->getStringWidth(piece));
	};

	size_t at = 0;
	while(at < text.size())
	{
		const size_t open = text.find('{', at);
		drawPiece(text.substr(at, (open == std::string::npos ? text.size() : open) - at), color);
		if(open == std::string::npos)
			break;

		const size_t close = text.find('}', open + 1);
		const size_t innerEnd = close == std::string::npos ? text.size() : close;
		std::string inner = text.substr(open + 1, innerEnd - open - 1);
		ColorRGBA innerColor = color;
		const size_t bar = inner.find('|');
		if(bar != std::string::npos)
		{
			if(const auto parsed = Colors::parseColor(inner.substr(0, bar)))
			{
				innerColor = *parsed;
				inner = inner.substr(bar + 1);
			}
		}
		drawPiece(inner, innerColor);
		at = close == std::string::npos ? text.size() : close + 1;
	}
}

namespace
{
std::string deskText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("cultivation.battleDesk." + key);
}

/// 把 source 里 [s0, s0 + sw) 映射到 [t0, t0 + tw)：屏幕留的边 tw 不比图上的边 sw 宽时从靠战场一侧（nearEnd 为 true 表示近端在 s0 + sw）裁，宽时拉伸
void mapEdge(int s0, int sw, int t0, int tw, bool nearEnd, int & outS0, int & outSw)
{
	if(tw <= sw)
	{
		outS0 = nearEnd ? s0 + sw - tw : s0;
		outSw = tw;
	}
	else
	{
		outS0 = s0;
		outSw = sw;
	}
}
}

BattleDeskBackdrop::BattleDeskBackdrop(const JsonNode & wide, const ImagePath & fallbackTexture, const Rect & field, const Point & screen)
{
	texture = ENGINE->renderHandler().loadImage(fallbackTexture, EImageBlitMode::OPAQUE);

	if(wide.isNull())
		return;

	widePath = ImagePath::fromJson(wide["image"]);
	sepiaPath = ImagePath::fromJson(wide["sepia"]);
	const auto wideImage = ENGINE->renderHandler().loadImage(widePath, EImageBlitMode::OPAQUE);
	if(!wideImage)
		return;
	wideSize = wideImage->dimensions();
	if(!sepiaPath.empty())
	{
		const auto sepiaImage = ENGINE->renderHandler().loadImage(sepiaPath, EImageBlitMode::OPAQUE);
		sepiaWidth = sepiaImage ? sepiaImage->dimensions().x : 0;
	}

	const Point at = BattleDeskJson::point(wide["fieldAt"]);
	const int ax = at.x;
	const int ay = at.y;

	// 列：左边、战场、右边；行：上边、战场那一行（再往下是书案）
	struct Span
	{
		int s0, sw, t0, tw;
	};
	std::vector<Span> columns;
	std::vector<Span> rows;

	if(field.x > 0)
	{
		Span s{0, 0, 0, field.x};
		mapEdge(0, ax, 0, field.x, true, s.s0, s.sw);
		columns.push_back(s);
	}
	columns.push_back(Span{ax, field.w, field.x, field.w});
	const int right = screen.x - field.right();
	if(right > 0)
	{
		Span s{0, 0, field.right(), right};
		mapEdge(ax + field.w, wideSize.x - ax - field.w, field.right(), right, false, s.s0, s.sw);
		columns.push_back(s);
	}

	if(field.y > 0)
	{
		Span s{0, 0, 0, field.y};
		mapEdge(0, ay, 0, field.y, true, s.s0, s.sw);
		rows.push_back(s);
	}
	rows.push_back(Span{ay, field.h, field.y, field.h});

	for(const auto & c : columns)
	{
		for(const auto & r : rows)
		{
			if(c.sw <= 0 || r.sw <= 0)
				continue;
			const Piece piece{Rect(c.s0, r.s0, c.sw, r.sw), Rect(c.t0, r.t0, c.tw, r.tw)};
			// 战场那块底图不画（战场自己画），去色版要画：卷轴画心有一部分压在战场上
			sepiaPieces.push_back(piece);
			if(c.t0 != field.x || r.t0 != field.y)
				pieces.push_back(piece);
		}
	}
}

BattleDeskBackdrop::~BattleDeskBackdrop() = default;

void BattleDeskBackdrop::ensureCanvases() const
{
	const bool gpu = ENGINE->screenHandler().isGpuRenderingEnabled();
	if(wideCanvas && canvasOnGpu == gpu)
		return;

	canvasOnGpu = gpu;
	wideCanvas = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(wideSize));
	wideCanvas->draw(ENGINE->renderHandler().loadImage(widePath, EImageBlitMode::OPAQUE), Point(0, 0));

	sepiaCanvas.reset();
	if(sepiaWidth > 0)
	{
		sepiaCanvas = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(Point(sepiaWidth, wideSize.y)));
		sepiaCanvas->draw(ENGINE->renderHandler().loadImage(sepiaPath, EImageBlitMode::OPAQUE), Point(0, 0));
	}
}

void BattleDeskBackdrop::paintPieces(Canvas & to, const std::vector<Piece> & list, const Canvas & source, int sourceWidth, const Rect & clip, const Point & shift) const
{
	CanvasClipRectGuard guard(to, clip);
	for(const auto & piece : list)
	{
		Rect src = piece.source;
		Rect dst = piece.target + shift;
		if(src.x >= sourceWidth)
			continue;
		if(src.right() > sourceWidth)
		{
			// 去色版只有左边一条：按比例截掉右边
			const int keep = sourceWidth - src.x;
			dst.w = (dst.w * keep + src.w - 1) / src.w;
			src.w = keep;
		}
		if(!dst.intersectionTest(clip))
			continue;

		if(source.isRenderTarget())
			to.drawScaled(Canvas(source, src), dst.topLeft(), dst.dimensions(), true);
		else
		{
			// 软件表面的缩放拷贝不认子区域，只按原大贴（屏幕比图宽时边上会露出底纹）
			const auto image = ENGINE->renderHandler().loadImage(&source == sepiaCanvas.get() ? sepiaPath : widePath, EImageBlitMode::OPAQUE);
			to.draw(image, dst.topLeft(), Rect(src.topLeft(), Point(std::min(src.w, dst.w), std::min(src.h, dst.h))));
		}
	}
}

void BattleDeskBackdrop::paint(Canvas & to, const Rect & clip) const
{
	if(!hasWide() || !ENGINE->screenHandler().isGpuRenderingEnabled())
	{
		Canvas area(to, clip);
		area.fillTexture(texture);
	}
	if(!hasWide())
		return;

	ensureCanvases();
	paintPieces(to, pieces, *wideCanvas, wideSize.x, clip, Point(0, 0));
}

void BattleDeskBackdrop::paintSepia(Canvas & to, const Rect & clip, const Point & shift) const
{
	if(!hasSepia() || clip.w <= 0 || clip.h <= 0)
		return;

	ensureCanvases();
	if(sepiaCanvas)
		paintPieces(to, sepiaPieces, *sepiaCanvas, sepiaWidth, clip, shift);
}

BattleDesk::BattleDesk(BattleInterface & owner, const JsonNode & config)
	: CIntObject(TIME)
	, owner(owner)
	, config(config)
{
	OBJECT_CONSTRUCTION;

	const Point screen = ENGINE->screenDimensions();
	const int height = config["height"].Integer();
	pos = Rect(0, screen.y - height, screen.x, height);

	const auto load = [](const JsonNode & path)
	{
		return ENGINE->renderHandler().loadImage(ImagePath::fromJson(path), EImageBlitMode::COLORKEY);
	};
	paper = ENGINE->renderHandler().loadImage(ImagePath::fromJson(config["paper"]), EImageBlitMode::OPAQUE);
	bandTop = load(config["bandTop"]);
	bandBottom = load(config["bandBottom"]);
	divider = load(config["divider"]);

	const auto & heroConfig = config["hero"];
	const auto & center = config["center"];
	const auto & rightConfig = config["right"];
	barTrack = load(heroConfig["barTrack"]);
	barHp = load(heroConfig["barHp"]);
	barMana = load(heroConfig["barMana"]);
	artifactSlot = ENGINE->renderHandler().loadImage(AnimationPath::fromJson(center["slotImage"]), 2, 0, EImageBlitMode::COLORKEY);

	leftWidth = heroConfig["width"].Integer();
	rightWidth = rightConfig["width"].Integer();

	// 中段：先保功法格，放不下就先去掉法宝格，再减功法格
	const Rect slots = BattleDeskJson::rect(center["slots"]);
	const int pitch = center["pitch"].Integer();
	const int trailing = pitch - slots.w;
	const int available = pos.w - leftWidth - rightWidth;
	const int maxSpells = center["spellSlots"].Integer();
	const int maxArtifacts = center["artifactSlots"].Integer();
	const int artifactGap = center["artifactGap"].Integer();
	spellSlots = std::clamp((available - slots.x + trailing) / pitch, 0, maxSpells);
	const int afterSpells = available - slots.x - spellSlots * pitch;
	artifactSlots = spellSlots == maxSpells ? std::clamp((afterSpells - artifactGap + trailing) / pitch, 0, maxArtifacts) : 0;
	const int centerWidth = slots.x + spellSlots * pitch + (artifactSlots > 0 ? artifactGap + artifactSlots * pitch : 0) - trailing;
	centerX = leftWidth + std::max(0, (available - centerWidth) / 2);

	hero = owner.getBattle()->battleGetMyHero();

	// 修士卡：头像先画、框后盖（框中间挖空），两者都探出案沿
	const Rect portraitRect = BattleDeskJson::rect(heroConfig["portrait"]);
	const Rect frameRect = BattleDeskJson::rect(heroConfig["portraitFrame"]);
	portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), hero ? hero->getIconIndex() : 0, portraitRect);
	portrait->visible = hero != nullptr;
	portraitFrame = std::make_shared<CPicture>(ImagePath::fromJson(heroConfig["frameImage"]), frameRect.topLeft());

	// 道心、气运小印：位置在 layoutStats 里按攻防法识一行的宽度定
	sealMorale = std::make_shared<CAnimImage>(AnimationPath::fromJson(heroConfig["sealMorale"]), 0);
	sealLuck = std::make_shared<CAnimImage>(AnimationPath::fromJson(heroConfig["sealLuck"]), 0);
	moraleArea = std::make_shared<CHoverableArea>();
	luckArea = std::make_shared<CHoverableArea>();

	const int textX = heroConfig["textX"].Integer();
	const Point bar = BattleDeskJson::point(heroConfig["bar"]);
	hpArea = std::make_shared<CHoverableArea>();
	hpArea->pos = Rect(pos.x + textX, pos.y + heroConfig["hpY"].Integer(), bar.x, bar.y);
	manaArea = std::make_shared<CHoverableArea>();
	manaArea->pos = Rect(pos.x + textX, pos.y + heroConfig["manaY"].Integer(), bar.x, bar.y);

	for(int i = 0; i < artifactSlots; i++)
	{
		auto area = std::make_shared<CHoverableArea>();
		area->pos = Rect(pos.x + centerX + slots.x + spellSlots * pitch + artifactGap + i * pitch, pos.y + slots.y, slots.w, slots.h);
		area->hoverText = deskText("artifactSoon");
		artifactAreas.push_back(area);
	}

	state = readHeroState();
	applyHeroState();
}

Point BattleDesk::bookPosition() const
{
	const Rect book = BattleDeskJson::rect(config["center"]["book"]);
	return pos.topLeft() + Point(centerX + book.x, book.y);
}

Point BattleDesk::spellSlotsPosition() const
{
	const Rect slots = BattleDeskJson::rect(config["center"]["slots"]);
	return pos.topLeft() + Point(centerX + slots.x, slots.y);
}

Point BattleDesk::actionKeysPosition() const
{
	const auto & right = config["right"];
	return Point(pos.right() - rightWidth + right["keysX"].Integer(), pos.y + right["rowsY"].Vector().at(0).Integer());
}

Point BattleDesk::systemKeysPosition() const
{
	const auto & right = config["right"];
	return Point(pos.right() - rightWidth + right["keysX"].Integer(), pos.y + right["rowsY"].Vector().at(1).Integer());
}

Point BattleDesk::longKeyPosition(int row) const
{
	const auto & right = config["right"];
	return Point(pos.right() - rightWidth + right["long"].Vector().at(0).Integer(), pos.y + right["rowsY"].Vector().at(row).Integer());
}

Rect BattleDesk::statusArea() const
{
	const auto & center = config["center"];
	const Rect slots = BattleDeskJson::rect(center["slots"]);
	const int top = slots.bottom() + 2;
	const int labelY = center["labelY"].Integer();
	const int width = pos.w - leftWidth - rightWidth - 16;
	return Rect(pos.x + leftWidth + 8, pos.y + top, width, 2 * (labelY - top));
}

Rect BattleDesk::portraitArea() const
{
	const Rect frame = BattleDeskJson::rect(config["hero"]["portraitFrame"]);
	return Rect(pos.x + frame.x, pos.y + frame.y, frame.w, -frame.y);
}

BattleDesk::HeroState BattleDesk::readHeroState() const
{
	HeroState result;
	if(!hero)
		return result;

	result.name = GAME->translator().translate(hero->getNameTextID());
	if(hero->getHeroClass())
		result.className = hero->getHeroClass()->getNameTranslated();

	InfoAboutHero info;
	info.initFromHero(hero, InfoAboutHero::EInfoLevel::INBATTLE);
	if(info.details)
	{
		result.mana = info.details->mana;
		result.manaMax = info.details->manaLimit;
		for(size_t i = 0; i < result.stats.size() && i < info.details->primskills.size(); i++)
			result.stats[i] = info.details->primskills[i];
		result.morale = info.details->morale;
		result.luck = info.details->luck;
	}

	// 气血取肉身（主将在场上的那个兵）
	const auto side = owner.getBattle()->battleGetMySide();
	for(const auto * unit : owner.getBattle()->battleGetAllStacks())
	{
		if(unit->unitSide() == side && unit->unitSlot() == SlotID::COMMANDER_SLOT_PLACEHOLDER && !unit->isClone())
		{
			result.hasBody = true;
			result.hp = unit->alive() ? unit->getAvailableHealth() : 0;
			result.hpMax = unit->getTotalHealth();
			break;
		}
	}
	return result;
}

void BattleDesk::applyHeroState()
{
	const auto sealFrame = [](int value)
	{
		return value > 0 ? 1 : (value < 0 ? 2 : 0);
	};
	layoutStats();
	sealMorale->setFrame(sealFrame(state.morale));
	sealLuck->setFrame(sealFrame(state.luck));
	sealMorale->visible = hero != nullptr;
	sealLuck->visible = hero != nullptr;
	moraleArea->hoverText = boost::str(boost::format(deskText("morale")) % state.morale);
	luckArea->hoverText = boost::str(boost::format(deskText("luck")) % state.luck);
	hpArea->hoverText = state.hasBody ? boost::str(boost::format(deskText("hp")) % state.hp % state.hpMax) : "";
	manaArea->hoverText = boost::str(boost::format(deskText("mana")) % state.mana % state.manaMax);
}

void BattleDesk::layoutStats()
{
	const auto & heroConfig = config["hero"];
	const auto & font = ENGINE->renderHandler().loadFont(FONT_SMALL);
	const Point statGaps = BattleDeskJson::point(heroConfig["statGaps"]);   // 名与数、两组之间
	const Point sealGaps = BattleDeskJson::point(heroConfig["sealGaps"]);   // 字与小印、两印之间
	static const std::array<std::string, 4> names = {"attack", "defence", "power", "knowledge"};

	std::array<std::string, 8> parts;
	int textWidth = 0;
	for(size_t i = 0; i < names.size(); i++)
	{
		parts[2 * i] = deskText(names[i]);
		parts[2 * i + 1] = std::to_string(state.stats[i]);
		textWidth += static_cast<int>(font->getStringWidth(parts[2 * i]) + font->getStringWidth(parts[2 * i + 1]));
	}

	// 一行连两枚小印要放进修士卡（再往右是段间竖线）：放不下先收紧两组之间的间隔，最少 3；还放不下（数值很大）小印压一点字
	const int textX = heroConfig["textX"].Integer();
	const int seal = heroConfig["seal"].Integer();
	const int sealsWidth = sealGaps.x + 2 * seal + sealGaps.y;
	const int rightLimit = leftWidth - 6;
	const int pairs = static_cast<int>(names.size());
	int pairGap = statGaps.y;
	if(textX + textWidth + pairs * statGaps.x + (pairs - 1) * pairGap + sealsWidth > rightLimit)
		pairGap = std::max(3, (rightLimit - sealsWidth - textX - textWidth - pairs * statGaps.x) / (pairs - 1));

	statTexts.clear();
	int x = textX;
	for(size_t i = 0; i < parts.size(); i++)
	{
		if(i > 0)
			x += (i % 2) ? statGaps.x : pairGap;
		statTexts.emplace_back(x, parts[i]);
		x += static_cast<int>(font->getStringWidth(parts[i]));
	}

	const int statsY = heroConfig["statsY"].Integer();
	const int sealLeft = std::min(x + sealGaps.x, rightLimit - 2 * seal - sealGaps.y);
	const Point morale = pos.topLeft() + Point(sealLeft, statsY - seal / 2);
	const Point luck = morale + Point(seal + sealGaps.y, 0);
	sealMorale->moveTo(morale);
	sealLuck->moveTo(luck);
	moraleArea->pos = Rect(morale, Point(seal, seal));
	luckArea->pos = Rect(luck, Point(seal, seal));
}

void BattleDesk::tick(uint32_t msPassed)
{
	// 数值来自加成系统，每帧算一遍偏贵，四分之一秒看一次
	static constexpr uint32_t refreshMs = 250;
	sinceRefresh += msPassed;
	if(sinceRefresh < refreshMs)
		return;
	refresh();
}

void BattleDesk::refresh()
{
	sinceRefresh = 0;

	// 热座对战：当前操作的一方换了，修士卡换人
	const auto * current = owner.getBattle()->battleGetMyHero();
	const bool heroChanged = current != hero;
	if(heroChanged)
	{
		hero = current;
		if(hero)
			portrait->setFrame(hero->getIconIndex());
		portrait->visible = hero != nullptr;
	}

	auto fresh = readHeroState();
	if(!heroChanged && fresh == state)
		return;
	state = std::move(fresh);
	applyHeroState();
}

void BattleDesk::drawBar(Canvas & to, const Point & at, const std::shared_ptr<IImage> & fill, int64_t value, int64_t maximum, const std::string & text) const
{
	const Point size = barTrack->dimensions();
	to.draw(barTrack, at);
	if(maximum > 0 && value > 0)
	{
		const int width = static_cast<int>(std::clamp<int64_t>(value * size.x / maximum, 1, size.x));
		to.draw(fill, at, Rect(0, 0, width, size.y));
	}
	const auto color = BattleDeskJson::color(config["hero"]["colors"]["barText"], ColorRGBA(250, 240, 220));
	to.drawText(at + Point(size.x / 2, size.y / 2), FONT_TINY, color, ETextAlignment::CENTER, text);
}

void BattleDesk::showAll(Canvas & to)
{
	// 纸：平铺宣纸黄
	const Point tile = paper->dimensions();
	for(int x = 0; x < pos.w; x += tile.x)
		to.draw(paper, Point(pos.x + x, pos.y), Rect(0, 0, std::min(tile.x, pos.w - x), std::min(tile.y, pos.h)));

	// 上沿织锦带（带投影）、下沿细带
	const Point top = bandTop->dimensions();
	for(int x = 0; x < pos.w; x += top.x)
		to.draw(bandTop, Point(pos.x + x, pos.y), Rect(0, 0, std::min(top.x, pos.w - x), top.y));
	const Point bottom = bandBottom->dimensions();
	for(int x = 0; x < pos.w; x += bottom.x)
		to.draw(bandBottom, Point(pos.x + x, pos.bottom() - bottom.y), Rect(0, 0, std::min(bottom.x, pos.w - x), bottom.y));

	// 段间竖线：在两条带之间上下居中
	const int dividerHeight = config["dividerHeight"].Integer();
	const int bandTopHeight = 8;
	const int dividerY = pos.y + bandTopHeight + (pos.h - bandTopHeight - bottom.y - dividerHeight) / 2;
	const int dividerHalf = divider->dimensions().x / 2;
	to.draw(divider, Point(pos.x + leftWidth - dividerHalf, dividerY));
	to.draw(divider, Point(pos.right() - rightWidth - dividerHalf, dividerY));

	// 修士卡文字与两条
	const auto & heroConfig = config["hero"];
	const auto & colors = heroConfig["colors"];
	const int textX = pos.x + heroConfig["textX"].Integer();
	if(hero)
	{
		const int nameY = pos.y + heroConfig["nameY"].Integer();
		BattleDeskDraw::textLeftCentered(to, Point(textX, nameY), FONT_MEDIUM, BattleDeskJson::color(colors["name"], ColorRGBA(42, 38, 32)), state.name);
		const int nameWidth = ENGINE->renderHandler().loadFont(FONT_MEDIUM)->getStringWidth(state.name);
		BattleDeskDraw::textLeftCentered(to, Point(textX + nameWidth + 8, nameY + 1), FONT_SMALL, BattleDeskJson::color(colors["class"], ColorRGBA(112, 104, 90)), state.className);

		if(state.hasBody)
			drawBar(to, Point(textX, pos.y + heroConfig["hpY"].Integer()), barHp, state.hp, state.hpMax, boost::str(boost::format(deskText("hp")) % state.hp % state.hpMax));
		else
			to.draw(barTrack, Point(textX, pos.y + heroConfig["hpY"].Integer()));
		drawBar(to, Point(textX, pos.y + heroConfig["manaY"].Integer()), barMana, state.mana, state.manaMax, boost::str(boost::format(deskText("mana")) % state.mana % state.manaMax));

		const auto statsColor = BattleDeskJson::color(colors["stats"], ColorRGBA(60, 50, 40));
		const int statsY = pos.y + heroConfig["statsY"].Integer();
		for(const auto & [x, text] : statTexts)
			BattleDeskDraw::textLeftCentered(to, Point(pos.x + x, statsY), FONT_SMALL, statsColor, text);
	}

	// 中段：法宝占位格（禁用帧），段名（悬停说明占这一行时不画）
	const auto & center = config["center"];
	const Rect slots = BattleDeskJson::rect(center["slots"]);
	const int pitch = center["pitch"].Integer();
	const int artifactX = pos.x + centerX + slots.x + spellSlots * pitch + center["artifactGap"].Integer();
	for(int i = 0; i < artifactSlots; i++)
		to.draw(artifactSlot, Point(artifactX + i * pitch, pos.y + slots.y));

	if(!statusShown || !statusShown())
	{
		const auto labelColor = BattleDeskJson::color(center["colors"]["label"], ColorRGBA(112, 92, 64));
		const int labelY = pos.y + center["labelY"].Integer();
		const Rect book = BattleDeskJson::rect(center["book"]);
		to.drawText(Point(pos.x + centerX + book.x + book.w / 2, labelY), FONT_SMALL, labelColor, ETextAlignment::CENTER, deskText("book"));
		if(spellSlots > 0)
		{
			const int spellsWidth = spellSlots * pitch - (pitch - slots.w);
			to.drawText(Point(pos.x + centerX + slots.x + spellsWidth / 2, labelY), FONT_SMALL, labelColor, ETextAlignment::CENTER, deskText("spells"));
		}
		if(artifactSlots > 0)
		{
			const int artifactsWidth = artifactSlots * pitch - (pitch - slots.w);
			to.drawText(Point(artifactX + artifactsWidth / 2, labelY), FONT_SMALL, labelColor, ETextAlignment::CENTER, deskText("artifacts"));
		}
	}

	CIntObject::showAll(to);
}
