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
#include "../windows/cultivation/CultivationWindows.h"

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
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../adventureMap/InkHud.h"
#include "../widgets/CComponent.h"
#include "../windows/InfoWindows.h"
#include "../windows/InkTownWidgets.h"

#include "../../lib/CSkillHandler.h"
#include "../../lib/CStack.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"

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
	// 数组 [r, g, b(, a)] 或 "#RRGGBB(AA)" 都认（水墨布局写十六进制）
	return WidgetLayout::color(node, fallback);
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

/// 配置里的说明文字：写的是翻译键（含“.”且没有中文）就查表，直接写中文就原样用（两侧布局的试看配置直接写字，2026-12-21）
std::string configText(const JsonNode & node)
{
	const std::string & text = node.String();
	const bool key = text.find('.') != std::string::npos && std::all_of(text.begin(), text.end(), [](char c){ return static_cast<unsigned char>(c) < 0x80; });
	return key ? LIBRARY->generaltexth->translate(text) : text;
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
	texturePath = fallbackTexture;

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
		if(!texture)
			texture = ENGINE->renderHandler().loadImage(texturePath, EImageBlitMode::OPAQUE);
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
	// 两侧布局（2026-12-21）：没有底栏书案，本控件是左栏，desk.side 是它在屏幕上的框
	sides = config["layout"].String() == "sides";
	if(sides)
		pos = BattleDeskJson::rect(config["side"]);
	heroCard = !sides || config["hero"].isStruct();

	const auto load = [](const JsonNode & path) -> std::shared_ptr<IImage>
	{
		if(!path.isString())
			return nullptr;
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
	if(center["slotImage"].isString())
		artifactSlot = ENGINE->renderHandler().loadImage(AnimationPath::fromJson(center["slotImage"]), 2, 0, EImageBlitMode::COLORKEY);
	// 水墨书案：法宝空格各一张（格框 + 左上角 Q / W / E）
	for(const auto & path : center["artifactImages"].Vector())
		artifactImages.push_back(load(path));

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
	if(sides)
	{
		// 两侧布局：格数照配置（功法 4、法宝 3），位置都按左栏原点写死，不再按屏宽挤
		spellSlots = std::max(0, maxSpells);
		artifactSlots = std::max(0, maxArtifacts);
		centerX = 0;
	}
	else
	{
		spellSlots = std::clamp((available - slots.x + trailing) / pitch, 0, maxSpells);
		const int afterSpells = available - slots.x - spellSlots * pitch;
		artifactSlots = spellSlots == maxSpells ? std::clamp((afterSpells - artifactGap + trailing) / pitch, 0, maxArtifacts) : 0;
		const int centerWidth = slots.x + spellSlots * pitch + (artifactSlots > 0 ? artifactGap + artifactSlots * pitch : 0) - trailing;
		centerX = leftWidth + std::max(0, (available - centerWidth) / 2);
	}

	if(center["captions"]["line"].isString())
		captionLine = load(center["captions"]["line"]);
	if(heroCard)
		buildHeroCard();

	for(int i = 0; i < artifactSlots; i++)
	{
		auto area = std::make_shared<CHoverableArea>();
		if(sides)
		{
			const Point size = BattleDeskJson::point(center["artifactSize"]);
			area->pos = Rect(pos.topLeft() + BattleDeskJson::point(center["artifactRow"]) + Point(i * center["artifactPitch"].Integer(), 0), size);
		}
		else
			area->pos = Rect(pos.x + centerX + slots.x + spellSlots * pitch + artifactGap + i * pitch, pos.y + slots.y, slots.w, slots.h);
		area->hoverText = deskText("artifactSoon");
		artifactAreas.push_back(area);
	}

	if(sides)
	{
		// 栏底淡晕（屏幕坐标）、“心法”“法宝”段名条（左栏坐标）、修士卡文字描边
		for(const auto & wash : config["wash"].Vector())
			washes.push_back({load(wash["image"]), WidgetLayout::point(wash, Point())});
		for(const auto & caption : center["sideCaptions"].Vector())
			sideCaptions.push_back({load(caption["image"]), pos.topLeft() + WidgetLayout::point(caption, Point())});
		if(!heroConfig["halo"].isNull())
			textHalo = BattleDeskJson::color(heroConfig["halo"], ColorRGBA(0, 0, 0));
		buildPassives();
	}

	if(heroCard)
	{
		state = readHeroState();
		applyHeroState();
	}
}

void BattleDesk::buildHeroCard()
{
	OBJECT_CONSTRUCTION;
	const auto & heroConfig = config["hero"];

	hero = owner.getBattle()->battleGetMyHero();

	// 修士卡：头像先画、框后盖（框中间挖空），两者都探出案沿
	const Rect portraitRect = BattleDeskJson::rect(heroConfig["portrait"]);
	const Rect frameRect = BattleDeskJson::rect(heroConfig["portraitFrame"]);
	portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), hero ? hero->getIconIndex() : 0, portraitRect);
	portrait->visible = hero != nullptr;
	if(heroConfig["faceDir"].isString())
	{
		portrait->visible = false;
		buildInkPortrait();
	}
	else
		portraitFrame = std::make_shared<CPicture>(ImagePath::fromJson(heroConfig["frameImage"]), frameRect.topLeft());
	heroDecor = InkHud::Sprite::read(heroConfig["decor"]).create();
	if(heroConfig["tag"]["image"].isString())
		tagImage = ENGINE->renderHandler().loadImage(ImagePath::fromJson(heroConfig["tag"]["image"]), EImageBlitMode::COLORKEY);

	// 道心、气运小印：位置在 layoutStats 里按攻防法识一行的宽度定
	sealMorale = std::make_shared<CAnimImage>(AnimationPath::fromJson(heroConfig["sealMorale"]), 0);
	sealLuck = std::make_shared<CAnimImage>(AnimationPath::fromJson(heroConfig["sealLuck"]), 0);
	moraleArea = std::make_shared<CHoverableArea>();
	luckArea = std::make_shared<CHoverableArea>();

	const int textX = heroConfig["textX"].Integer();
	const Point bar = BattleDeskJson::point(heroConfig["bar"]);
	const int barX = textX + heroConfig["barX"].Integer();
	hpArea = std::make_shared<CHoverableArea>();
	hpArea->pos = Rect(pos.x + barX, pos.y + heroConfig["hpY"].Integer(), bar.x, bar.y);
	manaArea = std::make_shared<CHoverableArea>();
	manaArea->pos = Rect(pos.x + barX, pos.y + heroConfig["manaY"].Integer(), bar.x, bar.y);
}

