#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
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

private:
	AHexGameMode* GetHexGameMode() const;
	bool CursorToGround(FVector& OutPoint) const;
};
