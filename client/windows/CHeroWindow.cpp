/*
 * CHeroWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CHeroWindow.h"
#include "wiki/WikiWindow.h"
#include "wiki/CInkWikiWindow.h"

#include "CCreatureWindow.h"
#include "CHeroBackpackWindow.h"
#include "CInkBackpackWindow.h"
#include "CKingdomInterface.h"
#include "CExchangeWindow.h"

#include "../CPlayerInterface.h"

#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/TextAlignment.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Images.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/CComponent.h"
#include "../widgets/CGarrisonInt.h"
#include "../widgets/TextControls.h"
#include "../widgets/Buttons.h"
#include "../widgets/Slider.h"
#include "../widgets/WidgetLayout.h"
#include "../adventureMap/InkHud.h"
#include "CSpellWindow.h"
#include "CInkSpellWindow.h"
#include "cultivation/CultivationWindows.h"
#include "InfoWindows.h"
#include "InkTownWidgets.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/CSkillHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/artifact/ArtifactUtils.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/networkPacks/ArtifactLocation.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/bonuses/BonusList.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/mapObjects/army/CArmedInstance.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/cultivation/CultivationRules.h"

namespace
{
const JsonNode & heroLayout();
}

void CHeroSwitcher::clickPressed(const Point & cursorPosition)
{
	//TODO: do not recreate window
	if (false)
	{
		owner->updateArtifacts();
	}
	else
	{
		const CGHeroInstance * buf = hero;
		ENGINE->windows().popWindows(1);
		ENGINE->windows().createAndPushWindow<CHeroWindow>(buf);
	}
}

CHeroSwitcher::CHeroSwitcher(CHeroWindow * owner_, Point pos_, const CGHeroInstance * hero_, bool selected)
	: CIntObject(LCLICK),
	owner(owner_),
	hero(hero_)
{
	OBJECT_CONSTRUCTION;
	pos += pos_;

	// 水墨版：布局 "ink"."heroList" {"size","faceDir","under","ring","ringSelected"（{image,x,y}，相对头像左上角）,"badge","level"{x,y,font,color},
	// "name"{"y","font","color","selectedColor"}}——圆头像（模组没给圆脸时方头像缩进圆里）、环、等级章、头像下的名字
	const JsonNode & style = heroLayout()["ink"]["heroList"];
	if(style.isStruct())
	{
		const int size = static_cast<int>(style["size"].Integer());
		pos.w = pos.h = size;
		if(auto under = InkHud::Sprite::read(style["under"]).create())
			inkParts.push_back(under);
		if(auto round = InkHud::loadRoundFace(style["faceDir"].String(), hero))
			inkParts.push_back(std::make_shared<CCoverImage>(round, Rect(0, 0, size, size)));
		else
		{
			const int inner = size * 82 / 100;
			inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsSmall"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY),
				Rect((size - inner) / 2, (size - inner) / 2, inner, inner), true));
		}
		if(auto ring = InkHud::Sprite::read(selected ? style["ringSelected"] : style["ring"]).create())
			inkParts.push_back(ring);
		if(auto badge = InkHud::Sprite::read(style["badge"]).create())
			inkParts.push_back(badge);
		// 角标：修仙英雄写境界首字（英雄技能体系 P5），否则写等级
		inkParts.push_back(WidgetLayout::label(style["level"], Point(size, size), FONT_TINY, ETextAlignment::CENTER, Colors::WHITE, CultivationUI::realmShort(hero)));
		const JsonNode & nameNode = style["name"];
		inkParts.push_back(std::make_shared<CLabel>(size / 2, static_cast<int>(nameNode["y"].Integer()), WidgetLayout::font(nameNode["font"], FONT_TINY), ETextAlignment::TOPCENTER,
			WidgetLayout::color(selected ? nameNode["selectedColor"] : nameNode["color"], Colors::WHITE), GAME->translator().translate(hero->getNameTextID())));
		return;
	}

	image = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsSmall"), hero->getIconIndex());
	pos.w = image->pos.w;
	pos.h = image->pos.h;
}

namespace
{
/// 修士窗口布局：模组的 config/widgets/heroWindow.json；没有这份文件时是空节点，下面每一项都取原版值
const JsonNode & heroLayout()
{
	static const JsonNode layout = WidgetLayout::load(JsonPath::builtin("config/widgets/heroWindow.json"));
	return layout;
}

int heroWindowOptions()
{
	const JsonNode & layout = heroLayout();
	if(layout["background"].isNull())
		return CWindowObject::PLAYER_COLORED;
	// 模组底图：不按玩家色染色、不带矩形阴影；"backgroundAlpha": true 时按透明通道贴（毛边窗口）
	return CWindowObject::SHADOW_DISABLED | (layout["backgroundAlpha"].Bool() ? CWindowObject::BACKGROUND_ALPHA : 0);
}

ImagePath heroWindowBackground()
{
	return WidgetLayout::image(heroLayout()["background"], ImagePath::builtin(ENGINE->isRoeData() ? "HeroScr3" : "HeroScr4"));
}

/// 布局里按钮项 {"x", "y", "image"}：位置和动画，缺省用原版
Point buttonPos(const char * key, const Point & fallback)
{
	return WidgetLayout::point(heroLayout()["buttons"][key], fallback);
}

AnimationPath buttonImage(const char * key, const AnimationPath & fallback)
{
	return WidgetLayout::animation(heroLayout()["buttons"][key]["image"], fallback);
}

/// 模组换了按钮图时，原版叠在按钮上的小图标（储物袋、统领）不再叠
bool keepButtonOverlay(const char * key)
{
	return heroLayout()["buttons"][key]["image"].isNull();
}
}

CHeroWindow::CHeroWindow(const CGHeroInstance * hero)
	: CWindowObject(heroWindowOptions(), heroWindowBackground())
{

	OBJECT_CONSTRUCTION;
	curHero = hero;
	const JsonNode & layout = heroLayout();
	ink = layout["ink"].isStruct();

	// 修士全身立绘：布局 "figure" {"x", "y", "default": 图, "classes": {职业: 图}, "overlay": {"x", "y", "image"}}。
	// 职业键可写全名（"core:knight"）或不带模组前缀（"knight"）；没有对应职业时用 "default"。
	// 立绘最先建、画在最底下；"overlay" 紧跟其后，画法器槽框、部位字这类要压在立绘上面的东西（法器图标再画在它上面）。
	const JsonNode & figLayout = layout["figure"];
	if(figLayout.isStruct())
	{
		const std::string classKey = hero->getHeroClass()->getJsonKey();
		const std::string shortKey = classKey.substr(classKey.find(':') + 1);
		const JsonNode & classes = figLayout["classes"];
		const JsonNode & chosen = !classes[classKey].isNull() ? classes[classKey] : (!classes[shortKey].isNull() ? classes[shortKey] : figLayout["default"]);
		if(!chosen.isNull())
			figure = std::make_shared<CPicture>(WidgetLayout::image(chosen, ImagePath()), WidgetLayout::point(figLayout, Point()));
		const JsonNode & overlay = figLayout["overlay"];
		if(!overlay["image"].isNull())
			figureOverlay = std::make_shared<CPicture>(WidgetLayout::image(overlay["image"], ImagePath()), WidgetLayout::point(overlay, Point()));
	}

	if(!(layout["banner"].isBool() && !layout["banner"].Bool()))
	{
		const Point bannerPos = WidgetLayout::point(layout["banner"], Point(606, 8));
		banner = std::make_shared<CAnimImage>(AnimationPath::builtin("CREST58"), GAME->interface()->playerID.getNum(), 0, bannerPos.x, bannerPos.y);
	}
	name = WidgetLayout::label(layout["name"], Point(190, 38), EFonts::FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW);
	title = WidgetLayout::label(layout["title"], Point(190, 65), EFonts::FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE);

	const Rect statusRect = WidgetLayout::rect(layout["statusBar"], Rect(7, 559, 660, 19));
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), statusRect, statusRect.x, statusRect.y));

	quitButton = std::make_shared<CButton>(buttonPos("quit", Point(609, 516)), buttonImage("quit", AnimationPath::builtin("hsbtns.def")), CButton::tooltip(LIBRARY->generaltexth->translate("core.heroscrn.17")), [this](){ close(); }, EShortcut::GLOBAL_RETURN);

	if(settings["general"]["enableUiEnhancements"].Bool())
	{
		questlogButton = std::make_shared<CButton>(buttonPos("questLog", Point(314, 429)), buttonImage("questLog", AnimationPath::builtin("hsbtns4.def")), CButton::tooltip(LIBRARY->generaltexth->translate("core.heroscrn.0")), [](){ GAME->interface()->showQuestLog(); }, EShortcut::ADVENTURE_QUEST_LOG);
		backpackButton = std::make_shared<CButton>(buttonPos("backpack", Point(424, 429)), buttonImage("backpack", AnimationPath::builtin("heroBackpack")), CButton::tooltipLocalized("vcmi.heroWindow.openBackpack"), [this](){ createBackpackWindow(); }, EShortcut::HERO_BACKPACK);
		if(keepButtonOverlay("backpack"))
			backpackButton->setOverlay(std::make_shared<CPicture>(ImagePath::builtin("heroWindow/backpackButtonIcon")));
		dismissButton = std::make_shared<CButton>(buttonPos("dismiss", Point(534, 429)), buttonImage("dismiss", AnimationPath::builtin("hsbtns2.def")), CButton::tooltip(LIBRARY->generaltexth->translate("core.heroscrn.28")), [this](){ dismissCurrent(); }, EShortcut::HERO_DISMISS);
	}
	else
	{
		dismissLabel = std::make_shared<CTextBox>(LIBRARY->generaltexth->translate("core.jktext.8"), Rect(370, 430, 65, 35), 0, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE);
		questlogLabel = std::make_shared<CTextBox>(LIBRARY->generaltexth->translate("core.jktext.9"), Rect(510, 430, 65, 35), 0, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE);
		dismissButton = std::make_shared<CButton>(Point(454, 429), AnimationPath::builtin("hsbtns2.def"), CButton::tooltip(LIBRARY->generaltexth->translate("core.heroscrn.28")), [this](){ dismissCurrent(); }, EShortcut::HERO_DISMISS);
		questlogButton = std::make_shared<CButton>(Point(314, 429), AnimationPath::builtin("hsbtns4.def"), CButton::tooltip(LIBRARY->generaltexth->translate("core.heroscrn.0")), [](){ GAME->interface()->showQuestLog(); }, EShortcut::ADVENTURE_QUEST_LOG);
	}
	questlogButton->block(!GAME->interface()->hasJournalEntries());

	formations = std::make_shared<CToggleGroup>(0);
	formations->addToggle(0, std::make_shared<CToggleButton>(buttonPos("formation0", Point(481, 483)), buttonImage("formation0", AnimationPath::builtin("hsbtns6.def")), std::make_pair(LIBRARY->generaltexth->translate("core.heroscrn.23"), LIBRARY->generaltexth->translate("core.heroscrn.29")), 0, EShortcut::HERO_TIGHT_FORMATION));
	formations->addToggle(1, std::make_shared<CToggleButton>(buttonPos("formation1", Point(481, 519)), buttonImage("formation1", AnimationPath::builtin("hsbtns7.def")), std::make_pair(LIBRARY->generaltexth->translate("core.heroscrn.24"), LIBRARY->generaltexth->translate("core.heroscrn.30")), 0, EShortcut::HERO_LOOSE_FORMATION));

	if(hero->getCommander())
	{
		commanderButton = std::make_shared<CButton>(buttonPos("commander", Point(317, 18)), buttonImage("commander", AnimationPath::builtin("heroCommander")), CButton::tooltipLocalized("vcmi.heroWindow.openCommander"), [&](){ commanderWindow(); }, EShortcut::HERO_COMMANDER);
		if(keepButtonOverlay("commander"))
			commanderButton->setOverlay(std::make_shared<CPicture>(ImagePath::builtin("heroWindow/commanderButtonIcon")));
	}

	//right list of heroes（布局 "heroList"：起点、步长、最多几个）
	const JsonNode & listLayout = layout["heroList"];
	const Point listOrigin = WidgetLayout::point(listLayout, Point(612, 87));
	const Point listStep = WidgetLayout::point(listLayout["step"], Point(0, 54));
	const int listMax = listLayout["max"].isNull() ? 8 : listLayout["max"].Integer();
	for(int i=0; i < std::min<int>(GAME->interface()->cb->howManyHeroes(false), listMax); i++)
	{
		const CGHeroInstance * listed = GAME->interface()->cb->getHeroBySerial(i, false);
		heroList.push_back(std::make_shared<CHeroSwitcher>(this, listOrigin + listStep * i, listed, listed == hero));
	}

	//areas
	const Point portraitPos = WidgetLayout::point(layout["portrait"], Point(18, 18));
	portraitArea = std::make_shared<LRClickableAreaWText>(Rect(portraitPos, Point(58, 64)));
	portraitImage = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), 0, 0, portraitPos.x + 1, portraitPos.y + 1);
	if(ink)
		portraitImage->disable(); // 水墨版画圆头像（buildInk）

	portraitWikiArea = std::make_shared<LRClickableArea>(Rect(portraitPos, Point(58, 64)), [this]()
	{
		if(!CInkWikiWindow::open(WikiEntryKey{WikiCategory::HERO, curHero->getHeroType()->getJsonKey()}))
			ENGINE->windows().createAndPushWindow<WikiWindow>(
				WikiWindow::Style::BROWN,
				WikiEntryKey{WikiCategory::HERO, curHero->getHeroType()->getJsonKey()});
	});

	// 主属性：布局 "primarySkills" 是 4 项 {"area": {x,y,w,h}, "value": 标签}
	const JsonNode & primLayout = layout["primarySkills"];
	for(int v = 0; v < GameConstants::PRIMARY_SKILLS; ++v)
	{
		const JsonNode & primNode = primLayout.isVector() && v < primLayout.Vector().size() ? primLayout.Vector()[v] : JsonNode();
		auto area = std::make_shared<LRClickableAreaWTextComp>(WidgetLayout::rect(primNode["area"], Rect(30 + 70 * v, 109, 42, 64)), ComponentType::PRIM_SKILL);
		area->text = GAME->translator().translate("core.arraytxt", 2+v);
		area->component.subType = PrimarySkill(v);
		MetaString hoverText;
		hoverText.appendTextID("core.heroscrn.1");
		hoverText.replaceTextID("core.priskill", v);
		area->hoverText = hoverText.toString(&GAME->translator());
		primSkillAreas.push_back(area);

		auto value = WidgetLayout::label(primNode["value"], Point(53 + 70 * v, 166), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE);
		primSkillValues.push_back(value);
	}

	// 主属性、修为、灵力的图标：布局 "skillImages": {"image": 动画, "positions": [6 个 {x,y}]}（按 PSKIL42 的帧序）
	const JsonNode & skillImages = layout["skillImages"];
	const AnimationPath skillAnim = WidgetLayout::animation(skillImages["image"], AnimationPath::builtin("PSKIL42"));
	const std::array<Point, 6> skillImagePos = {Point(32, 111), Point(102, 111), Point(172, 111), Point(162, 230), Point(20, 230), Point(242, 111)};
	for(int frame = 0; frame < skillImagePos.size(); ++frame)
	{
		const JsonNode & posNode = skillImages["positions"].isVector() && frame < skillImages["positions"].Vector().size() ? skillImages["positions"].Vector()[frame] : JsonNode();
		const Point at = WidgetLayout::point(posNode, skillImagePos[frame]);
		primSkillImages.push_back(std::make_shared<CAnimImage>(skillAnim, frame, 0, at.x, at.y));
	}

	const JsonNode & specLayout = layout["specialty"];
	const Point specPos = WidgetLayout::point(specLayout["image"], Point(18, 180));
	specImage = std::make_shared<CAnimImage>(AnimationPath::builtin("UN44"), 0, 0, specPos.x, specPos.y);
	specArea = std::make_shared<LRClickableAreaWText>(WidgetLayout::rect(specLayout["area"], Rect(18, 180, 136, 42)), LIBRARY->generaltexth->translate("core.heroscrn.27"));
	specName = WidgetLayout::label(specLayout["name"], Point(69, 205), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE);

	expArea = std::make_shared<LRClickableAreaWText>(WidgetLayout::rect(layout["experience"]["area"], Rect(18, 228, 136, 42)), LIBRARY->generaltexth->translate("core.heroscrn.9"));
	// 士气、运气停用（骰子表为空）且水墨布局里没写 "morale"/"luck" 时不建道心、气运（英雄技能体系 P5）
	if(!(ink && CultivationUI::moraleLuckHidden() && layout["morale"].isNull() && layout["luck"].isNull()))
	{
		morale = std::make_shared<MoraleLuckBox>(true, WidgetLayout::rect(layout["morale"], Rect(175, 179, 53, 45)));
		luck = std::make_shared<MoraleLuckBox>(false, WidgetLayout::rect(layout["luck"], Rect(233, 179, 53, 45)));
		// 布局 "morale" / "luck" 的 "image"：换道心、气运图（如水墨版朱印，7 帧）
		morale->customImage = WidgetLayout::animation(layout["morale"]["image"], AnimationPath());
		luck->customImage = WidgetLayout::animation(layout["luck"]["image"], AnimationPath());
	}
	spellPointsArea = std::make_shared<LRClickableAreaWText>(WidgetLayout::rect(layout["mana"]["area"], Rect(162,228, 136, 42)), LIBRARY->generaltexth->translate("core.heroscrn.22"));

	expValue = WidgetLayout::label(layout["experience"]["value"], Point(68, 252), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE);
	manaValue = WidgetLayout::label(layout["mana"]["value"], Point(211, 252), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE);

	// 功法（二级技能）：布局 "secondarySkills": {"slots": [8 个 {x,y}], "value": {dx,dy}, "name": {dx,dy}, "width", "color", "slider": {x,y,length}}
	const JsonNode & secLayout = layout["secondarySkills"];
	if(hero->secSkills.size() > 8 && !inkTechniques)
	{
		auto divisionRoundUp = [](int x, int y){ return (x + (y - 1)) / y; };
		int lines = divisionRoundUp(hero->secSkills.size(), 2);
		const Point sliderPos = WidgetLayout::point(secLayout["slider"], Point(284, 276));
		const int sliderLength = secLayout["slider"]["length"].isNull() ? 189 : secLayout["slider"]["length"].Integer();
		const int sliderReach = secLayout["slider"]["reach"].isNull() ? 266 : secLayout["slider"]["reach"].Integer();
		secSkillSlider = std::make_shared<CSlider>(sliderPos, sliderLength, [this](int val){ CHeroWindow::updateArtifacts(); }, 4, lines, 0, Orientation::VERTICAL, CSlider::BROWN);
		secSkillSlider->setPanningStep(48);
		secSkillSlider->setScrollBounds(Rect(-sliderReach, 0, secSkillSlider->pos.x - pos.x + secSkillSlider->pos.w, secSkillSlider->pos.h));
	}

	const Point secValueOffset = WidgetLayout::point(secLayout["value"], Point(50, 4));
	const Point secNameOffset = WidgetLayout::point(secLayout["name"], Point(50, 24));
	const ColorRGBA secColor = WidgetLayout::color(secLayout["color"], Colors::WHITE);
	// 水墨版 8 格都建（空格写“未悟”），名与级的字体、对齐可由布局 "name"/"value" 的 "font"、"alignment" 改
	// 英雄技能体系 P5：布局有 "techniques" 且英雄按修为成长时，功法格改由 buildInk() 按解锁表画（主动 4 + 被动 2），这里不建原来的 8 格
	inkTechniques = ink && layout["techniques"].isStruct() && CultivationUI::heroCultivates(hero);
	const size_t secCount = inkTechniques ? 0u : (ink ? 8u : std::min<size_t>(hero->secSkills.size(), 8u));
	const EFonts secNameFont = WidgetLayout::font(secLayout["name"]["font"], FONT_SMALL);
	const EFonts secValueFont = WidgetLayout::font(secLayout["value"]["font"], FONT_SMALL);
	const ETextAlignment secNameAlign = WidgetLayout::alignment(secLayout["name"]["alignment"], ETextAlignment::TOPLEFT);
	const ETextAlignment secValueAlign = WidgetLayout::alignment(secLayout["value"]["alignment"], ETextAlignment::TOPLEFT);
	for(int i = 0; i < secCount; ++i)
	{
		bool isSmallBox = (secSkillSlider && i%2 == 1);
		Point slot(i%2 == 0  ?  18  :  162,  276 + 48 * (i/2));
		if(secLayout["slots"].isVector() && i < secLayout["slots"].Vector().size())
			slot = WidgetLayout::point(secLayout["slots"].Vector()[i], slot);
		secSkills.emplace_back(std::make_shared<CSecSkillPlace>(slot, CSecSkillPlace::ImageSize::MEDIUM));

		int width = secLayout["width"].isNull() ? (isSmallBox ? 71 : 87) : secLayout["width"].Integer();
		const Point valuePos = slot + secValueOffset;
		const Point namePos = slot + secNameOffset;

		secSkillValues.push_back(std::make_shared<CLabel>(valuePos.x, valuePos.y, secValueFont, secValueAlign, secColor, "", width));
		secSkillNames.push_back(std::make_shared<CLabel>(namePos.x, namePos.y, secNameFont, secNameAlign, secColor, "", width));
	}

	// various texts：布局 "labels" 是数组时整组替换（空数组 = 不要这些字，比如字已经画在底图上）
	if(layout["labels"].isVector())
	{
		for(const JsonNode & entry : layout["labels"].Vector())
			labels.push_back(WidgetLayout::label(entry, Point(), FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->translate(entry["text"].String())));
	}
	else
	{
	labels.push_back(std::make_shared<CLabel>(52, 99, FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->translate("core.jktext.1")));
	labels.push_back(std::make_shared<CLabel>(123, 99, FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->translate("core.jktext.2")));
	labels.push_back(std::make_shared<CLabel>(193, 99, FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->translate("core.jktext.3")));
	labels.push_back(std::make_shared<CLabel>(262, 99, FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->translate("core.jktext.4")));

	labels.push_back(std::make_shared<CLabel>(69, 183, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::YELLOW, LIBRARY->generaltexth->translate("core.jktext.5")));
	labels.push_back(std::make_shared<CLabel>(69, 232, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::YELLOW, LIBRARY->generaltexth->translate("core.jktext.6")));
	labels.push_back(std::make_shared<CLabel>(213, 232, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::YELLOW, LIBRARY->generaltexth->translate("core.jktext.7")));
	}

	if(ink)
	{
		// 功法玉册（开法术书）、储物袋区右上的“打开储物袋”：布局 "ink"."spellbook" / "backpackOpen" {"x","y","image"}
		const JsonNode & book = layout["ink"]["spellbook"];
		if(book.isStruct())
			inkSpellbook = std::make_shared<CButton>(WidgetLayout::point(book, Point()), AnimationPath::fromJson(book["image"]),
				CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.inkHero.spellbook")), [this]()
				{
					// 行旅页空着、斗法页有功法时直接翻到斗法页，免得点开一片空白
					const bool battleTab = !CInkSpellWindow::hasSpells(curHero, false) && CInkSpellWindow::hasSpells(curHero, true);
					CInkSpellWindow::show(curHero, GAME->interface(), battleTab);
				});
		const JsonNode & bag = layout["ink"]["backpackOpen"];
		if(bag.isStruct())
			inkBackpack = std::make_shared<CButton>(WidgetLayout::point(bag, Point()), AnimationPath::fromJson(bag["image"]),
				CButton::tooltipLocalized("vcmi.heroWindow.openBackpack"), [this](){ createBackpackWindow(); });
		// 两枚墨笔键第 4 帧是悬停（圆章转暖金、飞白转朱砂）
		for(const auto & button : {inkSpellbook, inkBackpack})
			if(button)
				button->setHoverable(true);
	}

	addUsedEvents(KEYBOARD);
	CHeroWindow::updateArtifacts();
}

void CHeroWindow::keyPressed(EShortcut key)
{
	if(key == EShortcut::ADVENTURE_OPEN_WIKI && !CInkWikiWindow::open(WikiEntryKey{WikiCategory::HERO, curHero->getHeroType()->getJsonKey()}))
		ENGINE->windows().createAndPushWindow<WikiWindow>(
			WikiWindow::Style::BROWN,
			WikiEntryKey{WikiCategory::HERO, curHero->getHeroType()->getJsonKey()});
}

void CHeroWindow::updateArtifacts()
{
	OBJECT_CONSTRUCTION;

	CWindowWithArtifacts::updateArtifacts();
	assert(curHero);

	name->setText(GAME->translator().translate(curHero->getNameTextID()));
	MetaString titleText;
	titleText.appendTextID("core.genrltxt.342");
	titleText.replaceNumber(curHero->level);
	titleText.replaceTextID(curHero->getClassNameTextID());
	title->setText(titleText.toString(&GAME->translator()));

	specArea->text = curHero->getHeroType()->getSpecialtyDescriptionTranslated();
	specImage->setFrame(curHero->getHeroType()->imageIndex);
	specName->setText(curHero->getHeroType()->getSpecialtyNameTranslated());

	tacticsButton = std::make_shared<CToggleButton>(buttonPos("tactics", Point(539, 483)), buttonImage("tactics", AnimationPath::builtin("hsbtns8.def")), std::make_pair(LIBRARY->generaltexth->translate("core.heroscrn.26"), LIBRARY->generaltexth->translate("core.heroscrn.31")), 0, EShortcut::HERO_TOGGLE_TACTICS);
	tacticsButton->addHoverText(EButtonState::HIGHLIGHTED, LIBRARY->generaltexth->translate("core.heroscrn.25"));
	tacticsButton->setSelectedSilent(curHero->tacticFormationEnabled);

	MetaString dismissText;
	dismissText.appendTextID("core.heroscrn.16");
	dismissText.replaceTextID(curHero->getNameTextID());
	dismissText.replaceTextID(curHero->getClassNameTextID());

	dismissButton->addHoverText(EButtonState::NORMAL, dismissText.toString(&GAME->translator()));
	portraitArea->hoverText = curHero->getObjectName().toString(&GAME->translator());
	portraitArea->text = GAME->translator().translate(curHero->getBiographyTextID());
	portraitImage->setFrame(curHero->getIconIndex());

	{
		if(!garr)
		{
			bool removableTroops = curHero->getOwner() == GAME->interface()->playerID;
			MetaString helpBoxText = MetaString::createFromTextID("core.heroscrn.32");
			helpBoxText.replaceTextID("core.genrltxt.43");
			std::string helpBox = helpBoxText.toString(&GAME->translator());

			const JsonNode & garrLayout = heroLayout()["garrison"];
			const int garrInterval = garrLayout["interval"].isNull() ? 8 : garrLayout["interval"].Integer();
			garr = std::make_shared<CGarrisonInt>(WidgetLayout::point(garrLayout, Point(15, 485)), garrInterval, Point(), curHero, nullptr, removableTroops);
			if(garrLayout["ink"].isStruct())
				garr->setInkStyle(garrLayout["ink"]);
			auto split = std::make_shared<CButton>(buttonPos("split", Point(539, 519)), buttonImage("split", AnimationPath::builtin("hsbtns9.def")), CButton::tooltip(LIBRARY->generaltexth->allTexts[256], helpBox), [this](){ garr->splitClick(); }, EShortcut::HERO_ARMY_SPLIT);
			garr->addSplitBtn(split);
		}
		if(!arts)
		{
			const JsonNode & artsLayout = heroLayout()["artifacts"];
			arts = std::make_shared<CArtifactsOfHeroMain>(WidgetLayout::point(artsLayout, Point(-65, -8)), artsLayout);
			arts->clickPressedCallback = [this](const CArtPlace & artPlace, const Point & cursorPosition){clickPressedOnArtPlace(curHero, artPlace.slot, true, false, false, cursorPosition);};
			arts->showPopupCallback = [this](CArtPlace & artPlace, const Point & cursorPosition){showArtifactPopup(*arts, artPlace, cursorPosition);};
			arts->gestureCallback = [this](const CArtPlace & artPlace, const Point & cursorPosition){showQuickBackpackWindow(curHero, artPlace.slot, cursorPosition);};
			arts->setHero(curHero);
			addSet(arts);
			enableKeyboardShortcuts();
		}

		int serial = GAME->interface()->cb->getHeroSerial(curHero, false);

		listSelection.reset();
		// getHeroSerial 从 1 开始数（未驻守的修士里第几个）；水墨版选中的头像自带亮环，不另画选中框
		if(!ink && serial >= 1 && serial <= heroList.size())
		{
			// 选中框：布局 "heroList" 的 "selection" 图和相对头像的 "selectionOffset"
			const JsonNode & listLayout = heroLayout()["heroList"];
			const Point origin = WidgetLayout::point(listLayout, Point(612, 87));
			const Point step = WidgetLayout::point(listLayout["step"], Point(0, 54));
			const Point offset = WidgetLayout::point(listLayout["selectionOffset"], Point(0, 0));
			const Point at = origin + step * (serial - 1) + offset;
			listSelection = std::make_shared<CPicture>(WidgetLayout::image(listLayout["selection"], ImagePath::builtin("HPSYYY")), at.x, at.y);
		}
	}

	//primary skills support
	for(size_t g=0; g<primSkillAreas.size(); ++g)
	{
		int value = curHero->getPrimSkillLevel(static_cast<PrimarySkill>(g));
		primSkillAreas[g]->component.value = value;
		primSkillValues[g]->setText(std::to_string(value));
	}

	//secondary skills support
	for(size_t g=0; g < secSkills.size(); ++g)
	{
		int offset = secSkillSlider ? secSkillSlider->getValue() * 2 : 0;
		const JsonNode & secLayout = heroLayout()["secondarySkills"];
		if(curHero->secSkills.size() < g + offset + 1)
		{
			// 水墨版空格写“未悟”（布局 "emptyColor"），其余格照样清空
			secSkillNames[g]->setText(ink ? LIBRARY->generaltexth->translate("vcmi.inkHero.noSkill") : "");
			if(ink)
				secSkillNames[g]->setColor(WidgetLayout::color(secLayout["emptyColor"], Colors::WHITE));
			secSkillValues[g]->setText("");
			secSkills[g]->setSkill(SecondarySkill::NONE);
			if(ink)
				continue;
			break;
		}
		SecondarySkill skill = curHero->secSkills[g + offset].first;
		int	level = curHero->getSecSkillLevel(skill);
		std::string skillName = skill.toEntity(LIBRARY)->getNameTranslated();
		std::string skillValue = GAME->translator().translate("core.skilllev", level-1);

		secSkillNames[g]->setText(skillName);
		secSkillValues[g]->setText(skillValue);
		secSkills[g]->setSkill(skill, level);
		if(ink)
		{
			// 级字按初 / 中 / 高分色：布局 "levelColors"[3]
			secSkillNames[g]->setColor(WidgetLayout::color(secLayout["color"], Colors::WHITE));
			const JsonNode & levelColors = secLayout["levelColors"];
			if(level >= 1 && level <= static_cast<int>(levelColors.Vector().size()))
				secSkillValues[g]->setColor(WidgetLayout::color(levelColors.Vector()[level - 1], Colors::WHITE));
		}
	}

	if(ink)
	{
		// 水墨版：“当前 / 下一级所需”与“当前 / 上限”，斜杠后半段用布局 "ink"."dimColor" 压暗
		const std::string dim = heroLayout()["ink"]["dimColor"].String();
		manaValue->setText(std::to_string(curHero->mana) + "{" + dim + "|/" + std::to_string(curHero->manaLimit()) + "}");
		if(CultivationUI::heroCultivates(curHero))
		{
			// 英雄技能体系 P5：修为 0–100；名字下一行写“地品 · 剑修”，境界写在签上（buildInk）
			expValue->setText(std::to_string(curHero->cultivation.progress) + "{" + dim + "|/100}");
			title->setText(CultivationUI::gradeSchoolLine(curHero));
		}
		else
		{
			const auto nextExp = LIBRARY->heroh->reqExp(curHero->level + 1);
			expValue->setText(std::to_string(curHero->exp) + "{" + dim + "|/" + std::to_string(nextExp) + "}");
			MetaString realm = MetaString::createFromTextID("vcmi.inkHero.realm");
			realm.replaceRawString(InkHud::heroRealmText(curHero));
			realm.replaceRawString(WidgetLayout::chineseNumber(curHero->level));
			title->setText(realm.toString(&GAME->translator()));
		}
	}
	else
	{
		std::ostringstream expstr;
		expstr << curHero->exp;
		expValue->setText(expstr.str());

		std::ostringstream manastr;
		manastr << curHero->mana << '/' << curHero->manaLimit();
		manaValue->setText(manastr.str());
	}

	expArea->text = CultivationUI::heroCultivates(curHero) ? CultivationUI::progressHover(curHero) : curHero->getExperienceDescription().toString(&GAME->translator());

	MetaString spellPointsText;
	spellPointsText.appendTextID("core.genrltxt.205");
	spellPointsText.replaceTextID(curHero->getNameTextID());
	spellPointsText.replaceNumber(curHero->mana);
	spellPointsText.replaceNumber(curHero->manaLimit());
	spellPointsArea->text = spellPointsText.toString(&GAME->translator());

	//if we have exchange window with this curHero open
	bool noDismiss=false;

	for(auto cew : ENGINE->windows().findWindows<CExchangeWindow>())
	{
		if (cew->holdsGarrison(curHero))
			noDismiss = true;
	}

	//if player only have one hero and no towns
	if(!GAME->interface()->cb->howManyTowns() && GAME->interface()->cb->howManyHeroes() == 1)
		noDismiss = true;

	if(curHero->isMissionCritical())
		noDismiss = true;

	dismissButton->block(noDismiss);

	if(curHero->valOfBonuses(BonusType::BEFORE_BATTLE_REPOSITION) == 0)
	{
		tacticsButton->block(true);
	}
	else
	{
		tacticsButton->block(false);
		tacticsButton->addCallback([this](bool on){ GAME->interface()->cb->setTactics(curHero, on); });
	}

	formations->resetCallback();
	//setting formations
	formations->setSelected(curHero->formation == EArmyFormation::TIGHT ? 1 : 0);
	formations->addCallback([this](int value){ GAME->interface()->cb->setFormation(curHero, static_cast<EArmyFormation>(value));});

	if(morale)
		morale->set(curHero);
	if(luck)
		luck->set(curHero);

	// “查看功法”：有能施放的功法就能开（功法法术不需要法术书，英雄技能体系 P5）
	if(inkSpellbook)
		inkSpellbook->block(!curHero->hasSpellbook() && !CultivationUI::hasTechniqueSpells(curHero));
	buildInk();

	redraw();
}

namespace
{
std::string inkHeroText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkHero." + key);
}

int inkTextWidth(EFonts font, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
}

}

/// 水墨版附加件，布局 "ink"：
/// "portrait"{"x","y","size","faceDir","ring","badge"（{image,x,y}）,"level"{x,y,font,color}}；"school"{"x","y","w","h","image","font","color"}；
/// "primary"{"names"[4]{x,y},"font","color","bonus"[4]{x,y},"bonusBack"{"image","dx","dy"},"bonusFont","bonusColor","minusColor"}；
/// "specialty"{"caption"{x,y,font,color},"desc"{"gap","dy","font","color","maxWidth"}}；
/// "morale"/"luck"{"name"{x,y,font,color},"value"{x,y,font,"color","minusColor","zeroColor"}}；
/// "experience"/"mana"{"x","y","fill"}（条按比例裁）；"artifactNames"{"font","colors"{品级},"slots"[{"slot","x","y"}]}；
/// "skillsCount"、"backpackCount"、"heroCount"{x,y,font,color}
void CHeroWindow::buildInk()
{
	if(!ink)
		return;
	OBJECT_CONSTRUCTION;
	inkParts.clear();
	const JsonNode & config = heroLayout()["ink"];
	// 布局里没写的字不建（静态字多半已画在底图上）
	auto addLabel = [this](const JsonNode & node, EFonts font, const ColorRGBA & color, const std::string & text)
	{
		if(!node.isNull())
			inkParts.push_back(WidgetLayout::label(node, Point(), font, ETextAlignment::TOPLEFT, color, text));
	};

	// 大头像：圆脸（没有时方头像缩进圆里）、环、等级章
	const JsonNode & portrait = config["portrait"];
	const int size = static_cast<int>(portrait["size"].Integer());
	const Point portraitAt = WidgetLayout::point(portrait, Point());
	if(auto under = InkHud::Sprite::read(portrait["under"]).create())
		inkParts.push_back(under);
	if(auto round = InkHud::loadRoundFace(portrait["faceDir"].String(), curHero))
		inkParts.push_back(std::make_shared<CCoverImage>(round, Rect(portraitAt, Point(size, size))));
	else
	{
		const int inner = size * 82 / 100;
		inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), curHero->getIconIndex(), 0, EImageBlitMode::COLORKEY),
			Rect(portraitAt + Point((size - inner) / 2, (size - inner) / 2), Point(inner, inner)), true));
	}
	if(auto ring = InkHud::Sprite::read(portrait["ring"]).create())
		inkParts.push_back(ring);
	if(auto badge = InkHud::Sprite::read(portrait["badge"]).create())
		inkParts.push_back(badge);
	inkParts.push_back(WidgetLayout::label(portrait["level"], Point(), FONT_TINY, ETextAlignment::CENTER, Colors::WHITE, CultivationUI::realmShort(curHero)));

	// 流派签；修仙英雄改写境界（英雄技能体系 P5）："school" 的 "realmImages"[境界 1–5 各一张]、"realmColors"[5] 按境界换签与字色
	const JsonNode & school = config["school"];
	const bool cultivates = CultivationUI::heroCultivates(curHero);
	const int realmIndex = std::clamp(static_cast<int>(curHero->level), 1, 5) - 1;
	const JsonNode & realmImages = school["realmImages"];
	if(cultivates && realmImages.isVector() && realmIndex < static_cast<int>(realmImages.Vector().size()))
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(realmImages.Vector()[realmIndex]), WidgetLayout::point(school, Point())));
	else if(auto tag = InkHud::Sprite::read(school).create())
		inkParts.push_back(tag);
	const Point schoolAt = WidgetLayout::point(school, Point());
	const JsonNode & realmColors = school["realmColors"];
	const JsonNode & tagColor = cultivates && realmColors.isVector() && realmIndex < static_cast<int>(realmColors.Vector().size()) ? realmColors.Vector()[realmIndex] : school["color"];
	inkParts.push_back(std::make_shared<CLabel>(schoolAt.x + static_cast<int>(school["w"].Integer()) / 2, schoolAt.y + static_cast<int>(school["h"].Integer()) / 2,
		WidgetLayout::font(school["font"], FONT_SMALL), ETextAlignment::CENTER, WidgetLayout::color(tagColor, Colors::WHITE),
		cultivates ? CultivationUI::heroLevelText(curHero) : InkHud::heroSchoolText(curHero)));

	// 主属性名与法器 / 临时加成（总值减基值）
	const JsonNode & primary = config["primary"];
	for(int v = 0; v < GameConstants::PRIMARY_SKILLS; ++v)
	{
		if(v < static_cast<int>(primary["names"].Vector().size()))
			addLabel(primary["names"].Vector()[v], WidgetLayout::font(primary["font"], FONT_MEDIUM), WidgetLayout::color(primary["color"], Colors::WHITE),
				inkHeroText("primary." + std::to_string(v)));
		const int bonus = curHero->getPrimSkillLevel(PrimarySkill(v)) - curHero->getBasePrimarySkillValue(PrimarySkill(v));
		if(bonus == 0 || v >= static_cast<int>(primary["bonus"].Vector().size()))
			continue;
		const Point at = WidgetLayout::point(primary["bonus"].Vector()[v], Point());
		const JsonNode & back = primary["bonusBack"];
		if(!back["image"].isNull())
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(back["image"]), at + Point(static_cast<int>(back["dx"].Integer()), static_cast<int>(back["dy"].Integer()))));
		inkParts.push_back(std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(primary["bonusFont"], FONT_SMALL), ETextAlignment::CENTER,
			WidgetLayout::color(bonus > 0 ? primary["bonusColor"] : primary["minusColor"], Colors::WHITE), (bonus > 0 ? "+" : "−") + std::to_string(std::abs(bonus))));
	}

	// 专精：小字“专精”，名后跟一句短说明（没有短说明时不写）
	const JsonNode & spec = config["specialty"];
	addLabel(spec["caption"], FONT_TINY, Colors::WHITE, inkHeroText("specialty"));
	const std::string specText = curHero->getHeroType()->getSpecialtyTooltipTranslated();
	if(!specText.empty())
	{
		const JsonNode & nameNode = heroLayout()["specialty"]["name"];
		const Point nameAt = WidgetLayout::point(nameNode, Point());
		const JsonNode & desc = spec["desc"];
		const int x = nameAt.x + inkTextWidth(WidgetLayout::font(nameNode["font"], FONT_SMALL), curHero->getHeroType()->getSpecialtyNameTranslated()) + static_cast<int>(desc["gap"].Integer());
		const int maxWidth = desc["maxWidth"].isNull() ? 0 : std::max(20, static_cast<int>(desc["maxWidth"].Integer()) - (x - nameAt.x));
		inkParts.push_back(std::make_shared<CLabel>(x, nameAt.y + static_cast<int>(desc["dy"].Integer()), WidgetLayout::font(desc["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(desc["color"], Colors::WHITE), specText, maxWidth));
	}

	// 道心、气运：名与“坚定 +2”这样的一句
	for(bool isMorale : {true, false})
	{
		const JsonNode & node = config[isMorale ? "morale" : "luck"];
		if(!morale || node.isNull()) // 道心、气运停用（P5）
			continue;
		const std::string key = isMorale ? "morale" : "luck";
		addLabel(node["name"], FONT_TINY, Colors::WHITE, inkHeroText(key));
		TConstBonusListPtr modifiers = std::make_shared<const BonusList>();
		const int value = std::clamp(isMorale ? curHero->moraleValAndBonusList(modifiers) : curHero->luckValAndBonusList(modifiers), -3, 3);
		std::string text = inkHeroText(key + "." + std::to_string(value));
		if(value != 0)
			text += " " + std::string(value > 0 ? "+" : "−") + std::to_string(std::abs(value));
		const JsonNode & valueNode = node["value"];
		inkParts.push_back(WidgetLayout::label(valueNode, Point(), FONT_SMALL, ETextAlignment::TOPLEFT,
			WidgetLayout::color(value > 0 ? valueNode["color"] : (value < 0 ? valueNode["minusColor"] : valueNode["zeroColor"]), Colors::WHITE), text));
	}

	// 修为、灵力条：填充图按比例裁
	auto bar = [this](const JsonNode & node, double ratio)
	{
		const ImagePath fillPath = ImagePath::fromJson(node["fill"]);
		if(fillPath.empty() || ratio <= 0)
			return;
		auto fill = ENGINE->renderHandler().loadImage(fillPath, EImageBlitMode::COLORKEY);
		const Point fillSize = fill->dimensions();
		const int width = std::clamp(static_cast<int>(std::lround(fillSize.x * std::min(1.0, ratio))), 1, fillSize.x);
		const Point at = WidgetLayout::point(node, Point());
		inkParts.push_back(std::make_shared<CPicture>(fill, Rect(0, 0, width, fillSize.y), at.x, at.y));
	};
	if(cultivates)
	{
		// 修为 0–100；圆满（或闭关中）用 "fullFill"
		const JsonNode & expNode = config["experience"];
		const bool full = curHero->cultivation.progress >= 100 || curHero->cultivation.inSeclusion();
		JsonNode fillNode = expNode;
		if(full && expNode["fullFill"].isString())
			fillNode["fill"] = expNode["fullFill"];
		bar(fillNode, curHero->cultivation.progress / 100.0);
		buildInkCultivation();
	}
	else
	{
		const auto nextExp = LIBRARY->heroh->reqExp(curHero->level + 1);
		bar(config["experience"], nextExp > 0 ? static_cast<double>(curHero->exp) / nextExp : 1.0);
	}
	bar(config["mana"], curHero->manaLimit() > 0 ? static_cast<double>(curHero->mana) / curHero->manaLimit() : 0.0);

	// 身上法器名（按品级分色）
	const JsonNode & names = config["artifactNames"];
	for(const JsonNode & entry : names["slots"].Vector())
	{
		const auto * art = curHero->getArt(ArtifactPosition(static_cast<int>(entry["slot"].Integer())));
		if(!art)
			continue;
		inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(entry["x"].Integer()), static_cast<int>(entry["y"].Integer()), WidgetLayout::font(names["font"], FONT_TINY),
			ETextAlignment::TOPCENTER, WidgetLayout::color(names["colors"][InkHud::artifactClassKey(art->getType())], Colors::WHITE), art->getType()->getNameTranslated(), 76));
	}

	// 计数：功法 已悟 / 上限，储物袋 件数 / 容量，麾下修士 人数 / 上限
	const auto & engineSettings = *LIBRARY->engineSettings();
	auto count = [](int have, int cap){ return cap > 0 ? std::to_string(have) + " / " + std::to_string(cap) : std::to_string(have); };
	if(inkTechniques)
		buildInkTechniques();
	else
		addLabel(config["skillsCount"], FONT_SMALL, Colors::WHITE,
			count(static_cast<int>(curHero->secSkills.size()), engineSettings.getInteger(EGameSettings::HEROES_SKILL_PER_HERO)));
	addLabel(config["backpackCount"], FONT_SMALL, Colors::WHITE,
		count(static_cast<int>(curHero->artifactsInBackpack.size()), engineSettings.getInteger(EGameSettings::HEROES_BACKPACK_CAP)));
	// 麾下修士数："afterList" 时跟在头像列表最后一枚后面（x 为离它的距离）
	const JsonNode & heroCount = config["heroCount"];
	if(!heroCount.isNull())
	{
		MetaString heroes = MetaString::createFromTextID("vcmi.inkHero.heroCount");
		heroes.replaceRawString(count(GAME->interface()->cb->howManyHeroes(false), engineSettings.getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP)));
		Point at = WidgetLayout::point(heroCount, Point());
		if(heroCount["afterList"].Bool() && !heroList.empty())
			at.x += heroList.back()->pos.x + heroList.back()->pos.w - pos.x;
		inkParts.push_back(std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(heroCount["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(heroCount["color"], Colors::WHITE), heroes.toString(&GAME->translator())));
	}
}

/// 英雄技能体系 P5（2026-12-15）：修为块下半截，布局 "ink"."experience"：
/// "line"{x,y,font,color,maxWidth}（平时、圆满的一句）、"seal"{image,x,y}（闭关小印）、"sealLine"{x,y,...}（闭关中的一句）、
/// "start"{x,y,image}（闭关突破）、"end"{x,y,image}（提前出关）。只有本方英雄显示键
void CHeroWindow::buildInkCultivation()
{
	const JsonNode & node = heroLayout()["ink"]["experience"];
	const auto rules = CultivationRules::get(GAME->interface()->cb->getSettings());
	const auto & state = curHero->cultivation;
	const int realm = CultivationLogic::heroRealm(*rules, curHero);
	const std::string next = CultivationUI::realmName(realm + 1);
	const bool own = curHero->getOwner() == GAME->interface()->playerID;
	auto line = [this](const JsonNode & lineNode, const std::string & text)
	{
		if(lineNode.isNull())
			return;
		const Point at = WidgetLayout::point(lineNode, Point());
		const int width = lineNode["maxWidth"].isNumber() ? static_cast<int>(lineNode["maxWidth"].Integer()) : 220;
		inkParts.push_back(std::make_shared<CMultiLineLabel>(Rect(at, Point(width, 34)), WidgetLayout::font(lineNode["font"], FONT_TINY),
			ETextAlignment::TOPLEFT, WidgetLayout::color(lineNode["color"], Colors::WHITE), text));
	};
	auto button = [this](const JsonNode & buttonNode, const std::string & hover, std::function<void()> onClick)
	{
		if(buttonNode.isNull())
			return;
		auto result = std::make_shared<CButton>(WidgetLayout::point(buttonNode, Point()), AnimationPath::fromJson(buttonNode["image"]),
			CButton::tooltip(hover), onClick);
		result->setHoverable(true);
		inkParts.push_back(result);
	};

	MetaString text;
	if(state.inSeclusion())
	{
		if(auto seal = InkHud::Sprite::read(node["seal"]).create())
			inkParts.push_back(seal);
		text.appendTextID("vcmi.inkHero.seclusion");
		text.replaceNumber(state.seclusionTurnsLeft);
		text.replaceRawString(next);
		line(node["sealLine"], text.toString(&GAME->translator()));
		if(own)
		{
			const CGHeroInstance * hero = curHero;
			button(node["end"], inkHeroText("seclusion.endHover"), [hero](){ CultivationUI::askEndSeclusion(hero); });
		}
		return;
	}
	const auto check = CultivationLogic::canStartSeclusion(curHero, CultivationLogic::heroSectTown(curHero), GAME->interface()->cb->getResourceAmount());
	if(check == CultivationLogic::ESeclusionCheck::MAX_REALM)
	{
		text.appendTextID("vcmi.inkHero.progress.top");
		text.replaceRawString(CultivationUI::realmName(realm));
	}
	else if(state.progress < rules->heroMaxProgress)
	{
		text.appendTextID("vcmi.inkHero.progress.note");
		text.replaceRawString(next);
	}
	else if(check == CultivationLogic::ESeclusionCheck::OK || check == CultivationLogic::ESeclusionCheck::NO_RESOURCES)
	{
		text.appendTextID("vcmi.inkHero.progress.full");
		text.replaceNumber(CultivationLogic::breakthroughTurns(*rules, curHero));
		text.replaceRawString(next);
		if(own)
		{
			const CGHeroInstance * hero = curHero;
			button(node["start"], inkHeroText("seclusion.startHover"), [hero](){ CultivationUI::askStartSeclusion(hero); });
		}
	}
	else
	{
		text.appendTextID("vcmi.inkHero.progress.fullAway");
		text.replaceRawString(next);
	}
	line(node["line"], text.toString(&GAME->translator()));
}

/// 英雄技能体系 P5（2026-12-15）：功法格，布局 "techniques"：
/// "active"[4]{x,y}、"passive"[2]{x,y}（格左上角）；"tile"（格边长）；"frames"[6]（0 未解锁，1–5 按解锁境界）；"icon"{dx,dy}；
/// "name"{dy,font,color,width}；"sub"{dy,font,color,manaColor,kindColor}；"lockRealm"{dy,font,colors[5]}；"lockText"{dy,font,color}；
/// "trigger"{image,dx,dy}（流派招牌功法的“精”字小印）。计数在 "ink"."skillsCount"
void CHeroWindow::buildInkTechniques()
{
	const JsonNode & config = heroLayout()["techniques"];
	const auto slots = CultivationUI::techniqueSlots(curHero);
	const int tile = config["tile"].isNumber() ? static_cast<int>(config["tile"].Integer()) : 53;
	const JsonNode & nameNode = config["name"];
	const JsonNode & subNode = config["sub"];
	const JsonNode & lockNode = config["lockRealm"];
	const JsonNode & lockText = config["lockText"];
	auto num = [](const JsonNode & n){ return n.isNumber() ? static_cast<int>(n.Integer()) : 0; };
	auto centered = [&](const Point & at, const JsonNode & textNode, EFonts fallback, const JsonNode & color, const std::string & value)
	{
		inkParts.push_back(std::make_shared<CLabel>(at.x + tile / 2, at.y + num(textNode["dy"]), WidgetLayout::font(textNode["font"], fallback),
			ETextAlignment::TOPCENTER, WidgetLayout::color(color, Colors::WHITE), value));
	};
	auto frame = [&](int index, const Point & at)
	{
		const auto & frames = config["frames"].Vector();
		if(index < static_cast<int>(frames.size()))
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[index]), at));
	};
	auto place = [&](const CultivationUI::TechniqueSlot & slot, const JsonNode & posNode)
	{
		const Point at = WidgetLayout::point(posNode, Point());
		if(slot.skill == SecondarySkill::NONE)
		{
			frame(0, at);
			centered(at, lockText, FONT_TINY, lockText["color"], inkHeroText("technique.none"));
			return;
		}
		const int realmIndex = std::clamp(slot.realm, 1, 5);
		const std::string realmText = CultivationUI::realmName(slot.realm);
		const SecondarySkill skill = slot.skill;
		if(!slot.learned)
		{
			// 未解锁：暗格里写解锁境界，格下“元婴领悟”；右键看功法说明
			frame(0, at);
			const auto & colors = lockNode["colors"].Vector();
			centered(at, lockNode, FONT_MEDIUM, realmIndex - 1 < static_cast<int>(colors.size()) ? colors[realmIndex - 1] : lockNode["color"], realmText);
			MetaString locked = MetaString::createFromTextID("vcmi.inkHero.technique.locked");
			locked.replaceRawString(realmText);
			centered(at, lockText, FONT_TINY, lockText["color"], locked.toString(&GAME->translator()));
			MetaString popup;
			popup.appendRawString(skill.toSkill()->getDescriptionTranslated(MasteryLevel::BASIC));
			popup.appendRawString("\n\n");
			popup.appendTextID("vcmi.inkHero.technique.lockedHint");
			popup.replaceRawString(realmText);
			const std::string popupText = popup.toString(&GAME->translator());
			inkParts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(tile, tile)), nullptr, [skill, popupText]()
			{
				CRClickPopup::createAndPush(popupText, std::make_shared<CComponent>(ComponentType::SEC_SKILL, skill, MasteryLevel::BASIC));
			}, skill.toSkill()->getNameTranslated()));
			return;
		}
		frame(realmIndex, at);
		const JsonNode & icon = config["icon"];
		inkParts.push_back(std::make_shared<CSecSkillPlace>(at + Point(num(icon["dx"]), num(icon["dy"])), CSecSkillPlace::ImageSize::MEDIUM, skill, MasteryLevel::BASIC));
		if(slot.trigger)
			if(auto mark = InkHud::Sprite::read(config["trigger"]).create(at))
				inkParts.push_back(mark);
		centered(at, nameNode, FONT_SMALL, nameNode["color"], skill.toSkill()->getNameTranslated());
		std::string sub = inkHeroText("technique.entry") + "　";
		const std::string dim = slot.mana > 0 ? subNode["manaColor"].String() : subNode["kindColor"].String();
		if(slot.mana > 0)
		{
			MetaString mana = MetaString::createFromTextID("vcmi.inkHero.technique.mana");
			mana.replaceNumber(slot.mana);
			sub += "{" + dim + "|" + mana.toString(&GAME->translator()) + "}";
		}
		else
			sub += "{" + dim + "|" + inkHeroText(slot.aura ? "technique.aura" : "technique.passive") + "}";
		centered(at, subNode, FONT_TINY, subNode["color"], sub);
	};
	const auto & active = config["active"].Vector();
	const auto & passive = config["passive"].Vector();
	for(size_t i = 0; i < slots.active.size() && i < active.size(); ++i)
		place(slots.active[i], active[i]);
	for(size_t i = 0; i < slots.passive.size() && i < passive.size(); ++i)
		place(slots.passive[i], passive[i]);

	const JsonNode & countNode = heroLayout()["ink"]["skillsCount"];
	if(!countNode.isNull())
	{
		MetaString counts = MetaString::createFromTextID("vcmi.inkHero.techniques");
		counts.replaceNumber(slots.activeLearned);
		counts.replaceNumber(slots.passiveLearned);
		inkParts.push_back(WidgetLayout::label(countNode, Point(), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE, counts.toString(&GAME->translator())));
	}
}

void CHeroWindow::dismissCurrent()
{
	GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->allTexts[22], [this]()
		{
			arts->putBackPickedArtifact();
			close();
			GAME->interface()->cb->dismissHero(curHero);
			arts->setHero(nullptr);
		}, nullptr);
}

void CHeroWindow::createBackpackWindow()
{
	// 有水墨储物袋布局（gameWindows.json "backpack"."ink"）时开整屏水墨页，否则原版
	if(CInkBackpackWindow::open(curHero))
		return;
	ENGINE->windows().createAndPushWindow<CHeroBackpackWindow>(curHero, artSets);
}

void CHeroWindow::commanderWindow()
{
	const auto pickedArtInst = getPickedArtifact();
	const auto hero = getHeroPickedArtifact();

	if(pickedArtInst)
	{
		const auto freeSlot = ArtifactUtils::getArtAnyPosition(curHero->getCommander(), pickedArtInst->getTypeId());
		if(vstd::contains(ArtifactUtils::commanderSlots(), freeSlot)) // We don't want to put it in commander's backpack!
		{
			ArtifactLocation dst(curHero->id, freeSlot);
			dst.creature = SlotID::COMMANDER_SLOT_PLACEHOLDER;
			GAME->interface()->cb->swapArtifacts(ArtifactLocation(hero->id, ArtifactPosition::TRANSITION_POS), dst);
		}
	}
	else
	{
		ENGINE->windows().createAndPushWindow<CStackWindow>(curHero->getCommander(), false);
	}
}

void CHeroWindow::updateGarrisons()
{
	garr->recreateSlots();
	if(morale)
		morale->set(curHero);
}

bool CHeroWindow::holdsGarrison(const CArmedInstance * army)
{
	return army == curHero;
}
