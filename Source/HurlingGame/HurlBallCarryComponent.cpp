#include "HurlBallCarryComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HurlHandlingTuning.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlerAnim.h"
#include "HurlerMotionTable.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"

void UHurlBallCarryComponent::NoteSoloInput(bool bSolo)
{
	bSoloInputHeld = bSolo;
	if (!bSolo && !bSoloHeld)
	{
		bSoloSuppressedUntilRelease = false;
	}
}

FVector UHurlBallCarryComponent::SocketWorld(FName Socket) const
{
	const USkeletalMeshComponent* Body = Hurler().GetMesh();
	return Body->DoesSocketExist(Socket) ? Body->GetSocketLocation(Socket)
		: Hurler().GetActorLocation() + FVector(30, 0, 25);
}

FVector UHurlBallCarryComponent::GetCarryHandWorld() const
{
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive())
	{
		FTransform CarryTransform;
		if (Hurler().MetaHumanRig->GetBallCarrySocketTransform(CarryTransform))
		{
			return CarryTransform.GetLocation();
		}
	}
	return SocketWorld(CarrySocket);
}

FVector UHurlBallCarryComponent::GetHurleyGripWorld() const
{
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive())
	{
		FTransform GripTransform;
		if (Hurler().MetaHumanRig->GetHurleyGripRSocketTransform(GripTransform))
		{
			return GripTransform.GetLocation();
		}
	}
	return SocketWorld(GripSocket);
}

FVector UHurlBallCarryComponent::GetHurleyBasWorld() const
{
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive())
	{
		FTransform BasTransform;
		if (Hurler().MetaHumanRig->GetHurleyBasSocketTransform(BasTransform))
		{
			return BasTransform.GetLocation();
		}
	}
	return SocketWorld(BasSocket);
}

FVector UHurlBallCarryComponent::GetHurleyBasFaceWorld() const
{
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive())
	{
		FTransform BasTransform;
		if (Hurler().MetaHumanRig->GetHurleyBasSocketTransform(BasTransform))
		{
			const FVector Face = BasTransform.GetUnitAxis(EAxis::Y).GetSafeNormal();
			return Face.Z >= 0.0 ? Face : -Face;
		}
	}
	const FVector Face = Hurler().GetMesh()->GetSocketTransform(GripSocket).TransformVectorNoScale(SoloFaceInGrip).GetSafeNormal();
	return Face.Z >= 0.0 ? Face : -Face;
}

FVector UHurlBallCarryComponent::SoloBasPosition() const
{
	const FVector Bas = GetHurleyBasWorld();
	const FVector Top = GetHurleyBasFaceWorld();
	// On MetaHuman UE5 rig, ensure balanced solo face points upward cleanly even during rapid turn transitions.
	const FVector LiftDir = (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive() && Top.Z < 0.85)
		? FVector::UpVector
		: Top;
	return Bas + LiftDir * (HurlingPractice::BallRadius + 1.5);
}

FTransform UHurlBallCarryComponent::CarryMeshTransform() const
{
	const bool bUseMetaHuman = Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive();
	const USkeletalMeshComponent* Body = (bUseMetaHuman && Hurler().MetaHumanRig->GetMetaHumanBody())
		? static_cast<const USkeletalMeshComponent*>(Hurler().MetaHumanRig->GetMetaHumanBody())
		: Hurler().GetMesh();
	return Body->GetComponentTransform();
}

