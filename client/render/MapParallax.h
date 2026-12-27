/*
 * MapParallax.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

/// 大地图立牌透视（2026-12-22，Claude Code，丁方案，见 h3_art_design/map-parallax-25d-2026-12-21/README.md）。
/// 地面按透视铺开：画面上沿是远处、多露出几行，下沿是近处、放大；每件物件是一块立牌，按脚底那一行的远近整件等比缩放，
/// 所以物件本身不歪不扯，只有物件之间、物件和地面之间有远近错动。
///
/// 记号：q = 地图坐标 − 镜头（图块），H = 半屏高（图块），t = 俯仰，s = 1 − 0.55t（地面纵向压扁）。
///   地面一点 (qx, qy) → 屏幕（相对镜头，图块）：k = 1 / (1 − t·s·qy / H)，p = (k·qx, k·s·qy)
///   屏幕 p → 地面：k = 1 + t·p.y / H，q = (p.x, p.y / s) / k（与上式互逆）
///   脚底在 qf 的立牌：整件用 k(qf)，图里比脚底高 h 图块的一行落在 p.y = k·(s·qf − h)
/// t 为 0 时就是原来的平铺。地图缓存、合成着色器、点击换算都用这一套（着色器里另有一份同样的算式）
struct MapParallax
{
	float tilt = 0.0f;       ///< t，0 为不透视
	float halfHeight = 1.0f; ///< H：地图视图半高（图块）
	float centerX = 0.0f;    ///< 镜头，即地图视图正中的地图坐标（图块）
	float centerY = 0.0f;

	bool active() const
	{
		return tilt > 0.0f;
	}

	/// 地面纵向压扁的比例 s
	float squash() const
	{
		return 1.0f - 0.55f * tilt;
	}

	/// 脚底（或地面上一点）在地图 y 处的缩放 k
	float scaleAt(float mapY) const
	{
		return 1.0f / (1.0f - tilt * squash() * (mapY - centerY) / halfHeight);
	}

	/// 地面上的地图坐标 → 屏幕上相对镜头的偏移（图块）
	void groundToScreen(float mapX, float mapY, float & screenX, float & screenY) const
	{
		const float k = scaleAt(mapY);
		screenX = k * (mapX - centerX);
		screenY = k * squash() * (mapY - centerY);
	}

	/// 屏幕上相对镜头的偏移（图块）→ 地面上的地图坐标
	void screenToGround(float screenX, float screenY, float & mapX, float & mapY) const
	{
		const float k = 1.0f + tilt * screenY / halfHeight;
		mapX = centerX + screenX / k;
		mapY = centerY + screenY / (squash() * k);
	}
};
