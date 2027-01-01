#include "HexMatch.h"

namespace
{
	/** 从者任务进度（定义在文件后部；此处的资源/事件/战斗结算会提前调用它）。 */
	void AddQuestProgress(FHexMatch& M, int32 Seat, EHexQuestTracker Tracker, float Amount);
	/** 三阶段开始的被动护盾/任务光环；在 P2→P3 时执行一次。 */
	void ApplyP3StartPassives(FHexMatch& M);
	/** 立即模拟三阶段战斗（不写回对局状态）；之后由 ApplyCombatResultNow 在 P3 结束时写回。 */
	bool SimulateCombatForRound(FHexMatch& M);
	/** 把已模拟的三阶段结果写回对局状态（只写一次）。 */
	void ApplyCombatResultNow(FHexMatch& M);

	/** 内容效果的目标引用（CommandSpellForce 在解释器定义之前就要用它校验优先目标）。 */
	struct FEffectTargetRef
	{
		EHexMatchEntityKind Kind = EHexMatchEntityKind::None;
		int32 Uid = INDEX_NONE;
		int32 OwnerSeat = 0;
		FHexCoord Coord;
		float HP = 0.f;
		bool bSpirit = false;
	};
	bool IsEffectTargetAllowed(const FHexMatch& M, int32 SourceSeat, int32 TargetUid, bool bAllowSpirit,
		FEffectTargetRef& OutTarget);
}

// =============================================================================
// 对局引擎实现（v2：技能/任务/特殊魔法/令咒强制 + P3 规则索敌）
// 设计取舍：以规则细则 §1.4 的回合顺序为骨架；内容表/地图计划先接通，效果只实现一部分。
// 详细的已实现/未实现清单见 Doc/对局引擎.md。
// =============================================================================

namespace
{
	// -------------------------------------------------------------------------
	// 基础工具
	// -------------------------------------------------------------------------
	const TCHAR* const AugStreetLamp = TEXT("Aug_StreetLamp");
	const TCHAR* const AugHexCorridor = TEXT("Aug_HexCorridor");
	const TCHAR* const AugIronWall = TEXT("Aug_IronWall");
	const TCHAR* const AugZeal = TEXT("Aug_Zeal");
	const TCHAR* const AugManaReflux = TEXT("Aug_ManaReflux");
	const TCHAR* const AugRelicResonance = TEXT("Aug_RelicResonance");
	const TCHAR* const AugGrailScholar = TEXT("Aug_GrailScholar");
	const TCHAR* const AugHoundNose = TEXT("Aug_HoundNose");


	int32 RoundHalfUp(float Value)
	{
		return FMath::FloorToInt(Value + 0.5f);
	}

	int32 ShareByCount(int32 Pool, int32 Count)
	{
		if (Pool <= 0 || Count <= 0)
		{
			return 0;
		}
		return FMath::FloorToInt(static_cast<float>(Pool) / static_cast<float>(Count) + 0.5f);
	}

	int32 TileIndexAt(const FHexMatch& M, const FHexCoord& Coord)
	{
		const int32* Found = M.MapData.CoordToTileIndex.Find(Coord);
		return Found ? *Found : INDEX_NONE;
	}

	const FHexTile* FindTile(const FHexMatch& M, const FHexCoord& Coord)
	{
		const int32 Index = TileIndexAt(M, Coord);
		return M.MapData.Tiles.IsValidIndex(Index) ? &M.MapData.Tiles[Index] : nullptr;
	}

	FHexTile* FindTileMutable(FHexMatch& M, const FHexCoord& Coord)
	{
		const int32 Index = TileIndexAt(M, Coord);
		return M.MapData.Tiles.IsValidIndex(Index) ? &M.MapData.Tiles[Index] : nullptr;
	}

	const FHexRegion* FindRegionAt(const FHexMatch& M, const FHexCoord& Coord)
	{
		const FHexTile* Tile = FindTile(M, Coord);
		return (Tile && M.MapData.Regions.IsValidIndex(Tile->RegionId)) ? &M.MapData.Regions[Tile->RegionId] : nullptr;
	}

	int32 HeightAt(const FHexMatch& M, const FHexCoord& Coord)
	{
		if (!M.Rules.bEnableTerrainHeight)
		{
			return 0;
		}
		const FHexTile* Tile = FindTile(M, Coord);
		return Tile ? Tile->Height : 0;
	}

	const FHexRegionDef* ContentRegionDefForType(EHexRegionType Type)
	{
		// 内容表区域顺序 = EHexRegionType 顺序（Downtown, Commercial, Campus, Park, Harbor, OldTown, Subway, Grail）。
		const TArray<FHexRegionDef>& Defs = HexContent::GetAllRegions();
		const int32 Index = static_cast<int32>(Type);
		return Defs.IsValidIndex(Index) ? &Defs[Index] : nullptr;
	}

	/** 单位在给定格时的 P1 移动力（规则 8.1：市中心 +1；圣杯恢复/令咒恢复也用它重算）。 */
	int32 GetUnitP1MoveBudget(const FHexMatch& M, const FHexCoord& Coord, int32 BaseMove)
	{
		int32 Bonus = 0;
		if (M.Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = FindRegionAt(M, Coord);
			const FHexRegionDef* Def = Region ? ContentRegionDefForType(Region->Type) : nullptr;
			if (Def && Def->Bonus == EHexRegionBonus::UnitMovePlus)
			{
				Bonus = Def->BonusValue1;
			}
		}
		return FMath::Max(0, BaseMove + Bonus);
	}

	bool IsGrailRegion(const FHexMatch& M, const FHexCoord& Coord)
	{
		const FHexRegion* Region = FindRegionAt(M, Coord);
		return Region && Region->Type == EHexRegionType::Grail;
	}

	bool IsGrailCell(const FHexMatch& M, const FHexCoord& Coord)
	{
		const int32 GrailIndex = M.MapData.GrailTileIndex;
		if (M.MapData.Tiles.IsValidIndex(GrailIndex) && M.MapData.Tiles[GrailIndex].Kind == EHexTileKind::Grail)
		{
			return M.MapData.Tiles[GrailIndex].Coord == Coord;
		}
		return false;
	}

	bool HasAugment(const FHexMatchPlayer& P, const TCHAR* Id)
	{
		return P.Augments.Contains(FName(Id));
	}

	bool PlayerKnowsSeat(const FHexMatchPlayer& P, int32 Seat)
	{
		return P.KnownMaster.IsValidIndex(Seat) && P.KnownMaster[Seat] != 0;
	}

	const FName& MasterBaseId()
	{
		static const FName Id(TEXT("master.base"));
		return Id;
	}

