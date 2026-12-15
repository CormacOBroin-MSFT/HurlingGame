#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlAITuning.h"
#include "HurlerAnim.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"

namespace
{
	UWorld* FindAIPTGameWorld()
	{
		if (!GEngine)
		{
			return nullptr;
		}
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (UWorld* W = Ctx.World(); W && W->IsGameWorld() && W->HasBegunPlay())
			{
				return W;
			}
		}
		return nullptr;
	}

	AHurlingPracticeMode* PrepareLiveMatch(FAutomationTestBase& Test, AHurlingPracticeController*& OutPC)
	{
		OutPC = nullptr;
		UWorld* World = FindAIPTGameWorld();
		if (!World)
		{
			Test.AddError(TEXT("No active game world found for live AI PT test."));
			return nullptr;
		}
		auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
		OutPC = World->GetFirstPlayerController<AHurlingPracticeController>();
		if (!Mode || !OutPC || !Mode->GetSliotar())
		{
			Test.AddError(TEXT("GameMode/Controller/Sliotar missing for live AI PT test."));
			return nullptr;
		}
		if (!Mode->IsMatch())
		{
			Mode->SetDrill(*OutPC, EPracticeDrill::Match);
		}
		Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
		return Mode;
	}
}

// =============================================================================
// 2.5 — Difficulty Presets (Amateur / Club / Inter-county / All-Star)
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAIPT_DifficultyPresets, "HurlingGame.PT.AI.DifficultyPresets",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlAIPT_DifficultyPresets::RunTest(const FString&)
{
	using namespace HurlingMatch;
	TestEqual(TEXT("Four difficulty presets exist (Amateur / Club / Inter-county / All-Star)"),
		static_cast<int32>(EDifficulty::Count), 4);
	TestEqual(TEXT("Preset 0 is Amateur"), FString(DifficultyNames[0]), FString(TEXT("Amateur")));
	TestEqual(TEXT("Preset 1 is Club"), FString(DifficultyNames[1]), FString(TEXT("Club")));
	TestEqual(TEXT("Preset 2 is Inter-county"), FString(DifficultyNames[2]), FString(TEXT("Inter-county")));
	TestEqual(TEXT("Preset 3 is All-Star"), FString(DifficultyNames[3]), FString(TEXT("All-Star")));

	FOptions Opts;
	TestEqual(TEXT("Default difficulty preset is Club"), Opts.Difficulty, EDifficulty::Club);
	Opts.Adjust(ESetupRow::Difficulty, 1);
	TestEqual(TEXT("Club + 1 -> Inter-county"), Opts.Difficulty, EDifficulty::InterCounty);
	Opts.Adjust(ESetupRow::Difficulty, 1);
	TestEqual(TEXT("Inter-county + 1 -> All-Star"), Opts.Difficulty, EDifficulty::AllStar);
	Opts.Adjust(ESetupRow::Difficulty, 1);
	TestEqual(TEXT("All-Star + 1 wraps to Amateur"), Opts.Difficulty, EDifficulty::Amateur);

	const UHurlAITuning& T = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& Am = T.GetPreset(EDifficulty::Amateur);
	const FHurlAIDifficultyPreset& Cl = T.GetPreset(EDifficulty::Club);
	const FHurlAIDifficultyPreset& Ic = T.GetPreset(EDifficulty::InterCounty);
	const FHurlAIDifficultyPreset& As = T.GetPreset(EDifficulty::AllStar);

	TestTrue(TEXT("Clean catch control time scales strictly downward from Amateur to All-Star within 0.25-0.45 s"),
		Am.CleanCatchControlSec <= 0.451f && As.CleanCatchControlSec >= 0.249f
		&& Am.CleanCatchControlSec > Cl.CleanCatchControlSec
		&& Cl.CleanCatchControlSec > Ic.CleanCatchControlSec
		&& Ic.CleanCatchControlSec > As.CleanCatchControlSec);
	TestTrue(TEXT("Ground lift control time scales strictly downward from Amateur to All-Star within 0.45-0.80 s"),
		Am.GroundLiftControlSec <= 0.801f && As.GroundLiftControlSec >= 0.449f
		&& Am.GroundLiftControlSec > Cl.GroundLiftControlSec
		&& Cl.GroundLiftControlSec > Ic.GroundLiftControlSec
		&& Ic.GroundLiftControlSec > As.GroundLiftControlSec);
	TestTrue(TEXT("Decision time scales strictly downward from Amateur to All-Star"),
		Am.BaseDecisionTimeSec > Cl.BaseDecisionTimeSec
		&& Cl.BaseDecisionTimeSec > Ic.BaseDecisionTimeSec
		&& Ic.BaseDecisionTimeSec > As.BaseDecisionTimeSec);
	TestTrue(TEXT("Error sigma scale decreases from Amateur to All-Star"),
		Am.DirectionSigmaScale > Cl.DirectionSigmaScale
		&& Cl.DirectionSigmaScale > Ic.DirectionSigmaScale
		&& Ic.DirectionSigmaScale > As.DirectionSigmaScale);
	TestTrue(TEXT("Vision cone widens from Amateur to All-Star with Club at 140 deg"),
		FMath::IsNearlyEqual(Cl.VisionConeDeg, 140.f, 0.1f)
		&& Am.VisionConeDeg < Cl.VisionConeDeg
		&& Cl.VisionConeDeg < Ic.VisionConeDeg
		&& Ic.VisionConeDeg < As.VisionConeDeg);
	TestTrue(TEXT("Scan rate speeds up (shorter interval) from Amateur to All-Star with Club in 1-2 s"),
		Cl.ScanIntervalMinSec >= 1.0f && Cl.ScanIntervalMaxSec <= 2.0f
		&& Am.ScanIntervalMaxSec > Cl.ScanIntervalMaxSec
		&& Cl.ScanIntervalMaxSec > Ic.ScanIntervalMaxSec
		&& Ic.ScanIntervalMaxSec > As.ScanIntervalMaxSec);
	return true;
}

