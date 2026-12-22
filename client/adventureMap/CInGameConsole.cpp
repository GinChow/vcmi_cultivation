/*
 * CInGameConsole.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "CInGameConsole.h"

#include "../CPlayerInterface.h"
#include "../CServerHandler.h"
#include "../GameChatHandler.h"
#include "../ClientCommandManager.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/WindowHandler.h"
#include "../gui/Shortcut.h"
#include "../gui/TextAlignment.h"
#include "events/InputHandler.h"
#include "events/NotificationHandler.h"
#include "media/ISoundPlayer.h"
#include "render/Colors.h"
#include "render/Canvas.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"
#include "AdventureMapInterface.h"
#include "InkChatOverlay.h"
#include "../windows/CMessage.h"

#include "../../lib/CConfigHandler.h"
#include "../../lib/CThreadHelper.h"
#include "../../lib/texts/MetaString.h"
#include "../../lib/texts/TextOperations.h"

namespace
{
	// 大地图左下角输入行（逻辑像素）：离地图区左、下边的距离，框高，最宽，字离框左缘（含石绿签条）
	constexpr int inputMargin = 10;
	constexpr int inputHeight = 26;
	constexpr int inputMaxWidth = 480;
	constexpr int inputPadding = 12;
	// 聊天消息行高，以及最后一条消息和输入框之间的空隙
	constexpr int messageLineHeight = 20;
	constexpr int messageGap = 6;

	// 青绿金碧：宣纸底（略透出地图）、泥金边、石绿签条、正文深褐墨
	const ColorRGBA inputPaper(240, 230, 205, 235);
	const ColorRGBA inputGold(176, 138, 66, 255);
	const ColorRGBA inputJade(34, 118, 86, 255);
	const ColorRGBA inputInk(42, 38, 32, 255);
}

CInGameConsole::CInGameConsole()
	: CIntObject(KEYBOARD | TIME | TEXTINPUT)
	, prevEntDisp(-1)
	, ink(InkChatOverlay::create(defaultTimeout))
{
	setRedrawParent(true);
}

CInGameConsole::~CInGameConsole() = default;

void CInGameConsole::showAll(Canvas & to)
{
	show(to);
}

void CInGameConsole::show(Canvas & to)
{
	if (GAME->interface()->cingconsole != this)
		return;

	if(ink)
	{
		ink->show(to, onAdventureMap(), ownInputLine ? enteredText : "");
		return;
	}

	if(onAdventureMap())
	{
		// 大地图上：消息贴着左下角输入行的上沿往上排，左缘和输入行里的字对齐
		const Rect input = adventureInputArea();
		int lineY = input.y - messageGap - static_cast<int>(texts.size()) * messageLineHeight;

		for(const auto & text : texts)
		{
			to.drawText(Point(input.x + inputPadding, lineY), FONT_MEDIUM, Colors::GREEN, ETextAlignment::TOPLEFT, text.text);
			lineY += messageLineHeight;
		}

		if(ownInputLine && isEnteringText())
			drawInputLine(to, input);
		return;
	}

	int number = 0;

	for(auto & text : texts)
	{
		Point leftBottomCorner(0, pos.h);
		Point textPosition(leftBottomCorner.x + 50, leftBottomCorner.y - texts.size() * 20 - 80 + number * 20);

		to.drawText(pos.topLeft() + textPosition, FONT_MEDIUM, Colors::GREEN, ETextAlignment::TOPLEFT, text.text);
		number++;
	}
}

void CInGameConsole::deactivate()
{
	// 自己画的输入行没挂在状态栏上，状态栏失活时不会替它收尾：大地图或战斗被窗口盖住（随之让控制台失活）时在这里放弃输入
	if(ownInputLine && isEnteringText())
		endEnteringText(false);

	CIntObject::deactivate();
}

bool CInGameConsole::onAdventureMap() const
{
	return adventureInt && pos.topLeft() == adventureInt->pos.topLeft() && pos.dimensions() == adventureInt->pos.dimensions();
}

Rect CInGameConsole::ownInputArea() const
{
	return ink ? ink->inputArea(onAdventureMap()) : adventureInputArea();
}

Rect CInGameConsole::adventureInputArea() const
{
	const Rect terrain = adventureInt->terrainAreaPixels();
	const int width = std::min(inputMaxWidth, terrain.w - 2 * inputMargin);
	int bottom = terrain.y + terrain.h - inputMargin;

	// 性能角标（帧率、时间）开着且放在左下角时，它画在所有界面之上，输入框抬到它上面，免得字被盖住
	const auto & overlay = settings["video"]["performanceOverlay"];
	if(overlay["show"].Bool() && overlay["edge"].String() == "bottomleft")
	{
		const int overlayHeight = static_cast<int>(ENGINE->renderHandler().loadFont(FONT_SMALL)->getLineHeight()) + 2;
		const int overlayTop = ENGINE->screenDimensions().y - static_cast<int>(overlay["marginTopBottom"].Integer()) - overlayHeight;
		bottom = std::min(bottom, overlayTop - 4);
	}

	return Rect(terrain.x + inputMargin, bottom - inputHeight, width, inputHeight);
}

void CInGameConsole::drawInputLine(Canvas & to, const Rect & area) const
{
	// GPU 合成时地图区是每帧新挖的透明洞，这里直接写半透明宣纸色（不混合），叠到地图上
	to.drawColor(area, inputPaper);
	to.drawBorder(area, inputGold);
	to.drawColor(Rect(area.x + 1, area.y + 1, 3, area.h - 2), inputJade);

	const auto & font = ENGINE->renderHandler().loadFont(FONT_MEDIUM);
	const int textWidth = area.w - inputPadding - 6;

	// 太长时从开头删字，保证末尾的光标“_”始终看得见
	std::string shown = enteredText;
	while(!shown.empty() && static_cast<int>(font->getStringWidth(shown)) > textWidth)
		shown.erase(0, std::max<size_t>(1, TextOperations::getUnicodeCharacterSize(shown[0])));

	const int textY = area.y + (area.h - static_cast<int>(font->getLineHeight())) / 2;
	to.drawText(Point(area.x + inputPadding, textY), FONT_MEDIUM, inputInk, ETextAlignment::TOPLEFT, shown);
}

void CInGameConsole::beginInputTarget()
{
	if(ink || onAdventureMap())
	{
		ownInputLine = true;
		ENGINE->input().startTextInput(ownInputArea());
		ENGINE->windows().totalRedraw();
		return;
	}

	currentStatusBar = ENGINE->statusbar();
	ENGINE->statusbar()->setEnteringMode(true);
	ENGINE->statusbar()->setEnteredText(enteredText);
}

void CInGameConsole::endInputTarget()
{
	if(ownInputLine)
	{
		ownInputLine = false;
		ENGINE->input().stopTextInput();
		ENGINE->windows().totalRedraw();
		return;
	}

	auto statusbar = currentStatusBar.lock();
	assert(statusbar);

	if (statusbar)
		statusbar->setEnteringMode(false);

	currentStatusBar.reset();
}

void CInGameConsole::tick(uint32_t msPassed)
{
	if(ink)
	{
		if(ink->tick(msPassed, isEnteringText()))
			ENGINE->windows().totalRedraw();
		return;
	}

	// Check whether text input is active - we want to keep recent messages visible during this period
	if(isEnteringText())
		return;

	size_t sizeBefore = texts.size();

	for(auto & text : texts)
		text.timeOnScreen += msPassed;

	vstd::erase_if(
				texts,
				[&](const auto & value)
	{
		return value.timeOnScreen > defaultTimeout;
	}
	);

	if(sizeBefore != texts.size())
		ENGINE->windows().totalRedraw(); // FIXME: ingame console has no parent widget set
}

void CInGameConsole::addMessageSilent(const std::string & timeFormatted, const std::string & senderName, const std::string & messageText)
{
	if(ink)
	{
		ink->add(timeFormatted, senderName, messageText);
		return;
	}

	MetaString formatted = MetaString::createFromRawString("[%s] %s: %s");
	formatted.replaceRawString(timeFormatted);
	formatted.replaceRawString(senderName);
	formatted.replaceRawString(messageText);

	// Maximum width for a text line is limited by:
	// 1) width of adventure map terrain area, for when in-game console is on top of advmap
	// 2) width of castle/battle window (fixed to 800) when this window is open
	// 3) arbitrary selected left and right margins
	int maxWidth = std::min( 800, adventureInt->terrainAreaPixels().w) - 100;

	auto splitText = CMessage::breakText(formatted.toString(&GAME->translator()), maxWidth, FONT_MEDIUM);

	for(const auto & entry : splitText)
		texts.push_back({entry, 0});

	while(texts.size() > maxDisplayedTexts)
		texts.erase(texts.begin());
}

void CInGameConsole::addMessage(const std::string & timeFormatted, const std::string & senderName, const std::string & messageText)
{
	addMessageSilent(timeFormatted, senderName, messageText);

	NotificationHandler::notify(senderName + ": " + messageText);

	ENGINE->windows().totalRedraw(); // FIXME: ingame console has no parent widget set

	int volume = ENGINE->sound().getVolume();
	if(volume == 0)
		ENGINE->sound().setVolume(settings["general"]["sound"].Integer());
	int handle = ENGINE->sound().playSound(AudioPath::builtin("CHAT"));
	if(volume == 0)
		ENGINE->sound().setCallback(handle, [&]() { if(!ENGINE->screenHandler().hasFocus()) ENGINE->sound().setVolume(0); });
}

bool CInGameConsole::captureThisKey(EShortcut key)
{
	if (!isEnteringText())
		return false;

	switch (key)
	{
		case EShortcut::GLOBAL_ACCEPT:
		case EShortcut::GLOBAL_CANCEL:
		case EShortcut::GAME_ACTIVATE_CONSOLE:
		case EShortcut::GLOBAL_BACKSPACE:
		case EShortcut::MOVE_UP:
		case EShortcut::MOVE_DOWN:
			return true;

		default:
			return false;
	}
}

void CInGameConsole::keyPressed (EShortcut key)
{
	if (GAME->interface()->cingconsole != this)
		return;

	if(!isEnteringText() && key != EShortcut::GAME_ACTIVATE_CONSOLE)
		return; //because user is not entering any text

	switch(key)
	{
	case EShortcut::GLOBAL_CANCEL:
		if(!enteredText.empty())
			endEnteringText(false);
		break;

	case EShortcut::GAME_ACTIVATE_CONSOLE:
		if(!enteredText.empty())
			endEnteringText(false);
		else
			startEnteringText();
		break;

	case EShortcut::GLOBAL_ACCEPT:
		{
			if(!enteredText.empty())
			{
				bool anyTextExceptCaret = enteredText.size() > 1;
				endEnteringText(anyTextExceptCaret);
			}
			break;
		}
	case EShortcut::GLOBAL_BACKSPACE:
		{
			if(enteredText.size() > 1)
			{
				TextOperations::trimRightUnicode(enteredText,2);
				enteredText += '_';
				refreshEnteredText();
			}
			break;
		}
	case EShortcut::MOVE_UP:
		{
			if(previouslyEntered.empty())
				break;

			if(prevEntDisp == -1)
			{
				prevEntDisp = static_cast<int>(previouslyEntered.size() - 1);
				enteredText = previouslyEntered[prevEntDisp] + "_";
				refreshEnteredText();
			}
			else if( prevEntDisp > 0)
			{
				--prevEntDisp;
				enteredText = previouslyEntered[prevEntDisp] + "_";
				refreshEnteredText();
			}
			break;
		}
	case EShortcut::MOVE_DOWN:
		{
			if(prevEntDisp != -1 && prevEntDisp+1 < previouslyEntered.size())
			{
				++prevEntDisp;
				enteredText = previouslyEntered[prevEntDisp] + "_";
				refreshEnteredText();
			}
			else if(prevEntDisp+1 == previouslyEntered.size()) //useful feature
			{
				prevEntDisp = -1;
				enteredText = "_";
				refreshEnteredText();
			}
			break;
		}
	}
}

void CInGameConsole::textInputted(const std::string & inputtedText)
{
	if (GAME->interface()->cingconsole != this)
		return;

	if(!isEnteringText())
		return;

	enteredText.resize(enteredText.size()-1);

	enteredText += inputtedText;
	enteredText += "_";

	refreshEnteredText();
}

void CInGameConsole::textEdited(const std::string & inputtedText)
{
 //do nothing here
}

void CInGameConsole::showRecentChatHistory()
{
	auto const & history = GAME->server().getGameChat().getChatHistory();

	texts.clear();
	if(ink)
		ink->clear();

	int entriesToShow = std::min<int>(maxDisplayedTexts, history.size());
	int firstEntryToShow = history.size() - entriesToShow;

	for (int i = firstEntryToShow; i < history.size(); ++i)
		addMessageSilent(history[i].dateFormatted, history[i].senderName, history[i].messageText);

	ENGINE->windows().totalRedraw();
}

void CInGameConsole::startEnteringText()
{
	if (!isActive())
		return;

	if(isEnteringText())
	{
		// force-reset text input to re-show on-screen keyboard
		endInputTarget();
		beginInputTarget();
		return;
	}

	assert(currentStatusBar.expired());//effectively, nullptr check

	enteredText = "_";

	beginInputTarget();

	showRecentChatHistory();
}

void CInGameConsole::endEnteringText(bool processEnteredText)
{
	prevEntDisp = -1;
	if(processEnteredText)
	{
		std::string txt = enteredText.substr(0, enteredText.size()-1);
		previouslyEntered.push_back(txt);

		if(txt.at(0) == '/')
		{
			//some commands like gosolo don't work when executed from GUI thread
			auto threadFunction = [=]()
			{
				setThreadName("processCommand");
				ClientCommandManager commandController;
				commandController.processCommand(txt.substr(1), true);
			};

			std::thread clientCommandThread(threadFunction);
			clientCommandThread.detach();
		}
		else
			GAME->server().getGameChat().sendMessageGameplay(txt);
	}
	enteredText.clear();

	endInputTarget();
}

void CInGameConsole::refreshEnteredText()
{
	if(ownInputLine)
	{
		// GPU 合成时地图区每帧重挖透明洞，下一帧自然按新字重画；软件渲染下地图只补画变了的图块，旧字要整屏重画才擦得掉
		if(!ENGINE->screenHandler().isGpuRenderingEnabled())
			ENGINE->windows().totalRedraw();
		return;
	}

	auto statusbar = currentStatusBar.lock();
	assert(statusbar);

	if (statusbar)
		statusbar->setEnteredText(enteredText);
}

bool CInGameConsole::isEnteringText() const
{
	return !enteredText.empty();
}
