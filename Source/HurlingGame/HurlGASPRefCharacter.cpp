#include "HurlGASPRefCharacter.h"

#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "HurlingGame.h"
#include "Misc/PackageName.h"
#include "PoseSearch/MotionMatchingAnimNodeLibrary.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "PoseSearch/PoseSearchLibrary.h"
#include "PoseSearch/PoseSearchResult.h"

#if WITH_EDITOR
#include "AnimGraphNode_Inertialization.h"
#include "AnimGraphNode_MotionMatching.h"
#include "AnimGraphNode_PoseSearchHistoryCollector.h"
#include "AnimGraphNode_Root.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/Skeleton.h"
#include "AnimationGraph.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraphSchema_K2.h"
#include "Factories/AnimBlueprintFactory.h"
#include "K2Node_VariableGet.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	TAutoConsoleVariable<int32> CVarUseLegacyMesh(
		TEXT("hurl.Char.UseLegacyMesh"),
		0,
		TEXT("0 = MetaHuman UE5 rig (default from Phase 3), 1 = legacy 59-bone Ashfield hurler mesh/skeleton."),
		ECVF_Default);

	constexpr const TCHAR* GaspMeshPath =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin.SKM_UEFN_Mannequin");
	constexpr const TCHAR* GaspSkeletonPath =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SK_UEFN_Mannequin.SK_UEFN_Mannequin");
	constexpr const TCHAR* GaspAnimBPPackage =
		TEXT("/Game/ThirdParty/GASP/ABP_GASP_CMC_Ref");
	constexpr const TCHAR* GaspAnimBPClassPath =
		TEXT("/Game/ThirdParty/GASP/ABP_GASP_CMC_Ref.ABP_GASP_CMC_Ref_C");

	UPoseSearchDatabase* LoadGaspDatabase(const TCHAR* AssetName)
	{
		const FString PkgPath = FString::Printf(
			TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Animations/MotionMatchingData/Databases/Dense/%s"),
			AssetName);
		if (!FPackageName::DoesPackageExist(PkgPath))
		{
			return nullptr;
		}
		const FString ObjPath = FString::Printf(TEXT("%s.%s"), *PkgPath, AssetName);
		return LoadObject<UPoseSearchDatabase>(nullptr, *ObjPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
	}
}

namespace HurlingChar
{
	bool UseLegacyMesh()
	{
		return CVarUseLegacyMesh.GetValueOnAnyThread() != 0;
	}
}

UHurlGASPAnimInstance::UHurlGASPAnimInstance()
{
	TrajectoryData.RotateTowardsMovementSpeed = 10.f;
	TrajectoryData.MaxControllerYawRate = 70.f;
	TrajectoryData.BendVelocityTowardsAcceleration = 0.2f;
}

void UHurlGASPAnimInstance::EnsureDatabasesLoaded()
{
	if (!AllLoadedDatabases.IsEmpty())
	{
		return;
	}

	auto AddTo = [this](TArray<TObjectPtr<UPoseSearchDatabase>>& Bucket, const TCHAR* Name)
	{
		if (UPoseSearchDatabase* DB = LoadGaspDatabase(Name))
		{
			Bucket.AddUnique(DB);
			AllLoadedDatabases.AddUnique(DB);
			if (!DefaultDatabase)
			{
				DefaultDatabase = DB;
			}
		}
	};

	AddTo(IdleDatabases, TEXT("PSD_Dense_Stand_Idles"));
	AddTo(IdleDatabases, TEXT("PSD_Dense_Stand_TurnInPlace"));

	AddTo(WalkDatabases, TEXT("PSD_Dense_Stand_Walk_Starts"));
	AddTo(WalkDatabases, TEXT("PSD_Dense_Stand_Walk_Loops"));
	AddTo(WalkDatabases, TEXT("PSD_Dense_Stand_Walk_Pivots"));
	AddTo(WalkDatabases, TEXT("PSD_Dense_Stand_Walk_SpinTransition"));

	AddTo(RunDatabases, TEXT("PSD_Dense_Stand_Run_Starts"));
	AddTo(RunDatabases, TEXT("PSD_Dense_Stand_Run_Loops"));
	AddTo(RunDatabases, TEXT("PSD_Dense_Stand_Run_Pivots"));
	AddTo(RunDatabases, TEXT("PSD_Dense_Stand_Run_SpinTransition"));

	AddTo(SprintDatabases, TEXT("PSD_Dense_Stand_Sprint_Starts"));
	AddTo(SprintDatabases, TEXT("PSD_Dense_Stand_Sprint_Loops"));
	AddTo(SprintDatabases, TEXT("PSD_Dense_Stand_Sprint_Pivots"));

	AddTo(StopDatabases, TEXT("PSD_Dense_Stand_Walk_Stops"));
	AddTo(StopDatabases, TEXT("PSD_Dense_Stand_Run_Stops"));
	AddTo(StopDatabases, TEXT("PSD_Dense_Stand_Sprint_Stops"));
	AddTo(StopDatabases, TEXT("PSD_Dense_Stand_Idles"));
}

