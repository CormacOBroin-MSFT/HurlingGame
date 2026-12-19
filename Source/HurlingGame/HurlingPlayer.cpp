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
#include "HurlingGameState.h"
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
	using HurlPlayerShared::RunSpeed;
	using HurlPlayerShared::SprintSpeed;
	using HurlPlayerShared::HandPassRange;
	using HurlPlayerShared::StrikeRate;
	using HurlPlayerShared::HandPassContact;
	using HurlPlayerShared::HandPassFollow;
	using HurlPlayerShared::HandPassEnd;
	using HurlPlayerShared::RunStrikeSpeed;
	using HurlPlayerShared::CarrySocket;
	using HurlPlayerShared::GripSocket;
	using HurlPlayerShared::BasSocket;
	using HurlPlayerShared::SoloTiming;
	using HurlPlayerShared::Planar;
	using HurlPlayerShared::Ease;
	using HurlPlayerShared::StrikeReadyPose;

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
	AppearancePart = CreateDefaultSubobject<UHurlAppearanceComponent>(TEXT("HurlAppearance"));
	LocomotionPart = CreateDefaultSubobject<UHurlLocomotionComponent>(TEXT("HurlLocomotion"));
	AnimDriverPart = CreateDefaultSubobject<UHurlAnimDriverComponent>(TEXT("HurlAnimDriver"));
	TacklePart = CreateDefaultSubobject<UHurlTackleComponent>(TEXT("HurlTackle"));
	FieldingPart = CreateDefaultSubobject<UHurlFieldingComponent>(TEXT("HurlFielding"));
	BallCarryPart = CreateDefaultSubobject<UHurlBallCarryComponent>(TEXT("HurlBallCarry"));
	StrikePart = CreateDefaultSubobject<UHurlStrikeComponent>(TEXT("HurlStrike"));
	StrikeIntentPart = CreateDefaultSubobject<UHurlStrikeIntentComponent>(TEXT("HurlStrikeIntent"));
}

void AHurlingPlayer::AddKitWear(float MudDelta, float GrassDelta, float SweatDelta)
{
	AppearancePart->AddKitWear(MudDelta, GrassDelta, SweatDelta);
}

void AHurlingPlayer::ResetKitWear()
{
	AppearancePart->ResetKitWear();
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
	return AppearancePart->GetArchetypeMesh();
}

void AHurlingPlayer::ApplyTeamLook()
{
	AppearancePart->ApplyTeamLook();
}

void AHurlingPlayer::SetMatchClub(int32 ClubIndex)
{
	if (MatchClub != ClubIndex)
	{
		MatchClub = ClubIndex;
		ApplyTeamLook();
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
		AppearancePart->EquipPrototypeGear();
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
		// Team decisions in the mode's tick land before every hurler acts on them this frame.
		AddTickPrerequisiteActor(PracticeMode);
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

void AHurlingPlayer::ApplyDriveInput(const FVector2D& RawStick, float RawSprint, bool bGuard, float DeltaSeconds, bool bSolo)
{
	bSoloInputHeld = bSolo;
	if (!bSolo && !bSoloHeld)
	{
		bSoloSuppressedUntilRelease = false;
	}
	LocomotionPart->ApplyDriveInput(RawStick, RawSprint, bGuard, DeltaSeconds);
}

void AHurlingPlayer::AimSetPiece(const FVector& Direction)
{
	LocomotionPart->AimSetPiece(Direction);
}

void AHurlingPlayer::GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds, bool bWantsSprint)
{
	LocomotionPart->GuideTo(Destination, Pace, bGuard, DeltaSeconds, bWantsSprint);
}

float AHurlingPlayer::GetMaxRunSpeed() const
{
	return LocomotionPart->GetMaxRunSpeed();
}

void AHurlingPlayer::RunTimedTo(const FVector& Destination, float SpeedCmS, float DeltaSeconds)
{
	LocomotionPart->RunTimedTo(Destination, SpeedCmS, DeltaSeconds);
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
	}
}

FVector AHurlingPlayer::StrikeContactWorld() const
{
	if (PracticeMode)
	{
		if (const auto Mark = PracticeMode->GetGroundSetPiece(*this))
		{
			return *Mark;
		}
	}
	FVector Local;
	const FName Overlay = AnimDriverPart->ActiveSkillEntry ? AnimDriverPart->ActiveSkillEntry->Id : NAME_None;
	if (!(MetaHumanRig && MetaHumanRig->IsActive() && MetaHumanRig->GetStrikeContactLocal(SwingClip, Overlay, Local)))
	{
		Local = HurlerMotion::ContactPoint(SwingClip, FVector(-20, 70, 100));
	}
	if (StrikeTravelEndAt > 0.f && StrikeAge > StrikeContactAt)
	{
		// The capsule has travelled past the impact this tick; the pose is held at its authored ground position.
		const auto Keys = HurlerMotion::StrikeTravel(SwingClip);
		Local.Y += HurlerMotion::TravelDistance(Keys, StrikeContactAt) - HurlerMotion::TravelDistance(Keys, StrikeAge);
	}
	return CarryMeshTransform().TransformPosition(Local);
}

