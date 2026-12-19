#pragma once

#include "CoreMinimal.h"
#include "HurlPassingTuning.h"
#include "HurlPlayerPart.h"
#include "HurlingKinesthetics.h"
#include "HurlStrikeIntentComponent.generated.h"

/** Swing intent: charging and queueing shots, passes, through balls, lobs and clearances, AI intents and the feint. */
UCLASS()
class UHurlStrikeIntentComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	bool CanSwing(bool bAllowSolo = false) const;
	bool TryAIPass(const FVector& Direction);
	bool TryAIPassTo(AHurlingPlayer& Target);
	bool TryAIShot(const FVector& Direction, float Power, bool bGoal);
	int32 GetPassTarget() const;
	void ClearToward(const FVector& Destination);
	/** The live charge while the shot is held (0 when nothing is charging); see GetLatchedShotPower for the released power. */
	float GetShotPower() const;
	bool TryStrikeFeint();
	void Pass();
	void PressThroughBall();
	float GetThroughBallPower() const;
	void ReleaseThroughBall();
	void ResumeThroughCharge(double StartedAt);
	void QueueReceivedThroughBall(double HeldSec);
	void BeginShot();
	bool IsGoalModifierHeld() const;
	void EndShot();
	void ResumeShotCharge(double StartedAt);
	void QueueReceivedShot(float Power, bool bGoal, const FVector& Aim, float LoftInput = 0.f);
	bool IsChargingShot() const { return ShotStartedAt.IsSet(); }
	bool IsChargingThroughBall() const { return ThroughStartedAt.IsSet(); }
	void CancelShotCharge() { ShotStartedAt.Reset(); }
	void SetStrikeLoftInput(float Value) { StrikeLoftInput = FMath::Clamp(Value, -1.f, 1.f); }

	EHurlSwing GetQueuedSwing() const { return QueuedSwing; }
	const TOptional<FVector>& GetQueuedShotAim() const { return QueuedShotAim; }
	const TWeakObjectPtr<AHurlingPlayer>& GetQueuedPassTarget() const { return QueuedPassTarget; }
	EHurlPassKind GetQueuedPassKind() const { return QueuedPassKind; }
	const TOptional<double>& GetShotStartedAt() const { return ShotStartedAt; }
	/** The power latched when the shot was released (or set by an AI or first-touch shot). */
	float GetLatchedShotPower() const { return ShotPower; }
	float GetStrikeLoftInput() const { return StrikeLoftInput; }
	float GetShotLoftInput() const { return ShotLoftInput; }
	bool IsGoalAttempt() const { return bGoalAttempt; }
	const TOptional<double>& GetThroughStartedAt() const { return ThroughStartedAt; }
	float GetThroughPower() const { return ThroughPower; }
	EHurlPassAssist GetThroughAssist() const { return ThroughAssist; }
	const FHurlingFeintState& GetFeintState() const { return FeintState; }

private:
	ESwing QueuedSwing = ESwing::None;
	TOptional<FVector> QueuedShotAim;
	TWeakObjectPtr<AHurlingPlayer> QueuedPassTarget;
	EHurlPassKind QueuedPassKind = EHurlPassKind::Standard;
	TOptional<double> ShotStartedAt;
	float ShotPower = 0.f;
	float StrikeLoftInput = 0.f;
	float ShotLoftInput = 0.f;
	bool bGoalAttempt = false;
	// Phase 5 passing options: the Y through-ball charge and the kind of pass queued.
	TOptional<double> ThroughStartedAt;
	float ThroughPower = 0.f;
	EHurlPassAssist ThroughAssist = EHurlPassAssist::Assisted;
	FHurlingFeintState FeintState;
};
