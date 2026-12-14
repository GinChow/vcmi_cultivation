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
#include "../adventureMap/InkHud.h"
#include "../windows/cultivation/CultivationWindows.h"
#include "BattleInterface.h"
#include "render/IImage.h"
#include "../render/IRenderHandler.h"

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
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/artifact/CArtifactInstance.h"
#include "../../lib/entities/artifact/EArtifactClass.h"
#include "../../lib/texts/TextOperations.h"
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

static std::string chineseNumber(int value)
{
	return WidgetLayout::chineseNumber(value);
}

/// 按布局建标签：节点 "hidden": true 时不建（返回空）
static std::shared_ptr<CLabel> resultLabel(const JsonNode & node, const Point & position, EFonts font, ETextAlignment alignment, const ColorRGBA & color, const std::string & text)
{
	if(node["hidden"].Bool())
		return nullptr;
	return WidgetLayout::label(node, position, font, alignment, WidgetLayout::remapColor(resultLayout()["colors"], color), text);
}

/// 本方结局：赢了 "victory"，输了按结局 "defeat" / "escape" / "surrender"
static std::string resultKeyOf(const BattleResult & br, BattleSide mySide)
{
	if(br.winner == mySide)
		return "victory";
	if(br.result == EBattleResult::ESCAPE)
		return "escape";
	if(br.result == EBattleResult::SURRENDER)
		return "surrender";
	return "defeat";
}

