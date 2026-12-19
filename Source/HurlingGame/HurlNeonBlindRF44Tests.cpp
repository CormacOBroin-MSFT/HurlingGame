#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF4 PR 4: UHurlTeamBrain decisions (scans, carrier, set pieces)
// Written strictly from rf4-spec.md (v3) §3.3, §4.1–4.3, §10.0, §10.4.
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HurlAIAgentComponent.h"
#include "HurlAITuning.h"
#include "HurlMatchDirector.h"
#include "HurlStrikeTuning.h"
#include "HurlTeamBrain.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF4_4
{
	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		AHurlingSliotar* Sliotar = nullptr;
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
				auto* GS = Candidate->GetGameState<AHurlingGameState>();
				if (Mode && PC && GS && Mode->GetSliotar())
				{
					Out.World = Candidate;
					Out.Mode = Mode;
					Out.Controller = PC;
					Out.GameState = GS;
					Out.Sliotar = Mode->GetSliotar();
					return true;
				}
			}
		}
		Test.AddError(TEXT("Run this RF4 test in the game's standalone client (TestPitch?QuickMatch)."));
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
			, bPrevFixed(FApp::UseFixedTimeStep())
			, PrevFixedDt(FApp::GetFixedDeltaTime())
		{
			FApp::SetUseFixedTimeStep(true);
			FApp::SetFixedDeltaTime(1.0 / 60.0);
		}

		~FRestoreGuard() { Restore(); }

		void Restore()
		{
			if (bRestored)
			{
				return;
			}
			bRestored = true;
			FApp::SetUseFixedTimeStep(bPrevFixed);
			FApp::SetFixedDeltaTime(PrevFixedDt);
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
		bool bPrevFixed = false;
		double PrevFixedDt = 1.0 / 60.0;
		bool bRestored = false;
	};

	class FParallelAnimGuard final
	{
	public:
		FParallelAnimGuard()
		{
			const TCHAR* Names[] = {
				TEXT("a.ParallelAnimEvaluation"),
				TEXT("a.ParallelAnimUpdate"),
				TEXT("a.ParallelAnimInterpolation")
			};
			for (int32 i = 0; i < 3; ++i)
			{
				CVars[i] = IConsoleManager::Get().FindConsoleVariable(Names[i]);
				if (CVars[i])
				{
					Saved[i] = CVars[i]->GetInt();
					CVars[i]->Set(0);
				}
			}
		}

		~FParallelAnimGuard()
		{
			for (int32 i = 0; i < 3; ++i)
			{
				if (CVars[i])
				{
					CVars[i]->Set(Saved[i]);
				}
			}
		}

	private:
		IConsoleVariable* CVars[3] = {nullptr, nullptr, nullptr};
		int32 Saved[3] = {0, 0, 0};
	};

	bool IsLivePostFrame(const AHurlingPracticeMode& Mode, UWorld* World)
	{
		const UHurlingReplaySubsystem* Replay = World ? World->GetSubsystem<UHurlingReplaySubsystem>() : nullptr;
		return Mode.GetMatchRestart() == HurlingMatch::ERestart::None
			&& Mode.GetReadySetPiece() == HurlingMatch::ERestart::None
			&& (!Replay || !Replay->IsPlayingReplay());
	}

	bool IsOpenPlayCarrierKind(EHurlAIIntent Kind)
	{
		return Kind == EHurlAIIntent::TryAIShot
			|| Kind == EHurlAIIntent::TryAIPassTo
			|| Kind == EHurlAIIntent::TryAIPass
			|| Kind == EHurlAIIntent::ClearToward
			|| Kind == EHurlAIIntent::TrySolo;
	}

	class FTeamBrainDecisionsCmd final : public IAutomationLatentCommand
	{
	public:
		FTeamBrainDecisionsCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, World(InH.World)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Sliotar(InH.Sliotar)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
			, ParallelGuard(MakeUnique<FParallelAnimGuard>())
			, Deadline(FPlatformTime::Seconds() + 90.0)
		{
		}

		void SnapshotScans(AHurlingPracticeMode& M)
		{
			PreScanCooldowns.Reset();
			PreControlled.Reset();
			for (const bool bHome : {true, false})
			{
				for (AHurlingPlayer* P : M.GetMatchTeam(bHome))
				{
					if (IsValid(P) && P->GetAIAgent())
					{
						PreScanCooldowns.Add(P, P->GetAIAgent()->GetScanCooldownSec());
						PreControlled.Add(P, P->IsPlayerControlled());
					}
				}
			}
			PreHomeScan = M.GetTeamBrain(true)->GetLastScanFrame();
			PreAwayScan = M.GetTeamBrain(false)->GetLastScanFrame();
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			AHurlingSliotar* Ball = Sliotar.Get();
			UWorld* W = World.Get();
			if (!M || !Controller || !Ball || !W || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("RF4-4 TeamBrainDecisions timed out or lost world."));
				return true;
			}

			UHurlTeamBrain* HomeBrain = M->GetTeamBrain(true);
			UHurlTeamBrain* AwayBrain = M->GetTeamBrain(false);
			UHurlMatchDirector* MatchDir = M->GetMatchDirector();
			if (!Test.TestNotNull(TEXT("HomeBrain"), HomeBrain)
				|| !Test.TestNotNull(TEXT("AwayBrain"), AwayBrain)
				|| !Test.TestNotNull(TEXT("MatchDir"), MatchDir))
			{
				return true;
			}

			const UHurlAITuning& T = UHurlAITuning::GetDefault();
			const FHurlAIDifficultyPreset& Preset = T.GetPreset(M->GetMatchOptions().Difficulty);
			const float Dt = 1.f / 60.f;

			switch (Phase)
			{
			case 0:
			{
				// 1. Scans (120 live frames).
				M->StopSimMatch();
				if (M->IsBeAPro())
				{
					M->SetBeAPro(*Controller, false, 11);
				}
				M->SetDrill(*Controller, EPracticeDrill::Match);
				M->TakePendingMatchRestartForTest(*Controller);
				LiveScanFrames = 0;
				SnapshotScans(*M);
				Phase = 1;
				return false;
			}
			case 1:
			{
				if (IsLivePostFrame(*M, W))
				{
					++LiveScanFrames;
					Test.TestEqual(TEXT("HomeBrain LastScanFrame"), HomeBrain->GetLastScanFrame(), GFrameCounter);
					Test.TestEqual(TEXT("AwayBrain LastScanFrame"), AwayBrain->GetLastScanFrame(), GFrameCounter);
					for (const auto& Pair : PreScanCooldowns)
					{
						AHurlingPlayer* P = Pair.Key.Get();
						if (!IsValid(P) || !P->GetAIAgent())
						{
							continue;
						}
						const float NowCd = P->GetAIAgent()->GetScanCooldownSec();
						if (PreControlled.FindRef(P))
						{
							Test.TestEqual(TEXT("Human scan cooldown untouched"), NowCd, Pair.Value);
						}
						else
						{
							const bool bDecreased = FMath::IsNearlyEqual(NowCd, Pair.Value - Dt, 1e-4f);
							const bool bRefreshed = NowCd >= Preset.ScanIntervalMinSec && NowCd <= Preset.ScanIntervalMaxSec;
							Test.TestTrue(TEXT("AI scan cooldown decreased by dt or refreshed"), bDecreased || bRefreshed);
						}
					}
				}
				if (LiveScanFrames >= 120)
				{
					// Stoppage scan freeze check.
					M->ObserveMatchBall(FVector(0.0, HurlingPractice::Touchline - 50.0, 22.0),
						FVector(0.0, HurlingPractice::Touchline + 50.0, 22.0));
					SnapshotScans(*M);
					Phase = 2;
					return false;
				}
				SnapshotScans(*M);
				return false;
			}
			case 2:
			{
				Test.TestEqual(TEXT("Stoppage HomeBrain LastScanFrame unchanged"), HomeBrain->GetLastScanFrame(), PreHomeScan);
				Test.TestEqual(TEXT("Stoppage AwayBrain LastScanFrame unchanged"), AwayBrain->GetLastScanFrame(), PreAwayScan);
				for (const auto& Pair : PreScanCooldowns)
				{
					if (AHurlingPlayer* P = Pair.Key.Get())
					{
						Test.TestEqual(TEXT("Stoppage scan cooldown unchanged"), P->GetAIAgent()->GetScanCooldownSec(), Pair.Value);
					}
				}

				// 2. Carrier seeding.
				M->SetDrill(*Controller, EPracticeDrill::Match);
				M->TakePendingMatchRestartForTest(*Controller);
				SeedCarrier = M->GetMatchTeam(false)[7].Get();
				SeedCarrier->ResetAt(SeedCarrier->GetActorTransform());
				Ball->GiveTo(*SeedCarrier);
				OtherDecideBefore = HomeBrain->GetLastDecideFrame();
				Phase = 3;
				return false;
			}
			case 3:
			{
				if (IsLivePostFrame(*M, W))
				{
					Test.TestEqual(TEXT("Carrier seeding Kind == CleanCatch"),
						SeedCarrier->GetAIAgent()->GetAIReceptionState().Kind, EHurlReceptionKind::CleanCatch);
					Test.TestTrue(TEXT("Carrier seeding TimeOnBallSec == dt"),
						FMath::IsNearlyEqual(SeedCarrier->GetAIAgent()->GetAITimeOnBall(), Dt, 1e-4f));
					Test.TestEqual(TEXT("Carrier brain LastDecideFrame == frame"), AwayBrain->GetLastDecideFrame(), GFrameCounter);
					Test.TestEqual(TEXT("Other brain LastDecideFrame unchanged"), HomeBrain->GetLastDecideFrame(), OtherDecideBefore);

					// 3. Carrier action routing (AI-vs-AI sim, 600 frames, S2.2).
					M->StartSimMatch(180.f, FVector2D::ZeroVector, 120600);
					M->TakePendingMatchRestartForTest(*Controller);
					SimFramesLeft = 600;
					LastShotNum = Ball->GetLastShot().Number;
					PrevBallState = Ball->GetState();
					TrackedCarrier = nullptr;
					TrackedStartCount = 0;
					bTrackedHadAccepted = false;
					OpenPlayLaunches = 0;
					Phase = 4;
				}
				return false;
			}
			case 4:
			{
				AHurlingPlayer* CurCarrier = Ball->GetCarrier();
				if (CurCarrier != TrackedCarrier.Get())
				{
					// Check if the previous AI carrier just launched an open-play shot or pass.
					const int32 CurShotNum = Ball->GetLastShot().Number;
					const bool bShotLaunch = CurShotNum > LastShotNum;
					const bool bPassLaunch = Ball->GetState() == ESliotarState::Pass && PrevBallState != ESliotarState::Pass;
					if (AHurlingPlayer* Prev = TrackedCarrier.Get(); Prev && !Prev->IsPlayerControlled()
						&& (bShotLaunch || bPassLaunch) && Ball->GetLauncher() == Prev)
					{
						++OpenPlayLaunches;
						const uint32 EndCount = Prev->GetAIAgent()->GetActionIntentCount();
						Test.TestTrue(TEXT("Carrier ActionIntentCount increased during possession"), EndCount > TrackedStartCount);
						Test.TestTrue(TEXT("Carrier recorded accepted open-play intent during possession"), bTrackedHadAccepted);
					}
					TrackedCarrier = CurCarrier;
					TrackedStartCount = (CurCarrier && CurCarrier->GetAIAgent()) ? CurCarrier->GetAIAgent()->GetActionIntentCount() : 0;
					bTrackedHadAccepted = false;
				}
				else if (CurCarrier && !CurCarrier->IsPlayerControlled() && CurCarrier->GetAIAgent())
				{
					const uint32 NowCnt = CurCarrier->GetAIAgent()->GetActionIntentCount();
					if (NowCnt > TrackedStartCount)
					{
						const FHurlAIIntentRecord& Rec = CurCarrier->GetAIAgent()->GetLastActionIntent();
						if (Rec.bAccepted && IsOpenPlayCarrierKind(Rec.Kind))
						{
							bTrackedHadAccepted = true;
						}
					}
				}
				LastShotNum = Ball->GetLastShot().Number;
				PrevBallState = Ball->GetState();

				if (--SimFramesLeft <= 0)
				{
					Test.TestTrue(TEXT("Carrier action routing observed >= 1 open-play launch"), OpenPlayLaunches >= 1);
					M->StopSimMatch();

					// 4a. Set piece, AI taker: central away free inside SetPieceShotMaxRangeCm (S2.1).
					M->SetDrill(*Controller, EPracticeDrill::Match);
					M->TakePendingMatchRestartForTest(*Controller);
					AHurlingPlayer* HomeOffender = M->GetMatchTeam(true)[7].Get();
					const double AwayAttack = M->AttackEnd(false);
					const FVector CentralMark(AwayAttack * (HurlingPractice::GoalLine - 4000.0), 0.0, 0.0);
					MatchDir->AwardMatchFoul(*HomeOffender, CentralMark, TEXT("RF4-4 CentralAwayFree"));
					M->TakePendingMatchRestartForTest(*Controller);
					SetPieceTaker = Ball->GetCarrier();
					if (!Test.TestNotNull(TEXT("Central away free taker"), SetPieceTaker.Get()))
					{
						return true;
					}
					TakerActStart = SetPieceTaker->GetAIAgent()->GetActionIntentCount();
					FrameBudget = 120;
					Phase = 5;
				}
				return false;
			}
			case 5:
			{
				const uint32 NowCnt = SetPieceTaker->GetAIAgent()->GetActionIntentCount();
				if (NowCnt > TakerActStart)
				{
					const FHurlAIIntentRecord& Rec = SetPieceTaker->GetAIAgent()->GetLastActionIntent();
					const double Attack = SetPieceTaker->AttackEnd();
					const FVector At = SetPieceTaker->GetActorLocation();
					const FVector TowardGoal = (FVector(HurlingPractice::GoalLine * Attack, 0.0, 0.0) - At).GetSafeNormal2D();
					const float ExpectedPower = UHurlStrikeTuning::GetDefault().SolveAIPointPower(
						Ball->GetActorLocation(), TowardGoal, Attack, SetPieceTaker->GetCurrentStrikeStance(), W->GetGravityZ());

					Test.TestTrue(TEXT("Central free: count increased by >= 2 on timeout frame"), NowCnt >= TakerActStart + 2);
					Test.TestEqual(TEXT("Central free: LastActionIntent == TryAIShot"), Rec.Kind, EHurlAIIntent::TryAIShot);
					Test.TestTrue(TEXT("Central free: bAccepted"), Rec.bAccepted);
					Test.TestTrue(TEXT("Central free: Target == TowardGoal"), Rec.Target.Equals(TowardGoal, 1e-4));
					Test.TestTrue(TEXT("Central free: Power == SolveAIPointPower"), FMath::IsNearlyEqual(Rec.Power, ExpectedPower, 1e-4f));
					Test.TestEqual(TEXT("Central free: AwayBrain LastDecideFrame == F"), AwayBrain->GetLastDecideFrame(), GFrameCounter);

					// 4b. Wide away free -> TryAIPass or ClearToward.
					AHurlingPlayer* HomeOffender = M->GetMatchTeam(true)[7].Get();
					const FVector WideMark(-Attack * 5000.0, 3200.0, 0.0);
					MatchDir->AwardMatchFoul(*HomeOffender, WideMark, TEXT("RF4-4 WideAwayFree"));
					M->TakePendingMatchRestartForTest(*Controller);
					SetPieceTaker = Ball->GetCarrier();
					TakerActStart = SetPieceTaker->GetAIAgent()->GetActionIntentCount();
					FrameBudget = 120;
					Phase = 6;
					return false;
				}
				if (--FrameBudget <= 0)
				{
					Test.AddError(TEXT("Central away free timed out waiting for timeout frame F."));
					return true;
				}
				return false;
			}
			case 6:
			{
				const uint32 NowCnt = SetPieceTaker->GetAIAgent()->GetActionIntentCount();
				if (NowCnt > TakerActStart)
				{
					const FHurlAIIntentRecord& Rec = SetPieceTaker->GetAIAgent()->GetLastActionIntent();
					Test.TestTrue(TEXT("Wide free: TryAIPass or ClearToward"),
						Rec.Kind == EHurlAIIntent::TryAIPass || Rec.Kind == EHurlAIIntent::ClearToward);
					Test.TestEqual(TEXT("Wide free: AwayBrain LastDecideFrame == F"), AwayBrain->GetLastDecideFrame(), GFrameCounter);

					// 5. Human auto-take: home free, human taker idle (S2.1).
					AHurlingPlayer* AwayOffender = M->GetMatchTeam(false)[7].Get();
					const double HomeAttack = M->AttackEnd(true);
					const FVector HomeMark(HomeAttack * (HurlingPractice::GoalLine - 4000.0), 0.0, 0.0);
					MatchDir->AwardMatchFoul(*AwayOffender, HomeMark, TEXT("RF4-4 HumanAutoTake"));
					M->TakePendingMatchRestartForTest(*Controller);
					SetPieceTaker = Ball->GetCarrier();
					if (!Test.TestNotNull(TEXT("Home free human taker"), SetPieceTaker.Get()))
					{
						return true;
					}
					Test.TestTrue(TEXT("Home free taker is human"), SetPieceTaker->IsPlayerControlled());
					TakerActStart = SetPieceTaker->GetAIAgent()->GetActionIntentCount();
					HumanWaitFrames = 0;
					FrameBudget = 450; // > 6s at 60 Hz
					Phase = 7;
					return false;
				}
				if (--FrameBudget <= 0)
				{
					Test.AddError(TEXT("Wide away free timed out waiting for timeout frame F."));
					return true;
				}
				return false;
			}
			case 7:
			{
				++HumanWaitFrames;
				const uint32 NowCnt = SetPieceTaker->GetAIAgent()->GetActionIntentCount();
				if (NowCnt > TakerActStart)
				{
					const int32 MinFramesBeforeTimeout = FMath::FloorToInt(T.SetPieceHomeTakerTimeoutSec * 60.f) - 2;
					Test.TestTrue(TEXT("Human auto-take did not fire before SetPieceHomeTakerTimeoutSec"),
						HumanWaitFrames >= MinFramesBeforeTimeout);
					Test.TestTrue(TEXT("Human auto-take count increased by >= 2 on timeout frame"),
						NowCnt >= TakerActStart + 2);
					Test.TestEqual(TEXT("Human auto-take: HomeBrain LastDecideFrame == F"),
						HomeBrain->GetLastDecideFrame(), GFrameCounter);
					return true;
				}
				if (--FrameBudget <= 0)
				{
					Test.AddError(TEXT("Human auto-take did not fire within frame budget."));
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
		TWeakObjectPtr<UWorld> World;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingGameState> GS;
		TWeakObjectPtr<AHurlingSliotar> Sliotar;
		TUniquePtr<FRestoreGuard> Guard;
		TUniquePtr<FParallelAnimGuard> ParallelGuard;
		TMap<TWeakObjectPtr<AHurlingPlayer>, float> PreScanCooldowns;
		TMap<TWeakObjectPtr<AHurlingPlayer>, bool> PreControlled;
		TWeakObjectPtr<AHurlingPlayer> SeedCarrier;
		TWeakObjectPtr<AHurlingPlayer> TrackedCarrier;
		TWeakObjectPtr<AHurlingPlayer> SetPieceTaker;
		uint64 PreHomeScan = 0;
		uint64 PreAwayScan = 0;
		uint64 OtherDecideBefore = 0;
		uint32 TrackedStartCount = 0;
		uint32 TakerActStart = 0;
		int32 LiveScanFrames = 0;
		int32 SimFramesLeft = 0;
		int32 LastShotNum = 0;
		int32 OpenPlayLaunches = 0;
		int32 FrameBudget = 0;
		int32 HumanWaitFrames = 0;
		bool bTrackedHadAccepted = false;
		ESliotarState PrevBallState = ESliotarState::Loose;
		double Deadline = 0.0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR4TeamBrainDecisionsTest,
	"HurlingGame.RF.NeonBlind.RF4.PR4.TeamBrainDecisions",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR4TeamBrainDecisionsTest::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF4_4::FWorldHandles H;
	if (!HurlNeonBlindRF4_4::AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF4_4::FTeamBrainDecisionsCmd(*this, H));
	return true;
}

#endif
