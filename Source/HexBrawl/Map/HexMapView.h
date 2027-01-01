#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HexMapGen.h"
#include "HexMapView.generated.h"

class UProceduralMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;

/**
 * 千格地图视图：把 FHexMapGenResult 画成六角格。
 *
 * - 纯 C++ Actor，不建蓝图；不修改 AHexGrid / HexGameMode / PlayerController / HUD。
 * - 格子按颜色分组，每组一个 ProceduralMeshComponent section + 一个 MID（不按格分组件/MID）。
 * - 高度用 Z 偏移表现：顶面 Z = Height * 15cm（没有侧壁）。
 * - 悬停高亮是单独的 UProceduralMeshComponent，抬高 6cm 防 z-fight。
 * - TileToWorld 与 AHexGrid::TileToWorld 完全一致（Z=0）；六角半径 100cm（邻格中心距
 *   100*√3 cm）。顶面顶点半径取 0.93×100cm（与 AHexGrid 的松缝一致），便于看清格界。
 */
UCLASS()
class HEXBRAWL_API AHexMapView : public AActor
{
	GENERATED_BODY()

public:
	AHexMapView();

	/** 六角半径（cm，尖顶到中心 / 平边到中心），与 AHexGrid 的 HexRadius=100 一致。 */
	static constexpr float TileRadiusCM = 100.f;
	/** 每个高度等级抬升的 Z（cm）。 */
	static constexpr float HeightStepCM = 15.f;
	/** 顶面顶点半径相对六角半径的缩放（0.93，与 AHexGrid 的松缝一致）。 */
	static constexpr float TileFaceScale = 0.93f;

	// ---------- 构建 ----------
	/** 按地图数据清空并重建整张视图（一次性生成全部格）。 */
	void BuildFromMap(const FHexMapGenResult& Map);

	// ---------- 运行时改色 ----------
	/**
	 * 改某格的格型颜色。返回 false = 尚未 BuildFromMap，或坐标不在图上。
	 * 若该格当前处于 Destroyed 状态，只记录 Kind，等 SetTileDestroyed(false) 后才显示新颜色。
	 */
	bool UpdateTileKind(const FHexCoord& Coord, EHexTileKind NewKind);

	/**
	 * 把某格变暗（Destroyed）或恢复。返回 false = 尚未 BuildFromMap，或坐标不在图上。
	 * 变暗的格仍在原位、仍占 section，只是进入 Destroyed 颜色组。
	 */
	bool SetTileDestroyed(const FHexCoord& Coord, bool bDestroyed);

	/** 批量应用空投计划的格型变化（可直接传 Map.GetAirdropTileChangesAtRound(R)）。 */
	void ApplyTileKindChanges(const TArray<FHexTileKindChange>& Changes);

	/** 批量设置一批格子的 Destroyed 状态；每批只重建受影响的颜色组一次。 */
	void SetTilesDestroyed(const TArray<FHexCoord>& Coords, bool bDestroyed);

	// ---------- 悬停高亮 ----------
	/** 在 Coord 上显示高亮六角片；bValid=false 隐藏。坐标不在图上时也隐藏。 */
	void SetCursorTile(const FHexCoord& Coord, bool bValid);
	/** 隐藏高亮。 */
	void ClearCursorTile();

	// ---------- 坐标 ----------
	/** 轴向坐标 → 世界坐标（XY 平面，Z=0），与 AHexGrid::TileToWorld 完全一致。 */
	static FVector TileToWorld(const FHexCoord& Coord);
	/** 某格顶面 Z（含高度偏移，cm）；不在图上返回 0。 */
	float GetTileTopZ(const FHexCoord& Coord) const;

	// ---------- 查询 ----------
	bool IsBuilt() const { return bBuilt; }
	int32 NumTiles() const { return ViewTiles.Num(); }

private:
	/** 颜色组：0..7 与 EHexRegionType 数值一一对应（区域底色），其后是特殊格与已毁格。 */
	enum EViewGroup : int32
	{
		GroupRegionBase0 = 0,
		GroupResource = 8,
		GroupEvent = 9,
		GroupGrail = 10,
		GroupDestroyed = 11,
		GroupHighResource = 12,
		GroupCount = 13
	};

	/** 视图自己保存的每格状态（不持有整份 FHexMapGenResult，省掉计划数据）。 */
	struct FViewTile
	{
		FHexCoord Coord;
		EHexRegionType RegionType = EHexRegionType::City;
		EHexTileKind Kind = EHexTileKind::Normal;
		int32 Height = 0;
		bool bDestroyed = false;
		int32 GroupIndex = GroupRegionBase0;
	};

	/** 按需创建每组的 MID（BasicShapeMaterial 的 "Color"）与光标 MID。 */
	void EnsureMaterials();
	/** 当前状态应落在哪个颜色组。 */
	int32 ComputeGroup(int32 TileIndex) const;
	/** 把格从旧组移到新组，并把两边标脏（不重建）。 */
	void MoveTileToGroup(int32 TileIndex, int32 NewGroup, TArray<bool>& DirtyGroups);
	/** 重建一个颜色组的整个 section。组为空时清掉该 section。 */
	void RebuildGroup(int32 GroupIndex);
	/** 只重建被标脏的组。 */
	void RebuildDirtyGroups(const TArray<bool>& DirtyGroups);

	void ApplyTileKindState(int32 TileIndex, EHexTileKind NewKind, TArray<bool>& DirtyGroups);
	void ApplyDestroyedState(int32 TileIndex, bool bDestroyed, TArray<bool>& DirtyGroups);
	/** 按当前 CursorCoord / bCursorVisible 重画（或清掉）高亮片。 */
	void RefreshCursorMesh();

	UPROPERTY() TObjectPtr<USceneComponent> Root;
	UPROPERTY() TObjectPtr<UProceduralMeshComponent> TileMesh;
	UPROPERTY() TObjectPtr<UProceduralMeshComponent> CursorMesh;
	UPROPERTY() TObjectPtr<UMaterialInterface> BaseMaterial;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> TileMIDs;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> CursorMID;

	// 非 UObject 数据：纯 C++ 容器，不需要反射。
	TArray<FViewTile> ViewTiles;
	TMap<FHexCoord, int32> CoordToViewIndex;
	TArray<TArray<int32>> GroupTiles;   // GroupCount 个桶，桶内是 ViewTiles 下标

	bool bBuilt = false;
	bool bCursorVisible = false;
	FHexCoord CursorCoord;
};
