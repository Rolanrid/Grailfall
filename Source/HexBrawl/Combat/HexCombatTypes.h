#pragma once

#include "CoreMinimal.h"

/**
 * 三阶段自动战斗（Phase 3）的数据结构。
 *
 * 本模块是自包含的纯规则代码：不创建 Actor、不访问世界、不使用 UPROPERTY/USTRUCT，
 * 因此不需要 UHT 生成的 .generated.h。位置、射程、视野、移动速度全部使用同一套连续的
 * FVector2D 坐标（建议直接用世界 X/Y，单位为厘米；具体格距见 FHexCombatSettings::CellSize）。
 */

/** 战斗单位类型：御主 / 从者 / 常规弈子。 */
enum class EHexCombatUnitKind : uint8
{
	Master,
	Servant,
	Regular
};

/** 战斗结束时单位的状态。 */
enum class EHexCombatEndState : uint8
{
	Alive,          // 存活：本场结束后回到原位
	SpiritForm,     // 灵体化：本场败北转入，或入场时已在灵体化且未被猎杀
	PermanentDeath, // 从者永久死亡
	Dead            // 常规弈子 / 御主死亡
};

/** 时间线事件类型。 */
enum class EHexCombatEventType : uint8
{
	BattleStart,
	MasterAction, // 御主按二阶段指令放技能（实际造成伤害/治疗另记 Damage/Heal）
	Attack,       // 发起一次普通攻击
	Damage,
	Heal,
	Downed,       // 单位 HP 归零；EndState 说明进入灵体化还是死亡
	BattleEnd
};

/** P2 指定的进攻优先级（规则 6.2）。 */
enum class EHexCombatTargetPriority : uint8
{
	Nearest,
	ServantFirst,
	MasterFirst,
	RegularFirst,
	EliteFirst
};

/** 战斗单位快照。输入后本模块只改自己的副本，不回写调用方。 */
struct FHexCombatUnit
{
	int32 UnitId = INDEX_NONE;
	/** 所属玩家，建议 1..6。 */
	int32 OwnerPlayerId = 0;
	/** 阵营：结盟的玩家填同一个值，互相不攻击；为 0 时视为 OwnerPlayerId。 */
	int32 FactionId = 0;
	EHexCombatUnitKind Kind = EHexCombatUnitKind::Regular;

	/** 连续 2D 坐标（战斗不被格心框定）。 */
	FVector2D Position = FVector2D(0.0, 0.0);
	float HP = 100.f;
	float MaxHP = 100.f;
	/** 每次普通攻击造成的基础伤害。 */
	float ATK = 10.f;
	/** 射程（与 Position 同单位）。 */
	float Range = 300.f;
	/** 移动速度（每秒，与 Position 同单位）。 */
	float MoveSpeed = 300.f;
	/** 视野半径（与 Position 同单位）；看不见的敌人不能选为目标。 */
	float VisionRadius = 600.f;
	/** 高度层：低处打高处时损失视野与射程。 */
	int32 HeightLayer = 0;

	/** 入场时已经在灵体化（只有从者有意义，战斗内按 1 点灵体耐久处理）。 */
	bool bInSpiritForm = false;
	/** 暗棋御主等：为 true 时敌方不能主动索敌，也不能被御主技能指定。 */
	bool bHiddenFromEnemies = false;

	// ---- 规则 v0.2 的可选扩展（默认值保持旧行为；HexMatch 会打开）----
	/** 护盾：先于 HP 吸收普通伤害；默认 0。 */
	float Shield = 0.f;
	/** 每个三阶段第一次受到伤害的减免比例（0..1）；与 DamageReduction 相加后封顶 80%。 */
	float FirstHitDamageReduction = 0.f;
	/** 每个三阶段第一次攻击的伤害倍率（默认 1）。 */
	float FirstAttackMultiplier = 1.f;
	/** 受到的所有伤害减免比例（0..1），与 FirstHitDamageReduction 相加后封顶 80%。 */
	float DamageReduction = 0.f;
	/** 对从者伤害加成（0..1）；P3 每次攻击/技能伤害对从者目标乘 (1+该值)。 */
	float DamageVsServantBonus = 0.f;
	/** 该单位的攻击间隔（秒）；<= 0 时使用 FHexCombatSettings::AttackIntervalSeconds。 */
	float AttackInterval = 0.f;
	/** 精英怪：P3 中按规则排在玩家单位之后，且只使用自身视野。 */
	bool bIsElite = false;
	/**
	 * 御主可被哪些攻击者指定：bit0..5 = 玩家 1..6，bit31 = 精英/无主攻击者。
	 * 仅当 Settings.bUseKnowledgeMaskForMasters=true 时生效；非御主忽略此字段。
	 */
	uint32 TargetableByMask = 0;
	/** 令咒·强制的优先目标 Uid；仍须可见/可战，无效则回到普通索敌。 */
	int32 ForcedTargetUnitId = INDEX_NONE;

