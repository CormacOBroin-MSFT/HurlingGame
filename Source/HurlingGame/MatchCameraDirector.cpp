#include "MatchCameraDirector.h"

#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HurlCameraTuning.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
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

double UMatchCameraDirector::ExpDecayAlpha(double HalfLifeSec, double Dt)
{
	if (Dt <= 0.0)
	{
		return 0.0;
	}
	if (HalfLifeSec <= 1e-5)
	{
		return 1.0;
	}
	return 1.0 - FMath::Exp(-Dt * static_cast<double>(UE_LN2) / HalfLifeSec);
}

void UMatchCameraDirector::StepExpDecayFloat(float& Value, float Target, float HalfLifeSec, float Dt)
{
	const float Alpha = static_cast<float>(ExpDecayAlpha(static_cast<double>(HalfLifeSec), static_cast<double>(Dt)));
	Value = FMath::Lerp(Value, Target, Alpha);
}

void UMatchCameraDirector::StepExpDecayVector(FVector& Value, const FVector& Target, double HalfLifeSec, double Dt)
{
	const double Alpha = ExpDecayAlpha(HalfLifeSec, Dt);
	Value = FMath::Lerp(Value, Target, Alpha);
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

void UMatchCameraDirector::StepBoundedSpringVector(
	FVector& Value,
	FVector& Velocity,
	const FVector& Target,
	double HalfLifeSec,
	double MaxSpeedCmS,
	double MaxAccelCmS2,
	double Dt)
{
	if (Dt <= 0.0)
	{
		return;
	}
	const FVector PrevValue = Value;
	const FVector PrevVel = Velocity;
	StepCriticallyDampedVector(Value, Velocity, Target, HalfLifeSec, Dt);

	bool bClamped = false;
	FVector NextVel = Velocity;
	if (MaxAccelCmS2 > 1.0)
	{
		const FVector DeltaVel = NextVel - PrevVel;
		const double MaxDv = MaxAccelCmS2 * Dt;
		if (DeltaVel.SizeSquared() > MaxDv * MaxDv)
		{
			NextVel = PrevVel + DeltaVel.GetClampedToMaxSize(MaxDv);
			bClamped = true;
		}
	}
	if (MaxSpeedCmS > 1.0 && NextVel.SizeSquared() > MaxSpeedCmS * MaxSpeedCmS)
	{
		NextVel = NextVel.GetClampedToMaxSize(MaxSpeedCmS);
		bClamped = true;
	}
	if (bClamped)
	{
		Value = PrevValue + 0.5 * (PrevVel + NextVel) * Dt;
		Velocity = NextVel;
	}
}

void UMatchCameraDirector::StepBoundedSpringAngleDeg(
	double& AngleDeg,
	double& AngularVelDegS,
	double TargetAngleDeg,
	double HalfLifeSec,
	double MaxSpeedDegS,
	double MaxAccelDegS2,
	double Dt)
{
	if (Dt <= 0.0)
	{
		return;
	}
	const double PrevAngle = AngleDeg;
	const double PrevVel = AngularVelDegS;
	StepCriticallyDampedAngleDeg(AngleDeg, AngularVelDegS, TargetAngleDeg, HalfLifeSec, Dt);

	bool bClamped = false;
	double NextVel = AngularVelDegS;
	if (MaxAccelDegS2 > 0.1)
	{
		const double MaxDv = MaxAccelDegS2 * Dt;
		const double DeltaVel = NextVel - PrevVel;
		if (FMath::Abs(DeltaVel) > MaxDv)
		{
			NextVel = PrevVel + FMath::Sign(DeltaVel) * MaxDv;
			bClamped = true;
		}
	}
	if (MaxSpeedDegS > 0.1 && FMath::Abs(NextVel) > MaxSpeedDegS)
	{
		NextVel = FMath::Clamp(NextVel, -MaxSpeedDegS, MaxSpeedDegS);
		bClamped = true;
	}
	if (bClamped)
	{
		AngleDeg = FMath::UnwindDegrees(PrevAngle + 0.5 * (PrevVel + NextVel) * Dt);
		AngularVelDegS = NextVel;
	}
}

void UMatchCameraDirector::StepBoundedSpringFloat(
	float& Value,
	float& Velocity,
	float Target,
	float HalfLifeSec,
	float MaxRiseRate,
	float MaxFallRate,
	float Dt)
{
	if (Dt <= 0.f)
	{
		return;
	}
	const float SafeHL = FMath::Max(HalfLifeSec, 1e-4f);
	const float Omega = UE_LN2 / SafeHL;
	const float Error = Target - Value;
	const float Accel = Error * (Omega * Omega) - Velocity * (2.f * Omega);
	Velocity += Accel * Dt;
	if (MaxRiseRate > 0.f && Velocity > MaxRiseRate)
	{
		Velocity = MaxRiseRate;
	}
	if (MaxFallRate > 0.f && Velocity < -MaxFallRate)
	{
		Velocity = -MaxFallRate;
	}
	Value += Velocity * Dt;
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
	InternalTimeSec = 0.0;
	ActiveFlightStartInternalSec = 0.0;
	WindupUntilTime = -1.0;
	WindupBiasAlpha = 0.f;
	bCloseGoalHoldActive = false;
	OutcomeHoldEndTime = -1.0;
	LastAttackEndSign = 1.0;
	ModeDwellElapsedSec = 100.f;
	bLooseBallInitialized = false;
	SmoothedLooseBallPos = FVector::ZeroVector;
	SmoothedLooseBallVel = FVector::ZeroVector;
	FilteredCarrierVel = FVector::ZeroVector;
	FilteredBallVel = FVector::ZeroVector;
	CarrierLookAheadGate.Reset(false);
	CarrierLookAheadEnableAlpha = 0.f;
	SmoothedLookAheadDir = FVector(1.0, 0.0, 0.0);
	SmoothedLookAheadDirVel = FVector::ZeroVector;
	SmoothedLookAheadVec = FVector::ZeroVector;
	SmoothedLookAheadVecVel = FVector::ZeroVector;
	FallbackAirbornePrediction.Reset();
	bHasFallbackPrediction = false;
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
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	if (bHardCut)
	{
		PreviousMode = NewMode;
		CurrentMode = NewMode;
		ModeBlendDuration = 0.f;
		ModeBlendElapsed = 1.f;
		ModeDwellElapsedSec = 0.f;
		bPendingHardCut = true;
		return;
	}
	if (NewMode == CurrentMode)
	{
		return;
	}
	PreviousMode = CurrentMode;
	CurrentMode = NewMode;
	ModeBlendDuration = CustomBlendSec >= 0.f ? CustomBlendSec : FMath::Max(Tuning.DirectorModeBlendSec, S.GetModeConfig(NewMode).BlendInSeconds);
	ModeBlendElapsed = 0.f;
	ModeDwellElapsedSec = 0.f;
}

void UMatchCameraDirector::HandleWindup(AHurlingPlayer* Striker, AHurlingPlayer* IntendedTarget, bool bGoalAttempt)
{
	if (!Striker)
	{
		return;
	}
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	LastAttackEndSign = Striker->AttackEnd();

	// Spec: Goal attempt inside ~25 m facing goal -> blend to Shot mode with high goal weight BEFORE contact!
	const FVector StrikerLoc = Striker->GetVisualFocusLocation();
	const FVector GoalMouth(LastAttackEndSign * HurlingPractice::GoalLine, 0.0, 125.0);
	const double DistToGoal = FVector::Dist2D(StrikerLoc, GoalMouth);
	const FVector ToGoal = (GoalMouth - StrikerLoc).GetSafeNormal2D();
	const bool bFacingGoal = FVector::DotProduct(Striker->GetActorForwardVector().GetSafeNormal2D(), ToGoal) > 0.45;
	if ((bGoalAttempt || DistToGoal <= S.CloseGoalAttemptRangeCm) && DistToGoal <= S.CloseGoalAttemptRangeCm && bFacingGoal)
	{
		bCloseGoalHoldActive = true;
		WindupTarget.Reset();
		WindupUntilTime = InternalTimeSec + 0.40;
		TransitionToMode(EMatchCameraMode::Shot, 0.25f, false);
		return;
	}

	// Spec: Pass wind-up biases focus toward intendedTarget 100-200 ms before contact.
	if (IntendedTarget)
	{
		WindupTarget = IntendedTarget;
		WindupUntilTime = InternalTimeSec + 0.35;
	}
}

void UMatchCameraDirector::HandleStrike(AHurlingPlayer* Striker, AHurlingPlayer* IntendedTarget, FVector Velocity)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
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
	ActiveFlightStartInternalSec = InternalTimeSec;
	bHasFallbackPrediction = false;

	const bool bFromDeadBall = (CurrentMode == EMatchCameraMode::DeadBallSetup);
	const float BlendSec = bFromDeadBall ? Tuning.DeadBallBlendBackSec : Tuning.DirectorModeBlendSec;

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
		TransitionToMode(EMatchCameraMode::Shot, bFromDeadBall ? BlendSec : Tuning.DirectorModeBlendSec, false);
		return;
	}
	if (State && State->GetPrediction().bCrossesEndLine
		&& (State->GetPrediction().Outcome == ESliotarPredictedOutcome::GoalCandidate
			|| State->GetPrediction().Outcome == ESliotarPredictedOutcome::PointCandidate
			|| State->GetPrediction().Outcome == ESliotarPredictedOutcome::Wide))
	{
		TransitionToMode(EMatchCameraMode::Shot, bFromDeadBall ? BlendSec : Tuning.DirectorModeBlendSec, false);
		return;
	}

	TransitionToMode(EMatchCameraMode::InFlight, BlendSec, false);
}

