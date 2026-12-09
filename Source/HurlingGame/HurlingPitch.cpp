#include "HurlingPitch.h"

#include "Camera/CameraComponent.h"
#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureCube.h"
#include "EngineUtils.h"
#include "GameFramework/GameModeBase.h"
#include "HAL/IConsoleManager.h"
#include "HurlingCameraOptics.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingPractice.h"
#include "HurlingSidelineCast.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfDetailComponent.h"
#include "HurlingTurfShellActor.h"
#include "HurlingVenue.h"
#include "HurlingVisuals.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Sound/SoundBase.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr double ApronDepth = 5500.0;
	constexpr float PitchMowingStripeWidthCm = 580.f;
	constexpr float FloodlitColorTempK = 5600.f;
	constexpr float FloodlitExposureBias = -0.58f;

	TAutoConsoleVariable<int32> CVarHurlLightingPreset(
		TEXT("hurl.Lighting.Preset"),
		0,
		TEXT("Ashfield stadium lighting preset: 0 = Summer Afternoon (default), 1 = Floodlit Evening (MegaLights)."),
		ECVF_Default);

	void OnLightingPresetCVarChanged(IConsoleVariable* Var)
	{
		if (!Var || !GEngine)
		{
			return;
		}
		const EHurlLightingPreset Requested = (Var->GetInt() == 1)
			? EHurlLightingPreset::FloodlitEvening
			: EHurlLightingPreset::SummerAfternoon;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (!World || !World->IsGameWorld())
			{
				continue;
			}
			for (TActorIterator<AHurlingPitch> It(World); It; ++It)
			{
				if (It->GetLightingPreset() != Requested)
				{
					It->ApplyLightingPreset(Requested);
				}
			}
		}
	}

	bool ShouldStartFloodlit(const UWorld* World)
	{
		if (World)
		{
			if (World->URL.HasOption(TEXT("Floodlit")))
			{
				return true;
			}
			if (const AGameModeBase* GM = World->GetAuthGameMode())
			{
				if (UGameplayStatics::HasOption(GM->OptionsString, TEXT("Floodlit")))
				{
					return true;
				}
			}
		}
		if (FParse::Param(FCommandLine::Get(), TEXT("Floodlit")))
		{
			return true;
		}
		return CVarHurlLightingPreset.GetValueOnGameThread() == 1;
	}

	void ConfigureManualExposureSettings(FPostProcessSettings& PP, float ExposureBias, bool bEveningMode, const UHurlingLookSettings& Look)
	{
		// Lock fixed manual exposure (EV100) across both lighting presets so fast broadcast pans never flicker.
		PP.bOverride_AutoExposureMethod = true;
		PP.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
		PP.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
		PP.AutoExposureApplyPhysicalCameraExposure = false;
		PP.bOverride_AutoExposureMinBrightness = true;
		PP.AutoExposureMinBrightness = 1.0f;
		PP.bOverride_AutoExposureMaxBrightness = true;
		PP.AutoExposureMaxBrightness = 1.0f;
		PP.bOverride_AutoExposureBias = true;
		PP.AutoExposureBias = ExposureBias;

		// Engage UE 5.8 MegaLights stochastic area-shadow sampling for the 4 elevated stadium floodlight banks.
		PP.bOverride_bMegaLights = true;
		PP.bMegaLights = bEveningMode;

		PP.bOverride_WhiteTemp = true;
		PP.WhiteTemp = bEveningMode ? 6200.f : 6450.f;
		PP.bOverride_BloomIntensity = true;
		PP.BloomIntensity = bEveningMode ? 0.16f : FMath::Clamp(Look.Bloom, 0.f, 0.22f);
		PP.bOverride_BloomThreshold = true;
		PP.BloomThreshold = bEveningMode ? 1.35f : HurlingCameraOptics::DefaultBloomThreshold;
	}

	void Box(UInstancedStaticMeshComponent& Batch, const FVector& Centre, const FVector& Size)
	{
		Batch.AddInstance(FTransform(FQuat::Identity, Centre, Size / 100.0));
	}

	void Span(UInstancedStaticMeshComponent& Batch, const FVector& Start, const FVector& End,
		double Width, double Height)
	{
		const FVector Delta = End - Start;
		Batch.AddInstance(FTransform(Delta.Rotation(), (Start + End) * 0.5,
			FVector(Delta.Size() + Width, Width, Height) / 100.0));
	}

	void MeshPanel(UInstancedStaticMeshComponent& Batch, const FVector& Origin, const FVector& Across,
		const FVector& Up, double Spacing, double Cord)
	{
		const int32 Columns = FMath::CeilToInt(Across.Size() / Spacing);
		const int32 Rows = FMath::CeilToInt(Up.Size() / Spacing);
		for (int32 Column = 0; Column <= Columns; ++Column)
		{
			const FVector Start = Origin + Across * (static_cast<double>(Column) / Columns);
			Span(Batch, Start, Start + Up, Cord, Cord);
		}
		for (int32 Row = 0; Row <= Rows; ++Row)
		{
			const FVector Start = Origin + Up * (static_cast<double>(Row) / Rows);
			Span(Batch, Start, Start + Across, Cord, Cord);
		}
	}
}

