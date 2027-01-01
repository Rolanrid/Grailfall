#pragma once

#include "CoreMinimal.h"

/**
 * HexBrawl 全局规则与开关。
 * 开关清单与字段名对齐 Doc/规则细则.md §9.1 / §9.2（v0.1）。
 * 所有机制都可开关，供调试与自动对局。
 */
struct FHexRules
{
	// ---------------- 机制开关（28 个，顺序与字面同 规则细则 §9.1） ----------------
	bool bEnableAirdrop = true;               // 空投（总开关）
	bool bEnableAirdropMonsters = true;       // 空投精英怪
	bool bEnableAirdropCellMarking = true;    // 空投格子转化
	bool bEnableCellDestruction = true;       // 格子毁灭（含预告）
	bool bEnableGrail = true;                 // 圣杯（总开关）
	bool bEnableGrailPush = true;             // 圣杯推进
	bool bEnableEvents = true;                // 事件格
	bool bEnableResourceCells = true;         // 资源格
	bool bEnableTerrainHeight = true;         // 地形高低差
	bool bEnableFogOfWar = true;              // 战争迷雾
	bool bEnableMasterReveal = true;          // 御主暗棋/暴露系统
	bool bEnableMasterDetection = true;       // 御主侦查
	bool bEnableSeizure = true;               // 夺取
	bool bRequireActiveRevealForSeizure = true; // 夺取需已主动暴露
	bool bEnableSpiritForm = true;            // 从者灵体化
	bool bEnableSpiritHunt = true;            // 猎杀灵体
	bool bEnableCommandSpell = true;          // 令咒
	bool bEnableShop = true;                  // 商店
	bool bEnableServantQuests = true;         // 从者任务
	bool bEnableServants = true;              // 从者系统（总开关）
	bool bEnableRegionBuff = true;            // 区域加成
	bool bEnableRegionShare = true;           // 区域平分魔力
	bool bEnableInterest = true;              // 利息
	bool bEnableMasterRegen = true;           // 御主回合末自动回复
	bool bEnableAlliance = true;              // 结盟
	bool bAllowFixedTeams = false;            // 允许固定分队
	bool bEnableBotPlayers = true;            // 自动玩家
	bool bEnableHardRoundCap = true;          // 硬性回合上限

	// 额外的实现开关（不在细则 9.1 的 28 个里；仅用于测试集成时整段跳过）
	bool bEnableAutoBattle = true;
	bool bEnablePvE = true;
	bool bEnablePvP = true;

	// ---------------- 回合与阶段 ----------------
	int32 MaxRounds = 30;
	int32 GrailRevealRound = 7;
	int32 GrailApproachRound = 13;
	int32 GrailPressureRound = 17;
	int32 GrailZoneSize = 30;
	int32 PressureDamage = 2;
	float Phase1BaseSeconds = 45.f;
	float Phase1PerRound = 3.f;
	float Phase1CapSeconds = 120.f;
	float Phase2BaseSeconds = 30.f;
	float Phase2PerRound = 2.f;
	float Phase2CapSeconds = 75.f;
	float Phase3BaseSeconds = 20.f;
	float Phase3PerRound = 1.f;
	float Phase3CapSeconds = 40.f;

	// ---------------- 御主 ----------------
	float MasterBaseHP = 100.f;
	int32 MasterVision = 3;
	int32 MasterMovePerRound = 2;
	int32 MasterRegenPerRound = 2;
	int32 InitialCharm = 50;
	int32 InitialMagic = 10;
	int32 InitialCommandSpells = 3;
	int32 MasterMaxLevel = 9;
	int32 BenchSize = 8;
	int32 ShopSlots = 5;
	int32 RefreshCostBase = 2;
	int32 RefreshCostMin = 1;
	int32 MaxServantsPerMaster = 1;
	int32 SummonsPerMasterPerGame = 1;
	int32 SummonCostMagic = 3;
	int32 SummonRange = 2;
	int32 DeployRange = 3;
	int32 ServantP1Move = 3;
	int32 RegularP1Move = 2;
	int32 SpiritFormRounds = 2;
	int32 SpiritRecoverHPPercent = 50;
	int32 UnownedRounds = 3;
	int32 UnownedLoyaltyScalePercent = 60;
	int32 SeizureCostMagic = 2;
	int32 SeizureCostCommandSpells = 1;
	int32 SeizureNewLoyalty = 60;
	int32 SeizureFailLoyaltyBonus = 5;
	int32 ActiveExposeCostMagic = 2;
	int32 SpiritHuntCostMagic = 2;
	int32 SpiritHuntPerPlayerPerRound = 1;
	int32 SpiritHuntExp = 2;
	int32 QuestLoyaltyTo = 100;
	int32 QuestCharmBonus = 5;
	int32 QuestExpBonus = 5;
	int32 ResourceCellMagic = 3;
	int32 HighResourceCellMagic = 8;
	int32 HarborResourceExtra = 2;
	float SellItemRefundPercent = 50.f;
	float SellUnitRefundPercent = 100.f;
	int32 DetectionRadius = 1;
	int32 DestroyedQuotaPercent = 90;        // 每区可毁 90%（R14 末剩 10%）
	int32 DestructionStartRound = 4;
	int32 DestructionEndRound = 14;          // R14 末达到每区剩 10%；R15 起无毁灭
	bool bDestructionOuterToGrail = true;    // 从区域外边界向圣杯区推进
	bool bDestructionRequireGrailConnectivity = true; // 所有未毁格连通到圣杯区
	bool bDestructionKeepConnectedSkeleton = true;    // 每区保留 10% 连通骨架
	int32 MaxAllianceSize = 6;
	float DetectCharmMax = 100.f;
	float DetectLoyaltyMax = 100.f;

	// ---------------- 经济 ----------------
	int32 BaseIncome = 5;
	int32 InterestPercent = 10;
	int32 InterestCap = 5;
	int32 RegionShareMinimum = 1;
	int32 AirdropFirstRound = 2;            // 规则：R2 起约每 2 回合一次
	int32 AirdropInterval = 2;

	// ---------------- 等级 ----------------
	/** 本级升到下一级所需经验（index=当前等级，1..8）；L9 封顶。来自 规则细则 §3.4 */
	int32 ExpToNextLevel[10] = { 0, 6, 8, 10, 12, 14, 16, 18, 20, 0 };
	/** 累计经验阈值（index=等级 1..9，与 规则细则 §3.4 表一致）。 */
	int32 ExpCumulativeByLevel[10] = { 0, 0, 6, 14, 24, 36, 50, 66, 84, 104 };
	/** 魔法储量 = 场上常规弈子上限（按等级 1..9）。 */
	int32 DeployCapByLevel[10] = { 0, 3, 4, 4, 5, 5, 6, 7, 8, 9 };

	// ---------------- 其它 ----------------
	float HexRadius = 100.f;                // 厘米：格心到顶点
	int32 SpawnCandidateMinSeparation = 6;  // 7 个出生候选两两最少间隔（六角距离，硬下限；目标 ≥8）
	bool bSpawnCandidateAtSkeletonTip = true; // 出生候选放在该区 10% 骨架触角远端
};
