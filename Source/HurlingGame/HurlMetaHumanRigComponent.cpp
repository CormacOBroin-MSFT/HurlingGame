#include "HurlMetaHumanRigComponent.h"

#include "Animation/AnimInstance.h"
#include "AnimationBudgetAllocatorParameters.h"
#include "AnimationRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HurlGASPRefCharacter.h"
#include "HurlerAnim.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.h"
#include "HurlingVenue.h"
#include "IAnimationBudgetAllocator.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "SkeletalMeshComponentBudgeted.h"

namespace
{
	// Driver (UE5 / UEFN Mannequin) mesh & AnimBP paths (automatically upgrades to Phase 3 ABP_Hurler_MM when present).
	constexpr const TCHAR* MHDriverMeshPkg =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin");
	constexpr const TCHAR* MHDriverMeshPath =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin.SKM_UEFN_Mannequin");
	constexpr const TCHAR* Phase3AnimBPPkgs[] = {
		TEXT("/Game/Ashfield/Anim/ABP_Hurler_MM"),
		TEXT("/Game/Ashfield/Hurler/ABP_Hurler_MM"),
	};
	constexpr const TCHAR* GaspDriverAnimBPPkg =
		TEXT("/Game/ThirdParty/GASP/ABP_GASP_CMC_Ref");
	constexpr const TCHAR* GaspDriverAnimBPClassPath =
		TEXT("/Game/ThirdParty/GASP/ABP_GASP_CMC_Ref.ABP_GASP_CMC_Ref_C");

	// MetaHuman body, retarget AnimBP, face, and fallback clothing paths.
	constexpr const TCHAR* DefaultMHBodyPath =
		TEXT("/Game/MetaHumans/Kellan/Male/Medium/NormalWeight/Body/m_med_nrw_body.m_med_nrw_body");
	constexpr const TCHAR* DefaultMHFacePath =
		TEXT("/Game/MetaHumans/Kellan/Face/Kellan_FaceMesh.Kellan_FaceMesh");
	constexpr const TCHAR* RigMHRetargetAnimBPPkg =
		TEXT("/Game/MetaHumans/ABP_MetaHuman_Retarget_Ref");
	constexpr const TCHAR* RigMHRetargetAnimBPClassPath =
		TEXT("/Game/MetaHumans/ABP_MetaHuman_Retarget_Ref.ABP_MetaHuman_Retarget_Ref_C");

	constexpr const TCHAR* FallbackTopPath =
		TEXT("/Game/MetaHumans/Common/Male/Medium/NormalWeight/Tops/Hoodie/Meshes/m_med_nrw_top_hoodie_nrm_High.m_med_nrw_top_hoodie_nrm_High");
	constexpr const TCHAR* FallbackBottomPath =
		TEXT("/Game/MetaHumans/Common/Male/Medium/NormalWeight/Bottoms/Cargopants/m_med_nrw_btm_cargopants_High.m_med_nrw_btm_cargopants_High");
	constexpr const TCHAR* FallbackShoesPath =
		TEXT("/Game/MetaHumans/Common/Male/Medium/NormalWeight/Shoes/RunningShoes/m_med_nrw_shs_runningshoes_High.m_med_nrw_shs_runningshoes_High");

	// Authored Phase 2.2 GAA kit & helmet assets (loaded automatically once imported by Worker 2A).
	constexpr const TCHAR* AuthoredKitPkg = TEXT("/Game/Ashfield/MetaHumanKit/SK_HurlerGAAKit");
	constexpr const TCHAR* AuthoredKitPath = TEXT("/Game/Ashfield/MetaHumanKit/SK_HurlerGAAKit.SK_HurlerGAAKit");
	constexpr const TCHAR* AuthoredBodySkinPkg = TEXT("/Game/Ashfield/MetaHumanKit/SK_HurlerBodySkin");
	constexpr const TCHAR* AuthoredBodySkinPath = TEXT("/Game/Ashfield/MetaHumanKit/SK_HurlerBodySkin.SK_HurlerBodySkin");
	constexpr const TCHAR* AuthoredKitMatPkg = TEXT("/Game/Ashfield/MetaHumanKit/M_HurlerGAAKit");
	constexpr const TCHAR* AuthoredKitMatPath = TEXT("/Game/Ashfield/MetaHumanKit/M_HurlerGAAKit.M_HurlerGAAKit");
	constexpr const TCHAR* AuthoredHelmetPkg = TEXT("/Game/Ashfield/MetaHumanKit/SM_HurlingHelmet_MH");
	constexpr const TCHAR* AuthoredHelmetPath = TEXT("/Game/Ashfield/MetaHumanKit/SM_HurlingHelmet_MH.SM_HurlingHelmet_MH");
	constexpr const TCHAR* TintMatPath = TEXT("/Game/Ashfield/Hurler/M_HurlerTint.M_HurlerTint");

	// Canonical Section 2.4 socket names.
	const FName SocketBallCarryL(TEXT("BallCarry_L"));
	const FName SocketHurleyGripR(TEXT("HurleyGrip_R"));
	const FName SocketHelmetMount(TEXT("HelmetMount"));
	const FName SocketHurleyBas(TEXT("Bas"));
	const FName SocketHurleyGripL(TEXT("GripL"));

	const FName BoneHead(TEXT("head"));
	const FName BoneHandL(TEXT("hand_l"));
	const FName BoneMiddleL(TEXT("middle_01_l"));
	const FName BoneHandR(TEXT("hand_r"));

	constexpr double BroadcastHeightThresholdCm = 450.0;
	constexpr double CloseupMaxDistanceCm = 1000.0;
	constexpr double CloseupLod0DistanceCm = 650.0;
	constexpr float BudgetEvalIntervalSec = 0.10f;
	constexpr float DistantAnimTickIntervalSec = 1.f / 30.f;

