/*
 * CInkAltarWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowObject.h"
#include "../../lib/constants/EntityIdentifiers.h"
#include "../../lib/constants/Enumerations.h"
#include "../../lib/constants/NumericConstants.h"

VCMI_LIB_NAMESPACE_BEGIN
class IMarket;
class CGHeroInstance;
class CArmedInstance;
VCMI_LIB_NAMESPACE_END

class CButton;
class CLabel;
class CSlider;

/// 水墨祭坛（概念图 27，2026-12-14 · Claude），整屏两页，左栏页签切换：
/// - 法宝（ARTIFACT_EXP）：储物袋里的法宝排 6×4 格（多了翻页），格下写献上可得的修为；点格放上 / 取回（只记在本窗，
///   点“献祭”时才依次挪进祭坛储物格并成交）；身上穿着的不列，任务法宝献不了；
/// - 兵卒（CREATURE_EXP）：麾下每队一行，滑条选献上几名（至少留一名）；
/// 中间祭台环上摆放上的东西（点它取回），下写“献上几件 · 得修为”与“全部取回”“凡器全放 / 全部献上”；
/// 右栏修士头像、修为条（现有 + 献后）、献后能到的境界与说明、放上的清单，右下“献祭”，左边“离开”。
/// 布局读 gameWindows.json "altar"."ink"（逻辑像素，按 1067×600 整屏摆）；没有这节时调用方照旧开原版。
class CInkAltarWindow final : public CWindowObject, public IMarketHolder, public IArtifactsHolder, public IGarrisonHolder
{
public:
	/// 有水墨布局且模式是献法宝或献兵卒时开水墨页并返回 true；否则什么都不做
	static bool open(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode);

	CInkAltarWindow(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode);
	~CInkAltarWindow();

	/// 法宝动了（献祭成交、别处挪动）：去掉已不在储物袋里的放上记录，整页重建
	void updateArtifacts() override;
	/// 修为变了（献祭成交）：重建右栏
	void updateExperience() override;
	/// 升级选了功法（献祭后连升几层会一层层弹出精进窗）：重建右栏
	void updateSecondarySkills() override;
	/// 精进窗都关了、本窗回到最上层：等级变了就重建右栏（没功法可选的升级不会走上面那条）
	void activate() override;
	/// 麾下变了（献兵成交）：各队献上数归零，整页重建
	void updateGarrisons() override;
	bool holdsGarrison(const CArmedInstance * army) override;
	void close() override;

private:
	const IMarket * market;
	const CGHeroInstance * hero;
	std::function<void()> onClosed;
	EMarketMode mode;
	std::vector<ArtifactInstanceID> placed;                ///< 放上祭台的法宝（按放上的先后）
	std::array<int, GameConstants::ARMY_SIZE> units = {}; ///< 各队献上几名
	int page = 0;                                          ///< 法宝页的第几页
	ui32 shownLevel = 0;                                   ///< 右栏按哪一级画的
	std::shared_ptr<bool> alive;

	std::vector<std::shared_ptr<CIntObject>> fixed;   ///< 返回、离开、页签（建一次）
	std::vector<std::shared_ptr<CIntObject>> parts;   ///< 左边格子或兵行
	std::vector<std::shared_ptr<CIntObject>> summary; ///< 祭台、合计、右栏、献祭键（拖滑条时只重建这一块）
	std::array<std::shared_ptr<CLabel>, GameConstants::ARMY_SIZE> rowValues;

	bool allowed(EMarketMode which) const;
	int64_t artifactExp(const ArtifactID & id) const;
	int64_t creatureExp(const CreatureID & id) const; ///< 每名
	int64_t totalExp() const;
	int placedCount() const;

	/// 回调包一层：窗口已关就不动
	std::function<void()> guarded(std::function<void()> action);

	void build();
	void buildTabs();
	void buildArtifacts();
	void buildCreatures();
	void buildSummary();

	void toggleArtifact(const ArtifactInstanceID & id);
	void setUnits(int slot, int value, bool fromSlider);
	void takeAllBack();
	void fillAll();
	void sacrifice();
};
