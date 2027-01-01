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

	float Y = 18.f;
	DrawText(TEXT("六角混战 · 原型 v0.2（千格地图）"), TitleColor, 28.f, Y, Font, 1.35f); Y += 36.f;

	DrawText(TEXT("左键点六角格：让选中的棋子寻路走过去    左键点棋子所在格：选中它    键盘 1-6：选棋子"), HintColor, 28.f, Y, Font, 1.0f); Y += 22.f;
	DrawText(TEXT("方向键 / Q E：单步走一格    滚轮：缩放    鼠标贴屏幕边缘：平移镜头"), HintColor, 28.f, Y, Font, 1.0f); Y += 26.f;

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
		DrawText(Status, TextColor, 28.f, Y, Font, 1.15f);
	}
	else
	{
		DrawText(TEXT("当前没有选中棋子"), HintColor, 28.f, Y, Font, 1.15f);
	}
	Y += 26.f;

	// 悬停格信息：区域类型 / 格型 / 事件类型 / 高度
	if (GM->HasHover())
	{
		const FHexCoord C = GM->GetHoverCoord();
		const FHexMapGenResult& M = GM->GetMap();
		const FHexTile* Tile = M.FindTile(C);
		const FHexRegion* Region = M.FindRegion(C);
		if (Tile && Region)
		{
			FString Info = FString::Printf(TEXT("悬停 (%d,%d)  %s · %s · 高度 %d"),
				C.Q, C.R,
				Region->Type == EHexRegionType::Grail ? TEXT("圣杯区") : HexMapText::RegionTypeName(Region->Type),
				HexMapText::TileKindName(Tile->Kind),
				Tile->Height);
			if (Tile->Kind == EHexTileKind::Event && Tile->EventType != EHexEventType::None)
			{
				Info += FString::Printf(TEXT("（%s）"), HexMapText::EventTypeName(Tile->EventType));
			}
			const FLinearColor HoverColor(0.95f, 0.9f, 0.62f, 1.f);
			DrawText(Info, HoverColor, 28.f, Y, Font, 1.15f);
		}
	}
	Y += 26.f;

	// 对局状态（当前：全 bot 观战演示）
	const FHexMatch& M = GM->GetMatch();
	if (M.PlayerCount > 0 && M.Round > 0)
	{
		const FLinearColor MatchColor(0.95f, 0.85f, 0.55f, 1.f);
		if (M.IsGameOver())
		{
			DrawText(FString::Printf(TEXT("对局结束：%s  胜者 %d号"), HexVictoryTypeName(M.VictoryType), M.WinnerSeat), MatchColor, 28.f, Y, Font, 1.15f);
		}
		else
		{
			DrawText(FString::Printf(TEXT("对局：第 %d 回合 · %s · 剩余 %.0f 秒"), M.Round, HexMatchPhaseName(M.Phase), M.RemainingSeconds), MatchColor, 28.f, Y, Font, 1.15f);
		}
		Y += 24.f;
		if (const FHexMatchPlayer* P = M.GetPlayer(1))
		{
			DrawText(FString::Printf(TEXT("1号：魔力 %d  等级 %d  经验 %d  魅力 %d  御主HP %.0f  令咒 %d/3"), P->Mana, P->Level, P->Exp, P->Charm, P->MasterHP, P->CommandSpells), HintColor, 28.f, Y, Font, 1.0f);
		}
	}
}
