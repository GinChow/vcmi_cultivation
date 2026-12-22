/*
 * CInkKingdomWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkKingdomWindow.h"

#include "InfoWindows.h"
#include "InkTownWidgets.h"
#include "../CPlayerInterface.h"
#include "../PlayerLocalState.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "../adventureMap/InkHud.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/CSkillHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/GameSettings.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/StartInfo.h"
#include "../../lib/TerrainHandler.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/callback/Calendar.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/cultivation/CultivationState.h"
#include "../../lib/entities/artifact/ArtifactUtils.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/artifact/CArtifactInstance.h"
#include "../../lib/entities/artifact/EArtifactClass.h"
#include "../../lib/entities/faction/CFaction.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjectConstructors/CObjectClassesHandler.h"
#include "../../lib/mapObjectConstructors/CommonConstructors.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/mapObjects/ObjectTemplate.h"
#include "../../lib/mapping/TerrainTile.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
/// 总览水墨布局：gameWindows.json "kingdom"."ink"（概念图 19a、19b，整屏，逻辑像素）
const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["kingdom"]["ink"];
}

/// 城景用哪张图。宗门主城改成山以后（外观模板 sect-<派><档>），换成那座山的横幅图：
/// 和城镇背景同目录的 view-<外观名>.png（cultivation-town 的 Data、Data2x、Data3x，146×79 逻辑像素）；
/// 不是山、或者没有这张图（旧存档里的城池、别的阵营），照旧裁城镇整屏背景
ImagePath townViewImage(const CGTownInstance * town)
{
	const ImagePath background = town->getTown()->clientInfo.townBackground;
	if(background.empty() || !town->appearance || !boost::starts_with(town->appearance->stringID, "sect-"))
		return background;
	const std::string & path = background.getOriginalName();
	const auto slash = path.rfind('/');
	const std::string dir = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
	const ImagePath view = ImagePath::builtin(dir + "view-" + town->appearance->stringID);
	return CResourceHandler::get()->existsResource(view.addPrefix("DATA/")) ? view : background;
}

/// 这座城算哪一派（流派印用）：和大地图上的山同一取法——CGTownInstance::updateAppearance、攻城战 BattleSiegeController::sceneName，
/// 特色建筑等级最高的流派，打平再比城主研究到的境界，都没有就是第一派。山在建造、拆除、研究、易主时都会重挑，所以印和旁边的山总是同一派；
/// 三处要一起改
int townSchool(const CGTownInstance * town)
{
	const auto rules = CultivationLogic::rules(*town->cb);
	const SectCultivationState * sect = town->getOwner().isValidPlayer() ? CultivationLogic::sect(*town->cb, town->getOwner()) : nullptr;
	int best = 1;
	std::pair<int, int> bestRank(0, 0);
	for(int school = 1; rules->school(school); ++school)
	{
		const std::pair<int, int> rank(CultivationLogic::specialLevel(town, school), sect ? sect->researchedRealm(school) : 0);
		if(rank > bestRank)
		{
			bestRank = rank;
			best = school;
		}
	}
	return best;
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkKingdom." + key);
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(std::lround(node.Float())) : fallback;
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & offset = Point(), ETextAlignment alignment = ETextAlignment::TOPLEFT,
	const JsonNode & colorNode = JsonNode())
{
	const Point at = WidgetLayout::point(node, Point()) + offset;
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

std::string thousands(int64_t value)
{
	std::string digits = std::to_string(value < 0 ? -value : value);
	for(int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
		digits.insert(i, ",");
	return value < 0 ? "-" + digits : digits;
}

std::string format(const std::string & key, const std::vector<std::string> & strings, const std::vector<int> & numbers = {})
{
	MetaString text = MetaString::createFromRawString(inkText(key));
	for(const auto & s : strings)
		text.replaceRawString(s);
	for(int n : numbers)
		text.replaceNumber(n);
	return text.toString(&GAME->translator());
}

const JsonNode & pick(const JsonNode & list, int index)
{
	static const JsonNode empty;
	const auto & vector = list.Vector();
	return index >= 0 && index < static_cast<int>(vector.size()) ? vector[index] : empty;
}

/// 品级：凡器 0、灵器 1、宝器 2、仙器 3、奇物（特殊）4（与储物袋、祭坛同一分法）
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

std::shared_ptr<IImage> artifactIcon(const CArtifact * type)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("artifact"), type->getIconIndex(), 0, EImageBlitMode::COLORKEY);
}

std::shared_ptr<IImage> creatureFace(const CCreature * creature)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
}

std::shared_ptr<IImage> resourceIcon(GameResID resource)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("RESOUR82"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
}

/// 修士圆头像：模组给了圆图用圆图，没给（原版修士）用大头像裁圆
std::shared_ptr<CIntObject> heroFace(const CGHeroInstance * hero, const JsonNode & faceNode, const Point & at)
{
	const int size = number(faceNode["size"], 44);
	const Rect area(at + WidgetLayout::point(faceNode, Point()), Point(size, size));
	if(auto round = InkHud::loadRoundFace(faceNode["dir"].String(), hero))
		return std::make_shared<CCoverImage>(round, area, true);
	return std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY), area, true);
}

/// 产生某种资源的矿（找不到时空）：矿名写在产业栏资源名下
std::shared_ptr<MineInstanceConstructor> mineHandler(GameResID resource)
{
	for(auto & subObjID : LIBRARY->objtypeh->knownSubObjects(Obj::MINE))
	{
		auto handler = std::dynamic_pointer_cast<MineInstanceConstructor>(LIBRARY->objtypeh->getHandlerFor(Obj::MINE, subObjID));
		if(handler && handler->getResourceType() == resource)
			return handler;
	}
	return nullptr;
}
}

bool CInkKingdomWindow::open()
{
	if(!inkLayout().isStruct())
		return false;
	ENGINE->windows().createAndPushWindow<CInkKingdomWindow>();
	return true;
}

CInkKingdomWindow::CInkKingdomWindow()
	: CWindowObject(PLAYER_COLORED, ImagePath::fromJson(inkLayout()["background"]))
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	const JsonNode & backNode = layout["back"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_RETURN));
	const JsonNode & closeNode = layout["close"];
	fixed.push_back(std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), CButton::tooltip(),
		[this](){ close(); }, EShortcut::GLOBAL_CANCEL));
	// 默认选中大地图上当前修士 / 宗门
	if(const auto * hero = GAME->interface()->localState->getCurrentHero())
		selectedHero = hero->id;
	if(const auto * town = GAME->interface()->localState->getCurrentTown())
	{
		selectedTown = town->id;
		if(!GAME->interface()->localState->getCurrentHero())
			page = Page::TOWNS;
	}
	build();
}

CInkKingdomWindow::~CInkKingdomWindow()
{
	*alive = false;
}

std::function<void()> CInkKingdomWindow::guarded(std::function<void()> action)
{
	std::weak_ptr<bool> token = alive;
	return [token, action]()
	{
		if(auto live = token.lock(); live && *live)
			action();
	};
}

void CInkKingdomWindow::activate()
{
	CWindowObject::activate();
	ENGINE->dispatchMainThread(guarded([this](){ build(); }));
}

void CInkKingdomWindow::build()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	buildHeader();
	buildTabs();
	if(page == Page::HEROES)
		buildHeroes();
	else
		buildTowns();
	buildEstate();
	redraw();
}

/// 标题旁“修士 N / 上限 · 宗门 N”
void CInkKingdomWindow::buildHeader()
{
	OBJECT_CONSTRUCTION;
	const auto & cb = GAME->interface()->cb;
	const int heroes = static_cast<int>(cb->getHeroesInfo().size());
	const int towns = static_cast<int>(cb->getTownsInfo(true).size());
	const int cap = cb->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP);
	parts.push_back(label(inkLayout()["subtitle"], format("subtitle", {}, {heroes, cap, towns})));
}

/// 左栏两枚页签：当前页亮
void CInkKingdomWindow::buildTabs()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & tabs = inkLayout()["tabs"];
	const std::array<std::tuple<Page, std::string, EShortcut>, 2> list = {{
		{Page::HEROES, "heroes", EShortcut::KINGDOM_HEROES_TAB},
		{Page::TOWNS, "towns", EShortcut::KINGDOM_TOWNS_TAB}}};
	for(const auto & [which, key, shortcut] : list)
	{
		const JsonNode & node = tabs[key];
		const bool on = which == page;
		parts.push_back(std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(on ? node["on"] : node["off"]), CButton::tooltip(),
			guarded([this, which = which]()
			{
				if(page == which)
					return;
				page = which;
				build();
			}), shortcut));
	}
}

/// 翻页：只有一页时不画
void CInkKingdomWindow::buildPager(int current, int pages, const std::function<void(int)> & turn)
{
	OBJECT_CONSTRUCTION;
	if(pages <= 1)
		return;
	const JsonNode & pager = inkLayout()["pager"];
	const JsonNode & prevNode = pager["prev"];
	auto prev = std::make_shared<CButton>(WidgetLayout::point(prevNode, Point()), AnimationPath::fromJson(prevNode["image"]), CButton::tooltip(),
		guarded([turn, current](){ turn(current - 1); }), EShortcut::MOVE_UP);
	prev->block(current <= 0);
	parts.push_back(prev);
	const JsonNode & nextNode = pager["next"];
	auto next = std::make_shared<CButton>(WidgetLayout::point(nextNode, Point()), AnimationPath::fromJson(nextNode["image"]), CButton::tooltip(),
		guarded([turn, current](){ turn(current + 1); }), EShortcut::MOVE_DOWN);
	next->block(current >= pages - 1);
	parts.push_back(next);
	parts.push_back(label(pager["text"], std::to_string(current + 1) + " / " + std::to_string(pages), Point(), ETextAlignment::TOPCENTER));
}

/// 麾下 7 格：兵种头像按阶位上框、右下写数；空格压暗
void CInkKingdomWindow::buildArmy(const CArmedInstance * army, const JsonNode & node, const Point & at)
{
	OBJECT_CONSTRUCTION;
	const int size = number(node["size"], 29);
	const int inset = number(node["inset"], 2);
	const double step = node["step"].Float();
	for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
	{
		const Point cell = at + WidgetLayout::point(node, Point()) + Point(static_cast<int>(std::lround(step * i)), 0);
		const auto * stack = army ? army->getStackPtr(SlotID(i)) : nullptr;
		if(!stack)
		{
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["empty"]), cell));
			continue;
		}
		const CCreature * creature = stack->getCreature();
		if(const JsonNode & frame = pick(node["frames"], InkHud::stackTier(stack)); frame.isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), cell));
		parts.push_back(std::make_shared<CCoverImage>(creatureFace(creature), Rect(cell + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		parts.push_back(label(node["count"], std::to_string(stack->getCount()), cell + Point(size, size), ETextAlignment::BOTTOMRIGHT));
	}
}

/// 修士页：一页若干条，选中的那条金框
void CInkKingdomWindow::buildHeroes()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & rows = inkLayout()["heroRows"];
	const auto heroes = GAME->interface()->cb->getHeroesInfo();
	const int perPage = number(rows["perPage"], 4);
	const int pages = std::max(1, (static_cast<int>(heroes.size()) + perPage - 1) / perPage);
	// 选中的修士在别页时翻过去（只在刚开窗时，之后按玩家翻的页）
	heroPage = std::clamp(heroPage, 0, pages - 1);
	if(!heroes.empty() && std::none_of(heroes.begin(), heroes.end(), [this](const CGHeroInstance * h){ return h->id == selectedHero; }))
		selectedHero = heroes.front()->id;
	parts.push_back(label(inkLayout()["footnote"], inkText(heroes.empty() ? "heroesNone" : "heroesNote")));
	for(int i = heroPage * perPage; i < static_cast<int>(heroes.size()) && i < (heroPage + 1) * perPage; ++i)
	{
		const Point at(number(rows["x"]), number(rows["y"]) + static_cast<int>(std::lround(rows["step"].Float() * (i - heroPage * perPage))));
		buildHeroRow(heroes[i], at, heroes[i]->id == selectedHero);
	}
	buildPager(heroPage, pages, [this](int to){ heroPage = to; build(); });
}

void CInkKingdomWindow::buildHeroRow(const CGHeroInstance * hero, const Point & at, bool selected)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & rows = inkLayout()["heroRows"];
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(selected ? rows["on"] : rows["off"]), at));

	// 头像、名字、流派境界、所在
	const JsonNode & face = rows["face"];
	parts.push_back(heroFace(hero, face, at));
	if(selected)
		if(auto ring = InkHud::Sprite::read(face["ring"]).create(at))
			parts.push_back(ring);
	parts.push_back(label(rows["name"], GAME->translator().translate(hero->getNameTextID()), at, ETextAlignment::TOPLEFT, selected ? rows["name"]["selectedColor"] : rows["name"]["color"]));
	parts.push_back(label(rows["line"], InkHud::heroSchoolText(hero) + " · " + InkHud::heroRealmText(hero), at));
	std::string where;
	if(const auto * town = hero->getVisitedTown())
		where = GAME->translator().translate(town->getNameTextID()) + " · " + inkText(hero->isGarrisoned() ? "garrison" : "visiting");
	else if(const auto * tile = GAME->interface()->cb->getTile(hero->visitablePos(), false))
		where = tile->getTerrain()->getNameTranslated();
	const bool tired = hero->movementPointsRemaining() <= 0;
	if(tired)
		where += " · " + inkText("tired");
	parts.push_back(label(rows["where"], where, at, ETextAlignment::TOPLEFT, tired ? rows["where"]["tiredColor"] : rows["where"]["color"]));

	// 四维（图标已画在底图上，这里写数）
	const JsonNode & skills = rows["primary"];
	for(int i = 0; i < 4; ++i)
		parts.push_back(label(skills, std::to_string(hero->getPrimSkillLevel(PrimarySkill(i))), at + Point(static_cast<int>(std::lround(skills["step"].Float() * i)), 0)));

	// 灵力、行动两条（按比例裁填充图）
	auto bar = [&](const JsonNode & node, int value, int limit)
	{
		const Point barAt = at + WidgetLayout::point(node, Point());
		const int width = number(node["w"], 61);
		const int fill = limit > 0 ? std::clamp(width * value / limit, 0, width) : 0;
		if(fill > 0)
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["fill"]), Rect(0, 0, fill, number(node["h"], 3)), barAt.x, barAt.y));
	};
	bar(rows["mana"], hero->mana, hero->manaLimit());
	bar(rows["move"], hero->movementPointsRemaining(), hero->movementPointsLimit());

	// 身上法宝（不算玉册与器械，最多若干件，余下空格）
	const JsonNode & arts = rows["artifacts"];
	const int artSize = number(arts["size"], 29);
	const int artInset = number(arts["inset"], 2);
	const int artMax = number(arts["max"], 9);
	int shown = 0;
	for(const auto & [slot, info] : hero->artifactsWorn)
	{
		if(shown >= artMax || info.locked || !info.getArt() || slot == ArtifactPosition::SPELLBOOK || (slot >= ArtifactPosition::MACH1 && slot <= ArtifactPosition::MACH4))
			continue;
		const CArtifact * type = info.getArt()->getType();
		const Point cell = at + WidgetLayout::point(arts, Point()) + Point(static_cast<int>(std::lround(arts["step"].Float() * shown)), 0);
		if(const JsonNode & frame = pick(arts["frames"], gradeOf(type)); frame.isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), cell));
		parts.push_back(std::make_shared<CCoverImage>(artifactIcon(type), Rect(cell + Point(artInset, artInset), Point(artSize - artInset * 2, artSize - artInset * 2))));
		shown++;
	}
	for(; shown < artMax; ++shown)
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(arts["empty"]), at + WidgetLayout::point(arts, Point()) + Point(static_cast<int>(std::lround(arts["step"].Float() * shown)), 0)));

	buildArmy(hero, rows["army"], at);

	// 功法：最多若干格，等级字按初中高上色；学得比格子多时最后一格写“+N”
	const JsonNode & sec = rows["secondary"];
	const int secSize = number(sec["size"], 19);
	const int secMax = number(sec["max"], 4);
	std::vector<std::pair<SecondarySkill, ui8>> learned;
	for(const auto & entry : hero->secSkills)
		if(entry.first != SecondarySkill::NONE && entry.second > 0)
			learned.push_back(entry);
	const int iconCount = static_cast<int>(learned.size()) > secMax ? secMax - 1 : static_cast<int>(learned.size());
	auto secCell = [&](int index)
	{
		return at + WidgetLayout::point(sec, Point()) + Point(static_cast<int>(std::lround(sec["step"].Float() * index)), 0);
	};
	for(int index = 0; index < iconCount; ++index)
	{
		const auto & [skill, level] = learned[index];
		const Point cell = secCell(index);
		parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("SECSKILL"), skill.toSkill()->getIconIndex(level - 1), 0, EImageBlitMode::COLORKEY),
			Rect(cell, Point(secSize, secSize))));
		parts.push_back(label(sec["level"], inkText("skillLevel." + std::to_string(level)), cell + Point(secSize / 2, 0), ETextAlignment::TOPCENTER, pick(sec["level"]["colors"], level - 1)));
	}
	if(static_cast<int>(learned.size()) > secMax)
		parts.push_back(label(sec["more"], "+" + std::to_string(learned.size() - iconCount), at));
	else
		for(int index = iconCount; index < secMax; ++index)
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(sec["empty"]), secCell(index)));

	// 点一下选中，选中的再点打开修士界面
	const ObjectInstanceID id = hero->id;
	parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(number(rows["w"], 606), number(rows["h"], 104))),
		guarded([this, id, hero]()
		{
			if(selectedHero == id)
			{
				GAME->interface()->openHeroWindow(hero);
				return;
			}
			selectedHero = id;
			build();
		})));
}

/// 宗门页：一页若干条
void CInkKingdomWindow::buildTowns()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & rows = inkLayout()["townRows"];
	const auto towns = GAME->interface()->cb->getTownsInfo(true);
	const int perPage = number(rows["perPage"], 3);
	const int pages = std::max(1, (static_cast<int>(towns.size()) + perPage - 1) / perPage);
	townPage = std::clamp(townPage, 0, pages - 1);
	if(!towns.empty() && std::none_of(towns.begin(), towns.end(), [this](const CGTownInstance * t){ return t->id == selectedTown; }))
		selectedTown = towns.front()->id;
	parts.push_back(label(inkLayout()["footnote"], inkText(towns.empty() ? "townsNone" : "townsNote")));
	for(int i = townPage * perPage; i < static_cast<int>(towns.size()) && i < (townPage + 1) * perPage; ++i)
	{
		const Point at(number(rows["x"]), number(rows["y"]) + static_cast<int>(std::lround(rows["step"].Float() * (i - townPage * perPage))));
		buildTownRow(towns[i], at, towns[i]->id == selectedTown);
	}
	buildPager(townPage, pages, [this](int to){ townPage = to; build(); });
}

void CInkKingdomWindow::buildTownRow(const CGTownInstance * town, const Point & at, bool selected)
{
	OBJECT_CONSTRUCTION;
	const JsonNode & rows = inkLayout()["townRows"];
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(selected ? rows["on"] : rows["off"]), at));

	// 城景（宗门的山用自己的横幅图，否则城镇整屏背景缩小裁切）、名字、阵营印
	const JsonNode & view = rows["view"];
	const ImagePath background = townViewImage(town);
	if(!background.empty())
		parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(background, EImageBlitMode::OPAQUE),
			Rect(at + WidgetLayout::point(view, Point()), Point(number(view["w"], 146), number(view["h"], 79)))));
	if(auto frame = InkHud::Sprite::read(view["frame"]).create(at))
		parts.push_back(frame);
	parts.push_back(label(rows["name"], GAME->translator().translate(town->getNameTextID()), at, ETextAlignment::TOPLEFT, selected ? rows["name"]["selectedColor"] : rows["name"]["color"]));
	const JsonNode & seal = rows["seal"];
	std::string faction = town->getFaction()->getNameTranslated();
	int sealIndex = town->getFactionID().getNum();
	if(CultivationLogic::isCultivationTown(town))
	{
		const int schoolId = townSchool(town);
		if(const auto * school = CultivationLogic::rules(*town->cb)->school(schoolId))
		{
			faction = school->name;
			sealIndex = schoolId + 1;
		}
	}
	if(!faction.empty())
	{
		const int sealSize = number(seal["size"], 20);
		const Point sealAt = at + WidgetLayout::point(seal, Point());
		const auto & colors = seal["colors"].Vector();
		const JsonNode & color = colors.empty() ? JsonNode() : colors[sealIndex % colors.size()];
		parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(sealAt, Point(sealSize, sealSize)), WidgetLayout::color(color, ColorRGBA(168, 57, 43, 255))));
		parts.push_back(std::make_shared<CLabel>(sealAt.x + sealSize / 2, sealAt.y + sealSize / 2, WidgetLayout::font(seal["font"], FONT_SMALL), ETextAlignment::CENTER,
			WidgetLayout::color(seal["textColor"], Colors::WHITE), faction.substr(0, TextOperations::getUnicodeCharacterSize(faction[0]))));
	}

	// 大殿、城防几阶（图标在底图上）
	const int hall = town->hallLevel();
	const int fort = static_cast<int>(town->fortLevel());
	parts.push_back(label(rows["hall"], hall < 0 ? inkText("none") : WidgetLayout::chineseNumber(hall + 1) + inkText("stage"), at));
	parts.push_back(label(rows["fort"], fort <= 0 ? inkText("none") : WidgetLayout::chineseNumber(fort) + inkText("stage"), at));

	// 驻守：修士头像（没有写“无”）+ 城上麾下
	const JsonNode & garrison = rows["garrison"];
	if(const auto * keeper = town->getGarrisonHero())
	{
		parts.push_back(heroFace(keeper, garrison["face"], at));
		if(auto rim = InkHud::Sprite::read(garrison["face"]["rim"]).create(at))
			parts.push_back(rim);
	}
	else
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(garrison["none"]), at + WidgetLayout::point(garrison["face"], Point())));
	buildArmy(town->getUpperArmy(), rows["army"], at);

	// 来访：修士头像 + 一句
	const JsonNode & visit = rows["visit"];
	if(const auto * visitor = town->getVisitingHero())
	{
		parts.push_back(heroFace(visitor, visit["face"], at));
		if(auto rim = InkHud::Sprite::read(visit["face"]["rim"]).create(at))
			parts.push_back(rim);
		const std::string name = GAME->translator().translate(visitor->getNameTextID());
		parts.push_back(label(visit["text"], format(visitor->movementPointsRemaining() > 0 ? "visitReady" : "visitRest", {name}), at));
	}
	else
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(garrison["none"]), at + WidgetLayout::point(visit["face"], Point())));

	// 每日灵石
	parts.push_back(label(rows["income"], "+" + thousands(town->dailyIncome()[EGameResID::GOLD]), at));

	// 可招：每级现可招 / 每周增长；没建的灰掉写“未建”
	const JsonNode & recruit = rows["recruit"];
	const int size = number(recruit["size"], 29);
	const int inset = number(recruit["inset"], 2);
	const int levels = std::min(static_cast<int>(town->creatures.size()), number(recruit["max"], 8));
	for(int level = 0; level < levels; ++level)
	{
		const Point cell = at + WidgetLayout::point(recruit, Point()) + Point(static_cast<int>(std::lround(recruit["step"].Float() * level)), 0);
		const auto & [available, ids] = town->creatures[level];
		const bool built = !ids.empty();
		const CCreature * creature = nullptr;
		if(built)
			creature = ids.back().toCreature();
		else if(level < static_cast<int>(town->getTown()->creatures.size()) && !town->getTown()->creatures[level].empty())
			creature = town->getTown()->creatures[level].front().toCreature();
		if(!creature)
			continue;
		if(const JsonNode & frame = pick(recruit["frames"], built ? InkHud::creatureTier(creature) : 0); frame.isString())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), cell));
		parts.push_back(std::make_shared<CCoverImage>(creatureFace(creature), Rect(cell + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		if(!built)
		{
			parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(cell, Point(size, size)), WidgetLayout::color(recruit["dim"], ColorRGBA(21, 19, 15, 170))));
			parts.push_back(label(recruit["count"], "0", cell, ETextAlignment::TOPLEFT, recruit["count"]["dimColor"]));
			parts.push_back(label(recruit["growth"], inkText("unbuilt"), cell, ETextAlignment::TOPLEFT, recruit["growth"]["dimColor"]));
			continue;
		}
		parts.push_back(label(recruit["count"], std::to_string(available), cell));
		parts.push_back(label(recruit["growth"], "+" + std::to_string(town->creatureGrowth(level)), cell));
	}

	const ObjectInstanceID id = town->id;
	parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(number(rows["w"], 606), number(rows["h"], 144))),
		guarded([this, id, town]()
		{
			if(selectedTown == id)
			{
				GAME->interface()->openTownWindow(town);
				return;
			}
			selectedTown = id;
			build();
		})));
}

/// 右栏产业：每种资源矿脉数、每日进项、库存；下写每日灵石收入与宗门数、修士数、日子
void CInkKingdomWindow::buildEstate()
{
	OBJECT_CONSTRUCTION;
	const JsonNode & estate = inkLayout()["estate"];
	const auto & cb = GAME->interface()->cb;
	const auto owned = cb->getMyObjects();
	ResourceSet mines;
	ResourceSet income;
	for(const auto * object : owned)
	{
		if(object->ID == Obj::MINE || object->ID == Obj::ABANDONED_MINE)
			if(const auto * mine = dynamic_cast<const CGMine *>(object))
				mines[mine->producedResource]++;
		if(const auto * ownable = object->asOwnable())
			income += ownable->dailyIncome();
	}
	// 模组加成（与原版总览同算法：每种资源固定加成 + 按宗门数倍增，再按让子比例）
	const auto * playerState = cb->getPlayerState(GAME->interface()->playerID);
	const auto * settings = cb->getPlayerSettings(GAME->interface()->playerID);
	const int towns = static_cast<int>(cb->getTownsInfo(true).size());
	const int count = static_cast<int>(LIBRARY->resourceTypeHandler->getAllObjects().size());
	for(int i = 0; i < count; ++i)
	{
		const GameResID resource(i);
		income[resource] += playerState->valOfBonuses(BonusType::RESOURCES_CONSTANT_BOOST, BonusSubtypeID(resource)) * settings->handicap.percentIncome / 100;
		income[resource] += playerState->valOfBonuses(BonusType::RESOURCES_TOWN_MULTIPLYING_BOOST, BonusSubtypeID(resource)) * towns * settings->handicap.percentIncome / 100;
	}

	const JsonNode & rows = estate["rows"];
	const int iconSize = number(rows["size"], 27);
	int row = 0;
	for(const auto & entry : rows["order"].Vector())
	{
		const GameResID resource(static_cast<int>(entry.Integer()));
		if(resource.getNum() >= count)
			continue;
		const Point at(number(rows["x"]), number(rows["y"]) + static_cast<int>(std::lround(rows["step"].Float() * row)));
		parts.push_back(std::make_shared<CInkFitImage>(resourceIcon(resource), Rect(at, Point(iconSize, iconSize)), false));
		parts.push_back(label(rows["name"], resource.toResource()->getNameTranslated(), at));
		std::string source;
		if(resource == EGameResID::GOLD)
			source = inkText("goldSource");
		else if(resource.getNum() < GameConstants::RESOURCE_QUANTITY - 1)
			source = LIBRARY->generaltexth->translate("core.minename", resource.getNum()); // 原版七种矿名模组已译（矿物件自己的名字条目没译）
		else if(auto handler = mineHandler(resource))
			source = handler->getNameTranslated();
		parts.push_back(label(rows["source"], source, at));
		const int mineCount = mines[resource];
		const std::string mineText = mineCount > 0 ? "×" + std::to_string(mineCount) : (resource == EGameResID::GOLD ? "" : "—");
		parts.push_back(label(rows["mines"], mineText, at, ETextAlignment::TOPCENTER));
		const int daily = income[resource];
		parts.push_back(label(rows["daily"], daily > 0 ? "+" + thousands(daily) : thousands(daily), at, ETextAlignment::TOPCENTER,
			daily > 0 ? rows["daily"]["color"] : rows["daily"]["zeroColor"]));
		parts.push_back(label(rows["stock"], thousands(cb->getResourceAmount(resource)), at, ETextAlignment::TOPRIGHT));
		row++;
	}

	parts.push_back(label(estate["total"], "+" + thousands(income[EGameResID::GOLD])));
	const Calendar calendar = cb->getCalendar();
	const int heroes = static_cast<int>(cb->getHeroesInfo().size());
	const int cap = cb->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP);
	parts.push_back(label(estate["footer"], format("footer", {}, {towns, heroes, cap, calendar.getMonth(), calendar.getWeek(), calendar.getDayOfWeek()})));
}
