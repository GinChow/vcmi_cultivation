/*
 * BattleCurtain.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleCurtain.h"

#include "../GameEngine.h"
#include "../adventureMap/AdventureMapInterface.h"
#include "../gui/WindowHandler.h"
#include "../render/Colors.h"
#include "../render/IRenderHandler.h"
#include "../widgets/WidgetLayout.h"
#include "render/Canvas.h"
#include "render/IImage.h"
#include "render/IScreenHandler.h"
#include "../render/ScreenCurtain.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/CRandomGenerator.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/UnlockGuard.h"
#include "../../lib/battle/BattleInfo.h"
#include "../../lib/entities/faction/CFaction.h"
#include "../../lib/entities/faction/CTownHandler.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
enum class Phase : uint8_t
{
	NONE,
	COVERING, ///< 墨正晕开
	COVERED,  ///< 盖满了，等战斗界面
	SETTLING, ///< 界面建好了，等头几帧画顺
	OPENING   ///< 墨正化开
};

using Clock = std::chrono::steady_clock;

constexpr float coverSeconds = 0.36f;
constexpr float openSeconds = 0.65f;
constexpr float longestStep = 1.0f / 30.0f;
/// 化到这个程度，战场中间和两边的单位都看得见了
constexpr float mostlyOpen = 0.62f;
/// 头几帧要上传贴图，连着这么多帧画得顺才化开；一直不顺也不多等。
/// 顺不顺和晕墨那段的平均比（机器慢、限帧低时本来就画得慢）
constexpr int smoothFramesNeeded = 2;
constexpr float smoothFrame = 0.024f;
constexpr float smoothRatio = 1.4f;
constexpr float longestSettle = 0.30f;
/// 题字：墨晕到这个程度开始写，多久写完；写完后至少留这么久才化开；化开的前一段里洇散
constexpr float titleStart = 0.45f;
constexpr float titleSeconds = 0.32f;
constexpr float titleHold = 0.38f;
constexpr float titleGone = 0.55f;
/// 界面迟迟建不好（出错了）也不能一直黑着
constexpr float longestCovered = 12.0f;

std::atomic<Phase> phase = Phase::NONE;
std::atomic<float> opened = 0.0f;

// 以下只在拿着界面锁时读写
ScreenCurtain curtain;
Clock::time_point lastUpdate;
float progress = 0.0f;
float inPhase = 0.0f;
int smoothFrames = 0;
int coverFrames = 0;
float titleAge = 0.0f;  ///< 开始写以后画了多久（每帧封顶）
float titleSeen = 0.0f; ///< 写完以后实际过了多久

/// 这一场题什么字
struct Title
{
	const JsonNode * word = nullptr; ///< 配置里的那一条，空就不题字
	std::string subject;
	std::string verb;
	std::string object;
	std::string seal;
};
Title title;
std::unique_ptr<Canvas> titleCanvas; ///< 只在主线程建和放
float coverTime = 0.0f;

void enter(Phase next)
{
	static const std::array names = {"done", "covering", "covered", "settling", "opening"};
	logGlobal->debug("Battle curtain: %s", names.at(static_cast<size_t>(next)));
	phase = next;
	progress = 0.0f;
	inPhase = 0.0f;
	smoothFrames = 0;
}

const JsonNode & config()
{
	static const bool exists = CResourceHandler::get()->existsResource(JsonPath::builtin("config/widgets/battleCurtain.json"));
	static const JsonNode none;
	return exists ? WidgetLayout::cached("config/widgets/battleCurtain.json") : none;
}

/// 没有修士带队的一方叫什么：最强的那种兵
const CCreature * strongest(const CArmedInstance * army)
{
	const CCreature * result = nullptr;
	if(army)
		for(const auto & slot : army->Slots())
			if(const auto * type = slot.second->getCreature(); type && (!result || type->getAIValue() > result->getAIValue()))
				result = type;
	return result;
}

Title describe(const BattleInfo & battle, BattleSide mine)
{
	const JsonNode & words = config()["words"];
	const BattleSide theirs = mine == BattleSide::LEFT_SIDE ? BattleSide::RIGHT_SIDE : BattleSide::LEFT_SIDE;
	const CGHeroInstance * hero = battle.getSideHero(mine);
	const CGHeroInstance * enemy = battle.getSideHero(theirs);
	const CCreature * enemyUnit = strongest(battle.getSideArmy(theirs));
	const CGTownInstance * town = battle.getDefendedTown();
	const bool siege = town && town->fortificationsLevel().wallsHealth > 0;

	std::string kind = "duel";
	if(mine == BattleSide::RIGHT_SIDE)
		kind = siege ? "hold" : "defend";
	else if(siege)
		kind = "siege";
	else if(!enemy && enemyUnit && !enemyUnit->getFactionID().toEntity(LIBRARY)->hasTown())
		kind = "beast"; // 不属于任何宗门的都是野外妖兽

	Title result;
	const JsonNode & word = words[kind];
	if(!word["image"].isString())
		return result;

	const std::string heroName = hero ? LIBRARY->generaltexth->translate(hero->getNameTextID()) : "";
	const std::string enemyName = enemy ? LIBRARY->generaltexth->translate(enemy->getNameTextID()) : enemyUnit ? enemyUnit->getNameSingularTranslated() : "";
	const std::string townName = town ? LIBRARY->generaltexth->translate(town->getNameTextID()) : "";
	const bool enemyActs = mine == BattleSide::RIGHT_SIDE;
	result.word = &word;
	result.subject = enemyActs ? enemyName : heroName;
	result.verb = word["verb"].String();
	result.object = siege ? townName : enemyActs ? "" : enemyName;
	if(hero)
		result.seal = hero->getHeroClass()->getNameTranslated();
	return result;
}

/// 竖着写一串字，返回写完以后的位置
int drawVertical(Canvas & canvas, const std::string & text, Point at, EFonts font, const ColorRGBA & color, int step, size_t limit = 12)
{
	size_t count = 0;
	for(size_t i = 0; i < text.size() && count < limit; ++count)
	{
		const size_t length = TextOperations::getUnicodeCharacterSize(text[i]);
		canvas.drawText(at, font, color, ETextAlignment::TOPCENTER, text.substr(i, length));
		at.y += step;
		i += length;
	}
	return at.y;
}

std::shared_ptr<IImage> titleImage()
{
	return title.word ? ENGINE->renderHandler().loadImage(ImagePath::fromJson((*title.word)["image"]), EImageBlitMode::SIMPLE) : nullptr;
}

/// 把题字画成一整张
void paintTitle()
{
	const JsonNode & layout = config();
	const Point size = WidgetLayout::point(layout["size"], Point(600, 304));
	titleCanvas = std::make_unique<Canvas>(ENGINE->screenHandler().createOffscreenCanvas(size));
	titleCanvas->clear(ColorRGBA(0, 0, 0, 0));
	titleCanvas->draw(titleImage(), WidgetLayout::point(layout["word"], Point(0, 0)));

	const JsonNode & line = layout["inscription"];
	const EFonts font = WidgetLayout::font(line["font"], FONT_MEDIUM);
	const ColorRGBA nameColor = WidgetLayout::color(line["nameColor"], Colors::WHITE);
	const int step = line["step"].Integer();
	const int gap = line["gap"].Integer();
	Point at = WidgetLayout::point(line, Point(size.x - 24, 40));
	if(!title.subject.empty())
		at.y = drawVertical(*titleCanvas, title.subject, at, font, nameColor, step) + gap;
	at.y = drawVertical(*titleCanvas, title.verb, at, font, WidgetLayout::color(line["verbColor"], Colors::WHITE), step) + gap;
	if(!title.object.empty())
		at.y = drawVertical(*titleCanvas, title.object, at, font, nameColor, step) + gap;

	const JsonNode & seal = layout["seal"];
	if(title.seal.empty() || !seal["image"].isString())
		return;
	const auto image = ENGINE->renderHandler().loadImage(ImagePath::fromJson(seal["image"]), EImageBlitMode::SIMPLE);
	titleCanvas->draw(image, Point(at.x - image->width() / 2, at.y));
	drawVertical(*titleCanvas, title.seal, at + WidgetLayout::point(seal["text"], Point(0, 3)), WidgetLayout::font(seal["font"], FONT_SMALL),
		WidgetLayout::color(seal["color"], Colors::WHITE), seal["step"].Integer(), 2);
}

template<typename Condition>
void sleepWhile(const Condition & condition, std::chrono::milliseconds limit)
{
	const auto deadline = Clock::now() + limit; // 主线程要是停了（退出游戏）也别卡在这里
	while(condition() && Clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
}
}

std::shared_ptr<IImage> BattleCurtain::loadTitle()
{
	return titleImage();
}

void BattleCurtain::start(const BattleInfo & battle, BattleSide perspective)
{
	if(!ENGINE->screenHandler().isGpuRenderingEnabled())
		return;

	const Point screen = ENGINE->screenDimensions();
	Point origin = screen / 2;
	if(adventureInt && ENGINE->windows().isTopWindow(adventureInt))
	{
		const Rect area = adventureInt->tileScreenArea(battle.getLocation());
		if(area.w > 0 && Rect(Point(0, 0), screen).isInside(area.center()))
			origin = area.center();
	}

	curtain = ScreenCurtain();
	title = describe(battle, perspective);
	titleAge = 0.0f;
	titleSeen = 0.0f;
	const Point place = WidgetLayout::point(config()["center"], Point(0, -26)); // 相对画面正中
	curtain.titleX = screen.x / 2.0f + place.x;
	curtain.titleY = screen.y / 2.0f + place.y;
	curtain.titleWidth = WidgetLayout::point(config()["size"], Point(600, 304)).x;
	curtain.originX = origin.x;
	curtain.originY = origin.y;
	curtain.seed = CRandomGenerator::getDefault().nextDouble(0.0, 1.0);
	opened = 0.0f;
	coverFrames = 0;
	coverTime = 0.0f;
	lastUpdate = Clock::now();
	enter(Phase::COVERING);
}

void BattleCurtain::waitCovered()
{
	sleepWhile([]() { return phase == Phase::COVERING; }, std::chrono::milliseconds(2000));
}

void BattleCurtain::open()
{
	if(phase == Phase::COVERING || phase == Phase::COVERED)
		enter(Phase::SETTLING);
}

void BattleCurtain::waitOpened()
{
	if(!active() || ENGINE->amIGuiThread())
		return;
	auto unlockInterface = vstd::makeUnlockGuard(ENGINE->interfaceMutex);
	sleepWhile([]() { return active() && opened < mostlyOpen; }, std::chrono::milliseconds(2000));
}

bool BattleCurtain::active()
{
	return phase != Phase::NONE;
}

void BattleCurtain::update()
{
	if(!active())
		return;

	const auto now = Clock::now();
	const float elapsed = std::chrono::duration<float>(now - lastUpdate).count();
	const float step = std::min(elapsed, longestStep);
	lastUpdate = now;
	inPhase += elapsed;

	if(title.word && (phase != Phase::COVERING || progress >= titleStart))
	{
		if(!titleCanvas)
			paintTitle();
		titleAge += step;
		const float written = std::min(1.0f, titleAge / titleSeconds);
		if(written >= 1.0f)
			titleSeen += elapsed;
		curtain.title = titleCanvas.get();
		curtain.titleIn = written;
		// 落下来时略大，写完收到原大，之后极慢地推近
		curtain.titleScale = 1.0f + 0.09f * std::pow(1.0f - written, 3.0f) + 0.018f * titleAge;
	}

	switch(phase)
	{
		case Phase::COVERING:
			coverFrames++;
			coverTime += elapsed;
			progress = std::min(1.0f, progress + step / coverSeconds);
			curtain.cover = 1.0f - std::pow(1.0f - progress, 1.35f); // 一碰上就见墨，收尾放缓
			if(progress >= 1.0f)
				enter(Phase::COVERED);
			break;
		case Phase::COVERED:
			if(inPhase > longestCovered)
				enter(Phase::OPENING);
			break;
		case Phase::SETTLING:
			curtain.cover = 1.0f;
			smoothFrames = elapsed < std::max(smoothFrame, smoothRatio * coverTime / std::max(coverFrames, 1)) ? smoothFrames + 1 : 0;
			if((smoothFrames >= smoothFramesNeeded || inPhase > longestSettle) && (!title.word || titleSeen >= titleHold))
				enter(Phase::OPENING);
			break;
		case Phase::OPENING:
			progress = std::min(1.0f, progress + step / openSeconds);
			curtain.open = 1.0f - std::pow(1.0f - progress, 1.5f); // 一开始就透出战场，最后几缕慢慢散
			curtain.titleOut = std::min(1.0f, progress / titleGone);
			opened = curtain.open;
			if(progress >= 1.0f)
			{
				enter(Phase::NONE);
				title = Title();
				curtain.title = nullptr;
				titleCanvas.reset();
			}
			break;
		default:
			break;
	}
	ENGINE->screenHandler().setCurtain(curtain);
}
