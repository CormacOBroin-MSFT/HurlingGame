#include "HurlAppearanceComponent.h"

#include "AnimationRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "HurlGASPRefCharacter.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlingGame.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingVenue.h"
#include "HurlingVisuals.h"
#include "Materials/MaterialInstanceDynamic.h"

FColor UHurlAppearanceComponent::SlotColour(const FString& Slot, bool bHome, bool bKeeper)
{
	const FColor JerseyTint = bKeeper ? FColor(78, 47, 150) : bHome ? FColor(33, 99, 123) : FColor(154, 43, 35);
	if (Slot.StartsWith(TEXT("JerseyTrim")) || Slot.StartsWith(TEXT("Helmet")))
	{
		return bHome ? FColor(242, 170, 39) : FColor(236, 220, 184);
	}
	if (Slot.StartsWith(TEXT("Jersey")) || Slot == TEXT("Socks"))
	{
		return JerseyTint;
	}
	if (Slot == TEXT("Shorts") || Slot == TEXT("Numbers"))
	{
		return FColor(228, 231, 220);
	}
	if (Slot.StartsWith(TEXT("Boot")) || Slot == TEXT("HurleyGrip"))
	{
		return FColor(25, 34, 49);
	}
	if (Slot.StartsWith(TEXT("Eye")) || Slot.StartsWith(TEXT("Teeth")))
	{
		return FColor(227, 233, 223);
	}
	if (Slot.StartsWith(TEXT("Hair")) || Slot.StartsWith(TEXT("Brow")) || Slot.StartsWith(TEXT("Lash")))
	{
		return FColor(50, 37, 32);
	}
	if (Slot == TEXT("Cage") || Slot == TEXT("HurleyBand"))
	{
		return FColor(147, 155, 159);
	}
	if (Slot.StartsWith(TEXT("Hurley")))
	{
		return FColor(192, 149, 93);
	}
	return FColor(189, 130, 107);
}

