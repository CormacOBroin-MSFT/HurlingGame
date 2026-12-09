#include "HurlArchetypeAnimProfile.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HurlingGame.h"
#include "HurlingMatch.h"
#include "HurlingVenue.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* ArchetypeProfilePkg = TEXT("/Game/Ashfield/Data/DA_HurlArchetypeAnimProfile");
	constexpr const TCHAR* ArchetypeProfileObj = TEXT("/Game/Ashfield/Data/DA_HurlArchetypeAnimProfile.DA_HurlArchetypeAnimProfile");

	const TArray<FHurlArchetypeAnimData>& BuiltInArchetypes()
	{
		static const TArray<FHurlArchetypeAnimData> Profiles = []()
		{
			TArray<FHurlArchetypeAnimData> List;
			List.SetNum(UHurlArchetypeAnimProfile::ArchetypeCount);

			// 0: Controlled (Classic Midfielder) - medium height (1.00), athletic (width 1.00), hurley 86 cm
			{
				FHurlArchetypeAnimData& P = List[0];
				P.ArchetypeIndex = 0;
				P.ArchetypeName = TEXT("Controlled");
				P.RoleLabel = TEXT("Classic Midfielder");
				P.BodyBuild = EHurlBodyBuildType::MediumAthletic;
				P.MetaHumanBodyTag = TEXT("m_med_nrw");
				P.HeightScale = 1.00f;
				P.WidthScale = 1.00f;
				P.DefaultHurleyLengthCm = 86.f;
				P.StrideLengthBias = 1.00f;
				P.SpineLeanOffsetDeg = 0.0f;
				P.ShoulderSwayScale = 1.00f;
				P.ArmSwingScale = 1.00f;
				P.PelvisCrouchOffsetCm = 0.0f;
			}

			// 1: Powerhouse (Stocky Full-Back) - medium height (1.01), heavier/broad (width 1.08), hurley 88 cm
			{
				FHurlArchetypeAnimData& P = List[1];
				P.ArchetypeIndex = 1;
				P.ArchetypeName = TEXT("Powerhouse");
				P.RoleLabel = TEXT("Stocky Full-Back");
				P.BodyBuild = EHurlBodyBuildType::MediumHeavy;
				P.MetaHumanBodyTag = TEXT("m_med_ovw");
				P.HeightScale = 1.01f;
				P.WidthScale = 1.08f;
				P.DefaultHurleyLengthCm = 88.f;
				P.StrideLengthBias = 0.98f;
				P.SpineLeanOffsetDeg = 1.5f;
				P.ShoulderSwayScale = 1.08f;
				P.ArmSwingScale = 0.96f;
				P.PelvisCrouchOffsetCm = -1.5f;
			}

			// 2: Explosive (Lean Corner-Forward) - shorter (0.96), lean (width 0.94), hurley 82 cm
			{
				FHurlArchetypeAnimData& P = List[2];
				P.ArchetypeIndex = 2;
				P.ArchetypeName = TEXT("Explosive");
				P.RoleLabel = TEXT("Lean Corner-Forward");
				P.BodyBuild = EHurlBodyBuildType::ShortLean;
				P.MetaHumanBodyTag = TEXT("m_srt_unw");
				P.HeightScale = 0.96f;
				P.WidthScale = 0.94f;
				P.DefaultHurleyLengthCm = 82.f;
				P.StrideLengthBias = 0.95f;
				P.SpineLeanOffsetDeg = 2.6f;
				P.ShoulderSwayScale = 0.94f;
				P.ArmSwingScale = 1.09f;
				P.PelvisCrouchOffsetCm = -3.0f;
			}

			// 3: Lengthy (Tall Half-Back) - tall (1.05), lean (width 0.96), hurley 90 cm
			{
				FHurlArchetypeAnimData& P = List[3];
				P.ArchetypeIndex = 3;
				P.ArchetypeName = TEXT("Lengthy");
				P.RoleLabel = TEXT("Tall Half-Back");
				P.BodyBuild = EHurlBodyBuildType::TallLean;
				P.MetaHumanBodyTag = TEXT("m_tal_unw");
				P.HeightScale = 1.05f;
				P.WidthScale = 0.96f;
				P.DefaultHurleyLengthCm = 90.f;
				P.StrideLengthBias = 1.07f;
				P.SpineLeanOffsetDeg = -1.2f;
				P.ShoulderSwayScale = 0.96f;
				P.ArmSwingScale = 1.04f;
				P.PelvisCrouchOffsetCm = 1.0f;
			}

			// 4: Agile (Compact Wing-Forward) - shorter (0.97), athletic (width 0.98), hurley 83 cm
			{
				FHurlArchetypeAnimData& P = List[4];
				P.ArchetypeIndex = 4;
				P.ArchetypeName = TEXT("Agile");
				P.RoleLabel = TEXT("Compact Wing-Forward");
				P.BodyBuild = EHurlBodyBuildType::ShortAthletic;
				P.MetaHumanBodyTag = TEXT("m_srt_nrw");
				P.HeightScale = 0.97f;
				P.WidthScale = 0.98f;
				P.DefaultHurleyLengthCm = 83.f;
				P.StrideLengthBias = 0.96f;
				P.SpineLeanOffsetDeg = 2.0f;
				P.ShoulderSwayScale = 1.04f;
				P.ArmSwingScale = 1.06f;
				P.PelvisCrouchOffsetCm = -2.8f;
			}

			// 5: Anchored (Veteran Keeper/Centrefield) - tall (1.04), heavier (width 1.06), hurley 91 cm
			{
				FHurlArchetypeAnimData& P = List[5];
				P.ArchetypeIndex = 5;
				P.ArchetypeName = TEXT("Anchored");
				P.RoleLabel = TEXT("Veteran Keeper/Centrefield");
				P.BodyBuild = EHurlBodyBuildType::TallHeavy;
				P.MetaHumanBodyTag = TEXT("m_tal_ovw");
				P.HeightScale = 1.04f;
				P.WidthScale = 1.06f;
				P.DefaultHurleyLengthCm = 91.f;
				P.StrideLengthBias = 1.03f;
				P.SpineLeanOffsetDeg = -1.4f;
				P.ShoulderSwayScale = 1.06f;
				P.ArmSwingScale = 0.95f;
				P.PelvisCrouchOffsetCm = -0.8f;
			}

			return List;
		}();
		return Profiles;
	}

	uint32 HashRosterSeed(bool bHomeTeam, int32 ShirtNumber, int32 MatchClub)
	{
		uint32 H = static_cast<uint32>(FMath::Clamp(ShirtNumber, 1, 99)) * 2654435761u;
		H ^= bHomeTeam ? 0x9E3779B9u : 0x85EBCA6Bu;
		H ^= static_cast<uint32>(FMath::Max(MatchClub, 0) + 1) * 2246822519u;
		H ^= (H >> 16);
		H *= 0x7FEB352Du;
		H ^= (H >> 15);
		return H;
	}

	float HashUnit(uint32 Seed, uint32 Salt)
	{
		uint32 H = Seed ^ (Salt * 0x27D4EB2Du);
		H ^= (H >> 15);
		H *= 0x165667B1u;
		H ^= (H >> 16);
		return static_cast<float>(H & 0xFFFFu) / 65535.f;
	}

	int32 DefaultPositionArchetype(int32 ShirtNumber)
	{
		switch (FMath::Clamp(ShirtNumber, 1, 15))
		{
		case 1:  return 5; // Goalkeeper: Anchored
		case 2:  return 4; // Right Corner-Back: Agile
		case 3:  return 1; // Full-Back: Powerhouse
		case 4:  return 2; // Left Corner-Back: Explosive
		case 5:  return 3; // Right Half-Back: Lengthy
		case 6:  return 1; // Centre-Back: Powerhouse
		case 7:  return 3; // Left Half-Back: Lengthy
		case 8:  return 0; // Midfield: Controlled
		case 9:  return 5; // Midfield: Anchored
		case 10: return 4; // Right Half-Forward: Agile
		case 11: return 0; // Centre-Forward: Controlled
		case 12: return 4; // Left Half-Forward: Agile
		case 13: return 2; // Right Corner-Forward: Explosive
		case 14: return 1; // Full-Forward: Powerhouse
		case 15: return 2; // Left Corner-Forward: Explosive
		default: return 0;
		}
	}

	bool TryReadColorRgb(const FJsonObject& Obj, const TCHAR* Field, FLinearColor& OutColor)
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (Obj.TryGetArrayField(Field, Arr) && Arr->Num() >= 3)
		{
			double R = (*Arr)[0]->AsNumber();
			double G = (*Arr)[1]->AsNumber();
			double B = (*Arr)[2]->AsNumber();
			if (R > 1.5 || G > 1.5 || B > 1.5)
			{
				const FColor ByteColor(
					static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(R), 0, 255)),
					static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(G), 0, 255)),
					static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(B), 0, 255)));
				OutColor = FLinearColor::FromSRGBColor(ByteColor);
			}
			else
			{
				OutColor = FLinearColor(
					static_cast<float>(FMath::Clamp(R, 0.0, 2.0)),
					static_cast<float>(FMath::Clamp(G, 0.0, 2.0)),
					static_cast<float>(FMath::Clamp(B, 0.0, 2.0)),
					1.0f);
			}
			return true;
		}
		return false;
	}

	void ApplyEyePresetName(const FString& EyeName, float& OutU, float& OutV, float& OutBrightness)
	{
		if (EyeName.Contains(TEXT("blue"), ESearchCase::IgnoreCase))
		{
			OutU = 0.18f; OutV = 0.25f; OutBrightness = 1.08f;
		}
		else if (EyeName.Contains(TEXT("green"), ESearchCase::IgnoreCase))
		{
			OutU = 0.42f; OutV = 0.30f; OutBrightness = 1.02f;
		}
		else if (EyeName.Contains(TEXT("hazel"), ESearchCase::IgnoreCase))
		{
			OutU = 0.58f; OutV = 0.48f; OutBrightness = 0.96f;
		}
		else if (EyeName.Contains(TEXT("grey"), ESearchCase::IgnoreCase) || EyeName.Contains(TEXT("gray"), ESearchCase::IgnoreCase))
		{
			OutU = 0.26f; OutV = 0.62f; OutBrightness = 1.04f;
		}
		else if (EyeName.Contains(TEXT("brown"), ESearchCase::IgnoreCase) || EyeName.Contains(TEXT("dark"), ESearchCase::IgnoreCase))
		{
			OutU = 0.80f; OutV = 0.72f; OutBrightness = 0.86f;
		}
	}

	float ParseStubbleString(const FString& Label)
	{
		if (Label.Contains(TEXT("beard"), ESearchCase::IgnoreCase) || Label.Contains(TEXT("full"), ESearchCase::IgnoreCase))
		{
			return 0.90f;
		}
		if (Label.Contains(TEXT("heavy"), ESearchCase::IgnoreCase) || Label.Contains(TEXT("goatee"), ESearchCase::IgnoreCase))
		{
			return 0.68f;
		}
		if (Label.Contains(TEXT("medium"), ESearchCase::IgnoreCase) || Label.Contains(TEXT("short"), ESearchCase::IgnoreCase))
		{
			return 0.42f;
		}
		if (Label.Contains(TEXT("light"), ESearchCase::IgnoreCase) || Label.Contains(TEXT("stubble"), ESearchCase::IgnoreCase))
		{
			return 0.24f;
		}
		return 0.0f;
	}
}

