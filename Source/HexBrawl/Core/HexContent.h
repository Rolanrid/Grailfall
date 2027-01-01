#pragma once

#include "CoreMinimal.h"

/**
 * HexBrawl 首版内容表（纯 C++ 数据；对应 Doc/内容表.md v0.1）。
 *
 * 设计约定：
 *  - 不使用 USTRUCT/UCLASS、不需要蓝图/数据资产。
 *  - 所有“效果”都用 EHexEffectType + 若干数值字段描述，由 lead 的解释器执行；
 *    这里不放 lambda / 函数指针 / 脚本。⚠ 首版数值是占位草案，待 lead 与内容表确认。
 *  - 百分比一律用 0..1 的小数（0.3 = 30%）；「阶/费用」是 1..5，价格 = 2 × 阶。
 *  - 区域加成的 BonusValue 使用内容表里的整数百分比（例如 25 = +25%），与效果结构分开。
 *  - 若内容表有暂定值（⚠），以 Doc/内容表.md 的 ⚠ 清单为准；数值改动只改本文件和规则。
 */

// ---------------------------------------------------------------------------
// 枚举
// ---------------------------------------------------------------------------

enum class EHexPhase : uint8
{
	P1,   // 一阶段 · 运营
	P2,   // 二阶段 · 决策
	P3    // 三阶段 · 自动战斗 / 被动（与 bPassive 合用）
};

enum class EHexServantClass : uint8
{
	Saber,
	Lancer,
	Caster
};

enum class EHexContentEventType : uint8
{
	Opportunity, // 机遇
	Calamity,    // 灾厄
	Mystery      // 神秘
};

enum class EHexSkillTarget : uint8
{
	Self,       // 自身/己方
	Cell,       // 一个格子
	EnemyUnit,  // 一个敌方单位
	EnemyUnits  // 多个敌方单位
};

enum class EHexQuestTracker : uint8
{
	None,
	KillsByServant,            // 本从者击败的敌方弈子（常规/从者，不含御主/精英/无主）
	S2Damage,                  // 本从者 P2 技能累计造成的实际伤害
	EscortRounds,              // 回合末御主位于本从者 2 格内且本从者实体态的回合数
	MovedCells,                // 本从者 P1 格子移动累计格数（含技能位移）
	S2Hits,                    // 本从者 P2 技能累计命中的敌方单位数
	S2MultiHitCasts,           // 本从者 P2 技能单次命中 ≥2 个敌方单位的次数
	SkillsUsed,                // 本从者累计使用主动技能（P1/P2）次数
	ResourcesTriggeredByOwner, // 己方（所属御主一方）累计触发资源格数
	EventsTriggeredByOwner     // 己方（所属御主一方）累计触发事件格数
};

/** 效果类型。执行语义见交付消息 / 规则细则。 */
enum class EHexEffectType : uint8
{
	None,

	// ---- 主动技能 / 特殊魔法 ----
	MoveSelfToVisibleCell,      // 自身立即移动到 RangeCells 内一个可见格；IntA=目标最大格数（通常同 RangeCells）
	AddP1MoveThisRound,         // 本回合 P1 移动力 +IntA
	RevealArea,                 // 目标格及 IntA 环（1=1环）对己方可见至回合结束；IntB=1 时若其中有未知名暗棋御主则知悉
	MoveMasterToVisibleCell,    // 己方御主立即移动到 RangeCells 内可见格（算移动/触发落点）
	DamageSingle,               // 对目标造成 当前ATK×ValueA 的伤害
	DamageSingleHealMaster,     // 对目标造成 ValueA 点伤害，御主回复等量 HP
	DamagePrimaryPlusSplash,    // 主目标 当前ATK×ValueA；1 格内副目标（最多 IntB 个）各 当前ATK×ValueB
	DamageMultipleAtk,          // 至多 IntA 个目标各受 当前ATK×ValueA；其中非御主目标 P3 攻击 −ValueB
	DamageMultipleFlat,         // 至多 IntA 个目标各受 ValueA 点固定伤害
	GrantShieldAllOwnUnits,     // 己方所有存活单位（御主/实体从者/常规）获得 IntA 点护盾到回合结束
	KillSpiritServant,          // 立即永久击杀目标灵体化从者

