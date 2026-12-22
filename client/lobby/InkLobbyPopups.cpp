/*
 * InkLobbyPopups.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkLobbyPopups.h"

#include "CSelectionBase.h"
#include "InkLobbyWidgets.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/InkHud.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../mainmenu/InkConnectWidgets.h"
#include "../widgets/Buttons.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/Slider.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../windows/CHeroOverview.h"
#include "../windows/CMessage.h"
#include "render/Canvas.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/CSkillHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/entities/faction/CFaction.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/entities/faction/CTownHandler.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/spells/CSpellHandler.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
/// 右键浮窗四边留白、修士卡与宗门卡的宽
constexpr int POPUP_PADDING = 18;
constexpr int HERO_POPUP_WIDTH = 340;

/// 修士卡：头像、四维、图标行
constexpr Point PORTRAIT_SIZE(84, 93);
constexpr int PORTRAIT_GAP = 14;
constexpr int PRIMARY_ICON = 20;
constexpr int PRIMARY_STEP = 58;
/// 四维图在 PSKIL42 里的帧号：攻、防、灵力、神识
constexpr std::array<int, 4> PRIMARY_FRAMES = {0, 1, 2, 5};
constexpr int SPECIALTY_ICON = 40;
constexpr int ITEM_LABEL_WIDTH = 56;
constexpr int ITEM_ICON = 32;
constexpr int ITEM_STEP = 94;
constexpr int ITEM_ROW = 40;
constexpr int BLOCK_GAP = 10;

/// 宗门卡：城内画面条、兵种图标
constexpr int BANNER_HEIGHT = 110;
constexpr int CREATURE_ICON = 36;
constexpr int CREATURE_STEP = 48;

constexpr int NOTE_ICON = 50;

/// 战场卡：画面条的高
constexpr int SCENE_HEIGHT = 180;

int lineHeight(EFonts font)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getLineHeight());
}

EFonts styleFont(const std::string & style)
{
	return WidgetLayout::font(InkLobby::popupStyle()[style]["font"], FONT_TINY);
}

ColorRGBA styleColor(const std::string & style)
{
	return WidgetLayout::color(InkLobby::popupStyle()[style]["color"], Colors::WHITE);
}

/// 说明文字开头的“{标题}”另有地方写，正文里去掉
std::string withoutHeader(const std::string & text)
{
	if(text.empty() || text.front() != '{')
		return text;
	const size_t end = text.find('}');
	if(end == std::string::npos || end + 1 >= text.size() || text[end + 1] != '\n')
		return text;
	return boost::algorithm::trim_copy(text.substr(end + 1));
}

void addIcon(InkCard::Parts & parts, const AnimationPath & file, int frame, const Rect & area)
{
	if(auto image = ENGINE->renderHandler().loadImage(file, frame, 0, EImageBlitMode::COLORKEY))
		parts.push_back(std::make_shared<CCoverImage>(image, area));
}
}

const JsonNode & InkLobby::popupStyle()
{
	return lobbyLayout()["inkNew"]["popup"];
}

void InkLobby::showHeroPopup(const HeroTypeID & hero)
{
	if(popupStyle().isNull())
		ENGINE->windows().createAndPushWindow<CHeroOverview>(hero);
	else
		ENGINE->windows().createAndPushWindow<InkCardPopup>(HERO_POPUP_WIDTH, [hero](InkCard & card){ card.showHero(*hero.toHeroType()); });
}

int InkLobby::windowOptions(int options)
{
	return popupStyle().isNull() ? options : (options & ~CWindowObject::BORDERED) | CWindowObject::SHADOW_DISABLED;
}

std::shared_ptr<CLabel> InkLobby::popupLabel(const std::string & style, const Point & at, ETextAlignment alignment, const std::string & text, int maxWidth)
{
	return std::make_shared<CLabel>(at.x, at.y, styleFont(style), alignment, styleColor(style), text, maxWidth);
}

std::shared_ptr<CButton> InkLobby::popupButton(const std::string & key, const Point & at, const std::function<void()> & callback, EShortcut shortcut)
{
	return std::make_shared<CButton>(at, AnimationPath::fromJson(popupStyle()[key]), CButton::tooltip(), callback, shortcut);
}

ColorRGBA InkLobby::playerColor(const PlayerColor & player)
{
	const auto & colors = popupStyle()["playerColors"].Vector();
	return player.isValidPlayer() && player.getNum() < static_cast<int>(colors.size()) ? WidgetLayout::color(colors[player.getNum()], Colors::WHITE) : Colors::WHITE;
}

// ---------------------------------------------------------------- 墨纸底

InkPaper::InkPaper(const Point & size)
{
	OBJECT_CONSTRUCTION;
	texture = std::make_shared<CFilledTexture>(CMessage::popupStyle().background, Rect(Point(), size));
	texture->setStretch(true);
	resize(size);
}

void InkPaper::resize(const Point & size)
{
	pos.w = texture->pos.w = size.x;
	pos.h = texture->pos.h = size.y;
}

void InkPaper::showAll(Canvas & to)
{
	CIntObject::showAll(to);
	CMessage::drawInfoWindowBorder(CMessage::popupStyle(), PlayerColor(1), to, pos.x, pos.y, pos.w, pos.h);
}

// ---------------------------------------------------------------- 说明卡

InkCard::InkCard(const Point & at, int width)
	: CIntObject(0, at)
{
	pos.w = width;
	setRedrawParent(true);
}

int InkCard::addText(const std::string & style, const Point & at, int width, const std::string & text, int maxLines)
{
	if(text.empty())
		return 0;
	const EFonts font = styleFont(style);
	auto lines = CMessage::breakText(text, width, font);
	if(static_cast<int>(lines.size()) > maxLines)
	{
		lines.resize(maxLines);
		TextOperations::trimRightUnicode(lines.back(), 2);
		lines.back() += "……";
	}
	const int height = static_cast<int>(lines.size()) * lineHeight(font);
	parts.push_back(std::make_shared<CMultiLineLabel>(Rect(at, Point(width + 8, height)), font, ETextAlignment::TOPLEFT, styleColor(style), boost::algorithm::join(lines, "\n")));
	return height;
}

void InkCard::addLabel(const std::string & style, const Point & at, ETextAlignment alignment, const std::string & text, int maxWidth)
{
	parts.push_back(InkLobby::popupLabel(style, at, alignment, text, maxWidth));
}

void InkCard::addFrame(const Rect & area)
{
	parts.push_back(std::make_shared<TransparentFilledRectangle>(area, ColorRGBA(0, 0, 0, 0), styleColor("frame")));
}

void InkCard::addLine(int y)
{
	parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(0, y, pos.w, 1), styleColor("line")));
}

int InkCard::addItems(int y, const std::string & label, const std::vector<Item> & items)
{
	if(items.empty())
		return y;
	addLabel("label", Point(0, y + ITEM_ICON / 2), ETextAlignment::CENTERLEFT, label);
	const int perRow = std::max(1, (pos.w - ITEM_LABEL_WIDTH) / ITEM_STEP);
	for(int i = 0; i < static_cast<int>(items.size()); ++i)
	{
		const Item & item = items[i];
		const Rect icon(ITEM_LABEL_WIDTH + i % perRow * ITEM_STEP, y + i / perRow * ITEM_ROW, ITEM_ICON, ITEM_ICON);
		const int textX = icon.x + icon.w + 6;
		const int textWidth = ITEM_STEP - icon.w - 8;
		addIcon(parts, item.file, item.frame, icon);
		addFrame(icon);
		addLabel("text", Point(textX, icon.y + (item.note.empty() ? 16 : 9)), ETextAlignment::CENTERLEFT, item.name, textWidth);
		if(!item.note.empty())
			addLabel("label", Point(textX, icon.y + 24), ETextAlignment::CENTERLEFT, item.note, textWidth);
	}
	return y + (static_cast<int>(items.size()) + perRow - 1) / perRow * ITEM_ROW;
}

std::vector<InkCard::Item> InkCard::armyOf(const CHero & hero)
{
	std::vector<Item> result;
	for(const auto & stack : hero.initialArmy)
	{
		if(!stack.creature.hasValue())
			continue;
		const auto * creature = stack.creature.toCreature();
		const bool machine = creature->warMachine != ArtifactID::NONE;
		const std::string count = stack.minAmount == stack.maxAmount ? std::to_string(stack.minAmount) : std::to_string(stack.minAmount) + "～" + std::to_string(stack.maxAmount);
		result.push_back({AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), creature->getNameSingularTranslated(), machine ? std::string() : "×" + count});
	}
	return result;
}

std::vector<InkCard::Item> InkCard::skillsOf(const CHero & hero)
{
	std::vector<Item> result;
	for(const auto & [skill, level] : hero.secSkillsInit)
		if(level > 0)
			result.push_back({AnimationPath::builtin("SECSKILL"), skill.toSkill()->getIconIndex(level - 1), skill.toSkill()->getNameTranslated(), InkLobby::text("battle.level." + std::to_string(static_cast<int>(level)))});
	return result;
}

std::vector<InkCard::Item> InkCard::spellsOf(const CHero & hero)
{
	std::vector<Item> result;
	for(const auto & spell : hero.spells)
		result.push_back({AnimationPath::builtin("SPELLBON"), spell.toSpell()->getIconIndex(), spell.toSpell()->getNameTranslated(), std::string()});
	return result;
}

void InkCard::showHero(const CHero & hero)
{
	OBJECT_CONSTRUCTION;
	parts.clear();

	const Rect portrait(Point(), PORTRAIT_SIZE);
	addIcon(parts, AnimationPath::builtin("PortraitsLarge"), hero.imageIndex, portrait);
	addFrame(portrait);

	// 头像右边：名字、出身、四维
	const int x = portrait.w + PORTRAIT_GAP;
	addLabel("title", Point(x, 0), ETextAlignment::TOPLEFT, hero.getNameTranslated(), pos.w - x);
	const auto * faction = hero.heroClass->faction.toFaction();
	addLabel("label", Point(x, 36), ETextAlignment::TOPLEFT, hero.heroClass->getNameTranslated() + (faction ? " · " + faction->getNameTranslated() : std::string()), pos.w - x);
	for(int i = 0; i < static_cast<int>(PRIMARY_FRAMES.size()); ++i)
	{
		const Rect icon(x + i * PRIMARY_STEP, 66, PRIMARY_ICON, PRIMARY_ICON);
		addIcon(parts, AnimationPath::builtin("PSKIL42"), PRIMARY_FRAMES[i], icon);
		addLabel("value", Point(icon.x + icon.w + 6, icon.center().y), ETextAlignment::CENTERLEFT, std::to_string(hero.heroClass->primarySkillInitial[i]));
	}

	int y = portrait.h + BLOCK_GAP;
	if(const int height = addText("text", Point(0, y), pos.w, hero.getBiographyTranslated(), 4))
		y += height + BLOCK_GAP;
	addLine(y);
	y += BLOCK_GAP;

	addLabel("label", Point(0, y + 4), ETextAlignment::TOPLEFT, InkLobby::text("card.specialty"));
	const Rect specialty(ITEM_LABEL_WIDTH, y, SPECIALTY_ICON, SPECIALTY_ICON);
	addIcon(parts, AnimationPath::builtin("UN44"), hero.imageIndex, specialty);
	addFrame(specialty);
	const int specialtyX = specialty.x + specialty.w + 8;
	addLabel("accent", Point(specialtyX, y - 1), ETextAlignment::TOPLEFT, hero.getSpecialtyNameTranslated(), pos.w - specialtyX);
	const int descriptionHeight = addText("text", Point(specialtyX, y + 18), pos.w - specialtyX, withoutHeader(hero.getSpecialtyDescriptionTranslated()), 3);
	y += std::max(SPECIALTY_ICON, 18 + descriptionHeight) + BLOCK_GAP;

	y = addItems(y, InkLobby::text("card.skills"), skillsOf(hero));
	y = addItems(y, InkLobby::text("card.spells"), spellsOf(hero));
	y = addItems(y, InkLobby::text("card.army"), armyOf(hero));
	pos.h = y - (ITEM_ROW - ITEM_ICON);
}

void InkCard::showFaction(const CFaction & faction)
{
	OBJECT_CONSTRUCTION;
	parts.clear();

	int y = 0;
	if(faction.town && !faction.town->clientInfo.townBackground.empty())
	{
		const Rect banner(0, 0, pos.w, BANNER_HEIGHT);
		if(auto image = ENGINE->renderHandler().loadImage(faction.town->clientInfo.townBackground, EImageBlitMode::OPAQUE))
			parts.push_back(std::make_shared<CCoverImage>(image, banner));
		addFrame(banner);
		y = banner.h + BLOCK_GAP;
	}
	addLabel("title", Point(0, y), ETextAlignment::TOPLEFT, faction.getNameTranslated(), pos.w);
	y += lineHeight(styleFont("title")) + 4;
	if(const int height = addText("text", Point(0, y), pos.w, withoutHeader(faction.getDescriptionTranslated()), 5))
		y += height + BLOCK_GAP;
	if(!faction.town)
	{
		pos.h = y;
		return;
	}

	addLine(y);
	y += BLOCK_GAP;
	addLabel("label", Point(0, y), ETextAlignment::TOPLEFT, InkLobby::text("card.creatures"));
	y += lineHeight(styleFont("label")) + 6;
	int count = 0;
	const int perRow = std::max(1, (pos.w + CREATURE_STEP - CREATURE_ICON) / CREATURE_STEP);
	for(const auto & level : faction.town->creatures)
	{
		if(level.empty())
			continue;
		const auto * creature = level.front().toCreature();
		const Rect icon(count % perRow * CREATURE_STEP, y + count / perRow * (CREATURE_ICON + 22), CREATURE_ICON, CREATURE_ICON);
		addIcon(parts, AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), icon);
		addFrame(icon);
		addLabel("label", Point(icon.center().x, icon.y + icon.h + 9), ETextAlignment::CENTER, creature->getNameSingularTranslated(), CREATURE_STEP);
		++count;
	}
	pos.h = y + (count + perRow - 1) / perRow * (CREATURE_ICON + 22);
}

void InkCard::showNote(const IconPainter & icon, const std::string & title, const std::string & subtitle, const std::string & text, int maxLines)
{
	OBJECT_CONSTRUCTION;
	parts.clear();

	const Rect area(0, 0, NOTE_ICON, NOTE_ICON);
	icon(parts, area);
	const int x = area.w + PORTRAIT_GAP;
	addLabel("title", Point(x, subtitle.empty() ? 9 : 0), ETextAlignment::TOPLEFT, title, pos.w - x);
	if(!subtitle.empty())
		addLabel("label", Point(x, 34), ETextAlignment::TOPLEFT, subtitle, pos.w - x);
	const int y = area.h + BLOCK_GAP;
	pos.h = y + addText("text", Point(0, y), pos.w, withoutHeader(text), maxLines);
}

void InkCard::showScene(const ImagePath & image, const std::string & title, const std::string & subtitle)
{
	OBJECT_CONSTRUCTION;
	parts.clear();

	const Rect scene(0, 0, pos.w, SCENE_HEIGHT);
	if(!image.empty())
		if(auto picture = ENGINE->renderHandler().loadImage(image, EImageBlitMode::OPAQUE))
			parts.push_back(std::make_shared<CCoverImage>(picture, scene));
	addFrame(scene);
	int y = scene.h + BLOCK_GAP;
	addLabel("title", Point(0, y), ETextAlignment::TOPLEFT, title, pos.w);
	y += lineHeight(styleFont("title")) + 4;
	addLabel("label", Point(0, y), ETextAlignment::TOPLEFT, subtitle, pos.w);
	pos.h = y + lineHeight(styleFont("label"));
}

InkCard::IconPainter InkCard::iconPainter(const AnimationPath & file, int frame)
{
	return [file, frame](Parts & parts, const Rect & area){ addIcon(parts, file, frame, area); };
}

InkCard::IconPainter InkCard::imagePainter(const JsonNode & image)
{
	return [path = ImagePath::fromJson(image)](Parts & parts, const Rect & area)
	{
		if(auto picture = ENGINE->renderHandler().loadImage(path, EImageBlitMode::COLORKEY))
			parts.push_back(std::make_shared<CCoverImage>(picture, area));
	};
}

void InkCard::showTeams(const std::string & title, const std::vector<std::pair<std::string, std::vector<PlayerColor>>> & teams)
{
	constexpr int ROW = 24;
	constexpr int SWATCH = 14;
	OBJECT_CONSTRUCTION;
	parts.clear();

	addLabel("title", Point(), ETextAlignment::TOPLEFT, title, pos.w);
	int y = lineHeight(styleFont("title")) + BLOCK_GAP;
	for(const auto & [name, players] : teams)
	{
		addLabel("label", Point(0, y + ROW / 2), ETextAlignment::CENTERLEFT, name);
		int x = ITEM_LABEL_WIDTH;
		for(const auto & player : players)
		{
			parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(x, y + (ROW - SWATCH) / 2, SWATCH, SWATCH), InkLobby::playerColor(player), styleColor("frame")));
			x += SWATCH + 6;
		}
		y += ROW;
	}
	pos.h = y;
}

// ---------------------------------------------------------------- 右键浮窗

InkCardPopup::InkCardPopup(int width, const std::function<void(InkCard &)> & fill)
	: CWindowObject(RCLICK_POPUP | SHADOW_DISABLED)
{
	OBJECT_CONSTRUCTION;
	paper = std::make_shared<InkPaper>(Point(width, width));
	card = std::make_shared<InkCard>(Point(POPUP_PADDING, POPUP_PADDING), width - POPUP_PADDING * 2);
	fill(*card);
	pos.w = width;
	pos.h = card->pos.h + POPUP_PADDING * 2;
	paper->resize(pos.dimensions());
	center(ENGINE->getCursorPosition());
	fitToScreen(CMessage::popupStyle().screenMargin(false));
}

// ---------------------------------------------------------------- 名册

class InkPicker::Cell : public CIntObject
{
	InkPicker & owner;
	const int index;
	InkCard::Parts parts;
	std::shared_ptr<TransparentFilledRectangle> mark;
	std::shared_ptr<CLabel> name;

public:
	Cell(InkPicker & owner, int index, const Rect & area, int iconSize)
		: CIntObject(LCLICK | DOUBLECLICK | SHOW_POPUP, area.topLeft())
		, owner(owner)
		, index(index)
	{
		pos.w = area.w;
		pos.h = area.h;
		OBJECT_CONSTRUCTION;
		const InkChoice & choice = owner.choices[index];
		const Rect icon((pos.w - iconSize) / 2, 0, iconSize, iconSize);
		choice.icon(parts, icon);
		if(!choice.blocked.empty())
		{
			parts.push_back(std::make_shared<TransparentFilledRectangle>(icon, ColorRGBA(12, 11, 10, 170)));
			parts.push_back(InkLobby::popupLabel("label", icon.center(), ETextAlignment::CENTER, choice.blocked, iconSize));
		}
		parts.push_back(std::make_shared<TransparentFilledRectangle>(icon, ColorRGBA(0, 0, 0, 0), styleColor("frame")));
		mark = std::make_shared<TransparentFilledRectangle>(icon.resize(2), ColorRGBA(0, 0, 0, 0), styleColor("accent"), 2);
		name = InkLobby::popupLabel("label", Point(pos.w / 2, iconSize + 12), ETextAlignment::CENTER, choice.name, pos.w);
		updateMark();
	}

	void updateMark()
	{
		const bool on = owner.picked.count(index);
		mark->setEnabled(on);
		name->color = styleColor(on ? "accent" : owner.choices[index].blocked.empty() ? "text" : "label");
	}

	void clickReleased(const Point & cursorPosition) override
	{
		owner.click(index);
	}

	void clickDouble(const Point & cursorPosition) override
	{
		// 多选时第二下松手照样算点一下，这里不管
		if(owner.multiple)
			return;
		owner.click(index);
		owner.choose();
	}

	void showPopupWindow(const Point & cursorPosition) override
	{
		owner.showPopup(index);
	}
};

InkPicker::InkPicker(const JsonNode & layout, const std::string & title, const std::string & subtitle, std::vector<InkChoice> choices, int selected, std::function<void(int)> onChoose)
	: InkPicker(layout, title, subtitle, std::move(choices), std::set<int>{selected}, false, [onChoose = std::move(onChoose)](const std::set<int> & picked){ onChoose(*picked.begin()); })
{
}

InkPicker::InkPicker(const JsonNode & layout, const std::string & title, const std::string & subtitle, std::vector<InkChoice> choices, std::set<int> picked, std::function<void(const std::set<int> &)> onChoose)
	: InkPicker(layout, title, subtitle, std::move(choices), std::move(picked), true, std::move(onChoose))
{
}

InkPicker::InkPicker(const JsonNode & layout, const std::string & title, const std::string & subtitle, std::vector<InkChoice> choicesList, std::set<int> pickedList, bool multiple, std::function<void(const std::set<int> &)> onChoose)
	: CWindowObject(SHADOW_DISABLED)
	, layout(layout)
	, choices(std::move(choicesList))
	, onChoose(std::move(onChoose))
	, multiple(multiple)
	, current(pickedList.empty() ? 0 : *pickedList.begin())
	, picked(std::move(pickedList))
{
	OBJECT_CONSTRUCTION;
	addUsedEvents(LCLICK);
	pos.w = static_cast<int>(layout["w"].Integer());
	pos.h = static_cast<int>(layout["h"].Integer());
	paper = std::make_shared<InkPaper>(pos.dimensions());
	for(int i = 0; i < static_cast<int>(choices.size()); ++i)
		shown.push_back(i);

	const auto titleLabel = InkLobby::popupLabel("title", WidgetLayout::point(layout["title"], Point()), ETextAlignment::TOPLEFT, title);
	widgets.push_back(titleLabel);
	widgets.push_back(InkLobby::popupLabel("label", WidgetLayout::point(layout["title"], Point()) + Point(static_cast<int>(titleLabel->getWidth()) + 14, 11), ETextAlignment::TOPLEFT, subtitle));
	hint = InkLobby::popupLabel("hint", WidgetLayout::point(layout["hint"], Point()), ETextAlignment::CENTERLEFT, "");
	widgets.push_back(InkLobby::popupButton("close", WidgetLayout::point(layout["close"], Point()), [this](){ close(); }, EShortcut::NONE));
	widgets.push_back(InkLobby::popupButton("cancel", WidgetLayout::point(layout["cancel"], Point()), [this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	buttonOk = InkLobby::popupButton(multiple ? "confirm" : "ok", WidgetLayout::point(layout["ok"], Point()), [this](){ choose(); }, EShortcut::GLOBAL_ACCEPT);

	const int columns = static_cast<int>(layout["grid"]["columns"].Integer());
	const int rows = (static_cast<int>(choices.size()) + columns - 1) / columns;
	if(rows > static_cast<int>(layout["grid"]["rows"].Integer()))
	{
		addSlider(rows);
		search = std::make_shared<InkConnectInput>(layout["search"]);
		search->removeFocus();
		search->setCallback([this](const std::string & text){ filter(text); });
	}

	buildCells();
	showCurrent();
	center();
}

void InkPicker::addSlider(int rows)
{
	const JsonNode & grid = layout["grid"];
	const int visible = static_cast<int>(grid["rows"].Integer());
	const JsonNode & node = layout["slider"];
	const Point at = WidgetLayout::point(node, Point());
	const Point gridAt = WidgetLayout::point(grid, Point());
	const int start = std::clamp(current / static_cast<int>(grid["columns"].Integer()) - visible / 2, 0, rows - visible);
	slider = std::make_shared<CSlider>(at, static_cast<int>(node["length"].Integer()), [this](int)
	{
		if(slider)
		{
			buildCells();
			redraw();
		}
	}, visible, rows, start, Orientation::VERTICAL, CSlider::BLUE);
	WidgetLayout::applySliderSkin(slider, node["skin"]);
	slider->setPanningStep(static_cast<int>(grid["stepY"].Integer()));
	slider->setScrollBounds(Rect(gridAt.x - at.x, 0, at.x - gridAt.x + slider->pos.w, slider->pos.h));
}

void InkPicker::buildCells()
{
	OBJECT_CONSTRUCTION;
	cells.clear();
	const JsonNode & grid = layout["grid"];
	const Point origin = WidgetLayout::point(grid, Point());
	const Point step(static_cast<int>(grid["stepX"].Integer()), static_cast<int>(grid["stepY"].Integer()));
	const int columns = static_cast<int>(grid["columns"].Integer());
	const int first = (slider ? slider->getValue() : 0) * columns;
	const int last = std::min<int>(static_cast<int>(shown.size()), first + columns * static_cast<int>(grid["rows"].Integer()));
	for(int i = first; i < last; ++i)
	{
		const int place = i - first;
		cells.push_back(std::make_shared<Cell>(*this, shown[i], Rect(origin + Point(place % columns * step.x, place / columns * step.y), step), static_cast<int>(grid["icon"].Integer())));
	}
}

void InkPicker::filter(const std::string & text)
{
	shown.clear();
	for(int i = 0; i < static_cast<int>(choices.size()); ++i)
		if(text.empty() || boost::algorithm::icontains(choices[i].name, text))
			shown.push_back(i);
	const int columns = static_cast<int>(layout["grid"]["columns"].Integer());
	slider->setAmount((static_cast<int>(shown.size()) + columns - 1) / columns);
	slider->setValue(0, false);
	buildCells();
	redraw();
}

void InkPicker::click(int index)
{
	current = index;
	if(!multiple)
		picked = {index};
	else if(!picked.erase(index))
		picked.insert(index);
	for(const auto & cell : cells)
		cell->updateMark();
	showCurrent();
	redraw();
}

void InkPicker::showCurrent()
{
	OBJECT_CONSTRUCTION;
	hint->setText(multiple ? InkLobby::format("pick.hintMany", {std::to_string(picked.size())}) : InkLobby::text("pick.hint"));
	if(choices.empty())
		return;
	const Rect area = WidgetLayout::rect(layout["card"], Rect());
	card = std::make_shared<InkCard>(area.topLeft(), area.w);
	choices[current].card(*card);
	buttonOk->block(!multiple && !choices[current].blocked.empty());
}

void InkPicker::choose()
{
	if(!multiple && !choices[current].blocked.empty())
		return;
	// 选定会让大厅整页刷新，先关窗再报
	const auto callback = onChoose;
	const auto result = picked;
	close();
	callback(result);
}

void InkPicker::showPopup(int index) const
{
	if(choices[index].popup)
		choices[index].popup();
	else
		ENGINE->windows().createAndPushWindow<InkCardPopup>(HERO_POPUP_WIDTH, choices[index].card);
}

void InkPicker::notFocusedClick()
{
	close();
}
