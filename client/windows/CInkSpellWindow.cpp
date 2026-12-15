/*
 * CInkSpellWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkSpellWindow.h"

#include "CSpellWindow.h"
#include "InfoWindows.h"
#include "InkTownWidgets.h"
#include "cultivation/CultivationWindows.h"
#include "../CPlayerInterface.h"
#include "../PlayerLocalState.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/AdventureMapInterface.h"
#include "../adventureMap/InkHud.h"
#include "../battle/BattleInterface.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/bonuses/BonusEnum.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/callback/Calendar.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/spells/CSpellHandler.h"
#include "../../lib/spells/ISpellMechanics.h"
#include "../../lib/spells/Problem.h"
#include "../../lib/spells/SpellSchoolHandler.h"
#include "../../lib/spells/adventure/AdventureSpellEffect.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

#include <boost/algorithm/string/replace.hpp>
#include <boost/algorithm/string/trim.hpp>

namespace
{
/// 四系：顺序同概念图（火、风、水、土），名字键 vcmi.inkSpell.school.<key>
const std::array<std::pair<SpellSchool, const char *>, 4> SCHOOLS = {{
	{SpellSchool::FIRE, "fire"}, {SpellSchool::AIR, "air"}, {SpellSchool::WATER, "water"}, {SpellSchool::EARTH, "earth"}
}};
constexpr uint64_t DOUBLE_CLICK_MS = 450;

/// 功法玉册水墨布局：gameWindows.json "spellbook"."ink"（概念图 16，整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["spellbook"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkSpell." + key);
}

/// 文字条目里的 %s / %d 依次填（MetaString 规则：两类各按出现顺序）
std::string format(const std::string & key, const std::vector<std::string> & strings, const std::vector<int> & numbers = {})
{
	MetaString text = MetaString::createFromTextID("vcmi.inkSpell." + key);
	for(const auto & s : strings)
		text.replaceRawString(s);
	for(int n : numbers)
		text.replaceNumber(n);
	return text.toString(&GAME->translator());
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(std::lround(node.Float())) : fallback;
}

double real(const JsonNode & node, double fallback = 0)
{
	return node.isNumber() ? node.Float() : fallback;
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & offset = Point(), const JsonNode & colorNode = JsonNode(),
	ETextAlignment alignment = ETextAlignment::TOPLEFT)
{
	const Point at = Point(number(node["x"]), number(node["y"])) + Point(number(node["dx"]), number(node["dy"])) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

int textWidth(EFonts font, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
}

/// 一行放不下时按字裁掉、末尾加省略号（CMultiLineLabel 会在“·”“　”处折行，整段掉到看不见的第二行）
std::string fitWidth(EFonts font, const std::string & text, int width)
{
	const auto fontPtr = ENGINE->renderHandler().loadFont(font);
	if(static_cast<int>(fontPtr->getStringWidth(text)) <= width)
		return text;
	const std::string ellipsis; // 碑楷没有省略号字形，直接裁
	std::string result;
	size_t i = 0;
	while(i < text.size())
	{
		const size_t len = std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(text[i]));
		const std::string next = result + text.substr(i, len);
		if(static_cast<int>(fontPtr->getStringWidth(next + ellipsis)) > width)
			break;
		result = next;
		i += len;
	}
	return result + ellipsis;
}

/// 图片按原比例缩进方框（居中）：法术图标是横的，放进方的品级框里不裁
Rect fitRect(const std::shared_ptr<IImage> & image, const Rect & box)
{
	const Point size = image->dimensions();
	if(size.x <= 0 || size.y <= 0)
		return box;
	const double scale = std::min(static_cast<double>(box.w) / size.x, static_cast<double>(box.h) / size.y);
	const int w = static_cast<int>(size.x * scale);
	const int h = static_cast<int>(size.y * scale);
	return Rect(box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h);
}

std::shared_ptr<IImage> spellIcon(const CSpell * spell)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("Spells"), spell->getId().getNum(), 0, EImageBlitMode::COLORKEY);
}

/// 列表里显示的系别：四系俱全叫“诸系”（键 all），否则按火风水土取第一个
std::string displaySchool(const CSpell * spell)
{
	int count = 0;
	const char * first = nullptr;
	for(const auto & [id, key] : SCHOOLS)
		if(spell->hasSchool(id))
		{
			++count;
			if(!first)
				first = key;
		}
	if(count == 0 || count == static_cast<int>(SCHOOLS.size()))
		return "all";
	return first;
}

std::string schoolKey(SpellSchool which)
{
	for(const auto & [id, key] : SCHOOLS)
		if(id == which)
			return key;
	return "all";
}

/// 说明正文：去掉开头“{中级某某}”题头和空行，剩下的各句
std::vector<std::string> descriptionLines(const CSpell * spell, int level)
{
	std::string text = spell->getDescriptionTranslated(level);
	if(!text.empty() && text.front() == '{')
	{
		const auto end = text.find('}');
		if(end != std::string::npos)
			text.erase(0, end + 1);
	}
	boost::replace_all(text, "\r", "");
	std::vector<std::string> lines;
	size_t start = 0;
	while(start <= text.size())
	{
		const size_t end = text.find('\n', start);
		std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
		boost::algorithm::trim(line);
		if(!line.empty())
			lines.push_back(line);
		if(end == std::string::npos)
			break;
		start = end + 1;
	}
	return lines;
}

std::string joined(const std::vector<std::string> & lines)
{
	std::string result;
	for(const auto & line : lines)
		result += line;
	return result;
}

/// 排序同旧书：先按阶，再按系（系别表顺序），最后按名
bool spellBefore(const CSpell * a, const CSpell * b)
{
	if(a->getLevel() != b->getLevel())
		return a->getLevel() < b->getLevel();
	for(const auto schoolId : LIBRARY->spellSchoolHandler->getAllObjects())
	{
		if(a->hasSchool(schoolId) != b->hasSchool(schoolId))
			return a->hasSchool(schoolId);
	}
	return TextOperations::compareLocalizedStrings(a->getNameTranslated(), b->getNameTranslated());
}

/// 功法模式：修仙英雄，且布局有 "technique" 节（功法模式用的底图、左栏说明、右栏四行说明）
bool techniqueHero(const CGHeroInstance * hero)
{
	return inkLayout()["technique"].isStruct() && CultivationUI::heroCultivates(hero);
}

ImagePath windowBackground(const CGHeroInstance * hero)
{
	const JsonNode & node = techniqueHero(hero) ? inkLayout()["technique"]["background"] : inkLayout()["background"];
	return ImagePath::fromJson(node.isNull() ? inkLayout()["background"] : node);
}

/// 这位修士能施展、且属于斗法（battle）或行旅那一页的法术
bool onPage(const CGHeroInstance * hero, const CSpell * spell, bool battle)
{
	return spell && !spell->isCreatureAbility() && spell->isCombat() == battle && hero->canCastThisSpell(spell);
}

/// 功法参数（gen.py 写的 levels.base.battleEffects.technique：kind、reach、radius、cooldown、squadOnly……）
const JsonNode & techniqueEffect(const CSpell * spell)
{
	return spell->getLevelInfo(0).battleEffects["technique"];
}

int effectNumber(const JsonNode & effect, const char * key, int fallback = 0)
{
	return effect[key].isNumber() ? static_cast<int>(effect[key].Integer()) : fallback;
}

/// 作用对象一句：单体（敌方单位 / 敌方编队）、选一处半径 n、肉身周围 n、护盾（自身 / 自身或友方编队）
std::string techniqueArea(const CSpell * spell)
{
	const JsonNode & effect = techniqueEffect(spell);
	const std::string kind = effect["kind"].String();
	const int radius = effectNumber(effect, "radius", 1);
	if(kind == "rain")
		return format("technique.area.rain", {}, {radius});
	if(kind == "quake")
		return format("technique.area.quake", {}, {radius});
	if(kind == "shield")
		return inkText(effectNumber(effect, "reach") > 0 ? "technique.area.ally" : "technique.area.self");
	return inkText(effect["squadOnly"].Bool() ? "technique.area.squad" : "technique.area.strike");
}

uint64_t nowMs()
{
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

/// 原版法术说明浮窗（本级说明 + 预计伤害），同旧书右键
void popupSpell(const CGHeroInstance * hero, CPlayerInterface * owner, const CSpell * spell)
{
	std::string text = spell->getDescriptionTranslated(hero->getSpellSchoolLevel(spell));
	const auto damage = owner->cb->estimateSpellDamage(spell, hero);
	if(damage != 0 && spell->getId() != SpellID::TITANS_LIGHTNING_BOLT)
	{
		MetaString dmgText = MetaString::createFromTextID("core.genrltxt.343");
		dmgText.replaceNumber(damage);
		text += dmgText.toString(&GAME->translator());
	}
	CRClickPopup::createAndPush(text, std::make_shared<CComponent>(ComponentType::SPELL, spell->getId()));
}
}

bool CInkSpellWindow::open(const CGHeroInstance * hero, CPlayerInterface * owner, bool battleTab)
{
	if(!hero || !owner || !inkLayout().isStruct())
		return false;
	ENGINE->windows().createAndPushWindow<CInkSpellWindow>(hero, owner, battleTab);
	return true;
}

void CInkSpellWindow::show(const CGHeroInstance * hero, CPlayerInterface * owner, bool battleTab)
{
	if(!open(hero, owner, battleTab))
		ENGINE->windows().createAndPushWindow<CSpellWindow>(hero, owner, battleTab);
}

bool CInkSpellWindow::hasSpells(const CGHeroInstance * hero, bool battle)
{
	return vstd::contains_if(LIBRARY->spellh->objects, [hero, battle](const auto & spell){ return onPage(hero, spell.get(), battle); });
}

CInkSpellWindow::CInkSpellWindow(const CGHeroInstance * hero, CPlayerInterface * owner, bool battleTab)
	: CWindowObject(PLAYER_COLORED, windowBackground(hero))
	, hero(hero)
	, owner(owner)
	, battleTab(battleTab)
	, techniqueMode(techniqueHero(hero))
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	addUsedEvents(KEYBOARD | WHEEL);
	const JsonNode & layout = inkLayout();

	// 右侧淡影立绘（按职业），压在各栏之下
	const JsonNode & figure = layout["figure"];
	const std::string classKey = hero->getHeroClass()->getJsonKey();
	const std::string shortKey = classKey.substr(classKey.find(':') + 1);
	const JsonNode & classes = figure["classes"];
	const JsonNode & chosen = !classes[classKey].isNull() ? classes[classKey] : (!classes[shortKey].isNull() ? classes[shortKey] : figure["default"]);
	if(chosen.isString())
		fixed.push_back(std::make_shared<CPicture>(ImagePath::fromJson(chosen), WidgetLayout::point(figure, Point())));

	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(inkText("back")),
		[this](){ saveState(); close(); }, EShortcut::GLOBAL_RETURN));
	const JsonNode & closeNode = layout["close"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), CButton::tooltip(inkText("close")),
		[this](){ saveState(); close(); }));

	// 接着上次的筛选与页码（旧书同样按斗法 / 行旅各记一份）
	const auto state = owner->localState->getSpellbookSettings();
	const SpellSchool last = battleTab ? state.spellbookLastTabBattle : state.spellbookLastTabAdvmap;
	for(const auto & [id, key] : SCHOOLS)
		if(id == last && !techniqueMode)
			school = last;
	page = battleTab ? state.spellbookLastPageBattle : state.spellbookLastPageAdvmap;
	build();
}

CInkSpellWindow::~CInkSpellWindow()
{
	*alive = false;
}

std::function<void()> CInkSpellWindow::selecting(std::function<void()> change)
{
	// 一律排到这一轮事件之后再跑：按钮回调里整页重建会删掉按钮自己
	std::weak_ptr<bool> token = alive;
	return [this, token, change]()
	{
		ENGINE->dispatchMainThread([this, token, change]()
		{
			if(auto live = token.lock(); live && *live)
			{
				change();
				build();
			}
		});
	};
}

std::vector<const CSpell *> CInkSpellWindow::spellList(bool battle, SpellSchool filter) const
{
	std::vector<const CSpell *> result;
	for(const auto & spell : LIBRARY->spellh->objects)
	{
		if(!onPage(hero, spell.get(), battle))
			continue;
		if(filter != SpellSchool::ANY && !spell->hasSchool(filter))
			continue;
		result.push_back(spell.get());
	}
	std::sort(result.begin(), result.end(), spellBefore);
	return result;
}

std::vector<const CSpell *> CInkSpellWindow::currentList() const
{
	return spellList(battleTab, school);
}

const CSpell * CInkSpellWindow::selectedSpell() const
{
	for(const auto * spell : currentList())
		if(spell->getId() == selected)
			return spell;
	return nullptr;
}

int CInkSpellWindow::schoolLevel(SpellSchool which) const
{
	const int own = hero->valOfBonuses(BonusType::MAGIC_SCHOOL_SKILL, BonusSubtypeID(which));
	const int any = hero->valOfBonuses(BonusType::MAGIC_SCHOOL_SKILL, BonusSubtypeID(SpellSchool::ANY));
	return std::clamp(std::max(own, any), 0, 3);
}

std::string CInkSpellWindow::castProblem(const CSpell * spell) const
{
	const bool inBattle = owner->battleInt != nullptr;
	if(spell->isCombat())
	{
		if(!inBattle)
			return inkText(owner->castleInt ? "state.town" : "state.battleOnly");
	}
	else
	{
		if(inBattle)
			return inkText("state.adventureOnly");
		if(owner->castleInt)
			return inkText("state.town");
		if(!GAME->interface()->makingTurn)
			return inkText("state.notTurn");
	}
	const auto cost = owner->cb->getSpellCost(spell, hero);
	if(cost > hero->mana)
		return format("state.mana", {}, {cost, hero->mana});

	spells::detail::ProblemImpl problem;
	const bool castable = spell->isCombat()
		? spell->canBeCast(problem, owner->battleInt->getBattle().get(), spells::Mode::HERO, hero)
		: spell->getAdventureMechanics().canBeCast(problem, GAME->interface()->cb.get(), hero);
	if(castable)
		return "";
	std::vector<std::string> texts;
	problem.getAll(texts);
	return format("state.blocked", {texts.empty() ? LIBRARY->generaltexth->translate("vcmi.adventureMap.spellUnknownProblem") : texts.front()});
}

void CInkSpellWindow::build()
{
	OBJECT_CONSTRUCTION;
	castButton.reset();
	parts.clear();

	const auto list = currentList();
	const int perPage = std::max(1, number(inkLayout()["rows"]["count"], 8));
	if(!selectedSpell())
	{
		// 选中的不在当前列表里（换了页签或筛选）：取当前页第一门，没有再取整个列表第一门
		selected = SpellID::NONE;
		const int first = std::clamp(page, 0, std::max(0, (static_cast<int>(list.size()) - 1) / perPage)) * perPage;
		if(first < static_cast<int>(list.size()))
			selected = list[first]->getId();
		else if(!list.empty())
			selected = list.front()->getId();
	}
	const int pages = std::max(1, (static_cast<int>(list.size()) + perPage - 1) / perPage);
	page = std::clamp(page, 0, pages - 1);

	buildHero();
	buildTabs();
	buildList();
	buildDetail();
	redraw();
}

/// 顶栏与左栏："subtitle"（修士 · 场合）、"mana"{x,y,font,color,"limit"{dx,dy,font,color}}（现有灵力，后接 / 上限）、
/// "face"{"x","y","size","faceDir","under","ring"}、"name"、"line"（流派 · 境界）、
/// "schools"{"x","y","w","h","step","keys"[四系],"selected"（筛到这一系时压在行上）,"level"{dx,dy,font,color,noneColor},"count"{dx,dy,font,color}}
void CInkSpellWindow::buildHero()
{
	const JsonNode & layout = inkLayout();
	const std::string heroName = GAME->translator().translate(hero->getNameTextID());
	std::string subtitle;
	if(owner->battleInt)
		subtitle = format("subtitle.battle", {heroName}, {std::max(1, owner->battleInt->getBattle()->battleGetRound())});
	else if(owner->castleInt)
		subtitle = format("subtitle.town", {heroName});
	else
	{
		const auto calendar = owner->cb->getCalendar();
		subtitle = format("subtitle.adventure", {heroName}, {calendar.getMonth(), calendar.getWeek(), calendar.getDayOfWeek()});
	}
	parts.push_back(label(layout["subtitle"], subtitle));

	const JsonNode & manaNode = layout["mana"];
	const std::string manaText = std::to_string(hero->mana);
	parts.push_back(label(manaNode, manaText));
	const JsonNode & limitNode = manaNode["limit"];
	const Point limitAt(number(manaNode["x"]) + textWidth(WidgetLayout::font(manaNode["font"], FONT_BIG), manaText) + number(limitNode["dx"]),
		number(manaNode["y"]) + number(limitNode["dy"]));
	parts.push_back(std::make_shared<CLabel>(limitAt.x, limitAt.y, WidgetLayout::font(limitNode["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
		WidgetLayout::color(limitNode["color"], Colors::WHITE), format("manaLimit", {}, {hero->manaLimit()})));

	// 圆头像、名字、流派境界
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
	parts.push_back(label(layout["name"], heroName));
	parts.push_back(label(layout["line"], format("line", {InkHud::heroSchoolText(hero), InkHud::heroRealmText(hero)})));

	// 功法模式：左栏不写四系造诣，改一段功法说明（"technique"."hint"{x,y,w,h,font,color}）
	if(techniqueMode)
	{
		const JsonNode & hint = layout["technique"]["hint"];
		parts.push_back(std::make_shared<CMultiLineLabel>(Rect(number(hint["x"]), number(hint["y"]), number(hint["w"], 128), number(hint["h"], 200)),
			WidgetLayout::font(hint["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(hint["color"], Colors::WHITE), inkText("technique.hint")));
		return;
	}

	// 四系造诣：级别、本页签里的门数；点一行只看该系，再点回到全部
	const JsonNode & schools = layout["schools"];
	const Rect rowBox(number(schools["x"]), number(schools["y"]), number(schools["w"]), number(schools["h"]));
	const double step = real(schools["step"], 35);
	for(size_t i = 0; i < SCHOOLS.size(); ++i)
	{
		const SpellSchool id = SCHOOLS[i].first;
		const Point at = rowBox.topLeft() + Point(0, static_cast<int>(std::lround(step * i)));
		if(school == id)
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(schools["selected"]), at));
		const int level = schoolLevel(id);
		const JsonNode & levelNode = schools["level"];
		parts.push_back(label(levelNode, inkText("level." + std::to_string(level)), at, level > 0 ? levelNode["color"] : levelNode["noneColor"]));
		parts.push_back(label(schools["count"], format("count", {}, {static_cast<int>(spellList(battleTab, id).size())}), at));
		const std::string name = inkText(std::string("school.") + SCHOOLS[i].second);
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, rowBox.dimensions()),
			selecting([this, id](){ school = school == id ? SpellSchool::ANY : id; page = 0; selected = SpellID::NONE; }),
			nullptr, format("schoolHint", {name})));
	}
}

/// 页签与筛选签："tabs"[{"key":"battle"/"adventure","x","y","images"[未选中, 选中],"count"{dx,dy,font,color}}]，
/// "chips"[{"key":"all"/四系,"x","y","images"[未选中, 选中]}]
void CInkSpellWindow::buildTabs()
{
	const JsonNode & layout = inkLayout();
	for(const JsonNode & tab : layout["tabs"].Vector())
	{
		const bool isBattle = tab["key"].String() == "battle";
		const bool on = isBattle == battleTab;
		const Point at = WidgetLayout::point(tab, Point());
		parts.push_back(std::make_shared<CButton>(at, AnimationPath::fromJson(tab["images"].Vector()[on ? 1 : 0]),
			CButton::tooltip(inkText(isBattle ? "tabHint.battle" : "tabHint.adventure")),
			selecting([this, isBattle](){ switchTab(isBattle); })));
		parts.push_back(label(tab["count"], std::to_string(spellList(isBattle, SpellSchool::ANY).size()), at));
	}
	// 功法没有系：功法模式不摆筛选签
	static const JsonVector noChips;
	for(const JsonNode & chip : techniqueMode ? noChips : layout["chips"].Vector())
	{
		const std::string key = chip["key"].String();
		SpellSchool id = SpellSchool::ANY;
		for(const auto & [schoolId, schoolName] : SCHOOLS)
			if(key == schoolName)
				id = schoolId;
		const bool on = id == school;
		parts.push_back(std::make_shared<CButton>(WidgetLayout::point(chip, Point()), AnimationPath::fromJson(chip["images"].Vector()[on ? 1 : 0]),
			CButton::tooltip(key == "all" ? inkText("school.all") : format("schoolHint", {inkText("school." + key)})),
			selecting([this, id](){ school = id; page = 0; selected = SpellID::NONE; })));
	}
}

/// 列表："rows"{"x","y","w","h","step","count","images"[未选, 选中],"frames"[一～五阶品级框],"dim"（灵力不够时压在图标上）,
/// "frame"{dx,dy,size},"name"{dx,dy,font,color,selectedColor,poorColor},"sub"{dx,dy,w,font,color,"dots"{系: 圆点图}},
/// "cost"{dx（右缘）,dy,font,color,poorColor},"empty"{x,y,font,color}（列表空时居中一句）}；
/// "page"{"label","prev","next"}（多于一页才有）
void CInkSpellWindow::buildList()
{
	const JsonNode & rows = inkLayout()["rows"];
	const auto list = currentList();
	const int perPage = std::max(1, number(rows["count"], 8));
	const Rect rowBox(number(rows["x"]), number(rows["y"]), number(rows["w"]), number(rows["h"]));
	const double step = real(rows["step"], rowBox.h + 4);

	if(list.empty())
	{
		const std::string key = school != SpellSchool::ANY ? "empty.filter" : (battleTab ? "empty.battle" : "empty.adventure");
		parts.push_back(label(rows["empty"], inkText(key), Point(), JsonNode(), ETextAlignment::CENTER));
	}

	const JsonNode & frame = rows["frame"];
	const int frameSize = number(frame["size"], 38);
	for(int i = 0; i < perPage; ++i)
	{
		const int index = page * perPage + i;
		if(index >= static_cast<int>(list.size()))
			break;
		const CSpell * spell = list[index];
		const Point at = rowBox.topLeft() + Point(0, static_cast<int>(std::lround(step * i)));
		const bool isSelected = spell->getId() == selected;
		const auto cost = owner->cb->getSpellCost(spell, hero);
		const bool poor = cost > hero->mana;
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rows["images"].Vector()[isSelected ? 1 : 0]), at));

		// 品级框（一～五阶）+ 图标；灵力不够时压一层暗
		const Point frameAt = at + Point(number(frame["dx"]), number(frame["dy"]));
		const int circle = std::clamp(spell->getLevel(), 1, 5);
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rows["frames"].Vector()[circle - 1]), frameAt));
		auto icon = spellIcon(spell);
		const int inset = frameSize * 9 / 100;
		parts.push_back(std::make_shared<CCoverImage>(icon, fitRect(icon, Rect(frameAt + Point(inset, inset), Point(frameSize - 2 * inset, frameSize - 2 * inset)))));
		if(poor)
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(rows["dim"]), frameAt));

		const JsonNode & nameNode = rows["name"];
		parts.push_back(label(nameNode, spell->getNameTranslated(), at, poor ? nameNode["poorColor"] : (isSelected ? nameNode["selectedColor"] : nameNode["color"])));

		// 一行小字：系别圆点 + 系 · 造诣 + 本级说明首句（超出列宽裁掉）
		const JsonNode & sub = rows["sub"];
		const std::string key = displaySchool(spell);
		SpellSchool used;
		const int level = hero->getSpellSchoolLevel(spell, &used);
		const Point subAt = at + Point(number(sub["dx"]), number(sub["dy"]));
		const auto & dots = sub["dots"];
		if(!techniqueMode && !dots[key].isNull())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(dots[key]), subAt + Point(0, 4)));
		const auto lines = descriptionLines(spell, level);
		std::string subText;
		if(techniqueMode && techniqueEffect(spell).isStruct())
		{
			// 功法：射程 · 冷却 · 说明首句（不画系别圆点）
			const int reach = effectNumber(techniqueEffect(spell), "reach");
			const std::string reachText = reach > 0 ? format("technique.reachShort", {}, {reach}) : inkText("technique.self");
			subText = format("technique.rowSub", {reachText, lines.empty() ? "" : lines.front()}, {effectNumber(techniqueEffect(spell), "cooldown")});
		}
		else
			subText = format("rowSub", {inkText("school." + key), inkText("level." + std::to_string(level)), lines.empty() ? "" : lines.front()});
		const EFonts subFont = WidgetLayout::font(sub["font"], FONT_TINY);
		parts.push_back(std::make_shared<CLabel>(subAt.x + 10, subAt.y, subFont, ETextAlignment::TOPLEFT, WidgetLayout::color(sub["color"], Colors::WHITE),
			fitWidth(subFont, subText, number(sub["w"], 200))));

		const JsonNode & costNode = rows["cost"];
		parts.push_back(label(costNode, std::to_string(cost), at, poor ? costNode["poorColor"] : costNode["color"], ETextAlignment::TOPRIGHT));

		std::weak_ptr<bool> token = alive;
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, rowBox.dimensions()),
			[this, token, spell](){ if(auto live = token.lock(); live && *live) clickSpell(spell); },
			[this, spell](){ popupSpell(hero, owner, spell); }, spell->getNameTranslated()));
	}

	const int pages = std::max(1, (static_cast<int>(list.size()) + perPage - 1) / perPage);
	if(pages > 1)
	{
		const JsonNode & pageNode = inkLayout()["page"];
		parts.push_back(label(pageNode["label"], format("page", {}, {page + 1, pages}), Point(), JsonNode(), ETextAlignment::TOPLEFT));
		auto prev = std::make_shared<CButton>(WidgetLayout::point(pageNode["prev"], Point()), AnimationPath::fromJson(pageNode["prev"]["image"]),
			CButton::tooltip(inkText("prev")), selecting([this](){ movePage(-1); }));
		auto next = std::make_shared<CButton>(WidgetLayout::point(pageNode["next"], Point()), AnimationPath::fromJson(pageNode["next"]["image"]),
			CButton::tooltip(inkText("next")), selecting([this](){ movePage(1); }));
		prev->block(page == 0);
		next->block(page + 1 >= pages);
		parts.push_back(prev);
		parts.push_back(next);
	}
}

/// 右栏详情："detail"{"frame"{x,y,size,images[一～五阶]},"name"{x,y,font,"colors"{系: 色}},"tags"{x,y,gap,"images"{键:{image,w}}},
/// "mastery"（造诣说明）,"description"{x,y,w,h,font,color}（本级说明）,
/// "levels"{x,y,step,"highlight"{image,dx,dy},"name"{dx,dy,font,currentColor,learntColor,color},"text"{dx,dy,w,h,font,三色},"damage"{font},"cost"{dx,dy,font,color,dimColor}}，
/// "range"{cx,cy,stepX,stepY,hexW,hexH,"on","ally","off","label"}（六角图中心与步长，作用对象一句），
/// "stats"{y,"x"[三列],"label"{font,color},"value"{dy,font,"colors"[三色]}},"state"{x,y,font,color,goodColor,badColor}}；
/// "cast"{x,y,image}（施展）
void CInkSpellWindow::buildDetail()
{
	const JsonNode & layout = inkLayout();
	const JsonNode & detail = layout["detail"];
	const CSpell * spell = selectedSpell();

	const JsonNode & castNode = layout["cast"];
	castButton = std::make_shared<CButton>(WidgetLayout::point(castNode, Point()), AnimationPath::fromJson(castNode["image"]), CButton::tooltip(inkText("cast")),
		selecting([this](){ if(const auto * s = selectedSpell()) castSpell(s); }));
	castButton->block(!spell || !castProblem(spell).empty());
	if(!spell)
		return;

	SpellSchool used = SpellSchool::ANY;
	const int level = hero->getSpellSchoolLevel(spell, &used);
	const std::string key = displaySchool(spell);
	const std::string usedKey = used.hasValue() ? schoolKey(used) : key;
	const int circle = std::clamp(spell->getLevel(), 1, 5);

	// 大图与名字
	const JsonNode & frame = detail["frame"];
	const int frameSize = number(frame["size"], 73);
	const Point frameAt = WidgetLayout::point(frame, Point());
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame["images"].Vector()[circle - 1]), frameAt));
	auto icon = spellIcon(spell);
	const int inset = frameSize * 9 / 100;
	parts.push_back(std::make_shared<CCoverImage>(icon, fitRect(icon, Rect(frameAt + Point(inset, inset), Point(frameSize - 2 * inset, frameSize - 2 * inset)))));
	const JsonNode & nameNode = detail["name"];
	parts.push_back(label(nameNode, spell->getNameTranslated(), Point(), nameNode["colors"][key]));

	// 标签：系别、斗法 / 行旅、阶、性质、单体 / 群体（斗法才有）
	const auto & range = spell->getLevelInfo(level).range;
	const bool massive = range.empty();
	const bool technique = techniqueMode && techniqueEffect(spell).isStruct();
	// 功法没有系、只有一阶：功法模式不贴“诸系”“一阶”
	std::vector<std::string> tags = technique ? std::vector<std::string>{spell->isCombat() ? "battle" : "adventure"}
		: std::vector<std::string>{key, spell->isCombat() ? "battle" : "adventure", "circle" + std::to_string(circle)};
	tags.push_back(spell->isDamage() ? "damage" : (spell->isPositive() ? "positive" : (spell->isNegative() ? "negative" : "neutral")));
	if(technique)
	{
		const std::string kind = techniqueEffect(spell)["kind"].String();
		tags.push_back(kind == "rain" || kind == "quake" ? "mass" : "single");
	}
	else if(spell->isCombat())
		tags.push_back(massive || range != std::vector<int>{0} ? "mass" : "single");
	const JsonNode & tagNode = detail["tags"];
	int tagX = number(tagNode["x"]);
	for(const auto & tag : tags)
	{
		const JsonNode & entry = tagNode["images"][tag];
		if(entry.isNull())
			continue;
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(entry["image"]), Point(tagX, number(tagNode["y"]))));
		tagX += number(entry["w"]) + number(tagNode["gap"], 5);
	}

	// 造诣说明与本级说明
	const std::string heroName = GAME->translator().translate(hero->getNameTextID());
	const std::string schoolName = inkText("school." + usedKey) + (usedKey == "all" ? "" : "系");
	const std::string levelName = inkText("level." + std::to_string(level));
	if(technique)
		parts.push_back(label(detail["mastery"], format("technique.line", {InkHud::heroSchoolText(hero)})));
	else
		parts.push_back(label(detail["mastery"], level > 0
			? format("mastery", {levelName, heroName, schoolName, levelName, levelName})
			: format("masteryNone", {heroName, schoolName})));
	const JsonNode & desc = detail["description"];
	parts.push_back(std::make_shared<CMultiLineLabel>(Rect(number(desc["x"]), number(desc["y"]), number(desc["w"]), number(desc["h"])),
		WidgetLayout::font(desc["font"], FONT_SMALL), ETextAlignment::TOPLEFT, WidgetLayout::color(desc["color"], Colors::WHITE), joined(descriptionLines(spell, level))));

	// 四级对照：当前造诣那行高亮；伤害类写各级伤害，其余写各级说明。
	// 功法只有一级：同一位置改写四行 灵力 / 冷却 / 射程 / 作用，下面一句说明（"technique"."tableHint"）
	const JsonNode & levels = detail["levels"];
	const Point levelsAt(number(levels["x"]), number(levels["y"]));
	const double levelStep = real(levels["step"], 34);
	if(technique)
	{
		const JsonNode & effect = techniqueEffect(spell);
		const int reach = effectNumber(effect, "reach");
		const int cooldown = effectNumber(effect, "cooldown");
		const std::array<std::pair<std::string, std::string>, 4> rows = {{
			{inkText("technique.row.mana"), std::to_string(owner->cb->getSpellCost(spell, hero))},
			{inkText("technique.row.cooldown"), cooldown > 0 ? format("technique.cooldown", {}, {cooldown}) : inkText("technique.none")},
			{inkText("technique.row.reach"), reach > 0 ? format("technique.reach", {}, {reach}) : inkText("technique.self")},
			{inkText("technique.row.area"), techniqueArea(spell)},
		}};
		for(size_t l = 0; l < rows.size(); ++l)
		{
			const Point at = levelsAt + Point(0, static_cast<int>(std::lround(levelStep * l)));
			parts.push_back(label(levels["name"], rows[l].first, at, levels["name"]["learntColor"]));
			const JsonNode & textNode = levels["text"];
			const Point textAt = at + Point(number(textNode["dx"]), number(textNode["dy"]));
			parts.push_back(std::make_shared<CLabel>(textAt.x, textAt.y + 3, WidgetLayout::font(levels["damage"]["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
				WidgetLayout::color(textNode["currentColor"], Colors::WHITE), rows[l].second));
		}
		parts.push_back(label(layout["technique"]["tableHint"], inkText("technique.tableHint")));
	}
	for(int l = 0; l <= 3 && !technique; ++l)
	{
		const Point at = levelsAt + Point(0, static_cast<int>(std::lround(levelStep * l)));
		const bool current = l == level;
		const char * tone = current ? "currentColor" : (l < level ? "learntColor" : "color");
		if(current)
			if(auto hl = InkHud::Sprite::read(levels["highlight"]).create(at))
				parts.push_back(hl);
		parts.push_back(label(levels["name"], inkText("level." + std::to_string(l)), at, levels["name"][tone]));
		const JsonNode & textNode = levels["text"];
		const Point textAt = at + Point(number(textNode["dx"]), number(textNode["dy"]));
		if(spell->isDamage())
		{
			const auto raw = spell->calculateRawEffectValue(l, hero->getEffectPower(spell), 1);
			const auto damage = hero->getSpellBonus(spell, raw, nullptr);
			parts.push_back(std::make_shared<CLabel>(textAt.x, textAt.y + 3, WidgetLayout::font(levels["damage"]["font"], FONT_SMALL), ETextAlignment::TOPLEFT,
				WidgetLayout::color(textNode[tone], Colors::WHITE), format("damage", {}, {static_cast<int>(damage)})));
		}
		else
			parts.push_back(std::make_shared<CMultiLineLabel>(Rect(textAt, Point(number(textNode["w"], 200), number(textNode["h"], 28))),
				WidgetLayout::font(textNode["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(textNode[tone], Colors::WHITE),
				joined(descriptionLines(spell, l))));
		const JsonNode & costNode = levels["cost"];
		parts.push_back(label(costNode, std::to_string(spell->getCost(l)), at, current ? costNode["color"] : costNode["dimColor"]));
	}

	// 范围：斗法功法画六角图（中心目标、外一圈、外两圈），行旅功法只写一句
	const JsonNode & rangeNode = detail["range"];
	std::string target;
	if(!spell->isCombat())
		target = inkText("target.adventure");
	else if(technique)
	{
		// 功法：中心格是目标（震地是肉身自己，画友方色），半径内画命中色；护盾画友方色
		const JsonNode & effect = techniqueEffect(spell);
		const std::string kind = effect["kind"].String();
		const int radius = (kind == "rain" || kind == "quake") ? std::clamp(effectNumber(effect, "radius", 1), 1, 2) : 0;
		const ImagePath on = ImagePath::fromJson(kind == "shield" ? rangeNode["ally"] : rangeNode["on"]);
		const ImagePath ally = ImagePath::fromJson(rangeNode["ally"]);
		const ImagePath off = ImagePath::fromJson(rangeNode["off"]);
		const Point center(number(rangeNode["cx"]), number(rangeNode["cy"]));
		const double sx = real(rangeNode["stepX"], 23);
		const double sy = real(rangeNode["stepY"], 19);
		const int hw = number(rangeNode["hexW"], 22);
		const int hh = number(rangeNode["hexH"], 25);
		const int rings = std::max(1, radius);
		for(int r = -rings; r <= rings; ++r)
			for(int q = -rings; q <= rings; ++q)
			{
				const int distance = std::max({std::abs(q), std::abs(r), std::abs(q + r)});
				if(distance > rings)
					continue;
				const Point at(static_cast<int>(std::lround(center.x + sx * (q + r / 2.0) - hw / 2.0)), static_cast<int>(std::lround(center.y + sy * r - hh / 2.0)));
				const ImagePath & image = (kind == "quake" && distance == 0) ? ally : (distance <= radius ? on : off);
				parts.push_back(std::make_shared<CPicture>(image, at));
			}
		target = techniqueArea(spell);
	}
	else
	{
		const ImagePath on = ImagePath::fromJson(spell->isPositive() ? rangeNode["ally"] : rangeNode["on"]);
		const ImagePath off = ImagePath::fromJson(rangeNode["off"]);
		const Point center(number(rangeNode["cx"]), number(rangeNode["cy"]));
		const double sx = real(rangeNode["stepX"], 23);
		const double sy = real(rangeNode["stepY"], 19);
		const int hw = number(rangeNode["hexW"], 22);
		const int hh = number(rangeNode["hexH"], 25);
		// 单体与一圈只画两圈（7 格），用到外两圈或群体才画三圈（19 格）
		const int rings = massive ? 2 : std::clamp(range.empty() ? 1 : *std::max_element(range.begin(), range.end()), 1, 2);
		for(int r = -rings; r <= rings; ++r)
			for(int q = -rings; q <= rings; ++q)
			{
				const int distance = std::max({std::abs(q), std::abs(r), std::abs(q + r)});
				if(distance > rings)
					continue;
				const bool hit = massive || std::find(range.begin(), range.end(), distance) != range.end();
				const Point at(static_cast<int>(std::lround(center.x + sx * (q + r / 2.0) - hw / 2.0)), static_cast<int>(std::lround(center.y + sy * r - hh / 2.0)));
				parts.push_back(std::make_shared<CPicture>(hit ? on : off, at));
			}
		if(massive)
			target = inkText(spell->isPositive() ? "target.mass.ally" : (spell->isNegative() && !spell->isDamage() ? "target.mass.enemy" : "target.mass.all"));
		else if(std::find(range.begin(), range.end(), 0) == range.end())
			target = inkText("target.ring");
		else
		{
			switch(spell->getTargetType())
			{
				case spells::AimType::CREATURE:
					target = inkText(spell->isPositive() ? "target.ally" : ((spell->isNegative() || spell->isDamage()) ? "target.enemy" : "target.any"));
					break;
				case spells::AimType::LOCATION: target = inkText("target.location"); break;
				case spells::AimType::OBSTACLE: target = inkText("target.obstacle"); break;
				default: target = inkText("target.none"); break;
			}
		}
	}
	const Point targetOffset = spell->isCombat() ? Point() : Point(0, number(rangeNode["cy"]) - number(rangeNode["label"]["y"]) - 6);
	parts.push_back(label(rangeNode["label"], target, targetOffset, JsonNode(), ETextAlignment::CENTER));

	// 三格数值：灵力消耗；每轮限一次（行旅：施展于行旅之中）；预计伤害或功法威力（功法模式不画：灵力已在上面四行里，伤害按肉身法力另算）
	const JsonNode & stats = detail["stats"];
	static const JsonVector noStats;
	const auto & xs = technique ? noStats : stats["x"].Vector();
	const int statY = number(stats["y"]);
	const auto damage = owner->cb->estimateSpellDamage(spell, hero);
	const std::array<std::pair<std::string, std::string>, 3> cells = {{
		{inkText("stat.cost"), std::to_string(owner->cb->getSpellCost(spell, hero))},
		spell->isCombat() ? std::make_pair(inkText("stat.times"), inkText("stat.timesValue")) : std::make_pair(inkText("stat.adventure"), inkText("stat.adventureValue")),
		damage > 0 ? std::make_pair(inkText("stat.damage"), std::to_string(damage))
			: std::make_pair(inkText("stat.power"), std::to_string(hero->getPrimSkillLevel(PrimarySkill::SPELL_POWER)))
	}};
	for(size_t i = 0; i < cells.size() && i < xs.size(); ++i)
	{
		const Point at(number(xs[i]), statY);
		const JsonNode & labelNode = stats["label"];
		parts.push_back(std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(labelNode["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(labelNode["color"], Colors::WHITE), cells[i].first));
		const JsonNode & valueNode = stats["value"];
		const size_t colorIndex = (i == 2 && damage <= 0) ? 1 : i; // 功法威力用中性色，预计伤害用朱色
		parts.push_back(std::make_shared<CLabel>(at.x, at.y + number(valueNode["dy"]), WidgetLayout::font(valueNode["font"], FONT_MEDIUM), ETextAlignment::TOPLEFT,
			WidgetLayout::color(valueNode["colors"][colorIndex], Colors::WHITE), cells[i].second));
	}

	// 此刻能否施展
	const std::string problem = castProblem(spell);
	const JsonNode & stateNode = detail["state"];
	parts.push_back(label(stateNode, problem.empty() ? inkText("state.ready") : problem, Point(), problem.empty() ? stateNode["goodColor"] : stateNode["badColor"]));
}

void CInkSpellWindow::clickSpell(const CSpell * spell)
{
	const uint64_t now = nowMs();
	const bool isDouble = spell->getId() == lastClicked && now - lastClickTime < DOUBLE_CLICK_MS;
	lastClicked = spell->getId();
	lastClickTime = now;
	if(isDouble && spell->getId() == selected)
	{
		castSpell(spell);
		return;
	}
	selected = spell->getId();
	build();
}

void CInkSpellWindow::castSpell(const CSpell * spell)
{
	selected = spell->getId();
	if(!castProblem(spell).empty())
	{
		build();
		return;
	}
	saveState();
	const CGHeroInstance * caster = hero;
	CPlayerInterface * player = owner;
	const SpellID id = spell->getId();
	if(spell->isCombat())
	{
		// 同旧书：先进入斗法的选目标状态，再合上本页
		auto battle = player->battleInt;
		battle->castThisSpell(id);
		close();
		return;
	}
	// 行旅功法：先合上本页再施展（同旧书），之后不再碰本窗口的成员
	close();
	const auto * rangeEffect = spell->getAdventureMechanics().getEffectAs<AdventureSpellRangedEffect>(caster);
	if(rangeEffect != nullptr)
		adventureInt->enterCastingMode(spell);
	else
		player->cb->castSpell(caster, id);
}

void CInkSpellWindow::switchTab(bool battle)
{
	if(battleTab == battle)
		return;
	battleTab = battle;
	const auto state = owner->localState->getSpellbookSettings();
	const SpellSchool last = battle ? state.spellbookLastTabBattle : state.spellbookLastTabAdvmap;
	school = SpellSchool::ANY;
	for(const auto & [id, key] : SCHOOLS)
		if(id == last)
			school = last;
	page = 0;
	selected = SpellID::NONE;
}

void CInkSpellWindow::movePage(int delta)
{
	const int perPage = std::max(1, number(inkLayout()["rows"]["count"], 8));
	const auto list = currentList();
	const int pages = std::max(1, (static_cast<int>(list.size()) + perPage - 1) / perPage);
	const int target = std::clamp(page + delta, 0, pages - 1);
	if(target == page)
		return;
	page = target;
	selected = SpellID::NONE; // 翻页后选中新页第一门
}

void CInkSpellWindow::moveSelection(int delta)
{
	const auto list = currentList();
	if(list.empty())
		return;
	int index = 0;
	for(size_t i = 0; i < list.size(); ++i)
		if(list[i]->getId() == selected)
			index = static_cast<int>(i);
	index = std::clamp(index + delta, 0, static_cast<int>(list.size()) - 1);
	selected = list[index]->getId();
	const int perPage = std::max(1, number(inkLayout()["rows"]["count"], 8));
	page = index / perPage;
}

void CInkSpellWindow::saveState() const
{
	auto state = owner->localState->getSpellbookSettings();
	if(battleTab)
	{
		state.spellbookLastTabBattle = school;
		state.spellbookLastPageBattle = page;
	}
	else
	{
		state.spellbookLastTabAdvmap = school;
		state.spellbookLastPageAdvmap = page;
	}
	owner->localState->setSpellbookSettings(state);
}

void CInkSpellWindow::keyPressed(EShortcut key)
{
	switch(key)
	{
		case EShortcut::MOVE_LEFT: movePage(-1); build(); break;
		case EShortcut::MOVE_RIGHT: movePage(1); build(); break;
		case EShortcut::MOVE_UP: moveSelection(-1); build(); break;
		case EShortcut::MOVE_DOWN: moveSelection(1); build(); break;
		case EShortcut::SPELLBOOK_TAB_COMBAT: switchTab(true); build(); break;
		case EShortcut::SPELLBOOK_TAB_ADVENTURE: switchTab(false); build(); break;
		case EShortcut::SPELLBOOK_SEARCH_FOCUS: switchTab(!battleTab); build(); break;
		case EShortcut::SELECT_INDEX_1:
		case EShortcut::SELECT_INDEX_2:
		case EShortcut::SELECT_INDEX_3:
		case EShortcut::SELECT_INDEX_4:
		case EShortcut::SELECT_INDEX_5:
		case EShortcut::SELECT_INDEX_6:
		case EShortcut::SELECT_INDEX_7:
		case EShortcut::SELECT_INDEX_8:
		{
			const int perPage = std::max(1, number(inkLayout()["rows"]["count"], 8));
			const int index = page * perPage + (static_cast<int>(key) - static_cast<int>(EShortcut::SELECT_INDEX_1));
			const auto list = currentList();
			if(index < static_cast<int>(list.size()))
				castSpell(list[index]);
			break;
		}
		default:
			break;
	}
}

void CInkSpellWindow::wheelScrolled(int distance)
{
	movePage(distance < 0 ? 1 : -1);
	build();
}
