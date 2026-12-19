#include "HurlStrikeComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Curves/CurveVector.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/RootMotionSource.h"
#include "HurlHandlingTuning.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlStrikeTuning.h"
#include "HurlerMotionTable.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "SliotarStateComponent.h"

FVector UHurlStrikeComponent::StrikeContactWorld() const
{
	if (Hurler().PracticeMode)
	{
		if (const auto Mark = Hurler().PracticeMode->GetGroundSetPiece(Hurler()))
		{
			return *Mark;
		}
	}
	FVector Local;
	const FName Overlay = Hurler().HubActiveSkillEntry() ? Hurler().HubActiveSkillEntry()->Id : NAME_None;
	if (!(Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive() && Hurler().MetaHumanRig->GetStrikeContactLocal(SwingClip, Overlay, Local)))
	{
		Local = HurlerMotion::ContactPoint(SwingClip, FVector(-20, 70, 100));
	}
	if (StrikeTravelEndAt > 0.f && StrikeAge > StrikeContactAt)
	{
		// The capsule has travelled past the impact this tick; the pose is held at its authored ground position.
		const auto Keys = HurlerMotion::StrikeTravel(SwingClip);
		Local.Y += HurlerMotion::TravelDistance(Keys, StrikeContactAt) - HurlerMotion::TravelDistance(Keys, StrikeAge);
	}
	return Hurler().CarryMeshTransform().TransformPosition(Local);
}

void UHurlStrikeComponent::ReleaseStrike()
{
	bReleasePending = false;
	Hurler().Sliotar->SetActorLocation(StrikeContactWorld(), false, nullptr, ETeleportType::TeleportPhysics);
	PlayBall();
}

bool UHurlStrikeComponent::IsTossingSliotar() const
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

float UHurlStrikeComponent::GetStrikeTimeToContactSec() const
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

bool UHurlStrikeComponent::CanHandPassTo(const AHurlingPlayer* Receiver) const
{
	const auto* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	return Receiver && Anim && Anim->HasClip(EHurlerClip::HandPass) && Hurler().PracticeMode
		&& !Hurler().PracticeMode->IsSetPieceTaker(Hurler())
		&& (!Hurler().PracticeMode->IsMatch() || UHurlHandlingTuning::GetDefault().Rules.bAllowHandPass)
		&& FVector::DistSquared2D(Hurler().GetActorLocation(), Receiver->GetActorLocation()) <= FMath::Square(HandPassRange);
}

void UHurlStrikeComponent::StartPopUpStrike()
{
	const UHurlHandlingTuning& Handling = UHurlHandlingTuning::GetDefault();
	PopUpStartLocal = Hurler().CarryMeshTransform().InverseTransformPosition(Hurler().CarryPosition());
	bPopUpRun = Planar(Hurler().GetVelocity()).Size() > RunStrikeSpeed;
	const EHurlerClip Clip = StrikeClip(Hurler().HubQueuedSwing(), bPopUpRun, false);
	const float Entry = Hurler().HubQueuedSwing() == ESwing::Shot ? StrikeReadyPose(Clip, Hurler().HubShotPower()) : 0.f;
	PopUpStrikeLead = FMath::Max(HurlerMotion::EventTime(Clip, TEXT("contact"), .29f) - Entry, 0.f) / StrikeRate;
	// The tap-up fills the time the strike's wind-up does not, so input-to-contact stays on target.
	PopUpLead = FMath::Max(Handling.SoloPopUpMinLeadSec, Handling.SoloStrikeContactSec - PopUpStrikeLead);
	PopUpContactLocal = HurlerMotion::ContactPoint(Clip, FVector(-20, 70, 100));
	PopUpElapsed = 0.f;
	bPopUpStrike = bStrikeFromSolo = true;
	Hurler().HubSoloBasContact() = true;
}

