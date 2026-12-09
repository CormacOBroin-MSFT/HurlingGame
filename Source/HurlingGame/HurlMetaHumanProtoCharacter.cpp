#include "HurlMetaHumanProtoCharacter.h"

#include "Animation/AnimInstance.h"
#include "AnimationRuntime.h"
#include "AssetCompilingManager.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "ContentStreaming.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HurlGASPRefCharacter.h"
#include "HurlingCameraOptics.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingVenue.h"
#include "HurlingVisuals.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "UnrealClient.h"

#if WITH_EDITOR
#include "AnimGraphNode_RetargetPoseFromMesh.h"
#include "AnimGraphNode_Root.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/Skeleton.h"
#include "AnimationGraph.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraphSchema_K2.h"
#include "Factories/AnimBlueprintFactory.h"
#include "HurlAnimNodes.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Retargeter/IKRetargeter.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	TAutoConsoleVariable<int32> CVarProtoForceLOD(
		TEXT("hurl.Char.ProtoForceLOD"),
		-1,
		TEXT("Phase 2.1 MetaHuman LOD override (-1 = auto broadcast LOD 3 / close-up LOD 0, 0..4 = force specific LOD)."),
		ECVF_Default);

	TAutoConsoleVariable<int32> CVarCloseupLODCount(
		TEXT("hurl.Char.CloseupLODCount"),
		4,
		TEXT("Max nearest MetaHuman characters permitted LOD 0-1 during close-up/replay shots."),
		ECVF_Default);

	constexpr const TCHAR* DriverMeshPath =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin.SKM_UEFN_Mannequin");
	constexpr const TCHAR* DriverAnimBPPath =
		TEXT("/Game/ThirdParty/GASP/ABP_GASP_CMC_Ref.ABP_GASP_CMC_Ref_C");

	constexpr const TCHAR* MHBodyMeshPath =
		TEXT("/Game/MetaHumans/Kellan/Male/Medium/NormalWeight/Body/m_med_nrw_body.m_med_nrw_body");
	constexpr const TCHAR* MHFaceMeshPath =
		TEXT("/Game/MetaHumans/Kellan/Face/Kellan_FaceMesh.Kellan_FaceMesh");
	constexpr const TCHAR* MHTopMeshPath =
		TEXT("/Game/MetaHumans/Common/Male/Medium/NormalWeight/Tops/Hoodie/Meshes/m_med_nrw_top_hoodie_nrm_High.m_med_nrw_top_hoodie_nrm_High");
	constexpr const TCHAR* MHBottomMeshPath =
		TEXT("/Game/MetaHumans/Common/Male/Medium/NormalWeight/Bottoms/Cargopants/m_med_nrw_btm_cargopants_High.m_med_nrw_btm_cargopants_High");
	constexpr const TCHAR* MHShoesMeshPath =
		TEXT("/Game/MetaHumans/Common/Male/Medium/NormalWeight/Shoes/RunningShoes/m_med_nrw_shs_runningshoes_High.m_med_nrw_shs_runningshoes_High");

	constexpr const TCHAR* MHSkeletonPath =
		TEXT("/Game/MetaHumans/Common/Female/Medium/NormalWeight/Body/metahuman_base_skel.metahuman_base_skel");
	constexpr const TCHAR* MHRetargeterPath =
		TEXT("/Game/ThirdParty/GASP/MetaHumans/Common/Common/Rigs/RTG_UEFN_to_Metahuman_nrw.RTG_UEFN_to_Metahuman_nrw");
	constexpr const TCHAR* MHRetargetAnimBPPkg =
		TEXT("/Game/MetaHumans/ABP_MetaHuman_Retarget_Ref");
	constexpr const TCHAR* MHRetargetAnimBPClassPath =
		TEXT("/Game/MetaHumans/ABP_MetaHuman_Retarget_Ref.ABP_MetaHuman_Retarget_Ref_C");

	const FName ProtoActorTag(TEXT("HurlMetaHumanProto"));

	template <typename TAsset>
	TAsset* LoadQuiet(const TCHAR* Path)
	{
		return LoadObject<TAsset>(nullptr, Path, nullptr, LOAD_Quiet | LOAD_NoWarn);
	}
}