	int32 FindEliteIndexAt(const FHexMatch& M, const FHexCoord& Coord)
	{
		for (int32 i = 0; i < M.Elites.Num(); ++i)
		{
			if (M.Elites[i].bAlive && M.Elites[i].Coord == Coord)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	bool IsBlockedForPath(const FHexMatch& M, const FHexCoord& Coord)
	{
		return M.DestroyedCells.Contains(Coord) || FindEliteIndexAt(M, Coord) != INDEX_NONE;
	}

	/** 目标格是否可作为移动/部署/召唤终点（不含起点）。 */
	bool IsValidPlacementCell(const FHexMatch& M, const FHexCoord& Coord)
	{
		if (!FindTile(M, Coord))
		{
			return false;
		}
		if (M.DestroyedCells.Contains(Coord) || M.PreviewCells.Contains(Coord) || FindEliteIndexAt(M, Coord) != INDEX_NONE)
		{
			return false;
		}
		return true;
	}

	/** 该玩家在 Coord 是否有自己的单位（含御主、实体/灵体从者、场内部署常规弈子）。IgnoreUid 用于移动起点。 */
	bool PlayerHasUnitAt(const FHexMatch& M, int32 Seat, const FHexCoord& Coord, int32 IgnoreUid)
	{
		const FHexMatchPlayer* P = M.Players.IsValidIndex(Seat - 1) ? &M.Players[Seat - 1] : nullptr;
		if (!P || P->bEliminated)
		{
			return false;
		}
		if (!IgnoreUid && P->MasterUid == IgnoreUid)
		{
			return false;
		}
		if (P->MasterCoord == Coord && P->MasterUid != IgnoreUid)
		{
			return true;
		}
		for (const FHexMatchUnit& U : P->Units)
		{
			if (U.Uid == IgnoreUid)
			{
				continue;
			}
			if (U.bDeployed && U.Coord == Coord)
			{
				return true;
			}
		}
		if (P->bHasServant && P->Servant.Uid != IgnoreUid && P->Servant.Coord == Coord && !P->Servant.State.bPermanentlyDead)
		{
			return true;
		}
		return false;
	}

	/** 任意玩家/无主从者/精英占据该格。 */
	bool AnyEntityAt(const FHexMatch& M, const FHexCoord& Coord)
	{
		if (FindEliteIndexAt(M, Coord) != INDEX_NONE)
		{
			return true;
		}
		for (const FHexMatchPlayer& P : M.Players)
		{
			if (!P.bEliminated && P.MasterCoord == Coord)
			{
				return true;
			}
			for (const FHexMatchUnit& U : P.Units)
			{
				if (U.bDeployed && U.Coord == Coord)
				{
					return true;
				}
			}
			if (P.bHasServant && !P.Servant.State.bPermanentlyDead && P.Servant.Coord == Coord)
			{
				return true;
			}
		}
		for (const FHexMatchServant& S : M.UnownedServants)
		{
			if (!S.State.bPermanentlyDead && S.Coord == Coord)
			{
				return true;
			}
		}
		return false;
	}

	/** 玩家一方（自己 + 存活盟友）的席位；按玩家编号升序。 */
	void CollectSideSeats(const FHexMatch& M, int32 Seat, TArray<int32>& OutSeats)
	{
		OutSeats.Reset();
		if (!M.Players.IsValidIndex(Seat - 1))
		{
			return;
		}
		OutSeats.Add(Seat);
		const FHexMatchPlayer& P = M.Players[Seat - 1];
		if (!M.Rules.bEnableAlliance || P.AllianceId == 0)
		{
			return;
		}
		for (const FHexMatchAlliance& A : M.Alliances)
		{
			if (A.Id != P.AllianceId)
			{
				continue;
			}
			for (int32 Member : A.MemberSeats)
			{
				if (Member == Seat || !M.Players.IsValidIndex(Member - 1))
				{
					continue;
				}
				if (!M.Players[Member - 1].bEliminated)
				{
					OutSeats.Add(Member);
				}
			}
			break;
		}
	}

	bool IsAlliedSeat(const FHexMatch& M, int32 A, int32 B)
	{
		if (A == B)
		{
			return true;
		}
		if (!M.Rules.bEnableAlliance || !M.Players.IsValidIndex(A - 1) || !M.Players.IsValidIndex(B - 1))
		{
			return false;
		}
		const int32 Aid = M.Players[A - 1].AllianceId;
		const int32 Bid = M.Players[B - 1].AllianceId;
		return Aid != 0 && Aid == Bid;
	}

	int32 GetFactionIdForSeat(const FHexMatch& M, int32 Seat)
	{
		if (M.Rules.bEnableAlliance && M.Players.IsValidIndex(Seat - 1))
		{
			const int32 Aid = M.Players[Seat - 1].AllianceId;
			if (Aid != 0)
			{
				return 100000 + Aid;
			}
		}
		return Seat;
	}

	FVector2D HexToCombatPos(const FHexCoord& Coord)
	{
		// 把六角轴向坐标投到 2D，使 6 个邻格距离都是 1；内容表的“格”可直接作为战斗射程/视野。
		return FVector2D(static_cast<double>(Coord.Q) + 0.5 * static_cast<double>(Coord.R),
			0.5 * FMath::Sqrt(3.0) * static_cast<double>(Coord.R));
	}

	int32 EffectiveRangeCells(const FHexMatch& M, const FHexCoord& From, const FHexCoord& To, int32 BaseRange)
	{
		int32 Range = BaseRange;
		if (M.Rules.bEnableTerrainHeight)
		{
			const int32 Diff = FMath::Max(0, HeightAt(M, To) - HeightAt(M, From));
			for (int32 i = 0; i < Diff; ++i)
			{
				Range = FMath::FloorToInt(static_cast<float>(Range) * 0.9f);
			}
		}
		return FMath::Max(1, Range);
	}

	/** BFS：不走已毁灭格/精英格；目标格必须可达且步数 <= MaxSteps。OutPath 不含起点。 */
	bool FindHexPath(const FHexMatch& M, const FHexCoord& Start, const FHexCoord& Goal, int32 MaxSteps, TArray<FHexCoord>& OutPath)
	{
		OutPath.Reset();
		if (Start == Goal)
		{
			return true;
		}
		if (MaxSteps <= 0 || !FindTile(M, Goal) || IsBlockedForPath(M, Goal))
		{
			return false;
		}

		TArray<FHexCoord> Queue;
		TArray<int32> Parent;
		TArray<int32> Depth;
		Queue.Add(Start);
		Parent.Add(INDEX_NONE);
		Depth.Add(0);

		int32 Found = INDEX_NONE;
		for (int32 Head = 0; Head < Queue.Num() && Found == INDEX_NONE; ++Head)
		{
			const int32 CurDepth = Depth[Head];
			if (CurDepth >= MaxSteps)
			{
				continue;
			}
			for (int32 Dir = 0; Dir < 6; ++Dir)
			{
				const FHexCoord Next = HexMap::Neighbor(Queue[Head], Dir);
				if (!FindTile(M, Next) || IsBlockedForPath(M, Next))
				{
					continue;
				}
				if (Queue.Contains(Next))
				{
					continue;
				}
				Queue.Add(Next);
				Parent.Add(Head);
				Depth.Add(CurDepth + 1);
				if (Next == Goal)
				{
					Found = Queue.Num() - 1;
					break;
				}
			}
		}

		if (Found == INDEX_NONE)
		{
			return false;
		}

		TArray<FHexCoord> Reversed;
		for (int32 Index = Found; Index != INDEX_NONE; Index = Parent[Index])
		{
			if (Index != 0)
			{
				Reversed.Add(Queue[Index]);
			}
		}
		for (int32 i = Reversed.Num() - 1; i >= 0; --i)
		{
			OutPath.Add(Reversed[i]);
		}
		return OutPath.Num() > 0;
	}

	/** 从起点在 MaxSteps 内 BFS 可达的所有格（不含起点），跳过已毁灭/精英格。 */
	void BfsReachable(const FHexMatch& M, const FHexCoord& Start, int32 MaxSteps, TArray<FHexCoord>& OutCells, TArray<int32>& OutDepth)
	{
		OutCells.Reset();
		OutDepth.Reset();
		if (!FindTile(M, Start) || MaxSteps <= 0)
		{
			return;
		}
		TArray<FHexCoord> Queue;
		TArray<int32> Depth;
		Queue.Add(Start);
		Depth.Add(0);
		for (int32 Head = 0; Head < Queue.Num(); ++Head)
		{
			if (Depth[Head] >= MaxSteps)
			{
				continue;
			}
			for (int32 Dir = 0; Dir < 6; ++Dir)
			{
				const FHexCoord Next = HexMap::Neighbor(Queue[Head], Dir);
				if (!FindTile(M, Next) || IsBlockedForPath(M, Next) || Queue.Contains(Next))
				{
					continue;
				}
				Queue.Add(Next);
				Depth.Add(Depth[Head] + 1);
				OutCells.Add(Next);
				OutDepth.Add(Depth[Head] + 1);
			}
		}
	}

	// -------------------------------------------------------------------------
	// 联盟/知悉
	// -------------------------------------------------------------------------
	void ShareKnowledge(FHexMatch& M)
	{
		if (!M.Rules.bEnableAlliance)
		{
			return;
		}
		for (const FHexMatchAlliance& Alliance : M.Alliances)
		{
			if (Alliance.MemberSeats.Num() <= 1)
			{
				continue;
			}
			for (int32 Member : Alliance.MemberSeats)
			{
				if (!M.Players.IsValidIndex(Member - 1))
				{
					continue;
				}
				FHexMatchPlayer& P = M.Players[Member - 1];
				for (int32 Other : Alliance.MemberSeats)
				{
					if (Other != Member && P.KnownMaster.IsValidIndex(Other))
					{
						P.KnownMaster[Other] = 1;
					}
				}
				for (int32 Observer : Alliance.MemberSeats)
				{
					if (!M.Players.IsValidIndex(Observer - 1))
					{
						continue;
					}
					const FHexMatchPlayer& O = M.Players[Observer - 1];
					for (int32 Target = 1; Target < P.KnownMaster.Num() && Target < O.KnownMaster.Num(); ++Target)
					{
						if (O.KnownMaster[Target])
						{
							P.KnownMaster[Target] = 1;
						}
					}
				}
			}
		}
	}

	/** P1 移动/部署/召唤/结盟之后：敌方单位距某暗棋御主 <= 侦查半径 → 该玩家知悉。 */
	void UpdateDetection(FHexMatch& M)
	{
		if (!M.Rules.bEnableMasterReveal || !M.Rules.bEnableMasterDetection)
		{
			return;
		}
		for (FHexMatchPlayer& Observer : M.Players)
		{
			if (Observer.bEliminated || Observer.KnownMaster.Num() == 0)
			{
				continue;
			}
			int32 Radius = FMath::Max(0, M.Rules.DetectionRadius);
			if (HasAugment(Observer, AugHoundNose))
			{
				++Radius;
			}
			TArray<FHexCoord> UnitCoords;
			UnitCoords.Add(Observer.MasterCoord);
			for (const FHexMatchUnit& U : Observer.Units)
			{
				if (U.bDeployed)
				{
					UnitCoords.Add(U.Coord);
				}
			}
			if (Observer.bHasServant && !Observer.Servant.State.bInSpiritForm && !Observer.Servant.State.bPermanentlyDead)
			{
				UnitCoords.Add(Observer.Servant.Coord);
			}
			for (const FHexMatchPlayer& Target : M.Players)
			{
				if (Target.bEliminated || Target.Seat == Observer.Seat)
				{
					continue;
				}
				if (Observer.KnownMaster.IsValidIndex(Target.Seat) && Observer.KnownMaster[Target.Seat])
				{
					continue;
				}
				for (const FHexCoord& UnitCoord : UnitCoords)
				{
					if (HexMap::Distance(UnitCoord, Target.MasterCoord) <= Radius)
					{
						Observer.KnownMaster[Target.Seat] = 1;
						M.Log(FString::Printf(TEXT("座位%d 侦查到座位%d的御主"), Observer.Seat, Target.Seat));
						break;
					}
				}
			}
		}
		ShareKnowledge(M);
	}

	// -------------------------------------------------------------------------
	// 毁灭预告/空投/圣杯的格选择
	// -------------------------------------------------------------------------
	bool IsSafeDestructionCell(const FHexMatch& M, const FHexCoord& Coord)
	{
		const FHexTile* Tile = FindTile(M, Coord);
		if (!Tile || M.DestroyedCells.Contains(Coord) || M.SpawnCells.Contains(Coord) || M.PreviewCells.Contains(Coord))
		{
			return false;
		}
		if (Tile->Kind == EHexTileKind::Grail || IsGrailCell(M, Coord) || IsGrailRegion(M, Coord))
		{
			return false;
		}
		if (FindEliteIndexAt(M, Coord) != INDEX_NONE)
		{
			return false;
		}
		if (Tile->bIsSpawnCandidate)
		{
			return false;
		}
		return true;
	}

	/** 某回合的预告格：地图的毁灭计划 + 圣杯推进的奇数回合额外 1 格/区。 */
	TSet<FHexCoord> BuildDestructionSetForRound(const FHexMatch& M, int32 TargetRound)
	{
		TSet<FHexCoord> Out;
		if (!M.Rules.bEnableCellDestruction || TargetRound < 1)
		{
			return Out;
		}

		for (const FHexDestructionRound& RoundPlan : M.MapData.Destruction.Rounds)
		{
			if (RoundPlan.Round != TargetRound)
			{
				continue;
			}
			for (const FHexRegionDestruction& RegionPlan : RoundPlan.RegionDestructions)
			{
				for (const FHexCoord& Coord : RegionPlan.Cells)
				{
					if (IsSafeDestructionCell(M, Coord))
					{
						Out.Add(Coord);
					}
				}
			}
			break;
		}

		// 新地图（v0.2）的毁灭计划已经包含 R17 起压迫额外毁灭回合；这里不再重复叠加。
		return Out;
	}

	// -------------------------------------------------------------------------
	// 内容查询/取整
	// -------------------------------------------------------------------------
	const FHexShopItemDef* FindShopItemDef(const FName& Id)
	{
		return HexContent::FindShopItem(Id);
	}

	const FHexUnitDef* FindUnitDef(const FName& Id)
	{
		return HexContent::FindUnit(Id);
	}

	const FHexServantDef* FindServantDef(const FName& Id)
	{
		return HexContent::FindServant(Id);
	}

	FHexServantRules MakeServantRules(const FHexRules& Rules)
	{
		FHexServantRules R;
		R.DefaultSpiritFormRounds = FMath::Max(1, Rules.SpiritFormRounds);
		R.bAutoRecoverWhenSpiritRoundsExpire = false;
		R.AutoRecoverHpRatio = static_cast<float>(Rules.SpiritRecoverHPPercent) / 100.f;
		R.UnownedLoyaltyMultiplier = static_cast<float>(Rules.UnownedLoyaltyScalePercent) / 100.f;
		R.DefaultUnownedRounds = FMath::Max(0, Rules.UnownedRounds);
		R.CommandSpellsPerGame = Rules.InitialCommandSpells;
		return R;
	}

	// -------------------------------------------------------------------------
	// 从者状态的小工具（接到 Combat/HexServantCore）
	// -------------------------------------------------------------------------
	void LogServantEvent(FHexMatch& M, int32 Seat, const FString& Text)
	{
		M.Log(FString::Printf(TEXT("座位%d: %s"), Seat, *Text));
	}

	/** 一次伤害作用到玩家从者；返回是否还在场。bPermanent=true 表示“永久击杀”类效果。 */
	bool DamageOwnedServant(FHexMatch& M, FHexMatchPlayer& P, float Damage, bool bPermanent)
	{
		if (!P.bHasServant || P.Servant.State.bPermanentlyDead)
		{
			return false;
		}
		FHexServantState& S = P.Servant.State;
		bool bNowPermanent = bPermanent;
		if (!bPermanent)
		{
			const EHexServantHitOutcome Outcome = HexServantCore::ApplyDamage(S, Damage, MakeServantRules(M.Rules));
			if (Outcome == EHexServantHitOutcome::PermanentlyDied)
			{
				bNowPermanent = true;
			}
			else if (Outcome == EHexServantHitOutcome::EnteredSpiritForm)
			{
				if (!M.Rules.bEnableSpiritForm)
				{
					// 关闭灵体化：HP 到 0 直接永久死亡。
					S.bPermanentlyDead = true;
					S.bInSpiritForm = false;
					bNowPermanent = true;
				}
				else
				{
					HexServantCore::ApplyLoyaltyChange(S, -5.f);
					P.Servant.SpiritRecoverRound = M.Round + FMath::Max(1, M.Rules.SpiritFormRounds) + 1;
					LogServantEvent(M, P.Seat, FString::Printf(TEXT("从者%s 进入灵体化（忠诚-5，R%d恢复）"),
						*P.Servant.DefId.ToString(), P.Servant.SpiritRecoverRound));
				}
			}
		}
		if (bNowPermanent)
		{
			S.bPermanentlyDead = true;
			S.bInSpiritForm = false;
			S.bInSpiritForm = false;
			P.bHasServant = false;
			LogServantEvent(M, P.Seat, TEXT("从者永久死亡"));
			return false;
		}
		return true;
	}

	// -------------------------------------------------------------------------
	// 等级/经济/结局
	// -------------------------------------------------------------------------
	void GainExp(FHexMatch& M, int32 Seat, int32 BaseAmount)
	{
		if (!M.Players.IsValidIndex(Seat - 1) || M.Players[Seat - 1].bEliminated || BaseAmount <= 0)
		{
			return;
		}
		FHexMatchPlayer& P = M.Players[Seat - 1];
		float Bonus = 0.f;
		if (M.Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = FindRegionAt(M, P.MasterCoord);
			if (Region && Region->Type == EHexRegionType::Campus)
			{
				Bonus += 0.25f;
			}
		}
		if (HasAugment(P, AugGrailScholar))
		{
			Bonus += 0.20f;
		}
		const int32 Gained = RoundHalfUp(static_cast<float>(BaseAmount) * (1.f + Bonus));
		P.Exp += Gained;
		const int32 MaxLevel = FMath::Max(1, M.Rules.MasterMaxLevel);
		while (P.Level < MaxLevel)
		{
			const int32 NextLevel = P.Level + 1;
			if (P.Exp < M.Rules.ExpCumulativeByLevel[NextLevel])
			{
				break;
			}
			++P.Level;
			M.Log(FString::Printf(TEXT("座位%d 升到 L%d"), Seat, P.Level));
		}
	}

	void AddCharm(FHexMatchPlayer& P, int32 Delta)
	{
		P.Charm = FMath::Clamp(P.Charm + Delta, 0, 100);
	}

	void HealMaster(FHexMatchPlayer& P, float Amount)
	{
		if (P.bEliminated || Amount <= 0.f)
		{
			return;
		}
		P.MasterHP = FMath::Min(P.MasterMaxHP, P.MasterHP + Amount);
	}

	/** 终局名次：胜者第 1；其余存活者按（从者数, 等级, 魅力, 魔力, 座位）优先；已出局者按（出局回合晚者优先, 等级, 魅力, 魔力, 座位）。 */
	void ApplyRanks(FHexMatch& M, int32 InWinnerSeat)
	{
		for (FHexMatchPlayer& P : M.Players)
		{
			P.Rank = 0;
			P.bWonCup = false;
		}
		if (M.Players.IsValidIndex(InWinnerSeat - 1) && !M.Players[InWinnerSeat - 1].bEliminated)
		{
			M.Players[InWinnerSeat - 1].Rank = 1;
			M.Players[InWinnerSeat - 1].bWonCup = true;
		}

		TArray<int32> Order;
		for (int32 i = 0; i < M.Players.Num(); ++i)
		{
			if (M.Players[i].Rank == 0)
			{
				Order.Add(i);
			}
		}
		Order.Sort([&M](const int32 A, const int32 B)
		{
			const FHexMatchPlayer& PA = M.Players[A];
			const FHexMatchPlayer& PB = M.Players[B];
			if (PA.bEliminated != PB.bEliminated)
			{
				return PA.bEliminated < PB.bEliminated;
			}
			if (!PA.bEliminated)
			{
				const int32 SA = PA.bHasServant ? 1 : 0;
				const int32 SB = PB.bHasServant ? 1 : 0;
				if (SA != SB) return SA > SB;
				if (PA.Level != PB.Level) return PA.Level > PB.Level;
				if (PA.Charm != PB.Charm) return PA.Charm > PB.Charm;
				if (PA.Mana != PB.Mana) return PA.Mana > PB.Mana;
				return PA.Seat < PB.Seat;
			}
			const int32 EA = PA.EliminatedRound == INDEX_NONE ? -1 : PA.EliminatedRound;
			const int32 EB = PB.EliminatedRound == INDEX_NONE ? -1 : PB.EliminatedRound;
			if (EA != EB) return EA > EB;
			if (PA.Level != PB.Level) return PA.Level > PB.Level;
			if (PA.Charm != PB.Charm) return PA.Charm > PB.Charm;
			if (PA.Mana != PB.Mana) return PA.Mana > PB.Mana;
			return PA.Seat < PB.Seat;
		});
		int32 NextRank = 2;
		for (int32 Index : Order)
		{
			M.Players[Index].Rank = NextRank++;
		}
	}

	void WriteResult(FHexMatch& M)
	{
		FHexMatchResult R;
		R.Seed = M.Seed;
		R.Rounds = M.Round;
		R.VictoryType = M.VictoryType;
		R.WinnerSeat = M.WinnerSeat;
		R.bValidForBalance = (M.VictoryType == EHexVictoryType::OnlyMasterLeft
			|| M.VictoryType == EHexVictoryType::GrailArrival
			|| M.VictoryType == EHexVictoryType::HardRoundCap)
			&& M.WinnerSeat >= 1 && M.Players.IsValidIndex(M.WinnerSeat - 1)
			&& !M.Players[M.WinnerSeat - 1].bEliminated;

		for (const FHexMatchPlayer& P : M.Players)
		{
			FHexMatchPlayerResult PR;
			PR.Seat = P.Seat;
			PR.Agent = P.bBot ? TEXT("bot") : TEXT("human");
			PR.MasterId = P.MasterId.ToString();
			PR.ServantId = P.AssignedServantId.IsNone() ? FString() : P.AssignedServantId.ToString();
			PR.Rank = P.Rank;
			PR.bWonCup = P.bWonCup;
			PR.FinalMana = P.Mana;
			PR.FinalLevel = P.Level;
			PR.FinalHp = P.bEliminated ? 0 : FMath::Clamp(FMath::RoundToInt(P.MasterHP), 0, 100);
			PR.FinalCharm = P.Charm;
			PR.CommandSpellsUsed = P.CommandSpellsUsed;
			PR.EliminatedRound = P.EliminatedRound;
			if (P.bHasServant && !P.Servant.State.bPermanentlyDead)
			{
				PR.OwnedServants.Add(P.Servant.DefId);
			}
			R.Players.Add(PR);
		}
		M.Result = R;
	}

	void FinishMatch(FHexMatch& M, EHexVictoryType Type, int32 WinnerSeat)
	{
		if (M.Phase == EHexMatchPhase::GameOver)
		{
			return;
		}
		M.VictoryType = Type;
		M.WinnerSeat = (Type == EHexVictoryType::OnlyMasterLeft || Type == EHexVictoryType::GrailArrival || Type == EHexVictoryType::HardRoundCap)
			? WinnerSeat : 0;
		ApplyRanks(M, M.WinnerSeat);
		M.Phase = EHexMatchPhase::GameOver;
		M.RemainingSeconds = 0.f;
		WriteResult(M);
		M.Log(FString::Printf(TEXT("对局结束：%s，胜者座位 %d，回合 %d"), HexVictoryTypeName(Type), M.WinnerSeat, M.Round));
	}
}

// =============================================================================
// 基础状态查询
// =============================================================================
FHexMatchPlayer* FHexMatch::GetPlayer(int32 Seat)
{
	return Players.IsValidIndex(Seat - 1) ? &Players[Seat - 1] : nullptr;
}

const FHexMatchPlayer* FHexMatch::GetPlayer(int32 Seat) const
{
	return Players.IsValidIndex(Seat - 1) ? &Players[Seat - 1] : nullptr;
}

bool FHexMatch::IsPlayerAlive(int32 Seat) const
{
	return Players.IsValidIndex(Seat - 1) && !Players[Seat - 1].bEliminated;
}

void FHexMatch::Log(const FString& Message)
{
	EventLog.Add(FString::Printf(TEXT("[R%d %s] %s"), Round, HexMatchPhaseName(Phase), *Message));
}

int32 FHexMatch::GetDeployCap(int32 Seat) const
{
	if (!Players.IsValidIndex(Seat - 1))
	{
		return 0;
	}
	const int32 Level = FMath::Clamp(Players[Seat - 1].Level, 1, FMath::Max(1, Rules.MasterMaxLevel));
	return FMath::Max(0, Rules.DeployCapByLevel[Level]);
}

float FHexMatch::GetPhaseDuration(EHexMatchPhase InPhase, int32 InRound) const
{
	const float Step = static_cast<float>(FMath::Max(0, InRound - 1));
	switch (InPhase)
	{
	case EHexMatchPhase::P1: return FMath::Min(Rules.Phase1BaseSeconds + Rules.Phase1PerRound * Step, Rules.Phase1CapSeconds);
	case EHexMatchPhase::P2: return FMath::Min(Rules.Phase2BaseSeconds + Rules.Phase2PerRound * Step, Rules.Phase2CapSeconds);
	case EHexMatchPhase::P3: return FMath::Min(Rules.Phase3BaseSeconds + Rules.Phase3PerRound * Step, Rules.Phase3CapSeconds);
	default: return 0.f;
	}
}

const FHexMatchServant* FHexMatch::FindServantByUid(int32 Uid, int32* OutOwnerSeat) const
{
	for (const FHexMatchPlayer& P : Players)
	{
		if (P.bHasServant && P.Servant.Uid == Uid)
		{
			if (OutOwnerSeat)
			{
				*OutOwnerSeat = P.Seat;
			}
			return &P.Servant;
		}
	}
	for (const FHexMatchServant& S : UnownedServants)
	{
		if (S.Uid == Uid)
		{
			if (OutOwnerSeat)
			{
				*OutOwnerSeat = 0;
			}
			return &S;
		}
	}
	return nullptr;
}

const FHexMatchUnit* FHexMatch::FindUnitByUid(int32 Uid) const
{
	for (const FHexMatchPlayer& P : Players)
	{
		for (const FHexMatchUnit& U : P.Units)
		{
			if (U.Uid == Uid)
			{
				return &U;
			}
		}
	}
	return nullptr;
}

// =============================================================================
// 视野
// =============================================================================
TSet<FHexCoord> FHexMatch::ComputeVision(int32 Seat) const
{
	TSet<FHexCoord> VisibleCells;
	if (!Players.IsValidIndex(Seat - 1) || Players[Seat - 1].bEliminated)
	{
		return VisibleCells;
	}

	if (!Rules.bEnableFogOfWar)
	{
		for (const FHexTile& Tile : MapData.Tiles)
		{
			if (!DestroyedCells.Contains(Tile.Coord))
			{
				VisibleCells.Add(Tile.Coord);
			}
		}
		return VisibleCells;
	}

	TArray<int32> SideSeats;
	CollectSideSeats(*this, Seat, SideSeats);

	auto AddVisionSource = [&VisibleCells, this](const FHexCoord& Source, int32 BaseVision, const FHexMatchPlayer& Owner, bool bMasterSource)
	{
		int32 Vision = FMath::Max(0, BaseVision);
		if (Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = FindRegionAt(*this, Source);
			if (Region && (Region->Type == EHexRegionType::Park || Region->Type == EHexRegionType::Grail))
			{
				++Vision;
			}
		}
		if (HasAugment(Owner, AugHoundNose))
		{
			++Vision;
		}
		if (bMasterSource && HasAugment(Owner, AugStreetLamp))
		{
			++Vision;
		}
		const int32 SourceHeight = HeightAt(*this, Source);
		for (const FHexTile& Tile : MapData.Tiles)
		{
			if (DestroyedCells.Contains(Tile.Coord))
			{
				continue;
			}
			int32 Effective = Vision;
			if (Rules.bEnableTerrainHeight)
			{
				const int32 HeightDiff = FMath::Max(0, Tile.Height - SourceHeight);
				Effective = FMath::Max(1, Vision - HeightDiff);
			}
			if (HexMap::Distance(Source, Tile.Coord) <= FMath::Max(1, Effective))
			{
				VisibleCells.Add(Tile.Coord);
			}
		}
		VisibleCells.Add(Source);
	};

	for (int32 SideSeat : SideSeats)
	{
		if (!Players.IsValidIndex(SideSeat - 1))
		{
			continue;
		}
		const FHexMatchPlayer& P = Players[SideSeat - 1];
		if (P.bEliminated)
		{
			continue;
		}
		AddVisionSource(P.MasterCoord, Rules.MasterVision, P, true);
		for (const FHexMatchUnit& U : P.Units)
		{
			if (U.bDeployed)
			{
				AddVisionSource(U.Coord, U.VisionCells, P, false);
			}
		}
		if (P.bHasServant && !P.Servant.State.bInSpiritForm && !P.Servant.State.bPermanentlyDead)
		{
			AddVisionSource(P.Servant.Coord, P.Servant.VisionCells, P, false);
		}
	}
	for (int32 SideSeat : SideSeats)
	{
		if (!Players.IsValidIndex(SideSeat - 1) || Players[SideSeat - 1].bEliminated)
		{
			continue;
		}
		for (const FHexCoord& Revealed : Players[SideSeat - 1].RevealedCells)
		{
			if (FindTile(*this, Revealed) && !DestroyedCells.Contains(Revealed))
			{
				VisibleCells.Add(Revealed);
			}
		}
	}
	return VisibleCells;
}

bool FHexMatch::IsTileVisibleToSeat(int32 Seat, const FHexCoord& Coord) const
{
	return ComputeVision(Seat).Contains(Coord);
}

// =============================================================================
// 视图/悬停格
// =============================================================================
FHexMatchPublicView FHexMatch::BuildPublicView() const
{
	FHexMatchPublicView View;
	View.Phase = Phase;
	View.Round = Round;
	View.RemainingSeconds = RemainingSeconds;
	View.Seed = Seed;
	View.VictoryType = VictoryType;
	View.WinnerSeat = WinnerSeat;
	View.bGrailRevealed = bGrailRevealed;
	View.bHasGrail = MapData.HasGrailTile();
	if (View.bHasGrail && bGrailRevealed)
	{
		View.GrailCoord = MapData.GetGrailCoord();
	}
	for (const FHexMatchPlayer& P : Players)
	{
		FHexMatchPublicPlayer PP;
		PP.Seat = P.Seat;
		PP.Name = P.Name;
		PP.Color = P.Color;
		PP.bBot = P.bBot;
		PP.bEliminated = P.bEliminated;
		PP.Level = P.Level;
		PP.Charm = P.Charm;
		PP.bActivelyExposed = P.bActivelyExposed;
		View.Players.Add(PP);
	}
	for (const FHexMatchElite& E : Elites)
	{
		if (E.bAlive)
		{
			FHexMatchElitePublic PE;
			PE.Uid = E.Uid;
			PE.DefId = E.DefId;
			PE.Coord = E.Coord;
			View.Elites.Add(PE);
		}
	}
	return View;
}

FHexMatchSeatView FHexMatch::BuildSeatView(int32 Seat) const
{
	FHexMatchSeatView View;
	View.Public = BuildPublicView();
	View.Seat = Seat;
	if (Players.IsValidIndex(Seat - 1))
	{
		View.Player = Players[Seat - 1];
	}
	const TSet<FHexCoord> Vision = ComputeVision(Seat);

	auto AddMaster = [&View, &Vision](const FHexMatchPlayer& Target, bool bIsOwn)
	{
		if (Target.bEliminated || !Vision.Contains(Target.MasterCoord))
		{
			return;
		}
		FHexVisibleUnit V;
		V.Uid = Target.MasterUid;
		V.OwnerSeat = Target.Seat;
		V.Kind = EHexMatchEntityKind::Master;
		V.DefId = Target.MasterId;
		V.Coord = Target.MasterCoord;
		V.HP = Target.MasterHP;
		V.MaxHP = Target.MasterMaxHP;
		V.bIsOwn = bIsOwn;
		View.VisibleUnits.Add(V);
	};

	for (const FHexMatchPlayer& P : Players)
	{
		const bool bOwn = P.Seat == Seat;
		if (bOwn)
		{
			if (!P.bEliminated)
			{
				AddMaster(P, true);
				for (const FHexMatchUnit& U : P.Units)
				{
					if (!U.bDeployed)
					{
						continue;
					}
					FHexVisibleUnit V;
					V.Uid = U.Uid;
					V.OwnerSeat = P.Seat;
					V.Kind = EHexMatchEntityKind::Regular;
					V.DefId = U.DefId;
					V.Coord = U.Coord;
					V.HP = U.HP;
					V.MaxHP = U.MaxHP;
					V.bIsOwn = true;
					View.VisibleUnits.Add(V);
				}
				if (P.bHasServant)
				{
					FHexVisibleUnit V;
					V.Uid = P.Servant.Uid;
					V.OwnerSeat = P.Seat;
					V.Kind = EHexMatchEntityKind::Servant;
					V.DefId = P.Servant.DefId;
					V.Coord = P.Servant.Coord;
					V.HP = P.Servant.State.HP;
					V.MaxHP = P.Servant.State.MaxHP;
					V.bInSpiritForm = P.Servant.State.bInSpiritForm;
					V.bIsOwn = true;
					View.VisibleUnits.Add(V);
				}
			}
			continue;
		}

		if (P.bEliminated)
		{
			continue;
		}
		// 敌方暗棋御主：必须在视野内且自己知悉。
		if (PlayerKnowsSeat(View.Player, P.Seat) && Vision.Contains(P.MasterCoord))
		{
			AddMaster(P, false);
		}
		for (const FHexMatchUnit& U : P.Units)
		{
			if (!U.bDeployed || !Vision.Contains(U.Coord))
			{
				continue;
			}
			FHexVisibleUnit V;
			V.Uid = U.Uid;
			V.OwnerSeat = P.Seat;
			V.Kind = EHexMatchEntityKind::Regular;
			V.DefId = U.DefId;
			V.Coord = U.Coord;
			V.HP = U.HP;
			V.MaxHP = U.MaxHP;
			View.VisibleUnits.Add(V);
		}
		if (P.bHasServant && Vision.Contains(P.Servant.Coord))
		{
			FHexVisibleUnit V;
			V.Uid = P.Servant.Uid;
			V.OwnerSeat = P.Seat;
			V.Kind = EHexMatchEntityKind::Servant;
			V.DefId = P.Servant.DefId;
			V.Coord = P.Servant.Coord;
			V.HP = P.Servant.State.HP;
			V.MaxHP = P.Servant.State.MaxHP;
			V.bInSpiritForm = P.Servant.State.bInSpiritForm;
			View.VisibleUnits.Add(V);
		}
	}

	for (const FHexMatchServant& S : UnownedServants)
	{
		if (S.State.bPermanentlyDead || !Vision.Contains(S.Coord))
		{
			continue;
		}
		FHexVisibleUnit V;
		V.Uid = S.Uid;
		V.OwnerSeat = 0;
		V.Kind = EHexMatchEntityKind::Servant;
		V.DefId = S.DefId;
		V.Coord = S.Coord;
		V.HP = S.State.HP;
		V.MaxHP = S.State.MaxHP;
		View.VisibleUnits.Add(V);
	}

	for (const FHexMatchElite& E : Elites)
	{
		if (!E.bAlive || !Vision.Contains(E.Coord))
		{
			continue;
		}
		FHexVisibleUnit V;
		V.Uid = E.Uid;
		V.OwnerSeat = 0;
		V.Kind = EHexMatchEntityKind::Elite;
		V.DefId = E.DefId;
		V.Coord = E.Coord;
		V.HP = E.HP;
		V.MaxHP = E.MaxHP;
		View.VisibleUnits.Add(V);
	}

	return View;
}

FHexHoverTileInfo FHexMatch::GetTileInfo(const FHexCoord& Coord, int32 ViewerSeat) const
{
	FHexHoverTileInfo Info;
	Info.Coord = Coord;
	const FHexTile* Tile = FindTile(*this, Coord);
	if (!Tile)
	{
		return Info;
	}
	Info.bOnMap = true;
	Info.RegionId = Tile->RegionId;
	if (MapData.Regions.IsValidIndex(Tile->RegionId))
	{
		Info.RegionType = MapData.Regions[Tile->RegionId].Type;
	}
	Info.Height = Rules.bEnableTerrainHeight ? Tile->Height : 0;
	const bool bHideGrail = Tile->Kind == EHexTileKind::Grail && !(Rules.bEnableGrail && bGrailRevealed);
	Info.Kind = bHideGrail ? EHexTileKind::Normal : Tile->Kind;
	Info.EventType = bHideGrail ? EHexEventType::None : Tile->EventType;
	Info.bDestroyed = DestroyedCells.Contains(Coord);
	Info.bPreviewDestroyed = PreviewCells.Contains(Coord);
	Info.bHighResource = Tile->Kind == EHexTileKind::HighResource || HighResourceCells.Contains(Coord);
	Info.bGrailCell = !bHideGrail && IsGrailCell(*this, Coord);
	Info.bGrailRevealed = bGrailRevealed;
	Info.bSpawnCell = SpawnCells.Contains(Coord);
	const int32 EliteIndex = FindEliteIndexAt(*this, Coord);
	if (EliteIndex != INDEX_NONE)
	{
		Info.bElite = true;
		Info.EliteUid = Elites[EliteIndex].Uid;
	}

	for (const FHexMatchPlayer& P : Players)
	{
		if (!P.bEliminated && P.MasterCoord == Coord)
		{
			Info.OccupantUids.Add(P.MasterUid);
		}
		for (const FHexMatchUnit& U : P.Units)
		{
			if (U.bDeployed && U.Coord == Coord)
			{
				Info.OccupantUids.Add(U.Uid);
			}
		}
		if (P.bHasServant && !P.Servant.State.bPermanentlyDead && P.Servant.Coord == Coord)
		{
			Info.OccupantUids.Add(P.Servant.Uid);
		}
	}
	for (const FHexMatchServant& S : UnownedServants)
	{
		if (!S.State.bPermanentlyDead && S.Coord == Coord)
		{
			Info.OccupantUids.Add(S.Uid);
		}
	}
	if (EliteIndex != INDEX_NONE)
	{
		Info.OccupantUids.Add(Elites[EliteIndex].Uid);
	}
	if (ViewerSeat > 0)
	{
		// 给 HUD 用：只保留该席位可见的单位（包含自己的单位，不含不可见的敌方单位/暗棋）。
		const FHexMatchSeatView SeatView = BuildSeatView(ViewerSeat);
		Info.OccupantUids.Reset();
		for (const FHexVisibleUnit& Unit : SeatView.VisibleUnits)
		{
			if (Unit.Coord == Coord)
			{
				Info.OccupantUids.Add(Unit.Uid);
			}
		}
	}
	return Info;
}

// =============================================================================
// 匹配建立
// =============================================================================
bool FHexMatch::StartMatch(const FHexMatchStartParams& Params)
{
	*this = FHexMatch();

	if (Params.PlayerCount < 2 || Params.PlayerCount > 6)
	{
		return false;
	}

	Seed = Params.Seed;
	Rules = Params.Rules;
	PlayerCount = Params.PlayerCount;
	MatchRng = FRandomStream(Seed + 7919);

	if (Params.bUseProvidedMap)
	{
		MapData = Params.ProvidedMap;
	}
	else
	{
		FHexMapGenOptions Opts = Params.MapOptions;
		Opts.PlannedRounds = FMath::Max(Opts.PlannedRounds, FMath::Max(Rules.MaxRounds + 1, 30));
		Opts.bEnableCellDestruction = Rules.bEnableCellDestruction;
		Opts.bEnableAirdrop = Rules.bEnableAirdrop;
		Opts.bEnableAirdropMonsters = Rules.bEnableAirdropMonsters;
		Opts.bEnableAirdropCellMarking = Rules.bEnableAirdropCellMarking;
		Opts.bEnableGrail = Rules.bEnableGrail;
		Opts.bEnableGrailPush = Rules.bEnableGrailPush;
		Opts.bEnableTerrainHeight = Rules.bEnableTerrainHeight;
		Opts.GrailApproachRound = FMath::Max(1, Rules.GrailApproachRound);
		FHexMapGenerator Generator;
		MapData = Generator.GenerateMap(Seed, Opts);
	}

	HighResourceCells.Reset();
	for (const FHexTile& Tile : MapData.Tiles)
	{
		if (Tile.Kind == EHexTileKind::HighResource)
		{
			HighResourceCells.Add(Tile.Coord);
		}
	}

	// ---- 出生格：优先用地图的 7 个出生候选（每区 1 个，h0，None）----
	TArray<FHexCoord> SpawnCoords;
	SpawnCoords.SetNum(PlayerCount);
	TArray<FHexCoord> SpawnPool = MapData.SpawnCandidates;
	if (SpawnPool.Num() >= PlayerCount)
	{
		for (const FHexCoord& Coord : MapData.SpawnCandidates)
		{
			SpawnCells.Add(Coord);
		}
		for (int32 i = SpawnPool.Num() - 1; i > 0; --i)
		{
			const int32 j = MatchRng.RandRange(0, i);
			SpawnPool.Swap(i, j);
		}
		for (int32 PlayerIndex = 0; PlayerIndex < PlayerCount; ++PlayerIndex)
		{
			SpawnCoords[PlayerIndex] = SpawnPool[PlayerIndex];
		}
	}
	else
	{
		// 兜底：旧/手工地图没有 SpawnCandidates 时，每个非圣杯区取 1 个 Normal+h0 格。
		TArray<int32> RegionCandidates;
		for (int32 i = 0; i < MapData.Regions.Num(); ++i)
		{
			if (MapData.Regions[i].Type != EHexRegionType::Grail && MapData.Regions[i].Cells.Num() > 0)
			{
				RegionCandidates.Add(i);
			}
		}
		for (int32 i = RegionCandidates.Num() - 1; i > 0; --i)
		{
			const int32 j = MatchRng.RandRange(0, i);
			RegionCandidates.Swap(i, j);
		}
		if (RegionCandidates.Num() < PlayerCount)
		{
			return false;
		}
		for (int32 PlayerIndex = 0; PlayerIndex < PlayerCount; ++PlayerIndex)
		{
			const FHexRegion& Region = MapData.Regions[RegionCandidates[PlayerIndex]];
			TArray<FHexCoord> Candidates;
			for (const FHexCoord& Coord : Region.Cells)
			{
				const FHexTile* Tile = FindTile(*this, Coord);
				if (Tile && Tile->Kind == EHexTileKind::Normal && Tile->Height == 0)
				{
					Candidates.Add(Coord);
				}
			}
			if (Candidates.Num() == 0)
			{
				for (const FHexCoord& Coord : Region.Cells)
				{
					const FHexTile* Tile = FindTile(*this, Coord);
					if (Tile && Tile->Kind != EHexTileKind::Grail)
					{
						Candidates.Add(Coord);
					}
				}
			}
			if (Candidates.Num() == 0)
			{
				return false;
			}
			const FHexCoord Coord = Candidates[MatchRng.RandRange(0, Candidates.Num() - 1)];
			SpawnCoords[PlayerIndex] = Coord;
			SpawnCells.Add(Coord);
			FHexTile* Tile = FindTileMutable(*this, Coord);
			if (Tile)
			{
				Tile->Kind = EHexTileKind::Normal;
				Tile->EventType = EHexEventType::None;
				Tile->Height = 0;
				Tile->bIsSpawnCandidate = true;
			}
		}
	}

	// ---- 玩家 ----
	Players.SetNum(PlayerCount);
	for (int32 i = 0; i < PlayerCount; ++i)
	{
		FHexMatchPlayer& P = Players[i];
		P.Seat = i + 1;
		P.Name = Params.PlayerNames.IsValidIndex(i) && !Params.PlayerNames[i].IsEmpty()
			? Params.PlayerNames[i]
			: FString::Printf(TEXT("玩家%d"), P.Seat);
		P.Color = Params.PlayerColors.IsValidIndex(i) ? Params.PlayerColors[i] : HexPlayerColor(i);
		P.bBot = Params.BotSeats.IsValidIndex(i) ? Params.BotSeats[i] != 0 : true;
		P.MasterUid = NextUid++;
		P.MasterId = Params.FixedMasterIds.IsValidIndex(i) && !Params.FixedMasterIds[i].IsNone()
			? Params.FixedMasterIds[i] : MasterBaseId();
		P.MasterCoord = SpawnCoords[i];
		P.MasterMaxHP = FMath::Max(1.f, Rules.MasterBaseHP);
		P.MasterHP = P.MasterMaxHP;
		P.Charm = FMath::Clamp(Rules.InitialCharm, 0, 100);
		P.Level = 1;
		P.Exp = 0;
		P.Mana = FMath::Max(0, Rules.InitialMagic);
		P.CommandSpells = Rules.bEnableCommandSpell ? FMath::Max(0, Rules.InitialCommandSpells) : 0;
		P.CommandSpellsUsed = 0;
		P.KnownMaster.Init(0, PlayerCount + 1);
		P.KnownMaster[P.Seat] = 1;
		P.bHasRelic = true;
		P.bHasServant = false;
		P.FixedServantId = Params.FixedServantIds.IsValidIndex(i) ? Params.FixedServantIds[i] : FName();
		P.Shop.Init(FHexMatchShopSlot(), FMath::Max(0, Rules.ShopSlots));
		P.Rng = FRandomStream(Seed + 1009 * (P.Seat + 1) + 7919);
		P.AllianceId = 0;
	}
	if (!Rules.bEnableMasterReveal)
	{
		for (FHexMatchPlayer& P : Players)
		{
			P.KnownMaster.Init(1, PlayerCount + 1);
		}
	}
	UpdateDetection(*this);

	bGrailRevealed = Rules.bEnableGrail && !Rules.bEnableGrailPush;
	PreviewCells = BuildDestructionSetForRound(*this, 1);

	Phase = EHexMatchPhase::Lobby;
	Round = 0;
	RemainingSeconds = 0.f;
	Log(FString::Printf(TEXT("对局创建：seed=%d，玩家=%d，地图格=%d，区域=%d"),
		Seed, PlayerCount, MapData.Tiles.Num(), MapData.Regions.Num()));
	return true;
}

bool FHexMatch::StartMatch(
	int32 InSeed,
	const FHexRules& InRules,
	int32 InPlayerCount,
	const TArray<FName>& InFixedServantIds,
	const TArray<FName>& InFixedMasterIds)
{
	FHexMatchStartParams Params;
	Params.Seed = InSeed;
	Params.Rules = InRules;
	Params.PlayerCount = InPlayerCount;
	Params.FixedServantIds = InFixedServantIds;
	Params.FixedMasterIds = InFixedMasterIds;
	return StartMatch(Params);
}

namespace
{
	// =========================================================================
	// 备战栏 / 商店 / 强化 / 武装
	// =========================================================================
	int32 FindBenchIndexByUid(const FHexMatchPlayer& P, int32 Uid)
	{
		for (int32 i = 0; i < P.Bench.Num(); ++i)
		{
			if (P.Bench[i].Kind == EHexMatchBenchKind::Unit && P.Bench[i].Uid == Uid)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	int32 FindUnitIndexByUid(const FHexMatchPlayer& P, int32 Uid)
	{
		for (int32 i = 0; i < P.Units.Num(); ++i)
		{
			if (P.Units[i].Uid == Uid)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	bool BenchHasAugment(const FHexMatchPlayer& P, FName Id)
	{
		for (const FHexMatchBenchItem& Item : P.Bench)
		{
			if (Item.Kind == EHexMatchBenchKind::Augment && Item.Id == Id)
			{
				return true;
			}
		}
		return false;
	}

	bool PlayerOwnsAugment(const FHexMatchPlayer& P, FName Id)
	{
		return P.Augments.Contains(Id) || BenchHasAugment(P, Id);
	}

	FHexMatchUnit MakeRegularUnit(FHexMatch& M, int32 Seat, const FHexUnitDef& Def)
	{
		FHexMatchUnit U;
		U.Uid = M.NextUid++;
		U.DefId = Def.Id;
		U.OwnerSeat = Seat;
		U.HP = Def.HP;
		U.MaxHP = Def.HP;
		U.ATK = Def.ATK;
		U.VisionCells = Def.Vision;
		U.RangeCells = Def.RangeCells;
		U.MoveSpeed = Def.MoveSpeed;
		U.AttackInterval = Def.AttackInterval;
		U.P1MoveBase = Def.P1Move;
		U.Tier = Def.CostTier;
		U.PricePaid = Def.Price;

		const FHexMatchPlayer& P = M.Players[Seat - 1];
		if (HasAugment(P, AugIronWall))
		{
			const float OldMax = U.MaxHP;
			U.MaxHP = static_cast<float>(RoundHalfUp(U.MaxHP * 1.15f));
			U.HP = FMath::Min(U.MaxHP, U.HP + (U.MaxHP - OldMax));
		}
		if (HasAugment(P, AugZeal))
		{
			U.ATK = static_cast<float>(RoundHalfUp(U.ATK * 1.12f));
		}
		return U;
	}

	void AddBenchUnitEntry(FHexMatchPlayer& P, const FHexMatchUnit& Unit)
	{
		FHexMatchBenchItem Item;
		Item.Kind = EHexMatchBenchKind::Unit;
		Item.Uid = Unit.Uid;
		Item.Id = Unit.DefId;
		Item.Tier = Unit.Tier;
		Item.PricePaid = Unit.PricePaid;
		P.Bench.Add(Item);
	}

	void AddBenchItemEntry(FHexMatchPlayer& P, EHexMatchBenchKind Kind, FName Id, int32 Tier, int32 PricePaid)
	{
		FHexMatchBenchItem Item;
		Item.Kind = Kind;
		Item.Id = Id;
		Item.Tier = Tier;
		Item.PricePaid = PricePaid;
		P.Bench.Add(Item);
	}

	void ApplyArmamentStatEffectsToUnit(FHexMatchUnit& U, const FHexShopItemDef& Item)
	{
		for (const FHexEffectDef& E : Item.Effects)
		{
			if (E.Type == EHexEffectType::OnKillGainMagic)
			{
				U.OnKillGainMagic += static_cast<float>(E.IntA);
				continue;
			}
			if (E.Type != EHexEffectType::AddStat)
			{
				continue;
			}
			switch (E.Stat)
			{
			case EHexStat::AttackFlat:
				U.ATK += E.ValueA;
				break;
			case EHexStat::AttackPercent:
				U.ATK = static_cast<float>(RoundHalfUp(U.ATK * (1.f + E.ValueA)));
				break;
			case EHexStat::MaxHPFlat:
				U.MaxHP += E.ValueA;
				U.HP = FMath::Min(U.MaxHP, U.HP + E.ValueA);
				break;
			case EHexStat::MaxHPPercent:
			{
				const float OldMax = U.MaxHP;
				U.MaxHP = static_cast<float>(RoundHalfUp(U.MaxHP * (1.f + E.ValueA)));
				U.HP = FMath::Min(U.MaxHP, U.HP + (U.MaxHP - OldMax));
				break;
			}
			case EHexStat::VisionFlat:
				U.VisionCells += FMath::RoundToInt(E.ValueA);
				break;
			case EHexStat::MoveSpeedFlat:
				U.MoveSpeed += E.ValueA;
				break;
			case EHexStat::P1MoveFlat:
				U.P1MoveBase += FMath::RoundToInt(E.ValueA);
				U.P1MoveRemaining += FMath::RoundToInt(E.ValueA);
				break;
			case EHexStat::DamageReductionPercent:
				U.DamageReduction = FMath::Clamp(U.DamageReduction + E.ValueA, 0.f, 0.80f);
				break;
			case EHexStat::DamageVsServantPercent:
				U.DamageVsServantBonus += E.ValueA;
				break;
			default:
				// 其它属性（阵营/区域/玩家级）不适用于单个武装目标。
				break;
			}
		}
	}

	void ApplyArmamentStatEffectsToServant(FHexMatchServant& S, const FHexShopItemDef& Item)
	{
		for (const FHexEffectDef& E : Item.Effects)
		{
			if (E.Type == EHexEffectType::OnKillGainMagic)
			{
				S.OnKillGainMagic += static_cast<float>(E.IntA);
				continue;
			}
			if (E.Type != EHexEffectType::AddStat)
			{
				continue;
			}
			switch (E.Stat)
			{
			case EHexStat::AttackFlat:
				S.ATK += E.ValueA;
				break;
			case EHexStat::AttackPercent:
				S.ATK = static_cast<float>(RoundHalfUp(S.ATK * (1.f + E.ValueA)));
				break;
			case EHexStat::MaxHPFlat:
				S.State.MaxHP += E.ValueA;
				S.State.HP = FMath::Min(S.State.MaxHP, S.State.HP + E.ValueA);
				break;
			case EHexStat::MaxHPPercent:
			{
				const float OldMax = S.State.MaxHP;
				S.State.MaxHP = static_cast<float>(RoundHalfUp(S.State.MaxHP * (1.f + E.ValueA)));
				S.State.HP = FMath::Min(S.State.MaxHP, S.State.HP + (S.State.MaxHP - OldMax));
				break;
			}
			case EHexStat::VisionFlat:
				S.VisionCells += FMath::RoundToInt(E.ValueA);
				break;
			case EHexStat::MoveSpeedFlat:
				S.MoveSpeed += E.ValueA;
				break;
			case EHexStat::P1MoveFlat:
				S.P1MoveBase += FMath::RoundToInt(E.ValueA);
				S.P1MoveRemaining += FMath::RoundToInt(E.ValueA);
				break;
			case EHexStat::DamageReductionPercent:
				S.DamageReduction = FMath::Clamp(S.DamageReduction + E.ValueA, 0.f, 0.80f);
				break;
			case EHexStat::DamageVsServantPercent:
				S.DamageVsServantBonus += E.ValueA;
				break;
			default:
				break;
			}
		}
	}

	void ApplyAugmentToExistingUnits(FHexMatchPlayer& P, FName Id)
	{
		if (Id == FName(AugIronWall))
		{
			for (FHexMatchUnit& U : P.Units)
			{
				const float OldMax = U.MaxHP;
				U.MaxHP = static_cast<float>(RoundHalfUp(U.MaxHP * 1.15f));
				U.HP = FMath::Min(U.MaxHP, U.HP + (U.MaxHP - OldMax));
			}
		}
		else if (Id == FName(AugZeal))
		{
			for (FHexMatchUnit& U : P.Units)
			{
				U.ATK = static_cast<float>(RoundHalfUp(U.ATK * 1.12f));
			}
			if (P.bHasServant)
			{
				P.Servant.ATK = static_cast<float>(RoundHalfUp(P.Servant.ATK * 1.12f));
			}
		}
	}

	void PermanentlyKillOwnedServant(FHexMatchPlayer& P)
	{
		if (!P.bHasServant)
		{
			return;
		}
		P.Servant.State.bPermanentlyDead = true;
		P.Servant.State.bInSpiritForm = false;
		P.Servant.State.SpiritFormRoundsRemaining = 0;
		P.bHasServant = false;
	}

	int32 RefreshCostForPlayer(const FHexMatch& M, const FHexMatchPlayer& P)
	{
		int32 Cost = FMath::Max(0, M.Rules.RefreshCostBase);
		if (M.Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = FindRegionAt(M, P.MasterCoord);
			if (Region && Region->Type == EHexRegionType::Shopping)
			{
				const FHexRegionDef* Def = ContentRegionDefForType(Region->Type);
				const int32 Discount = Def ? FMath::Max(0, Def->BonusValue1) : 1;
				Cost = FMath::Max(FMath::Max(0, M.Rules.RefreshCostMin), Cost - Discount);
			}
		}
		return Cost;
	}

	bool TryPickShopOffer(FHexMatch& M, FHexMatchPlayer& P, FHexMatchShopSlot& OutSlot, TArray<FName>& OfferedAugments)
	{
		(void)M;
		OutSlot = FHexMatchShopSlot();
		const FHexShopProbRow* Row = HexContent::FindShopProbRow(P.Level);

		for (int32 Attempt = 0; Attempt < 10; ++Attempt)
		{
			int32 CategoryIndex = 0;
			int32 Tier = 1;
			if (Row)
			{
				int32 CategoryTotal = 0;
				for (int32 i = 0; i < 4; ++i)
				{
					CategoryTotal += FMath::Max(0, Row->CategoryChance[i]);
				}
				if (CategoryTotal > 0)
				{
					int32 Roll = P.Rng.RandRange(0, CategoryTotal - 1);
					for (int32 i = 0; i < 4; ++i)
					{
						Roll -= FMath::Max(0, Row->CategoryChance[i]);
						if (Roll < 0)
						{
							CategoryIndex = i;
							break;
						}
					}
				}
				int32 TierTotal = 0;
				for (int32 i = 0; i < 5; ++i)
				{
					TierTotal += FMath::Max(0, Row->TierChance[i]);
				}
				if (TierTotal > 0)
				{
					int32 Roll = P.Rng.RandRange(0, TierTotal - 1);
					for (int32 i = 0; i < 5; ++i)
					{
						Roll -= FMath::Max(0, Row->TierChance[i]);
						if (Roll < 0)
						{
							Tier = i + 1;
							break;
						}
					}
				}
			}
			const EHexShopCategory Category = static_cast<EHexShopCategory>(CategoryIndex);

			if (Category == EHexShopCategory::Unit)
			{
				const TArray<FHexUnitDef>& Units = HexContent::GetUnitsByCost(Tier);
				if (Units.Num() > 0)
				{
					const FHexUnitDef& Def = Units[P.Rng.RandRange(0, Units.Num() - 1)];
					OutSlot.Category = EHexShopCategory::Unit;
					OutSlot.Id = Def.Id;
					OutSlot.Tier = Tier;
					OutSlot.Price = Def.Price > 0 ? Def.Price : 2 * Tier;
					return true;
				}
			}
			else
			{
				const TArray<FHexShopItemDef>& Items = HexContent::GetShopPool();
				TArray<int32> Eligible;
				for (int32 i = 0; i < Items.Num(); ++i)
				{
					const FHexShopItemDef& Item = Items[i];
					if (Item.Category != Category || Item.Tier != Tier)
					{
						continue;
					}
					if (Category == EHexShopCategory::Augment
						&& (PlayerOwnsAugment(P, Item.Id) || OfferedAugments.Contains(Item.Id)))
					{
						continue;
					}
					Eligible.Add(i);
				}
				if (Eligible.Num() > 0)
				{
					const FHexShopItemDef& Item = Items[Eligible[P.Rng.RandRange(0, Eligible.Num() - 1)]];
					OutSlot.Category = Category;
					OutSlot.Id = Item.Id;
					OutSlot.Tier = Tier;
					OutSlot.Price = Item.Price > 0 ? Item.Price : 2 * Tier;
					if (Category == EHexShopCategory::Augment)
					{
						OfferedAugments.Add(Item.Id);
					}
					return true;
				}
			}
		}

		// 10 次都没有可用项：退回 1 阶弈子（规则 7.3）。
		const TArray<FHexUnitDef>& Fallback = HexContent::GetUnitsByCost(1);
		if (Fallback.Num() > 0)
		{
			const FHexUnitDef& Def = Fallback[P.Rng.RandRange(0, Fallback.Num() - 1)];
			OutSlot.Category = EHexShopCategory::Unit;
			OutSlot.Id = Def.Id;
			OutSlot.Tier = 1;
			OutSlot.Price = Def.Price > 0 ? Def.Price : 2;
			return true;
		}
		return false;
	}

	bool RefreshShopInternal(FHexMatch& M, FHexMatchPlayer& P, bool bFree)
	{
		if (!M.Rules.bEnableShop)
		{
			return false;
		}
		if (!bFree)
		{
			const int32 Cost = RefreshCostForPlayer(M, P);
			if (P.Mana < Cost)
			{
				return false;
			}
		}
		if (!bFree)
		{
			P.Mana -= RefreshCostForPlayer(M, P);
		}
		const int32 SlotCount = FMath::Max(0, M.Rules.ShopSlots);
		P.Shop.Init(FHexMatchShopSlot(), SlotCount);
		TArray<FName> OfferedAugments;
		for (int32 SlotIndex = 0; SlotIndex < SlotCount; ++SlotIndex)
		{
			TryPickShopOffer(M, P, P.Shop[SlotIndex], OfferedAugments);
			P.Shop[SlotIndex].bPurchased = false;
		}
		if (!bFree)
		{
			M.Log(FString::Printf(TEXT("座位%d 手动刷新商店（花费%d）"), P.Seat, RefreshCostForPlayer(M, P)));
		}
		return true;
	}

	// =========================================================================
	// 事件（三选一）；效果解释器只覆盖内容表现有的简单效果。
	// =========================================================================
	int32 FindDefaultEventOption(const FHexEventDef& Event)
	{
		for (int32 i = 0; i < Event.Options.Num(); ++i)
		{
			if (Event.Options[i].bDefault)
			{
				return i;
			}
		}
		return Event.Options.Num() > 0 ? 0 : INDEX_NONE;
	}

	bool ValidateEventCosts(FHexMatch& M, FHexMatchPlayer& P, const FHexEventOptionDef& Option, FString& OutReason)
	{
		for (const FHexEffectDef& Cost : Option.Costs)
		{
			switch (Cost.Type)
			{
			case EHexEffectType::SpendMagic:
				if (P.Mana < Cost.IntA) { OutReason = TEXT("魔力不足"); return false; }
				break;
			case EHexEffectType::SpendCommandSpell:
				if (!M.Rules.bEnableCommandSpell || P.CommandSpells < Cost.IntA) { OutReason = TEXT("令咒不足"); return false; }
				break;
			case EHexEffectType::RequireBenchSlot:
				if (P.Bench.Num() >= M.Rules.BenchSize) { OutReason = TEXT("备战栏已满"); return false; }
				break;
			case EHexEffectType::SacrificeOwnedServant:
			case EHexEffectType::RequireOwnedServant:
				if (!P.bHasServant) { OutReason = TEXT("没有从者"); return false; }
				break;
			default:
				break;
			}
		}
		return true;
	}

	void ApplyEventOptionInternal(FHexMatch& M, FHexMatchPlayer& P, const FHexEventDef& Event, int32 OptionIndex)
	{
		if (!Event.Options.IsValidIndex(OptionIndex))
		{
			return;
		}
		const FHexEventOptionDef& Option = Event.Options[OptionIndex];

		for (const FHexEffectDef& Cost : Option.Costs)
		{
			switch (Cost.Type)
			{
			case EHexEffectType::SpendMagic:
				P.Mana = FMath::Max(0, P.Mana - Cost.IntA);
				break;
			case EHexEffectType::SpendCommandSpell:
				P.CommandSpells = FMath::Max(0, P.CommandSpells - Cost.IntA);
				P.CommandSpellsUsed += Cost.IntA;
				break;
			case EHexEffectType::SacrificeOwnedServant:
				PermanentlyKillOwnedServant(P);
				break;
			default:
				break;
			}
		}

		for (const FHexEffectDef& Effect : Option.Effects)
		{
			switch (Effect.Type)
			{
			case EHexEffectType::LoseHP:
				P.MasterHP = FMath::Max(1.f, P.MasterHP - static_cast<float>(Effect.IntA));
				break;
			case EHexEffectType::LoseRemainingMove:
				P.MasterMoveRemaining = FMath::Max(0, P.MasterMoveRemaining - Effect.IntA);
				break;
			case EHexEffectType::LoseMagicUpTo:
				P.Mana = FMath::Max(0, P.Mana - Effect.IntA);
				break;
			case EHexEffectType::GainMagic:
				P.Mana += Effect.IntA;
				break;
			case EHexEffectType::GainExp:
				GainExp(M, P.Seat, Effect.IntA);
				break;
			case EHexEffectType::GainCharm:
				AddCharm(P, Effect.IntA);
				break;
			case EHexEffectType::GainLoyaltyOrCharm:
				if (!P.bHasServant || P.Servant.State.bInSpiritForm)
				{
					AddCharm(P, Effect.IntB);
				}
				else
				{
					HexServantCore::ApplyLoyaltyChange(P.Servant.State, static_cast<float>(Effect.IntA));
				}
				break;
			case EHexEffectType::GainRandomUnitToBench:
			{
				const TArray<FHexUnitDef>& Units = HexContent::GetUnitsByCost(Effect.IntA);
				if (Units.Num() > 0 && P.Bench.Num() < M.Rules.BenchSize)
				{
					const FHexUnitDef& Def = Units[M.MatchRng.RandRange(0, Units.Num() - 1)];
					FHexMatchUnit Unit = MakeRegularUnit(M, P.Seat, Def);
					Unit.PricePaid = 0;
					P.Units.Add(Unit);
					AddBenchUnitEntry(P, Unit);
				}
				break;
			}
			case EHexEffectType::GainRandomArmamentToBench:
			case EHexEffectType::GainRandomSpellToBench:
			{
				if (P.Bench.Num() >= M.Rules.BenchSize)
				{
					break;
				}
				const EHexShopCategory Wanted = Effect.Type == EHexEffectType::GainRandomArmamentToBench
					? EHexShopCategory::Armament : EHexShopCategory::Spell;
				TArray<int32> Eligible;
				const TArray<FHexShopItemDef>& Items = HexContent::GetShopPool();
				for (int32 i = 0; i < Items.Num(); ++i)
				{
					if (Items[i].Category == Wanted && Items[i].Tier == Effect.IntA)
					{
						Eligible.Add(i);
					}
				}
				if (Eligible.Num() > 0)
				{
					const FHexShopItemDef& Item = Items[Eligible[M.MatchRng.RandRange(0, Eligible.Num() - 1)]];
					AddBenchItemEntry(P, Wanted == EHexShopCategory::Armament ? EHexMatchBenchKind::Armament : EHexMatchBenchKind::Spell,
						Item.Id, Item.Tier, 0);
				}
				break;
			}
			case EHexEffectType::DamageOwnedServantOrMaster:
				if (P.bHasServant && !P.Servant.State.bInSpiritForm)
				{
					DamageOwnedServant(M, P, static_cast<float>(Effect.IntA), false);
				}
				else
				{
					P.MasterHP = FMath::Max(1.f, P.MasterHP - static_cast<float>(Effect.IntB));
				}
				break;
			default:
				// 事件解释器未覆盖的效果类型（内容表若新增）忽略并记日志。
				if (Effect.Type != EHexEffectType::None)
				{
					M.Log(FString::Printf(TEXT("事件效果类型 %d 尚未实现，已忽略"), static_cast<int32>(Effect.Type)));
				}
				break;
			}
		}
	}

	void ResolvePendingEventInternal(FHexMatch& M, int32 Seat, int32 OptionIndex, bool bForceDefault)
	{
		FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || !P->bHasPendingEvent)
		{
			return;
		}
		const FHexEventDef* Event = HexContent::FindEvent(P->PendingEvent.EventId);
		if (!Event)
		{
			P->bHasPendingEvent = false;
			P->PendingEvent = FHexMatchPendingEvent();
			return;
		}
		int32 UseOption = OptionIndex;
		FString FailReason;
		if (bForceDefault || !Event->Options.IsValidIndex(UseOption)
			|| !ValidateEventCosts(M, *P, Event->Options[UseOption], FailReason))
		{
			UseOption = FindDefaultEventOption(*Event);
		}
		if (Event->Options.IsValidIndex(UseOption))
		{
			// 再次校验默认项（正常内容表的默认项应始终可选）。
			ValidateEventCosts(M, *P, Event->Options[UseOption], FailReason);
			ApplyEventOptionInternal(M, *P, *Event, UseOption);
			M.Log(FString::Printf(TEXT("座位%d 处理事件 %s（选项%d）"), Seat, *Event->Id.ToString(), UseOption + 1));
		}
		P->bHasPendingEvent = false;
		P->PendingEvent = FHexMatchPendingEvent();
	}

	void ResolveAllPendingEvents(FHexMatch& M)
	{
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bHasPendingEvent)
			{
				ResolvePendingEventInternal(M, P.Seat, 0, true);
			}
		}
	}

	FName PickEventIdForMapType(FHexMatch& M, EHexEventType MapType)
	{
		EHexContentEventType Wanted;
		switch (MapType)
		{
		case EHexEventType::Opportunity: Wanted = EHexContentEventType::Opportunity; break;
		case EHexEventType::Calamity: Wanted = EHexContentEventType::Calamity; break;
		case EHexEventType::Mystery: Wanted = EHexContentEventType::Mystery; break;
		default: return FName();
		}
		TArray<int32> Eligible;
		const TArray<FHexEventDef>& Events = HexContent::GetAllEvents();
		for (int32 i = 0; i < Events.Num(); ++i)
		{
			if (Events[i].Type == Wanted)
			{
				Eligible.Add(i);
			}
		}
		if (Eligible.Num() == 0)
		{
			return FName();
		}
		return Events[Eligible[M.MatchRng.RandRange(0, Eligible.Num() - 1)]].Id;
	}

	/** P1 落点/路径进入格子：资源/高级资源首次触发，事件格弹出三选一。 */
	void TriggerOnEnter(FHexMatch& M, int32 Seat, const FHexCoord& Coord)
	{
		if (M.Phase != EHexMatchPhase::P1)
		{
			return;
		}
		FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated)
		{
			return;
		}
		FHexTile* Tile = FindTileMutable(M, Coord);
		if (!Tile || M.DestroyedCells.Contains(Coord))
		{
			return;
		}

		const bool bHigh = Tile->Kind == EHexTileKind::HighResource
			|| M.HighResourceCells.Contains(Coord)
			|| (Tile->Kind == EHexTileKind::Event && Tile->EventType == EHexEventType::AdvancedResource);
		if (bHigh || Tile->Kind == EHexTileKind::Resource)
		{
			if (!M.Rules.bEnableResourceCells)
			{
				return;
			}
			int32 Magic = bHigh ? M.Rules.HighResourceCellMagic : M.Rules.ResourceCellMagic;
			if (M.Rules.bEnableRegionBuff)
			{
				const FHexRegion* Region = FindRegionAt(M, Coord);
				if (Region && Region->Type == EHexRegionType::Harbor)
				{
					Magic += M.Rules.HarborResourceExtra;
				}
			}
			P->Mana += Magic;
			Tile->Kind = EHexTileKind::Normal;
			Tile->EventType = EHexEventType::None;
			M.HighResourceCells.Remove(Coord);
			M.Log(FString::Printf(TEXT("座位%d 触发%s资源格 +%d 魔力"), Seat, bHigh ? TEXT("高级") : TEXT(""), Magic));
			AddQuestProgress(M, Seat, EHexQuestTracker::ResourcesTriggeredByOwner, 1.f);
			return;
		}

		if (Tile->Kind == EHexTileKind::Event)
		{
			if (!M.Rules.bEnableEvents)
			{
				return;
			}
			const EHexEventType MapType = Tile->EventType;
			Tile->Kind = EHexTileKind::Normal;
			Tile->EventType = EHexEventType::None;
			const FName EventId = PickEventIdForMapType(M, MapType);
			if (EventId.IsNone())
			{
				M.Log(TEXT("事件格类型没有对应内容，已按普通格处理"));
				return;
			}
			if (P->bHasPendingEvent)
			{
				// v1 一次只保留一个弹窗；旧的按默认项自动处理。
				ResolvePendingEventInternal(M, Seat, 0, true);
			}
			P->bHasPendingEvent = true;
			P->PendingEvent.EventId = EventId;
			P->PendingEvent.Coord = Coord;
			P->PendingEvent.TimeRemaining = 10.f;
			M.Log(FString::Printf(TEXT("座位%d 触发事件 %s"), Seat, *EventId.ToString()));
			AddQuestProgress(M, Seat, EHexQuestTracker::EventsTriggeredByOwner, 1.f);
		}
	}

	// =========================================================================
	// 御主出局 / 圣杯 / 毁灭 / 空投 / 回合末结算
	// =========================================================================
	void RemoveSeatFromAlliance(FHexMatch& M, int32 Seat)
	{
		if (!M.Players.IsValidIndex(Seat - 1))
		{
			return;
		}
		FHexMatchPlayer& P = M.Players[Seat - 1];
		if (P.AllianceId == 0)
		{
			return;
		}
		for (int32 Index = 0; Index < M.Alliances.Num(); ++Index)
		{
			if (M.Alliances[Index].Id != P.AllianceId)
			{
				continue;
			}
			M.Alliances[Index].MemberSeats.Remove(Seat);
			if (M.Alliances[Index].MemberSeats.Num() < 2)
			{
				for (int32 Left : M.Alliances[Index].MemberSeats)
				{
					if (M.Players.IsValidIndex(Left - 1))
					{
						M.Players[Left - 1].AllianceId = 0;
					}
				}
				M.Alliances.RemoveAt(Index);
			}
			break;
		}
		P.AllianceId = 0;
	}

	bool CheckVictory(FHexMatch& M)
	{
		int32 AliveCount = 0;
		int32 LastAlive = 0;
		for (const FHexMatchPlayer& P : M.Players)
		{
			if (!P.bEliminated)
			{
				++AliveCount;
				LastAlive = P.Seat;
			}
		}
		if (AliveCount == 1)
		{
			FinishMatch(M, EHexVictoryType::OnlyMasterLeft, LastAlive);
			return true;
		}
		if (AliveCount == 0)
		{
			FinishMatch(M, EHexVictoryType::Draw, 0);
			return true;
		}
		if (M.Rules.bEnableGrail && M.bGrailRevealed && M.MapData.HasGrailTile())
		{
			const FHexCoord GrailCoord = M.MapData.GetGrailCoord();
			int32 Winner = 0;
			int32 BestLevel = -1;
			int32 BestCharm = -1;
			for (const FHexMatchPlayer& P : M.Players)
			{
				if (P.bEliminated || P.MasterCoord != GrailCoord)
				{
					continue;
				}
				if (P.Level > BestLevel || (P.Level == BestLevel && P.Charm > BestCharm)
					|| (P.Level == BestLevel && P.Charm == BestCharm && (Winner == 0 || P.Seat < Winner)))
				{
					Winner = P.Seat;
					BestLevel = P.Level;
					BestCharm = P.Charm;
				}
			}
			if (Winner != 0)
			{
				FinishMatch(M, EHexVictoryType::GrailArrival, Winner);
				return true;
			}
		}
		return false;
	}

	int32 PickHardCapWinner(const FHexMatch& M)
	{
		int32 Winner = 0;
		for (const FHexMatchPlayer& P : M.Players)
		{
			if (P.bEliminated)
			{
				continue;
			}
			if (Winner == 0)
			{
				Winner = P.Seat;
				continue;
			}
			const FHexMatchPlayer& Best = M.Players[Winner - 1];
			const int32 ServantA = P.bHasServant ? 1 : 0;
			const int32 ServantB = Best.bHasServant ? 1 : 0;
			if (ServantA != ServantB) { if (ServantA > ServantB) Winner = P.Seat; continue; }
			if (P.Level != Best.Level) { if (P.Level > Best.Level) Winner = P.Seat; continue; }
			if (P.Charm != Best.Charm) { if (P.Charm > Best.Charm) Winner = P.Seat; continue; }
			if (P.Mana != Best.Mana) { if (P.Mana > Best.Mana) Winner = P.Seat; continue; }
			if (P.Seat < Best.Seat) { Winner = P.Seat; }
		}
		return Winner;
	}

	void EliminateMaster(FHexMatch& M, int32 Seat, int32 KillerSeat, bool bEnvironmental)
	{
		if (!M.Players.IsValidIndex(Seat - 1))
		{
			return;
		}
		FHexMatchPlayer& P = M.Players[Seat - 1];
		if (P.bEliminated)
		{
			return;
		}

		// 奖励给最后一击者（环境造成的不给）。
		if (!bEnvironmental && KillerSeat >= 1 && KillerSeat <= M.PlayerCount && KillerSeat != Seat
			&& M.Players.IsValidIndex(KillerSeat - 1) && !M.Players[KillerSeat - 1].bEliminated)
		{
			FHexMatchPlayer& Killer = M.Players[KillerSeat - 1];
			Killer.Mana += 5;
			AddCharm(Killer, 10);
			GainExp(M, KillerSeat, 6);
			M.Log(FString::Printf(TEXT("座位%d 击杀座位%d 的御主：+5魔力 +6经验 +10魅力"), KillerSeat, Seat));
		}

		// 从者：实体→无主；灵体化→永久死亡。
		for (FHexMatchServant& Unowned : M.UnownedServants)
		{
			if (Unowned.PreviousOwnerSeat == Seat)
			{
				Unowned.State.LastMasterCharmAtDeath = static_cast<float>(FMath::Clamp(P.Charm, 0, 100));
				Unowned.PreviousOwnerSeat = 0;
			}
		}
		if (P.bHasServant)
		{
			if (P.Servant.State.bInSpiritForm)
			{
				P.Servant.State.bPermanentlyDead = true;
				P.Servant.State.bInSpiritForm = false;
				M.Log(FString::Printf(TEXT("座位%d 的灵体从者随御主阵亡而永久死亡"), Seat));
			}
			else
			{
				FHexMatchServant Unowned = P.Servant;
				HexServantCore::ApplyMasterDeath(Unowned.State, static_cast<float>(P.Charm), MakeServantRules(M.Rules));
				Unowned.UnownedSinceRound = M.Round;
				Unowned.PreviousOwnerSeat = 0;
				M.UnownedServants.Add(Unowned);
				M.Log(FString::Printf(TEXT("座位%d 的从者%s 变为无主（忠诚×0.6）"), Seat, *P.Servant.DefId.ToString()));
			}
			P.bHasServant = false;
		}

		// 场内部署/备战/商店/强化/魔力/令咒全部消失（结果字段保留此刻数值供统计）。
		P.Units.Reset();
		P.Bench.Reset();
		P.Shop.Reset();
		P.Augments.Reset();
		P.bHasRelic = false;
		P.bHasPendingEvent = false;
		P.PendingEvent = FHexMatchPendingEvent();
		P.CommandSpells = 0;
		P.bEliminated = true;
		P.MasterHP = 0.f;
		P.EliminatedRound = M.Round;
		RemoveSeatFromAlliance(M, Seat);
		for (int32 i = 0; i < P.KnownMaster.Num(); ++i)
		{
			P.KnownMaster[i] = 0;
		}
		M.Log(FString::Printf(TEXT("座位%d 御主出局（R%d）"), Seat, M.Round));
	}

	/** 对局的 P3 战斗模拟：构造并调用 HexCombat::ExecuteBattle，再把结果写回对局状态。 */
	const FHexCombatUnitResult* FindCombatUnitResult(const FHexCombatResult& R, int32 Uid)
	{
		for (const FHexCombatUnitResult& U : R.Units)
		{
			if (U.UnitId == Uid)
			{
				return &U;
			}
		}
		return nullptr;
	}

	int32 FindEliteIndexByUid(const FHexMatch& M, int32 Uid)
	{
		for (int32 i = 0; i < M.Elites.Num(); ++i)
		{
			if (M.Elites[i].Uid == Uid)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	int32 FindPlayerIndexByMasterUid(const FHexMatch& M, int32 Uid)
	{
		for (int32 i = 0; i < M.Players.Num(); ++i)
		{
			if (M.Players[i].MasterUid == Uid)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	int32 FindPlayerIndexByUidInBattle(const FHexMatch& M, const FHexCombatResult& R, int32 Uid)
	{
		const FHexCombatUnitResult* CR = FindCombatUnitResult(R, Uid);
		if (!CR || CR->OwnerPlayerId < 1 || CR->OwnerPlayerId > M.PlayerCount)
		{
			return INDEX_NONE;
		}
		return CR->OwnerPlayerId - 1;
	}

	int32 ServantVisionBaseForCombat(const FHexMatch& M, const FHexMatchPlayer& P, const FHexMatchServant& S, const FHexCoord& Coord, bool bMasterSource)
	{
		int32 Base = S.VisionCells;
		if (bMasterSource)
		{
			Base = M.Rules.MasterVision;
		}
		if (M.Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = FindRegionAt(M, Coord);
			if (Region && (Region->Type == EHexRegionType::Park || Region->Type == EHexRegionType::Grail))
			{
				++Base;
			}
		}
		if (HasAugment(P, AugHoundNose))
		{
			++Base;
		}
		if (bMasterSource && HasAugment(P, AugStreetLamp))
		{
			++Base;
		}
		return FMath::Max(0, Base);
	}

	void FillCombatUnitFromRegular(FHexMatch& M, const FHexMatchPlayer& P, const FHexMatchUnit& U, int32 PlayerFactionId, FHexCombatInput& In)
	{
		FHexCombatUnit CU;
		CU.UnitId = U.Uid;
		CU.OwnerPlayerId = P.Seat;
		CU.FactionId = PlayerFactionId;
		CU.Kind = EHexCombatUnitKind::Regular;
		CU.Position = HexToCombatPos(U.Coord);
		CU.HP = FMath::Max(0.f, U.HP);
		CU.MaxHP = FMath::Max(1.f, U.MaxHP);
		CU.ATK = U.ATK * U.P3AttackMultiplier;
		CU.Range = static_cast<float>(U.RangeCells);
		CU.MoveSpeed = U.MoveSpeed;
		CU.AttackInterval = U.AttackInterval;
		CU.Shield = U.Shield;
		CU.DamageReduction = U.DamageReduction;
		CU.DamageVsServantBonus = U.DamageVsServantBonus;
		CU.bSurviveLethalUsed = U.bSurviveLethalUsed;
		if (const FHexUnitDef* Def = HexContent::FindUnit(U.DefId))
		{
			const FHexEffectDef& Trait = Def->Trait;
			switch (Trait.Type)
			{
			case EHexEffectType::DeathExplodeNearest:
				CU.DeathExplodeDamage = static_cast<float>(Trait.IntA);
				CU.DeathExplodeRangeCells = Trait.IntB;
				break;
			case EHexEffectType::SurviveLethalOncePerGame:
				CU.bSurviveLethalOncePerGame = true;
				break;
			case EHexEffectType::OnHitIncreaseDamageTaken:
				CU.OnHitDamageTakenBonus = Trait.ValueA;
				CU.OnHitMaxStacks = Trait.IntA;
				break;
			case EHexEffectType::RegionConditionalRangeSpeed:
			{
				const FHexRegion* Region = FindRegionAt(M, U.Coord);
				const FHexRegionDef* RegionDef = Region ? ContentRegionDefForType(Region->Type) : nullptr;
				if (RegionDef && RegionDef->Id == Trait.RefId)
				{
					CU.Range += static_cast<float>(Trait.IntA);
					CU.MoveSpeed *= (1.f + Trait.ValueA);
				}
				break;
			}
			case EHexEffectType::FarDamageBonus:
				CU.FarDamageBonus = Trait.ValueA;
				CU.FarDamageRangeCells = Trait.IntA;
				break;
			case EHexEffectType::HealOnKillPercent:
				CU.HealOnKillPercent = Trait.ValueA;
				break;
			case EHexEffectType::LethalImmuneOncePerP3:
				CU.bLethalImmuneOncePerP3 = true;
				CU.LethalImmuneHealPercent = Trait.ValueA;
				break;
			default:
				break;
			}
		}
		int32 Vision = U.VisionCells;
		if (M.Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = FindRegionAt(M, U.Coord);
			if (Region && (Region->Type == EHexRegionType::Park || Region->Type == EHexRegionType::Grail))
			{
				++Vision;
			}
		}
		if (HasAugment(P, AugHoundNose))
		{
			++Vision;
		}
		CU.VisionRadius = static_cast<float>(FMath::Max(0, Vision));
		CU.HeightLayer = HeightAt(M, U.Coord);
		In.Units.Add(CU);
	}

	void FillCombatUnitFromServant(FHexMatch& M, const FHexMatchPlayer& P, const FHexMatchServant& S, int32 PlayerFactionId, FHexCombatInput& In)
	{
		FHexCombatUnit CU;
		CU.UnitId = S.Uid;
		CU.OwnerPlayerId = P.Seat;
		CU.FactionId = PlayerFactionId;
		CU.Kind = EHexCombatUnitKind::Servant;
		CU.Position = HexToCombatPos(S.Coord);
		CU.HP = FMath::Max(0.f, S.State.HP);
		CU.MaxHP = FMath::Max(1.f, S.State.MaxHP);
		CU.ATK = S.ATK * S.P3AttackMultiplier * (S.bForcedThisRound ? 1.3f : 1.f);
		CU.Range = static_cast<float>(S.RangeCells);
		CU.MoveSpeed = S.MoveSpeed;
		CU.AttackInterval = S.AttackInterval * (S.bForcedThisRound ? 0.8f : 1.f);
		CU.Shield = S.Shield;
		CU.DamageReduction = FMath::Clamp(S.DamageReduction + (S.bForcedThisRound ? 0.2f : 0.f), 0.f, 0.8f);
		CU.DamageVsServantBonus = S.DamageVsServantBonus;
		CU.ForcedTargetUnitId = S.bForcedThisRound ? S.ForceTargetUid : INDEX_NONE;
		CU.VisionRadius = static_cast<float>(ServantVisionBaseForCombat(M, P, S, S.Coord, false));
		CU.HeightLayer = HeightAt(M, S.Coord);
		if (const FHexServantDef* Def = FindServantDef(S.DefId))
		{
			for (const FHexSkillDef& PassiveSkill : Def->Skills)
			{
				if (!PassiveSkill.bPassive)
				{
					continue;
				}
				for (const FHexEffectDef& Effect : PassiveSkill.Effects)
				{
					if (Effect.Type == EHexEffectType::PassiveFirstHitDamageReduction)
					{
						CU.FirstHitDamageReduction += Effect.ValueA;
					}
					else if (Effect.Type == EHexEffectType::PassiveFirstAttackMultiplier)
					{
						CU.FirstAttackMultiplier *= Effect.ValueA;
					}
				}
			}
		}
		In.Units.Add(CU);
	}

	void FillCombatUnitFromMaster(FHexMatch& M, const FHexMatchPlayer& P, int32 FactionId, FHexCombatInput& In)
	{
		FHexCombatUnit CU;
		CU.UnitId = P.MasterUid;
		CU.OwnerPlayerId = P.Seat;
		CU.FactionId = FactionId;
		CU.Kind = EHexCombatUnitKind::Master;
		CU.Position = HexToCombatPos(P.MasterCoord);
		CU.HP = FMath::Max(0.f, P.MasterHP);
		CU.MaxHP = FMath::Max(1.f, P.MasterMaxHP);
		CU.ATK = 0.f;
		CU.Range = 0.f;
		CU.MoveSpeed = 0.f;
		CU.Shield = P.MasterShield;
		CU.DamageReduction = FMath::Clamp(P.MasterDamageReduction, 0.f, 0.8f);
		int32 Vision = M.Rules.MasterVision;
		if (M.Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = FindRegionAt(M, P.MasterCoord);
			if (Region && (Region->Type == EHexRegionType::Park || Region->Type == EHexRegionType::Grail))
			{
				++Vision;
			}
		}
		if (HasAugment(P, AugHoundNose))
		{
			++Vision;
		}
		if (HasAugment(P, AugStreetLamp))
		{
			++Vision;
		}
		CU.VisionRadius = static_cast<float>(FMath::Max(0, Vision));
		CU.HeightLayer = HeightAt(M, P.MasterCoord);
		CU.bHiddenFromEnemies = false;
		uint32 Mask = 0;
		for (int32 ObserverSeat = 1; ObserverSeat <= M.PlayerCount; ++ObserverSeat)
		{
			if (M.Players.IsValidIndex(ObserverSeat - 1) && !M.Players[ObserverSeat - 1].bEliminated
				&& PlayerKnowsSeat(M.Players[ObserverSeat - 1], P.Seat))
			{
				Mask |= (uint32(1) << static_cast<uint32>(ObserverSeat - 1));
			}
		}
		if (P.bActivelyExposed || !M.Rules.bEnableMasterReveal)
		{
			Mask |= (uint32(1) << 31);
		}
		CU.TargetableByMask = Mask;
		In.Units.Add(CU);
	}

	void FillCombatUnitFromElite(FHexMatch& M, FHexMatchElite& E, FHexCombatInput& In)
	{
		FHexCombatUnit CU;
		CU.UnitId = E.Uid;
		CU.OwnerPlayerId = 0;
		CU.FactionId = 0;
		CU.Kind = EHexCombatUnitKind::Regular;
		CU.bIsElite = true;
		CU.Position = HexToCombatPos(E.Coord);
		CU.HP = FMath::Max(0.f, E.HP);
		CU.MaxHP = FMath::Max(1.f, E.MaxHP);
		CU.ATK = E.ATK;
		CU.Range = static_cast<float>(E.RangeCells);
		CU.MoveSpeed = E.MoveSpeed;
		CU.AttackInterval = E.AttackInterval;
		CU.VisionRadius = static_cast<float>(FMath::Max(0, E.VisionCells));
		CU.HeightLayer = HeightAt(M, E.Coord);
		In.Units.Add(CU);
	}

	void SyncCombatResult(FHexMatch& M, const FHexCombatResult& R)
	{
		// 1) 击败/击倒奖励（从 Downed 事件读取最后一击者）。
		for (const FHexCombatEvent& Event : R.Events)
		{
			if (Event.Type != EHexCombatEventType::Downed)
			{
				continue;
			}
			const FHexCombatUnitResult* TargetResult = FindCombatUnitResult(R, Event.TargetUnitId);
			const FHexCombatUnitResult* ActorResult = FindCombatUnitResult(R, Event.ActorUnitId);
			if (!TargetResult || !ActorResult)
			{
				continue;
			}
			const int32 TargetOwner = TargetResult->OwnerPlayerId;
			const int32 ActorOwner = ActorResult->OwnerPlayerId;
			if (ActorOwner < 1 || ActorOwner > M.PlayerCount || ActorOwner == TargetOwner)
			{
				continue;
			}
			if (M.Players[ActorOwner - 1].bEliminated)
			{
				continue;
			}
			FHexMatchPlayer& ActorPlayer = M.Players[ActorOwner - 1];
			{
				float OnKillMagic = 0.f;
				if (ActorResult->Kind == EHexCombatUnitKind::Regular)
				{
					for (const FHexMatchUnit& Unit : ActorPlayer.Units)
					{
						if (Unit.Uid == ActorResult->UnitId)
						{
							OnKillMagic = Unit.OnKillGainMagic;
							break;
						}
					}
				}
				else if (ActorResult->Kind == EHexCombatUnitKind::Servant && ActorPlayer.bHasServant
					&& ActorPlayer.Servant.Uid == ActorResult->UnitId)
				{
					OnKillMagic = ActorPlayer.Servant.OnKillGainMagic;
				}
				if (OnKillMagic > 0.f)
				{
					ActorPlayer.Mana += FMath::RoundToInt(OnKillMagic);
				}
			}
			const int32 EliteIndex = FindEliteIndexByUid(M, Event.TargetUnitId);
			if (EliteIndex != INDEX_NONE)
			{
				if (Event.EndState == EHexCombatEndState::Dead)
				{
					ActorPlayer.Mana += M.Elites[EliteIndex].RewardMagic;
					GainExp(M, ActorOwner, M.Elites[EliteIndex].RewardExp);
					M.Log(FString::Printf(TEXT("座位%d 击败精英 %s"), ActorOwner, *M.Elites[EliteIndex].DefId.ToString()));
				}
				continue;
			}
			if (TargetResult->Kind == EHexCombatUnitKind::Regular && M.Players.IsValidIndex(TargetOwner - 1)
				&& !M.Players[TargetOwner - 1].bEliminated)
			{
				for (const FHexMatchUnit& Unit : M.Players[TargetOwner - 1].Units)
				{
					if (Unit.Uid == TargetResult->UnitId)
					{
						if (const FHexUnitDef* Def = HexContent::FindUnit(Unit.DefId))
						{
							if (Def->Trait.Type == EHexEffectType::DeathGrantMagic)
							{
								M.Players[TargetOwner - 1].Mana += Def->Trait.IntA;
							}
						}
						break;
					}
				}
			}
			if (TargetResult->Kind == EHexCombatUnitKind::Regular && Event.EndState == EHexCombatEndState::Dead)
			{
				ActorPlayer.Mana += 1;
				GainExp(M, ActorOwner, 1);
			}
			else if (TargetResult->Kind == EHexCombatUnitKind::Servant)
			{
				if (Event.EndState == EHexCombatEndState::SpiritForm && M.Rules.bEnableSpiritForm)
				{
					ActorPlayer.Mana += 3;
					GainExp(M, ActorOwner, 3);
					AddCharm(ActorPlayer, 2);
					M.Log(FString::Printf(TEXT("座位%d 使敌方从者进入灵体化：+3魔力 +3经验 +2魅力"), ActorOwner));
				}
				else if (Event.EndState == EHexCombatEndState::PermanentDeath)
				{
					GainExp(M, ActorOwner, 2);
				}
			}
			if (ActorResult->Kind == EHexCombatUnitKind::Servant
				&& (TargetResult->Kind == EHexCombatUnitKind::Regular || TargetResult->Kind == EHexCombatUnitKind::Servant))
			{
				AddQuestProgress(M, ActorOwner, EHexQuestTracker::KillsByServant, 1.f);
			}
		}

		// 2) 非御主单位：常规弈子死亡离场/存活回血；从者实体→灵体化。
		for (const FHexCombatUnitResult& CR : R.Units)
		{
			if (CR.Kind == EHexCombatUnitKind::Master)
			{
				continue;
			}
			if (CR.Kind == EHexCombatUnitKind::Servant)
			{
				for (FHexMatchPlayer& P : M.Players)
				{
					if (!P.bHasServant || P.Servant.Uid != CR.UnitId)
					{
						continue;
					}
					if (CR.EndState == EHexCombatEndState::Alive)
					{
						P.Servant.State.HP = FMath::Clamp(CR.RemainingHP, 0.f, FMath::Max(1.f, P.Servant.State.MaxHP));
					}
					else if (CR.EndState == EHexCombatEndState::SpiritForm)
					{
						// 用 Combat 模块的从者状态规则触发灵体化（忠诚-5、回合数、恢复回合）。
						DamageOwnedServant(M, P, P.Servant.State.HP + 1.f, false);
					}
					else
					{
						PermanentlyKillOwnedServant(P);
					}
					break;
				}
				continue;
			}

			const int32 EliteIndex = FindEliteIndexByUid(M, CR.UnitId);
			if (EliteIndex != INDEX_NONE)
			{
				if (CR.EndState == EHexCombatEndState::Dead)
				{
					M.Elites[EliteIndex].bAlive = false;
					M.Elites[EliteIndex].HP = 0.f;
				}
				else
				{
					M.Elites[EliteIndex].HP = FMath::Max(0.f, CR.RemainingHP);
				}
				continue;
			}

			for (FHexMatchPlayer& P : M.Players)
			{
				int32 UnitIndex = INDEX_NONE;
				for (int32 i = 0; i < P.Units.Num(); ++i)
				{
					if (P.Units[i].Uid == CR.UnitId)
					{
						UnitIndex = i;
						break;
					}
				}
				if (UnitIndex == INDEX_NONE)
				{
					continue;
				}
				if (CR.EndState == EHexCombatEndState::Dead)
				{
					P.Units.RemoveAt(UnitIndex);
				}
				else
				{
					P.Units[UnitIndex].HP = FMath::Clamp(CR.RemainingHP, 0.f, FMath::Max(1.f, P.Units[UnitIndex].MaxHP));
					if (CR.bUsedSurviveLethal)
					{
						P.Units[UnitIndex].bSurviveLethalUsed = true;
					}
				}
				break;
			}
		}

		// 3) 御主：先找出击杀者，再处理出局（从者/常规已在上面处理完 → 先从者后御主）。
		for (const FHexCombatUnitResult& CR : R.Units)
		{
			if (CR.Kind != EHexCombatUnitKind::Master)
			{
				continue;
			}
			const int32 PlayerIndex = FindPlayerIndexByMasterUid(M, CR.UnitId);
			if (PlayerIndex == INDEX_NONE)
			{
				continue;
			}
			FHexMatchPlayer& P = M.Players[PlayerIndex];
			if (CR.EndState == EHexCombatEndState::Alive)
			{
				P.MasterHP = FMath::Clamp(CR.RemainingHP, 0.f, FMath::Max(1.f, P.MasterMaxHP));
				continue;
			}
			int32 KillerSeat = 0;
			for (const FHexCombatEvent& Event : R.Events)
			{
				if (Event.Type == EHexCombatEventType::Downed && Event.TargetUnitId == CR.UnitId)
				{
					const int32 ActorOwner = FindPlayerIndexByUidInBattle(M, R, Event.ActorUnitId);
					if (ActorOwner != INDEX_NONE && M.Players[ActorOwner].Seat != P.Seat)
					{
						KillerSeat = M.Players[ActorOwner].Seat;
					}
					break;
				}
			}
			EliminateMaster(M, P.Seat, KillerSeat, false);
		}

		// 4) 三阶段伤害参与经验：每名存活玩家本回合最多 +1。
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bEliminated)
			{
				continue;
			}
			bool bDealtDamage = false;
			for (const FHexCombatUnitResult& CR : R.Units)
			{
				if (CR.OwnerPlayerId == P.Seat && CR.Kind != EHexCombatUnitKind::Master && CR.DamageDealt > 0.f)
				{
					bDealtDamage = true;
					break;
				}
			}
			if (bDealtDamage)
			{
				GainExp(M, P.Seat, 1);
			}
		}
	}

	FHexCombatSettings MakeCombatSettings(const FHexMatch& M)
	{
		FHexCombatSettings Settings;
		Settings.TimeLimitSeconds = M.GetPhaseDuration(EHexMatchPhase::P3, M.Round);
		Settings.FixedTimeStepSeconds = 0.05f;
		Settings.AttackIntervalSeconds = 1.0f;
		Settings.HeightRangePenaltyPerLevel = 0.10f;
		Settings.HeightVisionPenaltyPerLevelCells = 1.f;
		Settings.CellSize = 1.f;
		Settings.bAutoTargetSpiritFormServants = false;
		Settings.bShuffleActivationOrder = true;
		Settings.bRecordEvents = true;
		Settings.bUseFactionVisionUnion = true;
		Settings.bRuleTargeting = true;
		Settings.bPreferSameClass = true;
		Settings.bUseKnowledgeMaskForMasters = true;
		Settings.bKeepTargetUntilInvalid = true;
		Settings.bEndWhenOneSideRemains = true;
		return Settings;
	}

	bool SimulateCombatForRound(FHexMatch& M)
	{
		M.bCombatSimulatedThisRound = false;
		if (!M.Rules.bEnableAutoBattle)
		{
			M.Log(TEXT("bEnableAutoBattle=false：跳过三阶段战斗模拟"));
			return false;
		}
		FHexCombatInput In;
		In.Settings = MakeCombatSettings(M);
		In.RandomSeed = M.Seed + M.Round * 7919 + 17;
		const bool bPvP = M.Rules.bEnablePvP;

		for (const FHexMatchPlayer& P : M.Players)
		{
			if (P.bEliminated)
			{
				continue;
			}
			const int32 Faction = bPvP ? GetFactionIdForSeat(M, P.Seat) : -1;
			FillCombatUnitFromMaster(M, P, Faction, In);
			for (const FHexMatchUnit& U : P.Units)
			{
				if (U.bDeployed && U.HP > 0.f)
				{
					FillCombatUnitFromRegular(M, P, U, Faction, In);
				}
			}
			if (P.bHasServant && !P.Servant.State.bInSpiritForm && !P.Servant.State.bPermanentlyDead && P.Servant.State.HP > 0.f)
			{
				FillCombatUnitFromServant(M, P, P.Servant, Faction, In);
			}
			if (bPvP)
			{
				FHexCombatSideCommand Cmd;
				Cmd.PlayerId = P.Seat;
				Cmd.PreferredEnemyPlayerId = P.PreferredEnemySeat;
				Cmd.TargetPriority = static_cast<EHexCombatTargetPriority>(P.AttackPriority);
				In.Commands.Add(Cmd);
			}
		}
		if (M.Rules.bEnablePvE)
		{
			for (FHexMatchElite& E : M.Elites)
			{
				if (E.bAlive && E.HP > 0.f)
				{
					FillCombatUnitFromElite(M, E, In);
				}
			}
		}
		if (In.Units.Num() == 0)
		{
			return false;
		}
		// 只有精英 + 关闭 PvE 的情况已排除；若只有一个阵营，战斗也只是空转。
		const FHexCombatResult CombatResult = HexCombat::ExecuteBattle(In);
		M.LastCombatResult = CombatResult;
		M.bCombatSimulatedThisRound = true;
		M.Log(FString::Printf(TEXT("三阶段战斗模拟完成：%d 个参战单位，%d 条事件，%.2fs"), In.Units.Num(), CombatResult.Events.Num(), CombatResult.ElapsedSeconds));
		return true;
	}

	void ApplyCombatResultNow(FHexMatch& M)
	{
		if (M.bCombatAppliedThisRound || !M.bCombatSimulatedThisRound)
		{
			return;
		}
		SyncCombatResult(M, M.LastCombatResult);
		M.bCombatAppliedThisRound = true;
		M.bBattleResolvedThisRound = true;
		M.Log(TEXT("三阶段战斗结果已写回"));
	}

	void ApplyP3StartPassives(FHexMatch& M)
	{
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bEliminated || !P.bHasServant || P.Servant.State.bInSpiritForm || P.Servant.State.bPermanentlyDead)
			{
				continue;
			}
			const FHexServantDef* Def = FindServantDef(P.Servant.DefId);
			if (Def)
			{
				for (int32 SkillIndex = 0; SkillIndex < Def->Skills.Num() && SkillIndex <= 2; ++SkillIndex)
				{
					const FHexSkillDef& Skill = Def->Skills[SkillIndex];
					for (const FHexEffectDef& Effect : Skill.Effects)
					{
						if (Effect.Type == EHexEffectType::PassiveShieldMasterAtP3)
						{
							const int32 ShieldRange = P.Servant.SkillShieldRangeOverride[SkillIndex] > 0
								? P.Servant.SkillShieldRangeOverride[SkillIndex] : Effect.IntA;
							const int32 ShieldAmount = P.Servant.SkillShieldAmountOverride[SkillIndex] > 0
								? P.Servant.SkillShieldAmountOverride[SkillIndex] : Effect.IntB;
							if (HexMap::Distance(P.MasterCoord, P.Servant.Coord) <= ShieldRange)
							{
								P.MasterShield += ShieldAmount;
								M.Log(FString::Printf(TEXT("座位%d 的从者被动给御主 +%d 护盾（%d 格内）"),
									P.Seat, ShieldAmount, ShieldRange));
							}
						}
					}
				}
			}
			if (P.Servant.MasterAuraReduction > 0.f && P.Servant.MasterAuraRange > 0
				&& HexMap::Distance(P.MasterCoord, P.Servant.Coord) <= P.Servant.MasterAuraRange)
			{
				P.MasterDamageReduction = FMath::Clamp(P.MasterDamageReduction + P.Servant.MasterAuraReduction, 0.f, 0.80f);
				M.Log(FString::Printf(TEXT("座位%d 的从者守护光环：御主本回合受伤 -%d%%"),
					P.Seat, FMath::RoundToInt(P.Servant.MasterAuraReduction * 100.f)));
			}
		}
	}

	void ApplyAirdropForRound(FHexMatch& M, int32 Round)
	{
		if (!M.Rules.bEnableAirdrop)
		{
			return;
		}
		const FHexAirdropRound* RoundPlan = nullptr;
		for (const FHexAirdropRound& Plan : M.MapData.Airdrop.Rounds)
		{
			if (Plan.Round == Round)
			{
				RoundPlan = &Plan;
				break;
			}
		}
		if (!RoundPlan)
		{
			return;
		}

		if (M.Rules.bEnableAirdropCellMarking)
		{
			for (const FHexTileKindChange& Change : RoundPlan->TileChanges)
			{
				FHexTile* Tile = FindTileMutable(M, Change.Coord);
				if (!Tile || M.DestroyedCells.Contains(Change.Coord) || M.PreviewCells.Contains(Change.Coord)
					|| M.SpawnCells.Contains(Change.Coord) || Tile->bIsSpawnCandidate
					|| IsGrailCell(M, Change.Coord) || IsGrailRegion(M, Change.Coord)
					|| AnyEntityAt(M, Change.Coord) || FindEliteIndexAt(M, Change.Coord) != INDEX_NONE
					|| Tile->Kind != EHexTileKind::Normal)
				{
					continue;
				}
				if (Change.NewKind == EHexTileKind::HighResource)
				{
					Tile->Kind = EHexTileKind::HighResource;
					Tile->EventType = EHexEventType::None;
					M.HighResourceCells.Add(Change.Coord);
				}
				else if (Change.NewKind == EHexTileKind::Event && Change.NewEventType == EHexEventType::AdvancedResource)
				{
					// 旧版地图计划的兼容：AdvancedResource 事件格在新版里是高级资源格。
					Tile->Kind = EHexTileKind::HighResource;
					Tile->EventType = EHexEventType::None;
					M.HighResourceCells.Add(Change.Coord);
				}
				else
				{
					Tile->Kind = Change.NewKind;
					Tile->EventType = Change.NewEventType;
					M.HighResourceCells.Remove(Change.Coord);
				}
			}
		}

		if (RoundPlan->bHasAirdrop && M.Rules.bEnableAirdropMonsters)
		{
			// 空投计划已按内容表预选了精英格；运行时再检查是否被单位占用。
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				const bool bStrong = Pass == 0;
				const TArray<FHexCoord>& SpawnCoords = bStrong
					? RoundPlan->Event.EliteStrongSpawnCoords : RoundPlan->Event.EliteNormalSpawnCoords;
				const int32 SpawnCount = bStrong ? RoundPlan->Event.EliteStrongCount : RoundPlan->Event.EliteNormalCount;
				const FName EliteId = bStrong ? FName(TEXT("Elite_CrystalColossus")) : FName(TEXT("Elite_NightWatch"));
				const FHexEliteDef* Def = HexContent::FindElite(EliteId);
				if (!Def)
				{
					continue;
				}
				for (int32 i = 0; i < SpawnCoords.Num() && i < SpawnCount; ++i)
				{
					const FHexCoord Candidate = SpawnCoords[i];
					FHexTile* Tile = FindTileMutable(M, Candidate);
					if (!Tile || Tile->Kind != EHexTileKind::Normal || M.DestroyedCells.Contains(Candidate)
						|| M.PreviewCells.Contains(Candidate) || M.SpawnCells.Contains(Candidate)
						|| IsGrailRegion(M, Candidate) || AnyEntityAt(M, Candidate)
						|| FindEliteIndexAt(M, Candidate) != INDEX_NONE)
					{
						continue;
					}
					FHexMatchElite Elite;
					Elite.Uid = M.NextUid++;
					Elite.DefId = Def->Id;
					Elite.Coord = Candidate;
					Elite.HP = Elite.MaxHP = Def->HP;
					Elite.ATK = Def->ATK;
					Elite.VisionCells = Def->Vision;
					Elite.RangeCells = Def->RangeCells;
					Elite.MoveSpeed = Def->MoveSpeed;
					Elite.AttackInterval = Def->AttackInterval;
					Elite.RewardMagic = Def->RewardMagic;
					Elite.RewardExp = Def->RewardExp;
					Elite.bAlive = true;
					M.Elites.Add(Elite);
					M.Log(FString::Printf(TEXT("空投精英 %s 生成于 (%d,%d)"), *Def->Name, Candidate.Q, Candidate.R));
				}
			}
		}
	}

	void ExecuteDestructionAndPressure(FHexMatch& M)
	{
		TArray<FHexCoord> Cells;
		for (const FHexCoord& Coord : M.PreviewCells)
		{
			Cells.Add(Coord);
		}
		Cells.Sort([](const FHexCoord& A, const FHexCoord& B)
		{
			return A.Q != B.Q ? A.Q < B.Q : A.R < B.R;
		});
		for (const FHexCoord& Coord : Cells)
		{
			const FHexTile* Tile = FindTile(M, Coord);
			if (!Tile || M.DestroyedCells.Contains(Coord) || M.SpawnCells.Contains(Coord)
				|| IsGrailCell(M, Coord) || IsGrailRegion(M, Coord))
			{
				continue;
			}
			M.DestroyedCells.Add(Coord);
			M.HighResourceCells.Remove(Coord);

			// 先结算格内非御主单位（含从者、无主、精英），再结算御主出局。
			for (FHexMatchPlayer& P : M.Players)
			{
				for (int32 i = P.Units.Num() - 1; i >= 0; --i)
				{
					if (P.Units[i].bDeployed && P.Units[i].Coord == Coord)
					{
						P.Units.RemoveAt(i);
					}
				}
				if (P.bHasServant && P.Servant.Coord == Coord)
				{
					// 格毁：实体/灵体从者都直接永久死亡，不触发阵亡特性，无奖励。
					P.Servant.State.bPermanentlyDead = true;
					P.Servant.State.bInSpiritForm = false;
					P.Servant.State.SpiritFormRoundsRemaining = 0;
					P.bHasServant = false;
					M.Log(FString::Printf(TEXT("毁灭格带走座位%d 的从者"), P.Seat));
				}
			}
			for (int32 i = M.UnownedServants.Num() - 1; i >= 0; --i)
			{
				if (M.UnownedServants[i].Coord == Coord)
				{
					M.UnownedServants.RemoveAt(i);
				}
			}
			for (FHexMatchElite& E : M.Elites)
			{
				if (E.bAlive && E.Coord == Coord)
				{
					E.bAlive = false;
					E.HP = 0.f;
				}
			}
			for (int32 Seat = 1; Seat <= M.PlayerCount; ++Seat)
			{
				if (M.Players.IsValidIndex(Seat - 1) && !M.Players[Seat - 1].bEliminated && M.Players[Seat - 1].MasterCoord == Coord)
				{
					EliminateMaster(M, Seat, INDEX_NONE, true);
				}
			}
		}
		M.PreviewCells.Reset();

		// R17 起（Grail + GrailPush）：圣杯区外的存活御主每回合末受真实伤害。
		if (M.Rules.bEnableGrail && M.Rules.bEnableGrailPush && M.Round >= M.Rules.GrailPressureRound)
		{
			for (int32 Seat = 1; Seat <= M.PlayerCount; ++Seat)
			{
				if (!M.Players.IsValidIndex(Seat - 1) || M.Players[Seat - 1].bEliminated)
				{
					continue;
				}
				FHexMatchPlayer& P = M.Players[Seat - 1];
				const FHexRegion* Region = FindRegionAt(M, P.MasterCoord);
				if (Region && Region->Type == EHexRegionType::Grail)
				{
					continue;
				}
				P.MasterHP -= static_cast<float>(FMath::Max(0, M.Rules.PressureDamage));
				if (P.MasterHP <= 0.f)
				{
					EliminateMaster(M, Seat, INDEX_NONE, true);
				}
			}
			M.Log(TEXT("圣杯压迫：圣杯区外御主受到真实伤害"));
		}
	}

	void ApplyRoundEndSettlement(FHexMatch& M)
	{
		// 2) 恢复：常规弈子/实体从者回满；御主 +2（开关）与区域回血。
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bEliminated)
			{
				continue;
			}
			for (FHexMatchUnit& U : P.Units)
			{
				if (U.bDeployed)
				{
					U.HP = U.MaxHP;
				}
			}
			if (P.bHasServant && !P.Servant.State.bInSpiritForm && !P.Servant.State.bPermanentlyDead)
			{
				P.Servant.State.HP = P.Servant.State.MaxHP;
			}
			if (M.Rules.bEnableMasterRegen)
			{
				HealMaster(P, static_cast<float>(M.Rules.MasterRegenPerRound));
			}
			if (M.Rules.bEnableRegionBuff)
			{
				const FHexRegion* Region = FindRegionAt(M, P.MasterCoord);
				if (Region && (Region->Type == EHexRegionType::Park || Region->Type == EHexRegionType::Grail))
				{
					const FHexRegionDef* Def = ContentRegionDefForType(Region->Type);
					if (Def && Def->BonusValue2 > 0)
					{
						HealMaster(P, static_cast<float>(Def->BonusValue2));
					}
				}
			}
		}

