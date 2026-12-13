/*
 * CHeroBackpackWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowWithArtifacts.h"

class CFilledTexture;
class CPicture;
class CLabel;
struct InfoWindowStyle;

class CHeroBackpackWindow : public CStatusbarWindow, public CWindowWithArtifacts
{
public:
	CHeroBackpackWindow(const CGHeroInstance * hero, const std::vector<CArtifactsOfHeroPtr> & artsSets);
	void notFocusedClick() override;
	void keyPressed(EShortcut key) override;
	void updateArtifacts() override;
	
protected:
	std::shared_ptr<CArtifactsOfHeroBackpack> arts;
	std::vector<std::shared_ptr<CButton>> buttons;
	/// 模组布局给了 "title"、"close" 时才有：修士名与件数、关闭按钮
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CButton> closeButton;
	const CGHeroInstance * hero;
	const int windowMargin = 5;

	void updateTitle();
};

class CHeroQuickBackpackWindow : public CWindowWithArtifacts
{
public:
	CHeroQuickBackpackWindow(const CGHeroInstance * hero, ArtifactPosition targetSlot);
	/// 左上角放到点击处，再整个挪进屏幕（外框、题签伸到窗外的部分也算进去）
	void placeAt(const Point & cursorPosition);
	void gesture(bool on, const Point & initialPosition, const Point & finalPosition) override;
	void gesturePanning(const Point & initialPosition, const Point & currentPosition, const Point & lastUpdateDistance) override;
	void notFocusedClick() override;

private:
	std::shared_ptr<CArtifactsOfHeroQuickBackpack> arts;
	std::shared_ptr<CFilledTexture> stretchedBackground;
	/// 模组布局 "quick.tab" 给了、且点开的装备格有名字时才有：顶边题签牌和上面的字
	std::shared_ptr<CPicture> tab;
	std::shared_ptr<CLabel> tabLabel;
	/// 模组布局 "quick.style" 指的外观，没有时为空（原版底纹和玩家色边）
	const InfoWindowStyle * style;
	/// 贴进屏幕时离屏幕边的像素：至少 15，自带外框、题签时按它们伸出窗口的距离
	int screenMargin = 15;
	const int windowMargin = 5;

	void showAll(Canvas & to) override;
};
