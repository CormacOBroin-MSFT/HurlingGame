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
	AIAgentPart = CreateDefaultSubobject<UHurlAIAgentComponent>(TEXT("HurlAIAgent"));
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
	return StrikeIntentPart->CanSwing(bAllowSolo);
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
	return StrikeIntentPart->TryAIPass(Direction);
}

bool AHurlingPlayer::TryAIPassTo(AHurlingPlayer& Target)
{
	return StrikeIntentPart->TryAIPassTo(Target);
}

void AHurlingPlayer::BeginAIReception(EHurlReceptionKind Kind, double NowSec, bool bUnderPressure,
	bool bArrivedInAir, float ArrivalHeightCm, const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning)
{
	AIAgentPart->BeginAIReception(Kind, NowSec, bUnderPressure, bArrivedInAir, ArrivalHeightCm, Preset, Tuning);
}

void AHurlingPlayer::TickAIReception(float DeltaSeconds)
{
	AIAgentPart->TickAIReception(DeltaSeconds);
}

bool AHurlingPlayer::IsAIReadyToAct() const
{
	return AIAgentPart->IsAIReadyToAct();
}

void AHurlingPlayer::TickAIScan(float DeltaSeconds, double NowSec, const TArray<TObjectPtr<AHurlingPlayer>>& Teammates,
	const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning, FRandomStream& Rng)
{
	AIAgentPart->TickAIScan(DeltaSeconds, NowSec, Teammates, Preset, Tuning, Rng);
}

void AHurlingPlayer::RecordScannedTeammate(const AHurlingPlayer* Teammate, double NowSec)
{
	AIAgentPart->RecordScannedTeammate(Teammate, NowSec);
}

void AHurlingPlayer::HearCall(const AHurlingPlayer& Caller, double NowSec, float HeadTurnSec, float LookHeightCm)
{
	AIAgentPart->HearCall(Caller, NowSec, HeadTurnSec, LookHeightCm);
}

void AHurlingPlayer::ClearAIScanMemory()
{
	AIAgentPart->ClearAIScanMemory();
}

bool AHurlingPlayer::HasRecentlyScanned(const AHurlingPlayer* Teammate, double NowSec, float MemorySec) const
{
	return AIAgentPart->HasRecentlyScanned(Teammate, NowSec, MemorySec);
}

bool AHurlingPlayer::TryAIShot(const FVector& Direction, float Power, bool bGoal)
{
	return StrikeIntentPart->TryAIShot(Direction, Power, bGoal);
}

bool AHurlingPlayer::IsGuarding() const
{
	return LocomotionPart->IsGuarding();
}

int32 AHurlingPlayer::GetPassTarget() const
{
	return StrikeIntentPart->GetPassTarget();
}

void AHurlingPlayer::ClearToward(const FVector& Destination)
{
	StrikeIntentPart->ClearToward(Destination);
}

void AHurlingPlayer::LoseSliotar()
{
	StrikeIntentPart->ShotStartedAt.Reset();
	StrikeIntentPart->ThroughStartedAt.Reset();
	StrikeIntentPart->QueuedShotAim.Reset();
	StrikeIntentPart->QueuedPassTarget.Reset();
	StrikeIntentPart->QueuedSwing = ESwing::None;
	StrikeIntentPart->QueuedPassKind = EHurlPassKind::Standard;
	AIAgentPart->AIReception.Reset();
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
	return StrikeIntentPart->GetShotPower();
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
	return StrikeIntentPart->TryStrikeFeint();
}

bool AHurlingPlayer::TickJostleWith(AHurlingPlayer& Defender, float DeltaSeconds)
{
	return TacklePart->TickJostleWith(Defender, DeltaSeconds);
}

bool AHurlingPlayer::TickAITackle(const AHurlingPlayer& Carrier, float DeltaSeconds, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng)
{
	return AIAgentPart->TickAITackle(Carrier, DeltaSeconds, Preset, Rng);
}