AHurlingPitch::AHurlingPitch()
{
	using namespace HurlingPractice;

	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("StadiumOrigin")));
	RootComponent->SetMobility(EComponentMobility::Static);

	UBoxComponent* Ground = CreateDefaultSubobject<UBoxComponent>(TEXT("PlayableGround"));
	Ground->SetupAttachment(RootComponent);
	Ground->SetMobility(EComponentMobility::Static);
	Ground->SetBoxExtent(FVector(StandFrontX + ApronDepth, StandFrontY + ApronDepth, 35));
	Ground->SetRelativeLocation(FVector(0, 0, -35));
	Ground->SetCollisionProfileName(TEXT("BlockAll"));
	Ground->ComponentTags.Add(GroundTag);

	Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("AfternoonSun"));
	Sun->SetupAttachment(RootComponent);
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->SetRelativeRotation(FRotator(-55, -65, 0));
	Sun->SetIntensity(2.35f);
	Sun->SetLightColor(FColor(255, 249, 238));
	Sun->SetLightSourceAngle(3.0f);
	Sun->SetAtmosphereSunLight(true);
	Sun->SetForwardShadingPriority(1);
	Sun->DynamicShadowDistanceMovableLight = 17000.f;

	Atmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("Atmosphere"));
	Atmosphere->SetupAttachment(RootComponent);
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> CloudMaterial(
		TEXT("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst"));
	Clouds = CreateDefaultSubobject<UVolumetricCloudComponent>(TEXT("MatchDayClouds"));
	Clouds->SetupAttachment(RootComponent);
	Clouds->SetMaterial(CloudMaterial.Object);

	SkyFill = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyFill"));
	SkyFill->SetupAttachment(RootComponent);
	SkyFill->SetMobility(EComponentMobility::Movable);
	SkyFill->SetIntensity(1.15f);
	SkyFill->SetRealTimeCaptureEnabled(true);

	// Soft cool-silver aerial perspective that blends into the bright overcast horizon.
	Haze = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("MatchDayHaze"));
	Haze->SetupAttachment(RootComponent);
	Haze->SetFogDensity(.00085f);
	Haze->SetFogHeightFalloff(.28f);
	Haze->SetFogInscatteringColor(FLinearColor(.74f, .80f, .86f));
	Haze->SetStartDistance(3200.f);
	Haze->SetFogMaxOpacity(.52f);
	Haze->SetDirectionalInscatteringColor(FLinearColor(.95f, .94f, .90f));
	Haze->SetDirectionalInscatteringExponent(16.f);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Shape(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> RoundShape(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	Cube = Shape.Object;
	Cylinder = RoundShape.Object;
	BaseMaterial = HurlingVisuals::FindTintMaterial();
	CrowdMaterial = HurlingVisuals::Find<UMaterialInterface>(TEXT("Materials"), TEXT("M_Kit"));
	SpectatorMesh = HurlingVisuals::Find<UStaticMesh>(TEXT("Meshes"), TEXT("SM_MatchSpectator"));

	CrowdAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("CrowdAmbience"));
	CrowdAudio->SetupAttachment(RootComponent);
	CrowdAudio->bAutoActivate = false;
	CrowdAudio->bAllowSpatialization = false;
	CrowdAudio->SetSound(HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_CrowdBed")));
	CrowdAudio->SetVolumeMultiplier(.23f);
}

UInstancedStaticMeshComponent& AHurlingPitch::MakeBatch(FName Name, FColor Colour, bool bBlocksPlay,
	UStaticMesh* Shape, UMaterialInterface* Material)
{
	UInstancedStaticMeshComponent* Batch = NewObject<UInstancedStaticMeshComponent>(this, Name);
	AddInstanceComponent(Batch);
	Batch->SetupAttachment(RootComponent);
	Batch->SetMobility(EComponentMobility::Static);
	Batch->SetStaticMesh(Shape ? Shape : Cube.Get());
	Batch->SetMaterial(0, HurlingVisuals::Tint(Material ? Material : BaseMaterial.Get(), Batch, Colour));
	Batch->SetCollisionProfileName(bBlocksPlay ? TEXT("BlockAll") : TEXT("NoCollision"));
	Batch->SetCanEverAffectNavigation(false);
	Batch->RegisterComponent();
	return *Batch;
}

void AHurlingPitch::ShowPracticeMarkers(bool bShowStart, bool bShowGates)
{
	bShowPracticeStart = bShowStart;
	bShowPassGates = bShowGates;
	if (PracticeStartMarkers)
	{
		PracticeStartMarkers->SetVisibility(bShowStart);
	}
	if (PassGateMarkers)
	{
		PassGateMarkers->SetVisibility(bShowGates);
	}
}

UStaticMeshComponent* AHurlingPitch::SpawnAuthored(const FString& Folder, const FString& Name, const FTransform& At)
{
	UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(Folder, Name);
	if (!Shape)
	{
		return nullptr;
	}
	auto* Part = NewObject<UStaticMeshComponent>(this, *FString::Printf(TEXT("%s_%d"), *Name, ++AuthoredParts));
	AddInstanceComponent(Part);
	Part->SetupAttachment(RootComponent);
	Part->SetMobility(EComponentMobility::Static);
	Part->SetStaticMesh(Shape);
	Part->SetRelativeTransform(At);
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Part->SetCanEverAffectNavigation(false);
	Part->RegisterComponent();
	return Part;
}

bool AHurlingPitch::SpawnTurf()
{
	UStaticMeshComponent* Surface = SpawnAuthored(TEXT("Pitch/Turf"), TEXT("SM_PitchSurface"));
	if (!Surface)
	{
		return false;
	}
	if (UMaterialInterface* Match = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Pitch/Turf"), TEXT("MI_PitchTurf_Match")))
	{
		TurfInstance = UMaterialInstanceDynamic::Create(Match, this);
		Surface->SetMaterial(0, TurfInstance);
	}
	return true;
}

void AHurlingPitch::BindLevelLighting()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	for (TActorIterator<ADirectionalLight> It(World); It; ++It)
	{
		if (auto* Comp = Cast<UDirectionalLightComponent>(It->GetLightComponent()))
		{
			if (Sun && Sun->GetOwner() == this) { Sun->DestroyComponent(); }
			Sun = Comp;
			break;
		}
	}
	for (TActorIterator<ASkyAtmosphere> It(World); It; ++It)
	{
		if (Atmosphere && Atmosphere->GetOwner() == this) { Atmosphere->DestroyComponent(); }
		Atmosphere = It->GetComponent();
		break;
	}
	for (TActorIterator<AVolumetricCloud> It(World); It; ++It)
	{
		if (Clouds && Clouds->GetOwner() == this) { Clouds->DestroyComponent(); }
		Clouds = It->FindComponentByClass<UVolumetricCloudComponent>();
		break;
	}
	for (TActorIterator<ASkyLight> It(World); It; ++It)
	{
		if (SkyFill && SkyFill->GetOwner() == this) { SkyFill->DestroyComponent(); }
		SkyFill = It->GetLightComponent();
		break;
	}
	for (TActorIterator<AExponentialHeightFog> It(World); It; ++It)
	{
		if (Haze && Haze->GetOwner() == this) { Haze->DestroyComponent(); }
		Haze = It->GetComponent();
		break;
	}
	for (TActorIterator<APostProcessVolume> It(World); It; ++It)
	{
		if (It->bUnbound)
		{
			LevelPostProcess = *It;
			break;
		}
	}
	if (!LevelPostProcess)
	{
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Spawn.Owner = this;
		LevelPostProcess = World->SpawnActor<APostProcessVolume>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
		if (LevelPostProcess)
		{
			LevelPostProcess->bUnbound = true;
			LevelPostProcess->Priority = 10.f;
		}
	}
}

void AHurlingPitch::SyncTurfStripeWidth()
{
	if (TurfInstance)
	{
		TurfInstance->SetScalarParameterValue(TEXT("StripeWidth"), PitchMowingStripeWidthCm);
	}
	if (TurfShells && TurfShells->GetTurfShellMesh())
	{
		if (auto* ShellMID = Cast<UMaterialInstanceDynamic>(TurfShells->GetTurfShellMesh()->GetMaterial(0)))
		{
			ShellMID->SetScalarParameterValue(TEXT("StripeWidth"), PitchMowingStripeWidthCm);
		}
	}
}

void AHurlingPitch::EnsureFloodlightBanks()
{
	if (!FloodlightBeams.IsEmpty())
	{
		return;
	}

	struct FBeamSpec
	{
		const TCHAR* Suffix;
		double TargetSignX;
		double TargetSignY;
		float IntensityCd;
		float AttenuationCm;
		float InnerConeDeg;
		float OuterConeDeg;
		float SourceRadiusCm;
	};

	// 4 elevated stadium floodlight banks at (+/-5600, +/-5200, 3400) x 3 aimed wide-beam stadium spotlights
	// = 12 MegaLights area-shadowed 5600K luminaires delivering crisp, uniform broadcast lux across all 145 x 85 m.
	static constexpr FBeamSpec BeamSpecs[] = {
		{TEXT("Midfield"),  1100.0, -1050.0, 27500.f, 19500.f, 22.f, 44.f, 85.f},
		{TEXT("OwnHalf"),   4100.0,   450.0, 16000.f, 16500.f, 24.f, 46.f, 80.f},
		{TEXT("Goalmouth"), 6850.0,  -300.0, 19500.f, 17500.f, 20.f, 42.f, 75.f},
	};

	int32 BankIndex = 0;
	for (const double Sx : {-1.0, 1.0})
	{
		for (const double Sy : {-1.0, 1.0})
		{
			const FVector BankPos(Sx * 5600.0, Sy * 5200.0, 3400.0);
			for (const FBeamSpec& Spec : BeamSpecs)
			{
				const FVector Target(
					Sx * Spec.TargetSignX,
					Sy * Spec.TargetSignY,
					0.0);
				const FRotator AimRot = (Target - BankPos).Rotation();
				const FName BeamName(*FString::Printf(TEXT("FloodlightBank%d_%s"), BankIndex, Spec.Suffix));

				auto* Spot = NewObject<USpotLightComponent>(this, BeamName);
				AddInstanceComponent(Spot);
				Spot->SetupAttachment(RootComponent);
				Spot->SetMobility(EComponentMobility::Movable);
				Spot->SetRelativeLocationAndRotation(BankPos, AimRot);
				Spot->SetIntensityUnits(ELightUnits::Candelas);
				Spot->SetUseInverseSquaredFalloff(true);
				Spot->SetIntensity(Spec.IntensityCd);
				Spot->bUseTemperature = true;
				Spot->SetTemperature(FloodlitColorTempK);
				Spot->SetLightColor(FLinearColor::White);
				Spot->SetAttenuationRadius(Spec.AttenuationCm);
				Spot->SetInnerConeAngle(Spec.InnerConeDeg);
				Spot->SetOuterConeAngle(Spec.OuterConeDeg);
				Spot->SetSourceRadius(Spec.SourceRadiusCm);
				Spot->SetCastShadows(true);
				Spot->SetCastVolumetricShadow(false);
				Spot->SetAffectGlobalIllumination(true);
				Spot->bAllowMegaLights = true;
				Spot->MegaLightsShadowMethod = EMegaLightsShadowMethod::Default;
				Spot->SetVisibility(false);
				Spot->RegisterComponent();
				FloodlightBeams.Add(Spot);
			}
			++BankIndex;
		}
	}
}

void AHurlingPitch::ApplyFixedManualExposure(float ExposureBias, bool bEveningMode)
{
	ActiveExposureBias = ExposureBias;
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();

	if (LevelPostProcess)
	{
		LevelPostProcess->bUnbound = true;
		LevelPostProcess->Priority = 10.f;
		ConfigureManualExposureSettings(LevelPostProcess->Settings, ExposureBias, bEveningMode, Look);
	}

	SyncCameraExposure();
}

void AHurlingPitch::SyncCameraExposure()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	const bool bEveningMode = (CurrentLightingPreset == EHurlLightingPreset::FloodlitEvening);

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (UCameraComponent* Cam = It->FindComponentByClass<UCameraComponent>())
		{
			if (Cam->PostProcessBlendWeight > 0.f)
			{
				ConfigureManualExposureSettings(Cam->PostProcessSettings, ActiveExposureBias, bEveningMode, Look);
			}
		}
	}
}

