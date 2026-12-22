/*
 * ExtraOptionsTab.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "ExtraOptionsTab.h"

#include "CSelectionBase.h"

#include "../widgets/Buttons.h"
#include "../widgets/CTextInput.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"

static void extendButtonHitArea(const std::shared_ptr<CToggleButton> & button, const std::shared_ptr<CLabel> & label)
{
	if(button && label)
		button->pos = button->pos.include(label->pos);
}

static JsonPath extraOptionsConfigLocation()
{
	// 水墨开局大厅把额外选项和回合选项并成一页（概念图 10d）；征途的开局选项仍用原来的
	const JsonNode & ink = inkNewLayout(SEL->screenType);
	return ink.isNull() ? JsonPath::builtin("config/widgets/extraOptionsTab.json") : JsonPath::fromJson(ink["rules"]["config"]);
}

ExtraOptionsTab::ExtraOptionsTab()
	: OptionsTabBase(extraOptionsConfigLocation())
{
	extendButtonHitArea(widget<CToggleButton>("buttonCheatAllowed"), widget<CLabel>("labelCheatAllowed"));
	extendButtonHitArea(widget<CToggleButton>("buttonUnlimitedReplay"), widget<CLabel>("labelUnlimitedReplay"));
	extendButtonHitArea(widget<CToggleButton>("buttonRecordGame"), widget<CLabel>("labelRecordGame"));

	// 水墨规则页：输入框建好时会抢到焦点，放掉，免得一进大厅按键就打进计时框
	if(!inkNewLayout(SEL->screenType).isNull())
		for(const auto * name : {"chessFieldBase", "chessFieldTurn", "chessFieldBattle", "chessFieldUnit"})
			if(auto field = widget<CTextInput>(name))
				field->removeFocus();

	if(auto textureCampaignOverdraw = widget<CFilledTexture>("textureCampaignOverdraw"))
		textureCampaignOverdraw->disable();
}
