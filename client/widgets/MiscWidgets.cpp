/*
 * MiscWidgets.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "MiscWidgets.h"

#include "CComponent.h"

#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/CursorHandler.h"

#include "../CMT.h"
#include "../CPlayerInterface.h"
#include "../PlayerLocalState.h"
#include "../gui/WindowHandler.h"
#include "events/InputHandler.h"
#include "../windows/CMarketWindow.h"
#include "CGarrisonInt.h"
#include "GraphicalPrimitiveCanvas.h"
#include "TextControls.h"
#include "../windows/CCastleInterface.h"
#include "../windows/wiki/WikiWindow.h"
#include "../windows/InfoWindows.h"
#include "../windows/cultivation/CultivationWindows.h"
#include "render/Canvas.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/faction/CTownHandler.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/mapObjects/CGCreature.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"

void CHoverableArea::hover (bool on)
{
	if (on)
		ENGINE->statusbar()->write(hoverText);
	else
		ENGINE->statusbar()->clearIfMatching(hoverText);
}

CHoverableArea::CHoverableArea()
{
	addUsedEvents(HOVER);
}

CHoverableArea::~CHoverableArea()
{
}

void LRClickableAreaWText::clickPressed(const Point & cursorPosition)
{
	if(!text.empty())
		GAME->interface()->showInfoDialog(text);
}
void LRClickableAreaWText::showPopupWindow(const Point & cursorPosition)
{
	if (!text.empty())
		CRClickPopup::createAndPush(text);
}

LRClickableAreaWText::LRClickableAreaWText()
{
	init();
}

LRClickableAreaWText::LRClickableAreaWText(const Rect &Pos, const std::string &HoverText, const std::string &ClickText)
{
	init();
	pos = Pos + pos.topLeft();
	hoverText = HoverText;
	text = ClickText;
}

LRClickableAreaWText::~LRClickableAreaWText()
{
}

void LRClickableAreaWText::init()
{
	addUsedEvents(LCLICK | SHOW_POPUP | HOVER);
}

void LRClickableAreaWTextComp::clickPressed(const Point & cursorPosition)
{
	std::vector<std::shared_ptr<CComponent>> comp(1, createComponent());
	GAME->interface()->showInfoDialog(text, comp);
}

LRClickableAreaWTextComp::LRClickableAreaWTextComp(const Rect &Pos, ComponentType BaseType)
	: LRClickableAreaWText(Pos)
{
	component.type = BaseType;
}

std::shared_ptr<CComponent> LRClickableAreaWTextComp::createComponent() const
{
	if(component.type != ComponentType::NONE)
		return std::make_shared<CComponent>(component);
	else
		return std::shared_ptr<CComponent>();
}

void LRClickableAreaWTextComp::showPopupWindow(const Point & cursorPosition)
{
	if(auto comp = createComponent())
	{
		CRClickPopup::createAndPush(text, CInfoWindow::TCompsInfo(1, comp));
		return;
	}

	LRClickableAreaWText::showPopupWindow(cursorPosition); //only if with-component variant not occurred
}

CHeroArea::CHeroArea(int x, int y, const CGHeroInstance * hero)
	: CIntObject(LCLICK | SHOW_POPUP | HOVER),
	hero(hero),
	clickFunctor(nullptr),
	clickRFunctor(nullptr)
{
	OBJECT_CONSTRUCTION;

	pos.x += x;
	pos.w = 58;
	pos.y += y;
	pos.h = 64;

	if(hero)
	{
		portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex());
		clickFunctor = [hero]() -> void
		{
			GAME->interface()->openHeroWindow(hero);
		};
	}
}

void CHeroArea::hidePortrait(const Point & size)
{
	if(portrait)
		portrait->disable();
	pos.w = size.x;
	pos.h = size.y;
}

void CHeroArea::addClickCallback(ClickFunctor callback)
{
	clickFunctor = callback;
}

void CHeroArea::addRClickCallback(ClickFunctor callback)
{
	clickRFunctor = callback;
}

void CHeroArea::clickPressed(const Point & cursorPosition)
{
	if(clickFunctor)
		clickFunctor();
}

void CHeroArea::showPopupWindow(const Point & cursorPosition)
{
	if(clickRFunctor)
		clickRFunctor();
}

void CHeroArea::hover(bool on)
{
	if (on && hero)
		ENGINE->statusbar()->write(hero->getObjectName().toString(&GAME->translator()));
	else
		ENGINE->statusbar()->clear();
}

void LRClickableAreaOpenTown::clickPressed(const Point & cursorPosition)
{
	if(town)
		GAME->interface()->openTownWindow(town);
}

LRClickableAreaOpenTown::LRClickableAreaOpenTown(const Rect & Pos, const CGTownInstance * Town)
	: LRClickableAreaWTextComp(Pos), town(Town)
{
}

void LRClickableArea::clickPressed(const Point & cursorPosition)
{
	if(onClick)
	{
		onClick();
		ENGINE->input().hapticFeedback();
	}
}

void LRClickableArea::showPopupWindow(const Point & cursorPosition)
{
	if(onPopup)
		onPopup();
}

LRClickableArea::LRClickableArea(const Rect & Pos, std::function<void()> onClick, std::function<void()> onPopup)
	: CIntObject(LCLICK | SHOW_POPUP), onClick(onClick), onPopup(onPopup)
{
	pos = Pos + pos.topLeft();
}

void CMinorResDataBar::show(Canvas & to)
{
}

std::string CMinorResDataBar::buildDateString()
{
	auto calendar = GAME->interface()->cb->getCalendar();

	MetaString date;
	date.appendTextID("vcmi.adventureMap.dateFormat");
	date.replaceTokenTextID("%MONTH", "core.genrltxt.62");
	date.replaceTokenNumber("%MONTHNUMBER", calendar.getMonth());
	date.replaceTokenTextID("%WEEK", "core.genrltxt.63");
	date.replaceTokenNumber("%WEEKNUMBER", calendar.getWeek());
	date.replaceTokenTextID("%DAY", "core.genrltxt.64");
	date.replaceTokenNumber("%DAYNUMBER", calendar.getDayOfWeek());

	return date.toString(&GAME->translator());
}

void CMinorResDataBar::showAll(Canvas & to)
{
	CIntObject::showAll(to);

	for (GameResID i=EGameResID::WOOD; i<=EGameResID::GOLD; ++i)
	{
		std::string text = std::to_string(GAME->interface()->cb->getResourceAmount(i));

		Point target(pos.x + 50 + 76 * GameResID(i), pos.y + pos.h/2);

		to.drawText(target, FONT_SMALL, Colors::WHITE, ETextAlignment::CENTER, text);
	}

	Point target(pos.x+545+(pos.w-545)/2,pos.y+pos.h/2);

	to.drawText(target, FONT_SMALL, Colors::WHITE, ETextAlignment::CENTER, buildDateString());
}

CMinorResDataBar::CMinorResDataBar()
{
	OBJECT_CONSTRUCTION;

	pos.x = 7;
	pos.y = 575;

	background = std::make_shared<CPicture>(ImagePath::builtin("KRESBAR.bmp"));
	background->setPlayerColor(GAME->interface()->playerID);

	pos.w = background->pos.w;
	pos.h = background->pos.h;
}

CMinorResDataBar::~CMinorResDataBar() = default;

namespace
{
/// [{"x","y"}, ...]：按下标覆盖 fallback 里的点，多写的忽略、少写的保持原值
template<typename Container>
void readPoints(const JsonNode & node, Container & points)
{
	const auto & entries = node.Vector();
	for(size_t i = 0; i < std::min(entries.size(), std::size(points)); ++i)
		points[i] = WidgetLayout::point(entries[i], points[i]);
}

/// 原版写死的一段文字样式
WidgetLayout::TextStyle textStyle(const Point & position, EFonts font, ETextAlignment alignment, int maxWidth = 0)
{
	WidgetLayout::TextStyle result;
	result.position = position;
	result.font = font;
	result.alignment = alignment;
	result.color = Colors::WHITE;
	result.maxWidth = maxWidth;
	return result;
}

/// 原版兵数字幕在 CGarrisonSlot 里按排法写死（小图标 32×32）：
/// REVERSED_TWO_ROWS 排在图标下方居中，其余排在图标右下角
WidgetLayout::TextStyle garrisonCountOriginal(CGarrisonInt::ESlotsLayout layout)
{
	if(layout == CGarrisonInt::ESlotsLayout::REVERSED_TWO_ROWS)
		return textStyle(Point(32 / 2 + 1, 32 + 7), FONT_TINY, ETextAlignment::CENTER);
	return textStyle(Point(32, 32), FONT_TINY, ETextAlignment::BOTTOMRIGHT);
}
}

const ArmyTooltipLayout & ArmyTooltipLayout::original()
{
	static const ArmyTooltipLayout result = []()
	{
		ArmyTooltipLayout layout;
		layout.name = textStyle(Point(66, 3), FONT_SMALL, ETextAlignment::TOPLEFT);
		layout.slots = {Point(36, 73), Point(72, 73), Point(108, 73), Point(18, 122), Point(54, 122), Point(90, 122), Point(126, 122)};
		layout.count = textStyle(Point(17, 39), FONT_TINY, ETextAlignment::CENTER);
		return layout;
	}();
	return result;
}

ArmyTooltipLayout ArmyTooltipLayout::read(const JsonNode & node, const ArmyTooltipLayout & fallback)
{
	ArmyTooltipLayout result = fallback;
	if(!node.isStruct())
		return result;

	result.name = WidgetLayout::TextStyle::read(node["name"], fallback.name);
	readPoints(node["army"]["slots"], result.slots);
	result.count = WidgetLayout::TextStyle::read(node["army"]["count"], fallback.count);
	return result;
}

GarrisonLayout GarrisonLayout::original()
{
	GarrisonLayout result;
	result.position = Point(0, 73);
	result.layout = CGarrisonInt::ESlotsLayout::REVERSED_TWO_ROWS;
	result.interval = 4;
	return result;
}

GarrisonLayout GarrisonLayout::read(const JsonNode & node, const GarrisonLayout & fallback)
{
	GarrisonLayout result = fallback;
	if(!node.isStruct())
		return result;

	result.position = WidgetLayout::point(node, fallback.position);
	if(!node["interval"].isNull())
		result.interval = node["interval"].Integer();

	static const std::map<std::string, CGarrisonInt::ESlotsLayout> layouts = {
		{"oneRow", CGarrisonInt::ESlotsLayout::ONE_ROW},
		{"twoRows", CGarrisonInt::ESlotsLayout::TWO_ROWS},
		{"reversedTwoRows", CGarrisonInt::ESlotsLayout::REVERSED_TWO_ROWS}};
	if(node["layout"].isString() && layouts.count(node["layout"].String()))
		result.layout = layouts.at(node["layout"].String());

	if(node["secondRow"].isStruct())
		result.secondRow = WidgetLayout::point(node["secondRow"], Point());

	// 兵数字幕：写了 "count" 才接管，缺的项按所选排法的原版画法补齐
	if(node["count"].isStruct())
		result.count = WidgetLayout::TextStyle::read(node["count"], fallback.count.value_or(garrisonCountOriginal(result.layout)));
	return result;
}

const HeroTooltipLayout & HeroTooltipLayout::original(bool interactive)
{
	static const auto make = [](bool interactiveVersion)
	{
		// 拖兵版（CInteractableHeroTooltip）的名字、主属性、灵力比普通版高 1 像素
		const int shift = interactiveVersion ? -1 : 0;
		HeroTooltipLayout layout;
		layout.army = ArmyTooltipLayout::original();
		layout.army.name.position.y += shift;
		layout.portrait = Point(3, 2);
		layout.primarySkills = {Point(77, 60 + shift), Point(104, 60 + shift), Point(132, 60 + shift), Point(160, 60 + shift)};
		layout.primarySkillText = textStyle(Point(), FONT_SMALL, ETextAlignment::CENTER, 25);
		layout.mana = textStyle(Point(158, 100 + shift), FONT_TINY, ETextAlignment::CENTER, 30);
		layout.morale = Point(5, 74);
		layout.luck = Point(5, 91);
		layout.garrison = GarrisonLayout::original();
		return layout;
	};
	static const HeroTooltipLayout plain = make(false);
	static const HeroTooltipLayout interactiveLayout = make(true);
	return interactive ? interactiveLayout : plain;
}

HeroTooltipLayout HeroTooltipLayout::read(const JsonNode & node, const HeroTooltipLayout & fallback)
{
	HeroTooltipLayout result = fallback;
	if(!node.isStruct())
		return result;

	result.army = ArmyTooltipLayout::read(node, fallback.army);
	result.portrait = WidgetLayout::point(node["portrait"], fallback.portrait);
	readPoints(node["primarySkills"]["positions"], result.primarySkills);
	result.primarySkillText = WidgetLayout::TextStyle::read(node["primarySkills"], fallback.primarySkillText);
	result.mana = WidgetLayout::TextStyle::read(node["mana"], fallback.mana);
	result.morale = WidgetLayout::point(node["morale"], fallback.morale);
	result.luck = WidgetLayout::point(node["luck"], fallback.luck);
	result.garrison = GarrisonLayout::read(node["garrison"], fallback.garrison);
	return result;
}

const TownTooltipLayout & TownTooltipLayout::original(bool interactive)
{
	static const auto make = [](bool interactiveVersion)
	{
		TownTooltipLayout layout;
		layout.army = ArmyTooltipLayout::original();
		// 拖兵版（CInteractableTownTooltip）的名字比普通版高 1 像素
		if(interactiveVersion)
			layout.army.name.position.y -= 1;
		layout.townImage = Point(3, 2);
		layout.fort = Point(105, 31);
		layout.hall = Point(67, 31);
		layout.income = textStyle(Point(157, 58), FONT_TINY, ETextAlignment::CENTER);
		layout.garrisonedHero = Point(149, 76);
		layout.siloResource = Point(7, 81);
		layout.siloResourcePair = {Point(7, 75), Point(7, 88)};
		layout.marketArea = Rect(143, 31, 30, 34);
		layout.garrison = GarrisonLayout::original();
		return layout;
	};
	static const TownTooltipLayout plain = make(false);
	static const TownTooltipLayout interactiveLayout = make(true);
	return interactive ? interactiveLayout : plain;
}

TownTooltipLayout TownTooltipLayout::read(const JsonNode & node, const TownTooltipLayout & fallback)
{
	TownTooltipLayout result = fallback;
	if(!node.isStruct())
		return result;

	result.army = ArmyTooltipLayout::read(node, fallback.army);
	result.townImage = WidgetLayout::point(node["townImage"], fallback.townImage);
	result.fort = WidgetLayout::point(node["fort"], fallback.fort);
	result.hall = WidgetLayout::point(node["hall"], fallback.hall);
	result.income = WidgetLayout::TextStyle::read(node["income"], fallback.income);
	result.garrisonedHero = WidgetLayout::point(node["garrisonedHero"], fallback.garrisonedHero);
	result.siloResource = WidgetLayout::point(node["siloResource"], fallback.siloResource);
	readPoints(node["siloResourcePair"], result.siloResourcePair);
	result.marketArea = WidgetLayout::rect(node["marketArea"], fallback.marketArea);
	result.garrison = GarrisonLayout::read(node["garrison"], fallback.garrison);
	return result;
}

void BuildArmyStacksUI(const InfoAboutArmy& army, const std::vector<Point>& slotsPos, std::vector<std::shared_ptr<CAnimImage>>& icons, std::vector<std::shared_ptr<CLabel>>& subtitles,
	const WidgetLayout::TextStyle & countStyle = ArmyTooltipLayout::original().count)
{
	for(const auto& slot : army.army)
	{
		if(slot.first.getNum() >= GameConstants::ARMY_SIZE)
		{
			logGlobal->warn("%s has stack in slot %d", army.name.toString(&GAME->translator()), slot.first.getNum());
			continue;
		}

		// Creature icon
		icons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), slot.second.getType()->getIconIndex(), 0, slotsPos[slot.first.getNum()].x, slotsPos[slot.first.getNum()].y));

		// Subtitle
		std::string subtitle;
		if(army.army.isDetailed)
		{
			subtitle = TextOperations::formatMetric(slot.second.getCount(), 4);
		}
		else
		{
			//if =0 - we have no information about stack size at all
			if(slot.second.getCount())
			{
				if(settings["gameTweaks"]["numericCreaturesQuantities"].Bool())
				{
					subtitle = CCreature::getQuantityRangeStringForId((CCreature::CreatureQuantityId)slot.second.getCount());
				}
				else
				{
					subtitle = GAME->translator().translate("core.arraytxt", 171 + 3 * (slot.second.getCount()));
				}
			}
		}

		// 兵数字幕：countStyle.position 是相对兵格左上角的偏移（原版 17,39 tiny 白 居中）
		subtitles.push_back(countStyle.create(subtitle, slotsPos[slot.first.getNum()]));
	}
}

void CArmyTooltip::init(const InfoAboutArmy &army, const ArmyTooltipLayout & layout)
{
	OBJECT_CONSTRUCTION;

	title = layout.name.create(army.name.toString(&GAME->translator()));

	BuildArmyStacksUI(army, layout.slots, icons, subtitles, layout.count);
}

void CGarrisonTooltip::init(const InfoAboutArmy& army)
{
	OBJECT_CONSTRUCTION;

	title = std::make_shared<CLabel>(142, 26, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, army.name.toString(&GAME->translator()));

	std::vector<Point> slotsPos;
	slotsPos.push_back(Point(14, 48));
	slotsPos.push_back(Point(50, 48));
	slotsPos.push_back(Point(86, 48));
	slotsPos.push_back(Point(122, 48));
	slotsPos.push_back(Point(158, 48));
	slotsPos.push_back(Point(194, 48));
	slotsPos.push_back(Point(230, 48));

	BuildArmyStacksUI(army, slotsPos, icons, subtitles);
}

CArmyTooltip::CArmyTooltip(Point pos, const InfoAboutArmy & army, const ArmyTooltipLayout & layout):
	CIntObject(0, pos)
{
	init(army, layout);
}

CGarrisonTooltip::CGarrisonTooltip(Point pos, const InfoAboutArmy & army)
	: CIntObject(0, pos)
{
	init(army);
}

CArmyTooltip::CArmyTooltip(Point pos, const CArmedInstance * army, const ArmyTooltipLayout & layout):
	CIntObject(0, pos)
{
	init(InfoAboutArmy(army, true), layout);
}

namespace
{
/// 英雄简介的主属性、灵力、士气、幸运（普通版与拖兵版共用，坐标来自各自的布局）
void buildHeroDetails(const InfoAboutHero & hero, const HeroTooltipLayout & layout, std::vector<std::shared_ptr<CLabel>> & labels,
	std::shared_ptr<CAnimImage> & morale, std::shared_ptr<CAnimImage> & luck)
{
	for(size_t i = 0; i < layout.primarySkills.size() && i < hero.details->primskills.size(); ++i)
	{
		WidgetLayout::TextStyle style = layout.primarySkillText;
		style.position = layout.primarySkills[i];
		labels.push_back(style.create(std::to_string(hero.details->primskills[i])));
	}

	labels.push_back(layout.mana.create(std::to_string(hero.details->mana)));

	if(CultivationUI::moraleLuckHidden()) // 士气、运气停用（英雄技能体系 P5）
		return;
	morale = std::make_shared<CAnimImage>(AnimationPath::builtin("IMRL22"), std::clamp(hero.details->morale + 3, 0, 6), 0, layout.morale.x, layout.morale.y);
	luck = std::make_shared<CAnimImage>(AnimationPath::builtin("ILCK22"), std::clamp(hero.details->luck + 3, 0, 6), 0, layout.luck.x, layout.luck.y);
}
}

void CHeroTooltip::init(const InfoAboutHero & hero, const HeroTooltipLayout & layout)
{
	OBJECT_CONSTRUCTION;
	portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), hero.getIconIndex(), 0, layout.portrait.x, layout.portrait.y);

	if(hero.details)
		buildHeroDetails(hero, layout, labels, morale, luck);
}

CHeroTooltip::CHeroTooltip(Point pos, const InfoAboutHero &hero, const HeroTooltipLayout & layout):
	CArmyTooltip(pos, hero, layout.army)
{
	init(hero, layout);
}

// delegates rather than building InfoAboutHero twice - once for the army part and once for the
// hero part. Each one queries the bonus system for luck, morale and all four primary skills
CHeroTooltip::CHeroTooltip(Point pos, const CGHeroInstance * hero, const HeroTooltipLayout & layout):
	CHeroTooltip(pos, InfoAboutHero(hero, InfoAboutHero::EInfoLevel::DETAILED), layout)
{
}

CInteractableHeroTooltip::CInteractableHeroTooltip(Point pos, const CGHeroInstance * hero, const HeroTooltipLayout & layout)
{
	init(InfoAboutHero(hero, InfoAboutHero::EInfoLevel::DETAILED), layout);

	OBJECT_CONSTRUCTION;
	const auto & cfg = layout.garrison;
	garrison = std::make_shared<CGarrisonInt>(pos + cfg.position, cfg.interval, Point(0, 0), hero, nullptr, true, true, cfg.layout, cfg.count, cfg.secondRow);
}

void CInteractableHeroTooltip::init(const InfoAboutHero & hero, const HeroTooltipLayout & layout)
{
	OBJECT_CONSTRUCTION;
	portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), hero.getIconIndex(), 0, layout.portrait.x, layout.portrait.y);
	title = layout.army.name.create(hero.name.toString(&GAME->translator()));

	if(hero.details)
		buildHeroDetails(hero, layout, labels, morale, luck);
}

namespace
{
/// 城镇简介里的大厅图标后面那组：收入、驻城英雄标记、资源仓（普通版与拖兵版共用）
void buildTownDetails(const InfoAboutTown & town, const TownTooltipLayout & layout, std::shared_ptr<CLabel> & income,
	std::shared_ptr<CPicture> & garrisonedHero, std::shared_ptr<CAnimImage> & res1, std::shared_ptr<CAnimImage> & res2)
{
	if(town.details->goldIncome)
		income = layout.income.create(std::to_string(town.details->goldIncome));

	if(town.details->garrisonedHero) //garrisoned hero icon
		garrisonedHero = std::make_shared<CPicture>(ImagePath::builtin("TOWNQKGH"), layout.garrisonedHero.x, layout.garrisonedHero.y);

	if(town.details->customRes)//silo is built
	{
		if(town.tType->primaryRes == EGameResID::WOOD_AND_ORE )// wood & ore
		{
			const auto & pair = layout.siloResourcePair;
			res1 = std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), GameResID(EGameResID::WOOD), 0, pair[0].x, pair[0].y);
			res2 = std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), GameResID(EGameResID::ORE), 0, pair[1].x, pair[1].y);
		}
		else
		{
			res1 = std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), town.tType->primaryRes, 0, layout.siloResource.x, layout.siloResource.y);
		}
	}
}
}

void CTownTooltip::init(const InfoAboutTown & town, const TownTooltipLayout & layout)
{
	OBJECT_CONSTRUCTION;

	//order of icons in def: fort, citadel, castle, no fort
	size_t fortIndex = town.fortLevel ? town.fortLevel - 1 : 3;

	fort = std::make_shared<CAnimImage>(AnimationPath::builtin("ITMCLS"), fortIndex, 0, layout.fort.x, layout.fort.y);

	assert(town.tType);

	// 城镇图的帧按“有无城堡”“本回合是否已建”区分，没有单独的已建标记
	size_t iconIndex = town.tType->clientInfo.icons[town.fortLevel > 0][town.built >= GAME->interface()->cb->getSettings().getInteger(EGameSettings::TOWNS_BUILDINGS_PER_TURN_CAP)];

	build = std::make_shared<CAnimImage>(AnimationPath::builtin("itpt"), iconIndex, 0, layout.townImage.x, layout.townImage.y);

	if(town.details)
	{
		hall = std::make_shared<CAnimImage>(AnimationPath::builtin("ITMTLS"), town.details->hallLevel, 0, layout.hall.x, layout.hall.y);
		buildTownDetails(town, layout, income, garrisonedHero, res1, res2);
	}
}

CTownTooltip::CTownTooltip(Point pos, const InfoAboutTown & town, const TownTooltipLayout & layout)
	: CArmyTooltip(pos, town, layout.army)
{
	init(town, layout);
}

CTownTooltip::CTownTooltip(Point pos, const CGTownInstance * town, const TownTooltipLayout & layout)
	: CArmyTooltip(pos, InfoAboutTown(town, true), layout.army)
{
	init(InfoAboutTown(town, true), layout);
}

CInteractableTownTooltip::CInteractableTownTooltip(Point pos, const CGTownInstance * town, const TownTooltipLayout & layout)
{
	init(town, layout);

	OBJECT_CONSTRUCTION;
	const auto & cfg = layout.garrison;
	garrison = std::make_shared<CGarrisonInt>(pos + cfg.position, cfg.interval, Point(0, 0), town->getUpperArmy(), nullptr, true, true, cfg.layout, cfg.count, cfg.secondRow);
}

void CInteractableTownTooltip::init(const CGTownInstance * town, const TownTooltipLayout & layout)
{
	OBJECT_CONSTRUCTION;

	const InfoAboutTown townInfo = InfoAboutTown(town, true);
	ObjectInstanceID townId = town->id;

	//order of icons in def: fort, citadel, castle, no fort
	size_t fortIndex = townInfo.fortLevel ? townInfo.fortLevel - 1 : 3;

	fort = std::make_shared<CAnimImage>(AnimationPath::builtin("ITMCLS"), fortIndex, 0, layout.fort.x, layout.fort.y);
	// 快捷点击区跟着各自的图标走（尺寸按原版图标）
	fastArmyPurchase = std::make_shared<LRClickableArea>(Rect(layout.fort, Point(34, 34)), [townId]()
	{
		std::vector<const CGTownInstance*> towns = GAME->interface()->cb->getTownsInfo(true);
		for(auto & town : towns)
		{
			if(town->id == townId)
				std::make_shared<CCastleBuildings>(town)->enterToTheQuickRecruitmentWindow();
		}
	});
	{
		const std::string factionKey = town->getTown()->faction->getJsonKey();
		fastWiki = std::make_shared<LRClickableArea>(Rect(layout.townImage, Point(58, 64)), [factionKey]()
		{
			ENGINE->windows().createAndPushWindow<WikiWindow>(
				WikiWindow::Style::BROWN,
				WikiEntryKey{WikiCategory::TOWN, factionKey});
		}, [town]{
			if(!town->getFaction()->getDescriptionTranslated().empty())
				CRClickPopup::createAndPush(town->getFaction()->getDescriptionTranslated());
		});
	}
	fastMarket = std::make_shared<LRClickableArea>(layout.marketArea, []()
	{
		std::vector<const CGTownInstance*> towns = GAME->interface()->cb->getTownsInfo(true);
		for(auto & town : towns)
		{
			if(town->hasBuilt(BuildingID::MARKETPLACE))
			{
				ENGINE->windows().createAndPushWindow<CMarketWindow>(town, nullptr, nullptr, EMarketMode::RESOURCE_RESOURCE);
				return;
			}
		}
		GAME->interface()->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.adventureMap.noTownWithMarket"));
	});

	assert(townInfo.tType);

	size_t iconIndex = townInfo.tType->clientInfo.icons[townInfo.fortLevel > 0][townInfo.built >= GAME->interface()->cb->getSettings().getInteger(EGameSettings::TOWNS_BUILDINGS_PER_TURN_CAP)];

	build = std::make_shared<CAnimImage>(AnimationPath::builtin("itpt"), iconIndex, 0, layout.townImage.x, layout.townImage.y);
	title = layout.army.name.create(townInfo.name.toString(&GAME->translator()));

	if(townInfo.details)
	{
		hall = std::make_shared<CAnimImage>(AnimationPath::builtin("ITMTLS"), townInfo.details->hallLevel, 0, layout.hall.x, layout.hall.y);
		fastTownHall = std::make_shared<LRClickableArea>(Rect(layout.hall, Point(34, 34)), [townId]()
		{
			std::vector<const CGTownInstance*> towns = GAME->interface()->cb->getTownsInfo(true);
			for(auto & town : towns)
			{
				if(town->id == townId)
					std::make_shared<CCastleBuildings>(town)->enterTownHall();
			}
		});

		buildTownDetails(townInfo, layout, income, garrisonedHero, res1, res2);
	}
}

CreatureTooltip::CreatureTooltip(Point pos, const CGCreature * creature)
{
	OBJECT_CONSTRUCTION;

	int32_t creatureIconIndex = creature->getCreature()->getIconIndex();

	creatureImage = std::make_shared<CAnimImage>(AnimationPath::builtin("TWCRPORT"), creatureIconIndex);
	creatureImage->center(Point(parent->pos.x + parent->pos.w / 2, parent->pos.y + creatureImage->pos.h / 2 + 11));

	bool isHeroSelected = GAME->interface()->localState->getCurrentHero() != nullptr;
	std::string textContent = (isHeroSelected
			? creature->getPopupText(GAME->interface()->localState->getCurrentHero())
			: creature->getPopupText(GAME->interface()->playerID)).toString(&GAME->translator());

	//TODO: window is bigger than OH3
	//TODO: vertical alignment does not match H3. Commented below example that matches H3 for creatures count but supports only 1 line:
	/*std::shared_ptr<CLabel> = std::make_shared<CLabel>(parent->pos.w / 2, 103,
			FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, creature->getHoverText(GAME->interface()->playerID));*/

	tooltipTextbox = std::make_shared<CTextBox>(textContent, Rect(15, 95, 230, 150), 0, FONT_SMALL, ETextAlignment::TOPCENTER, Colors::WHITE);
}

