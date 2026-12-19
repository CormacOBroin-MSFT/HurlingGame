#include "HurlingSidelineCast.h"

#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "HurlerAnim.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.h"
#include "HurlingVenue.h"
#include "HurlingVisuals.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr double RestFlagPitchDeg = -152.0;
	constexpr double RestFlagRollDeg = 12.0;
	constexpr double RestFlagYawDeg = 14.0;
	constexpr float RestClothWave = 0.35f;
	constexpr float PointClothWave = 1.45f;
	constexpr float GoalClothWave = 1.70f;

	const FName RefereeChestBone(TEXT("spine_03"));
	// Below this speed the referee turns to face the ball; above the upper one it runs facing its travel (cm/s).
	constexpr double RefereeFaceBallSpeed = 80.0;
	constexpr double RefereeFaceTravelSpeed = 220.0;
	constexpr float RefereeLookWeightTarget = .85f;
	// fix-visual-qa-1 V4: the referee's cloth sheen (the hurlers' jerseys use 0.14).
	constexpr float RefereeClothFuzz = .06f;
	// Hurling gear on the Ashfield hurler mesh that a referee does not carry.
	const TCHAR* const RefereeHiddenSlots[] = {
		TEXT("Hurley"), TEXT("HurleyGrip"), TEXT("HurleyBand"), TEXT("Helmet"), TEXT("HelmetTrim"), TEXT("Cage"), TEXT("Numbers")};

	double SmoothStep01(double Alpha)
	{
		const double Clamped = FMath::Clamp(Alpha, 0.0, 1.0);
		return Clamped * Clamped * (3.0 - 2.0 * Clamped);
	}

	bool ReadVector2(const FJsonObject& JsonObj, const TCHAR* FieldName, FVector2D& OutVec)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!JsonObj.TryGetArrayField(FieldName, Values) || Values->Num() != 2)
		{
			return false;
		}
		OutVec = FVector2D((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber());
		return true;
	}
}

AHurlingSidelineCast::AHurlingSidelineCast()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	USceneComponent* Origin = CreateDefaultSubobject<USceneComponent>(TEXT("SidelineCastRoot"));
	Origin->SetMobility(EComponentMobility::Movable);
	SetRootComponent(Origin);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeShape(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylShape(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	FallbackCube = CubeShape.Object;
	FallbackCylinder = CylShape.Object;
	FallbackTintMaterial = HurlingVisuals::FindTintMaterial();
}

void AHurlingSidelineCast::BeginPlay()
{
	Super::BeginPlay();
	BuildCastFromData();
}

void AHurlingSidelineCast::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	const AHurlingSliotar* Ball = ResolveTrackedBall();
	FVector BallLocation = FVector::ZeroVector;
	const FVector* BallPtr = nullptr;
	if (Ball)
	{
		BallLocation = Ball->GetActorLocation();
		BallPtr = &BallLocation;
	}

	UpdateUmpireFlags(DeltaSeconds);
	UpdateReferee(DeltaSeconds, BallPtr);
	UpdateBroadcastCameras(DeltaSeconds, BallPtr);
}

void AHurlingSidelineCast::SignalScore(bool bGoal, double ScoringEnd)
{
	ActiveSignalEnd = ScoringEnd >= 0.0 ? 1.0 : -1.0;
	bActiveSignalGoal = bGoal;
	ActiveSignalRemaining = FlagSignalDuration;
	ActiveSignalElapsed = 0.f;
}

void AHurlingSidelineCast::ResetSignals()
{
	ActiveSignalRemaining = 0.f;
	ActiveSignalElapsed = 0.f;
	ActiveSignalEnd = 0.0;
	bActiveSignalGoal = false;
	UpdateUmpireFlags(0.f);
}

void AHurlingSidelineCast::SetTrackedBall(AHurlingSliotar* InBall)
{
	TrackedBall = InBall;
}

void AHurlingSidelineCast::SetClubColors(const FColor& InHomePrimary, const FColor& InHomeAccent,
	const FColor& InAwayPrimary, const FColor& InAwayAccent)
{
	const FLinearColor HomeTop = FLinearColor::FromSRGBColor(InHomePrimary);
	const FLinearColor HomeTrim = FLinearColor::FromSRGBColor(InHomeAccent);
	for (UMaterialInstanceDynamic* Mat : HomeManagerMaterials)
	{
		if (Mat)
		{
			Mat->SetVectorParameterValue(TEXT("TopColor"), HomeTop);
			Mat->SetVectorParameterValue(TEXT("AccentColor"), HomeTrim);
		}
	}

	const FLinearColor AwayTop = FLinearColor::FromSRGBColor(InAwayPrimary);
	const FLinearColor AwayTrim = FLinearColor::FromSRGBColor(InAwayAccent);
	for (UMaterialInstanceDynamic* Mat : AwayManagerMaterials)
	{
		if (Mat)
		{
			Mat->SetVectorParameterValue(TEXT("TopColor"), AwayTop);
			Mat->SetVectorParameterValue(TEXT("AccentColor"), AwayTrim);
		}
	}
}

FVector AHurlingSidelineCast::GetRefereeLocation() const
{
	return RefereePivot ? RefereePivot->GetComponentLocation() : RefereePosition;
}

USceneComponent* AHurlingSidelineCast::GetRefereeBody() const
{
	return RefereeBodyMesh ? static_cast<USceneComponent*>(RefereeBodyMesh) : RefereeFallbackMesh;
}

bool AHurlingSidelineCast::GetRefereeAnimInput(FHurlerPoseInput& OutInput) const
{
	const auto* Anim = RefereeBodyMesh ? Cast<UHurlerAnimInstance>(RefereeBodyMesh->GetAnimInstance()) : nullptr;
	if (!Anim)
	{
		return false;
	}
	OutInput = Anim->GetInput();
	return true;
}

void AHurlingSidelineCast::BuildRefereeBody(const FString& MeshFolder, const FString& FallbackMeshFolder,
	const FString& MaterialFolder, const FString& MeshName, const FString& FallbackName, const FString& MaterialName)
{
	if (USkeletalMesh* Hurler = HurlingVenue::TryLoad<USkeletalMesh>(TEXT("Hurler"), TEXT("SK_AshfieldHurler")))
	{
		// The hurler skeleton faces +Y in mesh space, so the body turns -90 degrees to face the pivot's +X.
		RefereeBodyMesh = NewObject<USkeletalMeshComponent>(this, TEXT("MatchReferee_Body"));
		AddInstanceComponent(RefereeBodyMesh);
		RefereeBodyMesh->SetupAttachment(RefereePivot);
		RefereeBodyMesh->SetMobility(EComponentMobility::Movable);
		RefereeBodyMesh->SetRelativeRotation(FRotator(0.0, -90.0, 0.0));
		RefereeBodyMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		RefereeBodyMesh->SetCollisionProfileName(TEXT("NoCollision"));
		RefereeBodyMesh->SetGenerateOverlapEvents(false);
		RefereeBodyMesh->SetCanEverAffectNavigation(false);
		RefereeBodyMesh->SetCastShadow(true);
		RefereeBodyMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		RefereeBodyMesh->SetSkeletalMesh(Hurler);
		RefereeBodyMesh->SetAnimationMode(EAnimationMode::AnimationBlueprint);
		RefereeBodyMesh->SetAnimInstanceClass(UHurlerAnimInstance::StaticClass());
		RefereeBodyMesh->RegisterComponent();
		DressReferee(*RefereeBodyMesh);
		PushRefereeAnimation();
		return;
	}

	UE_LOG(LogHurlingGame, Warning, TEXT("Living sideline cast: SK_AshfieldHurler is missing, so the referee is a static figure."));
	UStaticMesh* RefMesh = LoadCastMesh(MeshFolder, FallbackMeshFolder, MeshName, FallbackName);
	UMaterialInstanceDynamic* RefMat = CreateRoleMaterial(MaterialFolder, MaterialName, FColor(22, 24, 28), 0.3f, this);
	RefereeFallbackMesh = AddZeroCollisionMesh(RefereePivot, TEXT("MatchReferee_Body"),
		RefMesh, RefMat, FTransform(FRotator(0.0, -90.0, 0.0), FVector::ZeroVector));
}