#if WITH_EDITOR
bool UHurlMetaHumanProtoLib::BuildAndSaveMetaHumanRetargetABP()
{
	USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, MHSkeletonPath);
	if (!Skeleton)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveMetaHumanRetargetABP: Missing skeleton %s"), MHSkeletonPath);
		return false;
	}

	UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(nullptr, MHRetargeterPath);
	if (!Retargeter)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveMetaHumanRetargetABP: Missing IKRetargeter %s"), MHRetargeterPath);
		return false;
	}

	UPackage* Pkg = CreatePackage(MHRetargetAnimBPPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();

	if (UObject* Existing = StaticFindObjectFast(UObject::StaticClass(), Pkg, TEXT("ABP_MetaHuman_Retarget_Ref")))
	{
		Existing->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
		Existing->MarkAsGarbage();
	}

	UAnimBlueprintFactory* Factory = NewObject<UAnimBlueprintFactory>();
	Factory->BlueprintType = BPTYPE_Normal;
	Factory->ParentClass = UAnimInstance::StaticClass();
	Factory->TargetSkeleton = Skeleton;

	UAnimBlueprint* AnimBP = Cast<UAnimBlueprint>(Factory->FactoryCreateNew(
		UAnimBlueprint::StaticClass(),
		Pkg,
		TEXT("ABP_MetaHuman_Retarget_Ref"),
		RF_Public | RF_Standalone,
		nullptr,
		GWarn));
	if (!AnimBP)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveMetaHumanRetargetABP: Failed to create AnimBlueprint"));
		return false;
	}

	UAnimationGraph* AnimGraph = nullptr;
	for (UEdGraph* Graph : AnimBP->FunctionGraphs)
	{
		if (UAnimationGraph* AG = Cast<UAnimationGraph>(Graph))
		{
			AnimGraph = AG;
			break;
		}
	}
	if (!AnimGraph)
	{
		return false;
	}

	UAnimGraphNode_Root* RootNode = nullptr;
	for (UEdGraphNode* GraphNode : AnimGraph->Nodes)
	{
		if (UAnimGraphNode_Root* Candidate = Cast<UAnimGraphNode_Root>(GraphNode))
		{
			RootNode = Candidate;
			break;
		}
	}
	if (!RootNode)
	{
		return false;
	}

	FGraphNodeCreator<UAnimGraphNode_RetargetPoseFromMesh> RetargetCreator(*AnimGraph);
	UAnimGraphNode_RetargetPoseFromMesh* RetargetNode = RetargetCreator.CreateNode(false);
	RetargetNode->NodePosX = -360;
	RetargetNode->NodePosY = 0;
	if (FProperty* NodeProp = UAnimGraphNode_RetargetPoseFromMesh::StaticClass()->FindPropertyByName(TEXT("Node")))
	{
		if (FAnimNode_RetargetPoseFromMesh* NodeData = NodeProp->ContainerPtrToValuePtr<FAnimNode_RetargetPoseFromMesh>(RetargetNode))
		{
			NodeData->RetargetFrom = ERetargetSourceMode::ParentSkeletalMeshComponent;
			NodeData->IKRetargeterAsset = Retargeter;
			NodeData->LODThreshold = -1;
			NodeData->LODThresholdForIK = 2; // Skip expensive IK pass at broadcast LOD 3-4 for 30-player speed.
			NodeData->bSuppressWarnings = true;
		}
	}
	RetargetCreator.Finalize();

	UClass* FootPinClass = StaticLoadClass(UEdGraphNode::StaticClass(), nullptr,
		TEXT("/Script/HurlingGameEditor.AnimGraphNode_HurlMetaHumanFootPin"));
	if (!FootPinClass)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveMetaHumanRetargetABP: Missing AnimGraphNode_HurlMetaHumanFootPin class."));
		return false;
	}
	UEdGraphNode* FootPinNode = NewObject<UEdGraphNode>(AnimGraph, FootPinClass, NAME_None, RF_Transactional);
	AnimGraph->AddNode(FootPinNode, false, false);
	FootPinNode->CreateNewGuid();
	FootPinNode->PostPlacedNewNode();
	FootPinNode->AllocateDefaultPins();
	FootPinNode->NodePosX = -120;
	FootPinNode->NodePosY = 0;

	UEdGraphPin* RetargetOut = nullptr;
	for (UEdGraphPin* Pin : RetargetNode->Pins)
	{
		if (Pin && Pin->Direction == EGPD_Output && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct)
		{
			RetargetOut = Pin;
			break;
		}
	}
	UEdGraphPin* FootPinIn = nullptr;
	UEdGraphPin* FootPinOut = nullptr;
	for (UEdGraphPin* Pin : FootPinNode->Pins)
	{
		if (Pin && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct)
		{
			if (Pin->Direction == EGPD_Input) { FootPinIn = Pin; }
			else if (Pin->Direction == EGPD_Output) { FootPinOut = Pin; }
		}
	}
	UEdGraphPin* RootIn = nullptr;
	for (UEdGraphPin* Pin : RootNode->Pins)
	{
		if (Pin && Pin->Direction == EGPD_Input && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct)
		{
			RootIn = Pin;
			break;
		}
	}
	if (!RetargetOut || !FootPinIn || !FootPinOut || !RootIn)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveMetaHumanRetargetABP: Missing PoseLink pins."));
		return false;
	}
	RetargetOut->MakeLinkTo(FootPinIn);
	FootPinOut->MakeLinkTo(RootIn);

	FKismetEditorUtilities::CompileBlueprint(AnimBP, EBlueprintCompileOptions::SkipGarbageCollection);
	if (AnimBP->Status == BS_Error || !AnimBP->GeneratedClass)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveMetaHumanRetargetABP: Compile failed (Status=%d)"), static_cast<int32>(AnimBP->Status));
		return false;
	}

	AnimBP->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(AnimBP);

	const FString Filename = FPackageName::LongPackageNameToFilename(MHRetargetAnimBPPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, AnimBP, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("BuildAndSaveMetaHumanRetargetABP: Saved %s (success=%d, status=%d)"),
		*Filename, bSaved ? 1 : 0, static_cast<int32>(AnimBP->Status));
	return bSaved;
}
#endif

