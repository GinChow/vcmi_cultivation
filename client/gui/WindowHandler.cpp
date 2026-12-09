/*
 * WindowHandler.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "WindowHandler.h"

#include "GameEngine.h"
#include "CIntObject.h"
#include "CursorHandler.h"

#include "render/Canvas.h"
#include "render/IScreenHandler.h"
#include "render/Colors.h"

void WindowHandler::popWindow(std::shared_ptr<IShowActivatable> top)
{
	if (windowsStack.back() != top)
		throw std::runtime_error("Attempt to pop non-top window from stack!");

	top->deactivate();
	disposed.push_back(top);
	windowsStack.pop_back();
	if(!windowsStack.empty())
		windowsStack.back()->activate();

	totalRedraw();
}

void WindowHandler::pushWindow(std::shared_ptr<IShowActivatable> newInt)
{
	if (newInt == nullptr)
		throw std::runtime_error("Attempt to push null window onto windows stack!");

	if (vstd::contains(windowsStack, newInt))
		throw std::runtime_error("Attempt to add already existing window to stack!");

	if(!windowsStack.empty())
		windowsStack.back()->deactivate();
	windowsStack.push_back(newInt);
	ENGINE->cursor().set(Cursor::Map::POINTER);
	newInt->activate();
	totalRedraw();
}

bool WindowHandler::isTopWindowPopup() const
{
	if (windowsStack.empty())
		return false;

	return windowsStack.back()->isPopupWindow();
}

bool WindowHandler::isCoveredByWindow(const IShowActivatable * window) const
{
	bool above = false;
	for(const auto & elem : windowsStack)
	{
		if(elem.get() == window)
			above = true;
		else if(above && !elem->isPopupWindow())
			return true;
	}
	return false;
}

void WindowHandler::popWindows(int howMany)
{
	if(!howMany)
		return; //senseless but who knows...

	assert(windowsStack.size() >= howMany);
	windowsStack.back()->deactivate();
	for(int i = 0; i < howMany; i++)
	{
		disposed.push_back(windowsStack.back());
		windowsStack.pop_back();
	}

	if(!windowsStack.empty())
	{
		windowsStack.back()->activate();
		totalRedraw();
	}
	ENGINE->fakeMouseMove();
}

std::shared_ptr<IShowActivatable> WindowHandler::topWindowImpl() const
{
	if(windowsStack.empty())
		return nullptr;

	return windowsStack.back();
}

bool WindowHandler::isTopWindow(std::shared_ptr<IShowActivatable> window) const
{
	assert(window != nullptr);
	return !windowsStack.empty() && windowsStack.back() == window;
}

bool WindowHandler::isTopWindow(IShowActivatable * window) const
{
	assert(window != nullptr);
	return !windowsStack.empty() && windowsStack.back().get() == window;
}

void WindowHandler::totalRedraw()
{
	totalRedrawRequested = true;
}

void WindowHandler::requestRedraw(CIntObject * object)
{
	if(!vstd::contains(pendingRedraws, object))
		pendingRedraws.push_back(object);

	hasPendingRedraws = true;
}

void WindowHandler::cancelRedraw(CIntObject * object)
{
	// every destroyed widget passes here, so the common case must stay cheap
	if(!hasPendingRedraws)
		return;

	vstd::erase(pendingRedraws, object);
	hasPendingRedraws = !pendingRedraws.empty();
}

void WindowHandler::processPendingRedraws()
{
	std::vector<CIntObject *> pending;
	pending.swap(pendingRedraws);
	hasPendingRedraws = false;

	if(pending.empty())
		return;

	Canvas target = ENGINE->screenHandler().getScreenCanvas();

	for(CIntObject * object : pending)
	{
		// 延迟的重绘要守和 CIntObject::redraw() 一样的规矩：只画到现在还激活的控件。
		// 请求是在控件激活时排进来的，但网络线程可能在主线程画下一帧之前就把它所在的窗口关了，
		// 并释放了窗口里控件引用的数据。例如观战时战斗结束：EndAction 刷新出手顺序排了 StackBox，
		// 紧接着 BattleResult 关掉战斗窗口、释放 BattleInterface，窗口本身要到帧末才销毁，
		// 这时再画 StackBox 就会读已释放的 BattleInterface。关掉、被盖住的窗口都已停用，
		// 重新露出来时会整窗重画，跳过不会少画。
		if(object->isActive())
			object->showAll(target);
	}
}

void WindowHandler::totalRedrawImpl()
{
	logGlobal->debug("totalRedraw requested!");

	Canvas target = ENGINE->screenHandler().getScreenCanvas();

	for(auto & elem : windowsStack)
		elem->showAll(target);

	if(overlay)
		overlay->showAll(target);
}

void WindowHandler::simpleRedraw()
{
	processPendingRedraws();

	if (totalRedrawRequested)
		totalRedrawImpl();
	else
		simpleRedrawImpl();

	totalRedrawRequested = false;
}

void WindowHandler::simpleRedrawImpl()
{
	Canvas target = ENGINE->screenHandler().getScreenCanvas();

	if(!windowsStack.empty())
		windowsStack.back()->show(target); //blit active interface/window

	if(overlay)
		overlay->showAll(target);
}

void WindowHandler::onScreenResize()
{
	for(const auto & entry : windowsStack)
		entry->onScreenResize();

	totalRedraw();
}

void WindowHandler::onFrameRendered()
{
	disposed.clear();
}

size_t WindowHandler::count() const
{
	return windowsStack.size();
}

void WindowHandler::clear()
{
	if(!windowsStack.empty())
		windowsStack.back()->deactivate();

	windowsStack.clear();
	disposed.clear();

	// covered windows reclaim their layers on redraw, and only the top one was deactivated
	for(size_t i = 0; i < static_cast<size_t>(GpuRenderLayer::COUNT); ++i)
		ENGINE->screenHandler().releaseLayer(static_cast<GpuRenderLayer>(i));
}

void WindowHandler::setOverlay(std::shared_ptr<IShowActivatable> newOverlay)
{
	if(overlay)
		overlay->deactivate();

	overlay = std::move(newOverlay);

	if(overlay)
		overlay->activate();

	totalRedraw();
}

std::vector<std::shared_ptr<IShowActivatable>> WindowHandler::detachAll()
{
	if(!windowsStack.empty())
		windowsStack.back()->deactivate();

	auto result = std::move(windowsStack);
	windowsStack.clear();
	disposed.clear();
	return result;
}

void WindowHandler::attachAll(std::vector<std::shared_ptr<IShowActivatable>> windows)
{
	clear();

	windowsStack = std::move(windows);

	if(!windowsStack.empty())
		windowsStack.back()->activate();

	totalRedraw();
}