/// 按布局建标签，节点里的 x / y 是相对 base 的偏移（格子里的字用）；节点为空或 "hidden" 时不建
static std::shared_ptr<CLabel> offsetLabel(const JsonNode & node, const Point & base, EFonts font, ETextAlignment alignment, const ColorRGBA & color, const std::string & text)
{
	if(!node.isStruct())
		return nullptr;
	JsonNode placed = node;
	const Point at = base + WidgetLayout::point(node, Point());
	placed["x"].Integer() = at.x;
	placed["y"].Integer() = at.y;
	return resultLabel(placed, at, font, alignment, color, text);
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
	auto battleInfo = owner.cb->getBattle(br.battleID);
	BattleSide mySide = battleInfo->battleGetMySide();
	if(mySide != BattleSide::ATTACKER && mySide != BattleSide::DEFENDER)
		mySide = BattleSide::ATTACKER;
	const BattleSide enemySide = mySide == BattleSide::ATTACKER ? BattleSide::DEFENDER : BattleSide::ATTACKER;
	const std::string resultKey = resultKeyOf(br, mySide);
	// "perspective": 两方的数组按 [本方, 敌方] 排（原版按 [进攻方, 防守方]）
	const bool perspective = layout["perspective"].Bool();
	const auto slotOf = [perspective, mySide](BattleSide side)
	{
		return perspective ? (side == mySide ? 0 : 1) : static_cast<int>(side);
	};
	// 主将头像节点 "heroOnly"：这一方没有修士（野怪、无人驻守）时头像、名字、名下一行、印都不建
	const auto skipSide = [&](BattleSide side)
	{
		return resultSide(layout["portraits"], slotOf(side))["heroOnly"].Bool() && !battleInfo->getBattle()->getSideHero(side);
	};
	auto addLabel = [this](const std::shared_ptr<CLabel> & label)
	{
		if(label)
			labels.push_back(label);
	};

	background = std::make_shared<CPicture>(WidgetLayout::image(layout["background"], ImagePath::builtin("CPRESULT")));
	if(layout["background"].isNull())
		background->setPlayerColor(owner.playerID);
	pos = center(background->pos);
	addFigure(br, resultKey);

	const bool buttonBorder = layout["buttonBorder"].isNull() || layout["buttonBorder"].Bool();
	const std::optional<ColorRGBA> borderColor = buttonBorder ? std::optional<ColorRGBA>(jadeTheme ? ColorRGBA(154, 176, 161) : Colors::METALLIC_GOLD) : std::nullopt;

	exit = std::make_shared<CButton>(Point(384, 505), AnimationPath::builtin("iok6432.def"), std::make_pair("", ""), [this](){ bExitf();}, EShortcut::GLOBAL_ACCEPT);
	exit->setBorderColor(borderColor);
	WidgetLayout::applyButton(exit, layout["exit"]);
	// "exitText": 键上写字，赢了 "victory"、其余 "other"（翻译键）
	const JsonNode & exitText = layout["exitText"];
	if(exitText.isStruct())
	{
		const JsonNode & id = exitText[resultKey == "victory" ? "victory" : "other"];
		exit->setTextOverlay(LIBRARY->generaltexth->translate(id.String()), WidgetLayout::font(exitText["font"], FONT_MEDIUM), WidgetLayout::color(exitText["color"], Colors::WHITE));
	}
	// "log": 回看整份战报（斗法窗口还在底下，开它的战报大窗口）
	const JsonNode & logNode = layout["log"];
	if(logNode.isStruct())
	{
		logButton = std::make_shared<CButton>(Point(), AnimationPath::builtin("iok6432.def"), std::make_pair("", ""), []()
		{
			if(GAME->interface()->battleInt && GAME->interface()->battleInt->windowObject)
				GAME->interface()->battleInt->windowObject->showBattleLogWindow();
		});
		logButton->setBorderColor(std::nullopt);
		WidgetLayout::applyButton(logButton, logNode);
		if(logNode["text"].isString())
			logButton->setTextOverlay(LIBRARY->generaltexth->translate(logNode["text"].String()), WidgetLayout::font(logNode["font"], FONT_SMALL), WidgetLayout::color(logNode["color"], Colors::WHITE));
	}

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
		if(layout["repeat"]["text"].isString())
			repeat->setTextOverlay(LIBRARY->generaltexth->translate(layout["repeat"]["text"].String()), WidgetLayout::font(layout["repeat"]["font"], FONT_SMALL), WidgetLayout::color(layout["repeat"]["color"], Colors::WHITE));
		addLabel(resultLabel(layout["applyLabel"], Point(232, 520), FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, LIBRARY->generaltexth->translate("vcmi.battleResultsWindow.applyResultsLabel")));
	}
	else if(layout["exitSolo"].isStruct())
		WidgetLayout::applyButton(exit, layout["exitSolo"]);

	// 两边“胜利/失败”：布局给了 winColor/loseColor 时按胜负着色
	for(auto side : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		const bool sideWon = br.winner == side;
		const int s = slotOf(side);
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
	// 没有修士的一方（野怪、无人驻守的城）由最强那队代称
	auto strongestStack = [this, &br](BattleSide side) -> const CStack *
	{
		auto stacks = owner.cb->getBattle(br.battleID)->battleGetAllStacks();
		vstd::erase_if(stacks, [side](const CStack * stack){ return stack->unitSide() != side || !stack->base; });
		auto best = vstd::maxElementByFun(stacks, [](const CStack * stack){ return stack->unitType()->getAIValue(); });
		return best != stacks.end() ? *best : nullptr;
	};

	for(auto i : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		auto heroInfo = owner.cb->getBattle(br.battleID)->battleGetHeroInfo(i);
		const std::array xs = {21, 392};
		const JsonNode & portraitNode = resultSide(layout["portraits"], slotOf(i));
		const Point portrait = WidgetLayout::point(portraitNode, Point(xs[static_cast<int>(i)], 38));
		if(portraitNode["hidden"].Bool() || skipSide(i))
		{
			if(heroInfo.portraitSource.isValid())
				sideNames[static_cast<int>(i)] = heroInfo.name.toString(&GAME->translator());
			else if(const CStack * best = strongestStack(i))
				sideNames[static_cast<int>(i)] = best->unitType()->getNamePluralTranslated();
			continue;
		}
		// "round": 圆头像（目录 faceDir 下的圆图，没有就把大头像裁圆），w × h 框，"under" / "ring" 垫底、套环
		if(portraitNode["round"].Bool() && heroInfo.portraitSource.isValid())
		{
			const auto * hero = battleInfo->getBattle()->getSideHero(i);
			if(auto under = InkHud::Sprite::read(portraitNode["under"]).create())
				inkParts.push_back(under);
			auto face = hero ? InkHud::loadRoundFace(portraitNode["faceDir"].String(), hero) : nullptr;
			const bool roundImage = face != nullptr;
			if(!face)
				face = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), heroInfo.getIconIndex(), 0, EImageBlitMode::COLORKEY);
			inkParts.push_back(std::make_shared<CCoverImage>(face, Rect(portrait, Point(portraitNode["w"].Integer(), portraitNode["h"].Integer())), !roundImage));
			if(auto ring = InkHud::Sprite::read(portraitNode["ring"]).create())
				inkParts.push_back(ring);
			sideNames[static_cast<int>(i)] = heroInfo.name.toString(&GAME->translator());
			continue;
		}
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
		else if(const CStack * best = strongestStack(i))
		{
			icons.push_back(makePortrait(AnimationPath::builtin("TWCRPORT"), best->unitType()->getIconIndex()));
			sideNames[static_cast<int>(i)] = best->unitType()->getNamePluralTranslated();
		}
	}

	//printing attacker and defender's names
	for(auto side : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		if(skipSide(side))
			continue;
		const bool attacker = side == BattleSide::ATTACKER;
		addLabel(resultLabel(resultSide(layout["names"], slotOf(side)), attacker ? Point(89, 37) : Point(381, 53), FONT_SMALL,
			attacker ? ETextAlignment::TOPLEFT : ETextAlignment::BOTTOMRIGHT, Colors::WHITE, sideNames[static_cast<int>(side)]));
	}

	// "summary": 题字旁一行“对手 某某（流派 · 几级）　历时 N 轮”（翻译 cultivation.battleResult.summary，可带 {#色|字}）
	if(layout["summary"].isStruct())
	{
		MetaString summary = MetaString::createFromTextID("cultivation.battleResult.summary");
		summary.replaceRawString(sideNames[static_cast<int>(enemySide)]);
		summary.replaceRawString(sideSubtitle(br, enemySide));
		summary.replaceRawString(std::to_string(battleInfo->battleGetRound()));
		addLabel(resultLabel(layout["summary"], Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE, summary.toString(&GAME->translator())));
	}

	// 主将名下一行、头像角上的印（建在头像之后，压在头像上）
	const JsonNode & subtitles = layout["subtitles"];
	const JsonNode & sealLayout = layout["seals"];
	for(auto side : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		const int s = slotOf(side);
		if(skipSide(side))
			continue;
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
		if(resultSide(sealLayout["positions"], s)["hidden"].Bool())
			continue;
		const Point at = WidgetLayout::point(resultSide(sealLayout["positions"], s), Point());
		seals.push_back(std::make_shared<CPicture>(WidgetLayout::image(sealLayout[key], ImagePath()), at));
	}

	addExperience(br, layout["experience"]);
	addLevelUp(br);
	addLoot(br, resultKey);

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
		const JsonNode & row = resultSide(layout["casualties"], slotOf(step));
		const int centerX = row["x"].isNull() ? 235 : row["x"].Integer();
		const int rowY = row["y"].isNull() ? 344 + static_cast<int>(step) * 97 : row["y"].Integer();
		const int rowWidth = row["w"].isNull() ? maxCasualtiesWidth : row["w"].Integer();
		const int rowGap = row["gap"].isNull() ? maxIconGap : row["gap"].Integer();

		// "cell": 水墨大头像格，从 x 起左对齐、间距 pitch（放不下时收窄）；格里画框、兵种大头像、罩，
		// 右下角写折损数（count.prefix 如“−”），格下写兵名、“余 N” / “全灭”（本方遁走时“余 N 散去”）
		const JsonNode & cell = row["cell"];
		if(cell.isStruct())
		{
			if(shownCasualties.empty())
			{
				addLabel(resultLabel(row["empty"], Point(centerX, rowY), FONT_SMALL, ETextAlignment::TOPLEFT, emptyColor, LIBRARY->generaltexth->translate("cultivation.battleResult.noLoss")));
				continue;
			}
			const int n = static_cast<int>(shownCasualties.size());
			const int cellW = cell["w"].Integer();
			int pitch = row["pitch"].Integer();
			if(n > 1 && (n - 1) * pitch + cellW > rowWidth)
				pitch = (rowWidth - cellW) / (n - 1);
			const Rect iconRect = WidgetLayout::rect(cell["icon"], Rect(0, 0, cellW, cell["h"].Integer()));
			const JsonNode & countNode = cell["count"];
			for(int k = 0; k < n; ++k)
			{
				const Point at(centerX + k * pitch, rowY);
				const auto * creature = shownCasualties[k].first.toEntity(LIBRARY);
				if(cell["frame"].isString())
					inkParts.push_back(std::make_shared<CPicture>(WidgetLayout::image(cell["frame"], ImagePath()), at));
				icons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), Rect(at + iconRect.topLeft(), iconRect.dimensions())));
				if(cell["overlay"].isString())
					inkParts.push_back(std::make_shared<CPicture>(WidgetLayout::image(cell["overlay"], ImagePath()), at));
				addLabel(offsetLabel(countNode, at, FONT_MEDIUM, ETextAlignment::BOTTOMRIGHT, countColor, countNode["prefix"].String() + std::to_string(shownCasualties[k].second)));

				int alive = 0;
				for(const auto * stack : battleInfo->battleGetAllStacks(true))
					if(stack->unitSide() == step && stack->creatureId() == shownCasualties[k].first && stack->alive())
						alive += stack->getCount();
				std::string remain;
				if(alive == 0)
					remain = LIBRARY->generaltexth->translate("cultivation.battleResult.wiped");
				else
				{
					const bool dispersed = step == mySide && resultKey == "escape";
					MetaString text = MetaString::createFromTextID(dispersed ? "cultivation.battleResult.dispersed" : "cultivation.battleResult.remain");
					text.replaceNumber(alive);
					remain = text.toString(&GAME->translator());
				}
				const int middle = at.x + cellW / 2;
				addLabel(offsetLabel(cell["name"], Point(middle, rowY), FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, creature->getNamePluralTranslated()));
				addLabel(offsetLabel(cell["remain"], Point(middle, rowY), FONT_TINY, ETextAlignment::CENTER, Colors::WHITE, remain));
			}
			continue;
		}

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
	description = std::make_shared<CTextBox>(resultText, WidgetLayout::rect(descLayout, Rect(69, 203, 330, 68)), 0, WidgetLayout::font(descLayout["font"], FONT_SMALL),
		WidgetLayout::alignment(descLayout["alignment"], ETextAlignment::CENTER), WidgetLayout::color(descLayout["color"], Colors::WHITE));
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
		// 按修为成长的修士写境界（“体修 · 筑基”，英雄技能体系 P5），否则写等级
		const bool cultivates = CultivationUI::heroCultivates(hero);
		MetaString text = MetaString::createFromTextID(cultivates ? "cultivation.battleResult.heroRealmLine" : "cultivation.battleResult.heroLine");
		text.replaceRawString(school);
		text.replaceRawString(cultivates ? CultivationUI::heroLevelText(hero) : chineseNumber(static_cast<int>(hero->level)));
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

	if(CultivationUI::heroCultivates(hero))
	{
		addCultivation(br, node);
		return;
	}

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

