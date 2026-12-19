#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "HurlAITuning.h"
#include "HurlBeAProTuning.h"
#include "HurlLaunchOptions.h"
#include "HurlPassingTuning.h"
#include "HurlStrikeTuning.h"
#include "HurlTackleTuning.h"
#include "HurlingGameState.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPlayerState.h"
#include "HurlingPracticeMode.generated.h"

class AHurlingPitch;
class AHurlingPlayer;
class AHurlingPortraitRig;
class AHurlingPracticeController;
class AHurlingSliotar;
class UHurlDrillDirector;
class UHurlMatchDirector;
class UHurlModeDirector;
class UHurlPlayResolver;
class UHurlProDirector;
enum class EHurlerRole : uint8;

UCLASS()
class AHurlingPracticeMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AHurlingPracticeMode();
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void RestartPlayer(AController* NewPlayer) override;
	/** Hands the launch options and the venue actors InitGame staged to the game state (spawned after InitGame). */
	virtual void InitGameState() override;
	/** The match state (score, clock, restart, squads, carry ledger) this mode writes. Null only during InitGame. */
	AHurlingGameState* GetHurlingGameState() const { return MatchState; }
	AHurlingSliotar* GetSliotar() const { return Sliotar; }
	AHurlingPitch* GetPitch() const { return Pitch; }
	AHurlingPortraitRig* GetPortraitRig() const { return PortraitRig; }
	UHurlDrillDirector* GetDrillDirector() const { return DrillDirector; }
	UHurlMatchDirector* GetMatchDirector() const { return MatchDirector; }
	UHurlProDirector* GetProDirector() const { return ProDirector; }
	UHurlPlayResolver* GetPlayResolver() const { return PlayResolver; }
	/** The director the activity runs: none in Setup, the drill director in FirstTouch, Contact and Solo, the match director in a match. */
	UHurlModeDirector* GetActiveDirector() const;
	// RF2a: the state below lives on AHurlingGameState; these forward for the mode's existing callers.
	const FString& GetScoreBannerText() const { return MatchState->GetScoreBannerText(); }
	float GetScoreBannerRemaining() const { return MatchState->GetScoreBannerRemaining(); }
	FColor GetScoreBannerColor() const { return MatchState->GetScoreBannerColor(); }
	/** The activity; during InitGame (before the game state exists) the one parsed from the URL. */
	EPracticeDrill GetActivity() const { return MatchState ? MatchState->GetActivity() : PendingLaunch.Drill; }
	bool IsSetup() const { return GetActivity() == EPracticeDrill::Setup; }
	bool IsContactDrill() const { return !IsSetup() && GetActivity() != EPracticeDrill::Solo; }
	bool IsFirstTouchDrill() const { return GetActivity() == EPracticeDrill::FirstTouch; }
	bool IsMatch() const { return GetActivity() == EPracticeDrill::Match; }
	bool IsRepFinished() const { return MatchState->IsRepFinished(); }
	bool IsPlayStopped() const { return MatchState->IsPlayStopped(); }
	const TCHAR* GetRepResult() const { return MatchState->GetRepResult(); }
	float GetRepTimeLeft() const { return MatchState->GetRepTimeLeft(); }
	bool IsClearanceComing() const;
	const HurlingPractice::FContest& GetContest() const { return MatchState->GetContest(); }
	AHurlingPlayer* GetTeammate(const AHurlingPlayer& Player) const;
	const TArray<TObjectPtr<AHurlingPlayer>>& GetDefenders() const;
	AHurlingPlayer* GetKeeper() const;
	double AttackEnd(bool bHome) const { return MatchState->AttackEnd(bHome); }
	const TArray<TObjectPtr<AHurlingPlayer>>& GetMatchTeam(bool bHome) const { return MatchState->GetTeam(bHome); }
	const HurlingMatch::FScore& GetMatchScore(bool bHome) const { return MatchState->GetScore(bHome); }
	const HurlingMatch::FOptions& GetMatchOptions() const { return MatchState->GetMatchOptions(); }
	int32 GetMatchHalf() const { return MatchState->GetMatchHalf(); }
	float GetMatchTimeLeft() const { return MatchState->GetMatchTimeLeft(); }
	float GetMatchHalfLength() const { return MatchState->GetMatchHalfLength(); }
	HurlingMatch::ERestart GetMatchRestart() const { return MatchState->GetRestart(); }
	/** Test hook: takes a pending match restart now, as the match does after its delay, so play is live. */
	void TakePendingMatchRestartForTest(AHurlingPracticeController& Controller)
	{
		if (IsMatch() && MatchState->GetRestart() != HurlingMatch::ERestart::None)
		{
			TakeMatchRestart(Controller);
		}
	}
	/** Test hook: while frozen, the live match clock doesn't run down, so a long test can't reach half- or full-time. */
	void SetMatchClockFrozenForTest(bool bFrozen) { bMatchClockFrozenForTest = bFrozen; }
	bool IsMatchClockFrozenForTest() const { return bMatchClockFrozenForTest; }
	const TCHAR* GetMatchMessage() const { return *MatchState->GetMatchMessage(); }
	float GetCarryFraction() const { return MatchState->GetCarryFraction(); }
	/** Legal hurley-to-hand returns left for this carrier in a match; INDEX_NONE outside a match (unlimited). */
	int32 GetHandReturnsLeft(const AHurlingPlayer& Player) const { return MatchState->GetHandReturnsLeft(Player); }
	/** Phase 2 execution error for a match pass; off the solo it adds the skill-scaled sigma penalty. */
	FHurlPassErrorSample SampleMatchStrikeError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, bool bHandPass, bool bOffSolo, bool bAllowMishit);
	/** Phase 4 shot error (points and goals) for a match strike, from the hand or off the solo. */
	FHurlStrikeErrorSample SampleMatchShotError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, EHurlStrikeKind Kind, float Charge, bool bOffSolo);
	/** Phase 5 error for a match through ball or lob: the Phase 2.3 pass model with the kind's larger sigma, fixed draws. */
	FHurlPassErrorSample SampleMatchPassError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, EHurlPassKind Kind, bool bOffSolo);
	/** Striking and goalkeeping skill (0-1) from the selected difficulty, applied to both sides. */
	float GetStrikeSkillFactor() const;
	FVector GetBallWindAcceleration() const;
	/** The keeper defending against this shooter's strike, if any. */
	AHurlingPlayer* GetDefendingKeeper(const AHurlingPlayer& Shooter) const;
	/** Called as a shot leaves the hurley: the defending keeper's set position and the strike time start his read. */
	void BeginShotKeeperRead(const AHurlingPlayer& Shooter);
	HurlingMatch::ERestart GetReadySetPiece() const { return MatchState->GetReadySetPiece(); }
	bool IsSetPieceTaker(const AHurlingPlayer& Player) const { return MatchState->IsSetPieceTaker(Player); }
	TOptional<FVector> GetGroundSetPiece(const AHurlingPlayer& Player) const { return MatchState->GetGroundSetPiece(Player); }
	bool CanPlayPuckOut(const AHurlingPlayer& Player, const FVector& At) const { return MatchState->CanPlayPuckOut(Player, At); }
	bool CanCollectMatchBall(const AHurlingPlayer& Player) const;
	void ObserveMatchBall(const FVector& Previous, const FVector& Current);
	void ReleaseMatchSetPiece(AHurlingPlayer& Player, const FVector& Origin);
	AHurlingPlayer* FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;
	/** Through-ball target lock (Assisted / Semi): the best runner in the stick direction, or null. */
	AHurlingPlayer* FindThroughBallReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;
	AHurlingPlayer* FindBestAIPassTarget(const AHurlingPlayer& Passer, double& OutScore, const FVector& PreferredDir = FVector::ZeroVector) const;
	void SetMatchDifficulty(HurlingMatch::EDifficulty NewDifficulty) { MatchState->MatchOptions.Difficulty = NewDifficulty; }
	FRandomStream& GetMatchAIRng() { return MatchAIRng; }
	void SeedMatchAIRng(int32 Seed) { MatchAIRng.Initialize(Seed); }

	// ---- Phase 7: Be a Pro ----
	/** The human plays one fixed home hurler (MatchOptions.ProShirt) for the whole match. */
	bool IsBeAPro() const { return MatchState->IsBeAPro(); }
	/** Sets Be a Pro and the hurler (an outfield shirt). A match in progress restarts in the new mode; a drill starts a match. */
	void SetBeAPro(AHurlingPracticeController& Controller, bool bEnable, int32 ShirtNumber);
	AHurlingPlayer* GetProHurler() const;
	bool IsProHurler(const AHurlingPlayer& Player) const { return IsBeAPro() && GetProHurler() == &Player; }
	/** A off the ball in Be a Pro: the pro calls for the sliotar. False when no call is made (play stopped, cooldown). */
	bool CallForPass(AHurlingPlayer& Caller);
	using FProCall = FHurlProCall;
	const FProCall& GetProCall() const { return ProLedger().Call; }
	/** True while Candidate's call is live and Passer, a teammate within hearing range, would weigh it. */
	bool IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const;
	/** The AI carrier ran a real pass decision (passing was open to him): a call he heard is spent unless he chose the caller. */
	void NoteProCallDecision(const AHurlingPlayer& Carrier, const AHurlingPlayer* PassedTo);
	using FProIndicator = FHurlProIndicator;
	const FProIndicator& GetProIndicator() const { return ProLedger().Indicator; }
	/** Be a Pro ledger: on the human's AHurlingPlayerState (a mode scratch copy if there is no player state). */
	const FHurlProStats& GetProStats() const { return ProLedger().Stats; }
	float GetProRating() const;
	/** The shape slot of a hurler (team index) for the current ball and possession, without marking. */
	FVector GetRoleSpot(bool bHome, int32 Index) const;

	void SetDrill(AHurlingPracticeController& Controller, EPracticeDrill NewDrill);
	void AdjustMatchOption(HurlingMatch::ESetupRow Row, int32 Direction);
	void StartSelectedMatch(AHurlingPracticeController& Controller);
	bool StartSimMatch(float SimHalfSeconds, const FVector2D& ThrowInOffset, int32 Seed = 120600);
	void StopSimMatch();
	double GetBallWindTime() const { return MatchState->GetBallWindTime(); }
	void RecordMatchShot(const AHurlingPlayer& Player);
	void CycleDrill(AHurlingPracticeController& Controller);
	void ResetDrill(AHurlingPracticeController& Controller, bool bDefending);
	bool CanSwitchHurler(const AHurlingPlayer& Current) const;
	AHurlingPlayer* FindSwitchTarget(const AHurlingPlayer& Current, const FVector& Aim = FVector::ZeroVector) const;
	void SwitchSupport(AHurlingPracticeController& Controller, AHurlingPlayer* Preferred);
	void LinkPass(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, bool bHandPass);
	/** On the Y release: the locked runner starts (or carries on) his run before the ball is struck. */
	void BeginPassRun(const AHurlingPlayer& Passer, AHurlingPlayer* Runner);
	/** Strikes the through ball for the assist level and sends the receiver on a timed run to meet it in stride. */
	void LaunchThroughBall(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, float Power, EHurlPassAssist Assist);
	/** Strikes the LB + A lob onto (or ahead of) the receiver, or into space, at 40-55 degrees. */
	void LaunchLob(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction);
	void ResolveContact(AHurlingPlayer& Initiator, HurlingPractice::EContact Action, const FVector& Approach);
	/** Planar distance from From to the nearest opponent of Player (match or drill); a large value with none. */
	double GetNearestOpponentDistanceCm(const AHurlingPlayer& Player, const FVector& From) const;
	/** The sliotar's state for a tackle: the carrier's (InHand / OnHurley / StrikeToss), Airborne or Loose. */
	EHurlTackleBallState GetBallTackleState() const;
	bool ContestFlight(const FVector& Previous, const FVector& Current);
	void OnCollection(AHurlingPlayer& Collector, EHurlReceptionKind ReceptionKind = EHurlReceptionKind::CleanCatch,
		bool bArrivedInAir = false, float ArrivalHeightCm = 0.f);
	void OnScore(bool bGoal = false, double ScoringEnd = 1.0);

