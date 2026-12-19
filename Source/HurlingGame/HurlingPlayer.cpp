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
	using HurlPlayerShared::GripSocket;
	using HurlPlayerShared::BasSocket;
	using HurlPlayerShared::SoloTiming;
	using HurlPlayerShared::Planar;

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
		BallCarryPart->SoloFaceInGrip = FVector::YAxisVector;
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
			BallCarryPart->SoloFaceInGrip = BasFaceInGripSpace(Rig->GetRefSkeleton());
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
	BallCarryPart->NoteSoloInput(bSolo);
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
	return BallCarryPart->SocketWorld(Socket);
}

FVector AHurlingPlayer::GetCarryHandWorld() const
{
	return BallCarryPart->GetCarryHandWorld();
}

FVector AHurlingPlayer::GetHurleyGripWorld() const
{
	return BallCarryPart->GetHurleyGripWorld();
}

FVector AHurlingPlayer::GetHurleyBasWorld() const
{
	return BallCarryPart->GetHurleyBasWorld();
}

FVector AHurlingPlayer::GetHurleyBasFaceWorld() const
{
	return BallCarryPart->GetHurleyBasFaceWorld();
}

FTransform AHurlingPlayer::CarryMeshTransform() const
{
	return BallCarryPart->CarryMeshTransform();
}

FVector AHurlingPlayer::CarryPosition() const
{
	return BallCarryPart->CarryPosition();
}

void AHurlingPlayer::SnapBallToHand()
{
	BallCarryPart->SnapBallToHand();
}

bool AHurlingPlayer::CanSwing(bool bAllowSolo) const
{
	return HasSliotar() && StrikePart->Swing == ESwing::None && QueuedSwing == ESwing::None
		&& (bAllowSolo || !BallCarryPart->SoloAge) && TacklePart->Contact == HurlingPractice::EContact::None && RecoveryTime <= 0.f
		&& (!PracticeMode || !PracticeMode->IsPlayStopped());
}

bool AHurlingPlayer::IsTossingSliotar() const
{
	return StrikePart->IsTossingSliotar();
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
	BallCarryPart->bSoloSuppressedUntilRelease = false;
	StrikePart->bStrikeFromSolo = false;
	FinishStrike();
	ResetSolo();
}

void AHurlingPlayer::ReceiveContact(const FVector& VelocityDelta, float Recovery)
{
	TacklePart->ReceiveContact(VelocityDelta, Recovery);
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
	FieldingPart->GatherSliotar();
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
	return FieldingPart->IsHighBallOverhead(OutInterceptWorld);
}

bool AHurlingPlayer::TryJumpCatch(const FVector& TargetWorld)
{
	return FieldingPart->TryJumpCatch(TargetWorld);
}

void AHurlingPlayer::NotifyPassCatch(bool bWasLeaping, const FVector& CatchWorld)
{
	FieldingPart->NotifyPassCatch(bWasLeaping, CatchWorld);
}

void AHurlingPlayer::NotifyHookAttempt(bool bFromBehind)
{
	AnimDriverPart->NotifyHookAttempt(bFromBehind);
}

bool AHurlingPlayer::StartContact(HurlingPractice::EContact Action)
{
	return TacklePart->StartContact(Action);
}

EHurlTackleBallState AHurlingPlayer::GetTackleBallState() const
{
	return BallCarryPart->GetTackleBallState();
}

float AHurlingPlayer::GetStrikeTimeToContactSec() const
{
	return StrikePart->GetStrikeTimeToContactSec();
}

float AHurlingPlayer::GetTimeToBasContactSec() const
{
	return BallCarryPart->GetTimeToBasContactSec();
}

float AHurlingPlayer::GetTackleTimingErrorSec(EHurlTackleKind Kind) const
{
	return TacklePart->GetTackleTimingErrorSec(Kind);
}

EHurlTackleKind AHurlingPlayer::PreviewStickTackle(const AHurlingPlayer*& OutTarget, bool& bOutInReach) const
{
	return TacklePart->PreviewStickTackle(OutTarget, bOutInReach);
}

bool AHurlingPlayer::IsJockeying() const
{
	return TacklePart->IsJockeying();
}

