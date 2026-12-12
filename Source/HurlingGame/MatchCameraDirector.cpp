#include "MatchCameraDirector.h"

#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
	TAutoConsoleVariable<int32> CVarHurlingCamDebug(
		TEXT("hurling.CamDebug"),
		0,
		TEXT("Toggle Hurling 5-layer camera & ball-tracking debug overlay (0=Off, 1=On)."),
		ECVF_Default);

	TAutoConsoleVariable<int32> CVarHurlingCamRecord(
		TEXT("hurling.CamRecord"),
		0,
		TEXT("Toggle CSV recording of ball, focus, and camera telemetry to Saved/CameraLogs (0=Off, 1=On)."),
		ECVF_Default);
}

bool UMatchCameraDirector::IsDebugOverlayEnabled()
{
	return CVarHurlingCamDebug.GetValueOnGameThread() != 0;
}

bool UMatchCameraDirector::IsCsvRecordEnabled()
{
	return CVarHurlingCamRecord.GetValueOnGameThread() != 0;
}

void UMatchCameraDirector::StepCriticallyDampedFloat(float& Value, float& Velocity, float Target, float HalfLifeSec, float Dt)
{
	if (Dt <= 0.f)
	{
		return;
	}
	const float SafeHL = FMath::Max(HalfLifeSec, 1e-4f);
	const float Omega = UE_LN2 / SafeHL;
	const float Delta = Value - Target;
	const float Temp = (Velocity + Delta * Omega) * Dt;
	const float Decay = FMath::Exp(-Omega * Dt);
	Value = Target + (Delta + Temp) * Decay;
	Velocity = (Velocity - Temp * Omega) * Decay;
}

void UMatchCameraDirector::StepCriticallyDampedVector(FVector& Value, FVector& Velocity, const FVector& Target, double HalfLifeSec, double Dt)
{
	if (Dt <= 0.0)
	{
		return;
	}
	const double SafeHL = FMath::Max(HalfLifeSec, 1e-4);
	const double Omega = static_cast<double>(UE_LN2) / SafeHL;
	const FVector Delta = Value - Target;
	const FVector Temp = (Velocity + Delta * Omega) * Dt;
	const double Decay = FMath::Exp(-Omega * Dt);
	Value = Target + (Delta + Temp) * Decay;
	Velocity = (Velocity - Temp * Omega) * Decay;
}

void UMatchCameraDirector::StepCriticallyDampedAngleDeg(double& AngleDeg, double& AngularVelDegS, double TargetAngleDeg, double HalfLifeSec, double Dt)
{
	if (Dt <= 0.0)
	{
		return;
	}
	const double SafeHL = FMath::Max(HalfLifeSec, 1e-4);
	const double Omega = static_cast<double>(UE_LN2) / SafeHL;
	const double Delta = FMath::FindDeltaAngleDegrees(TargetAngleDeg, AngleDeg);
	const double Temp = (AngularVelDegS + Delta * Omega) * Dt;
	const double Decay = FMath::Exp(-Omega * Dt);
	AngleDeg = FMath::UnwindDegrees(TargetAngleDeg + (Delta + Temp) * Decay);
	AngularVelDegS = (AngularVelDegS - Temp * Omega) * Decay;
}

bool UMatchCameraDirector::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld();
}

void UMatchCameraDirector::Deinitialize()
{
	if (bCsvActive)
	{
		StopCsvRecording();
	}
	if (USliotarStateComponent* State = BoundState.Get())
	{
		State->OnWindup.RemoveAll(this);
		State->OnStrike.RemoveAll(this);
		State->OnCatch.RemoveAll(this);
		State->OnPickup.RemoveAll(this);
		State->OnDeflect.RemoveAll(this);
		State->OnPossessionChange.RemoveAll(this);
		State->OnShotDetected.RemoveAll(this);
		State->OnScore.RemoveAll(this);
		State->OnWide.RemoveAll(this);
		State->OnWhistle.RemoveAll(this);
	}
	BoundState.Reset();
	BoundSliotar.Reset();
	Super::Deinitialize();
}

void UMatchCameraDirector::BindToSliotar(AHurlingSliotar* InSliotar)
{
	if (!IsValid(InSliotar))
	{
		return;
	}
	USliotarStateComponent* NewState = InSliotar->GetStateComponent();
	if (!IsValid(NewState) || BoundState.Get() == NewState)
	{
		return;
	}
	if (USliotarStateComponent* OldState = BoundState.Get())
	{
		OldState->OnWindup.RemoveAll(this);
		OldState->OnStrike.RemoveAll(this);
		OldState->OnCatch.RemoveAll(this);
		OldState->OnPickup.RemoveAll(this);
		OldState->OnDeflect.RemoveAll(this);
		OldState->OnPossessionChange.RemoveAll(this);
		OldState->OnShotDetected.RemoveAll(this);
		OldState->OnScore.RemoveAll(this);
		OldState->OnWide.RemoveAll(this);
		OldState->OnWhistle.RemoveAll(this);
	}

	BoundSliotar = InSliotar;
	BoundState = NewState;

	NewState->OnWindup.AddUObject(this, &UMatchCameraDirector::HandleWindup);
	NewState->OnStrike.AddUObject(this, &UMatchCameraDirector::HandleStrike);
	NewState->OnCatch.AddUObject(this, &UMatchCameraDirector::HandleCatch);
	NewState->OnPickup.AddUObject(this, &UMatchCameraDirector::HandlePickup);
	NewState->OnDeflect.AddUObject(this, &UMatchCameraDirector::HandleDeflect);
	NewState->OnPossessionChange.AddUObject(this, &UMatchCameraDirector::HandlePossessionChange);
	NewState->OnShotDetected.AddUObject(this, &UMatchCameraDirector::HandleShotDetected);
	NewState->OnScore.AddUObject(this, &UMatchCameraDirector::HandleScore);
	NewState->OnWide.AddUObject(this, &UMatchCameraDirector::HandleWide);
	NewState->OnWhistle.AddUObject(this, &UMatchCameraDirector::HandleWhistle);

	// Sync initial mode from authoritative state without inferring from velocity.
	switch (NewState->GetBallState())
	{
	case ESliotarAuthState::DeadBall:  CurrentMode = EMatchCameraMode::DeadBallSetup; break;
	case ESliotarAuthState::InHand:
	case ESliotarAuthState::OnHurley:  CurrentMode = EMatchCameraMode::Possession; CommittedOwner = NewState->GetOwnerPlayer(); break;
	case ESliotarAuthState::InFlight:  CurrentMode = EMatchCameraMode::InFlight; break;
	case ESliotarAuthState::Contested: CurrentMode = EMatchCameraMode::Contested; break;
	case ESliotarAuthState::Scored:    CurrentMode = EMatchCameraMode::OutcomeHold; break;
	case ESliotarAuthState::Loose:
	default:                           CurrentMode = EMatchCameraMode::Loose; break;
	}
	PreviousMode = CurrentMode;
	ModeBlendElapsed = 1.f;
	ModeBlendDuration = 0.f;
	bPendingHardCut = true;
}

