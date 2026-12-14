/*
 * CInkBlackMarketWindow.h, part of VCMI engine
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

VCMI_LIB_NAMESPACE_BEGIN
class IMarket;
class CGHeroInstance;
class CArmedInstance;
VCMI_LIB_NAMESPACE_END

/// 水墨游商密市（概念图 46，2026-12-14 · Claude），整屏：
/// - 左栏：摊子画、摊主一句、宗门库房各项资源；
/// - 中栏：货架 4×2，每格法宝图、名字（按品级上色）、“部位 · 品级”、灵石价（不够的转朱砂注“灵石不够”），买走的格子写“已售”；
/// - 右栏：选中那件的大图、名字、部位品级、所属套装、功效，和身上同部位那件比，价钱与买后余额，“买下即穿上”勾选，右下“买下”，左边“离开”。
/// 换货日子按规则 markets.blackMarketRestockPeriod 写（0 = 开局那批卖完不补）。
/// 只收灵石；买下后法宝到账时按勾选挪位（要穿就换上身，换下的进储物袋；不穿就留在 / 卸回储物袋）。
/// 布局读 gameWindows.json "blackMarket"."ink"（逻辑像素，按 1067×600 整屏摆）；只接游商密市，城里的法宝商仍开原版。
class CInkBlackMarketWindow final : public CWindowObject, public IMarketHolder, public IArtifactsHolder, public IGarrisonHolder
{
public:
	/// 有水墨布局且是游商密市（买法宝）时开水墨页并返回 true；否则什么都不做
	static bool open(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode);

	CInkBlackMarketWindow(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed);
	~CInkBlackMarketWindow();

	/// 资源变了（买下扣钱、别处花了钱）：整页重建
	void updateResources() override;
	/// 货架变了（买走一件）或法宝动了（到账、挪位）：先处理“买下即穿上”，再整页重建
	void updateArtifacts() override;
	/// 法宝到账（放进身上或储物袋时引擎按“麾下变了”通知）：处理“买下即穿上”，整页重建
	void updateGarrisons() override;
	bool holdsGarrison(const CArmedInstance * army) override;
	/// 买下后等法宝到账：客户端收到“新法宝”包不发界面通知，只能每帧看一眼，到了就挪位并重建，然后停
	void tick(uint32_t msPassed) override;
	void close() override;

private:
	const IMarket * market;
	const CGHeroInstance * hero;
	std::function<void()> onClosed;
	int selected = -1;          ///< 货架第几格（-1 = 自动选第一件还在的）
	bool wear = true;           ///< 买下即穿上
	ArtifactID pending;         ///< 刚买下、还没处理穿戴的那件
	std::set<ArtifactInstanceID> before; ///< 买之前修士身上已有的法宝（认出新到账的那件）
	std::shared_ptr<bool> alive;

	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;

	std::vector<ArtifactID> shelf() const;
	int priceOf(const ArtifactID & id) const;
	std::function<void()> guarded(std::function<void()> action);

	void build();
	void buildStock();
	void buildShelf();
	void buildDetail();
	void buy();
	/// 新买的那件到了没有；到了就按勾选挪位、清掉等待并返回 true
	bool settlePending();
};
