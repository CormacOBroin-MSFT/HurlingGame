#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF2b PR 5a: UHurlMatchDirector (lifecycle, restarts, set pieces, boundary, carry)
// Written strictly from rf2b-spec.md (v2) §3.7, §8.6, §8.7 (including S4.1, S5.2).
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HurlAITuning.h"
#include "HurlHandlingTuning.h"
#include "HurlMatchDirector.h"
#include "HurlMatchRules.h"
#include "HurlingGameState.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF2b5a
{
	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		UHurlMatchDirector* Match = nullptr;
	};

	bool AcquireWorld(FAutomationTestBase& Test, FWorldHandles& Out)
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
					Out.Match = Mode->GetMatchDirector();
					return Test.TestNotNull(TEXT("GameState"), Out.GameState)
						&& Test.TestNotNull(TEXT("MatchDirector"), Out.Match);
				}
			}
		}
		Test.AddError(TEXT("Run this RF2b test in the game's standalone client (TestPitch?QuickMatch)."));
		return false;
	}

	class FRestoreGuard final
	{
	public:
		FRestoreGuard(AHurlingPracticeMode& InMode, AHurlingPracticeController& InPC, const AHurlingGameState& InGS)
			: Mode(&InMode)
			, Controller(&InPC)
			, OriginalDrill(InGS.GetActivity())
			, OriginalDifficulty(InGS.GetMatchOptions().Difficulty)
			, bOriginalBeAPro(InGS.GetMatchOptions().bBeAPro)
			, OriginalProShirt(InGS.GetMatchOptions().ProShirt)
		{
			if (UWorld* World = InMode.GetWorld())
			{
				if (auto* Replay = World->GetSubsystem<UHurlingReplaySubsystem>())
				{
					ReplaySubsystem = Replay;
					bOriginalAllowInAutomation = Replay->GetAllowInAutomation();
				}
			}
		}

		~FRestoreGuard() { Restore(); }

		void Restore()
		{
			if (bRestored)
			{
				return;
			}
			bRestored = true;
			if (UHurlingReplaySubsystem* Replay = ReplaySubsystem.Get())
			{
				Replay->SetAllowInAutomation(bOriginalAllowInAutomation);
			}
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
			if (M->GetMatchOptions().Difficulty != OriginalDifficulty)
			{
				M->SetMatchDifficulty(OriginalDifficulty);
			}
			M->SetDrill(*PC, OriginalDrill);
		}

	private:
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<UHurlingReplaySubsystem> ReplaySubsystem;
		EPracticeDrill OriginalDrill = EPracticeDrill::Match;
		HurlingMatch::EDifficulty OriginalDifficulty = HurlingMatch::EDifficulty::Club;
		bool bOriginalBeAPro = false;
		int32 OriginalProShirt = 11;
		bool bOriginalAllowInAutomation = false;
		bool bRestored = false;
	};

	int32 CountValidHurlers(UWorld* World)
	{
		int32 Count = 0;
		for (TActorIterator<AHurlingPlayer> It(World); It; ++It)
		{
			if (IsValid(*It))
			{
				++Count;
			}
		}
		return Count;
	}

	int32 ComputeSeedAfter30ScanDraws(int32 Seed, HurlingMatch::EDifficulty Difficulty)
	{
		FRandomStream Stream(Seed);
		const float MaxSec = UHurlAITuning::GetDefault().GetPreset(Difficulty).ScanIntervalMaxSec;
		for (int32 i = 0; i < HurlingMatch::TeamSize * 2; ++i)
		{
			Stream.FRandRange(0.15f, MaxSec);
		}
		return Stream.GetCurrentSeed();
	}

	/** Latent driver for RF.NeonBlind.RF2b.PR5a.MatchDirectorRestarts (§8.7). */
	class FMatchRestartsCmd final : public IAutomationLatentCommand
	{
	public:
		FMatchRestartsCmd(FAutomationTestBase& InTest, const FWorldHandles& InHandles)
			: Test(InTest)
			, Mode(InHandles.Mode)
			, Controller(InHandles.Controller)
			, GameState(InHandles.GameState)
			, MatchDirector(InHandles.Match)
			, RestoreGuard(*InHandles.Mode, *InHandles.Controller, *InHandles.GameState)
			, Deadline(FPlatformTime::Seconds() + 60.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingGameState* GS = GameState.Get();
			UHurlMatchDirector* Match = MatchDirector.Get();
			if (!M || !PC || !GS || !Match || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("MatchDirectorRestarts latent command timed out or lost world actors."));
				return true;
			}

			switch (Step)
			{
			case 0:
			{
				if (M->GetMatchOptions().bBeAPro)
				{
					M->SetBeAPro(*PC, false, M->GetMatchOptions().ProShirt);
				}
				M->SetDrill(*PC, EPracticeDrill::Match);
				M->TakePendingMatchRestartForTest(*PC);

				// 1. RecordMatchShot: live increments Attempts with no score event; stopped does not.
				int32 ScoreEvents = 0;
				FDelegateHandle ScoreHandle = GS->OnScoreChanged.AddLambda([&ScoreEvents](bool, const HurlingMatch::FScore&, bool)
				{
					++ScoreEvents;
				});
				const AHurlingPlayer* HomeP = M->GetMatchTeam(true)[10].Get();
				const int32 AttemptsBefore = GS->GetScore(true).Attempts;
				Match->RecordMatchShot(*HomeP);
				Test.TestEqual(TEXT("RecordMatchShot live increments Attempts"), GS->GetScore(true).Attempts, AttemptsBefore + 1);
				Test.TestEqual(TEXT("RecordMatchShot fires no score event"), ScoreEvents, 0);
				GS->OnScoreChanged.Remove(ScoreHandle);

				// 2. Forced point via ObserveMatchBall: order of events, message, delay.
				// Score replays are bypassed under automation unless explicitly enabled (base behaviour).
				UHurlingReplaySubsystem* Replay = M->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
				if (!Test.TestNotNull(TEXT("ReplaySubsystem"), Replay))
				{
					return true;
				}
				Replay->SetAllowInAutomation(true);

				TArray<FString> EventOrder;
				FDelegateHandle SHandle = GS->OnScoreChanged.AddLambda([&EventOrder](bool, const HurlingMatch::FScore&, bool)
				{
					EventOrder.Add(TEXT("Score"));
				});
				FDelegateHandle PHandle = GS->OnPhaseChanged.AddLambda([&EventOrder](EHurlMatchPhase, EHurlMatchPhase)
				{
					EventOrder.Add(TEXT("Phase"));
				});

				const double End = GS->AttackEnd(true);
				const FVector Prev(End * (HurlingPractice::GoalLine - 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0);
				const FVector Curr(End * (HurlingPractice::GoalLine + 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0);
				const TOptional<HurlingMatch::FExit> Cross = HurlMatchRules::CrossBoundary(Prev, Curr);
				const HurlMatchRules::FBoundaryDecision ExpectedDec = HurlMatchRules::DecideBoundaryRestart(
					*Cross, End, false, false, false, false);

				Match->ObserveMatchBall(Prev, Curr);
				GS->OnScoreChanged.Remove(SHandle);
				GS->OnPhaseChanged.Remove(PHandle);

				Test.TestEqual(TEXT("Forced point restart == PuckOut"), GS->GetRestart(), HurlingMatch::ERestart::PuckOut);
				const FString ExpectedMsg = FString::Printf(TEXT("%s point - %s puck-out"),
					M->GetMatchOptions().Club(true).Name, M->GetMatchOptions().Club(false).Name);
				Test.TestEqual(TEXT("Forced point message byte-equal"), GS->GetMatchMessage(), ExpectedMsg);
				Test.TestEqual(TEXT("Forced point RestartTimeLeft == Decision.Delay"), GS->GetRestartTimeLeft(), ExpectedDec.Delay);
				Test.TestEqual(TEXT("Forced point event count == 2"), EventOrder.Num(), 2);
				if (EventOrder.Num() == 2)
				{
					Test.TestEqual(TEXT("OnScoreChanged arrives before OnPhaseChanged"), EventOrder[0], FString(TEXT("Score")));
					Test.TestEqual(TEXT("OnPhaseChanged arrives second"), EventOrder[1], FString(TEXT("Phase")));
				}

				// RecordMatchShot while stopped does not increment Attempts.
				const int32 StoppedAttemptsBefore = GS->GetScore(true).Attempts;
				Match->RecordMatchShot(*HomeP);
				Test.TestEqual(TEXT("RecordMatchShot stopped makes no change"), GS->GetScore(true).Attempts, StoppedAttemptsBefore);

				// 3. Restart during replay (S5.2): verify replay is playing or pending, then ResetDrill(*PC, false).
				const bool bReplayActiveOrPending = Replay->IsPlayingReplay() || Replay->HasPendingScoreReplay();
				Test.TestTrue(TEXT("Score replay is playing or pending before facade reset"), bReplayActiveOrPending);
				M->ResetDrill(*PC, false);
				Test.TestFalse(TEXT("IsPlayingReplay() == false immediately after ResetDrill"), Replay->IsPlayingReplay());
				Test.TestEqual(TEXT("Restart == ThrowIn after ResetDrill"), GS->GetRestart(), HurlingMatch::ERestart::ThrowIn);
				Test.TestEqual(TEXT("Throw-in message after ResetDrill"), GS->GetMatchMessage(), FString(TEXT("First half - win the throw-in")));
				Test.TestEqual(TEXT("Home score 0-0 after ResetDrill"), GS->GetScore(true).Total(), 0);
				Test.TestEqual(TEXT("Away score 0-0 after ResetDrill"), GS->GetScore(false).Total(), 0);
				Test.TestEqual(TEXT("Half == 1 after ResetDrill"), GS->GetMatchHalf(), 1);
				Step = 1;
				return false;
			}
			case 1:
			{
				// Next frame after facade ResetDrill: still not playing replay.
				UHurlingReplaySubsystem* Replay = M->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
				Test.TestFalse(TEXT("IsPlayingReplay() == false on next frame after ResetDrill"), Replay->IsPlayingReplay());

				// Differential: repeat with MatchDirector->ResetMatch(*PC) directly.
				M->TakePendingMatchRestartForTest(*PC);
				const double End = GS->AttackEnd(true);
				Match->ObserveMatchBall(
					FVector(End * (HurlingPractice::GoalLine - 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0),
					FVector(End * (HurlingPractice::GoalLine + 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0));
				const bool bReplayActiveOrPending = Replay->IsPlayingReplay() || Replay->HasPendingScoreReplay();
				Test.TestTrue(TEXT("Score replay is playing or pending before director reset"), bReplayActiveOrPending);
				Match->ResetMatch(*PC);
				Test.TestFalse(TEXT("IsPlayingReplay() == false immediately after MatchDirector->ResetMatch"), Replay->IsPlayingReplay());
				Test.TestEqual(TEXT("Restart == ThrowIn after MatchDirector->ResetMatch"), GS->GetRestart(), HurlingMatch::ERestart::ThrowIn);
				Test.TestEqual(TEXT("Throw-in message after MatchDirector->ResetMatch"), GS->GetMatchMessage(), FString(TEXT("First half - win the throw-in")));
				Test.TestEqual(TEXT("Home score 0-0 after MatchDirector->ResetMatch"), GS->GetScore(true).Total(), 0);
				Test.TestEqual(TEXT("Away score 0-0 after MatchDirector->ResetMatch"), GS->GetScore(false).Total(), 0);
				Test.TestEqual(TEXT("Half == 1 after MatchDirector->ResetMatch"), GS->GetMatchHalf(), 1);
				Step = 2;
				return false;
			}
			case 2:
			{
				UHurlingReplaySubsystem* Replay = M->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
				Test.TestFalse(TEXT("IsPlayingReplay() == false on next frame after MatchDirector->ResetMatch"), Replay->IsPlayingReplay());
				Replay->SetAllowInAutomation(false);

				// 4. Overcarry: give ball to carrier, tick 1 frame, then teleport beyond carry allowance.
				M->TakePendingMatchRestartForTest(*PC);
				OvercarryCarrier = M->GetMatchTeam(true)[10].Get();
				OvercarryStart = FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
				OvercarryCarrier->ResetAt(FTransform(OvercarryStart));
				M->GetSliotar()->GiveTo(*OvercarryCarrier);
				Step = 3;
				return false;
			}
			case 3:
			{
				// Teleport carrier past CarryAllowance on next tick.
				const double Excess = HurlMatchRules::CarryAllowance + 250.0;
				OvercarryEnd = OvercarryStart + FVector(Excess, 0.0, 0.0);
				OvercarryCarrier->SetActorLocation(OvercarryEnd);
				Step = 4;
				return false;
			}
			case 4:
			{
				Test.TestEqual(TEXT("Overcarry gives Free restart"), GS->GetRestart(), HurlingMatch::ERestart::Free);
				Test.TestTrue(TEXT("Overcarry message prefix"), GS->GetMatchMessage().StartsWith(TEXT("Overcarrying - ")));
				const HurlMatchRules::FFoulDecision ExpectedFoul = HurlMatchRules::DecideFoulRestart(
					OvercarryCarrier->AttackEnd(), OvercarryCarrier->GetActorLocation(), false);
				Test.TestTrue(TEXT("Overcarry foul spot matches HurlMatchRules"),
					GS->GetRestartAt().Equals(ExpectedFoul.Spot, 150.0));

				// 5. CanCollectMatchBall differential: keeper, chaser, far non-chaser.
				M->TakePendingMatchRestartForTest(*PC);
				const AHurlingPlayer* Keeper = M->GetMatchTeam(true)[0].Get();
				const AHurlingPlayer* Chaser = Match->GetChaser(true);
				const AHurlingPlayer* FarPlayer = M->GetMatchTeam(true)[2].Get();
				Test.TestEqual(TEXT("CanCollectMatchBall(Keeper) diff"),
					M->CanCollectMatchBall(*Keeper), Match->CanCollectMatchBall(*Keeper));
				if (Chaser)
				{
					Test.TestEqual(TEXT("CanCollectMatchBall(Chaser) diff"),
						M->CanCollectMatchBall(*Chaser), Match->CanCollectMatchBall(*Chaser));
				}
				Test.TestEqual(TEXT("CanCollectMatchBall(FarPlayer) diff"),
					M->CanCollectMatchBall(*FarPlayer), Match->CanCollectMatchBall(*FarPlayer));

				// 6. Sim seed + 30-draw replica + ResetMatch vs ResetDrill differential.
				const int32 Seed = 4242;
				Test.TestTrue(TEXT("StartSimMatch(20, Zero, 4242)"), Match->StartSimMatch(20.f, FVector2D::ZeroVector, Seed));
				const int32 ExpectedSeed = ComputeSeedAfter30ScanDraws(Seed, M->GetMatchOptions().Difficulty);
				Test.TestEqual(TEXT("StartSimMatch RNG matches 30-draw replica"),
					M->GetMatchAIRng().GetCurrentSeed(), ExpectedSeed);

				Match->ResetMatch(*PC);
				const int32 SeedAfterDirectorReset = M->GetMatchAIRng().GetCurrentSeed();
				M->ResetDrill(*PC, false);
				const int32 SeedAfterFacadeReset = M->GetMatchAIRng().GetCurrentSeed();
				Test.TestEqual(TEXT("MatchDirector->ResetMatch reproduces 30-draw seed"), SeedAfterDirectorReset, ExpectedSeed);
				Test.TestEqual(TEXT("Facade ResetDrill reproduces 30-draw seed"), SeedAfterFacadeReset, ExpectedSeed);

				// 7. Half-time and Full-time via short sim match.
				Half1AttackHome = GS->AttackEnd(true);
				bSawHalfTime = false;
				bSawHalf2LiveEvent = false;
				PhaseHandle = GS->OnPhaseChanged.AddLambda([this, GS](EHurlMatchPhase Old, EHurlMatchPhase New)
				{
					if (Old == EHurlMatchPhase::HalfTime && New == EHurlMatchPhase::Live)
					{
						bSawHalf2LiveEvent = true;
						HalfOnHalfTimeToLive = GS->GetMatchHalf();
					}
				});
				M->TakePendingMatchRestartForTest(*PC);
				Step = 5;
				return false;
			}
			case 5:
			{
				// Wait for Half-time, then take restart, then wait for Full-time.
				if (!bSawHalfTime)
				{
					if (GS->GetRestart() == HurlingMatch::ERestart::Halftime)
					{
						bSawHalfTime = true;
						Test.TestEqual(TEXT("Half-time message"), GS->GetMatchMessage(), FString(TEXT("HALF-TIME - switching ends")));
						M->TakePendingMatchRestartForTest(*PC);
						Test.TestEqual(TEXT("Half == 2 after half-time restart"), GS->GetMatchHalf(), 2);
						Test.TestEqual(TEXT("AttackEnd flipped in half 2"), GS->AttackEnd(true), -Half1AttackHome);
						Test.TestTrue(TEXT("Observed HalfTime -> Live event"), bSawHalf2LiveEvent);
						Test.TestEqual(TEXT("Half == 2 on HalfTime -> Live event"), HalfOnHalfTimeToLive, 2);
					}
					return false;
				}
				if (GS->GetRestart() == HurlingMatch::ERestart::FullTime)
				{
					Test.TestTrue(TEXT("Full-time message prefix"), GS->GetMatchMessage().StartsWith(TEXT("FULL-TIME - ")));
					GS->OnPhaseChanged.Remove(PhaseHandle);
					return true;
				}
				return false;
			}
			default:
				return true;
			}
		}

		~FMatchRestartsCmd()
		{
			if (AHurlingGameState* GS = GameState.Get(); GS && PhaseHandle.IsValid())
			{
				GS->OnPhaseChanged.Remove(PhaseHandle);
			}
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingGameState> GameState;
		TWeakObjectPtr<UHurlMatchDirector> MatchDirector;
		FRestoreGuard RestoreGuard;
		TWeakObjectPtr<AHurlingPlayer> OvercarryCarrier;
		FVector OvercarryStart = FVector::ZeroVector;
		FVector OvercarryEnd = FVector::ZeroVector;
		double Half1AttackHome = 1.0;
		bool bSawHalfTime = false;
		bool bSawHalf2LiveEvent = false;
		int32 HalfOnHalfTimeToLive = 0;
		FDelegateHandle PhaseHandle;
		int32 Step = 0;
		double Deadline = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b5a_DirectorsMatch,
	"HurlingGame.RF.NeonBlind.RF2b.PR5a.DirectorsMatch",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b5a_DirectorsMatch::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b5a;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	FRestoreGuard Guard(*H.Mode, *H.Controller, *H.GameState);

	if (H.Mode->GetMatchOptions().bBeAPro)
	{
		H.Mode->SetBeAPro(*H.Controller, false, H.Mode->GetMatchOptions().ProShirt);
	}
	H.Mode->SetDrill(*H.Controller, EPracticeDrill::Solo);
	AHurlingPlayer* Captain = Cast<AHurlingPlayer>(H.Controller->GetPawn());
	UHurlMatchDirector* BeforePtr = H.Match;

	TArray<TPair<EHurlMatchPhase, EHurlMatchPhase>> Transitions;
	FDelegateHandle Handle = H.GameState->OnPhaseChanged.AddLambda(
		[&Transitions](EHurlMatchPhase Old, EHurlMatchPhase New) { Transitions.Emplace(Old, New); });

	H.Mode->SetDrill(*H.Controller, EPracticeDrill::Match);
	H.GameState->OnPhaseChanged.Remove(Handle);

	TestEqual(TEXT("Active director is MatchDirector"), H.Mode->GetActiveDirector(), static_cast<UHurlModeDirector*>(H.Match));
	TestEqual(TEXT("MatchDirector same instance"), H.Mode->GetMatchDirector(), BeforePtr);
	TestEqual(TEXT("30 pawns in Match"), CountValidHurlers(H.World), 30);
	if (TestTrue(TEXT("HomeTeam has >= 11"), H.Mode->GetMatchTeam(true).Num() >= 11))
	{
		TestEqual(TEXT("Captain == HomeTeam[10]"), H.Mode->GetMatchTeam(true)[10].Get(), Captain);
	}
	TestEqual(TEXT("Solo -> Match fires exactly 1 OnPhaseChanged"), Transitions.Num(), 1);
	if (Transitions.Num() == 1)
	{
		TestEqual(TEXT("Transition Old == Drill"), Transitions[0].Key, EHurlMatchPhase::Drill);
		TestEqual(TEXT("Transition New == Stoppage"), Transitions[0].Value, EHurlMatchPhase::Stoppage);
	}

	// S4.1 Director-API assertions (red on c1 stubs).
	H.Mode->TakePendingMatchRestartForTest(*H.Controller);
	TestEqual(TEXT("Phase is Live after TakePendingMatchRestartForTest"), H.GameState->GetPhase(), EHurlMatchPhase::Live);

	Transitions.Reset();
	Handle = H.GameState->OnPhaseChanged.AddLambda(
		[&Transitions](EHurlMatchPhase Old, EHurlMatchPhase New) { Transitions.Emplace(Old, New); });
	H.Match->ResetMatch(*H.Controller);
	H.GameState->OnPhaseChanged.Remove(Handle);

	TestEqual(TEXT("MatchDirector->ResetMatch sets ThrowIn"), H.GameState->GetRestart(), HurlingMatch::ERestart::ThrowIn);
	TestEqual(TEXT("MatchDirector->ResetMatch message"), H.GameState->GetMatchMessage(), FString(TEXT("First half - win the throw-in")));
	TestEqual(TEXT("MatchDirector->ResetMatch half == 1"), H.GameState->GetMatchHalf(), 1);
	TestEqual(TEXT("MatchDirector->ResetMatch home score == 0"), H.GameState->GetScore(true).Total(), 0);
	TestEqual(TEXT("MatchDirector->ResetMatch away score == 0"), H.GameState->GetScore(false).Total(), 0);
	TestEqual(TEXT("MatchDirector->ResetMatch fires 1 OnPhaseChanged"), Transitions.Num(), 1);
	if (Transitions.Num() == 1)
	{
		TestEqual(TEXT("ResetMatch Old == Live"), Transitions[0].Key, EHurlMatchPhase::Live);
		TestEqual(TEXT("ResetMatch New == Stoppage"), Transitions[0].Value, EHurlMatchPhase::Stoppage);
	}

	const int32 PawnsBeforeSpawn = CountValidHurlers(H.World);
	TestTrue(TEXT("MatchDirector->SpawnMatchPlayers() returns true with full teams"), H.Match->SpawnMatchPlayers());
	TestEqual(TEXT("SpawnMatchPlayers leaves pawn count unchanged"), CountValidHurlers(H.World), PawnsBeforeSpawn);

	// Forced home wide -> away puck-out -> SetPieceTimeLeft == 0.75f.
	H.Mode->TakePendingMatchRestartForTest(*H.Controller);
	const double End = H.GameState->AttackEnd(true);
	H.Match->ObserveMatchBall(
		FVector(End * (HurlingPractice::GoalLine - 80.0), HurlingPractice::GoalHalfWidth + 600.0, 120.0),
		FVector(End * (HurlingPractice::GoalLine + 80.0), HurlingPractice::GoalHalfWidth + 600.0, 120.0));
	H.Mode->TakePendingMatchRestartForTest(*H.Controller);
	TestEqual(TEXT("Away puck-out SetPieceTimeLeft == 0.75f"), H.Match->GetSetPieceTimeLeft(), 0.75f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b5a_MatchDirectorRestarts,
	"HurlingGame.RF.NeonBlind.RF2b.PR5a.MatchDirectorRestarts",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b5a_MatchDirectorRestarts::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b5a;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FMatchRestartsCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
