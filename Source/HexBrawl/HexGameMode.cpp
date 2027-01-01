#include "HexGameMode.h"

#include "HexUnit.h"
#include "HexPlayerController.h"
#include "HexHUD.h"

#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/DirectionalLight.h"
#include "Components/LightComponent.h"

AHexGameMode::AHexGameMode()
{
	PrimaryActorTick.bCanEverTick = false;

	PlayerControllerClass = AHexPlayerController::StaticClass();
	HUDClass = AHexHUD::StaticClass();
	DefaultPawnClass = nullptr; // 不用默认 Pawn；棋子由 GameMode 统一摆在棋盘角上
}

void AHexGameMode::StartPlay()
{
	Super::StartPlay();
	BuildWorld();
}

void AHexGameMode::BuildWorld()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// 1) 棋盘
	Grid = World->SpawnActor<AHexGrid>(AHexGrid::StaticClass(), FTransform::Identity);
	if (Grid)
	{
		Grid->BuildBoard(BoardRadius);
	}

	// 2) 背景留黑，不放底板（空地图里底板受光会发灰，棋盘反而看不清）
	SpawnLight();

	// 3) 俯视相机
	SpawnCamera();

	// 4) 六个角上的六枚棋子
	SpawnUnits();

	RefreshHighlights();
}

void AHexGameMode::SpawnGround()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!CubeMesh)
	{
		return;
	}

	AStaticMeshActor* Ground = World->SpawnActor<AStaticMeshActor>(
		AStaticMeshActor::StaticClass(),
		FTransform(FRotator::ZeroRotator, FVector(0.f, 0.f, -45.f)));

	if (!Ground)
	{
		return;
	}

	UStaticMeshComponent* Comp = Ground->GetStaticMeshComponent();
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(CubeMesh);
	Comp->SetWorldScale3D(FVector(30.f, 30.f, 0.5f));
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		Comp->SetMaterial(0, BaseMat);
	}
	if (UMaterialInstanceDynamic* MID = Comp->CreateDynamicMaterialInstance(0))
	{
		MID->SetVectorParameterValue(FName(TEXT("Color")), FLinearColor(0.002f, 0.003f, 0.004f));
	}
}

void AHexGameMode::SpawnLight()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(
		ADirectionalLight::StaticClass(),
		FTransform(FRotator(-60.f, 30.f, 0.f), FVector(0.f, 0.f, 1200.f)));

	if (Sun)
	{
		if (ULightComponent* Light = Sun->GetLightComponent())
		{
			Light->SetIntensity(5.0f);
			Light->SetLightColor(FLinearColor(1.f, 0.97f, 0.92f));
		}
	}
}

void AHexGameMode::SpawnCamera()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	BoardCamera = World->SpawnActor<ACameraActor>(
		ACameraActor::StaticClass(),
		FTransform(FRotator(-90.f, 0.f, 0.f), FVector(0.f, 0.f, 2600.f)));

	if (BoardCamera)
	{
		if (UCameraComponent* Cam = BoardCamera->GetCameraComponent())
		{
			Cam->SetProjectionMode(ECameraProjectionMode::Orthographic);
			Cam->SetOrthoWidth(2200.f);
			Cam->bConstrainAspectRatio = false;
		}

		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->SetViewTarget(BoardCamera);
		}
	}
}

void AHexGameMode::SpawnUnits()
{
	UWorld* World = GetWorld();
	if (!World || !Grid)
	{
		return;
	}

	static const FString Labels[6] = {
		TEXT("1号 · 青蓝"), TEXT("2号 · 橙"), TEXT("3号 · 绿"),
		TEXT("4号 · 红"), TEXT("5号 · 紫"), TEXT("6号 · 黄")
	};

	for (int32 i = 0; i < 6; ++i)
	{
		const FHexCoord Corner = HexCornerCoord(i, BoardRadius);
		const FVector Loc = Grid->TileToWorld(Corner) + FVector(0.f, 0.f, 55.f);

		AHexUnit* Unit = World->SpawnActor<AHexUnit>(AHexUnit::StaticClass(), FTransform(Loc));
		if (Unit)
		{
			Unit->InitUnit(Grid, Corner, HexPlayerColor(i), Labels[i]);
			Units.Add(Unit);
		}
	}
}

