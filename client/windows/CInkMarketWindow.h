/*
 * CInkMarketWindow.h, part of VCMI engine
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
VCMI_LIB_NAMESPACE_END

class CButton;
class CLabel;
class CSlider;

/// 水墨武侠坊市整屏（概念图 34 兑换、34b 赠予，2026-12-14）。
/// townWindows.json 有 "market"."ink" 时，资源兑换（RESOURCE_RESOURCE）与资源赠予（RESOURCE_PLAYER）改开这一页；
/// 宝物买卖、散修等其余模式仍走原版 CMarketWindow（左栏也列这些页签，点了把关窗回调移交过去再开原版窗口）。
/// 页面：
///  * 左栏模式页签；
///  * “我出”资源格（图标、名、现有数），兑换时右边“换得”资源格带比价（出 : 得），赠予时右边是“送给”各家卡片；
///  * 中下成交框：双方大图、要出的数和余下多少、能得的数和成交后多少、比价、滑条（份数，修仙规则的每期额度已算进上限）、最少 / 最多；
///  * 右栏：兑换时列坊市座数与稀有互换比价（当前座数高亮）和今日成交，赠予时列与对方的盟约和往来记录；
///  * 右下“离开”与“成交 / 赠予”。送给敌家先问一句。
/// 成交、往来记录只记在本次运行里（存档不带），用来回看刚做过的几笔。
/// 布局读 townWindows.json "market"."ink"（整屏，逻辑像素），各节点见 cpp 里各 buildXxx 的注释；文字 vcmi.inkMarket.*。
class CInkMarketWindow final : public CWindowObject, public IMarketHolder
{
public:
	/// 有水墨布局且模式是兑换或赠予时开水墨页并返回 true；否则什么都不做，调用方照旧开原版窗口
	static bool open(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode);

	CInkMarketWindow(const IMarket * market, const CGHeroInstance * hero, const std::function<void()> & onClosed, EMarketMode mode);
	~CInkMarketWindow();

	/// 资源变了（成交回来、别处花了钱）：份数归零，整页按新数重建
	void updateResources() override;
	void close() override;

private:
	const IMarket * market;
	const CGHeroInstance * hero;
	std::function<void()> onClosed;
	EMarketMode mode;
	std::vector<EMarketMode> tabs;     ///< 左栏页签依次对应的模式
	std::vector<GameResID> resources;  ///< 灵石在前，其余按资源表顺序
	GameResID bid = GameResID::NONE;   ///< 我出
	GameResID want = GameResID::NONE;  ///< 换得（兑换）
	PlayerColor receiver = PlayerColor::CANNOT_DETERMINE; ///< 送给（赠予）
	int lots = 0;                      ///< 滑条值：兑换为份数（每份出 give 得 get），赠予为数目
	std::shared_ptr<bool> alive;

	std::vector<std::shared_ptr<CIntObject>> fixed;
	std::vector<std::shared_ptr<CIntObject>> parts;
	std::shared_ptr<CSlider> slider;
	std::shared_ptr<CButton> deal;
	std::shared_ptr<CButton> fewest;
	std::shared_ptr<CButton> most;
	std::shared_ptr<CLabel> giveNumber;
	std::shared_ptr<CLabel> giveNote;
	std::shared_ptr<CLabel> getNumber;
	std::shared_ptr<CLabel> getNote;
	std::shared_ptr<CLabel> middleTick;
	std::shared_ptr<CLabel> maxTick;

	void build();
	void buildTabs();
	void buildGive();
	void buildGet();
	void buildPlayers();
	void buildBox();
	void buildSideSwap();
	void buildSidePact();
	/// 滑条动了只改成交框里的数与按钮状态（不重建，滑条回调里不能删滑条自己）
	void updateBox();

	/// 兑换比价：出 give 份 a 得 get 份 b；规则不许换或两边相同返回 false
	bool offerFor(GameResID a, GameResID b, int & give, int & get) const;
	/// 当前选择每份出几、得几（赠予 1 : 1）；没选全返回 false
	bool currentOffer(int & give, int & get) const;
	/// 修仙规则下本期这种资源经坊市还能得多少；-1 = 不限
	int capRemaining(GameResID resource) const;
	int maxLots() const;
	int owned(GameResID resource) const;
	std::vector<PlayerColor> giftPlayers() const;
	std::string playerName(PlayerColor player) const;
	std::string tabName(EMarketMode tabMode) const;

	/// 热区点击：改选择（change）后份数归零、整页重建；窗口已关则什么都不做
	std::function<void()> selecting(std::function<void()> change);
	void switchMode(EMarketMode newMode);
	void makeDeal();
};