	template <typename TAsset>
	TAsset* LoadAssetIfExists(const TCHAR* PackageName, const TCHAR* ObjectPath)
	{
		if (!FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return LoadObject<TAsset>(nullptr, ObjectPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
	}

	template <typename TAsset>
	TAsset* LoadAssetQuiet(const TCHAR* ObjectPath)
	{
		return LoadObject<TAsset>(nullptr, ObjectPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
	}

	UClass* LoadDriverAnimClass()
	{
		for (const TCHAR* Pkg : Phase3AnimBPPkgs)
		{
			if (FPackageName::DoesPackageExist(Pkg))
			{
				const FString AssetName = FPackageName::GetLongPackageAssetName(Pkg);
				const FString ClsPath = FString::Printf(TEXT("%s.%s_C"), Pkg, *AssetName);
				if (UClass* Cls = StaticLoadClass(UAnimInstance::StaticClass(), nullptr, *ClsPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
				{
					return Cls;
				}
			}
		}
		if (FPackageName::DoesPackageExist(GaspDriverAnimBPPkg))
		{
			return StaticLoadClass(UAnimInstance::StaticClass(), nullptr, GaspDriverAnimBPClassPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
		}
		return nullptr;
	}

	bool IsValidFiniteTransform(const FTransform& Tx)
	{
		return Tx.IsValid() && !Tx.ContainsNaN()
			&& FMath::IsFinite(Tx.GetLocation().X)
			&& FMath::IsFinite(Tx.GetLocation().Y)
			&& FMath::IsFinite(Tx.GetLocation().Z);
	}

	void SetScalarParamIfPresent(UMaterialInstanceDynamic* MID, FName Name, float Value)
	{
		if (!MID)
		{
			return;
		}
		float Dummy = 0.f;
		if (MID->GetScalarParameterValue(FMaterialParameterInfo(Name), Dummy))
		{
			MID->SetScalarParameterValue(Name, Value);
		}
	}

	void SetVectorParamIfPresent(UMaterialInstanceDynamic* MID, FName Name, const FLinearColor& Value)
	{
		if (!MID)
		{
			return;
		}
		FLinearColor Dummy = FLinearColor::Black;
		if (MID->GetVectorParameterValue(FMaterialParameterInfo(Name), Dummy))
		{
			MID->SetVectorParameterValue(Name, Value);
		}
	}

	int32 ReadCloseupLODCount()
	{
		if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.CloseupLODCount")))
		{
			return FMath::Max(CVar->GetInt(), 0);
		}
		return 4;
	}

	int32 ReadForceLODOverride()
	{
		if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.ProtoForceLOD")))
		{
			return CVar->GetInt();
		}
		return -1;
	}
}

// -------------------------------------------------------------------------------------------------------------------
// UHurlMetaHumanRigComponent
// -------------------------------------------------------------------------------------------------------------------

UHurlMetaHumanRigComponent::UHurlMetaHumanRigComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	bAutoActivate = false;
}

bool UHurlMetaHumanRigComponent::ActivateMetaHumanRig(
	bool bInHomeTeam,
	bool bInKeeper,
	int32 InShirtNumber,
	int32 InMatchClub,
	int32 InArchetypeIndex,
	FColor InHelmetColor)
{
	ACharacter* OwnerChar = Cast<ACharacter>(GetOwner());
	if (!OwnerChar || !OwnerChar->GetMesh())
	{
		return false;
	}

	bHomeTeam = bInHomeTeam;
	bKeeper = bInKeeper;
	ShirtNumber = FMath::Clamp(InShirtNumber, 1, 99);
	MatchClub = InMatchClub;
	ArchetypeIndex = FMath::Clamp(InArchetypeIndex, 0, UHurlArchetypeAnimProfile::ArchetypeCount - 1);
	HelmetColor = InHelmetColor;

	PlayerProfile = FHurlMetaHumanRoster::Get().ResolvePlayer(bHomeTeam, ShirtNumber, ArchetypeIndex, MatchClub);
	ArchetypeData = UHurlArchetypeAnimProfile::GetDefaultProfile(PlayerProfile.ArchetypeIndex);
	if (PlayerProfile.bHasCustomHelmetColor)
	{
		HelmetColor = PlayerProfile.HelmetColorOverride;
	}

	if (!bComponentsSpawned)
	{
		SetupDriverMesh();
		SpawnRigComponents();
		bComponentsSpawned = true;
	}

	ApplyArchetypeAndGearTransforms();
	ApplyFaceVariation();
	ApplyKitMaterials();
	ApplyHelmetMaterials();
	ApplyHurleyMaterials();
	SetMudAndWear(MudAmount, GrassStainAmount, SweatAmount);

	if (!IsActive())
	{
		Super::Activate(true);
	}

	if (UWorld* WorldObj = GetWorld())
	{
		if (UHurlPerformanceBudgetSubsystem* BudgetSub = WorldObj->GetSubsystem<UHurlPerformanceBudgetSubsystem>())
		{
			BudgetSub->RegisterRig(this);
		}
	}

	return MetaHumanBody != nullptr && MetaHumanBody->GetSkeletalMeshAsset() != nullptr;
}

void UHurlMetaHumanRigComponent::RefreshAppearance(
	bool bInHomeTeam,
	bool bInKeeper,
	int32 InShirtNumber,
	int32 InMatchClub,
	int32 InArchetypeIndex,
	FColor InHelmetColor)
{
	if (!IsActive())
	{
		return;
	}

	bHomeTeam = bInHomeTeam;
	bKeeper = bInKeeper;
	ShirtNumber = FMath::Clamp(InShirtNumber, 1, 99);
	MatchClub = InMatchClub;
	ArchetypeIndex = FMath::Clamp(InArchetypeIndex, 0, UHurlArchetypeAnimProfile::ArchetypeCount - 1);
	HelmetColor = InHelmetColor;

	PlayerProfile = FHurlMetaHumanRoster::Get().ResolvePlayer(bHomeTeam, ShirtNumber, ArchetypeIndex, MatchClub);
	ArchetypeData = UHurlArchetypeAnimProfile::GetDefaultProfile(PlayerProfile.ArchetypeIndex);
	if (PlayerProfile.bHasCustomHelmetColor)
	{
		HelmetColor = PlayerProfile.HelmetColorOverride;
	}

	ApplyArchetypeAndGearTransforms();
	ApplyFaceVariation();
	ApplyKitMaterials();
	ApplyHelmetMaterials();
	ApplyHurleyMaterials();
	SetMudAndWear(MudAmount, GrassStainAmount, SweatAmount);
}

void UHurlMetaHumanRigComponent::SetupDriverMesh()
{
	ACharacter* OwnerChar = Cast<ACharacter>(GetOwner());
	USkeletalMeshComponent* DriverMesh = OwnerChar ? OwnerChar->GetMesh() : nullptr;
	if (!DriverMesh)
	{
		return;
	}

	DriverMesh->SetRelativeLocation(FVector(0.0, 0.0, -HurlingPractice::CapsuleHalfHeight));
	DriverMesh->SetRelativeRotation(FRotator(0.0, -90.0, 0.0));
	DriverMesh->SetVisibility(false, false);
	DriverMesh->SetCastShadow(false);
	DriverMesh->SetCastHiddenShadow(false);
	DriverMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	DriverMesh->bEnableUpdateRateOptimizations = false;

	if (USkeletalMesh* DriverAsset = LoadAssetIfExists<USkeletalMesh>(MHDriverMeshPkg, MHDriverMeshPath))
	{
		DriverMesh->SetSkeletalMesh(DriverAsset, true);
	}
	else
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("UHurlMetaHumanRigComponent: Missing driver mesh %s."), MHDriverMeshPath);
	}

	if (UClass* DriverAnimCls = LoadDriverAnimClass())
	{
		DriverMesh->SetAnimationMode(EAnimationMode::AnimationBlueprint);
		DriverMesh->SetAnimInstanceClass(DriverAnimCls);
	}
}

void UHurlMetaHumanRigComponent::SpawnRigComponents()
{
	ACharacter* OwnerChar = Cast<ACharacter>(GetOwner());
	USkeletalMeshComponent* DriverMesh = OwnerChar ? OwnerChar->GetMesh() : nullptr;
	if (!OwnerChar || !DriverMesh)
	{
		return;
	}

	auto InitSkelPart = [OwnerChar](USkeletalMeshComponent* Comp, USceneComponent* Parent, FName SocketName = NAME_None)
	{
		OwnerChar->AddInstanceComponent(Comp);
		Comp->SetupAttachment(Parent, SocketName);
		Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Comp->SetCanEverAffectNavigation(false);
		Comp->SetGenerateOverlapEvents(false);
		Comp->SetCastShadow(true);
		Comp->bEnableUpdateRateOptimizations = false;
		Comp->RegisterComponent();
	};

	auto InitStaticPart = [OwnerChar](UStaticMeshComponent* Comp, USceneComponent* Parent, FName SocketName)
	{
		OwnerChar->AddInstanceComponent(Comp);
		Comp->SetupAttachment(Parent, SocketName);
		Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Comp->SetCanEverAffectNavigation(false);
		Comp->SetGenerateOverlapEvents(false);
		Comp->SetCastShadow(true);
		Comp->RegisterComponent();
	};

	// 1. MetaHuman Body (budgeted skeletal mesh running ABP_MetaHuman_Retarget_Ref from DriverMesh parent).
	MetaHumanBody = NewObject<USkeletalMeshComponentBudgeted>(OwnerChar, TEXT("MetaHumanBody"));
	MetaHumanBody->SetAutoRegisterWithBudgetAllocator(false);
	MetaHumanBody->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	MetaHumanBody->bCastCapsuleDirectShadow = true;
	MetaHumanBody->bCastCapsuleIndirectShadow = true;
	MetaHumanBody->CapsuleIndirectShadowMinVisibility = 0.18f;
	InitSkelPart(MetaHumanBody, DriverMesh);

	USkeletalMesh* BodyAsset = nullptr;
	if (!PlayerProfile.BodyMeshPath.IsEmpty())
	{
		BodyAsset = LoadAssetQuiet<USkeletalMesh>(*PlayerProfile.BodyMeshPath);
	}
	if (!BodyAsset)
	{
		BodyAsset = LoadAssetQuiet<USkeletalMesh>(DefaultMHBodyPath);
	}
	if (BodyAsset)
	{
		MetaHumanBody->SetSkeletalMesh(BodyAsset, true);
	}
	if (FPackageName::DoesPackageExist(RigMHRetargetAnimBPPkg))
	{
		if (UClass* RetargetCls = StaticLoadClass(
			UAnimInstance::StaticClass(), nullptr, RigMHRetargetAnimBPClassPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			MetaHumanBody->SetAnimationMode(EAnimationMode::AnimationBlueprint);
			MetaHumanBody->SetAnimInstanceClass(RetargetCls);
		}
	}
	MetaHumanBody->AddTickPrerequisiteComponent(DriverMesh);

	// 2. MetaHuman Face (leader-posed to MetaHumanBody; zero hair grooms under helmet).
	MetaHumanFace = NewObject<USkeletalMeshComponent>(OwnerChar, TEXT("MetaHumanFace"));
	InitSkelPart(MetaHumanFace, MetaHumanBody);
	USkeletalMesh* FaceAsset = nullptr;
	if (!PlayerProfile.FaceMeshPath.IsEmpty())
	{
		FaceAsset = LoadAssetQuiet<USkeletalMesh>(*PlayerProfile.FaceMeshPath);
	}
	if (!FaceAsset)
	{
		FaceAsset = LoadAssetQuiet<USkeletalMesh>(DefaultMHFacePath);
	}
	if (FaceAsset)
	{
		MetaHumanFace->SetSkeletalMesh(FaceAsset, true);
		MetaHumanFace->SetLeaderPoseComponent(MetaHumanBody, true);
	}

	// 3. KitMesh: prefer authored SK_HurlerGAAKit, else graceful fallback to MetaHuman clothing meshes.
	KitMesh = NewObject<USkeletalMeshComponent>(OwnerChar, TEXT("MetaHumanKit"));
	InitSkelPart(KitMesh, MetaHumanBody);
	if (USkeletalMesh* AuthoredKit = LoadAssetIfExists<USkeletalMesh>(AuthoredKitPkg, AuthoredKitPath))
	{
		bUsingAuthoredGAAKit = true;
		KitMesh->SetSkeletalMesh(AuthoredKit, true);
		KitMesh->SetLeaderPoseComponent(MetaHumanBody, true);
		if (USkeletalMesh* BodySkinAsset = LoadAssetIfExists<USkeletalMesh>(AuthoredBodySkinPkg, AuthoredBodySkinPath))
		{
			BodySkinMesh = NewObject<USkeletalMeshComponent>(OwnerChar, TEXT("MetaHumanBodySkin"));
			InitSkelPart(BodySkinMesh, MetaHumanBody);
			BodySkinMesh->SetSkeletalMesh(BodySkinAsset, true);
			BodySkinMesh->SetLeaderPoseComponent(MetaHumanBody, true);
		}
	}
	else
	{
		bUsingAuthoredGAAKit = false;
		if (USkeletalMesh* TopAsset = LoadAssetQuiet<USkeletalMesh>(FallbackTopPath))
		{
			KitMesh->SetSkeletalMesh(TopAsset, true);
			KitMesh->SetLeaderPoseComponent(MetaHumanBody, true);
		}
		FallbackBottomMesh = NewObject<USkeletalMeshComponent>(OwnerChar, TEXT("MetaHumanFallbackBottom"));
		InitSkelPart(FallbackBottomMesh, MetaHumanBody);
		if (USkeletalMesh* BottomAsset = LoadAssetQuiet<USkeletalMesh>(FallbackBottomPath))
		{
			FallbackBottomMesh->SetSkeletalMesh(BottomAsset, true);
			FallbackBottomMesh->SetLeaderPoseComponent(MetaHumanBody, true);
		}
		FallbackShoesMesh = NewObject<USkeletalMeshComponent>(OwnerChar, TEXT("MetaHumanFallbackShoes"));
		InitSkelPart(FallbackShoesMesh, MetaHumanBody);
		if (USkeletalMesh* ShoesAsset = LoadAssetQuiet<USkeletalMesh>(FallbackShoesPath))
		{
			FallbackShoesMesh->SetSkeletalMesh(ShoesAsset, true);
			FallbackShoesMesh->SetLeaderPoseComponent(MetaHumanBody, true);
		}
	}

	// 4. HelmetMesh: prefer authored SM_HurlingHelmet_MH on HelmetMount socket (fallback SM_Helmet + SM_Grille on head).
	const bool bHasHelmetSocket = MetaHumanBody->DoesSocketExist(SocketHelmetMount);
	const FName HelmetAttachTarget = bHasHelmetSocket ? SocketHelmetMount : BoneHead;
	HelmetMesh = NewObject<UStaticMeshComponent>(OwnerChar, TEXT("MetaHumanHelmet"));
	InitStaticPart(HelmetMesh, MetaHumanBody, HelmetAttachTarget);

	if (UStaticMesh* AuthoredHelmet = LoadAssetIfExists<UStaticMesh>(AuthoredHelmetPkg, AuthoredHelmetPath))
	{
		bUsingAuthoredHelmet = true;
		HelmetMesh->SetStaticMesh(AuthoredHelmet);
	}
	else
	{
		bUsingAuthoredHelmet = false;
		if (UStaticMesh* FallbackHelmet = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Helmet")))
		{
			HelmetMesh->SetStaticMesh(FallbackHelmet);
		}
		GrilleMesh = NewObject<UStaticMeshComponent>(OwnerChar, TEXT("MetaHumanGrille"));
		InitStaticPart(GrilleMesh, MetaHumanBody, HelmetAttachTarget);
		if (UStaticMesh* FallbackGrille = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Grille")))
		{
			GrilleMesh->SetStaticMesh(FallbackGrille);
		}
	}

	// 5. HurleyMesh: SM_AshfieldHurley attached to HurleyGrip_R socket (fallback hand_r), isotropic length scaling.
	const bool bHasGripSocket = MetaHumanBody->DoesSocketExist(SocketHurleyGripR);
	const FName HurleyAttachTarget = bHasGripSocket ? SocketHurleyGripR : BoneHandR;
	HurleyMesh = NewObject<UStaticMeshComponent>(OwnerChar, TEXT("MetaHumanHurley"));
	HurleyMesh->SetAbsolute(false, false, true);
	InitStaticPart(HurleyMesh, MetaHumanBody, HurleyAttachTarget);
	if (UStaticMesh* HurleyAsset = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Hurler"), TEXT("SM_AshfieldHurley")))
	{
		HurleyMesh->SetStaticMesh(HurleyAsset);
	}
}

void UHurlMetaHumanRigComponent::ApplyArchetypeAndGearTransforms()
{
	if (!MetaHumanBody)
	{
		return;
	}

	// Apply subtle archetype body proportion scale on MetaHumanBody.
	MetaHumanBody->SetRelativeLocation(FVector::ZeroVector);
	MetaHumanBody->SetRelativeRotation(FRotator::ZeroRotator);
	MetaHumanBody->SetRelativeScale3D(PlayerProfile.GetBodyScale3D());

	const USkeletalMesh* BodyAsset = MetaHumanBody->GetSkeletalMeshAsset();
	if (!BodyAsset)
	{
		return;
	}

	const FReferenceSkeleton& RefSkel = BodyAsset->GetRefSkeleton();

	// Seat helmet cleanly above eyebrows when falling back to head bone; identity when using authored HelmetMount socket.
	if (HelmetMesh)
	{
		if (MetaHumanBody->DoesSocketExist(SocketHelmetMount))
		{
			HelmetMesh->SetRelativeTransform(FTransform::Identity);
			if (GrilleMesh)
			{
				GrilleMesh->SetRelativeTransform(FTransform::Identity);
			}
		}
		else
		{
			const int32 HeadIdx = RefSkel.FindBoneIndex(BoneHead);
			if (HeadIdx != INDEX_NONE)
			{
				const FTransform HeadRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, HeadIdx);
				const FVector HeadLoc = HeadRef.GetLocation();
				const FRotator Facing(0.0, 90.0, 0.0);
				if (bUsingAuthoredHelmet)
				{
					const FTransform WorldRest(FQuat::Identity, HeadLoc + FVector(0.0, 0.0, 6.0), FVector::OneVector);
					HelmetMesh->SetRelativeTransform(WorldRest.GetRelativeTransform(HeadRef));
				}
				else
				{
					const FTransform HelmetRest(Facing, HeadLoc + FVector(0.0, -2.2, 13.0), FVector(0.232, 0.218, 0.146));
					HelmetMesh->SetRelativeTransform(HelmetRest.GetRelativeTransform(HeadRef));
					if (GrilleMesh)
					{
						const FTransform GrilleRest(Facing, HeadLoc + FVector(0.0, -1.2, 2.2), FVector(0.218, 0.215, 0.195));
						GrilleMesh->SetRelativeTransform(GrilleRest.GetRelativeTransform(HeadRef));
					}
				}
			}
		}
	}

	// Seat hurley in right hand at per-player scaled length (81-91 cm / 88 cm reference).
	if (HurleyMesh)
	{
		const float HurleyScale = PlayerProfile.GetHurleyScale();
		if (MetaHumanBody->DoesSocketExist(SocketHurleyGripR))
		{
			HurleyMesh->SetRelativeLocationAndRotation(FVector::ZeroVector, FQuat::Identity);
			HurleyMesh->SetRelativeScale3D(FVector(HurleyScale));
		}
		else
		{
			const int32 HandRIdx = RefSkel.FindBoneIndex(BoneHandR);
			if (HandRIdx != INDEX_NONE)
			{
				const FTransform HandRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, HandRIdx);
				// Natural forward-down athletic carry (~25 deg below horizontal in component space; +Y is forward).
				const FVector ShaftDir = FVector(0.08, 0.90, -0.43).GetSafeNormal();
				const FQuat HurleyRot = FRotationMatrix::MakeFromZY(ShaftDir, -FVector::ForwardVector).ToQuat();
				const FTransform WorldRest(HurleyRot, HandRef.GetLocation() + FVector(0.0, 2.5, -2.0), FVector::OneVector);
				const FTransform Rel = WorldRest.GetRelativeTransform(HandRef);
				HurleyMesh->SetRelativeLocationAndRotation(Rel.GetLocation(), Rel.GetRotation());
				HurleyMesh->SetRelativeScale3D(FVector(HurleyScale));
			}
		}
	}
}

void UHurlMetaHumanRigComponent::ApplyFaceVariation()
{
	FaceSkinMIDs.Reset();
	FaceEyeMIDs.Reset();

	const auto ApplySkinVariationToMesh = [this](USkeletalMeshComponent* MeshComp, bool bIncludeEyes)
	{
		if (!MeshComp || !MeshComp->GetSkeletalMeshAsset())
		{
			return;
		}
		const int32 NumMats = MeshComp->GetNumMaterials();
		for (int32 Idx = 0; Idx < NumMats; ++Idx)
		{
			UMaterialInterface* Mat = MeshComp->GetMaterial(Idx);
			if (!Mat)
			{
				continue;
			}
			const FString MatName = Mat->GetName();
			const bool bIsEye = bIncludeEyes
				&& MatName.Contains(TEXT("MetaHumanEye"), ESearchCase::IgnoreCase)
				&& !MatName.Contains(TEXT("Occlusion"), ESearchCase::IgnoreCase)
				&& !MatName.Contains(TEXT("Lash"), ESearchCase::IgnoreCase);
			const bool bIsSkin = MatName.Contains(TEXT("HeadSynthesized"), ESearchCase::IgnoreCase)
				|| MatName.Contains(TEXT("BodySynthesized"), ESearchCase::IgnoreCase)
				|| MatName.Contains(TEXT("MetaHumanSkin"), ESearchCase::IgnoreCase);

			if (bIsSkin)
			{
				UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Mat);
				if (!MID)
				{
					MID = MeshComp->CreateDynamicMaterialInstance(Idx, Mat);
				}
				if (MID)
				{
					// Remap Kellan's dark-brown baked skin albedo (melanin ~0.80) across the full roster melanin range
					// (0.08 fair Irish -> 0.45 olive -> 0.80 deep warm) while preserving pores, normals, and SSS.
					const float M = FMath::Clamp(PlayerProfile.Melanin, 0.06f, 0.90f);
					const float FairT = FMath::Clamp((0.80f - M) / 0.72f, 0.0f, 1.0f);
					const float FairCurve = FMath::Pow(FairT, 1.35f);

					// Linear RGB lift: dark skin has steeper R:G:B ratio (~4:1.7:1) than fair skin (~2.2:1.4:1),
					// so lift G and B proportionally more as Melanin drops to avoid orange/saturated skin.
					const float StubbleDarken = 1.0f - PlayerProfile.StubbleAmount * 0.04f;
					const float BaseBright = FMath::Lerp(0.95f, 4.90f, FairCurve) * StubbleDarken;
					FLinearColor ToneCorrect(
						FMath::Lerp(1.00f, 1.00f, FairCurve),
						FMath::Lerp(1.00f, 1.34f, FairCurve),
						FMath::Lerp(1.00f, 1.68f, FairCurve),
						1.0f);

					if (PlayerProfile.Undertone.Contains(TEXT("cool_rosy"), ESearchCase::IgnoreCase))
					{
						ToneCorrect.R *= 1.06f; ToneCorrect.G *= 0.98f; ToneCorrect.B *= 1.05f;
					}
					else if (PlayerProfile.Undertone.Contains(TEXT("ruddy"), ESearchCase::IgnoreCase))
					{
						ToneCorrect.R *= 1.09f; ToneCorrect.G *= 0.93f; ToneCorrect.B *= 0.92f;
					}
					else if (PlayerProfile.Undertone.Contains(TEXT("warm_fair"), ESearchCase::IgnoreCase)
						|| PlayerProfile.Undertone.Contains(TEXT("warm_golden"), ESearchCase::IgnoreCase))
					{
						ToneCorrect.R *= 1.03f; ToneCorrect.G *= 1.01f; ToneCorrect.B *= 0.91f;
					}
					else if (PlayerProfile.Undertone.Contains(TEXT("olive"), ESearchCase::IgnoreCase))
					{
						ToneCorrect.R *= 0.96f; ToneCorrect.G *= 1.03f; ToneCorrect.B *= 0.88f;
					}
					else if (PlayerProfile.Undertone.Contains(TEXT("bronze"), ESearchCase::IgnoreCase))
					{
						ToneCorrect.R *= 1.04f; ToneCorrect.G *= 0.97f; ToneCorrect.B *= 0.86f;
					}

					const float BaseMinRough = FMath::Lerp(0.32f, 0.46f, PlayerProfile.AgeFactor);
					const float BaseMaxRough = FMath::Lerp(0.58f, 0.74f, PlayerProfile.AgeFactor);
					const float CavityPower = FMath::Lerp(0.85f, 1.25f, FMath::Max(PlayerProfile.AgeFactor, PlayerProfile.StubbleAmount));

					SetScalarParamIfPresent(MID, TEXT("BaseColor_Brightness"), BaseBright);
					SetVectorParamIfPresent(MID, TEXT("BaseColor_ColorCorrect"), ToneCorrect);
					SetScalarParamIfPresent(MID, TEXT("MinRoughness"), BaseMinRough);
					SetScalarParamIfPresent(MID, TEXT("MaxRoughness"), BaseMaxRough);
					SetScalarParamIfPresent(MID, TEXT("CavityMapPower"), CavityPower);
					SetVectorParamIfPresent(MID, TEXT("Color"), ToneCorrect * BaseBright);
					FaceSkinMIDs.Add(MID);
				}
			}
			else if (bIsEye)
			{
				UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Mat);
				if (!MID)
				{
					MID = MeshComp->CreateDynamicMaterialInstance(Idx, Mat);
				}
				if (MID)
				{
					SetScalarParamIfPresent(MID, TEXT("IrisColor1U"), PlayerProfile.IrisU);
					SetScalarParamIfPresent(MID, TEXT("IrisColor1V"), PlayerProfile.IrisV);
					SetScalarParamIfPresent(MID, TEXT("IrisColor2U"), FMath::Clamp(PlayerProfile.IrisU + 0.06f, 0.02f, 0.98f));
					SetScalarParamIfPresent(MID, TEXT("IrisColor2V"), FMath::Clamp(PlayerProfile.IrisV + 0.04f, 0.02f, 0.98f));
					SetScalarParamIfPresent(MID, TEXT("IrisBrightness"), PlayerProfile.IrisBrightness);
					SetScalarParamIfPresent(MID, TEXT("IrisColorBalance"), 0.5f);
					FaceEyeMIDs.Add(MID);
				}
			}
		}
	};

	ApplySkinVariationToMesh(MetaHumanFace, /*bIncludeEyes=*/true);
	ApplySkinVariationToMesh(MetaHumanBody, /*bIncludeEyes=*/false);
	ApplySkinVariationToMesh(BodySkinMesh, /*bIncludeEyes=*/false);
}

void UHurlMetaHumanRigComponent::ApplyKitMaterials()
{
	KitMIDs.Reset();

	const HurlingMatch::FClub* Club = (MatchClub != INDEX_NONE && MatchClub >= 0 && MatchClub < static_cast<int32>(UE_ARRAY_COUNT(HurlingMatch::Clubs)))
		? &HurlingMatch::Clubs[MatchClub]
		: nullptr;

	FColor JerseyColor = Club ? Club->Jersey : (bHomeTeam ? FColor(33, 99, 123) : FColor(154, 43, 35));
	const FColor SecondaryAccent = Club ? Club->Trim : (bHomeTeam ? FColor(242, 170, 39) : FColor(236, 220, 184));
	if (bKeeper)
	{
		JerseyColor = Club
			? (bHomeTeam ? FColor(28, 143, 125) : FColor(206, 116, 35))
			: FColor(78, 47, 150);
	}

	const FColor ShortsColor = bHomeTeam ? FColor(236, 238, 232) : FColor(26, 30, 38);
	const FColor SocksColor = bHomeTeam ? JerseyColor : SecondaryAccent;
	const FColor BootColor(24, 28, 34);

	const FLinearColor PrimaryLin = FLinearColor::FromSRGBColor(JerseyColor);
	const FLinearColor SecondaryLin = FLinearColor::FromSRGBColor(SecondaryAccent);
	const FLinearColor ShortsLin = FLinearColor::FromSRGBColor(ShortsColor);
	const FLinearColor SocksLin = FLinearColor::FromSRGBColor(SocksColor);
	const FLinearColor BootLin = FLinearColor::FromSRGBColor(BootColor);

	const float DigitA = ShirtNumber >= 10 ? static_cast<float>(ShirtNumber / 10) : -1.f;
	const float DigitB = static_cast<float>(ShirtNumber % 10);

	UMaterialInterface* TintBase = LoadAssetQuiet<UMaterialInterface>(TintMatPath);

	if (bUsingAuthoredGAAKit && KitMesh && KitMesh->GetSkeletalMeshAsset())
	{
		UMaterialInterface* KitMaster = LoadAssetIfExists<UMaterialInterface>(AuthoredKitMatPkg, AuthoredKitMatPath);
		const TArray<FName> SlotNames = KitMesh->GetMaterialSlotNames();
		const int32 NumSlots = FMath::Max(SlotNames.Num(), KitMesh->GetNumMaterials());
		for (int32 Idx = 0; Idx < NumSlots; ++Idx)
		{
			const FString SlotStr = SlotNames.IsValidIndex(Idx) ? SlotNames[Idx].ToString() : FString();
			UMaterialInterface* BaseMat = KitMesh->GetMaterial(Idx);
			if (!BaseMat || !BaseMat->GetPathName().StartsWith(TEXT("/Game/Ashfield/")))
			{
				BaseMat = KitMaster ? KitMaster : TintBase;
			}
			if (!BaseMat)
			{
				continue;
			}
			UMaterialInstanceDynamic* MID = KitMesh->CreateDynamicMaterialInstance(Idx, BaseMat);
			if (!MID)
			{
				continue;
			}

			FLinearColor SlotFallback = PrimaryLin;
			if (SlotStr.Contains(TEXT("Short"), ESearchCase::IgnoreCase))
			{
				SlotFallback = ShortsLin;
			}
			else if (SlotStr.Contains(TEXT("Sock"), ESearchCase::IgnoreCase))
			{
				SlotFallback = SocksLin;
			}
			else if (SlotStr.Contains(TEXT("Boot"), ESearchCase::IgnoreCase) || SlotStr.Contains(TEXT("Shoe"), ESearchCase::IgnoreCase))
			{
				SlotFallback = BootLin;
			}
			else if (SlotStr.Contains(TEXT("Trim"), ESearchCase::IgnoreCase) || SlotStr.Contains(TEXT("Hoop"), ESearchCase::IgnoreCase))
			{
				SlotFallback = SecondaryLin;
			}

			MID->SetVectorParameterValue(TEXT("Color"), SlotFallback);
			MID->SetVectorParameterValue(TEXT("PrimaryColor"), PrimaryLin);
			MID->SetVectorParameterValue(TEXT("SecondaryColor"), SecondaryLin);
			MID->SetVectorParameterValue(TEXT("HoopColor"), SecondaryLin);
			MID->SetVectorParameterValue(TEXT("TrimColor"), SecondaryLin);
			MID->SetVectorParameterValue(TEXT("ShortsColor"), ShortsLin);
			MID->SetVectorParameterValue(TEXT("SocksColor"), SocksLin);
			MID->SetScalarParameterValue(TEXT("ShirtNumber"), static_cast<float>(ShirtNumber));
			MID->SetScalarParameterValue(TEXT("NumberIndex"), static_cast<float>(ShirtNumber));
			MID->SetScalarParameterValue(TEXT("DigitA"), DigitA);
			MID->SetScalarParameterValue(TEXT("DigitB"), DigitB);
			MID->SetScalarParameterValue(TEXT("MudAmount"), MudAmount);
			MID->SetScalarParameterValue(TEXT("GrassStainAmount"), GrassStainAmount);
			MID->SetScalarParameterValue(TEXT("SweatAmount"), SweatAmount);
			KitMIDs.Add(MID);
		}
		return;
	}

	// Graceful fallback: tint MetaHuman clothing meshes (hoodie/cargopants/runningshoes) via M_HurlerTint.
	if (!TintBase)
	{
		return;
	}

	auto TintFallbackMesh = [this, TintBase, PrimaryLin, SecondaryLin, DigitA, DigitB](USkeletalMeshComponent* Comp, const FLinearColor& MainColor)
	{
		if (!Comp || !Comp->GetSkeletalMeshAsset())
		{
			return;
		}
		const int32 NumMats = FMath::Max(Comp->GetNumMaterials(), 1);
		for (int32 Slot = 0; Slot < NumMats; ++Slot)
		{
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(TintBase, Comp);
			if (!MID)
			{
				continue;
			}
			MID->SetVectorParameterValue(TEXT("Color"), MainColor);
			MID->SetVectorParameterValue(TEXT("PrimaryColor"), PrimaryLin);
			MID->SetVectorParameterValue(TEXT("SecondaryColor"), SecondaryLin);
			MID->SetVectorParameterValue(TEXT("HoopColor"), SecondaryLin);
			MID->SetScalarParameterValue(TEXT("ShirtNumber"), static_cast<float>(ShirtNumber));
			MID->SetScalarParameterValue(TEXT("DigitA"), DigitA);
			MID->SetScalarParameterValue(TEXT("DigitB"), DigitB);
			MID->SetScalarParameterValue(TEXT("MudAmount"), MudAmount);
			MID->SetScalarParameterValue(TEXT("GrassStainAmount"), GrassStainAmount);
			MID->SetScalarParameterValue(TEXT("SweatAmount"), SweatAmount);
			Comp->SetMaterial(Slot, MID);
			KitMIDs.Add(MID);
		}
	};

	TintFallbackMesh(KitMesh, PrimaryLin);
	TintFallbackMesh(FallbackBottomMesh, ShortsLin);
	TintFallbackMesh(FallbackShoesMesh, BootLin);
}

void UHurlMetaHumanRigComponent::ApplyHelmetMaterials()
{
	HelmetMIDs.Reset();
	UMaterialInterface* TintBase = LoadAssetQuiet<UMaterialInterface>(TintMatPath);
	const FLinearColor ShellLin = FLinearColor::FromSRGBColor(HelmetColor);
	const FLinearColor TrimLin = FLinearColor::FromSRGBColor(FColor(28, 34, 42));
	const FLinearColor SteelLin = FLinearColor::FromSRGBColor(FColor(152, 162, 168));

	if (HelmetMesh && HelmetMesh->GetStaticMesh())
	{
		const TArray<FName> SlotNames = HelmetMesh->GetMaterialSlotNames();
		for (int32 Idx = 0; Idx < SlotNames.Num(); ++Idx)
		{
			const FString SlotStr = SlotNames[Idx].ToString();
			UMaterialInterface* BaseMat = HelmetMesh->GetMaterial(Idx);
			if (!BaseMat || !BaseMat->GetPathName().StartsWith(TEXT("/Game/Ashfield/")))
			{
				if (SlotStr.Contains(TEXT("Cage"), ESearchCase::IgnoreCase) || SlotStr.Contains(TEXT("Grille"), ESearchCase::IgnoreCase) || SlotStr.Contains(TEXT("Steel"), ESearchCase::IgnoreCase))
				{
					BaseMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_Cage"));
				}
				else if (SlotStr.Contains(TEXT("Trim"), ESearchCase::IgnoreCase))
				{
					BaseMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_HelmetTrim"));
				}
				else
				{
					BaseMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_Helmet"));
				}
				if (!BaseMat)
				{
					BaseMat = TintBase;
				}
			}
			if (!BaseMat)
			{
				continue;
			}
			UMaterialInstanceDynamic* MID = HelmetMesh->CreateDynamicMaterialInstance(Idx, BaseMat);
			if (MID)
			{
				const FLinearColor SlotCol = (SlotStr.Contains(TEXT("Cage"), ESearchCase::IgnoreCase) || SlotStr.Contains(TEXT("Grille"), ESearchCase::IgnoreCase) || SlotStr.Contains(TEXT("Steel"), ESearchCase::IgnoreCase))
					? SteelLin
					: SlotStr.Contains(TEXT("Trim"), ESearchCase::IgnoreCase) ? TrimLin : ShellLin;
				MID->SetVectorParameterValue(TEXT("Color"), SlotCol);
				MID->SetVectorParameterValue(TEXT("PrimaryColor"), ShellLin);
				MID->SetVectorParameterValue(TEXT("HelmetColor"), ShellLin);
				HelmetMIDs.Add(MID);
			}
		}
	}

	if (GrilleMesh && GrilleMesh->GetStaticMesh() && TintBase)
	{
		UMaterialInterface* CageMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_Cage"));
		UMaterialInterface* UseMat = CageMat ? CageMat : TintBase;
		const int32 NumSlots = FMath::Max(GrilleMesh->GetNumMaterials(), 1);
		for (int32 Idx = 0; Idx < NumSlots; ++Idx)
		{
			if (UMaterialInstanceDynamic* MID = GrilleMesh->CreateDynamicMaterialInstance(Idx, UseMat))
			{
				MID->SetVectorParameterValue(TEXT("Color"), SteelLin);
				HelmetMIDs.Add(MID);
			}
		}
	}
}

void UHurlMetaHumanRigComponent::ApplyHurleyMaterials()
{
	if (!HurleyMesh || !HurleyMesh->GetStaticMesh())
	{
		return;
	}
	UMaterialInterface* TintBase = LoadAssetQuiet<UMaterialInterface>(TintMatPath);
	const TArray<FName> SlotNames = HurleyMesh->GetMaterialSlotNames();
	for (int32 Idx = 0; Idx < SlotNames.Num(); ++Idx)
	{
		const FString SlotStr = SlotNames[Idx].ToString();
		UMaterialInterface* Surface = nullptr;
		FColor FallbackCol(214, 182, 128);
		if (SlotStr.Contains(TEXT("Grip"), ESearchCase::IgnoreCase) || SlotStr.Contains(TEXT("Tape"), ESearchCase::IgnoreCase))
		{
			Surface = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("MetaHumanKit"), TEXT("MI_Hurley_Tape"));
			if (!Surface) { Surface = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_HurleyGrip")); }
			FallbackCol = FColor(34, 38, 42);
		}
		else if (SlotStr.Contains(TEXT("Band"), ESearchCase::IgnoreCase))
		{
			Surface = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("MetaHumanKit"), TEXT("MI_Hurley_Band"));
			if (!Surface) { Surface = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_HurleyBand")); }
			FallbackCol = FColor(156, 164, 170);
		}
		else
		{
			Surface = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("MetaHumanKit"), TEXT("MI_Hurley_Ash"));
			if (!Surface) { Surface = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Hurler/Surfaces"), TEXT("MI_Hurler_Hurley")); }
			FallbackCol = FColor(214, 182, 128);
		}
		UMaterialInterface* UseMat = Surface ? Surface : TintBase;
		if (UseMat)
		{
			if (UMaterialInstanceDynamic* MID = HurleyMesh->CreateDynamicMaterialInstance(Idx, UseMat))
			{
				MID->SetVectorParameterValue(TEXT("Color"), FLinearColor::FromSRGBColor(FallbackCol));
			}
		}
	}
}

void UHurlMetaHumanRigComponent::SetMudAndWear(float Mud, float Grass, float Sweat)
{
	MudAmount = FMath::Clamp(Mud, 0.f, 1.f);
	GrassStainAmount = FMath::Clamp(Grass, 0.f, 1.f);
	SweatAmount = FMath::Clamp(Sweat, 0.f, 1.f);

	for (UMaterialInstanceDynamic* MID : KitMIDs)
	{
		if (IsValid(MID))
		{
			MID->SetScalarParameterValue(TEXT("MudAmount"), MudAmount);
			MID->SetScalarParameterValue(TEXT("GrassStainAmount"), GrassStainAmount);
			MID->SetScalarParameterValue(TEXT("SweatAmount"), SweatAmount);
		}
	}

	const float BaseMinRough = FMath::Lerp(0.30f, 0.44f, PlayerProfile.AgeFactor);
	const float SweatMinRough = FMath::Clamp(BaseMinRough - SweatAmount * 0.14f, 0.14f, 0.55f);
	const float SweatSpecMult = 1.0f + SweatAmount * 0.35f;
	for (UMaterialInstanceDynamic* MID : FaceSkinMIDs)
	{
		if (IsValid(MID))
		{
			SetScalarParamIfPresent(MID, TEXT("MinRoughness"), SweatMinRough);
			SetScalarParamIfPresent(MID, TEXT("SpecMult"), SweatSpecMult);
			SetScalarParamIfPresent(MID, TEXT("SweatAmount"), SweatAmount);
		}
	}
}

bool UHurlMetaHumanRigComponent::GetBallCarrySocketTransform(FTransform& OutTransform) const
{
	if (!IsActive() || !MetaHumanBody || !MetaHumanBody->GetSkeletalMeshAsset())
	{
		return false;
	}

	if (MetaHumanBody->DoesSocketExist(SocketBallCarryL))
	{
		OutTransform = MetaHumanBody->GetSocketTransform(SocketBallCarryL, RTS_World);
		return IsValidFiniteTransform(OutTransform);
	}

	if (MetaHumanBody->GetBoneIndex(BoneHandL) != INDEX_NONE)
	{
		const FTransform HandWorld = MetaHumanBody->GetSocketTransform(BoneHandL, RTS_World);
		FVector PalmLoc = HandWorld.GetLocation();
		if (MetaHumanBody->GetBoneIndex(BoneMiddleL) != INDEX_NONE)
		{
			const FVector KnuckleWorld = MetaHumanBody->GetSocketLocation(BoneMiddleL);
			// Palm centre sits halfway between wrist (hand_l) and middle knuckle, offset ~3 cm toward the cup of the hand.
			const FVector AlongHand = (KnuckleWorld - PalmLoc).GetSafeNormal();
			FVector CupDir = FVector::CrossProduct(AlongHand, FVector::UpVector).GetSafeNormal();
			if (CupDir.IsNearlyZero())
			{
				CupDir = HandWorld.GetUnitAxis(EAxis::Y);
			}
			// Bias inward toward the body chest centre so the sliotar rests in the palm cup.
			if (const AActor* OwnerActor = GetOwner())
			{
				const FVector ToChest = (OwnerActor->GetActorLocation() + FVector(0.0, 0.0, 28.0)) - PalmLoc;
				if (FVector::DotProduct(CupDir, ToChest) < 0.0)
				{
					CupDir = -CupDir;
				}
			}
			PalmLoc = FMath::Lerp(PalmLoc, KnuckleWorld, 0.55) + CupDir * 3.0;
		}
		else
		{
			PalmLoc += HandWorld.TransformVectorNoScale(FVector(0.0, 3.0, 0.0));
		}
		OutTransform = FTransform(HandWorld.GetRotation(), PalmLoc, FVector::OneVector);
		return IsValidFiniteTransform(OutTransform);
	}

	return false;
}

bool UHurlMetaHumanRigComponent::GetHurleyGripRSocketTransform(FTransform& OutTransform) const
{
	if (!IsActive() || !MetaHumanBody || !MetaHumanBody->GetSkeletalMeshAsset())
	{
		return false;
	}

	if (MetaHumanBody->DoesSocketExist(SocketHurleyGripR))
	{
		OutTransform = MetaHumanBody->GetSocketTransform(SocketHurleyGripR, RTS_World);
		return IsValidFiniteTransform(OutTransform);
	}

	if (HurleyMesh && HurleyMesh->GetStaticMesh())
	{
		// SM_AshfieldHurley's local origin IS the right-hand grip centre.
		const FTransform HurleyWorld = HurleyMesh->GetComponentTransform();
		OutTransform = FTransform(HurleyWorld.GetRotation(), HurleyWorld.GetLocation(), FVector::OneVector);
		return IsValidFiniteTransform(OutTransform);
	}

	if (MetaHumanBody->GetBoneIndex(BoneHandR) != INDEX_NONE)
	{
		OutTransform = MetaHumanBody->GetSocketTransform(BoneHandR, RTS_World);
		return IsValidFiniteTransform(OutTransform);
	}

	return false;
}

bool UHurlMetaHumanRigComponent::GetHurleyBasSocketTransform(FTransform& OutTransform) const
{
	if (!IsActive() || !HurleyMesh || !HurleyMesh->GetStaticMesh())
	{
		return false;
	}

	// Compose from MetaHumanBody's freshly finalized bone transform so SnapBallToHand (which fires inside
	// OnBoneTransformsFinalizedDelegate BEFORE child StaticMeshComponent transforms update) has zero 1-frame lag.
	FTransform HurleyWorld = HurleyMesh->GetComponentTransform();
	if (MetaHumanBody && MetaHumanBody->GetSkeletalMeshAsset())
	{
		const FName AttachSocket = HurleyMesh->GetAttachSocketName();
		if (AttachSocket != NAME_None && MetaHumanBody->DoesSocketExist(AttachSocket))
		{
			HurleyWorld = HurleyMesh->GetRelativeTransform() * MetaHumanBody->GetSocketTransform(AttachSocket, RTS_World);
		}
	}

	FTransform LocalBas(FQuat::Identity, FVector(1.8, 0.0, 60.5), FVector::OneVector);
	if (const UStaticMeshSocket* BasSock = HurleyMesh->GetStaticMesh()->FindSocket(SocketHurleyBas))
	{
		LocalBas = FTransform(BasSock->RelativeRotation, BasSock->RelativeLocation, BasSock->RelativeScale);
	}
	OutTransform = LocalBas * HurleyWorld;
	return IsValidFiniteTransform(OutTransform);
}

bool UHurlMetaHumanRigComponent::GetHurleyGripLSocketTransform(FTransform& OutTransform) const
{
	if (!IsActive() || !HurleyMesh || !HurleyMesh->GetStaticMesh())
	{
		return false;
	}

	FTransform HurleyWorld = HurleyMesh->GetComponentTransform();
	if (MetaHumanBody && MetaHumanBody->GetSkeletalMeshAsset())
	{
		const FName AttachSocket = HurleyMesh->GetAttachSocketName();
		if (AttachSocket != NAME_None && MetaHumanBody->DoesSocketExist(AttachSocket))
		{
			HurleyWorld = HurleyMesh->GetRelativeTransform() * MetaHumanBody->GetSocketTransform(AttachSocket, RTS_World);
		}
	}

	FTransform LocalGripL(FQuat::Identity, FVector(0.0, 0.0, 14.72), FVector::OneVector);
	if (const UStaticMeshSocket* GripSock = HurleyMesh->GetStaticMesh()->FindSocket(SocketHurleyGripL))
	{
		LocalGripL = FTransform(GripSock->RelativeRotation, GripSock->RelativeLocation, GripSock->RelativeScale);
	}
	OutTransform = LocalGripL * HurleyWorld;
	return IsValidFiniteTransform(OutTransform);
}

namespace
{
	/** Right-hand grip and the grip-to-bas offset of an 88 cm hurley, in m_med_nrw_body component space, at each clip's contact event. */
	struct FRigStrikeContactRow
	{
		EHurlerClip Clip;
		FVector Grip;
		FVector BasPerHurleyScale;
	};

	const FRigStrikeContactRow RigStrikeContacts[] = {
		{EHurlerClip::StrikePointStand, FVector(5.83, 38.57, 119.68), FVector(-29.17, 51.72, 9.76)},
		{EHurlerClip::StrikePointRun, FVector(5.83, 38.57, 119.68), FVector(-29.17, 51.72, 9.76)},
		{EHurlerClip::StrikeGoalStand, FVector(3.32, 41.14, 106.00), FVector(-24.21, 54.36, -8.19)},
		{EHurlerClip::StrikeGoalRun, FVector(3.32, 41.14, 106.00), FVector(-24.21, 54.36, -8.19)},
		{EHurlerClip::StrikePassStand, FVector(6.22, 37.44, 121.75), FVector(-25.56, 53.80, -4.67)},
		{EHurlerClip::StrikePassRun, FVector(6.22, 37.44, 121.75), FVector(-25.56, 53.80, -4.67)},
		{EHurlerClip::StrikeClearStand, FVector(4.10, 42.85, 119.47), FVector(-34.20, 47.00, 15.21)},
		{EHurlerClip::StrikeClearRun, FVector(4.10, 42.85, 119.47), FVector(-34.20, 47.00, 15.21)},
		{EHurlerClip::KeeperClear, FVector(5.43, 42.62, 115.92), FVector(-29.33, 49.99, 9.72)},
	};

	// A hand pass leaves from the carry hand, not the hurley.
	const FVector RigHandPassContact(22.33, 50.93, 141.80);

	/** The carry hand at release under each hand-pass skill overlay, which is still in its wind-up when the base clip makes contact. */
	struct FRigHandPassOverlayRow
	{
		const TCHAR* Skill;
		FVector Hand;
	};

	const FRigHandPassOverlayRow RigHandPassOverlayContacts[] = {
		{TEXT("Skill_HandPass_Right"), FVector(4.33, 38.93, 112.13)},
		{TEXT("Skill_HandPass_Left"), FVector(23.60, 29.92, 106.57)},
		{TEXT("Skill_HandPass_RunRight"), FVector(24.30, 17.90, 92.60)},
		{TEXT("Skill_HandPass_RunLeft"), FVector(5.80, 23.90, 92.40)},
		{TEXT("Skill_HandPass_PopShort"), FVector(22.90, 38.90, 126.50)},
	};

	/**
	 * Grip and grip-to-bas offset under each Strike skill overlay (weak-side, pressured and directional strikes), standing
	 * and running. The overlay's age follows the strike clip, so its own contact lands on the release frame; the pose is
	 * measured there, averaged over the point and goal clips, both toss windows and low and high power (spread <= 10 cm).
	 * While the strike is pending the pelvis takes the overlay's pelvis rotation (UHurlStrikeTuning::StrikeOverlayPelvisRotationWeight),
	 * and on running strikes the run cycle's pelvis translation is pinned to StrikeOverlayRunPelvisLocation before the blend
	 * (StrikeOverlayRunPelvisTranslationWeight), so the running rows do not depend on the gait phase at release (spread
	 * <= 0.01 cm); PR B re-measured them on UE 5.9 (fixed step, captain at hurley scale 0.973, all running cases averaged). The
	 * standing rows were re-measured in PR A (one fixed-step and
	 * one variable-dt HurlingGame.RF.StrikeContact.Overlays run, the captain's standing point and goal cases averaged); the
	 * pose does not depend on the base locomotion state the strike starts from (idle or turning in place, within 0.2 cm).
	 */
	struct FRigStrikeOverlayRow
	{
		const TCHAR* Skill;
		bool bRun;
		FVector Grip;
		FVector BasPerHurleyScale;
	};

	const FRigStrikeOverlayRow RigStrikeOverlayContacts[] = {
		{TEXT("Skill_Strike_PowerRight"), false, FVector(7.50, 40.63, 117.80), FVector(-25.83, 54.13, 1.05)},
		{TEXT("Skill_Strike_PowerRight"), true, FVector(4.07, 20.16, 104.55), FVector(-25.83, 54.13, 1.05)},
		{TEXT("Skill_Strike_PowerLeft"), false, FVector(-9.16, 40.91, 112.22), FVector(20.08, 35.91, -44.05)},
		{TEXT("Skill_Strike_PowerLeft"), true, FVector(-6.84, 20.44, 98.95), FVector(20.08, 35.91, -44.05)},
		{TEXT("Skill_Strike_RunRight"), false, FVector(7.11, 41.46, 115.50), FVector(-22.05, 55.10, -8.80)},
		{TEXT("Skill_Strike_RunRight"), true, FVector(6.36, 22.04, 101.43), FVector(-22.05, 55.10, -8.80)},
		{TEXT("Skill_Strike_RunLeft"), false, FVector(-10.32, 41.20, 109.83), FVector(20.12, 35.90, -44.03)},
		{TEXT("Skill_Strike_RunLeft"), true, FVector(-11.07, 21.78, 95.45), FVector(20.12, 35.90, -44.03)},
		{TEXT("Skill_Strike_GroundRight"), false, FVector(-2.61, 45.64, 75.06), FVector(9.75, 41.51, -42.57)},
		{TEXT("Skill_Strike_GroundRight"), true, FVector(-3.98, 23.76, 70.93), FVector(9.75, 41.51, -42.57)},
		{TEXT("Skill_Strike_GroundLeft"), false, FVector(4.44, 43.57, 78.83), FVector(-4.58, 44.97, -39.79)},
		{TEXT("Skill_Strike_GroundLeft"), true, FVector(4.70, 21.68, 74.71), FVector(-4.58, 44.97, -39.79)},
		{TEXT("Skill_Strike_SidelineCut"), false, FVector(-2.69, 43.81, 77.19), FVector(14.67, 39.91, -42.70)},
		{TEXT("Skill_Strike_SidelineCut"), true, FVector(-3.76, 21.80, 73.33), FVector(14.67, 39.91, -42.70)},
		{TEXT("Skill_Strike_AerialPullRight"), false, FVector(11.61, 35.10, 128.76), FVector(-21.66, 55.02, 10.19)},
		{TEXT("Skill_Strike_AerialPullRight"), true, FVector(8.22, 14.54, 99.79), FVector(-21.66, 55.02, 10.19)},
		{TEXT("Skill_Strike_AerialPullLeft"), false, FVector(-11.25, 32.76, 128.86), FVector(34.18, 41.62, -26.65)},
		{TEXT("Skill_Strike_AerialPullLeft"), true, FVector(-8.98, 12.20, 99.87), FVector(34.18, 41.62, -26.65)},
		{TEXT("Skill_Strike_OffBalance"), false, FVector(8.90, 38.70, 116.70), FVector(-22.68, 55.28, -5.37)},
		{TEXT("Skill_Strike_OffBalance"), true, FVector(13.23, 15.15, 118.79), FVector(-22.68, 55.28, -5.37)},
	};

	bool IsRunningStrikeClip(EHurlerClip Clip)
	{
		return Clip == EHurlerClip::StrikePointRun || Clip == EHurlerClip::StrikeGoalRun
			|| Clip == EHurlerClip::StrikePassRun || Clip == EHurlerClip::StrikeClearRun;
	}
}

bool UHurlMetaHumanRigComponent::GetStrikeContactLocal(EHurlerClip Clip, FName OverlaySkill, FVector& OutLocal) const
{
	if (Clip == EHurlerClip::HandPass)
	{
		OutLocal = RigHandPassContact;
		for (const FRigHandPassOverlayRow& Row : RigHandPassOverlayContacts)
		{
			if (OverlaySkill == Row.Skill)
			{
				OutLocal = Row.Hand;
			}
		}
		return true;
	}
	for (const FRigStrikeContactRow& Row : RigStrikeContacts)
	{
		if (Row.Clip == Clip)
		{
			FVector Grip = Row.Grip;
			FVector Bas = Row.BasPerHurleyScale;
			const bool bRun = IsRunningStrikeClip(Clip);
			for (const FRigStrikeOverlayRow& Overlay : RigStrikeOverlayContacts)
			{
				if (OverlaySkill == Overlay.Skill && Overlay.bRun == bRun)
				{
					Grip = Overlay.Grip;
					Bas = Overlay.BasPerHurleyScale;
				}
			}
			OutLocal = Grip + Bas * PlayerProfile.GetHurleyScale();
			return true;
		}
	}
	return false;
}

void UHurlMetaHumanRigComponent::ApplyBudgetState(
	int32 TargetLOD,
	bool bDisablePostProcess,
	float TickIntervalSec,
	bool bFullAnimRate,
	float Significance,
	IAnimationBudgetAllocator* BudgetAllocator)
{
	if (!IsActive() || !MetaHumanBody)
	{
		return;
	}

	const int32 ClampedLOD = FMath::Clamp(TargetLOD, 0, 5);
	if (ClampedLOD != ActiveForcedLOD)
	{
		ActiveForcedLOD = ClampedLOD;
		// UE SetForcedLOD is 1-based (1 = LOD 0, 2 = LOD 1, 4 = LOD 3).
		const int32 ForcedLodArg = ClampedLOD + 1;
		USkeletalMeshComponent* SkelParts[] = {
			MetaHumanBody.Get(),
			MetaHumanFace.Get(),
			KitMesh.Get(),
			BodySkinMesh.Get(),
			FallbackBottomMesh.Get(),
			FallbackShoesMesh.Get()
		};
		for (USkeletalMeshComponent* Part : SkelParts)
		{
			if (IsValid(Part))
			{
				Part->SetForcedLOD(ForcedLodArg);
				Part->SetDisablePostProcessBlueprint(bDisablePostProcess);
			}
		}
	}

	const bool bTickChanged = !FMath::IsNearlyEqual(ActiveTickInterval, 0.f, 1e-4f) || !bActiveFullRate;
	if (bTickChanged)
	{
		ActiveTickInterval = 0.f;
		bActiveFullRate = true;

		ACharacter* OwnerChar = Cast<ACharacter>(GetOwner());
		if (USkeletalMeshComponent* DriverMesh = OwnerChar ? OwnerChar->GetMesh() : nullptr)
		{
			DriverMesh->SetComponentTickInterval(0.f);
			DriverMesh->bEnableUpdateRateOptimizations = false;
			DriverMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		}
		MetaHumanBody->SetComponentTickInterval(0.f);
		MetaHumanBody->bEnableUpdateRateOptimizations = false;
		MetaHumanBody->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	}

	if (BudgetAllocator && MetaHumanBody->IsRegistered())
	{
		if (!bBudgetAllocatorRegistered)
		{
			BudgetAllocator->RegisterComponent(MetaHumanBody);
			bBudgetAllocatorRegistered = true;
		}
		BudgetAllocator->SetComponentSignificance(
			MetaHumanBody,
			FMath::Max(Significance, 1.0f),
			/*bNeverSkip=*/true,
			/*bTickEvenIfNotRendered=*/true,
			/*bAllowReducedWork=*/false,
			/*bForceInterpolate=*/false);
	}
}

void UHurlMetaHumanRigComponent::ResetAnimState()
{
	if (!IsActive())
	{
		return;
	}
	if (MetaHumanBody && MetaHumanBody->IsRegistered())
	{
		MetaHumanBody->ClearAnimScriptInstance();
		MetaHumanBody->InitAnim(true);
		MetaHumanBody->RefreshBoneTransforms();
	}
}

void UHurlMetaHumanRigComponent::UnregisterFromBudgetSubsystem()
{
	if (UWorld* WorldObj = GetWorld())
	{
		if (bBudgetAllocatorRegistered && MetaHumanBody)
		{
			if (IAnimationBudgetAllocator* BudgetAllocator = IAnimationBudgetAllocator::Get(WorldObj))
			{
				BudgetAllocator->UnregisterComponent(MetaHumanBody);
			}
			bBudgetAllocatorRegistered = false;
		}
		if (UHurlPerformanceBudgetSubsystem* BudgetSub = WorldObj->GetSubsystem<UHurlPerformanceBudgetSubsystem>())
		{
			BudgetSub->UnregisterRig(this);
		}
	}
}

void UHurlMetaHumanRigComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnregisterFromBudgetSubsystem();
	Super::EndPlay(EndPlayReason);
}

// -------------------------------------------------------------------------------------------------------------------
// UHurlPerformanceBudgetSubsystem (Phase 2.3 30-Player LOD & Animation Budget Manager)
// -------------------------------------------------------------------------------------------------------------------

bool UHurlPerformanceBudgetSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld();
}

void UHurlPerformanceBudgetSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	EnsureAllocatorConfigured();
}