AHurlMetaHumanProtoCharacter::AHurlMetaHumanProtoCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;
	AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;

	GetCapsuleComponent()->InitCapsuleSize(34.f, 90.f);

	UCharacterMovementComponent* CMC = GetCharacterMovement();
	CMC->bRunPhysicsWithNoController = true;
	CMC->bOrientRotationToMovement = true;
	CMC->RotationRate = FRotator(0.f, 420.f, 0.f);
	CMC->MaxWalkSpeed = 560.f;
	CMC->MaxAcceleration = 2200.f;
	CMC->BrakingDecelerationWalking = 1800.f;
	CMC->GroundFriction = 6.0f;
	CMC->bUseSeparateBrakingFriction = true;
	CMC->BrakingFriction = 2.5f;

	// Hidden UEFN Mannequin Pose Search driver mesh (matches GASP's exact MetaHuman pipeline).
	USkeletalMeshComponent* DriverMesh = GetMesh();
	DriverMesh->SetRelativeLocation(FVector(0.f, 0.f, -90.f));
	DriverMesh->SetRelativeRotation(FRotator(0.f, -90.f, 0.f));
	DriverMesh->SetVisibility(false, false);
	DriverMesh->SetCastShadow(false);
	DriverMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	DriverMesh->bEnableUpdateRateOptimizations = true;

	MetaHumanBody = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MetaHumanBody"));
	MetaHumanBody->SetupAttachment(DriverMesh);
	MetaHumanBody->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	MetaHumanBody->bEnableUpdateRateOptimizations = true;
	MetaHumanBody->SetCastShadow(true);

	MetaHumanFace = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MetaHumanFace"));
	MetaHumanFace->SetupAttachment(MetaHumanBody);
	MetaHumanFace->bEnableUpdateRateOptimizations = true;
	MetaHumanFace->SetCastShadow(true);

	MetaHumanTop = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MetaHumanTop"));
	MetaHumanTop->SetupAttachment(MetaHumanBody);
	MetaHumanTop->bEnableUpdateRateOptimizations = true;
	MetaHumanTop->SetCastShadow(true);

	MetaHumanBottom = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MetaHumanBottom"));
	MetaHumanBottom->SetupAttachment(MetaHumanBody);
	MetaHumanBottom->bEnableUpdateRateOptimizations = true;
	MetaHumanBottom->SetCastShadow(true);

	MetaHumanShoes = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MetaHumanShoes"));
	MetaHumanShoes->SetupAttachment(MetaHumanBody);
	MetaHumanShoes->bEnableUpdateRateOptimizations = true;
	MetaHumanShoes->SetCastShadow(true);

	HelmetMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ProtoHelmet"));
	HelmetMesh->SetupAttachment(MetaHumanBody, TEXT("head"));
	HelmetMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	HelmetMesh->SetCanEverAffectNavigation(false);

	GrilleMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ProtoGrille"));
	GrilleMesh->SetupAttachment(MetaHumanBody, TEXT("head"));
	GrilleMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GrilleMesh->SetCanEverAffectNavigation(false);

	HurleyMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ProtoHurley"));
	HurleyMesh->SetupAttachment(MetaHumanBody, TEXT("hand_r"));
	HurleyMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	HurleyMesh->SetCanEverAffectNavigation(false);
}

void AHurlMetaHumanProtoCharacter::BeginPlay()
{
	Super::BeginPlay();
	Tags.AddUnique(ProtoActorTag);
	if (!GetController())
	{
		SpawnDefaultController();
	}
	SetupMetaHumanRig();
	ApplyKitMaterials();
	AttachHurlingGear();
	ApplyLODForCameraDistance(2500.0, false);
}

