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
		int32 PickTarget(int32 ActorIndex) const;
		int32 FindUnitIndex(int32 UnitId) const;

		double GetEffectiveVision(const FHexCombatUnit& Attacker, const FHexCombatUnit& Target) const;
		double GetEffectiveRange(const FHexCombatUnit& Attacker, const FHexCombatUnit& Target) const;

		void DealDamage(int32 SourceIndex, int32 TargetIndex, float Amount, float EventTime);
		void HealUnit(int32 SourceIndex, int32 TargetIndex, float Amount, float EventTime);
		void DownUnit(int32 SourceIndex, int32 TargetIndex, float EventTime);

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
	};

	void FHexBattleSimulation::Initialize()
	{
		const int32 Num = Units.Num();
		States.Init(EHexCombatEndState::Alive, Num);
		Cooldowns.Init(0.f, Num);
		UnitResults.Init(FHexCombatUnitResult(), Num);

		PreferredByPlayer.Reset();
		for (const FHexCombatSideCommand& Command : Commands)
		{
			if (Command.PlayerId != 0 && Command.PreferredEnemyPlayerId > 0 && !PreferredByPlayer.Contains(Command.PlayerId))
			{
				PreferredByPlayer.Add(Command.PlayerId, Command.PreferredEnemyPlayerId);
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
		if (Actor.FactionId == Target.FactionId)
		{
			return false;
		}
		if (Target.HP <= 0.f || Target.bHiddenFromEnemies)
		{
			return false;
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
		if (Actor.FactionId == Target.FactionId || Target.HP <= 0.f || Target.bHiddenFromEnemies)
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

	int32 FHexBattleSimulation::PickTarget(int32 ActorIndex) const
	{
		const FHexCombatUnit& Actor = Units[ActorIndex];
		const bool bActorIsServant = Actor.Kind == EHexCombatUnitKind::Servant;

		int32 PreferredEnemy = 0;
		if (const int32* Found = PreferredByPlayer.Find(Actor.OwnerPlayerId))
		{
			PreferredEnemy = *Found;
		}

		int32 BestIndex = INDEX_NONE;
		int32 BestFactionTier = 2;
		int32 BestKindTier = 2;
		double BestDistance = 0.0;

		for (int32 TargetIndex = 0; TargetIndex < Units.Num(); ++TargetIndex)
		{
			if (!IsAutoTargetable(ActorIndex, TargetIndex))
			{
				continue;
			}
			const FHexCombatUnit& Target = Units[TargetIndex];
			const double Distance = FVector2D::Distance(Actor.Position, Target.Position);
			if (Distance > GetEffectiveVision(Actor, Target) + CombatEpsilon)
			{
				continue;
			}

			// 第一优先：玩家指定的优先敌方玩家。
			const int32 FactionTier = (PreferredEnemy > 0 && Target.OwnerPlayerId == PreferredEnemy) ? 0 : 1;
			// 第二优先：棋子类型。从者先打从者，非从者先打非从者。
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

		const float Actual = FMath::Min(Amount, Target.HP);
		Target.HP = FMath::Max(0.f, Target.HP - Actual);
		UnitResults[TargetIndex].DamageTaken += Actual;
		if (SourceIndex >= 0 && SourceIndex < Units.Num())
		{
			UnitResults[SourceIndex].DamageDealt += Actual;
		}

		AddEvent(EHexCombatEventType::Damage, EventTime, SourceIndex, TargetIndex, Actual);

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
			Cooldowns[ActorIndex] = Settings.AttackIntervalSeconds;
			++UnitResults[ActorIndex].Attacks;
			AddEvent(EHexCombatEventType::Attack, EventTime, ActorIndex, TargetIndex);
			DealDamage(ActorIndex, TargetIndex, Actor.ATK, EventTime);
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

			Time += Dt;
			++TickCount;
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
