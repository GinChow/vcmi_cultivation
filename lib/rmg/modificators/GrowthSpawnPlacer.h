/*
 * GrowthSpawnPlacer.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once
#include "../Zone.h"

/// 修仙宗门争霸（2026-12-14 正式地图模板）：在模板里写了 growthSpawnPoints 的区放成长妖兽群刷新点。
/// 刷新点是 cultivation-core 的不可见、可穿行、不可访问的物件 growthSpawnPoint，子类型 zoneN 记区编号（N = 模板区 id），
/// 服务器（CultivationProcessor::spawnGrowthGroups）按它分区刷新。选格条件见《大地图野外与奇遇》11.1：
/// 可通行空地、不在道路上、离区里的物件 ≥ 5 格、彼此 ≥ 6 格、尽量均匀；放不满时逐级放宽并写日志。
class GrowthSpawnPlacer: public Modificator
{
public:
	MODIFICATOR(GrowthSpawnPlacer);

	void process() override;
	void init() override;
	char dump(const int3 &) override;

	const std::vector<int3> & getPoints() const;

	/// 宝物堆（含守军）离刷新点至少这么多格（TreasurePlacer 放宝物时避开），《野外》11.1
	static constexpr int TREASURE_DISTANCE = 5;

private:
	std::vector<int3> points;
};
