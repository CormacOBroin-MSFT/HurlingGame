#include "HurlAnimDriverComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlAnimMetrics.h"
#include "HurlInputRecorder.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlMovementTuning.h"
#include "HurlStrikeTuning.h"
#include "HurlerMotionTable.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingBallWarper.h"
#include "HurlingGameState.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfShellActor.h"

void UHurlAnimDriverComponent::ReactToSave(const FVector& ContactPoint, double ParrySide)
{
	SaveSide = Hurler().GetActorQuat().UnrotateVector(FVector(0, ParrySide, 0)).Y < 0 ? -1.0 : 1.0;
	SaveHeight = FMath::Clamp(ContactPoint.Z - Hurler().GetActorLocation().Z - 30.0, -40.0, 48.0);
	SaveTime = SavePoseDuration;
	if (FMath::Abs(SaveSide) > 0.5)
	{
		FHurlingSkillQuery Query;
		Query.Category = TEXT("Keeper");
		Query.RelativeAngleDeg = SaveSide < 0.0 ? -75.f : 75.f;
		Query.BallHeightCm = static_cast<float>(ContactPoint.Z);
		Query.SpeedCmS = static_cast<float>(Hurler().GetVelocity().Size2D());
		if (const FHurlingSkillEntry* Dive = FHurlingSkillLibrary::Get().ChooseSkill(Query))
		{
			StartSkillOverlay(Dive, 1.f, false, ContactPoint, false);
		}
	}
	if (FMath::Abs(Hurler().GetActorLocation().Y + ParrySide * 70) < HurlingPractice::GoalHalfWidth - 30)
	{
		Hurler().GetCharacterMovement()->AddImpulse(FVector(0, ParrySide * 295.0, 0), true);
	}
}

void UHurlAnimDriverComponent::CelebrateScore(bool bGoal)
{
	ReactionClip = bGoal ? EHurlerClip::CelebrateGoal : EHurlerClip::CelebratePoint;
	ReactionAge = 0.f;
}

void UHurlAnimDriverComponent::Concede()
{
	ReactionClip = EHurlerClip::Dejected;
	ReactionAge = 0.f;
}

void UHurlAnimDriverComponent::StartSkillOverlay(const FHurlingSkillEntry* Entry, float LowerWeight, bool bLoop,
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
	StrikeOverlayPelvisAlpha = 0.f;
}

void UHurlAnimDriverComponent::ClearSkillOverlay()
{
	ActiveSkillEntry = nullptr;
	ActiveSkillAge = 0.f;
	bActiveSkillLoop = false;
	bActiveSkillReachWarp = false;
	StrikeOverlayPelvisAlpha = 0.f;
}

void UHurlAnimDriverComponent::NotifyHookAttempt(bool bFromBehind)
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	const EHurlerClip Clip = bFromBehind ? EHurlerClip::HookBehind : EHurlerClip::BlockHook;
	if (Anim && Anim->CanPlay(Clip))
	{
		ReactionClip = Clip;
		ReactionAge = 0.f;
	}
}

void UHurlAnimDriverComponent::PlayReaction(EHurlerClip Clip)
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	if (Anim && Anim->CanPlay(Clip))
	{
		ReactionClip = Clip;
		ReactionAge = 0.f;
	}
}

