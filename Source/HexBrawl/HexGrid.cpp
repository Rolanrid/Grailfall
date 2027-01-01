#include "HexGrid.h"

#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

AHexGrid::AHexGrid()
{
	PrimaryActorTick.bCanEverTick = false;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	BoardMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("BoardMesh"));
	BoardMesh->SetupAttachment(Root);
	BoardMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MatFinder(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (MatFinder.Succeeded())
	{
		BaseMaterial = MatFinder.Object;
	}
}

void AHexGrid::BuildBoard(int32 InRadius)
{
	BoardRadius = InRadius;
	Tiles.Reset();
	TileMIDs.Reset();
	LastHover = -2;
	LastSelected = -2;

	if (!BoardMesh)
	{
		return;
	}

	for (int32 Q = -BoardRadius; Q <= BoardRadius; ++Q)
	{
		for (int32 R = -BoardRadius; R <= BoardRadius; ++R)
		{
			if (FMath::Abs(Q + R) > BoardRadius)
			{
				continue;
			}

			const FHexCoord Coord(Q, R);
			FTileInfo Info;
			Info.Coord = Coord;

			// 三色浅差，让相邻格看得出来
			const int32 Mod = ((Q - R) % 3 + 3) % 3;
			if (Mod == 0)
			{
				Info.BaseColor = FLinearColor(0.070f, 0.165f, 0.220f);
			}
			else if (Mod == 1)
			{
				Info.BaseColor = FLinearColor(0.085f, 0.195f, 0.255f);
			}
			else
			{
				Info.BaseColor = FLinearColor(0.100f, 0.225f, 0.290f);
			}

			// 六个角是六个玩家的出生格，染成各自棋子的颜色（压暗一点）
			for (int32 i = 0; i < 6; ++i)
			{
				if (Coord == HexCornerCoord(i, BoardRadius))
				{
					const FLinearColor PC = HexPlayerColor(i);
					Info.BaseColor = FLinearColor(PC.R * 0.42f, PC.G * 0.42f, PC.B * 0.42f);
					break;
				}
			}

			const int32 SectionIndex = Tiles.Num();
			Tiles.Add(Info);
			AppendHexSection(SectionIndex, Coord);

			UMaterialInstanceDynamic* MID = BaseMaterial ? UMaterialInstanceDynamic::Create(BaseMaterial, this) : nullptr;
			if (MID)
			{
				MID->SetVectorParameterValue(FName(TEXT("Color")), Info.BaseColor);
				TileMIDs.Add(MID);
				BoardMesh->SetMaterial(SectionIndex, MID);
				Tiles[SectionIndex].AppliedColor = Info.BaseColor;
			}
		}
	}
}

void AHexGrid::AppendHexSection(int32 SectionIndex, const FHexCoord& Coord)
{
	const FVector W = TileToWorld(Coord);
	const float VisualRadius = HexRadius * 0.93f;

	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> Colors;
	TArray<FProcMeshTangent> Tangents;

	Verts.Add(FVector(W.X, W.Y, 0.f));
	Normals.Add(FVector(0.f, 0.f, 1.f));
	UVs.Add(FVector2D(0.5f, 0.5f));
	Colors.Add(FLinearColor::White);

	for (int32 k = 0; k < 6; ++k)
	{
		const float Angle = FMath::DegreesToRadians(90.f + 60.f * k);
		const float X = FMath::Cos(Angle);
		const float Y = FMath::Sin(Angle);
		Verts.Add(FVector(W.X + X * VisualRadius, W.Y + Y * VisualRadius, 0.f));
		Normals.Add(FVector(0.f, 0.f, 1.f));
		UVs.Add(FVector2D(0.5f + 0.5f * X, 0.5f + 0.5f * Y));
		Colors.Add(FLinearColor::White);
	}

	// 同一个面正反两种绕序都交（平面片，省得受引擎绕序约定影响而看不见）
	for (int32 k = 0; k < 6; ++k)
	{
		const int32 A = 1 + k;
		const int32 B = 1 + ((k + 1) % 6);
		Tris.Add(0); Tris.Add(A); Tris.Add(B);
		Tris.Add(0); Tris.Add(B); Tris.Add(A);
	}

	if (BoardMesh)
	{
		BoardMesh->CreateMeshSection_LinearColor(SectionIndex, Verts, Tris, Normals, UVs, Colors, Tangents, false);
	}
}

