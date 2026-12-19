#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF2b PR 5b: UHurlMatchDirector TickActivity, Replay Freeze,
// Tick Order, RNG Order, and Be a Pro Sim Camera.
// Written strictly from rf2b-spec.md (v2) §2.2, §3.7, §8.8 (including S4.2, S5.2).
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HurlDrillDirector.h"
#include "HurlMatchDirector.h"
#include "HurlPlayResolver.h"
#include "HurlProDirector.h"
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
#include "Tickable.h"

namespace HurlNeonBlindRF2b5b
{
	static_assert(!TIsDerivedFrom<UHurlDrillDirector, FTickableGameObject>::Value, "UHurlDrillDirector must not be FTickableGameObject");
	static_assert(!TIsDerivedFrom<UHurlMatchDirector, FTickableGameObject>::Value, "UHurlMatchDirector must not be FTickableGameObject");
	static_assert(!TIsDerivedFrom<UHurlProDirector, FTickableGameObject>::Value, "UHurlProDirector must not be FTickableGameObject");
	static_assert(!TIsDerivedFrom<UHurlPlayResolver, FTickableGameObject>::Value, "UHurlPlayResolver must not be FTickableGameObject");

	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		UHurlMatchDirector* Match = nullptr;
		UHurlDrillDirector* Drill = nullptr;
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
					Out.Match = Mode->GetMatchDirector();
					Out.Drill = Mode->GetDrillDirector();
					Out.Pro = Mode->GetProDirector();
					return Test.TestNotNull(TEXT("GameState"), Out.GameState)
						&& Test.TestNotNull(TEXT("MatchDirector"), Out.Match)
						&& Test.TestNotNull(TEXT("DrillDirector"), Out.Drill)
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

	bool HasModeTickPrerequisite(const AHurlingPlayer& Player, const AHurlingPracticeMode& Mode)
	{
		for (const FTickPrerequisite& Prereq : Player.PrimaryActorTick.GetPrerequisites())
		{
			if (Prereq.PrerequisiteObject.Get() == &Mode && Prereq.PrerequisiteTickFunction == &Mode.PrimaryActorTick)
			{
				return true;
			}
		}
		return false;
	}

