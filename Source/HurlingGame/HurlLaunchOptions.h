#pragma once

#include "CoreMinimal.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"

/** What InitGame reads from the map name and URL. Pure: no world, no RNG, no spawns. */
struct FHurlLaunchOptions
{
	EPracticeDrill Drill = EPracticeDrill::Match;
	HurlingMatch::FOptions Options;
	float HalfLength = HurlingMatch::HalfSeconds;
	bool bTestPitch = false;

	/** The activity, half length, difficulty and Be a Pro shirt from the URL. Reads UHurlBeAProTuning::GetDefault(). */
	static FHurlLaunchOptions Parse(const FString& MapName, const FString& Options);
};
