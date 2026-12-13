/*
 * ObjectTemplate.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../GameConstants.h"
#include "../int3.h"
#include "../filesystem/ResourcePath.h"
#include "../serializer/Serializeable.h"
#include "CompoundMapObjectID.h"

class CBinaryReader;
class CLegacyConfigParser;
class JsonNode;
class int3;

class DLL_LINKAGE ObjectTemplate : public Serializeable
{
	enum EBlockMapBits
	{
		VISIBLE = 1,
		VISITABLE = 2,
		BLOCKED = 4
	};

	/// tiles that are covered by this object, uses EBlockMapBits enum as flags
	std::vector<std::vector<ui8>> usedTiles;
	/// directions from which object can be entered, format same as for moveDir in CGHeroInstance(but 0 - 7)
	ui8 visitDir;
	/// list of terrains on which this object can be placed
	std::set<TerrainId> allowedTerrains;

	/// or, allow placing object on any terrain
	bool anyLandTerrain;

	void afterLoadFixup();

public:
	/// H3 ID/subID of this object
	MapObjectID id;
	MapObjectSubID subid;

	/// print priority, objects with higher priority will be print first, below everything else
	si32 printPriority;
	/// animation file that should be used to display object
	AnimationPath animationFile;

	/// map editor only animation file
	AnimationPath editorAnimationFile;

	/// string ID, equals to def base name for h3m files (lower case, no extension) or specified in mod data
	std::string stringID;

	inline ui32 getWidth() const
	{
		return width;
	};

	inline ui32 getHeight() const
	{ 
		return height;
	};

	void setSize(ui32 width, ui32 height);

	inline bool isVisitable() const
	{
		return visitable;
	};

	// Checks object used tiles
	// Position is relative to bottom-right corner of the object, can not be negative
	bool isWithin(si32 X, si32 Y) const;
	bool isVisitableAt(si32 X, si32 Y) const;
	bool isVisibleAt(si32 X, si32 Y) const;
	bool isBlockedAt(si32 X, si32 Y) const;

	/// Layer in which the cell is drawn, position is relative to bottom-right corner like above
	/// Objects drawn at higher layer cover the ones on lower layer: 0 - below everything, 1-254 - regular objects, 255 - above everything
	ui8 getDrawLayerAt(si32 X, si32 Y) const;

	inline const std::set<int3> & getBlockedOffsets() const
	{
		return blockedOffsets;
	};

	inline int3 getBlockMapOffset() const
	{
		return blockMapOffset; 
	}

	inline int3 getTopVisibleOffset() const
	{
		return topVisibleOffset;
	}

	// Checks if object is visitable from certain direction. X and Y must be between -1..+1
	bool isVisitableFrom(si8 X, si8 Y) const;
	inline int3 getVisitableOffset() const
	{
		//logGlobal->warn("Warning: getVisitableOffset called on non-visitable obj!");
		return visitableOffset;
	};

	inline bool isVisitableFromTop() const
	{
		return visitDir & 2;
	};

	inline bool canBePlacedAtAnyTerrain() const
	{
		return anyLandTerrain;
	};

	int getTotalAllowedTerrains() const;

	// Checks if object can be placed on specific terrain
	bool canBePlacedAt(TerrainId terrain) const;

	/// Returns number of completely empty rows & columns in template
	/// Such as shifted wandering monster def's from hota, or Portal of Glory dwelling from H3
	/// object must be visitable
	int3 getCornerOffset() const;

	CompoundMapObjectID getCompoundID() const;

	ObjectTemplate();

	void readTxt(CLegacyConfigParser & parser);
	void readMsk();
	/// 模组可以用比原版画布更大的贴图替换物件（修仙重绘的建筑往左、往上伸出原画布），并附带更大的 MSK。
	/// 按 MSK 把模板的格子范围只扩不缩，新增的格只“可见”（参与绘制与遮挡排序），不挡路、不可访问，玩法不变。
	/// 读档与读 JSON 模板时调用，旧存档、vmap 地图里的模板也跟着变大；没有 MSK 时什么也不做。
	void growToMask();
	/// 模组可以按物件顶替占格（修仙重新设计的建筑，大小和原版 H3 的占格对不上）：
	/// config/footprints/<动画名>.json 的 "mask" 写新的挡路格和入口格，字符和 vmap 模板的 mask 相同
	/// （行从上到下、每行右端对锚点格；B 挡路，A 入口，V 或 0 不挡路）。
	/// 文件里没写到的格都不挡路；哪些格可见不由它定：顶替后原范围和 mask 范围内的格全部可见，再由 growToMask 按 MSK 扩。
	/// 原来能访问的物件，mask 里必须有入口格，否则整份文件不生效。
	/// 只在新建模板时调用（读原版模板表、h3m 地图、JSON 模板）。读存档时不调用：存档里的模板和地图各格的
	/// 挡路记录是一起存下来的，旧存档保持旧占格，新开的局才用新占格。没有这个文件时什么也不做。
	void applyFootprintOverride();
	void readMap(CBinaryReader & reader);
	void readJson(const JsonNode & node, bool withTerrain = true);
	void writeJson(JsonNode & node, bool withTerrain = true) const;

	bool operator==(const ObjectTemplate& ot) const { return (id == ot.id && subid == ot.subid); }

private:
	ui32 width;
	ui32 height;
	bool visitable;

	std::set<int3> blockedOffsets;
	int3 blockMapOffset;
	int3 visitableOffset;
	int3 topVisibleOffset;

	/// draw layer of every cell, indexed like usedTiles
	std::vector<std::vector<ui8>> drawLayers;

	void recalculate();

	void calculateWidth();
	void calculateHeight();
	void calculateVisitable();
	void calculateBlockedOffsets();
	void calculateBlockMapOffset();
	void calculateVisitableOffset();
	void calculateTopVisibleOffset();
	void calculateDrawLayers();

public:
	template <typename Handler> void serialize(Handler &h)
	{
		h & usedTiles;
		h & allowedTerrains;
		h & anyLandTerrain;
		h & animationFile;
		h & stringID;
		h & id;
		subid.serializeIdentifier(h, id);
		h & printPriority;
		h & visitDir;
		h & editorAnimationFile;

		if (!h.saving)
		{
			growToMask();
			recalculate();
		}
	}
};

