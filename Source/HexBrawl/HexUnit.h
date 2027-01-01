#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HexGrid.h"
#include "HexUnit.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;

UCLASS()
class HEXBRAWL_API AHexUnit : public AActor
{
	GENERATED_BODY()

public:
	AHexUnit();

	virtual void Tick(float DeltaSeconds) override;

	void InitUnit(AHexGrid* InGrid, const FHexCoord& StartCoord, const FLinearColor& InColor, const FString& InLabel);

	/** 沿一串格子中心走过去（不含起点） */
	void FollowPath(const TArray<FHexCoord>& InPath);

	bool IsMoving() const { return PathIndex < Path.Num(); }
	FHexCoord GetCoord() const { return CurrentCoord; }
	const FString& GetLabel() const { return Label; }
	const FLinearColor& GetUnitColor() const { return UnitColor; }
	FVector GetStandLocation(const FHexCoord& C) const;

private:
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Visual;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> BodyMID;
	UPROPERTY() TObjectPtr<AHexGrid> Grid;

	TArray<FHexCoord> Path;
	int32 PathIndex = 0;
	FHexCoord CurrentCoord;
	FLinearColor UnitColor = FLinearColor::White;
	FString Label;
	float MoveSpeed = 900.f;   // 每秒 900 厘米 = 9 格
	float StandZ = 55.f;       // 棋子中心离地高度（tile 面在 z=0）
};
