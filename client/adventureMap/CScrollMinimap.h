/*
 * CScrollMinimap.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CMinimap.h"
#include "MinimapPainting.h"
#include "../mapView/MapGroundView.h"

VCMI_LIB_NAMESPACE_BEGIN
class CGTownInstance;
VCMI_LIB_NAMESPACE_END

/// 画轴小地图（2026-12-28，Claude Code）：大地图右上角一幅横卷，地面、山林、宗门立在绢上，远沿随主视野左右偏一点，和大地图的立牌透视同一个意思。
/// 点、拖、右键说明同原来的小地图。要显卡画网格，画不了（SDL2 或色觉滤镜）时布局照旧用 CMinimap
class CScrollMinimap : public CMinimap
{
	std::shared_ptr<const MinimapScrollStyle> style;
	std::vector<std::unique_ptr<MinimapPainting>> levels;
	MinimapScroll scroll;

	/// 会插旗的建筑（矿、洞府……），归属随时会变，画的时候现查
	struct FlaggedPlace
	{
		ObjectInstanceID id;
		int level;
		float x;
		float y;
	};
	std::vector<FlaggedPlace> flaggedPlaces;
	std::vector<const CGTownInstance *> towns; ///< 整张图的宗门，和地图同寿

	/// 修士的圆印跟着走，格与格之间补上中间位置
	struct HeroMark
	{
		int level = 0;
		float x = 0;
		float y = 0;
	};
	std::map<ObjectInstanceID, HeroMark> heroMarks;

	MapGroundView groundView;
	bool groundViewKnown = false;
	int currentLevel = 0;
	float lookX = 0;
	float lookY = 0;
	bool lookKnown = false;
	bool pressed = false;     ///< 正按着：远沿先不跟，免得手指底下的地方跑掉
	bool enemyTurn = false;   ///< 对手回合：压暗，不画视野框
	bool covered = false;     ///< 热座换人、或本机不止一个人在玩时的对手回合：只剩白绢
	float shade = 1;
	float frameAlpha = 1;
	uint32_t sinceTownCheck = 0;

	MinimapView view() const;
	MinimapCamera camera() const;
	MinimapPainting * painting() const;
	void refreshTowns();
	void refreshHeroes(float msPassed);
	const std::string & townSprite(const CGTownInstance & town) const;
	void refreshCovered();
	void addMarks(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const MinimapCamera & camera) const;
	void addViewFrame(std::vector<CanvasMeshVertex> & vertices, std::vector<int> & indices, const MinimapCamera & camera) const;
	void centerMapAt(const Point & cursorPosition);

	void clickPressed(const Point & cursorPosition) override;
	void clickReleased(const Point & cursorPosition) override;
	void clickCancel(const Point & cursorPosition) override;
	void mouseDragged(const Point & cursorPosition, const Point & lastUpdateDistance) override;
	void gesturePanning(const Point & initialPosition, const Point & currentPosition, const Point & lastUpdateDistance) override;

public:
	/// position：前沿的地图宽（w）与前沿到远沿的高（h）
	CScrollMinimap(const Rect & position, std::shared_ptr<const MinimapScrollStyle> style);
	~CScrollMinimap() override;

	/// 这台机器、这个模组能不能画
	static bool available();

	/// 图集里旗、印的颜色名；无主为 neutral
	static std::string colorName(const PlayerColor & player);

	void onMapViewMoved(const Rect & visibleArea, int mapLevel) override;
	void update() override;
	void setAIRadar(bool on) override;
	void setHotseatWait() override;
	void updateTiles(const FowTilesType & positions) override;
	void animate(uint32_t msPassed, const MapGroundView & view) override;
	void showAll(Canvas & to) override;
};
