#pragma once

#include "CoreMinimal.h"

struct FPostProcessSettings;
class UDirectionalLightComponent;
class UExponentialHeightFogComponent;
class UHurlingLookSettings;
class USkyAtmosphereComponent;
class USkyLightComponent;
class UVolumetricCloudComponent;

// Physical broadcast camera optics, ACES Filmic grading, RTX Lumen quality overrides,
// and bright Irish match-day daylight rig configuration.
namespace HurlingCameraOptics
{
	// ACES Filmic tone-curve defaults calibrated to keep Main Stand shadows readable while preserving
	// crisp athletic highlights on white shorts, helmets, sliotar, and sunlit turf.
	inline constexpr float FilmSlope = 0.86f;
	inline constexpr float FilmToe = 0.52f;
	inline constexpr float FilmShoulder = 0.24f;
	inline constexpr float FilmBlackClip = 0.0f;
	inline constexpr float FilmWhiteClip = 0.04f;

	// Clean broadcast optics: restrained bloom with threshold above diffuse white jerseys/sky,
	// subtle lens vignette, Super35 telephoto DOF engaged only on close-ups / replays.
	inline constexpr float DefaultBloomIntensity = 0.14f;
	inline constexpr float DefaultBloomThreshold = 1.20f;
	inline constexpr float DefaultVignetteIntensity = 0.10f;
	inline constexpr float BroadcastSensorWidthMm = 24.576f;
	inline constexpr float WideGameplayFstop = 11.0f;
	inline constexpr float CloseUpReplayFstop = 2.8f;
	inline constexpr float LensMinFstop = 1.4f;
	inline constexpr int32 DiaphragmBladeCount = 7;

	// Applies physically calibrated ACES Filmic tone mapping, broadcast color balance, clean bloom/vignette,
	// Lumen Hardware Ray-Traced quality overrides, and telephoto Depth of Field (disabled during wide
	// gameplay; f/2.8 focused on FocusDistanceCm during close-ups, celebrations, and slow-mo replays).
	void ApplyBroadcastPostProcess(
		FPostProcessSettings& PP,
		const UHurlingLookSettings& Look,
		bool bCloseUpOrReplay = false,
		float FocusDistanceCm = 0.f);

	// Smoothly interpolates telephoto Depth of Field aperture (f/11 -> f/2.8) and focus rack across frames
	// so transitions into and out of close-ups, goal celebrations, and instant replays never pop.
	void UpdateBroadcastDepthOfField(
		FPostProcessSettings& PP,
		bool bCloseUpOrReplay,
		float TargetFocusDistanceCm,
		float DeltaSeconds,
		float& InOutDofBlend,
		float& InOutSmoothedFocusCm);

	// Configures the stadium's physical Irish match-day daylight rig: crisp sun angular radius & contact shadows,
	// luminous bright overcast skylight cubemap with natural ground bounce, subtle distant cool-silver aerial
	// haze, pale-white volumetric cloud deck, and optional luminous SkyAtmosphere.
	void ConfigureDaylightRig(
		UDirectionalLightComponent* Sun,
		USkyLightComponent* SkyFill,
		UExponentialHeightFogComponent* Haze,
		UVolumetricCloudComponent* Clouds,
		const UHurlingLookSettings& Look,
		USkyAtmosphereComponent* Atmosphere = nullptr);
}
