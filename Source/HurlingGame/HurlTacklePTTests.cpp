#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlTackleTuning.h"
#include "HurlerMotionTable.h"
#include "HurlingKinesthetics.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"

// Playtest Fixes Plan, Phase 6: the ball-state tackling model. These tests call UHurlTackleTuning exactly as the game does.
// Built with HURL_PT6_LEGACY_RED 1 every check goes through the 71a028a tackling instead (any stick press at a carrier in
// reach spills the ball; a charge at |side dot| >= 0.70 is an "Illegal charge"; the strike toss plays at 1.65x; the AI
// pokes any carrier after its telegraph), which is how the red run before the change was recorded.
#define HURL_PT6_LEGACY_RED 0

namespace HurlTacklePTModel
{
	constexpr int32 TackleTestSeed = 60600;
	constexpr int32 TackleTestTrials = 4000;
	/** 71a028a values: poke reach, AI poke engage distance, the charge speed and side dot, the strike clip rate. */
	constexpr double TackleTestLegacyPokeReachCm = 190.0;
	constexpr double TackleTestLegacyAIEngageCm = 142.0;
	constexpr double TackleTestLegacyChargeCmS = 230.0;
	constexpr double TackleTestLegacySideDot = .70;
	constexpr float TackleTestLegacyStrikeRate = 1.65f;
	/** Phase 6 targets. */
	constexpr double TackleTestWinMinPct = 25.0;
	constexpr double TackleTestWinMaxPct = 40.0;
	constexpr double TackleTestFoulMaxPct = 20.0;
	constexpr float TackleTestTossMinSec = .25f;
	constexpr float TackleTestTossMaxSec = .40f;
	/** Club difficulty skill (UHurlAITuning ClubPreset.SkillFactor). */
	constexpr float TackleTestClubSkill = .48f;
	/** The solo bounce cadence (FHurlingSoloRhythm, standing to full pace). */
	constexpr float TackleTestBounceHzMin = 2.05f;
	constexpr float TackleTestBounceHzMax = 2.40f;
	/** A strike's wind-up before the toss: toss_start (0.067-0.117 s of clip) less the charged entry pose, at 1.65x. */
	constexpr float TackleTestWindUpMinSec = .01f;
	constexpr float TackleTestWindUpMaxSec = .07f;

	bool IsCarrierState(EHurlTackleBallState State)
	{
		return State == EHurlTackleBallState::InHand || State == EHurlTackleBallState::OnHurley || State == EHurlTackleBallState::StrikeToss;
	}

	/** 71a028a: the side dot of AHurlingPracticeMode::ResolveContact (carrier forward . line from tackler to carrier). */
	double LegacySideDot(float ApproachAngleDeg)
	{
		return -FMath::Cos(FMath::DegreesToRadians(static_cast<double>(ApproachAngleDeg)));
	}

	EHurlTackleKind SelectStick(const UHurlTackleTuning& Tackle, EHurlTackleBallState State, float ApproachAngleDeg)
	{
#if HURL_PT6_LEGACY_RED
		// 71a028a: X at a rival carrier is the same poke whatever he is doing with the ball.
		(void)Tackle;
		(void)ApproachAngleDeg;
		return IsCarrierState(State) ? EHurlTackleKind::Flick : EHurlTackleKind::None;
#else
		return Tackle.SelectStickTackle(State, ApproachAngleDeg);
#endif
	}

	FHurlTackleResult Resolve(const UHurlTackleTuning& Tackle, const FHurlTackleContext& Ctx, FRandomStream& Rng)
	{
#if HURL_PT6_LEGACY_RED
		(void)Tackle;
		Rng.GetFraction();
		Rng.GetFraction();
		FHurlTackleResult Result;
		const double Side = LegacySideDot(Ctx.ApproachAngleDeg);
		if (Ctx.Kind == EHurlTackleKind::Shoulder)
		{
			const bool bCharge = Ctx.ClosingSpeedCmS > TackleTestLegacyChargeCmS;
			Result.Outcome = !bCharge ? EHurlTackleOutcome::Nudge
				: FMath::Abs(Side) >= TackleTestLegacySideDot ? EHurlTackleOutcome::Foul
				: IsCarrierState(Ctx.BallState) ? EHurlTackleOutcome::Won : EHurlTackleOutcome::OffBalance;
			Result.SuccessChance = Result.Outcome == EHurlTackleOutcome::Won ? 1.f : 0.f;
			return Result;
		}
		// Any poke at a carrier in reach spills the ball, unless a guarding carrier shields it on his blind side.
		Result.Outcome = !IsCarrierState(Ctx.BallState) ? EHurlTackleOutcome::Missed
			: Ctx.bCarrierShielding && Side < -.12 ? EHurlTackleOutcome::Shielded : EHurlTackleOutcome::Won;
		Result.SuccessChance = Result.Outcome == EHurlTackleOutcome::Won ? 1.f : 0.f;
		return Result;
#else
		return Tackle.ResolveTackle(Ctx, Rng);
#endif
	}

	float SuccessChance(const UHurlTackleTuning& Tackle, const FHurlTackleContext& Ctx)
	{
#if HURL_PT6_LEGACY_RED
		FRandomStream Scratch(TackleTestSeed);
		return Resolve(Tackle, Ctx, Scratch).SuccessChance;
#else
		return Tackle.ComputeSuccessChance(Ctx);
#endif
	}

	FString FoulReason(const FHurlTackleResult& Result)
	{
#if HURL_PT6_LEGACY_RED
		return Result.IsFoul() ? TEXT("Illegal charge") : TEXT("");
#else
		return UHurlTackleTuning::GetFoulReason(Result.Foul);
#endif
	}

