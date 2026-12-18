#include "HurlingPlayer.h"

#include "AnimationRuntime.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Curves/CurveVector.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/RootMotionSource.h"
#include "GameFramework/SpringArmComponent.h"
#include "Misc/PackageName.h"
#include "HurlAnimMetrics.h"
#include "HurlGASPRefCharacter.h"
#include "HurlHandlingTuning.h"
#include "HurlInputRecorder.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlMovementTuning.h"
#include "HurlStrikeTuning.h"
#include "HurlerMotionTable.h"
#include "SkeletalMeshComponentBudgeted.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingCameraOptics.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingPitch.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "HurlPlayerCameraManager.h"
#include "HurlPlaytestSim.h"
#include "SliotarStateComponent.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfShellActor.h"
#include "HurlingVenue.h"
#include "HurlingVisuals.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr float RunSpeed = 560.f;
	constexpr float SprintSpeed = 770.f;
	constexpr double StickDeadZone = 0.18;
	constexpr double HandPassRange = 1250.0;
	constexpr float StrikeRate = AHurlingPlayer::StrikeClipRate;
	constexpr float HandPassContact = .17f;
	constexpr float HandPassFollow = .33f;
	constexpr float HandPassEnd = .58f;
	constexpr float SavePoseDuration = .66f;
	constexpr float RunStrikeSpeed = 260.f;
	const FName CarrySocket(TEXT("ball_carry_l"));
	const FName GripSocket(TEXT("hurley_grip_r"));
	const FName BasSocket(TEXT("hurley_bas_r"));

	FVector BasFaceInGripSpace(const FReferenceSkeleton& Skeleton)
	{
		const int32 Grip = Skeleton.FindBoneIndex(GripSocket);
		const int32 Bas = Skeleton.FindBoneIndex(BasSocket);
		const int32 Hand = Skeleton.FindBoneIndex(TEXT("hand_r"));
		const int32 Middle = Skeleton.FindBoneIndex(TEXT("middle_01_r"));
		if (Grip == INDEX_NONE || Bas == INDEX_NONE || Hand == INDEX_NONE || Middle == INDEX_NONE)
		{
			return FVector::ZeroVector;
		}
		const auto Rest = [&Skeleton](int32 Bone) { return FAnimationRuntime::GetComponentSpaceTransformRefPose(Skeleton, Bone); };
		const FTransform Mount = Rest(Grip);
		const FVector Shaft = (Rest(Bas).GetLocation() - Mount.GetLocation()).GetSafeNormal();
		// The prop's playing face is authored from the palm direction, not a local FBX bone axis.
		const FVector Face = FVector::VectorPlaneProject(Rest(Middle).GetLocation() - Rest(Hand).GetLocation(), Shaft).GetSafeNormal();
		return Mount.InverseTransformVectorNoScale(Face);
	}

	struct FSoloTiming
	{
		float Release = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("release"), .08f);
		float Balance = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("balance"), .23f);
		float Catch = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("catch"), .48f);
		float End = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("end"), .60f);
	};

	const FSoloTiming& SoloTiming()
	{
		static const FSoloTiming Timing;
		return Timing;
	}

	FVector2D ShapeStick(const FVector2D& RawStick)
	{
		const double Length = RawStick.Size();
		if (Length <= StickDeadZone)
		{
			return FVector2D::ZeroVector;
		}
		const double Travel = (FMath::Min(Length, 1.0) - StickDeadZone) / (1.0 - StickDeadZone);
		return RawStick * (Travel * FMath::Sqrt(Travel) / Length);
	}

	FVector Planar(const FVector& Vector)
	{
		return FVector(Vector.X, Vector.Y, 0);
	}

	/** Steering strength toward an AI destination: full from 1.5 m out, easing to a stop on it. */
	float ArrivalStrength(double DistCm)
	{
		return static_cast<float>(FMath::Clamp((DistCm - 24.0) / 130.0, 0.0, 1.0));
	}

	double Ease(double Time, double Duration)
	{
		const double Alpha = FMath::Clamp(Time / Duration, 0.0, 1.0);
		return Alpha * Alpha * (3.0 - 2.0 * Alpha);
	}

	float StrikeReadyPose(EHurlerClip Clip, float Power)
	{
		// Tease the wind-up without scrubbing past the load step or the start of the toss.
		return .35f * HurlerMotion::EventTime(Clip, TEXT("windup_peak"), .18f) * Ease(Power, 1.f);
	}

	double CameraAspect(const AHurlingPracticeController& Controller, const UCameraComponent& Lens)
	{
		int32 Width = 0, Height = 0;
		Controller.GetViewportSize(Width, Height);
		return Width > 0 && Height > 0 ? static_cast<double>(Width) / Height : Lens.AspectRatio;
	}

	float FitCameraPoint(const FVector& Point, const FVector& Focus, const FRotator& Angle, double Aspect, double TanHalfFov)
	{
		// Moving the lens back by the arm length adds that distance to every point's view-space depth.
		const FVector Relative = Angle.UnrotateVector(Point - Focus);
		const double Depth = FMath::Max(FMath::Abs(Relative.Y), FMath::Abs(Relative.Z) * Aspect) / TanHalfFov;
		return static_cast<float>(Depth - Relative.X);
	}
}

AHurlingPlayer::AHurlingPlayer()
{
	PrimaryActorTick.bCanEverTick = true;
	GetCapsuleComponent()->InitCapsuleSize(28.f, static_cast<float>(HurlingPractice::CapsuleHalfHeight));
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	bUseControllerRotationYaw = false;
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	Movement->bRunPhysicsWithNoController = true;
	Movement->bOrientRotationToMovement = true;
	Movement->RotationRate = FRotator(0, 660, 0);
	Movement->MaxWalkSpeed = RunSpeed;
	Movement->MaxAcceleration = 1950.f;
	Movement->MinAnalogWalkSpeed = 95.f;
	Movement->BrakingDecelerationWalking = 1700.f;
	Movement->GroundFriction = 6.f;
	Movement->bUseSeparateBrakingFriction = true;
	Movement->BrakingFriction = 3.f;
	Movement->BrakingFrictionFactor = 1.f;

	BroadcastArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("BroadcastCameraArm"));
	BroadcastArm->SetupAttachment(GetCapsuleComponent());
	BroadcastArm->SetAbsolute(false, true, false);
	BroadcastArm->bDoCollisionTest = false;
	BroadcastArm->bEnableCameraLag = true;
	BroadcastArm->bUseCameraLagSubstepping = true;

	BroadcastCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("PracticeCamera"));
	BroadcastCamera->SetupAttachment(BroadcastArm, USpringArmComponent::SocketName);
	// The skeleton faces +Y in mesh space (see Docs/AshfieldPipeline.md), so the mesh turns -90 degrees to face the actor's +X.
	USkeletalMeshComponent* Body = GetMesh();
	Body->SetRelativeLocation(FVector(0, 0, -HurlingPractice::CapsuleHalfHeight));
	Body->SetRelativeRotation(FRotator(0, -90, 0));
	Body->SetCollisionProfileName(TEXT("NoCollision"));
	Body->SetCanEverAffectNavigation(false);
	Body->SetGenerateOverlapEvents(false);
	Body->SetAnimationMode(EAnimationMode::AnimationBlueprint);
	Body->SetAnimInstanceClass(UHurlerAnimInstance::StaticClass());
	Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	Body->bCastCapsuleDirectShadow = true;
	Body->bCastCapsuleIndirectShadow = true;
	Body->CapsuleIndirectShadowMinVisibility = 0.18f;
	Body->SetSkeletalMesh(HurlingVisuals::Find<USkeletalMesh>(TEXT("Hurler"), TEXT("SK_AshfieldHurler")));

	BaseMaterial = HurlingVisuals::Find<UMaterialInterface>(TEXT("Hurler"), TEXT("M_HurlerTint"));
	MetaHumanRig = CreateDefaultSubobject<UHurlMetaHumanRigComponent>(TEXT("MetaHumanRig"));
}

namespace
{
	FColor SlotColour(const FString& Slot, bool bHome, bool bKeeper)
	{
		const FColor JerseyTint = bKeeper ? FColor(78, 47, 150) : bHome ? FColor(33, 99, 123) : FColor(154, 43, 35);
		if (Slot.StartsWith(TEXT("JerseyTrim")) || Slot.StartsWith(TEXT("Helmet")))
		{
			return bHome ? FColor(242, 170, 39) : FColor(236, 220, 184);
		}
		if (Slot.StartsWith(TEXT("Jersey")) || Slot == TEXT("Socks"))
		{
			return JerseyTint;
		}
		if (Slot == TEXT("Shorts") || Slot == TEXT("Numbers"))
		{
			return FColor(228, 231, 220);
		}
		if (Slot.StartsWith(TEXT("Boot")) || Slot == TEXT("HurleyGrip"))
		{
			return FColor(25, 34, 49);
		}
		if (Slot.StartsWith(TEXT("Eye")) || Slot.StartsWith(TEXT("Teeth")))
		{
			return FColor(227, 233, 223);
		}
		if (Slot.StartsWith(TEXT("Hair")) || Slot.StartsWith(TEXT("Brow")) || Slot.StartsWith(TEXT("Lash")))
		{
			return FColor(50, 37, 32);
		}
		if (Slot == TEXT("Cage") || Slot == TEXT("HurleyBand"))
		{
			return FColor(147, 155, 159);
		}
		if (Slot.StartsWith(TEXT("Hurley")))
		{
			return FColor(192, 149, 93);
		}
		return FColor(189, 130, 107);
	}
}

void AHurlingPlayer::TintPlayer()
{
	USkeletalMeshComponent* Body = GetMesh();
	if (!Body->GetSkeletalMeshAsset())
	{
		UE_LOG(LogHurlingGame, Error, TEXT("The Ashfield hurler skeletal mesh could not be loaded."));
		return;
	}
	const bool bHome = IsHome();
	const bool bKeeper = IsKeeper();
	const HurlingMatch::FClub* Club = MatchClub != INDEX_NONE ? &HurlingMatch::Clubs[MatchClub] : nullptr;
	FColor Jersey = Club ? Club->Jersey : bHome ? FColor(33, 99, 123) : FColor(154, 43, 35);
	const FColor Accent = Club ? Club->Trim : bHome ? FColor(242, 170, 39) : FColor(236, 220, 184);
	if (bKeeper)
	{
		Jersey = Club ? bHome ? FColor(28, 143, 125) : FColor(206, 116, 35) : FColor(78, 47, 150);
	}
	const FLinearColor Primary = FLinearColor::FromSRGBColor(Jersey);
	const FLinearColor Secondary = FLinearColor::FromSRGBColor(Accent);
	const FLinearColor Trim = FLinearColor::FromSRGBColor(FColor(25, 34, 49));
	const FColor SkinTones[] = {FColor(196, 138, 114), FColor(214, 158, 132), FColor(168, 116, 88),
		FColor(202, 144, 116), FColor(146, 98, 74), FColor(222, 170, 148)};
	const FColor HairTones[] = {FColor(26, 20, 17), FColor(52, 36, 26), FColor(84, 58, 36),
		FColor(124, 92, 54), FColor(148, 72, 34), FColor(42, 32, 27)};
	// Real county hurling squads wear mixed individual Mycro/Cooper helmet colours rather than one uniform shell.
	const FColor HelmetPalette[] = {
		FColor(235, 236, 232), FColor(232, 178, 28), FColor(172, 28, 32), FColor(24, 66, 150),
		FColor(24, 102, 52),   FColor(26, 30, 36),   FColor(235, 236, 232), Accent
	};
	const int32 Seed = ShirtNumber * 7 + (bHome ? 3 : 11) + FMath::Max(MatchClub, 0) * 5;
	const FColor Skin = SkinTones[Seed % UE_ARRAY_COUNT(SkinTones)];
	const FColor Hair = HairTones[(Seed * 3 + 1) % UE_ARRAY_COUNT(HairTones)];
	const FColor Helmet = bKeeper ? (bHome ? FColor(235, 236, 232) : FColor(232, 178, 28))
		: HelmetPalette[(Seed * 5 + ShirtNumber) % UE_ARRAY_COUNT(HelmetPalette)];
	HelmetColor = Helmet;
	SkinColor = Skin;
	HairColor = Hair;
	KitMaterials.Reset();
	const TArray<FName> Slots = Body->GetMaterialSlotNames();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FName Slot = Slots[Index];
		const FString SlotName = Slot.ToString();
		const FColor Colour = SlotName.StartsWith(TEXT("Skin")) ? Skin
			: (SlotName.StartsWith(TEXT("Hair")) || SlotName.StartsWith(TEXT("Brow"))) ? Hair
			: Slot == TEXT("Helmet") ? Helmet
			: Slot == TEXT("HelmetTrim") ? FColor(24, 28, 34)
			: Club && (Slot == TEXT("Jersey") || Slot == TEXT("Socks")) ? Jersey
			: Club && SlotName.StartsWith(TEXT("JerseyTrim")) ? Accent : SlotColour(SlotName, bHome, bKeeper);
		UMaterialInterface* Current = Body->GetMaterial(Index);
		if (!Current || !Current->GetPathName().StartsWith(TEXT("/Game/Ashfield/Hurler/")))
		{
			// Geometry-only FBX imports keep the slot names but leave their material interfaces unset.
			const FString Surface = Slot == TEXT("Numbers") ? TEXT("M_HurlerNumbers") : TEXT("MI_Hurler_") + SlotName;
			Current = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), Surface);
		}
		UMaterialInstanceDynamic* Dynamic = nullptr;
		if (Current)
		{
			Dynamic = Body->CreateDynamicMaterialInstance(Index, Current);
		}
		else if (BaseMaterial)
		{
			Dynamic = HurlingVisuals::Tint(BaseMaterial, this, Colour);
			Body->SetMaterial(Index, Dynamic);
		}
		if (Dynamic)
		{
			Dynamic->SetVectorParameterValue(TEXT("Color"), FLinearColor::FromSRGBColor(Colour));
			if (Slot == TEXT("Numbers"))
			{
				Dynamic->SetScalarParameterValue(TEXT("DigitA"), ShirtNumber >= 10 ? static_cast<float>(ShirtNumber / 10) : -1.f);
				Dynamic->SetScalarParameterValue(TEXT("DigitB"), static_cast<float>(ShirtNumber % 10));
			}
			Dynamic->SetVectorParameterValue(TEXT("PrimaryColor"), Primary);
			Dynamic->SetVectorParameterValue(TEXT("SecondaryColor"), Secondary);
			Dynamic->SetVectorParameterValue(TEXT("TrimColor"), Trim);
			Dynamic->SetVectorParameterValue(TEXT("ShortsColor"), Trim);
			Dynamic->SetVectorParameterValue(TEXT("SocksColor"), bHome ? Primary : Secondary);
			Dynamic->SetScalarParameterValue(TEXT("MudAmount"), MudAmount);
			Dynamic->SetScalarParameterValue(TEXT("GrassStainAmount"), GrassStainAmount);
			Dynamic->SetScalarParameterValue(TEXT("SweatAmount"), SweatAmount);
			// Keep athletic microfiber cloth sheen restrained so dark county kits stay deep & saturated under RTX skylight.
			if (Slot == TEXT("Jersey") || Slot == TEXT("JerseyTrim") || Slot == TEXT("Shorts"))
			{
				Dynamic->SetScalarParameterValue(TEXT("ClothFuzz"), 0.14f);
			}
			else if (Slot == TEXT("Socks"))
			{
				Dynamic->SetScalarParameterValue(TEXT("ClothFuzz"), 0.24f);
			}
			KitMaterials.Add(Dynamic);
		}
	}
}

void AHurlingPlayer::AddKitWear(float MudDelta, float GrassDelta, float SweatDelta)
{
	// Keep kit wear gradual and subtle so Home & Away jerseys stay unmistakable throughout the match.
	const float NextMud = FMath::Clamp(MudAmount + MudDelta * 0.20f, 0.f, 0.30f);
	const float NextGrass = FMath::Clamp(GrassStainAmount + GrassDelta * 0.20f, 0.f, 0.30f);
	const float NextSweat = FMath::Clamp(SweatAmount + SweatDelta * 0.50f, 0.f, 0.65f);
	const bool bMudChanged = FMath::Abs(NextMud - MudAmount) > 0.005f;
	const bool bGrassChanged = FMath::Abs(NextGrass - GrassStainAmount) > 0.005f;
	MudAmount = NextMud;
	GrassStainAmount = NextGrass;
	SweatAmount = NextSweat;
	const bool bSweatChanged = FMath::Abs(SweatAmount - AppliedSweatAmount) > 0.03f;
	if (!bMudChanged && !bGrassChanged && !bSweatChanged)
	{
		return;
	}
	if (bSweatChanged)
	{
		AppliedSweatAmount = SweatAmount;
	}
	for (UMaterialInstanceDynamic* Mat : KitMaterials)
	{
		if (IsValid(Mat))
		{
			if (bMudChanged) { Mat->SetScalarParameterValue(TEXT("MudAmount"), MudAmount); }
			if (bGrassChanged) { Mat->SetScalarParameterValue(TEXT("GrassStainAmount"), GrassStainAmount); }
			if (bSweatChanged) { Mat->SetScalarParameterValue(TEXT("SweatAmount"), SweatAmount); }
		}
	}
	if (MetaHumanRig && MetaHumanRig->IsActive())
	{
		MetaHumanRig->SetMudAndWear(MudAmount, GrassStainAmount, SweatAmount);
	}
}

void AHurlingPlayer::ResetKitWear()
{
	MudAmount = GrassStainAmount = SweatAmount = AppliedSweatAmount = 0.f;
	for (UMaterialInstanceDynamic* Mat : KitMaterials)
	{
		if (IsValid(Mat))
		{
			Mat->SetScalarParameterValue(TEXT("MudAmount"), 0.f);
			Mat->SetScalarParameterValue(TEXT("GrassStainAmount"), 0.f);
			Mat->SetScalarParameterValue(TEXT("SweatAmount"), 0.f);
		}
	}
	if (MetaHumanRig && MetaHumanRig->IsActive())
	{
		MetaHumanRig->SetMudAndWear(0.f, 0.f, 0.f);
	}
}

bool AHurlingPlayer::IsUsingMetaHumanRig() const
{
	return MetaHumanRig != nullptr && MetaHumanRig->IsActive();
}

FVector AHurlingPlayer::GetVisualFocusLocation() const
{
	const USkeletalMeshComponent* VisualMesh = nullptr;
	if (IsUsingMetaHumanRig() && MetaHumanRig->GetMetaHumanBody())
	{
		VisualMesh = MetaHumanRig->GetMetaHumanBody();
	}
	else
	{
		VisualMesh = GetMesh();
	}
	if (VisualMesh && VisualMesh->IsRegistered())
	{
		return VisualMesh->GetComponentLocation() + FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight);
	}
	return GetActorLocation();
}

USkeletalMesh* AHurlingPlayer::GetArchetypeMesh() const
{
	if (MetaHumanRig && MetaHumanRig->IsActive() && MetaHumanRig->GetMetaHumanBody())
	{
		return MetaHumanRig->GetMetaHumanBody()->GetSkeletalMeshAsset();
	}
	return GetMesh() ? GetMesh()->GetSkeletalMeshAsset() : nullptr;
}

void AHurlingPlayer::AssignArchetype()
{
	constexpr int32 ArchetypeCount = 6;
	static TArray<TWeakObjectPtr<USkeletalMesh>> CachedArchetypes;
	static TArray<bool> CheckedArchetypes;
	if (CachedArchetypes.Num() != ArchetypeCount)
	{
		CachedArchetypes.SetNum(ArchetypeCount);
		CheckedArchetypes.Init(false, ArchetypeCount);
	}
	const int32 Seed = ShirtNumber * 7 + (IsHome() ? 1 : 4) + FMath::Max(MatchClub, 0) * 3;
	const int32 Desired = (IsKeeper() || ShirtNumber == 8 || ShirtNumber == 9) ? 5 : (Seed % 5);
	if (ArchetypeIndex == Desired)
	{
		return;
	}
	if (!HurlingChar::UseLegacyMesh())
	{
		ArchetypeIndex = Desired;
		return;
	}
	USkeletalMesh* Selected = CachedArchetypes[Desired].Get();
	if (!Selected && !CheckedArchetypes[Desired])
	{
		CheckedArchetypes[Desired] = true;
		Selected = HurlingVenue::TryLoad<USkeletalMesh>(TEXT("Hurler/Archetypes"),
			FString::Printf(TEXT("SK_HurlerArchetype_%02d"), Desired + 1));
		CachedArchetypes[Desired] = Selected;
	}
	if (Selected && GetMesh() && GetMesh()->GetSkeletalMeshAsset() != Selected)
	{
		GetMesh()->SetSkeletalMesh(Selected, false);
		ArchetypeIndex = Desired;
	}
}