HurlingPractice::EStrikeStance UHurlStrikeComponent::GetCurrentStrikeStance() const
{
	if (bStrikeFromSolo || Hurler().HubSoloAge().IsSet())
	{
		return HurlingPractice::EStrikeStance::SoloRun;
	}
	const float CurrentSpeed = Swing != ESwing::None ? StrikeLaunchSpeed : static_cast<float>(Planar(Hurler().GetVelocity()).Size());
	if (CurrentSpeed >= 580.f)
	{
		return HurlingPractice::EStrikeStance::SoloRun;
	}
	return CurrentSpeed >= 220.f ? HurlingPractice::EStrikeStance::Running : HurlingPractice::EStrikeStance::Planted;
}

void UHurlStrikeComponent::PlayBall()
{
	using namespace HurlingPractice;
	const FVector Origin = Hurler().Sliotar->GetActorLocation();
	if (Swing == ESwing::Pass)
	{
		if (Hurler().PracticeMode && Hurler().PracticeMode->IsContactDrill())
		{
			if (SwingPassKind == EHurlPassKind::Through)
			{
				Hurler().PracticeMode->LaunchThroughBall(Hurler(), StrikeReceiver.Get(), SwingDirection, Hurler().HubThroughPower(), Hurler().HubThroughAssist());
			}
			else if (SwingPassKind == EHurlPassKind::Lob)
			{
				Hurler().PracticeMode->LaunchLob(Hurler(), StrikeReceiver.Get(), SwingDirection);
			}
			else
			{
				Hurler().PracticeMode->LinkPass(Hurler(), StrikeReceiver.Get(), SwingDirection, bHandPassSwing);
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
			Hurler().Sliotar->Pass(Velocity);
		}
	}
	else if (Swing == ESwing::Clearance)
	{
		const bool bRestart = Hurler().PracticeMode && Hurler().PracticeMode->IsSetPieceTaker(Hurler());
		Hurler().Sliotar->Pass(SwingDirection * (bRestart ? 2450.0 : 1630.0) + FVector(0, 0, bRestart ? 590.0 : 218.0), nullptr, false);
	}
	else
	{
		const double Attack = Hurler().AttackEnd();
		const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
		const bool bMatch = Hurler().PracticeMode && Hurler().PracticeMode->IsMatch();
		const bool bAIStriker = !Hurler().IsPlayerControlled();
		FHurlStrikeLaunchInput Launch;
		Launch.Kind = Hurler().HubGoalAttempt() ? EHurlStrikeKind::Goal : EHurlStrikeKind::Point;
		Launch.Stance = GetCurrentStrikeStance();
		Launch.Power = Hurler().HubShotPower();
		Launch.LoftInput = bAIStriker ? 0.f : Hurler().HubShotLoftInput();
		Launch.Origin = Origin;
		Launch.Attack = Attack;
		Launch.GravityZ = GetWorld()->GetGravityZ();
		Launch.bJostled = Hurler().HubJostleState().bEngaged;
		Launch.Direction = Hurler().HubGoalAttempt() ? AimAtPosts(Origin, SwingDirection, Attack, Strike.GoalAimMaxWidthFrac)
			: AimAtPosts(Origin, SwingDirection, Attack);
		FVector Target(GoalLine * Attack, 0.0, 0.0);
		const bool bTowardPosts = GoalLine - Origin.X * Attack > 0.0 && Launch.Direction.X * Attack > Strike.TowardPostsMinDot;
		if (bAIStriker && bTowardPosts && Hurler().PracticeMode)
		{
			// The AI picks its spot in the mouth away from the keeper and aims off for the wind it reads.
			const float Skill = Hurler().PracticeMode->GetStrikeSkillFactor();
			if (Hurler().HubGoalAttempt() && bMatch)
			{
				const AHurlingPlayer* Keeper = Hurler().PracticeMode->GetDefendingKeeper(Hurler());
				const FVector2D Spot = Strike.ChooseAIGoalTarget(Keeper ? Keeper->GetActorLocation().Y : 0.0, Skill,
					FVector::Dist2D(Origin, Target), Hurler().PracticeMode->GetMatchAIRng());
				Target.Y = Spot.X;
				Launch.GoalTargetHeightCm = Spot.Y;
			}
			Launch.Direction = Strike.CompensateWind(Launch, Target, Hurler().PracticeMode->GetBallWindAcceleration(), Skill);
		}
		if (bMatch)
		{
			// Every match shot carries the Phase 4 execution error; off the hurley it stacks the solo penalty.
			const FHurlStrikeErrorSample Error = Hurler().PracticeMode->SampleMatchShotError(Hurler(), Launch.Direction,
				FVector::Dist2D(Origin, Target), Launch.Kind, Hurler().HubShotPower(), bPopUpStrike);
			Launch.DirectionErrorDeg = Error.DirectionErrorDeg;
			Launch.ElevationErrorDeg = Error.ElevationErrorDeg;
			Launch.PowerMultiplier = Error.PowerMultiplier;
		}
		Hurler().Sliotar->Strike(Strike.ComputeLaunch(Launch).Velocity, Hurler().HubShotPower(), Hurler().HubGoalAttempt());
	}
}

void UHurlStrikeComponent::StepSwing(float DeltaSeconds)
{
	if (Hurler().HubQueuedSwing() != ESwing::None && !Hurler().HubSoloAge())
	{
		BeginStrike();
	}
	else if (Swing != ESwing::None)
	{
		AdvanceStrike(DeltaSeconds);
	}
}

void UHurlStrikeComponent::StepRelease()
{
	// Gameplay owns the launch: it never waits on, or depends on the order of, skeletal evaluation.
	if (Hurler().HasSliotar() && bReleasePending && StrikeAge >= StrikeContactAt)
	{
		ReleaseStrike();
	}
}

EHurlerClip UHurlStrikeComponent::StrikeClip(ESwing InSwing, bool bRun, bool bHandPass) const
{
	if (Hurler().PracticeMode && Hurler().PracticeMode->GetGroundSetPiece(Hurler()))
	{
		return EHurlerClip::StrikeGroundStand;
	}
	if (InSwing == ESwing::Pass && bHandPass)
	{
		return EHurlerClip::HandPass;
	}
	if (InSwing == ESwing::Clearance && Hurler().IsKeeper())
	{
		const auto* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
		if (Anim && Anim->HasClip(EHurlerClip::KeeperClear))
		{
			return EHurlerClip::KeeperClear;
		}
	}
	return PickStrike(InSwing == ESwing::Pass, InSwing == ESwing::Clearance, Hurler().HubGoalAttempt(), bRun);
}

void UHurlStrikeComponent::BeginStrike()
{
	Swing = Hurler().HubQueuedSwing();
	Hurler().HubQueuedSwing() = ESwing::None;
	SwingDirection = Hurler().HubQueuedShotAim().Get(Hurler().HubDriveDirection());
	if (!Hurler().HubQueuedShotAim().IsSet())
	{
		Hurler().PracticeCue.Reset();
	}
	Hurler().HubQueuedShotAim().Reset();
	StrikeLaunchSpeed = static_cast<float>(Planar(Hurler().GetVelocity()).Size());
	bStrikeRun = bPopUpStrike ? bPopUpRun : StrikeLaunchSpeed > RunStrikeSpeed;
	bHandPassSwing = false;
	StrikeReceiver.Reset();
	SwingPassKind = Swing == ESwing::Pass ? Hurler().HubQueuedPassKind() : EHurlPassKind::Standard;
	Hurler().HubQueuedPassKind() = EHurlPassKind::Standard;
	const auto* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	if (Swing == ESwing::Pass && Hurler().PracticeMode && Hurler().PracticeMode->IsContactDrill())
	{
		// A through ball keeps the runner it locked on release (none on Manual); a lob and an A pass take the stick's receiver.
		AHurlingPlayer* Receiver = Hurler().HubQueuedPassTarget().IsValid() ? Hurler().HubQueuedPassTarget().Get()
			: SwingPassKind == EHurlPassKind::Through ? nullptr : Hurler().PracticeMode->FindReceiver(Hurler(), SwingDirection);
		Hurler().HubQueuedPassTarget().Reset();
		StrikeReceiver = Receiver;
		// Through balls and lobs are struck with the hurley.
		bHandPassSwing = !bPopUpStrike && SwingPassKind == EHurlPassKind::Standard && CanHandPassTo(Receiver);
	}
	else
	{
		Hurler().HubQueuedPassTarget().Reset();
	}
	SwingClip = StrikeClip(Swing, bStrikeRun, bHandPassSwing);
	StrikeEntryAt = Swing == ESwing::Shot ? StrikeReadyPose(SwingClip, Hurler().HubShotPower()) : 0.f;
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
			const double NearestCm = Hurler().PracticeMode ? Hurler().PracticeMode->GetNearestOpponentDistanceCm(Hurler(), Hurler().GetActorLocation())
				: TNumericLimits<double>::Max();
			TossWarp = FHurlStrikeTossWarp::Make(TossAt, PeakAt, StrikeContactAt,
				Tackle.ComputeTossWindowSec(static_cast<float>(FMath::Min(NearestCm, static_cast<double>(TNumericLimits<float>::Max())))), StrikeRate);
			TossWindowSec = TossWarp.RealSeconds(TossAt, StrikeContactAt);
		}
	}
	bReleasePending = true;
	if (Hurler().Sliotar && Hurler().Sliotar->GetStateComponent())
	{
		Hurler().Sliotar->GetStateComponent()->NotifyWindup(&Hurler(), StrikeReceiver.Get(), Swing == ESwing::Shot && Hurler().HubGoalAttempt());
	}
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive() && Hurler().MetaHumanRig->GetMetaHumanBody())
	{
		FTransform CarryTx;
		const FVector HandLoc = Hurler().MetaHumanRig->GetBallCarrySocketTransform(CarryTx)
			? CarryTx.GetLocation()
			: Hurler().SocketWorld(CarrySocket);
		TossStartLocal = Hurler().MetaHumanRig->GetMetaHumanBody()->GetComponentTransform().InverseTransformPosition(HandLoc);
	}
	else
	{
		TossStartLocal = Hurler().GetMesh()->GetComponentTransform().InverseTransformPosition(Hurler().SocketWorld(CarrySocket));
	}

	// Layer directional real-mocap skills for hand passes and weak-side / sideline / off-balance strikes,
	// while keeping straight-ahead strong-side strikes on the exact StrikeFootwork authored clips.
	const FVector SwingLocal = Hurler().GetActorQuat().UnrotateVector(SwingDirection.GetSafeNormal2D());
	const float AimAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(SwingLocal.Y, FMath::Max(SwingLocal.X, 0.05))));
	if (bHandPassSwing)
	{
		FHurlingSkillQuery HandQuery;
		HandQuery.Category = TEXT("HandPass");
		HandQuery.RelativeAngleDeg = AimAngleDeg;
		HandQuery.SpeedCmS = static_cast<float>(Planar(Hurler().GetVelocity()).Size());
		if (const FHurlingSkillEntry* HandSkill = FHurlingSkillLibrary::Get().ChooseSkill(HandQuery))
		{
			Hurler().StartSkillOverlay(HandSkill, bStrikeRun ? 0.15f : 0.70f, false);
		}
	}
	else
	{
		const bool bGroundSetPiece = Hurler().PracticeMode && Hurler().PracticeMode->GetGroundSetPiece(Hurler()).IsSet();
		const bool bWeakSide = AimAngleDeg < -28.f;
		const bool bPressured = Hurler().HubJostleState().bEngaged || Hurler().RecoveryTime > 0.f;
		const FHurlingSkillEntry* ForcedSkill = StrikeOverlayOverride.IsNone() ? nullptr
			: FHurlingSkillLibrary::Get().FindById(StrikeOverlayOverride);
		if (!bGroundSetPiece && ForcedSkill)
		{
			Hurler().StartSkillOverlay(ForcedSkill, bStrikeRun ? 0.30f : 0.85f, false);
		}
		else if (!bGroundSetPiece && (bWeakSide || bPressured))
		{
			FHurlingSkillQuery StrikeQuery;
			StrikeQuery.Category = TEXT("Strike");
			StrikeQuery.RelativeAngleDeg = AimAngleDeg;
			StrikeQuery.SpeedCmS = static_cast<float>(Planar(Hurler().GetVelocity()).Size());
			StrikeQuery.BallHeightCm = 100.f;
			StrikeQuery.PreferredTag = Hurler().HubGoalAttempt() ? TEXT("Goal") : TEXT("Point");
			StrikeQuery.bOffBalance = bPressured;
			if (const FHurlingSkillEntry* StrikeSkill = FHurlingSkillLibrary::Get().ChooseSkill(StrikeQuery))
			{
				Hurler().StartSkillOverlay(StrikeSkill, bStrikeRun ? 0.30f : 0.85f, false);
			}
		}
		else if (Hurler().HubActiveSkillEntry())
		{
			Hurler().ClearSkillOverlay();
		}
	}

	if (Anim && Anim->HasClip(SwingClip) && Hurler().GetCharacterMovement()->IsMovingOnGround())
	{
		StartStrikeTravel();
	}
}

