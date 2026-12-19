#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerState.h"
#include "HurlBeAProTuning.h"
#include "HurlingGameTypes.h"
#include "HurlingPlayerState.generated.h"

/** The Be a Pro ledger the match keeps for one human: his stats, his live call and his off-ball position indicator. */
struct FHurlProState
{
	FHurlProStats Stats;
	FHurlProCall Call;
	FHurlProIndicator Indicator;
};

/**
 * One human's match identity: his side, the shirt he controls and his Be a Pro ledger. AI hurlers have no controller and so
 * no player state; their shirt, club and side stay on AHurlingPlayer. The mode (authority) writes the pro ledger.
 */
UCLASS()
class AHurlingPlayerState final : public APlayerState
{
	GENERATED_BODY()

public:
	/** The human always plays the home side today. */
	bool IsHomeSide() const { return bHomeSide; }
	/** The shirt of the hurler he controls (INDEX_NONE while he controls none, e.g. as the sim spectator). */
	int32 GetControlledShirt() const { return ControlledShirt; }
	void SetControlledShirt(int32 ShirtNumber) { ControlledShirt = ShirtNumber; }

	const FHurlProStats& GetProStats() const { return Pro.Stats; }
	const FHurlProCall& GetProCall() const { return Pro.Call; }
	const FHurlProIndicator& GetProIndicator() const { return Pro.Indicator; }
	float GetProRating() const { return UHurlBeAProTuning::GetDefault().ComputeRating(Pro.Stats); }

private:
	friend class AHurlingPracticeMode;

	bool bHomeSide = true;
	int32 ControlledShirt = INDEX_NONE;
	FHurlProState Pro;
};
