#pragma once

#include "CoreMinimal.h"
#include "HurlingPracticeMode.h"
#include "UObject/Object.h"
#include "HurlModeService.generated.h"

class AHurlingGameState;
class AHurlingPitch;
class AHurlingPlayer;
class AHurlingSliotar;
class UHurlDrillDirector;
class UHurlMatchDirector;
class UHurlPlayResolver;
class UHurlProDirector;
class UHurlTeamBrain;
enum class EHurlerRole : uint8;

/**
 * A part of AHurlingPracticeMode (the drill, match and Be a Pro directors and the play resolver): a plain UObject the mode
 * creates as a default subobject and binds in InitGameState. It has no tick of its own; it runs only inside a mode call.
 */
UCLASS(Abstract, Within=HurlingPracticeMode)
class UHurlModeService : public UObject
{
	GENERATED_BODY()

public:
	/** Called by AHurlingPracticeMode::InitGameState after the game-state cast; re-entrant. */
	void Bind(AHurlingGameState& InState);
	virtual UWorld* GetWorld() const override;

protected:
	AHurlingPracticeMode& GetMode() const { return *GetOuterAHurlingPracticeMode(); }

	UPROPERTY()
	TObjectPtr<AHurlingGameState> MatchState;

	/** The mode's sliotar and pitch (bound in InitGameState, never reassigned). */
	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<AHurlingPitch> Pitch;

	UPROPERTY()
	TObjectPtr<UHurlDrillDirector> DrillDirector;

	UPROPERTY()
	TObjectPtr<UHurlMatchDirector> MatchDirector;

	UPROPERTY()
	TObjectPtr<UHurlProDirector> ProDirector;

	UPROPERTY()
	TObjectPtr<UHurlPlayResolver> PlayResolver;

	UPROPERTY()
	TObjectPtr<UHurlTeamBrain> HomeBrain;

	UPROPERTY()
	TObjectPtr<UHurlTeamBrain> AwayBrain;

	/** The home or away team brain. */
	UHurlTeamBrain* GetTeamBrain(bool bHome) const;

	// Same-named forwarders to the mode, so moved bodies compile unchanged. Only this class may touch mode privates
	// (friendship is not inherited).
	bool IsSetup() const;
	bool IsContactDrill() const;
	bool IsFirstTouchDrill() const;
	bool IsMatch() const;
	bool IsBeAPro() const;
	bool IsPlayStopped() const;
	double AttackEnd(bool bHome) const;
	const TArray<TObjectPtr<AHurlingPlayer>>& GetMatchTeam(bool bHome) const;
	const HurlingMatch::FScore& GetMatchScore(bool bHome) const;
	HurlingMatch::ERestart GetReadySetPiece() const;
	bool IsSetPieceTaker(const AHurlingPlayer& Player) const;
	bool CanPlayPuckOut(const AHurlingPlayer& Player, const FVector& At) const;
	/** The human's hurler: read through the mode every time, never cached (RestartPlayer can change it). */
	AHurlingPlayer* GetCaptain() const;
	/** The mode's single AI stream (never copied). */
	FRandomStream& AIRng() const;
	float GetStrikeSkillFactor() const;
	void NotifyPlayer(const TCHAR* Cue) const;
	AHurlingPlayer* SpawnHurler(const FTransform& Transform, EHurlerRole InRole, int32 ShirtNumber) const;
	FVector GetBallWindAcceleration() const;
	USoundBase* GetWhistleSound() const;
	void DestroyOtherPlayers() const;
	int32 MatchSeed() const;
	void SetMatchSeed(int32 Seed) const;
	// Match and Be a Pro calls the resolver makes.
	void BeginMatchCarry(AHurlingPlayer* Carrier, EHurlPossessionStart Start) const;
	void AwardMatchFoul(const AHurlingPlayer& Offender, const FVector& At, const TCHAR* Reason, bool bAggressive = false) const;
	bool IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const;
	void RecordProTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Opponent, EHurlTackleOutcome Outcome) const;
	// Be a Pro reads.
	FHurlProState& ProLedger() const;
	AHurlingPlayer* GetProHurler() const;
	bool IsProHurler(const AHurlingPlayer& Player) const;
	// The planned run and keeper read the drill touches.
	bool IsPlannedRunActive(const AHurlingPlayer& Runner) const;
	void TickPlannedRun(AHurlingPlayer& Runner, float DeltaSeconds) const;
	const FVector& GetPassRunTarget() const;
	void ResetForRep() const;
};

/** A part that runs one kind of activity; the mode ticks the active one. */
UCLASS(Abstract)
class UHurlModeDirector : public UHurlModeService
{
	GENERATED_BODY()

public:
	/** Called only from AHurlingPracticeMode::Tick. */
	virtual void TickActivity(float DeltaSeconds) PURE_VIRTUAL(UHurlModeDirector::TickActivity, );
	/** Test seam: GFrameCounter at the last TickActivity entry (0 = never). Not read by gameplay. */
	uint64 GetLastTickFrame() const { return LastTickFrame; }

protected:
	/** Written as the first statement of each TickActivity override. */
	uint64 LastTickFrame = 0;
};