void AHurlingPitch::ApplyLightingPreset(EHurlLightingPreset Preset)
{
	CurrentLightingPreset = Preset;
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	const bool bEvening = (Preset == EHurlLightingPreset::FloodlitEvening);

	if (bEvening)
	{
		EnsureFloodlightBanks();

		// 1. Low 4-degree warm sunset rim feeding SkyAtmosphere twilight horizon without fighting floodlight shadows.
		if (Sun)
		{
			Sun->SetWorldRotation(FRotator(-4.0f, 74.0f, 0.0f));
			Sun->SetIntensity(0.75f);
			Sun->SetLightColor(FColor(255, 162, 102));
			Sun->SetLightSourceAngle(2.0f);
			Sun->SetAtmosphereSunLight(true);
			Sun->SetForwardShadingPriority(1);
			Sun->SetCastShadows(false);
			Sun->bCastCloudShadows = false;
			Sun->MarkRenderStateDirty();
		}

		// 2. Deep twilight/evening sky dome with rich cobalt-indigo zenith and subtle warm sunset rim.
		if (Atmosphere)
		{
			Atmosphere->SetMultiScatteringFactor(1.05f);
			Atmosphere->SetRayleighScatteringScale(0.055f);
			Atmosphere->SetMieScatteringScale(0.012f);
			Atmosphere->SetMieAnisotropy(0.80f);
			Atmosphere->SetSkyLuminanceFactor(FLinearColor(0.38f, 0.62f, 1.45f, 1.0f));
			Atmosphere->SetHeightFogContribution(1.0f);
			Atmosphere->SetAerialPespectiveViewDistanceScale(0.75f);
		}

		// 3. Dusk stratocumulus cloud deck catching subtle twilight tones.
		if (Clouds)
		{
			Clouds->SetLayerBottomAltitude(3.0f);
			Clouds->SetLayerHeight(5.2f);
			Clouds->SetGroundAlbedo(FColor(24, 34, 32, 255));
			Clouds->SetSkyLightCloudBottomOcclusion(0.25f);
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
					Weather->SetScalarParameterValue(TEXT("StormClouds"), 0.0f);
					Weather->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), -0.18f);
					Weather->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), 0.0045f);
					Weather->SetVectorParameterValue(TEXT("Cloud_AlbedoColor"), FLinearColor(0.16f, 0.22f, 0.38f, 0.5f));
					Weather->SetVectorParameterValue(TEXT("Multiscatter_Controls"), FLinearColor(0.45f, 0.22f, 0.14f, 1.0f));
				}
			}
		}

		// 4. Deep evening twilight ambient skylight (captures live twilight dome + subtle emerald turf bounce).
		if (SkyFill)
		{
			SkyFill->SourceType = SLS_CapturedScene;
			SkyFill->SetRealTimeCaptureEnabled(true);
			SkyFill->SetIntensity(0.15f);
			SkyFill->SetLightColor(FLinearColor(0.36f, 0.50f, 0.90f, 1.0f));
			SkyFill->bLowerHemisphereIsBlack = false;
			SkyFill->SetLowerHemisphereColor(FLinearColor(0.04f, 0.08f, 0.05f, 1.0f));
			SkyFill->bCloudAmbientOcclusion = false;
			SkyFill->RecaptureSky();
			SkyFill->MarkRenderStateDirty();
		}

		// 5. Crisp cool evening stadium atmosphere haze.
		if (Haze)
		{
			Haze->SetFogDensity(0.00048f);
			Haze->SetFogHeightFalloff(0.22f);
			Haze->SetStartDistance(3000.f);
			Haze->SetFogMaxOpacity(0.40f);
			Haze->SetFogInscatteringColor(FLinearColor(0.04f, 0.07f, 0.16f, 1.0f));
			Haze->SetDirectionalInscatteringColor(FLinearColor(0.42f, 0.24f, 0.14f, 1.0f));
			Haze->SetDirectionalInscatteringExponent(8.f);
			Haze->SetDirectionalInscatteringStartDistance(4500.f);
		}

		// 6. Ignite all 4 elevated stadium floodlight banks (12 MegaLights 5600K beams) & emissive pylon lamp faces.
		for (USpotLightComponent* Spot : FloodlightBeams)
		{
			if (Spot)
			{
				Spot->bAllowMegaLights = true;
				Spot->SetVisibility(true);
				Spot->MarkRenderStateDirty();
			}
		}
		for (UMaterialInstanceDynamic* LampMID : FloodlightLampMaterials)
		{
			if (LampMID)
			{
				LampMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.95f, 0.98f, 1.0f, 1.0f));
				LampMID->SetScalarParameterValue(TEXT("Intensity"), 48.f);
			}
		}

		// 7. Lock fixed manual exposure for broadcast-ready evening pitch illumination with zero pan flicker.
		ApplyFixedManualExposure(FloodlitExposureBias, /*bEveningMode=*/true);
		UE_LOG(LogHurlingGame, Display,
			TEXT("Ashfield lighting preset applied: FloodlitEvening (4 elevated banks / %d MegaLights 5600K beams, fixed EV100 bias %.2f)."),
			FloodlightBeams.Num(), FloodlitExposureBias);
	}
	else
	{
		// Summer Afternoon: 42 deg directional sun, Sky Atmosphere, Volumetric Clouds, crisp daylight fill.
		HurlingCameraOptics::ConfigureDaylightRig(Sun, SkyFill, Haze, Clouds, Look, Atmosphere);
		if (Sun)
		{
			Sun->SetCastShadows(true);
			Sun->MarkRenderStateDirty();
		}

		for (USpotLightComponent* Spot : FloodlightBeams)
		{
			if (Spot)
			{
				Spot->SetVisibility(false);
				Spot->MarkRenderStateDirty();
			}
		}
		for (UMaterialInstanceDynamic* LampMID : FloodlightLampMaterials)
		{
			if (LampMID)
			{
				LampMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.85f, 0.88f, 0.90f, 1.0f));
				LampMID->SetScalarParameterValue(TEXT("Intensity"), 1.5f);
			}
		}

		ApplyFixedManualExposure(Look.ExposureBias, /*bEveningMode=*/false);
		UE_LOG(LogHurlingGame, Display,
			TEXT("Ashfield lighting preset applied: SummerAfternoon (Sun %.1f deg, fixed EV100 bias %.2f)."),
			Look.SunElevation, Look.ExposureBias);
	}
}