void AHurlingSidelineCast::DressReferee(USkeletalMeshComponent& Body)
{
	// Black kit with white trim, tinted slot by slot as AHurlingPlayer::TintPlayer does for the hurlers.
	const FColor Kit(22, 24, 28);
	const FColor Trim(232, 234, 230);
	const FColor Skin(202, 144, 116);
	const FColor Hair(52, 36, 26);
	UMaterialInterface* Tint = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler"), TEXT("M_HurlerTint"));
	const TArray<FName> Slots = Body.GetMaterialSlotNames();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FString Slot = Slots[Index].ToString();
		const FColor Colour = Slot.StartsWith(TEXT("Skin")) ? Skin
			: (Slot.StartsWith(TEXT("Hair")) || Slot.StartsWith(TEXT("Brow")) || Slot.StartsWith(TEXT("Lash"))) ? Hair
			: Slot.StartsWith(TEXT("JerseyTrim")) ? Trim
			: (Slot.StartsWith(TEXT("Eye")) || Slot.StartsWith(TEXT("Teeth"))) ? FColor(227, 233, 223)
			: Kit;
		UMaterialInterface* Current = Body.GetMaterial(Index);
		if (!Current || !Current->GetPathName().StartsWith(TEXT("/Game/Ashfield/Hurler/")))
		{
			Current = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_") + Slot);
		}
		UMaterialInstanceDynamic* Dynamic = Current ? Body.CreateDynamicMaterialInstance(Index, Current)
			: Tint ? HurlingVisuals::Tint(Tint, this, Colour) : nullptr;
		if (!Dynamic)
		{
			continue;
		}
		if (!Current)
		{
			Body.SetMaterial(Index, Dynamic);
		}
		const FLinearColor KitLinear = FLinearColor::FromSRGBColor(Kit);
		Dynamic->SetVectorParameterValue(TEXT("Color"), FLinearColor::FromSRGBColor(Colour));
		Dynamic->SetVectorParameterValue(TEXT("PrimaryColor"), KitLinear);
		Dynamic->SetVectorParameterValue(TEXT("SecondaryColor"), FLinearColor::FromSRGBColor(Trim));
		Dynamic->SetVectorParameterValue(TEXT("TrimColor"), FLinearColor::FromSRGBColor(Trim));
		Dynamic->SetVectorParameterValue(TEXT("ShortsColor"), KitLinear);
		Dynamic->SetVectorParameterValue(TEXT("SocksColor"), KitLinear);
		if (Slot == TEXT("Jersey") || Slot == TEXT("Shorts") || Slot == TEXT("Socks") || Slot.StartsWith(TEXT("JerseyTrim")))
		{
			// The cloth masters' sheen colour is a light grey whatever the base colour, and their default ClothFuzz (~0.75) turns
			// a black kit grey: keep it lower than the hurlers' (0.14) so the referee reads black.
			Dynamic->SetScalarParameterValue(TEXT("ClothFuzz"), RefereeClothFuzz);
		}
		DynamicMaterials.Add(Dynamic);
	}
	for (const TCHAR* Slot : RefereeHiddenSlots)
	{
		const int32 Material = Body.GetMaterialIndex(Slot);
		if (Material == INDEX_NONE)
		{
			continue;
		}
		for (int32 LOD = 0; LOD < Body.GetNumLODs(); ++LOD)
		{
			Body.ShowMaterialSection(Material, INDEX_NONE, false, LOD);
		}
	}
}

void AHurlingSidelineCast::PushRefereeAnimation()
{
	auto* Anim = RefereeBodyMesh ? Cast<UHurlerAnimInstance>(RefereeBodyMesh->GetAnimInstance()) : nullptr;
	if (!Anim)
	{
		return;
	}
	FHurlerPoseInput Input;
	Input.Speed = RefereeSpeed;
	Input.MoveLocal = RefereeMoveLocal;
	Input.GaitPhase = RefereeGaitPhase;
	Input.IdlePhase = RefereeIdlePhase;
	Input.LookLocal = RefereeLookLocal;
	Input.LookWeight = RefereeLookWeight;
	Input.bDisableOffBallCarry = true;
	Anim->SetInput(Input);
}

FReplayOfficialsSnapshot FReplayOfficialsSnapshot::Blend(const FReplayOfficialsSnapshot& A, const FReplayOfficialsSnapshot& B, float Alpha)
{
	const auto BlendXform = [Alpha](const FTransform& X0, const FTransform& X1)
	{
		FTransform Out;
		Out.SetLocation(FMath::Lerp(X0.GetLocation(), X1.GetLocation(), static_cast<double>(Alpha)));
		Out.SetRotation(FQuat::Slerp(X0.GetRotation(), X1.GetRotation(), static_cast<double>(Alpha)).GetNormalized());
		Out.SetScale3D(FMath::Lerp(X0.GetScale3D(), X1.GetScale3D(), static_cast<double>(Alpha)));
		return Out;
	};
	const auto BlendPhase = [Alpha](float P0, float P1)
	{
		const float Delta = FMath::Fmod(P1 - P0 + 1.5f, 1.f) - .5f;
		return FMath::Fmod(P0 + Delta * Alpha + 1.f, 1.f);
	};

	FReplayOfficialsSnapshot Out;
	Out.bHasReferee = A.bHasReferee || B.bHasReferee;
	if (A.bHasReferee && B.bHasReferee)
	{
		Out.RefereeTransform = BlendXform(A.RefereeTransform, B.RefereeTransform);
		Out.RefereeSpeed = FMath::Lerp(A.RefereeSpeed, B.RefereeSpeed, Alpha);
		Out.RefereeMoveLocal = FMath::Lerp(A.RefereeMoveLocal, B.RefereeMoveLocal, Alpha);
		Out.RefereeGaitPhase = BlendPhase(A.RefereeGaitPhase, B.RefereeGaitPhase);
		Out.RefereeIdlePhase = BlendPhase(A.RefereeIdlePhase, B.RefereeIdlePhase);
		Out.RefereeLookLocal = FMath::Lerp(A.RefereeLookLocal, B.RefereeLookLocal, Alpha);
		Out.RefereeLookWeight = FMath::Lerp(A.RefereeLookWeight, B.RefereeLookWeight, Alpha);
	}
	else
	{
		const FReplayOfficialsSnapshot& Only = A.bHasReferee ? A : B;
		Out.RefereeTransform = Only.RefereeTransform;
		Out.RefereeSpeed = Only.RefereeSpeed;
		Out.RefereeMoveLocal = Only.RefereeMoveLocal;
		Out.RefereeGaitPhase = Only.RefereeGaitPhase;
		Out.RefereeIdlePhase = Only.RefereeIdlePhase;
		Out.RefereeLookLocal = Only.RefereeLookLocal;
		Out.RefereeLookWeight = Only.RefereeLookWeight;
	}

	const int32 Count = FMath::Max(A.Umpires.Num(), B.Umpires.Num());
	Out.Umpires.Reserve(Count);
	for (int32 I = 0; I < Count; ++I)
	{
		if (A.Umpires.IsValidIndex(I) && B.Umpires.IsValidIndex(I))
		{
			FReplayOfficialUmpirePose& Pose = Out.Umpires.AddDefaulted_GetRef();
			Pose.Root = BlendXform(A.Umpires[I].Root, B.Umpires[I].Root);
			Pose.WhiteFlag = BlendXform(A.Umpires[I].WhiteFlag, B.Umpires[I].WhiteFlag);
			Pose.GreenFlag = BlendXform(A.Umpires[I].GreenFlag, B.Umpires[I].GreenFlag);
		}
		else
		{
			Out.Umpires.Add(A.Umpires.IsValidIndex(I) ? A.Umpires[I] : B.Umpires[I]);
		}
	}
	return Out;
}

