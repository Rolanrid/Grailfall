#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HexGrid.generated.h"

class UProceduralMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;

/** 尖顶六边形（pointy-top）的轴向坐标 */
struct FHexCoord
{
	int32 Q = 0;
	int32 R = 0;

	FHexCoord() = default;
	FHexCoord(int32 InQ, int32 InR) : Q(InQ), R(InR) {}

	bool operator==(const FHexCoord& Other) const { return Q == Other.Q && R == Other.R; }
	bool operator!=(const FHexCoord& Other) const { return !(*this == Other); }
};

FORCEINLINE uint32 GetTypeHash(const FHexCoord& C)
{
	return HashCombine(::GetTypeHash(C.Q), ::GetTypeHash(C.R));
}

/** 六个玩家棋子 / 出生格的颜色（0 青蓝、1 橙、2 绿、3 红、4 紫、5 黄） */
inline FLinearColor HexPlayerColor(int32 Index)
{
	switch (Index % 6)
	{
	case 0: return FLinearColor(0.05f, 0.55f, 1.00f);
	case 1: return FLinearColor(1.00f, 0.45f, 0.10f);
	case 2: return FLinearColor(0.20f, 0.85f, 0.30f);
	case 3: return FLinearColor(0.95f, 0.20f, 0.20f);
	case 4: return FLinearColor(0.65f, 0.35f, 0.95f);
	default: return FLinearColor(0.98f, 0.82f, 0.20f);
	}
}

/** 六边形棋盘（半径 N）的六个角：0 东北/东、1 北、2 西北、3 西南/西、4 南、5 东南 */
inline FHexCoord HexCornerCoord(int32 Index, int32 N)
{
	switch (Index % 6)
	{
	case 0: return FHexCoord(N, 0);
	case 1: return FHexCoord(0, N);
	case 2: return FHexCoord(-N, N);
	case 3: return FHexCoord(-N, 0);
	case 4: return FHexCoord(0, -N);
	default: return FHexCoord(N, -N);
	}
}

UCLASS()
class HEXBRAWL_API AHexGrid : public AActor
{
	GENERATED_BODY()

public:
	AHexGrid();

	/** 铺一整块六边形棋盘：半径 N 的六边形（共 1 + 3N(N+1) 格） */
	void BuildBoard(int32 InRadius);

	int32 FindTileIndex(const FHexCoord& C) const;
	bool IsOnBoard(const FHexCoord& C) const { return FindTileIndex(C) != INDEX_NONE; }
	FHexCoord GetCoordAt(int32 Index) const;

	/** 轴向坐标 → 世界坐标（XY 平面，Z=0） */
	FVector TileToWorld(const FHexCoord& C) const;
	/** 世界坐标 → 最近的六边形格（可能在棋盘外，需再 IsOnBoard） */
	FHexCoord WorldToHex(const FVector& WorldPos) const;

	/** 六个相邻格（只返回在棋盘里的） */
	void GetNeighbors(const FHexCoord& C, TArray<FHexCoord>& OutNeighbors) const;

	/** 更新高亮：悬停格、选中棋子所在格（传 INDEX_NONE 表示无） */
	void RefreshTileColors(int32 HoverIndex, int32 SelectedIndex);

	int32 NumTiles() const { return Tiles.Num(); }
	int32 GetBoardRadius() const { return BoardRadius; }
	float GetHexRadius() const { return HexRadius; }

private:
	struct FTileInfo
	{
		FHexCoord Coord;
		FLinearColor BaseColor = FLinearColor::White;
		FLinearColor AppliedColor = FLinearColor::Black;
	};

	void AppendHexSection(int32 SectionIndex, const FHexCoord& Coord);

	UPROPERTY() TObjectPtr<USceneComponent> Root;
	UPROPERTY() TObjectPtr<UProceduralMeshComponent> BoardMesh;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> TileMIDs;
	UPROPERTY() TObjectPtr<UMaterialInterface> BaseMaterial;

	TArray<FTileInfo> Tiles;
	float HexRadius = 100.f;
	int32 BoardRadius = 0;
	int32 LastHover = -2;
	int32 LastSelected = -2;
};