void UHurlGASPAnimInstance::NativeInitializeAnimation()
{
	Super::NativeInitializeAnimation();
	EnsureDatabasesLoaded();
	bTrajectoryInitialized = false;
	DesiredControllerYawLastUpdate = 0.f;
	SearchUpdateCount = 0;
}

void UHurlGASPAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
	Super::NativeUpdateAnimation(DeltaSeconds);
	EnsureDatabasesLoaded();

	const ACharacter* Char = Cast<ACharacter>(TryGetPawnOwner());
	const UCharacterMovementComponent* CMC = Char ? Char->GetCharacterMovement() : nullptr;

	if (CMC)
	{
		const FVector Vel2D(CMC->Velocity.X, CMC->Velocity.Y, 0.0);
		const FVector Accel2D(CMC->GetCurrentAcceleration().X, CMC->GetCurrentAcceleration().Y, 0.0);
		GroundSpeed = static_cast<float>(Vel2D.Size());
		bHasAcceleration = Accel2D.SizeSquared() > 25.0;
		if (bHasAcceleration && GroundSpeed > 150.f)
		{
			const double Dot = FVector::DotProduct(Vel2D.GetSafeNormal(), Accel2D.GetSafeNormal());
			bIsPivoting = Dot < 0.25;
		}
		else
		{
			bIsPivoting = false;
		}
	}
	else
	{
		GroundSpeed = 0.f;
		bHasAcceleration = false;
		bIsPivoting = false;
	}

	const float ClampedDt = FMath::Clamp(DeltaSeconds, 1.f / 240.f, 0.1f);
	if (!bTrajectoryInitialized && Char)
	{
		FPoseSearchTrajectoryData::FSampling Sampling;
		Sampling.NumHistorySamples = 10;
		Sampling.SecondsPerHistorySample = 0.04f;
		Sampling.NumPredictionSamples = 8;
		Sampling.SecondsPerPredictionSample = 0.2f;
		const USkeletalMeshComponent* MeshComp = Char->GetMesh();
		const FVector InitPos = MeshComp ? MeshComp->GetComponentLocation() : Char->GetActorLocation();
		const FQuat InitFacing = MeshComp ? MeshComp->GetComponentQuat() : Char->GetActorQuat();
		UPoseSearchTrajectoryLibrary::InitTrajectorySamples(Trajectory, InitPos, InitFacing, Sampling, ClampedDt);
		DesiredControllerYawLastUpdate = static_cast<float>(Char->GetActorRotation().Yaw);
		bTrajectoryInitialized = true;
	}

	FTransformTrajectory OutTrajectory;
	UPoseSearchTrajectoryLibrary::PoseSearchGenerateTransformTrajectory(
		this,
		TrajectoryData,
		ClampedDt,
		Trajectory,
		DesiredControllerYawLastUpdate,
		OutTrajectory,
		0.04f,
		10,
		0.2f,
		8);
	Trajectory = MoveTemp(OutTrajectory);
}

void UHurlGASPAnimInstance::OnMotionMatchingUpdate(const FAnimUpdateContext& Context, const FAnimNodeReference& Node)
{
	FMotionMatchingAnimNodeReference MMNode;
	bool bValid = false;
	UMotionMatchingAnimNodeLibrary::ConvertToMotionMatchingNodePure(Node, MMNode, bValid);
	if (!bValid)
	{
		return;
	}

	TArray<UPoseSearchDatabase*> Selected;
	const auto AppendBucket = [&Selected](const TArray<TObjectPtr<UPoseSearchDatabase>>& Bucket)
	{
		for (const TObjectPtr<UPoseSearchDatabase>& DB : Bucket)
		{
			if (DB)
			{
				Selected.AddUnique(DB.Get());
			}
		}
	};

	if (!bHasAcceleration && GroundSpeed < 20.f)
	{
		AppendBucket(IdleDatabases);
	}
	else if (!bHasAcceleration && GroundSpeed >= 20.f)
	{
		AppendBucket(StopDatabases);
	}
	else if (GroundSpeed > 575.f)
	{
		AppendBucket(SprintDatabases);
		AppendBucket(RunDatabases);
	}
	else if (GroundSpeed > 260.f)
	{
		AppendBucket(RunDatabases);
		AppendBucket(SprintDatabases);
	}
	else
	{
		AppendBucket(WalkDatabases);
		AppendBucket(RunDatabases);
	}

	if (Selected.IsEmpty())
	{
		AppendBucket(AllLoadedDatabases);
	}

	if (!Selected.IsEmpty())
	{
		const EPoseSearchInterruptMode InterruptMode = bIsPivoting
			? EPoseSearchInterruptMode::InterruptOnDatabaseChange
			: EPoseSearchInterruptMode::DoNotInterrupt;
		UMotionMatchingAnimNodeLibrary::SetDatabasesToSearch(MMNode, Selected, InterruptMode);
	}
}