void AHurlingSidelineCast::GetCharacterLocations(TArray<FVector>& OutLocations) const
{
	OutLocations.Reset();
	OutLocations.Reserve(Umpires.Num() + BroadcastCameras.Num() + 1);
	const FVector ChestHeadOffset(0.0, 0.0, 145.0);

	for (const FUmpireRig& Ump : Umpires)
	{
		if (Ump.Root)
		{
			OutLocations.Add(Ump.Root->GetComponentLocation() + ChestHeadOffset);
		}
	}
	if (RefereePivot)
	{
		OutLocations.Add(RefereePivot->GetComponentLocation() + ChestHeadOffset);
	}
	for (const FCameraRig& Cam : BroadcastCameras)
	{
		if (Cam.OperatorComponent)
		{
			OutLocations.Add(Cam.OperatorComponent->GetComponentLocation() + ChestHeadOffset);
		}
		else if (Cam.HeadPivot)
		{
			OutLocations.Add(Cam.HeadPivot->GetComponentLocation());
		}
	}
}

void AHurlingSidelineCast::CaptureOfficialsSnapshot(FReplayOfficialsSnapshot& OutSnapshot) const
{
	OutSnapshot.bHasReferee = (RefereePivot != nullptr);
	OutSnapshot.RefereeTransform = RefereePivot ? RefereePivot->GetRelativeTransform() : FTransform::Identity;
	OutSnapshot.RefereeSpeed = RefereeSpeed;
	OutSnapshot.RefereeMoveLocal = RefereeMoveLocal;
	OutSnapshot.RefereeGaitPhase = RefereeGaitPhase;
	OutSnapshot.RefereeIdlePhase = RefereeIdlePhase;
	OutSnapshot.RefereeLookLocal = RefereeLookLocal;
	OutSnapshot.RefereeLookWeight = RefereeLookWeight;
	OutSnapshot.Umpires.Reset(Umpires.Num());
	for (const FUmpireRig& Ump : Umpires)
	{
		FReplayOfficialUmpirePose& Pose = OutSnapshot.Umpires.AddDefaulted_GetRef();
		Pose.Root = Ump.Root ? Ump.Root->GetRelativeTransform() : FTransform::Identity;
		Pose.WhiteFlag = Ump.WhiteFlagPivot ? Ump.WhiteFlagPivot->GetRelativeTransform() : FTransform::Identity;
		Pose.GreenFlag = Ump.GreenFlagPivot ? Ump.GreenFlagPivot->GetRelativeTransform() : FTransform::Identity;
	}
}

