/*
 * InkInfoCards.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkInfoCards.h"

#include "CMessage.h"
#include "NameTint.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../PlayerLocalState.h"
#include "../adventureMap/CMinimap.h"
#include "../adventureMap/InkHud.h"
#include "render/Canvas.h"
#include "../render/IFont.h"
#include "render/IImage.h"
#include "../render/IRenderHandler.h"
#include "../widgets/CComponent.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/cultivation/CultivationLogic.h"
#include "../../lib/cultivation/CultivationRules.h"
#include "../../lib/entities/artifact/CArtifact.h"
#include "../../lib/entities/faction/CFaction.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/entities/hero/CHeroClass.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/mapObjectConstructors/CObjectClassesHandler.h"
#include "../../lib/mapObjects/CGCreature.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGResource.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/CRewardableObject.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/mapping/TerrainTile.h"
#include "../../lib/networkPacks/Component.h"
#include "../../lib/pathfinder/CGPathNode.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
/// 整份文件同时是一份信息弹窗外观（底纹、外框，见 InfoWindowStyle），另有：
/// "styles"（字样：键 → {"font","color"}）、"frame"（图标与小地图的细框色）、"line"（分隔线图）、"tiles"（图标底，按品级五张）、"grades"（品级字色五种）、
/// "stripe"{"creature","object"}（上沿颜色）、"players"（八家颜色）、"resources"（资源名字色，按资源编号）、
/// "portrait"{"disk","size","face","faceDir"}（修士圆头像）、"bannerShade"（宗门画面下沿的暗影）、"creature"（野怪卡排版，见 CInkCreatureCard）
constexpr auto layoutFile = "config/widgets/infoCards.json";

constexpr int PAD = 13;            ///< 内容离卡边
constexpr int GAP = 8;             ///< 段与段之间
constexpr int PARAGRAPH_GAP = 4;   ///< 说明文字里空一行的地方
constexpr int TILE = 54;           ///< 法宝、资源的图标格
constexpr int TITLE_HEIGHT = 28;
constexpr int SMALL_ROW = 16;      ///< 一行小字

constexpr int NOTE_MIN_WIDTH = 72;
constexpr int NOTE_WIDTH = 253;
constexpr int NOTE_WIDTH_LONG = 360;
constexpr int NOTE_LONG_TEXT = 220; ///< 超过这么多字的说明用宽卡
constexpr int OBJECT_WIDTH = 267;
constexpr int RESOURCE_WIDTH = 220;
constexpr int ARTIFACT_WIDTH = 289;
constexpr int PERSON_WIDTH = 292;  ///< 修士、宗门、驻军：一排正好七格兵
constexpr int BANNER_HEIGHT = 104;

constexpr int ARMY_TILE_W = 36;
constexpr int ARMY_TILE_H = 40;
constexpr int ARMY_STEP = 38;

const JsonNode & layout()
{
	return WidgetLayout::cached(layoutFile);
}

EFonts fontOf(const std::string & style)
{
	return WidgetLayout::font(layout()["styles"][style]["font"], FONT_TINY);
}

ColorRGBA colorOf(const std::string & style)
{
	return WidgetLayout::color(layout()["styles"][style]["color"], Colors::WHITE);
}

int textWidth(const std::string & style, const std::string & text)
{
	return static_cast<int>(ENGINE->renderHandler().loadFont(fontOf(style))->getStringWidth(text));
}

std::string cardText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkCard." + key);
}

/// 文字条目里的 %s / %d 依次填
std::string format(const std::string & key, const std::vector<std::string> & strings, const std::vector<int> & numbers = {})
{
	MetaString text = MetaString::createFromRawString(cardText(key));
	for(const auto & string : strings)
		text.replaceRawString(string);
	for(const int number : numbers)
		text.replaceNumber(number);
	return text.toString(&GAME->translator());
}

std::string thousands(int value)
{
	std::string digits = std::to_string(value);
	for(int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
		digits.insert(i, ",");
	return digits;
}

ColorRGBA playerColor(const PlayerColor & player)
{
	const auto & colors = layout()["players"].Vector();
	return player.isValidPlayer() && player.getNum() < static_cast<int>(colors.size()) ? WidgetLayout::color(colors[player.getNum()], Colors::TRANSPARENCY) : Colors::TRANSPARENCY;
}

/// 归属：“本宗”“蓝方”“无主”
std::string ownerName(const PlayerColor & player)
{
	if(!player.isValidPlayer())
		return cardText("owner.none");
	return player == GAME->interface()->playerID ? cardText("owner.own") : cardText("owner." + std::to_string(player.getNum()));
}

/// 当前修士走到这件物件的路程；没选修士、就站在那儿时为空
std::string travelText(const CGObjectInstance * object)
{
	const CGHeroInstance * hero = GAME->interface()->localState->getCurrentHero();
	if(!hero || object->visitablePos() == hero->visitablePos())
		return {};
	CGPath path;
	const auto paths = GAME->interface()->getPathsInfo(hero);
	if(!paths || !paths->getPath(path, object->visitablePos()) || path.nodes.size() < 2)
		return cardText("travel.none");
	const int turns = path.lastNode().turns;
	return turns == 0 ? format("travel.today", {}, {static_cast<int>(path.nodes.size()) - 1}) : format("travel.days", {}, {turns});
}

/// 看守这一格的野怪（走上去会先开打）；没有时返回空
const CGCreature * guardOf(const int3 & tile)
{
	const auto & cb = *GAME->interface()->cb;
	const int3 position = cb.guardingCreaturePosition(tile);
	if(!position.isValid() || !cb.isVisible(position))
		return nullptr;
	for(const auto * object : cb.getVisitableObjs(position, false))
		if(const auto * creature = dynamic_cast<const CGCreature *>(object))
			return creature;
	return nullptr;
}

struct NoteText
{
	std::string title;
	std::string body;
};

/// 说明文字拆成题字与正文：开头独占一行的 {标题}；没有标题时，开头一行短语后面还有正文的，把那行当题字；只有一个短语的整段当题字
NoteText splitNote(std::string text)
{
	constexpr size_t maxTitle = 14;
	std::erase(text, '\r');
	boost::algorithm::trim(text);

	if(!text.empty() && text.front() == '{')
	{
		const size_t close = text.find('}');
		if(close != std::string::npos && (close + 1 == text.size() || text[close + 1] == '\n'))
		{
			std::string title = text.substr(1, close - 1);
			if(const size_t bar = title.find('|'); bar != std::string::npos) // {颜色|字}
				title.erase(0, bar + 1);
			if(title.find('\n') == std::string::npos && TextOperations::getUnicodeCharactersCount(title) <= 2 * maxTitle)
				return {boost::algorithm::trim_copy(title), boost::algorithm::trim_copy(text.substr(close + 1))};
		}
		return {{}, text};
	}

	const size_t lineEnd = text.find('\n');
	const std::string first = boost::algorithm::trim_copy(text.substr(0, lineEnd));
	static const std::array<std::string_view, 6> sentenceMarks = {"。", "，", "！", "？", "：", "{"};
	const bool phrase = TextOperations::getUnicodeCharactersCount(first) <= maxTitle
		&& std::ranges::none_of(sentenceMarks, [&first](std::string_view mark){ return first.find(mark) != std::string::npos; });
	if(!phrase)
		return {{}, text};
	return {first, lineEnd == std::string::npos ? std::string() : boost::algorithm::trim_copy(text.substr(lineEnd + 1))};
}

/// 折行优先断在空格处，汉字与数字之间的空格会让半行就折下去：换成不断行的空格，照汉字逐字折
std::string keepTogether(const std::string & text)
{
	const auto wide = [&text](size_t at){ return at < text.size() && static_cast<unsigned char>(text[at]) >= 0x80; };
	std::string result;
	for(size_t i = 0; i < text.size(); ++i)
	{
		if(text[i] == ' ' && i > 0 && (wide(i - 1) || wide(i + 1)))
			result += "\u00A0";
		else
			result += text[i];
	}
	return result;
}

/// 放进方框正中、等比缩放的图标
class CInkCardIcon : public CIntObject
{
	std::shared_ptr<IImage> image;

public:
	CInkCardIcon(std::shared_ptr<IImage> picture, const Rect & area)
		: image(std::move(picture))
	{
		pos = area + pos.topLeft();
		const Point size = image->dimensions();
		const double scale = std::min(static_cast<double>(area.w) / size.x, static_cast<double>(area.h) / size.y);
		const Point scaled(std::max(1, static_cast<int>(std::lround(size.x * scale))), std::max(1, static_cast<int>(std::lround(size.y * scale))));
		if(scaled != size)
			image->scaleTo(scaled, EScalingAlgorithm::BILINEAR);
	}

	void showAll(Canvas & to) override
	{
		to.draw(image, pos.topLeft() + (pos.dimensions() - image->dimensions()) / 2);
	}
};

/// 一张卡的骨架：先给宽，内容自上而下摆，最后 finish 按实际高度收
class CInkInfoCard : public AdventureMapPopup
{
	std::shared_ptr<CInkCardPaper> paper;

protected:
	std::vector<std::shared_ptr<CIntObject>> parts;

	CInkInfoCard(int width, const ColorRGBA & stripe)
		: AdventureMapPopup(RCLICK_POPUP | SHADOW_DISABLED)
	{
		OBJECT_CONSTRUCTION;
		pos.w = width;
		pos.h = 1;
		paper = std::make_shared<CInkCardPaper>(pos.dimensions(), stripe);
	}

	/// 内容到 bottom 为止：定下卡高，以 position 为中心摆进屏幕
	void finish(int bottom, const Point & position)
	{
		pos.h = bottom;
		paper->resize(pos.dimensions());
		center(position);
		fitToScreen(CMessage::namedStyle(layoutFile).screenMargin(false));
	}

	std::shared_ptr<CLabel> addLabel(const std::string & style, const Point & at, const std::string & text, int maxWidth = 0, ETextAlignment alignment = ETextAlignment::TOPLEFT)
	{
		auto label = InkInfoCards::label(style, at, text, alignment, maxWidth);
		parts.push_back(label);
		return label;
	}

	/// 题字：放不下时换小一号，仍放不下就截断
	std::shared_ptr<CLabel> addTitle(const Point & at, const std::string & text, int maxWidth)
	{
		const bool tooWide = textWidth("title", text) > maxWidth;
		return addLabel(tooWide ? "titleSmall" : "title", at + Point(0, tooWide ? 4 : 0), text, maxWidth);
	}

	/// 会换行的一段字，空行处略空一点；返回占的高度
	int addText(const std::string & style, const Point & at, int width, const std::string & text)
	{
		if(text.empty())
			return 0;
		int y = at.y;
		for(size_t begin = 0; begin < text.size();)
		{
			const size_t blank = std::min(text.find("\n\n", begin), text.size());
			const std::string paragraph = boost::algorithm::trim_copy(text.substr(begin, blank - begin));
			begin = blank + 2;
			if(paragraph.empty())
				continue;
			if(y != at.y)
				y += PARAGRAPH_GAP;
			// 警示、次要字本身就有专门的颜色，只给正文里的名字上色
			const std::string content = style == "body" ? NameTint::apply(layout()["nameTint"].String(), keepTogether(paragraph)) : keepTogether(paragraph);
			auto label = std::make_shared<CMultiLineLabel>(Rect(at.x, y, width, 400), fontOf(style), ETextAlignment::TOPLEFT, colorOf(style), content);
			label->highlightColor = colorOf("accent");
			y += label->textSize.y;
			parts.push_back(label);
		}
		return y - at.y;
	}

	void addLine(int y)
	{
		auto line = std::make_shared<CFilledTexture>(ImagePath::fromJson(layout()["line"]), Rect(PAD - 2, y, pos.w - 2 * PAD + 4, 1));
		line->setStretch(true);
		parts.push_back(line);
	}

	void addFrame(const Rect & area)
	{
		parts.push_back(std::make_shared<TransparentFilledRectangle>(area, Colors::TRANSPARENCY, InkInfoCards::frameColor()));
	}

	/// 图标格：品级底图上放图标
	void addTile(const Rect & area, int grade, const std::shared_ptr<IImage> & image)
	{
		const auto & tiles = layout()["tiles"].Vector();
		if(grade < static_cast<int>(tiles.size()))
			parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(ImagePath::fromJson(tiles[grade]), EImageBlitMode::COLORKEY), area));
		if(image)
			parts.push_back(std::make_shared<CInkCardIcon>(image, Rect::createAround(area, -3)));
	}

	/// “标签　值”一项，返回值右边的 x
	int addPair(const Point & at, const std::string & label, const std::string & value, const std::string & valueStyle = "value")
	{
		constexpr int gap = 7;
		const int valueX = at.x + textWidth("label", label) + gap;
		addLabel("label", at, label);
		addLabel(valueStyle, Point(valueX, at.y), value);
		return valueX + textWidth(valueStyle, value);
	}

	/// 一排兵：头像压数量；看不清的写数量档，什么都不知道的写问号。返回占的高度
	int addArmy(int y, const std::string & label, const ArmyDescriptor & army)
	{
		addLabel("label", Point(PAD, y), label);
		y += SMALL_ROW;
		if(army.empty())
		{
			addLabel("dim", Point(PAD, y), cardText("army.none"));
			return 2 * SMALL_ROW;
		}
		int x = PAD;
		for(const auto & [slot, stack] : army)
		{
			const auto * creature = stack.getCreature();
			const Rect area(x, y, ARMY_TILE_W, ARMY_TILE_H);
			parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY), area));
			std::string count = cardText("army.unknown");
			if(stack.getCount() > 0)
				count = army.isDetailed ? std::to_string(stack.getCount()) : CCreature::getQuantityRangeStringForId(static_cast<CCreature::CreatureQuantityId>(stack.getCount()));
			constexpr int stripHeight = 12;
			parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(area.x, area.y + area.h - stripHeight, area.w, stripHeight), ColorRGBA(0, 0, 0, 150)));
			addLabel("count", Point(area.x + area.w / 2, area.y + area.h - stripHeight / 2), count, 0, ETextAlignment::CENTER);
			addFrame(area);
			x += ARMY_STEP;
		}
		return SMALL_ROW + ARMY_TILE_H;
	}

	/// 居中排几件带名字的图标，一排放不下就换行；返回占的高度
	int addComponents(int y, const std::vector<std::shared_ptr<CComponent>> & components)
	{
		constexpr int betweenImages = 14;
		constexpr int betweenNames = 8;
		constexpr int betweenRows = 10;
		constexpr int perRow = 5;
		auto box = std::make_shared<CComponentBox>(components, Rect(PAD, y, pos.w - 2 * PAD, 0), betweenImages, betweenNames, betweenRows, perRow);
		box->setTextColor(colorOf("value"));
		parts.push_back(box);
		return box->pos.h;
	}

	/// 卡底：有野怪看守时的一行提醒；返回占的高度
	int addGuard(const Point & at, const CGObjectInstance * object)
	{
		const auto * guard = guardOf(object->visitablePos());
		if(!guard || guard == object)
			return 0;
		return addText("warn", at, pos.w - at.x - PAD, format("guarded", {guard->getCreature()->getNamePluralTranslated()}));
	}
};

// ---------------------------------------------------------------- 野怪

std::string monsterText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkMonster." + key);
}

/// 大图：目录 dir 下、以兵种大头像路径命名（'/' 换成 '_'、去扩展名）的图；没给这张图的兵种用 TWCRPORT 大头像放大裁满
std::shared_ptr<IImage> creatureCardArt(const std::string & dir, const CCreature * creature)
{
	std::string name = creature->largeIconName;
	if(const size_t dot = name.rfind('.'); dot != std::string::npos)
		name.erase(dot);
	boost::replace_all(name, "/", "_");
	const auto path = ImagePath::builtin(dir + name);
	if(!dir.empty() && !name.empty() && CResourceHandler::get()->existsResource(path.addPrefix("DATA/")))
		return ENGINE->renderHandler().loadImage(path, EImageBlitMode::COLORKEY);
	return ENGINE->renderHandler().loadImage(AnimationPath::builtin("TWCRPORT"), creature->getIconIndex(), 0, EImageBlitMode::COLORKEY);
}

/// 野怪卡（概念图 13b）：左边大图，右边名字、境界与数量 / 势头 / 性情三行，横线下写警戒圈、打赢得什么、守着什么。
/// 排版在 infoCards.json "creature"（窗口内逻辑像素）："width"、"minHeight"、"bottom"（末行字到下沿的空）；"art"{"x","y","w","h","border","dir"}；
/// "title"{"x","y","w"}；"subtitle"{"x","y"}；"rows"{"x","y","step","valueDx","threat"[12]}；"lineY"；"notes"{"x","y","w","gap","thing","reward"}
class CInkCreatureCard final : public CInkInfoCard
{
	const CGCreature * creature;
	const CGHeroInstance * hero; ///< 当前修士，没选时为空（不写势头）
	std::shared_ptr<const CultivationRules> rules;
	int realm; ///< 野外妖兽、修仙兵种的境界；-1 表示没有境界（原版兵种）

	bool isGrowthGroup() const
	{
		return CultivationLogic::isGrowthGroup(creature);
	}

	/// 兵种名；境界版本的妖兽叫“狰·筑基”，境界在下一行写，这里去掉
	std::string title() const
	{
		std::string name = creature->getCreature()->getNamePluralTranslated();
		if(const std::string suffix = "·" + CultivationLogic::realmName(realm); realm >= 0 && boost::algorithm::ends_with(name, suffix))
			name.erase(name.size() - suffix.size());
		return name;
	}

	/// “筑基妖兽　·　近战”；没有境界的兵种写“三级壁垒　·　近战”
	std::string subtitle() const
	{
		const auto * type = creature->getCreature();
		std::string kind;
		if(realm >= 0)
		{
			const auto * school = rules->school(CreatureCultivation::of(type).school);
			kind = CultivationLogic::realmName(realm) + (school && !school->name.empty() ? school->name : monsterText("beast"));
		}
		else
			kind = WidgetLayout::chineseNumber(type->getLevel()) + monsterText("level") + type->getFactionID().toEntity(LIBRARY)->getNameTranslated();
		const bool ranged = type->hasBonusOfType(BonusType::SHOOTER);
		return kind + monsterText("separator") + LIBRARY->generaltexth->translate(ranged ? "vcmi.adventureMap.monsterRangedType" : "vcmi.adventureMap.monsterMeleeType");
	}

	std::string quantity() const
	{
		if(!isGrowthGroup())
			return creature->getQuantityText(hero).toString(&GAME->translator());
		// 成长妖兽群开战前就能看到确数（《野外》11.1）
		MetaString text = MetaString::createFromRawString(monsterText("count"));
		text.replaceNumber(creature->getStackCount(SlotID(0)));
		return text.toString(&GAME->translator());
	}

	/// 性情：成长妖兽群必打；看得清（观气类能力）时照实写；否则不知道，第二项为假
	std::pair<std::string, bool> temper() const
	{
		if(isGrowthGroup())
			return {monsterText("temper.growth"), true};
		const auto reaction = creature->getKnownReaction(hero);
		if(!reaction)
			return {monsterText("temper.unknown"), false};
		switch(*reaction)
		{
			case CGCreature::FIGHT:
				return {monsterText("temper.fight"), true};
			case CGCreature::FLEE:
				return {monsterText("temper.flee"), true};
			case CGCreature::JOIN_FOR_FREE:
				return {monsterText("temper.join"), true};
			default:
			{
				MetaString text = MetaString::createFromRawString(monsterText("temper.joinForGold"));
				text.replaceNumber(*reaction);
				return {text.toString(&GAME->translator()), true};
			}
		}
	}

	/// 成长妖兽群打赢得的灵石、陨铁；别的野怪没有
	std::vector<std::string> rewards() const
	{
		std::vector<std::string> result;
		if(!isGrowthGroup())
			return result;

		const auto line = [&result](const std::string & key, int amount)
		{
			MetaString text = MetaString::createFromRawString(monsterText(key));
			text.replaceNumber(amount);
			result.push_back(text.toString(&GAME->translator()));
		};
		const int groupRealm = CultivationLogic::growthGroupRealm(creature);
		const int gold = rules->wildGrowth.goldFor(groupRealm);
		const int yuntie = CultivationLogic::growthYuntieReward(*GAME->interface()->cb, GAME->interface()->playerID, creature);
		if(gold > 0)
			line("reward.gold", gold);
		if(yuntie > 0)
			line("reward.yuntie", yuntie);
		return result;
	}

	/// 警戒圈里看得见的东西（建筑、法宝、资源堆），近的先写，同名只写一次
	std::vector<std::string> guardedThings() const
	{
		std::vector<std::string> result;
		const auto & cb = *GAME->interface()->cb;
		const int3 center = creature->visitablePos();
		std::set<ObjectInstanceID> seen;
		for(const int distance : {1, 2}) // 正对的四格在前，斜角在后
		{
			for(int dy = -1; dy <= 1; ++dy)
			{
				for(int dx = -1; dx <= 1; ++dx)
				{
					const int3 tile = center + int3(dx, dy, 0);
					if(std::abs(dx) + std::abs(dy) != distance || !cb.isInTheMap(tile) || !cb.isVisible(tile) || cb.guardingCreaturePosition(tile) != center)
						continue;
					for(const auto * object : cb.getVisitableObjs(tile, false))
					{
						if(object->ID == Obj::MONSTER || object->ID == Obj::HERO || !seen.insert(object->id).second)
							continue;
						// 资源堆的对象名是“资源”，悬停字才是哪一种
						const MetaString text = object->ID == Obj::RESOURCE ? object->getHoverText(GAME->interface()->playerID) : object->getObjectName();
						const std::string name = text.toString(&GAME->translator());
						if(!name.empty() && !vstd::contains(result, name))
							result.push_back(name);
					}
				}
			}
		}
		return result;
	}

	/// 横线下面的几段话，{} 里的字按 JSON 里写的颜色
	std::vector<std::string> notes(const JsonNode & layout) const
	{
		const auto colored = [](const JsonNode & color, const std::string & text)
		{
			return "{" + color.String() + "|" + text + "}";
		};
		std::vector<std::string> result = {monsterText("zone")};

		std::string gains;
		for(const auto & reward : rewards())
			gains += (gains.empty() ? "" : monsterText("listSeparator")) + colored(layout["reward"], reward);
		if(!gains.empty())
			result.push_back(monsterText("reward") + gains);
		if(isGrowthGroup() && rules->wildGrowth.yuntieFor(CultivationLogic::growthGroupRealm(creature)) > 0
			&& CultivationLogic::growthYuntieReward(*GAME->interface()->cb, GAME->interface()->playerID, creature) <= 0)
			result.push_back(monsterText("yuntieCapped"));

		constexpr size_t shownThings = 3;
		const auto things = guardedThings();
		std::string guarded;
		for(size_t i = 0; i < std::min(things.size(), shownThings); ++i)
		{
			// 守着的是资源时用资源名那一种颜色，和别处一致
			const std::string tinted = NameTint::apply(::layout()["nameTint"].String(), things[i]);
			guarded += (guarded.empty() ? "" : monsterText("listSeparator")) + (tinted == things[i] ? colored(layout["thing"], things[i]) : tinted);
		}
		if(!guarded.empty())
			result.push_back(monsterText("guards") + guarded + (things.size() > shownThings ? monsterText("andMore") : ""));
		return result;
	}

public:
	CInkCreatureCard(const Point & position, const CGCreature * object)
		: CInkInfoCard(static_cast<int>(layout()["creature"]["width"].Integer()), WidgetLayout::color(layout()["stripe"]["creature"], Colors::TRANSPARENCY))
		, creature(object)
		, hero(GAME->interface()->localState->getCurrentHero())
		, rules(CultivationRules::get(GAME->interface()->cb->getSettings()))
		, realm(rules->enabled ? rules->wildRealmOf(object->getCreature()) : -1)
	{
		OBJECT_CONSTRUCTION;
		const JsonNode & node = layout()["creature"];

		const JsonNode & art = node["art"];
		const Rect artArea = WidgetLayout::rect(art, Rect());
		parts.push_back(std::make_shared<CCoverImage>(creatureCardArt(art["dir"].String(), creature->getCreature()), artArea));
		addFrame(Rect::createAround(artArea, 1));

		addTitle(WidgetLayout::point(node["title"], Point()), title(), static_cast<int>(node["title"]["w"].Integer()));
		addLabel("sub", WidgetLayout::point(node["subtitle"], Point()), subtitle());

		const JsonNode & rows = node["rows"];
		Point at = WidgetLayout::point(rows, Point());
		const auto addRow = [&](const std::string & key, const std::string & value, const std::string & style)
		{
			addLabel("label", at, monsterText(key));
			auto label = addLabel(style, at + Point(static_cast<int>(rows["valueDx"].Integer()), 0), value);
			at.y += static_cast<int>(rows["step"].Integer());
			return label;
		};
		addRow("quantity", quantity(), "value");
		if(hero)
		{
			const int threat = creature->getThreatLevel(hero);
			addRow("threat", monsterText("threat." + std::to_string(threat)), "value")->setColor(WidgetLayout::color(rows["threat"][static_cast<size_t>(threat)], Colors::WHITE));
		}
		const auto [temperText, temperKnown] = temper();
		addRow("temper", temperText, temperKnown ? "value" : "label");

		addLine(static_cast<int>(node["lineY"].Integer()));

		const JsonNode & notesNode = node["notes"];
		Point noteAt = WidgetLayout::point(notesNode, Point());
		for(const auto & text : notes(notesNode))
			noteAt.y += addText("body", noteAt, static_cast<int>(notesNode["w"].Integer()), text) + static_cast<int>(notesNode["gap"].Integer());
		finish(std::max(static_cast<int>(node["minHeight"].Integer()), noteAt.y + static_cast<int>(node["bottom"].Integer())), position);
	}
};

// ---------------------------------------------------------------- 说明文字

/// 一般说明（概念图 13b 的“界面提示”）：题字 + 小字正文，带一个图标时图标在左、名字在右
class CInkNoteCard final : public CInkInfoCard
{
	static bool listsResources(const std::vector<std::shared_ptr<CComponent>> & components)
	{
		return components.size() > 1 && std::ranges::all_of(components, [](const auto & component){ return component->data.type == ComponentType::RESOURCE; });
	}

	/// 清一色资源（资源栏右键）：两列，图标、名字、数量与每日进账；返回占的高度
	int addResources(int y, const std::vector<std::shared_ptr<CComponent>> & components)
	{
		constexpr int icon = 24;
		constexpr int row = 30;
		const int column = (pos.w - 2 * PAD) / 2;
		for(int i = 0; i < static_cast<int>(components.size()); ++i)
		{
			const Point at(PAD + i % 2 * column, y + i / 2 * row);
			parts.push_back(std::make_shared<CInkCardIcon>(components[i]->loadPicture(), Rect(at, Point(icon, icon))));
			addLabel("label", at + Point(icon + 6, icon / 2), MetaString::createFromName(components[i]->data.subType.as<GameResID>()).toString(&GAME->translator()), 0, ETextAlignment::CENTERLEFT);
			// 数量后面另起一行的是每日进账，接在同一行
			std::string amount = components[i]->getSubtitle();
			boost::algorithm::replace_all(amount, "\n", " ");
			addLabel("value", at + Point(icon + 40, icon / 2), amount, 0, ETextAlignment::CENTERLEFT);
		}
		return (static_cast<int>(components.size()) + 1) / 2 * row;
	}

	static int widthFor(const NoteText & note, const std::vector<std::shared_ptr<CComponent>> & components)
	{
		int natural = textWidth("tipTitle", note.title);
		std::vector<std::string> lines;
		boost::algorithm::split(lines, note.body, boost::algorithm::is_any_of("\n"));
		for(const auto & line : lines)
			vstd::amax(natural, textWidth("body", line));
		const bool longText = TextOperations::getUnicodeCharactersCount(note.body) > NOTE_LONG_TEXT;
		int width = std::clamp(natural + 2 * PAD + 2, NOTE_MIN_WIDTH, longText ? NOTE_WIDTH_LONG : NOTE_WIDTH);
		if(!components.empty())
			vstd::amax(width, listsResources(components) ? PERSON_WIDTH : NOTE_WIDTH);
		return width;
	}

public:
	CInkNoteCard(const Point & position, const NoteText & note, const std::vector<std::shared_ptr<CComponent>> & components)
		: CInkInfoCard(widthFor(note, components), Colors::TRANSPARENCY)
	{
		OBJECT_CONSTRUCTION;
		constexpr int top = 9;
		int y = top;
		if(components.size() == 1 && components.front()->hasPicture())
		{
			const Rect tile(PAD, y + 3, TILE, TILE);
			addTile(tile, 0, components.front()->loadPicture());
			const Point textAt(tile.x + tile.w + 11, y);

			// 图标的名字：正文没有题字时当题字，题字里没提到时写在题字下面（功法的“初级”等分两行写，连起来）
			std::string name = components.front()->getSubtitle();
			boost::algorithm::replace_all(name, "\n", " ");
			const std::string title = note.title.empty() ? name : note.title;
			addTitle(textAt, title, pos.w - textAt.x - PAD);
			if(title.find(name) == std::string::npos)
				addLabel("sub", textAt + Point(1, TITLE_HEIGHT + 1), name, pos.w - textAt.x - PAD);
			y = tile.y + tile.h + GAP;
			if(!note.body.empty())
				y += addText("body", Point(PAD, y), pos.w - 2 * PAD, note.body) + top;
			finish(y, position);
			return;
		}

		if(!note.title.empty())
		{
			addLabel("tipTitle", Point(PAD, y), note.title, pos.w - 2 * PAD + 2);
			y += SMALL_ROW + 2;
		}
		if(!note.body.empty())
			y += addText("body", Point(PAD, y), pos.w - 2 * PAD + 2, note.body);
		if(!components.empty())
		{
			y += GAP;
			if(listsResources(components))
				y += addResources(y, components);
			else
			{
				// 调用方给的多是大图标，按卡上的尺寸重建
				std::vector<std::shared_ptr<CComponent>> resized;
				for(const auto & component : components)
					resized.push_back(component->customSubtitle.empty()
						? std::make_shared<CComponent>(component->data, CComponent::medium, FONT_TINY)
						: std::make_shared<CComponent>(component->data.type, component->data.subType, component->customSubtitle, CComponent::medium, FONT_TINY));
				y += addComponents(y, resized);
			}
		}
		finish(y + top, position);
	}
};

// ---------------------------------------------------------------- 法宝

/// 法宝卡（概念图 13b）：品级色的题字与上沿，部位与品级、售价，功效逐条列出，下面是套装等说明。
/// 说明文字的格式：“{名字}”空一行，首行“部位 · 品级　功效　功效”，其余各行是细则
class CInkArtifactCard final : public CInkInfoCard
{
	static constexpr int FULL_WIDTH_SPACE = 3; ///< “　”的字节数

	static int gradeOf(const CArtifact * artifact)
	{
		static const std::vector<std::string> keys = {"treasure", "minor", "major", "relic", "special"};
		return static_cast<int>(std::find(keys.begin(), keys.end(), InkHud::artifactClassKey(artifact)) - keys.begin());
	}

	static ColorRGBA gradeColor(int grade)
	{
		const auto & colors = layout()["grades"].Vector();
		return grade < static_cast<int>(colors.size()) ? WidgetLayout::color(colors[grade], Colors::WHITE) : colorOf("title");
	}

public:
	CInkArtifactCard(const Point & position, const CArtifact * artifact, const std::shared_ptr<IImage> & picture, const std::string & text, const CGObjectInstance * object)
		: CInkInfoCard(ARTIFACT_WIDTH, gradeColor(gradeOf(artifact)))
	{
		OBJECT_CONSTRUCTION;
		const int grade = gradeOf(artifact);
		NoteText note = splitNote(text);
		if(note.title.empty())
			note.title = artifact->getNameTranslated();

		// 首行按“　”拆：头一节是部位与品级，其余是功效；别的写法（没有“·”的长句）整行留在正文
		std::vector<std::string> facts;
		std::string first = note.body.substr(0, note.body.find('\n'));
		if(first.find(" · ") != std::string::npos || TextOperations::getUnicodeCharactersCount(first) <= 6)
		{
			note.body = first.size() < note.body.size() ? boost::algorithm::trim_copy(note.body.substr(first.size())) : std::string();
			for(size_t at = 0; at != std::string::npos;)
			{
				const size_t next = first.find("　", at);
				if(std::string fact = boost::algorithm::trim_copy(first.substr(at, next == std::string::npos ? next : next - at)); !fact.empty())
					facts.push_back(fact);
				at = next == std::string::npos ? next : next + FULL_WIDTH_SPACE;
			}
		}

		const Rect tile(PAD + 2, 14, TILE, TILE);
		addTile(tile, grade, picture);
		const int x = tile.x + tile.w + 12;
		addTitle(Point(x, 11), note.title, pos.w - x - PAD)->setColor(gradeColor(grade));

		std::string subtitle = facts.empty() ? std::string() : facts.front();
		if(!artifact->getPartOf().empty())
			subtitle += (subtitle.empty() ? "" : " · ") + cardText("artifact.part");
		else if(artifact->isCombined())
			subtitle += (subtitle.empty() ? "" : " · ") + cardText("artifact.combined");
		addLabel("sub", Point(x + 1, 41), subtitle, pos.w - x - PAD);
		if(artifact->getPrice() > 0)
			addLabel("price", Point(x + 1, 57), format("artifact.price", {thousands(static_cast<int>(artifact->getPrice()))}));

		int y = tile.y + tile.h + GAP;
		if(facts.size() > 1 || !note.body.empty())
		{
			addLine(y);
			y += GAP + 2;
		}
		for(size_t i = 1; i < facts.size(); ++i)
		{
			addLabel("good", Point(PAD + 2, y), cardText("bullet") + facts[i], pos.w - 2 * PAD);
			y += SMALL_ROW + 1;
		}
		if(!note.body.empty())
		{
			y += facts.size() > 1 ? PARAGRAPH_GAP : 0;
			y += addText("body", Point(PAD + 2, y), pos.w - 2 * PAD - 2, note.body) + GAP;
		}

		// 掉在地上的：有谁守着、怎么拿
		if(object)
		{
			addLine(y);
			y += GAP;
			if(const int height = addGuard(Point(PAD + 2, y), object))
				y += height;
			else
				y += addText("dim", Point(PAD + 2, y), pos.w - 2 * PAD - 2, cardText("pickup"));
			y += GAP;
		}
		finish(y + 4, position);
	}
};

// ---------------------------------------------------------------- 资源堆

/// 资源卡（概念图 13b）：图标、资源名、大约多少、怎么拿
class CInkResourceCard final : public CInkInfoCard
{
	/// 数量只给个大概：十以内分两档，往上分段；灵石以百计
	static std::string amountText(const CGResource * resource)
	{
		const int unit = resource->resourceID() == GameResID::GOLD ? 100 : 1;
		const int amount = static_cast<int>(resource->getAmount()) / unit;
		static constexpr std::array limits = {0, 4, 10, 20, 50};
		for(size_t i = 1; i < limits.size(); ++i)
			if(amount <= limits[i])
				return format("resource.range", {thousands((limits[i - 1] + 1) * unit), thousands(limits[i] * unit)});
		return format("resource.more", {thousands(limits.back() * unit)});
	}

public:
	CInkResourceCard(const Point & position, const CGResource * resource)
		: CInkInfoCard(RESOURCE_WIDTH, Colors::TRANSPARENCY)
	{
		OBJECT_CONSTRUCTION;
		const GameResID type = resource->resourceID();
		const Rect tile(PAD - 1, 13, TILE, TILE);
		addTile(tile, 1, ENGINE->renderHandler().loadImage(AnimationPath::builtin("RESOUR82"), type.getNum(), 0, EImageBlitMode::COLORKEY));

		const int x = tile.x + tile.w + 12;
		auto title = addTitle(Point(x, 9), resource->getHoverText(GAME->interface()->playerID).toString(&GAME->translator()), pos.w - x - PAD);
		const auto & colors = layout()["resources"].Vector();
		if(type.getNum() < static_cast<int>(colors.size()))
			title->setColor(WidgetLayout::color(colors[type.getNum()], colorOf("title")));
		addLabel("value", Point(x + 1, 38), amountText(resource));

		int y = 54;
		if(const int height = addGuard(Point(x + 1, y), resource))
			y += height;
		else
			y += addText("dim", Point(x + 1, y), pos.w - x - PAD, cardText("pickup"));
		finish(std::max(tile.y + tile.h, y) + 13, position);
	}
};

// ---------------------------------------------------------------- 建筑等可访问物件

/// 建筑卡（概念图 13b）：题字旁边标来过没有，下面是说明、守军或住着的兵，最下面是归属与路程
class CInkObjectCard final : public CInkInfoCard
{
	/// 来过没有：只对分来没来过的物件写，第二项为是否来过
	static std::optional<std::pair<std::string, bool>> visitedMark(const CGObjectInstance * object, const CGHeroInstance * hero)
	{
		const auto * rewardable = dynamic_cast<const CRewardableObject *>(object);
		if(!rewardable || rewardable->configuration.visitMode == Rewardable::VISIT_UNLIMITED)
			return std::nullopt;
		const bool perPlayer = vstd::contains(std::array{Rewardable::VISIT_PLAYER, Rewardable::VISIT_ONCE, Rewardable::VISIT_PLAYER_GLOBAL}, rewardable->configuration.visitMode);
		if(!perPlayer && !hero)
			return std::nullopt;
		const bool visited = hero ? object->wasVisited(hero) : object->wasVisited(GAME->interface()->playerID);
		const std::string who = perPlayer ? cardText("owner.own") : GAME->translator().translate(hero->getNameTextID());
		return std::pair(format(visited ? "visited" : "notVisited", {who}), visited);
	}

	/// 说明文字里去掉卡上别处已经写了的几行：名字、归属、来过没有
	static std::string description(const CGObjectInstance * object, const CGHeroInstance * hero, const std::string & name)
	{
		const PlayerColor player = GAME->interface()->playerID;
		std::string text = (hero ? object->getPopupText(hero) : object->getPopupText(player)).toString(&GAME->translator());
		std::erase(text, '\r');

		std::vector<std::string> known = {name, "{" + name + "}"};
		if(object->getOwner().isValidPlayer())
			known.push_back(MetaString::createFromTextID("core.arraytxt", 23 + object->getOwner().getNum()).toString(&GAME->translator()));
		if(const auto * rewardable = dynamic_cast<const CRewardableObject *>(object))
		{
			known.push_back(rewardable->configuration.visitedTooltip.toString(&GAME->translator()));
			known.push_back(rewardable->configuration.notVisitedTooltip.toString(&GAME->translator()));
		}
		if(const auto * mine = dynamic_cast<const CGMine *>(object))
			known.push_back("(" + MetaString::createFromName(mine->producedResource).toString(&GAME->translator()) + ")");

		std::vector<std::string> lines;
		boost::algorithm::split(lines, text, boost::algorithm::is_any_of("\n"));
		std::string result;
		for(auto & line : lines)
		{
			boost::algorithm::trim(line);
			if(vstd::contains(known, line))
				continue;
			result += InkInfoCards::withoutBrackets(line) + "\n";
		}
		boost::algorithm::trim(result);
		if(!result.empty())
			return result;

		// 原版没写说明的物件，模组另给一句：键是物件名的文本编号，先按这一种找，再按大类找（如各种守护宝库）
		for(const auto & id : {object->getObjectNameTextID(), LIBRARY->objtypeh->getObjectGroupNameTextID(object->ID)})
			if(const std::string note = "vcmi.inkCard.note." + id; LIBRARY->generaltexth->identifierExists(note))
				return LIBRARY->generaltexth->translate(note);
		return {};
	}

	/// 矿：每天出多少
	static std::string mineText(const CGObjectInstance * object)
	{
		const auto * mine = dynamic_cast<const CGMine *>(object);
		if(!mine || mine->producedResource == GameResID::NONE || mine->isAbandoned())
			return {};
		const bool own = mine->getOwner() == GAME->interface()->playerID;
		return format(own ? "mine.own" : "mine.take", {"{" + MetaString::createFromName(mine->producedResource).toString(&GAME->translator()) + " +" + thousands(static_cast<int>(mine->producedQuantity)) + "}"});
	}

public:
	CInkObjectCard(const Point & position, const CGObjectInstance * object)
		: CInkInfoCard(OBJECT_WIDTH, playerColor(object->getOwner()))
	{
		OBJECT_CONSTRUCTION;
		const CGHeroInstance * hero = GAME->interface()->localState->getCurrentHero();
		const int width = pos.w - 2 * PAD;
		const std::string name = object->getObjectName().toString(&GAME->translator());

		// 来过没有的小签贴着题字右边；放不下就另起一行
		const auto mark = visitedMark(object, hero);
		auto title = addTitle(Point(PAD + 1, 9), name, width);
		int y = 9 + TITLE_HEIGHT;
		if(mark)
		{
			const int markWidth = textWidth("good", mark->first) + 12;
			const int titleRight = PAD + 1 + static_cast<int>(title->getWidth()) + 12;
			const bool beside = titleRight + markWidth <= pos.w - PAD;
			const Rect area(beside ? titleRight : PAD + 1, beside ? 16 : y + 2, markWidth, 15);
			const std::string style = mark->second ? "dim" : "good";
			ColorRGBA border = colorOf(style);
			border.a = 120;
			parts.push_back(std::make_shared<TransparentFilledRectangle>(area, Colors::TRANSPARENCY, border));
			addLabel(style, area.center(), mark->first, 0, ETextAlignment::CENTER);
			if(!beside)
				y += area.h + 4;
		}
		y += 5;

		const std::string produce = mineText(object);
		for(const auto & text : {produce, description(object, hero, name)})
			if(!text.empty())
				y += addText("body", Point(PAD + 1, y), width, text) + PARAGRAPH_GAP;

		// 守军、住着的兵、看得见的好处
		std::vector<std::shared_ptr<CComponent>> components;
		for(const auto & component : hero ? object->getPopupComponents(hero) : object->getPopupComponents(GAME->interface()->playerID))
			components.push_back(std::make_shared<CComponent>(component, CComponent::medium, FONT_TINY));
		if(!components.empty())
		{
			y += PARAGRAPH_GAP;
			y += addComponents(y, components) + PARAGRAPH_GAP;
		}

		// 归属、路程、看守
		y += 2;
		addLine(y);
		y += GAP;
		const bool ownable = object->ID != Obj::PRISON && (object->getOwner().isValidPlayer() || object->asOwnable());
		const std::string travel = travelText(object);
		if(ownable)
			addPair(Point(PAD + 1, y), cardText("owner"), ownerName(object->getOwner()));
		if(!travel.empty())
			addPair(Point(ownable ? pos.w / 2 : PAD + 1, y), cardText("travel"), travel);
		if(ownable || !travel.empty())
			y += SMALL_ROW + 1;
		if(const int height = addGuard(Point(PAD + 1, y), object))
			y += height + PARAGRAPH_GAP;
		finish(y + GAP, position);
	}
};

// ---------------------------------------------------------------- 修士、宗门、驻军

/// 修士卡（照概念图 44c 的“右键修士”）：圆头像、名字、流派与归属；看得清时写四维、灵力，最下面是麾下
class CInkHeroCardPopup final : public CInkInfoCard
{
	void addPortrait(const Point & at, const InfoAboutHero & info)
	{
		const JsonNode & node = layout()["portrait"];
		const int size = static_cast<int>(node["size"].Integer());
		const int face = static_cast<int>(node["face"].Integer());
		if(auto disk = InkHud::Sprite::read(node["disk"]).create(at))
			parts.push_back(disk);
		auto image = InkHud::loadRoundFace(node["faceDir"].String(), info.portraitSource.toHeroType());
		if(!image)
			image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), info.getIconIndex(), 0, EImageBlitMode::COLORKEY);
		parts.push_back(std::make_shared<CCoverImage>(image, Rect(at + Point((size - face) / 2, (size - face) / 2), Point(face, face)), true));
	}

public:
	CInkHeroCardPopup(const Point & position, const CGHeroInstance * hero, const InfoAboutHero & info)
		: CInkInfoCard(PERSON_WIDTH, playerColor(info.owner))
	{
		OBJECT_CONSTRUCTION;
		const Point portraitAt(PAD, 12);
		addPortrait(portraitAt, info);
		const int x = portraitAt.x + static_cast<int>(layout()["portrait"]["size"].Integer()) + 12;
		addTitle(Point(x, 14), info.name.toString(&GAME->translator()), pos.w - x - PAD);

		// 别家修士看不出境界
		std::vector<std::string> facts = {InkHud::heroSchoolText(hero)};
		if(info.details)
			facts.push_back(InkHud::heroRealmText(hero));
		facts.push_back(ownerName(info.owner));
		addLabel("sub", Point(x + 1, 45), boost::algorithm::join(facts, " · "), pos.w - x - PAD);
		int y = portraitAt.y + static_cast<int>(layout()["portrait"]["size"].Integer()) + GAP;

		if(info.details)
		{
			// 四维图标在 PSKIL42 里的帧序同主属性
			constexpr int icon = 24;
			constexpr int step = 66;
			for(int i = 0; i < static_cast<int>(info.details->primskills.size()); ++i)
			{
				const Rect area(PAD + i * step, y, icon, icon);
				parts.push_back(std::make_shared<CInkCardIcon>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("PSKIL42"), i, 0, EImageBlitMode::COLORKEY), area));
				addLabel("stat", Point(area.x + area.w + 7, area.center().y), std::to_string(info.details->primskills[i]), 0, ETextAlignment::CENTERLEFT);
			}
			y += icon + GAP;
			const bool own = hero->getOwner() == GAME->interface()->playerID;
			const int right = addPair(Point(PAD, y), cardText("hero.mana"), std::to_string(info.details->mana) + (own ? " / " + std::to_string(hero->manaLimit()) : std::string()));
			if(own && hero->movementPointsLimit() > 0)
				addPair(Point(std::max(right + 24, PAD + 2 * step), y), cardText("hero.move"), std::to_string(hero->movementPointsRemaining() * 100 / hero->movementPointsLimit()) + "%");
			y += SMALL_ROW + 3;
		}
		addLine(y);
		y += GAP;
		y += addArmy(y, cardText("army.hero"), info.army) + GAP;

		if(const std::string travel = travelText(hero); !travel.empty())
		{
			addPair(Point(PAD, y), cardText("travel"), travel);
			y += SMALL_ROW;
		}
		finish(y + 6, position);
	}
};

/// 宗门卡（照概念图 44c 的“右键宗门”）：上面一条城内画面压着宗门名，下面是灵脉、护山大阵与驻守
class CInkTownCardPopup final : public CInkInfoCard
{
public:
	CInkTownCardPopup(const Point & position, const CGTownInstance * town, const InfoAboutTown & info)
		: CInkInfoCard(PERSON_WIDTH, playerColor(info.owner))
	{
		OBJECT_CONSTRUCTION;
		const Rect banner(0, 0, pos.w, BANNER_HEIGHT);
		const auto & background = info.tType->clientInfo.townBackground;
		if(!background.empty())
			parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(background, EImageBlitMode::OPAQUE), banner, false, 0.4));
		if(auto shade = InkHud::Sprite::read(layout()["bannerShade"]).create())
			parts.push_back(shade);
		addTitle(Point(PAD + 1, BANNER_HEIGHT - 33), info.name.toString(&GAME->translator()), pos.w - 2 * PAD);

		int y = BANNER_HEIGHT + 5;
		std::vector<std::string> facts = {info.tType->faction->getNameTranslated()};
		if(info.details)
			facts.push_back(format("town.hall", {WidgetLayout::chineseNumber(std::max(0, info.details->hallLevel) + 1)}));
		facts.push_back(ownerName(info.owner));
		addLabel("sub", Point(PAD + 1, y), boost::algorithm::join(facts, " · "), pos.w - 2 * PAD);
		y += SMALL_ROW + 5;

		const std::string fort = info.fortLevel > 0 ? format("town.fortLevel", {WidgetLayout::chineseNumber(info.fortLevel)}) : cardText("town.noFort");
		if(info.details)
		{
			addPair(Point(PAD + 1, y), cardText("town.income"), format("town.perDay", {thousands(info.details->goldIncome)}), "price");
			addPair(Point(pos.w / 2, y), cardText("town.fort"), fort);
			y += SMALL_ROW + 1;
			if(const auto * guardian = town->getGarrisonHero())
			{
				addPair(Point(PAD + 1, y), cardText("town.guardian"), GAME->translator().translate(guardian->getNameTextID()));
				y += SMALL_ROW + 1;
			}
		}
		else
		{
			addPair(Point(PAD + 1, y), cardText("town.fort"), fort);
			y += SMALL_ROW + 1;
		}
		y += 2;
		addLine(y);
		y += GAP;
		y += addArmy(y, cardText("army.town"), info.army) + GAP;

		if(const std::string travel = travelText(town); !travel.empty())
		{
			addPair(Point(PAD + 1, y), cardText("travel"), travel);
			y += SMALL_ROW;
		}
		finish(y + 6, position);
	}
};

/// 关隘驻军：名字、归属、驻守、路程
class CInkGarrisonCard final : public CInkInfoCard
{
public:
	CInkGarrisonCard(const Point & position, const CGObjectInstance * garrison, const InfoAboutArmy & info)
		: CInkInfoCard(PERSON_WIDTH, playerColor(info.owner))
	{
		OBJECT_CONSTRUCTION;
		addTitle(Point(PAD + 1, 9), garrison->getObjectName().toString(&GAME->translator()), pos.w - 2 * PAD);
		int y = 9 + TITLE_HEIGHT + 4;
		const int right = addPair(Point(PAD + 1, y), cardText("owner"), ownerName(info.owner));
		if(const std::string travel = travelText(garrison); !travel.empty())
			addPair(Point(std::max(right + 24, pos.w / 2), y), cardText("travel"), travel);
		y += SMALL_ROW + 3;
		addLine(y);
		y += GAP;
		y += addArmy(y, cardText("army.garrison"), info.army);
		finish(y + 14, position);
	}
};
}

// ---------------------------------------------------------------- 卡底与入口

CInkCardPaper::CInkCardPaper(const Point & size, const ColorRGBA & stripeColor)
	: stripe(stripeColor)
{
	OBJECT_CONSTRUCTION;
	const auto & style = CMessage::namedStyle(layoutFile);
	texture = std::make_shared<CFilledTexture>(style.background, Rect(Point(), size));
	texture->setStretch(style.backgroundStretch);
	resize(size);
}

void CInkCardPaper::resize(const Point & size)
{
	pos.w = texture->pos.w = size.x;
	pos.h = texture->pos.h = size.y;
}

void CInkCardPaper::showAll(Canvas & to)
{
	constexpr int stripeHeight = 2;
	CIntObject::showAll(to);
	CMessage::drawInfoWindowBorder(CMessage::namedStyle(layoutFile), PlayerColor(1), to, pos.x, pos.y, pos.w, pos.h);
	if(stripe.a > 0)
		to.drawColor(Rect(pos.x, pos.y - stripeHeight, pos.w, stripeHeight), stripe);
}

bool InkInfoCards::enabled()
{
	return layout().isStruct();
}

std::string InkInfoCards::withoutBrackets(const std::string & line)
{
	static const std::string open = "（";
	static const std::string close = "）";
	if(boost::algorithm::starts_with(line, open) && boost::algorithm::ends_with(line, close))
		return line.substr(open.size(), line.size() - open.size() - close.size());
	return line;
}

ColorRGBA InkInfoCards::frameColor()
{
	return WidgetLayout::color(layout()["frame"], Colors::YELLOW);
}

std::shared_ptr<const MinimapStyle> InkInfoCards::minimapStyle()
{
	return MinimapStyle::fromJson(layout()["minimap"]);
}

std::shared_ptr<CLabel> InkInfoCards::label(const std::string & style, const Point & at, const std::string & text, ETextAlignment alignment, int maxWidth)
{
	return std::make_shared<CLabel>(at.x, at.y, fontOf(style), alignment, colorOf(style), text, maxWidth);
}

std::shared_ptr<WindowBase> InkInfoCards::forText(const Point & position, const std::string & text, const std::vector<std::shared_ptr<CComponent>> & components)
{
	if(components.size() == 1 && components.front()->data.type == ComponentType::ARTIFACT)
		return std::make_shared<CInkArtifactCard>(position, components.front()->data.subType.as<ArtifactID>().toArtifact(), components.front()->loadPicture(), text, nullptr);
	// 宗门建筑的图标还是原版的，只写字；正文没有题字时用建筑名
	NoteText note = splitNote(text);
	std::vector<std::shared_ptr<CComponent>> shown;
	for(const auto & component : components)
	{
		if(component->data.type != ComponentType::BUILDING)
			shown.push_back(component);
		else if(note.title.empty())
			note.title = component->getSubtitle();
	}
	return std::make_shared<CInkNoteCard>(position, note, shown);
}

std::shared_ptr<WindowBase> InkInfoCards::forObject(const Point & position, const CGObjectInstance * object)
{
	const auto & cb = *GAME->interface()->cb;
	const auto * selected = GAME->interface()->localState->getCurrentArmy(); // 修士的观气能力决定看得多清
	switch(object->ID.toEnum())
	{
		case Obj::MONSTER:
			return std::make_shared<CInkCreatureCard>(position, dynamic_cast<const CGCreature *>(object));
		case Obj::HERO:
		{
			InfoAboutHero info;
			cb.getHeroInfo(object, info, selected);
			return std::make_shared<CInkHeroCardPopup>(position, dynamic_cast<const CGHeroInstance *>(object), info);
		}
		case Obj::TOWN:
		{
			InfoAboutTown info;
			cb.getTownInfo(object, info, selected);
			return std::make_shared<CInkTownCardPopup>(position, dynamic_cast<const CGTownInstance *>(object), info);
		}
		case Obj::GARRISON:
		case Obj::GARRISON2:
		{
			InfoAboutTown info;
			cb.getTownInfo(object, info);
			return std::make_shared<CInkGarrisonCard>(position, object, info);
		}
		case Obj::RESOURCE:
			return std::make_shared<CInkResourceCard>(position, dynamic_cast<const CGResource *>(object));
		case Obj::ARTIFACT:
		{
			const auto * artifact = dynamic_cast<const CGArtifact *>(object)->getArtifactType().toArtifact();
			auto picture = ENGINE->renderHandler().loadImage(AnimationPath::builtin("ARTIFACT"), artifact->getIconIndex(), 0, EImageBlitMode::COLORKEY);
			return std::make_shared<CInkArtifactCard>(position, artifact, picture, artifact->getDescriptionTranslated(), object);
		}
		case Obj::MONOLITH_ONE_WAY_ENTRANCE:
		case Obj::MONOLITH_ONE_WAY_EXIT:
		case Obj::MONOLITH_TWO_WAY:
		case Obj::SUBTERRANEAN_GATE:
		case Obj::WHIRLPOOL:
		case Obj::KEYMASTER:
		case Obj::BORDERGUARD:
		case Obj::BORDER_GATE:
		case Obj::OBELISK:
			return nullptr;
		default:
			if(object->isVisitable())
				return std::make_shared<CInkObjectCard>(position, object);
			return forText(position, object->getPopupText(GAME->interface()->playerID).toString(&GAME->translator()), {});
	}
}