void AHurlMetaHumanProtoCharacter::SetupMetaHumanRig()
{
	USkeletalMeshComponent* DriverMesh = GetMesh();
	if (USkeletalMesh* DriverAsset = LoadQuiet<USkeletalMesh>(DriverMeshPath))
	{
		DriverMesh->SetSkeletalMesh(DriverAsset);
	}
	if (UClass* DriverAnimCls = StaticLoadClass(UAnimInstance::StaticClass(), nullptr, DriverAnimBPPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
	{
		DriverMesh->SetAnimInstanceClass(DriverAnimCls);
	}
	DriverMesh->SetVisibility(false, false);

	if (USkeletalMesh* BodyAsset = LoadQuiet<USkeletalMesh>(MHBodyMeshPath))
	{
		MetaHumanBody->SetSkeletalMesh(BodyAsset);
	}
	if (UClass* RetargetCls = StaticLoadClass(UAnimInstance::StaticClass(), nullptr, MHRetargetAnimBPClassPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
	{
		MetaHumanBody->SetAnimInstanceClass(RetargetCls);
	}
	MetaHumanBody->AddTickPrerequisiteComponent(DriverMesh);

	if (USkeletalMesh* FaceAsset = LoadQuiet<USkeletalMesh>(MHFaceMeshPath))
	{
		MetaHumanFace->SetSkeletalMesh(FaceAsset);
		MetaHumanFace->SetLeaderPoseComponent(MetaHumanBody, true);
	}
	if (USkeletalMesh* TopAsset = LoadQuiet<USkeletalMesh>(MHTopMeshPath))
	{
		MetaHumanTop->SetSkeletalMesh(TopAsset);
		MetaHumanTop->SetLeaderPoseComponent(MetaHumanBody, true);
	}
	if (USkeletalMesh* BottomAsset = LoadQuiet<USkeletalMesh>(MHBottomMeshPath))
	{
		MetaHumanBottom->SetSkeletalMesh(BottomAsset);
		MetaHumanBottom->SetLeaderPoseComponent(MetaHumanBody, true);
	}
	if (USkeletalMesh* ShoesAsset = LoadQuiet<USkeletalMesh>(MHShoesMeshPath))
	{
		MetaHumanShoes->SetSkeletalMesh(ShoesAsset);
		MetaHumanShoes->SetLeaderPoseComponent(MetaHumanBody, true);
	}
}

void AHurlMetaHumanProtoCharacter::ApplyKitMaterials()
{
	UMaterialInterface* BaseMat = LoadQuiet<UMaterialInterface>(TEXT("/Game/Ashfield/Hurler/M_HurlerTint.M_HurlerTint"));
	if (!BaseMat)
	{
		return;
	}
	// Match Ashfield Home (royal blue / white) and Kilross Away (crimson / navy-charcoal) kit colours.
	const FColor JerseyColor = bHomeTeam ? FColor(20, 102, 146) : FColor(168, 34, 34);
	const FColor ShortsColor = bHomeTeam ? FColor(238, 240, 236) : FColor(26, 30, 38);
	const FColor BootColor = FColor(24, 26, 30);

	if (MetaHumanTop && MetaHumanTop->GetNumMaterials() > 0)
	{
		MetaHumanTop->SetMaterial(0, HurlingVisuals::Tint(BaseMat, MetaHumanTop, JerseyColor));
	}
	if (MetaHumanBottom && MetaHumanBottom->GetNumMaterials() > 0)
	{
		MetaHumanBottom->SetMaterial(0, HurlingVisuals::Tint(BaseMat, MetaHumanBottom, ShortsColor));
	}
	if (MetaHumanShoes)
	{
		for (int32 Slot = 0; Slot < MetaHumanShoes->GetNumMaterials(); ++Slot)
		{
			MetaHumanShoes->SetMaterial(Slot, HurlingVisuals::Tint(BaseMat, MetaHumanShoes, BootColor));
		}
	}
}

void AHurlMetaHumanProtoCharacter::AttachHurlingGear()
{
	UMaterialInterface* BaseMat = LoadQuiet<UMaterialInterface>(TEXT("/Game/Ashfield/Hurler/M_HurlerTint.M_HurlerTint"));
	const USkeletalMesh* BodyAsset = MetaHumanBody ? MetaHumanBody->GetSkeletalMeshAsset() : nullptr;
	if (!BodyAsset || !BaseMat)
	{
		return;
	}

	const FReferenceSkeleton& RefSkel = BodyAsset->GetRefSkeleton();
	const int32 HeadIdx = RefSkel.FindBoneIndex(TEXT("head"));
	const int32 HandRIdx = RefSkel.FindBoneIndex(TEXT("hand_r"));

	if (HeadIdx != INDEX_NONE)
	{
		const FTransform HeadRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, HeadIdx);
		const FVector HeadLoc = HeadRef.GetLocation();
		const FRotator Facing(0.0, 90.0, 0.0);

		if (UStaticMesh* HelmetAsset = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Helmet")))
		{
			HelmetMesh->SetStaticMesh(HelmetAsset);
			// Seat helmet rim cleanly above Kellan's eyebrows so eyes & bridge of nose read clearly through the faceguard.
			const FTransform WorldRest(Facing, HeadLoc + FVector(0.0, -2.2, 13.0), FVector(0.232, 0.218, 0.146));
			HelmetMesh->SetRelativeTransform(WorldRest.GetRelativeTransform(HeadRef));
			const FColor HelmetColor = bHomeTeam ? FColor(26, 62, 152) : FColor(168, 34, 34);
			HelmetMesh->SetMaterialByName(TEXT("Helmet"), HurlingVisuals::Tint(BaseMat, HelmetMesh, HelmetColor));
			HelmetMesh->SetMaterialByName(TEXT("HelmetTrim"), HurlingVisuals::Tint(BaseMat, HelmetMesh, FColor(30, 36, 44)));
		}
		if (UStaticMesh* GrilleAsset = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Meshes"), TEXT("SM_Grille")))
		{
			GrilleMesh->SetStaticMesh(GrilleAsset);
			const FTransform WorldRest(Facing, HeadLoc + FVector(0.0, -1.2, 2.2), FVector(0.218, 0.215, 0.195));
			GrilleMesh->SetRelativeTransform(WorldRest.GetRelativeTransform(HeadRef));
			GrilleMesh->SetMaterialByName(TEXT("Steel"), HurlingVisuals::Tint(BaseMat, GrilleMesh, FColor(152, 162, 168)));
		}
	}

	if (HandRIdx != INDEX_NONE)
	{
		if (UStaticMesh* HurleyAsset = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Hurler"), TEXT("SM_AshfieldHurley")))
		{
			const FTransform HandRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, HandRIdx);
			// Natural forward-down athletic carry (~25 deg below horizontal in component space; +Y is forward).
			const FVector ShaftDir = FVector(0.08, 0.90, -0.43).GetSafeNormal();
			const FQuat HurleyRot = FRotationMatrix::MakeFromZY(ShaftDir, -FVector::ForwardVector).ToQuat();
			const FTransform WorldRest(HurleyRot, HandRef.GetLocation() + FVector(0.0, 2.5, -2.0), FVector(1.0));
			HurleyMesh->SetStaticMesh(HurleyAsset);
			HurleyMesh->SetRelativeTransform(WorldRest.GetRelativeTransform(HandRef));
			HurleyMesh->SetMaterialByName(TEXT("Ash"), HurlingVisuals::Tint(BaseMat, HurleyMesh, FColor(214, 182, 128)));
			HurleyMesh->SetMaterialByName(TEXT("Tape"), HurlingVisuals::Tint(BaseMat, HurleyMesh, FColor(34, 38, 42)));
		}
	}
}

void AHurlMetaHumanProtoCharacter::ConfigureTeam(bool bInHomeTeam, int32 InShirtNumber)
{
	bHomeTeam = bInHomeTeam;
	ShirtNumber = InShirtNumber;
	ApplyKitMaterials();
	AttachHurlingGear();
}

void AHurlMetaHumanProtoCharacter::SetDemoPatrol(bool bEnable, const FVector& InAnchor, float InRadiusCm, float InPhaseRad, bool bInSprint)
{
	bDemoPatrol = bEnable;
	PatrolAnchor = InAnchor;
	PatrolRadiusCm = FMath::Max(150.f, InRadiusCm);
	PatrolPhaseRad = InPhaseRad;
	bPatrolSprint = bInSprint;
	PatrolTime = 0.f;
	if (UCharacterMovementComponent* CMC = GetCharacterMovement())
	{
		CMC->MaxWalkSpeed = bPatrolSprint ? 680.f : 440.f;
	}
}

void AHurlMetaHumanProtoCharacter::SetMoveInput(const FVector2D& WorldXY, bool bSprint)
{
	ScriptedInput = WorldXY.GetClampedToMaxSize(1.0);
	if (UCharacterMovementComponent* CMC = GetCharacterMovement())
	{
		CMC->MaxWalkSpeed = bSprint ? 740.f : 520.f;
	}
}

void AHurlMetaHumanProtoCharacter::ApplyLODForCameraDistance(double DistanceCm, bool bAllowCloseupLOD)
{
	const int32 Override = CVarProtoForceLOD.GetValueOnGameThread();
	int32 TargetLOD = 3;
	if (Override >= 0)
	{
		TargetLOD = FMath::Clamp(Override, 0, 5);
	}
	else if (bAllowCloseupLOD && DistanceCm < 750.0)
	{
		TargetLOD = 0;
	}
	else if (bAllowCloseupLOD && DistanceCm < 1200.0)
	{
		TargetLOD = 1;
	}
	else
	{
		// Broadcast distance (> 12 m): lock to LOD 3 for stable 60 fps and zero LOD popping across broadcast zoom.
		TargetLOD = 3;
	}

	if (TargetLOD == CurrentForcedLOD)
	{
		return;
	}
	CurrentForcedLOD = TargetLOD;

	// UE SetForcedLOD is 1-based (1 = LOD0, 4 = LOD3).
	const int32 ForcedLodArg = TargetLOD + 1;
	const bool bDisableHeavyPostProcess = (TargetLOD >= 2);
	USkeletalMeshComponent* Parts[] = { MetaHumanBody, MetaHumanFace, MetaHumanTop, MetaHumanBottom, MetaHumanShoes };
	for (USkeletalMeshComponent* Part : Parts)
	{
		if (Part)
		{
			Part->SetForcedLOD(ForcedLodArg);
			Part->SetDisablePostProcessBlueprint(bDisableHeavyPostProcess);
		}
	}
	// Budget distant broadcast players' driver Pose Search + retarget tick interval to 30 Hz (0.033s) while close-up runs full rate.
	const float AnimTickInterval = (TargetLOD >= 3) ? (1.f / 30.f) : 0.f;
	if (USkeletalMeshComponent* DriverMesh = GetMesh())
	{
		DriverMesh->SetComponentTickInterval(AnimTickInterval);
	}
	if (MetaHumanBody)
	{
		MetaHumanBody->SetComponentTickInterval(AnimTickInterval);
	}
}

void AHurlMetaHumanProtoCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (bDemoPatrol)
	{
		PatrolTime += DeltaSeconds;
		const float Angle = PatrolPhaseRad + PatrolTime * (bPatrolSprint ? 0.95f : 0.65f);
		const FVector Target = PatrolAnchor + FVector(FMath::Cos(Angle) * PatrolRadiusCm, FMath::Sin(Angle) * PatrolRadiusCm * 0.72f, 0.0);
		FVector Delta = Target - GetActorLocation();
		Delta.Z = 0.0;
		if (Delta.SizeSquared() > 900.0)
		{
			AddMovementInput(Delta.GetSafeNormal(), 1.0f);
		}
	}
	else if (!ScriptedInput.IsNearlyZero())
	{
		AddMovementInput(FVector(ScriptedInput.X, ScriptedInput.Y, 0.0), 1.0f);
	}

	// Update distance-based LOD smoothly every 0.15 s against the active player camera.
	// Elevated broadcast cameras (Z > 450 cm) always keep LOD 3 so broadcast zoom sweeps never pop LODs.
	LodUpdateTimer += DeltaSeconds;
	if (LodUpdateTimer >= 0.15f)
	{
		LodUpdateTimer = 0.f;
		if (const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
		{
			FVector CamLoc = FVector::ZeroVector;
			FRotator CamRot = FRotator::ZeroRotator;
			PC->GetPlayerViewPoint(CamLoc, CamRot);
			const double Dist = FVector::Dist(CamLoc, GetActorLocation());
			const bool bCloseup = (CamLoc.Z < 450.0) && (Dist < 1000.0) && (CVarCloseupLODCount.GetValueOnGameThread() > 0);
			ApplyLODForCameraDistance(Dist, bCloseup);
		}
	}
}

namespace
{
	FAutoConsoleCommandWithWorldAndArgs CmdSpawnMetaHumanProto(
		TEXT("hurl.Debug.SpawnMetaHumanProto"),
		TEXT("Phase 2.1: Spawns a GASP-driven MetaHuman hurler prototype 135 cm beside the controlled player. Args: [away] [run]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World || !World->IsGameWorld())
			{
				return;
			}
			bool bHome = true;
			bool bRun = false;
			for (const FString& Arg : Args)
			{
				if (Arg.Equals(TEXT("away"), ESearchCase::IgnoreCase)) { bHome = false; }
				if (Arg.Equals(TEXT("run"), ESearchCase::IgnoreCase)) { bRun = true; }
			}

			APlayerController* PC = World->GetFirstPlayerController();
			const APawn* Pawn = PC ? PC->GetPawn() : nullptr;
			FVector SpawnLoc(0.0, 135.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			FRotator SpawnRot(0.0, 0.0, 0.0);
			if (Pawn)
			{
				SpawnLoc = Pawn->GetActorLocation() + FVector(0.0, 135.0, 0.0);
				SpawnRot = FRotator(0.0, Pawn->GetActorRotation().Yaw, 0.0);
			}

			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
			if (AHurlMetaHumanProtoCharacter* MH = World->SpawnActor<AHurlMetaHumanProtoCharacter>(
				AHurlMetaHumanProtoCharacter::StaticClass(), SpawnLoc, SpawnRot, Params))
			{
				MH->ConfigureTeam(bHome, 8);
				if (bRun)
				{
					MH->SetDemoPatrol(true, SpawnLoc, 450.f, 0.f, false);
				}
				UE_LOG(LogHurlingGame, Display, TEXT("Phase 2.1: Spawned AHurlMetaHumanProtoCharacter at (%.1f, %.1f, %.1f)"),
					SpawnLoc.X, SpawnLoc.Y, SpawnLoc.Z);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs CmdSpawn30MetaHumans(
		TEXT("hurl.Debug.Spawn30MetaHumans"),
		TEXT("Phase 2.1 Go/No-Go benchmark: spawns 30 live GASP-driven MetaHuman hurlers in 15v15 formation across the pitch."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World || !World->IsGameWorld())
			{
				return;
			}

			// Clear any previous prototype actors first.
			for (TActorIterator<AHurlMetaHumanProtoCharacter> It(World); It; ++It)
			{
				if (IsValid(*It))
				{
					It->Destroy();
				}
			}

			// Hide legacy match hurlers so GPU/CPU stats measure 30 pure MetaHumans cleanly.
			for (TActorIterator<AHurlingPlayer> It(World); It; ++It)
			{
				if (IsValid(*It))
				{
					It->SetActorHiddenInGame(true);
				}
			}

			// Realistic 15v15 midfield & half-line spread visible inside the broadcast frame around midfield.
			int32 Spawned = 0;
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
			for (int32 Team = 0; Team < 2; ++Team)
			{
				const bool bHome = (Team == 0);
				const double SideSign = bHome ? -1.0 : 1.0;
				for (int32 i = 0; i < 15; ++i)
				{
					const int32 Row = i / 5;   // 0, 1, 2
					const int32 Col = i % 5;   // 0..4
					const double X = SideSign * (220.0 + Row * 480.0) + ((Col % 2) * 120.0 - 60.0);
					const double Y = -1400.0 + Col * 700.0 + (bHome ? -90.0 : 90.0);
					const FVector Loc(X, Y, HurlingPractice::CapsuleHalfHeight + 2.0);
					const FRotator Rot(0.0, bHome ? 0.0 : 180.0, 0.0);
					if (AHurlMetaHumanProtoCharacter* MH = World->SpawnActor<AHurlMetaHumanProtoCharacter>(
						AHurlMetaHumanProtoCharacter::StaticClass(), Loc, Rot, Params))
					{
						MH->ConfigureTeam(bHome, i + 1);
						MH->SetDemoPatrol(true, Loc, 420.f + (i % 3) * 140.f, static_cast<float>(i) * 0.85f, (i % 4) == 0);
						MH->ApplyLODForCameraDistance(2700.0, false);
						++Spawned;
					}
				}
			}
			UE_LOG(LogHurlingGame, Display, TEXT("Phase 2.1: Spawned %d live GASP-animated MetaHuman hurlers on pitch (15v15)."), Spawned);
		}));
}

bool UHurlPhase21CaptureSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	FString OutDir;
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld() && FParse::Value(FCommandLine::Get(), TEXT("Phase21Capture="), OutDir);
}

void UHurlPhase21CaptureSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	FParse::Value(FCommandLine::Get(), TEXT("Phase21Capture="), OutputDir);
	OutputDir.TrimQuotesInline();
	if (!FParse::Value(FCommandLine::Get(), TEXT("Phase21Mode="), Mode))
	{
		Mode = TEXT("compare");
	}
	Mode.TrimQuotesInline();
	IFileManager::Get().MakeDirectory(*OutputDir, true);
	TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &UHurlPhase21CaptureSubsystem::Tick));
	UE_LOG(LogHurlingGame, Display, TEXT("Phase 2.1 Capture Subsystem started: mode=%s out=%s"), *Mode, *OutputDir);
}

void UHurlPhase21CaptureSubsystem::Deinitialize()
{
	if (TickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		TickerHandle.Reset();
	}
	Super::Deinitialize();
}

bool UHurlPhase21CaptureSubsystem::Tick(float DeltaSeconds)
{
	UWorld* WorldObj = GetWorld();
	APlayerController* PC = WorldObj ? WorldObj->GetFirstPlayerController() : nullptr;
	if (!WorldObj || !PC)
	{
		return true;
	}

	Elapsed += DeltaSeconds;
	StepTimer += DeltaSeconds;

	const auto PlaceCamera = [this, WorldObj, PC](const FVector& Loc, const FVector& Target, float FovDeg)
	{
		if (!OverrideCam.IsValid())
		{
			OverrideCam = WorldObj->SpawnActor<ACameraActor>();
		}
		if (ACameraActor* Cam = OverrideCam.Get())
		{
			Cam->SetActorLocationAndRotation(Loc, (Target - Loc).Rotation());
			if (UCameraComponent* CC = Cam->GetCameraComponent())
			{
				CC->SetFieldOfView(FovDeg);
				HurlingCameraOptics::ApplyBroadcastPostProcess(
					CC->PostProcessSettings, *GetDefault<UHurlingLookSettings>(), false, 0.f);
			}
			PC->SetViewTarget(Cam);
		}
	};

	if (Mode.Equals(TEXT("compare"), ESearchCase::IgnoreCase))
	{
		// Step 0: Place Legacy hurler at (-90, 0) and MetaHuman at (+90, 0) cleanly side-by-side facing +Y (toward broadcast/close-up camera).
		if (Step == 0 && Elapsed > 0.5)
		{
			PC->ConsoleCommand(TEXT("ShowHUD 0"), false);
			if (AHurlingPlayer* Legacy = Cast<AHurlingPlayer>(PC->GetPawn()))
			{
				Legacy->SetActorLocationAndRotation(FVector(-95.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0), FRotator(0.0, 90.0, 0.0));
			}
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
			if (AHurlMetaHumanProtoCharacter* MH = WorldObj->SpawnActor<AHurlMetaHumanProtoCharacter>(
				AHurlMetaHumanProtoCharacter::StaticClass(),
				FVector(95.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0),
				FRotator(0.0, 90.0, 0.0), Params))
			{
				MH->ConfigureTeam(true, 8);
				MH->ApplyLODForCameraDistance(2700.0, false);
			}
			// Tighter Section 8.0.2 broadcast framing (Distance=2720, Pitch=-23.5 deg, FOV=43.5 deg).
			const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
			const FRotator ArmRot(Look.BroadcastPitch, HurlingPractice::BroadcastYaw, 0.0);
			const FVector Focus(0.0, 0.0, 95.0);
			const FVector CamLoc = Focus - ArmRot.Vector() * Look.BroadcastDistance;
			PlaceCamera(CamLoc, Focus, Look.BroadcastFov);
			Step = 1;
			StepTimer = 0.0;
		}
		else if (Step == 1 && StepTimer > 3.0)
		{
			FScreenshotRequest::RequestScreenshot(FPaths::Combine(OutputDir, TEXT("01_Broadcast_Comparison.png")), false, false);
			Step = 2;
			StepTimer = 0.0;
		}
		else if (Step == 2 && StepTimer > 0.8)
		{
			// Clean 3.2 m front close-up replay camera framing BOTH full heads, helmets, torsos, hands & hurleys side-by-side.
			for (TActorIterator<AHurlMetaHumanProtoCharacter> It(WorldObj); It; ++It)
			{
				if (IsValid(*It))
				{
					It->ApplyLODForCameraDistance(300.0, true);
				}
			}
			PlaceCamera(FVector(0.0, 325.0, 142.0), FVector(0.0, 0.0, 128.0), 42.0f);
			Step = 3;
			StepTimer = 0.0;
		}
		else if (Step == 3 && StepTimer > 1.5)
		{
			FScreenshotRequest::RequestScreenshot(FPaths::Combine(OutputDir, TEXT("02_Replay_Closeup_3m.png")), false, false);
			Step = 4;
			StepTimer = 0.0;
		}
		else if (Step == 4 && StepTimer > 0.8)
		{
			RequestEngineExit(TEXT("Phase 2.1 compare captures complete"));
			return false;
		}
		return true;
	}

	// Mode == "bench30": 30 live GASP-animated MetaHumans on AshfieldPark stadium pitch + crowd + stat unit/gpu.
	if (Step == 0 && Elapsed > 0.6)
	{
		PC->ConsoleCommand(TEXT("ShowHUD 0"), false);
		PC->ConsoleCommand(TEXT("hurl.Debug.Spawn30MetaHumans"), false);
		PC->ConsoleCommand(TEXT("stat unit"), false);
		PC->ConsoleCommand(TEXT("stat gpu"), false);
		const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
		const FRotator ArmRot(Look.BroadcastPitch, HurlingPractice::BroadcastYaw, 0.0);
		const FVector Focus(0.0, 0.0, 95.0);
		PlaceCamera(Focus - ArmRot.Vector() * Look.BroadcastDistance, Focus, Look.BroadcastFov);
		Step = 1;
		StepTimer = 0.0;
	}
	else if (Step == 1 && StepTimer > 4.0)
	{
		// Steady-state 5-second GPU/CPU measurement window + broadcast zoom sweep check (2200..3100 cm).
		const double FrameMs = static_cast<double>(DeltaSeconds) * 1000.0;
		const double GameMs = FPlatformTime::ToMilliseconds(GGameThreadTime);
		const double GpuMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
		if (FrameMs > 0.1 && FrameMs < 500.0)
		{
			FrameMsSamples.Add(FrameMs);
			GameMsSamples.Add(GameMs);
			GpuMsSamples.Add(GpuMs);
		}

		// Sweep broadcast distance gently between 2200 cm and 3100 cm during the last 2 seconds to verify 0 LOD pops.
		if (StepTimer > 7.0 && StepTimer < 9.5)
		{
			const double Alpha = (StepTimer - 7.0) / 2.5;
			const double SweepDist = FMath::Lerp(2200.0, 3100.0, 0.5 - 0.5 * FMath::Cos(Alpha * PI * 2.0));
			const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
			const FRotator ArmRot(Look.BroadcastPitch, HurlingPractice::BroadcastYaw, 0.0);
			const FVector Focus(0.0, 0.0, 95.0);
			PlaceCamera(Focus - ArmRot.Vector() * SweepDist, Focus, Look.BroadcastFov);
			for (TActorIterator<AHurlMetaHumanProtoCharacter> It(WorldObj); It; ++It)
			{
				if (IsValid(*It) && It->GetActiveForcedLOD() != 3)
				{
					++LodChangesDuringZoom;
				}
			}
		}

		if (StepTimer > 9.5)
		{
			const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
			const FRotator ArmRot(Look.BroadcastPitch, HurlingPractice::BroadcastYaw, 0.0);
			const FVector Focus(0.0, 0.0, 95.0);
			PlaceCamera(Focus - ArmRot.Vector() * Look.BroadcastDistance, Focus, Look.BroadcastFov);
			FScreenshotRequest::RequestScreenshot(FPaths::Combine(OutputDir, TEXT("03_30_MetaHumans_Stadium_StatUnit.png")), true, false);
			Step = 2;
			StepTimer = 0.0;
		}
	}
	else if (Step == 2 && StepTimer > 0.8)
	{
		auto Stats = [](TArray<double> Arr, double& Mean, double& P95)
		{
			Mean = 0.0; P95 = 0.0;
			if (Arr.IsEmpty()) { return; }
			Arr.Sort();
			double Sum = 0.0;
			for (double V : Arr) { Sum += V; }
			Mean = Sum / Arr.Num();
			P95 = Arr[FMath::Clamp(static_cast<int32>(Arr.Num() * 0.95), 0, Arr.Num() - 1)];
		};
		double FrameMean, FrameP95, GameMean, GameP95, GpuMean, GpuP95;
		Stats(FrameMsSamples, FrameMean, FrameP95);
		Stats(GameMsSamples, GameMean, GameP95);
		Stats(GpuMsSamples, GpuMean, GpuP95);
		const double MeanFps = FrameMean > 0.01 ? 1000.0 / FrameMean : 0.0;
		const bool bPassBudget = (MeanFps >= 60.0) && (GpuMean <= 14.0) && (LodChangesDuringZoom == 0);

		const FString Json = FString::Printf(
			TEXT("{\n  \"samples\": %d,\n  \"mean_fps\": %.2f,\n  \"frame_ms_mean\": %.2f,\n  \"frame_ms_p95\": %.2f,\n  \"game_ms_mean\": %.2f,\n  \"game_ms_p95\": %.2f,\n  \"gpu_ms_mean\": %.2f,\n  \"gpu_ms_p95\": %.2f,\n  \"lod_pops_during_zoom\": %d,\n  \"go_budget_pass\": %s\n}\n"),
			FrameMsSamples.Num(), MeanFps, FrameMean, FrameP95, GameMean, GameP95, GpuMean, GpuP95,
			LodChangesDuringZoom, bPassBudget ? TEXT("true") : TEXT("false"));
		FFileHelper::SaveStringToFile(Json, *FPaths::Combine(OutputDir, TEXT("bench_30mh.json")));
		UE_LOG(LogHurlingGame, Display, TEXT("PHASE21_BENCH30: %s"), *Json.Replace(TEXT("\n"), TEXT(" ")));
		RequestEngineExit(TEXT("Phase 2.1 30-MetaHuman benchmark complete"));
		return false;
	}
	return true;
}