void AHurlingPlayer::ReleaseStrike()
{
	bReleasePending = false;
	Sliotar->SetActorLocation(StrikeContactWorld(), false, nullptr, ETeleportType::TeleportPhysics);
	PlayBall();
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
	return LocomotionPart->IsGuarding();
}

int32 AHurlingPlayer::GetPassTarget() const
{
	return CanSwing() && !IsChargingShot()
		? HurlingPractice::FindPassGate(Sliotar->GetActorLocation(), LocomotionPart->DriveDirection) : INDEX_NONE;
}

void AHurlingPlayer::ClearToward(const FVector& Destination)
{
	if (CanSwing(/*bAllowSolo=*/true))
	{
		LocomotionPart->DriveDirection = (Destination - GetActorLocation()).GetSafeNormal2D();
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
	AnimDriverPart->HitAge = 0.f;
	AnimDriverPart->HitSide = FMath::Abs(Local.Y) > FMath::Abs(Local.X) ? 1.f : 0.f;
}

void AHurlingPlayer::ReactToSave(const FVector& ContactPoint, double ParrySide)
{
	AnimDriverPart->ReactToSave(ContactPoint, ParrySide);
}

void AHurlingPlayer::CelebrateScore(bool bGoal)
{
	AnimDriverPart->CelebrateScore(bGoal);
}

void AHurlingPlayer::Concede()
{
	AnimDriverPart->Concede();
}

void AHurlingPlayer::GatherSliotar()
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(GetMesh()->GetAnimInstance());
	if (Anim && Anim->CanPlay(EHurlerClip::KeeperGather))
	{
		AnimDriverPart->ReactionClip = EHurlerClip::KeeperGather;
		AnimDriverPart->ReactionAge = 0.f;
		ScoopAge = 10.f;
	}
}

void AHurlingPlayer::StartSkillOverlay(const FHurlingSkillEntry* Entry, float LowerWeight, bool bLoop,
	const FVector& InterceptWorld, bool bUseReachWarp)
{
	AnimDriverPart->StartSkillOverlay(Entry, LowerWeight, bLoop, InterceptWorld, bUseReachWarp);
}

void AHurlingPlayer::ClearSkillOverlay()
{
	AnimDriverPart->ClearSkillOverlay();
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
			AnimDriverPart->ReactionClip = EHurlerClip::CatchHighField;
			AnimDriverPart->ReactionAge = 0.f;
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
		AnimDriverPart->ReactionClip = EHurlerClip::ReceiveCatch;
		AnimDriverPart->ReactionAge = 0.f;
		ScoopAge = 10.f;
	}
}

