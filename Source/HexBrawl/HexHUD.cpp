#include "HexHUD.h"

#include "HexGameMode.h"
#include "HexPlayerController.h"
#include "UI/HexMatchUI.h"
#include "Engine/Canvas.h"
#include "GameFramework/PlayerController.h"

void AHexHUD::DrawHUD()
{
	Super::DrawHUD();

	if (!Canvas)
	{
		return;
	}

	AHexGameMode* GM = GetWorld() ? Cast<AHexGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		return;
	}

	const FHexMatch& Match = GM->GetMatch();
	if (Match.PlayerCount == 0)
	{
		return;
	}

	FHexHoverTileInfo Hover;
	if (GM->HasHover())
	{
		Hover = Match.GetTileInfo(GM->GetHoverCoord(), 1);
	}

	float MX = 0.f;
	float MY = 0.f;
	HexUI::FHexUIState State;
	if (APlayerController* PC = GetOwningPlayerController())
	{
		PC->GetMousePosition(MX, MY);
		if (AHexPlayerController* HPC = Cast<AHexPlayerController>(PC))
		{
			State = HPC->UIState;
		}
	}

	HexUI::Draw(this, Match, 1, Hover, FVector2D(MX, MY), Canvas->SizeX, Canvas->SizeY, State);
}
