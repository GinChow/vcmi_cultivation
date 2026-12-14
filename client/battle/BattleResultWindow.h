/*
 * BattleResultWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"

#include "../../lib/texts/MetaString.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/battle/BattleSide.h"

struct BattleResult;
class JsonNode;

class CLabel;
class CButton;
class CAnimImage;
class VideoWidget;
class CPlayerInterface;
class CTextBox;

struct BattleResultResources
{
	VideoPath prologueVideo;
	VideoPath loopedVideo;
	AudioPath musicName;
	/// 非空时从该音乐集合随机选曲播放，优先于 musicName
	std::string musicSet;
	MetaString resultText;
};

/// Class which is responsible for showing the battle result window
class BattleResultWindow : public WindowBase
{
private:
	std::shared_ptr<CPicture> background;
	std::vector<std::shared_ptr<CLabel>> labels;
	std::shared_ptr<CButton> exit;
	std::shared_ptr<CButton> repeat;
	/// 折损兵头像下的框（模组布局 "casualtyFrame"），先于头像建、画在下面
	std::vector<std::shared_ptr<CPicture>> casualtyFrames;
	std::vector<std::shared_ptr<CAnimImage>> icons;
	/// 折损兵头像上的罩（模组布局 "casualtyOverlay"，如把方头像罩成圆的泥金环），晚于头像建、画在上面
	std::vector<std::shared_ptr<CPicture>> casualtyOverlays;
	/// 两方头像角上的胜 / 败 / 遁 / 和印（模组布局 "seals"）
	std::vector<std::shared_ptr<CPicture>> seals;
	/// 本方修士的修为进度条：槽、填充（填充按进度裁宽）（模组布局 "experience"）
	std::shared_ptr<CPicture> experienceTrack;
	std::shared_ptr<CPicture> experienceFill;
	std::shared_ptr<CTextBox> description;
	std::shared_ptr<VideoWidget> videoPlayer;
	std::shared_ptr<CPicture> resultArtwork;
	/// 2026-12-14 水墨结算（概念图 07）的部件：立绘、竖排名、印、晋升、法宝格、大头像折损格、回看战报键……
	/// 都按建的先后叠画，这里只负责留住
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	std::shared_ptr<CButton> logButton;
	CPlayerInterface & owner;

	BattleResultResources getResources(const BattleResult & br);
	/// 主将名下一行：修士写“流派 · N级”，野怪写“野生妖兽”，没有修士守城写“宗门驻守”
	std::string sideSubtitle(const BattleResult & br, BattleSide side) const;
	/// 本方修士得了修为时建“修为 +N”、进度条和“现有 / 下一级”（模组布局 "experience"）
	void addExperience(const BattleResult & br, const JsonNode & node);
	void addCultivation(const BattleResult & br, const JsonNode & node); ///< 修士的修为所得（英雄技能体系 P5）
	/// 水墨结算：右边本方修士立绘、竖排名字、等级 / 败遁和印、底下一句提示（布局 "figure" 等）
	void addFigure(const BattleResult & br, const std::string & resultKey);
	/// 水墨结算：晋升印和“七级 → 八级”（布局 "levelUp"）
	void addLevelUp(const BattleResult & br);
	/// 水墨结算：缴获 / 失去 / 保住的法宝一排（布局 "loot"）
	void addLoot(const BattleResult & br, const std::string & resultKey);

	void buttonPressed(int button); //internal function for button callbacks
public:
	BattleResultWindow(const BattleResult & br, CPlayerInterface & _owner, bool allowReplay = false);

	void bExitf(); //exit button callback
	void bRepeatf(); //repeat button callback
	std::function<void(int result)> resultCallback; //callback receiving which button was pressed

	void activate() override;
};
