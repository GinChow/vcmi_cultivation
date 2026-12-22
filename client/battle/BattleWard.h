/*
 * BattleWard.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/Point.h"
#include "../../lib/battle/BattleHex.h"
#include "../../lib/constants/Enumerations.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "render/CanvasMesh.h"

class BattleRenderer;
class BattleScene;
class Canvas;
class IImage;
class JsonNode;

/// 护山大阵（2026-12-21，battle-scene-25d/siege）：2.5D 攻城战里代替城墙、城门、箭楼、护城河的那一套画面。
/// 只管画，规则还是引擎原来的攻城规则：
///   四段能打破的城墙 → 光幕（受损起裂纹，打破碎成光片）      打不坏的墙段 → 阵碑，光幕挂在碑之间
///   城门 → 阵门（守方经过时光幕让开）                        护城河 → 地上的禁制带，有人踩中才亮
///   主堡 → 主阵眼                                            上下箭楼 → 两座阵塔
/// 光幕顺着城墙那些格子围成一道弧，竖在地上、顶上往城里微微收拢；一行格子一片，和兵种一起按行排前后。
/// 配置在 battleScenes.json 场景的 "siege" 里。由 BattleSiegeController 建立并告诉它各部件的状态。
class BattleWard
{
public:
	/// 这座城有哪些部件
	struct Layout
	{
		int wallsHealth = 0; ///< 光幕满血是几
		bool core = false;
		bool upperTower = false;
		bool lowerTower = false;
		bool ward = false;   ///< 禁制带
	};

	BattleWard(const BattleScene & scene, const JsonNode & config, const Layout & layout);
	~BattleWard();

	/// 部件状态，立刻换样子；shatter 为真时光幕从没破到破会碎开
	void setWall(EWallPart part, EWallState state, bool shatter);
	void setGate(EGateState state);
	/// 砲石或术法打中：光幕上荡开一圈涟漪，阵塔闪一下
	void strike(EWallPart part);
	/// 阵塔、主阵眼出手：悬着的剑亮一下
	void flash(EWallPart part);
	/// 砲石打这个部件该落在屏幕哪里
	std::optional<Point> target(EWallPart part) const;
	/// 阵塔、主阵眼中弹的地方，平面坐标（尘烟按它摆，跟着石台走，不跟着格子走）；光幕没有
	std::optional<Point> flatTarget(EWallPart part) const;
	/// 是光幕（不是石头）：打中不溅碎石
	bool isCurtain(EWallPart part) const;
	/// 阵塔、主阵眼的剑光从屏幕哪里射出
	Point muzzle(EWallPart part) const;
	const ImagePath & boltImage() const { return bolt; }

	/// 屏幕上这一点指着哪座阵塔、主阵眼（连悬着的剑一起算），没指着就返回 INVALID
	EWallPart standAt(const Point & at) const;

	/// 射手站的塔（负数格号）对应哪个部件
	static EWallPart turretPart(const BattleHex & position);

	/// 场上各人的脚站在哪里（平面坐标）：石碑、阵塔挡着人时变半透明
	void setCrowd(const std::vector<Point> & feet);

	void tick(uint32_t msPassed);

	void paintDome(Canvas & canvas) const;  ///< 远景上大阵的弧顶，画在天空远山之后、地面之前
	/// 贴地的禁制带和阵门的阵盘，平面坐标。stepped：哪几行的禁制带上站着人
	void paintGround(Canvas & canvas, const std::vector<int> & stepped) const;
	void paintShadows(Canvas & canvas) const;
	void collect(BattleRenderer & renderer) const;

private:
	/// 立在地上的石碑、石台
	struct Stand
	{
		std::shared_ptr<IImage> image;
		std::shared_ptr<IImage> broken;
		ImagePath picture;    ///< 同一张图，能调透明度的画法用
		ImagePath brokenPicture;
		ImagePath floating;   ///< 悬在上面的剑，缓缓起伏
		Point floatingSize;
		float floatingUp = 0; ///< 剑的中心离地多高
		float x = 0;
		float y = 0;
		float scale = 1;
		EWallPart part = EWallPart::INVALID;
		bool fallen = false;
		float lit = 0;        ///< 刚出手或挨打，还亮着多少
		bool hiding = false;  ///< 挡着身后的人
		float thin = 0;       ///< 为让出身后的人，淡了几成
	};
	/// 一行格子上的那片光幕
	struct Panel
	{
		int row = 0;
		EWallPart part = EWallPart::INVALID; ///< INVALID：打不坏的
		float damage = 0;    ///< 0 完好，越接近 1 裂得越多
		bool broken = false;
		float shattered = 0; ///< 碎了多久（秒）
	};
	struct Ripple
	{
		float row;
		float up;
		float age;
	};

	Panel * find(EWallPart part);
	/// 光幕脚下那道弧：第 row 行（可带小数）在平面哪一列；离弧顶有多长
	static float lineX(float row);
	static float along(float row);
	/// 弧上第 row 行、离地 up 高的一点落在屏幕哪里
	void place(CanvasMeshVertex & vertex, float row, float up) const;
	void paintPanel(Canvas & canvas, const Panel & panel) const;
	void paintCracks(Canvas & canvas, const Panel & panel) const;
	void paintShards(Canvas & canvas, const Panel & panel) const;
	void paintStand(Canvas & canvas, const Stand & stand) const;
	float rippled(float row, float up) const;
	float strength() const; ///< 大阵还剩几成（弧顶的浓淡）

	const BattleScene & scene;
	Layout layout;

	ImagePath veil;  ///< 光幕的底：下沿最亮、中间透、上沿一道细边
	ImagePath rain;  ///< 往下流的剑气，横竖都接得上
	ImagePath crack;
	ImagePath ward;
	ImagePath gate;
	ImagePath bolt;
	float height = 150;    ///< 光幕多高（平面像素）
	float inward = 36;     ///< 顶上往城里收多少
	float tile = 300;      ///< 光幕图横着铺一张有多长
	float veilAlpha = 0.6f;
	float rainAlpha = 0.5f;
	float rainSpeed = 0.12f;
	float wardAlpha = 0.5f;
	float wardWidth = 40;

	std::vector<Panel> panels;
	std::vector<Stand> stands;
	std::vector<Ripple> ripples;
	float opened = 0;      ///< 阵门开了几成
	float openTarget = 0;
	float seconds = 0;
};
