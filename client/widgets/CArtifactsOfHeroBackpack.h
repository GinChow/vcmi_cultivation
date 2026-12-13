/*
 * CArtifactsOfHeroBackpack.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CArtifactsOfHeroBase.h"

struct ArtifactLocation;

class CListBoxWithCallback;
class CSlider;

class CArtifactsOfHeroBackpack : public CArtifactsOfHeroBase
{
public:
	CArtifactsOfHeroBackpack(size_t slotsColumnsMax, size_t slotsRowsMax);
	CArtifactsOfHeroBackpack();
	void onSliderMoved(int newVal);
	void updateBackpackSlots() override;
	size_t getActiveSlotRowsNum();
	size_t getSlotsNum();
	/// 储物格多于一屏时的竖滑条（换皮用），没有滑条时为空
	std::shared_ptr<CSlider> getSlider() const;

protected:
	std::shared_ptr<CListBoxWithCallback> backpackListBox;
	std::vector<std::shared_ptr<CPicture>> backpackSlotsBackgrounds;
	/// 每格的底图（initAOHbackpack 建格时用），默认修士界面的空格 heroWindow/artifactSlotEmpty
	ImagePath slotBackground;
	size_t slotsColumnsMax;
	size_t slotsRowsMax;
	const int slotSizeWithMargin = 46;
	const int sliderPosOffsetX = 5;
	int backpackPos; // Position to display artifacts in heroes backpack

	void initAOHbackpack(size_t slots, bool slider);
	size_t calcRows(size_t slots);
};

class CArtifactsOfHeroQuickBackpack : public CArtifactsOfHeroBackpack
{
public:
	CArtifactsOfHeroQuickBackpack(const ArtifactPosition filterBySlot);
	/// 格底换图（要在 setHero 之前调）：slot 非空时换掉每格的底图；filler 非空时把末行空着的位置也补上这张底图，
	/// 让格子排成整齐的列 × 行（空位只是底图，不能点）
	void setSlotImages(const ImagePath & slot, const ImagePath & filler);
	void setHero(const CGHeroInstance * hero);
	ArtifactPosition getFilterSlot();
	void selectSlotAt(const Point & position);
	void swapSelected();

private:
	ArtifactPosition filterBySlot;
	ImagePath fillerBackground;
};
