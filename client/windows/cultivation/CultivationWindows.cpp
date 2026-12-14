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
#include "../CHeroWindow.h"
#include "../InfoWindows.h"
#include "../InkTownWidgets.h"
#include "../../adventureMap/InkHud.h"
#include "../../adventureMap/AdventureMapInterface.h"
#include "render/IFont.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "../../widgets/CComponent.h"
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
#include "../../../lib/ConditionalWait.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/callback/CCallback.h"
#include "../../../lib/cultivation/CultivationLogic.h"
#include "../../../lib/cultivation/CultivationRules.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/CGCreature.h"
#include "../../../lib/mapObjects/CGTownInstance.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/networkPacks/PacksForServer.h"
#include "../../../lib/CSkillHandler.h"
#include "../../../lib/IGameSettings.h"
#include "../../../lib/bonuses/Bonus.h"
#include "../../../lib/entities/hero/CHero.h"
#include "../../../lib/entities/hero/CHeroClass.h"
#include "../../../lib/spells/CSpellHandler.h"
#include "../../../lib/texts/CGeneralTextHandler.h"
#include "../../../lib/texts/MetaString.h"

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


// ============================================================ 英雄技能体系 P5（2026-12-15，Claude）

namespace
{
std::shared_ptr<const CultivationRules> p5Rules()
{
	return CultivationRules::get(GAME->interface()->cb->getSettings());
}

std::string p5Text(const std::string & key)
{
	return LIBRARY->generaltexth->translate(key);
}

/// 突破窗布局：先取 "breakthrough"."ink" 的键，没有时用修为精进 "levelUp"."ink" 的
const JsonNode & breakLayout(const std::string & key)
{
	const JsonNode & windows = WidgetLayout::cached("config/widgets/gameWindows.json");
	const JsonNode & own = windows["breakthrough"]["ink"][key];
	return own.isNull() ? windows["levelUp"]["ink"][key] : own;
}

int num(const JsonNode & node, int fallback = 0)
{
	return node.isNumber() ? static_cast<int>(node.Integer()) : fallback;
}
}