/// 英雄技能体系 P5（2026-12-15）：按修为成长的修士，所得一栏写本场涨的修为点（0–100），条按加完后的修为裁，
/// 布局 "experience"."bar" 有 "gainFill" 时本场涨的那一段用它（更亮）；境界与“63 → 100 圆满”写在 "levelUp"."text"（addLevelUp）
void BattleResultWindow::addCultivation(const BattleResult & br, const JsonNode & node)
{
	auto battle = owner.cb->getBattle(br.battleID);
	const CGHeroInstance * hero = battle->battleGetMyHero();
	const auto gain = CultivationUI::cultivationGain(hero, br.exp[battle->battleGetMySide()]);

	MetaString label = MetaString::createFromTextID("cultivation.battleResult.experience");
	label.replaceNumber(gain.after - gain.before);
	if(auto l = resultLabel(node["label"], Point(), FONT_SMALL, ETextAlignment::CENTERRIGHT, Colors::WHITE, label.toString(&GAME->translator())))
		labels.push_back(l);
	MetaString value = MetaString::createFromTextID("cultivation.battleResult.experienceValue");
	value.replaceNumber(gain.after);
	value.replaceNumber(100);
	if(auto l = resultLabel(node["value"], Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE, value.toString(&GAME->translator())))
		labels.push_back(l);

	// 低境妖兽的经验作废（S3）时写一句原因："reason"{x,y,font,alignment,color}。全部作废与部分作废分两句（P5 第二轮，2026-12-15）
	if(node["reason"].isStruct() && br.winner == battle->battleGetMySide())
	{
		// 对方部队直接从战斗信息取（battleGetArmyObject 对敌方有访问检查，客户端拿不到）
		const BattleSide loserSide = CBattleInfoEssentials::otherSide(br.winner);
		const auto wild = CultivationUI::wildExperience(hero, battle->getBattle()->getSideArmy(loserSide), br.casualties[loserSide]);
		if(wild.voided > 0)
		{
			const std::string reason = LIBRARY->generaltexth->translate(wild.counted > 0 ? "cultivation.battleResult.voidedPart" : "cultivation.battleResult.voidedAll");
			if(auto l = resultLabel(node["reason"], Point(), FONT_TINY, ETextAlignment::CENTERLEFT, Colors::WHITE, reason))
				labels.push_back(l);
		}
	}

	const JsonNode & bar = node["bar"];
	if(!bar.isStruct())
		return;
	const Point at = WidgetLayout::point(bar, Point());
	if(bar["track"].isString())
		experienceTrack = std::make_shared<CPicture>(WidgetLayout::image(bar["track"], ImagePath()), at);
	const Point fillAt = at + WidgetLayout::point(bar["fillOffset"], Point());
	const bool split = bar["gainFill"].isString() && gain.after > gain.before;
	if(bar["fill"].isString())
	{
		experienceFill = std::make_shared<CPicture>(WidgetLayout::image(bar["fill"], ImagePath()), fillAt);
		const int before = experienceFill->pos.w * (split ? gain.before : gain.after) / 100;
		experienceFill->srcRect = Rect(0, 0, before, experienceFill->pos.h);
	}
	if(split)
	{
		auto image = ENGINE->renderHandler().loadImage(WidgetLayout::image(bar["gainFill"], ImagePath()), EImageBlitMode::COLORKEY);
		const Point size = image->dimensions();
		const int x0 = size.x * gain.before / 100;
		const int x1 = std::max(x0 + 1, size.x * gain.after / 100);
		inkParts.push_back(std::make_shared<CPicture>(image, Rect(x0, 0, x1 - x0, size.y), fillAt.x + x0, fillAt.y));
	}
}