void CreatureTooltip::setTextColor(const ColorRGBA & color, const ColorRGBA & highlight)
{
	tooltipTextbox->label->setColor(color);
	tooltipTextbox->label->highlightColor = highlight;
}

void CreatureTooltip::setPlate(const ColorRGBA & fill, const ColorRGBA & border, int pad)
{
	plateFill = fill;
	plateBorder = border;
	platePad = pad;
}

std::optional<int> CreatureTooltip::textBottom() const
{
	if(tooltipTextbox->slider)
		return std::nullopt;
	return tooltipTextbox->label->pos.y + tooltipTextbox->label->textSize.y;
}

void CreatureTooltip::showAll(Canvas & to)
{
	if(plateFill)
	{
		const Rect plate = Rect::createAround(creatureImage->pos, platePad);
		to.drawColorBlended(plate, *plateFill);
		to.drawBorder(plate, plateBorder);
	}
	CIntObject::showAll(to);
}

void CreatureTooltip::show(Canvas & to)
{
	// fixes scrolling of textbox (#5076)
	setRedrawParent(true);
	redraw();

	CIntObject::show(to);
}

void MoraleLuckBox::set(const AFactionMember * node)
{
	OBJECT_CONSTRUCTION;

	const std::array textId = {62, 88}; //eg %s \n\n\n {Current Luck Modifiers:}
	const int noneTxtId = 108; //Russian version uses same text for neutral morale\luck
	const std::array neutralDescr = {60, 86}; //eg {Neutral Morale} \n\n Neutral morale means your armies will neither be blessed with extra attacks or freeze in combat.
	const std::array componentType = {ComponentType::LUCK, ComponentType::MORALE};
	const std::array hoverTextBase = {7, 4};
	TConstBonusListPtr modifierList = std::make_shared<const BonusList>();

	component.value = 0;

	// 英雄技能体系 P5：士气、运气停用（骰子表为空）时整块不显示，各窗口的道心 / 气运格都走这里
	if(CultivationUI::moraleLuckHidden())
	{
		image.reset();
		label.reset();
		hoverText.clear();
		text.clear();
		disable();
		return;
	}

	if(node)
		component.value = morale ? node->moraleValAndBonusList(modifierList) : node->luckValAndBonusList(modifierList);

	int mrlt = (component.value>0)-(component.value<0); //signum: -1 - bad luck / morale, 0 - neutral, 1 - good
	hoverText = GAME->translator().translate("core.heroscrn", hoverTextBase[morale] - mrlt);
	component.type = componentType[morale];
	MetaString description = MetaString::createFromTextID("core.arraytxt", textId[morale]);
	description.replaceTextID("core.arraytxt", neutralDescr[morale] - mrlt);
	text = description.toString(&GAME->translator());

	if (morale && node && node->unaffectedByMorale())
	{
		text += LIBRARY->generaltexth->translate("core.arraytxt.113"); //unaffected by morale
		component.value = 0;
	}
	else if(morale && node && node->getBonusBearer()->hasBonusOfType(BonusType::NO_MORALE))
	{
		auto noMorale = node->getBonusBearer()->getBonus(Selector::type()(BonusType::NO_MORALE));
		if(GAME->interface())
			text += "\n" + noMorale->Description(GAME->interface()->cb.get());
		component.value = 0;
	}
	else if (!morale && node && node->getBonusBearer()->hasBonusOfType(BonusType::NO_LUCK))
	{
		auto noLuck = node->getBonusBearer()->getBonus(Selector::type()(BonusType::NO_LUCK));
		if(GAME->interface())
			text += "\n" + noLuck->Description(GAME->interface()->cb.get());
		component.value = 0;
	}
	else
	{
		std::string addInfo = "";
		for(auto & bonus : * modifierList)
		{
			if(GAME->interface() && bonus->val) {
				const std::string& bonusDescription = bonus->Description(GAME->interface()->cb.get());
				//arraytxt already contains \n
				if (bonusDescription.size() && bonusDescription[0] != '\n')
					addInfo += '\n';
				addInfo += bonusDescription;
			}
		}
		text = addInfo.empty() 
			? text + GAME->translator().translate("core.arraytxt", noneTxtId) 
			: text + addInfo;
	}
	std::string imageName;
	if (small)
		imageName = morale ? "IMRL30": "ILCK30";
	else
		imageName = morale ? "IMRL42" : "ILCK42";

	image = std::make_shared<CAnimImage>(customImage.empty() ? AnimationPath::builtin(imageName) : customImage, std::clamp(*component.value + 3, 0, 6));
	// 换了图（水墨版朱印）时贴框左上角、不写数字：旁边的字由窗口自己写；框可以比图宽，悬停区连字一起
	if(!customImage.empty())
		return;
	image->moveBy(Point(pos.w/2 - image->pos.w/2, pos.h/2 - image->pos.h/2)); //center icon
	if(settings["general"]["enableUiEnhancements"].Bool())
		label = std::make_shared<CLabel>((image->pos.topLeft() - pos.topLeft()).x + (small ? 28 : 40), (image->pos.topLeft() - pos.topLeft()).y + (small ? 20 : 38), EFonts::FONT_TINY, ETextAlignment::BOTTOMRIGHT, Colors::WHITE, std::to_string(modifierList->totalValue()));
}

