#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class UAnimSequence;

enum class EHurlingSkillSide : uint8
{
	Center,
	Right,
	Left
};

enum class EHurlingHeightBand : uint8
{
	Ground, // < 25 cm
	Low,    // 25..85 cm
	Mid,    // 85..165 cm
	High    // >= 165 cm
};

// One directional/contextual skill clip loaded from Content/Ashfield/Data/hurling_skills_chooser.json.
struct FHurlingSkillEntry
{
	FName Id = NAME_None;
	FString AssetPath;
	FName Category = NAME_None; // Strike, HandPass, Catch, Lift, Solo, Feint, Jostle, Keeper
	FName Side = NAME_None;     // Right, Left, Center
	FName HeightBand = NAME_None; // Ground, Low, Mid, High
	EHurlingSkillSide SideEnum = EHurlingSkillSide::Center;
	EHurlingHeightBand HeightBandEnum = EHurlingHeightBand::Mid;

	float SpeedMin = 0.f;
	float SpeedMax = 1000.f;
	float AngleDegMin = -180.f;
	float AngleDegMax = 180.f;
	float Duration = 0.f;
	float ContactTime = 0.f;
	float TossTime = 0.f;
	FVector ContactPointMesh = FVector::ZeroVector;
	bool bLoop = false;
	TArray<FName> Tags;

	UAnimSequence* GetSequence() const;
	bool HasTag(FName InTag) const;

private:
	mutable TWeakObjectPtr<UAnimSequence> CachedSequence;
	mutable bool bPackageMissing = false;
};

struct FHurlingSkillQuery
{
	FName Category = NAME_None;
	float RelativeAngleDeg = 0.f; // + = right, - = left
	float BallHeightCm = 100.f;
	float SpeedCmS = 0.f;
	FName PreferredTag = NAME_None; // e.g. Goal, Point, Pass, Ground, Sideline, Aerial, TapLoop, Weave
	bool bOffBalance = false;
};

// Shared contextual directional skill chooser loaded once from Content/Ashfield/Data/hurling_skills_chooser.json.
// Gracefully remains empty if the JSON has not been generated yet.
class FHurlingSkillLibrary
{
public:
	static const FHurlingSkillLibrary& Get();
	static EHurlingHeightBand ClassifyHeightBand(float BallHeightCm);
	static EHurlingSkillSide ParseSide(FName InSide);
	static EHurlingHeightBand ParseHeightBand(FName InHeightBand);

	bool LoadFromDefaultFile();
	bool LoadFromJsonString(const FString& JsonText);
	bool LoadFromJsonObject(const TSharedRef<FJsonObject>& Root);
	void LoadFromEntries(TArray<FHurlingSkillEntry> InEntries);
	void Reset();

	void PreloadSequences() const;
	void CollectSequences(TArray<TObjectPtr<UAnimSequence>>& OutSequences) const;

	bool IsValid() const { return !Entries.IsEmpty(); }
	const TArray<FHurlingSkillEntry>& GetEntries() const { return Entries; }
	const FHurlingSkillEntry* FindById(FName InId) const;
	const FHurlingSkillEntry* ChooseSkill(const FHurlingSkillQuery& Query) const;

private:
	static float ScoreEntry(const FHurlingSkillEntry& Entry, const FHurlingSkillQuery& Query, EHurlingHeightBand QueryBand, float WrappedAngleDeg);

	TArray<FHurlingSkillEntry> Entries;
};