void UMatchCameraDirector::HandleShotDetected(ESliotarPredictedOutcome Outcome, const FSliotarFlightPrediction& Prediction)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	if (Prediction.CrossedEndSign != 0.0)
	{
		LastAttackEndSign = Prediction.CrossedEndSign;
	}
	ActiveFlightStartInternalSec = InternalTimeSec;
	const bool bFromDeadBall = (CurrentMode == EMatchCameraMode::DeadBallSetup);
	const float BlendSec = bFromDeadBall ? Tuning.DeadBallBlendBackSec : Tuning.DirectorModeBlendSec;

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
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	// Spec: clean catch commits Possession immediately (bypasses turnover hysteresis) with smooth blend.
	CommittedOwner = Catcher;
	PendingOwner.Reset();
	PendingHysteresisTimer = 0.f;
	bCloseGoalHoldActive = false;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	bHasFallbackPrediction = false;
	LastAttackEndSign = Catcher->AttackEnd();
	TransitionToMode(EMatchCameraMode::Possession, Tuning.DirectorModeBlendSec, false);
}

void UMatchCameraDirector::HandlePickup(AHurlingPlayer* Picker)
{
	if (!Picker)
	{
		return;
	}
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	bCloseGoalHoldActive = false;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	bHasFallbackPrediction = false;
	if (CommittedOwner.Get() == Picker)
	{
		TransitionToMode(EMatchCameraMode::Possession, Tuning.DirectorModeBlendSec, false);
		return;
	}
	// Apply >= 0.5 s possession-change hysteresis so contested pickups / interceptions don't twitch the camera!
	PendingOwner = Picker;
	PendingHysteresisTimer = Tuning.PossessionHysteresisSec;
}

