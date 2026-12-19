#include "HurlLaunchOptions.h"

#include "HurlBeAProTuning.h"
#include "Kismet/GameplayStatics.h"

FHurlLaunchOptions FHurlLaunchOptions::Parse(const FString& MapName, const FString& Options)
{
	FHurlLaunchOptions PendingLaunch;
	const bool bIsTestPitch = MapName.Contains(TEXT("TestPitch"));
	PendingLaunch.bTestPitch = bIsTestPitch;
	PendingLaunch.Drill = UGameplayStatics::HasOption(Options, TEXT("SoloPractice")) ? EPracticeDrill::Solo
		: UGameplayStatics::HasOption(Options, TEXT("FirstTouch")) ? EPracticeDrill::FirstTouch
		: UGameplayStatics::HasOption(Options, TEXT("QuickMatch")) || UGameplayStatics::HasOption(Options, TEXT("HalfSeconds"))
			? EPracticeDrill::Match : bIsTestPitch ? EPracticeDrill::Solo : EPracticeDrill::Setup;
	PendingLaunch.HalfLength = FMath::Clamp(UGameplayStatics::GetIntOption(Options, TEXT("HalfSeconds"),
		static_cast<int32>(HurlingMatch::HalfSeconds)), 15, 2100);
	const FString DiffOpt = UGameplayStatics::ParseOption(Options, TEXT("Difficulty"));
	if (DiffOpt.Equals(TEXT("Amateur"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::Amateur;
	}
	else if (DiffOpt.Equals(TEXT("Club"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::Club;
	}
	else if (DiffOpt.Equals(TEXT("InterCounty"), ESearchCase::IgnoreCase) || DiffOpt.Equals(TEXT("Inter-county"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::InterCounty;
	}
	else if (DiffOpt.Equals(TEXT("AllStar"), ESearchCase::IgnoreCase) || DiffOpt.Equals(TEXT("All-Star"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::AllStar;
	}
	// Phase 7: ?BeAPro[=shirt or position tag] starts the match as one fixed hurler.
	const UHurlBeAProTuning& ProTuning = UHurlBeAProTuning::GetDefault();
	PendingLaunch.Options.ProShirt = ProTuning.DefaultShirtNumber;
	if (UGameplayStatics::HasOption(Options, TEXT("BeAPro")))
	{
		const int32 ProShirt = UHurlBeAProTuning::ParseShirtToken(UGameplayStatics::ParseOption(Options, TEXT("BeAPro")));
		PendingLaunch.Options.bBeAPro = true;
		PendingLaunch.Options.ProShirt = ProTuning.IsSelectableShirt(ProShirt) ? ProShirt : ProTuning.DefaultShirtNumber;
	}
	return PendingLaunch;
}
