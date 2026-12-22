/*
 * CInfoBar.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "CInfoBar.h"

#include "AdventureMapInterface.h"
#include "InkTurnBanner.h"

#include "../windows/wiki/WikiWindow.h"
#include "../windows/wiki/CInkWikiWindow.h"
#include "../widgets/CComponent.h"
#include "../widgets/Images.h"
#include "../windows/CMessage.h"
#include "../widgets/TextControls.h"
#include "../widgets/MiscWidgets.h"
#include "../windows/InfoWindows.h"
#include "../windows/NameTint.h"
#include "../CPlayerInterface.h"
#include "../PlayerLocalState.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/WindowHandler.h"
#include "media/ISoundPlayer.h"
#include "render/IScreenHandler.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"

namespace
{
InfoBarLayout::Background readBackground(const JsonNode & node, const InfoBarLayout::Background & fallback)
{
	// false：去掉底图（卡片底图由别的控件画时用）
	if(node.isBool() && !node.Bool())
		return {};
	// 换了图时默认贴在内容原点 (0,0)（原版拾取提示底图 ADSTATOT 画在 (1,0) 是那张图自己的偏差，新图不沿用）；
	// 对象形式只写 x/y 不写 image 时，是把原版图挪位置
	if(node.isString())
		return {ImagePath::fromJson(node), Point()};
	if(node.isStruct())
	{
		const bool newImage = node["image"].isString();
		return {WidgetLayout::image(node["image"], fallback.image), WidgetLayout::point(node, newImage ? Point() : fallback.position)};
	}
	return fallback;
}

/// step 写整数是横向间距，写 {"x","y"} 是逐个偏移
std::optional<Point> readStep(const JsonNode & node, const std::optional<Point> & fallback)
{
	if(node.isNumber())
		return Point(node.Integer(), 0);
	if(node.isStruct())
		return WidgetLayout::point(node, fallback.value_or(Point()));
	return fallback;
}

InfoBarLayout::IconRow readIconRow(const JsonNode & node, const InfoBarLayout::IconRow & fallback)
{
	InfoBarLayout::IconRow result = fallback;
	if(!node.isStruct())
		return result;
	if(!node["x"].isNull())
		result.x = node["x"].Integer();
	if(!node["y"].isNull())
		result.y = node["y"].Integer();
	result.step = readStep(node["step"], fallback.step);
	return result;
}

WidgetLayout::TextStyle originalText(const Point & position, EFonts font, ETextAlignment alignment)
{
	WidgetLayout::TextStyle result;
	result.position = position;
	result.font = font;
	result.alignment = alignment;
	result.color = Colors::WHITE;
	return result;
}
}

/// 布局 JSON（adventureInfobar 的 "layout"）键名：
/// "offset": {"x","y"}
/// "backgrounds": {"empty","hero","town","date","enemyTurn","gameStatus","components"}
/// "hero": 见 HeroTooltipLayout；"town": 见 TownTooltipLayout
/// "date": {"animation": {"x","y"} | false, "label": {文字样式}}
/// "enemyTurn": {"banner": {"x","y"}, "hourglass": {"x","y"}, "sand": {"x","y"}}
/// "gameStatus": {"allyLabel", "enemyLabel": {文字样式}, "allyFlags", "enemyFlags", "halls": {"x","y","step"},
///                "hallCounts": {文字样式 + "step"}}
/// "components": {"area": {"x","y","w","h"}, "text": {"x","y","w","h"}, "textColor"}
std::shared_ptr<const InfoBarLayout> InfoBarLayout::fromJson(const JsonNode & config)
{
	auto result = std::make_shared<InfoBarLayout>();
	result->transient = config["transient"].Bool();

	// 原版写死的值
	result->offset = Point(8, 12);
	result->heroBackground = {ImagePath::builtin("ADSTATHR"), Point()};
	result->townBackground = {ImagePath::builtin("ADSTATCS"), Point()};
	result->enemyTurnBackground = {ImagePath::builtin("ADSTATNX"), Point()};
	result->gameStatusBackground = {ImagePath::builtin("ADSTATIN"), Point()};
	result->componentsBackground = {ImagePath::builtin("ADSTATOT"), Point(1, 0)};
	result->hero = HeroTooltipLayout::original(false);
	result->heroInteractive = HeroTooltipLayout::original(true);
	result->town = TownTooltipLayout::original(false);
	result->townInteractive = TownTooltipLayout::original(true);
	result->dateAnimation = Point(1, 0);
	result->dateLabel = originalText(Point(95, 31), FONT_MEDIUM, ETextAlignment::CENTER);
	result->enemyBanner = Point(20, 51);
	result->enemyHourglass = Point(99, 51);
	result->enemySand = Point(99, 51);
	result->allyLabel = originalText(Point(10, 106), FONT_SMALL, ETextAlignment::TOPLEFT);
	result->enemyLabel = originalText(Point(10, 136), FONT_SMALL, ETextAlignment::TOPLEFT);
	result->allyFlags.y = 102;
	result->enemyFlags.y = 132;
	result->halls = {6, 11, Point(42, 0)};
	result->hallCounts = originalText(Point(26, 64), FONT_SMALL, ETextAlignment::CENTER);
	result->hallCountStep = Point(42, 0);
	// 原版：192×192 去掉内容偏移 (8,12) 两侧后的 176×168，再四周各留 4 像素内边距
	result->componentsArea = Rect(4, 4, 168, 160);
	result->componentsTextColor = Colors::WHITE;

	if(!config.isStruct())
		return result;

	result->offset = WidgetLayout::point(config["offset"], result->offset);

	const JsonNode & backgrounds = config["backgrounds"];
	result->emptyBackground = readBackground(backgrounds["empty"], result->emptyBackground);
	result->heroBackground = readBackground(backgrounds["hero"], result->heroBackground);
	result->townBackground = readBackground(backgrounds["town"], result->townBackground);
	result->dateBackground = readBackground(backgrounds["date"], result->dateBackground);
	result->enemyTurnBackground = readBackground(backgrounds["enemyTurn"], result->enemyTurnBackground);
	result->gameStatusBackground = readBackground(backgrounds["gameStatus"], result->gameStatusBackground);
	result->componentsBackground = readBackground(backgrounds["components"], result->componentsBackground);

	result->hero = HeroTooltipLayout::read(config["hero"], result->hero);
	result->heroInteractive = HeroTooltipLayout::read(config["hero"], result->heroInteractive);
	result->town = TownTooltipLayout::read(config["town"], result->town);
	result->townInteractive = TownTooltipLayout::read(config["town"], result->townInteractive);

	const JsonNode & date = config["date"];
	if(date["animation"].isBool() && !date["animation"].Bool())
		result->dateAnimation.reset();
	else
		result->dateAnimation = WidgetLayout::point(date["animation"], *result->dateAnimation);
	result->dateLabel = WidgetLayout::TextStyle::read(date["label"], result->dateLabel);

	const JsonNode & enemyTurn = config["enemyTurn"];
	result->enemyBanner = WidgetLayout::point(enemyTurn["banner"], result->enemyBanner);
	result->enemyHourglass = WidgetLayout::point(enemyTurn["hourglass"], result->enemyHourglass);
	result->enemySand = WidgetLayout::point(enemyTurn["sand"], result->enemySand);

	const JsonNode & status = config["gameStatus"];
	result->allyLabel = WidgetLayout::TextStyle::read(status["allyLabel"], result->allyLabel);
	result->enemyLabel = WidgetLayout::TextStyle::read(status["enemyLabel"], result->enemyLabel);
	result->allyFlags = readIconRow(status["allyFlags"], result->allyFlags);
	result->enemyFlags = readIconRow(status["enemyFlags"], result->enemyFlags);
	result->halls = readIconRow(status["halls"], result->halls);
	result->hallCounts = WidgetLayout::TextStyle::read(status["hallCounts"], result->hallCounts);
	// 数量的间距不写时跟大厅图标的间距走
	result->hallCountStep = readStep(status["hallCounts"]["step"], result->halls.step).value_or(result->hallCountStep);

	const JsonNode & components = config["components"];
	result->componentsArea = WidgetLayout::rect(components["area"], result->componentsArea);
	if(components["text"].isStruct())
		result->componentsText = WidgetLayout::rect(components["text"], result->componentsArea);
	result->componentsTextColor = WidgetLayout::color(components["textColor"], result->componentsTextColor);
	result->componentsNameTint = components["nameTint"].String();

	return result;
}

CInfoBar::CVisibleInfo::CVisibleInfo(const InfoBarLayout & layout)
	: CIntObject(0, layout.offset)
{
}

void CInfoBar::CVisibleInfo::createBackground(const InfoBarLayout::Background & config)
{
	if(!config.image.empty())
	{
		background = std::make_shared<CPicture>(config.image, config.position);
		// CPicture 默认接左键（为点图回调），整张卡大小的底图会抢在信息栏前接住点击，
		// 信息栏收到的 lastActivated 为假，点卡片就切不到王国状态 / 日期
		background->removeUsedEvents(LCLICK);
	}
}

void CInfoBar::CVisibleInfo::show(Canvas & to)
{
	CIntObject::show(to);
	for(auto object : forceRefresh)
		object->showAll(to);
}

CInfoBar::EmptyVisibleInfo::EmptyVisibleInfo(const InfoBarLayout & layout)
	: CVisibleInfo(layout)
{
	OBJECT_CONSTRUCTION;
	createBackground(layout.emptyBackground);
}

CInfoBar::VisibleHeroInfo::VisibleHeroInfo(const CGHeroInstance * hero, const InfoBarLayout & layout)
	: CVisibleInfo(layout)
{
	OBJECT_CONSTRUCTION;
	createBackground(layout.heroBackground);

	const bool interactive = settings["gameTweaks"]["infoBarCreatureManagement"].Bool();
	const HeroTooltipLayout & heroLayout = interactive ? layout.heroInteractive : layout.hero;
	if(interactive)
		heroTooltip = std::make_shared<CInteractableHeroTooltip>(Point(0,0), hero, heroLayout);
	else
		heroTooltip = std::make_shared<CHeroTooltip>(Point(0,0), hero, heroLayout);

	{
		const std::string heroKey = hero->getHeroType()->getJsonKey();
		// 百科点击区跟着头像走（尺寸为 PortraitsLarge 头像大小）
		wikiPortrait = std::make_shared<LRClickableArea>(Rect(heroLayout.portrait, Point(58, 64)), [heroKey]()
		{
			if(!CInkWikiWindow::open(WikiEntryKey{WikiCategory::HERO, heroKey}))
				ENGINE->windows().createAndPushWindow<WikiWindow>(
					WikiWindow::Style::BROWN,
					WikiEntryKey{WikiCategory::HERO, heroKey});
		});
	}
}

CInfoBar::VisibleTownInfo::VisibleTownInfo(const CGTownInstance * town, const InfoBarLayout & layout)
	: CVisibleInfo(layout)
{
	OBJECT_CONSTRUCTION;
	createBackground(layout.townBackground);

	if(settings["gameTweaks"]["infoBarCreatureManagement"].Bool())
		townTooltip = std::make_shared<CInteractableTownTooltip>(Point(0,0), town, layout.townInteractive);
	else
		townTooltip = std::make_shared<CTownTooltip>(Point(0,0), town, layout.town);
}

CInfoBar::VisibleDateInfo::VisibleDateInfo(const InfoBarLayout & layout, const Point & area)
	: CVisibleInfo(layout)
{
	OBJECT_CONSTRUCTION;
	if(!inkTurnLayout().isNull())
	{
		inkBanner = std::make_shared<InkDayBanner>(area);
		return;
	}

	createBackground(layout.dateBackground);

	if(layout.dateAnimation)
	{
		animation = std::make_shared<CShowableAnim>(layout.dateAnimation->x, layout.dateAnimation->y, getNewDayName(), CShowableAnim::PLAY_ONCE, 180);// H3 uses around 175-180 ms per frame
		animation->setDuration(1500);
	}

	auto calendar = GAME->interface()->cb->getCalendar();
	std::string labelText;
	if(calendar.getDayOfWeek() == 1 && calendar.getCurrentDay() != 1) // monday of any week but first - show new week info
		labelText = LIBRARY->generaltexth->allTexts[63] + " " + std::to_string(calendar.getWeek());
	else
		labelText = LIBRARY->generaltexth->allTexts[64] + " " + std::to_string(calendar.getDayOfWeek());

	label = layout.dateLabel.create(labelText);

	// 动画每帧重画，字要跟着每帧补画；不画动画时不能每帧补画（半透明字边会越叠越粗）
	if(animation)
		forceRefresh.push_back(label);
}

AnimationPath CInfoBar::VisibleDateInfo::getNewDayName()
{
	auto calendar = GAME->interface()->cb->getCalendar();
	if(calendar.getCurrentDay() == 1)
		return AnimationPath::builtin("NEWDAY");

	if(calendar.getDayOfWeek() != 1)
		return AnimationPath::builtin("NEWDAY");

	int week = calendar.getWeek();
	auto resourceName = AnimationPath::builtin("NEWWEEK" + std::to_string(week));
	if(CResourceHandler::get()->existsResource(resourceName.addPrefix("SPRITES/")))
		return resourceName;
	else
	{
		logGlobal->warn("NEWWEEK animation for week %d not found. Falling back to animation for week 1.", week);
		return AnimationPath::builtin("NEWWEEK1");
	}
}

CInfoBar::VisibleEnemyTurnInfo::VisibleEnemyTurnInfo(PlayerColor player, const std::set<PlayerColor> & moved, const InfoBarLayout & layout, const Point & area)
	: CVisibleInfo(layout)
{
	OBJECT_CONSTRUCTION;
	if(!inkTurnLayout().isNull())
	{
		inkBanner = std::make_shared<InkWaitBanner>(area, player, moved);
		return;
	}

	createBackground(layout.enemyTurnBackground);
	banner = std::make_shared<CAnimImage>(AnimationPath::builtin("CREST58"), player.getNum(), 0, layout.enemyBanner.x, layout.enemyBanner.y);
	sand = std::make_shared<CShowableAnim>(layout.enemySand.x, layout.enemySand.y, AnimationPath::builtin("HOURSAND"), 0, 100); // H3 uses around 100 ms per frame
	glass = std::make_shared<CShowableAnim>(layout.enemyHourglass.x, layout.enemyHourglass.y, AnimationPath::builtin("HOURGLAS"), CShowableAnim::PLAY_ONCE, 1000); // H3 scales this nicely for AI turn duration, don't have anything like that in vcmi
}

CInfoBar::VisibleGameStatusInfo::VisibleGameStatusInfo(const InfoBarLayout & layout)
	: CVisibleInfo(layout)
{
	OBJECT_CONSTRUCTION;
	//get amount of halls of each level
	std::vector<int> halls(4, 0);
	for(auto town : GAME->interface()->localState->getOwnedTowns())
	{
		int hallLevel = town->hallLevel();
		//negative value means no village hall, unlikely but possible
		if(hallLevel >= 0)
			halls.at(hallLevel)++;
	}

	std::vector<PlayerColor> allies;
	std::vector<PlayerColor> enemies;

	//generate list of allies and enemies
	for(int i = 0; i < PlayerColor::PLAYER_LIMIT_I; i++)
	{
		if(GAME->interface()->cb->getPlayerStatus(PlayerColor(i), false) == EPlayerStatus::INGAME)
		{
			if(GAME->interface()->cb->getPlayerRelations(GAME->interface()->playerID, PlayerColor(i)) != PlayerRelations::ENEMIES)
				allies.push_back(PlayerColor(i));
			else
				enemies.push_back(PlayerColor(i));
		}
	}

	//generate widgets
	createBackground(layout.gameStatusBackground);
	allyLabel = layout.allyLabel.create(LIBRARY->generaltexth->allTexts[390] + ":");
	enemyLabel = layout.enemyLabel.create(LIBRARY->generaltexth->allTexts[391] + ":");

	// 一排旗：起点不写时接在标签右缘 4 像素处，间距不写时按旗宽紧挨
	auto createFlags = [this](const std::vector<PlayerColor> & players, const InfoBarLayout::IconRow & row, const std::shared_ptr<CLabel> & label)
	{
		Point at(row.x.value_or(label->pos.w + label->pos.x - pos.x + 4), row.y);
		for(const PlayerColor & player : players)
		{
			auto image = std::make_shared<CAnimImage>(AnimationPath::builtin("ITGFLAGS"), player.getNum(), 0, at.x, at.y);
			at += row.step.value_or(Point(image->pos.w, 0));
			flags.push_back(image);
		}
	};
	createFlags(allies, layout.allyFlags, allyLabel);
	createFlags(enemies, layout.enemyFlags, enemyLabel);

	const Point hallsStart(layout.halls.x.value_or(0), layout.halls.y);
	const Point hallsStep = layout.halls.step.value_or(Point());
	for(size_t i=0; i<halls.size(); i++)
	{
		const Point icon = hallsStart + hallsStep * static_cast<int>(i);
		hallIcons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("itmtl"), i, 0, icon.x, icon.y));
		if(halls[i])
			hallLabels.push_back(layout.hallCounts.create(std::to_string(halls[i]), layout.hallCountStep * static_cast<int>(i)));
	}
}

CInfoBar::VisibleComponentInfo::VisibleComponentInfo(const std::vector<Component> & compsToDisplay, std::string message, int textH, bool tiny, const InfoBarLayout & layout)
	: CVisibleInfo(layout)
{
	OBJECT_CONSTRUCTION;

	createBackground(layout.componentsBackground);
	const Rect fullRect = layout.componentsArea;
	// 说明文字单独给了框时放那里，图标占满内容框；否则按原版：有图标时文字在上、图标在下
	const bool separateText = layout.componentsText.has_value();
	auto textRect = layout.componentsText.value_or(fullRect);
	auto imageRect = fullRect;
	auto font = tiny ? FONT_TINY : FONT_SMALL;
	auto maxComponents = 2; 

	if(!compsToDisplay.empty())
	{
		auto size = CComponent::large;
		if(compsToDisplay.size() > 2)
		{
			size = CComponent::medium;
			font = FONT_TINY;
		}
		if(!message.empty() && !separateText)
		{
			textRect = Rect(fullRect.x, fullRect.y, fullRect.w, textH);
			// 原版图标框紧接文字下沿再上移一个内边距（y = textH）
			imageRect = Rect(fullRect.x, fullRect.y - CInfoBar::offset + textH, fullRect.w, fullRect.h - textH);
		}
		
		if(compsToDisplay.size() > 4) {
			maxComponents = 3; 
			size = CComponent::small;
		}
		if(compsToDisplay.size() > 6)
			maxComponents = 4;

		std::vector<std::shared_ptr<CComponent>> vect;

		for(const auto & c : compsToDisplay)
			vect.emplace_back(std::make_shared<CComponent>(c, size, font));

		comps = std::make_shared<CComponentBox>(vect, imageRect, 4, 4, 1, maxComponents);
	}

	if(!message.empty())
		text = std::make_shared<CMultiLineLabel>(textRect, font, ETextAlignment::CENTER, layout.componentsTextColor, NameTint::apply(layout.componentsNameTint, message));
}

void CInfoBar::playNewDaySound()
{
	int volume = ENGINE->sound().getVolume();
	int handle = -1;
	if(volume == 0)
		ENGINE->sound().setVolume(settings["general"]["sound"].Integer());

	auto calendar = GAME->interface()->cb->getCalendar();
	if(calendar.getDayOfWeek() != 1) // not first day of the week
		handle = ENGINE->sound().playSound(soundBase::newDay);
	else if(calendar.getWeek() != 1) // not first week in month
		handle = ENGINE->sound().playSound(soundBase::newWeek);
	else if(calendar.getMonth() != 1) // not first month
		handle = ENGINE->sound().playSound(soundBase::newMonth);
	else
		handle = ENGINE->sound().playSound(soundBase::newDay);

	if(volume == 0)
		ENGINE->sound().setCallback(handle, [&]() { if(!ENGINE->screenHandler().hasFocus()) ENGINE->sound().setVolume(0); });
}

void CInfoBar::reset()
{
	OBJECT_CONSTRUCTION;
	state = EState::EMPTY;
	visibleHeroInfoSource.reset();
	visibleInfo = std::make_shared<EmptyVisibleInfo>(*layout);
}

void CInfoBar::showSelection()
{
	OBJECT_CONSTRUCTION;
	if(showWaitBanner())
		return;

	if(GAME->interface()->localState->getCurrentHero())
	{
		showHeroSelection(GAME->interface()->localState->getCurrentHero());
		return;
	}

	if(GAME->interface()->localState->getCurrentTown())
	{
		showTownSelection(GAME->interface()->localState->getCurrentTown());
		return;
	}

	showGameStatus();//FIXME: may be incorrect but shouldn't happen in general
}

void CInfoBar::tick(uint32_t msPassed)
{
	assert(timerCounter > 0);

	if (msPassed >= timerCounter)
	{
		timerCounter = 0;
		removeUsedEvents(TIME);
		if(ENGINE->windows().isTopWindow(adventureInt))
			popComponents(true);
	}
	else
	{
		timerCounter -= msPassed;
	}
}

void CInfoBar::clickReleased(const Point & cursorPosition, bool lastActivated)
{
	timerCounter = 0;
	removeUsedEvents(TIME); //expiration trigger from just clicked element is not valid anymore

	if(state == EState::HERO || state == EState::TOWN)
	{
		if(lastActivated)
			showGameStatus();
	}
	else if(state == EState::GAME)
		showDate();
	else
		popComponents(true);
}

void CInfoBar::showPopupWindow(const Point & cursorPosition)
{
	// 等候条、报时条自己就写明了，不再弹原版“状态窗”的说明
	if(visibleInfo->banner())
		return;

	CRClickPopup::createAndPush(LIBRARY->generaltexth->allTexts[109]);
}

void CInfoBar::hover(bool on)
{
	if(on && !visibleInfo->banner())
		ENGINE->statusbar()->write(LIBRARY->generaltexth->zelp[292].first);
	else
		ENGINE->statusbar()->clear();
}

CInfoBar::CInfoBar(const Rect & position, std::shared_ptr<const InfoBarLayout> layoutConfig)
	: CIntObject(LCLICK | SHOW_POPUP | HOVER, position.topLeft()),
	layout(layoutConfig ? std::move(layoutConfig) : InfoBarLayout::fromJson(JsonNode())),
	timerCounter(0),
	state(EState::EMPTY),
	listener(settings.listen["gameTweaks"]["infoBarCreatureManagement"])
{
	OBJECT_CONSTRUCTION;
	// 点击、悬停、计时都按 pos（即布局的 "area"）判断，与原版 192×192 无关
	pos.w = position.w;
	pos.h = position.h;
	listener(std::bind(&CInfoBar::OnInfoBarCreatureManagementChanged, this));
	reset();
}

bool CInfoBar::hiddenNow() const
{
	return layout->transient && (state == EState::EMPTY || state == EState::HERO || state == EState::TOWN || state == EState::GAME);
}

void CInfoBar::show(Canvas & to)
{
	if(!hiddenNow())
		CIntObject::show(to);
}

void CInfoBar::showAll(Canvas & to)
{
	if(!hiddenNow())
		CIntObject::showAll(to);
}

bool CInfoBar::receiveEvent(const Point & position, int eventType) const
{
	if(hiddenNow())
		return false;
	if(const InkTurnBanner * banner = visibleInfo->banner())
		return banner->pos.isInside(position);
	return CIntObject::receiveEvent(position, eventType);
}

void CInfoBar::OnInfoBarCreatureManagementChanged()
{
	showSelection();
}

void CInfoBar::setTimer(uint32_t msToTrigger)
{
	addUsedEvents(TIME);
	timerCounter = msToTrigger;
}

void CInfoBar::showDate()
{
	OBJECT_CONSTRUCTION;
	playNewDaySound();
	state = EState::DATE;
	visibleInfo = std::make_shared<VisibleDateInfo>(*layout, pos.dimensions());
	setTimer(3000); // confirmed to match H3
	redraw();
}

void CInfoBar::pushComponents(const std::vector<Component> & components, std::string message, int timer)
{
	auto actualPush = [&](const std::vector<Component> & components, std::string message, int timer, size_t max){
		std::vector<Component> vect = components; //I do not know currently how to avoid copy here
		while(!vect.empty())
		{
			std::vector<Component> sender =  {vect.begin(), vect.begin() + std::min(vect.size(), max)};
			prepareComponents(sender, message, timer);
			vect.erase(vect.begin(), vect.begin() + std::min(vect.size(), max));
		};
	};
	if(shouldPopAll)
		popAll();
	if(components.empty())
		prepareComponents(components, message, timer);
	else
	{
		std::array<std::pair<std::vector<Component>, int>, 10> reward_map;
		for(const auto & c : components)
		{
			switch(c.type)
			{
				case ComponentType::PRIM_SKILL:
				case ComponentType::EXPERIENCE:
				case ComponentType::LEVEL:
				case ComponentType::MANA:
					reward_map.at(0).first.push_back(c);
					reward_map.at(0).second = 8; //At most 8, cannot be more
					break;
				case ComponentType::NONE:
				case ComponentType::SEC_SKILL:
					reward_map.at(1).first.push_back(c);
					reward_map.at(1).second = 4; //At most 4
					break;
				case ComponentType::SPELL:
					reward_map.at(2).first.push_back(c);
					reward_map.at(2).second = 4; //At most 4
					break;
				case ComponentType::ARTIFACT:
				case ComponentType::SPELL_SCROLL:
					reward_map.at(3).first.push_back(c);
					reward_map.at(3).second = 4; //At most 4, too long names
					break;
				case ComponentType::CREATURE:
					reward_map.at(4).first.push_back(c);
					reward_map.at(4).second = 4; //At most 4, too long names
					break;
				case ComponentType::RESOURCE:
				case ComponentType::RESOURCE_PER_DAY:
					reward_map.at(5).first.push_back(c);
					reward_map.at(5).second = 7; //At most 7
					break;
				case ComponentType::MORALE:
				case ComponentType::LUCK:
					reward_map.at(6).first.push_back(c);
					reward_map.at(6).second = 2; //At most 2 - 1 for morale + 1 for luck
					break;
				case ComponentType::BUILDING:
					reward_map.at(7).first.push_back(c);
					reward_map.at(7).second = 1; //At most 1 - only large icons available AFAIK
					break;
				case ComponentType::HERO_PORTRAIT:
					reward_map.at(8).first.push_back(c);
					reward_map.at(8).second = 1; //I do not think than we even can get more than 1 hero
					break;
				case ComponentType::FLAG:
					reward_map.at(9).first.push_back(c);
					reward_map.at(9).second = 1; //I do not think than we even can get more than 1 player in notification
					break;
				default:
					logGlobal->warn("Invalid component received!");
			}
		}
		
		for(const auto & kv : reward_map)
			if(!kv.first.empty())
				actualPush(kv.first, message, timer, kv.second);
	}
	popComponents();
}

void CInfoBar::prepareComponents(const std::vector<Component> & components, std::string message, int timer)
{
	// 内容框与文字宽按布局（原版 168×160、字宽 168；可用高 = 框高 + 两倍内边距 = 原版的 168）
	const Rect & area = layout->componentsArea;
	const int textWidth = layout->componentsText ? layout->componentsText->w : area.w;
	const int availableHeight = area.h + 2 * CInfoBar::offset;

	auto imageH = CMessage::getEstimatedComponentHeight(components.size()) + (components.empty() ? 0 : 2 * CInfoBar::offset);
	auto textH = CMessage::guessHeight(message, textWidth, FONT_SMALL);
	auto tinyH = CMessage::guessHeight(message, textWidth, FONT_TINY);
	auto header = CMessage::guessHeader(message);
	auto headerH = CMessage::guessHeight(header, textWidth, FONT_SMALL);
	auto headerTinyH = CMessage::guessHeight(header, textWidth, FONT_TINY);

	// 原版文字在上、图标在下，两者合起来要放得下；文字单独有框时各放各的
	auto fits = [&](int textHeight)
	{
		if(layout->componentsText)
			return imageH < availableHeight && textHeight <= layout->componentsText->h;
		return imageH + textHeight < availableHeight;
	};

	// Order matters - priority form should be chosen first
	if(fits(textH))
		pushComponents(components, message, textH, false, timer);
	else if(fits(tinyH))
		pushComponents(components, message, tinyH, true, timer);
	else if(fits(headerH))
		pushComponents(components, header, headerH, false, timer);
	else if(fits(headerTinyH))
		pushComponents(components, header, headerTinyH, true, timer);
	else
		pushComponents(components, "", 0, false, timer);

	return;
}

void CInfoBar::requestPopAll()
{
	shouldPopAll = true;
}

void CInfoBar::popAll()
{
	componentsQueue = {};
	shouldPopAll = false;
}

void CInfoBar::popComponents(bool remove)
{
	OBJECT_CONSTRUCTION;
	if(remove && !componentsQueue.empty())
		componentsQueue.pop();
	if(!componentsQueue.empty())
	{
		state = EState::COMPONENT;
		const auto & extracted = componentsQueue.front();
		visibleInfo = std::make_shared<VisibleComponentInfo>(extracted.first, *layout);
		setTimer(extracted.second);
		redraw();
		return;
	}
	showSelection();
}

void CInfoBar::pushComponents(const std::vector<Component> & comps, std::string message, int textH, bool tiny, int timer)
{
	OBJECT_CONSTRUCTION;
	componentsQueue.emplace(VisibleComponentInfo::Cache(comps, message, textH, tiny), timer);
}

bool CInfoBar::showingComponents()
{
	return state == EState::COMPONENT;
}

void CInfoBar::startEnemyTurn(PlayerColor color)
{
	OBJECT_CONSTRUCTION;
	waitingFor = color;
	movedPlayers.insert(color);
	state = EState::AITURN;
	visibleInfo = std::make_shared<VisibleEnemyTurnInfo>(color, movedPlayers, *layout, pos.dimensions());
	redraw();
}

void CInfoBar::notePlayerTurn(PlayerColor color)
{
	movedPlayers.insert(color);
}

void CInfoBar::startOwnTurn()
{
	waitingFor.reset();
	// 同时行动时别家可能先一步动了身，还在走的要留着
	vstd::erase_if(movedPlayers, [](const PlayerColor & player){ return !GAME->interface()->cb->isPlayerMakingTurn(player); });
}

bool CInfoBar::showWaitBanner()
{
	if(!waitingFor || inkTurnLayout().isNull())
		return false;
	startEnemyTurn(*waitingFor);
	return true;
}

void CInfoBar::showHeroSelection(const CGHeroInstance * hero)
{
	OBJECT_CONSTRUCTION;
	if(showWaitBanner())
		return;

	if(!hero)
	{
		reset();
		redraw();
		return;
	}

	// VisibleHeroInfo is built purely from the data gathered here, so when none of it changed the
	// tree on screen is the one we would build - and hero movement raises one of these per step.
	const HeroInfoSource source{
		hero->id,
		InfoAboutHero(hero, InfoAboutHero::EInfoLevel::DETAILED),
		settings["gameTweaks"]["infoBarCreatureManagement"].Bool()
	};

	// state is part of the condition because the infobar may have been showing something else
	// entirely - a town, picked up resources - while the hero data stayed the same
	if(state == EState::HERO && visibleInfo && visibleHeroInfoSource == source)
		return;

	state = EState::HERO;
	visibleHeroInfoSource = source;
	visibleInfo = std::make_shared<VisibleHeroInfo>(hero, *layout);
	redraw();
}

void CInfoBar::showTownSelection(const CGTownInstance * town)
{
	OBJECT_CONSTRUCTION;
	if(showWaitBanner())
		return;

	if(!town)
	{
		reset();
	}
	else
	{
		state = EState::TOWN;
		visibleInfo = std::make_shared<VisibleTownInfo>(town, *layout);
	}
	redraw();
}

void CInfoBar::showGameStatus()
{
	OBJECT_CONSTRUCTION;
	state = EState::GAME;
	visibleInfo = std::make_shared<VisibleGameStatusInfo>(*layout);
	setTimer(3000);
	redraw();
}

