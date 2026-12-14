/*
 * CHeroWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowWithArtifacts.h"

#include "../../lib/bonuses/IBonusBearer.h"

#include <vcmi/FactionMember.h>

class CGHeroInstance;

class CButton;
class CHeroWindow;
class LClickableAreaHero;
class LRClickableArea;
class LRClickableAreaWText;
class LRClickableAreaWTextComp;
class CArtifactsOfHeroMain;
class MoraleLuckBox;
class CToggleButton;
class CToggleGroup;
class CGStatusBar;
class CTextBox;
class CGarrisonInt;
class CSlider;

/// Button which switches hero selection
class CHeroSwitcher : public CIntObject
{
	const CGHeroInstance * hero;
	std::shared_ptr<CAnimImage> image;
	/// 水墨版（布局 "ink"."heroList"）：圆头像、环、等级章、名字
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	CHeroWindow * owner;
public:
	void clickPressed(const Point & cursorPosition) override;

	CHeroSwitcher(CHeroWindow * owner_, Point pos_, const CGHeroInstance * hero_, bool selected = false);
};

class CHeroWindow : public CStatusbarWindow, public IGarrisonHolder, public CWindowWithArtifacts
{
	std::shared_ptr<CLabel> name;
	std::shared_ptr<CLabel> title;

	/// 修士全身立绘（按职业挑图）和叠在立绘上面的槽框层，见布局 "figure"
	std::shared_ptr<CPicture> figure;
	std::shared_ptr<CPicture> figureOverlay;

	std::shared_ptr<CAnimImage> banner;

	std::vector<std::shared_ptr<CHeroSwitcher>> heroList;
	std::shared_ptr<CPicture> listSelection;

	std::shared_ptr<LRClickableAreaWText> portraitArea;
	std::shared_ptr<LRClickableArea>     portraitWikiArea;
	std::shared_ptr<CAnimImage> portraitImage;

	std::vector<std::shared_ptr<LRClickableAreaWTextComp>> primSkillAreas;
	std::vector<std::shared_ptr<CAnimImage>> primSkillImages;
	std::vector<std::shared_ptr<CLabel>> primSkillValues;

	std::shared_ptr<CLabel> expValue;
	std::shared_ptr<LRClickableAreaWText> expArea;

	std::shared_ptr<CLabel> manaValue;
	std::shared_ptr<LRClickableAreaWText> spellPointsArea;

	std::shared_ptr<LRClickableAreaWText> specArea;
	std::shared_ptr<CAnimImage> specImage;
	std::shared_ptr<CLabel> specName;
	std::shared_ptr<MoraleLuckBox> morale;
	std::shared_ptr<MoraleLuckBox> luck;
	std::vector< std::shared_ptr<CSecSkillPlace>> secSkills;
	std::vector<std::shared_ptr<CLabel>> secSkillNames;
	std::vector<std::shared_ptr<CLabel>> secSkillValues;
	std::shared_ptr<CSlider> secSkillSlider;

	std::shared_ptr<CButton> quitButton;
	std::shared_ptr<CTextBox> dismissLabel;
	std::shared_ptr<CButton> dismissButton;
	std::shared_ptr<CTextBox> questlogLabel;
	std::shared_ptr<CButton> questlogButton;
	std::shared_ptr<CButton> commanderButton;
	std::shared_ptr<CButton> backpackButton;

	std::shared_ptr<CToggleButton> tacticsButton;
	std::shared_ptr<CToggleGroup> formations;

	std::shared_ptr<CGarrisonInt> garr;
	std::shared_ptr<CArtifactsOfHeroMain> arts;

	std::vector<std::shared_ptr<CLabel>> labels;

	/// 水墨武侠修士整屏（概念图 03，布局 "ink" 是对象时）：圆头像、流派签与境界、主属性名与加成、专精说明、
	/// 道心气运字、修为灵力条、身上法器名、功法与储物袋计数、麾下修士数；随修士与法器变化在 buildInk() 里整组重建
	bool ink = false;
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	std::shared_ptr<CButton> inkSpellbook;
	std::shared_ptr<CButton> inkBackpack;
	void buildInk();
	/// 英雄技能体系 P5（2026-12-15）：修为块下半截（状态一句、闭关 / 提前出关键、闭关小印），布局 "ink"."experience"
	void buildInkCultivation();
	/// 功法格（主动 4 + 被动 2，按解锁表排位），布局 "techniques"，计数在 "ink"."skillsCount"
	void buildInkTechniques();
	/// 本窗按功法格画（布局有 "techniques" 且英雄按修为成长），不建原来的 8 格副技能
	bool inkTechniques = false;

public:
	const CGHeroInstance * curHero;

	CHeroWindow(const CGHeroInstance * hero);

	void updateArtifacts() override;
	void keyPressed(EShortcut key) override;

	void dismissCurrent(); //dismissed currently displayed hero (curHero)
	void commanderWindow();
	void switchHero(); //changes displayed hero
	void updateGarrisons() override;
	bool holdsGarrison(const CArmedInstance * army) override;
	void createBackpackWindow();

	//friends
	friend class CPlayerInterface;
};