void AHurlingPlayer::NotifyHookAttempt(bool bFromBehind)
{
	AnimDriverPart->NotifyHookAttempt(bFromBehind);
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
	AnimDriverPart->PlayReaction(Clip);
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
				: PracticeMode->FindReceiver(*this, QueuedShotAim.Get(LocomotionPart->DriveDirection)));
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
	if (AnimDriverPart->ActiveSkillEntry && AnimDriverPart->ActiveSkillEntry->Category == TEXT("Solo"))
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
	if (!FeintState.TryTriggerStrikeFeint(true, LocomotionPart->DriveDirection, GetActorForwardVector(), GetActorRightVector()))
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
		if (AnimDriverPart->ActiveSkillEntry && AnimDriverPart->ActiveSkillEntry->Category == TEXT("Jostle"))
		{
			ClearSkillOverlay();
		}
		return false;
	}
	GetCharacterMovement()->AddImpulse(Out.CarrierLateralImpulse * DeltaSeconds * 12.f, true);
	Defender.GetCharacterMovement()->AddImpulse(Out.DefenderLateralImpulse * DeltaSeconds * 12.f, true);
	if (Swing == ESwing::None && !SoloAge && !FeintState.IsActive()
		&& (!AnimDriverPart->ActiveSkillEntry || AnimDriverPart->ActiveSkillEntry->Category != TEXT("Jostle")))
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
			&& !PracticeMode->FindReceiver(*this, LocomotionPart->DriveDirection))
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
	AHurlingPlayer* Runner = ThroughAssist == EHurlPassAssist::Manual ? nullptr : PracticeMode->FindThroughBallReceiver(*this, LocomotionPart->DriveDirection);
	if (SoloAge.IsSet())
	{
		bStrikeFromSolo = true;
		bSoloSuppressedUntilRelease = true;
	}
	QueuedSwing = ESwing::Pass;
	QueuedPassKind = EHurlPassKind::Through;
	QueuedPassTarget = Runner;
	QueuedShotAim = LocomotionPart->DriveDirection;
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
	const FVector Along = (LocomotionPart->DriveDirection.IsNearlyZero() ? GetActorForwardVector() : LocomotionPart->DriveDirection).GetSafeNormal2D();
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
	LocomotionPart->DriveDirection = Start.GetRotation().GetForwardVector();
	SwingDirection = LocomotionPart->DriveDirection;
	QueuedPassTarget.Reset();
	StrikeReceiver.Reset();
	AIReception.Reset();
	ClearAIScanMemory();
	NextScanSide = (ShirtNumber % 2 == 0) ? 1 : -1;
	LocomotionPart->StaminaState.Reset();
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
	AnimDriverPart->MotionMatcher.Reset();
	InputBuffer.Clear();
	SoloRhythm.Reset();
	JostleState.Reset();
	FeintState.Reset();
	ClearSkillOverlay();
	LocomotionPart->DesiredMoveVelocity = FVector::ZeroVector;
	AnimDriverPart->PreviousYawRateDegS = 0.f;
	AnimDriverPart->PreviousYaw = static_cast<float>(Start.Rotator().Yaw);
	bJostledThisTick = false;
	Contact = HurlingPractice::EContact::None;
	ContactAge = AnimDriverPart->SkidCooldown = 0.f;
	bContactPending = LocomotionPart->bGuarding = false;
	RecoveryTime = AnimDriverPart->SaveTime = 0.f;
	AnimDriverPart->SaveSide = AnimDriverPart->SaveHeight = 0.0;
	AnimDriverPart->GaitPhase = AnimDriverPart->GuardPhase = AnimDriverPart->IdlePhase = 0.f;
	AnimDriverPart->CarryBlend = AnimDriverPart->GuardBlend = AnimDriverPart->ActionBlend = AnimDriverPart->LookBlend = 0.f;
	AnimDriverPart->ActionClip = EHurlerClip::None;
	AnimDriverPart->ActionTime = AnimDriverPart->ActionLower = 0.f;
	AnimDriverPart->LookLocal = FVector::ZeroVector;
	AnimDriverPart->LeanForward = AnimDriverPart->LeanRight = AnimDriverPart->PreviousSpeed = 0.f;
	LocomotionPart->SprintRamp = LocomotionPart->CutCommitRemaining = LocomotionPart->CutExitBoostRemaining = 0.f;
	LocomotionPart->StickFlickHistory.Reset();
	ScoopAge = AnimDriverPart->HitAge = AnimDriverPart->ReactionAge = 10.f;
	ScoopOrigin = FVector::ZeroVector;
	bScoopRun = false;
	AnimDriverPart->HitSide = 0.f;
	AnimDriverPart->ReactionClip = EHurlerClip::None;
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
		if (AnimDriverPart->ActiveSkillEntry && AnimDriverPart->ActiveSkillEntry->Category == TEXT("Jostle"))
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
	AnimDriverPart->StepSkillOverlay(DeltaSeconds);
	RecoveryTime = FMath::Max(0.f, RecoveryTime - DeltaSeconds);
	AnimDriverPart->SaveTime = FMath::Max(0.f, AnimDriverPart->SaveTime - DeltaSeconds);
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
	AnimDriverPart->HitAge = FMath::Min(10.f, AnimDriverPart->HitAge + DeltaSeconds);
	AnimDriverPart->ReactionAge = FMath::Min(10.f, AnimDriverPart->ReactionAge + DeltaSeconds);
	UpdateAnimation(DeltaSeconds);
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
	// Gameplay owns the launch: it never waits on, or depends on the order of, skeletal evaluation.
	if (HasSliotar() && bReleasePending && StrikeAge >= StrikeContactAt)
	{
		ReleaseStrike();
	}
}

namespace
{
	using HurlPlayerShared::PickStrike;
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
	SwingDirection = QueuedShotAim.Get(LocomotionPart->DriveDirection);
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
		const FHurlingSkillEntry* ForcedSkill = StrikeOverlayOverride.IsNone() ? nullptr
			: FHurlingSkillLibrary::Get().FindById(StrikeOverlayOverride);
		if (!bGroundSetPiece && ForcedSkill)
		{
			StartSkillOverlay(ForcedSkill, bStrikeRun ? 0.30f : 0.85f, false);
		}
		else if (!bGroundSetPiece && (bWeakSide || bPressured))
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
		else if (AnimDriverPart->ActiveSkillEntry)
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
		AnimDriverPart->GaitPhase = .5f; // The exit lands on the right boot in the authored clips.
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

bool AHurlingPlayer::IsKeeperOnTheBall() const
{
	return AnimDriverPart->IsKeeperOnTheBall();
}

bool AHurlingPlayer::IsInKeeperGoalStance() const
{
	return AnimDriverPart->IsInKeeperGoalStance();
}

void AHurlingPlayer::UpdateAnimation(float DeltaSeconds)
{
	AnimDriverPart->UpdateAnimation(DeltaSeconds);
}