UHurlArchetypeAnimProfile::UHurlArchetypeAnimProfile()
{
	Profiles = BuiltInArchetypes();
	if (Profiles.Num() > 0)
	{
		Data = Profiles[0];
	}
}

const UHurlArchetypeAnimProfile& UHurlArchetypeAnimProfile::GetDefault()
{
	static TWeakObjectPtr<const UHurlArchetypeAnimProfile> CachedAsset;
	if (const UHurlArchetypeAnimProfile* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(ArchetypeProfilePkg))
	{
		if (const UHurlArchetypeAnimProfile* Loaded = LoadObject<UHurlArchetypeAnimProfile>(
			nullptr, ArchetypeProfileObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlArchetypeAnimProfile>();
}

const FHurlArchetypeAnimData& UHurlArchetypeAnimProfile::GetDefaultProfile(int32 ArchetypeIndex)
{
	const TArray<FHurlArchetypeAnimData>& BuiltIns = BuiltInArchetypes();
	return BuiltIns[FMath::Clamp(ArchetypeIndex, 0, ArchetypeCount - 1)];
}

const FHurlArchetypeAnimData& UHurlArchetypeAnimProfile::GetDefaultProfile(EAthleteAccelerateStyle Style)
{
	return GetDefaultProfile(static_cast<int32>(Style));
}

int32 UHurlArchetypeAnimProfile::FindArchetypeIndexByName(const FString& StyleName)
{
	const TArray<FHurlArchetypeAnimData>& BuiltIns = BuiltInArchetypes();
	for (const FHurlArchetypeAnimData& Entry : BuiltIns)
	{
		if (StyleName.Equals(Entry.ArchetypeName.ToString(), ESearchCase::IgnoreCase))
		{
			return Entry.ArchetypeIndex;
		}
	}
	return INDEX_NONE;
}

const FHurlArchetypeAnimData& UHurlArchetypeAnimProfile::GetDefaultProfileByName(FName StyleName)
{
	const int32 Found = FindArchetypeIndexByName(StyleName.ToString());
	return GetDefaultProfile(Found != INDEX_NONE ? Found : 0);
}

float UHurlArchetypeAnimProfile::GetArchetypeStrideScale(int32 ArchetypeIndex)
{
	return FMath::Clamp(GetDefaultProfile(ArchetypeIndex).StrideLengthBias, 0.90f, 1.10f);
}

FName UHurlArchetypeAnimProfile::GetArchetypeChooserKey(int32 ArchetypeIndex)
{
	return GetDefaultProfile(ArchetypeIndex).ArchetypeName;
}

#if WITH_EDITOR
bool UHurlArchetypeAnimProfile::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(ArchetypeProfilePkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();

	UHurlArchetypeAnimProfile* Asset = FindObject<UHurlArchetypeAnimProfile>(Pkg, TEXT("DA_HurlArchetypeAnimProfile"));
	if (!Asset)
	{
		Asset = NewObject<UHurlArchetypeAnimProfile>(Pkg, TEXT("DA_HurlArchetypeAnimProfile"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}

	Asset->Profiles = BuiltInArchetypes();
	if (Asset->Profiles.Num() > 0)
	{
		Asset->Data = Asset->Profiles[0];
	}

	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(ArchetypeProfilePkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlArchetypeAnimProfile::SaveDefaultAsset -> %s (profiles=%d saved=%d)"),
		*Filename, Asset->Profiles.Num(), bSaved ? 1 : 0);
	return bSaved;
}
#endif

FHurlMetaHumanRoster& FHurlMetaHumanRoster::Get()
{
	static FHurlMetaHumanRoster Instance;
	return Instance;
}

int32 FHurlMetaHumanRoster::MakeRosterKey(bool bHomeTeam, int32 ShirtNumber)
{
	return (bHomeTeam ? 0 : 100) + FMath::Clamp(ShirtNumber, 1, 99);
}

FHurlMetaHumanPlayerProfile FHurlMetaHumanRoster::BuildDeterministicFallback(
	bool bHomeTeam,
	int32 ShirtNumber,
	int32 PreferredArchetypeIndex,
	int32 MatchClub)
{
	const int32 ClampedShirt = FMath::Clamp(ShirtNumber, 1, 99);
	const int32 ResolvedArchetype = (PreferredArchetypeIndex >= 0 && PreferredArchetypeIndex < UHurlArchetypeAnimProfile::ArchetypeCount)
		? PreferredArchetypeIndex
		: DefaultPositionArchetype(ClampedShirt);

	const FHurlArchetypeAnimData& Arch = UHurlArchetypeAnimProfile::GetDefaultProfile(ResolvedArchetype);
	const uint32 Seed = HashRosterSeed(bHomeTeam, ClampedShirt, MatchClub);

	FHurlMetaHumanPlayerProfile Out;
	Out.bHomeTeam = bHomeTeam;
	Out.ShirtNumber = ClampedShirt;
	Out.ArchetypeIndex = ResolvedArchetype;
	Out.DisplayName = HurlingMatch::PlayerName(MatchClub != INDEX_NONE ? MatchClub : (bHomeTeam ? 0 : 1), ClampedShirt);

	// Subtle per-player height/width variance around the archetype's canonical build.
	const float HeightJitter = (HashUnit(Seed, 1) - 0.5f) * 0.024f;
	const float WidthJitter = (HashUnit(Seed, 2) - 0.5f) * 0.024f;
	Out.HeightScale = FMath::Clamp(Arch.HeightScale + HeightJitter, 0.93f, 1.08f);
	Out.WidthScale = FMath::Clamp(Arch.WidthScale + WidthJitter, 0.91f, 1.11f);

	// Hurley length scaled subtly with height inside realistic 81..91 cm range.
	const float HurleyJitterCm = (HashUnit(Seed, 3) - 0.5f) * 2.0f;
	Out.HurleyLengthCm = FMath::Clamp(Arch.DefaultHurleyLengthCm + HurleyJitterCm, 81.f, 91.f);

	// Diverse fictional face skin brightness & subtle chromatic undertone across all 30 players.
	static const FLinearColor SkinPalettes[] = {
		FLinearColor(1.04f, 0.98f, 0.94f, 1.0f), // Fair Celtic rosy
		FLinearColor(1.00f, 0.99f, 0.96f, 1.0f), // Neutral fair
		FLinearColor(0.95f, 0.90f, 0.84f, 1.0f), // Sun-weathered warm
		FLinearColor(0.88f, 0.82f, 0.74f, 1.0f), // Olive / tanned
		FLinearColor(0.76f, 0.67f, 0.58f, 1.0f), // Medium-deep bronze
		FLinearColor(0.62f, 0.52f, 0.44f, 1.0f), // Deep rich tone
		FLinearColor(1.02f, 0.94f, 0.88f, 1.0f), // Ruddy outdoor
		FLinearColor(0.92f, 0.86f, 0.80f, 1.0f), // Warm beige
	};
	const int32 SkinIdx = static_cast<int32>((Seed >> 3) % UE_ARRAY_COUNT(SkinPalettes));
	const float BrightnessVar = FMath::Lerp(0.76f, 1.14f, HashUnit(Seed, 4));
	Out.SkinTint = SkinPalettes[SkinIdx];
	Out.SkinBrightness = FMath::Clamp(BrightnessVar * (0.65f + 0.35f * Out.SkinTint.R), 0.58f, 1.18f);
	static const float FallbackMelanin[] = { 0.10f, 0.15f, 0.24f, 0.42f, 0.62f, 0.78f, 0.26f, 0.34f };
	static const TCHAR* FallbackUndertone[] = {
		TEXT("cool_rosy"), TEXT("neutral"), TEXT("warm_fair"), TEXT("olive"),
		TEXT("bronze"), TEXT("deep_warm"), TEXT("ruddy_irish"), TEXT("warm_golden")
	};
	Out.Melanin = FallbackMelanin[SkinIdx % UE_ARRAY_COUNT(FallbackMelanin)];
	Out.Undertone = FallbackUndertone[SkinIdx % UE_ARRAY_COUNT(FallbackUndertone)];

	// Distinct eye colour coordinates (blue, green, hazel, grey, brown).
	static const FVector2D EyeCoords[] = {
		FVector2D(0.18f, 0.24f), // Blue
		FVector2D(0.24f, 0.58f), // Steel grey
		FVector2D(0.42f, 0.30f), // Green
		FVector2D(0.56f, 0.46f), // Hazel
		FVector2D(0.76f, 0.68f), // Light brown
		FVector2D(0.86f, 0.78f), // Dark brown
	};
	const int32 EyeIdx = static_cast<int32>((Seed >> 7) % UE_ARRAY_COUNT(EyeCoords));
	Out.IrisU = FMath::Clamp(EyeCoords[EyeIdx].X + (HashUnit(Seed, 5) - 0.5f) * 0.08f, 0.05f, 0.95f);
	Out.IrisV = FMath::Clamp(EyeCoords[EyeIdx].Y + (HashUnit(Seed, 6) - 0.5f) * 0.08f, 0.05f, 0.95f);
	Out.IrisBrightness = FMath::Lerp(0.85f, 1.12f, HashUnit(Seed, 7));

	// Age & stubble spread (veteran #1 / #6 / #9 bias slightly older).
	const float BaseAge = (ClampedShirt == 1 || ClampedShirt == 6 || ClampedShirt == 9) ? 0.55f : 0.20f;
	Out.AgeFactor = FMath::Clamp(BaseAge + HashUnit(Seed, 8) * 0.45f, 0.05f, 0.95f);
	Out.StubbleAmount = FMath::Clamp(HashUnit(Seed, 9) * (0.55f + 0.45f * Out.AgeFactor), 0.0f, 1.0f);

	return Out;
}

void FHurlMetaHumanRoster::EnsureLoaded()
{
	if (!bInitialized)
	{
		ReloadFromDisk();
	}
}

bool FHurlMetaHumanRoster::ReloadFromDisk()
{
	bInitialized = true;
	bLoadedFromJson = false;
	JsonProfiles.Reset();

	const TSharedPtr<FJsonObject> Root = HurlingVenue::ReadData(TEXT("metahuman_roster.json"));
	if (!Root.IsValid())
	{
		return false;
	}

	auto ParsePlayerList = [this](const TArray<TSharedPtr<FJsonValue>>& Entries, TOptional<bool> ForcedHomeTeam)
	{
		for (const TSharedPtr<FJsonValue>& Val : Entries)
		{
			const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
			if (!Val.IsValid() || !Val->TryGetObject(ObjPtr) || !ObjPtr || !(*ObjPtr).IsValid())
			{
				continue;
			}
			const FJsonObject& Obj = *(*ObjPtr);

			bool bHome = ForcedHomeTeam.Get(true);
			if (!ForcedHomeTeam.IsSet())
			{
				bool bHomeField = true;
				FString TeamStr;
				if (Obj.TryGetBoolField(TEXT("is_home"), bHomeField))
				{
					bHome = bHomeField;
				}
				else if (Obj.TryGetStringField(TEXT("team"), TeamStr) || Obj.TryGetStringField(TEXT("side"), TeamStr))
				{
					bHome = !TeamStr.Contains(TEXT("away"), ESearchCase::IgnoreCase)
						&& !TeamStr.Contains(TEXT("kilross"), ESearchCase::IgnoreCase)
						&& !TeamStr.Equals(TEXT("1"));
				}
			}

			int32 Shirt = 0;
			if (!Obj.TryGetNumberField(TEXT("shirt_number"), Shirt)
				&& !Obj.TryGetNumberField(TEXT("number"), Shirt)
				&& !Obj.TryGetNumberField(TEXT("jersey_number"), Shirt))
			{
				continue;
			}
			if (Shirt < 1 || Shirt > 99)
			{
				continue;
			}

			int32 ArchIdx = INDEX_NONE;
			FString ArchStr;
			if (Obj.TryGetNumberField(TEXT("archetype_index"), ArchIdx))
			{
				ArchIdx = FMath::Clamp(ArchIdx, 0, UHurlArchetypeAnimProfile::ArchetypeCount - 1);
			}
			else if (Obj.TryGetStringField(TEXT("archetype"), ArchStr) || Obj.TryGetStringField(TEXT("style"), ArchStr))
			{
				ArchIdx = UHurlArchetypeAnimProfile::FindArchetypeIndexByName(ArchStr);
			}

			FHurlMetaHumanPlayerProfile Profile = BuildDeterministicFallback(bHome, Shirt, ArchIdx, INDEX_NONE);

			FString NameStr;
			if (Obj.TryGetStringField(TEXT("name"), NameStr) || Obj.TryGetStringField(TEXT("display_name"), NameStr))
			{
				Profile.DisplayName = NameStr;
			}

			double Num = 0.0;
			if (Obj.TryGetNumberField(TEXT("height_scale"), Num))
			{
				Profile.HeightScale = FMath::Clamp(static_cast<float>(Num), 0.90f, 1.12f);
			}
			else if (Obj.TryGetNumberField(TEXT("height_cm"), Num) && Num > 140.0)
			{
				Profile.HeightScale = FMath::Clamp(static_cast<float>(Num / 182.0), 0.90f, 1.12f);
			}

			if (Obj.TryGetNumberField(TEXT("width_scale"), Num) || Obj.TryGetNumberField(TEXT("build_width"), Num))
			{
				Profile.WidthScale = FMath::Clamp(static_cast<float>(Num), 0.88f, 1.14f);
			}

			if (Obj.TryGetNumberField(TEXT("hurley_length_cm"), Num))
			{
				Profile.HurleyLengthCm = FMath::Clamp(static_cast<float>(Num), 81.f, 91.f);
			}

			FLinearColor ParsedTint;
			if (TryReadColorRgb(Obj, TEXT("skin_tint"), ParsedTint) || TryReadColorRgb(Obj, TEXT("skin_tone"), ParsedTint))
			{
				Profile.SkinTint = ParsedTint;
			}
			if (Obj.TryGetNumberField(TEXT("skin_brightness"), Num))
			{
				Profile.SkinBrightness = FMath::Clamp(static_cast<float>(Num), 0.55f, 1.25f);
			}
			if (Obj.TryGetNumberField(TEXT("melanin"), Num))
			{
				Profile.Melanin = FMath::Clamp(static_cast<float>(Num), 0.05f, 0.95f);
			}
			FString UndertoneStr;
			if (Obj.TryGetStringField(TEXT("undertone"), UndertoneStr))
			{
				Profile.Undertone = UndertoneStr;
			}

			FString EyeStr;
			if (Obj.TryGetStringField(TEXT("eye_color"), EyeStr))
			{
				ApplyEyePresetName(EyeStr, Profile.IrisU, Profile.IrisV, Profile.IrisBrightness);
			}
			if (Obj.TryGetNumberField(TEXT("iris_u"), Num))
			{
				Profile.IrisU = FMath::Clamp(static_cast<float>(Num), 0.0f, 1.0f);
			}
			if (Obj.TryGetNumberField(TEXT("iris_v"), Num))
			{
				Profile.IrisV = FMath::Clamp(static_cast<float>(Num), 0.0f, 1.0f);
			}

			if (Obj.TryGetNumberField(TEXT("age_factor"), Num))
			{
				Profile.AgeFactor = FMath::Clamp(static_cast<float>(Num), 0.0f, 1.0f);
			}
			else if (Obj.TryGetNumberField(TEXT("age"), Num) || Obj.TryGetNumberField(TEXT("age_years"), Num))
			{
				Profile.AgeFactor = FMath::Clamp(static_cast<float>((Num - 19.0) / 17.0), 0.0f, 1.0f);
			}

			FString StubbleStr;
			if (Obj.TryGetNumberField(TEXT("stubble"), Num) || Obj.TryGetNumberField(TEXT("stubble_amount"), Num))
			{
				Profile.StubbleAmount = FMath::Clamp(static_cast<float>(Num), 0.0f, 1.0f);
			}
			else if (Obj.TryGetStringField(TEXT("facial_hair"), StubbleStr) || Obj.TryGetStringField(TEXT("stubble"), StubbleStr))
			{
				Profile.StubbleAmount = ParseStubbleString(StubbleStr);
			}

			FLinearColor HelmetLin;
			if (TryReadColorRgb(Obj, TEXT("helmet_color"), HelmetLin))
			{
				Profile.bHasCustomHelmetColor = true;
				Profile.HelmetColorOverride = HelmetLin.ToFColor(true);
			}

			Obj.TryGetStringField(TEXT("body_mesh"), Profile.BodyMeshPath);
			Obj.TryGetStringField(TEXT("face_mesh"), Profile.FaceMeshPath);

			JsonProfiles.Add(MakeRosterKey(bHome, Shirt), MoveTemp(Profile));
		}
	};

	const TArray<TSharedPtr<FJsonValue>>* PlayersArray = nullptr;
	if (Root->TryGetArrayField(TEXT("players"), PlayersArray) || Root->TryGetArrayField(TEXT("roster"), PlayersArray))
	{
		ParsePlayerList(*PlayersArray, TOptional<bool>());
	}
	if (const TArray<TSharedPtr<FJsonValue>>* HomeArray = nullptr; Root->TryGetArrayField(TEXT("home"), HomeArray))
	{
		ParsePlayerList(*HomeArray, true);
	}
	if (const TArray<TSharedPtr<FJsonValue>>* AwayArray = nullptr; Root->TryGetArrayField(TEXT("away"), AwayArray))
	{
		ParsePlayerList(*AwayArray, false);
	}

	bLoadedFromJson = !JsonProfiles.IsEmpty();
	if (bLoadedFromJson)
	{
		UE_LOG(LogHurlingGame, Display, TEXT("FHurlMetaHumanRoster: Loaded %d player profiles from metahuman_roster.json."),
			JsonProfiles.Num());
	}
	return bLoadedFromJson;
}

FHurlMetaHumanPlayerProfile FHurlMetaHumanRoster::ResolvePlayer(
	bool bHomeTeam,
	int32 ShirtNumber,
	int32 PreferredArchetypeIndex,
	int32 MatchClub)
{
	EnsureLoaded();
	const int32 Key = MakeRosterKey(bHomeTeam, ShirtNumber);
	if (const FHurlMetaHumanPlayerProfile* Found = JsonProfiles.Find(Key))
	{
		FHurlMetaHumanPlayerProfile Copy = *Found;
		if (PreferredArchetypeIndex >= 0 && PreferredArchetypeIndex < UHurlArchetypeAnimProfile::ArchetypeCount)
		{
			Copy.ArchetypeIndex = PreferredArchetypeIndex;
		}
		return Copy;
	}
	return BuildDeterministicFallback(bHomeTeam, ShirtNumber, PreferredArchetypeIndex, MatchClub);
}