		// 3) 回合末效果：冷却 -1、无主计时、EscortRounds 任务进度。
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bHasServant)
			{
				for (int32 i = 0; i < 3; ++i)
				{
					P.Servant.SkillCooldown[i] = FMath::Max(0, P.Servant.SkillCooldown[i] - 1);
				}
			}
		}
		for (FHexMatchPlayer& P : M.Players)
		{
			if (!P.bEliminated && P.bHasServant && !P.Servant.State.bInSpiritForm && !P.Servant.State.bPermanentlyDead
				&& HexMap::Distance(P.MasterCoord, P.Servant.Coord) <= 2)
			{
				AddQuestProgress(M, P.Seat, EHexQuestTracker::EscortRounds, 1.f);
			}
		}
		for (FHexMatchServant& S : M.UnownedServants)
		{
			for (int32 i = 0; i < 3; ++i)
			{
				S.SkillCooldown[i] = FMath::Max(0, S.SkillCooldown[i] - 1);
			}
		}
		for (int32 i = M.UnownedServants.Num() - 1; i >= 0; --i)
		{
			const FHexMatchServant& S = M.UnownedServants[i];
			if (S.UnownedSinceRound != INDEX_NONE && M.Round >= S.UnownedSinceRound + FMath::Max(0, M.Rules.UnownedRounds))
			{
				M.Log(FString::Printf(TEXT("无主从者 %s 到期消散"), *S.DefId.ToString()));
				M.UnownedServants.RemoveAt(i);
			}
		}

		// 4) 收入：基础 → 区域平分 → 利息（未移动才有）。
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bEliminated)
			{
				continue;
			}
			P.Mana += M.Rules.BaseIncome;
			if (M.Rules.bEnableRegionShare)
			{
				const FHexRegion* Region = FindRegionAt(M, P.MasterCoord);
				if (Region)
				{
					int32 Count = 0;
					for (const FHexMatchPlayer& Other : M.Players)
					{
						if (!Other.bEliminated)
						{
							const FHexRegion* OtherRegion = FindRegionAt(M, Other.MasterCoord);
							if (OtherRegion && OtherRegion->RegionId == Region->RegionId)
							{
								++Count;
							}
						}
					}
					const FHexRegionDef* Def = ContentRegionDefForType(Region->Type);
					const int32 Pool = Def ? Def->PoolMagic : 0;
					if (Pool > 0 && Count > 0)
					{
						P.Mana += FMath::Max(M.Rules.RegionShareMinimum, ShareByCount(Pool, Count));
					}
				}
			}
			if (M.Rules.bEnableInterest && !P.bMasterMovedThisRound)
			{
				const int32 BaseInterest = (P.Mana * FMath::Max(0, M.Rules.InterestPercent)) / 100;
				int32 Cap = FMath::Max(0, M.Rules.InterestCap);
				if (HasAugment(P, AugManaReflux))
				{
					Cap += 2;
				}
				int32 Interest = FMath::Min(BaseInterest, Cap);
				if (HasAugment(P, AugStreetLamp))
				{
					++Interest;
				}
				P.Mana += Interest;
			}
		}

		// 5) 执行本回合预告的毁灭 + 压迫。
		ExecuteDestructionAndPressure(M);

		// 6) 生成下一回合预告。
		if (!CheckVictory(M))
		{
			M.PreviewCells = BuildDestructionSetForRound(M, M.Round + 1);
		}

		// 7) 硬性终局（R30 结算后）。
		if (M.Phase != EHexMatchPhase::GameOver && M.Rules.bEnableHardRoundCap && M.Round >= FMath::Max(1, M.Rules.MaxRounds))
		{
			const int32 Winner = PickHardCapWinner(M);
			if (Winner != 0)
			{
				FinishMatch(M, EHexVictoryType::HardRoundCap, Winner);
			}
			else
			{
				FinishMatch(M, EHexVictoryType::Draw, 0);
			}
		}
	}
}