	// ---- 常规弈子特性（v3；HexMatch 从内容表 Trait 填入）----
	/** 对距离 ≥ FarDamageRangeCells 格的敌人伤害 +FarDamageBonus（比例）。 */
	float FarDamageBonus = 0.f;
	int32 FarDamageRangeCells = 0;
	/** 每次普攻命中后使目标本回合受伤 +OnHitDamageTakenBonus，最多 OnHitMaxStacks 层。 */
	float OnHitDamageTakenBonus = 0.f;
	int32 OnHitMaxStacks = 0;
	/** 每次击杀回复最大生命比例（0..1）。 */
	float HealOnKillPercent = 0.f;
	/** 阵亡时对死亡格 DeathExplodeRangeCells 内最近敌人造成 DeathExplodeDamage。 */
	float DeathExplodeDamage = 0.f;
	int32 DeathExplodeRangeCells = 0;
	/** 每局第一次受致命伤害时以 1 HP 存活；bSurviveLethalUsed 由 HexMatch 持久化。 */
	bool bSurviveLethalOncePerGame = false;
	bool bSurviveLethalUsed = false;
	/** 每个三阶段第一次受致命伤害时免疫并回复 LethalImmuneHealPercent 最大生命。 */
	bool bLethalImmuneOncePerP3 = false;
	float LethalImmuneHealPercent = 0.f;
};

/** 御主在二阶段下的一条技能命令；战斗开始时按顺序结算一次。 */
struct FHexCombatMasterAction
{
	/** 施放者；INDEX_NONE 时按所属命令的 PlayerId 找其第一个存活御主单位。 */
	int32 MasterUnitId = INDEX_NONE;
	/** 技能标识，仅用于时间线与后续接入内容表。 */
	FName SkillId;
	/** 目标单位；INDEX_NONE 表示自己。 */
	int32 TargetUnitId = INDEX_NONE;
	/** > 0 时对敌方目标造成伤害（可击倒/灵体化）。 */
	float Damage = 0.f;
	/** > 0 时对己方目标治疗；灵体化目标不会被治疗。 */
	float Heal = 0.f;
};

/** 一个玩家在二阶段的进攻指令。 */
struct FHexCombatSideCommand
{
	int32 PlayerId = 0;
	/** 指定优先攻击的敌方玩家（按 OwnerPlayerId 匹配）；0 = 不指定。 */
	int32 PreferredEnemyPlayerId = 0;
	/** 二阶段指定的进攻优先级；bRuleTargeting=true 时生效。 */
	EHexCombatTargetPriority TargetPriority = EHexCombatTargetPriority::Nearest;
	/** 御主技能命令，按数组顺序各施放一次。 */
	TArray<FHexCombatMasterAction> MasterActions;
};

/** 战斗参数。所有长度单位与 Position 一致。 */
struct FHexCombatSettings
{
	/** 时间上限（秒）。设计框架里三阶段为 20s + 1s/回合、封顶 40s；默认按基础 20s。 */
	float TimeLimitSeconds = 20.f;
	/** 固定步长（秒），默认 0.05。<= 0 时用默认值。 */
	float FixedTimeStepSeconds = 0.05f;
	/** 普通攻击间隔（秒），同一单位两次攻击之间至少隔这么久。 */
	float AttackIntervalSeconds = 1.f;

	/** 低打高每差一层，射程乘以 (1 - 该值)。默认 0.10。 */
	float HeightRangePenaltyPerLevel = 0.10f;
	/** 低打高每差一层，视野减少多少格。默认 1 格。 */
	float HeightVisionPenaltyPerLevelCells = 1.f;
	/** 一格对应多少坐标单位，用来把视野损失的“格”换算成坐标。占位默认 180，需与地图实际格距对齐。 */
	float CellSize = 180.f;

	/** 是否自动索敌已经在灵体化的从者（默认否；御主技能仍可显式猎杀灵体）。 */
	bool bAutoTargetSpiritFormServants = false;
	/** 每步是否用随机种子打乱行动顺序（FRandomStream，可复现）。false 则按输入顺序行动。 */
	bool bShuffleActivationOrder = true;
	/** 是否记录时间线事件（关闭可省内存，统计仍会输出）。 */
	bool bRecordEvents = true;

