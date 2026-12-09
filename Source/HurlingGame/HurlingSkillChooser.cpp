#include "HurlingSkillChooser.h"

#include "Animation/AnimSequence.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HurlingGame.h"
#include "HurlingVenue.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	UAnimSequence* ResolveSkillAnimAsset(const FString& InAssetPath, TWeakObjectPtr<UAnimSequence>& Cached, bool& bMissing)
	{
		if (UAnimSequence* Existing = Cached.Get())
		{
			return Existing;
		}
		if (bMissing || InAssetPath.IsEmpty() || !IsInGameThread())
		{
			return nullptr;
		}

		FString PackagePath = InAssetPath;
		FString ObjectPath = InAssetPath;
		int32 DotIndex = INDEX_NONE;
		if (InAssetPath.FindChar(TEXT('.'), DotIndex))
		{
			PackagePath = InAssetPath.Left(DotIndex);
		}
		else
		{
			const FString AssetName = FPackageName::GetLongPackageAssetName(PackagePath);
			if (AssetName.IsEmpty())
			{
				bMissing = true;
				return nullptr;
			}
			ObjectPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *AssetName);
		}

		if (!FPackageName::IsValidLongPackageName(PackagePath) || !FPackageName::DoesPackageExist(PackagePath))
		{
			bMissing = true;
			return nullptr;
		}

		UAnimSequence* Loaded = LoadObject<UAnimSequence>(nullptr, *ObjectPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
		if (!Loaded)
		{
			bMissing = true;
			return nullptr;
		}
		Cached = Loaded;
		return Loaded;
	}

	bool ReadSkillBool(const FJsonObject& Object, const TCHAR* Field, bool DefaultValue = false)
	{
		bool BoolVal = DefaultValue;
		if (Object.TryGetBoolField(Field, BoolVal))
		{
			return BoolVal;
		}
		double NumVal = 0.0;
		if (Object.TryGetNumberField(Field, NumVal))
		{
			return NumVal >= 0.5;
		}
		return DefaultValue;
	}

	float AngleDistanceToRange(float AngleDeg, float MinDeg, float MaxDeg)
	{
		if (MinDeg <= MaxDeg)
		{
			if (AngleDeg >= MinDeg && AngleDeg <= MaxDeg)
			{
				return 0.f;
			}
			const float DistMin = FMath::Abs(FMath::FindDeltaAngleDegrees(AngleDeg, MinDeg));
			const float DistMax = FMath::Abs(FMath::FindDeltaAngleDegrees(AngleDeg, MaxDeg));
			return FMath::Min(DistMin, DistMax);
		}

		// Wrapped interval (e.g. [135, -135] covering rear arc).
		if (AngleDeg >= MinDeg || AngleDeg <= MaxDeg)
		{
			return 0.f;
		}
		const float DistMin = FMath::Abs(FMath::FindDeltaAngleDegrees(AngleDeg, MinDeg));
		const float DistMax = FMath::Abs(FMath::FindDeltaAngleDegrees(AngleDeg, MaxDeg));
		return FMath::Min(DistMin, DistMax);
	}
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingSkillEntry
// -------------------------------------------------------------------------------------------------------------------

UAnimSequence* FHurlingSkillEntry::GetSequence() const
{
	return ResolveSkillAnimAsset(AssetPath, CachedSequence, bPackageMissing);
}

