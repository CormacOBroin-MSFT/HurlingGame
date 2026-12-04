#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "HurlingLookSettings.generated.h"

// Match presentation settings live in Config/DefaultGame.ini under
// [/Script/HurlingGame.HurlingLookSettings]; override one value for a single launch with, for example,
//   -ini:Game:[/Script/HurlingGame.HurlingLookSettings]:BroadcastFov=32
// (Tools/Capture-Ashfield.ps1 passes such overrides through -ExtraArgs, which is how variants are compared).
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Hurling Look"))
class UHurlingLookSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	// Camera: a long lens from a gantry, further back and lower than a game camera, so the stand fills the background.
	UPROPERTY(Config, EditAnywhere, Category = "Camera", meta = (ClampMin = "12", ClampMax = "90"))
	float BroadcastFov = 64.f;

	// Spring-arm length in centimetres from the focus point to the lens.
	UPROPERTY(Config, EditAnywhere, Category = "Camera", meta = (ClampMin = "800"))
	float BroadcastDistance = 2380.f;

	// Degrees below the horizon; negative looks down.
	UPROPERTY(Config, EditAnywhere, Category = "Camera", meta = (ClampMin = "-60", ClampMax = "0"))
	float BroadcastPitch = -21.f;

	// Limit on extra pitch as the gantry camera moves behind the near stand.
	UPROPERTY(Config, EditAnywhere, Category = "Camera", meta = (ClampMin = "0", ClampMax = "40"))
	float NearStandRaise = 17.f;

	// Where the camera looks relative to the player: ahead (+X), toward the far touchline (-Y) and up.
	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	FVector FocusOffset = FVector(410, -120, 55);

	// Scales the ball's influence on framing without changing the amount of camera lag.
	UPROPERTY(Config, EditAnywhere, Category = "Camera", meta = (ClampMin = "0", ClampMax = "1.5"))
	float BallFollow = 1.f;

	UPROPERTY(Config, EditAnywhere, Category = "Camera", meta = (ClampMin = "0.5", ClampMax = "20"))
	float CameraLagSpeed = 5.5f;

	// Sun and sky.
	UPROPERTY(Config, EditAnywhere, Category = "Lighting")
	float SunIntensity = 2.35f;

	// Degrees above the horizon.
	UPROPERTY(Config, EditAnywhere, Category = "Lighting", meta = (ClampMin = "8", ClampMax = "80"))
	float SunElevation = 55.f;

	// World yaw the light travels toward; the broadcast camera looks along -Y (yaw -90).
	UPROPERTY(Config, EditAnywhere, Category = "Lighting")
	float SunAzimuth = -65.f;

	UPROPERTY(Config, EditAnywhere, Category = "Lighting", meta = (ClampMin = "0.1", ClampMax = "12"))
	float SunSourceAngle = 3.f;

	UPROPERTY(Config, EditAnywhere, Category = "Lighting")
	FColor SunColor = FColor(255, 249, 238);

	UPROPERTY(Config, EditAnywhere, Category = "Lighting", meta = (ClampMin = "0", ClampMax = "6"))
	float SkyLightIntensity = 1.05f;

	UPROPERTY(Config, EditAnywhere, Category = "Lighting")
	bool bUseOvercastCubemap = true;

	// Screen-space contact shadow length on the sun, so hurlers sit on the grass.
	UPROPERTY(Config, EditAnywhere, Category = "Lighting", meta = (ClampMin = "0", ClampMax = "1"))
	float ContactShadowLength = 0.f;

	// Overcast Irish daylight: 0 is a clear sky, 1 a heavy grey cover.
	UPROPERTY(Config, EditAnywhere, Category = "Lighting", meta = (ClampMin = "0", ClampMax = "1"))
	float CloudCover = 0.25f;

	UPROPERTY(Config, EditAnywhere, Category = "Lighting", meta = (ClampMin = "0", ClampMax = "0.02"))
	float HazeDensity = .0022f;

	// Post-process: a fixed exposure (the project has auto exposure off) and a restrained TV grade.
	UPROPERTY(Config, EditAnywhere, Category = "PostProcess", meta = (ClampMin = "-6", ClampMax = "6"))
	float ExposureBias = 0.f;

	UPROPERTY(Config, EditAnywhere, Category = "PostProcess", meta = (ClampMin = "0", ClampMax = "2"))
	float Bloom = .32f;

	UPROPERTY(Config, EditAnywhere, Category = "PostProcess", meta = (ClampMin = "0", ClampMax = "1"))
	float Vignette = .28f;

	UPROPERTY(Config, EditAnywhere, Category = "PostProcess", meta = (ClampMin = "0", ClampMax = "2"))
	float Saturation = 1.07f;

	UPROPERTY(Config, EditAnywhere, Category = "PostProcess", meta = (ClampMin = "0.5", ClampMax = "1.5"))
	float Contrast = 1.05f;

	// Tonemapper sharpening (r.Tonemapper.Sharpen), 0 to 2.
	UPROPERTY(Config, EditAnywhere, Category = "PostProcess", meta = (ClampMin = "0", ClampMax = "2"))
	float Sharpen = 0.f;

	// Turf (parameters of the authored M_PitchTurf instance).
	UPROPERTY(Config, EditAnywhere, Category = "Turf", meta = (ClampMin = "0", ClampMax = "1"))
	float StripeContrast = .55f;

	UPROPERTY(Config, EditAnywhere, Category = "Turf", meta = (ClampMin = "0", ClampMax = "2"))
	float WearAmount = 1.f;

	UPROPERTY(Config, EditAnywhere, Category = "Turf", meta = (ClampMin = "0", ClampMax = "2"))
	float Patchiness = 1.f;

	UPROPERTY(Config, EditAnywhere, Category = "Turf", meta = (ClampMin = "0", ClampMax = "1"))
	float Dryness = .25f;

	UPROPERTY(Config, EditAnywhere, Category = "Turf", meta = (ClampMin = "0", ClampMax = "1"))
	float PaintWear = .5f;

	UPROPERTY(Config, EditAnywhere, Category = "Turf", meta = (ClampMin = "0", ClampMax = "1"))
	float TurfSheen = .35f;

	UPROPERTY(Config, EditAnywhere, Category = "Turf")
	FLinearColor GrassTint = FLinearColor::White;
};
