/*
 * InkSaveWidgets.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkSaveWidgets.h"

#include "InkSaveInfo.h"

#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/InkHud.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/mapping/CMapInfo.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

namespace
{
std::string inkText(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkSave." + key);
}

std::string format(const std::string & key, const std::vector<std::string> & values)
{
	MetaString text = MetaString::createFromTextID("vcmi.inkSave." + key);
	for(const auto & value : values)
		text.replaceRawString(value);
	return text.toString(&GAME->translator());
}

/// 存档里由人操控的那家的开局修士类型
const CHero * humanHeroType(const StartInfo * startInfo)
{
	if(!startInfo)
		return nullptr;
	for(const auto & [color, player] : startInfo->playerInfos)
		if(player.isControlledByHuman() && player.hero.hasValue())
			return player.hero.toHeroType();
	return nullptr;
}

/// 旁注里的修士类型，没有时取开局设置里人操控那家的
const CHero * leaderType(const JsonNode & meta, const StartInfo * startInfo)
{
	if(meta["hero"]["type"].isString())
	{
		const auto id = HeroTypeID::decode(meta["hero"]["type"].String());
		if(id >= 0)
			return HeroTypeID(id).toHeroType();
	}
	return humanHeroType(startInfo);
}

/// “沈砚秋 · 七级”：旁注没有时只写开局修士名
std::string heroLine(const JsonNode & meta, const StartInfo * startInfo)
{
	if(meta["hero"].isStruct())
		return format("heroLine", {meta["hero"]["name"].String(), WidgetLayout::chineseNumber(static_cast<int>(meta["hero"]["level"].Integer()))});
	return InkSave::humanHeroName(startInfo);
}

std::string mapSizeName(const CMapHeader & header)
{
	switch(header.width)
	{
	case 36: return inkText("size.small");
	case 72: return inkText("size.medium");
	case 108: return inkText("size.large");
	case 144: return inkText("size.xlarge");
	default: return inkText("size.custom");
	}
}

/// 千位逗号
std::string grouped(int64_t value)
{
	std::string text = std::to_string(value);
	for(int i = static_cast<int>(text.size()) - 3; i > (value < 0 ? 1 : 0); i -= 3)
		text.insert(i, ",");
	return text;
}

/// 圆头像：垫底圆 + 圆脸（没有圆图时把大头像裁圆）
void addFace(std::vector<std::shared_ptr<CIntObject>> & parts, const JsonNode & node, const CHero * type, const Point & at)
{
	const int size = static_cast<int>(node["size"].Integer());
	if(node["under"].isString())
	{
		auto under = std::make_shared<CPicture>(ImagePath::fromJson(node["under"]), at);
		under->scaleTo(Point(size, size));
		parts.push_back(under);
	}
	if(!type)
		return;
	if(auto round = InkHud::loadRoundFace(node["faceDir"].String(), type))
	{
		const int inset = size * 9 / 100;
		parts.push_back(std::make_shared<CCoverImage>(round, Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2))));
	}
	else if(auto portrait = ENGINE->renderHandler().loadImage(AnimationPath::builtin("PortraitsLarge"), type->imageIndex, 0, EImageBlitMode::COLORKEY))
	{
		const int inset = size * 9 / 100;
		parts.push_back(std::make_shared<CCoverImage>(portrait, Rect(at + Point(inset, inset), Point(size - inset * 2, size - inset * 2)), true));
	}
}
}

std::string InkSave::saveLabel(const CMapInfo & info)
{
	std::string stem = InkSaveInfo::fileStem(info.originalFileURI.empty() ? info.fileURI : info.originalFileURI);
	if(InkSaveInfo::isAutosave(info.fileURI))
		return {};
	// 默认存档名是“舆图名 · 时日”：舆图名已经写在标题上，签上只留后半截
	const std::string mapName = info.getNameTranslated(&GAME->translator());
	if(stem == mapName)
		return {};
	if(boost::algorithm::starts_with(stem, mapName))
	{
		std::string rest = stem.substr(mapName.size());
		boost::algorithm::trim_left_if(rest, boost::algorithm::is_any_of(" ·-_"));
		if(!rest.empty())
			return rest;
	}
	return stem;
}

std::string InkSave::humanHeroName(const StartInfo * startInfo)
{
	const CHero * type = humanHeroType(startInfo);
	return type ? type->getNameTranslated() : std::string();
}

std::shared_ptr<CIntObject> InkSave::createThumbnail(const std::string & fileURI, const JsonNode & meta, const JsonNode & fallback, const Rect & target)
{
	const ImagePath thumb = InkSaveInfo::thumbnail(fileURI, meta);
	ImagePath path = thumb.empty() ? ImagePath::fromJson(fallback) : thumb;
	if(path.empty())
		return nullptr;
	auto image = ENGINE->renderHandler().loadImage(path, EImageBlitMode::OPAQUE);
	return image ? std::make_shared<CCoverImage>(image, target) : nullptr;
}

InkSaveRow::InkSaveRow(const JsonNode & layout, const Point & position)
	: CIntObject(0, position)
	, layout(layout)
{
	pos.w = static_cast<int>(layout["w"].Integer());
	pos.h = static_cast<int>(layout["h"].Integer());
}

void InkSaveRow::addTag(const std::string & text, const JsonNode & style, int x)
{
	// 胶囊签：左右两头的圆角图 + 中间按字宽拉伸的一段 + 字
	const auto font = WidgetLayout::font(layout["tag"]["font"], FONT_TINY);
	const int padding = static_cast<int>(layout["tag"]["padding"].Integer());
	const int y = static_cast<int>(layout["tag"]["y"].Integer());
	const int textWidth = static_cast<int>(ENGINE->renderHandler().loadFont(font)->getStringWidth(text));
	auto left = std::make_shared<CPicture>(ImagePath::fromJson(style["left"]), Point(x, y));
	const int cap = left->pos.w;
	auto middle = std::make_shared<CPicture>(ImagePath::fromJson(style["middle"]), Point(x + cap, y));
	middle->scaleTo(Point(std::max(1, textWidth + padding * 2 - cap * 2), middle->pos.h));
	auto right = std::make_shared<CPicture>(ImagePath::fromJson(style["right"]), Point(x + textWidth + padding * 2 - cap, y));
	parts.push_back(left);
	parts.push_back(middle);
	parts.push_back(right);
	parts.push_back(std::make_shared<CLabel>(x + padding + textWidth / 2, y + left->pos.h / 2, font, ETextAlignment::CENTER,
		WidgetLayout::color(style["color"], Colors::WHITE), text));
}

void InkSaveRow::update(const CMapInfo * info, const JsonNode & meta, bool selected)
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	if(!info || !info->mapHeader)
	{
		redraw();
		return;
	}

	const JsonNode & background = layout[selected ? "selected" : "background"];
	if(background.isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(background), Point(0, 0)));

	const StartInfo * startInfo = info->scenarioOptionsOfSave.get();
	const JsonNode & thumb = layout["thumb"];
	if(auto picture = InkSave::createThumbnail(info->fileURI, meta, thumb["fallback"], WidgetLayout::rect(thumb, Rect())))
		parts.push_back(picture);
	if(thumb["frame"]["image"].isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(thumb["frame"]["image"]), WidgetLayout::point(thumb["frame"], Point())));

	addFace(parts, layout["face"], leaderType(meta, startInfo), WidgetLayout::point(layout["face"], Point()));

	const JsonNode & titleNode = layout["title"];
	auto title = WidgetLayout::label(titleNode, Point(), FONT_MEDIUM, ETextAlignment::TOPLEFT,
		WidgetLayout::color(titleNode[selected ? "selectedColor" : "color"], Colors::WHITE), info->getNameTranslated(&GAME->translator()));
	parts.push_back(title);

	// 标签：自动存档用青色签；手动存档名和舆图名不同时用金色签写存档名
	const int tagX = title->pos.x - pos.x + static_cast<int>(title->getWidth()) + static_cast<int>(layout["tag"]["gap"].Integer());
	if(InkSaveInfo::isAutosave(info->fileURI))
		addTag(inkText("tag.autosave"), layout["tag"]["auto"], tagX);
	else if(const std::string name = InkSave::saveLabel(*info); !name.empty())
		addTag(name, layout["tag"]["named"], tagX);

	std::vector<std::string> lineParts;
	if(const std::string hero = heroLine(meta, startInfo); !hero.empty())
		lineParts.push_back(hero);
	if(const std::string date = InkSaveInfo::dateText(info->fileURI, meta); !date.empty())
		lineParts.push_back(date);
	parts.push_back(WidgetLayout::label(layout["line"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE,
		boost::algorithm::join(lineParts, inkText("separator"))));

	parts.push_back(WidgetLayout::label(layout["time"], Point(), FONT_TINY, ETextAlignment::TOPRIGHT, Colors::WHITE,
		InkSaveInfo::writeTimeText(info->lastWrite)));
	redraw();
}

InkSaveDetail::InkSaveDetail(const JsonNode & layout)
	: CIntObject(0)
	, layout(layout)
{
}

void InkSaveDetail::show(const CMapInfo * info, const JsonNode & meta, const StartInfo * startInfo, const std::string & note)
{
	OBJECT_CONSTRUCTION;
	parts.clear();
	if(!info || !info->mapHeader)
	{
		redraw();
		return;
	}
	const CMapHeader & header = *info->mapHeader;

	const JsonNode & preview = layout["preview"];
	if(auto picture = InkSave::createThumbnail(info->fileURI, meta, preview["fallback"], WidgetLayout::rect(preview, Rect())))
		parts.push_back(picture);
	if(preview["frame"]["image"].isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(preview["frame"]["image"]), WidgetLayout::point(preview["frame"], Point())));

	parts.push_back(WidgetLayout::label(layout["name"], Point(), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE,
		info->getNameTranslated(&GAME->translator()), static_cast<int>(layout["name"]["maxWidth"].Integer())));

	int players = 0;
	for(const auto & player : header.players)
		if(player.canHumanPlay || player.canComputerPlay)
			++players;
	const int difficulty = startInfo ? std::clamp<int>(startInfo->difficulty, 0, 4) : 1;
	parts.push_back(WidgetLayout::label(layout["meta"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE,
		format("meta", {mapSizeName(header), std::to_string(header.width), std::to_string(header.height), std::to_string(players),
			inkText("difficulty." + std::to_string(difficulty))})));

	// 四行：执掌、时日、宗门、灵石（没有旁注的旧存档只写得出执掌和自动存档的时日）
	const std::string none = inkText("none");
	std::string leader = InkSave::humanHeroName(startInfo);
	if(meta["hero"].isStruct())
	{
		leader = format("heroLine", {meta["hero"]["name"].String(), WidgetLayout::chineseNumber(static_cast<int>(meta["hero"]["level"].Integer()))});
		if(meta["town"].isString())
			leader += inkText("separatorShort") + meta["town"].String();
	}
	const std::string date = InkSaveInfo::dateText(info->fileURI, meta);
	const std::string towns = meta["towns"].isNumber()
		? format("towns", {std::to_string(meta["towns"].Integer()), std::to_string(meta["heroes"].Integer()), std::to_string(meta["heroesMax"].Integer())})
		: none;
	const std::string gold = meta["gold"].isNumber() ? grouped(meta["gold"].Integer()) : none;
	const std::array<std::string, 4> values = {leader.empty() ? none : leader, date.empty() ? none : date, towns, gold};
	const JsonNode & rows = layout["rows"];
	for(size_t i = 0; i < values.size(); ++i)
		parts.push_back(std::make_shared<CLabel>(static_cast<int>(rows["x"].Integer()), static_cast<int>(rows["y"].Vector().at(i).Integer()),
			WidgetLayout::font(rows["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(rows["color"], Colors::WHITE), values[i]));

	// 各家：开局修士圆头像 + 玩家色条，出局的压“败”
	if(startInfo)
	{
		const JsonNode & playersNode = layout["players"];
		const Point origin = WidgetLayout::point(playersNode, Point());
		// 人多时头像挤着排（叠成一串），总宽不出右栏
		const int count = static_cast<int>(startInfo->playerInfos.size());
		int step = static_cast<int>(playersNode["step"].Integer());
		if(count > 1)
			step = std::min(step, static_cast<int>(playersNode["span"].Integer()) / (count - 1));
		int index = 0;
		for(const auto & [color, player] : startInfo->playerInfos)
		{
			const Point at = origin + Point(step * index++, 0);
			addFace(parts, playersNode, player.hero.hasValue() ? player.hero.toHeroType() : nullptr, at);
			const auto & bars = playersNode["bars"]["images"].Vector();
			if(color.getNum() < static_cast<int>(bars.size()))
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(bars[color.getNum()]), at + WidgetLayout::point(playersNode["bars"], Point())));
			const bool lost = std::ranges::any_of(meta["lost"].Vector(), [&color](const JsonNode & n){ return n.Integer() == color.getNum(); });
			if(lost && playersNode["lost"]["image"].isString())
				parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(playersNode["lost"]["image"]), at + WidgetLayout::point(playersNode["lost"], Point())));
		}
	}

	const JsonNode & noteNode = layout["note"];
	parts.push_back(std::make_shared<CMultiLineLabel>(WidgetLayout::rect(noteNode, Rect()), WidgetLayout::font(noteNode["font"], FONT_TINY),
		ETextAlignment::TOPLEFT, WidgetLayout::color(noteNode["color"], Colors::WHITE), note));
	redraw();
}
