#include "HexMapGen.h"

#include "Math/RandomStream.h"
#include "Templates/Function.h"

// ============================================================================
// HexBrawl 地图生成 v0.4（对齐 规则细则 §2.8 v0.4 + 内容表）
//
// 生成顺序：
//   1. 区域：圣杯区（原点，30 格）居中；其余 7 区各取一个圣杯区边界格作种子，
//      7 区同时向外长到各自固定格数（所以每区都与圣杯区相邻）。
//   2. 高度：按内容表 §7 每区 h0/h1/h2 精确计数。
//   3. 最终 10% 连通骨架：每非圣杯区一条从圣杯区边界伸向该区外侧的触角
//      （City16/Shopping14/…）；圣杯区 30 格全留。骨架永久不进可毁池。
//   4. 出生候选 = 该区触角远端的 h0 格；7 个候选两两六角距离优先 ≥8（硬下限 6）。
//   5. 精英怪候选格预选（仅空投与精英开关开启时；从骨架上取，之后不再被转化/毁灭）。
//   6. 初始资源/事件：按内容表 §7 每区精确数（排除出生格、圣杯格、预留精英格）。
//   7. 毁灭计划：R4–R14 逐回合×每区配额；按 D=到圣杯格距离、E=外露度从外向内取；
//      每取一格检查所有未毁格仍连通圣杯区；R14 末每区恰剩 10%。
//      毁灭子流默认 Salt=4；若某 seed 的连通性重选导致取不满，按 Salt=4+1009·k 重试。
//   8. 空投计划：内容表 §8 回合表、格型转化、精英候选、R13 靠近转化的静态预留。
//
// 固定表可直接对照 Doc/地图设计.md；若规则/内容表变更，需要同步这里。
// ============================================================================

namespace
{
	constexpr int32 GrailRegionId = 7;
	constexpr int32 AirdropSpecCount = 15;
	constexpr int32 DestructionSpecCount = 11;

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

	/** 毁灭节拍表（规则 §2.8 20:40 修订）：R4–R14，每回合×每区（City..Metro）。 */
	struct FDestructionSpec
	{
		int32 Round;
		int32 Cells[7];
	};

	const FDestructionSpec GDestructionSpecs[DestructionSpecCount] = {
		{ 4, { 13, 11, 11, 10, 10, 11, 10 } },
		{ 5, { 13, 11, 11, 10, 10, 11, 10 } },
		{ 6, { 13, 11, 11, 10, 10, 11, 10 } },
		{ 7, { 13, 11, 11, 10, 10, 11, 10 } },
		{ 8, { 13, 11, 11, 11, 11, 11, 11 } },
		{ 9, { 13, 11, 11, 11, 11, 11, 11 } },
		{ 10, { 13, 12, 12, 11, 11, 12, 11 } },
		{ 11, { 13, 12, 12, 11, 11, 12, 11 } },
		{ 12, { 13, 12, 12, 11, 11, 12, 11 } },
		{ 13, { 13, 12, 12, 11, 11, 12, 11 } },
		{ 14, { 14, 12, 12, 11, 11, 12, 11 } },
	};

	/** 非圣杯区的建区顺序（与种子/生长 RNG 消费顺序相关）。 */
	const int32 GNonGrailOrder[7] = { 0, 1, 2, 5, 3, 4, 6 };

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

	struct FSpawnTargetCandidate
	{
		FHexCoord Coord;
		int32 D = 0;
		int32 PathCells = 0;
		int32 SurvivorCount = 0;
	};

	bool SpawnTargetLess(const FSpawnTargetCandidate& A, const FSpawnTargetCandidate& B)
	{
		if (A.D != B.D)
		{
			return A.D > B.D;
		}
		if (A.PathCells != B.PathCells)
		{
			return A.PathCells > B.PathCells;
		}
		if (A.Coord.Q != B.Coord.Q)
		{
			return A.Coord.Q < B.Coord.Q;
		}
		return A.Coord.R < B.Coord.R;
	}

