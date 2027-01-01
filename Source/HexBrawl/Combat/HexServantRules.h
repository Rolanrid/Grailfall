#pragma once

#include "CoreMinimal.h"
#include "Math/RandomStream.h"

/**
 * 从者状态规则辅助（不依赖 Actor/世界，纯值计算）。
 *
 * 覆盖：伤害 / 治疗 / 灵体化 / 灵体化期间再死→永久死亡 / 令咒恢复 /
 * 无主从者 / 忠诚与魅力的夺取判定（含结盟取最高魅力）。
 *
 * 所有数量都是占位可调参数，后续接内容表时改 FHexServantRules / FHexSeizureRules 即可。
 */
struct FHexServantRules
{
	/** 败北后默认进入灵体化的回合数（设计框架草案 2）。 */
	int32 DefaultSpiritFormRounds = 2;
	/** 灵体化回合数走完后是否自动恢复（默认 false：只把回合数扣到 0，由调用方决定是否自动/令咒恢复）。 */
	bool bAutoRecoverWhenSpiritRoundsExpire = false;
	/** 自动恢复时恢复到最大 HP 的比例。 */
	float AutoRecoverHpRatio = 1.f;

	/** 御主阵亡后，从者变为无主时的忠诚倍率（设计框架草案 ×0.6）。 */
	float UnownedLoyaltyMultiplier = 0.6f;
	/** 无主从者默认存在回合数（设计框架草案 3）。 */
	int32 DefaultUnownedRounds = 3;

	/** 每局令咒次数（设计框架草案 3 次）。 */
	int32 CommandSpellsPerGame = 3;
};

/** 夺取判定的概率相关参数。设计框架的规则是“我方分数更高则成功”，默认即确定性。 */
struct FHexSeizureRules
{
	/** false = 按设计框架：攻方分数 > 守方分数 成功、相等失败（概率只输出 0/1）。 */
	bool bUseProbabilisticChance = false;
	/** 概率模式下的基础概率（平局时）、得分差/总得分 的权重、上下限（占位，未接入内容表）。 */
	float ChanceBase = 0.5f;
	float ChanceSlope = 0.45f;
	float MinChance = 0.05f;
	float MaxChance = 0.95f;
};

enum class EHexServantHitOutcome : uint8
{
	Survived,
	EnteredSpiritForm,
	PermanentlyDied,
	AlreadyGone
};

enum class EHexServantRestoreOutcome : uint8
{
	Restored,
	NotInSpiritForm,
	PermanentlyDead,
	NoCommandSpellLeft
};

enum class EHexServantRoundOutcome : uint8
{
	None,
	SpiritFormTicked,
	/** 回合数已经扣到 0，但仍保持灵体化（bAutoRecoverWhenSpiritRoundsExpire=false）。 */
	SpiritFormExpired,
	/** 回合数扣到 0 且按规则自动恢复。 */
	Recovered
};

/** 从者的持久状态（由上层玩家状态/从者状态持有）。 */
struct FHexServantState
{
	int32 ServantId = INDEX_NONE;
	/** 当前御主；0 表示无主。 */
	int32 MasterPlayerId = 0;
	float HP = 100.f;
	float MaxHP = 100.f;
	/** 忠诚 0..100。 */
	float Loyalty = 75.f;
	bool bInSpiritForm = false;
	int32 SpiritFormRoundsRemaining = 0;
	bool bPermanentlyDead = false;
	/** 无主从者剩余存在回合。 */
	int32 UnownedRoundsRemaining = 0;
	/** 无主时，夺取判定使用“上一任御主阵亡时的魅力”（由 ApplyMasterDeath 填入）。 */
	float LastMasterCharmAtDeath = 0.f;
};

/** 结盟关系。Members 内互为盟友；读取时会对包含 PlayerId 的所有联盟取并集。 */
struct FHexAlliance
{
	TArray<int32> Members;
};

