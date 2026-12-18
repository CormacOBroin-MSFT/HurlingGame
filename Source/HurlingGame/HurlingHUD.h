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
	/** PT P8b: where a world point sits on the radar (0..1, +X right, +Y down) for a camera looking along CameraYawDeg. The
	 *  radar turns with the camera, snapped to the pitch's axes: a camera looking along the pitch (Pro, End-to-End) gets
	 *  a portrait radar (bOutPortrait) with the end it faces at the top; a side-on one the landscape radar. */
	static FVector2D RadarUV(const FVector& World, double CameraYawDeg, bool& bOutPortrait);
	/** PT P8b: the Pro camera's off-screen sliotar arrow label with its distance from the hurler ("BALL • 34 m"). */
	static FString BallArrowLabel(double DistanceCm);

private:
	UPROPERTY()
	TObjectPtr<UFont> BroadcastFont;
};