void UHurlPerformanceBudgetSubsystem::Deinitialize()
{
	if (UWorld* WorldObj = GetWorld())
	{
		if (IAnimationBudgetAllocator* BudgetAllocator = IAnimationBudgetAllocator::Get(WorldObj))
		{
			for (const TWeakObjectPtr<UHurlMetaHumanRigComponent>& WeakRig : RegisteredRigs)
			{
				if (UHurlMetaHumanRigComponent* Rig = WeakRig.Get())
				{
					if (USkeletalMeshComponentBudgeted* Body = Rig->GetMetaHumanBody())
					{
						BudgetAllocator->UnregisterComponent(Body);
					}
				}
			}
		}
	}
	RegisteredRigs.Reset();
	bAllocatorConfigured = false;
	Super::Deinitialize();
}

void UHurlPerformanceBudgetSubsystem::EnsureAllocatorConfigured()
{
	if (bAllocatorConfigured)
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	if (IAnimationBudgetAllocator* BudgetAllocator = IAnimationBudgetAllocator::Get(WorldObj))
	{
		FAnimationBudgetAllocatorParameters Params;
		Params.BudgetInMs = 8.0f;
		Params.MinQuality = 1.0f;
		Params.MaxTickRate = 1;
		Params.InterpolationMaxRate = 1;
		Params.MaxInterpolatedComponents = 0;
		Params.MaxTickedOffsreenComponents = 30;
		Params.AutoCalculatedSignificanceMaxDistance = 25000.f;
		Params.AutoCalculatedSignificanceMaxDistanceSqr = 25000.f * 25000.f;
		BudgetAllocator->SetParameters(Params);
		BudgetAllocator->SetEnabled(true);
		bAllocatorConfigured = true;
	}
}