void BattleDesk::buildPassives()
{
	OBJECT_CONSTRUCTION;
	passiveParts.clear();
	const auto & node = config["center"]["passives"];
	if(!sides || !node.isStruct())
		return;

	// 心法格（被动功法）：按解锁表排位（同修士窗口的被动格），已领悟的圆裁图标 + 泥金八角框，未领悟暗框，多出来的格空着
	const auto slots = CultivationUI::techniqueSlots(hero);
	const Point origin = WidgetLayout::point(node, Point());
	const Point size = BattleDeskJson::point(node["size"]);
	const Rect iconRect = BattleDeskJson::rect(node["icon"]);
	const int pitch = node["pitch"].Integer();
	const int count = node["count"].Integer();
	for(int i = 0; i < count; i++)
	{
		const Point at = origin + Point(i * pitch, 0);
		const bool exists = i < static_cast<int>(slots.passive.size()) && slots.passive[i].skill != SecondarySkill::NONE;
		const bool learned = exists && slots.passive[i].learned;
		if(learned)
		{
			auto icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SECSK82"), slots.passive[i].skill.toSkill()->getIconIndex(0), 0, EImageBlitMode::COLORKEY);
			passiveParts.push_back(std::make_shared<CCoverImage>(icon, Rect(at + iconRect.topLeft(), iconRect.dimensions()), true));
		}
		passiveParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(learned ? node["frame"] : node["frameLocked"]), at));
		// 未领悟：格里写解锁境界（同修士窗口的“金丹领悟”格），passives.lockedText 给字体、颜色
		if(exists && !learned && node["lockedText"].isStruct())
		{
			const auto & lockedText = node["lockedText"];
			passiveParts.push_back(std::make_shared<CLabel>(at.x + size.x / 2, at.y + size.y / 2, WidgetLayout::font(lockedText["font"], FONT_SMALL), ETextAlignment::CENTER,
				WidgetLayout::color(lockedText["color"], Colors::WHITE), CultivationUI::realmName(slots.passive[i].realm)));
		}

		if(!exists)
		{
			passiveParts.push_back(std::make_shared<CInkHotspot>(Rect(at, size), nullptr, nullptr, configText(node["emptyHint"])));
			continue;
		}
		const SecondarySkill skill = slots.passive[i].skill;
		std::string hint = skill.toSkill()->getNameTranslated();
		std::string popup = skill.toSkill()->getDescriptionTranslated(MasteryLevel::BASIC);
		if(!learned)
		{
			const std::string realm = CultivationUI::realmName(slots.passive[i].realm);
			hint += boost::str(boost::format(configText(node["lockedHint"])) % realm);
			popup += "\n\n" + boost::str(boost::format(configText(node["lockedHint"])) % realm);
		}
		passiveParts.push_back(std::make_shared<CInkHotspot>(Rect(at, size), nullptr, [skill, popup]()
		{
			CRClickPopup::createAndPush(popup, std::make_shared<CComponent>(ComponentType::SEC_SKILL, skill, MasteryLevel::BASIC));
		}, hint));
	}
}

