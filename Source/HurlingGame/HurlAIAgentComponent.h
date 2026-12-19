#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlAITuning.h"
#include "HurlTackleTuning.h"
#include "HurlAIAgentComponent.generated.h"

class AHurlingPlayer;

struct FHurlAIReceptionState
{
	EHurlReceptionKind Kind = EHurlReceptionKind::None;
	float ControlRemainingSec = 0.f;
	float DecisionRemainingSec = 0.f;
	float TimeOnBallSec = 0.f;
	float ActionCooldownSec = 0.f;
	bool bArrivedInAir = false;
	float ArrivalHeightCm = 0.f;
	bool bFirstTimeStrikeRolled = false;
	bool bFirstTimeStrikeApproved = false;

	void Reset()
	{
		*this = FHurlAIReceptionState{};
	}
};

struct FHurlAIScannedTeammate
{
	TWeakObjectPtr<const AHurlingPlayer> Player;
	double ScannedAtSec = -100.0;
};

enum class EHurlAIIntent : uint8 { None, GuideTo, TryAIShot, TryAIPass, TryAIPassTo, ClearToward, TrySolo, CancelShotCharge };

/** What the agent last forwarded to its hurler (test/debug seam; never read by gameplay). */
struct FHurlAIIntentRecord
{
	EHurlAIIntent Kind = EHurlAIIntent::None;
	/** GuideTo and ClearToward destination, shot or pass direction. */
	FVector Target = FVector::ZeroVector;
	/** TryAIPassTo target. */
	TWeakObjectPtr<const AHurlingPlayer> Receiver;
	float Pace = 0.f;
	float Power = 0.f;
	bool bGuard = false, bSprint = false, bGoal = false;
	/** The hurler call's return (true for void calls). */
	bool bAccepted = true;
	/** GFrameCounter when forwarded. */
	uint64 Frame = 0;
};

/**
 * The AI that drives a hurler: reception control, shoulder scans, the AI tackle plan, and the intent forwarders the team
 * brain drives the hurler through (each calls the hurler's same-named public function, then records it).
 */
UCLASS()
class UHurlAIAgentComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	void BeginAIReception(EHurlReceptionKind Kind, double NowSec, bool bUnderPressure, bool bArrivedInAir,
		float ArrivalHeightCm, const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning);
	void TickAIReception(float DeltaSeconds);
	bool IsAIReadyToAct() const;
	void TickAIScan(float DeltaSeconds, double NowSec, const TArray<TObjectPtr<AHurlingPlayer>>& Teammates,
		const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning, FRandomStream& Rng);
	void RecordScannedTeammate(const AHurlingPlayer* Teammate, double NowSec);
	void HearCall(const AHurlingPlayer& Caller, double NowSec, float HeadTurnSec, float LookHeightCm);
	void ClearAIScanMemory();
	bool HasRecentlyScanned(const AHurlingPlayer* Teammate, double NowSec, float MemorySec) const;
	void SeedInitialScanCooldown(float CooldownSec) { ScanCooldownSec = FMath::Max(0.f, CooldownSec); }
	bool TickAITackle(const AHurlingPlayer& Carrier, float DeltaSeconds, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng);
	void ResetAITackle();

	const FHurlAIReceptionState& GetAIReceptionState() const { return AIReception; }
	FHurlAIReceptionState& GetMutableAIReceptionState() { return AIReception; }
	float GetAITimeOnBall() const { return AIReception.TimeOnBallSec; }
	bool IsScanningHeadTurnActive() const { return ScanHeadTurnRemainingSec > 0.f; }
	FVector GetScanLookTargetWorld() const { return ScanLookWorldTarget; }

	const TArray<FHurlAIScannedTeammate, TInlineAllocator<15>>& GetScannedTeammates() const { return ScannedTeammates; }
	float GetScanCooldownSec() const { return ScanCooldownSec; }
	float GetScanHeadTurnRemainingSec() const { return ScanHeadTurnRemainingSec; }
	int32 GetNextScanSide() const { return NextScanSide; }
	const FVector& GetScanLookWorldTarget() const { return ScanLookWorldTarget; }
	float GetAITackleCooldown() const { return AITackleCooldown; }
	EHurlTackleKind GetAIPlannedTackle() const { return AIPlannedTackle; }
	float GetAIPlannedTackleIn() const { return AIPlannedTackleIn; }
	float GetAIEngagedSec() const { return AIEngagedSec; }

	// Intent forwarders (team brain -> agent -> hurler, synchronous): the hurler call first, then the record.
	void GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds, bool bWantsSprint = false);
	bool TryAIShot(const FVector& Direction, float Power, bool bGoal);
	bool TryAIPass(const FVector& Direction);
	bool TryAIPassTo(AHurlingPlayer& Target);
	void ClearToward(const FVector& Destination);
	bool TrySolo();
	void CancelShotCharge();
	/** Test seams (never read by gameplay): the last GuideTo, the last other intent, and monotonic counts of each. */
	const FHurlAIIntentRecord& GetLastMovementIntent() const { return LastMovementIntent; }
	const FHurlAIIntentRecord& GetLastActionIntent() const { return LastActionIntent; }
	uint32 GetMovementIntentCount() const { return MovementIntentCount; }
	uint32 GetActionIntentCount() const { return ActionIntentCount; }

private:
	// Phase 2 AI reception, shoulder-scan memory + head-turn hook.
	FHurlAIReceptionState AIReception;
	TArray<FHurlAIScannedTeammate, TInlineAllocator<15>> ScannedTeammates;
	float ScanCooldownSec = 0.f;
	float ScanHeadTurnRemainingSec = 0.f;
	int32 NextScanSide = 1;
	FVector ScanLookWorldTarget = FVector::ZeroVector;
	float AITackleCooldown = 0.f;
	/** Phase 6 AI tackle plan: the tackle chosen, the seconds left until it is pressed, and the time spent in range. */
	EHurlTackleKind AIPlannedTackle = EHurlTackleKind::None;
	float AIPlannedTackleIn = 0.f;
	float AIEngagedSec = 0.f;

	FHurlAIIntentRecord LastMovementIntent;
	FHurlAIIntentRecord LastActionIntent;
	uint32 MovementIntentCount = 0;
	uint32 ActionIntentCount = 0;
};