void UMatchCameraDirector::ResetDirector(bool bHardCut)
{
	CurrentMode = EMatchCameraMode::Possession;
	PreviousMode = EMatchCameraMode::Possession;
	ModeBlendElapsed = 1.f;
	ModeBlendDuration = 0.f;
	bPendingHardCut = bHardCut;
	CommittedOwner.Reset();
	PendingOwner.Reset();
	PendingHysteresisTimer = 0.f;
	WindupTarget.Reset();
	WindupUntilTime = -1.0;
	bCloseGoalHoldActive = false;
	OutcomeHoldEndTime = -1.0;
	LastAttackEndSign = 1.0;
	bLooseBallInitialized = false;
	SmoothedLooseBallPos = FVector::ZeroVector;
	SmoothedLooseBallVel = FVector::ZeroVector;
	SmoothedLookAheadDir = FVector(1.0, 0.0, 0.0);
	SmoothedLookAheadDirVel = FVector::ZeroVector;
	SmoothedLookAheadVec = FVector::ZeroVector;
	SmoothedLookAheadVecVel = FVector::ZeroVector;
	LastOutput = {};
	LastYawSpeedDegS = 0.f;
	LastFocusScreenUV = FVector2D(0.5, 0.5);
	LastBallScreenUV = FVector2D(0.5, 0.5);
	bLastBallOnScreen = true;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	TotalSafeFrameBreaks = 0;
}

void UMatchCameraDirector::TransitionToMode(EMatchCameraMode NewMode, float CustomBlendSec, bool bHardCut)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	if (bHardCut)
	{
		PreviousMode = NewMode;
		CurrentMode = NewMode;
		ModeBlendDuration = 0.f;
		ModeBlendElapsed = 1.f;
		bPendingHardCut = true;
		return;
	}
	if (NewMode == CurrentMode)
	{
		return;
	}
	PreviousMode = CurrentMode;
	CurrentMode = NewMode;
	ModeBlendDuration = CustomBlendSec >= 0.f ? CustomBlendSec : S.GetModeConfig(NewMode).BlendInSeconds;
	ModeBlendElapsed = 0.f;
}

void UMatchCameraDirector::HandleWindup(AHurlingPlayer* Striker, AHurlingPlayer* IntendedTarget, bool bGoalAttempt)
{
	if (!Striker)
	{
		return;
	}
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	LastAttackEndSign = Striker->AttackEnd();

	// Spec: Goal attempt inside ~25 m facing goal -> blend to Shot mode with high goal weight BEFORE contact!
	const FVector GoalMouth(LastAttackEndSign * HurlingPractice::GoalLine, 0.0, 125.0);
	const double DistToGoal = FVector::Dist2D(Striker->GetActorLocation(), GoalMouth);
	const FVector ToGoal = (GoalMouth - Striker->GetActorLocation()).GetSafeNormal2D();
	const bool bFacingGoal = FVector::DotProduct(Striker->GetActorForwardVector().GetSafeNormal2D(), ToGoal) > 0.45;
	if ((bGoalAttempt || DistToGoal <= S.CloseGoalAttemptRangeCm) && DistToGoal <= S.CloseGoalAttemptRangeCm && bFacingGoal)
	{
		bCloseGoalHoldActive = true;
		WindupTarget.Reset();
		WindupUntilTime = Now + 0.40;
		TransitionToMode(EMatchCameraMode::Shot, 0.22f, false);
		return;
	}

	// Spec: Pass wind-up biases focus toward intendedTarget 100-200 ms before contact.
	if (IntendedTarget)
	{
		WindupTarget = IntendedTarget;
		WindupUntilTime = Now + 0.35;
	}
}

