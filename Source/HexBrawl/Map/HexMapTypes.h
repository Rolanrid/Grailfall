#pragma once

#include "CoreMinimal.h"
#include "HexGrid.h"

// ============================================================================
// HexBrawl 地图数据模型（纯数据，无视图依赖）
// 坐标复用 HexGrid.h 的 FHexCoord（尖顶 pointy-top，轴向 q/r）。
// ============================================================================

/** 区域类型（8 类）。 */
enum class EHexRegionType : uint8
{
	City,      // 市中心：单位最大移动格数 +1
	Shopping,  // 商业街：商店刷新折扣
	Campus,    // 校园：经验加成
	Park,      // 公园：回复 / 视野
	Harbor,    // 港区：资源格更多
	OldTown,   // 旧城区：事件格更多
	Metro,     // 地铁枢纽：移动
	Grail      // 圣杯区：永不毁灭，约 30 格
};

/** 格子类型。 */
enum class EHexTileKind : uint8
{
	Normal,    // 普通格
	Resource,  // 资源格：踩进去增加魔力
	Event,     // 事件格：触发前只公开类型
	Grail      // 圣杯所在格（在圣杯区内，全图 1 格）
};

/**
 * 公开的事件类型。这里只定义「类型标签」，具体内容（选项/奖励/效果）
 * 由内容表定义，不在地图模块内。
 */
enum class EHexEventType : uint8
{
	None,             // 非事件
	Opportunity,      // 机遇
	Calamity,         // 灾厄
	Mystery,          // 神秘
	EliteMonster,     // 空投：精英怪
	AdvancedResource  // 空投：高级资源
};

/** 空投事件的种类（精英怪 / 高级资源交替出现）。 */
enum class EHexAirdropKind : uint8
{
	EliteMonster,     // 精英怪
	AdvancedResource  // 高级资源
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

	/**
	 * 把格子按绕原点的 60° 扇区分类（0..5，从 +Q 方向起逆时针）。
	 * 纯整数判断，保证跨平台可复现；扇区边界线归入逆时针一侧的扇区。
	 */
	inline int32 Sector(const FHexCoord& Coord)
	{
		const int32 Q = Coord.Q;
		const int32 R = Coord.R;
		const int32 S = Q + R;
		if (Q > 0 && R > 0) return 0;
		if (Q < 0 && R > 0 && S > 0) return 1;
		if (Q < 0 && R > 0 && S < 0) return 2;
		if (Q < 0 && R < 0) return 3;
		if (Q > 0 && R < 0 && S < 0) return 4;
		if (Q > 0 && R < 0 && S > 0) return 5;
		// 六条扇区边界射线
		if (R == 0 && Q > 0) return 0;
		if (Q == 0 && R > 0) return 1;
		if (Q < 0 && S == 0) return 2;
		if (R == 0 && Q < 0) return 3;
		if (Q == 0 && R < 0) return 4;
		if (Q > 0 && S == 0) return 5;
		return 0; // 原点
	}
}

/** 地图生成参数（机制开关 + 数值参数）。所有随机都来自 seed 派生的 FRandomStream。 */
struct FHexMapGenOptions
{
	// ---- 外形与规模 ----
	int32 TargetTileCount = 1000;   // 目标格数（会被夹到 [MinTileCount, MaxTileCount]）
	int32 MinTileCount = 900;       // 允许下限
	int32 MaxTileCount = 1100;      // 允许上限

	// ---- 区域 ----
	int32 RegionCount = 10;         // 区域数，内部夹到 [9, 12]
	int32 GrailRegionSize = 30;     // 圣杯区格数（约 30）

	// ---- 地形高度（0/1/2）----
	int32 HighTerrainBlobCount = 4;
	int32 LowTerrainBlobCount = 5;
	int32 HighTerrainMinRadius = 2;
	int32 HighTerrainMaxRadius = 4;
	int32 LowTerrainMinRadius = 2;
	int32 LowTerrainMaxRadius = 4;

	// ---- 初始格型比例 ----
	float ResourceFraction = 0.05f;  // 资源格比例（0..1）
	float EventFraction = 0.05f;     // 事件格比例（0..1）
	float HarborResourceBias = 1.5f; // 港区资源格比例倍率
	float OldTownEventBias = 1.5f;   // 旧城区事件格比例倍率

	// ---- 机制开关 ----
	bool bEnableDestruction = true;   // 是否生成毁灭计划
	bool bEnableAirdrop = true;       // 是否生成空投计划与每回合格型转化
	bool bEnableEvents = true;        // 是否允许事件格 / 事件类型
	bool bEnableResources = true;     // 是否允许资源格
	bool bEnableGrail = true;         // 是否生成圣杯区与圣杯格
	bool bEnableTerrainHeight = true; // 是否生成高度（关闭时全为 0）

	// ---- 毁灭计划 ----
	int32 PlannedRounds = 20;                  // 计划覆盖的回合数（回合从 1 开始）
	int32 DestructionStartRound = 4;           // 从第几回合开始毁灭
	float DestructionFractionPerRound = 0.03f; // 每区每回合按「该区剩余可毁格」的比例抽
	int32 MinDestructionPerRegionPerRound = 1; // 每区每回合至少毁几格（可用格足够时）
	int32 MaxDestructionPerRegionPerRound = 6; // 每区每回合至多毁几格
	int32 MinRemainingTilesPerRegion = 2;      // 每区至少保留多少格（保证不会整区全毁）

	// ---- 空投计划与每回合格型转化 ----
	int32 AirdropFirstRound = 6;                 // 第一次空投回合
	int32 AirdropInterval = 4;                   // 每隔 N 回合空投一次
	bool bAirdropStartsElite = true;              // true=首次精英怪，之后交替；false 反之
	int32 EliteSpawnCandidateCount = 3;           // 精英怪候选格数量
	float AirdropResourceConvertChance = 0.002f;  // 每回合每个普通格变资源格的概率
	float AirdropEventConvertChance = 0.002f;     // 每回合每个普通格变事件格的概率
};

/** 一个六角格的全部地图数据。 */
struct FHexTile
{
	FHexCoord Coord;
	int32 RegionId = INDEX_NONE;
	EHexTileKind Kind = EHexTileKind::Normal;
	EHexEventType EventType = EHexEventType::None; // 仅事件格有效
	int32 Height = 0;                              // 地形高度等级 0/1/2
};

/** 一个连通区域（一片六边形格）。RegionId 等于它在结果 Regions 数组中的下标。 */
struct FHexRegion
{
	int32 RegionId = INDEX_NONE;
	EHexRegionType Type = EHexRegionType::City;
	FHexCoord Center;            // 生长种子格（圣杯区即圣杯格坐标）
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

/** 毁灭计划总表：Rounds 按回合升序，每回合一项（即使该回合没有格子可毁也有一项）。 */
struct FHexDestructionSchedule
{
	TArray<FHexDestructionRound> Rounds;
};

/** 一次空投事件。 */
struct FHexAirdropEvent
{
	int32 Round = 0;
	EHexAirdropKind Kind = EHexAirdropKind::EliteMonster;
	EHexEventType EventType = EHexEventType::None; // EliteMonster 或 AdvancedResource
	TArray<FHexCoord> SpawnCoords; // 精英怪：候选刷新格（若干）；高级资源：资源所在格（1 格）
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
	bool bHasAirdrop = false;
	FHexAirdropEvent Event;
	TArray<FHexTileKindChange> TileChanges;
};

/** 空投计划总表：Rounds 覆盖回合 1..PlannedRounds，每回合一项。 */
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
