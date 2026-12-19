#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind adversarial tests for RF2a (GameState, PlayerState, HurlMatchRules)
// Written strictly from rf2-plan.md (v2 changes overriding v1, RF2a scope only)
// without inspecting the implementation commit (8c50d4b).
//
// Spec ambiguities noted during authoring:
// 1. Header file names: the spec names HurlingGameTypes.h and HurlMatchRules.h
//    explicitly; HurlingGameState.h and HurlingPlayerState.h are inferred from
//    the class names AHurlingGameState and AHurlingPlayerState.
// 2. AHurlingPlayerState accessors: the spec lists bHomeSide, ControlledShirt,
//    ProStats, ProCall, ProIndicator and GetProRating(), but does not give the
//    exact getter signatures vs public fields. These tests assume idiomatic UE
//    getters matching the codebase: IsHomeSide(), GetControlledShirt(),
//    GetProStats(), GetProCall(), GetProIndicator(), GetProRating().
// 3. AHurlingGameState delegate members: the spec specifies native multicast
//    delegates OnScoreChanged(bool bHome, const FScore&, bool bGoal) and
//    OnPhaseChanged(EHurlMatchPhase Old, EHurlMatchPhase New), without stating
//    whether they are public fields or accessor methods. These tests assume
//    public delegate fields (GS->OnScoreChanged / GS->OnPhaseChanged).
// 4. HurlMatchRules::IsPuckOutClear(...) parameter list: the spec writes
//    IsPuckOutClear(...) and tests it "at 1299 and 1300 cm", without specifying
//    whether the pure rule takes 2 args (Origin, At) or includes match/side/
//    launcher booleans. These tests assume the pure 2-arg distance rule
//    HurlMatchRules::IsPuckOutClear(const FVector& Origin, const FVector& At).
// 5. HurlMatchRules::DecideBoundaryRestart / DecideFoulRestart return struct
//    and enum type names: the spec names the fields ({Kind, Restart, Place,
//    bHomeRestarts, Delay} and {Restart, Spot, bPenalty}) and Kind enumerators
//    (Sideline|Goal|Point|SixtyFive|Wide|HandPassNoScore) but not the C++ type
//    names. These tests use `auto` and `decltype(Decision.Kind)` to stay
//    agnostic to the type names while enforcing the exact field/enum contract.
// 6. DecideBoundaryRestart TouchIsHome parameter: the spec writes TouchIsHome?,
//    assumed here to be TOptional<bool> matching this codebase's convention.
// 7. AHurlingGameState::GetRestartState() / GetCarryLedger() / GetScoreBanner()
//    / GetDrillRep() struct field names are not listed verbatim in the spec, so
//    tests verify state authority through the explicitly named scalar/ref
//    getters (GetRestart, GetMatchMessage, GetCarryFraction, GetHandReturnsLeft,
//    GetReadySetPiece, IsSetPieceTaker, GetGroundSetPiece, IsPuckOutClear, etc.).
// 8. AHurlingGameState::GetMatchMessage() return type: assumed convertible to
//    FString (const TCHAR* or const FString&, matching Mode->GetMatchMessage()).
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HurlBeAProTuning.h"
#include "HurlHandlingTuning.h"
#include "HurlMatchRules.h"
#include "HurlingGameState.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPlayerState.h"
#include "HurlingPortraitRig.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF2a
{
	struct FNeonRF2aWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		AHurlingPlayerState* PlayerState = nullptr;
	};

	bool AcquireNeonRF2aWorld(FAutomationTestBase& Test, FNeonRF2aWorldHandles& Out)
	{
		if (!GEngine)
		{
			Test.AddError(TEXT("GEngine is unavailable."));
			return false;
		}
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* Candidate = Context.World();
			if (Candidate && Candidate->IsGameWorld() && Candidate->HasBegunPlay())
			{
				auto* Mode = Candidate->GetAuthGameMode<AHurlingPracticeMode>();
				auto* PC = Candidate->GetFirstPlayerController<AHurlingPracticeController>();
				if (Mode && PC)
				{
					Out.World = Candidate;
					Out.Mode = Mode;
					Out.Controller = PC;
					Out.GameState = Candidate->GetGameState<AHurlingGameState>();
					Out.PlayerState = PC->GetPlayerState<AHurlingPlayerState>();
					Test.TestNotNull(TEXT("World GameState is AHurlingGameState"), Out.GameState);
					Test.TestNotNull(TEXT("First PlayerController PlayerState is AHurlingPlayerState"), Out.PlayerState);
					return Out.GameState != nullptr && Out.PlayerState != nullptr;
				}
			}
		}
		Test.AddError(TEXT("Run this RF2a test in the game's standalone client (TestPitch?QuickMatch)."));
		return false;
	}

	/** RAII teardown guard: stops any sim match and restores Be a Pro settings, Captain, drill and controlled pawn. */
	class FNeonRF2aWorldRestoreGuard final
	{
	public:
		FNeonRF2aWorldRestoreGuard(AHurlingPracticeMode& InMode, AHurlingPracticeController& InController, const AHurlingGameState& InGS)
			: Mode(&InMode)
			, Controller(&InController)
			, OriginalCaptain(InGS.IsMatch() && InGS.GetTeam(true).Num() > 10
				? InGS.GetTeam(true)[10].Get()
				: Cast<AHurlingPlayer>(InController.GetPawn()))
			, OriginalPawn(Cast<AHurlingPlayer>(InController.GetPawn()))
			, OriginalDrill(InGS.GetActivity())
			, bOriginalBeAPro(InGS.GetMatchOptions().bBeAPro)
			, OriginalProShirt(InGS.GetMatchOptions().ProShirt)
		{
		}

		~FNeonRF2aWorldRestoreGuard()
		{
			Restore();
		}

		void Restore()
		{
			if (bRestored)
			{
				return;
			}
			bRestored = true;
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			if (!M || !PC)
			{
				return;
			}
			M->StopSimMatch();
			const HurlingMatch::FOptions& Current = M->GetMatchOptions();
			if (Current.bBeAPro != bOriginalBeAPro || Current.ProShirt != OriginalProShirt)
			{
				M->SetBeAPro(*PC, bOriginalBeAPro, OriginalProShirt);
			}
			if (AHurlingPlayer* Cap = OriginalCaptain.Get(); IsValid(Cap) && M->IsMatch()
				&& M->GetMatchTeam(true).Num() > 10 && M->GetMatchTeam(true)[10].Get() != Cap)
			{
				PC->SelectHurler(*Cap, false);
				M->RestartPlayer(PC);
			}
			M->SetDrill(*PC, OriginalDrill);
			if (AHurlingPlayer* Pawn = OriginalPawn.Get(); IsValid(Pawn) && PC->GetPawn() != Pawn)
			{
				PC->SelectHurler(*Pawn, false);
			}
		}

	private:
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPlayer> OriginalCaptain;
		TWeakObjectPtr<AHurlingPlayer> OriginalPawn;
		EPracticeDrill OriginalDrill = EPracticeDrill::Match;
		bool bOriginalBeAPro = false;
		int32 OriginalProShirt = 11;
		bool bRestored = false;
	};

	/** RAII guard for a transient UWorld used to exercise InitGame -> InitGameState in isolation. */
	class FNeonRF2aScratchWorldGuard final
	{
	public:
		explicit FNeonRF2aScratchWorldGuard(const TCHAR* Name)
		{
			World = UWorld::CreateWorld(EWorldType::Game, false, FName(Name));
		}

		~FNeonRF2aScratchWorldGuard()
		{
			if (World)
			{
				World->DestroyWorld(false);
				World = nullptr;
			}
		}

		UWorld* Get() const { return World; }

	private:
		UWorld* World = nullptr;
	};

	void ClearNeonRF2aPitch(AHurlingPracticeMode& Mode, const AHurlingPlayer* Keep)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && Other != Keep)
				{
					Other->ResetAt(FTransform(FVector(4200.0 + 150.0 * (Index++ % 16), bHome ? 3500.0 : -3500.0,
						HurlingPractice::CapsuleHalfHeight + 2.0)));
				}
			}
		}
	}

	/** Latent verifier for GameState authority across Stoppage, Live, scoring, attempts, squads and carry ledger. */
	class FNeonRF2aStateAuthorityCmd final : public IAutomationLatentCommand
	{
	public:
		FNeonRF2aStateAuthorityCmd(FAutomationTestBase& InTest, const FNeonRF2aWorldHandles& InHandles)
			: Test(InTest)
			, Mode(InHandles.Mode)
			, Controller(InHandles.Controller)
			, GameState(InHandles.GameState)
			, PlayerState(InHandles.PlayerState)
			, RestoreGuard(*InHandles.Mode, *InHandles.Controller, *InHandles.GameState)
			, Deadline(FPlatformTime::Seconds() + 25.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingGameState* GS = GameState.Get();
			AHurlingPlayerState* PS = PlayerState.Get();
			if (!M || !PC || !GS || !PS || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("StateAuthority latent command timed out or lost world actors."));
				return true;
			}

			switch (Step)
			{
			case 0:
			{
				// Actor counts & no-tick invariant on GameState.
				int32 GameStateCount = 0;
				for (TActorIterator<AGameStateBase> It(M->GetWorld()); It; ++It)
				{
					++GameStateCount;
				}
				int32 PlayerStateCount = 0;
				for (TActorIterator<APlayerState> It(M->GetWorld()); It; ++It)
				{
					++PlayerStateCount;
				}
				Test.TestEqual(TEXT("Exactly one GameState actor exists"), GameStateCount, 1);
				Test.TestEqual(TEXT("Exactly one PlayerState actor exists (no bot PlayerStates)"), PlayerStateCount, 1);
				Test.TestFalse(TEXT("GameState PrimaryActorTick.bCanEverTick is false"), GS->PrimaryActorTick.bCanEverTick);
				Test.TestFalse(TEXT("GameState actor tick is disabled"), GS->IsActorTickEnabled());

				// Venue refs match.
				Test.TestNotNull(TEXT("GS->GetSliotar() is non-null"), GS->GetSliotar());
				Test.TestNotNull(TEXT("GS->GetPitch() is non-null"), GS->GetPitch());
				Test.TestNotNull(TEXT("GS->GetPortraitRig() is non-null"), GS->GetPortraitRig());
				Test.TestEqual(TEXT("GS->GetSliotar() == Mode->GetSliotar()"), GS->GetSliotar(), M->GetSliotar());
				Test.TestEqual(TEXT("GS->GetPitch() == Mode->GetPitch()"), GS->GetPitch(), M->GetPitch());
				Test.TestEqual(TEXT("GS->GetPortraitRig() == Mode->GetPortraitRig()"), GS->GetPortraitRig(), M->GetPortraitRig());

				// Start a fresh match in team play.
				if (M->GetMatchOptions().bBeAPro)
				{
					M->SetBeAPro(*PC, false, M->GetMatchOptions().ProShirt);
				}
				M->SetDrill(*PC, EPracticeDrill::Setup);
				Test.TestEqual(TEXT("Setup activity on GS"), GS->GetActivity(), EPracticeDrill::Setup);
				Test.TestTrue(TEXT("GS->IsSetup() matches Mode->IsSetup()"), GS->IsSetup() && M->IsSetup());
				Test.TestEqual(TEXT("Setup phase on GS"), GS->GetPhase(), EHurlMatchPhase::Setup);

				M->SetDrill(*PC, EPracticeDrill::Match);
				Test.TestEqual(TEXT("Match activity on GS"), GS->GetActivity(), EPracticeDrill::Match);
				Test.TestTrue(TEXT("GS->IsMatch() matches Mode->IsMatch()"), GS->IsMatch() && M->IsMatch());
				Test.TestEqual(TEXT("Throw-in phase is Stoppage"), GS->GetPhase(), EHurlMatchPhase::Stoppage);
				Test.TestEqual(TEXT("Throw-in restart matches Mode"), GS->GetRestart(), M->GetMatchRestart());
				Test.TestEqual(TEXT("Throw-in restart is ThrowIn"), GS->GetRestart(), HurlingMatch::ERestart::ThrowIn);
				Test.TestEqual(TEXT("Match message matches Mode"), FString(GS->GetMatchMessage()), FString(M->GetMatchMessage()));
				Test.TestEqual(TEXT("Half is 1 on GS and Mode"), GS->GetMatchHalf(), 1);
				Test.TestEqual(TEXT("GS half == Mode half"), GS->GetMatchHalf(), M->GetMatchHalf());
				Test.TestEqual(TEXT("GS half length == Mode half length"), GS->GetMatchHalfLength(), M->GetMatchHalfLength());
				Test.TestEqual(TEXT("GS clock == Mode clock"), GS->GetMatchTimeLeft(), M->GetMatchTimeLeft());
				Test.TestEqual(TEXT("GS AttackEnd(home) == Mode AttackEnd(home)"), GS->AttackEnd(true), M->AttackEnd(true));
				Test.TestEqual(TEXT("GS AttackEnd(away) == Mode AttackEnd(away)"), GS->AttackEnd(false), M->AttackEnd(false));
				Test.TestEqual(TEXT("GS IsPlayStopped == Mode IsPlayStopped"), GS->IsPlayStopped(), M->IsPlayStopped());
				Test.TestEqual(TEXT("GS BallWindTime == Mode BallWindTime"), GS->GetBallWindTime(), M->GetBallWindTime());

				// Squads match in length and exact pointer order.
				for (const bool bHome : {true, false})
				{
					const auto& GSTeam = GS->GetTeam(bHome);
					const auto& ModeTeam = M->GetMatchTeam(bHome);
					Test.TestEqual(bHome ? TEXT("Home team has 15 players") : TEXT("Away team has 15 players"),
						GSTeam.Num(), HurlingMatch::TeamSize);
					Test.TestEqual(bHome ? TEXT("Home team count matches Mode") : TEXT("Away team count matches Mode"),
						GSTeam.Num(), ModeTeam.Num());
					const int32 Count = FMath::Min(GSTeam.Num(), ModeTeam.Num());
					for (int32 i = 0; i < Count; ++i)
					{
						if (GSTeam[i] != ModeTeam[i])
						{
							Test.AddError(FString::Printf(TEXT("Team mismatch at side=%d index=%d"), bHome ? 1 : 0, i));
							break;
						}
					}
				}
				Step = 1;
				return false;
			}
			case 1:
			{
				// Wait for throw-in delay to expire and transition to Live.
				if (GS->IsPlayStopped())
				{
					return false;
				}
				Test.TestEqual(TEXT("Live phase on GS"), GS->GetPhase(), EHurlMatchPhase::Live);
				Test.TestEqual(TEXT("GS restart is None when live"), GS->GetRestart(), HurlingMatch::ERestart::None);
				Test.TestEqual(TEXT("GS IsPlayStopped false when live"), GS->IsPlayStopped(), M->IsPlayStopped());

				// Verify carry ledger and hand returns match Mode on a live carrier.
				AHurlingSliotar* Ball = GS->GetSliotar();
				const auto& HomeTeam = GS->GetTeam(true);
				if (!Ball || HomeTeam.Num() <= 10 || !IsValid(HomeTeam[10]))
				{
					Test.AddError(TEXT("Missing ball or HomeTeam[10] during StateAuthority."));
					return true;
				}
				AHurlingPlayer* Carrier = HomeTeam[10].Get();
				ClearNeonRF2aPitch(*M, Carrier);
				Carrier->ResetAt(FTransform(FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*Carrier);

				// Record an attempt and verify score authority.
				M->RecordMatchShot(*Carrier);
				Test.TestEqual(TEXT("Home attempts == 1 on GS"), GS->GetScore(true).Attempts, 1);
				Test.TestEqual(TEXT("GS home attempts == Mode home attempts"), GS->GetScore(true).Attempts, M->GetMatchScore(true).Attempts);

				Test.TestEqual(TEXT("GS HandReturnsLeft == Mode HandReturnsLeft"),
					GS->GetHandReturnsLeft(*Carrier), M->GetHandReturnsLeft(*Carrier));
				Test.TestEqual(TEXT("GS CarryFraction == Mode CarryFraction"),
					GS->GetCarryFraction(), M->GetCarryFraction());

				// Force a home point via ObserveMatchBall and verify score + restart + phase authority.
				Ball->ClearHistory();
				Ball->PlaceLoose(FVector(0.0, 0.0, 100.0));
				Ball->MarkTouch(*Carrier);
				const double End = GS->AttackEnd(true);
				M->ObserveMatchBall(
					FVector(End * (HurlingPractice::GoalLine - 100.0), 0.0, HurlingPractice::CrossbarHeight + 120.0),
					FVector(End * (HurlingPractice::GoalLine + 100.0), 0.0, HurlingPractice::CrossbarHeight + 120.0));

				Test.TestEqual(TEXT("Home points == 1 on GS"), GS->GetScore(true).Points, 1);
				Test.TestEqual(TEXT("GS home score matches Mode"), GS->GetScore(true).Points, M->GetMatchScore(true).Points);
				Test.TestEqual(TEXT("GS home goals == 0"), GS->GetScore(true).Goals, 0);
				Test.TestEqual(TEXT("GS away score remains 0"), GS->GetScore(false).Total(), 0);
				Test.TestEqual(TEXT("GS restart after point is PuckOut"), GS->GetRestart(), HurlingMatch::ERestart::PuckOut);
				Test.TestEqual(TEXT("GS phase after point is Stoppage"), GS->GetPhase(), EHurlMatchPhase::Stoppage);
				Test.TestEqual(TEXT("GS restart == Mode restart"), GS->GetRestart(), M->GetMatchRestart());
				Test.TestEqual(TEXT("GS message == Mode message"), FString(GS->GetMatchMessage()), FString(M->GetMatchMessage()));
				return true;
			}
			default:
				return true;
			}
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingGameState> GameState;
		TWeakObjectPtr<AHurlingPlayerState> PlayerState;
		FNeonRF2aWorldRestoreGuard RestoreGuard;
		const double Deadline;
		int32 Step = 0;
	};

	/** Latent verifier for OnScoreChanged and OnPhaseChanged settled-state and exact-count contracts. */
	class FNeonRF2aEventsSettledCmd final : public IAutomationLatentCommand
	{
	public:
		FNeonRF2aEventsSettledCmd(FAutomationTestBase& InTest, const FNeonRF2aWorldHandles& InHandles)
			: Test(InTest)
			, Mode(InHandles.Mode)
			, Controller(InHandles.Controller)
			, GameState(InHandles.GameState)
			, RestoreGuard(*InHandles.Mode, *InHandles.Controller, *InHandles.GameState)
			, Deadline(FPlatformTime::Seconds() + 35.0)
		{
			BindDelegates(*InHandles.GameState);
		}

		~FNeonRF2aEventsSettledCmd() override
		{
			UnbindDelegates();
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingGameState* GS = GameState.Get();
			if (!M || !PC || !GS || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("EventsSettled latent command timed out or lost world actors."));
				return true;
			}

			switch (Step)
			{
			case 0:
			{
				// Start from Setup so SetDrill(Match) exercises the batched transition Setup -> Stoppage (never Live).
				if (M->GetMatchOptions().bBeAPro)
				{
					M->SetBeAPro(*PC, false, M->GetMatchOptions().ProShirt);
				}
				M->SetDrill(*PC, EPracticeDrill::Setup);
				PhaseLog.Reset();
				ScoreLog.Reset();
				bExpectNonThrowInRestart = false;

				M->SetDrill(*PC, EPracticeDrill::Match);
				Test.TestEqual(TEXT("SetDrill(Match) fires OnPhaseChanged exactly once"), PhaseLog.Num(), 1);
				if (PhaseLog.Num() >= 1)
				{
					Test.TestEqual(TEXT("SetDrill(Match) Old phase is Setup"), PhaseLog[0].Key, EHurlMatchPhase::Setup);
					Test.TestEqual(TEXT("SetDrill(Match) New phase is Stoppage (no transient Live)"), PhaseLog[0].Value, EHurlMatchPhase::Stoppage);
				}
				Test.TestEqual(TEXT("SetDrill(Match) from 0-0 fires zero OnScoreChanged"), ScoreLog.Num(), 0);
				PhaseLog.Reset();
				ScoreLog.Reset();
				Step = 1;
				return false;
			}
			case 1:
			{
				// Wait for ThrowIn TakeMatchRestart -> single Stoppage -> Live.
				if (GS->IsPlayStopped())
				{
					return false;
				}
				Test.TestEqual(TEXT("Throw-in TakeMatchRestart fires OnPhaseChanged once"), PhaseLog.Num(), 1);
				if (PhaseLog.Num() >= 1)
				{
					Test.TestEqual(TEXT("Throw-in Old phase is Stoppage"), PhaseLog[0].Key, EHurlMatchPhase::Stoppage);
					Test.TestEqual(TEXT("Throw-in New phase is Live"), PhaseLog[0].Value, EHurlMatchPhase::Live);
				}
				PhaseLog.Reset();
				ScoreLog.Reset();
				LiveFramesChecked = 0;
				Step = 2;
				return false;
			}
			case 2:
			{
				// Live frames with no state change must emit zero events.
				if (GS->IsPlayStopped())
				{
					// If an AI foul/score happened naturally during the idle check, skip straight to controlled score.
					PhaseLog.Reset();
					ScoreLog.Reset();
					Step = 3;
					return false;
				}
				if (++LiveFramesChecked < 30)
				{
					return false;
				}
				Test.TestEqual(TEXT("Zero OnPhaseChanged during steady live play"), PhaseLog.Num(), 0);
				Test.TestEqual(TEXT("Zero OnScoreChanged during steady live play"), ScoreLog.Num(), 0);

				// Shot attempt must NOT fire OnScoreChanged.
				const auto& HomeTeam = GS->GetTeam(true);
				AHurlingSliotar* Ball = GS->GetSliotar();
				if (!Ball || HomeTeam.Num() <= 10 || !IsValid(HomeTeam[10]))
				{
					Test.AddError(TEXT("Missing ball or HomeTeam[10] in EventsSettled."));
					return true;
				}
				M->RecordMatchShot(*HomeTeam[10]);
				Test.TestEqual(TEXT("RecordMatchShot fires zero OnScoreChanged"), ScoreLog.Num(), 0);

				// Force a home point: AddScore + QueueRestart must fire 1 OnScoreChanged + 1 OnPhaseChanged.
				Ball->ClearHistory();
				Ball->PlaceLoose(FVector(0.0, 0.0, 100.0));
				Ball->MarkTouch(*HomeTeam[10]);
				const double End = GS->AttackEnd(true);
				M->ObserveMatchBall(
					FVector(End * (HurlingPractice::GoalLine - 100.0), 0.0, HurlingPractice::CrossbarHeight + 120.0),
					FVector(End * (HurlingPractice::GoalLine + 100.0), 0.0, HurlingPractice::CrossbarHeight + 120.0));

				Test.TestEqual(TEXT("Point fires OnScoreChanged exactly once"), ScoreLog.Num(), 1);
				if (ScoreLog.Num() >= 1)
				{
					Test.TestTrue(TEXT("Point OnScoreChanged bHome is true"), ScoreLog[0].bHome);
					Test.TestFalse(TEXT("Point OnScoreChanged bGoal is false"), ScoreLog[0].bGoal);
					Test.TestEqual(TEXT("Point OnScoreChanged Points == 1"), ScoreLog[0].Score.Points, 1);
					Test.TestEqual(TEXT("Point OnScoreChanged Goals == 0"), ScoreLog[0].Score.Goals, 0);
				}
				Test.TestEqual(TEXT("Point fires OnPhaseChanged exactly once"), PhaseLog.Num(), 1);
				if (PhaseLog.Num() >= 1)
				{
					Test.TestEqual(TEXT("Point Old phase is Live"), PhaseLog[0].Key, EHurlMatchPhase::Live);
					Test.TestEqual(TEXT("Point New phase is Stoppage"), PhaseLog[0].Value, EHurlMatchPhase::Stoppage);
				}
				PhaseLog.Reset();
				ScoreLog.Reset();
				bExpectNonThrowInRestart = true;
				Step = 3;
				return false;
			}
			case 3:
			{
				// Wait for PuckOut TakeMatchRestart -> single Stoppage -> Live with ReadySetPiece already set.
				if (GS->IsPlayStopped())
				{
					return false;
				}
				bExpectNonThrowInRestart = false;
				Test.TestEqual(TEXT("PuckOut TakeMatchRestart fires OnPhaseChanged once"), PhaseLog.Num(), 1);
				if (PhaseLog.Num() >= 1)
				{
					Test.TestEqual(TEXT("PuckOut Old phase is Stoppage"), PhaseLog[0].Key, EHurlMatchPhase::Stoppage);
					Test.TestEqual(TEXT("PuckOut New phase is Live"), PhaseLog[0].Value, EHurlMatchPhase::Live);
				}
				Test.TestTrue(TEXT("Set-piece was already settled when PuckOut Stoppage->Live listener ran"), bSawSettledSetPieceInListener);

				// Now start a very short sim match to test score-reset broadcast + half-time + full-time.
				PhaseLog.Reset();
				ScoreLog.Reset();
				if (!M->StartSimMatch(1.2f, FVector2D::ZeroVector, 120600))
				{
					Test.AddError(TEXT("StartSimMatch failed in EventsSettled."));
					return true;
				}
				// Home had 0-1, Away had 0-0 -> ResetScores fires once for Home only.
				Test.TestEqual(TEXT("ResetScores fires once for non-zero side only"), ScoreLog.Num(), 1);
				if (ScoreLog.Num() >= 1)
				{
					Test.TestTrue(TEXT("ResetScores event is for Home"), ScoreLog[0].bHome);
					Test.TestEqual(TEXT("ResetScores home total is 0"), ScoreLog[0].Score.Total(), 0);
				}
				Test.TestEqual(TEXT("StartSimMatch ResetMatch fires Live->Stoppage once"), PhaseLog.Num(), 1);
				PhaseLog.Reset();
				ScoreLog.Reset();
				bSawHalfTimePhase = false;
				bSawHalfTimeToLive = false;
				Step = 4;
				return false;
			}
			case 4:
			{
				// Observe HalfTime -> Live (with Half == 2 settled inside listener) -> FullTime.
				for (const TPair<EHurlMatchPhase, EHurlMatchPhase>& Transition : PhaseLog)
				{
					if (Transition.Value == EHurlMatchPhase::HalfTime)
					{
						bSawHalfTimePhase = true;
					}
					if (Transition.Key == EHurlMatchPhase::HalfTime && Transition.Value == EHurlMatchPhase::Live)
					{
						bSawHalfTimeToLive = true;
					}
				}
				if (GS->GetPhase() != EHurlMatchPhase::FullTime)
				{
					return false;
				}
				Test.TestTrue(TEXT("Observed HalfTime phase event"), bSawHalfTimePhase);
				Test.TestTrue(TEXT("Observed HalfTime -> Live event"), bSawHalfTimeToLive);
				Test.TestTrue(TEXT("Half == 2 and clock == HalfLength inside HalfTime -> Live listener"), bHalfTwoSettledInListener);
				Test.TestEqual(TEXT("Final phase is FullTime"), GS->GetPhase(), EHurlMatchPhase::FullTime);
				return true;
			}
			default:
				return true;
			}
		}

	private:
		struct FScoreEventRecord
		{
			bool bHome = false;
			HurlingMatch::FScore Score;
			bool bGoal = false;
		};

		void BindDelegates(AHurlingGameState& GS)
		{
			PhaseHandle = GS.OnPhaseChanged.AddLambda([this](EHurlMatchPhase OldPhase, EHurlMatchPhase NewPhase)
			{
				AHurlingGameState* State = GameState.Get();
				Test.TestTrue(TEXT("OnPhaseChanged never fires when Old == New"), OldPhase != NewPhase);
				if (State)
				{
					Test.TestEqual(TEXT("GS->GetPhase() equals NewPhase inside listener"), State->GetPhase(), NewPhase);
					const EHurlMatchPhase Derived = HurlMatchRules::DerivePhase(State->GetActivity(), State->GetRestart());
					Test.TestEqual(TEXT("GS phase matches DerivePhase(activity, restart) inside listener"), NewPhase, Derived);

					if (OldPhase == EHurlMatchPhase::HalfTime && NewPhase == EHurlMatchPhase::Live)
					{
						bHalfTwoSettledInListener = (State->GetMatchHalf() == 2)
							&& FMath::IsNearlyEqual(State->GetMatchTimeLeft(), State->GetMatchHalfLength(), KINDA_SMALL_NUMBER);
					}
					if (bExpectNonThrowInRestart && OldPhase == EHurlMatchPhase::Stoppage && NewPhase == EHurlMatchPhase::Live)
					{
						bSawSettledSetPieceInListener = (State->GetReadySetPiece() != HurlingMatch::ERestart::None);
					}
				}
				PhaseLog.Emplace(OldPhase, NewPhase);
			});

			ScoreHandle = GS.OnScoreChanged.AddLambda([this](bool bHome, const HurlingMatch::FScore& Score, bool bGoal)
			{
				if (AHurlingGameState* State = GameState.Get())
				{
					const HurlingMatch::FScore& LiveScore = State->GetScore(bHome);
					Test.TestEqual(TEXT("OnScoreChanged sees committed Goals"), LiveScore.Goals, Score.Goals);
					Test.TestEqual(TEXT("OnScoreChanged sees committed Points"), LiveScore.Points, Score.Points);
				}
				ScoreLog.Add({bHome, Score, bGoal});
			});
		}

		void UnbindDelegates()
		{
			if (AHurlingGameState* GS = GameState.Get())
			{
				if (PhaseHandle.IsValid())
				{
					GS->OnPhaseChanged.Remove(PhaseHandle);
				}
				if (ScoreHandle.IsValid())
				{
					GS->OnScoreChanged.Remove(ScoreHandle);
				}
			}
			PhaseHandle.Reset();
			ScoreHandle.Reset();
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingGameState> GameState;
		FNeonRF2aWorldRestoreGuard RestoreGuard;
		FDelegateHandle PhaseHandle;
		FDelegateHandle ScoreHandle;
		TArray<TPair<EHurlMatchPhase, EHurlMatchPhase>> PhaseLog;
		TArray<FScoreEventRecord> ScoreLog;
		const double Deadline;
		int32 Step = 0;
		int32 LiveFramesChecked = 0;
		bool bExpectNonThrowInRestart = false;
		bool bSawSettledSetPieceInListener = false;
		bool bSawHalfTimePhase = false;
		bool bSawHalfTimeToLive = false;
		bool bHalfTwoSettledInListener = false;
	};
}