	// ---- 规则 v0.2 的可选扩展；默认全部 false，保持旧自检/旧行为 ----
	/** 玩家视野 = 己方(同 FactionId) 所有存活实体单位的视野并集。 */
	bool bUseFactionVisionUnion = false;
	/** 使用规则 6.2 的目标选择：类别优先级、精英最后、距离/HP/座位打破手段。 */
	bool bRuleTargeting = false;
	/** 在规则索敌里保留“从者先打从者 / 非从者先打非从者”的棋子类型优先。 */
	bool bPreferSameClass = false;
	/** bRuleTargeting 时御主目标按 TargetableByMask 判定（知识位图）。 */
	bool bUseKnowledgeMaskForMasters = false;
	/** 目标未死亡且未离开视野时保持当前目标，不因更近的敌人而切换。 */
	bool bKeepTargetUntilInvalid = false;
	/** 一方全灭（没有存活单位）时提前结束模拟。 */
	bool bEndWhenOneSideRemains = false;
};

/** 战斗输入。 */
struct FHexCombatInput
{
	TArray<FHexCombatUnit> Units;
	TArray<FHexCombatSideCommand> Commands;
	FHexCombatSettings Settings;
	/** 随机种子：同输入 + 同设置 + 同种子 = 同结果。 */
	int32 RandomSeed = 0;
};

/** 时间线事件。Position 为目标单位当时的位置；无目标的事件为零向量。 */
struct FHexCombatEvent
{
	float Time = 0.f;
	EHexCombatEventType Type = EHexCombatEventType::BattleStart;
	EHexCombatEndState EndState = EHexCombatEndState::Alive;
	int32 ActorUnitId = INDEX_NONE;
	int32 TargetUnitId = INDEX_NONE;
	/** Damage = 实际扣血，Heal = 实际治疗量，其余多数为 0。 */
	float Value = 0.f;
	FVector2D Position = FVector2D(0.0, 0.0);
	/** 仅 MasterAction 使用。 */
	FName SkillId;
	/** MasterAction 是否合法并生效；其余事件恒为 true。 */
	bool bApplied = true;
};

/** 单个单位的战斗统计与结局。按输入 Units 的顺序输出。 */
struct FHexCombatUnitResult
{
	int32 UnitId = INDEX_NONE;
	int32 OwnerPlayerId = 0;
	int32 FactionId = 0;
	EHexCombatUnitKind Kind = EHexCombatUnitKind::Regular;

	FVector2D StartPosition = FVector2D(0.0, 0.0);
	/** 战斗停止时所在的位置（可能已离开原位）。 */
	FVector2D LastBattlePosition = FVector2D(0.0, 0.0);
	/** 结算后的位置：存活/灵体化的单位回到 StartPosition；死亡单位停在倒下的位置。 */
	FVector2D FinalPosition = FVector2D(0.0, 0.0);
	/** 是否回到原位（EndState 为 Alive 或 SpiritForm 时为 true）。 */
	bool bReturnedToOrigin = false;

	float RemainingHP = 0.f;
	float MaxHP = 0.f;
	EHexCombatEndState EndState = EHexCombatEndState::Alive;
	/** 入场时是否已在灵体化。 */
	bool bWasInSpiritFormOnEntry = false;
	/** 是否是在这场战斗里被打到灵体化的（而不是入场时就在灵体化）。 */
	bool bEnteredSpiritFormThisBattle = false;
	/** 本场是否触发了 SurviveLethalOncePerGame（写回 Match 的持久化标记）。 */
	bool bUsedSurviveLethal = false;

	float DamageDealt = 0.f;
	float DamageTaken = 0.f;
	float HealingDone = 0.f;
	int32 Kills = 0;
	/** 普通攻击次数（御主技能不计入）。 */
	int32 Attacks = 0;
};

/** 按玩家汇总的战后统计，按玩家首次出现的顺序输出。 */
struct FHexCombatPlayerStats
{
	int32 PlayerId = 0;
	float DamageDealt = 0.f;
	float DamageTaken = 0.f;
	float HealingDone = 0.f;
	int32 Kills = 0;
	/** 死亡（含御主 / 常规弈子 / 从者永久死亡）的单位数。 */
	int32 UnitsDead = 0;
	/** 灵体化的单位数。 */
	int32 UnitsSpiritForm = 0;
	int32 UnitsAlive = 0;
};

/** 战斗输出。 */
struct FHexCombatResult
{
	int32 RandomSeed = 0;
	float TimeLimitSeconds = 0.f;
	/** 实际模拟时长。 */
	float ElapsedSeconds = 0.f;
	int32 TickCount = 0;
	TArray<FHexCombatUnitResult> Units;
	TArray<FHexCombatEvent> Events;
	TArray<FHexCombatPlayerStats> Players;
};