void AHurlingSidelineCast::ApplyInterpolatedOfficialsSnapshot(
	const FReplayOfficialsSnapshot& A,
	const FReplayOfficialsSnapshot& B,
	float Alpha)
{
	auto BlendXform = [Alpha](const FTransform& X0, const FTransform& X1) -> FTransform
	{
		FTransform Out;
		Out.SetLocation(FMath::Lerp(X0.GetLocation(), X1.GetLocation(), static_cast<double>(Alpha)));
		Out.SetRotation(FQuat::Slerp(X0.GetRotation(), X1.GetRotation(), static_cast<double>(Alpha)).GetNormalized());
		Out.SetScale3D(FMath::Lerp(X0.GetScale3D(), X1.GetScale3D(), static_cast<double>(Alpha)));
		return Out;
	};

	if (RefereePivot && A.bHasReferee)
	{
		const FReplayOfficialsSnapshot Referee = B.bHasReferee ? FReplayOfficialsSnapshot::Blend(A, B, Alpha) : A;
		RefereePivot->SetRelativeTransform(Referee.RefereeTransform, false, nullptr, ETeleportType::TeleportPhysics);
		RefereeSpeed = Referee.RefereeSpeed;
		RefereeMoveLocal = Referee.RefereeMoveLocal;
		RefereeGaitPhase = Referee.RefereeGaitPhase;
		RefereeIdlePhase = Referee.RefereeIdlePhase;
		RefereeLookLocal = Referee.RefereeLookLocal;
		RefereeLookWeight = Referee.RefereeLookWeight;
		PushRefereeAnimation();
	}
	const int32 Count = FMath::Min(Umpires.Num(), A.Umpires.Num());
	for (int32 I = 0; I < Count; ++I)
	{
		const FReplayOfficialUmpirePose& UA = A.Umpires[I];
		const FReplayOfficialUmpirePose& UB = B.Umpires.IsValidIndex(I) ? B.Umpires[I] : UA;
		if (Umpires[I].Root)
		{
			Umpires[I].Root->SetRelativeTransform(BlendXform(UA.Root, UB.Root), false, nullptr, ETeleportType::TeleportPhysics);
		}
		if (Umpires[I].WhiteFlagPivot)
		{
			Umpires[I].WhiteFlagPivot->SetRelativeTransform(BlendXform(UA.WhiteFlag, UB.WhiteFlag), false, nullptr, ETeleportType::TeleportPhysics);
		}
		if (Umpires[I].GreenFlagPivot)
		{
			Umpires[I].GreenFlagPivot->SetRelativeTransform(BlendXform(UA.GreenFlag, UB.GreenFlag), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}
}

void AHurlingSidelineCast::SetReplayControlEnabled(bool bReplayActive)
{
	if (bReplayActive == bReplayControlActive)
	{
		return;
	}
	if (bReplayActive)
	{
		bReplayControlActive = true;
		bSavedActorTickBeforeReplay = IsActorTickEnabled();
		CaptureOfficialsSnapshot(SavedLiveOfficials);
		SetActorTickEnabled(false);
	}
	else
	{
		bReplayControlActive = false;
		ApplyInterpolatedOfficialsSnapshot(SavedLiveOfficials, SavedLiveOfficials, 0.f);
		SetActorTickEnabled(bSavedActorTickBeforeReplay);
	}
}

UStaticMesh* AHurlingSidelineCast::LoadCastMesh(const FString& PrimaryFolder, const FString& FallbackFolder,
	const FString& MeshName, const FString& FallbackName) const
{
	if (!MeshName.IsEmpty())
	{
		if (UStaticMesh* Primary = HurlingVenue::TryLoad<UStaticMesh>(PrimaryFolder, MeshName))
		{
			return Primary;
		}
	}
	if (!FallbackName.IsEmpty())
	{
		if (UStaticMesh* Fallback = HurlingVenue::TryLoad<UStaticMesh>(FallbackFolder, FallbackName))
		{
			return Fallback;
		}
	}
	return FallbackCylinder.Get();
}

UMaterialInstanceDynamic* AHurlingSidelineCast::CreateRoleMaterial(const FString& MaterialFolder,
	const FString& MaterialName, const FColor& FallbackColor, float PhaseOffset, UObject* OuterOwner)
{
	UMaterialInterface* BaseMat = !MaterialName.IsEmpty()
		? HurlingVenue::TryLoad<UMaterialInterface>(MaterialFolder, MaterialName)
		: nullptr;
	if (BaseMat)
	{
		UMaterialInstanceDynamic* Dyn = UMaterialInstanceDynamic::Create(BaseMat, OuterOwner);
		Dyn->SetScalarParameterValue(TEXT("PhaseOffset"), PhaseOffset);
		DynamicMaterials.Add(Dyn);
		return Dyn;
	}
	if (FallbackTintMaterial)
	{
		UMaterialInstanceDynamic* Dyn = HurlingVisuals::Tint(FallbackTintMaterial, OuterOwner, FallbackColor);
		DynamicMaterials.Add(Dyn);
		return Dyn;
	}
	return nullptr;
}

UStaticMeshComponent* AHurlingSidelineCast::AddZeroCollisionMesh(USceneComponent* Parent, const FName& ComponentName,
	UStaticMesh* MeshAsset, UMaterialInterface* MaterialAsset, const FTransform& RelativeTransform)
{
	if (!Parent || !MeshAsset)
	{
		return nullptr;
	}
	UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this, ComponentName);
	AddInstanceComponent(Comp);
	Comp->SetupAttachment(Parent);
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(MeshAsset);
	if (MaterialAsset)
	{
		Comp->SetMaterial(0, MaterialAsset);
	}
	Comp->SetRelativeTransform(RelativeTransform);
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCollisionProfileName(TEXT("NoCollision"));
	Comp->SetGenerateOverlapEvents(false);
	Comp->SetCanEverAffectNavigation(false);
	Comp->bAffectDistanceFieldLighting = false;
	Comp->bAffectDynamicIndirectLighting = false;
	Comp->SetCastShadow(true);
	Comp->RegisterComponent();
	return Comp;
}

UMaterialInstanceDynamic* AHurlingSidelineCast::BuildFlagAssembly(USceneComponent* FlagPivot, const FString& Prefix,
	bool bGreenFlag, float PhaseOffset)
{
	if (!FlagPivot)
	{
		return nullptr;
	}

	const FColor FlagFallbackColor = bGreenFlag ? FColor(18, 128, 42) : FColor(242, 244, 239);
	UMaterialInterface* PoleMat = PropBaseMaterial
		? PropBaseMaterial.Get()
		: (FallbackTintMaterial ? HurlingVisuals::Tint(FallbackTintMaterial, this, FColor(218, 212, 198)) : nullptr);

	if (FlagPoleMesh)
	{
		AddZeroCollisionMesh(FlagPivot, *FString::Printf(TEXT("%s_Pole_%d"), *Prefix, ++SpawnedPartCounter),
			FlagPoleMesh.Get(), PoleMat, FTransform::Identity);
	}
	else if (FallbackCylinder)
	{
		AddZeroCollisionMesh(FlagPivot, *FString::Printf(TEXT("%s_Pole_%d"), *Prefix, ++SpawnedPartCounter),
			FallbackCylinder.Get(), PoleMat,
			FTransform(FQuat::Identity, FVector(0.0, 0.0, 44.0), FVector(0.025, 0.025, 1.05)));
	}

	UMaterialInstanceDynamic* ClothMat = nullptr;
	UMaterialInterface* FlagBase = bGreenFlag ? GreenFlagBaseMaterial.Get() : WhiteFlagBaseMaterial.Get();
	if (FlagBase)
	{
		ClothMat = UMaterialInstanceDynamic::Create(FlagBase, this);
		ClothMat->SetScalarParameterValue(TEXT("WaveIntensity"), RestClothWave);
		ClothMat->SetScalarParameterValue(TEXT("PhaseOffset"), PhaseOffset);
		DynamicMaterials.Add(ClothMat);
	}
	else if (FallbackTintMaterial)
	{
		ClothMat = HurlingVisuals::Tint(FallbackTintMaterial, this, FlagFallbackColor);
		DynamicMaterials.Add(ClothMat);
	}

	if (FlagClothMesh)
	{
		AddZeroCollisionMesh(FlagPivot, *FString::Printf(TEXT("%s_Cloth_%d"), *Prefix, ++SpawnedPartCounter),
			FlagClothMesh.Get(), ClothMat, FTransform::Identity);
	}
	else if (FallbackCube)
	{
		AddZeroCollisionMesh(FlagPivot, *FString::Printf(TEXT("%s_Cloth_%d"), *Prefix, ++SpawnedPartCounter),
			FallbackCube.Get(), ClothMat,
			FTransform(FQuat::Identity, FVector(25.0, 0.0, 76.0), FVector(0.48, 0.015, 0.36)));
	}
	return ClothMat;
}

void AHurlingSidelineCast::BuildCastFromData()
{
	const TSharedPtr<FJsonObject> Root = HurlingVenue::ReadData(TEXT("sideline_cast.json"));
	if (!Root)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("Living sideline cast: Content/Ashfield/Data/sideline_cast.json missing."));
		return;
	}

	FString MeshFolder = TEXT("Crowd/VAT/Meshes");
	FString FallbackMeshFolder = TEXT("Crowd/Meshes");
	FString MaterialFolder = TEXT("Crowd/VAT/Materials");
	Root->TryGetStringField(TEXT("mesh_folder"), MeshFolder);
	Root->TryGetStringField(TEXT("fallback_mesh_folder"), FallbackMeshFolder);
	Root->TryGetStringField(TEXT("material_folder"), MaterialFolder);

	const TSharedPtr<FJsonObject>* PropsObj = nullptr;
	if (Root->TryGetObjectField(TEXT("props"), PropsObj) && PropsObj && (*PropsObj).IsValid())
	{
		FString Name;
		if ((*PropsObj)->TryGetStringField(TEXT("flag_pole"), Name))
		{
			FlagPoleMesh = HurlingVenue::TryLoad<UStaticMesh>(MeshFolder, Name);
		}
		if ((*PropsObj)->TryGetStringField(TEXT("flag_cloth"), Name))
		{
			FlagClothMesh = HurlingVenue::TryLoad<UStaticMesh>(MeshFolder, Name);
		}
		if ((*PropsObj)->TryGetStringField(TEXT("tripod"), Name))
		{
			TripodMesh = HurlingVenue::TryLoad<UStaticMesh>(MeshFolder, Name);
		}
		if ((*PropsObj)->TryGetStringField(TEXT("broadcast_camera"), Name))
		{
			BroadcastCameraMesh = HurlingVenue::TryLoad<UStaticMesh>(MeshFolder, Name);
		}
		if ((*PropsObj)->TryGetStringField(TEXT("white_flag_material"), Name))
		{
			WhiteFlagBaseMaterial = HurlingVenue::TryLoad<UMaterialInterface>(MaterialFolder, Name);
		}
		if ((*PropsObj)->TryGetStringField(TEXT("green_flag_material"), Name))
		{
			GreenFlagBaseMaterial = HurlingVenue::TryLoad<UMaterialInterface>(MaterialFolder, Name);
		}
		if ((*PropsObj)->TryGetStringField(TEXT("prop_material"), Name))
		{
			PropBaseMaterial = HurlingVenue::TryLoad<UMaterialInterface>(MaterialFolder, Name);
		}
	}

	// 1. Four white-coat umpires with articulated white (point) & green (goal) flags beside both sets of goalposts.
	const TArray<TSharedPtr<FJsonValue>>* UmpireList = nullptr;
	if (Root->TryGetArrayField(TEXT("umpires"), UmpireList))
	{
		for (int32 Index = 0; Index < UmpireList->Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			FVector Location = FVector::ZeroVector;
			if (!(*UmpireList)[Index]->TryGetObject(Entry)
				|| !HurlingVenue::ReadVector(**Entry, TEXT("location"), Location))
			{
				continue;
			}
			const FString Id = (*Entry)->GetStringField(TEXT("id"));
			const double FacingYaw = (*Entry)->GetNumberField(TEXT("facing_yaw_degrees"));
			const double ScoringEnd = (*Entry)->GetNumberField(TEXT("scoring_end"));
			const double PostSide = (*Entry)->GetNumberField(TEXT("post_side"));
			const FString MeshName = (*Entry)->GetStringField(TEXT("mesh"));
			const FString FallbackName = (*Entry)->GetStringField(TEXT("fallback_mesh"));
			const FString MatName = (*Entry)->GetStringField(TEXT("material"));
			const float Phase = 0.7f * static_cast<float>(Index + 1);

			USceneComponent* UmpRoot = NewObject<USceneComponent>(this,
				*FString::Printf(TEXT("%s_Root_%d"), *Id, ++SpawnedPartCounter));
			AddInstanceComponent(UmpRoot);
			UmpRoot->SetupAttachment(RootComponent);
			UmpRoot->SetMobility(EComponentMobility::Movable);
			UmpRoot->SetRelativeLocationAndRotation(Location, FRotator(0.0, FacingYaw, 0.0));
			UmpRoot->RegisterComponent();

			UStaticMesh* BodyMesh = LoadCastMesh(MeshFolder, FallbackMeshFolder, MeshName, FallbackName);
			UMaterialInstanceDynamic* CoatMat = CreateRoleMaterial(MaterialFolder, MatName,
				FColor(242, 244, 240), Phase, this);
			// Crowd meshes face +Y locally; rotate -90 deg so the umpire faces UmpRoot's +X forward axis.
			AddZeroCollisionMesh(UmpRoot, *FString::Printf(TEXT("%s_Body_%d"), *Id, ++SpawnedPartCounter),
				BodyMesh, CoatMat, FTransform(FRotator(0.0, -90.0, 0.0), FVector::ZeroVector));

			USceneComponent* WhitePivot = NewObject<USceneComponent>(this,
				*FString::Printf(TEXT("%s_WhiteFlag_%d"), *Id, ++SpawnedPartCounter));
			AddInstanceComponent(WhitePivot);
			WhitePivot->SetupAttachment(UmpRoot);
			WhitePivot->SetMobility(EComponentMobility::Movable);
			WhitePivot->SetRelativeLocationAndRotation(FVector(18.0, 27.0, 108.0),
				FRotator(RestFlagPitchDeg, RestFlagYawDeg, RestFlagRollDeg));
			WhitePivot->RegisterComponent();

			USceneComponent* GreenPivot = NewObject<USceneComponent>(this,
				*FString::Printf(TEXT("%s_GreenFlag_%d"), *Id, ++SpawnedPartCounter));
			AddInstanceComponent(GreenPivot);
			GreenPivot->SetupAttachment(UmpRoot);
			GreenPivot->SetMobility(EComponentMobility::Movable);
			GreenPivot->SetRelativeLocationAndRotation(FVector(18.0, -27.0, 108.0),
				FRotator(RestFlagPitchDeg, -RestFlagYawDeg, -RestFlagRollDeg));
			GreenPivot->RegisterComponent();

			FUmpireRig Rig;
			Rig.Root = UmpRoot;
			Rig.WhiteFlagPivot = WhitePivot;
			Rig.GreenFlagPivot = GreenPivot;
			Rig.ScoringEnd = ScoringEnd >= 0.0 ? 1.0 : -1.0;
			Rig.PostSide = PostSide >= 0.0 ? 1.0 : -1.0;
			Rig.BaseYaw = FacingYaw;
			Rig.PhaseOffset = Phase;
			Rig.WhiteClothMat = BuildFlagAssembly(WhitePivot, Id + TEXT("_White"), false, Phase);
			Rig.GreenClothMat = BuildFlagAssembly(GreenPivot, Id + TEXT("_Green"), true, Phase + 1.3f);
			Umpires.Add(Rig);
		}
	}

	// 2. Dynamic match referee in black kit + whistle tracking midfield play.
	const TSharedPtr<FJsonObject>* RefObj = nullptr;
	if (Root->TryGetObjectField(TEXT("referee"), RefObj) && RefObj && (*RefObj).IsValid())
	{
		HurlingVenue::ReadVector(**RefObj, TEXT("location"), RefereePosition);
		RefereeYaw = (*RefObj)->GetNumberField(TEXT("facing_yaw_degrees"));
		double NumberValue = 0.0;
		if ((*RefObj)->TryGetNumberField(TEXT("max_speed_cm_s"), NumberValue)) { RefereeMaxSpeed = static_cast<float>(NumberValue); }
		if ((*RefObj)->TryGetNumberField(TEXT("lane_offset_y_cm"), NumberValue)) { RefereeLaneOffsetY = NumberValue; }
		if ((*RefObj)->TryGetNumberField(TEXT("ball_lead_x_scale"), NumberValue)) { RefereeLeadXScale = NumberValue; }
		if ((*RefObj)->TryGetNumberField(TEXT("min_player_clearance_cm"), NumberValue)) { RefereePlayerClearance = NumberValue; }
		ReadVector2(**RefObj, TEXT("bounds_x"), RefereeBoundsX);
		ReadVector2(**RefObj, TEXT("bounds_y"), RefereeBoundsY);

		RefereePivot = NewObject<USceneComponent>(this, TEXT("MatchReferee_Root"));
		AddInstanceComponent(RefereePivot);
		RefereePivot->SetupAttachment(RootComponent);
		RefereePivot->SetMobility(EComponentMobility::Movable);
		RefereePivot->SetRelativeLocationAndRotation(RefereePosition, FRotator(0.0, RefereeYaw, 0.0));
		RefereePivot->RegisterComponent();

		BuildRefereeBody(MeshFolder, FallbackMeshFolder, MaterialFolder, (*RefObj)->GetStringField(TEXT("mesh")),
			(*RefObj)->GetStringField(TEXT("fallback_mesh")), (*RefObj)->GetStringField(TEXT("material")));

		// Compact metallic whistle on lanyard at chest height, carried by the chest when the referee animates.
		if (FallbackCylinder && FallbackTintMaterial)
		{
			UMaterialInstanceDynamic* WhistleMat = HurlingVisuals::Tint(FallbackTintMaterial, this, FColor(215, 220, 224));
			UStaticMeshComponent* Whistle = AddZeroCollisionMesh(RefereePivot, TEXT("MatchReferee_Whistle"), FallbackCylinder.Get(), WhistleMat,
				FTransform(FRotator(90.0, 0.0, 0.0), FVector(15.0, 0.0, 134.0), FVector(0.032, 0.032, 0.065)));
			if (Whistle && RefereeBodyMesh && RefereeBodyMesh->DoesSocketExist(RefereeChestBone))
			{
				Whistle->AttachToComponent(RefereeBodyMesh, FAttachmentTransformRules::KeepWorldTransform, RefereeChestBone);
			}
		}
	}

	// 3. Broadcast camera operators + panning telephoto cameras on stadium platforms.
	const TArray<TSharedPtr<FJsonValue>>* CamList = nullptr;
	if (Root->TryGetArrayField(TEXT("camera_operators"), CamList))
	{
		UMaterialInterface* PropMat = PropBaseMaterial
			? PropBaseMaterial.Get()
			: (FallbackTintMaterial ? HurlingVisuals::Tint(FallbackTintMaterial, this, FColor(44, 48, 54)) : nullptr);

		for (int32 Index = 0; Index < CamList->Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			FVector OpLoc = FVector::ZeroVector;
			FVector TripodLoc = FVector::ZeroVector;
			if (!(*CamList)[Index]->TryGetObject(Entry)
				|| !HurlingVenue::ReadVector(**Entry, TEXT("operator_location"), OpLoc)
				|| !HurlingVenue::ReadVector(**Entry, TEXT("tripod_location"), TripodLoc))
			{
				continue;
			}
			const FString Id = (*Entry)->GetStringField(TEXT("id"));
			const double FacingYaw = (*Entry)->GetNumberField(TEXT("facing_yaw_degrees"));
			const double GimbalZ = (*Entry)->GetNumberField(TEXT("gimbal_height_cm"));
			const float Phase = 1.9f + 0.8f * static_cast<float>(Index);

			UStaticMesh* OpMesh = LoadCastMesh(MeshFolder, FallbackMeshFolder,
				(*Entry)->GetStringField(TEXT("mesh")), (*Entry)->GetStringField(TEXT("fallback_mesh")));
			UMaterialInstanceDynamic* OpMat = CreateRoleMaterial(MaterialFolder,
				(*Entry)->GetStringField(TEXT("material")), FColor(42, 46, 52), Phase, this);
			UStaticMeshComponent* OpComp = AddZeroCollisionMesh(RootComponent, *FString::Printf(TEXT("%s_Op_%d"), *Id, ++SpawnedPartCounter),
				OpMesh, OpMat, FTransform(FRotator(0.0, FacingYaw - 90.0, 0.0), OpLoc));

			if (TripodMesh)
			{
				AddZeroCollisionMesh(RootComponent, *FString::Printf(TEXT("%s_Tripod_%d"), *Id, ++SpawnedPartCounter),
					TripodMesh.Get(), PropMat, FTransform(FRotator(0.0, FacingYaw, 0.0), TripodLoc));
			}
			else if (FallbackCylinder)
			{
				AddZeroCollisionMesh(RootComponent, *FString::Printf(TEXT("%s_Tripod_%d"), *Id, ++SpawnedPartCounter),
					FallbackCylinder.Get(), PropMat,
					FTransform(FQuat::Identity, TripodLoc + FVector(0.0, 0.0, GimbalZ * 0.5), FVector(0.10, 0.10, GimbalZ / 100.0)));
			}

			const FVector GimbalPos = TripodLoc + FVector(0.0, 0.0, GimbalZ);
			USceneComponent* HeadPivot = NewObject<USceneComponent>(this,
				*FString::Printf(TEXT("%s_CamHead_%d"), *Id, ++SpawnedPartCounter));
			AddInstanceComponent(HeadPivot);
			HeadPivot->SetupAttachment(RootComponent);
			HeadPivot->SetMobility(EComponentMobility::Movable);
			HeadPivot->SetRelativeLocationAndRotation(GimbalPos, FRotator(0.0, FacingYaw, 0.0));
			HeadPivot->RegisterComponent();

			if (BroadcastCameraMesh)
			{
				AddZeroCollisionMesh(HeadPivot, *FString::Printf(TEXT("%s_CamMesh_%d"), *Id, ++SpawnedPartCounter),
					BroadcastCameraMesh.Get(), PropMat, FTransform::Identity);
			}
			else if (FallbackCube)
			{
				AddZeroCollisionMesh(HeadPivot, *FString::Printf(TEXT("%s_CamMesh_%d"), *Id, ++SpawnedPartCounter),
					FallbackCube.Get(), PropMat, FTransform(FQuat::Identity, FVector(12.0, 0.0, 14.0), FVector(0.55, 0.24, 0.24)));
			}

			FCameraRig CamRig;
			CamRig.OperatorComponent = OpComp;
			CamRig.HeadPivot = HeadPivot;
			CamRig.GimbalLocation = GimbalPos;
			CamRig.BaseYaw = FacingYaw;
			CamRig.CurrentYaw = FacingYaw;
			BroadcastCameras.Add(CamRig);
		}
	}

	// 4. Dugout managers, high-vis bibbed substitutes, and halfway fourth officials.
	const TArray<TSharedPtr<FJsonValue>>* CharList = nullptr;
	int32 SidelineCount = 0;
	if (Root->TryGetArrayField(TEXT("characters"), CharList))
	{
		for (int32 Index = 0; Index < CharList->Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			FVector Location = FVector::ZeroVector;
			if (!(*CharList)[Index]->TryGetObject(Entry)
				|| !HurlingVenue::ReadVector(**Entry, TEXT("location"), Location))
			{
				continue;
			}
			const FString Id = (*Entry)->GetStringField(TEXT("id"));
			const FString CastRole = (*Entry)->GetStringField(TEXT("role"));
			const FString Team = (*Entry)->GetStringField(TEXT("team"));
			const double FacingYaw = (*Entry)->GetNumberField(TEXT("facing_yaw_degrees"));
			const FString MeshName = (*Entry)->GetStringField(TEXT("mesh"));
			const FString FallbackName = (*Entry)->GetStringField(TEXT("fallback_mesh"));
			const FString MatName = (*Entry)->GetStringField(TEXT("material"));
			const float Phase = 0.65f * static_cast<float>(Index + 3);

			const FColor FallbackColor = CastRole == TEXT("substitute")
				? (Team == TEXT("home") ? FColor(208, 245, 32) : FColor(248, 102, 18))
				: (Team == TEXT("home") ? FColor(33, 99, 123) : Team == TEXT("away") ? FColor(154, 43, 35) : FColor(36, 44, 58));

			UStaticMesh* CharMesh = LoadCastMesh(MeshFolder, FallbackMeshFolder, MeshName, FallbackName);
			UMaterialInstanceDynamic* CharMat = CreateRoleMaterial(MaterialFolder, MatName, FallbackColor, Phase, this);
			AddZeroCollisionMesh(RootComponent, *FString::Printf(TEXT("%s_%d"), *Id, ++SpawnedPartCounter),
				CharMesh, CharMat, FTransform(FRotator(0.0, FacingYaw - 90.0, 0.0), Location));

			if (CastRole == TEXT("manager") && CharMat)
			{
				if (Team == TEXT("home"))
				{
					HomeManagerMaterials.Add(CharMat);
				}
				else if (Team == TEXT("away"))
				{
					AwayManagerMaterials.Add(CharMat);
				}
			}
			++SidelineCount;
		}
	}

	UE_LOG(LogHurlingGame, Display,
		TEXT("Ashfield living sideline cast: %d umpires, %d referee, %d camera ops, %d dugout/official characters."),
		Umpires.Num(), RefereePivot ? 1 : 0, BroadcastCameras.Num(), SidelineCount);
}

