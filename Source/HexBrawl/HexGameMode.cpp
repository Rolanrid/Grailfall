#include "HexGameMode.h"

#include "HexUnit.h"
#include "HexPlayerController.h"
#include "HexHUD.h"
#include "Map/HexMapView.h"

#include "Engine/World.h"
#include "Engine/DirectionalLight.h"
#include "Components/LightComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"

AHexGameMode::AHexGameMode()
{
	PrimaryActorTick.bCanEverTick = true;

	PlayerControllerClass = AHexPlayerController::StaticClass();
	HUDClass = AHexHUD::StaticClass();
	DefaultPawnClass = nullptr; // 不用默认 Pawn；棋子由 GameMode 统一摆
}

void AHexGameMode::StartPlay()
{
	Super::StartPlay();
	BuildWorld();
}

void AHexGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	TickMatch(DeltaSeconds);
}

void AHexGameMode::BuildWorld()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// 坐标助手（不建旧的 91 格演示盘）
	Grid = World->SpawnActor<AHexGrid>(AHexGrid::StaticClass(), FTransform::Identity);

	// 生成千格地图
	FHexMapGenOptions Opts;
	Opts.PlannedRounds = 30;
	FHexMapGenerator Gen;
	MapData = Gen.GenerateMap(GameSeed, Opts);

	// 地图视图
	MapView = World->SpawnActor<AHexMapView>(AHexMapView::StaticClass(), FTransform::Identity);
	if (MapView)
	{
		MapView->BuildFromMap(MapData);
	}

	// 灯光、相机、对局
	SpawnLight();
	SpawnCamera();
	StartMatchDemo();
	SyncTokens();
	RefreshHighlights();
}

void AHexGameMode::StartMatchDemo()
{
	FHexMatchStartParams P;
	P.Seed = GameSeed;
	P.PlayerCount = 6;
	// 座位 1 = 玩家（手动），座位 2..6 = bot
	P.BotSeats = { 0, 1, 1, 1, 1, 1 };
	Match.StartMatch(P);
	Match.BeginRound(1);
	AutoStepAccum = 0.f;
}

void AHexGameMode::TickMatch(float DeltaSeconds)
{
	if (Match.IsGameOver() || Match.Phase == EHexMatchPhase::Lobby)
	{
		return;
	}

	const bool bPlanning = (Match.Phase == EHexMatchPhase::P1 || Match.Phase == EHexMatchPhase::P2);

	// 座位 2..6 的 bot 在 P1/P2 自己行动；行动完直接标就绪
	for (int32 Seat = 2; Seat <= Match.PlayerCount; ++Seat)
	{
		if (const FHexMatchPlayer* P = Match.GetPlayer(Seat))
		{
			if (P->bBot && !P->bEliminated)
			{
				int32 Guard = 0;
				while (Match.BotTakeAction(Seat) && ++Guard < 200) {}
				if (bPlanning)
				{
					Match.SetReady(Seat, true);
				}
			}
		}
	}

	// 全部存活玩家都就绪 → 立刻推进阶段（不等倒计时）
	if (bPlanning)
	{
		bool bAllReady = Match.Players.Num() > 0;
		for (const FHexMatchPlayer& P : Match.Players)
		{
			if (!P.bEliminated && !P.bReady)
			{
				bAllReady = false;
				break;
			}
		}
		if (bAllReady)
		{
			Match.AdvancePhase();
			SyncTokens();
			return;
		}
	}

	Match.Tick(DeltaSeconds);
	SyncTokens();
}

