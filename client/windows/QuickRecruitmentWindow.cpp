/*
 * QuickRecruitmentWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "QuickRecruitmentWindow.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../CPlayerInterface.h"
#include "../widgets/Buttons.h"
#include "../widgets/CreatureCostBox.h"
#include "../widgets/Slider.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/ResourceSet.h"
#include "../../lib/CCreatureHandler.h"
#include "CreaturePurchaseCard.h"
#include "CMessage.h"
#include "../widgets/Images.h"
#include "../widgets/WidgetLayout.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/entities/building/CBuilding.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "render/IFont.h"
#include "../../lib/texts/TextOperations.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "../widgets/TextControls.h"
#include "../adventureMap/InkHud.h"
#include "../gui/WindowHandler.h"
#include "InkTownWidgets.h"
#include "CCreatureWindow.h"

/// 快速招募的布局（townWindows.json 的 "quickRecruit"）："scroll": true 时用信息弹窗的边框和底纹（城镇里是 townInfoWindow.json），
/// 不画原版玩家色金边；"buy"、"cancel"、"max" 换按钮图；"colors" 换卡片上的字色；"costTextColor" 价格字色；"sliderSkin" 卡片滑条
const JsonNode & quickRecruitLayout()
{
	return WidgetLayout::cached("config/widgets/townWindows.json")["quickRecruit"];
}

static bool useScrollStyle()
{
	return quickRecruitLayout()["scroll"].Bool() && CMessage::dialogStyle().custom;
}


void QuickRecruitmentWindow::setButtons()
{
	setCancelButton();
	setBuyButton();
	setMaxButton();
}

void QuickRecruitmentWindow::setCancelButton()
{
	cancelButton = std::make_shared<CButton>(Point((pos.w / 2) + 48, 418), AnimationPath::builtin("ICN6432.DEF"), CButton::tooltip(), [&](){ close(); }, EShortcut::GLOBAL_CANCEL);
	cancelButton->setImageOrder(0, 1, 2, 3);
	if(quickRecruitLayout()["cancel"]["image"].isString())
		cancelButton->setImage(AnimationPath::fromJson(quickRecruitLayout()["cancel"]["image"]));
}

void QuickRecruitmentWindow::setBuyButton()
{
	buyButton = std::make_shared<CButton>(Point((pos.w / 2) - 32, 418), AnimationPath::builtin("IBY6432.DEF"), CButton::tooltip(), [&](){ purchaseUnits(); }, EShortcut::GLOBAL_ACCEPT);
	buyButton->setImageOrder(0, 1, 2, 3);
	if(quickRecruitLayout()["buy"]["image"].isString())
		buyButton->setImage(AnimationPath::fromJson(quickRecruitLayout()["buy"]["image"]));
}

void QuickRecruitmentWindow::setMaxButton()
{
	maxButton = std::make_shared<CButton>(Point((pos.w/2)-112, 418), AnimationPath::builtin("IRCBTNS.DEF"), CButton::tooltip(), [&](){ maxAllCards(cards); }, EShortcut::RECRUITMENT_MAX);
	maxButton->setImageOrder(0, 1, 2, 3);
	if(quickRecruitLayout()["max"]["image"].isString())
		maxButton->setImage(AnimationPath::fromJson(quickRecruitLayout()["max"]["image"]));
}

void QuickRecruitmentWindow::setCreaturePurchaseCards()
{
	int availableAmount = getAvailableCreatures();
	Point position = Point((pos.w - 100*availableAmount - 8*(availableAmount-1))/2,64);
	for (int i = 0; i < town->getTown()->creatures.size(); i++)
	{
		if(!town->getTown()->creatures.at(i).empty() && !town->creatures.at(i).second.empty() && town->creatures[i].first)
		{
			cards.push_back(std::make_shared<CreaturePurchaseCard>(town->creatures[i].second, position, town->creatures[i].first, this));
			position.x += 108;
		}
	}
	totalCost = std::make_shared<CreatureCostBox>(Rect((this->pos.w/2)-45, position.y+260, 97, 74), "");
	totalCost->setTextColor(WidgetLayout::color(quickRecruitLayout()["costTextColor"], Colors::WHITE));
}

void QuickRecruitmentWindow::initWindow(Rect startupPosition)
{
	pos.x = startupPosition.x + 238;
	pos.y = startupPosition.y + 45;
	pos.w = 332;
	pos.h = 461;
	int creaturesAmount = getAvailableCreatures();
	if(creaturesAmount > 3)
	{
		pos.w += 108 * (creaturesAmount - 3);
		pos.x -= 55 * (creaturesAmount - 3);
	}
	const auto & style = CMessage::dialogStyle();
	backgroundTexture = std::make_shared<CFilledTexture>(useScrollStyle() ? style.background : ImagePath::builtin("DIBOXBCK.pcx"),
		useScrollStyle() ? Rect::createAround(Rect(0, 0, pos.w, pos.h), style.backgroundBleed) : Rect(0, 0, pos.w, pos.h));
	costBackground = std::make_shared<CPicture>(ImagePath::builtin("QuickRecruitmentWindow/costBackground.png"), pos.w/2-113, 335);
}

void QuickRecruitmentWindow::maxAllCards(std::vector<std::shared_ptr<CreaturePurchaseCard> > cards)
{
	auto allAvailableResources = GAME->interface()->cb->getResourceAmount();
	for(auto i : std::views::reverse(cards))
	{
		si32 maxAmount = i->creatureOnTheCard->maxAmount(allAvailableResources);
		vstd::amin(maxAmount, i->maxAmount);

		i->slider->setAmount(maxAmount);

		if(i->slider->getValue() != maxAmount)
			i->slider->scrollTo(maxAmount);
		else
			i->sliderMoved(maxAmount);

		i->slider->scrollToMax();
		allAvailableResources -= (i->creatureOnTheCard->getFullRecruitCost() * maxAmount);
	}
	maxButton->block(allAvailableResources == GAME->interface()->cb->getResourceAmount());
}


void QuickRecruitmentWindow::purchaseUnits()
{
	int freeSlotsLeft = town->getUpperArmy()->getFreeSlots().size();

	for(auto selected : std::views::reverse(cards))
	{
		if(selected->slider->getValue() == 0)
			continue;

		int level = 0;
		int i = 0;
		for(auto c : town->getTown()->creatures)
		{
			for(auto c2 : c)
				if(c2 == selected->creatureOnTheCard->getId())
					level = i;
			i++;
		}

		CreatureID crid = selected->creatureOnTheCard->getId();
		SlotID dstslot = town->getUpperArmy()->getSlotFor(crid);

		if(town->getUpperArmy()->slotEmpty(dstslot))
		{
			if(freeSlotsLeft == 0)
				continue;
			freeSlotsLeft -= 1;
		}

		if(dstslot.validSlot())
			GAME->interface()->cb->recruitCreatures(town, town->getUpperArmy(), crid, selected->slider->getValue(), level);
	}
	close();
}

int QuickRecruitmentWindow::getAvailableCreatures()
{
	int creaturesAmount = 0;
	for (int i=0; i< town->getTown()->creatures.size(); i++)
		if(!town->getTown()->creatures.at(i).empty() && !town->creatures.at(i).second.empty() && town->creatures[i].first)
			creaturesAmount++;
	return creaturesAmount;
}

void QuickRecruitmentWindow::updateAllSliders()
{
	auto allAvailableResources = GAME->interface()->cb->getResourceAmount();
	for(auto i : std::views::reverse(cards))
		allAvailableResources -= (i->creatureOnTheCard->getFullRecruitCost() * i->slider->getValue());
	for(auto i : cards)
	{
		si32 maxAmount = i->creatureOnTheCard->maxAmount(allAvailableResources);
		vstd::amin(maxAmount, i->maxAmount);
		if(maxAmount < 0)
			continue;
		if(i->slider->getValue() + maxAmount < i->maxAmount)
			i->slider->setAmount(i->slider->getValue() + maxAmount);
		else
			i->slider->setAmount(i->maxAmount);
		i->slider->scrollTo(i->slider->getValue());
	}
	totalCost->createItems(GAME->interface()->cb->getResourceAmount() - allAvailableResources);
	totalCost->set(GAME->interface()->cb->getResourceAmount() - allAvailableResources);
}

/// 快速招收水墨布局：townWindows.json "quickRecruit"."ink"（概念图 36b，窗口内逻辑像素）。
/// "background"、"close"、"title"、"subtitle"；"head"{"y","columns"{name,available,recruit,price,subtotal: x},"font","color"}；
/// "rows"{"y","step","max","line"{"image","x","dy"},"face"{"x","y","size","inset","frames"[阶位]},"name"{"x","y","font","color","dimColor"},
/// "available"{"y","font","color","dimColor"},"slider"{"x","dy","w"},"sliderSkins"[每行一份],"count"{"right","y","font","color","partialColor"},
/// "price"{"y","font","color"},"subtotal"{"y","font","color"},"note"{"y","font","color","soldOutColor"}}；
/// "total"{"label","x","y","icon","spacing","font","color"}、"partial"、"reserve"{"x","y","amount","on","off","text"{"dx","dy","font","color"}}；"cancel"、"buy"
static const JsonNode & inkQuickLayout()
{
	return quickRecruitLayout()["ink"];
}

static std::string inkQuickText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkQuick." + key);
}

static std::shared_ptr<CLabel> inkQuickLabel(const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT, EFonts fallback = FONT_SMALL,
	const Point & offset = Point(), const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), alignment, WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

/// 本局记住“灵石至少留一笔”勾没勾
static bool inkReserveGold = false;

const CCreature * QuickRecruitmentWindow::InkRow::creature() const
{
	return ids.empty() ? nullptr : ids[index].toCreature();
}

QuickRecruitmentWindow::~QuickRecruitmentWindow()
{
	*inkAlive = false;
}

int QuickRecruitmentWindow::inkAffordable(size_t row) const
{
	// 手头资源减去留存的灵石、减去其它各行已选的花费，本行最多还能招几名（不超过可招数）
	TResources budget = GAME->interface()->cb->getResourceAmount();
	if(inkReserveGold)
		budget[EGameResID::GOLD] -= static_cast<int>(inkQuickLayout()["reserve"]["amount"].Integer());
	for(size_t i = 0; i < inkRows.size(); ++i)
		if(i != row && inkRows[i].value > 0)
			budget -= inkRows[i].creature()->getFullRecruitCost() * inkRows[i].value;
	const InkRow & current = inkRows[row];
	if(!current.creature())
		return 0;
	return std::clamp(current.creature()->maxAmount(budget), 0, current.available);
}

void QuickRecruitmentWindow::inkMaxAll()
{
	// 先清零，再从高阶往低阶各招到资源用尽
	for(auto & row : inkRows)
		row.value = 0;
	for(size_t i = inkRows.size(); i-- > 0;)
		if(inkRows[i].built && inkRows[i].available > 0)
			inkRows[i].value = inkAffordable(i);
	buildInkRows();
	buildInkFooter();
	redraw();
}

void QuickRecruitmentWindow::inkSliderMoved(size_t row, int to)
{
	const int allowed = inkAffordable(row);
	if(to > allowed)
	{
		inkSliders[row]->scrollTo(allowed, false);
		to = allowed;
	}
	InkRow & data = inkRows[row];
	data.value = to;
	const JsonNode & rows = inkQuickLayout()["rows"];
	if(inkCounts[row])
	{
		inkCounts[row]->setColor(WidgetLayout::color(to < data.available ? rows["count"]["partialColor"] : rows["count"]["color"], Colors::WHITE));
		inkCounts[row]->setText(std::to_string(to));
	}
	if(inkSubtotals[row])
		inkSubtotals[row]->setText(TextOperations::formatMetric(data.creature()->getFullRecruitCost()[EGameResID::GOLD] * to, 7));
	buildInkFooter();
	redraw();
}

void QuickRecruitmentWindow::buildInkRows()
{
	OBJECT_CONSTRUCTION;
	inkParts.clear();
	inkSliders.assign(inkRows.size(), nullptr);
	inkCounts.assign(inkRows.size(), nullptr);
	inkSubtotals.assign(inkRows.size(), nullptr);
	const JsonNode & layout = inkQuickLayout();
	const JsonNode & rows = layout["rows"];
	const auto & columns = layout["head"]["columns"];
	const int step = static_cast<int>(rows["step"].Integer());
	std::weak_ptr<bool> token = inkAlive;
	for(size_t i = 0; i < inkRows.size(); ++i)
	{
		const InkRow & row = inkRows[i];
		const CCreature * creature = row.creature();
		const int y = static_cast<int>(rows["y"].Integer()) + static_cast<int>(i) * step;
		const bool active = row.built && row.available > 0;
		if(i + 1 < inkRows.size())
			if(auto line = InkHud::Sprite::read(rows["line"]).create(Point(0, y + static_cast<int>(rows["line"]["dy"].Integer()))))
				inkParts.push_back(line);

		// 阶位格 + 头像：点头像在本阶基础 / 升级兵之间切换，右键看兵种详情
		const JsonNode & face = rows["face"];
		const Point faceAt(static_cast<int>(face["x"].Integer()), y + static_cast<int>(face["y"].Integer()));
		const int size = static_cast<int>(face["size"].Integer());
		const int tier = active ? InkHud::creatureTier(creature) : 0;
		const auto & frames = face["frames"].Vector();
		if(tier < static_cast<int>(frames.size()) && frames[tier].isString())
			inkParts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[tier]), faceAt));
		const int inset = static_cast<int>(face["inset"].Integer());
		auto portrait = ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		inkParts.push_back(std::make_shared<CCoverImage>(portrait, Rect(faceAt + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		inkParts.push_back(std::make_shared<CInkHotspot>(Rect(faceAt, Point(size, size)), [this, token, i]()
		{
			auto live = token.lock();
			if(!live || !*live || inkRows[i].ids.size() < 2)
				return;
			InkRow & data = inkRows[i];
			data.index = (data.index + 1) % data.ids.size();
			data.value = std::min(data.value, inkAffordable(i));
			buildInkRows();
			buildInkFooter();
			redraw();
		}, [creature]()
		{
			ENGINE->windows().createAndPushWindow<CStackWindow>(creature, true);
		}, row.ids.size() > 1 ? inkQuickText("switch") : creature->getNamePluralTranslated()));

		const JsonNode & name = rows["name"];
		inkParts.push_back(inkQuickLabel(name, creature->getNamePluralTranslated(), ETextAlignment::TOPLEFT, FONT_SMALL, Point(0, y), active ? name["color"] : name["dimColor"]));
		const JsonNode & available = rows["available"];
		inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(columns["available"].Integer()), y + static_cast<int>(available["y"].Integer()), WidgetLayout::font(available["font"], FONT_SMALL),
			ETextAlignment::TOPLEFT, WidgetLayout::color(active ? available["color"] : available["dimColor"], Colors::WHITE), std::to_string(row.available)));

		if(!active)
		{
			// 未建：“某某未建”；已建但本周招完：“本周已招完”
			const JsonNode & note = rows["note"];
			std::string text = inkQuickText("soldOut");
			if(!row.built)
			{
				const BuildingID dwelling(BuildingID::getDwellingFromLevel(row.level, 0));
				std::string dwellingName;
				if(town->getTown()->buildings.count(dwelling))
					dwellingName = InkHud::buildingShortName(town->getTown()->buildings.at(dwelling)->getNameTranslated());
				MetaString line = MetaString::createFromRawString(inkQuickText("unbuilt"));
				line.replaceRawString(dwellingName);
				text = line.toString(&GAME->translator());
			}
			inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(columns["recruit"].Integer()), y + static_cast<int>(note["y"].Integer()), WidgetLayout::font(note["font"], FONT_TINY),
				ETextAlignment::TOPLEFT, WidgetLayout::color(row.built ? note["soldOutColor"] : note["color"], Colors::WHITE), text));
			continue;
		}

		const JsonNode & sliderNode = rows["slider"];
		auto slider = std::make_shared<CSlider>(Point(static_cast<int>(sliderNode["x"].Integer()), y + static_cast<int>(sliderNode["dy"].Integer())), static_cast<int>(sliderNode["w"].Integer()),
			[this, token, i](int to)
			{
				auto live = token.lock();
				if(live && *live)
					inkSliderMoved(i, to);
			}, 0, row.available, row.value, Orientation::HORIZONTAL);
		if(i < rows["sliderSkins"].Vector().size())
			WidgetLayout::applySliderSkin(slider, rows["sliderSkins"].Vector()[i]);
		inkSliders[i] = slider;

		const JsonNode & count = rows["count"];
		inkCounts[i] = std::make_shared<CLabel>(static_cast<int>(count["right"].Integer()), y + static_cast<int>(count["y"].Integer()), WidgetLayout::font(count["font"], FONT_MEDIUM),
			ETextAlignment::TOPRIGHT, WidgetLayout::color(row.value < row.available ? count["partialColor"] : count["color"], Colors::WHITE), std::to_string(row.value));
		const int price = creature->getFullRecruitCost()[EGameResID::GOLD];
		const JsonNode & priceNode = rows["price"];
		inkParts.push_back(std::make_shared<CLabel>(static_cast<int>(columns["price"].Integer()), y + static_cast<int>(priceNode["y"].Integer()), WidgetLayout::font(priceNode["font"], FONT_SMALL),
			ETextAlignment::TOPLEFT, WidgetLayout::color(priceNode["color"], Colors::WHITE), std::to_string(price)));
		const JsonNode & subtotal = rows["subtotal"];
		inkSubtotals[i] = std::make_shared<CLabel>(static_cast<int>(columns["subtotal"].Integer()), y + static_cast<int>(subtotal["y"].Integer()), WidgetLayout::font(subtotal["font"], FONT_SMALL),
			ETextAlignment::TOPLEFT, WidgetLayout::color(subtotal["color"], Colors::WHITE), TextOperations::formatMetric(price * row.value, 7));
	}
}

void QuickRecruitmentWindow::buildInkFooter()
{
	OBJECT_CONSTRUCTION;
	inkFooter.clear();
	const JsonNode & layout = inkQuickLayout();

	// 合计：各资源图标 + 数
	const JsonNode & total = layout["total"];
	inkFooter.push_back(inkQuickLabel(total["label"], inkQuickText("total"), ETextAlignment::TOPLEFT, FONT_TINY));
	TResources sum;
	for(const auto & row : inkRows)
		if(row.value > 0)
			sum += row.creature()->getFullRecruitCost() * row.value;
	{
		const int iconSize = static_cast<int>(total["icon"].Integer());
		const EFonts font = WidgetLayout::font(total["font"], FONT_MEDIUM);
		int x = static_cast<int>(total["x"].Integer());
		const int y = static_cast<int>(total["y"].Integer());
		for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
		{
			// 一名都没选时也写一个“灵石 0”
			if(!sum[resource] && !(resource == EGameResID::GOLD && sum.empty()))
				continue;
			auto icon = ENGINE->renderHandler().loadImage(AnimationPath::builtin("SMALRES"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
			inkFooter.push_back(std::make_shared<CCoverImage>(icon, Rect(x, y, iconSize, iconSize)));
			const std::string value = TextOperations::formatMetric(sum[resource], 7);
			inkFooter.push_back(std::make_shared<CLabel>(x + iconSize + 4, y + iconSize / 2, font, ETextAlignment::CENTERLEFT, WidgetLayout::color(total["color"], Colors::WHITE), value));
			x += iconSize + 4 + static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(value)) + static_cast<int>(total["spacing"].Integer());
		}
	}

	// 哪一阶没招满：第一个没招满的一行写出来；一行可招的都没有时写“本周没有可招的兵”
	bool anyActive = false;
	std::string partial;
	for(const auto & row : inkRows)
	{
		if(!row.built || row.available <= 0)
			continue;
		anyActive = true;
		if(partial.empty() && row.value < row.available)
		{
			MetaString line = MetaString::createFromRawString(inkQuickText("partial"));
			line.replaceRawString(row.creature()->getNamePluralTranslated());
			line.replaceNumber(row.value);
			line.replaceNumber(row.available - row.value);
			partial = line.toString(&GAME->translator());
		}
	}
	if(!anyActive)
		partial = inkQuickText("none");
	if(!partial.empty())
		inkFooter.push_back(inkQuickLabel(layout["partial"], partial, ETextAlignment::TOPLEFT, FONT_TINY));

	// 勾选“灵石至少留一笔”：勾了按留存重新分配
	const JsonNode & reserve = layout["reserve"];
	const Point boxAt = WidgetLayout::point(reserve, Point());
	auto box = std::make_shared<CPicture>(ImagePath::fromJson(inkReserveGold ? reserve["on"] : reserve["off"]), boxAt);
	inkFooter.push_back(box);
	MetaString reserveText = MetaString::createFromRawString(inkQuickText("reserve"));
	reserveText.replaceRawString(TextOperations::formatMetric(reserve["amount"].Integer(), 7));
	const JsonNode & text = reserve["text"];
	auto label = std::make_shared<CLabel>(boxAt.x + static_cast<int>(text["dx"].Integer()), boxAt.y + static_cast<int>(text["dy"].Integer()), WidgetLayout::font(text["font"], FONT_TINY),
		ETextAlignment::TOPLEFT, WidgetLayout::color(text["color"], Colors::WHITE), reserveText.toString(&GAME->translator()));
	inkFooter.push_back(label);
	std::weak_ptr<bool> token = inkAlive;
	const int width = static_cast<int>(text["dx"].Integer()) + static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(text["font"], FONT_TINY))->getStringWidth(label->getText()));
	inkFooter.push_back(std::make_shared<CInkHotspot>(Rect(boxAt - Point(2, 2), Point(width + 4, box->pos.h + 4)), [this, token]()
	{
		auto live = token.lock();
		if(!live || !*live)
			return;
		inkReserveGold = !inkReserveGold;
		inkMaxAll();
	}, nullptr, inkQuickText("reserveHint")));

	if(inkBuy)
		inkBuy->block(sum.empty());
}

void QuickRecruitmentWindow::inkPurchase()
{
	int freeSlotsLeft = town->getUpperArmy()->getFreeSlots().size();
	for(auto it = inkRows.rbegin(); it != inkRows.rend(); ++it)
	{
		if(it->value <= 0)
			continue;
		const CreatureID crid = it->creature()->getId();
		SlotID dstslot = town->getUpperArmy()->getSlotFor(crid);
		if(town->getUpperArmy()->slotEmpty(dstslot))
		{
			if(freeSlotsLeft == 0)
				continue;
			freeSlotsLeft -= 1;
		}
		if(dstslot.validSlot())
			GAME->interface()->cb->recruitCreatures(town, town->getUpperArmy(), crid, it->value, it->level);
	}
	close();
}

void QuickRecruitmentWindow::initInk()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkQuickLayout();
	const int maxRows = static_cast<int>(layout["rows"]["max"].Integer());
	for(int level = 0; level < static_cast<int>(town->getTown()->creatures.size()) && static_cast<int>(inkRows.size()) < maxRows; ++level)
	{
		if(town->getTown()->creatures.at(level).empty())
			continue;
		InkRow row;
		row.level = level;
		row.built = level < static_cast<int>(town->creatures.size()) && !town->creatures.at(level).second.empty();
		if(row.built)
		{
			row.ids = town->creatures.at(level).second;
			row.available = town->creatures.at(level).first;
		}
		else
			row.ids = {town->getTown()->creatures.at(level).front()};
		row.index = row.ids.size() - 1;
		inkRows.push_back(row);
	}

	const JsonNode & closeNode = layout["close"];
	cancelButton = std::make_shared<CButton>(WidgetLayout::point(closeNode, Point(0, 0)), AnimationPath::fromJson(closeNode["image"]), CButton::tooltip(), [this](){ close(); }, EShortcut::GLOBAL_CANCEL);
	const JsonNode & cancelNode = layout["cancel"];
	auto cancel = std::make_shared<CButton>(WidgetLayout::point(cancelNode, Point(0, 0)), AnimationPath::fromJson(cancelNode["image"]), CButton::tooltip(), [this](){ close(); });
	const JsonNode & buyNode = layout["buy"];
	inkBuy = std::make_shared<CButton>(WidgetLayout::point(buyNode, Point(0, 0)), AnimationPath::fromJson(buyNode["image"]), CButton::tooltip(inkQuickText("buy")), [this](){ inkPurchase(); }, EShortcut::GLOBAL_ACCEPT);

	auto title = inkQuickLabel(layout["title"], inkQuickText("title"), ETextAlignment::TOPLEFT, FONT_BIG);
	auto subtitle = inkQuickLabel(layout["subtitle"], inkQuickText("subtitle"), ETextAlignment::TOPLEFT, FONT_TINY);
	const JsonNode & head = layout["head"];
	std::vector<std::shared_ptr<CIntObject>> fixed = {title, subtitle, cancel};
	for(const auto & [key, x] : head["columns"].Struct())
		fixed.push_back(std::make_shared<CLabel>(static_cast<int>(x.Integer()), static_cast<int>(head["y"].Integer()), WidgetLayout::font(head["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(head["color"], Colors::WHITE), inkQuickText("head." + key)));
	inkFixedParts = fixed;
}

QuickRecruitmentWindow::QuickRecruitmentWindow(const CGTownInstance * townd, Rect startupPosition)
	: CWindowObject(inkQuickLayout().isStruct() ? SHADOW_DISABLED : useScrollStyle() ? SHADOW_DISABLED : (PLAYER_COLORED | BORDERED),
		inkQuickLayout().isStruct() ? ImagePath::fromJson(inkQuickLayout()["background"]) : ImagePath()),
	town(townd)
{
	OBJECT_CONSTRUCTION;

	if(inkQuickLayout().isStruct())
	{
		ink = true;
		initInk();
		inkMaxAll();
		center();
		return;
	}

	initWindow(startupPosition);
	setButtons();
	setCreaturePurchaseCards();
	maxAllCards(cards);

	center();
}

void QuickRecruitmentWindow::showAll(Canvas & to)
{
	CWindowObject::showAll(to);
	if(!ink && useScrollStyle())
		CMessage::drawInfoWindowBorder(CMessage::dialogStyle(), GAME->interface()->playerID, to, pos.x, pos.y, pos.w, pos.h);
}
