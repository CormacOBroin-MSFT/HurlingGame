#include "HurlingPortraitRig.h"

#include "Animation/AnimSequence.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "HurlingGame.h"
#include "HurlingVenue.h"
#include "HurlingVisuals.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "ShowFlags.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	FColor DefaultStudioSlotColor(const FString& SlotName)
	{
		if (SlotName == TEXT("HelmetTrim"))
		{
			return FColor(24, 28, 34);
		}
		if (SlotName == TEXT("Cage") || SlotName == TEXT("HurleyBand"))
		{
			return FColor(147, 155, 159);
		}
		if (SlotName.StartsWith(TEXT("Eye")) || SlotName.StartsWith(TEXT("Teeth")))
		{
			return FColor(227, 233, 223);
		}
		if (SlotName == TEXT("Shorts") || SlotName == TEXT("Numbers"))
		{
			return FColor(228, 231, 220);
		}
		if (SlotName.StartsWith(TEXT("Boot")) || SlotName == TEXT("HurleyGrip"))
		{
			return FColor(25, 34, 49);
		}
		if (SlotName.StartsWith(TEXT("Hurley")))
		{
			return FColor(192, 149, 93);
		}
		return FColor(196, 138, 114);
	}
}

AHurlingPortraitRig::AHurlingPortraitRig()
{
	PrimaryActorTick.bCanEverTick = false;

	StudioRoot = CreateDefaultSubobject<USceneComponent>(TEXT("StudioRoot"));
	SetRootComponent(StudioRoot);

	// SK_AshfieldHurler faces +Y in mesh space; yaw -90 faces +X, slight +12 deg turn gives a flattering broadcast 3/4 portrait.
	StudioMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("StudioHurlerMesh"));
	StudioMesh->SetupAttachment(StudioRoot);
	StudioMesh->SetRelativeLocation(FVector::ZeroVector);
	StudioMesh->SetRelativeRotation(FRotator(0.f, -102.f, 0.f));
	StudioMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	StudioMesh->SetCanEverAffectNavigation(false);
	StudioMesh->SetGenerateOverlapEvents(false);
	StudioMesh->SetCastShadow(false);
	StudioMesh->SetComponentTickEnabled(false);
	StudioMesh->SetSkeletalMesh(HurlingVisuals::Find<USkeletalMesh>(TEXT("Hurler"), TEXT("SK_AshfieldHurler")));

	StudioBackdrop = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("StudioBackdrop"));
	StudioBackdrop->SetupAttachment(StudioRoot);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		StudioBackdrop->SetStaticMesh(CubeMesh.Object);
	}
	StudioBackdrop->SetRelativeLocation(FVector(-95.f, 0.f, 160.f));
	StudioBackdrop->SetRelativeScale3D(FVector(0.08f, 2.8f, 2.2f));
	StudioBackdrop->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	StudioBackdrop->SetCanEverAffectNavigation(false);
	StudioBackdrop->SetCastShadow(false);

	// Calibrated to Ashfield's fixed-exposure (AutoExposure=False) pipeline so headshots have balanced studio contrast.
	KeyLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("StudioKeyLight"));
	KeyLight->SetupAttachment(StudioRoot);
	KeyLight->SetRelativeLocation(FVector(115.f, -72.f, 205.f));
	KeyLight->SetIntensityUnits(ELightUnits::Candelas);
	KeyLight->SetIntensity(6.4f);
	KeyLight->SetLightColor(FColor(255, 248, 238));
	KeyLight->SetAttenuationRadius(420.f);
	KeyLight->SetSourceRadius(26.f);
	KeyLight->SetCastShadows(false);

	FillLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("StudioFillLight"));
	FillLight->SetupAttachment(StudioRoot);
	FillLight->SetRelativeLocation(FVector(108.f, 92.f, 166.f));
	FillLight->SetIntensityUnits(ELightUnits::Candelas);
	FillLight->SetIntensity(2.7f);
	FillLight->SetLightColor(FColor(224, 236, 255));
	FillLight->SetAttenuationRadius(420.f);
	FillLight->SetSourceRadius(40.f);
	FillLight->SetCastShadows(false);

	RimLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("StudioRimLight"));
	RimLight->SetupAttachment(StudioRoot);
	RimLight->SetRelativeLocation(FVector(-66.f, -48.f, 212.f));
	RimLight->SetIntensityUnits(ELightUnits::Candelas);
	RimLight->SetIntensity(2.1f);
	RimLight->SetLightColor(FColor(235, 244, 255));
	RimLight->SetAttenuationRadius(360.f);
	RimLight->SetSourceRadius(20.f);
	RimLight->SetCastShadows(false);

	// Narrow telephoto portrait lens framing head, helmet, collar, and upper shoulders cleanly.
	const FVector CameraLoc(94.f, 12.f, 163.f);
	const FVector LookTarget(0.f, 0.f, 159.f);
	PortraitCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("PortraitCapture"));
	PortraitCapture->SetupAttachment(StudioRoot);
	PortraitCapture->SetRelativeLocation(CameraLoc);
	PortraitCapture->SetRelativeRotation((LookTarget - CameraLoc).GetSafeNormal().Rotation());
	PortraitCapture->FOVAngle = 28.f;
	PortraitCapture->bCaptureEveryFrame = false;
	PortraitCapture->bCaptureOnMovement = false;
	PortraitCapture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
	PortraitCapture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
	PortraitCapture->bAlwaysPersistRenderingState = false;

	PortraitCapture->ShowFlags.SetAtmosphere(false);
	PortraitCapture->ShowFlags.SetFog(false);
	PortraitCapture->ShowFlags.SetVolumetricFog(false);
	PortraitCapture->ShowFlags.SetCloud(false);
	PortraitCapture->ShowFlags.SetMotionBlur(false);
	PortraitCapture->ShowFlags.SetTemporalAA(false);
	PortraitCapture->ShowFlags.SetBloom(false);

	PortraitCapture->PostProcessBlendWeight = 1.f;
	FPostProcessSettings& PP = PortraitCapture->PostProcessSettings;
	PP.bOverride_AutoExposureBias = true;
	PP.AutoExposureBias = 0.f;
	PP.bOverride_VignetteIntensity = true;
	PP.VignetteIntensity = 0.22f;
	PP.bOverride_ColorSaturation = true;
	PP.ColorSaturation = FVector4(1.06, 1.06, 1.06, 1.0);
	PP.bOverride_ColorContrast = true;
	PP.ColorContrast = FVector4(1.04, 1.04, 1.04, 1.0);

	BaseTintMaterial = HurlingVisuals::Find<UMaterialInterface>(TEXT("Hurler"), TEXT("M_HurlerTint"));
	if (!BaseTintMaterial)
	{
		BaseTintMaterial = HurlingVisuals::FindTintMaterial();
	}
}