void UMatchCameraDirector::HandleStrike(AHurlingPlayer* Striker, AHurlingPlayer* IntendedTarget, FVector Velocity)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const USliotarStateComponent* State = BoundState.Get();
	if (Striker)
	{
		LastAttackEndSign = Striker->AttackEnd();
	}
	else if (!FMath::IsNearlyZero(Velocity.X))
	{
		LastAttackEndSign = FMath::Sign(Velocity.X);
	}

	PendingOwner.Reset();
	PendingHysteresisTimer = 0.f;
	WindupTarget = IntendedTarget;

	const bool bFromDeadBall = (CurrentMode == EMatchCameraMode::DeadBallSetup);
	const float BlendSec = bFromDeadBall ? S.DeadBallToBroadcastBlendSec : S.InFlight.BlendInSeconds;

	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	if (State && State->IsCurrentFlightPuckOut())
	{
		const float Dist = State->GetPrediction().HorizontalDistanceCm;
		bActiveFlightIsShortPuckOut = (Dist <= S.ShortPuckOutThresholdCm);
		bActiveFlightIsLongPuckOut = !bActiveFlightIsShortPuckOut;
	}

	// If OnShotDetected already promoted us to Shot (or we're in a close-range goal hold), keep Shot mode!
	if (bCloseGoalHoldActive)
	{
		TransitionToMode(EMatchCameraMode::Shot, bFromDeadBall ? BlendSec : 0.18f, false);
		return;
	}
	if (State && State->GetPrediction().bCrossesEndLine
		&& (State->GetPrediction().Outcome == ESliotarPredictedOutcome::GoalCandidate
			|| State->GetPrediction().Outcome == ESliotarPredictedOutcome::PointCandidate
			|| State->GetPrediction().Outcome == ESliotarPredictedOutcome::Wide))
	{
		TransitionToMode(EMatchCameraMode::Shot, bFromDeadBall ? BlendSec : S.Shot.BlendInSeconds, false);
		return;
	}

	TransitionToMode(EMatchCameraMode::InFlight, BlendSec, false);
}

void UMatchCameraDirector::HandleShotDetected(ESliotarPredictedOutcome Outcome, const FSliotarFlightPrediction& Prediction)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	if (Prediction.CrossedEndSign != 0.0)
	{
		LastAttackEndSign = Prediction.CrossedEndSign;
	}
	const bool bFromDeadBall = (CurrentMode == EMatchCameraMode::DeadBallSetup);
	const float BlendSec = bFromDeadBall ? S.DeadBallToBroadcastBlendSec : S.Shot.BlendInSeconds;

	if (Outcome == ESliotarPredictedOutcome::GoalCandidate
		&& Prediction.HorizontalDistanceCm <= S.CloseGoalAttemptRangeCm)
	{
		bCloseGoalHoldActive = true;
	}
	TransitionToMode(EMatchCameraMode::Shot, BlendSec, false);
}

void UMatchCameraDirector::HandleCatch(AHurlingPlayer* Catcher)
{
	if (!Catcher)
	{
		return;
	}
	// Spec: clean catch commits Possession immediately (bypasses turnover hysteresis) with quick 0.25 s blend.
	CommittedOwner = Catcher;
	PendingOwner.Reset();
	PendingHysteresisTimer = 0.f;
	bCloseGoalHoldActive = false;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	LastAttackEndSign = Catcher->AttackEnd();
	TransitionToMode(EMatchCameraMode::Possession, 0.25f, false);
}

void UMatchCameraDirector::HandlePickup(AHurlingPlayer* Picker)
{
	if (!Picker)
	{
		return;
	}
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	bCloseGoalHoldActive = false;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;

	if (CommittedOwner.Get() == Picker)
	{
		TransitionToMode(EMatchCameraMode::Possession, 0.25f, false);
		return;
	}
	// Apply possession-change hysteresis so contested pickups / interceptions don't twitch the camera!
	PendingOwner = Picker;
	PendingHysteresisTimer = S.PossessionHysteresisSec;
}

void UMatchCameraDirector::HandleDeflect(AActor* DeflectedBy, FVector NewVelocity)
{
	(void)DeflectedBy;
	bCloseGoalHoldActive = false;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	PendingOwner.Reset();
	PendingHysteresisTimer = 0.f;

	const USliotarStateComponent* State = BoundState.Get();
	if (State && State->GetPrediction().bCrossesEndLine
		&& State->GetPrediction().Outcome != ESliotarPredictedOutcome::Short)
	{
		TransitionToMode(EMatchCameraMode::Shot, 0.22f, false);
	}
	else if (NewVelocity.Size() > 350.0)
	{
		TransitionToMode(EMatchCameraMode::InFlight, 0.25f, false);
	}
	else
	{
		TransitionToMode(EMatchCameraMode::Contested, 0.25f, false);
	}
}

void UMatchCameraDirector::HandlePossessionChange(AHurlingPlayer* OldOwner, AHurlingPlayer* NewOwner)
{
	(void)OldOwner;
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	if (!NewOwner)
	{
		PendingOwner.Reset();
		PendingHysteresisTimer = 0.f;
		return;
	}
	if (BoundState.IsValid() && BoundState->GetBallState() == ESliotarAuthState::DeadBall)
	{
		CommittedOwner = NewOwner;
		PendingOwner.Reset();
		PendingHysteresisTimer = 0.f;
		LastAttackEndSign = NewOwner->AttackEnd();
		return;
	}
	if (BoundState.IsValid() && BoundState->IsLastGainCleanCatch())
	{
		CommittedOwner = NewOwner;
		PendingOwner.Reset();
		PendingHysteresisTimer = 0.f;
		LastAttackEndSign = NewOwner->AttackEnd();
		return;
	}
	if (CommittedOwner.Get() != NewOwner)
	{
		PendingOwner = NewOwner;
		PendingHysteresisTimer = S.PossessionHysteresisSec;
	}
}

void UMatchCameraDirector::HandleScore(bool bGoal, double ScoringEnd)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	LastAttackEndSign = ScoringEnd != 0.0 ? FMath::Sign(ScoringEnd) : LastAttackEndSign;
	bCloseGoalHoldActive = false;
	OutcomeHoldEndTime = Now + (bGoal ? S.OutcomeHoldGoalSec : S.OutcomeHoldPointSec);
	TransitionToMode(EMatchCameraMode::OutcomeHold, 0.22f, false);
}

void UMatchCameraDirector::HandleWide(double End)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	LastAttackEndSign = End != 0.0 ? FMath::Sign(End) : LastAttackEndSign;
	bCloseGoalHoldActive = false;
	OutcomeHoldEndTime = Now + S.OutcomeHoldWideSec;
	TransitionToMode(EMatchCameraMode::OutcomeHold, 0.20f, false);
}