void UMatchCameraDirector::HandleDeflect(AActor* DeflectedBy, FVector NewVelocity)
{
	(void)DeflectedBy;
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	bCloseGoalHoldActive = false;
	bActiveFlightIsShortPuckOut = false;
	bActiveFlightIsLongPuckOut = false;
	bHasFallbackPrediction = false;
	PendingOwner.Reset();
	PendingHysteresisTimer = 0.f;
	ActiveFlightStartInternalSec = InternalTimeSec;

	const USliotarStateComponent* State = BoundState.Get();
	if (State && State->GetPrediction().bCrossesEndLine
		&& State->GetPrediction().Outcome != ESliotarPredictedOutcome::Short)
	{
		TransitionToMode(EMatchCameraMode::Shot, Tuning.DirectorModeBlendSec, false);
	}
	else if (NewVelocity.Size() > 350.0)
	{
		TransitionToMode(EMatchCameraMode::InFlight, Tuning.DirectorModeBlendSec, false);
	}
	else
	{
		TransitionToMode(EMatchCameraMode::Contested, Tuning.DirectorModeBlendSec, false);
	}
}

void UMatchCameraDirector::HandlePossessionChange(AHurlingPlayer* OldOwner, AHurlingPlayer* NewOwner)
{
	(void)OldOwner;
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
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
		PendingHysteresisTimer = Tuning.PossessionHysteresisSec;
	}
}