void UHurlGASPAnimInstance::OnMotionMatchingStateUpdated(const FAnimUpdateContext& Context, const FAnimNodeReference& Node)
{
	FMotionMatchingAnimNodeReference MMNode;
	bool bValid = false;
	UMotionMatchingAnimNodeLibrary::ConvertToMotionMatchingNodePure(Node, MMNode, bValid);
	if (!bValid)
	{
		return;
	}

	FPoseSearchBlueprintResult Result;
	bool bResultValid = false;
	UMotionMatchingAnimNodeLibrary::GetMotionMatchingSearchResult(MMNode, Result, bResultValid);
	++SearchUpdateCount;
	if (bResultValid)
	{
		LastSelectedDatabaseName = Result.SelectedDatabase ? Result.SelectedDatabase->GetName() : FString();
		LastSelectedAnimName = Result.SelectedAnim ? Result.SelectedAnim->GetName() : FString();
		LastSearchCost = Result.SearchCost;
		LastPlayRate = Result.WantedPlayRate;
	}
}

#if WITH_EDITOR
namespace
{
	template <typename TValue>
	void SetStructPropertyValue(const UScriptStruct* StructType, void* StructPtr, const TCHAR* PropName, const TValue& Value)
	{
		if (FProperty* Prop = StructType->FindPropertyByName(PropName))
		{
			if (TValue* Dest = Prop->ContainerPtrToValuePtr<TValue>(StructPtr))
			{
				*Dest = Value;
			}
		}
	}

	UEdGraphPin* FindPosePin(UEdGraphNode* Node, EEdGraphPinDirection Dir)
	{
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin && Pin->Direction == Dir && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct)
			{
				const UScriptStruct* PinStruct = Cast<UScriptStruct>(Pin->PinType.PinSubCategoryObject.Get());
				if (PinStruct && PinStruct->GetName().Contains(TEXT("PoseLink")))
				{
					return Pin;
				}
			}
		}
		return nullptr;
	}
}

