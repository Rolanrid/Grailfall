#include "HexCombatBattle.h"
#include "Math/RandomStream.h"

namespace
{
	constexpr double CombatEpsilon = 1.e-6;
	constexpr double RangeTolerance = 0.01;

	FHexCombatSettings NormalizeSettings(const FHexCombatSettings& In)
	{
		FHexCombatSettings S = In;
		if (!(S.TimeLimitSeconds > 0.f))
		{
			S.TimeLimitSeconds = 20.f;
		}
		S.FixedTimeStepSeconds = FMath::Clamp(
			S.FixedTimeStepSeconds > 0.f ? S.FixedTimeStepSeconds : 0.05f, 0.001f, 0.25f);
		S.AttackIntervalSeconds = FMath::Clamp(
			S.AttackIntervalSeconds > 0.f ? S.AttackIntervalSeconds : 1.f, 0.01f, 60.f);
		S.HeightRangePenaltyPerLevel = FMath::Clamp(S.HeightRangePenaltyPerLevel, 0.f, 0.95f);
		S.HeightVisionPenaltyPerLevelCells = FMath::Max(0.f, S.HeightVisionPenaltyPerLevelCells);
		if (!(S.CellSize > 0.f))
		{
			S.CellSize = 180.f;
		}
		return S;
	}

	/** 单场战斗的模拟上下文。不暴露到模块外。 */
	class FHexBattleSimulation
	{
	public:
		FHexBattleSimulation(const FHexCombatInput& InInput, FHexCombatResult& InOutResult)
			: Result(InOutResult)
			, Stream(InInput.RandomSeed)
		{
			InputSeed = InInput.RandomSeed;
			Settings = NormalizeSettings(InInput.Settings);
			Units = InInput.Units;
			Commands = InInput.Commands;
		}

		void Run();

	private:
		void Initialize();
		void ApplyMasterActions();
		void StepCombatant(int32 ActorIndex, float Dt, float EventTime);
		void Finalize();

		bool CanAct(int32 UnitIndex) const;
		bool IsAutoTargetable(int32 ActorIndex, int32 TargetIndex) const;
		bool IsEffectTargetValid(int32 ActorIndex, int32 TargetIndex) const;
		bool IsHealTargetValid(int32 ActorIndex, int32 TargetIndex) const;
		bool IsVisibleToActor(int32 ActorIndex, int32 TargetIndex) const;
		int32 PickTarget(int32 ActorIndex);
		EHexCombatTargetPriority GetPriorityForActor(int32 ActorIndex) const;
		int32 FindUnitIndex(int32 UnitId) const;

		double GetEffectiveVision(const FHexCombatUnit& Attacker, const FHexCombatUnit& Target) const;
		double GetEffectiveRange(const FHexCombatUnit& Attacker, const FHexCombatUnit& Target) const;

		void DealDamage(int32 SourceIndex, int32 TargetIndex, float Amount, float EventTime);
		void HealUnit(int32 SourceIndex, int32 TargetIndex, float Amount, float EventTime);
		void DownUnit(int32 SourceIndex, int32 TargetIndex, float EventTime);
		void ApplyOnHitStack(int32 SourceIndex, int32 TargetIndex);
		int32 FindNearestEnemyInRange(int32 UnitIndex, float RangeCells) const;

		void AddEvent(
			EHexCombatEventType Type,
			float EventTime,
			int32 ActorIndex = INDEX_NONE,
			int32 TargetIndex = INDEX_NONE,
			float Value = 0.f,
			EHexCombatEndState EndState = EHexCombatEndState::Alive,
			FName SkillId = NAME_None,
			bool bApplied = true);

		FHexCombatResult& Result;
		FRandomStream Stream;
		int32 InputSeed = 0;

		FHexCombatSettings Settings;
		TArray<FHexCombatUnit> Units;
		TArray<FHexCombatSideCommand> Commands;
		TArray<EHexCombatEndState> States;
		TArray<float> Cooldowns;
		TArray<FHexCombatUnitResult> UnitResults;
		TMap<int32, int32> PreferredByPlayer;
		TMap<int32, int32> PriorityByPlayer;
		TArray<int32> CurrentTargets;
		TArray<uint8> FirstAttackUsed;
		TArray<uint8> FirstHitUsed;
		TArray<uint8> Frozen;
		TArray<uint8> LethalImmuneUsed;
		TArray<int32> OnHitStacks;
		TArray<float> OnHitStackValue;
	};

