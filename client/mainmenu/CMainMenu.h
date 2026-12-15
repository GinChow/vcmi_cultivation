/*
 * CMainMenu.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../windows/CWindowObject.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/LoadProgress.h"
#include "../../lib/network/NetworkInterface.h"

class CampaignState;

class CTextInput;
class CGStatusBar;
class CTextBox;
class CTabbedInt;
class CAnimImage;
class CButton;
class CFilledTexture;
class CLabel;
class InkConnectStatus;
class InkSeat;
class VideoWidget;

// TODO: Find new location for these enums
enum class ESelectionScreen : ui8 {
	unknown = 0, newGame, loadGame, saveGame, scenarioInfo, campaignList
};

enum class ELoadMode : ui8
{
	NONE = 0, SINGLE, MULTI, CAMPAIGN, TUTORIAL
};

/// 主菜单右下的最近存档卡（配置 "lastSave"，2026-12-14 水墨武侠主菜单）：舆图缩略、舆图名、修士与宗门、存档时间，
/// 以及“继续征程”按钮（读最新的存档直接开局）。没有存档时文字换成 texts.noSave、按钮变灰。
class CLastSaveCard : public CIntObject
{
	const JsonNode & config;
	std::shared_ptr<CPicture> background;
	std::shared_ptr<CPicture> preview;
	std::shared_ptr<CLabel> title;
	std::shared_ptr<CLabel> line1;
	std::shared_ptr<CLabel> line2;
	std::shared_ptr<CButton> button;
	std::string shownSave;
	std::time_t shownTime = 0;
	bool initialized = false;

public:
	CLastSaveCard(const JsonNode & config, const Point & position);
	/// 重新找最新的存档并刷新卡面（回到主菜单时调用；存档没变就什么也不做）
	void refresh();
	/// 最新的存档（按文件修改时间，含自动存档）的资源名；没有存档时返回空
	static std::string findLatestSave(std::time_t * time = nullptr);
};

/// The main menu screens listed in the EState enum
class CMenuScreen : public CWindowObject
{
	const JsonNode & config;

	std::shared_ptr<CTabbedInt> tabs;

	std::shared_ptr<VideoWidget> videoPlayer;
	std::vector<std::shared_ptr<CPicture>> images;
	/// 配置 "covered"：被大厅、征途等窗口盖住时只画背景再叠这张压暗图，不画菜单项和装饰图（为空时保持原版）
	std::shared_ptr<CPicture> coveredOverlay;
	/// 配置 "lastSave"：右下的最近存档卡与“继续征程”（为空时不建）
	std::shared_ptr<CLastSaveCard> lastSaveCard;

	std::shared_ptr<CIntObject> createTab(size_t index);
	void buildMenu();

public:
	std::vector<std::string> menuNameToEntry;

	CMenuScreen(const JsonNode & configNode);

	void activate() override;
	void onScreenResize() override;
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
	void keyPressed(EShortcut key) override;

	void switchToTab(size_t index);
	void switchToTab(std::string name);
	size_t getActiveTab() const;
};

class CMenuEntry : public CIntObject
{
	std::vector<std::shared_ptr<CPicture>> images;
	std::vector<std::shared_ptr<CButton>> buttons;

	std::shared_ptr<CButton> createButton(CMenuScreen * parent, const JsonNode & button);

public:
	CMenuEntry(CMenuScreen * parent, const JsonNode & config);
};

/// Multiplayer mode
class CMultiMode : public WindowBase
{
public:
	ESelectionScreen screenType;
	std::shared_ptr<CPicture> background;
	std::shared_ptr<CPicture> picture;
	std::shared_ptr<CTextBox> textTitle;
	std::shared_ptr<CTextBox> textTitleIp;
	std::shared_ptr<CTextInput> playerName;
	std::shared_ptr<CButton> buttonHotseat;
	std::shared_ptr<CButton> buttonLobby;
	std::shared_ptr<CButton> buttonHost;
	std::shared_ptr<CButton> buttonJoin;
	std::shared_ptr<CButton> buttonCancel;
	std::shared_ptr<CGStatusBar> statusBar;

	CMultiMode(ESelectionScreen ScreenType);

	void onScreenResize() override;
	void show(Canvas & to) override;
	void showAll(Canvas & to) override;
	void openLobby();
	void hostTCP(EShortcut shortcut);
	void joinTCP(EShortcut shortcut);

	/// Get all configured player names. The first name would always be present and initialized to its default value.
	static std::vector<std::string> getPlayersNames();

	void onNameChange(std::string newText);

private:
	/// 水墨整页（概念图 47a，布局 "multiplayerInk"."mode"）：题字、道号底、本机地址卡等贴图
	std::vector<std::shared_ptr<CPicture>> inkImages;
	std::shared_ptr<CLabel> inkAddress;
	/// 被后面的弹窗盖住时的压暗图，不作为子控件（平时不画）
	std::shared_ptr<CPicture> inkCovered;

	void buildOriginal();
	void buildInk(const JsonNode & layout);
	/// 去填名字。水墨整页留在下面，取消时回到这一页；原版小窗先关掉
	void openPlayers(EShortcut shortcut, bool host);
};

/// Multiplayer join
class JoinScreen : public WindowBase, public IServerDiscoveryObserver, public boost::noncopyable
{
public:
	ESelectionScreen screenType;
	std::vector<std::string> playerNames;
	std::shared_ptr<CPicture> background;
	std::shared_ptr<CTextBox> textTitle;
	std::shared_ptr<CTextInput> playerName;
	std::shared_ptr<CButton> buttonSearch;
	std::shared_ptr<CButton> buttonCancel;
	std::shared_ptr<CGStatusBar> statusBar;
	std::vector<std::shared_ptr<CLabel>> labelsJoin;
	std::vector<std::shared_ptr<CButton>> buttonsJoin;
	std::shared_ptr<IServerDiscovery> serverDiscovery;
	/// 水墨弹窗（布局 "multiplayerInk"."servers"）下面的状态栏；为空表示用的是原版蓝底
	std::shared_ptr<InkConnectStatus> inkStatus;

	JoinScreen(ESelectionScreen ScreenType, const std::vector<std::string> & playerNames);
	~JoinScreen();

	void onServerDiscovered(const DiscoveredServer & server) override;

private:
	void buildOriginal();
	void buildInk(const JsonNode & layout);
	void addOriginalServer(const DiscoveredServer & server);
	void addInkServer(const JsonNode & layout, const DiscoveredServer & server);
	/// 关掉本窗去连；address 为空时先让玩家自己填地址
	void joinServer(const std::string & address = "", ui16 port = 0);
};

/// Hot seat player window
class CMultiPlayers : public WindowBase
{
	bool host;
	bool hotseat;
	ELoadMode loadMode;
	ESelectionScreen screenType;
	std::shared_ptr<CPicture> background;
	std::shared_ptr<CTextBox> textTitle;
	std::shared_ptr<CTextBox> textSubtitle;
	std::array<std::shared_ptr<CTextInput>, 8> inputNames;
	std::shared_ptr<CButton> buttonOk;
	std::shared_ptr<CButton> buttonCancel;
	std::shared_ptr<CGStatusBar> statusBar;
	/// 水墨弹窗（概念图 47b，布局 "multiplayerInk"."players"）的座次与左下提示；为空表示用的是原版蓝底
	std::vector<std::shared_ptr<InkSeat>> inkSeats;
	std::shared_ptr<CLabel> inkHint;

	void buildOriginal(EShortcut shortcut);
	void buildInk(const JsonNode & layout);
	void refreshInk();
	size_t countEnteredNames() const;
	void onChange(std::string newText);
	void enterSelectionScreen();

public:
	CMultiPlayers(const std::vector<std::string> & playerNames, ESelectionScreen ScreenType, bool Host, ELoadMode LoadMode, EShortcut shortcut);
};

/// Manages the configuration of pregame GUI elements like campaign screen, main menu, loading screen,...
class CMainMenuConfig
{
public:
	static const CMainMenuConfig & get();
	const JsonNode & getConfig() const;
	const JsonNode & getCampaigns() const;

private:
	CMainMenuConfig();

	const JsonNode campaignSets;
	const JsonNode config;
};

/// Handles background screen, loads graphics for victory/loss condition and random town or hero selection
class CMainMenu final : public CIntObject, public std::enable_shared_from_this<CMainMenu>
{
	std::shared_ptr<CFilledTexture> backgroundAroundMenu;

	std::vector<VideoPath> videoPlayList;

public:
	CMainMenu();

	std::shared_ptr<CMenuScreen> menu;

	~CMainMenu();
	void activate() override;
	void onScreenResize() override;
	void makeActiveInterface();
	static void openLobby(ESelectionScreen screenType, bool host, const std::vector<std::string> & names, ELoadMode loadMode, bool battleMode, bool hotseatMode = false, std::string server = {}, ui16 port = 0);
	static void openCampaignLobby(const std::string & campaignFileName, std::string campaignSet = "");
	static void openCampaignLobby(std::shared_ptr<CampaignState> campaign);
	static void startTutorial();
	static void openHighScoreScreen();
	/// 读最新的存档（含自动存档）直接开局，不经过载入列表（主菜单“继续征程”，2026-12-14）
	static void continueLatestSave();
	/// 在主菜单里打开设置窗口 / 快捷键窗口（不在对局里：存读档、重开、回主菜单键变灰）
	static void openSettings();
	static void openKeyBindings();
	void openCampaignScreen(std::string name);

	static std::shared_ptr<CPicture> createPicture(const JsonNode & config);

	void playIntroVideos();
	void playMusic();
};

/// Simple window to enter the server's address.
/// 开新局、读档、征途时在本机起服务器的等待框也是它。mainmenu.json 有 "serverConnect" 时用水墨深框（概念图 47c）：
/// "starting" 只有转圈、状态和“取消”，"join" 有东道主地址、端口两个输入框；没有这节时保持原版蓝底小窗
class CSimpleJoinScreen : public CWindowObject
{
	/// 在本机起服务器并自动连上（不用玩家填地址）
	const bool startsLocalServer;
	/// 正在连别人的局：这时改输入框不放开“连接”键
	bool connecting = false;

	std::shared_ptr<CTextBox> textTitle;
	std::shared_ptr<CButton> buttonOk;
	std::shared_ptr<CButton> buttonCancel;
	std::shared_ptr<CGStatusBar> statusBar;
	std::shared_ptr<CTextInput> inputAddress;
	std::shared_ptr<CTextInput> inputPort;
	std::shared_ptr<InkConnectStatus> inkStatus;

	void buildOriginal(bool host);
	void buildInk(const JsonNode & layout, bool host);
	void setInkStatus(const std::string & titleKey, const std::string & noteKey, bool spinning, bool failed = false);

	void connectToServer();
	void leaveScreen();
	void onChange(const std::string & newText);
	void startConnection(const std::string & addr = {}, ui16 port = 0);

public:
	CSimpleJoinScreen(bool host = true, const std::string & server = {}, ui16 port = 0);

	/// 没连上别人的局：放开“连接”键让玩家改地址重试。水墨版在状态栏里写明没连上，返回 true，不用再弹提示框
	bool showConnectionFailed();
};

/// 开局、读档时的载入画面。mainmenu.json 的 "loading" 配置：
/// - 原版写法：800×600 背景 + "loadbar" 一格格亮起的进度块；
/// - "scalable": true 时整屏载入画面：背景等比铺满屏幕（多出的边裁掉），"images" 坐标负数从右/下边算；
///   "progress" 是墨笔进度条（淡墨槽上按进度露出一笔浓墨，笔尖光跟着前沿走），
///   "status" 是进度条上方一行状态字（可带百分比），"hint" 是下方一行随机提示。各项缺省时不画。
class CLoadingScreen : virtual public CWindowObject, virtual public Load::Progress
{
	std::shared_ptr<CPicture> backimg;
	std::vector<std::shared_ptr<CPicture>> images;
	std::shared_ptr<CPicture> loadFrame;
	std::vector<std::shared_ptr<CAnimImage>> progressBlocks;

	/// 墨笔进度条：槽、墨笔两张图各自水平居中、竖直以 progressCenterY 为中线
	std::shared_ptr<CPicture> progressTrack;
	std::shared_ptr<CPicture> progressFill;
	std::shared_ptr<CPicture> progressTip;
	int progressCenterY = 0;
	/// 进度 0 与进度满时，墨笔图从左边露到哪个 x（逻辑像素，图内坐标）
	int progressStart = 0;
	int progressEnd = 0;
	/// 笔尖光图里对准墨笔前沿的那一列；笔尖光图左边伸到墨笔图 trailStart 之前的部分裁掉
	int progressTipAnchor = 0;
	int progressTrailStart = 0;
	/// 显示进度追上实际进度的时间常数（毫秒）；服务器的进度一跳一跳地来，平滑后墨笔是连续推进的
	float progressSmoothing = 0.f;
	float shownProgress = 0.f;
	int shownFillWidth = -1;
	int shownPercent = -1;
	/// 服务器建完对局（finish）时墨笔停在哪，剩下一段按固定时长匀速走完
	float finishStartProgress = -1.f;
	/// 满格的进度已经画到屏幕上（主线程写，网络线程在 waitUntilShownComplete 里读）
	std::atomic<bool> completeShown = false;

	std::shared_ptr<CLabel> statusLabel;
	std::string statusText;
	std::string statusSeparator;
	bool statusPercent = false;
	std::shared_ptr<CLabel> hintLabel;
	/// 配置 "percent"：百分比单独一个标签（大号数字），状态字只写 "status".text；"suffix" 接在数字后面
	std::shared_ptr<CLabel> percentLabel;
	std::string percentSuffix;
	/// 配置 "mapName"：舆图名竖排，一字一个标签（水墨武侠载入画面，2026-12-14）
	std::vector<std::shared_ptr<CLabel>> mapNameLabels;
	/// 配置 "progress"."fillInset"：亮条相对槽左边的缩进（"left" 左对齐时用）
	int progressFillInset = 0;

	ImagePath getBackground();
	void buildScalableBackground(const ImagePath & background);
	void buildInkProgress(const JsonNode & config);
	void buildTexts(const JsonNode & config);
	void buildMapName(const JsonNode & config);
	/// 按 shownProgress 摆墨笔露出的长度、笔尖光与百分比；有变化时返回 true
	bool updateInkProgress();

public:	
	CLoadingScreen();
	CLoadingScreen(ImagePath background);
	~CLoadingScreen();

	void tick(uint32_t msPassed) override;
	void showAll(Canvas & to) override;

	/// 网络线程收到开局包、开始搭大地图之前调用（调用前要放开界面锁）：等主线程把满格的进度画出来，最多等 timeout。
	/// 搭大地图时网络线程一直占着界面锁，画面停在最后画出的那一帧，要让它停在满格，而不是服务器最后一次报的半截进度
	/// 返回满格是否已经画出来（等超时返回 false）
	bool waitUntilShownComplete(std::chrono::milliseconds timeout) const;
};
