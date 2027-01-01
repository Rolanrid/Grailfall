#pragma once

#include "CoreMinimal.h"
#include "HexMapTypes.h"

// ============================================================================
// HexBrawl 地图生成器 v0.4（纯数据 + 算法，不依赖视图代码）
//
// 对齐 规则细则 §2.1/§2.7/§2.8/§2.9（含 v0.4 出生/骨架修订）与 内容表 §7/§8/§9：
//   - 固定 8 区 1000 格（市中心160/商业街140/校园140/中央公园130/港区130/
//     旧城区140/地铁枢纽130/圣杯区30），区域类型固定。
//   - 高度按区域百分比精确分配；初始资源 64 / 事件 47（分区固定数）。
//   - 每区 1 个出生候选格（共 7，h0、非资源/事件、永不毁）；圣杯格 1 个（h1、非资源/事件、永不毁）。
//   - 空投按内容表 §8.1 的回合表；毁灭按 规则细则 §2.8 的新表（R4–R14 每回合×每区）。
//   - 毁灭：R4–R14 逐回合×每区配额，R14 末每非圣杯区恰剩 10%，全部未毁格连成一个
//     连通到圣杯区的骨架（含出生候选/圣杯格/预留精英格）。
//   - 区域布局：圣杯区居中，其余 7 区各从圣杯区边界长出一个连通块（每区都与圣杯区相邻）。
//   - 骨架 v0.4：每区从圣杯区边界伸向该区外侧的一条 h0 远点触角；出生候选=触角远端，
//     7 个候选两两六角距离优先 ≥8（硬下限 6），避免出生点全挤在圣杯区附近。
//
// 用法：
//   FHexMapGenerator Gen;
//   FHexMapGenOptions Opts;
//   FHexMapGenResult Map = Gen.GenerateMap(20260101, Opts);
//
// 同 seed + 同 Opts 必然得到同一张图。
// ============================================================================

/** 一次完整生成的结果，同时承担所有查询入口。 */
struct FHexMapGenResult
{
	int32 Seed = 0;
	FHexMapGenOptions Options;

	TArray<FHexTile> Tiles;                         // 全部 1000 格（按 R 再 Q 排序的稳定顺序）
	TArray<FHexRegion> Regions;                     // 8 个区域，下标 == RegionId（0 市中心 … 7 圣杯区）
	TMap<FHexCoord, int32> CoordToTileIndex;        // 坐标 → Tiles 下标
	int32 GrailTileIndex = INDEX_NONE;              // 圣杯格下标（bEnableGrail=false 时 INDEX_NONE）
	TArray<FHexCoord> SpawnCandidates;              // 7 个御主出生候选格（按区域 0..6 各 1 个）
	FHexDestructionSchedule Destruction;            // 毁灭计划
	FHexAirdropSchedule Airdrop;                    // 空投计划

	// ---------- 基础查询 ----------
	int32 NumTiles() const { return Tiles.Num(); }
	int32 NumRegions() const { return Regions.Num(); }
	bool IsOnMap(const FHexCoord& Coord) const;

	/** 坐标 → Tiles 下标；不在图上返回 INDEX_NONE。 */
	int32 FindTileIndex(const FHexCoord& Coord) const;
	/** 坐标 → 格子指针；不在图上返回 nullptr。 */
	const FHexTile* FindTile(const FHexCoord& Coord) const;
	/** 拷出一份格子；不在图上返回 false。 */
	bool GetTile(const FHexCoord& Coord, FHexTile& OutTile) const;

	/** 六个邻格中在图上的一部分（与 AHexGrid::GetNeighbors 同样的六方向）。 */
	void GetNeighbors(const FHexCoord& Coord, TArray<FHexCoord>& OutNeighbors) const;
	void GetNeighbors(int32 TileIndex, TArray<FHexCoord>& OutNeighbors) const;

	/** 格型（不在图上按 Normal 返回）。 */
	EHexTileKind TileKind(const FHexCoord& Coord) const;
	/** 高度等级 0/1/2（不在图上按 0 返回）。 */
	int32 Height(const FHexCoord& Coord) const;
	/** 事件类型（非事件格 / 不在图上按 None 返回）。 */
	EHexEventType TileEventType(const FHexCoord& Coord) const;

	/** 坐标所在区域；不在图上返回 nullptr。 */
	const FHexRegion* FindRegion(const FHexCoord& Coord) const;
	/** 按编号取区域；无效返回 nullptr。 */
	const FHexRegion* FindRegionById(int32 RegionId) const;
	/** 区域内的格子列表（按编号）；无效时返回空数组引用。 */
	const TArray<FHexCoord>& GetRegionCells(int32 RegionId) const;
	/** 坐标所在区域的格子列表；不在图上返回空数组引用。 */
	const TArray<FHexCoord>& GetRegionCellsAt(const FHexCoord& Coord) const;

	/** 圣杯格坐标（未启用 / 不存在时返回 (0,0)，请配合 HasGrailTile 使用）。 */
	FHexCoord GetGrailCoord() const;
	bool HasGrailTile() const;
	const FHexTile* GetGrailTile() const;

