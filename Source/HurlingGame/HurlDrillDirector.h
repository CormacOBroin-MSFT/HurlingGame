#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlDrillDirector.generated.h"

class AHurlingPlayer;
class AHurlingPracticeController;

/** The FirstTouch, Contact and Solo drills: their roster (teammate, defenders, keeper), rep reset and drill AI. */
UCLASS(Within=HurlingPracticeMode)
class UHurlDrillDirector final : public UHurlModeDirector
{
	GENERATED_BODY()

public:
	virtual void TickActivity(float DeltaSeconds) override;
	bool SpawnDrillPlayers();
	/** The drill half of ResetDrill, called by the mode's ResetDrill shell. */
	void ResetRep(AHurlingPracticeController& Controller, bool bDefending);
	bool IsClearanceComing() const;
	AHurlingPlayer* GetTeammate(const AHurlingPlayer& Player) const;
	AHurlingPlayer* GetKeeper() const { return Keeper; }
	const TArray<TObjectPtr<AHurlingPlayer>>& GetDefenders() const { return Defenders; }
	AHurlingPlayer* GetTeammateActor() const { return Teammate; }
	/** The nearest drill defender to Position (in front of Facing when given); Preferred gets a 120 cm head start. */
	AHurlingPlayer* ClosestDefender(const FVector& Position, const FVector& Facing = FVector::ZeroVector,
		const AHurlingPlayer* Preferred = nullptr) const;
	/** ResetMatch's drill writes. */
	void ResetForMatch();
	/** OnCollection's rival write. */
	void NoteRivalCollected() { RivalCarryTime = 0.f; }

	// Test seams (read-only)
	bool IsRepStarted() const { return bRepStarted; }
	bool IsRepEngaged() const { return bRepEngaged; }
	float GetRivalCarryTime() const { return RivalCarryTime; }

private:
	/** DestroyOtherPlayers (mode) destroys and clears the roster. */
	friend class AHurlingPracticeMode;

	void TickSupport(AHurlingPlayer& Runner, const AHurlingPlayer& Controlled, float DeltaSeconds);
	void TickDefenders(float DeltaSeconds);
	void TickKeeper(float DeltaSeconds);
	bool TickFirstTouch(float DeltaSeconds, const AHurlingPlayer& Controlled);

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Teammate;

	UPROPERTY()
	TArray<TObjectPtr<AHurlingPlayer>> Defenders;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Keeper;

	bool bRepStarted = false;
	bool bRepEngaged = false;
	TWeakObjectPtr<AHurlingPlayer> PressingDefender;
	float RivalCarryTime = 0.f;
	float KeeperShotAge = 0.f;
	double KeeperSetY = 0.0;
};
