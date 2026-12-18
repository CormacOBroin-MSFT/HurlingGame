#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlHandlingTuning.generated.h"

/** How the current carrier came to have the sliotar; decides how many hurley-to-hand returns are legal. */
UENUM(BlueprintType)
enum class EHurlPossessionStart : uint8
{
	Caught,
	LiftedFromGround
};

/**
 * GAA handling ruleset. Kept as data so temporary or competition-specific rules can be toggled without code changes.
 * Default: a caught ball may be taken into the hand from the hurley once more; a lifted ball twice.
 */
USTRUCT(BlueprintType)
struct HURLINGGAME_API FHurlHandlingRules
{
	GENERATED_BODY()

	/** Total hand takes allowed in one possession, counting the initial catch (GAA: 2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rules", meta = (ClampMin = "1", ClampMax = "6"))
	int32 MaxHandTakes = 2;

	/** When true, a ground lift into the hand spends a hand take like a catch does. Off by default (lenient lift). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rules")
	bool bLiftCountsAsHandTake = false;

	/** Temporary-rule toggle: when false, match passes are always struck with the hurley (no hand passes). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rules")
	bool bAllowHandPass = true;

	/** Legal hurley-to-hand returns for a possession that started this way. */
	int32 AllowedHandReturns(EHurlPossessionStart Start) const
	{
		const bool bStartSpendsTake = Start == EHurlPossessionStart::Caught || bLiftCountsAsHandTake;
		return FMath::Max(0, MaxHandTakes - (bStartSpendsTake ? 1 : 0));
	}
};

/**
 * Phase 3 handling & strike-from-the-solo tuning (HurlingGame Playtest Fixes Plan).
 * Units: seconds, centimetres (mesh-local for the pop-up apex), normalized fractions.
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UHurlHandlingTuning : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Returns /Game/Ashfield/Data/DA_HurlHandlingTuning if present, else the CDO with verified defaults. */
	static const UHurlHandlingTuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Handling")
	static bool SaveDefaultAsset();
#endif

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rules")
	FHurlHandlingRules Rules;

	/** Target time from the strike input to bas contact for a pop-up strike off the hurley (seconds; spec 0.35-0.5 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SoloStrike", meta = (ClampMin = "0.35", ClampMax = "0.50"))
	float SoloStrikeContactSec = 0.42f;

	/** Minimum pop-up flight before the strike clip starts, so the tap is always visible (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SoloStrike", meta = (ClampMin = "0.05", ClampMax = "0.30"))
	float SoloPopUpMinLeadSec = 0.15f;

	/** Apex of the pop-up, mesh-local height above the feet (about chest height; cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SoloStrike", meta = (ClampMin = "100.0", ClampMax = "180.0"))
	float SoloPopUpApexHeightCm = 135.f;

	/** Extra aim/power error sigma for a strike or pass off the solo at skill 0 (fraction; spec +20-30%). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SoloStrike", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float SoloStrikeErrorPenaltyMax = 0.30f;

	/** Extra aim/power error sigma for a strike or pass off the solo at skill 1 (fraction). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SoloStrike", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float SoloStrikeErrorPenaltyMin = 0.20f;

	/** Rate multiplier for the flick from the bas back into the hand when a return is still legal. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Solo", meta = (ClampMin = "1.0", ClampMax = "3.0"))
	float SoloReturnFlickRate = 1.65f;

	/** An AI out of hand returns keeps soloing into open space for at most this long before playing it off the hurley (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.5", ClampMax = "8.0"))
	float AILockedSoloMaxSec = 3.0f;

	/** Controller rumble when the human uses their last legal hand return (0-1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float LastReturnRumbleIntensity = 0.55f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.05", ClampMax = "1.0"))
	float LastReturnRumbleDurationSec = 0.22f;

	/** Error-sigma multiplier for a strike off the solo: 1 + penalty, lerped from Max (skill 0) to Min (skill 1). */
	float ComputeSoloStrikeErrorScale(float SkillFactor) const
	{
		return 1.f + FMath::Lerp(SoloStrikeErrorPenaltyMax, SoloStrikeErrorPenaltyMin, FMath::Clamp(SkillFactor, 0.f, 1.f));
	}
};
