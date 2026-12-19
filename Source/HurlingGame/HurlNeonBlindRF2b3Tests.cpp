#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF2b PR 3: UHurlPlayResolver
// Written strictly from rf2b-spec.md (v2) §3.5, §8.4.
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlDrillDirector.h"
#include "HurlPlayResolver.h"
#include "HurlingGameState.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF2b3
{
	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		UHurlPlayResolver* Resolver = nullptr;
		UHurlDrillDirector* Drill = nullptr;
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
					Out.Resolver = Mode->GetPlayResolver();
					Out.Drill = Mode->GetDrillDirector();
					return Test.TestNotNull(TEXT("GameState"), Out.GameState)
						&& Test.TestNotNull(TEXT("PlayResolver"), Out.Resolver)
						&& Test.TestNotNull(TEXT("DrillDirector"), Out.Drill);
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

		~FRestoreGuard()
		{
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
	};

	AHurlingPlayer* BruteForceNearestMatchPlayer(const AHurlingPracticeMode& Mode, bool bHome, const FVector& Position,
		const AHurlingPlayer* Skip, const FVector& Facing, bool bIncludeKeeper)
	{
		AHurlingPlayer* Best = nullptr;
		double BestSq = TNumericLimits<double>::Max();
		for (AHurlingPlayer* Player : Mode.GetMatchTeam(bHome))
		{
			if (!IsValid(Player) || Player == Skip || (Player->IsKeeper() && !bIncludeKeeper))
			{
				continue;
			}
			const FVector Delta = Player->GetActorLocation() - Position;
			const double DistSq = Delta.SizeSquared2D();
			if (DistSq < BestSq && (Facing.IsNearlyZero() || FVector::DotProduct(Facing, Delta.GetSafeNormal2D()) >= 0.20))
			{
				BestSq = DistSq;
				Best = Player;
			}
		}
		return Best;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b3_PlayResolver,
	"HurlingGame.RF.NeonBlind.RF2b.PR3.PlayResolver",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b3_PlayResolver::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b3;

	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	FRestoreGuard Guard(*H.Mode, *H.Controller, *H.GameState);

	// 1. Planned run lifecycle & Keeper read (Contact drill).
	H.Mode->SetDrill(*H.Controller, EPracticeDrill::Contact);
	H.Mode->ResetDrill(*H.Controller, false);
	AHurlingPlayer* Captain = Cast<AHurlingPlayer>(H.Controller->GetPawn());
	AHurlingPlayer* Teammate = Captain ? H.Mode->GetTeammate(*Captain) : nullptr;
	if (!TestNotNull(TEXT("Contact Captain"), Captain) || !TestNotNull(TEXT("Contact Teammate"), Teammate))
	{
		return false;
	}

	const FVector ToMate = (Teammate->GetActorLocation() - Captain->GetActorLocation()).GetSafeNormal2D();
	H.Mode->GetSliotar()->GiveTo(*Captain);
	H.Mode->LaunchThroughBall(*Captain, Teammate, ToMate, 1.f, EHurlPassAssist::Assisted);
	TestTrue(TEXT("Planned run active after LaunchThroughBall"), H.Resolver->IsPlannedRunActive(*Teammate));
	TestEqual(TEXT("PlannedRun.Runner == Teammate"), H.Resolver->GetPlannedRun().Runner.Get(), Teammate);

	H.Mode->ResetDrill(*H.Controller, false);
	TestFalse(TEXT("Planned run inactive after ResetDrill"), H.Resolver->IsPlannedRunActive(*Teammate));

	H.Mode->GetSliotar()->GiveTo(*Captain);
	H.Mode->LaunchThroughBall(*Captain, Teammate, ToMate, 1.f, EHurlPassAssist::Assisted);
	TestTrue(TEXT("Planned run active after second LaunchThroughBall"), H.Resolver->IsPlannedRunActive(*Teammate));
	H.Resolver->OnCollection(*Teammate);
	TestFalse(TEXT("Planned run inactive after OnCollection"), H.Resolver->IsPlannedRunActive(*Teammate));

	// Keeper read in Contact drill.
	H.Resolver->BeginShotKeeperRead(*Captain);
	TestEqual(TEXT("Contact KeeperRead.Keeper == Drill keeper"), H.Resolver->GetKeeperRead().Keeper.Get(), H.Drill->GetKeeper());
	TestTrue(TEXT("Contact KeeperRead.bOpen"), H.Resolver->GetKeeperRead().bOpen);

	// OnScore in drill.
	H.Resolver->OnScore(true, 1.0);
	TestEqual(TEXT("Drill OnScore goal banner"), H.GameState->GetScoreBannerText(), FString(TEXT("GOAL!")));
	TestEqual(TEXT("Drill OnScore color"), H.GameState->GetScoreBannerColor(), FColor(33, 99, 123));
	TestEqual(TEXT("Drill OnScore remaining"), H.GameState->GetScoreBannerRemaining(), 2.4f);

	H.Resolver->OnScore(false, 1.0);
	TestEqual(TEXT("Drill OnScore point banner"), H.GameState->GetScoreBannerText(), FString(TEXT("POINT!")));

	// 2. Match mode: RNG differential, Keeper read, Facade differentials, NearestMatchPlayer, OnScore, Sideline clears planned run.
	if (H.Mode->GetMatchOptions().bBeAPro)
	{
		H.Mode->SetBeAPro(*H.Controller, false, H.Mode->GetMatchOptions().ProShirt);
	}
	H.Mode->SetDrill(*H.Controller, EPracticeDrill::Match);
	H.Mode->TakePendingMatchRestartForTest(*H.Controller);

	const auto& HomeTeam = H.Mode->GetMatchTeam(true);
	const auto& AwayTeam = H.Mode->GetMatchTeam(false);
	if (!TestEqual(TEXT("HomeTeam size"), HomeTeam.Num(), HurlingMatch::TeamSize)
		|| !TestEqual(TEXT("AwayTeam size"), AwayTeam.Num(), HurlingMatch::TeamSize))
	{
		return false;
	}

	AHurlingPlayer* HomeShooter = HomeTeam[10].Get();
	AHurlingPlayer* AwayKeeper = AwayTeam[0].Get();
	if (!TestNotNull(TEXT("HomeShooter"), HomeShooter) || !TestNotNull(TEXT("AwayKeeper"), AwayKeeper))
	{
		return false;
	}

	// RNG differential (I5): SampleMatchShotError, SampleMatchStrikeError, SampleMatchPassError.
	const int32 TestSeed = 424242;
	const FVector AimDir = FVector::ForwardVector;
	{
		H.Mode->SeedMatchAIRng(TestSeed);
		const FHurlStrikeErrorSample A = H.Mode->SampleMatchShotError(*HomeShooter, AimDir, 3500.0, EHurlStrikeKind::Point, 0.8f, false);
		const int32 SeedA = H.Mode->GetMatchAIRng().GetCurrentSeed();

		H.Mode->SeedMatchAIRng(TestSeed);
		const FHurlStrikeErrorSample B = H.Resolver->SampleMatchShotError(*HomeShooter, AimDir, 3500.0, EHurlStrikeKind::Point, 0.8f, false);
		const int32 SeedB = H.Mode->GetMatchAIRng().GetCurrentSeed();

		TestEqual(TEXT("ShotError DirectionSigmaDeg"), A.DirectionSigmaDeg, B.DirectionSigmaDeg);
		TestEqual(TEXT("ShotError ElevationSigmaDeg"), A.ElevationSigmaDeg, B.ElevationSigmaDeg);
		TestEqual(TEXT("ShotError PowerSigmaFrac"), A.PowerSigmaFrac, B.PowerSigmaFrac);
		TestEqual(TEXT("ShotError SnatchChance"), A.SnatchChance, B.SnatchChance);
		TestEqual(TEXT("ShotError DirectionErrorDeg"), A.DirectionErrorDeg, B.DirectionErrorDeg);
		TestEqual(TEXT("ShotError ElevationErrorDeg"), A.ElevationErrorDeg, B.ElevationErrorDeg);
		TestEqual(TEXT("ShotError PowerMultiplier"), A.PowerMultiplier, B.PowerMultiplier);
		TestEqual(TEXT("ShotError shared RNG seed equal"), SeedA, SeedB);
		TestNotEqual(TEXT("ShotError drew from RNG"), SeedA, TestSeed);
	}
	{
		H.Mode->SeedMatchAIRng(TestSeed);
		const FHurlPassErrorSample A = H.Mode->SampleMatchStrikeError(*HomeShooter, AimDir, 2200.0, false, false, true);
		const int32 SeedA = H.Mode->GetMatchAIRng().GetCurrentSeed();

		H.Mode->SeedMatchAIRng(TestSeed);
		const FHurlPassErrorSample B = H.Resolver->SampleMatchStrikeError(*HomeShooter, AimDir, 2200.0, false, false, true);
		const int32 SeedB = H.Mode->GetMatchAIRng().GetCurrentSeed();

		TestEqual(TEXT("StrikeError DirectionSigmaDeg"), A.DirectionSigmaDeg, B.DirectionSigmaDeg);
		TestEqual(TEXT("StrikeError PowerSigmaFrac"), A.PowerSigmaFrac, B.PowerSigmaFrac);
		TestEqual(TEXT("StrikeError MishitChance"), A.MishitChance, B.MishitChance);
		TestEqual(TEXT("StrikeError DirectionErrorDeg"), A.DirectionErrorDeg, B.DirectionErrorDeg);
		TestEqual(TEXT("StrikeError PowerMultiplier"), A.PowerMultiplier, B.PowerMultiplier);
		TestEqual(TEXT("StrikeError bMishit"), A.bMishit, B.bMishit);
		TestEqual(TEXT("StrikeError shared RNG seed equal"), SeedA, SeedB);
		TestNotEqual(TEXT("StrikeError drew from RNG"), SeedA, TestSeed);
	}
	{
		H.Mode->SeedMatchAIRng(TestSeed);
		const FHurlPassErrorSample A = H.Mode->SampleMatchPassError(*HomeShooter, AimDir, 2600.0, EHurlPassKind::Through, false);
		const int32 SeedA = H.Mode->GetMatchAIRng().GetCurrentSeed();

		H.Mode->SeedMatchAIRng(TestSeed);
		const FHurlPassErrorSample B = H.Resolver->SampleMatchPassError(*HomeShooter, AimDir, 2600.0, EHurlPassKind::Through, false);
		const int32 SeedB = H.Mode->GetMatchAIRng().GetCurrentSeed();

		TestEqual(TEXT("PassError DirectionSigmaDeg"), A.DirectionSigmaDeg, B.DirectionSigmaDeg);
		TestEqual(TEXT("PassError PowerSigmaFrac"), A.PowerSigmaFrac, B.PowerSigmaFrac);
		TestEqual(TEXT("PassError MishitChance"), A.MishitChance, B.MishitChance);
		TestEqual(TEXT("PassError DirectionErrorDeg"), A.DirectionErrorDeg, B.DirectionErrorDeg);
		TestEqual(TEXT("PassError PowerMultiplier"), A.PowerMultiplier, B.PowerMultiplier);
		TestEqual(TEXT("PassError bMishit"), A.bMishit, B.bMishit);
		TestEqual(TEXT("PassError shared RNG seed equal"), SeedA, SeedB);
		TestNotEqual(TEXT("PassError drew from RNG"), SeedA, TestSeed);
	}

	// Keeper read in Match.
	H.Resolver->BeginShotKeeperRead(*HomeShooter);
	const auto& KR = H.Resolver->GetKeeperRead();
	TestEqual(TEXT("Match KeeperRead.Keeper == AwayTeam[0]"), KR.Keeper.Get(), AwayKeeper);
	TestTrue(TEXT("Match KeeperRead.bOpen"), KR.bOpen);
	TestEqual(TEXT("Match KeeperRead.StruckAt"), KR.StruckAt, H.World->GetTimeSeconds());
	TestEqual(TEXT("Match KeeperRead.KeeperY"), KR.KeeperY, AwayKeeper->GetActorLocation().Y);

	// Facade differentials across 4 hurlers x 4 directions.
	const int32 SampleIndices[] = {4, 7, 10, 13};
	const FVector Dirs[] = {
		FVector(1.0, 0.0, 0.0),
		FVector(0.0, 1.0, 0.0),
		FVector(-1.0, 0.0, 0.0),
		FVector(0.70710678, -0.70710678, 0.0),
	};
	for (int32 Idx : SampleIndices)
	{
		const AHurlingPlayer* P = HomeTeam[Idx].Get();
		if (!P)
		{
			continue;
		}
		TestEqual(TEXT("CanSwitchHurler diff"), H.Mode->CanSwitchHurler(*P), H.Resolver->CanSwitchHurler(*P));
		TestEqual(TEXT("FindSwitchTarget(Zero) diff"),
			H.Mode->FindSwitchTarget(*P, FVector::ZeroVector),
			H.Resolver->FindSwitchTarget(*P, FVector::ZeroVector));
		TestEqual(TEXT("GetNearestOpponentDistanceCm diff"),
			H.Mode->GetNearestOpponentDistanceCm(*P, P->GetActorLocation()),
			H.Resolver->GetNearestOpponentDistanceCm(*P, P->GetActorLocation()));
		TestEqual(TEXT("GetDefendingKeeper diff"),
			H.Mode->GetDefendingKeeper(*P),
			H.Resolver->GetDefendingKeeper(*P));

		for (const FVector& Dir : Dirs)
		{
			TestEqual(TEXT("FindReceiver diff"), H.Mode->FindReceiver(*P, Dir), H.Resolver->FindReceiver(*P, Dir));
			TestEqual(TEXT("FindThroughBallReceiver diff"),
				H.Mode->FindThroughBallReceiver(*P, Dir),
				H.Resolver->FindThroughBallReceiver(*P, Dir));
			double ScoreM = 0.0;
			double ScoreR = 0.0;
			TestEqual(TEXT("FindBestAIPassTarget diff"),
				H.Mode->FindBestAIPassTarget(*P, ScoreM, Dir),
				H.Resolver->FindBestAIPassTarget(*P, ScoreR, Dir));
			TestEqual(TEXT("FindBestAIPassTarget score diff"), ScoreM, ScoreR);
			TestEqual(TEXT("FindSwitchTarget(Dir) diff"),
				H.Mode->FindSwitchTarget(*P, Dir),
				H.Resolver->FindSwitchTarget(*P, Dir));
		}
	}
	TestEqual(TEXT("GetBallTackleState diff"), H.Mode->GetBallTackleState(), H.Resolver->GetBallTackleState());

	// NearestMatchPlayer against brute force (keeper excluded by default, facing filter >= 0.20).
	const FVector ProbePos(500.0, -300.0, 0.0);
	for (const bool bHome : {true, false})
	{
		TestEqual(TEXT("NearestMatchPlayer default"),
			H.Resolver->NearestMatchPlayer(bHome, ProbePos),
			BruteForceNearestMatchPlayer(*H.Mode, bHome, ProbePos, nullptr, FVector::ZeroVector, false));
		TestEqual(TEXT("NearestMatchPlayer with facing"),
			H.Resolver->NearestMatchPlayer(bHome, ProbePos, nullptr, FVector::ForwardVector, false),
			BruteForceNearestMatchPlayer(*H.Mode, bHome, ProbePos, nullptr, FVector::ForwardVector, false));
		TestEqual(TEXT("NearestMatchPlayer include keeper"),
			H.Resolver->NearestMatchPlayer(bHome, FVector(HurlingPractice::GoalLine, 0.0, 0.0), nullptr, FVector::ZeroVector, true),
			BruteForceNearestMatchPlayer(*H.Mode, bHome, FVector(HurlingPractice::GoalLine, 0.0, 0.0), nullptr, FVector::ZeroVector, true));
	}

	// OnScore in Match: byte-equal banner with U+2022 bullet, club jersey, 3.2s remaining.
	const double HomeEnd = H.Mode->AttackEnd(true);
	const HurlingMatch::FClub& HomeClub = H.Mode->GetMatchOptions().Club(true);
	const HurlingMatch::FScore& HomeScore = H.Mode->GetMatchScore(true);
	H.Resolver->OnScore(false, HomeEnd);
	const FString ExpectedBanner = FString::Printf(TEXT("POINT!   \u2022   %s %d-%02d"),
		HomeClub.Name, HomeScore.Goals, HomeScore.Points);
	TestEqual(TEXT("Match OnScore banner byte-equal"), H.GameState->GetScoreBannerText(), ExpectedBanner);
	TestEqual(TEXT("Match OnScore color == club jersey"), H.GameState->GetScoreBannerColor(), HomeClub.Jersey);
	TestEqual(TEXT("Match OnScore remaining == 3.2"), H.GameState->GetScoreBannerRemaining(), 3.2f);

	// Forced sideline clears planned run for everyone.
	AHurlingPlayer* Passer = HomeTeam[7].Get();
	AHurlingPlayer* Runner = HomeTeam[10].Get();
	if (Passer && Runner)
	{
		H.Mode->GetSliotar()->GiveTo(*Passer);
		const FVector PassDir = (Runner->GetActorLocation() - Passer->GetActorLocation()).GetSafeNormal2D();
		H.Resolver->LaunchThroughBall(*Passer, Runner, PassDir, 1.f, EHurlPassAssist::Assisted);
		TestTrue(TEXT("Match planned run active before sideline"), H.Resolver->IsPlannedRunActive(*Runner));

		H.Mode->ObserveMatchBall(
			FVector(0.0, HurlingPractice::Touchline - 50.0, 50.0),
			FVector(0.0, HurlingPractice::Touchline + 120.0, 50.0));
		for (AHurlingPlayer* P : HomeTeam)
		{
			if (IsValid(P))
			{
				TestFalse(TEXT("Sideline clears planned run"), H.Resolver->IsPlannedRunActive(*P));
			}
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