	// ---- 被动 / 光环 ----
	PassiveFirstHitDamageReduction, // 每个三阶段首次受到伤害 ×(1−ValueA)
	PassiveFirstAttackMultiplier,   // 每个三阶段首次攻击伤害 ×ValueA
	PassiveShieldMasterAtP3,        // 三阶段开始时，若御主在 IntA 格内，给御主 IntB 护盾
	GrantMasterAuraDamageReduction, // 获得光环：三阶段御主在 IntA 格内时受到伤害 −ValueA

	// ---- 任务 / 属性 / 技能修改 ----
	SetServantLoyalty,          // 设置当前从者忠诚为 IntA（任务完成 → 100）
	AddStat,                    // 按 Stat/StatMode/Scope/ValueA 修改属性（见下方枚举）
	ModifySkill,                // 修改技能：SkillMod + RefId(技能 Id) + ValueA/IntA

	// ---- 商店 / 武装 / 强化行为 ----
	OnKillGainMagic,            // 该单位每次击败敌人给御主 +IntA 魔力

	// ---- 常规弈子特性 ----
	DeathGrantMagic,            // 阵亡时御主 +IntA 魔力
	DeathExplodeNearest,        // 阵亡时对 IntB 格内最近敌方单位造成 IntA 伤害
	SurviveLethalOncePerGame,   // 每局第一次受到致命伤害时以 1 HP 存活
	OnHitIncreaseDamageTaken,   // 攻击命中使目标本回合受伤 +ValueA，最多 IntA 层
	RegionConditionalRangeSpeed,// 在 RefId 区域时射程 +IntA、移速 +(ValueA×100)%（ValueA 为 0..1 小数）
	FarDamageBonus,             // 对 IntA 格及更远敌人伤害 +ValueA
	HealOnKillPercent,          // 每次击杀回复 ValueA 比例最大生命
	LethalImmuneOncePerP3,      // 每个三阶段第一次受到致命伤害时免疫并回复 ValueA 最大生命

	// ---- 事件：效果 ----
	LoseHP,                     // 己方御主失去 IntA HP（最低保留 1）
	LoseRemainingMove,          // 本回合御主剩余移动力 −IntA（最低 0）
	LoseMagicUpTo,              // 失去至多 IntA 魔力（不足则全部失去）
	GainMagic,                  // +IntA 魔力
	GainExp,                    // +IntA 经验
	GainCharm,                  // +IntA 魅力
	GainLoyaltyOrCharm,         // 若有实体从者：其忠诚 +IntA；否则魅力 +IntB
	GainRandomUnitToBench,      // 将 1 个随机 IntA 费常规弈子放入备战栏
	GainRandomArmamentToBench,  // 将 1 个随机 IntA 阶武装放入备战栏
	GainRandomSpellToBench,     // 将 1 个随机 IntA 阶特殊魔法放入备战栏
	DamageOwnedServantOrMaster, // 若有实体从者：该从者失去 IntA 生命（可进灵体化）；否则御主失去 IntB HP

	// ---- 事件：代价（前置校验 + 扣除）----
	SpendMagic,                 // 支付 IntA 魔力（不可选若不足）
	SpendCommandSpell,          // 支付 IntA 令咒（不可选若不足）
	SacrificeOwnedServant,      // 永久杀死己方 1 名从者（实体/灵体；无可选从者则不可选）
	RequireBenchSlot,           // 需要备战栏至少 1 个空位
	RequireOwnedServant         // 需要己方有从者（可选；通常由 Sacrifice 自带）
};

