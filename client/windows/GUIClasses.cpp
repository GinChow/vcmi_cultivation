/*
 * GUIClasses.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "../../lib/json/JsonNode.h"
#include "GUIClasses.h"

#include "CCastleInterface.h"
#include "CCreatureWindow.h"
#include "CHeroWindow.h"
#include "InfoWindows.h"
#include "cultivation/CultivationWindows.h"

#include "../CServerHandler.h"
#include "../Client.h"
#include "../CPlayerInterface.h"

#include "../GameEngine.h"
#include "../GameInstance.h"
#include "events/InputHandler.h"
#include "../gui/CursorHandler.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "media/ISoundPlayer.h"

#include "../widgets/CComponent.h"
#include "../widgets/CGarrisonInt.h"
#include "../widgets/CreatureCostBox.h"
#include "../widgets/ControllerActionButton.h"
#include "../widgets/CTextInput.h"
#include "../widgets/Buttons.h"
#include "../widgets/Slider.h"
#include "../widgets/WidgetLayout.h"
#include "../widgets/TextControls.h"
#include "../widgets/ObjectLists.h"
#include "../widgets/VideoWidget.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../adventureMap/InkHud.h"
#include "InkTownWidgets.h"

#include "render/Canvas.h"
#include "render/IRenderHandler.h"
#include "render/IImage.h"
#include "render/IFont.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/CCreatureHandler.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/building/CBuilding.h"
#include "../../lib/entities/faction/CTownHandler.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/mapObjectConstructors/CObjectClassesHandler.h"
#include "../../lib/mapObjectConstructors/CommonConstructors.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGMarket.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/ObjectTemplate.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/pathfinder/CGPathNode.h"
#include "../PlayerLocalState.h"
#include "../../lib/gameState/CGameState.h"
#include "../../lib/gameState/SThievesGuildInfo.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/gameState/TavernHeroesPool.h"
#include "../../lib/gameState/UpgradeInfo.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/ConditionalWait.h"
#include "../../lib/CConfigHandler.h"
#include "../../lib/CRandomGenerator.h"
#include "../../lib/CSkillHandler.h"
#include "../../lib/CSoundBase.h"
#include "../../lib/constants/EntityIdentifiers.h"


/// 宗门窗口布局（与 CCastleInterface.cpp 同一份 townWindows.json）
static const JsonNode & townLayout(const std::string & window)
{
	return WidgetLayout::cached("config/widgets/townWindows.json")[window];
}

static ColorRGBA townColor(const std::string & window, const ColorRGBA & original)
{
	return WidgetLayout::remapColor(townLayout(window)["colors"], original);
}

/// 招收窗水墨布局：townWindows.json "recruit"."ink"（概念图 36a；坐标相对窗口左上角，逻辑像素）。
/// "background" 窗口底图；"close" 右上角关闭键；"title"/"subtitle" 标题与“本周可招 · 单价”；
/// "cards"{"x","y","w","size","maxGap","inset","frames"[阶位 0～5],"selection","name","amount"} 兵种卡（在 x～x+w 里居中排开）；
/// "stats"{"x","valueX","y","step","labelFont","labelColor","font","color"} 选中兵种的五项属性；
/// "target"{"label","chip"{"image","x","y","w","h","font","color"},"note"} 招入去处；"count"/"countLabel" 大号招收数；
/// "slider"{"x","y","w"}、"sliderSkin"、"range"{"y","left","right","font","color"}；"max"/"buy"/"cancel" 按钮；
/// "total"{"label","x","y","icon","spacing","font","color"} 合计；"have" 现有灵石与最多可招；"buyText"{"font","color"} 招收键字
static const JsonNode & inkRecruitLayout()
{
	return townLayout("recruit")["ink"];
}

static std::string inkRecruitText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkRecruit." + key);
}

static std::shared_ptr<CLabel> inkRecruitLabel(const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, const Point & offset = Point())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(node["color"], Colors::WHITE), text);
}

ImagePath CRecruitmentWindow::getRecruitmentBackground(const CGDwelling * dwelling, int level)
{
	int cardsCount = 0;
	for(int i = 0; i < dwelling->creatures.size(); i++)
	{
		if(level >= 0 && i != level)
			continue;

		cardsCount += static_cast<int>(dwelling->creatures[i].second.size());
	}

	std::string fileName = cardsCount >= 6 ? "TPRCRT6" : cardsCount == 5 ? "TPRCRT5" : "TPRCRT4";
	return ImagePath::builtin(fileName);
}

ImagePath CUniversityWindow::getUniversityBackground(size_t skillCount)
{
	const int backgroundSkills = std::clamp(static_cast<int>(skillCount), 1, 7);
	return ImagePath::builtin("UNIVRS" + std::to_string(backgroundSkills));
}

ImagePath CUniversityWindow::getUniversityConfirmBackground(int costElements)
{
	const int backgroundCostElements = std::clamp(costElements, 1, 2);
	return ImagePath::builtin("UNIVRSC" + std::to_string(backgroundCostElements));
}

int CUniversityWindow::getUniversityItemPosX(size_t itemIndex, size_t skillCount, int windowWidth)
{
	const int skillColumns = std::clamp(static_cast<int>(skillCount), 1, 7);
	const int smallBlockWidth = 102;
	const int smallBlockGap = 2;
	const int iconHalfSize = 22;
	const int stripSetWidth = skillColumns * smallBlockWidth + (skillColumns - 1) * smallBlockGap;
	const int stripStartX = (windowWidth - stripSetWidth) / 2;
	const int stripX = stripStartX + static_cast<int>(itemIndex) * (smallBlockWidth + smallBlockGap);

	return stripX + (smallBlockWidth / 2) - iconHalfSize;
}

CRecruitmentWindow::CCreatureCard::CCreatureCard(CRecruitmentWindow * window, const CCreature * crea, int totalAmount)
	: CIntObject(LCLICK | SHOW_POPUP),
	owner(window),
	selected(false),
	creature(crea),
	amount(totalAmount)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & ink = inkRecruitLayout();
	if(ink.isStruct())
	{
		// 水墨：阶位格底 + 头像（裁上半身）+ 卡下兵名与可招数
		const JsonNode & cards = ink["cards"];
		const int size = static_cast<int>(cards["size"].Integer());
		pos.w = pos.h = size;
		const int tier = InkHud::creatureTier(creature);
		const auto & frames = cards["frames"].Vector();
		if(tier < static_cast<int>(frames.size()) && frames[tier].isString())
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), Point(0, 0)));
		const int inset = static_cast<int>(cards["inset"].Integer());
		auto face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		inkParts.push_back(std::make_shared<CCoverImage>(face, Rect(inset, inset, size - inset * 2, size - inset * 2)));
		inkParts.push_back(inkRecruitLabel(cards["name"], creature->getNamePluralTranslated(), ETextAlignment::TOPCENTER, Point(size / 2, 0)));
		MetaString available = MetaString::createFromRawString(inkRecruitText("available"));
		available.replaceNumber(totalAmount);
		inkParts.push_back(inkRecruitLabel(cards["amount"], available.toString(&GAME->translator()), ETextAlignment::TOPCENTER, Point(size / 2, 0)));
		inkSelection = InkHud::Sprite::read(cards["selection"]).create();
		if(inkSelection)
			inkSelection->disable();
		return;
	}
	animation = std::make_shared<CCreaturePic>(1, 1, creature, true, true);
	// 1 + 1 px for borders
	pos.w = animation->pos.w + 2;
	pos.h = animation->pos.h + 2;
}

void CRecruitmentWindow::CCreatureCard::select(bool on)
{
	selected = on;
	if(inkSelection)
		inkSelection->setEnabled(on);
	redraw();
}

void CRecruitmentWindow::CCreatureCard::clickPressed(const Point & cursorPosition)
{
	owner->select(this->shared_from_this());
}

void CRecruitmentWindow::CCreatureCard::showPopupWindow(const Point & cursorPosition)
{
	ENGINE->windows().createAndPushWindow<CStackWindow>(creature, true);
}

void CRecruitmentWindow::CCreatureCard::showAll(Canvas & to)
{
	CIntObject::showAll(to);
	if(owner->ink)
		return;
	if(selected)
		to.drawBorder(pos, townColor("recruit", Colors::RED));
	else
		to.drawBorder(pos, townColor("recruit", Colors::YELLOW));
}

void CRecruitmentWindow::select(std::shared_ptr<CCreatureCard> card)
{
	if(card == selected)
		return;

	if(selected)
		selected->select(false);

	selected = card;

	if(selected)
		selected->select(true);

	if(card)
	{
		si32 maxAmount = card->creature->maxAmount(GAME->interface()->cb->getResourceAmount());

		vstd::amin(maxAmount, card->amount);

		slider->setAmount(maxAmount);

		if(slider->getValue() != maxAmount)
			slider->scrollTo(maxAmount);
		else // if slider already at 0 - emulate call to sliderMoved()
			sliderMoved(maxAmount);

		costPerTroopValue->createItems(card->creature->getFullRecruitCost());
		totalCostValue->createItems(card->creature->getFullRecruitCost());

		costPerTroopValue->set(card->creature->getFullRecruitCost());
		totalCostValue->set(card->creature->getFullRecruitCost() * maxAmount);

		//Recruit %s
		MetaString recruitText;
		recruitText.appendTextID("core.tcommand.21");
		recruitText.replaceNamePlural(card->creature->getId());
		title->setText(ink ? inkTitle() : recruitText.toString(&GAME->translator()));

		maxButton->block(maxAmount == 0);
		slider->block(maxAmount == 0);
	}
	if(ink)
		updateInk();
}

void CRecruitmentWindow::close()
{
	if (onClose)
		onClose();
	CStatusbarWindow::close();
}

void CRecruitmentWindow::buy()
{
	CreatureID crid =  selected->creature->getId();
	SlotID dstslot = dst->getSlotFor(crid);
	const CGHeroInstance * hero = dynamic_cast<const CGHeroInstance *>(dst);

	if (selected->creature->warMachine.hasValue() && hero)
	{
		ArtifactID newWarMachine = selected->creature->warMachine;
		ArtifactID currentWarMachine = hero->getReplacedWarMachine(newWarMachine);
		if (currentWarMachine.hasValue() && newWarMachine != currentWarMachine)
		{
			MetaString message;
			message.appendTextID("vcmi.townWindow.blacksmith.replaceWarMachine");
			message.replaceName(currentWarMachine);
			message.replaceName(newWarMachine);

			GAME->interface()->showYesNoDialog(
				message.toString(&GAME->translator()),
				[this, crid](){ onRecruit(crid, slider->getValue()); if(level >= 0) close();},
				nullptr
			);
			return;
		}
	}

	if(!dstslot.validSlot() && (selected->creature->warMachine == ArtifactID::NONE)) //no available slot
	{
		std::pair<SlotID, SlotID> toMerge;
		bool allowMerge = GAME->interface()->cb->getSettings().getBoolean(EGameSettings::DWELLINGS_ACCUMULATE_WHEN_OWNED);

		if (allowMerge && dst->mergeableStacks(toMerge))
		{
			GAME->interface()->cb->mergeStacks( dst, dst, toMerge.first, toMerge.second);
		}
		else
		{
			MetaString txt;
			if(dwelling->ID != Obj::TOWN)
			{
				txt.appendTextID("core.genrltxt.425"); //The %s would join your hero, but there aren't enough provisions to support them.
				txt.replaceName(CreatureID(crid), slider->getValue());
			}
			else
			{
				txt.appendTextID("core.genrltxt.17"); //There is no room in the garrison for this army.
			}

			GAME->interface()->showInfoDialog(txt.toString(&GAME->translator()));
			return;
		}
	}

	onRecruit(crid, slider->getValue());
	if(level >= 0)
		close();
}

void CRecruitmentWindow::showAll(Canvas & to)
{
	CWindowObject::showAll(to);
	// 布局 "frames": false 时不画数值框和按钮金边（底图自带格子）
	if(!townLayout("recruit")["frames"].isNull() && !townLayout("recruit")["frames"].Bool())
		return;
	const int layoutOffsetX = (pos.w - 484) / 2;

	Rect(172 + layoutOffsetX, 222, 67, 42) + pos.topLeft();

	// recruit\total values
	to.drawBorder(Rect(171 + layoutOffsetX, 222, 67, 42) + pos.topLeft(), Colors::YELLOW);
	to.drawBorder(Rect(246 + layoutOffsetX, 222, 67, 42) + pos.topLeft(), Colors::YELLOW);

	//cost boxes
	to.drawBorder(Rect(63 + layoutOffsetX, 222, 99, 76) + pos.topLeft(), Colors::YELLOW);
	to.drawBorder(Rect(322 + layoutOffsetX, 222, 99, 76) + pos.topLeft(), Colors::YELLOW);

	//buttons borders
	to.drawBorder(Rect(133 + layoutOffsetX, 312, 66, 34) + pos.topLeft(), Colors::METALLIC_GOLD);
	to.drawBorder(Rect(211 + layoutOffsetX, 312, 66, 34) + pos.topLeft(), Colors::METALLIC_GOLD);
	to.drawBorder(Rect(289 + layoutOffsetX, 312, 66, 34) + pos.topLeft(), Colors::METALLIC_GOLD);
}

CRecruitmentWindow::CRecruitmentWindow(const CGDwelling * Dwelling, int Level, const CArmedInstance * Dst, const std::function<void(CreatureID,int)> & Recruit, const std::function<void()> & onClose, int y_offset):
	CWindowObject(WidgetLayout::windowOptions(townLayout("recruit"), PLAYER_COLORED_BORDERED_STATUSBAR),
		inkRecruitLayout().isStruct() ? ImagePath::fromJson(inkRecruitLayout()["background"]) : getRecruitmentBackground(Dwelling, Level)),
	onRecruit(Recruit),
	onClose(onClose),
	level(Level),
	dst(Dst),
	selected(nullptr),
	dwelling(Dwelling)
{
	// 水墨版居中摆（原版从宗门打开时往上挪，给底栏让位）
	if(!inkRecruitLayout().isStruct())
		moveBy(Point(0, y_offset));
	const int layoutOffsetX = (pos.w - 484) / 2;

	OBJECT_CONSTRUCTION;

	const JsonNode & layout = townLayout("recruit");
	const JsonNode & inkLayout = inkRecruitLayout();
	ink = inkLayout.isStruct();
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));
	statusbar->setTextColor(WidgetLayout::color(layout["statusColor"], Colors::WHITE));

	if(ink)
	{
		const JsonNode & sliderLayout = inkLayout["slider"];
		slider = std::make_shared<CSlider>(WidgetLayout::point(sliderLayout, Point(0, 0)), static_cast<int>(sliderLayout["w"].Integer()),
			std::bind(&CRecruitmentWindow::sliderMoved, this, _1), 0, 0, 0, Orientation::HORIZONTAL);
		WidgetLayout::applySliderSkin(slider, inkLayout["sliderSkin"]);
	}
	else
	{
		slider = std::make_shared<CSlider>(Point(173 + layoutOffsetX, 280), 138, std::bind(&CRecruitmentWindow::sliderMoved, this, _1), 0, 0, 0, Orientation::HORIZONTAL);
		WidgetLayout::applySliderSkin(slider, layout["sliderSkin"]);
	}

	maxButton = std::make_shared<CButton>(Point(134 + layoutOffsetX, 313), AnimationPath::builtin("IRCBTNS.DEF"), LIBRARY->generaltexth->zelp[553], std::bind(&CSlider::scrollToMax, slider), EShortcut::RECRUITMENT_MAX);
	buyButton = std::make_shared<CButton>(Point(212 + layoutOffsetX, 313), AnimationPath::builtin("IBY6432.DEF"), LIBRARY->generaltexth->zelp[554], std::bind(&CRecruitmentWindow::buy, this), EShortcut::GLOBAL_ACCEPT);
	cancelButton = std::make_shared<CButton>(Point(290 + layoutOffsetX, 313), AnimationPath::builtin("ICN6432.DEF"), LIBRARY->generaltexth->zelp[555], std::bind(&CRecruitmentWindow::close, this), EShortcut::GLOBAL_CANCEL);

	title = std::make_shared<CLabel>(243 + layoutOffsetX, 32, FONT_BIG, ETextAlignment::CENTER, townColor("recruit", Colors::YELLOW));
	availableValue = std::make_shared<CLabel>(204 + layoutOffsetX, 253, FONT_SMALL, ETextAlignment::CENTER, townColor("recruit", Colors::WHITE));
	toRecruitValue = std::make_shared<CLabel>(279 + layoutOffsetX, 253, FONT_SMALL, ETextAlignment::CENTER, townColor("recruit", Colors::WHITE));

	costPerTroopValue = std::make_shared<CreatureCostBox>(Rect(64 + layoutOffsetX, 222, 97, 74), LIBRARY->generaltexth->allTexts[346]);
	totalCostValue = std::make_shared<CreatureCostBox>(Rect(323 + layoutOffsetX, 222, 97, 74), LIBRARY->generaltexth->allTexts[466]);

	availableTitle = std::make_shared<CLabel>(204 + layoutOffsetX, 233, FONT_SMALL, ETextAlignment::CENTER, townColor("recruit", Colors::WHITE), LIBRARY->generaltexth->allTexts[465]);
	toRecruitTitle = std::make_shared<CLabel>(279 + layoutOffsetX, 233, FONT_SMALL, ETextAlignment::CENTER, townColor("recruit", Colors::WHITE), LIBRARY->generaltexth->allTexts[16]);

	WidgetLayout::applyButton(maxButton, layout["max"]);
	WidgetLayout::applyButton(buyButton, layout["buy"]);
	WidgetLayout::applyButton(cancelButton, layout["cancel"]);
	costPerTroopValue->setTextColor(townColor("recruit", Colors::WHITE));
	totalCostValue->setTextColor(townColor("recruit", Colors::WHITE));

	if(ink)
	{
		// 水墨：原版的数值框、单价/合计框不用（另画），标题改左上角毛笔字，三键与关闭键按水墨布局摆
		for(const auto & widget : std::initializer_list<std::shared_ptr<CIntObject>>{availableValue, toRecruitValue, availableTitle, toRecruitTitle, costPerTroopValue, totalCostValue})
			widget->disable();
		const JsonNode & titleLayout = inkLayout["title"];
		title = inkRecruitLabel(titleLayout, "");
		WidgetLayout::applyButton(maxButton, inkLayout["max"]);
		WidgetLayout::applyButton(buyButton, inkLayout["buy"]);
		WidgetLayout::applyButton(cancelButton, inkLayout["cancel"]);
		if(inkLayout["close"].isStruct())
		{
			inkClose = std::make_shared<CButton>(Point(0, 0), AnimationPath::fromJson(inkLayout["close"]["image"]), LIBRARY->generaltexth->zelp[555], std::bind(&CRecruitmentWindow::close, this));
			WidgetLayout::applyButton(inkClose, inkLayout["close"]);
		}
	}

	availableCreaturesChanged();
}

void CRecruitmentWindow::availableCreaturesChanged()
{
	OBJECT_CONSTRUCTION;

	size_t selectedIndex = 0;

	if(!cards.empty() && selected) // find position of selected item
		selectedIndex = std::find(cards.begin(), cards.end(), selected) - cards.begin();

	select(nullptr);

	cards.clear();

	for(int i=0; i<dwelling->creatures.size(); i++)
	{
		//find appropriate level
		if(level >= 0 && i != level)
			continue;

		int amount = dwelling->creatures[i].first;

		//create new cards
		for(auto & creature : std::views::reverse(dwelling->creatures[i].second))
			cards.push_back(std::make_shared<CCreatureCard>(this, creature.toCreature(), amount));
	}

	if(ink)
	{
		// 水墨：卡在 cards 区里居中排开，卡距不超过 maxGap
		const JsonNode & cardsLayout = inkRecruitLayout()["cards"];
		const int size = static_cast<int>(cardsLayout["size"].Integer());
		const int width = static_cast<int>(cardsLayout["w"].Integer());
		const int count = static_cast<int>(cards.size());
		int gap = 0;
		if(count > 1)
			gap = std::clamp((width - count * size) / (count - 1), 4, static_cast<int>(cardsLayout["maxGap"].Integer()));
		const int total = count * size + std::max(0, count - 1) * gap;
		int x = static_cast<int>(cardsLayout["x"].Integer()) + (width - total) / 2;
		for(auto & card : cards)
		{
			card->moveBy(Point(x, static_cast<int>(cardsLayout["y"].Integer())));
			x += size + gap;
		}
		select(cards[selectedIndex]);
		if(slider->getValue() == slider->getAmount())
			slider->scrollToMax();
		else
			sliderMoved(slider->getAmount());
		return;
	}

	const int creatureWidth = 102;

	//normal distance between cards - 18px
	int requiredSpace = 18;
	//maximum distance we can use without reaching window borders
	int availableSpace = pos.w - 50 - creatureWidth * (int)cards.size();

	if (cards.size() > 1) // avoid division by zero
		availableSpace /= (int)cards.size() - 1;
	else
		availableSpace = 0;

	assert(availableSpace >= 0);

	const int spaceBetween = std::min(requiredSpace, availableSpace);
	const int totalCreatureWidth = spaceBetween + creatureWidth;

	//now we know total amount of cards and can move them to correct position
	int curx = pos.w / 2 - (creatureWidth*(int)cards.size()/2) - (spaceBetween*((int)cards.size()-1)/2);
	for(auto & card : cards)
	{
		card->moveBy(Point(curx, 64));
		curx += totalCreatureWidth;
	}

	//restore selection
	select(cards[selectedIndex]);

	if(slider->getValue() == slider->getAmount())
		slider->scrollToMax();
	else // if slider already at 0 - emulate call to sliderMoved()
		sliderMoved(slider->getAmount());
}

void CRecruitmentWindow::sliderMoved(int to)
{
	if(!selected)
		return;

	buyButton->block(!to || !GAME->interface()->makingTurn);
	availableValue->setText(std::to_string(selected->amount - to));
	toRecruitValue->setText(std::to_string(to));

	totalCostValue->set(selected->creature->getFullRecruitCost() * to);
	if(ink)
		updateInk();
}

std::string CRecruitmentWindow::inkTitle() const
{
	// “招收 · 兵营名”：宗门里取本级已建的最高一级兵营，野外兵营取建筑名
	std::string place;
	if(const auto * town = dynamic_cast<const CGTownInstance *>(dwelling))
	{
		const int tier = level >= 0 ? level : 0;
		for(int upgrade = 0; upgrade < 5; ++upgrade)
		{
			const BuildingID building = BuildingID::getDwellingFromLevel(tier, upgrade);
			if(town->hasBuilt(building))
				place = InkHud::buildingShortName(town->getTown()->buildings.at(building)->getNameTranslated());
		}
	}
	else
		place = dwelling->getObjectName().toString(&GAME->translator());
	MetaString text = MetaString::createFromRawString(inkRecruitText(place.empty() ? "titlePlain" : "title"));
	if(!place.empty())
		text.replaceRawString(place);
	return text.toString(&GAME->translator());
}

void CRecruitmentWindow::updateInk()
{
	OBJECT_CONSTRUCTION;
	inkParts.clear();
	if(!selected)
		return;
	const JsonNode & layout = inkRecruitLayout();
	const CCreature * creature = selected->creature;
	const int amount = slider->getValue();
	const TResources unitCost = creature->getFullRecruitCost();

	// 本周可招 N · 单价 X 灵石
	{
		std::string price;
		for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
			if(unitCost[resource])
				price += (price.empty() ? "" : "、") + std::to_string(unitCost[resource]) + " " + resource.toResource()->getNameTranslated();
		MetaString line = MetaString::createFromRawString(inkRecruitText("subtitle"));
		line.replaceNumber(selected->amount);
		line.replaceRawString(price);
		inkParts.push_back(inkRecruitLabel(layout["subtitle"], line.toString(&GAME->translator())));
	}

	// 五项属性
	{
		const JsonNode & stats = layout["stats"];
		const Point origin = WidgetLayout::point(stats, Point(0, 0));
		const int valueX = static_cast<int>(stats["valueX"].Integer());
		const int step = static_cast<int>(stats["step"].Integer());
		const std::vector<std::pair<std::string, std::string>> rows = {
			{"attack", std::to_string(creature->getBaseAttack())},
			{"defense", std::to_string(creature->getBaseDefense())},
			{"damage", std::to_string(creature->getBaseDamageMin()) + "–" + std::to_string(creature->getBaseDamageMax())},
			{"health", std::to_string(creature->getBaseHitPoints())},
			{"speed", std::to_string(creature->getBaseSpeed())},
		};
		for(size_t i = 0; i < rows.size(); ++i)
		{
			const int y = origin.y + static_cast<int>(i) * step;
			inkParts.push_back(std::make_shared<CLabel>(origin.x, y, WidgetLayout::font(stats["labelFont"], FONT_TINY), ETextAlignment::CENTERLEFT,
				WidgetLayout::color(stats["labelColor"], Colors::WHITE), inkRecruitText("stat." + rows[i].first)));
			inkParts.push_back(std::make_shared<CLabel>(valueX, y, WidgetLayout::font(stats["font"], FONT_SMALL), ETextAlignment::CENTERLEFT,
				WidgetLayout::color(stats["color"], Colors::WHITE), rows[i].second));
		}
	}

	// 招入去处：修士麾下或驻守，已有同种兵时注明并入
	{
		const JsonNode & target = layout["target"];
		inkParts.push_back(inkRecruitLabel(target["label"], inkRecruitText("target")));
		const JsonNode & chip = target["chip"];
		if(auto plate = InkHud::Sprite::read(chip).create())
			inkParts.push_back(plate);
		std::string where = inkRecruitText("garrison");
		if(const auto * hero = dynamic_cast<const CGHeroInstance *>(dst))
		{
			MetaString line = MetaString::createFromRawString(inkRecruitText("heroArmy"));
			line.replaceRawString(GAME->translator().translate(hero->getNameTextID()));
			where = line.toString(&GAME->translator());
		}
		const Point chipCenter = WidgetLayout::point(chip, Point()) + Point(static_cast<int>(chip["w"].Integer()) / 2, static_cast<int>(chip["h"].Integer()) / 2);
		inkParts.push_back(std::make_shared<CLabel>(chipCenter.x, chipCenter.y, WidgetLayout::font(chip["font"], FONT_SMALL), ETextAlignment::CENTER,
			WidgetLayout::color(chip["color"], Colors::WHITE), where));
		const SlotID slot = dst->getSlotFor(creature->getId());
		std::string note;
		if(!slot.validSlot())
			note = inkRecruitText("noSlot");
		else if(dst->hasStackAtSlot(slot))
		{
			MetaString line = MetaString::createFromRawString(inkRecruitText("merge"));
			line.replaceRawString(creature->getNamePluralTranslated());
			note = line.toString(&GAME->translator());
		}
		inkParts.push_back(inkRecruitLabel(target["note"], note));
	}

	// 大号招收数、滑条两端数
	inkParts.push_back(inkRecruitLabel(layout["count"], std::to_string(amount), ETextAlignment::CENTER));
	inkParts.push_back(inkRecruitLabel(layout["countLabel"], inkRecruitText("countLabel"), ETextAlignment::CENTER));
	{
		const JsonNode & range = layout["range"];
		const int y = static_cast<int>(range["y"].Integer());
		const EFonts font = WidgetLayout::font(range["font"], FONT_TINY);
		const ColorRGBA color = WidgetLayout::color(range["color"], Colors::WHITE);
		inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(range["left"].Integer()), y, font, ETextAlignment::TOPLEFT, color, "0"));
		inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(range["right"].Integer()), y, font, ETextAlignment::TOPRIGHT, color, std::to_string(slider->getAmount())));
	}

	// 合计：各资源图标 + 数；现有灵石与最多可招
	{
		const JsonNode & total = layout["total"];
		inkParts.push_back(inkRecruitLabel(total["label"], inkRecruitText("total")));
		const int iconSize = static_cast<int>(total["icon"].Integer());
		const EFonts font = WidgetLayout::font(total["font"], FONT_MEDIUM);
		int x = static_cast<int>(total["x"].Integer());
		const int y = static_cast<int>(total["y"].Integer());
		const TResources sum = unitCost * std::max(amount, 1);
		for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		{
			if(!sum[resource])
				continue;
			auto icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
			inkParts.push_back(std::make_shared<CCoverImage>(icon, Rect(x, y, iconSize, iconSize)));
			const std::string value = TextOperations::formatMetric(unitCost[resource] * amount, 7);
			inkParts.push_back(std::make_shared<CLabel>(x + iconSize + 4, y + iconSize / 2, font, ETextAlignment::CENTERLEFT, WidgetLayout::color(total["color"], Colors::WHITE), value));
			x += iconSize + 4 + static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(value)) + static_cast<int>(total["spacing"].Integer());
		}
		MetaString have = MetaString::createFromRawString(inkRecruitText("have"));
		have.replaceRawString(TextOperations::formatMetric(GAME->interface()->cb->getResourceAmount(EGameResID::GOLD), 7));
		have.replaceNumber(slider->getAmount());
		inkParts.push_back(inkRecruitLabel(layout["have"], have.toString(&GAME->translator()), ETextAlignment::CENTERLEFT, Point(x - static_cast<int>(total["x"].Integer()), 0)));
	}

	// 招收键上写人数
	const JsonNode & buyText = layout["buyText"];
	MetaString buyLine = MetaString::createFromRawString(inkRecruitText("buy"));
	buyLine.replaceNumber(amount);
	buyButton->setTextOverlay(buyLine.toString(&GAME->translator()), WidgetLayout::font(buyText["font"], FONT_MEDIUM), WidgetLayout::color(buyText["color"], Colors::WHITE));
	redraw();
}

/// 拆分（分割兵马）窗布局：gameWindows.json 的 "split" 节（模组换皮用），没有时为空节点、一律按原版。
/// "window"：窗口选项（见 WidgetLayout::windowOptions，换了不带玩家色的底图时给 "playerColored": false）；
/// "title"：标题标签（位置、字体、颜色）；"inputColor"：左右两个数字框的字色；"sliderSkin"：滑条换皮；
/// "ok"、"cancel"：确认、取消按钮换图换位（见 WidgetLayout::applyButton）
static const JsonNode & splitLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["split"];
}

/// 拆分窗水墨布局：gameWindows.json "split"."ink"（概念图 38，坐标相对窗口左上角，逻辑像素）。
/// "background"、"close"、"title"、"subtitle"；"cards"{"left","right"{"x","y"},"size","inset","frames"[阶位]}；
/// "inputs"{"left","right"{"x","y"}（输入框中心）,"color"}；"labels"{"left","right"}（原队 / 新队）；
/// "slider"{"x","y","w"}、"sliderSkin"；"chips"{"x"[3],"y","chip","chipOn","font","color","onColor"}；"ok"、"cancel"
static const JsonNode & inkSplitLayout()
{
	return splitLayout()["ink"];
}

CSplitWindow::CSplitWindow(const CCreature * creature, std::function<void(int, int)> callback_, int leftMin_, int rightMin_, int leftAmount_, int rightAmount_)
	: CWindowObject(WidgetLayout::windowOptions(splitLayout()["window"], PLAYER_COLORED),
		inkSplitLayout().isStruct() ? ImagePath::fromJson(inkSplitLayout()["background"]) : ImagePath::builtin("GPUCRDIV")),
	callback(callback_),
	leftAmount(leftAmount_),
	rightAmount(rightAmount_),
	leftMin(leftMin_),
	rightMin(rightMin_)
{
	OBJECT_CONSTRUCTION;

	int total = leftAmount + rightAmount;
	int leftMax = total - rightMin;
	int rightMax = total - leftMin;
	int defaultRightAmount = rightAmount;
	if(settings["general"]["enableUiEnhancements"].Bool())
		defaultRightAmount = std::clamp(total -1, rightMin, rightMax);
	leftAmount = total - defaultRightAmount;
	rightAmount = defaultRightAmount;

	ok = std::make_shared<CButton>(Point(20, 263), AnimationPath::builtin("IOK6432"), CButton::tooltip(), std::bind(&CSplitWindow::apply, this), EShortcut::GLOBAL_ACCEPT);
	cancel = std::make_shared<CButton>(Point(214, 263), AnimationPath::builtin("ICN6432"), CButton::tooltip(), std::bind(&CSplitWindow::close, this), EShortcut::GLOBAL_CANCEL);
	const JsonNode & layout = splitLayout();
	WidgetLayout::applyButton(ok, layout["ok"]);
	WidgetLayout::applyButton(cancel, layout["cancel"]);

	int sliderPosition = total - leftMin - rightMin;

	leftInput = std::make_shared<CTextInput>(Rect(20, 218, 100, 36), FONT_BIG, ETextAlignment::CENTER, true);
	rightInput = std::make_shared<CTextInput>(Rect(176, 218, 100, 36), FONT_BIG, ETextAlignment::CENTER, true);
	if(!layout["inputColor"].isNull())
	{
		leftInput->setColor(WidgetLayout::color(layout["inputColor"], Colors::WHITE));
		rightInput->setColor(WidgetLayout::color(layout["inputColor"], Colors::WHITE));
	}

	leftInput->setCallback(std::bind(&CSplitWindow::setAmountText, this, _1, true));
	rightInput->setCallback(std::bind(&CSplitWindow::setAmountText, this, _1, false));

	//add filters to allow only number input
	leftInput->setFilterNumber(leftMin, leftMax);
	rightInput->setFilterNumber(rightMin, rightMax);

	leftInput->setText(std::to_string(leftAmount));
	rightInput->setText(std::to_string(rightAmount));

	animLeft = std::make_shared<CCreaturePic>(20, 54, creature, true, false);
	animRight = std::make_shared<CCreaturePic>(177, 54,creature, true, false);

	slider = std::make_shared<CSlider>(Point(21, 194), 257, std::bind(&CSplitWindow::sliderMoved, this, _1), 0, sliderPosition, defaultRightAmount - rightMin, Orientation::HORIZONTAL);
	WidgetLayout::applySliderSkin(slider, layout["sliderSkin"]);

	MetaString titleStr = MetaString::createFromTextID("core.genrltxt.256");
	titleStr.replaceNamePlural(creature->getId());
	title = WidgetLayout::label(layout["title"], Point(150, 34), FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, titleStr.toString(&GAME->translator()));

	const JsonNode & inkLayout = inkSplitLayout();
	ink = inkLayout.isStruct();
	if(!ink)
		return;

	// 水墨：两张阶位卡（头像）换掉动画，数字框、滑条、按钮按水墨布局摆，加三枚快捷签和关闭键
	animLeft->disable();
	animRight->disable();
	title->disable();
	const auto text = [](const std::string & key){ return LIBRARY->generaltexth->translate("vcmi.inkSplit." + key); };
	inkParts.push_back(WidgetLayout::label(inkLayout["title"], Point(19, 8), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE, text("title")));
	MetaString subtitle = MetaString::createFromRawString(text("subtitle"));
	subtitle.replaceRawString(creature->getNamePluralTranslated());
	subtitle.replaceNumber(total);
	inkParts.push_back(WidgetLayout::label(inkLayout["subtitle"], Point(80, 18), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, subtitle.toString(&GAME->translator())));

	const JsonNode & cards = inkLayout["cards"];
	const int size = static_cast<int>(cards["size"].Integer());
	const int inset = static_cast<int>(cards["inset"].Integer());
	const int tier = InkHud::creatureTier(creature);
	const auto & frames = cards["frames"].Vector();
	for(const char * side : {"left", "right"})
	{
		const Point at = WidgetLayout::point(cards[side], Point(0, 0));
		if(tier < static_cast<int>(frames.size()) && frames[tier].isString())
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), at));
		auto face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		inkParts.push_back(std::make_shared<CCoverImage>(face, Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
	}
	const JsonNode & labels = inkLayout["labels"];
	inkParts.push_back(WidgetLayout::label(labels["left"], Point(), FONT_TINY, ETextAlignment::CENTER, Colors::WHITE, text("left")));
	inkParts.push_back(WidgetLayout::label(labels["right"], Point(), FONT_TINY, ETextAlignment::CENTER, Colors::WHITE, text("right")));

	const JsonNode & inputs = inkLayout["inputs"];
	for(const auto & [input, side] : {std::pair{leftInput, "left"}, std::pair{rightInput, "right"}})
	{
		// 输入框尺寸不变，中心对到数字框中心
		input->moveTo(pos.topLeft() + WidgetLayout::point(inputs[side], Point(0, 0)) - Point(input->pos.w / 2, input->pos.h / 2));
		input->setColor(WidgetLayout::color(inputs["color"], Colors::WHITE));
	}

	const JsonNode & sliderLayout = inkLayout["slider"];
	const int sliderValue = slider->getValue();
	slider = std::make_shared<CSlider>(WidgetLayout::point(sliderLayout, Point(0, 0)), static_cast<int>(sliderLayout["w"].Integer()),
		std::bind(&CSplitWindow::sliderMoved, this, _1), 0, sliderPosition, sliderValue, Orientation::HORIZONTAL);
	WidgetLayout::applySliderSkin(slider, inkLayout["sliderSkin"]);

	WidgetLayout::applyButton(ok, inkLayout["ok"]);
	WidgetLayout::applyButton(cancel, inkLayout["cancel"]);
	if(inkLayout["close"].isStruct())
	{
		inkClose = std::make_shared<CButton>(Point(0, 0), AnimationPath::fromJson(inkLayout["close"]["image"]), CButton::tooltip(), std::bind(&CSplitWindow::close, this));
		WidgetLayout::applyButton(inkClose, inkLayout["close"]);
	}

	const JsonNode & chips = inkLayout["chips"];
	for(int i = 0; i < 3; ++i)
	{
		const Point at(static_cast<int>(chips["x"].Vector()[i].Integer()), static_cast<int>(chips["y"].Integer()));
		inkChips[i] = std::make_shared<CButton>(at, AnimationPath::fromJson(chips["chip"]), CButton::tooltip(), [this, i](){ applyPreset(i); });
	}
	updateInkChips();
}

void CSplitWindow::applyPreset(int preset)
{
	// 0：新队只分 1 名；1：对半（单数多的留在原队）；2：原队只留 1 名。都受两边最少数限制
	const int total = leftAmount + rightAmount;
	int right = rightAmount;
	if(preset == 0)
		right = 1;
	else if(preset == 1)
		right = total / 2;
	else
		right = total - 1;
	right = std::clamp(right, rightMin, total - leftMin);
	setAmount(right, false);
	slider->scrollTo(rightAmount - rightMin);
	updateInkChips();
}

void CSplitWindow::updateInkChips()
{
	if(!ink)
		return;
	// 当前分法正好是某枚签时，那枚签亮成米色实底
	const JsonNode & chips = inkSplitLayout()["chips"];
	const int total = leftAmount + rightAmount;
	const std::array<int, 3> presets = {1, total / 2, total - 1};
	for(int i = 0; i < 3; ++i)
	{
		if(!inkChips[i])
			continue;
		const bool on = rightAmount == presets[i];
		inkChips[i]->setImage(AnimationPath::fromJson(on ? chips["chipOn"] : chips["chip"]));
		inkChips[i]->setTextOverlay(LIBRARY->generaltexth->translate("vcmi.inkSplit.preset." + std::to_string(i)), WidgetLayout::font(chips["font"], FONT_SMALL),
			WidgetLayout::color(on ? chips["onColor"] : chips["color"], Colors::WHITE));
	}
	redraw();
}

void CSplitWindow::setAmountText(std::string text, bool left)
{
	int amount = 0;
	if(text.length())
	{
		try
		{
			amount = std::stoi(text);
		}
		catch(const std::exception &)
		{
			amount = left ? leftAmount : rightAmount;
		}

		int total = leftAmount + rightAmount;
		if(amount > total)
			amount = total;
	}

	setAmount(amount, left);
	slider->scrollTo(rightAmount - rightMin);
}

void CSplitWindow::setAmount(int value, bool left)
{
	int total = leftAmount + rightAmount;
	leftAmount  = left ? value : total - value;
	rightAmount = left ? total - value : value;

	leftInput->setText(std::to_string(leftAmount));
	rightInput->setText(std::to_string(rightAmount));
}

void CSplitWindow::apply()
{
	callback(leftAmount, rightAmount);
	close();
}

void CSplitWindow::sliderMoved(int to)
{
	setAmount(rightMin + to, false);
}

/// 修为精进（升级选技能）布局：gameWindows.json 的 "levelUp" 节（模组换皮用）。
/// 标题、头像、升级说明、主属性图标与加点、技能三选一框、左右翻看、确定按钮的位置，字色与选中框色。
/// 没有布局文件时返回空节点，各项按原版。
static const JsonNode & levelUpLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["levelUp"];
}

/// 水墨版底图（整屏墨带）在 "levelUp"."ink"."background"，没有就用原版
static ImagePath levelUpBackground()
{
	const JsonNode & ink = levelUpLayout()["ink"];
	return ink.isStruct() ? ImagePath::fromJson(ink["background"]) : ImagePath::builtin("LVLUPBKG");
}

CLevelWindow::CLevelWindow(CPlayerInterface * askedInterface, const CGHeroInstance * hero, PrimarySkill pskill, const std::vector<SecondarySkill> & skills, bool moreLevels, QuestionID question)
	: CWindowObject(WidgetLayout::windowOptions(levelUpLayout()["window"], PLAYER_COLORED), levelUpBackground()),
	skillViewOffset(0)
{
	OBJECT_CONSTRUCTION;

	initLevelUpData(askedInterface, hero, skills, moreLevels, question);
	createLevelUpControls(pskill);
	setRedrawParent(true);
	redraw();
}

void CLevelWindow::initLevelUpData(CPlayerInterface * askedInterface, const CGHeroInstance * heroInstance, const std::vector<SecondarySkill> & availableSkills, bool moreLevels, QuestionID question)
{
	owner = askedInterface;
	moreLevelsFollow = moreLevels;
	owner->showingDialog->setBusy();
	selectionSubmitted = false;
	hero = heroInstance;
	questionID = question;
	skills = availableSkills;
	skillViewOffset = 0;
	sortedSkills = availableSkills;
	std::sort(sortedSkills.begin(), sortedSkills.end(), [heroInstance](auto a, auto b) {
		if(heroInstance->getSecSkillLevel(a) == heroInstance->getSecSkillLevel(b))
			return LIBRARY->skillh->getById(a)->getNameTranslated() < LIBRARY->skillh->getById(b)->getNameTranslated();
		return heroInstance->getSecSkillLevel(a) > heroInstance->getSecSkillLevel(b);
	});
}

CLevelWindow::~CLevelWindow()
{
	*inkAlive = false;
}

void CLevelWindow::createLevelUpControls(PrimarySkill pskill)
{
	buttonLeft.reset();
	buttonRight.reset();
	portrait.reset();
	ok.reset();
	mainTitle.reset();
	levelTitle.reset();
	skillIcon.reset();
	skillValue.reset();

	if(levelUpLayout()["ink"].isStruct())
	{
		ink = true;
		inkSkill = pskill;
		inkSelected = skills.size() == 1 ? 0 : -1;
		buildInk();
		return;
	}

	createSkillBox();

	const auto & layout = levelUpLayout();
	if(skills.size() > 3)
	{
		buttonLeft = std::make_shared<CButton>(Point(23, 309), AnimationPath::builtin("HSBTNS3"), CButton::tooltip(), [this](){
			if(skillViewOffset > 0)
				skillViewOffset--;
			else
				skillViewOffset = this->skills.size() - 1;
			createSkillBox();
		}, EShortcut::MOVE_LEFT);
		buttonRight = std::make_shared<CButton>(Point(pos.w - 45, 309), AnimationPath::builtin("HSBTNS5"), CButton::tooltip(), [this](){
			if(skillViewOffset < this->skills.size() - 1)
				skillViewOffset++;
			else
				skillViewOffset = 0;
			createSkillBox();
		}, EShortcut::MOVE_RIGHT);
		WidgetLayout::applyButton(buttonLeft, layout["buttonLeft"]);
		WidgetLayout::applyButton(buttonRight, layout["buttonRight"]);
	}

	const Point portraitPos = WidgetLayout::point(layout["portrait"], Point(170, 66));
	portrait = std::make_shared<CHeroArea>(portraitPos.x, portraitPos.y, hero);
	portrait->addClickCallback(nullptr);
	portrait->addRClickCallback([hero = hero](){ ENGINE->windows().createAndPushWindow<CRClickPopupInt>(std::make_shared<CHeroWindow>(hero)); });
	ok = std::make_shared<CButton>(Point(296, 413), AnimationPath::builtin("IOKAY"), CButton::tooltip(), std::bind(&CLevelWindow::submitSelection, this), EShortcut::GLOBAL_ACCEPT);
	WidgetLayout::applyButton(ok, layout["ok"]);

	//%s has gained a level.
	MetaString mainTitleText;
	mainTitleText.appendTextID("core.genrltxt.444");
	mainTitleText.replaceTextID(hero->getNameTextID());

	mainTitle = WidgetLayout::label(layout["mainTitle"], Point(192, 33), FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, mainTitleText.toString(&GAME->translator()));

	//%s is now a level %d %s.
	MetaString levelTitleText;
	levelTitleText.appendTextID("core.genrltxt.445");
	levelTitleText.replaceTextID(hero->getNameTextID());
	levelTitleText.replaceNumber(hero->level);
	levelTitleText.replaceTextID(hero->getClassNameTextID());

	MetaString skillValueText;
	skillValueText.appendTextID("core.priskill", pskill.getNum());
	skillValueText.appendRawString(" +1");

	levelTitle = WidgetLayout::label(layout["levelTitle"], Point(192, 162), FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, levelTitleText.toString(&GAME->translator()));
	const Point iconPos = WidgetLayout::point(layout["skillIcon"], Point(174, 190));
	skillIcon = std::make_shared<CAnimImage>(AnimationPath::builtin("PSKIL42"), pskill.getNum(), 0, iconPos.x, iconPos.y);
	skillValue = WidgetLayout::label(layout["skillValue"], Point(192, 253), FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, skillValueText.toString(&GAME->translator()));
}

std::vector<SecondarySkill> getSkillsToShow(const std::vector<SecondarySkill>& skills, int offset, int count);

/// 水墨修为精进布局 "levelUp"."ink"（逻辑像素，相对整屏窗口左上角）：
/// "background"；"figure"{"x","y","default","classes"{职业: 图}}；"line"（名字　几级 → 几级）；
/// "primary"{"x"[4](中心),"y","font","color","raised"{"dx","dy","font","color","valueColor"},"glows"[4]{"image","x","y"}(加的那项换上的亮图标)}；
/// "hint"（只能选一门…）；"cards"{"x","y","w","h","gap","images"[[一张时 未选,选中],[两张…],[三张…]],
///   "icon"{"dx","dy","w","h"},"name"{"dx","dy","font","color"},"level"{"dx","dy","font","color","newColor"},
///   "bullets"{"dx","dy","right"(距卡右边),"gap","max","font","color","dot"{"image","dx","dy"}}}；
/// "pagePrev"/"pageNext"{x,y,image}（多于三门时）；"ok"{x,y,image}（领悟）；"more"（后面还有一级）
void CLevelWindow::buildInk()
{
	OBJECT_CONSTRUCTION;
	inkParts.clear();
	const JsonNode & layout = levelUpLayout()["ink"];
	const auto text = [](const std::string & key) { return LIBRARY->generaltexth->translate("vcmi.inkLevel." + key); };
	const auto num = [](const JsonNode & node, int fallback = 0) { return node.isNumber() ? static_cast<int>(node.Integer()) : fallback; };
	const auto place = [&](const JsonNode & node, const std::string & value, ETextAlignment align = ETextAlignment::TOPLEFT, EFonts fallback = FONT_SMALL)
	{
		const Point at = WidgetLayout::point(node, Point());
		inkParts.push_back(std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), WidgetLayout::alignment(node["alignment"], align),
			WidgetLayout::color(node["color"], Colors::WHITE), value));
	};

	// 立绘（按职业）
	const JsonNode & figure = layout["figure"];
	const std::string classKey = hero->getHeroClass()->getJsonKey();
	const std::string shortKey = classKey.substr(classKey.find(':') + 1);
	const JsonNode & classes = figure["classes"];
	const JsonNode & chosen = !classes[classKey].isNull() ? classes[classKey] : (!classes[shortKey].isNull() ? classes[shortKey] : figure["default"]);
	if(chosen.isString())
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(chosen), WidgetLayout::point(figure, Point())));

	// 名字　几级 → 几级
	MetaString line = MetaString::createFromTextID("vcmi.inkLevel.line");
	line.replaceRawString(GAME->translator().translate(hero->getNameTextID()));
	line.replaceRawString(WidgetLayout::chineseNumber(std::max(1, static_cast<int>(hero->level) - 1)));
	line.replaceRawString(WidgetLayout::chineseNumber(hero->level));
	place(layout["line"], line.toString(&GAME->translator()), ETextAlignment::TOPLEFT, FONT_BIG);

	// 四维：值已含这一级加的那点，加的那项图标后亮一圈、值后标 +1
	const JsonNode & primary = layout["primary"];
	const auto & columns = primary["x"].Vector();
	for(int i = 0; i < 4 && i < static_cast<int>(columns.size()); ++i)
	{
		const int cx = static_cast<int>(columns[i].Integer());
		const int y = num(primary["y"]);
		const bool raised = i == inkSkill.getNum();
		// 加的那项换成亮图标（每项一张，绝对坐标）
		if(raised && i < static_cast<int>(primary["glows"].Vector().size()))
			if(auto glow = InkHud::Sprite::read(primary["glows"].Vector()[i]).create())
				inkParts.push_back(glow);
		const std::string value = std::to_string(hero->getPrimSkillLevel(PrimarySkill(i)));
		const EFonts font = WidgetLayout::font(primary["font"], FONT_MEDIUM);
		const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
		const JsonNode & plus = primary["raised"];
		const int plusWidth = raised ? static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(plus["font"], FONT_TINY))->getStringWidth("+1")) + num(plus["dx"]) : 0;
		const int x = cx - (static_cast<int>(fontPtr->getStringWidth(value)) + plusWidth) / 2;
		inkParts.push_back(std::make_shared<CLabel>(x, y, font, ETextAlignment::TOPLEFT, WidgetLayout::color(raised ? plus["valueColor"] : primary["color"], Colors::WHITE), value));
		if(raised)
			inkParts.push_back(std::make_shared<CLabel>(x + static_cast<int>(fontPtr->getStringWidth(value)) + num(plus["dx"]), y + num(plus["dy"]),
				WidgetLayout::font(plus["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(plus["color"], Colors::WHITE), "+1"));
	}

	// 一句提示
	place(layout["hint"], text(skills.empty() ? "hint.none" : (skills.size() == 1 ? "hint.one" : "hint.many")));
	if(moreLevelsFollow)
		place(layout["more"], text("more"));

	// 功法卡片：一页至多三张，宽度均分
	const std::vector<SecondarySkill> shown = skills.size() > 3 ? getSkillsToShow(sortedSkills, skillViewOffset, 3) : sortedSkills;
	const JsonNode & cards = layout["cards"];
	const int count = static_cast<int>(shown.size());
	const int gap = num(cards["gap"], 20);
	const int cardW = count > 0 ? (num(cards["w"], 620) - gap * (count - 1)) / count : 0;
	const int cardH = num(cards["h"], 90);
	std::weak_ptr<bool> token = inkAlive;
	for(int i = 0; i < count; ++i)
	{
		const SecondarySkill skill = shown[i];
		const auto * type = LIBRARY->skillh->getById(skill);
		const int current = hero->getSecSkillLevel(skill);
		const int next = std::min(current + 1, 3);
		const bool on = i == inkSelected;
		const Point at(num(cards["x"]) + (cardW + gap) * i, num(cards["y"]));
		const auto & images = cards["images"].Vector();
		if(count - 1 < static_cast<int>(images.size()))
		{
			const auto & pair = images[count - 1].Vector();
			if(pair.size() > (on ? 1u : 0u))
				inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(pair[on ? 1 : 0]), at));
		}
		// 大号功法图（82×93 的比例，自带框与等级菱）
		const JsonNode & icon = cards["icon"];
		inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("SECSK82"), skill.toSkill()->getIconIndex(next - 1), 0, EImageBlitMode::COLORKEY),
			Rect(at + Point(num(icon["dx"]), num(icon["dy"])), Point(num(icon["w"], 54), num(icon["h"], 61)))));
		const JsonNode & name = cards["name"];
		inkParts.push_back(std::make_shared<CLabel>(at.x + num(name["dx"]), at.y + num(name["dy"]), WidgetLayout::font(name["font"], FONT_BIG), ETextAlignment::TOPLEFT,
			WidgetLayout::color(name["color"], Colors::WHITE), type->getNameTranslated()));
		const JsonNode & level = cards["level"];
		const std::string levelName = GAME->translator().translate("core.skilllev", next - 1);
		const std::string levelText = current == 0 ? text("newSkill") + "　·　" + levelName : GAME->translator().translate("core.skilllev", current - 1) + "　→　" + levelName;
		inkParts.push_back(std::make_shared<CLabel>(at.x + num(level["dx"]), at.y + num(level["dy"]), WidgetLayout::font(level["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(current == 0 ? level["newColor"] : level["color"], Colors::WHITE), levelText));

		// 效果：新一级的说明，去掉首行“{名字}”，按行与分号拆成几条
		std::string description = type->getDescriptionTranslated(next);
		if(boost::starts_with(description, "{"))
		{
			const size_t end = description.find('}');
			if(end != std::string::npos)
				description.erase(0, end + 1);
		}
		// 先把全角分号换成换行再按行拆（is_any_of 按字节拆会把多字节字切坏）
		boost::replace_all(description, "；", "\n");
		std::vector<std::string> items;
		boost::split(items, description, boost::is_any_of("\n"));
		const JsonNode & bullets = cards["bullets"];
		const EFonts bulletFont = WidgetLayout::font(bullets["font"], FONT_TINY);
		const int lineH = static_cast<int>(ENGINE->renderHandler().loadFont(bulletFont)->getLineHeight());
		int y = at.y + num(bullets["dy"]);
		int shownItems = 0;
		for(auto item : items)
		{
			boost::trim(item);
			if(item.empty() || shownItems >= num(bullets["max"], 4) || y + lineH > at.y + cardH - 4)
				continue;
			const JsonNode & dot = bullets["dot"];
			if(auto mark = InkHud::Sprite::read(dot).create(Point(at.x + num(bullets["dx"]), y)))
				inkParts.push_back(mark);
			auto label = std::make_shared<CMultiLineLabel>(Rect(at.x + num(bullets["dx"]) + num(bullets["textDx"], 12), y, cardW - num(bullets["dx"]) - num(bullets["textDx"], 12) - num(bullets["right"], 14),
				at.y + cardH - 4 - y), bulletFont, ETextAlignment::TOPLEFT, WidgetLayout::color(bullets["color"], Colors::WHITE), item);
			y += std::max(lineH, label->textSize.y) + num(bullets["gap"], 4);
			inkParts.push_back(label);
			shownItems++;
		}

		// 点卡选中；右键看原版说明
		inkParts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(cardW, cardH)), [this, token, i]()
		{
			if(auto live = token.lock(); live && *live && !selectionSubmitted)
			{
				inkSelected = i;
				buildInk();
			}
		}, [skill, next]()
		{
			const auto * popupType = LIBRARY->skillh->getById(skill);
			CRClickPopup::createAndPush(popupType->getDescriptionTranslated(next), std::make_shared<CComponent>(ComponentType::SEC_SKILL, skill, next));
		}, type->getNameTranslated()));
	}

	// 多于三门：翻页
	if(skills.size() > 3)
	{
		for(const char * key : {"pagePrev", "pageNext"})
		{
			const JsonNode & node = layout[key];
			const int delta = std::string(key) == "pagePrev" ? -1 : 1;
			inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(node["image"]), CButton::tooltip(text(key)), [this, token, delta]()
			{
				if(auto live = token.lock(); !live || !*live)
					return;
				const int size = static_cast<int>(skills.size());
				skillViewOffset = (skillViewOffset + delta + size) % size;
				inkSelected = -1;
				buildInk();
			}, delta < 0 ? EShortcut::MOVE_LEFT : EShortcut::MOVE_RIGHT));
		}
	}

	// 领悟（多于一门时要先点选）
	const JsonNode & okNode = layout["ok"];
	ok = std::make_shared<CButton>(WidgetLayout::point(okNode, Point()), AnimationPath::fromJson(okNode["image"]), CButton::tooltip(text("ok")),
		std::bind(&CLevelWindow::submitSelection, this), EShortcut::GLOBAL_ACCEPT);
	ok->block(skills.size() > 1 && inkSelected < 0);

	setRedrawParent(true);
	redraw();
}

void CLevelWindow::updateLevelUpData(CPlayerInterface * askedInterface, const CGHeroInstance * heroInstance, PrimarySkill pskill, const std::vector<SecondarySkill> & availableSkills, bool moreLevels, QuestionID question)
{
	OBJECT_CONSTRUCTION;

	initLevelUpData(askedInterface, heroInstance, availableSkills, moreLevels, question);
	createLevelUpControls(pskill);
	setRedrawParent(true);
	redraw();
}

std::vector<SecondarySkill> getSkillsToShow(const std::vector<SecondarySkill>& skills, int offset, int count)
{
	std::vector<SecondarySkill> result;

	int size = skills.size();
	if (size == 0 || count <= 0) return result;

	offset = offset % size; // ensure offset is within bounds
	for (int i = 0; i < std::min(count, size); ++i)
	{
		int index = (offset + i) % size; // ring buffer like
		result.push_back(skills[index]);
	}

	return result;
}

void CLevelWindow::createSkillBox()
{
	OBJECT_CONSTRUCTION;

	box.reset();

	std::vector<SecondarySkill> skillsToShow = skills.size() > 3 ? getSkillsToShow(sortedSkills, skillViewOffset, 3) : sortedSkills;
	if(!skillsToShow.empty())
	{
		std::vector<std::shared_ptr<CSelectableComponent>> comps;
		for(auto & skill : skillsToShow)
		{
			auto comp = std::make_shared<CSelectableComponent>(ComponentType::SEC_SKILL, skill, hero->getSecSkillLevel(SecondarySkill(skill))+1, CComponent::medium);
			comp->onChoose = std::bind(&CLevelWindow::submitSelection, this);
			comps.push_back(comp);
		}

		const auto & layout = levelUpLayout()["skills"];
		box = std::make_shared<CComponentBox>(comps, WidgetLayout::rect(layout, Rect(75, 300, pos.w - 150, 100)));
		if(!layout["textColor"].isNull())
			box->setTextColor(WidgetLayout::color(layout["textColor"], Colors::WHITE));
		if(!layout["selectionColor"].isNull())
			box->setSelectionColor(WidgetLayout::color(layout["selectionColor"], Colors::BRIGHT_YELLOW));
	}

	setRedrawParent(true);
	redraw();
}

void CLevelWindow::submitSelection()
{
	if(!selectionSubmitted)
	{
		int idx = -1;

		if(box)
			idx = box->selectedIndex();
		else if(ink)
			idx = inkSelected;

		// If there are skills available, we must not close without producing a valid choice
		// For a single available option, auto-pick it
		if(skills.empty())
		{
			answer(0);
		}
		else
		{
			if(idx == -1)
			{
				if(skills.size() == 1)
					idx = 0;
				else
					return; // require explicit selection
			}

			const auto & chosen = sortedSkills[(idx + skillViewOffset) % skills.size()];
			auto it = std::find(skills.begin(), skills.end(), chosen);

			answer(std::distance(skills.begin(), it));
		}

		selectionSubmitted = true;
		owner->showingDialog->setFree();
	}

	// Before a further level the window stays open, so that the chain reuses it instead of flickering.
	// The last one closes at once: a window pushed above it, e.g. a conquered garrison, would block it
	if(!questionID.hasValue() || !moreLevelsFollow)
		close();
}

void CLevelWindow::answer(ui32 selection)
{
	if(questionID.hasValue())
		owner->cb->selectionMade(selection, questionID);
}

void CLevelWindow::close()
{
	if(!selectionSubmitted && !skills.empty())
		return;

	CWindowObject::close();
}

/// 客栈水墨布局：townWindows.json "tavern"."ink"（概念图 33，坐标相对窗口左上角，逻辑像素）。
/// "background"、"close"、"title"、"subtitle"；"picture"{"x","y","w","h","frame"} 客栈画；"rumorSeal"/"rumorTitle"/"rumor" 闲谈；
/// "note" 招不了时的原因；"cards"{"x"[2],"y","w","h","on","off","empty", 卡内各项（相对卡左上角）："portrait","name","seal","class",
/// "specialty"{"icon","name","desc"},"primary"{"x","y","step","icon","dx","font","color"},"skillsLabel","skills"{"x","y","size","step"},
/// "armyLabel","army"{"x","y","size","step","inset","frames","count"},"cost"{"x","y","icon","font","color"},"hint"}；
/// "thievesGuild"/"cancel"/"recruit" 按钮，"recruitText" 招揽键字；"statusbar"{"x","y","w","h"}；"invite"{"label","image"}
static const JsonNode & inkTavernLayout()
{
	return townLayout("tavern")["ink"];
}

static std::string inkTavernText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkTavern." + key);
}

namespace
{
// 招贤价格：修仙宗门玩法按英雄流派算（1,400 灵石 + 1 份本流派主资源），原版 2500 金。界面只写灵石部分
ResourceSet tavernRecruitCost(const CGHeroInstance * hero)
{
	const auto & cb = *GAME->interface()->cb;
	return CultivationLogic::heroRecruitCost(cb, cb.getPlayerID().value_or(PlayerColor::NEUTRAL), hero);
}
}

CTavernWindow::CTavernWindow(const CGObjectInstance * TavernObj, const std::function<void()> & onWindowClosed)
	: CWindowObject(WidgetLayout::windowOptions(townLayout("tavern"), PLAYER_COLORED),
		inkTavernLayout().isStruct() ? ImagePath::fromJson(inkTavernLayout()["background"]) : ImagePath::builtin("TPTAVERN")),
	onWindowClosed(onWindowClosed),
	tavernObj(TavernObj),
	heroToInvite(nullptr)
{
	OBJECT_CONSTRUCTION;

	std::vector<const CGHeroInstance*> h = GAME->interface()->cb->getAvailableHeroes(TavernObj);
	if(h.size() < 2)
		h.resize(2, nullptr);

	selected = 0;
	if(!h[0])
		selected = 1;
	if(!h[0] && !h[1])
		selected = -1;

	oldSelected = -1;

	h1 = std::make_shared<HeroPortrait>(selected, 0, 72, 299, h[0], [this]() { if(!recruit->isBlocked()) recruitb(); });
	h2 = std::make_shared<HeroPortrait>(selected, 1, 162, 299, h[1], [this]() { if(!recruit->isBlocked()) recruitb(); });

	title = std::make_shared<CLabel>(197, 32, FONT_BIG, ETextAlignment::CENTER, townColor("tavern", Colors::YELLOW), LIBRARY->generaltexth->translate("core.jktext.37"));
	cost = std::make_shared<CLabel>(320, 328, FONT_SMALL, ETextAlignment::CENTER, townColor("tavern", Colors::WHITE), std::to_string(tavernRecruitCost(selected >= 0 ? h[selected] : nullptr)[EGameResID::GOLD]));
	heroDescription = std::make_shared<CTextBox>("", Rect(30, 373, 233, 35), 0, FONT_SMALL, ETextAlignment::CENTER, townColor("tavern", Colors::WHITE));
	heroesForHire = std::make_shared<CLabel>(145, 283, FONT_BIG, ETextAlignment::CENTER, townColor("tavern", Colors::YELLOW), LIBRARY->generaltexth->translate("core.jktext.38"));

	rumor = std::make_shared<CTextBox>(GAME->interface()->cb->getTavernRumor(tavernObj, &GAME->translator()), Rect(32, 188, 330, 66), 0, FONT_SMALL, ETextAlignment::CENTER, townColor("tavern", Colors::WHITE));

	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));
	cancel = std::make_shared<CButton>(Point(310, 428), AnimationPath::builtin("ICANCEL.DEF"), CButton::tooltip(LIBRARY->generaltexth->translate("core.tvrninfo.7")), std::bind(&CTavernWindow::close, this), EShortcut::GLOBAL_CANCEL);
	recruit = std::make_shared<CButton>(Point(272, 355), AnimationPath::builtin("TPTAV01.DEF"), CButton::tooltip(), std::bind(&CTavernWindow::recruitb, this), EShortcut::GLOBAL_ACCEPT);
	thiefGuild = std::make_shared<CButton>(Point(22, 428), AnimationPath::builtin("TPTAV02.DEF"), CButton::tooltip(LIBRARY->generaltexth->translate("core.tvrninfo.5")), std::bind(&CTavernWindow::thievesguildb, this), EShortcut::ADVENTURE_THIEVES_GUILD);
	const JsonNode & tavernLayout = townLayout("tavern");
	statusbar->setTextColor(WidgetLayout::color(tavernLayout["statusColor"], Colors::WHITE));
	WidgetLayout::applyButton(cancel, tavernLayout["cancel"]);
	WidgetLayout::applyButton(recruit, tavernLayout["recruit"]);
	WidgetLayout::applyButton(thiefGuild, tavernLayout["thievesGuild"]);

	// 招不了时的原因（水墨版写在闲谈栏下面）
	std::string blockReason;
	if(!GAME->interface()->makingTurn)
	{
		recruit->block(true);
	}
	else if(!GAME->interface()->cb->getResourceAmount().canAfford(tavernRecruitCost(selected >= 0 ? h[selected] : nullptr))) //not enough gold
	{
		blockReason = LIBRARY->generaltexth->translate("core.tvrninfo.0");
		recruit->addHoverText(EButtonState::NORMAL, blockReason); //Cannot afford a Hero
		recruit->block(true);
	}
	else if(GAME->interface()->cb->howManyHeroes(true) >= GAME->interface()->cb->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_TOTAL_CAP))
	{
		MetaString message;
		message.appendTextID("core.tvrninfo.1");
		message.replaceNumber(GAME->interface()->cb->howManyHeroes(true));

		//Cannot recruit. You already have %d Heroes.
		blockReason = message.toString(&GAME->translator());
		recruit->addHoverText(EButtonState::NORMAL, blockReason);
		recruit->block(true);
	}
	else if(GAME->interface()->cb->howManyHeroes(false) >= GAME->interface()->cb->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP))
	{
		MetaString message;
		message.appendTextID("core.tvrninfo.1");
		message.replaceNumber(GAME->interface()->cb->howManyHeroes(false));

		blockReason = message.toString(&GAME->translator());
		recruit->addHoverText(EButtonState::NORMAL, blockReason);
		recruit->block(true);
	}
	else if(dynamic_cast<const CGTownInstance *>(TavernObj) && dynamic_cast<const CGTownInstance *>(TavernObj)->getVisitingHero())
	{
		blockReason = LIBRARY->generaltexth->translate("core.tvrninfo.2");
		recruit->addHoverText(EButtonState::NORMAL, blockReason); //Cannot recruit. You already have a Hero in this town.
		recruit->block(true);
	}
	else
	{
		if(selected == -1)
			recruit->block(true);
	}
	// 布局 "video": false 时不放酒馆视频（底图自带客栈画）；水墨版画客栈建筑图，也不放
	if(inkTavernLayout().isStruct() || (!tavernLayout["video"].isNull() && !tavernLayout["video"].Bool()))
		;
	else if(GAME->interface()->castleInt)
		videoPlayer = std::make_shared<VideoWidget>(Point(70, 56), GAME->interface()->castleInt->town->getTown()->clientInfo.tavernVideo, false);
	else if(const auto * townObj = dynamic_cast<const CGTownInstance *>(TavernObj))
		videoPlayer = std::make_shared<VideoWidget>(Point(70, 56), townObj->getTown()->clientInfo.tavernVideo, false);
	else
		videoPlayer = std::make_shared<VideoWidget>(Point(70, 56), VideoPath::builtin("TAVERN.BIK"), false);

	if(inkTavernLayout().isStruct())
		buildInk(blockReason);
	addInvite();
}

void CTavernWindow::buildInk(const std::string & blockReason)
{
	OBJECT_CONSTRUCTION;
	ink = true;
	const JsonNode & layout = inkTavernLayout();
	const auto label = [](const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT)
	{
		const Point at = WidgetLayout::point(node, Point());
		return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
			WidgetLayout::color(node["color"], Colors::WHITE), text);
	};

	// 原版的标题、价钱、修士说明、“可招修士”字、闲谈框都换掉
	for(const auto & widget : std::initializer_list<std::shared_ptr<CIntObject>>{title, cost, heroDescription, heroesForHire, rumor})
		widget->disable();

	const auto * town = dynamic_cast<const CGTownInstance *>(tavernObj);
	inkParts.push_back(label(layout["title"], inkTavernText("title")));
	MetaString subtitle = MetaString::createFromRawString(inkTavernText(town ? "subtitle" : "subtitlePlain"));
	if(town)
		subtitle.replaceRawString(GAME->translator().translate(town->getNameTextID()));
	inkParts.push_back(label(layout["subtitle"], subtitle.toString(&GAME->translator())));
	if(layout["close"].isStruct())
	{
		inkClose = std::make_shared<CButton>(Point(0, 0), AnimationPath::fromJson(layout["close"]["image"]), CButton::tooltip(LIBRARY->generaltexth->translate("core.tvrninfo.7")),
			std::bind(&CTavernWindow::close, this));
		WidgetLayout::applyButton(inkClose, layout["close"]);
	}

	// 客栈画：宗门里取已建的客栈（含升级）的建筑图
	const JsonNode & picture = layout["picture"];
	if(auto frame = InkHud::Sprite::read(picture["frame"]).create())
		inkParts.push_back(frame);
	if(town)
	{
		std::shared_ptr<IImage> image;
		for(const auto & structure : town->getTown()->clientInfo.structures)
		{
			if(!structure->building || structure->defName.empty() || !town->hasBuilt(structure->building->bid))
				continue;
			if(structure->building->bid == BuildingID::TAVERN || structure->building->getBase() == BuildingID::TAVERN)
				image = ENGINE->renderHandler().loadImage(structure->defName, 0, 0, EImageBlitMode::COLORKEY);
		}
		if(image)
			inkParts.push_back(std::make_shared<CInkFitImage>(image, WidgetLayout::rect(picture, Rect(0, 0, 200, 100)), true));
	}

	// 闲谈
	if(auto seal = InkHud::Sprite::read(layout["rumorSeal"]).create())
		inkParts.push_back(seal);
	inkParts.push_back(label(layout["rumorTitle"], inkTavernText("rumor")));
	const JsonNode & rumorLayout = layout["rumor"];
	inkParts.push_back(std::make_shared<CTextBox>(GAME->interface()->cb->getTavernRumor(tavernObj, &GAME->translator()), WidgetLayout::rect(rumorLayout, Rect(0, 0, 240, 100)), 0,
		WidgetLayout::font(rumorLayout["font"], FONT_SMALL), ETextAlignment::TOPLEFT, WidgetLayout::color(rumorLayout["color"], Colors::WHITE)));
	if(!blockReason.empty())
		inkParts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(layout["note"], Rect(0, 0, 240, 30)), WidgetLayout::font(layout["note"]["font"], FONT_TINY),
			ETextAlignment::TOPLEFT, WidgetLayout::color(layout["note"]["color"], Colors::WHITE), blockReason));

	// 两张修士卡
	const JsonNode & cards = layout["cards"];
	const Point cardSize(static_cast<int>(cards["w"].Integer()), static_cast<int>(cards["h"].Integer()));
	for(int i = 0; i < 2; ++i)
	{
		const Point origin(static_cast<int>(cards["x"].Vector()[i].Integer()), static_cast<int>(cards["y"].Integer()));
		inkCardOff[i] = std::make_shared<CPicture>(ImagePath::fromJson(cards["off"]), origin);
		inkCardOn[i] = std::make_shared<CPicture>(ImagePath::fromJson(cards["on"]), origin);
		inkCardOn[i]->disable();
		auto portrait = i == 0 ? h1 : h2;
		portrait->setInkArea(Rect(pos.topLeft() + origin, cardSize));
		// 卡要画在头像点击区下面：点击区本身不画东西，挪到最后
		moveChildForeground(portrait.get());
		buildInkCard(i, portrait->h);
	}

	WidgetLayout::applyButton(thiefGuild, layout["thievesGuild"]);
	WidgetLayout::applyButton(cancel, layout["cancel"]);
	WidgetLayout::applyButton(recruit, layout["recruit"]);
	const JsonNode & bar = layout["statusbar"];
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), WidgetLayout::rect(bar, Rect(0, 0, 300, 16)), bar["x"].Integer(), bar["y"].Integer()));
	statusbar->setTextColor(WidgetLayout::color(bar["color"], Colors::WHITE));
	updateInkSelection();
}

void CTavernWindow::buildInkCard(int index, const CGHeroInstance * hero)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & cards = inkTavernLayout()["cards"];
	const Point origin(static_cast<int>(cards["x"].Vector()[index].Integer()), static_cast<int>(cards["y"].Integer()));
	const auto at = [&origin](const JsonNode & node){ return origin + WidgetLayout::point(node, Point()); };
	const auto label = [&at](const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, EFonts fallback = FONT_SMALL)
	{
		const Point p = at(node);
		return std::make_shared<CLabel>(p.x, p.y, WidgetLayout::font(node["font"], fallback), WidgetLayout::alignment(node["alignment"], alignment),
			WidgetLayout::color(node["color"], Colors::WHITE), text);
	};
	if(!hero)
	{
		inkParts.push_back(label(cards["empty"], inkTavernText("empty"), ETextAlignment::CENTER));
		return;
	}

	// 头像、名字、流派印 + 职业与等级
	const JsonNode & portrait = cards["portrait"];
	auto face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("portraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY);
	inkParts.push_back(std::make_shared<CCoverImage>(face, Rect(at(portrait), Point(static_cast<int>(portrait["w"].Integer()), static_cast<int>(portrait["h"].Integer())))));
	inkParts.push_back(label(cards["name"], GAME->translator().translate(hero->getNameTextID())));
	const std::string className = GAME->translator().translate(hero->getClassNameTextID());
	const JsonNode & seal = cards["seal"];
	if(auto sealImage = InkHud::Sprite::read(seal).create(origin))
	{
		inkParts.push_back(sealImage);
		const size_t first = className.empty() ? 0 : std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(className[0]));
		const Point center = at(seal) + Point(static_cast<int>(seal["w"].Integer()) / 2, static_cast<int>(seal["h"].Integer()) / 2);
		inkParts.push_back(std::make_shared<CLabel>(center.x, center.y, WidgetLayout::font(seal["font"], FONT_SMALL), ETextAlignment::CENTER,
			WidgetLayout::color(seal["color"], Colors::WHITE), className.substr(0, first)));
	}
	// 按修为成长的修士写境界（“剑修　·　炼气”，英雄技能体系 P5），否则写等级
	const bool cultivates = CultivationUI::heroCultivates(hero);
	MetaString classLine = MetaString::createFromRawString(inkTavernText(cultivates ? "realm" : "level"));
	classLine.replaceRawString(className);
	if(cultivates)
		classLine.replaceRawString(CultivationUI::heroLevelText(hero));
	else
		classLine.replaceNumber(hero->level);
	inkParts.push_back(label(cards["class"], classLine.toString(&GAME->translator()), ETextAlignment::TOPLEFT, FONT_TINY));

	// 专精
	const JsonNode & specialty = cards["specialty"];
	const JsonNode & icon = specialty["icon"];
	auto specialtyImage = ENGINE->renderHandler().loadImage(AnimationPath::builtin("UN44"), hero->getHeroType()->imageIndex, 0, EImageBlitMode::COLORKEY);
	inkParts.push_back(std::make_shared<CCoverImage>(specialtyImage, Rect(at(icon), Point(static_cast<int>(icon["w"].Integer()), static_cast<int>(icon["h"].Integer())))));
	inkParts.push_back(label(specialty["name"], hero->getHeroType()->getSpecialtyNameTranslated()));
	const JsonNode & desc = specialty["desc"];
	inkParts.push_back(std::make_shared<CMultiLineLabel>(Rect(at(desc), Point(static_cast<int>(desc["w"].Integer()), static_cast<int>(desc["h"].Integer()))),
		WidgetLayout::font(desc["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(desc["color"], Colors::WHITE), hero->getHeroType()->getSpecialtyTooltipTranslated()));

	// 四维
	const JsonNode & primary = cards["primary"];
	const int step = static_cast<int>(primary["step"].Integer());
	const int iconSize = static_cast<int>(primary["icon"].Integer());
	for(int skill = 0; skill < 4; ++skill)
	{
		const Point p = at(primary) + Point(skill * step, 0);
		auto image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PSKIL32"), skill, 0, EImageBlitMode::COLORKEY);
		inkParts.push_back(std::make_shared<CCoverImage>(image, Rect(p, Point(iconSize, iconSize))));
		inkParts.push_back(std::make_shared<CLabel>(p.x + static_cast<int>(primary["dx"].Integer()), p.y + iconSize / 2, WidgetLayout::font(primary["font"], FONT_MEDIUM),
			ETextAlignment::CENTERLEFT, WidgetLayout::color(primary["color"], Colors::WHITE), std::to_string(hero->getPrimSkillLevel(PrimarySkill(skill)))));
	}

	// 初始功法
	inkParts.push_back(label(cards["skillsLabel"], inkTavernText("skills"), ETextAlignment::TOPLEFT, FONT_TINY));
	const JsonNode & skills = cards["skills"];
	const int skillSize = static_cast<int>(skills["size"].Integer());
	int column = 0;
	for(const auto & [skill, level] : hero->secSkills)
	{
		if(!skill.hasValue() || level < 1)
			continue;
		const Point p = at(skills) + Point(column++ * static_cast<int>(skills["step"].Integer()), 0);
		auto image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SECSK32"), skill.toSkill()->getIconIndex(level - 1), 0, EImageBlitMode::COLORKEY);
		inkParts.push_back(std::make_shared<CCoverImage>(image, Rect(p, Point(skillSize, skillSize))));
	}

	// 随行兵马
	inkParts.push_back(label(cards["armyLabel"], inkTavernText("army"), ETextAlignment::TOPLEFT, FONT_TINY));
	const JsonNode & army = cards["army"];
	const int slotSize = static_cast<int>(army["size"].Integer());
	const int inset = static_cast<int>(army["inset"].Integer());
	const auto & frames = army["frames"].Vector();
	column = 0;
	for(const auto & [slot, stack] : hero->Slots())
	{
		if(!stack || !stack->getCreature() || column >= 4)
			continue;
		const Point p = at(army) + Point(column++ * static_cast<int>(army["step"].Integer()), 0);
		const int tier = InkHud::stackTier(stack.get());
		if(tier < static_cast<int>(frames.size()) && frames[tier].isString())
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), p));
		auto creatureFace = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), stack->getCreature()->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		inkParts.push_back(std::make_shared<CCoverImage>(creatureFace, Rect(p + Point(inset, inset), Point(slotSize - inset * 2, slotSize - inset * 2))));
		const JsonNode & count = army["count"];
		inkParts.push_back(std::make_shared<CLabel>(p.x + slotSize - 3, p.y + slotSize - 2, WidgetLayout::font(count["font"], FONT_TINY), ETextAlignment::BOTTOMRIGHT,
			WidgetLayout::color(count["color"], Colors::WHITE), std::to_string(stack->getCount())));
	}

	// 身价、右键提示
	const JsonNode & costLayout = cards["cost"];
	const int costIcon = static_cast<int>(costLayout["icon"].Integer());
	auto gold = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), EGameResID::GOLD, 0, EImageBlitMode::COLORKEY);
	inkParts.push_back(std::make_shared<CCoverImage>(gold, Rect(at(costLayout), Point(costIcon, costIcon))));
	const Point costText = at(costLayout) + Point(costIcon + 4, costIcon / 2);
	inkParts.push_back(std::make_shared<CLabel>(costText.x, costText.y, WidgetLayout::font(costLayout["font"], FONT_SMALL), ETextAlignment::CENTERLEFT,
		WidgetLayout::color(costLayout["color"], Colors::WHITE), TextOperations::formatMetric(tavernRecruitCost(hero)[EGameResID::GOLD], 7)));
	inkParts.push_back(label(cards["hint"], inkTavernText("hint"), ETextAlignment::TOPLEFT, FONT_TINY));
}

void CTavernWindow::updateInkSelection()
{
	if(!ink)
		return;
	for(int i = 0; i < 2; ++i)
	{
		inkCardOn[i]->setEnabled(selected == i);
		inkCardOff[i]->setEnabled(selected != i);
	}
	// 招揽键写上选中修士的名字和身价
	const JsonNode & text = inkTavernLayout()["recruitText"];
	std::string line = inkTavernText("recruitPlain");
	if(selected >= 0)
	{
		MetaString message = MetaString::createFromRawString(inkTavernText("recruit"));
		message.replaceRawString(GAME->translator().translate((selected ? h2 : h1)->h->getNameTextID()));
		message.replaceRawString(TextOperations::formatMetric(tavernRecruitCost((selected ? h2 : h1)->h)[EGameResID::GOLD], 7));
		line = message.toString(&GAME->translator());
	}
	recruit->setTextOverlay(line, WidgetLayout::font(text["font"], FONT_MEDIUM), WidgetLayout::color(text["color"], Colors::WHITE));
}

std::function<std::shared_ptr<IImage>(size_t)> CObjectListWindow::makeLazyHeroPortraitLoader(std::vector<int32_t> iconIndices)
{
	return [iconIndices = std::move(iconIndices)](size_t index) -> std::shared_ptr<IImage>
	{
		if(index >= iconIndices.size())
			return nullptr;

		const int32_t iconIndex = iconIndices[index];
		if(iconIndex < 0)
			return nullptr;

		auto image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsSmall"), iconIndex, 0, EImageBlitMode::OPAQUE);
		image->scaleTo(Point(35, 23), EScalingAlgorithm::NEAREST);
		return image;
	};
}

void CTavernWindow::chooseHeroToInvite(CGHeroInstance* selectedHero, const std::map<HeroTypeID, CGHeroInstance*> & inviteableHeroes, const std::function<void(CGHeroInstance*)> & onChoose)
{
	auto comp = [](const HeroTypeID& a, const HeroTypeID& b)
	{
		auto heroA = a.toHeroType();
		auto heroB = b.toHeroType();
		if(heroA->heroClass->faction != heroB->heroClass->faction)
			return heroA->heroClass->faction < heroB->heroClass->faction;
		if(heroA->heroClass->getId() != heroB->heroClass->getId())
			return heroA->heroClass->getId() < heroB->heroClass->getId();
		return heroA->getNameTranslated() < heroB->getNameTranslated();
	};
	std::map<HeroTypeID, CGHeroInstance*, decltype(comp)> orderedHeroes(comp);
	orderedHeroes.insert(inviteableHeroes.begin(), inviteableHeroes.end());

	std::vector<std::string> texts;
	std::vector<CGHeroInstance*> heroes;
	std::vector<int32_t> heroIconIndices;
	for (const auto & h : orderedHeroes)
	{
		heroes.push_back(h.second);

		auto heroFromMapPool = GAME->server().client->gameState().getMap().tryGetFromHeroPool(h.first);
		auto hero = heroFromMapPool ? heroFromMapPool : h.second;

		texts.push_back(GAME->translator().translate(hero->getNameTextID()));
		heroIconIndices.push_back(hero->getIconIndex());
	}

	int selectedIndex = 0;
	if(selectedHero)
	{
		auto it = std::find(heroes.begin(), heroes.end(), selectedHero);
		selectedIndex = std::distance(heroes.begin(), it);
	}

	// Load portraits lazily: only visible list items are created, so avoid decoding all of them upfront.
	auto imageLoader = CObjectListWindow::makeLazyHeroPortraitLoader(std::move(heroIconIndices));

	auto window = std::make_shared<CObjectListWindow>(texts, nullptr, LIBRARY->generaltexth->translate("vcmi.lobby.battleOnlyModeHeroSelect"), LIBRARY->generaltexth->translate("vcmi.lobby.battleOnlyModeHeroSelect"), [onChoose, heroes](int index){
		onChoose(heroes.at(index));
	}, selectedIndex, imageLoader, true, false);
	window->onPopup = [heroes](int index) {
		ENGINE->windows().createAndPushWindow<CRClickPopupInt>(std::make_shared<CHeroWindow>(heroes.at(index)));
	};
	ENGINE->windows().pushWindow(window);
}

void CTavernWindow::addInvite()
{
	OBJECT_CONSTRUCTION;

	if(!GAME->interface()->cb->getSettings().getBoolean(EGameSettings::HEROES_TAVERN_INVITE))
		return;

	const auto & heroesPool = GAME->server().client->gameState().heroesPool;
	for(auto & elem : heroesPool->unusedHeroesFromPool())
	{
		bool heroAvailable = heroesPool->isHeroAvailableFor(elem.first, tavernObj->getOwner());
		if(heroAvailable)
			inviteableHeroes[elem.first] = elem.second;
	}

	if(!inviteableHeroes.empty())
	{
		bool isRandomHero = !heroToInvite;
		int imageIndex = isRandomHero ? 156 : heroToInvite->getIconIndex(); // 156 => special id for random
		if(isRandomHero)
			heroToInvite = (*RandomGeneratorUtil::nextItem(inviteableHeroes, CRandomGenerator::getDefault())).second;

		inviteHero = std::make_shared<CLabel>(170, 444, EFonts::FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, LIBRARY->generaltexth->translate("vcmi.tavernWindow.inviteHero"));
		inviteHeroImage = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsSmall"), imageIndex, 0, 245, 428);
		inviteHeroImageArea = std::make_shared<LRClickableArea>(Rect(245, 428, 48, 32), [this, isRandomHero](){
			chooseHeroToInvite(isRandomHero ? nullptr : heroToInvite, inviteableHeroes, [this](CGHeroInstance* h){
				heroToInvite = h; addInvite();
			});
		}, [this, isRandomHero](){
			if(isRandomHero)
				CRClickPopup::createAndPush(LIBRARY->generaltexth->translate("core.genrltxt.522"));
			else
				ENGINE->windows().createAndPushWindow<CRClickPopupInt>(std::make_shared<CHeroWindow>(heroToInvite));
		});
	}
}

void CTavernWindow::recruitb()
{
	const CGHeroInstance *toBuy = (selected ? h2 : h1)->h;
	const CGObjectInstance *obj = tavernObj;

	GAME->interface()->cb->recruitHero(obj, toBuy, heroToInvite ? heroToInvite->getHeroTypeID() : HeroTypeID::NONE);
	close();
}

void CTavernWindow::thievesguildb()
{
	ENGINE->windows().createAndPushWindow<CThievesGuildWindow>(tavernObj);
}

void CTavernWindow::close()
{
	if (onWindowClosed)
		onWindowClosed();

	CStatusbarWindow::close();
}

void CTavernWindow::show(Canvas & to)
{
	CWindowObject::show(to);

	if(selected >= 0)
	{
		auto sel = selected ? h2 : h1;

		if(selected != oldSelected)
		{
			// Selected hero just changed. Update RECRUIT button hover text if recruitment is allowed.
			oldSelected = selected;

			heroDescription->setText(sel->description);
			// 水墨版换选中卡：当场整窗重画擦掉旧金框。show() 里请求的 totalRedraw 会在本帧末被清掉，不能靠 redraw()
			if(ink)
			{
				updateInkSelection();
				showAll(to);
			}

			if (!recruit->isBlocked())
			{
				MetaString hoverText = MetaString::createFromTextID("core.tvrninfo.3"); // Recruit %s the %s
				hoverText.replaceTextID(sel->h->getNameTextID());
				hoverText.replaceTextID(sel->h->getClassNameTextID());
				recruit->addHoverText(EButtonState::NORMAL, hoverText.toString(&GAME->translator()));
			}

		}

		if(!ink)
			to.drawBorder(Rect::createAround(sel->pos, 2), townColor("tavern", Colors::BRIGHT_YELLOW), 2);
	}
}

void CTavernWindow::HeroPortrait::setInkArea(const Rect & area)
{
	pos = area;
	if(portrait)
		portrait->disable();
}

void CTavernWindow::HeroPortrait::clickPressed(const Point & cursorPosition)
{
	if(h)
		*_sel = _id;
}

void CTavernWindow::HeroPortrait::clickDouble(const Point & cursorPosition)
{
	clickPressed(cursorPosition);

	if(onChoose)
		onChoose();
}

void CTavernWindow::HeroPortrait::showPopupWindow(const Point & cursorPosition)
{
	// h3 behavior - right-click also selects hero
	clickPressed(cursorPosition);

	if(h)
		ENGINE->windows().createAndPushWindow<CRClickPopupInt>(std::make_shared<CHeroWindow>(h));
}

CTavernWindow::HeroPortrait::HeroPortrait(int & sel, int id, int x, int y, const CGHeroInstance * H, std::function<void()> OnChoose)
	: CIntObject(LCLICK | DOUBLECLICK | SHOW_POPUP | HOVER),
	h(H), _sel(&sel), _id(id), onChoose(OnChoose)
{
	OBJECT_CONSTRUCTION;
	h = H;
	pos.x += x;
	pos.y += y;
	pos.w = 58;
	pos.h = 64;

	if(H)
	{
		MetaString hoverNameText = MetaString::createFromTextID("core.tvrninfo.4");
		hoverNameText.replaceTextID(H->getNameTextID());
		hoverName = hoverNameText.toString(&GAME->translator());

		int artifs = (int)h->artifactsWorn.size() + (int)h->artifactsInBackpack.size();
		for(int i=13; i<=17; i++) //war machines and spellbook don't count
			if(vstd::contains(h->artifactsWorn, ArtifactPosition(i)))
				artifs--;

		// 修士写境界：“沈砚秋是一位炼气剑修”（英雄技能体系 P5）
		const bool cultivates = CultivationUI::heroCultivates(h);
		MetaString descriptionText = MetaString::createFromTextID(cultivates ? "vcmi.inkTavern.description" : "core.genrltxt.215");
		descriptionText.replaceTextID(h->getNameTextID());
		if(cultivates)
			descriptionText.replaceRawString(CultivationUI::heroLevelText(h));
		else
			descriptionText.replaceNumber(h->level);
		descriptionText.replaceTextID(h->getClassNameTextID());
		descriptionText.replaceNumber(artifs);
		description = descriptionText.toString(&GAME->translator());

		portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("portraitsLarge"), h->getIconIndex());
	}
}

void CTavernWindow::HeroPortrait::hover(bool on)
{
	//Hoverable::hover(on);
	if(on)
		ENGINE->statusbar()->write(hoverName);
	else
		ENGINE->statusbar()->clear();
}

CShipyardWindow::CShipyardWindow(const TResources & cost, int state, BoatId boatType, const std::function<void()> & onBuy)
	: CWindowObject(WidgetLayout::windowOptions(townLayout("shipyard"), PLAYER_COLORED), ImagePath::builtin("TPSHIP"))
{
	OBJECT_CONSTRUCTION;
	// 布局 townWindows.json 的 "shipyard"：字色（colors 换白字、titleColor 标题、statusColor 状态栏）、按钮图（buy、cancel）
	const JsonNode & layout = townLayout("shipyard");

	bgWater = std::make_shared<CPicture>(ImagePath::builtin("TPSHIPBK"), 100, 69);

	auto handler = LIBRARY->objtypeh->getHandlerFor(Obj::BOAT, boatType);

	auto boatConstructor = std::dynamic_pointer_cast<const BoatInstanceConstructor>(handler);

	assert(boatConstructor);

	if (boatConstructor)
	{
		AnimationPath boatFilename = boatConstructor->getBoatAnimationName();

		Point waterCenter = Point(bgWater->pos.x+bgWater->pos.w/2, bgWater->pos.y+bgWater->pos.h/2);
		bgShip = std::make_shared<CShowableAnim>(120, 96, boatFilename, CShowableAnim::MAP_OBJECT_MODE, 100, 7);
		bgShip->center(waterCenter);
		bgWater->needRefresh = true;
	}

	// Create resource icons and costs.
	std::string goldValue = std::to_string(cost[EGameResID::GOLD]);
	std::string woodValue = std::to_string(cost[EGameResID::WOOD]);

	goldCost = std::make_shared<CLabel>(118, 294, FONT_SMALL, ETextAlignment::CENTER, townColor("shipyard", Colors::WHITE), goldValue);
	woodCost = std::make_shared<CLabel>(212, 294, FONT_SMALL, ETextAlignment::CENTER, townColor("shipyard", Colors::WHITE), woodValue);

	goldPic = std::make_shared<CAnimImage>(AnimationPath::builtin("RESOURCE"), GameResID(EGameResID::GOLD).getNum(), 0, 100, 244);
	woodPic = std::make_shared<CAnimImage>(AnimationPath::builtin("RESOURCE"), GameResID(EGameResID::WOOD).getNum(), 0, 196, 244);

	quit = std::make_shared<CButton>(Point(224, 312), AnimationPath::builtin("ICANCEL"), CButton::tooltip(LIBRARY->generaltexth->allTexts[599]), std::bind(&CShipyardWindow::close, this), EShortcut::GLOBAL_CANCEL);
	build = std::make_shared<CButton>(Point(42, 312), AnimationPath::builtin("IBUY30"), CButton::tooltip(LIBRARY->generaltexth->allTexts[598]), std::bind(&CShipyardWindow::close, this), EShortcut::GLOBAL_ACCEPT);
	build->addCallback(onBuy);
	WidgetLayout::applyButton(build, layout["buy"]);
	WidgetLayout::applyButton(quit, layout["cancel"]);

	for(auto & i : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		if(cost[i] > GAME->interface()->cb->getResourceAmount(i))
		{
			build->block(true);
			break;
		}
	}

	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));

	statusbar->setTextColor(WidgetLayout::color(layout["statusColor"], Colors::WHITE));
	title = std::make_shared<CLabel>(164, 27,  FONT_BIG, ETextAlignment::CENTER, WidgetLayout::color(layout["titleColor"], Colors::YELLOW), LIBRARY->generaltexth->translate("core.jktext.13"));
	costLabel = std::make_shared<CLabel>(164, 220, FONT_MEDIUM, ETextAlignment::CENTER, townColor("shipyard", Colors::WHITE), LIBRARY->generaltexth->translate("core.jktext.14"));
}

void CTransformerWindow::CItem::move()
{
	if(left)
		moveBy(Point(289, 0));
	else
		moveBy(Point(-289, 0));
	left = !left;
}

void CTransformerWindow::CItem::clickPressed(const Point & cursorPosition)
{
	move();
	owner->redraw();
}

void CTransformerWindow::CItem::update()
{
	icon->setFrame(owner->army->getCreature(SlotID(id))->getId() + 2);
}

CTransformerWindow::CItem::CItem(CTransformerWindow * parent_, int size_, int id_)
	: CIntObject(LCLICK),
	id(id_),
	size(size_),
	owner(parent_)
{
	OBJECT_CONSTRUCTION;
	left = true;
	pos.w = 58;
	pos.h = 64;

	pos.x += 45  + (id%3)*83 + id/6*83;
	pos.y += 109 + (id/3)*98;
	icon = std::make_shared<CAnimImage>(AnimationPath::builtin("TWCRPORT"), owner->army->getCreature(SlotID(id))->getId() + 2);
	count = std::make_shared<CLabel>(28, 76,FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, std::to_string(size));
}

void CTransformerWindow::makeDeal()
{
	for(auto & elem : items)
	{
		if(!elem->left)
		{
			GAME->interface()->cb->trade(market->getObjInstanceID(), EMarketMode::CREATURE_UNDEAD, SlotID(elem->id), {}, {}, hero);
			const auto & sound = army->getCreature(SlotID(elem->id))->sounds.killed;
			if(!sound.empty())
				ENGINE->sound().playSound(sound);
		}
	}
}

void CTransformerWindow::addAll()
{
	for(auto & elem : items)
	{
		if(elem->left)
			elem->move();
	}
	redraw();
}

void CTransformerWindow::updateGarrisons()
{
	for(auto & item : items)
		item->update();
}

bool CTransformerWindow::holdsGarrison(const CArmedInstance * army)
{
	return army == hero;
}

CTransformerWindow::CTransformerWindow(const IMarket * _market, const CGHeroInstance * _hero, const std::function<void()> & onWindowClosed)
	: CWindowObject(PLAYER_COLORED, ImagePath::builtin("SKTRNBK")),
	hero(_hero),
	onWindowClosed(onWindowClosed),
	market(_market)
{
	OBJECT_CONSTRUCTION;
	if(hero)
		army = hero;
	else
		army = dynamic_cast<const CArmedInstance *>(market); //for town only

	if(army)
	{
		for(int i = 0; i < GameConstants::ARMY_SIZE; i++)
		{
			if(army->getCreature(SlotID(i)))
				items.push_back(std::make_shared<CItem>(this, army->getStackCount(SlotID(i)), i));
		}
	}

	all = std::make_shared<CButton>(Point(146, 416), AnimationPath::builtin("ALTARMY.DEF"), LIBRARY->generaltexth->zelp[590], [&](){ addAll(); }, EShortcut::RECRUITMENT_UPGRADE_ALL);
	convert = std::make_shared<CButton>(Point(269, 416), AnimationPath::builtin("ALTSACR.DEF"), LIBRARY->generaltexth->zelp[591], [&](){ makeDeal(); }, EShortcut::GLOBAL_ACCEPT);
	cancel = std::make_shared<CButton>(Point(392, 416), AnimationPath::builtin("ICANCEL.DEF"), LIBRARY->generaltexth->zelp[592], [&](){ close(); },EShortcut::GLOBAL_CANCEL);
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));

	titleLeft = std::make_shared<CLabel>(153, 29,FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->allTexts[485]);//holding area
	titleRight = std::make_shared<CLabel>(153+295, 29, FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->allTexts[486]);//transformer
	helpLeft = std::make_shared<CTextBox>(LIBRARY->generaltexth->allTexts[487], Rect(26,  56, 255, 40), 0, FONT_MEDIUM, ETextAlignment::CENTER, Colors::YELLOW);//move creatures to create skeletons
	helpRight = std::make_shared<CTextBox>(LIBRARY->generaltexth->allTexts[488], Rect(320, 56, 255, 40), 0, FONT_MEDIUM, ETextAlignment::CENTER, Colors::YELLOW);//creatures here will become skeletons
}

void CTransformerWindow::close()
{
	if (onWindowClosed)
		onWindowClosed();

	CStatusbarWindow::close();
}

CUniversityWindow::CItem::CItem(CUniversityWindow * _parent, int _ID, int X, int Y)
	: CIntObject(LCLICK | SHOW_POPUP | HOVER),
	ID(_ID),
	owner(_parent)
{
	OBJECT_CONSTRUCTION;
	pos.x += X;
	pos.y += Y;

	skill = std::make_shared<CSecSkillPlace>(Point(), CSecSkillPlace::ImageSize::MEDIUM, _ID, 1);
	skill->setClickPressedCallback([this](const CComponentHolder&, const Point& cursorPosition)
		{
			bool skillKnown = owner->hero->getSecSkillLevel(ID);
			bool canLearn = owner->hero->canLearnSkill(ID);

			if(!skillKnown && canLearn)
			{
				int goldAmount = GAME->interface()->cb->getResourceAmount(EGameResID::GOLD);
				int goldNeeded = GAME->interface()->cb->getSettings().getInteger(EGameSettings::MARKETS_UNIVERSITY_GOLD_COST);
				ENGINE->windows().createAndPushWindow<CUnivConfirmWindow>(owner, ID, goldAmount >= goldNeeded);
			}
		});
	update();
}

void CUniversityWindow::CItem::update()
{
	bool skillKnown = owner->hero->getSecSkillLevel(ID);
	bool canLearn =	owner->hero->canLearnSkill(ID);

	ImagePath image;

	if (skillKnown)
		image = ImagePath::builtin("UNIVGOLD");
	else if (canLearn)
		image = ImagePath::builtin("UNIVGREN");
	else
		image = ImagePath::builtin("UNIVRED");

	OBJECT_CONSTRUCTION;
	topBar = std::make_shared<CPicture>(image, Point(-28, -22));
	bottomBar = std::make_shared<CPicture>(image, Point(-28, 48));

	// needs to be on top of background bars
	name = std::make_shared<CLabel>(22, -13, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, ID.toEntity(LIBRARY)->getNameTranslated());
	level = std::make_shared<CLabel>(22, 57, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, LIBRARY->generaltexth->translate("core.skilllev.0"));
}

/// 问道台（学府）水墨版布局：gameWindows.json 的 "university"."ink"（没有这节时按原版）
static const JsonNode & universityInkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["university"]["ink"];
}

CUniversityWindow::CUniversityWindow(const CGHeroInstance * _hero, BuildingID building, const IMarket * _market, const std::function<void()> & onWindowClosed)
	: CWindowObject(universityInkLayout().isStruct() ? WidgetLayout::windowOptions(universityInkLayout()["window"], PLAYER_COLORED) : PLAYER_COLORED_BORDERED_STATUSBAR,
		universityInkLayout().isStruct() ? ImagePath::fromJson(universityInkLayout()["background"]) : getUniversityBackground(_market->availableItemsIds(EMarketMode::RESOURCE_SKILL).size())),
	hero(_hero),
	onWindowClosed(onWindowClosed),
	market(_market)
{
	OBJECT_CONSTRUCTION;
	if(universityInkLayout().isStruct())
	{
		ink = true;
		inkBuilding = building;
		buildInk();
		return;
	}


	std::string titleStr = LIBRARY->generaltexth->allTexts[602];
	std::string speechStr = LIBRARY->generaltexth->allTexts[603];
	int mapObjectTitleOffsetX = 0;

	if(auto town = dynamic_cast<const CGTownInstance *>(_market))
	{
		auto faction = town->getTown()->faction->getId();
		titlePic = std::make_shared<CAnimImage>(faction.toFaction()->town->clientInfo.buildingsIcons, building.getNum());
	}
	else if(auto uni = dynamic_cast<const CGUniversity *>(_market); uni->appearance)
	{
		titlePic = std::make_shared<CAnimImage>(uni->appearance->animationFile, 0, 0, 0, 0, CShowableAnim::MAP_OBJECT_MODE);
		const int mapObjectWidthPx = static_cast<int>(uni->appearance->getWidth()) * 32; // map object tile width in pixels
		const int renderedWidthPx = titlePic->getPosition().w;
		mapObjectTitleOffsetX = std::max(0, (renderedWidthPx - mapObjectWidthPx) / 2);
		titleStr = uni->getObjectName().toString(&GAME->translator());
		speechStr = uni->getSpeechTranslated();
	}
	else
	{
		titlePic = std::make_shared<CPicture>(ImagePath::builtin("UNIVBLDG"));
	}

	const int centerX = pos.w / 2;
	titlePic->center(Point(centerX + pos.x + mapObjectTitleOffsetX, 76 + pos.y));

	const int speechFrameWidth = 414;
	const int speechFrameHeight = 74;
	const int speechFrameX = (pos.w - speechFrameWidth) / 2;
	const int speechFrameY = 127;
	const int clerkTextInsetX = 2; // keep extra 1px horizontal clearance from frame
	const int clerkTextInsetY = 1;
	clerkSpeech = std::make_shared<CTextBox>(speechStr, Rect(speechFrameX + clerkTextInsetX, speechFrameY + clerkTextInsetY, speechFrameWidth - 2 * clerkTextInsetX, speechFrameHeight - 2 * clerkTextInsetY), 0, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE);
	title = std::make_shared<CLabel>(centerX, 26, FONT_MEDIUM, ETextAlignment::CENTER, Colors::YELLOW, titleStr);

	std::vector<TradeItemBuy> goods = market->availableItemsIds(EMarketMode::RESOURCE_SKILL);

	for(int i=0; i<goods.size(); i++)//prepare clickable items
		items.push_back(std::make_shared<CItem>(this, goods[i].as<SecondarySkill>().getNum(), getUniversityItemPosX(i, goods.size(), pos.w), 234));

	cancel = std::make_shared<CButton>(Point(centerX - 32, 313), AnimationPath::builtin("IOKAY.DEF"), LIBRARY->generaltexth->zelp[632], [&](){ close(); }, EShortcut::GLOBAL_ACCEPT);
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));
}

void CUniversityWindow::close()
{
	if (onWindowClosed)
		onWindowClosed();

	CStatusbarWindow::close();
}

const CGHeroInstance * CUniversityWindow::getHero() const
{
	return hero;
}

void CUniversityWindow::updateSecondarySkills()
{
	if(ink)
	{
		buildInk();
		return;
	}
	for (auto const & item : items)
		item->update();
}

/// 功法说明去掉首行“{名字}”
static std::string inkSkillDescription(SecondarySkill skill, int level)
{
	std::string description = LIBRARY->skillh->getById(skill)->getDescriptionTranslated(level);
	if(boost::starts_with(description, "{"))
	{
		const size_t end = description.find('}');
		if(end != std::string::npos)
			description.erase(0, end + 1);
	}
	boost::trim(description);
	return description;
}

static std::string inkUniversityText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkUniversity." + key);
}

/// 水墨问道台（概念图 25，2026-12-14）。左栏：本处画面、修士圆脸与名字流派等级、已悟功法几门与图标、灵石；
/// 右边：可传的几门功法卡（图标、名字、初级、效果首条、价钱；已会的压“已”印、学不了的变灰），点卡选中；
/// 下面选中那门的说明与“学后占几格”，左下“离开”、右下“学习 · 价钱”。学完由 updateSecondarySkills 重建。
void CUniversityWindow::buildInk()
{
	OBJECT_CONSTRUCTION;
	inkParts.clear();
	const JsonNode & layout = universityInkLayout();
	auto num = [](const JsonNode & node, int fallback = 0) { return node.isNull() ? fallback : static_cast<int>(node.Float()); };
	auto label = [this, &num](const JsonNode & node, const std::string & text, const Point & offset = Point(), int maxWidth = 0)
	{
		auto result = std::make_shared<CLabel>(num(node["x"]) + offset.x, num(node["y"]) + offset.y, WidgetLayout::font(node["font"], FONT_SMALL),
			WidgetLayout::alignment(node["alignment"], ETextAlignment::TOPLEFT), WidgetLayout::color(node["color"], Colors::WHITE), text, maxWidth);
		inkParts.push_back(result);
		return result;
	};
	auto * cb = GAME->interface()->cb.get();
	const int cost = cb->getSettings().getInteger(EGameSettings::MARKETS_UNIVERSITY_GOLD_COST);
	const int gold = cb->getResourceAmount(EGameResID::GOLD);
	const int maxSkills = cb->getSettings().getInteger(EGameSettings::HEROES_SKILL_PER_HERO);
	const int knownCount = static_cast<int>(hero->secSkills.size());
	std::vector<SecondarySkill> goods;
	for(const auto & item : market->availableItemsIds(EMarketMode::RESOURCE_SKILL))
		goods.push_back(item.as<SecondarySkill>());
	auto learnable = [this](SecondarySkill skill) { return !hero->getSecSkillLevel(skill) && hero->canLearnSkill(skill); };
	// 选中：上次选的还能学就留着，否则挑第一门能学的
	if(inkSelected == SecondarySkill::NONE || std::find(goods.begin(), goods.end(), inkSelected) == goods.end() || !learnable(inkSelected))
	{
		inkSelected = goods.empty() ? SecondarySkill::NONE : goods.front();
		for(const auto & skill : goods)
			if(learnable(skill))
			{
				inkSelected = skill;
				break;
			}
	}
	std::weak_ptr<bool> token = inkAlive;

	// 题字：宗门里用建筑名，野外学府用物件名；后跟一句
	std::string titleText = inkUniversityText("title");
	if(auto town = dynamic_cast<const CGTownInstance *>(market))
	{
		if(town->getTown()->buildings.count(inkBuilding))
			titleText = town->getTown()->buildings.at(inkBuilding)->getNameTranslated();
	}
	else if(auto uni = dynamic_cast<const CGUniversity *>(market))
		titleText = uni->getObjectName().toString(&GAME->translator());
	auto title = label(layout["title"], titleText);
	MetaString subtitle = MetaString::createFromRawString(inkUniversityText("subtitle"));
	subtitle.replaceNumber(static_cast<int>(goods.size()));
	subtitle.replaceRawString(TextOperations::formatMetric(cost, 6));
	const JsonNode & subNode = layout["subtitle"];
	label(subNode, subtitle.toString(&GAME->translator()), Point(num(layout["title"]["x"]) + static_cast<int>(title->getWidth()) + num(subNode["gap"]) - num(subNode["x"]), 0));
	const JsonNode & closeNode = layout["close"];
	inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), LIBRARY->generaltexth->zelp[632],
		[this](){ close(); }));

	// 左栏：本处画面（宗门建筑图标 / 野外物件图）居中放进框里
	const Rect pictureArea = WidgetLayout::rect(layout["picture"], Rect());
	std::shared_ptr<CIntObject> picture;
	if(auto town = dynamic_cast<const CGTownInstance *>(market))
		picture = std::make_shared<CAnimImage>(town->getTown()->faction->getId().toFaction()->town->clientInfo.buildingsIcons, inkBuilding.getNum());
	else if(auto uni = dynamic_cast<const CGUniversity *>(market); uni && uni->appearance)
		picture = std::make_shared<CAnimImage>(uni->appearance->animationFile, 0, 0, 0, 0, CShowableAnim::MAP_OBJECT_MODE);
	if(picture)
	{
		picture->center(pos.topLeft() + pictureArea.center());
		inkParts.push_back(picture);
	}

	// 修士：圆脸、名字、流派 · 几级
	const JsonNode & faceNode = layout["face"];
	const int faceSize = num(faceNode["size"], 47);
	const Point faceAt = WidgetLayout::point(faceNode, Point());
	if(auto under = InkHud::Sprite::read(faceNode["under"]).create())
		inkParts.push_back(under);
	if(auto round = InkHud::loadRoundFace(faceNode["faceDir"].String(), hero))
		inkParts.push_back(std::make_shared<CCoverImage>(round, Rect(faceAt, Point(faceSize, faceSize))));
	else
	{
		const int inner = faceSize * 82 / 100;
		inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY),
			Rect(faceAt + Point((faceSize - inner) / 2, (faceSize - inner) / 2), Point(inner, inner)), true));
	}
	label(layout["heroName"], GAME->translator().translate(hero->getNameTextID()));
	const bool cultivates = CultivationUI::heroCultivates(hero);
	MetaString heroLine = MetaString::createFromRawString(inkUniversityText(cultivates ? "realmLine" : "heroLine"));
	heroLine.replaceRawString(hero->getHeroClass()->getNameTranslated());
	heroLine.replaceRawString(cultivates ? CultivationUI::heroLevelText(hero) : WidgetLayout::chineseNumber(hero->level));
	label(layout["heroLine"], heroLine.toString(&GAME->translator()));

	// 已悟功法 n / 上限 与各门小图标（一排几枚，满了换行）
	const JsonNode & known = layout["known"];
	MetaString knownText = MetaString::createFromRawString(inkUniversityText("known"));
	knownText.replaceNumber(knownCount);
	knownText.replaceNumber(maxSkills);
	label(known["label"], knownText.toString(&GAME->translator()));
	const int perRow = num(known["perRow"], 5);
	const int iconStep = num(known["step"], 34);
	int index = 0;
	for(const auto & entry : hero->secSkills)
	{
		const Point at(num(known["x"]) + iconStep * (index % perRow), num(known["y"]) + iconStep * (index / perRow));
		inkParts.push_back(std::make_shared<CSecSkillPlace>(at, CSecSkillPlace::ImageSize::SMALL, entry.first, entry.second));
		index++;
	}
	const int knownRows = std::max(1, (index + perRow - 1) / perRow);

	// 灵石：接在功法图标下面
	const JsonNode & goldNode = layout["gold"];
	const int goldY = num(known["y"]) + iconStep * knownRows + num(goldNode["gap"]);
	label(goldNode["label"], inkUniversityText("gold"), Point(0, goldY));
	inkParts.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), GameResID(GameResID::GOLD).getNum(), 0,
		num(goldNode["icon"]["x"]), goldY + num(goldNode["icon"]["y"])));
	label(goldNode["value"], TextOperations::formatMetric(gold, 8), Point(0, goldY));

	// 择一门领悟
	auto pick = label(layout["pick"], inkUniversityText("pick"));
	const JsonNode & pickNote = layout["pickNote"];
	label(pickNote, inkUniversityText("pickNote"), Point(static_cast<int>(pick->getWidth()) + num(pickNote["gap"]), 0));

	// 功法卡
	const JsonNode & cards = layout["cards"];
	const int count = static_cast<int>(goods.size());
	const int cardW = num(cards["w"]);
	const int cardH = num(cards["h"]);
	const int step = count > 0 ? std::min(num(cards["step"]), (num(cards["span"]) - cardW) / std::max(1, count - 1)) : 0;
	for(int i = 0; i < count; ++i)
	{
		const SecondarySkill skill = goods[i];
		const bool isKnown = hero->getSecSkillLevel(skill) > 0;
		const bool canLearn = learnable(skill);
		const bool on = skill == inkSelected && canLearn;
		const Point at(num(cards["x"]) + step * i, num(cards["y"]));
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(on ? cards["imageOn"] : canLearn ? cards["image"] : cards["imageOff"]), at));
		const JsonNode & icon = cards["icon"];
		auto iconImage = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SECSK82"), skill.toSkill()->getIconIndex(0), 0, EImageBlitMode::COLORKEY);
		if(!canLearn)
			iconImage->setEffectColor(ColorRGBA(60, 56, 50, 255));
		inkParts.push_back(std::make_shared<CCoverImage>(iconImage, Rect(at + Point(num(icon["dx"]), num(icon["dy"])), Point(num(icon["w"]), num(icon["h"])))));
		const JsonNode & name = cards["name"];
		auto nameLabel = label(name, skill.toEntity(LIBRARY)->getNameTranslated(), at + Point(cardW / 2, 0));
		nameLabel->setColor(WidgetLayout::color(on ? name["colorOn"] : canLearn ? name["color"] : name["colorOff"], Colors::WHITE));
		auto levelLabel = label(cards["level"], LIBRARY->generaltexth->translate("core.skilllev.0"), at + Point(cardW / 2, 0));
		if(!canLearn)
			levelLabel->setColor(WidgetLayout::color(cards["dimColor"], Colors::WHITE));
		// 效果：说明的第一条
		std::string effect = inkSkillDescription(skill, 1);
		boost::replace_all(effect, "；", "\n");
		boost::replace_all(effect, "。", "\n");
		effect = effect.substr(0, effect.find('\n'));
		const JsonNode & effectNode = cards["effect"];
		inkParts.push_back(std::make_shared<CMultiLineLabel>(Rect(at + Point(num(effectNode["x"]), num(effectNode["y"])), Point(cardW - 2 * num(effectNode["x"]), num(effectNode["h"]))),
			WidgetLayout::font(effectNode["font"], FONT_TINY), ETextAlignment::TOPCENTER, WidgetLayout::color(canLearn ? effectNode["color"] : cards["dimColor"], Colors::WHITE), effect));
		const JsonNode & bottom = cards["bottom"];
		if(isKnown)
		{
			const JsonNode & seal = cards["seal"];
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(seal["image"]), at.x + num(seal["x"]), at.y + num(seal["y"])));
			MetaString knownBy = MetaString::createFromRawString(inkUniversityText("knownBy"));
			knownBy.replaceRawString(GAME->translator().translate(hero->getNameTextID()));
			label(bottom, knownBy.toString(&GAME->translator()), at + Point(cardW / 2, 0))->setColor(WidgetLayout::color(cards["dimColor"], Colors::WHITE));
		}
		else if(!canLearn)
			label(bottom, inkUniversityText(knownCount >= maxSkills ? "full" : "cannot"), at + Point(cardW / 2, 0))->setColor(WidgetLayout::color(cards["dimColor"], Colors::WHITE));
		else
		{
			// 价钱：灵石图标 + 数，整体居中；灵石不够时数字转朱砂
			const JsonNode & price = cards["price"];
			const std::string value = TextOperations::formatMetric(cost, 6);
			const EFonts font = WidgetLayout::font(price["font"], FONT_SMALL);
			const int textW = static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(value));
			const int iconW = num(price["iconW"], 20);
			const int startX = at.x + (cardW - iconW - 4 - textW) / 2;
			inkParts.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), GameResID(GameResID::GOLD).getNum(), 0, startX, at.y + num(price["iconY"])));
			inkParts.push_back(std::make_shared<CLabel>(startX + iconW + 4, at.y + num(price["y"]), font, ETextAlignment::TOPLEFT,
				WidgetLayout::color(gold >= cost ? price["color"] : price["shortColor"], Colors::WHITE), value));
		}
		inkParts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(cardW, cardH)), [this, token, skill, canLearn]()
		{
			if(auto live = token.lock(); live && *live && canLearn)
			{
				inkSelected = skill;
				buildInk();
			}
		}, [skill]()
		{
			CRClickPopup::createAndPush(LIBRARY->skillh->getById(skill)->getDescriptionTranslated(1), std::make_shared<CComponent>(ComponentType::SEC_SKILL, skill, 1));
		}, skill.toEntity(LIBRARY)->getNameTranslated()));
	}

	// 选中那门的说明
	const bool canLearnSelected = inkSelected != SecondarySkill::NONE && learnable(inkSelected);
	if(inkSelected != SecondarySkill::NONE)
	{
		label(layout["detailTitle"], inkSelected.toEntity(LIBRARY)->getNameTranslated() + "　·　" + LIBRARY->generaltexth->translate("core.skilllev.0"));
		std::string detail = inkSkillDescription(inkSelected, 1);
		boost::replace_all(detail, "\n", " ");
		MetaString after = MetaString::createFromRawString(inkUniversityText(canLearnSelected ? "after" : (hero->getSecSkillLevel(inkSelected) ? "afterKnown" : "afterCannot")));
		after.replaceNumber(knownCount + 1);
		after.replaceNumber(maxSkills);
		detail += "\n" + after.toString(&GAME->translator());
		const JsonNode & detailNode = layout["detail"];
		inkParts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(detailNode, Rect()), WidgetLayout::font(detailNode["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
			WidgetLayout::color(detailNode["color"], Colors::WHITE), detail));
	}

	// 按钮：离开 / 学习 · 价钱（学不了或灵石不够时灰掉）
	const JsonNode & leaveNode = layout["leave"];
	inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(leaveNode, Point()), AnimationPath::fromJson(leaveNode["image"]), LIBRARY->generaltexth->zelp[632],
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	const JsonNode & learnNode = layout["learn"];
	auto learn = std::make_shared<CButton>(WidgetLayout::point(learnNode, Point()), AnimationPath::fromJson(learnNode["image"]), CButton::tooltip(inkUniversityText("learn")),
		[this, token]()
		{
			if(auto live = token.lock(); live && *live && inkSelected != SecondarySkill::NONE)
				makeDeal(inkSelected);
		}, EShortcut::GLOBAL_ACCEPT);
	MetaString learnText = MetaString::createFromRawString(inkUniversityText("learnCost"));
	learnText.replaceRawString(TextOperations::formatMetric(cost, 6));
	learn->setTextOverlay(learnText.toString(&GAME->translator()), WidgetLayout::font(learnNode["font"], FONT_MEDIUM), WidgetLayout::color(learnNode["color"], Colors::WHITE));
	learn->block(!canLearnSelected || gold < cost);
	inkParts.push_back(learn);
	redraw();
}

void CUniversityWindow::makeDeal(SecondarySkill skill)
{
	GAME->interface()->cb->trade(market->getObjInstanceID(), EMarketMode::RESOURCE_SKILL, GameResID(GameResID::GOLD), skill, 1, hero);
}

CUnivConfirmWindow::CUnivConfirmWindow(CUniversityWindow * owner_, SecondarySkill SKILL, bool available)
	: CWindowObject(PLAYER_COLORED_BORDERED_STATUSBAR, CUniversityWindow::getUniversityConfirmBackground(1)),
	owner(owner_)
{
	OBJECT_CONSTRUCTION;

	int goldNeeded = GAME->interface()->cb->getSettings().getInteger(EGameSettings::MARKETS_UNIVERSITY_GOLD_COST);
	MetaString speechText;
	speechText.appendTextID("core.genrltxt.608");
	speechText.replaceTextID("core.skilllev.0");
	speechText.replaceName(SKILL);
	speechText.replaceNumber(goldNeeded);
	std::string text = speechText.toString(&GAME->translator());

	const int centerX = pos.w / 2;
	const int speechFrameWidth = 414;
	const int speechFrameHeight = 74;
	const int speechFrameX = (pos.w - speechFrameWidth) / 2;
	const int speechFrameY = 127;
	const int clerkTextInsetX = 2; // keep extra 1px horizontal clearance from frame
	const int clerkTextInsetY = 1;
	clerkSpeech = std::make_shared<CTextBox>(text, Rect(speechFrameX + clerkTextInsetX, speechFrameY + clerkTextInsetY, speechFrameWidth - 2 * clerkTextInsetX, speechFrameHeight - 2 * clerkTextInsetY), 0, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE);

	name = std::make_shared<CLabel>(centerX, 37,  FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, SKILL.toEntity(LIBRARY)->getNameTranslated());
	icon = std::make_shared<CAnimImage>(AnimationPath::builtin("SECSKILL"), SKILL.getNum()*3+3);
	icon->center(Point(pos.x + centerX, pos.y + 71));
	level = std::make_shared<CLabel>(centerX, 105, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, LIBRARY->generaltexth->translate("core.skilllev.1"));

	costIcon = std::make_shared<CAnimImage>(AnimationPath::builtin("RESOURCE"), GameResID(EGameResID::GOLD));
	costIcon->center(Point(pos.x + centerX, pos.y + 234));
	cost = std::make_shared<CLabel>(centerX, 267, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, std::to_string(goldNeeded));

	MetaString skillName;
	skillName.appendTextID("core.skilllev.0");
	skillName.appendRawString(" ");
	skillName.appendTextID(SKILL.toEntity(LIBRARY)->getNameTextID());

	MetaString hoverTextMessage;
	hoverTextMessage.appendTextID("core.genrltxt.609");
	hoverTextMessage.replaceRawString(skillName.toString(&GAME->translator()));
	std::string hoverText = hoverTextMessage.toString(&GAME->translator());

	MetaString helpText;
	helpText.appendTextID("core.help.633.help");
	helpText.replaceTextID("core.skilllev.0");
	helpText.replaceName(SKILL);
	helpText.replaceNumber(goldNeeded);
	text = helpText.toString(&GAME->translator());

	confirm = std::make_shared<CButton>(Point(centerX - 84, 299), AnimationPath::builtin("IBY6432.DEF"), CButton::tooltip(hoverText, text), [this, SKILL](){makeDeal(SKILL);}, EShortcut::GLOBAL_ACCEPT);
	confirm->block(!available);

	cancel = std::make_shared<CButton>(Point(centerX + 20,299), AnimationPath::builtin("ICANCEL.DEF"), LIBRARY->generaltexth->zelp[631], [&](){ close(); }, EShortcut::GLOBAL_CANCEL);
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));
}

void CUnivConfirmWindow::makeDeal(SecondarySkill skill)
{
	owner->makeDeal(skill);
	close();
}

/// 驻军窗水墨版布局：gameWindows.json 的 "garrison"."ink"（没有这节时按原版）
static const JsonNode & garrisonInkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["garrison"]["ink"];
}

CGarrisonWindow::CGarrisonWindow(const CArmedInstance * up, const CGHeroInstance * down, bool removableUnits, const MetaString & customTitle)
	: CWindowObject(garrisonInkLayout().isStruct() ? WidgetLayout::windowOptions(garrisonInkLayout()["window"], PLAYER_COLORED) : PLAYER_COLORED,
		garrisonInkLayout().isStruct() ? ImagePath::fromJson(garrisonInkLayout()["background"]) : ImagePath::builtin("GARRISON"))
{
	OBJECT_CONSTRUCTION;
	if(garrisonInkLayout().isStruct())
	{
		buildInk(up, down, removableUnits, customTitle);
		return;
	}

	garr = std::make_shared<CGarrisonInt>(Point(92, 127), 4, Point(0,96), up, down, removableUnits);
	garr->showMoveUnitsOnHover = true;
	{
		auto split = std::make_shared<CButton>(Point(88, 314), AnimationPath::builtin("IDV6432.DEF"), CButton::tooltip(LIBRARY->generaltexth->translate("core.tcommand.3"), ""), [this](){ garr->splitClick(); }, EShortcut::HERO_ARMY_SPLIT );
		garr->addSplitBtn(split);
	}
	quit = std::make_shared<CButton>(Point(399, 314), AnimationPath::builtin("IOK6432.DEF"), CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.garrison.leave"), ""), [this](){ close(); }, EShortcut::GLOBAL_ACCEPT);

	const CGHeroInstance * sourceHero = dynamic_cast<const CGHeroInstance *>(up);
	const auto * sourceTown = dynamic_cast<const CGTownInstance *>(up);
	if(sourceTown == nullptr && sourceHero != nullptr)
		sourceTown = sourceHero->getVisitedTown();

	if(sourceHero == nullptr && sourceTown != nullptr)
		sourceHero = sourceTown->getGarrisonHero();

	std::string titleText;
	if(down->tempOwner == up->tempOwner)
		titleText = !customTitle.empty() ? customTitle.toString(&GAME->translator()) : LIBRARY->generaltexth->allTexts[709];
	else
	{
		//assume that this is joining monsters dialog
		if(up->Slots().size() > 0)
		{
			MetaString joiningText = MetaString::createFromTextID("core.genrltxt.35");
			joiningText.replaceNamePlural(up->Slots().begin()->second->getType()->getId());
			titleText = joiningText.toString(&GAME->translator());
		}
		else
		{
			logGlobal->error("Invalid armed instance for garrison window.");
		}
	}
	title = std::make_shared<CLabel>(275, 30, FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, titleText);

	if(sourceTown != nullptr && down->getVisitedTown() != sourceTown && sourceHero != nullptr)
		banner = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), sourceHero->getIconIndex(), 0, 27, 127);
	else
		banner = std::make_shared<CAnimImage>(AnimationPath::builtin("CREST58"), up->getOwner().getNum(), 0, 27, 127);

	portrait = std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsLarge"), down->getIconIndex(), 0, 27, 223);
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));
}

/// 水墨驻军窗（概念图 24）：题字为上方对象名，后跟一句（自定标题，或“派兵驻守” / 招降那句）；
/// 上下两排水墨兵格，左边各一张图与一行字：上方是修士（圆头像、“某某麾下”）、本方关隘（关隘图、“关内驻守”）或来投的野怪（兵种头像、“愿随你同行”），
/// 下方是来访修士（圆头像、“某某麾下”）；左下一句说明随场合换，右下“拆分”“确定”，右上关闭（与“确定”同回调，由调用方挂）。
/// 布局 "ink"：background、window、title{x,y,font,color}、subtitle{gap,dy,font,color}、garrison{x,y,interval,offset,ink}、
/// upper / lower{picture{x,y,w,h}, face{x,y,size,faceDir,under,ring}, label{x,y,font,color}}、fort（关隘图）、creatureFrame、
/// note{x,y,w,h,font,color}、split、quit、close（各 {x,y,image}）、statusBar{x,y,w,h,color}
void CGarrisonWindow::buildInk(const CArmedInstance * up, const CGHeroInstance * down, bool removableUnits, const MetaString & customTitle)
{
	const JsonNode & ink = garrisonInkLayout();
	auto text = [](const std::string & key){ return LIBRARY->generaltexth->translate("vcmi.inkGarrison." + key); };
	auto heroArmy = [&text](const CGHeroInstance * hero)
	{
		MetaString line = MetaString::createFromRawString(text("heroArmy"));
		line.replaceRawString(GAME->translator().translate(hero->getNameTextID()));
		return line.toString(&GAME->translator());
	};

	const JsonNode & garrNode = ink["garrison"];
	garr = std::make_shared<CGarrisonInt>(WidgetLayout::point(garrNode, Point()), static_cast<int>(garrNode["interval"].Integer()),
		WidgetLayout::point(garrNode["offset"], Point()), up, down, removableUnits);
	garr->showMoveUnitsOnHover = true;
	if(garrNode["ink"].isStruct())
		garr->setInkStyle(garrNode["ink"]);
	garr->addSplitBtn(std::make_shared<CButton>(WidgetLayout::point(ink["split"], Point()), AnimationPath::fromJson(ink["split"]["image"]),
		CButton::tooltip(LIBRARY->generaltexth->translate("core.tcommand.3"), ""), [this](){ garr->splitClick(); }, EShortcut::HERO_ARMY_SPLIT));
	quit = std::make_shared<CButton>(WidgetLayout::point(ink["quit"], Point()), AnimationPath::fromJson(ink["quit"]["image"]),
		CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.garrison.leave"), ""), [this](){ close(); }, EShortcut::GLOBAL_ACCEPT);
	if(ink["close"].isStruct())
		closeButton = std::make_shared<CButton>(WidgetLayout::point(ink["close"], Point()), AnimationPath::fromJson(ink["close"]["image"]),
			CButton::tooltip(LIBRARY->generaltexth->translate("vcmi.garrison.leave"), ""), [this](){ close(); }, EShortcut::GLOBAL_CANCEL);

	const auto * upHero = dynamic_cast<const CGHeroInstance *>(up);
	const auto * upTown = dynamic_cast<const CGTownInstance *>(up);
	const bool sameOwner = down->tempOwner == up->tempOwner;

	// 题字与其后一句
	const std::string titleText = upHero ? GAME->translator().translate(upHero->getNameTextID()) : up->getObjectName().toString(&GAME->translator());
	const JsonNode & titleNode = ink["title"];
	inkParts.push_back(WidgetLayout::label(titleNode, Point(), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE, titleText));
	std::string subtitleText;
	if(!customTitle.empty())
		subtitleText = customTitle.toString(&GAME->translator());
	else if(sameOwner)
		subtitleText = text("subtitle");
	else if(!up->Slots().empty())
	{
		MetaString joiningText = MetaString::createFromTextID("core.genrltxt.35");
		joiningText.replaceNamePlural(up->Slots().begin()->second->getType()->getId());
		subtitleText = joiningText.toString(&GAME->translator());
	}
	const JsonNode & subNode = ink["subtitle"];
	const EFonts titleFont = WidgetLayout::font(titleNode["font"], FONT_BIG);
	const int titleWidth = static_cast<int>(ENGINE->renderHandler().loadFont(titleFont)->getStringWidth(titleText));
	const Point subAt = WidgetLayout::point(titleNode, Point()) + Point(titleWidth + static_cast<int>(subNode["gap"].Integer()), static_cast<int>(subNode["dy"].Integer()));
	inkParts.push_back(std::make_shared<CLabel>(subAt.x, subAt.y, WidgetLayout::font(subNode["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
		WidgetLayout::color(subNode["color"], Colors::WHITE), subtitleText, pos.w - subAt.x - 40));

	// 每排左边的图：修士圆头像；没有圆脸时方头像缩进圆里
	auto addHeroFace = [this](const JsonNode & node, const CGHeroInstance * hero)
	{
		const int size = static_cast<int>(node["size"].Integer());
		const Point at = WidgetLayout::point(node, Point());
		if(auto under = InkHud::Sprite::read(node["under"]).create())
			inkParts.push_back(under);
		if(auto round = InkHud::loadRoundFace(node["faceDir"].String(), hero))
			inkParts.push_back(std::make_shared<CCoverImage>(round, Rect(at, Point(size, size))));
		else
		{
			const int inner = size * 82 / 100;
			inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY),
				Rect(at + Point((size - inner) / 2, (size - inner) / 2), Point(inner, inner)), true));
		}
		if(auto ring = InkHud::Sprite::read(node["ring"]).create())
			inkParts.push_back(ring);
	};
	auto addLabel = [this](const JsonNode & node, const std::string & value)
	{
		inkParts.push_back(WidgetLayout::label(node, Point(), FONT_SMALL, ETextAlignment::TOPCENTER, Colors::WHITE, value));
	};

	const JsonNode & upper = ink["upper"];
	if(upHero)
	{
		addHeroFace(upper["face"], upHero);
		addLabel(upper["label"], heroArmy(upHero));
	}
	else if(sameOwner || upTown)
	{
		// 本方关隘（或城镇驻军）：关隘图
		const Rect picture = WidgetLayout::rect(upper["picture"], Rect());
		inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(ImagePath::fromJson(ink["fort"]), EImageBlitMode::WITH_SHADOW), picture));
		addLabel(upper["label"], upTown ? GAME->translator().translate(upTown->getNameTextID()) : text("upper.garrison"));
	}
	else
	{
		// 来投的野怪：第一队兵种头像，压在品级框里
		const Rect picture = WidgetLayout::rect(upper["creature"], Rect());
		if(!up->Slots().empty())
		{
			const auto * creature = up->Slots().begin()->second->getCreature();
			if(auto frame = InkHud::Sprite::read(ink["creatureFrame"]).create())
				inkParts.push_back(frame);
			inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY),
				Rect(picture.topLeft() + Point(3, 3), picture.dimensions() - Point(6, 6))));
		}
		addLabel(upper["label"], text("upper.join"));
	}
	addHeroFace(ink["lower"]["face"], down);
	addLabel(ink["lower"]["label"], heroArmy(down));

	// 说明：关隘 / 招降 / 两位修士各一句
	const std::string noteKey = upHero ? "note.hero" : (sameOwner || upTown ? "note.garrison" : "note.join");
	const Rect noteRect = WidgetLayout::rect(ink["note"], Rect());
	inkParts.push_back(std::make_shared<CMultiLineLabel>(noteRect, WidgetLayout::font(ink["note"]["font"], FONT_TINY), ETextAlignment::TOPLEFT,
		WidgetLayout::color(ink["note"]["color"], Colors::WHITE), text(noteKey)));

	const Rect barRect = WidgetLayout::rect(ink["statusBar"], Rect(8, pos.h - 26, pos.w - 16, 19));
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), barRect, barRect.x, barRect.y));
	if(!ink["statusBar"]["color"].isNull())
		statusbar->setTextColor(WidgetLayout::color(ink["statusBar"]["color"], Colors::WHITE));
}

void CGarrisonWindow::updateGarrisons()
{
	garr->recreateSlots();
}

bool CGarrisonWindow::holdsGarrison(const CArmedInstance * army)
{
	return garr->upperArmy() == army || garr->lowerArmy() == army;
}

/// 点化台（山丘要塞）水墨版布局：gameWindows.json 的 "hillFort"."ink"（没有这节时按原版）
static const JsonNode & hillFortInkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["hillFort"]["ink"];
}

static std::string inkHillFortText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkHillFort." + key);
}

CHillFortWindow::CHillFortWindow(const CGHeroInstance * visitor, const CGObjectInstance * object)
	: CWindowObject(hillFortInkLayout().isStruct() ? WidgetLayout::windowOptions(hillFortInkLayout()["window"], PLAYER_COLORED) : PLAYER_COLORED,
		hillFortInkLayout().isStruct() ? ImagePath::fromJson(hillFortInkLayout()["background"]) : ImagePath::builtin("APHLFTBK")),
	fort(object),
	hero(visitor)
{
	OBJECT_CONSTRUCTION;
	if(hillFortInkLayout().isStruct())
	{
		ink = true;
		buildInk();
		return;
	}

	title = std::make_shared<CLabel>(325, 32, FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, fort->getObjectName().toString(&GAME->translator()));

	heroPic = std::make_shared<CHeroArea>(30, 60, hero);

	for(int i=0; i < resCount; i++)
	{
		totalIcons[i] = std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), i, 0, 104 + 76 * i, 237);
		totalLabels[i] = std::make_shared<CLabel>(166 + 76 * i, 253, FONT_SMALL, ETextAlignment::BOTTOMRIGHT);
	}

	for(int i = 0; i < slotsCount; i++)
	{
		upgrade[i] = std::make_shared<CButton>(Point(107 + i * 76, 171), AnimationPath::builtin("APHLF1R"), CButton::tooltip(getTextForSlot(SlotID(i))), [this, i](){ makeDeal(SlotID(i)); }, vstd::next(EShortcut::SELECT_INDEX_1, i));

		for(int j : {0,1})
		{
			slotIcons[i][j] = std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), 0, 0, 104 + 76 * i, 128 + 20 * j);
			slotLabels[i][j] = std::make_shared<CLabel>(168 + 76 * i, 144 + 20 * j, FONT_SMALL, ETextAlignment::BOTTOMRIGHT);
		}
	}

	upgradeAll = std::make_shared<CButton>(Point(30, 231), AnimationPath::builtin("APHLF4R"), CButton::tooltip(LIBRARY->generaltexth->allTexts[432]), [this](){ makeDeal(SlotID(slotsCount));}, EShortcut::RECRUITMENT_UPGRADE_ALL);

	quit = std::make_shared<CButton>(Point(294, 275), AnimationPath::builtin("IOKAY.DEF"), CButton::tooltip(), [this](){close();}, EShortcut::GLOBAL_ACCEPT);
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), Rect(8, pos.h - 26, pos.w - 16, 19), 8, pos.h - 26));

	garr = std::make_shared<CGarrisonInt>(Point(108, 60), 18, Point(), hero, nullptr);

	statusbar->write(LIBRARY->generaltexth->translate(dynamic_cast<const HillFort *>(fort)->getDescriptionToolTip()));

	updateGarrisons();
}

bool CHillFortWindow::holdsGarrison(const CArmedInstance * army)
{
	return hero == army;
}

/// 水墨点化台（概念图 26，2026-12-14）。七列（每队一列）：上面本队头像、名字，金箭头，下面点化后的头像（压“精”印）与名字，
/// 价钱（缺的那项转朱砂并注“缺几”）、“点化”键；已是点化后的写“已点化”，点化不了的写一句，空格写“空”。
/// 底部：全部点化（只算付得起的那几队）的总价、现有几样资源，左“离开”右“全部点化”。兵变了由 updateGarrisons 重建。
void CHillFortWindow::buildInk()
{
	OBJECT_CONSTRUCTION;
	inkParts.clear();
	const JsonNode & layout = hillFortInkLayout();
	auto num = [](const JsonNode & node, int fallback = 0) { return node.isNull() ? fallback : static_cast<int>(node.Float()); };
	auto label = [this, &num](const JsonNode & node, const std::string & text, const Point & offset = Point(), int maxWidth = 0)
	{
		auto result = std::make_shared<CLabel>(num(node["x"]) + offset.x, num(node["y"]) + offset.y, WidgetLayout::font(node["font"], FONT_SMALL),
			WidgetLayout::alignment(node["alignment"], ETextAlignment::TOPLEFT), WidgetLayout::color(node["color"], Colors::WHITE), text, maxWidth);
		inkParts.push_back(result);
		return result;
	};
	const TResources myRes = GAME->interface()->cb->getResourceAmount();
	const std::string heroName = GAME->translator().translate(hero->getNameTextID());

	// 题字与一句
	auto title = label(layout["title"], fort->getObjectName().toString(&GAME->translator()));
	MetaString subtitle = MetaString::createFromRawString(inkHillFortText("subtitle"));
	subtitle.replaceRawString(heroName);
	const JsonNode & subNode = layout["subtitle"];
	label(subNode, subtitle.toString(&GAME->translator()), Point(num(layout["title"]["x"]) + static_cast<int>(title->getWidth()) + num(subNode["gap"]), 0));
	const JsonNode & closeNode = layout["close"];
	inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_ACCEPT));

	// 兵格：阶位底色 + 头像 + 下半渐隐 + 人数
	const JsonNode & grid = layout["grid"];
	const int gridSize = num(grid["size"], 67);
	auto addCreature = [this, &grid, gridSize, &num](const CCreature * creature, int count, const Point & at, bool upgraded)
	{
		const int tier = upgraded ? static_cast<int>(grid["frames"].Vector().size()) - 1 : InkHud::creatureTier(creature);
		const auto & frames = grid["frames"].Vector();
		if(tier >= 0 && tier < static_cast<int>(frames.size()))
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), at));
		const int inset = num(grid["inset"], 3);
		inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY),
			Rect(at + Point(inset, inset), Point(gridSize - inset * 2, gridSize - inset * 2))));
		const auto & shades = grid["shades"].Vector();
		if(tier >= 0 && tier < static_cast<int>(shades.size()))
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(shades[tier]), at));
		const JsonNode & countNode = grid["count"];
		inkParts.push_back(std::make_shared<CLabel>(at.x + gridSize + num(countNode["x"], -4), at.y + gridSize + num(countNode["y"], -3), WidgetLayout::font(countNode["font"], FONT_SMALL),
			ETextAlignment::BOTTOMRIGHT, WidgetLayout::color(countNode["color"], Colors::WHITE), TextOperations::formatMetric(count, 4)));
	};
	// 价钱一行：资源图标 + 数（缺的转朱砂并注“缺几”）
	const JsonNode & priceNode = layout["price"];
	auto addPrice = [this, &priceNode, &num, &myRes](GameResID res, int value, const Point & at, bool showShort, EFonts font)
	{
		inkParts.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), res.getNum(), 0, at.x, at.y + num(priceNode["iconDy"])));
		const bool lacking = showShort && myRes[res] < value;
		auto amount = std::make_shared<CLabel>(at.x + num(priceNode["textDx"], 24), at.y, font, ETextAlignment::TOPLEFT,
			WidgetLayout::color(lacking ? priceNode["shortColor"] : priceNode["color"], Colors::WHITE), TextOperations::formatMetric(value, 6));
		inkParts.push_back(amount);
		if(lacking)
		{
			MetaString lack = MetaString::createFromRawString(inkHillFortText("lack"));
			lack.replaceNumber(value - myRes[res]);
			inkParts.push_back(std::make_shared<CLabel>(amount->pos.x - pos.x + static_cast<int>(amount->getWidth()) + 3, at.y + num(priceNode["lackDy"], 2),
				WidgetLayout::font(priceNode["lackFont"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(priceNode["shortColor"], Colors::WHITE), lack.toString(&GAME->translator())));
		}
	};

	const JsonNode & columns = layout["columns"];
	const auto & columnX = columns["x"].Vector();
	const int columnY = num(columns["y"]);
	const int columnW = num(columns["w"]);
	TResources jointSum;
	std::set<GameResID> usedResources;
	for(int i = 0; i < static_cast<int>(slotsCount); ++i)
	{
		const SlotID slot(i);
		const Point at(i < static_cast<int>(columnX.size()) ? static_cast<int>(columnX[i].Float()) : 0, columnY);
		const int center = at.x + columnW / 2;
		State state = getState(slot);
		currState[i] = state;
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(state == State::EMPTY ? columns["emptyImage"] : columns["image"]), at));
		if(state == State::EMPTY)
		{
			label(columns["empty"], inkHillFortText("empty"), Point(center, at.y));
			continue;
		}
		const CStackInstance * stack = hero->getStackPtr(slot);
		const CCreature * creature = stack->getCreature();
		const int count = hero->getStackCount(slot);
		addCreature(creature, count, at + WidgetLayout::point(columns["from"], Point()), false);
		label(columns["fromName"], creature->getNameSingularTranslated(), Point(center, at.y), columnW - 6);

		UpgradeInfo info(creature->getId());
		GAME->interface()->cb->fillUpgradeInfo(hero, slot, info);
		const bool upgradable = state == State::MAKE_UPGRADE || state == State::UNAFFORDABLE;
		if(state == State::ALREADY_UPGRADED && !info.hasUpgrades())
		{
			// 点化后的形态（或本就无从点化）：看它是不是同阶别的兵种的点化结果（凡人入道成炼气这类跨阶的不算）
			bool isUpgradeOfSomething = false;
			for(const auto & other : LIBRARY->creh->objects)
				if(other && other->upgrades.count(creature->getId()) && other->getLevel() == creature->getLevel())
				{
					isUpgradeOfSomething = true;
					break;
				}
			if(isUpgradeOfSomething)
			{
				inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(columns["arrowDim"]["image"]), at.x + num(columns["arrowDim"]["x"]), at.y + num(columns["arrowDim"]["y"])));
				addCreature(creature, count, at + WidgetLayout::point(columns["to"], Point()), true);
				inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(columns["seal"]["image"]), at.x + num(columns["seal"]["x"]), at.y + num(columns["seal"]["y"])));
				label(columns["done"], inkHillFortText("done"), Point(center, at.y));
			}
			else
			{
				label(columns["dash"], "—", Point(center, at.y));
				inkParts.push_back(std::make_shared<CMultiLineLabel>(Rect(at + WidgetLayout::point(columns["note"], Point()), Point(columnW - 2 * num(columns["note"]["x"]), num(columns["note"]["h"], 40))),
					WidgetLayout::font(columns["note"]["font"], FONT_TINY), ETextAlignment::TOPCENTER, WidgetLayout::color(columns["note"]["color"], Colors::WHITE), inkHillFortText("noUpgrade")));
			}
			continue;
		}
		if(state == State::UNAVAILABLE || !info.canUpgrade())
		{
			label(columns["dash"], "—", Point(center, at.y));
			inkParts.push_back(std::make_shared<CMultiLineLabel>(Rect(at + WidgetLayout::point(columns["note"], Point()), Point(columnW - 2 * num(columns["note"]["x"]), num(columns["note"]["h"], 40))),
				WidgetLayout::font(columns["note"]["font"], FONT_TINY), ETextAlignment::TOPCENTER, WidgetLayout::color(columns["note"]["color"], Colors::WHITE), inkHillFortText("unavailable")));
			continue;
		}

		// 能点化：金箭头、点化后的头像与名字、价钱、“点化”键
		const CCreature * target = info.getUpgrade().toCreature();
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(columns["arrow"]["image"]), at.x + num(columns["arrow"]["x"]), at.y + num(columns["arrow"]["y"])));
		addCreature(target, count, at + WidgetLayout::point(columns["to"], Point()), true);
		inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(columns["seal"]["image"]), at.x + num(columns["seal"]["x"]), at.y + num(columns["seal"]["y"])));
		label(columns["toName"], target->getNameSingularTranslated(), Point(center, at.y), columnW - 6);
		const TResources cost = info.getUpgradeCosts() * count;
		if(state == State::MAKE_UPGRADE)
			jointSum += cost;
		int row = 0;
		// 灵石排第一（倒着数资源号）
		for(int res = static_cast<int>(cost.size()) - 1; res >= 0 && row < 2; --res)
		{
			if(!cost[res])
				continue;
			addPrice(GameResID(res), cost[res], at + WidgetLayout::point(columns["cost"], Point()) + Point(0, num(columns["cost"]["step"]) * row), true,
				WidgetLayout::font(priceNode["font"], FONT_SMALL));
			usedResources.insert(GameResID(res));
			row++;
		}
		if(row == 0)
			label(columns["free"], LIBRARY->generaltexth->allTexts[344], Point(center, at.y));
		const JsonNode & buttonNode = columns["button"];
		auto button = std::make_shared<CButton>(at + WidgetLayout::point(buttonNode, Point()), AnimationPath::fromJson(buttonNode["image"]), CButton::tooltip(getTextForSlot(slot)),
			[this, i](){ makeDeal(SlotID(i)); }, vstd::next(EShortcut::SELECT_INDEX_1, i));
		button->block(state != State::MAKE_UPGRADE);
		inkParts.push_back(button);
	}

	// 全部点化：只算付得起的那几队
	bool anyUpgradable = false;
	for(int i = 0; i < static_cast<int>(slotsCount); ++i)
		anyUpgradable |= currState[i] == State::MAKE_UPGRADE;
	currState[slotsCount] = !anyUpgradable ? State::ALREADY_UPGRADED : jointSum.canBeAfforded(myRes) ? State::MAKE_UPGRADE : State::UNAFFORDABLE;

	const JsonNode & total = layout["total"];
	label(total["label"], inkHillFortText("total"));
	int x = num(total["x"]);
	for(int res = static_cast<int>(jointSum.size()) - 1; res >= 0; --res)
	{
		if(!jointSum[res])
			continue;
		addPrice(GameResID(res), jointSum[res], Point(x, num(total["y"])), true, WidgetLayout::font(total["font"], FONT_MEDIUM));
		x += num(total["step"]);
	}
	bool anyShort = false;
	for(int i = 0; i < static_cast<int>(slotsCount); ++i)
		anyShort |= currState[i] == State::UNAFFORDABLE;
	if(!anyUpgradable)
		label(total["none"], inkHillFortText(anyShort ? "totalShort" : "totalNone"));
	else if(x == num(total["x"]))
		label(total["none"], LIBRARY->generaltexth->allTexts[344]);

	// 现有：本页用到的几样资源（没有要价时列灵石）
	if(usedResources.empty())
		usedResources.insert(GameResID(GameResID::GOLD));
	std::string have;
	for(auto it = usedResources.rbegin(); it != usedResources.rend(); ++it)
	{
		if(!have.empty())
			have += "　·　";
		have += it->toResource()->getNameTranslated() + " " + TextOperations::formatMetric(myRes[*it], 8);
	}
	MetaString haveText = MetaString::createFromRawString(inkHillFortText("have"));
	haveText.replaceRawString(have);
	label(layout["have"], haveText.toString(&GAME->translator()));

	const JsonNode & leaveNode = layout["leave"];
	inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(leaveNode, Point()), AnimationPath::fromJson(leaveNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	const JsonNode & allNode = layout["upgradeAll"];
	auto all = std::make_shared<CButton>(WidgetLayout::point(allNode, Point()), AnimationPath::fromJson(allNode["image"]), CButton::tooltip(LIBRARY->generaltexth->allTexts[432]),
		[this](){ makeDeal(SlotID(slotsCount)); }, EShortcut::RECRUITMENT_UPGRADE_ALL);
	all->block(currState[slotsCount] != State::MAKE_UPGRADE);
	inkParts.push_back(all);
	redraw();
}

void CHillFortWindow::updateGarrisons()
{
	if(ink)
	{
		buildInk();
		return;
	}
	constexpr std::array slotImages = { "APHLF1R.DEF", "APHLF1Y.DEF", "APHLF1G.DEF" };
	constexpr std::array allImages =  { "APHLF4R.DEF", "APHLF4Y.DEF", "APHLF4G.DEF" };

	std::array<TResources, slotsCount> costs;// costs [slot ID] [resource ID] = resource count for upgrade

	TResources totalSum; // totalSum[resource ID] = value

	auto getImgIdx = [](CHillFortWindow::State st) -> std::size_t
	{
		switch (st)
		{
		case State::EMPTY:
			return 0;
		case State::UNAVAILABLE:
		case State::ALREADY_UPGRADED:
			return 1;
		default:
			return static_cast<std::size_t>(st);
		}
	};

	for(int i=0; i<slotsCount; i++)
	{
		State newState = getState(SlotID(i));
		if(newState != State::EMPTY)
		{
			if(const CStackInstance * s = hero->getStackPtr(SlotID(i)))
			{
				UpgradeInfo info(s->getCreature()->getId());
				GAME->interface()->cb->fillUpgradeInfo(hero, SlotID(i), info);
				if(info.canUpgrade())	//we have upgrades here - update costs
				{
					costs[i] = info.getUpgradeCosts() * hero->getStackCount(SlotID(i));
					totalSum += costs[i];
				}
			}
		}

		currState[i] = newState;
		upgrade[i]->setImage(AnimationPath::builtin(slotImages[getImgIdx(currState[i])]));
		upgrade[i]->block(currState[i] == State::EMPTY);
		upgrade[i]->addHoverText(EButtonState::NORMAL, getTextForSlot(SlotID(i)));
	}

	//"Upgrade all" slot
	State newState = State::MAKE_UPGRADE;
	{
		TResources myRes = GAME->interface()->cb->getResourceAmount();

		bool allUpgraded = true;//All creatures are upgraded?
		for(int i=0; i<slotsCount; i++)
			allUpgraded &= currState[i] == State::ALREADY_UPGRADED || currState[i] == State::EMPTY || currState[i] == State::UNAVAILABLE;

		if (allUpgraded)
			newState = State::ALREADY_UPGRADED;

		if(!totalSum.canBeAfforded(myRes))
			newState = State::UNAFFORDABLE;
	}

	currState[slotsCount] = newState;
	upgradeAll->setImage(AnimationPath::builtin(allImages[static_cast<std::size_t>(newState)]));

	garr->recreateSlots();

	for(int i = 0; i < slotsCount; i++)
	{
		//hide all first
		for(int j : {0,1})
		{
			slotIcons[i][j]->visible = false;
			slotLabels[i][j]->setText("");
		}
		//if can upgrade or can not afford, draw cost
		if(currState[i] == State::UNAFFORDABLE || currState[i] == State::MAKE_UPGRADE)
		{
			if(costs[i].nonZero())
			{
				//reverse iterator is used to display gold as first element
				int j = 0;
				for(int res = (int)costs[i].size()-1; (res >= 0) && (j < 2); res--)
				{
					int val = costs[i][res];
					if(!val)
						continue;

					slotIcons[i][j]->visible = true;
					slotIcons[i][j]->setFrame(res);

					slotLabels[i][j]->setText(std::to_string(val));
					j++;
				}
			}
			else//free upgrade - print gold image and "Free" text
			{
				slotIcons[i][0]->visible = true;
				slotIcons[i][0]->setFrame(GameResID(EGameResID::GOLD).getNum());
				slotLabels[i][0]->setText(LIBRARY->generaltexth->allTexts[344]);
			}
		}
	}

	for(int i = 0; i < resCount; i++)
	{
		if(totalSum[i] == 0)
		{
			totalIcons[i]->visible = false;
			totalLabels[i]->setText("");
		}
		else
		{
			totalIcons[i]->visible = true;
			totalLabels[i]->setText(std::to_string(totalSum[i]));
		}
	}
}

void CHillFortWindow::makeDeal(SlotID slot)
{
	assert(slot.getNum() >= 0);
	int offset = (slot.getNum() == slotsCount) ? 2 : 0;
	switch(currState[slot.getNum()])
	{
		case State::ALREADY_UPGRADED:
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[313 + offset], std::vector<std::shared_ptr<CComponent>>(), soundBase::sound_todo);
			break;
		case State::UNAFFORDABLE:
			GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[314 + offset], std::vector<std::shared_ptr<CComponent>>(), soundBase::sound_todo);
			break;
		case State::UNAVAILABLE:
		{
			std::string message = LIBRARY->generaltexth->translate(dynamic_cast<const HillFort *>(fort)->getUnavailableUpgradeMessage());
			GAME->interface()->showInfoDialog(message, std::vector<std::shared_ptr<CComponent>>(), soundBase::sound_todo);
			break;
		}
		case State::MAKE_UPGRADE:
			for(int i = 0; i < slotsCount; i++)
			{
				if(slot.getNum() == i || ( slot.getNum() == slotsCount && currState[i] == State::MAKE_UPGRADE ))//this is activated slot or "upgrade all"
				{
					if(const CStackInstance * s = hero->getStackPtr(SlotID(i)))
					{
						UpgradeInfo info(s->getCreatureID());
						GAME->interface()->cb->fillUpgradeInfo(hero, SlotID(i), info);
						GAME->interface()->cb->upgradeCreature(hero, SlotID(i), info.getUpgrade());
					}
				}
			}
			break;
	}
}

std::string CHillFortWindow::getTextForSlot(SlotID slot)
{
	if(!hero->getCreature(slot))//we don`t have creature here
		return "";

	MetaString str = MetaString::createFromTextID("core.genrltxt.318");
	str.replaceName(hero->getCreature(slot)->getId(), hero->getStackCount(slot));

	return str.toString(&GAME->translator());
}

CHillFortWindow::State CHillFortWindow::getState(SlotID slot)
{
	TResources myRes = GAME->interface()->cb->getResourceAmount();

	if(hero->slotEmpty(slot))
		return State::EMPTY;

	UpgradeInfo info(hero->getStackPtr(slot)->getCreatureID());
	GAME->interface()->cb->fillUpgradeInfo(hero, slot, info);
	if(info.hasUpgrades() && !info.canUpgrade())
		return State::UNAVAILABLE;  // Hill Fort may limit level of upgradeable creatures, e.g. mini Hill Fort from HOTA

	if(!info.hasUpgrades())
		return State::ALREADY_UPGRADED;

	if(!(info.getUpgradeCosts() * hero->getStackCount(slot)).canBeAfforded(myRes))
		return State::UNAFFORDABLE;

	return State::MAKE_UPGRADE;
}

/// 天机阁（盗贼公会）布局：gameWindows.json 的 "thievesGuild" 节——窗口选项与各处字色
/// （行名、列名“第一……”、性格、最强修士的四维、状态栏）。格子位置仍按原版，底图与列条按原名替换。
static const JsonNode & thievesGuildLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["thievesGuild"];
}

CThievesGuildWindow::CThievesGuildWindow(const CGObjectInstance * _owner):
	CWindowObject(thievesGuildLayout()["ink"].isStruct() ? PLAYER_COLORED : WidgetLayout::windowOptions(thievesGuildLayout()["window"], PLAYER_COLORED | BORDERED),
		thievesGuildLayout()["ink"].isStruct() ? ImagePath::fromJson(thievesGuildLayout()["ink"]["background"]) : ImagePath::builtin("TpRank")),
	owner(_owner)
{
	OBJECT_CONSTRUCTION;

	SThievesGuildInfo tgi; //info to be displayed
	GAME->interface()->cb->getThievesGuildInfo(tgi, owner);
	if(thievesGuildLayout()["ink"].isStruct())
	{
		buildInk(tgi);
		return;
	}

	exitb = std::make_shared<CButton>(Point(748, 556), AnimationPath::builtin("TPMAGE1"), CButton::tooltip(LIBRARY->generaltexth->allTexts[600]), [&](){ close();}, EShortcut::GLOBAL_RETURN);
	statusbar = CGStatusBar::create(3, 555, ImagePath::builtin("TStatBar.bmp"), 742);
	const auto & layout = thievesGuildLayout();
	if(!layout["statusColor"].isNull())
		statusbar->setTextColor(WidgetLayout::color(layout["statusColor"], Colors::WHITE));
	const ColorRGBA rowHeaderColor = WidgetLayout::color(layout["rowHeaderColor"], Colors::YELLOW);
	const ColorRGBA columnHeaderColor = WidgetLayout::color(layout["columnHeaderColor"], Colors::YELLOW);
	const ColorRGBA textColor = WidgetLayout::color(layout["textColor"], Colors::WHITE);

	resdatabar = std::make_shared<CMinorResDataBar>();
	resdatabar->moveBy(pos.topLeft(), true);

	//data for information table:
	// fields[row][column] = list of id's of players for this box
	constexpr std::vector< std::vector< PlayerColor > > SThievesGuildInfo::* fields[] =
		{ &SThievesGuildInfo::numOfTowns, &SThievesGuildInfo::numOfHeroes,       &SThievesGuildInfo::gold,
		  &SThievesGuildInfo::woodOre,    &SThievesGuildInfo::mercSulfCrystGems, &SThievesGuildInfo::obelisks,
		  &SThievesGuildInfo::artifacts,  &SThievesGuildInfo::army,              &SThievesGuildInfo::income };

	for(int g=0; g<12; ++g)
	{
		int posY[] = {400, 460, 510};
		int y;
		if(g < 9)
			y = 52 + 32*g;
		else
			y = posY[g-9];

		std::string text = GAME->translator().translate("core.jktext", 24+g);
		boost::algorithm::trim_if(text,boost::algorithm::is_any_of("\""));
		if(settings["general"]["enableUiEnhancements"].Bool() && g >= 2 && g <= 4) // add icons instead of text (text is OH3 behavior)
		{
			auto addicon = [this, y](GameResID res, int x){ columnHeaderIcons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("SMALRES"), res.getNum(), 0, x, y - 10)); };
			if(g == 2) // gold
				addicon(GameResID::GOLD, 125);
			else if(g == 3) // wood, ore
			{
				addicon(GameResID::WOOD, 110);
				addicon(GameResID::ORE, 140);
			}
			else if(g == 4) // mercury, sulfur, crystal, gems
			{
				addicon(GameResID::MERCURY, 80);
				addicon(GameResID::SULFUR, 110);
				addicon(GameResID::CRYSTAL, 140);
				addicon(GameResID::GEMS, 170);
			}
		}
		else
			rowHeaders.push_back(std::make_shared<CLabel>(135, y, FONT_MEDIUM, ETextAlignment::CENTER, rowHeaderColor, text, 220));
	}

	for(int g=1; g<tgi.playerColors.size(); ++g)
		columnBackgrounds.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("PRSTRIPS"), g-1, 0, 250 + 66*g, 7));

	for(int g=0; g<tgi.playerColors.size(); ++g)
		columnHeaders.push_back(std::make_shared<CLabel>(283 + 66*g, 21, FONT_BIG, ETextAlignment::CENTER, columnHeaderColor, GAME->translator().translate("core.jktext", 16+g)));

	//printing flags
	for(int g = 0; g < std::size(fields); ++g) //by lines
	{
		for(int b=0; b<(tgi .* fields[g]).size(); ++b) //by places (1st, 2nd, ...)
		{
			std::vector<PlayerColor> &players = (tgi .* fields[g])[b]; //get players with this place in this line

			//position of box
			int xpos = 259 + 66 * b;
			int ypos = 41 +  32 * g;

			size_t rowLength[2]; //size of each row
			rowLength[0] = std::min<size_t>(players.size(), 4);
			rowLength[1] = players.size() - rowLength[0];

			for(size_t j=0; j < 2; j++)
			{
				// origin of this row | offset for 2nd row| shift right for short rows
				//if we have 2 rows, start either from mid or beginning (depending on count), otherwise center the flags
				int rowStartX = xpos + (j ? 6 + ((int)rowLength[j] < 3 ? 12 : 0) : 24 - 6 * (int)rowLength[j]);
				int rowStartY = ypos + (j ? 4 : 0);

				for(size_t i=0; i < rowLength[j]; i++)
					cells.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("itgflags"), players[i + j*4].getNum(), 0, rowStartX + (int)i*12, rowStartY));
			}
		}
	}

	static const std::string colorToBox[] = {"PRRED.BMP", "PRBLUE.BMP", "PRTAN.BMP", "PRGREEN.BMP", "PRORANGE.BMP", "PRPURPLE.BMP", "PRTEAL.BMP", "PRROSE.bmp"};

	//printing best hero
	int counter = 0;
	for(auto & iter : tgi.colorToBestHero)
	{
		banners.push_back(std::make_shared<CPicture>(ImagePath::builtin(colorToBox[iter.first.getNum()]), 253 + 66 * counter, 334));
		if(iter.second.portraitSource.isValid())
		{
			bestHeroes.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("PortraitsSmall"), iter.second.getIconIndex(), 0, 260 + 66 * counter, 360));
			//TODO: r-click info:
			// - r-click on hero
			if(iter.second.details)
			{
				std::vector<std::string> lines;
				boost::split(lines, LIBRARY->generaltexth->allTexts[184], boost::is_any_of("\n"));
				for(int i=0; i<GameConstants::PRIMARY_SKILLS; ++i)
				{
					primSkillHeaders.push_back(std::make_shared<CLabel>(260 + 66 * counter, 407 + 11 * i, FONT_TINY, ETextAlignment::BOTTOMLEFT, textColor, lines[i]));
					primSkillHeadersArea.push_back(std::make_shared<LRClickableArea>(Rect(primSkillHeaders.back()->pos.x - pos.x, primSkillHeaders.back()->pos.y - pos.y - 11, 50, 11), nullptr, [i]{
						CRClickPopup::createAndPush(GAME->translator().translate("core.arraytxt", 2 + i));
					}));
					primSkillValues.push_back(std::make_shared<CLabel>(310 + 66 * counter, 407 + 11 * i, FONT_TINY, ETextAlignment::BOTTOMRIGHT, textColor,
							   std::to_string(iter.second.details->primskills[i])));
				}
			}
		}
		counter++;
	}

	//printing best creature
	counter = 0;
	for(auto & it : tgi.bestCreature)
	{
		if(it.second != CreatureID::NONE)
			bestCreatures.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("TWCRPORT"), it.second+2, 0, 255 + 66 * counter, 479));
		counter++;
	}

	//printing personality
	counter = 0;
	for(auto & it : tgi.personality)
	{
		std::string text;
		if(it.second == EAiTactic::NONE)
		{
			text = LIBRARY->generaltexth->translate("core.arraytxt.172");
		}
		else if(it.second != EAiTactic::RANDOM)
		{
			text = GAME->translator().translate("core.arraytxt", 168 + static_cast<int>(it.second));
		}

		personalities.push_back(std::make_shared<CLabel>(283 + 66*counter, 459, FONT_SMALL, ETextAlignment::CENTER, textColor, text));

		counter++;
	}
}

static std::string inkGuildText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkGuild." + key);
}

/// 水墨天机阁（概念图 22，2026-12-14）。左栏各家宗门卡（最强修士圆脸、旗、阵营名、我方 / 盟友 / 敌、阵营首字印）与说明；
/// 右边群雄榜：列是名次（第一、第二……），九行统计在名次格里插各家旗，座数不够的行写“需天机阁 N 座”；
/// 下面三行按家（与左栏同序）：最强修士（圆脸、名字、流派与四维）、心性、最强兵种。底部注脚与“返回”。
void CThievesGuildWindow::buildInk(const SThievesGuildInfo & tgi)
{
	const JsonNode & ink = thievesGuildLayout()["ink"];
	auto * cb = GAME->interface()->cb.get();
	const PlayerColor me = GAME->interface()->playerID;

	const auto closeHint = CButton::tooltip(LIBRARY->generaltexth->allTexts[600]);
	const JsonNode & backNode = ink["back"];
	inkParts.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), closeHint,
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	const JsonNode & closeNode = ink["close"];
	exitb = std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), closeHint,
		[this](){ close(); }, EShortcut::GLOBAL_RETURN);

	auto label = [this](const JsonNode & node, const std::string & text, const Point & offset = Point(), int maxWidth = 0)
	{
		auto result = std::make_shared<CLabel>(static_cast<int>(node["x"].Float()) + offset.x, static_cast<int>(node["y"].Float()) + offset.y,
			WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], ETextAlignment::TOPLEFT),
			WidgetLayout::color(node["color"], Colors::WHITE), text, maxWidth);
		inkParts.push_back(result);
		return result;
	};
	auto format = [](const std::string & key, std::vector<int> numbers, std::vector<std::string> strings = {})
	{
		MetaString text = MetaString::createFromRawString(inkGuildText(key));
		for(const auto & s : strings)
			text.replaceRawString(s);
		for(int n : numbers)
			text.replaceNumber(n);
		return text.toString(&GAME->translator());
	};

	// 座数：酒肆 / 宗门里的天机阁按本方天机阁座数看；贼窝一览无遗
	const bool den = owner && owner->ID == Obj::DEN_OF_THIEVES;
	const int guilds = den ? 20 : cb->getPlayerState(me)->valOfBonuses(BonusType::THIEVES_GUILD_ACCESS);
	std::string ownerName;
	if(const auto * town = dynamic_cast<const CGTownInstance *>(owner))
		ownerName = LIBRARY->generaltexth->translate(town->getNameTextID());
	else if(owner)
		ownerName = owner->getObjectName().toString(&GAME->translator());
	label(ink["subtitle"], den ? format("subtitleDen", {}, {ownerName}) : format("subtitle", {guilds}, {ownerName}));

	// 各家颜色：玩家色号 → 水墨色（旗图按同一顺序出了 8 帧）
	const JsonNode & palette = ink["playerColors"];
	auto playerColor = [&palette](PlayerColor color)
	{
		const int index = color.getNum();
		return index >= 0 && index < static_cast<int>(palette.Vector().size()) ? WidgetLayout::color(palette.Vector()[index], Colors::WHITE) : Colors::WHITE;
	};
	const AnimationPath flags = AnimationPath::fromJson(ink["flags"]["image"]);
	const Point flagSize(static_cast<int>(ink["flags"]["w"].Float()), static_cast<int>(ink["flags"]["h"].Float()));

	auto factionOf = [cb](PlayerColor color) -> const Faction *
	{
		const auto & infos = cb->getStartInfo()->playerInfos;
		auto it = infos.find(color);
		if(it == infos.end() || !it->second.castle.hasValue())
			return nullptr;
		return it->second.castle.toEntity(LIBRARY);
	};
	const std::string faceDir = ink["faceDir"].String();
	auto addFace = [this, &faceDir](const InfoAboutHero & hero, const Rect & area)
	{
		if(auto round = InkHud::loadRoundFace(faceDir, hero.portraitSource.hasValue() ? hero.portraitSource.toHeroType() : nullptr))
			inkParts.push_back(std::make_shared<CCoverImage>(round, area));
		else
		{
			const int inner = area.w * 82 / 100;
			inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero.getIconIndex(), 0, EImageBlitMode::COLORKEY),
				Rect(area.topLeft() + Point((area.w - inner) / 2, (area.h - inner) / 2), Point(inner, inner)), true));
		}
	};
	auto heroDetail = [&format](const InfoAboutHero & hero)
	{
		std::string text = hero.hclass ? hero.hclass->getNameTranslated() : std::string();
		if(hero.details && hero.details->primskills.size() >= 4)
		{
			const auto & p = hero.details->primskills;
			text += (text.empty() ? "" : "　") + format("prim", {p[0], p[1], p[2], p[3]});
		}
		return text;
	};

	// 左栏：各家宗门卡（多于 6 家时用矮卡）
	const JsonNode & players = ink["players"];
	const bool compact = tgi.playerColors.size() > static_cast<size_t>(players["maxFull"].Float());
	const JsonNode & card = compact ? players["compact"] : players["full"];
	const int cardX = static_cast<int>(players["x"].Float());
	const int cardW = static_cast<int>(players["w"].Float());
	const int cardH = static_cast<int>(card["h"].Float());
	const int cardStep = static_cast<int>(card["step"].Float());
	int cardY = static_cast<int>(players["y"].Float());
	for(const PlayerColor & color : tgi.playerColors)
	{
		const bool mine = color == me;
		const ColorRGBA tint = playerColor(color);
		inkParts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(cardX, cardY, cardW, cardH), WidgetLayout::color(players["fill"], ColorRGBA(14, 13, 12, 153))));
		if(mine)
			inkParts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(cardX, cardY, cardW, cardH), ColorRGBA(0, 0, 0, 0), WidgetLayout::color(players["ownLine"], ColorRGBA(232, 191, 98, 128))));
		inkParts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(cardX, cardY, static_cast<int>(players["bar"].Float()), cardH), tint));

		const Point at(cardX, cardY);
		const int faceSize = static_cast<int>(card["face"]["size"].Float());
		const Rect faceArea(at + WidgetLayout::point(card["face"], Point()), Point(faceSize, faceSize));
		auto best = tgi.colorToBestHero.find(color);
		if(best != tgi.colorToBestHero.end() && best->second.portraitSource.hasValue())
			addFace(best->second, faceArea);
		else
			inkParts.push_back(std::make_shared<TransparentFilledRectangle>(faceArea, ColorRGBA(255, 255, 255, 12)));
		inkParts.push_back(std::make_shared<CAnimImage>(flags, color.getNum(), 0, cardX + static_cast<int>(card["flag"]["x"].Float()), cardY + static_cast<int>(card["flag"]["y"].Float())));

		const Faction * faction = factionOf(color);
		const std::string name = faction ? faction->getNameTranslated() : inkGuildText("unknownSect");
		label(card["name"], name, at, static_cast<int>(card["seal"]["x"].Float()) - static_cast<int>(card["name"]["x"].Float()) - 4);
		const PlayerRelations relation = cb->getPlayerRelations(me, color);
		const std::string relationKey = relation == PlayerRelations::SAME_PLAYER ? "own" : relation == PlayerRelations::ALLIES ? "ally" : "enemy";
		auto relationLabel = label(card["relation"], inkGuildText("relation." + relationKey), at);
		relationLabel->setColor(WidgetLayout::color(players["relationColors"][relationKey], Colors::WHITE));

		// 阵营首字印
		if(!name.empty())
		{
			const JsonNode & seal = card["seal"];
			const int size = static_cast<int>(seal["size"].Float());
			const Rect sealArea(at + WidgetLayout::point(seal, Point()), Point(size, size));
			inkParts.push_back(std::make_shared<TransparentFilledRectangle>(sealArea, tint, ColorRGBA(255, 230, 200, 90)));
			const std::string first = name.substr(0, TextOperations::getUnicodeCharacterSize(name[0]));
			inkParts.push_back(std::make_shared<CLabel>(sealArea.center().x, sealArea.center().y, WidgetLayout::font(seal["font"], FONT_SMALL), ETextAlignment::CENTER,
				WidgetLayout::color(seal["color"], Colors::WHITE), first));
		}
		cardY += cardStep;
	}
	const JsonNode & note = ink["note"];
	inkParts.push_back(std::make_shared<CMultiLineLabel>(Rect(cardX, cardY + static_cast<int>(note["dy"].Float()), cardW, static_cast<int>(note["h"].Float())),
		WidgetLayout::font(note["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(note["color"], Colors::WHITE), inkGuildText("note")));

	// 右边群雄榜：列 = 名次。四家以内每列等宽 step，多了按表宽均分
	const JsonNode & table = ink["table"];
	const int columns = static_cast<int>(tgi.playerColors.size());
	const int tableX = static_cast<int>(table["x"].Float());
	const int tableW = static_cast<int>(table["w"].Float());
	const int step = std::min(static_cast<int>(table["step"].Float()), columns > 0 ? tableW / columns : tableW);
	auto columnCenter = [tableX, step](int column) { return tableX + step * column + step / 2; };
	for(int column = 0; column < columns; ++column)
		label(table["header"], "第" + WidgetLayout::chineseNumber(column + 1), Point(columnCenter(column), 0));

	constexpr std::vector< std::vector< PlayerColor > > SThievesGuildInfo::* fields[] =
		{ &SThievesGuildInfo::numOfTowns, &SThievesGuildInfo::numOfHeroes,       &SThievesGuildInfo::gold,
		  &SThievesGuildInfo::woodOre,    &SThievesGuildInfo::mercSulfCrystGems, &SThievesGuildInfo::obelisks,
		  &SThievesGuildInfo::artifacts,  &SThievesGuildInfo::army,              &SThievesGuildInfo::income };
	constexpr int fieldLevels[] = {0, 0, 2, 2, 3, 3, 4, 4, 5};   // 各行要几座天机阁（CGameState::obtainPlayersStats）
	const JsonNode & rows = ink["rows"];
	const int rowTop = static_cast<int>(rows["y"].Float());
	const int rowStep = static_cast<int>(rows["step"].Float());
	const int flagGap = static_cast<int>(ink["flags"]["gap"].Float());
	const int lockedCenter = tableX + std::max(columns, 2) * step / 2;
	for(int row = 0; row < static_cast<int>(std::size(fields)); ++row)
	{
		const int y = rowTop + rowStep * row;
		const auto & places = tgi.*fields[row];
		label(rows["label"], inkGuildText("row." + std::to_string(row)), Point(0, y))->setColor(
			WidgetLayout::color(places.empty() ? rows["lockedLabelColor"] : rows["label"]["color"], Colors::WHITE));
		if(places.empty())
		{
			label(rows["locked"], format("needGuilds", {fieldLevels[row]}), Point(lockedCenter, y));
			continue;
		}
		for(int place = 0; place < static_cast<int>(places.size()) && place < columns; ++place)
		{
			// 同名次并列：一排旗居中，太多时收紧间距
			const int count = static_cast<int>(places[place].size());
			const int spacing = count > 1 ? std::min(flagSize.x + flagGap, (step - 8 - flagSize.x) / (count - 1)) : 0;
			int x = columnCenter(place) - (flagSize.x + spacing * (count - 1)) / 2;
			for(const PlayerColor & color : places[place])
			{
				inkParts.push_back(std::make_shared<CAnimImage>(flags, color.getNum(), 0, x, y + static_cast<int>(rows["flagDy"].Float())));
				x += spacing;
			}
		}
	}

	// 按家三行：最强修士、心性、最强兵种（列与左栏同序）。列太窄时只画头像，名字放右键
	const bool narrow = step < static_cast<int>(table["narrowBelow"].Float());
	const JsonNode & heroRow = ink["heroRow"];
	label(heroRow["label"], inkGuildText("row.hero"));
	const JsonNode & characterRow = ink["characterRow"];
	label(characterRow["label"], inkGuildText("row.character"));
	const JsonNode & creatureRow = ink["creatureRow"];
	label(creatureRow["label"], inkGuildText("row.creature"));
	if(tgi.colorToBestHero.empty())
		label(heroRow["locked"], format("needGuilds", {1}), Point(lockedCenter, 0));
	if(tgi.personality.empty())
		label(characterRow["locked"], format("needGuilds", {3}), Point(lockedCenter, 0));
	if(tgi.bestCreature.empty())
		label(creatureRow["locked"], format("needGuilds", {4}), Point(lockedCenter, 0));

	for(int column = 0; column < columns; ++column)
	{
		const PlayerColor color = tgi.playerColors[column];
		const int center = columnCenter(column);
		auto best = tgi.colorToBestHero.find(color);
		if(best != tgi.colorToBestHero.end() && best->second.portraitSource.hasValue())
		{
			const InfoAboutHero & hero = best->second;
			const JsonNode & face = heroRow["face"];
			const int size = static_cast<int>(face["size"].Float());
			const Point faceAt(narrow ? center - size / 2 : center + static_cast<int>(face["dx"].Float()), static_cast<int>(face["y"].Float()));
			addFace(hero, Rect(faceAt, Point(size, size)));
			inkParts.push_back(std::make_shared<CAnimImage>(flags, color.getNum(), 0, faceAt.x + size - flagSize.x / 2, faceAt.y + static_cast<int>(heroRow["flagDy"].Float())));
			const std::string name = hero.name.toString(&GAME->translator());
			const std::string detail = heroDetail(hero);
			if(!narrow)
			{
				label(heroRow["name"], name, Point(center, 0), step - static_cast<int>(heroRow["name"]["x"].Float()) - step / 2 - 4);
				label(heroRow["detail"], detail, Point(center, 0), step - static_cast<int>(heroRow["detail"]["x"].Float()) - step / 2 - 4);
			}
			inkParts.push_back(std::make_shared<CInkHotspot>(Rect(faceAt, Point(size, size)), nullptr,
				[name, detail](){ CRClickPopup::createAndPush(name + "\n" + detail); }, name));
		}
		auto character = tgi.personality.find(color);
		if(character != tgi.personality.end())
		{
			const std::string key = character->second == EAiTactic::NONE ? "none" : character->second == EAiTactic::WARRIOR ? "warrior"
				: character->second == EAiTactic::BUILDER ? "builder" : character->second == EAiTactic::EXPLORER ? "explorer" : "random";
			label(characterRow["value"], inkGuildText("character." + key), Point(center, 0), step - 6);
		}
		auto creature = tgi.bestCreature.find(color);
		if(creature != tgi.bestCreature.end() && creature->second != CreatureID::NONE)
		{
			const JsonNode & portrait = creatureRow["portrait"];
			const int size = static_cast<int>(portrait["size"].Float());
			const Point at(narrow ? center - size / 2 : center + static_cast<int>(portrait["dx"].Float()), static_cast<int>(portrait["y"].Float()));
			inkParts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->second.toCreature()->getIconIndex(), 0, EImageBlitMode::COLORKEY),
				Rect(at, Point(size, size))));
			inkParts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(at, Point(size, size)), ColorRGBA(0, 0, 0, 0), WidgetLayout::color(portrait["line"], ColorRGBA(232, 191, 98, 110))));
			inkParts.push_back(std::make_shared<CAnimImage>(flags, color.getNum(), 0, at.x + size - flagSize.x / 2, at.y + static_cast<int>(creatureRow["flagDy"].Float())));
			const std::string name = creature->second.toCreature()->getNameSingularTranslated();
			if(!narrow)
				label(creatureRow["name"], name, Point(center, 0), step - static_cast<int>(creatureRow["name"]["x"].Float()) - step / 2 - 4);
			inkParts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(size, size)), nullptr,
				[name](){ CRClickPopup::createAndPush(name); }, name));
		}
	}
	label(ink["foot"], inkGuildText("foot"));
}

CObjectListWindow::CItem::CItem(CObjectListWindow * _parent, size_t _id, std::string _text)
	: CIntObject(LCLICK | DOUBLECLICK | RCLICK_POPUP),
	owner(_parent),
	index(_id)
{
	OBJECT_CONSTRUCTION;

	auto it = std::find(owner->items.begin(), owner->items.end(), owner->itemsVisible[index]);
	int imgIndex = (it != owner->items.end()) ? std::distance(owner->items.begin(), it) : -1;

	if(owner->ink)
	{
		buildInk(_text, imgIndex);
		select(index == owner->selected);
		return;
	}

	std::shared_ptr<IImage> image;
	if(owner->imageLoader && imgIndex >= 0)
		image = owner->imageLoader(imgIndex);

	if(image)
		icon = std::make_shared<CPicture>(image, Point(1,1));

	border = std::make_shared<CPicture>(ImagePath::builtin("TPGATES"));
	pos = border->pos;

	setRedrawParent(true);

	text = std::make_shared<CLabel>(pos.w/2, pos.h/2, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, _text, 256);
	select(index == owner->selected);
}

/// 水墨版一行（概念图 28）。"rich"：行底（选中时压金框）、左边缩略图（宗门用城内画面，其余用调用方给的图）、
/// 毛笔名字、宗门签（阵营名首字）、驻军队数、右边离当前修士的步数；"plain"：只一行字，选中时垫一笔墨刷
void CObjectListWindow::CItem::buildInk(const std::string & _text, int imgIndex)
{
	const JsonNode & ink = owner->inkNode();
	const JsonNode & listNode = ink["list"];
	pos.w = static_cast<int>(listNode["w"].Integer());
	pos.h = static_cast<int>(listNode["h"].Integer());
	setRedrawParent(true);

	const JsonNode & textNode = ink[owner->inkRich ? "name" : "text"];
	inkColor = WidgetLayout::color(textNode["color"], Colors::WHITE);
	inkSelectedColor = WidgetLayout::color(textNode["selectedColor"], inkColor);

	if(!owner->inkRich)
	{
		border = std::make_shared<CPicture>(ImagePath::fromJson(ink["band"]["image"]), 0, 0);
		text = WidgetLayout::label(textNode, Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, inkColor, _text);
		return;
	}

	inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(ink["row"]["image"]), 0, 0));
	border = std::make_shared<CPicture>(ImagePath::fromJson(ink["row"]["selected"]), 0, 0);

	const CGObjectInstance * object = nullptr;
	if(imgIndex >= 0 && imgIndex < static_cast<int>(owner->objectIds.size()))
		object = GAME->interface()->cb->getObj(ObjectInstanceID(owner->objectIds[imgIndex]), false);
	const auto * town = dynamic_cast<const CGTownInstance *>(object);

	// 缩略图：宗门取城内画面居中裁满，其余用调用方给的图
	const Rect thumb = WidgetLayout::rect(ink["thumb"], Rect());
	std::shared_ptr<IImage> picture;
	if(town && town->getTown() && !town->getTown()->clientInfo.townBackground.empty())
		picture = ENGINE->renderHandler().loadImage(town->getTown()->clientInfo.townBackground, EImageBlitMode::OPAQUE);
	else if(owner->imageLoader && imgIndex >= 0)
		picture = owner->imageLoader(imgIndex);
	if(picture)
		inkParts.push_back(std::make_shared<CCoverImage>(picture, thumb));
	inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(ink["thumb"]["frame"]), thumb.x, thumb.y));

	text = WidgetLayout::label(textNode, Point(), FONT_MEDIUM, ETextAlignment::TOPLEFT, inkColor, _text);

	auto translate = [](const std::string & key){ return LIBRARY->generaltexth->translate("vcmi.inkList." + key); };
	if(town)
	{
		// 宗门签：阵营名首字，底色按阵营轮换
		const JsonNode & seal = ink["seal"];
		const auto * faction = town->getFaction();
		const auto & images = seal["images"].Vector();
		if(faction && !images.empty())
		{
			const std::string name = faction->getNameTranslated();
			const std::string letter = name.empty() ? std::string() : name.substr(0, TextOperations::getUnicodeCharacterSize(name[0]));
			const EFonts nameFont = WidgetLayout::font(textNode["font"], FONT_MEDIUM);
			const int nameWidth = static_cast<int>(ENGINE->renderHandler().loadFont(nameFont)->getStringWidth(_text));
			auto sealImage = std::make_shared<CPicture>(ImagePath::fromJson(images[faction->getIndex() % images.size()]),
				text->pos.x - pos.x + nameWidth + static_cast<int>(seal["gap"].Integer()), static_cast<int>(seal["y"].Integer()));
			inkParts.push_back(sealImage);
			const Point center = sealImage->pos.center() - pos.topLeft();
			inkParts.push_back(std::make_shared<CLabel>(center.x, center.y, WidgetLayout::font(seal["font"], FONT_TINY), ETextAlignment::CENTER,
				WidgetLayout::color(seal["color"], Colors::WHITE), letter));
		}

		MetaString garrison = MetaString::createFromRawString(translate(town->stacksCount() ? "garrison" : "noGarrison"));
		garrison.replaceNumber(town->stacksCount());
		inkParts.push_back(WidgetLayout::label(ink["sub"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, garrison.toString(&GAME->translator())));
	}

	// 离当前修士的步数（走得到才写）。开局大厅里也用这张单子（纯战斗挑战场），那时还没有对局接口
	const CGHeroInstance * hero = object ? GAME->interface()->localState->getCurrentHero() : nullptr;
	if(hero)
	{
		CGPath path;
		const auto paths = GAME->interface()->getPathsInfo(hero);
		if(paths && paths->getPath(path, object->visitablePos()) && !path.nodes.empty())
		{
			MetaString steps = MetaString::createFromRawString(translate("steps"));
			steps.replaceNumber(static_cast<int>(path.nodes.size()) - 1);
			inkParts.push_back(WidgetLayout::label(ink["steps"], Point(), FONT_SMALL, ETextAlignment::TOPRIGHT, Colors::WHITE, steps.toString(&GAME->translator())));
		}
	}
}

void CObjectListWindow::CItem::select(bool on)
{
	ui8 mask = UPDATE | SHOWALL;
	if(on)
		border->recActions |= mask;
	else
		border->recActions &= ~mask;
	if(owner->ink && text)
		text->setColor(on ? inkSelectedColor : inkColor);
	redraw();//???
}

void CObjectListWindow::CItem::clickPressed(const Point & cursorPosition)
{
	owner->changeSelection(index);

	if(owner->onClicked)
		owner->onClicked(index);
}

void CObjectListWindow::CItem::clickDouble(const Point & cursorPosition)
{
	if (owner->selected != index)
	{
		clickPressed(cursorPosition);
		return;
	}

	owner->elementSelected();
}

void CObjectListWindow::CItem::showPopupWindow(const Point & cursorPosition)
{
	int where = owner->itemsVisible[index].first;
	if(owner->onPopup)
		owner->onPopup(where);
}

/// 列表选择窗水墨版布局：gameWindows.json 的 "objectList"."ink"（没有这节时按原版）
static const JsonNode & objectListInkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["objectList"]["ink"];
}

static int objectListOptions()
{
	return objectListInkLayout().isStruct() ? WidgetLayout::windowOptions(objectListInkLayout()["window"], CWindowObject::PLAYER_COLORED) : CWindowObject::PLAYER_COLORED;
}

/// 先按纯文字版的底图建窗（居中），定下用哪一版后再换底图
static ImagePath objectListBackground(bool blue)
{
	if(objectListInkLayout().isStruct())
		return ImagePath::fromJson(objectListInkLayout()["plain"]["background"]);
	return ImagePath::builtin(blue ? "TownPortalBackgroundBlue" : "TPGATE");
}

const JsonNode & CObjectListWindow::inkNode() const
{
	return objectListInkLayout()[inkRich ? "rich" : "plain"];
}

void CObjectListWindow::setupInk(bool rich)
{
	if(!objectListInkLayout().isStruct())
		return;
	ink = true;
	inkRich = rich;
	if(rich)
		setBackground(ImagePath::fromJson(inkNode()["background"]));
}

CObjectListWindow::CObjectListWindow(const std::vector<int> & _items, std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, const std::function<void(int)> & Callback, size_t initialSelection, std::vector<std::shared_ptr<IImage>> images, bool searchBoxEnabled, bool blue)
	: CWindowObject(objectListOptions(), objectListBackground(blue)),
	onSelect(Callback),
	selected(initialSelection),
	imageLoader([images](size_t index) { return index < images.size() ? images[index] : std::shared_ptr<IImage>(); })
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(KEYBOARD);

	objectIds = _items;
	setupInk(true);
	items.reserve(_items.size());

	for(size_t i = 0; i < _items.size(); i++)
	{
		const CGObjectInstance * object = GAME->interface()->cb->getObjInstance(ObjectInstanceID(_items[i]));
		const auto * town = dynamic_cast<const CGTownInstance *>(object);
		// 水墨版宗门写城名（原版写“城镇”这类物件名）
		std::string objectName = ink && town ? GAME->translator().translate(town->getNameTextID()) : object->getObjectName().toString(&GAME->translator());
		trimTextIfTooWide(objectName, false);
		items.emplace_back(static_cast<int>(i), objectName);
	}
	itemsVisible = items;

	init(titleWidget_, _title, _descr, searchBoxEnabled, blue);
	if(ink)
		list->scrollTo(initialSelection);
	else
		list->scrollTo(std::min(static_cast<int>(initialSelection + 4), static_cast<int>(items.size() - 1))); // 4 is for centering (list have 9 elements)
}

CObjectListWindow::CObjectListWindow(const std::vector<std::string> & _items, std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, const std::function<void(int)> & Callback, size_t initialSelection, std::vector<std::shared_ptr<IImage>> images, bool searchBoxEnabled, bool blue)
	: CObjectListWindow(_items, titleWidget_, _title, _descr, Callback, initialSelection,
		[images](size_t index) { return index < images.size() ? images[index] : std::shared_ptr<IImage>(); },
		searchBoxEnabled, blue)
{
}

CObjectListWindow::CObjectListWindow(const std::vector<std::string> & _items, std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, const std::function<void(int)> & Callback, size_t initialSelection, const std::function<std::shared_ptr<IImage>(size_t)> & _imageLoader, bool searchBoxEnabled, bool blue)
	: CWindowObject(objectListOptions(), objectListBackground(blue)),
	onSelect(Callback),
	selected(initialSelection),
	imageLoader(_imageLoader)
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(KEYBOARD);
	setupInk(_imageLoader && !_items.empty() && _imageLoader(0) != nullptr);

	items.reserve(_items.size());

	for(size_t i = 0; i < _items.size(); i++)
	{
		std::string objectName = _items[i];
		trimTextIfTooWide(objectName, true);
		items.emplace_back(static_cast<int>(i), objectName);
	}
	itemsVisible = items;

	init(titleWidget_, _title, _descr, searchBoxEnabled, blue);
	if(ink)
		list->scrollTo(initialSelection);
	else
		list->scrollTo(std::min(static_cast<int>(initialSelection + 4), static_cast<int>(items.size() - 1))); // 4 is for centering (list have 9 elements)
}

void CObjectListWindow::init(std::shared_ptr<CIntObject> titleWidget_, const std::string & _title, const std::string & _descr, bool searchBoxEnabled, bool blue)
{
	titleWidget = titleWidget_;
	if(ink)
	{
		initInk(_title, _descr, searchBoxEnabled);
		return;
	}

	title = std::make_shared<CLabel>(152, titleWidget_ ? 27 : 51, FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, _title);
	descr = std::make_shared<CLabel>(145, 133, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, _descr);
	exit = std::make_shared<CControllerActionButton>(Point(228, 402),
		AnimationPath::builtin(blue ? "MuBcanc" : "ICANCEL.DEF"), CButton::tooltip(),
		std::bind(&CObjectListWindow::exitPressed, this), EShortcut::GLOBAL_CANCEL);

	if(titleWidget)
	{
		addChild(titleWidget.get());
		titleWidget->pos.x = pos.w/2 + pos.x - titleWidget->pos.w/2;
		titleWidget->pos.y = 75 + pos.y - titleWidget->pos.h/2;
	}
	list = std::make_shared<CListBox>(std::bind(&CObjectListWindow::genItem, this, _1),
		Point(14, 151), Point(0, 25), 9, itemsVisible.size(), 0, 1 + (blue ? 4 : 0), Rect(262, -32, 256, 256) );
	list->setRedrawParent(true);
	if(list->getSlider())
		list->getSlider()->setInertiaEnabled(true);

	ok = std::make_shared<CControllerActionButton>(Point(15, 402),
		AnimationPath::builtin(blue ? "MuBchck" : "IOKAY.DEF"), CButton::tooltip(),
		std::bind(&CObjectListWindow::elementSelected, this), EShortcut::GLOBAL_ACCEPT);
	ok->block(!list->size());

	if(!searchBoxEnabled)
		return;

	Rect r(50, 90, pos.w - 100, 16);
	const ColorRGBA rectangleColor = ColorRGBA(0, 0, 0, 75);
	const ColorRGBA borderColor = blue ? ColorRGBA(75, 84, 128) : ColorRGBA(128, 100, 75);
	const ColorRGBA grayedColor = blue ? ColorRGBA(105, 127, 159) : ColorRGBA(158, 130, 105);
	searchBoxRectangle = std::make_shared<TransparentFilledRectangle>(r.resize(1), rectangleColor, borderColor);
	searchBoxDescription = std::make_shared<CLabel>(r.center().x, r.center().y, FONT_SMALL, ETextAlignment::CENTER, grayedColor, LIBRARY->generaltexth->translate("vcmi.spellBook.search"));

	searchBox = std::make_shared<CTextInput>(r, FONT_SMALL, ETextAlignment::CENTER, true);
	searchBox->setCallback(std::bind(&CObjectListWindow::itemsSearchCallback, this, std::placeholders::_1));
}

/// 水墨列表窗（概念图 28）：毛笔题字后跟一句说明、右上关闭；"rich" 版常带搜索框、四行带图，"plain" 版只在调用方要时带搜索框；
/// 列表右边细滑条，下面“取消”“确定”（确定键的字随选中项换）。调用方给的题图（城门、法术图标）水墨版不画
void CObjectListWindow::initInk(const std::string & _title, const std::string & _descr, bool searchBoxEnabled)
{
	const bool withSearch = inkRich || searchBoxEnabled;
	const JsonNode & node = inkNode();
	if(!inkRich && withSearch)
		setBackground(ImagePath::fromJson(node["backgroundSearch"]));

	const JsonNode & titleNode = node["title"];
	title = WidgetLayout::label(titleNode, Point(), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE, _title);
	const JsonNode & subNode = node["subtitle"];
	const int titleWidth = static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(titleNode["font"], FONT_BIG))->getStringWidth(_title));
	const Point subAt = WidgetLayout::point(titleNode, Point()) + Point(titleWidth + static_cast<int>(subNode["gap"].Integer()), static_cast<int>(subNode["dy"].Integer()));
	descr = std::make_shared<CLabel>(subAt.x, subAt.y, WidgetLayout::font(subNode["font"], FONT_TINY), ETextAlignment::TOPLEFT,
		WidgetLayout::color(subNode["color"], Colors::WHITE), _descr, pos.w - subAt.x - 44);

	inkClose = std::make_shared<CButton>(WidgetLayout::point(node["close"], Point()), AnimationPath::fromJson(node["close"]["image"]),
		CButton::tooltip(), std::bind(&CObjectListWindow::exitPressed, this));
	exit = std::make_shared<CControllerActionButton>(WidgetLayout::point(node["cancel"], Point()), AnimationPath::fromJson(node["cancel"]["image"]),
		CButton::tooltip(), std::bind(&CObjectListWindow::exitPressed, this), EShortcut::GLOBAL_CANCEL);

	const JsonNode & listNode = node[withSearch && !inkRich ? "listSearch" : "list"];
	const JsonNode & sliderNode = node[withSearch && !inkRich ? "sliderSearch" : "slider"];
	const Point listAt = WidgetLayout::point(listNode, Point());
	const Point sliderAt = WidgetLayout::point(sliderNode, Point()) - listAt;
	list = std::make_shared<CListBox>(std::bind(&CObjectListWindow::genItem, this, _1), listAt, Point(0, static_cast<int>(listNode["step"].Integer())),
		static_cast<int>(listNode["rows"].Integer()), itemsVisible.size(), 0, 1, Rect(sliderAt.x, sliderAt.y, static_cast<int>(sliderNode["length"].Integer()), 0));
	list->setRedrawParent(true);
	if(list->getSlider())
	{
		list->getSlider()->setInertiaEnabled(true);
		WidgetLayout::applySliderSkin(list->getSlider(), sliderNode["skin"]);
	}

	ok = std::make_shared<CControllerActionButton>(WidgetLayout::point(node["ok"], Point()), AnimationPath::fromJson(node["ok"]["image"]),
		CButton::tooltip(), std::bind(&CObjectListWindow::elementSelected, this), EShortcut::GLOBAL_ACCEPT);
	ok->block(!list->size());
	updateInkOk();

	if(!withSearch)
		return;
	const JsonNode & searchNode = node["search"];
	searchBoxDescription = WidgetLayout::label(searchNode["placeholder"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE,
		LIBRARY->generaltexth->translate("vcmi.inkList.search"));
	searchBox = std::make_shared<CTextInput>(WidgetLayout::rect(searchNode, Rect()), WidgetLayout::font(searchNode["font"], FONT_SMALL), ETextAlignment::TOPLEFT, true);
	searchBox->setColor(WidgetLayout::color(searchNode["color"], Colors::WHITE));
	searchBox->setCallback(std::bind(&CObjectListWindow::itemsSearchCallback, this, std::placeholders::_1));
}

void CObjectListWindow::updateInkOk()
{
	if(!ink || !ok)
		return;
	const JsonNode & okNode = inkNode()["ok"];
	const EFonts font = WidgetLayout::font(okNode["font"], FONT_SMALL);
	std::string label = LIBRARY->generaltexth->translate("vcmi.inkList.ok");
	// 全是宗门（传送、城门）时写“前往某某”，放不下就只写“确定”
	const bool allTowns = !objectIds.empty() && std::all_of(objectIds.begin(), objectIds.end(), [](int id)
	{
		return dynamic_cast<const CGTownInstance *>(GAME->interface()->cb->getObj(ObjectInstanceID(id), false)) != nullptr;
	});
	if(allTowns && selected < itemsVisible.size())
	{
		MetaString go = MetaString::createFromRawString(LIBRARY->generaltexth->translate("vcmi.inkList.go"));
		go.replaceRawString(itemsVisible[selected].second);
		const std::string goText = go.toString(&GAME->translator());
		if(ENGINE->renderHandler().loadFont(font)->getStringWidth(goText) + 24 < static_cast<size_t>(ok->pos.w))
			label = goText;
	}
	ok->setTextOverlay(label, font, WidgetLayout::color(okNode["color"], Colors::WHITE));
}

void CObjectListWindow::setControllerActionPrompts(const std::string & acceptActionText,
	const std::string & cancelActionText)
{
	const auto buttonConfig = JsonPath::builtin("config/widgets/buttons/objectListControllerAction.json");
	controllerActionPromptsConfigured = true;
	const auto visibilityChanged = std::bind(&CObjectListWindow::updateControllerCursorVisibility, this);
	ok->setControllerPrompt(buttonConfig, Point(15, 402), acceptActionText, visibilityChanged);
	exit->setControllerPrompt(buttonConfig, Point(168, 402), cancelActionText, visibilityChanged);
	updateControllerCursorVisibility();
}

void CObjectListWindow::activate()
{
	CWindowObject::activate();
	updateControllerCursorVisibility();
}

void CObjectListWindow::deactivate()
{
	if(controllerActionPromptsConfigured)
		ENGINE->cursor().setControllerNativeHidden(false);
	CWindowObject::deactivate();
}

void CObjectListWindow::updateControllerCursorVisibility()
{
	if(!controllerActionPromptsConfigured)
		return;

	const bool shouldHide = isActive()
		&& ENGINE->input().getCurrentInputMode() == InputMode::CONTROLLER
		&& ok->isControllerPromptVisible()
		&& exit->isControllerPromptVisible();
	ENGINE->cursor().setControllerNativeHidden(shouldHide);
}

void CObjectListWindow::trimTextIfTooWide(std::string & text, bool preserveCountSuffix) const
{
	std::string suffix = "...";
	int maxWidth = pos.w - 60;	// 60 px for scrollbar and borders
	EFonts fontType = FONT_SMALL;
	if(ink)
	{
		// 水墨版按名字那栏的字体与宽度裁
		const JsonNode & textNode = inkNode()[inkRich ? "name" : "text"];
		maxWidth = static_cast<int>(textNode["maxWidth"].Integer());
		fontType = WidgetLayout::font(textNode["font"], FONT_SMALL);
	}

	if(text[0] == '{')
		suffix += "}";

	if (preserveCountSuffix)
	{
		auto posBrace = text.find_last_of("(");
		auto posClosing = text.find_last_of(")");
		if (posBrace != std::string::npos && posClosing != std::string::npos && posClosing > posBrace)
		{
			std::string objCount = text.substr(posBrace, posClosing - posBrace) + ')';
			suffix += " ";
			suffix += objCount;
		}
	}

	const auto & font = ENGINE->renderHandler().loadFont(fontType);

	if(font->getStringWidth(text) >= maxWidth)
	{
		logGlobal->trace("Mapobject name '%s' is too long and probably needs to be fixed! "
						 "Trimming it to fit into CObjectListWindow...", text);

		// Trim text until it fits
		while(!text.empty())
		{
			std::string trimmedText = text + suffix;

			if(font->getStringWidth(trimmedText) < maxWidth)
				break;

			TextOperations::trimRightUnicode(text);
		}

		text += suffix;
	}
}

void CObjectListWindow::itemsSearchCallback(const std::string & text)
{
	searchBoxDescription->setEnabled(text.empty());

	itemsVisible.clear();
	std::vector<std::pair<int, decltype(items)::value_type>> rankedItems; // Store (score, item)

	for(const auto & item : items)
	{
		// remove color information
		std::vector<std::string> parts;
		boost::split(parts, item.second, boost::is_any_of("|"));
		std::string name = parts.back();
		boost::erase_all(name, "{");
    	boost::erase_all(name, "}");

		auto score = TextOperations::textSearchSimilarityScore(text, name); // Keep only relevant items
		if (TextOperations::isRelevantScore(name, score))
			rankedItems.emplace_back(score, item);
	}

	// Sort: Lower score is better match
	std::sort(rankedItems.begin(), rankedItems.end(), [text](const auto & a, const auto & b)
	{
		if(a.first == b.first || text.empty())
			return a.second < b.second;
		return a.first < b.first;
	});

	for(const auto & rankedItem : rankedItems)
		itemsVisible.push_back(rankedItem.second);

	selected = 0;
	list->resize(itemsVisible.size());
	list->scrollTo(0);
	ok->block(!itemsVisible.size());
	updateInkOk();

	redraw();
}

std::shared_ptr<CIntObject> CObjectListWindow::genItem(size_t index)
{
	if(index < itemsVisible.size())
		return std::make_shared<CItem>(this, index, itemsVisible[index].second);
	return std::shared_ptr<CIntObject>();
}

void CObjectListWindow::elementSelected()
{
	std::function<void(int)> toCall = onSelect;//save
	int where = itemsVisible[selected].first;      //required variables
	close();//then destroy window
	toCall(where);//and send selected object
}

void CObjectListWindow::exitPressed()
{
	std::function<void()> toCall = onExit;//save
	close();//then destroy window
	if(toCall)
		toCall();
}

void CObjectListWindow::changeSelection(size_t which)
{
	ok->block(false);
	if(selected == which)
		return;

	for(std::shared_ptr<CIntObject> element : list->getItems())
	{
		CItem * item = dynamic_cast<CItem*>(element.get());
		if(item)
		{
			if(item->index == selected)
				item->select(false);

			if(item->index == which)
				item->select(true);
		}
	}
	selected = which;
	updateInkOk();
}

void CObjectListWindow::keyPressed(EShortcut key)
{
	if(itemsVisible.empty())
		return;

	int sel = static_cast<int>(selected);

	switch(key)
	{
	break; case EShortcut::MOVE_UP:
		sel -=1;

	break; case EShortcut::MOVE_DOWN:
		sel +=1;

	break; case EShortcut::MOVE_PAGE_UP:
		sel -=9;

	break; case EShortcut::MOVE_PAGE_DOWN:
		sel +=9;

	break; case EShortcut::MOVE_FIRST:
		sel = 0;

	break; case EShortcut::MOVE_LAST:
		sel = static_cast<int>(itemsVisible.size());

	break; default:
		return;
	}

	vstd::abetween<int>(sel, 0, itemsVisible.size()-1);
	list->scrollTo(sel);
	changeSelection(sel);
}

VideoWindow::VideoWindow(const VideoPath & video, const ImagePath & rim, bool showBackground, float scaleFactor, const std::function<void(bool skipped)> & closeCb)
	: CWindowObject(BORDERED | SHADOW_DISABLED | NEEDS_ANIMATED_BACKGROUND)
	, showBackground(showBackground)
	, closeCb(closeCb)
{
	OBJECT_CONSTRUCTION;

	addUsedEvents(LCLICK | KEYBOARD);

	if(!rim.empty())
	{
		setBackground(rim);
		videoPlayer = std::make_shared<VideoWidgetOnce>(Point(80, 186), video, true, this);
		pos = center(Rect(0, 0, 800, 600));
	}
	else
	{
		blackBackground = std::make_shared<GraphicalPrimitiveCanvas>(Rect(0, 0, ENGINE->screenDimensions().x, ENGINE->screenDimensions().y));
		videoPlayer = std::make_shared<VideoWidgetOnce>(Point(0, 0), video, true, scaleFactor, this);
		pos = center(Rect(0, 0, videoPlayer->pos.w, videoPlayer->pos.h));
		blackBackground->addBox(Point(0, 0), Point(videoPlayer->pos.w, videoPlayer->pos.h), Colors::BLACK);
	}
}

void VideoWindow::showAll(Canvas & to)
{
	if(showBackground)
		to.fillTexture(ENGINE->renderHandler().loadImage(ImagePath::builtin("DiBoxBck"), EImageBlitMode::OPAQUE));
	CWindowObject::showAll(to);
}

void VideoWindow::onVideoPlaybackFinished()
{
	exit(false);
}

void VideoWindow::exit(bool skipped)
{
	close();
	if(closeCb)
		closeCb(skipped);
}

void VideoWindow::clickPressed(const Point & cursorPosition)
{
	exit(true);
}

void VideoWindow::keyPressed(EShortcut key)
{
	if(key == EShortcut::GLOBAL_RETURN)
		exit(true);
}

void VideoWindow::notFocusedClick()
{
	exit(true);
}
