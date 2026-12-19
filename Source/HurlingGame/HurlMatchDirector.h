#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlMatchDirector.generated.h"

class AHurlingPracticeController;

/** The match: lifecycle, restarts, set pieces, the boundary, carries and the match tick and AI shape. */
UCLASS(Within=HurlingPracticeMode)
class UHurlMatchDirector final : public UHurlModeDirector
{
	GENERATED_BODY()

public:
	virtual void TickActivity(float DeltaSeconds) override;
	bool SpawnMatchPlayers();
	void ResetMatch(AHurlingPracticeController& Controller);
	bool StartSimMatch(float SimHalfSeconds, const FVector2D& ThrowInOffset, int32 Seed);
	void StopSimMatch();
	void RecordMatchShot(const AHurlingPlayer& Player);
	void TakeMatchRestart(AHurlingPracticeController& Controller);
	void ReleaseMatchSetPiece(AHurlingPlayer& Player, const FVector& Origin);
	void AwardMatchFoul(const AHurlingPlayer& Offender, const FVector& At, const TCHAR* Reason, bool bAggressive = false);
	bool CanCollectMatchBall(const AHurlingPlayer& Player) const;
	void BeginMatchCarry(AHurlingPlayer* Carrier, EHurlPossessionStart Start);
	void ObserveMatchBall(const FVector& Previous, const FVector& Current);
	/** The shape slot of a hurler (team index) for the current ball and possession, without marking. */
	FVector GetRoleSpot(bool bHome, int32 Index) const;

	// Test seams (read-only)
	float GetSetPieceTimeLeft() const { return SetPieceTime; }
	const AHurlingPlayer* GetChaser(bool bHome) const { return (bHome ? HomeChaser : AwayChaser).Get(); }

private:
	void PlaceMatchFormation(AHurlingPracticeController& Controller);
	void QueueMatchRestart(HurlingMatch::ERestart Restart, const FVector& Place, bool bHome, FString Message, float Delay = 1.f);
	void PrepareSetPiece(const AHurlingPlayer& Taker, const FVector& Mark);
	void GuideMatchSide(bool bHome, const FVector& Ball, AHurlingPlayer* Carrier, float DeltaSeconds);
	/** The team shape slot for a hurler (the Phase 0 formation shifted with the ball); marks a free rival when given marks. */
	FVector ComputeMatchShape(bool bHome, int32 Index, const FVector& Ball, bool bAttacking, const AHurlingPlayer* Carrier,
		TArray<const AHurlingPlayer*, TInlineAllocator<6>>* AssignedMarks) const;
	/** Be a Pro discipline: Position lies within the leash of the player's line from his shape slot. */
	bool IsWithinRoleLeash(const AHurlingPlayer& Player, const FVector& Position, const FVector& Ball, bool bAttacking,
		const AHurlingPlayer* Carrier) const;
	/** The nearest outfield hurler whose role reaches Position (the nearest overall if none does). */
	AHurlingPlayer* NearestDisciplinedPlayer(bool bHome, const FVector& Position, const FVector& Ball, bool bAttacking,
		const AHurlingPlayer* Carrier, const AHurlingPlayer* SkipA, const AHurlingPlayer* SkipB) const;

	FVector2D SimThrowIn = FVector2D::ZeroVector;
	float SetPieceTime = 0.f;
	TWeakObjectPtr<AHurlingPlayer> HomeChaser;
	TWeakObjectPtr<AHurlingPlayer> AwayChaser;
};
