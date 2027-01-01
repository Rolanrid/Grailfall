#include "HexMapGen.h"

#include "Math/RandomStream.h"

// ============================================================================
// 算法要点（详见 Doc/地图设计.md）
//   1. 外形：以（会随 seed 变化的）六个扇区半径从完整六边形里削出六瓣轮廓，
//      再逐格删/补到目标格数（删格保持连通，补格优先填凹处）。
//   2. 区域：先在内部长出一块约 30 格的圣杯区，再在其外做最远点采样取种子，
//      各区域轮流从自己的边界随机吞并邻格，得到 9~12 个连通、大小均衡的区域。
//   3. 高度：随机种「高台」（2）与「洼地」（0），其余为 1；高台与洼地不相邻，
//      因此任意相邻格高度差 <= 1。
//   4. 毁灭 / 空投：分别用独立 FRandomStream 按回合生成，独立于格型随机序列。
// ============================================================================

namespace
{
	/** 从主 seed 派生互不相关的子流种子（纯整数，保证可复现）。 */
	int32 MakeStreamSeed(int32 Seed, int32 Salt)
	{
		const uint32 Mixed = static_cast<uint32>(Seed) * 1103515245u
			+ static_cast<uint32>(Salt) * 2654435761u
			+ 1013904223u;
		return static_cast<int32>(Mixed);
	}

	/** 用指定随机流做 Fisher-Yates 洗牌（不用 TArray::Shuffle，避免依赖全局 RNG）。 */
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

	/** 随机挑一个基础事件类型（机遇 / 灾厄 / 神秘）。 */
	EHexEventType PickRandomBaseEventType(FRandomStream& Rng)
	{
		switch (Rng.RandHelper(3))
		{
		case 0: return EHexEventType::Opportunity;
		case 1: return EHexEventType::Calamity;
		default: return EHexEventType::Mystery;
		}
	}

	/** 生成毁灭计划。依赖 Result.Tiles / Regions / CoordToTileIndex 已就绪。 */
	void GenerateDestructionPlan(FHexMapGenResult& Result, FRandomStream& Rng)
	{
		const FHexMapGenOptions& Opts = Result.Options;
		if (!Opts.bEnableDestruction)
		{
			return;
		}

		const int32 PlannedRounds = FMath::Max(0, Opts.PlannedRounds);
		if (PlannedRounds <= 0)
		{
			return;
		}

		const int32 StartRound = FMath::Max(1, Opts.DestructionStartRound);
		const float Fraction = FMath::Clamp(Opts.DestructionFractionPerRound, 0.f, 1.f);
		const int32 MinPerRound = FMath::Max(0, Opts.MinDestructionPerRegionPerRound);
		const int32 MaxPerRound = FMath::Max(MinPerRound, Opts.MaxDestructionPerRegionPerRound);
		const int32 MinRemaining = FMath::Max(1, Opts.MinRemainingTilesPerRegion);

		// 每个区域还没有被毁的格子（下标池）。圣杯区整体不入池。
		TArray<TArray<int32>> Pools;
		Pools.SetNum(Result.Regions.Num());
		TArray<int32> RegionOrder;
		for (int32 RegionId = 0; RegionId < Result.Regions.Num(); ++RegionId)
		{
			const FHexRegion& Region = Result.Regions[RegionId];
			if (Region.Type == EHexRegionType::Grail)
			{
				continue; // 圣杯区永不毁灭
			}
			for (const FHexCoord& C : Region.Cells)
			{
				const int32* IdxPtr = Result.CoordToTileIndex.Find(C);
				if (!IdxPtr)
				{
					continue;
				}
				if (Result.Tiles[*IdxPtr].Kind == EHexTileKind::Grail)
				{
					continue; // 圣杯格本身永不毁灭
				}
				Pools[RegionId].Add(*IdxPtr);
			}
			RegionOrder.Add(RegionId);
		}

		for (int32 Round = StartRound; Round <= PlannedRounds; ++Round)
		{
			ShuffleArray(RegionOrder, Rng);
			FHexDestructionRound RoundPlan;
			RoundPlan.Round = Round;

			for (int32 RegionId : RegionOrder)
			{
				TArray<int32>& Pool = Pools[RegionId];
				const int32 Available = Pool.Num();
				if (Available <= MinRemaining)
				{
					continue;
				}

				int32 Want = FMath::RoundToInt(static_cast<float>(Available) * Fraction);
				Want = FMath::Clamp(Want, MinPerRound, MaxPerRound);
				Want = FMath::Min(Want, Available - MinRemaining);
				if (Want <= 0)
				{
					continue;
				}

				FHexRegionDestruction RegionPlan;
				RegionPlan.RegionId = RegionId;
				RegionPlan.Cells.Reserve(Want);
				for (int32 n = 0; n < Want; ++n)
				{
					const int32 Pick = Rng.RandHelper(Pool.Num());
					const int32 TileIndex = Pool[Pick];
					Pool.RemoveAtSwap(Pick);
					RegionPlan.Cells.Add(Result.Tiles[TileIndex].Coord);
				}
				RoundPlan.RegionDestructions.Add(MoveTemp(RegionPlan));
			}

			Result.Destruction.Rounds.Add(MoveTemp(RoundPlan));
		}
	}