void BattleDesk::buildInkPortrait()
{
	OBJECT_CONSTRUCTION;
	// 按画的先后重建：垫底墨圆 → 圆头像 → 外环（frameImage）→ 等级章与等级
	const auto & heroConfig = config["hero"];
	inkUnder.reset();
	inkFace.reset();
	portraitFrame.reset();
	inkLevelDisk.reset();
	inkLevel.reset();
	if(!hero)
		return;

	inkUnder = InkHud::Sprite::read(heroConfig["under"]).create();
	const Rect portraitRect = BattleDeskJson::rect(heroConfig["portrait"]);
	auto face = InkHud::loadRoundFace(heroConfig["faceDir"].String(), hero);
	const bool roundImage = face != nullptr;
	if(!face)
		face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY);
	inkFace = std::make_shared<CCoverImage>(face, portraitRect, !roundImage);
	portraitFrame = std::make_shared<CPicture>(ImagePath::fromJson(heroConfig["frameImage"]), BattleDeskJson::rect(heroConfig["portraitFrame"]).topLeft());

	const auto & level = heroConfig["level"];
	if(level.isStruct())
	{
		inkLevelDisk = InkHud::Sprite::read(level).create();
		const Point disk = inkLevelDisk ? inkLevelDisk->pos.dimensions() : Point();
		const Point at = WidgetLayout::point(level, Point()) + disk / 2;
		inkLevel = std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(level["font"], FONT_TINY), ETextAlignment::CENTER,
			WidgetLayout::color(level["color"], Colors::WHITE), CultivationUI::realmShort(hero)); // 修士写境界首字（P5）
	}
}

Point BattleDesk::rightPanelPosition() const
{
	// 两侧布局：右下角一块（right.width × right.height），四枚圆章按它摆；right.anchor 为 "left" 时放左下角
	if(sides)
	{
		const Point screen = ENGINE->screenDimensions();
		const int x = config["right"]["anchor"].String() == "left" ? 0 : screen.x - rightWidth;
		return Point(x, screen.y - config["right"]["height"].Integer());
	}
	return Point(pos.right() - rightWidth, pos.y);
}

int BattleDesk::queueBottom() const
{
	const int screenBottom = ENGINE->screenDimensions().y;
	if(!sides)
		return screenBottom - config["height"].Integer();
	if(config["right"]["anchor"].String() == "left")
		return screenBottom - config["queue"]["bottom"].Integer();
	return rightPanelPosition().y;
}

