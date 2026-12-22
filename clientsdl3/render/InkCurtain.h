/*
 * InkCurtain.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "render/ScreenCurtain.h"

struct SDL_Renderer;

/// 把这一帧的墨幕画进一张半分辨率的离屏图（墨都是柔边，看不出差别，像素只算四分之一）。
/// 要切换渲染目标，所以得在往窗口上画任何东西之前调用。width×height 是画面的逻辑大小
void prepareInkCurtain(SDL_Renderer * renderer, const ScreenCurtain & curtain, float width, float height);

/// 把准备好的墨幕贴满当前渲染目标，再写上题字。着色器用不了时退成整片渐暗
void drawInkCurtain(SDL_Renderer * renderer, const ScreenCurtain & curtain, float width, float height);