// =============================================================================
// 回合机
// =============================================================================
bool FHexMatch::BeginRound(int32 RoundNumber)
{
	if (Phase == EHexMatchPhase::GameOver)
	{
		return false;
	}
	if (Phase == EHexMatchPhase::Lobby)
	{
		if (RoundNumber != 1)
		{
			Log(FString::Printf(TEXT("BeginRound 被拒绝：Lobby 只能开始 R1（请求 R%d）"), RoundNumber));
			return false;
		}
	}
	else if (Phase == EHexMatchPhase::Resolution)
	{
		if (RoundNumber != Round + 1)
		{
			Log(FString::Printf(TEXT("BeginRound 被拒绝：Resolution 只能开始 R%d（请求 R%d）"), Round + 1, RoundNumber));
			return false;
		}
	}
	else
	{
		Log(FString::Printf(TEXT("BeginRound 被拒绝：当前阶段 %s"), HexMatchPhaseName(Phase)));
		return false;
	}

	Round = RoundNumber;
	bBattleResolvedThisRound = false;
	bCombatSimulatedThisRound = false;
	bCombatAppliedThisRound = false;

	// 回合标记与 P1 移动力（区域加成按 P1 开始时所在区域）。
	for (FHexMatchPlayer& P : Players)
	{
		P.bReady = false;
		P.bSeizeUsedThisRound = false;
		P.bSpiritHuntUsedThisRound = false;
		P.bPrioritySetThisRound = false;
		P.AttackPriority = EHexMatchAttackPriority::Nearest;
		P.PreferredEnemySeat = 0;
		P.bMasterMovedThisRound = false;
		// 上一回合的临时护盾、揭示、P3 攻击修正、令咒强制在回合开始时清空。
		P.MasterShield = 0.f;
		P.MasterDamageReduction = 0.f;
		P.RevealedCells.Reset();
		for (FHexMatchUnit& Unit : P.Units)
		{
			Unit.Shield = 0.f;
			Unit.P3AttackMultiplier = 1.f;
		}
		if (P.bHasServant)
		{
			P.Servant.Shield = 0.f;
			P.Servant.P3AttackMultiplier = 1.f;
			P.Servant.bForcedThisRound = false;
			P.Servant.ForceTargetUid = INDEX_NONE;
		}
		if (P.bEliminated)
		{
			P.MasterMoveRemaining = 0;
			P.MasterMoveBudget = 0;
			for (FHexMatchUnit& U : P.Units)
			{
				U.P1MoveRemaining = 0;
			}
			if (P.bHasServant)
			{
				P.Servant.P1MoveRemaining = 0;
			}
			continue;
		}
		const FHexRegion* MasterRegion = FindRegionAt(*this, P.MasterCoord);
		int32 MasterBonus = 0;
		if (Rules.bEnableRegionBuff && MasterRegion)
		{
			const FHexRegionDef* Def = ContentRegionDefForType(MasterRegion->Type);
			if (Def && Def->Bonus == EHexRegionBonus::UnitMovePlus)
			{
				MasterBonus += Def->BonusValue1;
			}
			if (Def && Def->Bonus == EHexRegionBonus::MasterMovePlusAndTeleport)
			{
				MasterBonus += Def->BonusValue1;
			}
		}
		P.MasterMoveBudget = FMath::Max(0, Rules.MasterMovePerRound + MasterBonus);
		P.MasterMoveRemaining = P.MasterMoveBudget;

		for (FHexMatchUnit& U : P.Units)
		{
			U.bNewThisRound = false;
			U.P1MoveRemaining = 0;
			if (U.bDeployed)
			{
				int32 Bonus = 0;
				if (Rules.bEnableRegionBuff)
				{
					const FHexRegion* Region = FindRegionAt(*this, U.Coord);
					const FHexRegionDef* Def = Region ? ContentRegionDefForType(Region->Type) : nullptr;
					if (Def && Def->Bonus == EHexRegionBonus::UnitMovePlus)
					{
						Bonus = Def->BonusValue1;
					}
				}
				U.P1MoveRemaining = FMath::Max(0, U.P1MoveBase + Bonus);
			}
		}
		if (P.bHasServant)
		{
			P.Servant.bNewThisRound = false;
			P.Servant.P1MoveRemaining = 0;
			if (!P.Servant.State.bInSpiritForm && !P.Servant.State.bPermanentlyDead)
			{
				P.Servant.P1MoveRemaining = GetUnitP1MoveBudget(*this, P.Servant.Coord, P.Servant.P1MoveBase);
			}
		}
	}

	// 回合开始 1) 灵体化恢复：到达恢复回合则恢复实体，HP=50%。
	for (FHexMatchPlayer& P : Players)
	{
		if (P.bEliminated || !P.bHasServant)
		{
			continue;
		}
		FHexMatchServant& S = P.Servant;
		if (S.State.bInSpiritForm && !S.State.bPermanentlyDead && S.SpiritRecoverRound != INDEX_NONE && Round >= S.SpiritRecoverRound)
		{
			S.State.bInSpiritForm = false;
			S.State.SpiritFormRoundsRemaining = 0;
			S.SpiritRecoverRound = INDEX_NONE;
			const float Ratio = FMath::Clamp(static_cast<float>(Rules.SpiritRecoverHPPercent) / 100.f, 0.f, 1.f);
			S.State.HP = FMath::Max(1.f, S.State.MaxHP * Ratio);
			// 自动恢复后本回合可以正常移动（不算新召唤）。
			S.P1MoveRemaining = GetUnitP1MoveBudget(*this, S.Coord, S.P1MoveBase);
			Log(FString::Printf(TEXT("座位%d 的从者%s 灵体恢复（HP=%d）"), P.Seat, *S.DefId.ToString(), FMath::RoundToInt(S.State.HP)));
		}
	}

	// 回合开始 2) 圣杯：R7 揭示、R13 靠近、R17 起压迫（压迫在回合末结算）。
	if (Rules.bEnableGrail)
	{
		if (!bGrailRevealed && Rules.bEnableGrailPush && Round >= Rules.GrailRevealRound)
		{
			bGrailRevealed = true;
			Log(FString::Printf(TEXT("R%d 圣杯格揭示"), Round));
		}
		if (bGrailRevealed && CheckVictory(*this))
		{
			return true;
		}
		if (Rules.bEnableGrailPush && Round >= Rules.GrailApproachRound && !bGrailApproachTriggered && MapData.HasGrailTile())
		{
			bGrailApproachTriggered = true;
			const FHexCoord GrailCoord = MapData.GetGrailCoord();
			TSet<FHexCoord> ReservedEliteCoords;
			for (const FHexAirdropRound& DropRound : MapData.Airdrop.Rounds)
			{
				for (const FHexCoord& EliteCoord : DropRound.Event.EliteNormalSpawnCoords)
				{
					ReservedEliteCoords.Add(EliteCoord);
				}
				for (const FHexCoord& EliteCoord : DropRound.Event.EliteStrongSpawnCoords)
				{
					ReservedEliteCoords.Add(EliteCoord);
				}
			}
			for (int32 Dir = 0; Dir < 6; ++Dir)
			{
				const FHexCoord Neighbor = HexMap::Neighbor(GrailCoord, Dir);
				FHexTile* Tile = FindTileMutable(*this, Neighbor);
				if (!Tile || DestroyedCells.Contains(Neighbor) || AnyEntityAt(*this, Neighbor)
					|| Tile->Kind != EHexTileKind::Normal || Tile->bIsSpawnCandidate
					|| SpawnCells.Contains(Neighbor) || ReservedEliteCoords.Contains(Neighbor))
				{
					continue;
				}
				Tile->Kind = EHexTileKind::HighResource;
				Tile->EventType = EHexEventType::None;
				HighResourceCells.Add(Neighbor);
			}
			Log(TEXT("R13 圣杯靠近：1 环格转为高级资源格"));
		}
	}

	// 回合开始 3) 空投（地图计划）。
	ApplyAirdropForRound(*this, Round);

	// 回合开始 4) 全体存活玩家商店免费刷新。
	if (Rules.bEnableShop)
	{
		for (FHexMatchPlayer& P : Players)
		{
			if (!P.bEliminated)
			{
				RefreshShopInternal(*this, P, true);
			}
		}
	}

	// 5) 进入一阶段。
	Phase = EHexMatchPhase::P1;
	RemainingSeconds = GetPhaseDuration(EHexMatchPhase::P1, Round);
	for (FHexMatchPlayer& P : Players)
	{
		P.bReady = false;
	}
	Log(FString::Printf(TEXT("进入 R%d 一阶段（%.1fs）"), Round, RemainingSeconds));
	return true;
}

bool FHexMatch::AdvancePhase()
{
	if (bPaused)
	{
		return false;
	}
	if (Phase == EHexMatchPhase::GameOver)
	{
		return false;
	}
	if (Phase == EHexMatchPhase::Lobby)
	{
		return BeginRound(1);
	}
	if (Phase == EHexMatchPhase::P1)
	{
		ResolveAllPendingEvents(*this);
		Phase = EHexMatchPhase::P2;
		RemainingSeconds = GetPhaseDuration(EHexMatchPhase::P2, Round);
		for (FHexMatchPlayer& P : Players)
		{
			P.bReady = false;
		}
		Log(FString::Printf(TEXT("进入 R%d 二阶段（%.1fs）"), Round, RemainingSeconds));
		return true;
	}
	if (Phase == EHexMatchPhase::P2)
	{
		ResolveAllPendingEvents(*this);
		Phase = EHexMatchPhase::P3;
		RemainingSeconds = GetPhaseDuration(EHexMatchPhase::P3, Round);
		for (FHexMatchPlayer& P : Players)
		{
			P.bReady = false;
		}
		bBattleResolvedThisRound = false;
		bCombatSimulatedThisRound = false;
		bCombatAppliedThisRound = false;
		// 三阶段开始被动（星之壁、守护光环）在快照前生效。
		ApplyP3StartPassives(*this);
		if (SimulateCombatForRound(*this))
		{
			const float Elapsed = LastCombatResult.ElapsedSeconds;
			if (Elapsed >= 0.f && Elapsed < RemainingSeconds)
			{
				RemainingSeconds = Elapsed;
			}
		}
		Log(FString::Printf(TEXT("进入 R%d 三阶段（%.1fs）"), Round, RemainingSeconds));
		return true;
	}
	if (Phase == EHexMatchPhase::P3)
	{
		ResolveAllPendingEvents(*this);
		if (!bCombatSimulatedThisRound)
		{
			SimulateCombatForRound(*this);
		}
		ApplyCombatResultNow(*this);
		bBattleResolvedThisRound = true;
		if (CheckVictory(*this))
		{
			return true;
		}
		Phase = EHexMatchPhase::Resolution;
		RemainingSeconds = 0.f;
		Log(TEXT("三阶段结束，进入结算"));
		ApplyRoundEndSettlement(*this);
		return true;
	}
	if (Phase == EHexMatchPhase::Resolution)
	{
		return BeginRound(Round + 1);
	}
	return false;
}

void FHexMatch::Tick(float DeltaSeconds)
{
	if (bPaused)
	{
		return;
	}
	if (Phase == EHexMatchPhase::GameOver || Phase == EHexMatchPhase::Lobby)
	{
		return;
	}
	const float Dt = FMath::Max(0.f, DeltaSeconds);

	for (FHexMatchPlayer& P : Players)
	{
		if (P.bHasPendingEvent)
		{
			P.PendingEvent.TimeRemaining = FMath::Max(0.f, P.PendingEvent.TimeRemaining - Dt);
			if (P.PendingEvent.TimeRemaining <= 0.f)
			{
				ResolvePendingEventInternal(*this, P.Seat, 0, true);
			}
		}
	}
	if (Phase == EHexMatchPhase::GameOver)
	{
		return;
	}

	if (Phase == EHexMatchPhase::Resolution)
	{
		AdvancePhase();
		return;
	}

	RemainingSeconds = FMath::Max(0.f, RemainingSeconds - Dt);
	if ((Phase == EHexMatchPhase::P1 || Phase == EHexMatchPhase::P2))
	{
		bool bAllReady = true;
		int32 AliveCount = 0;
		for (const FHexMatchPlayer& P : Players)
		{
			if (!P.bEliminated)
			{
				++AliveCount;
				if (!P.bReady)
				{
					bAllReady = false;
				}
			}
		}
		if ((bAllReady || AliveCount == 0) && RemainingSeconds > 1.f)
		{
			RemainingSeconds = 1.f;
		}
	}
	if (RemainingSeconds <= 0.f)
	{
		AdvancePhase();
	}
}

bool FHexMatch::SetReady(int32 Seat, bool bReady)
{
	FHexMatchPlayer* P = GetPlayer(Seat);
	if (!P || P->bEliminated || (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2))
	{
		return false;
	}
	P->bReady = bReady;
	return true;
}

bool FHexMatch::EndMatch(int32 InWinnerSeat)
{
	if (Phase == EHexMatchPhase::GameOver)
	{
		return false;
	}
	int32 AliveCount = 0;
	int32 OnlyAlive = 0;
	for (const FHexMatchPlayer& P : Players)
	{
		if (!P.bEliminated)
		{
			++AliveCount;
			OnlyAlive = P.Seat;
		}
	}
	if (InWinnerSeat >= 1 && InWinnerSeat <= PlayerCount && AliveCount == 1 && OnlyAlive == InWinnerSeat)
	{
		FinishMatch(*this, EHexVictoryType::OnlyMasterLeft, InWinnerSeat);
	}
	else
	{
		FinishMatch(*this, EHexVictoryType::Abort, 0);
	}
	return true;
}

namespace
{
	FHexMatchPlayer* GetActingPlayer(FHexMatch& M, int32 Seat, const TCHAR* ActionName)
	{
		if (!M.Players.IsValidIndex(Seat - 1) || M.Players[Seat - 1].bEliminated)
		{
			M.Log(FString::Printf(TEXT("%s 被拒绝：座位%d 不存在或已出局"), ActionName, Seat));
			return nullptr;
		}
		if (M.Players[Seat - 1].bHasPendingEvent)
		{
			M.Log(FString::Printf(TEXT("%s 被拒绝：座位%d 还有待选事件"), ActionName, Seat));
			return nullptr;
		}
		return &M.Players[Seat - 1];
	}

	bool CanMovePhase(FHexMatch& M, EHexMatchPhase Needed, const TCHAR* ActionName, int32 Seat)
	{
		if (M.Phase != Needed)
		{
			M.Log(FString::Printf(TEXT("%s 被拒绝：座位%d 当前是 %s，不是 %s"),
				ActionName, Seat, HexMatchPhaseName(M.Phase), HexMatchPhaseName(Needed)));
			return false;
		}
		return true;
	}
}