void UHurlStrikeComponent::StartStrikeTravel()
{
	const auto Keys = HurlerMotion::StrikeTravel(SwingClip);
	if (Keys.IsEmpty())
	{
		return;
	}
	UCharacterMovementComponent* Movement = Hurler().GetCharacterMovement();
	const FVector Forward = Hurler().GetActorForwardVector();
	StrikeTravelEndAt = Keys.Last().Time;
	float EntrySpeed;
	const float Start = HurlerMotion::TravelDistance(Keys, StrikeEntryAt, &EntrySpeed);
	const float Distance = Keys.Last().Distance - Start;
	if (bStrikeRun)
	{
		const float Pace = FMath::Clamp(static_cast<float>(FVector::DotProduct(Hurler().GetVelocity(), Forward)), 0.f, SprintSpeed);
		EntrySpeed = FMath::Lerp(EntrySpeed, Pace / StrikeRate, .8f);
	}

	auto Source = MakeShared<FRootMotionSource_MoveToForce>();
	Source->InstanceName = TEXT("StrikeFootwork");
	Source->Priority = 100;
	Source->StartLocation = Hurler().GetActorLocation();
	Source->TargetLocation = Source->StartLocation + Forward * Distance;
	// The footwork follows the clip through the Phase 6 toss window, so the path is keyed in real time.
	const float RealSpan = FMath::Max(StrikeRealSeconds(StrikeEntryAt, StrikeTravelEndAt), UE_KINDA_SMALL_NUMBER);
	Source->Duration = RealSpan;
	Source->bRestrictSpeedToExpected = true;
	Source->Settings.SetFlag(ERootMotionSourceSettingsFlags::IgnoreZAccumulate);
	Source->PathOffsetCurve = NewObject<UCurveVector>(&Hurler());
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

void UHurlStrikeComponent::StopStrikeTravel()
{
	if (StrikeTravelId)
	{
		UCharacterMovementComponent* Movement = Hurler().GetCharacterMovement();
		Movement->RemoveRootMotionSourceByID(StrikeTravelId);
		Movement->bOrientRotationToMovement = true;
		StrikeTravelId = 0;
	}
}

void UHurlStrikeComponent::FinishStrike()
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

void UHurlStrikeComponent::AdvanceStrike(float DeltaSeconds)
{
	const float Previous = StrikeAge;
	StrikeAge = TossWarp.Advance(StrikeAge, DeltaSeconds);
	const bool bStopped = Hurler().PracticeMode && Hurler().PracticeMode->IsPlayStopped();
	if (bStopped && bReleasePending)
	{
		FinishStrike();
		return;
	}
	if (StrikeTravelId && (!Hurler().GetCharacterMovement()->IsMovingOnGround() || bStopped))
	{
		StopStrikeTravel();
		StrikeTravelEndAt = 0.f;
	}
	if (StrikeTravelEndAt > 0.f && Previous < StrikeTravelEndAt && StrikeAge >= StrikeTravelEndAt)
	{
		StopStrikeTravel();
		Hurler().HubGaitPhase() = .5f; // The exit lands on the right boot in the authored clips.
	}
	if (StrikeAge >= StrikeEndAt && !bReleasePending)
	{
		FinishStrike();
	}
}

float UHurlStrikeComponent::StrikeClipTime() const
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
