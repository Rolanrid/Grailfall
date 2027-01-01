#include "HexMapGen.h"

#include "Math/RandomStream.h"

// ============================================================================
// HexBrawl 地图生成 v0.2（对齐 规则细则 v0.1 + 内容表 v0.1）
//
// 生成顺序：
//   1. 区域：按固定格数从圣杯区核心（原点）向外长 8 个连通区域（不先造外形再切）；
//      再用「把洞并入相邻区、从该区外侧边界剪掉同样多格」消除地图内部的空洞。
//   2. 高度：按内容表 §7 每区 h0/h1/h2 精确计数。
//   3. 出生候选（每非圣杯区 1 个 h0 格）、圣杯格（圣杯区内 h1 普通格）。
//   4. 精英怪候选格预选（仅空投与精英开关开启时；这些格之后不再被转化/毁灭）。
//   5. 初始资源/事件：按内容表 §7 每区精确数（排除出生格、圣杯格、预留精英格）。
//   6. 毁灭计划：内容表 §9 回合表 + 每区 40% 上限 + 连通性不变量。
//   7. 空投计划：内容表 §8 回合表、格型转化、精英候选、R13 靠近转化的静态预留。
//
// 固定表可直接对照 Doc/地图设计.md；若规则/内容表变更，需要同步这里。
// ============================================================================

namespace
{
	constexpr int32 GrailRegionId = 7;
	constexpr int32 AirdropSpecCount = 15;
	constexpr int32 DestructionSpecCount = 21;

	/** 区域固定表（内容表 §7）。高度百分比 h0/h1/h2。 */
	struct FRegionSpec
	{
		EHexRegionType Type;
		int32 Cells;
		int32 HeightP0;
		int32 HeightP1;
		int32 HeightP2;
		int32 InitialResources;
		int32 InitialEvents;
	};

	const FRegionSpec GRegionSpecs[8] = {
		{ EHexRegionType::City, 160, 60, 30, 10, 8, 6 },
		{ EHexRegionType::Shopping, 140, 80, 20, 0, 8, 6 },
		{ EHexRegionType::Campus, 140, 80, 20, 0, 8, 6 },
		{ EHexRegionType::Park, 130, 50, 40, 10, 8, 6 },
		{ EHexRegionType::Harbor, 130, 90, 10, 0, 12, 6 },
		{ EHexRegionType::OldTown, 140, 70, 25, 5, 8, 9 },
		{ EHexRegionType::Metro, 130, 100, 0, 0, 8, 6 },
		{ EHexRegionType::Grail, 30, 0, 100, 0, 4, 2 },
	};

	/** 空投表（内容表 §8.1）。 */
	struct FAirdropSpec
	{
		int32 Round;
		int32 EliteNormal;
		int32 EliteStrong;
		int32 NewNormalResource;
		int32 NewHighResource;
		int32 NewEvent;
	};

	const FAirdropSpec GAirdropSpecs[AirdropSpecCount] = {
		{ 2, 0, 0, 6, 0, 2 },
		{ 3, 1, 0, 0, 0, 1 },
		{ 5, 0, 0, 0, 2, 1 },
		{ 7, 0, 0, 8, 0, 2 },
		{ 9, 2, 0, 0, 0, 1 },
		{ 11, 0, 0, 0, 3, 1 },
		{ 13, 2, 0, 0, 0, 2 },
		{ 15, 0, 0, 0, 3, 1 },
		{ 17, 0, 0, 10, 0, 2 },
		{ 19, 0, 0, 0, 4, 1 },
		{ 21, 1, 2, 0, 0, 2 },
		{ 23, 0, 0, 12, 0, 2 },
		{ 25, 0, 0, 0, 4, 1 },
		{ 27, 0, 4, 0, 0, 2 },
		{ 29, 0, 0, 0, 5, 1 },
	};

	/** 毁灭节拍表（内容表 §9.1）：每区基础格数 + 压迫额外（奇数额外）。 */
	struct FDestructionSpec
	{
		int32 Round;
		int32 BaseCellsPerRegion;
		int32 PressureCellsPerRegion;
	};

	const FDestructionSpec GDestructionSpecs[DestructionSpecCount] = {
		{ 4, 2, 0 }, { 6, 3, 0 }, { 8, 4, 0 }, { 10, 4, 0 }, { 12, 5, 0 },
		{ 14, 6, 0 }, { 16, 6, 0 }, { 17, 0, 1 }, { 18, 6, 0 }, { 19, 0, 1 },
		{ 20, 6, 0 }, { 21, 0, 1 }, { 22, 6, 0 }, { 23, 0, 1 }, { 24, 6, 0 },
		{ 25, 0, 1 }, { 26, 6, 0 }, { 27, 0, 1 }, { 28, 6, 0 }, { 29, 0, 1 },
		{ 30, 6, 0 },
	};

	/** 区域生长顺序：圣杯区先长（核心），其余从大到小。 */
	const int32 GGrowOrder[8] = { 7, 0, 1, 2, 5, 3, 4, 6 };

	struct FElitePlacement
	{
		TArray<FHexCoord> Normal;
		TArray<FHexCoord> Strong;
	};

	/** 从主 seed 派生互不相关的子流种子（纯整数）。 */
	int32 MakeStreamSeed(int32 Seed, int32 Salt)
	{
		const uint32 Mixed = static_cast<uint32>(Seed) * 1103515245u
			+ static_cast<uint32>(Salt) * 2654435761u
			+ 1013904223u;
		return static_cast<int32>(Mixed);
	}

	template <typename T>
	void ShuffleArray(TArray<T>& Arr, FRandomStream& Rng)
	{
		for (int32 Index = Arr.Num() - 1; Index > 0; --Index)
		{
			const int32 SwapIndex = Rng.RandHelper(Index + 1);
			if (SwapIndex != Index)
			{
				Arr.Swap(Index, SwapIndex);
			}
		}
	}

	EHexEventType PickRandomBaseEventType(FRandomStream& Rng)
	{
		switch (Rng.RandHelper(3))
		{
		case 0: return EHexEventType::Opportunity;
		case 1: return EHexEventType::Calamity;
		default: return EHexEventType::Mystery;
		}
	}

	bool CoordLessRQ(const FHexCoord& A, const FHexCoord& B)
	{
		return A.R != B.R ? A.R < B.R : A.Q < B.Q;
	}