bool FHurlingSkillEntry::HasTag(FName InTag) const
{
	return InTag != NAME_None && Tags.Contains(InTag);
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingSkillLibrary
// -------------------------------------------------------------------------------------------------------------------

const FHurlingSkillLibrary& FHurlingSkillLibrary::Get()
{
	static FHurlingSkillLibrary Instance;
	static bool bInitialized = false;
	if (!bInitialized)
	{
		bInitialized = true;
		Instance.LoadFromDefaultFile();
	}
	return Instance;
}

EHurlingHeightBand FHurlingSkillLibrary::ClassifyHeightBand(float BallHeightCm)
{
	if (BallHeightCm < 25.f)
	{
		return EHurlingHeightBand::Ground;
	}
	if (BallHeightCm < 85.f)
	{
		return EHurlingHeightBand::Low;
	}
	if (BallHeightCm < 165.f)
	{
		return EHurlingHeightBand::Mid;
	}
	return EHurlingHeightBand::High;
}

EHurlingSkillSide FHurlingSkillLibrary::ParseSide(FName InSide)
{
	static const FName RightName(TEXT("Right"));
	static const FName LeftName(TEXT("Left"));
	if (InSide == RightName)
	{
		return EHurlingSkillSide::Right;
	}
	if (InSide == LeftName)
	{
		return EHurlingSkillSide::Left;
	}
	return EHurlingSkillSide::Center;
}

EHurlingHeightBand FHurlingSkillLibrary::ParseHeightBand(FName InHeightBand)
{
	static const FName GroundName(TEXT("Ground"));
	static const FName LowName(TEXT("Low"));
	static const FName HighName(TEXT("High"));
	if (InHeightBand == GroundName)
	{
		return EHurlingHeightBand::Ground;
	}
	if (InHeightBand == LowName)
	{
		return EHurlingHeightBand::Low;
	}
	if (InHeightBand == HighName)
	{
		return EHurlingHeightBand::High;
	}
	return EHurlingHeightBand::Mid;
}

bool FHurlingSkillLibrary::LoadFromDefaultFile()
{
	Reset();
	const TSharedPtr<FJsonObject> Root = HurlingVenue::ReadData(TEXT("hurling_skills_chooser.json"));
	if (!Root.IsValid())
	{
		return false;
	}
	const bool bLoaded = LoadFromJsonObject(Root.ToSharedRef());
	if (bLoaded)
	{
		UE_LOG(LogHurlingGame, Log, TEXT("Hurling skill chooser loaded: %d directional skill clips."), Entries.Num());
	}
	return bLoaded;
}

bool FHurlingSkillLibrary::LoadFromJsonString(const FString& JsonText)
{
	Reset();
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonText), Root) || !Root.IsValid())
	{
		return false;
	}
	return LoadFromJsonObject(Root.ToSharedRef());
}

bool FHurlingSkillLibrary::LoadFromJsonObject(const TSharedRef<FJsonObject>& Root)
{
	Reset();
	const TArray<TSharedPtr<FJsonValue>>* SkillValues = nullptr;
	if (!Root->TryGetArrayField(TEXT("skills"), SkillValues))
	{
		return false;
	}

	Entries.Reserve(SkillValues->Num());
	for (const TSharedPtr<FJsonValue>& SkillVal : *SkillValues)
	{
		const TSharedPtr<FJsonObject> Obj = SkillVal.IsValid() ? SkillVal->AsObject() : nullptr;
		if (!Obj.IsValid())
		{
			continue;
		}

		FHurlingSkillEntry Entry;
		FString StrVal;
		if (Obj->TryGetStringField(TEXT("id"), StrVal))
		{
			Entry.Id = FName(*StrVal);
		}
		Obj->TryGetStringField(TEXT("asset_path"), Entry.AssetPath);
		if (Obj->TryGetStringField(TEXT("category"), StrVal))
		{
			Entry.Category = FName(*StrVal);
		}
		if (Obj->TryGetStringField(TEXT("side"), StrVal))
		{
			Entry.Side = FName(*StrVal);
			Entry.SideEnum = ParseSide(Entry.Side);
		}
		if (Obj->TryGetStringField(TEXT("height_band"), StrVal))
		{
			Entry.HeightBand = FName(*StrVal);
			Entry.HeightBandEnum = ParseHeightBand(Entry.HeightBand);
		}

		double NumVal = 0.0;
		if (Obj->TryGetNumberField(TEXT("speed_min"), NumVal))
		{
			Entry.SpeedMin = static_cast<float>(NumVal);
		}
		if (Obj->TryGetNumberField(TEXT("speed_max"), NumVal))
		{
			Entry.SpeedMax = static_cast<float>(NumVal);
		}
		if (Obj->TryGetNumberField(TEXT("angle_deg_min"), NumVal))
		{
			Entry.AngleDegMin = static_cast<float>(NumVal);
		}
		if (Obj->TryGetNumberField(TEXT("angle_deg_max"), NumVal))
		{
			Entry.AngleDegMax = static_cast<float>(NumVal);
		}
		if (Obj->TryGetNumberField(TEXT("duration_s"), NumVal))
		{
			Entry.Duration = static_cast<float>(FMath::Max(0.0, NumVal));
		}
		if (Obj->TryGetNumberField(TEXT("contact_s"), NumVal))
		{
			Entry.ContactTime = static_cast<float>(FMath::Max(0.0, NumVal));
		}
		if (Obj->TryGetNumberField(TEXT("toss_s"), NumVal))
		{
			Entry.TossTime = static_cast<float>(FMath::Max(0.0, NumVal));
		}

		HurlingVenue::ReadVector(*Obj, TEXT("contact_point_mesh"), Entry.ContactPointMesh);
		Entry.bLoop = ReadSkillBool(*Obj, TEXT("loop"), false);

		const TArray<TSharedPtr<FJsonValue>>* TagValues = nullptr;
		if (Obj->TryGetArrayField(TEXT("tags"), TagValues))
		{
			Entry.Tags.Reserve(TagValues->Num());
			for (const TSharedPtr<FJsonValue>& TagVal : *TagValues)
			{
				FString TagStr;
				if (TagVal.IsValid() && TagVal->TryGetString(TagStr) && !TagStr.IsEmpty())
				{
					Entry.Tags.Add(FName(*TagStr));
				}
			}
		}

		Entries.Add(MoveTemp(Entry));
	}

	return IsValid();
}

