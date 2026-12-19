#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "HurlingMatch.h"
#include "SliotarPredictor.h"
#include "SliotarStateComponent.generated.h"

class AHurlingPlayer;

/**
 * Layer 1 authoritative sliotar state enum (Hurling camera and ball-tracking spec).
 * The sliotar has exactly one state at a time; the camera never infers state from physics velocity.
 * AHurlingSliotar keeps its own gameplay ESliotarState; the mapping between the two is documented in HurlingSliotar.h.
 */
UENUM(BlueprintType)
enum class ESliotarAuthState : uint8
{
	DeadBall  UMETA(DisplayName = "Dead Ball"),
	InHand    UMETA(DisplayName = "In Hand"),
	OnHurley  UMETA(DisplayName = "On Hurley"),
	InFlight  UMETA(DisplayName = "In Flight"),
	Loose     UMETA(DisplayName = "Loose"),
	Contested UMETA(DisplayName = "Contested"),
	Scored    UMETA(DisplayName = "Scored"),
};

/** Single timestamped entry in the camera debug event ticker. */
struct FSliotarEventRecord
{
	double TimestampSec = 0.0;
	FString Name;
	FString Detail;
};

DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnSliotarWindup, AHurlingPlayer* /*Striker*/, AHurlingPlayer* /*IntendedTarget*/, bool /*bGoalAttempt*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnSliotarStrike, AHurlingPlayer* /*Striker*/, AHurlingPlayer* /*IntendedTarget*/, FVector /*Velocity*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnSliotarCatch, AHurlingPlayer* /*Catcher*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnSliotarPickup, AHurlingPlayer* /*Picker*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnSliotarDeflect, AActor* /*DeflectedBy*/, FVector /*NewVelocity*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnSliotarPossessionChange, AHurlingPlayer* /*OldOwner*/, AHurlingPlayer* /*NewOwner*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnSliotarShotDetected, ESliotarPredictedOutcome /*Outcome*/, const FSliotarFlightPrediction& /*Prediction*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnSliotarScore, bool /*bGoal*/, double /*ScoringEnd*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnSliotarWide, double /*End*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnSliotarWhistle, HurlingMatch::ERestart /*RestartType*/, FVector /*Spot*/, bool /*bHomeRestarts*/);

/**
 * Layer 1: Authoritative ball state, owner, last touch, flight prediction, and event broadcaster.
 * Attached to AHurlingSliotar; camera systems subscribe strictly to these events and read this component.
 */