namespace CultivationUI
{
bool heroCultivates(const CGHeroInstance * hero)
{
	return hero && GAME->interface() && CultivationLogic::heroCultivates(*p5Rules(), hero);
}

bool moraleLuckHidden()
{
	const IGameSettings & settings = GAME->interface() ? GAME->interface()->cb->getSettings() : *LIBRARY->engineSettings();
	return settings.getVector(EGameSettings::COMBAT_GOOD_MORALE_CHANCE).empty() && settings.getVector(EGameSettings::COMBAT_BAD_MORALE_CHANCE).empty()
		&& settings.getVector(EGameSettings::COMBAT_GOOD_LUCK_CHANCE).empty() && settings.getVector(EGameSettings::COMBAT_BAD_LUCK_CHANCE).empty();
}

std::string realmShort(const CGHeroInstance * hero)
{
	if(!heroCultivates(hero))
		return std::to_string(hero ? hero->level : 0);
	const std::string name = realmName(CultivationLogic::heroRealm(*p5Rules(), hero));
	// 汉字在 UTF-8 里占 3 字节
	return name.size() >= 3 ? name.substr(0, 3) : name;
}

std::string heroLevelText(const CGHeroInstance * hero)
{
	if(!heroCultivates(hero))
	{
		MetaString text = MetaString::createFromTextID("vcmi.inkHud.level");
		text.replaceNumber(hero ? hero->level : 0);
		return text.toString(&GAME->translator());
	}
	return realmName(CultivationLogic::heroRealm(*p5Rules(), hero));
}

std::string gradeSchoolLine(const CGHeroInstance * hero)
{
	const std::string school = InkHud::heroSchoolText(hero);
	const std::string grade = heroCultivates(hero) ? p5Rules()->heroGrade(hero->getHeroTypeID()) : std::string();
	if(grade.empty())
		return school;
	MetaString line = MetaString::createFromTextID("vcmi.inkHero.gradeSchool");
	line.replaceRawString(grade);
	line.replaceRawString(school);
	return line.toString(&GAME->translator());
}

std::string progressHover(const CGHeroInstance * hero)
{
	const auto rules = p5Rules();
	const auto & state = hero->cultivation;
	const int realm = CultivationLogic::heroRealm(*rules, hero);
	const bool top = realm + 1 >= std::min<int>(rules->realmCount(), rules->heroBreakthrough.size());
	MetaString text;
	if(state.inSeclusion())
	{
		text.appendTextID("vcmi.inkHero.hover.seclusion");
		text.replaceNumber(state.seclusionTurnsLeft);
	}
	else if(top)
	{
		text.appendTextID("vcmi.inkHero.hover.top");
		text.replaceNumber(state.progress);
	}
	else if(state.progress >= rules->heroMaxProgress)
	{
		text.appendTextID("vcmi.inkHero.hover.full");
		text.replaceRawString(realmName(realm + 1));
	}
	else
	{
		text.appendTextID("vcmi.inkHero.hover.progress");
		text.replaceNumber(state.progress);
		text.replaceRawString(realmName(realm + 1));
	}
	return text.toString(&GAME->translator());
}

bool techniqueActive(SecondarySkill skill, SpellID * spell)
{
	const CSkill * type = skill.toSkill();
	if(!type)
		return false;
	for(const auto & bonus : type->at(MasteryLevel::BASIC).effects)
	{
		if(bonus->type == BonusType::SPELL)
		{
			if(spell)
				*spell = bonus->subtype.as<SpellID>();
			return true;
		}
	}
	return false;
}

TechniqueSlots techniqueSlots(const CGHeroInstance * hero)
{
	TechniqueSlots result;
	if(!heroCultivates(hero))
		return result;
	const auto rules = p5Rules();
	auto table = rules->heroTechniques.find(CultivationLogic::heroSchool(*rules, hero));
	if(table == rules->heroTechniques.end())
		return result;
	size_t nextActive = 0;
	size_t nextPassive = 0;
	bool first = true;
	for(const auto & [realm, skills] : table->second)
	{
		for(const auto & skill : skills)
		{
			TechniqueSlot slot;
			slot.skill = skill;
			slot.realm = realm;
			slot.learned = hero->getSecSkillLevel(skill) > 0;
			slot.trigger = first;
			first = false;
			SpellID spell;
			if(techniqueActive(skill, &spell))
			{
				if(spell.hasValue())
					slot.mana = spell.toSpell()->getCost(0);
				if(nextActive < result.active.size())
					result.active[nextActive++] = slot;
				result.activeLearned += slot.learned ? 1 : 0;
			}
			else
			{
				slot.aura = skill.toSkill()->getDescriptionTranslated(MasteryLevel::BASIC).find("（光环）") != std::string::npos;
				if(nextPassive < result.passive.size())
					result.passive[nextPassive++] = slot;
				result.passiveLearned += slot.learned ? 1 : 0;
			}
		}
	}
	return result;
}

bool hasTechniqueSpells(const CGHeroInstance * hero)
{
	if(!hero)
		return false;
	for(const auto & [skill, level] : hero->secSkills)
	{
		SpellID spell;
		if(level > 0 && techniqueActive(skill, &spell) && spell.hasValue() && hero->canCastThisSpell(spell.toSpell()))
			return true;
	}
	return false;
}

std::vector<SpellID> techniqueSpells(const CGHeroInstance * hero)
{
	std::vector<SpellID> result;
	if(!hero)
		return result;
	for(const auto & slot : techniqueSlots(hero).active)
	{
		SpellID spell;
		if(slot.learned && techniqueActive(slot.skill, &spell) && spell.hasValue() && hero->canCastThisSpell(spell.toSpell()))
			result.push_back(spell);
	}
	return result;
}

int techniqueReach(const CSpell * spell)
{
	if(!spell)
		return -1;
	const JsonNode & effect = spell->getLevelInfo(0).battleEffects["technique"];
	return effect["reach"].isNumber() ? static_cast<int>(effect["reach"].Integer()) : -1;
}

CultivationGain cultivationGain(const CGHeroInstance * hero, int64_t experience)
{
	CultivationGain gain;
	if(!heroCultivates(hero))
		return gain;
	const auto rules = p5Rules();
	const auto & state = hero->cultivation;
	gain.realm = CultivationLogic::heroRealm(*rules, hero);
	gain.before = gain.after = state.progress;
	if(!state.inSeclusion() && state.progress < rules->heroMaxProgress && experience > 0)
	{
		const int64_t points = (state.expRemainder + experience) / CultivationLogic::heroExpPerPoint(*rules, gain.realm);
		gain.after = static_cast<int>(std::min<int64_t>(rules->heroMaxProgress, state.progress + points));
	}
	gain.full = gain.after >= rules->heroMaxProgress;
	return gain;
}

WildExperience wildExperience(const CGHeroInstance * hero, const CArmedInstance * enemy, const std::map<CreatureID, si32> & casualties)
{
	WildExperience result;
	if(!heroCultivates(hero) || !dynamic_cast<const CGCreature *>(enemy))
		return result;
	const auto rules = p5Rules();
	const int realm = CultivationLogic::heroRealm(*rules, hero);
	for(const auto & [id, count] : casualties)
	{
		const CCreature * creature = id.toCreature();
		if(creature->hasBonusOfType(BonusType::SIEGE_WEAPON))
			continue;
		const int64_t exp = static_cast<int64_t>(creature->valOfBonuses(BonusType::STACK_HEALTH)) * count;
		(CultivationLogic::wildUnitGivesExp(*rules, realm, creature) ? result.counted : result.voided) += exp;
	}
	return result;
}

void askStartSeclusion(const CGHeroInstance * hero)
{
	const CGTownInstance * town = CultivationLogic::heroSectTown(hero);
	if(!hero || !town)
		return;
	const auto check = CultivationLogic::canStartSeclusion(hero, town, GAME->interface()->cb->getResourceAmount());
	const std::string next = realmName(CultivationLogic::heroRealm(*p5Rules(), hero) + 1);
	if(check == CultivationLogic::ESeclusionCheck::NO_RESOURCES)
	{
		MetaString text = MetaString::createFromTextID("vcmi.inkHero.seclusion.noResources");
		text.replaceRawString(next);
		GAME->interface()->showInfoDialog(text.toString(&GAME->translator()));
		return;
	}
	if(check != CultivationLogic::ESeclusionCheck::OK)
		return;
	const ObjectInstanceID heroID = hero->id;
	const ObjectInstanceID townID = town->id;
	GAME->interface()->showYesNoDialog(CultivationLogic::seclusionOfferText(hero, town).toString(&GAME->translator()), [heroID, townID]()
	{
		CultivationAction action;
		action.type = CultivationAction::EType::START_SECLUSION;
		action.town = townID;
		action.army = heroID;
		send(action);
	}, nullptr);
}

void askEndSeclusion(const CGHeroInstance * hero)
{
	if(!hero || !hero->cultivation.inSeclusion())
		return;
	const ObjectInstanceID heroID = hero->id;
	const ObjectInstanceID townID = hero->cultivation.seclusionTown;
	GAME->interface()->showYesNoDialog(p5Text("vcmi.inkHero.seclusion.endConfirm"), [heroID, townID]()
	{
		CultivationAction action;
		action.type = CultivationAction::EType::END_SECLUSION;
		action.town = townID;
		action.army = heroID;
		send(action);
	}, nullptr);
}

void heroCultivationChanged(const CGHeroInstance * hero, bool brokeThrough)
{
	if(!hero || !GAME->interface())
		return;
	for(const auto & win : ENGINE->windows().findWindows<CHeroWindow>())
		win->updateArtifacts();
	if(adventureInt && hero->getOwner() == GAME->interface()->playerID)
		adventureInt->onHeroChanged(hero);
	if(brokeThrough && hero->getOwner() == GAME->interface()->playerID && breakLayout("background").isString())
	{
		// 新一天结算时收到：直接 push 会被 yourTurn 的 closeAllDialogs 关掉，按提示框排队
		const ObjectInstanceID id = hero->id;
		auto * owner = GAME->interface();
		owner->showCustomDialog([owner, id]()
		{
			if(const auto * h = owner->cb->getHero(id))
				ENGINE->windows().createAndPushWindow<CultivationBreakthroughWindow>(h);
			else
				owner->showingDialog->setFree();
		});
	}
}
}

