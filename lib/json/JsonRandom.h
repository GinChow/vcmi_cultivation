/*
 * JsonRandom.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "GameConstants.h"
#include "JsonKeyExtractor.h"
#include "ResourceSet.h"
#include "callback/GameCallbackHolder.h"

namespace vstd
{
class RNG;
}

class JsonNode;
using JsonVector = std::vector<JsonNode>;

struct Bonus;
struct Component;
class CStackBasicDescriptor;
class IGameRandomizer;

class JsonRandomizationException : public std::runtime_error
{
	std::string cleanupJson(const JsonNode & value);
public:
	JsonRandomizationException(const std::string & message, const JsonNode & input);
};

/// 修仙改（2026-12-14）：随机池为空（一个可抽的法术或辅助技能都没有）时抛出。
/// 修仙模组把原版法术、辅助技能全部标成 special（《英雄技能体系 v0.1》E1、E2）后，
/// 旧地图上的魔法神龛、学者、女巫小屋、大学、金字塔等物件开局抽不到东西。
/// 单独一个类型，让开局初始化（CGameState::initMapObjects）认得出来，把这类物件从地图上移除，而不是整局开不起来
class JsonRandomizationEmptyPoolException : public JsonRandomizationException
{
public:
	using JsonRandomizationException::JsonRandomizationException;
};

class JsonRandom : public GameCallbackHolder
{
	IGameRandomizer & gameRandomizer;
	JsonKeyExtractor jsonKeyExtractor;
	vstd::RNG & rng;
public:
	using Variables = std::map<std::string, int>;

public:
	JsonRandom(IGameInfoCallback *cb, IGameRandomizer & gameRandomizer);

	struct RandomStackInfo
	{
		std::vector<const CCreature *> allowedCreatures;
		si32 minAmount;
		si32 maxAmount;
	};

	si32 loadValue(const JsonNode & value, const Variables & variables, si32 defaultValue = 0);

	TResources loadResources(const JsonNode & value, const Variables & variables);
	TResources loadResource(const JsonNode & value, const Variables & variables);
	GameResID loadResourceType(const JsonNode & value, const Variables & variables);
	PrimarySkill loadPrimary(const JsonNode & value, const Variables & variables);
	std::vector<si32> loadPrimaries(const JsonNode & value, const Variables & variables);
	SecondarySkill loadSecondary(const JsonNode & value, const Variables & variables);
	std::map<SecondarySkill, si32> loadSecondaries(const JsonNode & value, const Variables & variables);

	ArtifactID loadArtifact(const JsonNode & value, const Variables & variables);
	std::vector<ArtifactID> loadArtifacts(const JsonNode & value, const Variables & variables);
	std::vector<ArtifactPosition> loadArtifactSlots(const JsonNode & value, const Variables & variables);

	SpellID loadSpell(const JsonNode & value, const Variables & variables);
	std::vector<SpellID> loadSpells(const JsonNode & value, const Variables & variables);

	CreatureID loadCreatureType(const JsonNode & value, const Variables & variables);
	CStackBasicDescriptor loadCreature(const JsonNode & value, const Variables & variables);
	std::vector<CStackBasicDescriptor> loadCreatures(const JsonNode & value, const Variables & variables);
	std::vector<RandomStackInfo> evaluateCreatures(const JsonNode & value, const Variables & variables);

	std::vector<PlayerColor> loadColors(const JsonNode & value, const Variables & variables);
	std::vector<HeroTypeID> loadHeroes(const JsonNode & value);
	std::vector<HeroClassID> loadHeroClasses(const JsonNode & value);

	static std::vector<std::shared_ptr<Bonus>> loadBonuses(const JsonNode & value);
};