	/** Latent driver for RF.NeonBlind.RF2b.PR5b.MatchDirectorTickDispatch (§8.8 + S5.2). */
	class FTickDispatchCmd final : public IAutomationLatentCommand
	{
	public:
		FTickDispatchCmd(FAutomationTestBase& InTest, const FWorldHandles& InHandles)
			: Test(InTest)
			, Mode(InHandles.Mode)
			, Controller(InHandles.Controller)
			, GameState(InHandles.GameState)
			, MatchDirector(InHandles.Match)
			, DrillDirector(InHandles.Drill)
			, RestoreGuard(*InHandles.Mode, *InHandles.Controller, *InHandles.GameState)
			, Deadline(FPlatformTime::Seconds() + 45.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingGameState* GS = GameState.Get();
			UHurlMatchDirector* Match = MatchDirector.Get();
			UHurlDrillDirector* Drill = DrillDirector.Get();
			if (!M || !PC || !GS || !Match || !Drill || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("MatchDirectorTickDispatch latent command timed out or lost world actors."));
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

				// Verify every AHurlingPlayer in both teams has Mode as tick prerequisite.
				for (const bool bHome : {true, false})
				{
					for (const AHurlingPlayer* P : M->GetMatchTeam(bHome))
					{
						if (Test.TestNotNull(TEXT("Match hurler valid"), P))
						{
							Test.TestTrue(TEXT("Hurler has Mode as tick prerequisite"), HasModeTickPrerequisite(*P, *M));
						}
					}
				}

				// Banner decrement happens on the mode even during a stoppage.
				M->OnScore(false, M->AttackEnd(true));
				BannerBefore = GS->GetScoreBannerRemaining();
				Test.TestTrue(TEXT("Banner > 0 after OnScore"), BannerBefore > 0.f);
				MatchFrameBefore = Match->GetLastTickFrame();
				DrillFrameBefore = Drill->GetLastTickFrame();
				Step = 1;
				return false;
			}
			case 1:
			{
				Test.TestTrue(TEXT("Match frame: MatchDirector->GetLastTickFrame() advanced"),
					Match->GetLastTickFrame() > MatchFrameBefore);
				Test.TestEqual(TEXT("Match frame: DrillDirector->GetLastTickFrame() unchanged"),
					Drill->GetLastTickFrame(), DrillFrameBefore);
				Test.TestTrue(TEXT("ScoreBannerRemaining decremented during stoppage"),
					GS->GetScoreBannerRemaining() < BannerBefore);

				// Replay vs live (§8.8 / S5.2): play live briefly to fill replay ring buffer, then score a point.
				// Score replays and frame recording are bypassed under automation unless explicitly enabled (base behaviour).
				if (UHurlingReplaySubsystem* Replay = M->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
				{
					Replay->SetAllowInAutomation(true);
				}
				M->TakePendingMatchRestartForTest(*PC);
				WarmupFrames = 0;
				Step = 2;
				return false;
			}
			case 2:
			{
				if (++WarmupFrames < 10)
				{
					return false;
				}
				const double End = GS->AttackEnd(true);
				Match->ObserveMatchBall(
					FVector(End * (HurlingPractice::GoalLine - 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0),
					FVector(End * (HurlingPractice::GoalLine + 80.0), 0.0, HurlingPractice::CrossbarHeight + 120.0));
				ReplayWaitStart = M->GetWorld()->GetTimeSeconds();
				bSawReplay = false;
				bSawLiveDecrement = false;
				PrevMatchFrame = Match->GetLastTickFrame();
				PrevRestartTime = GS->GetRestartTimeLeft();
				Step = 3;
				return false;
			}
			case 3:
			{
				UHurlingReplaySubsystem* Replay = M->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
				if (!Test.TestNotNull(TEXT("ReplaySubsystem"), Replay))
				{
					return true;
				}
				const uint64 CurFrame = Match->GetLastTickFrame();
				const float CurRestartTime = GS->GetRestartTimeLeft();

				if (Replay->IsPlayingReplay())
				{
					if (bSawReplay)
					{
						Test.TestEqual(TEXT("RestartTimeLeft frozen while replay plays"), CurRestartTime, PrevRestartTime);
						Test.TestTrue(TEXT("MatchDirector still ticks during replay"), CurFrame > PrevMatchFrame);
					}
					bSawReplay = true;
					PrevMatchFrame = CurFrame;
					PrevRestartTime = CurRestartTime;
					return false;
				}

				if (!bSawReplay)
				{
					if (M->GetWorld()->GetTimeSeconds() - ReplayWaitStart > 10.0)
					{
						Test.AddError(TEXT("Score replay did not start within 10s of ObserveMatchBall point (non-vacuous guard)."));
						return true;
					}
					PrevMatchFrame = CurFrame;
					PrevRestartTime = CurRestartTime;
					return false;
				}

				// Replay ended: restart timer must now decrement until restart is taken.
				if (GS->GetRestart() == HurlingMatch::ERestart::None)
				{
					Test.TestTrue(TEXT("Observed live RestartTimeLeft decrement after replay"), bSawLiveDecrement);
					Test.TestEqual(TEXT("Phase == Live after restart taken"), GS->GetPhase(), EHurlMatchPhase::Live);
					Test.TestEqual(TEXT("ReadySetPiece == PuckOut"), GS->GetReadySetPiece(), HurlingMatch::ERestart::PuckOut);
					const AHurlingPlayer* AwayKeeper = M->GetMatchTeam(false)[0].Get();
					Test.TestTrue(TEXT("AwayTeam[0] is SetPieceTaker"), AwayKeeper && GS->IsSetPieceTaker(*AwayKeeper));
					return true;
				}
				if (CurRestartTime < PrevRestartTime)
				{
					bSawLiveDecrement = true;
				}
				PrevMatchFrame = CurFrame;
				PrevRestartTime = CurRestartTime;
				return false;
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
		TWeakObjectPtr<UHurlMatchDirector> MatchDirector;
		TWeakObjectPtr<UHurlDrillDirector> DrillDirector;
		FRestoreGuard RestoreGuard;
		float BannerBefore = 0.f;
		uint64 MatchFrameBefore = 0;
		uint64 DrillFrameBefore = 0;
		int32 WarmupFrames = 0;
		double ReplayWaitStart = 0.0;
		bool bSawReplay = false;
		bool bSawLiveDecrement = false;
		uint64 PrevMatchFrame = 0;
		float PrevRestartTime = 0.f;
		int32 Step = 0;
		double Deadline = 0.0;
	};

	/** Latent driver for RF.NeonBlind.RF2b.PR5b.MatchDirectorRngOrder (§8.8 + S4.2). */
	class FRngOrderCmd final : public IAutomationLatentCommand
	{
	public:
		// Captured on B0 (ccbe14e, UE 5.8, prB-ue58ref, Pass 1 == Pass 2) per spec §8.8.
		static constexpr bool bHasB0Golden = true;
		static constexpr int32 B0GoldenCheckpoints[10] = {
			-561782513, -561782513, 696219763, -1902888496, -2130352246,
			-511237815, -877936969, 1246088234, -868456326, 390119355
		};

		FRngOrderCmd(FAutomationTestBase& InTest, const FWorldHandles& InHandles)
			: Test(InTest)
			, Mode(InHandles.Mode)
			, Controller(InHandles.Controller)
			, GameState(InHandles.GameState)
			, MatchDirector(InHandles.Match)
			, DrillDirector(InHandles.Drill)
			, ProDirector(InHandles.Pro)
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
			UHurlDrillDirector* Drill = DrillDirector.Get();
			UHurlProDirector* Pro = ProDirector.Get();
			if (!M || !PC || !GS || !Match || !Drill || !Pro || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("MatchDirectorRngOrder latent command timed out or lost world actors."));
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
				// Cycle through Solo so Match spawns fresh players regardless of prior tests in the suite.
				M->SetDrill(*PC, EPracticeDrill::Solo);
				M->SetDrill(*PC, EPracticeDrill::Match);
				Test.TestTrue(TEXT("Pass 1 StartSimMatch(30, Zero, 777)"), M->StartSimMatch(30.f, FVector2D::ZeroVector, 777));
				Pass1Seeds.Reset();
				FrameCount = 0;
				LastMatchFrame = Match->GetLastTickFrame();
				InitialDrillFrame = Drill->GetLastTickFrame();
				Step = 1;
				return false;
			}
			case 1:
			{
				// S4.2: MatchDirector->GetLastTickFrame() must advance on every frame; Drill unchanged.
				const uint64 CurMatchFrame = Match->GetLastTickFrame();
				Test.TestTrue(TEXT("Pass 1 MatchDirector->GetLastTickFrame() advances each frame"), CurMatchFrame > LastMatchFrame);
				Test.TestEqual(TEXT("Pass 1 DrillDirector->GetLastTickFrame() unchanged"), Drill->GetLastTickFrame(), InitialDrillFrame);
				LastMatchFrame = CurMatchFrame;

				++FrameCount;
				if (FrameCount % 30 == 0)
				{
					Pass1Seeds.Add(M->GetMatchAIRng().GetCurrentSeed());
				}
				if (FrameCount >= 300)
				{
					// Start Pass 2 for repeatability.
					Test.TestTrue(TEXT("Pass 2 StartSimMatch(30, Zero, 777)"), M->StartSimMatch(30.f, FVector2D::ZeroVector, 777));
					Pass2Seeds.Reset();
					FrameCount = 0;
					LastMatchFrame = Match->GetLastTickFrame();
					Step = 2;
				}
				return false;
			}
			case 2:
			{
				const uint64 CurMatchFrame = Match->GetLastTickFrame();
				Test.TestTrue(TEXT("Pass 2 MatchDirector->GetLastTickFrame() advances each frame"), CurMatchFrame > LastMatchFrame);
				LastMatchFrame = CurMatchFrame;

				++FrameCount;
				if (FrameCount % 30 == 0)
				{
					Pass2Seeds.Add(M->GetMatchAIRng().GetCurrentSeed());
				}
				if (FrameCount >= 300)
				{
					Test.TestEqual(TEXT("Pass 1 checkpoint count == 10"), Pass1Seeds.Num(), 10);
					Test.TestEqual(TEXT("Pass 2 checkpoint count == 10"), Pass2Seeds.Num(), 10);
					for (int32 i = 0; i < FMath::Min(Pass1Seeds.Num(), Pass2Seeds.Num()); ++i)
					{
						Test.TestEqual(*FString::Printf(TEXT("Repeatability checkpoint %d"), i), Pass1Seeds[i], Pass2Seeds[i]);
						if (bHasB0Golden)
						{
							Test.TestEqual(*FString::Printf(TEXT("B0 golden checkpoint %d"), i), Pass1Seeds[i], B0GoldenCheckpoints[i]);
						}
					}

					// Be a Pro sim camera edge (§8.8): camera hurler is always the pro.
					M->StopSimMatch();
					M->SetBeAPro(*PC, true, 11);
					Test.TestTrue(TEXT("BeAPro StartSimMatch(30, Zero, 777)"), M->StartSimMatch(30.f, FVector2D::ZeroVector, 777));
					M->TakePendingMatchRestartForTest(*PC);
					ProSimFrames = 0;
					Step = 3;
				}
				return false;
			}
			case 3:
			{
				const AHurlingPlayer* ExpectedPro = Pro->GetProHurler();
				if (Test.TestNotNull(TEXT("BeAPro sim ProHurler"), ExpectedPro))
				{
					Test.TestEqual(TEXT("BeAPro sim camera hurler == ProHurler"), static_cast<const AHurlingPlayer*>(PC->GetCameraHurler()), ExpectedPro);
				}
				if (++ProSimFrames >= 30)
				{
					return true;
				}
				return false;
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
		TWeakObjectPtr<UHurlMatchDirector> MatchDirector;
		TWeakObjectPtr<UHurlDrillDirector> DrillDirector;
		TWeakObjectPtr<UHurlProDirector> ProDirector;
		FRestoreGuard RestoreGuard;
		TArray<int32> Pass1Seeds;
		TArray<int32> Pass2Seeds;
		int32 FrameCount = 0;
		int32 ProSimFrames = 0;
		uint64 LastMatchFrame = 0;
		uint64 InitialDrillFrame = 0;
		int32 Step = 0;
		double Deadline = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b5b_TickDispatch,
	"HurlingGame.RF.NeonBlind.RF2b.PR5b.MatchDirectorTickDispatch",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b5b_TickDispatch::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b5b;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FTickDispatchCmd(*this, H));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b5b_RngOrder,
	"HurlingGame.RF.NeonBlind.RF2b.PR5b.MatchDirectorRngOrder",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b5b_RngOrder::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b5b;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FRngOrderCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
