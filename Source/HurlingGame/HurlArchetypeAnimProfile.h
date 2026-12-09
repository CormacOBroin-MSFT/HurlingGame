#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlingKinesthetics.h"
#include "HurlArchetypeAnimProfile.generated.h"

/** MetaHuman body proportion buckets mapped to the 6 AcceleRATE archetypes (Plan Section 2.2). */
UENUM(BlueprintType)
enum class EHurlBodyBuildType : uint8
{
	MediumAthletic UMETA(DisplayName = "Medium Athletic"),
	MediumHeavy    UMETA(DisplayName = "Medium Heavy / Broad"),
	ShortLean      UMETA(DisplayName = "Short Lean"),
	TallLean       UMETA(DisplayName = "Tall Lean"),
	ShortAthletic  UMETA(DisplayName = "Short Athletic"),
	TallHeavy      UMETA(DisplayName = "Tall Heavy"),
};

/**
 * Data block describing an archetype's MetaHuman body build, default hurley length,
 * and Phase 7 procedural locomotion signature biases.
 */
USTRUCT(BlueprintType)
struct FHurlArchetypeAnimData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype")
	int32 ArchetypeIndex = 0;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype")
	FName ArchetypeName = TEXT("Controlled");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype")
	FString RoleLabel = TEXT("Classic Midfielder");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Body")
	EHurlBodyBuildType BodyBuild = EHurlBodyBuildType::MediumAthletic;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Body")
	FString MetaHumanBodyTag = TEXT("m_med_nrw");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Body", meta = (ClampMin = "0.90", ClampMax = "1.12"))
	float HeightScale = 1.00f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Body", meta = (ClampMin = "0.88", ClampMax = "1.14"))
	float WidthScale = 1.00f;

	/** Reference hurley length in cm (81..91 cm; SM_AshfieldHurley reference is 88 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Gear", meta = (ClampMin = "81.0", ClampMax = "91.0"))
	float DefaultHurleyLengthCm = 86.f;

	// Phase 7 subtle procedural locomotion signature biases (natural differentiation, never caricature).
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MotionSignature", meta = (ClampMin = "0.90", ClampMax = "1.10"))
	float StrideLengthBias = 1.00f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MotionSignature", meta = (ClampMin = "-4.0", ClampMax = "4.0"))
	float SpineLeanOffsetDeg = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MotionSignature", meta = (ClampMin = "0.85", ClampMax = "1.15"))
	float ShoulderSwayScale = 1.00f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MotionSignature", meta = (ClampMin = "0.85", ClampMax = "1.15"))
	float ArmSwingScale = 1.00f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MotionSignature", meta = (ClampMin = "-4.0", ClampMax = "4.0"))
	float PelvisCrouchOffsetCm = 0.0f;

	FVector GetBodyScale3D() const
	{
		return FVector(WidthScale, WidthScale, HeightScale);
	}

	float GetHurleyScale(float OverrideLengthCm = 0.f) const
	{
		const float LengthCm = FMath::Clamp(OverrideLengthCm > 0.f ? OverrideLengthCm : DefaultHurleyLengthCm, 81.f, 91.f);
		return LengthCm / 88.f;
	}
};

/**
 * Per-player fictional MetaHuman appearance & build profile resolved from
 * Content/Ashfield/Data/metahuman_roster.json (with built-in deterministic fallback for all 30 players).
 */
USTRUCT(BlueprintType)
struct FHurlMetaHumanPlayerProfile
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Roster")
	bool bHomeTeam = true;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Roster")
	int32 ShirtNumber = 8;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Roster")
	int32 ArchetypeIndex = 0;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Roster")
	FString DisplayName;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Body")
	float HeightScale = 1.00f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Body")
	float WidthScale = 1.00f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Gear")
	float HurleyLengthCm = 86.f;

	/** Optional override skeletal mesh paths if roster provides per-player MetaHuman meshes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Assets")
	FString BodyMeshPath;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Assets")
	FString FaceMeshPath;

	/** Deterministic face MID appearance variation so all 30 players read as distinct fictional faces. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	FLinearColor SkinTint = FLinearColor(1.0f, 1.0f, 1.0f, 1.0f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	float SkinBrightness = 1.0f;

	/** Normalized 0 = fair Irish, 0.45 = olive, 0.80 = deep warm (remaps Kellan's baked albedo). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	float Melanin = 0.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	FString Undertone = TEXT("neutral");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	float IrisU = 0.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	float IrisV = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	float IrisBrightness = 1.0f;

	/** Normalized 0 = young (~19), 1 = veteran (~35). Drives subtle skin roughness & cavity depth. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	float AgeFactor = 0.35f;

	/** Normalized 0 = clean-shaven, 1 = heavy stubble/beard. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Face")
	float StubbleAmount = 0.2f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Gear")
	bool bHasCustomHelmetColor = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MetaHuman|Gear")
	FColor HelmetColorOverride = FColor::White;

	FVector GetBodyScale3D() const
	{
		return FVector(WidthScale, WidthScale, HeightScale);
	}

	float GetHurleyScale() const
	{
		return FMath::Clamp(HurleyLengthCm, 81.f, 91.f) / 88.f;
	}
};

/**
 * Phase 2.2 + Phase 7 ready DataAsset holding archetype MetaHuman build proportions
 * and subtle procedural locomotion signature biases.
 */