// =============================================================================
// 2.1 — Reaction, Control Phase, Awareness Decision Time & First-Time Strikes
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAIPT_ControlAndDecision, "HurlingGame.PT.AI.ControlAndDecision",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAIPT_ControlAndDecision::RunTest(const FString&)
{
	const UHurlAITuning& T = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& Club = T.GetPreset(HurlingMatch::EDifficulty::Club);
	const FHurlAIDifficultyPreset& AllStar = T.GetPreset(HurlingMatch::EDifficulty::AllStar);

	const float CleanNoPress = T.ComputeControlTimeSec(Club, EHurlReceptionKind::CleanCatch, false);
	const float CleanPress = T.ComputeControlTimeSec(Club, EHurlReceptionKind::CleanCatch, true);
	const float GroundNoPress = T.ComputeControlTimeSec(Club, EHurlReceptionKind::GroundLift, false);
	const float GroundPress = T.ComputeControlTimeSec(Club, EHurlReceptionKind::GroundLift, true);

	TestTrue(FString::Printf(TEXT("Club clean catch control (%.3f s) is within 0.25-0.45 s"), CleanNoPress),
		CleanNoPress >= 0.25f && CleanNoPress <= 0.45f);
	TestTrue(FString::Printf(TEXT("Club ground lift control (%.3f s) is within 0.45-0.80 s and slower than clean catch"), GroundNoPress),
		GroundNoPress >= 0.45f && GroundNoPress <= 0.80f && GroundNoPress > CleanNoPress + 0.15f);
	const float PressDelta = CleanPress - CleanNoPress;
	TestTrue(FString::Printf(TEXT("Pressure within 3 m adds 0.15-0.30 s control time (measured +%.3f s)"), PressDelta),
		PressDelta >= 0.15f && PressDelta <= 0.30f && FMath::IsNearlyEqual(GroundPress - GroundNoPress, PressDelta, 0.001f));

	const float HighAwareDecision = T.ComputeDecisionTimeSec(Club, 0.95f);
	const float LowAwareDecision = T.ComputeDecisionTimeSec(Club, 0.15f);
	TestTrue(FString::Printf(TEXT("Decision times stay within 0.20-0.60 s and high awareness is shorter (high %.3f s < low %.3f s)"),
		HighAwareDecision, LowAwareDecision),
		HighAwareDecision >= 0.20f && HighAwareDecision <= 0.60f
		&& LowAwareDecision >= 0.20f && LowAwareDecision <= 0.60f
		&& HighAwareDecision < LowAwareDecision - 0.05f);

	// First-time strike gates & 25% cap.
	TestEqual(TEXT("Ground ball cannot trigger first-time strike"),
		T.ComputeFirstTimeStrikeProbability(AllStar, 1.f, false, 100.f, 0.f), 0.f);
	TestEqual(TEXT("Too-low airborne ball cannot trigger first-time strike"),
		T.ComputeFirstTimeStrikeProbability(AllStar, 1.f, true, 25.f, 0.f), 0.f);
	TestEqual(TEXT("Too-high airborne ball cannot trigger first-time strike"),
		T.ComputeFirstTimeStrikeProbability(AllStar, 1.f, true, 220.f, 0.f), 0.f);
	TestEqual(TEXT("Player facing away from target cannot trigger first-time strike"),
		T.ComputeFirstTimeStrikeProbability(AllStar, 1.f, true, 110.f, 75.f), 0.f);

	const float EliteProb = T.ComputeFirstTimeStrikeProbability(AllStar, 1.f, true, 110.f, 10.f);
	const float ClubProb = T.ComputeFirstTimeStrikeProbability(Club, 0.6f, true, 110.f, 10.f);
	TestTrue(FString::Printf(TEXT("Eligible first-time strike probability scales with skill and is capped <= 25%% (club %.3f, elite %.3f)"),
		ClubProb, EliteProb),
		ClubProb > 0.f && EliteProb > ClubProb && EliteProb <= 0.25f + 1e-5f);

	FRandomStream Rng(4242);
	int32 Triggered = 0;
	constexpr int32 Trials = 2000;
	for (int32 i = 0; i < Trials; ++i)
	{
		if (Rng.GetFraction() < EliteProb)
		{
			++Triggered;
		}
	}
	const float EmpiricalRate = static_cast<float>(Triggered) / static_cast<float>(Trials);
	TestTrue(FString::Printf(TEXT("Empirical All-Star first-time strike rate stays <= 27%% around 25%% cap (%.3f)"), EmpiricalRate),
		EmpiricalRate > 0.18f && EmpiricalRate <= 0.27f);

	// Live AHurlingPlayer reception state progression check.
	AHurlingPracticeController* PC = nullptr;
	AHurlingPracticeMode* Mode = PrepareLiveMatch(*this, PC);
	if (!Mode)
	{
		return false;
	}
	AHurlingPlayer* AIPlayer = Mode->GetMatchTeam(false)[8];
	AIPlayer->BeginAIReception(EHurlReceptionKind::CleanCatch, 10.0, true, true, 110.f, Club, T);
	TestFalse(TEXT("AI player is NOT ready to act immediately after reception"), AIPlayer->IsAIReadyToAct());
	AIPlayer->TickAIReception(0.30f);
	TestFalse(TEXT("AI player still in control+decision phase at 0.30 s"), AIPlayer->IsAIReadyToAct());
	AIPlayer->TickAIReception(1.20f);
	TestTrue(TEXT("AI player becomes ready to act once control and decision timers expire"), AIPlayer->IsAIReadyToAct());
	TestTrue(TEXT("AI time on ball tracks accumulated hold time"), FMath::IsNearlyEqual(AIPlayer->GetAITimeOnBall(), 1.50f, 0.01f));
	return true;
}