void BattleResultWindow::addFigure(const BattleResult & br, const std::string & resultKey)
{
	const JsonNode & layout = resultLayout();
	const JsonNode & figLayout = resultKey == "victory" || layout["figureLost"].isNull() ? layout["figure"] : layout["figureLost"];
	const CGHeroInstance * hero = owner.cb->getBattle(br.battleID)->battleGetMyHero();
	if(!figLayout.isStruct() || !hero)
		return;

	// 立绘按职业挑（同修士窗口：职业键可带或不带模组前缀，没有对应的用 "default"）；输了可另给一套灰暗的 "figureLost"
	const std::string classKey = hero->getHeroClass()->getJsonKey();
	const std::string shortKey = classKey.substr(classKey.find(':') + 1);
	const JsonNode & classes = figLayout["classes"];
	const JsonNode & chosen = !classes[classKey].isNull() ? classes[classKey] : (!classes[shortKey].isNull() ? classes[shortKey] : figLayout["default"]);
	if(!chosen.isNull())
		inkParts.push_back(std::make_shared<CPicture>(WidgetLayout::image(chosen, ImagePath()), WidgetLayout::point(figLayout, Point())));

	// 竖排名字：一字一行，行距 step
	const JsonNode & nameNode = layout["figureName"];
	int nameEnd = 0;
	if(nameNode.isStruct())
	{
		// "under": 名字底下的淡光（深色字压在立绘上也看得清）
		if(auto under = InkHud::Sprite::read(nameNode["under"]).create())
			inkParts.push_back(under);
		const std::string name = LIBRARY->generaltexth->translate(hero->getNameTextID());
		Point at = WidgetLayout::point(nameNode, Point());
		const int step = nameNode["step"].Integer();
		for(size_t i = 0; i < name.size();)
		{
			const size_t length = std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(name[i]));
			labels.push_back(std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(nameNode["font"], FONT_BIG), ETextAlignment::CENTER,
				WidgetLayout::color(nameNode["color"], Colors::WHITE), name.substr(i, length)));
			at.y += step;
			i += length;
		}
		nameEnd = at.y - step / 2;
	}

	// 名下的印：赢了写加完修为后的等级（“八级”），输了按结局用印图（败 / 遁 / 和 写在图里）
	const auto battle = owner.cb->getBattle(br.battleID);
	const TExpType total = hero->exp + (resultKey == "victory" ? br.exp[battle->battleGetMySide()] : 0);
	const bool cultivates = CultivationUI::heroCultivates(hero);
	// 按修为成长的修士不靠经验升级（突破要闭关），印上写境界
	const ui32 levelAfter = cultivates ? hero->level : std::max<ui32>(hero->level, LIBRARY->heroh->level(total));
	const JsonNode & seal = layout["figureSeal"];
	if(seal.isStruct() && seal["images"][resultKey].isString())
	{
		// "followName": y 是接在名字末字之后的距离（名字长短不一），否则是绝对位置
		Point at = WidgetLayout::point(seal, Point());
		if(seal["followName"].Bool())
			at.y += nameEnd;
		auto picture = std::make_shared<CPicture>(WidgetLayout::image(seal["images"][resultKey], ImagePath()), at);
		inkParts.push_back(picture);
		if(resultKey == "victory" && seal["label"].isStruct())
		{
			MetaString text = MetaString::createFromTextID(cultivates ? "cultivation.battleResult.realmSeal" : "cultivation.battleResult.levelSeal");
			text.replaceRawString(cultivates ? CultivationUI::heroLevelText(hero) : WidgetLayout::chineseNumber(static_cast<int>(levelAfter)));
			if(auto l = offsetLabel(seal["label"], at, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, text.toString(&GAME->translator())))
				labels.push_back(l);
		}
	}

	// 底下一句提示（墨刷小牌）：赢了且晋升时“可领悟一门功法”，输了按结局（客栈招回）
	const JsonNode & note = layout["figureNote"];
	const bool levelled = levelAfter > hero->level;
	// 修士本场修为满了（之前未满）：“修为圆满 · 回宗闭关”
	const bool filled = cultivates && resultKey == "victory" && [&]()
	{
		const auto gain = CultivationUI::cultivationGain(hero, br.exp[battle->battleGetMySide()]);
		return gain.full && gain.after > gain.before;
	}();
	const std::string noteKey = resultKey == "victory" ? (levelled ? "levelUp" : (filled ? "full" : "")) : resultKey;
	if(note.isStruct() && !noteKey.empty() && note["texts"][noteKey].isString())
	{
		const Point at = WidgetLayout::point(note, Point());
		auto plaque = std::make_shared<CPicture>(WidgetLayout::image(note["image"], ImagePath()), at);
		inkParts.push_back(plaque);
		labels.push_back(std::make_shared<CLabel>(at.x + plaque->pos.w / 2, at.y + plaque->pos.h / 2, WidgetLayout::font(note["font"], FONT_SMALL), ETextAlignment::CENTER,
			WidgetLayout::color(note["color"], Colors::WHITE), LIBRARY->generaltexth->translate(note["texts"][noteKey].String())));
	}
}