void AHurlingPlayer::ApplyTeamLook()
{
	AssignArchetype();
	if (!HurlingChar::UseLegacyMesh() && MetaHumanRig)
	{
		// Compute deterministic helmet/skin/hair palette identically for HUD badges and MetaHuman helmet shell.
		const bool bHome = IsHome();
		const bool bKeeper = IsKeeper();
		const HurlingMatch::FClub* Club = MatchClub != INDEX_NONE ? &HurlingMatch::Clubs[MatchClub] : nullptr;
		const FColor Accent = Club ? Club->Trim : bHome ? FColor(242, 170, 39) : FColor(236, 220, 184);
		const FColor SkinTones[] = {FColor(196, 138, 114), FColor(214, 158, 132), FColor(168, 116, 88),
			FColor(202, 144, 116), FColor(146, 98, 74), FColor(222, 170, 148)};
		const FColor HairTones[] = {FColor(26, 20, 17), FColor(52, 36, 26), FColor(84, 58, 36),
			FColor(124, 92, 54), FColor(148, 72, 34), FColor(42, 32, 27)};
		const FColor HelmetPalette[] = {
			FColor(235, 236, 232), FColor(232, 178, 28), FColor(172, 28, 32), FColor(24, 66, 150),
			FColor(24, 102, 52),   FColor(26, 30, 36),   FColor(235, 236, 232), Accent
		};
		const int32 Seed = ShirtNumber * 7 + (bHome ? 3 : 11) + FMath::Max(MatchClub, 0) * 5;
		SkinColor = SkinTones[Seed % UE_ARRAY_COUNT(SkinTones)];
		HairColor = HairTones[(Seed * 3 + 1) % UE_ARRAY_COUNT(HairTones)];
		HelmetColor = bKeeper ? (bHome ? FColor(235, 236, 232) : FColor(232, 178, 28))
			: HelmetPalette[(Seed * 5 + ShirtNumber) % UE_ARRAY_COUNT(HelmetPalette)];

		if (!MetaHumanRig->IsActive())
		{
			MetaHumanRig->ActivateMetaHumanRig(bHome, bKeeper, ShirtNumber, MatchClub, GetArchetypeIndex(), HelmetColor);
		}
		else
		{
			MetaHumanRig->RefreshAppearance(bHome, bKeeper, ShirtNumber, MatchClub, GetArchetypeIndex(), HelmetColor);
		}
		return;
	}
	TintPlayer();
}

void AHurlingPlayer::SetMatchClub(int32 ClubIndex)
{
	if (MatchClub != ClubIndex)
	{
		MatchClub = ClubIndex;
		ApplyTeamLook();
	}
}

void AHurlingPlayer::EquipPrototypeGear()
{
	USkeletalMeshComponent* Body = GetMesh();
	const USkeletalMesh* BodyAsset = Body->GetSkeletalMeshAsset();
	if (!BodyAsset || !BaseMaterial)
	{
		return;
	}

	const auto Attach = [this, Body](FName Name, UStaticMesh* Shape, FName Bone,
		const FTransform& RestPose, const FTransform& BoneRestPose)
	{
		auto* Gear = NewObject<UStaticMeshComponent>(this, Name);
		AddInstanceComponent(Gear);
		Gear->SetupAttachment(Body, Bone);
		Gear->SetStaticMesh(Shape);
		Gear->SetRelativeTransform(RestPose.GetRelativeTransform(BoneRestPose));
		Gear->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Gear->SetCanEverAffectNavigation(false);
		Gear->RegisterComponent();
		return Gear;
	};
	const FReferenceSkeleton& Skeleton = BodyAsset->GetRefSkeleton();
	const int32 Grip = Skeleton.FindBoneIndex(GripSocket);
	const int32 Bas = Skeleton.FindBoneIndex(BasSocket);
	if (Body->GetMaterialIndex(TEXT("Hurley")) == INDEX_NONE && Grip != INDEX_NONE && Bas != INDEX_NONE)
	{
		if (UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Hurler"), TEXT("SM_AshfieldHurley")))
		{
			const FTransform GripRest = FAnimationRuntime::GetComponentSpaceTransformRefPose(Skeleton, Grip);
			const FVector BasRest = FAnimationRuntime::GetComponentSpaceTransformRefPose(Skeleton, Bas).GetLocation();
			// The static asset is grip-centred, with its long axis pointing toward the bas along local +Z.
			const FQuat Orientation = FRotationMatrix::MakeFromZY(BasRest - GripRest.GetLocation(),
				-FVector::ForwardVector).ToQuat();
			auto* Hurley = Attach(TEXT("PracticeHurley"), Shape, GripSocket,
				FTransform(Orientation, GripRest.GetLocation()), GripRest);
			Hurley->SetMaterialByName(TEXT("Ash"), HurlingVisuals::Tint(BaseMaterial, Hurley, FColor(210, 178, 126)));
			Hurley->SetMaterialByName(TEXT("Tape"), HurlingVisuals::Tint(BaseMaterial, Hurley, FColor(35, 38, 42)));
		}
		else
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("The practice hurley mesh is missing."));
		}
	}

	const FName HeadName(TEXT("head"));
	const int32 Head = Skeleton.FindBoneIndex(HeadName);
	if (Head == INDEX_NONE || Body->GetMaterialIndex(TEXT("Helmet")) != INDEX_NONE)
	{
		return;
	}
	const FTransform HeadRest = FAnimationRuntime::GetComponentSpaceTransformRefPose(Skeleton, Head);
	// Match the old props' +X facing axis to the skeletal mesh's +Y before attaching to the animated head.
	const FRotator Facing(0, 90, 0);
	const FVector Centre = HeadRest.GetLocation();
	if (UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Helmet")))
	{
		auto* Helmet = Attach(TEXT("PracticeHelmet"), Shape, HeadName,
			FTransform(Facing, Centre + FVector(0, -3, 10), FVector(.225, .21, .142)), HeadRest);
		Helmet->SetMaterialByName(TEXT("Helmet"), HurlingVisuals::Tint(BaseMaterial, Helmet,
			SlotColour(TEXT("Helmet"), IsHome(), IsKeeper())));
		Helmet->SetMaterialByName(TEXT("HelmetTrim"), HurlingVisuals::Tint(BaseMaterial, Helmet, FColor(33, 41, 52)));
	}
	if (UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Grille")))
	{
		auto* Cage = Attach(TEXT("PracticeCage"), Shape, HeadName,
			FTransform(Facing, Centre + FVector(0, -2, 0), FVector(.213, .211, .195)), HeadRest);
		Cage->SetMaterialByName(TEXT("Steel"), HurlingVisuals::Tint(BaseMaterial, Cage, FColor(137, 147, 151)));
	}
}

void AHurlingPlayer::ApplyLook()
{
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	BroadcastCamera->SetFieldOfView(Look.BroadcastFov);
	BroadcastArm->TargetArmLength = Look.BroadcastDistance;
	BroadcastArm->TargetOffset = Look.FocusOffset;
	BroadcastArm->SetRelativeRotation(FRotator(Look.BroadcastPitch, HurlingPractice::BroadcastYaw, 0));
	BroadcastArm->CameraLagSpeed = Look.CameraLagSpeed;

	HurlingCameraOptics::ApplyBroadcastPostProcess(BroadcastCamera->PostProcessSettings, Look, false, 0.f);
}

void AHurlingPlayer::BeginPlay()
{
	Super::BeginPlay();
	ApplyLook();
	ApplyTeamLook();
	USkeletalMeshComponent* Body = GetMesh();
	if (MetaHumanRig && MetaHumanRig->IsActive() && MetaHumanRig->GetMetaHumanBody())
	{
		// SM_AshfieldHurley local +Y is the bas playing face normal for balanced solo runs.
		SoloFaceInGrip = FVector::YAxisVector;
		// Driver mesh evaluates after gameplay inputs; MetaHumanBody retargets after driver and fires SnapBallToHand post-pose.
		Body->AddTickPrerequisiteActor(this);
		MetaHumanRig->GetMetaHumanBody()->RegisterOnBoneTransformsFinalizedDelegate(
			FOnBoneTransformsFinalizedMultiCast::FDelegate::CreateUObject(this, &AHurlingPlayer::SnapBallToHand));
	}
	else
	{
		EquipPrototypeGear();
		if (const USkeletalMesh* Rig = Body->GetSkeletalMeshAsset())
		{
			SoloFaceInGrip = BasFaceInGripSpace(Rig->GetRefSkeleton());
		}
		// Evaluate the pose after this actor has set its animation inputs, and keep the carried sliotar glued to the
		// freshly evaluated hand.
		Body->AddTickPrerequisiteActor(this);
		Body->RegisterOnBoneTransformsFinalizedDelegate(FOnBoneTransformsFinalizedMultiCast::FDelegate::CreateUObject(
			this, &AHurlingPlayer::SnapBallToHand));
	}
	PracticeMode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	if (PracticeMode)
	{
		Sliotar = PracticeMode->GetSliotar();
	}
	if (!Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("No practice sliotar was available to the player."));
		ShowCue(TEXT("Ball unavailable. Restart this practice session."));
		return;
	}
	UpdateAnimation(0.f);
}

void AHurlingPlayer::SetupPlayerInputComponent(UInputComponent* Input)
{
	Super::SetupPlayerInputComponent(Input);
	Input->BindAxis(TEXT("MoveUp"));
	Input->BindAxis(TEXT("MoveRight"));
	Input->BindAction(TEXT("Solo"), IE_Pressed, this, &AHurlingPlayer::BeginSoloInput);
	Input->BindAction(TEXT("Solo"), IE_Released, this, &AHurlingPlayer::ReleaseSoloInput).bExecuteWhenPaused = true;
	// X / Square ("Scoop") and Y / Triangle ("ThroughBall") are bound on AHurlingPracticeController, which also uses them
	// in the pause menu (tackle icon, pass assist).
}

void AHurlingPlayer::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	if (const auto* ViewController = Cast<AHurlingPracticeController>(NewController);
		ViewController && (ViewController->GetCameraView() == EHurlingCameraView::EndToEnd
			|| (Sliotar && Sliotar->GetPuckOutFlightOrigin())))
	{
		// Seed the incoming rig in the selected mode before a possession blend.
		UpdateCamera(1.f);
	}
}

void AHurlingPlayer::ApplyDriveInput(const FVector2D& RawStick, float RawSprint, bool bGuard, float DeltaSeconds, bool bSolo)
{
	bSoloInputHeld = bSolo;
	if (!bSolo && !bSoloHeld)
	{
		bSoloSuppressedUntilRelease = false;
	}
	if (IsMoveInputIgnored() || (PracticeMode && PracticeMode->IsPlayStopped()))
	{
		return;
	}

	const FVector2D Keyboard(GetInputAxisValue(TEXT("MoveRight")), GetInputAxisValue(TEXT("MoveUp")));
	const FVector2D Input = Keyboard.IsNearlyZero() ? ShapeStick(RawStick) : Keyboard.GetSafeNormal();
	const float Sprint = FMath::Clamp((RawSprint - 0.09f) / 0.87f, 0.f, 1.f);
	const auto* ViewController = Cast<AHurlingPracticeController>(GetController());
	const FVector Direction = ViewController ? ViewController->ScreenToField(Input, AttackEnd())
		: HurlingPractice::ScreenRight * Input.X + HurlingPractice::ScreenUp * Input.Y;
	if (PracticeMode && PracticeMode->IsSetPieceTaker(*this))
	{
		if (!Direction.IsNearlyZero() && Swing == ESwing::None && QueuedSwing == ESwing::None)
		{
			AimSetPiece(Direction);
		}
		return;
	}
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const FHurlingAthleteProfile& Profile = GetAthleteProfile();
	const bool bMovingStick = Input.SizeSquared() > 0.02;
	if (Sprint > SprintRamp && bMovingStick)
	{
		SprintRamp = FMath::Min(Sprint, SprintRamp + DeltaSeconds / FMath::Max(Tuning.SprintRampSeconds, 0.1f));
	}
	else
	{
		const float TargetRamp = bMovingStick ? Sprint : 0.f;
		SprintRamp = FMath::Max(TargetRamp, SprintRamp - DeltaSeconds / FMath::Max(Tuning.SprintDecaySeconds, 0.05f));
	}
	const bool bAllowGuard = PracticeMode
		&& (PracticeMode->IsContactDrill() || (GetWorld() && GetWorld()->GetMapName().Contains(TEXT("TestPitch"))));
	// Section 4.1 bug fix: apply TopSpeedScale on player speed limit.
	const float TopLimit = FMath::Lerp(Tuning.RunSpeed, Tuning.SprintSpeed, SprintRamp) * Profile.TopSpeedScale;
	Move(Direction, static_cast<float>(Input.Size()), TopLimit, bGuard && bAllowGuard, DeltaSeconds);
}

void AHurlingPlayer::AimSetPiece(const FVector& Direction)
{
	DriveDirection = Direction.GetSafeNormal2D();
	if (PracticeMode && PracticeMode->GetReadySetPiece() == HurlingMatch::ERestart::Sideline)
	{
		const double Side = FMath::Sign(GetActorLocation().Y);
		DriveDirection.Y = Side * FMath::Min(-.08, DriveDirection.Y * Side);
		DriveDirection.Normalize();
	}
	if (!PracticeMode || !PracticeMode->GetGroundSetPiece(*this))
	{
		SetActorRotation(DriveDirection.Rotation());
	}
}

void AHurlingPlayer::GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds, bool bWantsSprint)
{
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlingAthleteProfile& Profile = GetAthleteProfile();
	const FVector Direction = Planar(Destination - GetActorLocation());
	const double DistCm = Direction.Size();
	const float Strength = ArrivalStrength(DistCm);
	const bool bCanSprint = bWantsSprint && !bGuard && !StaminaState.bExhausted
		&& Strength > 0.35f && DistCm > static_cast<double>(AITuning.AISprintMinDistanceCm);
	StepSprintRamp(bCanSprint, DeltaSeconds);
	const float CurrentSpeed = static_cast<float>(Planar(GetVelocity()).Size());
	AITuning.StepStamina(StaminaState, bCanSprint, SprintRamp, CurrentSpeed, DeltaSeconds);
	// Section 4.1 & Phase 2.4: apply TopSpeedScale and interpolate toward SprintSpeed via SprintRamp + stamina.
	const float BaseRunLimit = Tuning.RunSpeed * Pace * Profile.TopSpeedScale;
	const float SprintLimit = Tuning.SprintSpeed * Profile.TopSpeedScale;
	const float SpeedLimit = FMath::Lerp(BaseRunLimit, FMath::Max(BaseRunLimit, SprintLimit), SprintRamp);
	Move(Direction, Strength, SpeedLimit, bGuard, DeltaSeconds);
}

void AHurlingPlayer::StepSprintRamp(bool bSprinting, float DeltaSeconds)
{
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	if (bSprinting)
	{
		SprintRamp = FMath::Min(1.f, SprintRamp + DeltaSeconds / FMath::Max(Tuning.SprintRampSeconds, 0.1f));
	}
	else
	{
		SprintRamp = FMath::Max(0.f, SprintRamp - DeltaSeconds / FMath::Max(Tuning.SprintDecaySeconds, 0.05f));
	}
}

float AHurlingPlayer::GetMaxRunSpeed() const
{
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	return (StaminaState.bExhausted ? Tuning.RunSpeed : Tuning.SprintSpeed) * GetAthleteProfile().TopSpeedScale;
}

void AHurlingPlayer::RunTimedTo(const FVector& Destination, float SpeedCmS, float DeltaSeconds)
{
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const FVector Direction = Planar(Destination - GetActorLocation());
	const float SpeedLimit = FMath::Clamp(SpeedCmS, 0.f, GetMaxRunSpeed());
	const bool bSprinting = SpeedLimit > Tuning.RunSpeed * GetAthleteProfile().TopSpeedScale;
	StepSprintRamp(bSprinting, DeltaSeconds);
	UHurlAITuning::GetDefault().StepStamina(StaminaState, bSprinting, SprintRamp, static_cast<float>(Planar(GetVelocity()).Size()), DeltaSeconds);
	Move(Direction, ArrivalStrength(Direction.Size()), SpeedLimit, false, DeltaSeconds);
}

void AHurlingPlayer::Move(const FVector& Direction, float Strength, float SpeedLimit, bool bGuard, float DeltaSeconds)
{
	bGuarding = bGuard;
	const bool bBrace = IsGuarding();
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	if (StrikeTravelId)
	{
		return;
	}

	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const FVector Vel2D = Planar(GetVelocity());
	const float Speed = static_cast<float>(Vel2D.Size());
	const bool bPlayerDriven = IsPlayerControlled() && RecoveryTime <= 0.f && !bBrace;
	const FHurlingAthleteProfile& Profile = GetAthleteProfile();
	const float AccelMult = Profile.EffectiveAccelScale(Speed / FMath::Max(Tuning.SprintSpeed, 1.f));

	// Section 4.2: Maintain 0.15 s stick-flick buffer and detect plant-and-push cut intent (>60 deg at >350 cm/s).
	const double NowSec = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const FVector DesiredDir = Strength >= .01f ? Direction.GetSafeNormal2D() : FVector::ZeroVector;
	if (!DesiredDir.IsNearlyZero())
	{
		StickFlickHistory.Add({NowSec, DesiredDir});
	}
	while (!StickFlickHistory.IsEmpty() && (NowSec - StickFlickHistory[0].TimeSec) > Tuning.StickFlickHistorySec)
	{
		StickFlickHistory.RemoveAt(0, EAllowShrinking::No);
	}

	if (CutCommitRemaining > 0.f)
	{
		CutCommitRemaining = FMath::Max(0.f, CutCommitRemaining - DeltaSeconds);
		if (CutCommitRemaining <= 0.f)
		{
			CutExitBoostRemaining = Tuning.CutExitBoostDuration;
		}
	}
	else if (CutExitBoostRemaining > 0.f)
	{
		CutExitBoostRemaining = FMath::Max(0.f, CutExitBoostRemaining - DeltaSeconds);
	}

	if (bPlayerDriven && !DesiredDir.IsNearlyZero() && Speed > Tuning.CutMinSpeedCmS && CutCommitRemaining <= 0.f)
	{
		const FVector VelDir = Vel2D / FMath::Max(Speed, 1.f);
		double CutAngleDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(VelDir, DesiredDir), -1.0, 1.0)));
		// Also check recent buffered stick flicks within 0.15 s window.
		if (CutAngleDeg <= Tuning.CutAngleThresholdDeg)
		{
			for (int32 i = StickFlickHistory.Num() - 1; i >= 0; --i)
			{
				const double HistAngle = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(VelDir, StickFlickHistory[i].Dir), -1.0, 1.0)));
				if (HistAngle > CutAngleDeg)
				{
					CutAngleDeg = HistAngle;
				}
			}
		}
		if (CutAngleDeg > Tuning.CutAngleThresholdDeg)
		{
			CutCommitRemaining = Tuning.EvalCutCommitTime(Speed);
			CutOldDir = VelDir;
			CutNewDir = DesiredDir;
		}
	}

	const float GuardCap = IsKeeper() ? Tuning.GuardMaxSpeedKeeper : Tuning.GuardMaxSpeedOutfield;
	// LT jockey (DefendHook): a capped shuffle that keeps facing the ball carrier; LB's guard takes precedence.
	const bool bJockey = !bBrace && IsJockeying();
	float EffectiveAccel = Tuning.EvalMaxAcceleration(Speed, bPlayerDriven) * AccelMult;
	float EffectiveBrake = bPlayerDriven ? Tuning.BrakingDecelerationPlayer : Tuning.BrakingDecelerationAI;
	float EffectiveFriction = Tuning.EvalGroundFriction(Speed, bPlayerDriven);
	if (CutExitBoostRemaining > 0.f)
	{
		EffectiveAccel *= Tuning.CutExitBoost;
	}
	else if (CutCommitRemaining > 0.f)
	{
		// Smoothly amplify braking friction and directional acceleration inside CMC during the plant-and-push window
		// so velocity bends sharply without single-frame velocity discontinuities or pose pops.
		EffectiveAccel *= 1.38f;
		EffectiveBrake *= Tuning.CutBrakeScale;
		EffectiveFriction *= FMath::Lerp(1.0f, Tuning.CutBrakeScale, 0.55f);
	}

	Movement->MaxWalkSpeed = bBrace ? FMath::Min(GuardCap, SpeedLimit)
		: bJockey ? FMath::Min(UHurlTackleTuning::GetDefault().JockeyMaxSpeedCmS, SpeedLimit) : SpeedLimit;
	Movement->MaxAcceleration = EffectiveAccel;
	Movement->BrakingDecelerationWalking = EffectiveBrake;
	Movement->GroundFriction = EffectiveFriction;
	Movement->RotationRate.Yaw = static_cast<double>(Tuning.EvalRotationRateYaw(Speed, bPlayerDriven)) * Profile.TurnScale;
	Movement->bOrientRotationToMovement = (!bBrace && !bJockey) || HasSliotar();
	DesiredMoveVelocity = Strength >= .01f ? DesiredDir * (Strength * Movement->MaxWalkSpeed) : FVector::ZeroVector;
	if ((bBrace || bJockey) && !Movement->bOrientRotationToMovement && Sliotar)
	{
		FVector Threat = Planar(Sliotar->GetActorLocation() - GetActorLocation());
		if (IsKeeper())
		{
			const double Facing = PracticeMode && PracticeMode->IsMatch() ? AttackEnd() : -1.0;
			Threat.X = Facing * FMath::Max(Threat.X * Facing, 220.0);
		}
		if (!Threat.IsNearlyZero(15.0))
		{
			FRotator Facing = GetActorRotation();
			Facing.Yaw = FMath::FixedTurn(Facing.Yaw, Threat.Rotation().Yaw, 620.0 * DeltaSeconds);
			SetActorRotation(Facing);
		}
	}

	if (Strength >= .01f)
	{
		DriveDirection = Direction.GetSafeNormal2D();
		AddMovementInput(DriveDirection, Strength * (RecoveryTime > 0.f ? .34f : 1.f));
	}
}

void AHurlingPlayer::ShowCue(const TCHAR* Text)
{
	PracticeCue = Text;
	CueUntil = GetWorld()->GetTimeSeconds() + 2.0;
}

FVector AHurlingPlayer::SocketWorld(FName Socket) const
{
	const USkeletalMeshComponent* Body = GetMesh();
	return Body->DoesSocketExist(Socket) ? Body->GetSocketLocation(Socket)
		: GetActorLocation() + FVector(30, 0, 25);
}

FVector AHurlingPlayer::GetCarryHandWorld() const
{
	if (MetaHumanRig && MetaHumanRig->IsActive())
	{
		FTransform CarryTransform;
		if (MetaHumanRig->GetBallCarrySocketTransform(CarryTransform))
		{
			return CarryTransform.GetLocation();
		}
	}
	return SocketWorld(CarrySocket);
}

FVector AHurlingPlayer::GetHurleyGripWorld() const
{
	if (MetaHumanRig && MetaHumanRig->IsActive())
	{
		FTransform GripTransform;
		if (MetaHumanRig->GetHurleyGripRSocketTransform(GripTransform))
		{
			return GripTransform.GetLocation();
		}
	}
	return SocketWorld(GripSocket);
}