void FHurlingSkillLibrary::LoadFromEntries(TArray<FHurlingSkillEntry> InEntries)
{
	Entries = MoveTemp(InEntries);
	for (FHurlingSkillEntry& Entry : Entries)
	{
		if (Entry.Side != NAME_None)
		{
			Entry.SideEnum = ParseSide(Entry.Side);
		}
		if (Entry.HeightBand != NAME_None)
		{
			Entry.HeightBandEnum = ParseHeightBand(Entry.HeightBand);
		}
	}
}

void FHurlingSkillLibrary::Reset()
{
	Entries.Reset();
}

void FHurlingSkillLibrary::PreloadSequences() const
{
	if (!IsInGameThread())
	{
		return;
	}
	for (const FHurlingSkillEntry& Entry : Entries)
	{
		Entry.GetSequence();
	}
}

void FHurlingSkillLibrary::CollectSequences(TArray<TObjectPtr<UAnimSequence>>& OutSequences) const
{
	OutSequences.Reserve(OutSequences.Num() + Entries.Num());
	for (const FHurlingSkillEntry& Entry : Entries)
	{
		if (UAnimSequence* Seq = Entry.GetSequence())
		{
			OutSequences.AddUnique(Seq);
		}
	}
}

const FHurlingSkillEntry* FHurlingSkillLibrary::FindById(FName InId) const
{
	if (InId == NAME_None)
	{
		return nullptr;
	}
	for (const FHurlingSkillEntry& Entry : Entries)
	{
		if (Entry.Id == InId)
		{
			return &Entry;
		}
	}
	return nullptr;
}

