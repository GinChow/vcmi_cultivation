// 2026-12-14 · Claude。英雄肉身派生数值（《英雄技能体系 v0.1》第二节、5.1）。
// 对照《英雄系统准备 v1》§二：六名具名英雄的炼气四维 → 攻击 / 生命 / 防御 / 法力 P / 灵力上限。
// 规则表照 tools/core_gen/gen.py 写进 cultivation-core 的 heroes.realmStandard / heroes.body / heroes.mana。
#include "StdInc.h"

#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/json/JsonNode.h"

namespace
{
CultivationRules heroRules()
{
	const std::string text = R"({
		"enabled" : true,
		"heroLevelsPerRealm" : 1,
		"heroes" : {
			"expPerPoint" : [ 100, 70, 140, 280, 560, 1120 ],
			"maxProgress" : 100,
			"quietGain" : 15,
			"mana" : { "base" : 68, "perPoint" : 8 },
			"realmStandard" : [
				{ "attack" : 20, "hp" : 100, "defense" : 0 },
				{ "attack" : 40, "hp" : 200, "defense" : 20 },
				{ "attack" : 80, "hp" : 400, "defense" : 40 },
				{ "attack" : 160, "hp" : 800, "defense" : 60 },
				{ "attack" : 320, "hp" : 1600, "defense" : 80 },
				{ "attack" : 640, "hp" : 3200, "defense" : 100 }
			],
			"body" : { "attackScale" : 5, "attackPercent" : 4, "hpScale" : 8, "hpPercent" : 5,
					   "powerScale" : 6, "powerPercent" : 4, "defenseOffset" : -10 }
		}
	})";
	return CultivationRules(JsonNode(reinterpret_cast<const std::byte *>(text.data()), text.size(), "heroRules"));
}

struct NamedHero
{
	const char * name;
	std::array<int, 4> stats; // 武 / 体 / 神 / 灵
	int attack;
	int hp;
	int defense;
	double power;
	int mana;
};

// 《英雄系统准备 v1》§二 表格
const std::array<NamedHero, 6> namedHeroes = {{
	{"沈砚秋", {5, 4, 3, 1}, 240, 1920, 14, 268.8, 76},
	{"裴照雪", {4, 3, 5, 1}, 232, 1840, 13, 288.0, 76},
	{"程砺锋", {5, 3, 2, 1}, 240, 1840, 13, 259.2, 76},
	{"陆长庚", {3, 6, 2, 2}, 224, 2080, 16, 259.2, 84},
	{"岳红缨", {5, 5, 2, 1}, 240, 2000, 15, 259.2, 76},
	{"宁守拙", {2, 6, 1, 2}, 216, 2080, 16, 249.6, 84},
}};
}

TEST(CultivationHeroBody, NamedHeroesAtQiRealm)
{
	const CultivationRules rules = heroRules();
	ASSERT_TRUE(rules.heroCultivationEnabled());
	for(const auto & hero : namedHeroes)
	{
		SCOPED_TRACE(hero.name);
		const auto body = CultivationLogic::heroBodyStats(rules, 1, hero.stats);
		EXPECT_EQ(body.attack, hero.attack);
		EXPECT_EQ(body.hp, hero.hp);
		EXPECT_EQ(body.defense, hero.defense);
		EXPECT_NEAR(body.power, hero.power, 1e-6);
		EXPECT_EQ(body.mana, hero.mana);
	}
}

TEST(CultivationHeroBody, DefenseNeverNegativeAndRealmScales)
{
	const CultivationRules rules = heroRules();
	// 凡人标准防御 0：体魄不到 10 时防御停在 0
	EXPECT_EQ(CultivationLogic::heroBodyStats(rules, 0, {5, 4, 3, 1}).defense, 0);
	// 筑基：沈砚秋四维不变时攻击、生命翻倍，防御 = 40 + 4 − 10
	const auto zhuji = CultivationLogic::heroBodyStats(rules, 2, {5, 4, 3, 1});
	EXPECT_EQ(zhuji.attack, 480);
	EXPECT_EQ(zhuji.hp, 3840);
	EXPECT_EQ(zhuji.defense, 34);
}

TEST(CultivationHeroBody, ExperiencePerProgressPoint)
{
	const CultivationRules rules = heroRules();
	EXPECT_EQ(CultivationLogic::heroExpPerPoint(rules, 1), 70);
	EXPECT_EQ(CultivationLogic::heroExpPerPoint(rules, 5), 1120);
	EXPECT_EQ(rules.heroQuietGain, 15);
	EXPECT_EQ(rules.heroMaxProgress, 100);
}