void UHurlPerformanceBudgetSubsystem::RegisterRig(UHurlMetaHumanRigComponent* Rig)
{
	if (!IsValid(Rig))
	{
		return;
	}
	EnsureAllocatorConfigured();
	for (const TWeakObjectPtr<UHurlMetaHumanRigComponent>& Existing : RegisteredRigs)
	{
		if (Existing.Get() == Rig)
		{
			bPendingImmediateEval = true;
			return;
		}
	}
	RegisteredRigs.Add(Rig);
	bPendingImmediateEval = true;
	ForceEvaluateNow();
}

void UHurlPerformanceBudgetSubsystem::UnregisterRig(UHurlMetaHumanRigComponent* Rig)
{
	RegisteredRigs.RemoveAllSwap([Rig](const TWeakObjectPtr<UHurlMetaHumanRigComponent>& Entry)
	{
		return !Entry.IsValid() || Entry.Get() == Rig;
	});
}

bool UHurlPerformanceBudgetSubsystem::IsTickable() const
{
	return !RegisteredRigs.IsEmpty();
}

TStatId UHurlPerformanceBudgetSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UHurlPerformanceBudgetSubsystem, STATGROUP_Tickables);
}

void UHurlPerformanceBudgetSubsystem::Tick(float DeltaTime)
{
	UpdateAccumulator += DeltaTime;
	if (bPendingImmediateEval || UpdateAccumulator >= BudgetEvalIntervalSec)
	{
		UpdateAccumulator = 0.f;
		bPendingImmediateEval = false;
		ForceEvaluateNow();
	}
}

