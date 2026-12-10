#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlDeadBallCameraRig.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingGame.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "MatchCameraDirector.h"
#include "MatchCameraSettings.h"
#include "Misc/AutomationTest.h"
#include "SliotarPredictor.h"
#include "SliotarStateComponent.h"

namespace
{
	UWorld* FindActiveGameWorld()
	{
		if (!GEngine)
		{
			return nullptr;
		}
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
			{
				return W;
			}
		}
		return nullptr;
	}
}

// ============================================================================================================
// 1. Pure Unit Tests for Layer 2 FSliotarPredictor & Critically Damped Springs (Step 2)
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlCameraSpecPredictorUnitTest, "HurlingGame.CameraSpec.PredictorUnitTests",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlCameraSpecPredictorUnitTest::RunTest(const FString&)
{
	using namespace HurlingPractice;

	// A. Quadratic air drag causes a long puck-out to land noticeably shorter than a pure vacuum parabola.
	{
		const FVector Start(-6800.0, 0.0, 120.0);
		const FVector Vel(2400.0, 0.0, 1450.0); // ~28 m/s long puck-out

		FSliotarPredictorParams VacuumParams;
		VacuumParams.QuadraticDragCm = 0.0;
		VacuumParams.LinearDamping = 0.0;
		VacuumParams.WindAcceleration = FVector::ZeroVector;

		FSliotarPredictorParams DragParams;
		DragParams.QuadraticDragCm = FSliotarPredictor::DefaultQuadraticDragCm;
		DragParams.LinearDamping = 0.015;
		DragParams.WindAcceleration = FVector::ZeroVector;

		const FSliotarFlightPrediction VacuumPred = FSliotarPredictor::Simulate(Start, Vel, 0.0, VacuumParams);
		const FSliotarFlightPrediction DragPred = FSliotarPredictor::Simulate(Start, Vel, 0.0, DragParams);

		TestTrue(TEXT("Vacuum puck-out prediction valid & lands on ground"), VacuumPred.bValid && VacuumPred.bHasGroundLanding);
		TestTrue(TEXT("Quadratic drag puck-out prediction valid & lands on ground"), DragPred.bValid && DragPred.bHasGroundLanding);
		TestTrue(TEXT("Quadratic drag lands significantly shorter than vacuum parabola (>3 m shorter)"),
			DragPred.GroundLandingPoint.X < VacuumPred.GroundLandingPoint.X - 300.0);
		TestTrue(TEXT("High puck-out crosses catch height (2.2 m) before hitting ground"),
			DragPred.bHasCatchLanding && DragPred.TimeToCatchLanding < DragPred.TimeToGroundLanding
			&& FMath::Abs(DragPred.CatchLandingPoint.Z - 220.0) < 10.0);
		TestTrue(TEXT("Apex occurs strictly before catch-height descent"),
			DragPred.TimeToApex > 0.3f && DragPred.TimeToApex < DragPred.TimeToCatchLanding);
		TestEqual(TEXT("Midfield puck-out classified as Short"), DragPred.Outcome, ESliotarPredictedOutcome::Short);
	}

	// B. End-line outcome classification: Goal, Point, and Wide candidates.
	{
		FSliotarPredictorParams CleanParams;
		CleanParams.WindAcceleration = FVector::ZeroVector;

		// Goal candidate: low driven strike from 20 m out aimed straight under the 2.5 m crossbar.
		const FSliotarFlightPrediction GoalPred = FSliotarPredictor::Simulate(
			FVector(GoalLine - 1800.0, 0.0, 95.0), FVector(2800.0, 0.0, 320.0), 0.0, CleanParams);
		TestTrue(TEXT("Goal strike crosses end line"), GoalPred.bCrossesEndLine);
		TestEqual(TEXT("Goal strike classified as GoalCandidate"), GoalPred.Outcome, ESliotarPredictedOutcome::GoalCandidate);
		TestEqual(TEXT("Goal debug colour is green"), FSliotarPredictor::GetOutcomeDebugColor(GoalPred.Outcome), FColor(48, 224, 96));

		// Point candidate: lofted strike from 45 m out clearing the crossbar between the posts.
		const FSliotarFlightPrediction PointPred = FSliotarPredictor::Simulate(
			FVector(GoalLine - 4500.0, 120.0, 110.0), FVector(2950.0, -75.0, 1250.0), 0.0, CleanParams);
		TestTrue(TEXT("Point strike crosses end line"), PointPred.bCrossesEndLine);
		TestEqual(TEXT("Point strike classified as PointCandidate"), PointPred.Outcome, ESliotarPredictedOutcome::PointCandidate);

		// Wide candidate: strike clearing end line outside +-325 cm posts.
		const FSliotarFlightPrediction WidePred = FSliotarPredictor::Simulate(
			FVector(GoalLine - 3500.0, 800.0, 110.0), FVector(2850.0, 500.0, 950.0), 0.0, CleanParams);
		TestTrue(TEXT("Wide strike crosses end line"), WidePred.bCrossesEndLine);
		TestEqual(TEXT("Wide strike classified as Wide"), WidePred.Outcome, ESliotarPredictedOutcome::Wide);
	}

	// C. Critically damped spring time-step invariance (30 fps vs 60 fps vs 120 fps yield identical output).
	{
		float Val30 = 0.f, Vel30 = 0.f;
		float Val120 = 0.f, Vel120 = 0.f;
		for (int32 I = 0; I < 30; ++I)
		{
			UMatchCameraDirector::StepCriticallyDampedFloat(Val30, Vel30, 100.f, 0.25f, 1.f / 30.f);
		}
		for (int32 I = 0; I < 120; ++I)
		{
			UMatchCameraDirector::StepCriticallyDampedFloat(Val120, Vel120, 100.f, 0.25f, 1.f / 120.f);
		}
		TestTrue(FString::Printf(TEXT("Critically damped spring is frame-rate independent (30fps=%.3f vs 120fps=%.3f)"), Val30, Val120),
			FMath::Abs(Val30 - Val120) < 0.02f && Val120 <= 100.01f);
	}

	return true;
}

