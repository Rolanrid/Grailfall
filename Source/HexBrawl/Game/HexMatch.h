#pragma once

#include "CoreMinimal.h"
#include "Math/RandomStream.h"
#include "Core/HexRules.h"
#include "Core/HexContent.h"
#include "Map/HexMapGen.h"
#include "Combat/HexCombatBattle.h"
#include "Combat/HexServantRules.h"

/**
 * 对局引擎（6 人同步三阶段回合机）——纯逻辑、纯 C++、无 UObject/蓝图。
 *
 * 归属：刃（Game/HexMatch.h/.cpp、Doc/对局引擎.md）
 * 依赖只读：Core/HexRules.h、Core/HexContent.h、Map/HexMapGen.h、Combat/HexCombatBattle.h、Combat/HexServantRules.h
 *
 * 用法（详见 Doc/对局引擎.md）：
 *   FHexMatch Match;
 *   FHexMatchStartParams P; P.Seed = 12345; P.Rules = FHexRules(); P.PlayerCount = 6;
 *   Match.StartMatch(P);          // 建图、6 席位、Lobby（Round=0）
 *   Match.BeginRound(1);          // 回合开始步骤 + 免费商店 + 进入 P1
 *   while (!Match.IsGameOver())
 *   {
 *       if (Match.Phase == EHexMatchPhase::P1) { ... 玩家意图 ... }
 *       if (Match.Phase == EHexMatchPhase::P2) { ... }
 *       Match.AutoPlayStep(1000.f); // bot 自动行动并推进阶段；玩家局用 Match.Tick(dt)/AdvancePhase()
 *   }
 *
 * 不编译由 lead 集成；本文件不使用 UCLASS/USTRUCT，因此不需要 .generated.h。
 */

enum class EHexMatchPhase : uint8
{
	Lobby,
	P1,
	P2,
	P3,
	Resolution,
	GameOver
};

enum class EHexMatchBenchKind : uint8
{
	Unit,     // 备战栏里的常规弈子（Uid 指向 FHexMatchPlayer::Units）
	Augment,  // 强化
	Armament, // 武装
	Spell     // 特殊魔法
};

enum class EHexMatchEntityKind : uint8
{
	None,
	Master,
	Regular,
	Servant,
	Elite
};

/** 二阶段进攻优先级（规则 6.2）；已通过 FHexCombatSideCommand::TargetPriority 传给战斗引擎。 */
enum class EHexMatchAttackPriority : uint8
{
	Nearest,
	ServantFirst,
	MasterFirst,
	RegularFirst,
	EliteFirst
};

enum class EHexVictoryType : uint8
{
	None,
	OnlyMasterLeft,
	GrailArrival,
	HardRoundCap,
	Draw,
	Timeout,
	Abort,
	Error
};

inline const TCHAR* HexMatchPhaseName(EHexMatchPhase InPhase)
{
	switch (InPhase)
	{
	case EHexMatchPhase::Lobby: return TEXT("Lobby");
	case EHexMatchPhase::P1: return TEXT("P1");
	case EHexMatchPhase::P2: return TEXT("P2");
	case EHexMatchPhase::P3: return TEXT("P3");
	case EHexMatchPhase::Resolution: return TEXT("Resolution");
	default: return TEXT("GameOver");
	}
}

inline const TCHAR* HexVictoryTypeName(EHexVictoryType InType)
{
	switch (InType)
	{
	case EHexVictoryType::OnlyMasterLeft: return TEXT("only_master_left");
	case EHexVictoryType::GrailArrival: return TEXT("grail_arrival");
	case EHexVictoryType::HardRoundCap: return TEXT("hard_round_cap");
	case EHexVictoryType::Draw: return TEXT("draw");
	case EHexVictoryType::Timeout: return TEXT("timeout");
	case EHexVictoryType::Abort: return TEXT("abort");
	case EHexVictoryType::Error: return TEXT("error");
	default: return TEXT("none");
	}
}