void AHurlingSidelineCast::UpdateUmpireFlags(float DeltaSeconds)
{
	if (ActiveSignalRemaining > 0.f)
	{
		ActiveSignalElapsed += DeltaSeconds;
		ActiveSignalRemaining = FMath::Max(0.f, ActiveSignalRemaining - DeltaSeconds);
	}

	const double RaiseAlpha = ActiveSignalRemaining > 0.f
		? FMath::Min(SmoothStep01(ActiveSignalElapsed / 0.36), SmoothStep01(ActiveSignalRemaining / 0.55))
		: 0.0;

	for (FUmpireRig& Ump : Umpires)
	{
		const bool bThisEndSignaling = RaiseAlpha > 0.001 && (Ump.ScoringEnd * ActiveSignalEnd > 0.0);
		const double WhiteLift = (bThisEndSignaling && !bActiveSignalGoal) ? RaiseAlpha : 0.0;
		const double GreenLift = (bThisEndSignaling && bActiveSignalGoal) ? RaiseAlpha : 0.0;

		const double WaveTime = static_cast<double>(ActiveSignalElapsed) + static_cast<double>(Ump.PhaseOffset) * 0.25;
		const double PointWave = FMath::Sin(WaveTime * UE_TWO_PI * 2.35);
		const double GoalWave = FMath::Sin(WaveTime * UE_TWO_PI * 2.75);

		if (Ump.WhiteFlagPivot)
		{
			const double Pitch = FMath::Lerp(RestFlagPitchDeg, -14.0 + 6.0 * PointWave, WhiteLift);
			const double Roll = FMath::Lerp(RestFlagRollDeg, 24.0 * PointWave, WhiteLift);
			const double Yaw = FMath::Lerp(RestFlagYawDeg, 10.0 * FMath::Cos(WaveTime * UE_TWO_PI * 1.18), WhiteLift);
			Ump.WhiteFlagPivot->SetRelativeLocation(FVector(18.0 + 10.0 * WhiteLift, 27.0, 108.0 + 38.0 * WhiteLift));
			Ump.WhiteFlagPivot->SetRelativeRotation(FRotator(Pitch, Yaw, Roll));
		}
		if (Ump.WhiteClothMat)
		{
			Ump.WhiteClothMat->SetScalarParameterValue(TEXT("WaveIntensity"),
				static_cast<float>(FMath::Lerp(static_cast<double>(RestClothWave), static_cast<double>(PointClothWave), WhiteLift)));
		}

		if (Ump.GreenFlagPivot)
		{
			const double Pitch = FMath::Lerp(RestFlagPitchDeg, -10.0 + 8.0 * GoalWave, GreenLift);
			const double Roll = FMath::Lerp(-RestFlagRollDeg, 28.0 * GoalWave, GreenLift);
			const double Yaw = FMath::Lerp(-RestFlagYawDeg, -12.0 * FMath::Cos(WaveTime * UE_TWO_PI * 1.35), GreenLift);
			Ump.GreenFlagPivot->SetRelativeLocation(FVector(18.0 + 12.0 * GreenLift, -27.0, 108.0 + 46.0 * GreenLift));
			Ump.GreenFlagPivot->SetRelativeRotation(FRotator(Pitch, Yaw, Roll));
		}
		if (Ump.GreenClothMat)
		{
			Ump.GreenClothMat->SetScalarParameterValue(TEXT("WaveIntensity"),
				static_cast<float>(FMath::Lerp(static_cast<double>(RestClothWave), static_cast<double>(GoalClothWave), GreenLift)));
		}
	}
}