void BattleResultWindow::addLevelUp(const BattleResult & br)
{
	const JsonNode & node = resultLayout()["levelUp"];
	auto battle = owner.cb->getBattle(br.battleID);
	const CGHeroInstance * hero = battle->battleGetMyHero();
	if(!node.isStruct() || !hero || br.winner != battle->battleGetMySide())
		return;
	// 修士：“金丹　63 → 100　圆满”，不盖晋升印（英雄技能体系 P5）
	if(CultivationUI::heroCultivates(hero))
	{
		const auto gain = CultivationUI::cultivationGain(hero, br.exp[battle->battleGetMySide()]);
		MetaString text = MetaString::createFromTextID(gain.full ? "cultivation.battleResult.progressFull" : "cultivation.battleResult.progressChange");
		text.replaceRawString(CultivationUI::heroLevelText(hero));
		text.replaceNumber(gain.before);
		text.replaceNumber(gain.after);
		if(auto l = resultLabel(node["text"], Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE, text.toString(&GAME->translator())))
			labels.push_back(l);
		return;
	}
	const ui32 levelAfter = LIBRARY->heroh->level(hero->exp + br.exp[battle->battleGetMySide()]);
	if(levelAfter <= hero->level)
		return;
	if(auto stamp = InkHud::Sprite::read(node["stamp"]).create())
		inkParts.push_back(stamp);
	MetaString text = MetaString::createFromTextID("cultivation.battleResult.levelChange");
	text.replaceRawString(WidgetLayout::chineseNumber(static_cast<int>(hero->level)));
	text.replaceRawString(WidgetLayout::chineseNumber(static_cast<int>(levelAfter)));
	if(auto l = resultLabel(node["text"], Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE, text.toString(&GAME->translator())))
		labels.push_back(l);
}