/** 常规弈子实例（资源池、备战栏、场上共用）。 */
struct FHexMatchUnit
{
	int32 Uid = INDEX_NONE;
	FName DefId;
	int32 OwnerSeat = 0;
	FHexCoord Coord;
	bool bDeployed = false;
	float HP = 0.f;
	float MaxHP = 0.f;
	float ATK = 0.f;
	int32 VisionCells = 0;
	int32 RangeCells = 1;
	float MoveSpeed = 0.f;
	float AttackInterval = 1.f;
	int32 P1MoveBase = 2;
	/** 本回合剩余 P1 移动格数。新部署当回合为 0。 */
	int32 P1MoveRemaining = 0;
	bool bNewThisRound = true;
	FName ArmamentId;
	int32 Tier = 1;
	int32 PricePaid = 2;
	float Shield = 0.f;
	/** P3 本回合攻击力倍率（如被星辰坠落命中后为 0.8）；回合结束由 BeginRound 重置。 */
	float P3AttackMultiplier = 1.f;
	/** 受到伤害的减免比例（0..0.8）；来自武装/任务等。 */
	float DamageReduction = 0.f;
	/** 对从者伤害加成（0..1）；P3 快照使用。 */
	float DamageVsServantBonus = 0.f;
	/** 每次击败敌人给御主的魔力（武装“魔力导管”等）。 */
	float OnKillGainMagic = 0.f;
	/** SurviveLethalOncePerGame 每局仅一次；由 P3 结果写回。 */
	bool bSurviveLethalUsed = false;
};

/** 备战栏一格：常规弈子 / 强化 / 武装 / 特殊魔法。上限 8（Rules.BenchSize）。 */
struct FHexMatchBenchItem
{
	EHexMatchBenchKind Kind = EHexMatchBenchKind::Unit;
	/** Kind==Unit 时指向 FHexMatchPlayer::Units 的 Uid；其余为 INDEX_NONE。 */
	int32 Uid = INDEX_NONE;
	FName Id;
	int32 Tier = 1;
	int32 PricePaid = 0;
};

/** 从者实例；玩家最多持有一名，无主从者放在 FHexMatch::UnownedServants。 */
struct FHexMatchServant
{
	int32 Uid = INDEX_NONE;
	FName DefId;
	FHexCoord Coord;

	/** 复用 Combat 模块的从者状态：HP/MaxHP、忠诚、灵体化、永久死亡、无主回合等。 */
	FHexServantState State;

	FName QuestDefId;
	int32 QuestIndex = 0;
	int32 QuestProgress = 0;
	int32 SkillCooldown[3] = { 0, 0, 0 };
	FName ArmamentId;

	int32 P1MoveRemaining = 0;
	bool bNewThisRound = true;
	/** 自动恢复灵体的回合（当前回合 R 入灵体 → R+3 开始恢复）。 */
	int32 SpiritRecoverRound = INDEX_NONE;
	/** 变无主的回合（R+3 回合结束时仍未被夺取则消散）。 */
	int32 UnownedSinceRound = INDEX_NONE;
	/** 无主时“上一任御主”；>0 且该玩家存活时，B 魅力取其当前魅力（4.6 第②种）。 */
	int32 PreviousOwnerSeat = 0;
	/** 到本回合结束的护盾（P3 也可吸收伤害）。 */
	float Shield = 0.f;
	float P3AttackMultiplier = 1.f;
	float DamageReduction = 0.f;
	float DamageVsServantBonus = 0.f;
	float OnKillGainMagic = 0.f;
	/** 任务奖励“守护”：御主在 MasterAuraRange 内时御主受伤额外减免。 */
	float MasterAuraReduction = 0.f;
	int32 MasterAuraRange = 0;
	/** 令咒·强制（本回合）：三阶段攻击 +30%、攻击间隔 −20%、受伤 −20%、优先目标。 */
	bool bForcedThisRound = false;
	int32 ForceTargetUid = INDEX_NONE;
	/** 任务奖励 ModifySkill 对 3 个技能的覆盖（0/INDEX_NONE 表示用内容表）。 */
	int32 SkillRangeAdd[3] = { 0, 0, 0 };
	int32 SkillCooldownAdd[3] = { 0, 0, 0 };
	float SkillDamageCoefOverride[3] = { 0.f, 0.f, 0.f };
	float SkillSplashCoefOverride[3] = { 0.f, 0.f, 0.f };
	int32 SkillSplashCountAdd[3] = { 0, 0, 0 };
	float SkillVsServantBonus[3] = { 0.f, 0.f, 0.f };
	int32 SkillShieldAmountOverride[3] = { 0, 0, 0 };
	int32 SkillShieldRangeOverride[3] = { 0, 0, 0 };
	bool bQuestCompleted = false;