	/** 生成空投计划与每回合的格型转化。依赖基础格型和毁灭计划已就绪。 */
	void GenerateAirdropPlan(FHexMapGenResult& Result, FRandomStream& Rng)
	{
		const FHexMapGenOptions& Opts = Result.Options;
		if (!Opts.bEnableAirdrop)
		{
			return;
		}

		const int32 PlannedRounds = FMath::Max(0, Opts.PlannedRounds);
		if (PlannedRounds <= 0)
		{
			return;
		}

		const int32 TileCount = Result.Tiles.Num();
		const int32 FirstRound = FMath::Max(1, Opts.AirdropFirstRound);
		const int32 Interval = FMath::Max(1, Opts.AirdropInterval);

		// 每格最早被毁灭的回合（用于让空投 / 转化避开已毁格）。
		TArray<int32> DestroyedRound;
		DestroyedRound.Init(TNumericLimits<int32>::Max(), TileCount);
		for (const FHexDestructionRound& RoundPlan : Result.Destruction.Rounds)
		{
			for (const FHexRegionDestruction& RegionPlan : RoundPlan.RegionDestructions)
			{
				for (const FHexCoord& C : RegionPlan.Cells)
				{
					const int32* IdxPtr = Result.CoordToTileIndex.Find(C);
					if (IdxPtr)
					{
						DestroyedRound[*IdxPtr] = FMath::Min(DestroyedRound[*IdxPtr], RoundPlan.Round);
					}
				}
			}
		}

		// 空投计划里累积的当前格型（只做 Normal -> Resource/Event，不回退）。
		TArray<EHexTileKind> WorkKind;
		WorkKind.SetNum(TileCount);
		for (int32 i = 0; i < TileCount; ++i)
		{
			WorkKind[i] = Result.Tiles[i].Kind;
		}

		const float ResourceChance = FMath::Clamp(Opts.AirdropResourceConvertChance, 0.f, 1.f);
		const float EventChance = FMath::Clamp(Opts.AirdropEventConvertChance, 0.f, 1.f);
		const int32 EliteCandidateCount = FMath::Clamp(Opts.EliteSpawnCandidateCount, 1, 8);

		for (int32 Round = 1; Round <= PlannedRounds; ++Round)
		{
			FHexAirdropRound RoundPlan;
			RoundPlan.Round = Round;

			const bool bAirdropRound = Round >= FirstRound && ((Round - FirstRound) % Interval) == 0;
			if (bAirdropRound)
			{
				RoundPlan.bHasAirdrop = true;
				const int32 AirdropIndex = (Round - FirstRound) / Interval;
				const bool bElite = ((AirdropIndex % 2) == 0) ? Opts.bAirdropStartsElite : !Opts.bAirdropStartsElite;

				FHexAirdropEvent& Event = RoundPlan.Event;
				Event.Round = Round;
				Event.Kind = bElite ? EHexAirdropKind::EliteMonster : EHexAirdropKind::AdvancedResource;
				Event.EventType = bElite ? EHexEventType::EliteMonster : EHexEventType::AdvancedResource;

				if (bElite)
				{
					// 精英怪：给若干个候选刷新格（任意非圣杯格、且该回合还没被毁）。
					TArray<int32> Candidates;
					for (int32 i = 0; i < TileCount; ++i)
					{
						if (WorkKind[i] == EHexTileKind::Grail)
						{
							continue;
						}
						if (DestroyedRound[i] <= Round)
						{
							continue;
						}
						Candidates.Add(i);
					}
					for (int32 n = 0; n < EliteCandidateCount && Candidates.Num() > 0; ++n)
					{
						const int32 Pick = Rng.RandHelper(Candidates.Num());
						const int32 TileIndex = Candidates[Pick];
						Candidates.RemoveAtSwap(Pick);
						Event.SpawnCoords.Add(Result.Tiles[TileIndex].Coord);
					}
				}
				else
				{
					// 高级资源：落到一个普通格；若开启事件，该格同时变成「高级资源」事件格。
					TArray<int32> Candidates;
					for (int32 i = 0; i < TileCount; ++i)
					{
						if (WorkKind[i] != EHexTileKind::Normal)
						{
							continue;
						}
						if (DestroyedRound[i] <= Round)
						{
							continue;
						}
						Candidates.Add(i);
					}
					if (Candidates.Num() > 0)
					{
						const int32 TileIndex = Candidates[Rng.RandHelper(Candidates.Num())];
						const FHexCoord DropCoord = Result.Tiles[TileIndex].Coord;
						Event.SpawnCoords.Add(DropCoord);
						if (Opts.bEnableEvents)
						{
							FHexTileKindChange Change;
							Change.Coord = DropCoord;
							Change.NewKind = EHexTileKind::Event;
							Change.NewEventType = EHexEventType::AdvancedResource;
							RoundPlan.TileChanges.Add(Change);
							WorkKind[TileIndex] = EHexTileKind::Event;
						}
					}
				}
			}

			// 每回合按概率把普通格变成资源格 / 事件格（每格每回合各掷一次，
			// 资源命中后不再掷事件；已毁格与圣杯格不参与）。
			for (int32 i = 0; i < TileCount; ++i)
			{
				if (WorkKind[i] != EHexTileKind::Normal)
				{
					continue;
				}
				if (DestroyedRound[i] <= Round)
				{
					continue;
				}

				if (Opts.bEnableResources && Rng.FRand() < ResourceChance)
				{
					FHexTileKindChange Change;
					Change.Coord = Result.Tiles[i].Coord;
					Change.NewKind = EHexTileKind::Resource;
					Change.NewEventType = EHexEventType::None;
					RoundPlan.TileChanges.Add(Change);
					WorkKind[i] = EHexTileKind::Resource;
					continue;
				}

				if (Opts.bEnableEvents && Rng.FRand() < EventChance)
				{
					FHexTileKindChange Change;
					Change.Coord = Result.Tiles[i].Coord;
					Change.NewKind = EHexTileKind::Event;
					Change.NewEventType = PickRandomBaseEventType(Rng);
					RoundPlan.TileChanges.Add(Change);
					WorkKind[i] = EHexTileKind::Event;
				}
			}

			Result.Airdrop.Rounds.Add(MoveTemp(RoundPlan));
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

	FRandomStream ShapeRng(MakeStreamSeed(Seed, 1));
	FRandomStream RegionRng(MakeStreamSeed(Seed, 2));
	FRandomStream HeightRng(MakeStreamSeed(Seed, 3));
	FRandomStream TileRng(MakeStreamSeed(Seed, 4));
	FRandomStream DestroyRng(MakeStreamSeed(Seed, 5));
	FRandomStream AirdropRng(MakeStreamSeed(Seed, 6));

	// ------------------------------------------------------------------
	// 1. 外形：六瓣不规则轮廓 + 调整到目标格数
	// ------------------------------------------------------------------
	const int32 MinTileCount = FMath::Max(1, FMath::Min(Opts.MinTileCount, Opts.MaxTileCount));
	const int32 MaxTileCount = FMath::Max(MinTileCount, Opts.MaxTileCount);
	const int32 TargetTileCount = FMath::Clamp(Opts.TargetTileCount, MinTileCount, MaxTileCount);

	// 取一个完整六边形，格数明显多于目标，后面只删补不增加基准半径。
	int32 BaseRadius = 2;
	while (1 + 3 * BaseRadius * (BaseRadius + 1) < TargetTileCount + TargetTileCount / 16 + 40)
	{
		++BaseRadius;
	}

	// 六个扇区各自一个半径：在不规则轮廓上再削出六瓣（半径 BaseRadius-2 .. BaseRadius+1）。
	TArray<int32> SectorRadius;
	SectorRadius.SetNum(6);
	for (int32 Sector = 0; Sector < 6; ++Sector)
	{
		SectorRadius[Sector] = FMath::Max(2, BaseRadius + ShapeRng.RandRange(-2, 1));
	}

	TArray<FHexCoord> Coords;
	TSet<FHexCoord> CoordSet;

	const int32 SearchRadius = BaseRadius + 2;
	for (int32 Q = -SearchRadius; Q <= SearchRadius; ++Q)
	{
		for (int32 R = -SearchRadius; R <= SearchRadius; ++R)
		{
			const FHexCoord C(Q, R);
			const int32 Dist = HexMap::Length(C);
			if (Dist > SearchRadius)
			{
				continue;
			}
			if (Dist <= SectorRadius[HexMap::Sector(C)])
			{
				CoordSet.Add(C);
				Coords.Add(C);
			}
		}
	}

	// 数一个格子周围当前有多少格在集合里。
	auto CountNeighborsInSet = [&CoordSet](const FHexCoord& C) -> int32
	{
		int32 Count = 0;
		for (int32 d = 0; d < 6; ++d)
		{
			if (CoordSet.Contains(HexMap::Neighbor(C, d)))
			{
				++Count;
			}
		}
		return Count;
	};

	// 删掉 Removed 后剩下的是否仍然连通。
	auto IsConnectedWithout = [&Coords, &CoordSet](const FHexCoord& Removed) -> bool
	{
		const int32 Total = Coords.Num();
		if (Total <= 1)
		{
			return true;
		}

		FHexCoord Start;
		bool bHasStart = false;
		for (const FHexCoord& C : Coords)
		{
			if (!(C == Removed))
			{
				Start = C;
				bHasStart = true;
				break;
			}
		}
		if (!bHasStart)
		{
			return true;
		}

		TSet<FHexCoord> Visited;
		Visited.Reserve(Total);
		TArray<FHexCoord> Stack;
		Stack.Reserve(Total);
		Stack.Add(Start);
		Visited.Add(Start);
		while (Stack.Num() > 0)
		{
			const FHexCoord Current = Stack.Pop();
			for (int32 d = 0; d < 6; ++d)
			{
				const FHexCoord Next = HexMap::Neighbor(Current, d);
				if (Next == Removed)
				{
					continue;
				}
				if (!CoordSet.Contains(Next))
				{
					continue;
				}
				if (Visited.Contains(Next))
				{
					continue;
				}
				Visited.Add(Next);
				Stack.Add(Next);
			}
		}
		return Visited.Num() == Total - 1;
	};

	if (Coords.Num() > TargetTileCount)
	{
		// 多出来的格子：优先从边界「平直处」（在集合内邻居多）删，保持连通。
		int32 Guard = 0;
		while (Coords.Num() > TargetTileCount && Guard < 20000)
		{
			++Guard;
			TArray<FHexCoord> Candidates;
			for (int32 Tier = 3; Tier >= 1 && Candidates.Num() == 0; --Tier)
			{
				for (const FHexCoord& C : Coords)
				{
					const int32 InSet = CountNeighborsInSet(C);
					if (InSet < 6 && InSet >= Tier)
					{
						Candidates.Add(C);
					}
				}
			}
			if (Candidates.Num() == 0)
			{
				break;
			}

			ShuffleArray(Candidates, ShapeRng);
			bool bRemoved = false;
			for (const FHexCoord& C : Candidates)
			{
				if (IsConnectedWithout(C))
				{
					Coords.Remove(C);
					CoordSet.Remove(C);
					bRemoved = true;
					break;
				}
			}
			if (!bRemoved)
			{
				break;
			}
		}
	}

	if (Coords.Num() < TargetTileCount)
	{
		// 不够的格子：从外面逐格长回来，优先填凹处（邻居多的候选）。
		int32 Guard = 0;
		while (Coords.Num() < TargetTileCount && Guard < 20000)
		{
			++Guard;
			TArray<FHexCoord> Candidates;
			TSet<FHexCoord> CandidateSet;
			for (int32 Tier = 3; Tier >= 1 && Candidates.Num() == 0; --Tier)
			{
				for (const FHexCoord& C : Coords)
				{
					for (int32 d = 0; d < 6; ++d)
					{
						const FHexCoord Next = HexMap::Neighbor(C, d);
						if (CoordSet.Contains(Next) || CandidateSet.Contains(Next))
						{
							continue;
						}
						if (CountNeighborsInSet(Next) >= Tier)
						{
							CandidateSet.Add(Next);
							Candidates.Add(Next);
						}
					}
				}
			}
			if (Candidates.Num() == 0)
			{
				break;
			}
			ShuffleArray(Candidates, ShapeRng);
			const FHexCoord Chosen = Candidates[0];
			Coords.Add(Chosen);
			CoordSet.Add(Chosen);
		}
	}

	// 固定格序：先按 R 再按 Q 升序，保证 Tiles 下标稳定可复现。
	Coords.Sort([](const FHexCoord& A, const FHexCoord& B)
	{
		return A.R != B.R ? A.R < B.R : A.Q < B.Q;
	});

	const int32 TileCount = Coords.Num();
	Result.Tiles.SetNum(TileCount);
	for (int32 i = 0; i < TileCount; ++i)
	{
		Result.Tiles[i] = FHexTile();
		Result.Tiles[i].Coord = Coords[i];
		Result.CoordToTileIndex.Add(Coords[i], i);
	}

	// ------------------------------------------------------------------
	// 2. 区域：圣杯区先长，剩余部分用最远点采样 + 轮流吞并
	// ------------------------------------------------------------------
	int32 NumRegions = FMath::Clamp(Opts.RegionCount, 9, 12);
	NumRegions = FMath::Clamp(NumRegions, 1, FMath::Max(1, TileCount));

	const bool bCreateGrailRegion = Opts.bEnableGrail && TileCount >= 32;
	const int32 GrailRegionSize = bCreateGrailRegion ? FMath::Clamp(Opts.GrailRegionSize, 8, TileCount / 4) : 0;
	const int32 FirstNormalRegionId = bCreateGrailRegion ? 1 : 0;
	int32 NumNormalRegions = NumRegions - FirstNormalRegionId;

	TArray<int32> RegionOfIndex;
	RegionOfIndex.Init(-1, TileCount);

	FHexCoord GrailCenter;
	if (bCreateGrailRegion)
	{
		// 圣杯区的种子尽量取内部格（六邻都在图上），避免贴边。
		TArray<int32> InteriorIndices;
		for (int32 i = 0; i < TileCount; ++i)
		{
			bool bInterior = true;
			for (int32 d = 0; d < 6; ++d)
			{
				if (!Result.CoordToTileIndex.Contains(HexMap::Neighbor(Coords[i], d)))
				{
					bInterior = false;
					break;
				}
			}
			if (bInterior)
			{
				InteriorIndices.Add(i);
			}
		}
		if (InteriorIndices.Num() == 0)
		{
			InteriorIndices.Reserve(TileCount);
			for (int32 i = 0; i < TileCount; ++i)
			{
				InteriorIndices.Add(i);
			}
		}

		TArray<FHexCoord> ChosenGrailCells;
		FHexCoord ChosenGrailCenter;
		for (int32 Attempt = 0; Attempt < 60; ++Attempt)
		{
			const FHexCoord SeedCoord = Coords[InteriorIndices[RegionRng.RandHelper(InteriorIndices.Num())]];
			TArray<FHexCoord> NewGrail;
			TArray<FHexCoord> Frontier;
			TSet<FHexCoord> Discovered;
			Frontier.Add(SeedCoord);
			Discovered.Add(SeedCoord);
			while (NewGrail.Num() < GrailRegionSize && Frontier.Num() > 0)
			{
				const int32 Pick = RegionRng.RandHelper(Frontier.Num());
				const FHexCoord Current = Frontier[Pick];
				Frontier.RemoveAtSwap(Pick);
				NewGrail.Add(Current);
				for (int32 d = 0; d < 6; ++d)
				{
					const FHexCoord Next = HexMap::Neighbor(Current, d);
					if (!Result.CoordToTileIndex.Contains(Next) || Discovered.Contains(Next))
					{
						continue;
					}
					Discovered.Add(Next);
					Frontier.Add(Next);
				}
			}

			// 检查去掉圣杯区后，剩余格是否仍连通（连通才能保证后续区域都长在连通底图上）。
			TSet<FHexCoord> GrailSet;
			GrailSet.Reserve(NewGrail.Num());
			for (const FHexCoord& C : NewGrail)
			{
				GrailSet.Add(C);
			}
			const int32 RemainderCount = TileCount - NewGrail.Num();
			bool bConnected = RemainderCount <= 1;
			if (RemainderCount > 1)
			{
				FHexCoord Start;
				for (const FHexCoord& C : Coords)
				{
					if (!GrailSet.Contains(C))
					{
						Start = C;
						break;
					}
				}
				TSet<FHexCoord> Visited;
				Visited.Reserve(RemainderCount);
				TArray<FHexCoord> Stack;
				Stack.Add(Start);
				Visited.Add(Start);
				while (Stack.Num() > 0)
				{
					const FHexCoord Current = Stack.Pop();
					for (int32 d = 0; d < 6; ++d)
					{
						const FHexCoord Next = HexMap::Neighbor(Current, d);
						if (GrailSet.Contains(Next) || !Result.CoordToTileIndex.Contains(Next))
						{
							continue;
						}
						if (Visited.Contains(Next))
						{
							continue;
						}
						Visited.Add(Next);
						Stack.Add(Next);
					}
				}
				bConnected = (Visited.Num() == RemainderCount);
			}

			ChosenGrailCells = NewGrail;
			ChosenGrailCenter = SeedCoord;
			if (bConnected)
			{
				break;
			}
		}

		GrailCenter = ChosenGrailCenter;
		for (const FHexCoord& C : ChosenGrailCells)
		{
			const int32* IdxPtr = Result.CoordToTileIndex.Find(C);
			if (IdxPtr)
			{
				RegionOfIndex[*IdxPtr] = 0;
			}
		}
	}

	// 剩余格的下标。
	TArray<int32> RemainIndices;
	for (int32 i = 0; i < TileCount; ++i)
	{
		if (RegionOfIndex[i] == -1)
		{
			RemainIndices.Add(i);
		}
	}
	NumNormalRegions = FMath::Min(NumNormalRegions, RemainIndices.Num());
	NumNormalRegions = FMath::Max(NumNormalRegions, 0);
	const int32 TotalRegions = FirstNormalRegionId + NumNormalRegions;

	// 最远点采样取各区域种子。
	TArray<int32> SeedIndices;
	if (NumNormalRegions > 0)
	{
		SeedIndices.Add(RemainIndices[RegionRng.RandHelper(RemainIndices.Num())]);
		TArray<int32> BestDistance;
		BestDistance.Init(0, TileCount);
		for (int32 Pass = 1; Pass < NumNormalRegions; ++Pass)
		{
			const FHexCoord LastSeed = Coords[SeedIndices.Last()];
			for (int32 Idx : RemainIndices)
			{
				const int32 Dist = HexMap::Distance(Coords[Idx], LastSeed);
				if (Pass == 1 || Dist < BestDistance[Idx])
				{
					BestDistance[Idx] = Dist;
				}
			}
			int32 MaxDist = -1;
			TArray<int32> Tied;
			for (int32 Idx : RemainIndices)
			{
				if (BestDistance[Idx] > MaxDist)
				{
					MaxDist = BestDistance[Idx];
					Tied.Reset();
					Tied.Add(Idx);
				}
				else if (BestDistance[Idx] == MaxDist)
				{
					Tied.Add(Idx);
				}
			}
			if (Tied.Num() == 0)
			{
				break;
			}
			SeedIndices.Add(Tied[RegionRng.RandHelper(Tied.Num())]);
		}
	}

	// 轮流吞并：每个区域每轮只吃一格，保证大小均衡；每个区域始终连通。
	TArray<TArray<FHexCoord>> Frontiers;
	TArray<TSet<FHexCoord>> FrontierSeen;
	Frontiers.SetNum(TotalRegions);
	FrontierSeen.SetNum(TotalRegions);
	for (int32 k = 0; k < SeedIndices.Num(); ++k)
	{
		const int32 RegionId = FirstNormalRegionId + k;
		const int32 SeedIdx = SeedIndices[k];
		RegionOfIndex[SeedIdx] = RegionId;
		for (int32 d = 0; d < 6; ++d)
		{
			const FHexCoord Next = HexMap::Neighbor(Coords[SeedIdx], d);
			const int32* NextIdx = Result.CoordToTileIndex.Find(Next);
			if (!NextIdx || RegionOfIndex[*NextIdx] != -1 || FrontierSeen[RegionId].Contains(Next))
			{
				continue;
			}
			FrontierSeen[RegionId].Add(Next);
			Frontiers[RegionId].Add(Next);
		}
	}

	int32 UnassignedCount = 0;
	for (int32 i = 0; i < TileCount; ++i)
	{
		if (RegionOfIndex[i] == -1)
		{
			++UnassignedCount;
		}
	}

	TArray<int32> RegionOrder;
	for (int32 RegionId = FirstNormalRegionId; RegionId < TotalRegions; ++RegionId)
	{
		RegionOrder.Add(RegionId);
	}

	int32 GrowGuard = 0;
	while (UnassignedCount > 0 && RegionOrder.Num() > 0 && GrowGuard < TileCount * 16 + 1000)
	{
		++GrowGuard;
		ShuffleArray(RegionOrder, RegionRng);
		bool bProgress = false;
		for (int32 RegionId : RegionOrder)
		{
			while (Frontiers[RegionId].Num() > 0)
			{
				const int32 Pick = RegionRng.RandHelper(Frontiers[RegionId].Num());
				const FHexCoord C = Frontiers[RegionId][Pick];
				Frontiers[RegionId].RemoveAtSwap(Pick);
				const int32* CIdx = Result.CoordToTileIndex.Find(C);
				if (!CIdx || RegionOfIndex[*CIdx] != -1)
				{
					continue;
				}
				RegionOfIndex[*CIdx] = RegionId;
				--UnassignedCount;
				bProgress = true;
				for (int32 d = 0; d < 6; ++d)
				{
					const FHexCoord Next = HexMap::Neighbor(C, d);
					const int32* NextIdx = Result.CoordToTileIndex.Find(Next);
					if (!NextIdx || RegionOfIndex[*NextIdx] != -1 || FrontierSeen[RegionId].Contains(Next))
					{
						continue;
					}
					FrontierSeen[RegionId].Add(Next);
					Frontiers[RegionId].Add(Next);
				}
				break;
			}
		}
		if (!bProgress)
		{
			break;
		}
	}

	// 兜底：若仍有未分配格（正常不会发生），把整块未分配连通块并入相邻区域。
	while (UnassignedCount > 0)
	{
		int32 StartIdx = INDEX_NONE;
		TArray<int32> AdjacentRegions;
		for (int32 i = 0; i < TileCount && StartIdx == INDEX_NONE; ++i)
		{
			if (RegionOfIndex[i] != -1)
			{
				continue;
			}
			AdjacentRegions.Reset();
			for (int32 d = 0; d < 6; ++d)
			{
				const int32* NextIdx = Result.CoordToTileIndex.Find(HexMap::Neighbor(Coords[i], d));
				if (NextIdx && RegionOfIndex[*NextIdx] >= FirstNormalRegionId)
				{
					AdjacentRegions.AddUnique(RegionOfIndex[*NextIdx]);
				}
			}
			if (AdjacentRegions.Num() > 0)
			{
				StartIdx = i;
			}
		}

		int32 ChosenRegion = INDEX_NONE;
		if (StartIdx != INDEX_NONE && AdjacentRegions.Num() > 0)
		{
			ChosenRegion = AdjacentRegions[RegionRng.RandHelper(AdjacentRegions.Num())];
		}
		else
		{
			for (int32 i = 0; i < TileCount; ++i)
			{
				if (RegionOfIndex[i] == -1)
				{
					StartIdx = i;
					break;
				}
			}
			if (StartIdx == INDEX_NONE || RegionOrder.Num() == 0)
			{
				break;
			}
			ChosenRegion = RegionOrder[RegionRng.RandHelper(RegionOrder.Num())];
		}

		TArray<int32> Stack;
		Stack.Add(StartIdx);
		RegionOfIndex[StartIdx] = ChosenRegion;
		--UnassignedCount;
		while (Stack.Num() > 0)
		{
			const int32 Current = Stack.Pop();
			for (int32 d = 0; d < 6; ++d)
			{
				const int32* NextIdx = Result.CoordToTileIndex.Find(HexMap::Neighbor(Coords[Current], d));
				if (!NextIdx || RegionOfIndex[*NextIdx] != -1)
				{
					continue;
				}
				RegionOfIndex[*NextIdx] = ChosenRegion;
				--UnassignedCount;
				Stack.Add(*NextIdx);
			}
		}
	}

	// 兜底保险：任何还没归属的格并到第一个普通区域（正常路径不会走到这里）。
	for (int32 i = 0; i < TileCount; ++i)
	{
		if (RegionOfIndex[i] == -1)
		{
			RegionOfIndex[i] = TotalRegions > FirstNormalRegionId ? FirstNormalRegionId : 0;
			--UnassignedCount;
		}
	}

	// 落库：区域数组、格子归属。
	Result.Regions.SetNum(TotalRegions);
	for (int32 RegionId = 0; RegionId < TotalRegions; ++RegionId)
	{
		FHexRegion& Region = Result.Regions[RegionId];
		Region.RegionId = RegionId;
		Region.Type = EHexRegionType::City;
		Region.Cells.Reset();
	}
	if (bCreateGrailRegion)
	{
		Result.Regions[0].Type = EHexRegionType::Grail;
		Result.Regions[0].Center = GrailCenter;
	}
	for (int32 k = 0; k < SeedIndices.Num(); ++k)
	{
		Result.Regions[FirstNormalRegionId + k].Center = Coords[SeedIndices[k]];
	}
	for (int32 i = 0; i < TileCount; ++i)
	{
		Result.Tiles[i].RegionId = RegionOfIndex[i];
		if (RegionOfIndex[i] >= 0 && RegionOfIndex[i] < TotalRegions)
		{
			Result.Regions[RegionOfIndex[i]].Cells.Add(Coords[i]);
		}
	}

	// 区域类型：7 个非圣杯类型先各给一个（随机顺序），多出来的区域随机重复其中某个类型。
	{
		TArray<EHexRegionType> BaseTypes = {
			EHexRegionType::City,
			EHexRegionType::Shopping,
			EHexRegionType::Campus,
			EHexRegionType::Park,
			EHexRegionType::Harbor,
			EHexRegionType::OldTown,
			EHexRegionType::Metro
		};
		ShuffleArray(BaseTypes, RegionRng);

		TArray<EHexRegionType> RegionTypes;
		for (int32 k = 0; k < NumNormalRegions; ++k)
		{
			if (k < BaseTypes.Num())
			{
				RegionTypes.Add(BaseTypes[k]);
			}
			else
			{
				RegionTypes.Add(BaseTypes[RegionRng.RandHelper(BaseTypes.Num())]);
			}
		}
		ShuffleArray(RegionTypes, RegionRng);
		for (int32 k = 0; k < NumNormalRegions; ++k)
		{
			Result.Regions[FirstNormalRegionId + k].Type = RegionTypes[k];
		}
	}

	// 圣杯格（在圣杯区内，1 格）。
	if (bCreateGrailRegion)
	{
		const int32* GrailIdx = Result.CoordToTileIndex.Find(GrailCenter);
		if (GrailIdx)
		{
			Result.GrailTileIndex = *GrailIdx;
			Result.Tiles[*GrailIdx].Kind = EHexTileKind::Grail;
			Result.Tiles[*GrailIdx].EventType = EHexEventType::None;
		}
	}

	// ------------------------------------------------------------------
	// 3. 地形高度：高台(2) / 洼地(0) / 其余(1)
	// ------------------------------------------------------------------
	TArray<int32> Heights;
	Heights.Init(0, TileCount);
	if (Opts.bEnableTerrainHeight)
	{
		Heights.Init(1, TileCount);

		const int32 HighBlobCount = FMath::Clamp(Opts.HighTerrainBlobCount, 0, 32);
		const int32 HighMinRadius = FMath::Clamp(Opts.HighTerrainMinRadius, 1, 24);
		const int32 HighMaxRadius = FMath::Clamp(Opts.HighTerrainMaxRadius, HighMinRadius, 24);
		for (int32 Blob = 0; Blob < HighBlobCount; ++Blob)
		{
			const FHexCoord BlobCenter = Coords[HeightRng.RandHelper(TileCount)];
			const int32 Radius = HeightRng.RandRange(HighMinRadius, HighMaxRadius);
			for (int32 i = 0; i < TileCount; ++i)
			{
				if (HexMap::Distance(Coords[i], BlobCenter) <= Radius)
				{
					Heights[i] = 2;
				}
			}
		}

		const int32 LowBlobCount = FMath::Clamp(Opts.LowTerrainBlobCount, 0, 32);
		const int32 LowMinRadius = FMath::Clamp(Opts.LowTerrainMinRadius, 1, 24);
		const int32 LowMaxRadius = FMath::Clamp(Opts.LowTerrainMaxRadius, LowMinRadius, 24);
		for (int32 Blob = 0; Blob < LowBlobCount; ++Blob)
		{
			for (int32 Try = 0; Try < 30; ++Try)
			{
				const FHexCoord BlobCenter = Coords[HeightRng.RandHelper(TileCount)];
				const int32* SeedIdxPtr = Result.CoordToTileIndex.Find(BlobCenter);
				if (!SeedIdxPtr)
				{
					continue;
				}
				const int32 SeedIdx = *SeedIdxPtr;
				if (Heights[SeedIdx] != 1)
				{
					continue;
				}
				const int32 Radius = HeightRng.RandRange(LowMinRadius, LowMaxRadius);

				bool bValid = true;
				TArray<int32> BlobCells;
				for (int32 i = 0; i < TileCount; ++i)
				{
					if (HexMap::Distance(Coords[i], BlobCenter) > Radius)
					{
						continue;
					}
					if (Heights[i] != 1)
					{
						bValid = false;
						break;
					}
					// 洼地不能贴着高台（否则相邻高度差 2）。
					for (int32 d = 0; d < 6; ++d)
					{
						const int32* NextIdx = Result.CoordToTileIndex.Find(HexMap::Neighbor(Coords[i], d));
						if (NextIdx && Heights[*NextIdx] == 2)
						{
							bValid = false;
							break;
						}
					}
					if (!bValid)
					{
						break;
					}
					BlobCells.Add(i);
				}
				if (!bValid)
				{
					continue;
				}
				for (int32 Idx : BlobCells)
				{
					Heights[Idx] = 0;
				}
				break;
			}
		}
	}
	for (int32 i = 0; i < TileCount; ++i)
	{
		Result.Tiles[i].Height = Heights[i];
	}

	// ------------------------------------------------------------------
	// 4. 初始格型：资源格 / 事件格（比例可调；港区资源、旧城区事件有倍率）
	// ------------------------------------------------------------------
	{
		const float ResourceFraction = FMath::Clamp(Opts.ResourceFraction, 0.f, 1.f);
		const float EventFraction = FMath::Clamp(Opts.EventFraction, 0.f, 1.f);
		const float HarborBias = FMath::Max(0.f, Opts.HarborResourceBias);
		const float OldTownBias = FMath::Max(0.f, Opts.OldTownEventBias);

		for (int32 i = 0; i < TileCount; ++i)
		{
			FHexTile& Tile = Result.Tiles[i];
			if (Tile.Kind == EHexTileKind::Grail)
			{
				continue;
			}

			Tile.Kind = EHexTileKind::Normal;
			Tile.EventType = EHexEventType::None;

			const EHexRegionType RegionType = Result.Regions[Tile.RegionId].Type;
			const float ResourceChance = ResourceFraction * (RegionType == EHexRegionType::Harbor ? HarborBias : 1.f);
			const float EventChance = EventFraction * (RegionType == EHexRegionType::OldTown ? OldTownBias : 1.f);

			if (Opts.bEnableResources && TileRng.FRand() < ResourceChance)
			{
				Tile.Kind = EHexTileKind::Resource;
			}
			else if (Opts.bEnableEvents && TileRng.FRand() < EventChance)
			{
				Tile.Kind = EHexTileKind::Event;
				Tile.EventType = PickRandomBaseEventType(TileRng);
			}
		}
	}

	// ------------------------------------------------------------------
	// 5. 毁灭计划、空投计划
	// ------------------------------------------------------------------
	GenerateDestructionPlan(Result, DestroyRng);
	GenerateAirdropPlan(Result, AirdropRng);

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
	int32 KindCounts[4] = { 0, 0, 0, 0 };
	int32 HeightCounts[3] = { 0, 0, 0 };
	for (const FHexTile& Tile : Tiles)
	{
		++KindCounts[FMath::Clamp(static_cast<int32>(Tile.Kind), 0, 3)];
		++HeightCounts[FMath::Clamp(Tile.Height, 0, 2)];
	}
	const int32 PlannedDestroyed = GetDestroyedTilesUpToRound(Options.PlannedRounds).Num();
	const FHexCoord GrailCoord = GetGrailCoord();
	return FString::Printf(
		TEXT("Seed=%d Tiles=%d Regions=%d Normal=%d Resource=%d Event=%d Grail=%d Height0=%d Height1=%d Height2=%d GrailTile=(%d,%d) PlannedDestroyed=%d"),
		Seed, Tiles.Num(), Regions.Num(),
		KindCounts[0], KindCounts[1], KindCounts[2], KindCounts[3],
		HeightCounts[0], HeightCounts[1], HeightCounts[2],
		GrailCoord.Q, GrailCoord.R, PlannedDestroyed);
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
	case EHexRegionType::Park: return TEXT("公园");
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
	case EHexAirdropKind::EliteMonster: return TEXT("精英怪");
	case EHexAirdropKind::AdvancedResource: return TEXT("高级资源");
	default: return TEXT("未知");
	}
}