// =============================================================================
// 一阶段：移动 / 部署 / 回收 / 召唤
// =============================================================================
bool FHexMatch::SetMoveIntent(int32 Seat, int32 UnitUid, FHexCoord Target)
{
	if (Phase != EHexMatchPhase::P1)
	{
		Log(FString::Printf(TEXT("SetMoveIntent 被拒绝：当前 %s，移动只在 P1"), HexMatchPhaseName(Phase)));
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("SetMoveIntent"));
	if (!P)
	{
		return false;
	}
	if (!IsValidPlacementCell(*this, Target))
	{
		Log(FString::Printf(TEXT("SetMoveIntent 被拒绝：目标格 (%d,%d) 不可作为终点"), Target.Q, Target.R));
		return false;
	}
	if (PlayerHasUnitAt(*this, Seat, Target, UnitUid))
	{
		Log(TEXT("SetMoveIntent 被拒绝：目标格已有己方单位"));
		return false;
	}
	const TSet<FHexCoord> Vision = ComputeVision(Seat);
	if (!Vision.Contains(Target))
	{
		Log(TEXT("SetMoveIntent 被拒绝：目标格当前不可见"));
		return false;
	}

	if (UnitUid == P->MasterUid)
	{
		if (Target == P->MasterCoord)
		{
			return false;
		}
		if (P->MasterMoveRemaining <= 0)
		{
			Log(TEXT("SetMoveIntent 被拒绝：御主本回合移动力已用完"));
			return false;
		}
		TArray<FHexCoord> Path;
		if (!FindHexPath(*this, P->MasterCoord, Target, P->MasterMoveRemaining, Path))
		{
			Log(TEXT("SetMoveIntent 被拒绝：目标在剩余移动力内不可达"));
			return false;
		}
		for (const FHexCoord& Step : Path)
		{
			P->MasterCoord = Step;
			TriggerOnEnter(*this, Seat, Step);
		}
		P->MasterMoveRemaining -= Path.Num();
		P->bMasterMovedThisRound = true;
		Log(FString::Printf(TEXT("座位%d 御主移动到 (%d,%d)，本回合剩余移动 %d"), Seat, Target.Q, Target.R, P->MasterMoveRemaining));
		UpdateDetection(*this);
		if (CheckVictory(*this))
		{
			return true;
		}
		return true;
	}

	// 常规弈子
	int32 UnitIndex = INDEX_NONE;
	for (int32 i = 0; i < P->Units.Num(); ++i)
	{
		if (P->Units[i].Uid == UnitUid)
		{
			UnitIndex = i;
			break;
		}
	}
	if (UnitIndex != INDEX_NONE)
	{
		FHexMatchUnit& U = P->Units[UnitIndex];
		if (!U.bDeployed)
		{
			Log(TEXT("SetMoveIntent 被拒绝：该常规弈子不在场上"));
			return false;
		}
		if (Target == U.Coord)
		{
			return false;
		}
		if (U.P1MoveRemaining <= 0)
		{
			Log(TEXT("SetMoveIntent 被拒绝：该单位本回合移动力已用完或本回合新部署"));
			return false;
		}
		TArray<FHexCoord> Path;
		if (!FindHexPath(*this, U.Coord, Target, U.P1MoveRemaining, Path))
		{
			Log(TEXT("SetMoveIntent 被拒绝：目标在剩余移动力内不可达"));
			return false;
		}
		for (const FHexCoord& Step : Path)
		{
			U.Coord = Step;
			TriggerOnEnter(*this, Seat, Step);
		}
		U.P1MoveRemaining -= Path.Num();
		Log(FString::Printf(TEXT("座位%d 常规弈子 %s 移动到 (%d,%d)"), Seat, *U.DefId.ToString(), Target.Q, Target.R));
		UpdateDetection(*this);
		return true;
	}

	// 从者
	if (P->bHasServant && P->Servant.Uid == UnitUid)
	{
		FHexMatchServant& S = P->Servant;
		if (S.State.bInSpiritForm || S.State.bPermanentlyDead)
		{
			Log(TEXT("SetMoveIntent 被拒绝：灵体化/永久死亡的从者不能移动"));
			return false;
		}
		if (Target == S.Coord)
		{
			return false;
		}
		if (S.P1MoveRemaining <= 0)
		{
			Log(TEXT("SetMoveIntent 被拒绝：从者本回合移动力已用完或本回合新召唤"));
			return false;
		}
		TArray<FHexCoord> Path;
		if (!FindHexPath(*this, S.Coord, Target, S.P1MoveRemaining, Path))
		{
			Log(TEXT("SetMoveIntent 被拒绝：目标在剩余移动力内不可达"));
			return false;
		}
		for (const FHexCoord& Step : Path)
		{
			S.Coord = Step;
			TriggerOnEnter(*this, Seat, Step);
		}
		S.P1MoveRemaining -= Path.Num();
		AddQuestProgress(*this, Seat, EHexQuestTracker::MovedCells, static_cast<float>(Path.Num()));
		Log(FString::Printf(TEXT("座位%d 从者 %s 移动到 (%d,%d)"), Seat, *S.DefId.ToString(), Target.Q, Target.R));
		UpdateDetection(*this);
		return true;
	}

	Log(FString::Printf(TEXT("SetMoveIntent 被拒绝：找不到单位 Uid=%d"), UnitUid));
	return false;
}

bool FHexMatch::DeployUnit(int32 Seat, int32 UnitUid, FHexCoord Target)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("DeployUnit"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("DeployUnit"));
	if (!P)
	{
		return false;
	}
	const int32 BenchIndex = FindBenchIndexByUid(*P, UnitUid);
	if (BenchIndex == INDEX_NONE)
	{
		Log(TEXT("DeployUnit 被拒绝：备战栏没有这个弈子"));
		return false;
	}
	const int32 UnitIndex = FindUnitIndexByUid(*P, UnitUid);
	if (UnitIndex == INDEX_NONE || P->Units[UnitIndex].bDeployed)
	{
		Log(TEXT("DeployUnit 被拒绝：弈子状态不正确"));
		return false;
	}
	int32 DeployedCount = 0;
	for (const FHexMatchUnit& U : P->Units)
	{
		if (U.bDeployed)
		{
			++DeployedCount;
		}
	}
	if (DeployedCount >= GetDeployCap(Seat))
	{
		Log(TEXT("DeployUnit 被拒绝：魔法储量已满"));
		return false;
	}
	int32 Range = Rules.DeployRange;
	if (HasAugment(*P, AugHexCorridor))
	{
		Range += 1;
	}
	if (HexMap::Distance(P->MasterCoord, Target) > Range)
	{
		Log(TEXT("DeployUnit 被拒绝：超出部署范围"));
		return false;
	}
	if (!IsValidPlacementCell(*this, Target))
	{
		Log(TEXT("DeployUnit 被拒绝：落点无效"));
		return false;
	}
	if (PlayerHasUnitAt(*this, Seat, Target, INDEX_NONE))
	{
		Log(TEXT("DeployUnit 被拒绝：落点已有己方单位"));
		return false;
	}
	if (!ComputeVision(Seat).Contains(Target))
	{
		Log(TEXT("DeployUnit 被拒绝：落点不可见"));
		return false;
	}

	FHexMatchUnit& U = P->Units[UnitIndex];
	P->Bench.RemoveAt(BenchIndex);
	U.bDeployed = true;
	U.Coord = Target;
	U.bNewThisRound = true;
	U.P1MoveRemaining = HasAugment(*P, AugHexCorridor) ? 1 : 0;
	Log(FString::Printf(TEXT("座位%d 部署 %s 到 (%d,%d)"), Seat, *U.DefId.ToString(), Target.Q, Target.R));
	TriggerOnEnter(*this, Seat, Target);
	UpdateDetection(*this);
	return true;
}

bool FHexMatch::RecoverUnit(int32 Seat, int32 UnitUid)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("RecoverUnit"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("RecoverUnit"));
	if (!P)
	{
		return false;
	}
	const int32 UnitIndex = FindUnitIndexByUid(*P, UnitUid);
	if (UnitIndex == INDEX_NONE || !P->Units[UnitIndex].bDeployed)
	{
		Log(TEXT("RecoverUnit 被拒绝：该单位不在场上"));
		return false;
	}
	if (P->Bench.Num() >= Rules.BenchSize)
	{
		Log(TEXT("RecoverUnit 被拒绝：备战栏已满"));
		return false;
	}
	FHexMatchUnit& U = P->Units[UnitIndex];
	U.bDeployed = false;
	U.Coord = FHexCoord(0, 0);
	U.P1MoveRemaining = 0;
	U.bNewThisRound = true;
	AddBenchUnitEntry(*P, U);
	Log(FString::Printf(TEXT("座位%d 回收 %s 到备战栏"), Seat, *U.DefId.ToString()));
	return true;
}

bool FHexMatch::SummonServant(int32 Seat, FName ServantDefId, FHexCoord Target, int32 QuestIndex)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("SummonServant"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("SummonServant"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableServants)
	{
		Log(TEXT("SummonServant 被拒绝：从者系统已关闭"));
		return false;
	}
	if (P->bHasServant)
	{
		Log(TEXT("SummonServant 被拒绝：已有从者"));
		return false;
	}
	if (P->bSummonUsed || !P->bHasRelic)
	{
		Log(TEXT("SummonServant 被拒绝：召唤次数或空白圣遗物不足"));
		return false;
	}
	if (P->Mana < Rules.SummonCostMagic)
	{
		Log(TEXT("SummonServant 被拒绝：魔力不足"));
		return false;
	}
	if (!P->FixedServantId.IsNone() && P->FixedServantId != ServantDefId)
	{
		Log(TEXT("SummonServant 被拒绝：本席被注入固定从者，只能召唤该实例"));
		return false;
	}
	const FHexServantDef* Def = FindServantDef(ServantDefId);
	if (!Def)
	{
		Log(FString::Printf(TEXT("SummonServant 被拒绝：找不到从者 %s"), *ServantDefId.ToString()));
		return false;
	}
	if (HexMap::Distance(P->MasterCoord, Target) > Rules.SummonRange)
	{
		Log(TEXT("SummonServant 被拒绝：超出召唤范围"));
		return false;
	}
	if (!IsValidPlacementCell(*this, Target) || PlayerHasUnitAt(*this, Seat, Target, INDEX_NONE))
	{
		Log(TEXT("SummonServant 被拒绝：落点无效"));
		return false;
	}
	if (!ComputeVision(Seat).Contains(Target))
	{
		Log(TEXT("SummonServant 被拒绝：落点不可见"));
		return false;
	}
	if (Rules.bEnableServantQuests && Def->Quests.Num() > 0 && !Def->Quests.IsValidIndex(QuestIndex))
	{
		Log(TEXT("SummonServant 被拒绝：任务索引无效"));
		return false;
	}

	P->Mana -= FMath::Max(0, Rules.SummonCostMagic);
	P->bHasRelic = false;
	P->bSummonUsed = true;

	FHexMatchServant S;
	S.Uid = NextUid++;
	S.DefId = Def->Id;
	S.Coord = Target;
	S.State = FHexServantState();
	S.State.ServantId = S.Uid;
	S.State.MasterPlayerId = Seat;
	S.State.MaxHP = Def->HP;
	S.State.HP = Def->HP;
	S.State.Loyalty = static_cast<float>(Def->InitialLoyalty);
	S.QuestIndex = QuestIndex;
	if (Rules.bEnableServantQuests && Def->Quests.IsValidIndex(QuestIndex))
	{
		S.QuestDefId = Def->Quests[QuestIndex].Id;
	}
	S.ATK = Def->ATK;
	if (HasAugment(*P, AugZeal))
	{
		S.ATK = static_cast<float>(RoundHalfUp(S.ATK * 1.12f));
	}
	S.AttackInterval = Def->AttackInterval;
	S.VisionCells = Def->Vision;
	S.RangeCells = Def->RangeCells;
	S.MoveSpeed = Def->MoveSpeed;
	S.P1MoveBase = Def->P1Move;
	S.P1MoveRemaining = 0;
	S.bNewThisRound = true;

	P->Servant = S;
	P->bHasServant = true;
	if (P->AssignedServantId.IsNone())
	{
		P->AssignedServantId = Def->Id;
	}
	Log(FString::Printf(TEXT("座位%d 召唤 %s 到 (%d,%d)，任务=%s"), Seat, *Def->Name, Target.Q, Target.R,
		S.QuestDefId.IsNone() ? TEXT("无") : *S.QuestDefId.ToString()));
	TriggerOnEnter(*this, Seat, Target);
	UpdateDetection(*this);
	return true;
}

// =============================================================================
// 商店 / 备战栏 / 强化 / 武装
// =============================================================================
bool FHexMatch::RefreshShop(int32 Seat)
{
	if (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2 && Phase != EHexMatchPhase::P3)
	{
		Log(FString::Printf(TEXT("RefreshShop 被拒绝：当前 %s"), HexMatchPhaseName(Phase)));
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("RefreshShop"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableShop)
	{
		Log(TEXT("RefreshShop 被拒绝：商店已关闭"));
		return false;
	}
	return RefreshShopInternal(*this, *P, false);
}

bool FHexMatch::BuyOffer(int32 Seat, int32 SlotIndex)
{
	if (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2 && Phase != EHexMatchPhase::P3)
	{
		Log(FString::Printf(TEXT("BuyOffer 被拒绝：当前 %s"), HexMatchPhaseName(Phase)));
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("BuyOffer"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableShop || !P->Shop.IsValidIndex(SlotIndex))
	{
		Log(TEXT("BuyOffer 被拒绝：商店关闭或槽位无效"));
		return false;
	}
	FHexMatchShopSlot& Slot = P->Shop[SlotIndex];
	if (Slot.bPurchased)
	{
		Log(TEXT("BuyOffer 被拒绝：该格已购买"));
		return false;
	}
	if (P->Bench.Num() >= Rules.BenchSize)
	{
		Log(TEXT("BuyOffer 被拒绝：备战栏已满"));
		return false;
	}
	if (P->Mana < Slot.Price)
	{
		Log(TEXT("BuyOffer 被拒绝：魔力不足"));
		return false;
	}
	if (Slot.Category == EHexShopCategory::Unit)
	{
		const FHexUnitDef* Def = FindUnitDef(Slot.Id);
		if (!Def)
		{
			Log(TEXT("BuyOffer 被拒绝：弈子内容不存在"));
			return false;
		}
		FHexMatchUnit U = MakeRegularUnit(*this, Seat, *Def);
		U.PricePaid = Slot.Price;
		P->Units.Add(U);
		AddBenchUnitEntry(*P, U);
	}
	else
	{
		const FHexShopItemDef* Item = FindShopItemDef(Slot.Id);
		if (!Item || Item->Category != Slot.Category)
		{
			Log(TEXT("BuyOffer 被拒绝：商品内容不存在"));
			return false;
		}
		if (Slot.Category == EHexShopCategory::Augment && PlayerOwnsAugment(*P, Slot.Id))
		{
			Log(TEXT("BuyOffer 被拒绝：已拥有该强化"));
			return false;
		}
		EHexMatchBenchKind Kind = EHexMatchBenchKind::Augment;
		if (Slot.Category == EHexShopCategory::Armament) Kind = EHexMatchBenchKind::Armament;
		else if (Slot.Category == EHexShopCategory::Spell) Kind = EHexMatchBenchKind::Spell;
		AddBenchItemEntry(*P, Kind, Slot.Id, Slot.Tier, Slot.Price);
	}
	P->Mana -= Slot.Price;
	Slot.bPurchased = true;
	Log(FString::Printf(TEXT("座位%d 购买 %s（%d 魔力）"), Seat, *Slot.Id.ToString(), Slot.Price));
	return true;
}

bool FHexMatch::SellBenchItem(int32 Seat, int32 BenchIndex)
{
	if (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2 && Phase != EHexMatchPhase::P3)
	{
		Log(FString::Printf(TEXT("SellBenchItem 被拒绝：当前 %s"), HexMatchPhaseName(Phase)));
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("SellBenchItem"));
	if (!P)
	{
		return false;
	}
	if (!P->Bench.IsValidIndex(BenchIndex))
	{
		Log(TEXT("SellBenchItem 被拒绝：备战栏索引无效"));
		return false;
	}
	const FHexMatchBenchItem Item = P->Bench[BenchIndex];
	if (Item.Kind == EHexMatchBenchKind::Unit)
	{
		if (Phase != EHexMatchPhase::P1)
		{
			Log(TEXT("SellBenchItem 被拒绝：弈子只能在 P1 卖出"));
			return false;
		}
		const int32 UnitIndex = FindUnitIndexByUid(*P, Item.Uid);
		if (UnitIndex == INDEX_NONE || P->Units[UnitIndex].bDeployed)
		{
			Log(TEXT("SellBenchItem 被拒绝：弈子状态不正确"));
			return false;
		}
		const int32 Refund = FMath::RoundToInt(static_cast<float>(P->Units[UnitIndex].PricePaid) * Rules.SellUnitRefundPercent / 100.f);
		P->Mana += FMath::Max(0, Refund);
		P->Units.RemoveAt(UnitIndex);
		P->Bench.RemoveAt(BenchIndex);
		Log(FString::Printf(TEXT("座位%d 卖出弈子 %s（+%d 魔力）"), Seat, *Item.Id.ToString(), FMath::Max(0, Refund)));
		return true;
	}
	const int32 Refund = FMath::FloorToInt(static_cast<float>(Item.PricePaid) * Rules.SellItemRefundPercent / 100.f);
	P->Mana += FMath::Max(0, Refund);
	P->Bench.RemoveAt(BenchIndex);
	Log(FString::Printf(TEXT("座位%d 卖出 %s（+%d 魔力）"), Seat, *Item.Id.ToString(), FMath::Max(0, Refund)));
	return true;
}

bool FHexMatch::UseAugment(int32 Seat, int32 BenchIndex)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("UseAugment"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("UseAugment"));
	if (!P)
	{
		return false;
	}
	if (!P->Bench.IsValidIndex(BenchIndex) || P->Bench[BenchIndex].Kind != EHexMatchBenchKind::Augment)
	{
		Log(TEXT("UseAugment 被拒绝：不是待使用的强化"));
		return false;
	}
	const FHexMatchBenchItem Item = P->Bench[BenchIndex];
	if (P->Augments.Contains(Item.Id))
	{
		Log(TEXT("UseAugment 被拒绝：该强化已使用"));
		return false;
	}
	const FHexShopItemDef* Def = FindShopItemDef(Item.Id);
	if (!Def || Def->Category != EHexShopCategory::Augment)
	{
		Log(TEXT("UseAugment 被拒绝：强化内容不存在"));
		return false;
	}
	P->Bench.RemoveAt(BenchIndex);
	P->Augments.Add(Item.Id);
	ApplyAugmentToExistingUnits(*P, Item.Id);
	Log(FString::Printf(TEXT("座位%d 使用强化 %s"), Seat, *Item.Id.ToString()));
	return true;
}

bool FHexMatch::EquipArmament(int32 Seat, int32 BenchIndex, int32 TargetUid)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("EquipArmament"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("EquipArmament"));
	if (!P)
	{
		return false;
	}
	if (!P->Bench.IsValidIndex(BenchIndex) || P->Bench[BenchIndex].Kind != EHexMatchBenchKind::Armament)
	{
		Log(TEXT("EquipArmament 被拒绝：不是待装备的武装"));
		return false;
	}
	const FHexMatchBenchItem Item = P->Bench[BenchIndex];
	const FHexShopItemDef* Def = FindShopItemDef(Item.Id);
	if (!Def || Def->Category != EHexShopCategory::Armament)
	{
		Log(TEXT("EquipArmament 被拒绝：武装内容不存在"));
		return false;
	}
	const int32 UnitIndex = FindUnitIndexByUid(*P, TargetUid);
	if (UnitIndex != INDEX_NONE)
	{
		FHexMatchUnit& U = P->Units[UnitIndex];
		if (!U.ArmamentId.IsNone())
		{
			Log(TEXT("EquipArmament 被拒绝：该弈子已装备武装"));
			return false;
		}
		U.ArmamentId = Item.Id;
		ApplyArmamentStatEffectsToUnit(U, *Def);
		P->Bench.RemoveAt(BenchIndex);
		Log(FString::Printf(TEXT("座位%d 给 %s 装备 %s"), Seat, *U.DefId.ToString(), *Item.Id.ToString()));
		return true;
	}
	if (P->bHasServant && P->Servant.Uid == TargetUid)
	{
		if (P->Servant.State.bInSpiritForm || P->Servant.State.bPermanentlyDead)
		{
			Log(TEXT("EquipArmament 被拒绝：灵体化从者不能装备"));
			return false;
		}
		if (!P->Servant.ArmamentId.IsNone())
		{
			Log(TEXT("EquipArmament 被拒绝：该从者已装备武装"));
			return false;
		}
		P->Servant.ArmamentId = Item.Id;
		ApplyArmamentStatEffectsToServant(P->Servant, *Def);
		P->Bench.RemoveAt(BenchIndex);
		Log(FString::Printf(TEXT("座位%d 给从者%s 装备 %s"), Seat, *P->Servant.DefId.ToString(), *Item.Id.ToString()));
		return true;
	}
	Log(TEXT("EquipArmament 被拒绝：目标不是己方非御主单位"));
	return false;
}

namespace
{
	void BuildCharmMap(const FHexMatch& M, TMap<int32, float>& OutCharm)
	{
		for (const FHexMatchPlayer& P : M.Players)
		{
			if (!P.bEliminated)
			{
				OutCharm.Add(P.Seat, static_cast<float>(P.Charm));
			}
		}
	}

	void BuildAllianceArray(const FHexMatch& M, TArray<FHexAlliance>& OutAlliances)
	{
		if (!M.Rules.bEnableAlliance)
		{
			return;
		}
		for (const FHexMatchAlliance& A : M.Alliances)
		{
			FHexAlliance Out;
			Out.Members = A.MemberSeats;
			OutAlliances.Add(Out);
		}
	}

	/** 目标灵体是否在自己任意实体非御主单位的有效射程内。 */
	bool OwnUnitCoversSpirit(const FHexMatch& M, const FHexMatchPlayer& P, const FHexCoord& TargetCoord)
	{
		for (const FHexMatchUnit& U : P.Units)
		{
			if (!U.bDeployed)
			{
				continue;
			}
			int32 RangeCells = U.RangeCells;
			if (const FHexUnitDef* Def = HexContent::FindUnit(U.DefId))
			{
				if (Def->Trait.Type == EHexEffectType::RegionConditionalRangeSpeed)
				{
					const FHexRegion* Region = FindRegionAt(M, U.Coord);
					const FHexRegionDef* RegionDef = Region ? ContentRegionDefForType(Region->Type) : nullptr;
					if (RegionDef && RegionDef->Id == Def->Trait.RefId)
					{
						RangeCells += Def->Trait.IntA;
					}
				}
			}
			const int32 Range = EffectiveRangeCells(M, U.Coord, TargetCoord, RangeCells);
			if (HexMap::Distance(U.Coord, TargetCoord) <= Range)
			{
				return true;
			}
		}
		if (P.bHasServant && !P.Servant.State.bInSpiritForm && !P.Servant.State.bPermanentlyDead)
		{
			const int32 Range = EffectiveRangeCells(M, P.Servant.Coord, TargetCoord, P.Servant.RangeCells);
			if (HexMap::Distance(P.Servant.Coord, TargetCoord) <= Range)
			{
				return true;
			}
		}
		return false;
	}

	FHexMatchPlayer* FindServantOwner(FHexMatch& M, int32 ServantUid)
	{
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bHasServant && P.Servant.Uid == ServantUid)
			{
				return &P;
			}
		}
		return nullptr;
	}

	int32 FindUnownedServantIndex(const FHexMatch& M, int32 ServantUid)
	{
		for (int32 i = 0; i < M.UnownedServants.Num(); ++i)
		{
			if (M.UnownedServants[i].Uid == ServantUid)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	TArray<int32> GetGroupSeats(const FHexMatch& M, int32 Seat)
	{
		TArray<int32> Out;
		if (!M.Players.IsValidIndex(Seat - 1))
		{
			return Out;
		}
		const FHexMatchPlayer& P = M.Players[Seat - 1];
		if (P.AllianceId == 0)
		{
			Out.Add(Seat);
			return Out;
		}
		for (const FHexMatchAlliance& A : M.Alliances)
		{
			if (A.Id == P.AllianceId)
			{
				return A.MemberSeats;
			}
		}
		Out.Add(Seat);
		return Out;
	}
}

bool FHexMatch::ActiveExposeMaster(int32 Seat)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P2, TEXT("ActiveExposeMaster"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("ActiveExposeMaster"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableMasterReveal)
	{
		Log(TEXT("ActiveExposeMaster 被拒绝：御主暴露系统已关闭"));
		return false;
	}
	if (P->bActiveExposeUsed)
	{
		Log(TEXT("ActiveExposeMaster 被拒绝：每局只能主动暴露一次"));
		return false;
	}
	const int32 Cost = FMath::Max(0, Rules.ActiveExposeCostMagic);
	if (P->Mana < Cost)
	{
		Log(TEXT("ActiveExposeMaster 被拒绝：魔力不足"));
		return false;
	}
	P->Mana -= Cost;
	P->bActiveExposeUsed = true;
	P->bActivelyExposed = true;
	for (FHexMatchPlayer& Other : Players)
	{
		if (!Other.bEliminated && Other.KnownMaster.IsValidIndex(Seat))
		{
			Other.KnownMaster[Seat] = 1;
		}
	}
	Log(FString::Printf(TEXT("座位%d 主动暴露御主（花费%d 魔力），位置 (%d,%d)"), Seat, Cost, P->MasterCoord.Q, P->MasterCoord.R));
	return true;
}

bool FHexMatch::SetAttackPriority(int32 Seat, EHexMatchAttackPriority Priority)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P2, TEXT("SetAttackPriority"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("SetAttackPriority"));
	if (!P)
	{
		return false;
	}
	if (P->bPrioritySetThisRound)
	{
		Log(TEXT("SetAttackPriority 被拒绝：本回合已指定过"));
		return false;
	}
	P->AttackPriority = Priority;
	P->bPrioritySetThisRound = true;
	Log(FString::Printf(TEXT("座位%d 指定进攻优先级 %d"), Seat, static_cast<int32>(Priority)));
	return true;
}

bool FHexMatch::SetPreferredEnemy(int32 Seat, int32 EnemySeat)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P2, TEXT("SetPreferredEnemy"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("SetPreferredEnemy"));
	if (!P)
	{
		return false;
	}
	if (P->bPrioritySetThisRound)
	{
		Log(TEXT("SetPreferredEnemy 被拒绝：本回合已指定过优先级"));
		return false;
	}
	if (EnemySeat < 1 || EnemySeat > PlayerCount || EnemySeat == Seat)
	{
		Log(TEXT("SetPreferredEnemy 被拒绝：目标席位无效"));
		return false;
	}
	if (IsAlliedSeat(*this, Seat, EnemySeat))
	{
		Log(TEXT("SetPreferredEnemy 被拒绝：不能指定盟友"));
		return false;
	}
	const FHexMatchPlayer* Enemy = GetPlayer(EnemySeat);
	if (!Enemy || Enemy->bEliminated || Enemy->MasterHP <= 0.f)
	{
		Log(TEXT("SetPreferredEnemy 被拒绝：目标玩家已出局"));
		return false;
	}
	if (!PlayerKnowsSeat(*P, EnemySeat))
	{
		Log(TEXT("SetPreferredEnemy 被拒绝：尚未知悉该玩家"));
		return false;
	}
	P->PreferredEnemySeat = EnemySeat;
	P->bPrioritySetThisRound = true;
	Log(FString::Printf(TEXT("座位%d 指定优先敌人 %d"), Seat, EnemySeat));
	return true;
}

bool FHexMatch::CommandSpellRestore(int32 Seat)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("CommandSpellRestore"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("CommandSpellRestore"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableCommandSpell || !P->bHasServant || !P->Servant.State.bInSpiritForm)
	{
		Log(TEXT("CommandSpellRestore 被拒绝：没有处于灵体化的己方从者或令咒已关闭"));
		return false;
	}
	const float Ratio = FMath::Clamp(static_cast<float>(Rules.SpiritRecoverHPPercent) / 100.f, 0.f, 1.f);
	const EHexServantRestoreOutcome Outcome = HexServantCore::UseCommandSpellRestore(P->Servant.State, P->CommandSpells, Ratio);
	if (Outcome != EHexServantRestoreOutcome::Restored)
	{
		Log(FString::Printf(TEXT("CommandSpellRestore 被拒绝：结果 %d"), static_cast<int32>(Outcome)));
		return false;
	}
	P->CommandSpellsUsed += 1;
	P->Servant.SpiritRecoverRound = INDEX_NONE;
	P->Servant.P1MoveRemaining = GetUnitP1MoveBudget(*this, P->Servant.Coord, P->Servant.P1MoveBase);
	HexServantCore::ApplyLoyaltyChange(P->Servant.State, 5.f);
	Log(FString::Printf(TEXT("座位%d 令咒恢复从者%s（HP=%d，忠诚+5）"), Seat, *P->Servant.DefId.ToString(), FMath::RoundToInt(P->Servant.State.HP)));
	return true;
}

bool FHexMatch::CommandSpellExecute(int32 Seat)
{
	if (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2)
	{
		Log(FString::Printf(TEXT("CommandSpellExecute 被拒绝：当前 %s"), HexMatchPhaseName(Phase)));
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("CommandSpellExecute"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableCommandSpell || !P->bHasServant || P->CommandSpells <= 0)
	{
		Log(TEXT("CommandSpellExecute 被拒绝：没有从者、令咒不足或令咒已关闭"));
		return false;
	}
	P->CommandSpells -= 1;
	P->CommandSpellsUsed += 1;
	PermanentlyKillOwnedServant(*P);
	Log(FString::Printf(TEXT("座位%d 令咒处决己方从者"), Seat));
	return true;
}

bool FHexMatch::CommandSpellForce(int32 Seat, int32 TargetUnitUid)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P2, TEXT("CommandSpellForce"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("CommandSpellForce"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableCommandSpell || !P->bHasServant || P->Servant.State.bInSpiritForm
		|| P->Servant.State.bPermanentlyDead || P->CommandSpells <= 0)
	{
		Log(TEXT("CommandSpellForce 被拒绝：需要己方实体从者与可用令咒"));
		return false;
	}
	bool bTargetValid = false;
	if (TargetUnitUid != INDEX_NONE)
	{
		FEffectTargetRef Target;
		bTargetValid = IsEffectTargetAllowed(*this, Seat, TargetUnitUid, false, Target);
	}
	P->CommandSpells -= 1;
	P->CommandSpellsUsed += 1;
	P->Servant.bForcedThisRound = true;
	P->Servant.ForceTargetUid = bTargetValid ? TargetUnitUid : INDEX_NONE;
	HexServantCore::ApplyLoyaltyChange(P->Servant.State, -3.f);
	Log(FString::Printf(TEXT("座位%d 令咒·强制己方从者（攻击+30%%，攻击间隔-20%%，受伤-20%%；优先目标%s）"),
		Seat, bTargetValid ? *FString::Printf(TEXT("#%d"), TargetUnitUid) : TEXT("无")));
	return true;
}

bool FHexMatch::HuntSpiritServant(int32 Seat, int32 TargetServantUid)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P2, TEXT("HuntSpiritServant"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("HuntSpiritServant"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableSpiritHunt || !Rules.bEnableSpiritForm)
	{
		Log(TEXT("HuntSpiritServant 被拒绝：猎杀/灵体化开关关闭"));
		return false;
	}
	if (P->bSpiritHuntUsedThisRound)
	{
		Log(TEXT("HuntSpiritServant 被拒绝：每回合只能猎杀一次"));
		return false;
	}
	if (P->Mana < Rules.SpiritHuntCostMagic)
	{
		Log(TEXT("HuntSpiritServant 被拒绝：魔力不足"));
		return false;
	}
	FHexMatchPlayer* Owner = FindServantOwner(*this, TargetServantUid);
	if (!Owner || Owner->Seat == Seat || IsAlliedSeat(*this, Seat, Owner->Seat))
	{
		Log(TEXT("HuntSpiritServant 被拒绝：目标不是敌方从者"));
		return false;
	}
	FHexMatchServant& Target = Owner->Servant;
	if (!Target.State.bInSpiritForm || Target.State.bPermanentlyDead)
	{
		Log(TEXT("HuntSpiritServant 被拒绝：目标不在灵体化"));
		return false;
	}
	if (!ComputeVision(Seat).Contains(Target.Coord))
	{
		Log(TEXT("HuntSpiritServant 被拒绝：目标不可见"));
		return false;
	}
	if (!OwnUnitCoversSpirit(*this, *P, Target.Coord))
	{
		Log(TEXT("HuntSpiritServant 被拒绝：没有己方实体非御主单位的射程覆盖目标"));
		return false;
	}
	P->Mana -= FMath::Max(0, Rules.SpiritHuntCostMagic);
	P->bSpiritHuntUsedThisRound = true;
	Target.State.bPermanentlyDead = true;
	Target.State.bInSpiritForm = false;
	Target.State.SpiritFormRoundsRemaining = 0;
	Owner->bHasServant = false;
	GainExp(*this, Seat, Rules.SpiritHuntExp);
	Log(FString::Printf(TEXT("座位%d 猎杀座位%d 的灵体从者 %s（+%d 经验）"), Seat, Owner->Seat, *Target.DefId.ToString(), Rules.SpiritHuntExp));
	return true;
}

bool FHexMatch::SeizeServant(int32 Seat, int32 TargetServantUid)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P2, TEXT("SeizeServant"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("SeizeServant"));
	if (!P)
	{
		return false;
	}
	if (!Rules.bEnableSeizure)
	{
		Log(TEXT("SeizeServant 被拒绝：夺取已关闭"));
		return false;
	}
	if (P->bSeizeUsedThisRound)
	{
		Log(TEXT("SeizeServant 被拒绝：每回合只能发起一次夺取"));
		return false;
	}
	if (Rules.bEnableMasterReveal && Rules.bRequireActiveRevealForSeizure && !P->bActivelyExposed)
	{
		Log(TEXT("SeizeServant 被拒绝：需要先主动暴露"));
		return false;
	}
	const int32 MagicCost = FMath::Max(0, Rules.SeizureCostMagic);
	const int32 SpellCost = Rules.bEnableCommandSpell ? FMath::Max(0, Rules.SeizureCostCommandSpells) : 0;
	if (P->Mana < MagicCost || P->CommandSpells < SpellCost)
	{
		Log(TEXT("SeizeServant 被拒绝：魔力或令咒不足"));
		return false;
	}

	FHexMatchPlayer* TargetOwner = FindServantOwner(*this, TargetServantUid);
	int32 UnownedIndex = INDEX_NONE;
	FHexMatchServant TargetCopy;
	int32 TargetOwnerSeat = 0;
	if (TargetOwner)
	{
		if (TargetOwner->Seat == Seat || IsAlliedSeat(*this, Seat, TargetOwner->Seat) || TargetOwner->bEliminated)
		{
			Log(TEXT("SeizeServant 被拒绝：不能夺取自己/盟友/已出局者的从者"));
			return false;
		}
		if (!TargetOwner->bHasServant)
		{
			return false;
		}
		TargetCopy = TargetOwner->Servant;
		TargetOwnerSeat = TargetOwner->Seat;
	}
	else
	{
		UnownedIndex = FindUnownedServantIndex(*this, TargetServantUid);
		if (UnownedIndex == INDEX_NONE)
		{
			Log(TEXT("SeizeServant 被拒绝：找不到目标从者"));
			return false;
		}
		TargetCopy = UnownedServants[UnownedIndex];
	}
	if (TargetCopy.State.bInSpiritForm || TargetCopy.State.bPermanentlyDead)
	{
		Log(TEXT("SeizeServant 被拒绝：灵体化/永久死亡的从者不能被夺取"));
		return false;
	}
	if (!ComputeVision(Seat).Contains(TargetCopy.Coord))
	{
		Log(TEXT("SeizeServant 被拒绝：目标不可见"));
		return false;
	}

	// 前置与目标都合法：无论成败扣除费用。
	P->Mana -= MagicCost;
	P->CommandSpells -= SpellCost;
	P->CommandSpellsUsed += SpellCost;
	P->bSeizeUsedThisRound = true;

	TMap<int32, float> CharmByPlayer;
	BuildCharmMap(*this, CharmByPlayer);
	TArray<FHexAlliance> AllianceArray;
	BuildAllianceArray(*this, AllianceArray);
	float DefenderCharm = TargetCopy.State.LastMasterCharmAtDeath;
	if (!TargetOwner && TargetCopy.PreviousOwnerSeat >= 1 && Players.IsValidIndex(TargetCopy.PreviousOwnerSeat - 1)
		&& !Players[TargetCopy.PreviousOwnerSeat - 1].bEliminated)
	{
		// 4.6 第②种：原主仍存活时取原主当前魅力（不计联盟）。
		DefenderCharm = static_cast<float>(Players[TargetCopy.PreviousOwnerSeat - 1].Charm);
	}
	const FHexSeizureEvaluation Eval = HexServantCore::EvaluateSeizure(
		Seat, TargetOwnerSeat, TargetCopy.State.Loyalty, DefenderCharm,
		CharmByPlayer, AllianceArray, FHexSeizureRules());
	const bool bSuccess = HexServantCore::RollSeizure(Eval, MatchRng);

	if (!bSuccess)
	{
		FHexMatchServant* Actual = TargetOwner
			? &TargetOwner->Servant
			: (UnownedIndex != INDEX_NONE ? &UnownedServants[UnownedIndex] : nullptr);
		if (Actual)
		{
			HexServantCore::ApplyLoyaltyChange(Actual->State, static_cast<float>(Rules.SeizureFailLoyaltyBonus));
		}
		Log(FString::Printf(TEXT("座位%d 夺取从者%s 失败（消耗 %d 魔力 / %d 令咒，目标忠诚+%d）"),
			Seat, *TargetCopy.DefId.ToString(), MagicCost, SpellCost, Rules.SeizureFailLoyaltyBonus));
		return true;
	}

	// 成功：发起者原从者变无主（灵体则直接永久消散）。
	if (P->bHasServant)
	{
		if (P->Servant.State.bInSpiritForm)
		{
			P->Servant.State.bPermanentlyDead = true;
			P->Servant.State.bInSpiritForm = false;
		}
		else
		{
			FHexMatchServant Unowned = P->Servant;
			HexServantCore::ApplyMasterDeath(Unowned.State, static_cast<float>(P->Charm), MakeServantRules(Rules));
			Unowned.UnownedSinceRound = Round;
			Unowned.PreviousOwnerSeat = P->Seat;
			UnownedServants.Add(Unowned);
		}
		P->bHasServant = false;
	}

	if (TargetOwner)
	{
		TargetOwner->bHasServant = false;
	}
	else if (UnownedIndex != INDEX_NONE)
	{
		UnownedServants.RemoveAt(UnownedIndex);
	}
	FHexMatchServant NewServant = TargetCopy;
	NewServant.State.MasterPlayerId = Seat;
	NewServant.State.Loyalty = static_cast<float>(FMath::Clamp(Rules.SeizureNewLoyalty, 0, 100));
	NewServant.State.bInSpiritForm = false;
	NewServant.State.bPermanentlyDead = false;
	NewServant.State.SpiritFormRoundsRemaining = 0;
	NewServant.SpiritRecoverRound = INDEX_NONE;
	NewServant.UnownedSinceRound = INDEX_NONE;
	NewServant.PreviousOwnerSeat = 0;
	P->Servant = NewServant;
	P->bHasServant = true;
	if (P->AssignedServantId.IsNone())
	{
		P->AssignedServantId = NewServant.DefId;
	}
	Log(FString::Printf(TEXT("座位%d 夺取从者%s 成功（忠诚重置为 %d）"), Seat, *NewServant.DefId.ToString(), Rules.SeizureNewLoyalty));
	return true;
}