	/** 从内容表取得的战斗/属性值；任务/武装的属性修改会回写到这里。 */
	float ATK = 0.f;
	float AttackInterval = 1.f;
	int32 VisionCells = 0;
	int32 RangeCells = 1;
	float MoveSpeed = 0.f;
	int32 P1MoveBase = 3;
};

/** 商店一格（广告）。 */
struct FHexMatchShopSlot
{
	EHexShopCategory Category = EHexShopCategory::Unit;
	FName Id;
	int32 Tier = 1;
	int32 Price = 0;
	bool bPurchased = false;
};

struct FHexMatchPendingEvent
{
	FName EventId;
	FHexCoord Coord;
	float TimeRemaining = 0.f;
};

struct FHexMatchPlayer
{
	int32 Seat = 0;
	FString Name;
	FLinearColor Color = FLinearColor::White;
	bool bBot = true;
	bool bEliminated = false;
	int32 EliminatedRound = INDEX_NONE;

	// ---------------- 御主 ----------------
	int32 MasterUid = INDEX_NONE;
	FName MasterId;
	FHexCoord MasterCoord;
	float MasterHP = 100.f;
	float MasterMaxHP = 100.f;
	int32 Charm = 50;
	int32 Level = 1;
	int32 Exp = 0;
	int32 Mana = 10;
	int32 CommandSpells = 3;
	int32 CommandSpellsUsed = 0;
	/** 主动暴露（整局保持）与「已使用过」标记。 */
	bool bActivelyExposed = false;
	bool bActiveExposeUsed = false;
	/** 知悉表：KnownMaster[Seat] != 0 表示该玩家知悉该席位御主存在。索引 1..PlayerCount。 */
	TArray<uint8> KnownMaster;

	int32 MasterMoveRemaining = 0;
	int32 MasterMoveBudget = 0;
	bool bMasterMovedThisRound = false;
	/** 本回合结束前的护盾（法术/Caster 被动等）；BeginRound 清空。 */
	float MasterShield = 0.f;
	/** P3 快照里由任务光环等临时叠加的御主减伤。 */
	float MasterDamageReduction = 0.f;
	/** 本回合由 RevealArea 揭示的格子（清空于 BeginRound）；视野并集/同盟共享。 */
	TSet<FHexCoord> RevealedCells;

	// ---------------- 从者 ----------------
	bool bHasServant = false;
	FHexMatchServant Servant;
	bool bHasRelic = true;
	bool bSummonUsed = false;
	/** 夹具注入的固定从者 ID；召唤时优先/强制使用。 */
	FName FixedServantId;
	/** 本局记录用的主从者实例（第一次召唤/注入的 ID），结果 JSON 的 servant 字段使用它。 */
	FName AssignedServantId;

	// ---------------- 常规弈子 / 备战栏 / 商店 / 强化 ----------------
	TArray<FHexMatchUnit> Units;
	TArray<FHexMatchBenchItem> Bench;
	TArray<FHexMatchShopSlot> Shop;
	TArray<FName> Augments;

	// ---------------- 二阶段与本回合临时状态 ----------------
	bool bReady = false;
	/** 当前联盟编号；0 = 无。 */
	int32 AllianceId = 0;
	bool bSeizeUsedThisRound = false;
	bool bSpiritHuntUsedThisRound = false;
	bool bPrioritySetThisRound = false;
	EHexMatchAttackPriority AttackPriority = EHexMatchAttackPriority::Nearest;
	int32 PreferredEnemySeat = 0;

	// ---------------- 事件 ----------------
	bool bHasPendingEvent = false;
	FHexMatchPendingEvent PendingEvent;

	// ---------------- 结果记录 ----------------
	int32 Rank = 0;
	bool bWonCup = false;

	/** 每名玩家独立的商店随机流（来自种子+座位派生）。 */
	FRandomStream Rng;
};

struct FHexMatchAlliance
{
	int32 Id = 0;
	TArray<int32> MemberSeats;
};