FVector AHurlingPlayer::GetHurleyBasWorld() const
{
	if (MetaHumanRig && MetaHumanRig->IsActive())
	{
		FTransform BasTransform;
		if (MetaHumanRig->GetHurleyBasSocketTransform(BasTransform))
		{
			return BasTransform.GetLocation();
		}
	}
	return SocketWorld(BasSocket);
}

FVector AHurlingPlayer::GetHurleyBasFaceWorld() const
{
	if (MetaHumanRig && MetaHumanRig->IsActive())
	{
		FTransform BasTransform;
		if (MetaHumanRig->GetHurleyBasSocketTransform(BasTransform))
		{
			const FVector Face = BasTransform.GetUnitAxis(EAxis::Y).GetSafeNormal();
			return Face.Z >= 0.0 ? Face : -Face;
		}
	}
	const FVector Face = GetMesh()->GetSocketTransform(GripSocket).TransformVectorNoScale(SoloFaceInGrip).GetSafeNormal();
	return Face.Z >= 0.0 ? Face : -Face;
}

FVector AHurlingPlayer::SoloBasPosition() const
{
	const FVector Bas = GetHurleyBasWorld();
	const FVector Top = GetHurleyBasFaceWorld();
	// On MetaHuman UE5 rig, ensure balanced solo face points upward cleanly even during rapid turn transitions.
	const FVector LiftDir = (MetaHumanRig && MetaHumanRig->IsActive() && Top.Z < 0.85)
		? FVector::UpVector
		: Top;
	return Bas + LiftDir * (HurlingPractice::BallRadius + 1.5);
}

FTransform AHurlingPlayer::CarryMeshTransform() const
{
	const bool bUseMetaHuman = MetaHumanRig && MetaHumanRig->IsActive();
	const USkeletalMeshComponent* Body = (bUseMetaHuman && MetaHumanRig->GetMetaHumanBody())
		? static_cast<const USkeletalMeshComponent*>(MetaHumanRig->GetMetaHumanBody())
		: GetMesh();
	return Body->GetComponentTransform();
}

FVector AHurlingPlayer::CarryPosition() const
{
	const bool bUseMetaHuman = MetaHumanRig && MetaHumanRig->IsActive();
	const FTransform MeshTransform = CarryMeshTransform();
	const FVector Hand = GetCarryHandWorld();
	const auto ResolveBasWorld = [this]() -> FVector
	{
		return GetHurleyBasWorld();
	};
	if (PracticeMode)
	{
		if (const auto Mark = PracticeMode->GetGroundSetPiece(*this))
		{
			return *Mark;
		}
	}

	// Strike from the solo: the bas taps the sliotar up towards chest height and it drops onto the strike's contact point.
	if (bPopUpStrike && !(bReleasePending && StrikeAge >= StrikeContactAt))
	{
		const float Elapsed = bReleasePending ? PopUpLead + FMath::Max(StrikeAge - StrikeEntryAt, 0.f) / StrikeRate : PopUpElapsed;
		const double Alpha = FMath::Clamp(Elapsed / FMath::Max(PopUpLead + PopUpStrikeLead, UE_KINDA_SMALL_NUMBER), 0.f, 1.f);
		const double Apex = UHurlHandlingTuning::GetDefault().SoloPopUpApexHeightCm;
		const double Z0 = PopUpStartLocal.Z;
		const double Z1 = PopUpContactLocal.Z;
		const double Arc = FMath::Square(FMath::Sqrt(FMath::Max(Apex - Z0, 0.0)) + FMath::Sqrt(FMath::Max(Apex - Z1, 0.0)));
		FVector Local = FMath::Lerp(PopUpStartLocal, PopUpContactLocal, Ease(Alpha, 1.0));
		Local.Z = Z0 + (Z1 - Z0) * Alpha + Arc * Alpha * (1.0 - Alpha);
		return MeshTransform.TransformPosition(Local);
	}

	// Strike: the left hand tosses the ball into the hurley's sweet spot, which the clip brings to a known point at contact.
	if (bReleasePending)
	{
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
		if (StrikeAge >= StrikeContactAt && Anim && Anim->CanPlay(SwingClip))
		{
			return bHandPassSwing ? Hand : ResolveBasWorld();
		}
		const FVector ContactPoint = HurlerMotion::ContactPoint(SwingClip, FVector(-20, 70, 100));
		const FVector ContactWorld = MeshTransform.TransformPosition(ContactPoint);
		const FVector From = MeshTransform.TransformPosition(TossStartLocal);
		float Alpha = FMath::Clamp(StrikeAge / StrikeContactAt, 0.f, 1.f);
		const float TossAt = HurlerMotion::EventTime(SwingClip, TEXT("toss_start"), -1.f);
		if (TossAt >= 0.f && StrikeAge < StrikeContactAt)
		{
			const float Time = StrikeClipTime();
			if (Time <= TossAt)
			{
				return Hand;
			}
			const float ContactAt = HurlerMotion::EventTime(SwingClip, TEXT("contact"), TossAt + .15f);
			// The toss flies in real time: the Phase 6 toss window slows the clip's loading phase, not the sliotar.
			const float FlightTime = FMath::Max(StrikeRealSeconds(TossAt, ContactAt), UE_KINDA_SMALL_NUMBER);
			Alpha = FMath::Clamp(StrikeRealSeconds(TossAt, Time) / FlightTime, 0.f, 1.f);
			if (StrikeTravelEndAt > 0.f)
			{
				const TOptional<FVector> TossPoint = HurlerMotion::TossPoint(SwingClip);
				if (TossPoint.IsSet())
				{
					const auto Keys = HurlerMotion::StrikeTravel(SwingClip);
					const float TossTravel = HurlerMotion::TravelDistance(Keys, TossAt);
					const float HitTravel = HurlerMotion::TravelDistance(Keys, ContactAt);
					FVector Local = FMath::Lerp(*TossPoint, ContactPoint, Alpha);
					// Subtract the travel already played so the toss does not move with the capsule.
					Local.Y += FMath::Lerp(TossTravel, HitTravel, Alpha) - HurlerMotion::TravelDistance(Keys, Time);
					Local.Z -= 0.5 * GetWorld()->GetGravityZ() * FMath::Square(FlightTime) * Alpha * (1.f - Alpha);
					return MeshTransform.TransformPosition(Local);
				}
			}
		}
		const float Rise = 4.f * Alpha * (1.f - Alpha);
		return FMath::Lerp(From, ContactWorld, Alpha * Alpha * (3.f - 2.f * Alpha)) + FVector(0, 0, 14.f * Rise);
	}

	if (SoloAge)
	{
		const auto& Timing = SoloTiming();
		const float Age = *SoloAge;
		if (Age < Timing.Release || Age >= Timing.Catch)
		{
			return Hand;
		}
		const FVector Bas = SoloBasPosition();
		if (Age <= Timing.Balance)
		{
			if (Age == Timing.Balance && SoloRhythm.bActive)
			{
				FVector Face = FVector::UpVector;
				if (bUseMetaHuman)
				{
					FTransform BasTransform;
					if (MetaHumanRig->GetHurleyBasSocketTransform(BasTransform))
					{
						Face = BasTransform.GetUnitAxis(EAxis::Y);
					}
				}
				else
				{
					Face = GetMesh()->GetSocketTransform(GripSocket).TransformVectorNoScale(SoloFaceInGrip);
				}
				const FVector Top = Face.Z >= 0.0 ? Face : -Face;
				// Subtle micro-bounce directly on the flat bas so the sliotar feels alive while staying genuinely balanced on the wood.
				return Bas + Top * FMath::Min(SoloRhythm.TapHeightCm * 0.03f, 0.65f);
			}
			return FMath::Lerp(Hand, Bas, Ease(Age - Timing.Release, Timing.Balance - Timing.Release));
		}
		const double Alpha = (Age - Timing.Balance) / (Timing.Catch - Timing.Balance);
		return FMath::Lerp(Bas, Hand, Ease(Alpha, 1.0)) + FVector(0, 0, 48.0 * Alpha * (1.0 - Alpha));
	}
	if (ScoopAge < .6f)
	{
		const EHurlerClip Clip = bScoopRun ? EHurlerClip::ScoopGroundRun : EHurlerClip::ScoopGroundStand;
		const float LiftAt = HurlerMotion::EventTime(Clip, TEXT("scoop"), 0.f);
		const float CatchAt = HurlerMotion::EventTime(Clip, TEXT("catch"), 0.f);
		if (LiftAt > 0.f && ScoopAge < CatchAt)
		{
			const FVector Bas = ResolveBasWorld();
			return ScoopAge < LiftAt ? FMath::Lerp(ScoopOrigin, Bas, Ease(ScoopAge, LiftAt))
				: FMath::Lerp(Bas, Hand, Ease(ScoopAge - LiftAt, CatchAt - LiftAt));
		}
	}
	return Hand;
}

void AHurlingPlayer::SnapBallToHand()
{
	if (Sliotar && HasSliotar())
	{
		if (bReleasePending && StrikeAge < StrikeContactAt)
		{
			if (StrikeClipTime() <= HurlerMotion::EventTime(SwingClip, TEXT("toss_start"), -1.f))
			{
				if (MetaHumanRig && MetaHumanRig->IsActive() && MetaHumanRig->GetMetaHumanBody())
				{
					FTransform CarryTx;
					const FVector HandLoc = MetaHumanRig->GetBallCarrySocketTransform(CarryTx)
						? CarryTx.GetLocation()
						: SocketWorld(CarrySocket);
					TossStartLocal = MetaHumanRig->GetMetaHumanBody()->GetComponentTransform().InverseTransformPosition(HandLoc);
				}
				else
				{
					TossStartLocal = GetMesh()->GetComponentTransform().InverseTransformPosition(SocketWorld(CarrySocket));
				}
			}
		}
		const bool bOffHand = bPopUpStrike || (SoloAge && *SoloAge >= SoloTiming().Release && *SoloAge < SoloTiming().Catch);
		Sliotar->MoveWithCarrier(*this, bOffHand, bSoloBasContact);
		bSoloBasContact = false;
		if (bReleasePending && StrikeAge >= StrikeContactAt && (!PracticeMode || !PracticeMode->IsPlayStopped()))
		{
			bReleasePending = false;
			PlayBall();
		}
	}
}

bool AHurlingPlayer::CanSwing(bool bAllowSolo) const
{
	return HasSliotar() && Swing == ESwing::None && QueuedSwing == ESwing::None
		&& (bAllowSolo || !SoloAge) && Contact == HurlingPractice::EContact::None && RecoveryTime <= 0.f
		&& (!PracticeMode || !PracticeMode->IsPlayStopped());
}

bool AHurlingPlayer::IsTossingSliotar() const
{
	if (bPopUpStrike)
	{
		return true;
	}
	if (!bReleasePending)
	{
		return false;
	}
	const float Toss = HurlerMotion::EventTime(SwingClip, TEXT("toss_start"), -1.f);
	return Toss >= 0.f && StrikeClipTime() > Toss;
}

bool AHurlingPlayer::HasSliotar() const
{
	return Sliotar && Sliotar->GetCarrier() == this;
}

double AHurlingPlayer::AttackEnd() const
{
	return PracticeMode ? PracticeMode->AttackEnd(IsHome()) : 1.0;
}

bool AHurlingPlayer::TryAIPass(const FVector& Direction)
{
	if (!CanSwing(/*bAllowSolo=*/true))
	{
		return false;
	}
	AHurlingPlayer* Target = PracticeMode ? PracticeMode->FindReceiver(*this, Direction) : nullptr;
	if (!Target)
	{
		return false;
	}
	return TryAIPassTo(*Target);
}

bool AHurlingPlayer::TryAIPassTo(AHurlingPlayer& Target)
{
	if (!CanSwing(/*bAllowSolo=*/true) || &Target == this)
	{
		return false;
	}
	const FVector Dir = Planar(Target.GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
	if (Dir.IsNearlyZero())
	{
		return false;
	}
	QueuedPassTarget = &Target;
	QueuedSwing = ESwing::Pass;
	QueuedShotAim = Dir;
	return true;
}

void AHurlingPlayer::BeginAIReception(EHurlReceptionKind Kind, double NowSec, bool bUnderPressure,
	bool bArrivedInAir, float ArrivalHeightCm, const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning)
{
	AIReception.Reset();
	AIReception.Kind = Kind;
	AIReception.ReceivedAtSec = NowSec;
	AIReception.bUnderPressureAtReception = bUnderPressure;
	AIReception.bArrivedInAir = bArrivedInAir;
	AIReception.ArrivalHeightCm = ArrivalHeightCm;
	AIReception.ControlRemainingSec = Tuning.ComputeControlTimeSec(Preset, Kind, bUnderPressure);
	AIReception.DecisionRemainingSec = Kind == EHurlReceptionKind::SetPiece
		? 0.f
		: Tuning.ComputeDecisionTimeSec(Preset, GetAIAwareness());
	AIReception.ActionCooldownSec = 0.f;
}

void AHurlingPlayer::TickAIReception(float DeltaSeconds)
{
	const float Dt = FMath::Max(0.f, DeltaSeconds);
	AIReception.TimeOnBallSec += Dt;
	float Remaining = Dt;
	if (AIReception.ControlRemainingSec > 0.f)
	{
		const float Used = FMath::Min(AIReception.ControlRemainingSec, Remaining);
		AIReception.ControlRemainingSec -= Used;
		Remaining -= Used;
	}
	if (Remaining > 0.f && AIReception.DecisionRemainingSec > 0.f)
	{
		AIReception.DecisionRemainingSec = FMath::Max(0.f, AIReception.DecisionRemainingSec - Remaining);
	}
	if (AIReception.ActionCooldownSec > 0.f)
	{
		AIReception.ActionCooldownSec = FMath::Max(0.f, AIReception.ActionCooldownSec - Dt);
	}
}

bool AHurlingPlayer::IsAIReadyToAct() const
{
	return AIReception.bFirstTimeStrikeApproved
		|| (AIReception.ControlRemainingSec <= 0.f && AIReception.DecisionRemainingSec <= 0.f);
}

void AHurlingPlayer::TickAIScan(float DeltaSeconds, double NowSec, const TArray<TObjectPtr<AHurlingPlayer>>& Teammates,
	const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning, FRandomStream& Rng)
{
	const float Dt = FMath::Max(0.f, DeltaSeconds);
	if (ScanHeadTurnRemainingSec > 0.f)
	{
		ScanHeadTurnRemainingSec = FMath::Max(0.f, ScanHeadTurnRemainingSec - Dt);
	}
	ScannedTeammates.RemoveAll([NowSec, MemorySec = static_cast<double>(Tuning.ScanMemorySec)](const FHurlAIScannedTeammate& Entry)
	{
		return !Entry.Player.IsValid() || (NowSec - Entry.ScannedAtSec) > MemorySec;
	});
	ScanCooldownSec -= Dt;
	if (ScanCooldownSec > 0.f)
	{
		return;
	}
	const FVector Forward = GetActorForwardVector().GetSafeNormal2D();
	const FVector LookDir = Forward.RotateAngleAxis(static_cast<double>(Tuning.ScanHeadTurnAngleDeg * NextScanSide), FVector::UpVector);
	NextScanSide = -NextScanSide;
	const FVector SelfPos = GetActorLocation();
	ScanLookWorldTarget = SelfPos + LookDir * static_cast<double>(Tuning.ScanLookDistanceCm) + FVector(0.0, 0.0, 150.0);
	ScanHeadTurnRemainingSec = Tuning.ScanHeadTurnDurationSec;
	const double CosSweep = FMath::Cos(FMath::DegreesToRadians(Tuning.ScanSweepHalfAngleDeg));
	const double MaxRangeSq = FMath::Square(static_cast<double>(Tuning.ScanMaxRangeCm));
	for (const AHurlingPlayer* Mate : Teammates)
	{
		if (!IsValid(Mate) || Mate == this)
		{
			continue;
		}
		const FVector Delta = Mate->GetActorLocation() - SelfPos;
		if (Delta.SizeSquared2D() > MaxRangeSq)
		{
			continue;
		}
		if (FVector::DotProduct(LookDir, Delta.GetSafeNormal2D()) >= CosSweep)
		{
			RecordScannedTeammate(Mate, NowSec);
		}
	}
	ScanCooldownSec = Rng.FRandRange(Preset.ScanIntervalMinSec, Preset.ScanIntervalMaxSec);
}

void AHurlingPlayer::RecordScannedTeammate(const AHurlingPlayer* Teammate, double NowSec)
{
	if (!IsValid(Teammate) || Teammate == this)
	{
		return;
	}
	for (FHurlAIScannedTeammate& Entry : ScannedTeammates)
	{
		if (Entry.Player.Get() == Teammate)
		{
			Entry.ScannedAtSec = NowSec;
			return;
		}
	}
	ScannedTeammates.Add({Teammate, NowSec});
}

void AHurlingPlayer::HearCall(const AHurlingPlayer& Caller, double NowSec, float HeadTurnSec, float LookHeightCm)
{
	RecordScannedTeammate(&Caller, NowSec);
	ScanLookWorldTarget = Caller.GetActorLocation() + FVector(0.0, 0.0, static_cast<double>(LookHeightCm));
	ScanHeadTurnRemainingSec = FMath::Max(ScanHeadTurnRemainingSec, HeadTurnSec);
}

void AHurlingPlayer::ClearAIScanMemory()
{
	ScannedTeammates.Reset();
	ScanHeadTurnRemainingSec = 0.f;
	ScanCooldownSec = 0.f;
	ScanLookWorldTarget = FVector::ZeroVector;
}

bool AHurlingPlayer::HasRecentlyScanned(const AHurlingPlayer* Teammate, double NowSec, float MemorySec) const
{
	if (!IsValid(Teammate))
	{
		return false;
	}
	for (const FHurlAIScannedTeammate& Entry : ScannedTeammates)
	{
		if (Entry.Player.Get() == Teammate && (NowSec - Entry.ScannedAtSec) <= static_cast<double>(MemorySec)
			&& (NowSec - Entry.ScannedAtSec) >= -0.001)
		{
			return true;
		}
	}
	return false;
}

bool AHurlingPlayer::TryAIShot(const FVector& Direction, float Power, bool bGoal)
{
	if (!CanSwing(/*bAllowSolo=*/true))
	{
		return false;
	}
	ShotPower = Power;
	ShotLoftInput = 0.f;
	bGoalAttempt = bGoal;
	QueuedSwing = ESwing::Shot;
	QueuedShotAim = Direction;
	return true;
}

bool AHurlingPlayer::IsGuarding() const
{
	return bGuarding && RecoveryTime <= 0.f && Contact == HurlingPractice::EContact::None
		&& Swing == ESwing::None && !SoloAge && !IsChargingShot();
}

int32 AHurlingPlayer::GetPassTarget() const
{
	return CanSwing() && !IsChargingShot()
		? HurlingPractice::FindPassGate(Sliotar->GetActorLocation(), DriveDirection) : INDEX_NONE;
}

void AHurlingPlayer::ClearToward(const FVector& Destination)
{
	if (CanSwing(/*bAllowSolo=*/true))
	{
		DriveDirection = (Destination - GetActorLocation()).GetSafeNormal2D();
		QueuedSwing = ESwing::Clearance;
	}
}

void AHurlingPlayer::LoseSliotar()
{
	ShotStartedAt.Reset();
	ThroughStartedAt.Reset();
	QueuedShotAim.Reset();
	QueuedPassTarget.Reset();
	QueuedSwing = ESwing::None;
	QueuedPassKind = EHurlPassKind::Standard;
	AIReception.Reset();
	bSoloSuppressedUntilRelease = false;
	bStrikeFromSolo = false;
	FinishStrike();
	ResetSolo();
}

void AHurlingPlayer::ReceiveContact(const FVector& VelocityDelta, float Recovery)
{
	const float BalanceInv = 1.f / FMath::Max(GetAthleteProfile().BalanceScale, 0.75f);
	RecoveryTime = FMath::Max(RecoveryTime, Recovery * BalanceInv);
	StopStrikeTravel();
	StrikeTravelEndAt = 0.f;
	GetCharacterMovement()->AddImpulse(VelocityDelta * BalanceInv, true);
	const FVector Local = GetActorQuat().UnrotateVector(Planar(VelocityDelta));
	HitAge = 0.f;
	HitSide = FMath::Abs(Local.Y) > FMath::Abs(Local.X) ? 1.f : 0.f;
}

void AHurlingPlayer::ReactToSave(const FVector& ContactPoint, double ParrySide)
{
	SaveSide = GetActorQuat().UnrotateVector(FVector(0, ParrySide, 0)).Y < 0 ? -1.0 : 1.0;
	SaveHeight = FMath::Clamp(ContactPoint.Z - GetActorLocation().Z - 30.0, -40.0, 48.0);
	SaveTime = SavePoseDuration;
	if (FMath::Abs(SaveSide) > 0.5)
	{
		FHurlingSkillQuery Query;
		Query.Category = TEXT("Keeper");
		Query.RelativeAngleDeg = SaveSide < 0.0 ? -75.f : 75.f;
		Query.BallHeightCm = static_cast<float>(ContactPoint.Z);
		Query.SpeedCmS = static_cast<float>(GetVelocity().Size2D());
		if (const FHurlingSkillEntry* Dive = FHurlingSkillLibrary::Get().ChooseSkill(Query))
		{
			StartSkillOverlay(Dive, 1.f, false, ContactPoint, false);
		}
	}
	if (FMath::Abs(GetActorLocation().Y + ParrySide * 70) < HurlingPractice::GoalHalfWidth - 30)
	{
		GetCharacterMovement()->AddImpulse(FVector(0, ParrySide * 295.0, 0), true);
	}
}

void AHurlingPlayer::CelebrateScore(bool bGoal)
{
	ReactionClip = bGoal ? EHurlerClip::CelebrateGoal : EHurlerClip::CelebratePoint;
	ReactionAge = 0.f;
}

void AHurlingPlayer::Concede()
{
	ReactionClip = EHurlerClip::Dejected;
	ReactionAge = 0.f;
}

void AHurlingPlayer::GatherSliotar()
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	if (Anim && Anim->CanPlay(EHurlerClip::KeeperGather))
	{
		ReactionClip = EHurlerClip::KeeperGather;
		ReactionAge = 0.f;
		ScoopAge = 10.f;
	}
}

