#include "HexPlayerController.h"

#include "HexGameMode.h"
#include "HexGrid.h"
#include "Engine/World.h"
#include "Map/HexMapGen.h"
#include "Combat/HexCombatBattle.h"
#include "Game/HexMatch.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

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
	if (!GM)
	{
		return;
	}
	FHexMatch& Match = GM->GetMatch();

	int32 ViewW = 0;
	int32 ViewH = 0;
	GetViewportSize(ViewW, ViewH);
	float MX = 0.f;
	float MY = 0.f;
	const bool bHasMouse = GetMousePosition(MX, MY);

	FVector GroundPoint;
	const bool bOnPlane = CursorToGround(GroundPoint);

	// 悬停高亮
	if (bOnPlane)
	{
		const FHexCoord HoverCoord = GM->WorldToHex(GroundPoint);
		if (GM->IsOnBoard(HoverCoord))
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

	// 鼠标移到屏幕边缘：平移镜头（RTS 式）
	if (ViewW > 0 && ViewH > 0 && bHasMouse)
	{
		const float Edge = 14.f;
		const float Speed = GM->GetCameraOrtho() * 0.9f * DeltaTime;
		float PanX = 0.f;
		float PanY = 0.f;
		if (MX <= Edge)      { PanY -= Speed; }
		if (MX >= ViewW - Edge) { PanY += Speed; }
		if (MY <= Edge)      { PanX += Speed; }
		if (MY >= ViewH - Edge) { PanX -= Speed; }
		if (PanX != 0.f || PanY != 0.f)
		{
			GM->PanCamera(PanX, PanY);
		}
	}

	// 鼠标滚轮缩放
	if (WasInputKeyJustPressed(EKeys::MouseScrollUp))
	{
		GM->ZoomCamera(-450.f);
	}
	if (WasInputKeyJustPressed(EKeys::MouseScrollDown))
	{
		GM->ZoomCamera(450.f);
	}

	// 左键：先判 UI，再落到棋盘
	if (WasInputKeyJustPressed(EKeys::LeftMouseButton) && bHasMouse)
	{
		const FVector2D MousePos(static_cast<float>(MX), static_cast<float>(MY));
		const HexUI::FHexUIHit Hit = HexUI::HitTest(MousePos, ViewW, ViewH, Match, 1, UIState);
		if (Hit.IsNone())
		{
			if (bOnPlane)
			{
				const FHexCoord ClickCoord = GM->WorldToHex(GroundPoint);
				if (GM->IsOnBoard(ClickCoord))
				{
					FHexMatchPlayer* P = Match.GetPlayer(1);
					bool bHandled = false;
					if (P)
					{
						// 部署落点模式
						if (bDeployPending && UIState.SelectedBenchIndex != INDEX_NONE
							&& P->Bench.IsValidIndex(UIState.SelectedBenchIndex)
							&& P->Bench[UIState.SelectedBenchIndex].Kind == EHexMatchBenchKind::Unit)
						{
							const int32 Uid = P->Bench[UIState.SelectedBenchIndex].Uid;
							if (Match.DeployUnit(1, Uid, ClickCoord))
							{
								bDeployPending = false;
								UIState.SelectedBenchIndex = INDEX_NONE;
							}
							bHandled = true;
						}
						if (!bHandled)
						{
							// 点己方单位 → 选中；否则让已选中的单位移动过去
							int32 FoundUid = INDEX_NONE;
							if (P->MasterUid != INDEX_NONE && P->MasterCoord == ClickCoord) { FoundUid = P->MasterUid; }
							if (P->bHasServant && !P->Servant.State.bPermanentlyDead && P->Servant.Coord == ClickCoord) { FoundUid = P->Servant.Uid; }
							for (const FHexMatchUnit& U : P->Units)
							{
								if (U.bDeployed && U.Coord == ClickCoord) { FoundUid = U.Uid; }
							}
							if (FoundUid != INDEX_NONE)
							{
								SelectedFieldUid = FoundUid;
							}
							else if (SelectedFieldUid != INDEX_NONE)
							{
								Match.SetMoveIntent(1, SelectedFieldUid, ClickCoord);
							}
						}
					}
				}
			}
		}
		else
		{
			switch (Hit.Kind)
			{
			case HexUI::EHexUIHitKind::ShopBuy:
				Match.BuyOffer(1, Hit.Index);
				UIState.SelectedBenchIndex = INDEX_NONE;
				bDeployPending = false;
				break;
			case HexUI::EHexUIHitKind::ShopRefresh:
				Match.RefreshShop(1);
				break;
			case HexUI::EHexUIHitKind::BenchSlot:
				UIState.SelectedBenchIndex = Hit.Index;
				bDeployPending = false;
				break;
			case HexUI::EHexUIHitKind::Deploy:
				if (UIState.SelectedBenchIndex != INDEX_NONE)
				{
					if (const FHexMatchPlayer* P = Match.GetPlayer(1))
					{
						if (P->Bench.IsValidIndex(UIState.SelectedBenchIndex) && P->Bench[UIState.SelectedBenchIndex].Kind == EHexMatchBenchKind::Unit)
						{
							bDeployPending = true;
						}
					}
				}
				break;
			case HexUI::EHexUIHitKind::Sell:
				if (UIState.SelectedBenchIndex != INDEX_NONE)
				{
					if (Match.SellBenchItem(1, UIState.SelectedBenchIndex))
					{
						UIState.SelectedBenchIndex = INDEX_NONE;
						bDeployPending = false;
					}
				}
				break;
			case HexUI::EHexUIHitKind::EventOption:
			case HexUI::EHexUIHitKind::EventConfirm:
				Match.ChoosePendingEvent(1, Hit.Index);
				UIState.SelectedBenchIndex = INDEX_NONE;
				break;
			case HexUI::EHexUIHitKind::Help:
				UIState.bShowHelp = !UIState.bShowHelp;
				break;
			case HexUI::EHexUIHitKind::HelpClose:
				UIState.bShowHelp = false;
				break;
			case HexUI::EHexUIHitKind::Minimap:
				break;
			default:
				break;
			}
		}
	}

	// 右键：卖掉选中的备战格
	if (WasInputKeyJustPressed(EKeys::RightMouseButton) && bHasMouse && UIState.SelectedBenchIndex != INDEX_NONE)
	{
		const FVector2D MousePos(static_cast<float>(MX), static_cast<float>(MY));
		const HexUI::FHexUIHit Hit = HexUI::HitTest(MousePos, ViewW, ViewH, Match, 1, UIState);
		if (Hit.Kind == HexUI::EHexUIHitKind::BenchSlot)
		{
			UIState.SelectedBenchIndex = Hit.Index;
			if (Match.SellBenchItem(1, Hit.Index))
			{
				UIState.SelectedBenchIndex = INDEX_NONE;
				bDeployPending = false;
			}
		}
	}

	// 热键：D 刷新 / R 部署 / X 出售 / Esc 清选中 / F1 帮助 / 空格 就绪
	if (WasInputKeyJustPressed(EKeys::D)) { Match.RefreshShop(1); }
	if (WasInputKeyJustPressed(EKeys::R))
	{
		if (UIState.SelectedBenchIndex != INDEX_NONE)
		{
			if (const FHexMatchPlayer* P = Match.GetPlayer(1))
			{
				if (P->Bench.IsValidIndex(UIState.SelectedBenchIndex) && P->Bench[UIState.SelectedBenchIndex].Kind == EHexMatchBenchKind::Unit)
				{
					bDeployPending = !bDeployPending;
				}
			}
		}
	}
	if (WasInputKeyJustPressed(EKeys::X))
	{
		if (UIState.SelectedBenchIndex != INDEX_NONE && Match.SellBenchItem(1, UIState.SelectedBenchIndex))
		{
			UIState.SelectedBenchIndex = INDEX_NONE;
			bDeployPending = false;
		}
	}
	if (WasInputKeyJustPressed(EKeys::G))
	{
		// 收回：把当前选中的己方场上单位退回备战栏（P1）
		if (SelectedFieldUid != INDEX_NONE && Match.RecoverUnit(1, SelectedFieldUid))
		{
			SelectedFieldUid = INDEX_NONE;
		}
	}
	if (WasInputKeyJustPressed(EKeys::Escape))
	{
		UIState.SelectedBenchIndex = INDEX_NONE;
		UIState.bShowHelp = false;
		bDeployPending = false;
		SelectedFieldUid = INDEX_NONE;
	}
	if (WasInputKeyJustPressed(EKeys::F1)) { UIState.bShowHelp = !UIState.bShowHelp; }
	if (WasInputKeyJustPressed(EKeys::SpaceBar)) { Match.SetReady(1, true); }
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

void AHexPlayerController::HexSelfTest()
{
	FString Report;

	// ---- 地图生成：固定 seed 冒烟 ----
	FHexMapGenerator Gen;
	FHexMapGenOptions Opts;
	const FHexMapGenResult Map = Gen.GenerateMap(20260101, Opts);
	Report += TEXT("=== HexBrawl self test ===\n");
	Report += Map.DescribeSummary() + TEXT("\n");
	Report += FString::Printf(TEXT("Tiles=%d Regions=%d HasGrail=%d DestroyR4=%d AirdropR6=%d\n"),
		Map.NumTiles(), Map.NumRegions(), Map.HasGrailTile() ? 1 : 0,
		Map.GetTilesDestroyedAtRound(4).Num(), Map.HasAirdropAtRound(6) ? 1 : 0);

	const FHexMapGenResult Map2 = Gen.GenerateMap(20260101, Opts);
	Report += FString::Printf(TEXT("Deterministic=%d\n"), Map2.DescribeSummary() == Map.DescribeSummary() ? 1 : 0);

	// ---- 自动战斗：两个常规单位互相打 ----
	FHexCombatSettings CS;
	CS.TimeLimitSeconds = 5.f;
	CS.FixedTimeStepSeconds = 0.05f;
	CS.bShuffleActivationOrder = false;

	TArray<FHexCombatUnit> Units;
	FHexCombatUnit A;
	A.UnitId = 1; A.OwnerPlayerId = 1; A.Kind = EHexCombatUnitKind::Regular;
	A.Position = FVector2D(0.0, 0.0); A.HP = 30.f; A.MaxHP = 30.f; A.ATK = 10.f; A.Range = 200.f; A.VisionRadius = 600.f;
	Units.Add(A);
	FHexCombatUnit B;
	B.UnitId = 2; B.OwnerPlayerId = 2; B.Kind = EHexCombatUnitKind::Regular;
	B.Position = FVector2D(300.0, 0.0); B.HP = 30.f; B.MaxHP = 30.f; B.ATK = 10.f; B.Range = 200.f; B.VisionRadius = 600.f;
	Units.Add(B);

	const FHexCombatResult CR = HexCombat::ExecuteBattle(Units, CS, 7);
	FString States;
	for (const FHexCombatUnitResult& UR : CR.Units)
	{
		States += FString::Printf(TEXT("[id=%d hp=%.0f state=%d atk=%d] "), UR.UnitId, UR.RemainingHP, (int32)UR.EndState, UR.Attacks);
	}
	Report += FString::Printf(TEXT("Combat ticks=%d elapsed=%.2f events=%d %s\n"), CR.TickCount, CR.ElapsedSeconds, CR.Events.Num(), *States);

	// ---- 六 bot 无人值守整局 + 确定性 ----
	for (int32 Run = 0; Run < 2; ++Run)
	{
		FHexMatch M;
		FHexMatchStartParams P;
		P.Seed = 20260101;
		P.PlayerCount = 6;
		if (!M.StartMatch(P))
		{
			Report += TEXT("Match start failed\n");
			break;
		}
		int32 Steps = 0;
		while (!M.IsGameOver() && Steps < 5000)
		{
			if (!M.AutoPlayStep(1000.f))
			{
				break;
			}
			++Steps;
		}
		Report += FString::Printf(TEXT("Match run%d: gameOver=%d rounds=%d victory=%d winner=%d steps=%d\n"),
			Run, M.IsGameOver() ? 1 : 0, M.Result.Rounds, (int32)M.VictoryType, M.WinnerSeat, Steps);
		if (Run == 0)
		{
			for (const FHexMatchPlayerResult& PR : M.Result.Players)
			{
				Report += FString::Printf(TEXT("  seat%d %s servant=%s rank=%d cup=%d mana=%d lv=%d hp=%d\n"),
					PR.Seat, *PR.Agent, *PR.ServantId, PR.Rank, PR.bWonCup ? 1 : 0, PR.FinalMana, PR.FinalLevel, PR.FinalHp);
			}
		}
	}

	const FString OutPath = FPaths::ProjectDir() / TEXT("TestData/selftest_report.txt");
	FFileHelper::SaveStringToFile(Report, *OutPath);
	UE_LOG(LogTemp, Display, TEXT("%s"), *Report);
}

static FString HexRulesTogglesJson(const FHexRules& R)
{
	TArray<FString> Parts;
#define HB_TOGGLE(F) Parts.Add(FString::Printf(TEXT("\"%s\":%s"), TEXT(#F), R.F ? TEXT("true") : TEXT("false")))
	HB_TOGGLE(bEnableAirdrop);
	HB_TOGGLE(bEnableAirdropMonsters);
	HB_TOGGLE(bEnableAirdropCellMarking);
	HB_TOGGLE(bEnableCellDestruction);
	HB_TOGGLE(bEnableGrail);
	HB_TOGGLE(bEnableGrailPush);
	HB_TOGGLE(bEnableEvents);
	HB_TOGGLE(bEnableResourceCells);
	HB_TOGGLE(bEnableTerrainHeight);
	HB_TOGGLE(bEnableFogOfWar);
	HB_TOGGLE(bEnableMasterReveal);
	HB_TOGGLE(bEnableMasterDetection);
	HB_TOGGLE(bEnableSeizure);
	HB_TOGGLE(bRequireActiveRevealForSeizure);
	HB_TOGGLE(bEnableSpiritForm);
	HB_TOGGLE(bEnableSpiritHunt);
	HB_TOGGLE(bEnableCommandSpell);
	HB_TOGGLE(bEnableShop);
	HB_TOGGLE(bEnableServantQuests);
	HB_TOGGLE(bEnableServants);
	HB_TOGGLE(bEnableRegionBuff);
	HB_TOGGLE(bEnableRegionShare);
	HB_TOGGLE(bEnableInterest);
	HB_TOGGLE(bEnableMasterRegen);
	HB_TOGGLE(bEnableAlliance);
	HB_TOGGLE(bAllowFixedTeams);
	HB_TOGGLE(bEnableBotPlayers);
	HB_TOGGLE(bEnableHardRoundCap);
	HB_TOGGLE(bEnableAutoBattle);
	HB_TOGGLE(bEnablePvE);
	HB_TOGGLE(bEnablePvP);
	HB_TOGGLE(bDestructionOuterToGrail);
	HB_TOGGLE(bDestructionRequireGrailConnectivity);
	HB_TOGGLE(bDestructionKeepConnectedSkeleton);
	HB_TOGGLE(bSpawnCandidateAtSkeletonTip);
#undef HB_TOGGLE
	return TEXT("{") + FString::Join(Parts, TEXT(",")) + TEXT("}");
}

static void HexProvenance(FString& OutCommit, bool& bOutDirty)
{
	OutCommit = TEXT("unknown");
	bOutDirty = true;
	int32 RC = 0;
	FString Out;
	FString Err;
	const FString Dir = FPaths::ProjectDir();
	if (FPlatformProcess::ExecProcess(TEXT("git"), TEXT("rev-parse --short HEAD"), &RC, &Out, &Err, *Dir) && RC == 0)
	{
		Out.TrimStartAndEndInline();
		if (Out.Len() > 0)
		{
			OutCommit = Out;
		}
	}
	RC = 0; Out.Reset(); Err.Reset();
	if (FPlatformProcess::ExecProcess(TEXT("git"), TEXT("status --porcelain"), &RC, &Out, &Err, *Dir) && RC == 0)
	{
		Out.TrimStartAndEndInline();
		bOutDirty = Out.Len() > 0;
	}
}

void AHexPlayerController::HexAutoGames(int32 Count, int32 Seed)
{
	HexAutoGamesInternal(Count, Seed, TEXT("baseline"));
}

void AHexPlayerController::HexAutoGamesDesign(int32 Count, int32 Seed, const FString& Design)
{
	HexAutoGamesInternal(Count, Seed, Design);
}

void AHexPlayerController::HexAutoGamesInternal(int32 Count, int32 Seed, const FString& Design)
{
	const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
	const uint32 Pid = FPlatformProcess::GetCurrentProcessId();
	const FString RunId = FString::Printf(TEXT("%s-%u"), *Stamp, Pid);
	const FString OutPath = FPaths::ProjectDir() / FString::Printf(TEXT("TestData/results_%s.jsonl"), *RunId);

	FString Commit;
	bool bDirty = true;
	HexProvenance(Commit, bDirty);

	FString All;
	int32 ValidGames = 0;
	const FName ServantRotation[3] = { FName(TEXT("Servant_Saber")), FName(TEXT("Servant_Lancer")), FName(TEXT("Servant_Caster")) };
	const bool bServantRotate = Design.Equals(TEXT("servant-rotate"), ESearchCase::IgnoreCase);
	const bool bSeatMirror = Design.Equals(TEXT("seat-mirror"), ESearchCase::IgnoreCase);

	for (int32 i = 0; i < Count; ++i)
	{
		FHexMatch M;
		FHexMatchStartParams P;
		P.Seed = Seed + i;
		P.PlayerCount = 6;
		static const TCHAR* AgentNames[6] = { TEXT("阿誊"), TEXT("烛"), TEXT("罗盘"), TEXT("刃"), TEXT("绘"), TEXT("秤") };
		P.PlayerNames = { AgentNames[0], AgentNames[1], AgentNames[2], AgentNames[3], AgentNames[4], AgentNames[5] };
		if (bServantRotate)
		{
			// 每局三从者各两份，逐局轮换席位
			P.FixedServantIds.SetNum(6);
			for (int32 SeatIdx = 0; SeatIdx < 6; ++SeatIdx)
			{
				P.FixedServantIds[SeatIdx] = ServantRotation[(SeatIdx + i) % 3];
			}
		}
		else if (bSeatMirror)
		{
			// 席位镜像：一局六席全用同一个从者，逐局轮换三名从者，用来隔离席位效应
			P.FixedServantIds.Init(ServantRotation[i % 3], 6);
		}
		if (!M.StartMatch(P))
		{
			continue;
		}
		int32 Steps = 0;
		bool bStuck = false;
		while (!M.IsGameOver() && Steps < 20000)
		{
			if (!M.AutoPlayStep(1000.f)) { bStuck = true; break; }
			++Steps;
		}
		const bool bOk = M.IsGameOver();
		if (bOk && M.Result.bValidForBalance) { ++ValidGames; }

		const FString TogglesJson = HexRulesTogglesJson(M.Rules);
		const FString DesignOut = Design.Replace(TEXT("\""), TEXT("'"));
		const FString OverridesJson = FString::Printf(TEXT("{\"SpawnCandidateMinSeparation\":%d}"), M.Rules.SpawnCandidateMinSeparation);
		FString Line = FString::Printf(TEXT("{\"gameId\":\"%s-g%d\",\"runId\":\"%s\",\"date\":\"%s\",\"seed\":%d,\"mode\":\"auto\",\"commit\":\"%s\",\"worktreeDirty\":%s,\"build\":\"Development\",\"rulesVersion\":\"v0.1\",\"design\":\"%s\",\"toggles\":%s,\"ruleOverrides\":%s,\"rounds\":%d,\"victory\":{\"type\":\"%s\",\"winnerSeat\":%d,\"round\":%d},\"validForBalance\":%s,\"stuck\":%s,\"players\":["),
			*RunId, Seed + i,
			*RunId,
			*FDateTime::Now().ToIso8601(),
			Seed + i,
			*Commit,
			bDirty ? TEXT("true") : TEXT("false"),
			*DesignOut,
			*TogglesJson,
			*OverridesJson,
			M.Result.Rounds,
			HexVictoryTypeName(M.Result.VictoryType),
			M.Result.WinnerSeat,
			M.Result.Rounds,
			(M.Result.bValidForBalance && !bStuck) ? TEXT("true") : TEXT("false"),
			bStuck ? TEXT("true") : TEXT("false"));

		for (int32 pi = 0; pi < M.Result.Players.Num(); ++pi)
		{
			const FHexMatchPlayerResult& PR = M.Result.Players[pi];
			if (pi > 0) { Line += TEXT(","); }
			const TCHAR* AgentName = AgentNames[FMath::Clamp(PR.Seat - 1, 0, 5)];
			Line += FString::Printf(TEXT("{\"seat\":%d,\"agent\":\"%s\",\"master\":\"%s\",\"servant\":\"%s\",\"rank\":%d,\"wonCup\":%s,\"finalMana\":%d,\"finalLevel\":%d,\"finalHp\":%d,\"finalCharm\":%d,\"commandSpellsUsed\":%d,\"eliminatedRound\":%d}"),
				PR.Seat, AgentName, *PR.MasterId, *PR.ServantId, PR.Rank, PR.bWonCup ? TEXT("true") : TEXT("false"),
				PR.FinalMana, PR.FinalLevel, PR.FinalHp, PR.FinalCharm, PR.CommandSpellsUsed, PR.EliminatedRound);
		}
		Line += TEXT("]}\n");
		All += Line;
	}
	FFileHelper::SaveStringToFile(All, *OutPath);
	UE_LOG(LogTemp, Display, TEXT("HexAutoGames: %d games, %d valid design=%s -> %s"), Count, ValidGames, *Design, *OutPath);
}