void AHurlingPitch::ApplyLook()
{
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	HurlingCameraOptics::ConfigureDaylightRig(Sun, SkyFill, Haze, Clouds, Look, Atmosphere);

	if (TurfInstance)
	{
		TurfInstance->SetScalarParameterValue(TEXT("StripeWidth"), PitchMowingStripeWidthCm);
		TurfInstance->SetScalarParameterValue(TEXT("StripeContrast"), Look.StripeContrast);
		TurfInstance->SetScalarParameterValue(TEXT("WearAmount"), Look.WearAmount);
		TurfInstance->SetScalarParameterValue(TEXT("Patchiness"), Look.Patchiness);
		TurfInstance->SetScalarParameterValue(TEXT("Dryness"), Look.Dryness);
		TurfInstance->SetScalarParameterValue(TEXT("PaintWear"), Look.PaintWear);
		TurfInstance->SetScalarParameterValue(TEXT("Sheen"), Look.TurfSheen);
		TurfInstance->SetVectorParameterValue(TEXT("GrassTint"), Look.GrassTint);
	}
	if (TurfShells)
	{
		TurfShells->ApplyLookSettings();
	}
	SyncTurfStripeWidth();
	if (LiveProps && LiveProps->GetTurfDetail())
	{
		LiveProps->GetTurfDetail()->ApplyLookSettings();
	}

	if (IConsoleVariable* Sharpen = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Tonemapper.Sharpen")))
	{
		Sharpen->Set(Look.Sharpen, ECVF_SetByGameSetting);
	}
}

AHurlingPitch::FGoalKit AHurlingPitch::SpawnGoals()
{
	const auto SpawnPair = [this](const TCHAR* Name, bool bCastShadow)
	{
		if (UStaticMeshComponent* PositiveEnd = SpawnAuthored(TEXT("Pitch/Goals"), Name))
		{
			// Meshes are authored in pitch coordinates at the +X end.
			PositiveEnd->SetCastShadow(bCastShadow);
			if (UStaticMeshComponent* NegativeEnd = SpawnAuthored(TEXT("Pitch/Goals"), Name, FTransform(FRotator(0, 180, 0))))
			{
				NegativeEnd->SetCastShadow(bCastShadow);
			}
			return true;
		}
		return false;
	};
	return {SpawnPair(TEXT("SM_GoalPosts"), true), SpawnPair(TEXT("SM_GoalNet"), false),
		SpawnPair(TEXT("SM_BackstopNet"), false), SpawnPair(TEXT("SM_BackstopFrame"), true)};
}

// Spawns the meshes listed in the stadium layout (every mesh is authored in world space around the origin) and the
// repeated instances such as floodlights, and reports which parts of the ground are now real.
AHurlingPitch::FStadiumKit AHurlingPitch::SpawnStadium()
{
	FStadiumKit Kit;
	const TSharedPtr<FJsonObject> Layout = HurlingVenue::ReadData(TEXT("stadium_layout.json"));
	if (!Layout)
	{
		return Kit;
	}
	TSet<FString> Placed;
	const TSharedPtr<FJsonObject>* Instances = nullptr;
	if (Layout->TryGetObjectField(TEXT("instances"), Instances))
	{
		for (const auto& Group : (*Instances)->Values)
		{
			const FString Key(Group.Key.ToView());
			const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
			if (!Key.StartsWith(TEXT("SM_")) || !Group.Value->TryGetArray(List))
			{
				continue;
			}
			Placed.Add(Key);
			for (const TSharedPtr<FJsonValue>& Item : *List)
			{
				const TSharedPtr<FJsonObject>* Instance = nullptr;
				FVector Location;
				if (Item->TryGetObject(Instance) && HurlingVenue::ReadVector(**Instance, TEXT("location"), Location))
				{
					if (UStaticMeshComponent* Part = SpawnAuthored(TEXT("Stadium/Meshes"), Key,
						FTransform(FRotator(0, (*Instance)->GetNumberField(TEXT("yaw_degrees")), 0), Location)))
					{
						if (Key == TEXT("SM_Stadium_Floodlight"))
						{
							Part->SetCastShadow(false);
							const TArray<FName> SlotNames = Part->GetMaterialSlotNames();
							for (int32 SlotIdx = 0; SlotIdx < SlotNames.Num(); ++SlotIdx)
							{
								if (SlotNames[SlotIdx].ToString().Contains(TEXT("LampFace"), ESearchCase::IgnoreCase))
								{
									if (UMaterialInstanceDynamic* LampMID = Part->CreateDynamicMaterialInstance(SlotIdx))
									{
										FloodlightLampMaterials.Add(LampMID);
									}
								}
							}
						}
					}
				}
			}
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* Meshes = nullptr;
	if (!Layout->TryGetArrayField(TEXT("meshes"), Meshes))
	{
		return Kit;
	}
	for (const TSharedPtr<FJsonValue>& Item : *Meshes)
	{
		const TSharedPtr<FJsonObject>* Entry = nullptr;
		FVector Location = FVector::ZeroVector;
		if (!Item->TryGetObject(Entry))
		{
			continue;
		}
		const FString Asset = (*Entry)->GetStringField(TEXT("asset"));
		if (Placed.Contains(Asset))
		{
			continue;
		}
		HurlingVenue::ReadVector(**Entry, TEXT("location"), Location);
		const double Yaw = (*Entry)->GetNumberField(TEXT("yaw_degrees"));
		UStaticMeshComponent* Part = SpawnAuthored(TEXT("Stadium/Meshes"), Asset, FTransform(FRotator(0, Yaw, 0), Location));
		const bool bSpawned = Part != nullptr;
		// Keep SM_Stadium_MainStand shadowing seated tiers naturally while removing harsh diagonal
		// roof-truss and near-canopy shadow bands across the playing turf.
		if (Part && (Asset == TEXT("SM_Stadium_NearTerrace")
			|| Asset == TEXT("SM_Stadium_MainStandRoof")
			|| Asset == TEXT("SM_Stadium_MainStandGlass")))
		{
			Part->SetCastShadow(false);
		}
		// The terrace and its fence are both authored at the +X end.
		if (bSpawned && (Asset == TEXT("SM_Stadium_EndTerrace") || Asset == TEXT("SM_Stadium_EndFence")))
		{
			SpawnAuthored(TEXT("Stadium/Meshes"), Asset,
				FTransform(FRotator(0, Yaw + 180, 0), FVector(-Location.X, -Location.Y, Location.Z)));
		}
		Kit.bFarStand |= bSpawned && Asset.Contains(TEXT("MainStand"));
		Kit.bNearStand |= bSpawned && Asset.Contains(TEXT("NearTerrace"));
		Kit.bEndStands |= bSpawned && Asset.Contains(TEXT("EndTerrace"));
		Kit.bPerimeter |= bSpawned && Asset.Contains(TEXT("Perimeter"));
	}
	return Kit;
}

void AHurlingPitch::SpawnSurroundings()
{
	const TSharedPtr<FJsonObject> Data = HurlingVenue::ReadData(TEXT("surroundings_layout.json"));
	const TSharedPtr<FJsonObject>* Instances = nullptr;
	if (!Data || !Data->TryGetObjectField(TEXT("instances"), Instances))
	{
		return;
	}
	int32 Total = 0;
	for (const auto& Pair : (*Instances)->Values)
	{
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!Pair.Value->TryGetArray(List) || List->IsEmpty())
		{
			continue;
		}
		UStaticMesh* Mesh = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Stadium/Foliage/Meshes"), FString(Pair.Key.ToView()));
		if (!Mesh)
		{
			continue;
		}
		auto* Batch = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
		AddInstanceComponent(Batch);
		Batch->SetupAttachment(RootComponent);
		Batch->SetMobility(EComponentMobility::Static);
		Batch->SetStaticMesh(Mesh);
		Batch->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Batch->SetCanEverAffectNavigation(false);
		// Distant perimeter trees sit 110-160 m outside the bowl; skip VSM shadow and Lumen SDF injection.
		Batch->SetCastShadow(false);
		Batch->bAffectDistanceFieldLighting = false;
		Batch->bAffectDynamicIndirectLighting = false;
		Batch->SetCullDistances(52000, 72000);
		for (const TSharedPtr<FJsonValue>& Entry : *List)
		{
			const TSharedPtr<FJsonObject>* Item = nullptr;
			FVector Location, Scale(1.0);
			if (Entry->TryGetObject(Item) && HurlingVenue::ReadVector(**Item, TEXT("location"), Location))
			{
				HurlingVenue::ReadVector(**Item, TEXT("scale"), Scale);
				const double Yaw = (*Item)->GetNumberField(TEXT("yaw_degrees"));
				Batch->AddInstance(FTransform(FRotator(0.0, Yaw, 0.0), Location, Scale));
				++Total;
			}
		}
		Batch->RegisterComponent();
	}
	if (Total > 0)
	{
		UE_LOG(LogHurlingGame, Display, TEXT("Ashfield surroundings: %d instanced trees placed."), Total);
	}
}

bool AHurlingPitch::FillAuthoredCrowd(const FStadiumKit& Stadium)
{
	// Prefer the GPU VAT non-Nanite 3-LOD animated crowd when present, falling back to legacy static spectators.
	TSharedPtr<FJsonObject> Palette = HurlingVenue::ReadData(TEXT("crowd_vat_palette.json"));
	const bool bUsingVat = Palette.IsValid();
	if (!Palette)
	{
		Palette = HurlingVenue::ReadData(TEXT("crowd_palette.json"));
	}
	const TSharedPtr<FJsonObject> SeatRows = HurlingVenue::ReadData(TEXT("crowd_rows.json"));
	const TArray<TSharedPtr<FJsonValue>>* Meshes = nullptr;
	const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
	if (!Palette || !SeatRows || !Palette->TryGetArrayField(TEXT("meshes"), Meshes)
		|| !SeatRows->TryGetArrayField(TEXT("rows"), Rows))
	{
		return false;
	}
	const FString MeshFolder = bUsingVat ? TEXT("Crowd/VAT/Meshes") : TEXT("Crowd/Meshes");

	struct FVariant
	{
		UHierarchicalInstancedStaticMeshComponent* Batch;
		float CumulativeWeight;
	};
	TArray<FVariant> Options[2];
	for (const TSharedPtr<FJsonValue>& Item : *Meshes)
	{
		const TSharedPtr<FJsonObject>* Entry = nullptr;
		double Weight = 0;
		FString Name;
		bool bSeated = false;
		if (!Item->TryGetObject(Entry) || !(*Entry)->TryGetStringField(TEXT("name"), Name)
			|| !(*Entry)->TryGetNumberField(TEXT("weight"), Weight) || Weight <= 0
			|| !(*Entry)->TryGetBoolField(TEXT("seated"), bSeated))
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("Skipping an invalid spectator entry."));
			continue;
		}
		UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(MeshFolder, Name);
		if (!Shape || !Shape->GetMaterial(0))
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("Spectator %s has no mesh or material."), *Name);
			continue;
		}
		auto* Batch = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
		AddInstanceComponent(Batch);
		Batch->SetupAttachment(RootComponent);
		Batch->SetMobility(EComponentMobility::Static);
		Batch->SetStaticMesh(Shape);
		Batch->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Batch->SetCanEverAffectNavigation(false);
		Batch->SetCastShadow(false);
		Batch->bAffectDistanceFieldLighting = false;
		Batch->bAffectDynamicIndirectLighting = false;
		Batch->SetWorldPositionOffsetDisableDistance(bUsingVat ? 12000 : 15500);
		Batch->SetCullDistances(22000, bUsingVat ? 32000 : 30000);
		auto* Material = UMaterialInstanceDynamic::Create(Shape->GetMaterial(0), Batch);
		Batch->SetMaterial(0, Material);
		SpectatorMaterials.Add(Material);
		// Keep seated/standing match crowds composed rather than waving arms in unison.
		const float CalmWeight = static_cast<float>(Weight)
			* (Name.Contains(TEXT("ArmsUp")) || Name.Contains(TEXT("Cheer")) || Name.Contains(TEXT("FistPump")) ? 0.16f : 1.0f);
		TArray<FVariant>& Variants = Options[bSeated ? 0 : 1];
		Variants.Add({Batch, CalmWeight + (Variants.IsEmpty() ? 0.f : Variants.Last().CumulativeWeight)});
	}

	FRandomStream Random(2607);
	int32 Filled = 0;
	for (const TSharedPtr<FJsonValue>& Item : *Rows)
	{
		const TSharedPtr<FJsonObject>* Row = nullptr;
		FVector Start, Along;
		FString Stand, Kind;
		double Spacing, Yaw;
		int32 Count;
		if (!Item->TryGetObject(Row) || !HurlingVenue::ReadVector(**Row, TEXT("start"), Start)
			|| !HurlingVenue::ReadVector(**Row, TEXT("direction"), Along)
			|| !(*Row)->TryGetStringField(TEXT("stand"), Stand) || !(*Row)->TryGetStringField(TEXT("kind"), Kind)
			|| !(*Row)->TryGetNumberField(TEXT("count"), Count) || Count < 1 || Count > 300
			|| !(*Row)->TryGetNumberField(TEXT("spacing"), Spacing) || !(*Row)->TryGetNumberField(TEXT("facing_yaw_degrees"), Yaw))
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("Skipping an invalid spectator row."));
			continue;
		}
		const bool bFar = Stand == TEXT("MainStand");
		const bool bNear = Stand == TEXT("NearTerrace");
		const bool bEnd = Stand == TEXT("EndTerracePlusX");
		const bool bSeated = Kind == TEXT("seat");
		const TArray<FVariant>& Variants = Options[bSeated ? 0 : 1];
		const bool bAuthoredStand = (bFar && Stadium.bFarStand) || (bNear && Stadium.bNearStand) || (bEnd && Stadium.bEndStands);
		if (!bAuthoredStand || Variants.IsEmpty())
		{
			continue;
		}
		const float Occupancy = bSeated ? .91f : bNear ? .40f : .52f;
		for (int32 Mirror = 0; Mirror < (bEnd ? 2 : 1); ++Mirror)
		{
			for (int32 Index = 0; Index < Count; ++Index)
			{
				if (Random.FRand() > Occupancy)
				{
					continue;
				}
				const float Choice = Random.FRand() * Variants.Last().CumulativeWeight;
				const FVariant* Variant = Variants.FindByPredicate([Choice](const FVariant& Entry)
				{
					return Choice <= Entry.CumulativeWeight;
				});
				FVector At = Start + Along * (Index * Spacing + Random.FRandRange(-4.f, 4.f));
				if (Mirror > 0)
				{
					At = FVector(-At.X, -At.Y, At.Z);
				}
				const FRotator Facing(0, Yaw - 90.0 + 180.0 * Mirror + Random.FRandRange(-11.f, 11.f), 0);
				(Variant ? Variant : &Variants.Last())->Batch->AddInstance(FTransform(Facing, At));
				++Filled;
			}
		}
	}
	for (const TArray<FVariant>& Variants : Options)
	{
		for (const FVariant& Variant : Variants)
		{
			Variant.Batch->RegisterComponent();
		}
	}
	// Line of match-day stewards standing along the far concrete retaining wall and tunnel portal.
	if (Stadium.bFarStand && !Options[1].IsEmpty())
	{
		if (UStaticMesh* StewardShape = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Crowd/Meshes"), TEXT("SM_Spectator_OlderMan_Stand_Coat")))
		{
			auto* Stewards = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
			AddInstanceComponent(Stewards);
			Stewards->SetupAttachment(RootComponent);
			Stewards->SetMobility(EComponentMobility::Static);
			Stewards->SetStaticMesh(StewardShape);
			Stewards->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Stewards->SetCanEverAffectNavigation(false);
			Stewards->SetCullDistances(22000, 30000);
			for (const double X : {-6200.0, -4800.0, -3400.0, -2100.0, -520.0, 520.0, 2100.0, 3400.0, 4800.0, 6200.0})
			{
				Stewards->AddInstance(FTransform(FRotator(0.0, 0.0, 0.0), FVector(X, -5240.0, 2.0)));
			}
			Stewards->RegisterComponent();
		}
	}
	UE_LOG(LogHurlingGame, Display, TEXT("Ashfield crowd: %d spectators in %d mesh batches."), Filled, SpectatorMaterials.Num());
	return Filled > 0;
}