void UHurlAppearanceComponent::TintPlayer()
{
	USkeletalMeshComponent* Body = Hurler().GetMesh();
	if (!Body->GetSkeletalMeshAsset())
	{
		UE_LOG(LogHurlingGame, Error, TEXT("The Ashfield hurler skeletal mesh could not be loaded."));
		return;
	}
	const bool bHome = Hurler().IsHome();
	const bool bKeeper = Hurler().IsKeeper();
	const HurlingMatch::FClub* Club = Hurler().MatchClub != INDEX_NONE ? &HurlingMatch::Clubs[Hurler().MatchClub] : nullptr;
	FColor Jersey = Club ? Club->Jersey : bHome ? FColor(33, 99, 123) : FColor(154, 43, 35);
	const FColor Accent = Club ? Club->Trim : bHome ? FColor(242, 170, 39) : FColor(236, 220, 184);
	if (bKeeper)
	{
		Jersey = Club ? bHome ? FColor(28, 143, 125) : FColor(206, 116, 35) : FColor(78, 47, 150);
	}
	const FLinearColor Primary = FLinearColor::FromSRGBColor(Jersey);
	const FLinearColor Secondary = FLinearColor::FromSRGBColor(Accent);
	const FLinearColor Trim = FLinearColor::FromSRGBColor(FColor(25, 34, 49));
	const FColor SkinTones[] = {FColor(196, 138, 114), FColor(214, 158, 132), FColor(168, 116, 88),
		FColor(202, 144, 116), FColor(146, 98, 74), FColor(222, 170, 148)};
	const FColor HairTones[] = {FColor(26, 20, 17), FColor(52, 36, 26), FColor(84, 58, 36),
		FColor(124, 92, 54), FColor(148, 72, 34), FColor(42, 32, 27)};
	// Real county hurling squads wear mixed individual Mycro/Cooper helmet colours rather than one uniform shell.
	const FColor HelmetPalette[] = {
		FColor(235, 236, 232), FColor(232, 178, 28), FColor(172, 28, 32), FColor(24, 66, 150),
		FColor(24, 102, 52),   FColor(26, 30, 36),   FColor(235, 236, 232), Accent
	};
	const int32 Seed = Hurler().ShirtNumber * 7 + (bHome ? 3 : 11) + FMath::Max(Hurler().MatchClub, 0) * 5;
	const FColor Skin = SkinTones[Seed % UE_ARRAY_COUNT(SkinTones)];
	const FColor Hair = HairTones[(Seed * 3 + 1) % UE_ARRAY_COUNT(HairTones)];
	const FColor Helmet = bKeeper ? (bHome ? FColor(235, 236, 232) : FColor(232, 178, 28))
		: HelmetPalette[(Seed * 5 + Hurler().ShirtNumber) % UE_ARRAY_COUNT(HelmetPalette)];
	HelmetColor = Helmet;
	SkinColor = Skin;
	HairColor = Hair;
	KitMaterials.Reset();
	const TArray<FName> Slots = Body->GetMaterialSlotNames();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FName Slot = Slots[Index];
		const FString SlotName = Slot.ToString();
		const FColor Colour = SlotName.StartsWith(TEXT("Skin")) ? Skin
			: (SlotName.StartsWith(TEXT("Hair")) || SlotName.StartsWith(TEXT("Brow"))) ? Hair
			: Slot == TEXT("Helmet") ? Helmet
			: Slot == TEXT("HelmetTrim") ? FColor(24, 28, 34)
			: Club && (Slot == TEXT("Jersey") || Slot == TEXT("Socks")) ? Jersey
			: Club && SlotName.StartsWith(TEXT("JerseyTrim")) ? Accent : SlotColour(SlotName, bHome, bKeeper);
		UMaterialInterface* Current = Body->GetMaterial(Index);
		if (!Current || !Current->GetPathName().StartsWith(TEXT("/Game/Ashfield/Hurler/")))
		{
			// Geometry-only FBX imports keep the slot names but leave their material interfaces unset.
			const FString Surface = Slot == TEXT("Numbers") ? TEXT("M_HurlerNumbers") : TEXT("MI_Hurler_") + SlotName;
			Current = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), Surface);
		}
		UMaterialInstanceDynamic* Dynamic = nullptr;
		if (Current)
		{
			Dynamic = Body->CreateDynamicMaterialInstance(Index, Current);
		}
		else if (Hurler().BaseMaterial)
		{
			Dynamic = HurlingVisuals::Tint(Hurler().BaseMaterial, &Hurler(), Colour);
			Body->SetMaterial(Index, Dynamic);
		}
		if (Dynamic)
		{
			Dynamic->SetVectorParameterValue(TEXT("Color"), FLinearColor::FromSRGBColor(Colour));
			if (Slot == TEXT("Numbers"))
			{
				Dynamic->SetScalarParameterValue(TEXT("DigitA"), Hurler().ShirtNumber >= 10 ? static_cast<float>(Hurler().ShirtNumber / 10) : -1.f);
				Dynamic->SetScalarParameterValue(TEXT("DigitB"), static_cast<float>(Hurler().ShirtNumber % 10));
			}
			Dynamic->SetVectorParameterValue(TEXT("PrimaryColor"), Primary);
			Dynamic->SetVectorParameterValue(TEXT("SecondaryColor"), Secondary);
			Dynamic->SetVectorParameterValue(TEXT("TrimColor"), Trim);
			Dynamic->SetVectorParameterValue(TEXT("ShortsColor"), Trim);
			Dynamic->SetVectorParameterValue(TEXT("SocksColor"), bHome ? Primary : Secondary);
			Dynamic->SetScalarParameterValue(TEXT("MudAmount"), MudAmount);
			Dynamic->SetScalarParameterValue(TEXT("GrassStainAmount"), GrassStainAmount);
			Dynamic->SetScalarParameterValue(TEXT("SweatAmount"), SweatAmount);
			// Keep athletic microfiber cloth sheen restrained so dark county kits stay deep & saturated under RTX skylight.
			if (Slot == TEXT("Jersey") || Slot == TEXT("JerseyTrim") || Slot == TEXT("Shorts"))
			{
				Dynamic->SetScalarParameterValue(TEXT("ClothFuzz"), 0.14f);
			}
			else if (Slot == TEXT("Socks"))
			{
				Dynamic->SetScalarParameterValue(TEXT("ClothFuzz"), 0.24f);
			}
			KitMaterials.Add(Dynamic);
		}
	}
}

