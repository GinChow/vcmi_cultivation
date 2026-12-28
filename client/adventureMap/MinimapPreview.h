/*
 * MinimapPreview.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"

VCMI_LIB_NAMESPACE_BEGIN
class CMap;
VCMI_LIB_NAMESPACE_END

class Canvas;

/// 选图、读档时的舆图小样：和画轴小地图同一套画法，平铺在绢上，整张都画出来
namespace MinimapPreview
{
	/// 有没有贴图、是不是显卡绘制
	bool available();
	/// 每层一张。画不了时返回空，调用处照旧按格涂色
	std::vector<std::shared_ptr<Canvas>> paint(const CMap & map);
}

/// 把一张画好的舆图等比摆在框里正中
class MinimapPreviewPicture : public CIntObject
{
	std::shared_ptr<Canvas> painting;

public:
	MinimapPreviewPicture(std::shared_ptr<Canvas> painting, const Rect & area);

	void showAll(Canvas & to) override;
};
