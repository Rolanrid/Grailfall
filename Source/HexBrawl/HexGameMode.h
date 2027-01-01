#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "HexGrid.h"
#include "HexGameMode.generated.h"

class AHexUnit;
class ACameraActor;

/**
 * 六角混战 · 原型 GameMode
 * 负责搭出：俯视正交相机、六边形棋盘、六个角上的六枚棋子。
 * 玩家点格子让选中的棋子走过去；输入在 AHexPlayerController 里。
 */
UCLASS()
class HEXBRAWL_API AHexGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AHexGameMode();

	virtual void StartPlay() override;

	/** 玩家点了一个六角格：点棋子 → 选中；点空格 → 选中的棋子寻路过去 */
	void HandleTileClick(const FHexCoord& Coord);

	/** 鼠标悬停的格子（bValid=false 表示没悬停在棋盘上） */
	void UpdateHover(bool bValid, const FHexCoord& Coord);

	void SelectUnit(int32 Index);

	/** 键盘单步：把选中的棋子往相邻格走一格 */
	void StepSelected(int32 DQ, int32 DR);

	int32 GetSelectedUnit() const { return SelectedUnit; }
	const TArray<TObjectPtr<AHexUnit>>& GetUnits() const { return Units; }
	AHexGrid* GetGrid() const { return Grid; }

private:
	void BuildWorld();
	void SpawnGround();
	void SpawnLight();
	void SpawnCamera();
	void SpawnUnits();
	void RefreshHighlights();

	bool FindPath(const FHexCoord& From, const FHexCoord& To, TArray<FHexCoord>& OutPath) const;
	bool IsOccupied(const FHexCoord& C) const;
	int32 FindUnitAt(const FHexCoord& C) const;

	UPROPERTY() TObjectPtr<AHexGrid> Grid;
	UPROPERTY() TArray<TObjectPtr<AHexUnit>> Units;
	UPROPERTY() TObjectPtr<ACameraActor> BoardCamera;

	int32 SelectedUnit = 0;
	bool bHasHover = false;
	FHexCoord HoverCoord;

	static constexpr int32 BoardRadius = 5;
};