void AHurlingPlayer::StartSkillOverlay(const FHurlingSkillEntry* Entry, float LowerWeight, bool bLoop,
	const FVector& InterceptWorld, bool bUseReachWarp)
{
	if (!Entry || !Entry->GetSequence())
	{
		return;
	}
	ActiveSkillEntry = Entry;
	ActiveSkillAge = 0.f;
	ActiveSkillLower = FMath::Clamp(LowerWeight, 0.f, 1.f);
	bActiveSkillLoop = bLoop || Entry->bLoop;
	bActiveSkillReachWarp = bUseReachWarp;
	ActiveBallInterceptWorld = InterceptWorld;
}

void AHurlingPlayer::ClearSkillOverlay()
{
	ActiveSkillEntry = nullptr;
	ActiveSkillAge = 0.f;
	bActiveSkillLoop = false;
	bActiveSkillReachWarp = false;
}

bool AHurlingPlayer::IsHighBallOverhead(FVector* OutInterceptWorld) const
{
	if (!Sliotar || HasSliotar())
	{
		return false;
	}
	const ESliotarState BallState = Sliotar->GetState();
	if (BallState != ESliotarState::Pass && BallState != ESliotarState::Loose && BallState != ESliotarState::Shot)
	{
		return false;
	}
	const FVector BallPos = Sliotar->GetActorLocation();
	const FVector BallVel = Sliotar->GetFlightVelocity();
	const FVector PlayerPos = GetActorLocation();
	FVector InterceptWorld = BallPos;
	float TimeToIntercept = 0.f;
	const bool bPredicted = HurlingBallWarper::PredictBallIntercept(
		BallPos, BallVel, static_cast<float>(GetWorld()->GetGravityZ()),
		PlayerPos + FVector(0.0, 0.0, 120.0), 340.f, InterceptWorld, TimeToIntercept,
		Planar(GetVelocity()), 0.04f, 0.48f);
	if (bPredicted && InterceptWorld.Z > HurlingPractice::StandingCatchCeilingZ
		&& InterceptWorld.Z <= HurlingPractice::HighFieldCeilingZ + 25.0)
	{
		if (OutInterceptWorld) { *OutInterceptWorld = InterceptWorld; }
		return true;
	}
	if (BallPos.Z > HurlingPractice::StandingCatchCeilingZ - 12.0
		&& BallPos.Z <= HurlingPractice::HighFieldCeilingZ + 20.0
		&& FVector::DistSquared2D(BallPos, PlayerPos) <= FMath::Square(320.0))
	{
		if (OutInterceptWorld) { *OutInterceptWorld = BallPos; }
		return true;
	}
	return false;
}

bool AHurlingPlayer::TryJumpCatch(const FVector& TargetWorld)
{
	if (HasSliotar() || IsHighFieldLeaping() || JumpCatchCooldown > 0.f || RecoveryTime > 0.f
		|| Contact != HurlingPractice::EContact::None || Swing != ESwing::None
		|| (PracticeMode && PracticeMode->IsPlayStopped())
		|| !GetCharacterMovement()->IsMovingOnGround())
	{
		return false;
	}
	HighFieldLeapRemaining = 0.72f;
	JumpCatchCooldown = 0.95f;
	LaunchCharacter(FVector(0.0, 0.0, 385.0), false, true);
	const FVector Target = TargetWorld.IsNearlyZero()
		? GetActorLocation() + GetActorForwardVector() * 45.0 + FVector(0.0, 0.0, 145.0) : TargetWorld;
	if (const FHurlingSkillEntry* LeapSkill = FHurlingSkillLibrary::Get().FindById(TEXT("Skill_Catch_HighLeap")))
	{
		StartSkillOverlay(LeapSkill, 1.f, false, Target, true);
	}
	else
	{
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
		if (Anim && Anim->CanPlay(EHurlerClip::CatchHighField))
		{
			ReactionClip = EHurlerClip::CatchHighField;
			ReactionAge = 0.f;
		}
	}
	return true;
}

void AHurlingPlayer::NotifyPassCatch(bool bWasLeaping, const FVector& CatchWorld)
{
	// If the player ALREADY leapt anticipatorily to field a high ball, let the active leap finish landing cleanly
	// instead of magically re-launching a jump AFTER receiving the sliotar.
	if (bWasLeaping)
	{
		ScoopAge = 10.f;
		return;
	}
	const FVector WorldAt = CatchWorld.IsNearlyZero() ? (Sliotar ? Sliotar->GetActorLocation() : GetActorLocation() + FVector(0, 0, 110)) : CatchWorld;
	const FVector Local = GetActorQuat().UnrotateVector(WorldAt - GetActorLocation());
	const float RelAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Local.Y, FMath::Max(Local.X, 25.0))));
	FHurlingSkillQuery Query;
	Query.Category = TEXT("Catch");
	Query.RelativeAngleDeg = RelAngleDeg;
	// Clamp grounded catches strictly inside the standing band so normal catches never trigger HighLeap.
	Query.BallHeightCm = FMath::Clamp(static_cast<float>(WorldAt.Z), 30.f, 180.f);
	Query.SpeedCmS = static_cast<float>(GetVelocity().Size2D());
	if (const FHurlingSkillEntry* Skill = FHurlingSkillLibrary::Get().ChooseSkill(Query))
	{
		if (Skill->Id != TEXT("Skill_Catch_HighLeap"))
		{
			StartSkillOverlay(Skill, 0.25f, false, WorldAt, true);
		}
	}
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	if (Anim && Anim->CanPlay(EHurlerClip::ReceiveCatch))
	{
		ReactionClip = EHurlerClip::ReceiveCatch;
		ReactionAge = 0.f;
		ScoopAge = 10.f;
	}
}

void AHurlingPlayer::NotifyHookAttempt(bool bFromBehind)
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	const EHurlerClip Clip = bFromBehind ? EHurlerClip::HookBehind : EHurlerClip::BlockHook;
	if (Anim && Anim->CanPlay(Clip))
	{
		ReactionClip = Clip;
		ReactionAge = 0.f;
	}
}

bool AHurlingPlayer::StartContact(HurlingPractice::EContact Action)
{
	if (!PracticeMode || !PracticeMode->IsContactDrill() || PracticeMode->IsPlayStopped() || Contact != HurlingPractice::EContact::None
		|| RecoveryTime > 0.f || Swing != ESwing::None || SoloAge || IsChargingShot() || QueuedSwing != ESwing::None
		|| PracticeMode->GetReadySetPiece() != HurlingMatch::ERestart::None)
	{
		return false;
	}
	// The stance is latched at the press: the tackle action itself breaks the jockey.
	bContactFromJockey = IsJockeySet();
	Contact = Action;
	ContactAge = 0.f;
	ContactMomentum = Planar(GetVelocity());
	bContactPending = true;
	ContactClip = ContactMomentum.SizeSquared() > FMath::Square(static_cast<double>(UHurlTackleTuning::GetDefault().ChargeMinSpeedCmS))
		? EHurlerClip::ShoulderCharge : EHurlerClip::Nudge;
	// A press at a rival carrier in reach is a tackle attempt, whatever he has done with the sliotar by the time it lands.
	ContactTarget.Reset();
	ContactTackleKind = EHurlTackleKind::None;
	if (const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr; Carrier && Carrier->IsHome() != IsHome())
	{
		const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
		const FVector Offset = Carrier->GetActorLocation() - GetActorLocation();
		const double Reach = Action == HurlingPractice::EContact::Shoulder ? Tackle.ShoulderReachCm : Tackle.StickReachCm;
		if (Offset.Size2D() <= Reach && FMath::Abs(Offset.Z) <= Tackle.MaxVerticalSeparationCm)
		{
			ContactTarget = Carrier;
		}
	}
	if (Action == HurlingPractice::EContact::Poke)
	{
		// The animation previews the tackle the ball state calls for; the state is checked again when it lands.
		const AHurlingPlayer* Target = nullptr;
		bool bInReach = false;
		const EHurlTackleKind Kind = PreviewStickTackle(Target, bInReach);
		ContactTackleKind = Kind;
		ContactClip = Kind == EHurlTackleKind::Hook ? EHurlerClip::HookBehind
			: Kind == EHurlTackleKind::Block ? EHurlerClip::BlockHook : EHurlerClip::PokeTackle;
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
		if (Anim && !Anim->CanPlay(ContactClip))
		{
			ContactClip = EHurlerClip::PokeTackle;
		}
	}
	return true;
}

EHurlTackleBallState AHurlingPlayer::GetTackleBallState() const
{
	if (!HasSliotar())
	{
		return EHurlTackleBallState::Loose;
	}
	// A committed strike (popped off the bas, or the wind-up and toss from the hand) can be hooked or blocked.
	if (bPopUpStrike || (bReleasePending && !bHandPassSwing && HurlerMotion::EventTime(SwingClip, TEXT("toss_start"), -1.f) >= 0.f))
	{
		return EHurlTackleBallState::StrikeToss;
	}
	const auto& Timing = SoloTiming();
	if (SoloAge && *SoloAge >= Timing.Release && *SoloAge < Timing.Catch)
	{
		return EHurlTackleBallState::OnHurley;
	}
	return EHurlTackleBallState::InHand;
}

float AHurlingPlayer::GetStrikeTimeToContactSec() const
{
	if (bReleasePending && !bHandPassSwing)
	{
		return StrikeRealSeconds(StrikeAge, StrikeContactAt);
	}
	if (bPopUpStrike && Swing == ESwing::None)
	{
		return FMath::Max(PopUpLead - PopUpElapsed, 0.f) + PopUpStrikeLead;
	}
	return -1.f;
}

float AHurlingPlayer::GetTimeToBasContactSec() const
{
	if (!SoloAge)
	{
		return -1.f;
	}
	const auto& Timing = SoloTiming();
	const float Age = *SoloAge;
	if (Age < Timing.Balance)
	{
		return Timing.Balance - Age;
	}
	if (Age == Timing.Balance && SoloRhythm.bActive && SoloRhythm.CurrentCadenceHz > UE_KINDA_SMALL_NUMBER)
	{
		// The sliotar bounces on the bas: it next sits on the wood at the end of the current tap.
		return (1.f - SoloRhythm.Phase) / SoloRhythm.CurrentCadenceHz;
	}
	return Age == Timing.Balance ? 0.f : -1.f;
}

float AHurlingPlayer::GetTackleTimingErrorSec(EHurlTackleKind Kind) const
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	switch (Kind)
	{
	case EHurlTackleKind::Flick:
	{
		if (!SoloAge)
		{
			return 0.f;
		}
		const auto& Timing = SoloTiming();
		const float Age = *SoloAge;
		if (Age < Timing.Balance)
		{
			return Age - Timing.Balance;
		}
		if (Age > Timing.Balance)
		{
			// On its way back to the hand: the flick is late.
			return Age - Timing.Balance;
		}
		if (SoloRhythm.bActive && SoloRhythm.CurrentCadenceHz > UE_KINDA_SMALL_NUMBER)
		{
			// Best when the bouncing sliotar sits on the bas: early before the bounce lands, late after it leaves.
			return SoloRhythm.Phase <= .5f ? SoloRhythm.Phase / SoloRhythm.CurrentCadenceHz
				: (SoloRhythm.Phase - 1.f) / SoloRhythm.CurrentCadenceHz;
		}
		return 0.f;
	}
	case EHurlTackleKind::Hook:
	case EHurlTackleKind::Block:
	{
		const float ToContact = GetStrikeTimeToContactSec();
		return ToContact < 0.f ? Tackle.IdealWindowSec + Tackle.TimingFalloffSec : Tackle.GetIdealLeadSec(Kind) - ToContact;
	}
	default:
		return 0.f;
	}
}

EHurlTackleKind AHurlingPlayer::PreviewStickTackle(const AHurlingPlayer*& OutTarget, bool& bOutInReach) const
{
	OutTarget = nullptr;
	bOutInReach = false;
	const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr;
	if (!Carrier || Carrier == this || Carrier->IsHome() == IsHome())
	{
		return EHurlTackleKind::None;
	}
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FVector Offset = GetActorLocation() - Carrier->GetActorLocation();
	const double Distance = Offset.Size2D();
	if (Distance > Tackle.PreviewRangeCm)
	{
		return EHurlTackleKind::None;
	}
	OutTarget = Carrier;
	bOutInReach = Distance <= Tackle.StickReachCm && FMath::Abs(Offset.Z) <= Tackle.MaxVerticalSeparationCm;
	return Tackle.SelectStickTackle(Carrier->GetTackleBallState(),
		HurlTackle::ApproachAngleDeg(Carrier->GetActorForwardVector(), Offset));
}

bool AHurlingPlayer::IsJockeying() const
{
	return bJockeyInput && IsPlayerControlled() && !HasSliotar() && RecoveryTime <= 0.f && Contact == HurlingPractice::EContact::None
		&& Swing == ESwing::None && !SoloAge;
}

bool AHurlingPlayer::IsJockeySet() const
{
	return JockeyHeldSec >= UHurlTackleTuning::GetDefault().JockeySetSec;
}

void AHurlingPlayer::PlayTackleClip(EHurlerClip Clip)
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	if (Contact != HurlingPractice::EContact::None)
	{
		if (Anim && Anim->CanPlay(Clip))
		{
			ContactClip = Clip;
		}
	}
	else
	{
		PlayReaction(Clip);
	}
}

void AHurlingPlayer::PlayReaction(EHurlerClip Clip)
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	if (Anim && Anim->CanPlay(Clip))
	{
		ReactionClip = Clip;
		ReactionAge = 0.f;
	}
}

float AHurlingPlayer::GetShotPower() const
{
	return IsChargingShot()
		? UHurlStrikeTuning::GetDefault().ChargeFromHeldSeconds(GetWorld()->GetTimeSeconds() - *ShotStartedAt)
		: 0.f;
}

void AHurlingPlayer::BeginSoloInput()
{
	bSoloHeld = true;
	bSoloSuppressedUntilRelease = false;
	if (!TrySolo() && HasSliotar())
	{
		InputBuffer.Queue(EBufferedAction::Solo, GetWorld()->GetTimeSeconds());
	}
}

bool AHurlingPlayer::TrySolo()
{
	if (!CanSwing() || IsChargingShot() || IsChargingThroughBall() || (PracticeMode && PracticeMode->IsSetPieceTaker(*this))
		|| Sliotar->GetState() != ESliotarState::Carried)
	{
		return false;
	}
	const EHurlerClip Pickup = bScoopRun ? EHurlerClip::ScoopGroundRun : EHurlerClip::ScoopGroundStand;
	if (ScoopAge < HurlerMotion::EventTime(Pickup, TEXT("catch"), .40f))
	{
		return false;
	}
	const auto* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	if (!Anim || !Anim->HasClip(EHurlerClip::SoloRun) || SoloFaceInGrip.IsNearlyZero())
	{
		ShowCue(TEXT("The solo-run animation is unavailable."));
		return false;
	}
	SoloAge = 0.f;
	SoloBalanceSec = 0.f;
	AISoloHoldRemaining = IsPlayerControlled() ? 0.f : UHurlAITuning::GetDefault().AISoloHoldDurationSec;
	PracticeCue.Reset();
	return true;
}

bool AHurlingPlayer::CanReturnSoloToHand() const
{
	return !PracticeMode || PracticeMode->GetHandReturnsLeft(*this) != 0;
}

bool AHurlingPlayer::CanHandPassTo(const AHurlingPlayer* Receiver) const
{
	const auto* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	return Receiver && Anim && Anim->HasClip(EHurlerClip::HandPass) && PracticeMode
		&& !PracticeMode->IsSetPieceTaker(*this)
		&& (!PracticeMode->IsMatch() || UHurlHandlingTuning::GetDefault().Rules.bAllowHandPass)
		&& FVector::DistSquared2D(GetActorLocation(), Receiver->GetActorLocation()) <= FMath::Square(HandPassRange);
}

void AHurlingPlayer::StartPopUpStrike()
{
	const UHurlHandlingTuning& Handling = UHurlHandlingTuning::GetDefault();
	PopUpStartLocal = CarryMeshTransform().InverseTransformPosition(CarryPosition());
	bPopUpRun = Planar(GetVelocity()).Size() > RunStrikeSpeed;
	const EHurlerClip Clip = StrikeClip(QueuedSwing, bPopUpRun, false);
	const float Entry = QueuedSwing == ESwing::Shot ? StrikeReadyPose(Clip, ShotPower) : 0.f;
	PopUpStrikeLead = FMath::Max(HurlerMotion::EventTime(Clip, TEXT("contact"), .29f) - Entry, 0.f) / StrikeRate;
	// The tap-up fills the time the strike's wind-up does not, so input-to-contact stays on target.
	PopUpLead = FMath::Max(Handling.SoloPopUpMinLeadSec, Handling.SoloStrikeContactSec - PopUpStrikeLead);
	PopUpContactLocal = HurlerMotion::ContactPoint(Clip, FVector(-20, 70, 100));
	PopUpElapsed = 0.f;
	bPopUpStrike = bStrikeFromSolo = true;
	bSoloBasContact = true;
}

void AHurlingPlayer::NotifyHandReturnsExhausted()
{
	// A return taken only to release the ball (e.g. a hand pass off the solo) needs no warning.
	if (!IsPlayerControlled() || Swing != ESwing::None || QueuedSwing != ESwing::None)
	{
		return;
	}
	ShowCue(TEXT("Last hand return used. Hold RB to solo; B or A then plays it off the hurley."));
	const UHurlHandlingTuning& Handling = UHurlHandlingTuning::GetDefault();
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		PC->PlayDynamicForceFeedback(Handling.LastReturnRumbleIntensity, Handling.LastReturnRumbleDurationSec, true, true, true, true);
	}
}

void AHurlingPlayer::AdvanceSolo(float DeltaSeconds)
{
	if (!SoloAge)
	{
		return;
	}
	if (!HasSliotar() || (PracticeMode && PracticeMode->IsPlayStopped()))
	{
		LoseSliotar();
		return;
	}
	float& Age = SoloAge.GetValue();
	const auto& Timing = SoloTiming();
	const UHurlHandlingTuning& Handling = UHurlHandlingTuning::GetDefault();
	const bool bCanReturn = CanReturnSoloToHand();
	if (!bPopUpStrike && QueuedSwing != ESwing::None && Age <= Timing.Balance)
	{
		// A hand pass still has to come back to the hand; everything else is played straight off the hurley.
		const bool bCatchForHandPass = QueuedSwing == ESwing::Pass && QueuedPassKind == EHurlPassKind::Standard
			&& bCanReturn && PracticeMode && PracticeMode->IsContactDrill()
			&& CanHandPassTo(QueuedPassTarget.IsValid() ? QueuedPassTarget.Get()
				: PracticeMode->FindReceiver(*this, QueuedShotAim.Get(DriveDirection)));
		if (Age < Timing.Release)
		{
			// The sliotar never left the hand.
			bStrikeFromSolo = false;
			ResetSolo();
			return;
		}
		if (!bCatchForHandPass)
		{
			StartPopUpStrike();
		}
	}
	if (bPopUpStrike)
	{
		PopUpElapsed += DeltaSeconds;
		if (PopUpElapsed >= PopUpLead)
		{
			// Tick begins the queued strike this frame; the sliotar's flight carries on into it.
			ResetSolo();
		}
		return;
	}
	if (Age < Timing.Balance)
	{
		Age = FMath::Min(Age + DeltaSeconds, Timing.Balance);
		bSoloBasContact = Age == Timing.Balance;
		return;
	}
	// With no legal return left the catch input does nothing: the sliotar stays on the bas until it is struck.
	const bool bKeepSoloHeld = !bCanReturn || IsChargingShot() || IsChargingThroughBall() || (QueuedSwing == ESwing::None && (IsPlayerControlled()
		? ((bSoloHeld || bSoloInputHeld) && !bSoloSuppressedUntilRelease)
		: (AISoloHoldRemaining > 0.f)));
	if (Age == Timing.Balance && bKeepSoloHeld)
	{
		SoloBalanceSec += DeltaSeconds;
		AISoloHoldRemaining = FMath::Max(0.f, AISoloHoldRemaining - DeltaSeconds);
		SoloRhythm.Advance(DeltaSeconds, static_cast<float>(Planar(GetVelocity()).Size()), true);
		if (SoloRhythm.bTapContactThisFrame)
		{
			bSoloBasContact = true;
		}
		return;
	}
	SoloRhythm.Advance(DeltaSeconds, 0.f, false);
	const bool bActionAfterCatch = IsChargingShot() || IsShotCommitted() || QueuedSwing != ESwing::None;
	if (bActionAfterCatch && Age < Timing.Catch)
	{
		// Crisp flick off the bas into the hand so a hand pass (or an action begun on the return) feels immediate.
		Age = FMath::Min(Age + DeltaSeconds * Handling.SoloReturnFlickRate, Timing.Catch);
		return;
	}
	Age += DeltaSeconds * (bActionAfterCatch ? Handling.SoloReturnFlickRate : 1.f);
	if (bActionAfterCatch || Age >= Timing.End)
	{
		ResetSolo();
	}
}

void AHurlingPlayer::ResetSolo()
{
	SoloAge.Reset();
	SoloRhythm.Reset();
	if (ActiveSkillEntry && ActiveSkillEntry->Category == TEXT("Solo"))
	{
		ClearSkillOverlay();
	}
	AISoloHoldRemaining = 0.f;
	SoloBalanceSec = 0.f;
	bSoloHeld = bSoloBasContact = false;
}