void BattleResultWindow::addLoot(const BattleResult & br, const std::string & resultKey)
{
	const JsonNode & node = resultLayout()["loot"];
	if(!node.isStruct())
		return;
	auto battle = owner.cb->getBattle(br.battleID);
	const BattleSide mySide = battle->battleGetMySide();
	const BattleSide enemySide = mySide == BattleSide::ATTACKER ? BattleSide::DEFENDER : BattleSide::ATTACKER;
	// 赢了且敌方修士是打败（不是遁走、议和）的：缴获他的法宝；输了：本方修士的法宝（败了失去，遁走、议和保住）
	const CGHeroInstance * hero = nullptr;
	if(resultKey == "victory")
		hero = br.result == EBattleResult::NORMAL ? battle->getBattle()->getSideHero(enemySide) : nullptr;
	else
		hero = battle->getBattle()->getSideHero(mySide);
	const JsonNode & keyNode = node[resultKey];
	if(!hero || !keyNode.isStruct())
		return;

	std::vector<const CArtifactInstance *> arts;
	for(const auto & [position, slot] : hero->artifactsWorn)
	{
		if(slot.locked || position == ArtifactPosition::SPELLBOOK || (position >= ArtifactPosition::MACH1 && position <= ArtifactPosition::MACH4))
			continue;
		if(const auto * art = slot.getArt())
			arts.push_back(art);
	}
	for(const auto & slot : hero->artifactsInBackpack)
		if(const auto * art = slot.getArt())
			arts.push_back(art);
	if(arts.empty())
		return;

	// 标题一行（翻译键，可带 %s 对手名、%d 件数）：如“尽归陆长庚　共 14 件”
	if(keyNode["title"].isString())
	{
		MetaString title = MetaString::createFromTextID(keyNode["title"].String());
		const auto * enemyHero = battle->getBattle()->getSideHero(enemySide);
		title.replaceRawString(enemyHero ? LIBRARY->generaltexth->translate(enemyHero->getNameTextID()) : "");
		title.replaceNumber(static_cast<int64_t>(arts.size()));
		const JsonNode & titleNode = keyNode["titleLabel"].isStruct() ? keyNode["titleLabel"] : node["title"];
		if(auto l = resultLabel(titleNode, Point(), FONT_SMALL, ETextAlignment::CENTERLEFT, Colors::WHITE, title.toString(&GAME->translator())))
			labels.push_back(l);
	}

	const Point origin = WidgetLayout::point(keyNode, WidgetLayout::point(node, Point()));
	const int pitch = node["pitch"].Integer();
	const JsonNode & maxNode = keyNode["max"].isNull() ? node["max"] : keyNode["max"];
	const int count = std::min<int>(arts.size(), maxNode.isNull() ? 6 : maxNode.Integer());
	const Rect iconRect = WidgetLayout::rect(node["icon"], Rect(0, 0, 44, 44));
	const JsonNode & frames = node["frames"];
	for(int k = 0; k < count; ++k)
	{
		const auto * type = arts[k]->getType();
		const Point at = origin + Point(k * pitch, 0);
		std::string grade = "treasure";
		if(type->aClass == EArtifactClass::ART_MINOR)
			grade = "minor";
		else if(type->aClass == EArtifactClass::ART_MAJOR)
			grade = "major";
		else if(type->aClass == EArtifactClass::ART_RELIC || type->aClass == EArtifactClass::ART_SPECIAL)
			grade = "relic";
		if(frames[grade].isString())
			inkParts.push_back(std::make_shared<CPicture>(WidgetLayout::image(frames[grade], ImagePath()), at));
		icons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("ARTIFACT"), type->getIconIndex(), Rect(at + iconRect.topLeft(), iconRect.dimensions())));
		if(keyNode["overlay"].isString())
			inkParts.push_back(std::make_shared<CPicture>(WidgetLayout::image(keyNode["overlay"], ImagePath()), at));
		const JsonNode & nameNode = node["name"];
		const ColorRGBA nameColor = WidgetLayout::color(node["nameColors"][grade], WidgetLayout::color(nameNode["color"], Colors::WHITE));
		if(auto l = offsetLabel(nameNode, at + Point(node["cellW"].Integer() / 2, 0), FONT_TINY, ETextAlignment::CENTER, nameColor, type->getNameTranslated()))
			labels.push_back(l);
		// 每件角上的小印（失 / 保），印图和字都按结局给
		if(keyNode["mark"].isString())
		{
			const JsonNode & mark = node["mark"];
			inkParts.push_back(std::make_shared<CPicture>(WidgetLayout::image(keyNode["mark"], ImagePath()), at + WidgetLayout::point(mark, Point())));
		}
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