void UHurlPerformanceBudgetSubsystem::ForceEvaluateNow()
{
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	FVector CamLoc(0.0, 2400.0, 1100.0); // Default broadcast elevation if no player controller exists yet.
	FRotator CamRot = FRotator::ZeroRotator;
	if (const APlayerController* PC = WorldObj->GetFirstPlayerController())
	{
		PC->GetPlayerViewPoint(CamLoc, CamRot);
	}
	EvaluateForViewPoint(CamLoc);
}

void UHurlPerformanceBudgetSubsystem::EvaluateForViewPoint(const FVector& CameraWorldLocation)
{
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}

	EnsureAllocatorConfigured();

	// Prune stale entries first.
	RegisteredRigs.RemoveAllSwap([](const TWeakObjectPtr<UHurlMetaHumanRigComponent>& Entry)
	{
		return !Entry.IsValid();
	});
	if (RegisteredRigs.IsEmpty())
	{
		return;
	}

	const APlayerController* PC = WorldObj->GetFirstPlayerController();
	const APawn* ControlledPawn = PC ? PC->GetPawn() : nullptr;
	const AHurlingGameState* MatchState = WorldObj->GetGameState<AHurlingGameState>();
	const AHurlingSliotar* Sliotar = MatchState ? MatchState->GetSliotar() : nullptr;
	const AHurlingPlayer* BallCarrier = Sliotar ? Sliotar->GetCarrier() : nullptr;

	struct FRigBudgetEntry
	{
		UHurlMetaHumanRigComponent* Rig = nullptr;
		double DistanceCm = 0.0;
		bool bPriority = false;
	};

	TArray<FRigBudgetEntry> Entries;
	Entries.Reserve(RegisteredRigs.Num());

	for (const TWeakObjectPtr<UHurlMetaHumanRigComponent>& WeakRig : RegisteredRigs)
	{
		UHurlMetaHumanRigComponent* Rig = WeakRig.Get();
		if (!Rig || !Rig->IsActive())
		{
			continue;
		}
		const AActor* OwnerActor = Rig->GetOwner();
		if (!IsValid(OwnerActor))
		{
			continue;
		}
		const AHurlingPlayer* HurlPlayer = Cast<AHurlingPlayer>(OwnerActor);
		const bool bIsControlled = (OwnerActor == ControlledPawn) || (HurlPlayer && HurlPlayer->IsPlayerControlled());
		const bool bIsCarrier = (OwnerActor == BallCarrier) || (HurlPlayer && HurlPlayer->HasSliotar());

		FRigBudgetEntry Entry;
		Entry.Rig = Rig;
		Entry.DistanceCm = FVector::Dist(CameraWorldLocation, OwnerActor->GetActorLocation());
		Entry.bPriority = bIsControlled || bIsCarrier;
		Entries.Add(Entry);
	}

	Entries.Sort([](const FRigBudgetEntry& A, const FRigBudgetEntry& B)
	{
		return A.DistanceCm < B.DistanceCm;
	});

	const bool bBroadcastCamera = (CameraWorldLocation.Z > BroadcastHeightThresholdCm);
	const int32 MaxCloseupCount = ReadCloseupLODCount();
	const int32 ForceLODOverride = ReadForceLODOverride();
	IAnimationBudgetAllocator* BudgetAllocator = IAnimationBudgetAllocator::Get(WorldObj);

	int32 CloseupGranted = 0;
	for (const FRigBudgetEntry& Entry : Entries)
	{
		int32 TargetLOD = 3;
		if (ForceLODOverride >= 0)
		{
			TargetLOD = FMath::Clamp(ForceLODOverride, 0, 5);
		}
		else if (bBroadcastCamera)
		{
			// Elevated broadcast camera: lock all 30 MetaHumans to LOD 3 for zero zoom LOD pops.
			TargetLOD = 3;
		}
		else if (CloseupGranted < MaxCloseupCount && Entry.DistanceCm <= CloseupMaxDistanceCm)
		{
			TargetLOD = (Entry.DistanceCm <= CloseupLod0DistanceCm) ? 0 : 1;
			++CloseupGranted;
		}
		else
		{
			TargetLOD = 3;
		}

		const bool bDisablePostProcess = (TargetLOD >= 2);
		const bool bFullAnimRate = Entry.bPriority || (TargetLOD <= 1);
		const float TickInterval = bFullAnimRate ? 0.f : DistantAnimTickIntervalSec;
		const float Significance = Entry.bPriority
			? 10.f
			: (TargetLOD <= 1 ? 5.f : FMath::Clamp(1.0f - static_cast<float>(Entry.DistanceCm / 12000.0), 0.05f, 1.0f));

		Entry.Rig->ApplyBudgetState(TargetLOD, bDisablePostProcess, TickInterval, bFullAnimRate, Significance, BudgetAllocator);
	}
}

