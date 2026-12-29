/*
 * MapFactionMarks.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "MapFactionMarks.h"

#include "../GameEngine.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"

#include "../../lib/filesystem/Filesystem.h"
#include "../../lib/json/JsonNode.h"

#include <numbers>

static Point pointOf(const JsonNode & node)
{
	return Point(node[0].Integer(), node[1].Integer());
}

MapFactionMarks::MapFactionMarks()
{
	const JsonPath path = JsonPath::builtin("config/mapMarks");
	if(!CResourceHandler::get()->existsResource(path))
		return;

	const JsonNode config(path);
	const JsonNode & token = config["heroToken"];
	tokenPath = token["image"].String();
	tokenReliefPath = token["relief"].String();
	liftAmount = static_cast<float>(token["lift"].Float());
	liftPeriod = std::max(0.1f, static_cast<float>(token["period"].Float()));

	const JsonNode & banner = config["banner"];
	bannerPath = banner["name"].String();
	bannerFoot = pointOf(banner["foot"]);
	for(const auto & [name, places] : banner["posts"].Struct())
		for(const JsonNode & place : places.Vector())
			posts[boost::to_upper_copy(name)].push_back(pointOf(place));
}

std::shared_ptr<IImage> MapFactionMarks::heroToken(const PlayerColor & player)
{
	if(tokenPath.empty() || !player.isValidPlayer())
		return nullptr;

	std::shared_ptr<IImage> & token = tokens[player.getNum()];
	if(!token)
		token = ENGINE->renderHandler().loadImage(ImagePath::builtin(tokenPath + std::to_string(player.getNum())), EImageBlitMode::SIMPLE);
	return token;
}

std::shared_ptr<IImage> MapFactionMarks::heroTokenRelief()
{
	if(!tokenRelief && !tokenReliefPath.empty())
		tokenRelief = ENGINE->renderHandler().loadImage(ImagePath::builtin(tokenReliefPath), EImageBlitMode::SIMPLE);
	return tokenRelief;
}

float MapFactionMarks::heroTokenLift(uint32_t clock, uint32_t seed) const
{
	// 几位修士站在一起时不要同起同落（黄金分割，相邻编号差得最远）
	const double turns = clock / 1000.0 / liftPeriod + seed * 0.6180339887;
	return liftAmount * static_cast<float>(std::sin(2.0 * std::numbers::pi * (turns - std::floor(turns))));
}

const std::vector<Point> & MapFactionMarks::bannerPosts(const std::string & animationName) const
{
	static const std::vector<Point> none;
	const auto it = posts.find(animationName);
	return it != posts.end() ? it->second : none;
}

uint32_t MapFactionMarks::bannerSeed(uint32_t seed, size_t index)
{
	return seed * 2 + static_cast<uint32_t>(index);
}

MapFactionMarks::Banner & MapFactionMarks::bannerOf(const PlayerColor & player)
{
	Banner & banner = banners[player.getNum()];
	if(!banner.loaded)
	{
		const std::string name = bannerPath + std::to_string(player.getNum());
		banner.rig = MapObjectRig::load(name);
		banner.still = ENGINE->renderHandler().loadAnimation(AnimationPath::builtin("SPRITES/" + name + "_RIG"), EImageBlitMode::SIMPLE)->getImage(0, 0);
		banner.loaded = true;
	}
	return banner;
}

void MapFactionMarks::drawBanners(Canvas & target, const Rect & area, const std::vector<Point> & places, const PlayerColor & player, uint32_t clock, uint32_t seed, uint8_t alpha, CanvasMeshBlend layer)
{
	if(places.empty() || !player.isValidPlayer() || alpha == 0)
		return;

	const Banner & banner = bannerOf(player);
	const bool waving = banner.rig && target.canDrawMesh();
	for(size_t i = 0; i < places.size(); ++i)
	{
		if(waving)
		{
			const uint32_t own = bannerSeed(seed, i);
			banner.rig->draw(target, Rect(area.topLeft() - places[i], area.dimensions()), banner.rig->stepAt(clock, own), own, alpha, layer);
			continue;
		}
		if(!banner.still)
			continue;

		// 只画落在 area 里的那一块：图块的画布挨着别的图块，不能越界
		const Point corner = places[i] - bannerFoot; // 静止图左上角在建筑图上的位置
		const Rect source = Rect(area.topLeft() - corner, area.dimensions()).intersect(Rect(Point(0, 0), banner.still->dimensions()));
		if(source.w <= 0 || source.h <= 0)
			continue;
		const Point position = corner + source.topLeft() - area.topLeft();
		banner.still->setAlpha(alpha);
		if(layer == CanvasMeshBlend::NORMAL)
			target.draw(banner.still, position, source);
		else
			target.drawMapMask(banner.still, position, source, layer == CanvasMeshBlend::OCCLUDER ? MapMaskBlend::OCCLUDER : MapMaskBlend::CUTOUT);
	}
}

uint32_t MapFactionMarks::bannerState(const Rect & area, const std::vector<Point> & places, const PlayerColor & player, uint32_t clock, uint32_t seed)
{
	if(places.empty() || !player.isValidPlayer())
		return 0;

	const Banner & banner = bannerOf(player);
	uint32_t result = 0;
	for(size_t i = 0; i < places.size(); ++i)
		if(banner.rig && banner.rig->touches(Rect(area.topLeft() - places[i], area.dimensions())))
			result = result * 31 + 1 + banner.rig->stepAt(clock, bannerSeed(seed, i)) * PlayerColor::PLAYER_LIMIT_I + player.getNum();
	return result;
}
