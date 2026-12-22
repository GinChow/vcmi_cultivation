/*
 * StackQueue.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../lib/battle/BattleHex.h"
#include "../../lib/json/JsonNode.h"
#include "../gui/CIntObject.h"

namespace battle
{
class Unit;
}

class CLabel;
class CStack;
class IImage;
class TransparentFilledRectangle;
class CAnimImage;
class CFilledTexture;
class BattleInterface;

/// Shows the stack queue
class StackQueue : public CIntObject
{
	class StackBox : public CIntObject
	{
		StackQueue * owner;
		std::optional<uint32_t> boundUnitID;

		std::shared_ptr<CPicture> background;
		std::shared_ptr<CAnimImage> icon;
		std::shared_ptr<CLabel> amount;
		std::shared_ptr<CPicture> waitIcon;
		std::shared_ptr<CPicture> defendIcon;
		std::shared_ptr<CLabel> round;
		std::shared_ptr<TransparentFilledRectangle> roundRect;
		int tabHeight = 0;

		void show(Canvas & to) override;
		void showAll(Canvas & to) override;
		void showPopupWindow(const Point & cursorPosition) override;
		void clickPressed(const Point & cursorPosition) override;
		bool isBoundUnitHighlighted() const;

		/// battlefield hex occupied by the bound stack, or BattleHex::INVALID if none
		BattleHex getBoundUnitHex() const;

		bool largeCard = false;
		/// 整案样式：头像帧、数量（换大小卡重建时照原样放回）
		size_t iconFrame = 0;
		size_t iconGroup = 0;
		std::string amountText;
		/// 水墨样式（deskStyle 有 "ink" 段）：圆头像 + 阵营色环（当前出手再套朱砂旋环）+ 右下角人数，卡底透明
		std::shared_ptr<CIntObject> inkFace;
		std::shared_ptr<CPicture> inkRing;
		std::shared_ptr<CPicture> inkActive;
		/// 两侧布局（ink.label，2026-12-21）：头像右边写兵名，下面一条细血条（ink.bar，showAll 里现读）；都不写就只剩头像
		std::shared_ptr<CLabel> inkName;
		std::string nameText;
		bool bodyOfHero = false; ///< 这张卡是修士肉身（两侧布局写修士本名、不写人数）
		std::optional<BattleSide> unitSide;
		/// 水墨样式头像直径：给了 ink.face / ink.faceActive 用它，没给时头像占满卡片
		Point inkFaceSize() const;
		/// 整案样式：建背景、头像、数量（换大小卡时整套重建）
		void buildDesk();
		void buildInk();

	public:
		/// large：整案样式下第一格是当前出手，换大一号、朱砂框的卡图
		StackBox(StackQueue * owner, bool large = false);
		void setUnit(const battle::Unit * unit, size_t turn = 0, std::optional<ui32> currentTurn = std::nullopt);
		std::optional<uint32_t> getBoundUnitID() const;
		/// 整案样式：换成当前出手的大卡 / 普通卡（滑到队首时换），头像和数量照旧
		void setLarge(bool value);
		bool isLarge() const;
	};

	/// 整案样式的轮次牌：包角牌 + 居中“第N轮”
	class RoundPlaque : public CIntObject
	{
		std::shared_ptr<CPicture> picture;
		std::shared_ptr<CLabel> label;

	public:
		RoundPlaque(const JsonNode & style, uint32_t round);
	};

	/// 指针停在头像上时弹在头像左边的详情卡（queue.unitCard，2026-12-21 用户定：行动条只留头像，名称、人数、数值悬停才看）。
	/// 名字、哪一方、人数 / 气血 / 灵力、攻防、伤害、身法、身上状态；墨纸按状态占几行换高矮（papers 依次是 0、1、2 行）
	struct UnitCard
	{
		std::optional<uint32_t> unitId;
		Rect avatar;    ///< 头像在屏幕上的位置，卡片贴着它左边
		std::string name;
		std::string realm; ///< 修士的境界，写在名字后面
		bool ally = false;
		std::vector<std::pair<std::string, std::string>> cells; ///< 名目、数值，两列依次排
		std::vector<std::string> status;
		int sinceRead = 0; ///< 数值来自加成系统，隔一会儿才重读
	};
	UnitCard unitCard;
	std::vector<std::shared_ptr<IImage>> unitCardPapers;
	void updateUnitCard(uint32_t msPassed);
	void readUnitCard(const CStack * stack);
	std::vector<std::string> statusLines(const CStack * stack) const;
	/// 修士肉身写修士本名，其余写兵种名
	std::string unitName(const battle::Unit * unit) const;

	/// 整案样式的一件（头像卡或轮次牌）和它的滑动。按“哪一队、第几轮”认（轮次牌按轮数认），
	/// 每次刷新都从当前画着的位置滑到新位置；不再排着的滑出屏幕后删掉，新排进来的从屏幕外滑进来
	struct DeskItem
	{
		int64_t unitId = -1; ///< 轮次牌为 -1
		uint32_t round = 0; ///< 卡片：这一队在第几轮出手（绝对轮数）；轮次牌：牌上的轮数
		std::shared_ptr<CIntObject> widget;
		std::shared_ptr<StackBox> box; ///< 卡片才有（和 widget 是同一个）
		Point shown; ///< 现在画在哪（屏幕坐标，左上角）
		Point from;
		Point to;
		int delay = 0; ///< 等多少毫秒再动（补位要等离场的滑完）
		int duration = 0; ///< 0：不在动
		int elapsed = 0;
		bool leaving = false; ///< 已不在队列里，正滑出屏幕
		bool wantLarge = false; ///< 卡片：动起来那一刻换成大卡 / 普通卡
	};

	static const int QUEUE_SIZE_BIG = 10;
	std::shared_ptr<CFilledTexture> background;
	std::vector<std::shared_ptr<StackBox>> stackBoxes;
	BattleInterface & owner;
	bool jadeTheme = false;

	/// 整案样式（2026-12-04）：米色头像卡 + 石青数量牌，轮与轮之间插“第N轮”包角牌，读布局 JSON 的 "desk"/"queue" 段。
	/// 排法看 queue.layout：缺省横排在战场顶上，在卷轴战报右边与屏幕右边之间按屏幕中线居中；
	/// "column" 竖排贴屏幕右边，从 queue.y 往下排到书案上沿，放不下的不显示（2026-12-05：横排盖住最上一行的兵）。
	/// 2026-12-05 起换位带滑动（queue.slide）：出手完 / 阵亡的卡先滑出屏幕（竖排往右、横排往上），其余再补位，新排进来的同时从屏幕外滑进来
	bool desk = false;
	bool column = false;
	JsonNode deskStyle;
	/// 整排能占的范围：横排是卷轴右边到屏幕右边、高一张当前出手卡；竖排是贴右边一列、到书案上沿
	Rect deskArea;
	int deskCapacity = 1; ///< 最多几张头像卡
	std::vector<DeskItem> deskItems;
	bool deskPlaced = false; ///< 第一次排不滑，直接到位
	int leaveMs = 180;
	int moveMs = 260;
	void updateDesk();
	/// 离场 / 入场时滑到 / 滑出的那个屏幕外位置（相对目标位置的偏移）
	Point offscreenOffset(const Point & at, const Point & size) const;
	void tick(uint32_t msPassed) override;

	int32_t getSiegeShooterIconID() const;

public:
	const bool embedded;

	StackQueue(bool Embedded, BattleInterface & owner);
	/// 整案样式：queue 是 "desk"/"queue" 段，leftLimit 是卷轴战报右边（横排不压卷轴），deskTop 是书案上沿（竖排排到这里）
	StackQueue(BattleInterface & owner, const JsonNode & queue, int leftLimit, int deskTop);
	void update();
	std::optional<uint32_t> getHoveredUnitIdIfAny() const;
	/// 画悬停详情卡（屏幕坐标）。卡边是半透明的墨晕：GPU 合成时由战场层调用，软件渲染时自己在 show 里画
	void paintUnitCard(Canvas & to) const;

	void show(Canvas & to) override;
};
