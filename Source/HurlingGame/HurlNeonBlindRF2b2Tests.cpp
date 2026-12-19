#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF2b PR 2: Part ownership + UHurlDrillDirector
// Written strictly from rf2b-spec.md (v2) §2, §3.2–3.4, §8.2, §8.3.
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HurlDrillDirector.h"
#include "HurlMatchDirector.h"
#include "HurlModeService.h"
#include "HurlPlayResolver.h"
#include "HurlProDirector.h"
#include "HurlingGameState.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"
#include "Tickable.h"

namespace HurlNeonBlindRF2b2
{
	static_assert(!TIsDerivedFrom<UHurlDrillDirector, FTickableGameObject>::Value, "UHurlDrillDirector must not be FTickableGameObject");
	static_assert(!TIsDerivedFrom<UHurlMatchDirector, FTickableGameObject>::Value, "UHurlMatchDirector must not be FTickableGameObject");
	static_assert(!TIsDerivedFrom<UHurlProDirector, FTickableGameObject>::Value, "UHurlProDirector must not be FTickableGameObject");
	static_assert(!TIsDerivedFrom<UHurlPlayResolver, FTickableGameObject>::Value, "UHurlPlayResolver must not be FTickableGameObject");
	static_assert(!TIsDerivedFrom<UHurlDrillDirector, AActor>::Value, "UHurlDrillDirector must not be AActor");
	static_assert(!TIsDerivedFrom<UHurlMatchDirector, AActor>::Value, "UHurlMatchDirector must not be AActor");
	static_assert(!TIsDerivedFrom<UHurlProDirector, AActor>::Value, "UHurlProDirector must not be AActor");
	static_assert(!TIsDerivedFrom<UHurlPlayResolver, AActor>::Value, "UHurlPlayResolver must not be AActor");

	constexpr double FirstTouchX = HurlingPractice::GoalLine - 4500.0;

	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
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
					return Test.TestNotNull(TEXT("World GameState is AHurlingGameState"), Out.GameState);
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

	int32 CountValidActors(UWorld* World)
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

	/** Latent test driver for RF.NeonBlind.RF2b.PR2.DirectorsDrill (§8.3). */
	class FDrillDirectorCmd final : public IAutomationLatentCommand
	{
	public:
		FDrillDirectorCmd(FAutomationTestBase& InTest, const FWorldHandles& InHandles)
			: Test(InTest)
			, Mode(InHandles.Mode)
			, Controller(InHandles.Controller)
			, GameState(InHandles.GameState)
			, RestoreGuard(*InHandles.Mode, *InHandles.Controller, *InHandles.GameState)
			, Deadline(FPlatformTime::Seconds() + 45.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingGameState* GS = GameState.Get();
			if (!M || !PC || !GS || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("DirectorsDrill latent command timed out or lost world actors."));
				return true;
			}

			UHurlDrillDirector* Drill = M->GetDrillDirector();
			UHurlMatchDirector* Match = M->GetMatchDirector();
			if (!Test.TestNotNull(TEXT("DrillDirector"), Drill) || !Test.TestNotNull(TEXT("MatchDirector"), Match))
			{
				return true;
			}

