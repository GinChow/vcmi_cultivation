/*
 * CPuzzleWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowObject.h"
#include "../../lib/int3.h"

class CLabel;
class CButton;
class CResDataBar;
class PuzzleMapView;
class GraphicalPrimitiveCanvas;

/// Puzzle screen which gets uncovered when you visit obilisks
/// 水墨武侠藏宝图（概念图 21，2026-12-14）：gameWindows.json "puzzle"."ink" 有时改开整屏——
/// 左边宣纸裱的一页舆图（转灰的地图压一层纸色，拼块按亮度转成纸色，下一块会揭开的转金色），
/// 右栏观星石碑：参悟进度槽、已参悟 N / 共 M 与残图显出几成、已参悟的各座（离当前修士的方位步数）、说明，右下“合上”。
class CPuzzleWindow : public CWindowObject
{
private:
	int3 grailPos;
	std::shared_ptr<PuzzleMapView> mapView;
	std::shared_ptr<CPicture> logo;
	std::shared_ptr<GraphicalPrimitiveCanvas> border;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CButton> quitb;
	std::shared_ptr<CResDataBar> resDataBar;

	std::vector<std::shared_ptr<CPicture>> piecesToRemove;
	std::vector<std::shared_ptr<CPicture>> visiblePieces;
	ui8 currentAlpha;

	std::shared_ptr<CPicture> mapTint;
	std::vector<std::shared_ptr<CIntObject>> inkParts;
	void initInk(double discoveredRatio);
	void buildInkObelisks(double discoveredRatio);

public:
	void showAll(Canvas & to) override;
	void show(Canvas & to) override;

	CPuzzleWindow(const int3 & grailPos, double discoveredRatio);
};