	EHurlTackleKind ChooseAI(const UHurlTackleTuning& Tackle, const FHurlAITackleInput& In)
	{
#if HURL_PT6_LEGACY_RED
		// 71a028a: a chaser pokes any carrier within 1.42 m once its telegraph has run.
		(void)Tackle;
		return IsCarrierState(In.BallState) && In.bCooldownReady && In.DistanceCm <= TackleTestLegacyAIEngageCm
			&& In.EngagedSec >= In.TelegraphSec ? EHurlTackleKind::StickAtHand : EHurlTackleKind::None;
#else
		return Tackle.ChooseAITackle(In);
#endif
	}

	float TossWindowSec(const UHurlTackleTuning& Tackle, EHurlerClip Clip, float NearestOpponentCm)
	{
		const float Toss = HurlerMotion::EventTime(Clip, TEXT("toss_start"), -1.f);
		const float Peak = HurlerMotion::EventTime(Clip, TEXT("windup_peak"), -1.f);
		const float Contact = HurlerMotion::EventTime(Clip, TEXT("contact"), -1.f);
#if HURL_PT6_LEGACY_RED
		(void)Tackle;
		(void)Peak;
		(void)NearestOpponentCm;
		return (Contact - Toss) / TackleTestLegacyStrikeRate;
#else
		return FHurlStrikeTossWarp::Make(Toss, Peak, Contact, Tackle.ComputeTossWindowSec(NearestOpponentCm), AHurlingPlayer::StrikeClipRate)
			.RealSeconds(Toss, Contact);
#endif
	}

	/** A tackle at a standing carrier of even balance, Club skill, perfectly timed, from the given angle. */
	FHurlTackleContext MakeContext(EHurlTackleKind Kind, EHurlTackleBallState State, float ApproachAngleDeg)
	{
		FHurlTackleContext Ctx;
		Ctx.Kind = Kind;
		Ctx.BallState = State;
		Ctx.ApproachAngleDeg = ApproachAngleDeg;
		Ctx.TacklerSkill = TackleTestClubSkill;
		Ctx.ClosingSpeedCmS = 450.f;
		return Ctx;
	}

	struct FOutcomeTally
	{
		int32 Attempts = 0;
		int32 Won = 0;
		int32 Fouls = 0;
		int32 Whiffs = 0;
		TSet<FString> FoulReasons;

		void Add(const FHurlTackleResult& Result)
		{
			++Attempts;
			Won += Result.Won() ? 1 : 0;
			Whiffs += Result.Outcome == EHurlTackleOutcome::Missed ? 1 : 0;
			if (Result.IsFoul())
			{
				++Fouls;
				FoulReasons.Add(FoulReason(Result));
			}
		}

