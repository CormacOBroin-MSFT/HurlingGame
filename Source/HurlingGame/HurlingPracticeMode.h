#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "HurlAITuning.h"
#include "HurlBeAProTuning.h"
#include "HurlPassingTuning.h"
#include "HurlStrikeTuning.h"
#include "HurlTackleTuning.h"
#include "HurlingMatch.h"
#include "HurlingPracticeMode.generated.h"

class AHurlingPitch;
class AHurlingPlayer;
class AHurlingPortraitRig;
class AHurlingPracticeController;
class AHurlingSliotar;
enum class EHurlerRole : uint8;
enum class EPracticeDrill : uint8 { Setup, FirstTouch, Contact, Solo, Match };

UCLASS()
class AHurlingPracticeMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AHurlingPracticeMode();
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void RestartPlayer(AController* NewPlayer) override;
	AHurlingSliotar* GetSliotar() const { return Sliotar; }
	AHurlingPitch* GetPitch() const { return Pitch; }
	AHurlingPortraitRig* GetPortraitRig() const { return PortraitRig; }
	const FString& GetScoreBannerText() const { return ScoreBannerText; }
	float GetScoreBannerRemaining() const { return ScoreBannerRemaining; }
	FColor GetScoreBannerColor() const { return ScoreBannerColor; }
	bool IsSetup() const { return Drill == EPracticeDrill::Setup; }
	bool IsContactDrill() const { return !IsSetup() && Drill != EPracticeDrill::Solo; }
	bool IsFirstTouchDrill() const { return Drill == EPracticeDrill::FirstTouch; }
	bool IsMatch() const { return Drill == EPracticeDrill::Match; }
	bool IsRepFinished() const { return RepResult != nullptr; }
	bool IsPlayStopped() const { return IsSetup() || IsRepFinished() || (IsMatch() && MatchRestart != HurlingMatch::ERestart::None); }
	const TCHAR* GetRepResult() const { return RepResult; }
	float GetRepTimeLeft() const { return RepTimeLeft; }
	bool IsClearanceComing() const;
	const HurlingPractice::FContest& GetContest() const { return Contest; }
	AHurlingPlayer* GetTeammate(const AHurlingPlayer& Player) const;
	const TArray<TObjectPtr<AHurlingPlayer>>& GetDefenders() const { return Defenders; }
	AHurlingPlayer* GetKeeper() const;
	double AttackEnd(bool bHome) const { return !IsMatch() || bHome == (MatchHalf == 1) ? 1.0 : -1.0; }
	const TArray<TObjectPtr<AHurlingPlayer>>& GetMatchTeam(bool bHome) const { return bHome ? HomeTeam : AwayTeam; }
	const HurlingMatch::FScore& GetMatchScore(bool bHome) const { return bHome ? HomeScore : AwayScore; }
	const HurlingMatch::FOptions& GetMatchOptions() const { return MatchOptions; }
	int32 GetMatchHalf() const { return MatchHalf; }
	float GetMatchTimeLeft() const { return MatchTimeLeft; }
	float GetMatchHalfLength() const { return MatchHalfLength; }
	HurlingMatch::ERestart GetMatchRestart() const { return MatchRestart; }
	/** Test hook: takes a pending match restart now, as the match does after its delay, so play is live. */
	void TakePendingMatchRestartForTest(AHurlingPracticeController& Controller)
	{
		if (IsMatch() && MatchRestart != HurlingMatch::ERestart::None)
		{
			TakeMatchRestart(Controller);
		}
	}
	const TCHAR* GetMatchMessage() const { return *MatchMessage; }
	float GetCarryFraction() const;
	/** Legal hurley-to-hand returns left for this carrier in a match; INDEX_NONE outside a match (unlimited). */
	int32 GetHandReturnsLeft(const AHurlingPlayer& Player) const;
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
	HurlingMatch::ERestart GetReadySetPiece() const;
	bool IsSetPieceTaker(const AHurlingPlayer& Player) const;
	TOptional<FVector> GetGroundSetPiece(const AHurlingPlayer& Player) const;
	bool CanPlayPuckOut(const AHurlingPlayer& Player, const FVector& At) const;
	bool CanCollectMatchBall(const AHurlingPlayer& Player) const;
	void ObserveMatchBall(const FVector& Previous, const FVector& Current);
	void ReleaseMatchSetPiece(AHurlingPlayer& Player, const FVector& Origin);
	AHurlingPlayer* FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;
	/** Through-ball target lock (Assisted / Semi): the best runner in the stick direction, or null. */
	AHurlingPlayer* FindThroughBallReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;
	AHurlingPlayer* FindBestAIPassTarget(const AHurlingPlayer& Passer, double& OutScore, const FVector& PreferredDir = FVector::ZeroVector) const;
	void SetMatchDifficulty(HurlingMatch::EDifficulty NewDifficulty) { MatchOptions.Difficulty = NewDifficulty; }
	FRandomStream& GetMatchAIRng() { return MatchAIRng; }
	void SeedMatchAIRng(int32 Seed) { MatchAIRng.Initialize(Seed); }

	// ---- Phase 7: Be a Pro ----
	/** The human plays one fixed home hurler (MatchOptions.ProShirt) for the whole match. */
	bool IsBeAPro() const { return IsMatch() && MatchOptions.bBeAPro; }
	/** Sets Be a Pro and the hurler (an outfield shirt). A match in progress restarts in the new mode; a drill starts a match. */
	void SetBeAPro(AHurlingPracticeController& Controller, bool bEnable, int32 ShirtNumber);
	AHurlingPlayer* GetProHurler() const;
	bool IsProHurler(const AHurlingPlayer& Player) const { return IsBeAPro() && GetProHurler() == &Player; }
	/** A off the ball in Be a Pro: the pro calls for the sliotar. False when no call is made (play stopped, cooldown). */
	bool CallForPass(AHurlingPlayer& Caller);
	struct FProCall
	{
		TWeakObjectPtr<AHurlingPlayer> Caller;
		/** The teammate on the ball who heard it (he looked round at the caller). */
		TWeakObjectPtr<AHurlingPlayer> Listener;
		double PressedAt = -100.0;
		double HeardAt = -1.0;
		double AnsweredAt = -1.0;
		/** Live while unheard for UHurlBeAProTuning::CallWindowSec, then once heard until the carrier's next real pass
		 *  decision (CallHeardMaxSec at most): the carrier weighs the caller as if he had just scanned him. */
		bool bActive = false;
		/** The listener still has the sliotar and has not played it elsewhere. */
		bool bAwaitingAnswer = false;
		/** The listener's pass decision picked the caller (his wind-up is under way). */
		bool bPassChosen = false;
		bool bAnswered = false;
	};
	const FProCall& GetProCall() const { return ProCall; }
	/** True while Candidate's call is live and Passer, a teammate within hearing range, would weigh it. */
	bool IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const;
	/** The AI carrier ran a real pass decision (passing was open to him): a call he heard is spent unless he chose the caller. */
	void NoteProCallDecision(const AHurlingPlayer& Carrier, const AHurlingPlayer* PassedTo);
	struct FProIndicator
	{
		/** Where the pro's role wants him off the ball (the AI teammates' shape slot for his shirt). */
		FVector Target = FVector::ZeroVector;
		double DistanceCm = 0.0;
		bool bValid = false;
		/** Shown while he is off the ball, out of position (with hysteresis) and not in the play. */
		bool bVisible = false;
	};
	const FProIndicator& GetProIndicator() const { return ProIndicator; }
	const FHurlProStats& GetProStats() const { return ProStats; }
	float GetProRating() const;
	/** The shape slot of a hurler (team index) for the current ball and possession, without marking. */
	FVector GetRoleSpot(bool bHome, int32 Index) const;

	void SetDrill(AHurlingPracticeController& Controller, EPracticeDrill NewDrill);
	void AdjustMatchOption(HurlingMatch::ESetupRow Row, int32 Direction);
	void StartSelectedMatch(AHurlingPracticeController& Controller);
	bool StartSimMatch(float SimHalfSeconds, const FVector2D& ThrowInOffset, int32 Seed = 120600);
	void StopSimMatch();
	double GetBallWindTime() const;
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
	virtual void Tick(float DeltaSeconds) override;
	bool SpawnDrillPlayers();
	AHurlingPlayer* SpawnHurler(const FTransform& Transform, EHurlerRole InRole, int32 ShirtNumber);
	void NotifyPlayer(const TCHAR* Cue) const;
	void TickSupport(AHurlingPlayer& Runner, const AHurlingPlayer& Controlled, float DeltaSeconds);
	AHurlingPlayer* ClosestDefender(const FVector& Position, const FVector& Facing = FVector::ZeroVector,
		const AHurlingPlayer* Preferred = nullptr) const;
	void TickDefenders(float DeltaSeconds);
	bool TickFirstTouch(float DeltaSeconds, const AHurlingPlayer& Controlled);
	void TickKeeper(float DeltaSeconds);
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

	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<AHurlingPitch> Pitch;

	UPROPERTY()
	TObjectPtr<AHurlingPortraitRig> PortraitRig;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Captain;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Teammate;

	UPROPERTY()
	TArray<TObjectPtr<AHurlingPlayer>> Defenders;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Keeper;

	UPROPERTY()
	TArray<TObjectPtr<AHurlingPlayer>> HomeTeam;

	UPROPERTY()
	TArray<TObjectPtr<AHurlingPlayer>> AwayTeam;

	UPROPERTY()
	TObjectPtr<USoundBase> WhistleSound;

	HurlingMatch::FScore HomeScore;
	HurlingMatch::FScore AwayScore;
	HurlingMatch::FOptions MatchOptions;
	HurlingMatch::ERestart MatchRestart = HurlingMatch::ERestart::None;
	HurlingMatch::ERestart ReadySetPiece = HurlingMatch::ERestart::None;
	float MatchTimeLeft = HurlingMatch::HalfSeconds;
	float MatchHalfLength = HurlingMatch::HalfSeconds;
	TOptional<float> PreSimHalfLength;
	FVector2D SimThrowIn = FVector2D::ZeroVector;
	double SimMatchStart = 0.0;
	int32 MatchHalf = 1;
	float RestartTime = 0.f;
	FVector RestartAt = FVector::ZeroVector;
	bool bHomeRestarts = false;
	float SetPieceTime = 0.f;
	TWeakObjectPtr<AHurlingPlayer> SetPieceTaker;
	TOptional<FVector> GroundSetPiece;
	TOptional<FVector> PuckOutOrigin;
	FString MatchMessage;
	TWeakObjectPtr<AHurlingPlayer> LastMatchCarrier;
	FVector PreviousCarryPosition = FVector::ZeroVector;
	HurlingMatch::FCarry MatchCarry;
	FRandomStream MatchAIRng;
	int32 MatchSeedValue = 120600;
	TWeakObjectPtr<AHurlingPlayer> HomeChaser;
	TWeakObjectPtr<AHurlingPlayer> AwayChaser;

	EPracticeDrill Drill = EPracticeDrill::Match;
	bool bRepStarted = false;
	float RepTimeLeft = 30.f;
	const TCHAR* RepResult = nullptr;
	bool bRepEngaged = false;
	HurlingPractice::FContest Contest;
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
	TWeakObjectPtr<AHurlingPlayer> PressingDefender;
	float RivalCarryTime = 0.f;
	float KeeperShotAge = 0.f;
	double KeeperSetY = 0.0;
	/** The defending keeper's read of the current shot: where he stood when it was struck, and when. */
	struct FKeeperShotRead
	{
		TWeakObjectPtr<AHurlingPlayer> Keeper;
		double StruckAt = 0.0;
		double KeeperY = 0.0;
		bool bOpen = false;
	};
	FKeeperShotRead KeeperRead;
	FString ScoreBannerText;
	float ScoreBannerRemaining = 0.f;
	FColor ScoreBannerColor = FColor(33, 99, 123);

	// Phase 7 Be a Pro state.
	FProCall ProCall;
	FProIndicator ProIndicator;
	FHurlProStats ProStats;
	FVector ProRoleTarget = FVector::ZeroVector;
	bool bProRoleTargetValid = false;
	/** The ledger's view of the last tick: the carrier, and a pass of the pro's still looking for a teammate. */
	TWeakObjectPtr<const AHurlingPlayer> ProObservedCarrier;
	bool bProPassPending = false;
};
