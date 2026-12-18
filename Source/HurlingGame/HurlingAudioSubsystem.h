#pragma once

#include "CoreMinimal.h"
#include "HurlTackleTuning.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlingAudioSubsystem.generated.h"

class UAudioComponent;
class USoundBase;
class USoundWaveProcedural;

/** Section 8.3: Distinct acoustic layers for sliotar strikes. */
UENUM(BlueprintType)
enum class EHurlSliotarStrikeLayer : uint8
{
	HandPass     UMETA(DisplayName = "Hand Pass"),
	GroundStrike UMETA(DisplayName = "Ground Strike"),
	AirStrike    UMETA(DisplayName = "Air Strike"),
};

/**
 * Layered match audio subsystem (Plan Section 8.3):
 *  - Dynamic match-state crowd bed driven by ball X proximity to goal + attack momentum, with distinct point & goal swells
 *  - Ash-on-ash hurley clash foley layer
 *  - 3 acoustically distinct sliotar strike layers (hand-pass, ground strike, air strike)
 *  - Speed-varied grass boot impacts (strictly silent during idle/normal walk per user preference)
 *  - Subtle athletic sprint breathing layer above 650 cm/s
 */
UCLASS()
class UHurlingAudioSubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static constexpr int32 ProceduralSampleRate = 44100;
	static constexpr float MinBootImpactSpeedCmS = 380.f;
	static constexpr float SprintBreathMinSpeedCmS = 650.f;

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	// ---- Crowd Bed & Match-State Swells ----
	void UpdateCrowdTension(float Tension01, float DeltaSeconds);
	void UpdateMatchCrowdState(float BallWorldX, float AttackMomentum01, float DeltaSeconds);
	void PlayPointSwell();
	void PlayGoalRoar();
	void PlayNearMiss();

	// ---- Foley: Ash Clash, 3 Distinct Strike Layers, Boot Impacts, Sprint Breathing ----
	void PlayHurleyClash(const FVector& Location, float Intensity = 1.f);
	void PlayHurleyHook(const FVector& At);
	void PlaySliotarStrike(EHurlSliotarStrikeLayer Layer, const FVector& Location, float Power01 = 0.85f);
	void PlayHandPass(const FVector& At);
	void PlayGroundStrike(const FVector& Location, float Power01 = 0.85f);
	void PlayAirStrike(const FVector& Location, float Power01 = 0.90f);
	void PlayBootImpact(const FVector& Location, float SpeedCmS);
	void UpdateSprintBreathing(float SpeedCmS, float SprintDuration, float DeltaSeconds);
	void PlayTurfSkid(const FVector& At);
	void PlayWhistle(bool bFullTime, bool bDouble);
	void PlayPAChime();
	/** Phase 6 tackle feedback: distinct won, missed and foul cues, and the clash when hurleys meet. */
	void PlayTackleFeedback(EHurlTackleOutcome Outcome, bool bStick, bool bStickContact, const FVector& At);
	int32 GetTackleFeedbackCount(EHurlTackleOutcome Outcome) const;
	/** Phase 7 Be a Pro: the pro's shouted call for the sliotar (A off the ball). */
	void PlayCallForPass(const FVector& At, float Volume, float Pitch);
	int32 GetCallForPassPlayCount() const { return CallForPassPlayCount; }

	// ---- Telemetry / Inspection Getters ----
	float GetCurrentCrowdTension() const { return SmoothedTension; }
	float GetCrowdBedIntensity() const { return CrowdBedIntensity; }
	float GetPointSwellLevel() const { return PointSwellLevel; }
	float GetGoalSwellLevel() const { return GoalSwellLevel; }
	float GetSprintBreathIntensity() const { return SprintBreathIntensity; }
	bool IsSprintBreathingActive() const { return SprintBreathIntensity > 0.02f; }
	int32 GetHurleyClashPlayCount() const { return HurleyClashPlayCount; }
	int32 GetBootImpactPlayCount() const { return BootImpactPlayCount; }
	float GetLastBootImpactVolume() const { return LastBootImpactVolume; }
	EHurlSliotarStrikeLayer GetLastStrikeLayer() const { return LastStrikeLayer; }
	int32 GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer Layer) const;
	bool GetStrikeLayerAcousticProfile(EHurlSliotarStrikeLayer Layer, float& OutPeakAbs,
		float& OutZeroCrossingHz, int32& OutSampleCount) const;