void UMatchCameraDirector::HandleWhistle(HurlingMatch::ERestart RestartType, FVector Spot, bool bHomeRestarts)
{
	(void)Spot;
	bCloseGoalHoldActive = false;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	PendingOwner.Reset();
	PendingHysteresisTimer = 0.f;
	WindupTarget.Reset();

	if (const UWorld* W = GetWorld())
	{
		if (const auto* Mode = W->GetAuthGameMode<AHurlingPracticeMode>())
		{
			LastAttackEndSign = Mode->AttackEnd(bHomeRestarts);
		}
	}

	// Spec: stoppages are the ONLY place hard cuts are allowed.
	// If we are in an OutcomeHold for a score/wide, let OutcomeHold finish until restart sets DeadBall,
	// except immediate stoppages (Free, 65, Sideline, Penalty, ThrowIn, Halftime).
	if (RestartType == HurlingMatch::ERestart::Free
		|| RestartType == HurlingMatch::ERestart::SixtyFive
		|| RestartType == HurlingMatch::ERestart::Sideline
		|| RestartType == HurlingMatch::ERestart::Penalty
		|| RestartType == HurlingMatch::ERestart::ThrowIn
		|| RestartType == HurlingMatch::ERestart::Halftime)
	{
		OutcomeHoldEndTime = -1.0;
		TransitionToMode(EMatchCameraMode::DeadBallSetup, 0.f, true);
	}
}

void UMatchCameraDirector::ResolveModeWeights(
	EMatchCameraMode InMode,
	float FlightFrac,
	float& OutWb,
	float& OutWl,
	float& OutWc,
	float& OutWg) const
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const FMatchCameraModeConfig& Cfg = S.GetModeConfig(InMode);
	const float T = (InMode == EMatchCameraMode::InFlight) ? FMath::Clamp(FlightFrac, 0.f, 1.f) : 0.f;

	OutWb = FMath::Lerp(Cfg.BallWeightStart, Cfg.BallWeightEnd, T);
	OutWl = FMath::Lerp(Cfg.LandingWeightStart, Cfg.LandingWeightEnd, T);
	OutWc = FMath::Lerp(Cfg.CarrierWeightStart, Cfg.CarrierWeightEnd, T);
	OutWg = FMath::Lerp(Cfg.GoalWeightStart, Cfg.GoalWeightEnd, T);

	// Close-range goal attempt (<25 m): on strike, hold goal mouth (very high goal weight).
	if (InMode == EMatchCameraMode::Shot && bCloseGoalHoldActive)
	{
		OutWb = 0.15f;
		OutWl = 0.10f;
		OutWc = 0.00f;
		OutWg = 0.75f;
	}

	const float Sum = OutWb + OutWl + OutWc + OutWg;
	if (Sum > KINDA_SMALL_NUMBER)
	{
		OutWb /= Sum;
		OutWl /= Sum;
		OutWc /= Sum;
		OutWg /= Sum;
	}
}

FVector UMatchCameraDirector::ComputeNearestPlayersCentroid(const FVector& RefPos, int32 MaxCount) const
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return RefPos;
	}
	TArray<TPair<double, FVector>, TInlineAllocator<32>> Dists;
	for (TActorIterator<AHurlingPlayer> It(W); It; ++It)
	{
		if (IsValid(*It))
		{
			const FVector Loc = (*It)->GetActorLocation();
			Dists.Emplace(FVector::DistSquared2D(Loc, RefPos), Loc);
		}
	}
	if (Dists.IsEmpty())
	{
		return RefPos;
	}
	Dists.Sort([](const TPair<double, FVector>& A, const TPair<double, FVector>& B) { return A.Key < B.Key; });
	const int32 N = FMath::Min(MaxCount, Dists.Num());
	FVector Sum = FVector::ZeroVector;
	for (int32 I = 0; I < N; ++I)
	{
		Sum += Dists[I].Value;
	}
	return Sum / static_cast<double>(N);
}