	void FHexBattleSimulation::Initialize()
	{
		const int32 Num = Units.Num();
		States.Init(EHexCombatEndState::Alive, Num);
		Cooldowns.Init(0.f, Num);
		UnitResults.Init(FHexCombatUnitResult(), Num);
		CurrentTargets.Init(INDEX_NONE, Num);
		FirstAttackUsed.Init(0, Num);
		FirstHitUsed.Init(0, Num);
		Frozen.Init(0, Num);
		LethalImmuneUsed.Init(0, Num);
		OnHitStacks.Init(0, Num);
		OnHitStackValue.Init(0.f, Num);

		PreferredByPlayer.Reset();
		PriorityByPlayer.Reset();
		for (const FHexCombatSideCommand& Command : Commands)
		{
			if (Command.PlayerId != 0 && Command.PreferredEnemyPlayerId > 0 && !PreferredByPlayer.Contains(Command.PlayerId))
			{
				PreferredByPlayer.Add(Command.PlayerId, Command.PreferredEnemyPlayerId);
			}
			if (Command.PlayerId != 0 && !PriorityByPlayer.Contains(Command.PlayerId))
			{
				PriorityByPlayer.Add(Command.PlayerId, static_cast<int32>(Command.TargetPriority));
			}
		}

		for (int32 i = 0; i < Num; ++i)
		{
			FHexCombatUnit& Unit = Units[i];
			FHexCombatUnitResult& UnitResult = UnitResults[i];

			if (Unit.FactionId == 0)
			{
				Unit.FactionId = Unit.OwnerPlayerId;
			}
			Unit.HP = FMath::Max(0.f, Unit.HP);

			UnitResult.UnitId = Unit.UnitId;
			UnitResult.OwnerPlayerId = Unit.OwnerPlayerId;
			UnitResult.FactionId = Unit.FactionId;
			UnitResult.Kind = Unit.Kind;
			UnitResult.StartPosition = Unit.Position;
			UnitResult.LastBattlePosition = Unit.Position;
			UnitResult.FinalPosition = Unit.Position;
			UnitResult.MaxHP = Unit.MaxHP;
			UnitResult.bWasInSpiritFormOnEntry = Unit.bInSpiritForm;

			if (Unit.Kind == EHexCombatUnitKind::Servant)
			{
				if (Unit.bInSpiritForm)
				{
					// 灵体化从者在战斗内按 1 点“灵体耐久”处理：受到 1 点伤害即永久死亡。
					Unit.HP = 1.f;
					States[i] = EHexCombatEndState::SpiritForm;
				}
				else if (Unit.HP <= 0.f)
				{
					// 入场快照里 HP 已经为 0 的从者：按已败北处理，不行动、不自动索敌。
					Unit.HP = 0.f;
					Unit.bInSpiritForm = true;
					States[i] = EHexCombatEndState::SpiritForm;
				}
				else
				{
					States[i] = EHexCombatEndState::Alive;
				}
			}
			else
			{
				// 御主 / 常规弈子没有灵体化状态。
				Unit.bInSpiritForm = false;
				if (Unit.HP <= 0.f)
				{
					Unit.HP = 0.f;
					States[i] = EHexCombatEndState::Dead;
				}
				else
				{
					States[i] = EHexCombatEndState::Alive;
				}
			}

			UnitResult.RemainingHP = Unit.HP;
			UnitResult.EndState = States[i];
		}
	}

