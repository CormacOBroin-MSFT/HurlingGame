#include "HurlLocomotionComponent.h"

#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlMovementTuning.h"
#include "HurlTackleTuning.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"

void UHurlLocomotionComponent::ApplyDriveInput(const FVector2D& RawStick, float RawSprint, bool bGuard, float DeltaSeconds)
{
	if (Hurler().IsMoveInputIgnored() || (Hurler().PracticeMode && Hurler().PracticeMode->IsPlayStopped()))
	{
		return;
	}

	const FVector2D Keyboard(Hurler().GetInputAxisValue(TEXT("MoveRight")), Hurler().GetInputAxisValue(TEXT("MoveUp")));
	const FVector2D Input = Keyboard.IsNearlyZero() ? ShapeStick(RawStick) : Keyboard.GetSafeNormal();
	const float Sprint = FMath::Clamp((RawSprint - 0.09f) / 0.87f, 0.f, 1.f);
	const auto* ViewController = Cast<AHurlingPracticeController>(Hurler().GetController());
	const FVector Direction = ViewController ? ViewController->ScreenToField(Input, Hurler().AttackEnd())
		: HurlingPractice::ScreenRight * Input.X + HurlingPractice::ScreenUp * Input.Y;
	if (Hurler().PracticeMode && Hurler().PracticeMode->IsSetPieceTaker(Hurler()))
	{
		if (!Direction.IsNearlyZero() && Hurler().HubSwing() == ESwing::None && Hurler().HubQueuedSwing() == ESwing::None)
		{
			AimSetPiece(Direction);
		}
		return;
	}
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const FHurlingAthleteProfile& Profile = Hurler().GetAthleteProfile();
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
	const bool bAllowGuard = Hurler().PracticeMode
		&& (Hurler().PracticeMode->IsContactDrill() || (GetWorld() && GetWorld()->GetMapName().Contains(TEXT("TestPitch"))));
	// Section 4.1 bug fix: apply TopSpeedScale on player speed limit.
	const float TopLimit = FMath::Lerp(Tuning.RunSpeed, Tuning.SprintSpeed, SprintRamp) * Profile.TopSpeedScale;
	Move(Direction, static_cast<float>(Input.Size()), TopLimit, bGuard && bAllowGuard, DeltaSeconds);
}

void UHurlLocomotionComponent::AimSetPiece(const FVector& Direction)
{
	DriveDirection = Direction.GetSafeNormal2D();
	if (Hurler().PracticeMode && Hurler().PracticeMode->GetReadySetPiece() == HurlingMatch::ERestart::Sideline)
	{
		const double Side = FMath::Sign(Hurler().GetActorLocation().Y);
		DriveDirection.Y = Side * FMath::Min(-.08, DriveDirection.Y * Side);
		DriveDirection.Normalize();
	}
	if (!Hurler().PracticeMode || !Hurler().PracticeMode->GetGroundSetPiece(Hurler()))
	{
		Hurler().SetActorRotation(DriveDirection.Rotation());
	}
}

void UHurlLocomotionComponent::GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds, bool bWantsSprint)
{
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlingAthleteProfile& Profile = Hurler().GetAthleteProfile();
	const FVector Direction = Planar(Destination - Hurler().GetActorLocation());
	const double DistCm = Direction.Size();
	const float Strength = ArrivalStrength(DistCm);
	const bool bCanSprint = bWantsSprint && !bGuard && !StaminaState.bExhausted
		&& Strength > 0.35f && DistCm > static_cast<double>(AITuning.AISprintMinDistanceCm);
	StepSprintRamp(bCanSprint, DeltaSeconds);
	const float CurrentSpeed = static_cast<float>(Planar(Hurler().GetVelocity()).Size());
	AITuning.StepStamina(StaminaState, bCanSprint, SprintRamp, CurrentSpeed, DeltaSeconds);
	// Section 4.1 & Phase 2.4: apply TopSpeedScale and interpolate toward SprintSpeed via SprintRamp + stamina.
	const float BaseRunLimit = Tuning.RunSpeed * Pace * Profile.TopSpeedScale;
	const float SprintLimit = Tuning.SprintSpeed * Profile.TopSpeedScale;
	const float SpeedLimit = FMath::Lerp(BaseRunLimit, FMath::Max(BaseRunLimit, SprintLimit), SprintRamp);
	Move(Direction, Strength, SpeedLimit, bGuard, DeltaSeconds);
}