bool AHurlingPlayer::TryStrikeFeint()
{
	if (!IsChargingShot() || !HasSliotar())
	{
		return false;
	}
	if (!FeintState.TryTriggerStrikeFeint(true, DriveDirection, GetActorForwardVector(), GetActorRightVector()))
	{
		return false;
	}
	ShotStartedAt.Reset();
	QueuedSwing = ESwing::None;
	const FHurlingSkillEntry* FeintSkill = FHurlingSkillLibrary::Get().FindById(FeintState.GetSkillId());
	if (!FeintSkill)
	{
		FHurlingSkillQuery Query;
		Query.Category = TEXT("Feint");
		Query.RelativeAngleDeg = FeintState.GetSide() < 0 ? -45.f : 45.f;
		FeintSkill = FHurlingSkillLibrary::Get().ChooseSkill(Query);
	}
	if (FeintSkill)
	{
		StartSkillOverlay(FeintSkill, 0.85f, false);
	}
	GetCharacterMovement()->AddImpulse(FeintState.GetBurstVelocity(), true);
	ShowCue(TEXT("Dummy feint!"));
	return true;
}

bool AHurlingPlayer::TickJostleWith(AHurlingPlayer& Defender, float DeltaSeconds)
{
	if (!HasSliotar() || (PracticeMode && PracticeMode->IsPlayStopped()))
	{
		return false;
	}
	bJostledThisTick = true;
	const FHurlingJostleOutput Out = JostleState.UpdateJostle(
		DeltaSeconds,
		GetActorLocation(), GetVelocity(), GetActorForwardVector(),
		Defender.GetActorLocation(), Defender.GetVelocity(),
		GetAthleteProfile().BalanceScale, Defender.GetAthleteProfile().BalanceScale,
		true);
	if (!Out.bEngaged)
	{
		if (ActiveSkillEntry && ActiveSkillEntry->Category == TEXT("Jostle"))
		{
			ClearSkillOverlay();
		}
		return false;
	}
	GetCharacterMovement()->AddImpulse(Out.CarrierLateralImpulse * DeltaSeconds * 12.f, true);
	Defender.GetCharacterMovement()->AddImpulse(Out.DefenderLateralImpulse * DeltaSeconds * 12.f, true);
	if (Swing == ESwing::None && !SoloAge && !FeintState.IsActive()
		&& (!ActiveSkillEntry || ActiveSkillEntry->Category != TEXT("Jostle")))
	{
		FHurlingSkillQuery Query;
		Query.Category = TEXT("Jostle");
		Query.RelativeAngleDeg = Out.JostleSide < 0 ? -70.f : 70.f;
		if (const FHurlingSkillEntry* JostleSkill = FHurlingSkillLibrary::Get().ChooseSkill(Query))
		{
			StartSkillOverlay(JostleSkill, 0.25f, true);
		}
	}
	if (Out.bDispossessed && Sliotar)
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			++Stats->JostleSpills;
		}
		ReceiveContact(Out.CarrierLateralImpulse * 1.4f, FMath::Max(Out.StaggerDuration, 0.55f));
		Sliotar->MarkTouch(Defender);
		const FVector SpillDir = (Defender.GetActorForwardVector() + Out.CarrierLateralImpulse.GetSafeNormal2D()).GetSafeNormal2D();
		Sliotar->KnockLoose(Sliotar->GetActorLocation(), SpillDir * 440.0 + FVector(0.0, 0.0, 125.0), &Defender);
		Defender.AITackleCooldown = FMath::Max(Defender.AITackleCooldown, 1.0f);
		ShowCue(TEXT("Dispossessed in shoulder battle!"));
		return true;
	}
	return false;
}

bool AHurlingPlayer::TickAITackle(const AHurlingPlayer& Carrier, float DeltaSeconds, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng)
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FVector Offset = GetActorLocation() - Carrier.GetActorLocation();
	const float Distance = static_cast<float>(Offset.Size2D());
	// A marker tracking the carrier closely settles into his jockey, as LT does for the human, but only at the jockey's pace:
	// a chaser running in at full tilt is not set.
	JockeyHeldSec = Distance <= UHurlAITuning::GetDefault().AIDefenderJockeyDistCm && Planar(GetVelocity()).Size() <= Tackle.JockeyMaxSpeedCmS
		? JockeyHeldSec + DeltaSeconds : 0.f;
	if (AITackleCooldown > 0.f || RecoveryTime > 0.f || Contact != HurlingPractice::EContact::None || !Carrier.HasSliotar())
	{
		AIPlannedTackle = EHurlTackleKind::None;
		AIEngagedSec = 0.f;
		return false;
	}
	FHurlAITackleInput In;
	In.BallState = Carrier.GetTackleBallState();
	In.DistanceCm = Distance;
	In.ApproachAngleDeg = HurlTackle::ApproachAngleDeg(Carrier.GetActorForwardVector(), Offset);
	In.ClosingSpeedCmS = static_cast<float>(FVector::DotProduct(Planar(GetVelocity()), -Offset.GetSafeNormal2D()));
	In.EngagedSec = AIEngagedSec;
	In.TelegraphSec = Preset.TackleTelegraphSec;
	// Once he has committed to a hook or block he sees it through; before that he only swings at a toss he can still reach.
	const bool bStrikePlanned = AIPlannedTackle == EHurlTackleKind::Hook || AIPlannedTackle == EHurlTackleKind::Block;
	In.StrikeTimeToContactSec = bStrikePlanned ? -1.f : Carrier.GetStrikeTimeToContactSec();
	In.ReactionSec = Tackle.ComputeAIReactionSec(Preset.SkillFactor);
	AIEngagedSec = Distance <= Tackle.StickReachCm * Tackle.AIStickReachFrac ? AIEngagedSec + DeltaSeconds : 0.f;
	const EHurlTackleKind Kind = Tackle.ChooseAITackle(In);
	if (Kind == EHurlTackleKind::None)
	{
		AIPlannedTackle = EHurlTackleKind::None;
		return false;
	}
	const bool bStrikeKind = Kind == EHurlTackleKind::Hook || Kind == EHurlTackleKind::Block;
	if (bStrikePlanned && bStrikeKind)
	{
		// Moving round the striker turns a hook into a block (or back): the same swing, on the same timing.
		AIPlannedTackle = Kind;
	}
	else if (AIPlannedTackle != Kind)
	{
		// Plan the press so the tackle lands at its ideal instant, give or take this skill's timing error (fixed draws).
		const float Error = Tackle.SampleAITimingErrorSec(Preset.SkillFactor, Rng);
		float ToIdeal = 0.f;
		if (Kind == EHurlTackleKind::Flick)
		{
			ToIdeal = FMath::Max(Carrier.GetTimeToBasContactSec(), 0.f);
		}
		else if (Kind == EHurlTackleKind::Hook || Kind == EHurlTackleKind::Block)
		{
			ToIdeal = Carrier.GetStrikeTimeToContactSec() - Tackle.GetIdealLeadSec(Kind);
		}
		AIPlannedTackle = Kind;
		AIPlannedTackleIn = Kind == EHurlTackleKind::Shoulder ? 0.f : FMath::Max(ToIdeal - Tackle.ContactDelaySec + Error, 0.f);
		if (Kind == EHurlTackleKind::Hook || Kind == EHurlTackleKind::Block)
		{
			// He reads the toss before he can react to it.
			AIPlannedTackleIn = FMath::Max(AIPlannedTackleIn, Tackle.ComputeAIReactionSec(Preset.SkillFactor));
		}
	}
	AIPlannedTackleIn -= DeltaSeconds;
	if (AIPlannedTackleIn > 0.f)
	{
		return false;
	}
	AIPlannedTackle = EHurlTackleKind::None;
	if (StartContact(Kind == EHurlTackleKind::Shoulder ? HurlingPractice::EContact::Shoulder : HurlingPractice::EContact::Poke))
	{
		AITackleCooldown = Preset.TackleCooldownSec;
		AIEngagedSec = 0.f;
		return true;
	}
	return false;
}

void AHurlingPlayer::ResetAITackle()
{
	AIPlannedTackle = EHurlTackleKind::None;
	AIPlannedTackleIn = 0.f;
	AIEngagedSec = 0.f;
	if (!IsPlayerControlled())
	{
		JockeyHeldSec = 0.f;
	}
}

HurlingPractice::EStrikeStance AHurlingPlayer::GetCurrentStrikeStance() const
{
	if (bStrikeFromSolo || SoloAge.IsSet())
	{
		return HurlingPractice::EStrikeStance::SoloRun;
	}
	const float CurrentSpeed = Swing != ESwing::None ? StrikeLaunchSpeed : static_cast<float>(Planar(GetVelocity()).Size());
	if (CurrentSpeed >= 580.f)
	{
		return HurlingPractice::EStrikeStance::SoloRun;
	}
	return CurrentSpeed >= 220.f ? HurlingPractice::EStrikeStance::Running : HurlingPractice::EStrikeStance::Planted;
}

void AHurlingPlayer::ProcessInputBuffer()
{
	const double Now = GetWorld()->GetTimeSeconds();
	const EBufferedAction Pending = InputBuffer.Peek(Now);
	if (Pending == EBufferedAction::None)
	{
		return;
	}
	bool bConsumed = false;
	switch (Pending)
	{
	case EBufferedAction::Pass:
		if (CanSwing() && !IsChargingShot() && !IsChargingThroughBall()) { InputBuffer.Consume(Pending, Now); Pass(); bConsumed = true; }
		break;
	case EBufferedAction::Solo:
		if (TrySolo()) { InputBuffer.Consume(Pending, Now); bConsumed = true; }
		break;
	case EBufferedAction::Scoop:
		if (Sliotar && (Sliotar->GetState() == ESliotarState::Loose || (Sliotar->GetCarrier() && Sliotar->GetCarrier()->IsHome() != IsHome())))
		{
			InputBuffer.Consume(Pending, Now); Scoop(); bConsumed = true;
		}
		break;
	case EBufferedAction::Shoulder:
		// A buffered Y only shoulders off the ball; with the sliotar, Y is the through ball.
		if (!HasSliotar() && StartContact(HurlingPractice::EContact::Shoulder)) { InputBuffer.Consume(Pending, Now); bConsumed = true; }
		break;
	default:
		break;
	}
	(void)bConsumed;
}

void AHurlingPlayer::Pass()
{
	if (IsChargingShot())
	{
		if (TryStrikeFeint())
		{
			return;
		}
	}
	if (IsChargingThroughBall())
	{
		return;
	}
	if (CanSwing(/*bAllowSolo=*/true) && !IsChargingShot())
	{
		// LB + A in open play is the lob; LB stays the goal modifier for B and the low-drive modifier on restarts.
		const bool bLob = IsGoalModifierHeld() && PracticeMode && PracticeMode->IsContactDrill() && !PracticeMode->IsSetPieceTaker(*this);
		if (!bLob && PracticeMode && PracticeMode->IsContactDrill() && !PracticeMode->IsSetPieceTaker(*this)
			&& !PracticeMode->FindReceiver(*this, DriveDirection))
		{
			ShowCue(TEXT("Aim toward your teammate to pass."));
			return;
		}
		if (SoloAge.IsSet())
		{
			bStrikeFromSolo = true;
			bSoloSuppressedUntilRelease = true;
			ReleaseSoloInput();
		}
		QueuedSwing = ESwing::Pass;
		QueuedPassKind = bLob ? EHurlPassKind::Lob : EHurlPassKind::Standard;
	}
	else if (HasSliotar())
	{
		InputBuffer.Queue(EBufferedAction::Pass, GetWorld()->GetTimeSeconds());
	}
}

void AHurlingPlayer::PressThroughBall()
{
	// Phase 6: Y is only ever the through ball; the shoulder is B off the ball.
	if (!HasSliotar())
	{
		return;
	}
	// With the sliotar, Y never shoulders: it charges a through ball in open play and does nothing elsewhere.
	if (!PracticeMode || !PracticeMode->IsContactDrill() || PracticeMode->IsSetPieceTaker(*this)
		|| !CanSwing(/*bAllowSolo=*/true) || IsChargingShot() || IsChargingThroughBall())
	{
		return;
	}
	if (SoloAge.IsSet())
	{
		bStrikeFromSolo = true;
		bSoloSuppressedUntilRelease = true;
	}
	ReleaseSoloInput();
	ThroughStartedAt = GetWorld()->GetTimeSeconds();
}

float AHurlingPlayer::GetThroughBallPower() const
{
	return IsChargingThroughBall()
		? UHurlPassingTuning::GetDefault().ThroughChargeFromHeldSeconds(GetWorld()->GetTimeSeconds() - *ThroughStartedAt)
		: 0.f;
}

void AHurlingPlayer::ReleaseThroughBall()
{
	if (!IsChargingThroughBall())
	{
		return;
	}
	ThroughPower = GetThroughBallPower();
	ThroughStartedAt.Reset();
	if (!PracticeMode || !CanSwing(/*bAllowSolo=*/true))
	{
		return;
	}
	const auto* ViewController = Cast<AHurlingPracticeController>(GetController());
	ThroughAssist = ViewController ? ViewController->GetPassAssist() : EHurlPassAssist::Assisted;
	// Assisted and Semi lock onto the best runner in the stick direction; Manual (or nobody there) plays it into space.
	AHurlingPlayer* Runner = ThroughAssist == EHurlPassAssist::Manual ? nullptr : PracticeMode->FindThroughBallReceiver(*this, DriveDirection);
	if (SoloAge.IsSet())
	{
		bStrikeFromSolo = true;
		bSoloSuppressedUntilRelease = true;
	}
	QueuedSwing = ESwing::Pass;
	QueuedPassKind = EHurlPassKind::Through;
	QueuedPassTarget = Runner;
	QueuedShotAim = DriveDirection;
	PracticeMode->BeginPassRun(*this, Runner);
}

void AHurlingPlayer::ResumeThroughCharge(double StartedAt)
{
	FinishStrike();
	if (PracticeMode && PracticeMode->IsContactDrill() && !PracticeMode->IsSetPieceTaker(*this) && CanSwing() && !IsChargingShot())
	{
		ThroughStartedAt = StartedAt;
	}
}

void AHurlingPlayer::QueueReceivedThroughBall(double HeldSec)
{
	ResumeThroughCharge(GetWorld()->GetTimeSeconds() - FMath::Max(HeldSec, 0.0));
	if (IsChargingThroughBall())
	{
		ShowCue(TEXT("First-time through ball."));
		ReleaseThroughBall();
	}
}

void AHurlingPlayer::BeginShot()
{
	if (CanSwing(/*bAllowSolo=*/true) && !IsChargingShot() && !IsChargingThroughBall())
	{
		if (SoloAge.IsSet())
		{
			bStrikeFromSolo = true;
			bSoloSuppressedUntilRelease = true;
		}
		ReleaseSoloInput();
		ShotStartedAt = GetWorld()->GetTimeSeconds();
	}
}

bool AHurlingPlayer::IsGoalModifierHeld() const
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	return PC && (PC->IsInputKeyDown(EKeys::Gamepad_LeftShoulder) || PC->IsInputKeyDown(EKeys::Q));
}

void AHurlingPlayer::EndShot()
{
	if (IsChargingShot())
	{
		ShotPower = GetShotPower();
		ShotLoftInput = StrikeLoftInput;
		bGoalAttempt = IsGoalModifierHeld()
			|| (PracticeMode && PracticeMode->IsSetPieceTaker(*this) && PracticeMode->GetReadySetPiece() == HurlingMatch::ERestart::Penalty);
		ShotStartedAt.Reset();
		if (CanSwing(/*bAllowSolo=*/true))
		{
			if (SoloAge.IsSet())
			{
				bStrikeFromSolo = true;
				bSoloSuppressedUntilRelease = true;
			}
			QueuedSwing = ESwing::Shot;
			if (SoloAge && *SoloAge < SoloTiming().Catch)
			{
				ShowCue(TEXT("Solo strike!"));
			}
		}
	}
}

void AHurlingPlayer::ResumeShotCharge(double StartedAt)
{
	FinishStrike();
	if (CanSwing())
	{
		ShotStartedAt = StartedAt;
	}
}

void AHurlingPlayer::QueueReceivedShot(float Power, bool bGoal, const FVector& Aim, float LoftInput)
{
	if (!HasSliotar())
	{
		return;
	}
	FinishStrike();
	if (CanSwing())
	{
		ShotPower = Power;
		ShotLoftInput = LoftInput;
		bGoalAttempt = bGoal;
		QueuedSwing = ESwing::Shot;
		QueuedShotAim = Aim.IsNearlyZero()
			? (FVector(AttackEnd() * HurlingPractice::GoalLine, 0, 0) - GetActorLocation()).GetSafeNormal2D() : Aim;
		ShowCue(TEXT("First-touch strike."));
	}
}

void AHurlingPlayer::PlayBall()
{
	using namespace HurlingPractice;
	const FVector Origin = Sliotar->GetActorLocation();
	if (Swing == ESwing::Pass)
	{
		if (PracticeMode && PracticeMode->IsContactDrill())
		{
			if (SwingPassKind == EHurlPassKind::Through)
			{
				PracticeMode->LaunchThroughBall(*this, StrikeReceiver.Get(), SwingDirection, ThroughPower, ThroughAssist);
			}
			else if (SwingPassKind == EHurlPassKind::Lob)
			{
				PracticeMode->LaunchLob(*this, StrikeReceiver.Get(), SwingDirection);
			}
			else
			{
				PracticeMode->LinkPass(*this, StrikeReceiver.Get(), SwingDirection, bHandPassSwing);
			}
		}
		else
		{
			const int32 Gate = FindPassGate(Origin, SwingDirection);
			FVector Velocity = SwingDirection * 1390.0 + FVector(0, 0, 140);
			if (Gate != INDEX_NONE)
			{
				const FVector Delta = PassGates[Gate] - Origin;
				const double FlightTime = FMath::Clamp(Delta.Size2D() / 1700.0, 0.35, 1.45);
				Velocity = Delta / FlightTime;
				Velocity.Z += BallRadius / FlightTime - 0.5 * GetWorld()->GetGravityZ() * FlightTime;
			}
			Sliotar->Pass(Velocity);
		}
	}
	else if (Swing == ESwing::Clearance)
	{
		const bool bRestart = PracticeMode && PracticeMode->IsSetPieceTaker(*this);
		Sliotar->Pass(SwingDirection * (bRestart ? 2450.0 : 1630.0) + FVector(0, 0, bRestart ? 590.0 : 218.0), nullptr, false);
	}
	else
	{
		const double Attack = AttackEnd();
		const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
		const bool bMatch = PracticeMode && PracticeMode->IsMatch();
		const bool bAIStriker = !IsPlayerControlled();
		FHurlStrikeLaunchInput Launch;
		Launch.Kind = bGoalAttempt ? EHurlStrikeKind::Goal : EHurlStrikeKind::Point;
		Launch.Stance = GetCurrentStrikeStance();
		Launch.Power = ShotPower;
		Launch.LoftInput = bAIStriker ? 0.f : ShotLoftInput;
		Launch.Origin = Origin;
		Launch.Attack = Attack;
		Launch.GravityZ = GetWorld()->GetGravityZ();
		Launch.bJostled = JostleState.bEngaged;
		Launch.Direction = bGoalAttempt ? AimAtPosts(Origin, SwingDirection, Attack, Strike.GoalAimMaxWidthFrac)
			: AimAtPosts(Origin, SwingDirection, Attack);
		FVector Target(GoalLine * Attack, 0.0, 0.0);
		const bool bTowardPosts = GoalLine - Origin.X * Attack > 0.0 && Launch.Direction.X * Attack > Strike.TowardPostsMinDot;
		if (bAIStriker && bTowardPosts && PracticeMode)
		{
			// The AI picks its spot in the mouth away from the keeper and aims off for the wind it reads.
			const float Skill = PracticeMode->GetStrikeSkillFactor();
			if (bGoalAttempt && bMatch)
			{
				const AHurlingPlayer* Keeper = PracticeMode->GetDefendingKeeper(*this);
				const FVector2D Spot = Strike.ChooseAIGoalTarget(Keeper ? Keeper->GetActorLocation().Y : 0.0, Skill,
					FVector::Dist2D(Origin, Target), PracticeMode->GetMatchAIRng());
				Target.Y = Spot.X;
				Launch.GoalTargetHeightCm = Spot.Y;
			}
			Launch.Direction = Strike.CompensateWind(Launch, Target, PracticeMode->GetBallWindAcceleration(), Skill);
		}
		if (bMatch)
		{
			// Every match shot carries the Phase 4 execution error; off the hurley it stacks the solo penalty.
			const FHurlStrikeErrorSample Error = PracticeMode->SampleMatchShotError(*this, Launch.Direction,
				FVector::Dist2D(Origin, Target), Launch.Kind, ShotPower, bPopUpStrike);
			Launch.DirectionErrorDeg = Error.DirectionErrorDeg;
			Launch.ElevationErrorDeg = Error.ElevationErrorDeg;
			Launch.PowerMultiplier = Error.PowerMultiplier;
		}
		Sliotar->Strike(Strike.ComputeLaunch(Launch).Velocity, ShotPower, bGoalAttempt);
	}
}