MoraleLuckBox::MoraleLuckBox(bool Morale, const Rect &r, bool Small)
	: morale(Morale),
	small(Small)
{
	pos = r + pos.topLeft();
}

CCreaturePic::CCreaturePic(int x, int y, const CCreature * cre, bool Big, bool Animated)
{
	OBJECT_CONSTRUCTION;
	pos.x+=x;
	pos.y+=y;

	auto faction = cre->getFactionID();

	assert(LIBRARY->townh->size() > faction);

	if (cre->animDefName.empty())
	{
		ENGINE->dispatchMainThread([cre]()
		{
			handleFatalError("Creature " + cre->getJsonKey() + " has no valid combat animation!", false);
		});
		return;
	}

	if(Big)
		bg = std::make_shared<CPicture>((*LIBRARY->townh)[faction]->creatureBg130);
	else
		bg = std::make_shared<CPicture>((*LIBRARY->townh)[faction]->creatureBg120);
	anim = std::make_shared<CCreatureAnim>(0, 0, cre->animDefName);
	anim->clipRect(cre->isDoubleWide()?170:150, 155, bg->pos.w, bg->pos.h);
	anim->startPreview(cre->hasBonusOfType(BonusType::SIEGE_WEAPON));

	amount = std::make_shared<CLabel>(bg->pos.w, bg->pos.h, FONT_MEDIUM, ETextAlignment::BOTTOMRIGHT, Colors::WHITE);

	pos.w = bg->pos.w;
	pos.h = bg->pos.h;
}

