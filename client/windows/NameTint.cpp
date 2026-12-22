/*
 * NameTint.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "NameTint.h"

#include "../CPlayerInterface.h"
#include "../GameInstance.h"
#include "../widgets/WidgetLayout.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
/// 境界序号：1 炼气 … 5 化神。0 凡人不算：文字里的“凡人”都是在说同名的兵
constexpr int FIRST_REALM = 1;
constexpr int LAST_REALM = 5;

/// 一个要认的词；color 为空的是整词跳过的
struct Word
{
	std::string text;
	std::string color;
	bool realm = false;
};

/// 只认汉字写的名字：拉丁字母的短名会撞进别的单词里
void addWord(std::vector<Word> & words, const std::string & text, const std::string & color, bool realm = false)
{
	if(!text.empty() && static_cast<unsigned char>(text.front()) >= 0x80)
		words.push_back({text, color, realm});
}

std::vector<Word> collectWords(const JsonNode & palette, const JsonNode & plain)
{
	std::vector<Word> words;
	for(const auto & node : plain.Vector())
		addWord(words, node.String(), {});

	if(palette["hero"].isString())
	{
		for(const auto & hero : LIBRARY->heroh->objects)
			addWord(words, hero->getNameTranslated(), palette["hero"].String());
		// 地图作者改过名字的英雄
		if(GAME->interface())
			for(const auto * hero : GAME->interface()->cb->getHeroesInfo())
				addWord(words, GAME->translator().translate(hero->getNameTextID()), palette["hero"].String());
	}

	if(palette["resource"].isString())
		for(const GameResID resource : LIBRARY->resourceTypeHandler->getAllObjects())
			addWord(words, resource.toResource()->getNameTranslated(), palette["resource"].String());

	if(palette["realm"].isString())
		for(int realm = FIRST_REALM; realm <= LAST_REALM; ++realm)
			addWord(words, CultivationLogic::realmName(realm), palette["realm"].String(), true);

	// 长词先认：“灵矿脉”要抢在“灵矿”前面
	std::ranges::stable_sort(words, std::ranges::greater(), [](const Word & word){ return word.text.size(); });
	return words;
}

/// 境界名后面紧跟的“境界”“境”一起上色；返回要多带的字节数
size_t realmSuffix(std::string_view rest)
{
	for(const std::string_view suffix : {"境界", "境"})
		if(rest.starts_with(suffix))
			return suffix.size();
	return 0;
}
}

std::string NameTint::apply(const std::string & palette, const std::string & text)
{
	const JsonNode & config = WidgetLayout::cached("config/widgets/nameTints.json");
	const JsonNode & colors = config["palettes"][palette];
	if(palette.empty() || !colors.isStruct())
		return text;

	const std::vector<Word> words = collectWords(colors, config["plain"]);
	std::string result;
	for(size_t at = 0; at < text.size();)
	{
		if(text[at] == '{')
		{
			const size_t close = text.find('}', at);
			const size_t end = close == std::string::npos ? text.size() : close + 1;
			result += text.substr(at, end - at);
			at = end;
			continue;
		}

		const std::string_view rest = std::string_view(text).substr(at);
		const auto word = std::ranges::find_if(words, [rest](const Word & candidate){ return rest.starts_with(candidate.text); });
		if(word == words.end())
		{
			const size_t size = TextOperations::getUnicodeCharacterSize(text[at]);
			result += text.substr(at, size);
			at += size;
			continue;
		}

		const size_t size = word->text.size() + (word->realm ? realmSuffix(rest.substr(word->text.size())) : 0);
		const std::string found = text.substr(at, size);
		result += word->color.empty() ? found : "{" + word->color + "|" + found + "}";
		at += size;
	}
	return result;
}