void AHurlingPitch::ReactToScore(double ScoringEnd)
{
	const float WaveOriginX = static_cast<float>(ScoringEnd * HurlingPractice::GoalLine);
	for (UMaterialInstanceDynamic* Material : SpectatorMaterials)
	{
		Material->SetScalarParameterValue(TEXT("WaveOriginX"), WaveOriginX);
		Material->SetScalarParameterValue(TEXT("WaveElapsed"), -1.f);
		Material->SetScalarParameterValue(TEXT("Excitement"), 1.f);
	}
	GetWorldTimerManager().SetTimer(CrowdReactionTimer, this, &AHurlingPitch::CalmCrowd, 3.6f, false);
}

void AHurlingPitch::CalmCrowd()
{
	for (UMaterialInstanceDynamic* Material : SpectatorMaterials)
	{
		Material->SetScalarParameterValue(TEXT("Excitement"), 0.f);
	}
}

void AHurlingPitch::BuildEndMarkings(UInstancedStaticMeshComponent& Lines, double End)
{
	using namespace HurlingPractice;
	constexpr double PaintZ = .8;
	constexpr double PaintWidth = 10.0;
	for (const FVector2D& BoxSize : {FVector2D(450, 700), FVector2D(1300, 950)})
	{
		const double Front = End * (GoalLine - BoxSize.X);
		for (double Edge : {-BoxSize.Y, BoxSize.Y})
		{
			Span(Lines, FVector(End * GoalLine, Edge, PaintZ), FVector(Front, Edge, PaintZ), PaintWidth, 1);
		}
		if (BoxSize.X < 1300) // The 13 m line already closes the large rectangle.
		{
			Span(Lines, FVector(Front, -BoxSize.Y, PaintZ), FVector(Front, BoxSize.Y, PaintZ), PaintWidth, 1);
		}
	}

	constexpr int32 Segments = 64;
	FVector Previous = PenaltyArcPoint(End, 0) + FVector(0, 0, PaintZ);
	for (int32 Segment = 1; Segment <= Segments; ++Segment)
	{
		const FVector Current = PenaltyArcPoint(End, static_cast<double>(Segment) / Segments) + FVector(0, 0, PaintZ);
		Span(Lines, Previous, Current, PaintWidth, 1);
		Previous = Current;
	}
}

