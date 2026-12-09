#include "HurlingCameraOptics.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/Scene.h"
#include "Engine/TextureCube.h"
#include "HurlingLookSettings.h"
#include "HurlingVenue.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace HurlingCameraOptics
{
	namespace
	{
		void ApplyDepthOfFieldState(FPostProcessSettings& PP, float DofBlend, float FocusDistanceCm)
		{
			const float ClampedBlend = FMath::Clamp(DofBlend, 0.f, 1.f);

			PP.bOverride_DepthOfFieldSensorWidth = true;
			PP.DepthOfFieldSensorWidth = BroadcastSensorWidthMm;
			PP.bOverride_DepthOfFieldMinFstop = true;
			PP.DepthOfFieldMinFstop = LensMinFstop;
			PP.bOverride_DepthOfFieldBladeCount = true;
			PP.DepthOfFieldBladeCount = DiaphragmBladeCount;
			PP.bOverride_DepthOfFieldSqueezeFactor = true;
			PP.DepthOfFieldSqueezeFactor = 1.0f;
			PP.bOverride_DepthOfFieldDepthBlurRadius = true;
			PP.DepthOfFieldDepthBlurRadius = 0.f;

			PP.bOverride_DepthOfFieldFstop = true;
			PP.bOverride_DepthOfFieldFocalDistance = true;

			if (ClampedBlend <= 0.01f || FocusDistanceCm <= 1.f)
			{
				// FocalDistance == 0 with DepthBlurRadius == 0 completely bypasses DiaphragmDOF in UE 5.7
				// so all 30 players stay razor-sharp in wide Broadcast/Tactical play with zero DOF GPU cost.
				PP.DepthOfFieldFstop = WideGameplayFstop;
				PP.DepthOfFieldFocalDistance = 0.f;
				return;
			}

			// Interpolate inverse aperture (proportional to circle of confusion) for an optically linear bokeh ramp.
			const float InvWide = 1.0f / WideGameplayFstop;
			const float InvCloseUp = 1.0f / CloseUpReplayFstop;
			const float InvFstop = FMath::Lerp(InvWide, InvCloseUp, ClampedBlend);
			PP.DepthOfFieldFstop = FMath::Clamp(1.0f / InvFstop, CloseUpReplayFstop, WideGameplayFstop);
			PP.DepthOfFieldFocalDistance = FMath::Clamp(FocusDistanceCm, 60.f, 15000.f);
		}
	}

	void ApplyBroadcastPostProcess(
		FPostProcessSettings& PP,
		const UHurlingLookSettings& Look,
		bool bCloseUpOrReplay,
		float FocusDistanceCm)
	{
		// 1. Physically calibrated ACES Filmic tone mapping.
		PP.bOverride_FilmSlope = true;
		PP.FilmSlope = FilmSlope;
		PP.bOverride_FilmToe = true;
		PP.FilmToe = FilmToe;
		PP.bOverride_FilmShoulder = true;
		PP.FilmShoulder = FilmShoulder;
		PP.bOverride_FilmBlackClip = true;
		PP.FilmBlackClip = FilmBlackClip;
		PP.bOverride_FilmWhiteClip = true;
		PP.FilmWhiteClip = FilmWhiteClip;

		// 2. Fixed match exposure & restrained Irish broadcast color balance.
		PP.bOverride_AutoExposureBias = true;
		PP.AutoExposureBias = Look.ExposureBias;

		PP.bOverride_WhiteTemp = true;
		PP.WhiteTemp = 6450.f;

		const double Sat = static_cast<double>(FMath::Clamp(Look.Saturation, 0.5f, 1.35f));
		const double Con = static_cast<double>(FMath::Clamp(Look.Contrast + (bCloseUpOrReplay ? 0.02f : 0.f), 0.7f, 1.3f));
		PP.bOverride_ColorSaturation = true;
		PP.ColorSaturation = FVector4(Sat, Sat, Sat, 1.0);
		PP.bOverride_ColorContrast = true;
		PP.ColorContrast = FVector4(Con, Con, Con, 1.0);

		// Crisp athletic highlights without yellowing, paired with airy cool-silver stand shadow lift.
		PP.bOverride_ColorGain = true;
		PP.ColorGain = FVector4(1.015, 1.010, 1.000, 1.0);
		PP.bOverride_ColorGainShadows = true;
		PP.ColorGainShadows = FVector4(1.010, 1.020, 1.045, 1.0);
		PP.bOverride_ColorGammaShadows = true;
		PP.ColorGammaShadows = FVector4(1.030, 1.030, 1.040, 1.0);

		// 3. Clean low bloom (high threshold stops sky & white jerseys glowing plastically),
		//    subtle vignette, and zero fake film grain or chromatic aberration.
		PP.bOverride_BloomIntensity = true;
		PP.BloomIntensity = FMath::Clamp(Look.Bloom, 0.f, 0.22f);
		PP.bOverride_BloomThreshold = true;
		PP.BloomThreshold = DefaultBloomThreshold;

		const float BaseVignette = FMath::Clamp(Look.Vignette, 0.f, 0.30f);
		PP.bOverride_VignetteIntensity = true;
		PP.VignetteIntensity = bCloseUpOrReplay ? FMath::Min(BaseVignette + 0.05f, 0.22f) : BaseVignette;

		PP.bOverride_FilmGrainIntensity = true;
		PP.FilmGrainIntensity = 0.f;
		PP.bOverride_SceneFringeIntensity = true;
		PP.SceneFringeIntensity = 0.f;

		// 4. Telephoto broadcast Depth of Field.
		ApplyDepthOfFieldState(PP, bCloseUpOrReplay ? 1.f : 0.f, FocusDistanceCm);

		// 5. Lumen Hardware Ray-Traced quality overrides (balanced for locked 60+ fps at 1440p RTX).
		PP.bOverride_LumenFinalGatherQuality = true;
		PP.LumenFinalGatherQuality = 1.0f;
		PP.bOverride_LumenReflectionQuality = true;
		PP.LumenReflectionQuality = 1.0f;
		PP.bOverride_LumenSceneLightingQuality = true;
		PP.LumenSceneLightingQuality = 1.0f;
		PP.bOverride_LumenDiffuseColorBoost = true;
		PP.LumenDiffuseColorBoost = 1.08f;
		PP.bOverride_LumenSkylightLeaking = true;
		PP.LumenSkylightLeaking = 0.015f;
		PP.bOverride_LumenSkylightLeakingTint = true;
		PP.LumenSkylightLeakingTint = FLinearColor(0.90f, 0.94f, 1.0f, 1.0f);
	}

	void UpdateBroadcastDepthOfField(
		FPostProcessSettings& PP,
		bool bCloseUpOrReplay,
		float TargetFocusDistanceCm,
		float DeltaSeconds,
		float& InOutDofBlend,
		float& InOutSmoothedFocusCm)
	{
		const float ClampedDt = FMath::Clamp(DeltaSeconds, 0.f, 0.25f);
		const float TargetBlend = (bCloseUpOrReplay && TargetFocusDistanceCm > 1.f) ? 1.f : 0.f;

		if (ClampedDt <= UE_SMALL_NUMBER)
		{
			InOutDofBlend = TargetBlend;
			if (TargetFocusDistanceCm > 1.f)
			{
				InOutSmoothedFocusCm = TargetFocusDistanceCm;
			}
		}
		else
		{
			const float BlendSpeed = TargetBlend > InOutDofBlend ? 7.5f : 10.0f;
			InOutDofBlend = FMath::FInterpTo(InOutDofBlend, TargetBlend, ClampedDt, BlendSpeed);

			if (TargetFocusDistanceCm > 1.f)
			{
				if (InOutSmoothedFocusCm <= 1.f)
				{
					InOutSmoothedFocusCm = TargetFocusDistanceCm;
				}
				else
				{
					InOutSmoothedFocusCm = FMath::FInterpTo(InOutSmoothedFocusCm, TargetFocusDistanceCm, ClampedDt, 11.0f);
				}
			}
		}

		ApplyDepthOfFieldState(PP, InOutDofBlend, InOutSmoothedFocusCm);
	}

	void ConfigureDaylightRig(
		UDirectionalLightComponent* Sun,
		USkyLightComponent* SkyFill,
		UExponentialHeightFogComponent* Haze,
		UVolumetricCloudComponent* Clouds,
		const UHurlingLookSettings& Look,
		USkyAtmosphereComponent* Atmosphere)
	{
		if (Sun)
		{
			Sun->SetWorldRotation(FRotator(-Look.SunElevation, Look.SunAzimuth, 0.f));
			Sun->SetIntensity(FMath::Max(Look.SunIntensity, 0.f));
			Sun->SetLightColor(Look.SunColor);

			// Keep sun angular radius crisp (~3.2 deg) for grounded boot shadows with natural soft penumbra,
			// preventing legacy 6.5 deg settings from smearing player shadows into flat blobs.
			const float SourceAngle = (Look.SunSourceAngle > 4.5f)
				? 3.2f
				: FMath::Clamp(Look.SunSourceAngle, 0.5f, 4.5f);
			Sun->SetLightSourceAngle(SourceAngle);
			Sun->SetLightSourceSoftAngle(0.f);

			const float ContactLen = (Look.ContactShadowLength > 0.f)
				? FMath::Clamp(Look.ContactShadowLength, 0.12f, 0.35f)
				: 0.16f;
			Sun->ContactShadowLength = ContactLen;
			Sun->ContactShadowLengthInWS = 0;

			Sun->SetAtmosphereSunLight(true);
			Sun->SetForwardShadingPriority(1);
			Sun->DynamicShadowDistanceMovableLight = 20000.f;
			Sun->bCastShadowsOnClouds = true;
			Sun->bCastShadowsOnAtmosphere = true;
			Sun->bCastCloudShadows = true;
			Sun->CloudShadowStrength = 0.25f;
			Sun->MarkRenderStateDirty();
		}

		if (SkyFill)
		{
			SkyFill->SetIntensity(FMath::Max(Look.SkyLightIntensity, 0.f));
			SkyFill->SetLightColor(FLinearColor(0.97f, 0.99f, 1.0f, 1.0f));
			SkyFill->bLowerHemisphereIsBlack = false;
			SkyFill->SetLowerHemisphereColor(FLinearColor(0.18f, 0.22f, 0.16f, 1.0f));
			SkyFill->bCloudAmbientOcclusion = false;

			if (UTextureCube* Overcast = Look.bUseOvercastCubemap
				? HurlingVenue::TryLoad<UTextureCube>(TEXT("Stadium/Lighting"), TEXT("T_AshfieldOvercast"))
				: nullptr)
			{
				SkyFill->SetRealTimeCaptureEnabled(false);
				SkyFill->SourceType = SLS_SpecifiedCubemap;
				SkyFill->SetSourceCubemapAngle(0.f);
				SkyFill->SetCubemap(Overcast);
			}
			else
			{
				SkyFill->SetRealTimeCaptureEnabled(true);
				SkyFill->SourceType = SLS_CapturedScene;
			}
			SkyFill->MarkRenderStateDirty();
		}

		if (Haze)
		{
			Haze->SetFogDensity(FMath::Clamp(Look.HazeDensity, 0.f, 0.0025f));
			Haze->SetFogHeightFalloff(0.24f);
			Haze->SetStartDistance(4500.f);
			Haze->SetFogMaxOpacity(0.38f);
			Haze->SetFogInscatteringColor(FLinearColor(0.84f, 0.89f, 0.94f, 1.0f));
			Haze->SetDirectionalInscatteringColor(FLinearColor(1.0f, 0.98f, 0.93f, 1.0f));
			Haze->SetDirectionalInscatteringExponent(12.f);
			Haze->SetDirectionalInscatteringStartDistance(5000.f);
		}

		if (Clouds)
		{
			const float Cover = FMath::Clamp(Look.CloudCover, 0.f, 1.f);
			Clouds->SetLayerBottomAltitude(2.8f);
			Clouds->SetLayerHeight(5.5f);
			Clouds->SetGroundAlbedo(FColor(156, 178, 142, 255));
			Clouds->SetSkyLightCloudBottomOcclusion(0.15f);

			if (UMaterialInterface* Deck = Clouds->GetMaterial())
			{
				UMaterialInstanceDynamic* Weather = Cast<UMaterialInstanceDynamic>(Deck);
				if (!Weather)
				{
					Weather = UMaterialInstanceDynamic::Create(Deck, Clouds);
					Clouds->SetMaterial(Weather);
				}
				if (Weather)
				{
					// Luminous pale-white Irish stratocumulus deck with boosted multi-scattering; never dark storm grey.
					Weather->SetScalarParameterValue(TEXT("StormClouds"), 0.0f);
					Weather->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), FMath::Lerp(-0.30f, 0.28f, Cover));
					Weather->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), FMath::Lerp(0.0045f, 0.0105f, Cover));
					Weather->SetVectorParameterValue(
						TEXT("Cloud_AlbedoColor"),
						FLinearColor::LerpUsingHSV(
							FLinearColor(1.0f, 1.0f, 1.0f, 0.5f),
							FLinearColor(0.94f, 0.96f, 0.99f, 0.5f),
							Cover));
					Weather->SetVectorParameterValue(
						TEXT("Multiscatter_Controls"),
						FLinearColor(0.82f, 0.34f, 0.14f, 1.0f));
				}
			}
		}

		if (Atmosphere)
		{
			Atmosphere->SetMultiScatteringFactor(1.35f);
			Atmosphere->SetRayleighScatteringScale(0.030f);
			Atmosphere->SetMieScatteringScale(0.0075f);
			Atmosphere->SetMieAnisotropy(0.76f);
			Atmosphere->SetSkyLuminanceFactor(FLinearColor(1.22f, 1.24f, 1.28f, 1.0f));
			Atmosphere->SetHeightFogContribution(1.0f);
			Atmosphere->SetAerialPespectiveViewDistanceScale(0.85f);
		}
	}
}
