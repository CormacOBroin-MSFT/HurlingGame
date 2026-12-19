#include "HurlTackleComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlPlaytestSim.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"

const AHurlingPlayer* UHurlTackleComponent::GetContactTarget() const
{
	return ContactTarget.Get();
}

void UHurlTackleComponent::ReceiveContact(const FVector& VelocityDelta, float Recovery)
{
	const float BalanceInv = 1.f / FMath::Max(Hurler().GetAthleteProfile().BalanceScale, 0.75f);
	Hurler().RecoveryTime = FMath::Max(Hurler().RecoveryTime, Recovery * BalanceInv);
	Hurler().StopStrikeTravel();
	Hurler().HubStrikeTravelEndAt() = 0.f;
	Hurler().GetCharacterMovement()->AddImpulse(VelocityDelta * BalanceInv, true);
	const FVector Local = Hurler().GetActorQuat().UnrotateVector(Planar(VelocityDelta));
	Hurler().HubHitAge() = 0.f;
	Hurler().HubHitSide() = FMath::Abs(Local.Y) > FMath::Abs(Local.X) ? 1.f : 0.f;
}

bool UHurlTackleComponent::StartContact(HurlingPractice::EContact Action)
{
	if (!Hurler().PracticeMode || !Hurler().PracticeMode->IsContactDrill() || Hurler().PracticeMode->IsPlayStopped() || Contact != HurlingPractice::EContact::None
		|| Hurler().RecoveryTime > 0.f || Hurler().HubSwing() != ESwing::None || Hurler().HubSoloAge() || Hurler().IsChargingShot() || Hurler().HubQueuedSwing() != ESwing::None
		|| Hurler().PracticeMode->GetReadySetPiece() != HurlingMatch::ERestart::None)
	{
		return false;
	}
	// The stance is latched at the press: the tackle action itself breaks the jockey.
	bContactFromJockey = IsJockeySet();
	Contact = Action;
	ContactAge = 0.f;
	ContactMomentum = Planar(Hurler().GetVelocity());
	bContactPending = true;
	ContactClip = ContactMomentum.SizeSquared() > FMath::Square(static_cast<double>(UHurlTackleTuning::GetDefault().ChargeMinSpeedCmS))
		? EHurlerClip::ShoulderCharge : EHurlerClip::Nudge;
	// A press at a rival carrier in reach is a tackle attempt, whatever he has done with the sliotar by the time it lands.
	ContactTarget.Reset();
	ContactTackleKind = EHurlTackleKind::None;
	if (const AHurlingPlayer* Carrier = Hurler().Sliotar ? Hurler().Sliotar->GetCarrier() : nullptr; Carrier && Carrier->IsHome() != Hurler().IsHome())
	{
		const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
		const FVector Offset = Carrier->GetActorLocation() - Hurler().GetActorLocation();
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
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
		if (Anim && !Anim->CanPlay(ContactClip))
		{
			ContactClip = EHurlerClip::PokeTackle;
		}
	}
	return true;
}

float UHurlTackleComponent::GetTackleTimingErrorSec(EHurlTackleKind Kind) const
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	switch (Kind)
	{
	case EHurlTackleKind::Flick:
	{
		if (!Hurler().HubSoloAge())
		{
			return 0.f;
		}
		const auto& Timing = SoloTiming();
		const float Age = *Hurler().HubSoloAge();
		if (Age < Timing.Balance)
		{
			return Age - Timing.Balance;
		}
		if (Age > Timing.Balance)
		{
			// On its way back to the hand: the flick is late.
			return Age - Timing.Balance;
		}
		if (Hurler().HubSoloRhythm().bActive && Hurler().HubSoloRhythm().CurrentCadenceHz > UE_KINDA_SMALL_NUMBER)
		{
			// Best when the bouncing sliotar sits on the bas: early before the bounce lands, late after it leaves.
			return Hurler().HubSoloRhythm().Phase <= .5f ? Hurler().HubSoloRhythm().Phase / Hurler().HubSoloRhythm().CurrentCadenceHz
				: (Hurler().HubSoloRhythm().Phase - 1.f) / Hurler().HubSoloRhythm().CurrentCadenceHz;
		}
		return 0.f;
	}
	case EHurlTackleKind::Hook:
	case EHurlTackleKind::Block:
	{
		const float ToContact = Hurler().GetStrikeTimeToContactSec();
		return ToContact < 0.f ? Tackle.IdealWindowSec + Tackle.TimingFalloffSec : Tackle.GetIdealLeadSec(Kind) - ToContact;
	}
	default:
		return 0.f;
	}
}

EHurlTackleKind UHurlTackleComponent::PreviewStickTackle(const AHurlingPlayer*& OutTarget, bool& bOutInReach) const
{
	OutTarget = nullptr;
	bOutInReach = false;
	const AHurlingPlayer* Carrier = Hurler().Sliotar ? Hurler().Sliotar->GetCarrier() : nullptr;
	if (!Carrier || Carrier == &Hurler() || Carrier->IsHome() == Hurler().IsHome())
	{
		return EHurlTackleKind::None;
	}
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FVector Offset = Hurler().GetActorLocation() - Carrier->GetActorLocation();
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

bool UHurlTackleComponent::IsJockeying() const
{
	return bJockeyInput && Hurler().IsPlayerControlled() && !Hurler().HasSliotar() && Hurler().RecoveryTime <= 0.f && Contact == HurlingPractice::EContact::None
		&& Hurler().HubSwing() == ESwing::None && !Hurler().HubSoloAge();
}

bool UHurlTackleComponent::IsJockeySet() const
{
	return JockeyHeldSec >= UHurlTackleTuning::GetDefault().JockeySetSec;
}

void UHurlTackleComponent::PlayTackleClip(EHurlerClip Clip)
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	if (Contact != HurlingPractice::EContact::None)
	{
		if (Anim && Anim->CanPlay(Clip))
		{
			ContactClip = Clip;
		}
	}
	else
	{
		Hurler().PlayReaction(Clip);
	}
}