void AHurlingPortraitRig::BeginPlay()
{
	Super::BeginPlay();

	// Guarantee the studio mini-booth sits safely beneath the stadium out of sight of live broadcast cameras.
	if (GetActorLocation().Z > -1000.0)
	{
		SetActorLocation(DefaultStudioLocation(), false, nullptr, ETeleportType::TeleportPhysics);
	}

	EnsureResourcesInitialized();
}

void AHurlingPortraitRig::EnsureResourcesInitialized()
{
	if (bResourcesInitialized)
	{
		return;
	}
	bResourcesInitialized = true;

	const auto MakeTarget = [this](const TCHAR* Name)
	{
		UTextureRenderTarget2D* RT = NewObject<UTextureRenderTarget2D>(this, Name);
		RT->RenderTargetFormat = RTF_RGBA8;
		RT->ClearColor = FLinearColor(0.05f, 0.07f, 0.09f, 1.f);
		RT->bAutoGenerateMips = false;
		RT->InitCustomFormat(PortraitSize, PortraitSize, PF_B8G8R8A8, false);
		if (FApp::CanEverRender() && !IsRunningCommandlet())
		{
			RT->UpdateResourceImmediate(true);
		}
		return RT;
	};
	HomePortraitTarget = MakeTarget(TEXT("RT_HomePlayerPortrait"));
	AwayPortraitTarget = MakeTarget(TEXT("RT_AwayPlayerPortrait"));

	if (StudioBackdrop && BaseTintMaterial)
	{
		BackdropMaterial = HurlingVisuals::Tint(BaseTintMaterial, StudioBackdrop, FColor(16, 22, 30));
		StudioBackdrop->SetMaterial(0, BackdropMaterial);
	}

	if (StudioMesh && StudioMesh->GetSkeletalMeshAsset())
	{
		if (UAnimSequence* IdlePose = HurlingVenue::TryLoad<UAnimSequence>(TEXT("Hurler/Animation"), TEXT("A_Idle_Free")))
		{
			StudioMesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			StudioMesh->SetAnimation(IdlePose);
			StudioMesh->SetPosition(0.f, false);
			StudioMesh->bPauseAnims = true;
			StudioMesh->TickAnimation(0.f, false);
			StudioMesh->RefreshBoneTransforms();
		}
		InitializeSlotMaterials();
	}
	else
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("AHurlingPortraitRig could not load SK_AshfieldHurler."));
	}

	if (PortraitCapture)
	{
		PortraitCapture->ClearShowOnlyComponents();
		if (StudioMesh)
		{
			PortraitCapture->ShowOnlyComponent(StudioMesh);
		}
		if (StudioBackdrop)
		{
			PortraitCapture->ShowOnlyComponent(StudioBackdrop);
		}
	}
}