struct FHexMatchElite
{
	int32 Uid = INDEX_NONE;
	FName DefId;
	FHexCoord Coord;
	float HP = 0.f;
	float MaxHP = 0.f;
	float ATK = 0.f;
	int32 VisionCells = 2;
	int32 RangeCells = 2;
	float MoveSpeed = 0.f;
	float AttackInterval = 1.f;
	int32 RewardMagic = 0;
	int32 RewardExp = 0;
	bool bAlive = true;
};

/** 公共视图里的精英信息：只有位置与身份，不含生命/攻击等私有数值。 */
struct FHexMatchElitePublic
{
	int32 Uid = INDEX_NONE;
	FName DefId;
	FHexCoord Coord;
};

struct FHexMatchStartParams
{
	int32 Seed = 0;
	FHexRules Rules;
	int32 PlayerCount = 6;
	/** index 0..PlayerCount-1 对应座位 1..PlayerCount；空 = 不注入。 */
	TArray<FName> FixedServantIds;
	TArray<FName> FixedMasterIds;
	/** 空 = 全部 bot；否则 1=bot, 0=真人。 */
	TArray<uint8> BotSeats;
	TArray<FString> PlayerNames;
	TArray<FLinearColor> PlayerColors;

	/** true 时直接使用 ProvidedMap（不调用地图生成器）；否则按 Seed/MapOptions 生成。 */
	bool bUseProvidedMap = false;
	FHexMapGenResult ProvidedMap;
	FHexMapGenOptions MapOptions;
};

struct FHexMatchPlayerResult
{
	int32 Seat = 0;
	FString Agent;
	FString MasterId;
	/** 主从者实例 ID；None 表示没召唤/没分配（对应 schema 的 null）。 */
	FString ServantId;
	int32 Rank = 0;
	bool bWonCup = false;
	int32 FinalMana = 0;
	int32 FinalLevel = 1;
	int32 FinalHp = 0;
	int32 FinalCharm = 0;
	int32 CommandSpellsUsed = 0;
	int32 EliminatedRound = INDEX_NONE;
	TArray<FName> OwnedServants;
};

/** 给秤/自动对局和 HUD 的终局结果字段（对齐测试计划 §4 所需的玩家字段）。 */
struct FHexMatchResult
{
	int32 Seed = 0;
	int32 Rounds = 0;
	EHexVictoryType VictoryType = EHexVictoryType::None;
	int32 WinnerSeat = 0;
	bool bValidForBalance = false;
	TArray<FHexMatchPlayerResult> Players;
};

struct FHexMatchPublicPlayer
{
	int32 Seat = 0;
	FString Name;
	FLinearColor Color = FLinearColor::White;
	bool bBot = true;
	bool bEliminated = false;
	int32 Level = 1;
	int32 Charm = 0;
	bool bActivelyExposed = false;
};

/** 公共视图：不含任何人的魔力/商店/备战/手牌/单位坐标。 */
struct FHexMatchPublicView
{
	EHexMatchPhase Phase = EHexMatchPhase::Lobby;
	int32 Round = 0;
	float RemainingSeconds = 0.f;
	int32 Seed = 0;
	EHexVictoryType VictoryType = EHexVictoryType::None;
	int32 WinnerSeat = 0;
	bool bGrailRevealed = false;
	bool bHasGrail = false;
	FHexCoord GrailCoord;
	TArray<FHexMatchPublicPlayer> Players;
	TArray<FHexMatchElitePublic> Elites;
};

struct FHexVisibleUnit
{
	int32 Uid = INDEX_NONE;
	int32 OwnerSeat = 0;
	EHexMatchEntityKind Kind = EHexMatchEntityKind::None;
	FName DefId;
	FHexCoord Coord;
	float HP = 0.f;
	float MaxHP = 0.f;
	bool bInSpiritForm = false;
	bool bIsOwn = false;
};

/** 某一席位的私有视图（只应发给该席位/该机）：含自己的完整状态 + 自己可见的敌方单位。 */
struct FHexMatchSeatView
{
	FHexMatchPublicView Public;
	int32 Seat = 0;
	FHexMatchPlayer Player;
	TArray<FHexVisibleUnit> VisibleUnits;
};

