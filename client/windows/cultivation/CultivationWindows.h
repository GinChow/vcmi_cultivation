/*
 * CultivationWindows.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../CWindowObject.h"
#include "../../../lib/constants/EntityIdentifiers.h"
#include "../../../lib/ResourceSet.h"

VCMI_LIB_NAMESPACE_BEGIN
class CGTownInstance;
class CArmedInstance;
class CGHeroInstance;
class CSpell;
VCMI_LIB_NAMESPACE_END

class CFilledTexture;
class CLabel;
class CSlider;
class TransparentFilledRectangle;

/// 修仙宗门玩法的窗口（2026-11-30，Claude）。
/// 模组提供 config/widgets/cultivationWindows.json（cultivation-ui，由 h3_art_design/town-popups-2026-11-30/tools/engine_cultivation.py 生成）时
/// 用换皮版排版（青绿金碧：九宫格面板、题签牌、朱漆 / 石青按钮、卡片、头像环、流派小印、研究珠；照 town-popups 概念图）；没有时保持灰盒（文字 + 纯色块）。
/// 状态变化由网络包 SetTownCultivation、SetSectCultivation 触发 refresh()。

/// 文字按钮：半透明底 + 文字，点击回调；不可用时变灰、点击无效
class CultivationButton : public CIntObject
{
	std::function<void()> callback;
	std::shared_ptr<TransparentFilledRectangle> back;
	std::shared_ptr<CLabel> label;
	bool enabled;

public:
	CultivationButton(const Rect & area, const std::string & text, std::function<void()> callback, bool enabled = true);
	void clickPressed(const Point & cursorPosition) override;
};

/// 透明点击区（藏经阁点选流派行）
class CultivationClickArea : public CIntObject
{
	std::function<void()> callback;

public:
	CultivationClickArea(const Rect & area, std::function<void()> callback);
	void clickPressed(const Point & cursorPosition) override;
};

/// 选人数：滑条 + 实时费用说明 + 确定/取消
class CultivationCountWindow : public CWindowObject
{
	std::function<std::string(int)> describe;
	std::function<void(int)> onConfirm;
	int amount;
	std::shared_ptr<CFilledTexture> background;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> amountLabel;
	std::shared_ptr<CLabel> detail;
	std::shared_ptr<CSlider> slider;
	std::vector<std::shared_ptr<CIntObject>> buttons;

	void update();

public:
	CultivationCountWindow(const std::string & titleText, int maxAmount, std::function<std::string(int)> describe, std::function<void(int)> onConfirm);
};

/// 换皮版选项窗：一列选项按钮（培养目标、转修流派），点一项即回调并关窗；没有换皮布局时不用它
class CultivationChoiceWindow : public CWindowObject
{
	std::vector<std::shared_ptr<CIntObject>> content;

public:
	CultivationChoiceWindow(const std::string & titleText, const std::string & description, const std::vector<std::string> & options, std::function<void(int)> onChoose);
};

/// 修炼院：进行中的批次、待领取、城中部队（培养、转修）、散修入口
class CultivationTrainingWindow : public CWindowObject
{
	const CGTownInstance * town;
	std::shared_ptr<CFilledTexture> background;
	std::vector<std::shared_ptr<CIntObject>> content;

	void rebuild();
	void rebuildGreybox();
	void rebuildSkinned();
	void chooseTraining(const CArmedInstance * army, SlotID slot);
	void chooseTransfer(const CArmedInstance * army, SlotID slot);

public:
	explicit CultivationTrainingWindow(const CGTownInstance * town);
	void refresh(ObjectInstanceID changedTown);
};

/// 藏经阁：六流派的研究进度、立项
class CultivationResearchWindow : public CWindowObject
{
	const CGTownInstance * town;
	std::shared_ptr<CFilledTexture> background;
	std::vector<std::shared_ptr<CIntObject>> content;
	int selectedSchool = 0; ///< 换皮版右栏显示哪个流派（0 = 还没选，取第一个能研究的）

	void rebuild();
	void rebuildGreybox();
	void rebuildSkinned();

public:
	explicit CultivationResearchWindow(const CGTownInstance * town);
	void refresh();
};

/// 迎客峰散修：本周期池子、招募
class CultivationMercenaryWindow : public CWindowObject
{
	const CGTownInstance * town;
	std::shared_ptr<CFilledTexture> background;
	std::vector<std::shared_ptr<CIntObject>> content;

	void rebuild();
	void rebuildGreybox();
	void rebuildSkinned();

public:
	explicit CultivationMercenaryWindow(const CGTownInstance * town);
	void refresh(ObjectInstanceID changedTown);
};

/// 突破成功窗（英雄技能体系 P5，2026-12-15）：复用修为精进的水墨墨带。布局 gameWindows.json "breakthrough"."ink"，缺的键退回 "levelUp"."ink"：
/// "background"、"figure"、"line"、"primary"（同修为精进，加的那几项标 +n）、"hint"、"note"、"cards"（只读、不用选）、"ok"。
/// 客户端收到 SetHeroCultivation 且英雄境界升了时弹出（CultivationUI::heroCultivationChanged），内容全按本地数据算：
/// 四维加点取 HeroCultivationState::lastPoints，新功法取规则表的解锁表（服务器随后才发 SetSecSkill）
class CultivationBreakthroughWindow : public CWindowObject
{
	const CGHeroInstance * hero;
	std::vector<std::shared_ptr<CIntObject>> parts;

public:
	explicit CultivationBreakthroughWindow(const CGHeroInstance * hero);
	void close() override; ///< 按提示框排队弹出，关窗时放行下一个排队窗口
};

namespace CultivationUI
{
/// ---- 英雄技能体系 P5 界面用（2026-12-15） ----
/// 修仙规则下这名英雄按修为成长（境界 = 等级）
bool heroCultivates(const CGHeroInstance * hero);
/// 士气、运气已停用（settings.combat 四张骰子表都为空）：界面不再显示道心、气运
bool moraleLuckHidden();
/// 境界首字（炼 / 筑 / 金 / 元 / 化），头像角标用；不按修为成长的英雄写等级数字
std::string realmShort(const CGHeroInstance * hero);
/// 境界名（筑基）；不按修为成长的英雄写“%d级”
std::string heroLevelText(const CGHeroInstance * hero);
/// “地品 · 剑修”（没有品阶时只写流派）
std::string gradeSchoolLine(const CGHeroInstance * hero);
/// 修为悬停（《英雄技能体系》9.2 / 9.4）
std::string progressHover(const CGHeroInstance * hero);

/// 功法格：主动 4 + 被动 2，按解锁表排位
struct TechniqueSlot
{
	SecondarySkill skill = SecondarySkill::NONE; ///< NONE = 空位（如体修第 4 主动）
	int realm = 0; ///< 解锁境界
	bool learned = false;
	bool aura = false;
	bool trigger = false; ///< 触发专精的那门（炼气第一门）
	int mana = 0; ///< 主动功法的灵力
};
struct TechniqueSlots
{
	std::array<TechniqueSlot, 4> active;
	std::array<TechniqueSlot, 2> passive;
	int activeLearned = 0;
	int passiveLearned = 0;
};
TechniqueSlots techniqueSlots(const CGHeroInstance * hero);
/// 这门功法是不是主动（技能带 SPELL 加成）；主动时 spell 填对应法术
bool techniqueActive(SecondarySkill skill, SpellID * spell = nullptr);
/// 英雄有没有能施放的功法（不用法术书）
bool hasTechniqueSpells(const CGHeroInstance * hero);
/// 功法法术的射程（battleEffects.technique.reach）；不是功法时 -1
int techniqueReach(const CSpell * spell);
/// 已领悟、能施放的主动功法法术，按功法格（解锁表）排位；斗法快捷栏用
std::vector<SpellID> techniqueSpells(const CGHeroInstance * hero);

/// 一场战斗的经验折成多少修为（同服务器 grantCultivation：余数结转、满了作废、闭关中不涨）
struct CultivationGain
{
	int realm = 0;
	int before = 0;
	int after = 0;
	bool full = false;
};
CultivationGain cultivationGain(const CGHeroInstance * hero, int64_t experience);

/// 斗法结算：打败野外妖兽时，计入修为的经验与因妖兽境界过低作废的经验（同服务器 BattleResultProcessor 的 S3 逐单位判断）。
/// enemy 不是野外妖兽、或英雄不按修为成长时两项都是 0
struct WildExperience
{
	int64_t counted = 0;
	int64_t voided = 0;
};
WildExperience wildExperience(const CGHeroInstance * hero, const CArmedInstance * enemy, const std::map<CreatureID, si32> & casualties);

/// 修士窗口的闭关键：本地先查条件，弹 9.4 确认框，确认后发 CultivationAction
void askStartSeclusion(const CGHeroInstance * hero);
void askEndSeclusion(const CGHeroInstance * hero);
/// 收到 SetHeroCultivation 后：刷新开着的修士窗口；brokeThrough（包里带了新等级）时给本方玩家弹突破窗
void heroCultivationChanged(const CGHeroInstance * hero, bool brokeThrough);

/// “灵石 1,200、庚金 30”
std::string resourceText(const ResourceSet & resources);
std::string realmName(int realm);
/// 模组给了换皮布局（config/widgets/cultivationWindows.json）
bool skinned();
/// 窗口底图（换皮面板）与选项：有换皮时透明叠放、无矩形投影；没有时为空图 + 金边
ImagePath panelImage(const std::string & key);
int windowOptions();
}