void UHurlLocomotionComponent::StepSprintRamp(bool bSprinting, float DeltaSeconds)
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

float UHurlLocomotionComponent::GetMaxRunSpeed() const
{
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	return (StaminaState.bExhausted ? Tuning.RunSpeed : Tuning.SprintSpeed) * Hurler().GetAthleteProfile().TopSpeedScale;
}

void UHurlLocomotionComponent::RunTimedTo(const FVector& Destination, float SpeedCmS, float DeltaSeconds)
{
	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const FVector Direction = Planar(Destination - Hurler().GetActorLocation());
	const float SpeedLimit = FMath::Clamp(SpeedCmS, 0.f, GetMaxRunSpeed());
	const bool bSprinting = SpeedLimit > Tuning.RunSpeed * Hurler().GetAthleteProfile().TopSpeedScale;
	StepSprintRamp(bSprinting, DeltaSeconds);
	UHurlAITuning::GetDefault().StepStamina(StaminaState, bSprinting, SprintRamp, static_cast<float>(Planar(Hurler().GetVelocity()).Size()), DeltaSeconds);
	Move(Direction, ArrivalStrength(Direction.Size()), SpeedLimit, false, DeltaSeconds);
}

void UHurlLocomotionComponent::Move(const FVector& Direction, float Strength, float SpeedLimit, bool bGuard, float DeltaSeconds)
{
	bGuarding = bGuard;
	const bool bBrace = IsGuarding();
	UCharacterMovementComponent* Movement = Hurler().GetCharacterMovement();
	if (Hurler().HubStrikeTravelId())
	{
		return;
	}

	const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();
	const FVector Vel2D = Planar(Hurler().GetVelocity());
	const float Speed = static_cast<float>(Vel2D.Size());
	const bool bPlayerDriven = Hurler().IsPlayerControlled() && Hurler().RecoveryTime <= 0.f && !bBrace;
	const FHurlingAthleteProfile& Profile = Hurler().GetAthleteProfile();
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
		}
	}

	const float GuardCap = Hurler().IsKeeper() ? Tuning.GuardMaxSpeedKeeper : Tuning.GuardMaxSpeedOutfield;
	// LT jockey (DefendHook): a capped shuffle that keeps facing the ball carrier; LB's guard takes precedence.
	const bool bJockey = !bBrace && Hurler().IsJockeying();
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
	Movement->bOrientRotationToMovement = (!bBrace && !bJockey) || Hurler().HasSliotar();
	DesiredMoveVelocity = Strength >= .01f ? DesiredDir * (Strength * Movement->MaxWalkSpeed) : FVector::ZeroVector;
	if ((bBrace || bJockey) && !Movement->bOrientRotationToMovement && Hurler().Sliotar)
	{
		FVector Threat = Planar(Hurler().Sliotar->GetActorLocation() - Hurler().GetActorLocation());
		if (Hurler().IsKeeper())
		{
			const double Facing = Hurler().PracticeMode && Hurler().PracticeMode->IsMatch() ? Hurler().AttackEnd() : -1.0;
			Threat.X = Facing * FMath::Max(Threat.X * Facing, 220.0);
		}
		if (!Threat.IsNearlyZero(15.0))
		{
			FRotator Facing = Hurler().GetActorRotation();
			Facing.Yaw = FMath::FixedTurn(Facing.Yaw, Threat.Rotation().Yaw, 620.0 * DeltaSeconds);
			Hurler().SetActorRotation(Facing);
		}
	}

	if (Strength >= .01f)
	{
		DriveDirection = Direction.GetSafeNormal2D();
		Hurler().AddMovementInput(DriveDirection, Strength * (Hurler().RecoveryTime > 0.f ? .34f : 1.f));
	}
}

bool UHurlLocomotionComponent::IsGuarding() const
{
	return bGuarding && Hurler().RecoveryTime <= 0.f && Hurler().HubContact() == HurlingPractice::EContact::None
		&& Hurler().HubSwing() == ESwing::None && !Hurler().HubSoloAge() && !Hurler().IsChargingShot();
}