void AHexGameMode::SyncTokens()
{
	UWorld* World = GetWorld();
	if (!World || !Grid)
	{
		return;
	}

	struct FTokenWant { FHexCoord Coord; FLinearColor Color; };
	TMap<int32, FTokenWant> Want;
	const FString NoneName = TEXT("");

	// 己方（座位 1）的棋子始终可见
	if (const FHexMatchPlayer* P1 = Match.GetPlayer(1))
	{
		if (P1->MasterUid != INDEX_NONE)
		{
			FTokenWant W; W.Coord = P1->MasterCoord; W.Color = P1->Color;
			Want.Add(P1->MasterUid, W);
		}
		if (P1->bHasServant && !P1->Servant.State.bPermanentlyDead)
		{
			FTokenWant W; W.Coord = P1->Servant.Coord; W.Color = P1->Color * 0.8f + FLinearColor(0.2f, 0.2f, 0.2f);
			Want.Add(P1->Servant.Uid, W);
		}
		for (const FHexMatchUnit& U : P1->Units)
		{
			if (U.bDeployed)
			{
				FTokenWant W; W.Coord = U.Coord; W.Color = P1->Color * 0.75f + FLinearColor(0.15f, 0.15f, 0.15f);
				Want.Add(U.Uid, W);
			}
		}
	}

	// 敌方：只显示座位 1 当前视野里看得见的单位（暗棋御主默认看不见）
	const FHexMatchSeatView SeatView = Match.BuildSeatView(1);
	for (const FHexVisibleUnit& VU : SeatView.VisibleUnits)
	{
		if (VU.OwnerSeat == 1 || VU.Uid == INDEX_NONE)
		{
			continue;
		}
		FTokenWant W; W.Coord = VU.Coord; W.Color = HexPlayerColor(VU.OwnerSeat - 1);
		Want.Add(VU.Uid, W);
	}
	// 精英怪
	for (const FHexMatchElite& E : Match.Elites)
	{
		if (E.bAlive)
		{
			FTokenWant W; W.Coord = E.Coord; W.Color = FLinearColor(0.85f, 0.25f, 0.25f);
			Want.Add(E.Uid, W);
		}
	}

	// 删掉已不存在的 token
	TArray<int32> ToRemove;
	for (auto& Kv : Tokens)
	{
		if (!Want.Contains(Kv.Key))
		{
			ToRemove.Add(Kv.Key);
		}
	}
	for (int32 Uid : ToRemove)
	{
		if (TObjectPtr<AHexUnit> Tok = Tokens.FindRef(Uid))
		{
			Tok->Destroy();
		}
		Tokens.Remove(Uid);
	}

	// 新增 / 更新位置
	for (auto& Kv : Want)
	{
		const FTokenWant& W = Kv.Value;
		const FVector Pos = AHexMapView::TileToWorld(W.Coord) + FVector(0.f, 0.f, 55.f + Match.MapData.Height(W.Coord) * 15.f);
		if (TObjectPtr<AHexUnit>* Found = Tokens.Find(Kv.Key))
		{
			if (*Found)
			{
				(*Found)->SetActorLocation(Pos);
			}
		}
		else
		{
			AHexUnit* Tok = World->SpawnActor<AHexUnit>(AHexUnit::StaticClass(), FTransform(Pos));
			if (Tok)
			{
				Tok->InitUnit(Grid, W.Coord, W.Color, NoneName);
				Tokens.Add(Kv.Key, Tok);
			}
		}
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
		FTransform(FRotator(-60.f, 30.f, 0.f), FVector(0.f, 0.f, 5200.f)));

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

	// 根据地图包围盒定相机中心
	FVector Min(FLT_MAX), Max(-FLT_MAX);
	for (const FHexTile& T : MapData.Tiles)
	{
		const FVector W = AHexMapView::TileToWorld(T.Coord);
		Min.X = FMath::Min(Min.X, W.X); Min.Y = FMath::Min(Min.Y, W.Y);
		Max.X = FMath::Max(Max.X, W.X); Max.Y = FMath::Max(Max.Y, W.Y);
	}
	const FVector Center = (Min + Max) * 0.5f;
	const float ExtentX = Max.X - Min.X;
	const float ExtentY = Max.Y - Min.Y;
	// 斜俯视（类似云顶）：俯仰 -55°，从地图南侧斜着看下去
	const FRotator CamRot(-55.f, 0.f, 0.f);
	const FVector Forward = CamRot.Vector();
	const FVector Target(Center.X, Center.Y, 0.f);
	CameraCenter = Target - Forward * 3000.f;
	CameraOrthoWidth = FMath::Clamp(FMath::Max(ExtentX, ExtentY) * 1.4f, 2800.f, 9000.f);

	BoardCamera = World->SpawnActor<ACameraActor>(
		ACameraActor::StaticClass(),
		FTransform(CamRot, CameraCenter));

	if (BoardCamera)
	{
		if (UCameraComponent* Cam = BoardCamera->GetCameraComponent())
		{
			Cam->SetProjectionMode(ECameraProjectionMode::Orthographic);
			Cam->SetOrthoWidth(CameraOrthoWidth);
			Cam->bConstrainAspectRatio = false;
		}

		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->SetViewTarget(BoardCamera);
		}
	}
}

