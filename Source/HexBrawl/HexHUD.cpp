#include "HexHUD.h"

#include "HexGameMode.h"
#include "HexUnit.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"

void AHexHUD::DrawHUD()
{
	Super::DrawHUD();

	if (!Canvas)
	{
		return;
	}

	UFont* Font = GEngine ? GEngine->GetMediumFont() : nullptr;
	const FLinearColor TitleColor(0.92f, 0.96f, 1.0f, 1.f);
	const FLinearColor HintColor(0.66f, 0.78f, 0.86f, 1.f);

	float Y = 24.f;
	DrawText(TEXT("六角混战 · 原型 v0.1"), TitleColor, 28.f, Y, Font, 1.5f); Y += 42.f;

	DrawText(TEXT("左键点六角格：让选中的棋子走过去（自动绕开别的棋子）"), HintColor, 28.f, Y, Font, 1.15f); Y += 26.f;
	DrawText(TEXT("左键点棋子所在格：选中它    键盘 1-6：选棋子    方向键 / Q E：单步走一格"), HintColor, 28.f, Y, Font, 1.15f); Y += 30.f;

	AHexGameMode* GM = GetWorld() ? Cast<AHexGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		return;
	}

	const TArray<TObjectPtr<AHexUnit>>& Units = GM->GetUnits();
	const int32 Sel = GM->GetSelectedUnit();
	if (Units.IsValidIndex(Sel) && Units[Sel])
	{
		const AHexUnit* U = Units[Sel];
		const FLinearColor UC = U->GetUnitColor();
		const FLinearColor TextColor(0.55f + UC.R * 0.45f, 0.55f + UC.G * 0.45f, 0.55f + UC.B * 0.45f, 1.f);
		const FString State = U->IsMoving() ? TEXT("（走路中）") : TEXT("");
		const FHexCoord C = U->GetCoord();
		const FString Status = FString::Printf(TEXT("当前选中：%s   格子 (q=%d, r=%d) %s"), *U->GetLabel(), C.Q, C.R, *State);
		DrawText(Status, TextColor, 28.f, Y, Font, 1.25f);
	}
	else
	{
		DrawText(TEXT("当前没有选中棋子"), HintColor, 28.f, Y, Font, 1.25f);
	}
}