	int32 FHexBattleSimulation::FindUnitIndex(int32 UnitId) const
	{
		if (UnitId == INDEX_NONE)
		{
			return INDEX_NONE;
		}
		for (int32 i = 0; i < Units.Num(); ++i)
		{
			if (Units[i].UnitId == UnitId)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	bool FHexBattleSimulation::CanAct(int32 UnitIndex) const
	{
		const FHexCombatUnit& Unit = Units[UnitIndex];
		return States[UnitIndex] == EHexCombatEndState::Alive
			&& Unit.HP > 0.f
			&& !Unit.bInSpiritForm
			&& !Frozen[UnitIndex]
			&& Unit.Kind != EHexCombatUnitKind::Master;
	}

	bool FHexBattleSimulation::IsAutoTargetable(int32 ActorIndex, int32 TargetIndex) const
	{
		if (ActorIndex == TargetIndex)
		{
			return false;
		}
		const FHexCombatUnit& Actor = Units[ActorIndex];
		const FHexCombatUnit& Target = Units[TargetIndex];
		if (Frozen[TargetIndex])
		{
			return false;
		}
		if (Actor.FactionId == Target.FactionId)
		{
			return false;
		}
		if (Target.HP <= 0.f || Target.bHiddenFromEnemies)
		{
			return false;
		}
		if (Settings.bUseKnowledgeMaskForMasters && Target.Kind == EHexCombatUnitKind::Master && Target.OwnerPlayerId >= 1)
		{
			const uint32 Bit = Actor.OwnerPlayerId >= 1
				? (uint32(1) << static_cast<uint32>(FMath::Clamp(Actor.OwnerPlayerId - 1, 0, 30)))
				: (uint32(1) << 31);
			if ((Target.TargetableByMask & Bit) == 0)
			{
				return false;
			}
		}
		const EHexCombatEndState TargetState = States[TargetIndex];
		if (TargetState == EHexCombatEndState::Alive)
		{
			return true;
		}
		if (TargetState == EHexCombatEndState::SpiritForm)
		{
			return Target.Kind == EHexCombatUnitKind::Servant && Settings.bAutoTargetSpiritFormServants;
		}
		return false;
	}

	bool FHexBattleSimulation::IsEffectTargetValid(int32 ActorIndex, int32 TargetIndex) const
	{
		if (ActorIndex == TargetIndex)
		{
			return false;
		}
		const FHexCombatUnit& Actor = Units[ActorIndex];
		const FHexCombatUnit& Target = Units[TargetIndex];
		if (Actor.FactionId == Target.FactionId || Target.HP <= 0.f || Target.bHiddenFromEnemies || Frozen[TargetIndex])
		{
			return false;
		}
		// 御主技能可以显式猎杀灵体化从者（不受 bAutoTargetSpiritFormServants 限制）。
		return States[TargetIndex] == EHexCombatEndState::Alive
			|| (States[TargetIndex] == EHexCombatEndState::SpiritForm && Target.Kind == EHexCombatUnitKind::Servant);
	}

	bool FHexBattleSimulation::IsHealTargetValid(int32 ActorIndex, int32 TargetIndex) const
	{
		const FHexCombatUnit& Actor = Units[ActorIndex];
		const FHexCombatUnit& Target = Units[TargetIndex];
		return Actor.FactionId == Target.FactionId
			&& States[TargetIndex] == EHexCombatEndState::Alive
			&& Target.HP > 0.f
			&& !Target.bInSpiritForm;
	}

	double FHexBattleSimulation::GetEffectiveVision(const FHexCombatUnit& Attacker, const FHexCombatUnit& Target) const
	{
		const int32 HeightDiff = FMath::Max(0, Target.HeightLayer - Attacker.HeightLayer);
		const double Penalty = static_cast<double>(HeightDiff)
			* static_cast<double>(Settings.HeightVisionPenaltyPerLevelCells)
			* static_cast<double>(Settings.CellSize);
		return FMath::Max(0.0, static_cast<double>(Attacker.VisionRadius) - Penalty);
	}

	double FHexBattleSimulation::GetEffectiveRange(const FHexCombatUnit& Attacker, const FHexCombatUnit& Target) const
	{
		const int32 HeightDiff = FMath::Max(0, Target.HeightLayer - Attacker.HeightLayer);
		const double Factor = 1.0 - static_cast<double>(Settings.HeightRangePenaltyPerLevel);
		double Effective = static_cast<double>(Attacker.Range);
		for (int32 i = 0; i < HeightDiff; ++i)
		{
			Effective *= Factor;
		}
		return FMath::Max(0.0, Effective);
	}

	EHexCombatTargetPriority FHexBattleSimulation::GetPriorityForActor(int32 ActorIndex) const
	{
		const FHexCombatUnit& Actor = Units[ActorIndex];
		if (Settings.bRuleTargeting)
		{
			if (const int32* Found = PriorityByPlayer.Find(Actor.OwnerPlayerId))
			{
				return static_cast<EHexCombatTargetPriority>(*Found);
			}
		}
		return EHexCombatTargetPriority::Nearest;
	}

	bool FHexBattleSimulation::IsVisibleToActor(int32 ActorIndex, int32 TargetIndex) const
	{
		const FHexCombatUnit& Actor = Units[ActorIndex];
		const FHexCombatUnit& Target = Units[TargetIndex];
		if (Settings.bUseFactionVisionUnion && Actor.OwnerPlayerId > 0 && !Actor.bIsElite)
		{
			// 玩家视野并集：同阵营所有存活、未灵体化的单位都能提供视野（含御主）。
			for (int32 ObserverIndex = 0; ObserverIndex < Units.Num(); ++ObserverIndex)
			{
				const FHexCombatUnit& Observer = Units[ObserverIndex];
				if (Observer.FactionId != Actor.FactionId || States[ObserverIndex] != EHexCombatEndState::Alive
					|| Observer.HP <= 0.f || Observer.bInSpiritForm || Frozen[ObserverIndex])
				{
					continue;
				}
				const double Distance = FVector2D::Distance(Observer.Position, Target.Position);
				if (Distance <= GetEffectiveVision(Observer, Target) + CombatEpsilon)
				{
					return true;
				}
			}
			return false;
		}
		const double Distance = FVector2D::Distance(Actor.Position, Target.Position);
		return Distance <= GetEffectiveVision(Actor, Target) + CombatEpsilon;
	}

	int32 FHexBattleSimulation::PickTarget(int32 ActorIndex)
	{
		FHexCombatUnit& Actor = Units[ActorIndex];

		// 令咒·强制的优先目标：仍须可见、可战；否则回到普通索敌。
		if (Settings.bRuleTargeting && Actor.ForcedTargetUnitId != INDEX_NONE)
		{
			const int32 ForcedIndex = FindUnitIndex(Actor.ForcedTargetUnitId);
			if (ForcedIndex != INDEX_NONE && IsAutoTargetable(ActorIndex, ForcedIndex) && IsVisibleToActor(ActorIndex, ForcedIndex))
			{
				CurrentTargets[ActorIndex] = ForcedIndex;
				return ForcedIndex;
			}
		}

		// 维持目标：活着且仍在视野内就不换（死亡/消失/离开视野才重选）。
		if (Settings.bKeepTargetUntilInvalid)
		{
			const int32 Current = CurrentTargets[ActorIndex];
			if (Current != INDEX_NONE && IsAutoTargetable(ActorIndex, Current) && IsVisibleToActor(ActorIndex, Current))
			{
				return Current;
			}
			CurrentTargets[ActorIndex] = INDEX_NONE;
		}

		const bool bActorIsServant = Actor.Kind == EHexCombatUnitKind::Servant;
		const bool bActorIsElite = Actor.bIsElite;
		int32 PreferredEnemy = 0;
		if (const int32* Found = PreferredByPlayer.Find(Actor.OwnerPlayerId))
		{
			PreferredEnemy = *Found;
		}

		int32 BestIndex = INDEX_NONE;
		int32 BestFactionTier = 2;
		int32 BestKindTier = 2;
		int32 BestEliteTier = 2;
		int32 BestPreferredTier = 2;
		int32 BestTypeOrder = 9;
		double BestDistance = 0.0;
		float BestHP = 0.f;
		int32 BestSeat = 0;

		if (!Settings.bRuleTargeting)
		{
			for (int32 TargetIndex = 0; TargetIndex < Units.Num(); ++TargetIndex)
			{
				if (!IsAutoTargetable(ActorIndex, TargetIndex) || !IsVisibleToActor(ActorIndex, TargetIndex))
				{
					continue;
				}
				const FHexCombatUnit& Target = Units[TargetIndex];
				const double Distance = FVector2D::Distance(Actor.Position, Target.Position);
				// 旧行为（保持已有自检）：优先玩家、同类（从者/非从者）、距离、UnitId。
				const int32 FactionTier = (PreferredEnemy > 0 && Target.OwnerPlayerId == PreferredEnemy) ? 0 : 1;
				const bool bTargetIsServant = Target.Kind == EHexCombatUnitKind::Servant;
				const int32 KindTier = (bTargetIsServant == bActorIsServant) ? 0 : 1;

				bool bBetter = false;
				if (BestIndex == INDEX_NONE)
				{
					bBetter = true;
				}
				else if (FactionTier != BestFactionTier)
				{
					bBetter = FactionTier < BestFactionTier;
				}
				else if (KindTier != BestKindTier)
				{
					bBetter = KindTier < BestKindTier;
				}
				else if (Distance < BestDistance - CombatEpsilon)
				{
					bBetter = true;
				}
				else if (FMath::Abs(Distance - BestDistance) <= CombatEpsilon && Target.UnitId < Units[BestIndex].UnitId)
				{
					bBetter = true;
				}
				if (bBetter)
				{
					BestIndex = TargetIndex;
					BestFactionTier = FactionTier;
					BestKindTier = KindTier;
					BestDistance = Distance;
				}
			}
			CurrentTargets[ActorIndex] = BestIndex;
			return BestIndex;
		}

		// 规则索敌。
		const EHexCombatTargetPriority Priority = bActorIsElite
			? EHexCombatTargetPriority::Nearest : GetPriorityForActor(ActorIndex);

		auto IsDesiredCategory = [Priority](const FHexCombatUnit& Target) -> bool
		{
			switch (Priority)
			{
			case EHexCombatTargetPriority::ServantFirst:
				return Target.Kind == EHexCombatUnitKind::Servant;
			case EHexCombatTargetPriority::MasterFirst:
				return Target.Kind == EHexCombatUnitKind::Master;
			case EHexCombatTargetPriority::RegularFirst:
				return Target.Kind == EHexCombatUnitKind::Regular && !Target.bIsElite;
			case EHexCombatTargetPriority::EliteFirst:
				return Target.bIsElite;
			default:
				return true;
			}
		};

		bool bHasDesiredCategory = Priority == EHexCombatTargetPriority::Nearest;
		if (!bHasDesiredCategory)
		{
			for (int32 TargetIndex = 0; TargetIndex < Units.Num(); ++TargetIndex)
			{
				if (IsAutoTargetable(ActorIndex, TargetIndex) && IsVisibleToActor(ActorIndex, TargetIndex)
					&& IsDesiredCategory(Units[TargetIndex]))
				{
					bHasDesiredCategory = true;
					break;
				}
			}
		}

		for (int32 TargetIndex = 0; TargetIndex < Units.Num(); ++TargetIndex)
		{
			if (!IsAutoTargetable(ActorIndex, TargetIndex) || !IsVisibleToActor(ActorIndex, TargetIndex))
			{
				continue;
			}
			const FHexCombatUnit& Target = Units[TargetIndex];
			if (Priority != EHexCombatTargetPriority::Nearest && bHasDesiredCategory && !IsDesiredCategory(Target))
			{
				continue;
			}

			const double Distance = FVector2D::Distance(Actor.Position, Target.Position);
			const int32 PreferredTier = (PreferredEnemy > 0 && Target.OwnerPlayerId == PreferredEnemy) ? 0 : 1;
			// 规则 6.2：精英怪排在玩家单位之后（精英攻击者不会选到其他精英——同阵营）。
			const int32 EliteTier = Target.bIsElite ? 1 : 0;
			// 领主要求的棋子类型优先（从者先打从者、非从者先打非从者）；精英仍然最后。
			int32 KindTier = 0;
			if (Settings.bPreferSameClass && !bActorIsElite)
			{
				if (Target.bIsElite)
				{
					KindTier = 2;
				}
				else
				{
					const bool bTargetIsServant = Target.Kind == EHexCombatUnitKind::Servant;
					KindTier = (bTargetIsServant == bActorIsServant) ? 0 : 1;
				}
			}
			const int32 TypeOrder = Target.bIsElite ? 3
				: (Target.Kind == EHexCombatUnitKind::Servant ? 0
					: (Target.Kind == EHexCombatUnitKind::Master ? 1 : 2));
			const float TargetHP = Target.HP;
			const int32 TargetSeat = Target.OwnerPlayerId;

			bool bBetter = false;
			if (BestIndex == INDEX_NONE)
			{
				bBetter = true;
			}
			else if (PreferredTier != BestPreferredTier)
			{
				bBetter = PreferredTier < BestPreferredTier;
			}
			else if (EliteTier != BestEliteTier)
			{
				bBetter = EliteTier < BestEliteTier;
			}
			else if (KindTier != BestKindTier)
			{
				bBetter = KindTier < BestKindTier;
			}
			else if (Distance < BestDistance - CombatEpsilon)
			{
				bBetter = true;
			}
			else if (FMath::Abs(Distance - BestDistance) <= CombatEpsilon)
			{
				if (TypeOrder != BestTypeOrder)
				{
					bBetter = TypeOrder < BestTypeOrder;
				}
				else if (TargetHP < BestHP - 1.e-4f)
				{
					bBetter = true;
				}
				else if (FMath::Abs(TargetHP - BestHP) <= 1.e-4f)
				{
					if (TargetSeat != BestSeat)
					{
						bBetter = TargetSeat < BestSeat;
					}
					else if (Target.UnitId < Units[BestIndex].UnitId)
					{
						bBetter = true;
					}
				}
			}

			if (bBetter)
			{
				BestIndex = TargetIndex;
				BestFactionTier = PreferredTier;
				BestPreferredTier = PreferredTier;
				BestEliteTier = EliteTier;
				BestKindTier = KindTier;
				BestTypeOrder = TypeOrder;
				BestDistance = Distance;
				BestHP = TargetHP;
				BestSeat = TargetSeat;
			}
		}

		CurrentTargets[ActorIndex] = BestIndex;
		return BestIndex;
	}

	void FHexBattleSimulation::DealDamage(int32 SourceIndex, int32 TargetIndex, float Amount, float EventTime)
	{
		if (TargetIndex < 0 || TargetIndex >= Units.Num() || Amount <= 0.f)
		{
			return;
		}

		FHexCombatUnit& Target = Units[TargetIndex];
		if (Target.HP <= 0.f)
		{
			return;
		}

		float Actual = Amount;
		float Multiplier = 1.f;
		if (SourceIndex >= 0 && SourceIndex < Units.Num())
		{
			const FHexCombatUnit& Source = Units[SourceIndex];
			if (Target.Kind == EHexCombatUnitKind::Servant && Source.DamageVsServantBonus > 0.f)
			{
				Multiplier += Source.DamageVsServantBonus;
			}
			if (Source.FarDamageBonus > 0.f && Source.FarDamageRangeCells > 0)
			{
				const double Cell = FMath::Max(1.e-6, static_cast<double>(Settings.CellSize));
				const double DistanceCells = FVector2D::Distance(Source.Position, Target.Position) / Cell;
				if (DistanceCells + CombatEpsilon >= static_cast<double>(Source.FarDamageRangeCells))
				{
					Multiplier += Source.FarDamageBonus;
				}
			}
		}
		if (OnHitStacks[TargetIndex] > 0)
		{
			Multiplier += static_cast<float>(OnHitStacks[TargetIndex]) * OnHitStackValue[TargetIndex];
		}
		if (Multiplier != 1.f)
		{
			Actual = static_cast<float>(FMath::RoundToInt(Actual * Multiplier));
			if (Actual < 1.f)
			{
				Actual = 1.f;
			}
		}
		float Reduction = Target.DamageReduction;
		if (!FirstHitUsed[TargetIndex])
		{
			Reduction += Target.FirstHitDamageReduction;
		}
		FirstHitUsed[TargetIndex] = 1;
		if (Reduction > 0.f)
		{
			Reduction = FMath::Clamp(Reduction, 0.f, 0.80f);
			Actual = static_cast<float>(FMath::RoundToInt(Actual * (1.f - Reduction)));
			if (Actual < 1.f)
			{
				Actual = 1.f;
			}
		}

		// 护盾先于 HP 吸收。
		if (Target.Shield > 0.f)
		{
			const float Absorbed = FMath::Min(Target.Shield, Actual);
			Target.Shield -= Absorbed;
			Actual -= Absorbed;
		}
		if (Actual <= 0.f)
		{
			return;
		}

		const float HPBefore = Target.HP;
		if (Actual >= HPBefore)
		{
			// 每个三阶段第一次致命伤害：免疫、回复 ValueA 最大生命。
			if (Target.bLethalImmuneOncePerP3 && !LethalImmuneUsed[TargetIndex])
			{
				LethalImmuneUsed[TargetIndex] = 1;
				const float HealAmount = Target.MaxHP * FMath::Clamp(Target.LethalImmuneHealPercent, 0.f, 1.f);
				const float Healed = FMath::Min(HealAmount, FMath::Max(0.f, Target.MaxHP - Target.HP));
				Target.HP += Healed;
				UnitResults[TargetIndex].HealingDone += Healed;
				if (Healed > 0.f)
				{
					AddEvent(EHexCombatEventType::Heal, EventTime, TargetIndex, TargetIndex, Healed);
				}
				return;
			}
			// 每局第一次致命伤害：以 1 HP 存活（持久化标记写回 Match）。
			if (Target.bSurviveLethalOncePerGame && !Target.bSurviveLethalUsed)
			{
				Target.bSurviveLethalUsed = true;
				UnitResults[TargetIndex].bUsedSurviveLethal = true;
				Actual = FMath::Max(0.f, HPBefore - 1.f);
			}
		}
		if (Actual <= 0.f)
		{
			return;
		}

		const float HPActual = FMath::Min(Actual, Target.HP);
		Target.HP = FMath::Max(0.f, Target.HP - HPActual);
		UnitResults[TargetIndex].DamageTaken += HPActual;
		if (SourceIndex >= 0 && SourceIndex < Units.Num())
		{
			UnitResults[SourceIndex].DamageDealt += HPActual;
		}

		AddEvent(EHexCombatEventType::Damage, EventTime, SourceIndex, TargetIndex, HPActual);

		if (Target.HP <= 0.f)
		{
			DownUnit(SourceIndex, TargetIndex, EventTime);
		}
	}

	void FHexBattleSimulation::HealUnit(int32 SourceIndex, int32 TargetIndex, float Amount, float EventTime)
	{
		if (TargetIndex < 0 || TargetIndex >= Units.Num() || SourceIndex < 0 || SourceIndex >= Units.Num() || Amount <= 0.f)
		{
			return;
		}
		if (!IsHealTargetValid(SourceIndex, TargetIndex))
		{
			return;
		}

		FHexCombatUnit& Target = Units[TargetIndex];
		const float Missing = FMath::Max(0.f, Target.MaxHP - Target.HP);
		const float Actual = FMath::Min(Amount, Missing);
		if (Actual <= 0.f)
		{
			return;
		}

		Target.HP += Actual;
		UnitResults[SourceIndex].HealingDone += Actual;
		AddEvent(EHexCombatEventType::Heal, EventTime, SourceIndex, TargetIndex, Actual);
	}

	void FHexBattleSimulation::ApplyOnHitStack(int32 SourceIndex, int32 TargetIndex)
	{
		if (SourceIndex < 0 || SourceIndex >= Units.Num() || TargetIndex < 0 || TargetIndex >= Units.Num())
		{
			return;
		}
		const FHexCombatUnit& Source = Units[SourceIndex];
		if (Source.OnHitDamageTakenBonus <= 0.f || Source.OnHitMaxStacks <= 0)
		{
			return;
		}
		if (States[TargetIndex] != EHexCombatEndState::Alive || Units[TargetIndex].HP <= 0.f || Frozen[TargetIndex])
		{
			return;
		}
		if (OnHitStacks[TargetIndex] >= Source.OnHitMaxStacks)
		{
			return;
		}
		++OnHitStacks[TargetIndex];
		OnHitStackValue[TargetIndex] = Source.OnHitDamageTakenBonus;
	}

	int32 FHexBattleSimulation::FindNearestEnemyInRange(int32 UnitIndex, float RangeCells) const
	{
		if (UnitIndex < 0 || UnitIndex >= Units.Num() || RangeCells <= 0.f)
		{
			return INDEX_NONE;
		}
		const FHexCombatUnit& Self = Units[UnitIndex];
		const double MaxDistance = static_cast<double>(RangeCells) * static_cast<double>(Settings.CellSize);
		int32 BestIndex = INDEX_NONE;
		double BestDistance = 0.0;
		for (int32 i = 0; i < Units.Num(); ++i)
		{
			if (i == UnitIndex || Frozen[i] || States[i] != EHexCombatEndState::Alive || Units[i].HP <= 0.f
				|| Units[i].FactionId == Self.FactionId)
			{
				continue;
			}
			if (Units[i].Kind == EHexCombatUnitKind::Master)
			{
				const uint32 Bit = Self.OwnerPlayerId >= 1
					? (uint32(1) << static_cast<uint32>(FMath::Clamp(Self.OwnerPlayerId - 1, 0, 30)))
					: (uint32(1) << 31);
				if ((Units[i].TargetableByMask & Bit) == 0)
				{
					continue;
				}
			}
			const double Distance = FVector2D::Distance(Self.Position, Units[i].Position);
			if (Distance > MaxDistance + CombatEpsilon)
			{
				continue;
			}
			if (BestIndex == INDEX_NONE || Distance < BestDistance - CombatEpsilon
				|| (FMath::Abs(Distance - BestDistance) <= CombatEpsilon && Units[i].UnitId < Units[BestIndex].UnitId))
			{
				BestIndex = i;
				BestDistance = Distance;
			}
		}
		return BestIndex;
	}

	void FHexBattleSimulation::DownUnit(int32 SourceIndex, int32 TargetIndex, float EventTime)
	{
		FHexCombatUnit& Target = Units[TargetIndex];
		FHexCombatUnitResult& TargetResult = UnitResults[TargetIndex];

		EHexCombatEndState NewState = EHexCombatEndState::Dead;
		if (Target.Kind == EHexCombatUnitKind::Servant)
		{
			if (Target.bInSpiritForm)
			{
				// 灵体化期间再死 → 永久死亡。
				NewState = EHexCombatEndState::PermanentDeath;
				Target.bInSpiritForm = false;
			}
			else
			{
				NewState = EHexCombatEndState::SpiritForm;
				Target.bInSpiritForm = true;
				TargetResult.bEnteredSpiritFormThisBattle = true;
			}
		}
		else
		{
			NewState = EHexCombatEndState::Dead;
		}

		Target.HP = 0.f;
		States[TargetIndex] = NewState;

		if (SourceIndex >= 0 && SourceIndex < UnitResults.Num())
		{
			++UnitResults[SourceIndex].Kills;
		}

		AddEvent(EHexCombatEventType::Downed, EventTime, SourceIndex, TargetIndex, 0.f, NewState);

		// 规则 3.5 / 6.4：御主在 P3 阵亡时，其常规弈子立刻移除；实体从者变无主并惰性化
		// （这里只冻结、不判死，交由 HexMatch 在本回合结束时按当时的实体/灵体状态转化）。
		if (Target.Kind == EHexCombatUnitKind::Master && NewState == EHexCombatEndState::Dead)
		{
			for (int32 i = 0; i < Units.Num(); ++i)
			{
				if (i == TargetIndex || Units[i].OwnerPlayerId != Target.OwnerPlayerId || Units[i].Kind == EHexCombatUnitKind::Master)
				{
					continue;
				}
				Frozen[i] = 1;
				if (Units[i].Kind == EHexCombatUnitKind::Regular)
				{
					Units[i].HP = 0.f;
					States[i] = EHexCombatEndState::Dead;
				}
			}
		}

		// 击杀回血：只有击杀者本场仍存活、且不是自爆（死亡单位作源）时生效。
		if (SourceIndex >= 0 && SourceIndex < Units.Num() && SourceIndex != TargetIndex
			&& States[SourceIndex] == EHexCombatEndState::Alive && Units[SourceIndex].HP > 0.f
			&& Units[SourceIndex].HealOnKillPercent > 0.f)
		{
			HealUnit(SourceIndex, SourceIndex, Units[SourceIndex].MaxHP * Units[SourceIndex].HealOnKillPercent, EventTime);
		}

		// 阵亡爆炸：对死亡格 DeathExplodeRangeCells 内最近的敌人造成伤害（只对常规弈子）。
		if (Target.Kind == EHexCombatUnitKind::Regular && Target.DeathExplodeDamage > 0.f && Target.DeathExplodeRangeCells > 0)
		{
			const int32 NearestIndex = FindNearestEnemyInRange(TargetIndex, static_cast<float>(Target.DeathExplodeRangeCells));
			if (NearestIndex != INDEX_NONE)
			{
				// 以阵亡单位作为源：其主人仍可获得最后一击奖励/任务进度，源已死不会触发击杀回血。
				DealDamage(TargetIndex, NearestIndex, Target.DeathExplodeDamage, EventTime);
			}
		}
	}

	void FHexBattleSimulation::StepCombatant(int32 ActorIndex, float Dt, float EventTime)
	{
		if (!CanAct(ActorIndex))
		{
			return;
		}

		const int32 TargetIndex = PickTarget(ActorIndex);
		if (TargetIndex == INDEX_NONE)
		{
			return;
		}

		FHexCombatUnit& Actor = Units[ActorIndex];
		const FHexCombatUnit& Target = Units[TargetIndex];

		double Distance = FVector2D::Distance(Actor.Position, Target.Position);
		const double EffectiveRange = GetEffectiveRange(Actor, Target);

		if (Distance > EffectiveRange + RangeTolerance)
		{
			const double Speed = static_cast<double>(Actor.MoveSpeed);
			if (Speed <= 0.0)
			{
				return;
			}
			// 连续 2D 位移：沿目标方向直线靠近，最多走到射程边缘，不多走。
			const double MoveStep = FMath::Min(Speed * static_cast<double>(Dt), Distance - EffectiveRange);
			if (MoveStep > 0.0 && Distance > CombatEpsilon)
			{
				const FVector2D Delta = Target.Position - Actor.Position;
				Actor.Position += (Delta / Distance) * MoveStep;
				Distance = FVector2D::Distance(Actor.Position, Target.Position);
			}
			if (Distance > EffectiveRange + RangeTolerance)
			{
				return;
			}
		}

		if (Cooldowns[ActorIndex] <= 0.f)
		{
			const float Interval = Actor.AttackInterval > 0.f ? Actor.AttackInterval : Settings.AttackIntervalSeconds;
			Cooldowns[ActorIndex] = FMath::Clamp(Interval, 0.01f, 60.f);
			++UnitResults[ActorIndex].Attacks;
			AddEvent(EHexCombatEventType::Attack, EventTime, ActorIndex, TargetIndex);
			float AttackDamage = Actor.ATK;
			if (!FirstAttackUsed[ActorIndex] && Actor.FirstAttackMultiplier != 1.f)
			{
				AttackDamage *= Actor.FirstAttackMultiplier;
			}
			FirstAttackUsed[ActorIndex] = 1;
			DealDamage(ActorIndex, TargetIndex, AttackDamage, EventTime);
			ApplyOnHitStack(ActorIndex, TargetIndex);
		}
	}

	void FHexBattleSimulation::ApplyMasterActions()
	{
		for (const FHexCombatSideCommand& Command : Commands)
		{
			for (const FHexCombatMasterAction& Action : Command.MasterActions)
			{
				int32 MasterIndex = INDEX_NONE;
				if (Action.MasterUnitId != INDEX_NONE)
				{
					MasterIndex = FindUnitIndex(Action.MasterUnitId);
				}
				else
				{
					for (int32 i = 0; i < Units.Num(); ++i)
					{
						if (Units[i].Kind == EHexCombatUnitKind::Master
							&& Units[i].OwnerPlayerId == Command.PlayerId
							&& States[i] == EHexCombatEndState::Alive
							&& Units[i].HP > 0.f)
						{
							MasterIndex = i;
							break;
						}
					}
				}

				const int32 TargetIndex = Action.TargetUnitId == INDEX_NONE
					? MasterIndex
					: FindUnitIndex(Action.TargetUnitId);

				bool bValid = MasterIndex != INDEX_NONE
					&& Units[MasterIndex].Kind == EHexCombatUnitKind::Master
					&& States[MasterIndex] == EHexCombatEndState::Alive
					&& Units[MasterIndex].HP > 0.f;

				if (bValid && Action.Damage > 0.f)
				{
					bValid = TargetIndex != INDEX_NONE && IsEffectTargetValid(MasterIndex, TargetIndex);
				}
				if (bValid && Action.Heal > 0.f)
				{
					bValid = TargetIndex != INDEX_NONE && IsHealTargetValid(MasterIndex, TargetIndex);
				}
				// 伤害与治疗同时为正时，目标不可能既是敌方又是己方，按不合法处理。

				AddEvent(EHexCombatEventType::MasterAction, 0.f, MasterIndex, TargetIndex, 0.f,
					EHexCombatEndState::Alive, Action.SkillId, bValid);

				if (!bValid)
				{
					continue;
				}

				if (Action.Damage > 0.f)
				{
					DealDamage(MasterIndex, TargetIndex, Action.Damage, 0.f);
				}
				if (Action.Heal > 0.f && TargetIndex != INDEX_NONE && States[TargetIndex] == EHexCombatEndState::Alive)
				{
					HealUnit(MasterIndex, TargetIndex, Action.Heal, 0.f);
				}
			}
		}
	}

	void FHexBattleSimulation::AddEvent(
		EHexCombatEventType Type,
		float EventTime,
		int32 ActorIndex,
		int32 TargetIndex,
		float Value,
		EHexCombatEndState EndState,
		FName SkillId,
		bool bApplied)
	{
		if (!Settings.bRecordEvents)
		{
			return;
		}

		FHexCombatEvent Event;
		Event.Time = EventTime;
		Event.Type = Type;
		Event.EndState = EndState;
		Event.Value = Value;
		Event.SkillId = SkillId;
		Event.bApplied = bApplied;

		if (ActorIndex >= 0 && ActorIndex < Units.Num())
		{
			Event.ActorUnitId = Units[ActorIndex].UnitId;
		}
		if (TargetIndex >= 0 && TargetIndex < Units.Num())
		{
			Event.TargetUnitId = Units[TargetIndex].UnitId;
			Event.Position = Units[TargetIndex].Position;
		}

		Result.Events.Add(Event);
	}

	void FHexBattleSimulation::Finalize()
	{
		for (int32 i = 0; i < Units.Num(); ++i)
		{
			FHexCombatUnitResult& UnitResult = UnitResults[i];
			UnitResult.RemainingHP = Units[i].HP;
			UnitResult.EndState = States[i];
			UnitResult.LastBattlePosition = Units[i].Position;
			UnitResult.bReturnedToOrigin = States[i] == EHexCombatEndState::Alive
				|| States[i] == EHexCombatEndState::SpiritForm;
			UnitResult.FinalPosition = UnitResult.bReturnedToOrigin ? UnitResult.StartPosition : UnitResult.LastBattlePosition;
		}

		Result.Units = UnitResults;

		Result.Players.Reset();
		for (const FHexCombatUnitResult& UnitResult : UnitResults)
		{
			int32 StatIndex = INDEX_NONE;
			for (int32 i = 0; i < Result.Players.Num(); ++i)
			{
				if (Result.Players[i].PlayerId == UnitResult.OwnerPlayerId)
				{
					StatIndex = i;
					break;
				}
			}
			if (StatIndex == INDEX_NONE)
			{
				FHexCombatPlayerStats NewStats;
				NewStats.PlayerId = UnitResult.OwnerPlayerId;
				StatIndex = Result.Players.Add(NewStats);
			}

			FHexCombatPlayerStats& Stats = Result.Players[StatIndex];
			Stats.DamageDealt += UnitResult.DamageDealt;
			Stats.DamageTaken += UnitResult.DamageTaken;
			Stats.HealingDone += UnitResult.HealingDone;
			Stats.Kills += UnitResult.Kills;

			if (UnitResult.EndState == EHexCombatEndState::Dead || UnitResult.EndState == EHexCombatEndState::PermanentDeath)
			{
				++Stats.UnitsDead;
			}
			else if (UnitResult.EndState == EHexCombatEndState::SpiritForm)
			{
				++Stats.UnitsSpiritForm;
			}
			else
			{
				++Stats.UnitsAlive;
			}
		}
	}

	void FHexBattleSimulation::Run()
	{
		Initialize();

		Result.RandomSeed = InputSeed;
		Result.TimeLimitSeconds = Settings.TimeLimitSeconds;
		Result.ElapsedSeconds = 0.f;
		Result.TickCount = 0;

		AddEvent(EHexCombatEventType::BattleStart, 0.f);

		// 御主只按二阶段命令施放技能，在战斗开始时各结算一次。
		ApplyMasterActions();

		float Time = 0.f;
		int32 TickCount = 0;
		TArray<int32> Order;
		Order.Reserve(Units.Num());

		while (Time < Settings.TimeLimitSeconds - 1.e-6f)
		{
			const float Dt = FMath::Min(Settings.FixedTimeStepSeconds, Settings.TimeLimitSeconds - Time);
			if (Dt <= 0.f)
			{
				break;
			}

			for (int32 i = 0; i < Units.Num(); ++i)
			{
				Cooldowns[i] = FMath::Max(0.f, Cooldowns[i] - Dt);
			}

			Order.Reset();
			for (int32 i = 0; i < Units.Num(); ++i)
			{
				if (CanAct(i))
				{
					Order.Add(i);
				}
			}

			if (Settings.bShuffleActivationOrder)
			{
				// 用可复现种子打乱每步行动顺序，避免固定顺序占便宜。
				for (int32 i = Order.Num() - 1; i > 0; --i)
				{
					const int32 j = Stream.RandRange(0, i);
					if (i != j)
					{
						Order.Swap(i, j);
					}
				}
			}

			const float EventTime = Time + Dt;
			for (int32 OrderIndex = 0; OrderIndex < Order.Num(); ++OrderIndex)
			{
				const int32 UnitIndex = Order[OrderIndex];
				if (CanAct(UnitIndex))
				{
					StepCombatant(UnitIndex, Dt, EventTime);
				}
			}

			bool bEndEarly = false;
			if (Settings.bEndWhenOneSideRemains)
			{
				TSet<int32> SurvivingFactions;
				TSet<int32> ActorFactions;
				TSet<int32> ActorOwners;
				for (int32 i = 0; i < Units.Num(); ++i)
				{
					if (States[i] == EHexCombatEndState::Alive && Units[i].HP > 0.f && !Frozen[i])
					{
						SurvivingFactions.Add(Units[i].FactionId);
						if (Units[i].Kind != EHexCombatUnitKind::Master && !Units[i].bInSpiritForm)
						{
							ActorFactions.Add(Units[i].FactionId);
							ActorOwners.Add(Units[i].OwnerPlayerId);
						}
					}
				}
				if (SurvivingFactions.Num() <= 1)
				{
					bEndEarly = true;
				}
				else if (ActorFactions.Num() == 0)
				{
					// 场上没有可行动的非御主单位（御主不普攻/不移动）。
					bEndEarly = true;
				}
				else if (ActorFactions.Num() == 1)
				{
					// 只剩一方能行动：只有当别方还有“会被该方索敌”的存活御主时才继续。
					// 暗棋御主（知悉位图为空）不可选中，不会再产生任何战斗，直接结束。
					bool bHasTargetableEnemyMaster = false;
					for (int32 i = 0; i < Units.Num(); ++i)
					{
						const FHexCombatUnit& Candidate = Units[i];
						if (Candidate.Kind != EHexCombatUnitKind::Master || States[i] != EHexCombatEndState::Alive
							|| Candidate.HP <= 0.f || Frozen[i] || Candidate.bHiddenFromEnemies
							|| ActorFactions.Contains(Candidate.FactionId))
						{
							continue;
						}
						for (int32 Owner : ActorOwners)
						{
							const uint32 Bit = Owner >= 1
								? (uint32(1) << static_cast<uint32>(FMath::Clamp(Owner - 1, 0, 30)))
								: (uint32(1) << 31);
							if ((Candidate.TargetableByMask & Bit) != 0)
							{
								bHasTargetableEnemyMaster = true;
								break;
							}
						}
						if (bHasTargetableEnemyMaster)
						{
							break;
						}
					}
					bEndEarly = !bHasTargetableEnemyMaster;
				}
			}

			Time += Dt;
			++TickCount;
			if (bEndEarly)
			{
				break;
			}
		}

		Result.ElapsedSeconds = FMath::Min(Time, Settings.TimeLimitSeconds);
		Result.TickCount = TickCount;

		AddEvent(EHexCombatEventType::BattleEnd, Result.ElapsedSeconds);

		Finalize();
	}
}

namespace HexCombat
{
	FHexCombatResult ExecuteBattle(const FHexCombatInput& Input)
	{
		FHexCombatResult Result;
		FHexBattleSimulation Simulation(Input, Result);
		Simulation.Run();
		return Result;
	}

	FHexCombatResult ExecuteBattle(
		const TArray<FHexCombatUnit>& Units,
		const TArray<FHexCombatSideCommand>& Commands,
		const FHexCombatSettings& Settings,
		int32 RandomSeed)
	{
		FHexCombatInput Input;
		Input.Units = Units;
		Input.Commands = Commands;
		Input.Settings = Settings;
		Input.RandomSeed = RandomSeed;
		return ExecuteBattle(Input);
	}

	FHexCombatResult ExecuteBattle(
		const TArray<FHexCombatUnit>& Units,
		const FHexCombatSettings& Settings,
		int32 RandomSeed)
	{
		const TArray<FHexCombatSideCommand> NoCommands;
		return ExecuteBattle(Units, NoCommands, Settings, RandomSeed);
	}
}
