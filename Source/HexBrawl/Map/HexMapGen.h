#pragma once

#include "CoreMinimal.h"
#include "HexMapTypes.h"

// ============================================================================
// HexBrawl 地图生成器（纯数据 + 算法，不依赖 UProceduralMesh / 任何视图代码）
//
// 用法：
//   FHexMapGenerator Gen;
//   FHexMapGenOptions Opts;
//   FHexMapGenResult Map = Gen.GenerateMap(20260101, Opts);
//   const FHexTile* Tile = Map.FindTile(FHexCoord(3, -2));
//
// 同 seed + 同 Opts 必然得到同一张图（所有随机都来自 seed 派生的
// FRandomStream；外形/扇区分类用纯整数，不依赖浮点三角函数的跨平台差异）。
// ============================================================================

/** 一次完整生成的结果，同时承担所有查询入口。 */
struct FHexMapGenResult
{
	int32 Seed = 0;
	FHexMapGenOptions Options;

	TArray<FHexTile> Tiles;                         // 全部格子（按 R 再 Q 排序后的稳定顺序）
	TArray<FHexRegion> Regions;                     // 区域；若启用圣杯区，Regions[0] 是圣杯区
	TMap<FHexCoord, int32> CoordToTileIndex;        // 坐标 → Tiles 下标
	int32 GrailTileIndex = INDEX_NONE;              // 圣杯格下标（未启用时 INDEX_NONE）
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

	// ---------- 毁灭计划查询 ----------
	/** 某一回合的完整毁灭计划；不存在（不在计划窗口内）返回 nullptr。 */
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
	/** 取回合区间 [FromRound, ToRound] 内的全部空投事件。 */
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
	 * 生成整张地图（外形 / 区域 / 高度 / 格型 / 毁灭计划 / 空投计划）。
	 * @param Seed 随机种子；同 Seed + 同 Opts 结果完全一致。
	 * @param Opts 机制开关与数值参数。
	 */
	FHexMapGenResult GenerateMap(int32 Seed, const FHexMapGenOptions& Opts = FHexMapGenOptions()) const;
};
