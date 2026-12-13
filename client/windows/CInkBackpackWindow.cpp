/*
 * CInkBackpackWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkBackpackWindow.h"

#include "InkTownWidgets.h"
#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponentHolder.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../adventureMap/InkHud.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/artifact/ArtifactUtils.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/artifact/CArtifactInstance.h"
#include "../../lib/entities/artifact/EArtifactClass.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/networkPacks/ArtifactLocation.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

namespace
{
constexpr int CATEGORY_COUNT = 10; ///< 全部 + 九类
constexpr int GRADE_COUNT = 5;     ///< 凡器、灵器、宝器、仙器、奇物（特殊）

/// 储物袋水墨布局：gameWindows.json "backpack"."ink"（概念图 04，整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["backpack"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkBag." + key);
}

/// 文字条目里的 %s / %d 依次填（MetaString 规则：两类各按出现顺序）
std::string format(const std::string & key, const std::vector<std::string> & strings, const std::vector<int> & numbers = {})
{
	MetaString text = MetaString::createFromTextID("vcmi.inkBag." + key);
	for(const auto & s : strings)
		text.replaceRawString(s);
	for(int n : numbers)
		text.replaceNumber(n);
	return text.toString(&GAME->translator());
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, ETextAlignment alignment = ETextAlignment::TOPLEFT,
	EFonts fallback = FONT_SMALL, const Point & offset = Point(), const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(node.Integer()) : fallback;
}

int textWidth(EFonts font, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
}

std::string thousands(int value)
{
	std::string digits = std::to_string(std::abs(value));
	for(int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
		digits.insert(i, ",");
	return digits;
}

/// 品级：凡器 0、灵器 1、宝器 2、仙器 3、奇物（特殊）4
int gradeOf(const CArtifact * type)
{
	switch(type->aClass)
	{
		case EArtifactClass::ART_TREASURE: return 0;
		case EArtifactClass::ART_MINOR: return 1;
		case EArtifactClass::ART_MAJOR: return 2;
		case EArtifactClass::ART_RELIC: return 3;
		default: return 4;
	}
}

/// 能穿的第一个身上槽（不算储物袋）；穿不了返回 PRE_FIRST
ArtifactPosition firstWornSlot(const CArtifact * type)
{
	const auto & possible = type->getPossibleSlots();
	const auto it = possible.find(ArtBearer::HERO);
	if(it == possible.end())
		return ArtifactPosition::PRE_FIRST;
	for(const auto & slot : it->second)
		if(ArtifactUtils::isSlotEquipment(slot))
			return slot;
	return ArtifactPosition::PRE_FIRST;
}

/// 分类：1 兵刃、2 副器、3 冠、4 衣披、5 履、6 佩、7 戒、8 杂佩、9 杂物（器械、法术书、卷轴等不穿在九槽与杂佩的）
int categoryOf(const CArtifact * type)
{
	switch(firstWornSlot(type).num)
	{
		case ArtifactPosition::RIGHT_HAND: return 1;
		case ArtifactPosition::LEFT_HAND: return 2;
		case ArtifactPosition::HEAD: return 3;
		case ArtifactPosition::TORSO:
		case ArtifactPosition::SHOULDERS: return 4;
		case ArtifactPosition::FEET: return 5;
		case ArtifactPosition::NECK: return 6;
		case ArtifactPosition::RIGHT_RING:
		case ArtifactPosition::LEFT_RING: return 7;
		case ArtifactPosition::MISC1:
		case ArtifactPosition::MISC2:
		case ArtifactPosition::MISC3:
		case ArtifactPosition::MISC4:
		case ArtifactPosition::MISC5: return 8;
		default: return 9;
	}
}

/// 部位名：身上槽编号（0～18）各有一字词，穿不了的叫“杂物”
std::string slotName(ArtifactPosition slot)
{
	if(slot.num >= 0 && slot.num < ArtifactPosition::BACKPACK_START)
		return inkText("slot." + std::to_string(slot.num));
	return inkText("slot.none");
}

std::shared_ptr<IImage> artifactIcon(const CArtifact * type)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("artifact"), type->getIconIndex(), 0, EImageBlitMode::COLORKEY);
}

/// 法器格右键：原版法宝说明
void popupArtifact(CComponentHolder & place, const Point & cursor)
{
	place.LRClickableAreaWTextComp::showPopupWindow(cursor);
}
}

bool CInkBackpackWindow::open(const CGHeroInstance * hero)
{
	if(!hero || !inkLayout().isStruct())
		return false;
	ENGINE->windows().createAndPushWindow<CInkBackpackWindow>(hero);
	return true;
}

CInkBackpackWindow::CInkBackpackWindow(const CGHeroInstance * hero)
	: CWindowObject(PLAYER_COLORED, ImagePath::fromJson(inkLayout()["background"]))
	, hero(hero)
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(inkText("back")),
		[this](){ close(); }, EShortcut::GLOBAL_RETURN));
	build();
}

CInkBackpackWindow::~CInkBackpackWindow()
{
	*alive = false;
}

void CInkBackpackWindow::updateArtifacts()
{
	build();
}

std::function<void()> CInkBackpackWindow::selecting(std::function<void()> change)
{
	std::weak_ptr<bool> token = alive;
	return [this, token, change]()
	{
		if(auto live = token.lock(); live && *live)
		{
			change();
			build();
		}
	};
}

void CInkBackpackWindow::build()
{
	OBJECT_CONSTRUCTION;
	mainButton.reset();
	parts.clear();

	// 选中的格空了（法宝被移走）就改选当前筛出的第一件，没有再找身上第一件
	if(!selectedArtifact())
	{
		selected = ArtifactPosition::PRE_FIRST;
		const auto list = filtered();
		if(!list.empty())
			selected = list.front();
	}
	const int perPage = number(inkLayout()["grid"]["columns"], 8) * number(inkLayout()["grid"]["rows"], 6);
	const int pages = std::max(1, (static_cast<int>(filtered().size()) + perPage - 1) / perPage);
	page = std::clamp(page, 0, pages - 1);

	buildHero();
	buildWorn();
	buildFilters();
	buildGrid();
	buildDetail();
	redraw();
}

std::vector<ArtifactPosition> CInkBackpackWindow::filtered() const
{
	std::vector<ArtifactPosition> result;
	for(size_t i = 0; i < hero->artifactsInBackpack.size(); ++i)
	{
		const ArtifactPosition slot(ArtifactPosition::BACKPACK_START + static_cast<int>(i));
		const auto * art = hero->getArt(slot);
		if(!art)
			continue;
		if(category != 0 && categoryOf(art->getType()) != category)
			continue;
		if(grade >= 0 && gradeOf(art->getType()) != grade)
			continue;
		result.push_back(slot);
	}
	return result;
}

const CArtifactInstance * CInkBackpackWindow::selectedArtifact() const
{
	if(selected == ArtifactPosition::PRE_FIRST)
		return nullptr;
	return hero->getArt(selected);
}

ArtifactPosition CInkBackpackWindow::equipTarget(const CArtifactInstance * art) const
{
	const auto & possible = art->getType()->getPossibleSlots();
	const auto it = possible.find(ArtBearer::HERO);
	if(it == possible.end())
		return ArtifactPosition::PRE_FIRST;
	const auto & unmovable = ArtifactUtils::unmovableSlots();
	ArtifactPosition swapSlot = ArtifactPosition::PRE_FIRST;
	for(const auto & slot : it->second)
	{
		if(!ArtifactUtils::isSlotEquipment(slot) || std::find(unmovable.begin(), unmovable.end(), slot) != unmovable.end())
			continue;
		if(!art->canBePutAt(hero, slot, true))
			continue;
		if(hero->isPositionFree(slot))
			return slot;
		const auto * info = hero->getSlot(slot);
		if(swapSlot == ArtifactPosition::PRE_FIRST && info && !info->locked)
			swapSlot = slot;
	}
	return swapSlot;
}

/// 左栏修士："prev"、"next"{x,y,image}（上一位 / 下一位）、"heroIndex"（切换修士 1 / N）、"face"{"x","y","size","faceDir","under","ring"}、
/// "name"、"line"（流派　境界　·　武力 体魄）、"figure"{"x","y","default","classes"{职业: 图}}、"overlay"{"x","y","image"}（环与格，压在立绘上）
void CInkBackpackWindow::buildHero()
{
	const JsonNode & layout = inkLayout();
	const int heroCount = GAME->interface()->cb->howManyHeroes(false);
	int index = 0;
	for(int i = 0; i < heroCount; ++i)
		if(GAME->interface()->cb->getHeroBySerial(i, false) == hero)
			index = i;
	for(const char * key : {"prev", "next"})
	{
		const JsonNode & node = layout[key];
		const int delta = std::string(key) == "prev" ? -1 : 1;
		auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(node["image"]), CButton::tooltip(inkText(key)),
			selecting([this, delta](){ switchHero(delta); }), delta < 0 ? EShortcut::MOVE_LEFT : EShortcut::MOVE_RIGHT);
		button->block(heroCount < 2);
		parts.push_back(button);
	}
	parts.push_back(label(layout["heroIndex"], format("heroIndex", {}, {index + 1, heroCount})));

	// 立绘（按职业）与环格层
	const JsonNode & figure = layout["figure"];
	const std::string classKey = hero->getHeroClass()->getJsonKey();
	const std::string shortKey = classKey.substr(classKey.find(':') + 1);
	const JsonNode & classes = figure["classes"];
	const JsonNode & chosen = !classes[classKey].isNull() ? classes[classKey] : (!classes[shortKey].isNull() ? classes[shortKey] : figure["default"]);
	if(chosen.isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(chosen), WidgetLayout::point(figure, Point())));
	if(auto overlay = InkHud::Sprite::read(layout["overlay"]).create())
		parts.push_back(overlay);

	// 圆头像、名字、一行概况
	const JsonNode & face = layout["face"];
	const int size = number(face["size"], 53);
	const Point faceAt = WidgetLayout::point(face, Point());
	if(auto under = InkHud::Sprite::read(face["under"]).create())
		parts.push_back(under);
	if(auto round = InkHud::loadRoundFace(face["faceDir"].String(), hero))
		parts.push_back(std::make_shared<CCoverImage>(round, Rect(faceAt, Point(size, size))));
	else
	{
		const int inner = size * 82 / 100;
		parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY),
			Rect(faceAt + Point((size - inner) / 2, (size - inner) / 2), Point(inner, inner)), true));
	}
	if(auto ring = InkHud::Sprite::read(face["ring"]).create())
		parts.push_back(ring);
	parts.push_back(label(layout["name"], GAME->translator().translate(hero->getNameTextID()), ETextAlignment::TOPLEFT, FONT_BIG));
	parts.push_back(label(layout["line"], format("line", {InkHud::heroSchoolText(hero), InkHud::heroRealmText(hero)},
		{hero->getPrimSkillLevel(PrimarySkill::ATTACK), hero->getPrimSkillLevel(PrimarySkill::DEFENSE)})));
}

/// 身上的法宝："worn"{"slots"[{"slot","x","y"}]（图标左上角）,"selected"{"image","x","y"}（选中环，x、y 相对图标左上角）,
/// "target"{"image","x","y"}（储物袋里选中那件将穿到的槽）,"targetText"{"split","left"/"right"{"dx","dy","w","font","color","alignment"}}（将换下 / 将穿上 + 旧名）}
void CInkBackpackWindow::buildWorn()
{
	const JsonNode & worn = inkLayout()["worn"];
	const auto * picked = selectedArtifact();
	const ArtifactPosition target = picked && ArtifactUtils::isSlotBackpack(selected) ? equipTarget(picked) : ArtifactPosition::PRE_FIRST;
	std::weak_ptr<bool> token = alive;
	for(const JsonNode & entry : worn["slots"].Vector())
	{
		const ArtifactPosition slot(static_cast<int>(entry["slot"].Integer()));
		const Point at = WidgetLayout::point(entry, Point());
		const auto * art = hero->getArt(slot);
		if(slot == selected && art)
			if(auto ring = InkHud::Sprite::read(worn["selected"]).create(at))
				parts.push_back(ring);
		if(slot == target)
		{
			if(auto ring = InkHud::Sprite::read(worn["target"]).create(at))
				parts.push_back(ring);
			// 左列的环字写在右边、右列的写在左边："targetText"{"split"（分界 x）,"left"{…},"right"{…}}
			const JsonNode & textSide = worn["targetText"];
			const JsonNode & text = at.x < number(textSide["split"], 140) ? textSide["left"] : textSide["right"];
			const std::string line = art ? format("targetSwap", {art->getType()->getNameTranslated()}) : inkText("targetEquip");
			parts.push_back(std::make_shared<CTextBox>(line, Rect(at + Point(number(text["dx"]), number(text["dy"])), Point(number(text["w"], 60), 40)), 0,
				WidgetLayout::font(text["font"], FONT_TINY), WidgetLayout::alignment(text["alignment"], ETextAlignment::TOPRIGHT), WidgetLayout::color(text["color"], Colors::WHITE)));
		}
		auto place = std::make_shared<CArtPlace>(at, art ? art->getTypeId() : ArtifactID(ArtifactID::NONE));
		place->slot = slot;
		if(art)
		{
			place->setShowPopupCallback(popupArtifact);
			place->setClickPressedCallback([this, token, slot](CComponentHolder &, const Point &)
			{
				ENGINE->dispatchMainThread([this, token, slot]()
				{
					if(auto live = token.lock(); live && *live)
					{
						selected = slot;
						build();
					}
				});
			});
		}
		parts.push_back(place);
	}
}

/// 品级与分类："grades"{"chips"[5]{"x","w"},"y","h","selected"{"image","x","y"}（相对页签左上角，下同）,"selectedNarrow"（四品用）,"label"{"dy","font","color","selectedColor"}}（全部 + 四品）；
/// "categories"{"x","y","step","w","h","selected"{"image","x","y"},"label"{"dx"?,"dy","font","color","rowColors"?,"selectedColor"},"count"{"dx"?,"dy","gap","font","color","rowColors"?,"selectedColor"}}（给了 dx 各按固定 x，否则合起来居中）
void CInkBackpackWindow::buildFilters()
{
	const JsonNode & grades = inkLayout()["grades"];
	const auto & chips = grades["chips"].Vector();
	for(int i = 0; i < static_cast<int>(chips.size()) && i < 5; ++i)
	{
		const int value = i - 1;
		const bool on = value == grade;
		const Rect area(number(chips[i]["x"]), number(grades["y"]), number(chips[i]["w"], 40), number(grades["h"], 19));
		// 全部那枚宽、四品窄："selectedNarrow" 给了时四品用它
		const JsonNode & markNode = i > 0 && !grades["selectedNarrow"].isNull() ? grades["selectedNarrow"] : grades["selected"];
		if(on)
			if(auto mark = InkHud::Sprite::read(markNode).create(area.topLeft()))
				parts.push_back(mark);
		const JsonNode & text = grades["label"];
		parts.push_back(std::make_shared<CLabel>(area.x + area.w / 2, area.y + number(text["dy"]), WidgetLayout::font(text["font"], FONT_SMALL), ETextAlignment::TOPCENTER,
			WidgetLayout::color(on ? text["selectedColor"] : text["color"], Colors::WHITE), value < 0 ? inkText("grade.all") : inkText("grade." + std::to_string(value))));
		parts.push_back(std::make_shared<CInkHotspot>(area, selecting([this, value](){ grade = value; page = 0; selected = ArtifactPosition::PRE_FIRST; })));
	}

	// 各类件数（不受品级筛选影响）
	std::array<int, CATEGORY_COUNT> counts{};
	for(size_t i = 0; i < hero->artifactsInBackpack.size(); ++i)
		if(const auto * art = hero->getArt(ArtifactPosition(ArtifactPosition::BACKPACK_START + static_cast<int>(i))))
		{
			counts[0]++;
			counts[categoryOf(art->getType())]++;
		}
	const JsonNode & cats = inkLayout()["categories"];
	const JsonNode & catLabel = cats["label"];
	const JsonNode & catCount = cats["count"];
	const EFonts labelFont = WidgetLayout::font(catLabel["font"], FONT_MEDIUM);
	const EFonts countFont = WidgetLayout::font(catCount["font"], FONT_TINY);
	for(int i = 0; i < CATEGORY_COUNT; ++i)
	{
		const bool on = i == category;
		const Rect area(number(cats["x"]), number(cats["y"]) + number(cats["step"]) * i, number(cats["w"], 73), number(cats["h"], 33));
		if(on)
			if(auto mark = InkHud::Sprite::read(cats["selected"]).create(area.topLeft()))
				parts.push_back(mark);
		const std::string name = inkText("category." + std::to_string(i));
		const std::string count = std::to_string(counts[i]);
		const int gap = number(catCount["gap"], 3);
		const int total = textWidth(labelFont, name) + gap + textWidth(countFont, count);
		const int centered = area.x + (area.w - total) / 2;
		const int nameX = catLabel["dx"].isNumber() ? area.x + number(catLabel["dx"]) : centered;
		const int countX = catCount["dx"].isNumber() ? std::max(area.x + number(catCount["dx"]), nameX + textWidth(labelFont, name) + gap) : centered + total - textWidth(countFont, count);
		// 宣纸上深下浅："rowColors" 给了时按行取未选中的字色（顶上几行用浅字）
		const auto rowColor = [i](const JsonNode & node) -> const JsonNode &
		{
			const auto & rows = node["rowColors"].Vector();
			return i < static_cast<int>(rows.size()) && !rows[i].isNull() ? rows[i] : node["color"];
		};
		parts.push_back(std::make_shared<CLabel>(nameX, area.y + number(catLabel["dy"]), labelFont, ETextAlignment::TOPLEFT,
			WidgetLayout::color(on ? catLabel["selectedColor"] : rowColor(catLabel), Colors::WHITE), name));
		parts.push_back(std::make_shared<CLabel>(countX, area.y + number(catCount["dy"]), countFont, ETextAlignment::TOPLEFT,
			WidgetLayout::color(on ? catCount["selectedColor"] : rowColor(catCount), Colors::WHITE), count));
		parts.push_back(std::make_shared<CInkHotspot>(area, selecting([this, i](){ category = i; page = 0; selected = ArtifactPosition::PRE_FIRST; })));
	}
}

/// 格子："grid"{"x","y","stepX","stepY","columns","rows","tile","frames"[5 品级格底],"selected"{"image","x","y"}（相对格左上角）,"icon"{"dx","dy"},
/// "name"{"dy","textDy","w","back","font","colors"[5]}}；"capacity"（格子 已用 / 容量）、"pagePrev"、"pageNext"{x,y,image}、"pageLabel"（中心）、
/// "sorts"[3]{x,y,image}（按售价 / 按部位 / 按品级排）、"empty"（这一类没有法宝时的一句）
void CInkBackpackWindow::buildGrid()
{
	const JsonNode & layout = inkLayout();
	const JsonNode & grid = layout["grid"];
	const int columns = number(grid["columns"], 8);
	const int perPage = columns * number(grid["rows"], 6);
	const auto list = filtered();
	const int pages = std::max(1, (static_cast<int>(list.size()) + perPage - 1) / perPage);
	const JsonNode & nameNode = grid["name"];
	const EFonts nameFont = WidgetLayout::font(nameNode["font"], FONT_TINY);
	const int nameWidth = number(nameNode["w"], 49);
	std::weak_ptr<bool> token = alive;
	for(int i = 0; i < perPage && page * perPage + i < static_cast<int>(list.size()); ++i)
	{
		const ArtifactPosition slot = list[page * perPage + i];
		const auto * art = hero->getArt(slot);
		const int g = gradeOf(art->getType());
		const Point at(number(grid["x"]) + number(grid["stepX"]) * (i % columns), number(grid["y"]) + number(grid["stepY"]) * (i / columns));
		const auto & frames = grid["frames"].Vector();
		if(g < static_cast<int>(frames.size()) && frames[g].isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[g]), at));
		auto place = std::make_shared<CArtPlace>(at + Point(number(grid["icon"]["dx"]), number(grid["icon"]["dy"])), art->getTypeId());
		place->slot = slot;
		place->setShowPopupCallback(popupArtifact);
		place->setClickPressedCallback([this, token, slot](CComponentHolder &, const Point &)
		{
			ENGINE->dispatchMainThread([this, token, slot]()
			{
				if(auto live = token.lock(); live && *live)
				{
					selected = slot;
					build();
				}
			});
		});
		parts.push_back(place);
		if(slot == selected)
			if(auto mark = InkHud::Sprite::read(grid["selected"]).create(at))
				parts.push_back(mark);
		// 格下名牌：名字太长时按字宽截掉尾巴
		const int nameY = at.y + number(nameNode["dy"]);
		const int nameX = at.x + number(grid["tile"], 46) / 2;
		if(!nameNode["back"].isNull())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(nameNode["back"]), Point(nameX - nameWidth / 2, nameY)));
		std::string name = art->getType()->getNameTranslated();
		parts.push_back(std::make_shared<CLabel>(nameX, nameY + number(nameNode["textDy"], 1), nameFont, ETextAlignment::TOPCENTER,
			WidgetLayout::color(g < static_cast<int>(nameNode["colors"].Vector().size()) ? nameNode["colors"].Vector()[g] : JsonNode(), Colors::WHITE), name, nameWidth - 2));
	}
	if(list.empty())
		parts.push_back(label(layout["empty"], inkText("empty"), ETextAlignment::TOPCENTER));

	// 格数、翻页、整理
	const int used = static_cast<int>(hero->artifactsInBackpack.size());
	const int cap = LIBRARY->engineSettings()->getInteger(EGameSettings::HEROES_BACKPACK_CAP);
	parts.push_back(label(layout["capacity"], cap > 0 ? format("capacity", {}, {used, cap}) : format("capacityFree", {}, {used})));
	for(const char * key : {"pagePrev", "pageNext"})
	{
		const JsonNode & node = layout[key];
		const int delta = std::string(key) == "pagePrev" ? -1 : 1;
		auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(node["image"]), CButton::tooltip(inkText(key)),
			selecting([this, delta](){ page += delta; }));
		button->block(delta < 0 ? page <= 0 : page >= pages - 1);
		parts.push_back(button);
	}
	parts.push_back(label(layout["pageLabel"], format("pageLabel", {}, {page + 1, pages}), ETextAlignment::TOPCENTER));
	const auto & sorts = layout["sorts"].Vector();
	const std::array<std::string, 3> sortKeys = {"sortCost", "sortSlot", "sortClass"};
	for(int i = 0; i < static_cast<int>(sorts.size()) && i < 3; ++i)
	{
		const ObjectInstanceID id = hero->id;
		auto button = std::make_shared<CButton>(WidgetLayout::point(sorts[i], Point()), AnimationPath::fromJson(sorts[i]["image"]), CButton::tooltip(inkText(sortKeys[i])),
			[i, id]()
			{
				if(i == 0)
					GAME->interface()->cb->sortBackpackArtifactsByCost(id);
				else if(i == 1)
					GAME->interface()->cb->sortBackpackArtifactsBySlot(id);
				else
					GAME->interface()->cb->sortBackpackArtifactsByClass(id);
			});
		button->block(used < 2);
		parts.push_back(button);
	}
}

/// 右栏详情："detail"{
///  "tag"（部位 · 品级）、"name"{x,y,font,"colors"[5]}、"set"{"x","y","image","dx","dy","font","color"}（所属套装 已有 / 共几件，底图在字下）、
///  "icon"{"x","y","size"}、"stats"{"x"[4](格左),"w","y","labelDy","valueDy","font","color","valueFont","valueColor","gradeColors"[5]}、
///  "effect"{"x","y","w","h","labelW","labelFont","labelColor","font","color"}、
///  "setRow"{"x","y","font","color","noneColor","hintRight","hintColor","label"{"x","w","dy","font","color"}}、"partsRow"{"x","y","size","step","namesX","font","color","ownedColor"}、
///  "compare"{"x","y","font","color","arrowColor","gradeFont","gradeColors"[5],"gradeY","upColor","downColor"}、
///  "flavor"{"x","y","w","h","font","color"}、"actions"[3]{x,y,image}（拆解 / 合炼 / 丢弃）、
///  "main"{"x","y","image","font","color"}、"mainNote"{"x"(中心),"y","font","color"}、"none"（什么都没选时的一句）}
void CInkBackpackWindow::buildDetail()
{
	const JsonNode & d = inkLayout()["detail"];
	const auto * art = selectedArtifact();
	const auto & actions = d["actions"].Vector();
	const JsonNode & mainNode = d["main"];
	mainButton = std::make_shared<CButton>(WidgetLayout::point(mainNode, Point()), AnimationPath::fromJson(mainNode["image"]), CButton::tooltip(inkText("main.equip")),
		[this](){ equipOrRemove(); }, EShortcut::GLOBAL_ACCEPT);
	parts.push_back(mainButton);
	if(!art)
	{
		mainButton->setTextOverlay(inkText("main.equip"), WidgetLayout::font(mainNode["font"], FONT_BIG), WidgetLayout::color(mainNode["color"], Colors::WHITE));
		mainButton->block(true);
		parts.push_back(label(d["none"], inkText("none")));
		for(int i = 0; i < static_cast<int>(actions.size()) && i < 3; ++i)
		{
			auto button = std::make_shared<CButton>(WidgetLayout::point(actions[i], Point()), AnimationPath::fromJson(actions[i]["image"]), CButton::tooltip(), [](){});
			button->block(true);
			parts.push_back(button);
		}
		return;
	}

	const CArtifact * type = art->getType();
	const int g = gradeOf(type);
	const bool worn = ArtifactUtils::isSlotEquipment(selected);
	const ArtifactPosition home = worn ? selected : firstWornSlot(type);
	const std::string gradeName = inkText("grade." + std::to_string(g));

	parts.push_back(label(d["tag"], format("tag", {slotName(home), gradeName})));
	const JsonNode & nameNode = d["name"];
	parts.push_back(label(nameNode, type->getNameTranslated(), ETextAlignment::TOPLEFT, FONT_BIG, Point(),
		g < static_cast<int>(nameNode["colors"].Vector().size()) ? nameNode["colors"].Vector()[g] : JsonNode()));

	// 所属套装（合成法宝）：已有几件 / 共几件
	const CArtifact * setType = type->isCombined() ? type : (type->getPartOf().empty() ? nullptr : *type->getPartOf().begin());
	int owned = 0;
	int total = 0;
	if(setType)
	{
		for(const auto * part : setType->getConstituents())
		{
			total++;
			if(hero->hasArt(part->getId()) || type->isCombined())
				owned++;
		}
		const JsonNode & setNode = d["set"];
		if(auto back = InkHud::Sprite::read(setNode).create())
			parts.push_back(back);
		parts.push_back(label(setNode, format("setTag", {setType->getNameTranslated()}, {owned, total}), ETextAlignment::TOPLEFT, FONT_TINY,
			Point(number(setNode["dx"]), number(setNode["dy"]))));
	}

	const JsonNode & iconNode = d["icon"];
	const int iconSize = number(iconNode["size"], 69);
	parts.push_back(std::make_shared<CCoverImage>(artifactIcon(type), Rect(WidgetLayout::point(iconNode, Point()), Point(iconSize, iconSize))));

	// 四格：部位、品级、套装、售价
	const JsonNode & stats = d["stats"];
	const std::array<std::string, 4> statLabels = {inkText("stat.slot"), inkText("stat.grade"), inkText("stat.set"), inkText("stat.price")};
	const std::array<std::string, 4> statValues = {slotName(home), gradeName, setType ? std::to_string(owned) + "/" + std::to_string(total) : inkText("stat.noSet"),
		thousands(static_cast<int>(type->getPrice()))};
	for(int i = 0; i < 4 && i < static_cast<int>(stats["x"].Vector().size()); ++i)
	{
		const int cx = static_cast<int>(stats["x"].Vector()[i].Integer()) + number(stats["w"], 65) / 2;
		const int y = number(stats["y"]);
		parts.push_back(std::make_shared<CLabel>(cx, y + number(stats["labelDy"]), WidgetLayout::font(stats["font"], FONT_TINY), ETextAlignment::TOPCENTER,
			WidgetLayout::color(stats["color"], Colors::WHITE), statLabels[i]));
		const JsonNode & valueColor = i == 1 && g < static_cast<int>(stats["gradeColors"].Vector().size()) ? stats["gradeColors"].Vector()[g] : stats["valueColor"];
		parts.push_back(std::make_shared<CLabel>(cx, y + number(stats["valueDy"]), WidgetLayout::font(stats["valueFont"], FONT_SMALL), ETextAlignment::TOPCENTER,
			WidgetLayout::color(valueColor, Colors::WHITE), statValues[i]));
	}

	// 功效（原版说明）
	const JsonNode & effect = d["effect"];
	const Point effectAt = WidgetLayout::point(effect, Point());
	const int labelW = number(effect["labelW"], 40);
	parts.push_back(std::make_shared<CLabel>(effectAt.x + labelW / 2, effectAt.y, WidgetLayout::font(effect["labelFont"], FONT_SMALL), ETextAlignment::TOPCENTER,
		WidgetLayout::color(effect["labelColor"], Colors::WHITE), inkText("effect")));
	// 本模组的说明首行是“{名字}”再空一行，详情题头已有名字，去掉；放不下的行直接截掉，不出滚动条
	std::string description = type->getDescriptionTranslated();
	if(boost::starts_with(description, "{"))
	{
		const size_t end = description.find('}');
		if(end != std::string::npos && (end + 1 >= description.size() || description[end + 1] == '\n'))
		{
			description.erase(0, end + 1);
			boost::trim_left(description);
		}
	}
	parts.push_back(std::make_shared<CMultiLineLabel>(Rect(effectAt.x + labelW, effectAt.y, number(effect["w"], 220) - labelW, number(effect["h"], 46)),
		WidgetLayout::font(effect["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(effect["color"], Colors::WHITE), description));

	// 套装行与各件
	const auto assembly = ArtifactUtils::assemblyPossibilities(hero, art->getTypeId(), worn);
	const JsonNode & row = d["setRow"];
	if(const JsonNode & rowLabel = row["label"]; !rowLabel.isNull())
		parts.push_back(std::make_shared<CLabel>(number(rowLabel["x"]) + number(rowLabel["w"], 30) / 2, number(row["y"]) + number(rowLabel["dy"]), WidgetLayout::font(rowLabel["font"], FONT_SMALL),
			ETextAlignment::TOPCENTER, WidgetLayout::color(rowLabel["color"], Colors::WHITE), inkText("stat.set")));
	if(!setType)
		parts.push_back(label(row, inkText("setNone"), ETextAlignment::TOPLEFT, FONT_SMALL, Point(), row["noneColor"]));
	else
	{
		const std::string done = owned >= total ? format("setDone", {WidgetLayout::chineseNumber(total)}) : format("setMissing", {WidgetLayout::chineseNumber(total - owned)});
		parts.push_back(label(row, format("setRow", {setType->getNameTranslated(), done})));
		if(!assembly.empty())
			parts.push_back(std::make_shared<CLabel>(number(row["hintRight"]), number(row["y"]), WidgetLayout::font(row["font"], FONT_SMALL), ETextAlignment::TOPRIGHT,
				WidgetLayout::color(row["hintColor"], Colors::WHITE), inkText("assembleHint")));
		const JsonNode & partsRow = d["partsRow"];
		// 各件一排小图 + 名（有的深色、缺的浅色）
		const int size = number(partsRow["size"], 22);
		Point at = WidgetLayout::point(partsRow, Point());
		std::string names;
		for(const auto * part : setType->getConstituents())
		{
			parts.push_back(std::make_shared<CCoverImage>(artifactIcon(part), Rect(at, Point(size, size))));
			at.x += number(partsRow["step"], size + 3);
			const bool have = type->isCombined() || hero->hasArt(part->getId());
			names += (names.empty() ? "" : " ") + std::string("{") + (have ? partsRow["ownedColor"].String() : partsRow["color"].String()) + "|" + part->getNameTranslated() + "}";
		}
		parts.push_back(std::make_shared<CTextBox>(names, Rect(at.x + 4, WidgetLayout::point(partsRow, Point()).y, number(partsRow["right"], 1050) - at.x - 4, size + 6), 0,
			WidgetLayout::font(partsRow["font"], FONT_TINY), ETextAlignment::TOPLEFT, Colors::WHITE));
	}

	// 与身上同部位那件比
	const JsonNode & cmp = d["compare"];
	const ArtifactPosition target = worn ? ArtifactPosition::PRE_FIRST : equipTarget(art);
	const auto * current = target != ArtifactPosition::PRE_FIRST ? hero->getArt(target) : nullptr;
	const auto gradeColor = [&cmp](int value) -> JsonNode
	{
		return value < static_cast<int>(cmp["gradeColors"].Vector().size()) ? cmp["gradeColors"].Vector()[value] : JsonNode();
	};
	if(worn)
		parts.push_back(label(cmp, inkText("compareWorn")));
	else if(current)
	{
		const int cg = gradeOf(current->getType());
		const std::string arrow = "{" + cmp["arrowColor"].String() + "|　→　}";
		const auto colored = [&](int value, const std::string & text) { return "{" + gradeColor(value).String() + "|" + text + "}"; };
		parts.push_back(label(cmp, colored(cg, current->getType()->getNameTranslated()) + " " + inkText("grade." + std::to_string(cg)) + arrow
			+ colored(g, type->getNameTranslated()) + " " + gradeName));
		const std::string mark = g > cg ? "{" + cmp["upColor"].String() + "|" + inkText("up") + "}" : (g < cg ? "{" + cmp["downColor"].String() + "|" + inkText("down") + "}" : "");
		parts.push_back(label(cmp, format("gradeLine", {inkText("grade." + std::to_string(cg)) + "　→　" + inkText("grade." + std::to_string(g)) + " " + mark}),
			ETextAlignment::TOPLEFT, FONT_SMALL, Point(0, number(cmp["gradeY"], 20))));
	}
	else if(target != ArtifactPosition::PRE_FIRST)
		parts.push_back(label(cmp, format("compareEmpty", {slotName(target)})));
	else if(home != ArtifactPosition::PRE_FIRST)
		parts.push_back(label(cmp, inkText("compareBlocked")));
	else
		parts.push_back(label(cmp, inkText("compareNone")));

	// 出处短文（原版拾取文字）
	const std::string flavor = type->getEventTranslated();
	if(!flavor.empty())
	{
		const JsonNode & f = d["flavor"];
		parts.push_back(std::make_shared<CMultiLineLabel>(Rect(WidgetLayout::point(f, Point()), Point(number(f["w"], 261), number(f["h"], 40))),
			WidgetLayout::font(f["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(f["color"], Colors::WHITE), flavor));
	}

	// 拆解 / 合炼 / 丢弃
	const auto & unmovable = ArtifactUtils::unmovableSlots();
	const bool fixedSlot = std::find(unmovable.begin(), unmovable.end(), selected) != unmovable.end();
	const std::array<std::string, 3> actionKeys = {"disassemble", "assemble", "discard"};
	const std::array<bool, 3> actionOn = {type->isCombined(), !assembly.empty(), !fixedSlot};
	for(int i = 0; i < static_cast<int>(actions.size()) && i < 3; ++i)
	{
		std::function<void()> act;
		if(i == 0)
			act = [this](){ assemble(false); };
		else if(i == 1)
			act = [this](){ assemble(true); };
		else
			act = [this](){ discard(); };
		auto button = std::make_shared<CButton>(WidgetLayout::point(actions[i], Point()), AnimationPath::fromJson(actions[i]["image"]), CButton::tooltip(inkText(actionKeys[i])), act);
		button->block(!actionOn[i]);
		parts.push_back(button);
	}

	// 主键与后果
	std::string mainText;
	std::string note;
	bool possible = true;
	if(worn)
	{
		mainText = inkText("main.remove");
		if(fixedSlot)
		{
			possible = false;
			note = inkText("note.fixed");
		}
		else if(!ArtifactUtils::isBackpackFreeSlots(hero))
		{
			possible = false;
			note = inkText("note.full");
		}
		else
			note = inkText("note.remove");
	}
	else
	{
		mainText = inkText("main.equip");
		if(target == ArtifactPosition::PRE_FIRST)
		{
			// 能穿的部位被占（合成法宝还要空出各件的部位）和根本不能穿分开说
			possible = false;
			note = inkText(home != ArtifactPosition::PRE_FIRST ? "note.blocked" : "note.cannot");
		}
		else if(current)
			note = format("note.swap", {current->getType()->getNameTranslated()});
		else
			note = format("note.equip", {slotName(target)});
	}
	mainButton->setTextOverlay(mainText, WidgetLayout::font(mainNode["font"], FONT_BIG), WidgetLayout::color(mainNode["color"], Colors::WHITE));
	mainButton->block(!possible);
	parts.push_back(label(d["mainNote"], note, ETextAlignment::TOPCENTER));
}

void CInkBackpackWindow::switchHero(int delta)
{
	const int heroCount = GAME->interface()->cb->howManyHeroes(false);
	if(heroCount < 2)
		return;
	int index = 0;
	for(int i = 0; i < heroCount; ++i)
		if(GAME->interface()->cb->getHeroBySerial(i, false) == hero)
			index = i;
	index = (index + delta + heroCount) % heroCount;
	if(const auto * next = GAME->interface()->cb->getHeroBySerial(index, false))
		hero = next;
	selected = ArtifactPosition::PRE_FIRST;
	page = 0;
}

void CInkBackpackWindow::equipOrRemove()
{
	const auto * art = selectedArtifact();
	if(!art)
		return;
	if(ArtifactUtils::isSlotEquipment(selected))
	{
		// 卸下：放到储物袋最后一格，选择跟过去
		const ArtifactPosition to(ArtifactPosition::BACKPACK_START + static_cast<int>(hero->artifactsInBackpack.size()));
		GAME->interface()->cb->swapArtifacts(ArtifactLocation(hero->id, selected), ArtifactLocation(hero->id, to));
		selected = to;
	}
	else
	{
		const ArtifactPosition to = equipTarget(art);
		if(to == ArtifactPosition::PRE_FIRST)
			return;
		GAME->interface()->cb->swapArtifacts(ArtifactLocation(hero->id, selected), ArtifactLocation(hero->id, to));
		selected = to;
	}
}

void CInkBackpackWindow::assemble(bool doAssemble)
{
	const auto * art = selectedArtifact();
	if(!art)
		return;
	if(doAssemble)
	{
		const auto options = ArtifactUtils::assemblyPossibilities(hero, art->getTypeId(), ArtifactUtils::isSlotEquipment(selected));
		if(!options.empty())
			GAME->interface()->cb->assembleArtifacts(hero->id, selected, true, options.front()->getId());
	}
	else if(art->getType()->isCombined())
		GAME->interface()->cb->assembleArtifacts(hero->id, selected, false, ArtifactID());
}

void CInkBackpackWindow::discard()
{
	const auto * art = selectedArtifact();
	if(!art)
		return;
	const ArtifactLocation location(hero->id, selected);
	std::weak_ptr<bool> token = alive;
	GAME->interface()->showYesNoDialog(format("discardAsk", {art->getType()->getNameTranslated()}), [location, token]()
	{
		if(auto live = token.lock(); live && *live)
			GAME->interface()->cb->eraseArtifactByClient(location);
	}, nullptr);
}