FMatchCameraDirectorOutput UMatchCameraDirector::Evaluate(float DeltaSeconds)
{
	FlushAutoCsvIfToggled();

	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	const float Dt = FMath::Clamp(DeltaSeconds, 0.f, 0.1f);

	// Auto-bind to the active match sliotar if not yet bound.
	if (!BoundState.IsValid() && W)
	{
		if (const auto* Mode = W->GetAuthGameMode<AHurlingPracticeMode>(); Mode && Mode->GetSliotar())
		{
			BindToSliotar(Mode->GetSliotar());
		}
		else
		{
			for (TActorIterator<AHurlingSliotar> It(W); It; ++It)
			{
				if (IsValid(*It))
				{
					BindToSliotar(*It);
					break;
				}
			}
		}
	}

	const USliotarStateComponent* State = BoundState.Get();
	const ESliotarAuthState AuthState = State ? State->GetBallState() : ESliotarAuthState::Loose;

	// 1. Advance possession-change hysteresis (0.15-0.25 s before committing turnover).
	if (PendingOwner.IsValid())
	{
		if (!State || State->GetOwnerPlayer() != PendingOwner.Get())
		{
			// Ball changed again during hysteresis window -> cancel pending commit without twitching!
			PendingOwner.Reset();
			PendingHysteresisTimer = 0.f;
		}
		else
		{
			PendingHysteresisTimer = FMath::Max(0.f, PendingHysteresisTimer - Dt);
			if (PendingHysteresisTimer <= 0.f)
			{
				CommittedOwner = PendingOwner;
				PendingOwner.Reset();
				if (CommittedOwner.IsValid())
				{
					LastAttackEndSign = CommittedOwner->AttackEnd();
				}
				TransitionToMode(EMatchCameraMode::Possession, 0.30f, false);
			}
		}
	}

	// 2. React to authoritative state transitions (Contested, Loose, DeadBall after OutcomeHold).
	const bool bInOutcomeHold = (CurrentMode == EMatchCameraMode::OutcomeHold && Now < OutcomeHoldEndTime);
	if (!bInOutcomeHold)
	{
		if (CurrentMode == EMatchCameraMode::OutcomeHold && AuthState == ESliotarAuthState::DeadBall)
		{
			TransitionToMode(EMatchCameraMode::DeadBallSetup, 0.f, true);
		}
		else if (AuthState == ESliotarAuthState::Contested && CurrentMode != EMatchCameraMode::Contested && CurrentMode != EMatchCameraMode::DeadBallSetup)
		{
			TransitionToMode(EMatchCameraMode::Contested, S.Contested.BlendInSeconds, false);
		}
		else if (AuthState == ESliotarAuthState::Loose
			&& CurrentMode != EMatchCameraMode::Loose
			&& CurrentMode != EMatchCameraMode::DeadBallSetup
			&& CurrentMode != EMatchCameraMode::OutcomeHold)
		{
			TransitionToMode(EMatchCameraMode::Loose, S.Loose.BlendInSeconds, false);
		}
		else if (AuthState == ESliotarAuthState::InFlight && State && State->GetPrediction().bValid
			&& State->GetPrediction().GetRemainingTime(Now) < 0.35f
			&& State->GetContestedPlayerCount() >= 2
			&& CurrentMode == EMatchCameraMode::InFlight)
		{
			// Spec: High ball & aerial contest -> switch to Contested as 2+ players converge on drop.
			TransitionToMode(EMatchCameraMode::Contested, 0.25f, false);
		}
		else if ((AuthState == ESliotarAuthState::InHand || AuthState == ESliotarAuthState::OnHurley)
			&& CurrentMode == EMatchCameraMode::DeadBallSetup
			&& State && State->GetActiveRestartType() == HurlingMatch::ERestart::None)
		{
			TransitionToMode(EMatchCameraMode::Possession, 0.30f, false);
		}
	}

	// 3. Advance mode blend progress.
	if (ModeBlendDuration > KINDA_SMALL_NUMBER)
	{
		ModeBlendElapsed = FMath::Min(ModeBlendElapsed + Dt, ModeBlendDuration);
	}
	const float RawAlpha = ModeBlendDuration > KINDA_SMALL_NUMBER
		? FMath::Clamp(ModeBlendElapsed / ModeBlendDuration, 0.f, 1.f)
		: 1.f;
	const float BlendAlpha = RawAlpha * RawAlpha * (3.f - 2.f * RawAlpha);

	// 4. Compute the 4 focus inputs (B_s, L, C, G).
	const FVector RawBallPos = State ? State->GetInterpolatedPosition()
		: (BoundSliotar.IsValid() ? BoundSliotar->GetActorLocation() : FVector::ZeroVector);

	// Loose-ball smoothing (half-life ~0.3 s, camera input only).
	if (!bLooseBallInitialized || bPendingHardCut)
	{
		SmoothedLooseBallPos = RawBallPos;
		SmoothedLooseBallVel = FVector::ZeroVector;
		bLooseBallInitialized = true;
	}
	else
	{
		const double BallHalfLife = (AuthState == ESliotarAuthState::Loose || AuthState == ESliotarAuthState::Contested)
			? static_cast<double>(S.LooseBallSmoothHalfLifeSec)
			: 0.05;
		StepCriticallyDampedVector(SmoothedLooseBallPos, SmoothedLooseBallVel, RawBallPos, BallHalfLife, static_cast<double>(Dt));
	}

	// Carrier + look-ahead (C): track carrier (never hand/bas jitter), slow look-ahead direction flip (0.6-0.9 s).
	const AHurlingPlayer* ActiveCarrier = CommittedOwner.Get();
	if (!ActiveCarrier && State && (AuthState == ESliotarAuthState::InHand || AuthState == ESliotarAuthState::OnHurley || AuthState == ESliotarAuthState::DeadBall))
	{
		ActiveCarrier = State->GetOwnerPlayer();
	}

	FVector CarrierAnchor = RawBallPos;
	FVector DesiredLookAheadDir(LastAttackEndSign, 0.0, 0.0);
	FVector DesiredLookAheadVec = FVector::ZeroVector;

	if (CurrentMode == EMatchCameraMode::Contested && State && State->GetContestedPlayerCount() > 0)
	{
		CarrierAnchor = State->GetContestedClusterCentroid();
	}
	else if (CurrentMode == EMatchCameraMode::Loose)
	{
		CarrierAnchor = ComputeNearestPlayersCentroid(SmoothedLooseBallPos, 3);
	}
	else if (CurrentMode == EMatchCameraMode::InFlight && State && State->GetIntendedTarget())
	{
		CarrierAnchor = State->GetIntendedTarget()->GetActorLocation();
	}
	else if (ActiveCarrier)
	{
		CarrierAnchor = ActiveCarrier->GetActorLocation();
		LastAttackEndSign = ActiveCarrier->AttackEnd();
		const FVector Vel2D(ActiveCarrier->GetVelocity().X, ActiveCarrier->GetVelocity().Y, 0.0);
		const FVector GoalDir(LastAttackEndSign, 0.0, 0.0);
		const FVector RawDir = Vel2D.SizeSquared() > 2500.0
			? (Vel2D.GetSafeNormal() * 0.72 + GoalDir * 0.28).GetSafeNormal()
			: GoalDir;
		DesiredLookAheadDir = RawDir;
		const double TravelMag = FMath::Clamp(Vel2D.Size() * static_cast<double>(S.CarrierLookAheadSec), 180.0, static_cast<double>(S.CarrierLookAheadMaxCm));
		DesiredLookAheadVec = SmoothedLookAheadDir * TravelMag;

		// Pre-contact pass wind-up bias toward intended receiver (100-200 ms before strike).
		if (Now <= WindupUntilTime && WindupTarget.IsValid())
		{
			CarrierAnchor = FMath::Lerp(CarrierAnchor, WindupTarget->GetActorLocation(), 0.32);
		}
	}

	// Slow look-ahead direction flip spring prevents whiplash on interceptions/turnovers!
	if (bPendingHardCut)
	{
		SmoothedLookAheadDir = DesiredLookAheadDir;
		SmoothedLookAheadDirVel = FVector::ZeroVector;
		SmoothedLookAheadVec = DesiredLookAheadVec;
		SmoothedLookAheadVecVel = FVector::ZeroVector;
	}
	else
	{
		StepCriticallyDampedVector(SmoothedLookAheadDir, SmoothedLookAheadDirVel, DesiredLookAheadDir,
			static_cast<double>(S.LookAheadFlipHalfLifeSec), static_cast<double>(Dt));
		if (!SmoothedLookAheadDir.IsNearlyZero())
		{
			SmoothedLookAheadDir.Normalize();
		}
		StepCriticallyDampedVector(SmoothedLookAheadVec, SmoothedLookAheadVecVel, DesiredLookAheadVec,
			0.35, static_cast<double>(Dt));
	}

	const FVector InputBall = (AuthState == ESliotarAuthState::Loose || AuthState == ESliotarAuthState::Contested)
		? SmoothedLooseBallPos
		: RawBallPos;
	const FVector InputCarrier = CarrierAnchor + ((CurrentMode == EMatchCameraMode::Possession) ? SmoothedLookAheadVec : FVector::ZeroVector);

	const FSliotarFlightPrediction* Pred = (State && State->GetPrediction().bValid) ? &State->GetPrediction() : nullptr;
	const FVector InputLanding = Pred ? Pred->GetPrimaryLandingPoint() : InputBall;
	const float FlightFrac = Pred ? Pred->GetFlightProgress(Now) : 0.f;

	const double GoalEnd = (Pred && Pred->CrossedEndSign != 0.0) ? Pred->CrossedEndSign : LastAttackEndSign;
	const FVector InputGoal(GoalEnd * HurlingPractice::GoalLine, 0.0, 140.0);

	// 5. Blend focus weights between PreviousMode and CurrentMode (normalized to sum to 1).
	float PrevWb, PrevWl, PrevWc, PrevWg;
	float CurrWb, CurrWl, CurrWc, CurrWg;
	ResolveModeWeights(PreviousMode, FlightFrac, PrevWb, PrevWl, PrevWc, PrevWg);
	ResolveModeWeights(CurrentMode, FlightFrac, CurrWb, CurrWl, CurrWc, CurrWg);

	// If no valid flight prediction exists, fold landing weight into ball weight cleanly.
	if (!Pred)
	{
		PrevWb += PrevWl; PrevWl = 0.f;
		CurrWb += CurrWl; CurrWl = 0.f;
	}

	float Wb = FMath::Lerp(PrevWb, CurrWb, BlendAlpha);
	float Wl = FMath::Lerp(PrevWl, CurrWl, BlendAlpha);
	float Wc = FMath::Lerp(PrevWc, CurrWc, BlendAlpha);
	float Wg = FMath::Lerp(PrevWg, CurrWg, BlendAlpha);
	const float WSum = Wb + Wl + Wc + Wg;
	if (WSum > KINDA_SMALL_NUMBER)
	{
		Wb /= WSum; Wl /= WSum; Wc /= WSum; Wg /= WSum;
	}

	// Spec focus formula: F = w_b * B_s + w_l * L + w_c * C + w_g * G
	FVector RawFocus = InputBall * static_cast<double>(Wb)
		+ InputLanding * static_cast<double>(Wl)
		+ InputCarrier * static_cast<double>(Wc)
		+ InputGoal * static_cast<double>(Wg);
	RawFocus.Z = FMath::Clamp(RawFocus.Z, 80.0, 750.0);

	// 6. Compute dynamic target FOV & spring half-lives.
	const FMatchCameraModeConfig& PrevCfg = S.GetModeConfig(PreviousMode);
	const FMatchCameraModeConfig& CurrCfg = S.GetModeConfig(CurrentMode);

	float TargetFov = FMath::Lerp(PrevCfg.TargetFovDeg, CurrCfg.TargetFovDeg, BlendAlpha);
	if (CurrentMode == EMatchCameraMode::Possession && ActiveCarrier)
	{
		// Spec: FOV tightens on carrier in midfield, widens gently entering shooting range (<45 m) so posts drift in.
		const double DistToGoal = FVector::Dist2D(ActiveCarrier->GetActorLocation(), InputGoal);
		const float ShootRangeAlpha = static_cast<float>(1.0 - FMath::SmoothStep(2400.0, 4800.0, DistToGoal));
		TargetFov = FMath::Lerp(CurrCfg.TargetFovDeg - 1.5f, CurrCfg.TargetFovDeg + 3.0f, ShootRangeAlpha);
	}
	else if (CurrentMode == EMatchCameraMode::InFlight && Pred)
	{
		if (bActiveFlightIsShortPuckOut)
		{
			// Spec: Short puck-out (<35 m) -> stay close to setup shot, don't zoom out at all.
			TargetFov = FMath::Min(TargetFov, 42.f);
		}
		else if (bActiveFlightIsLongPuckOut)
		{
			// Spec: Long puck-out -> widen in first 0.3 s to fit keeper + drop zone, tighten on descent for aerial contest.
			const float EarlyWiden = FMath::SmoothStep(0.0f, 0.12f, FlightFrac);
			const float LateTighten = FMath::SmoothStep(0.55f, 0.95f, FlightFrac);
			TargetFov = FMath::Lerp(44.f, 54.f, EarlyWiden * (1.f - LateTighten));
		}
	}
	else if (CurrentMode == EMatchCameraMode::DeadBallSetup && State)
	{
		if (State->GetActiveRestartType() == HurlingMatch::ERestart::PuckOut)
		{
			TargetFov = 48.f; // 50-60 m of pitch in view: keeper + first wave of receivers
		}
	}

	FMatchCameraDirectorOutput Out;
	Out.Mode = CurrentMode;
	Out.PreviousMode = PreviousMode;
	Out.ModeBlendAlpha = BlendAlpha;
	Out.bRequestHardCut = bPendingHardCut;
	bPendingHardCut = false;

	Out.InputBallPos = InputBall;
	Out.InputLandingPos = InputLanding;
	Out.InputCarrierPos = InputCarrier;
	Out.InputGoalPos = InputGoal;
	Out.WeightBall = Wb;
	Out.WeightLanding = Wl;
	Out.WeightCarrier = Wc;
	Out.WeightGoal = Wg;
	Out.RawFocusPoint = RawFocus;
	Out.CurrentLookAhead = SmoothedLookAheadVec;

	Out.TargetFovDeg = FMath::Clamp(TargetFov, S.MinFovDeg, S.MaxFovDeg);
	Out.MinFovDeg = FMath::Max(S.MinFovDeg, FMath::Lerp(PrevCfg.MinFovDeg, CurrCfg.MinFovDeg, BlendAlpha));
	Out.MaxFovDeg = FMath::Min(S.MaxFovDeg, FMath::Lerp(PrevCfg.MaxFovDeg, CurrCfg.MaxFovDeg, BlendAlpha));
	Out.PanTiltHalfLifeSec = FMath::Lerp(PrevCfg.PanTiltHalfLifeSec, CurrCfg.PanTiltHalfLifeSec, BlendAlpha);
	Out.RailHalfLifeSec = FMath::Lerp(PrevCfg.RailHalfLifeSec, CurrCfg.RailHalfLifeSec, BlendAlpha);
	Out.FovHalfLifeSec = FMath::Lerp(PrevCfg.FovHalfLifeSec, CurrCfg.FovHalfLifeSec, BlendAlpha);
	Out.bKeepBallUpperThird = (CurrentMode == EMatchCameraMode::Contested && RawBallPos.Z > 190.0);
	Out.bHoldGoalMouth = (CurrentMode == EMatchCameraMode::Shot && bCloseGoalHoldActive);
	Out.AttackEndSign = GoalEnd;
	Out.CommittedOwner = CommittedOwner;
	Out.PendingOwner = PendingOwner;
	Out.PendingHysteresisRemainingSec = PendingHysteresisTimer;

	// Build Framer fit points per mode (ball + landing zone in flight, ball + goal posts on shot, etc.).
	Out.FitPoints.Add(RawBallPos);
	if (CurrentMode == EMatchCameraMode::InFlight && Pred && !bActiveFlightIsShortPuckOut)
	{
		Out.FitPoints.Add(InputLanding);
	}
	else if (CurrentMode == EMatchCameraMode::Shot)
	{
		Out.FitPoints.Add(FVector(GoalEnd * HurlingPractice::GoalLine, -HurlingPractice::PostOffset, 0.0));
		Out.FitPoints.Add(FVector(GoalEnd * HurlingPractice::GoalLine, HurlingPractice::PostOffset, 0.0));
		if (!bCloseGoalHoldActive)
		{
			Out.FitPoints.Add(FVector(GoalEnd * HurlingPractice::GoalLine, -HurlingPractice::PostOffset, HurlingPractice::PostHeight));
			Out.FitPoints.Add(FVector(GoalEnd * HurlingPractice::GoalLine, HurlingPractice::PostOffset, HurlingPractice::PostHeight));
		}
	}
	else if (CurrentMode == EMatchCameraMode::Contested && State && State->GetContestedPlayerCount() >= 2)
	{
		Out.FitPoints.Add(State->GetContestedClusterCentroid());
	}

	LastOutput = Out;
	return Out;
}