/** 悬停格信息（HUD 用）。 */
struct FHexHoverTileInfo
{
	FHexCoord Coord;
	bool bOnMap = false;
	int32 RegionId = INDEX_NONE;
	EHexRegionType RegionType = EHexRegionType::City;
	int32 Height = 0;
	EHexTileKind Kind = EHexTileKind::Normal;
	EHexEventType EventType = EHexEventType::None;
	bool bDestroyed = false;
	bool bPreviewDestroyed = false;
	bool bHighResource = false;
	bool bGrailCell = false;
	bool bGrailRevealed = false;
	bool bSpawnCell = false;
	bool bElite = false;
	int32 EliteUid = INDEX_NONE;
	/** 全图所有占据该格的单位 Uid（HUD 自己按 Seat 过滤可见性）。 */
	TArray<int32> OccupantUids;
};

struct FHexMatch
{
	// ===================================================================== 状态（HUD/秤可直接读）
	FHexMapGenResult MapData;
	TArray<FHexMatchPlayer> Players;
	int32 PlayerCount = 0;
	int32 Round = 0;
	EHexMatchPhase Phase = EHexMatchPhase::Lobby;
	float RemainingSeconds = 0.f;
	/** 外部暂停（UI/GameMode 可置 true）：Tick/AutoPlayStep/BotTakeAction/AdvancePhase 都停手等待，不推进阶段。 */
	bool bPaused = false;
	int32 Seed = 0;
	FHexRules Rules;
	EHexVictoryType VictoryType = EHexVictoryType::None;
	int32 WinnerSeat = 0;
	FHexMatchResult Result;
	TArray<FString> EventLog;

	TArray<FHexMatchAlliance> Alliances;
	TArray<FHexMatchServant> UnownedServants;
	TArray<FHexMatchElite> Elites;

	/** 当前回合结束时将被毁灭的格（R-1 已预告；R1 为空/计划表 R1）。 */
	TSet<FHexCoord> PreviewCells;
	TSet<FHexCoord> DestroyedCells;
	/** 高级资源格（地图格型仍为 Resource/被空投计划标成 Event+AdvancedResource）。 */
	TSet<FHexCoord> HighResourceCells;
	/** 7 个出生候选格中被选中的格（永不毁；我们的实现为每玩家选的出生格）。 */
	TSet<FHexCoord> SpawnCells;

	bool bGrailRevealed = false;
	bool bGrailApproachTriggered = false;
	bool bBattleResolvedThisRound = false;
	bool bCombatSimulatedThisRound = false;
	bool bCombatAppliedThisRound = false;
	/** 最近一次三阶段战斗的详细结果（供 HUD/调试/统计读取；未开战或跳过时保持上一次值）。 */
	FHexCombatResult LastCombatResult;

	FRandomStream MatchRng;
	int32 NextUid = 1;

	// ===================================================================== 生命周期
	bool StartMatch(const FHexMatchStartParams& Params);
	bool StartMatch(
		int32 InSeed,
		const FHexRules& InRules,
		int32 InPlayerCount = 6,
		const TArray<FName>& InFixedServantIds = TArray<FName>(),
		const TArray<FName>& InFixedMasterIds = TArray<FName>());

	/** 回合开始步骤（灵体恢复→圣杯→空投→免费商店）+ 进入 P1。Lobby 只能 BeginRound(1)，Resolution 只能 BeginRound(Round+1)。 */
	bool BeginRound(int32 RoundNumber);
	/** 立即结束当前阶段（不等计时）：P1→P2→P3→Resolution→下一回合；Lobby→BeginRound(1)。 */
	bool AdvancePhase();
	/** 推进时钟；阶段到点自动 AdvancePhase；事件超时自动选默认项。 */
	void Tick(float DeltaSeconds);
	/** 手动终局：仅当场上只剩 InWinnerSeat 时记 only_master_left，否则 Abort。 */
	bool EndMatch(int32 InWinnerSeat);