/** AddStat 的属性键。百分比键的 ValueA 用 0..1 小数；计数类用整数。 */
enum class EHexStat : uint8
{
	None,
	MaxHPFlat,                      // 最大生命 +ValueA（当前 HP 同步增加）
	MaxHPPercent,                   // 最大生命 ×(1+ValueA)
	AttackFlat,                     // 攻击 +ValueA
	AttackPercent,                  // 攻击 ×(1+ValueA)
	VisionFlat,                     // 视野 +ValueA（整数）
	MoveSpeedFlat,                  // P3 移速 +ValueA
	P1MoveFlat,                     // P1 移动力 +ValueA（整数）
	DamageReductionPercent,         // 受到伤害 ×(1−ValueA)
	DamageVsServantPercent,         // 对从者伤害 ×(1+ValueA)
	InterestBonusFlat,              // 回合末利息额外 +ValueA（仅在本回合未移动时）
	InterestCapAdd,                 // 利息封顶 +ValueA（整数）
	DeployRangeAdd,                 // 部署范围 +ValueA（格）
	DetectionRadiusAdd,             // 侦查半径 +ValueA（格）
	NewDeployMoveBudget,            // 本回合新部署常规弈子可移动 ValueA 格（A2）
	ServantSkillCooldownReduction,  // 己方从者技能冷却 −ValueA（最低 1）
	ExperienceGainPercent,          // 获得经验 +ValueA
	QuestBonusExpFlat               // 完成从者任务额外 +ValueA 经验
};

enum class EHexStatMode : uint8
{
	AddFlat,
	AddPercent
};

enum class EHexStatScope : uint8
{
	EquippedUnit,      // 被装备的弈子（武装）
	ThisServant,       // 当前从者（任务奖励）
	Master,            // 御主本人（玩家级收益）
	OwnAllUnits,       // 己方所有单位（含御主；A8 视野）
	OwnRegularUnits,   // 己方常规弈子（A3）
	OwnNonMasterUnits, // 己方非御主单位（A4）
	OwnServants        // 己方从者（A6）
};

/** ModifySkill 的改动键。用 RefId 指向技能；数值用 ValueA 或 IntA。 */
enum class EHexSkillMod : uint8
{
	None,
	DamageCoefSet,                 // 技能伤害系数设为 ValueA（如 1.5→2.0）
	RangeAdd,                      // 射程 +IntA
	CooldownAdd,                   // 冷却 +IntA（负数=降低；最低 1）
	SplashCountAdd,                // 溅射目标数 +IntA
	SplashCoefSet,                 // 溅射系数设为 ValueA
	VsServantDamagePercentAdd,     // 对从者伤害 +ValueA（0..1）
	ShieldAmountSet,               // 被动护盾量设为 IntA
	ShieldRangeSet                 // 被动护盾范围设为 IntA
};

enum class EHexShopCategory : uint8
{
	Unit = 0,    // 弈子（不在 FHexShopItemDef 中；见 GetAllUnits）
	Augment = 1, // 强化
	Armament = 2,// 武装
	Spell = 3    // 特殊魔法
};

enum class EHexEliteKind : uint8
{
	Normal,
	Strong
};

enum class EHexRegionBonus : uint8
{
	None,
	UnitMovePlus,               // 市中心：区域内己方所有单位 P1 移动力 +BonusValue1
	RefreshDiscount,            // 商业街：刷新费用 −BonusValue1（最低 BonusValue2）
	ExpGainPercent,             // 校园：获得经验 +BonusValue1 %
	VisionPlusMasterHeal,       // 公园：区域内单位视野 +BonusValue1，御主回合末回 +BonusValue2 HP
	ResourceGenAndExtraMagic,   // 港区：生成资源格 +BonusValue1 %；港区资源格额外 +BonusValue2 魔力
	EventGenAndReroll,          // 旧城区：生成事件格 +BonusValue1 %；重掷事件花 BonusValue2 魔力
	MasterMovePlusAndTeleport,  // 地铁：御主 P1 移动力 +BonusValue1；换乘花 BonusValue2 魔力
	GrailVisionPlusMasterHeal   // 圣杯区：区域内单位视野 +BonusValue1，御主回合末回 +BonusValue2 HP
};

// ---------------------------------------------------------------------------
// 结构
// ---------------------------------------------------------------------------

/** 一条效果：类型 + 若干数值字段 + 可选 RefId。具体字段含义见 EHexEffectType 注释。 */
struct FHexEffectDef
{
	EHexEffectType Type = EHexEffectType::None;

	// AddStat / ModifySkill 专用
	EHexStat Stat = EHexStat::None;
	EHexStatMode StatMode = EHexStatMode::AddFlat;
	EHexStatScope Scope = EHexStatScope::EquippedUnit;
	EHexSkillMod SkillMod = EHexSkillMod::None;

