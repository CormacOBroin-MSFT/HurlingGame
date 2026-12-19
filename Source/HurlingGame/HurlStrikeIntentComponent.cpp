#include "HurlStrikeIntentComponent.h"

#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HurlStrikeTuning.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "InputCoreTypes.h"

bool UHurlStrikeIntentComponent::CanSwing(bool bAllowSolo) const
{
	return Hurler().HasSliotar() && Hurler().HubSwing() == ESwing::None && QueuedSwing == ESwing::None
		&& (bAllowSolo || !Hurler().HubSoloAge()) && Hurler().HubContact() == HurlingPractice::EContact::None && Hurler().RecoveryTime <= 0.f
		&& (!Hurler().PracticeMode || !Hurler().PracticeMode->IsPlayStopped());
}

bool UHurlStrikeIntentComponent::TryAIPass(const FVector& Direction)
{
	if (!CanSwing(/*bAllowSolo=*/true))
	{
		return false;
	}
	AHurlingPlayer* Target = Hurler().PracticeMode ? Hurler().PracticeMode->FindReceiver(Hurler(), Direction) : nullptr;
	if (!Target)
	{
		return false;
	}
	return TryAIPassTo(*Target);
}

bool UHurlStrikeIntentComponent::TryAIPassTo(AHurlingPlayer& Target)
{
	if (!CanSwing(/*bAllowSolo=*/true) || &Target == &Hurler())
	{
		return false;
	}
	const FVector Dir = Planar(Target.GetActorLocation() - Hurler().GetActorLocation()).GetSafeNormal2D();
	if (Dir.IsNearlyZero())
	{
		return false;
	}
	QueuedPassTarget = &Target;
	QueuedSwing = ESwing::Pass;
	QueuedShotAim = Dir;
	return true;
}

bool UHurlStrikeIntentComponent::TryAIShot(const FVector& Direction, float Power, bool bGoal)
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

int32 UHurlStrikeIntentComponent::GetPassTarget() const
{
	return CanSwing() && !IsChargingShot()
		? HurlingPractice::FindPassGate(Hurler().Sliotar->GetActorLocation(), Hurler().HubDriveDirection()) : INDEX_NONE;
}

void UHurlStrikeIntentComponent::ClearToward(const FVector& Destination)
{
	if (CanSwing(/*bAllowSolo=*/true))
	{
		Hurler().HubDriveDirection() = (Destination - Hurler().GetActorLocation()).GetSafeNormal2D();
		QueuedSwing = ESwing::Clearance;
	}
}

float UHurlStrikeIntentComponent::GetShotPower() const
{
	return IsChargingShot()
		? UHurlStrikeTuning::GetDefault().ChargeFromHeldSeconds(GetWorld()->GetTimeSeconds() - *ShotStartedAt)
		: 0.f;
}

bool UHurlStrikeIntentComponent::TryStrikeFeint()
{
	if (!IsChargingShot() || !Hurler().HasSliotar())
	{
		return false;
	}
	if (!FeintState.TryTriggerStrikeFeint(true, Hurler().HubDriveDirection(), Hurler().GetActorForwardVector(), Hurler().GetActorRightVector()))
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
		Hurler().StartSkillOverlay(FeintSkill, 0.85f, false);
	}
	Hurler().GetCharacterMovement()->AddImpulse(FeintState.GetBurstVelocity(), true);
	Hurler().ShowCue(TEXT("Dummy feint!"));
	return true;
}

void UHurlStrikeIntentComponent::Pass()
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
		const bool bLob = IsGoalModifierHeld() && Hurler().PracticeMode && Hurler().PracticeMode->IsContactDrill() && !Hurler().PracticeMode->IsSetPieceTaker(Hurler());
		if (!bLob && Hurler().PracticeMode && Hurler().PracticeMode->IsContactDrill() && !Hurler().PracticeMode->IsSetPieceTaker(Hurler())
			&& !Hurler().PracticeMode->FindReceiver(Hurler(), Hurler().HubDriveDirection()))
		{
			Hurler().ShowCue(TEXT("Aim toward your teammate to pass."));
			return;
		}
		if (Hurler().HubSoloAge().IsSet())
		{
			Hurler().HubStrikeFromSolo() = true;
			Hurler().HubSoloSuppressedUntilRelease() = true;
			Hurler().ReleaseSoloInput();
		}
		QueuedSwing = ESwing::Pass;
		QueuedPassKind = bLob ? EHurlPassKind::Lob : EHurlPassKind::Standard;
	}
	else if (Hurler().HasSliotar())
	{
		Hurler().InputBuffer.Queue(EBufferedAction::Pass, GetWorld()->GetTimeSeconds());
	}
}

void UHurlStrikeIntentComponent::PressThroughBall()
{
	// Phase 6: Y is only ever the through ball; the shoulder is B off the ball.
	if (!Hurler().HasSliotar())
	{
		return;
	}
	// With the sliotar, Y never shoulders: it charges a through ball in open play and does nothing elsewhere.
	if (!Hurler().PracticeMode || !Hurler().PracticeMode->IsContactDrill() || Hurler().PracticeMode->IsSetPieceTaker(Hurler())
		|| !CanSwing(/*bAllowSolo=*/true) || IsChargingShot() || IsChargingThroughBall())
	{
		return;
	}
	if (Hurler().HubSoloAge().IsSet())
	{
		Hurler().HubStrikeFromSolo() = true;
		Hurler().HubSoloSuppressedUntilRelease() = true;
	}
	Hurler().ReleaseSoloInput();
	ThroughStartedAt = GetWorld()->GetTimeSeconds();
}

