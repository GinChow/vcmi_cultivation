/*
 * CultivationRules.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CultivationRules.h"

#include "../CCreatureHandler.h"
#include "../GameLibrary.h"
#include "../entities/faction/CFaction.h"
#include "../IGameSettings.h"
#include "../bonuses/BonusEnum.h"
#include "../bonuses/IBonusBearer.h"
#include "../json/JsonNode.h"
#include "../modding/IdentifierStorage.h"
#include "../modding/ModScope.h"

#include <boost/thread/mutex.hpp>

VCMI_LIB_NAMESPACE_BEGIN

namespace
{
/// 运行期按名字查标识符（规则表在模组加载完之后才解析，可以直接查）
std::optional<si32> lookup(const std::string & type, const std::string & name)
{
	if(name.empty())
		return std::nullopt;
	return LIBRARY->identifiers()->getIdentifier(ModScope::scopeGame(), type, name, true);
}

GameResID lookupResource(const std::string & name)
{
	auto id = lookup("resource", name);
	if(!id)
	{
		logMod->error("Cultivation rules: unknown resource '%s'", name);
		return GameResID::NONE;
	}
	return GameResID(*id);
}

/// 解析费用表；键 main 单独返回（流派主资源，由调用方替换）
ResourceSet parseCost(const JsonNode & node, int * mainCost = nullptr)
{
	ResourceSet result;
	for(const auto & [key, value] : node.Struct())
	{
		if(key == "main")
		{
			if(mainCost)
				*mainCost = static_cast<int>(value.Integer());
			continue;
		}
		GameResID res = lookupResource(key);
		if(res != GameResID::NONE)
			result[res] += static_cast<int>(value.Integer());
	}
	return result;
}

std::vector<int> parseIntVector(const JsonNode & node)
{
	std::vector<int> result;
	for(const auto & v : node.Vector())
		result.push_back(static_cast<int>(v.Integer()));
	return result;
}

std::vector<BuildingID> parseBuildings(const JsonNode & node, const std::string & buildingScope)
{
	std::vector<BuildingID> result;
	for(const auto & v : node.Vector())
	{
		auto id = lookup(buildingScope, v.String());
		if(!id)
			logMod->error("Cultivation rules: unknown building '%s'", v.String());
		result.push_back(id ? BuildingID(*id) : BuildingID::NONE);
	}
	return result;
}

int realmIndexByKey(const JsonNode & realms, const std::string & key)
{
	const auto & list = realms.Vector();
	for(size_t i = 0; i < list.size(); ++i)
		if(list[i].String() == key)
			return static_cast<int>(i);
	return -1;
}
}

CultivationRules::CultivationRules(const JsonNode & config)
{
	enabled = config["enabled"].Bool();
	if(!enabled)
		return;

	fingerprint = config["fingerprint"].String();
	resourceScale = std::max<int>(1, config["resourceScale"].Integer());
	heroLevelsPerRealm = std::max<int>(1, config["heroLevelsPerRealm"].Integer());
	if(!config["aiAutoManage"].isNull())
		aiAutoManage = config["aiAutoManage"].Bool();

	std::string buildingScope;
	for(const auto & f : config["factions"].Vector())
	{
		auto id = lookup("faction", f.String());
		if(!id)
		{
			logMod->error("Cultivation rules: unknown faction '%s'", f.String());
			continue;
		}
		factions.insert(FactionID(*id));
		// 建筑标识符按阵营的完整键名分组，如 building.core:castle
		if(buildingScope.empty())
			buildingScope = "building." + FactionID(*id).toEntity(LIBRARY)->getJsonKey();
	}

	for(const auto & [key, value] : config["elements"].Struct())
	{
		elements[key] = lookupResource(value.String());
		elementOrder.push_back(key);
	}
	// 五行固定顺序：金木水火土（JSON 对象本身无序，这里按约定重排）
	static const std::vector<std::string> canonicalOrder = {"metal", "wood", "water", "fire", "earth"};
	std::vector<std::string> ordered;
	for(const auto & key : canonicalOrder)
		if(elements.count(key))
			ordered.push_back(key);
	for(const auto & key : elementOrder)
		if(!vstd::contains(ordered, key))
			ordered.push_back(key);
	elementOrder = ordered;

	schools.resize(1);
	for(const auto & [key, value] : config["schools"].Struct())
	{
		School s;
		s.index = static_cast<int>(value["index"].Integer());
		s.key = key;
		s.name = value["name"].String();
		s.element = value["element"].isNull() ? "" : value["element"].String();
		s.specialBuildings = parseBuildings(value["specialBuildings"], buildingScope);
		for(const auto & hc : value["heroClasses"].Vector())
		{
			auto id = lookup("heroClass", hc.String());
			if(id)
				s.heroClasses.insert(HeroClassID(*id));
		}
		for(const auto & b : value["branches"].Vector())
			s.branches.push_back(b.String());
		if(s.index <= 0)
			continue;
		if(schools.size() <= static_cast<size_t>(s.index))
			schools.resize(s.index + 1);
		schools[s.index] = s;
	}

	const JsonNode & heroes = config["heroes"];
	if(!heroes["hideBattleImage"].isNull())
		hideBattleHeroes = heroes["hideBattleImage"].Bool();
	if(!heroes["bodyLevels"].isNull())
		heroBodyLevels = heroes["bodyLevels"].Bool();
	for(const auto & h : heroes["startingHeroes"].Vector())
	{
		auto id = lookup("hero", h.String());
		if(id)
			startingHeroes.push_back(HeroTypeID(*id));
		else
			logMod->error("Cultivation rules: unknown hero '%s'", h.String());
	}

	if(!heroes["expPerPoint"].isNull())
	{
		heroExpPerPoint = parseIntVector(heroes["expPerPoint"]);
		heroMaxProgress = std::max<int>(1, heroes["maxProgress"].Integer());
		heroQuietGain = static_cast<int>(heroes["quietGain"].Integer());
		heroQuietExp = static_cast<int>(heroes["quietExp"].Integer());
		if(!heroes["levelRewardProgress"].isNull())
			heroLevelRewardProgress = static_cast<int>(heroes["levelRewardProgress"].Integer());
		if(!heroes["learningStoneMaxRealm"].isNull())
			heroLearningStoneMaxRealm = static_cast<int>(heroes["learningStoneMaxRealm"].Integer());
		for(const auto & stage : heroes["breakthrough"].Vector())
		{
			HeroBreakthrough b;
			b.cost = parseCost(stage["cost"], &b.mainCost);
			b.turns = static_cast<int>(stage["turns"].Integer());
			heroBreakthrough.push_back(b);
		}
		heroRecruitRealm = std::max<int>(1, heroes["recruitRealm"].Integer());
		heroRecruitCost = parseCost(heroes["recruitCost"], &heroRecruitMain);
		for(const auto & [grade, points] : heroes["gradePoints"].Struct())
			heroGradePoints[grade] = static_cast<int>(points.Integer());
		for(const auto & [grade, points] : heroes["breakthroughPoints"].Struct())
		{
			if(grade == "default")
				heroBreakthroughPoints = static_cast<int>(points.Integer());
			else
				heroBreakthroughPointsByGrade[grade] = static_cast<int>(points.Integer());
		}
		for(const auto & [key, grade] : heroes["grades"].Struct())
		{
			auto id = lookup("hero", key);
			if(id)
				heroGrades[HeroTypeID(*id)] = grade.String();
			else
				logMod->error("Cultivation rules: unknown hero '%s' in grades", key);
		}
		for(const auto & [key, stats] : heroes["fixedStats"].Struct())
		{
			auto id = lookup("hero", key);
			if(!id || stats.Vector().size() != 4)
			{
				logMod->error("Cultivation rules: bad fixed stats for hero '%s'", key);
				continue;
			}
			std::array<int, 4> values = {};
			for(size_t i = 0; i < 4; ++i)
				values[i] = static_cast<int>(stats.Vector()[i].Integer());
			heroFixedStats[HeroTypeID(*id)] = values;
		}
		heroManaBase = static_cast<int>(heroes["mana"]["base"].Integer());
		heroManaPerPoint = static_cast<int>(heroes["mana"]["perPoint"].Integer());
		for(const auto & realm : heroes["realmStandard"].Vector())
			realmStandard.push_back({realm["attack"].Float(), realm["hp"].Float(), realm["defense"].Float()});
		const JsonNode & body = heroes["body"];
		if(!body.isNull())
		{
			heroBody.attackScale = body["attackScale"].Float();
			heroBody.attackPercent = body["attackPercent"].Float();
			heroBody.hpScale = body["hpScale"].Float();
			heroBody.hpPercent = body["hpPercent"].Float();
			heroBody.powerScale = body["powerScale"].Float();
			heroBody.powerPercent = body["powerPercent"].Float();
			heroBody.defenseOffset = static_cast<int>(body["defenseOffset"].Integer());
			// "compensation": {"1": [凡人…化神], "2": [...]}（流派编号；"0" 或写成数组 = 各流派共用）
			const auto readFactors = [](const JsonNode & list)
			{
				std::vector<double> factors;
				for(const auto & factor : list.Vector())
					factors.push_back(factor.isNull() ? 1.0 : factor.Float());
				return factors;
			};
			const JsonNode & compensation = body["compensation"];
			if(compensation.isVector())
				heroBody.compensation[0] = readFactors(compensation);
			else
				for(const auto & [schoolKey, list] : compensation.Struct())
					heroBody.compensation[std::atoi(schoolKey.c_str())] = readFactors(list);
		}
		for(const auto & [schoolKey, realms] : heroes["techniques"].Struct())
		{
			const int school = std::atoi(schoolKey.c_str());
			for(const auto & [realmKey, skills] : realms.Struct())
			{
				const int realm = std::atoi(realmKey.c_str());
				for(const auto & skill : skills.Vector())
				{
					auto id = lookup("secondarySkill", skill.String());
					if(!id)
					{
						logMod->error("Cultivation rules: unknown technique '%s'", skill.String());
						continue;
					}
					heroTechniques[school][realm].push_back(SecondarySkill(*id));
				}
			}
		}
	}

	if(!config["startingResources"].isNull())
	{
		startingResources = parseCost(config["startingResources"]);
		hasStartingResources = true;
	}

	const JsonNode & buildings = config["buildings"];
	trainingHall = parseBuildings(buildings["trainingHall"], buildingScope);
	library = parseBuildings(buildings["library"], buildingScope);
	spiritVault = parseBuildings(buildings["spiritVault"], buildingScope);
	guestPeak = parseBuildings(buildings["guestPeak"], buildingScope);
	if(!buildings["specialLimit"].isNull())
		specialLimit = static_cast<int>(buildings["specialLimit"].Integer());
	for(const auto & [key, value] : buildings["veinCost"].Struct())
	{
		auto id = lookup(buildingScope, key);
		if(id)
			veinCost[BuildingID(*id)] = static_cast<int>(value.Integer());
	}
	for(const auto & [key, value] : buildings["specialSchool"].Struct())
	{
		auto id = lookup(buildingScope, key);
		if(!id)
			continue;
		for(const auto & s : schools)
			if(s.key == value.String())
				specialSchool[BuildingID(*id)] = s.index;
	}

	spiritVaultPerTurn = parseIntVector(config["spiritVault"]["perTurn"]);
	if(!config["recruit"]["carryOver"].isNull())
		recruitCarryOver = config["recruit"]["carryOver"].Bool();
	fortGrowthPercent = parseIntVector(config["recruit"]["fortPercent"]);

	const JsonNode & training = config["training"];
	for(const auto & st : training["stages"].Vector())
	{
		Stage stage;
		stage.cost = parseCost(st["cost"], &stage.mainCost);
		stage.cultivateTurns = static_cast<int>(st["cultivateTurns"].Integer());
		stage.breakthroughTurns = static_cast<int>(st["breakthroughTurns"].Integer());
		stages.push_back(stage);
	}
	trainingQueues = parseIntVector(training["queues"]);
	trainingCapacity = parseIntVector(training["capacity"]);
	specialTurnPercent = static_cast<int>(training["specialTurnPercent"].Integer());
	veinTurnPercent = static_cast<int>(training["veinTurnPercent"].Integer());
	specialCostPercent = static_cast<int>(training["specialCostPercent"].Integer());
	roundNearest = training["rounding"].String() != "up";
	if(!training["minStageTurns"].isNull())
		minStageTurns = static_cast<int>(training["minStageTurns"].Integer());
	refundOnCancel = training["refundOnCancel"].Bool();

	const JsonNode & researchNode = config["research"];
	research.resize(stages.size());
	for(const auto & r : researchNode["realms"].Vector())
	{
		int realm = realmIndexByKey(config["realms"], r["realm"].String());
		if(realm <= 0 || realm >= static_cast<int>(research.size()))
			continue;
		research[realm].cost = parseCost(r["cost"], &research[realm].mainCost);
		research[realm].turns = r["turns"].Float();
	}
	researchSpeedPercent = parseIntVector(researchNode["speedPercent"]);
	researchProjects = parseIntVector(researchNode["projects"]);
	researchHeroBonusPercent = static_cast<int>(researchNode["heroBonusPercent"].Integer());
	researchHeroRealmBonus = static_cast<int>(researchNode["heroRealmBonus"].Integer());
	researchRealmHeroReq.assign(stages.size(), -1);
	for(const auto & [key, value] : researchNode["realmHeroReq"].Struct())
	{
		int realm = realmIndexByKey(config["realms"], key);
		int req = realmIndexByKey(config["realms"], value.String());
		if(realm > 0 && realm < static_cast<int>(researchRealmHeroReq.size()) && req >= 0)
			researchRealmHeroReq[realm] = req;
	}

	transfer.resize(stages.size());
	for(const auto & t : config["transfer"].Vector())
	{
		int realm = realmIndexByKey(config["realms"], t["realm"].String());
		if(realm <= 0 || realm >= static_cast<int>(transfer.size()))
			continue;
		transfer[realm].cost = parseCost(t["cost"], &transfer[realm].mainCost);
		transfer[realm].turns = static_cast<int>(t["turns"].Integer());
	}

	for(const auto & m : config["mercenaries"].Vector())
	{
		Mercenary merc;
		merc.realm = realmIndexByKey(config["realms"], m["realm"].String());
		merc.price = static_cast<int>(m["price"].Integer());
		merc.pool = static_cast<int>(m["pool"].Integer());
		merc.guestPeakLevel = static_cast<int>(m["guestPeakLevel"].Integer());
		if(merc.realm > 0)
			mercenaries.push_back(merc);
	}

	awakeningLastDay = static_cast<int>(config["awakening"]["lastDay"].Integer());
	awakeningMultiplier = std::max<int>(1, config["awakening"]["multiplier"].Integer());

	const JsonNode & wild = config["wild"];
	wildExpRealmGap = static_cast<int>(wild["expRealmGap"].Integer());
	for(const auto & [key, value] : wild["creatureRealm"].Struct())
	{
		auto id = lookup("creature", key);
		if(id)
			wildCreatureRealm[CreatureID(*id)] = static_cast<int>(value.Integer());
		else
			logMod->error("Cultivation rules: unknown creature '%s'", key);
	}
	const JsonNode & growth = wild["growth"];
	if(!growth.isNull())
	{
		auto intOr = [&growth](const char * key, int fallback)
		{
			return growth[key].isNull() ? fallback : static_cast<int>(growth[key].Integer());
		};
		wildGrowth.firstDay = intOr("firstDay", 0);
		wildGrowth.interval = std::max(1, intOr("interval", 7));
		wildGrowth.groupsPerSpawn = intOr("groupsPerSpawn", 0);
		wildGrowth.zoneCap = intOr("zoneCap", 6);
		wildGrowth.maxAge = intOr("maxAge", 14);
		wildGrowth.minUnits = std::max(1, intOr("minUnits", 8));
		wildGrowth.maxUnits = std::max(wildGrowth.minUnits, intOr("maxUnits", 10));
		wildGrowth.hpMultiplier = intOr("hpMultiplier", 9);
		wildGrowth.objectDistance = intOr("objectDistance", 5);
		wildGrowth.expRealmGap = intOr("expRealmGap", -1);
		wildGrowth.fallbackObjectDistance = intOr("fallbackObjectDistance", 2);
		wildGrowth.spacing = intOr("spacing", 6);
		for(const auto & b : growth["realmTable"].Vector())
		{
			WildGrowth::Band band;
			band.fromDay = static_cast<int>(b["fromDay"].Integer());
			for(const auto & r : b["realms"].Vector())
				band.realms.emplace_back(static_cast<int>(r.Vector().at(0).Integer()), static_cast<int>(r.Vector().at(1).Integer()));
			wildGrowth.realmTable.push_back(band);
		}
		wildGrowth.gold = parseIntVector(growth["gold"]);
		wildGrowth.yuntie = parseIntVector(growth["yuntie"]);
		wildGrowth.yuntieCap = intOr("yuntieCap", 0);
		wildGrowth.yuntieResource = lookupResource("yuntie");
		for(const auto & sp : growth["species"].Vector())
		{
			std::vector<CreatureID> versions;
			for(const auto & c : sp.Vector())
			{
				auto id = lookup("creature", c.String());
				if(!id)
				{
					logMod->error("Cultivation rules: unknown creature '%s'", c.String());
					versions.clear();
					break;
				}
				versions.emplace_back(*id);
			}
			if(!versions.empty())
				wildGrowth.species.push_back(versions);
		}
	}

	const JsonNode & market = config["market"];
	for(const auto & r : market["rates"].Vector())
	{
		MarketRate rate;
		rate.buyBasic = static_cast<int>(r["buyBasic"].Integer());
		rate.buyRare = static_cast<int>(r["buyRare"].Integer());
		rate.sellBasic = static_cast<int>(r["sellBasic"].Integer());
		rate.sellRare = static_cast<int>(r["sellRare"].Integer());
		rate.rareSwap = std::max<int>(1, r["rareSwap"].Integer());
		rate.basicToRare = std::max<int>(1, r["basicToRare"].Integer());
		rate.rareCap = static_cast<int>(r["rareCap"].Integer());
		rate.basicCap = static_cast<int>(r["basicCap"].Integer());
		marketRates.push_back(rate);
	}
	for(const auto & r : market["noTrade"].Vector())
		noTrade.insert(lookupResource(r.String()));
	for(const auto & r : market["basic"].Vector())
		basicResources.insert(lookupResource(r.String()));
	for(const auto & r : market["rare"].Vector())
		rareResources.insert(lookupResource(r.String()));
}

std::shared_ptr<const CultivationRules> CultivationRules::get(const IGameSettings & settings)
{
	// 按设置节点地址缓存；同一地址内容变了（换了模组组合）时靠 fingerprint 发现并重建
	static boost::mutex cacheMutex;
	static std::map<const JsonNode *, std::shared_ptr<const CultivationRules>> cache;

	const JsonNode & node = settings.getValue(EGameSettings::CULTIVATION_RULES);
	const std::string & fp = node["fingerprint"].String();

	boost::mutex::scoped_lock lock(cacheMutex);
	auto it = cache.find(&node);
	if(it != cache.end() && it->second->fingerprint == fp && it->second->enabled == node["enabled"].Bool())
		return it->second;

	auto rules = std::make_shared<const CultivationRules>(node);
	cache[&node] = rules;
	return rules;
}

bool CultivationRules::appliesTo(FactionID faction) const
{
	return enabled && factions.count(faction);
}

const CultivationRules::School * CultivationRules::school(int index) const
{
	if(index <= 0 || index >= static_cast<int>(schools.size()) || schools[index].index != index)
		return nullptr;
	return &schools[index];
}

int CultivationRules::elementIndex(const std::string & key) const
{
	auto pos = vstd::find_pos(elementOrder, key);
	return pos < 0 ? -1 : static_cast<int>(pos);
}

GameResID CultivationRules::elementResource(int index) const
{
	if(index < 0 || index >= static_cast<int>(elementOrder.size()))
		return GameResID::NONE;
	return elements.at(elementOrder[index]);
}

int CultivationRules::schoolElement(int schoolIndex, int spellElement) const
{
	const School * s = school(schoolIndex);
	if(!s)
		return -1;
	if(s->element.empty())
		return spellElement;
	return elementIndex(s->element);
}

GameResID CultivationRules::schoolResource(int schoolIndex, int spellElement) const
{
	return elementResource(schoolElement(schoolIndex, spellElement));
}

int CultivationRules::schoolOfHeroClass(HeroClassID heroClass) const
{
	for(const auto & s : schools)
		if(s.index > 0 && s.heroClasses.count(heroClass))
			return s.index;
	return 0;
}

const CultivationRules::MarketRate & CultivationRules::marketRate(int marketCount) const
{
	static const MarketRate none;
	if(marketRates.empty())
		return none;
	int index = std::clamp(marketCount, 1, static_cast<int>(marketRates.size())) - 1;
	return marketRates[index];
}

namespace
{
struct TagTypes
{
	std::optional<BonusType> school;
	std::optional<BonusType> realm;
	std::optional<BonusType> branch;
	std::optional<BonusType> spiritBeast;
};

const TagTypes & tagTypes()
{
	// 标签加成类型由 cultivation-core 模组定义；按 LIBRARY 实例缓存（重新加载模组会换 LIBRARY）
	static boost::mutex mutex;
	static const void * owner = nullptr;
	static TagTypes cached;

	boost::mutex::scoped_lock lock(mutex);
	if(owner != LIBRARY)
	{
		auto resolve = [](const std::string & name) -> std::optional<BonusType>
		{
			auto id = lookup("bonus", name);
			if(!id)
				return std::nullopt;
			return static_cast<BonusType>(*id);
		};
		cached.school = resolve("CULTIVATION_SCHOOL");
		cached.realm = resolve("CULTIVATION_REALM");
		cached.branch = resolve("CULTIVATION_BRANCH");
		cached.spiritBeast = resolve("CULTIVATION_SPIRIT_BEAST");
		owner = LIBRARY;
	}
	return cached;
}
}

CreatureCultivation CreatureCultivation::of(const CCreature * creature)
{
	CreatureCultivation result;
	if(!creature)
		return result;

	const auto & tags = tagTypes();
	if(!tags.realm)
		return result;

	const IBonusBearer * bearer = creature->getBonusBearer();
	if(!bearer->hasBonusOfType(*tags.realm))
		return result;

	result.realm = bearer->valOfBonuses(*tags.realm);
	if(tags.school)
		result.school = bearer->valOfBonuses(*tags.school);
	if(tags.branch)
		result.branch = bearer->valOfBonuses(*tags.branch);
	if(tags.spiritBeast)
		result.spiritBeast = bearer->hasBonusOfType(*tags.spiritBeast);
	return result;
}

const CultivationRules::WildGrowth::Band * CultivationRules::WildGrowth::bandFor(int day) const
{
	const Band * result = nullptr;
	for(const auto & band : realmTable)
		if(band.fromDay <= day && (!result || band.fromDay >= result->fromDay))
			result = &band;
	return result;
}

int CultivationRules::wildRealmOf(const CCreature * creature) const
{
	if(!creature)
		return -1;
	auto info = CreatureCultivation::of(creature);
	if(info.realm >= 0)
		return info.realm;
	auto it = wildCreatureRealm.find(creature->getId());
	return it == wildCreatureRealm.end() ? -1 : it->second;
}

CreatureCultivation CreatureCultivation::of(const CreatureID & creature)
{
	if(creature == CreatureID::NONE)
		return {};
	return of(creature.toCreature());
}

std::string CultivationRules::heroGrade(HeroTypeID hero) const
{
	auto it = heroGrades.find(hero);
	return it == heroGrades.end() ? std::string() : it->second;
}

int CultivationRules::recruitPoints(HeroTypeID hero) const
{
	auto it = heroGradePoints.find(heroGrade(hero));
	return it == heroGradePoints.end() ? 0 : it->second;
}

int CultivationRules::breakthroughPoints(HeroTypeID hero) const
{
	auto it = heroBreakthroughPointsByGrade.find(heroGrade(hero));
	return it == heroBreakthroughPointsByGrade.end() ? heroBreakthroughPoints : it->second;
}

VCMI_LIB_NAMESPACE_END
