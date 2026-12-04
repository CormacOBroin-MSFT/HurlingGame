#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "HurlingHUD.generated.h"

UCLASS()
class AHurlingHUD final : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;
};
