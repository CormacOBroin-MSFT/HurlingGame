#include "SliotarStateComponent.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeMode.h"

USliotarStateComponent::USliotarStateComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	bAutoActivate = true;
}

const TCHAR* USliotarStateComponent::GetBallStateName(ESliotarAuthState InState)
{
	switch (InState)
	{
	case ESliotarAuthState::DeadBall:  return TEXT("DeadBall");
	case ESliotarAuthState::InHand:    return TEXT("InHand");
	case ESliotarAuthState::OnHurley:  return TEXT("OnHurley");
	case ESliotarAuthState::InFlight:  return TEXT("InFlight");
	case ESliotarAuthState::Loose:     return TEXT("Loose");
	case ESliotarAuthState::Contested: return TEXT("Contested");
	case ESliotarAuthState::Scored:    return TEXT("Scored");
	default:                           return TEXT("Unknown");
	}
}

void USliotarStateComponent::RecordEvent(const TCHAR* EventName, const FString& Detail)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	FSliotarEventRecord Rec;
	Rec.TimestampSec = Now;
	Rec.Name = EventName;
	Rec.Detail = Detail;
	RecentEvents.Add(MoveTemp(Rec));
	while (RecentEvents.Num() > MaxEventHistory)
	{
		RecentEvents.RemoveAt(0, EAllowShrinking::No);
	}
}

void USliotarStateComponent::RunFlightPrediction(const FVector& Origin, const FVector& Velocity, double PreferredAttackEnd)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	const double WindTime = Mode ? Mode->GetBallWindTime() : Now;
	FSliotarPredictorParams Params;
	Params.StepSeconds = 1.0 / 120.0;
	Params.HorizonSeconds = 4.0;
	Params.GravityZ = GetWorld() ? static_cast<double>(GetWorld()->GetGravityZ()) : -980.0;
	Params.QuadraticDragCm = FSliotarPredictor::DefaultQuadraticDragCm;
	Params.LinearDamping = 0.015;
	Params.WindAcceleration = HurlingPractice::WindAccelerationAt(WindTime);
	Params.PreferredAttackEnd = PreferredAttackEnd;

	ActivePredictionParams = Params;
	ActivePrediction = FSliotarPredictor::Simulate(Origin, Velocity, Now, Params);
	if (ActivePrediction.bCrossesEndLine
		&& (ActivePrediction.Outcome == ESliotarPredictedOutcome::GoalCandidate
			|| ActivePrediction.Outcome == ESliotarPredictedOutcome::PointCandidate
			|| ActivePrediction.Outcome == ESliotarPredictedOutcome::Wide))
	{
		RecordEvent(TEXT("OnShotDetected"),
			FString::Printf(TEXT("%s (%.2fs)"), FSliotarPredictor::GetOutcomeName(ActivePrediction.Outcome), ActivePrediction.TimeToEndLine));
		OnShotDetected.Broadcast(ActivePrediction.Outcome, ActivePrediction);
	}
}

void USliotarStateComponent::ResetState()
{
	BallState = ESliotarAuthState::Loose;
	OwnerPlayer.Reset();
	LastTouchPlayer.Reset();
	IntendedTarget.Reset();
	ActiveRestartType = HurlingMatch::ERestart::None;
	bCurrentFlightIsPuckOut = false;
	bCurrentFlightIsHandPass = false;
	bLastGainWasCleanCatch = false;
	LastStateChangeTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	ActivePrediction.Reset();
	ActivePredictionParams = FSliotarPredictorParams();
	InterpolatedPosition = FVector::ZeroVector;
	CachedVelocity = FVector::ZeroVector;
	ContestedClusterCentroid = FVector::ZeroVector;
	ContestedPlayerCount = 0;
	RecentEvents.Reset();
}

void USliotarStateComponent::NotifyWhistle(HurlingMatch::ERestart RestartType, const FVector& Spot, bool bHomeRestarts)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	ActiveRestartType = RestartType;
	if (RestartType != HurlingMatch::ERestart::None)
	{
		BallState = ESliotarAuthState::DeadBall;
		LastStateChangeTime = Now;
	}
	bCurrentFlightIsPuckOut = false;
	bCurrentFlightIsHandPass = false;
	IntendedTarget.Reset();
	ActivePrediction.Reset();

	RecordEvent(TEXT("OnWhistle"),
		FString::Printf(TEXT("restart=%d %s"), static_cast<int32>(RestartType), bHomeRestarts ? TEXT("Home") : TEXT("Away")));
	OnWhistle.Broadcast(RestartType, Spot, bHomeRestarts);
}

void USliotarStateComponent::NotifyDeadBall(HurlingMatch::ERestart RestartType, const FVector& Spot, bool bHomeRestarts, AHurlingPlayer* Taker)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	AHurlingPlayer* OldOwner = OwnerPlayer.Get();
	OwnerPlayer = Taker;
	if (Taker)
	{
		LastTouchPlayer = Taker;
	}
	ActiveRestartType = RestartType;
	BallState = ESliotarAuthState::DeadBall;
	LastStateChangeTime = Now;
	InterpolatedPosition = Spot;
	CachedVelocity = FVector::ZeroVector;
	ActivePrediction.Reset();
	IntendedTarget.Reset();
	bCurrentFlightIsPuckOut = false;
	bCurrentFlightIsHandPass = false;

	if (OldOwner != Taker)
	{
		OnPossessionChange.Broadcast(OldOwner, Taker);
	}
}