	// 通用数值：按效果类型解释
	int32 IntA = 0;
	int32 IntB = 0;
	int32 IntC = 0;
	float ValueA = 0.f;
	float ValueB = 0.f;
	float ValueC = 0.f;

	// 技能 Id / 区域 Id / 等（按效果类型解释）
	FName RefId;
};

struct FHexSkillDef
{
	FName Id;
	FString Name;
	FString Desc;

	EHexPhase Phase = EHexPhase::P1;
	bool bPassive = false;                  // true = 被动（P3 生效/常驻）
	int32 Cooldown = 0;                     // 被动为 0
	int32 RangeCells = 0;                   // 主动技能射程（格）；被动的范围写在效果参数
	EHexSkillTarget Target = EHexSkillTarget::Self;
	bool bRequiresVision = false;           // 是否需要目标格/目标单位当前可见
	bool bTriggersPassiveExposure = false;  // 使用此技能是否触发御主被动暴露

	TArray<FHexEffectDef> Effects;
};

struct FHexQuestDef
{
	FName Id;
	FString Name;
	FString Desc;

	EHexQuestTracker Tracker = EHexQuestTracker::None;
	int32 TargetValue = 0;

	/** 完成后立即结算的奖励（含通用的 忠诚→100、魅力+5、经验+5）。 */
	TArray<FHexEffectDef> Rewards;
};

struct FHexServantDef
{
	FName Id;
	FString Name;
	FString Desc;

	EHexServantClass ServantClass = EHexServantClass::Saber;

	int32 InitialLoyalty = 75;
	float HP = 0.f;
	float ATK = 0.f;
	int32 RangeCells = 1;
	float MoveSpeed = 0.f;       // 格/秒（P3）
	int32 Vision = 0;
	float AttackInterval = 1.f;  // 秒/次
	int32 P1Move = 3;            // 一阶段格数

	int32 SummonCostMagic = 3;   // 召唤耗魔力
	int32 SummonRange = 2;       // 落点距御主的最大格数

	TArray<FHexSkillDef> Skills;  // 恰好 3 个：P1 主动、P2 主动、被动（P3）
	TArray<FHexQuestDef> Quests;  // 恰好 3 个：三选一
};

struct FHexUnitDef
{
	FName Id;
	FString Name;
	FString Desc;

	int32 CostTier = 1;
	int32 Price = 2;
	float HP = 0.f;
	float ATK = 0.f;
	int32 RangeCells = 1;
	float MoveSpeed = 0.f;
	int32 Vision = 2;
	float AttackInterval = 1.f;
	int32 P1Move = 2;

	FString TraitName;
	FString TraitDesc;
	FHexEffectDef Trait;
};

struct FHexShopItemDef
{
	FName Id;
	FString Name;
	FString Desc;

	EHexShopCategory Category = EHexShopCategory::Augment; // Augment / Armament / Spell
	int32 Tier = 1;
	int32 Price = 2;
	EHexPhase UsePhase = EHexPhase::P1;

	// 特殊魔法用；强化/武装填 0 / Self / false
	int32 RangeCells = 0;
	EHexSkillTarget Target = EHexSkillTarget::Self;
	bool bRequiresVision = false;

	TArray<FHexEffectDef> Effects;
};

struct FHexEventOptionDef
{
	FName Id;
	FString Text;
	FString Desc;
	bool bDefault = false;

	/** 选中前必须满足并支付的代价（SpendMagic / SpendCommandSpell / SacrificeOwnedServant / RequireBenchSlot ...）。 */
	TArray<FHexEffectDef> Costs;

	/** 选中后立即结算的效果（含损失、获得）。 */
	TArray<FHexEffectDef> Effects;
};

struct FHexEventDef
{
	FName Id;
	FString Name;
	FString Desc;
	EHexContentEventType Type = EHexContentEventType::Opportunity;
	TArray<FHexEventOptionDef> Options; // 恰好 3 个，Options[0] 为默认
};

struct FHexRegionDef
{
	FName Id;
	FString Name;
	FString BonusDesc;

	int32 CellCount = 0;
	int32 PoolMagic = 0;
	int32 HeightPct[3] = { 0, 0, 0 }; // h0/h1/h2 百分比，和为 100
	int32 InitialResourceCells = 0;
	int32 InitialEventCells = 0;
	int32 DestroyQuota = 0;           // 整局可毁上限（floor(CellCount×40%)；圣杯区 0）

