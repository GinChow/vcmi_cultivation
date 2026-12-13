/*
 * QuickRecruitmentWindow.h, part of VCMI engine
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

class CGTownInstance;

class CButton;
class CLabel;
class CSlider;
class CreatureCostBox;
class CreaturePurchaseCard;
class CFilledTexture;

class QuickRecruitmentWindow : public CWindowObject
{
public:
	int getAvailableCreatures();
	void updateAllSliders();
	QuickRecruitmentWindow(const CGTownInstance * townd, Rect startupPosition);
	void showAll(Canvas & to) override;

private:
	void initWindow(Rect startupPosition);

	void setButtons();
	void setCancelButton();
	void setBuyButton();
	void setMaxButton();

	void setCreaturePurchaseCards();

	void maxAllCards(std::vector<std::shared_ptr<CreaturePurchaseCard>> cards);
	void maxAllSlidersAmount(std::vector<std::shared_ptr<CreaturePurchaseCard>> cards);
	void purchaseUnits();

	const CGTownInstance * town;
	std::shared_ptr<CButton> maxButton;
	std::shared_ptr<CButton> buyButton;
	std::shared_ptr<CButton> cancelButton;
	std::shared_ptr<CreatureCostBox> totalCost;
	std::vector<std::shared_ptr<CreaturePurchaseCard>> cards;
	std::shared_ptr<CFilledTexture> backgroundTexture;
	std::shared_ptr<CPicture> costBackground;

	/// 水墨武侠版（概念图 36b）：布局 townWindows.json "quickRecruit"."ink" 为节点时启用，各键见 QuickRecruitmentWindow.cpp 的 inkQuickLayout。
	/// 每阶一行（未建、本周已招完的也列出），各行一根滑条，合起来不超过手头资源（可选留一笔灵石）
	struct InkRow
	{
		int level = 0;
		std::vector<CreatureID> ids;  ///< 本阶可招的兵（已建时从基础到升级；未建时只放本阶第一种）
		size_t index = 0;             ///< ids 里当前招哪一种
		bool built = false;
		int available = 0;
		int value = 0;
		const CCreature * creature() const;
	};
	bool ink = false;
	std::vector<InkRow> inkRows;
	std::vector<std::shared_ptr<CSlider>> inkSliders;
	std::vector<std::shared_ptr<CLabel>> inkCounts;
	std::vector<std::shared_ptr<CLabel>> inkSubtotals;
	std::vector<std::shared_ptr<CIntObject>> inkFixedParts;  ///< 标题、表头、取消键等不变的部分
	std::vector<std::shared_ptr<CIntObject>> inkParts;       ///< 各行
	std::vector<std::shared_ptr<CIntObject>> inkFooter;      ///< 合计、提示、留存勾选
	std::shared_ptr<CButton> inkBuy;
	std::shared_ptr<bool> inkAlive = std::make_shared<bool>(true);
	void initInk();
	void buildInkRows();
	void buildInkFooter();
	void inkSliderMoved(size_t row, int to);
	int inkAffordable(size_t row) const;
	void inkMaxAll();
	void inkPurchase();

public:
	~QuickRecruitmentWindow();
};