	// ---------- 规则相关新增 ----------
	/** 7 个御主出生候选格（按区域 0..6 各 1 个；骨架触角远端 h0，两两距离优先 ≥8、至少 6）。 */
	const TArray<FHexCoord>& GetSpawnCandidates() const { return SpawnCandidates; }
	/** 坐标是否是出生候选格。 */
	bool IsSpawnCandidate(const FHexCoord& Coord) const;

	/**
	 * 执行完计划内全部毁灭回合后仍存活的格（默认含 R4–R14 后即最终 127 格连通骨架：
	 * 非圣杯 97 格 + 圣杯区 30 格）。bEnableCellDestruction=false 或 PlannedRounds<14 时更多。
	 */
	TArray<FHexCoord> GetSurvivingTiles() const;

	/**
	 * 圣杯格 1 环（六邻）中在图上、且不是圣杯格本身的坐标；用于 R13「靠近」转化的候选环。
	 * 顺序为六邻方向（+q、+q-r、-r、-q、-q+r、+r），最多 6 个。
	 */
	TArray<FHexCoord> GetGrailRingCoords() const;

	/**
	 * R13「靠近」转化 helper（静态版）：按生成计划的状态，返回应转为 HighResource 的环内格。
	 * 条件：bEnableGrail && bEnableGrailPush、圣杯格存在；环内、计划到 R12 为止仍为 Normal、
	 * 未被 R12 前毁灭、不是出生格、不是预留精英格、不是圣杯格。不含单位占用判定。
	 * 运行时若已发生资源/事件消耗（格变回普通），请用带 CurrentlyNormalCoords 的重载。
	 */
	TArray<FHexTileKindChange> BuildGrailApproachChanges() const;

	/**
	 * R13「靠近」转化 helper（运行时版）：由调用方给出「此刻仍是普通格」的坐标集合
	 * （比如运行时自己的格型表），helper 再叠加静态排除条件（环内/非出生/非预留精英/未被毁灭等）。
	 * 返回需要把 NewKind 改成 HighResource 的变化列表；单位占用由调用方先从集合里剔除。
	 */
	TArray<FHexTileKindChange> BuildGrailApproachChanges(const TArray<FHexCoord>& CurrentlyNormalCoords) const;

	// ---------- 毁灭计划查询 ----------
	/** 某一回合的完整毁灭计划；不存在（不在计划窗口内 / 该回合无毁灭）返回 nullptr。 */
	const FHexDestructionRound* FindDestructionRound(int32 Round) const;
	/** 某一回合要被毁灭的全部格子。 */
	TArray<FHexCoord> GetTilesDestroyedAtRound(int32 Round) const;
	/**
	 * 「提前预告」：站在第 CurrentRound 回合看，给 LeadRounds 回合后（默认下回合）
	 * 将要毁灭的格子。等价于 GetTilesDestroyedAtRound(CurrentRound + LeadRounds)。
	 */
	TArray<FHexCoord> GetDestructionPreview(int32 CurrentRound, int32 LeadRounds = 1) const;
	/** 截至第 Round 回合（含）已经被毁灭的全部格子。 */
	TArray<FHexCoord> GetDestroyedTilesUpToRound(int32 Round) const;
	/** 某格是否恰好在第 Round 回合被毁。 */
	bool IsTileDestroyedAtRound(const FHexCoord& Coord, int32 Round) const;
	/** 某格是否在第 Round 回合结束时（含）已经被毁。 */
	bool IsTileDestroyedByRound(const FHexCoord& Coord, int32 Round) const;

	// ---------- 空投计划查询 ----------
	const FHexAirdropRound* FindAirdropRound(int32 Round) const;
	bool HasAirdropAtRound(int32 Round) const;
	/** 取第 Round 回合的空投事件（仅空投回合成功）。 */
	bool GetAirdropEventAtRound(int32 Round, FHexAirdropEvent& OutEvent) const;
	/** 取回合区间 [FromRound, ToRound] 内的全部空投事件（bHasAirdrop=true 的回合）。 */
	TArray<FHexAirdropEvent> GetAirdropEventsInRange(int32 FromRound, int32 ToRound) const;
	/** 第 Round 回合因空投计划而改变格型的格子。 */
	TArray<FHexTileKindChange> GetAirdropTileChangesAtRound(int32 Round) const;
	/** 回合区间 [FromRound, ToRound] 内的全部格型变化。 */
	TArray<FHexTileKindChange> GetAirdropTileChangesInRange(int32 FromRound, int32 ToRound) const;

	/** 一行摘要（日志/测试用）。 */
	FString DescribeSummary() const;
};

/** 地图生成器。无状态，可反复调用。 */
class FHexMapGenerator
{
public:
	/**
	 * 生成整张地图（区域 / 高度 / 出生候选 / 圣杯格 / 初始格型 / 毁灭计划 / 空投计划）。
	 * @param Seed 随机种子；同 Seed + 同 Opts 结果完全一致。
	 * @param Opts 机制开关与计划窗口（固定数值表内置于生成器）。
	 */
	FHexMapGenResult GenerateMap(int32 Seed, const FHexMapGenOptions& Opts = FHexMapGenOptions()) const;
};