bool UHurlGASPAnimInstance::BuildAndSaveGASPRefAnimBP()
{
	USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, GaspSkeletonPath);
	if (!Skeleton)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: Missing skeleton %s"), GaspSkeletonPath);
		return false;
	}

	UPoseSearchDatabase* IdleDB = LoadGaspDatabase(TEXT("PSD_Dense_Stand_Idles"));
	if (!IdleDB)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: Missing PSD_Dense_Stand_Idles"));
		return false;
	}

	UPackage* Pkg = CreatePackage(GaspAnimBPPackage);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();

	// Remove any stale existing asset in package before fresh build.
	if (UObject* Existing = StaticFindObjectFast(UObject::StaticClass(), Pkg, TEXT("ABP_GASP_CMC_Ref")))
	{
		Existing->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
		Existing->MarkAsGarbage();
	}

	UAnimBlueprintFactory* Factory = NewObject<UAnimBlueprintFactory>();
	Factory->BlueprintType = BPTYPE_Normal;
	Factory->ParentClass = UHurlGASPAnimInstance::StaticClass();
	Factory->TargetSkeleton = Skeleton;

	UAnimBlueprint* AnimBP = Cast<UAnimBlueprint>(Factory->FactoryCreateNew(
		UAnimBlueprint::StaticClass(),
		Pkg,
		TEXT("ABP_GASP_CMC_Ref"),
		RF_Public | RF_Standalone,
		nullptr,
		GWarn));
	if (!AnimBP)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: Failed to create UAnimBlueprint"));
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
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: Missing AnimGraph"));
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
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: Missing AnimGraph Root node"));
		return false;
	}

	// 1. Motion Matching node configured for UE 5.8 Pose Search + Inertialization + PlayRate [0.85, 1.25]
	FGraphNodeCreator<UAnimGraphNode_MotionMatching> MMCreator(*AnimGraph);
	UAnimGraphNode_MotionMatching* MMNode = MMCreator.CreateNode(false);
	MMNode->NodePosX = -700;
	MMNode->NodePosY = 0;
	if (FProperty* NodeProp = UAnimGraphNode_MotionMatching::StaticClass()->FindPropertyByName(TEXT("Node")))
	{
		void* MMNodePtr = NodeProp->ContainerPtrToValuePtr<void>(MMNode);
		const UScriptStruct* MMStruct = FAnimNode_MotionMatching::StaticStruct();
		SetStructPropertyValue<TObjectPtr<const UPoseSearchDatabase>>(MMStruct, MMNodePtr, TEXT("Database"), IdleDB);
		SetStructPropertyValue<float>(MMStruct, MMNodePtr, TEXT("BlendTime"), 0.25f);
		SetStructPropertyValue<FFloatInterval>(MMStruct, MMNodePtr, TEXT("PoseJumpThresholdTime"), FFloatInterval(0.f, 0.4f));
		SetStructPropertyValue<float>(MMStruct, MMNodePtr, TEXT("SearchThrottleTime"), 0.05f);
		SetStructPropertyValue<FFloatInterval>(MMStruct, MMNodePtr, TEXT("PlayRate"), FFloatInterval(0.85f, 1.25f));
		SetStructPropertyValue<bool>(MMStruct, MMNodePtr, TEXT("bUseInertialBlend"), true);
	}
	if (FProperty* UpdProp = UAnimGraphNode_Base::StaticClass()->FindPropertyByName(TEXT("UpdateFunction")))
	{
		if (FMemberReference* Ref = UpdProp->ContainerPtrToValuePtr<FMemberReference>(MMNode))
		{
			Ref->SetSelfMember(GET_FUNCTION_NAME_CHECKED(UHurlGASPAnimInstance, OnMotionMatchingUpdate));
		}
	}
	if (FProperty* StateUpdProp = UAnimGraphNode_MotionMatching::StaticClass()->FindPropertyByName(TEXT("OnMotionMatchingStateUpdatedFunction")))
	{
		if (FMemberReference* Ref = StateUpdProp->ContainerPtrToValuePtr<FMemberReference>(MMNode))
		{
			Ref->SetSelfMember(GET_FUNCTION_NAME_CHECKED(UHurlGASPAnimInstance, OnMotionMatchingStateUpdated));
		}
	}
	MMCreator.Finalize();

	// 2. Inertialization node
	FGraphNodeCreator<UAnimGraphNode_Inertialization> InertCreator(*AnimGraph);
	UAnimGraphNode_Inertialization* InertNode = InertCreator.CreateNode(false);
	InertNode->NodePosX = -420;
	InertNode->NodePosY = 0;
	InertCreator.Finalize();

	// 3. Pose History Collector node bound to UHurlGASPAnimInstance::Trajectory
	FGraphNodeCreator<UAnimGraphNode_PoseSearchHistoryCollector> HistoryCreator(*AnimGraph);
	UAnimGraphNode_PoseSearchHistoryCollector* HistoryNode = HistoryCreator.CreateNode(false);
	HistoryNode->NodePosX = -160;
	HistoryNode->NodePosY = 0;
	if (FProperty* HistNodeProp = UAnimGraphNode_PoseSearchHistoryCollector::StaticClass()->FindPropertyByName(TEXT("Node")))
	{
		void* HistPtr = HistNodeProp->ContainerPtrToValuePtr<void>(HistoryNode);
		const UScriptStruct* HistStruct = FAnimNode_PoseSearchHistoryCollector::StaticStruct();
		SetStructPropertyValue<int32>(HistStruct, HistPtr, TEXT("PoseCount"), 4);
		SetStructPropertyValue<float>(HistStruct, HistPtr, TEXT("SamplingInterval"), 0.04f);
		SetStructPropertyValue<bool>(HistStruct, HistPtr, TEXT("bGenerateTrajectory"), false);
	}
	HistoryCreator.Finalize();

	// 4. Variable Get node for UHurlGASPAnimInstance::Trajectory
	FGraphNodeCreator<UK2Node_VariableGet> TrajCreator(*AnimGraph);
	UK2Node_VariableGet* TrajNode = TrajCreator.CreateNode(false);
	TrajNode->VariableReference.SetSelfMember(GET_MEMBER_NAME_CHECKED(UHurlGASPAnimInstance, Trajectory));
	TrajNode->NodePosX = -420;
	TrajNode->NodePosY = 180;
	TrajCreator.Finalize();

	// Wire PoseLinks: MM -> Inertialization -> HistoryCollector -> Root
	UEdGraphPin* MMOut = FindPosePin(MMNode, EGPD_Output);
	UEdGraphPin* InertIn = FindPosePin(InertNode, EGPD_Input);
	UEdGraphPin* InertOut = FindPosePin(InertNode, EGPD_Output);
	UEdGraphPin* HistIn = FindPosePin(HistoryNode, EGPD_Input);
	UEdGraphPin* HistOut = FindPosePin(HistoryNode, EGPD_Output);
	UEdGraphPin* RootIn = FindPosePin(RootNode, EGPD_Input);

	if (!MMOut || !InertIn || !InertOut || !HistIn || !HistOut || !RootIn)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: Failed to locate PoseLink pins."));
		return false;
	}
	MMOut->MakeLinkTo(InertIn);
	InertOut->MakeLinkTo(HistIn);
	HistOut->MakeLinkTo(RootIn);

	// Wire Trajectory -> HistoryCollector.TransformTrajectory
	UEdGraphPin* TrajOut = TrajNode->GetValuePin();
	UEdGraphPin* HistTrajIn = HistoryNode->FindPin(TEXT("TransformTrajectory"), EGPD_Input);
	if (!TrajOut || !HistTrajIn)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: Failed to locate Trajectory pins."));
		return false;
	}
	TrajOut->MakeLinkTo(HistTrajIn);

	// Compile & verify clean status
	FKismetEditorUtilities::CompileBlueprint(AnimBP, EBlueprintCompileOptions::SkipGarbageCollection);
	if (AnimBP->Status == BS_Error || !AnimBP->GeneratedClass)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveGASPRefAnimBP: AnimBlueprint compilation failed (Status=%d)."), static_cast<int32>(AnimBP->Status));
		return false;
	}

	AnimBP->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(AnimBP);

	const FString Filename = FPackageName::LongPackageNameToFilename(GaspAnimBPPackage, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, AnimBP, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("BuildAndSaveGASPRefAnimBP: Saved %s (success=%d, status=%d)"),
		*Filename, bSaved ? 1 : 0, static_cast<int32>(AnimBP->Status));
	return bSaved;
}
#endif

