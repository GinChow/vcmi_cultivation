/*
 * BattleLight.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "render/CanvasMesh.h"

struct SDL_FRect;
struct SDL_Renderer;
struct SDL_Texture;

/// 2.5D 战场的光影（2026-12-21，见 BattleScene）：把画好的整张场景贴到当前渲染目标上，加远处的雾、远景虚化、
/// 斜射的光柱、地面云影、亮处光晕、冷暖分离和暗角。
/// scene 是场景画布的纹理；pixelsPerPoint 是它每个逻辑像素合多少实际像素。着色器用不了时返回 false，调用方原样贴图
bool drawBattleLight(SDL_Renderer * renderer, SDL_Texture * scene, const SDL_FRect & target, const CanvasSceneLight & light, float pixelsPerPoint);