	/** 为一区生成出生目标候选（h0、路径≤S、路径限制在 D<=目标D 的连通分量里且分量≥S）。 */
	bool BuildSpawnTargetCandidates(const FHexMapGenResult& Map, int32 RegionId, const TSet<FHexCoord>& GrailSet,
		const FHexCoord& Anchor, const TSet<FHexCoord>& RegionSet, int32 SurvivorCount,
		TArray<FHexCoord>& OutContacts, TArray<FSpawnTargetCandidate>& OutAll, TArray<FSpawnTargetCandidate>& OutPreferred)
	{
		OutContacts.Reset();
		OutAll.Reset();
		OutPreferred.Reset();

		const TArray<FHexCoord>& RegionCells = Map.Regions[RegionId].Cells;
		for (const FHexCoord& C : RegionCells)
		{
			bool bContact = false;
			for (int32 d = 0; d < 6; ++d)
			{
				if (GrailSet.Contains(HexMap::Neighbor(C, d)))
				{
					bContact = true;
					break;
				}
			}
			if (bContact)
			{
				OutContacts.Add(C);
			}
		}
		if (OutContacts.Num() == 0)
		{
			return false;
		}
		OutContacts.Sort([](const FHexCoord& A, const FHexCoord& B)
		{
			return A.R != B.R ? A.R < B.R : A.Q < B.Q;
		});

		for (const FHexCoord& Target : RegionCells)
		{
			const int32* TileIndexPtr = Map.CoordToTileIndex.Find(Target);
			if (!TileIndexPtr || Map.Tiles[*TileIndexPtr].Height != 0)
			{
				continue;
			}
			const int32 TargetD = HexMap::Distance(Target, Anchor);
			TMap<FHexCoord, int32> Dist;
			TArray<FHexCoord> Queue;
			for (const FHexCoord& C : OutContacts)
			{
				if (HexMap::Distance(C, Anchor) <= TargetD && !Dist.Contains(C))
				{
					Dist.Add(C, 0);
					Queue.Add(C);
				}
			}
			for (int32 Head = 0; Head < Queue.Num(); ++Head)
			{
				const FHexCoord Cur = Queue[Head];
				const int32 CurDist = Dist[Cur];
				for (int32 d = 0; d < 6; ++d)
				{
					const FHexCoord Next = HexMap::Neighbor(Cur, d);
					if (RegionSet.Contains(Next) && !Dist.Contains(Next) && HexMap::Distance(Next, Anchor) <= TargetD)
					{
						Dist.Add(Next, CurDist + 1);
						Queue.Add(Next);
					}
				}
			}
			const int32* TargetDistPtr = Dist.Find(Target);
			if (!TargetDistPtr)
			{
				continue;
			}
			const int32 Pc = *TargetDistPtr + 1;
			if (Pc > SurvivorCount || Dist.Num() < SurvivorCount)
			{
				continue;
			}
			FSpawnTargetCandidate Candidate;
			Candidate.Coord = Target;
			Candidate.D = TargetD;
			Candidate.PathCells = Pc;
			Candidate.SurvivorCount = SurvivorCount;
			OutAll.Add(Candidate);
		}

		if (OutAll.Num() == 0)
		{
			return false;
		}
		OutAll.Sort(SpawnTargetLess);
		for (const FSpawnTargetCandidate& C : OutAll)
		{
			if (C.PathCells == SurvivorCount)
			{
				OutPreferred.Add(C);
			}
		}
		if (OutPreferred.Num() == 0)
		{
			OutPreferred = OutAll;
		}
		OutPreferred.Sort(SpawnTargetLess);
		return true;
	}

	/** 从圣杯区接触格到 Target 的最短路（限制所有格 D<=Target 的 D）。 */
	bool BuildTargetPath(const TSet<FHexCoord>& RegionSet, const TArray<FHexCoord>& Contacts,
		const FHexCoord& Target, const FHexCoord& Anchor, TArray<FHexCoord>& OutPath)
	{
		OutPath.Reset();
		const int32 TargetD = HexMap::Distance(Target, Anchor);
		TMap<FHexCoord, int32> Dist;
		TMap<FHexCoord, FHexCoord> Parent;
		TArray<FHexCoord> Queue;
		for (const FHexCoord& C : Contacts)
		{
			if (HexMap::Distance(C, Anchor) <= TargetD && !Dist.Contains(C))
			{
				Dist.Add(C, 0);
				Parent.Add(C, C);
				Queue.Add(C);
			}
		}
		for (int32 Head = 0; Head < Queue.Num(); ++Head)
		{
			const FHexCoord Cur = Queue[Head];
			const int32 CurDist = Dist[Cur];
			for (int32 d = 0; d < 6; ++d)
			{
				const FHexCoord Next = HexMap::Neighbor(Cur, d);
				if (RegionSet.Contains(Next) && !Dist.Contains(Next) && HexMap::Distance(Next, Anchor) <= TargetD)
				{
					Dist.Add(Next, CurDist + 1);
					Parent.Add(Next, Cur);
					Queue.Add(Next);
				}
			}
		}
		if (!Dist.Contains(Target))
		{
			return false;
		}
		FHexCoord Cur = Target;
		while (true)
		{
			OutPath.Add(Cur);
			const FHexCoord* ParentPtr = Parent.Find(Cur);
			if (!ParentPtr || *ParentPtr == Cur)
			{
				break;
			}
			Cur = *ParentPtr;
		}
		return true;
	}

