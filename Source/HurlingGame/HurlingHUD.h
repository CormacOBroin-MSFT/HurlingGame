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

	/** PT P8a: a world direction on screen for a camera looking along CameraYawDeg (+X right, +Y down, ground plane), so the
	 *  wind arrow and the Shot Lab prompt read in the camera's actual frame for every camera and half. */
	static FVector2D WorldDirectionOnScreen(const FVector& WorldDirection, double CameraYawDeg);
	/** The Shot Lab prompt toward the attacking goal (Attack = +1 / -1) for a camera looking along CameraYawDeg. */
	static const TCHAR* AimPrompt(double Attack, double CameraYawDeg);

private:
	UPROPERTY()
	TObjectPtr<UFont> BroadcastFont;
};
