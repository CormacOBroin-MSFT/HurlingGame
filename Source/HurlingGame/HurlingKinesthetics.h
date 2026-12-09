#pragma once

#include "CoreMinimal.h"

// Actions eligible for FIFA-style 0.22 s pre-buffering prior to animation/state windows opening.
enum class EBufferedAction : uint8
{
	None,
	Pass,
	Shot,
	Solo,
	Scoop,
	Shoulder,
	Feint
};

// 0.22 s pre-buffer input queue so button presses slightly ahead of catch/recovery windows fire crisply on the first legal frame.
struct FHurlingInputBuffer
{
	static constexpr double DefaultWindowSeconds = 0.22;

	struct FEntry
	{
		EBufferedAction Action = EBufferedAction::None;
		double QueuedAt = -1.0;
		double WindowSeconds = DefaultWindowSeconds;
	};

	void Queue(EBufferedAction InAction, double InNow, double InWindowSeconds = DefaultWindowSeconds);
	bool Consume(EBufferedAction InAction, double InNow);
	EBufferedAction ConsumeAny(double InNow);
	EBufferedAction Peek(double InNow) const;
	bool Has(EBufferedAction InAction, double InNow) const;
	void Clear();

private:
	void PruneExpired(double InNow);
	static bool IsValidEntry(const FEntry& Entry, double InNow);

	TArray<FEntry, TInlineAllocator<4>> Entries;
};

// FIFA AcceleRATE-style build physics differentiation mapped to hurler archetypes 0..5.
enum class EAthleteAccelerateStyle : uint8
{
	Controlled,
	Powerhouse,
	Explosive,
	Lengthy,
	Agile,
	Anchored
};

struct FHurlingAthleteProfile
{
	int32 ArchetypeIndex = 0;
	EAthleteAccelerateStyle Style = EAthleteAccelerateStyle::Controlled;
	const TCHAR* StyleName = TEXT("Controlled");
	const TCHAR* RoleLabel = TEXT("Classic Midfielder");
	float AccelScale = 1.00f;
	float TopSpeedScale = 1.00f;
	float TurnScale = 1.00f;
	float BalanceScale = 1.00f;

	static const FHurlingAthleteProfile& ForArchetype(int32 InArchetypeIndex);
	static constexpr int32 ArchetypeCount = 6;

	// Dynamic acceleration curve multiplier reflecting Explosive/Lengthy/Controlled speed-band response.
	float EffectiveAccelScale(float NormalizedSpeed) const;
};

// Authentic rhythmic sliotar bounce-tap oscillator on the hurley bas (~2.2 Hz, parabolic 0..22 cm bounce arc).
struct FHurlingSoloRhythm
{
	static constexpr float MinPeakHeightCm = 12.f;
	static constexpr float MaxPeakHeightCm = 22.f;

	float Phase = 0.f;            // [0, 1) cycle phase; 0 = bas contact, 0.5 = apex
	float TapHeightCm = 0.f;      // Current parabolic bounce height above the hurley bas (0..22 cm)
	float BasBobCm = 0.f;         // Subtle vertical wrist/bas cushioning & pop motion (cm)
	float CurrentCadenceHz = 2.2f;
	bool bTapContactThisFrame = false;
	bool bActive = false;
	int32 TapCount = 0;

	void Advance(float DeltaSeconds, float RunningSpeedCmS, bool bSoloActive);
	void Reset();
};

// Output of one shoulder-to-shoulder physical engagement step.
struct FHurlingJostleOutput
{
	bool bEngaged = false;
	int32 JostleSide = 0; // -1 = defender on carrier's left, +1 = defender on carrier's right, 0 = none
	FVector CarrierLateralImpulse = FVector::ZeroVector;
	FVector DefenderLateralImpulse = FVector::ZeroVector;
	float BalanceStrain = 0.f; // [0..1]
	bool bDispossessed = false;
	float StaggerDuration = 0.f;
};

// Smooth shoulder-to-shoulder jostle solver when carrier and defender run parallel within 125 cm.
struct FHurlingJostleState
{
	static constexpr float EngageDistanceCm = 125.f;
	static constexpr float MinParallelDot = 0.45f;
	static constexpr float MinEngageSpeedCmS = 140.f;
	static constexpr float DefaultStaggerDuration = 0.48f;

	float BalanceStrain = 0.f;
	int32 ActiveSide = 0;
	float EngagedDuration = 0.f;
	float DispossessCooldown = 0.f;
	bool bEngaged = false;

	FHurlingJostleOutput UpdateJostle(
		float DeltaSeconds,
		const FVector& CarrierPos,
		const FVector& CarrierVel,
		const FVector& CarrierForward,
		const FVector& DefenderPos,
		const FVector& DefenderVel,
		float CarrierBalanceScale = 1.0f,
		float DefenderBalanceScale = 1.0f,
		bool bDefenderPressing = true);

	void Reset();
};

// Tracks Strike-Feint Dummy (B -> A during shot charge cancels shot, fires Skill_Feint_DummyLeft/Right,
// grants a 0.38 s lateral burst, and freezes nearby defending AI reaction for 0.42 s).
struct FHurlingFeintState
{
	static constexpr float BurstDurationSec = 0.38f;
	static constexpr float DefenderFreezeDurationSec = 0.42f;
	static constexpr float CooldownDurationSec = 0.85f;
	static constexpr float DefenderFreezeRadiusCm = 420.f;
	static constexpr float LateralBurstSpeedCmS = 340.f;

	bool bActive = false;
	int32 FeintSide = 0; // -1 = Left, +1 = Right
	float Elapsed = 0.f;
	float BurstRemaining = 0.f;
	float DefenderFreezeRemaining = 0.f;
	float CooldownRemaining = 0.f;
	FVector BurstDirectionWorld = FVector::ZeroVector;
	FName SkillId = NAME_None;

	bool TryTriggerStrikeFeint(
		bool bIsChargingShot,
		const FVector& StickDirWorld,
		const FVector& ActorForward,
		const FVector& ActorRight);

	void Tick(float DeltaSeconds);
	FVector GetBurstVelocity() const;
	bool ShouldFreezeDefender(const FVector& CarrierPos, const FVector& DefenderPos) const;
	bool IsActive() const { return bActive && BurstRemaining > 0.f; }
	bool IsDefenderFrozen() const { return DefenderFreezeRemaining > 0.f; }
	int32 GetSide() const { return FeintSide; }
	FName GetSkillId() const { return SkillId; }
	void Reset();
};