// =============================================================================
// 1. Authoritative GameState & PlayerState classes and state parity
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2a_StateAuthority, "HurlingGame.RF.NeonBlind.RF2a.StateAuthority",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2a_StateAuthority::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF2a::FNeonRF2aWorldHandles Handles;
	if (!HurlNeonBlindRF2a::AcquireNeonRF2aWorld(*this, Handles))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF2a::FNeonRF2aStateAuthorityCmd(*this, Handles));
	return true;
}

// =============================================================================
// 2. Init order: InitGame (no GameState yet) -> InitGameState exposes Pitch,
//    Sliotar and PortraitRig immediately on AHurlingGameState
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2a_InitOrder, "HurlingGame.RF.NeonBlind.RF2a.InitOrder",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2a_InitOrder::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF2a::FNeonRF2aScratchWorldGuard Scratch(TEXT("NeonRF2aInitOrderWorld"));
	UWorld* ScratchWorld = Scratch.Get();
	if (!TestNotNull(TEXT("Scratch UWorld created"), ScratchWorld))
	{
		return false;
	}

	AHurlingPracticeMode* Mode = ScratchWorld->SpawnActor<AHurlingPracticeMode>();
	if (!TestNotNull(TEXT("Spawned AHurlingPracticeMode"), Mode))
	{
		return false;
	}

	// Engine init order: InitGame runs BEFORE GameState is spawned.
	TestNull(TEXT("GameState is null before InitGame"), ScratchWorld->GetGameState());
	FString ErrorMessage;
	Mode->InitGame(TEXT("TestPitch"), TEXT("?QuickMatch?HalfSeconds=120"), ErrorMessage);
	TestTrue(TEXT("InitGame succeeded without error"), ErrorMessage.IsEmpty());

	AHurlingGameState* GS = ScratchWorld->SpawnActor<AHurlingGameState>();
	if (!TestNotNull(TEXT("Spawned AHurlingGameState"), GS))
	{
		return false;
	}

	// GameState must never spawn venue actors itself.
	TestNull(TEXT("GS->GetPitch() is null before InitGameState"), GS->GetPitch());
	TestNull(TEXT("GS->GetSliotar() is null before InitGameState"), GS->GetSliotar());
	TestNull(TEXT("GS->GetPortraitRig() is null before InitGameState"), GS->GetPortraitRig());
	TestFalse(TEXT("GS PrimaryActorTick.bCanEverTick is false"), GS->PrimaryActorTick.bCanEverTick);

	Mode->GameState = GS;
	ScratchWorld->SetGameState(GS);
	Mode->InitGameState();

	// Immediately after InitGameState, all three venue actors and launch options are on GameState.
	TestNotNull(TEXT("GS->GetPitch() available right after InitGameState"), GS->GetPitch());
	TestNotNull(TEXT("GS->GetSliotar() available right after InitGameState"), GS->GetSliotar());
	TestNotNull(TEXT("GS->GetPortraitRig() available right after InitGameState"), GS->GetPortraitRig());
	TestEqual(TEXT("GS->GetPitch() == Mode->GetPitch()"), GS->GetPitch(), Mode->GetPitch());
	TestEqual(TEXT("GS->GetSliotar() == Mode->GetSliotar()"), GS->GetSliotar(), Mode->GetSliotar());
	TestEqual(TEXT("GS->GetPortraitRig() == Mode->GetPortraitRig()"), GS->GetPortraitRig(), Mode->GetPortraitRig());
	TestEqual(TEXT("GS activity reflects InitGame options"), GS->GetActivity(), EPracticeDrill::Match);
	TestEqual(TEXT("GS half length reflects InitGame options"), GS->GetMatchHalfLength(), 120.f);
	return true;
}