void AHurlingPitch::AddNetCollision(const FVector& Centre, const FVector& Size, FName Tag)
{
	auto* Panel = NewObject<UBoxComponent>(this);
	AddInstanceComponent(Panel);
	Panel->SetupAttachment(RootComponent);
	Panel->SetMobility(EComponentMobility::Static);
	Panel->SetRelativeLocation(Centre);
	Panel->SetBoxExtent(Size * .5);
	Panel->SetCollisionObjectType(ECC_WorldStatic);
	Panel->SetCollisionResponseToAllChannels(ECR_Ignore);
	Panel->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
	Panel->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Panel->SetCanEverAffectNavigation(false);
	Panel->ComponentTags.Add(Tag);
	Panel->RegisterComponent();
}

void AHurlingPitch::BuildNets(UInstancedStaticMeshComponent& Fixtures, UInstancedStaticMeshComponent& GoalMesh,
	UInstancedStaticMeshComponent& BackstopMesh, UInstancedStaticMeshComponent& BackstopFrame,
	const FGoalKit& GoalKit, double End)
{
	using namespace HurlingPractice;
	constexpr double GoalDepth = 200;
	constexpr double MeshSpacing = 18;
	constexpr double Cord = 1.25;
	const double Front = End * (GoalLine + PostHalfThickness * 2);
	const double Back = Front + End * GoalDepth;
	const double RoofZ = CrossbarHeight + CrossbarThickness * .5;
	const double Width = 2 * PostOffset;
	const FVector Depth(End * GoalDepth, 0, 0);
	const FVector Across(0, Width, 0);
	const FVector Up(0, 0, RoofZ);
	if (!GoalKit.bNet)
	{
		MeshPanel(GoalMesh, FVector(Back, -PostOffset, 0), Across, Up, MeshSpacing, Cord);
		MeshPanel(GoalMesh, FVector(Front, -PostOffset, RoofZ), Across, Depth, MeshSpacing, Cord);
	}
	AddNetCollision(FVector(Back, 0, RoofZ * .5), FVector(4, Width, RoofZ), GoalNetTag);
	AddNetCollision(FVector((Front + Back) * .5, 0, RoofZ), FVector(GoalDepth, Width, 4), GoalNetTag);
	for (double Edge : {-PostOffset, PostOffset})
	{
		if (!GoalKit.bNet)
		{
			MeshPanel(GoalMesh, FVector(Front, Edge, 0), Depth, Up, MeshSpacing, Cord);
		}
		AddNetCollision(FVector((Front + Back) * .5, Edge, RoofZ * .5), FVector(GoalDepth, 4, RoofZ), GoalNetTag);
		if (!GoalKit.bPosts)
		{
			Span(Fixtures, FVector(Front, Edge, RoofZ), FVector(Back, Edge, RoofZ), 5, 5);
			Span(Fixtures, FVector(Back, Edge, 0), FVector(Back, Edge, RoofZ), 5, 5);
		}
	}

	constexpr double StopHalfWidth = 1230;
	constexpr double StopHeight = 905;
	const double StopX = End * (GoalLine + 625);
	if (!GoalKit.bBackstopNet)
	{
		MeshPanel(BackstopMesh, FVector(StopX, -StopHalfWidth, 0), FVector(0, StopHalfWidth * 2, 0),
			FVector(0, 0, StopHeight), 39, 1.7);
	}
	AddNetCollision(FVector(StopX, 0, StopHeight * .5), FVector(4, StopHalfWidth * 2, StopHeight), BackstopTag);
	if (!GoalKit.bBackstopFrame)
	{
		for (double Edge : {-StopHalfWidth, StopHalfWidth})
		{
			Box(BackstopFrame, FVector(StopX, Edge, StopHeight * .5), FVector(13, 13, StopHeight));
		}
		Span(BackstopFrame, FVector(StopX, -StopHalfWidth, StopHeight), FVector(StopX, StopHalfWidth, StopHeight), 3, 3);
	}
}