bool FHexMatch::FormAlliance(int32 SeatA, int32 SeatB)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("FormAlliance"), SeatA))
	{
		return false;
	}
	if (!Rules.bEnableAlliance)
	{
		Log(TEXT("FormAlliance 被拒绝：结盟已关闭"));
		return false;
	}
	FHexMatchPlayer* A = GetActingPlayer(*this, SeatA, TEXT("FormAlliance"));
	FHexMatchPlayer* B = GetActingPlayer(*this, SeatB, TEXT("FormAlliance"));
	if (!A || !B || SeatA == SeatB || IsAlliedSeat(*this, SeatA, SeatB))
	{
		Log(TEXT("FormAlliance 被拒绝：席位无效或已在同一联盟"));
		return false;
	}
	TArray<int32> GroupA = GetGroupSeats(*this, SeatA);
	TArray<int32> GroupB = GetGroupSeats(*this, SeatB);
	TArray<int32> Merged = GroupA;
	for (int32 S : GroupB)
	{
		if (!Merged.Contains(S))
		{
			Merged.Add(S);
		}
	}
	if (Merged.Num() > FMath::Max(2, Rules.MaxAllianceSize) || Merged.Num() > 6)
	{
		Log(TEXT("FormAlliance 被拒绝：联盟人数超过上限"));
		return false;
	}

	const int32 IdA = A->AllianceId;
	const int32 IdB = B->AllianceId;
	for (int32 i = Alliances.Num() - 1; i >= 0; --i)
	{
		if ((IdA != 0 && Alliances[i].Id == IdA) || (IdB != 0 && Alliances[i].Id == IdB))
		{
			Alliances.RemoveAt(i);
		}
	}
	int32 NewId = 1;
	for (const FHexMatchAlliance& Existing : Alliances)
	{
		NewId = FMath::Max(NewId, Existing.Id + 1);
	}
	FHexMatchAlliance NewAlliance;
	NewAlliance.Id = NewId;
	NewAlliance.MemberSeats = Merged;
	Alliances.Add(NewAlliance);
	for (int32 S : Merged)
	{
		if (Players.IsValidIndex(S - 1))
		{
			Players[S - 1].AllianceId = NewId;
		}
	}
	ShareKnowledge(*this);
	for (int32 S : Merged)
	{
		for (int32 Other : Merged)
		{
			if (Players.IsValidIndex(S - 1) && Players[S - 1].KnownMaster.IsValidIndex(Other))
			{
				Players[S - 1].KnownMaster[Other] = 1;
			}
		}
	}
	Log(FString::Printf(TEXT("座位%d 与座位%d 结盟（联盟 %d，成员 %d 人）"), SeatA, SeatB, NewId, Merged.Num()));
	return true;
}

bool FHexMatch::LeaveAlliance(int32 Seat)
{
	if (!CanMovePhase(*this, EHexMatchPhase::P1, TEXT("LeaveAlliance"), Seat))
	{
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("LeaveAlliance"));
	if (!P || P->AllianceId == 0)
	{
		Log(TEXT("LeaveAlliance 被拒绝：不在联盟中"));
		return false;
	}
	RemoveSeatFromAlliance(*this, Seat);
	Log(FString::Printf(TEXT("座位%d 解除结盟"), Seat));
	return true;
}

bool FHexMatch::ChoosePendingEvent(int32 Seat, int32 OptionIndex)
{
	FHexMatchPlayer* P = GetPlayer(Seat);
	if (!P || !P->bHasPendingEvent)
	{
		return false;
	}
	const FHexEventDef* Event = HexContent::FindEvent(P->PendingEvent.EventId);
	if (!Event || !Event->Options.IsValidIndex(OptionIndex))
	{
		Log(FString::Printf(TEXT("ChoosePendingEvent 被拒绝：座位%d 选项无效"), Seat));
		return false;
	}
	FString Reason;
	if (!ValidateEventCosts(*this, *P, Event->Options[OptionIndex], Reason))
	{
		Log(FString::Printf(TEXT("ChoosePendingEvent 被拒绝：座位%d %s"), Seat, *Reason));
		return false;
	}
	ApplyEventOptionInternal(*this, *P, *Event, OptionIndex);
	P->bHasPendingEvent = false;
	P->PendingEvent = FHexMatchPendingEvent();
	Log(FString::Printf(TEXT("座位%d 选择事件 %s 选项%d"), Seat, *Event->Id.ToString(), OptionIndex + 1));
	return true;
}

namespace
{
	// =====================================================================
	// 内容效果解释器（v2）：主动技能 / 特殊魔法 / 从者任务奖励 / 被动
	// =====================================================================

	bool ResolveEffectTarget(const FHexMatch& M, int32 Uid, FEffectTargetRef& Out)
	{
		for (int32 Seat = 1; Seat <= M.PlayerCount; ++Seat)
		{
			const FHexMatchPlayer& P = M.Players[Seat - 1];
			if (P.bEliminated)
			{
				continue;
			}
			if (P.MasterUid == Uid)
			{
				Out.Kind = EHexMatchEntityKind::Master;
				Out.Uid = Uid;
				Out.OwnerSeat = Seat;
				Out.Coord = P.MasterCoord;
				Out.HP = P.MasterHP;
				return true;
			}
			for (const FHexMatchUnit& U : P.Units)
			{
				if (U.Uid == Uid)
				{
					if (!U.bDeployed || U.HP <= 0.f)
					{
						return false;
					}
					Out.Kind = EHexMatchEntityKind::Regular;
					Out.Uid = Uid;
					Out.OwnerSeat = Seat;
					Out.Coord = U.Coord;
					Out.HP = U.HP;
					return true;
				}
			}
			if (P.bHasServant && P.Servant.Uid == Uid)
			{
				if (P.Servant.State.bPermanentlyDead || (P.Servant.State.HP <= 0.f && !P.Servant.State.bInSpiritForm))
				{
					return false;
				}
				Out.Kind = EHexMatchEntityKind::Servant;
				Out.Uid = Uid;
				Out.OwnerSeat = Seat;
				Out.Coord = P.Servant.Coord;
				Out.HP = P.Servant.State.HP;
				Out.bSpirit = P.Servant.State.bInSpiritForm;
				return true;
			}
		}
		for (const FHexMatchElite& E : M.Elites)
		{
			if (E.Uid == Uid && E.bAlive)
			{
				Out.Kind = EHexMatchEntityKind::Elite;
				Out.Uid = Uid;
				Out.OwnerSeat = 0;
				Out.Coord = E.Coord;
				Out.HP = E.HP;
				return true;
			}
		}
		return false;
	}

	FHexMatchUnit* FindEffectRegularUnit(FHexMatch& M, int32 Uid, int32* OutSeat = nullptr)
	{
		for (FHexMatchPlayer& P : M.Players)
		{
			for (FHexMatchUnit& U : P.Units)
			{
				if (U.Uid == Uid)
				{
					if (OutSeat) { *OutSeat = P.Seat; }
					return &U;
				}
			}
		}
		return nullptr;
	}

	FHexMatchServant* FindEffectOwnedServant(FHexMatch& M, int32 Uid, int32* OutSeat = nullptr)
	{
		for (FHexMatchPlayer& P : M.Players)
		{
			if (P.bHasServant && P.Servant.Uid == Uid)
			{
				if (OutSeat) { *OutSeat = P.Seat; }
				return &P.Servant;
			}
		}
		return nullptr;
	}

	FHexMatchElite* FindEffectElite(FHexMatch& M, int32 Uid)
	{
		for (FHexMatchElite& E : M.Elites)
		{
			if (E.Uid == Uid)
			{
				return &E;
			}
		}
		return nullptr;
	}

	bool IsEffectEnemySeat(const FHexMatch& M, int32 SourceSeat, int32 TargetSeat)
	{
		if (TargetSeat <= 0)
		{
			return true;
		}
		return TargetSeat != SourceSeat && !IsAlliedSeat(M, SourceSeat, TargetSeat);
	}

	bool IsEffectTargetAllowed(const FHexMatch& M, int32 SourceSeat, int32 TargetUid, bool bAllowSpirit,
		FEffectTargetRef& OutTarget)
	{
		if (!M.Players.IsValidIndex(SourceSeat - 1) || M.Players[SourceSeat - 1].bEliminated)
		{
			return false;
		}
		if (!ResolveEffectTarget(M, TargetUid, OutTarget))
		{
			return false;
		}
		if (OutTarget.Kind != EHexMatchEntityKind::Elite && !IsEffectEnemySeat(M, SourceSeat, OutTarget.OwnerSeat))
		{
			return false;
		}
		if (OutTarget.Kind == EHexMatchEntityKind::Master && !PlayerKnowsSeat(M.Players[SourceSeat - 1], OutTarget.OwnerSeat))
		{
			return false;
		}
		if (OutTarget.Kind == EHexMatchEntityKind::Servant && OutTarget.bSpirit && !bAllowSpirit)
		{
			return false;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(SourceSeat);
		return Vision.Contains(OutTarget.Coord);
	}

	void CollectEnemyTargetsForEffect(const FHexMatch& M, int32 SourceSeat, const FHexCoord& Origin,
		int32 RangeCells, bool bAllowSpirit, bool bUseEffectiveRange, TArray<FEffectTargetRef>& OutTargets)
	{
		TArray<int32> CandidateUids;
		for (const FHexMatchPlayer& P : M.Players)
		{
			if (P.bEliminated)
			{
				continue;
			}
			CandidateUids.Add(P.MasterUid);
			for (const FHexMatchUnit& U : P.Units)
			{
				if (U.bDeployed)
				{
					CandidateUids.Add(U.Uid);
				}
			}
			if (P.bHasServant)
			{
				CandidateUids.Add(P.Servant.Uid);
			}
		}
		for (const FHexMatchElite& E : M.Elites)
		{
			if (E.bAlive)
			{
				CandidateUids.Add(E.Uid);
			}
		}

		TSet<int32> Seen;
		for (int32 CandidateUid : CandidateUids)
		{
			if (Seen.Contains(CandidateUid))
			{
				continue;
			}
			Seen.Add(CandidateUid);
			FEffectTargetRef Target;
			if (!IsEffectTargetAllowed(M, SourceSeat, CandidateUid, bAllowSpirit, Target))
			{
				continue;
			}
			const int32 Distance = HexMap::Distance(Origin, Target.Coord);
			const int32 Allowed = bUseEffectiveRange ? EffectiveRangeCells(M, Origin, Target.Coord, RangeCells) : RangeCells;
			if (Distance <= Allowed)
			{
				OutTargets.Add(Target);
			}
		}
	}

	int32 EffectTargetKindPriority(const FEffectTargetRef& T, bool bSplashOrder)
	{
		if (T.Kind == EHexMatchEntityKind::Elite)
		{
			return 3;
		}
		if (bSplashOrder)
		{
			if (T.Kind == EHexMatchEntityKind::Servant) { return 0; }
			if (T.Kind == EHexMatchEntityKind::Regular) { return 1; }
			return 2; // Master
		}
		if (T.Kind == EHexMatchEntityKind::Servant) { return 0; }
		if (T.Kind == EHexMatchEntityKind::Master) { return 1; }
		return 2; // Regular
	}

	void SortEffectTargets(TArray<FEffectTargetRef>& Targets, const FHexCoord& Origin, bool bSplashOrder)
	{
		Targets.Sort([&](const FEffectTargetRef& A, const FEffectTargetRef& B)
		{
			const int32 PriorityA = EffectTargetKindPriority(A, bSplashOrder);
			const int32 PriorityB = EffectTargetKindPriority(B, bSplashOrder);
			if (bSplashOrder)
			{
				if (PriorityA != PriorityB) { return PriorityA < PriorityB; }
				if (A.HP != B.HP) { return A.HP < B.HP; }
				if (A.OwnerSeat != B.OwnerSeat) { return A.OwnerSeat < B.OwnerSeat; }
				return A.Uid < B.Uid;
			}
			const int32 DistA = HexMap::Distance(Origin, A.Coord);
			const int32 DistB = HexMap::Distance(Origin, B.Coord);
			if (DistA != DistB) { return DistA < DistB; }
			if (PriorityA != PriorityB) { return PriorityA < PriorityB; }
			if (A.HP != B.HP) { return A.HP < B.HP; }
			if (A.OwnerSeat != B.OwnerSeat) { return A.OwnerSeat < B.OwnerSeat; }
			return A.Uid < B.Uid;
		});
	}

	int32 MaxTargetsFromEffects(const TArray<FHexEffectDef>& Effects)
	{
		int32 MaxTargets = 1;
		for (const FHexEffectDef& Effect : Effects)
		{
			if (Effect.Type == EHexEffectType::DamageMultipleAtk || Effect.Type == EHexEffectType::DamageMultipleFlat)
			{
				MaxTargets = FMath::Max(MaxTargets, Effect.IntA);
			}
		}
		return FMath::Max(1, MaxTargets);
	}

	bool SkillHasEffect(const FHexSkillDef& Skill, EHexEffectType Type)
	{
		for (const FHexEffectDef& Effect : Skill.Effects)
		{
			if (Effect.Type == Type)
			{
				return true;
			}
		}
		return false;
	}

	struct FMatchEffectContext
	{
		int32 OwnerSeat = 0;
		FHexMatchServant* SourceServant = nullptr;
		int32 SourceServantUid = INDEX_NONE;
		float SourceATK = 0.f;
		const FHexSkillDef* Skill = nullptr;
		int32 SkillIndex = INDEX_NONE;
		bool bFromSpell = false;
		bool bP2Skill = false;
		bool bAllowSpiritTarget = false;
		TArray<int32> TargetUids;
		FHexCoord TargetCoord;
		int32 Hits = 0;
		int32 Kills = 0;
		float ActualDamage = 0.f;
		int32 MovedCells = 0;
	};

	float ApplyDamageReduction(float Amount, float Reduction)
	{
		if (Amount <= 0.f || Reduction <= 0.f)
		{
			return Amount;
		}
		const float Factor = 1.f - FMath::Clamp(Reduction, 0.f, 0.80f);
		const float Reduced = static_cast<float>(FMath::RoundToInt(Amount * Factor));
		return FMath::Max(1.f, Reduced);
	}

	float AbsorbShield(float& Shield, float Amount)
	{
		if (Amount <= 0.f || Shield <= 0.f)
		{
			return Amount;
		}
		const float Absorbed = FMath::Min(Shield, Amount);
		Shield -= Absorbed;
		return Amount - Absorbed;
	}

	/** P2 版本“死亡爆炸”选目标：按格距找最近敌人，不要求视野；暗棋御主仍需原主知悉。 */
	int32 FindNearestEnemyForExplosion(const FHexMatch& M, int32 SourceSeat, const FHexCoord& Origin, int32 RangeCells)
	{
		const FHexMatchPlayer* SourceP = M.GetPlayer(SourceSeat);
		if (!SourceP || SourceP->bEliminated || RangeCells <= 0)
		{
			return INDEX_NONE;
		}
		int32 BestUid = INDEX_NONE;
		int32 BestDistance = TNumericLimits<int32>::Max();
		float BestHP = TNumericLimits<float>::Max();
		auto Consider = [&](int32 Uid, const FHexCoord& Coord, float HP)
		{
			const int32 Dist = HexMap::Distance(Origin, Coord);
			if (Dist > RangeCells)
			{
				return;
			}
			if (Dist < BestDistance || (Dist == BestDistance && HP < BestHP - 1.e-4f))
			{
				BestUid = Uid;
				BestDistance = Dist;
				BestHP = HP;
			}
		};
		for (const FHexMatchPlayer& Other : M.Players)
		{
			if (Other.Seat == SourceSeat || Other.bEliminated || IsAlliedSeat(M, SourceSeat, Other.Seat))
			{
				continue;
			}
			for (const FHexMatchUnit& U : Other.Units)
			{
				if (U.bDeployed && U.HP > 0.f)
				{
					Consider(U.Uid, U.Coord, U.HP);
				}
			}
			if (Other.bHasServant && !Other.Servant.State.bInSpiritForm && !Other.Servant.State.bPermanentlyDead
				&& Other.Servant.State.HP > 0.f)
			{
				Consider(Other.Servant.Uid, Other.Servant.Coord, Other.Servant.State.HP);
			}
			if (Other.MasterHP > 0.f && PlayerKnowsSeat(*SourceP, Other.Seat))
			{
				Consider(Other.MasterUid, Other.MasterCoord, Other.MasterHP);
			}
		}
		for (const FHexMatchElite& E : M.Elites)
		{
			if (E.bAlive && E.HP > 0.f)
			{
				Consider(E.Uid, E.Coord, E.HP);
			}
		}
		return BestUid;
	}

	/**
	 * 对单个目标结算一次 P1/P2 效果伤害。返回实际 HP 伤害；并累计上下文 Hits/ActualDamage/Kills。
	 * 注意：目标为御主时，最后把该御主的出局交给 EliminateMaster 处理（多目标效果应先结算非御主）。
	 */
	float DamageEntityForEffect(FHexMatch& M, FMatchEffectContext& Ctx, int32 TargetUid, float RawDamage)
	{
		if (RawDamage <= 0.f || !M.Players.IsValidIndex(Ctx.OwnerSeat - 1) || M.Players[Ctx.OwnerSeat - 1].bEliminated)
		{
			return 0.f;
		}
		FEffectTargetRef Target;
		if (!ResolveEffectTarget(M, TargetUid, Target))
		{
			return 0.f;
		}
		if (Target.Kind != EHexMatchEntityKind::Elite && !IsEffectEnemySeat(M, Ctx.OwnerSeat, Target.OwnerSeat))
		{
			return 0.f;
		}

		FHexMatchPlayer& Source = M.Players[Ctx.OwnerSeat - 1];
		float ActualHP = 0.f;
		bool bDefeatedTarget = false;
		++Ctx.Hits;

		if (Target.Kind == EHexMatchEntityKind::Regular)
		{
			FHexMatchUnit* U = FindEffectRegularUnit(M, TargetUid);
			if (!U || !U->bDeployed)
			{
				return 0.f;
			}
			const FHexUnitDef* Def = HexContent::FindUnit(U->DefId);
			float Damage = ApplyDamageReduction(RawDamage, U->DamageReduction);
			Damage = AbsorbShield(U->Shield, Damage);
			const float HPBefore = U->HP;
			const bool bWouldBeLethal = Damage > 0.f && Damage >= HPBefore;
			if (bWouldBeLethal && Def && Def->Trait.Type == EHexEffectType::SurviveLethalOncePerGame && !U->bSurviveLethalUsed)
			{
				// 每局第一次致命伤害：以 1 HP 存活（P2 技能/魔法造成的伤害也触发）。
				U->bSurviveLethalUsed = true;
				ActualHP = FMath::Max(0.f, HPBefore - 1.f);
				U->HP = 1.f;
			}
			else if (Damage > 0.f)
			{
				ActualHP = FMath::Min(Damage, U->HP);
				U->HP -= ActualHP;
			}
			if (U->HP <= 0.f)
			{
				const int32 TargetOwner = Target.OwnerSeat;
				FHexMatchPlayer& Owner = M.Players[TargetOwner - 1];
				const FHexCoord DeadCoord = Target.Coord;
				const int32 DeadOwnerSeat = TargetOwner;
				Owner.Units.RemoveAll([TargetUid](const FHexMatchUnit& X) { return X.Uid == TargetUid; });
				Source.Mana += 1;
				GainExp(M, Ctx.OwnerSeat, 1);
				++Ctx.Kills;
				bDefeatedTarget = true;
				M.Log(FString::Printf(TEXT("座位%d 的效果击败座位%d 的常规弈子：+1魔力 +1经验"), Ctx.OwnerSeat, TargetOwner));
				if (Def && Def->Trait.Type == EHexEffectType::DeathGrantMagic && !Owner.bEliminated)
				{
					Owner.Mana += Def->Trait.IntA;
				}
				if (Def && Def->Trait.Type == EHexEffectType::DeathExplodeNearest
					&& Def->Trait.IntA > 0 && Def->Trait.IntB > 0 && !Owner.bEliminated)
				{
					const int32 NearestUid = FindNearestEnemyForExplosion(M, DeadOwnerSeat, DeadCoord, Def->Trait.IntB);
					if (NearestUid != INDEX_NONE)
					{
						FMatchEffectContext BlastCtx;
						BlastCtx.OwnerSeat = DeadOwnerSeat;
						BlastCtx.TargetUids.Add(NearestUid);
						DamageEntityForEffect(M, BlastCtx, NearestUid, static_cast<float>(Def->Trait.IntA));
					}
				}
			}
		}
		else if (Target.Kind == EHexMatchEntityKind::Servant)
		{
			int32 TargetOwner = 0;
			FHexMatchPlayer* Owner = nullptr;
			for (FHexMatchPlayer& P : M.Players)
			{
				if (P.bHasServant && P.Servant.Uid == TargetUid)
				{
					TargetOwner = P.Seat;
					Owner = &P;
					break;
				}
			}
			if (!Owner)
			{
				return 0.f;
			}
			const bool bWasSpirit = Owner->Servant.State.bInSpiritForm;
			float Damage = ApplyDamageReduction(RawDamage, Owner->Servant.DamageReduction);
			Damage = AbsorbShield(Owner->Servant.Shield, Damage);
			if (Damage > 0.f)
			{
				ActualHP = FMath::Min(Damage, Owner->Servant.State.HP);
				DamageOwnedServant(M, *Owner, Damage, false);
			}
			const bool bNowSpirit = Owner->bHasServant && Owner->Servant.State.bInSpiritForm && !bWasSpirit;
			const bool bNowPermanent = Owner->bHasServant && Owner->Servant.State.bPermanentlyDead && !bWasSpirit;
			if (bNowSpirit)
			{
				++Ctx.Kills;
				bDefeatedTarget = true;
				Source.Mana += 3;
				GainExp(M, Ctx.OwnerSeat, 3);
				AddCharm(Source, 2);
				M.Log(FString::Printf(TEXT("座位%d 的效果使敌方从者进入灵体化：+3魔力 +3经验 +2魅力"), Ctx.OwnerSeat));
			}
			else if (bNowPermanent || !Owner->bHasServant)
			{
				++Ctx.Kills;
				bDefeatedTarget = true;
				GainExp(M, Ctx.OwnerSeat, 2);
				M.Log(FString::Printf(TEXT("座位%d 的效果永久击杀敌方从者：+2经验"), Ctx.OwnerSeat));
			}
		}
		else if (Target.Kind == EHexMatchEntityKind::Master)
		{
			FHexMatchPlayer* Owner = M.GetPlayer(Target.OwnerSeat);
			if (!Owner || Owner->bEliminated)
			{
				return 0.f;
			}
			float Damage = ApplyDamageReduction(RawDamage, Owner->MasterDamageReduction);
			Damage = AbsorbShield(Owner->MasterShield, Damage);
			if (Damage > 0.f)
			{
				ActualHP = FMath::Min(Damage, Owner->MasterHP);
				Owner->MasterHP -= ActualHP;
			}
			if (Owner->MasterHP <= 0.f)
			{
				EliminateMaster(M, Target.OwnerSeat, Ctx.OwnerSeat, false);
				bDefeatedTarget = true;
			}
		}
		else if (Target.Kind == EHexMatchEntityKind::Elite)
		{
			FHexMatchElite* E = FindEffectElite(M, TargetUid);
			if (!E || !E->bAlive)
			{
				return 0.f;
			}
			ActualHP = FMath::Min(RawDamage, E->HP);
			E->HP -= ActualHP;
			if (E->HP <= 0.f)
			{
				E->bAlive = false;
				bDefeatedTarget = true;
				Source.Mana += E->RewardMagic;
				GainExp(M, Ctx.OwnerSeat, E->RewardExp);
				M.Log(FString::Printf(TEXT("座位%d 的效果击败精英 %s：+%d魔力 +%d经验"),
					Ctx.OwnerSeat, *E->DefId.ToString(), E->RewardMagic, E->RewardExp));
			}
		}

		Ctx.ActualDamage += ActualHP;
		if (bDefeatedTarget && Ctx.SourceServant && Ctx.SourceServant->OnKillGainMagic > 0.f)
		{
			Source.Mana += FMath::RoundToInt(Ctx.SourceServant->OnKillGainMagic);
		}
		return ActualHP;
	}

	// ---------- 属性 / 技能修改 ----------

	void ApplyStatToServant(FHexMatchServant& S, const FHexEffectDef& Effect)
	{
		const float V = Effect.ValueA;
		switch (Effect.Stat)
		{
		case EHexStat::MaxHPFlat:
			S.State.MaxHP += V; S.State.HP += V; break;
		case EHexStat::MaxHPPercent:
		{
			const float Add = S.State.MaxHP * V;
			S.State.MaxHP += Add; S.State.HP += Add;
			break;
		}
		case EHexStat::AttackFlat:
			S.ATK += V; break;
		case EHexStat::AttackPercent:
			S.ATK *= (1.f + V); break;
		case EHexStat::VisionFlat:
			S.VisionCells += FMath::RoundToInt(V); break;
		case EHexStat::MoveSpeedFlat:
			S.MoveSpeed += V; break;
		case EHexStat::P1MoveFlat:
			S.P1MoveBase += FMath::RoundToInt(V);
			S.P1MoveRemaining += FMath::RoundToInt(V);
			break;
		case EHexStat::DamageReductionPercent:
			S.DamageReduction = FMath::Clamp(S.DamageReduction + V, 0.f, 0.80f); break;
		case EHexStat::DamageVsServantPercent:
			S.DamageVsServantBonus += V; break;
		default:
			break;
		}
		S.State.HP = FMath::Clamp(S.State.HP, 1.f, S.State.MaxHP);
	}

	void ApplyStatToUnit(FHexMatchUnit& U, const FHexEffectDef& Effect)
	{
		const float V = Effect.ValueA;
		switch (Effect.Stat)
		{
		case EHexStat::MaxHPFlat:
			U.MaxHP += V; U.HP += V; break;
		case EHexStat::MaxHPPercent:
		{
			const float Add = U.MaxHP * V;
			U.MaxHP += Add; U.HP += Add;
			break;
		}
		case EHexStat::AttackFlat:
			U.ATK += V; break;
		case EHexStat::AttackPercent:
			U.ATK *= (1.f + V); break;
		case EHexStat::VisionFlat:
			U.VisionCells += FMath::RoundToInt(V); break;
		case EHexStat::MoveSpeedFlat:
			U.MoveSpeed += V; break;
		case EHexStat::P1MoveFlat:
			U.P1MoveBase += FMath::RoundToInt(V);
			U.P1MoveRemaining += FMath::RoundToInt(V);
			break;
		case EHexStat::DamageReductionPercent:
			U.DamageReduction = FMath::Clamp(U.DamageReduction + V, 0.f, 0.80f); break;
		case EHexStat::DamageVsServantPercent:
			U.DamageVsServantBonus += V; break;
		default:
			break;
		}
		U.HP = FMath::Clamp(U.HP, 1.f, U.MaxHP);
	}

	void ApplyStatEffect(FHexMatch& M, FMatchEffectContext& Ctx, const FHexEffectDef& Effect)
	{
		FHexMatchPlayer* P = M.GetPlayer(Ctx.OwnerSeat);
		if (!P)
		{
			return;
		}
		switch (Effect.Scope)
		{
		case EHexStatScope::ThisServant:
			if (Ctx.SourceServant)
			{
				ApplyStatToServant(*Ctx.SourceServant, Effect);
			}
			break;
		case EHexStatScope::EquippedUnit:
			if (Ctx.SourceServant)
			{
				ApplyStatToServant(*Ctx.SourceServant, Effect);
			}
			break;
		case EHexStatScope::Master:
			switch (Effect.Stat)
			{
			case EHexStat::MaxHPFlat:
				P->MasterMaxHP += Effect.ValueA; P->MasterHP += Effect.ValueA; break;
			case EHexStat::MaxHPPercent:
				P->MasterMaxHP *= (1.f + Effect.ValueA); break;
			case EHexStat::DamageReductionPercent:
				P->MasterDamageReduction = FMath::Clamp(P->MasterDamageReduction + Effect.ValueA, 0.f, 0.80f); break;
			default:
				break;
			}
			break;
		case EHexStatScope::OwnRegularUnits:
			for (FHexMatchUnit& U : P->Units)
			{
				ApplyStatToUnit(U, Effect);
			}
			break;
		case EHexStatScope::OwnNonMasterUnits:
			for (FHexMatchUnit& U : P->Units)
			{
				ApplyStatToUnit(U, Effect);
			}
			if (P->bHasServant)
			{
				ApplyStatToServant(P->Servant, Effect);
			}
			break;
		case EHexStatScope::OwnServants:
			if (P->bHasServant)
			{
				ApplyStatToServant(P->Servant, Effect);
			}
			break;
		case EHexStatScope::OwnAllUnits:
			for (FHexMatchUnit& U : P->Units) { ApplyStatToUnit(U, Effect); }
			if (P->bHasServant) { ApplyStatToServant(P->Servant, Effect); }
			break;
		default:
			break;
		}
	}

	void ApplyModifySkillEffect(FHexMatchServant& S, const FHexEffectDef& Effect)
	{
		const FHexServantDef* Def = FindServantDef(S.DefId);
		if (!Def)
		{
			return;
		}
		int32 Index = INDEX_NONE;
		for (int32 i = 0; i < Def->Skills.Num(); ++i)
		{
			if (Def->Skills[i].Id == Effect.RefId)
			{
				Index = i;
				break;
			}
		}
		if (Index < 0 || Index > 2)
		{
			return;
		}
		switch (Effect.SkillMod)
		{
		case EHexSkillMod::DamageCoefSet: S.SkillDamageCoefOverride[Index] = Effect.ValueA; break;
		case EHexSkillMod::RangeAdd: S.SkillRangeAdd[Index] += Effect.IntA; break;
		case EHexSkillMod::CooldownAdd: S.SkillCooldownAdd[Index] += Effect.IntA; break;
		case EHexSkillMod::SplashCountAdd: S.SkillSplashCountAdd[Index] += Effect.IntA; break;
		case EHexSkillMod::SplashCoefSet: S.SkillSplashCoefOverride[Index] = Effect.ValueA; break;
		case EHexSkillMod::VsServantDamagePercentAdd: S.SkillVsServantBonus[Index] += Effect.ValueA; break;
		case EHexSkillMod::ShieldAmountSet: S.SkillShieldAmountOverride[Index] = Effect.IntA; break;
		case EHexSkillMod::ShieldRangeSet: S.SkillShieldRangeOverride[Index] = Effect.IntA; break;
		default: break;
		}
	}

	// ---------- 任务 ----------

	void ApplyRewardEffectList(FHexMatch& M, FMatchEffectContext& Ctx, const TArray<FHexEffectDef>& Effects)
	{
		for (const FHexEffectDef& Effect : Effects)
		{
			switch (Effect.Type)
			{
			case EHexEffectType::SetServantLoyalty:
				if (Ctx.SourceServant)
				{
					Ctx.SourceServant->State.Loyalty = static_cast<float>(FMath::Clamp(Effect.IntA, 0, 100));
				}
				break;
			case EHexEffectType::AddStat:
				ApplyStatEffect(M, Ctx, Effect);
				break;
			case EHexEffectType::ModifySkill:
				if (Ctx.SourceServant)
				{
					ApplyModifySkillEffect(*Ctx.SourceServant, Effect);
				}
				break;
			case EHexEffectType::GrantMasterAuraDamageReduction:
				if (Ctx.SourceServant)
				{
					Ctx.SourceServant->MasterAuraRange = Effect.IntA;
					Ctx.SourceServant->MasterAuraReduction = Effect.ValueA;
				}
				break;
			case EHexEffectType::GainMagic:
				if (M.Players.IsValidIndex(Ctx.OwnerSeat - 1))
				{
					M.Players[Ctx.OwnerSeat - 1].Mana += Effect.IntA;
				}
				break;
			case EHexEffectType::GainExp:
				GainExp(M, Ctx.OwnerSeat, Effect.IntA);
				break;
			case EHexEffectType::GainCharm:
				if (M.Players.IsValidIndex(Ctx.OwnerSeat - 1))
				{
					AddCharm(M.Players[Ctx.OwnerSeat - 1], Effect.IntA);
				}
				break;
			default:
				break;
			}
		}
	}

	FHexQuestDef const* FindServantQuest(const FHexMatchServant& S)
	{
		if (!S.QuestDefId.IsNone())
		{
			if (const FHexServantDef* Def = FindServantDef(S.DefId))
			{
				for (const FHexQuestDef& Q : Def->Quests)
				{
					if (Q.Id == S.QuestDefId)
					{
						return &Q;
					}
				}
			}
		}
		return nullptr;
	}

	void AddQuestProgress(FHexMatch& M, int32 Seat, EHexQuestTracker Tracker, float Amount)
	{
		if (!M.Rules.bEnableServantQuests || Tracker == EHexQuestTracker::None || Amount == 0.f)
		{
			return;
		}
		FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated || !P->bHasServant || P->Servant.State.bPermanentlyDead || P->Servant.bQuestCompleted)
		{
			return;
		}
		const FHexQuestDef* Quest = FindServantQuest(P->Servant);
		if (!Quest || Quest->Tracker != Tracker)
		{
			return;
		}
		const int32 Delta = FMath::RoundToInt(Amount);
		if (Delta <= 0)
		{
			return;
		}
		P->Servant.QuestProgress = FMath::Min(Quest->TargetValue, P->Servant.QuestProgress + Delta);
		M.Log(FString::Printf(TEXT("座位%d 从者任务 %s：%d/%d"), Seat, *Quest->Name, P->Servant.QuestProgress, Quest->TargetValue));
		if (P->Servant.QuestProgress >= Quest->TargetValue)
		{
			P->Servant.bQuestCompleted = true;
			FMatchEffectContext RewardCtx;
			RewardCtx.OwnerSeat = Seat;
			RewardCtx.SourceServant = &P->Servant;
			RewardCtx.SourceServantUid = P->Servant.Uid;
			ApplyRewardEffectList(M, RewardCtx, Quest->Rewards);
			if (HasAugment(*P, TEXT("Aug_GrailScholar")))
			{
				GainExp(M, Seat, 3);
			}
			M.Log(FString::Printf(TEXT("座位%d 完成从者任务 %s"), Seat, *Quest->Name));
		}
	}
}