void UHurlAnimDriverComponent::StepSkillOverlay(float DeltaSeconds)
{
	if (ActiveSkillEntry)
	{
		const bool bSwingDrivesOverlay = Hurler().HubReleasePending() && Hurler().HubSwing() != ESwing::None && !Hurler().HubHandPassSwing()
			&& ActiveSkillEntry->Category == TEXT("Strike") && ActiveSkillEntry->ContactTime > 0.f
			&& Hurler().HubStrikeContactAt() - Hurler().HubStrikeEntryAt() > UE_KINDA_SMALL_NUMBER;
		if (bSwingDrivesOverlay)
		{
			// The strike clip runs under the toss warp, so the overlay follows its progress: the overlay's own contact
			// lands on the release frame whatever the toss window or shot power.
			const float Progress = FMath::Clamp((Hurler().HubStrikeAge() - Hurler().HubStrikeEntryAt()) / (Hurler().HubStrikeContactAt() - Hurler().HubStrikeEntryAt()), 0.f, 1.f);
			ActiveSkillAge = ActiveSkillEntry->ContactTime * Progress;
		}
		else
		{
			ActiveSkillAge += DeltaSeconds;
		}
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
}

UHurlAnimDriverComponent::FActionChoice UHurlAnimDriverComponent::ChooseAction() const
{
	FActionChoice Choice;
	const float Speed = Planar(Hurler().GetVelocity()).Size();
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
	else if (Hurler().HubContact() != HurlingPractice::EContact::None)
	{
		Choice.Clip = Hurler().HubContactClip();
		Choice.Time = Hurler().HubContactAge();
		Choice.Lower = FMath::Max(Planted, .3f);
	}
	else if (Hurler().HubSwing() != ESwing::None)
	{
		Choice.Clip = Hurler().HubSwingClip();
		Choice.Time = Hurler().StrikeClipTime();
		if (Hurler().HubStrikeTravelEndAt() > 0.f)
		{
			const float RearPlant = HurlerMotion::EventTime(Hurler().HubSwingClip(), TEXT("rear_plant"), .12f);
			Choice.Lower = Ease(Hurler().HubStrikeAge() - Hurler().HubStrikeEntryAt(), RearPlant - Hurler().HubStrikeEntryAt())
				* (1.0 - Ease(Hurler().HubStrikeAge() - Hurler().HubStrikeTravelEndAt(), .11f * StrikeRate));
		}
		else
		{
			Choice.Lower = Hurler().HubSwingClip() == EHurlerClip::StrikeGroundStand ? 1.f : Hurler().HubHandPassSwing() ? Planted : 0.f;
		}
	}
	else if (Hurler().HubSoloAge())
	{
		Choice.Clip = EHurlerClip::SoloRun;
		Choice.Time = *Hurler().HubSoloAge();
	}
	else if (Hurler().IsChargingShot())
	{
		const bool bRun = Speed > RunStrikeSpeed;
		const bool bGround = Hurler().PracticeMode && Hurler().PracticeMode->GetGroundSetPiece(Hurler());
		Choice.Clip = bGround ? EHurlerClip::StrikeGroundStand : PickStrike(false, false, Hurler().IsGoalModifierHeld(), bRun);
		Choice.Time = StrikeReadyPose(Choice.Clip, Hurler().GetShotPower());
		Choice.Lower = bGround ? 1.f : 0.f;
	}
	else if (Hurler().HubScoopAge() < .6f)
	{
		Choice.Clip = Hurler().HubScoopRun() ? EHurlerClip::ScoopGroundRun : EHurlerClip::ScoopGroundStand;
		Choice.Time = Hurler().HubScoopAge();
		Choice.Lower = Hurler().HubScoopRun() ? 0.f : Planted;
	}
	else if (Hurler().RecoveryTime > 0.f && HitAge < .7f)
	{
		Choice.Clip = HitSide > .5f ? EHurlerClip::HitReactSide : EHurlerClip::HitReactFront;
		Choice.Time = HitAge;
		Choice.Lower = 1.f;
	}
	else if (ReactionClip != EHurlerClip::None)
	{
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
		if (Anim && ReactionAge < Anim->ClipLength(ReactionClip))
		{
			Choice.Clip = ReactionClip;
			Choice.Time = ReactionAge;
			Choice.Lower = ReactionClip == EHurlerClip::KeeperGather ? Planted : FMath::Max(Planted, .25f);
		}
	}
	return Choice;
}

bool UHurlAnimDriverComponent::IsKeeperOnTheBall() const
{
	if (!Hurler().IsKeeper())
	{
		return false;
	}
	if (Hurler().HasSliotar() || Hurler().IsChargingShot() || Hurler().IsChargingThroughBall() || Hurler().HubSwing() != ESwing::None)
	{
		return true;
	}
	const auto* MatchGameState = GetWorld() ? GetWorld()->GetGameState<AHurlingGameState>() : nullptr;
	return MatchGameState && MatchGameState->IsSetPieceTaker(Hurler());
}

bool UHurlAnimDriverComponent::IsInKeeperGoalStance() const
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	return Hurler().IsKeeper() && !IsKeeperOnTheBall() && Now >= KeeperStanceHeldUntil;
}

