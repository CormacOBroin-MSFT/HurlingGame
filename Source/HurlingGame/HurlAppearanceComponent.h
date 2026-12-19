#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlAppearanceComponent.generated.h"

class UMaterialInstanceDynamic;
class USkeletalMesh;

/** The hurler's look: kit tint and wear, the body archetype, the team look and the legacy prototype gear. */
UCLASS()
class UHurlAppearanceComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	void ApplyTeamLook();
	void AddKitWear(float MudDelta, float GrassDelta, float SweatDelta = 0.f);
	void ResetKitWear();
	USkeletalMesh* GetArchetypeMesh() const;
	void EquipPrototypeGear();

	const TArray<TObjectPtr<UMaterialInstanceDynamic>>& GetKitMaterials() const { return KitMaterials; }
	float GetMudAmount() const { return MudAmount; }
	float GetGrassStainAmount() const { return GrassStainAmount; }
	float GetSweatAmount() const { return SweatAmount; }
	float GetAppliedSweatAmount() const { return AppliedSweatAmount; }
	FColor GetHelmetColor() const { return HelmetColor; }
	FColor GetSkinColor() const { return SkinColor; }
	FColor GetHairColor() const { return HairColor; }
	/** Same as AHurlingPlayer::GetArchetypeIndex (0 until an archetype is assigned). */
	int32 GetArchetypeIndex() const { return FMath::Max(ArchetypeIndex, 0); }
	int32 GetRawArchetypeIndex() const { return ArchetypeIndex; }

private:
	void TintPlayer();
	void AssignArchetype();
	static FColor SlotColour(const FString& Slot, bool bHome, bool bKeeper);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> KitMaterials;

	float MudAmount = 0.f;
	float GrassStainAmount = 0.f;
	float SweatAmount = 0.f;
	float AppliedSweatAmount = 0.f;
	FColor HelmetColor = FColor(235, 236, 232);
	FColor SkinColor = FColor(196, 138, 114);
	FColor HairColor = FColor(52, 36, 26);
	int32 ArchetypeIndex = INDEX_NONE;
};
