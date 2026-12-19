#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameStateBase.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPractice.h"
#include "HurlingGameState.generated.h"

class AHurlingPitch;
class AHurlingPlayer;
class AHurlingPortraitRig;
class AHurlingSliotar;

/** A goal or point (or a reset clearing a non-zero score) for one side; Score is that side's new score. */
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnHurlScoreChanged, bool /*bHome*/, const HurlingMatch::FScore& /*Score*/, bool /*bGoal*/);
/** The derived match phase changed (HurlMatchRules::DerivePhase over the activity and the restart). */
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnHurlPhaseChanged, EHurlMatchPhase /*Old*/, EHurlMatchPhase /*New*/);

/**
 * The match as everyone else sees it: activity and phase, options, half, clock, scores, the restart and set piece, both
 * squads, the carry ledger, the venue actors, the score banner and the drill rep. Passive: it never ticks and holds no RNG.
 * Only AHurlingPracticeMode (the authority) writes it. Phase-changing writes are atomic: inside an FHurlPhaseBatch the
 * events wait until the outermost batch ends, so listeners never see a half-applied transition. Listeners must be read-only.
 */
UCLASS()
class AHurlingGameState final : public AGameStateBase
{
	GENERATED_BODY()

public:
	AHurlingGameState();

	FOnHurlScoreChanged OnScoreChanged;
	FOnHurlPhaseChanged OnPhaseChanged;

	// ---- Activity and phase ----
	EPracticeDrill GetActivity() const { return Drill; }
	EHurlMatchPhase GetPhase() const { return CurrentPhase; }
	bool IsSetup() const { return Drill == EPracticeDrill::Setup; }
	bool IsContactDrill() const { return !IsSetup() && Drill != EPracticeDrill::Solo; }
	bool IsFirstTouchDrill() const { return Drill == EPracticeDrill::FirstTouch; }
	bool IsMatch() const { return Drill == EPracticeDrill::Match; }
	bool IsBeAPro() const { return IsMatch() && MatchOptions.bBeAPro; }
	bool IsRepFinished() const { return RepResult != nullptr; }
	bool IsPlayStopped() const { return IsSetup() || IsRepFinished() || (IsMatch() && MatchRestart != HurlingMatch::ERestart::None); }

	// ---- Options, half and clock ----
	const HurlingMatch::FOptions& GetMatchOptions() const { return MatchOptions; }
	int32 GetMatchHalf() const { return MatchHalf; }
	float GetMatchTimeLeft() const { return MatchTimeLeft; }
	float GetMatchHalfLength() const { return MatchHalfLength; }
	double AttackEnd(bool bHome) const;
	/** The ball's wind clock: world time, or time since the sim's match start while a sim match runs. */
	double GetBallWindTime() const;

	// ---- Score ----
	const HurlingMatch::FScore& GetScore(bool bHome) const { return bHome ? HomeScore : AwayScore; }

	// ---- Restart and set piece ----
	HurlingMatch::ERestart GetRestart() const { return MatchRestart; }
	const FVector& GetRestartAt() const { return RestartAt; }
	bool IsHomeRestart() const { return bHomeRestarts; }
	float GetRestartTimeLeft() const { return RestartTime; }
	const FString& GetMatchMessage() const { return MatchMessage; }
	/** The set piece whose taker now holds the sliotar, or None. */
	HurlingMatch::ERestart GetReadySetPiece() const;
	bool IsSetPieceTaker(const AHurlingPlayer& Player) const;
	TOptional<FVector> GetGroundSetPiece(const AHurlingPlayer& Player) const;
	const TOptional<FVector>& GetPuckOutOrigin() const { return PuckOutOrigin; }
	bool CanPlayPuckOut(const AHurlingPlayer& Player, const FVector& At) const;

	// ---- Squads (order is shirt order; the human's default pawn is home #11) ----
	const TArray<TObjectPtr<AHurlingPlayer>>& GetTeam(bool bHome) const { return bHome ? HomeTeam : AwayTeam; }