void UHurlAnimDriverComponent::UpdateAnimation(float DeltaSeconds)
{
	UHurlAnimMetricsSubsystem::FScopedAnimGameThreadTimer AnimGtTimer;
	USkeletalMeshComponent* Body = Hurler().GetMesh();
	UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Body->GetAnimInstance());
	if (!Anim)
	{
		return;
	}
	// Priority MetaHuman hurlers (controlled player, carrier, receiver) must evaluate at full frame rate without URO
	// frame-skipping; otherwise the hidden DriverMesh gets throttled to 15 Hz, causing 4-frame foot-skate & pose pops.
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive())
	{
		const bool bPriorityFullRate = Hurler().IsPlayerControlled() || Hurler().HasSliotar() || (Hurler().Sliotar && Hurler().Sliotar->GetReceiver() == &Hurler());
		if (bPriorityFullRate)
		{
			Body->bEnableUpdateRateOptimizations = false;
			if (USkeletalMeshComponent* MHBody = Hurler().MetaHumanRig->GetMetaHumanBody())
			{
				MHBody->bEnableUpdateRateOptimizations = false;
			}
		}
	}
	const float Dt = FMath::Max(DeltaSeconds, 0.f);
	const FVector Velocity = Planar(Hurler().GetVelocity());
	const FVector LocalVelocity = Hurler().GetActorQuat().UnrotateVector(Velocity);
	const float Speed = static_cast<float>(Velocity.Size());
	const bool bCarry = Hurler().Sliotar && Hurler().HasSliotar();
	const FTransform MeshTransform = Body->GetComponentTransform();

	CarryBlend = FMath::FInterpConstantTo(CarryBlend, bCarry ? 1.f : 0.f, Dt, 5.f);
	// The LT jockey shares the guard (jockey) locomotion set and the DefendHook hurley stance. fix-visual-qa-1 V6: not for a
	// keeper inside his post-release hold (his clearance finishes standing, not in a guard crouch).
	const bool bKeeperStandingHold = Hurler().IsKeeper() && GetWorld() && GetWorld()->GetTimeSeconds() < KeeperStanceHeldUntil;
	const bool bDefensiveStance = (Hurler().IsGuarding() || Hurler().IsJockeying()) && !bKeeperStandingHold;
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
		const float BlendIn = Hurler().HubStrikeTravelEndAt() > 0.f && Choice.Clip == Hurler().HubSwingClip() ? .04f : .08f;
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
	FVector LookTarget = Hurler().GetActorLocation() + Hurler().GetActorForwardVector() * 700.0 + FVector(0, 0, 150);
	bool bLookAtBall = false;
	const bool bScanHeadTurn = !Hurler().IsPlayerControlled() && Hurler().HubScanHeadTurnRemainingSec() > 0.f && !Hurler().HubScanLookWorldTarget().IsNearlyZero();
	const bool bTossedForStrike = Hurler().HubReleasePending() && !Hurler().HubHandPassSwing()
		&& Hurler().HubStrikeAge() > HurlerMotion::EventTime(Hurler().HubSwingClip(), TEXT("toss_start"), Hurler().HubStrikeContactAt());
	if (bScanHeadTurn && !bTossedForStrike && Hurler().HubSwing() == ESwing::None)
	{
		LookTarget = Hurler().HubScanLookWorldTarget();
	}
	else if (Hurler().Sliotar && (!bCarry || bTossedForStrike || Hurler().HubSoloAge())
		&& FVector::DistSquared2D(Hurler().Sliotar->GetActorLocation(), Hurler().GetActorLocation()) < FMath::Square(3200.0))
	{
		LookTarget = Hurler().Sliotar->GetActorLocation();
		bLookAtBall = true;
	}
	const FVector LookWanted = MeshTransform.InverseTransformPositionNoScale(LookTarget);
	LookLocal = Dt > 0.f ? FMath::VInterpTo(LookLocal, LookWanted, Dt, 9.f) : LookWanted;
	const float LookGoal = (ActionBlend > .6f && Choice.Clip != EHurlerClip::None) ? .35f
		: bScanHeadTurn ? UHurlAITuning::GetDefault().ScanHeadTurnLookWeight
		: bLookAtBall ? .9f : .55f;
	LookBlend = FMath::FInterpTo(LookBlend, LookGoal, Dt, 4.f);

	// Lean into acceleration and turns on top of what the clips already carry.
	const float Yaw = Hurler().GetActorRotation().Yaw;
	float YawRateDegS = PreviousYawRateDegS;
	SkidCooldown = FMath::Max(0.f, SkidCooldown - Dt);
	if (Dt > 0.f)
	{
		if (Speed > 320.f)
		{
			Hurler().AddKitWear(0.f, 0.f, Dt * (Speed > 600.f ? 0.008f : 0.003f));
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
		if ((bHardBrake || bHardCut) && SkidCooldown <= 0.f && Hurler().HubSwing() == ESwing::None && !Hurler().HubSoloAge()
			&& Hurler().HubContact() == HurlingPractice::EContact::None && Hurler().RecoveryTime <= 0.f)
		{
			SkidCooldown = 0.85f;
			Hurler().AddKitWear(0.06f, 0.05f, 0.02f);
			if (HurlAnimCVars::UseLegacyMotionMatcher())
			{
				const EHurlerClip SkidClip = bHardBrake ? EHurlerClip::StopSkid : EHurlerClip::TurnCutSprint;
				if (Anim->CanPlay(SkidClip) && ReactionAge >= 0.45f)
				{
					ReactionClip = SkidClip;
					ReactionAge = 0.f;
				}
			}
			const FVector FootAt = Hurler().GetActorLocation() - FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight - 4.0);
			if (Hurler().IsPlayerControlled())
			{
				if (auto* AudioSub = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
				{
					AudioSub->PlayTurfSkid(FootAt);
				}
			}
			if (Hurler().PracticeMode && Hurler().PracticeMode->GetPitch())
			{
				if (Hurler().PracticeMode->GetPitch()->GetLiveProps())
				{
					const FVector Spray = (-Velocity.GetSafeNormal2D() + FVector(0.0, 0.0, 0.35)).GetSafeNormal();
					Hurler().PracticeMode->GetPitch()->GetLiveProps()->SpawnTurfBurst(FootAt, Spray, 8);
				}
				if (Hurler().PracticeMode->GetPitch()->GetTurfShells())
				{
					Hurler().PracticeMode->GetPitch()->GetTurfShells()->StampTurfMark(FootAt, Velocity.Rotation().Yaw, 0.95f);
				}
			}
		}
	}
	PreviousSpeed = Speed;
	PreviousYaw = Yaw;
	PreviousYawRateDegS = YawRateDegS;

	const FVector PlanarDesiredVel = Planar(Hurler().HubDesiredMoveVelocity());
	const FVector LocalDesiredVel = Hurler().GetActorQuat().UnrotateVector(PlanarDesiredVel);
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
	const bool bCutFlickActive = (StickDeltaAngleDeg > 45.f && Speed > 140.f && DesiredSpeed > 60.f && !Hurler().IsGuarding());

	float FloorSlopeDeg = 0.f;
	float ResolvedGroundZ = static_cast<float>(Hurler().GetActorLocation().Z - HurlingPractice::CapsuleHalfHeight);
	if (const UCharacterMovementComponent* CMC = Hurler().GetCharacterMovement(); CMC && CMC->CurrentFloor.bBlockingHit)
	{
		const double CosSlope = FMath::Clamp(
			FVector::DotProduct(CMC->CurrentFloor.HitResult.ImpactNormal.GetSafeNormal(), FVector::UpVector),
			-1.0, 1.0);
		FloorSlopeDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(CosSlope)));
		ResolvedGroundZ = static_cast<float>(CMC->CurrentFloor.HitResult.ImpactPoint.Z);
	}

	// fix-visual-qa-1 V6: the keeper's goal stance only while he defends the goal off the ball; it resumes only
	// KeeperStanceResumeSec after he last played the ball, and its layers blend over KeeperStanceBlendSec.
	if (IsKeeperOnTheBall() && GetWorld())
	{
		KeeperStanceHeldUntil = GetWorld()->GetTimeSeconds() + static_cast<double>(UHurlStrikeTuning::GetDefault().KeeperStanceResumeSec);
	}
	const bool bKeeperGoalStance = IsInKeeperGoalStance();
	const float StanceTarget = bKeeperGoalStance ? 1.f : 0.f;
	KeeperStanceBlend = DeltaSeconds > 0.f
		? FMath::FInterpConstantTo(KeeperStanceBlend, StanceTarget, DeltaSeconds, 1.f / FMath::Max(UHurlStrikeTuning::GetDefault().KeeperStanceBlendSec, 0.01f))
		: StanceTarget;

	// Section 3.1.5: On the native UE 5.8 Pose Search path (hurl.Anim.UseLegacyMM == 0), skip the legacy
	// game-thread exhaustive MotionMatcher search completely; Pose Search evaluates on worker threads in ABP_Hurler_MM.
	FHurlingMotionPlayback MatchPlayback;
	if (HurlAnimCVars::UseLegacyMotionMatcher())
	{
		float DesiredYawRateDegS = YawRateDegS;
		if (DesiredSpeed > 60.f && !Hurler().IsGuarding())
		{
			const float DesiredAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(DesiredVelRF.X, DesiredVelRF.Y)));
			DesiredYawRateDegS = FMath::Clamp(DesiredAngleDeg * 3.8f, -480.f, 480.f);
		}
		FName MatchTag = TEXT("Locomotion");
		if (Hurler().IsGuarding())
		{
			MatchTag = TEXT("Guard");
		}
		else if (Hurler().HubFeintState().IsActive())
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
		const bool bMatched = !bKeeperGoalStance && MotionMatcher.Advance(Dt, MatchQuery);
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
	Input.bKeeper = Hurler().IsKeeper();
	Input.bKeeperGoalStance = bKeeperGoalStance;
	Input.KeeperStanceAlpha = KeeperStanceBlend;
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
	Input.ArchetypeIndex = Hurler().GetArchetypeIndex();
	Input.FloorSlopeDeg = FloorSlopeDeg;
	Input.bEnableFootLock = Hurler().GetCharacterMovement()->IsMovingOnGround() && Hurler().HubSwing() == ESwing::None;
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
		// The hips follow a pending hurley strike's overlay, then ease back to the run after the release.
		const UHurlStrikeTuning& OverlayTuning = UHurlStrikeTuning::GetDefault();
		const bool bStrikeOverlayPending = Hurler().HubReleasePending() && Hurler().HubSwing() != ESwing::None && !Hurler().HubHandPassSwing()
			&& ActiveSkillEntry->Category == TEXT("Strike");
		StrikeOverlayPelvisAlpha = bStrikeOverlayPending ? 1.f : FMath::FInterpConstantTo(StrikeOverlayPelvisAlpha, 0.f, Dt,
			1.f / FMath::Max(OverlayTuning.StrikeOverlayPelvisReleaseBlendSec, UE_KINDA_SMALL_NUMBER));
		Input.SkillOverlayPelvisRotWeight = FMath::Clamp(OverlayTuning.StrikeOverlayPelvisRotationWeight, 0.f, 1.f) * StrikeOverlayPelvisAlpha;
		// Running strikes (lower-body weight 0.30) also pin the run cycle's pelvis translation, which otherwise leaks 70% of the
		// gait phase into the contact pose; ActiveSkillLower keeps its value through the post-release ease-out.
		Input.SkillOverlayPelvisTransWeight = ActiveSkillLower < 0.5f
			? FMath::Clamp(OverlayTuning.StrikeOverlayRunPelvisTranslationWeight, 0.f, 1.f) * StrikeOverlayPelvisAlpha
			: 0.f;
		Input.SkillOverlayRunPelvisRef = OverlayTuning.StrikeOverlayRunPelvisLocation;
		Input.bSkillOverlayLoop = bActiveSkillLoop;
		if (bActiveSkillReachWarp)
		{
			Input.BallReachWarp = HurlingBallWarper::BuildReachWarp(
				ActiveBallInterceptWorld, MeshTransform, EHurlingReachLimb::LeftHand,
				ActiveSkillAge, ActiveSkillEntry->ContactTime, Input.SkillOverlayWeight);
		}
	}
	else if (Hurler().Sliotar && !Hurler().HasSliotar() && Hurler().Sliotar->GetReceiver() == &Hurler())
	{
		// Pre-intercept Active-Touch reach warp as a pass arrives in flight!
		FVector InterceptWorld = FVector::ZeroVector;
		float TimeToIntercept = 0.f;
		if (HurlingBallWarper::PredictBallIntercept(
			Hurler().Sliotar->GetActorLocation(), Hurler().Sliotar->GetFlightVelocity(), static_cast<float>(GetWorld()->GetGravityZ()),
			Hurler().GetActorLocation() + FVector(0.0, 0.0, 42.0), 150.f, InterceptWorld, TimeToIntercept, Velocity))
		{
			Input.BallReachWarp = HurlingBallWarper::BuildReachWarp(
				InterceptWorld, MeshTransform, EHurlingReachLimb::LeftHand,
				0.35f - TimeToIntercept, 0.35f, 0.75f, 0.22f);
		}
	}

	const bool bStrikePose = Hurler().HubStrikeTravelEndAt() > 0.f && Choice.Clip == Hurler().HubSwingClip();
	const float Procedural = Hurler().HubSoloAge() ? 1.f - ActionBlend : bStrikePose ? 1.f - ActionBlend * ActionLower : 1.f;
	Input.LeanForward = LeanForward * Procedural;
	Input.LeanRight = LeanRight * Procedural;
	if (bStrikePose && Hurler().HubReleasePending() && Hurler().HubStrikeAge() > Hurler().HubStrikeContactAt())
	{
		// The capsule already moved this tick. Put the exact impact pose back at its authored ground position.
		const auto Keys = HurlerMotion::StrikeTravel(Hurler().HubSwingClip());
		Input.StrikeForwardCorrection = HurlerMotion::TravelDistance(Keys, Hurler().HubStrikeContactAt()) - HurlerMotion::TravelDistance(Keys, Hurler().HubStrikeAge());
	}
	if (Hurler().HubSoloAge().IsSet())
	{
		Input.HurleyCarryState = EHurleyCarry::Solo;
	}
	else if (bDefensiveStance)
	{
		Input.HurleyCarryState = EHurleyCarry::DefendHook;
	}
	else if (Hurler().HasSliotar())
	{
		Input.HurleyCarryState = EHurleyCarry::BallCarry;
	}
	else if (Hurler().Sliotar && FVector::DistSquared2D(Hurler().GetActorLocation(), Hurler().Sliotar->GetActorLocation()) < FMath::Square(850.0)
		&& Hurler().Sliotar->GetState() != ESliotarState::Carried)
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