bool AHurlingPlayer::IsJockeySet() const
{
	return TacklePart->IsJockeySet();
}

void AHurlingPlayer::PlayTackleClip(EHurlerClip Clip)
{
	TacklePart->PlayTackleClip(Clip);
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
	BallCarryPart->BeginSoloInput();
}

bool AHurlingPlayer::TrySolo()
{
	return BallCarryPart->TrySolo();
}

bool AHurlingPlayer::CanHandPassTo(const AHurlingPlayer* Receiver) const
{
	return StrikePart->CanHandPassTo(Receiver);
}

void AHurlingPlayer::StartPopUpStrike()
{
	StrikePart->StartPopUpStrike();
}

void AHurlingPlayer::NotifyHandReturnsExhausted()
{
	BallCarryPart->NotifyHandReturnsExhausted();
}

void AHurlingPlayer::AdvanceSolo(float DeltaSeconds)
{
	BallCarryPart->AdvanceSolo(DeltaSeconds);
}

void AHurlingPlayer::ResetSolo()
{
	BallCarryPart->ResetSolo();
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
	return TacklePart->TickJostleWith(Defender, DeltaSeconds);
}

bool AHurlingPlayer::TickAITackle(const AHurlingPlayer& Carrier, float DeltaSeconds, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng)
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FVector Offset = GetActorLocation() - Carrier.GetActorLocation();
	const float Distance = static_cast<float>(Offset.Size2D());
	// A marker tracking the carrier closely settles into his jockey, as LT does for the human, but only at the jockey's pace:
	// a chaser running in at full tilt is not set.
	TacklePart->JockeyHeldSec = Distance <= UHurlAITuning::GetDefault().AIDefenderJockeyDistCm && Planar(GetVelocity()).Size() <= Tackle.JockeyMaxSpeedCmS
		? TacklePart->JockeyHeldSec + DeltaSeconds : 0.f;
	if (AITackleCooldown > 0.f || RecoveryTime > 0.f || TacklePart->Contact != HurlingPractice::EContact::None || !Carrier.HasSliotar())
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
		TacklePart->JockeyHeldSec = 0.f;
	}
}

