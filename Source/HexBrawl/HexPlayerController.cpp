#include "HexPlayerController.h"

#include "HexGameMode.h"
#include "HexGrid.h"
#include "Engine/World.h"

AHexPlayerController::AHexPlayerController()
{
	bShowMouseCursor = true;
}

void AHexPlayerController::BeginPlay()
{
	Super::BeginPlay();

	bShowMouseCursor = true;

	FInputModeGameAndUI InputMode;
	InputMode.SetHideCursorDuringCapture(false);
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(InputMode);
}

AHexGameMode* AHexPlayerController::GetHexGameMode() const
{
	return GetWorld() ? Cast<AHexGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
}

bool AHexPlayerController::CursorToGround(FVector& OutPoint) const
{
	float ScreenX = 0.f;
	float ScreenY = 0.f;
	if (!GetMousePosition(ScreenX, ScreenY))
	{
		return false;
	}

	FVector WorldLocation;
	FVector WorldDirection;
	if (!DeprojectScreenPositionToWorld(ScreenX, ScreenY, WorldLocation, WorldDirection))
	{
		return false;
	}

	if (FMath::Abs(WorldDirection.Z) < KINDA_SMALL_NUMBER)
	{
		return false;
	}

	const float T = -WorldLocation.Z / WorldDirection.Z;
	if (T <= 0.f)
	{
		return false;
	}

	OutPoint = WorldLocation + WorldDirection * T;
	return true;
}

void AHexPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);

	AHexGameMode* GM = GetHexGameMode();
	if (!GM || !GM->GetGrid())
	{
		return;
	}
	AHexGrid* Grid = GM->GetGrid();

	FVector GroundPoint;
	const bool bOnPlane = CursorToGround(GroundPoint);

	// 悬停高亮
	if (bOnPlane)
	{
		const FHexCoord HoverCoord = Grid->WorldToHex(GroundPoint);
		if (Grid->IsOnBoard(HoverCoord))
		{
			GM->UpdateHover(true, HoverCoord);
		}
		else
		{
			GM->UpdateHover(false, FHexCoord());
		}
	}
	else
	{
		GM->UpdateHover(false, FHexCoord());
	}

	// 左键点格子
	if (WasInputKeyJustPressed(EKeys::LeftMouseButton) && bOnPlane)
	{
		const FHexCoord ClickCoord = Grid->WorldToHex(GroundPoint);
		if (Grid->IsOnBoard(ClickCoord))
		{
			GM->HandleTileClick(ClickCoord);
		}
	}

	// 数字键 1-6 选棋子
	static const FKey NumberKeys[6] = {
		EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six
	};
	for (int32 i = 0; i < 6; ++i)
	{
		if (WasInputKeyJustPressed(NumberKeys[i]))
		{
			GM->SelectUnit(i);
		}
	}

	// 键盘单步：方向键 + Q/E（六个方向）
	if (WasInputKeyJustPressed(EKeys::Up))    { GM->StepSelected(0, -1); }
	if (WasInputKeyJustPressed(EKeys::Down))  { GM->StepSelected(0, 1); }
	if (WasInputKeyJustPressed(EKeys::Left))  { GM->StepSelected(-1, 0); }
	if (WasInputKeyJustPressed(EKeys::Right)) { GM->StepSelected(1, 0); }
	if (WasInputKeyJustPressed(EKeys::Q))     { GM->StepSelected(-1, 1); }
	if (WasInputKeyJustPressed(EKeys::E))     { GM->StepSelected(1, -1); }
}

void AHexPlayerController::HexClickTile(int32 Q, int32 R)
{
	if (AHexGameMode* GM = GetHexGameMode())
	{
		GM->HandleTileClick(FHexCoord(Q, R));
	}
}

void AHexPlayerController::HexSelectUnit(int32 Index)
{
	if (AHexGameMode* GM = GetHexGameMode())
	{
		GM->SelectUnit(Index - 1);
	}
}