void AHurlingPortraitRig::InitializeSlotMaterials()
{
	MeshSlotMaterials.Reset();
	if (!StudioMesh || !StudioMesh->GetSkeletalMeshAsset())
	{
		return;
	}

	const TArray<FName> Slots = StudioMesh->GetMaterialSlotNames();
	MeshSlotMaterials.Reserve(Slots.Num());
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FName Slot = Slots[Index];
		const FString SlotName = Slot.ToString();
		UMaterialInterface* Current = StudioMesh->GetMaterial(Index);
		if (!Current || !Current->GetPathName().StartsWith(TEXT("/Game/Ashfield/Hurler/")))
		{
			const FString Surface = Slot == TEXT("Numbers") ? TEXT("M_HurlerNumbers") : TEXT("MI_Hurler_") + SlotName;
			Current = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), Surface);
		}

		UMaterialInstanceDynamic* Dynamic = nullptr;
		if (Current)
		{
			Dynamic = StudioMesh->CreateDynamicMaterialInstance(Index, Current);
		}
		else if (BaseTintMaterial)
		{
			Dynamic = HurlingVisuals::Tint(BaseTintMaterial, this, DefaultStudioSlotColor(SlotName));
			StudioMesh->SetMaterial(Index, Dynamic);
		}
		MeshSlotMaterials.Add(Dynamic);
	}
}

void AHurlingPortraitRig::ApplyKitMaterials(bool bHomeSlot, const FColor& Jersey, const FColor& Trim,
	const FColor& Helmet, const FColor& Skin, const FColor& Hair, int32 ShirtNumber)
{
	if (!StudioMesh || !StudioMesh->GetSkeletalMeshAsset())
	{
		return;
	}

	const FLinearColor Primary = FLinearColor::FromSRGBColor(Jersey);
	const FLinearColor Secondary = FLinearColor::FromSRGBColor(Trim);
	const FLinearColor DarkTrim = FLinearColor::FromSRGBColor(FColor(25, 34, 49));
	const TArray<FName> Slots = StudioMesh->GetMaterialSlotNames();

	for (int32 Index = 0; Index < Slots.Num() && Index < MeshSlotMaterials.Num(); ++Index)
	{
		UMaterialInstanceDynamic* Dynamic = MeshSlotMaterials[Index];
		if (!Dynamic)
		{
			continue;
		}
		const FName Slot = Slots[Index];
		const FString SlotName = Slot.ToString();
		FColor SlotCol;
		if (SlotName.StartsWith(TEXT("Skin")))
		{
			SlotCol = Skin;
		}
		else if (SlotName.StartsWith(TEXT("Hair")) || SlotName.StartsWith(TEXT("Brow")) || SlotName.StartsWith(TEXT("Lash")))
		{
			SlotCol = Hair;
		}
		else if (Slot == TEXT("Helmet"))
		{
			SlotCol = Helmet;
		}
		else if (Slot == TEXT("Jersey") || Slot == TEXT("Socks"))
		{
			SlotCol = Jersey;
		}
		else if (SlotName.StartsWith(TEXT("JerseyTrim")))
		{
			SlotCol = Trim;
		}
		else
		{
			SlotCol = DefaultStudioSlotColor(SlotName);
		}

		Dynamic->SetVectorParameterValue(TEXT("Color"), FLinearColor::FromSRGBColor(SlotCol));
		if (Slot == TEXT("Numbers"))
		{
			Dynamic->SetScalarParameterValue(TEXT("DigitA"), ShirtNumber >= 10 ? static_cast<float>(ShirtNumber / 10) : -1.f);
			Dynamic->SetScalarParameterValue(TEXT("DigitB"), static_cast<float>(FMath::Max(ShirtNumber, 0) % 10));
		}
		Dynamic->SetVectorParameterValue(TEXT("PrimaryColor"), Primary);
		Dynamic->SetVectorParameterValue(TEXT("SecondaryColor"), Secondary);
		Dynamic->SetVectorParameterValue(TEXT("TrimColor"), DarkTrim);
		Dynamic->SetVectorParameterValue(TEXT("ShortsColor"), DarkTrim);
		Dynamic->SetVectorParameterValue(TEXT("SocksColor"), bHomeSlot ? Primary : Secondary);
		if (Slot == TEXT("Jersey") || Slot == TEXT("JerseyTrim") || Slot == TEXT("Shorts"))
		{
			Dynamic->SetScalarParameterValue(TEXT("ClothFuzz"), 0.14f);
		}
		else if (Slot == TEXT("Socks"))
		{
			Dynamic->SetScalarParameterValue(TEXT("ClothFuzz"), 0.24f);
		}
	}

	if (BackdropMaterial)
	{
		// Keep a clean dark broadcast slate backdrop with a subtle 12% club-colour studio wash.
		const FLinearColor Slate(0.032f, 0.044f, 0.058f, 1.f);
		BackdropMaterial->SetVectorParameterValue(TEXT("Color"), FMath::Lerp(Slate, Primary * 0.16f, 0.25f));
	}
}