void USliotarStateComponent::NotifyPossessionGained(AHurlingPlayer* NewOwner, bool bWasInAirCatch)
{
	if (!NewOwner)
	{
		return;
	}
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	AHurlingPlayer* OldOwner = OwnerPlayer.Get();
	const bool bWasDeadBall = (BallState == ESliotarAuthState::DeadBall && ActiveRestartType != HurlingMatch::ERestart::None);

	OwnerPlayer = NewOwner;
	LastTouchPlayer = NewOwner;
	bLastGainWasCleanCatch = bWasInAirCatch;
	IntendedTarget.Reset();
	bCurrentFlightIsPuckOut = false;
	bCurrentFlightIsHandPass = false;
	ActivePrediction.Reset();

	if (!bWasDeadBall)
	{
		BallState = ESliotarAuthState::InHand;
		LastStateChangeTime = Now;
	}

	if (bWasInAirCatch)
	{
		RecordEvent(TEXT("OnCatch"), FString::Printf(TEXT("#%d"), NewOwner->GetShirtNumber()));
		OnCatch.Broadcast(NewOwner);
	}
	else if (!bWasDeadBall)
	{
		RecordEvent(TEXT("OnPickup"), FString::Printf(TEXT("#%d"), NewOwner->GetShirtNumber()));
		OnPickup.Broadcast(NewOwner);
	}

	if (OldOwner != NewOwner)
	{
		RecordEvent(TEXT("OnPossessionChange"),
			FString::Printf(TEXT("#%d -> #%d"), OldOwner ? OldOwner->GetShirtNumber() : 0, NewOwner->GetShirtNumber()));
		OnPossessionChange.Broadcast(OldOwner, NewOwner);
	}
}

void USliotarStateComponent::NotifySoloState(AHurlingPlayer* Carrier, bool bOnHurley)
{
	if (!Carrier || BallState == ESliotarAuthState::DeadBall || BallState == ESliotarAuthState::Scored)
	{
		return;
	}
	OwnerPlayer = Carrier;
	const ESliotarAuthState Desired = bOnHurley ? ESliotarAuthState::OnHurley : ESliotarAuthState::InHand;
	if (BallState != Desired)
	{
		BallState = Desired;
		LastStateChangeTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	}
}

void USliotarStateComponent::NotifyWindup(AHurlingPlayer* Striker, AHurlingPlayer* InIntendedTarget, bool bGoalAttempt)
{
	IntendedTarget = InIntendedTarget;
	RecordEvent(TEXT("OnWindup"),
		FString::Printf(TEXT("#%d %s"), Striker ? Striker->GetShirtNumber() : 0, bGoalAttempt ? TEXT("GOAL") : TEXT("PLAY")));
	OnWindup.Broadcast(Striker, InIntendedTarget, bGoalAttempt);
}

void USliotarStateComponent::NotifyStrike(
	AHurlingPlayer* Striker,
	AHurlingPlayer* InIntendedTarget,
	const FVector& Origin,
	const FVector& Velocity,
	bool bIsPuckOut,
	bool bIsHandPass)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	AHurlingPlayer* OldOwner = OwnerPlayer.Get();
	OwnerPlayer.Reset();
	if (Striker)
	{
		LastTouchPlayer = Striker;
	}
	IntendedTarget = InIntendedTarget;
	ActiveRestartType = HurlingMatch::ERestart::None;
	BallState = ESliotarAuthState::InFlight;
	LastStateChangeTime = Now;
	bCurrentFlightIsPuckOut = bIsPuckOut;
	bCurrentFlightIsHandPass = bIsHandPass;
	InterpolatedPosition = Origin;
	CachedVelocity = Velocity;

	// Check both end lines so leftward & rightward strikes in both match and practice always classify the true target posts.
	RunFlightPrediction(Origin, Velocity, 0.0);

	RecordEvent(TEXT("OnStrike"),
		FString::Printf(TEXT("#%d %.1fm/s %s"),
			Striker ? Striker->GetShirtNumber() : 0,
			Velocity.Size() / 100.0,
			bIsPuckOut ? TEXT("PUCKOUT") : bIsHandPass ? TEXT("HANDPASS") : TEXT("STRIKE")));

	OnStrike.Broadcast(Striker, InIntendedTarget, Velocity);
	if (OldOwner)
	{
		OnPossessionChange.Broadcast(OldOwner, nullptr);
	}
}