namespace
{
	void SortTargetUidsNonMasterLast(const FHexMatch& M, TArray<int32>& Uids)
	{
		Uids.Sort([&M](const int32& A, const int32& B)
		{
			FEffectTargetRef RA;
			FEffectTargetRef RB;
			const bool bAValid = ResolveEffectTarget(M, A, RA);
			const bool bBValid = ResolveEffectTarget(M, B, RB);
			const int32 TA = bAValid && RA.Kind == EHexMatchEntityKind::Master ? 1 : 0;
			const int32 TB = bBValid && RB.Kind == EHexMatchEntityKind::Master ? 1 : 0;
			return TA < TB;
		});
	}

	bool BuildActiveTargetPlan(const FHexMatch& M, int32 Seat, const FHexCoord& Origin, int32 BaseRange,
		EHexSkillTarget TargetType, int32 MaxTargets, bool bRequiresVision, bool bAllowSpirit,
		const FHexCoord& InCoord, const TArray<int32>& InTargetUids, TArray<int32>& OutUids, FHexCoord& OutCoord, FString& OutReason)
	{
		OutUids.Reset();
		OutCoord = InCoord;
		if (!M.Players.IsValidIndex(Seat - 1) || M.Players[Seat - 1].bEliminated)
		{
			OutReason = TEXT("座位无效或已出局");
			return false;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);

		auto ValidateOneTarget = [&](int32 Uid) -> bool
		{
			FEffectTargetRef Target;
			if (!IsEffectTargetAllowed(M, Seat, Uid, bAllowSpirit, Target))
			{
				OutReason = TEXT("目标不可见/非敌方/不可选中");
				return false;
			}
			if (HexMap::Distance(Origin, Target.Coord) > EffectiveRangeCells(M, Origin, Target.Coord, BaseRange))
			{
				OutReason = TEXT("目标超出射程");
				return false;
			}
			return true;
		};

		switch (TargetType)
		{
		case EHexSkillTarget::Self:
			return true;
		case EHexSkillTarget::Cell:
		{
			if (!FindTile(M, InCoord))
			{
				OutReason = TEXT("目标格不存在");
				return false;
			}
			if (HexMap::Distance(Origin, InCoord) > EffectiveRangeCells(M, Origin, InCoord, BaseRange))
			{
				OutReason = TEXT("目标格超出射程");
				return false;
			}
			if (bRequiresVision && !Vision.Contains(InCoord))
			{
				OutReason = TEXT("目标格不可见");
				return false;
			}
			OutCoord = InCoord;
			return true;
		}
		case EHexSkillTarget::EnemyUnit:
		{
			if (InTargetUids.Num() != 1)
			{
				OutReason = TEXT("该技能需要且只能指定一个目标");
				return false;
			}
			if (!ValidateOneTarget(InTargetUids[0]))
			{
				return false;
			}
			OutUids.Add(InTargetUids[0]);
			return true;
		}
		case EHexSkillTarget::EnemyUnits:
		{
			if (InTargetUids.Num() > MaxTargets)
			{
				OutReason = TEXT("目标数量超过技能上限");
				return false;
			}
			if (InTargetUids.IsEmpty())
			{
				TArray<FEffectTargetRef> Candidates;
				CollectEnemyTargetsForEffect(M, Seat, Origin, BaseRange, bAllowSpirit, true, Candidates);
				SortEffectTargets(Candidates, Origin, false);
				for (const FEffectTargetRef& Candidate : Candidates)
				{
					if (OutUids.Num() >= MaxTargets)
					{
						break;
					}
					OutUids.Add(Candidate.Uid);
				}
				if (OutUids.IsEmpty())
				{
					OutReason = TEXT("射程内没有可见敌方单位");
					return false;
				}
			}
			else
			{
				TSet<int32> Seen;
				for (int32 Uid : InTargetUids)
				{
					if (Seen.Contains(Uid))
					{
						OutReason = TEXT("目标重复");
						return false;
					}
					Seen.Add(Uid);
					if (!ValidateOneTarget(Uid))
					{
						return false;
					}
					OutUids.Add(Uid);
				}
			}
			// 多目标同时结算时先把非御主目标打掉，御主最后（规则 6.4）。
			SortTargetUidsNonMasterLast(M, OutUids);
			return true;
		}
		default:
			return true;
		}
	}

	bool ValidateActiveEffectsUse(const FHexMatch& M, int32 Seat, const FHexMatchServant* S,
		const TArray<FHexEffectDef>& Effects, const TArray<int32>& TargetUids, const FHexCoord& TargetCoord, FString& OutReason)
	{
		const FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P)
		{
			OutReason = TEXT("座位无效");
			return false;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		for (const FHexEffectDef& Effect : Effects)
		{
			switch (Effect.Type)
			{
			case EHexEffectType::MoveSelfToVisibleCell:
				if (!S)
				{
					OutReason = TEXT("没有可移动的从者");
					return false;
				}
				if (S->bNewThisRound)
				{
					OutReason = TEXT("本回合新召唤的从者不能移动");
					return false;
				}
				if (!FindTile(M, TargetCoord) || !IsValidPlacementCell(M, TargetCoord)
					|| PlayerHasUnitAt(M, Seat, TargetCoord, S->Uid) || TargetCoord == S->Coord
					|| !Vision.Contains(TargetCoord)
					|| HexMap::Distance(S->Coord, TargetCoord) > Effect.IntA)
				{
					OutReason = TEXT("位移目标格不可用");
					return false;
				}
				break;
			case EHexEffectType::AddP1MoveThisRound:
				if (S && S->bNewThisRound)
				{
					OutReason = TEXT("本回合新召唤的从者不能获得额外移动");
					return false;
				}
				break;
			case EHexEffectType::MoveMasterToVisibleCell:
				if (!FindTile(M, TargetCoord) || !IsValidPlacementCell(M, TargetCoord)
					|| PlayerHasUnitAt(M, Seat, TargetCoord, P->MasterUid) || TargetCoord == P->MasterCoord
					|| !Vision.Contains(TargetCoord)
					|| HexMap::Distance(P->MasterCoord, TargetCoord) > Effect.IntA)
				{
					OutReason = TEXT("御主位移目标格不可用");
					return false;
				}
				break;
			case EHexEffectType::RevealArea:
				if (!FindTile(M, TargetCoord))
				{
					OutReason = TEXT("揭示目标格不存在");
					return false;
				}
				break;
			case EHexEffectType::KillSpiritServant:
			{
				if (TargetUids.IsEmpty())
				{
					OutReason = TEXT("没有可以击杀的灵体从者");
					return false;
				}
				bool bAny = false;
				for (int32 Uid : TargetUids)
				{
					FEffectTargetRef Target;
					if (ResolveEffectTarget(M, Uid, Target) && Target.Kind == EHexMatchEntityKind::Servant && Target.bSpirit)
					{
						bAny = true;
					}
				}
				if (!bAny)
				{
					OutReason = TEXT("目标不是灵体化从者");
					return false;
				}
				break;
			}
			case EHexEffectType::DamageSingle:
			case EHexEffectType::DamageSingleHealMaster:
			case EHexEffectType::DamagePrimaryPlusSplash:
				if (TargetUids.Num() != 1)
				{
					OutReason = TEXT("伤害技能需要且只能指定一个目标");
					return false;
				}
				break;
			case EHexEffectType::DamageMultipleAtk:
			case EHexEffectType::DamageMultipleFlat:
				if (TargetUids.IsEmpty() || TargetUids.Num() > Effect.IntA)
				{
					OutReason = TEXT("多目标伤害的目标数量不合法");
					return false;
				}
				break;
			default:
				break;
			}
		}
		return true;
	}

	int32 GetServantCooldownReduction(const FHexMatchPlayer& P)
	{
		int32 Reduction = 0;
		for (const FName& AugmentId : P.Augments)
		{
			if (const FHexShopItemDef* Item = HexContent::FindShopItem(AugmentId))
			{
				for (const FHexEffectDef& Effect : Item->Effects)
				{
					if (Effect.Type == EHexEffectType::AddStat && Effect.Stat == EHexStat::ServantSkillCooldownReduction)
					{
						Reduction += FMath::RoundToInt(Effect.ValueA);
					}
				}
			}
		}
		return Reduction;
	}

	int32 GetEffectiveSkillCooldown(const FHexMatchPlayer& P, const FHexMatchServant& S, const FHexSkillDef& Skill, int32 SkillIndex)
	{
		if (Skill.Cooldown <= 0)
		{
			return 0;
		}
		const int32 Modified = Skill.Cooldown + S.SkillCooldownAdd[SkillIndex];
		return FMath::Max(1, Modified - GetServantCooldownReduction(P));
	}

	float AdjustSkillDamageForTarget(const FHexMatch& M, const FMatchEffectContext& Ctx, int32 TargetUid, float RawDamage)
	{
		FEffectTargetRef Target;
		float Multiplier = 1.f;
		if (ResolveEffectTarget(M, TargetUid, Target) && Target.Kind == EHexMatchEntityKind::Servant && Ctx.SourceServant)
		{
			float Bonus = Ctx.SourceServant->DamageVsServantBonus;
			if (Ctx.SkillIndex >= 0 && Ctx.SkillIndex <= 2)
			{
				Bonus += Ctx.SourceServant->SkillVsServantBonus[Ctx.SkillIndex];
			}
			Multiplier += Bonus;
		}
		return FMath::Max(0.f, static_cast<float>(FMath::RoundToInt(RawDamage * Multiplier)));
	}

	float SkillDamageCoefficient(const FMatchEffectContext& Ctx, float Base, bool bSplash)
	{
		if (Ctx.SourceServant && Ctx.SkillIndex >= 0 && Ctx.SkillIndex <= 2)
		{
			if (bSplash)
			{
				if (Ctx.SourceServant->SkillSplashCoefOverride[Ctx.SkillIndex] > 0.f)
				{
					return Ctx.SourceServant->SkillSplashCoefOverride[Ctx.SkillIndex];
				}
			}
			else if (Ctx.SourceServant->SkillDamageCoefOverride[Ctx.SkillIndex] > 0.f)
			{
				return Ctx.SourceServant->SkillDamageCoefOverride[Ctx.SkillIndex];
			}
		}
		return Base;
	}

	void ApplyRevealAreaEffect(FHexMatch& M, FMatchEffectContext& Ctx, const FHexEffectDef& Effect)
	{
		FHexMatchPlayer* P = M.GetPlayer(Ctx.OwnerSeat);
		if (!P || P->bEliminated)
		{
			return;
		}
		int32 Count = 0;
		for (const FHexTile& Tile : M.MapData.Tiles)
		{
			if (HexMap::Distance(Ctx.TargetCoord, Tile.Coord) <= Effect.IntA)
			{
				P->RevealedCells.Add(Tile.Coord);
				++Count;
			}
		}
		if (Effect.IntB == 1)
		{
			for (FHexMatchPlayer& Other : M.Players)
			{
				if (Other.bEliminated || Other.Seat == Ctx.OwnerSeat || IsAlliedSeat(M, Ctx.OwnerSeat, Other.Seat))
				{
					continue;
				}
				if (HexMap::Distance(Ctx.TargetCoord, Other.MasterCoord) <= Effect.IntA && !P->KnownMaster[Other.Seat])
				{
					P->KnownMaster[Other.Seat] = 1;
				}
			}
			ShareKnowledge(M);
		}
		M.Log(FString::Printf(TEXT("座位%d 揭示 (%d,%d) 周围 %d 格（共 %d 格）到回合结束"),
			Ctx.OwnerSeat, Ctx.TargetCoord.Q, Ctx.TargetCoord.R, Effect.IntA, Count));
	}

	void ApplyActiveEffects(FHexMatch& M, FMatchEffectContext& Ctx, const TArray<FHexEffectDef>& Effects)
	{
		FHexMatchPlayer* P = M.GetPlayer(Ctx.OwnerSeat);
		if (!P)
		{
			return;
		}
		for (const FHexEffectDef& Effect : Effects)
		{
			switch (Effect.Type)
			{
			case EHexEffectType::MoveSelfToVisibleCell:
				if (Ctx.SourceServant)
				{
					const FHexCoord From = Ctx.SourceServant->Coord;
					Ctx.SourceServant->Coord = Ctx.TargetCoord;
					Ctx.MovedCells += HexMap::Distance(From, Ctx.TargetCoord);
					TriggerOnEnter(M, Ctx.OwnerSeat, Ctx.TargetCoord);
					UpdateDetection(M);
					M.Log(FString::Printf(TEXT("座位%d 从者 %s 技能移动到 (%d,%d)"),
						Ctx.OwnerSeat, *Ctx.SourceServant->DefId.ToString(), Ctx.TargetCoord.Q, Ctx.TargetCoord.R));
				}
				break;
			case EHexEffectType::AddP1MoveThisRound:
				if (Ctx.SourceServant)
				{
					Ctx.SourceServant->P1MoveRemaining += Effect.IntA;
					M.Log(FString::Printf(TEXT("座位%d 从者本回合 P1 移动力 +%d"), Ctx.OwnerSeat, Effect.IntA));
				}
				break;
			case EHexEffectType::RevealArea:
				ApplyRevealAreaEffect(M, Ctx, Effect);
				break;
			case EHexEffectType::MoveMasterToVisibleCell:
				P->MasterCoord = Ctx.TargetCoord;
				P->bMasterMovedThisRound = true;
				TriggerOnEnter(M, Ctx.OwnerSeat, Ctx.TargetCoord);
				UpdateDetection(M);
				M.Log(FString::Printf(TEXT("座位%d 御主技能移动到 (%d,%d)"), Ctx.OwnerSeat, Ctx.TargetCoord.Q, Ctx.TargetCoord.R));
				break;
			case EHexEffectType::DamageSingle:
				if (Ctx.TargetUids.Num() == 1 && Ctx.SourceATK > 0.f)
				{
					const float Coef = SkillDamageCoefficient(Ctx, Effect.ValueA, false);
					const float Raw = AdjustSkillDamageForTarget(M, Ctx, Ctx.TargetUids[0], Ctx.SourceATK * Coef);
					DamageEntityForEffect(M, Ctx, Ctx.TargetUids[0], Raw);
				}
				break;
			case EHexEffectType::DamageSingleHealMaster:
				if (Ctx.TargetUids.Num() == 1)
				{
					const float Raw = AdjustSkillDamageForTarget(M, Ctx, Ctx.TargetUids[0], Effect.ValueA);
					const float Actual = DamageEntityForEffect(M, Ctx, Ctx.TargetUids[0], Raw);
					if (Actual > 0.f)
					{
						P->MasterHP = FMath::Min(P->MasterMaxHP, P->MasterHP + Actual);
						M.Log(FString::Printf(TEXT("座位%d 御主吸取 %d 点生命"), Ctx.OwnerSeat, FMath::RoundToInt(Actual)));
					}
				}
				break;
			case EHexEffectType::DamagePrimaryPlusSplash:
			{
				if (Ctx.TargetUids.Num() != 1 || Ctx.SourceATK <= 0.f)
				{
					break;
				}
				FEffectTargetRef Primary;
				if (!ResolveEffectTarget(M, Ctx.TargetUids[0], Primary))
				{
					break;
				}
				const int32 SplashCount = FMath::Max(0, Effect.IntB
					+ (Ctx.SourceServant && Ctx.SkillIndex >= 0 && Ctx.SkillIndex <= 2
						? Ctx.SourceServant->SkillSplashCountAdd[Ctx.SkillIndex] : 0));
				TArray<FEffectTargetRef> Splashes;
				CollectEnemyTargetsForEffect(M, Ctx.OwnerSeat, Primary.Coord, 1, false, false, Splashes);
				SortEffectTargets(Splashes, Primary.Coord, true);
				Splashes.RemoveAll([&](const FEffectTargetRef& T) { return T.Uid == Ctx.TargetUids[0]; });
				if (Splashes.Num() > SplashCount)
				{
					Splashes.SetNum(SplashCount);
				}

				const float PrimaryRaw = AdjustSkillDamageForTarget(M, Ctx, Ctx.TargetUids[0],
					Ctx.SourceATK * SkillDamageCoefficient(Ctx, Effect.ValueA, false));
				const float SplashCoef = SkillDamageCoefficient(Ctx, Effect.ValueB, true);
				auto ApplySplashes = [&]()
				{
					for (const FEffectTargetRef& Splash : Splashes)
					{
						const float Raw = AdjustSkillDamageForTarget(M, Ctx, Splash.Uid, Ctx.SourceATK * SplashCoef);
						DamageEntityForEffect(M, Ctx, Splash.Uid, Raw);
					}
				};
				if (Primary.Kind == EHexMatchEntityKind::Master)
				{
					// 御主最后结算：先把副目标（非御主优先）打掉，避免御主出局清空其单位后副目标消失。
					ApplySplashes();
					DamageEntityForEffect(M, Ctx, Ctx.TargetUids[0], PrimaryRaw);
				}
				else
				{
					DamageEntityForEffect(M, Ctx, Ctx.TargetUids[0], PrimaryRaw);
					ApplySplashes();
				}
				break;
			}
			case EHexEffectType::DamageMultipleAtk:
			{
				const float Coef = SkillDamageCoefficient(Ctx, Effect.ValueA, false);
				for (int32 Uid : Ctx.TargetUids)
				{
					if (Ctx.SourceATK <= 0.f)
					{
						break;
					}
					const float Raw = AdjustSkillDamageForTarget(M, Ctx, Uid, Ctx.SourceATK * Coef);
					DamageEntityForEffect(M, Ctx, Uid, Raw);
					if (Effect.ValueB > 0.f)
					{
						FEffectTargetRef After;
						if (ResolveEffectTarget(M, Uid, After) && After.Kind != EHexMatchEntityKind::Master && !After.bSpirit)
						{
							if (After.Kind == EHexMatchEntityKind::Regular)
							{
								if (FHexMatchUnit* U = FindEffectRegularUnit(M, Uid))
								{
									U->P3AttackMultiplier = FMath::Max(0.f, U->P3AttackMultiplier * (1.f - Effect.ValueB));
								}
							}
							else if (After.Kind == EHexMatchEntityKind::Servant)
							{
								if (FHexMatchServant* SV = FindEffectOwnedServant(M, Uid))
								{
									SV->P3AttackMultiplier = FMath::Max(0.f, SV->P3AttackMultiplier * (1.f - Effect.ValueB));
								}
							}
						}
					}
				}
				break;
			}
			case EHexEffectType::DamageMultipleFlat:
				for (int32 Uid : Ctx.TargetUids)
				{
					const float Raw = AdjustSkillDamageForTarget(M, Ctx, Uid, Effect.ValueA);
					DamageEntityForEffect(M, Ctx, Uid, Raw);
				}
				break;
			case EHexEffectType::GrantShieldAllOwnUnits:
				P->MasterShield += Effect.IntA;
				if (P->bHasServant && !P->Servant.State.bInSpiritForm)
				{
					P->Servant.Shield += Effect.IntA;
				}
				for (FHexMatchUnit& U : P->Units)
				{
					if (U.bDeployed && U.HP > 0.f)
					{
						U.Shield += Effect.IntA;
					}
				}
				M.Log(FString::Printf(TEXT("座位%d 所有存活单位获得 %d 护盾（到回合结束）"), Ctx.OwnerSeat, Effect.IntA));
				break;
			case EHexEffectType::KillSpiritServant:
				for (int32 Uid : Ctx.TargetUids)
				{
					for (FHexMatchPlayer& TargetPlayer : M.Players)
					{
						if (!TargetPlayer.bHasServant || TargetPlayer.Servant.Uid != Uid || !TargetPlayer.Servant.State.bInSpiritForm)
						{
							continue;
						}
						TargetPlayer.Servant.State.bPermanentlyDead = true;
						TargetPlayer.Servant.State.bInSpiritForm = false;
						TargetPlayer.Servant.State.HP = 0.f;
						TargetPlayer.bHasServant = false;
						M.Log(FString::Printf(TEXT("座位%d 永久击杀座位%d 的灵体从者 %s（+2经验）"),
							Ctx.OwnerSeat, TargetPlayer.Seat, *TargetPlayer.Servant.DefId.ToString()));
						GainExp(M, Ctx.OwnerSeat, 2);
						break;
					}
				}
				break;
			case EHexEffectType::SetServantLoyalty:
				if (Ctx.SourceServant)
				{
					Ctx.SourceServant->State.Loyalty = static_cast<float>(FMath::Clamp(Effect.IntA, 0, 100));
				}
				break;
			case EHexEffectType::AddStat:
				ApplyStatEffect(M, Ctx, Effect);
				break;
			case EHexEffectType::ModifySkill:
				if (Ctx.SourceServant)
				{
					ApplyModifySkillEffect(*Ctx.SourceServant, Effect);
				}
				break;
			case EHexEffectType::GrantMasterAuraDamageReduction:
				if (Ctx.SourceServant)
				{
					Ctx.SourceServant->MasterAuraRange = Effect.IntA;
					Ctx.SourceServant->MasterAuraReduction = Effect.ValueA;
				}
				break;
			case EHexEffectType::GainMagic:
				P->Mana += Effect.IntA;
				break;
			case EHexEffectType::GainExp:
				GainExp(M, Ctx.OwnerSeat, Effect.IntA);
				break;
			case EHexEffectType::GainCharm:
				AddCharm(*P, Effect.IntA);
				break;
			default:
				break;
			}
		}
	}
}

bool FHexMatch::UseServantSkill(int32 Seat, int32 SkillIndex, int32 TargetUid, FHexCoord TargetCoord)
{
	TArray<int32> TargetUids;
	if (TargetUid != INDEX_NONE)
	{
		TargetUids.Add(TargetUid);
	}
	return UseServantSkillMulti(Seat, SkillIndex, TargetUids, TargetCoord);
}

bool FHexMatch::UseServantSkillMulti(int32 Seat, int32 SkillIndex, const TArray<int32>& TargetUidsIn, FHexCoord TargetCoord)
{
	if (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2)
	{
		Log(FString::Printf(TEXT("UseServantSkill 被拒绝：当前 %s"), HexMatchPhaseName(Phase)));
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("UseServantSkill"));
	if (!P || !P->bHasServant || P->Servant.State.bInSpiritForm || P->Servant.State.bPermanentlyDead)
	{
		Log(TEXT("UseServantSkill 被拒绝：没有可用的实体从者"));
		return false;
	}
	const FHexServantDef* Def = FindServantDef(P->Servant.DefId);
	if (!Def || !Def->Skills.IsValidIndex(SkillIndex) || SkillIndex < 0 || SkillIndex > 2)
	{
		Log(TEXT("UseServantSkill 被拒绝：技能索引无效"));
		return false;
	}
	const FHexSkillDef& Skill = Def->Skills[SkillIndex];
	const EHexPhase NeededPhase = Skill.Phase;
	const bool bPhaseOk = (NeededPhase == EHexPhase::P1 && Phase == EHexMatchPhase::P1)
		|| (NeededPhase == EHexPhase::P2 && Phase == EHexMatchPhase::P2);
	if (Skill.bPassive || !bPhaseOk)
	{
		Log(FString::Printf(TEXT("UseServantSkill 被拒绝：技能%s 阶段不匹配/为被动"), *Skill.Id.ToString()));
		return false;
	}
	if (P->Servant.SkillCooldown[SkillIndex] > 0)
	{
		Log(TEXT("UseServantSkill 被拒绝：技能冷却中"));
		return false;
	}

	const bool bMoveSkill = SkillHasEffect(Skill, EHexEffectType::MoveSelfToVisibleCell)
		|| SkillHasEffect(Skill, EHexEffectType::AddP1MoveThisRound);
	if (bMoveSkill && P->Servant.bNewThisRound)
	{
		Log(FString::Printf(TEXT("UseServantSkill 被拒绝：%s 本回合新召唤，不能使用移动类技能"), *Skill.Name));
		return false;
	}

	const FHexCoord Origin = P->Servant.Coord;
	const int32 BaseRange = Skill.RangeCells + P->Servant.SkillRangeAdd[SkillIndex];
	const int32 MaxTargets = MaxTargetsFromEffects(Skill.Effects);
	const bool bAllowSpirit = SkillHasEffect(Skill, EHexEffectType::KillSpiritServant);

	TArray<int32> TargetUids;
	FHexCoord PlanCoord = TargetCoord;
	FString Reason;
	if (!BuildActiveTargetPlan(*this, Seat, Origin, BaseRange, Skill.Target, MaxTargets, Skill.bRequiresVision,
		bAllowSpirit, TargetCoord, TargetUidsIn, TargetUids, PlanCoord, Reason))
	{
		Log(FString::Printf(TEXT("UseServantSkill 被拒绝：技能%s %s"), *Skill.Name, *Reason));
		return false;
	}
	if (!ValidateActiveEffectsUse(*this, Seat, &P->Servant, Skill.Effects, TargetUids, PlanCoord, Reason))
	{
		Log(FString::Printf(TEXT("UseServantSkill 被拒绝：技能%s %s"), *Skill.Name, *Reason));
		return false;
	}

	P->Servant.SkillCooldown[SkillIndex] = GetEffectiveSkillCooldown(*P, P->Servant, Skill, SkillIndex);

	FMatchEffectContext Ctx;
	Ctx.OwnerSeat = Seat;
	Ctx.SourceServant = &P->Servant;
	Ctx.SourceServantUid = P->Servant.Uid;
	Ctx.SourceATK = P->Servant.ATK;
	Ctx.Skill = &Skill;
	Ctx.SkillIndex = SkillIndex;
	Ctx.bP2Skill = Phase == EHexMatchPhase::P2;
	Ctx.bAllowSpiritTarget = bAllowSpirit;
	Ctx.TargetUids = TargetUids;
	Ctx.TargetCoord = PlanCoord;
	ApplyActiveEffects(*this, Ctx, Skill.Effects);

	const bool bP2 = Phase == EHexMatchPhase::P2;
	if (bP2 && Skill.bTriggersPassiveExposure)
	{
		for (FHexMatchPlayer& Observer : Players)
		{
			if (Observer.bEliminated || Observer.Seat == Seat)
			{
				continue;
			}
			if (ComputeVision(Observer.Seat).Contains(P->MasterCoord))
			{
				Observer.KnownMaster[Seat] = 1;
			}
		}
		ShareKnowledge(*this);
	}

	if (P->bHasServant && !P->Servant.bQuestCompleted)
	{
		AddQuestProgress(*this, Seat, EHexQuestTracker::SkillsUsed, 1.f);
		if (bP2)
		{
			AddQuestProgress(*this, Seat, EHexQuestTracker::S2Damage, Ctx.ActualDamage);
			AddQuestProgress(*this, Seat, EHexQuestTracker::S2Hits, static_cast<float>(Ctx.Hits));
			if (Ctx.Hits >= 2)
			{
				AddQuestProgress(*this, Seat, EHexQuestTracker::S2MultiHitCasts, 1.f);
			}
		}
		AddQuestProgress(*this, Seat, EHexQuestTracker::KillsByServant, static_cast<float>(Ctx.Kills));
		AddQuestProgress(*this, Seat, EHexQuestTracker::MovedCells, static_cast<float>(Ctx.MovedCells));
	}

	CheckVictory(*this);
	Log(FString::Printf(TEXT("座位%d 使用从者技能 %s"), Seat, *Skill.Name));
	return true;
}

bool FHexMatch::CastSpell(int32 Seat, int32 BenchIndex, const TArray<int32>& TargetUidsIn, FHexCoord TargetCoord)
{
	if (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2)
	{
		Log(FString::Printf(TEXT("CastSpell 被拒绝：当前 %s"), HexMatchPhaseName(Phase)));
		return false;
	}
	FHexMatchPlayer* P = GetActingPlayer(*this, Seat, TEXT("CastSpell"));
	if (!P)
	{
		return false;
	}
	if (!P->Bench.IsValidIndex(BenchIndex))
	{
		Log(TEXT("CastSpell 被拒绝：备战栏索引无效"));
		return false;
	}
	const FHexMatchBenchItem& BenchItem = P->Bench[BenchIndex];
	if (BenchItem.Kind != EHexMatchBenchKind::Spell)
	{
		Log(TEXT("CastSpell 被拒绝：该备战栏项不是特殊魔法"));
		return false;
	}
	const FHexShopItemDef* Item = FindShopItemDef(BenchItem.Id);
	if (!Item || Item->Category != EHexShopCategory::Spell)
	{
		Log(TEXT("CastSpell 被拒绝：特殊魔法定义不存在"));
		return false;
	}
	const EHexPhase NeedPhase = Phase == EHexMatchPhase::P1 ? EHexPhase::P1 : EHexPhase::P2;
	if (Item->UsePhase != NeedPhase)
	{
		Log(FString::Printf(TEXT("CastSpell 被拒绝：%s 只能在 %s 使用"), *Item->Name,
			Item->UsePhase == EHexPhase::P1 ? TEXT("P1") : TEXT("P2")));
		return false;
	}

	int32 MaxTargets = 1;
	bool bAllowSpirit = false;
	for (const FHexEffectDef& Effect : Item->Effects)
	{
		if (Effect.Type == EHexEffectType::DamageMultipleAtk || Effect.Type == EHexEffectType::DamageMultipleFlat)
		{
			MaxTargets = FMath::Max(MaxTargets, Effect.IntA);
		}
		if (Effect.Type == EHexEffectType::KillSpiritServant)
		{
			bAllowSpirit = true;
		}
	}

	TArray<int32> TargetUids;
	FHexCoord PlanCoord = TargetCoord;
	FString Reason;
	if (!BuildActiveTargetPlan(*this, Seat, P->MasterCoord, Item->RangeCells, Item->Target, MaxTargets,
		Item->bRequiresVision, bAllowSpirit, TargetCoord, TargetUidsIn, TargetUids, PlanCoord, Reason))
	{
		Log(FString::Printf(TEXT("CastSpell 被拒绝：%s %s"), *Item->Name, *Reason));
		return false;
	}
	if (!ValidateActiveEffectsUse(*this, Seat, P->bHasServant ? &P->Servant : nullptr, Item->Effects,
		TargetUids, PlanCoord, Reason))
	{
		Log(FString::Printf(TEXT("CastSpell 被拒绝：%s %s"), *Item->Name, *Reason));
		return false;
	}

	P->Bench.RemoveAt(BenchIndex);

	FMatchEffectContext Ctx;
	Ctx.OwnerSeat = Seat;
	Ctx.SourceServant = nullptr;
	Ctx.SourceATK = 0.f;
	Ctx.bFromSpell = true;
	Ctx.bP2Skill = false;
	Ctx.bAllowSpiritTarget = bAllowSpirit;
	Ctx.TargetUids = TargetUids;
	Ctx.TargetCoord = PlanCoord;
	ApplyActiveEffects(*this, Ctx, Item->Effects);

	CheckVictory(*this);
	Log(FString::Printf(TEXT("座位%d 使用特殊魔法 %s"), Seat, *Item->Name));
	return true;
}