void AHurlingPitch::BeginPlay()
{
	Super::BeginPlay();
	using namespace HurlingPractice;

	if (!Cube || !Cylinder || !BaseMaterial)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Cannot build Ashfield stadium: the engine shapes or material are missing."));
		return;
	}

	const bool bAuthoredTurf = SpawnTurf();
	const FGoalKit GoalKit = SpawnGoals();
	const FStadiumKit Stadium = SpawnStadium();
	SpawnSurroundings();
	const bool bAuthoredCrowd = FillAuthoredCrowd(Stadium);
	FActorSpawnParameters LiveSpawn;
	LiveSpawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	LiveSpawn.Owner = this;
	LiveProps = GetWorld()->SpawnActor<AHurlingStadiumLiveProps>(FVector::ZeroVector, FRotator::ZeroRotator, LiveSpawn);
	SidelineCast = GetWorld()->SpawnActor<AHurlingSidelineCast>(FVector::ZeroVector, FRotator::ZeroRotator, LiveSpawn);
	TurfShells = GetWorld()->SpawnActor<AHurlingTurfShellActor>(FVector::ZeroVector, FRotator::ZeroRotator, LiveSpawn);
	// Replace legacy sparse toothpick clumps visually with the continuous 6-layer shell-fur pitch turf.
	if (TurfShells && TurfShells->GetTurfShellMesh() && TurfShells->GetTurfShellMesh()->GetStaticMesh()
		&& LiveProps && LiveProps->GetTurfDetail())
	{
		LiveProps->GetTurfDetail()->SetTurfVisible(false);
	}
	BindLevelLighting();
	ApplyLook();

	static bool bLightingCallbackRegistered = false;
	if (!bLightingCallbackRegistered)
	{
		bLightingCallbackRegistered = true;
		if (IConsoleVariable* PresetVar = CVarHurlLightingPreset.AsVariable())
		{
			PresetVar->SetOnChangedCallback(FConsoleVariableDelegate::CreateStatic(&OnLightingPresetCVarChanged));
		}
	}

	const EHurlLightingPreset InitialPreset = ShouldStartFloodlit(GetWorld())
		? EHurlLightingPreset::FloodlitEvening
		: EHurlLightingPreset::SummerAfternoon;
	ApplyLightingPreset(InitialPreset);
	GetWorldTimerManager().SetTimerForNextTick(this, &AHurlingPitch::SyncCameraExposure);

	auto& Apron = MakeBatch(TEXT("Apron"), FColor(103, 113, 108));
	Box(Apron, FVector(0, 0, -15), FVector(2 * (StandFrontX + ApronDepth), 2 * (StandFrontY + ApronDepth), 26));

	auto& GrassA = MakeBatch(TEXT("MownGrass"), TurfMaterial ? FColor(249, 252, 239) : FColor(75, 135, 62),
		false, nullptr, TurfMaterial);
	auto& GrassB = MakeBatch(TEXT("AlternateGrass"), TurfMaterial ? FColor(232, 241, 220) : FColor(65, 123, 56),
		false, nullptr, TurfMaterial);
	constexpr int32 Strips = 14;
	constexpr double StripWidth = 2 * GoalLine / Strips;
	for (int32 Strip = 0; !bAuthoredTurf && Strip < Strips; ++Strip)
	{
		Box(Strip % 2 ? GrassA : GrassB, FVector(-GoalLine + StripWidth * (Strip + 0.5), 0, -2.5),
			FVector(StripWidth, 2 * Touchline, 5));
	}

	// The authored turf carries its own paint, so the procedural markings only draw when it is missing.
	auto& Lines = MakeBatch(TEXT("PitchMarkings"), FColor(235, 243, 231));
	Lines.SetCastShadow(false);
	Lines.SetVisibility(!bAuthoredTurf);
	const auto AcrossPitch = [&Lines](double X)
	{
		Box(Lines, FVector(X, 0, 0.7), FVector(10, 2 * Touchline + 10, 1));
	};
	AcrossPitch(0);

	auto& Mark = MakeBatch(TEXT("PracticeMark"), FColor(250, 186, 66));
	PracticeStartMarkers = &Mark;
	Mark.SetVisibility(bShowPracticeStart);
	const double MarkX = StartTransform().GetLocation().X;
	Box(Mark, FVector(MarkX, -72, 0.9), FVector(110, 9, 1));
	Box(Mark, FVector(MarkX, 72, 0.9), FVector(110, 9, 1));

	auto& Gates = MakeBatch(TEXT("PassGates"), FColor(85, 204, 235));
	PassGateMarkers = &Gates;
	Gates.SetVisibility(bShowPassGates);
	Gates.SetCastShadow(false);
	constexpr int32 RingSegments = 16;
	for (const FVector& Gate : PassGates)
	{
		for (int32 Segment = 0; Segment < RingSegments; ++Segment)
		{
			const double Angle = UE_TWO_PI * Segment / RingSegments;
			const FVector Position = Gate + FVector(FMath::Cos(Angle) * GateRadius, FMath::Sin(Angle) * GateRadius, 1.5);
			const FQuat Tangent(FVector::UpVector, Angle + UE_HALF_PI);
			Gates.AddInstance(FTransform(Tangent, Position, FVector(0.52, 0.13, 0.02)));
		}
	}

	auto& Posts = MakeBatch(TEXT("GoalPosts"), FColor(245, 241, 231), true, Cylinder);
	Posts.ComponentTags.Add(PostTag);
	auto& Bars = MakeBatch(TEXT("Crossbars"), FColor(245, 241, 231), true);
	Bars.ComponentTags.Add(PostTag);
	auto& Fixtures = MakeBatch(TEXT("NetSupports"), FColor(192, 205, 194));
	auto& GoalMesh = MakeBatch(TEXT("WhiteGoalNet"), FColor(233, 237, 223));
	auto& BackstopMesh = MakeBatch(TEXT("BallStopNetting"), FColor(120, 139, 120));
	auto& BackstopFrame = MakeBatch(TEXT("BallStopFrame"), FColor(87, 105, 96));
	GoalMesh.SetCastShadow(false);
	BackstopMesh.SetCastShadow(false);
	// Authored posts are visual only; retain the separate gameplay collision.
	Posts.SetVisibility(!GoalKit.bPosts);
	Bars.SetVisibility(!GoalKit.bPosts);
	auto& Wall = MakeBatch(TEXT("RetainingWalls"), FColor(33, 54, 60), true);
	// The retaining walls keep the ball in play; the authored perimeter draws the real hoardings in front of them.
	Wall.SetVisibility(!Stadium.bPerimeter);
	auto& Fascia = MakeBatch(TEXT("StandTrim"), FColor(177, 175, 154));
	auto& Concrete = MakeBatch(TEXT("Terraces"), FColor(148, 147, 140));
	auto& Seats = MakeBatch(TEXT("StandSeating"), FColor(64, 81, 78));
	auto& Roof = MakeBatch(TEXT("StandCanopies"), FColor(44, 71, 79));
	auto& ClaretBoards = MakeBatch(TEXT("ClaretBoards"), FColor(100, 39, 54));
	auto& BlueBoards = MakeBatch(TEXT("BlueBoards"), FColor(44, 63, 91));
	const FColor Coats[] = {FColor(44, 97, 122), FColor(194, 169, 127), FColor(104, 51, 52),
		FColor(55, 66, 75), FColor(103, 133, 87), FColor(222, 155, 44)};
	const FColor Faces[] = {FColor(191, 131, 105), FColor(212, 165, 133), FColor(137, 83, 60),
		FColor(166, 112, 82), FColor(214, 159, 111), FColor(105, 68, 51)};
	UInstancedStaticMeshComponent* Crowd[UE_ARRAY_COUNT(Coats)] = {};
	if (!bAuthoredCrowd && SpectatorMesh && CrowdMaterial)
	{
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Coats); ++Index)
		{
			auto& Spectators = MakeBatch(*FString::Printf(TEXT("Crowd_%d"), Index), Coats[Index],
				false, SpectatorMesh, CrowdMaterial);
			// The legacy tint shader is not authored for Nanite; the authored crowd has its own material.
			Spectators.SetForceDisableNanite(true);
			Spectators.SetMaterialByName(TEXT("SpectatorSkin"), HurlingVisuals::Tint(CrowdMaterial, &Spectators, Faces[Index]));
			Spectators.SetMaterialByName(TEXT("Hair"), HurlingVisuals::Tint(CrowdMaterial, &Spectators, FColor(41, 31, 26)));
			Spectators.SetMaterialByName(TEXT("Trousers"), HurlingVisuals::Tint(CrowdMaterial, &Spectators, FColor(38, 47, 54)));
			Crowd[Index] = &Spectators;
		}
	}
	FRandomStream Seating(2607);
	const auto FillRow = [&Crowd, &Seating](FVector Centre, FVector Along, double Yaw, float Occupancy)
	{
		if (!Crowd[0])
		{
			return;
		}
		for (int32 Seat = 0; Seat < 24; ++Seat)
		{
			if (Seating.FRand() > Occupancy)
			{
				continue;
			}
			const FVector At = Centre + Along * ((Seat - 11.5) * 87.0 + Seating.FRandRange(-10.0, 10.0));
			const double Scale = Seating.FRandRange(.82, 1.06);
			const FRotator Facing(0, Yaw + Seating.FRandRange(-11.0, 11.0), 0);
			Crowd[Seating.RandRange(0, UE_ARRAY_COUNT(Crowd) - 1)]->AddInstance(FTransform(Facing, At, FVector(Scale)));
		}
	};
	constexpr double Thickness = 2 * PostHalfThickness;
	for (double Side : {-1.0, 1.0})
	{
		Box(Lines, FVector(0, Side * Touchline, 0.8), FVector(2 * GoalLine + 10, 10, 1));
		for (double Offset : {0.0, 1300.0, TwentyMetreLine, 4500.0, 6500.0})
		{
			AcrossPitch(Side * (GoalLine - Offset));
		}
		BuildEndMarkings(Lines, Side);

		const double PostX = Side * (GoalLine + PostHalfThickness);
		for (double PostSide : {-1.0, 1.0})
		{
			Box(Posts, FVector(PostX, PostSide * PostOffset, PostHeight * 0.5),
				FVector(Thickness, Thickness, PostHeight));
		}
		Box(Bars, FVector(PostX, 0, CrossbarHeight + CrossbarThickness * .5),
			FVector(Thickness, 2 * PostOffset, CrossbarThickness));
		BuildNets(Fixtures, GoalMesh, BackstopMesh, BackstopFrame, GoalKit, Side);

		Box(Wall, FVector(0, Side * StandFrontY, 62), FVector(2 * StandFrontX, 32, 124));
		Box(Wall, FVector(Side * StandFrontX, 0, 62), FVector(32, 2 * StandFrontY + 32, 124));
		if (!Stadium.bPerimeter)
		{
			Box(Fascia, FVector(0, Side * (StandFrontY - 17), 111), FVector(2 * StandFrontX, 4, 9));
			Box(Fascia, FVector(Side * (StandFrontX - 17), 0, 111), FVector(4, 2 * StandFrontY, 9));
		}

		const bool bBroadcastBackdrop = Side < 0;
		const bool bSideAuthored = bBroadcastBackdrop ? Stadium.bFarStand : Stadium.bNearStand;
		const int32 SideRows = bBroadcastBackdrop ? 13 : 8;
		for (int32 Row = 0; Row < SideRows; ++Row)
		{
			const double Height = 142 + Row * 43;
			const double Depth = 100 + Row * 167;
			for (int32 Bay = 0; !bSideAuthored && Bay < 6; ++Bay)
			{
				const double X = (Bay - 2.5) * 2390;
				const double Y = Side * (StandFrontY + Depth);
				Box(Concrete, FVector(X, Y, Height * 0.5), FVector(2260, 166, Height));
				Box(Seats, FVector(X, Y, Height + 12), FVector(2180, 71, 24));
				FillRow(FVector(X, Y, Height - 14), FVector::ForwardVector, -90 * Side, bBroadcastBackdrop ? .88f : .54f);
			}
			for (int32 Bay = 0; !Stadium.bEndStands && Row < 8 && Bay < 4; ++Bay)
			{
				const double X = Side * (StandFrontX + Depth);
				const double Y = (Bay - 1.5) * 2350;
				Box(Concrete, FVector(X, Y, Height * 0.5), FVector(166, 2210, Height));
				Box(Seats, FVector(X, Y, Height + 12), FVector(71, 2130, 24));
				FillRow(FVector(X, Y, Height - 14), FVector::RightVector, Side > 0 ? 180 : 0, .54f);
			}
		}

		const double RoofY = Side * (StandFrontY + (bBroadcastBackdrop ? 1265 : 1000));
		const double RoofHeight = bBroadcastBackdrop ? 1000 : 690;
		const double RoofDepth = bBroadcastBackdrop ? 2100 : 1610;
		if (!bSideAuthored)
		{
			Box(Roof, FVector(0, RoofY, RoofHeight), FVector(9800, RoofDepth, 45));
			Box(Fascia, FVector(0, RoofY - Side * (RoofDepth * .5 + 10), RoofHeight - 6), FVector(9800, 27, 24));
			for (double X : {-4780.0, -2390.0, 0.0, 2390.0, 4780.0})
			{
				Box(Roof, FVector(X, RoofY + Side * (RoofDepth * .5 - 195), (RoofHeight - 10) * .5),
					FVector(48, 48, RoofHeight - 10));
			}
		}
		if (bBroadcastBackdrop && !Stadium.bPerimeter)
		{
			const TCHAR* BoardCopy[] = {TEXT("ASHFIELD"), TEXT("CLUB HURLING"), TEXT("MATCH DAY")};
			for (int32 Board = 0; Board < 12; ++Board)
			{
				const double X = (Board - 5.5) * 1240.0;
				const double Y = -StandFrontY + 28;
				Box(Board % 2 == 0 ? ClaretBoards : BlueBoards, FVector(X, Y, 49), FVector(1210, 18, 98));
				auto* Title = NewObject<UTextRenderComponent>(this);
				AddInstanceComponent(Title);
				Title->SetupAttachment(RootComponent);
				Title->SetRelativeLocation(FVector(X, Y + 10, 52));
				Title->SetRelativeRotation(FRotator(0, 90, 0));
				Title->SetHorizontalAlignment(EHTA_Center);
				Title->SetVerticalAlignment(EVRTA_TextCenter);
				Title->SetText(FText::FromString(BoardCopy[Board % UE_ARRAY_COUNT(BoardCopy)]));
				Title->SetTextRenderColor(FColor(244, 241, 228));
				Title->SetWorldSize(57);
				Title->RegisterComponent();
			}
		}
	}

	// Spectators on the real seats of every authored stand, taken from the stadium's own row list.
	const TSharedPtr<FJsonObject> SeatRows = Crowd[0] && !bAuthoredCrowd ? HurlingVenue::ReadData(TEXT("crowd_rows.json")) : nullptr;
	const TArray<TSharedPtr<FJsonValue>>* RowList = nullptr;
	if (SeatRows && SeatRows->TryGetArrayField(TEXT("rows"), RowList))
	{
		for (const TSharedPtr<FJsonValue>& Item : *RowList)
		{
			const TSharedPtr<FJsonObject>* Row = nullptr;
			FVector Start, Along;
			if (!Item->TryGetObject(Row) || !HurlingVenue::ReadVector(**Row, TEXT("start"), Start)
				|| !HurlingVenue::ReadVector(**Row, TEXT("direction"), Along) || (*Row)->GetStringField(TEXT("kind")) != TEXT("seat"))
			{
				continue;
			}
			const FString Stand = (*Row)->GetStringField(TEXT("stand"));
			if (Stand.StartsWith(TEXT("Main")) ? !Stadium.bFarStand : Stand.StartsWith(TEXT("Near")) ? !Stadium.bNearStand
				: !Stadium.bEndStands)
			{
				continue;
			}
			const int32 SeatCount = static_cast<int32>((*Row)->GetNumberField(TEXT("count")));
			const double Spacing = (*Row)->GetNumberField(TEXT("spacing"));
			const double Yaw = (*Row)->GetNumberField(TEXT("facing_yaw_degrees"));
			for (int32 Seat = 0; Seat < SeatCount; ++Seat)
			{
				if (Seating.FRand() > .9f)
				{
					continue;
				}
				const FVector At = Start + Along * (Spacing * Seat) + FVector(0, 0, -3);
				Crowd[Seating.RandRange(0, UE_ARRAY_COUNT(Crowd) - 1)]->AddInstance(FTransform(
					FRotator(0, Yaw + Seating.FRandRange(-9.0, 9.0), 0), At, FVector(Seating.FRandRange(.9, 1.04))));
			}
		}
	}

	if (!Stadium.bEndStands)
	{
		const FVector SignCentre(StandFrontX + 850, 1570, 590);
		Box(Roof, SignCentre, FVector(40, 1540, 225));

		UTextRenderComponent* Sign = NewObject<UTextRenderComponent>(this, TEXT("AshfieldSign"));
		AddInstanceComponent(Sign);
		Sign->SetupAttachment(RootComponent);
		Sign->SetRelativeLocation(SignCentre - FVector(21, 0, 0));
		Sign->SetRelativeRotation(FRotator(0, 180, 0));
		Sign->SetHorizontalAlignment(EHTA_Center);
		Sign->SetVerticalAlignment(EVRTA_TextCenter);
		Sign->SetText(FText::FromString(TEXT("ASHFIELD  /  TRAINING")));
		Sign->SetTextRenderColor(FColor(255, 226, 172));
		Sign->SetWorldSize(105);
		Sign->RegisterComponent();
	}
	CrowdAudio->Play();
}