bool AHexGameMode::FindPath(const FHexCoord& From, const FHexCoord& To, TArray<FHexCoord>& OutPath) const
{
	OutPath.Reset();
	if (!Grid || From == To || !Grid->IsOnBoard(From) || !Grid->IsOnBoard(To))
	{
		return false;
	}

	TMap<FHexCoord, FHexCoord> CameFrom;
	TArray<FHexCoord> Queue;
	Queue.Add(From);
	CameFrom.Add(From, From);

	int32 Head = 0;
	while (Head < Queue.Num())
	{
		const FHexCoord Cur = Queue[Head++];
		if (Cur == To)
		{
			break;
		}

		TArray<FHexCoord> Neighbors;
		Grid->GetNeighbors(Cur, Neighbors);
		for (const FHexCoord& N : Neighbors)
		{
			if (CameFrom.Contains(N))
			{
				continue;
			}
			if (IsOccupied(N))
			{
				continue;
			}
			CameFrom.Add(N, Cur);
			Queue.Add(N);
		}
	}

	if (!CameFrom.Contains(To))
	{
		return false;
	}

	TArray<FHexCoord> Reversed;
	FHexCoord Cur = To;
	while (Cur != From)
	{
		Reversed.Add(Cur);
		Cur = CameFrom[Cur];
	}
	for (int32 i = Reversed.Num() - 1; i >= 0; --i)
	{
		OutPath.Add(Reversed[i]);
	}
	return OutPath.Num() > 0;
}

bool AHexGameMode::IsOccupied(const FHexCoord& C) const
{
	for (const AHexUnit* U : Units)
	{
		if (U && U->GetCoord() == C)
		{
			return true;
		}
	}
	return false;
}

int32 AHexGameMode::FindUnitAt(const FHexCoord& C) const
{
	for (int32 i = 0; i < Units.Num(); ++i)
	{
		if (Units[i] && Units[i]->GetCoord() == C)
		{
			return i;
		}
	}
	return INDEX_NONE;
}

void AHexGameMode::HandleTileClick(const FHexCoord& Coord)
{
	if (!Grid || !Grid->IsOnBoard(Coord))
	{
		return;
	}

	// 点到棋子所在的格子 → 选中它
	const int32 Hit = FindUnitAt(Coord);
	if (Hit != INDEX_NONE)
	{
		SelectedUnit = Hit;
		RefreshHighlights();
		return;
	}

	// 点到空格 → 选中的棋子寻路过去
	if (!Units.IsValidIndex(SelectedUnit) || !Units[SelectedUnit])
	{
		return;
	}
	AHexUnit* Unit = Units[SelectedUnit];
	if (Unit->IsMoving())
	{
		return;
	}

	TArray<FHexCoord> Path;
	if (FindPath(Unit->GetCoord(), Coord, Path))
	{
		Unit->FollowPath(Path);
	}
}

void AHexGameMode::UpdateHover(bool bValid, const FHexCoord& Coord)
{
	if (bHasHover != bValid || (bValid && HoverCoord != Coord))
	{
		bHasHover = bValid;
		if (bValid)
		{
			HoverCoord = Coord;
		}
	}
	RefreshHighlights();
}

void AHexGameMode::SelectUnit(int32 Index)
{
	if (Units.IsValidIndex(Index) && Units[Index])
	{
		SelectedUnit = Index;
		if (Units[SelectedUnit]->IsMoving())
		{
			// 行走中也允许换选（不影响它继续走完）
		}
		RefreshHighlights();
	}
}

void AHexGameMode::StepSelected(int32 DQ, int32 DR)
{
	if (!Grid || !Units.IsValidIndex(SelectedUnit) || !Units[SelectedUnit])
	{
		return;
	}
	AHexUnit* Unit = Units[SelectedUnit];
	if (Unit->IsMoving())
	{
		return;
	}

	const FHexCoord From = Unit->GetCoord();
	const FHexCoord To(From.Q + DQ, From.R + DR);
	if (!Grid->IsOnBoard(To))
	{
		return;
	}

	TArray<FHexCoord> Path;
	if (FindPath(From, To, Path))
	{
		Unit->FollowPath(Path);
	}
}

void AHexGameMode::RefreshHighlights()
{
	if (!Grid)
	{
		return;
	}

	int32 SelectedIndex = INDEX_NONE;
	if (Units.IsValidIndex(SelectedUnit) && Units[SelectedUnit])
	{
		SelectedIndex = Grid->FindTileIndex(Units[SelectedUnit]->GetCoord());
	}

	int32 HoverIndex = INDEX_NONE;
	if (bHasHover)
	{
		HoverIndex = Grid->FindTileIndex(HoverCoord);
	}

	Grid->RefreshTileColors(HoverIndex, SelectedIndex);
}