	// ===================================================================== 查询
	bool IsGameOver() const { return Phase == EHexMatchPhase::GameOver; }
	/** 暂停/继续（等价于直接写 bPaused）。暂停时 Tick/AutoPlayStep/BotTakeAction/AdvancePhase 等待。 */
	void SetPaused(bool bInPaused) { bPaused = bInPaused; }
	bool IsPaused() const { return bPaused; }
	FHexMatchPlayer* GetPlayer(int32 Seat);
	const FHexMatchPlayer* GetPlayer(int32 Seat) const;
	bool IsPlayerAlive(int32 Seat) const;
	FHexMatchPublicView BuildPublicView() const;
	FHexMatchSeatView BuildSeatView(int32 Seat) const;
	/** ViewerSeat=0 为服务器/调试原始信息；>0 时 OccupantUids 只含该席位可见的单位（HUD 请传席位）。 */
	FHexHoverTileInfo GetTileInfo(const FHexCoord& Coord, int32 ViewerSeat = 0) const;
	TSet<FHexCoord> ComputeVision(int32 Seat) const;
	bool IsTileVisibleToSeat(int32 Seat, const FHexCoord& Coord) const;
	int32 GetDeployCap(int32 Seat) const;
	float GetPhaseDuration(EHexMatchPhase InPhase, int32 InRound) const;
	const FHexMatchServant* FindServantByUid(int32 Uid, int32* OutOwnerSeat = nullptr) const;
	const FHexMatchUnit* FindUnitByUid(int32 Uid) const;

	// ===================================================================== 玩家意图（全部做阶段与合法性校验；非法不扣费、不改状态）
	bool SetMoveIntent(int32 Seat, int32 UnitUid, FHexCoord Target);
	bool DeployUnit(int32 Seat, int32 UnitUid, FHexCoord Target);
	bool RecoverUnit(int32 Seat, int32 UnitUid);
	bool SummonServant(int32 Seat, FName ServantDefId, FHexCoord Target, int32 QuestIndex = 0);

	bool RefreshShop(int32 Seat);
	bool BuyOffer(int32 Seat, int32 SlotIndex);
	bool SellBenchItem(int32 Seat, int32 BenchIndex);
	bool UseAugment(int32 Seat, int32 BenchIndex);
	bool EquipArmament(int32 Seat, int32 BenchIndex, int32 TargetUid);

	bool ActiveExposeMaster(int32 Seat);
	bool SetAttackPriority(int32 Seat, EHexMatchAttackPriority Priority);
	bool SetPreferredEnemy(int32 Seat, int32 EnemySeat);
	bool SetReady(int32 Seat, bool bReady = true);

	/** 令咒：恢复（P1）、处决（P1/P2）；强制（P2）在三阶段快照中生效。 */
	bool CommandSpellRestore(int32 Seat);
	bool CommandSpellExecute(int32 Seat);
	bool CommandSpellForce(int32 Seat, int32 TargetUnitUid = INDEX_NONE);

	bool HuntSpiritServant(int32 Seat, int32 TargetServantUid);
	bool SeizeServant(int32 Seat, int32 TargetServantUid);
	bool FormAlliance(int32 SeatA, int32 SeatB);
	bool LeaveAlliance(int32 Seat);

	bool ChoosePendingEvent(int32 Seat, int32 OptionIndex);

	/** P1/P2 主动技能；单目标/格子旧签名。多目标（如星落）用 UseServantSkillMulti。 */
	bool UseServantSkill(int32 Seat, int32 SkillIndex, int32 TargetUid = INDEX_NONE, FHexCoord TargetCoord = FHexCoord(0, 0));
	/** 多目标/格子技能的完整接口（TargetUids 按技能 Target 类型使用）。 */
	bool UseServantSkillMulti(int32 Seat, int32 SkillIndex, const TArray<int32>& TargetUids, FHexCoord TargetCoord);
	/** 使用备战栏中的特殊魔法（P1/P2 按内容表 UsePhase；使用后消耗）。 */
	bool CastSpell(int32 Seat, int32 BenchIndex, const TArray<int32>& TargetUids, FHexCoord TargetCoord);

	// ===================================================================== Bot / 自动化
	/** 自动玩家在当前阶段做一步；没有可做动作返回 false。走规则与校验，不给自己额外资源。 */
	bool BotTakeAction(int32 Seat);
	/** 自动推进：Lobby→BeginRound(1)；P1/P2 让 bot 行动并准备；P3 计时；Resolution→下一回合。
	 *  DeltaSeconds 可传大值（如 1000）以便一次推进一个阶段——Tick 不跨阶段结转时间。 */
	bool AutoPlayStep(float DeltaSeconds = 1000.f);

	void Log(const FString& Message);
};
