#include "HurlMetaHumanProtoCharacter.h"

#include "Animation/AnimInstance.h"
#include "HAL/IConsoleManager.h"
#include "HurlingGame.h"
#include "Misc/PackageName.h"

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

#if WITH_EDITOR
	constexpr const TCHAR* MHSkeletonPath =
		TEXT("/Game/MetaHumans/Common/Female/Medium/NormalWeight/Body/metahuman_base_skel.metahuman_base_skel");
	constexpr const TCHAR* MHRetargeterPath =
		TEXT("/Game/ThirdParty/GASP/MetaHumans/Common/Common/Rigs/RTG_UEFN_to_Metahuman_nrw.RTG_UEFN_to_Metahuman_nrw");
	constexpr const TCHAR* MHRetargetAnimBPPkg =
		TEXT("/Game/MetaHumans/ABP_MetaHuman_Retarget_Ref");
#endif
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
