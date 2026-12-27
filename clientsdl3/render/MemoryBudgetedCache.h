/*
 * MemoryBudgetedCache.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include <optional>

#include "render/ICacheableAsset.h"
#include "render/ImageLocator.h"

/// Keeps recently used assets alive under a memory budget, so that an asset is not decoded
/// again right after its last user dropped it.
/// Reached from several threads: netpacks load assets, workers upscale them.
class MemoryBudgetedCache
{
public:
	/// Def files and images share one budget, so an asset is identified by either key.
	/// 字符串键给别的显卡资源用（drawMesh 的部件图集，2026-12-22）
	using Key = std::variant<AnimationPath, SharedImageLocator, std::string>;

	/// 最近这么多帧里画到过的不放（默认约 2 秒）：放掉下一帧就得重建。小内存档调短（见 RenderHandler 的 memoryTier）
	uint32_t protectedFrames = 120;

private:
	struct Entry
	{
		Key key;
		std::shared_ptr<ICacheableAsset> value;
		size_t bytes;
		/// 存进来时的帧号：刚读进来、这一帧就要画的图还没来得及记“画过”
		uint32_t storedFrame;
	};

	/// 这一帧已经整轮找过一遍，剩下的都是最近画过的：到下一帧（newFrame）前不再白找
	bool onlyProtectedLeft = false;
	size_t framesSinceRefresh = 0;

	std::mutex mutex;
	std::list<Entry> order; // front = most recently used
	std::map<Key, std::list<Entry>::iterator> index;
	size_t usedBytes = 0;
	size_t budgetBytes = 0;

	/// Assets stored since the last re-measure. Walking every entry is not free, so it happens
	/// on a stride rather than on every store.
	size_t storesSinceRefresh = 0;
	static constexpr size_t storesBetweenRefreshes = 512;

	/// Assets this cache gave up. Held until the rendering thread reclaims them: another owner may
	/// still point at one, and only that thread may free what a draw could be reading.
	std::vector<std::shared_ptr<ICacheableAsset>> evictedAssets;

	/// 诊断：累计交出去的条数
	size_t evictedTotal = 0;

	bool isProtected(const Entry & entry, uint32_t frames) const
	{
		return ICacheableAsset::currentFrame.load(std::memory_order_relaxed) - entry.storedFrame <= std::min<uint32_t>(frames, 2) || entry.value->drawnWithin(frames);
	}

	bool isProtected(const Entry & entry) const
	{
		return isProtected(entry, protectedFrames);
	}

	/// Moves entries over budget out of the index and onto the reclaim list.
	/// 最近画过的挪到最前面、不放；全都是最近画过的就暂时超出上限（屏幕上要用的总得留着）
	void evict()
	{
		if(onlyProtectedLeft)
			return;

		size_t visits = order.size();
		while(usedBytes > budgetBytes && !order.empty())
		{
			if(visits-- == 0)
			{
				onlyProtectedLeft = true;
				break;
			}

			auto last = std::prev(order.end());
			if(isProtected(*last))
			{
				order.splice(order.begin(), order, last);
				continue;
			}

			++evictedTotal;
			Entry & oldest = order.back();
			usedBytes -= oldest.bytes;
			evictedAssets.push_back(std::move(oldest.value));
			index.erase(oldest.key);
			order.pop_back();
		}
	}

public:
	void setBudget(size_t bytes)
	{
		std::lock_guard lock(mutex);
		budgetBytes = bytes;
		onlyProtectedLeft = false;
		evict();
	}

	void setProtectedFrames(uint32_t frames)
	{
		std::lock_guard lock(mutex);
		protectedFrames = frames;
	}

	/// 系统内存告急时（2026-12-27）：放到 targetBytes 以下。keepDrawnWithin 有值时只护住这么多帧内画过的，
	/// 没有值时谁都不护（切到后台，屏幕上的回来再读）。返回放掉了几条
	size_t trim(size_t targetBytes, std::optional<uint32_t> keepDrawnWithin)
	{
		std::lock_guard lock(mutex);
		size_t released = 0;
		size_t visits = order.size();
		while(usedBytes > targetBytes && !order.empty() && visits-- > 0)
		{
			auto last = std::prev(order.end());
			if(keepDrawnWithin && isProtected(*last, *keepDrawnWithin))
			{
				order.splice(order.begin(), order, last);
				continue;
			}

			++evictedTotal;
			++released;
			Entry & oldest = order.back();
			usedBytes -= oldest.bytes;
			evictedAssets.push_back(std::move(oldest.value));
			index.erase(oldest.key);
			order.pop_back();
		}
		return released;
	}

	/// Retains value as most recently used. Its size is re-taken here and, for entries nobody
	/// looks up again, by the periodic refresh - assets grow lazily as scaled variants are
	/// generated and textures uploaded.
	void store(const Key & key, const std::shared_ptr<ICacheableAsset> & value)
	{
		if(!value)
			return;

		const size_t bytes = value->bytesUsed();

		bool refreshDue = false;

		{
			std::lock_guard lock(mutex);

			auto it = index.find(key);
			const uint32_t frame = ICacheableAsset::currentFrame.load(std::memory_order_relaxed);
			if(it == index.end())
			{
				order.push_front(Entry{key, value, bytes, frame});
				index[key] = order.begin();
			}
			else
			{
				usedBytes -= it->second->bytes;
				it->second->value = value;
				it->second->bytes = bytes;
				it->second->storedFrame = frame;
				order.splice(order.begin(), order, it->second);
			}

			usedBytes += bytes;
			evict();

			refreshDue = ++storesSinceRefresh >= storesBetweenRefreshes;
			if(refreshDue)
				storesSinceRefresh = 0;
		}

		// outside the lock - it takes the same one
		if(refreshDue)
			refresh();
	}

	/// Re-measures every entry and evicts what no longer fits. An asset is stored right after it
	/// is loaded, long before its scaled variants exist and its texture has been uploaded, and
	/// nothing re-measures it while another owner keeps it from being looked up again - so
	/// without this the budget is compared against a fraction of what is really held.
	void refresh()
	{
		std::lock_guard lock(mutex);
		refreshLocked();
	}

	/// 渲染线程每帧开头调：重新允许找可放的；每秒左右重量一次（图的放大版、贴图是存进来以后才陆续建的）
	void newFrame()
	{
		std::lock_guard lock(mutex);
		onlyProtectedLeft = false;
		if(++framesSinceRefresh >= 60)
		{
			framesSinceRefresh = 0;
			refreshLocked();
		}
		else
			evict();
	}

private:
	void refreshLocked()
	{
		usedBytes = 0;
		for(Entry & entry : order)
		{
			entry.bytes = entry.value->bytesUsed();
			usedBytes += entry.bytes;
		}

		evict();
	}

public:

	/// 诊断用的快照：条数、记账字节、上限、按现在的实际重量重算的字节、累计交出条数
	struct Stats
	{
		size_t entries = 0;
		size_t usedBytes = 0;
		size_t budgetBytes = 0;
		size_t measuredBytes = 0;
		size_t evictedTotal = 0;
	};

	Stats stats()
	{
		std::lock_guard lock(mutex);
		Stats result{order.size(), usedBytes, budgetBytes, 0, evictedTotal};
		for(const Entry & entry : order)
			result.measuredBytes += entry.value->bytesUsed();
		return result;
	}

	/// Hands over what was evicted since the last call, for the rendering thread to reclaim
	std::vector<std::shared_ptr<ICacheableAsset>> takeEvicted()
	{
		std::lock_guard lock(mutex);

		std::vector<std::shared_ptr<ICacheableAsset>> result;
		result.swap(evictedAssets);
		return result;
	}

};