			switch (Step)
			{
			case 0:
			{
				// Pawn counts and Captain identity across the full activity cycle.
				struct FCycleRow
				{
					const TCHAR* Name;
					EPracticeDrill Drill;
					int32 ExpectedPawns;
				};
				const FCycleRow Cycle[] = {
					{TEXT("Setup_Start"), EPracticeDrill::Setup, 1},
					{TEXT("FirstTouch"), EPracticeDrill::FirstTouch, 5},
					{TEXT("Contact"), EPracticeDrill::Contact, 6},
					{TEXT("Solo"), EPracticeDrill::Solo, 1},
					{TEXT("Match"), EPracticeDrill::Match, 30},
					{TEXT("Setup_End"), EPracticeDrill::Setup, 1},
				};

				M->SetDrill(*PC, EPracticeDrill::Setup);
				Captain = Cast<AHurlingPlayer>(PC->GetPawn());
				if (!Test.TestNotNull(TEXT("Captain exists in Setup"), Captain.Get()))
				{
					return true;
				}

				for (const FCycleRow& Row : Cycle)
				{
					M->SetDrill(*PC, Row.Drill);
					const int32 IterCount = CountValidHurlers(M->GetWorld());
					Test.TestEqual(*FString::Printf(TEXT("%s pawn count"), Row.Name), IterCount, Row.ExpectedPawns);

					if (Row.Drill == EPracticeDrill::FirstTouch || Row.Drill == EPracticeDrill::Contact)
					{
						int32 FacadeCount = 1; // Captain
						FacadeCount += M->GetDefenders().Num();
						if (IsValid(M->GetKeeper()))
						{
							++FacadeCount;
						}
						if (IsValid(M->GetTeammate(*Captain)))
						{
							++FacadeCount;
						}
						Test.TestEqual(*FString::Printf(TEXT("%s facade pawn count"), Row.Name), FacadeCount, Row.ExpectedPawns);
					}
					else if (Row.Drill == EPracticeDrill::Match)
					{
						Test.TestTrue(TEXT("Match HomeTeam has >= 11"), M->GetMatchTeam(true).Num() >= 11);
						if (M->GetMatchTeam(true).Num() > 10)
						{
							Test.TestEqual(TEXT("Captain == HomeTeam[10] in Match"), M->GetMatchTeam(true)[10].Get(), Captain.Get());
						}
					}
					Test.TestTrue(*FString::Printf(TEXT("%s Captain stays valid"), Row.Name), IsValid(Captain.Get()));
				}

				// Contact facade differentials + ResetDrill(true/false).
				M->SetDrill(*PC, EPracticeDrill::Contact);
				Test.TestEqual(TEXT("Mode->GetDefenders() same array object as Drill->GetDefenders()"),
					&M->GetDefenders(), &Drill->GetDefenders());
				Test.TestEqual(TEXT("GetKeeper differential"), M->GetKeeper(), Drill->GetKeeper());
				Test.TestEqual(TEXT("GetTeammate differential"), M->GetTeammate(*Captain), Drill->GetTeammate(*Captain));
				Test.TestEqual(TEXT("IsClearanceComing differential"), M->IsClearanceComing(), Drill->IsClearanceComing());

				M->ResetDrill(*PC, true);
				Test.TestTrue(TEXT("ResetDrill(true): IsRepEngaged"), Drill->IsRepEngaged());
				Test.TestFalse(TEXT("ResetDrill(true): !IsRepStarted"), Drill->IsRepStarted());
				Test.TestEqual(TEXT("ResetDrill(true): GetRivalCarryTime == 0"), Drill->GetRivalCarryTime(), 0.f);
				Test.TestEqual(TEXT("ResetDrill(true): GS->GetRepTimeLeft == 30"), GS->GetRepTimeLeft(), 30.f);
				if (Test.TestTrue(TEXT("Defenders non-empty"), M->GetDefenders().Num() > 0))
				{
					Test.TestEqual(TEXT("ResetDrill(true): Sliotar carrier == Defenders[0]"),
						M->GetSliotar()->GetCarrier(), M->GetDefenders()[0].Get());
				}

				M->ResetDrill(*PC, false);
				Test.TestFalse(TEXT("ResetDrill(false): !IsRepEngaged"), Drill->IsRepEngaged());

				// Record tick stamps before waiting 1 frame in Contact.
				DrillFrameBefore = Drill->GetLastTickFrame();
				MatchFrameBefore = Match->GetLastTickFrame();
				Step = 1;
				return false;
			}
			case 1:
			{
				// After 1 world frame in Contact: Drill advances, Match unchanged.
				Test.TestTrue(TEXT("Contact frame: Drill->GetLastTickFrame() advanced"),
					Drill->GetLastTickFrame() > DrillFrameBefore);
				Test.TestEqual(TEXT("Contact frame: Match->GetLastTickFrame() unchanged"),
					Match->GetLastTickFrame(), MatchFrameBefore);

				// Switch to Match and record Drill stamp.
				M->SetDrill(*PC, EPracticeDrill::Match);
				DrillFrameBefore = Drill->GetLastTickFrame();
				Step = 2;
				return false;
			}
			case 2:
			{
				// After 1 world frame in Match: Drill unchanged.
				Test.TestEqual(TEXT("Match frame: Drill->GetLastTickFrame() unchanged"),
					Drill->GetLastTickFrame(), DrillFrameBefore);

				// Deterministic FirstTouch "TIME UP" setup (§8.3 / S5.1).
				M->SetDrill(*PC, EPracticeDrill::FirstTouch);
				const FTransform SafeSpot(FVector(FirstTouchX - 1500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0));
				Test.TestTrue(TEXT("FirstTouch Captain ResetAt safe spot"), Captain->ResetAt(SafeSpot));
				M->GetSliotar()->GiveTo(*Captain);
				Step = 3;
				return false;
			}
			case 3:
			{
				// 1 frame after giving ball: rep must have started via Sliotar->IsInPossession().
				Test.TestTrue(TEXT("FirstTouch IsRepStarted() true after 1 frame"), Drill->IsRepStarted());
				Step = 4;
				return false;
			}
			case 4:
			{
				// Wait for RepDuration (30s) to expire and check exact result "TIME UP".
				if (const TCHAR* Result = GS->GetRepResult())
				{
					const FString ResultStr(Result);
					if (ResultStr != TEXT("TIME UP"))
					{
						double NearestDefCm = TNumericLimits<double>::Max();
						for (AHurlingPlayer* Def : M->GetDefenders())
						{
							if (IsValid(Def) && IsValid(Captain.Get()))
							{
								NearestDefCm = FMath::Min(NearestDefCm,
									FVector::Dist2D(Def->GetActorLocation(), Captain->GetActorLocation()));
							}
						}
						Test.AddError(FString::Printf(
							TEXT("FirstTouch expected \"TIME UP\", got \"%s\" (nearest defender %.1f cm)"),
							*ResultStr, NearestDefCm));
					}
					else
					{
						Test.TestEqual(TEXT("FirstTouch RepResult byte-equal TIME UP"), ResultStr, FString(TEXT("TIME UP")));
					}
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
		FRestoreGuard RestoreGuard;
		TWeakObjectPtr<AHurlingPlayer> Captain;
		uint64 DrillFrameBefore = 0;
		uint64 MatchFrameBefore = 0;
		int32 Step = 0;
		double Deadline = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b2_Ownership,
	"HurlingGame.RF.NeonBlind.RF2b.PR2.DirectorsOwnership",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b2_Ownership::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b2;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	FRestoreGuard Guard(*H.Mode, *H.Controller, *H.GameState);

	UHurlDrillDirector* Drill = H.Mode->GetDrillDirector();
	UHurlMatchDirector* Match = H.Mode->GetMatchDirector();
	UHurlProDirector* Pro = H.Mode->GetProDirector();
	UHurlPlayResolver* Resolver = H.Mode->GetPlayResolver();
	if (!TestNotNull(TEXT("GetDrillDirector"), Drill)
		|| !TestNotNull(TEXT("GetMatchDirector"), Match)
		|| !TestNotNull(TEXT("GetProDirector"), Pro)
		|| !TestNotNull(TEXT("GetPlayResolver"), Resolver))
	{
		return false;
	}

	TestEqual(TEXT("Drill Outer == Mode"), Drill->GetOuter(), static_cast<UObject*>(H.Mode));
	TestEqual(TEXT("Match Outer == Mode"), Match->GetOuter(), static_cast<UObject*>(H.Mode));
	TestEqual(TEXT("Pro Outer == Mode"), Pro->GetOuter(), static_cast<UObject*>(H.Mode));
	TestEqual(TEXT("Resolver Outer == Mode"), Resolver->GetOuter(), static_cast<UObject*>(H.Mode));

	TestFalse(TEXT("Drill is not AActor"), Drill->IsA<AActor>());
	TestFalse(TEXT("Match is not AActor"), Match->IsA<AActor>());
	TestFalse(TEXT("Pro is not AActor"), Pro->IsA<AActor>());
	TestFalse(TEXT("Resolver is not AActor"), Resolver->IsA<AActor>());

	// Start in Setup to get baseline actor count.
	H.Mode->SetDrill(*H.Controller, EPracticeDrill::Setup);
	const int32 ActorsBefore = CountValidActors(H.World);

	struct FStepRow
	{
		const TCHAR* Name;
		EPracticeDrill Activity;
		UHurlModeDirector* ExpectedActive;
	};
	const FStepRow Cycle[] = {
		{TEXT("Setup_0"), EPracticeDrill::Setup, nullptr},
		{TEXT("FirstTouch"), EPracticeDrill::FirstTouch, Drill},
		{TEXT("Contact"), EPracticeDrill::Contact, Drill},
		{TEXT("Solo"), EPracticeDrill::Solo, Drill},
		{TEXT("Match"), EPracticeDrill::Match, Match},
		{TEXT("Setup_1"), EPracticeDrill::Setup, nullptr},
	};

	for (const FStepRow& Step : Cycle)
	{
		H.Mode->SetDrill(*H.Controller, Step.Activity);
		TestEqual(*FString::Printf(TEXT("%s Drill same instance"), Step.Name), H.Mode->GetDrillDirector(), Drill);
		TestEqual(*FString::Printf(TEXT("%s Match same instance"), Step.Name), H.Mode->GetMatchDirector(), Match);
		TestEqual(*FString::Printf(TEXT("%s Pro same instance"), Step.Name), H.Mode->GetProDirector(), Pro);
		TestEqual(*FString::Printf(TEXT("%s Resolver same instance"), Step.Name), H.Mode->GetPlayResolver(), Resolver);
		TestEqual(*FString::Printf(TEXT("%s GetActiveDirector"), Step.Name), H.Mode->GetActiveDirector(), Step.ExpectedActive);
	}

	const int32 ActorsAfter = CountValidActors(H.World);
	TestEqual(TEXT("Total actor count unchanged after full SetDrill cycle"), ActorsAfter, ActorsBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b2_Drill,
	"HurlingGame.RF.NeonBlind.RF2b.PR2.DirectorsDrill",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b2_Drill::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b2;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FDrillDirectorCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