void UHurlAppearanceComponent::AddKitWear(float MudDelta, float GrassDelta, float SweatDelta)
{
	// Keep kit wear gradual and subtle so Home & Away jerseys stay unmistakable throughout the match.
	const float NextMud = FMath::Clamp(MudAmount + MudDelta * 0.20f, 0.f, 0.30f);
	const float NextGrass = FMath::Clamp(GrassStainAmount + GrassDelta * 0.20f, 0.f, 0.30f);
	const float NextSweat = FMath::Clamp(SweatAmount + SweatDelta * 0.50f, 0.f, 0.65f);
	const bool bMudChanged = FMath::Abs(NextMud - MudAmount) > 0.005f;
	const bool bGrassChanged = FMath::Abs(NextGrass - GrassStainAmount) > 0.005f;
	MudAmount = NextMud;
	GrassStainAmount = NextGrass;
	SweatAmount = NextSweat;
	const bool bSweatChanged = FMath::Abs(SweatAmount - AppliedSweatAmount) > 0.03f;
	if (!bMudChanged && !bGrassChanged && !bSweatChanged)
	{
		return;
	}
	if (bSweatChanged)
	{
		AppliedSweatAmount = SweatAmount;
	}
	for (UMaterialInstanceDynamic* Mat : KitMaterials)
	{
		if (IsValid(Mat))
		{
			if (bMudChanged) { Mat->SetScalarParameterValue(TEXT("MudAmount"), MudAmount); }
			if (bGrassChanged) { Mat->SetScalarParameterValue(TEXT("GrassStainAmount"), GrassStainAmount); }
			if (bSweatChanged) { Mat->SetScalarParameterValue(TEXT("SweatAmount"), SweatAmount); }
		}
	}
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive())
	{
		Hurler().MetaHumanRig->SetMudAndWear(MudAmount, GrassStainAmount, SweatAmount);
	}
}

void UHurlAppearanceComponent::ResetKitWear()
{
	MudAmount = GrassStainAmount = SweatAmount = AppliedSweatAmount = 0.f;
	for (UMaterialInstanceDynamic* Mat : KitMaterials)
	{
		if (IsValid(Mat))
		{
			Mat->SetScalarParameterValue(TEXT("MudAmount"), 0.f);
			Mat->SetScalarParameterValue(TEXT("GrassStainAmount"), 0.f);
			Mat->SetScalarParameterValue(TEXT("SweatAmount"), 0.f);
		}
	}
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive())
	{
		Hurler().MetaHumanRig->SetMudAndWear(0.f, 0.f, 0.f);
	}
}

USkeletalMesh* UHurlAppearanceComponent::GetArchetypeMesh() const
{
	if (Hurler().MetaHumanRig && Hurler().MetaHumanRig->IsActive() && Hurler().MetaHumanRig->GetMetaHumanBody())
	{
		return Hurler().MetaHumanRig->GetMetaHumanBody()->GetSkeletalMeshAsset();
	}
	return Hurler().GetMesh() ? Hurler().GetMesh()->GetSkeletalMeshAsset() : nullptr;
}