float UHurlStrikeIntentComponent::GetThroughBallPower() const
{
	return IsChargingThroughBall()
		? UHurlPassingTuning::GetDefault().ThroughChargeFromHeldSeconds(GetWorld()->GetTimeSeconds() - *ThroughStartedAt)
		: 0.f;
}

void UHurlStrikeIntentComponent::ReleaseThroughBall()
{
	if (!IsChargingThroughBall())
	{
		return;
	}
	ThroughPower = GetThroughBallPower();
	ThroughStartedAt.Reset();
	if (!Hurler().PracticeMode || !CanSwing(/*bAllowSolo=*/true))
	{
		return;
	}
	const auto* ViewController = Cast<AHurlingPracticeController>(Hurler().GetController());
	ThroughAssist = ViewController ? ViewController->GetPassAssist() : EHurlPassAssist::Assisted;
	// Assisted and Semi lock onto the best runner in the stick direction; Manual (or nobody there) plays it into space.
	AHurlingPlayer* Runner = ThroughAssist == EHurlPassAssist::Manual ? nullptr : Hurler().PracticeMode->FindThroughBallReceiver(Hurler(), Hurler().HubDriveDirection());
	if (Hurler().HubSoloAge().IsSet())
	{
		Hurler().HubStrikeFromSolo() = true;
		Hurler().HubSoloSuppressedUntilRelease() = true;
	}
	QueuedSwing = ESwing::Pass;
	QueuedPassKind = EHurlPassKind::Through;
	QueuedPassTarget = Runner;
	QueuedShotAim = Hurler().HubDriveDirection();
	Hurler().PracticeMode->BeginPassRun(Hurler(), Runner);
}

void UHurlStrikeIntentComponent::ResumeThroughCharge(double StartedAt)
{
	Hurler().FinishStrike();
	if (Hurler().PracticeMode && Hurler().PracticeMode->IsContactDrill() && !Hurler().PracticeMode->IsSetPieceTaker(Hurler()) && CanSwing() && !IsChargingShot())
	{
		ThroughStartedAt = StartedAt;
	}
}

void UHurlStrikeIntentComponent::QueueReceivedThroughBall(double HeldSec)
{
	ResumeThroughCharge(GetWorld()->GetTimeSeconds() - FMath::Max(HeldSec, 0.0));
	if (IsChargingThroughBall())
	{
		Hurler().ShowCue(TEXT("First-time through ball."));
		ReleaseThroughBall();
	}
}

void UHurlStrikeIntentComponent::BeginShot()
{
	if (CanSwing(/*bAllowSolo=*/true) && !IsChargingShot() && !IsChargingThroughBall())
	{
		if (Hurler().HubSoloAge().IsSet())
		{
			Hurler().HubStrikeFromSolo() = true;
			Hurler().HubSoloSuppressedUntilRelease() = true;
		}
		Hurler().ReleaseSoloInput();
		ShotStartedAt = GetWorld()->GetTimeSeconds();
	}
}

bool UHurlStrikeIntentComponent::IsGoalModifierHeld() const
{
	const APlayerController* PC = Cast<APlayerController>(Hurler().GetController());
	return PC && (PC->IsInputKeyDown(EKeys::Gamepad_LeftShoulder) || PC->IsInputKeyDown(EKeys::Q));
}

void UHurlStrikeIntentComponent::EndShot()
{
	if (IsChargingShot())
	{
		ShotPower = GetShotPower();
		ShotLoftInput = StrikeLoftInput;
		bGoalAttempt = IsGoalModifierHeld()
			|| (Hurler().PracticeMode && Hurler().PracticeMode->IsSetPieceTaker(Hurler()) && Hurler().PracticeMode->GetReadySetPiece() == HurlingMatch::ERestart::Penalty);
		ShotStartedAt.Reset();
		if (CanSwing(/*bAllowSolo=*/true))
		{
			if (Hurler().HubSoloAge().IsSet())
			{
				Hurler().HubStrikeFromSolo() = true;
				Hurler().HubSoloSuppressedUntilRelease() = true;
			}
			QueuedSwing = ESwing::Shot;
			if (Hurler().HubSoloAge() && *Hurler().HubSoloAge() < SoloTiming().Catch)
			{
				Hurler().ShowCue(TEXT("Solo strike!"));
			}
		}
	}
}

void UHurlStrikeIntentComponent::ResumeShotCharge(double StartedAt)
{
	Hurler().FinishStrike();
	if (CanSwing())
	{
		ShotStartedAt = StartedAt;
	}
}

void UHurlStrikeIntentComponent::QueueReceivedShot(float Power, bool bGoal, const FVector& Aim, float LoftInput)
{
	if (!Hurler().HasSliotar())
	{
		return;
	}
	Hurler().FinishStrike();
	if (CanSwing())
	{
		ShotPower = Power;
		ShotLoftInput = LoftInput;
		bGoalAttempt = bGoal;
		QueuedSwing = ESwing::Shot;
		QueuedShotAim = Aim.IsNearlyZero()
			? (FVector(Hurler().AttackEnd() * HurlingPractice::GoalLine, 0, 0) - Hurler().GetActorLocation()).GetSafeNormal2D() : Aim;
		Hurler().ShowCue(TEXT("First-touch strike."));
	}
}