bool AHurlingPlayer::TryCollect(double Reach, double Height)
{
	if (!Sliotar || !Sliotar->CanCollect(*this)
		|| (PracticeMode && (PracticeMode->IsPlayStopped() || !PracticeMode->CanCollectMatchBall(*this))))
	{
		return false;
	}
	const FVector Ball = Sliotar->GetActorLocation();
	const double MaxWorldZ = FMath::Min(GetActorLocation().Z + Height,
		IsHighFieldLeaping() ? HurlingPractice::HighFieldCeilingZ : HurlingPractice::StandingCatchCeilingZ);
	if (FVector::DistSquared2D(Ball, GetActorLocation()) > FMath::Square(Reach)
		|| Ball.Z < HurlingPractice::BallRadius * 0.5
		|| Ball.Z > MaxWorldZ)
	{
		return false;
	}
	ScoopOrigin = Ball;
	bScoopRun = Planar(GetVelocity()).SizeSquared() > FMath::Square(RunStrikeSpeed);
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const bool bMidAirGrab = Ball.Z > static_cast<double>(AITuning.CleanCatchMinHeightCm);
	ScoopAge = bMidAirGrab ? 10.f : 0.f;
	if (!IsKeeper() && !bMidAirGrab)
	{
		FHurlingSkillQuery LiftQuery;
		LiftQuery.Category = TEXT("Lift");
		LiftQuery.BallHeightCm = static_cast<float>(Ball.Z);
		LiftQuery.SpeedCmS = static_cast<float>(Planar(GetVelocity()).Size());
		if (const FHurlingSkillEntry* LiftSkill = FHurlingSkillLibrary::Get().ChooseSkill(LiftQuery))
		{
			StartSkillOverlay(LiftSkill, bScoopRun ? 0.25f : 0.85f, false, Ball, true);
		}
	}
	Sliotar->GiveTo(*this);
	if (IsKeeper())
	{
		GatherSliotar();
	}
	else if (bMidAirGrab)
	{
		NotifyPassCatch(IsHighFieldLeaping(), Ball);
	}
	if (PracticeMode)
	{
		PracticeMode->OnCollection(*this,
			bMidAirGrab ? EHurlReceptionKind::CleanCatch : EHurlReceptionKind::GroundLift,
			bMidAirGrab, static_cast<float>(Ball.Z));
	}
	return true;
}

void AHurlingPlayer::Scoop()
{
	if (!Sliotar)
	{
		return;
	}
	if (const AHurlingPlayer* Carrier = Sliotar->GetCarrier(); Carrier && IsHome() != Carrier->IsHome())
	{
		// The contextual stick tackle: flick, hook or block, picked by the carrier's ball state when it lands.
		if (!StartContact(HurlingPractice::EContact::Poke))
		{
			InputBuffer.Queue(EBufferedAction::Scoop, GetWorld()->GetTimeSeconds());
		}
		return;
	}
	FVector HighTarget = FVector::ZeroVector;
	if (IsHighBallOverhead(&HighTarget))
	{
		if (TryJumpCatch(HighTarget))
		{
			ShowCue(TEXT("High field leap!"));
		}
		return;
	}
	if (Sliotar->GetState() == ESliotarState::Loose && !TryCollect(175.0, 95.0))
	{
		// First to the ball: a rival closer to it gets a ground flick knocked past him.
		const double MyDistance = FVector::Dist2D(Sliotar->GetActorLocation(), GetActorLocation());
		const double RivalDistance = PracticeMode ? PracticeMode->GetNearestOpponentDistanceCm(*this, Sliotar->GetActorLocation()) : TNumericLimits<double>::Max();
		if (MyDistance <= UHurlTackleTuning::GetDefault().GroundFlickReachCm && RivalDistance < MyDistance
			&& Contact == HurlingPractice::EContact::None && RecoveryTime <= 0.f && Sliotar->CanCollect(*this))
		{
			GroundFlick();
			return;
		}
		InputBuffer.Queue(EBufferedAction::Scoop, GetWorld()->GetTimeSeconds());
		ShowCue(TEXT("Get closer to scoop the sliotar."));
	}
}

void AHurlingPlayer::GroundFlick()
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FVector Along = (DriveDirection.IsNearlyZero() ? GetActorForwardVector() : DriveDirection).GetSafeNormal2D();
	const FVector At = Sliotar->GetActorLocation();
	Sliotar->MarkTouch(*this);
	Sliotar->KnockLoose(At, Along * Tackle.GroundFlickBallVelocity.X + FVector(0.0, 0.0, Tackle.GroundFlickBallVelocity.Z), this);
	PlayReaction(EHurlerClip::PokeTackle);
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		Audio->PlayTackleFeedback(EHurlTackleOutcome::Won, true, true, At);
	}
	ShowCue(TEXT("Ground flick!"));
}

void AHurlingPlayer::Shoulder()
{
	if (!StartContact(HurlingPractice::EContact::Shoulder))
	{
		InputBuffer.Queue(EBufferedAction::Shoulder, GetWorld()->GetTimeSeconds());
	}
}

bool AHurlingPlayer::ResetAt(const FTransform& Start)
{
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->ClearAccumulatedForces();
	ConsumeMovementInputVector();
	if (!TeleportTo(Start.GetLocation(), Start.Rotator(), false, true))
	{
		return false;
	}
	if (UWorld* WorldObj = GetWorld())
	{
		if (UHurlAnimMetricsSubsystem* Metrics = WorldObj->GetSubsystem<UHurlAnimMetricsSubsystem>())
		{
			Metrics->NotifyTeleport();
		}
	}
	DriveDirection = Start.GetRotation().GetForwardVector();
	SwingDirection = DriveDirection;
	QueuedPassTarget.Reset();
	StrikeReceiver.Reset();
	AIReception.Reset();
	ClearAIScanMemory();
	NextScanSide = (ShirtNumber % 2 == 0) ? 1 : -1;
	StaminaState.Reset();
	ContactMomentum = FVector::ZeroVector;
	LoseSliotar();
	bSoloHeld = bSoloInputHeld = bSoloBasContact = false;
	AISoloHoldRemaining = 0.f;
	HighFieldLeapRemaining = JumpCatchCooldown = AITackleCooldown = 0.f;
	AIPlannedTackle = EHurlTackleKind::None;
	AIPlannedTackleIn = AIEngagedSec = JockeyHeldSec = 0.f;
	bJockeyInput = bContactFromJockey = false;
	ContactTarget.Reset();
	ContactTackleKind = EHurlTackleKind::None;
	ContactClip = EHurlerClip::None;
	TossWindowSec = 0.f;
	StrikeLaunchSpeed = ShotPower = 0.f;
	StrikeLoftInput = ShotLoftInput = 0.f;
	bGoalAttempt = false;
	ThroughStartedAt.Reset();
	QueuedPassKind = SwingPassKind = EHurlPassKind::Standard;
	ThroughPower = 0.f;
	MotionMatcher.Reset();
	InputBuffer.Clear();
	SoloRhythm.Reset();
	JostleState.Reset();
	FeintState.Reset();
	ClearSkillOverlay();
	DesiredMoveVelocity = FVector::ZeroVector;
	PreviousYawRateDegS = 0.f;
	PreviousYaw = static_cast<float>(Start.Rotator().Yaw);
	bJostledThisTick = false;
	Contact = HurlingPractice::EContact::None;
	ContactAge = SkidCooldown = 0.f;
	bContactPending = bGuarding = false;
	RecoveryTime = SaveTime = 0.f;
	SaveSide = SaveHeight = 0.0;
	GaitPhase = GuardPhase = IdlePhase = 0.f;
	CarryBlend = GuardBlend = ActionBlend = LookBlend = 0.f;
	ActionClip = EHurlerClip::None;
	ActionTime = ActionLower = 0.f;
	LookLocal = FVector::ZeroVector;
	LeanForward = LeanRight = PreviousSpeed = 0.f;
	SprintRamp = CutCommitRemaining = CutExitBoostRemaining = 0.f;
	CutOldDir = CutNewDir = FVector::ZeroVector;
	StickFlickHistory.Reset();
	ScoopAge = HitAge = ReactionAge = 10.f;
	ScoopOrigin = FVector::ZeroVector;
	bScoopRun = false;
	HitSide = 0.f;
	ReactionClip = EHurlerClip::None;
	PracticeCue.Reset();
	CueUntil = 0.0;
	UpdateAnimation(0.f);
	return true;
}

void AHurlingPlayer::ResetForNewMatch()
{
	if (USkeletalMeshComponent* DriverMesh = GetMesh())
	{
		DriverMesh->ClearAnimScriptInstance();
		DriverMesh->InitAnim(true);
		DriverMesh->RefreshBoneTransforms();
	}
	if (MetaHumanRig)
	{
		MetaHumanRig->ResetAnimState();
	}
	UpdateAnimation(0.f);
}

void AHurlingPlayer::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!PracticeCue.IsEmpty() && GetWorld()->GetTimeSeconds() >= CueUntil)
	{
		PracticeCue.Reset();
	}
	FeintState.Tick(DeltaSeconds);
	if (!bJostledThisTick)
	{
		JostleState.BalanceStrain = FMath::Max(0.f, JostleState.BalanceStrain - DeltaSeconds * 0.65f);
		JostleState.bEngaged = false;
		JostleState.ActiveSide = 0;
		if (ActiveSkillEntry && ActiveSkillEntry->Category == TEXT("Jostle"))
		{
			ClearSkillOverlay();
		}
	}
	bJostledThisTick = false;
	HighFieldLeapRemaining = FMath::Max(0.f, HighFieldLeapRemaining - DeltaSeconds);
	JumpCatchCooldown = FMath::Max(0.f, JumpCatchCooldown - DeltaSeconds);
	AITackleCooldown = FMath::Max(0.f, AITackleCooldown - DeltaSeconds);
	ProcessInputBuffer();
	// Continuous held-state solo detection (works just like RT sprint: holding RB through a tackle, pickup,
	// catch, or recovery automatically flows onto the bas as soon as possession & stance permit).
	const bool bWantsSolo = (bSoloHeld || bSoloInputHeld) && !bSoloSuppressedUntilRelease;
	if (IsPlayerControlled() && bWantsSolo && !SoloAge && HasSliotar()
		&& !IsChargingShot() && !IsChargingThroughBall() && !IsShotCommitted() && Swing == ESwing::None && QueuedSwing == ESwing::None
		&& !FeintState.IsActive())
	{
		TrySolo();
	}
	AdvanceSolo(DeltaSeconds);
	if (QueuedSwing != ESwing::None && !SoloAge)
	{
		BeginStrike();
	}
	else if (Swing != ESwing::None)
	{
		AdvanceStrike(DeltaSeconds);
	}
	if (ActiveSkillEntry)
	{
		ActiveSkillAge += DeltaSeconds;
		const float SkillDur = FMath::Max(ActiveSkillEntry->Duration, 0.2f);
		if (bActiveSkillLoop)
		{
			ActiveSkillAge = FMath::Fmod(ActiveSkillAge, SkillDur);
		}
		else if (ActiveSkillAge >= SkillDur)
		{
			ClearSkillOverlay();
		}
	}
	RecoveryTime = FMath::Max(0.f, RecoveryTime - DeltaSeconds);
	SaveTime = FMath::Max(0.f, SaveTime - DeltaSeconds);
	if (IsPlayerControlled())
	{
		JockeyHeldSec = IsJockeying() ? JockeyHeldSec + DeltaSeconds : 0.f;
	}
	if (Contact != HurlingPractice::EContact::None)
	{
		const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
		ContactAge += DeltaSeconds;
		if (bContactPending && ContactAge >= Tackle.ContactDelaySec)
		{
			bContactPending = false;
			if (RecoveryTime <= 0.f)
			{
				PracticeMode->ResolveContact(*this, Contact, ContactMomentum);
			}
			ContactTarget.Reset();
		}
		if (ContactAge >= Tackle.ActionSec)
		{
			Contact = HurlingPractice::EContact::None;
		}
	}
	ScoopAge = FMath::Min(10.f, ScoopAge + DeltaSeconds);
	HitAge = FMath::Min(10.f, HitAge + DeltaSeconds);
	ReactionAge = FMath::Min(10.f, ReactionAge + DeltaSeconds);
	UpdateAnimation(DeltaSeconds);
	if (IsPlayerControlled() || !PracticeMode || !PracticeMode->IsMatch())
	{
		UpdateCamera(DeltaSeconds);
	}
	if (!Sliotar || (PracticeMode && PracticeMode->IsPlayStopped()))
	{
		return;
	}
	const double OwnEnd = PracticeMode && PracticeMode->IsMatch() ? -AttackEnd() : 1.0;
	if (!HasSliotar())
	{
		// AI hurlers leap anticipatorily BEFORE an overhead high ball arrives instead of jumping post-catch.
		if (!IsPlayerControlled() && !IsKeeper() && !IsHighFieldLeaping() && JumpCatchCooldown <= 0.f
			&& (Sliotar->GetState() == ESliotarState::Pass || Sliotar->GetState() == ESliotarState::Loose))
		{
			FVector HighTarget = FVector::ZeroVector;
			float TimeToHit = 0.f;
			if (HurlingBallWarper::PredictBallIntercept(
				Sliotar->GetActorLocation(), Sliotar->GetFlightVelocity(), static_cast<float>(GetWorld()->GetGravityZ()),
				GetActorLocation() + FVector(0.0, 0.0, 120.0), 190.f, HighTarget, TimeToHit,
				Planar(GetVelocity()), 0.14f, 0.44f)
				&& HighTarget.Z > HurlingPractice::StandingCatchCeilingZ
				&& HighTarget.Z <= HurlingPractice::HighFieldCeilingZ)
			{
				TryJumpCatch(HighTarget);
			}
		}
		if (!IsKeeper() || HurlingPractice::IsKeeperPickupArea(Sliotar->GetActorLocation(), OwnEnd))
		{
			TryCollect(IsHighFieldLeaping() ? 115.0 : 90.0, IsHighFieldLeaping() ? 168.0 : 0.0);
		}
	}
}

void AHurlingPlayer::UpdateCamera(float DeltaSeconds)
{
	// Match camera is owned exclusively by AHurlPlayerCameraManager::UpdateViewTarget (no SpringArm).
	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager))
		{
			return;
		}
	}
	using namespace HurlingPractice;
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	const auto* ViewController = Cast<AHurlingPracticeController>(GetController());
	const EHurlingCameraView CameraView = ViewController ? ViewController->GetCameraView() : EHurlingCameraView::ProAngled;
	if (ViewController && CameraView == EHurlingCameraView::EndToEnd)
	{
		UpdateUpfieldCamera(DeltaSeconds, *ViewController);
		return;
	}
	const bool bShotFollow = CameraView == EHurlingCameraView::ProAngled;
	const FVector Player = GetActorLocation();
	const double Attack = PracticeMode && PracticeMode->IsMatch() ? AttackEnd() : 1.0;
	FVector Lead = Look.FocusOffset;
	Lead.X *= Attack;
	float Distance = Look.BroadcastDistance;
	float Fov = Look.BroadcastFov;
	double BasePitch = Look.BroadcastPitch;
	double Yaw = BroadcastYaw;
	if (bShotFollow)
	{
		Distance = FMath::Max(800.f, Distance - 240.f);
		Fov -= 4.f;
		BasePitch -= 4.0;
		Yaw += 24.0 * Attack;
	}
	// 21:9 ultrawide zoom compensation: pull distance in smoothly on wide viewports so the controlled
	// player stays crisp at 11-14% screen height instead of showing extra empty sideline grass.
	if (ViewController)
	{
		const double ViewportAspect = CameraAspect(*ViewController, *BroadcastCamera);
		if (ViewportAspect > 1.90)
		{
			Distance *= static_cast<float>(FMath::Clamp(1.778 / ViewportAspect, 0.74, 1.0));
		}
	}

	bool bLiveShot = false;
	bool bPuckOut = false;
	FVector Ball = FVector::ZeroVector;
	double ShotEnd = 0.0;
	double PostsWeight = 0.0;
	if (Sliotar && !HasSliotar())
	{
		const ESliotarState State = Sliotar->GetState();
		const bool bNetHold = Sliotar->HasRecentNetContact();
		bLiveShot = State == ESliotarState::Shot || bNetHold;
		bPuckOut = Sliotar->GetPuckOutFlightOrigin().IsSet();
		Ball = Sliotar->GetActorLocation();
		if (bPuckOut)
		{
			const FVector LookAhead = (Sliotar->GetFlightVelocity() * .13).GetClampedToMaxSize2D(420.0);
			FVector Track = Ball + LookAhead;
			Track.Z = FMath::Max(155.0, Ball.Z - 65.0);
			Lead = Track - Player;
		}
		else if (bLiveShot)
		{
			const FVector Velocity = Sliotar->GetFlightVelocity();
			const FVector Travel = Ball - Sliotar->GetShotOrigin();
			const double Heading = (Travel.SizeSquared2D() > FMath::Square(175.0) ? Travel : Velocity).GetSafeNormal2D().X;
			// Use the shot's direction, not the half of the pitch where the ball happens to be.
			ShotEnd = bNetHold ? FMath::Sign(Ball.X) : FMath::Abs(Heading) > .6 ? FMath::Sign(Heading) : 0.0;
			const FVector LookAhead = (Velocity * (bShotFollow ? .11 : .16)).GetClampedToMaxSize(480.0);
			const FVector Offset = Ball + LookAhead - Player;
			if (bShotFollow)
			{
				const double Track = FMath::SmoothStep(0.0, 950.0, Travel.Size2D());
				FVector FlightFocus = Ball + LookAhead;
				FlightFocus.Z = FMath::Max(185.0, FlightFocus.Z - 65.0);
				PostsWeight = FMath::SmoothStep(GoalLine - 4900.0, GoalLine - 2850.0, Ball.X * ShotEnd);
				Lead = FMath::Lerp(Lead, FlightFocus - Player, FMath::Lerp(.72, 1.0, Track));
				Lead = FMath::Lerp(Lead, FVector(ShotEnd * GoalLine, 0, .45 * PostHeight) - Player, .46 * PostsWeight);
				Yaw = BroadcastYaw + (24.0 + 10.0 * PostsWeight) * (ShotEnd != 0.0 ? ShotEnd : Attack);
			}
			else
			{
				Lead += (Planar(Offset) * (.86 * Look.BallFollow)).GetClampedToMaxSize(6600.0);
				Lead.X -= 220.0 * FMath::Sign(Ball.X - Player.X);
				Lead.Z += FMath::Clamp(Offset.Z * .66, 0.0, 900.0);
				const double NearGoal = FMath::SmoothStep(GoalLine - 2850.0, GoalLine - 550.0, Ball.X * ShotEnd);
				// Leave room for the net and separate the uprights when the ball approaches the goal mouth.
				const double Separation = FMath::Clamp((Offset.Size2D() - 850.0) / 3000.0, 0.0, 1.0);
				const double Widen = FMath::Max(Separation, .63 * NearGoal);
				Distance += 1050.f * static_cast<float>(Widen);
				Fov += 8.f * static_cast<float>(Widen);
				Yaw += 15.0 * NearGoal * ShotEnd;
				Lead.X = FMath::Lerp(Lead.X, ShotEnd * (GoalLine - 240.0) - Player.X, .60 * NearGoal);
			}
		}
		else
		{
			Lead += (Planar(Ball - Player) * ((State == ESliotarState::Pass ? .56 : .36) * Look.BallFollow)).GetClampedToMaxSize(1650.0);
		}
	}

	Fov = FMath::Clamp(Fov, 12.f, 100.f);
	FVector Focus = Player + Lead;
	Focus.X = FMath::Clamp(Focus.X, -GoalLine - 380, GoalLine + 380);
	Focus.Y = FMath::Clamp(Focus.Y, -Touchline, Touchline - 120.0);
	// Near terrace canopy runs from Y = 5700 (Z = 585) back to Y = 6480 (Z = 675); keep both the lens
	// and the sightline down to the player's boots well above the roof so the canopy can never block play.
	const double RefY = FMath::Max(Focus.Y, Player.Y);
	const double LensY = Focus.Y + FMath::Max(Distance, BroadcastArm->TargetArmLength)
		* FMath::Cos(FMath::DegreesToRadians(BasePitch)) * FMath::Cos(FMath::DegreesToRadians(Yaw - BroadcastYaw));
	const double NearStand = FMath::SmoothStep(StandFrontY - 900.0, StandFrontY + 250.0, LensY);
	const double FrontClear = FMath::RadiansToDegrees(FMath::Atan2(720.0, FMath::Max(550.0, 5680.0 - RefY)));
	const double BackClear = FMath::RadiansToDegrees(FMath::Atan2(840.0, FMath::Max(800.0, 6480.0 - RefY)));
	const double ClearancePitch = FMath::Max(FrontClear, BackClear);
	const double Raise = FMath::Clamp(ClearancePitch + BasePitch, 0.0, static_cast<double>(Look.NearStandRaise));
	const double DesiredPitch = BasePitch - Raise * NearStand;
	const float PitchSpeed = DesiredPitch < BroadcastArm->GetRelativeRotation().Pitch ? 14.f : 4.5f;
	const FRotator Angle = FMath::RInterpTo(BroadcastArm->GetRelativeRotation(),
		FRotator(DesiredPitch, Yaw, 0), DeltaSeconds, PitchSpeed);

	const bool bTrackFlight = bLiveShot || bPuckOut;
	const bool bFrameFlight = ViewController && ((bShotFollow && bLiveShot) || bPuckOut);
	if (bFrameFlight)
	{
		const double Aspect = CameraAspect(*ViewController, *BroadcastCamera);
		const double HalfWidth = FMath::Tan(FMath::DegreesToRadians(.5 * FMath::Min(Fov, BroadcastCamera->FieldOfView))) * .79;
		const auto Fit = [&](const FVector& Point)
		{
			Distance = FMath::Max(Distance, FitCameraPoint(Point, Focus, Angle, Aspect, HalfWidth));
		};
		Fit(Ball);
		if (bPuckOut && FVector::DistSquared2D(Player, Ball) < FMath::Square(1650.0))
		{
			Fit(Player);
		}
		if (PostsWeight > 0.0)
		{
			for (double Side : {-PostOffset, PostOffset})
			{
				Fit(FMath::Lerp(Ball, FVector(ShotEnd * GoalLine, Side, 0), PostsWeight));
				Fit(FMath::Lerp(Ball, FVector(ShotEnd * GoalLine, Side, PostHeight), PostsWeight));
			}
		}
	}
	BroadcastArm->SetRelativeRotation(Angle);
	BroadcastArm->CameraLagSpeed = Look.CameraLagSpeed * (bFrameFlight ? 2.8f : bLiveShot ? 1.6f : 1.f);
	BroadcastArm->CameraLagMaxDistance = bTrackFlight ? 1100.f : 800.f;
	const FVector TargetOffset = Focus - Player;
	BroadcastArm->TargetOffset = bTrackFlight ? TargetOffset
		: FMath::VInterpTo(BroadcastArm->TargetOffset, TargetOffset, DeltaSeconds, 4.5f);
	BroadcastArm->TargetArmLength = FMath::FInterpTo(BroadcastArm->TargetArmLength, Distance, DeltaSeconds, bFrameFlight ? 7.f : 4.f);
	BroadcastCamera->SetFieldOfView(FMath::FInterpTo(BroadcastCamera->FieldOfView, Fov, DeltaSeconds, 4.f));
}