void UMatchCameraDirector::DrawWorldDebug(const FVector& SmoothedFocusPoint) const
{
	if (!IsDebugOverlayEnabled())
	{
		return;
	}
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	const double Now = W->GetTimeSeconds();
	const USliotarStateComponent* State = BoundState.Get();

	// 1. Predicted flight path coloured by outcome (green goal, white point, red wide, grey short).
	if (State && State->GetPrediction().bValid)
	{
		const FSliotarFlightPrediction& Pred = State->GetPrediction();
		const FColor PathColor = FSliotarPredictor::GetOutcomeDebugColor(Pred.Outcome);
		for (int32 I = 1; I < Pred.PathPoints.Num(); ++I)
		{
			DrawDebugLine(W, Pred.PathPoints[I - 1], Pred.PathPoints[I], PathColor, false, -1.f, 0, 5.f);
		}

		const float RemainSec = Pred.GetRemainingTime(Now);
		if (Pred.bHasCatchLanding)
		{
			DrawDebugSphere(W, Pred.CatchLandingPoint, 32.f, 12, FColor(80, 220, 255), false, -1.f, 0, 2.5f);
			DrawDebugString(W, Pred.CatchLandingPoint + FVector(0, 0, 48),
				FString::Printf(TEXT("CATCH 2.2m (%.2fs)"), FMath::Max(0.f, Pred.TimeToCatchLanding - static_cast<float>(Now - Pred.StartTimeSeconds))),
				nullptr, FColor(80, 220, 255), 0.f, true);
		}
		if (Pred.bHasGroundLanding)
		{
			DrawDebugCircle(W, Pred.GroundLandingPoint + FVector(0, 0, 6), 55.f, 20, PathColor, false, -1.f, 0, 3.f, FVector(1, 0, 0), FVector(0, 1, 0), false);
			DrawDebugString(W, Pred.GroundLandingPoint + FVector(0, 0, 32),
				FString::Printf(TEXT("LAND %s (%.2fs)"), FSliotarPredictor::GetOutcomeName(Pred.Outcome), RemainSec),
				nullptr, PathColor, 0.f, true);
		}
		if (Pred.bCrossesEndLine)
		{
			DrawDebugSphere(W, Pred.EndLineCrossingPoint, 38.f, 12, PathColor, false, -1.f, 0, 4.f);
			DrawDebugString(W, Pred.EndLineCrossingPoint + FVector(0, 0, 55),
				FString::Printf(TEXT("CROSS %s (%.2fs)"), FSliotarPredictor::GetOutcomeName(Pred.Outcome), RemainSec),
				nullptr, PathColor, 0.f, true);
		}
	}

	// 2. Raw focus (yellow sphere) and Smoothed focus (blue sphere) + lag line between them.
	DrawDebugSphere(W, LastOutput.RawFocusPoint, 34.f, 12, FColor::Yellow, false, -1.f, 0, 3.f);
	DrawDebugSphere(W, SmoothedFocusPoint, 38.f, 12, FColor(60, 145, 255), false, -1.f, 0, 3.f);
	DrawDebugLine(W, LastOutput.RawFocusPoint, SmoothedFocusPoint, FColor::Cyan, false, -1.f, 0, 2.5f);

	// 3. Labelled focus inputs sized by their current normalized weight.
	const auto DrawInputMarker = [&](const FVector& Pos, float Weight, const TCHAR* Label, const FColor& Col)
	{
		if (Weight <= 0.01f)
		{
			return;
		}
		const float Radius = 14.f + Weight * 46.f;
		DrawDebugSphere(W, Pos, Radius, 10, Col, false, -1.f, 0, 2.f);
		DrawDebugString(W, Pos + FVector(0, 0, Radius + 22.f),
			FString::Printf(TEXT("%s (%.0f%%)"), Label, Weight * 100.f), nullptr, Col, 0.f, true);
	};
	DrawInputMarker(LastOutput.InputBallPos, LastOutput.WeightBall, TEXT("BALL"), FColor::Orange);
	DrawInputMarker(LastOutput.InputLandingPos, LastOutput.WeightLanding, TEXT("LAND"), FColor::Green);
	DrawInputMarker(LastOutput.InputCarrierPos, LastOutput.WeightCarrier, TEXT("CARRIER"), FColor::Magenta);
	DrawInputMarker(LastOutput.InputGoalPos, LastOutput.WeightGoal, TEXT("GOAL"), FColor::White);
}

