/*
 * SectTownIcons.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include <vcmi/Entity.h>

class CFaction;
class CGTownInstance;

/// 宗门主城的城镇小图标跟着大地图外观换（2026-12-22 · Claude Code）。
/// 大地图上宗门主城按派别和三档（初立 / 有护山大阵 / 仙宫）挑外观模板 sect-<派><档>（见 CGTownInstance::updateAppearance），
/// 城镇栏、信息栏、宗门总览、宗门主界面的小图标也换成那座山。
/// 图标放在阵营原来的城镇图标旁边，文件名 icon-<外观模板名>-<normal|built>-<large|small>.png，四张都在才算这个外观有图标；
/// 没有专门图标的外观（旧存档里的城池、别的阵营）照旧按“有无护山大阵”用阵营的图标。
/// 帧号排在原版阵营帧（8 + 阵营号 × 4 起）后面很远：400 + 阵营号 × 100 起，每个外观两帧（平时、本回合已建过），
/// 大图进 ITPT，小图进 ITPA，ITPA 的帧号比 ITPT 大 2，和原版一样。
namespace SectTownIcons
{
	/// 在 CFaction::registerIcons 里调：登记这个阵营各外观的图标帧
	DLL_LINKAGE void registerIcons(const CFaction & faction, const Entity::IconRegistar & cb);

	/// 这座城该用的 ITPT 帧号（ITPA 再加 2）。built：本回合已经建过
	DLL_LINKAGE int frame(const CGTownInstance * town, bool built);
}