		double Pct(int32 Count) const { return Attempts ? 100.0 * Count / Attempts : 0.0; }
		FString Summary() const
		{
			return FString::Printf(TEXT("won %5.1f%%, whiff %5.1f%%, foul %5.1f%% %s"), Pct(Won), Pct(Whiffs), Pct(Fouls),
				FoulReasons.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("(%s)"), *FString::Join(FoulReasons.Array(), TEXT(", "))));
		}
	};

	const TCHAR* AngleName(float ApproachAngleDeg)
	{
		return ApproachAngleDeg < 45.f ? TEXT("front") : ApproachAngleDeg > 135.f ? TEXT("behind") : TEXT("beside");
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_BallStateRules, "HurlingGame.PT.Tackle.BallStateRules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_BallStateRules::RunTest(const FString&)
{
	using namespace HurlTacklePTModel;
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	static const EHurlTackleBallState States[] = {EHurlTackleBallState::InHand, EHurlTackleBallState::OnHurley,
		EHurlTackleBallState::StrikeToss, EHurlTackleBallState::Airborne, EHurlTackleBallState::Loose};
	static const float Angles[] = {0.f, 90.f, 180.f};
	AddInfo(TEXT("[PT6] Ball state x tackle (perfect timing, standing carrier, even balance, Club skill; X from front / beside / behind, B side-on at 4.5 m/s)"));
	for (const EHurlTackleBallState State : States)
	{
		for (const float Angle : Angles)
		{
			const EHurlTackleKind Kind = SelectStick(Tackle, State, Angle);
			FOutcomeTally Tally;
			FRandomStream Rng(TackleTestSeed);
			for (int32 Trial = 0; Trial < TackleTestTrials; ++Trial)
			{
				FHurlTackleContext Ctx = MakeContext(Kind, State, Angle);
				Ctx.bCarryHandSide = Trial % 2 == 0;
				Tally.Add(Kind == EHurlTackleKind::None ? FHurlTackleResult() : Resolve(Tackle, Ctx, Rng));
			}
			AddInfo(FString::Printf(TEXT("[PT6] %-10s X %-6s -> %-9s %s"), UHurlTackleTuning::GetBallStateName(State), AngleName(Angle),
				UHurlTackleTuning::GetKindName(Kind), Kind == EHurlTackleKind::None ? TEXT("(X scoops, leaps or ground-flicks the ball)") : *Tally.Summary()));
			switch (State)
			{
			case EHurlTackleBallState::InHand:
				TestEqual(FString::Printf(TEXT("InHand, X from %s: the stick never wins the ball"), AngleName(Angle)), Tally.Won, 0);
				TestTrue(FString::Printf(TEXT("InHand, X from %s: a whiff or 'Striking the hand' (whiffs %d, fouls %d)"), AngleName(Angle), Tally.Whiffs, Tally.Fouls),
					Tally.Whiffs > 0 && Tally.Fouls > 0 && Tally.FoulReasons.Num() == 1 && Tally.FoulReasons.Contains(TEXT("Striking the hand")));
				break;
			case EHurlTackleBallState::OnHurley:
				TestTrue(FString::Printf(TEXT("OnHurley, X from %s is the flick and can win the ball (%.1f%%)"), AngleName(Angle), Tally.Pct(Tally.Won)),
					Kind == EHurlTackleKind::Flick && Tally.Won > 0);
				break;
			case EHurlTackleBallState::StrikeToss:
				TestTrue(FString::Printf(TEXT("StrikeToss, X from %s is the %s and can stop the strike (%.1f%%)"), AngleName(Angle),
					Angle < 45.f ? TEXT("block") : TEXT("hook"), Tally.Pct(Tally.Won)),
					Kind == (Angle < 45.f ? EHurlTackleKind::Block : EHurlTackleKind::Hook) && Tally.Won > 0);
				break;
			default:
				TestTrue(FString::Printf(TEXT("%s: X is not a tackle on a player (it plays the ball)"), UHurlTackleTuning::GetBallStateName(State)),
					Kind == EHurlTackleKind::None && Tally.Won == 0);
				break;
			}
		}
		// B: a legal side-on shoulder at charging speed.
		FOutcomeTally Shoulder;
		FRandomStream Rng(TackleTestSeed);
		for (int32 Trial = 0; Trial < TackleTestTrials; ++Trial)
		{
			FHurlTackleContext Ctx = MakeContext(EHurlTackleKind::Shoulder, State, 90.f);
			Ctx.bPlayingBall = true;
			Shoulder.Add(Resolve(Tackle, Ctx, Rng));
		}
		AddInfo(FString::Printf(TEXT("[PT6] %-10s B beside -> Shoulder  %s"), UHurlTackleTuning::GetBallStateName(State), *Shoulder.Summary()));
		TestEqual(FString::Printf(TEXT("%s: a side-on shoulder playing the ball is never a foul"), UHurlTackleTuning::GetBallStateName(State)), Shoulder.Fouls, 0);
		TestEqual(FString::Printf(TEXT("%s: the shoulder can knock the ball loose only from a carrier"), UHurlTackleTuning::GetBallStateName(State)),
			Shoulder.Won > 0, IsCarrierState(State));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_TimingAndAngle, "HurlingGame.PT.Tackle.TimingAndAngle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_TimingAndAngle::RunTest(const FString&)
{
	using namespace HurlTacklePTModel;
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	struct FCase
	{
		EHurlTackleKind Kind;
		EHurlTackleBallState State;
		float BestAngle;
	};
	static const FCase Cases[] = {
		{EHurlTackleKind::Flick, EHurlTackleBallState::OnHurley, 0.f},
		{EHurlTackleKind::Hook, EHurlTackleBallState::StrikeToss, 180.f},
		{EHurlTackleKind::Block, EHurlTackleBallState::StrikeToss, 0.f}};
	static const float Errors[] = {0.f, -.06f, .06f, -.12f, .12f, .16f, -.20f, .20f, .28f, -.30f};
	for (const FCase& Case : Cases)
	{
		const FString Name = UHurlTackleTuning::GetKindName(Case.Kind);
		FString Row;
		TArray<float, TInlineAllocator<10>> Chances;
		for (const float Error : Errors)
		{
			FHurlTackleContext Ctx = MakeContext(Case.Kind, Case.State, Case.BestAngle);
			Ctx.TimingErrorSec = Error;
			Chances.Add(SuccessChance(Tackle, Ctx));
			Row += FString::Printf(TEXT("  %+.2f s %4.1f%%"), Error, 100.f * Chances.Last());
		}
		AddInfo(FString::Printf(TEXT("[PT6] %s timing:%s"), *Name, *Row));
		TestTrue(FString::Printf(TEXT("%s: full credit within +/-0.12 s of the ideal instant"), *Name),
			Chances[0] > 0.f && Chances[1] == Chances[0] && Chances[2] == Chances[0] && Chances[3] == Chances[0] && Chances[4] == Chances[0]);
		if (Case.Kind == EHurlTackleKind::Flick)
		{
			TestTrue(FString::Printf(TEXT("%s: credit falls away outside the window (0.16 s %.2f, 0.20 s %.2f, 0.28 s %.2f of ideal)"), *Name,
				Chances[5] / FMath::Max(Chances[0], UE_SMALL_NUMBER), Chances[7] / FMath::Max(Chances[0], UE_SMALL_NUMBER), Chances[8] / FMath::Max(Chances[0], UE_SMALL_NUMBER)),
				Chances[5] < Chances[0] && Chances[7] < Chances[5] && Chances[6] == Chances[7] && Chances[8] == 0.f && Chances[9] == 0.f);
		}
		else
		{
			// The ideal window ends at the strike's contact: later than that the sliotar has gone; earlier, credit falls away.
			TestTrue(FString::Printf(TEXT("%s: after the strike's contact it is too late (+0.16 s %.2f, +0.20 s %.2f, +0.28 s %.2f of ideal)"), *Name,
				Chances[5] / FMath::Max(Chances[0], UE_SMALL_NUMBER), Chances[7] / FMath::Max(Chances[0], UE_SMALL_NUMBER), Chances[8] / FMath::Max(Chances[0], UE_SMALL_NUMBER)),
				FMath::IsNearlyEqual(Tackle.GetIdealLeadSec(Case.Kind), Tackle.IdealWindowSec) && Chances[5] == 0.f && Chances[7] == 0.f && Chances[8] == 0.f);
			TestTrue(FString::Printf(TEXT("%s: too early, credit falls away (-0.20 s %.2f, -0.30 s %.2f of ideal)"), *Name,
				Chances[6] / FMath::Max(Chances[0], UE_SMALL_NUMBER), Chances[9] / FMath::Max(Chances[0], UE_SMALL_NUMBER)),
				Chances[6] > 0.f && Chances[6] < Chances[0] && Chances[9] == 0.f);
		}

		FString AngleRow;
		float Front = 0.f, Side = 0.f, Behind = 0.f;
		for (const float Angle : {0.f, 90.f, 180.f})
		{
			const FHurlTackleContext Ctx = MakeContext(Case.Kind, Case.State, Angle);
			const float Chance = SuccessChance(Tackle, Ctx);
			(Angle == 0.f ? Front : Angle == 90.f ? Side : Behind) = Chance;
			AngleRow += FString::Printf(TEXT("  %s %4.1f%%"), AngleName(Angle), 100.f * Chance);
		}
		AddInfo(FString::Printf(TEXT("[PT6] %s angle:%s"), *Name, *AngleRow));
		if (Case.Kind == EHurlTackleKind::Flick)
		{
			TestTrue(TEXT("A flick is best from in front, then beside, worst from behind"), Front > Side && Side > Behind && Behind > 0.f);
		}
		else if (Case.Kind == EHurlTackleKind::Hook)
		{
			TestTrue(TEXT("A hook is best from behind, then beside, and is no tackle from in front"), Behind > Side && Side > 0.f && Front == 0.f);
		}
		else
		{
			TestTrue(TEXT("A block is best from in front, weaker beside, and is no tackle from behind"), Front > Side && Side > 0.f && Behind == 0.f);
		}
	}

	// Speed and balance: a carrier pulling away is harder to tackle; a stronger tackler against a lighter carrier does better.
	FHurlTackleContext Standing = MakeContext(EHurlTackleKind::Flick, EHurlTackleBallState::OnHurley, 90.f);
	FHurlTackleContext Fleeing = Standing;
	Fleeing.CarrierEscapeSpeedCmS = 650.f;
	FHurlTackleContext Strong = Standing;
	Strong.TacklerBalance = FHurlingAthleteProfile::ForArchetype(1).BalanceScale;
	Strong.CarrierBalance = FHurlingAthleteProfile::ForArchetype(2).BalanceScale;
	const float StandingChance = SuccessChance(Tackle, Standing);
	const float FleeingChance = SuccessChance(Tackle, Fleeing);
	const float StrongChance = SuccessChance(Tackle, Strong);
	AddInfo(FString::Printf(TEXT("[PT6] Flick beside: standing carrier %.1f%%, carrier pulling away at 6.5 m/s %.1f%%, Powerhouse (balance 1.24) on Explosive (0.88) %.1f%%"),
		100.f * StandingChance, 100.f * FleeingChance, 100.f * StrongChance));
	TestTrue(TEXT("Relative speed counts: a carrier pulling away is harder to dispossess"), FleeingChance < StandingChance);
	TestTrue(TEXT("Tackling vs the carrier's BalanceScale counts"), StrongChance > StandingChance);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_ShoulderLegality, "HurlingGame.PT.Tackle.ShoulderLegality",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_ShoulderLegality::RunTest(const FString&)
{
	using namespace HurlTacklePTModel;
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	struct FCase
	{
		const TCHAR* Name;
		float Angle;
		float SpeedCmS;
		bool bPlayingBall;
		const TCHAR* Reason;
	};
	static const FCase Cases[] = {
		{TEXT("side-on at 4.5 m/s, both playing the ball"), 90.f, 450.f, true, TEXT("")},
		{TEXT("side-on at 4.5 m/s, 60 degrees round"), 60.f, 450.f, true, TEXT("")},
		{TEXT("from behind at 4.5 m/s"), 170.f, 450.f, true, TEXT("Charge from behind")},
		{TEXT("front-on at 4.5 m/s"), 10.f, 450.f, true, TEXT("Frontal charge")},
		{TEXT("side-on at 4.5 m/s, ball 20 m away"), 90.f, 450.f, false, TEXT("Not playing the ball")},
		{TEXT("from behind at 1.5 m/s (a nudge)"), 170.f, 150.f, true, TEXT("")}};
	for (const FCase& Case : Cases)
	{
		FOutcomeTally Tally;
		int32 Nudges = 0;
		FRandomStream Rng(TackleTestSeed);
		for (int32 Trial = 0; Trial < TackleTestTrials; ++Trial)
		{
			FHurlTackleContext Ctx = MakeContext(EHurlTackleKind::Shoulder, EHurlTackleBallState::InHand, Case.Angle);
			Ctx.ClosingSpeedCmS = Case.SpeedCmS;
			Ctx.bPlayingBall = Case.bPlayingBall;
			const FHurlTackleResult Result = Resolve(Tackle, Ctx, Rng);
			Nudges += Result.Outcome == EHurlTackleOutcome::Nudge ? 1 : 0;
			Tally.Add(Result);
		}
		AddInfo(FString::Printf(TEXT("[PT6] Shoulder %s: %s, nudge %.1f%%"), Case.Name, *Tally.Summary(), Tally.Pct(Nudges)));
		if (*Case.Reason)
		{
			TestTrue(FString::Printf(TEXT("Shoulder %s is always whistled as '%s'"), Case.Name, Case.Reason),
				Tally.Fouls == Tally.Attempts && Tally.FoulReasons.Num() == 1 && Tally.FoulReasons.Contains(Case.Reason));
		}
		else
		{
			TestEqual(FString::Printf(TEXT("Shoulder %s is legal"), Case.Name), Tally.Fouls, 0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_TossWindow, "HurlingGame.PT.Tackle.TossWindow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_TossWindow::RunTest(const FString&)
{
	using namespace HurlTacklePTModel;
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	static const EHurlerClip Clips[] = {EHurlerClip::StrikePointStand, EHurlerClip::StrikePointRun, EHurlerClip::StrikeGoalStand,
		EHurlerClip::StrikeGoalRun, EHurlerClip::StrikePassStand, EHurlerClip::StrikePassRun, EHurlerClip::StrikeClearStand,
		EHurlerClip::StrikeClearRun, EHurlerClip::KeeperClear};
	static const float Distances[] = {100.f, 500.f, 2000.f};
	for (const EHurlerClip Clip : Clips)
	{
		float Windows[UE_ARRAY_COUNT(Distances)] = {};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Distances); ++Index)
		{
			Windows[Index] = TossWindowSec(Tackle, Clip, Distances[Index]);
		}
		const float Authored = (HurlerMotion::EventTime(Clip, TEXT("contact"), -1.f) - HurlerMotion::EventTime(Clip, TEXT("toss_start"), -1.f))
			/ AHurlingPlayer::StrikeClipRate;
		AddInfo(FString::Printf(TEXT("[PT6] %-16s toss to contact: marker at 1 m %.3f s, 5 m %.3f s, 20 m %.3f s (authored at 1.65x: %.3f s)"),
			HurlerAnim::ClipName(Clip), Windows[0], Windows[1], Windows[2], Authored));
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Distances); ++Index)
		{
			TestTrue(FString::Printf(TEXT("%s toss lasts 0.25-0.4 s with the nearest opponent %.0f m away (%.3f s)"),
				HurlerAnim::ClipName(Clip), Distances[Index] / 100.f, Windows[Index]),
				Windows[Index] >= TackleTestTossMinSec - KINDA_SMALL_NUMBER && Windows[Index] <= TackleTestTossMaxSec + KINDA_SMALL_NUMBER);
		}
		TestTrue(FString::Printf(TEXT("%s toss is longer unpressured (%.3f s) than pressured (%.3f s)"), HurlerAnim::ClipName(Clip), Windows[2], Windows[0]),
			Windows[2] > Windows[0]);
	}

#if !HURL_PT6_LEGACY_RED
	// The downswing keeps its authored speed, and stepping the clip at 60 Hz meets the ball when the window says.
	const float Toss = HurlerMotion::EventTime(EHurlerClip::StrikePointStand, TEXT("toss_start"), -1.f);
	const float Peak = HurlerMotion::EventTime(EHurlerClip::StrikePointStand, TEXT("windup_peak"), -1.f);
	const float Contact = HurlerMotion::EventTime(EHurlerClip::StrikePointStand, TEXT("contact"), -1.f);
	const FHurlStrikeTossWarp Warp = FHurlStrikeTossWarp::Make(Toss, Peak, Contact, Tackle.TossWindowUnpressuredSec, AHurlingPlayer::StrikeClipRate);
	TestTrue(TEXT("The downswing (top of the backswing to contact) plays at the authored 1.65x"),
		FMath::IsNearlyEqual(Warp.RealSeconds(Peak, Contact), (Contact - Peak) / AHurlingPlayer::StrikeClipRate, KINDA_SMALL_NUMBER));
	float ClipTime = 0.f;
	int32 Steps = 0;
	constexpr float Step = 1.f / 60.f;
	while (ClipTime < Contact && Steps < 1000)
	{
		ClipTime = Warp.Advance(ClipTime, Step);
		++Steps;
	}
	const float Stepped = Steps * Step;
	const float Expected = Warp.RealSeconds(0.f, Contact);
	AddInfo(FString::Printf(TEXT("[PT6] Planted point from the release: contact after %.3f s stepped at 60 Hz (%.3f s exact; before: %.3f s)"),
		Stepped, Expected, Contact / AHurlingPlayer::StrikeClipRate));
	TestTrue(TEXT("Stepping the warped clip reaches contact within one frame of the exact time"), FMath::Abs(Stepped - Expected) <= Step);
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_AISameRules, "HurlingGame.PT.Tackle.AISameRules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_AISameRules::RunTest(const FString&)
{
	using namespace HurlTacklePTModel;
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	static const EHurlTackleBallState States[] = {EHurlTackleBallState::InHand, EHurlTackleBallState::OnHurley,
		EHurlTackleBallState::StrikeToss, EHurlTackleBallState::Airborne, EHurlTackleBallState::Loose};
	TMap<FString, int32> Choices;
	int32 StickAtHand = 0, IllegalShoulders = 0, WrongKind = 0;
	for (const EHurlTackleBallState State : States)
	{
		for (float Angle = 0.f; Angle <= 180.f; Angle += 15.f)
		{
			for (float Distance = 40.f; Distance <= 200.f; Distance += 20.f)
			{
				for (float Speed = 0.f; Speed <= 600.f; Speed += 150.f)
				{
					FHurlAITackleInput In;
					In.BallState = State;
					In.ApproachAngleDeg = Angle;
					In.DistanceCm = Distance;
					In.ClosingSpeedCmS = Speed;
					In.EngagedSec = 1.f;
					In.TelegraphSec = .3f;
					const EHurlTackleKind Kind = ChooseAI(Tackle, In);
					Choices.FindOrAdd(FString::Printf(TEXT("%s -> %s"), UHurlTackleTuning::GetBallStateName(State), UHurlTackleTuning::GetKindName(Kind)))++;
					StickAtHand += Kind == EHurlTackleKind::StickAtHand || (State == EHurlTackleBallState::InHand && Kind != EHurlTackleKind::None
						&& Kind != EHurlTackleKind::Shoulder) ? 1 : 0;
					IllegalShoulders += Kind == EHurlTackleKind::Shoulder
						&& Tackle.ClassifyShoulder(Angle, Speed, true) != EHurlTackleFoul::None ? 1 : 0;
					const bool bExpected = Kind == EHurlTackleKind::None
						|| (State == EHurlTackleBallState::InHand && Kind == EHurlTackleKind::Shoulder)
						|| (State == EHurlTackleBallState::OnHurley && Kind == EHurlTackleKind::Flick)
						|| (State == EHurlTackleBallState::StrikeToss && Kind == (Angle <= Tackle.BlockMaxAngleDeg ? EHurlTackleKind::Block : EHurlTackleKind::Hook));
					WrongKind += bExpected ? 0 : 1;
				}
			}
		}
	}
	TArray<FString> Keys;
	Choices.GetKeys(Keys);
	Keys.Sort();
	for (const FString& Key : Keys)
	{
		AddInfo(FString::Printf(TEXT("[PT6] AI choice over the grid: %s x%d"), *Key, Choices[Key]));
	}
	TestEqual(TEXT("The AI never uses the stick on a ball in the hand"), StickAtHand, 0);
	TestEqual(TEXT("The AI only shoulders side-on at charging speed (legal)"), IllegalShoulders, 0);
	TestEqual(TEXT("The AI flicks the solo, hooks or blocks the toss, and leaves loose or airborne balls to first-to-ball"), WrongKind, 0);
	TestTrue(TEXT("The AI does tackle: flicks, hooks, blocks and shoulders all occur"),
		Choices.Contains(TEXT("OnHurley -> Flick")) && Choices.Contains(TEXT("StrikeToss -> Hook"))
		&& Choices.Contains(TEXT("StrikeToss -> Block")) && Choices.Contains(TEXT("InHand -> Shoulder")));

#if !HURL_PT6_LEGACY_RED
	// He only swings at a toss he can still reach before the strike: his reaction plus the tackle's contact delay.
	FHurlAITackleInput Toss;
	Toss.BallState = EHurlTackleBallState::StrikeToss;
	Toss.ApproachAngleDeg = 170.f;
	Toss.DistanceCm = 120.f;
	Toss.ReactionSec = Tackle.ComputeAIReactionSec(TackleTestClubSkill);
	const float Needed = Toss.ReactionSec + Tackle.ContactDelaySec;
	Toss.StrikeTimeToContactSec = Needed + .01f;
	const EHurlTackleKind InTime = Tackle.ChooseAITackle(Toss);
	Toss.StrikeTimeToContactSec = Needed - .01f;
	const EHurlTackleKind TooLate = Tackle.ChooseAITackle(Toss);
	AddInfo(FString::Printf(TEXT("[PT6] AI on a strike toss from behind: %.2f s to contact -> %s, %.2f s -> %s (needs %.3f s)"),
		Needed + .01f, UHurlTackleTuning::GetKindName(InTime), Needed - .01f, UHurlTackleTuning::GetKindName(TooLate), Needed));
	TestTrue(TEXT("The AI hooks a toss it can reach before the strike, and does not swing at one it cannot"),
		InTime == EHurlTackleKind::Hook && TooLate == EHurlTackleKind::None);

	// Better AI read the toss sooner and time it tighter; every draw is a fixed count, so seeded matches stay aligned.
	TestTrue(TEXT("AI reaction to a toss shortens with skill"), Tackle.ComputeAIReactionSec(1.f) < Tackle.ComputeAIReactionSec(0.f));
	TestTrue(TEXT("AI tackle timing tightens with skill"), Tackle.ComputeAITimingSigmaSec(1.f) < Tackle.ComputeAITimingSigmaSec(0.f));
	bool bFixedDraws = true;
	for (int32 Trial = 0; Trial < 200; ++Trial)
	{
		FRandomStream A(TackleTestSeed + Trial), B(TackleTestSeed + Trial);
		Tackle.SampleAITimingErrorSec(TackleTestClubSkill, A);
		for (int32 Draw = 0; Draw < UHurlTackleTuning::AITimingDrawCount; ++Draw)
		{
			B.GetFraction();
		}
		FHurlTackleContext Ctx = MakeContext(static_cast<EHurlTackleKind>(1 + Trial % 5), States[Trial % 5], 15.f * (Trial % 13));
		Ctx.TimingErrorSec = .02f * (Trial % 17) - .16f;
		Tackle.ResolveTackle(Ctx, A);
		for (int32 Draw = 0; Draw < UHurlTackleTuning::TackleDrawCount; ++Draw)
		{
			B.GetFraction();
		}
		bFixedDraws &= A.GetCurrentSeed() == B.GetCurrentSeed();
	}
	TestTrue(TEXT("Every AI timing sample and every tackle resolution takes a fixed number of seeded draws"), bFixedDraws);
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_MonteCarlo, "HurlingGame.PT.Tackle.MonteCarlo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_MonteCarlo::RunTest(const FString&)
{
	using namespace HurlTacklePTModel;
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	constexpr int32 Attempts = 20000;
	FRandomStream Scene(TackleTestSeed);
	FRandomStream Rolls(TackleTestSeed + 1);
	FOutcomeTally All, AI, Human;
	TMap<FString, FOutcomeTally> ByKind;
	const auto Gaussian = [](FRandomStream& Rng)
	{
		const float U1 = FMath::Clamp(Rng.GetFraction(), 1.e-6f, 1.f);
		const float U2 = Rng.GetFraction();
		return FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * UE_PI * U2);
	};
	const float AISigma = Tackle.ComputeAITimingSigmaSec(TackleTestClubSkill);
	const float AIReaction = Tackle.ComputeAIReactionSec(TackleTestClubSkill);
	int32 Generated = 0;
	while (All.Attempts < Attempts && Generated < Attempts * 20)
	{
		++Generated;
		// A realistic challenge: half by AI markers, half by players. Carrier states weighted by how long each lasts in play.
		const bool bAI = Generated % 2 == 0;
		const float StateRoll = Scene.GetFraction();
		const EHurlTackleBallState State = StateRoll < .45f ? EHurlTackleBallState::InHand
			: StateRoll < .78f ? EHurlTackleBallState::OnHurley : EHurlTackleBallState::StrikeToss;
		FHurlTackleContext Ctx;
		Ctx.BallState = State;
		Ctx.TacklerSkill = TackleTestClubSkill;
		Ctx.TacklerBalance = FHurlingAthleteProfile::ForArchetype(Scene.RandRange(0, FHurlingAthleteProfile::ArchetypeCount - 1)).BalanceScale;
		Ctx.CarrierBalance = FHurlingAthleteProfile::ForArchetype(Scene.RandRange(0, FHurlingAthleteProfile::ArchetypeCount - 1)).BalanceScale;
		Ctx.CarrierEscapeSpeedCmS = State == EHurlTackleBallState::StrikeToss ? Scene.FRandRange(0.f, 200.f) : Scene.FRandRange(0.f, 600.f);
		Ctx.bCarryHandSide = Scene.GetFraction() < .5f;
		Ctx.bPlayingBall = true;
		const float BounceHz = Scene.FRandRange(TackleTestBounceHzMin, TackleTestBounceHzMax);
		// Where in the solo bounce a press lands, and the strike's wind-up before the toss (StrikeEntry to toss_start at 1.65x).
		const float BouncePhaseError = (Scene.GetFraction() - .5f) / BounceHz;
		const float WindUpSec = Scene.FRandRange(TackleTestWindUpMinSec, TackleTestWindUpMaxSec);
		bool bShoulderChoice = false;
		if (bAI)
		{
			FHurlAITackleInput In;
			In.BallState = State;
			In.ApproachAngleDeg = Scene.FRandRange(0.f, 180.f);
			In.DistanceCm = Scene.FRandRange(60.f, 170.f);
			In.ClosingSpeedCmS = Scene.FRandRange(0.f, 600.f);
			In.EngagedSec = 1.f;
			In.TelegraphSec = .3f;
			// On a strike he decides as the swing starts: the wind-up, then a pressured toss (he is within reach).
			In.StrikeTimeToContactSec = State == EHurlTackleBallState::StrikeToss ? WindUpSec + Tackle.TossWindowPressuredSec : -1.f;
			In.ReactionSec = AIReaction;
			const EHurlTackleKind Kind = ChooseAI(Tackle, In);
			if (Kind == EHurlTackleKind::None)
			{
				continue;
			}
			Ctx.Kind = Kind;
			Ctx.ApproachAngleDeg = In.ApproachAngleDeg;
			Ctx.ClosingSpeedCmS = In.ClosingSpeedCmS;
			bShoulderChoice = Kind == EHurlTackleKind::Shoulder;
			// The AI aims at the ideal instant with its skill's spread. On a strike it plans from the start of the swing
			// (a short wind-up, then a pressured toss, since it is within reach) and cannot press before it reacts. A hook
			// or block that lands after the strike's contact is too late (the model scores it as a miss).
			const float Noise = AISigma * Gaussian(Scene);
			const float Lead = Tackle.GetIdealLeadSec(Kind);
			const float ToIdealPress = WindUpSec + Tackle.TossWindowPressuredSec - Lead - Tackle.ContactDelaySec;
			Ctx.TimingErrorSec = State == EHurlTackleBallState::OnHurley ? BouncePhaseError * .5f + Noise
				: State == EHurlTackleBallState::StrikeToss ? FMath::Max(Noise, AIReaction - ToIdealPress) : 0.f;
		}
		else
		{
			// Players line up shoulders side-on-ish; X goes in from anywhere. With the ball in the hand most use B, as the
			// no-tackle icon asks, but some still swing the stick.
			bShoulderChoice = State == EHurlTackleBallState::InHand ? Scene.GetFraction() < .75f : Scene.GetFraction() < .15f;
			Ctx.ApproachAngleDeg = bShoulderChoice ? FMath::Clamp(90.f + 40.f * Gaussian(Scene), 0.f, 180.f) : Scene.FRandRange(0.f, 180.f);
			Ctx.ClosingSpeedCmS = Scene.FRandRange(100.f, 600.f);
			Ctx.Kind = bShoulderChoice ? EHurlTackleKind::Shoulder : SelectStick(Tackle, State, Ctx.ApproachAngleDeg);
			const float HumanSpread = .11f;
			Ctx.TimingErrorSec = State == EHurlTackleBallState::OnHurley ? BouncePhaseError * .5f + HumanSpread * Gaussian(Scene)
				: State == EHurlTackleBallState::StrikeToss ? HumanSpread * Gaussian(Scene) : 0.f;
		}
		const FHurlTackleResult Result = Resolve(Tackle, Ctx, Rolls);
		All.Add(Result);
		(bAI ? AI : Human).Add(Result);
		ByKind.FindOrAdd(FString::Printf(TEXT("%s %s"), bAI ? TEXT("AI") : TEXT("Player"), UHurlTackleTuning::GetKindName(Ctx.Kind))).Add(Result);
	}
	TArray<FString> Keys;
	ByKind.GetKeys(Keys);
	Keys.Sort();
	AddInfo(FString::Printf(TEXT("[PT6] MonteCarlo: %d seeded realistic attempts (Club, AcceleRATE balance, carrier escape 0-6 m/s, AI timing sigma %.3f s, reaction %.3f s)"),
		All.Attempts, AISigma, AIReaction));
	for (const FString& Key : Keys)
	{
		AddInfo(FString::Printf(TEXT("[PT6]   %-20s %5d attempts  %s"), *Key, ByKind[Key].Attempts, *ByKind[Key].Summary()));
	}
	AddInfo(FString::Printf(TEXT("[PT6]   AI markers           %5d attempts  %s"), AI.Attempts, *AI.Summary()));
	AddInfo(FString::Printf(TEXT("[PT6]   Players              %5d attempts  %s"), Human.Attempts, *Human.Summary()));
	AddInfo(FString::Printf(TEXT("[PT6]   All                  %5d attempts  %s"), All.Attempts, *All.Summary()));
	TestTrue(FString::Printf(TEXT("25-40%% of attempted tackles win the ball (%.1f%%)"), All.Pct(All.Won)),
		All.Pct(All.Won) >= TackleTestWinMinPct && All.Pct(All.Won) <= TackleTestWinMaxPct);
	TestTrue(FString::Printf(TEXT("Fouls are at most 20%% of attempts (%.1f%%)"), All.Pct(All.Fouls)), All.Pct(All.Fouls) <= TackleTestFoulMaxPct);
	return true;
}

namespace HurlTacklePTModel
{
	void SendIconInput(APlayerController& Controller, const FKey& Key, EInputEvent Event)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Released ? 0.f : 1.f, false, FPlatformTime::Cycles64()));
	}

	/** The context icon (what X will do above the rival, or no tackle), its setting, and the tackle replay setting. */
	class FCheckContextIcon final : public IAutomationLatentCommand
	{
	public:
		FCheckContextIcon(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 60.0)
		{
		}

		~FCheckContextIcon() override
		{
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				if (PC->IsPaused())
				{
					PC->SetPause(false);
				}
				GEngine->Exec(PC->GetWorld(), TEXT("hurl.Tackle.Icon on"));
				GEngine->Exec(PC->GetWorld(), TEXT("hurl.Replay.TackleSlowMo on"));
			}
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("Context icon test timed out at step %d."), Step));
				return true;
			}
#if HURL_PT6_LEGACY_RED
			Test.AddError(TEXT("71a028a has no tackle context icon, icon setting or tackle replay setting."));
			return true;
#else
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Human = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Rival = Mode->GetMatchTeam(false)[9];
			const FVector Mark(-1500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			const auto Preview = [&](const TCHAR* What)
			{
				const AHurlingPlayer* Target = nullptr;
				bool bInReach = false;
				const EHurlTackleKind Kind = Human->PreviewStickTackle(Target, bInReach);
				UE_LOG(LogTemp, Display, TEXT("[PT6] ContextIcon %s: %s over #%d (in reach %d)"), What, UHurlTackleTuning::GetKindName(Kind),
					Target ? Target->GetShirtNumber() : -1, bInReach ? 1 : 0);
				return Target == Rival ? Kind : EHurlTackleKind::None;
			};
			switch (Step)
			{
			case 0:
			{
				GEngine->Exec(PC->GetWorld(), TEXT("hurl.Tackle.Icon off"));
				const bool bOff = !PC->IsTackleIconEnabled();
				PC->SetPause(true);
				SendIconInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Pressed);
				SendIconInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Released);
				Test.TestTrue(TEXT("hurl.Tackle.Icon off turns the icon off"), bOff);
				Step = 1;
				break;
			}
			case 1:
			{
				Test.TestTrue(TEXT("X in the pause menu turns the tackle icon back on"), PC->IsTackleIconEnabled());
				PC->SetPause(false);
				auto* Replay = PC->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
				GEngine->Exec(PC->GetWorld(), TEXT("hurl.Replay.TackleSlowMo off"));
				const bool bReplayOff = Replay && !Replay->AreTackleReplaysEnabled();
				GEngine->Exec(PC->GetWorld(), TEXT("hurl.Replay.TackleSlowMo on"));
				Test.TestTrue(TEXT("hurl.Replay.TackleSlowMo toggles slow-motion tackle replays"), bReplayOff && Replay->AreTackleReplaysEnabled());
				Test.TestTrue(TEXT("Tackle replays play slower than score replays (0.45)"), UHurlTackleTuning::GetDefault().TackleReplayTimeScale < .45f);
				Mode->ResetDrill(*PC, false);
				At = Now;
				Step = 2;
				break;
			}
			case 2:
				if (!Mode->IsPlayStopped() && Now - At > .2)
				{
					// The rival holds the sliotar in his hand; the human stands 3 m away beside him.
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), Mark));
					Ball.GiveTo(*Rival);
					Human->ResetAt(FTransform(FRotator(0.0, -90.0, 0.0), Mark + FVector(0.0, 300.0, 0.0)));
					Test.TestEqual(TEXT("Ball in the hand: the icon shows no tackle"), Preview(TEXT("in hand")), EHurlTackleKind::StickAtHand);
					Rival->TrySolo();
					At = Now;
					Step = 3;
				}
				break;
			case 3:
				Human->ResetAt(FTransform(FRotator(0.0, -90.0, 0.0), Rival->GetActorLocation() + FVector(0.0, 300.0, 0.0)));
				if (Rival->GetTackleBallState() == EHurlTackleBallState::OnHurley)
				{
					Test.TestEqual(TEXT("Soloing: the icon shows the flick"), Preview(TEXT("solo")), EHurlTackleKind::Flick);
					Step = 4;
				}
				else if (Now - At > 1.0)
				{
					Test.AddError(TEXT("The rival never put the sliotar on the bas."));
					return true;
				}
				break;
			case 4:
			{
				// A fresh possession (no AI decision pending) and a strike: the toss window.
				Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), Rival->GetActorLocation()));
				Ball.GiveTo(*Rival);
				const bool bQueued = Rival->TryAIShot(FVector(-1.0, 0.0, 0.0), .6f, false);
				Test.TestTrue(TEXT("The rival can wind up to strike"), bQueued);
				At = Now;
				Step = bQueued ? 5 : 6;
				if (!bQueued)
				{
					return true;
				}
				break;
			}
			case 5:
				if (Rival->GetTackleBallState() == EHurlTackleBallState::StrikeToss)
				{
					Human->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), Rival->GetActorLocation() + FVector(150.0, 0.0, 0.0)));
					const EHurlTackleKind Behind = Preview(TEXT("strike toss, from behind"));
					Human->ResetAt(FTransform(FRotator(0.0, 0.0, 0.0), Rival->GetActorLocation() + FVector(-150.0, 0.0, 0.0)));
					const EHurlTackleKind Front = Preview(TEXT("strike toss, in front"));
					Test.TestEqual(TEXT("Winding up to strike, from behind: the icon shows the hook"), Behind, EHurlTackleKind::Hook);
					Test.TestEqual(TEXT("Winding up to strike, in front: the icon shows the block"), Front, EHurlTackleKind::Block);
					return true;
				}
				if (Now - At > 1.0)
				{
					Test.AddError(TEXT("The rival never wound up to strike."));
					return true;
				}
				break;
			default:
				break;
			}
			return false;
#endif
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		int32 Step = 0;
		double At = 0.0;
	};

	AHurlingPracticeController* PrepareIconWorld(FAutomationTestBase& Test)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld() && World->HasBegunPlay())
			{
				auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
				auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
				if (Mode && Controller && Mode->GetSliotar())
				{
					Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
					Mode->SetDrill(*Controller, EPracticeDrill::Match);
					return Controller;
				}
			}
		}
		Test.AddError(TEXT("Run this tackling test in the game's standalone client."));
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_ContextIcon, "HurlingGame.PT.Tackle.ContextIcon",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_ContextIcon::RunTest(const FString&)
{
	if (auto* PC = HurlTacklePTModel::PrepareIconWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlTacklePTModel::FCheckContextIcon(*this, *PC));
		return true;
	}
	return false;
}

#endif
