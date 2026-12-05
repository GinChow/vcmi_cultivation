/*
 * MetaStringTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../../lib/texts/ITranslator.h"
#include "../../lib/texts/MetaString.h"

namespace test
{

using namespace ::testing;

/// 测试用翻译：按表给文字，表里没有的键原样返回
class FakeTranslator : public ITranslator
{
	std::map<std::string, std::string> texts;
	mutable std::string missing;

public:
	explicit FakeTranslator(std::map<std::string, std::string> table)
		: texts(std::move(table))
	{
	}

	const std::string & translateString(const TextIdentifier & identifier) const override
	{
		const auto found = texts.find(identifier.get());
		if(found != texts.end())
			return found->second;
		missing = identifier.get();
		return missing;
	}
};

/// 战报分色（2026-12-05）：toString 带 decorate 时，每段填进占位符的文字连同来历交给它改写
class MetaStringTest : public Test
{
protected:
	FakeTranslator translator{{
		{"core.genrltxt.376", "%s does %d damage."},
		{"core.genrltxt.361", "%s drains life from %s and heals %d HP."},
		{"core.genrltxt.364", " %d %s rise."},
		{"core.genrltxt.195", "%s casts %s on %s."},
		{"creatures.core.archer.name.plural", "Archers"},
		{"creatures.core.vampire.name.plural", "Vampires"},
		{"creatures.core.zombie.name.plural", "Zombies"},
		{"hero.core.orrin.name", "Orrin"},
		{"spell.core.magicArrow.name", "Magic Arrow"},
		{"vcmi.test.bonus", "Attack %+d"},
		{"vcmi.test.token", "Gain %POINTS points"},
	}};

	/// 文字包成 [键|值]，数字包成 <模板|值>，看得出每段的来历
	static std::string tag(const MetaString::Insertion & insertion, const std::string & value)
	{
		if(insertion.number)
			return "<" + insertion.templateID + "|" + value + ">";
		return "[" + insertion.textID + "|" + value + "]";
	}
};

TEST_F(MetaStringTest, WithoutDecoratorMatchesPlainText)
{
	MetaString text;
	text.appendTextID("core.genrltxt.376");
	text.replaceTextID("creatures.core.archer.name.plural");
	text.replaceNumber(20);

	EXPECT_EQ(text.toString(&translator), "Archers does 20 damage.");
	EXPECT_EQ(text.toString(&translator, MetaString::Decorator()), "Archers does 20 damage.");
	EXPECT_EQ(text.toString(&translator, [](const MetaString::Insertion &, const std::string & value) { return value; }), "Archers does 20 damage.");
}

TEST_F(MetaStringTest, LocalStringTemplateIsReported)
{
	MetaString text;
	text.appendLocalString(EMetaText::GENERAL_TXT, 376);
	text.replaceTextID("spell.core.magicArrow.name");
	text.replaceNumber(20);

	EXPECT_EQ(text.toString(&translator, tag), "[spell.core.magicArrow.name|Magic Arrow] does <core.genrltxt.376|20> damage.");
}

// Lua 战报先拼完所有模板再统一替换，数字属于哪段模板要按占位符落在哪段算；前面的替换变长后范围要跟着挪
TEST_F(MetaStringTest, NumbersKeepTheirTemplateWhenReplacementsComeLast)
{
	MetaString text;
	text.appendTextID("core.genrltxt.361");
	text.appendTextID("core.genrltxt.364");
	text.replaceTextID("creatures.core.vampire.name.plural");
	text.replaceTextID("creatures.core.archer.name.plural");
	text.replaceTextID("creatures.core.zombie.name.plural");
	text.replaceNumber(15);
	text.replaceNumber(2);

	EXPECT_EQ(text.toString(&translator),
		"Vampires drains life from Archers and heals 15 HP. 2 Zombies rise.");
	EXPECT_EQ(text.toString(&translator, tag),
		"[creatures.core.vampire.name.plural|Vampires] drains life from [creatures.core.archer.name.plural|Archers] and heals <core.genrltxt.361|15> HP."
		" <core.genrltxt.364|2> [creatures.core.zombie.name.plural|Zombies] rise.");
}

TEST_F(MetaStringTest, PositiveNumbersAndTokens)
{
	MetaString bonus;
	bonus.appendTextID("vcmi.test.bonus");
	bonus.replacePositiveNumber(3);
	EXPECT_EQ(bonus.toString(&translator), "Attack +3");
	EXPECT_EQ(bonus.toString(&translator, tag), "Attack <vcmi.test.bonus|+3>");

	MetaString token;
	token.appendTextID("vcmi.test.token");
	token.replaceTokenNumber("%POINTS", 7);
	EXPECT_EQ(token.toString(&translator), "Gain 7 points");
	EXPECT_EQ(token.toString(&translator, tag), "Gain <vcmi.test.token|7> points");
}

TEST_F(MetaStringTest, RawStringsAndMissingPlaceholders)
{
	MetaString text;
	text.appendTextID("core.genrltxt.195");
	text.replaceTextID("hero.core.orrin.name");
	text.replaceTextID("spell.core.magicArrow.name");
	text.replaceRawString("everyone");
	// 没有多余的 %d：数字照样消耗掉、不报错
	text.replaceNumber(9);

	EXPECT_EQ(text.toString(&translator), "Orrin casts Magic Arrow on everyone.");
	EXPECT_EQ(text.toString(&translator, tag), "[hero.core.orrin.name|Orrin] casts [spell.core.magicArrow.name|Magic Arrow] on [|everyone].");
}

}