private:
	bool IsAudioSuppressed() const;
	void LoadAudioAssets();
	void BuildProceduralPcmBuffers();
	void EnsureProceduralAssetsReady();
	USoundWaveProcedural* CreateOrResetOneShotWave(TObjectPtr<USoundWaveProcedural>& Slot, const TArray<int16>& Pcm);
	void RefillLoopingWave(USoundWaveProcedural* Wave, const TArray<int16>& Pcm);
	bool PassCooldown(double& LastPlayedAt, double MinIntervalSeconds) const;
	void PlayOneShot2D(USoundBase* Sound, float Volume, float PitchMin = 1.f, float PitchMax = 1.f) const;
	void PlayOneShotAt(USoundBase* Sound, const FVector& At, float Volume, float PitchMin = 0.96f, float PitchMax = 1.04f) const;
	void UpdateContinuousCrowdLayers();

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdBedSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdAttackSwellSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdNearMissSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdPointSwellSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> CrowdGoalRoarSound;

	UPROPERTY(Transient)
	TObjectPtr<USoundBase> HurleyStrikeSound;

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
	TObjectPtr<USoundBase> TackleThudSound;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> CrowdBedComponent;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> CrowdSwellComponent;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> SprintBreathComponent;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralCrowdBedWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralSprintBreathWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralHurleyClashWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralHandPassWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralGroundStrikeWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralAirStrikeWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralBootImpactWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralPointSwellWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralGoalRoarWave;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> ProceduralCallShoutWave;

	/** Thread-safe ring of immutable one-shot procedural waves (never calls ResetAudio on a live playing wave). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<USoundWaveProcedural>> OneShotWaveRing;
	int32 OneShotWaveRingCursor = 0;

	TArray<int16> CrowdBedPcm;
	TArray<int16> SprintBreathPcm;
	TArray<int16> HurleyClashPcm;
	TArray<int16> HandPassPcm;
	TArray<int16> GroundStrikePcm;
	TArray<int16> AirStrikePcm;
	TArray<int16> BootImpactPcm;
	TArray<int16> PointSwellPcm;
	TArray<int16> GoalRoarPcm;
	TArray<int16> CallShoutPcm;
	int32 CallForPassPlayCount = 0;

	float SmoothedTension = 0.f;
	float CrowdBedIntensity = 0.f;
	float PointSwellLevel = 0.f;
	float GoalSwellLevel = 0.f;
	float SprintBreathIntensity = 0.f;
	float LastBootImpactVolume = 0.f;

	int32 HurleyClashPlayCount = 0;
	int32 BootImpactPlayCount = 0;
	int32 StrikePlayCounts[3] = {0, 0, 0};
	int32 TackleFeedbackCounts[static_cast<int32>(EHurlTackleOutcome::Shielded) + 1] = {};
	EHurlSliotarStrikeLayer LastStrikeLayer = EHurlSliotarStrikeLayer::HandPass;

	bool bAssetsLoaded = false;
	bool bProceduralReady = false;

	/** Pitch variation draws from its own per-world stream so audio never consumes the global FMath RNG. */
	mutable FRandomStream PitchRng;

	double LastNearMissAt = -10.0;
	double LastHookAt = -10.0;
	double LastHandPassAt = -10.0;
	double LastGroundStrikeAt = -10.0;
	double LastAirStrikeAt = -10.0;
	double LastBootImpactAt = -10.0;
	FVector LastBootImpactLocation = FVector(1e9, 1e9, 1e9);
	double LastTurfSkidAt = -10.0;
	double LastPAChimeAt = -10.0;
};