UCLASS(ClassGroup = (Hurling), meta = (BlueprintSpawnableComponent))
class HURLINGGAME_API USliotarStateComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	static constexpr double ContestedRadiusCm = 200.0; // Spec: within 2 m of 2+ players from both teams.
	static constexpr int32 MaxEventHistory = 10;

	USliotarStateComponent();

	// ---- Event Delegates (Spec: "Events, not polling") ----
	FOnSliotarWindup OnWindup;
	FOnSliotarStrike OnStrike;
	FOnSliotarCatch OnCatch;
	FOnSliotarPickup OnPickup;
	FOnSliotarDeflect OnDeflect;
	FOnSliotarPossessionChange OnPossessionChange;
	FOnSliotarShotDetected OnShotDetected;
	FOnSliotarScore OnScore;
	FOnSliotarWide OnWide;
	FOnSliotarWhistle OnWhistle;

	// ---- Authoritative State Transitions (called by gameplay / ball actor / match rules) ----
	void NotifyDeadBall(HurlingMatch::ERestart RestartType, const FVector& Spot, bool bHomeRestarts, AHurlingPlayer* Taker = nullptr);
	void NotifyWhistle(HurlingMatch::ERestart RestartType, const FVector& Spot, bool bHomeRestarts);
	void NotifyPossessionGained(AHurlingPlayer* NewOwner, bool bWasInAirCatch);
	void NotifySoloState(AHurlingPlayer* Carrier, bool bOnHurley);
	void NotifyWindup(AHurlingPlayer* Striker, AHurlingPlayer* InIntendedTarget, bool bGoalAttempt);
	void NotifyStrike(AHurlingPlayer* Striker, AHurlingPlayer* InIntendedTarget, const FVector& Origin, const FVector& Velocity, bool bIsPuckOut, bool bIsHandPass);
	void NotifyDeflect(AActor* DeflectedBy, const FVector& Origin, const FVector& NewVelocity);
	void NotifyLoose(const FVector& Origin, AHurlingPlayer* LastTouchedBy = nullptr);
	void NotifyScore(bool bGoal, double ScoringEnd);
	void NotifyWide(double End);
	void ResetState();

	/** Updates Contested/Loose classification and rendered/interpolated position after physics. */
	void UpdatePostPhysicsState(const FVector& CurrentWorldPos, const FVector& CurrentWorldVel, float DeltaSeconds);

	// ---- Read-Only Queries (used by Camera Director, Framer, HUD, Tests) ----
	ESliotarAuthState GetBallState() const { return BallState; }
	AHurlingPlayer* GetOwnerPlayer() const { return OwnerPlayer.Get(); }
	AHurlingPlayer* GetLastTouchPlayer() const { return LastTouchPlayer.Get(); }
	AHurlingPlayer* GetIntendedTarget() const { return IntendedTarget.Get(); }
	HurlingMatch::ERestart GetActiveRestartType() const { return ActiveRestartType; }
	bool IsCurrentFlightPuckOut() const { return bCurrentFlightIsPuckOut; }
	bool IsCurrentFlightHandPass() const { return bCurrentFlightIsHandPass; }
	bool IsLastGainCleanCatch() const { return bLastGainWasCleanCatch; }

	const FSliotarFlightPrediction& GetPrediction() const { return ActivePrediction; }
	/** The predictor settings (the match's wind and gravity at the strike) the current prediction was simulated with. */
	const FSliotarPredictorParams& GetPredictionParams() const { return ActivePredictionParams; }
	const FVector& GetInterpolatedPosition() const { return InterpolatedPosition; }
	const FVector& GetCachedVelocity() const { return CachedVelocity; }
	const FVector& GetContestedClusterCentroid() const { return ContestedClusterCentroid; }
	int32 GetContestedPlayerCount() const { return ContestedPlayerCount; }
	double GetLastStateChangeTime() const { return LastStateChangeTime; }

	const TArray<FSliotarEventRecord>& GetRecentEvents() const { return RecentEvents; }
	static const TCHAR* GetBallStateName(ESliotarAuthState InState);

private:
	void RecordEvent(const TCHAR* EventName, const FString& Detail);
	void RunFlightPrediction(const FVector& Origin, const FVector& Velocity, double PreferredAttackEnd);
	void EvaluateContestedCluster(const FVector& BallPos);

	ESliotarAuthState BallState = ESliotarAuthState::Loose;
	TWeakObjectPtr<AHurlingPlayer> OwnerPlayer;
	TWeakObjectPtr<AHurlingPlayer> LastTouchPlayer;
	TWeakObjectPtr<AHurlingPlayer> IntendedTarget;
	HurlingMatch::ERestart ActiveRestartType = HurlingMatch::ERestart::None;

	bool bCurrentFlightIsPuckOut = false;
	bool bCurrentFlightIsHandPass = false;
	bool bLastGainWasCleanCatch = false;
	double LastStateChangeTime = 0.0;

	FSliotarFlightPrediction ActivePrediction;
	FSliotarPredictorParams ActivePredictionParams;
	FVector InterpolatedPosition = FVector::ZeroVector;
	FVector CachedVelocity = FVector::ZeroVector;
	FVector ContestedClusterCentroid = FVector::ZeroVector;
	int32 ContestedPlayerCount = 0;

	TArray<FSliotarEventRecord> RecentEvents;
};
