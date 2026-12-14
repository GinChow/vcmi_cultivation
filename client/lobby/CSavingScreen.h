/*
 * CSavingScreen.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CSelectionBase.h"

struct StartInfo;
class CMapInfo;

class CSelectionBase;

class CSavingScreen : public CSelectionBase
{
public:
	std::shared_ptr<CMapInfo> localMi;

	CSavingScreen();

	void changeSelection(std::shared_ptr<CMapInfo> to);
	void saveGame();

	const CMapInfo * getMapInfo() override;
	const StartInfo * getStartInfo() override;
	const JsonNode * inkLiveMeta() override;

private:
	/// 水墨保存页：打开时截的大地图临时图（存档后挪成缩略图，没存就删）、当前这局的旁注、当前这局的地图信息
	std::string liveThumbnail;
	JsonNode liveMeta;
	std::shared_ptr<CMapInfo> liveMap;
	
protected:
	void close() override;
};
