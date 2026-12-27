/*
 * ICacheableAsset.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include <atomic>

/// Asset that can estimate how much memory it holds, so that a cache can budget it
class ICacheableAsset
{
	/// 最近一次被画到时的帧号，0 是从没画过（2026-12-22）
	std::atomic<uint32_t> lastDrawnFrame{0};

public:
	/// 渲染线程每帧开头加一（RenderHandler::reclaimEvictedAssets），从 1 起
	inline static std::atomic<uint32_t> currentFrame{1};

	/// 画到时调。缓存按“读进来的先后”排，地图物件读一次就一直用，不记画的时间的话，
	/// 屏幕上正在显示的图也会被当成最旧的放掉、下一帧又重建
	void markDrawn()
	{
		lastDrawnFrame.store(currentFrame.load(std::memory_order_relaxed), std::memory_order_relaxed);
	}

	/// 最近 frames 帧里画到过
	bool drawnWithin(uint32_t frames) const
	{
		const uint32_t drawn = lastDrawnFrame.load(std::memory_order_relaxed);
		return drawn != 0 && currentFrame.load(std::memory_order_relaxed) - drawn <= frames;
	}

	virtual size_t bytesUsed() const = 0;

	/// Frees whatever the asset can build again on demand. Called when a cache drops the asset
	/// while another owner still holds it - without this, evicting only releases a pointer.
	/// Rendering thread only.
	virtual void releaseMemory() {}

	virtual ~ICacheableAsset() = default;
};
