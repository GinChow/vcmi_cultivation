/*
 * CFaction.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CFaction.h"

#include "CTown.h"
#include "SectTownIcons.h"

#include "../../GameLibrary.h"
#include "../../filesystem/Filesystem.h"
#include "../../mapObjectConstructors/AObjectTypeHandler.h"
#include "../../mapObjectConstructors/CObjectClassesHandler.h"
#include "../../mapObjects/CGTownInstance.h"
#include "../../mapObjects/ObjectTemplate.h"
#include "../../texts/CGeneralTextHandler.h"

CFaction::CFaction() = default;
CFaction::~CFaction() = default;

int32_t CFaction::getIndex() const
{
	return index.getNum();
}

int32_t CFaction::getIconIndex() const
{
	return index.getNum(); //???
}

std::string CFaction::getJsonKey() const
{
	return modScope + ':' + identifier;
}

std::string CFaction::getModScope() const
{
	return modScope;
}

void CFaction::registerIcons(const IconRegistar & cb) const
{
	if(town)
	{
		auto & info = town->clientInfo;
		cb(info.icons[0][0], 0, "ITPT", info.iconLarge[0][0]);
		cb(info.icons[0][1], 0, "ITPT", info.iconLarge[0][1]);
		cb(info.icons[1][0], 0, "ITPT", info.iconLarge[1][0]);
		cb(info.icons[1][1], 0, "ITPT", info.iconLarge[1][1]);

		cb(info.icons[0][0] + 2, 0, "ITPA", info.iconSmall[0][0]);
		cb(info.icons[0][1] + 2, 0, "ITPA", info.iconSmall[0][1]);
		cb(info.icons[1][0] + 2, 0, "ITPA", info.iconSmall[1][0]);
		cb(info.icons[1][1] + 2, 0, "ITPA", info.iconSmall[1][1]);

		cb(index.getNum(), 1, "CPRSMALL", info.towerIconSmall);
		cb(index.getNum(), 1, "TWCRPORT", info.towerIconLarge);

		SectTownIcons::registerIcons(*this, cb);
	}
}

namespace
{
	constexpr int SECT_ICON_FIRST_FRAME = 400;
	constexpr int SECT_ICON_FACTION_FRAMES = 100;   // 每个阵营留 100 帧，够 50 个外观
	const char * const SECT_ICON_STATE[2] = {"normal", "built"};

	/// 阵营原来的城镇图标所在目录（带末尾斜杠）；没配图标就是空
	std::string sectIconDir(const CFaction & faction)
	{
		const std::string & large = faction.town->clientInfo.iconLarge[0][0];
		const auto slash = large.rfind('/');
		return slash == std::string::npos ? std::string() : large.substr(0, slash + 1);
	}

	/// 不带扩展名的图标路径（登记时再加 .png，和阵营配置里的写法一致）
	std::string sectIconFile(const std::string & dir, const std::string & appearance, int built, bool large)
	{
		return dir + "icon-" + appearance + "-" + SECT_ICON_STATE[built] + (large ? "-large" : "-small");
	}

	/// 这个阵营里有专门图标的宗门外观，按名字排序；下标决定帧号
	std::vector<std::string> sectIconAppearances(const CFaction & faction)
	{
		std::vector<std::string> names;
		if(!faction.town)
			return names;
		const std::string dir = sectIconDir(faction);
		if(dir.empty())
			return names;
		for(const auto & templ : LIBRARY->objtypeh->getHandlerFor(Obj::TOWN, faction.getIndex())->getTemplates())
		{
			const std::string & name = templ->stringID;
			if(!boost::starts_with(name, "sect-") || vstd::contains(names, name))
				continue;
			bool complete = true;
			for(int built = 0; built < 2; ++built)
				for(bool large : {true, false})
					complete = complete && CResourceHandler::get()->existsResource(ImagePath::builtin(sectIconFile(dir, name, built, large)).addPrefix("SPRITES/"));
			if(complete)
				names.push_back(name);
		}
		std::sort(names.begin(), names.end());
		if(names.size() > SECT_ICON_FACTION_FRAMES / 2)
			names.resize(SECT_ICON_FACTION_FRAMES / 2);
		return names;
	}

	int sectIconFrame(const CFaction & faction, size_t appearance, bool built)
	{
		return SECT_ICON_FIRST_FRAME + faction.getIndex() * SECT_ICON_FACTION_FRAMES + static_cast<int>(appearance) * 2 + (built ? 1 : 0);
	}
}

void SectTownIcons::registerIcons(const CFaction & faction, const Entity::IconRegistar & cb)
{
	const auto names = sectIconAppearances(faction);
	if(names.empty())
		return;
	const std::string dir = sectIconDir(faction);
	for(size_t i = 0; i < names.size(); ++i)
		for(int built = 0; built < 2; ++built)
		{
			const int frame = sectIconFrame(faction, i, built);
			cb(frame, 0, "ITPT", sectIconFile(dir, names[i], built, true) + ".png");
			cb(frame + 2, 0, "ITPA", sectIconFile(dir, names[i], built, false) + ".png");
		}
}

int SectTownIcons::frame(const CGTownInstance * town, bool built)
{
	const CTown * townType = town->getTown();
	if(town->appearance && townType->faction && boost::starts_with(town->appearance->stringID, "sect-"))
	{
		const auto names = sectIconAppearances(*townType->faction);
		const auto found = std::find(names.begin(), names.end(), town->appearance->stringID);
		if(found != names.end())
			return sectIconFrame(*townType->faction, found - names.begin(), built);
	}
	return townType->clientInfo.icons[town->hasFort()][built];
}

std::string CFaction::getNameTranslated() const
{
	return LIBRARY->generaltexth->translate(getNameTextID());
}

std::string CFaction::getNameTextID() const
{
	return TextIdentifier("faction", modScope, identifier, "name").get();
}

std::string CFaction::getDescriptionTranslated() const
{
	return LIBRARY->generaltexth->translate(getDescriptionTextID());
}

std::string CFaction::getDescriptionTextID() const
{
	return TextIdentifier("faction", modScope, identifier, "description").get();
}

FactionID CFaction::getId() const
{
	return FactionID(index);
}

FactionID CFaction::getFactionID() const
{
	return FactionID(index);
}

bool CFaction::hasTown() const
{
	return town != nullptr;
}

EAlignment CFaction::getAlignment() const
{
	return alignment;
}

BoatId CFaction::getBoatType() const
{
	return boatType;
}

bool CFaction::isNativeTerrain(TerrainId terrain) const
{
	return vstd::contains(nativeTerrains, terrain);
}