void AHurlingPlayer::UpdateUpfieldCamera(float DeltaSeconds, const AHurlingPracticeController& ViewController)
{
	using namespace HurlingPractice;
	constexpr double PlayDolly = 1840.0;
	constexpr double RearLimit = GoalLine + 510.0; // Stay pitch-side of the backstop behind the defending goal.
	const double Attack = AttackEnd();
	const FVector Upfield(Attack, 0, 0);
	const FVector Player = GetActorLocation();
	FVector Centre = Player;
	FVector Ball = FVector::ZeroVector;
	bool bFollowFlight = false;
	bool bPuckOut = false;
	double GoalWeight = 0.0;
	if (Sliotar && !HasSliotar())
	{
		Ball = Sliotar->GetActorLocation();
		const ESliotarState State = Sliotar->GetState();
		const auto& PuckOut = Sliotar->GetPuckOutFlightOrigin();
		bPuckOut = PuckOut.IsSet();
		const double Travel = (Ball.X - Sliotar->GetShotOrigin().X) * Attack;
		const bool bFollowShot = !bPuckOut && (State == ESliotarState::Shot || Sliotar->HasRecentNetContact()) && Travel >= -120.0;
		bFollowFlight = bFollowShot || bPuckOut;
		if (bFollowFlight)
		{
			FVector Track = Ball + (Sliotar->GetFlightVelocity() * .11).GetClampedToMaxSize(430.0) - 190.0 * Upfield;
			Track.Z = FMath::Max(Player.Z, Ball.Z - 70.0);
			GoalWeight = bFollowShot ? FMath::SmoothStep(GoalLine - 3750.0, GoalLine - 2400.0, Ball.X * Attack) : 0.0;
			Track = FMath::Lerp(Track, FVector((GoalLine - 850.0) * Attack, 0, 330), .58 * GoalWeight);
			Centre = bPuckOut ? Track : FMath::Lerp(Player, Track, FMath::SmoothStep(0.0, 1700.0, Travel));
		}
		else
		{
			Centre += (Planar(Ball - Player) * .35).GetClampedToMaxSize(State == ESliotarState::Pass ? 960.0 : 650.0);
		}
	}
	Centre.X = Attack * FMath::Clamp(Centre.X * Attack, -GoalLine, GoalLine + 320.0);
	Centre.Y = FMath::Clamp(Centre.Y, -Touchline + 300.0, Touchline - 300.0);
	const double FromOwnLine = Centre.X * Attack + GoalLine;
	const double Dolly = FMath::Min(PlayDolly, Centre.X * Attack + RearLimit);
	const double NearEnd = 1.0 - FMath::SmoothStep(510.0, PlayDolly, Dolly);
	const float Fov = FMath::Lerp(59.f, 72.f, NearEnd);
	FVector Eye = Centre - Upfield * Dolly + FVector(0, 0, FMath::Max(250.0, .36 * Dolly));
	double Pitch = FMath::Lerp(13.5, 28.0, NearEnd);
	// When the dolly is behind our H-goal, clear the net and crossbar without changing the stick's bearing.
	const double BehindGoal = FMath::SmoothStep(0.0, 190.0, Dolly - FromOwnLine);
	const double BetweenPosts = 1.0 - FMath::SmoothStep(PostOffset, PostOffset + 520.0, FMath::Abs(Eye.Y));
	const double OverNet = BehindGoal * BetweenPosts;
	if (OverNet > 0.0)
	{
		const double ClearHeight = (CrossbarHeight + 80.0) * Dolly / FMath::Max(275.0, FromOwnLine);
		Eye.Z = FMath::Lerp(Eye.Z, FMath::Max(Eye.Z, ClearHeight), OverNet);
		const double LookAtFeet = FMath::RadiansToDegrees(FMath::Atan2(Eye.Z - Centre.Z + CapsuleHalfHeight, Dolly));
		Pitch = FMath::Max(Pitch, LookAtFeet - 11.0);
	}
	const FRotator DesiredAngle(-Pitch, Attack > 0.0 ? 0.0 : 180.0, 0.0);
	float Distance = (Dolly + 630.0) / FMath::Cos(FMath::DegreesToRadians(DesiredAngle.Pitch));
	const FVector Focus = Eye + DesiredAngle.Vector() * Distance;

	if (bFollowFlight)
	{
		const double Aspect = CameraAspect(ViewController, *BroadcastCamera);
		const double Tangent = FMath::Tan(FMath::DegreesToRadians(.5 * FMath::Min(Fov, BroadcastCamera->FieldOfView))) * .78;
		Distance = FMath::Max(Distance, FitCameraPoint(Ball, Focus, DesiredAngle, Aspect, Tangent));
		if (bPuckOut && FVector::DistSquared2D(Player, Ball) < FMath::Square(1400.0))
		{
			Distance = FMath::Max(Distance, FitCameraPoint(Player, Focus, DesiredAngle, Aspect, Tangent));
		}
		if (GoalWeight > 0.0)
		{
			for (double Side : {-PostOffset, PostOffset})
			{
				for (double Height : {0.0, PostHeight})
				{
					const FVector Post = FMath::Lerp(Ball, FVector(GoalLine * Attack, Side, Height), GoalWeight);
					Distance = FMath::Max(Distance, FitCameraPoint(Post, Focus, DesiredAngle, Aspect, Tangent));
				}
			}
		}
	}
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	const float Rate = bFollowFlight ? 9.f : 5.f;
	BroadcastArm->SetRelativeRotation(FMath::RInterpTo(BroadcastArm->GetRelativeRotation(), DesiredAngle, DeltaSeconds, 5.f));
	BroadcastArm->TargetOffset = bFollowFlight ? Focus - Player
		: FMath::VInterpTo(BroadcastArm->TargetOffset, Focus - Player, DeltaSeconds, Rate);
	BroadcastArm->TargetArmLength = FMath::FInterpTo(BroadcastArm->TargetArmLength, Distance, DeltaSeconds, Rate);
	BroadcastArm->CameraLagSpeed = Look.CameraLagSpeed * (bFollowFlight ? 2.8f : 1.3f);
	BroadcastArm->CameraLagMaxDistance = bFollowFlight ? 1100.f : 800.f;
	BroadcastCamera->SetFieldOfView(FMath::FInterpTo(BroadcastCamera->FieldOfView, Fov, DeltaSeconds, Rate));
}

namespace
{
	EHurlerClip PickStrike(bool bPass, bool bClear, bool bGoal, bool bRun)
	{
		if (bPass)
		{
			return bRun ? EHurlerClip::StrikePassRun : EHurlerClip::StrikePassStand;
		}
		if (bClear)
		{
			return bRun ? EHurlerClip::StrikeClearRun : EHurlerClip::StrikeClearStand;
		}
		return bGoal ? (bRun ? EHurlerClip::StrikeGoalRun : EHurlerClip::StrikeGoalStand)
			: (bRun ? EHurlerClip::StrikePointRun : EHurlerClip::StrikePointStand);
	}
}

EHurlerClip AHurlingPlayer::StrikeClip(ESwing InSwing, bool bRun, bool bHandPass) const
{
	if (PracticeMode && PracticeMode->GetGroundSetPiece(*this))
	{
		return EHurlerClip::StrikeGroundStand;
	}
	if (InSwing == ESwing::Pass && bHandPass)
	{
		return EHurlerClip::HandPass;
	}
	if (InSwing == ESwing::Clearance && IsKeeper())
	{
		const auto* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
		if (Anim && Anim->HasClip(EHurlerClip::KeeperClear))
		{
			return EHurlerClip::KeeperClear;
		}
	}
	return PickStrike(InSwing == ESwing::Pass, InSwing == ESwing::Clearance, bGoalAttempt, bRun);
}

void AHurlingPlayer::BeginStrike()
{
	Swing = QueuedSwing;
	QueuedSwing = ESwing::None;
	SwingDirection = QueuedShotAim.Get(DriveDirection);
	if (!QueuedShotAim.IsSet())
	{
		PracticeCue.Reset();
	}
	QueuedShotAim.Reset();
	StrikeLaunchSpeed = static_cast<float>(Planar(GetVelocity()).Size());
	bStrikeRun = bPopUpStrike ? bPopUpRun : StrikeLaunchSpeed > RunStrikeSpeed;
	bHandPassSwing = false;
	StrikeReceiver.Reset();
	SwingPassKind = Swing == ESwing::Pass ? QueuedPassKind : EHurlPassKind::Standard;
	QueuedPassKind = EHurlPassKind::Standard;
	const auto* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	if (Swing == ESwing::Pass && PracticeMode && PracticeMode->IsContactDrill())
	{
		// A through ball keeps the runner it locked on release (none on Manual); a lob and an A pass take the stick's receiver.
		AHurlingPlayer* Receiver = QueuedPassTarget.IsValid() ? QueuedPassTarget.Get()
			: SwingPassKind == EHurlPassKind::Through ? nullptr : PracticeMode->FindReceiver(*this, SwingDirection);
		QueuedPassTarget.Reset();
		StrikeReceiver = Receiver;
		// Through balls and lobs are struck with the hurley.
		bHandPassSwing = !bPopUpStrike && SwingPassKind == EHurlPassKind::Standard && CanHandPassTo(Receiver);
	}
	else
	{
		QueuedPassTarget.Reset();
	}
	SwingClip = StrikeClip(Swing, bStrikeRun, bHandPassSwing);
	StrikeEntryAt = Swing == ESwing::Shot ? StrikeReadyPose(SwingClip, ShotPower) : 0.f;
	// A pop-up hands over mid-frame; carry its overshoot so input-to-contact does not drift by a frame.
	StrikeAge = StrikeEntryAt + (bPopUpStrike ? FMath::Max(PopUpElapsed - PopUpLead, 0.f) * StrikeRate : 0.f);
	StrikeContactAt = bHandPassSwing ? HandPassContact : HurlerMotion::EventTime(SwingClip, TEXT("contact"), .29f);
	StrikeEndAt = bHandPassSwing ? HandPassEnd : HurlerMotion::EventTime(SwingClip, TEXT("end"), .72f);
	// Phase 6: a real, readable toss (0.25-0.4 s, longer when nobody is close) so hooks and blocks are about timing.
	// The pop-up off the bas keeps its Phase 3 timing and hand passes have no toss.
	TossWarp = FHurlStrikeTossWarp();
	TossWarp.BaseRate = StrikeRate;
	TossWindowSec = 0.f;
	if (!bHandPassSwing && !bPopUpStrike)
	{
		const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
		const float TossAt = HurlerMotion::EventTime(SwingClip, TEXT("toss_start"), -1.f);
		const float PeakAt = HurlerMotion::EventTime(SwingClip, TEXT("windup_peak"), -1.f);
		if (TossAt >= StrikeEntryAt)
		{
			const double NearestCm = PracticeMode ? PracticeMode->GetNearestOpponentDistanceCm(*this, GetActorLocation())
				: TNumericLimits<double>::Max();
			TossWarp = FHurlStrikeTossWarp::Make(TossAt, PeakAt, StrikeContactAt,
				Tackle.ComputeTossWindowSec(static_cast<float>(FMath::Min(NearestCm, static_cast<double>(TNumericLimits<float>::Max())))), StrikeRate);
			TossWindowSec = TossWarp.RealSeconds(TossAt, StrikeContactAt);
		}
	}
	bReleasePending = true;
	if (Sliotar && Sliotar->GetStateComponent())
	{
		Sliotar->GetStateComponent()->NotifyWindup(this, StrikeReceiver.Get(), Swing == ESwing::Shot && bGoalAttempt);
	}
	if (MetaHumanRig && MetaHumanRig->IsActive() && MetaHumanRig->GetMetaHumanBody())
	{
		FTransform CarryTx;
		const FVector HandLoc = MetaHumanRig->GetBallCarrySocketTransform(CarryTx)
			? CarryTx.GetLocation()
			: SocketWorld(CarrySocket);
		TossStartLocal = MetaHumanRig->GetMetaHumanBody()->GetComponentTransform().InverseTransformPosition(HandLoc);
	}
	else
	{
		TossStartLocal = GetMesh()->GetComponentTransform().InverseTransformPosition(SocketWorld(CarrySocket));
	}

	// Layer directional real-mocap skills for hand passes and weak-side / sideline / off-balance strikes,
	// while keeping straight-ahead strong-side strikes on the exact StrikeFootwork authored clips.
	const FVector SwingLocal = GetActorQuat().UnrotateVector(SwingDirection.GetSafeNormal2D());
	const float AimAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(SwingLocal.Y, FMath::Max(SwingLocal.X, 0.05))));
	if (bHandPassSwing)
	{
		FHurlingSkillQuery HandQuery;
		HandQuery.Category = TEXT("HandPass");
		HandQuery.RelativeAngleDeg = AimAngleDeg;
		HandQuery.SpeedCmS = static_cast<float>(Planar(GetVelocity()).Size());
		if (const FHurlingSkillEntry* HandSkill = FHurlingSkillLibrary::Get().ChooseSkill(HandQuery))
		{
			StartSkillOverlay(HandSkill, bStrikeRun ? 0.15f : 0.70f, false);
		}
	}
	else
	{
		const bool bGroundSetPiece = PracticeMode && PracticeMode->GetGroundSetPiece(*this).IsSet();
		const bool bWeakSide = AimAngleDeg < -28.f;
		const bool bPressured = JostleState.bEngaged || RecoveryTime > 0.f;
		if (!bGroundSetPiece && (bWeakSide || bPressured))
		{
			FHurlingSkillQuery StrikeQuery;
			StrikeQuery.Category = TEXT("Strike");
			StrikeQuery.RelativeAngleDeg = AimAngleDeg;
			StrikeQuery.SpeedCmS = static_cast<float>(Planar(GetVelocity()).Size());
			StrikeQuery.BallHeightCm = 100.f;
			StrikeQuery.PreferredTag = bGoalAttempt ? TEXT("Goal") : TEXT("Point");
			StrikeQuery.bOffBalance = bPressured;
			if (const FHurlingSkillEntry* StrikeSkill = FHurlingSkillLibrary::Get().ChooseSkill(StrikeQuery))
			{
				StartSkillOverlay(StrikeSkill, bStrikeRun ? 0.30f : 0.85f, false);
			}
		}
		else if (ActiveSkillEntry)
		{
			ClearSkillOverlay();
		}
	}

	if (Anim && Anim->HasClip(SwingClip) && GetCharacterMovement()->IsMovingOnGround())
	{
		StartStrikeTravel();
	}
}

void AHurlingPlayer::StartStrikeTravel()
{
	const auto Keys = HurlerMotion::StrikeTravel(SwingClip);
	if (Keys.IsEmpty())
	{
		return;
	}
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	const FVector Forward = GetActorForwardVector();
	StrikeTravelEndAt = Keys.Last().Time;
	float EntrySpeed;
	const float Start = HurlerMotion::TravelDistance(Keys, StrikeEntryAt, &EntrySpeed);
	const float Distance = Keys.Last().Distance - Start;
	if (bStrikeRun)
	{
		const float Pace = FMath::Clamp(static_cast<float>(FVector::DotProduct(GetVelocity(), Forward)), 0.f, SprintSpeed);
		EntrySpeed = FMath::Lerp(EntrySpeed, Pace / StrikeRate, .8f);
	}

	auto Source = MakeShared<FRootMotionSource_MoveToForce>();
	Source->InstanceName = TEXT("StrikeFootwork");
	Source->Priority = 100;
	Source->StartLocation = GetActorLocation();
	Source->TargetLocation = Source->StartLocation + Forward * Distance;
	// The footwork follows the clip through the Phase 6 toss window, so the path is keyed in real time.
	const float RealSpan = FMath::Max(StrikeRealSeconds(StrikeEntryAt, StrikeTravelEndAt), UE_KINDA_SMALL_NUMBER);
	Source->Duration = RealSpan;
	Source->bRestrictSpeedToExpected = true;
	Source->Settings.SetFlag(ERootMotionSourceSettingsFlags::IgnoreZAccumulate);
	Source->PathOffsetCurve = NewObject<UCurveVector>(this);
	FRichCurve& Path = Source->PathOffsetCurve->FloatCurves[0];
	// MoveToForce interpolates a straight line by default. Supply the difference to the authored ground path.
	const auto AddKey = [&](float Time, float Position, float Speed)
	{
		const float Alpha = StrikeRealSeconds(StrikeEntryAt, Time) / RealSpan;
		FRichCurveKey& Key = Path.GetKey(Path.AddKey(Alpha, Position - Start - Alpha * Distance));
		Key.InterpMode = RCIM_Cubic;
		const float ArriveRate = TossWarp.RateAt(Time - UE_KINDA_SMALL_NUMBER);
		const float LeaveRate = TossWarp.RateAt(Time);
		Key.TangentMode = ArriveRate == LeaveRate ? RCTM_User : RCTM_Break;
		Key.ArriveTangent = Speed * ArriveRate * RealSpan - Distance;
		Key.LeaveTangent = Speed * LeaveRate * RealSpan - Distance;
	};
	AddKey(StrikeEntryAt, Start, EntrySpeed);
	TArray<float, TInlineAllocator<2>> Boundaries;
	if (TossWarp.IsActive())
	{
		Boundaries = {TossWarp.StartAt, TossWarp.EndAt};
	}
	for (const auto& Key : Keys)
	{
		for (int32 Index = Boundaries.Num() - 1; Index >= 0; --Index)
		{
			// Key the warp's edges too, where the clip changes speed.
			const float Edge = Boundaries[Index];
			if (Edge <= Key.Time)
			{
				if (Edge > StrikeEntryAt && Key.Time - Edge > UE_KINDA_SMALL_NUMBER)
				{
					float EdgeSpeed = 0.f;
					const float EdgeDistance = HurlerMotion::TravelDistance(Keys, Edge, &EdgeSpeed);
					AddKey(Edge, EdgeDistance, EdgeSpeed);
				}
				Boundaries.RemoveAt(Index);
			}
		}
		if (Key.Time > StrikeEntryAt)
		{
			AddKey(Key.Time, Key.Distance, Key.Speed);
		}
	}
	StrikeTravelId = Movement->ApplyRootMotionSource(Source);
	if (StrikeTravelId)
	{
		Movement->bOrientRotationToMovement = false;
	}
	else
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("Could not start strike footwork for %s."), HurlerAnim::ClipName(SwingClip));
		StrikeTravelEndAt = 0.f;
	}
}

void AHurlingPlayer::StopStrikeTravel()
{
	if (StrikeTravelId)
	{
		UCharacterMovementComponent* Movement = GetCharacterMovement();
		Movement->RemoveRootMotionSourceByID(StrikeTravelId);
		Movement->bOrientRotationToMovement = true;
		StrikeTravelId = 0;
	}
}

void AHurlingPlayer::FinishStrike()
{
	StopStrikeTravel();
	StrikeTravelEndAt = 0.f;
	Swing = ESwing::None;
	SwingPassKind = EHurlPassKind::Standard;
	SwingClip = EHurlerClip::None;
	StrikeReceiver.Reset();
	TossWarp = FHurlStrikeTossWarp();
	TossWarp.BaseRate = StrikeRate;
	bReleasePending = bHandPassSwing = bStrikeFromSolo = bPopUpStrike = false;
}

void AHurlingPlayer::AdvanceStrike(float DeltaSeconds)
{
	const float Previous = StrikeAge;
	StrikeAge = TossWarp.Advance(StrikeAge, DeltaSeconds);
	const bool bStopped = PracticeMode && PracticeMode->IsPlayStopped();
	if (bStopped && bReleasePending)
	{
		FinishStrike();
		return;
	}
	if (StrikeTravelId && (!GetCharacterMovement()->IsMovingOnGround() || bStopped))
	{
		StopStrikeTravel();
		StrikeTravelEndAt = 0.f;
	}
	if (StrikeTravelEndAt > 0.f && Previous < StrikeTravelEndAt && StrikeAge >= StrikeTravelEndAt)
	{
		StopStrikeTravel();
		GaitPhase = .5f; // The exit lands on the right boot in the authored clips.
	}
	if (StrikeAge >= StrikeEndAt && !bReleasePending)
	{
		FinishStrike();
	}
}

float AHurlingPlayer::StrikeClipTime() const
{
	const float Age = bReleasePending ? FMath::Min(StrikeAge, StrikeContactAt) : StrikeAge;
	if (!bHandPassSwing)
	{
		return FMath::Min(Age, StrikeEndAt);
	}
	const float Impact = HurlerMotion::EventTime(SwingClip, TEXT("contact"), .31f);
	const float Follow = HurlerMotion::EventTime(SwingClip, TEXT("follow_peak"), .38f);
	const float End = HurlerMotion::EventTime(SwingClip, TEXT("end"), .6f);
	if (Age <= HandPassContact)
	{
		return Impact * Age / HandPassContact;
	}
	if (Age < HandPassFollow)
	{
		return FMath::Lerp(Impact, Follow, (Age - HandPassContact) / (HandPassFollow - HandPassContact));
	}
	return FMath::Lerp(Follow, End, FMath::Clamp((Age - HandPassFollow) / (HandPassEnd - HandPassFollow), 0.f, 1.f));
}

