#include "HurlBeAProTuning.h"

#include "HurlingGame.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Engine.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* BeAProTuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlBeAProTuning");
	constexpr const TCHAR* BeAProTuningObj = TEXT("/Game/Ashfield/Data/DA_HurlBeAProTuning.DA_HurlBeAProTuning");

	struct FHurlProPosition
	{
		const TCHAR* Name;
		const TCHAR* Tag;
		EHurlProLine Line;
	};

	// Shirt 1-15 in the standard hurling numbering.
	const FHurlProPosition ProPositions[] = {
		{TEXT("Goalkeeper"), TEXT("GK"), EHurlProLine::Keeper},
		{TEXT("Right corner-back"), TEXT("RCB"), EHurlProLine::FullBack},
		{TEXT("Full-back"), TEXT("FB"), EHurlProLine::FullBack},
		{TEXT("Left corner-back"), TEXT("LCB"), EHurlProLine::FullBack},
		{TEXT("Right wing-back"), TEXT("RWB"), EHurlProLine::HalfBack},
		{TEXT("Centre-back"), TEXT("CB"), EHurlProLine::HalfBack},
		{TEXT("Left wing-back"), TEXT("LWB"), EHurlProLine::HalfBack},
		{TEXT("Midfield"), TEXT("MF"), EHurlProLine::Midfield},
		{TEXT("Midfield"), TEXT("MF2"), EHurlProLine::Midfield},
		{TEXT("Right wing-forward"), TEXT("RWF"), EHurlProLine::HalfForward},
		{TEXT("Centre-forward"), TEXT("CF"), EHurlProLine::HalfForward},
		{TEXT("Left wing-forward"), TEXT("LWF"), EHurlProLine::HalfForward},
		{TEXT("Right corner-forward"), TEXT("RCF"), EHurlProLine::FullForward},
		{TEXT("Full-forward"), TEXT("FF"), EHurlProLine::FullForward},
		{TEXT("Left corner-forward"), TEXT("LCF"), EHurlProLine::FullForward},
	};

	const FHurlProPosition& PositionFor(int32 ShirtNumber)
	{
		return ProPositions[FMath::Clamp(ShirtNumber, 1, static_cast<int32>(UE_ARRAY_COUNT(ProPositions))) - 1];
	}
}

const UHurlBeAProTuning& UHurlBeAProTuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlBeAProTuning> CachedAsset;
	if (const UHurlBeAProTuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(BeAProTuningPkg))
	{
		if (const UHurlBeAProTuning* Loaded = LoadObject<UHurlBeAProTuning>(
			nullptr, BeAProTuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlBeAProTuning>();
}

#if WITH_EDITOR
bool UHurlBeAProTuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(BeAProTuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UHurlBeAProTuning* Asset = FindObject<UHurlBeAProTuning>(Pkg, TEXT("DA_HurlBeAProTuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlBeAProTuning>(Pkg, TEXT("DA_HurlBeAProTuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UHurlBeAProTuning* CDO = ::GetDefault<UHurlBeAProTuning>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UHurlBeAProTuning*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(BeAProTuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlBeAProTuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif

EHurlProLine UHurlBeAProTuning::GetLine(int32 ShirtNumber)
{
	return PositionFor(ShirtNumber).Line;
}

const TCHAR* UHurlBeAProTuning::GetPositionName(int32 ShirtNumber)
{
	return PositionFor(ShirtNumber).Name;
}

const TCHAR* UHurlBeAProTuning::GetPositionTag(int32 ShirtNumber)
{
	return ShirtNumber == 9 ? TEXT("MF") : PositionFor(ShirtNumber).Tag;
}

int32 UHurlBeAProTuning::ParseShirtToken(const FString& Token)
{
	const FString Clean = Token.TrimStartAndEnd();
	if (Clean.IsNumeric())
	{
		const int32 Number = FCString::Atoi(*Clean);
		return Number >= 1 && Number <= static_cast<int32>(UE_ARRAY_COUNT(ProPositions)) ? Number : INDEX_NONE;
	}
	const FString Squashed = Clean.Replace(TEXT("-"), TEXT("")).Replace(TEXT(" "), TEXT(""));
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(ProPositions); ++Index)
	{
		const FString Name = FString(ProPositions[Index].Name).Replace(TEXT("-"), TEXT("")).Replace(TEXT(" "), TEXT(""));
		if (Squashed.Equals(ProPositions[Index].Tag, ESearchCase::IgnoreCase) || Squashed.Equals(Name, ESearchCase::IgnoreCase))
		{
			return Index + 1;
		}
	}
	return INDEX_NONE;
}

float UHurlBeAProTuning::GetRoleLeashCm(int32 ShirtNumber) const
{
	switch (GetLine(ShirtNumber))
	{
	case EHurlProLine::FullBack: return FullBackLeashCm;
	case EHurlProLine::HalfBack: return HalfBackLeashCm;
	case EHurlProLine::Midfield: return MidfieldLeashCm;
	case EHurlProLine::HalfForward: return HalfForwardLeashCm;
	case EHurlProLine::FullForward: return FullForwardLeashCm;
	default: return FullBackLeashCm;
	}
}

FHurlProRatingBreakdown UHurlBeAProTuning::ComputeRatingBreakdown(const FHurlProStats& Stats) const
{
	FHurlProRatingBreakdown Out;
	Out.Base = RatingBase;
	Out.Touches = FMath::Min(static_cast<float>(Stats.Touches) * TouchWeight, TouchCreditMax);
	Out.Passing = static_cast<float>(Stats.PassesCompleted) * PassCompletedWeight - static_cast<float>(Stats.PassesLost) * PassLostPenalty
		+ static_cast<float>(Stats.CallsAnswered) * CallAnsweredWeight;
	Out.Scoring = static_cast<float>(Stats.Shots) * ShotWeight + static_cast<float>(Stats.Points) * PointWeight
		+ static_cast<float>(Stats.Goals) * GoalWeight;
	Out.Defending = static_cast<float>(Stats.TacklesWon) * TackleWonWeight
		- static_cast<float>(FMath::Max(0, Stats.TacklesAttempted - Stats.TacklesWon)) * TackleMissPenalty;
	Out.Discipline = -static_cast<float>(Stats.FoulsConceded) * FoulPenalty - static_cast<float>(Stats.Dispossessed) * DispossessedPenalty;
	const float PositionRamp = FMath::Clamp(Stats.OffBallSec / FMath::Max(PositioningRampSec, 1.f), 0.f, 1.f);
	Out.Positioning = (Stats.InPositionFraction() - PositioningNeutralShare) * PositioningWeight * PositionRamp;
	const float Minutes = Stats.PlayedSec / 60.f;
	const float Expected = ExpectedActionsPerMinute * Minutes;
	if (Expected > UE_SMALL_NUMBER)
	{
		const float Actions = static_cast<float>(Stats.Touches + Stats.PassesAttempted + Stats.Shots + Stats.TacklesAttempted);
		const float Shortfall = FMath::Clamp(1.f - Actions / Expected, 0.f, 1.f);
		const float InvolvementRamp = FMath::Clamp(Stats.PlayedSec / FMath::Max(InvolvementRampSec, 1.f), 0.f, 1.f);
		Out.Involvement = -LowInvolvementPenalty * Shortfall * InvolvementRamp;
	}
	Out.Rating = FMath::Clamp(Out.Base + Out.Touches + Out.Passing + Out.Scoring + Out.Defending + Out.Discipline
		+ Out.Positioning + Out.Involvement, RatingMin, RatingMax);
	return Out;
}