void UHurlAppearanceComponent::AssignArchetype()
{
	constexpr int32 ArchetypeCount = 6;
	static TArray<TWeakObjectPtr<USkeletalMesh>> CachedArchetypes;
	static TArray<bool> CheckedArchetypes;
	if (CachedArchetypes.Num() != ArchetypeCount)
	{
		CachedArchetypes.SetNum(ArchetypeCount);
		CheckedArchetypes.Init(false, ArchetypeCount);
	}
	const int32 Seed = Hurler().ShirtNumber * 7 + (Hurler().IsHome() ? 1 : 4) + FMath::Max(Hurler().MatchClub, 0) * 3;
	const int32 Desired = (Hurler().IsKeeper() || Hurler().ShirtNumber == 8 || Hurler().ShirtNumber == 9) ? 5 : (Seed % 5);
	if (ArchetypeIndex == Desired)
	{
		return;
	}
	if (!HurlingChar::UseLegacyMesh())
	{
		ArchetypeIndex = Desired;
		return;
	}
	USkeletalMesh* Selected = CachedArchetypes[Desired].Get();
	if (!Selected && !CheckedArchetypes[Desired])
	{
		CheckedArchetypes[Desired] = true;
		Selected = HurlingVenue::TryLoad<USkeletalMesh>(TEXT("Hurler/Archetypes"),
			FString::Printf(TEXT("SK_HurlerArchetype_%02d"), Desired + 1));
		CachedArchetypes[Desired] = Selected;
	}
	if (Selected && Hurler().GetMesh() && Hurler().GetMesh()->GetSkeletalMeshAsset() != Selected)
	{
		Hurler().GetMesh()->SetSkeletalMesh(Selected, false);
		ArchetypeIndex = Desired;
	}
}

void UHurlAppearanceComponent::ApplyTeamLook()
{
	AssignArchetype();
	if (!HurlingChar::UseLegacyMesh() && Hurler().MetaHumanRig)
	{
		// Compute deterministic helmet/skin/hair palette identically for HUD badges and MetaHuman helmet shell.
		const bool bHome = Hurler().IsHome();
		const bool bKeeper = Hurler().IsKeeper();
		const HurlingMatch::FClub* Club = Hurler().MatchClub != INDEX_NONE ? &HurlingMatch::Clubs[Hurler().MatchClub] : nullptr;
		const FColor Accent = Club ? Club->Trim : bHome ? FColor(242, 170, 39) : FColor(236, 220, 184);
		const FColor SkinTones[] = {FColor(196, 138, 114), FColor(214, 158, 132), FColor(168, 116, 88),
			FColor(202, 144, 116), FColor(146, 98, 74), FColor(222, 170, 148)};
		const FColor HairTones[] = {FColor(26, 20, 17), FColor(52, 36, 26), FColor(84, 58, 36),
			FColor(124, 92, 54), FColor(148, 72, 34), FColor(42, 32, 27)};
		const FColor HelmetPalette[] = {
			FColor(235, 236, 232), FColor(232, 178, 28), FColor(172, 28, 32), FColor(24, 66, 150),
			FColor(24, 102, 52),   FColor(26, 30, 36),   FColor(235, 236, 232), Accent
		};
		const int32 Seed = Hurler().ShirtNumber * 7 + (bHome ? 3 : 11) + FMath::Max(Hurler().MatchClub, 0) * 5;
		SkinColor = SkinTones[Seed % UE_ARRAY_COUNT(SkinTones)];
		HairColor = HairTones[(Seed * 3 + 1) % UE_ARRAY_COUNT(HairTones)];
		HelmetColor = bKeeper ? (bHome ? FColor(235, 236, 232) : FColor(232, 178, 28))
			: HelmetPalette[(Seed * 5 + Hurler().ShirtNumber) % UE_ARRAY_COUNT(HelmetPalette)];

		if (!Hurler().MetaHumanRig->IsActive())
		{
			Hurler().MetaHumanRig->ActivateMetaHumanRig(bHome, bKeeper, Hurler().ShirtNumber, Hurler().MatchClub, GetArchetypeIndex(), HelmetColor);
		}
		else
		{
			Hurler().MetaHumanRig->RefreshAppearance(bHome, bKeeper, Hurler().ShirtNumber, Hurler().MatchClub, GetArchetypeIndex(), HelmetColor);
		}
		return;
	}
	TintPlayer();
}