CultivationBreakthroughWindow::CultivationBreakthroughWindow(const CGHeroInstance * hero)
	: CWindowObject(WidgetLayout::windowOptions(WidgetLayout::cached("config/widgets/gameWindows.json")["levelUp"]["window"], PLAYER_COLORED),
		ImagePath::fromJson(breakLayout("background")))
	, hero(hero)
{
	OBJECT_CONSTRUCTION;
	const auto rules = p5Rules();
	const int realm = CultivationLogic::heroRealm(*rules, hero);
	const auto place = [this](const JsonNode & node, const std::string & value, EFonts fallback = FONT_SMALL)
	{
		const Point at = WidgetLayout::point(node, Point());
		parts.push_back(std::make_shared<CLabel>(at.x, at.y, WidgetLayout::font(node["font"], fallback), WidgetLayout::alignment(node["alignment"], ETextAlignment::TOPLEFT),
			WidgetLayout::color(node["color"], Colors::WHITE), value));
	};

	// 立绘（按职业）
	const JsonNode & figure = breakLayout("figure");
	const std::string classKey = hero->getHeroClass()->getJsonKey();
	const std::string shortKey = classKey.substr(classKey.find(':') + 1);
	const JsonNode & classes = figure["classes"];
	const JsonNode & chosen = !classes[classKey].isNull() ? classes[classKey] : (!classes[shortKey].isNull() ? classes[shortKey] : figure["default"]);
	if(chosen.isString())
		parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(chosen), WidgetLayout::point(figure, Point())));

	// 名字　旧境界 → 新境界
	MetaString line = MetaString::createFromTextID("vcmi.inkBreak.line");
	line.replaceRawString(GAME->translator().translate(hero->getNameTextID()));
	line.replaceRawString(CultivationUI::realmName(std::max(0, realm - 1)));
	line.replaceRawString(CultivationUI::realmName(realm));
	place(breakLayout("line"), line.toString(&GAME->translator()), FONT_BIG);

	// 四维：值已含这次突破加的点，加了的项亮图标、值后标 +n
	const JsonNode & primary = breakLayout("primary");
	const auto & columns = primary["x"].Vector();
	const auto & points = hero->cultivation.lastPoints;
	for(int i = 0; i < 4 && i < static_cast<int>(columns.size()); ++i)
	{
		const int cx = static_cast<int>(columns[i].Integer());
		const int y = num(primary["y"]);
		const int added = points[i];
		if(added > 0 && i < static_cast<int>(primary["glows"].Vector().size()))
			if(auto glow = InkHud::Sprite::read(primary["glows"].Vector()[i]).create())
				parts.push_back(glow);
		const std::string value = std::to_string(hero->getPrimSkillLevel(PrimarySkill(i)));
		const std::string plusText = "+" + std::to_string(added);
		const EFonts font = WidgetLayout::font(primary["font"], FONT_MEDIUM);
		const auto & fontPtr = ENGINE->renderHandler().loadFont(font);
		const JsonNode & plus = primary["raised"];
		const int plusWidth = added > 0 ? static_cast<int>(ENGINE->renderHandler().loadFont(WidgetLayout::font(plus["font"], FONT_TINY))->getStringWidth(plusText)) + num(plus["dx"]) : 0;
		const int x = cx - (static_cast<int>(fontPtr->getStringWidth(value)) + plusWidth) / 2;
		parts.push_back(std::make_shared<CLabel>(x, y, font, ETextAlignment::TOPLEFT, WidgetLayout::color(added > 0 ? plus["valueColor"] : primary["color"], Colors::WHITE), value));
		if(added > 0)
			parts.push_back(std::make_shared<CLabel>(x + static_cast<int>(fontPtr->getStringWidth(value)) + num(plus["dx"]), y + num(plus["dy"]),
				WidgetLayout::font(plus["font"], FONT_TINY), ETextAlignment::TOPLEFT, WidgetLayout::color(plus["color"], Colors::WHITE), plusText));
	}

	// 新境界的功法（解锁表；服务器在这个包之后才发 SetSecSkill）
	const auto learned = CultivationLogic::heroTechniques(*rules, CultivationLogic::heroSchool(*rules, hero), realm, realm);
	MetaString hint = MetaString::createFromTextID(learned.empty() ? "vcmi.inkBreak.hint.none" : "vcmi.inkBreak.hint");
	hint.replaceRawString(CultivationUI::realmName(realm));
	place(breakLayout("hint"), hint.toString(&GAME->translator()));
	MetaString note = MetaString::createFromTextID("vcmi.inkBreak.note");
	note.replaceRawString(CultivationUI::realmName(realm));
	place(breakLayout("note"), note.toString(&GAME->translator()));

	const JsonNode & cards = breakLayout("cards");
	const int count = std::min<int>(3, learned.size());
	const int gap = num(cards["gap"], 20);
	const int cardW = count > 0 ? (num(cards["w"], 620) - gap * (count - 1)) / count : 0;
	const int cardH = num(cards["h"], 90);
	for(int i = 0; i < count; ++i)
	{
		const SecondarySkill skill = learned[i];
		const CSkill * type = skill.toSkill();
		const Point at(num(cards["x"]) + (cardW + gap) * i, num(cards["y"]));
		const auto & images = cards["images"].Vector();
		if(count - 1 < static_cast<int>(images.size()) && !images[count - 1].Vector().empty())
			parts.push_back(std::make_shared<CPicture>(ImagePath::fromJson(images[count - 1].Vector()[0]), at));
		const JsonNode & icon = cards["icon"];
		parts.push_back(std::make_shared<CCoverImage>(ENGINE->renderHandler().loadImage(AnimationPath::builtin("SECSK82"), type->getIconIndex(0), 0, EImageBlitMode::COLORKEY),
			Rect(at + Point(num(icon["dx"]), num(icon["dy"])), Point(num(icon["w"], 54), num(icon["h"], 61)))));
		const JsonNode & name = cards["name"];
		parts.push_back(std::make_shared<CLabel>(at.x + num(name["dx"]), at.y + num(name["dy"]), WidgetLayout::font(name["font"], FONT_BIG), ETextAlignment::TOPLEFT,
			WidgetLayout::color(name["color"], Colors::WHITE), type->getNameTranslated()));
		const bool active = CultivationUI::techniqueActive(skill);
		const std::string description = type->getDescriptionTranslated(MasteryLevel::BASIC);
		const std::string kind = active ? "active" : (description.find("（光环）") != std::string::npos ? "aura" : "passive");
		const JsonNode & level = cards["level"];
		parts.push_back(std::make_shared<CLabel>(at.x + num(level["dx"]), at.y + num(level["dy"]), WidgetLayout::font(level["font"], FONT_TINY), ETextAlignment::TOPLEFT,
			WidgetLayout::color(level["newColor"], Colors::WHITE), p5Text("vcmi.inkBreak.kind." + kind)));

		// 说明：去掉“名字（主动）：”，按句号拆成几条
		std::string body = description;
		const size_t colon = body.find("：");
		if(colon != std::string::npos)
			body.erase(0, colon + std::string("：").size());
		boost::replace_all(body, "。", "\n");
		std::vector<std::string> items;
		boost::split(items, body, boost::is_any_of("\n"));
		const JsonNode & bullets = cards["bullets"];
		const EFonts bulletFont = WidgetLayout::font(bullets["font"], FONT_TINY);
		const int lineH = static_cast<int>(ENGINE->renderHandler().loadFont(bulletFont)->getLineHeight());
		int y = at.y + num(bullets["dy"]);
		int shown = 0;
		for(auto item : items)
		{
			boost::trim(item);
			if(item.empty() || shown >= num(bullets["max"], 4) || y + lineH > at.y + cardH - 4)
				continue;
			if(auto mark = InkHud::Sprite::read(bullets["dot"]).create(Point(at.x + num(bullets["dx"]), y)))
				parts.push_back(mark);
			auto label = std::make_shared<CMultiLineLabel>(Rect(at.x + num(bullets["dx"]) + num(bullets["textDx"], 12), y,
				cardW - num(bullets["dx"]) - num(bullets["textDx"], 12) - num(bullets["right"], 14), at.y + cardH - 4 - y),
				bulletFont, ETextAlignment::TOPLEFT, WidgetLayout::color(bullets["color"], Colors::WHITE), item);
			y += std::max(lineH, label->textSize.y) + num(bullets["gap"], 4);
			parts.push_back(label);
			shown++;
		}
		parts.push_back(std::make_shared<CInkHotspot>(Rect(at, Point(cardW, cardH)), nullptr, [skill]()
		{
			CRClickPopup::createAndPush(skill.toSkill()->getDescriptionTranslated(MasteryLevel::BASIC),
				std::make_shared<CComponent>(ComponentType::SEC_SKILL, skill, MasteryLevel::BASIC));
		}, type->getNameTranslated()));
	}

	const JsonNode & okNode = breakLayout("ok");
	parts.push_back(std::make_shared<CButton>(WidgetLayout::point(okNode, Point()), AnimationPath::fromJson(okNode["image"]), CButton::tooltip(p5Text("vcmi.inkBreak.ok")),
		[this](){ close(); }, EShortcut::GLOBAL_ACCEPT));
	setRedrawParent(true);
	redraw();
}

void CultivationBreakthroughWindow::close()
{
	CWindowObject::close();
	if(GAME->interface())
		GAME->interface()->showingDialog->setFree();
}