void AHurlingSidelineCast::UpdateReferee(float DeltaSeconds, const FVector* BallLocation)
{
	if (!RefereePivot || DeltaSeconds <= 0.f)
	{
		return;
	}

	const FVector Focus = BallLocation ? *BallLocation : FVector::ZeroVector;

	// Track midfield play along a safe diagonal lane offset away from the ball & main sightline.
	const double PreferredSide = Focus.Y > 850.0 ? -1.0 : (Focus.Y < -2200.0 ? 1.0 : FMath::Sign(RefereeLaneOffsetY));
	const double OffsetMag = FMath::Abs(RefereeLaneOffsetY);
	FVector Desired(
		FMath::Clamp(Focus.X * RefereeLeadXScale, RefereeBoundsX.X, RefereeBoundsX.Y),
		FMath::Clamp(Focus.Y + PreferredSide * OffsetMag, RefereeBoundsY.X, RefereeBoundsY.Y),
		0.0);

	// Keep outside active player collision capsules with a smooth repulsion force.
	if (UWorld* CurrentWorld = GetWorld())
	{
		const double SafeDistSq = RefereePlayerClearance * RefereePlayerClearance;
		FVector Repulsion = FVector::ZeroVector;
		for (TActorIterator<AHurlingPlayer> It(CurrentWorld); It; ++It)
		{
			const FVector Away = FVector(RefereePosition.X - It->GetActorLocation().X,
				RefereePosition.Y - It->GetActorLocation().Y, 0.0);
			const double DistSq = Away.SizeSquared2D();
			if (DistSq > 1.0 && DistSq < SafeDistSq)
			{
				const double Dist = FMath::Sqrt(DistSq);
				const double Strength = (RefereePlayerClearance - Dist) / RefereePlayerClearance;
				Repulsion += (Away / Dist) * (Strength * RefereePlayerClearance * 1.15);
			}
		}
		Desired.X = FMath::Clamp(Desired.X + Repulsion.X, RefereeBoundsX.X, RefereeBoundsX.Y);
		Desired.Y = FMath::Clamp(Desired.Y + Repulsion.Y, RefereeBoundsY.X, RefereeBoundsY.Y);
	}

	const FVector ToTarget = FVector(Desired.X - RefereePosition.X, Desired.Y - RefereePosition.Y, 0.0);
	const double Distance = ToTarget.Size2D();
	FVector TargetVelocity = FVector::ZeroVector;
	if (Distance > 65.0)
	{
		const double Ramp = FMath::Clamp((Distance - 65.0) / 360.0, 0.0, 1.0);
		TargetVelocity = (ToTarget / Distance) * (static_cast<double>(RefereeMaxSpeed) * Ramp);
	}

	const double AccelAlpha = 1.0 - FMath::Exp(-5.2 * static_cast<double>(DeltaSeconds));
	RefereeVelocity = FMath::Lerp(RefereeVelocity, TargetVelocity, AccelAlpha);
	RefereePosition += RefereeVelocity * static_cast<double>(DeltaSeconds);
	RefereePosition.X = FMath::Clamp(RefereePosition.X, RefereeBoundsX.X, RefereeBoundsX.Y);
	RefereePosition.Y = FMath::Clamp(RefereePosition.Y, RefereeBoundsY.X, RefereeBoundsY.Y);
	RefereePosition.Z = 0.0;

	const double Speed = RefereeVelocity.Size2D();

	// Run facing the travel so the run loops never slide sideways or backwards; face the ball when standing or walking.
	const FVector ToBall = FVector(Focus.X - RefereePosition.X, Focus.Y - RefereePosition.Y, 0.0);
	const double BallYaw = ToBall.SizeSquared2D() > 100.0 ? FMath::RadiansToDegrees(FMath::Atan2(ToBall.Y, ToBall.X)) : RefereeYaw;
	const double TravelAlpha = FMath::Clamp((Speed - RefereeFaceBallSpeed) / (RefereeFaceTravelSpeed - RefereeFaceBallSpeed), 0.0, 1.0);
	double DesiredYaw = BallYaw;
	if (TravelAlpha > 0.0)
	{
		const double TravelYaw = FMath::RadiansToDegrees(FMath::Atan2(RefereeVelocity.Y, RefereeVelocity.X));
		DesiredYaw = BallYaw + FMath::FindDeltaAngleDegrees(BallYaw, TravelYaw) * TravelAlpha;
	}
	RefereeYaw += FMath::FindDeltaAngleDegrees(RefereeYaw, DesiredYaw) * (1.0 - FMath::Exp(-8.0 * static_cast<double>(DeltaSeconds)));

	RefereePivot->SetRelativeLocationAndRotation(RefereePosition, FRotator(0.0, RefereeYaw, 0.0));
	if (!RefereeBodyMesh)
	{
		return;
	}

	// Full-rate animation under automation so tests sample exact poses; budgeted by distance in play.
	RefereeBodyMesh->bEnableUpdateRateOptimizations = !GIsAutomationTesting;
	RefereeSpeed = static_cast<float>(Speed);
	const FVector LocalVelocity = RefereePivot->GetComponentQuat().UnrotateVector(RefereeVelocity);
	RefereeMoveLocal = Speed > 1.0 ? FVector2D(LocalVelocity.Y, LocalVelocity.X) / Speed : FVector2D::ZeroVector;
	if (const auto* Anim = Cast<UHurlerAnimInstance>(RefereeBodyMesh->GetAnimInstance()))
	{
		RefereeGaitPhase = FMath::Fmod(RefereeGaitPhase + Anim->GaitRate(RefereeSpeed, false) * DeltaSeconds, 1.f);
		RefereeIdlePhase = FMath::Fmod(RefereeIdlePhase + DeltaSeconds / FMath::Max(Anim->ClipLength(EHurlerClip::IdleFree), 1.f), 1.f);
	}
	// The head follows the ball in the body's component space, the space the pose's look target is in.
	const FVector LookWorld = BallLocation ? *BallLocation : FVector(Focus.X, Focus.Y, 100.0);
	RefereeLookLocal = RefereeBodyMesh->GetComponentTransform().InverseTransformPosition(LookWorld);
	RefereeLookWeight = FMath::FInterpTo(RefereeLookWeight, BallLocation ? RefereeLookWeightTarget : 0.f, DeltaSeconds, 4.f);
	PushRefereeAnimation();
}