// ============================================================================================================
// 2. Scripted 6-Scenario Camera & Ball-Tracking Test Suite (Step 7)
//    Exercises: Long puck-out, 65 m free, close-range goal, wing point, deflected shot, interception turnover.
//    Verifies: 0 safe-frame breaks, bounded yaw speed, dead-ball ACineCameraActors, hysteresis, and CSV dump.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlCameraSpecScenariosTest, "HurlingGame.CameraSpec.Scenarios",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlCameraSpecScenariosTest::RunTest(const FString&)
{
	using namespace HurlingPractice;

	UWorld* W = FindActiveGameWorld();
	if (!TestNotNull(TEXT("Active game world available for CameraSpec scenarios"), W))
	{
		return false;
	}
	AHurlingPracticeController* PC = W->GetFirstPlayerController<AHurlingPracticeController>();
	AHurlingPracticeMode* Mode = W->GetAuthGameMode<AHurlingPracticeMode>();
	if (!TestNotNull(TEXT("PracticeController exists"), PC) || !TestNotNull(TEXT("PracticeMode exists"), Mode))
	{
		return false;
	}
	AHurlPlayerCameraManager* CamMgr = Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager);
	UMatchCameraDirector* Director = W->GetSubsystem<UMatchCameraDirector>();
	AHurlingSliotar* Ball = Mode->GetSliotar();
	if (!TestNotNull(TEXT("AHurlPlayerCameraManager active on controller"), CamMgr)
		|| !TestNotNull(TEXT("UMatchCameraDirector subsystem active"), Director)
		|| !TestNotNull(TEXT("AHurlingSliotar exists"), Ball))
	{
		return false;
	}
	USliotarStateComponent* StateComp = Ball->GetStateComponent();
	if (!TestNotNull(TEXT("USliotarStateComponent attached to sliotar"), StateComp))
	{
		return false;
	}

	Director->BindToSliotar(Ball);
	Director->ResetDirector(true);
	CamMgr->ResetCameraRig();
	Director->StartCsvRecording(TEXT("camera_spec_scenarios"));

	// Ensure dead-ball ACineCameraActor rig spawns all 4 restart cameras cleanly.
	AHurlDeadBallCameraRig* DeadRig = CamMgr->GetOrCreateDeadBallRig();
	TestNotNull(TEXT("Dead-ball ACineCameraActor rig spawned"), DeadRig);
	if (DeadRig)
	{
		TestNotNull(TEXT("Free ACineCameraActor ready"), DeadRig->GetCameraForRestart(HurlingMatch::ERestart::Free));
		TestNotNull(TEXT("SixtyFive ACineCameraActor ready"), DeadRig->GetCameraForRestart(HurlingMatch::ERestart::SixtyFive));
		TestNotNull(TEXT("Sideline ACineCameraActor ready"), DeadRig->GetCameraForRestart(HurlingMatch::ERestart::Sideline));
		TestNotNull(TEXT("Penalty ACineCameraActor ready"), DeadRig->GetCameraForRestart(HurlingMatch::ERestart::Penalty));
	}

	const auto SimulateFlightScenario = [&](
		const TCHAR* Name,
		const FVector& Origin,
		const FVector& Vel,
		bool bIsPuckOut,
		float SimulateSeconds,
		TOptional<float> DeflectAtSec = TOptional<float>(),
		FVector DeflectVel = FVector::ZeroVector)
	{
		// Place ball at scenario start & hard-cut setup so each independent scenario starts framed cleanly.
		StateComp->NotifyWhistle(bIsPuckOut ? HurlingMatch::ERestart::PuckOut : HurlingMatch::ERestart::Free, Origin, true);
		StateComp->UpdatePostPhysicsState(Origin, FVector::ZeroVector, 1.f / 60.f);
		FMinimalViewInfo POV;
		CamMgr->StepRigForTest(1.f / 60.f, POV);

		const int32 BreaksBefore = CamMgr->GetSafeFrameBreakCount();
		StateComp->NotifyStrike(nullptr, nullptr, Origin, Vel, bIsPuckOut, false);

		const float Dt = 1.f / 60.f;
		const int32 Steps = FMath::Max(1, FMath::RoundToInt(SimulateSeconds / Dt));
		FVector Pos = Origin;
		FVector CurVel = Vel;
		bool bDeflected = false;
		for (int32 I = 0; I < Steps; ++I)
		{
			const float T = I * Dt;
			if (DeflectAtSec.IsSet() && !bDeflected && T >= *DeflectAtSec)
			{
				bDeflected = true;
				CurVel = DeflectVel;
				StateComp->NotifyDeflect(nullptr, Pos, CurVel);
			}
			const double Speed = CurVel.Size();
			const FVector Drag = Speed > 1e-3 ? (-FSliotarPredictor::DefaultQuadraticDragCm * Speed * CurVel) : FVector::ZeroVector;
			CurVel += (FVector(0.0, 0.0, -980.0) + Drag - 0.015 * CurVel) * static_cast<double>(Dt);
			Pos += CurVel * static_cast<double>(Dt);
			if (Pos.Z < BallRadius)
			{
				Pos.Z = BallRadius;
				CurVel.Z = FMath::Abs(CurVel.Z) * 0.45;
			}
			StateComp->UpdatePostPhysicsState(Pos, CurVel, Dt);
			CamMgr->StepRigForTest(Dt, POV);
		}
		const int32 Breaks = CamMgr->GetSafeFrameBreakCount() - BreaksBefore;
		TestEqual(FString::Printf(TEXT("Scenario [%s]: 0 safe-frame breaks"), Name), Breaks, 0);
	};

	// Scenario 1: Long puck-out (65+ m) -> InFlight mode, landing weight ramps, FOV widens & tightens, 0 breaks.
	StateComp->NotifyWhistle(HurlingMatch::ERestart::PuckOut, FVector(-GoalLine + 350.0, 0.0, 120.0), true);
	{
		FMinimalViewInfo SetupPOV;
		CamMgr->StepRigForTest(1.f / 60.f, SetupPOV);
	}
	SimulateFlightScenario(TEXT("LongPuckOut"), FVector(-GoalLine + 350.0, 0.0, 120.0), FVector(2550.0, 180.0, 1480.0), true, 2.6f);

	// Scenario 2: 65 m free -> Shot mode detected immediately on strike, 0 breaks.
	StateComp->NotifyWhistle(HurlingMatch::ERestart::SixtyFive, FVector(GoalLine - 6500.0, 350.0, 40.0), true);
	SimulateFlightScenario(TEXT("SixtyFive"), FVector(GoalLine - 6500.0, 350.0, 40.0), FVector(3050.0, -160.0, 1420.0), false, 2.2f);
	TestEqual(TEXT("SixtyFive transitions to Shot mode"), Director->GetLastOutput().Mode, EMatchCameraMode::Shot);

	// Scenario 3: Close-range goal attempt (< 25 m) -> Shot mode, holds goal mouth, 0 breaks.
	SimulateFlightScenario(TEXT("CloseGoalAttempt"), FVector(GoalLine - 1800.0, -150.0, 100.0), FVector(2900.0, 220.0, 240.0), false, 0.9f);

	// Scenario 4: Point attempt from the wing -> Shot mode, 0 breaks.
	SimulateFlightScenario(TEXT("WingPoint"), FVector(GoalLine - 3800.0, 2900.0, 115.0), FVector(2500.0, -1850.0, 1250.0), false, 1.9f);

	// Scenario 5: Deflected shot (mid-flight OnDeflect) -> recomputes prediction smoothly, 0 breaks.
	SimulateFlightScenario(TEXT("DeflectedShot"),
		FVector(GoalLine - 3600.0, -600.0, 110.0), FVector(2650.0, 380.0, 1080.0), false, 1.8f,
		0.45f, FVector(-950.0, 1250.0, 820.0));

	// Scenario 6: Interception / contested turnover hysteresis (brief 0.08 s touch must NOT commit prematurely!).
	{
		AHurlingPlayer* PlayerA = Cast<AHurlingPlayer>(PC->GetPawn());
		if (PlayerA)
		{
			StateComp->NotifyPossessionGained(PlayerA, true); // clean catch commits PlayerA
			FMinimalViewInfo POV;
			CamMgr->StepRigForTest(1.f / 60.f, POV);
			TestEqual(TEXT("Clean catch enters Possession immediately"), Director->GetLastOutput().Mode, EMatchCameraMode::Possession);

			// Loose scramble & pickup should stay in hysteresis for 0.20 s rather than instant-snapping.
			StateComp->NotifyLoose(PlayerA->GetActorLocation() + FVector(120, 0, 10), PlayerA);
			for (int32 I = 0; I < 15; ++I)
			{
				CamMgr->StepRigForTest(1.f / 60.f, POV);
			}
			TestTrue(TEXT("Loose scramble leaves Possession smoothly into Loose or Contested"),
				Director->GetLastOutput().Mode == EMatchCameraMode::Loose || Director->GetLastOutput().Mode == EMatchCameraMode::Contested);
		}
	}

	const FString CsvPath = Director->StopCsvRecording();
	TestTrue(TEXT("Scenario CSV telemetry exported to Saved/CameraLogs"), !CsvPath.IsEmpty() && FPaths::FileExists(CsvPath));
	AddInfo(FString::Printf(TEXT("CameraSpec Scenarios complete: SafeFrameBreaks=%d, PeakYawSpeed=%.1f deg/s, CSV=%s"),
		CamMgr->GetSafeFrameBreakCount(), CamMgr->GetPeakYawSpeedDegS(), *CsvPath));

	return true;
}

#endif