	// ---- Carry ledger ----
	const HurlingMatch::FCarry& GetCarry() const { return MatchCarry; }
	const AHurlingPlayer* GetLedgerCarrier() const { return LastMatchCarrier.Get(); }
	float GetCarryFraction() const;
	/** Legal hurley-to-hand returns left for this carrier in a match; INDEX_NONE outside a match (unlimited). */
	int32 GetHandReturnsLeft(const AHurlingPlayer& Player) const;

	// ---- Venue actors (spawned by the mode in InitGame) ----
	AHurlingSliotar* GetSliotar() const { return Sliotar; }
	AHurlingPitch* GetPitch() const { return Pitch; }
	AHurlingPortraitRig* GetPortraitRig() const { return PortraitRig; }

	// ---- Presentation and drill rep ----
	const FString& GetScoreBannerText() const { return ScoreBannerText; }
	float GetScoreBannerRemaining() const { return ScoreBannerRemaining; }
	FColor GetScoreBannerColor() const { return ScoreBannerColor; }
	const TCHAR* GetRepResult() const { return RepResult; }
	float GetRepTimeLeft() const { return RepTimeLeft; }
	const HurlingPractice::FContest& GetContest() const { return Contest; }

private:
	friend class AHurlingPracticeMode;
	friend class UHurlDrillDirector;
	friend class UHurlPlayResolver;
	friend class UHurlProDirector;
	friend class UHurlMatchDirector;
	friend struct FHurlPhaseBatch;

	void SetActivity(EPracticeDrill NewActivity);
	void SetRestart(HurlingMatch::ERestart NewRestart);
	void AddScore(bool bHome, bool bGoal);
	void ResetScores();
	/** Recomputes the phase silently (the initial push, before anyone listens). */
	void SyncPhase();
	/** Outside a batch: settles the phase, then flushes queued score events, then the phase event if the phase changed. */
	void Commit();

	EPracticeDrill Drill = EPracticeDrill::Match;
	EHurlMatchPhase CurrentPhase = EHurlMatchPhase::Live;
	int32 BatchDepth = 0;
	TArray<TPair<bool, bool>, TInlineAllocator<4>> PendingScoreEvents;

	HurlingMatch::FOptions MatchOptions;
	int32 MatchHalf = 1;
	float MatchTimeLeft = HurlingMatch::HalfSeconds;
	float MatchHalfLength = HurlingMatch::HalfSeconds;
	TOptional<float> PreSimHalfLength;
	double SimMatchStart = 0.0;

	HurlingMatch::FScore HomeScore;
	HurlingMatch::FScore AwayScore;

	HurlingMatch::ERestart MatchRestart = HurlingMatch::ERestart::None;
	float RestartTime = 0.f;
	FVector RestartAt = FVector::ZeroVector;
	bool bHomeRestarts = false;
	FString MatchMessage;
	HurlingMatch::ERestart ReadySetPiece = HurlingMatch::ERestart::None;
	TWeakObjectPtr<AHurlingPlayer> SetPieceTaker;
	TOptional<FVector> GroundSetPiece;
	TOptional<FVector> PuckOutOrigin;

	UPROPERTY()
	TArray<TObjectPtr<AHurlingPlayer>> HomeTeam;

	UPROPERTY()
	TArray<TObjectPtr<AHurlingPlayer>> AwayTeam;

	HurlingMatch::FCarry MatchCarry;
	TWeakObjectPtr<AHurlingPlayer> LastMatchCarrier;
	FVector PreviousCarryPosition = FVector::ZeroVector;

	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<AHurlingPitch> Pitch;

	UPROPERTY()
	TObjectPtr<AHurlingPortraitRig> PortraitRig;

	FString ScoreBannerText;
	float ScoreBannerRemaining = 0.f;
	FColor ScoreBannerColor = FColor(33, 99, 123);

	float RepTimeLeft = 30.f;
	const TCHAR* RepResult = nullptr;
	HurlingPractice::FContest Contest;
};

/** Scoped atomic transition: phase and score events raised inside wait until the outermost batch ends. Null-safe. */
struct FHurlPhaseBatch
{
	explicit FHurlPhaseBatch(AHurlingGameState* InState);
	~FHurlPhaseBatch();
	FHurlPhaseBatch(const FHurlPhaseBatch&) = delete;
	FHurlPhaseBatch& operator=(const FHurlPhaseBatch&) = delete;

private:
	AHurlingGameState* State;
};