AHurlingPlayer::FActionChoice AHurlingPlayer::ChooseAction() const
{
	FActionChoice Choice;
	const float Speed = Planar(GetVelocity()).Size();
	const float Planted = FMath::Clamp(1.f - Speed / 220.f, 0.f, 1.f);
	if (SaveTime > 0.f)
	{
		const bool bLeft = SaveSide < 0.0, bHigh = SaveHeight > 8.0;
		const bool bCentre = FMath::Abs(SaveHeight) < 16.0 && FMath::Abs(SaveSide) < 0.3;
		Choice.Clip = bCentre ? EHurlerClip::KeeperBlockCentre
			: bHigh ? (bLeft ? EHurlerClip::KeeperSaveHighL : EHurlerClip::KeeperSaveHighR)
			: (bLeft ? EHurlerClip::KeeperSaveLowL : EHurlerClip::KeeperSaveLowR);
		Choice.Time = SavePoseDuration - SaveTime;
		Choice.Lower = 1.f;
	}
	else if (Contact != HurlingPractice::EContact::None)
	{
		Choice.Clip = ContactClip;
		Choice.Time = ContactAge;
		Choice.Lower = FMath::Max(Planted, .3f);
	}
	else if (Swing != ESwing::None)
	{
		Choice.Clip = SwingClip;
		Choice.Time = StrikeClipTime();
		if (StrikeTravelEndAt > 0.f)
		{
			const float RearPlant = HurlerMotion::EventTime(SwingClip, TEXT("rear_plant"), .12f);
			Choice.Lower = Ease(StrikeAge - StrikeEntryAt, RearPlant - StrikeEntryAt)
				* (1.0 - Ease(StrikeAge - StrikeTravelEndAt, .11f * StrikeRate));
		}
		else
		{
			Choice.Lower = SwingClip == EHurlerClip::StrikeGroundStand ? 1.f : bHandPassSwing ? Planted : 0.f;
		}
	}
	else if (SoloAge)
	{
		Choice.Clip = EHurlerClip::SoloRun;
		Choice.Time = *SoloAge;
	}
	else if (IsChargingShot())
	{
		const bool bRun = Speed > RunStrikeSpeed;
		const bool bGround = PracticeMode && PracticeMode->GetGroundSetPiece(*this);
		Choice.Clip = bGround ? EHurlerClip::StrikeGroundStand : PickStrike(false, false, IsGoalModifierHeld(), bRun);
		Choice.Time = StrikeReadyPose(Choice.Clip, GetShotPower());
		Choice.Lower = bGround ? 1.f : 0.f;
	}
	else if (ScoopAge < .6f)
	{
		Choice.Clip = bScoopRun ? EHurlerClip::ScoopGroundRun : EHurlerClip::ScoopGroundStand;
		Choice.Time = ScoopAge;
		Choice.Lower = bScoopRun ? 0.f : Planted;
	}
	else if (RecoveryTime > 0.f && HitAge < .7f)
	{
		Choice.Clip = HitSide > .5f ? EHurlerClip::HitReactSide : EHurlerClip::HitReactFront;
		Choice.Time = HitAge;
		Choice.Lower = 1.f;
	}
	else if (ReactionClip != EHurlerClip::None)
	{
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
		if (Anim && ReactionAge < Anim->ClipLength(ReactionClip))
		{
			Choice.Clip = ReactionClip;
			Choice.Time = ReactionAge;
			Choice.Lower = ReactionClip == EHurlerClip::KeeperGather ? Planted : FMath::Max(Planted, .25f);
		}
	}
	return Choice;
}

void AHurlingPlayer::UpdateAnimation(float DeltaSeconds)
{
	UHurlAnimMetricsSubsystem::FScopedAnimGameThreadTimer AnimGtTimer;
	USkeletalMeshComponent* Body = GetMesh();
	UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Body->GetAnimInstance());
	if (!Anim)
	{
		return;
	}
	// Priority MetaHuman hurlers (controlled player, carrier, receiver) must evaluate at full frame rate without URO
	// frame-skipping; otherwise the hidden DriverMesh gets throttled to 15 Hz, causing 4-frame foot-skate & pose pops.
	if (MetaHumanRig && MetaHumanRig->IsActive())
	{
		const bool bPriorityFullRate = IsPlayerControlled() || HasSliotar() || (Sliotar && Sliotar->GetReceiver() == this);
		if (bPriorityFullRate)
		{
			Body->bEnableUpdateRateOptimizations = false;
			if (USkeletalMeshComponent* MHBody = MetaHumanRig->GetMetaHumanBody())
			{
				MHBody->bEnableUpdateRateOptimizations = false;
			}
		}
	}
	const float Dt = FMath::Max(DeltaSeconds, 0.f);
	const FVector Velocity = Planar(GetVelocity());
	const FVector LocalVelocity = GetActorQuat().UnrotateVector(Velocity);
	const float Speed = static_cast<float>(Velocity.Size());
	const bool bCarry = Sliotar && HasSliotar();
	const FTransform MeshTransform = Body->GetComponentTransform();

	CarryBlend = FMath::FInterpConstantTo(CarryBlend, bCarry ? 1.f : 0.f, Dt, 5.f);
	// The LT jockey shares the guard (jockey) locomotion set and the DefendHook hurley stance.
	const bool bDefensiveStance = IsGuarding() || IsJockeying();
	GuardBlend = FMath::FInterpConstantTo(GuardBlend, bDefensiveStance ? 1.f : 0.f, Dt, 6.f);

	const float Rate = Anim->GaitRate(Speed, CarryBlend > .5f);
	GaitPhase = FMath::Fmod(GaitPhase + Rate * Dt, 1.f);
	GuardPhase = FMath::Fmod(GuardPhase + Anim->GuardRate(Speed) * Dt, 1.f);
	IdlePhase = FMath::Fmod(IdlePhase + Dt / FMath::Max(Anim->ClipLength(EHurlerClip::IdleFree), 1.f), 1.f);

	const FActionChoice Choice = ChooseAction();
	if (Choice.Clip != EHurlerClip::None && Anim->CanPlay(Choice.Clip))
	{
		ActionClip = Choice.Clip;
		ActionTime = Choice.Time;
		ActionLower = Choice.Lower;
		const float Remaining = Anim->ClipLength(ActionClip) - ActionTime;
		const float BlendIn = StrikeTravelEndAt > 0.f && Choice.Clip == SwingClip ? .04f : .08f;
		ActionBlend = FMath::FInterpConstantTo(ActionBlend, FMath::Clamp(Remaining / .14f, 0.f, 1.f), Dt, 1.f / BlendIn);
	}
	else
	{
		ActionBlend = FMath::FInterpConstantTo(ActionBlend, 0.f, Dt, 1.f / .12f);
		if (ActionBlend <= 0.f)
		{
			ActionClip = EHurlerClip::None;
		}
	}

	// Look at the sliotar when it is loose or in the air nearby, turn head during AI shoulder scans, otherwise ahead along the run.
	FVector LookTarget = GetActorLocation() + GetActorForwardVector() * 700.0 + FVector(0, 0, 150);
	bool bLookAtBall = false;
	const bool bScanHeadTurn = !IsPlayerControlled() && ScanHeadTurnRemainingSec > 0.f && !ScanLookWorldTarget.IsNearlyZero();
	const bool bTossedForStrike = bReleasePending && !bHandPassSwing
		&& StrikeAge > HurlerMotion::EventTime(SwingClip, TEXT("toss_start"), StrikeContactAt);
	if (bScanHeadTurn && !bTossedForStrike && Swing == ESwing::None)
	{
		LookTarget = ScanLookWorldTarget;
	}
	else if (Sliotar && (!bCarry || bTossedForStrike || SoloAge)
		&& FVector::DistSquared2D(Sliotar->GetActorLocation(), GetActorLocation()) < FMath::Square(3200.0))
	{
		LookTarget = Sliotar->GetActorLocation();
		bLookAtBall = true;
	}
	const FVector LookWanted = MeshTransform.InverseTransformPositionNoScale(LookTarget);
	LookLocal = Dt > 0.f ? FMath::VInterpTo(LookLocal, LookWanted, Dt, 9.f) : LookWanted;
	const float LookGoal = (ActionBlend > .6f && Choice.Clip != EHurlerClip::None) ? .35f
		: bScanHeadTurn ? UHurlAITuning::GetDefault().ScanHeadTurnLookWeight
		: bLookAtBall ? .9f : .55f;
	LookBlend = FMath::FInterpTo(LookBlend, LookGoal, Dt, 4.f);

	// Lean into acceleration and turns on top of what the clips already carry.
	const float Yaw = GetActorRotation().Yaw;
	float YawRateDegS = PreviousYawRateDegS;
	SkidCooldown = FMath::Max(0.f, SkidCooldown - Dt);
	if (Dt > 0.f)
	{
		if (Speed > 320.f)
		{
			AddKitWear(0.f, 0.f, Dt * (Speed > 600.f ? 0.008f : 0.003f));
		}
		const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
		const float Acceleration = (Speed - PreviousSpeed) / Dt;
		const float YawRate = FMath::FindDeltaAngleDegrees(PreviousYaw, Yaw) / Dt;
		YawRateDegS = YawRate;
		const float MaxFwdRad = FMath::DegreesToRadians(Tuning.MaxForwardAccelLeanDeg);
		const float MaxLatRad = FMath::DegreesToRadians(Tuning.MaxLateralTurnLeanDeg);
		LeanForward = FMath::FInterpTo(LeanForward, FMath::Clamp(Acceleration / 2400.f, -1.f, 1.f) * MaxFwdRad, Dt, 7.f);
		LeanRight = FMath::FInterpTo(LeanRight,
			FMath::Clamp(YawRate / 420.f, -1.f, 1.f) * FMath::Clamp(Speed / Tuning.RunSpeed, 0.f, 1.f) * MaxLatRad, Dt, 6.f);

		// Trigger turf-skid audio, divot spray, turf skid decal, and kit mud on violent braking or cuts.
		// Legacy StopSkid/TurnCutSprint reaction clip overlays run ONLY on the legacy matcher path so they never
		// overwrite native Pose Search PSD_Stops / PSD_Pivots clips in ABP_Hurler_MM.
		const bool bHardBrake = PreviousSpeed > 470.f && Acceleration < -1150.f;
		const bool bHardCut = Speed > 460.f && FMath::Abs(YawRate) > 250.f;
		if ((bHardBrake || bHardCut) && SkidCooldown <= 0.f && Swing == ESwing::None && !SoloAge
			&& Contact == HurlingPractice::EContact::None && RecoveryTime <= 0.f)
		{
			SkidCooldown = 0.85f;
			AddKitWear(0.06f, 0.05f, 0.02f);
			if (HurlAnimCVars::UseLegacyMotionMatcher())
			{
				const EHurlerClip SkidClip = bHardBrake ? EHurlerClip::StopSkid : EHurlerClip::TurnCutSprint;
				if (Anim->CanPlay(SkidClip) && ReactionAge >= 0.45f)
				{
					ReactionClip = SkidClip;
					ReactionAge = 0.f;
				}
			}
			const FVector FootAt = GetActorLocation() - FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight - 4.0);
			if (IsPlayerControlled())
			{
				if (auto* AudioSub = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
				{
					AudioSub->PlayTurfSkid(FootAt);
				}
			}
			if (PracticeMode && PracticeMode->GetPitch())
			{
				if (PracticeMode->GetPitch()->GetLiveProps())
				{
					const FVector Spray = (-Velocity.GetSafeNormal2D() + FVector(0.0, 0.0, 0.35)).GetSafeNormal();
					PracticeMode->GetPitch()->GetLiveProps()->SpawnTurfBurst(FootAt, Spray, 8);
				}
				if (PracticeMode->GetPitch()->GetTurfShells())
				{
					PracticeMode->GetPitch()->GetTurfShells()->StampTurfMark(FootAt, Velocity.Rotation().Yaw, 0.95f);
				}
			}
		}
	}
	PreviousSpeed = Speed;
	PreviousYaw = Yaw;
	PreviousYawRateDegS = YawRateDegS;

	const FVector PlanarDesiredVel = Planar(DesiredMoveVelocity);
	const FVector LocalDesiredVel = GetActorQuat().UnrotateVector(PlanarDesiredVel);
	const FVector2D CurrentVelRF(LocalVelocity.Y, LocalVelocity.X);
	const FVector2D DesiredVelRF(LocalDesiredVel.Y, LocalDesiredVel.X);
	const float DesiredSpeed = static_cast<float>(DesiredVelRF.Size());

	float StickDeltaAngleDeg = 0.f;
	if (Speed > 25.f && DesiredSpeed > 25.f)
	{
		const double Dot = FMath::Clamp(
			FVector::DotProduct(Velocity.GetSafeNormal2D(), PlanarDesiredVel.GetSafeNormal2D()),
			-1.0, 1.0);
		StickDeltaAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(Dot)));
	}
	const bool bCutFlickActive = (StickDeltaAngleDeg > 45.f && Speed > 140.f && DesiredSpeed > 60.f && !IsGuarding());

	float FloorSlopeDeg = 0.f;
	float ResolvedGroundZ = static_cast<float>(GetActorLocation().Z - HurlingPractice::CapsuleHalfHeight);
	if (const UCharacterMovementComponent* CMC = GetCharacterMovement(); CMC && CMC->CurrentFloor.bBlockingHit)
	{
		const double CosSlope = FMath::Clamp(
			FVector::DotProduct(CMC->CurrentFloor.HitResult.ImpactNormal.GetSafeNormal(), FVector::UpVector),
			-1.0, 1.0);
		FloorSlopeDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(CosSlope)));
		ResolvedGroundZ = static_cast<float>(CMC->CurrentFloor.HitResult.ImpactPoint.Z);
	}

	// Section 3.1.5: On the native UE 5.8 Pose Search path (hurl.Anim.UseLegacyMM == 0), skip the legacy
	// game-thread exhaustive MotionMatcher search completely; Pose Search evaluates on worker threads in ABP_Hurler_MM.
	FHurlingMotionPlayback MatchPlayback;
	if (HurlAnimCVars::UseLegacyMotionMatcher())
	{
		float DesiredYawRateDegS = YawRateDegS;
		if (DesiredSpeed > 60.f && !IsGuarding())
		{
			const float DesiredAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(DesiredVelRF.X, DesiredVelRF.Y)));
			DesiredYawRateDegS = FMath::Clamp(DesiredAngleDeg * 3.8f, -480.f, 480.f);
		}
		FName MatchTag = TEXT("Locomotion");
		if (IsGuarding())
		{
			MatchTag = TEXT("Guard");
		}
		else if (FeintState.IsActive())
		{
			MatchTag = TEXT("Feint");
		}
		else if (Speed < 30.f && DesiredSpeed < 40.f)
		{
			MatchTag = TEXT("Idle");
		}
		else if (Speed < 165.f && DesiredSpeed > 260.f)
		{
			MatchTag = TEXT("Start");
		}
		else if (Speed > 300.f && DesiredSpeed < 60.f)
		{
			MatchTag = TEXT("Stop");
		}
		else if (Speed > 250.f && FMath::Abs(DesiredYawRateDegS) > 135.f)
		{
			MatchTag = TEXT("Cut");
		}
		FHurlingMotionQuery MatchQuery;
		MatchQuery.DesiredVelLocal = DesiredVelRF;
		MatchQuery.CurrentSpeed = Speed;
		MatchQuery.DesiredYawRateDegS = DesiredYawRateDegS;
		MatchQuery.DesiredTag = MatchTag;
		MatchQuery.BuildPredictedTrajectory(CurrentVelRF, DesiredVelRF, YawRateDegS, DesiredYawRateDegS);
		const bool bMatched = !IsKeeper() && MotionMatcher.Advance(Dt, MatchQuery);
		if (bMatched)
		{
			MatchPlayback = MotionMatcher.GetPlayback();
		}
	}

	FHurlerPoseInput Input;
	Input.Speed = Speed;
	Input.MoveLocal = FVector2D(LocalVelocity.Y, LocalVelocity.X) / FMath::Max(Speed, 1.f);
	Input.GaitPhase = GaitPhase;
	Input.GuardPhase = GuardPhase;
	Input.IdlePhase = IdlePhase;
	Input.CarryAlpha = CarryBlend;
	Input.GuardAlpha = GuardBlend;
	Input.bKeeper = IsKeeper();
	Input.Action = ActionClip;
	Input.ActionTime = ActionTime;
	Input.ActionWeight = ActionBlend;
	Input.ActionLower = ActionLower;
	Input.LookLocal = LookLocal;
	Input.LookWeight = LookBlend;
	Input.DeltaSeconds = Dt;
	Input.DesiredVelocityWS = PlanarDesiredVel;
	Input.StickDeltaAngleDeg = StickDeltaAngleDeg;
	Input.bCutFlickActive = bCutFlickActive;
	Input.ArchetypeIndex = GetArchetypeIndex();
	Input.FloorSlopeDeg = FloorSlopeDeg;
	Input.bEnableFootLock = GetCharacterMovement()->IsMovingOnGround() && Swing == ESwing::None;
	Input.GroundZ = ResolvedGroundZ;
	if (MatchPlayback.IsValid() && MatchPlayback.ActiveSequence)
	{
		Input.MatchedActiveSeq = MatchPlayback.ActiveSequence;
		Input.MatchedActiveTime = MatchPlayback.ActiveTime;
		Input.bMatchedActiveLoop = MatchPlayback.bActiveLoop;
		Input.MatchedPrevSeq = MatchPlayback.PrevSequence;
		Input.MatchedPrevTime = MatchPlayback.PrevTime;
		Input.bMatchedPrevLoop = MatchPlayback.bPrevLoop;
		Input.MatchedBlendAlpha = MatchPlayback.BlendAlpha;
		Input.bMatchedContactL = MatchPlayback.bContactL;
		Input.bMatchedContactR = MatchPlayback.bContactR;
		Input.WarpVelocityAngleRad = Speed > 50.f ? static_cast<float>(FMath::Atan2(CurrentVelRF.X, FMath::Max(CurrentVelRF.Y, 10.0))) : 0.f;
		const float ClipSpeed = MotionMatcher.bHasCurrentFrame ? FMath::Max(MotionMatcher.CurrentFrame.Speed, 120.f) : 350.f;
		Input.WarpStrideScale = Speed > 60.f ? FMath::Clamp(Speed / ClipSpeed, 0.78f, 1.25f) : 1.f;
	}
	if (ActiveSkillEntry && ActiveSkillEntry->GetSequence())
	{
		const float SkillDur = FMath::Max(ActiveSkillEntry->Duration, 0.2f);
		const float FadeIn = FMath::Clamp(ActiveSkillAge / 0.08f, 0.f, 1.f);
		const float FadeOut = bActiveSkillLoop ? 1.f : FMath::Clamp((SkillDur - ActiveSkillAge) / 0.12f, 0.f, 1.f);
		Input.SkillOverlaySeq = ActiveSkillEntry->GetSequence();
		Input.SkillOverlayTime = ActiveSkillAge;
		Input.SkillOverlayWeight = FMath::Min(FadeIn, FadeOut);
		Input.SkillOverlayLower = ActiveSkillLower;
		Input.bSkillOverlayLoop = bActiveSkillLoop;
		if (bActiveSkillReachWarp)
		{
			Input.BallReachWarp = HurlingBallWarper::BuildReachWarp(
				ActiveBallInterceptWorld, MeshTransform, EHurlingReachLimb::LeftHand,
				ActiveSkillAge, ActiveSkillEntry->ContactTime, Input.SkillOverlayWeight);
		}
	}
	else if (Sliotar && !HasSliotar() && Sliotar->GetReceiver() == this)
	{
		// Pre-intercept Active-Touch reach warp as a pass arrives in flight!
		FVector InterceptWorld = FVector::ZeroVector;
		float TimeToIntercept = 0.f;
		if (HurlingBallWarper::PredictBallIntercept(
			Sliotar->GetActorLocation(), Sliotar->GetFlightVelocity(), static_cast<float>(GetWorld()->GetGravityZ()),
			GetActorLocation() + FVector(0.0, 0.0, 42.0), 150.f, InterceptWorld, TimeToIntercept, Velocity))
		{
			Input.BallReachWarp = HurlingBallWarper::BuildReachWarp(
				InterceptWorld, MeshTransform, EHurlingReachLimb::LeftHand,
				0.35f - TimeToIntercept, 0.35f, 0.75f, 0.22f);
		}
	}

	const bool bStrikePose = StrikeTravelEndAt > 0.f && Choice.Clip == SwingClip;
	const float Procedural = SoloAge ? 1.f - ActionBlend : bStrikePose ? 1.f - ActionBlend * ActionLower : 1.f;
	Input.LeanForward = LeanForward * Procedural;
	Input.LeanRight = LeanRight * Procedural;
	if (bStrikePose && bReleasePending && StrikeAge > StrikeContactAt)
	{
		// The capsule already moved this tick. Put the exact impact pose back at its authored ground position.
		const auto Keys = HurlerMotion::StrikeTravel(SwingClip);
		Input.StrikeForwardCorrection = HurlerMotion::TravelDistance(Keys, StrikeContactAt) - HurlerMotion::TravelDistance(Keys, StrikeAge);
	}
	if (SoloAge.IsSet())
	{
		Input.HurleyCarryState = EHurleyCarry::Solo;
	}
	else if (bDefensiveStance)
	{
		Input.HurleyCarryState = EHurleyCarry::DefendHook;
	}
	else if (HasSliotar())
	{
		Input.HurleyCarryState = EHurleyCarry::BallCarry;
	}
	else if (Sliotar && FVector::DistSquared2D(GetActorLocation(), Sliotar->GetActorLocation()) < FMath::Square(850.0)
		&& Sliotar->GetState() != ESliotarState::Carried)
	{
		Input.HurleyCarryState = EHurleyCarry::TwoHandReady;
	}
	else if (Speed > 590.f)
	{
		Input.HurleyCarryState = EHurleyCarry::SprintPump;
	}
	else
	{
		Input.HurleyCarryState = EHurleyCarry::OneHandRun;
	}
	Anim->SetInput(Input);
}