UCLASS(BlueprintType)
class UHurlArchetypeAnimProfile : public UDataAsset
{
	GENERATED_BODY()

public:
	static constexpr int32 ArchetypeCount = FHurlingAthleteProfile::ArchetypeCount;

	UHurlArchetypeAnimProfile();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hurling|Archetype")
	FHurlArchetypeAnimData Data;

	/** All 6 canonical AcceleRATE archetype movement signature profiles (Phase 7). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hurling|Archetype")
	TArray<FHurlArchetypeAnimData> Profiles;

	/** Returns /Game/Ashfield/Data/DA_HurlArchetypeAnimProfile if present, else the CDO with verified defaults. */
	static const UHurlArchetypeAnimProfile& GetDefault();

	/** Canonical Section 2.2 / Phase 7 archetype profile by index [0..5]. Safe on animation worker threads. */
	static const FHurlArchetypeAnimData& GetDefaultProfile(int32 ArchetypeIndex);

	/** Canonical Section 2.2 / Phase 7 archetype profile by AcceleRATE enum. */
	static const FHurlArchetypeAnimData& GetDefaultProfile(EAthleteAccelerateStyle Style);

	/** Canonical Section 2.2 / Phase 7 archetype profile by name (Controlled, Powerhouse, Explosive, Lengthy, Agile, Anchored). */
	static const FHurlArchetypeAnimData& GetDefaultProfileByName(FName StyleName);

	/** Maps archetype style name to index [0..5], returning INDEX_NONE if unrecognized. */
	static int32 FindArchetypeIndexByName(const FString& StyleName);

	/** Phase 7 stride-length scale bias for Stride Warping / Chooser consumers (bounded 0.90..1.10). */
	UFUNCTION(BlueprintPure, Category = "Hurling|Archetype")
	static float GetArchetypeStrideScale(int32 ArchetypeIndex);

	/** Phase 7 Chooser column key ("Controlled", "Powerhouse", "Explosive", "Lengthy", "Agile", "Anchored"). */
	UFUNCTION(BlueprintPure, Category = "Hurling|Archetype")
	static FName GetArchetypeChooserKey(int32 ArchetypeIndex);

#if WITH_EDITOR
	/** Saves /Game/Ashfield/Data/DA_HurlArchetypeAnimProfile.uasset with all 6 subtle AcceleRATE profiles. */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Archetype")
	static bool SaveDefaultAsset();
#endif
};

/**
 * Runtime loader and deterministic 30-player fallback provider for Content/Ashfield/Data/metahuman_roster.json.
 */
class FHurlMetaHumanRoster
{
public:
	static FHurlMetaHumanRoster& Get();

	/** Ensures JSON roster (when present on disk) is loaded once and resolves a deterministic player profile. */
	FHurlMetaHumanPlayerProfile ResolvePlayer(
		bool bHomeTeam,
		int32 ShirtNumber,
		int32 PreferredArchetypeIndex = INDEX_NONE,
		int32 MatchClub = INDEX_NONE);

	/** Forces a reload from Content/Ashfield/Data/metahuman_roster.json. Returns true if JSON was loaded. */
	bool ReloadFromDisk();

	bool HasLoadedJsonRoster() const { return bLoadedFromJson; }
	int32 GetLoadedJsonEntryCount() const { return JsonProfiles.Num(); }

private:
	FHurlMetaHumanRoster() = default;
	void EnsureLoaded();
	static int32 MakeRosterKey(bool bHomeTeam, int32 ShirtNumber);
	static FHurlMetaHumanPlayerProfile BuildDeterministicFallback(
		bool bHomeTeam,
		int32 ShirtNumber,
		int32 PreferredArchetypeIndex,
		int32 MatchClub);

	bool bInitialized = false;
	bool bLoadedFromJson = false;
	TMap<int32, FHurlMetaHumanPlayerProfile> JsonProfiles;
};
