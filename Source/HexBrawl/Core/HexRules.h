#pragma once

#include "CoreMinimal.h"

/**
 * HexBrawl 全局规则与开关（第一版草案，数值待与 Doc/规则细则.md 对齐后微调）。
 * 所有机制都可开关，供调试与自动对局。
 */
struct FHexRules
{
	// ---------------- 机制开关 ----------------
	bool bEnableFogOfWar = true;          // 视野
	bool bEnableTerrainHeight = true;     // 高低差影响视野/射程
	bool bEnableRegionBuff = true;        // 区域加成
	bool bEnableShop = true;              // 商店
	bool bEnableEvents = true;            // 事件格与事件三选一
	bool bEnableResourceCells = true;     // 资源格
	bool bEnableCellDestruction = true;   // 格子毁灭与预告
	bool bEnableAirdrop = true;           // 空投 + 每回合格型转化
	bool bEnableGrail = true;             // 圣杯推进/胜利
	bool bEnableSeizure = true;           // 夺取
	bool bEnableMasterReveal = true;      // 御主暴露（二阶段技能）
	bool bEnableServantQuests = true;     // 从者专属任务
	bool bEnableSpiritForm = true;        // 灵体化
	bool bEnableCommandSpell = true;      // 令咒
	bool bEnableAlliance = true;          // 结盟
	bool bEnableServantSummon = true;     // 从者召唤
	bool bEnableAutoBattle = true;        // 三阶段自动战斗
	bool bEnablePvE = true;               // 对野怪/空投精英战斗
	bool bEnablePvP = true;               // 玩家间战斗
	bool bEnableBots = true;              // 自动玩家

	// ---------------- 回合与阶段 ----------------
	int32 MaxRounds = 30;
	float Phase1BaseSeconds = 45.f;
	float Phase1PerRound = 3.f;
	float Phase1Cap = 120.f;
	float Phase2BaseSeconds = 30.f;
	float Phase2PerRound = 2.f;
	float Phase2Cap = 75.f;
	float Phase3BaseSeconds = 20.f;
	float Phase3PerRound = 1.f;
	float Phase3Cap = 40.f;

	// ---------------- 玩家 / 御主 ----------------
	int32 StartLevel = 1;
	int32 MaxLevel = 9;
	int32 StartMagic = 10;
	int32 StartCharm = 50;
	int32 StartCommandSpells = 3;
	float MasterMaxHP = 100.f;
	float MasterMoveRangeCells = 2.f;    // 御主每回合可移动格数（草案）
	float MasterVisionCells = 3.f;       // 御主视野（格，草案）
	int32 BenchSlots = 8;
	int32 ShopSlots = 5;
	int32 RefreshCost = 2;
	/** 第 i 级升到 i+1 需要的经验（i=1..8）；等级上限时不用。 */
	int32 ExpToNextLevel[10] = { 0, 2, 4, 6, 8, 10, 12, 14, 16, 20 };
	/** 魔法储量 = 场上部署上限，按等级（1..9）。 */
	int32 DeployCapByLevel[10] = { 0, 2, 3, 4, 5, 6, 7, 8, 9, 10 };

	// ---------------- 魔力经济 ----------------
	float MagicBaseIncome = 5.f;
	float MagicInterestRate = 0.10f;     // 御主本回合未移动时，按当前魔力比例回（利息）
	float MagicInterestCap = 5.f;
	float RegionMagicPoolPerRound = 6.f; // 每区域每回合向区内御主平分的魔力总量（草案）

	// ---------------- 魅力 / 忠诚 / 夺取 ----------------
	int32 StartLoyalty = 75;             // 从者初始忠诚（平均 70–80）
	int32 QuestCompleteLoyalty = 100;
	float MasterlessLoyaltyFactor = 0.6f;
	int32 MasterlessRounds = 3;
	int32 SpiritFormRounds = 2;
	int32 MaxCharm = 100;
	int32 MinCharm = 0;

	// ---------------- 格子 / 地图 ----------------
	float HexRadius = 100.f;             // 厘米：格心到顶点
	int32 AirdropFirstRound = 6;
	int32 AirdropInterval = 4;
};