int32 AHexGrid::FindTileIndex(const FHexCoord& C) const
{
	for (int32 i = 0; i < Tiles.Num(); ++i)
	{
		if (Tiles[i].Coord == C)
		{
			return i;
		}
	}
	return INDEX_NONE;
}

FHexCoord AHexGrid::GetCoordAt(int32 Index) const
{
	return Tiles.IsValidIndex(Index) ? Tiles[Index].Coord : FHexCoord();
}

FVector AHexGrid::TileToWorld(const FHexCoord& C) const
{
	const float S3 = FMath::Sqrt(3.f);
	return FVector(HexRadius * S3 * (C.Q + C.R * 0.5f), HexRadius * 1.5f * C.R, 0.f);
}

FHexCoord AHexGrid::WorldToHex(const FVector& WorldPos) const
{
	const float S3 = FMath::Sqrt(3.f);
	const float Qf = (S3 / 3.f * WorldPos.X - WorldPos.Y / 3.f) / HexRadius;
	const float Rf = (2.f / 3.f * WorldPos.Y) / HexRadius;
	const float Cf = -Qf - Rf;

	int32 Q = FMath::RoundToInt(Qf);
	int32 R = FMath::RoundToInt(Rf);
	const int32 C = FMath::RoundToInt(Cf);

	const float DQ = FMath::Abs(Q - Qf);
	const float DR = FMath::Abs(R - Rf);
	const float DC = FMath::Abs(C - Cf);

	if (DQ > DR && DQ > DC)
	{
		Q = -R - C;
	}
	else if (DR > DC)
	{
		R = -Q - C;
	}
	return FHexCoord(Q, R);
}

void AHexGrid::GetNeighbors(const FHexCoord& C, TArray<FHexCoord>& OutNeighbors) const
{
	static const FIntPoint Dirs[6] = {
		FIntPoint(1, 0), FIntPoint(1, -1), FIntPoint(0, -1),
		FIntPoint(-1, 0), FIntPoint(-1, 1), FIntPoint(0, 1)
	};

	OutNeighbors.Reset();
	for (int32 i = 0; i < 6; ++i)
	{
		const FHexCoord N(C.Q + Dirs[i].X, C.R + Dirs[i].Y);
		if (IsOnBoard(N))
		{
			OutNeighbors.Add(N);
		}
	}
}

void AHexGrid::RefreshTileColors(int32 HoverIndex, int32 SelectedIndex)
{
	if (HoverIndex == LastHover && SelectedIndex == LastSelected)
	{
		return;
	}
	LastHover = HoverIndex;
	LastSelected = SelectedIndex;

	for (int32 i = 0; i < Tiles.Num(); ++i)
	{
		FLinearColor C = Tiles[i].BaseColor;
		if (i == SelectedIndex)
		{
			C = FLinearColor(C.R * 1.9f + 0.20f, C.G * 1.9f + 0.20f, C.B * 1.9f + 0.15f);
		}
		else if (i == HoverIndex)
		{
			C = FLinearColor(C.R * 1.5f + 0.10f, C.G * 1.5f + 0.10f, C.B * 1.5f + 0.08f);
		}
		C = FLinearColor(FMath::Clamp(C.R, 0.f, 1.f), FMath::Clamp(C.G, 0.f, 1.f), FMath::Clamp(C.B, 0.f, 1.f), 1.f);

		if (!C.Equals(Tiles[i].AppliedColor, 0.002f))
		{
			Tiles[i].AppliedColor = C;
			if (TileMIDs.IsValidIndex(i) && TileMIDs[i])
			{
				TileMIDs[i]->SetVectorParameterValue(FName(TEXT("Color")), C);
			}
		}
	}
}
