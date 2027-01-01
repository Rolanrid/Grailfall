#include "HexMapView.h"

#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

// ============================================================================
// 视图层实现
//   颜色组：0..7 区域底色（City/Shopping/Campus/Park/Harbor/OldTown/Metro/Grail 区底色）
//           + 8 Resource + 9 Event + 10 Grail 格 + 11 Destroyed + 12 HighResource
//   每组一个 section，section 下标 == 颜色组号；组为空时清掉该 section。
//   每组一个 MID（BasicShapeMaterial 的 Color 参数），不按格分组件/MID。
// ============================================================================

namespace
{
	/** 光标高亮片的半径缩放（略大于顶面，形成描边感）。 */
	constexpr float CursorVisualScale = 1.02f;
	/** 光标高亮片比格子顶面再抬高多少（cm），防 z-fight。 */
	constexpr float CursorZOffsetCM = 6.f;

	/** 区域底色（暗色夜景）。 */
	FLinearColor RegionBaseColor(EHexRegionType Type)
	{
		switch (Type)
		{
		case EHexRegionType::City: return FLinearColor(0.16f, 0.28f, 0.48f);
		case EHexRegionType::Shopping: return FLinearColor(0.48f, 0.26f, 0.16f);
		case EHexRegionType::Campus: return FLinearColor(0.20f, 0.36f, 0.28f);
		case EHexRegionType::Park: return FLinearColor(0.11f, 0.34f, 0.14f);
		case EHexRegionType::Harbor: return FLinearColor(0.08f, 0.29f, 0.40f);
		case EHexRegionType::OldTown: return FLinearColor(0.34f, 0.27f, 0.20f);
		case EHexRegionType::Metro: return FLinearColor(0.30f, 0.20f, 0.44f);
		case EHexRegionType::Grail: return FLinearColor(0.44f, 0.34f, 0.14f);
		default: return FLinearColor(0.20f, 0.20f, 0.20f);
		}
	}

	/** 颜色组 → 颜色。0..7 为区域底色，8..11 为特殊格/已毁格。 */
	FLinearColor GroupColor(int32 GroupIndex)
	{
		switch (GroupIndex)
		{
		case 0: return RegionBaseColor(EHexRegionType::City);
		case 1: return RegionBaseColor(EHexRegionType::Shopping);
		case 2: return RegionBaseColor(EHexRegionType::Campus);
		case 3: return RegionBaseColor(EHexRegionType::Park);
		case 4: return RegionBaseColor(EHexRegionType::Harbor);
		case 5: return RegionBaseColor(EHexRegionType::OldTown);
		case 6: return RegionBaseColor(EHexRegionType::Metro);
		case 7: return RegionBaseColor(EHexRegionType::Grail);
		case 8: return FLinearColor(0.05f, 0.72f, 0.82f); // Resource 青
		case 9: return FLinearColor(0.62f, 0.24f, 0.80f); // Event 紫
		case 10: return FLinearColor(1.00f, 0.80f, 0.20f); // Grail 格 金
		case 11: return FLinearColor(0.03f, 0.03f, 0.035f); // Destroyed 焦黑
		case 12: return FLinearColor(0.22f, 0.90f, 1.00f); // HighResource 亮青白
		default: return FLinearColor(0.20f, 0.20f, 0.20f);
		}
	}

	FLinearColor CursorColor()
	{
		return FLinearColor(1.00f, 0.92f, 0.45f); // 暖黄高亮
	}

	/** 追加一个六角格（中心 + 6 边，双面三角形）。顶点位置直接是格心/边点世界坐标。 */
	void AppendHexGeometry(
		TArray<FVector>& Verts,
		TArray<int32>& Tris,
		TArray<FVector>& Normals,
		TArray<FVector2D>& UVs,
		TArray<FLinearColor>& Colors,
		const FVector& Center,
		float Radius,
		float Z)
	{
		const int32 Base = Verts.Num();

		Verts.Add(FVector(Center.X, Center.Y, Z));
		Normals.Add(FVector(0.f, 0.f, 1.f));
		UVs.Add(FVector2D(0.5f, 0.5f));
		Colors.Add(FLinearColor::White);

		for (int32 k = 0; k < 6; ++k)
		{
			const float Angle = FMath::DegreesToRadians(90.f + 60.f * k);
			const float X = FMath::Cos(Angle);
			const float Y = FMath::Sin(Angle);
			Verts.Add(FVector(Center.X + X * Radius, Center.Y + Y * Radius, Z));
			Normals.Add(FVector(0.f, 0.f, 1.f));
			UVs.Add(FVector2D(0.5f + 0.5f * X, 0.5f + 0.5f * Y));
			Colors.Add(FLinearColor::White);
		}

		// 正反两种绕序都交，平面片不受引擎绕序约定影响（与 AHexGrid 同做法）。
		for (int32 k = 0; k < 6; ++k)
		{
			const int32 A = Base + 1 + k;
			const int32 B = Base + 1 + ((k + 1) % 6);
			Tris.Add(Base); Tris.Add(A); Tris.Add(B);
			Tris.Add(Base); Tris.Add(B); Tris.Add(A);
		}
	}
}

