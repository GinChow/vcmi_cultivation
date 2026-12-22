/*
 * BattleOnlyModeTab.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "InkLobbyPopups.h"

#include "../windows/CWindowObject.h"
#include "../../lib/constants/EntityIdentifiers.h"
#include "../../lib/mapping/CMap.h"


class CGHeroInstance;
class CCreatureSet;
class CMap;
class EditorCallback;
class BattleOnlyModeStartInfo;

class FilledTexturePlayerColored;
class CButton;
class CPicture;
class CLabel;
class CMultiLineLabel;
class BattleOnlyModeTab;
class CAnimImage;
class GraphicalPrimitiveCanvas;
class CTextInput;
class TransparentFilledRectangle;
class CToggleButton;
class IImage;

class BattleOnlyModeHeroSelector : public CIntObject
{
private:
	BattleOnlyModeTab& owner;

	std::shared_ptr<CPicture> backgroundImage;
	std::shared_ptr<CPicture> heroImage;
	std::shared_ptr<CLabel> heroLabel;
	std::vector<std::shared_ptr<CPicture>> creatureImage;
	std::vector<std::shared_ptr<CPicture>> secSkillImage;
	std::vector<std::shared_ptr<CPicture>> artifactImage;

	std::vector<std::shared_ptr<CPicture>> addIcon;

	void selectHero();
	void selectCreature(int slot);
	void selectSecSkill(int slot);
	void selectArtifact(int slot, ArtifactID artifactId);

	int id;

	/// 水墨开局大厅的一方牌子（lobby.json "inkNew"."battle"，概念图 10e）：图标区每次换配置整块重建，数字框一直留着
	std::shared_ptr<CIntObject> inkIcons;
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	std::vector<std::shared_ptr<CButton>> inkButtons;

	void buildInk();
	/// 水墨名册：choices 不含“空着”，开窗时补在最前；apply 收到的 0 就是“空着”
	void openInkPicker(const std::string & key, std::vector<InkChoice> choices, int selected, const std::function<void(int)> & apply);
	void openInkSpells(const std::vector<SpellID> & spells);
	void addInkHero();
	void addInkArmy();
	void addInkArtifacts();
	void addInkSkills();
	void addInkImage(const ImagePath & image, const Point & at);
	void addInkIcon(const AnimationPath & file, int frame, const Rect & target);

	void showCreature(int slot) const;
	void showSecSkill(int slot) const;
	void showArtifact(int slot) const;
	void showSpells() const;
	void setPrimarySkill(int index, int value);
	void setUnitCount(int slot, const std::string & text);
public:
	/// 水墨牌子：按当前配置重建图标、名字，数字框同步
	void updateInk();
	std::vector<std::shared_ptr<CAnimImage>> primSkills;
	std::vector<std::shared_ptr<GraphicalPrimitiveCanvas>> primSkillsBorder;
	std::vector<std::shared_ptr<CTextInput>> primSkillsInput;

	std::vector<std::shared_ptr<CTextInput>> selectedArmyInput;
	std::vector<std::shared_ptr<CTextInput>> selectedSecSkillInput;

	std::shared_ptr<CToggleButton> spellBook;
	std::shared_ptr<CToggleButton> warMachines;

	void setHeroIcon();
	void setCreatureIcons();
	void setSecSkillIcons();
	void setArtifactIcons();
	void manageSpells();
	BattleOnlyModeHeroSelector(int id, BattleOnlyModeTab& owner, Point position);
};

class BattleOnlyModeTab : public CIntObject
{
	friend class BattleOnlyModeHeroSelector;
private:
	std::shared_ptr<BattleOnlyModeStartInfo> startInfo;
	std::unique_ptr<CMap> map;
	std::shared_ptr<EditorCallback> cb;

	/// 水墨开局大厅的纯战斗页布局，不用时为空
	const JsonNode * inkLayout = nullptr;

	std::shared_ptr<CPicture> backgroundImage;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CMultiLineLabel> subTitle;

	std::shared_ptr<CButton> battlefieldSelector;
	std::shared_ptr<CButton> buttonReset;
	std::shared_ptr<BattleOnlyModeHeroSelector> heroSelector1;
	std::shared_ptr<BattleOnlyModeHeroSelector> heroSelector2;

	ColorRGBA disabledColor;
	ColorRGBA boxColor;
	ColorRGBA disabledBoxColor;

	void init();
	void onChange();
	void update();
	void setTerrainButtonText();
	std::string getBattlefieldName() const;
	/// 在这种地形上斗法、或攻这家宗门（terrain 为空时）用哪张战场图；没有时为空
	static ImagePath getBattlefieldImage(TerrainId terrain, FactionID town);
	void openInkTerrains();
	void selectTerrain();
	void reset();
	/// 这一方写作什么：我方 / 敌方 · 电脑；联网时写东家、来客的名字
	static std::string sideName(int side);
public:
	BattleOnlyModeTab();
	void applyStartInfo(std::shared_ptr<BattleOnlyModeStartInfo> si);
	/// 联网时有人入座、离席：两方牌子上写的名字跟着换（水墨版）
	void refreshSides();
	void startBattle();
	void setStartButtonEnabled();
};
