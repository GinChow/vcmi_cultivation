/*
 * CultivationWindows.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CultivationWindows.h"

#include "../GUIClasses.h"
#include "../../CPlayerInterface.h"
#include "../../GameEngine.h"
#include "../../GameInstance.h"
#include "../../gui/Shortcut.h"
#include "../../gui/WindowHandler.h"
#include "../../render/Colors.h"
#include "../../widgets/Buttons.h"
#include "../../widgets/GraphicalPrimitiveCanvas.h"
#include "../../widgets/Images.h"
#include "../../widgets/Slider.h"
#include "../../widgets/TextControls.h"
#include "../../widgets/WidgetLayout.h"

#include "../../../lib/CCreatureHandler.h"
#include "../../../lib/CPlayerState.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/callback/CCallback.h"
#include "../../../lib/cultivation/CultivationLogic.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/CGTownInstance.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/networkPacks/PacksForServer.h"

namespace
{
const ColorRGBA buttonColor(70, 52, 28, 220);
const ColorRGBA buttonLine(200, 170, 110, 255);
const ColorRGBA disabledColor(40, 40, 40, 200);
const ColorRGBA disabledLine(110, 110, 110, 255);

std::string creatureName(const CreatureID & creature)
{
	return creature.hasValue() ? creature.toCreature()->getNamePluralTranslated() : std::string("?");
}

std::string elementName(int element)
{
	static const std::vector<std::string> names = {"金", "木", "水", "火", "土"};
	return element >= 0 && element < static_cast<int>(names.size()) ? names[element] : std::string("未定");
}

void send(CultivationAction & action)
{
	GAME->interface()->cb->cultivationAction(action);
}

/// 等级写成汉字（一到九），超出时用阿拉伯数字
std::string numeral(int value)
{
	static const std::vector<std::string> digits = {"零", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
	return value >= 0 && value < static_cast<int>(digits.size()) ? digits[value] : std::to_string(value);
}

/// 英雄至少留一支部队：本次最多能拿走几人
int movableCount(const CArmedInstance * army, SlotID slot)
{
	int count = army->getStack(slot).getCount();
	if(army->stacksCount() == 1 && army->needsLastStack())
		count -= 1;
	return std::max(0, count);
}
}

namespace CultivationUI
{
std::string resourceText(const ResourceSet & resources)
{
	std::string result;
	for(GameResID res : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		if(resources[res] == 0)
			continue;
		if(!result.empty())
			result += "、";
		result += res.toResource()->getNameTranslated() + " " + std::to_string(resources[res]);
	}
	return result.empty() ? std::string("无") : result;
}

std::string realmName(int realm)
{
	static const std::vector<std::string> names = {"凡人", "炼气", "筑基", "金丹", "元婴", "化神"};
	return realm >= 0 && realm < static_cast<int>(names.size()) ? names[realm] : std::to_string(realm);
}

/// 研究资格里英雄境界的要求（按规则表 research.realmHeroReq 生成）：一般是“修士低一境”，例外逐条写出，如“化神只需金丹修士”
static std::string researchHeroRule(const CultivationRules & rules)
{
	std::string result = "各境需修士低一境";
	for(int realm = 1; realm < rules.realmCount(); ++realm)
	{
		const int req = rules.researchHeroRequirement(realm);
		if(req != realm - 1)
			result += "，" + realmName(realm) + "只需" + realmName(std::max(1, req)) + "修士";
	}
	return result;
}

static const JsonNode & skinNode()
{
	return WidgetLayout::cached("config/widgets/cultivationWindows.json");
}

bool skinned()
{
	return skinNode()["panels"].isStruct();
}

ImagePath panelImage(const std::string & key)
{
	return skinned() ? WidgetLayout::image(skinNode()["panels"][key]["image"], ImagePath()) : ImagePath();
}

int windowOptions()
{
	return skinned() ? (CWindowObject::BACKGROUND_ALPHA | CWindowObject::SHADOW_DISABLED) : CWindowObject::BORDERED;
}
}

namespace
{
/// 换皮版控件：都挂在调用时的 OBJECT_CONSTRUCTION 父对象上，存进 content 以便重排时整体清掉
class SkinPainter
{
	std::vector<std::shared_ptr<CIntObject>> & content;
	const JsonNode & node;

public:
	explicit SkinPainter(std::vector<std::shared_ptr<CIntObject>> & content)
		: content(content)
		, node(WidgetLayout::cached("config/widgets/cultivationWindows.json"))
	{
	}

	ColorRGBA color(const std::string & name) const
	{
		static const std::map<std::string, ColorRGBA> fallback = {
			{"ink", ColorRGBA(44, 40, 36)}, {"gray", ColorRGBA(112, 104, 94)}, {"light", ColorRGBA(244, 240, 232)},
			{"cinnabar", ColorRGBA(160, 40, 30)}, {"jade", ColorRGBA(46, 120, 92)}, {"heading", ColorRGBA(28, 64, 60)},
			{"title", ColorRGBA(240, 224, 178)}, {"gold", ColorRGBA(176, 138, 66)}};
		auto it = fallback.find(name);
		return WidgetLayout::color(node["colors"][name], it != fallback.end() ? it->second : ColorRGBA(44, 40, 36));
	}

	void picture(const JsonNode & image, int x, int y)
	{
		ImagePath path = WidgetLayout::image(image, ImagePath());
		if(!path.empty())
			content.push_back(std::make_shared<CPicture>(path, Point(x, y)));
	}

	void text(int x, int y, const std::string & str, const std::string & colorName = "ink", EFonts font = FONT_SMALL, ETextAlignment align = ETextAlignment::TOPLEFT)
	{
		content.push_back(std::make_shared<CLabel>(x, y, font, align, color(colorName), str));
	}

	void paragraph(const Rect & area, const std::string & str, const std::string & colorName = "ink", ETextAlignment align = ETextAlignment::TOPLEFT)
	{
		content.push_back(std::make_shared<CMultiLineLabel>(area, FONT_SMALL, align, color(colorName), str));
	}

	/// 顶部题签牌（尺寸由布局 titleBandSize 给，缺省 340×44），字居中，颜色 title
	void title(int windowWidth, const std::string & str, EFonts font = FONT_BIG)
	{
		int w = node["titleBandSize"]["w"].isNumber() ? static_cast<int>(node["titleBandSize"]["w"].Integer()) : 340;
		int h = node["titleBandSize"]["h"].isNumber() ? static_cast<int>(node["titleBandSize"]["h"].Integer()) : 44;
		picture(node["titleBand"], windowWidth / 2 - w / 2, 6);
		text(windowWidth / 2, 6 + h / 2, str, "title", font, ETextAlignment::CENTER);
	}

	/// 小标题：行首菱形 + 深石青字，下面一条泥金分隔线（布局没给 subBullet 时退回旧的墨块样式）
	void subTitle(int x, int y, const std::string & str)
	{
		if(node["subBullet"].isNull())
		{
			picture(node["subBand"], x, y);
			text(x + 70, y + 14, str, "light", FONT_MEDIUM, ETextAlignment::CENTER);
			return;
		}
		picture(node["subBullet"], x + 2, y + 6);
		text(x + 26, y + 14, str, "heading", FONT_MEDIUM, ETextAlignment::CENTERLEFT);
		picture(node["subDivider"], x, y + 28);
	}

	/// 卡片底：batch / batchPaused / row / merc（布局没给时什么都不画）
	void card(int x, int y, const std::string & kind)
	{
		picture(node["cards"][kind], x, y);
	}

	void vDivider(int x, int y)
	{
		picture(node["vDivider"], x - 4, y);
	}

	/// kind：primary（朱砂）、secondary（墨团）、smallPrimary、smallSecondary
	/// key：快捷键（关闭 / 取消用 GLOBAL_CANCEL，即 Esc；确定用 GLOBAL_ACCEPT，即回车）
	void button(int x, int y, const std::string & kind, const std::string & label, std::function<void()> callback, bool enabled = true, EShortcut key = {})
	{
		auto b = std::make_shared<CButton>(Point(x, y), WidgetLayout::animation(node["buttons"][kind], AnimationPath()), CButton::tooltip(), callback, key);
		b->setTextOverlay(label, kind.find("small") == 0 ? FONT_SMALL : FONT_MEDIUM, color("light"));
		b->block(!enabled);
		content.push_back(b);
	}

	/// 头像框（44×44，右下角带人数墨块）+ 兵种小头像；frame：normal / selected / paused
	void portrait(int x, int y, const CreatureID & creature, int count, const std::string & frame = "normal")
	{
		picture(node["frames"][frame], x, y);
		if(creature.hasValue())
			content.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), creature.toCreature()->getIconIndex(), Rect(x + 8, y + 6, 28, 28)));
		if(count > 0)
			text(x + 36, y + 36, std::to_string(count), "light", FONT_TINY, ETextAlignment::CENTER);
	}

	void seal(int x, int y, const std::string & schoolName, bool researched)
	{
		picture(node["seals"][schoolName][researched ? "normal" : "unresearched"], x, y);
	}

	/// kind：researched / running / available / locked / turnDone / turnLeft
	void bead(int x, int y, const std::string & kind)
	{
		picture(node["beads"][kind], x, y);
	}

	void rowHighlight(int x, int y)
	{
		picture(node["rowHighlight"], x, y);
	}

	void unresearchedSeal(int x, int y)
	{
		picture(node["unresearchedSeal"], x, y);
	}

	const JsonNode & slider() const
	{
		return node["slider"];
	}
};
}

// ---------------------------------------------------------------------------
// 文字按钮

CultivationButton::CultivationButton(const Rect & area, const std::string & text, std::function<void()> callback, bool enabled)
	: callback(std::move(callback))
	, enabled(enabled)
{
	OBJECT_CONSTRUCTION;
	pos += area.topLeft();
	pos.w = area.w;
	pos.h = area.h;
	back = std::make_shared<TransparentFilledRectangle>(Rect(0, 0, area.w, area.h), enabled ? buttonColor : disabledColor, enabled ? buttonLine : disabledLine);
	label = std::make_shared<CLabel>(area.w / 2, area.h / 2, FONT_SMALL, ETextAlignment::CENTER, enabled ? Colors::YELLOW : Colors::WHITE, text);
	addUsedEvents(LCLICK);
}

void CultivationButton::clickPressed(const Point & cursorPosition)
{
	if(enabled && callback)
		callback();
}

CultivationClickArea::CultivationClickArea(const Rect & area, std::function<void()> callback)
	: callback(std::move(callback))
{
	OBJECT_CONSTRUCTION;
	pos += area.topLeft();
	pos.w = area.w;
	pos.h = area.h;
	addUsedEvents(LCLICK);
}

void CultivationClickArea::clickPressed(const Point & cursorPosition)
{
	if(callback)
		callback();
}

// ---------------------------------------------------------------------------
// 选人数

CultivationCountWindow::CultivationCountWindow(const std::string & titleText, int maxAmount, std::function<std::string(int)> describe, std::function<void(int)> onConfirm)
	: CWindowObject(CultivationUI::windowOptions(), CultivationUI::panelImage("count"))
	, describe(std::move(describe))
	, onConfirm(std::move(onConfirm))
	, amount(std::max(1, maxAmount))
{
	OBJECT_CONSTRUCTION;
	auto confirm = [this]()
	{
		auto cb = this->onConfirm;
		int chosen = amount;
		close();
		if(cb)
			cb(chosen);
	};
	auto onMove = [this](int value)
	{
		amount = value + 1;
		update();
	};

	if(CultivationUI::skinned())
	{
		// 换皮版：题签牌、大字人数、翠玉滑条、说明、朱漆“确定”石青“取消”
		SkinPainter paint(buttons);
		paint.title(pos.w, titleText, FONT_MEDIUM);
		amountLabel = std::make_shared<CLabel>(pos.w / 2, 80, FONT_BIG, ETextAlignment::CENTER, paint.color("heading"), "");
		int sliderWidth = static_cast<int>(paint.slider()["width"].Integer());
		slider = std::make_shared<CSlider>(Point((pos.w - sliderWidth) / 2, 100), sliderWidth, onMove, 1, std::max(1, maxAmount), std::max(0, maxAmount - 1), Orientation::HORIZONTAL);
		WidgetLayout::applySliderSkin(slider, paint.slider());
		detail = std::make_shared<CMultiLineLabel>(Rect(30, 126, pos.w - 60, 96), FONT_SMALL, ETextAlignment::TOPCENTER, paint.color("ink"), "");
		paint.button(pos.w / 2 - 122, pos.h - 62, "primary", "确定", confirm, maxAmount > 0, EShortcut::GLOBAL_ACCEPT);
		paint.button(pos.w / 2 + 10, pos.h - 62, "secondary", "取消", [this]() { close(); }, true, EShortcut::GLOBAL_CANCEL);
		update();
		return;
	}

	pos.w = 460;
	pos.h = 220;
	background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	updateShadow();
	center();

	title = std::make_shared<CLabel>(pos.w / 2, 18, FONT_MEDIUM, ETextAlignment::CENTER, Colors::YELLOW, titleText);
	amountLabel = std::make_shared<CLabel>(pos.w / 2, 48, FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, "");
	detail = std::make_shared<CLabel>(pos.w / 2, 120, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, "");
	slider = std::make_shared<CSlider>(Point(30, 72), pos.w - 60, onMove, 1, std::max(1, maxAmount), std::max(0, maxAmount - 1), Orientation::HORIZONTAL);

	buttons.push_back(std::make_shared<CultivationButton>(Rect(pos.w / 2 - 130, 170, 110, 28), "确定", confirm, maxAmount > 0));
	buttons.push_back(std::make_shared<CultivationButton>(Rect(pos.w / 2 + 20, 170, 110, 28), "取消", [this]() { close(); }));
	update();
}

void CultivationCountWindow::update()
{
	amountLabel->setText((CultivationUI::skinned() ? "人数 " : "人数：") + std::to_string(amount));
	detail->setText(describe ? describe(amount) : std::string());
	redraw();
}

// ---------------------------------------------------------------------------
// 换皮版选项窗

CultivationChoiceWindow::CultivationChoiceWindow(const std::string & titleText, const std::string & description, const std::vector<std::string> & options, std::function<void(int)> onChoose)
	: CWindowObject(CultivationUI::windowOptions(), CultivationUI::panelImage("count"))
{
	OBJECT_CONSTRUCTION;
	SkinPainter paint(content);
	paint.title(pos.w, titleText, FONT_MEDIUM);
	paint.paragraph(Rect(30, 60, pos.w - 60, 34), description, "gray", ETextAlignment::TOPCENTER);
	// 选项是一列墨团小按钮（字写在按钮旁），放不下时只列前几项
	const int rowH = 30;
	const int maxRows = std::max(1, (pos.h - 160) / rowH);
	for(size_t i = 0; i < options.size() && static_cast<int>(i) < maxRows; ++i)
	{
		int y = 98 + static_cast<int>(i) * rowH;
		int index = static_cast<int>(i);
		paint.button(36, y, "smallPrimary", "选", [this, onChoose, index]()
		{
			auto cb = onChoose;
			close();
			if(cb)
				cb(index);
		}, true, i == 0 ? EShortcut::GLOBAL_ACCEPT : EShortcut());
		paint.text(108, y + 4, options[i], "ink");
	}
	paint.button(pos.w / 2 - 56, pos.h - 62, "secondary", "取消", [this]() { close(); }, true, EShortcut::GLOBAL_CANCEL);
}

namespace
{
/// 选项：有换皮布局时用换皮选项窗，没有时用原版列表窗
void chooseOption(const std::string & title, const std::string & description, const std::vector<std::string> & names, std::function<void(int)> onChoose)
{
	if(CultivationUI::skinned())
		ENGINE->windows().createAndPushWindow<CultivationChoiceWindow>(title, description, names, onChoose);
	else
		ENGINE->windows().createAndPushWindow<CObjectListWindow>(names, nullptr, title, description, onChoose);
}
}

// ---------------------------------------------------------------------------
// 修炼院

CultivationTrainingWindow::CultivationTrainingWindow(const CGTownInstance * town)
	: CWindowObject(CultivationUI::windowOptions(), CultivationUI::panelImage("training"))
	, town(town)
{
	OBJECT_CONSTRUCTION;
	if(!CultivationUI::skinned())
	{
		pos.w = 720;
		pos.h = 520;
		background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
		updateShadow();
		center();
	}
	rebuild();
}

void CultivationTrainingWindow::refresh(ObjectInstanceID changedTown)
{
	if(!changedTown.hasValue() || changedTown == town->id)
		rebuild();
}

void CultivationTrainingWindow::rebuild()
{
	if(CultivationUI::skinned())
		rebuildSkinned();
	else
		rebuildGreybox();
}

void CultivationTrainingWindow::rebuildSkinned()
{
	// 换皮版（青绿金碧，照 town-ui-style-2026-11-30 b-blue-green-gold-2）：左栏“培养中”批次卡片与待领，右栏城中部队（培养 / 转修），
	// 底部迎客峰散修（石青）、关闭（朱漆）
	OBJECT_CONSTRUCTION;
	content.clear();
	SkinPainter paint(content);

	int level = CultivationLogic::trainingHallLevel(town);
	auto usage = CultivationLogic::trainingUsage(town);
	const auto & state = town->cultivation;

	paint.title(pos.w, "修炼院 · " + numeral(level) + "级");
	paint.text(pos.w / 2, 70, "可培养至" + CultivationUI::realmName(level) + " · 队列 " + std::to_string(usage.queues) + " / " + std::to_string(usage.maxQueues)
		+ " · 在修 " + std::to_string(usage.people) + " / " + std::to_string(usage.maxPeople) + " 人 · 本城灵脉 " + elementName(state.vein)
		+ " · 暂停的批次不占队列与名额", "gray", FONT_SMALL, ETextAlignment::CENTER);

	// 左栏：培养中
	paint.subTitle(26, 86, "培养中");
	paint.vDivider(378, 92);
	int y = 124;
	int rows = 0;
	const int maxRows = 5;
	if(state.batches.empty() && state.finished.empty())
		paint.text(36, y + 6, "暂无批次：从右栏选一队送来培养", "gray");
	for(size_t i = 0; i < state.batches.size() && rows < maxRows; ++i, ++rows)
	{
		const auto & batch = state.batches[i];
		bool transfer = batch.kind == CultivationBatch::EKind::TRANSFER;
		paint.card(24, y, batch.stagePaid ? "batch" : "batchPaused");
		paint.portrait(32, y + 5, batch.current, batch.count, batch.stagePaid ? "normal" : "paused");
		paint.text(86, y + 8, creatureName(batch.current) + (transfer ? " 转修 " : " → ") + creatureName(batch.target), "ink", FONT_SMALL);
		if(batch.stagePaid)
		{
			int done = std::max(0, batch.stageTurns - batch.turnsLeft);
			int beads = std::min(batch.stageTurns, 8);
			for(int k = 0; k < beads; ++k)
				paint.bead(88 + k * 15, y + 32, k < done ? "turnDone" : "turnLeft");
			paint.text(88 + beads * 15 + 8, y + 29, "剩 " + std::to_string(batch.turnsLeft) + " 回合", "gray");
		}
		else
			paint.text(86, y + 29, "暂停：资源、队列或名额不足", "cinnabar");
		int index = static_cast<int>(i);
		paint.button(290, y + 15, "smallSecondary", "取消", [this, index]()
		{
			CultivationAction action;
			action.type = CultivationAction::EType::TRAIN_CANCEL;
			action.town = town->id;
			action.index = index;
			send(action);
		});
		y += 60;
	}
	for(size_t i = 0; i < state.finished.size() && rows < maxRows; ++i, ++rows)
	{
		paint.card(24, y, "batch");
		paint.portrait(32, y + 5, state.finished[i].first, state.finished[i].second, "selected");
		paint.text(86, y + 8, creatureName(state.finished[i].first), "ink");
		paint.text(86, y + 29, "已出关，驻军已满，待领回", "jade");
		int index = static_cast<int>(i);
		paint.button(290, y + 15, "smallPrimary", "领取", [this, index]()
		{
			CultivationAction action;
			action.type = CultivationAction::EType::TRAIN_COLLECT;
			action.town = town->id;
			action.index = index;
			send(action);
		});
		y += 60;
	}

	// 右栏：城中部队
	paint.subTitle(396, 86, "城中部队");
	std::vector<std::pair<const CArmedInstance *, std::string>> armies = {{town->getUpperArmy(), town->getGarrisonHero() ? "驻守 · " + town->getGarrisonHero()->getObjectName().toString(&GAME->translator()) : "驻军"}};
	if(town->getVisitingHero())
		armies.emplace_back(town->getVisitingHero(), "来访 · " + town->getVisitingHero()->getObjectName().toString(&GAME->translator()));
	y = 124;
	const int bottom = pos.h - 64;
	for(const auto & [army, armyName] : armies)
	{
		if(y + 20 > bottom)
			break;
		paint.text(400, y, armyName, "heading");
		y += 20;
		for(const auto & [slot, stack] : army->Slots())
		{
			if(y + 40 > bottom)
			{
				paint.text(410, y, "……", "gray");
				break;
			}
			CreatureID creature = stack->getId();
			paint.card(396, y, "row");
			content.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("CPRSMALL"), creature.toCreature()->getIconIndex(), Rect(404, y + 5, 28, 28)));
			paint.text(440, y + 19, creatureName(creature) + " ×" + std::to_string(stack->getCount()), "ink", FONT_SMALL, ETextAlignment::CENTERLEFT);
			bool canTrain = !CultivationLogic::trainingTargets(town, creature).empty() && movableCount(army, slot) > 0;
			bool canTransfer = !CultivationLogic::transferTargets(town, creature).empty() && movableCount(army, slot) > 0;
			SlotID slotId = slot;
			const CArmedInstance * source = army;
			paint.button(594, y + 7, "smallPrimary", "培养", [this, source, slotId]() { chooseTraining(source, slotId); }, canTrain);
			paint.button(660, y + 7, "smallSecondary", "转修", [this, source, slotId]() { chooseTransfer(source, slotId); }, canTransfer);
			y += 42;
		}
		y += 6;
	}

	paint.button(28, pos.h - 56, "secondary", "迎客峰散修", [this]()
	{
		ENGINE->windows().createAndPushWindow<CultivationMercenaryWindow>(town);
	}, CultivationLogic::guestPeakLevel(town) > 0);
	paint.button(pos.w - 140, pos.h - 56, "primary", "关闭", [this]() { close(); }, true, EShortcut::GLOBAL_CANCEL);
	redraw();
}

void CultivationTrainingWindow::rebuildGreybox()
{
	OBJECT_CONSTRUCTION;
	content.clear();

	auto r = CultivationLogic::rules(*GAME->interface()->cb);
	int level = CultivationLogic::trainingHallLevel(town);
	auto usage = CultivationLogic::trainingUsage(town);
	const auto & state = town->cultivation;

	auto label = [this](int x, int y, const std::string & text, EFonts font = FONT_SMALL, ColorRGBA color = Colors::WHITE, ETextAlignment align = ETextAlignment::TOPLEFT)
	{
		content.push_back(std::make_shared<CLabel>(x, y, font, align, color, text));
	};
	auto button = [this](int x, int y, int w, const std::string & text, std::function<void()> cb, bool enabled = true)
	{
		content.push_back(std::make_shared<CultivationButton>(Rect(x, y, w, 18), text, std::move(cb), enabled));
	};

	label(pos.w / 2, 10, "修炼院 · " + std::to_string(level) + " 级（可培养至" + CultivationUI::realmName(level) + "）", FONT_BIG, Colors::YELLOW, ETextAlignment::TOPCENTER);
	label(20, 40, "本城灵脉：" + elementName(state.vein) + "    队列 " + std::to_string(usage.queues) + "/" + std::to_string(usage.maxQueues)
		+ "    在修 " + std::to_string(usage.people) + "/" + std::to_string(usage.maxPeople) + " 人    暂停的批次不占队列和名额");

	int y = 64;
	label(20, y, "进行中", FONT_MEDIUM, Colors::YELLOW);
	y += 22;
	if(state.batches.empty())
	{
		label(30, y, "（无）");
		y += 18;
	}
	for(size_t i = 0; i < state.batches.size() && i < 7; ++i)
	{
		const auto & batch = state.batches[i];
		bool transfer = batch.kind == CultivationBatch::EKind::TRANSFER;
		std::string status;
		if(batch.stagePaid)
		{
			CreatureID next = transfer ? batch.target : CultivationLogic::nextStep(batch.current, batch.target);
			status = (transfer ? "转修中" : "修炼" + CultivationUI::realmName(CreatureCultivation::of(next).realm)) + "，剩 "
				+ std::to_string(batch.turnsLeft) + "/" + std::to_string(batch.stageTurns) + " 回合";
		}
		else
			status = "暂停：资源、队列或在修名额不足";
		label(30, y, creatureName(batch.current) + " ×" + std::to_string(batch.count) + (transfer ? " 转修为 " : " → ") + creatureName(batch.target) + "    " + status);
		int index = static_cast<int>(i);
		button(pos.w - 90, y - 1, 70, "取消", [this, index]()
		{
			CultivationAction action;
			action.type = CultivationAction::EType::TRAIN_CANCEL;
			action.town = town->id;
			action.index = index;
			send(action);
		});
		y += 20;
	}

	if(!state.finished.empty())
	{
		y += 4;
		label(20, y, "已出关、待放回城中（驻军已满）", FONT_MEDIUM, Colors::YELLOW);
		y += 22;
		for(size_t i = 0; i < state.finished.size() && i < 3; ++i)
		{
			label(30, y, creatureName(state.finished[i].first) + " ×" + std::to_string(state.finished[i].second));
			int index = static_cast<int>(i);
			button(pos.w - 90, y - 1, 70, "领取", [this, index]()
			{
				CultivationAction action;
				action.type = CultivationAction::EType::TRAIN_COLLECT;
				action.town = town->id;
				action.index = index;
				send(action);
			});
			y += 20;
		}
	}

	y += 6;
	label(20, y, "城中部队（选一队送去培养或转修；同流派同境界换分支用兵种窗口的“升级”按钮，免费）", FONT_MEDIUM, Colors::YELLOW);
	y += 24;
	std::vector<std::pair<const CArmedInstance *, std::string>> armies = {{town->getUpperArmy(), town->getGarrisonHero() ? "驻守英雄" : "驻军"}};
	if(town->getVisitingHero())
		armies.emplace_back(town->getVisitingHero(), "来访英雄");
	int column = 0;
	for(const auto & [army, armyName] : armies)
	{
		int x = 20 + column * (pos.w / 2);
		int rowY = y;
		label(x, rowY, armyName);
		rowY += 18;
		for(const auto & [slot, stack] : army->Slots())
		{
			CreatureID creature = stack->getId();
			label(x + 10, rowY, creatureName(creature) + " ×" + std::to_string(stack->getCount()));
			bool canTrain = !CultivationLogic::trainingTargets(town, creature).empty() && movableCount(army, slot) > 0;
			bool canTransfer = !CultivationLogic::transferTargets(town, creature).empty() && movableCount(army, slot) > 0;
			SlotID slotId = slot;
			const CArmedInstance * source = army;
			button(x + pos.w / 2 - 170, rowY - 1, 70, "培养…", [this, source, slotId]() { chooseTraining(source, slotId); }, canTrain);
			button(x + pos.w / 2 - 95, rowY - 1, 70, "转修…", [this, source, slotId]() { chooseTransfer(source, slotId); }, canTransfer);
			rowY += 20;
		}
		column++;
	}

	button(20, pos.h - 34, 120, "迎客峰散修…", [this]()
	{
		ENGINE->windows().createAndPushWindow<CultivationMercenaryWindow>(town);
	}, CultivationLogic::guestPeakLevel(town) > 0);
	button(pos.w - 140, pos.h - 34, 120, "关闭", [this]() { close(); });
	redraw();
}

void CultivationTrainingWindow::chooseTraining(const CArmedInstance * army, SlotID slot)
{
	if(!army->hasStackAtSlot(slot))
		return;
	CreatureID from = army->getStack(slot).getId();
	auto targets = CultivationLogic::trainingTargets(town, from);
	if(targets.empty())
		return;

	std::vector<std::string> names;
	for(const auto & target : targets)
	{
		auto path = CultivationLogic::trainingPath(from, target);
		names.push_back(creatureName(target) + "（" + std::to_string(path.size()) + " 个阶段，约 "
			+ std::to_string(CultivationLogic::totalTrainingTurns(town, from, target)) + " 回合）");
	}

	const CGTownInstance * t = town;
	ObjectInstanceID armyId = army->id;
	chooseOption("培养目标", "选最终境界与分支；资源按阶段扣，缺资源时暂停", names, [t, armyId, slot, from, targets](int index)
	{
		CreatureID target = targets.at(index);
		const auto * armyObj = dynamic_cast<const CArmedInstance *>(GAME->interface()->cb->getObj(armyId));
		if(!armyObj || !armyObj->hasStackAtSlot(slot))
			return;
		auto usage = CultivationLogic::trainingUsage(t);
		int maxCount = std::min(movableCount(armyObj, slot), usage.maxPeople - usage.people);
		auto describe = [t, from, target](int count)
		{
			CreatureID first = CultivationLogic::nextStep(from, target);
			return "第一阶段：" + CultivationUI::resourceText(CultivationLogic::stageCost(t, first, count)) + "\n全程合计："
				+ CultivationUI::resourceText(CultivationLogic::totalTrainingCost(t, from, target, count)) + "，约 "
				+ std::to_string(CultivationLogic::totalTrainingTurns(t, from, target)) + " 回合";
		};
		ENGINE->windows().createAndPushWindow<CultivationCountWindow>("培养 " + creatureName(from) + " → " + creatureName(target), maxCount, describe, [t, armyId, slot, target](int count)
		{
			CultivationAction action;
			action.type = CultivationAction::EType::TRAIN_START;
			action.town = t->id;
			action.army = armyId;
			action.slot = slot;
			action.count = count;
			action.creature = target;
			send(action);
		});
	});
}

void CultivationTrainingWindow::chooseTransfer(const CArmedInstance * army, SlotID slot)
{
	if(!army->hasStackAtSlot(slot))
		return;
	CreatureID from = army->getStack(slot).getId();
	auto targets = CultivationLogic::transferTargets(town, from);
	if(targets.empty())
		return;

	std::vector<std::string> names;
	for(const auto & target : targets)
		names.push_back(creatureName(target) + "（每人 " + CultivationUI::resourceText(CultivationLogic::transferCost(town, target, 1)) + "，"
			+ std::to_string(CultivationLogic::transferTurns(town, target)) + " 回合）");

	const CGTownInstance * t = town;
	ObjectInstanceID armyId = army->id;
	chooseOption("转修", "境界保留，换成另一流派；新流派须已研究到该境界", names, [t, armyId, slot, from, targets](int index)
	{
		CreatureID target = targets.at(index);
		const auto * armyObj = dynamic_cast<const CArmedInstance *>(GAME->interface()->cb->getObj(armyId));
		if(!armyObj || !armyObj->hasStackAtSlot(slot))
			return;
		auto usage = CultivationLogic::trainingUsage(t);
		int maxCount = std::min(movableCount(armyObj, slot), usage.maxPeople - usage.people);
		auto describe = [t, target](int count)
		{
			return "费用：" + CultivationUI::resourceText(CultivationLogic::transferCost(t, target, count)) + "，"
				+ std::to_string(CultivationLogic::transferTurns(t, target)) + " 回合";
		};
		ENGINE->windows().createAndPushWindow<CultivationCountWindow>("转修 " + creatureName(from) + " → " + creatureName(target), maxCount, describe, [t, armyId, slot, target](int count)
		{
			CultivationAction action;
			action.type = CultivationAction::EType::TRANSFER_START;
			action.town = t->id;
			action.army = armyId;
			action.slot = slot;
			action.count = count;
			action.creature = target;
			send(action);
		});
	});
}

// ---------------------------------------------------------------------------
// 藏经阁

CultivationResearchWindow::CultivationResearchWindow(const CGTownInstance * town)
	: CWindowObject(CultivationUI::windowOptions(), CultivationUI::panelImage("research"))
	, town(town)
{
	OBJECT_CONSTRUCTION;
	if(!CultivationUI::skinned())
	{
		pos.w = 720;
		pos.h = 330;
		background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
		updateShadow();
		center();
	}
	rebuild();
}

void CultivationResearchWindow::refresh()
{
	rebuild();
}

void CultivationResearchWindow::rebuild()
{
	if(CultivationUI::skinned())
		rebuildSkinned();
	else
		rebuildGreybox();
}

void CultivationResearchWindow::rebuildSkinned()
{
	// 换皮版（照 town-popups p5 藏经阁 · 流派传承）：左边六流派 × 五境界研究珠，点行选流派；右栏是选中流派下一境的研究条件与立项
	OBJECT_CONSTRUCTION;
	content.clear();
	SkinPainter paint(content);

	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	PlayerColor player = town->getOwner();
	const SectCultivationState * sect = CultivationLogic::sect(cb, player);
	int level = CultivationLogic::libraryLevel(town);
	int libraryCap = CultivationLogic::maxLibraryLevel(cb, player);
	int heroCap = std::min(CultivationLogic::researchHeroCap(cb, player), r->realmCount() - 1);
	int slots = CultivationLogic::researchSlots(cb, player);
	int used = sect ? static_cast<int>(sect->projects.size()) : 0;
	ResourceSet resources = cb.getResourceAmount();

	paint.title(pos.w, "藏经阁 · " + numeral(level) + "层");
	paint.text(pos.w / 2, 70, "立项 " + std::to_string(used) + " / " + std::to_string(slots) + "（全宗合计） · 上限：藏经阁至" + CultivationUI::realmName(libraryCap)
		+ "、修士可撑起至" + CultivationUI::realmName(heroCap) + "（" + CultivationUI::researchHeroRule(*r) + "），取较低者 · 必须逐境研究", "gray", FONT_SMALL, ETextAlignment::CENTER);

	static const std::map<CultivationLogic::EResearchCheck, std::string> reasons = {
		{CultivationLogic::EResearchCheck::ALL_RESEARCHED, "已研究到化神"},
		{CultivationLogic::EResearchCheck::LIBRARY_LEVEL_TOO_LOW, "藏经阁层数不够"},
		{CultivationLogic::EResearchCheck::HERO_REALM_TOO_LOW, "本宗修士境界不够"},
		{CultivationLogic::EResearchCheck::ALREADY_RESEARCHING, "正在研究"},
		{CultivationLogic::EResearchCheck::NO_FREE_SLOT, "立项已满"},
		{CultivationLogic::EResearchCheck::NO_RESOURCES, "资源不够"},
		{CultivationLogic::EResearchCheck::NO_LIBRARY, "本城没有藏经阁"},
	};
	auto runningProject = [sect](int school) -> const CultivationResearch *
	{
		if(sect)
			for(const auto & project : sect->projects)
				if(project.school == school)
					return &project;
		return nullptr;
	};

	// 默认选中第一个能立项的流派，没有就选第一个
	if(selectedSchool == 0)
	{
		for(const auto & school : r->schools)
			if(school.index > 0 && selectedSchool == 0)
				selectedSchool = school.index;
		for(const auto & school : r->schools)
			if(school.index > 0 && CultivationLogic::canStartResearch(town, school.index, resources) == CultivationLogic::EResearchCheck::OK)
			{
				selectedSchool = school.index;
				break;
			}
	}

	const int beadX = 168;
	const int beadStep = 50;
	static const std::vector<std::string> initials = {"炼", "筑", "丹", "婴", "神"};
	for(int k = 0; k < 5; ++k)
		paint.text(beadX + k * beadStep + 11, 92, initials[k], k + 1 <= libraryCap ? "gray" : "gray", FONT_SMALL, ETextAlignment::CENTER);

	int y = 112;
	for(const auto & school : r->schools)
	{
		if(school.index <= 0)
			continue;
		int researched = sect ? sect->researchedRealm(school.index) : 0;
		const CultivationResearch * running = runningProject(school.index);
		auto check = CultivationLogic::canStartResearch(town, school.index, resources);
		if(school.index == selectedSchool)
			paint.rowHighlight(20, y - 6);
		paint.seal(28, y - 2, school.name, researched > 0);
		paint.text(68, y + 4, school.name, researched > 0 ? "ink" : "gray", FONT_MEDIUM);
		for(int realm = 1; realm <= 5; ++realm)
		{
			std::string kind = "locked";
			if(realm <= researched)
				kind = "researched";
			else if(running && running->realm == realm)
				kind = "running";
			else if(realm == researched + 1 && realm <= std::min(libraryCap, heroCap))
				kind = "available";
			paint.bead(beadX + (realm - 1) * beadStep + (kind == "running" ? -1 : 0), y + (kind == "running" ? 1 : 2), kind);
		}
		if(running)
		{
			int daily = CultivationLogic::researchDailyProgress(cb, *running);
			int left = daily > 0 ? (10000 - running->progress + daily - 1) / daily : 0;
			paint.text(beadX + 5 * beadStep - 4, y + 6, "剩 " + std::to_string(left) + " 回合", "jade");
		}
		else if(researched == 0)
			paint.text(beadX + 5 * beadStep - 4, y + 6, check == CultivationLogic::EResearchCheck::HERO_REALM_TOO_LOW ? "无本流派修士" : "", "gray");
		int index = school.index;
		content.push_back(std::make_shared<CultivationClickArea>(Rect(20, y - 6, 440, 40), [this, index]()
		{
			// 点击区本身在 content 里，重排会把它删掉：推迟到这次点击处理完再重排
			selectedSchool = index;
			ENGINE->dispatchMainThread([this]() { rebuild(); });
		}));
		y += 46;
	}

	// 右栏：选中流派
	paint.vDivider(476, 86);
	const auto * school = r->school(selectedSchool);
	if(school)
	{
		int researched = sect ? sect->researchedRealm(selectedSchool) : 0;
		int nextRealm = researched + 1;
		const CultivationResearch * running = runningProject(selectedSchool);
		auto check = CultivationLogic::canStartResearch(town, selectedSchool, resources);
		int cx = 612;
		if(nextRealm >= r->realmCount())
		{
			paint.text(cx, 110, school->name + " · 化神", "heading", FONT_BIG, ETextAlignment::CENTER);
			paint.text(cx, 146, "已研究到化神", "jade", FONT_SMALL, ETextAlignment::CENTER);
		}
		else
		{
			paint.text(cx, 110, school->name + " · " + CultivationUI::realmName(nextRealm), "heading", FONT_BIG, ETextAlignment::CENTER);
			paint.text(cx, 142, "研成后" + school->name + "弟子可培养至" + CultivationUI::realmName(nextRealm), "gray", FONT_SMALL, ETextAlignment::CENTER);
			if(running)
			{
				int daily = CultivationLogic::researchDailyProgress(cb, *running);
				int left = daily > 0 ? (10000 - running->progress + daily - 1) / daily : 0;
				paint.text(cx, 186, "正在研究：" + std::to_string(running->progress / 100) + "% · 约 " + std::to_string(left) + " 回合", "jade", FONT_SMALL, ETextAlignment::CENTER);
			}
			else
			{
				ResourceSet cost = CultivationLogic::researchCost(*r, selectedSchool, nextRealm, sect, town);
				paint.text(cx, 174, "所需", "gray", FONT_SMALL, ETextAlignment::CENTER);
				paint.paragraph(Rect(494, 190, 236, 60), CultivationUI::resourceText(cost), "ink", ETextAlignment::TOPCENTER);
				if(check != CultivationLogic::EResearchCheck::OK && reasons.count(check))
					paint.text(cx, 258, reasons.at(check), "cinnabar", FONT_SMALL, ETextAlignment::CENTER);
			}
		}
		const CGTownInstance * t = town;
		int index = selectedSchool;
		paint.button(cx - 56, 300, "primary", "立项", [t, index]()
		{
			CultivationAction action;
			action.type = CultivationAction::EType::RESEARCH_START;
			action.town = t->id;
			action.school = index;
			send(action);
		}, !running && check == CultivationLogic::EResearchCheck::OK);
	}

	paint.paragraph(Rect(28, pos.h - 92, 440, 36), "本流派修士驻城时研究速度 +" + std::to_string(r->researchHeroBonusPercent)
		+ "% · 研究不占用修士 · 法修在首次立项时按本城灵脉选定五行", "gray");
	paint.button(pos.w - 140, pos.h - 56, "primary", "关闭", [this]() { close(); }, true, EShortcut::GLOBAL_CANCEL);
	redraw();
}

void CultivationResearchWindow::rebuildGreybox()
{
	OBJECT_CONSTRUCTION;
	content.clear();

	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	PlayerColor player = town->getOwner();
	const SectCultivationState * sect = CultivationLogic::sect(cb, player);
	int level = CultivationLogic::libraryLevel(town);
	int libraryCap = CultivationLogic::maxLibraryLevel(cb, player);
	int heroCap = std::min(CultivationLogic::researchHeroCap(cb, player), r->realmCount() - 1);
	int slots = CultivationLogic::researchSlots(cb, player);
	int used = sect ? static_cast<int>(sect->projects.size()) : 0;
	ResourceSet resources = cb.getResourceAmount();

	content.push_back(std::make_shared<CLabel>(pos.w / 2, 10, FONT_BIG, ETextAlignment::TOPCENTER, Colors::YELLOW,
		"藏经阁 · " + std::to_string(level) + " 层"));
	content.push_back(std::make_shared<CLabel>(20, 40, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE,
		"立项 " + std::to_string(used) + "/" + std::to_string(slots) + "（全宗藏经阁合计）    研究上限：藏经阁最高可到"
		+ CultivationUI::realmName(libraryCap) + "，本宗英雄可撑起至" + CultivationUI::realmName(heroCap) + "（" + CultivationUI::researchHeroRule(*r) + "），取较低者；必须逐境研究"));

	static const std::map<CultivationLogic::EResearchCheck, std::string> reasons = {
		{CultivationLogic::EResearchCheck::ALL_RESEARCHED, "已研究到化神"},
		{CultivationLogic::EResearchCheck::LIBRARY_LEVEL_TOO_LOW, "藏经阁层数不够"},
		{CultivationLogic::EResearchCheck::HERO_REALM_TOO_LOW, "本宗英雄境界不够"},
		{CultivationLogic::EResearchCheck::ALREADY_RESEARCHING, "研究中"},
		{CultivationLogic::EResearchCheck::NO_FREE_SLOT, "立项已满"},
		{CultivationLogic::EResearchCheck::NO_RESOURCES, "资源不够"},
		{CultivationLogic::EResearchCheck::NO_LIBRARY, "本城没有藏经阁"},
	};

	int y = 70;
	for(const auto & school : r->schools)
	{
		if(school.index <= 0)
			continue;
		int researched = sect ? sect->researchedRealm(school.index) : 0;
		int nextRealm = researched + 1;
		std::string line = school.name + "：已研究到" + (researched > 0 ? CultivationUI::realmName(researched) : std::string("（未入门）"));

		const CultivationResearch * running = nullptr;
		if(sect)
			for(const auto & project : sect->projects)
				if(project.school == school.index)
					running = &project;

		auto check = CultivationLogic::canStartResearch(town, school.index, resources);
		if(running)
		{
			int daily = CultivationLogic::researchDailyProgress(cb, *running);
			int left = daily > 0 ? (10000 - running->progress + daily - 1) / daily : 0;
			line += "    正在研究" + CultivationUI::realmName(running->realm) + "：" + std::to_string(running->progress / 100) + "%，约 " + std::to_string(left) + " 回合";
		}
		else if(nextRealm < r->realmCount())
		{
			ResourceSet cost = CultivationLogic::researchCost(*r, school.index, nextRealm, sect, town);
			line += "    研究" + CultivationUI::realmName(nextRealm) + "：" + CultivationUI::resourceText(cost);
			if(check != CultivationLogic::EResearchCheck::OK && reasons.count(check))
				line += "（" + reasons.at(check) + "）";
		}
		content.push_back(std::make_shared<CLabel>(20, y, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE, line));
		int schoolIndex = school.index;
		const CGTownInstance * t = town;
		content.push_back(std::make_shared<CultivationButton>(Rect(pos.w - 100, y - 1, 80, 18), "立项", [t, schoolIndex]()
		{
			CultivationAction action;
			action.type = CultivationAction::EType::RESEARCH_START;
			action.town = t->id;
			action.school = schoolIndex;
			send(action);
		}, !running && check == CultivationLogic::EResearchCheck::OK));
		y += 26;
	}

	content.push_back(std::make_shared<CLabel>(20, y + 6, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE,
		"本流派英雄驻城时研究速度 +" + std::to_string(r->researchHeroBonusPercent) + "%。法修在首次立项时按本城灵脉选定五行。"));
	content.push_back(std::make_shared<CultivationButton>(Rect(pos.w - 140, pos.h - 34, 120, 18), "关闭", [this]() { close(); }));
	redraw();
}

// ---------------------------------------------------------------------------
// 散修

CultivationMercenaryWindow::CultivationMercenaryWindow(const CGTownInstance * town)
	: CWindowObject(CultivationUI::windowOptions(), CultivationUI::panelImage("mercenary"))
	, town(town)
{
	OBJECT_CONSTRUCTION;
	if(!CultivationUI::skinned())
	{
		pos.w = 560;
		pos.h = 220;
		background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
		updateShadow();
		center();
	}
	rebuild();
}

void CultivationMercenaryWindow::refresh(ObjectInstanceID changedTown)
{
	if(!changedTown.hasValue() || changedTown == town->id)
		rebuild();
}

void CultivationMercenaryWindow::rebuild()
{
	if(CultivationUI::skinned())
		rebuildSkinned();
	else
		rebuildGreybox();
}

namespace
{
void hireMercenary(const CGTownInstance * t, int index, CreatureID creature, int price, int available)
{
	int gold = GAME->interface()->cb->getResourceAmount(GameResID::GOLD);
	int maxCount = std::min(available, price > 0 ? gold / price : available);
	ENGINE->windows().createAndPushWindow<CultivationCountWindow>("延揽" + creatureName(creature), maxCount, [price](int count)
	{
		return "花费：灵石 " + std::to_string(price * count);
	}, [t, index](int count)
	{
		CultivationAction action;
		action.type = CultivationAction::EType::HIRE_MERCENARY;
		action.town = t->id;
		action.index = index;
		action.count = count;
		if(t->getVisitingHero())
			action.army = t->getVisitingHero()->id;
		send(action);
	});
}
}

void CultivationMercenaryWindow::rebuildSkinned()
{
	// 换皮版（照 town-popups p2 迎客峰 · 散修）：每行头像框 + 人数、名字、每人价钱、未研究印、延揽
	OBJECT_CONSTRUCTION;
	content.clear();
	SkinPainter paint(content);
	const auto & cb = *GAME->interface()->cb;
	const SectCultivationState * sect = CultivationLogic::sect(cb, town->getOwner());

	paint.title(pos.w, "迎客峰 · 散修");
	paint.text(pos.w / 2, 70, "每周期刷新 · 流派随机 · 只收灵石", "gray", FONT_SMALL, ETextAlignment::CENTER);

	int y = 96;
	const auto & pool = town->cultivation.mercenaries;
	if(pool.empty())
		paint.text(pos.w / 2, y + 20, "本周期没有散修", "gray", FONT_MEDIUM, ETextAlignment::CENTER);
	for(size_t i = 0; i < pool.size() && i < 5; ++i)
	{
		const auto & merc = pool[i];
		auto info = CreatureCultivation::of(merc.creature);
		bool researched = sect && info.school > 0 && sect->researchedRealm(info.school) >= info.realm;
		paint.card(34, y - 3, "merc");
		paint.portrait(40, y, merc.creature, merc.count);
		paint.text(94, y + 4, creatureName(merc.creature) + " · " + CultivationUI::realmName(info.realm), "ink", FONT_MEDIUM);
		paint.text(94, y + 26, "每人 " + std::to_string(merc.price) + " 灵石 · 余 " + std::to_string(merc.count) + " 人", "gray");
		if(!researched)
		{
			paint.unresearchedSeal(330, y + 6);
			paint.text(348, y + 12, "未研究", "cinnabar");
		}
		const CGTownInstance * t = town;
		int index = static_cast<int>(i);
		CreatureID creature = merc.creature;
		int price = merc.price;
		int available = merc.count;
		paint.button(pos.w - 104, y + 10, "smallPrimary", "延揽", [t, index, creature, price, available]()
		{
			hireMercenary(t, index, creature, price, available);
		}, merc.count > 0);
		y += 54;
	}
	paint.text(pos.w / 2, pos.h - 78, "未研究的流派可以出战，但不能补员、不能突破", "cinnabar", FONT_SMALL, ETextAlignment::CENTER);
	paint.button(pos.w - 140, pos.h - 56, "primary", "关闭", [this]() { close(); }, true, EShortcut::GLOBAL_CANCEL);
	redraw();
}

void CultivationMercenaryWindow::rebuildGreybox()
{
	OBJECT_CONSTRUCTION;
	content.clear();
	content.push_back(std::make_shared<CLabel>(pos.w / 2, 10, FONT_BIG, ETextAlignment::TOPCENTER, Colors::YELLOW, "迎客峰 · 散修"));
	content.push_back(std::make_shared<CLabel>(20, 40, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE,
		"每周期刷新一次，流派随机，只收灵石；未研究的流派能出战，但不能继续培养"));

	int y = 66;
	const auto & pool = town->cultivation.mercenaries;
	if(pool.empty())
	{
		content.push_back(std::make_shared<CLabel>(30, y, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE, "（本周期没有散修）"));
		y += 20;
	}
	for(size_t i = 0; i < pool.size(); ++i)
	{
		const auto & merc = pool[i];
		content.push_back(std::make_shared<CLabel>(30, y, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE,
			creatureName(merc.creature) + " ×" + std::to_string(merc.count) + "    每人 " + std::to_string(merc.price) + " 灵石"));
		int index = static_cast<int>(i);
		const CGTownInstance * t = town;
		CreatureID creature = merc.creature;
		int price = merc.price;
		int available = merc.count;
		content.push_back(std::make_shared<CultivationButton>(Rect(pos.w - 100, y - 1, 80, 18), "招募…", [t, index, creature, price, available]()
		{
			int gold = GAME->interface()->cb->getResourceAmount(GameResID::GOLD);
			int maxCount = std::min(available, price > 0 ? gold / price : available);
			ENGINE->windows().createAndPushWindow<CultivationCountWindow>("招募" + creatureName(creature), maxCount, [price](int count)
			{
				return "花费：灵石 " + std::to_string(price * count);
			}, [t, index](int count)
			{
				CultivationAction action;
				action.type = CultivationAction::EType::HIRE_MERCENARY;
				action.town = t->id;
				action.index = index;
				action.count = count;
				if(t->getVisitingHero())
					action.army = t->getVisitingHero()->id;
				send(action);
			});
		}, merc.count > 0));
		y += 22;
	}
	content.push_back(std::make_shared<CultivationButton>(Rect(pos.w - 140, pos.h - 34, 120, 18), "关闭", [this]() { close(); }));
	redraw();
}