	/** 把短于 S 的触角补到 S；优先不接在出生格旁、D<目标D、D 大的格，出生格保持在远端。 */
	bool FillSkeleton(const TArray<FHexCoord>& RegionCells, const TArray<FHexCoord>& Path, const FHexCoord& Target,
		const FHexCoord& Anchor, int32 SurvivorCount, TArray<FHexCoord>& OutSkeleton)
	{
		struct FExtra
		{
			FHexCoord Coord;
			int32 D = 0;
			int32 Group = 0;
		};

		OutSkeleton = Path;
		if (OutSkeleton.Num() > SurvivorCount)
		{
			return false;
		}
		TSet<FHexCoord> SkeletonSet;
		for (const FHexCoord& C : Path)
		{
			SkeletonSet.Add(C);
		}
		const int32 TargetD = HexMap::Distance(Target, Anchor);
		TSet<FHexCoord> TargetAdj;
		for (int32 d = 0; d < 6; ++d)
		{
			TargetAdj.Add(HexMap::Neighbor(Target, d));
		}

		while (OutSkeleton.Num() < SurvivorCount)
		{
			TArray<FExtra> Candidates;
			for (const FHexCoord& C : RegionCells)
			{
				if (SkeletonSet.Contains(C))
				{
					continue;
				}
				bool bAdjacent = false;
				for (int32 d = 0; d < 6; ++d)
				{
					if (SkeletonSet.Contains(HexMap::Neighbor(C, d)))
					{
						bAdjacent = true;
						break;
					}
				}
				if (!bAdjacent)
				{
					continue;
				}
				const int32 D = HexMap::Distance(C, Anchor);
				if (D > TargetD)
				{
					continue;
				}
				const bool bAdjTarget = TargetAdj.Contains(C);
				const bool bStrict = D < TargetD;
				FExtra Extra;
				Extra.Coord = C;
				Extra.D = D;
				if (!bAdjTarget && bStrict)
				{
					Extra.Group = 0;
				}
				else if (!bAdjTarget && !bStrict)
				{
					Extra.Group = 1;
				}
				else if (bAdjTarget && bStrict)
				{
					Extra.Group = 2;
				}
				else
				{
					Extra.Group = 3;
				}
				Candidates.Add(Extra);
			}
			if (Candidates.Num() == 0)
			{
				return false;
			}
			Candidates.Sort([](const FExtra& A, const FExtra& B)
			{
				if (A.Group != B.Group)
				{
					return A.Group < B.Group;
				}
				if (A.D != B.D)
				{
					return A.D > B.D;
				}
				if (A.Coord.Q != B.Coord.Q)
				{
					return A.Coord.Q < B.Coord.Q;
				}
				return A.Coord.R < B.Coord.R;
			});
			const FHexCoord Chosen = Candidates[0].Coord;
			OutSkeleton.Add(Chosen);
			SkeletonSet.Add(Chosen);
		}
		return true;
	}

	/** 在候选列表里回溯找 7 个出生目标，保证两两距离 ≥ Threshold。 */
	bool SelectSpawnTargets(const TArray<TArray<FSpawnTargetCandidate>>& Lists, int32 Threshold,
		TArray<FSpawnTargetCandidate>& OutChoice)
	{
		TArray<int32> Order;
		for (int32 RegionId = 0; RegionId < 7; ++RegionId)
		{
			Order.Add(RegionId);
		}
		Order.Sort([&Lists](int32 A, int32 B)
		{
			const int32 NA = Lists[A].Num();
			const int32 NB = Lists[B].Num();
			if (NA != NB)
			{
				return NA < NB;
			}
			return A < B;
		});

		TArray<FSpawnTargetCandidate> Choice;
		Choice.SetNum(7);
		TArray<bool> bAssigned;
		bAssigned.Init(false, 7);
		int32 NodesVisited = 0;
		const int32 NodeCap = 500000;

		TFunction<bool(int32)> Dfs = [&](int32 Pos) -> bool
		{
			if (++NodesVisited > NodeCap)
			{
				return false;
			}
			if (Pos == Order.Num())
			{
				return true;
			}
			const int32 RegionId = Order[Pos];
			for (const FSpawnTargetCandidate& Candidate : Lists[RegionId])
			{
				bool bOk = true;
				for (int32 Other = 0; Other < 7; ++Other)
				{
					if (bAssigned[Other] && HexMap::Distance(Candidate.Coord, Choice[Other].Coord) < Threshold)
					{
						bOk = false;
						break;
					}
				}
				if (!bOk)
				{
					continue;
				}
				Choice[RegionId] = Candidate;
				bAssigned[RegionId] = true;
				if (Dfs(Pos + 1))
				{
					return true;
				}
				bAssigned[RegionId] = false;
			}
			return false;
		};

		if (!Dfs(0))
		{
			return false;
		}
		OutChoice = MoveTemp(Choice);
		return true;
	}

