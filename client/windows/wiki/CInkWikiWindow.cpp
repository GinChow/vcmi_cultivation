/*
 * CInkWikiWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CInkWikiWindow.h"

#include "WikiCommon.h"
#include "../CMessage.h"
#include "../InfoWindows.h"
#include "../InkTownWidgets.h"
#include "../../CPlayerInterface.h"
#include "../../GameEngine.h"
#include "../../GameInstance.h"
#include "../../gui/Shortcut.h"
#include "../../gui/WindowHandler.h"
#include "../../widgets/Buttons.h"
#include "../../widgets/CTextInput.h"
#include "../../widgets/GraphicalPrimitiveCanvas.h"
#include "../../widgets/Images.h"
#include "../../widgets/TextControls.h"
#include "../../widgets/WidgetLayout.h"
#include "../../adventureMap/InkHud.h"
#include "../../render/IFont.h"
#include "render/IImage.h"
#include "../../render/IRenderHandler.h"

#include "../../../lib/CCreatureHandler.h"
#include "../../../lib/CSkillHandler.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/IGameSettings.h"
#include "../../../lib/TerrainHandler.h"
#include "../../../lib/bonuses/BonusList.h"
#include "../../../lib/CBonusTypeHandler.h"
#include "../../../lib/callback/CCallback.h"
#include "../../../lib/cultivation/CultivationRules.h"
#include "../../../lib/entities/artifact/CArtHandler.h"
#include "../../../lib/entities/artifact/CArtifact.h"
#include "../../../lib/entities/artifact/EArtifactClass.h"
#include "../../../lib/entities/faction/CFaction.h"
#include "../../../lib/entities/faction/CTown.h"
#include "../../../lib/entities/faction/CTownHandler.h"
#include "../../../lib/entities/building/CBuilding.h"
#include "../../../lib/entities/hero/CHero.h"
#include "../../../lib/entities/hero/CHeroClass.h"
#include "../../../lib/entities/hero/CHeroClassHandler.h"
#include "../../../lib/entities/hero/CHeroHandler.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/json/JsonUtils.h"
#include "../../../lib/spells/CSpellHandler.h"
#include "../../../lib/texts/CGeneralTextHandler.h"
#include "../../../lib/texts/MetaString.h"
#include "../../../lib/texts/TextOperations.h"

namespace
{
using Kind = CInkWikiWindow::Kind;

const JsonNode & inkLayout()
{
	return WidgetLayout::cached("config/widgets/gameWindows.json")["wiki"]["ink"];
}

std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkWiki." + key);
}

std::string translated(const std::string & key)
{
	return LIBRARY->generaltexth->translate(key);
}

int number(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(std::lround(node.Float())) : fallback;
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text, const Point & at, ETextAlignment alignment = ETextAlignment::TOPLEFT,
	const JsonNode & colorNode = JsonNode())
{
	return std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], FONT_SMALL), WidgetLayout::alignment(node["alignment"], alignment),
		WidgetLayout::color(colorNode.isNull() ? node["color"] : colorNode, Colors::WHITE), text);
}

std::shared_ptr<CLabel> label(const JsonNode & node, const std::string & text)
{
	return label(node, text, WidgetLayout::point(node, Point()));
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

int textWidth(const JsonNode & node, const std::string & text, EFonts fallback = FONT_SMALL)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(node["font"], fallback))->getStringWidth(text));
}

int lineHeight(const JsonNode & node, EFonts fallback = FONT_SMALL)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(node["font"], fallback))->getLineHeight());
}

std::shared_ptr<const CultivationRules> wikiRules()
{
	if(GAME->interface() && GAME->interface()->cb)
		return CultivationRules::get(GAME->interface()->cb->getSettings());
	return CultivationRules::get(*LIBRARY->engineSettings());
}

/// 品级：凡器 0、灵器 1、宝器 2、仙器 3、奇物 4（与储物袋、祭坛同一分法）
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

std::shared_ptr<IImage> creatureFace(const CCreature * creature)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
}

std::shared_ptr<IImage> resourceIcon(GameResID resource)
{
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("RESOUR82"), resource.getNum(), 0, EImageBlitMode::COLORKEY);
}

/// 条目的小图标（格子用）；没有图标的类（名词）返回空
const CCreature * cultivator(int school, int realm, int branch);

std::shared_ptr<IImage> entryIcon(const CInkWikiWindow::Entry & entry)
{
	auto & render = ENGINE->renderHandler();
	switch(entry.kind)
	{
		case Kind::HERO:
			return render.loadImage(AnimationPath::builtin("PortraitsLarge"), HeroTypeID(entry.id).toHeroType()->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		case Kind::CREATURE:
		case Kind::BEAST:
			return creatureFace(CreatureID(entry.id).toCreature());
		case Kind::ARTIFACT:
			return render.loadImage(AnimationPath::builtin("artifact"), ArtifactID(entry.id).toArtifact()->getIconIndex(), 0, EImageBlitMode::COLORKEY);
		case Kind::SPELL:
			return render.loadImage(AnimationPath::builtin("SpellInt"), SpellID(entry.id).toSpell()->getIconIndex() + 1, 0, EImageBlitMode::COLORKEY);
		case Kind::SKILL:
			return render.loadImage(AnimationPath::builtin("SECSKILL"), SecondarySkill(entry.id).toSkill()->getIconIndex(2), 0, EImageBlitMode::COLORKEY);
		case Kind::SCHOOL:
			// 宗门用本流派炼气弟子的头像
			if(const auto * qi = cultivator(entry.id, 1, 0))
				return creatureFace(qi);
			return nullptr;
		case Kind::TERRAIN:
		{
			const auto info = terrainIconInfo(TerrainId(entry.id).toEntity(LIBRARY));
			if(info.path.empty())
				return nullptr;
			return render.loadImage(info.path, info.frame, info.group, EImageBlitMode::OPAQUE);
		}
		default:
			return nullptr;
	}
}

/// 去掉 UTF-8 文本里的 VCMI 色标 {…} 花括号（保留里面的字）
std::string plainText(const std::string & text)
{
	std::string result;
	result.reserve(text.size());
	for(size_t i = 0; i < text.size(); ++i)
	{
		if(text[i] == '{')
		{
			// {#RRGGBB|字} 或 {字}
			const auto bar = text.find('|', i);
			const auto close = text.find('}', i);
			if(bar != std::string::npos && close != std::string::npos && bar < close)
				i = bar;
			continue;
		}
		if(text[i] == '}')
			continue;
		result += text[i];
	}
	return result;
}

/// 文本里第一个全角句号之前的部分（分支一句话简介）
std::string firstSentence(const std::string & text)
{
	const std::string stop = "。";
	const auto at = text.find(stop);
	return at == std::string::npos ? text : text.substr(0, at);
}

/// 兵种名去掉流派前缀（“剑修·”）与境界后缀（“筑基”），得分支名（“御剑”）
std::string branchName(const CCreature * creature, int realm)
{
	std::string name = creature->getNameSingularTranslated();
	const std::string dot = "·";
	if(const auto at = name.find(dot); at != std::string::npos)
		name = name.substr(at + dot.size());
	const std::string realmName = translated("vcmi.inkHud.realm." + std::to_string(realm));
	if(name.size() > realmName.size() && name.compare(name.size() - realmName.size(), realmName.size(), realmName) == 0)
		name.resize(name.size() - realmName.size());
	return name;
}

std::set<CreatureID> commanderCreatures()
{
	std::set<CreatureID> result;
	for(const auto & heroClass : LIBRARY->heroclassesh->objects)
		if(heroClass && heroClass->commander.hasValue())
			result.insert(heroClass->commander);
	return result;
}

/// 修仙兵种按（流派、境界、分支）找；分支 0 表示不分支（炼气）；英雄肉身（指挥官）不算
const CCreature * cultivator(int school, int realm, int branch)
{
	static const std::set<CreatureID> commanders = commanderCreatures();
	for(const auto & creature : LIBRARY->creh->objects)
	{
		if(!creature || commanders.count(creature->getId()))
			continue;
		const auto c = CreatureCultivation::of(creature.get());
		if(!c.isCultivator() || c.school != school || c.realm != realm)
			continue;
		if(realm >= 2 && c.branch != branch)
			continue;
		return creature.get();
	}
	return nullptr;
}

/// 兵种的特性（名 + 说明）：取兵种自带的、有说明文字且不隐藏的加成
std::vector<std::pair<std::string, std::string>> creatureTraits(const CCreature * creature)
{
	std::vector<std::pair<std::string, std::string>> result;
	std::set<std::string> seen;
	for(const auto & bonus : creature->getExportedBonusList())
	{
		if(bonus->hidden)
			continue;
		std::string text = bonus->description.empty() ? LIBRARY->getBth()->bonusToString(bonus, creature) : bonus->description.toString(&GAME->translator());
		if(text.empty() || !seen.insert(text).second)
			continue;
		std::string name;
		std::string rest = text;
		if(!rest.empty() && rest.front() == '{')
		{
			const auto close = rest.find('}');
			if(close != std::string::npos)
			{
				name = rest.substr(1, close - 1);
				rest = rest.substr(close + 1);
			}
		}
		else if(const auto newline = rest.find('\n'); newline != std::string::npos)
		{
			name = rest.substr(0, newline);
			rest = rest.substr(newline + 1);
		}
		const std::string fullColon = "：";
		while(!rest.empty())
		{
			if(rest.front() == '\n' || rest.front() == ' ' || rest.front() == ':')
				rest.erase(rest.begin());
			else if(rest.compare(0, fullColon.size(), fullColon) == 0)
				rest.erase(0, fullColon.size());
			else
				break;
		}
		if(name.empty())
			std::swap(name, rest);
		result.emplace_back(plainText(name), plainText(rest));
	}
	return result;
}

const CCreature * predecessor(const CCreature * creature)
{
	for(const auto & other : LIBRARY->creh->objects)
		if(other && other->upgrades.count(creature->getId()))
			return other.get();
	return nullptr;
}
}

// ---------------------------------------------------------------- 打开

bool CInkWikiWindow::open(std::optional<WikiEntryKey> target)
{
	if(!inkLayout().isStruct() || !wikiRules()->enabled)
		return false;
	if(!target)
	{
		ENGINE->windows().createAndPushWindow<CInkWikiWindow>(std::nullopt);
		return true;
	}
	// 外部按 WikiEntryKey 跳转：换成本窗口的类与实体序号，收录不到的交给原版百科
	std::optional<std::pair<Kind, int>> where;
	const std::string & key = target->entryName;
	switch(target->category)
	{
		case WikiCategory::CREATURE:
			for(const auto & creature : LIBRARY->creh->objects)
				if(creature && creature->getJsonKey() == key)
					where = std::make_pair(Kind::CREATURE, creature->getIndex());
			break;
		case WikiCategory::HERO:
			for(const auto & hero : LIBRARY->heroh->objects)
				if(hero && hero->getJsonKey() == key)
					where = std::make_pair(Kind::HERO, hero->getIndex());
			break;
		case WikiCategory::ARTIFACT:
			for(const auto & artifact : LIBRARY->arth->objects)
				if(artifact && artifact->getJsonKey() == key)
					where = std::make_pair(Kind::ARTIFACT, artifact->getIndex());
			break;
		case WikiCategory::SPELL:
			for(const auto & spell : LIBRARY->spellh->objects)
				if(spell && spell->getJsonKey() == key)
					where = std::make_pair(Kind::SPELL, spell->getIndex());
			break;
		case WikiCategory::SKILL:
			for(const auto & skill : LIBRARY->skillh->objects)
				if(skill && skill->getJsonKey() == key)
					where = std::make_pair(Kind::SKILL, skill->getIndex());
			break;
		case WikiCategory::TERRAIN:
			for(const auto & terrain : LIBRARY->terrainTypeHandler->objects)
				if(terrain && terrain->getJsonKey() == key)
					where = std::make_pair(Kind::TERRAIN, terrain->getIndex());
			break;
		case WikiCategory::TOWN:
			where = std::make_pair(Kind::SCHOOL, -1);
			break;
		default:
			return false;
	}
	if(!where)
		return false;
	auto window = std::make_shared<CInkWikiWindow>(where);
	// 兵种跳转时：修仙兵种在“兵种”，其余在“妖兽”；都不在（原版兵种）就交回原版
	if(window->category == Kind::COUNT)
		return false;
	ENGINE->windows().pushWindow(window);
	return true;
}

// ---------------------------------------------------------------- 构造

CInkWikiWindow::CInkWikiWindow(std::optional<std::pair<Kind, int>> target)
	: CWindowObject(0, ImagePath::fromJson(inkLayout()["background"]))
	, alive(std::make_shared<bool>(true))
{
	OBJECT_CONSTRUCTION;
	const JsonNode & layout = inkLayout();
	center();
	collect();

	// 默认看兵种，选剑修炼气
	selected.fill(0);
	if(const auto * qi = cultivator(1, 1, 0))
		selected[static_cast<size_t>(Kind::CREATURE)] = findCreature(qi->getIndex()).second;
	if(target)
	{
		if(target->first == Kind::CREATURE)
		{
			const auto [kind, index] = findCreature(target->second);
			category = kind;
			if(index >= 0)
				selected[static_cast<size_t>(kind)] = index;
		}
		else
		{
			category = target->first;
			const auto & list = entries[static_cast<size_t>(category)];
			bool found = target->second < 0;
			for(size_t i = 0; i < list.size(); ++i)
				if(list[i].id == target->second)
				{
					selected[static_cast<size_t>(category)] = static_cast<int>(i);
					found = true;
				}
			if(!found)
				category = Kind::COUNT;
		}
		if(category == Kind::COUNT)
			return;
	}

	// 常驻件：返回（左上圆钮、右下大键）、搜索框
	const JsonNode & backNode = layout["back"];
	fixedParts.push_back(std::make_shared<CButton>(WidgetLayout::point(backNode, Point()), AnimationPath::fromJson(backNode["image"]), CButton::tooltip(), [this]() { close(); }));
	const JsonNode & closeNode = layout["close"];
	fixedParts.push_back(std::make_shared<CButton>(WidgetLayout::point(closeNode, Point()), AnimationPath::fromJson(closeNode["image"]), CButton::tooltip(), [this]() { close(); },
		EShortcut::GLOBAL_CANCEL));

	const JsonNode & searchNode = layout["search"];
	searchHint = label(searchNode["hint"], inkText("search"));
	searchInput = std::make_shared<CTextInput>(Rect(WidgetLayout::point(searchNode, Point()), Point(number(searchNode["w"], 200), number(searchNode["h"], 18))),
		WidgetLayout::font(searchNode["font"], FONT_SMALL), ETextAlignment::CENTERLEFT, false);
	searchInput->setColor(WidgetLayout::color(searchNode["color"], Colors::WHITE));
	std::weak_ptr<bool> token = alive;
	searchInput->setCallback([this, token](const std::string & text)
	{
		if(auto live = token.lock(); !live || !*live)
			return;
		query = text;
		page = 0;
		build();
	});
	build();
}

CInkWikiWindow::~CInkWikiWindow()
{
	*alive = false;
}

std::function<void()> CInkWikiWindow::guarded(std::function<void()> action)
{
	std::weak_ptr<bool> token = alive;
	return [token, action]()
	{
		ENGINE->dispatchMainThread([token, action]()
		{
			if(auto live = token.lock(); live && *live)
				action();
		});
	};
}

// ---------------------------------------------------------------- 数据

void CInkWikiWindow::collect()
{
	const auto rules = wikiRules();
	auto add = [this](Kind kind, Entry entry)
	{
		entry.kind = kind;
		entry.search = entry.name + " " + entry.subtitle + " " + entry.search;
		entries[static_cast<size_t>(kind)].push_back(std::move(entry));
	};
	auto schoolName = [&rules](int school) -> std::string
	{
		const auto * s = rules->school(school);
		return s ? s->name : std::string();
	};

	// 名词：各模组 config/wikiGlossary.json 的条目（自定义分类也并进来），按名字排
	{
		const JsonNode glossary = JsonUtils::assembleFromFiles("config/wikiGlossary.json");
		std::vector<Entry> list;
		for(const auto & [id, node] : glossary["entries"].Struct())
		{
			Entry entry;
			entry.key = id;
			entry.name = translated(node["name"].String());
			entry.text = translated(node["description"].String());
			entry.search = entry.text;
			list.push_back(entry);
		}
		std::sort(list.begin(), list.end(), [](const Entry & a, const Entry & b) { return a.name < b.name; });
		for(size_t i = 0; i < list.size(); ++i)
		{
			list[i].id = static_cast<int>(i);
			add(Kind::GLOSSARY, list[i]);
		}
	}

	// 宗门：六流派
	for(int i = 1; i < static_cast<int>(rules->schools.size()); ++i)
	{
		Entry entry;
		entry.id = i;
		entry.key = rules->schools[i].key;
		entry.name = rules->schools[i].name;
		const GameResID resource = rules->schoolResource(i, -1);
		if(resource.hasValue())
			entry.subtitle = resource.toResource()->getNameTranslated();
		add(Kind::SCHOOL, entry);
	}

	// 修士：职业属于某流派的
	{
		std::vector<std::pair<int, Entry>> list;
		for(const auto & hero : LIBRARY->heroh->objects)
		{
			if(!hero || hero->special || !hero->heroClass)
				continue;
			const int school = rules->schoolOfHeroClass(hero->heroClass->getId());
			if(school <= 0)
				continue;
			Entry entry;
			entry.id = hero->getIndex();
			entry.key = hero->getJsonKey();
			entry.name = hero->getNameTranslated();
			entry.subtitle = schoolName(school);
			entry.search = hero->getSpecialtyNameTranslated() + " " + hero->getBiographyTranslated();
			list.emplace_back(school, entry);
		}
		std::stable_sort(list.begin(), list.end(), [](const auto & a, const auto & b) { return a.first != b.first ? a.first < b.first : a.second.name < b.second.name; });
		for(auto & item : list)
			add(Kind::HERO, item.second);
	}

	// 兵种（修仙兵种：凡人 + 六流派各境界分支）与妖兽（修仙模组里的其余兵种：野外妖兽、本命灵兽）；英雄肉身不列
	{
		const auto commanders = commanderCreatures();
		std::vector<std::tuple<int, int, int, Entry>> cultivators;
		std::vector<std::pair<int, Entry>> beasts;
		for(const auto & creature : LIBRARY->creh->objects)
		{
			if(!creature || commanders.count(creature->getId()))
				continue;
			const auto c = CreatureCultivation::of(creature.get());
			Entry entry;
			entry.id = creature->getIndex();
			entry.key = creature->getJsonKey();
			entry.name = creature->getNameSingularTranslated();
			entry.search = creature->getDescriptionTranslated();
			if(c.isCultivator() && (c.school > 0 || c.realm == 0))
			{
				entry.subtitle = c.realm == 0 ? translated("vcmi.inkHud.realm.0") : schoolName(c.school) + " " + translated("vcmi.inkHud.realm." + std::to_string(c.realm));
				cultivators.emplace_back(c.school, c.realm, c.branch, entry);
			}
			else if(creature->getModScope() == "cultivation-core")
			{
				entry.subtitle = inkText(c.spiritBeast ? "spiritBeast" : "wildBeast");
				beasts.emplace_back(creature->getLevel() + (c.spiritBeast ? 100 : 0), entry);
			}
		}
		std::stable_sort(cultivators.begin(), cultivators.end(), [](const auto & a, const auto & b)
		{
			return std::tie(std::get<0>(a), std::get<1>(a), std::get<2>(a)) < std::tie(std::get<0>(b), std::get<1>(b), std::get<2>(b));
		});
		for(auto & item : cultivators)
			add(Kind::CREATURE, std::get<3>(item));
		std::stable_sort(beasts.begin(), beasts.end(), [](const auto & a, const auto & b) { return a.first < b.first; });
		for(auto & item : beasts)
			add(Kind::BEAST, item.second);
	}

	// 法宝：全部，按品级、名字
	{
		std::vector<Entry> list;
		for(const auto & artifact : LIBRARY->arth->objects)
		{
			if(!artifact)
				continue;
			Entry entry;
			entry.id = artifact->getIndex();
			entry.key = artifact->getJsonKey();
			entry.name = artifact->getNameTranslated();
			entry.subtitle = inkText("grade." + std::to_string(gradeOf(artifact.get())));
			entry.search = artifact->getDescriptionTranslated();
			list.push_back(entry);
		}
		std::stable_sort(list.begin(), list.end(), [](const Entry & a, const Entry & b)
		{
			const int ga = gradeOf(ArtifactID(a.id).toArtifact());
			const int gb = gradeOf(ArtifactID(b.id).toArtifact());
			return ga != gb ? ga < gb : a.name < b.name;
		});
		for(auto & entry : list)
			add(Kind::ARTIFACT, entry);
	}

	// 法术：去掉专属与兵种技能（修仙模组把原版法术都设成了专属）
	for(const auto & spell : LIBRARY->spellh->objects)
	{
		if(!spell || spell->isSpecial() || spell->isCreatureAbility())
			continue;
		Entry entry;
		entry.id = spell->getIndex();
		entry.key = spell->getJsonKey();
		entry.name = spell->getNameTranslated();
		entry.subtitle = format("spell.level", {}, {spell->getLevel()});
		entry.search = spell->getDescriptionTranslated(0);
		add(Kind::SPELL, entry);
	}

	// 功法：去掉模组禁用的（标了 special）
	for(const auto & skill : LIBRARY->skillh->objects)
	{
		if(!skill || skill->isSpecial())
			continue;
		Entry entry;
		entry.id = skill->getIndex();
		entry.key = skill->getJsonKey();
		entry.name = skill->getNameTranslated();
		entry.search = skill->getDescriptionTranslated(1) + " " + skill->getDescriptionTranslated(3);
		add(Kind::SKILL, entry);
	}

	// 地形
	for(const auto & terrain : LIBRARY->terrainTypeHandler->objects)
	{
		if(!terrain || terrain->getNameTranslated().empty())
			continue;
		Entry entry;
		entry.id = terrain->getIndex();
		entry.key = terrain->getJsonKey();
		entry.name = terrain->getNameTranslated();
		entry.subtitle = terrain->moveCost > 0 ? format("terrain.cost", {}, {terrain->moveCost}) : std::string();
		add(Kind::TERRAIN, entry);
	}
}

std::pair<Kind, int> CInkWikiWindow::findCreature(int creatureId) const
{
	for(Kind kind : {Kind::CREATURE, Kind::BEAST})
	{
		const auto & list = entries[static_cast<size_t>(kind)];
		for(size_t i = 0; i < list.size(); ++i)
			if(list[i].id == creatureId)
				return {kind, static_cast<int>(i)};
	}
	return {Kind::COUNT, -1};
}

std::vector<int> CInkWikiWindow::filtered() const
{
	std::vector<int> result;
	const auto & list = entries[static_cast<size_t>(category)];
	for(size_t i = 0; i < list.size(); ++i)
		if(query.empty() || list[i].search.find(query) != std::string::npos)
			result.push_back(static_cast<int>(i));
	return result;
}

void CInkWikiWindow::select(Kind kind, int index)
{
	if(category != kind)
	{
		category = kind;
		page = 0;
	}
	selected[static_cast<size_t>(kind)] = index;
	build();
}

// ---------------------------------------------------------------- 重建

void CInkWikiWindow::build()
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	const JsonNode & layout = inkLayout();

	int total = 0;
	for(const auto & list : entries)
		total += static_cast<int>(list.size());
	parts.push_back(label(layout["subtitle"], format("subtitle", {}, {total})));
	searchHint->setEnabled(query.empty());
	for(size_t k = 0; k < entries.size(); ++k)
		selected[k] = entries[k].empty() ? 0 : std::clamp(selected[k], 0, static_cast<int>(entries[k].size()) - 1);
	// 搜索时选中的条目不在结果里，就改选第一条结果，右栏跟着换
	if(!query.empty())
	{
		const auto matches = filtered();
		auto & current = selected[static_cast<size_t>(category)];
		if(!matches.empty() && std::find(matches.begin(), matches.end(), current) == matches.end())
			current = matches.front();
	}

	buildCategories();
	if(category == Kind::CREATURE && query.empty())
		buildCreatureGrid();
	else
		buildTiles();
	buildDetail();
	redraw();
}

void CInkWikiWindow::buildCategories()
{
	const JsonNode & node = inkLayout()["categories"];
	const Point origin = WidgetLayout::point(node, Point());
	const int step = number(node["step"], 40);
	const auto & keys = node["keys"].Vector();
	for(size_t i = 0; i < keys.size() && i < static_cast<size_t>(Kind::COUNT); ++i)
	{
		const Kind kind = static_cast<Kind>(i);
		const bool on = kind == category;
		const Point at = origin + Point(0, static_cast<int>(i) * step);
		if(on)
		{
			const JsonNode & brush = node["brush"];
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(brush["image"]), at + Point(number(brush["dx"]), number(brush["dy"]))));
			const JsonNode & mark = node["mark"];
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(mark["image"]), at + Point(number(mark["dx"]), number(mark["dy"]))));
		}
		const JsonNode & nameNode = node["name"];
		parts.push_back(label(nameNode, inkText("category." + keys[i].String()), at + Point(on ? number(nameNode["selectedDx"]) : 0, on ? number(nameNode["selectedDy"]) : 0),
			ETextAlignment::TOPLEFT, on ? nameNode["selectedColor"] : nameNode["color"]));
		const JsonNode & countNode = node["count"];
		parts.push_back(label(countNode, std::to_string(entries[i].size()), Point(number(countNode["x"]), at.y + number(countNode["dy"])), ETextAlignment::TOPRIGHT,
			on ? countNode["selectedColor"] : countNode["color"]));
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at + Point(number(node["hitX"]), number(node["hitY"])), Point(number(node["hitW"], 120), number(node["hitH"], 34))),
			guarded([this, kind]()
			{
				if(category == kind)
					return;
				category = kind;
				page = 0;
				build();
			}), nullptr, inkText("category." + inkLayout()["categories"]["keys"].Vector()[static_cast<size_t>(kind)].String())));
	}
}

void CInkWikiWindow::buildCreatureGrid()
{
	const JsonNode & layout = inkLayout();
	const auto rules = wikiRules();

	// 流派签：全部 + 六流派
	const JsonNode & pills = layout["pills"];
	const Point pillAt = WidgetLayout::point(pills, Point());
	const auto & pillItems = pills["items"].Vector();
	for(size_t i = 0; i < pillItems.size(); ++i)
	{
		const int pillSchool = number(pillItems[i]["school"]);
		const bool on = pillSchool == school;
		auto button = std::make_shared<CButton>(pillAt + Point(static_cast<int>(std::lround(i * pills["step"].Float())), 0),
			AnimationPath::fromJson(pillItems[i][on ? "on" : "off"]), CButton::tooltip(), guarded([this, pillSchool]()
			{
				school = pillSchool;
				build();
			}));
		parts.push_back(button);
	}

	const JsonNode & grid = layout["grid"];
	const Point origin = WidgetLayout::point(grid, Point());
	const double colStep = grid["colStep"].Float();
	const double rowStep = grid["rowStep"].Float();
	const int size = number(grid["size"], 47);
	const int inset = number(grid["inset"], 2);
	const auto & frames = grid["frames"].Vector();
	const Entry * current = nullptr;
	if(category == Kind::CREATURE)
	{
		const auto & list = entries[static_cast<size_t>(Kind::CREATURE)];
		const int index = selected[static_cast<size_t>(Kind::CREATURE)];
		if(index >= 0 && index < static_cast<int>(list.size()))
			current = &list[index];
	}
	const auto currentInfo = current ? CreatureCultivation::of(CreatureID(current->id)) : CreatureCultivation();

	// 境界表头
	const JsonNode & header = grid["header"];
	for(int realm = 1; realm <= 5; ++realm)
	{
		const int cx = origin.x + static_cast<int>(std::lround((realm - 1) * colStep)) + size / 2;
		parts.push_back(label(header, translated("vcmi.inkHud.realm." + std::to_string(realm)), Point(cx, number(header["y"])), ETextAlignment::TOPCENTER));
	}

	auto cell = [&](const CCreature * creature, const Point & at, int realm, bool highlight)
	{
		if(!creature)
			return;
		const auto & frame = frames.at(std::clamp(realm, 0, static_cast<int>(frames.size()) - 1));
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frame), at));
		parts.push_back(std::make_shared<CCoverImage>(creatureFace(creature), Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		if(highlight)
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(grid["selected"]), at + Point(number(grid["selectedDx"]), number(grid["selectedDy"]))));
		const int creatureId = creature->getIndex();
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(size, size)), guarded([this, creatureId]()
		{
			const auto [kind, index] = findCreature(creatureId);
			if(index >= 0)
				select(kind, index);
		}), [creature]() { CRClickPopup::createAndPush(creature->getNameSingularTranslated() + "\n\n" + creature->getDescriptionTranslated()); },
			creature->getNameSingularTranslated()));
	};
	auto seal = [&](const std::string & key, int rowY)
	{
		const JsonNode & sealNode = grid["seal"];
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(sealNode["images"][key]), Point(number(sealNode["x"]), rowY + number(sealNode["dy"]))));
	};
	auto rowLine = [&](int rowY)
	{
		const JsonNode & line = grid["line"];
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(line["image"]), Point(number(line["x"]), rowY + number(line["dy"]))));
	};

	if(school == 0)
	{
		// 六流派 × 五境界，筑基起各取第一条分支；选中的格子按（流派、境界）亮
		const auto & order = grid["schools"].Vector();
		for(size_t r = 0; r < order.size(); ++r)
		{
			const int s = static_cast<int>(order[r].Integer());
			const int rowY = origin.y + static_cast<int>(std::lround(r * rowStep));
			seal(std::to_string(s), rowY);
			for(int realm = 1; realm <= 5; ++realm)
			{
				const Point at(origin.x + static_cast<int>(std::lround((realm - 1) * colStep)), rowY);
				const bool on = current && currentInfo.school == s && currentInfo.realm == realm;
				const int branch = on && realm >= 2 ? currentInfo.branch : 1;
				cell(cultivator(s, realm, realm >= 2 ? branch : 0), at, realm, on);
			}
			if(r + 1 < order.size())
				rowLine(rowY);
		}
		// 凡人一行
		const JsonNode & mortal = grid["mortal"];
		const int rowY = number(mortal["y"]);
		seal("0", rowY);
		const CCreature * mortalCreature = cultivator(0, 0, 0);
		cell(mortalCreature, Point(origin.x, rowY), 0, current && currentInfo.realm == 0);
		parts.push_back(label(mortal["note"], inkText("mortalNote"), Point(origin.x + number(mortal["note"]["dx"]), rowY + number(mortal["note"]["dy"]))));
	}
	else
	{
		// 一个流派：三条分支 × 五境界；炼气不分支，只画在第一行
		const JsonNode & branchNode = grid["branch"];
		for(int branch = 1; branch <= 3; ++branch)
		{
			const int rowY = origin.y + static_cast<int>(std::lround((branch - 1) * rowStep));
			if(const auto * foundation = cultivator(school, 2, branch))
				parts.push_back(label(branchNode, branchName(foundation, 2), Point(number(branchNode["x"]), rowY + number(branchNode["dy"])), ETextAlignment::TOPLEFT,
					branchNode["colors"][std::to_string(school)]));
			for(int realm = 1; realm <= 5; ++realm)
			{
				if(realm == 1 && branch > 1)
					continue;
				const Point at(origin.x + static_cast<int>(std::lround((realm - 1) * colStep)), rowY);
				const bool on = current && currentInfo.school == school && currentInfo.realm == realm && (realm == 1 || currentInfo.branch == branch);
				cell(cultivator(school, realm, realm >= 2 ? branch : 0), at, realm, on);
			}
			if(branch < 3)
				rowLine(rowY);
		}
		if(const auto * s = rules->school(school))
		{
			const JsonNode & note = grid["schoolNote"];
			parts.push_back(label(note, format("schoolNote", {s->name}), WidgetLayout::point(note, Point())));
		}
	}
}

void CInkWikiWindow::buildTiles()
{
	const JsonNode & tiles = inkLayout()["tiles"];
	const auto indices = filtered();
	const int cols = number(tiles["cols"], 7);
	const int rows = number(tiles["rows"], 5);
	const int perPage = cols * rows;
	const int pages = std::max(1, (static_cast<int>(indices.size()) + perPage - 1) / perPage);
	page = std::clamp(page, 0, pages - 1);

	if(indices.empty())
	{
		parts.push_back(label(tiles["empty"], inkText(query.empty() ? "empty" : "noMatch")));
		return;
	}
	const Point origin = WidgetLayout::point(tiles, Point());
	const int size = number(tiles["size"], 44);
	const int inset = number(tiles["inset"], 3);
	const JsonNode & nameNode = tiles["name"];
	const int nameW = number(nameNode["w"], 62);
	const auto & list = entries[static_cast<size_t>(category)];
	const int current = selected[static_cast<size_t>(category)];
	const bool textOnly = category == Kind::GLOSSARY;
	for(int slot = 0; slot < perPage; ++slot)
	{
		const int position = page * perPage + slot;
		if(position >= static_cast<int>(indices.size()))
			break;
		const int index = indices[position];
		const Entry & entry = list[index];
		const bool on = index == current;
		const Point at = origin + Point(static_cast<int>(std::lround((slot % cols) * tiles["colStep"].Float())),
			static_cast<int>(std::lround((slot / cols) * tiles["rowStep"].Float())));
		const Point iconAt = at + Point((nameW - size) / 2, 0);
		if(!textOnly)
		{
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(tiles[on ? "selected" : "frame"]), iconAt));
			if(auto icon = entryIcon(entry))
				parts.push_back(std::make_shared<CCoverImage>(icon, Rect(iconAt + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
		}
		// 名字太长时截短，悬停看全名
		std::string name = entry.name;
		const EFonts font = WidgetLayout::font(nameNode["font"], FONT_TINY);
		while(name.size() > 3 && textWidth(nameNode, name, FONT_TINY) > nameW)
			TextOperations::trimRightUnicode(name, 1);
		if(name != entry.name)
		{
			TextOperations::trimRightUnicode(name, 1);
			name += "…";
		}
		parts.push_back(std::make_shared<CLabel>(at.x + nameW / 2, at.y + (textOnly ? 0 : number(nameNode["dy"])), font, ETextAlignment::TOPCENTER,
			WidgetLayout::color(on ? nameNode["selectedColor"] : nameNode["color"], Colors::WHITE), name));
		const Kind kind = category;
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(nameW, textOnly ? 18 : number(tiles["rowStep"], 72) - 4)), guarded([this, kind, index]() { select(kind, index); }),
			nullptr, entry.name));
	}

	if(pages > 1)
	{
		const JsonNode & pager = inkLayout()["pager"];
		parts.push_back(std::make_shared<CButton>(WidgetLayout::point(pager["prev"], Point()), AnimationPath::fromJson(pager["prev"]["image"]), CButton::tooltip(),
			guarded([this]() { if(page > 0) { --page; build(); } })));
		parts.push_back(std::make_shared<CButton>(WidgetLayout::point(pager["next"], Point()), AnimationPath::fromJson(pager["next"]["image"]), CButton::tooltip(),
			guarded([this, pages]() { if(page + 1 < pages) { ++page; build(); } })));
		parts.push_back(label(pager["text"], format("pager", {}, {page + 1, pages}), WidgetLayout::point(pager["text"], Point()), ETextAlignment::TOPCENTER));
	}
}

// ---------------------------------------------------------------- 详情

void CInkWikiWindow::buildDetail()
{
	const auto & list = entries[static_cast<size_t>(category)];
	int index = selected[static_cast<size_t>(category)];
	if(list.empty())
		return;
	index = std::clamp(index, 0, static_cast<int>(list.size()) - 1);
	selected[static_cast<size_t>(category)] = index;
	const Entry & entry = list[index];
	switch(category)
	{
		case Kind::CREATURE:
		case Kind::BEAST: detailCreature(entry); break;
		case Kind::HERO: detailHero(entry); break;
		case Kind::ARTIFACT: detailArtifact(entry); break;
		case Kind::SPELL: detailSpell(entry); break;
		case Kind::SKILL: detailSkill(entry); break;
		case Kind::TERRAIN: detailTerrain(entry); break;
		case Kind::SCHOOL: detailSchool(entry); break;
		case Kind::GLOSSARY: detailGlossary(entry); break;
		default: break;
	}

	// 非兵种页：‹ 上一条　下一条 ›（按当前筛选的顺序）
	if(category != Kind::CREATURE)
	{
		const auto indices = filtered();
		const auto it = std::find(indices.begin(), indices.end(), index);
		const int position = it == indices.end() ? -1 : static_cast<int>(it - indices.begin());
		const Kind kind = category;
		std::function<void()> prev;
		std::function<void()> next;
		if(position > 0)
		{
			const int target = indices[position - 1];
			prev = [this, kind, target]() { select(kind, target); };
		}
		if(position >= 0 && position + 1 < static_cast<int>(indices.size()))
		{
			const int target = indices[position + 1];
			next = [this, kind, target]() { select(kind, target); };
		}
		addNavButtons(inkText("prevEntry"), prev, inkText("nextEntry"), next);
	}
}

void CInkWikiWindow::addTitle(const std::string & title, const std::string & sealKey, const std::string & caption)
{
	const JsonNode & detail = inkLayout()["detail"];
	parts.push_back(label(detail["title"], title));
	const JsonNode & sealNode = detail["seal"];
	int captionX = number(detail["caption"]["x"]);
	if(!sealKey.empty() && sealNode["images"][sealKey].isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(sealNode["images"][sealKey]), WidgetLayout::point(sealNode, Point())));
	else
		captionX = number(sealNode["x"]);
	if(!caption.empty())
		parts.push_back(label(detail["caption"], caption, Point(captionX, number(detail["caption"]["y"]))));
}

void CInkWikiWindow::addStats(const std::vector<std::pair<std::string, std::string>> & stats)
{
	const JsonNode & node = inkLayout()["detail"]["stats"];
	const auto & xs = node["x"].Vector();
	const int y = number(node["y"]);
	const int step = number(node["step"], 24);
	for(size_t i = 0; i < stats.size(); ++i)
	{
		const Point at(static_cast<int>(xs[i % xs.size()].Integer()), y + static_cast<int>(i / xs.size()) * step);
		parts.push_back(label(node["label"], stats[i].first, at));
		const int dx = textWidth(node["label"], stats[i].first) + number(node["value"]["gap"], 7);
		parts.push_back(label(node["value"], stats[i].second, at + Point(dx, number(node["value"]["dy"]))));
	}
}

void CInkWikiWindow::addTraits(const std::string & heading, const std::vector<std::pair<std::string, std::string>> & traits, const std::string & body)
{
	const JsonNode & node = inkLayout()["detail"]["traits"];
	const int x = number(node["x"]);
	const int width = number(node["w"], 356);
	const int bottom = number(node["bottom"], 418);
	int y = number(node["y"]);
	if(!heading.empty())
	{
		parts.push_back(label(node["heading"], heading, Point(x, y)));
		y += number(node["headingH"], 19);
	}
	bool cut = false;
	// 一段文字按宽度折行排下去；排不下的截掉、最后一行加“…”，右键看全文
	auto flow = [&](const JsonNode & style, const std::string & text, int indent, int firstIndent)
	{
		const EFonts font = WidgetLayout::font(style["font"], FONT_TINY);
		const int lh = lineHeight(style, FONT_TINY);
		auto lines = CMessage::breakText(text, std::max(20, width - firstIndent), font);
		if(lines.size() > 1)
		{
			// 首行之后按整宽重折
			const std::string rest = text.substr(std::min(text.size(), lines.front().size()));
			auto more = CMessage::breakText(rest, std::max(20, width - indent), font);
			lines.resize(1);
			lines.insert(lines.end(), more.begin(), more.end());
		}
		for(size_t i = 0; i < lines.size(); ++i)
		{
			if(y + lh > bottom)
			{
				cut = true;
				return;
			}
			std::string line = lines[i];
			if(y + 2 * lh > bottom && i + 1 < lines.size())
			{
				TextOperations::trimRightUnicode(line, 1);
				line += "…";
				cut = true;
			}
			parts.push_back(std::make_shared<CLabel>(x + (i == 0 ? firstIndent : indent), y, font, ETextAlignment::TOPLEFT, WidgetLayout::color(style["color"], Colors::WHITE), line));
			y += lh;
			if(cut)
				return;
		}
	};
	for(const auto & [name, description] : traits)
	{
		if(cut)
			break;
		const int nameW = name.empty() ? 0 : textWidth(node["name"], name, FONT_TINY) + number(node["nameGap"], 9);
		if(!name.empty())
			parts.push_back(label(node["name"], name, Point(x, y)));
		if(description.empty())
			y += lineHeight(node["name"], FONT_TINY);
		else
			flow(node["desc"], description, 0, nameW);
		y += number(node["gap"], 3);
	}
	if(!body.empty() && !cut)
	{
		y += number(node["bodyGap"], 6);
		flow(node["body"], body, 0, 0);
	}
	if(cut)
	{
		std::string full;
		for(const auto & [name, description] : traits)
			full += (name.empty() ? "" : "{" + name + "}  ") + description + "\n";
		full += "\n" + body;
		parts.push_back(std::make_shared<CInkHotspot>(Rect(x, number(node["y"]), width, bottom - number(node["y"])), nullptr, [full]() { CRClickPopup::createAndPush(full); }));
	}
}

void CInkWikiWindow::addCreatureCard(const JsonNode & node, const std::string & heading, const CCreature * creature, const std::string & line)
{
	parts.push_back(label(node["heading"], heading));
	const JsonNode & card = node["card"];
	const Point at = WidgetLayout::point(card, Point());
	const int size = number(card["size"], 40);
	if(!creature)
	{
		parts.push_back(label(node["line"], line, at + Point(0, number(node["noneDy"], 8))));
		return;
	}
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(card["frame"]), at));
	parts.push_back(std::make_shared<CCoverImage>(creatureFace(creature), Rect(at + Point(2, 2), Point(size - 4, size - 4))));
	parts.push_back(label(node["name"], creature->getNameSingularTranslated(), at + Point(number(node["name"]["dx"]), number(node["name"]["dy"]))));
	parts.push_back(label(node["line"], line, at + Point(number(node["line"]["dx"]), number(node["line"]["dy"]))));
	const int creatureId = creature->getIndex();
	parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(number(node["hitW"], 160), size)), guarded([this, creatureId]()
	{
		const auto [kind, index] = findCreature(creatureId);
		if(index >= 0)
		{
			if(kind == Kind::CREATURE)
			{
				// 跳到别的流派时，流派签跟着换（看“全部”时不动）
				const auto c = CreatureCultivation::of(CreatureID(creatureId));
				if(school != 0 && c.school > 0)
					school = c.school;
			}
			select(kind, index);
		}
	}), nullptr, creature->getNameSingularTranslated()));
}

void CInkWikiWindow::addNavButtons(const std::string & prevText, std::function<void()> prev, const std::string & nextText, std::function<void()> next)
{
	const JsonNode & detail = inkLayout()["detail"];
	const JsonNode & text = detail["navText"];
	auto make = [&](const JsonNode & node, const std::string & caption, std::function<void()> action)
	{
		auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(node["image"]), CButton::tooltip(),
			action ? guarded(action) : std::function<void()>([]() {}));
		button->setTextOverlay(caption, WidgetLayout::font(text["font"], FONT_SMALL), WidgetLayout::color(action ? text["color"] : text["blockedColor"], Colors::WHITE));
		if(!action)
			button->block(true);
		parts.push_back(button);
	};
	make(detail["prev"], prevText, prev);
	make(detail["next"], nextText, next);
}

void CInkWikiWindow::addFigureIcon(std::shared_ptr<IImage> image, int frameGrade)
{
	if(!image)
		return;
	const JsonNode & node = inkLayout()["detail"]["icon"];
	const int size = number(node["size"], 88);
	const Point at(number(node["cx"]) - size / 2, number(node["cy"]) - size / 2);
	const auto & frames = node["frames"].Vector();
	if(frameGrade >= 0 && frameGrade < static_cast<int>(frames.size()))
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(frames[frameGrade]), at - Point(number(node["frameInset"], 4), number(node["frameInset"], 4))));
	parts.push_back(std::make_shared<CCoverImage>(image, Rect(at, Point(size, size))));
}

void CInkWikiWindow::detailCreature(const Entry & entry)
{
	const JsonNode & detail = inkLayout()["detail"];
	const CCreature * creature = CreatureID(entry.id).toCreature();
	const auto c = CreatureCultivation::of(creature);

	// 形象：战斗动画（裁到形象区）
	const JsonNode & figure = detail["figure"];
	if(!creature->animDefName.empty())
	{
		auto anim = std::make_shared<CCreatureAnim>(number(figure["x"]), number(figure["y"]), creature->animDefName);
		anim->clipRect(number(figure["clipX"]) - (creature->isDoubleWide() ? number(figure["wideShift"]) : 0), number(figure["clipY"]), number(figure["w"]), number(figure["h"]));
		anim->startPreview(false);
		parts.push_back(anim);
	}

	// 名字、印、“几阶 · 近战 / 远程 · 飞行”
	const std::string sealKey = c.isCultivator() ? std::to_string(c.school) : (c.spiritBeast ? "spirit" : "beast");
	std::string caption = c.realm == 0 ? translated("vcmi.inkHud.realm.0") : WidgetLayout::chineseNumber(InkHud::creatureTier(creature)) + inkText("tier");
	caption += inkText("separator") + inkText(creature->hasBonusOfType(BonusType::SHOOTER) ? "ranged" : "melee");
	if(creature->hasBonusOfType(BonusType::FLYING))
		caption += inkText("separator") + inkText("flying");
	addTitle(entry.name, sealKey, caption);

	// 筑基起的修仙兵种：三条分支签，点了换同境界的另一条
	if(c.isCultivator() && c.school > 0 && c.realm >= 2)
	{
		const JsonNode & branches = detail["branches"];
		const Point at = WidgetLayout::point(branches, Point());
		for(int branch = 1; branch <= 3; ++branch)
		{
			const CCreature * other = cultivator(c.school, c.realm, branch);
			if(!other)
				continue;
			const bool on = branch == c.branch;
			const int otherId = other->getIndex();
			auto button = std::make_shared<CButton>(at + Point((branch - 1) * number(branches["step"], 46), 0), AnimationPath::fromJson(branches[on ? "on" : "off"]),
				CButton::tooltip(), guarded([this, otherId]()
				{
					const auto [kind, index] = findCreature(otherId);
					if(index >= 0)
						select(kind, index);
				}));
			button->setTextOverlay(branchName(other, c.realm), WidgetLayout::font(branches["font"], FONT_TINY),
				WidgetLayout::color(on ? branches["onColor"] : branches["offColor"], Colors::WHITE));
			parts.push_back(button);
		}
	}

	// 数值
	const std::string dash = "–";
	std::string damage = std::to_string(creature->getBaseDamageMin());
	if(creature->getBaseDamageMax() != creature->getBaseDamageMin())
		damage += dash + std::to_string(creature->getBaseDamageMax());
	addStats({
		{inkText("stat.attack"), std::to_string(creature->getBaseAttack())},
		{inkText("stat.defense"), std::to_string(creature->getBaseDefense())},
		{inkText("stat.damage"), damage},
		{inkText("stat.hp"), std::to_string(creature->getBaseHitPoints())},
		{inkText("stat.speed"), std::to_string(creature->getBaseSpeed())},
		{inkText("stat.growth"), "+" + std::to_string(creature->getGrowth())},
	});
	// 招收费用：图标 + 数，最多三种
	{
		const JsonNode & cost = detail["cost"];
		Point at = WidgetLayout::point(cost, Point());
		parts.push_back(label(cost["label"], inkText("cost"), at));
		at.x += textWidth(cost["label"], inkText("cost")) + number(cost["gap"], 8);
		const int icon = number(cost["icon"], 16);
		int shown = 0;
		const auto & price = creature->getFullRecruitCost();
		for(int r = 0; r < static_cast<int>(price.size()) && shown < 3; ++r)
		{
			if(price[r] <= 0)
				continue;
			parts.push_back(std::make_shared<CCoverImage>(resourceIcon(GameResID(r)), Rect(at + Point(0, number(cost["iconDy"])), Point(icon, icon))));
			const std::string amount = std::to_string(price[r]);
			parts.push_back(label(cost["value"], amount, at + Point(icon + 3, number(cost["value"]["dy"]))));
			at.x += icon + 3 + textWidth(cost["value"], amount) + number(cost["gap"], 8);
			++shown;
		}
		if(shown == 0)
			parts.push_back(label(cost["value"], inkText("free"), at + Point(0, number(cost["value"]["dy"]))));
	}

	addTraits(inkText("traits"), creatureTraits(creature), creature->getDescriptionTranslated());

	// 出处：由哪种兵点化而来（凡人、妖兽写来路）
	const JsonNode & source = detail["source"];
	const CCreature * from = predecessor(creature);
	std::string sourceLine;
	if(from)
		sourceLine = inkText("source.from");
	else if(c.realm == 0)
		sourceLine = inkText("source.mortal");
	else
		sourceLine = inkText(c.spiritBeast ? "source.spirit" : "source.wild");
	addCreatureCard(source, inkText("source"), from, sourceLine);

	// 点化后：第一种升级（多条分支时注明另有几条）
	const JsonNode & upgrade = detail["upgrade"];
	const CCreature * to = nullptr;
	if(!creature->upgrades.empty())
	{
		// 多种时取（流派、分支）最小的一种：凡人 → 剑修炼气，炼气 → 第一条分支
		auto rank = [](const CreatureID & id)
		{
			const auto info = CreatureCultivation::of(id);
			return std::make_tuple(info.school, info.branch, id.getNum());
		};
		CreatureID best = *creature->upgrades.begin();
		for(const auto & id : creature->upgrades)
			if(rank(id) < rank(best))
				best = id;
		to = best.toCreature();
	}
	std::string upgradeLine;
	if(to)
	{
		std::vector<std::string> diffs;
		auto diff = [&diffs](const std::string & name, int delta)
		{
			if(delta != 0)
				diffs.push_back(name + (delta > 0 ? " +" : " ") + std::to_string(delta));
		};
		diff(inkText("stat.attack"), to->getBaseAttack() - creature->getBaseAttack());
		diff(inkText("stat.defense"), to->getBaseDefense() - creature->getBaseDefense());
		diff(inkText("stat.hp"), to->getBaseHitPoints() - creature->getBaseHitPoints());
		diff(inkText("stat.speed"), to->getBaseSpeed() - creature->getBaseSpeed());
		for(size_t i = 0; i < diffs.size() && i < 2; ++i)
			upgradeLine += (i ? "　" : "") + diffs[i];
		if(creature->upgrades.size() > 1)
			upgradeLine = format(c.realm == 0 ? "upgrade.schools" : "upgrade.branches", {}, {static_cast<int>(creature->upgrades.size())});
	}
	else
		upgradeLine = inkText("upgrade.none");
	addCreatureCard(upgrade, inkText("upgrade"), to, upgradeLine);

	// ‹ 前一境界　后一境界 ›：修仙兵种沿点化链走；妖兽按列表
	if(category == Kind::CREATURE)
	{
		auto realmName = [](const CCreature * other)
		{
			const auto info = CreatureCultivation::of(other);
			return LIBRARY->generaltexth->translate("vcmi.inkHud.realm." + std::to_string(std::max(0, info.realm)));
		};
		auto go = [this](const CCreature * other) -> std::function<void()>
		{
			if(!other)
				return nullptr;
			const int id = other->getIndex();
			return [this, id]()
			{
				const auto [kind, index] = findCreature(id);
				if(index >= 0)
					select(kind, index);
			};
		};
		addNavButtons(from ? format("prevRealm", {realmName(from)}) : inkText("prevEntry"), go(from),
			to ? format("nextRealm", {realmName(to)}) : inkText("nextEntry"), go(to));
	}
}

void CInkWikiWindow::detailHero(const Entry & entry)
{
	const JsonNode & detail = inkLayout()["detail"];
	const CHero * hero = HeroTypeID(entry.id).toHeroType();
	const auto rules = wikiRules();
	const int heroSchool = rules->schoolOfHeroClass(hero->heroClass->getId());

	// 形象：圆头像放大（模组给了圆图用圆图，否则大头像裁圆）
	const JsonNode & portrait = detail["portrait"];
	const int size = number(portrait["size"], 120);
	const Rect area(Point(number(portrait["cx"]) - size / 2, number(portrait["cy"]) - size / 2), Point(size, size));
	if(auto round = InkHud::loadRoundFace(portrait["dir"].String(), hero))
		parts.push_back(std::make_shared<CCoverImage>(round, area, true));
	else
		parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), hero->getIconIndex(), 0, EImageBlitMode::COLORKEY), area, true));
	parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(portrait["ring"]), area.topLeft() + Point(number(portrait["ringDx"]), number(portrait["ringDy"]))));

	const std::string caption = hero->heroClass->getNameTranslated() + inkText("separator") + inkText(hero->gender == EHeroGender::FEMALE ? "female" : "male");
	addTitle(entry.name, std::to_string(heroSchool), caption);

	// 四维初始值
	std::vector<std::pair<std::string, std::string>> stats;
	for(size_t i = 0; i < hero->heroClass->primarySkillInitial.size() && i < 4; ++i)
		stats.emplace_back(translated("core.priskill." + std::to_string(i)), std::to_string(hero->heroClass->primarySkillInitial[i]));
	addStats(stats);

	addTraits(inkText("specialty"), {{hero->getSpecialtyNameTranslated(), plainText(hero->getSpecialtyDescriptionTranslated())}}, hero->getBiographyTranslated());

	// 初始功法：图标 + 名与阶；模组禁用的（special）不列，一门都没有就连小标题也不画
	const JsonNode & skills = detail["skills"];
	std::vector<std::pair<const CSkill *, int>> shown;
	for(const auto & [skill, level] : hero->secSkillsInit)
		if(const auto * type = skill.toSkill(); type && !type->isSpecial())
			shown.emplace_back(type, level);
	if(!shown.empty())
		parts.push_back(label(skills["heading"], inkText("startSkills")));
	Point at = WidgetLayout::point(skills["first"], Point());
	const int icon = number(skills["icon"], 32);
	for(const auto & [type, level] : shown)
	{
		parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("SECSKILL"), type->getIconIndex(std::clamp<int>(level, 1, 3) - 1), 0, EImageBlitMode::COLORKEY),
			Rect(at, Point(icon, icon))));
		parts.push_back(label(skills["name"], type->getNameTranslated(), at + Point(icon + 6, number(skills["name"]["dy"]))));
		parts.push_back(label(skills["level"], inkText("skillLevel." + std::to_string(std::clamp<int>(level, 1, 3))), at + Point(icon + 6, number(skills["level"]["dy"]))));
		at.x += number(skills["step"], 150);
	}
}

void CInkWikiWindow::detailArtifact(const Entry & entry)
{
	const CArtifact * artifact = ArtifactID(entry.id).toArtifact();
	const int grade = gradeOf(artifact);
	addFigureIcon(entryIcon(entry), grade);
	addTitle(entry.name, "g" + std::to_string(grade), inkText("grade." + std::to_string(grade)));
	addStats({{inkText("price"), std::to_string(artifact->getPrice())}});
	addTraits(inkText("effect"), {}, plainText(artifact->getDescriptionTranslated()));
}

void CInkWikiWindow::detailSpell(const Entry & entry)
{
	const CSpell * spell = SpellID(entry.id).toSpell();
	addFigureIcon(entryIcon(entry));
	addTitle(entry.name, "", entry.subtitle);
	addStats({{inkText("spell.cost"), std::to_string(spell->getCost(0))}});
	std::vector<std::pair<std::string, std::string>> levels;
	for(int level = 1; level <= 3; ++level)
		levels.emplace_back(inkText("level." + std::to_string(level)), plainText(spell->getDescriptionTranslated(level)));
	addTraits(inkText("levels"), levels, "");
}

void CInkWikiWindow::detailSkill(const Entry & entry)
{
	const CSkill * skill = SecondarySkill(entry.id).toSkill();
	addFigureIcon(entryIcon(entry));
	addTitle(entry.name, "", inkText("skillCaption"));
	std::vector<std::pair<std::string, std::string>> levels;
	for(int level = 1; level <= 3; ++level)
		levels.emplace_back(inkText("level." + std::to_string(level)), plainText(skill->getDescriptionTranslated(level)));
	addTraits(inkText("levels"), levels, "");
}

void CInkWikiWindow::detailTerrain(const Entry & entry)
{
	const TerrainType * terrain = TerrainId(entry.id).toEntity(LIBRARY);
	addFigureIcon(entryIcon(entry));
	addTitle(entry.name, "", "");
	addStats({{inkText("terrain.move"), terrain->moveCost > 0 ? std::to_string(terrain->moveCost) : inkText("terrain.blocked")}});
	std::string body = inkText(terrain->isWater() ? "terrain.water" : (terrain->isPassable() ? "terrain.land" : "terrain.rock"));
	addTraits("", {}, body);
}

void CInkWikiWindow::detailSchool(const Entry & entry)
{
	const JsonNode & detail = inkLayout()["detail"];
	const auto rules = wikiRules();
	const auto * school = rules->school(entry.id);
	if(!school)
		return;

	// 形象：本流派金丹（第一条分支）的战斗动画
	if(const CCreature * show = cultivator(entry.id, 3, 1))
	{
		const JsonNode & figure = detail["figure"];
		auto anim = std::make_shared<CCreatureAnim>(number(figure["x"]), number(figure["y"]), show->animDefName);
		anim->clipRect(number(figure["clipX"]), number(figure["clipY"]), number(figure["w"]), number(figure["h"]));
		anim->startPreview(false);
		parts.push_back(anim);
	}
	addTitle(school->name, std::to_string(entry.id),
		entry.subtitle.empty() ? inkText("school.anyElement") : format("school.resource", {entry.subtitle}));

	// 修士几位、兵种几种
	int heroes = 0;
	for(const auto & e : entries[static_cast<size_t>(Kind::HERO)])
		if(rules->schoolOfHeroClass(HeroTypeID(e.id).toHeroType()->heroClass->getId()) == entry.id)
			++heroes;
	int units = 0;
	for(const auto & e : entries[static_cast<size_t>(Kind::CREATURE)])
		if(CreatureCultivation::of(CreatureID(e.id)).school == entry.id)
			++units;
	addStats({{inkText("school.heroes"), std::to_string(heroes)}, {inkText("school.units"), std::to_string(units)}});

	// 分支：分支名 + 筑基兵种说明的第一句
	std::vector<std::pair<std::string, std::string>> branches;
	for(int branch = 1; branch <= 3; ++branch)
		if(const CCreature * foundation = cultivator(entry.id, 2, branch))
			branches.emplace_back(branchName(foundation, 2), firstSentence(foundation->getDescriptionTranslated()));
	std::string body;
	std::vector<std::string> buildings;
	for(const auto & faction : rules->factions)
	{
		const auto * town = faction.toFaction()->town.get();
		if(!town)
			continue;
		for(const auto & building : school->specialBuildings)
			if(town->buildings.count(building))
				buildings.push_back(InkHud::buildingShortName(town->buildings.at(building)->getNameTranslated()));
		break;
	}
	buildings.erase(std::unique(buildings.begin(), buildings.end()), buildings.end());
	if(!buildings.empty())
	{
		std::string joined;
		for(const auto & name : buildings)
			joined += (joined.empty() ? "" : "、") + name;
		body = format("school.buildings", {joined});
	}
	addTraits(inkText("school.branches"), branches, body);

	// 出处 / 点化后两格改放本流派炼气与化神（第一条分支），点了跳兵种页
	addCreatureCard(detail["source"], inkText("school.first"), cultivator(entry.id, 1, 0), translated("vcmi.inkHud.realm.1"));
	addCreatureCard(detail["upgrade"], inkText("school.top"), cultivator(entry.id, 5, 1), translated("vcmi.inkHud.realm.5"));
}

void CInkWikiWindow::detailGlossary(const Entry & entry)
{
	addTitle(entry.name, "", "");
	// 名词正文用整栏：从形象区顶上排到底
	const JsonNode & node = inkLayout()["detail"]["glossary"];
	const EFonts font = WidgetLayout::font(node["font"], FONT_TINY);
	const int lh = static_cast<int>(ENGINE->renderHandler().loadFont(font)->getLineHeight());
	int y = number(node["y"]);
	const int bottom = number(node["bottom"], 520);
	for(const auto & line : CMessage::breakText(plainText(entry.text), number(node["w"], 356), font))
	{
		if(y + lh > bottom)
			break;
		parts.push_back(std::make_shared<CLabel>(number(node["x"]), y, font, ETextAlignment::TOPLEFT, WidgetLayout::color(node["color"], Colors::WHITE), line));
		y += lh;
	}
}
