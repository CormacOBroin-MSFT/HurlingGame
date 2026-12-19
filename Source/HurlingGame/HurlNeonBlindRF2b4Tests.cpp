#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF2b PR 4: UHurlProDirector
// Written strictly from rf2b-spec.md (v2) §3.6, §8.5 (including S1).
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HurlBeAProTuning.h"
#include "HurlProDirector.h"
#include "HurlingGameState.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPlayerState.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF2b4
{
	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		AHurlingPlayerState* PlayerState = nullptr;
		UHurlProDirector* Pro = nullptr;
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
					Out.PlayerState = PC->GetPlayerState<AHurlingPlayerState>();
					Out.Pro = Mode->GetProDirector();
					return Test.TestNotNull(TEXT("GameState"), Out.GameState)
						&& Test.TestNotNull(TEXT("PlayerState"), Out.PlayerState)
						&& Test.TestNotNull(TEXT("ProDirector"), Out.Pro);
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
		}

		~FRestoreGuard() { Restore(); }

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
			if (M->GetMatchOptions().Difficulty != OriginalDifficulty)
			{
				M->SetMatchDifficulty(OriginalDifficulty);
			}
			M->SetDrill(*PC, OriginalDrill);
		}

	private:
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		EPracticeDrill OriginalDrill = EPracticeDrill::Match;
		HurlingMatch::EDifficulty OriginalDifficulty = HurlingMatch::EDifficulty::Club;
		bool bOriginalBeAPro = false;
		int32 OriginalProShirt = 11;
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

	/** Latent driver for UHurlProDirector (§8.5). */
	class FProDirectorCmd final : public IAutomationLatentCommand
	{
	public:
		FProDirectorCmd(FAutomationTestBase& InTest, const FWorldHandles& InHandles)
			: Test(InTest)
			, Mode(InHandles.Mode)
			, Controller(InHandles.Controller)
			, GameState(InHandles.GameState)
			, PlayerState(InHandles.PlayerState)
			, ProDirector(InHandles.Pro)
			, RestoreGuard(*InHandles.Mode, *InHandles.Controller, *InHandles.GameState)
			, Deadline(FPlatformTime::Seconds() + 30.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingGameState* GS = GameState.Get();
			AHurlingPlayerState* PS = PlayerState.Get();
			UHurlProDirector* Pro = ProDirector.Get();
			if (!M || !PC || !GS || !PS || !Pro || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("ProDirector latent command timed out or lost world actors."));
				return true;
			}

			switch (Step)
			{
			case 0:
			{
				// Shirt validation from Setup: activity stays Setup and pawn count stays 1.
				M->SetDrill(*PC, EPracticeDrill::Setup);
				M->SetBeAPro(*PC, true, 11);
				Test.TestEqual(TEXT("SetBeAPro from Setup keeps Setup"), GS->GetActivity(), EPracticeDrill::Setup);
				Test.TestEqual(TEXT("SetBeAPro from Setup keeps 1 pawn"), CountValidHurlers(M->GetWorld()), 1);
				Test.TestEqual(TEXT("SetBeAPro(true, 11) sets shirt 11"), GS->GetMatchOptions().ProShirt, 11);

				M->SetBeAPro(*PC, true, 1); // keeper (invalid) -> keeps previous shirt
				Test.TestEqual(TEXT("SetBeAPro(true, 1) keeps previous shirt 11"), GS->GetMatchOptions().ProShirt, 11);

				// Enter Match in Be a Pro as #11.
				M->SetDrill(*PC, EPracticeDrill::Match);
				M->SetBeAPro(*PC, true, 11);
				const auto& HomeTeam = M->GetMatchTeam(true);
				const auto& AwayTeam = M->GetMatchTeam(false);
				if (!Test.TestEqual(TEXT("HomeTeam size"), HomeTeam.Num(), HurlingMatch::TeamSize)
					|| !Test.TestEqual(TEXT("AwayTeam size"), AwayTeam.Num(), HurlingMatch::TeamSize))
				{
					return true;
				}
				ProHurler = HomeTeam[10].Get();
				Test.TestEqual(TEXT("ProDirector->GetProHurler() == Mode->GetProHurler()"), Pro->GetProHurler(), M->GetProHurler());
				Test.TestEqual(TEXT("ProDirector->GetProHurler() == HomeTeam[10]"), Pro->GetProHurler(), ProHurler.Get());

				// S1: Ledger() is the human PlayerState's ledger via public getters (address equality).
				Test.TestEqual(TEXT("&Ledger().Stats == &PS->GetProStats()"), &Pro->Ledger().Stats, &PS->GetProStats());
				Test.TestEqual(TEXT("&Ledger().Call == &PS->GetProCall()"), &Pro->Ledger().Call, &PS->GetProCall());
				Test.TestEqual(TEXT("&Ledger().Indicator == &PS->GetProIndicator()"), &Pro->Ledger().Indicator, &PS->GetProIndicator());

				// While stopped at throw-in, indicator must be hidden after tick.
				Step = 1;
				return false;
			}
			case 1:
			{
				Test.TestFalse(TEXT("Indicator bVisible is false while play is stopped"), M->GetProIndicator().bVisible);

				// Go Live and test CallForPass + IsHearingProCall differentials.
				M->TakePendingMatchRestartForTest(*PC);
				AHurlingPlayer* P = ProHurler.Get();
				AHurlingPlayer* Mate = M->GetMatchTeam(true)[7].Get();
				AHurlingPlayer* Opp = M->GetMatchTeam(false)[7].Get();
				if (!P || !Mate || !Opp)
				{
					Test.AddError(TEXT("Missing hurlers for CallForPass check."));
					return true;
				}
				// Ensure pro does not hold ball so CallForPass succeeds.
				M->GetSliotar()->GiveTo(*Mate);
				const double HearingRadius = static_cast<double>(UHurlBeAProTuning::GetDefault().CallHearingRadiusCm);
				const FVector ProLoc = P->GetActorLocation();
				Mate->ResetAt(FTransform(FVector(ProLoc.X + FMath::Min(500.0, HearingRadius * 0.4), ProLoc.Y, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Opp->ResetAt(FTransform(FVector(ProLoc.X + 300.0, ProLoc.Y, HurlingPractice::CapsuleHalfHeight + 2.0)));

				const int32 CallsBefore = PS->GetProStats().CallsMade;
				const bool bFirstCall = Pro->CallForPass(*P);
				Test.TestTrue(TEXT("First CallForPass succeeds"), bFirstCall);
				Test.TestEqual(TEXT("CallsMade incremented by 1"), PS->GetProStats().CallsMade, CallsBefore + 1);
				Test.TestFalse(TEXT("Second CallForPass within cooldown returns false"), Pro->CallForPass(*P));

				// IsHearingProCall differential: teammate in range, out of range, opponent.
				Test.TestEqual(TEXT("IsHearingProCall (mate in range) diff"),
					M->IsHearingProCall(*Mate, *P), Pro->IsHearingProCall(*Mate, *P));
				Test.TestTrue(TEXT("Mate in range hears call"), Pro->IsHearingProCall(*Mate, *P));

				Mate->ResetAt(FTransform(FVector(ProLoc.X - (HearingRadius + 600.0), ProLoc.Y, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Test.TestEqual(TEXT("IsHearingProCall (mate out of range) diff"),
					M->IsHearingProCall(*Mate, *P), Pro->IsHearingProCall(*Mate, *P));
				Test.TestFalse(TEXT("Mate out of range does not hear call"), Pro->IsHearingProCall(*Mate, *P));

				Test.TestEqual(TEXT("IsHearingProCall (opponent) diff"),
					M->IsHearingProCall(*Opp, *P), Pro->IsHearingProCall(*Opp, *P));
				Test.TestFalse(TEXT("Opponent does not hear call"), Pro->IsHearingProCall(*Opp, *P));

				// Start off-ball frames to verify Indicator bValid and Target.
				OffBallTicks = 0;
				Step = 2;
				return false;
			}
			case 2:
			{
				if (++OffBallTicks < 3)
				{
					return false;
				}
				const FHurlProIndicator& Ind = M->GetProIndicator();
				Test.TestTrue(TEXT("Indicator bValid after live frames off the ball"), Ind.bValid);
				// Shirt 11 -> index 10 (> 6, so AssignedMarks unused in ComputeMatchShape).
				const FVector ExpectedTarget = M->GetRoleSpot(true, 10);
				Test.TestTrue(TEXT("Indicator Target matches role target"), Ind.Target.Equals(ExpectedTarget, 50.0));

				// Set up Pro pass in flight: give ball to Pro for 1 tick so ProObservedCarrier == Pro.
				M->GetSliotar()->GiveTo(*ProHurler);
				Step = 3;
				return false;
			}
			case 3:
			{
				// Release a pass from Pro so next tick observes PassesAttempted +1 and sets bProPassPending.
				PassesAttemptedBefore = PS->GetProStats().PassesAttempted;
				PassesLostBefore = PS->GetProStats().PassesLost;
				M->GetSliotar()->Pass(FVector(1200.0, 0.0, 300.0), nullptr, false, false);
				Step = 4;
				return false;
			}
			case 4:
			{
				Test.TestEqual(TEXT("PassesAttempted incremented by 1"), PS->GetProStats().PassesAttempted, PassesAttemptedBefore + 1);

				// Force sideline and take restart -> PassesLost +1 exactly once.
				M->ObserveMatchBall(
					FVector(0.0, HurlingPractice::Touchline - 40.0, 50.0),
					FVector(0.0, HurlingPractice::Touchline + 120.0, 50.0));
				M->TakePendingMatchRestartForTest(*PC);
				Test.TestEqual(TEXT("Stoppage with pass in flight increments PassesLost by 1"),
					PS->GetProStats().PassesLost, PassesLostBefore + 1);

				// Pro point: give ball to Pro for 1 tick, then pass + force point so bProPassPending clears.
				M->GetSliotar()->GiveTo(*ProHurler);
				Step = 5;
				return false;
			}
			case 5:
			{
				PointsBefore = PS->GetProStats().Points;
				PassesLostBefore = PS->GetProStats().PassesLost;
				M->GetSliotar()->Pass(FVector(2500.0, 0.0, 400.0), nullptr, false, false);
				Step = 6;
				return false;
			}
			case 6:
			{
				// Force a home point with Pro as launcher -> Points +1 and pending pass cleared.
				const double End = M->AttackEnd(true);
				M->ObserveMatchBall(
					FVector(End * (HurlingPractice::GoalLine - 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0),
					FVector(End * (HurlingPractice::GoalLine + 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0));
				Test.TestEqual(TEXT("Pro point increments Points by 1"), PS->GetProStats().Points, PointsBefore + 1);

				// Taking the restart must NOT increment PassesLost (pending pass was cleared on score).
				M->TakePendingMatchRestartForTest(*PC);
				Test.TestEqual(TEXT("Cleared pending pass does not add PassesLost at restart"),
					PS->GetProStats().PassesLost, PassesLostBefore);

				// Rating differential.
				Test.TestEqual(TEXT("GetProRating differential"), M->GetProRating(), Pro->GetProRating());

				// Reset via ResetDrill(*PC, false) zeroes stats, call and indicator.
				M->ResetDrill(*PC, false);
				Test.TestEqual(TEXT("Reset zeroes CallsMade"), PS->GetProStats().CallsMade, 0);
				Test.TestEqual(TEXT("Reset zeroes Points"), PS->GetProStats().Points, 0);
				Test.TestEqual(TEXT("Reset zeroes PassesAttempted"), PS->GetProStats().PassesAttempted, 0);
				Test.TestEqual(TEXT("Reset zeroes PassesLost"), PS->GetProStats().PassesLost, 0);
				Test.TestFalse(TEXT("Reset clears Call.bActive"), PS->GetProCall().bActive);
				Test.TestFalse(TEXT("Reset clears Indicator.bValid"), PS->GetProIndicator().bValid);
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
		TWeakObjectPtr<UHurlProDirector> ProDirector;
		FRestoreGuard RestoreGuard;
		TWeakObjectPtr<AHurlingPlayer> ProHurler;
		int32 Step = 0;
		int32 OffBallTicks = 0;
		int32 PassesAttemptedBefore = 0;
		int32 PassesLostBefore = 0;
		int32 PointsBefore = 0;
		double Deadline = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b4_ProDirector,
	"HurlingGame.RF.NeonBlind.RF2b.PR4.ProDirector",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b4_ProDirector::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b4;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FProDirectorCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