	int32 FindAirdropSpecIndex(int32 Round)
	{
		for (int32 i = 0; i < AirdropSpecCount; ++i)
		{
			if (GAirdropSpecs[i].Round == Round)
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	EHexAirdropKind GetAirdropKindForSpec(const FAirdropSpec& Spec)
	{
		if (Spec.EliteNormal + Spec.EliteStrong > 0)
		{
			return EHexAirdropKind::EliteMonster;
		}
		if (Spec.NewHighResource > 0)
		{
			return EHexAirdropKind::AdvancedResource;
		}
		if (Spec.NewNormalResource > 0)
		{
			return EHexAirdropKind::NormalResource;
		}
		return EHexAirdropKind::None;
	}

	/**
	 * 从 Seed 在 Occupied 之外长出一个连通区域（Quota 格）。
	 * 前沿优先选「与本区域相邻格最多」的格（让区域紧凑），再在最高分档里随机。
	 * 只会在无限六角网格上连通生长；种子若在封闭空洞里长不满会返回 false。
	 */
	bool GrowRegion(FRandomStream& Rng, const FHexCoord& Seed, int32 Quota, const TSet<FHexCoord>& Occupied, TArray<FHexCoord>& OutCells)
	{
		OutCells.Reset();
		if (Quota <= 0)
		{
			return true;
		}

		TSet<FHexCoord> RegionSet;
		TArray<FHexCoord> Frontier;
		TSet<FHexCoord> FrontierSet;
		RegionSet.Add(Seed);
		OutCells.Add(Seed);

		auto AddFrontier = [&](const FHexCoord& C)
		{
			if (Occupied.Contains(C) || RegionSet.Contains(C) || FrontierSet.Contains(C))
			{
				return;
			}
			FrontierSet.Add(C);
			Frontier.Add(C);
		};

		for (int32 d = 0; d < 6; ++d)
		{
			AddFrontier(HexMap::Neighbor(Seed, d));
		}

		while (OutCells.Num() < Quota)
		{
			if (Frontier.Num() == 0)
			{
				return false;
			}

			int32 BestScore = -1;
			TArray<int32> BestIndices;
			for (int32 i = 0; i < Frontier.Num(); ++i)
			{
				int32 Score = 0;
				for (int32 d = 0; d < 6; ++d)
				{
					if (RegionSet.Contains(HexMap::Neighbor(Frontier[i], d)))
					{
						++Score;
					}
				}
				if (Score > BestScore)
				{
					BestScore = Score;
					BestIndices.Reset();
					BestIndices.Add(i);
				}
				else if (Score == BestScore)
				{
					BestIndices.Add(i);
				}
			}

			const int32 Pick = BestIndices[Rng.RandHelper(BestIndices.Num())];
			const FHexCoord Chosen = Frontier[Pick];
			Frontier.Remove(Chosen);
			FrontierSet.Remove(Chosen);
			OutCells.Add(Chosen);
			RegionSet.Add(Chosen);
			for (int32 d = 0; d < 6; ++d)
			{
				AddFrontier(HexMap::Neighbor(Chosen, d));
			}
		}
		return true;
	}

	bool CoordsConnected(const TSet<FHexCoord>& Cells)
	{
		if (Cells.Num() == 0)
		{
			return true;
		}
		FHexCoord Start;
		for (const FHexCoord& C : Cells)
		{
			Start = C;
			break;
		}
		TSet<FHexCoord> Visited;
		Visited.Add(Start);
		TArray<FHexCoord> Stack;
		Stack.Add(Start);
		while (Stack.Num() > 0)
		{
			const FHexCoord Current = Stack.Pop();
			for (int32 d = 0; d < 6; ++d)
			{
				const FHexCoord Next = HexMap::Neighbor(Current, d);
				if (!Cells.Contains(Next) || Visited.Contains(Next))
				{
					continue;
				}
				Visited.Add(Next);
				Stack.Add(Next);
			}
		}
		return Visited.Num() == Cells.Num();
	}

	/** 找出 Occupied 完全包围的空格（洞）。 */
	void FindHoles(const TSet<FHexCoord>& Occupied, TArray<FHexCoord>& OutHoles)
	{
		OutHoles.Reset();
		if (Occupied.Num() == 0)
		{
			return;
		}

		bool bFirst = true;
		int32 MinQ = 0, MaxQ = 0, MinR = 0, MaxR = 0;
		for (const FHexCoord& C : Occupied)
		{
			if (bFirst)
			{
				MinQ = MaxQ = C.Q;
				MinR = MaxR = C.R;
				bFirst = false;
			}
			else
			{
				MinQ = FMath::Min(MinQ, C.Q);
				MaxQ = FMath::Max(MaxQ, C.Q);
				MinR = FMath::Min(MinR, C.R);
				MaxR = FMath::Max(MaxR, C.R);
			}
		}
		MinQ -= 2; MaxQ += 2; MinR -= 2; MaxR += 2;

		TSet<FHexCoord> Outside;
		TArray<FHexCoord> Stack;
		const FHexCoord Start(MinQ, MinR);
		Outside.Add(Start);
		Stack.Add(Start);
		while (Stack.Num() > 0)
		{
			const FHexCoord Current = Stack.Pop();
			for (int32 d = 0; d < 6; ++d)
			{
				const FHexCoord Next = HexMap::Neighbor(Current, d);
				if (Next.Q < MinQ || Next.Q > MaxQ || Next.R < MinR || Next.R > MaxR)
				{
					continue;
				}
				if (Occupied.Contains(Next) || Outside.Contains(Next))
				{
					continue;
				}
				Outside.Add(Next);
				Stack.Add(Next);
			}
		}

		for (int32 Q = MinQ; Q <= MaxQ; ++Q)
		{
			for (int32 R = MinR; R <= MaxR; ++R)
			{
				const FHexCoord C(Q, R);
				if (!Occupied.Contains(C) && !Outside.Contains(C))
				{
					OutHoles.Add(C);
				}
			}
		}
	}

	/**
	 * 把地图内部空洞并入相邻区域，再从该区域外侧边界剪掉同样多的格：
	 * 区域格数不变、区域仍连通、整图仍连通且无洞。
	 */
	void FillHoles(TSet<FHexCoord>& Occupied, TArray<TArray<FHexCoord>>& RegionCells,
		TArray<TSet<FHexCoord>>& RegionSets, FRandomStream& Rng)
	{
		for (int32 Pass = 0; Pass < 8; ++Pass)
		{
			TArray<FHexCoord> Holes;
			FindHoles(Occupied, Holes);
			if (Holes.Num() == 0)
			{
				break;
			}

			TMap<FHexCoord, int32> CoordToRegion;
			for (int32 RegionId = 0; RegionId < 8; ++RegionId)
			{
				for (const FHexCoord& C : RegionCells[RegionId])
				{
					CoordToRegion.Add(C, RegionId);
				}
			}

			TSet<FHexCoord> Remaining;
			Remaining.Reserve(Holes.Num());
			for (const FHexCoord& C : Holes)
			{
				Remaining.Add(C);
			}
			TArray<int32> Added;
			Added.Init(0, 8);

			// 每个空洞连通块整体并入「相邻格最多」的区域（并列取小编号）。
			while (Remaining.Num() > 0)
			{
				FHexCoord Start;
				bool bHaveStart = false;
				for (const FHexCoord& C : Remaining)
				{
					if (!bHaveStart || CoordLessRQ(C, Start))
					{
						Start = C;
						bHaveStart = true;
					}
				}
				if (!bHaveStart)
				{
					break;
				}

				TArray<FHexCoord> Component;
				TArray<FHexCoord> Stack;
				Component.Add(Start);
				Stack.Add(Start);
				Remaining.Remove(Start);
				while (Stack.Num() > 0)
				{
					const FHexCoord Current = Stack.Pop();
					for (int32 d = 0; d < 6; ++d)
					{
						const FHexCoord Next = HexMap::Neighbor(Current, d);
						if (Remaining.Contains(Next))
						{
							Remaining.Remove(Next);
							Component.Add(Next);
							Stack.Add(Next);
						}
					}
				}

				TMap<int32, int32> Score;
				for (const FHexCoord& C : Component)
				{
					for (int32 d = 0; d < 6; ++d)
					{
						const int32* RegionIdPtr = CoordToRegion.Find(HexMap::Neighbor(C, d));
						if (RegionIdPtr)
						{
							int32& Count = Score.FindOrAdd(*RegionIdPtr);
							++Count;
						}
					}
				}

				int32 ChosenRegion = INDEX_NONE;
				int32 BestScore = -1;
				for (const TPair<int32, int32>& Pair : Score)
				{
					if (Pair.Value > BestScore || (Pair.Value == BestScore && (ChosenRegion == INDEX_NONE || Pair.Key < ChosenRegion)))
					{
						BestScore = Pair.Value;
						ChosenRegion = Pair.Key;
					}
				}
				if (ChosenRegion == INDEX_NONE)
				{
					continue;
				}

				for (const FHexCoord& C : Component)
				{
					RegionCells[ChosenRegion].Add(C);
					RegionSets[ChosenRegion].Add(C);
					Occupied.Add(C);
					CoordToRegion.Add(C, ChosenRegion);
				}
				Added[ChosenRegion] += Component.Num();
			}

			// 从各区域外侧边界剪掉同样多的格（保持区域连通与整图连通）。
			for (int32 RegionId = 0; RegionId < 8; ++RegionId)
			{
				const int32 Need = Added[RegionId];
				for (int32 Removed = 0; Removed < Need; ++Removed)
				{
					if (RegionCells[RegionId].Num() <= 1)
					{
						break;
					}

					TArray<FHexCoord> Candidates;
					for (const FHexCoord& C : RegionCells[RegionId])
					{
						bool bHasEmptyNeighbor = false;
						for (int32 d = 0; d < 6; ++d)
						{
							if (!Occupied.Contains(HexMap::Neighbor(C, d)))
							{
								bHasEmptyNeighbor = true;
								break;
							}
						}
						if (bHasEmptyNeighbor)
						{
							Candidates.Add(C);
						}
					}
					Candidates.Sort([](const FHexCoord& A, const FHexCoord& B)
					{
						return A.R != B.R ? A.R < B.R : A.Q < B.Q;
					});
					ShuffleArray(Candidates, Rng);

					bool bRemoved = false;
					for (const FHexCoord& C : Candidates)
					{
						TSet<FHexCoord> NewRegion = RegionSets[RegionId];
						NewRegion.Remove(C);
						if (!CoordsConnected(NewRegion))
						{
							continue;
						}
						TSet<FHexCoord> NewOccupied = Occupied;
						NewOccupied.Remove(C);
						if (!CoordsConnected(NewOccupied))
						{
							continue;
						}
						RegionCells[RegionId].Remove(C);
						RegionSets[RegionId].Remove(C);
						Occupied.Remove(C);
						CoordToRegion.Remove(C);
						bRemoved = true;
						break;
					}
					if (!bRemoved)
					{
						break;
					}
				}
			}
		}
	}

	/** 连通性不变量：未毁格中，圣杯区能到达每个非圣杯区（即每区至少有一格与圣杯区连通）。 */
	bool ConnectivityInvariant(const FHexMapGenResult& Result, const TArray<bool>& Destroyed, const TArray<TArray<int32>>& RegionTileIndices)
	{
		const int32 TileCount = Result.Tiles.Num();
		TArray<bool> Visited;
		Visited.Init(false, TileCount);
		TArray<int32> Stack;
		for (int32 Index : RegionTileIndices[GrailRegionId])
		{
			if (!Destroyed[Index])
			{
				Visited[Index] = true;
				Stack.Add(Index);
			}
		}
		while (Stack.Num() > 0)
		{
			const int32 Current = Stack.Pop();
			const FHexCoord& Coord = Result.Tiles[Current].Coord;
			for (int32 d = 0; d < 6; ++d)
			{
				const int32* NextPtr = Result.CoordToTileIndex.Find(HexMap::Neighbor(Coord, d));
				if (!NextPtr)
				{
					continue;
				}
				const int32 Next = *NextPtr;
				if (Destroyed[Next] || Visited[Next])
				{
					continue;
				}
				Visited[Next] = true;
				Stack.Add(Next);
			}
		}

		for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
		{
			bool bHasReachableCell = false;
			for (int32 Index : RegionTileIndices[RegionId])
			{
				if (Visited[Index])
				{
					bHasReachableCell = true;
					break;
				}
			}
			if (!bHasReachableCell)
			{
				return false;
			}
		}
		return true;
	}

	/** 毁灭计划：内容表 §9 的回合计 + 每区 40% 上限 + 连通性重选。 */
	void GenerateDestructionPlan(FHexMapGenResult& Result, FRandomStream& Rng, const TArray<bool>& IsEliteReserved,
		const TArray<TArray<int32>>& RegionTileIndices, int32 PlannedRounds)
	{
		const FHexMapGenOptions& Opts = Result.Options;
		if (!Opts.bEnableCellDestruction)
		{
			return;
		}

		const int32 TileCount = Result.Tiles.Num();
		const bool bPressureOn = Opts.bEnableGrail && Opts.bEnableGrailPush;

		TArray<bool> Destroyed;
		Destroyed.Init(false, TileCount);
		TArray<int32> DestroyedCount;
		DestroyedCount.Init(0, 8);

		// 每区可毁池：排除出生格、圣杯格（圣杯区整体跳过）、预留精英格。
		TArray<TArray<int32>> Pools;
		Pools.SetNum(8);
		for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
		{
			for (int32 Index : RegionTileIndices[RegionId])
			{
				const FHexTile& Tile = Result.Tiles[Index];
				if (Tile.bIsSpawnCandidate || Tile.Kind == EHexTileKind::Grail || IsEliteReserved[Index])
				{
					continue;
				}
				Pools[RegionId].Add(Index);
			}
		}

		for (int32 SpecIndex = 0; SpecIndex < DestructionSpecCount; ++SpecIndex)
		{
			const FDestructionSpec& Spec = GDestructionSpecs[SpecIndex];
			if (Spec.Round > PlannedRounds)
			{
				continue;
			}
			const int32 Want = Spec.BaseCellsPerRegion + (bPressureOn ? Spec.PressureCellsPerRegion : 0);
			if (Want <= 0)
			{
				continue;
			}

			FHexDestructionRound RoundPlan;
			RoundPlan.Round = Spec.Round;

			for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
			{
				int32 RemainingQuota = Result.Regions[RegionId].DestroyQuota - DestroyedCount[RegionId];
				if (RemainingQuota <= 0)
				{
					continue;
				}
				const int32 WantRegion = FMath::Min(Want, RemainingQuota);
				TArray<int32>& Pool = Pools[RegionId];

				FHexRegionDestruction RegionPlan;
				RegionPlan.RegionId = RegionId;
				for (int32 n = 0; n < WantRegion; ++n)
				{
					bool bPicked = false;
					int32 ChosenIndex = INDEX_NONE;
					while (Pool.Num() > 0)
					{
						const int32 Pick = Rng.RandHelper(Pool.Num());
						const int32 Index = Pool[Pick];
						Pool.RemoveAtSwap(Pick);

						Destroyed[Index] = true;
						if (ConnectivityInvariant(Result, Destroyed, RegionTileIndices))
						{
							bPicked = true;
							ChosenIndex = Index;
							break;
						}
						Destroyed[Index] = false;
						// 该格当前会破坏连通性；之后只会更糟，永久放弃（仍留在地图上）。
					}
					if (!bPicked)
					{
						break;
					}
					++DestroyedCount[RegionId];
					RegionPlan.Cells.Add(Result.Tiles[ChosenIndex].Coord);
				}

				if (RegionPlan.Cells.Num() > 0)
				{
					RoundPlan.RegionDestructions.Add(MoveTemp(RegionPlan));
				}
			}

			Result.Destruction.Rounds.Add(MoveTemp(RoundPlan));
		}
	}

	/** 生成空投计划（精英候选已预选；格型转化按内容表数量静态选格）。 */
	void GenerateAirdropPlan(FHexMapGenResult& Result, FRandomStream& Rng, const TArray<FElitePlacement>& ElitePlacements,
		const TArray<bool>& IsEliteReserved, int32 PlannedRounds)
	{
		const FHexMapGenOptions& Opts = Result.Options;
		if (!Opts.bEnableAirdrop)
		{
			return;
		}

		const int32 TileCount = Result.Tiles.Num();
		const int32 ApproachRound = Opts.GrailApproachRound;

		// 每格最早被毁灭的回合。
		TArray<int32> DestroyedRound;
		DestroyedRound.Init(TNumericLimits<int32>::Max(), TileCount);
		for (const FHexDestructionRound& RoundPlan : Result.Destruction.Rounds)
		{
			for (const FHexRegionDestruction& RegionPlan : RoundPlan.RegionDestructions)
			{
				for (const FHexCoord& C : RegionPlan.Cells)
				{
					const int32* IndexPtr = Result.CoordToTileIndex.Find(C);
					if (IndexPtr)
					{
						DestroyedRound[*IndexPtr] = FMath::Min(DestroyedRound[*IndexPtr], RoundPlan.Round);
					}
				}
			}
		}

		TArray<EHexTileKind> WorkKind;
		WorkKind.SetNum(TileCount);
		for (int32 i = 0; i < TileCount; ++i)
		{
			WorkKind[i] = Result.Tiles[i].Kind;
		}

		for (int32 Round = 1; Round <= PlannedRounds; ++Round)
		{
			FHexAirdropRound RoundPlan;
			RoundPlan.Round = Round;

			// R13 靠近转化在回合开始先于空投执行：把静态仍为普通格的环内格在「模拟格型」里
			// 记成 HighResource，这样本回合/后续的空投转化不会再去改它们。
			if (Round == ApproachRound && Opts.bEnableGrail && Opts.bEnableGrailPush && Result.HasGrailTile())
			{
				const FHexCoord GrailCoord = Result.GetGrailCoord();
				for (int32 d = 0; d < 6; ++d)
				{
					const int32* RingPtr = Result.CoordToTileIndex.Find(HexMap::Neighbor(GrailCoord, d));
					if (!RingPtr)
					{
						continue;
					}
					const int32 RingIndex = *RingPtr;
					if (WorkKind[RingIndex] != EHexTileKind::Normal)
					{
						continue;
					}
					if (Result.Tiles[RingIndex].bIsSpawnCandidate || IsEliteReserved[RingIndex])
					{
						continue;
					}
					if (DestroyedRound[RingIndex] < ApproachRound)
					{
						continue;
					}
					WorkKind[RingIndex] = EHexTileKind::HighResource;
				}
			}

			const int32 SpecIndex = FindAirdropSpecIndex(Round);
			if (SpecIndex != INDEX_NONE)
			{
				const FAirdropSpec& Spec = GAirdropSpecs[SpecIndex];
				const bool bMarkingActive = Opts.bEnableAirdropCellMarking
					&& (Spec.NewNormalResource + Spec.NewHighResource + Spec.NewEvent) > 0;
				const bool bMonsterActive = Opts.bEnableAirdropMonsters
					&& (Spec.EliteNormal + Spec.EliteStrong) > 0;
				const bool bActive = bMarkingActive || bMonsterActive;

				RoundPlan.bHasAirdrop = bActive;
				if (bActive)
				{
					FHexAirdropEvent& Event = RoundPlan.Event;
					Event.Round = Round;
					Event.Kind = GetAirdropKindForSpec(Spec);
					Event.EventType = EHexEventType::None;

					if (Opts.bEnableAirdropMonsters)
					{
						const FElitePlacement& Placement = ElitePlacements[SpecIndex];
						Event.EliteNormalSpawnCoords = Placement.Normal;
						Event.EliteStrongSpawnCoords = Placement.Strong;
						Event.EliteNormalCount = Placement.Normal.Num();
						Event.EliteStrongCount = Placement.Strong.Num();
						Event.SpawnCoords.Append(Placement.Normal);
						Event.SpawnCoords.Append(Placement.Strong);
					}

					auto CollectCandidates = [&]() -> TArray<int32>
					{
						TArray<int32> Candidates;
						for (int32 i = 0; i < TileCount; ++i)
						{
							if (WorkKind[i] != EHexTileKind::Normal)
							{
								continue;
							}
							if (Result.Tiles[i].RegionId == GrailRegionId)
							{
								continue; // 非圣杯区
							}
							if (Result.Tiles[i].bIsSpawnCandidate || IsEliteReserved[i])
							{
								continue;
							}
							if (DestroyedRound[i] <= Round)
							{
								continue; // 已毁或本回合已预告毁灭
							}
							Candidates.Add(i);
						}
						return Candidates;
					};

					if (bMarkingActive)
					{
						// 普通资源格
						{
							TArray<int32> Candidates = CollectCandidates();
							for (int32 n = 0; n < Spec.NewNormalResource && Candidates.Num() > 0; ++n)
							{
								const int32 Pick = Rng.RandHelper(Candidates.Num());
								const int32 Index = Candidates[Pick];
								Candidates.RemoveAtSwap(Pick);
								WorkKind[Index] = EHexTileKind::Resource;
								FHexTileKindChange Change;
								Change.Coord = Result.Tiles[Index].Coord;
								Change.NewKind = EHexTileKind::Resource;
								Change.NewEventType = EHexEventType::None;
								RoundPlan.TileChanges.Add(Change);
								++Event.NewResourceCount;
							}
						}
						// 高级资源格
						{
							TArray<int32> Candidates = CollectCandidates();
							for (int32 n = 0; n < Spec.NewHighResource && Candidates.Num() > 0; ++n)
							{
								const int32 Pick = Rng.RandHelper(Candidates.Num());
								const int32 Index = Candidates[Pick];
								Candidates.RemoveAtSwap(Pick);
								WorkKind[Index] = EHexTileKind::HighResource;
								FHexTileKindChange Change;
								Change.Coord = Result.Tiles[Index].Coord;
								Change.NewKind = EHexTileKind::HighResource;
								Change.NewEventType = EHexEventType::None;
								RoundPlan.TileChanges.Add(Change);
								++Event.NewHighResourceCount;
							}
						}
						// 事件格（逐个随机基础事件类型）
						{
							TArray<int32> Candidates = CollectCandidates();
							for (int32 n = 0; n < Spec.NewEvent && Candidates.Num() > 0; ++n)
							{
								const int32 Pick = Rng.RandHelper(Candidates.Num());
								const int32 Index = Candidates[Pick];
								Candidates.RemoveAtSwap(Pick);
								WorkKind[Index] = EHexTileKind::Event;
								FHexTileKindChange Change;
								Change.Coord = Result.Tiles[Index].Coord;
								Change.NewKind = EHexTileKind::Event;
								Change.NewEventType = PickRandomBaseEventType(Rng);
								RoundPlan.TileChanges.Add(Change);
								++Event.NewEventCount;
							}
						}
					}
				}
			}

			Result.Airdrop.Rounds.Add(MoveTemp(RoundPlan));
		}
	}

	void CollectEliteSpawnCoords(const FHexMapGenResult& Map, TSet<FHexCoord>& Out)
	{
		for (const FHexAirdropRound& RoundPlan : Map.Airdrop.Rounds)
		{
			for (const FHexCoord& C : RoundPlan.Event.SpawnCoords)
			{
				Out.Add(C);
			}
		}
	}
}

// ============================================================================
// 生成入口
// ============================================================================

FHexMapGenResult FHexMapGenerator::GenerateMap(int32 Seed, const FHexMapGenOptions& Opts) const
{
	FHexMapGenResult Result;
	Result.Seed = Seed;
	Result.Options = Opts;

	const int32 PlannedRounds = FMath::Max(0, Opts.PlannedRounds);

	FRandomStream RegionRng(MakeStreamSeed(Seed, 1));
	FRandomStream HeightRng(MakeStreamSeed(Seed, 2));
	FRandomStream TileRng(MakeStreamSeed(Seed, 3));
	FRandomStream DestroyRng(MakeStreamSeed(Seed, 4));
	FRandomStream AirdropRng(MakeStreamSeed(Seed, 5));
	FRandomStream EliteRng(MakeStreamSeed(Seed, 6));

	// ------------------------------------------------------------------
	// 1. 8 个固定区域（从圣杯区核心原点向外长，每区格数精确）
	// ------------------------------------------------------------------
	TSet<FHexCoord> Occupied;
	TArray<TArray<FHexCoord>> RegionCoordCells;
	TArray<TSet<FHexCoord>> RegionCoordSets;
	RegionCoordCells.SetNum(8);
	RegionCoordSets.SetNum(8);

	for (int32 OrderIndex = 0; OrderIndex < 8; ++OrderIndex)
	{
		const int32 RegionId = GGrowOrder[OrderIndex];
		const int32 Quota = GRegionSpecs[RegionId].Cells;
		FHexCoord SeedCoord;
		TArray<FHexCoord> NewCells;
		bool bGrown = false;

		if (OrderIndex == 0)
		{
			// 第一个区域（圣杯区）从原点长，作为整张地图的核心。
			SeedCoord = FHexCoord(0, 0);
			bGrown = GrowRegion(RegionRng, SeedCoord, Quota, Occupied, NewCells);
		}
		else
		{
			TSet<FHexCoord> BoundarySet;
			for (const FHexCoord& Occ : Occupied)
			{
				for (int32 d = 0; d < 6; ++d)
				{
					const FHexCoord Next = HexMap::Neighbor(Occ, d);
					if (!Occupied.Contains(Next))
					{
						BoundarySet.Add(Next);
					}
				}
			}
			TArray<FHexCoord> Boundary;
			Boundary.Reserve(BoundarySet.Num());
			for (const FHexCoord& C : BoundarySet)
			{
				Boundary.Add(C);
			}
			Boundary.Sort([](const FHexCoord& A, const FHexCoord& B)
			{
				return A.R != B.R ? A.R < B.R : A.Q < B.Q;
			});

			for (int32 Attempt = 0; Attempt < 500 && Boundary.Num() > 0; ++Attempt)
			{
				SeedCoord = Boundary[RegionRng.RandHelper(Boundary.Num())];
				if (GrowRegion(RegionRng, SeedCoord, Quota, Occupied, NewCells))
				{
					bGrown = true;
					break;
				}
			}
			if (!bGrown)
			{
				// 兜底：逐个尝试边界种子（外边界种子一定能长满）。
				for (const FHexCoord& CandidateSeed : Boundary)
				{
					SeedCoord = CandidateSeed;
					if (GrowRegion(RegionRng, SeedCoord, Quota, Occupied, NewCells))
					{
						bGrown = true;
						break;
					}
				}
			}
		}

		if (!bGrown)
		{
			// 理论上不会发生（无限六角网格必能继续长）。
			return Result;
		}

		for (const FHexCoord& C : NewCells)
		{
			Occupied.Add(C);
			RegionCoordSets[RegionId].Add(C);
		}
		RegionCoordCells[RegionId] = NewCells;
	}

	// 消除内部空洞（并入相邻区域 + 从外侧边界剪掉同样多格）。
	FillHoles(Occupied, RegionCoordCells, RegionCoordSets, RegionRng);

	// ------------------------------------------------------------------
	// 2. 建立 Tiles（按 R 再 Q 排序）与 Regions
	// ------------------------------------------------------------------
	TArray<FHexCoord> AllCoords;
	AllCoords.Reserve(Occupied.Num());
	for (const FHexCoord& C : Occupied)
	{
		AllCoords.Add(C);
	}
	AllCoords.Sort([](const FHexCoord& A, const FHexCoord& B)
	{
		return A.R != B.R ? A.R < B.R : A.Q < B.Q;
	});

	const int32 TileCount = AllCoords.Num();
	Result.Tiles.SetNum(TileCount);
	for (int32 i = 0; i < TileCount; ++i)
	{
		Result.Tiles[i] = FHexTile();
		Result.Tiles[i].Coord = AllCoords[i];
		Result.CoordToTileIndex.Add(AllCoords[i], i);
	}

	Result.Regions.SetNum(8);
	for (int32 RegionId = 0; RegionId < 8; ++RegionId)
	{
		FHexRegion& Region = Result.Regions[RegionId];
		Region.RegionId = RegionId;
		Region.Type = GRegionSpecs[RegionId].Type;
		Region.DestroyQuota = (RegionId == GrailRegionId) ? 0 : (GRegionSpecs[RegionId].Cells * 40) / 100;
		Region.Cells.Reset();
	}

	for (int32 RegionId = 0; RegionId < 8; ++RegionId)
	{
		for (const FHexCoord& C : RegionCoordCells[RegionId])
		{
			const int32* IndexPtr = Result.CoordToTileIndex.Find(C);
			if (IndexPtr)
			{
				Result.Tiles[*IndexPtr].RegionId = RegionId;
			}
		}
	}
	for (int32 i = 0; i < TileCount; ++i)
	{
		const int32 RegionId = Result.Tiles[i].RegionId;
		if (Result.Regions.IsValidIndex(RegionId))
		{
			Result.Regions[RegionId].Cells.Add(Result.Tiles[i].Coord);
		}
	}

	// 区域格 → 下标（后面多次使用）
	TArray<TArray<int32>> RegionTileIndices;
	RegionTileIndices.SetNum(8);
	for (int32 RegionId = 0; RegionId < 8; ++RegionId)
	{
		RegionTileIndices[RegionId].Reserve(Result.Regions[RegionId].Cells.Num());
		for (const FHexCoord& C : Result.Regions[RegionId].Cells)
		{
			const int32* IndexPtr = Result.CoordToTileIndex.Find(C);
			if (IndexPtr)
			{
				RegionTileIndices[RegionId].Add(*IndexPtr);
			}
		}
	}

	// ------------------------------------------------------------------
	// 3. 高度：按内容表 §7 的百分比精确计数
	// ------------------------------------------------------------------
	for (int32 RegionId = 0; RegionId < 8; ++RegionId)
	{
		TArray<int32> Indices = RegionTileIndices[RegionId];
		const int32 Count = Indices.Num();
		const FRegionSpec& Spec = GRegionSpecs[RegionId];
		const int32 H0 = Count * Spec.HeightP0 / 100;
		const int32 H2 = Count * Spec.HeightP2 / 100;
		const int32 H1 = Count - H0 - H2;
		if (Opts.bEnableTerrainHeight)
		{
			ShuffleArray(Indices, HeightRng);
			for (int32 Pos = 0; Pos < Count; ++Pos)
			{
				const int32 HeightValue = Pos < H0 ? 0 : (Pos < H0 + H1 ? 1 : 2);
				Result.Tiles[Indices[Pos]].Height = HeightValue;
			}
		}
		else
		{
			for (int32 Index : Indices)
			{
				Result.Tiles[Index].Height = 0;
			}
		}
	}

	// ------------------------------------------------------------------
	// 4. 圣杯格（圣杯区内 1 格 h1，优先选区域内部格）
	// ------------------------------------------------------------------
	if (Opts.bEnableGrail)
	{
		TArray<int32> Interior;
		for (int32 Index : RegionTileIndices[GrailRegionId])
		{
			const FHexCoord& C = Result.Tiles[Index].Coord;
			bool bInterior = true;
			for (int32 d = 0; d < 6; ++d)
			{
				if (!RegionCoordSets[GrailRegionId].Contains(HexMap::Neighbor(C, d)))
				{
					bInterior = false;
					break;
				}
			}
			if (bInterior)
			{
				Interior.Add(Index);
			}
		}
		const TArray<int32>& Pool = Interior.Num() > 0 ? Interior : RegionTileIndices[GrailRegionId];
		if (Pool.Num() > 0)
		{
			const int32 Chosen = Pool[TileRng.RandHelper(Pool.Num())];
			Result.GrailTileIndex = Chosen;
			Result.Tiles[Chosen].Kind = EHexTileKind::Grail;
			Result.Tiles[Chosen].EventType = EHexEventType::None;
		}
	}

	// ------------------------------------------------------------------
	// 5. 出生候选格：每个非圣杯区 1 个 h0 格（共 7 个）
	// ------------------------------------------------------------------
	Result.SpawnCandidates.Reserve(7);
	for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
	{
		TArray<int32> Candidates;
		for (int32 Index : RegionTileIndices[RegionId])
		{
			if (Result.Tiles[Index].Height == 0)
			{
				Candidates.Add(Index);
			}
		}
		if (Candidates.Num() == 0)
		{
			continue;
		}
		const int32 Chosen = Candidates[TileRng.RandHelper(Candidates.Num())];
		Result.Tiles[Chosen].bIsSpawnCandidate = true;
		Result.SpawnCandidates.Add(Result.Tiles[Chosen].Coord);
		Result.Regions[RegionId].Center = Result.Tiles[Chosen].Coord;
	}
	if (Result.Tiles.IsValidIndex(Result.GrailTileIndex))
	{
		Result.Regions[GrailRegionId].Center = Result.Tiles[Result.GrailTileIndex].Coord;
	}
	else if (Result.Regions[GrailRegionId].Cells.Num() > 0)
	{
		Result.Regions[GrailRegionId].Center = Result.Regions[GrailRegionId].Cells[0];
	}

	// ------------------------------------------------------------------
	// 6. 精英怪候选格预选（先于初始格型/毁灭，选中后不再被转化或毁灭）
	// ------------------------------------------------------------------
	TArray<bool> IsEliteReserved;
	IsEliteReserved.Init(false, TileCount);
	TArray<FElitePlacement> ElitePlacements;
	ElitePlacements.SetNum(AirdropSpecCount);

	if (Opts.bEnableAirdrop && Opts.bEnableAirdropMonsters)
	{
		for (int32 SpecIndex = 0; SpecIndex < AirdropSpecCount; ++SpecIndex)
		{
			const FAirdropSpec& Spec = GAirdropSpecs[SpecIndex];
			if (Spec.Round > PlannedRounds)
			{
				continue;
			}
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				const int32 Want = Pass == 0 ? Spec.EliteNormal : Spec.EliteStrong;
				TArray<FHexCoord>* Target = Pass == 0 ? &ElitePlacements[SpecIndex].Normal : &ElitePlacements[SpecIndex].Strong;
				for (int32 n = 0; n < Want; ++n)
				{
					TArray<int32> Candidates;
					for (int32 i = 0; i < TileCount; ++i)
					{
						const FHexTile& Tile = Result.Tiles[i];
						if (Tile.RegionId == GrailRegionId || Tile.bIsSpawnCandidate || Tile.Kind != EHexTileKind::Normal || IsEliteReserved[i])
						{
							continue;
						}
						Candidates.Add(i);
					}
					if (Candidates.Num() == 0)
					{
						break;
					}
					const int32 Chosen = Candidates[EliteRng.RandHelper(Candidates.Num())];
					IsEliteReserved[Chosen] = true;
					Target->Add(Result.Tiles[Chosen].Coord);
				}
			}
		}
	}

	// ------------------------------------------------------------------
	// 7. 初始资源格 / 事件格（内容表 §7 分区精确数）
	// ------------------------------------------------------------------
	for (int32 RegionId = 0; RegionId < 8; ++RegionId)
	{
		const FRegionSpec& Spec = GRegionSpecs[RegionId];
		TArray<int32> Candidates;
		for (int32 Index : RegionTileIndices[RegionId])
		{
			const FHexTile& Tile = Result.Tiles[Index];
			if (Tile.bIsSpawnCandidate || Tile.Kind != EHexTileKind::Normal || IsEliteReserved[Index])
			{
				continue;
			}
			Candidates.Add(Index);
		}
		ShuffleArray(Candidates, TileRng);

		for (int32 n = 0; n < Spec.InitialResources && n < Candidates.Num(); ++n)
		{
			Result.Tiles[Candidates[n]].Kind = EHexTileKind::Resource;
		}
		for (int32 n = Spec.InitialResources; n < Spec.InitialResources + Spec.InitialEvents && n < Candidates.Num(); ++n)
		{
			FHexTile& Tile = Result.Tiles[Candidates[n]];
			Tile.Kind = EHexTileKind::Event;
			Tile.EventType = PickRandomBaseEventType(TileRng);
		}
	}

	// ------------------------------------------------------------------
	// 8. 毁灭计划；9. 空投计划
	// ------------------------------------------------------------------
	GenerateDestructionPlan(Result, DestroyRng, IsEliteReserved, RegionTileIndices, PlannedRounds);
	GenerateAirdropPlan(Result, AirdropRng, ElitePlacements, IsEliteReserved, PlannedRounds);

	return Result;
}

// ============================================================================
// 查询实现
// ============================================================================

TArray<FHexCoord> FHexDestructionRound::GetAllCells() const
{
	TArray<FHexCoord> Out;
	int32 Total = 0;
	for (const FHexRegionDestruction& RegionPlan : RegionDestructions)
	{
		Total += RegionPlan.Cells.Num();
	}
	Out.Reserve(Total);
	for (const FHexRegionDestruction& RegionPlan : RegionDestructions)
	{
		Out.Append(RegionPlan.Cells);
	}
	return Out;
}

const FHexRegionDestruction* FHexDestructionRound::FindRegionDestruction(int32 RegionId) const
{
	for (const FHexRegionDestruction& RegionPlan : RegionDestructions)
	{
		if (RegionPlan.RegionId == RegionId)
		{
			return &RegionPlan;
		}
	}
	return nullptr;
}

bool FHexMapGenResult::IsOnMap(const FHexCoord& Coord) const
{
	return CoordToTileIndex.Contains(Coord);
}

int32 FHexMapGenResult::FindTileIndex(const FHexCoord& Coord) const
{
	const int32* IdxPtr = CoordToTileIndex.Find(Coord);
	return IdxPtr ? *IdxPtr : INDEX_NONE;
}

const FHexTile* FHexMapGenResult::FindTile(const FHexCoord& Coord) const
{
	const FHexTile* TilePtr = nullptr;
	const int32* IdxPtr = CoordToTileIndex.Find(Coord);
	if (IdxPtr && Tiles.IsValidIndex(*IdxPtr))
	{
		TilePtr = &Tiles[*IdxPtr];
	}
	return TilePtr;
}

bool FHexMapGenResult::GetTile(const FHexCoord& Coord, FHexTile& OutTile) const
{
	const FHexTile* TilePtr = FindTile(Coord);
	if (!TilePtr)
	{
		return false;
	}
	OutTile = *TilePtr;
	return true;
}

void FHexMapGenResult::GetNeighbors(const FHexCoord& Coord, TArray<FHexCoord>& OutNeighbors) const
{
	OutNeighbors.Reset();
	for (int32 d = 0; d < 6; ++d)
	{
		const FHexCoord Next = HexMap::Neighbor(Coord, d);
		if (CoordToTileIndex.Contains(Next))
		{
			OutNeighbors.Add(Next);
		}
	}
}

void FHexMapGenResult::GetNeighbors(int32 TileIndex, TArray<FHexCoord>& OutNeighbors) const
{
	if (!Tiles.IsValidIndex(TileIndex))
	{
		OutNeighbors.Reset();
		return;
	}
	GetNeighbors(Tiles[TileIndex].Coord, OutNeighbors);
}

EHexTileKind FHexMapGenResult::TileKind(const FHexCoord& Coord) const
{
	const FHexTile* TilePtr = FindTile(Coord);
	return TilePtr ? TilePtr->Kind : EHexTileKind::Normal;
}

int32 FHexMapGenResult::Height(const FHexCoord& Coord) const
{
	const FHexTile* TilePtr = FindTile(Coord);
	return TilePtr ? TilePtr->Height : 0;
}

EHexEventType FHexMapGenResult::TileEventType(const FHexCoord& Coord) const
{
	const FHexTile* TilePtr = FindTile(Coord);
	return TilePtr ? TilePtr->EventType : EHexEventType::None;
}

const FHexRegion* FHexMapGenResult::FindRegion(const FHexCoord& Coord) const
{
	const FHexTile* TilePtr = FindTile(Coord);
	if (!TilePtr)
	{
		return nullptr;
	}
	return FindRegionById(TilePtr->RegionId);
}

const FHexRegion* FHexMapGenResult::FindRegionById(int32 RegionId) const
{
	return Regions.IsValidIndex(RegionId) ? &Regions[RegionId] : nullptr;
}

const TArray<FHexCoord>& FHexMapGenResult::GetRegionCells(int32 RegionId) const
{
	static const TArray<FHexCoord> EmptyCells;
	const FHexRegion* Region = FindRegionById(RegionId);
	return Region ? Region->Cells : EmptyCells;
}

const TArray<FHexCoord>& FHexMapGenResult::GetRegionCellsAt(const FHexCoord& Coord) const
{
	static const TArray<FHexCoord> EmptyCells;
	const FHexRegion* Region = FindRegion(Coord);
	return Region ? Region->Cells : EmptyCells;
}

FHexCoord FHexMapGenResult::GetGrailCoord() const
{
	return Tiles.IsValidIndex(GrailTileIndex) ? Tiles[GrailTileIndex].Coord : FHexCoord();
}

bool FHexMapGenResult::HasGrailTile() const
{
	return Tiles.IsValidIndex(GrailTileIndex);
}

const FHexTile* FHexMapGenResult::GetGrailTile() const
{
	return Tiles.IsValidIndex(GrailTileIndex) ? &Tiles[GrailTileIndex] : nullptr;
}

bool FHexMapGenResult::IsSpawnCandidate(const FHexCoord& Coord) const
{
	const FHexTile* TilePtr = FindTile(Coord);
	return TilePtr && TilePtr->bIsSpawnCandidate;
}

TArray<FHexCoord> FHexMapGenResult::GetGrailRingCoords() const
{
	TArray<FHexCoord> Out;
	if (!HasGrailTile())
	{
		return Out;
	}
	const FHexCoord GrailCoord = GetGrailCoord();
	for (int32 d = 0; d < 6; ++d)
	{
		const FHexCoord Next = HexMap::Neighbor(GrailCoord, d);
		if (CoordToTileIndex.Contains(Next))
		{
			Out.Add(Next);
		}
	}
	return Out;
}

TArray<FHexTileKindChange> FHexMapGenResult::BuildGrailApproachChanges() const
{
	TArray<FHexTileKindChange> Out;
	if (!Options.bEnableGrail || !Options.bEnableGrailPush || !HasGrailTile())
	{
		return Out;
	}

	const int32 ApproachRound = Options.GrailApproachRound;

	// 计划格型：基础格型 + 所有「发生在靠近回合之前」的空投转化。
	TArray<EHexTileKind> WorkKind;
	WorkKind.SetNum(Tiles.Num());
	for (int32 i = 0; i < Tiles.Num(); ++i)
	{
		WorkKind[i] = Tiles[i].Kind;
	}
	for (const FHexAirdropRound& RoundPlan : Airdrop.Rounds)
	{
		if (RoundPlan.Round >= ApproachRound)
		{
			continue;
		}
		for (const FHexTileKindChange& Change : RoundPlan.TileChanges)
		{
			const int32* IdxPtr = CoordToTileIndex.Find(Change.Coord);
			if (IdxPtr)
			{
				WorkKind[*IdxPtr] = Change.NewKind;
			}
		}
	}

	TSet<FHexCoord> EliteCoords;
	CollectEliteSpawnCoords(*this, EliteCoords);

	const TArray<FHexCoord> Ring = GetGrailRingCoords();
	for (const FHexCoord& C : Ring)
	{
		const int32* IdxPtr = CoordToTileIndex.Find(C);
		if (!IdxPtr)
		{
			continue;
		}
		const int32 Index = *IdxPtr;
		if (Index == GrailTileIndex || WorkKind[Index] != EHexTileKind::Normal)
		{
			continue;
		}
		if (Tiles[Index].bIsSpawnCandidate || EliteCoords.Contains(C))
		{
			continue;
		}
		if (IsTileDestroyedByRound(C, ApproachRound - 1))
		{
			continue;
		}
		FHexTileKindChange Change;
		Change.Coord = C;
		Change.NewKind = EHexTileKind::HighResource;
		Change.NewEventType = EHexEventType::None;
		Out.Add(Change);
	}
	return Out;
}

TArray<FHexTileKindChange> FHexMapGenResult::BuildGrailApproachChanges(const TArray<FHexCoord>& CurrentlyNormalCoords) const
{
	TArray<FHexTileKindChange> Out;
	if (!Options.bEnableGrail || !Options.bEnableGrailPush || !HasGrailTile())
	{
		return Out;
	}

	TSet<FHexCoord> NormalSet;
	NormalSet.Reserve(CurrentlyNormalCoords.Num());
	for (const FHexCoord& C : CurrentlyNormalCoords)
	{
		NormalSet.Add(C);
	}
	TSet<FHexCoord> EliteCoords;
	CollectEliteSpawnCoords(*this, EliteCoords);

	const TArray<FHexCoord> Ring = GetGrailRingCoords();
	for (const FHexCoord& C : Ring)
	{
		if (!NormalSet.Contains(C))
		{
			continue;
		}
		const int32* IdxPtr = CoordToTileIndex.Find(C);
		if (!IdxPtr || *IdxPtr == GrailTileIndex)
		{
			continue;
		}
		if (Tiles[*IdxPtr].bIsSpawnCandidate || EliteCoords.Contains(C))
		{
			continue;
		}
		if (IsTileDestroyedByRound(C, Options.GrailApproachRound - 1))
		{
			continue;
		}
		FHexTileKindChange Change;
		Change.Coord = C;
		Change.NewKind = EHexTileKind::HighResource;
		Change.NewEventType = EHexEventType::None;
		Out.Add(Change);
	}
	return Out;
}

const FHexDestructionRound* FHexMapGenResult::FindDestructionRound(int32 Round) const
{
	for (const FHexDestructionRound& RoundPlan : Destruction.Rounds)
	{
		if (RoundPlan.Round == Round)
		{
			return &RoundPlan;
		}
	}
	return nullptr;
}

TArray<FHexCoord> FHexMapGenResult::GetTilesDestroyedAtRound(int32 Round) const
{
	const FHexDestructionRound* RoundPlan = FindDestructionRound(Round);
	return RoundPlan ? RoundPlan->GetAllCells() : TArray<FHexCoord>();
}

TArray<FHexCoord> FHexMapGenResult::GetDestructionPreview(int32 CurrentRound, int32 LeadRounds) const
{
	return GetTilesDestroyedAtRound(CurrentRound + FMath::Max(1, LeadRounds));
}

TArray<FHexCoord> FHexMapGenResult::GetDestroyedTilesUpToRound(int32 Round) const
{
	TArray<FHexCoord> Out;
	for (const FHexDestructionRound& RoundPlan : Destruction.Rounds)
	{
		if (RoundPlan.Round > Round)
		{
			continue;
		}
		for (const FHexRegionDestruction& RegionPlan : RoundPlan.RegionDestructions)
		{
			Out.Append(RegionPlan.Cells);
		}
	}
	return Out;
}

bool FHexMapGenResult::IsTileDestroyedAtRound(const FHexCoord& Coord, int32 Round) const
{
	const FHexDestructionRound* RoundPlan = FindDestructionRound(Round);
	if (!RoundPlan)
	{
		return false;
	}
	for (const FHexRegionDestruction& RegionPlan : RoundPlan->RegionDestructions)
	{
		if (RegionPlan.Cells.Contains(Coord))
		{
			return true;
		}
	}
	return false;
}

bool FHexMapGenResult::IsTileDestroyedByRound(const FHexCoord& Coord, int32 Round) const
{
	for (const FHexDestructionRound& RoundPlan : Destruction.Rounds)
	{
		if (RoundPlan.Round > Round)
		{
			continue;
		}
		for (const FHexRegionDestruction& RegionPlan : RoundPlan.RegionDestructions)
		{
			if (RegionPlan.Cells.Contains(Coord))
			{
				return true;
			}
		}
	}
	return false;
}

const FHexAirdropRound* FHexMapGenResult::FindAirdropRound(int32 Round) const
{
	for (const FHexAirdropRound& RoundPlan : Airdrop.Rounds)
	{
		if (RoundPlan.Round == Round)
		{
			return &RoundPlan;
		}
	}
	return nullptr;
}

bool FHexMapGenResult::HasAirdropAtRound(int32 Round) const
{
	const FHexAirdropRound* RoundPlan = FindAirdropRound(Round);
	return RoundPlan && RoundPlan->bHasAirdrop;
}

bool FHexMapGenResult::GetAirdropEventAtRound(int32 Round, FHexAirdropEvent& OutEvent) const
{
	const FHexAirdropRound* RoundPlan = FindAirdropRound(Round);
	if (!RoundPlan || !RoundPlan->bHasAirdrop)
	{
		return false;
	}
	OutEvent = RoundPlan->Event;
	return true;
}

TArray<FHexAirdropEvent> FHexMapGenResult::GetAirdropEventsInRange(int32 FromRound, int32 ToRound) const
{
	TArray<FHexAirdropEvent> Out;
	if (ToRound < FromRound)
	{
		return Out;
	}
	for (const FHexAirdropRound& RoundPlan : Airdrop.Rounds)
	{
		if (RoundPlan.bHasAirdrop && RoundPlan.Round >= FromRound && RoundPlan.Round <= ToRound)
		{
			Out.Add(RoundPlan.Event);
		}
	}
	return Out;
}

TArray<FHexTileKindChange> FHexMapGenResult::GetAirdropTileChangesAtRound(int32 Round) const
{
	const FHexAirdropRound* RoundPlan = FindAirdropRound(Round);
	return RoundPlan ? RoundPlan->TileChanges : TArray<FHexTileKindChange>();
}

TArray<FHexTileKindChange> FHexMapGenResult::GetAirdropTileChangesInRange(int32 FromRound, int32 ToRound) const
{
	TArray<FHexTileKindChange> Out;
	if (ToRound < FromRound)
	{
		return Out;
	}
	for (const FHexAirdropRound& RoundPlan : Airdrop.Rounds)
	{
		if (RoundPlan.Round >= FromRound && RoundPlan.Round <= ToRound)
		{
			Out.Append(RoundPlan.TileChanges);
		}
	}
	return Out;
}

FString FHexMapGenResult::DescribeSummary() const
{
	int32 KindCounts[5] = { 0, 0, 0, 0, 0 };
	int32 HeightCounts[3] = { 0, 0, 0 };
	for (const FHexTile& Tile : Tiles)
	{
		++KindCounts[FMath::Clamp(static_cast<int32>(Tile.Kind), 0, 4)];
		++HeightCounts[FMath::Clamp(Tile.Height, 0, 2)];
	}
	const int32 PlannedDestroyed = GetDestroyedTilesUpToRound(Options.PlannedRounds).Num();
	int32 AirdropRounds = 0;
	for (const FHexAirdropRound& RoundPlan : Airdrop.Rounds)
	{
		if (RoundPlan.bHasAirdrop)
		{
			++AirdropRounds;
		}
	}
	const FHexCoord GrailCoord = GetGrailCoord();
	return FString::Printf(
		TEXT("Seed=%d Tiles=%d Regions=%d Spawn=%d Normal=%d Resource=%d Event=%d Grail=%d HighResource=%d Height0=%d Height1=%d Height2=%d GrailTile=(%d,%d) PlannedDestroyed=%d AirdropRounds=%d"),
		Seed, Tiles.Num(), Regions.Num(), SpawnCandidates.Num(),
		KindCounts[0], KindCounts[1], KindCounts[2], KindCounts[3], KindCounts[4],
		HeightCounts[0], HeightCounts[1], HeightCounts[2],
		GrailCoord.Q, GrailCoord.R, PlannedDestroyed, AirdropRounds);
}

// ============================================================================
// 显示名
// ============================================================================

const TCHAR* HexMapText::RegionTypeName(EHexRegionType Type)
{
	switch (Type)
	{
	case EHexRegionType::City: return TEXT("市中心");
	case EHexRegionType::Shopping: return TEXT("商业街");
	case EHexRegionType::Campus: return TEXT("校园");
	case EHexRegionType::Park: return TEXT("中央公园");
	case EHexRegionType::Harbor: return TEXT("港区");
	case EHexRegionType::OldTown: return TEXT("旧城区");
	case EHexRegionType::Metro: return TEXT("地铁枢纽");
	case EHexRegionType::Grail: return TEXT("圣杯区");
	default: return TEXT("未知");
	}
}

const TCHAR* HexMapText::TileKindName(EHexTileKind Kind)
{
	switch (Kind)
	{
	case EHexTileKind::Normal: return TEXT("普通");
	case EHexTileKind::Resource: return TEXT("资源");
	case EHexTileKind::Event: return TEXT("事件");
	case EHexTileKind::Grail: return TEXT("圣杯");
	case EHexTileKind::HighResource: return TEXT("高级资源");
	default: return TEXT("未知");
	}
}

const TCHAR* HexMapText::EventTypeName(EHexEventType Type)
{
	switch (Type)
	{
	case EHexEventType::Opportunity: return TEXT("机遇");
	case EHexEventType::Calamity: return TEXT("灾厄");
	case EHexEventType::Mystery: return TEXT("神秘");
	case EHexEventType::EliteMonster: return TEXT("精英怪");
	case EHexEventType::AdvancedResource: return TEXT("高级资源");
	case EHexEventType::None: return TEXT("无");
	default: return TEXT("未知");
	}
}

const TCHAR* HexMapText::AirdropKindName(EHexAirdropKind Kind)
{
	switch (Kind)
	{
	case EHexAirdropKind::NormalResource: return TEXT("普通资源");
	case EHexAirdropKind::EliteMonster: return TEXT("精英怪");
	case EHexAirdropKind::AdvancedResource: return TEXT("高级资源");
	case EHexAirdropKind::None: return TEXT("无");
	default: return TEXT("未知");
	}
}
