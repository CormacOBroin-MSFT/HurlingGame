#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlPlayResolver.generated.h"

/** Ball, pass, contact and keeper-read services shared by the match and the drills. */
UCLASS(Within=HurlingPracticeMode)
class UHurlPlayResolver final : public UHurlModeService
{
	GENERATED_BODY()

public:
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
	/** The defending keeper's read of the current shot: where he stood when it was struck, and when. */
	struct FKeeperShotRead
	{
		TWeakObjectPtr<AHurlingPlayer> Keeper;
		double StruckAt = 0.0;
		double KeeperY = 0.0;
		bool bOpen = false;
	};

	// The mode's facade forwards these (same signatures and defaults).
	void OnScore(bool bGoal = false, double ScoringEnd = 1.0);
	AHurlingPlayer* FindBestAIPassTarget(const AHurlingPlayer& Passer, double& OutScore, const FVector& PreferredDir = FVector::ZeroVector) const;
	AHurlingPlayer* FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;
	void LinkPass(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, bool bHandPass);
	AHurlingPlayer* FindThroughBallReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;
	void BeginPassRun(const AHurlingPlayer& Passer, AHurlingPlayer* Runner);
	void LaunchThroughBall(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, float Power, EHurlPassAssist Assist);
	void LaunchLob(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction);
	bool IsPlannedRunActive(const AHurlingPlayer& Runner) const;
	void TickPlannedRun(AHurlingPlayer& Runner, float DeltaSeconds);
	void ClearPlannedRun() { PlannedRun = {}; }
	FHurlPassErrorSample SampleMatchStrikeError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, bool bHandPass, bool bOffSolo, bool bAllowMishit);
	FHurlPassErrorSample SampleMatchPassError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, EHurlPassKind Kind, bool bOffSolo);
	FHurlStrikeErrorSample SampleMatchShotError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, EHurlStrikeKind Kind, float Charge, bool bOffSolo);
	AHurlingPlayer* GetDefendingKeeper(const AHurlingPlayer& Shooter) const;
	void BeginShotKeeperRead(const AHurlingPlayer& Shooter);
	bool CanSwitchHurler(const AHurlingPlayer& Current) const;
	AHurlingPlayer* FindSwitchTarget(const AHurlingPlayer& Current, const FVector& Aim = FVector::ZeroVector) const;
	void OnCollection(AHurlingPlayer& Collector, EHurlReceptionKind ReceptionKind = EHurlReceptionKind::CleanCatch,
		bool bArrivedInAir = false, float ArrivalHeightCm = 0.f);
	void ResolveContact(AHurlingPlayer& Initiator, HurlingPractice::EContact Action, const FVector& Approach);
	double GetNearestOpponentDistanceCm(const AHurlingPlayer& Player, const FVector& From) const;
	EHurlTackleBallState GetBallTackleState() const;
	bool ContestFlight(const FVector& Previous, const FVector& Current);
	AHurlingPlayer* NearestMatchPlayer(bool bHome, const FVector& Position, const AHurlingPlayer* Skip = nullptr,
		const FVector& Facing = FVector::ZeroVector, bool bIncludeKeeper = false) const;
	FVector PuckOutContestPoint() const;
	/** ResetMatch's resolver writes: the pass run target, the planned run and the keeper read. */
	void ResetForMatch();
	/** A drill rep's resolver writes: the planned run and the keeper read. */
	void ResetForRep();
	const FVector& GetPassRunTarget() const { return PassRunTarget; }
	const FPlannedRun& GetPlannedRun() const { return PlannedRun; }
	const FKeeperShotRead& GetKeeperRead() const { return KeeperRead; }

private:
	FHurlPassFlightEnv GetPassFlightEnv() const;
	FHurlPassRunner MakePassRunner(const AHurlingPlayer& Runner, const AHurlingPlayer& Passer, EHurlPassKind Kind) const;
	/** Strikes a through ball or lob (error in matches), names its receiver and plans his run to meet it. */
	void ReleasePlannedPass(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FHurlPassSolution& Solution, EHurlPassKind Kind);
	FHurlPassErrorContext MakePassErrorContext(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
		double DistanceCm, bool bHandPass, bool bOffSolo, bool bAllowMishit) const;
	/** A tackle pressed at a carrier in reach that met nothing (he got out of reach, or struck or passed first): a counted miss. */
	void ResolveMissedTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Target, EHurlTackleKind Kind, const TCHAR* Note);
	/** The [Tackle] log line every tackle attempt writes (the sim's tackle breakdown). */
	void LogTackleAttempt(const AHurlingPlayer& Initiator, const FHurlTackleContext& Ctx, const FHurlTackleResult& Result,
		const TCHAR* Note) const;
	/** Applies a resolved tackle: the ball, both players, the whistle, feedback, stats and the tackle replay. */
	void ApplyTackleResult(AHurlingPlayer& Initiator, AHurlingPlayer& Opponent, const FHurlTackleContext& Ctx,
		const FHurlTackleResult& Result, bool bOnCarrier);
	/** The opponent a challenge from Initiator would meet: in front of him and within Reach (cm), or null. */
	AHurlingPlayer* FindChallengedOpponent(const AHurlingPlayer& Initiator, double Reach) const;

	FVector PassRunTarget = FVector::ZeroVector;
	FPlannedRun PlannedRun;
	FKeeperShotRead KeeperRead;
};
