#include "HurlPlaytestSim.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPlaytestSimOptionsTest, "HurlingGame.PT.Sim.Options",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlPlaytestSimOptionsTest::RunTest(const FString&)
{
	using namespace HurlPlaytest;
	FRunOptions Options;
	TestTrue(TEXT("Accept decimal match duration"), FRunOptions::Parse({TEXT("20"), TEXT(".5"), TEXT("42")}, Options));
	TestEqual(TEXT("Parse duration without converting to whole minutes"), Options.Minutes, .5);
	TestFalse(TEXT("Reject a match count that would overflow the seed sequence"),
		FRunOptions::Parse({TEXT("20"), TEXT("10"), TEXT("2147483647")}, Options));
	TestFalse(TEXT("Reject invalid duration"), FRunOptions::Parse({TEXT("1"), TEXT("not-a-number"), TEXT("42")}, Options));
	TestFalse(TEXT("Reject a numeric prefix followed by junk"), FRunOptions::Parse({TEXT("1"), TEXT("10"), TEXT("42x")}, Options));
	TestFalse(TEXT("Reject zero matches"), FRunOptions::Parse({TEXT("0"), TEXT("10"), TEXT("42")}, Options));
	TestEqual(TEXT("Same seed reproduces the throw-in"), ThrowInForSeed(42), ThrowInForSeed(42));
	TestFalse(TEXT("A different seed changes the opening state"), ThrowInForSeed(42).Equals(ThrowInForSeed(43)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPlaytestSimStatsTest, "HurlingGame.PT.Sim.MatchStats",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlPlaytestSimStatsTest::RunTest(const FString&)
{
	using namespace HurlPlaytest;
	FMatchStats Stats;
	Stats.Collect(3.0);
	Stats.Release(4.0);
	Stats.StartPass(FVector::ZeroVector, true);
	Stats.EndPass(FVector(2400.0, 3500.0, 900.0), true);
	Stats.Collect(8.0);
	Stats.AbandonPossession();
	Stats.Collect(9.0);
	Stats.Release(11.0);
	Stats.StartPass(FVector::ZeroVector, false);
	Stats.EndPass(FVector(0.0, 4000.0, 1000.0), true);
	Stats.EndPass(FVector(0.0, 5000.0, 0.0), false);

	Stats.StartShot(2100.0, true);
	Stats.EndShot(false, true);
	Stats.StartShot(4500.0, false);
	Stats.EndShot(true);
	Stats.EndShot(true);
	Stats.StartShot(6500.1, false);
	Stats.EndShot();

	TestEqual(TEXT("Exactly 40 m is not a long pass"), Stats.LongPasses, 1);
	TestEqual(TEXT("Only the same-side catch completes a pass"), Stats.Completed, 1);
	TestEqual(TEXT("Exactly 35 m is not a switch"), Stats.Switches[0], 0);
	TestEqual(TEXT("Switch credited to the releasing side, not intercepting side"), Stats.Switches[1], 1);
	TestEqual(TEXT("Unreleased possession does not enter the sample"), Stats.ReleaseTimes.Num(), 2);
	TestEqual(TEXT("Save credited to the goal-attempt cohort"), Stats.GoalAttemptSaves, 1);
	TestEqual(TEXT("45 m belongs to the 45-65 m band, with one score"), Stats.Scores[2], 1);
	TestEqual(TEXT("Over 65 m belongs to the longest band"), Stats.Shots[3], 1);

	TArray<FString> Columns;
	TArray<FString> Values;
	FString(FMatchStats::CsvHeader()).TrimEnd().ParseIntoArray(Columns, TEXT(","), false);
	Stats.CsvRow(1, 42, 10.0).TrimEnd().ParseIntoArray(Values, TEXT(","), false);
	if (TestEqual(TEXT("CSV has one value per declared column"), Values.Num(), Columns.Num()))
	{
		TestEqual(TEXT("CSV exports the median of the two releases"), Values[Columns.IndexOfByKey(TEXT("median_receive_release_s"))], FString(TEXT("1.500000")));
		TestEqual(TEXT("CSV exports per-match pass rate"), Values[Columns.IndexOfByKey(TEXT("passes_per_min"))], FString(TEXT("0.200000")));
	}
	return true;
}

#endif
