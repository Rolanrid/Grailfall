#pragma once

#include "CoreMinimal.h"
#include "HexGrid.h"

// ============================================================================
// HexBrawl 地图数据模型（纯数据，无视图依赖）
// v0.2：对齐 规则细则 v0.1 §2.1/§2.7/§2.8/§2.9 与 内容表 v0.1 §7/§8/§9。
// 坐标复用 HexGrid.h 的 FHexCoord（尖顶 pointy-top，轴向 q/r）。
// ============================================================================

/** 区域类型（8 类，固定）。RegionId 与枚举数值一一对应：0 市中心 … 7 圣杯区。 */
enum class EHexRegionType : uint8
{
	City,      // 市中心
	Shopping,  // 商业街
	Campus,    // 校园
	Park,      // 中央公园
	Harbor,    // 港区
	OldTown,   // 旧城区
	Metro,     // 地铁枢纽
	Grail      // 圣杯区
};

/** 格子类型（HighResource 追加在末尾，保持旧数值兼容）。 */
enum class EHexTileKind : uint8
{
	Normal,        // 普通格
	Resource,      // 普通资源格（+3 魔力）
	Event,         // 事件格（触发前只公开类型）
	Grail,         // 圣杯所在格（圣杯区内 1 格）
	HighResource   // 高级资源格（+8 魔力；空投与 R13 靠近转化产生）
};

/**
 * 公开的事件类型。只定义「类型标签」，具体事件 ID/选项/内容由内容表定义。
 * 注：EliteMonster / AdvancedResource 是旧版遗留值，v0.2 生成器不再写入，
 * 保留枚举值仅为旧代码编译兼容（空投不是事件，见 规则细则 §2.7）。
 */
enum class EHexEventType : uint8
{
	None,
	Opportunity,      // 机遇
	Calamity,         // 灾厄
	Mystery,          // 神秘
	EliteMonster,     // [legacy] 不再使用
	AdvancedResource  // [legacy] 不再使用
};

/** 空投回合类型（按内容表 §8.1：普通资源 / 精英 / 高级资源）。 */
enum class EHexAirdropKind : uint8
{
	None,
	NormalResource,   // 该回合只做普通资源格 + 事件格
	EliteMonster,     // 该回合出精英怪（+ 事件格）
	AdvancedResource  // 该回合出高级资源格（+ 事件格）
};

namespace HexMap
{
	/** 六邻方向（与 AHexGrid::GetNeighbors 一致）：+q、+q-r、-r、-q、-q+r、+r。 */
	inline FHexCoord Neighbor(const FHexCoord& Coord, int32 Direction)
	{
		static const FIntPoint Dirs[6] = {
			FIntPoint(1, 0), FIntPoint(1, -1), FIntPoint(0, -1),
			FIntPoint(-1, 0), FIntPoint(-1, 1), FIntPoint(0, 1)
		};
		const FIntPoint& D = Dirs[((Direction % 6) + 6) % 6];
		return FHexCoord(Coord.Q + D.X, Coord.R + D.Y);
	}

	/** 两个轴向坐标的六角距离（步数）。 */
	inline int32 Distance(const FHexCoord& A, const FHexCoord& B)
	{
		const int32 DQ = A.Q - B.Q;
		const int32 DR = A.R - B.R;
		return (FMath::Abs(DQ) + FMath::Abs(DR) + FMath::Abs(DQ + DR)) / 2;
	}

	/** 到原点的六角距离。 */
	inline int32 Length(const FHexCoord& Coord)
	{
		return Distance(Coord, FHexCoord(0, 0));
	}
}

/**
 * 地图生成参数。
 * 地图规模、区域类型/格数、高度比例、初始资源/事件数、毁灭/空投节拍都由
 * 规则细则与内容表固定（见 Doc/地图设计.md 的固定表），不再随机或自由配置。
 * 这里只保留会影响「生成什么数据」的机制开关与计划窗口。
 */
struct FHexMapGenOptions
{
	// ---- 机制开关（语义对齐 规则细则 §9.1 中会影响地图数据的部分）----
	bool bEnableCellDestruction = true;   // false: 无毁灭计划/预告（R4–R14 整表不生成）
	bool bEnableGrail = true;             // false: 无圣杯格；无 R13 靠近转化；毁灭表仍照常（R4–R14）
	bool bEnableGrailPush = true;         // false: 只关 R13 靠近 helper/空投静态预留；不影响 R4–R14 毁灭表
	bool bEnableAirdrop = true;           // false: 无精英怪、无空投格型转化
	bool bEnableAirdropMonsters = true;   // false: 只关精英怪（仍做空投格型转化）
	bool bEnableAirdropCellMarking = true;// false: 只关空投格型转化（仍出精英怪）
	bool bEnableTerrainHeight = true;     // false: 生成时全部高度为 0（平地图/调试；规则按 h0 处理）

	// ---- 计划窗口 ----
	int32 PlannedRounds = 30;             // 计划覆盖回合数（毁灭表固定 R4–R14，空投表到 R29）
	int32 GrailApproachRound = 13;        // R13 靠近转化发生的回合（影响 helper 与空投模拟）