void UMatchCameraDirector::FlushAutoCsvIfToggled()
{
	const bool bWant = IsCsvRecordEnabled();
	if (bWant && !bAutoCsvWasEnabled && !bCsvActive)
	{
		StartCsvRecording(FString::Printf(TEXT("cam_%lld"), FDateTime::Now().GetTicks()));
	}
	else if (!bWant && bAutoCsvWasEnabled && bCsvActive)
	{
		StopCsvRecording();
	}
	bAutoCsvWasEnabled = bWant;
}

void UMatchCameraDirector::StartCsvRecording(const FString& SessionName)
{
	const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("CameraLogs"));
	IFileManager::Get().MakeDirectory(*Dir, true);
	CsvFilePath = FPaths::Combine(Dir, SessionName.EndsWith(TEXT(".csv")) ? SessionName : (SessionName + TEXT(".csv")));
	CsvRows.Reset();
	CsvRows.Add(TEXT("time_s,mode,ball_state,ball_x,ball_y,ball_z,raw_fx,raw_fy,raw_fz,smooth_fx,smooth_fy,smooth_fz,cam_x,cam_y,cam_z,cam_pitch,cam_yaw,cam_fov,yaw_speed_dps,ball_u,ball_v,safe_break"));
	bCsvActive = true;
}

