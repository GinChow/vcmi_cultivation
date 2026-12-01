/*
 * BattleResultWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleResultWindow.h"

#include "BattleWindow.h"
#include "BattleTheme.h"

#include "../GameInstance.h"
#include "../Client.h"
#include "../CServerHandler.h"
#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "media/IMusicPlayer.h"
#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/VideoWidget.h"

#include "../../lib/CStack.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/ConditionalWait.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/battle/IBattleState.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/networkPacks/PacksForClientBattle.h"
#include "../../lib/texts/CGeneralTextHandler.h"

/// 斗法结算窗的模组布局：battleWindow2.json 的 "result" 节，没有时为空节点、一律按原版。
/// "background" 底图（给了就不再按玩家色染）；"exit"/"repeat" 按钮 {x, y, image}，"buttonBorder": false 不描边；
/// "applyLabel"、"sideResult": [左, 右]、"names": [左, 右]、"casualtiesTitle"、"attackerLabel"、"defenderLabel" 标签（"hidden": true 不显示）；
/// "winColor"/"loseColor" 胜负字色；"portraits": [左, 右]；"casualties": [{x 中心, y, w 最宽}, …]，"casualtyFrame" 每个兵头像下的框图与
/// "casualtyFrameOffset"，"countColor"、"emptyColor"；"description": {x, y, w, h, color, "compact": true 合并空行, "slider": 滑条换皮}；
/// "video": false 不放原版胜负动画；
/// "artwork": {"victory", "defeat", "escape", "surrender", x, y} 按本方胜负换题图，本方撤退 / 投降有专门的图就用，没有就用 "defeat"。
/// 2026-12-02 青金结算窗加的（都可省，省了就不建）：
/// "portraits": [{x, y, "w"}] 给了 w 时头像按这个宽等比放大；"subtitles": [左, 右] 主将名下一行（修士“流派 · N级”、野怪“野生妖兽”）；
/// "seals": {"winner", "loser", "escaped", "surrendered", "positions": [左, 右]} 两方头像角上的印，输方按结局（打输 / 撤退 / 投降）挑；
/// "experience": {"label", "value", "bar": {x, y, "track", "fill", "fillOffset"}} 本方修士赢了才有：“修为 +N”、进度条（填充按本级进度裁宽）、
/// “现有 / 下一级所需”，给了这一节时说明里不再接原版那句“鉴于……获得 N 点经验值”；
/// "rounds" 斗法回合数标签；"sideLabels": true 时折损两栏的标题按本方写“我方 / 敌方”（不写“进攻方 / 防守方”）；
/// "casualtyOverlay" + "casualtyOverlayOffset" 盖在每个折损兵头像上的图；"exitSolo": {x, y} 没有“重看”时“确定”挪到这里。
/// 新加的字在翻译里：cultivation.battleResult.{heroLine, wild, garrison, experience, experienceValue, rounds, ours, enemy}。
static const JsonNode & resultLayout()
{
	return BattleTheme::config()["result"];
}

/// 汉字数字（0～99），回合数、修士等级用；更大的数照写阿拉伯数字
static std::string chineseNumber(int value)
{
	static const std::array<std::string, 10> digits = {"零", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
	if(value < 0 || value >= 100)
		return std::to_string(value);
	if(value < 10)
		return digits[value];
	const int tens = value / 10;
	const int ones = value % 10;
	return (tens > 1 ? digits[tens] : std::string()) + "十" + (ones ? digits[ones] : std::string());
}

/// 按布局建标签：节点 "hidden": true 时不建（返回空）
static std::shared_ptr<CLabel> resultLabel(const JsonNode & node, const Point & position, EFonts font, ETextAlignment alignment, const ColorRGBA & color, const std::string & text)
{
	if(node["hidden"].Bool())
		return nullptr;
	return WidgetLayout::label(node, position, font, alignment, WidgetLayout::remapColor(resultLayout()["colors"], color), text);
}

static const JsonNode & resultSide(const JsonNode & node, int side)
{
	static const JsonNode empty;
	if(node.isVector() && side < node.Vector().size())
		return node.Vector()[side];
	return empty;
}

BattleResultWindow::BattleResultWindow(const BattleResult & br, CPlayerInterface & _owner, bool allowReplay)
	: owner(_owner)
{
	OBJECT_CONSTRUCTION;
	const bool jadeTheme = JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["jadeTheme"].Bool();
	const JsonNode & layout = resultLayout();
	auto addLabel = [this](const std::shared_ptr<CLabel> & label)
	{
		if(label)
			labels.push_back(label);
	};

	background = std::make_shared<CPicture>(WidgetLayout::image(layout["background"], ImagePath::builtin("CPRESULT")));
	if(layout["background"].isNull())
		background->setPlayerColor(owner.playerID);
	pos = center(background->pos);

	const bool buttonBorder = layout["buttonBorder"].isNull() || layout["buttonBorder"].Bool();
	const std::optional<ColorRGBA> borderColor = buttonBorder ? std::optional<ColorRGBA>(jadeTheme ? ColorRGBA(154, 176, 161) : Colors::METALLIC_GOLD) : std::nullopt;

	exit = std::make_shared<CButton>(Point(384, 505), AnimationPath::builtin("iok6432.def"), std::make_pair("", ""), [this](){ bExitf();}, EShortcut::GLOBAL_ACCEPT);
	exit->setBorderColor(borderColor);
	WidgetLayout::applyButton(exit, layout["exit"]);

	auto battle = owner.cb->getBattle(br.battleID);
	const auto * attackerPlayer = GAME->server().client->gameInfo().getPlayerState(battle->sideToPlayer(BattleSide::ATTACKER));
	const auto * defenderPlayer = GAME->server().client->gameInfo().getPlayerState(battle->sideToPlayer(BattleSide::DEFENDER));
	bool isAttackerHuman = attackerPlayer && attackerPlayer->isHuman();
	bool isDefenderHuman = defenderPlayer && defenderPlayer->isHuman();
	bool onlyOnePlayerHuman = isAttackerHuman != isDefenderHuman;

	if((allowReplay || owner.cb->getStartInfo()->extraOptionsInfo.unlimitedReplay) && onlyOnePlayerHuman)
	{
		repeat = std::make_shared<CButton>(Point(24, 505), AnimationPath::builtin("icn6432.def"), std::make_pair("", ""), [this](){ bRepeatf();}, EShortcut::GLOBAL_CANCEL);
		repeat->setBorderColor(borderColor);
		WidgetLayout::applyButton(repeat, layout["repeat"]);
		addLabel(resultLabel(layout["applyLabel"], Point(232, 520), FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, LIBRARY->generaltexth->translate("vcmi.battleResultsWindow.applyResultsLabel")));
	}
	else if(layout["exitSolo"].isStruct())
		WidgetLayout::applyButton(exit, layout["exitSolo"]);

	// 两边“胜利/失败”：布局给了 winColor/loseColor 时按胜负着色
	for(auto side : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		const bool sideWon = br.winner == side;
		const int s = static_cast<int>(side);
		const Point fallback = side == BattleSide::ATTACKER ? Point(59, 124) : Point(sideWon ? 412 : 408, 124);
		const ColorRGBA color = WidgetLayout::color(layout[sideWon ? "winColor" : "loseColor"], Colors::WHITE);
		addLabel(resultLabel(resultSide(layout["sideResult"], s), fallback, FONT_SMALL, ETextAlignment::CENTER, color, LIBRARY->generaltexth->allTexts[sideWon ? 410 : 411]));
	}

	addLabel(resultLabel(layout["casualtiesTitle"], Point(232, 302), FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW,  LIBRARY->generaltexth->allTexts[407]));
	// 折损两栏的标题：原版写“进攻方 / 防守方”；"sideLabels" 时按本方在哪边写“我方 / 敌方”
	std::array<std::string, 2> casualtyTitles = {LIBRARY->generaltexth->allTexts[408], LIBRARY->generaltexth->allTexts[409]};
	if(layout["sideLabels"].Bool())
	{
		const std::string ours = LIBRARY->generaltexth->translate("cultivation.battleResult.ours");
		const std::string enemy = LIBRARY->generaltexth->translate("cultivation.battleResult.enemy");
		const bool weAttack = battle->battleGetMySide() == BattleSide::ATTACKER;
		casualtyTitles = {weAttack ? ours : enemy, weAttack ? enemy : ours};
	}
	addLabel(resultLabel(layout["attackerLabel"], Point(232, 332), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, casualtyTitles[0]));
	addLabel(resultLabel(layout["defenderLabel"], Point(232, 428), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, casualtyTitles[1]));

	std::array<std::string, 2> sideNames = {"N/A", "N/A"};

	for(auto i : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		auto heroInfo = owner.cb->getBattle(br.battleID)->battleGetHeroInfo(i);
		const std::array xs = {21, 392};
		const JsonNode & portraitNode = resultSide(layout["portraits"], static_cast<int>(i));
		const Point portrait = WidgetLayout::point(portraitNode, Point(xs[static_cast<int>(i)], 38));
		// 布局给了 "w" 时头像（修士和兵种大头像都是 58×64）按这个宽等比放大
		const int portraitWidth = static_cast<int>(portraitNode["w"].Integer());
		auto makePortrait = [&portrait, portraitWidth](const AnimationPath & path, size_t index)
		{
			if(portraitWidth > 0)
				return std::make_shared<CAnimImage>(path, index, Rect(portrait.x, portrait.y, portraitWidth, portraitWidth * 64 / 58));
			return std::make_shared<CAnimImage>(path, index, 0, portrait.x, portrait.y);
		};

		if(heroInfo.portraitSource.isValid()) //attacking hero
		{
			icons.push_back(makePortrait(AnimationPath::builtin("PortraitsLarge"), heroInfo.getIconIndex()));
			sideNames[static_cast<int>(i)] = heroInfo.name.toString(&GAME->translator());
		}
		else
		{
			auto stacks = owner.cb->getBattle(br.battleID)->battleGetAllStacks();
			vstd::erase_if(stacks, [i](const CStack * stack) //erase stack of other side and not coming from garrison
						   {
							   return stack->unitSide() != i || !stack->base;
						   });

			auto best = vstd::maxElementByFun(stacks, [](const CStack * stack)
											  {
												  return stack->unitType()->getAIValue();
											  });

			if(best != stacks.end()) //should be always but to be safe...
			{
				icons.push_back(makePortrait(AnimationPath::builtin("TWCRPORT"), (*best)->unitType()->getIconIndex()));
				sideNames[static_cast<int>(i)] = (*best)->unitType()->getNamePluralTranslated();
			}
		}
	}

	//printing attacker and defender's names
	addLabel(resultLabel(resultSide(layout["names"], 0), Point(89, 37), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE, sideNames[0]));
	addLabel(resultLabel(resultSide(layout["names"], 1), Point(381, 53), FONT_SMALL, ETextAlignment::BOTTOMRIGHT, Colors::WHITE, sideNames[1]));

	// 主将名下一行、头像角上的印（建在头像之后，压在头像上）
	const JsonNode & subtitles = layout["subtitles"];
	const JsonNode & sealLayout = layout["seals"];
	for(auto side : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		const int s = static_cast<int>(side);
		if(subtitles.isVector())
			addLabel(resultLabel(resultSide(subtitles, s), Point(), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, sideSubtitle(br, side)));
		if(!sealLayout.isStruct())
			continue;
		// 赢的一方盖“胜”；输的一方按结局：打输“败”、撤退“遁”、投降“和”（没有专门的图就用“败”）；平局两方都按输
		std::string key = "loser";
		if(br.winner == side)
			key = "winner";
		else if(br.result == EBattleResult::ESCAPE && sealLayout["escaped"].isString())
			key = "escaped";
		else if(br.result == EBattleResult::SURRENDER && sealLayout["surrendered"].isString())
			key = "surrendered";
		const Point at = WidgetLayout::point(resultSide(sealLayout["positions"], s), Point());
		seals.push_back(std::make_shared<CPicture>(WidgetLayout::image(sealLayout[key], ImagePath()), at));
	}

	addExperience(br, layout["experience"]);

	// 斗法回合数（第一回合开始时记 1，打完时就是打了几回合）
	if(layout["rounds"].isStruct())
	{
		MetaString rounds = MetaString::createFromTextID("cultivation.battleResult.rounds");
		rounds.replaceRawString(chineseNumber(battle->battleGetRound()));
		addLabel(resultLabel(layout["rounds"], Point(), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, rounds.toString(&GAME->translator())));
	}

	//printing casualties
	static constexpr int iconWidth = 32;
	static constexpr int maxIconGap = 10;
	static constexpr int maxCasualtiesWidth = 380; // width of casualties frame on background image
	const ImagePath casualtyFrame = WidgetLayout::image(layout["casualtyFrame"], ImagePath());
	const Point casualtyFrameOffset = WidgetLayout::point(layout["casualtyFrameOffset"], Point());
	const ImagePath casualtyOverlay = WidgetLayout::image(layout["casualtyOverlay"], ImagePath());
	const Point casualtyOverlayOffset = WidgetLayout::point(layout["casualtyOverlayOffset"], Point());
	const ColorRGBA countColor = WidgetLayout::color(layout["countColor"], Colors::WHITE);
	const ColorRGBA emptyColor = WidgetLayout::color(layout["emptyColor"], Colors::WHITE);

	for(auto step : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		std::vector<std::pair<CreatureID, si32>> shownCasualties;
		for(const auto & elem : br.casualties[step])
		{
			if (elem.first != CreatureID::ARROW_TOWERS) // do not show destroyed towers in battle results
				shownCasualties.push_back(elem);
		}

		// 布局 "casualties": [{x: 中心, y: 头像顶, w: 最宽, gap: 最大间距}, …]
		const JsonNode & row = resultSide(layout["casualties"], static_cast<int>(step));
		const int centerX = row["x"].isNull() ? 235 : row["x"].Integer();
		const int rowY = row["y"].isNull() ? 344 + static_cast<int>(step) * 97 : row["y"].Integer();
		const int rowWidth = row["w"].isNull() ? maxCasualtiesWidth : row["w"].Integer();
		const int rowGap = row["gap"].isNull() ? maxIconGap : row["gap"].Integer();

		if(shownCasualties.empty())
		{
			labels.push_back(std::make_shared<CLabel>(centerX, rowY + 16, FONT_SMALL, ETextAlignment::CENTER, emptyColor, LIBRARY->generaltexth->allTexts[523]));
		}
		else
		{
			int casualties = shownCasualties.size();
			// negative gap if icons can't fit into frame - overlap icons instead
			int iconGap = casualties > 1 ? std::min((rowWidth - casualties * iconWidth) / (casualties - 1), rowGap) : 0;
			int xPos = centerX - (casualties * iconWidth + (casualties - 1) * iconGap) / 2;
			int yPos = rowY;
			for(int i = 0; i < casualties; ++i)
			{
				const auto * creature = shownCasualties[i].first.toEntity(LIBRARY);
				if(!casualtyFrame.empty())
					casualtyFrames.push_back(std::make_shared<CPicture>(casualtyFrame, xPos + casualtyFrameOffset.x, yPos + casualtyFrameOffset.y));
				icons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), creature->getIconIndex(), 0, xPos, yPos));
				if(!casualtyOverlay.empty())
					casualtyOverlays.push_back(std::make_shared<CPicture>(casualtyOverlay, xPos + casualtyOverlayOffset.x, yPos + casualtyOverlayOffset.y));
				labels.push_back(std::make_shared<CLabel>(xPos + iconWidth / 2, yPos + 42, FONT_SMALL, ETextAlignment::CENTER, countColor, std::to_string(shownCasualties[i].second)));
				xPos += iconWidth + iconGap;
			}
		}
	}

	auto resources = getResources(br);

	const JsonNode & artwork = layout["artwork"];
	if(artwork.isStruct())
	{
		const bool won = br.winner == battle->battleGetMySide();
		// 本方输了时按结局挑题图：撤退 "escape"、投降 "surrender"，没给就用 "defeat"
		std::string key = won ? "victory" : "defeat";
		if(!won && br.result == EBattleResult::ESCAPE && artwork["escape"].isString())
			key = "escape";
		else if(!won && br.result == EBattleResult::SURRENDER && artwork["surrender"].isString())
			key = "surrender";
		resultArtwork = std::make_shared<CPicture>(WidgetLayout::image(artwork[key], ImagePath()), WidgetLayout::point(artwork, Point()));
	}
	else if(jadeTheme)
	{
		const bool won = br.winner == battle->battleGetMySide();
		resultArtwork = std::make_shared<CPicture>(ImagePath::builtin(won ? "cultivation/ui/y700-windows/victory" : "cultivation/ui/y700-windows/defeat"), 195, 75);
		labels.push_back(std::make_shared<CLabel>(235, 177, FONT_BIG, ETextAlignment::CENTER, ColorRGBA(243, 240, 231), LIBRARY->generaltexth->translate(won ? "cultivation.windows.victory" : "cultivation.windows.defeat")));
	}
	else if(layout["video"].isNull() || layout["video"].Bool())
		videoPlayer = std::make_shared<VideoWidget>(Point(107, 70), resources.prologueVideo, resources.loopedVideo, false);

	// 说明文字建在题图之后，题图里留了放说明的空当时字压在题图上面
	const JsonNode & descLayout = layout["description"];
	std::string resultText = resources.resultText.toString(&GAME->translator());
	// 原版说明在“辉煌的胜利！”和经验值之间空一行；模组题图里放说明的纸带窄，"compact" 时合并空行，免得两行字就要滑条
	if(descLayout["compact"].Bool())
	{
		while(boost::algorithm::contains(resultText, "\n\n"))
			boost::algorithm::replace_all(resultText, "\n\n", "\n");
		boost::algorithm::trim_if(resultText, boost::algorithm::is_any_of("\n"));
	}
	description = std::make_shared<CTextBox>(resultText, WidgetLayout::rect(descLayout, Rect(69, 203, 330, 68)), 0, FONT_SMALL, ETextAlignment::CENTER, WidgetLayout::color(descLayout["color"], Colors::WHITE));
	// 字太多放不下时出的滑条换皮（没有滑条时不起作用）
	WidgetLayout::applySliderSkin(description->slider, descLayout["slider"]);


	if(!resources.musicSet.empty())
		ENGINE->music().playMusicFromSet(resources.musicSet, false, true);
	else
		ENGINE->music().playMusic(resources.musicName, false, true);
}

BattleResultResources BattleResultWindow::getResources(const BattleResult & br)
{
	//printing result description
	bool weAreAttacker = owner.cb->getBattle(br.battleID)->battleGetMySide() == BattleSide::ATTACKER;
	bool weAreDefender = !weAreAttacker;
	bool weWon = (br.winner == BattleSide::ATTACKER && weAreAttacker) || (br.winner == BattleSide::DEFENDER && !weAreAttacker);
	bool isSiege = owner.cb->getBattle(br.battleID)->battleGetDefendedTown() != nullptr;

	BattleResultResources resources;

	if(weWon)
	{
		if(isSiege && weAreDefender)
		{
			resources.musicName = AudioPath::builtin("Music/Defend Castle");
			resources.prologueVideo = VideoPath::builtin("DEFENDALL.BIK");
			resources.loopedVideo = VideoPath::builtin("defendloop.bik");
		}
		else
		{
			// 胜利结算从 win-battle 集合（所有 MUSIC/Win Battle* 资源）中随机选一首
			resources.musicSet = "win-battle";
			resources.prologueVideo = VideoPath::builtin("WIN3.BIK");
			resources.loopedVideo = VideoPath::builtin("WIN3.BIK");
		}

		switch(br.result)
		{
			case EBattleResult::NORMAL:
				resources.resultText.appendTextID("core.genrltxt.304");
				break;
			case EBattleResult::ESCAPE:
				resources.resultText.appendTextID("core.genrltxt.303");
				break;
			case EBattleResult::SURRENDER:
				resources.resultText.appendTextID("core.genrltxt.302");
				break;
			default:
				throw std::runtime_error("Invalid battle result!");
		}

		const CGHeroInstance * ourHero = owner.cb->getBattle(br.battleID)->battleGetMyHero();
		// 布局里有修为一栏时，所得经验写在那一栏，说明里不再接这一句
		if(ourHero && !resultLayout()["experience"].isStruct())
		{
			resources.resultText.appendTextID("core.genrltxt.305");
			resources.resultText.replaceTextID(ourHero->getNameTextID());
			resources.resultText.replaceNumber(br.exp[weAreAttacker ? BattleSide::ATTACKER : BattleSide::DEFENDER]);
		}
	}
	else // we lose
	{
		switch(br.result)
		{
			case EBattleResult::NORMAL:
				resources.resultText.appendTextID("core.genrltxt.311");
				resources.musicName = AudioPath::builtin("Music/LoseCombat");
				resources.prologueVideo = VideoPath::builtin("LBSTART.BIK");
				resources.loopedVideo = VideoPath::builtin("LBLOOP.BIK");
				break;
			case EBattleResult::ESCAPE:
				resources.resultText.appendTextID("core.genrltxt.310");
				resources.musicName = AudioPath::builtin("Music/Retreat Battle");
				resources.prologueVideo = VideoPath::builtin("RTSTART.BIK");
				resources.loopedVideo = VideoPath::builtin("RTLOOP.BIK");
				break;
			case EBattleResult::SURRENDER:
				resources.resultText.appendTextID("core.genrltxt.309");
				resources.musicName = AudioPath::builtin("Music/Surrender Battle");
				resources.prologueVideo = VideoPath::builtin("SURRENDER.BIK");
				resources.loopedVideo = VideoPath::builtin("SURRENDER.BIK");
				break;
			default:
				throw std::runtime_error("Invalid battle result!");
		}

		if(isSiege && weAreDefender)
		{
			resources.musicName = AudioPath::builtin("Music/LoseCastle");
			resources.prologueVideo = VideoPath::builtin("LOSECSTL.BIK");
			resources.loopedVideo = VideoPath::builtin("LOSECSLP.BIK");
		}
	}

	return resources;
}

std::string BattleResultWindow::sideSubtitle(const BattleResult & br, BattleSide side) const
{
	auto battle = owner.cb->getBattle(br.battleID);
	// 流派和等级是公开信息（大地图上悬停也看得到）；battleGetFightingHero 对敌方修士按权限返回空，所以直接读战场里的修士
	if(const CGHeroInstance * hero = battle->getBattle()->getSideHero(side))
	{
		// 修仙规则开着时写流派名（体修、剑修……），否则写原版职业名
		std::string school = hero->getHeroClass()->getNameTranslated();
		const auto rules = CultivationRules::get(owner.cb->getSettings());
		if(rules->enabled)
		{
			if(const auto * s = rules->school(rules->schoolOfHeroClass(hero->getHeroClassID())))
				school = s->name;
		}
		MetaString text = MetaString::createFromTextID("cultivation.battleResult.heroLine");
		text.replaceRawString(school);
		text.replaceRawString(chineseNumber(static_cast<int>(hero->level)));
		return text.toString(&GAME->translator());
	}
	if(side == BattleSide::DEFENDER && battle->battleGetDefendedTown())
		return LIBRARY->generaltexth->translate("cultivation.battleResult.garrison");
	return LIBRARY->generaltexth->translate("cultivation.battleResult.wild");
}

void BattleResultWindow::addExperience(const BattleResult & br, const JsonNode & node)
{
	auto battle = owner.cb->getBattle(br.battleID);
	const BattleSide mySide = battle->battleGetMySide();
	const CGHeroInstance * hero = battle->battleGetMyHero();
	if(!node.isStruct() || !hero || br.winner != mySide)
		return;

	// 结算窗是收到结算包时当场建的，那时修为还没加上：加完后 = 现有 + 本场所得（服务端已按学识算过）
	const TExpType gained = br.exp[mySide];
	const TExpType total = hero->exp + gained;
	const ui32 level = LIBRARY->heroh->level(total);
	const TExpType from = LIBRARY->heroh->reqExp(level);
	const TExpType to = LIBRARY->heroh->reqExp(level + 1);
	const double progress = to > from ? std::clamp(static_cast<double>(total - from) / static_cast<double>(to - from), 0.0, 1.0) : 1.0;

	MetaString label = MetaString::createFromTextID("cultivation.battleResult.experience");
	label.replaceNumber(gained);
	if(auto l = resultLabel(node["label"], Point(), FONT_SMALL, ETextAlignment::CENTERRIGHT, Colors::WHITE, label.toString(&GAME->translator())))
		labels.push_back(l);
	MetaString value = MetaString::createFromTextID("cultivation.battleResult.experienceValue");
	value.replaceNumber(total);
	value.replaceNumber(to);
	if(auto l = resultLabel(node["value"], Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE, value.toString(&GAME->translator())))
		labels.push_back(l);

	const JsonNode & bar = node["bar"];
	if(!bar.isStruct())
		return;
	const Point at = WidgetLayout::point(bar, Point());
	if(bar["track"].isString())
		experienceTrack = std::make_shared<CPicture>(WidgetLayout::image(bar["track"], ImagePath()), at);
	if(bar["fill"].isString())
	{
		experienceFill = std::make_shared<CPicture>(WidgetLayout::image(bar["fill"], ImagePath()), at + WidgetLayout::point(bar["fillOffset"], Point()));
		// 填充图按本级进度裁宽（引擎按逻辑像素裁）
		experienceFill->srcRect = Rect(0, 0, static_cast<int>(experienceFill->pos.w * progress), experienceFill->pos.h);
	}
}

void BattleResultWindow::activate()
{
	owner.showingDialog->setBusy();
	CIntObject::activate();
}

void BattleResultWindow::buttonPressed(int button)
{
	if(resultCallback)
		resultCallback(button);

	CPlayerInterface & intTmp = owner; //copy reference because "this" will be destructed soon

	close();

	if(ENGINE->windows().topWindow<BattleWindow>())
		ENGINE->windows().popWindows(1); //pop battle interface if present

	//Result window and battle interface are gone. We requested all dialogs to be closed before opening the battle,
	//so we can be sure that there is no dialogs left on GUI stack.
	intTmp.showingDialog->setFree();
}

void BattleResultWindow::bExitf()
{
	buttonPressed(0);
}

void BattleResultWindow::bRepeatf()
{
	buttonPressed(1);
}