bool UHurlTackleComponent::TickJostleWith(AHurlingPlayer& Defender, float DeltaSeconds)
{
	if (!Hurler().HasSliotar() || (Hurler().PracticeMode && Hurler().PracticeMode->IsPlayStopped()))
	{
		return false;
	}
	bJostledThisTick = true;
	const FHurlingJostleOutput Out = JostleState.UpdateJostle(
		DeltaSeconds,
		Hurler().GetActorLocation(), Hurler().GetVelocity(), Hurler().GetActorForwardVector(),
		Defender.GetActorLocation(), Defender.GetVelocity(),
		Hurler().GetAthleteProfile().BalanceScale, Defender.GetAthleteProfile().BalanceScale,
		true);
	if (!Out.bEngaged)
	{
		if (Hurler().HubActiveSkillEntry() && Hurler().HubActiveSkillEntry()->Category == TEXT("Jostle"))
		{
			Hurler().ClearSkillOverlay();
		}
		return false;
	}
	Hurler().GetCharacterMovement()->AddImpulse(Out.CarrierLateralImpulse * DeltaSeconds * 12.f, true);
	Defender.GetCharacterMovement()->AddImpulse(Out.DefenderLateralImpulse * DeltaSeconds * 12.f, true);
	if (Hurler().HubSwing() == ESwing::None && !Hurler().HubSoloAge() && !Hurler().HubFeintState().IsActive()
		&& (!Hurler().HubActiveSkillEntry() || Hurler().HubActiveSkillEntry()->Category != TEXT("Jostle")))
	{
		FHurlingSkillQuery Query;
		Query.Category = TEXT("Jostle");
		Query.RelativeAngleDeg = Out.JostleSide < 0 ? -70.f : 70.f;
		if (const FHurlingSkillEntry* JostleSkill = FHurlingSkillLibrary::Get().ChooseSkill(Query))
		{
			Hurler().StartSkillOverlay(JostleSkill, 0.25f, true);
		}
	}
	if (Out.bDispossessed && Hurler().Sliotar)
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			++Stats->JostleSpills;
		}
		ReceiveContact(Out.CarrierLateralImpulse * 1.4f, FMath::Max(Out.StaggerDuration, 0.55f));
		Hurler().Sliotar->MarkTouch(Defender);
		const FVector SpillDir = (Defender.GetActorForwardVector() + Out.CarrierLateralImpulse.GetSafeNormal2D()).GetSafeNormal2D();
		Hurler().Sliotar->KnockLoose(Hurler().Sliotar->GetActorLocation(), SpillDir * 440.0 + FVector(0.0, 0.0, 125.0), &Defender);
		Defender.HubAITackleCooldown() = FMath::Max(Defender.HubAITackleCooldown(), 1.0f);
		Hurler().ShowCue(TEXT("Dispossessed in shoulder battle!"));
		return true;
	}
	return false;
}

void UHurlTackleComponent::GroundFlick()
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FVector Along = (Hurler().HubDriveDirection().IsNearlyZero() ? Hurler().GetActorForwardVector() : Hurler().HubDriveDirection()).GetSafeNormal2D();
	const FVector At = Hurler().Sliotar->GetActorLocation();
	Hurler().Sliotar->MarkTouch(Hurler());
	Hurler().Sliotar->KnockLoose(At, Along * Tackle.GroundFlickBallVelocity.X + FVector(0.0, 0.0, Tackle.GroundFlickBallVelocity.Z), &Hurler());
	Hurler().PlayReaction(EHurlerClip::PokeTackle);
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		Audio->PlayTackleFeedback(EHurlTackleOutcome::Won, true, true, At);
	}
	Hurler().ShowCue(TEXT("Ground flick!"));
}

void UHurlTackleComponent::Shoulder()
{
	if (!StartContact(HurlingPractice::EContact::Shoulder))
	{
		Hurler().InputBuffer.Queue(EBufferedAction::Shoulder, GetWorld()->GetTimeSeconds());
	}
}

void UHurlTackleComponent::StepJostleDecay(float DeltaSeconds)
{
	if (!bJostledThisTick)
	{
		JostleState.BalanceStrain = FMath::Max(0.f, JostleState.BalanceStrain - DeltaSeconds * 0.65f);
		JostleState.bEngaged = false;
		JostleState.ActiveSide = 0;
		if (Hurler().HubActiveSkillEntry() && Hurler().HubActiveSkillEntry()->Category == TEXT("Jostle"))
		{
			Hurler().ClearSkillOverlay();
		}
	}
	bJostledThisTick = false;
}

void UHurlTackleComponent::StepJockey(float DeltaSeconds)
{
	if (Hurler().IsPlayerControlled())
	{
		JockeyHeldSec = IsJockeying() ? JockeyHeldSec + DeltaSeconds : 0.f;
	}
}

void UHurlTackleComponent::StepContact(float DeltaSeconds)
{
	if (Contact != HurlingPractice::EContact::None)
	{
		const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
		ContactAge += DeltaSeconds;
		if (bContactPending && ContactAge >= Tackle.ContactDelaySec)
		{
			bContactPending = false;
			if (Hurler().RecoveryTime <= 0.f)
			{
				Hurler().PracticeMode->ResolveContact(Hurler(), Contact, ContactMomentum);
			}
			ContactTarget.Reset();
		}
		if (ContactAge >= Tackle.ActionSec)
		{
			Contact = HurlingPractice::EContact::None;
		}
	}
}