AHexMapView::AHexMapView()
{
	PrimaryActorTick.bCanEverTick = false;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	TileMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("TileMesh"));
	TileMesh->SetupAttachment(Root);
	TileMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	CursorMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("CursorMesh"));
	CursorMesh->SetupAttachment(Root);
	CursorMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MatFinder(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (MatFinder.Succeeded())
	{
		BaseMaterial = MatFinder.Object;
	}
}

// ============================================================================
// 构建
// ============================================================================

void AHexMapView::BuildFromMap(const FHexMapGenResult& Map)
{
	if (TileMesh)
	{
		TileMesh->ClearAllMeshSections();
	}
	if (CursorMesh)
	{
		CursorMesh->ClearMeshSection(0);
	}

	bBuilt = false;
	bCursorVisible = false;

	ViewTiles.Reset();
	CoordToViewIndex.Reset();
	GroupTiles.Reset();
	GroupTiles.SetNum(GroupCount);

	ViewTiles.Reserve(Map.Tiles.Num());
	for (const FHexTile& MapTile : Map.Tiles)
	{
		FViewTile ViewTile;
		ViewTile.Coord = MapTile.Coord;
		ViewTile.RegionType = Map.Regions.IsValidIndex(MapTile.RegionId) ? Map.Regions[MapTile.RegionId].Type : EHexRegionType::City;
		ViewTile.Kind = MapTile.Kind;
		ViewTile.Height = FMath::Clamp(MapTile.Height, 0, 2);

		const int32 NewIndex = ViewTiles.Add(ViewTile);
		CoordToViewIndex.Add(ViewTile.Coord, NewIndex);

		const int32 Group = ComputeGroup(NewIndex);
		ViewTiles[NewIndex].GroupIndex = Group;
		GroupTiles[Group].Add(NewIndex);
	}

	EnsureMaterials();

	for (int32 GroupIndex = 0; GroupIndex < GroupCount; ++GroupIndex)
	{
		RebuildGroup(GroupIndex);
	}

	bBuilt = true;
	// BuildFromMap 会清掉光标高亮；需要的话由调用方重新 SetCursorTile。
	RefreshCursorMesh();
}

void AHexMapView::EnsureMaterials()
{
	if (!BaseMaterial)
	{
		BaseMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	}
	if (!BaseMaterial)
	{
		return;
	}

	if (TileMIDs.Num() != GroupCount)
	{
		TileMIDs.SetNum(GroupCount);
	}

	for (int32 GroupIndex = 0; GroupIndex < GroupCount; ++GroupIndex)
	{
		if (!TileMIDs[GroupIndex])
		{
			TileMIDs[GroupIndex] = UMaterialInstanceDynamic::Create(BaseMaterial, this);
			if (TileMIDs[GroupIndex])
			{
				TileMIDs[GroupIndex]->SetVectorParameterValue(FName(TEXT("Color")), GroupColor(GroupIndex));
			}
		}
	}

	if (!CursorMID)
	{
		CursorMID = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		if (CursorMID)
		{
			CursorMID->SetVectorParameterValue(FName(TEXT("Color")), CursorColor());
		}
	}
}

int32 AHexMapView::ComputeGroup(int32 TileIndex) const
{
	if (!ViewTiles.IsValidIndex(TileIndex))
	{
		return GroupDestroyed;
	}

	const FViewTile& Tile = ViewTiles[TileIndex];
	if (Tile.bDestroyed)
	{
		return GroupDestroyed;
	}

	switch (Tile.Kind)
	{
	case EHexTileKind::Resource: return GroupResource;
	case EHexTileKind::Event: return GroupEvent;
	case EHexTileKind::Grail: return GroupGrail;
	case EHexTileKind::HighResource: return GroupHighResource;
	default: return FMath::Clamp(static_cast<int32>(Tile.RegionType), 0, 7);
	}
}