	bool TryChooseSpawnTargets(const TArray<TArray<FSpawnTargetCandidate>>& PreferredLists,
		const TArray<TArray<FSpawnTargetCandidate>>& AllLists, TArray<FSpawnTargetCandidate>& OutChoice, int32& OutSeparation)
	{
		if (SelectSpawnTargets(PreferredLists, 8, OutChoice))
		{
			OutSeparation = 8;
			return true;
		}
		if (SelectSpawnTargets(AllLists, 8, OutChoice))
		{
			OutSeparation = 8;
			return true;
		}
		if (SelectSpawnTargets(PreferredLists, 6, OutChoice))
		{
			OutSeparation = 6;
			return true;
		}
		if (SelectSpawnTargets(AllLists, 6, OutChoice))
		{
			OutSeparation = 6;
			return true;
		}
		return false;
	}

	/**
	 * 圣杯区居中：先从原点长圣杯区（30 格）；其余 7 区各取一个圣杯区边界格作种子，
	 * 同时向外长到各自固定格数（每区都与圣杯区相邻）。失败返回 false（调用方可换 RNG 重试）。
	 */
	bool BuildStarRegionLayout(FRandomStream& Rng, TArray<TArray<FHexCoord>>& OutRegionCells, TArray<TSet<FHexCoord>>& OutRegionSets)
	{
		OutRegionCells.Reset();
		OutRegionCells.SetNum(8);
		OutRegionSets.Reset();
		OutRegionSets.SetNum(8);

		TSet<FHexCoord> EmptySet;
		TArray<FHexCoord> GrailCells;
		if (!GrowRegion(Rng, FHexCoord(0, 0), GRegionSpecs[GrailRegionId].Cells, EmptySet, GrailCells))
		{
			return false;
		}

		TSet<FHexCoord> Occupied;
		for (const FHexCoord& C : GrailCells)
		{
			Occupied.Add(C);
		}

		// 圣杯区的外侧边界格
		TSet<FHexCoord> BoundarySet;
		for (const FHexCoord& C : GrailCells)
		{
			for (int32 d = 0; d < 6; ++d)
			{
				const FHexCoord Next = HexMap::Neighbor(C, d);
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
		if (Boundary.Num() < 7)
		{
			return false;
		}

		// 最远点采样取 7 个种子（都落在圣杯区边界上）
		TArray<FHexCoord> Seeds;
		Seeds.Add(Boundary[Rng.RandHelper(Boundary.Num())]);
		while (Seeds.Num() < 7)
		{
			int32 BestDist = -1;
			TArray<FHexCoord> Tied;
			for (const FHexCoord& C : Boundary)
			{
				bool bAlready = false;
				for (const FHexCoord& S : Seeds)
				{
					if (C == S)
					{
						bAlready = true;
						break;
					}
				}
				if (bAlready)
				{
					continue;
				}
				int32 MinDist = TNumericLimits<int32>::Max();
				for (const FHexCoord& S : Seeds)
				{
					MinDist = FMath::Min(MinDist, HexMap::Distance(C, S));
				}
				if (MinDist > BestDist)
				{
					BestDist = MinDist;
					Tied.Reset();
					Tied.Add(C);
				}
				else if (MinDist == BestDist)
				{
					Tied.Add(C);
				}
			}
			if (Tied.Num() == 0)
			{
				return false;
			}
			Seeds.Add(Tied[Rng.RandHelper(Tied.Num())]);
		}

		for (int32 i = 0; i < 7; ++i)
		{
			const int32 RegionId = GNonGrailOrder[i];
			OutRegionCells[RegionId].Add(Seeds[i]);
			OutRegionSets[RegionId].Add(Seeds[i]);
			Occupied.Add(Seeds[i]);
		}

		TArray<TArray<FHexCoord>> Frontiers;
		TArray<TSet<FHexCoord>> FrontierSeens;
		Frontiers.SetNum(8);
		FrontierSeens.SetNum(8);
		for (int32 i = 0; i < 7; ++i)
		{
			const int32 RegionId = GNonGrailOrder[i];
			for (int32 d = 0; d < 6; ++d)
			{
				const FHexCoord Next = HexMap::Neighbor(Seeds[i], d);
				if (!Occupied.Contains(Next) && !OutRegionSets[RegionId].Contains(Next) && !FrontierSeens[RegionId].Contains(Next))
				{
					FrontierSeens[RegionId].Add(Next);
					Frontiers[RegionId].Add(Next);
				}
			}
		}

		TArray<int32> Active;
		for (int32 i = 0; i < 7; ++i)
		{
			Active.Add(GNonGrailOrder[i]);
		}

		while (Active.Num() > 0)
		{
			ShuffleArray(Active, Rng);
			bool bProgress = false;
			for (int32 ActiveIndex = 0; ActiveIndex < Active.Num(); ++ActiveIndex)
			{
				const int32 RegionId = Active[ActiveIndex];
				const int32 Quota = GRegionSpecs[RegionId].Cells;
				if (OutRegionCells[RegionId].Num() >= Quota)
				{
					continue;
				}

				// 去掉被别的区拿走的边界格
				TArray<FHexCoord> ValidFrontier;
				TSet<FHexCoord> ValidSeen;
				for (const FHexCoord& C : Frontiers[RegionId])
				{
					if (!Occupied.Contains(C) && !OutRegionSets[RegionId].Contains(C))
					{
						ValidFrontier.Add(C);
						ValidSeen.Add(C);
					}
				}
				Frontiers[RegionId] = MoveTemp(ValidFrontier);
				FrontierSeens[RegionId] = MoveTemp(ValidSeen);
				if (Frontiers[RegionId].Num() == 0)
				{
					continue;
				}

				int32 BestScore = -1;
				TArray<int32> BestIndices;
				for (int32 i = 0; i < Frontiers[RegionId].Num(); ++i)
				{
					int32 Score = 0;
					for (int32 d = 0; d < 6; ++d)
					{
						if (OutRegionSets[RegionId].Contains(HexMap::Neighbor(Frontiers[RegionId][i], d)))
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
				const FHexCoord Chosen = Frontiers[RegionId][Pick];
				Frontiers[RegionId].RemoveAt(Pick);
				FrontierSeens[RegionId].Remove(Chosen);
				OutRegionCells[RegionId].Add(Chosen);
				OutRegionSets[RegionId].Add(Chosen);
				Occupied.Add(Chosen);
				bProgress = true;
				for (int32 d = 0; d < 6; ++d)
				{
					const FHexCoord Next = HexMap::Neighbor(Chosen, d);
					if (!Occupied.Contains(Next) && !OutRegionSets[RegionId].Contains(Next) && !FrontierSeens[RegionId].Contains(Next))
					{
						FrontierSeens[RegionId].Add(Next);
						Frontiers[RegionId].Add(Next);
					}
				}
			}

			if (!bProgress)
			{
				return false;
			}
			TArray<int32> NewActive;
			for (int32 ActiveIndex = 0; ActiveIndex < Active.Num(); ++ActiveIndex)
			{
				const int32 RegionId = Active[ActiveIndex];
				if (OutRegionCells[RegionId].Num() < GRegionSpecs[RegionId].Cells)
				{
					NewActive.Add(RegionId);
				}
			}
			Active = MoveTemp(NewActive);
		}

		for (const FHexCoord& C : GrailCells)
		{
			OutRegionCells[GrailRegionId].Add(C);
			OutRegionSets[GrailRegionId].Add(C);
		}
		for (int32 RegionId = 0; RegionId < 8; ++RegionId)
		{
			if (OutRegionCells[RegionId].Num() != GRegionSpecs[RegionId].Cells)
			{
				return false;
			}
		}
		for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
		{
			bool bTouchesGrail = false;
			for (const FHexCoord& C : OutRegionCells[RegionId])
			{
				for (int32 d = 0; d < 6; ++d)
				{
					if (OutRegionSets[GrailRegionId].Contains(HexMap::Neighbor(C, d)))
					{
						bTouchesGrail = true;
						break;
					}
				}
				if (bTouchesGrail)
				{
					break;
				}
			}
			if (!bTouchesGrail)
			{
				return false;
			}
		}
		return true;
	}

	/** 所有未毁格都必须与圣杯区连通（v0.3 起的强不变量）。 */
	bool AllUndestroyedConnected(const FHexMapGenResult& Result, const TArray<bool>& Destroyed,
		const TArray<TArray<int32>>& RegionTileIndices, int32 TotalDestroyed)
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
		int32 VisitedCount = 0;
		while (Stack.Num() > 0)
		{
			const int32 Current = Stack.Pop();
			++VisitedCount;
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
		return VisitedCount == TileCount - TotalDestroyed;
	}

	/** 计划内每个回合×每区是否都取满了表定数量（用于毁灭子流 salt 兜底）。 */
	bool IsDestructionPlanComplete(const FHexMapGenResult& Result, int32 PlannedRounds)
	{
		TArray<int32> Expected;
		Expected.Init(0, 7);
		for (int32 SpecIndex = 0; SpecIndex < DestructionSpecCount; ++SpecIndex)
		{
			const FDestructionSpec& Spec = GDestructionSpecs[SpecIndex];
			if (Spec.Round > PlannedRounds)
			{
				continue;
			}
			for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
			{
				Expected[RegionId] += Spec.Cells[RegionId];
			}
		}
		TArray<int32> Actual;
		Actual.Init(0, 7);
		for (const FHexDestructionRound& RoundPlan : Result.Destruction.Rounds)
		{
			for (const FHexRegionDestruction& RegionPlan : RoundPlan.RegionDestructions)
			{
				if (RegionPlan.RegionId >= 0 && RegionPlan.RegionId < GrailRegionId)
				{
					Actual[RegionPlan.RegionId] += RegionPlan.Cells.Num();
				}
			}
		}
		for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
		{
			if (Actual[RegionId] != Expected[RegionId])
			{
				return false;
			}
		}
		return true;
	}

	/**
	 * 毁灭计划（规则 §2.8 20:40 修订）：
	 *   R4–R14 每回合×每区配额；骨架格永不毁；按 D=到圣杯格距离降序、E=外露度降序、
	 *   同分随机取格；每取一格检查所有未毁格仍连通圣杯区，不满足则撤销并永久跳过该格。
	 *   bEnableGrailPush 不影响本表；bEnableCellDestruction=false 时无计划。
	 */
	void GenerateDestructionPlan(FHexMapGenResult& Result, FRandomStream& Rng, const TArray<bool>& IsSurvivor,
		const TArray<TArray<int32>>& RegionTileIndices, int32 PlannedRounds)
	{
		const FHexMapGenOptions& Opts = Result.Options;
		if (!Opts.bEnableCellDestruction)
		{
			return;
		}

		const int32 TileCount = Result.Tiles.Num();
		TArray<bool> Destroyed;
		Destroyed.Init(false, TileCount);
		TArray<int32> DestroyedCount;
		DestroyedCount.Init(0, 8);
		int32 TotalDestroyed = 0;

		TArray<TArray<int32>> Pools;
		Pools.SetNum(8);
		for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
		{
			for (int32 Index : RegionTileIndices[RegionId])
			{
				if (!IsSurvivor[Index])
				{
					Pools[RegionId].Add(Index);
				}
			}
		}

		const FHexCoord Anchor = Result.HasGrailTile() ? Result.GetGrailCoord() : Result.Regions[GrailRegionId].Center;

		for (int32 SpecIndex = 0; SpecIndex < DestructionSpecCount; ++SpecIndex)
		{
			const FDestructionSpec& Spec = GDestructionSpecs[SpecIndex];
			if (Spec.Round > PlannedRounds)
			{
				continue;
			}

			FHexDestructionRound RoundPlan;
			RoundPlan.Round = Spec.Round;

			for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
			{
				const int32 RemainingQuota = Result.Regions[RegionId].DestroyQuota - DestroyedCount[RegionId];
				if (RemainingQuota <= 0)
				{
					continue;
				}
				const int32 Want = FMath::Min(Spec.Cells[RegionId], RemainingQuota);
				TArray<int32>& Pool = Pools[RegionId];

				FHexRegionDestruction RegionPlan;
				RegionPlan.RegionId = RegionId;
				for (int32 n = 0; n < Want; ++n)
				{
					bool bPicked = false;
					while (Pool.Num() > 0)
					{
						int32 BestD = -1;
						int32 BestE = -1;
						TArray<int32> BestIndices;
						for (int32 pi = 0; pi < Pool.Num(); ++pi)
						{
							const int32 Index = Pool[pi];
							const FHexTile& Tile = Result.Tiles[Index];
							const int32 D = HexMap::Distance(Tile.Coord, Anchor);
							int32 E = 0;
							for (int32 d = 0; d < 6; ++d)
							{
								const int32* NextPtr = Result.CoordToTileIndex.Find(HexMap::Neighbor(Tile.Coord, d));
								if (!NextPtr || Destroyed[*NextPtr] || Result.Tiles[*NextPtr].RegionId != RegionId)
								{
									++E;
								}
							}
							if (D > BestD || (D == BestD && E > BestE))
							{
								BestD = D;
								BestE = E;
								BestIndices.Reset();
								BestIndices.Add(pi);
							}
							else if (D == BestD && E == BestE)
							{
								BestIndices.Add(pi);
							}
						}
						if (BestIndices.Num() == 0)
						{
							break;
						}

						const int32 Pick = BestIndices[Rng.RandHelper(BestIndices.Num())];
						const int32 ChosenIndex = Pool[Pick];
						Pool.RemoveAt(Pick); // 保持池顺序（与参考实现/规则重选一致）

						Destroyed[ChosenIndex] = true;
						if (AllUndestroyedConnected(Result, Destroyed, RegionTileIndices, TotalDestroyed + 1))
						{
							++TotalDestroyed;
							++DestroyedCount[RegionId];
							RegionPlan.Cells.Add(Result.Tiles[ChosenIndex].Coord);
							bPicked = true;
							break;
						}
						Destroyed[ChosenIndex] = false;
						// 该格本局不再进入可毁池（已从 Pool 移除）
					}
					if (!bPicked)
					{
						break;
					}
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

	FRandomStream HeightRng(MakeStreamSeed(Seed, 2));
	FRandomStream TileRng(MakeStreamSeed(Seed, 3));
	FRandomStream AirdropRng(MakeStreamSeed(Seed, 5));
	FRandomStream EliteRng(MakeStreamSeed(Seed, 6));

	// ------------------------------------------------------------------
	// 1. 区域：圣杯区居中，其余 7 区各自从圣杯区边界长出（每区都与圣杯区相邻）
	// ------------------------------------------------------------------
	TArray<TArray<FHexCoord>> RegionCoordCells;
	TArray<TSet<FHexCoord>> RegionCoordSets;
	bool bLayoutOk = false;
	for (int32 Attempt = 0; Attempt < 16 && !bLayoutOk; ++Attempt)
	{
		FRandomStream AttemptRng(MakeStreamSeed(Seed, 1 + Attempt * 1009));
		bLayoutOk = BuildStarRegionLayout(AttemptRng, RegionCoordCells, RegionCoordSets);
	}
	if (!bLayoutOk)
	{
		return Result;
	}

	// ------------------------------------------------------------------
	// 2. 建立 Tiles（按 R 再 Q 排序）与 Regions
	// ------------------------------------------------------------------
	TArray<FHexCoord> AllCoords;
	AllCoords.Reserve(1000);
	for (int32 RegionId = 0; RegionId < 8; ++RegionId)
	{
		for (const FHexCoord& C : RegionCoordCells[RegionId])
		{
			AllCoords.Add(C);
		}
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
		Region.DestroyQuota = (RegionId == GrailRegionId) ? 0 : (GRegionSpecs[RegionId].Cells * 90) / 100;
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
	// 5. 最终 10% 连通骨架：每区从圣杯区边界向该区外侧 h0 远点的一条触角
	// ------------------------------------------------------------------
	TArray<int32> SurvivorCount;
	SurvivorCount.SetNum(8);
	for (int32 RegionId = 0; RegionId < 8; ++RegionId)
	{
		SurvivorCount[RegionId] = Result.Regions[RegionId].Cells.Num() - Result.Regions[RegionId].DestroyQuota;
	}
	TSet<FHexCoord> SurvivorCoords;
	for (const FHexCoord& C : Result.Regions[GrailRegionId].Cells)
	{
		SurvivorCoords.Add(C);
	}

	const FHexCoord SpawnAnchor = Result.HasGrailTile()
		? Result.GetGrailCoord()
		: Result.Regions[GrailRegionId].Cells[0];

	TArray<TArray<FSpawnTargetCandidate>> AllTargets;
	TArray<TArray<FSpawnTargetCandidate>> PreferredTargets;
	TArray<TArray<FHexCoord>> ContactsByRegion;
	AllTargets.SetNum(7);
	PreferredTargets.SetNum(7);
	ContactsByRegion.SetNum(7);
	for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
	{
		if (!BuildSpawnTargetCandidates(Result, RegionId, RegionCoordSets[GrailRegionId], SpawnAnchor,
			RegionCoordSets[RegionId], SurvivorCount[RegionId], ContactsByRegion[RegionId],
			AllTargets[RegionId], PreferredTargets[RegionId]))
		{
			return Result;
		}
	}
	TArray<FSpawnTargetCandidate> SpawnTargets;
	int32 SpawnSeparation = 0;
	if (!TryChooseSpawnTargets(PreferredTargets, AllTargets, SpawnTargets, SpawnSeparation))
	{
		return Result;
	}

	for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
	{
		const FSpawnTargetCandidate& Target = SpawnTargets[RegionId];
		TArray<FHexCoord> Path;
		if (!BuildTargetPath(RegionCoordSets[RegionId], ContactsByRegion[RegionId], Target.Coord, SpawnAnchor, Path))
		{
			return Result;
		}
		if (Path.Num() != Target.PathCells)
		{
			return Result;
		}
		TArray<FHexCoord> Skeleton;
		if (!FillSkeleton(Result.Regions[RegionId].Cells, Path, Target.Coord, SpawnAnchor, SurvivorCount[RegionId], Skeleton))
		{
			return Result;
		}
		if (Skeleton.Num() != SurvivorCount[RegionId])
		{
			return Result;
		}
		for (const FHexCoord& C : Skeleton)
		{
			SurvivorCoords.Add(C);
		}
	}

	TArray<bool> IsSurvivor;
	IsSurvivor.Init(false, TileCount);
	for (int32 i = 0; i < TileCount; ++i)
	{
		if (SurvivorCoords.Contains(Result.Tiles[i].Coord))
		{
			IsSurvivor[i] = true;
		}
	}

	// ------------------------------------------------------------------
	// 6. 出生候选格：每非圣杯区各 1 个，固定为对应骨架触角的远端 h0
	// ------------------------------------------------------------------
	Result.SpawnCandidates.Reserve(7);
	for (int32 RegionId = 0; RegionId < GrailRegionId; ++RegionId)
	{
		const FHexCoord Target = SpawnTargets[RegionId].Coord;
		const int32* IndexPtr = Result.CoordToTileIndex.Find(Target);
		if (!IndexPtr)
		{
			return Result;
		}
		Result.Tiles[*IndexPtr].bIsSpawnCandidate = true;
		Result.SpawnCandidates.Add(Target);
		Result.Regions[RegionId].Center = Target;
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
	// 7. 精英怪候选格预选（从骨架里取；这些格永久不进转化/毁灭）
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
						if (Tile.RegionId == GrailRegionId || !IsSurvivor[i] || Tile.bIsSpawnCandidate
							|| IsEliteReserved[i] || Tile.Kind != EHexTileKind::Normal)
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
	// 8. 初始资源格 / 事件格（内容表 §7 分区精确数）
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
	// 9. 毁灭计划；10. 空投计划
	// ------------------------------------------------------------------
	if (Opts.bEnableCellDestruction)
	{
		bool bPlanComplete = false;
		for (int32 Attempt = 0; Attempt < 32; ++Attempt)
		{
			Result.Destruction = FHexDestructionSchedule();
			FRandomStream AttemptDestroyRng(MakeStreamSeed(Seed, 4 + Attempt * 1009));
			GenerateDestructionPlan(Result, AttemptDestroyRng, IsSurvivor, RegionTileIndices, PlannedRounds);
			if (IsDestructionPlanComplete(Result, PlannedRounds))
			{
				bPlanComplete = true;
				break;
			}
		}
		if (!bPlanComplete)
		{
			return Result;
		}
	}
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

TArray<FHexCoord> FHexMapGenResult::GetSurvivingTiles() const
{
	TArray<FHexCoord> Out;
	TSet<FHexCoord> DestroyedCoords;
	for (const FHexDestructionRound& RoundPlan : Destruction.Rounds)
	{
		for (const FHexRegionDestruction& RegionPlan : RoundPlan.RegionDestructions)
		{
			for (const FHexCoord& C : RegionPlan.Cells)
			{
				DestroyedCoords.Add(C);
			}
		}
	}
	Out.Reserve(Tiles.Num());
	for (const FHexTile& Tile : Tiles)
	{
		if (!DestroyedCoords.Contains(Tile.Coord))
		{
			Out.Add(Tile.Coord);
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