// -------------------------------------------------------------------------------------------------------------------
// Automation Test: HurlingGame.AAA.MetaHumanRigSockets
// -------------------------------------------------------------------------------------------------------------------
#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace
{
	class FMetaHumanRigSocketsLatentCommand final : public IAutomationLatentCommand
	{
	public:
		FMetaHumanRigSocketsLatentCommand(FAutomationTestBase& InTest, UWorld& InWorld)
			: Test(InTest)
			, World(&InWorld)
			, Deadline(FPlatformTime::Seconds() + 30.0)
		{
			if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.UseLegacyMesh")))
			{
				SavedUseLegacyMesh = CVar->GetInt();
				bSavedUseLegacyMesh = true;
			}
			if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.ProtoForceLOD")))
			{
				SavedForceLOD = CVar->GetInt();
				bSavedForceLOD = true;
			}
		}

		virtual ~FMetaHumanRigSocketsLatentCommand() override
		{
			Cleanup();
		}

		virtual bool Update() override
		{
			UWorld* WorldObj = World.Get();
			if (!WorldObj || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("HurlingGame.AAA.MetaHumanRigSockets timed out or lost world."));
				Cleanup();
				return true;
			}

			if (!SpawnedPlayer.IsValid())
			{
				// Flip hurl.Char.UseLegacyMesh -> 0 and spawn an AHurlingPlayer cleanly.
				if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.UseLegacyMesh")))
				{
					CVar->Set(0, ECVF_SetByCode);
				}
				if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.ProtoForceLOD")))
				{
					CVar->Set(-1, ECVF_SetByCode);
				}

				Test.TestFalse(TEXT("hurl.Char.UseLegacyMesh == 0 active before MetaHuman spawn"), HurlingChar::UseLegacyMesh());

				const FTransform SpawnTx(FRotator(0.0, 0.0, 0.0), FVector(0.0, 220.0, HurlingPractice::CapsuleHalfHeight + 2.0));
				AHurlingPlayer* Player = WorldObj->SpawnActorDeferred<AHurlingPlayer>(
					AHurlingPlayer::StaticClass(),
					SpawnTx,
					nullptr,
					nullptr,
					ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn);

				if (!Test.TestNotNull(TEXT("Deferred AHurlingPlayer spawn succeeded"), Player))
				{
					Cleanup();
					return true;
				}

				Player->SetDrillRole(EHurlerRole::Support, 10);
				Player->FinishSpawning(SpawnTx);
				SpawnedPlayer = Player;

				UHurlMetaHumanRigComponent* Rig = Player->GetMetaHumanRig();
				if (!Test.TestNotNull(TEXT("AHurlingPlayer has MetaHumanRig component"), Rig))
				{
					Cleanup();
					return true;
				}
				Test.TestTrue(TEXT("MetaHumanRig is active when hurl.Char.UseLegacyMesh == 0"), Rig->IsActive());
				Test.TestFalse(TEXT("Driver mesh (GetMesh) is hidden when MetaHumanRig is active"),
					Player->GetMesh() && Player->GetMesh()->IsVisible());
				return false;
			}

			++TickCount;
			AHurlingPlayer* Player = SpawnedPlayer.Get();
			UHurlMetaHumanRigComponent* Rig = Player ? Player->GetMetaHumanRig() : nullptr;
			if (!Player || !Rig)
			{
				Test.AddError(TEXT("Spawned AHurlingPlayer or MetaHumanRig became invalid during tick."));
				Cleanup();
				return true;
			}

			if (TickCount == 10)
			{
				Player->AddKitWear(0.35f, 0.25f, 0.30f);
			}

			if (TickCount < 20)
			{
				return false;
			}

			// Verify all 5 MetaHuman visual sub-components are live & valid.
			Test.TestTrue(TEXT("MetaHumanBody is live with valid skeletal mesh"),
				Rig->GetMetaHumanBody() && Rig->GetMetaHumanBody()->IsRegistered() && Rig->GetMetaHumanBody()->GetSkeletalMeshAsset() != nullptr);
			Test.TestTrue(TEXT("MetaHumanFace is live with valid skeletal mesh"),
				Rig->GetMetaHumanFace() && Rig->GetMetaHumanFace()->IsRegistered() && Rig->GetMetaHumanFace()->GetSkeletalMeshAsset() != nullptr);
			Test.TestTrue(TEXT("KitMesh is live with valid skeletal mesh"),
				Rig->GetKitMesh() && Rig->GetKitMesh()->IsRegistered() && Rig->GetKitMesh()->GetSkeletalMeshAsset() != nullptr);
			Test.TestTrue(TEXT("HelmetMesh is live with valid static mesh"),
				Rig->GetHelmetMesh() && Rig->GetHelmetMesh()->IsRegistered() && Rig->GetHelmetMesh()->GetStaticMesh() != nullptr);
			Test.TestTrue(TEXT("HurleyMesh is live with valid static mesh"),
				Rig->GetHurleyMesh() && Rig->GetHurleyMesh()->IsRegistered() && Rig->GetHurleyMesh()->GetStaticMesh() != nullptr);

			// Verify all 4 socket transform queries return finite world transforms in realistic anatomical bounds.
			FTransform BallCarryTx = FTransform::Identity;
			FTransform GripRTx = FTransform::Identity;
			FTransform BasTx = FTransform::Identity;
			FTransform GripLTx = FTransform::Identity;

			Test.TestTrue(TEXT("GetBallCarrySocketTransform succeeds"), Rig->GetBallCarrySocketTransform(BallCarryTx));
			Test.TestTrue(TEXT("GetHurleyGripRSocketTransform succeeds"), Rig->GetHurleyGripRSocketTransform(GripRTx));
			Test.TestTrue(TEXT("GetHurleyBasSocketTransform succeeds"), Rig->GetHurleyBasSocketTransform(BasTx));
			Test.TestTrue(TEXT("GetHurleyGripLSocketTransform succeeds"), Rig->GetHurleyGripLSocketTransform(GripLTx));

			const FVector ActorLoc = Player->GetActorLocation();
			const double FeetZ = ActorLoc.Z - HurlingPractice::CapsuleHalfHeight;

			const double CarryDist = FVector::Dist(BallCarryTx.GetLocation(), ActorLoc);
			const double CarryHeight = BallCarryTx.GetLocation().Z - FeetZ;
			Test.TestTrue(
				FString::Printf(TEXT("BallCarry_L finite & anatomical (dist=%.1f cm, height=%.1f cm)"), CarryDist, CarryHeight),
				IsValidFiniteTransform(BallCarryTx) && CarryDist >= 5.0 && CarryDist <= 130.0 && CarryHeight >= 45.0 && CarryHeight <= 190.0);

			const double GripRDist = FVector::Dist(GripRTx.GetLocation(), ActorLoc);
			const double GripRHeight = GripRTx.GetLocation().Z - FeetZ;
			Test.TestTrue(
				FString::Printf(TEXT("HurleyGrip_R finite & anatomical (dist=%.1f cm, height=%.1f cm)"), GripRDist, GripRHeight),
				IsValidFiniteTransform(GripRTx) && GripRDist >= 5.0 && GripRDist <= 130.0 && GripRHeight >= 35.0 && GripRHeight <= 190.0);

			const double BasFromGrip = FVector::Dist(BasTx.GetLocation(), GripRTx.GetLocation());
			const double BasHeight = BasTx.GetLocation().Z - FeetZ;
			Test.TestTrue(
				FString::Printf(TEXT("Hurley Bas finite & anatomical (fromGrip=%.1f cm, height=%.1f cm)"), BasFromGrip, BasHeight),
				IsValidFiniteTransform(BasTx) && BasFromGrip >= 35.0 && BasFromGrip <= 85.0 && BasHeight >= -15.0 && BasHeight <= 230.0);

			const double GripLFromGripR = FVector::Dist(GripLTx.GetLocation(), GripRTx.GetLocation());
			Test.TestTrue(
				FString::Printf(TEXT("Hurley GripL finite & on shaft between grip and bas (dist=%.1f cm < bas=%.1f cm)"), GripLFromGripR, BasFromGrip),
				IsValidFiniteTransform(GripLTx) && GripLFromGripR >= 5.0 && GripLFromGripR <= 45.0 && GripLFromGripR < BasFromGrip);

			// Verify AHurlingPlayer::CarryPosition() routes through MetaHumanRig::GetBallCarrySocketTransform().
			const FVector CarryPos = Player->CarryPosition();
			Test.TestTrue(
				FString::Printf(TEXT("AHurlingPlayer::CarryPosition matches BallCarry_L (err=%.2f cm)"),
					FVector::Dist(CarryPos, BallCarryTx.GetLocation())),
				CarryPos.Equals(BallCarryTx.GetLocation(), 0.5));

			// Verify Broadcast camera forces LOD 3 cleanly, and close-up camera within 10 m allows LOD 0-1.
			UHurlPerformanceBudgetSubsystem* BudgetSub = WorldObj->GetSubsystem<UHurlPerformanceBudgetSubsystem>();
			if (Test.TestNotNull(TEXT("UHurlPerformanceBudgetSubsystem exists"), BudgetSub))
			{
				// Test elevated broadcast camera (Z = 1150 cm > 450 cm) -> forced LOD 3.
				BudgetSub->EvaluateForViewPoint(ActorLoc + FVector(0.0, 2400.0, 1150.0));
				Test.TestEqual(TEXT("Broadcast camera locks MetaHuman rig to LOD 3"), Rig->GetActiveForcedLOD(), 3);

				// Test close-up camera within 10 m (Z = 150 cm <= 450 cm, Dist = 320 cm) -> LOD 0 or 1.
				BudgetSub->EvaluateForViewPoint(ActorLoc + FVector(0.0, 320.0, 60.0));
				Test.TestTrue(
					FString::Printf(TEXT("Close-up camera grants LOD 0-1 (got LOD %d)"), Rig->GetActiveForcedLOD()),
					Rig->GetActiveForcedLOD() <= 1);

				// Return to broadcast camera -> locked back to LOD 3.
				BudgetSub->EvaluateForViewPoint(ActorLoc + FVector(0.0, 2400.0, 1150.0));
				Test.TestEqual(TEXT("Broadcast camera re-locks MetaHuman rig to LOD 3"), Rig->GetActiveForcedLOD(), 3);
			}

			// Verify all 6 archetype profiles and 30 fallback roster players resolve cleanly.
			for (int32 ArchIdx = 0; ArchIdx < UHurlArchetypeAnimProfile::ArchetypeCount; ++ArchIdx)
			{
				const FHurlArchetypeAnimData& Arch = UHurlArchetypeAnimProfile::GetDefaultProfile(ArchIdx);
				Test.TestTrue(TEXT("Archetype hurley length within 81-91 cm"),
					Arch.DefaultHurleyLengthCm >= 81.f && Arch.DefaultHurleyLengthCm <= 91.f);
			}
			for (int32 Shirt = 1; Shirt <= 15; ++Shirt)
			{
				const FHurlMetaHumanPlayerProfile HomeProf = FHurlMetaHumanRoster::Get().ResolvePlayer(true, Shirt);
				const FHurlMetaHumanPlayerProfile AwayProf = FHurlMetaHumanRoster::Get().ResolvePlayer(false, Shirt);
				Test.TestTrue(TEXT("Roster hurley lengths valid"),
					HomeProf.HurleyLengthCm >= 81.f && HomeProf.HurleyLengthCm <= 91.f
					&& AwayProf.HurleyLengthCm >= 81.f && AwayProf.HurleyLengthCm <= 91.f);
			}

			Player->ResetKitWear();
			const bool bHadSavedLegacy = bSavedUseLegacyMesh;
			const int32 ExpectedLegacyValue = SavedUseLegacyMesh;
			Cleanup();

			// Confirm hurl.Char.UseLegacyMesh restored cleanly.
			if (bHadSavedLegacy)
			{
				if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.UseLegacyMesh")))
				{
					Test.TestEqual(TEXT("hurl.Char.UseLegacyMesh restored to prior value"), CVar->GetInt(), ExpectedLegacyValue);
				}
			}
			return true;
		}

	private:
		void Cleanup()
		{
			if (AHurlingPlayer* Player = SpawnedPlayer.Get())
			{
				Player->Destroy();
				SpawnedPlayer.Reset();
			}
			if (bSavedUseLegacyMesh)
			{
				if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.UseLegacyMesh")))
				{
					CVar->Set(SavedUseLegacyMesh, ECVF_SetByCode);
				}
				bSavedUseLegacyMesh = false;
			}
			if (bSavedForceLOD)
			{
				if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Char.ProtoForceLOD")))
				{
					CVar->Set(SavedForceLOD, ECVF_SetByCode);
				}
				bSavedForceLOD = false;
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<UWorld> World;
		TWeakObjectPtr<AHurlingPlayer> SpawnedPlayer;
		double Deadline = 0.0;
		int32 TickCount = 0;
		int32 SavedUseLegacyMesh = 1;
		bool bSavedUseLegacyMesh = false;
		int32 SavedForceLOD = -1;
		bool bSavedForceLOD = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlMetaHumanRigSocketsTest, "HurlingGame.AAA.MetaHumanRigSockets",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlMetaHumanRigSocketsTest::RunTest(const FString&)
{
	UWorld* GameWorld = nullptr;
	if (GEngine)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* Candidate = Context.World();
			if (Candidate && Candidate->IsGameWorld() && Candidate->HasBegunPlay())
			{
				GameWorld = Candidate;
				break;
			}
		}
	}

	if (!TestNotNull(TEXT("Run HurlingGame.AAA.MetaHumanRigSockets in an active game world"), GameWorld))
	{
		return false;
	}

	ADD_LATENT_AUTOMATION_COMMAND(FMetaHumanRigSocketsLatentCommand(*this, *GameWorld));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
