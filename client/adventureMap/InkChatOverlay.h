/*
 * InkChatOverlay.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "render/Colors.h"
#include "../../lib/Point.h"
#include "../../lib/Rect.h"

VCMI_LIB_NAMESPACE_BEGIN
class JsonNode;
VCMI_LIB_NAMESPACE_END

class Canvas;
class IImage;

/// 局内叙话的墨笔样式（config/widgets/matchOverlay.json 的 "chat" 一节）：几句话共用一片左浓右淡的墨晕，
/// 时间、名字、正文分色，到时慢慢淡出；输入行是墨底金边的一条。只管排字和画，收发与按键仍归 CInGameConsole
class InkChatOverlay : boost::noncopyable
{
	/// 一行里颜色相同的一段
	struct Span
	{
		ColorRGBA color;
		std::string text;
		int x = 0;
	};
	using Line = std::vector<Span>;

	struct Message
	{
		std::vector<Line> lines;
		int width = 0;
		uint32_t ageMs = 0;
		std::unique_ptr<Canvas> picture;   ///< 淡出时才用：整句连底先画成一张，好一起变淡
		int pictureWidth = 0;              ///< 那张图按哪种宽度的墨晕画的，宽度换了要重画
	};

	/// 一种宽度的墨晕：上沿、每行一条、下沿
	struct Cloud
	{
		int width = 0;
		std::shared_ptr<IImage> top;
		std::shared_ptr<IImage> line;
		std::shared_ptr<IImage> bottom;
	};

	const JsonNode & layout;
	std::vector<Cloud> clouds;
	std::shared_ptr<IImage> inputImage;
	std::vector<Message> messages;         ///< 旧的在前
	uint32_t lifetimeMs;
	uint32_t caretMs = 0;

	Line parseLine(const std::string & text) const;
	const Cloud & cloudFor(int textWidth) const;
	double opacityOf(const Message & message) const;
	/// 一句话和它底下的墨晕；at 是墨晕的左上角
	void drawMessage(Canvas & to, const Message & message, const Cloud & cloud, const Point & at) const;
	void drawInput(Canvas & to, const Rect & area, const std::string & entered) const;

public:
	InkChatOverlay(const JsonNode & layout, uint32_t lifetimeMs);
	~InkChatOverlay();

	/// 模组给了布局时建一份，否则返回空（仍用原版的绿字）
	static std::unique_ptr<InkChatOverlay> create(uint32_t lifetimeMs);

	void add(const std::string & time, const std::string & sender, const std::string & text);
	void clear();

	/// 消息变老；正在打字时不变老。返回这段时间里有没有消息撤走
	bool tick(uint32_t msPassed, bool entering);

	/// 输入行的位置（逻辑坐标）：大地图上在麾下栏上面，斗法里在书案上面
	Rect inputArea(bool onMap) const;

	/// entered：正在打的字（末尾带光标“_”），没在打字时为空
	void show(Canvas & to, bool onMap, const std::string & entered);
};
