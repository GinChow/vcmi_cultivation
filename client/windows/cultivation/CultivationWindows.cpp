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
#include "../../gui/WindowHandler.h"
#include "../../render/Colors.h"
#include "../../widgets/GraphicalPrimitiveCanvas.h"
#include "../../widgets/Images.h"
#include "../../widgets/Slider.h"
#include "../../widgets/TextControls.h"

#include "../../../lib/CCreatureHandler.h"
#include "../../../lib/CPlayerState.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/callback/CCallback.h"
#include "../../../lib/cultivation/CultivationLogic.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/CGTownInstance.h"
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

// ---------------------------------------------------------------------------
// 选人数

CultivationCountWindow::CultivationCountWindow(const std::string & titleText, int maxAmount, std::function<std::string(int)> describe, std::function<void(int)> onConfirm)
	: CWindowObject(BORDERED)
	, describe(std::move(describe))
	, onConfirm(std::move(onConfirm))
	, amount(std::max(1, maxAmount))
{
	OBJECT_CONSTRUCTION;
	pos.w = 460;
	pos.h = 220;
	background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	updateShadow();
	center();

	title = std::make_shared<CLabel>(pos.w / 2, 18, FONT_MEDIUM, ETextAlignment::CENTER, Colors::YELLOW, titleText);
	amountLabel = std::make_shared<CLabel>(pos.w / 2, 48, FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE, "");
	detail = std::make_shared<CLabel>(pos.w / 2, 120, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, "");
	slider = std::make_shared<CSlider>(Point(30, 72), pos.w - 60, [this](int value)
	{
		amount = value + 1;
		update();
	}, 1, std::max(1, maxAmount), std::max(0, maxAmount - 1), Orientation::HORIZONTAL);

	buttons.push_back(std::make_shared<CultivationButton>(Rect(pos.w / 2 - 130, 170, 110, 28), "确定", [this]()
	{
		auto confirm = this->onConfirm;
		int chosen = amount;
		close();
		if(confirm)
			confirm(chosen);
	}, maxAmount > 0));
	buttons.push_back(std::make_shared<CultivationButton>(Rect(pos.w / 2 + 20, 170, 110, 28), "取消", [this]() { close(); }));
	update();
}

void CultivationCountWindow::update()
{
	amountLabel->setText("人数：" + std::to_string(amount));
	detail->setText(describe ? describe(amount) : std::string());
	redraw();
}

// ---------------------------------------------------------------------------
// 修炼院

CultivationTrainingWindow::CultivationTrainingWindow(const CGTownInstance * town)
	: CWindowObject(BORDERED)
	, town(town)
{
	OBJECT_CONSTRUCTION;
	pos.w = 720;
	pos.h = 520;
	background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	updateShadow();
	center();
	rebuild();
}

void CultivationTrainingWindow::refresh(ObjectInstanceID changedTown)
{
	if(!changedTown.hasValue() || changedTown == town->id)
		rebuild();
}

void CultivationTrainingWindow::rebuild()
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
	ENGINE->windows().createAndPushWindow<CObjectListWindow>(names, nullptr, "培养目标", "选最终境界与分支；资源按阶段扣，缺资源时暂停", [t, armyId, slot, from, targets](int index)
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
	ENGINE->windows().createAndPushWindow<CObjectListWindow>(names, nullptr, "转修", "境界保留，换成另一流派；新流派须已研究到该境界", [t, armyId, slot, from, targets](int index)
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
	: CWindowObject(BORDERED)
	, town(town)
{
	OBJECT_CONSTRUCTION;
	pos.w = 720;
	pos.h = 330;
	background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	updateShadow();
	center();
	rebuild();
}

void CultivationResearchWindow::refresh()
{
	rebuild();
}

void CultivationResearchWindow::rebuild()
{
	OBJECT_CONSTRUCTION;
	content.clear();

	const auto & cb = *GAME->interface()->cb;
	auto r = CultivationLogic::rules(cb);
	PlayerColor player = town->getOwner();
	const SectCultivationState * sect = CultivationLogic::sect(cb, player);
	int level = CultivationLogic::libraryLevel(town);
	int libraryCap = CultivationLogic::maxLibraryLevel(cb, player);
	int heroCap = CultivationLogic::maxHeroRealm(cb, player);
	int slots = CultivationLogic::researchSlots(cb, player);
	int used = sect ? static_cast<int>(sect->projects.size()) : 0;
	ResourceSet resources = cb.getResourceAmount();

	content.push_back(std::make_shared<CLabel>(pos.w / 2, 10, FONT_BIG, ETextAlignment::TOPCENTER, Colors::YELLOW,
		"藏经阁 · " + std::to_string(level) + " 层"));
	content.push_back(std::make_shared<CLabel>(20, 40, FONT_SMALL, ETextAlignment::TOPLEFT, Colors::WHITE,
		"立项 " + std::to_string(used) + "/" + std::to_string(slots) + "（全宗藏经阁合计）    研究上限：藏经阁最高可到"
		+ CultivationUI::realmName(libraryCap) + "，英雄最高" + CultivationUI::realmName(heroCap) + "，取较低者；必须逐境研究"));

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
	: CWindowObject(BORDERED)
	, town(town)
{
	OBJECT_CONSTRUCTION;
	pos.w = 560;
	pos.h = 220;
	background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	updateShadow();
	center();
	rebuild();
}

void CultivationMercenaryWindow::refresh(ObjectInstanceID changedTown)
{
	if(!changedTown.hasValue() || changedTown == town->id)
		rebuild();
}

void CultivationMercenaryWindow::rebuild()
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