void BattleDesk::paintOnLayer(Canvas & to) const
{
	for(const auto & wash : washes)
		to.draw(wash.image, wash.at);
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

Rect BattleDesk::statusArea() const
{
	// 两侧布局：悬停说明在左栏最下面（desk.status，左栏坐标）
	if(sides)
		return BattleDeskJson::rect(config["status"]) + pos.topLeft();
	const auto & center = config["center"];
	const Rect slots = BattleDeskJson::rect(center["slots"]);
	const int top = slots.bottom() + 2;
	const int labelY = center["labelY"].Integer();
	const int width = pos.w - leftWidth - rightWidth - 16;
	return Rect(pos.x + leftWidth + 8, pos.y + top, width, 2 * (labelY - top));
}

Rect BattleDesk::portraitArea() const
{
	if(sides)
		return Rect(); // 左栏不压格子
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
	// 水墨书案不放道心、气运小印（hero.seal 为 0）
	const bool seals = hero != nullptr && config["hero"]["seal"].Integer() > 0;
	sealMorale->visible = seals;
	sealLuck->visible = seals;
	moraleArea->hoverText = boost::str(boost::format(deskText("morale")) % state.morale);
	luckArea->hoverText = boost::str(boost::format(deskText("luck")) % state.luck);
	hpArea->hoverText = state.hasBody ? boost::str(boost::format(deskText("hp")) % state.hp % state.hpMax) : "";
	manaArea->hoverText = boost::str(boost::format(deskText("mana")) % state.mana % state.manaMax);
}

void BattleDesk::layoutStats()
{
	const auto & heroConfig = config["hero"];
	const auto & font = ENGINE->renderHandler().loadFont(WidgetLayout::font(heroConfig["statsFont"], FONT_SMALL));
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
	// 两侧布局四维写在头像下面一整行（hero.statsX），不跟名字对齐
	const int textX = heroConfig["statsX"].isNumber() ? static_cast<int>(heroConfig["statsX"].Integer()) : static_cast<int>(heroConfig["textX"].Integer());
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
	if(!heroCard)
		return;

	// 热座对战：当前操作的一方换了，修士卡换人
	const auto * current = owner.getBattle()->battleGetMyHero();
	const bool heroChanged = current != hero;
	if(heroChanged)
	{
		hero = current;
		if(hero)
			portrait->setFrame(hero->getIconIndex());
		portrait->visible = hero != nullptr && !config["hero"]["faceDir"].isString();
		if(config["hero"]["faceDir"].isString())
			buildInkPortrait();
		buildPassives();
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

void BattleDesk::drawBarValue(Canvas & to, const Point & at, int64_t value, int64_t maximum) const
{
	const auto & node = config["hero"]["value"];
	const EFonts font = WidgetLayout::font(node["font"], FONT_SMALL);
	const auto group = [](int64_t number)
	{
		std::string digits = std::to_string(number);
		for(int i = static_cast<int>(digits.size()) - 3; i > 0 && digits[i - 1] != '-'; i -= 3)
			digits.insert(i, ",");
		return digits;
	};
	const std::string current = group(value);
	BattleDeskDraw::textLeftCentered(to, at, font, WidgetLayout::color(node["color"], ColorRGBA(236, 227, 207)), current);
	const int width = ENGINE->renderHandler().loadFont(font)->getStringWidth(current);
	BattleDeskDraw::textLeftCentered(to, at + Point(width, 0), font, WidgetLayout::color(node["maxColor"], ColorRGBA(155, 145, 127)), "/" + group(maximum));
}

void BattleDesk::drawCaption(Canvas & to, const Point & at, const std::string & text, int lineRight) const
{
	const auto & node = config["center"]["captions"];
	const EFonts font = WidgetLayout::font(node["font"], FONT_MEDIUM);
	BattleDeskDraw::textLeftCentered(to, at, font, WidgetLayout::color(node["color"], ColorRGBA(214, 168, 106)), text);
	if(captionLine)
	{
		// 线画到 lineRight 为止（法宝段后面就是右段）
		const int width = ENGINE->renderHandler().loadFont(font)->getStringWidth(text);
		const Point lineAt = at + Point(width + node["lineGap"].Integer(), -captionLine->dimensions().y / 2);
		const Point lineSize = captionLine->dimensions();
		to.draw(captionLine, lineAt, Rect(0, 0, std::clamp(lineRight - lineAt.x, 0, lineSize.x), lineSize.y));
	}
}

void BattleDesk::drawCaptionBeside(Canvas & to, int right, int width, int middleY, const std::string & text) const
{
	const auto & node = config["center"]["captions"];
	const EFonts font = WidgetLayout::font(node["font"], FONT_MEDIUM);
	const auto & fontRenderer = ENGINE->renderHandler().loadFont(font);
	const auto color = WidgetLayout::color(node["color"], ColorRGBA(214, 168, 106));

	// 按 UTF-8 拆成单字，跳过排版用的半角 / 全角空格（译文“法 宝”）
	std::vector<std::string> glyphs;
	for(size_t i = 0; i < text.size();)
	{
		const size_t size = std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(text[i]));
		const std::string glyph = text.substr(i, size);
		if(glyph != " " && glyph != "\u3000")
			glyphs.push_back(glyph);
		i += size;
	}
	if(glyphs.empty())
		return;

	const int step = static_cast<int>(fontRenderer->getLineHeight());
	const int x = right - width / 2;
	int y = middleY - step * (static_cast<int>(glyphs.size()) - 1) / 2;
	for(const auto & glyph : glyphs)
	{
		to.drawText(Point(x, y), font, color, ETextAlignment::CENTER, glyph);
		y += step;
	}
}

void BattleDesk::drawText(Canvas & to, const Point & leftCenter, EFonts font, const ColorRGBA & color, const std::string & text) const
{
	// 两侧布局的深字直接写在战场底图上：先在八个方向描一圈浅晕（hero.halo），再写字
	if(textHalo)
	{
		static const std::array<Point, 8> around = {Point(-1, -1), Point(0, -1), Point(1, -1), Point(-1, 0), Point(1, 0), Point(-1, 1), Point(0, 1), Point(1, 1)};
		for(const auto & offset : around)
			BattleDeskDraw::textLeftCentered(to, leftCenter + offset, font, *textHalo, text);
	}
	BattleDeskDraw::textLeftCentered(to, leftCenter, font, color, text);
}

void BattleDesk::showAll(Canvas & to)
{
	if(sides && !ENGINE->screenHandler().isGpuRenderingEnabled())
		paintOnLayer(to);
	for(const auto & caption : sideCaptions)
		to.draw(caption.image, caption.at);

	// 纸：平铺宣纸黄
	const Point tile = paper->dimensions();
	if(!sides)
	{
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
	}

	// 修士卡文字与两条
	const auto & heroConfig = config["hero"];
	const auto & colors = heroConfig["colors"];
	const int textX = pos.x + heroConfig["textX"].Integer();
	if(hero)
	{
		const int nameY = pos.y + heroConfig["nameY"].Integer();
		const EFonts nameFont = WidgetLayout::font(heroConfig["nameFont"], FONT_MEDIUM);
		drawText(to, Point(textX, nameY), nameFont, BattleDeskJson::color(colors["name"], ColorRGBA(42, 38, 32)), state.name);
		const int nameWidth = ENGINE->renderHandler().loadFont(nameFont)->getStringWidth(state.name);
		const auto & tag = heroConfig["tag"];
		if(tagImage)
		{
			// 水墨书案：名字后一枚流派签（毛笔色块 + 居中流派名）；两侧布局给了 tag.x 时签放在名字下面（左栏坐标）
			const Point tagAt = tag["x"].isNumber() ? pos.topLeft() + Point(tag["x"].Integer(), tag["y"].Integer())
				: Point(textX + nameWidth + tag["gap"].Integer(), pos.y + tag["y"].Integer());
			to.draw(tagImage, tagAt);
			to.drawText(tagAt + tagImage->dimensions() / 2, WidgetLayout::font(tag["font"], FONT_TINY), WidgetLayout::color(tag["color"], Colors::WHITE),
				ETextAlignment::CENTER, InkHud::heroSchoolText(hero));
		}
		else
			BattleDeskDraw::textLeftCentered(to, Point(textX + nameWidth + 8, nameY + 1), FONT_SMALL, BattleDeskJson::color(colors["class"], ColorRGBA(112, 104, 90)), state.className);

		// 水墨书案：条往右挪（左边是底图上的“气血”“灵力”），数值写在条右边；原样式数值写在条中间
		const int barX = textX + heroConfig["barX"].Integer();
		const bool valueInside = heroConfig["value"]["inside"].Bool();
		const bool valueRight = heroConfig["value"].isStruct() && !valueInside;
		const int valueX = barX + barTrack->dimensions().x + heroConfig["value"]["gap"].Integer();
		const int valueDy = barTrack->dimensions().y / 2;
		const int hpY = pos.y + heroConfig["hpY"].Integer();
		const int manaY = pos.y + heroConfig["manaY"].Integer();
		// 条里写的字：原样式“气血 a/b”，两侧布局（value.inside）只写“a / b”，数值在条右边时条里不写
		const auto barLabel = [&](const std::string & key, int64_t value, int64_t maximum) -> std::string
		{
			if(valueRight)
				return "";
			if(valueInside)
				return std::to_string(value) + " / " + std::to_string(maximum);
			return boost::str(boost::format(deskText(key)) % value % maximum);
		};
		if(state.hasBody)
		{
			drawBar(to, Point(barX, hpY), barHp, state.hp, state.hpMax, barLabel("hp", state.hp, state.hpMax));
			if(valueRight)
				drawBarValue(to, Point(valueX, hpY + valueDy), state.hp, state.hpMax);
		}
		else
			to.draw(barTrack, Point(barX, hpY));
		drawBar(to, Point(barX, manaY), barMana, state.mana, state.manaMax, barLabel("mana", state.mana, state.manaMax));
		if(valueRight)
			drawBarValue(to, Point(valueX, manaY + valueDy), state.mana, state.manaMax);

		// 攻防法识一行：名、数交替；水墨书案按 statColors 给四个名各上一色
		const auto statsColor = BattleDeskJson::color(colors["stats"], ColorRGBA(60, 50, 40));
		const auto & statColors = heroConfig["statColors"].Vector();
		const int statsY = pos.y + heroConfig["statsY"].Integer();
		for(size_t i = 0; i < statTexts.size(); ++i)
		{
			const auto & [x, text] = statTexts[i];
			const size_t stat = i / 2;
			const bool label = i % 2 == 0;
			const auto color = label && stat < statColors.size() ? BattleDeskJson::color(statColors[stat], statsColor) : statsColor;
			drawText(to, Point(pos.x + x, statsY), WidgetLayout::font(heroConfig["statsFont"], FONT_SMALL), color, text);
		}
	}

	// 中段：法宝占位格（禁用帧），段名（悬停说明占这一行时不画）
	const auto & center = config["center"];
	const Rect slots = BattleDeskJson::rect(center["slots"]);
	const int pitch = center["pitch"].Integer();
	const int artifactX = pos.x + centerX + slots.x + spellSlots * pitch + center["artifactGap"].Integer();
	for(int i = 0; i < artifactSlots; i++)
	{
		const Point at = sides ? pos.topLeft() + BattleDeskJson::point(center["artifactRow"]) + Point(i * center["artifactPitch"].Integer(), 0)
			: Point(artifactX + i * pitch, pos.y + slots.y);
		to.draw(i < static_cast<int>(artifactImages.size()) ? artifactImages[i] : artifactSlot, at);
	}
	if(sides)
	{
		// 两侧布局的段名是图（sideCaptions），不画原来的段名与提示
		CIntObject::showAll(to);
		return;
	}

	const auto & captions = center["captions"];
	if(captions.isStruct())
	{
		// 水墨书案：段名在格子上方左对齐，悬停说明写在格子下方，互不相让
		const int captionY = pos.y + captions["y"].Integer();
		const int lineRight = pos.right() - rightWidth - captions["lineGap"].Integer();
		// “功法”两字就是功法谱键（bookCaption）：这里只画字后那道线
		if(spellSlots > 0 && captions["bookCaption"].Bool())
		{
			const Rect book = BattleDeskJson::rect(center["book"]);
			if(captionLine)
				to.draw(captionLine, Point(pos.x + centerX + book.right() + captions["lineGap"].Integer(), captionY - captionLine->dimensions().y / 2));
		}
		else if(spellSlots > 0)
			drawCaption(to, Point(pos.x + centerX + slots.x, captionY), deskText("spells"), lineRight);
		if(artifactSlots > 0)
		{
			// 一行紧凑书案：“法宝”竖排在法宝格左边（artifactGap 里留了这一列）；否则横写在格子上方
			const auto & beside = captions["beside"];
			if(beside.isStruct())
				drawCaptionBeside(to, artifactX - beside["gap"].Integer(), beside["width"].Integer(), pos.y + slots.y + slots.h / 2, deskText("artifacts"));
			else
				drawCaption(to, Point(artifactX, captionY), deskText("artifacts"), lineRight);
		}
	}
	const auto & hint = config["right"]["hint"];
	if(hint.isStruct())
		to.drawText(rightPanelPosition() + WidgetLayout::point(hint, Point()), WidgetLayout::font(hint["font"], FONT_TINY), WidgetLayout::color(hint["color"], ColorRGBA(169, 157, 134)),
			ETextAlignment::CENTER, LIBRARY->generaltexth->translate(hint["text"].String()));

	if(!captions.isStruct() && (!statusShown || !statusShown()))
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

// ---------------- 对手题签 ----------------

BattleEnemyBanner::BattleEnemyBanner(BattleInterface & owner, const JsonNode & layout)
	: CIntObject(0)
	, owner(owner)
	, config(layout)
{
	OBJECT_CONSTRUCTION;

	const auto mySide = owner.getBattle()->battleGetMySide();
	hero = mySide == BattleSide::ATTACKER ? owner.defendingHeroInstance : owner.attackingHeroInstance;

	background = std::make_shared<CPicture>(ImagePath::fromJson(config["background"]), Point(0, 0));
	const Point size = background->pos.dimensions();
	const Point screen = ENGINE->screenDimensions();
	pos = Rect(screen.x - config["right"].Integer() - size.x, config["y"].Integer(), size.x, size.y);
	background->moveTo(pos.topLeft());
	if(!hero)
	{
		background.reset();
		return;
	}

	under = InkHud::Sprite::read(config["under"]).create();
	const Rect portrait = BattleDeskJson::rect(config["portrait"]);
	auto picture = InkHud::loadRoundFace(config["faceDir"].String(), hero);
	const bool roundImage = picture != nullptr;
	if(!picture)
		picture = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY);
	face = std::make_shared<CCoverImage>(picture, portrait, !roundImage);
	ring = InkHud::Sprite::read(config["ring"]).create();

	const auto & levelNode = config["level"];
	if(levelNode.isStruct())
	{
		levelDisk = InkHud::Sprite::read(levelNode).create();
		const Point disk = levelDisk ? levelDisk->pos.dimensions() : Point();
		const Point at = WidgetLayout::point(levelNode, Point()) + disk / 2;
		level = std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(levelNode["font"], FONT_TINY), ETextAlignment::CENTER,
			WidgetLayout::color(levelNode["color"], Colors::WHITE), CultivationUI::realmShort(hero)); // 修士写境界首字（P5）
	}

	const auto & nameNode = config["name"];
	name = std::make_shared<CLabel>(nameNode["x"].Integer(), nameNode["y"].Integer(), WidgetLayout::font(nameNode["font"], FONT_MEDIUM), ETextAlignment::CENTERRIGHT,
		WidgetLayout::color(nameNode["color"], Colors::WHITE), GAME->translator().translate(hero->getNameTextID()));
	const auto & subNode = config["subtitle"];
	const std::string sub = boost::str(boost::format(LIBRARY->generaltexth->translate(subNode["text"].String())) % InkHud::heroSchoolText(hero));
	subtitle = std::make_shared<CLabel>(subNode["x"].Integer(), subNode["y"].Integer(), WidgetLayout::font(subNode["font"], FONT_TINY), ETextAlignment::CENTERRIGHT,
		WidgetLayout::color(subNode["color"], Colors::WHITE), sub);

	const auto & bar = config["bar"];
	barTrack = ENGINE->renderHandler().loadImage(ImagePath::fromJson(bar["track"]), EImageBlitMode::COLORKEY);
	barFill = ENGINE->renderHandler().loadImage(ImagePath::fromJson(bar["fill"]), EImageBlitMode::COLORKEY);
}

void BattleEnemyBanner::showAll(Canvas & to)
{
	CIntObject::showAll(to);
	if(!hero || !barTrack || !barFill)
		return;

	// 气血取对手肉身（主将在场上的那个兵）；没有肉身只画空槽
	const auto side = hero == owner.attackingHeroInstance ? BattleSide::ATTACKER : BattleSide::DEFENDER;
	int64_t hp = 0;
	int64_t hpMax = 0;
	for(const auto * unit : owner.getBattle()->battleGetAllStacks())
	{
		if(unit->unitSide() == side && unit->unitSlot() == SlotID::COMMANDER_SLOT_PLACEHOLDER && !unit->isClone())
		{
			hp = unit->alive() ? unit->getAvailableHealth() : 0;
			hpMax = unit->getTotalHealth();
			break;
		}
	}
	const Point at = pos.topLeft() + WidgetLayout::point(config["bar"], Point());
	to.draw(barTrack, at);
	if(hpMax > 0)
	{
		const Point size = barFill->dimensions();
		const int width = static_cast<int>(size.x * std::clamp<int64_t>(hp, 0, hpMax) / hpMax);
		if(width > 0)
			to.draw(barFill, at, Rect(0, 0, width, size.y));
	}
}