float FHurlingSkillLibrary::ScoreEntry(const FHurlingSkillEntry& Entry, const FHurlingSkillQuery& Query,
	EHurlingHeightBand QueryBand, float WrappedAngleDeg)
{
	float Cost = 0.f;

	// 1. Speed-range fit.
	const float Speed = FMath::Max(Query.SpeedCmS, 0.f);
	if (Speed < Entry.SpeedMin)
	{
		const float Ratio = (Entry.SpeedMin - Speed) / 150.f;
		Cost += 3.0f * Ratio + 1.5f * Ratio * Ratio;
	}
	else if (Speed > Entry.SpeedMax)
	{
		const float Ratio = (Speed - Entry.SpeedMax) / 150.f;
		Cost += 3.0f * Ratio + 1.5f * Ratio * Ratio;
	}
	else
	{
		const float HalfSpan = FMath::Max(0.5f * (Entry.SpeedMax - Entry.SpeedMin), 1.f);
		const float MidSpeed = 0.5f * (Entry.SpeedMin + Entry.SpeedMax);
		Cost += 0.08f * (FMath::Abs(Speed - MidSpeed) / HalfSpan);
	}

	// 2. Directional angle fit & strong-side (Right) vs weak-side (Left) preference.
	const float AngleDist = AngleDistanceToRange(WrappedAngleDeg, Entry.AngleDegMin, Entry.AngleDegMax);
	if (AngleDist > 0.f)
	{
		Cost += 4.0f * (AngleDist / 45.f);
	}
	else if (Entry.AngleDegMin < Entry.AngleDegMax)
	{
		const float HalfSpan = FMath::Max(0.5f * (Entry.AngleDegMax - Entry.AngleDegMin), 1.f);
		const float MidAngle = 0.5f * (Entry.AngleDegMin + Entry.AngleDegMax);
		Cost += 0.05f * (FMath::Abs(WrappedAngleDeg - MidAngle) / HalfSpan);
	}

	if (WrappedAngleDeg > 15.f)
	{
		if (Entry.SideEnum == EHurlingSkillSide::Right)
		{
			Cost -= 0.35f;
		}
		else if (Entry.SideEnum == EHurlingSkillSide::Left)
		{
			Cost += 3.5f;
		}
	}
	else if (WrappedAngleDeg < -15.f)
	{
		if (Entry.SideEnum == EHurlingSkillSide::Left)
		{
			Cost -= 0.35f;
		}
		else if (Entry.SideEnum == EHurlingSkillSide::Right)
		{
			Cost += 3.5f;
		}
	}
	else if (Entry.SideEnum == EHurlingSkillSide::Center)
	{
		Cost -= 0.25f;
	}

	// 3. Height-band match (Ground < 25, Low < 85, Mid < 165, High >= 165).
	const int32 BandDiff = FMath::Abs(static_cast<int32>(Entry.HeightBandEnum) - static_cast<int32>(QueryBand));
	static constexpr float BandPenalties[4] = {0.f, 3.0f, 7.5f, 13.0f};
	Cost += BandPenalties[FMath::Clamp(BandDiff, 0, 3)];

	// 4. Contextual tag preference.
	if (Query.PreferredTag != NAME_None)
	{
		Cost += Entry.HasTag(Query.PreferredTag) ? -4.0f : 2.0f;
	}

	// 5. Off-balance contextual bias.
	if (Query.bOffBalance)
	{
		static const FName OffBalanceTag(TEXT("OffBalance"));
		static const FName WeakSideTag(TEXT("WeakSide"));
		static const FName QuickTag(TEXT("Quick"));
		static const FName StretchTag(TEXT("Stretch"));
		static const FName SetPieceTag(TEXT("SetPiece"));
		static const FName StandingTag(TEXT("Standing"));
		if (Entry.HasTag(OffBalanceTag) || Entry.HasTag(WeakSideTag) || Entry.HasTag(QuickTag) || Entry.HasTag(StretchTag))
		{
			Cost -= 1.5f;
		}
		if (Entry.HasTag(SetPieceTag) || Entry.HasTag(StandingTag))
		{
			Cost += 1.5f;
		}
	}

	return Cost;
}

const FHurlingSkillEntry* FHurlingSkillLibrary::ChooseSkill(const FHurlingSkillQuery& Query) const
{
	if (Entries.IsEmpty() || Query.Category == NAME_None)
	{
		return nullptr;
	}

	const EHurlingHeightBand QueryBand = ClassifyHeightBand(Query.BallHeightCm);
	const float WrappedAngle = FMath::UnwindDegrees(Query.RelativeAngleDeg);

	const FHurlingSkillEntry* BestEntry = nullptr;
	float BestCost = TNumericLimits<float>::Max();

	for (const FHurlingSkillEntry& Entry : Entries)
	{
		if (Entry.Category != Query.Category)
		{
			continue;
		}
		const float Cost = ScoreEntry(Entry, Query, QueryBand, WrappedAngle);
		if (Cost < BestCost)
		{
			BestCost = Cost;
			BestEntry = &Entry;
		}
	}

	if (BestEntry && IsInGameThread())
	{
		BestEntry->GetSequence();
	}
	return BestEntry;
}
