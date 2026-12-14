/*
 * InkSaveInfo.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkSaveInfo.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../PlayerLocalState.h"
#include "../adventureMap/InkHud.h"
#include "render/IScreenHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/StartInfo.h"
#include "../../lib/VCMIDirs.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/callback/Calendar.h"
#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/filesystem/SavegamePath.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

#include <vstd/DateUtils.h>

namespace
{
constexpr const char * SIDECAR_SUFFIX = ".ink.json";
constexpr const char * LIVE_PREFIX = "_inklive";

/// "Saves/<目录>/<名>" → 存档目录下的 <目录>/<名>（不带扩展名）
boost::filesystem::path diskBase(const std::string & savePath)
{
	std::string relative = savePath;
	if(boost::algorithm::istarts_with(relative, "Saves/"))
		relative = relative.substr(6);
	return VCMIDirs::get().userSavePath() / relative;
}

/// 列表里一份存档对应的磁盘文件（不带扩展名）
std::optional<boost::filesystem::path> resolvedBase(const std::string & fileURI)
{
	const auto name = CResourceHandler::get()->getResourceName(ResourcePath(fileURI, EResType::SAVEGAME));
	if(!name)
		return std::nullopt;
	boost::filesystem::path base = *name;
	base.replace_extension();
	return base;
}

boost::filesystem::path sidecarOf(const boost::filesystem::path & base)
{
	return base.parent_path() / (base.filename().string() + SIDECAR_SUFFIX);
}

JsonNode readSidecarFile(const boost::filesystem::path & file)
{
	boost::system::error_code ec;
	if(!boost::filesystem::exists(file, ec))
		return JsonNode();
	std::ifstream stream(file.string(), std::ios::binary);
	const std::string data((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	try
	{
		return JsonNode(reinterpret_cast<const std::byte *>(data.data()), data.size(), file.string());
	}
	catch(const std::exception & e)
	{
		logGlobal->warn("Broken save sidecar %s: %s", file.string(), e.what());
		return JsonNode();
	}
}

void removeQuietly(const boost::filesystem::path & file)
{
	boost::system::error_code ec;
	boost::filesystem::remove(file, ec);
}

/// 删一份旁注连同它记下的缩略图
void removeSidecar(const boost::filesystem::path & base)
{
	const auto sidecar = sidecarOf(base);
	const JsonNode meta = readSidecarFile(sidecar);
	if(meta["thumb"].isString() && !meta["thumb"].String().empty())
		removeQuietly(base.parent_path() / meta["thumb"].String());
	removeQuietly(sidecar);
}

std::string translated(const std::string & key)
{
	return LIBRARY->generaltexth->translate("vcmi.inkSave." + key);
}
}

JsonNode InkSaveInfo::describeCurrentGame()
{
	JsonNode meta;
	CPlayerInterface * player = GAME->interface();
	if(!player || !player->cb)
		return meta;
	const auto & cb = player->cb;

	const auto & heroes = player->localState->getWanderingHeroes();
	const CGHeroInstance * hero = player->localState->getCurrentHero();
	if(!hero && !heroes.empty())
		hero = heroes.front();
	if(hero)
	{
		JsonNode & node = meta["hero"];
		node["type"].String() = HeroTypeID::encode(hero->getHeroTypeID().getNum());
		node["name"].String() = GAME->translator().translate(hero->getNameTextID());
		node["level"].Integer() = hero->level;
		node["school"].String() = InkHud::heroSchoolText(hero);
		node["realm"].String() = InkHud::heroRealmText(hero);
	}

	const auto & towns = player->localState->getOwnedTowns();
	if(!towns.empty())
		meta["town"].String() = GAME->translator().translate(towns.front()->getNameTextID());

	const auto calendar = cb->getCalendar();
	meta["date"]["day"].Integer() = calendar.getCurrentDay();
	meta["date"]["month"].Integer() = calendar.getMonth();
	meta["date"]["week"].Integer() = calendar.getWeek();
	meta["date"]["dayOfWeek"].Integer() = calendar.getDayOfWeek();

	meta["towns"].Integer() = static_cast<int64_t>(towns.size());
	meta["heroes"].Integer() = static_cast<int64_t>(heroes.size());
	meta["heroesMax"].Integer() = LIBRARY->engineSettings()->getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP);
	meta["gold"].Integer() = cb->getResourceAmount(EGameResID::GOLD);

	meta["lost"].setType(JsonNode::JsonType::DATA_VECTOR);
	for(const auto & [color, settings] : cb->getStartInfo()->playerInfos)
		if(cb->getPlayerStatus(color, false) == EPlayerStatus::LOSER)
			meta["lost"].Vector().push_back(JsonNode(static_cast<int64_t>(color.getNum())));

	return meta;
}

std::string InkSaveInfo::captureLiveThumbnail()
{
	const std::string name = std::string(LIVE_PREFIX) + std::to_string(std::time(nullptr));
	const auto file = VCMIDirs::get().userSavePath() / (name + ".png");
	if(!ENGINE->screenHandler().exportMapView(file, Point(THUMB_WIDTH, THUMB_HEIGHT)))
		return {};
	return "Saves/" + name;
}

void InkSaveInfo::discardLiveThumbnail(const std::string & live)
{
	if(!live.empty())
		removeQuietly(diskBase(live).string() + ".png");
}

void InkSaveInfo::write(const std::string & savePath, const std::string & liveThumbnail, JsonNode meta)
{
	if(meta.isNull())
		meta = describeCurrentGame();

	const auto base = diskBase(savePath);
	boost::system::error_code ec;
	boost::filesystem::create_directories(base.parent_path(), ec);
	removeSidecar(base); // 覆盖存档时连旧缩略图一起换掉

	const std::string thumbName = base.filename().string() + ".ink" + std::to_string(std::time(nullptr)) + ".png";
	const auto thumbFile = base.parent_path() / thumbName;
	bool haveThumb = false;
	if(!liveThumbnail.empty())
	{
		const boost::filesystem::path live = diskBase(liveThumbnail).string() + ".png";
		boost::filesystem::rename(live, thumbFile, ec);
		if(ec)
		{
			boost::filesystem::copy_file(live, thumbFile, boost::filesystem::copy_options::overwrite_existing, ec);
			removeQuietly(live);
		}
		haveThumb = !ec;
	}
	else
		haveThumb = ENGINE->screenHandler().exportMapView(thumbFile, Point(THUMB_WIDTH, THUMB_HEIGHT));

	if(haveThumb)
		meta["thumb"].String() = thumbName;
	else if(meta.isStruct())
		meta.Struct().erase("thumb");

	std::ofstream stream(sidecarOf(base).string(), std::ios::binary | std::ios::trunc);
	stream << meta.toString();
}

JsonNode InkSaveInfo::read(const std::string & fileURI)
{
	const auto base = resolvedBase(fileURI);
	return base ? readSidecarFile(sidecarOf(*base)) : JsonNode();
}

ImagePath InkSaveInfo::thumbnail(const std::string & fileURI, const JsonNode & meta)
{
	if(!meta["thumb"].isString() || meta["thumb"].String().empty())
		return ImagePath();
	std::string thumb = meta["thumb"].String();
	if(boost::algorithm::iends_with(thumb, ".png"))
		thumb.resize(thumb.size() - 4);
	const auto slash = fileURI.find_last_of('/');
	const ImagePath path = ImagePath::builtin((slash == std::string::npos ? std::string() : fileURI.substr(0, slash + 1)) + thumb);
	return CResourceHandler::get()->existsResource(path) ? path : ImagePath();
}

void InkSaveInfo::remove(const std::string & fileURI)
{
	if(const auto base = resolvedBase(fileURI))
		removeSidecar(*base);
}

void InkSaveInfo::pruneOrphans()
{
	const auto root = VCMIDirs::get().userSavePath();
	boost::system::error_code ec;
	if(!boost::filesystem::is_directory(root, ec))
		return;

	std::vector<boost::filesystem::path> orphans;
	std::vector<boost::filesystem::path> live;
	for(boost::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
	{
		const std::string name = it->path().filename().string();
		if(boost::algorithm::ends_with(name, SIDECAR_SUFFIX))
		{
			const auto base = it->path().parent_path() / name.substr(0, name.size() - std::strlen(SIDECAR_SUFFIX));
			if(!boost::filesystem::exists(base.string() + ".vsgm1"))
				orphans.push_back(base);
		}
		else if(boost::algorithm::starts_with(name, LIVE_PREFIX) && it->path().parent_path() == root)
			live.push_back(it->path());
	}
	for(const auto & base : orphans)
		removeSidecar(base);
	for(const auto & file : live)
		removeQuietly(file);
}

bool InkSaveInfo::isAutosave(const std::string & fileURI)
{
	return SavegamePath::isAutosaveName(fileURI);
}

std::string InkSaveInfo::fileStem(const std::string & fileURI)
{
	const auto slash = fileURI.find_last_of("/\\");
	return slash == std::string::npos ? fileURI : fileURI.substr(slash + 1);
}

std::string InkSaveInfo::dateText(const std::string & fileURI, const JsonNode & meta)
{
	int month = 0;
	int week = 0;
	int day = 0;
	if(meta["date"].isStruct())
	{
		month = static_cast<int>(meta["date"]["month"].Integer());
		week = static_cast<int>(meta["date"]["week"].Integer());
		day = static_cast<int>(meta["date"]["dayOfWeek"].Integer());
	}
	else if(isAutosave(fileURI))
	{
		// Autosave-<月><周><日>：周、日各一位，前面都是月
		const std::string digits = fileStem(fileURI).substr(std::string("Autosave-").size());
		if(digits.size() >= 3 && std::ranges::all_of(digits, [](unsigned char c){ return std::isdigit(c); }))
		{
			month = std::stoi(digits.substr(0, digits.size() - 2));
			week = digits[digits.size() - 2] - '0';
			day = digits.back() - '0';
		}
	}
	if(month <= 0)
		return {};
	MetaString text = MetaString::createFromTextID("vcmi.inkSave.date");
	text.replaceNumber(month);
	text.replaceNumber(week);
	text.replaceNumber(day);
	return text.toString(&GAME->translator());
}

std::string InkSaveInfo::writeTimeText(std::time_t when)
{
	if(when <= 0)
		return {};
	const std::string dayOfWrite = vstd::getFormattedDateTime(when, "%Y-%m-%d");
	const std::time_t now = std::time(nullptr);
	const std::string clock = vstd::getFormattedDateTime(when, "%H:%M");
	if(dayOfWrite == vstd::getFormattedDateTime(now, "%Y-%m-%d"))
		return translated("today") + " " + clock;
	if(dayOfWrite == vstd::getFormattedDateTime(now - 86400, "%Y-%m-%d"))
		return translated("yesterday") + " " + clock;
	return vstd::getFormattedDateTime(when, "%m-%d %H:%M");
}
