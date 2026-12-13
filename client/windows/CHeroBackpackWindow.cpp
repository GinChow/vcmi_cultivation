/*
 * CHeroBackpackWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CHeroBackpackWindow.h"

#include "../GameInstance.h"
#include "../gui/Shortcut.h"

#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../widgets/CArtifactsOfHeroBackpack.h"
#include "../widgets/Slider.h"
#include "CMessage.h"
#include "render/Canvas.h"
#include "CPlayerInterface.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/networkPacks/ArtifactLocation.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

/// 储物袋窗口的模组布局（gameWindows.json 的 "backpack" 节），没有时为空节点、一律按原版
static const JsonNode & backpackLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["backpack"];
}

/// 储物袋“快取”小窗（Shift 点或长按装备格弹出）的模组布局：backpack 节里的 "quick"
/// "style": 外观 JSON 路径（格式同 config/widgets/infoWindow.json：平铺底纹、八块外框、边距），给了就铺这份底纹、外沿画这份外框；
/// "padding": 格子离窗口四边的像素（不给时按原版：左、上 5，右 7，下 2）；
/// "slot": 每格底图（换掉修士界面的 heroWindow/artifactSlotEmpty），"filler": 末行空位补的格底（不给就不补）；
/// "tab": {"image", "y", "text": {"font", "color"}} 顶边正中的题签牌，y 是牌顶离窗口上沿的像素（负数在窗外），
/// 字写在牌的正中，写什么按点开的装备格查 "slotNames": {"装备格编号": "字"}，查不到就不画题签
static const JsonNode & quickLayout()
{
	return backpackLayout()["quick"];
}

/// 布局 "quick.style" 指的外观；没给或文件不存在时 nullptr（原版 DIBOXBCK 加玩家色边）
static const InfoWindowStyle * quickStyle()
{
	const JsonNode & style = quickLayout()["style"];
	if(!style.isString())
		return nullptr;
	const InfoWindowStyle & loaded = CMessage::namedStyle(style.String());
	return loaded.custom ? &loaded : nullptr;
}

CHeroBackpackWindow::CHeroBackpackWindow(const CGHeroInstance * hero, const std::vector<CArtifactsOfHeroPtr> & artsSets)
	: CWindowObject(WidgetLayout::windowOptions(backpackLayout()["window"], PLAYER_COLORED_BORDERED_STATUSBAR), ImagePath::builtin("heroBackpackDialog"))
	, CWindowWithArtifacts(&artsSets)
	, hero(hero)
{
	OBJECT_CONSTRUCTION;
	addUsedEvents(KEYBOARD);

	// 布局 "grid": {x, y} 是 8×8 储物格左上角（原版 22, 23），"slider": 滑条换皮，"sort": [3 个 {x, y, image}] 排序按钮，
	// "sortText": {font, color} 按钮字，"statusBar": {x,y,w,h}，"title": 标签（修士名与件数），"close": {x, y, image} 关闭按钮
	const JsonNode & layout = backpackLayout();
	const Point artifactsOffset(17, 18);
	arts = std::make_shared<CArtifactsOfHeroBackpack>();
	arts->moveBy(WidgetLayout::point(layout["grid"], Point(windowMargin, windowMargin) + artifactsOffset));
	arts->clickPressedCallback = [this](const CArtPlace & artPlace, const Point & cursorPosition)
	{
		clickPressedOnArtPlace(arts->getHero(), artPlace.slot, true, false, true, cursorPosition);
	};
	arts->showPopupCallback = [this](CArtPlace & artPlace, const Point & cursorPosition)
	{
		showArtifactPopup(*arts, artPlace, cursorPosition);
	};
	addSet(arts);
	arts->setHero(hero);

	WidgetLayout::applySliderSkin(arts->getSlider(), layout["slider"]);

	const EFonts sortFont = WidgetLayout::font(layout["sortText"]["font"], EFonts::FONT_SMALL);
	const ColorRGBA sortColor = WidgetLayout::color(layout["sortText"]["color"], Colors::YELLOW);
	std::string sortByValue = LIBRARY->generaltexth->translate("vcmi.heroWindow.sortBackpackByCost.hover");
	std::string sortBySlot = LIBRARY->generaltexth->translate("vcmi.heroWindow.sortBackpackBySlot.hover");
	std::string sortByClass = LIBRARY->generaltexth->translate("vcmi.heroWindow.sortBackpackByClass.hover");
	
	buttons.emplace_back(std::make_shared<CButton>(Point(), AnimationPath::builtin("heroBackpackSort"),
		CButton::tooltipLocalized("vcmi.heroWindow.sortBackpackByCost"),
		[hero]() { GAME->interface()->cb->sortBackpackArtifactsByCost(hero->id); }));
	buttons.back()->setTextOverlay(sortByValue, sortFont, sortColor);
	buttons.emplace_back(std::make_shared<CButton>(Point(), AnimationPath::builtin("heroBackpackSort"),
		CButton::tooltipLocalized("vcmi.heroWindow.sortBackpackBySlot"),
		[hero]() { GAME->interface()->cb->sortBackpackArtifactsBySlot(hero->id); }));
	buttons.back()->setTextOverlay(sortBySlot, sortFont, sortColor);
	buttons.emplace_back(std::make_shared<CButton>(Point(), AnimationPath::builtin("heroBackpackSort"),
		CButton::tooltipLocalized("vcmi.heroWindow.sortBackpackByClass"),
		[hero]() { GAME->interface()->cb->sortBackpackArtifactsByClass(hero->id); }));
	buttons.back()->setTextOverlay(sortByClass, sortFont, sortColor);

	const int buttonsY = arts->pos.y + arts->pos.h + windowMargin + 1;

	auto buttonPos = Point(arts->pos.x, buttonsY);
	for(size_t i = 0; i < buttons.size(); ++i)
	{
		buttons[i]->moveTo(buttonPos);
		buttonPos += Point(buttons[i]->pos.w + 10, 0);
		if(layout["sort"].isVector() && i < layout["sort"].Vector().size())
			WidgetLayout::applyButton(buttons[i], layout["sort"].Vector()[i]);
	}

	const Rect statusRect = WidgetLayout::rect(layout["statusBar"], Rect(8, pos.h - 26, pos.w - 16, 19));
	statusbar = CGStatusBar::create(std::make_shared<CPicture>(background->getSurface(), statusRect, statusRect.x, statusRect.y));
	if(!layout["statusBar"]["color"].isNull())
		statusbar->setTextColor(WidgetLayout::color(layout["statusBar"]["color"], Colors::WHITE));

	if(layout["title"].isStruct())
	{
		title = WidgetLayout::label(layout["title"], Point(pos.w / 2, 12), FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE);
		updateTitle();
	}
	if(layout["close"].isStruct())
	{
		closeButton = std::make_shared<CButton>(Point(), WidgetLayout::animation(layout["close"]["image"], AnimationPath::builtin("hsbtns.def")),
			CButton::tooltip(), [this](){ close(); }, EShortcut::GLOBAL_CANCEL);
		WidgetLayout::applyButton(closeButton, layout["close"]);
	}

	addUsedEvents(LCLICK);
	center();
}

void CHeroBackpackWindow::updateTitle()
{
	if(!title)
		return;
	// 修士名 · 件数（有上限时写“件数 / 上限”）
	const auto cap = GAME->interface()->cb->getSettings().getInteger(EGameSettings::HEROES_BACKPACK_CAP);
	MetaString heroName;
	heroName.appendTextID(hero->getNameTextID());
	std::string text = heroName.toString(&GAME->translator()) + " · " + std::to_string(hero->artifactsInBackpack.size());
	if(cap >= 0)
		text += " / " + std::to_string(cap);
	title->setText(text);
}

void CHeroBackpackWindow::updateArtifacts()
{
	CWindowWithArtifacts::updateArtifacts();
	updateTitle();
}

void CHeroBackpackWindow::notFocusedClick()
{
	close();
}

void CHeroBackpackWindow::keyPressed(EShortcut key)
{
	if(key == EShortcut::GLOBAL_RETURN)
		close();
}

CHeroQuickBackpackWindow::CHeroQuickBackpackWindow(const CGHeroInstance * hero, ArtifactPosition targetSlot)
	: style(quickStyle())
{
	OBJECT_CONSTRUCTION;

	const JsonNode & layout = quickLayout();
	stretchedBackground = std::make_shared<CFilledTexture>(style ? style->background : ImagePath::builtin("DIBOXBCK"), Rect(0, 0, 0, 0));
	if(style)
		stretchedBackground->recActions &= ~SHOWALL; // 自带外观时纸芯由 showAll 先画，外框压在纸芯边上，格子和题签再画在外框上
	arts = std::make_shared<CArtifactsOfHeroQuickBackpack>(targetSlot);
	arts->setSlotImages(WidgetLayout::image(layout["slot"], ImagePath()), WidgetLayout::image(layout["filler"], ImagePath()));
	const bool padded = layout["padding"].isNumber();
	const int padding = padded ? static_cast<int>(layout["padding"].Integer()) : windowMargin;
	arts->moveBy(Point(padding, padding));
	arts->clickPressedCallback = [this](const CArtPlace & artPlace, const Point & cursorPosition)
	{
		if(const auto curHero = arts->getHero())
			swapArtifactAndClose(*arts, artPlace.slot, ArtifactLocation(curHero->id, arts->getFilterSlot()));
	};
	addSet(arts);
	arts->setHero(hero);
	addUsedEvents(GESTURE);
	addUsedEvents(LCLICK);
	if(padded)
	{
		// 格距 46 里含 2 像素格缝，最后一列、最后一行后面的缝不算，四边留一样宽
		const int slotGap = 2;
		pos.w = stretchedBackground->pos.w = arts->pos.w - slotGap + 2 * padding;
		pos.h = stretchedBackground->pos.h = arts->pos.h - slotGap + 2 * padding;
	}
	else
	{
		pos.w = stretchedBackground->pos.w = arts->pos.w + 2 * windowMargin;
		pos.h = stretchedBackground->pos.h = arts->pos.h + windowMargin;
	}

	screenMargin = 15;
	if(style)
		screenMargin = std::max({screenMargin, style->marginLeft, style->marginTop, style->marginRight, style->marginBottom});

	const JsonNode & tabNode = layout["tab"];
	const JsonNode & tabText = layout["slotNames"][std::to_string(targetSlot.num)];
	if(tabNode.isStruct() && tabText.isString() && !tabText.String().empty())
	{
		const int tabY = static_cast<int>(tabNode["y"].Integer());
		tab = std::make_shared<CPicture>(WidgetLayout::image(tabNode["image"], ImagePath()), Point(0, tabY));
		tab->moveBy(Point((pos.w - tab->pos.w) / 2, 0));
		tabLabel = WidgetLayout::label(tabNode["text"], Point(pos.w / 2, tabY + tab->pos.h / 2), FONT_MEDIUM, ETextAlignment::CENTER,
			Colors::YELLOW, tabText.String());
		screenMargin = std::max(screenMargin, -tabY);
	}
}

void CHeroQuickBackpackWindow::placeAt(const Point & cursorPosition)
{
	moveTo(cursorPosition - Point(1, 1));
	fitToScreen(screenMargin);
}

void CHeroQuickBackpackWindow::gesture(bool on, const Point & initialPosition, const Point & finalPosition)
{
	if(on)
		return;

	arts->swapSelected();
	close();
}

void CHeroQuickBackpackWindow::gesturePanning(const Point & initialPosition, const Point & currentPosition, const Point & lastUpdateDistance)
{
	arts->selectSlotAt(currentPosition);
	redraw();
}

void CHeroQuickBackpackWindow::notFocusedClick()
{
	close();
}

void CHeroQuickBackpackWindow::showAll(Canvas & to)
{
	if(arts->getSlotsNum() == 0)
	{
		// Dirty solution for closing that window
		close();
		return;
	}
	if(style)
	{
		stretchedBackground->showAll(to);
		CMessage::drawInfoWindowBorder(*style, GAME->interface()->playerID, to, pos.x, pos.y, pos.w, pos.h);
	}
	else
		CMessage::drawBorder(PlayerColor(GAME->interface()->playerID), to, pos.w + 28, pos.h + 29, pos.x - 14, pos.y - 15);
	CIntObject::showAll(to);
}