void UMatchCameraDirector::HandleScore(bool bGoal, double ScoringEnd)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	LastAttackEndSign = ScoringEnd != 0.0 ? FMath::Sign(ScoringEnd) : LastAttackEndSign;
	bCloseGoalHoldActive = false;
	OutcomeHoldEndTime = InternalTimeSec + (bGoal ? S.OutcomeHoldGoalSec : S.OutcomeHoldPointSec);
	TransitionToMode(EMatchCameraMode::OutcomeHold, Tuning.DirectorModeBlendSec, false);
}

void UMatchCameraDirector::HandleWide(double End)
{
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	LastAttackEndSign = End != 0.0 ? FMath::Sign(End) : LastAttackEndSign;
	bCloseGoalHoldActive = false;
	OutcomeHoldEndTime = InternalTimeSec + S.OutcomeHoldWideSec;
	TransitionToMode(EMatchCameraMode::OutcomeHold, Tuning.DirectorModeBlendSec, false);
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
		if (const auto* State = W->GetGameState<AHurlingGameState>())
		{
			LastAttackEndSign = State->AttackEnd(bHomeRestarts);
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
		|| RestartType == HurlingMatch::ERestart::Halftime
		|| (RestartType == HurlingMatch::ERestart::PuckOut && CurrentMode != EMatchCameraMode::OutcomeHold))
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
			const FVector Loc = (*It)->GetVisualFocusLocation();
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
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	UWorld* W = GetWorld();
	const float Dt = FMath::Clamp(DeltaSeconds, 0.f, Tuning.MaxDeltaTimeSec);
	const bool bIsHardCutEval = bPendingHardCut;

	// Auto-bind to the active match sliotar if not yet bound.
	if (!BoundState.IsValid() && W)
	{
		if (const auto* State = W->GetGameState<AHurlingGameState>(); State && State->GetSliotar())
		{
			BindToSliotar(State->GetSliotar());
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

	// 1. Advance possession-change hysteresis (>= 0.5 s before committing contested turnover).
	if (PendingOwner.IsValid())
	{
		if (!State || State->GetOwnerPlayer() != PendingOwner.Get())
		{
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
				TransitionToMode(EMatchCameraMode::Possession, Tuning.DirectorModeBlendSec, false);
			}
		}
	}

	// Resolve flight prediction (authoritative from USliotarStateComponent, or live physics-matched fallback if airborne).
	const FVector RawBallPos = State ? State->GetInterpolatedPosition()
		: (BoundSliotar.IsValid() ? BoundSliotar->GetActorLocation() : FVector::ZeroVector);
	const FVector RawBallVel = State ? State->GetCachedVelocity()
		: (BoundSliotar.IsValid() ? BoundSliotar->GetFlightVelocity() : FVector::ZeroVector);

	const FSliotarFlightPrediction* Pred = (State && State->GetPrediction().bValid) ? &State->GetPrediction() : nullptr;
	const bool bStateAirborne = (AuthState == ESliotarAuthState::InFlight);
	const bool bLooseAirborne = (AuthState == ESliotarAuthState::Loose || AuthState == ESliotarAuthState::Contested)
		&& RawBallPos.Z >= static_cast<double>(Tuning.AirborneBallMinHeightCm)
		&& RawBallVel.Size() >= static_cast<double>(Tuning.AirborneBallMinSpeedCmS);
	if (!Pred && bLooseAirborne)
	{
		if (!bHasFallbackPrediction)
		{
			FSliotarPredictorParams Params;
			Params.GravityZ = W ? static_cast<double>(W->GetGravityZ()) : -980.0;
			Params.QuadraticDragCm = FSliotarPredictor::DefaultQuadraticDragCm;
			Params.LinearDamping = 0.015;
			const auto* MatchState = W ? W->GetGameState<AHurlingGameState>() : nullptr;
			const double WindTime = MatchState ? MatchState->GetBallWindTime() : InternalTimeSec;
			Params.WindAcceleration = HurlingPractice::WindAccelerationAt(WindTime);
			FallbackAirbornePrediction = FSliotarPredictor::Simulate(RawBallPos, RawBallVel, InternalTimeSec, Params);
			ActiveFlightStartInternalSec = InternalTimeSec;
			bHasFallbackPrediction = FallbackAirbornePrediction.bValid;
		}
		if (bHasFallbackPrediction)
		{
			Pred = &FallbackAirbornePrediction;
		}
	}
	else if (!bLooseAirborne)
	{
		bHasFallbackPrediction = false;
	}

	const bool bBallAirborne = (bStateAirborne || bLooseAirborne) && (Pred != nullptr);
	// Advance InternalTimeSec AFTER computing FlightElapsed so the strike frame itself has FlightElapsed == 0 on all FPS!
	const float FlightElapsed = Pred ? static_cast<float>(FMath::Max(0.0, InternalTimeSec - ActiveFlightStartInternalSec)) : 0.f;
	const float FlightRemaining = Pred ? FMath::Max(0.f, Pred->ExpectedFlightDuration - FlightElapsed) : 0.f;
	const float FlightFrac = (Pred && Pred->ExpectedFlightDuration > KINDA_SMALL_NUMBER)
		? FMath::Clamp(FlightElapsed / Pred->ExpectedFlightDuration, 0.f, 1.f)
		: 1.f;

	// 2. React to authoritative state transitions with minimum dwell protection on non-critical churn.
	if (AuthState == ESliotarAuthState::DeadBall && CurrentMode != EMatchCameraMode::DeadBallSetup)
	{
		OutcomeHoldEndTime = -1.0;
		TransitionToMode(EMatchCameraMode::DeadBallSetup, 0.f, true);
	}
	const bool bInOutcomeHold = (CurrentMode == EMatchCameraMode::OutcomeHold && InternalTimeSec < OutcomeHoldEndTime);
	const bool bDwellSatisfied = ModeDwellElapsedSec >= Tuning.MinHysteresisDwellSec;
	if (!bInOutcomeHold)
	{
		if (AuthState == ESliotarAuthState::Contested
			&& CurrentMode != EMatchCameraMode::Contested
			&& CurrentMode != EMatchCameraMode::DeadBallSetup
			&& (CurrentMode != EMatchCameraMode::Loose || bDwellSatisfied))
		{
			TransitionToMode(EMatchCameraMode::Contested, Tuning.DirectorModeBlendSec, false);
		}
		else if (AuthState == ESliotarAuthState::Loose
			&& CurrentMode != EMatchCameraMode::Loose
			&& CurrentMode != EMatchCameraMode::DeadBallSetup
			&& CurrentMode != EMatchCameraMode::OutcomeHold
			&& (CurrentMode != EMatchCameraMode::Contested || bDwellSatisfied))
		{
			TransitionToMode(EMatchCameraMode::Loose, Tuning.DirectorModeBlendSec, false);
		}
		else if (AuthState == ESliotarAuthState::InFlight && Pred
			&& FlightRemaining < 0.35f
			&& State && State->GetContestedPlayerCount() >= 2
			&& CurrentMode == EMatchCameraMode::InFlight)
		{
			TransitionToMode(EMatchCameraMode::Contested, Tuning.DirectorModeBlendSec, false);
		}
		else if ((AuthState == ESliotarAuthState::InHand || AuthState == ESliotarAuthState::OnHurley)
			&& CurrentMode == EMatchCameraMode::DeadBallSetup
			&& State && State->GetActiveRestartType() == HurlingMatch::ERestart::None)
		{
			TransitionToMode(EMatchCameraMode::Possession, Tuning.DirectorModeBlendSec, false);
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

	// 4. Filter velocities (0.3 s half-life) and smooth ball input (frame-rate-independent via substepping).
	const AHurlingPlayer* ActiveCarrier = CommittedOwner.Get();
	if (!ActiveCarrier && State && (AuthState == ESliotarAuthState::InHand || AuthState == ESliotarAuthState::OnHurley || AuthState == ESliotarAuthState::DeadBall))
	{
		ActiveCarrier = State->GetOwnerPlayer();
	}
	const FVector RawCarrierVel = ActiveCarrier ? ActiveCarrier->GetVelocity() : FVector::ZeroVector;
	const double BallHalfLife = (AuthState == ESliotarAuthState::Loose || AuthState == ESliotarAuthState::Contested)
		? static_cast<double>(Tuning.LooseBallHalfLifeSec)
		: static_cast<double>(Tuning.ActiveBallHalfLifeSec);

	const double MaxSubDt = FMath::Max(static_cast<double>(Tuning.MaxSubstepSec), 1e-4);
	const int32 Substeps = FMath::Max(1, FMath::CeilToInt(static_cast<double>(Dt) / MaxSubDt));
	const double SubDt = static_cast<double>(Dt) / static_cast<double>(Substeps);
	const float SubDtF = static_cast<float>(SubDt);

	if (!bLooseBallInitialized || bPendingHardCut)
	{
		SmoothedLooseBallPos = RawBallPos;
		SmoothedLooseBallVel = FVector::ZeroVector;
		FilteredCarrierVel = RawCarrierVel;
		FilteredBallVel = RawBallVel;
		bLooseBallInitialized = true;
	}
	else
	{
		for (int32 Step = 0; Step < Substeps; ++Step)
		{
			StepCriticallyDampedVector(SmoothedLooseBallPos, SmoothedLooseBallVel, RawBallPos, BallHalfLife, SubDt);
			StepExpDecayVector(FilteredCarrierVel, RawCarrierVel, static_cast<double>(Tuning.VelocityFilterHalfLifeSec), SubDt);
			StepExpDecayVector(FilteredBallVel, RawBallVel, static_cast<double>(Tuning.VelocityFilterHalfLifeSec), SubDt);
		}
	}

	// Carrier anchor uses smoothed visual mesh position (1.2.2) and filtered 0.3 s look-ahead velocity (1.2.4) with hysteresis (1.2.5).
	FVector CarrierAnchor = SmoothedLooseBallPos;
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
		CarrierAnchor = State->GetIntendedTarget()->GetVisualFocusLocation();
	}
	else if (ActiveCarrier)
	{
		CarrierAnchor = ActiveCarrier->GetVisualFocusLocation();
		LastAttackEndSign = ActiveCarrier->AttackEnd();

		const FVector FilteredVel2D(FilteredCarrierVel.X, FilteredCarrierVel.Y, 0.0);
		const float FilteredSpeed2D = static_cast<float>(FilteredVel2D.Size());
		const bool bEnableLA = CarrierLookAheadGate.Update(
			FilteredSpeed2D,
			Tuning.LookAheadEnterSpeedCmS,
			Tuning.LookAheadExitSpeedCmS,
			Tuning.MinHysteresisDwellSec,
			Dt);
		StepExpDecayFloat(CarrierLookAheadEnableAlpha, bEnableLA ? 1.f : 0.f, Tuning.LookAheadEnableHalfLifeSec, Dt);

		const FVector GoalDir(LastAttackEndSign, 0.0, 0.0);
		const double GoalBias = static_cast<double>(Tuning.LookAheadGoalBias);
		const FVector RawDir = FilteredSpeed2D > 50.f
			? (FilteredVel2D.GetSafeNormal() * (1.0 - GoalBias) + GoalDir * GoalBias).GetSafeNormal()
			: GoalDir;
		DesiredLookAheadDir = RawDir;
		const double TravelMag = FMath::Clamp(
			static_cast<double>(FilteredSpeed2D) * static_cast<double>(Tuning.LookAheadTimeSec) * static_cast<double>(CarrierLookAheadEnableAlpha),
			0.0,
			static_cast<double>(Tuning.LookAheadMaxCm));
		DesiredLookAheadVec = SmoothedLookAheadDir * TravelMag;

		// Smooth pre-contact pass wind-up bias (exponentially blended, zero step!).
		const bool bWindupActive = (InternalTimeSec <= WindupUntilTime) && WindupTarget.IsValid();
		StepExpDecayFloat(WindupBiasAlpha, bWindupActive ? 0.30f : 0.f, 0.14f, Dt);
		if (WindupBiasAlpha > 0.005f && WindupTarget.IsValid())
		{
			CarrierAnchor = FMath::Lerp(CarrierAnchor, WindupTarget->GetVisualFocusLocation(), static_cast<double>(WindupBiasAlpha));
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
		for (int32 Step = 0; Step < Substeps; ++Step)
		{
			StepCriticallyDampedVector(SmoothedLookAheadDir, SmoothedLookAheadDirVel, DesiredLookAheadDir,
				static_cast<double>(Tuning.LookAheadDirectionHalfLifeSec), SubDt);
			if (!SmoothedLookAheadDir.IsNearlyZero())
			{
				SmoothedLookAheadDir.Normalize();
			}
			StepCriticallyDampedVector(SmoothedLookAheadVec, SmoothedLookAheadVecVel, DesiredLookAheadVec,
				static_cast<double>(Tuning.VelocityFilterHalfLifeSec), SubDt);
		}
	}

	const FVector InputBall = SmoothedLooseBallPos;
	const FVector InputCarrier = CarrierAnchor + ((CurrentMode == EMatchCameraMode::Possession) ? SmoothedLookAheadVec : FVector::ZeroVector);

	const FVector InputLanding = Pred ? Pred->GetPrimaryLandingPoint() : InputBall;
	const double GoalEnd = (Pred && Pred->CrossedEndSign != 0.0) ? Pred->CrossedEndSign : LastAttackEndSign;
	const FVector InputGoal(GoalEnd * HurlingPractice::GoalLine, 0.0, 140.0);

	// 5. Blend focus weights between PreviousMode and CurrentMode (normalized to sum to 1).
	float PrevWb, PrevWl, PrevWc, PrevWg;
	float CurrWb, CurrWl, CurrWc, CurrWg;
	ResolveModeWeights(PreviousMode, FlightFrac, PrevWb, PrevWl, PrevWc, PrevWg);
	ResolveModeWeights(CurrentMode, FlightFrac, CurrWb, CurrWl, CurrWc, CurrWg);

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
		const double DistToGoal = FVector::Dist2D(ActiveCarrier->GetVisualFocusLocation(), InputGoal);
		const float ShootRangeAlpha = static_cast<float>(1.0 - FMath::SmoothStep(2400.0, 4800.0, DistToGoal));
		TargetFov = FMath::Lerp(CurrCfg.TargetFovDeg - 1.5f, CurrCfg.TargetFovDeg + 3.0f, ShootRangeAlpha);
	}
	else if (CurrentMode == EMatchCameraMode::InFlight && Pred)
	{
		if (bActiveFlightIsShortPuckOut)
		{
			TargetFov = FMath::Min(TargetFov, 42.f);
		}
		else if (bActiveFlightIsLongPuckOut)
		{
			const float EarlyWiden = FMath::SmoothStep(0.0f, 0.12f, FlightFrac);
			const float LateTighten = FMath::SmoothStep(0.55f, 0.95f, FlightFrac);
			TargetFov = FMath::Lerp(42.f, 52.f, EarlyWiden * (1.f - LateTighten));
		}
	}
	else if (CurrentMode == EMatchCameraMode::DeadBallSetup && State)
	{
		if (State->GetActiveRestartType() == HurlingMatch::ERestart::PuckOut)
		{
			TargetFov = 46.f;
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
	Out.FilteredCarrierVelocity = FilteredCarrierVel;
	Out.FilteredBallVelocity = FilteredBallVel;
	Out.bBallAirborne = bBallAirborne;
	Out.PredictedFlightDistCm = Pred ? Pred->HorizontalDistanceCm : 0.f;
	Out.bIsLongStrike = bBallAirborne && (Out.PredictedFlightDistCm >= Tuning.LongStrikeLeadDistanceCm);
	Out.FlightRemainingSec = FlightRemaining;

	Out.TargetFovDeg = FMath::Clamp(TargetFov, Tuning.GlobalMinFovDeg, Tuning.GlobalMaxFovDeg);
	Out.MinFovDeg = FMath::Max(Tuning.GlobalMinFovDeg, FMath::Lerp(PrevCfg.MinFovDeg, CurrCfg.MinFovDeg, BlendAlpha));
	Out.MaxFovDeg = FMath::Min(Tuning.GlobalMaxFovDeg, FMath::Lerp(PrevCfg.MaxFovDeg, CurrCfg.MaxFovDeg, BlendAlpha));
	Out.PanTiltHalfLifeSec = Tuning.RotationHalfLifeSec;
	Out.RailHalfLifeSec = Tuning.PositionHalfLifeSec;
	Out.FovHalfLifeSec = Tuning.FovZoomOutHalfLifeSec;
	Out.bKeepBallUpperThird = (CurrentMode == EMatchCameraMode::Contested && RawBallPos.Z > 190.0);
	Out.bHoldGoalMouth = (CurrentMode == EMatchCameraMode::Shot && bCloseGoalHoldActive);
	Out.AttackEndSign = GoalEnd;
	Out.CommittedOwner = CommittedOwner;
	Out.PendingOwner = PendingOwner;
	Out.PendingHysteresisRemainingSec = PendingHysteresisTimer;

	// Build Framer fit points per mode (ball + landing zone in flight, ball + goal posts on shot, etc.).
	Out.FitPoints.Add(RawBallPos);
	if (bBallAirborne && Pred && !bActiveFlightIsShortPuckOut)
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

	if (!bIsHardCutEval)
	{
		InternalTimeSec += static_cast<double>(Dt);
		ModeDwellElapsedSec += Dt;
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
