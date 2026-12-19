#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlFieldingComponent.generated.h"

/** Winning a ball that is not yours: the ground lift, the catch, the high-field leap and the keeper's gather. */
UCLASS()
class UHurlFieldingComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	bool TryCollect(double Reach, double Height);
	bool IsHighBallOverhead(FVector* OutInterceptWorld = nullptr) const;
	bool TryJumpCatch(const FVector& TargetWorld = FVector::ZeroVector);
	bool IsHighFieldLeaping() const { return HighFieldLeapRemaining > 0.08f; }
	void NotifyPassCatch(bool bHighField, const FVector& CatchWorld = FVector::ZeroVector);
	void GatherSliotar();

	/** Tick steps: the leap and catch cooldowns, and the anticipatory leap and pickup of a ball the hurler does not hold. */
	void StepLeapCooldowns(float DeltaSeconds);
	void StepLooseBall();

	float GetScoopAge() const { return ScoopAge; }
	const FVector& GetScoopOrigin() const { return ScoopOrigin; }
	bool IsScoopRun() const { return bScoopRun; }
	float GetHighFieldLeapRemaining() const { return HighFieldLeapRemaining; }
	float GetJumpCatchCooldown() const { return JumpCatchCooldown; }

private:
	float ScoopAge = 10.f;
	FVector ScoopOrigin = FVector::ZeroVector;
	bool bScoopRun = false;
	float HighFieldLeapRemaining = 0.f;
	float JumpCatchCooldown = 0.f;
};