private:
	/** The parts reach the mode's private members only through UHurlModeService's forwarders. */
	friend class UHurlModeService;

	virtual void Tick(float DeltaSeconds) override;
	/** The human's Be a Pro ledger (his player state), or ScratchPro when there is no human player state. */
	FHurlProState& ProLedger() const;
	AHurlingPlayer* SpawnHurler(const FTransform& Transform, EHurlerRole InRole, int32 ShirtNumber);
	void NotifyPlayer(const TCHAR* Cue) const;
	bool SpawnMatchPlayers();
	void DestroyOtherPlayers();
	void ResetMatch(AHurlingPracticeController& Controller);
	void PlaceMatchFormation(AHurlingPracticeController& Controller);
	void TickMatch(float DeltaSeconds);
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
	/** Every match tick: keeps the human on the pro and runs the call window. */
	void TickBeAProControl(AHurlingPracticeController& Controller);
	/** Live play: the involvement ledger, the positioning time and the indicator. */
	void TickBeAProPlay(float DeltaSeconds);
	void ResetBeAProState();
	void RecordProTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Opponent, EHurlTackleOutcome Outcome);
	FVector PuckOutContestPoint() const;
	AHurlingPlayer* NearestMatchPlayer(bool bHome, const FVector& Position, const AHurlingPlayer* Skip = nullptr,
		const FVector& Facing = FVector::ZeroVector, bool bIncludeKeeper = false) const;
	void QueueMatchRestart(HurlingMatch::ERestart Restart, const FVector& Place, bool bHome, FString Message, float Delay = 1.f);
	void TakeMatchRestart(AHurlingPracticeController& Controller);
	void PrepareSetPiece(const AHurlingPlayer& Taker, const FVector& Mark);
	void AwardMatchFoul(const AHurlingPlayer& Offender, const FVector& At, const TCHAR* Reason, bool bAggressive = false);
	/** The opponent a challenge from Initiator would meet: in front of him and within Reach (cm), or null. */
	AHurlingPlayer* FindChallengedOpponent(const AHurlingPlayer& Initiator, double Reach) const;
	/** Applies a resolved tackle: the ball, both players, the whistle, feedback, stats and the tackle replay. */
	void ApplyTackleResult(AHurlingPlayer& Initiator, AHurlingPlayer& Opponent, const FHurlTackleContext& Ctx,
		const FHurlTackleResult& Result, bool bOnCarrier);
	/** A tackle pressed at a carrier in reach that met nothing (he got out of reach, or struck or passed first): a counted miss. */
	void ResolveMissedTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Target, EHurlTackleKind Kind, const TCHAR* Note);
	/** The [Tackle] log line every tackle attempt writes (the sim's tackle breakdown). */
	void LogTackleAttempt(const AHurlingPlayer& Initiator, const FHurlTackleContext& Ctx, const FHurlTackleResult& Result,
		const TCHAR* Note) const;
	void BeginMatchCarry(AHurlingPlayer* Carrier, EHurlPossessionStart Start);
	FHurlPassFlightEnv GetPassFlightEnv() const;
	FHurlPassErrorContext MakePassErrorContext(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, bool bHandPass, bool bOffSolo, bool bAllowMishit) const;
	FHurlPassRunner MakePassRunner(const AHurlingPlayer& Runner, const AHurlingPlayer& Passer, EHurlPassKind Kind) const;
	/** Strikes a through ball or lob (error in matches), names its receiver and plans his run to meet it. */
	void ReleasePlannedPass(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FHurlPassSolution& Solution, EHurlPassKind Kind);
	bool IsPlannedRunActive(const AHurlingPlayer& Runner) const;
	void TickPlannedRun(AHurlingPlayer& Runner, float DeltaSeconds);
	void ClearPlannedRun() { PlannedRun = {}; }
	/** A drill rep's reset of the planned run and the keeper read. */
	void ResetForRep();

	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<AHurlingPitch> Pitch;

	UPROPERTY()
	TObjectPtr<AHurlingPortraitRig> PortraitRig;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Captain;

	UPROPERTY()
	TObjectPtr<USoundBase> WhistleSound;

	/** InitGame's parse of the URL, held for InitGameState: the engine spawns the game state after InitGame. */
	FHurlLaunchOptions PendingLaunch;
	bool bLaunchPushed = false;

	UPROPERTY()
	TObjectPtr<AHurlingGameState> MatchState;

	UPROPERTY()
	TObjectPtr<UHurlDrillDirector> DrillDirector;

	UPROPERTY()
	TObjectPtr<UHurlMatchDirector> MatchDirector;

	UPROPERTY()
	TObjectPtr<UHurlProDirector> ProDirector;

	UPROPERTY()
	TObjectPtr<UHurlPlayResolver> PlayResolver;

	/** The Be a Pro ledger when there is no human player state (keeps every write path alive). */
	mutable FHurlProState ScratchPro;

	FVector2D SimThrowIn = FVector2D::ZeroVector;
	float SetPieceTime = 0.f;
	// A plain bool: not a UPROPERTY, not replicated, never saved. Only the strike overlay test sets it.
	bool bMatchClockFrozenForTest = false;
	FRandomStream MatchAIRng;
	int32 MatchSeedValue = 120600;
	TWeakObjectPtr<AHurlingPlayer> HomeChaser;
	TWeakObjectPtr<AHurlingPlayer> AwayChaser;

	FVector PassRunTarget = FVector::ZeroVector;
	/** The receiver's timed run for a through ball or lob: provisional from the Y release, then the meet on the struck ball. */
	struct FPlannedRun
	{
		TWeakObjectPtr<AHurlingPlayer> Runner;
		TWeakObjectPtr<const AHurlingPlayer> Passer;
		FVector RunDir = FVector::ForwardVector;
		float RunSpeedCmS = 0.f;
		FVector MeetPoint = FVector::ZeroVector;
		double MeetAt = 0.0;
		double StartedAt = 0.0;
		FVector DropPoint = FVector::ZeroVector;
		bool bLaunched = false;
		bool bLob = false;
	};
	FPlannedRun PlannedRun;
	/** The defending keeper's read of the current shot: where he stood when it was struck, and when. */
	struct FKeeperShotRead
	{
		TWeakObjectPtr<AHurlingPlayer> Keeper;
		double StruckAt = 0.0;
		double KeeperY = 0.0;
		bool bOpen = false;
	};
	FKeeperShotRead KeeperRead;

	// Phase 7 Be a Pro state.
	FVector ProRoleTarget = FVector::ZeroVector;
	bool bProRoleTargetValid = false;
	/** The ledger's view of the last tick: the carrier, and a pass of the pro's still looking for a teammate. */
	TWeakObjectPtr<const AHurlingPlayer> ProObservedCarrier;
	bool bProPassPending = false;
};