void USliotarStateComponent::NotifyDeflect(AActor* DeflectedBy, const FVector& Origin, const FVector& NewVelocity)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	if (AHurlingPlayer* Player = Cast<AHurlingPlayer>(DeflectedBy))
	{
		LastTouchPlayer = Player;
	}
	OwnerPlayer.Reset();
	IntendedTarget.Reset();
	bCurrentFlightIsPuckOut = false;
	bCurrentFlightIsHandPass = false;
	BallState = ESliotarAuthState::InFlight;
	LastStateChangeTime = Now;
	InterpolatedPosition = Origin;
	CachedVelocity = NewVelocity;

	// Recompute predictor on contact only (spec: "Recompute on any contact. Never mid-flight on a timer").
	RunFlightPrediction(Origin, NewVelocity, 0.0);

	RecordEvent(TEXT("OnDeflect"),
		FString::Printf(TEXT("by=%s %.1fm/s"), DeflectedBy ? *DeflectedBy->GetName() : TEXT("Obj"), NewVelocity.Size() / 100.0));
	OnDeflect.Broadcast(DeflectedBy, NewVelocity);
}

void USliotarStateComponent::NotifyLoose(const FVector& Origin, AHurlingPlayer* LastTouchedBy)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	AHurlingPlayer* OldOwner = OwnerPlayer.Get();
	OwnerPlayer.Reset();
	if (LastTouchedBy)
	{
		LastTouchPlayer = LastTouchedBy;
	}
	IntendedTarget.Reset();
	bCurrentFlightIsPuckOut = false;
	bCurrentFlightIsHandPass = false;
	if (BallState != ESliotarAuthState::DeadBall && BallState != ESliotarAuthState::Scored)
	{
		BallState = ESliotarAuthState::Loose;
		LastStateChangeTime = Now;
	}
	InterpolatedPosition = Origin;
	ActivePrediction.Reset();
	EvaluateContestedCluster(Origin);

	if (OldOwner)
	{
		OnPossessionChange.Broadcast(OldOwner, nullptr);
	}
}

void USliotarStateComponent::NotifyScore(bool bGoal, double ScoringEnd)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	BallState = ESliotarAuthState::Scored;
	LastStateChangeTime = Now;
	OwnerPlayer.Reset();
	IntendedTarget.Reset();

	RecordEvent(TEXT("OnScore"), bGoal ? TEXT("GOAL") : TEXT("POINT"));
	OnScore.Broadcast(bGoal, ScoringEnd);
}

void USliotarStateComponent::NotifyWide(double End)
{
	RecordEvent(TEXT("OnWide"), End > 0.0 ? TEXT("Right End") : TEXT("Left End"));
	OnWide.Broadcast(End);
}

void USliotarStateComponent::EvaluateContestedCluster(const FVector& BallPos)
{
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		ContestedPlayerCount = 0;
		ContestedClusterCentroid = BallPos;
		return;
	}

	int32 HomeNear = 0;
	int32 AwayNear = 0;
	FVector Sum = FVector::ZeroVector;
	const double MaxDistSq = FMath::Square(ContestedRadiusCm);

	for (TActorIterator<AHurlingPlayer> It(WorldObj); It; ++It)
	{
		const AHurlingPlayer* P = *It;
		if (!IsValid(P))
		{
			continue;
		}
		const FVector Loc = P->GetActorLocation();
		if (FVector::DistSquared2D(Loc, BallPos) <= MaxDistSq)
		{
			Sum += Loc;
			if (P->IsHome())
			{
				++HomeNear;
			}
			else
			{
				++AwayNear;
			}
		}
	}

	ContestedPlayerCount = HomeNear + AwayNear;
	ContestedClusterCentroid = ContestedPlayerCount > 0 ? (Sum / static_cast<double>(ContestedPlayerCount)) : BallPos;

	if (BallState == ESliotarAuthState::Loose || BallState == ESliotarAuthState::Contested)
	{
		// Spec: Contested = Ball within 2 m of two or more players from both teams.
		const bool bIsContested = (HomeNear >= 1 && AwayNear >= 1 && ContestedPlayerCount >= 2);
		const ESliotarAuthState Desired = bIsContested ? ESliotarAuthState::Contested : ESliotarAuthState::Loose;
		if (Desired != BallState)
		{
			BallState = Desired;
			LastStateChangeTime = WorldObj->GetTimeSeconds();
		}
	}
}

void USliotarStateComponent::UpdatePostPhysicsState(const FVector& CurrentWorldPos, const FVector& CurrentWorldVel, float DeltaSeconds)
{
	(void)DeltaSeconds;
	InterpolatedPosition = CurrentWorldPos;
	CachedVelocity = CurrentWorldVel;

	if (BallState == ESliotarAuthState::Loose || BallState == ESliotarAuthState::Contested)
	{
		EvaluateContestedCluster(CurrentWorldPos);
	}
	else if (BallState == ESliotarAuthState::InFlight && ActivePrediction.bValid)
	{
		// Also compute cluster near landing zone for aerial contest detection on arrival.
		EvaluateContestedCluster(ActivePrediction.GetPrimaryLandingPoint());
	}
	else
	{
		ContestedPlayerCount = 0;
		ContestedClusterCentroid = CurrentWorldPos;
	}
}