void AHexMapView::MoveTileToGroup(int32 TileIndex, int32 NewGroup, TArray<bool>& DirtyGroups)
{
	if (!ViewTiles.IsValidIndex(TileIndex) || !GroupTiles.IsValidIndex(NewGroup))
	{
		return;
	}

	const int32 OldGroup = ViewTiles[TileIndex].GroupIndex;
	if (OldGroup == NewGroup)
	{
		return;
	}

	if (GroupTiles.IsValidIndex(OldGroup))
	{
		const int32 Pos = GroupTiles[OldGroup].Find(TileIndex);
		if (Pos != INDEX_NONE)
		{
			GroupTiles[OldGroup].RemoveAtSwap(Pos);
		}
		if (DirtyGroups.IsValidIndex(OldGroup))
		{
			DirtyGroups[OldGroup] = true;
		}
	}

	GroupTiles[NewGroup].Add(TileIndex);
	ViewTiles[TileIndex].GroupIndex = NewGroup;
	if (DirtyGroups.IsValidIndex(NewGroup))
	{
		DirtyGroups[NewGroup] = true;
	}
}

void AHexMapView::RebuildGroup(int32 GroupIndex)
{
	if (!TileMesh || !GroupTiles.IsValidIndex(GroupIndex))
	{
		return;
	}

	const TArray<int32>& Indices = GroupTiles[GroupIndex];
	if (Indices.Num() == 0)
	{
		TileMesh->ClearMeshSection(GroupIndex);
		return;
	}

	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> Colors;
	Verts.Reserve(Indices.Num() * 7);
	Tris.Reserve(Indices.Num() * 36);
	Normals.Reserve(Indices.Num() * 7);
	UVs.Reserve(Indices.Num() * 7);
	Colors.Reserve(Indices.Num() * 7);

	const float VisualRadius = TileRadiusCM * TileFaceScale;
	for (int32 TileIndex : Indices)
	{
		if (!ViewTiles.IsValidIndex(TileIndex))
		{
			continue;
		}
		const FViewTile& Tile = ViewTiles[TileIndex];
		const FVector Center = TileToWorld(Tile.Coord);
		const float Z = static_cast<float>(Tile.Height) * HeightStepCM;
		AppendHexGeometry(Verts, Tris, Normals, UVs, Colors, Center, VisualRadius, Z);
	}

	// CreateMeshSection 会重置同下标 section（也能吃掉空 section 后重新建立）。
	TArray<FProcMeshTangent> Tangents;
	TileMesh->CreateMeshSection_LinearColor(GroupIndex, Verts, Tris, Normals, UVs, Colors, Tangents, false);
	if (TileMIDs.IsValidIndex(GroupIndex) && TileMIDs[GroupIndex])
	{
		TileMesh->SetMaterial(GroupIndex, TileMIDs[GroupIndex]);
	}
}

void AHexMapView::RebuildDirtyGroups(const TArray<bool>& DirtyGroups)
{
	for (int32 GroupIndex = 0; GroupIndex < GroupCount; ++GroupIndex)
	{
		if (DirtyGroups.IsValidIndex(GroupIndex) && DirtyGroups[GroupIndex])
		{
			RebuildGroup(GroupIndex);
		}
	}
}

// ============================================================================
// 运行时改格型 / 变暗
// ============================================================================

void AHexMapView::ApplyTileKindState(int32 TileIndex, EHexTileKind NewKind, TArray<bool>& DirtyGroups)
{
	if (!ViewTiles.IsValidIndex(TileIndex))
	{
		return;
	}
	if (ViewTiles[TileIndex].Kind == NewKind)
	{
		return;
	}
	ViewTiles[TileIndex].Kind = NewKind;
	const int32 NewGroup = ComputeGroup(TileIndex);
	MoveTileToGroup(TileIndex, NewGroup, DirtyGroups);
}

void AHexMapView::ApplyDestroyedState(int32 TileIndex, bool bDestroyed, TArray<bool>& DirtyGroups)
{
	if (!ViewTiles.IsValidIndex(TileIndex))
	{
		return;
	}
	if (ViewTiles[TileIndex].bDestroyed == bDestroyed)
	{
		return;
	}
	ViewTiles[TileIndex].bDestroyed = bDestroyed;
	const int32 NewGroup = ComputeGroup(TileIndex);
	MoveTileToGroup(TileIndex, NewGroup, DirtyGroups);
}

bool AHexMapView::UpdateTileKind(const FHexCoord& Coord, EHexTileKind NewKind)
{
	if (!bBuilt)
	{
		return false;
	}
	const int32* IdxPtr = CoordToViewIndex.Find(Coord);
	if (!IdxPtr)
	{
		return false;
	}

	TArray<bool> DirtyGroups;
	DirtyGroups.Init(false, GroupCount);
	ApplyTileKindState(*IdxPtr, NewKind, DirtyGroups);
	RebuildDirtyGroups(DirtyGroups);
	return true;
}

