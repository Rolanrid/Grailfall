#include "HexServantRules.h"

namespace
{
	float ClampLoyalty(float Loyalty)
	{
		return FMath::Clamp(Loyalty, 0.f, 100.f);
	}

	float ClampCharm(float Charm)
	{
		return FMath::Clamp(Charm, 0.f, 100.f);
	}
}

EHexServantHitOutcome HexServantCore::ApplyDamage(FHexServantState& Servant, float Damage, const FHexServantRules& Rules)
{
	if (Servant.bPermanentlyDead)
	{
		return EHexServantHitOutcome::AlreadyGone;
	}
	if (!(Damage > 0.f))
	{
		return Servant.HP > 0.f ? EHexServantHitOutcome::Survived : EHexServantHitOutcome::AlreadyGone;
	}

	Servant.HP = FMath::Max(0.f, Servant.HP - Damage);
	if (Servant.HP > 0.f)
	{
		return EHexServantHitOutcome::Survived;
	}

	if (Servant.bInSpiritForm)
	{
		// 灵体化期间再死 → 永久死亡。
		Servant.bPermanentlyDead = true;
		Servant.bInSpiritForm = false;
		Servant.SpiritFormRoundsRemaining = 0;
		return EHexServantHitOutcome::PermanentlyDied;
	}

	// 第一次败北：进入灵体化，默认若干回合。
	Servant.bInSpiritForm = true;
	Servant.SpiritFormRoundsRemaining = FMath::Max(1, Rules.DefaultSpiritFormRounds);
	return EHexServantHitOutcome::EnteredSpiritForm;
}

float HexServantCore::ApplyHealing(FHexServantState& Servant, float Heal)
{
	if (Servant.bPermanentlyDead || Servant.bInSpiritForm || Servant.HP <= 0.f || !(Heal > 0.f))
	{
		return 0.f;
	}
	const float Missing = FMath::Max(0.f, Servant.MaxHP - Servant.HP);
	const float Actual = FMath::Min(Heal, Missing);
	Servant.HP += Actual;
	return Actual;
}

EHexServantRestoreOutcome HexServantCore::UseCommandSpellRestore(
	FHexServantState& Servant,
	int32& CommandSpellsRemaining,
	float HpRatio)
{
	if (Servant.bPermanentlyDead)
	{
		return EHexServantRestoreOutcome::PermanentlyDead;
	}
	if (!Servant.bInSpiritForm)
	{
		return EHexServantRestoreOutcome::NotInSpiritForm;
	}
	if (CommandSpellsRemaining <= 0)
	{
		return EHexServantRestoreOutcome::NoCommandSpellLeft;
	}

	--CommandSpellsRemaining;
	Servant.bInSpiritForm = false;
	Servant.SpiritFormRoundsRemaining = 0;
	const float Ratio = FMath::Clamp(HpRatio, 0.f, 1.f);
	Servant.HP = FMath::Max(1.f, Servant.MaxHP * Ratio);
	return EHexServantRestoreOutcome::Restored;
}

EHexServantRoundOutcome HexServantCore::AdvanceRound(FHexServantState& Servant, const FHexServantRules& Rules)
{
	if (Servant.bPermanentlyDead)
	{
		return EHexServantRoundOutcome::None;
	}

	EHexServantRoundOutcome Outcome = EHexServantRoundOutcome::None;

	if (Servant.bInSpiritForm)
	{
		if (Servant.SpiritFormRoundsRemaining > 0)
		{
			--Servant.SpiritFormRoundsRemaining;
		}

		if (Servant.SpiritFormRoundsRemaining > 0)
		{
			Outcome = EHexServantRoundOutcome::SpiritFormTicked;
		}
		else if (Rules.bAutoRecoverWhenSpiritRoundsExpire)
		{
			Servant.bInSpiritForm = false;
			const float Ratio = FMath::Clamp(Rules.AutoRecoverHpRatio, 0.f, 1.f);
			Servant.HP = FMath::Max(1.f, Servant.MaxHP * Ratio);
			Outcome = EHexServantRoundOutcome::Recovered;
		}
		else
		{
			// 回合数走完但仍保持灵体化；是否恢复交给上层（令咒/规则）决定。
			Outcome = EHexServantRoundOutcome::SpiritFormExpired;
		}
	}

	if (Servant.MasterPlayerId == 0 && Servant.UnownedRoundsRemaining > 0)
	{
		--Servant.UnownedRoundsRemaining;
	}

	return Outcome;
}