void AHexGameMode::ApplyCamera()
{
	if (BoardCamera)
	{
		BoardCamera->SetActorLocation(CameraCenter);
		if (UCameraComponent* Cam = BoardCamera->GetCameraComponent())
		{
			Cam->SetOrthoWidth(CameraOrthoWidth);
		}
	}
}

void AHexGameMode::PanCamera(float DX, float DY)
{
	CameraCenter.X = FMath::Clamp(CameraCenter.X + DX, -5000.f, 5000.f);
	CameraCenter.Y = FMath::Clamp(CameraCenter.Y + DY, -5000.f, 5000.f);
	ApplyCamera();
}

void AHexGameMode::ZoomCamera(float Delta)
{
	CameraOrthoWidth = FMath::Clamp(CameraOrthoWidth + Delta, 1200.f, 9000.f);
	ApplyCamera();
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

	// 出生格：六个非圣杯区域的中心格
	int32 Spawned = 0;
	for (const FHexRegion& Region : MapData.Regions)
	{
		if (Spawned >= 6)
		{
			break;
		}
		if (Region.Type == EHexRegionType::Grail)
		{
			continue;
		}
		const FHexCoord Corner = Region.Center;
		if (!MapData.IsOnMap(Corner))
		{
			continue;
		}

		const FVector Loc = AHexMapView::TileToWorld(Corner) + FVector(0.f, 0.f, 55.f);
		AHexUnit* Unit = World->SpawnActor<AHexUnit>(AHexUnit::StaticClass(), FTransform(Loc));
		if (Unit)
		{
			Unit->InitUnit(Grid, Corner, HexPlayerColor(Spawned), Labels[Spawned]);
			Units.Add(Unit);
			++Spawned;
		}
	}
}

FVector AHexGameMode::TileToWorld(const FHexCoord& C) const
{
	return AHexMapView::TileToWorld(C);
}

FHexCoord AHexGameMode::WorldToHex(const FVector& WorldPos) const
{
	const float HexRadius = 100.f;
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

bool AHexGameMode::FindPath(const FHexCoord& From, const FHexCoord& To, TArray<FHexCoord>& OutPath) const
{
	OutPath.Reset();
	if (From == To || !IsOnBoard(From) || !IsOnBoard(To))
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
		MapData.GetNeighbors(Cur, Neighbors);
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
	if (!IsOnBoard(Coord))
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
		RefreshHighlights();
	}
}

void AHexGameMode::StepSelected(int32 DQ, int32 DR)
{
	if (!Units.IsValidIndex(SelectedUnit) || !Units[SelectedUnit])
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
	if (!IsOnBoard(To))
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
	if (!MapView)
	{
		return;
	}

	if (bHasHover)
	{
		MapView->SetCursorTile(HoverCoord, true);
		return;
	}

	if (Units.IsValidIndex(SelectedUnit) && Units[SelectedUnit])
	{
		MapView->SetCursorTile(Units[SelectedUnit]->GetCoord(), true);
	}
	else
	{
		MapView->ClearCursorTile();
	}
}
