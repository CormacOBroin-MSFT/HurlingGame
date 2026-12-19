#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlMatchDirector.generated.h"

class AHurlingPracticeController;

/** The match: lifecycle, restarts, set pieces, the boundary, carries and the match tick (it calls the team brains). */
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
	const AHurlingPlayer* GetChaser(bool bHome) const;

private:
	void PlaceMatchFormation(AHurlingPracticeController& Controller);
	void QueueMatchRestart(HurlingMatch::ERestart Restart, const FVector& Place, bool bHome, FString Message, float Delay = 1.f);
	void PrepareSetPiece(const AHurlingPlayer& Taker, const FVector& Mark);

	FVector2D SimThrowIn = FVector2D::ZeroVector;
	float SetPieceTime = 0.f;
};