/** 一次夺取判定用到的全部中间值，供 UI / 调试 / 统计读取。 */
struct FHexSeizureEvaluation
{
	int32 SeizerPlayerId = 0;
	/** 被夺取从者的当前御主；0 = 无主。 */
	int32 TargetOwnerPlayerId = 0;
	float SeizerCharm = 0.f;
	float DefenderCharm = 0.f;
	float Loyalty = 0.f;
	/** 我方最高魅力 × (100 − 忠诚)。 */
	float AttackScore = 0.f;
	/** 对方最高魅力 × 忠诚（无主时用 LastMasterCharmAtDeath）。 */
	float DefenseScore = 0.f;
	float Margin = 0.f;
	/** 设计规则下是否成功（分数严格大于才成功）。 */
	bool bWouldSucceed = false;
	/** 实际判定概率：确定性模式下为 0 或 1；概率模式下见 FHexSeizureRules。 */
	float SuccessChance = 0.f;
};

namespace HexServantCore
{
	/** 伤害：HP 归零 → 灵体化（默认回合数）；灵体化期间再受伤归零 → 永久死亡。 */
	EHexServantHitOutcome ApplyDamage(
		FHexServantState& Servant,
		float Damage,
		const FHexServantRules& Rules = FHexServantRules());

	/** 治疗：只对存活且未灵体化的从者生效，返回实际回复量；其余返回 0。 */
	float ApplyHealing(FHexServantState& Servant, float Heal);

	/** 令咒恢复：消耗 1 次令咒，把灵体化从者拉回，HP 恢复到 MaxHP × HpRatio。 */
	EHexServantRestoreOutcome UseCommandSpellRestore(
		FHexServantState& Servant,
		int32& CommandSpellsRemaining,
		float HpRatio = 1.f);

	/** 回合推进：扣灵体化回合数（必要时自动恢复）与无主回合数。 */
	EHexServantRoundOutcome AdvanceRound(
		FHexServantState& Servant,
		const FHexServantRules& Rules = FHexServantRules());

	/** 御主阵亡：从者变为无主，忠诚 ×UnownedLoyaltyMultiplier，记下死亡魅力，开始无主回合倒计时。 */
	void ApplyMasterDeath(
		FHexServantState& Servant,
		float MasterCharmAtDeath,
		const FHexServantRules& Rules = FHexServantRules());

	/** 修改忠诚并夹在 [0,100]（任务完成设为 100、忠诚下降等）。 */
	void ApplyLoyaltyChange(FHexServantState& Servant, float Delta);

	/** 某玩家一方（自己 + 所有结盟成员）的最高魅力；找不到返回 0。 */
	float GetSideHighestCharm(
		int32 PlayerId,
		const TMap<int32, float>& CharmByPlayer,
		const TArray<FHexAlliance>& Alliances);

	/** 计算夺取得分/成功与否/概率。无主从者用 LastMasterCharmAtDeath 作为对方最高魅力。 */
	FHexSeizureEvaluation EvaluateSeizure(
		int32 SeizerPlayerId,
		int32 TargetOwnerPlayerId,
		float Loyalty,
		float LastMasterCharmAtDeath,
		const TMap<int32, float>& CharmByPlayer,
		const TArray<FHexAlliance>& Alliances,
		const FHexSeizureRules& Rules = FHexSeizureRules());

	/** 用 FRandomStream 掷一次；概率为 0/1 时直接返回，不消耗随机数。 */
	bool RollSeizure(const FHexSeizureEvaluation& Evaluation, FRandomStream& Stream);

	/** 夺取公式中单项分：魅力 × (100 − 忠诚)，用于攻方。 */
	float GetSeizureAttackScore(float Charm, float Loyalty);

	/** 夺取公式中单项分：魅力 × 忠诚，用于守方。 */
	float GetSeizureDefenseScore(float Charm, float Loyalty);
}