void HexServantCore::ApplyMasterDeath(FHexServantState& Servant, float MasterCharmAtDeath, const FHexServantRules& Rules)
{
	Servant.MasterPlayerId = 0;
	// 无主从者夺取判定使用上一任御主阵亡时的魅力。
	Servant.LastMasterCharmAtDeath = ClampCharm(MasterCharmAtDeath);
	Servant.Loyalty = ClampLoyalty(Servant.Loyalty * FMath::Clamp(Rules.UnownedLoyaltyMultiplier, 0.f, 1.f));
	Servant.UnownedRoundsRemaining = FMath::Max(0, Rules.DefaultUnownedRounds);
}

void HexServantCore::ApplyLoyaltyChange(FHexServantState& Servant, float Delta)
{
	Servant.Loyalty = ClampLoyalty(Servant.Loyalty + Delta);
}

float HexServantCore::GetSideHighestCharm(
	int32 PlayerId,
	const TMap<int32, float>& CharmByPlayer,
	const TArray<FHexAlliance>& Alliances)
{
	float Best = 0.f;
	bool bFound = false;

	auto Consider = [&Best, &bFound, &CharmByPlayer](int32 InPlayerId)
	{
		if (const float* Charm = CharmByPlayer.Find(InPlayerId))
		{
			if (!bFound || *Charm > Best)
			{
				Best = *Charm;
			}
			bFound = true;
		}
	};

	Consider(PlayerId);

	// 结盟共享视野、结盟取最高魅力：包含该玩家的所有联盟成员都参与取最高。
	for (const FHexAlliance& Alliance : Alliances)
	{
		if (Alliance.Members.Contains(PlayerId))
		{
			for (int32 Member : Alliance.Members)
			{
				Consider(Member);
			}
		}
	}

	return bFound ? ClampCharm(Best) : 0.f;
}

float HexServantCore::GetSeizureAttackScore(float Charm, float Loyalty)
{
	return ClampCharm(Charm) * (100.f - ClampLoyalty(Loyalty));
}

float HexServantCore::GetSeizureDefenseScore(float Charm, float Loyalty)
{
	return ClampCharm(Charm) * ClampLoyalty(Loyalty);
}

FHexSeizureEvaluation HexServantCore::EvaluateSeizure(
	int32 SeizerPlayerId,
	int32 TargetOwnerPlayerId,
	float Loyalty,
	float LastMasterCharmAtDeath,
	const TMap<int32, float>& CharmByPlayer,
	const TArray<FHexAlliance>& Alliances,
	const FHexSeizureRules& Rules)
{
	FHexSeizureEvaluation Evaluation;
	Evaluation.SeizerPlayerId = SeizerPlayerId;
	Evaluation.TargetOwnerPlayerId = TargetOwnerPlayerId;
	Evaluation.Loyalty = ClampLoyalty(Loyalty);

	Evaluation.SeizerCharm = GetSideHighestCharm(SeizerPlayerId, CharmByPlayer, Alliances);
	// 无主从者：对方“最高魅力”取上一任御主阵亡时的魅力。
	Evaluation.DefenderCharm = TargetOwnerPlayerId == 0
		? ClampCharm(LastMasterCharmAtDeath)
		: GetSideHighestCharm(TargetOwnerPlayerId, CharmByPlayer, Alliances);

	Evaluation.AttackScore = Evaluation.SeizerCharm * (100.f - Evaluation.Loyalty);
	Evaluation.DefenseScore = Evaluation.DefenderCharm * Evaluation.Loyalty;
	Evaluation.Margin = Evaluation.AttackScore - Evaluation.DefenseScore;
	Evaluation.bWouldSucceed = Evaluation.AttackScore > Evaluation.DefenseScore;

	if (Rules.bUseProbabilisticChance)
	{
		const float MinChance = FMath::Clamp(Rules.MinChance, 0.f, 1.f);
		const float MaxChance = FMath::Clamp(Rules.MaxChance, 0.f, 1.f);
		const float Low = FMath::Min(MinChance, MaxChance);
		const float High = FMath::Max(MinChance, MaxChance);
		// (得分差 / 总得分) ∈ [-1, 1]，线性映射到概率；具体权重是占位参数。
		const float Total = Evaluation.AttackScore + Evaluation.DefenseScore;
		const float Ratio = Total > 0.f ? Evaluation.Margin / Total : 0.f;
		Evaluation.SuccessChance = FMath::Clamp(
			Rules.ChanceBase + Ratio * Rules.ChanceSlope, Low, High);
	}
	else
	{
		// 设计框架：我方分数更高则成功；概率接口给出 0/1。
		Evaluation.SuccessChance = Evaluation.bWouldSucceed ? 1.f : 0.f;
	}

	return Evaluation;
}

bool HexServantCore::RollSeizure(const FHexSeizureEvaluation& Evaluation, FRandomStream& Stream)
{
	if (Evaluation.SuccessChance <= 0.f)
	{
		return false;
	}
	if (Evaluation.SuccessChance >= 1.f)
	{
		return true;
	}
	return Stream.FRand() < Evaluation.SuccessChance;
}