void AHurlingSidelineCast::UpdateBroadcastCameras(float DeltaSeconds, const FVector* BallLocation)
{
	if (DeltaSeconds <= 0.f || BroadcastCameras.IsEmpty())
	{
		return;
	}

	const FVector Focus = BallLocation ? *BallLocation : FVector::ZeroVector;
	const double PanAlpha = 1.0 - FMath::Exp(-3.4 * static_cast<double>(DeltaSeconds));
	for (FCameraRig& Cam : BroadcastCameras)
	{
		if (!Cam.HeadPivot)
		{
			continue;
		}
		const FVector ToBall = Focus - Cam.GimbalLocation;
		double DesiredYaw = Cam.BaseYaw;
		if (ToBall.SizeSquared2D() > 2500.0)
		{
			const double RawYaw = FMath::RadiansToDegrees(FMath::Atan2(ToBall.Y, ToBall.X));
			const double Offset = FMath::Clamp(FMath::FindDeltaAngleDegrees(Cam.BaseYaw, RawYaw), -68.0, 68.0);
			DesiredYaw = Cam.BaseYaw + Offset;
		}
		const double StepYaw = FMath::FindDeltaAngleDegrees(Cam.CurrentYaw, DesiredYaw);
		Cam.CurrentYaw += StepYaw * PanAlpha;
		const double PitchDeg = FMath::Clamp(
			FMath::RadiansToDegrees(FMath::Atan2(ToBall.Z, FMath::Max(ToBall.Size2D(), 200.0))), -18.0, 22.0);
		Cam.HeadPivot->SetRelativeRotation(FRotator(PitchDeg, Cam.CurrentYaw, 0.0));
	}
}

const AHurlingSliotar* AHurlingSidelineCast::ResolveTrackedBall()
{
	if (TrackedBall.IsValid())
	{
		return TrackedBall.Get();
	}
	BallSearchCooldown -= GetWorld() ? GetWorld()->GetDeltaSeconds() : 0.016f;
	if (BallSearchCooldown > 0.f)
	{
		return nullptr;
	}
	BallSearchCooldown = 0.5f;
	if (UWorld* CurrentWorld = GetWorld())
	{
		for (TActorIterator<AHurlingSliotar> It(CurrentWorld); It; ++It)
		{
			TrackedBall = *It;
			return TrackedBall.Get();
		}
	}
	return nullptr;
}
