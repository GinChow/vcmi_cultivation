/*
 * SettingsMainContainer.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "gui/InterfaceObjectConfigurable.h"

class BattleInterface;
class CTabbedInt;
enum class EUserEvent;

/// <summary>
///Original H3 settings were replaced with this window in Github PR #1540. New options added are intended to be clientside settings.
///By design, most new options that alter gameplay UI from now on should be added to "gameTweaks" config key.
/// </summary>
class SettingsMainWindow : public InterfaceObjectConfigurable
{
private:
	BattleInterface * parentBattleInterface;
	std::shared_ptr<CTabbedInt> tabContentArea;
	/// 是否画原版玩家色边框；布局 JSON 写 "drawBorder": false 时不画（窗口底图自带外框，如修仙水墨界面）
	bool drawWindowBorder = true;

	std::shared_ptr<CIntObject> createTab(size_t index);
	void openTab(size_t index);


	void loadGameButtonCallback();
	void saveGameButtonCallback();
	void quitGameButtonCallback();
	void backButtonCallback();
	void restartGameButtonCallback();
	void mainMenuButtonCallback();
public:
	SettingsMainWindow(BattleInterface * parentBattleInterface = nullptr);

	/// 切到第 index 页（同点左栏页签；水墨快捷键窗左栏回这里用）
	void selectTab(size_t index);
	void close(); //TODO: copypaste of WindowBase::close(), consider changing Windowbase to IWindowbase with default close() implementation and changing WindowBase inheritance to CIntObject + IWindowBase
	void showAll(Canvas & to) override;
	void onScreenResize() override;
};