// =============================================================================
// 3. URL options still give identical game setups through InitGame -> InitGameState
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2a_UrlOptions, "HurlingGame.RF.NeonBlind.RF2a.UrlOptions",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2a_UrlOptions::RunTest(const FString& Parameters)
{
	struct FUrlCase
	{
		const TCHAR* Name;
		const TCHAR* MapName;
		const TCHAR* Options;
		EPracticeDrill ExpectedDrill;
		float ExpectedHalfLength;
		HurlingMatch::EDifficulty ExpectedDifficulty;
		bool bExpectedBeAPro;
		int32 ExpectedProShirt;
	};

	const int32 DefaultShirt = UHurlBeAProTuning::GetDefault().DefaultShirtNumber;
	const FUrlCase Cases[] = {
		{TEXT("TestPitch_QuickMatch"), TEXT("TestPitch"), TEXT("?QuickMatch"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("TestPitch_BareDefaultsSolo"), TEXT("TestPitch"), TEXT(""),
			EPracticeDrill::Solo, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("Ashfield_BareDefaultsSetup"), TEXT("AshfieldPark"), TEXT(""),
			EPracticeDrill::Setup, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("SoloWinsOverQuickMatch"), TEXT("TestPitch"), TEXT("?SoloPractice?QuickMatch"),
			EPracticeDrill::Solo, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("FirstTouchWinsOverQuickMatch"), TEXT("TestPitch"), TEXT("?FirstTouch?QuickMatch"),
			EPracticeDrill::FirstTouch, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("HalfSecondsClampLow"), TEXT("AshfieldPark"), TEXT("?HalfSeconds=5"),
			EPracticeDrill::Match, 15.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("HalfSecondsClampHigh"), TEXT("AshfieldPark"), TEXT("?HalfSeconds=9999"),
			EPracticeDrill::Match, 2100.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("DifficultyHyphenatedCaseInsensitive"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=inter-county"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::InterCounty, false, DefaultShirt},
		{TEXT("DifficultyAllStarHyphenated"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=all-star"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::AllStar, false, DefaultShirt},
		{TEXT("DifficultyUnknownFallsBackClub"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=NotARealTier"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt},
		{TEXT("BeAProDefaultShirt"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, DefaultShirt},
		{TEXT("BeAProExplicitShirt7"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro=7"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, 7},
		{TEXT("BeAProInvalidKeeperFallsBack"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro=1"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, DefaultShirt},
		{TEXT("BeAProInvalidOutOfRangeFallsBack"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro=99"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, DefaultShirt},
	};

	for (const FUrlCase& Case : Cases)
	{
		HurlNeonBlindRF2a::FNeonRF2aScratchWorldGuard Scratch(Case.Name);
		UWorld* ScratchWorld = Scratch.Get();
		if (!TestNotNull(Case.Name, ScratchWorld))
		{
			return false;
		}
		AHurlingPracticeMode* Mode = ScratchWorld->SpawnActor<AHurlingPracticeMode>();
		AHurlingGameState* GS = ScratchWorld->SpawnActor<AHurlingGameState>();
		if (!TestNotNull(TEXT("Mode spawned"), Mode) || !TestNotNull(TEXT("GameState spawned"), GS))
		{
			return false;
		}

		FString Error;
		Mode->InitGame(Case.MapName, Case.Options, Error);
		Mode->GameState = GS;
		ScratchWorld->SetGameState(GS);
		Mode->InitGameState();

		const FString Prefix(Case.Name);
		TestEqual(Prefix + TEXT(" Activity"), GS->GetActivity(), Case.ExpectedDrill);
		TestEqual(Prefix + TEXT(" HalfLength"), GS->GetMatchHalfLength(), Case.ExpectedHalfLength);
		TestEqual(Prefix + TEXT(" Difficulty"), GS->GetMatchOptions().Difficulty, Case.ExpectedDifficulty);
		TestEqual(Prefix + TEXT(" bBeAPro"), GS->GetMatchOptions().bBeAPro, Case.bExpectedBeAPro);
		TestEqual(Prefix + TEXT(" ProShirt"), GS->GetMatchOptions().ProShirt, Case.ExpectedProShirt);
	}
	return true;
}

// =============================================================================
// 4. OnScoreChanged & OnPhaseChanged fire once per settled change, never transient
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2a_EventsSettled, "HurlingGame.RF.NeonBlind.RF2a.EventsSettled",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2a_EventsSettled::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF2a::FNeonRF2aWorldHandles Handles;
	if (!HurlNeonBlindRF2a::AcquireNeonRF2aWorld(*this, Handles))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF2a::FNeonRF2aEventsSettledCmd(*this, Handles));
	return true;
}

// =============================================================================
// 5. ControlledShirt stays accurate through Be a Pro, possession switches,
//    SelectHurler early return, and RestartPlayer (OnPossess)
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2a_ControlledShirt, "HurlingGame.RF.NeonBlind.RF2a.ControlledShirt",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2a_ControlledShirt::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF2a::FNeonRF2aWorldHandles Handles;
	if (!HurlNeonBlindRF2a::AcquireNeonRF2aWorld(*this, Handles))
	{
		return false;
	}

	AHurlingPracticeMode& Mode = *Handles.Mode;
	AHurlingPracticeController& PC = *Handles.Controller;
	AHurlingGameState& GS = *Handles.GameState;
	AHurlingPlayerState& PS = *Handles.PlayerState;
	HurlNeonBlindRF2a::FNeonRF2aWorldRestoreGuard RestoreGuard(Mode, PC, GS);

	TestTrue(TEXT("Human PlayerState is home side"), PS.IsHomeSide());

	// Team play: throw-in starts on HomeTeam[7] (shirt 8).
	if (Mode.GetMatchOptions().bBeAPro)
	{
		Mode.SetBeAPro(PC, false, Mode.GetMatchOptions().ProShirt);
	}
	Mode.SetDrill(PC, EPracticeDrill::Match);
	const auto& HomeTeam = GS.GetTeam(true);
	if (!TestEqual(TEXT("HomeTeam has 15 players"), HomeTeam.Num(), HurlingMatch::TeamSize))
	{
		return false;
	}
	TestEqual(TEXT("Team play throw-in ControlledShirt is 8"), PS.GetControlledShirt(), 8);

	// Possession switch to shirt 13 (HomeTeam[12]).
	AHurlingPlayer* Shirt13 = HomeTeam[12].Get();
	if (!TestNotNull(TEXT("HomeTeam[12] valid"), Shirt13))
	{
		return false;
	}
	PC.SelectHurler(*Shirt13, false);
	TestEqual(TEXT("ControlledShirt updates to 13 after SelectHurler"), PS.GetControlledShirt(), 13);

	// SelectHurler early return (GetPawn() == &Hurler) with both bBlend=false and bBlend=true.
	PC.SelectHurler(*Shirt13, false);
	TestEqual(TEXT("ControlledShirt remains 13 on SelectHurler early return (no blend)"), PS.GetControlledShirt(), 13);
	PC.SelectHurler(*Shirt13, true);
	TestEqual(TEXT("ControlledShirt remains 13 on SelectHurler early return (blend)"), PS.GetControlledShirt(), 13);

	// Be a Pro entry: shirt 11.
	Mode.SetBeAPro(PC, true, 11);
	TestEqual(TEXT("Be a Pro entry sets ControlledShirt to 11"), PS.GetControlledShirt(), 11);
	TestEqual(TEXT("PlayerState ProStats matches Mode ProStats"), &PS.GetProStats(), &Mode.GetProStats());
	TestEqual(TEXT("PlayerState ProRating matches Mode ProRating"), PS.GetProRating(), Mode.GetProRating());

	// Early return while already possessing the pro hurler.
	AHurlingPlayer* Pro11 = Mode.GetProHurler();
	if (TestNotNull(TEXT("Pro hurler (11) valid"), Pro11))
	{
		PC.SelectHurler(*Pro11, false);
		TestEqual(TEXT("ControlledShirt stays 11 on pro re-select early return"), PS.GetControlledShirt(), 11);
	}

	// Switch Be a Pro to a different outfield shirt (6).
	Mode.SetBeAPro(PC, true, 6);
	TestEqual(TEXT("Be a Pro shirt change updates ControlledShirt to 6"), PS.GetControlledShirt(), 6);

	// Exit Be a Pro back to team play -> shirt 8.
	Mode.SetBeAPro(PC, false, 11);
	TestEqual(TEXT("Exiting Be a Pro restores ControlledShirt to 8"), PS.GetControlledShirt(), 8);

	// RestartPlayer / OnPossess path keeps ControlledShirt aligned with the possessed pawn.
	// Reselect the original Captain (HomeTeam[10], #11) first so RestartPlayer reuses it instead of
	// overwriting the mode's Captain with #8 for the rest of the shared session.
	AHurlingPlayer* OriginalCaptain = GS.GetTeam(true).Num() > 10 ? GS.GetTeam(true)[10].Get() : nullptr;
	if (!TestNotNull(TEXT("Original Captain (HomeTeam[10]) valid before RestartPlayer"), OriginalCaptain))
	{
		return false;
	}
	PC.SelectHurler(*OriginalCaptain, false);
	Mode.RestartPlayer(&PC);
	AHurlingPlayer* Possessed = Cast<AHurlingPlayer>(PC.GetPawn());
	if (TestNotNull(TEXT("Pawn possessed after RestartPlayer"), Possessed))
	{
		TestEqual(TEXT("ControlledShirt matches possessed pawn shirt after RestartPlayer"),
			PS.GetControlledShirt(), Possessed->GetShirtNumber());
	}
	return true;
}

// =============================================================================
// 6. Pure rules: restarts, fouls, boundaries, puck-out clearance, phase derivation
//    with adversarial boundary inputs (exact lines, zero, negative)
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2a_RulesBoundaries, "HurlingGame.RF.NeonBlind.RF2a.RulesBoundaries",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2a_RulesBoundaries::RunTest(const FString& Parameters)
{
	using namespace HurlingPractice;
	using namespace HurlingMatch;

	// --- DecideBoundaryRestart ---
	{
		// Sideline: home touch -> away; away touch -> home; no touch -> home.
		const FExit SideExit{FVector(1200.0, Touchline, 50.0), 0.0, EResult::Unresolved};
		const auto SideHomeTouch = HurlMatchRules::DecideBoundaryRestart(SideExit, true, TOptional<bool>(true), false, false);
		TestEqual(TEXT("Sideline home touch -> Kind Sideline"), SideHomeTouch.Kind, decltype(SideHomeTouch.Kind)::Sideline);
		TestEqual(TEXT("Sideline home touch -> Restart Sideline"), SideHomeTouch.Restart, ERestart::Sideline);
		TestFalse(TEXT("Sideline home touch -> away restarts"), SideHomeTouch.bHomeRestarts);
		TestTrue(TEXT("Sideline place preserved"), SideHomeTouch.Place.Equals(SideExit.At, KINDA_SMALL_NUMBER));

		const auto SideAwayTouch = HurlMatchRules::DecideBoundaryRestart(SideExit, true, TOptional<bool>(false), false, false);
		TestTrue(TEXT("Sideline away touch -> home restarts"), SideAwayTouch.bHomeRestarts);

		const auto SideNoTouch = HurlMatchRules::DecideBoundaryRestart(SideExit, true, TOptional<bool>(), false, false);
		TestTrue(TEXT("Sideline no touch -> home restarts"), SideNoTouch.bHomeRestarts);

		// Goal & Point by each side on each end.
		const FExit GoalPosEnd{FVector(GoalLine, 0.0, 100.0), 1.0, EResult::Goal};
		const auto HomeGoal = HurlMatchRules::DecideBoundaryRestart(GoalPosEnd, true, TOptional<bool>(true), false, false);
		TestEqual(TEXT("Home goal Kind"), HomeGoal.Kind, decltype(HomeGoal.Kind)::Goal);
		TestEqual(TEXT("Home goal Restart"), HomeGoal.Restart, ERestart::PuckOut);
		TestFalse(TEXT("Home goal -> away puck-out"), HomeGoal.bHomeRestarts);
		TestTrue(TEXT("Home goal puck-out place"), HomeGoal.Place.Equals(FVector(GoalLine - 320.0, 0.0, 0.0), KINDA_SMALL_NUMBER));
		TestEqual(TEXT("Home goal delay 1.65s"), HomeGoal.Delay, 1.65f);

		const FExit PointNegEnd{FVector(-GoalLine, 0.0, 400.0), -1.0, EResult::Point};
		const auto AwayPoint = HurlMatchRules::DecideBoundaryRestart(PointNegEnd, false, TOptional<bool>(false), false, false);
		TestEqual(TEXT("Away point Kind"), AwayPoint.Kind, decltype(AwayPoint.Kind)::Point);
		TestEqual(TEXT("Away point Restart"), AwayPoint.Restart, ERestart::PuckOut);
		TestTrue(TEXT("Away point -> home puck-out"), AwayPoint.bHomeRestarts);
		TestTrue(TEXT("Away point puck-out place"), AwayPoint.Place.Equals(FVector(-(GoalLine - 320.0), 0.0, 0.0), KINDA_SMALL_NUMBER));

		// Wide off attacker vs defender (65).
		const FExit WidePosEnd{FVector(GoalLine, 900.0, 120.0), 1.0, EResult::Wide};
		const auto WideAttacker = HurlMatchRules::DecideBoundaryRestart(WidePosEnd, true, TOptional<bool>(true), false, false);
		TestEqual(TEXT("Wide attacker -> Kind Wide"), WideAttacker.Kind, decltype(WideAttacker.Kind)::Wide);
		TestEqual(TEXT("Wide attacker -> PuckOut"), WideAttacker.Restart, ERestart::PuckOut);
		TestFalse(TEXT("Wide attacker -> defending puck-out"), WideAttacker.bHomeRestarts);

		const auto WideDefender = HurlMatchRules::DecideBoundaryRestart(WidePosEnd, true, TOptional<bool>(false), false, false);
		TestEqual(TEXT("Wide defender -> Kind SixtyFive"), WideDefender.Kind, decltype(WideDefender.Kind)::SixtyFive);
		TestEqual(TEXT("Wide defender -> Restart SixtyFive"), WideDefender.Restart, ERestart::SixtyFive);
		TestTrue(TEXT("Wide defender -> attacking 65"), WideDefender.bHomeRestarts);
		TestTrue(TEXT("65 place at 65m and Exit.At.Y"),
			WideDefender.Place.Equals(FVector(GoalLine - 6500.0, 900.0, 0.0), KINDA_SMALL_NUMBER));

		// Direct attacking hand pass over bar or into goal -> HandPassNoScore.
		const FExit PointPosEnd{FVector(GoalLine, 0.0, 400.0), 1.0, EResult::Point};
		const auto HandPassPoint = HurlMatchRules::DecideBoundaryRestart(PointPosEnd, true, TOptional<bool>(true), false, true);
		TestEqual(TEXT("Direct attacking hand pass point -> HandPassNoScore"),
			HandPassPoint.Kind, decltype(HandPassPoint.Kind)::HandPassNoScore);
		TestEqual(TEXT("HandPassNoScore -> PuckOut"), HandPassPoint.Restart, ERestart::PuckOut);
		TestFalse(TEXT("HandPassNoScore -> defending puck-out"), HandPassPoint.bHomeRestarts);

		const auto HandPassGoal = HurlMatchRules::DecideBoundaryRestart(GoalPosEnd, true, TOptional<bool>(true), false, true);
		TestEqual(TEXT("Direct attacking hand pass goal -> HandPassNoScore"),
			HandPassGoal.Kind, decltype(HandPassGoal.Kind)::HandPassNoScore);

		// Hand pass touched last by defender is NOT a direct attacking hand pass -> scores.
		const auto HandPassDefTouch = HurlMatchRules::DecideBoundaryRestart(PointPosEnd, true, TOptional<bool>(false), false, true);
		TestEqual(TEXT("Hand pass deflected by defender still scores"),
			HandPassDefTouch.Kind, decltype(HandPassDefTouch.Kind)::Point);

		// Ball crossing while still in possession -> no score.
		const auto InPossGoal = HurlMatchRules::DecideBoundaryRestart(GoalPosEnd, true, TOptional<bool>(true), true, false);
		TestEqual(TEXT("Crossing in possession cannot score"), InPossGoal.Kind, decltype(InPossGoal.Kind)::Wide);
		TestEqual(TEXT("Crossing in possession -> PuckOut"), InPossGoal.Restart, ERestart::PuckOut);
	}

	// --- DecideFoulRestart & FoulSpot boundary lines ---
	{
		// Offender attacks -1.0 -> fouled team attacks +1.0 (GoalLine at +7250).
		const double TwentyX = GoalLine - TwentyMetreLine;
		const double RectX = GoalLine - LargeRectangleDepth;

		// Just outside 20 m line -> unchanged.
		const FVector Outside20(TwentyX - 0.1, 400.0, 0.0);
		const auto FoulOut = HurlMatchRules::DecideFoulRestart(-1.0, Outside20, true);
		TestEqual(TEXT("Outside 20m -> Free"), FoulOut.Restart, ERestart::Free);
		TestFalse(TEXT("Outside 20m -> not penalty"), FoulOut.bPenalty);
		TestTrue(TEXT("Outside 20m -> spot unchanged"), FoulOut.Spot.Equals(Outside20, KINDA_SMALL_NUMBER));

		// Exactly on 20 m line -> snapped to 20 m line, keeping Y.
		const FVector Exact20(TwentyX, 400.0, 0.0);
		const auto FoulOn20 = HurlMatchRules::DecideFoulRestart(-1.0, Exact20, true);
		TestEqual(TEXT("On 20m line -> Free"), FoulOn20.Restart, ERestart::Free);
		TestFalse(TEXT("On 20m line -> not penalty"), FoulOn20.bPenalty);
		TestTrue(TEXT("On 20m line -> spot at (TwentyX, 400, 0)"),
			FoulOn20.Spot.Equals(FVector(TwentyX, 400.0, 0.0), KINDA_SMALL_NUMBER));

		// Exactly on large rectangle depth & inside half-width -> centered; penalty only if aggressive.
		const FVector OnRectDepth(RectX, LargeRectangleHalfWidth - 0.1, 0.0);
		const auto RectNonAgg = HurlMatchRules::DecideFoulRestart(-1.0, OnRectDepth, false);
		TestEqual(TEXT("Non-aggressive on rect depth -> Free"), RectNonAgg.Restart, ERestart::Free);
		TestFalse(TEXT("Non-aggressive on rect depth -> bPenalty false"), RectNonAgg.bPenalty);
		TestTrue(TEXT("On rect depth -> centered on 20m"),
			RectNonAgg.Spot.Equals(FVector(TwentyX, 0.0, 0.0), KINDA_SMALL_NUMBER));

		const auto RectAgg = HurlMatchRules::DecideFoulRestart(-1.0, OnRectDepth, true);
		TestEqual(TEXT("Aggressive on rect depth -> Penalty"), RectAgg.Restart, ERestart::Penalty);
		TestTrue(TEXT("Aggressive on rect depth -> bPenalty true"), RectAgg.bPenalty);
		TestTrue(TEXT("Penalty spot centered on 20m"),
			RectAgg.Spot.Equals(FVector(TwentyX, 0.0, 0.0), KINDA_SMALL_NUMBER));

		// Exactly on large rectangle side edge (|Y| == LargeRectangleHalfWidth) -> strict '<' so NOT in rectangle!
		const FVector OnRectSide(RectX + 200.0, LargeRectangleHalfWidth, 0.0);
		const auto SideAgg = HurlMatchRules::DecideFoulRestart(-1.0, OnRectSide, true);
		TestEqual(TEXT("Exactly on rect side edge -> Free (not Penalty)"), SideAgg.Restart, ERestart::Free);
		TestFalse(TEXT("Exactly on rect side edge -> bPenalty false"), SideAgg.bPenalty);
		TestTrue(TEXT("Exactly on rect side edge -> keeps Y"),
			SideAgg.Spot.Equals(FVector(TwentyX, LargeRectangleHalfWidth, 0.0), KINDA_SMALL_NUMBER));

		// Negative-end offence (OffenderAttack = +1.0 -> fouled team attacks -1.0).
		const FVector NegRect(-RectX - 10.0, -200.0, 0.0);
		const auto NegPenalty = HurlMatchRules::DecideFoulRestart(1.0, NegRect, true);
		TestEqual(TEXT("Negative end aggressive in rect -> Penalty"), NegPenalty.Restart, ERestart::Penalty);
		TestTrue(TEXT("Negative end penalty spot"), NegPenalty.Spot.Equals(FVector(-TwentyX, 0.0, 0.0), KINDA_SMALL_NUMBER));
	}

	// --- CrossBoundary exact-line and zero-displacement boundaries ---
	{
		// Zero displacement inside and on the line -> no crossing.
		TestFalse(TEXT("Zero displacement inside -> no crossing"),
			HurlMatchRules::CrossBoundary(FVector(100.0, 100.0, 50.0), FVector(100.0, 100.0, 50.0)).IsSet());
		TestFalse(TEXT("Already on GoalLine -> no crossing"),
			HurlMatchRules::CrossBoundary(FVector(GoalLine, 0.0, 100.0), FVector(GoalLine + 50.0, 0.0, 100.0)).IsSet());
		TestFalse(TEXT("Already on Touchline -> no crossing"),
			HurlMatchRules::CrossBoundary(FVector(0.0, Touchline, 100.0), FVector(0.0, Touchline + 50.0, 100.0)).IsSet());

		// Landing exactly on the line DOES cross (To < Line is false).
		const auto ExactGoalLine = HurlMatchRules::CrossBoundary(
			FVector(GoalLine - 10.0, 0.0, 100.0), FVector(GoalLine, 0.0, 100.0));
		TestTrue(TEXT("Landing exactly on GoalLine crosses"), ExactGoalLine.IsSet());
		if (ExactGoalLine)
		{
			TestEqual(TEXT("Exact GoalLine crossing is Goal"), ExactGoalLine->Score, EResult::Goal);
			TestEqual(TEXT("Exact GoalLine End == +1"), ExactGoalLine->End, 1.0);
		}

		// Exact post inner edge (Y == GoalHalfWidth - BallRadius) -> Wide.
		const auto PostEdge = HurlMatchRules::CrossBoundary(
			FVector(GoalLine - 10.0, GoalHalfWidth - BallRadius, 100.0),
			FVector(GoalLine + 10.0, GoalHalfWidth - BallRadius, 100.0));
		TestTrue(TEXT("Post edge crosses"), PostEdge.IsSet());
		if (PostEdge)
		{
			TestEqual(TEXT("Exact post inner edge is Wide"), PostEdge->Score, EResult::Wide);
		}

		// Exact crossbar edges -> Wide.
		const auto BarLow = HurlMatchRules::CrossBoundary(
			FVector(GoalLine - 10.0, 0.0, CrossbarHeight - BallRadius),
			FVector(GoalLine + 10.0, 0.0, CrossbarHeight - BallRadius));
		TestTrue(TEXT("Crossbar lower edge crosses"), BarLow.IsSet() && BarLow->Score == EResult::Wide);
		const auto BarHigh = HurlMatchRules::CrossBoundary(
			FVector(GoalLine - 10.0, 0.0, CrossbarHeight + CrossbarThickness + BallRadius),
			FVector(GoalLine + 10.0, 0.0, CrossbarHeight + CrossbarThickness + BallRadius));
		TestTrue(TEXT("Crossbar upper edge crosses"), BarHigh.IsSet() && BarHigh->Score == EResult::Wide);

		// Diagonal crossing hitting touchline before goal line -> sideline wins.
		const auto Diagonal = HurlMatchRules::CrossBoundary(
			FVector(GoalLine - 200.0, Touchline - 50.0, 100.0),
			FVector(GoalLine + 100.0, Touchline + 250.0, 100.0));
		TestTrue(TEXT("Diagonal crossing detected"), Diagonal.IsSet());
		if (Diagonal)
		{
			TestEqual(TEXT("Earlier touchline crossing wins (End == 0)"), Diagonal->End, 0.0);
		}
	}

	// --- HalfExpiryRestart ---
	TestEqual(TEXT("Half 1 expiry -> Halftime"), HurlMatchRules::HalfExpiryRestart(1), ERestart::Halftime);
	TestEqual(TEXT("Half 2 expiry -> FullTime"), HurlMatchRules::HalfExpiryRestart(2), ERestart::FullTime);
	TestEqual(TEXT("Half 0 expiry -> FullTime"), HurlMatchRules::HalfExpiryRestart(0), ERestart::FullTime);
	TestEqual(TEXT("Negative half expiry -> FullTime"), HurlMatchRules::HalfExpiryRestart(-1), ERestart::FullTime);

	// --- IsPuckOutClear (2D distance >= 1300 cm) ---
	{
		const FVector Origin(0.0, 0.0, 0.0);
		TestFalse(TEXT("PuckOut at 0 cm is not clear"), HurlMatchRules::IsPuckOutClear(Origin, Origin));
		TestFalse(TEXT("PuckOut at 1299 cm is not clear"), HurlMatchRules::IsPuckOutClear(Origin, FVector(1299.0, 0.0, 0.0)));
		TestFalse(TEXT("PuckOut at 1299 cm + 500 cm Z is still not clear (2D)"),
			HurlMatchRules::IsPuckOutClear(Origin, FVector(1299.0, 0.0, 500.0)));
		TestTrue(TEXT("PuckOut at exactly 1300 cm is clear"), HurlMatchRules::IsPuckOutClear(Origin, FVector(1300.0, 0.0, 0.0)));
		TestTrue(TEXT("PuckOut at -1300 cm is clear"), HurlMatchRules::IsPuckOutClear(Origin, FVector(-1300.0, 0.0, 0.0)));
	}

	// --- RestartPlace ---
	{
		const FVector SidePos = HurlMatchRules::RestartPlace(ERestart::Sideline, FVector(99999.0, 5000.0, 0.0));
		TestEqual(TEXT("Sideline +Y clamped X"), SidePos.X, GoalLine - 145.0);
		TestEqual(TEXT("Sideline +Y placed at Touchline - BallRadius"), SidePos.Y, Touchline - BallRadius);

		const FVector SideNeg = HurlMatchRules::RestartPlace(ERestart::Sideline, FVector(-99999.0, -5000.0, 0.0));
		TestEqual(TEXT("Sideline -Y clamped X"), SideNeg.X, -(GoalLine - 145.0));
		TestEqual(TEXT("Sideline -Y placed at -(Touchline - BallRadius)"), SideNeg.Y, -(Touchline - BallRadius));

		const FVector SideZeroY = HurlMatchRules::RestartPlace(ERestart::Sideline, FVector(500.0, 0.0, 0.0));
		TestEqual(TEXT("Sideline Y==0 stays 0"), SideZeroY.Y, 0.0);

		const FVector FreeOut = HurlMatchRules::RestartPlace(ERestart::Free, FVector(99999.0, -99999.0, 0.0));
		TestEqual(TEXT("Free clamped X"), FreeOut.X, GoalLine - 145.0);
		TestEqual(TEXT("Free clamped Y"), FreeOut.Y, -(Touchline - 145.0));
	}

	// --- AttackEnd ---
	TestEqual(TEXT("Non-match AttackEnd always +1 (home, half 2)"), HurlMatchRules::AttackEnd(false, true, 2), 1.0);
	TestEqual(TEXT("Non-match AttackEnd always +1 (away, half 1)"), HurlMatchRules::AttackEnd(false, false, 1), 1.0);
	TestEqual(TEXT("Non-match AttackEnd always +1 (negative half)"), HurlMatchRules::AttackEnd(false, false, -1), 1.0);
	TestEqual(TEXT("Match home half 1 -> +1"), HurlMatchRules::AttackEnd(true, true, 1), 1.0);
	TestEqual(TEXT("Match away half 1 -> -1"), HurlMatchRules::AttackEnd(true, false, 1), -1.0);
	TestEqual(TEXT("Match home half 2 -> -1"), HurlMatchRules::AttackEnd(true, true, 2), -1.0);
	TestEqual(TEXT("Match away half 2 -> +1"), HurlMatchRules::AttackEnd(true, false, 2), 1.0);
	TestEqual(TEXT("Match home half 0 -> -1"), HurlMatchRules::AttackEnd(true, true, 0), -1.0);

	// --- DerivePhase exhaustive matrix ---
	const ERestart AllRestarts[] = {
		ERestart::None, ERestart::ThrowIn, ERestart::PuckOut, ERestart::Sideline,
		ERestart::SixtyFive, ERestart::Free, ERestart::Penalty, ERestart::Halftime, ERestart::FullTime
	};
	for (const ERestart R : AllRestarts)
	{
		TestEqual(TEXT("Setup always derives Setup"), HurlMatchRules::DerivePhase(EPracticeDrill::Setup, R), EHurlMatchPhase::Setup);
		TestEqual(TEXT("FirstTouch always derives Drill"), HurlMatchRules::DerivePhase(EPracticeDrill::FirstTouch, R), EHurlMatchPhase::Drill);
		TestEqual(TEXT("Contact always derives Drill"), HurlMatchRules::DerivePhase(EPracticeDrill::Contact, R), EHurlMatchPhase::Drill);
		TestEqual(TEXT("Solo always derives Drill"), HurlMatchRules::DerivePhase(EPracticeDrill::Solo, R), EHurlMatchPhase::Drill);

		const EHurlMatchPhase ExpectedMatchPhase =
			R == ERestart::None ? EHurlMatchPhase::Live
			: R == ERestart::Halftime ? EHurlMatchPhase::HalfTime
			: R == ERestart::FullTime ? EHurlMatchPhase::FullTime
			: EHurlMatchPhase::Stoppage;
		TestEqual(TEXT("Match phase derivation"), HurlMatchRules::DerivePhase(EPracticeDrill::Match, R), ExpectedMatchPhase);
	}

	return true;
}

// =============================================================================
// 7. Pure rules: FCarry & HandReturnsLeft boundary inputs (zero, exact, negative)
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2a_RulesCarryAndHandReturns, "HurlingGame.RF.NeonBlind.RF2a.RulesCarryAndHandReturns",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2a_RulesCarryAndHandReturns::RunTest(const FString& Parameters)
{
	using namespace HurlingMatch;

	FHurlHandlingRules DefaultRules;
	DefaultRules.MaxHandTakes = 2;
	DefaultRules.bLiftCountsAsHandTake = false;

	// Zero travel & zero delta time.
	{
		HurlMatchRules::FCarry Carry;
		Carry.Begin(EHurlPossessionStart::Caught, DefaultRules);
		TestEqual(TEXT("Zero travel/time -> None"), Carry.Advance(0.0, 0.f, true), ECarryFoul::None);
		TestEqual(TEXT("Zero travel/time -> Fraction 0"), Carry.Fraction(), 0.f);
	}

	// Negative travel & negative delta time must not trigger Overcarry or produce negative Fraction.
	{
		HurlMatchRules::FCarry Carry;
		Carry.Begin(EHurlPossessionStart::Caught, DefaultRules);
		TestEqual(TEXT("Negative travel/time -> None"), Carry.Advance(-500.0, -1.f, true), ECarryFoul::None);
		TestEqual(TEXT("Negative travel/time -> Fraction clamped to 0"), Carry.Fraction(), 0.f);
	}

	// Exact CarryAllowance is legal (strict '>'); +0.01 triggers Overcarry.
	{
		HurlMatchRules::FCarry Carry;
		Carry.Begin(EHurlPossessionStart::Caught, DefaultRules);
		TestEqual(TEXT("Exact CarryAllowance -> None"), Carry.Advance(HurlMatchRules::CarryAllowance, 0.f, true), ECarryFoul::None);
		TestEqual(TEXT("Exact CarryAllowance -> Fraction 1"), Carry.Fraction(), 1.f);
		TestEqual(TEXT("CarryAllowance + 0.01 -> Overcarry"), Carry.Advance(0.01, 0.f, true), ECarryFoul::Overcarry);
	}

	// Exact HoldAllowance is legal (strict '>'); +0.001f triggers Overcarry.
	{
		HurlMatchRules::FCarry Carry;
		Carry.Begin(EHurlPossessionStart::Caught, DefaultRules);
		TestEqual(TEXT("Exact HoldAllowance -> None"), Carry.Advance(0.0, HurlMatchRules::HoldAllowance, true), ECarryFoul::None);
		TestEqual(TEXT("Exact HoldAllowance -> Fraction 1"), Carry.Fraction(), 1.f);
		TestEqual(TEXT("HoldAllowance + 0.001 -> Overcarry"), Carry.Advance(0.0, 0.001f, true), ECarryFoul::Overcarry);
	}

	// HandReturnsLeft: unregistered vs registered, Caught vs LiftedFromGround, exhausted, negative MaxHandTakes.
	{
		HurlMatchRules::FCarry CaughtCarry;
		CaughtCarry.Begin(EHurlPossessionStart::Caught, DefaultRules);
		TestEqual(TEXT("Caught starts with 1 return left"),
			HurlMatchRules::HandReturnsLeft(true, CaughtCarry, DefaultRules), 1);

		// Spend 1 return (solo then back to hand) -> 0 left, legal.
		TestEqual(TEXT("Release to hurley -> None"), CaughtCarry.Advance(0.0, 0.2f, false), ECarryFoul::None);
		TestEqual(TEXT("First return to hand -> None"), CaughtCarry.Advance(0.0, 0.05f, true), ECarryFoul::None);
		TestEqual(TEXT("Caught after 1 return -> 0 left"),
			HurlMatchRules::HandReturnsLeft(true, CaughtCarry, DefaultRules), 0);

		// Unregistered carrier ignores CaughtCarry and gets the Caught allowance (1).
		TestEqual(TEXT("Unregistered carrier gets Caught allowance"),
			HurlMatchRules::HandReturnsLeft(false, CaughtCarry, DefaultRules), 1);

		// Second return -> ThirdCatch, returns left stays clamped at 0 (never negative).
		CaughtCarry.Advance(0.0, 0.2f, false);
		TestEqual(TEXT("Second return on Caught -> ThirdCatch"), CaughtCarry.Advance(0.0, 0.05f, true), ECarryFoul::ThirdCatch);
		TestEqual(TEXT("Returns left never goes negative"),
			HurlMatchRules::HandReturnsLeft(true, CaughtCarry, DefaultRules), 0);

		// LiftedFromGround: 2 returns when bLiftCountsAsHandTake=false, 1 when true.
		HurlMatchRules::FCarry LiftCarry;
		LiftCarry.Begin(EHurlPossessionStart::LiftedFromGround, DefaultRules);
		TestEqual(TEXT("LiftedFromGround lenient -> 2 returns"),
			HurlMatchRules::HandReturnsLeft(true, LiftCarry, DefaultRules), 2);

		FHurlHandlingRules StrictLiftRules = DefaultRules;
		StrictLiftRules.bLiftCountsAsHandTake = true;
		LiftCarry.Begin(EHurlPossessionStart::LiftedFromGround, StrictLiftRules);
		TestEqual(TEXT("LiftedFromGround strict -> 1 return"),
			HurlMatchRules::HandReturnsLeft(true, LiftCarry, StrictLiftRules), 1);

		// Zero and negative MaxHandTakes clamp to 0.
		FHurlHandlingRules ZeroRules = DefaultRules;
		ZeroRules.MaxHandTakes = 0;
		TestEqual(TEXT("MaxHandTakes=0 unregistered -> 0"),
			HurlMatchRules::HandReturnsLeft(false, LiftCarry, ZeroRules), 0);

		FHurlHandlingRules NegativeRules = DefaultRules;
		NegativeRules.MaxHandTakes = -3;
		HurlMatchRules::FCarry NegCarry;
		NegCarry.Begin(EHurlPossessionStart::LiftedFromGround, NegativeRules);
		TestEqual(TEXT("Negative MaxHandTakes registered -> 0"),
			HurlMatchRules::HandReturnsLeft(true, NegCarry, NegativeRules), 0);
		TestEqual(TEXT("Negative MaxHandTakes unregistered -> 0"),
			HurlMatchRules::HandReturnsLeft(false, NegCarry, NegativeRules), 0);
	}

	return true;
}

#endif
