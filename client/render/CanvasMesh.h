/*
 * CanvasMesh.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

/// Canvas::drawMesh 的混合方式
enum class CanvasMeshBlend : uint8_t
{
	NORMAL,   ///< 照常盖上去
	LIGHT,    ///< 把底下已画好的颜色调亮：底色 ×（1 + 贴图颜色 × 明暗），不改透明度
	OCCLUDER, ///< 大地图遮罩层上的遮挡剪影（同 MapMaskBlend::OCCLUDER）：颜色原样，只把透明度叠上去
	RELIEF    ///< 大地图起伏层：只取贴图的剪影，颜色是顶点的 CanvasMeshVertex::height（修仙建筑的记号加离地高度）
};

/// Canvas::drawMesh 的顶点：落点（画布逻辑坐标，可带小数）、贴图坐标（0~1）、明暗（1 为原样，可大于 1）与透明度
struct CanvasMeshVertex
{
	float x = 0;
	float y = 0;
	float u = 0;
	float v = 0;
	float shade = 1;
	float alpha = 1;
	float height = 0; ///< RELIEF：起伏图 B 通道的值（离地高度，0~1）
};

/// 画图时临时套上的仿射变换（2026-12-21，2.5D 战场，见 BattleScene）：图照平面坐标画，落点按下式换到屏幕，逻辑坐标、可带小数。
///   x' = xx·x + xy·y + x0      y' = yx·x + yy·y + y0
/// 套上以后贴图平滑取样；兵种帧里自带的旧影子不画（另投到地面上）
struct CanvasImageTransform
{
	float xx = 1;
	float xy = 0;
	float x0 = 0;
	float yx = 0;
	float yy = 1;
	float y0 = 0;
	bool silhouette = false; ///< 只画本体的黑色剪影（投影用）
	/// 图里自带的影子层照画（大地图立牌透视，2026-12-22）。战场立牌另把影子投到地面上，所以默认不画
	bool keepShadow = false;
};

/// 2.5D 战场最后一遍光影着色器的参数（Canvas::drawLit），屏幕逻辑坐标
struct CanvasSceneLight
{
	bool enabled = false;
	float time = 0;           ///< 秒，云影和光柱慢慢挪
	float horizon = 0;        ///< 地面后缘所在的屏幕行：以上是远景
	float groundScale = 1;    ///< 地面一个平面像素在中间那行合多少屏幕像素（云影大小）
	float sunX = 0;           ///< 太阳在屏幕上的位置（可在屏幕外）
	float sunY = 0;
	float sun[3] = {1, 1, 1}; ///< 阳光颜色
	float shade[3] = {1, 1, 1}; ///< 背光、阴影处的颜色
	float haze[3] = {1, 1, 1};  ///< 远处的雾色
	float hazeAmount = 0;
	float beams = 0;          ///< 光柱
	float clouds = 0;         ///< 地面上的云影
	float bloom = 0;          ///< 亮处的光晕
	float vignette = 0;       ///< 四角压暗
	float grade = 0;          ///< 冷暖分离
	float blurFar = 0;        ///< 远景虚化（像素）
	float blurNear = 0;       ///< 画面最下沿虚化
};
