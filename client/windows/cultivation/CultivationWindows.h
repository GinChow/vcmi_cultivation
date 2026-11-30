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

namespace CultivationUI
{
/// “灵石 1,200、庚金 30”
std::string resourceText(const ResourceSet & resources);
std::string realmName(int realm);
/// 模组给了换皮布局（config/widgets/cultivationWindows.json）
bool skinned();
/// 窗口底图（换皮面板）与选项：有换皮时透明叠放、无矩形投影；没有时为空图 + 金边
ImagePath panelImage(const std::string & key);
int windowOptions();
}
