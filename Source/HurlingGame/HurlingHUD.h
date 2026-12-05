#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "HurlingHUD.generated.h"

class UFont;

UCLASS()
class AHurlingHUD final : public AHUD
{
	GENERATED_BODY()

public:
	AHurlingHUD();
	virtual void DrawHUD() override;

private:
	UPROPERTY()
	TObjectPtr<UFont> BroadcastFont;
};
