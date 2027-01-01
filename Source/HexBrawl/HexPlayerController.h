#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "UI/HexMatchUI.h"
#include "HexPlayerController.generated.h"

class AHexGameMode;

UCLASS()
class HEXBRAWL_API AHexPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AHexPlayerController();

	virtual void BeginPlay() override;
	virtual void PlayerTick(float DeltaTime) override;

	/** 控制台调试：HexClickTile 2 0 —— 直接当作点了 (q=2, r=0) 那一格 */
	UFUNCTION(Exec)
	void HexClickTile(int32 Q, int32 R);

	/** 控制台调试：HexSelectUnit 3 —— 选中 3 号（1..6） */
	UFUNCTION(Exec)
	void HexSelectUnit(int32 Index);

	/** 控制台调试：跑一遍地图生成 & 战斗模块的冒烟自检，结果写到 TestData/selftest_report.txt */
	UFUNCTION(Exec)
	void HexSelfTest();

	/** 控制台自动对局：跑 Count 局全 bot 对局（种子 Seed+i），每局一行 JSONL 写到 TestData/results_*.jsonl */
	UFUNCTION(Exec)
	void HexAutoGames(int32 Count, int32 Seed);

	/** 带夹具设计的自动对局：Design 可为 baseline / servant-rotate / seat-mirror（后两者每局每席固定轮转三名从者，各两次） */
	UFUNCTION(Exec)
	void HexAutoGamesDesign(int32 Count, int32 Seed, const FString& Design);

	/** 玩家（座位 1）的 UI 侧状态：选中的备战格、帮助遮罩等 */
	HexUI::FHexUIState UIState;
	/** 部署落点模式：点「部署」后为 true，下一次点棋盘格会尝试 DeployUnit */
	bool bDeployPending = false;
	/** 当前选中的场上单位 Uid（御主/从者/常规弈子） */
	int32 SelectedFieldUid = INDEX_NONE;

private:
	void HexAutoGamesInternal(int32 Count, int32 Seed, const FString& Design);
	AHexGameMode* GetHexGameMode() const;
	bool CursorToGround(FVector& OutPoint) const;
};
