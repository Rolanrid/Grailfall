#include "HexUnit.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

AHexUnit::AHexUnit()
{
	PrimaryActorTick.bCanEverTick = true;

	Visual = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Visual"));
	RootComponent = Visual;
	Visual->SetMobility(EComponentMobility::Movable);
	Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Visual->SetRelativeScale3D(FVector(0.55f, 0.55f, 1.0f));

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		Visual->SetStaticMesh(CubeMesh.Object);
	}

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> BaseMat(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (BaseMat.Succeeded())
	{
		Visual->SetMaterial(0, BaseMat.Object);
	}
}

void AHexUnit::InitUnit(AHexGrid* InGrid, const FHexCoord& StartCoord, const FLinearColor& InColor, const FString& InLabel)
{
	Grid = InGrid;
	CurrentCoord = StartCoord;
	UnitColor = InColor;
	Label = InLabel;

	if (Visual)
	{
		BodyMID = Visual->CreateDynamicMaterialInstance(0);
		if (BodyMID)
		{
			BodyMID->SetVectorParameterValue(FName(TEXT("Color")), UnitColor);
		}
	}

	SetActorLocation(GetStandLocation(CurrentCoord));
}

FVector AHexUnit::GetStandLocation(const FHexCoord& C) const
{
	const FVector Base = Grid ? Grid->TileToWorld(C) : FVector::ZeroVector;
	return FVector(Base.X, Base.Y, StandZ);
}

void AHexUnit::FollowPath(const TArray<FHexCoord>& InPath)
{
	Path = InPath;
	PathIndex = 0;
}

void AHexUnit::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!Grid || PathIndex >= Path.Num())
	{
		return;
	}

	const FVector Target = GetStandLocation(Path[PathIndex]);
	const FVector Current = GetActorLocation();
	const FVector Next = FMath::VInterpConstantTo(Current, Target, DeltaSeconds, MoveSpeed);
	SetActorLocation(Next);

	if (FVector::DistSquared(Next, Target) < 1.f)
	{
		CurrentCoord = Path[PathIndex];
		++PathIndex;
	}
}
