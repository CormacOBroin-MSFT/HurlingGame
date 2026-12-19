#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF4 PR 3: UHurlTeamBrain scaffolding + side guidance
// Written strictly from rf4-spec.md (v3) §2.1, §3.3–3.4, §10.0, §10.3.
// =============================================================================

#include "Components/ActorComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "HurlAIAgentComponent.h"
#include "HurlAITuning.h"
#include "HurlMatchDirector.h"
#include "HurlMatchRules.h"
#include "HurlPlayResolver.h"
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
#include "Tickable.h"

namespace HurlNeonBlindRF4_3
{
	static_assert(!TIsDerivedFrom<UHurlTeamBrain, AActor>::Value, "UHurlTeamBrain must not be AActor");
	static_assert(!TIsDerivedFrom<UHurlTeamBrain, UActorComponent>::Value, "UHurlTeamBrain must not be UActorComponent");
	static_assert(!TIsDerivedFrom<UHurlTeamBrain, FTickableGameObject>::Value, "UHurlTeamBrain must not be FTickableGameObject");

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

	int32 CountWorldActors(UWorld* World)
	{
		int32 Count = 0;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (IsValid(*It))
			{
				++Count;
			}
		}
		return Count;
	}

	bool IsLivePostFrame(const AHurlingPracticeMode& Mode, UWorld* World)
	{
		const UHurlingReplaySubsystem* Replay = World ? World->GetSubsystem<UHurlingReplaySubsystem>() : nullptr;
		return Mode.GetMatchRestart() == HurlingMatch::ERestart::None
			&& Mode.GetReadySetPiece() == HurlingMatch::ERestart::None
			&& (!Replay || !Replay->IsPlayingReplay());
	}

	class FTeamBrainOwnershipCmd final : public IAutomationLatentCommand
	{
	public:
		FTeamBrainOwnershipCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, World(InH.World)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
			, ParallelGuard(MakeUnique<FParallelAnimGuard>())
			, Deadline(FPlatformTime::Seconds() + 90.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			UWorld* W = World.Get();
			if (!M || !Controller || !W || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("RF4-3 TeamBrainOwnership timed out or lost world."));
				return true;
			}

			if (Phase == 0)
			{
				HomeBrain = M->GetTeamBrain(true);
				AwayBrain = M->GetTeamBrain(false);
				if (!Test.TestNotNull(TEXT("HomeTeamBrain"), HomeBrain.Get())
					|| !Test.TestNotNull(TEXT("AwayTeamBrain"), AwayBrain.Get()))
				{
					return true;
				}
				Test.TestNotEqual(TEXT("Brains distinct"), HomeBrain.Get(), AwayBrain.Get());
				Test.TestEqual(TEXT("HomeBrain Outer == Mode"), HomeBrain->GetOuter(), static_cast<UObject*>(M));
				Test.TestEqual(TEXT("AwayBrain Outer == Mode"), AwayBrain->GetOuter(), static_cast<UObject*>(M));
				Test.TestTrue(TEXT("HomeBrain IsHomeSide()"), HomeBrain->IsHomeSide());
				Test.TestFalse(TEXT("AwayBrain !IsHomeSide()"), AwayBrain->IsHomeSide());

				M->StopSimMatch();
				M->SetDrill(*Controller, EPracticeDrill::Match);
				const int32 ActorsBefore = CountWorldActors(W);
				const EPracticeDrill Cycle[] = {
					EPracticeDrill::Setup,
					EPracticeDrill::FirstTouch,
					EPracticeDrill::Contact,
					EPracticeDrill::Solo,
					EPracticeDrill::Match
				};
				for (const EPracticeDrill D : Cycle)
				{
					M->SetDrill(*Controller, D);
					Test.TestEqual(TEXT("HomeBrain persists across SetDrill"), M->GetTeamBrain(true), HomeBrain.Get());
					Test.TestEqual(TEXT("AwayBrain persists across SetDrill"), M->GetTeamBrain(false), AwayBrain.Get());
				}
				Test.TestEqual(TEXT("World actor count unchanged by SetDrill cycle"), CountWorldActors(W), ActorsBefore);

				// Half-time persistence: StartSimMatch(20s) and tick until half 2 (20s live clock + throw-in/stoppages/3s half-time delay).
				M->StartSimMatch(20.f, FVector2D::ZeroVector, 120600);
				Test.TestEqual(TEXT("HomeBrain persists across StartSimMatch"), M->GetTeamBrain(true), HomeBrain.Get());
				Test.TestEqual(TEXT("AwayBrain persists across StartSimMatch"), M->GetTeamBrain(false), AwayBrain.Get());
				HalfTimeFrames = 4500;
				Phase = 1;
				return false;
			}
			if (Phase == 1)
			{
				if (M->GetMatchHalf() >= 2 || --HalfTimeFrames <= 0)
				{
					Test.TestTrue(TEXT("Reached second half"), M->GetMatchHalf() >= 2);
					Test.TestEqual(TEXT("HomeBrain persists across half-time"), M->GetTeamBrain(true), HomeBrain.Get());
					Test.TestEqual(TEXT("AwayBrain persists across half-time"), M->GetTeamBrain(false), AwayBrain.Get());
					Test.TestTrue(TEXT("HomeBrain IsHomeSide still true in half 2"), HomeBrain->IsHomeSide());
					Test.TestFalse(TEXT("AwayBrain IsHomeSide still false in half 2"), AwayBrain->IsHomeSide());
					M->StopSimMatch();
					return true;
				}
				return false;
			}
			return true;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<UWorld> World;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingGameState> GS;
		TUniquePtr<FRestoreGuard> Guard;
		TUniquePtr<FParallelAnimGuard> ParallelGuard;
		TWeakObjectPtr<UHurlTeamBrain> HomeBrain;
		TWeakObjectPtr<UHurlTeamBrain> AwayBrain;
		double Deadline = 0.0;
		int32 Phase = 0;
		int32 HalfTimeFrames = 0;
	};

	class FTeamBrainSideCmd final : public IAutomationLatentCommand
	{
	public:
		FTeamBrainSideCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, World(InH.World)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Sliotar(InH.Sliotar)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
			, ParallelGuard(MakeUnique<FParallelAnimGuard>())
			, Deadline(FPlatformTime::Seconds() + 60.0)
		{
		}

		void SnapshotPreFrame(AHurlingPracticeMode& M)
		{
			PreCounts.Reset();
			PrePlanned.Reset();
			PreControlled.Reset();
			UHurlPlayResolver* Resolver = M.GetPlayResolver();
			for (const bool bHome : {true, false})
			{
				for (AHurlingPlayer* P : M.GetMatchTeam(bHome))
				{
					if (IsValid(P) && P->GetAIAgent())
					{
						PreCounts.Add(P, P->GetAIAgent()->GetMovementIntentCount());
						PrePlanned.Add(P, Resolver && Resolver->IsPlannedRunActive(*P));
						PreControlled.Add(P, P->IsPlayerControlled());
					}
				}
			}
			PreHomeGuide = M.GetTeamBrain(true)->GetLastGuideFrame();
			PreAwayGuide = M.GetTeamBrain(false)->GetLastGuideFrame();
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			AHurlingSliotar* Ball = Sliotar.Get();
			UWorld* W = World.Get();
			if (!M || !Controller || !Ball || !W || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("RF4-3 TeamBrainSide timed out or lost world."));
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

			switch (Phase)
			{
			case 0:
			{
				M->StopSimMatch();
				if (M->IsBeAPro())
				{
					M->SetBeAPro(*Controller, false, 11);
				}
				M->SetDrill(*Controller, EPracticeDrill::Match);
				M->TakePendingMatchRestartForTest(*Controller);
				LiveCount = 0;
				SnapshotPreFrame(*M);
				Phase = 1;
				return false;
			}
			case 1:
			{
				// Verify per-frame seams + movement intent counts over 120 live frames.
				if (IsLivePostFrame(*M, W))
				{
					++LiveCount;
					Test.TestEqual(TEXT("HomeBrain LastGuideFrame"), HomeBrain->GetLastGuideFrame(), GFrameCounter);
					Test.TestEqual(TEXT("AwayBrain LastGuideFrame"), AwayBrain->GetLastGuideFrame(), GFrameCounter);
					Test.TestEqual(TEXT("Director GetChaser(true) == HomeBrain"), MatchDir->GetChaser(true), static_cast<const AHurlingPlayer*>(HomeBrain->GetChaser()));
					Test.TestEqual(TEXT("Director GetChaser(false) == AwayBrain"), MatchDir->GetChaser(false), static_cast<const AHurlingPlayer*>(AwayBrain->GetChaser()));
					for (const bool bHome : {true, false})
					{
						for (int32 i = 0; i < HurlingMatch::TeamSize; ++i)
						{
							Test.TestTrue(TEXT("Mode GetRoleSpot == Brain GetRoleSpot"),
								M->GetRoleSpot(bHome, i).Equals(M->GetTeamBrain(bHome)->GetRoleSpot(i), 1e-6));
						}
					}

					for (const auto& Pair : PreCounts)
					{
						AHurlingPlayer* P = Pair.Key.Get();
						if (!IsValid(P) || !P->GetAIAgent())
						{
							continue;
						}
						const uint32 NowCnt = P->GetAIAgent()->GetMovementIntentCount();
						const bool bWasPlanned = PrePlanned.FindRef(P);
						const bool bWasControlled = PreControlled.FindRef(P);
						if (bWasControlled || bWasPlanned)
						{
							Test.TestEqual(TEXT("Human/planned-run movement intent +0"), NowCnt, Pair.Value);
						}
						else
						{
							Test.TestEqual(TEXT("AI hurler movement intent +1"), NowCnt, Pair.Value + 1);
							Test.TestEqual(TEXT("AI hurler LastMovementIntent Frame"), P->GetAIAgent()->GetLastMovementIntent().Frame, GFrameCounter);
						}
					}
				}

				if (LiveCount >= 120)
				{
					// Forced sideline -> both chasers null, stoppage frame issues +0 intents.
					M->ObserveMatchBall(FVector(0.0, HurlingPractice::Touchline - 50.0, 22.0),
						FVector(0.0, HurlingPractice::Touchline + 50.0, 22.0));
					Test.TestNull(TEXT("HomeBrain chaser null after sideline"), HomeBrain->GetChaser());
					Test.TestNull(TEXT("AwayBrain chaser null after sideline"), AwayBrain->GetChaser());
					SnapshotPreFrame(*M);
					Phase = 2;
					return false;
				}
				SnapshotPreFrame(*M);
				return false;
			}
			case 2:
			{
				// Stoppage frame check: +0 intents and GuideFrame did not advance.
				Test.TestEqual(TEXT("Stoppage HomeBrain LastGuideFrame unchanged"), HomeBrain->GetLastGuideFrame(), PreHomeGuide);
				Test.TestEqual(TEXT("Stoppage AwayBrain LastGuideFrame unchanged"), AwayBrain->GetLastGuideFrame(), PreAwayGuide);
				for (const auto& Pair : PreCounts)
				{
					if (AHurlingPlayer* P = Pair.Key.Get())
					{
						Test.TestEqual(TEXT("Stoppage movement intent +0"), P->GetAIAgent()->GetMovementIntentCount(), Pair.Value);
					}
				}

				// LB swap check: live play, swap human off captain -> next live frame old captain gets intent, new human doesn't.
				M->TakePendingMatchRestartForTest(*Controller);
				M->SetDrill(*Controller, EPracticeDrill::Match);
				M->TakePendingMatchRestartForTest(*Controller);
				OldHuman = Cast<AHurlingPlayer>(Controller->GetPawn());
				NewHuman = M->GetMatchTeam(true)[5].Get();
				if (NewHuman == OldHuman)
				{
					NewHuman = M->GetMatchTeam(true)[6].Get();
				}
				OldScanNum = OldHuman->GetAIAgent()->GetScannedTeammates().Num();
				OldRecKind = OldHuman->GetAIAgent()->GetAIReceptionState().Kind;
				Controller->SelectHurler(*NewHuman, false);
				Test.TestEqual(TEXT("LB swap keeps scan memory"), OldHuman->GetAIAgent()->GetScannedTeammates().Num(), OldScanNum);
				Test.TestEqual(TEXT("LB swap keeps reception kind"), OldHuman->GetAIAgent()->GetAIReceptionState().Kind, OldRecKind);
				SnapshotPreFrame(*M);
				Phase = 3;
				return false;
			}
			case 3:
			{
				if (IsLivePostFrame(*M, W))
				{
					Test.TestEqual(TEXT("Old human gets +1 movement intent after LB swap"),
						OldHuman->GetAIAgent()->GetMovementIntentCount(), PreCounts.FindRef(OldHuman) + 1);
					Test.TestEqual(TEXT("New human gets +0 movement intent after LB swap"),
						NewHuman->GetAIAgent()->GetMovementIntentCount(), PreCounts.FindRef(NewHuman));

					// Keeper + Chaser goldens in AI-vs-AI sim (S3: no possessed human).
					M->StartSimMatch(180.f, FVector2D::ZeroVector, 120600);
					M->TakePendingMatchRestartForTest(*Controller);
					Ball->PlaceLoose(FVector(1200.0, 2000.0, 22.0));
					Phase = 4;
				}
				else
				{
					SnapshotPreFrame(*M);
				}
				return false;
			}
			case 4:
			{
				if (IsLivePostFrame(*M, W))
				{
					const UHurlAITuning& T = UHurlAITuning::GetDefault();
					const FHurlAIDifficultyPreset& Preset = T.GetPreset(M->GetMatchOptions().Difficulty);
					const FVector ProbeBall(1200.0, 2000.0, 22.0);
					for (const bool bHome : {true, false})
					{
						AHurlingPlayer* Keeper = M->GetMatchTeam(bHome)[0].Get();
						const double Attack = M->AttackEnd(bHome);
						const FVector ExpectedDest(-HurlingPractice::KeeperLine * Attack,
							FMath::Clamp(ProbeBall.Y * T.KeeperCoverBallYFactor, -T.KeeperCoverMaxYCm, T.KeeperCoverMaxYCm), 0.0);
						const FHurlAIIntentRecord& KRec = Keeper->GetAIAgent()->GetLastMovementIntent();
						Test.TestEqual(TEXT("Keeper intent == GuideTo"), KRec.Kind, EHurlAIIntent::GuideTo);
						Test.TestTrue(TEXT("Keeper cover dest"), KRec.Target.Equals(ExpectedDest, 1.0));
						Test.TestEqual(TEXT("Keeper cover pace"), KRec.Pace, T.KeeperCoverPace);
						Test.TestTrue(TEXT("Keeper cover bGuard"), KRec.bGuard);
						Test.TestFalse(TEXT("Keeper cover !bSprint"), KRec.bSprint);

						AHurlingPlayer* Chaser = M->GetTeamBrain(bHome)->GetChaser();
						if (Test.TestNotNull(TEXT("Sim chaser non-null"), Chaser))
						{
							Test.TestFalse(TEXT("Sim chaser not keeper"), Chaser->IsKeeper());
							const FHurlAIIntentRecord& CRec = Chaser->GetAIAgent()->GetLastMovementIntent();
							Test.TestTrue(TEXT("Chaser targets InsidePitch(Ball)"),
								CRec.Target.Equals(HurlMatchRules::InsidePitch(ProbeBall), 25.0));
							Test.TestEqual(TEXT("Chaser Pace == Preset.ChasePace"), CRec.Pace, Preset.ChasePace);
						}
					}

					// Be a Pro check (120 live frames).
					M->StopSimMatch();
					M->SetBeAPro(*Controller, true, 11);
					M->TakePendingMatchRestartForTest(*Controller);
					ProPawn = M->GetProHurler();
					if (!Test.TestNotNull(TEXT("ProPawn"), ProPawn.Get()))
					{
						return true;
					}
					ProMovStart = ProPawn->GetAIAgent()->GetMovementIntentCount();
					ProFrames = 0;
					Phase = 5;
				}
				return false;
			}
			case 5:
			{
				if (IsLivePostFrame(*M, W))
				{
					++ProFrames;
					Test.TestNotEqual(TEXT("Be a Pro: HomeChaser != Pro"), HomeBrain->GetChaser(), ProPawn.Get());
					Test.TestEqual(TEXT("Be a Pro: Pro gets +0 movement intents"),
						ProPawn->GetAIAgent()->GetMovementIntentCount(), ProMovStart);
					Test.TestTrue(TEXT("Be a Pro: GetProIndicator().bValid"), M->GetProIndicator().bValid);
				}
				if (ProFrames >= 120)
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
		TWeakObjectPtr<UWorld> World;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingGameState> GS;
		TWeakObjectPtr<AHurlingSliotar> Sliotar;
		TUniquePtr<FRestoreGuard> Guard;
		TUniquePtr<FParallelAnimGuard> ParallelGuard;
		TMap<TWeakObjectPtr<AHurlingPlayer>, uint32> PreCounts;
		TMap<TWeakObjectPtr<AHurlingPlayer>, bool> PrePlanned;
		TMap<TWeakObjectPtr<AHurlingPlayer>, bool> PreControlled;
		TWeakObjectPtr<AHurlingPlayer> OldHuman;
		TWeakObjectPtr<AHurlingPlayer> NewHuman;
		TWeakObjectPtr<AHurlingPlayer> ProPawn;
		uint64 PreHomeGuide = 0;
		uint64 PreAwayGuide = 0;
		uint32 ProMovStart = 0;
		int32 OldScanNum = 0;
		EHurlReceptionKind OldRecKind = EHurlReceptionKind::None;
		double Deadline = 0.0;
		int32 Phase = 0;
		int32 LiveCount = 0;
		int32 ProFrames = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR3TeamBrainOwnershipTest,
	"HurlingGame.RF.NeonBlind.RF4.PR3.TeamBrainOwnership",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR3TeamBrainOwnershipTest::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF4_3::FWorldHandles H;
	if (!HurlNeonBlindRF4_3::AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF4_3::FTeamBrainOwnershipCmd(*this, H));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR3TeamBrainSideTest,
	"HurlingGame.RF.NeonBlind.RF4.PR3.TeamBrainSide",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR3TeamBrainSideTest::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF4_3::FWorldHandles H;
	if (!HurlNeonBlindRF4_3::AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF4_3::FTeamBrainSideCmd(*this, H));
	return true;
}

#endif