bool AHexMapView::SetTileDestroyed(const FHexCoord& Coord, bool bDestroyed)
{
	if (!bBuilt)
	{
		return false;
	}
	const int32* IdxPtr = CoordToViewIndex.Find(Coord);
	if (!IdxPtr)
	{
		return false;
	}

	TArray<bool> DirtyGroups;
	DirtyGroups.Init(false, GroupCount);
	ApplyDestroyedState(*IdxPtr, bDestroyed, DirtyGroups);
	RebuildDirtyGroups(DirtyGroups);
	return true;
}

void AHexMapView::ApplyTileKindChanges(const TArray<FHexTileKindChange>& Changes)
{
	if (!bBuilt)
	{
		return;
	}

	TArray<bool> DirtyGroups;
	DirtyGroups.Init(false, GroupCount);
	bool bAny = false;
	for (const FHexTileKindChange& Change : Changes)
	{
		const int32* IdxPtr = CoordToViewIndex.Find(Change.Coord);
		if (!IdxPtr)
		{
			continue;
		}
		ApplyTileKindState(*IdxPtr, Change.NewKind, DirtyGroups);
		bAny = true;
	}
	if (bAny)
	{
		RebuildDirtyGroups(DirtyGroups);
	}
}

void AHexMapView::SetTilesDestroyed(const TArray<FHexCoord>& Coords, bool bDestroyed)
{
	if (!bBuilt)
	{
		return;
	}

	TArray<bool> DirtyGroups;
	DirtyGroups.Init(false, GroupCount);
	bool bAny = false;
	for (const FHexCoord& Coord : Coords)
	{
		const int32* IdxPtr = CoordToViewIndex.Find(Coord);
		if (!IdxPtr)
		{
			continue;
		}
		ApplyDestroyedState(*IdxPtr, bDestroyed, DirtyGroups);
		bAny = true;
	}
	if (bAny)
	{
		RebuildDirtyGroups(DirtyGroups);
	}
}

// ============================================================================
// 光标高亮
// ============================================================================

void AHexMapView::RefreshCursorMesh()
{
	if (!CursorMesh)
	{
		return;
	}

	if (!bBuilt || !bCursorVisible)
	{
		CursorMesh->ClearMeshSection(0);
		return;
	}

	const int32* IdxPtr = CoordToViewIndex.Find(CursorCoord);
	if (!IdxPtr)
	{
		CursorMesh->ClearMeshSection(0);
		return;
	}

	EnsureMaterials();

	const FViewTile& Tile = ViewTiles[*IdxPtr];
	const FVector Center = TileToWorld(Tile.Coord);
	const float Z = static_cast<float>(Tile.Height) * HeightStepCM + CursorZOffsetCM;

	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> Colors;
	Verts.Reserve(7);
	Tris.Reserve(36);
	Normals.Reserve(7);
	UVs.Reserve(7);
	Colors.Reserve(7);

	AppendHexGeometry(Verts, Tris, Normals, UVs, Colors, Center, TileRadiusCM * CursorVisualScale, Z);

	TArray<FProcMeshTangent> Tangents;
	CursorMesh->CreateMeshSection_LinearColor(0, Verts, Tris, Normals, UVs, Colors, Tangents, false);
	if (CursorMID)
	{
		CursorMesh->SetMaterial(0, CursorMID);
	}
}

void AHexMapView::SetCursorTile(const FHexCoord& Coord, bool bValid)
{
	if (!bValid)
	{
		if (!bCursorVisible)
		{
			return;
		}
		bCursorVisible = false;
		RefreshCursorMesh();
		return;
	}

	if (bCursorVisible && CursorCoord == Coord)
	{
		return;
	}
	bCursorVisible = true;
	CursorCoord = Coord;
	RefreshCursorMesh();
}

void AHexMapView::ClearCursorTile()
{
	SetCursorTile(FHexCoord(), false);
}

// ============================================================================
// 坐标
// ============================================================================

FVector AHexMapView::TileToWorld(const FHexCoord& Coord)
{
	const float S3 = FMath::Sqrt(3.f);
	return FVector(
		TileRadiusCM * S3 * (Coord.Q + Coord.R * 0.5f),
		TileRadiusCM * 1.5f * Coord.R,
		0.f);
}

float AHexMapView::GetTileTopZ(const FHexCoord& Coord) const
{
	const int32* IdxPtr = CoordToViewIndex.Find(Coord);
	if (!IdxPtr || !ViewTiles.IsValidIndex(*IdxPtr))
	{
		return 0.f;
	}
	return static_cast<float>(ViewTiles[*IdxPtr].Height) * HeightStepCM;
}
