#include "HurlAIAgentComponent.h"

#include "HurlingPlayer.h"

void UHurlAIAgentComponent::BeginAIReception(EHurlReceptionKind Kind, double NowSec, bool bUnderPressure,
	bool bArrivedInAir, float ArrivalHeightCm, const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning)
{
	AIReception.Reset();
	AIReception.Kind = Kind;
	AIReception.bArrivedInAir = bArrivedInAir;
	AIReception.ArrivalHeightCm = ArrivalHeightCm;
	AIReception.ControlRemainingSec = Tuning.ComputeControlTimeSec(Preset, Kind, bUnderPressure);
	AIReception.DecisionRemainingSec = Kind == EHurlReceptionKind::SetPiece
		? 0.f
		: Tuning.ComputeDecisionTimeSec(Preset, Hurler().GetAIAwareness());
	AIReception.ActionCooldownSec = 0.f;
}

void UHurlAIAgentComponent::TickAIReception(float DeltaSeconds)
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

bool UHurlAIAgentComponent::IsAIReadyToAct() const
{
	return AIReception.bFirstTimeStrikeApproved
		|| (AIReception.ControlRemainingSec <= 0.f && AIReception.DecisionRemainingSec <= 0.f);
}

void UHurlAIAgentComponent::TickAIScan(float DeltaSeconds, double NowSec, const TArray<TObjectPtr<AHurlingPlayer>>& Teammates,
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
	const FVector Forward = Hurler().GetActorForwardVector().GetSafeNormal2D();
	const FVector LookDir = Forward.RotateAngleAxis(static_cast<double>(Tuning.ScanHeadTurnAngleDeg * NextScanSide), FVector::UpVector);
	NextScanSide = -NextScanSide;
	const FVector SelfPos = Hurler().GetActorLocation();
	ScanLookWorldTarget = SelfPos + LookDir * static_cast<double>(Tuning.ScanLookDistanceCm) + FVector(0.0, 0.0, Tuning.ScanLookHeightCm);
	ScanHeadTurnRemainingSec = Tuning.ScanHeadTurnDurationSec;
	const double CosSweep = FMath::Cos(FMath::DegreesToRadians(Tuning.ScanSweepHalfAngleDeg));
	const double MaxRangeSq = FMath::Square(static_cast<double>(Tuning.ScanMaxRangeCm));
	for (const AHurlingPlayer* Mate : Teammates)
	{
		if (!IsValid(Mate) || Mate == &Hurler())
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

void UHurlAIAgentComponent::RecordScannedTeammate(const AHurlingPlayer* Teammate, double NowSec)
{
	if (!IsValid(Teammate) || Teammate == &Hurler())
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

void UHurlAIAgentComponent::HearCall(const AHurlingPlayer& Caller, double NowSec, float HeadTurnSec, float LookHeightCm)
{
	RecordScannedTeammate(&Caller, NowSec);
	ScanLookWorldTarget = Caller.GetActorLocation() + FVector(0.0, 0.0, static_cast<double>(LookHeightCm));
	ScanHeadTurnRemainingSec = FMath::Max(ScanHeadTurnRemainingSec, HeadTurnSec);
}

void UHurlAIAgentComponent::ClearAIScanMemory()
{
	ScannedTeammates.Reset();
	ScanHeadTurnRemainingSec = 0.f;
	ScanCooldownSec = 0.f;
	ScanLookWorldTarget = FVector::ZeroVector;
}

bool UHurlAIAgentComponent::HasRecentlyScanned(const AHurlingPlayer* Teammate, double NowSec, float MemorySec) const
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

bool UHurlAIAgentComponent::TickAITackle(const AHurlingPlayer& Carrier, float DeltaSeconds, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng)
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FVector Offset = Hurler().GetActorLocation() - Carrier.GetActorLocation();
	const float Distance = static_cast<float>(Offset.Size2D());
	// A marker tracking the carrier closely settles into his jockey, as LT does for the human, but only at the jockey's pace:
	// a chaser running in at full tilt is not set.
	Hurler().HubJockeyHeldSec() = Distance <= UHurlAITuning::GetDefault().AIDefenderJockeyDistCm && Planar(Hurler().GetVelocity()).Size() <= Tackle.JockeyMaxSpeedCmS
		? Hurler().HubJockeyHeldSec() + DeltaSeconds : 0.f;
	if (AITackleCooldown > 0.f || Hurler().RecoveryTime > 0.f || Hurler().HubContact() != HurlingPractice::EContact::None || !Carrier.HasSliotar())
	{
		AIPlannedTackle = EHurlTackleKind::None;
		AIEngagedSec = 0.f;
		return false;
	}
	FHurlAITackleInput In;
	In.BallState = Carrier.GetTackleBallState();
	In.DistanceCm = Distance;
	In.ApproachAngleDeg = HurlTackle::ApproachAngleDeg(Carrier.GetActorForwardVector(), Offset);
	In.ClosingSpeedCmS = static_cast<float>(FVector::DotProduct(Planar(Hurler().GetVelocity()), -Offset.GetSafeNormal2D()));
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
	if (Hurler().StartContact(Kind == EHurlTackleKind::Shoulder ? HurlingPractice::EContact::Shoulder : HurlingPractice::EContact::Poke))
	{
		AITackleCooldown = Preset.TackleCooldownSec;
		AIEngagedSec = 0.f;
		return true;
	}
	return false;
}

void UHurlAIAgentComponent::ResetAITackle()
{
	AIPlannedTackle = EHurlTackleKind::None;
	AIPlannedTackleIn = 0.f;
	AIEngagedSec = 0.f;
	if (!Hurler().IsPlayerControlled())
	{
		Hurler().HubJockeyHeldSec() = 0.f;
	}
}

void UHurlAIAgentComponent::GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds, bool bWantsSprint)
{
	Hurler().GuideTo(Destination, Pace, bGuard, DeltaSeconds, bWantsSprint);
	LastMovementIntent = {EHurlAIIntent::GuideTo, Destination, {}, Pace, 0.f, bGuard, bWantsSprint, false, true, GFrameCounter};
	++MovementIntentCount;
}

bool UHurlAIAgentComponent::TryAIShot(const FVector& Direction, float Power, bool bGoal)
{
	const bool bAccepted = Hurler().TryAIShot(Direction, Power, bGoal);
	LastActionIntent = {EHurlAIIntent::TryAIShot, Direction, {}, 0.f, Power, false, false, bGoal, bAccepted, GFrameCounter};
	++ActionIntentCount;
	return bAccepted;
}

bool UHurlAIAgentComponent::TryAIPass(const FVector& Direction)
{
	const bool bAccepted = Hurler().TryAIPass(Direction);
	LastActionIntent = {EHurlAIIntent::TryAIPass, Direction, {}, 0.f, 0.f, false, false, false, bAccepted, GFrameCounter};
	++ActionIntentCount;
	return bAccepted;
}

bool UHurlAIAgentComponent::TryAIPassTo(AHurlingPlayer& Target)
{
	const bool bAccepted = Hurler().TryAIPassTo(Target);
	LastActionIntent = {EHurlAIIntent::TryAIPassTo, FVector::ZeroVector, &Target, 0.f, 0.f, false, false, false, bAccepted, GFrameCounter};
	++ActionIntentCount;
	return bAccepted;
}

void UHurlAIAgentComponent::ClearToward(const FVector& Destination)
{
	Hurler().ClearToward(Destination);
	LastActionIntent = {EHurlAIIntent::ClearToward, Destination, {}, 0.f, 0.f, false, false, false, true, GFrameCounter};
	++ActionIntentCount;
}

bool UHurlAIAgentComponent::TrySolo()
{
	const bool bAccepted = Hurler().TrySolo();
	LastActionIntent = {EHurlAIIntent::TrySolo, FVector::ZeroVector, {}, 0.f, 0.f, false, false, false, bAccepted, GFrameCounter};
	++ActionIntentCount;
	return bAccepted;
}

void UHurlAIAgentComponent::CancelShotCharge()
{
	Hurler().CancelShotCharge();
	LastActionIntent = {EHurlAIIntent::CancelShotCharge, FVector::ZeroVector, {}, 0.f, 0.f, false, false, false, true, GFrameCounter};
	++ActionIntentCount;
}
