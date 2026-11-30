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

/// 修仙宗门玩法的灰盒窗口（2026-11-30，Claude）。全部用文字和纯色块，不依赖美术资源；正式外观以后走 cultivation-ui 的布局换皮。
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

/// 修炼院：进行中的批次、待领取、城中部队（培养、转修）、散修入口
class CultivationTrainingWindow : public CWindowObject
{
	const CGTownInstance * town;
	std::shared_ptr<CFilledTexture> background;
	std::vector<std::shared_ptr<CIntObject>> content;

	void rebuild();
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

	void rebuild();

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

public:
	explicit CultivationMercenaryWindow(const CGTownInstance * town);
	void refresh(ObjectInstanceID changedTown);
};

namespace CultivationUI
{
/// “灵石 1,200、庚金 30”
std::string resourceText(const ResourceSet & resources);
std::string realmName(int realm);
}