AHurlGASPRefCharacter::AHurlGASPRefCharacter()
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

	USkeletalMeshComponent* MeshComp = GetMesh();
	MeshComp->SetRelativeLocation(FVector(0.f, 0.f, -90.f));
	MeshComp->SetRelativeRotation(FRotator(0.f, -90.f, 0.f));
	MeshComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;

	if (USkeletalMesh* GaspMesh = LoadObject<USkeletalMesh>(nullptr, GaspMeshPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
	{
		MeshComp->SetSkeletalMesh(GaspMesh);
	}
	if (UClass* AnimClass = StaticLoadClass(UAnimInstance::StaticClass(), nullptr, GaspAnimBPClassPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
	{
		MeshComp->SetAnimInstanceClass(AnimClass);
	}
}

void AHurlGASPRefCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (!GetController())
	{
		SpawnDefaultController();
	}
	USkeletalMeshComponent* MeshComp = GetMesh();
	if (MeshComp && !MeshComp->GetSkeletalMeshAsset())
	{
		if (USkeletalMesh* GaspMesh = LoadObject<USkeletalMesh>(nullptr, GaspMeshPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			MeshComp->SetSkeletalMesh(GaspMesh);
		}
	}
	if (MeshComp && !MeshComp->AnimClass)
	{
		if (UClass* AnimClass = StaticLoadClass(UAnimInstance::StaticClass(), nullptr, GaspAnimBPClassPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			MeshComp->SetAnimInstanceClass(AnimClass);
		}
	}
}

void AHurlGASPRefCharacter::SetSprint(bool bSprint)
{
	bWantsSprint = bSprint;
	if (UCharacterMovementComponent* CMC = GetCharacterMovement())
	{
		CMC->MaxWalkSpeed = bWantsSprint ? 770.f : 560.f;
	}
}

void AHurlGASPRefCharacter::SetMoveInput(const FVector2D& WorldXY)
{
	ScriptedWorldInput = WorldXY.GetClampedToMaxSize(1.0);
}

void AHurlGASPRefCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!ScriptedWorldInput.IsNearlyZero())
	{
		AddMovementInput(FVector(ScriptedWorldInput.X, ScriptedWorldInput.Y, 0.0), 1.0f);
	}
}
