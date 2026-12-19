#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF4 PR 1: UHurlAITuning AI literal sweep (46 new fields)
// Written strictly from rf4-spec.md (v3) §3.5, §7.1–7.2, §10.0–10.1.
// =============================================================================

#include <type_traits>
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HurlAITuning.h"
#include "HurlMatchDirector.h"
#include "HurlMatchRules.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF4_1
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

	template <typename T>
	class FTuningFieldGuard final
	{
	public:
		FTuningFieldGuard(T UHurlAITuning::* InMember, T NewValue)
			: Tuning(&const_cast<UHurlAITuning&>(UHurlAITuning::GetDefault()))
			, Member(InMember)
			, Saved(Tuning->*Member)
		{
			Tuning->*Member = NewValue;
		}

		~FTuningFieldGuard()
		{
			if (Tuning)
			{
				Tuning->*Member = Saved;
			}
		}

	private:
		UHurlAITuning* Tuning = nullptr;
		T UHurlAITuning::* Member = nullptr;
		T Saved{};
	};

	FVector ComputeExpectedRoleSpot(const UHurlAITuning& T, int32 Index, double Attack, const FVector& Ball, bool bAttacking)
	{
		FVector Shape = HurlingMatch::Formation(Index, Attack);
		const double Shift = FMath::Clamp(
			Ball.X * T.ShapeBallShiftScale + (bAttacking ? T.ShapeAttackShiftCm : T.ShapeDefendShiftCm) * Attack,
			-T.ShapeMaxShiftCm, T.ShapeMaxShiftCm);
		Shape.X = Shape.X * (1.0 - FMath::Abs(Shift) * T.ShapeCompressionPerCm) + Shift;
		Shape.Y = Shape.Y * T.ShapeWidthScale + Ball.Y * T.ShapeBallYPull;
		return HurlMatchRules::InsidePitch(Shape);
	}

	class FTuningWiringCmd final : public IAutomationLatentCommand
	{
	public:
		FTuningWiringCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Sliotar(InH.Sliotar)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
			, ParallelGuard(MakeUnique<FParallelAnimGuard>())
			, Deadline(FPlatformTime::Seconds() + 45.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			AHurlingGameState* GameState = GS.Get();
			AHurlingSliotar* Ball = Sliotar.Get();
			if (!M || !Controller || !GameState || !Ball || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("RF4-1 TuningWiring timed out or lost world actors."));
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

				// 1. Shape wiring: loose ball at 3 points, all 30 slots, then perturb #35, #37, #38, #39, #40, #41.
				const FVector Points[3] = {
					FVector(-2500.0, 900.0, 22.0),
					FVector(0.0, 0.0, 22.0),
					FVector(3100.0, -1400.0, 22.0)
				};
				const UHurlAITuning& T = UHurlAITuning::GetDefault();
				for (const FVector& Pt : Points)
				{
					Ball->PlaceLoose(Pt);
					for (const bool bHome : {true, false})
					{
						const double Attack = M->AttackEnd(bHome);
						for (int32 i = 0; i < HurlingMatch::TeamSize; ++i)
						{
							const FVector Actual = M->GetRoleSpot(bHome, i);
							const FVector Expected = ComputeExpectedRoleSpot(T, i, Attack, Pt, false);
							Test.TestTrue(FString::Printf(TEXT("Default RoleSpot bHome=%d i=%d"), bHome ? 1 : 0, i),
								Actual.Equals(Expected, 1e-6));
						}
					}
				}

				const FVector ProbePt(3100.0, -1400.0, 22.0);
				Ball->PlaceLoose(ProbePt);
				const auto CheckPerturb = [&](const TCHAR* Name, double UHurlAITuning::* Field, double NewVal, int32 Index)
				{
					const double Attack = M->AttackEnd(true);
					const FVector BaseSpot = M->GetRoleSpot(true, Index);
					FTuningFieldGuard<double> Override(Field, NewVal);
					const FVector NewSpot = M->GetRoleSpot(true, Index);
					const FVector Expected = ComputeExpectedRoleSpot(UHurlAITuning::GetDefault(), Index, Attack, ProbePt, false);
					Test.TestTrue(FString::Printf(TEXT("Perturbed %s matches formula"), Name), NewSpot.Equals(Expected, 1e-6));
					Test.TestFalse(FString::Printf(TEXT("Perturbed %s changes RoleSpot"), Name), NewSpot.Equals(BaseSpot, 1e-3));
				};

				CheckPerturb(TEXT("ShapeBallShiftScale"), &UHurlAITuning::ShapeBallShiftScale, 0.35, 10);
				CheckPerturb(TEXT("ShapeDefendShiftCm"), &UHurlAITuning::ShapeDefendShiftCm, -900.0, 10);
				CheckPerturb(TEXT("ShapeMaxShiftCm"), &UHurlAITuning::ShapeMaxShiftCm, 500.0, 10);
				CheckPerturb(TEXT("ShapeCompressionPerCm"), &UHurlAITuning::ShapeCompressionPerCm, 0.00025, 13);
				CheckPerturb(TEXT("ShapeWidthScale"), &UHurlAITuning::ShapeWidthScale, 0.50, 9);
				CheckPerturb(TEXT("ShapeBallYPull"), &UHurlAITuning::ShapeBallYPull, 0.60, 10);

				// 2. Set-piece delay wiring.
				UHurlMatchDirector* MatchDir = M->GetMatchDirector();
				if (!Test.TestNotNull(TEXT("MatchDirector"), MatchDir))
				{
					return true;
				}
				AHurlingPlayer* HomeOffender = M->GetMatchTeam(true)[7].Get();
				AHurlingPlayer* AwayOffender = M->GetMatchTeam(false)[7].Get();
				const FVector MidMark(0.0, 0.0, 0.0);

				MatchDir->AwardMatchFoul(*HomeOffender, MidMark, TEXT("RF4-1 AwayFree"));
				M->TakePendingMatchRestartForTest(*Controller);
				Test.TestEqual(TEXT("Away free delay == SetPieceAwayTakerDelaySec"),
					MatchDir->GetSetPieceTimeLeft(), T.SetPieceAwayTakerDelaySec);

				{
					FTuningFieldGuard<float> DelayOverride(&UHurlAITuning::SetPieceAwayTakerDelaySec, 0.5f);
					MatchDir->AwardMatchFoul(*HomeOffender, MidMark, TEXT("RF4-1 AwayFreePerturbed"));
					M->TakePendingMatchRestartForTest(*Controller);
					Test.TestEqual(TEXT("Perturbed away free delay == 0.5f"),
						MatchDir->GetSetPieceTimeLeft(), 0.5f);
				}

				MatchDir->AwardMatchFoul(*AwayOffender, MidMark, TEXT("RF4-1 HomeFree"));
				M->TakePendingMatchRestartForTest(*Controller);
				Test.TestEqual(TEXT("Home free delay == SetPieceHomeTakerTimeoutSec"),
					MatchDir->GetSetPieceTimeLeft(), T.SetPieceHomeTakerTimeoutSec);

				// 3. Scan look height wiring (isolated copy).
				UHurlAITuning* Copy = NewObject<UHurlAITuning>();
				Copy->ScanLookHeightCm = 321.0;
				const FHurlAIDifficultyPreset& Preset = Copy->GetPreset(HurlingMatch::EDifficulty::Club);
				AHurlingPlayer* Scanner = M->GetMatchTeam(false)[7].Get();
				Scanner->SeedInitialScanCooldown(0.f);
				FRandomStream Rng(4242);
				Scanner->TickAIScan(1.f / 60.f, 10.0, M->GetMatchTeam(false), Preset, *Copy, Rng);
				Test.TestEqual(TEXT("ScanLookHeightCm wired into TickAIScan"),
					Scanner->GetScanLookTargetWorld().Z, Scanner->GetActorLocation().Z + 321.0);

				// 4a. Set-piece shot gate (default tuning -> shoots at 50 m central).
				const double AwayAttack = M->AttackEnd(false);
				const FVector FiftyMetreMark(AwayAttack * (HurlingPractice::GoalLine - 5000.0), 0.0, 0.0);
				ShotsBefore = Ball->GetLastShot().Number;
				MatchDir->AwardMatchFoul(*HomeOffender, FiftyMetreMark, TEXT("RF4-1 ShotGateDefault"));
				M->TakePendingMatchRestartForTest(*Controller);
				FrameBudget = 120;
				bSawShot = false;
				Phase = 1;
				return false;
			}
			case 1:
			{
				if (Ball->GetState() == ESliotarState::Shot || Ball->GetLastShot().Number > ShotsBefore)
				{
					bSawShot = true;
				}
				if (bSawShot || --FrameBudget <= 0)
				{
					Test.TestTrue(TEXT("Default SetPieceShotMaxRangeCm allows 50m away free shot"), bSawShot);

					// 4b. Set-piece shot gate perturbed to 4000 cm -> must NOT shoot at 50 m.
					UHurlMatchDirector* MatchDir = M->GetMatchDirector();
					AHurlingPlayer* HomeOffender = M->GetMatchTeam(true)[7].Get();
					const double AwayAttack = M->AttackEnd(false);
					const FVector FiftyMetreMark(AwayAttack * (HurlingPractice::GoalLine - 5000.0), 0.0, 0.0);
					ShotRangeGuard = MakeUnique<FTuningFieldGuard<double>>(&UHurlAITuning::SetPieceShotMaxRangeCm, 4000.0);
					ShotsBefore = Ball->GetLastShot().Number;
					MatchDir->AwardMatchFoul(*HomeOffender, FiftyMetreMark, TEXT("RF4-1 ShotGatePerturbed"));
					M->TakePendingMatchRestartForTest(*Controller);
					FrameBudget = 120;
					bSawNonShotLaunch = false;
					bSawShot = false;
					Phase = 2;
				}
				return false;
			}
			case 2:
			{
				if (Ball->GetState() == ESliotarState::Shot || Ball->GetLastShot().Number > ShotsBefore)
				{
					bSawShot = true;
				}
				if (Ball->GetState() == ESliotarState::Pass || Ball->GetState() == ESliotarState::Loose)
				{
					bSawNonShotLaunch = true;
				}
				if (bSawShot || bSawNonShotLaunch || --FrameBudget <= 0)
				{
					ShotRangeGuard.Reset();
					Test.TestFalse(TEXT("Perturbed SetPieceShotMaxRangeCm=4000 blocks 50m shot"), bSawShot);
					Test.TestTrue(TEXT("Perturbed SetPieceShotMaxRangeCm=4000 launches pass/clear"), bSawNonShotLaunch);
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
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingGameState> GS;
		TWeakObjectPtr<AHurlingSliotar> Sliotar;
		TUniquePtr<FRestoreGuard> Guard;
		TUniquePtr<FParallelAnimGuard> ParallelGuard;
		TUniquePtr<FTuningFieldGuard<double>> ShotRangeGuard;
		double Deadline = 0.0;
		int32 Phase = 0;
		int32 FrameBudget = 0;
		int32 ShotsBefore = 0;
		bool bSawShot = false;
		bool bSawNonShotLaunch = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR1TuningSweptDefaultsTest,
	"HurlingGame.RF.NeonBlind.RF4.PR1.TuningSweptDefaults",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR1TuningSweptDefaultsTest::RunTest(const FString& Parameters)
{
	const UHurlAITuning* CDO = ::GetDefault<UHurlAITuning>();
	const UHurlAITuning& Loaded = UHurlAITuning::GetDefault();
	if (!TestNotNull(TEXT("UHurlAITuning CDO"), CDO))
	{
		return false;
	}

#define CHECK_SWEPT(Field, ExpectedType, ExpectedVal) \
	static_assert(std::is_same_v<decltype(UHurlAITuning::Field), ExpectedType>, #Field " must have exact swept type"); \
	TestTrue(TEXT("CDO " #Field " == literal"), CDO->Field == (ExpectedVal)); \
	TestTrue(TEXT("Loaded " #Field " == literal"), Loaded.Field == (ExpectedVal));

	CHECK_SWEPT(SetPieceShotMaxRangeCm, double, 6700.0)
	CHECK_SWEPT(SetPieceShotMinForwardDot, double, 0.72)
	CHECK_SWEPT(SetPieceAimLateralSpanCm, double, 3900.0)
	CHECK_SWEPT(SetPieceClearDistCm, double, 3000.0)
	CHECK_SWEPT(SetPieceHomeTakerTimeoutSec, float, 6.f)
	CHECK_SWEPT(SetPieceAwayTakerDelaySec, float, 0.75f)
	CHECK_SWEPT(InitialScanCooldownMinSec, float, 0.15f)
	CHECK_SWEPT(ScanLookHeightCm, double, 150.0)
	CHECK_SWEPT(NoOpponentDistanceCm, double, 10000.0)
	CHECK_SWEPT(CarryLaneBlockMinDot, double, 0.55)
	CHECK_SWEPT(ClearCentreFactor, double, 0.40)
	CHECK_SWEPT(CarrierDriveLateralSpanCm, double, 3000.0)
	CHECK_SWEPT(CarrierDriveMaxLateral, double, 0.45)
	CHECK_SWEPT(CarrierEvadeOpenSideLateral, double, 0.45)
	CHECK_SWEPT(CarrierDriveLookAheadCm, double, 950.0)
	CHECK_SWEPT(PursuitHighBallHeightCm, double, 120.0)
	CHECK_SWEPT(PursuitHighBallHorizonSec, double, 0.55)
	CHECK_SWEPT(PursuitLowBallHorizonSec, double, 0.18)
	CHECK_SWEPT(PursuitCarrierLeadSec, double, 0.15)
	CHECK_SWEPT(PursuitMaxLeadCm, double, 1450.0)
	CHECK_SWEPT(ChaserSwitchHysteresisCm, double, 360.0)
	CHECK_SWEPT(SupportChaserMaxRangeCm, double, 1650.0)
	CHECK_SWEPT(SupportSpotDepthCm, double, 180.0)
	CHECK_SWEPT(SupportSpotLateralCm, double, 210.0)
	CHECK_SWEPT(OutletForwardRunDepthCm, double, 1080.0)
	CHECK_SWEPT(OutletSupportRunDepthCm, double, -370.0)
	CHECK_SWEPT(OutletForwardRunLateralCm, double, -1040.0)
	CHECK_SWEPT(OutletSupportRunLateralCm, double, 1210.0)
	CHECK_SWEPT(OutletSearchRadiusCm, double, 2450.0)
	CHECK_SWEPT(KeeperCoverBallYFactor, double, 0.18)
	CHECK_SWEPT(KeeperCoverMaxYCm, double, 245.0)
	CHECK_SWEPT(KeeperShotReadMinSpeedCmS, double, 300.0)
	CHECK_SWEPT(KeeperShotReadMaxTravelSec, double, 1.5)
	CHECK_SWEPT(ShapeInLaneRadiusCm, double, 1200.0)
	CHECK_SWEPT(ShapeBallShiftScale, double, 0.68)
	CHECK_SWEPT(ShapeAttackShiftCm, double, 540.0)
	CHECK_SWEPT(ShapeDefendShiftCm, double, -310.0)
	CHECK_SWEPT(ShapeMaxShiftCm, double, 4200.0)
	CHECK_SWEPT(ShapeCompressionPerCm, double, 0.000071)
	CHECK_SWEPT(ShapeWidthScale, double, 0.86)
	CHECK_SWEPT(ShapeBallYPull, double, 0.26)
	CHECK_SWEPT(ShapeMarkerMaxIndex, int32, 6)
	CHECK_SWEPT(ShapeMarkingBallDepthCm, double, 900.0)
	CHECK_SWEPT(ShapeMarkSearchRadiusCm, double, 1550.0)
	CHECK_SWEPT(ShapeMarkGoalSideCm, double, 260.0)
	CHECK_SWEPT(ShapeMarkBlend, double, 0.54)

#undef CHECK_SWEPT

	// Non-reuse proof: double 0.72 is distinct from float 0.72f promoted to double.
	TestTrue(TEXT("SetPieceShotMinForwardDot (double) != (double)ShotMinForwardDot (float)"),
		static_cast<double>(Loaded.ShotMinForwardDot) != Loaded.SetPieceShotMinForwardDot);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR1TuningWiringTest,
	"HurlingGame.RF.NeonBlind.RF4.PR1.TuningWiring",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR1TuningWiringTest::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF4_1::FWorldHandles H;
	if (!HurlNeonBlindRF4_1::AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF4_1::FTuningWiringCmd(*this, H));
	return true;
}

#endif