void CCreaturePic::show(Canvas & to)
{
	// redraw everything in a proper order
	bg->showAll(to);
	anim->show(to);
	amount->showAll(to);
}

void CCreaturePic::setAmount(int newAmount)
{
	if(newAmount != 0)
		amount->setText(std::to_string(newAmount));
	else
		amount->setText("");
}

SelectableSlot::SelectableSlot(Rect area, Point oversize, const int width)
	: LRClickableAreaWTextComp(area)
	, selected(false)
{
	OBJECT_CONSTRUCTION;

	selectionWidth = width;
	selection = std::make_shared<TransparentFilledRectangle>( Rect(-oversize, area.dimensions() + oversize * 2), Colors::TRANSPARENCY, selectionColor, width);
	selectSlot(false);
}

SelectableSlot::SelectableSlot(Rect area, Point oversize)
	: SelectableSlot(area, oversize, 1)
{
}

SelectableSlot::SelectableSlot(Rect area, const int width)
	: SelectableSlot(area, Point(), width)
{
}

void SelectableSlot::selectSlot(bool on)
{
	selection->setEnabled(on);
	selected = on;
}

bool SelectableSlot::isSelected() const
{
	return selected;
}

void SelectableSlot::setSelectionWidth(int width)
{
	OBJECT_CONSTRUCTION;
	selectionWidth = width;
	selection = std::make_shared<TransparentFilledRectangle>( selection->pos - pos.topLeft(), Colors::TRANSPARENCY, selectionColor, width);
	selectSlot(selected);
}

void SelectableSlot::setSelectionColor(const ColorRGBA & color)
{
	OBJECT_CONSTRUCTION;
	selectionColor = color;
	selection = std::make_shared<TransparentFilledRectangle>( selection->pos - pos.topLeft(), Colors::TRANSPARENCY, selectionColor, selectionWidth);
	selectSlot(selected);
}

void SelectableSlot::moveSelectionForeground()
{
	moveChildForeground(selection.get());
}
