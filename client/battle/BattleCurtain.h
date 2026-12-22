/*
 * BattleCurtain.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

class BattleInfo;
class IImage;
enum class BattleSide : int8_t;

/// 进战斗的过场（2026-12-22）：墨从交战的地方晕开、盖满画面，盖着的时候建战斗界面，再从中间化开露出战场。
/// 读图、建界面、头几帧上传贴图的停顿都藏在盖满的那一段里。
///
/// 盖满时题字：书法大字按局面换（斗法、降妖、破阵、迎敌、守山），旁边竖排一行双方名号，下面压一方流派朱印。
/// 字词、排版在模组的 config/widgets/battleCurtain.json，没有这个文件就只有墨。
///
/// 由网络线程推着走：start → （放开界面锁）waitCovered → 建界面 → open；进度在主线程每帧 update 里按时间走。
/// 每帧最多走 1/30 秒：中间停了多久，墨也只接着刚才的样子往下化，不会跳
class BattleCurtain
{
public:
	/// 开始晕墨，从地图上交战那一格起；那一格不在画面里就从正中起。拿着界面锁调用
	/// perspective 是玩家站的那一边：同一场仗，攻的人看见“破阵”，守的人看见“守山”
	static void start(const BattleInfo & battle, BattleSide perspective);

	/// 把这一场的大字先读进内存，免得主线程写字那一帧去解码；不题字就是空。不用拿界面锁
	static std::shared_ptr<IImage> loadTitle();
	/// 等到盖满。必须在网络线程里、放开界面锁以后调用
	static void waitCovered();
	/// 战斗界面建好了，可以化开（真正开始要等头几帧画顺）。没有墨幕时什么都不做
	static void open();
	/// 等到战场基本露出来。敌方先手、塔先射时用，免得头一下打在墨里。必须在网络线程里、拿着界面锁时调用
	static void waitOpened();

	/// 正在过场：画面每帧都要画
	static bool active();
	/// 主线程每帧调用
	static void update();
};