void AHurlingPortraitRig::CapturePortrait(bool bHomeSlot, const FColor& Jersey, const FColor& Trim,
	const FColor& Helmet, const FColor& Skin, const FColor& Hair, int32 ShirtNumber, USkeletalMesh* ArchetypeMesh)
{
	EnsureResourcesInitialized();

	USkeletalMesh* DesiredMesh = ArchetypeMesh ? ArchetypeMesh : (StudioMesh ? StudioMesh->GetSkeletalMeshAsset() : nullptr);
	const int32 SlotIndex = bHomeSlot ? 0 : 1;
	FPortraitSignature& Cache = CachedSignatures[SlotIndex];
	if (Cache.Matches(Jersey, Trim, Helmet, Skin, Hair, ShirtNumber, DesiredMesh))
	{
		return;
	}

	if (StudioMesh && DesiredMesh && StudioMesh->GetSkeletalMeshAsset() != DesiredMesh)
	{
		StudioMesh->SetSkeletalMesh(DesiredMesh);
		if (UAnimSequence* IdlePose = HurlingVenue::TryLoad<UAnimSequence>(TEXT("Hurler/Animation"), TEXT("A_Idle_Free")))
		{
			StudioMesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			StudioMesh->SetAnimation(IdlePose);
			StudioMesh->SetPosition(0.f, false);
			StudioMesh->bPauseAnims = true;
			StudioMesh->TickAnimation(0.f, false);
			StudioMesh->RefreshBoneTransforms();
		}
		InitializeSlotMaterials();
	}

	ApplyKitMaterials(bHomeSlot, Jersey, Trim, Helmet, Skin, Hair, ShirtNumber);

	UTextureRenderTarget2D* Target = bHomeSlot ? HomePortraitTarget.Get() : AwayPortraitTarget.Get();
	if (PortraitCapture && Target && FApp::CanEverRender() && !IsRunningCommandlet())
	{
		PortraitCapture->TextureTarget = Target;
		PortraitCapture->CaptureScene();
	}

	Cache.Jersey = Jersey;
	Cache.Trim = Trim;
	Cache.Helmet = Helmet;
	Cache.Skin = Skin;
	Cache.Hair = Hair;
	Cache.ShirtNumber = ShirtNumber;
	Cache.Mesh = DesiredMesh;
	Cache.bValid = true;
}

UTextureRenderTarget2D* AHurlingPortraitRig::GetPortraitTexture(bool bHomeSlot) const
{
	return bHomeSlot ? HomePortraitTarget.Get() : AwayPortraitTarget.Get();
}