HurlingPractice::EStrikeStance AHurlingPlayer::GetCurrentStrikeStance() const
{
	return StrikePart->GetCurrentStrikeStance();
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
		if (BallCarryPart->SoloAge.IsSet())
		{
			StrikePart->bStrikeFromSolo = true;
			BallCarryPart->bSoloSuppressedUntilRelease = true;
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
	if (BallCarryPart->SoloAge.IsSet())
	{
		StrikePart->bStrikeFromSolo = true;
		BallCarryPart->bSoloSuppressedUntilRelease = true;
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
	if (BallCarryPart->SoloAge.IsSet())
	{
		StrikePart->bStrikeFromSolo = true;
		BallCarryPart->bSoloSuppressedUntilRelease = true;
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
		if (BallCarryPart->SoloAge.IsSet())
		{
			StrikePart->bStrikeFromSolo = true;
			BallCarryPart->bSoloSuppressedUntilRelease = true;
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
			if (BallCarryPart->SoloAge.IsSet())
			{
				StrikePart->bStrikeFromSolo = true;
				BallCarryPart->bSoloSuppressedUntilRelease = true;
			}
			QueuedSwing = ESwing::Shot;
			if (BallCarryPart->SoloAge && *BallCarryPart->SoloAge < SoloTiming().Catch)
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

bool AHurlingPlayer::TryCollect(double Reach, double Height)
{
	return FieldingPart->TryCollect(Reach, Height);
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
			&& TacklePart->Contact == HurlingPractice::EContact::None && RecoveryTime <= 0.f && Sliotar->CanCollect(*this))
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
	TacklePart->GroundFlick();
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
	StrikePart->SwingDirection = LocomotionPart->DriveDirection;
	QueuedPassTarget.Reset();
	StrikePart->StrikeReceiver.Reset();
	AIReception.Reset();
	ClearAIScanMemory();
	NextScanSide = (ShirtNumber % 2 == 0) ? 1 : -1;
	LocomotionPart->StaminaState.Reset();
	TacklePart->ContactMomentum = FVector::ZeroVector;
	LoseSliotar();
	BallCarryPart->bSoloHeld = BallCarryPart->bSoloInputHeld = BallCarryPart->bSoloBasContact = false;
	BallCarryPart->AISoloHoldRemaining = 0.f;
	FieldingPart->HighFieldLeapRemaining = FieldingPart->JumpCatchCooldown = AITackleCooldown = 0.f;
	AIPlannedTackle = EHurlTackleKind::None;
	AIPlannedTackleIn = AIEngagedSec = TacklePart->JockeyHeldSec = 0.f;
	TacklePart->bJockeyInput = TacklePart->bContactFromJockey = false;
	TacklePart->ContactTarget.Reset();
	TacklePart->ContactTackleKind = EHurlTackleKind::None;
	TacklePart->ContactClip = EHurlerClip::None;
	StrikePart->TossWindowSec = 0.f;
	StrikePart->StrikeLaunchSpeed = ShotPower = 0.f;
	StrikeLoftInput = ShotLoftInput = 0.f;
	bGoalAttempt = false;
	ThroughStartedAt.Reset();
	QueuedPassKind = StrikePart->SwingPassKind = EHurlPassKind::Standard;
	ThroughPower = 0.f;
	AnimDriverPart->MotionMatcher.Reset();
	InputBuffer.Clear();
	BallCarryPart->SoloRhythm.Reset();
	TacklePart->JostleState.Reset();
	FeintState.Reset();
	ClearSkillOverlay();
	LocomotionPart->DesiredMoveVelocity = FVector::ZeroVector;
	AnimDriverPart->PreviousYawRateDegS = 0.f;
	AnimDriverPart->PreviousYaw = static_cast<float>(Start.Rotator().Yaw);
	TacklePart->bJostledThisTick = false;
	TacklePart->Contact = HurlingPractice::EContact::None;
	TacklePart->ContactAge = AnimDriverPart->SkidCooldown = 0.f;
	TacklePart->bContactPending = LocomotionPart->bGuarding = false;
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
	FieldingPart->ScoopAge = AnimDriverPart->HitAge = AnimDriverPart->ReactionAge = 10.f;
	FieldingPart->ScoopOrigin = FVector::ZeroVector;
	FieldingPart->bScoopRun = false;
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
	TacklePart->StepJostleDecay(DeltaSeconds);
	FieldingPart->StepLeapCooldowns(DeltaSeconds);
	AITackleCooldown = FMath::Max(0.f, AITackleCooldown - DeltaSeconds);
	ProcessInputBuffer();
	BallCarryPart->StepHeldSolo();
	AdvanceSolo(DeltaSeconds);
	StrikePart->StepSwing(DeltaSeconds);
	AnimDriverPart->StepSkillOverlay(DeltaSeconds);
	RecoveryTime = FMath::Max(0.f, RecoveryTime - DeltaSeconds);
	AnimDriverPart->SaveTime = FMath::Max(0.f, AnimDriverPart->SaveTime - DeltaSeconds);
	TacklePart->StepJockey(DeltaSeconds);
	TacklePart->StepContact(DeltaSeconds);
	FieldingPart->ScoopAge = FMath::Min(10.f, FieldingPart->ScoopAge + DeltaSeconds);
	AnimDriverPart->HitAge = FMath::Min(10.f, AnimDriverPart->HitAge + DeltaSeconds);
	AnimDriverPart->ReactionAge = FMath::Min(10.f, AnimDriverPart->ReactionAge + DeltaSeconds);
	UpdateAnimation(DeltaSeconds);
	if (!Sliotar || (PracticeMode && PracticeMode->IsPlayStopped()))
	{
		return;
	}
	FieldingPart->StepLooseBall();
	StrikePart->StepRelease();
}

void AHurlingPlayer::StopStrikeTravel()
{
	StrikePart->StopStrikeTravel();
}

void AHurlingPlayer::FinishStrike()
{
	StrikePart->FinishStrike();
}

float AHurlingPlayer::StrikeClipTime() const
{
	return StrikePart->StrikeClipTime();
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