// =============================================================================
// 2.2 — Vision Cone, 1.5 s Scan Memory, Head-Turn Hook & Pass Scoring Costs
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAIPT_VisionAndPassScoring, "HurlingGame.PT.AI.VisionAndPassScoring",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAIPT_VisionAndPassScoring::RunTest(const FString&)
{
	AHurlingPracticeController* PC = nullptr;
	AHurlingPracticeMode* Mode = PrepareLiveMatch(*this, PC);
	if (!Mode)
	{
		return false;
	}
	const UHurlAITuning& T = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& Club = T.GetPreset(HurlingMatch::EDifficulty::Club);
	const auto& Away = Mode->GetMatchTeam(false);
	const auto& Home = Mode->GetMatchTeam(true);
	if (!TestTrue(TEXT("Both squads populated"), Away.Num() == HurlingMatch::TeamSize && Home.Num() == HurlingMatch::TeamSize))
	{
		return false;
	}

	// Place everyone far away except Away[8] (passer facing -X) and Away[11] directly behind (+X, 180 deg outside 140 deg cone).
	for (int32 i = 0; i < HurlingMatch::TeamSize; ++i)
	{
		Home[i]->ResetAt(FTransform(FRotator::ZeroRotator, FVector(-6000.0 + i * 100.0, 3800.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
		Away[i]->ResetAt(FTransform(FRotator(0, 180, 0), FVector(6000.0 - i * 100.0, 3800.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
	}
	AHurlingPlayer* Passer = Away[8];
	AHurlingPlayer* BehindMate = Away[11];
	Passer->ResetAt(FTransform(FRotator(0, 180, 0), FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
	BehindMate->ResetAt(FTransform(FRotator(0, 180, 0), FVector(1200.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
	Passer->ClearAIScanMemory();

	const double NowSec = Mode->GetWorld()->GetTimeSeconds();
	TestNull(TEXT("Unscanned teammate behind passer (outside 140 deg vision cone) is rejected"),
		Mode->FindReceiver(*Passer, FVector(1.0, 0.0, 0.0)));

	// Scanning remembers teammate for 1.5 s.
	Passer->RecordScannedTeammate(BehindMate, NowSec - 0.8);
	TestEqual(TEXT("Teammate scanned within last 1.5 s IS visible outside forward cone"),
		Mode->FindReceiver(*Passer, FVector(1.0, 0.0, 0.0)), BehindMate);

	// After > 1.5 s, scan memory expires.
	Passer->ClearAIScanMemory();
	Passer->RecordScannedTeammate(BehindMate, NowSec - 1.75);
	TestNull(TEXT("Teammate scanned > 1.5 s ago is no longer remembered"),
		Mode->FindReceiver(*Passer, FVector(1.0, 0.0, 0.0)));

	// Forward 140 deg cone check (60 deg inside -> accepted; 85 deg outside -> rejected).
	const FVector Fwd(-1.0, 0.0, 0.0);
	TestTrue(TEXT("60 deg off forward is inside 140 deg cone"),
		T.IsInsideVisionCone(Fwd, Fwd.RotateAngleAxis(60.0, FVector::UpVector), Club.VisionConeDeg));
	TestFalse(TEXT("85 deg off forward is outside 140 deg cone"),
		T.IsInsideVisionCone(Fwd, Fwd.RotateAngleAxis(85.0, FVector::UpVector), Club.VisionConeDeg));

	// Periodic scan + head-turn animation hook check.
	FRandomStream ScanRng(777);
	Passer->ClearAIScanMemory();
	Passer->SeedInitialScanCooldown(0.10f);
	bool bSawHeadTurn = false;
	for (int32 Step = 0; Step < 25; ++Step)
	{
		Passer->TickAIScan(1.f / 60.f, NowSec + Step / 60.0, Away, Club, T, ScanRng);
		if (Passer->IsScanningHeadTurnActive())
		{
			bSawHeadTurn = true;
			const FVector LookDelta = (Passer->GetScanLookTargetWorld() - Passer->GetActorLocation()).GetSafeNormal2D();
			const double LateralDot = FMath::Abs(FVector::DotProduct(LookDelta, Passer->GetActorRightVector().GetSafeNormal2D()));
			TestTrue(FString::Printf(TEXT("Scan head-turn aims laterally off forward axis (lateral dot %.2f)"), LateralDot), LateralDot > 0.65);
			break;
		}
	}
	TestTrue(TEXT("Periodic AI scan triggers head-turn animation hook"), bSawHeadTurn);

	// Cost term checks via EvaluatePassCandidate:
	// (a) Steep distance penalty above 40 m.
	FHurlAIPassEvalInput ShortIn;
	ShortIn.PasserPos = FVector::ZeroVector;
	ShortIn.PasserForward = FVector(1.0, 0.0, 0.0);
	ShortIn.AttackEnd = 1.0;
	ShortIn.TimeOnBallSec = 1.5f;
	ShortIn.NearestOpponentToPasserCm = 1200.f;
	ShortIn.NearestOpponentToTargetCm = 1000.f;

	FHurlAIPassEvalInput Dist20 = ShortIn; Dist20.TargetPos = FVector(2000.0, 0.0, 0.0);
	FHurlAIPassEvalInput Dist30 = ShortIn; Dist30.TargetPos = FVector(3000.0, 0.0, 0.0);
	FHurlAIPassEvalInput Dist40 = ShortIn; Dist40.TargetPos = FVector(4000.0, 0.0, 0.0);
	FHurlAIPassEvalInput Dist50 = ShortIn; Dist50.TargetPos = FVector(5000.0, 0.0, 0.0);
	const auto Eval20 = T.EvaluatePassCandidate(Dist20, Club);
	const auto Eval30 = T.EvaluatePassCandidate(Dist30, Club);
	const auto Eval40 = T.EvaluatePassCandidate(Dist40, Club);
	const auto Eval50 = T.EvaluatePassCandidate(Dist50, Club);
	const double Slope20to30 = Eval30.DistancePenalty - Eval20.DistancePenalty;
	const double Slope40to50 = Eval50.DistancePenalty - Eval40.DistancePenalty;
	TestTrue(FString::Printf(TEXT("Distance penalty grows steeply above 40 m (20->30 m: +%.3f, 40->50 m: +%.3f)"),
		Slope20to30, Slope40to50),
		Eval50.bEligible && Slope40to50 > Slope20to30 * 5.0);

	// (b) Cross-field switch (> 35 m lateral) gate & penalty.
	FHurlAIPassEvalInput SwitchIn = ShortIn;
	SwitchIn.PasserPos = FVector(0.0, -2000.0, 0.0);
	SwitchIn.PasserForward = FVector(0.3, 0.95, 0.0).GetSafeNormal();
	SwitchIn.TargetPos = FVector(600.0, 1800.0, 0.0); // 38 m lateral (> 35 m)
	SwitchIn.TimeOnBallSec = 0.6f; // < 1.0 s -> rejected
	SwitchIn.NearestOpponentToPasserCm = 1200.f;
	const auto SwitchTooFast = T.EvaluatePassCandidate(SwitchIn, Club);
	TestTrue(TEXT("Cross-field switch rejected when TimeOnBall < 1.0 s"), !SwitchTooFast.bEligible && SwitchTooFast.bRejectedSwitchGate);

	SwitchIn.TimeOnBallSec = 1.4f;
	SwitchIn.NearestOpponentToPasserCm = 450.f; // < 6 m -> rejected
	const auto SwitchPressed = T.EvaluatePassCandidate(SwitchIn, Club);
	TestTrue(TEXT("Cross-field switch rejected when opponent within 6 m"), !SwitchPressed.bEligible && SwitchPressed.bRejectedSwitchGate);

	SwitchIn.NearestOpponentToPasserCm = 850.f; // >= 6 m AND >= 1.0 s -> allowed with switch penalty
	const auto SwitchAllowed = T.EvaluatePassCandidate(SwitchIn, Club);
	TestTrue(TEXT("Cross-field switch allowed when TimeOnBall >= 1.0 s and no opponent within 6 m, with penalty"),
		SwitchAllowed.bEligible && SwitchAllowed.SwitchPenalty > 0.5);

	// (c) Pressure penalty hurts far options more than short outlets.
	FHurlAIPassEvalInput PressShort = ShortIn;
	PressShort.TargetPos = FVector(700.0, 0.0, 0.0);
	PressShort.NearestOpponentToPasserCm = 200.f;
	FHurlAIPassEvalInput PressFar = ShortIn;
	PressFar.TargetPos = FVector(3200.0, 0.0, 0.0);
	PressFar.NearestOpponentToPasserCm = 200.f;
	const auto EvalPressShort = T.EvaluatePassCandidate(PressShort, Club);
	const auto EvalPressFar = T.EvaluatePassCandidate(PressFar, Club);
	TestTrue(FString::Printf(TEXT("Pressure penalty hits far passes harder than short outlets (short %.3f < far %.3f)"),
		EvalPressShort.PressurePenalty, EvalPressFar.PressurePenalty),
		EvalPressFar.PressurePenalty > EvalPressShort.PressurePenalty + 0.5);

	// (d) Interception lane risk penalizes blocked lanes.
	const FVector LaneOpp[] = {FVector(1000.0, 30.0, 0.0)};
	const FVector ClearOpp[] = {FVector(1000.0, 900.0, 0.0)};
	const float BlockedRisk = T.ComputeInterceptionLaneRisk(FVector::ZeroVector, FVector(2000.0, 0.0, 0.0), 0.9f, LaneOpp);
	const float ClearRisk = T.ComputeInterceptionLaneRisk(FVector::ZeroVector, FVector(2000.0, 0.0, 0.0), 0.9f, ClearOpp);
	TestTrue(FString::Printf(TEXT("Defender in pass lane produces substantial interception risk (blocked %.3f vs clear %.3f)"),
		BlockedRisk, ClearRisk),
		BlockedRisk > 0.8f && ClearRisk < 0.05f);
	return true;
}

// =============================================================================
// 2.3 — Execution Error (Direction Normal, Power Normal, Mishits, Both Teams + Human Assist)
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAIPT_ExecutionError, "HurlingGame.PT.AI.ExecutionError",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAIPT_ExecutionError::RunTest(const FString&)
{
	const UHurlAITuning& T = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& AllStar = T.GetPreset(HurlingMatch::EDifficulty::AllStar);
	const FHurlAIDifficultyPreset& Club = T.GetPreset(HurlingMatch::EDifficulty::Club);

	auto MeasureDistribution = [&](const FHurlPassErrorContext& Ctx, const FHurlAIDifficultyPreset& Preset, int32 Seed,
		double& OutDirSigma, double& OutPowSigma, double& OutMishitRate, int32& OutUnderhitCount, int32& OutSkewCount)
	{
		FRandomStream Rng(Seed);
		constexpr int32 N = 4000;
		double SumDirSq = 0.0;
		double SumPowSq = 0.0;
		int32 CleanCount = 0;
		int32 Mishits = 0;
		OutUnderhitCount = 0;
		OutSkewCount = 0;
		for (int32 i = 0; i < N; ++i)
		{
			const FHurlPassErrorSample S = T.SamplePassError(Ctx, Preset, Rng);
			if (S.bMishit)
			{
				++Mishits;
				if (S.PowerMultiplier < 0.55f) { ++OutUnderhitCount; }
				if (FMath::Abs(S.DirectionErrorDeg) >= 10.f) { ++OutSkewCount; }
			}
			else
			{
				++CleanCount;
				SumDirSq += static_cast<double>(S.DirectionErrorDeg) * static_cast<double>(S.DirectionErrorDeg);
				const double PowDiff = static_cast<double>(S.PowerMultiplier) - 1.0;
				SumPowSq += PowDiff * PowDiff;
			}
		}
		OutDirSigma = CleanCount > 0 ? FMath::Sqrt(SumDirSq / CleanCount) : 0.0;
		OutPowSigma = CleanCount > 0 ? FMath::Sqrt(SumPowSq / CleanCount) : 0.0;
		OutMishitRate = static_cast<double>(Mishits) / static_cast<double>(N);
	};

	// Elite, unpressured, short, planted, strong-side (~1.5 deg, ~4% power, ~2% mishits).
	FHurlPassErrorContext EliteShort;
	EliteShort.DistanceCm = 700.f;
	EliteShort.NearestOpponentCm = 1200.f;
	EliteShort.PasserSpeedCmS = 100.f;
	EliteShort.bWeakSide = false;
	EliteShort.bIsHuman = false;
	EliteShort.bHandPass = false;

	double EliteDir = 0, ElitePow = 0, EliteMishit = 0;
	int32 EliteUnder = 0, EliteSkew = 0;
	MeasureDistribution(EliteShort, AllStar, 1001, EliteDir, ElitePow, EliteMishit, EliteUnder, EliteSkew);
	TestTrue(FString::Printf(TEXT("Elite unpressured short direction sigma ~1.5 deg (measured %.2f deg)"), EliteDir),
		EliteDir >= 1.2 && EliteDir <= 1.9);
	TestTrue(FString::Printf(TEXT("Elite unpressured short power sigma ~4%% (measured %.2f%%)"), ElitePow * 100.0),
		ElitePow >= 0.030 && ElitePow <= 0.052);
	TestTrue(FString::Printf(TEXT("Elite unpressured mishit rate ~2%% (measured %.2f%%)"), EliteMishit * 100.0),
		EliteMishit >= 0.010 && EliteMishit <= 0.035);

	// Average (Club), pressured, long, sprinting, weak-side (~6 deg, ~12% power, ~6% mishits).
	FHurlPassErrorContext AvgHard;
	AvgHard.DistanceCm = 4200.f;
	AvgHard.NearestOpponentCm = 160.f;
	AvgHard.PasserSpeedCmS = 750.f;
	AvgHard.bWeakSide = true;
	AvgHard.bIsHuman = false;
	AvgHard.bHandPass = false;

	double HardDir = 0, HardPow = 0, HardMishit = 0;
	int32 HardUnder = 0, HardSkew = 0;
	MeasureDistribution(AvgHard, Club, 2002, HardDir, HardPow, HardMishit, HardUnder, HardSkew);
	TestTrue(FString::Printf(TEXT("Club pressured long direction sigma ~6 deg (measured %.2f deg)"), HardDir),
		HardDir >= 5.0 && HardDir <= 7.0);
	TestTrue(FString::Printf(TEXT("Club pressured long power sigma ~12%% (measured %.2f%%)"), HardPow * 100.0),
		HardPow >= 0.095 && HardPow <= 0.145);
	TestTrue(FString::Printf(TEXT("Club pressured mishit rate ~6%% with both under-hit and skewed outcomes (%.2f%%, under=%d, skew=%d)"),
		HardMishit * 100.0, HardUnder, HardSkew),
		HardMishit >= 0.040 && HardMishit <= 0.085 && HardUnder > 20 && HardSkew > 20);

	// Individual factor monotonicity: distance, pressure, speed, weak-side.
	FHurlPassErrorContext Base = EliteShort;
	const float BaseSev = T.ComputeErrorSeverity01(Base, Club);
	FHurlPassErrorContext LongCtx = Base; LongCtx.DistanceCm = 3800.f;
	FHurlPassErrorContext PressCtx = Base; PressCtx.NearestOpponentCm = 200.f;
	FHurlPassErrorContext FastCtx = Base; FastCtx.PasserSpeedCmS = 740.f;
	FHurlPassErrorContext WeakCtx = Base; WeakCtx.bWeakSide = true;
	TestTrue(TEXT("Error severity increases with distance"), T.ComputeErrorSeverity01(LongCtx, Club) > BaseSev + 0.10f);
	TestTrue(TEXT("Error severity increases with pressure"), T.ComputeErrorSeverity01(PressCtx, Club) > BaseSev + 0.10f);
	TestTrue(TEXT("Error severity increases with passer speed"), T.ComputeErrorSeverity01(FastCtx, Club) > BaseSev + 0.05f);
	TestTrue(TEXT("Error severity increases on weak-side pass"), T.ComputeErrorSeverity01(WeakCtx, Club) > BaseSev + 0.05f);

	// Deterministic repeatability with identical seed.
	FRandomStream R1(9001), R2(9001);
	const FHurlPassErrorSample S1 = T.SamplePassError(AvgHard, Club, R1);
	const FHurlPassErrorSample S2 = T.SamplePassError(AvgHard, Club, R2);
	TestTrue(TEXT("Error sampling is bit-for-bit deterministic for the same seed"),
		S1.DirectionErrorDeg == S2.DirectionErrorDeg && S1.PowerMultiplier == S2.PowerMultiplier && S1.bMishit == S2.bMishit);

	// Human assist bounds check.
	FHurlPassErrorContext HumanHard = AvgHard; HumanHard.bIsHuman = true;
	FRandomStream HRng(3003);
	const FHurlPassErrorSample HS = T.SamplePassError(HumanHard, Club, HRng);
	TestTrue(TEXT("Human pass assist limits error below full AI error sigma"),
		HS.DirectionSigmaDeg > 0.2f && HS.DirectionSigmaDeg <= T.HumanAssistMaxDirSigmaDeg + 1e-4f
		&& HS.PowerSigmaFrac <= T.HumanAssistMaxPowerSigmaFrac + 1e-4f);

	// Live LinkPass verification on BOTH teams' AI.
	AHurlingPracticeController* PC = nullptr;
	AHurlingPracticeMode* Mode = PrepareLiveMatch(*this, PC);
	if (!Mode)
	{
		return false;
	}
	for (const bool bHomeSide : {true, false})
	{
		const auto& Squad = Mode->GetMatchTeam(bHomeSide);
		AHurlingPlayer* Passer = Squad[8];
		AHurlingPlayer* Receiver = Squad[11];
		if (Passer->IsPlayerControlled())
		{
			Passer = Squad[9];
		}
		AHurlingSliotar* Ball = Mode->GetSliotar();
		Mode->SeedMatchAIRng(5150);
		TArray<FVector> Vels;
		for (int32 i = 0; i < 16; ++i)
		{
			const double DirX = bHomeSide ? 1.0 : -1.0;
			const float Yaw = bHomeSide ? 0.f : 180.f;
			Passer->ResetAt(FTransform(FRotator(0, Yaw, 0), FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
			Receiver->ResetAt(FTransform(FRotator(0, Yaw, 0), FVector(DirX * 2200.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
			Ball->GiveTo(*Passer);
			Mode->LinkPass(*Passer, Receiver, FVector(DirX, 0.0, 0.0), false);
			Vels.Add(Ball->GetFlightVelocity());
		}
		double MaxAngleDeg = 0.0, MaxSpeedDiff = 0.0;
		const FVector RefDir = Vels[0].GetSafeNormal2D();
		const double RefSpd = Vels[0].Size();
		for (int32 i = 1; i < Vels.Num(); ++i)
		{
			const double Dot = FMath::Clamp(FVector::DotProduct(RefDir, Vels[i].GetSafeNormal2D()), -1.0, 1.0);
			MaxAngleDeg = FMath::Max(MaxAngleDeg, FMath::RadiansToDegrees(FMath::Acos(Dot)));
			MaxSpeedDiff = FMath::Max(MaxSpeedDiff, FMath::Abs(Vels[i].Size() - RefSpd));
		}
		TestTrue(FString::Printf(TEXT("%s AI passes exhibit realistic direction & power error (max angle %.2f deg, max speed diff %.1f cm/s)"),
			bHomeSide ? TEXT("Home") : TEXT("Away"), MaxAngleDeg, MaxSpeedDiff),
			MaxAngleDeg > 1.5 && MaxSpeedDiff > 60.0);
	}
	return true;
}

// =============================================================================
// 2.4 — AI Sprinting & Stamina Drain / Exhaustion / Recovery
// =============================================================================
namespace
{
	class FCheckAISprintAndStamina final : public IAutomationLatentCommand
	{
	public:
		FCheckAISprintAndStamina(FAutomationTestBase& InTest, AHurlingPracticeMode& InMode)
			: Test(InTest), Mode(&InMode)
		{
		}

		bool Update() override
		{
			if (!Mode.IsValid())
			{
				Test.AddError(TEXT("Mode lost during AI sprint/stamina test."));
				return true;
			}
			AHurlingPlayer* Runner = Mode->GetMatchTeam(false)[8];
			const float Dt = Mode->GetWorld()->GetDeltaSeconds();
			if (Phase == 0)
			{
				Runner->ResetAt(FTransform(FRotator::ZeroRotator, FVector(-5000.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				StartStamina = Runner->GetStamina();
				Phase = 1;
			}
			if (Phase == 1)
			{
				// Phase 1: Sprint toward distant target for 2.2 s -> exceed 660 cm/s and drain stamina.
				Runner->GuideTo(FVector(5500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0), 0.98f, false, Dt, true);
				PeakSpeed = FMath::Max(PeakSpeed, Runner->GetVelocity().Size2D());
				Elapsed += Dt;
				if (Elapsed >= 2.2)
				{
					AfterSprintStamina = Runner->GetStamina();
					Test.TestTrue(FString::Printf(TEXT("Chasing AI reaches true sprint speed > 660 cm/s (peak %.1f cm/s)"), PeakSpeed),
						PeakSpeed > 660.0);
					Test.TestTrue(FString::Printf(TEXT("Sprinting drains stamina (start %.2f -> after 2.2 s %.2f)"), StartStamina, AfterSprintStamina),
						AfterSprintStamina < StartStamina - 0.15f);
					Runner->SetStaminaForTest(0.03f, false);
					Elapsed = 0.0;
					Phase = 2;
				}
				return false;
			}
			if (Phase == 2)
			{
				Runner->GuideTo(FVector(5500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0), 0.98f, false, Dt, true);
				Elapsed += Dt;
				if (Elapsed >= 0.45)
				{
					Test.TestTrue(TEXT("Draining stamina to zero triggers sprint exhaustion lockout"), Runner->IsStaminaExhausted());
					ExhaustedStamina = Runner->GetStamina();
					Elapsed = 0.0;
					Phase = 3;
				}
				return false;
			}
			// Phase 3: Jog (bWantsSprint = false) for 3.2 s -> stamina recovers past resume threshold and clears exhaustion.
			Runner->GuideTo(FVector(-5000.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0), 0.75f, false, Dt, false);
			Elapsed += Dt;
			if (Elapsed >= 3.2)
			{
				const float RecoveredStamina = Runner->GetStamina();
				Test.TestTrue(FString::Printf(TEXT("Jogging recovers stamina and clears exhaustion (%.2f -> %.2f, exhausted=%d)"),
					ExhaustedStamina, RecoveredStamina, Runner->IsStaminaExhausted() ? 1 : 0),
					RecoveredStamina > ExhaustedStamina + 0.25f && !Runner->IsStaminaExhausted());
				return true;
			}
			return false;
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		int32 Phase = 0;
		double Elapsed = 0.0;
		double PeakSpeed = 0.0;
		float StartStamina = 1.f;
		float AfterSprintStamina = 1.f;
		float ExhaustedStamina = 0.f;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAIPT_SprintAndStamina, "HurlingGame.PT.AI.SprintAndStamina",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAIPT_SprintAndStamina::RunTest(const FString&)
{
	AHurlingPracticeController* PC = nullptr;
	AHurlingPracticeMode* Mode = PrepareLiveMatch(*this, PC);
	if (!Mode)
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FCheckAISprintAndStamina(*this, *Mode));
	return true;
}

#endif
