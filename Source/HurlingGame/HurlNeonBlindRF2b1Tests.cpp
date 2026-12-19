#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF2b PR 1: FHurlLaunchOptions::Parse
// Written strictly from rf2b-spec.md (v2) §3.1, §8.1.
// =============================================================================

#include "Engine/World.h"
#include "HurlBeAProTuning.h"
#include "HurlLaunchOptions.h"
#include "HurlingGameState.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPracticeMode.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF2b1
{
	class FScratchWorldGuard final
	{
	public:
		explicit FScratchWorldGuard(const TCHAR* Name)
		{
			World = UWorld::CreateWorld(EWorldType::Game, false, FName(Name));
		}

		~FScratchWorldGuard()
		{
			if (World)
			{
				World->DestroyWorld(false);
				World = nullptr;
			}
		}

		UWorld* Get() const { return World; }

	private:
		UWorld* World = nullptr;
	};

	bool RunInitGameDifferential(FAutomationTestBase& Test, const FString& Label, const FString& MapName,
		const FString& Options, const FHurlLaunchOptions& Parsed)
	{
		FScratchWorldGuard Scratch(*FString::Printf(TEXT("RF2b1_%s"), *Label));
		UWorld* World = Scratch.Get();
		if (!Test.TestNotNull(*(Label + TEXT(" ScratchWorld")), World))
		{
			return false;
		}
		AHurlingPracticeMode* Mode = World->SpawnActor<AHurlingPracticeMode>();
		AHurlingGameState* GS = World->SpawnActor<AHurlingGameState>();
		if (!Test.TestNotNull(*(Label + TEXT(" Mode")), Mode)
			|| !Test.TestNotNull(*(Label + TEXT(" GameState")), GS))
		{
			return false;
		}

		FString Error;
		Mode->InitGame(MapName, Options, Error);
		Mode->GameState = GS;
		World->SetGameState(GS);
		Mode->InitGameState();

		Test.TestEqual(*(Label + TEXT(" Diff Activity")), GS->GetActivity(), Parsed.Drill);
		Test.TestEqual(*(Label + TEXT(" Diff HalfLength")), GS->GetMatchHalfLength(), Parsed.HalfLength);
		Test.TestEqual(*(Label + TEXT(" Diff Difficulty")), GS->GetMatchOptions().Difficulty, Parsed.Options.Difficulty);
		Test.TestEqual(*(Label + TEXT(" Diff bBeAPro")), GS->GetMatchOptions().bBeAPro, Parsed.Options.bBeAPro);
		Test.TestEqual(*(Label + TEXT(" Diff ProShirt")), GS->GetMatchOptions().ProShirt, Parsed.Options.ProShirt);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF2b1_LaunchOptions,
	"HurlingGame.RF.NeonBlind.RF2b.PR1.LaunchOptions",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF2b1_LaunchOptions::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF2b1;

	const UHurlBeAProTuning& ProTuning = UHurlBeAProTuning::GetDefault();
	const int32 DefaultShirt = ProTuning.DefaultShirtNumber;
	const int32 TagParsed = UHurlBeAProTuning::ParseShirtToken(TEXT("cf"));
	const int32 ExpectedTagShirt = ProTuning.IsSelectableShirt(TagParsed) ? TagParsed : DefaultShirt;

	struct FGoldenRow
	{
		const TCHAR* Name;
		const TCHAR* MapName;
		const TCHAR* Options;
		EPracticeDrill Drill;
		float HalfLength;
		HurlingMatch::EDifficulty Difficulty;
		bool bBeAPro;
		int32 ProShirt;
		bool bTestPitch;
	};

	const FGoldenRow Golden[] = {
		{TEXT("TestPitch_QuickMatch"), TEXT("TestPitch"), TEXT("?QuickMatch"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, true},
		{TEXT("TestPitch_Bare"), TEXT("TestPitch"), TEXT(""),
			EPracticeDrill::Solo, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, true},
		{TEXT("Ashfield_Bare"), TEXT("AshfieldPark"), TEXT(""),
			EPracticeDrill::Setup, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, false},
		{TEXT("SoloWinsOverQuickMatch"), TEXT("TestPitch"), TEXT("?SoloPractice?QuickMatch"),
			EPracticeDrill::Solo, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, true},
		{TEXT("FirstTouchWinsOverQuickMatch"), TEXT("TestPitch"), TEXT("?FirstTouch?QuickMatch"),
			EPracticeDrill::FirstTouch, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, true},
		{TEXT("HalfSeconds60"), TEXT("AshfieldPark"), TEXT("?HalfSeconds=60"),
			EPracticeDrill::Match, 60.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, false},
		{TEXT("HalfSecondsClampLow"), TEXT("AshfieldPark"), TEXT("?HalfSeconds=5"),
			EPracticeDrill::Match, 15.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, false},
		{TEXT("HalfSecondsClampHigh"), TEXT("AshfieldPark"), TEXT("?HalfSeconds=9999"),
			EPracticeDrill::Match, 2100.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, false},
		{TEXT("Diff_Amateur"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=Amateur"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Amateur, false, DefaultShirt, true},
		{TEXT("Diff_club"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=club"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, true},
		{TEXT("Diff_InterCounty"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=InterCounty"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::InterCounty, false, DefaultShirt, true},
		{TEXT("Diff_inter_county"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=inter-county"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::InterCounty, false, DefaultShirt, true},
		{TEXT("Diff_AllStar"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=AllStar"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::AllStar, false, DefaultShirt, true},
		{TEXT("Diff_all_star"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=all-star"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::AllStar, false, DefaultShirt, true},
		{TEXT("Diff_Unknown"), TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=NotARealTier"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, false, DefaultShirt, true},
		{TEXT("BeAPro_Default"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, DefaultShirt, true},
		{TEXT("BeAPro_Shirt7"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro=7"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, 7, true},
		{TEXT("BeAPro_PosTagCF"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro=cf"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, ExpectedTagShirt, true},
		{TEXT("BeAPro_Keeper1Fallback"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro=1"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, DefaultShirt, true},
		{TEXT("BeAPro_OutOfRange99Fallback"), TEXT("TestPitch"), TEXT("?QuickMatch?BeAPro=99"),
			EPracticeDrill::Match, 180.f, HurlingMatch::EDifficulty::Club, true, DefaultShirt, true},
	};

	for (const FGoldenRow& Row : Golden)
	{
		const FString Prefix(Row.Name);
		const FHurlLaunchOptions Parsed = FHurlLaunchOptions::Parse(Row.MapName, Row.Options);
		TestEqual(*(Prefix + TEXT(" Drill")), Parsed.Drill, Row.Drill);
		TestEqual(*(Prefix + TEXT(" HalfLength")), Parsed.HalfLength, Row.HalfLength);
		TestEqual(*(Prefix + TEXT(" Difficulty")), Parsed.Options.Difficulty, Row.Difficulty);
		TestEqual(*(Prefix + TEXT(" bBeAPro")), Parsed.Options.bBeAPro, Row.bBeAPro);
		TestEqual(*(Prefix + TEXT(" ProShirt")), Parsed.Options.ProShirt, Row.ProShirt);
		TestEqual(*(Prefix + TEXT(" bTestPitch")), Parsed.bTestPitch, Row.bTestPitch);

		RunInitGameDifferential(*this, Prefix, Row.MapName, Row.Options, Parsed);
	}

	// Odd inputs: differential against InitGame -> InitGameState only.
	struct FOddRow
	{
		const TCHAR* Name;
		const TCHAR* MapName;
		const TCHAR* Options;
	};
	const FOddRow OddRows[] = {
		{TEXT("Odd_HalfSecondsAlpha"), TEXT("AshfieldPark"), TEXT("?HalfSeconds=abc")},
		{TEXT("Odd_HalfSecondsEmpty"), TEXT("AshfieldPark"), TEXT("?HalfSeconds")},
		{TEXT("Odd_LowerQuickMatch"), TEXT("AshfieldPark"), TEXT("?quickmatch")},
		{TEXT("Odd_EmptyMap"), TEXT(""), TEXT("")},
		{TEXT("Odd_TrailingQuestion"), TEXT("TestPitch"), TEXT("?QuickMatch?")},
	};
	for (const FOddRow& Row : OddRows)
	{
		const FHurlLaunchOptions Parsed = FHurlLaunchOptions::Parse(Row.MapName, Row.Options);
		RunInitGameDifferential(*this, Row.Name, Row.MapName, Row.Options, Parsed);
	}

	// Purity: repeat call equality and zero RNG draws on a live mode instance.
	{
		FScratchWorldGuard Scratch(TEXT("RF2b1_Purity"));
		UWorld* World = Scratch.Get();
		if (TestNotNull(TEXT("Purity ScratchWorld"), World))
		{
			AHurlingPracticeMode* Mode = World->SpawnActor<AHurlingPracticeMode>();
			if (TestNotNull(TEXT("Purity Mode"), Mode))
			{
				Mode->SeedMatchAIRng(987654);
				const int32 SeedBefore = Mode->GetMatchAIRng().GetCurrentSeed();
				const FHurlLaunchOptions First = FHurlLaunchOptions::Parse(TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=AllStar?BeAPro=11?HalfSeconds=90"));
				const FHurlLaunchOptions Second = FHurlLaunchOptions::Parse(TEXT("TestPitch"), TEXT("?QuickMatch?Difficulty=AllStar?BeAPro=11?HalfSeconds=90"));
				const int32 SeedAfter = Mode->GetMatchAIRng().GetCurrentSeed();

				TestEqual(TEXT("Purity repeat Drill"), First.Drill, Second.Drill);
				TestEqual(TEXT("Purity repeat HalfLength"), First.HalfLength, Second.HalfLength);
				TestEqual(TEXT("Purity repeat Difficulty"), First.Options.Difficulty, Second.Options.Difficulty);
				TestEqual(TEXT("Purity repeat bBeAPro"), First.Options.bBeAPro, Second.Options.bBeAPro);
				TestEqual(TEXT("Purity repeat ProShirt"), First.Options.ProShirt, Second.Options.ProShirt);
				TestEqual(TEXT("Purity repeat bTestPitch"), First.bTestPitch, Second.bTestPitch);
				TestEqual(TEXT("Purity does not touch MatchAIRng"), SeedAfter, SeedBefore);
			}
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