void AHurlingPlayer::ResetAITackle()
{
	AIAgentPart->ResetAITackle();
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
	StrikeIntentPart->Pass();
}

void AHurlingPlayer::PressThroughBall()
{
	StrikeIntentPart->PressThroughBall();
}

float AHurlingPlayer::GetThroughBallPower() const
{
	return StrikeIntentPart->GetThroughBallPower();
}

void AHurlingPlayer::ReleaseThroughBall()
{
	StrikeIntentPart->ReleaseThroughBall();
}

void AHurlingPlayer::ResumeThroughCharge(double StartedAt)
{
	StrikeIntentPart->ResumeThroughCharge(StartedAt);
}

void AHurlingPlayer::QueueReceivedThroughBall(double HeldSec)
{
	StrikeIntentPart->QueueReceivedThroughBall(HeldSec);
}

void AHurlingPlayer::BeginShot()
{
	StrikeIntentPart->BeginShot();
}

bool AHurlingPlayer::IsGoalModifierHeld() const
{
	return StrikeIntentPart->IsGoalModifierHeld();
}

void AHurlingPlayer::EndShot()
{
	StrikeIntentPart->EndShot();
}

void AHurlingPlayer::ResumeShotCharge(double StartedAt)
{
	StrikeIntentPart->ResumeShotCharge(StartedAt);
}

void AHurlingPlayer::QueueReceivedShot(float Power, bool bGoal, const FVector& Aim, float LoftInput)
{
	StrikeIntentPart->QueueReceivedShot(Power, bGoal, Aim, LoftInput);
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
	StrikeIntentPart->QueuedPassTarget.Reset();
	StrikePart->StrikeReceiver.Reset();
	AIAgentPart->AIReception.Reset();
	ClearAIScanMemory();
	AIAgentPart->NextScanSide = (ShirtNumber % 2 == 0) ? 1 : -1;
	LocomotionPart->StaminaState.Reset();
	TacklePart->ContactMomentum = FVector::ZeroVector;
	LoseSliotar();
	BallCarryPart->bSoloHeld = BallCarryPart->bSoloInputHeld = BallCarryPart->bSoloBasContact = false;
	BallCarryPart->AISoloHoldRemaining = 0.f;
	FieldingPart->HighFieldLeapRemaining = FieldingPart->JumpCatchCooldown = AIAgentPart->AITackleCooldown = 0.f;
	AIAgentPart->AIPlannedTackle = EHurlTackleKind::None;
	AIAgentPart->AIPlannedTackleIn = AIAgentPart->AIEngagedSec = TacklePart->JockeyHeldSec = 0.f;
	TacklePart->bJockeyInput = TacklePart->bContactFromJockey = false;
	TacklePart->ContactTarget.Reset();
	TacklePart->ContactTackleKind = EHurlTackleKind::None;
	TacklePart->ContactClip = EHurlerClip::None;
	StrikePart->TossWindowSec = 0.f;
	StrikePart->StrikeLaunchSpeed = StrikeIntentPart->ShotPower = 0.f;
	StrikeIntentPart->StrikeLoftInput = StrikeIntentPart->ShotLoftInput = 0.f;
	StrikeIntentPart->bGoalAttempt = false;
	StrikeIntentPart->ThroughStartedAt.Reset();
	StrikeIntentPart->QueuedPassKind = StrikePart->SwingPassKind = EHurlPassKind::Standard;
	StrikeIntentPart->ThroughPower = 0.f;
	AnimDriverPart->MotionMatcher.Reset();
	InputBuffer.Clear();
	BallCarryPart->SoloRhythm.Reset();
	TacklePart->JostleState.Reset();
	StrikeIntentPart->FeintState.Reset();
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
	StrikeIntentPart->FeintState.Tick(DeltaSeconds);
	TacklePart->StepJostleDecay(DeltaSeconds);
	FieldingPart->StepLeapCooldowns(DeltaSeconds);
	AIAgentPart->AITackleCooldown = FMath::Max(0.f, AIAgentPart->AITackleCooldown - DeltaSeconds);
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
