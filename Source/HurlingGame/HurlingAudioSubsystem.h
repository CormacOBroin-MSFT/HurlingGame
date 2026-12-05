#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlingAudioSubsystem.generated.h"

class UAudioComponent;
class USoundBase;

// Layered match audio subsystem managing dynamic crowd attack swells and spatial/2D match cues.
// Strictly excludes walking/running footstep audio by design (only sharp braking skids, tackles, ball, crowd, whistle, and PA cues).
UCLASS()
class UHurlingAudioSubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	void UpdateCrowdTension(float Tension01, float DeltaSeconds);
	void PlayGoalRoar();
	void PlayNearMiss();
	void PlayHurleyHook(const FVector& At);
	void PlayHandPass(const FVector& At);
	void PlayTurfSkid(const FVector& At);
	void PlayWhistle(bool bFullTime, bool bDouble);
	void PlayPAChime();

	float GetCurrentCrowdTension() const { return SmoothedTension; }

private:
	bool IsAudioSuppressed() const;
	void LoadAudioAssets();
	bool PassCooldown(double& LastPlayedAt, double MinIntervalSeconds) const;
	void PlayOneShot2D(USoundBase* Sound, float Volume, float PitchMin = 1.f, float PitchMax = 1.f) const;
	void PlayOneShotAt(USoundBase* Sound, const FVector& At, float Volume, float PitchMin = 0.96f, float PitchMax = 1.04f) const;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdAttackSwellSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdNearMissSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdGoalRoarSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> HurleyHookSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> HandPassSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> TurfSkidSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> WhistleSingleSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> WhistleDoubleSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> WhistleFullTimeSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> StadiumPAChimeSound;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> CrowdSwellComponent;

	float SmoothedTension = 0.f;
	bool bAssetsLoaded = false;

	double LastNearMissAt = -10.0;
	double LastHookAt = -10.0;
	double LastHandPassAt = -10.0;
	double LastTurfSkidAt = -10.0;
	double LastPAChimeAt = -10.0;
};
