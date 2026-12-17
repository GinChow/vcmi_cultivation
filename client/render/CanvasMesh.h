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
	NORMAL, ///< 照常盖上去
	LIGHT   ///< 把底下已画好的颜色调亮：底色 ×（1 + 贴图颜色 × 明暗），不改透明度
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
};
