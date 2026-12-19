#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.generated.h"

class AHurlingPlayer;
class UMaterialInterface;
class USliotarStateComponent;
class USoundBase;
class UStaticMeshComponent;

/**
 * Gameplay physics/rules state: who may collect the ball and how its flight resolves. USliotarStateComponent keeps the
 * separate ESliotarAuthState for events and cameras. Every transition updates both; the allowed pairs are:
 *   Carried -> InHand, or DeadBall while a set-piece taker holds it.
 *   Solo    -> OnHurley, or DeadBall while a set-piece taker holds it.
 *   Pass, Shot -> InFlight; Scored once it has crossed for a score and the flight carries on; DeadBall after the whistle.
 *   Loose   -> Loose or Contested; InFlight for a fast, collectable rebound off a parry or tackle (KnockLoose);
 *              DeadBall or Scored when it runs loose after the whistle or the score.
 */
enum class ESliotarState : uint8
{
	Carried, Solo, Pass, Shot, Loose
};

UCLASS()
class AHurlingSliotar final : public AActor
{
	GENERATED_BODY()

public:
	struct FTrailPoint
	{
		FVector Position;
		double At;
	};

	static constexpr double TrailLifetime = .24;
	AHurlingSliotar();

	void GiveTo(AHurlingPlayer& Player);
	void PlaceLoose(const FVector& Position);
	void MoveWithCarrier(const AHurlingPlayer& Player, bool bSolo, bool bBasContact = false);
	void Pass(const FVector& Velocity, AHurlingPlayer* Receiver = nullptr, bool bCountPracticeGate = true, bool bHandPass = false);
	void Strike(const FVector& Velocity, float Power, bool bGoalAttempt);
	static constexpr double DispossessedPickupLockout = 1.15;
	static constexpr double TacklerPickupDelay = 0.42;
	static constexpr double ThirdPartyPickupDelay = 0.18;

	void KnockLoose(const FVector& Position, const FVector& Velocity, AHurlingPlayer* Tackler = nullptr);
	void ParryShot(const FVector& Position, const FVector& Velocity);
	void ClearHistory();
	bool CanCollect(const AHurlingPlayer& Player) const;
	FVector GetFlightVelocity() const;
	bool HasRecentNetContact() const;
	void AnnounceScore(bool bGoal, double End);
	TConstArrayView<FTrailPoint> GetFlightTrail() const { return MakeArrayView(FlightTrail); }

	ESliotarState GetState() const { return State; }
	USliotarStateComponent* GetStateComponent() const { return StateComponent; }
	bool IsInPossession() const { return Carrier.IsValid(); }
	AHurlingPlayer* GetCarrier() const;
	AHurlingPlayer* GetLauncher() const;
	AHurlingPlayer* GetReceiver() const;
	const AHurlingPlayer* GetLastTouch() const { return LastTouch.Get(); }
	bool WasHandPassed() const { return bLastTouchWasHandPass; }
	void MarkTouch(AHurlingPlayer& Player);
	const HurlingPractice::FShot& GetLastShot() const { return LastShot; }
	const FVector& GetShotOrigin() const { return ShotOrigin; }
	const TOptional<FVector>& GetPuckOutFlightOrigin() const { return PuckOutFlightOrigin; }
	const HurlingPractice::FPass& GetLastPass() const { return LastPass; }
	double GetBestRange() const { return BestRange; }

private:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	void Launch(ESliotarState NextState, const FVector& Velocity);
	bool ResolveFlight(const FVector& Current);
	void TrackCrossing(const FVector& Current);

	UFUNCTION()
	void OnBallHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComponent,
		FVector NormalImpulse, const FHitResult& Hit);

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Mesh;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> LeatherVisual;

	UPROPERTY()
	TObjectPtr<USliotarStateComponent> StateComponent;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY()
	TObjectPtr<USoundBase> HurleySound;

	UPROPERTY()
	TObjectPtr<USoundBase> BounceSound;

	UPROPERTY()
	TObjectPtr<USoundBase> PostSound;

	UPROPERTY()
	TObjectPtr<USoundBase> ScoreSound;

	UPROPERTY()
	TObjectPtr<USoundBase> NetSound;

	ESliotarState State = ESliotarState::Loose;
	TWeakObjectPtr<AHurlingPlayer> Carrier;
	TWeakObjectPtr<AHurlingPlayer> Launcher;
	TWeakObjectPtr<AHurlingPlayer> PassReceiver;
	TWeakObjectPtr<AHurlingPlayer> Dispossessed;
	TWeakObjectPtr<AHurlingPlayer> LastTackler;
	bool bPracticeGatePass = false;
	bool bNetContactPending = false;
	TWeakObjectPtr<AHurlingPlayer> LastTouch;
	bool bLastTouchWasHandPass = false;
	TOptional<double> NetContactAt;
	HurlingPractice::FShot LastShot;
	HurlingPractice::FPass LastPass;
	TArray<FTrailPoint, TInlineAllocator<24>> FlightTrail;
	FVector ShotOrigin = FVector::ZeroVector;
	TOptional<FVector> PuckOutFlightOrigin;
	FVector PreviousBallLocation = FVector::ZeroVector;
	double BestRange = 0.0;
	double LastImpactAudio = -1.0;
	double SpilledAt = -1.0;
};