FVector UHurlBallCarryComponent::CarryPosition() const
{
	const bool bUseMetaHuman = Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive();
	const FTransform MeshTransform = CarryMeshTransform();
	const FVector Hand = GetCarryHandWorld();
	const auto ResolveBasWorld = [this]() -> FVector
	{
		return GetHurleyBasWorld();
	};
	if (Hurler().PracticeMode)
	{
		if (const auto Mark = Hurler().PracticeMode->GetGroundSetPiece(Hurler()))
		{
			return *Mark;
		}
	}

	// Strike from the solo: the bas taps the sliotar up towards chest height and it drops onto the strike's contact point.
	if (Hurler().HubPopUpStrike() && !(Hurler().HubReleasePending() && Hurler().HubStrikeAge() >= Hurler().HubStrikeContactAt()))
	{
		const float Elapsed = Hurler().HubReleasePending() ? Hurler().HubPopUpLead() + FMath::Max(Hurler().HubStrikeAge() - Hurler().HubStrikeEntryAt(), 0.f) / StrikeRate : Hurler().HubPopUpElapsed();
		const double Alpha = FMath::Clamp(Elapsed / FMath::Max(Hurler().HubPopUpLead() + Hurler().HubPopUpStrikeLead(), UE_KINDA_SMALL_NUMBER), 0.f, 1.f);
		const double Apex = UHurlHandlingTuning::GetDefault().SoloPopUpApexHeightCm;
		const double Z0 = Hurler().HubPopUpStartLocal().Z;
		const double Z1 = Hurler().HubPopUpContactLocal().Z;
		const double Arc = FMath::Square(FMath::Sqrt(FMath::Max(Apex - Z0, 0.0)) + FMath::Sqrt(FMath::Max(Apex - Z1, 0.0)));
		FVector Local = FMath::Lerp(Hurler().HubPopUpStartLocal(), Hurler().HubPopUpContactLocal(), Ease(Alpha, 1.0));
		Local.Z = Z0 + (Z1 - Z0) * Alpha + Arc * Alpha * (1.0 - Alpha);
		return MeshTransform.TransformPosition(Local);
	}

	// Strike: the left hand tosses the ball into the hurley's sweet spot, which the clip brings to a known point at contact.
	if (Hurler().HubReleasePending())
	{
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
		if (Hurler().HubStrikeAge() >= Hurler().HubStrikeContactAt() && Anim && Anim->CanPlay(Hurler().HubSwingClip()))
		{
			return Hurler().HubHandPassSwing() ? Hand : ResolveBasWorld();
		}
		const FVector ContactPoint = HurlerMotion::ContactPoint(Hurler().HubSwingClip(), FVector(-20, 70, 100));
		const FVector ContactWorld = MeshTransform.TransformPosition(ContactPoint);
		const FVector From = MeshTransform.TransformPosition(Hurler().HubTossStartLocal());
		float Alpha = FMath::Clamp(Hurler().HubStrikeAge() / Hurler().HubStrikeContactAt(), 0.f, 1.f);
		const float TossAt = HurlerMotion::EventTime(Hurler().HubSwingClip(), TEXT("toss_start"), -1.f);
		if (TossAt >= 0.f && Hurler().HubStrikeAge() < Hurler().HubStrikeContactAt())
		{
			const float Time = Hurler().StrikeClipTime();
			if (Time <= TossAt)
			{
				return Hand;
			}
			const float ContactAt = HurlerMotion::EventTime(Hurler().HubSwingClip(), TEXT("contact"), TossAt + .15f);
			// The toss flies in real time: the Phase 6 toss window slows the clip's loading phase, not the sliotar.
			const float FlightTime = FMath::Max(Hurler().StrikeRealSeconds(TossAt, ContactAt), UE_KINDA_SMALL_NUMBER);
			Alpha = FMath::Clamp(Hurler().StrikeRealSeconds(TossAt, Time) / FlightTime, 0.f, 1.f);
			if (Hurler().HubStrikeTravelEndAt() > 0.f)
			{
				const TOptional<FVector> TossPoint = HurlerMotion::TossPoint(Hurler().HubSwingClip());
				if (TossPoint.IsSet())
				{
					const auto Keys = HurlerMotion::StrikeTravel(Hurler().HubSwingClip());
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
					if (Hurler().MetaHumanRig->GetHurleyBasSocketTransform(BasTransform))
					{
						Face = BasTransform.GetUnitAxis(EAxis::Y);
					}
				}
				else
				{
					Face = Hurler().GetMesh()->GetSocketTransform(GripSocket).TransformVectorNoScale(SoloFaceInGrip);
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
	if (Hurler().HubScoopAge() < .6f)
	{
		const EHurlerClip Clip = Hurler().HubScoopRun() ? EHurlerClip::ScoopGroundRun : EHurlerClip::ScoopGroundStand;
		const float LiftAt = HurlerMotion::EventTime(Clip, TEXT("scoop"), 0.f);
		const float CatchAt = HurlerMotion::EventTime(Clip, TEXT("catch"), 0.f);
		if (LiftAt > 0.f && Hurler().HubScoopAge() < CatchAt)
		{
			const FVector Bas = ResolveBasWorld();
			return Hurler().HubScoopAge() < LiftAt ? FMath::Lerp(Hurler().HubScoopOrigin(), Bas, Ease(Hurler().HubScoopAge(), LiftAt))
				: FMath::Lerp(Bas, Hand, Ease(Hurler().HubScoopAge() - LiftAt, CatchAt - LiftAt));
		}
	}
	return Hand;
}

void UHurlBallCarryComponent::SnapBallToHand()
{
	if (Hurler().Sliotar && Hurler().HasSliotar())
	{
		if (Hurler().HubReleasePending() && Hurler().HubStrikeAge() < Hurler().HubStrikeContactAt())
		{
			if (Hurler().StrikeClipTime() <= HurlerMotion::EventTime(Hurler().HubSwingClip(), TEXT("toss_start"), -1.f))
			{
				if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive() && Hurler().MetaHumanRig->GetMetaHumanBody())
				{
					FTransform CarryTx;
					const FVector HandLoc = Hurler().MetaHumanRig->GetBallCarrySocketTransform(CarryTx)
						? CarryTx.GetLocation()
						: SocketWorld(CarrySocket);
					Hurler().HubTossStartLocal() = Hurler().MetaHumanRig->GetMetaHumanBody()->GetComponentTransform().InverseTransformPosition(HandLoc);
				}
				else
				{
					Hurler().HubTossStartLocal() = Hurler().GetMesh()->GetComponentTransform().InverseTransformPosition(SocketWorld(CarrySocket));
				}
			}
		}
		const bool bOffHand = Hurler().HubPopUpStrike() || (SoloAge && *SoloAge >= SoloTiming().Release && *SoloAge < SoloTiming().Catch);
		Hurler().Sliotar->MoveWithCarrier(Hurler(), bOffHand, bSoloBasContact);
		bSoloBasContact = false;
	}
}

EHurlTackleBallState UHurlBallCarryComponent::GetTackleBallState() const
{
	if (!Hurler().HasSliotar())
	{
		return EHurlTackleBallState::Loose;
	}
	// A committed strike (popped off the bas, or the wind-up and toss from the hand) can be hooked or blocked.
	if (Hurler().HubPopUpStrike() || (Hurler().HubReleasePending() && !Hurler().HubHandPassSwing() && HurlerMotion::EventTime(Hurler().HubSwingClip(), TEXT("toss_start"), -1.f) >= 0.f))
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

float UHurlBallCarryComponent::GetTimeToBasContactSec() const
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

void UHurlBallCarryComponent::BeginSoloInput()
{
	bSoloHeld = true;
	bSoloSuppressedUntilRelease = false;
	if (!TrySolo() && Hurler().HasSliotar())
	{
		Hurler().InputBuffer.Queue(EBufferedAction::Solo, GetWorld()->GetTimeSeconds());
	}
}

bool UHurlBallCarryComponent::TrySolo()
{
	if (!Hurler().CanSwing() || Hurler().IsChargingShot() || Hurler().IsChargingThroughBall() || (Hurler().PracticeMode && Hurler().PracticeMode->IsSetPieceTaker(Hurler()))
		|| Hurler().Sliotar->GetState() != ESliotarState::Carried)
	{
		return false;
	}
	const EHurlerClip Pickup = Hurler().HubScoopRun() ? EHurlerClip::ScoopGroundRun : EHurlerClip::ScoopGroundStand;
	if (Hurler().HubScoopAge() < HurlerMotion::EventTime(Pickup, TEXT("catch"), .40f))
	{
		return false;
	}
	const auto* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	if (!Anim || !Anim->HasClip(EHurlerClip::SoloRun) || SoloFaceInGrip.IsNearlyZero())
	{
		Hurler().ShowCue(TEXT("The solo-run animation is unavailable."));
		return false;
	}
	SoloAge = 0.f;
	SoloBalanceSec = 0.f;
	AISoloHoldRemaining = Hurler().IsPlayerControlled() ? 0.f : UHurlAITuning::GetDefault().AISoloHoldDurationSec;
	Hurler().PracticeCue.Reset();
	return true;
}

bool UHurlBallCarryComponent::CanReturnSoloToHand() const
{
	return !Hurler().PracticeMode || Hurler().PracticeMode->GetHandReturnsLeft(Hurler()) != 0;
}

void UHurlBallCarryComponent::NotifyHandReturnsExhausted()
{
	// A return taken only to release the ball (e.g. a hand pass off the solo) needs no warning.
	if (!Hurler().IsPlayerControlled() || Hurler().HubSwing() != ESwing::None || Hurler().HubQueuedSwing() != ESwing::None)
	{
		return;
	}
	Hurler().ShowCue(TEXT("Last hand return used. Hold RB to solo; B or A then plays it off the hurley."));
	const UHurlHandlingTuning& Handling = UHurlHandlingTuning::GetDefault();
	if (APlayerController* PC = Cast<APlayerController>(Hurler().GetController()))
	{
		PC->PlayDynamicForceFeedback(Handling.LastReturnRumbleIntensity, Handling.LastReturnRumbleDurationSec, true, true, true, true);
	}
}

void UHurlBallCarryComponent::AdvanceSolo(float DeltaSeconds)
{
	if (!SoloAge)
	{
		return;
	}
	if (!Hurler().HasSliotar() || (Hurler().PracticeMode && Hurler().PracticeMode->IsPlayStopped()))
	{
		Hurler().LoseSliotar();
		return;
	}
	float& Age = SoloAge.GetValue();
	const auto& Timing = SoloTiming();
	const UHurlHandlingTuning& Handling = UHurlHandlingTuning::GetDefault();
	const bool bCanReturn = CanReturnSoloToHand();
	if (!Hurler().HubPopUpStrike() && Hurler().HubQueuedSwing() != ESwing::None && Age <= Timing.Balance)
	{
		// A hand pass still has to come back to the hand; everything else is played straight off the hurley.
		const bool bCatchForHandPass = Hurler().HubQueuedSwing() == ESwing::Pass && Hurler().HubQueuedPassKind() == EHurlPassKind::Standard
			&& bCanReturn && Hurler().PracticeMode && Hurler().PracticeMode->IsContactDrill()
			&& Hurler().CanHandPassTo(Hurler().HubQueuedPassTarget().IsValid() ? Hurler().HubQueuedPassTarget().Get()
				: Hurler().PracticeMode->FindReceiver(Hurler(), Hurler().HubQueuedShotAim().Get(Hurler().HubDriveDirection())));
		if (Age < Timing.Release)
		{
			// The sliotar never left the hand.
			Hurler().HubStrikeFromSolo() = false;
			ResetSolo();
			return;
		}
		if (!bCatchForHandPass)
		{
			Hurler().StartPopUpStrike();
		}
	}
	if (Hurler().HubPopUpStrike())
	{
		Hurler().HubPopUpElapsed() += DeltaSeconds;
		if (Hurler().HubPopUpElapsed() >= Hurler().HubPopUpLead())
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
	const bool bKeepSoloHeld = !bCanReturn || Hurler().IsChargingShot() || Hurler().IsChargingThroughBall() || (Hurler().HubQueuedSwing() == ESwing::None && (Hurler().IsPlayerControlled()
		? ((bSoloHeld || bSoloInputHeld) && !bSoloSuppressedUntilRelease)
		: (AISoloHoldRemaining > 0.f)));
	if (Age == Timing.Balance && bKeepSoloHeld)
	{
		SoloBalanceSec += DeltaSeconds;
		AISoloHoldRemaining = FMath::Max(0.f, AISoloHoldRemaining - DeltaSeconds);
		SoloRhythm.Advance(DeltaSeconds, static_cast<float>(Planar(Hurler().GetVelocity()).Size()), true);
		if (SoloRhythm.bTapContactThisFrame)
		{
			bSoloBasContact = true;
		}
		return;
	}
	SoloRhythm.Advance(DeltaSeconds, 0.f, false);
	const bool bActionAfterCatch = Hurler().IsChargingShot() || Hurler().IsShotCommitted() || Hurler().HubQueuedSwing() != ESwing::None;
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

void UHurlBallCarryComponent::ResetSolo()
{
	SoloAge.Reset();
	SoloRhythm.Reset();
	if (Hurler().HubActiveSkillEntry() && Hurler().HubActiveSkillEntry()->Category == TEXT("Solo"))
	{
		Hurler().ClearSkillOverlay();
	}
	AISoloHoldRemaining = 0.f;
	SoloBalanceSec = 0.f;
	bSoloHeld = bSoloBasContact = false;
}

void UHurlBallCarryComponent::StepHeldSolo()
{
	// Continuous held-state solo detection (works just like RT sprint: holding RB through a tackle, pickup,
	// catch, or recovery automatically flows onto the bas as soon as possession & stance permit).
	const bool bWantsSolo = (bSoloHeld || bSoloInputHeld) && !bSoloSuppressedUntilRelease;
	if (Hurler().IsPlayerControlled() && bWantsSolo && !SoloAge && Hurler().HasSliotar()
		&& !Hurler().IsChargingShot() && !Hurler().IsChargingThroughBall() && !Hurler().IsShotCommitted() && Hurler().HubSwing() == ESwing::None && Hurler().HubQueuedSwing() == ESwing::None
		&& !Hurler().HubFeintState().IsActive())
	{
		TrySolo();
	}
}