namespace
{
	/**
	 * bot 的目标格：R7 圣杯揭示前只在自己当前区域找未领取的资源/事件并避开可见敌人；
	 * 只有圣杯已揭示后才读公开的 GrailCoord。绝不使用隐藏圣杯坐标或区域内部中心。
	 */
	FHexCoord GetBotGoal(const FHexMatch& M, int32 Seat)
	{
		const FHexMatchPlayer* Self = M.GetPlayer(Seat);
		if (!Self || Self->bEliminated)
		{
			return FHexCoord(0, 0);
		}
		if (M.Rules.bEnableGrail && M.bGrailRevealed && M.MapData.HasGrailTile())
		{
			return M.MapData.GetGrailCoord();
		}
		const FHexRegion* Region = FindRegionAt(M, Self->MasterCoord);
		if (!Region)
		{
			return Self->MasterCoord;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		TArray<FHexCoord> Threats;
		for (const FHexMatchPlayer& Other : M.Players)
		{
			if (Other.Seat == Seat || Other.bEliminated || IsAlliedSeat(M, Seat, Other.Seat))
			{
				continue;
			}
			for (const FHexMatchUnit& U : Other.Units)
			{
				if (U.bDeployed && U.HP > 0.f && Vision.Contains(U.Coord))
				{
					Threats.Add(U.Coord);
				}
			}
			if (Other.bHasServant && !Other.Servant.State.bInSpiritForm && !Other.Servant.State.bPermanentlyDead
				&& Other.Servant.State.HP > 0.f && Vision.Contains(Other.Servant.Coord))
			{
				Threats.Add(Other.Servant.Coord);
			}
			if (PlayerKnowsSeat(*Self, Other.Seat) && Vision.Contains(Other.MasterCoord))
			{
				Threats.Add(Other.MasterCoord);
			}
		}
		auto ThreatDistance = [&Threats](const FHexCoord& Coord)
		{
			int32 Best = 99;
			for (const FHexCoord& Threat : Threats)
			{
				Best = FMath::Min(Best, HexMap::Distance(Coord, Threat));
			}
			return Best;
		};
		auto Consider = [&](const FHexCoord& Coord, bool& bFound, FHexCoord& Best, bool& bBestSafe,
			int32& BestHome, int32& BestThreat, bool bSafe, int32 Home, int32 Threat)
		{
			bool bBetter = !bFound;
			if (bFound)
			{
				if (bSafe != bBestSafe)
				{
					bBetter = bSafe;
				}
				else if (Home != BestHome)
				{
					bBetter = Home < BestHome;
				}
				else if (Threat != BestThreat)
				{
					bBetter = Threat > BestThreat;
				}
				else
				{
					bBetter = Coord.Q < Best.Q || (Coord.Q == Best.Q && Coord.R < Best.R);
				}
			}
			if (bBetter)
			{
				bFound = true;
				Best = Coord;
				bBestSafe = bSafe;
				BestHome = Home;
				BestThreat = Threat;
			}
		};
		// 优先资源（含高级资源），其次事件。两者都只看公开的格子类型与自己的视野。
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			bool bFound = false;
			FHexCoord Best;
			bool bBestSafe = false;
			int32 BestHome = 0;
			int32 BestThreat = -1;
			for (const FHexCoord& Coord : Region->Cells)
			{
				if (!IsValidPlacementCell(M, Coord))
				{
					continue;
				}
				const FHexTile* Tile = FindTile(M, Coord);
				if (!Tile)
				{
					continue;
				}
				const bool bResource = Tile->Kind == EHexTileKind::Resource || Tile->Kind == EHexTileKind::HighResource
					|| (Tile->Kind == EHexTileKind::Event && Tile->EventType == EHexEventType::AdvancedResource);
				const bool bEvent = Tile->Kind == EHexTileKind::Event;
				if ((Pass == 0 && !bResource) || (Pass == 1 && !bEvent))
				{
					continue;
				}
				const int32 Threat = ThreatDistance(Coord);
				const bool bSafe = Threat >= 3;
				const int32 Home = HexMap::Distance(Self->MasterCoord, Coord);
				Consider(Coord, bFound, Best, bBestSafe, BestHome, BestThreat, bSafe, Home, Threat);
			}
			if (bFound)
			{
				return Best;
			}
		}
		// 没有资源/事件时，留在本区一个相对安全的格；御主当前格安全就原地待命，不往中心挤。
		{
			bool bFound = false;
			FHexCoord Best = Self->MasterCoord;
			bool bBestSafe = false;
			int32 BestHome = 0;
			int32 BestThreat = -1;
			for (const FHexCoord& Coord : Region->Cells)
			{
				if (!IsValidPlacementCell(M, Coord))
				{
					continue;
				}
				const int32 Threat = ThreatDistance(Coord);
				const bool bSafe = Threat >= 3;
				const int32 Home = HexMap::Distance(Self->MasterCoord, Coord);
				Consider(Coord, bFound, Best, bBestSafe, BestHome, BestThreat, bSafe, Home, Threat);
			}
			return bFound ? Best : Self->MasterCoord;
		}
	}

	bool FindBotPlacementCell(const FHexMatch& M, int32 Seat, int32 Range, const FHexCoord& Goal, FHexCoord& OutCell)
	{
		const FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated)
		{
			return false;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		bool bFound = false;
		int32 BestDistance = TNumericLimits<int32>::Max();
		for (const FHexTile& Tile : M.MapData.Tiles)
		{
			if (!IsValidPlacementCell(M, Tile.Coord) || !Vision.Contains(Tile.Coord))
			{
				continue;
			}
			if (HexMap::Distance(P->MasterCoord, Tile.Coord) > Range)
			{
				continue;
			}
			if (PlayerHasUnitAt(M, Seat, Tile.Coord, INDEX_NONE))
			{
				continue;
			}
			const int32 Distance = HexMap::Distance(Tile.Coord, Goal);
			if (!bFound || Distance < BestDistance
				|| (Distance == BestDistance && (Tile.Coord.Q < OutCell.Q || (Tile.Coord.Q == OutCell.Q && Tile.Coord.R < OutCell.R))))
			{
				OutCell = Tile.Coord;
				BestDistance = Distance;
				bFound = true;
			}
		}
		return bFound;
	}

	bool FindBotMoveTarget(const FHexMatch& M, int32 Seat, int32 UnitUid, const FHexCoord& Start, int32 Remaining, const FHexCoord& Goal, FHexCoord& OutCell)
	{
		if (Remaining <= 0)
		{
			return false;
		}
		TArray<FHexCoord> Reachable;
		TArray<int32> Depths;
		BfsReachable(M, Start, Remaining, Reachable, Depths);
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		bool bFound = false;
		int32 BestDistance = HexMap::Distance(Start, Goal);
		int32 BestDepth = TNumericLimits<int32>::Max();
		for (int32 i = 0; i < Reachable.Num(); ++i)
		{
			const FHexCoord& Cell = Reachable[i];
			if (!IsValidPlacementCell(M, Cell) || !Vision.Contains(Cell) || PlayerHasUnitAt(M, Seat, Cell, UnitUid))
			{
				continue;
			}
			const int32 Distance = HexMap::Distance(Cell, Goal);
			if (Distance >= BestDistance)
			{
				continue;
			}
			if (Distance < BestDistance || Depths[i] < BestDepth)
			{
				OutCell = Cell;
				BestDistance = Distance;
				BestDepth = Depths[i];
				bFound = true;
			}
		}
		return bFound;
	}

	int32 FindBotBuySlot(const FHexMatch& M, const FHexMatchPlayer& P)
	{
		if (!M.Rules.bEnableShop || P.Bench.Num() >= M.Rules.BenchSize)
		{
			return INDEX_NONE;
		}
		const int32 UnitLimit = M.GetDeployCap(P.Seat) + 1;
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			int32 BestSlot = INDEX_NONE;
			int32 BestPrice = TNumericLimits<int32>::Max();
			for (int32 i = 0; i < P.Shop.Num(); ++i)
			{
				const FHexMatchShopSlot& Slot = P.Shop[i];
				if (Slot.bPurchased || Slot.Price > P.Mana)
				{
					continue;
				}
				if (Pass == 0)
				{
					if (Slot.Category != EHexShopCategory::Unit || P.Units.Num() >= UnitLimit)
					{
						continue;
					}
				}
				else
				{
					if (Slot.Category != EHexShopCategory::Augment && Slot.Category != EHexShopCategory::Armament
						&& Slot.Category != EHexShopCategory::Spell)
					{
						continue;
					}
					if (Slot.Category == EHexShopCategory::Augment && PlayerOwnsAugment(P, Slot.Id))
					{
						continue;
					}
				}
				if (Slot.Price < BestPrice)
				{
					BestPrice = Slot.Price;
					BestSlot = i;
				}
			}
			if (BestSlot != INDEX_NONE)
			{
				return BestSlot;
			}
		}
		return INDEX_NONE;
	}

	int32 FindBotArmamentTarget(const FHexMatch& M, const FHexMatchPlayer& P)
	{
		(void)M;
		for (const FHexMatchUnit& U : P.Units)
		{
			if (U.ArmamentId.IsNone())
			{
				return U.Uid;
			}
		}
		if (P.bHasServant && !P.Servant.State.bInSpiritForm && !P.Servant.State.bPermanentlyDead && P.Servant.ArmamentId.IsNone())
		{
			return P.Servant.Uid;
		}
		return INDEX_NONE;
	}

	int32 FindBotSeizeTarget(const FHexMatch& M, int32 Seat)
	{
		const FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P)
		{
			return INDEX_NONE;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		TMap<int32, float> CharmByPlayer;
		BuildCharmMap(M, CharmByPlayer);
		TArray<FHexAlliance> AllianceArray;
		BuildAllianceArray(M, AllianceArray);
		for (const FHexMatchPlayer& Owner : M.Players)
		{
			if (Owner.Seat == Seat || Owner.bEliminated || IsAlliedSeat(M, Seat, Owner.Seat) || !Owner.bHasServant)
			{
				continue;
			}
			const FHexMatchServant& S = Owner.Servant;
			if (S.State.bInSpiritForm || S.State.bPermanentlyDead || !Vision.Contains(S.Coord))
			{
				continue;
			}
			const FHexSeizureEvaluation Eval = HexServantCore::EvaluateSeizure(
				Seat, Owner.Seat, S.State.Loyalty, S.State.LastMasterCharmAtDeath,
				CharmByPlayer, AllianceArray, FHexSeizureRules());
			if (Eval.bWouldSucceed)
			{
				return S.Uid;
			}
		}
		for (const FHexMatchServant& S : M.UnownedServants)
		{
			if (S.State.bInSpiritForm || S.State.bPermanentlyDead || !Vision.Contains(S.Coord))
			{
				continue;
			}
			const FHexSeizureEvaluation Eval = HexServantCore::EvaluateSeizure(
				Seat, 0, S.State.Loyalty, S.State.LastMasterCharmAtDeath,
				CharmByPlayer, AllianceArray, FHexSeizureRules());
			if (Eval.bWouldSucceed)
			{
				return S.Uid;
			}
		}
		return INDEX_NONE;
	}

	int32 FindBotSpiritHuntTarget(const FHexMatch& M, int32 Seat)
	{
		const FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P)
		{
			return INDEX_NONE;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		for (const FHexMatchPlayer& Owner : M.Players)
		{
			if (Owner.Seat == Seat || Owner.bEliminated || IsAlliedSeat(M, Seat, Owner.Seat) || !Owner.bHasServant)
			{
				continue;
			}
			const FHexMatchServant& S = Owner.Servant;
			if (!S.State.bInSpiritForm || S.State.bPermanentlyDead)
			{
				continue;
			}
			if (Vision.Contains(S.Coord) && OwnUnitCoversSpirit(M, *P, S.Coord))
			{
				return S.Uid;
			}
		}
		return INDEX_NONE;
	}

	bool FindBotCellForEffect(const FHexMatch& M, int32 Seat, const FHexCoord& Origin, int32 RangeCells,
		bool bRequireVision, bool bRequireEmpty, bool bRequireHidden, int32 IgnoreUid, const FHexCoord& Goal, FHexCoord& OutCell)
	{
		const FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated || RangeCells <= 0)
		{
			return false;
		}
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		bool bFound = false;
		int32 BestDistance = HexMap::Distance(Origin, Goal);
		for (const FHexTile& Tile : M.MapData.Tiles)
		{
			if (Tile.Coord == Origin || !IsValidPlacementCell(M, Tile.Coord))
			{
				continue;
			}
			if (bRequireEmpty && PlayerHasUnitAt(M, Seat, Tile.Coord, IgnoreUid))
			{
				continue;
			}
			if (bRequireVision && !Vision.Contains(Tile.Coord))
			{
				continue;
			}
			if (bRequireHidden && Vision.Contains(Tile.Coord))
			{
				continue;
			}
			if (HexMap::Distance(Origin, Tile.Coord) > EffectiveRangeCells(M, Origin, Tile.Coord, RangeCells))
			{
				continue;
			}
			const int32 Distance = HexMap::Distance(Tile.Coord, Goal);
			if (Distance >= BestDistance)
			{
				continue;
			}
			if (!bFound || Distance < BestDistance
				|| (Distance == BestDistance && (Tile.Coord.Q < OutCell.Q || (Tile.Coord.Q == OutCell.Q && Tile.Coord.R < OutCell.R))))
			{
				OutCell = Tile.Coord;
				BestDistance = Distance;
				bFound = true;
			}
		}
		return bFound;
	}

	bool FindBotEnemyTargetForEffect(const FHexMatch& M, int32 Seat, const FHexCoord& Origin, int32 RangeCells,
		bool bAllowSpirit, bool bSpiritOnly, int32& OutUid)
	{
		TArray<FEffectTargetRef> Targets;
		CollectEnemyTargetsForEffect(M, Seat, Origin, RangeCells, bAllowSpirit, true, Targets);
		SortEffectTargets(Targets, Origin, false);
		int32 BestIndex = INDEX_NONE;
		float BestHP = 0.f;
		for (int32 i = 0; i < Targets.Num(); ++i)
		{
			if (bSpiritOnly && !Targets[i].bSpirit)
			{
				continue;
			}
			if (BestIndex == INDEX_NONE || Targets[i].HP < BestHP - 1.e-4f)
			{
				BestIndex = i;
				BestHP = Targets[i].HP;
			}
		}
		if (BestIndex == INDEX_NONE)
		{
			return false;
		}
		OutUid = Targets[BestIndex].Uid;
		return true;
	}

	bool BotTryUseSkill(FHexMatch& M, int32 Seat, int32 SkillIndex, const FHexCoord& Goal)
	{
		FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated || !P->bHasServant || P->Servant.State.bInSpiritForm
			|| P->Servant.State.bPermanentlyDead || SkillIndex < 0 || SkillIndex > 2)
		{
			return false;
		}
		const FHexServantDef* Def = FindServantDef(P->Servant.DefId);
		if (!Def || !Def->Skills.IsValidIndex(SkillIndex))
		{
			return false;
		}
		const FHexSkillDef& Skill = Def->Skills[SkillIndex];
		if (Skill.bPassive || P->Servant.SkillCooldown[SkillIndex] > 0)
		{
			return false;
		}
		const EHexPhase Current = M.Phase == EHexMatchPhase::P1 ? EHexPhase::P1 : EHexPhase::P2;
		if (Skill.Phase != Current)
		{
			return false;
		}
		const bool bMoveSelf = SkillHasEffect(Skill, EHexEffectType::MoveSelfToVisibleCell);
		const bool bMoveMaster = SkillHasEffect(Skill, EHexEffectType::MoveMasterToVisibleCell);
		const bool bReveal = SkillHasEffect(Skill, EHexEffectType::RevealArea);
		if ((bMoveSelf || SkillHasEffect(Skill, EHexEffectType::AddP1MoveThisRound)) && P->Servant.bNewThisRound)
		{
			return false;
		}

		const int32 BaseRange = Skill.RangeCells + P->Servant.SkillRangeAdd[SkillIndex];
		const int32 MaxTargets = MaxTargetsFromEffects(Skill.Effects);
		const bool bAllowSpirit = SkillHasEffect(Skill, EHexEffectType::KillSpiritServant);
		TArray<int32> TargetUids;
		FHexCoord PlanCoord(0, 0);
		FHexCoord Origin = P->Servant.Coord;
		int32 CellRange = BaseRange;
		if (Skill.Target == EHexSkillTarget::Cell)
		{
			for (const FHexEffectDef& Effect : Skill.Effects)
			{
				if (Effect.Type == EHexEffectType::MoveSelfToVisibleCell || Effect.Type == EHexEffectType::MoveMasterToVisibleCell)
				{
					CellRange = FMath::Max(1, FMath::Min(CellRange, Effect.IntA));
				}
			}
			if (bMoveMaster)
			{
				Origin = P->MasterCoord;
			}
			const bool bRequireVision = Skill.bRequiresVision || bMoveSelf || bMoveMaster;
			const bool bRequireEmpty = bMoveSelf || bMoveMaster;
			if (!FindBotCellForEffect(M, Seat, Origin, CellRange, bRequireVision, bRequireEmpty, bReveal,
				bMoveMaster ? P->MasterUid : P->Servant.Uid, Goal, PlanCoord))
			{
				return false;
			}
		}
		else if (Skill.Target == EHexSkillTarget::EnemyUnit)
		{
			int32 TargetUid = INDEX_NONE;
			if (!FindBotEnemyTargetForEffect(M, Seat, Origin, BaseRange, bAllowSpirit, false, TargetUid))
			{
				return false;
			}
			TargetUids.Add(TargetUid);
		}
		// EnemyUnits 走引擎自动选择；Self 不需要目标。

		TArray<int32> PlanUids;
		FHexCoord PlanCoordOut = PlanCoord;
		FString Reason;
		if (!BuildActiveTargetPlan(M, Seat, Origin, BaseRange, Skill.Target, MaxTargets, Skill.bRequiresVision,
			bAllowSpirit, PlanCoord, TargetUids, PlanUids, PlanCoordOut, Reason))
		{
			return false;
		}
		if (!ValidateActiveEffectsUse(M, Seat, &P->Servant, Skill.Effects, PlanUids, PlanCoordOut, Reason))
		{
			return false;
		}
		return M.UseServantSkillMulti(Seat, SkillIndex, PlanUids, PlanCoordOut);
	}

	bool BotTryCastSpell(FHexMatch& M, int32 Seat, const FHexCoord& Goal)
	{
		FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated)
		{
			return false;
		}
		const EHexPhase Current = M.Phase == EHexMatchPhase::P1 ? EHexPhase::P1 : EHexPhase::P2;
		for (int32 BenchIndex = 0; BenchIndex < P->Bench.Num(); ++BenchIndex)
		{
			const FHexMatchBenchItem& BenchItem = P->Bench[BenchIndex];
			if (BenchItem.Kind != EHexMatchBenchKind::Spell)
			{
				continue;
			}
			const FHexShopItemDef* Item = FindShopItemDef(BenchItem.Id);
			if (!Item || Item->Category != EHexShopCategory::Spell || Item->UsePhase != Current)
			{
				continue;
			}
			bool bMoveMaster = false;
			bool bReveal = false;
			bool bAllowSpirit = false;
			bool bSpiritOnly = false;
			int32 MaxTargets = 1;
			for (const FHexEffectDef& Effect : Item->Effects)
			{
				bMoveMaster = bMoveMaster || Effect.Type == EHexEffectType::MoveMasterToVisibleCell;
				bReveal = bReveal || Effect.Type == EHexEffectType::RevealArea;
				if (Effect.Type == EHexEffectType::KillSpiritServant)
				{
					bAllowSpirit = true;
					bSpiritOnly = true;
				}
				if (Effect.Type == EHexEffectType::DamageMultipleAtk || Effect.Type == EHexEffectType::DamageMultipleFlat)
				{
					MaxTargets = FMath::Max(MaxTargets, Effect.IntA);
				}
			}
			TArray<int32> TargetUids;
			FHexCoord PlanCoord(0, 0);
			FHexCoord Origin = P->MasterCoord;
			if (Item->Target == EHexSkillTarget::Cell)
			{
				const bool bRequireEmpty = bMoveMaster;
				if (!FindBotCellForEffect(M, Seat, Origin, Item->RangeCells,
					Item->bRequiresVision || bMoveMaster, bRequireEmpty, bReveal && !bMoveMaster,
					P->MasterUid, Goal, PlanCoord))
				{
					continue;
				}
			}
			else if (Item->Target == EHexSkillTarget::EnemyUnit)
			{
				int32 TargetUid = INDEX_NONE;
				if (!FindBotEnemyTargetForEffect(M, Seat, Origin, Item->RangeCells, bAllowSpirit, bSpiritOnly, TargetUid))
				{
					continue;
				}
				TargetUids.Add(TargetUid);
			}

			TArray<int32> PlanUids;
			FHexCoord PlanCoordOut = PlanCoord;
			FString Reason;
			if (!BuildActiveTargetPlan(M, Seat, Origin, Item->RangeCells, Item->Target, MaxTargets,
				Item->bRequiresVision, bAllowSpirit, PlanCoord, TargetUids, PlanUids, PlanCoordOut, Reason))
			{
				continue;
			}
			if (!ValidateActiveEffectsUse(M, Seat, P->bHasServant ? &P->Servant : nullptr, Item->Effects,
				PlanUids, PlanCoordOut, Reason))
			{
				continue;
			}
			if (M.CastSpell(Seat, BenchIndex, PlanUids, PlanCoordOut))
			{
				return true;
			}
		}
		return false;
	}

	bool BotPlayerHasVisibleUnit(const FHexMatchPlayer& Viewer, const FHexMatchPlayer& Target,
		const TSet<FHexCoord>& Vision)
	{
		for (const FHexMatchUnit& U : Target.Units)
		{
			if (U.bDeployed && U.HP > 0.f && Vision.Contains(U.Coord))
			{
				return true;
			}
		}
		if (Target.bHasServant && !Target.Servant.State.bInSpiritForm && !Target.Servant.State.bPermanentlyDead
			&& Target.Servant.State.HP > 0.f && Vision.Contains(Target.Servant.Coord))
		{
			return true;
		}
		return PlayerKnowsSeat(Viewer, Target.Seat) && Vision.Contains(Target.MasterCoord);
	}

	bool BotTrySetPriority(FHexMatch& M, int32 Seat)
	{
		FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated || P->bPrioritySetThisRound)
		{
			return false;
		}
		int32 BestPreferredSeat = INDEX_NONE;
		int32 BestCharm = -1;
		bool bEnemyServant = false;
		bool bEnemyRegular = false;
		bool bAnyEnemy = false;
		const TSet<FHexCoord> Vision = M.ComputeVision(Seat);
		for (const FHexMatchPlayer& Enemy : M.Players)
		{
			if (Enemy.Seat == Seat || Enemy.bEliminated || IsAlliedSeat(M, Seat, Enemy.Seat))
			{
				continue;
			}
			bAnyEnemy = true;
			const bool bVisibleServant = Enemy.bHasServant && !Enemy.Servant.State.bInSpiritForm
				&& !Enemy.Servant.State.bPermanentlyDead && Enemy.Servant.State.HP > 0.f
				&& Vision.Contains(Enemy.Servant.Coord);
			bool bVisibleRegular = false;
			for (const FHexMatchUnit& U : Enemy.Units)
			{
				if (U.bDeployed && U.HP > 0.f && Vision.Contains(U.Coord))
				{
					bVisibleRegular = true;
					break;
				}
			}
			if (bVisibleServant)
			{
				bEnemyServant = true;
			}
			if (bVisibleRegular)
			{
				bEnemyRegular = true;
			}
			// R1–R2 不设 PreferredEnemy；且只对当前确实有可见单位（不是只知道暗棋坐标）的玩家设置。
			if (M.Round >= 3 && PlayerKnowsSeat(*P, Enemy.Seat)
				&& BotPlayerHasVisibleUnit(*P, Enemy, Vision))
			{
				if (BestPreferredSeat == INDEX_NONE || Enemy.Charm > BestCharm)
				{
					BestPreferredSeat = Enemy.Seat;
					BestCharm = Enemy.Charm;
				}
			}
		}
		if (!bAnyEnemy)
		{
			return false;
		}
		if (BestPreferredSeat != INDEX_NONE && M.SetPreferredEnemy(Seat, BestPreferredSeat))
		{
			return true;
		}
		const EHexMatchAttackPriority Priority = bEnemyServant ? EHexMatchAttackPriority::ServantFirst
			: (bEnemyRegular ? EHexMatchAttackPriority::RegularFirst : EHexMatchAttackPriority::Nearest);
		return M.SetAttackPriority(Seat, Priority);
	}

	bool BotTryCommandForce(FHexMatch& M, int32 Seat)
	{
		FHexMatchPlayer* P = M.GetPlayer(Seat);
		if (!P || P->bEliminated || !M.Rules.bEnableCommandSpell || !P->bHasServant
			|| P->Servant.State.bInSpiritForm || P->Servant.State.bPermanentlyDead
			|| P->Servant.bForcedThisRound || P->CommandSpells <= 1)
		{
			return false;
		}
		int32 TargetUid = INDEX_NONE;
		FindBotEnemyTargetForEffect(M, Seat, P->MasterCoord, 999, false, false, TargetUid);
		return M.CommandSpellForce(Seat, TargetUid);
	}
}

bool FHexMatch::BotTakeAction(int32 Seat)
{
	if (bPaused)
	{
		return false;
	}
	if (Phase != EHexMatchPhase::P1 && Phase != EHexMatchPhase::P2)
	{
		return false;
	}
	FHexMatchPlayer* P = GetPlayer(Seat);
	if (!P || !P->bBot || P->bEliminated)
	{
		return false;
	}

	if (P->bHasPendingEvent)
	{
		int32 Option = 0;
		if (const FHexEventDef* Event = HexContent::FindEvent(P->PendingEvent.EventId))
		{
			Option = FMath::Max(0, FindDefaultEventOption(*Event));
		}
		ResolvePendingEventInternal(*this, Seat, Option, true);
		return true;
	}

	const FHexCoord Goal = GetBotGoal(*this, Seat);

	if (Phase == EHexMatchPhase::P1)
	{
		if (Rules.bEnableCommandSpell && P->CommandSpells > 0 && P->bHasServant && P->Servant.State.bInSpiritForm)
		{
			if (CommandSpellRestore(Seat))
			{
				return true;
			}
		}

		if (Rules.bEnableServants && !P->bHasServant && !P->bSummonUsed && P->bHasRelic && P->Mana >= Rules.SummonCostMagic)
		{
			FName Want = P->FixedServantId;
			if (Want.IsNone())
			{
				const TArray<FHexServantDef>& Servants = HexContent::GetAllServants();
				if (Servants.Num() > 0)
				{
					Want = Servants[(Seat - 1) % Servants.Num()].Id;
				}
			}
			if (!Want.IsNone() && FindServantDef(Want))
			{
				FHexCoord Cell;
				// 确定性轮换三个专属任务，避免全 bot 自动局永远只测 QuestIndex=0。
				// 用 2*Seed 的相位，避免与 servant-rotate 的 (SeatIdx+i)%3 从者轮换共线（否则同一从者永远拿同一个任务）。
				int32 QuestIndex = (Seat - 1 + 2 * Seed) % 3;
				if (QuestIndex < 0)
				{
					QuestIndex += 3;
				}
				if (FindBotPlacementCell(*this, Seat, Rules.SummonRange, Goal, Cell)
					&& SummonServant(Seat, Want, Cell, QuestIndex))
				{
					return true;
				}
			}
		}

		const int32 BuySlot = FindBotBuySlot(*this, *P);
		if (BuySlot != INDEX_NONE && BuyOffer(Seat, BuySlot))
		{
			return true;
		}

		for (int32 i = 0; i < P->Bench.Num(); ++i)
		{
			if (P->Bench[i].Kind == EHexMatchBenchKind::Augment && !P->Augments.Contains(P->Bench[i].Id))
			{
				if (UseAugment(Seat, i))
				{
					return true;
				}
			}
		}

		for (int32 i = 0; i < P->Bench.Num(); ++i)
		{
			if (P->Bench[i].Kind == EHexMatchBenchKind::Armament)
			{
				const int32 TargetUid = FindBotArmamentTarget(*this, *P);
				if (TargetUid != INDEX_NONE && EquipArmament(Seat, i, TargetUid))
				{
					return true;
				}
			}
		}

		int32 Deployed = 0;
		for (const FHexMatchUnit& U : P->Units)
		{
			if (U.bDeployed)
			{
				++Deployed;
			}
		}
		if (Deployed < GetDeployCap(Seat))
		{
			int32 Range = Rules.DeployRange;
			if (HasAugment(*P, AugHexCorridor))
			{
				Range += 1;
			}
			for (const FHexMatchBenchItem& Item : P->Bench)
			{
				if (Item.Kind != EHexMatchBenchKind::Unit)
				{
					continue;
				}
				FHexCoord Cell;
				if (FindBotPlacementCell(*this, Seat, Range, Goal, Cell) && DeployUnit(Seat, Item.Uid, Cell))
				{
					return true;
				}
			}
		}

		// 从者 P1 主动技能 / P1 特殊魔法（Saber 疾风步、Lancer 疾驰、Caster 星图、照明弹、缩地成寸）。
		if (P->bHasServant && !P->Servant.State.bInSpiritForm && !P->Servant.State.bPermanentlyDead)
		{
			for (int32 SkillIndex = 0; SkillIndex <= 2; ++SkillIndex)
			{
				if (BotTryUseSkill(*this, Seat, SkillIndex, Goal))
				{
					return true;
				}
			}
		}
		if (BotTryCastSpell(*this, Seat, Goal))
		{
			return true;
		}

		for (const FHexMatchUnit& U : P->Units)
		{
			if (U.bDeployed && U.P1MoveRemaining > 0)
			{
				FHexCoord Cell;
				if (FindBotMoveTarget(*this, Seat, U.Uid, U.Coord, U.P1MoveRemaining, Goal, Cell)
					&& SetMoveIntent(Seat, U.Uid, Cell))
				{
					return true;
				}
			}
		}
		if (P->bHasServant && !P->Servant.State.bInSpiritForm && !P->Servant.State.bPermanentlyDead && P->Servant.P1MoveRemaining > 0)
		{
			FHexCoord Cell;
			if (FindBotMoveTarget(*this, Seat, P->Servant.Uid, P->Servant.Coord, P->Servant.P1MoveRemaining, Goal, Cell)
				&& SetMoveIntent(Seat, P->Servant.Uid, Cell))
			{
				return true;
			}
		}
		if (P->MasterMoveRemaining > 0)
		{
			FHexCoord Cell;
			if (FindBotMoveTarget(*this, Seat, P->MasterUid, P->MasterCoord, P->MasterMoveRemaining, Goal, Cell)
				&& SetMoveIntent(Seat, P->MasterUid, Cell))
			{
				return true;
			}
		}
		return false;
	}

	if (Phase == EHexMatchPhase::P2)
	{
		const int32 SpellCost = Rules.bEnableCommandSpell ? FMath::Max(0, Rules.SeizureCostCommandSpells) : 0;
		const bool bNeedsExpose = Rules.bEnableSeizure && Rules.bEnableMasterReveal
			&& Rules.bRequireActiveRevealForSeizure && !P->bActivelyExposed;
		if (bNeedsExpose && !P->bActiveExposeUsed && !P->bSeizeUsedThisRound
			&& FindBotSeizeTarget(*this, Seat) != INDEX_NONE
			&& P->Mana >= FMath::Max(0, Rules.ActiveExposeCostMagic) + FMath::Max(0, Rules.SeizureCostMagic)
			&& P->CommandSpells >= SpellCost)
		{
			if (ActiveExposeMaster(Seat))
			{
				return true;
			}
		}

		if (Rules.bEnableSeizure && !P->bSeizeUsedThisRound
			&& (!bNeedsExpose || P->bActivelyExposed)
			&& P->Mana >= FMath::Max(0, Rules.SeizureCostMagic) && P->CommandSpells >= SpellCost)
		{
			const int32 Target = FindBotSeizeTarget(*this, Seat);
			if (Target != INDEX_NONE && SeizeServant(Seat, Target))
			{
				return true;
			}
		}

		if (Rules.bEnableSpiritHunt && Rules.bEnableSpiritForm && !P->bSpiritHuntUsedThisRound
			&& P->Mana >= FMath::Max(0, Rules.SpiritHuntCostMagic))
		{
			const int32 Target = FindBotSpiritHuntTarget(*this, Seat);
			if (Target != INDEX_NONE && HuntSpiritServant(Seat, Target))
			{
				return true;
			}
		}
		if (BotTrySetPriority(*this, Seat))
		{
			return true;
		}
		if (BotTryCommandForce(*this, Seat))
		{
			return true;
		}
		if (P->bHasServant && !P->Servant.State.bInSpiritForm && !P->Servant.State.bPermanentlyDead)
		{
			for (int32 SkillIndex = 0; SkillIndex <= 2; ++SkillIndex)
			{
				if (BotTryUseSkill(*this, Seat, SkillIndex, Goal))
				{
					return true;
				}
			}
		}
		if (BotTryCastSpell(*this, Seat, Goal))
		{
			return true;
		}
		return false;
	}
	return false;
}

bool FHexMatch::AutoPlayStep(float DeltaSeconds)
{
	if (bPaused)
	{
		return false;
	}
	if (Phase == EHexMatchPhase::GameOver)
	{
		return false;
	}
	if (Phase == EHexMatchPhase::Lobby)
	{
		return BeginRound(1);
	}
	if (Phase == EHexMatchPhase::Resolution)
	{
		return AdvancePhase();
	}
	if (Phase == EHexMatchPhase::P1 || Phase == EHexMatchPhase::P2)
	{
		const EHexMatchPhase ActingPhase = Phase;
		for (int32 i = 0; i < Players.Num(); ++i)
		{
			if (!Players[i].bBot || Players[i].bEliminated)
			{
				continue;
			}
			const int32 Seat = Players[i].Seat;
			for (int32 Step = 0; Step < 128 && Phase == ActingPhase; ++Step)
			{
				if (!BotTakeAction(Seat))
				{
					break;
				}
			}
		}
		if (Phase == EHexMatchPhase::GameOver)
		{
			return true;
		}
		for (FHexMatchPlayer& P : Players)
		{
			if (P.bBot && !P.bEliminated)
			{
				P.bReady = true;
			}
		}
		Tick(DeltaSeconds);
		return true;
	}
	Tick(DeltaSeconds);
	return true;
}
