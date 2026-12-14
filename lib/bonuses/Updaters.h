/*
 * Updaters.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "Bonus.h"
#include "../serializer/Serializeable.h"

class AggregateLimiter;
class CCreatureTypeLimiter;
class HasAnotherBonusLimiter;
class TerrainLimiter;
class CreatureLevelLimiter;
class FactionLimiter;
class CreatureAlignmentLimiter;
class OppositeSideLimiter;
class RankRangeLimiter;
class UnitOnHexLimiter;

// observers for updating bonuses based on certain events (e.g. hero gaining level)

class DLL_LINKAGE IUpdater : public Serializeable
{
public:
	virtual ~IUpdater() = default;

	virtual std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const;
	virtual std::string toString() const;
	virtual JsonNode toJsonNode() const;

	template <typename Handler> void serialize(Handler & h)
	{
	}
};

class GrowsWithLevelUpdater : public IUpdater
{
public:
	int valPer20 = 0;
	int stepSize = 1;

	GrowsWithLevelUpdater() = default;
	GrowsWithLevelUpdater(int valPer20, int stepSize = 1);

	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<IUpdater &>(*this);
		h & valPer20;
		h & stepSize;
	}

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;
};

class TimesHeroLevelUpdater : public IUpdater
{
	int stepSize = 1;
public:
	TimesHeroLevelUpdater() = default;
	TimesHeroLevelUpdater(int stepSize)
		: stepSize(stepSize)
	{
		assert(stepSize > 0);
	}

	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<IUpdater &>(*this);
		h & stepSize;
	}

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;
};

class TimesStackSizeUpdater : public IUpdater
{
	std::shared_ptr<Bonus> apply(const std::shared_ptr<Bonus> & b, int count) const;

	int minimum = std::numeric_limits<int>::min();
	int maximum = std::numeric_limits<int>::max();
	int stepSize = 1;
	int stepValue = 1;
public:
	TimesStackSizeUpdater() = default;
	TimesStackSizeUpdater(int minimum, int maximum, int stepSize, int stepValue)
		: minimum(minimum)
		, maximum(maximum)
		, stepSize(stepSize)
		, stepValue(stepValue)
	{}

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;

	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<IUpdater &>(*this);
		h & minimum;
		h & maximum;
		h & stepSize;
	}
};

class TimesArmySizeUpdater : public IUpdater
{
public:
	int minimum = std::numeric_limits<int>::min();
	int maximum = std::numeric_limits<int>::max();
	int stepSize = 1;
	int filteredLevel = -1;
	CreatureID filteredCreature;
	FactionID filteredFaction;
	TimesArmySizeUpdater() = default;

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;

	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<IUpdater &>(*this);
		h & minimum;
		h & maximum;
		h & stepSize;
		h & filteredLevel;
		h & filteredCreature;
		h & filteredFaction;
	}
};

/// 修仙英雄肉身（2026-12-14，Claude，《英雄技能体系 v0.1》5.1）：肉身兵种只写炼气、四维全 0 的底数，
/// 这个更新器在肉身（指挥官）身上按所属英雄的境界与四维算出数值：
/// HEALTH、DAMAGE 返回“应有值 − 兵种底数”的差额，DEFENSE 返回肉身防御，REALM 返回英雄境界，
/// POWER 返回肉身法力 P（取整，功法 Lua 按它算伤害、护盾）。公式见 CultivationLogic::heroBodyStats。
class DLL_LINKAGE CultivationHeroBodyUpdater : public IUpdater
{
public:
	enum class EStat : int8_t
	{
		HEALTH,
		DAMAGE,
		DEFENSE,
		REALM,
		POWER
	};

	EStat stat = EStat::HEALTH;

	CultivationHeroBodyUpdater() = default;
	explicit CultivationHeroBodyUpdater(EStat stat);

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;

	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<IUpdater &>(*this);
		h & stat;
	}
};

class TimesStackLevelUpdater : public IUpdater
{
	std::shared_ptr<Bonus> apply(const std::shared_ptr<Bonus> & b, int level) const;

public:
	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;
};

class DivideStackLevelUpdater : public IUpdater
{
	std::shared_ptr<Bonus> apply(const std::shared_ptr<Bonus> & b, int level) const;

public:
	// when non-zero, value is computed as val * (heroLevel / stackLevel) with H3 rounding instead of val / stackLevel
	int heroLevel = 0;

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;

	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<IUpdater &>(*this);
		if(h.hasFeature(Handler::Version::HERO_SPECIALTY_ROUNDING))
			h & heroLevel;
	}
};

class TimesHeroLevelDivideStackLevelUpdater : public TimesHeroLevelUpdater
{
	std::shared_ptr<DivideStackLevelUpdater> divideStackLevel;
public:
	template <typename Handler> void serialize(Handler & h)
	{
		h & static_cast<TimesHeroLevelUpdater &>(*this);
		h & divideStackLevel;
	}

	TimesHeroLevelDivideStackLevelUpdater()
		: divideStackLevel(std::make_shared<DivideStackLevelUpdater>())
	{}

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus> & b, const CBonusSystemNode & context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;
};

class OwnerUpdater : public IUpdater
{
public:
	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus>& b, const CBonusSystemNode& context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;
};

class CompositeUpdater : public IUpdater
{
public:
	std::vector<TUpdaterPtr> updaters;

	std::shared_ptr<Bonus> createUpdatedBonus(const std::shared_ptr<Bonus>& b, const CBonusSystemNode& context) const override;
	std::string toString() const override;
	JsonNode toJsonNode() const override;

	template <typename Handler> void serialize(Handler & h)
	{
		h & updaters;
	}
};