void UHurlAppearanceComponent::EquipPrototypeGear()
{
	USkeletalMeshComponent* Body = Hurler().GetMesh();
	const USkeletalMesh* BodyAsset = Body->GetSkeletalMeshAsset();
	if (!BodyAsset || !Hurler().BaseMaterial)
	{
		return;
	}

	const auto Attach = [this, Body](FName Name, UStaticMesh* Shape, FName Bone,
		const FTransform& RestPose, const FTransform& BoneRestPose)
	{
		auto* Gear = NewObject<UStaticMeshComponent>(&Hurler(), Name);
		Hurler().AddInstanceComponent(Gear);
		Gear->SetupAttachment(Body, Bone);
		Gear->SetStaticMesh(Shape);
		Gear->SetRelativeTransform(RestPose.GetRelativeTransform(BoneRestPose));
		Gear->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Gear->SetCanEverAffectNavigation(false);
		Gear->RegisterComponent();
		return Gear;
	};
	const FReferenceSkeleton& Skeleton = BodyAsset->GetRefSkeleton();
	const int32 Grip = Skeleton.FindBoneIndex(GripSocket);
	const int32 Bas = Skeleton.FindBoneIndex(BasSocket);
	if (Body->GetMaterialIndex(TEXT("Hurley")) == INDEX_NONE && Grip != INDEX_NONE && Bas != INDEX_NONE)
	{
		if (UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Hurler"), TEXT("SM_AshfieldHurley")))
		{
			const FTransform GripRest = FAnimationRuntime::GetComponentSpaceTransformRefPose(Skeleton, Grip);
			const FVector BasRest = FAnimationRuntime::GetComponentSpaceTransformRefPose(Skeleton, Bas).GetLocation();
			// The static asset is grip-centred, with its long axis pointing toward the bas along local +Z.
			const FQuat Orientation = FRotationMatrix::MakeFromZY(BasRest - GripRest.GetLocation(),
				-FVector::ForwardVector).ToQuat();
			auto* Hurley = Attach(TEXT("PracticeHurley"), Shape, GripSocket,
				FTransform(Orientation, GripRest.GetLocation()), GripRest);
			Hurley->SetMaterialByName(TEXT("Ash"), HurlingVisuals::Tint(Hurler().BaseMaterial, Hurley, FColor(210, 178, 126)));
			Hurley->SetMaterialByName(TEXT("Tape"), HurlingVisuals::Tint(Hurler().BaseMaterial, Hurley, FColor(35, 38, 42)));
		}
		else
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("The practice hurley mesh is missing."));
		}
	}

	const FName HeadName(TEXT("head"));
	const int32 Head = Skeleton.FindBoneIndex(HeadName);
	if (Head == INDEX_NONE || Body->GetMaterialIndex(TEXT("Helmet")) != INDEX_NONE)
	{
		return;
	}
	const FTransform HeadRest = FAnimationRuntime::GetComponentSpaceTransformRefPose(Skeleton, Head);
	// Match the old props' +X facing axis to the skeletal mesh's +Y before attaching to the animated head.
	const FRotator Facing(0, 90, 0);
	const FVector Centre = HeadRest.GetLocation();
	if (UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Helmet")))
	{
		auto* Helmet = Attach(TEXT("PracticeHelmet"), Shape, HeadName,
			FTransform(Facing, Centre + FVector(0, -3, 10), FVector(.225, .21, .142)), HeadRest);
		Helmet->SetMaterialByName(TEXT("Helmet"), HurlingVisuals::Tint(Hurler().BaseMaterial, Helmet,
			SlotColour(TEXT("Helmet"), Hurler().IsHome(), Hurler().IsKeeper())));
		Helmet->SetMaterialByName(TEXT("HelmetTrim"), HurlingVisuals::Tint(Hurler().BaseMaterial, Helmet, FColor(33, 41, 52)));
	}
	if (UStaticMesh* Shape = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Grille")))
	{
		auto* Cage = Attach(TEXT("PracticeCage"), Shape, HeadName,
			FTransform(Facing, Centre + FVector(0, -2, 0), FVector(.213, .211, .195)), HeadRest);
		Cage->SetMaterialByName(TEXT("Steel"), HurlingVisuals::Tint(Hurler().BaseMaterial, Cage, FColor(137, 147, 151)));
	}
}