	// 新毁灭表（规则 §2.8 v0.4）：R4–R14 每回合×每区，R14 末每非圣杯区保留 10%（DestroyQuota=90%）。
	// 已移除的旧参数：TargetTileCount / MinTileCount / MaxTileCount / RegionCount /
	// GrailRegionSize / ResourceFraction / EventFraction / HarborResourceBias /
	// OldTownEventBias / DestroyFraction 系列 / AirdropFirstRound / AirdropInterval /
	// EliteSpawnCandidateCount / AirdropResourceConvertChance / AirdropEventConvertChance /
	// bEnableDestruction / bEnableEvents / bEnableResources / PressureCellsPerRegion 等。
	// 原因：规则/内容表已固定 8 区 1000 格、固定节拍与固定数量；旧随机参数不再合法。
};

/** 一个六角格的全部地图数据。 */
struct FHexTile
{
	FHexCoord Coord;
	int32 RegionId = INDEX_NONE;
	EHexTileKind Kind = EHexTileKind::Normal;
	EHexEventType EventType = EHexEventType::None; // 仅事件格有效
	int32 Height = 0;                              // 地形高度等级 0/1/2
	bool bIsSpawnCandidate = false;                // 御主出生候选格（每非圣杯区 1 个，共 7 个；必须在该区 10% 骨架触角远端、h0；永不毁灭、非资源/事件）
};

/** 一个连通区域（一片六边形格）。 */
struct FHexRegion
{
	int32 RegionId = INDEX_NONE;
	EHexRegionType Type = EHexRegionType::City;
	FHexCoord Center;            // 供旧代码兼容：非圣杯区=该区出生候选格；圣杯区=圣杯格（无圣杯格时有值）
	int32 DestroyQuota = 0;      // 整局累计可毁数 floor(原格数×90%)；圣杯区 0（R14 末留 10%）
	TArray<FHexCoord> Cells;     // 区域内所有格（按全局格序排序）
};

/** 某一回合里，单个区域要被毁灭的格子。 */
struct FHexRegionDestruction
{
	int32 RegionId = INDEX_NONE;
	TArray<FHexCoord> Cells;
};

/** 某一回合的毁灭计划（按区域分组）。 */
struct FHexDestructionRound
{
	int32 Round = 0;
	TArray<FHexRegionDestruction> RegionDestructions;

	/** 该回合所有被毁格（扁平列表）。 */
	TArray<FHexCoord> GetAllCells() const;
	/** 查某区域在该回合的计划，没有则返回 nullptr。 */
	const FHexRegionDestruction* FindRegionDestruction(int32 RegionId) const;
};

/** 毁灭计划总表：Rounds 按回合升序，只包含规则表里实际有毁灭的回合（含压迫额外回合）。 */
struct FHexDestructionSchedule
{
	TArray<FHexDestructionRound> Rounds;
};

/** 一次空投（回合开始执行）。 */
struct FHexAirdropEvent
{
	int32 Round = 0;
	EHexAirdropKind Kind = EHexAirdropKind::None;
	EHexEventType EventType = EHexEventType::None; // [legacy] 恒为 None；空投不是事件

	// 精英怪（按内容表 §8.1 的数量在生成时预选好格子；运行时可从候选里用/再随机）
	int32 EliteNormalCount = 0;
	int32 EliteStrongCount = 0;
	TArray<FHexCoord> EliteNormalSpawnCoords;
	TArray<FHexCoord> EliteStrongSpawnCoords;
	TArray<FHexCoord> SpawnCoords; // 旧字段兼容：普通精英 + 强化精英的全部候选格

	// 本回合实际新增的格（数量不足时少于内容表目标）
	int32 NewResourceCount = 0;
	int32 NewHighResourceCount = 0;
	int32 NewEventCount = 0;
};

/** 一个格子的格型变化（空投计划里使用）。 */
struct FHexTileKindChange
{
	FHexCoord Coord;
	EHexTileKind NewKind = EHexTileKind::Normal;
	EHexEventType NewEventType = EHexEventType::None;
};

/** 某一回合的空投信息 + 该回合发生的格型变化。 */
struct FHexAirdropRound
{
	int32 Round = 0;
	bool bHasAirdrop = false; // 该回合按规则有空投且至少一个分量开启
	FHexAirdropEvent Event;
	TArray<FHexTileKindChange> TileChanges;
};

/** 空投计划总表：bEnableAirdrop=true 时 Rounds 覆盖回合 1..PlannedRounds，每回合一项。 */
struct FHexAirdropSchedule
{
	TArray<FHexAirdropRound> Rounds;
};

/** 枚举 → 中文显示名（HUD/日志用）。 */
namespace HexMapText
{
	const TCHAR* RegionTypeName(EHexRegionType Type);
	const TCHAR* TileKindName(EHexTileKind Kind);
	const TCHAR* EventTypeName(EHexEventType Type);
	const TCHAR* AirdropKindName(EHexAirdropKind Kind);
}
