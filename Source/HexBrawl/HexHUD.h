#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "HexHUD.generated.h"

UCLASS()
class HEXBRAWL_API AHexHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;
};
