#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlTeamBrain.generated.h"

class AHurlingPlayer;
class UHurlAITuning;
struct FHurlAIDifficultyPreset;

/**
 * One team's match AI (two per mode: home and away). It has no tick: the match director calls it phase by phase, so the
 * two teams' work keeps its order. It drives its hurlers through their AI agents.
 */
UCLASS(Within=HurlingPracticeMode)
class UHurlTeamBrain final : public UHurlModeService
{
	GENERATED_BODY()

public:
	/** Mode constructor only: the side is team identity (home or away), not the attack direction. */
	void SetSide(bool bInHome) { bHomeSide = bInHome; }
	bool IsHomeSide() const { return bHomeSide; }

	/** Off-ball and carrier movement for this side: chaser, support, outlets, receiver, keeper and the shape. */
	void GuideSide(const FVector& Ball, AHurlingPlayer* Carrier, float DeltaSeconds);
	/** The shape slot of a hurler (team index) on this side for the current ball and possession, without marking. */
	FVector GetRoleSpot(int32 Index) const;
	AHurlingPlayer* GetChaser() const { return ActiveChaser.Get(); }
	const TWeakObjectPtr<AHurlingPlayer>& GetChaserWeak() const { return ActiveChaser; }
	void ResetChaser() { ActiveChaser.Reset(); }

	/** Periodic shoulder-check scans (with the head-turn hook) for this side's AI hurlers. */
	void TickScans(float DeltaSeconds, double NowSec, const FHurlAIDifficultyPreset& AI, const UHurlAITuning& AITuning);
	/** The decision of this side's AI carrier (holding or soloing): first-time strike, shot, pass, solo or clearance. */
	void DecideCarrier(AHurlingPlayer* Carrier, float DeltaSeconds, double NowSec, const FHurlAIDifficultyPreset& AI,
		const UHurlAITuning& AITuning);
	/** A ready set piece past its timeout: this side's taker shoots, passes or clears it. */
	void TakeSetPiece(AHurlingPlayer* Taker);

	/** Test seams: GFrameCounter at the last entry of each phase (0 = never). Not read by gameplay. */
	uint64 GetLastScanFrame() const { return LastScanFrame; }
	/** DecideCarrier and TakeSetPiece. */
	uint64 GetLastDecideFrame() const { return LastDecideFrame; }
	uint64 GetLastGuideFrame() const { return LastGuideFrame; }

private:
	/** The team shape slot for a hurler (the Phase 0 formation shifted with the ball); marks a free rival when given marks. */
	FVector ComputeMatchShape(bool bHome, int32 Index, const FVector& Ball, bool bAttacking, const AHurlingPlayer* Carrier,
		TArray<const AHurlingPlayer*, TInlineAllocator<6>>* AssignedMarks) const;
	/** Be a Pro discipline: Position lies within the leash of the player's line from his shape slot. */
	bool IsWithinRoleLeash(const AHurlingPlayer& Player, const FVector& Position, const FVector& Ball, bool bAttacking,
		const AHurlingPlayer* Carrier) const;
	/** The nearest outfield hurler whose role reaches Position (the nearest overall if none does). */
	AHurlingPlayer* NearestDisciplinedPlayer(bool bHome, const FVector& Position, const FVector& Ball, bool bAttacking,
		const AHurlingPlayer* Carrier, const AHurlingPlayer* SkipA, const AHurlingPlayer* SkipB) const;

	bool bHomeSide = true;
	/** The side's chaser, kept between calls for the switch hysteresis. */
	TWeakObjectPtr<AHurlingPlayer> ActiveChaser;
	uint64 LastScanFrame = 0;
	uint64 LastDecideFrame = 0;
	uint64 LastGuideFrame = 0;
};