void UMatchCameraDirector::RecordTelemetryFrame(
	double WorldTime,
	const FVector& CamLoc,
	const FRotator& CamRot,
	float CamFov,
	float YawSpeedDegS,
	bool bSafeFrameBroken)
{
	if (!bCsvActive)
	{
		return;
	}
	const USliotarStateComponent* State = BoundState.Get();
	const FVector BallPos = State ? State->GetInterpolatedPosition() : FVector::ZeroVector;
	const TCHAR* StateName = State ? USliotarStateComponent::GetBallStateName(State->GetBallState()) : TEXT("None");

	CsvRows.Add(FString::Printf(
		TEXT("%.4f,%s,%s,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.2f,%.2f,%.2f,%.2f,%.4f,%.4f,%d"),
		WorldTime,
		UMatchCameraSettings::GetModeName(LastOutput.Mode),
		StateName,
		BallPos.X, BallPos.Y, BallPos.Z,
		LastOutput.RawFocusPoint.X, LastOutput.RawFocusPoint.Y, LastOutput.RawFocusPoint.Z,
		LastSmoothedFocus.X, LastSmoothedFocus.Y, LastSmoothedFocus.Z,
		CamLoc.X, CamLoc.Y, CamLoc.Z,
		CamRot.Pitch, CamRot.Yaw, CamFov,
		YawSpeedDegS,
		LastBallScreenUV.X, LastBallScreenUV.Y,
		bSafeFrameBroken ? 1 : 0));
}

FString UMatchCameraDirector::StopCsvRecording()
{
	if (!bCsvActive)
	{
		return FString();
	}
	bCsvActive = false;
	const FString Content = FString::Join(CsvRows, TEXT("\n")) + TEXT("\n");
	FFileHelper::SaveStringToFile(Content, *CsvFilePath);
	UE_LOG(LogHurlingGame, Display, TEXT("UMatchCameraDirector: Wrote %d telemetry rows to %s"), CsvRows.Num() - 1, *CsvFilePath);
	return CsvFilePath;
}
