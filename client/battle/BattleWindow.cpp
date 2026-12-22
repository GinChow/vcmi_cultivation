/*
 * BattleWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleWindow.h"
#include "BattleTheme.h"

#include "BattleActionsController.h"
#include "BattleConsole.h"
#include "BattleDesk.h"
#include "../gui/ShortcutHandler.h"
#include "BattleFieldController.h"
#include "BattleInterface.h"
#include "BattleLogScroll.h"
#include "BattleLogWindow.h"
#include "BattleScene.h"
#include "BattleSiegeController.h"
#include "BattleStacksController.h"
#include "HeroInfoWindow.h"
#include "InkRetreatWindow.h"
#include "QuickSpellPanel.h"
#include "StackInfoBasicPanel.h"
#include "StackQueue.h"
#include "UnitActionPanel.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../adventureMap/CInGameConsole.h"
#include "../adventureMap/AdventureMapInterface.h"
#include "../adventureMap/InkTurnTimer.h"
#include "../adventureMap/TurnTimerWidget.h"
#include "../gui/CursorHandler.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "render/CAnimation.h"
#include "render/Canvas.h"
#include "render/IRenderHandler.h"
#include "render/IScreenHandler.h"
#include "BattleActionMenu.h"
#include "../widgets/Buttons.h"
#include "../widgets/Images.h"
#include "../windows/CCreatureWindow.h"
#include "../windows/CMarketWindow.h"
#include "../windows/CMessage.h"
#include "../windows/CSpellWindow.h"
#include "../windows/CInkSpellWindow.h"
#include "../windows/settings/SettingsMainWindow.h"

#include "../../lib/BattleFieldHandler.h"
#include "../../lib/CConfigHandler.h"
#include "../../lib/CStack.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/battle/BattleInfo.h"
#include "../../lib/bonuses/BonusEnum.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/artifact/CArtHandler.h"
#include "../../lib/filesystem/ResourcePath.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/mapping/CMapHeader.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/spells/CSpell.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"

BattleWindow::BattleWindow(BattleInterface & Owner)
	: owner(Owner)
{
	OBJECT_CONSTRUCTION;
	pos.w = 800;
	pos.h = 600;
	pos = center();

	PlayerColor defenderColor = owner.getBattle()->getBattle()->getSidePlayer(BattleSide::DEFENDER);
	PlayerColor attackerColor = owner.getBattle()->getBattle()->getSidePlayer(BattleSide::ATTACKER);
	bool isDefenderHuman = defenderColor.isValidPlayer() && GAME->interface()->cb->getStartInfo()->playerInfos.at(defenderColor).isControlledByHuman();
	bool isAttackerHuman = attackerColor.isValidPlayer() && GAME->interface()->cb->getStartInfo()->playerInfos.at(attackerColor).isControlledByHuman();
	onlyOnePlayerHuman = isDefenderHuman != isAttackerHuman;

	REGISTER_BUILDER("battleConsole", &BattleWindow::buildBattleConsole);
	
	const JsonNode config(JsonPath::builtin("config/widgets/BattleWindow2.json"));
	jadeTheme = config["jadeTheme"].Bool();
	deskMode = !config["desk"].isNull();
	if(deskMode)
	{
		// 整案模式：战斗窗铺满全屏，布局在 createDesk 里按屏幕大小排
		deskConfig = config["desk"];
		pos = Rect(Point(0, 0), ENGINE->screenDimensions());
	}
	horizontalQuickSpells = !deskMode && jadeTheme && ENGINE->screenDimensions().y >= 720;
	if(horizontalQuickSpells)
	{
		pos.h = 660;
		pos = center();
	}
	
	addShortcut(EShortcut::BATTLE_TOGGLE_QUICKSPELL, [this](){ this->toggleStickyQuickSpellVisibility();});
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_0,  [this](){ useSpellIfPossible(0);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_1,  [this](){ useSpellIfPossible(1);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_2,  [this](){ useSpellIfPossible(2);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_3,  [this](){ useSpellIfPossible(3);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_4,  [this](){ useSpellIfPossible(4);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_5,  [this](){ useSpellIfPossible(5);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_6,  [this](){ useSpellIfPossible(6);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_7,  [this](){ useSpellIfPossible(7);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_8,  [this](){ useSpellIfPossible(8);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_9,  [this](){ useSpellIfPossible(9);  });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_10, [this](){ useSpellIfPossible(10); });
	addShortcut(EShortcut::BATTLE_SPELL_SHORTCUT_11, [this](){ useSpellIfPossible(11); });

	addShortcut(EShortcut::GLOBAL_OPTIONS, std::bind(&BattleWindow::bOptionsf, this));
	addShortcut(EShortcut::BATTLE_SURRENDER, std::bind(&BattleWindow::bSurrenderf, this));
	addShortcut(EShortcut::BATTLE_RETREAT, std::bind(&BattleWindow::bFleef, this));
	addShortcut(EShortcut::BATTLE_AUTOCOMBAT, std::bind(&BattleWindow::bAutofightf, this));
	addShortcut(EShortcut::BATTLE_END_WITH_AUTOCOMBAT, std::bind(&BattleWindow::endWithAutocombat, this));
	addShortcut(EShortcut::BATTLE_CAST_SPELL, std::bind(&BattleWindow::bSpellf, this));
	addShortcut(EShortcut::BATTLE_WAIT, std::bind(&BattleWindow::bWaitf, this));
	addShortcut(EShortcut::BATTLE_DEFEND, std::bind(&BattleWindow::bDefencef, this));
	addShortcut(EShortcut::BATTLE_CONSOLE_UP, std::bind(&BattleWindow::bConsoleUpf, this));
	addShortcut(EShortcut::BATTLE_CONSOLE_DOWN, std::bind(&BattleWindow::bConsoleDownf, this));
	addShortcut(EShortcut::BATTLE_TACTICS_NEXT, std::bind(&BattleWindow::bTacticNextStack, this));
	addShortcut(EShortcut::BATTLE_TACTICS_END, std::bind(&BattleWindow::bTacticPhaseEnd, this));
	addShortcut(EShortcut::BATTLE_OPEN_ACTIVE_UNIT, std::bind(&BattleWindow::bOpenActiveUnit, this));
	addShortcut(EShortcut::BATTLE_OPEN_HOVERED_UNIT, std::bind(&BattleWindow::bOpenHoveredUnit, this));

	addShortcut(EShortcut::BATTLE_TOGGLE_GRID, [this](){ this->toggleBattleSetting("cellBorders"); });
	addShortcut(EShortcut::BATTLE_TOGGLE_MOUSE_SHADOW, [this](){ this->toggleBattleSetting("mouseShadow"); });
	addShortcut(EShortcut::BATTLE_TOGGLE_MOVEMENT_SHADOW, [this](){ this->toggleBattleSetting("stackRange"); });
	addShortcut(EShortcut::BATTLE_TOGGLE_STACK_INFO, [this](){ this->toggleStackInfoWindowsVisibility(); });

	addShortcut(EShortcut::BATTLE_TOGGLE_QUEUE, [this](){ this->toggleQueueVisibility();});
	addShortcut(EShortcut::BATTLE_TOGGLE_HEROES_STATS, [this](){ this->toggleStickyHeroWindowsVisibility();});
	addShortcut(EShortcut::BATTLE_USE_CREATURE_SPELL, [this](){ this->owner.actionsController->enterCreatureCastingMode(); });
	addShortcut(EShortcut::GLOBAL_CANCEL, std::bind(&BattleWindow::bCancelf, this));
	addShortcut(EShortcut::ADVENTURE_QUICK_LOAD, [this](){
		//allow quick load only on player turn while no animations are ongoing
		if (!this->owner.hasAnimations() && this->owner.stacksController->getActiveStack())
			GAME->interface()->proposeQuickLoadingGame(); });

	build(config);
	if(jadeTheme && !deskMode)
	{
		// Restore the background before drawing transparent button states and shifted text.
		for(auto * child : children)
			if(auto * button = dynamic_cast<CButton *>(child))
				button->setRedrawParent(true);
	}
	
	if(!deskMode)
	{
		console = widget<BattleConsole>("console");
		owner.console = console;
	}

	owner.fieldController.reset( new BattleFieldController(owner, !plannedScene(owner.getBattle()->battleGetDefendedTown(), owner.getBattle()->battleGetBattlefieldType()).empty()));
	owner.fieldController->createHeroes();

	// 整案模式的书案、悬停说明、卷轴战报、书案上的按钮要在战场之后建，画的时候才盖在战场上
	if(deskMode)
	{
		fieldImageSize = owner.fieldController->pos.dimensions();
		createDesk();
	}
	createActionMenu();

	createQueue();
	createQuickSpellWindow();
	createStickyHeroInfoWindows();
	createTimerInfoWindows();

	if ( owner.isInTacticsMode() )
		tacticPhaseStarted();
	else
		tacticPhaseEnded();

	addUsedEvents(LCLICK | KEYBOARD);
}

BattleWindow::~BattleWindow() = default;

ImagePath BattleWindow::plannedScene(const CGTownInstance * town, const BattleField & battlefield)
{
	// 只有整案模式的布局给 2.5D 场景留了位置
	static const bool hasDesk = !JsonNode(JsonPath::builtin("config/widgets/BattleWindow2.json"))["desk"].isNull();
	if(!hasDesk || !ENGINE->screenHandler().isGpuRenderingEnabled())
		return ImagePath();

	// 守的是修仙宗门：换成那一派的宗门场景（没建大阵的也用，只是没有光幕）
	const auto sectScene = BattleSiegeController::sceneName(town);
	if(BattleScene::exists(sectScene))
		return sectScene;

	const bool siege = town && town->fortificationsLevel().wallsHealth > 0;
	if(!siege && battlefield != BattleField::NONE && BattleScene::exists(battlefield.getInfo()->graphics))
		return battlefield.getInfo()->graphics;

	return ImagePath();
}

void BattleWindow::createDesk()
{
	OBJECT_CONSTRUCTION;

	const Point screen = ENGINE->screenDimensions();
	pos = Rect(Point(0, 0), screen);
	const int deskHeight = deskConfig["height"].Integer();

	// 战场按原大水平居中，最下一排格子压进书案；战场控件只到书案上沿（屏幕层只在这里挖洞，书案每帧不会被抹掉）
	auto & field = owner.fieldController;
	const Point fieldAt((screen.x - fieldImageSize.x) / 2, screen.y - deskHeight - deskConfig["fieldAboveDesk"].Integer());
	field->moveTo(fieldAt);
	field->pos.h = screen.y - deskHeight - fieldAt.y;

	// 2.5D 场景：战场控件铺满书案以上的整块屏幕，格子按相机投影（没配场景的战场返回 false，照旧）
	const Rect sceneArea(0, 0, screen.x, screen.y - deskHeight);
	const bool sceneEnabled = field->enableScene(plannedScene(owner.getBattle()->battleGetDefendedTown(), owner.getBattle()->battleGetBattlefieldType()), sceneArea);

	// 宽幅底图：按这块战场的底图名在 "wide" 表里找（攻城、原版地形没有，平铺底纹）。2.5D 场景自己铺满屏幕，用不着
	JsonNode wide;
	if(!sceneEnabled && !owner.siegeController)
	{
		const auto battlefield = owner.getBattle()->battleGetBattlefieldType();
		if(battlefield != BattleField::NONE)
		{
			const auto graphics = battlefield.getInfo()->graphics;
			for(const auto & entry : deskConfig["wide"].Struct())
				if(ImagePath::builtin(entry.first) == graphics)
					wide = entry.second;
		}
	}
	backdrop = std::make_unique<BattleDeskBackdrop>(wide, ImagePath::fromJson(deskConfig["backdrop"]), Rect(fieldAt, fieldImageSize), screen);
	// 战场底图换成合成时配过色的那一块，和四周的宽幅底图接得上
	if(!wide.isNull())
		field->replaceBackground(ImagePath::fromJson(wide["field"]));

	desk = std::make_shared<BattleDesk>(owner, deskConfig);
	enemyBanner.reset();
	if(deskConfig["enemy"].isStruct())
		enemyBanner = std::make_shared<BattleEnemyBanner>(owner, deskConfig["enemy"]);

	// 悬停说明一行要画在书案之后；换分辨率重排时留着原来的控件（战报都在里面），挪到最上层
	if(!console)
	{
		const auto statusColor = BattleDeskJson::color(deskConfig["center"]["colors"]["status"], ColorRGBA(46, 36, 28));
		console = std::make_shared<BattleConsole>(owner, desk->statusArea(), 0, statusColor);
		owner.console = console;
	}
	else
	{
		console->pos = desk->statusArea();
		moveChildForeground(console.get());
	}

	logScroll = std::make_shared<BattleLogScroll>(owner, deskConfig["scroll"], console, backdrop.get(), field->pos);
	console->setWrapWidth(logScroll->textWidth());

	std::weak_ptr<BattleConsole> weakConsole = console;
	desk->setStatusShown([weakConsole]()
	{
		auto status = weakConsole.lock();
		return status && status->hasStatusText();
	});

	// 卷轴落在战场里的部分由战场那一层画；被卷轴、出手顺序、头像盖住的格子不接收点击。
	// 回调只拿弱引用：战斗窗先于战场销毁时回调自动失效
	std::weak_ptr<BattleLogScroll> weakScroll = logScroll;
	std::weak_ptr<BattleDesk> weakDesk = desk;
	field->backgroundOverlay = [weakScroll, weakDesk, sceneEnabled](Canvas & fieldCanvas)
	{
		// 2.5D 场景里战场占满屏幕、最前一排伸到左下角：栏底的淡晕铺在人脚下，不罩住人
		if(auto deskPanel = weakDesk.lock(); deskPanel && sceneEnabled)
			deskPanel->paintOnLayer(fieldCanvas);
		if(auto scroll = weakScroll.lock())
			scroll->paintSepiaInField(fieldCanvas);
	};
	field->fieldOverlay = [this, weakScroll, weakDesk, sceneEnabled](Canvas & canvas)
	{
		// 两侧布局：左右栏底的淡晕先画（GPU 合成时 canvas 是战场层；软件渲染时书案自己画，这里不画）
		if(auto deskPanel = weakDesk.lock(); deskPanel && !sceneEnabled && ENGINE->screenHandler().isGpuRenderingEnabled())
			deskPanel->paintOnLayer(canvas);
		if(auto scroll = weakScroll.lock())
			scroll->paintInField(canvas);
		if(actionMenu)
			actionMenu->paintOnLayer(canvas);
		// 出手顺序的悬停详情卡压在最上面
		if(queue && queue->isActive() && ENGINE->screenHandler().isGpuRenderingEnabled())
			queue->paintUnitCard(canvas);
	};
	// GPU 合成：屏幕层的洞挖到书案上沿，宽幅底图和卷轴画心下的去色暖褐先画进战场层（见 BattleFieldController::layerHole）。
	// backdrop 归战斗窗，战场先于战斗窗销毁；换分辨率重排时 createDesk 重设这几个回调
	const BattleDeskBackdrop * layerBackdrop = backdrop.get();
	field->layerHole = Rect(0, 0, screen.x, field->pos.bottom());
	const Rect hole = field->layerHole;
	field->layerUnderlay = [layerBackdrop, hole, weakScroll, sceneEnabled](Canvas & layer)
	{
		// 2.5D 场景自己画满整块屏幕
		if(sceneEnabled)
			return;
		layerBackdrop->paint(layer, hole);
		if(auto scroll = weakScroll.lock())
			scroll->paintSepiaUnder(layer);
	};
	field->coveredAt = [this, weakScroll, weakDesk](const Point & position)
	{
		auto scroll = weakScroll.lock();
		auto deskPanel = weakDesk.lock();
		if(!scroll || !deskPanel)
			return false;
		if(scroll->covers(position) || deskPanel->portraitArea().isInside(position))
			return true;
		if(actionMenu && actionMenu->covers(position))
			return true;
		return queue && queue->isActive() && queue->pos.isInside(position);
	};

	createDeskButtons();
}

void BattleWindow::createActionMenu()
{
	OBJECT_CONSTRUCTION;

	BattleActionMenu::Callbacks callbacks;
	callbacks.attack = [this]() { owner.actionsController->enterAttackMode(); };
	callbacks.cast = [this]() { castFromMenu(); };
	callbacks.defend = [this]() { bDefencef(); };
	callbacks.wait = [this]() { bWaitf(); };
	callbacks.tacticNext = [this]() { bTacticNextStack(); };
	callbacks.tacticEnd = [this]() { bTacticPhaseEnd(); };
	callbacks.canCast = [this]() { return canCastFromMenu(); };
	actionMenu = std::make_shared<BattleActionMenu>(owner, std::as_const(deskConfig)["actionMenu"], callbacks);

	// 整案模式的战场回调在 createDesk 里一并设好；原版布局只需要菜单自己的
	if(!deskMode)
	{
		auto & field = owner.fieldController;
		field->fieldOverlay = [this](Canvas & canvas)
		{
			if(actionMenu)
				actionMenu->paintOnLayer(canvas);
		};
		field->coveredAt = [this](const Point & position)
		{
			return actionMenu && actionMenu->covers(position);
		};
	}
}

bool BattleWindow::canCastFromMenu() const
{
	const CStack * stack = owner.stacksController->getActiveStack();
	if(!stack || owner.isInTacticsMode())
		return false;

	if(const auto * hero = owner.currentHero())
	{
		const auto problem = owner.getBattle()->battleCanCastSpell(hero, spells::Mode::HERO);
		if(problem == ESpellCastProblem::OK || problem == ESpellCastProblem::MAGIC_IS_BLOCKED)
			return true;
	}
	return stack->canCast() && (stack->hasBonusOfType(BonusType::SPELLCASTER) || owner.getBattle()->battleCanTargetEmptyHex(stack));
}

void BattleWindow::castFromMenu()
{
	if(const auto * hero = owner.currentHero())
	{
		const auto problem = owner.getBattle()->battleCanCastSpell(hero, spells::Mode::HERO);
		if(problem == ESpellCastProblem::OK || problem == ESpellCastProblem::MAGIC_IS_BLOCKED)
		{
			bSpellf();
			return;
		}
	}
	owner.actionsController->enterCreatureCastingMode();
}

void BattleWindow::addDeskButton(const std::string & name, const Point & position, const JsonNode & image, const std::string & help, EShortcut key)
{
	auto button = std::make_shared<CButton>(position - pos.topLeft(), AnimationPath::fromJson(image), CButton::tooltipLocalized(help));
	button->setHoverable(true);
	addButtonWithHotkey(name, button, key);
	deskButtonNames.push_back(name);
}

void BattleWindow::createDeskButtons()
{
	OBJECT_CONSTRUCTION;

	for(const auto & name : deskButtonNames)
		removeWidget(name);
	deskButtonNames.clear();

	// 右段下排：设置、议和、遁走、托管；中段左端功法谱。
	// 防御 / 待机、布阵的下一队 / 结束布阵都在单位旁的行动菜单里（BattleActionMenu），书案上不再放长键；快捷键照旧
	// 水墨书案（right.buttons，概念图 06）：右段的键按列表摆（圆章四枚 + 防御、等待两张纸条键），位置相对右段左上角
	const auto & list = deskConfig["right"]["buttons"];
	if(list.isVector())
	{
		const Point origin = desk->rightPanelPosition();
		for(const auto & entry : list.Vector())
			addDeskButton(entry["name"].String(), origin + Point(entry["x"].Integer(), entry["y"].Integer()), entry["image"], entry["help"].String(),
				ENGINE->shortcuts().findShortcut(entry["shortcut"].String()));
		// 功法谱键：书案中段“功法”两字；没有 center.book（两侧布局去掉功法格）就不建，功法从单位旁的行动菜单进，快捷键照旧
		if(deskConfig["center"]["book"].isVector())
			addDeskButton("deskCast", desk->bookPosition(), deskConfig["center"]["bookImage"], "core.help.385", EShortcut::BATTLE_CAST_SPELL);
		return;
	}

	const auto & keys = deskConfig["right"]["keys"];
	const int pitch = deskConfig["right"]["keyPitch"].Integer();
	const Point system = desk->systemKeysPosition();
	addDeskButton("deskOptions", system, keys["keySystem"], "core.help.381", EShortcut::GLOBAL_OPTIONS);
	addDeskButton("deskSurrender", system + Point(pitch, 0), keys["keySurrender"], "core.help.379", EShortcut::BATTLE_SURRENDER);
	addDeskButton("deskFlee", system + Point(2 * pitch, 0), keys["keyRetreat"], "core.help.380", EShortcut::BATTLE_RETREAT);
	addDeskButton("deskAutofight", system + Point(3 * pitch, 0), keys["keyAuto"], "core.help.382", EShortcut::BATTLE_AUTOCOMBAT);
	addDeskButton("deskCast", desk->bookPosition(), deskConfig["center"]["bookImage"], "core.help.385", EShortcut::BATTLE_CAST_SPELL);
}

void BattleWindow::createQueue()
{
	OBJECT_CONSTRUCTION;

	if(deskMode)
	{
		// 出手顺序：横排在卷轴战报右边、按屏幕中线居中；竖排（queue.layout = "column"）贴屏幕右边、排到书案上沿
		const int deskTop = desk->queueBottom();
		queue = std::make_shared<StackQueue>(owner, deskConfig["queue"], logScroll->pos.right() + 4, deskTop);
		if(!settings["battle"]["showQueue"].Bool())
			queue->disable();
		return;
	}

	//create stack queue and adjust our own position
	bool embedQueue;
	bool showQueue = settings["battle"]["showQueue"].Bool();
	std::string queueSize = settings["battle"]["queueSize"].String();

	if(queueSize == "auto")
		embedQueue = ENGINE->screenDimensions().y < 700;
	else
		embedQueue = ENGINE->screenDimensions().y < 700 || queueSize == "small";

	queue = std::make_shared<StackQueue>(embedQueue, owner);
	if(!embedQueue && showQueue)
	{
		//re-center, taking into account stack queue position
		pos.y -= queue->pos.h;
		pos.h += queue->pos.h;
	}
	if(showQueue)
		pos = center();

	if (!showQueue)
		queue->disable();
}

void BattleWindow::createStickyHeroInfoWindows()
{
	OBJECT_CONSTRUCTION;

	// 整案模式：本方修士在书案修士卡上，不另开浮窗
	if(deskMode)
		return;

	if(owner.defendingHeroInstance)
	{
		InfoAboutHero info;
		info.initFromHero(owner.defendingHeroInstance, InfoAboutHero::EInfoLevel::INBATTLE);
		defenderHeroWindow = std::make_shared<HeroInfoBasicPanel>(info, nullptr);
	}
	if(owner.attackingHeroInstance)
	{
		InfoAboutHero info;
		info.initFromHero(owner.attackingHeroInstance, InfoAboutHero::EInfoLevel::INBATTLE);
		attackerHeroWindow = std::make_shared<HeroInfoBasicPanel>(info, nullptr);
	}

	bool showInfoWindows = settings["battle"]["stickyHeroInfoWindows"].Bool();

	if(!showInfoWindows)
	{
		if(attackerHeroWindow)
			attackerHeroWindow->disable();

		if(defenderHeroWindow)
			defenderHeroWindow->disable();
	}

	setPositionInfoWindow();
}

void BattleWindow::createQuickSpellWindow()
{
	OBJECT_CONSTRUCTION;

	if(deskMode)
	{
		// 书案中段一排功法格、右段上排单兵动作方键，始终显示
		quickSpellWindow = std::make_shared<QuickSpellPanel>(owner, deskConfig["center"], desk->visibleSpellSlots());
		quickSpellWindow->moveTo(desk->spellSlotsPosition());
		// 热座对战换边时这里会随出手顺序重建，修士卡也跟着换成当前一方
		desk->refresh();

		unitActionWindow = std::make_shared<UnitActionPanel>(owner, deskConfig["right"]);
		unitActionWindow->moveTo(desk->actionKeysPosition());
		if(owner.actionsController)
			owner.actionsController->activateStack();
		return;
	}

	// 两侧上下叠放时：快捷功法排成两列六行，单位动作面板只占修士浮窗下面那一段
	const bool compact = compactSidePanels();
	quickSpellWindow = std::make_shared<QuickSpellPanel>(owner, compact);
	quickSpellWindow->moveTo(horizontalQuickSpells ? owner.fieldController->pos.topLeft() + Point(0, 600) : Point(pos.x - quickSpellWindow->pos.w, pos.y));

	unitActionWindow = std::make_shared<UnitActionPanel>(owner, compact ? 390 : 600);
	unitActionWindow->moveTo(Point(pos.x + pos.w, pos.y));

	if(settings["battle"]["enableQuickSpellPanel"].Bool())
		showStickyQuickSpellWindow();
	else
		hideStickyQuickSpellWindow();
}

void BattleWindow::toggleStickyQuickSpellVisibility()
{
	// 整案模式功法格、动作键长在书案上，不能收
	if(deskMode)
		return;

	if(settings["battle"]["enableQuickSpellPanel"].Bool())
		hideStickyQuickSpellWindow();
	else
		showStickyQuickSpellWindow();
}

void BattleWindow::hideStickyQuickSpellWindow()
{
	Settings showStickyQuickSpellWindow = settings.write["battle"]["enableQuickSpellPanel"];
	showStickyQuickSpellWindow->Bool() = false;

	quickSpellWindow->disable();
	unitActionWindow->disable();

	createTimerInfoWindows();
	setPositionInfoWindow();
	ENGINE->windows().totalRedraw();
}

void BattleWindow::showStickyQuickSpellWindow()
{
	Settings showStickyQuickSpellWindow = settings.write["battle"]["enableQuickSpellPanel"];
	showStickyQuickSpellWindow->Bool() = true;

	auto hero = owner.getBattle()->battleGetMyHero();

	bool quickSpellWindowVisible = (horizontalQuickSpells || hasSpaceForQuickActions()) && hero != nullptr && hero->canCastSpells();
	bool unitActionWindowVisible = hasSpaceForQuickActions();

	quickSpellWindow->setEnabled(quickSpellWindowVisible);
	unitActionWindow->setEnabled(unitActionWindowVisible);

	if(owner.actionsController && unitActionWindowVisible) // needed after resize of window
		owner.actionsController->activateStack();

	createTimerInfoWindows();
	setPositionInfoWindow();
	ENGINE->windows().totalRedraw();
}

void BattleWindow::createTimerInfoWindows()
{
	OBJECT_CONSTRUCTION;

	if(deskMode && inkTimerLayout().isStruct())
	{
		createInkClocks();
		return;
	}

	if(deskMode)
	{
		// 整案模式：计时器放在右上角出手顺序下面
		if(GAME->interface()->cb->getStartInfo()->turnTimerInfo.battleTimer != 0 || GAME->interface()->cb->getStartInfo()->turnTimerInfo.unitTimer != 0)
		{
			PlayerColor attacker = owner.getBattle()->sideToPlayer(BattleSide::ATTACKER);
			PlayerColor defender = owner.getBattle()->sideToPlayer(BattleSide::DEFENDER);
			if(attacker.isValidPlayer())
				attackerTimerWidget = std::make_shared<TurnTimerWidget>(Point(pos.w - 164, 72), attacker);
			if(defender.isValidPlayer())
				defenderTimerWidget = std::make_shared<TurnTimerWidget>(Point(pos.w - 82, 72), defender);
		}
		return;
	}

	// 上下叠放时计时器和修士浮窗一样贴着战场
	int xOffsetAttacker = horizontalQuickSpells || quickSpellWindow->isDisabled() || compactSidePanels() ? 0 : -51;
	int xOffsetDefender = unitActionWindow->isDisabled() || compactSidePanels() ? 0 : 51;

	if(GAME->interface()->cb->getStartInfo()->turnTimerInfo.battleTimer != 0 || GAME->interface()->cb->getStartInfo()->turnTimerInfo.unitTimer != 0)
	{
		PlayerColor attacker = owner.getBattle()->sideToPlayer(BattleSide::ATTACKER);
		PlayerColor defender = owner.getBattle()->sideToPlayer(BattleSide::DEFENDER);

		if (attacker.isValidPlayer())
		{
			if (placeInfoWindowsOutside())
				attackerTimerWidget = std::make_shared<TurnTimerWidget>(Point(-76 + xOffsetAttacker, 0), attacker);
			else
				attackerTimerWidget = std::make_shared<TurnTimerWidget>(Point(1, 135), attacker);
		}

		if (defender.isValidPlayer())
		{
			if (placeInfoWindowsOutside())
				defenderTimerWidget = std::make_shared<TurnTimerWidget>(Point(pos.w + xOffsetDefender, 0), defender);
			else
				defenderTimerWidget = std::make_shared<TurnTimerWidget>(Point(pos.w - 78, 135), defender);
		}
	}
}

void BattleWindow::createInkClocks()
{
	OBJECT_CONSTRUCTION;

	const auto callback = GAME->interface()->cb;
	const auto & limits = callback->getStartInfo()->turnTimerInfo;
	// 两边都是真人时，服务器只在设了本手限时的对局里走表；打野怪则几池时间挨个走，只设了回合限时也一样
	if(!limits.isBattleEnabled() || (!onlyOnePlayerHuman && limits.unitTimer == 0))
		return;

	const bool defending = owner.getBattle()->battleGetMySide() == BattleSide::DEFENDER;
	const auto createClock = [this, &callback, &limits](BattleSide side, bool mine) -> std::shared_ptr<CIntObject>
	{
		const PlayerColor player = owner.getBattle()->sideToPlayer(side);
		if(!player.isValidPlayer() || !callback->getStartInfo()->playerInfos.at(player).isControlledByHuman())
			return nullptr;

		const auto counting = [this, side]()
		{
			const auto battle = owner.getBattle();
			if(battle->battleTacticDist() > 0)
				return battle->battleGetTacticsSide() == side;
			const auto * unit = battle->battleActiveUnit();
			return unit && unit->unitSide() == side;
		};
		// 大地图的计时牌在斗法时也照样响提示音，只有没有它的对局才由这里响
		const bool withAlarm = mine && (!adventureInt || limits.turnTimer == 0);
		return std::make_shared<InkBattleClock>(mine ? "own" : "foe", player, counting, withAlarm);
	};
	attackerTimerWidget = createClock(BattleSide::ATTACKER, !defending);
	defenderTimerWidget = createClock(BattleSide::DEFENDER, defending);
}

std::shared_ptr<BattleConsole> BattleWindow::buildBattleConsole(const JsonNode & config) const
{
	auto rect = readRect(config["rect"]);
	auto offset = readPosition(config["imagePosition"]);
	auto background = widget<CPicture>("menuBattle");
	return std::make_shared<BattleConsole>(owner, background, rect.topLeft(), offset, rect.dimensions() );
}

void BattleWindow::useSpellIfPossible(int slot)
{
	SpellID id;
	bool fromSettings;
	std::tie(id, fromSettings) = quickSpellWindow->getSpells()[slot];

	if(id == SpellID::NONE)
		return;

	if(id.hasValue() && owner.getBattle()->battleGetMyHero() && id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, owner.getBattle()->battleGetMyHero()))
	{
		owner.castThisSpell(id);
	}
};

void BattleWindow::toggleQueueVisibility()
{
	if(settings["battle"]["showQueue"].Bool())
		hideQueue();
	else
		showQueue();
}

void BattleWindow::toggleBattleSetting(const std::string & name)
{
	Settings setting = settings.write["battle"][name];
	setting->Bool() = !setting->Bool();
	owner.redrawBattlefield();
}

void BattleWindow::toggleStackInfoWindowsVisibility()
{
	Settings setting = settings.write["battle"]["stackInfoBasicPanel"];
	setting->Bool() = !setting->Bool();
	bool show = setting->Bool();

	if(attackerStackWindow)
		attackerStackWindow->setEnabled(show);
	if(defenderStackWindow)
		defenderStackWindow->setEnabled(show);

	ENGINE->windows().totalRedraw();
}

void BattleWindow::hideQueue()
{
	if(settings["battle"]["showQueue"].Bool() == false)
		return;

	Settings showQueue = settings.write["battle"]["showQueue"];
	showQueue->Bool() = false;

	queue->disable();

	if(deskMode)
	{
		ENGINE->windows().totalRedraw();
		return;
	}

	if (!queue->embedded)
	{
		//re-center, taking into account stack queue position
		pos.y += queue->pos.h;
		pos.h -= queue->pos.h;
	}
	pos = center();
	setPositionInfoWindow();
	ENGINE->windows().totalRedraw();
}

void BattleWindow::showQueue()
{
	if(settings["battle"]["showQueue"].Bool() == true)
		return;

	Settings showQueue = settings.write["battle"]["showQueue"];
	showQueue->Bool() = true;

	createQueue();
	updateQueue();
	setPositionInfoWindow();
	ENGINE->windows().totalRedraw();
}

void BattleWindow::toggleStickyHeroWindowsVisibility()
{
	if(settings["battle"]["stickyHeroInfoWindows"].Bool())
		hideStickyHeroWindows();
	else
		showStickyHeroWindows();
}

void BattleWindow::hideStickyHeroWindows()
{
	if(settings["battle"]["stickyHeroInfoWindows"].Bool() == false)
		return;

	Settings showStickyHeroInfoWindows = settings.write["battle"]["stickyHeroInfoWindows"];
	showStickyHeroInfoWindows->Bool() = false;

	if(attackerHeroWindow)
		attackerHeroWindow->disable();

	if(defenderHeroWindow)
		defenderHeroWindow->disable();

	// 上下叠放时侧面板要顶上去
	setPositionInfoWindow();
	ENGINE->windows().totalRedraw();
}

void BattleWindow::showStickyHeroWindows()
{
	if(settings["battle"]["stickyHeroInfoWindows"].Bool() == true)
		return;

	Settings showStickyHeroInfoWindows = settings.write["battle"]["stickyHeroInfoWindows"];
	showStickyHeroInfoWindows->Bool() = true;


	createStickyHeroInfoWindows();
	ENGINE->windows().totalRedraw();
}

void BattleWindow::updateQueue()
{
	queue->update();
	createQuickSpellWindow();
}

void BattleWindow::setPositionInfoWindow()
{
	// 整案模式没有修士、兵种浮窗
	if(deskMode)
		return;

	if(compactSidePanels() && !unitActionWindow->isDisabled())
	{
		setPositionCompactSides();
		return;
	}

	int xOffsetAttacker = horizontalQuickSpells || quickSpellWindow->isDisabled() ? 0 : -51;
	int xOffsetDefender = unitActionWindow->isDisabled() ? 0 : 51;

	int yOffsetAttacker = attackerTimerWidget ? attackerTimerWidget->pos.h + 9 : 0;
	int yOffsetDefender = defenderTimerWidget ? defenderTimerWidget->pos.h + 9 : 0;

	if(defenderHeroWindow)
	{
		Point position = placeInfoWindowsOutside()
				? Point(pos.x + pos.w - 1 + xOffsetDefender, pos.y - 1 + yOffsetDefender)
				: Point(pos.x + pos.w -79, pos.y + 195);
		defenderHeroWindow->moveTo(position);
		defenderHeroWindow->setAboveBattlefield(!placeInfoWindowsOutside());
	}
	if(attackerHeroWindow)
	{
		Point position = placeInfoWindowsOutside()
				? Point(pos.x - 77 + xOffsetAttacker, pos.y - 1 + yOffsetAttacker)
				: Point(pos.x + 1, pos.y + 195);
		attackerHeroWindow->moveTo(position);
		attackerHeroWindow->setAboveBattlefield(!placeInfoWindowsOutside());
	}
	if(defenderStackWindow)
	{
		Point position = placeInfoWindowsOutside()
				? Point(pos.x + pos.w - 1 + xOffsetDefender, defenderHeroWindow ? defenderHeroWindow->pos.y + 210 : pos.y - 1 + yOffsetDefender)
				: Point(pos.x + pos.w -79, defenderHeroWindow ? defenderHeroWindow->pos.y : pos.y + 195);
		defenderStackWindow->moveTo(position);
		defenderStackWindow->setAboveBattlefield(!placeInfoWindowsOutside());
	}
	if(attackerStackWindow)
	{
		Point position = placeInfoWindowsOutside()
				? Point(pos.x - 77 + xOffsetAttacker, attackerHeroWindow ? attackerHeroWindow->pos.y + 210 : pos.y - 1 + yOffsetAttacker)
				: Point(pos.x + 1, attackerHeroWindow ? attackerHeroWindow->pos.y : pos.y + 195);
		attackerStackWindow->moveTo(position);
		attackerStackWindow->setAboveBattlefield(!placeInfoWindowsOutside());
	}
}

void BattleWindow::updateHeroInfoWindow(uint8_t side, const InfoAboutHero & hero)
{
	std::shared_ptr<HeroInfoBasicPanel> panelToUpdate = side == 0 ? attackerHeroWindow : defenderHeroWindow;
	// 整案模式没有修士浮窗，书案修士卡自己定时刷新
	if(panelToUpdate)
		panelToUpdate->update(hero);
}

void BattleWindow::updateStackInfoWindow(const CStack * stack)
{
	OBJECT_CONSTRUCTION;

	// 整案模式不开兵种浮窗（右键兵种看详情）
	if(deskMode)
		return;

	bool showInfoWindows = settings["battle"]["stackInfoBasicPanel"].Bool();

	if(stack && stack->unitSide() == BattleSide::DEFENDER)
	{
		defenderStackWindow = std::make_shared<StackInfoBasicPanel>(stack, true);
		defenderStackWindow->setEnabled(showInfoWindows);
	}
	else
		defenderStackWindow = nullptr;
	
	if(stack && stack->unitSide() == BattleSide::ATTACKER)
	{
		attackerStackWindow = std::make_shared<StackInfoBasicPanel>(stack, true);
		attackerStackWindow->setEnabled(showInfoWindows);
	}
	else
		attackerStackWindow = nullptr;
	
	createTimerInfoWindows();
	setPositionInfoWindow();
	redraw();
}

void BattleWindow::heroManaPointsChanged(const CGHeroInstance * hero)
{
	if(hero == owner.attackingHeroInstance || hero == owner.defendingHeroInstance)
	{
		InfoAboutHero heroInfo = InfoAboutHero();
		heroInfo.initFromHero(hero, InfoAboutHero::INBATTLE);

		updateHeroInfoWindow(hero == owner.attackingHeroInstance ? 0 : 1, heroInfo);
	}
	else
	{
		logGlobal->error("BattleWindow::heroManaPointsChanged: 'Mana points changed' called for hero not belonging to current battle window");
	}
}

void BattleWindow::activate()
{
	ENGINE->setStatusbar(console);
	CIntObject::activate();
	GAME->interface()->cingconsole->activate();
}

void BattleWindow::deactivate()
{
	ENGINE->setStatusbar(nullptr);
	CIntObject::deactivate();
	GAME->interface()->cingconsole->deactivate();
}

bool BattleWindow::captureThisKey(EShortcut key)
{
	return owner.openingPlaying();
}

void BattleWindow::keyPressed(EShortcut key)
{
	if (owner.openingPlaying())
	{
		owner.openingEnd();
		return;
	}
	InterfaceObjectConfigurable::keyPressed(key);
}

void BattleWindow::clickPressed(const Point & cursorPosition)
{
	if (owner.openingPlaying())
	{
		owner.openingEnd();
		return;
	}
	InterfaceObjectConfigurable::clickPressed(cursorPosition);
}

void BattleWindow::tacticPhaseStarted()
{
	// 整案模式：布阵键在单位旁的行动菜单里，随布阵阶段自己换
	if(deskMode)
		return;

	auto menuBattle = widget<CIntObject>("menuBattle");
	auto console = widget<CIntObject>("console");
	auto menuTactics = widget<CIntObject>("menuTactics");
	auto tacticNext = widget<CIntObject>("tacticNext");
	auto tacticEnd = widget<CIntObject>("tacticEnd");

	menuBattle->disable();
	console->disable();

	menuTactics->enable();
	tacticNext->enable();
	tacticEnd->enable();

	redraw();
}

void BattleWindow::tacticPhaseEnded()
{
	if(deskMode)
		return;

	auto menuBattle = widget<CIntObject>("menuBattle");
	auto console = widget<CIntObject>("console");
	auto menuTactics = widget<CIntObject>("menuTactics");
	auto tacticNext = widget<CIntObject>("tacticNext");
	auto tacticEnd = widget<CIntObject>("tacticEnd");

	menuBattle->enable();
	console->enable();

	menuTactics->disable();
	tacticNext->disable();
	tacticEnd->disable();

	redraw();
}

void BattleWindow::bOptionsf()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	ENGINE->cursor().set(Cursor::Map::POINTER);

	ENGINE->windows().createAndPushWindow<SettingsMainWindow>(&owner);
}

void BattleWindow::bSurrenderf()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	if(ownHeroLossEndsScenario())
	{
		owner.curInt->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.battle.escapeImpossibleCritical"));
		return;
	}

	int cost = owner.getBattle()->battleGetSurrenderCost();
	if(cost >= 0)
	{
		MetaString surrenderMessage = MetaString::createFromTextID("core.genrltxt.32"); //%s states: "I will accept your surrender and grant you and your troops safe passage for the price of %d gold."
		const InfoAboutHero enemyHero = owner.getBattle()->battleGetEnemyHero();
		if(enemyHero.name.empty())
		{
			// army without a hero, e.g. neutral monsters - strongest of their remaining units speaks on their behalf
			auto enemyStacks = owner.getBattle()->battleGetStacks(CPlayerBattleCallback::ONLY_ENEMY);
			auto strongest = vstd::maxElementByFun(enemyStacks, [](const CStack * stack){ return stack->unitType()->getAIValue(); });

			if(strongest != enemyStacks.end())
				surrenderMessage.replaceNameSingular((*strongest)->unitType()->getId());
			else
				surrenderMessage.replaceRawString("");
		}
		else
			surrenderMessage.replaceRawString(enemyHero.name.toString(&GAME->translator()));

		surrenderMessage.replaceNumber(cost);
		// 水墨版：浅纸议和框（布局 battleWindow2.json "inkRetreat"."surrender"）
		if(InkRetreatWindow::available(InkRetreatWindow::Mode::SURRENDER))
			ENGINE->windows().createAndPushWindow<InkRetreatWindow>(owner, InkRetreatWindow::Mode::SURRENDER, cost, [this](){ reallySurrender(); });
		else
			owner.curInt->showYesNoDialog(surrenderMessage.toString(&GAME->translator()), [this](){ reallySurrender(); }, nullptr);
	}
}

bool BattleWindow::ownHeroLossEndsScenario() const
{
	const CGHeroInstance * ownHero = nullptr;
	if(owner.attackingHeroInstance && owner.attackingHeroInstance->tempOwner == owner.curInt->cb->getPlayerID())
		ownHero = owner.attackingHeroInstance;
	if(owner.defendingHeroInstance && owner.defendingHeroInstance->tempOwner == owner.curInt->cb->getPlayerID())
		ownHero = owner.defendingHeroInstance;

	if(ownHero && ownHero->isMissionCritical())
		return true;

	return owner.curInt->cb->howManyTowns() == 0 && owner.curInt->cb->howManyHeroes() == 1;
}

void BattleWindow::bFleef()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	if(ownHeroLossEndsScenario())
	{
		owner.curInt->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.battle.escapeImpossibleCritical"));
		return;
	}

	if ( owner.getBattle()->battleCanFlee() )
	{
		auto ony = std::bind(&BattleWindow::reallyFlee,this);
		// 水墨版：深墨遁走框（布局 battleWindow2.json "inkRetreat"."flee"）
		if(InkRetreatWindow::available(InkRetreatWindow::Mode::FLEE))
			ENGINE->windows().createAndPushWindow<InkRetreatWindow>(owner, InkRetreatWindow::Mode::FLEE, 0, ony);
		else
			owner.curInt->showYesNoDialog(LIBRARY->generaltexth->allTexts[28], ony, nullptr); //Are you sure you want to retreat?
	}
	else
	{
		std::vector<std::shared_ptr<CComponent>> comps;
		std::string heroNameTextID;
		//calculating fleeing hero's name
		if (owner.attackingHeroInstance)
			if (owner.attackingHeroInstance->tempOwner == owner.curInt->cb->getPlayerID())
				heroNameTextID = owner.attackingHeroInstance->getNameTextID();
		if (owner.defendingHeroInstance)
			if (owner.defendingHeroInstance->tempOwner == owner.curInt->cb->getPlayerID())
				heroNameTextID = owner.defendingHeroInstance->getNameTextID();
		//calculating text
		MetaString txt = MetaString::createFromTextID("core.genrltxt.340"); //The Shackles of War are present.  %s can not retreat!
		txt.replaceTextID(heroNameTextID);

		//printing message
		owner.curInt->showInfoDialog(txt.toString(&GAME->translator()), comps);
	}
}

void BattleWindow::reallyFlee()
{
	owner.giveCommand(EActionType::RETREAT);
	ENGINE->cursor().set(Cursor::Map::POINTER);
}

const CGTownInstance * BattleWindow::findTownWithMarketplace() const
{
	for(const CGTownInstance * town : owner.curInt->cb->getTownsInfo())
	{
		if(town->hasBuilt(BuildingID::MARKETPLACE))
			return town;
	}

	return nullptr;
}

bool BattleWindow::canOfferMarketplaceForSurrender() const
{
	// The feature can be granted either to the hero (e.g. artifact) or to the player
	// (e.g. global/player-wide config bonus). Accept either source.
	const CGHeroInstance * hero = owner.getBattle()->battleGetMyHero();
	return hero && hero->hasBonusOfType(BonusType::SURRENDER_MARKETPLACE_ACCESS);
}

void BattleWindow::offerMarketplaceForSurrender()
{
	const CGTownInstance * townWithMarket = findTownWithMarketplace();
	if(!townWithMarket)
	{
		owner.curInt->showInfoDialog(LIBRARY->generaltexth->allTexts[29]); //You don't have enough gold!
		return;
	}

	const CGHeroInstance * hero = owner.getBattle()->battleGetMyHero();
	const int goldBeforeMarketplace = owner.curInt->cb->getResourceAmount(EGameResID::GOLD);

	owner.curInt->showYesNoDialog(
		LIBRARY->generaltexth->translate("vcmi.battle.surrender.tryMarketplace"),
		[this, townWithMarket, hero, goldBeforeMarketplace]()
		{
			ENGINE->windows().createAndPushWindow<CMarketWindow>(
				townWithMarket,
				hero,
				[this, goldBeforeMarketplace]()
				{
					const bool soldResourcesForGold = owner.curInt->cb->getResourceAmount(EGameResID::GOLD) > goldBeforeMarketplace;
					reallySurrender(false, soldResourcesForGold);
				},
				EMarketMode::RESOURCE_RESOURCE,
				true,
				owner.curInt.get());
		},
		nullptr);
}

void BattleWindow::reallySurrender(bool allowMarketplaceOffer, bool marketplaceSaleFailed)
{
	if (owner.curInt->cb->getResourceAmount(EGameResID::GOLD) < owner.getBattle()->battleGetSurrenderCost())
	{
		if(allowMarketplaceOffer && canOfferMarketplaceForSurrender())
			offerMarketplaceForSurrender();
		else if(marketplaceSaleFailed)
			owner.curInt->showInfoDialog(LIBRARY->generaltexth->translate("vcmi.battle.surrender.marketplaceFailed"));
		else
			owner.curInt->showInfoDialog(LIBRARY->generaltexth->allTexts[29]); //You don't have enough gold!
	}
	else
	{
		owner.giveCommand(EActionType::SURRENDER);
		ENGINE->cursor().set(Cursor::Map::POINTER);
	}
}

void BattleWindow::setPossibleActions(const std::vector<PossiblePlayerBattleAction> & actions)
{
	unitActionWindow->setPossibleActions(actions);
}

void BattleWindow::bAutofightf()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	if(settings["battle"]["endWithAutocombat"].Bool() && onlyOnePlayerHuman)
	{
		endWithAutocombat();
		return;
	}

	//Stop auto-fight mode
	if(owner.curInt->isAutoFightOn)
	{
		assert(owner.curInt->autofightingAI);
		owner.curInt->isAutoFightOn = false;
		logGlobal->trace("Stopping the autofight...");
	}
	else if(!owner.curInt->autofightingAI)
	{
		owner.curInt->isAutoFightOn = true;
		blockUI(true);

		owner.curInt->prepareAutoFightingAI(owner.getBattleID(), owner.army1, owner.army2, int3(0,0,0), owner.attackingHeroInstance, owner.defendingHeroInstance, owner.getBattle()->battleGetMySide());
		owner.requestAutofightingAIToTakeAction();
	}
}

void BattleWindow::bSpellf()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	if (!owner.makingTurn())
		return;

	auto myHero = owner.currentHero();
	if(!myHero)
		return;

	ENGINE->cursor().set(Cursor::Map::POINTER);

	ESpellCastProblem spellCastProblem = owner.getBattle()->battleCanCastSpell(myHero, spells::Mode::HERO);

	if(spellCastProblem == ESpellCastProblem::OK)
	{
		CInkSpellWindow::show(myHero, owner.curInt.get(), true);
	}
	else if (spellCastProblem == ESpellCastProblem::MAGIC_IS_BLOCKED)
	{
		//TODO: move to spell mechanics, add more information to spell cast problem
		//Handle Orb of Inhibition-like effects -> we want to display dialog with info, why casting is impossible
		auto blockingBonus = owner.currentHero()->getFirstBonus(Selector::type()(BonusType::BLOCK_ALL_MAGIC));
		if (!blockingBonus)
			return;

		if (blockingBonus->source == BonusSource::ARTIFACT)
		{
			const auto artID = blockingBonus->sid.as<ArtifactID>();

			//%s wields the %s, an ancient artifact which creates a pocket dead to all magic.
			MetaString message = MetaString::createFromTextID("core.genrltxt.683");
			//If we have artifact, put name of our hero. Otherwise assume it's the enemy.
			//TODO check who *really* is source of bonus
			if(myHero->hasArt(artID, true))
				message.replaceTextID(myHero->getNameTextID());
			else
				message.replaceRawString(owner.enemyHero().name.toString(&GAME->translator()));
			message.replaceName(artID);

			GAME->interface()->showInfoDialog(message.toString(&GAME->translator()));
		}
		else if(blockingBonus->source == BonusSource::OBJECT_TYPE)
		{
			if(blockingBonus->sid.as<MapObjectID>() == Obj::GARRISON || blockingBonus->sid.as<MapObjectID>() == Obj::GARRISON2)
				GAME->interface()->showInfoDialog(LIBRARY->generaltexth->allTexts[684]);
		}
	}
	else
	{
		logGlobal->warn("Unexpected problem with readiness to cast spell");
	}
}

void BattleWindow::bWaitf()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	const CStack * stack = owner.stacksController->getActiveStack();
	// 修仙两步回合：走过一段之后不能等待（服务器同样不收）
	if (stack != nullptr && !stack->walkedThisTurn)
		owner.giveCommand(EActionType::WAIT);
}

void BattleWindow::bCancelf()
{
	// Esc 一层层退：防御确认 → 回到行动菜单；原地出手选目标 → 回到行动菜单（背景换回移动范围）；施法选目标 → 取消；
	// 都没有时，走过一段还能撤回的单位瞬移回出发格
	const auto & actions = owner.actionsController;
	if(actionMenu && actionMenu->cancelConfirm())
		return;
	if(actions->attackModeActive())
	{
		actions->leaveAttackMode();
		return;
	}
	if(!actions->heroSpellcastingModeActive() && !actions->creatureSpellcastingModeActive() && undoWalk())
		return;
	actions->endCastingSpell();
}

bool BattleWindow::undoWalk()
{
	if(owner.isInTacticsMode())
		return false;

	const CStack * stack = owner.stacksController->getActiveStack();
	if(!stack)
		return false;

	const BattleHex origin = stack->walkOrigin();
	if(!origin.isValid() || origin == stack->getPosition())
		return false;

	owner.giveCommand(EActionType::WALK, origin);
	return true;
}

void BattleWindow::bDefencef()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	if (owner.stacksController->getActiveStack() != nullptr)
		owner.giveCommand(EActionType::DEFEND);
}

void BattleWindow::bConsoleUpf()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	console->scrollUp();
	if(logScroll)
		logScroll->scrollBy(1);
}

void BattleWindow::bConsoleDownf()
{
	if (owner.actionsController->heroSpellcastingModeActive())
		return;

	console->scrollDown();
	if(logScroll)
		logScroll->scrollBy(-1);
}

void BattleWindow::bTacticNextStack()
{
	owner.tacticNextStack(nullptr);
}

void BattleWindow::bTacticPhaseEnd()
{
	owner.tacticPhaseEnd();
}

void BattleWindow::blockUI(bool on)
{
	bool canCastSpells = false;
	auto hero = owner.getBattle()->battleGetMyHero();

	if(hero)
	{
		ESpellCastProblem spellcastingProblem = owner.getBattle()->battleCanCastSpell(hero, spells::Mode::HERO);

		//if magic is blocked, we leave button active, so the message can be displayed after button click
		canCastSpells = spellcastingProblem == ESpellCastProblem::OK || spellcastingProblem == ESpellCastProblem::MAGIC_IS_BLOCKED;
	}

	const CStack * activeStack = owner.stacksController->getActiveStack();
	bool canWait = activeStack ? !activeStack->waitedThisTurn && !activeStack->walkedThisTurn : false;
	bool tacticsMode = owner.isInTacticsMode();

	setShortcutBlocked(EShortcut::GLOBAL_OPTIONS, on);
	setShortcutBlocked(EShortcut::BATTLE_OPEN_ACTIVE_UNIT, on);
	setShortcutBlocked(EShortcut::BATTLE_OPEN_HOVERED_UNIT, on);
	setShortcutBlocked(EShortcut::BATTLE_RETREAT, on || !owner.getBattle()->battleCanFlee());
	setShortcutBlocked(EShortcut::BATTLE_SURRENDER, on || owner.getBattle()->battleGetSurrenderCost() < 0);
	setShortcutBlocked(EShortcut::BATTLE_CAST_SPELL, on || tacticsMode || !canCastSpells);
	setShortcutBlocked(EShortcut::BATTLE_WAIT, on || tacticsMode || !canWait);
	setShortcutBlocked(EShortcut::BATTLE_DEFEND, on || tacticsMode);
	setShortcutBlocked(EShortcut::BATTLE_AUTOCOMBAT, (settings["battle"]["endWithAutocombat"].Bool() && onlyOnePlayerHuman) ? on || tacticsMode || owner.actionsController->heroSpellcastingModeActive() : owner.actionsController->heroSpellcastingModeActive());
	setShortcutBlocked(EShortcut::BATTLE_END_WITH_AUTOCOMBAT, on || !onlyOnePlayerHuman || owner.actionsController->heroSpellcastingModeActive());
	setShortcutBlocked(EShortcut::BATTLE_TACTICS_END, on || !tacticsMode);
	setShortcutBlocked(EShortcut::BATTLE_TACTICS_NEXT, on || !tacticsMode);
	setShortcutBlocked(EShortcut::BATTLE_CONSOLE_DOWN, on && !tacticsMode);
	setShortcutBlocked(EShortcut::BATTLE_CONSOLE_UP, on && !tacticsMode);

	quickSpellWindow->setInputEnabled(!on);
	unitActionWindow->setInputEnabled(!on);
}

void BattleWindow::bOpenActiveUnit()
{
	const auto * unit = owner.stacksController->getActiveStack();

	if (unit)
		ENGINE->windows().createAndPushWindow<CStackWindow>(unit, false);
}

void BattleWindow::bOpenHoveredUnit()
{
	const auto units = owner.stacksController->getHoveredStacksUnitIds();

	if (!units.empty())
	{
		const auto * unit = owner.getBattle()->battleGetStackByID(units[0]);
		if (unit)
			ENGINE->windows().createAndPushWindow<CStackWindow>(unit, false);
	}
}

std::optional<uint32_t> BattleWindow::getQueueHoveredUnitId()
{
	return queue->getHoveredUnitIdIfAny();
}

void BattleWindow::endWithAutocombat() 
{
	if(!owner.makingTurn())
		return;

	GAME->interface()->showYesNoDialog(
		LIBRARY->generaltexth->translate("vcmi.battleWindow.endWithAutocombat"),
		[this]()
		{
			owner.curInt->isAutoFightEndBattle = true;
			owner.curInt->prepareAutoFightingAI(owner.getBattleID(), owner.army1, owner.army2, int3(0,0,0), owner.attackingHeroInstance, owner.defendingHeroInstance, owner.getBattle()->battleGetMySide());

			owner.requestAutofightingAIToTakeAction();

			close();

			owner.curInt->battleInt.reset();
		},
		nullptr
	);
}

void BattleWindow::showAll(Canvas & to)
{
	if(deskMode)
	{
		// 先铺宽幅底图（战场那块战场自己画），再按建的顺序画战场、书案、卷轴、按钮、出手顺序。
		// GPU 合成时底图画在战场层上（屏幕层书案以上整片挖空），这里只铺软件渲染的
		if(!ENGINE->screenHandler().isGpuRenderingEnabled())
			backdrop->paint(to, pos);
		CIntObject::showAll(to);
		return;
	}

	if(owner.curInt->cb->getMapHeader()->battleOnly)
		to.fillTexture(ENGINE->renderHandler().loadImage(BattleTheme::image("backdrop", jadeTheme ? "cultivation/ui/jade/backdrop" : "DiBoxBck"), EImageBlitMode::OPAQUE));
	CIntObject::showAll(to);

	if (ENGINE->screenDimensions().x != 800 || ENGINE->screenDimensions().y !=600)
		to.drawBorder(Rect(pos.x-1, pos.y - (queue && queue->embedded ? 1 : 0), pos.w+2, pos.h+1 + (queue && queue->embedded ? 1 : 0)), BattleTheme::color("windowBorder", jadeTheme ? ColorRGBA(201, 205, 190, 0) : Colors::BRIGHT_YELLOW));
}

void BattleWindow::show(Canvas & to)
{
	if(deskMode)
	{
		// 整案模式每帧整窗重画：半透明的件（悬停发光的方键、卷轴动画）不会叠出残影
		showAll(to);
		GAME->interface()->cingconsole->show(to);
		return;
	}

	CIntObject::show(to);
	GAME->interface()->cingconsole->show(to);
}

void BattleWindow::onScreenResize()
{
	if(deskMode)
	{
		// 整案布局全按屏幕大小排：书案、卷轴、按钮、出手顺序、功法格都重建
		desk.reset();
		logScroll.reset();
		createDesk();
		createQueue();
		updateQueue();
		createTimerInfoWindows();
		ENGINE->windows().totalRedraw();
		return;
	}

	const bool horizontal = jadeTheme && ENGINE->screenDimensions().y >= 720;
	if(horizontal != horizontalQuickSpells)
	{
		pos.h += horizontal ? 60 : -60;
		horizontalQuickSpells = horizontal;
		pos = center();
	}
	if(settings["battle"]["showQueue"].Bool())
	{
		hideQueue();
		showQueue();
	}
	createQuickSpellWindow();
	if(settings["battle"]["enableQuickSpellPanel"].Bool())
	{
		hideStickyQuickSpellWindow();
		showStickyQuickSpellWindow();
	}
	if(settings["battle"]["stickyHeroInfoWindows"].Bool())
	{
		hideStickyHeroWindows();
		showStickyHeroWindows();
	}
}

void BattleWindow::close()
{
	if(!ENGINE->windows().isTopWindow(this))
		logGlobal->error("Only top interface must be closed");
	ENGINE->windows().popWindows(1);
}

bool BattleWindow::hasSpaceForQuickActions() const
{
	constexpr int widthWithQuickActions = 800 + 50*2;

	return ENGINE->screenDimensions().x >= widthWithQuickActions;
}

bool BattleWindow::placeInfoWindowsOutside() const
{
	constexpr int widthWithQuickActions = 800 + 50*2 + 75*2;
	constexpr int widthBaseWindow = 800 + 75*2;

	if (quickActionsPanelActive())
		return ENGINE->screenDimensions().x >= widthWithQuickActions || compactSidePanels();
	else
		return ENGINE->screenDimensions().x >= widthBaseWindow;
}

bool BattleWindow::compactSidePanels() const
{
	// 战场两侧各要约 105 像素：修士浮窗 78 宽、两列快捷功法 102 宽。再宽就照原版并排放（800 + 50×2 + 75×2）
	constexpr int widthCompact = 800 + 105 * 2;
	constexpr int widthSideBySide = 800 + 50 * 2 + 75 * 2;
	const int width = ENGINE->screenDimensions().x;
	return !horizontalQuickSpells && width >= widthCompact && width < widthSideBySide;
}

void BattleWindow::setPositionCompactSides()
{
	// 原版在这个宽度把修士浮窗放进战场里，盖住最外一列格子。改成都放在战场外：
	// 左列上面攻方修士浮窗、下面快捷功法；右列上面守方修士浮窗、下面单位动作；
	// 悬停兵种时的兵种浮窗临时盖在本方修士浮窗的位置上
	const int topAttacker = pos.y - 1 + (attackerTimerWidget ? attackerTimerWidget->pos.h + 9 : 0);
	const int topDefender = pos.y - 1 + (defenderTimerWidget ? defenderTimerWidget->pos.h + 9 : 0);
	const Point attackerPosition(pos.x - 77, topAttacker);
	const Point defenderPosition(pos.x + pos.w - 1, topDefender);

	for(const auto & window : {std::static_pointer_cast<CIntObject>(attackerHeroWindow), std::static_pointer_cast<CIntObject>(attackerStackWindow)})
		if(window)
			window->moveTo(attackerPosition);
	for(const auto & window : {std::static_pointer_cast<CIntObject>(defenderHeroWindow), std::static_pointer_cast<CIntObject>(defenderStackWindow)})
		if(window)
			window->moveTo(defenderPosition);

	if(attackerHeroWindow)
		attackerHeroWindow->setAboveBattlefield(false);
	if(defenderHeroWindow)
		defenderHeroWindow->setAboveBattlefield(false);
	if(attackerStackWindow)
		attackerStackWindow->setAboveBattlefield(false);
	if(defenderStackWindow)
		defenderStackWindow->setAboveBattlefield(false);

	// 修士浮窗没设自己的尺寸（pos 宽高为 0），按底图 CHRPOP 的 78×202 算
	constexpr int heroWindowHeight = 202;
	const int attackerBottom = attackerHeroWindow && !attackerHeroWindow->isDisabled() ? attackerPosition.y + heroWindowHeight : topAttacker;
	const int defenderBottom = defenderHeroWindow && !defenderHeroWindow->isDisabled() ? defenderPosition.y + heroWindowHeight : topDefender;
	quickSpellWindow->moveTo(Point(pos.x - quickSpellWindow->pos.w, attackerBottom + 6));
	unitActionWindow->moveTo(Point(pos.x + pos.w, defenderBottom + 6));
}

bool BattleWindow::quickActionsPanelActive() const
{
	return unitActionWindow->isActive();
}

std::string BattleWindow::formatBattleLog(const MetaString & line) const
{
	if(logScroll)
		return logScroll->formatLine(line);
	return line.toString(&GAME->translator());
}

void BattleWindow::showBattleLogWindow() const
{
	if(deskMode && deskConfig["logWindow"].isStruct())
	{
		ENGINE->windows().createAndPushWindow<BattleLogWindow>(console->getFullEntries(), deskConfig["logWindow"]);
		return;
	}
	ENGINE->windows().createAndPushWindow<BattleConsoleWindow>(boost::algorithm::join(console->getFullEntries(), "\n"));
}

