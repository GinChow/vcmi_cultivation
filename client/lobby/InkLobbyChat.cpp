/*
 * InkLobbyChat.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "InkLobbyChat.h"

#include "InkLobbyPopups.h"
#include "InkLobbyWidgets.h"
#include "OptionsTab.h"

#include "../CServerHandler.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../globalLobby/GlobalLobbyClient.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../mainmenu/InkConnectWidgets.h"
#include "../widgets/Buttons.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/Slider.h"
#include "../widgets/TextControls.h"
#include "../widgets/WidgetLayout.h"
#include "media/ISoundPlayer.h"
#include "render/Colors.h"
#include "render/IFont.h"
#include "render/IRenderHandler.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/entities/faction/CTown.h"
#include "../../lib/entities/faction/CTownHandler.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/network/NetworkDiscovery.h"
#include "../../lib/networkPacks/PacksForLobby.h"
#include "../../lib/serializer/GameConnection.h"

namespace
{
/// 引擎和服务器往大厅里发通知时用的名字
const std::string SYSTEM_SENDER = "System";
constexpr int SEAT_COLUMNS = 2;
constexpr int SEAT_SWATCH = 12;
/// 不断行的空格：折行时先找空格断，用普通空格会把时间、名字孤零零留在上一行
const std::string NBSP = "\u00A0";

/// 人写的字里可能有花括号，原样放进去会被当成上色标记。
/// 汉字随处可断，夹在里头的空格反而会让一行早早折掉，所以含汉字时也换成不断行的空格
std::string escaped(std::string text)
{
	boost::replace_all(text, "{", "｛");
	boost::replace_all(text, "}", "｝");
	if(std::ranges::any_of(text, [](char symbol){ return static_cast<unsigned char>(symbol) >= 0x80; }))
		boost::replace_all(text, " ", NBSP);
	return text;
}

std::string colored(const JsonNode & color, const std::string & text)
{
	return "{" + color.String() + "|" + text + "}";
}

/// 坐了哪一家；没有座次时为 CANNOT_DETERMINE
PlayerColor seatOf(PlayerConnectionID player)
{
	for(const auto & [color, settings] : GAME->server().si->playerInfos)
		if(vstd::contains(settings.connectedPlayerIDs, player))
			return color;
	return PlayerColor::CANNOT_DETERMINE;
}
}

InkLobbyChat::InkLobbyChat(const JsonNode & layout)
	: CIntObject(KEYBOARD)
	, layout(layout)
{
	OBJECT_CONSTRUCTION;
	page = InkLobby::picture(layout["page"]);

	// 回车、退出键由本页先接，输入框自己不再收键盘
	input = std::make_shared<InkConnectInput>(layout["input"]);
	input->removeUsedEvents(KEYBOARD);
	input->removeFocus();
	buttonSend = addButton(layout["send"], "send", [this](){ send(); }, EShortcut::NONE);
	addTools();
	showLog(false);
}

std::shared_ptr<CButton> InkLobbyChat::addButton(const JsonNode & node, const std::string & key, const std::function<void()> & callback, EShortcut shortcut)
{
	auto button = std::make_shared<CButton>(WidgetLayout::point(node, Point()), AnimationPath::fromJson(node["image"]), CButton::tooltipLocalized("vcmi.inkLobby.network." + key), callback, shortcut);
	button->setHoverable(true);
	return button;
}

void InkLobbyChat::addTools()
{
	const JsonNode & nodes = layout["tools"];
	tools.push_back(addButton(nodes["coin"], "coin", [this](){ draw(LobbyPvPAction::COIN); }, EShortcut::LOBBY_FLIP_COIN));
	tools.push_back(addButton(nodes["town"], "town", [this](){ draw(LobbyPvPAction::RANDOM_TOWN); }, EShortcut::LOBBY_RANDOM_TOWN));
	tools.push_back(addButton(nodes["versus"], "versus", [this](){ draw(LobbyPvPAction::RANDOM_TOWN_VS); }, EShortcut::LOBBY_RANDOM_TOWN_VS));
	tools.push_back(addButton(nodes["pool"], "pool", [this](){ openPool(); }, EShortcut::NONE));
	tools.push_back(addButton(nodes["handicap"], "handicap", []()
	{
		if(GAME->server().isHost())
			ENGINE->windows().createAndPushWindow<OptionsTab::HandicapWindow>();
	}, EShortcut::LOBBY_HANDICAP));

	if(GAME->server().inLobbyRoom())
	{
		tools.push_back(addButton(layout["room"]["invite"], "invite", [](){ GAME->server().getGlobalLobby().activateRoomInviteInterface(); }, EShortcut::LOBBY_INVITE_PLAYERS));
		tools.push_back(addButton(layout["room"]["back"], "back", [](){ GAME->server().getGlobalLobby().activateInterface(); }, EShortcut::MAIN_MENU_LOBBY));
	}
}

void InkLobbyChat::draw(uint8_t action) const
{
	LobbyPvPAction request;
	request.action = static_cast<LobbyPvPAction::EAction>(action);
	request.bannedTowns.assign(bannedTowns.begin(), bannedTowns.end());
	GAME->server().sendLobbyPack(request);
}

void InkLobbyChat::openPool()
{
	std::vector<InkChoice> choices;
	std::vector<FactionID> towns;
	std::set<int> picked;
	for(const auto & town : LIBRARY->townh->getDefaultAllowed())
	{
		const auto * faction = town.toFaction();
		if(!bannedTowns.count(town))
			picked.insert(static_cast<int>(choices.size()));
		choices.push_back({faction->getNameTranslated(), "", InkCard::iconPainter(AnimationPath::builtin("ITPT"), faction->town->clientInfo.icons[true][false]),
			[faction](InkCard & card){ card.showFaction(*faction); }, {}});
		towns.push_back(town);
	}
	ENGINE->windows().createAndPushWindow<InkPicker>(InkLobby::popupStyle()["picker"]["list"], InkLobby::text("network.pool.hover"), InkLobby::text("network.pool.subtitle"), std::move(choices), picked, [this, towns](const std::set<int> & chosen)
	{
		// 一家都不留就没得抽了，当没改过
		if(chosen.empty())
			return;
		bannedTowns.clear();
		for(int i = 0; i < static_cast<int>(towns.size()); ++i)
			if(!chosen.count(i))
				bannedTowns.insert(towns[i]);
	});
}

void InkLobbyChat::addSeats(int humanSlots)
{
	const JsonNode & node = layout["seats"];
	const auto & players = GAME->server().playerNames;
	const GameConnectionID host = GAME->server().hostClientId;
	const GameConnectionID mine = GAME->server().logicConnection->connectionID;
	const int rows = static_cast<int>(layout["logs"].Vector().at(logSize)["rows"].Integer());

	parts.push_back(WidgetLayout::label(node["title"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::format("network.seats", {std::to_string(players.size())})));
	if(GAME->server().isHost() && GAME->server().serverMode == EServerMode::LOCAL)
	{
		// 局域网做东：把登门要填的地址写出来，好报给别人
		static const auto addresses = ServerDiscovery::ipAddresses();
		if(!addresses.empty())
			parts.push_back(WidgetLayout::label(node["side"], Point(), FONT_TINY, ETextAlignment::TOPRIGHT, Colors::WHITE,
				InkLobby::format("network.address", {addresses.front(), std::to_string(GAME->server().getLocalPort())})));
	}

	const auto cellAt = [&node](int index)
	{
		return WidgetLayout::point(node, Point()) + Point(static_cast<int>(node["column"].Integer()) * (index % SEAT_COLUMNS), static_cast<int>(node["row"].Integer()) * (index / SEAT_COLUMNS));
	};
	const int cells = rows * SEAT_COLUMNS;
	int index = 0;
	for(const auto & [id, player] : players)
	{
		if(index >= cells)
			break;
		const Point at = cellAt(index++);
		const Point flagAt = at + WidgetLayout::point(node["flag"], Point());
		const PlayerColor seat = seatOf(id);
		if(seat.isValidPlayer())
			parts.push_back(std::make_shared<TransparentFilledRectangle>(Rect(flagAt, Point(SEAT_SWATCH, SEAT_SWATCH)), InkLobby::playerColor(seat)));
		else
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["flag"]["none"]), flagAt));

		auto name = WidgetLayout::label(node["name"], Point(), FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE, player.name);
		name->moveBy(at);
		if(player.connection == mine)
			name->color = WidgetLayout::color(node["name"]["mineColor"], Colors::WHITE);
		parts.push_back(name);
		if(player.connection == host)
		{
			const int width = std::min<int>(static_cast<int>(name->getWidth()), static_cast<int>(node["name"]["maxWidth"].Integer()));
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["host"]["image"]),
				at + WidgetLayout::point(node["name"], Point()) + Point(width, 0) + WidgetLayout::point(node["host"], Point())));
		}
	}
	for(; index < std::min(cells, humanSlots); ++index)
	{
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(node["flag"]["none"]), cellAt(index) + WidgetLayout::point(node["flag"], Point())));
		auto empty = WidgetLayout::label(node["empty"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, InkLobby::text("network.seatEmpty"));
		empty->moveBy(cellAt(index));
		parts.push_back(empty);
	}
}

void InkLobbyChat::update(const std::string & title, const std::string & spec, int humanSlots)
{
	OBJECT_CONSTRUCTION;
	parts.clear();

	const auto & sizes = layout["logs"].Vector();
	size_t fitting = 0;
	while(fitting + 1 < sizes.size() && sizes[fitting]["rows"].Integer() * SEAT_COLUMNS < static_cast<int>(GAME->server().playerNames.size()))
		++fitting;
	if(fitting != logSize)
	{
		logSize = fitting;
		showLog(true);
	}

	parts.push_back(WidgetLayout::label(layout["name"], Point(), FONT_BIG, ETextAlignment::TOPLEFT, Colors::WHITE, title));
	parts.push_back(WidgetLayout::label(layout["spec"], Point(), FONT_TINY, ETextAlignment::TOPLEFT, Colors::WHITE, spec));
	parts.push_back(InkLobby::picture(sizes[logSize]["rule"]));
	addSeats(humanSlots);
	if(!tools.empty())
		tools.at(4)->block(!GAME->server().isHost());
	redraw();
}

void InkLobbyChat::addMessage(const std::string & sender, const std::string & text, const std::string & time)
{
	ENGINE->sound().playSound(AudioPath::builtin("CHAT"));

	const JsonNode & style = layout["text"];
	std::string line = colored(style["timeColor"], time) + NBSP;
	if(sender == SYSTEM_SENDER)
		line += colored(style["systemColor"], escaped(text));
	else
	{
		const auto & players = GAME->server().playerNames;
		const auto mine = GAME->server().logicConnection->connectionID;
		const bool own = std::ranges::any_of(players, [&sender, mine](const auto & player){ return player.second.connection == mine && player.second.name == sender; });
		line += colored(style[own ? "mineColor" : "nameColor"], escaped(sender)) + NBSP + escaped(text);
	}
	messages.push_back(line);
	while(messages.size() > static_cast<size_t>(style["maxMessages"].Integer()))
		messages.pop_front();

	// 正往回翻着看旧话时不往下跳
	const bool reading = log && log->slider && log->slider->getValue() < log->slider->getAmount() - log->slider->getCapacity();
	showLog(reading);
	redraw();
}

void InkLobbyChat::showLog(bool keepPosition)
{
	OBJECT_CONSTRUCTION;
	const int position = log && log->slider ? log->slider->getValue() : 0;
	const JsonNode & size = layout["logs"].Vector().at(logSize);
	const JsonNode & style = layout["text"];
	const EFonts font = WidgetLayout::font(style["font"], FONT_TINY);
	// 高度取整行，翻到底时顶上不露半行字
	Rect area = WidgetLayout::rect(size["area"], Rect());
	area.h -= area.h % static_cast<int>(ENGINE->renderHandler().loadFont(font)->getLineHeight());
	log = std::make_shared<CTextBox>(boost::algorithm::join(messages, "\n"), area, CSlider::BROWN, font, ETextAlignment::TOPLEFT, WidgetLayout::color(style["color"], Colors::WHITE));
	if(!log->slider)
		return;
	WidgetLayout::applySliderSkin(log->slider, size["slider"]);
	if(keepPosition)
		log->slider->scrollTo(position);
	else
		log->slider->scrollToMax();
}

void InkLobbyChat::send()
{
	const std::string text = input->getText();
	if(boost::algorithm::trim_copy(text).empty())
		return;
	GAME->server().sendMessage(text);
	input->setText("");
	input->refreshDecoration();
}

void InkLobbyChat::focusInput()
{
	input->giveFocus();
}

void InkLobbyChat::leaveInput()
{
	input->removeFocus();
}

bool InkLobbyChat::captureThisKey(EShortcut key)
{
	// 正打着字：回车是说出去、退出键是收起光标，都不该开局或退出大厅
	return input->hasFocus() && (key == EShortcut::GLOBAL_ACCEPT || key == EShortcut::GLOBAL_CANCEL || key == EShortcut::GLOBAL_BACKSPACE);
}

void InkLobbyChat::keyPressed(EShortcut key)
{
	if(!input->hasFocus())
		return;
	if(key == EShortcut::GLOBAL_ACCEPT)
		send();
	else if(key == EShortcut::GLOBAL_CANCEL)
		leaveInput();
	else if(key != EShortcut::GLOBAL_MOVE_FOCUS)
		input->keyPressed(key);
}
