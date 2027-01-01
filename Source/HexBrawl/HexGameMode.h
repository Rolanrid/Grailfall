#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "HexGrid.h"
#include "Map/HexMapGen.h"
#include "Game/HexMatch.h"
#include "HexGameMode.generated.h"

class AHexUnit;
class ACameraActor;
class AHexMapView;

/**
 * 六角混战 · 原型 GameMode
 * 千格地图（AHexMapView）+ 俯视正交相机 + 六个区域的六枚棋子。
 * 玩家点格子让选中的棋子寻路走过去；输入在 AHexPlayerController 里。
 */
UCLASS()
class HEXBRAWL_API AHexGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AHexGameMode();

	virtual void StartPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	void HandleTileClick(const FHexCoord& Coord);
	void UpdateHover(bool bValid, const FHexCoord& Coord);
	void SelectUnit(int32 Index);
	void StepSelected(int32 DQ, int32 DR);

	int32 GetSelectedUnit() const { return SelectedUnit; }
	const TArray<TObjectPtr<AHexUnit>>& GetUnits() const { return Units; }
	AHexGrid* GetGrid() const { return Grid; }
	const FHexMapGenResult& GetMap() const { return MapData; }
	AHexMapView* GetMapView() const { return MapView; }
	FHexMatch& GetMatch() { return Match; }
	const FHexMatch& GetMatch() const { return Match; }

	// 地图查询（PlayerController / HUD 用）
	bool IsOnBoard(const FHexCoord& C) const { return MapData.IsOnMap(C); }
	FVector TileToWorld(const FHexCoord& C) const;
	FHexCoord WorldToHex(const FVector& WorldPos) const;
	void GetNeighbors(const FHexCoord& C, TArray<FHexCoord>& OutNeighbors) const { MapData.GetNeighbors(C, OutNeighbors); }

	bool HasHover() const { return bHasHover; }
	const FHexCoord& GetHoverCoord() const { return HoverCoord; }

	// 相机
	void PanCamera(float DX, float DY);
	void ZoomCamera(float Delta);
	float GetCameraOrtho() const { return CameraOrthoWidth; }

	static constexpr int32 GameSeed = 20260101;

private:
	void BuildWorld();
	void SpawnLight();
	void SpawnCamera();
	void SpawnUnits();
	void RefreshHighlights();
	void ApplyCamera();

	/** 对局：启动 match（当前为全 bot 观战演示），每帧推进并同步棋子 */
	void StartMatchDemo();
	void TickMatch(float DeltaSeconds);
	void SyncTokens();

	FHexMatch Match;
	float AutoStepAccum = 0.f;
	UPROPERTY() TMap<int32, TObjectPtr<AHexUnit>> Tokens;

	bool FindPath(const FHexCoord& From, const FHexCoord& To, TArray<FHexCoord>& OutPath) const;
	bool IsOccupied(const FHexCoord& C) const;
	int32 FindUnitAt(const FHexCoord& C) const;

	UPROPERTY() TObjectPtr<AHexGrid> Grid;        // 只作 TileToWorld 助手，不建演示盘
	UPROPERTY() TObjectPtr<AHexMapView> MapView;  // 千格地图视图
	UPROPERTY() TArray<TObjectPtr<AHexUnit>> Units;
	UPROPERTY() TObjectPtr<ACameraActor> BoardCamera;

	FHexMapGenResult MapData;

	int32 SelectedUnit = 0;
	bool bHasHover = false;
	FHexCoord HoverCoord;

	float CameraOrthoWidth = 7600.f;
	FVector CameraCenter = FVector(0.f, 0.f, 2600.f);
};