	EHexRegionBonus Bonus = EHexRegionBonus::None;
	int32 BonusValue1 = 0;            // 整数百分比/格数（见 EHexRegionBonus 注释）
	int32 BonusValue2 = 0;
};

struct FHexAirdropDef
{
	int32 Round = 0;
	int32 EliteNormal = 0;
	int32 EliteStrong = 0;
	int32 NewResourceCells = 0;
	int32 NewHighResourceCells = 0;
	int32 NewEventCells = 0;
};

struct FHexEliteDef
{
	FName Id;
	FString Name;
	FString Desc;
	EHexEliteKind Kind = EHexEliteKind::Normal;
	float HP = 0.f;
	float ATK = 0.f;
	int32 RangeCells = 2;
	int32 Vision = 2;
	float MoveSpeed = 0.f;
	float AttackInterval = 1.f;
	int32 RewardMagic = 0;
	int32 RewardExp = 0;
};

struct FHexMasterLevelDef
{
	int32 Level = 1;
	int32 CumulativeExp = 0;
	int32 ExpToNext = 0; // 升到下一级所需（本级内）；L9 为 0
	int32 DeployCap = 0;
};

/** 商店概率行：CategoryChance 顺序 = EHexShopCategory (Unit, Augment, Armament, Spell)；TierChance[0..4] = 1..5 阶。单位：%。 */
struct FHexShopProbRow
{
	int32 Level = 1;
	int32 CategoryChance[4] = { 0, 0, 0, 0 };
	int32 TierChance[5] = { 0, 0, 0, 0, 0 };
};

struct FHexDestructionRoundDef
{
	int32 Round = 0;
	/** 本回合每个区域要毁的格数；索引 = 区域 ID（0 市中心、1 商业街、2 校园、3 中央公园、4 港区、5 旧城区、6 地铁枢纽、7 圣杯区=0）。 */
	int32 CellsByRegion[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	/** 本回合所有非圣杯区合计要毁的格数（= CellsByRegion 前 7 项之和）。 */
	int32 TotalCells = 0;
};

// ---------------------------------------------------------------------------
// 查询入口（静态数据在 HexContent.cpp 首次调用时构建）
// ---------------------------------------------------------------------------

namespace HexContent
{
	// 从者
	const TArray<FHexServantDef>& GetAllServants();
	const FHexServantDef* FindServant(FName Id);

	// 常规弈子
	const TArray<FHexUnitDef>& GetAllUnits();
	const FHexUnitDef* FindUnit(FName Id);
	const TArray<FHexUnitDef>& GetUnitsByCost(int32 CostTier);

	// 商店（强化 / 武装 / 特殊魔法；弈子在 GetAllUnits）
	const TArray<FHexShopItemDef>& GetAllShopItems();
	/** 商店非弈子池（强化/武装/特殊魔法）的别名入口。 */
	const TArray<FHexShopItemDef>& GetShopPool();
	const FHexShopItemDef* FindShopItem(FName Id);

	// 事件
	const TArray<FHexEventDef>& GetAllEvents();
	const FHexEventDef* FindEvent(FName Id);

	// 区域
	const TArray<FHexRegionDef>& GetAllRegions();
	const FHexRegionDef* FindRegion(FName Id);

	// 空投表
	const TArray<FHexAirdropDef>& GetAllAirdrops();
	const FHexAirdropDef* FindAirdrop(int32 Round);

	// 精英怪
	const TArray<FHexEliteDef>& GetAllElites();
	const FHexEliteDef* FindElite(FName Id);

	// 等级 / 经验 / 魔法储量
	const TArray<FHexMasterLevelDef>& GetAllMasterLevels();
	const FHexMasterLevelDef* FindMasterLevel(int32 Level);

	// 商店概率
	const TArray<FHexShopProbRow>& GetAllShopProbRows();
	const FHexShopProbRow* FindShopProbRow(int32 Level);

	// 毁灭节拍
	const TArray<FHexDestructionRoundDef>& GetAllDestructionRounds();
	const FHexDestructionRoundDef* FindDestructionRound(int32 Round);
}
