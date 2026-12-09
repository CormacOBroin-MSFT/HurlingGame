#include "CoreMinimal.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HurlAnimMetrics.h"
#include "HurlGASPRefCharacter.h"
#include "HurlInputRecorder.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlerAnim.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "SkeletalMeshComponentBudgeted.h"
#include "InputKeyEventArgs.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	constexpr double GaspSpawnSideOffsetCm = 220.0;
	const FName GaspRefActorTag(TEXT("HurlGASPRef"));

	UClass* TryLoadCharacterBlueprintClass(const FString& LongPackageName)
	{
		if (LongPackageName.IsEmpty() || !FPackageName::DoesPackageExist(LongPackageName))
		{
			return nullptr;
		}
		const FString AssetName = FPackageName::GetLongPackageAssetName(LongPackageName);
		if (AssetName.IsEmpty())
		{
			return nullptr;
		}
		const FString ClassPath = FString::Printf(TEXT("%s.%s_C"), *LongPackageName, *AssetName);
		UClass* LoadedClass = StaticLoadClass(
			ACharacter::StaticClass(),
			nullptr,
			*ClassPath,
			nullptr,
			LOAD_Quiet | LOAD_NoWarn);
		if (LoadedClass && LoadedClass->IsChildOf(ACharacter::StaticClass()) && !LoadedClass->HasAnyClassFlags(CLASS_Abstract))
		{
			return LoadedClass;
		}
		return nullptr;
	}

	UClass* FindMigratedGASPCharacterClass(FString& OutResolvedPackage)
	{
		OutResolvedPackage.Reset();

		// 1. Fast-path known GASP character Blueprint locations under /Game/ThirdParty/GASP/.
		const TCHAR* KnownPackages[] = {
			TEXT("/Game/ThirdParty/GASP/Blueprints/BP_SandboxCharacter_CMC"),
			TEXT("/Game/ThirdParty/GASP/Characters/BP_SandboxCharacter_CMC"),
			TEXT("/Game/ThirdParty/GASP/BP_SandboxCharacter_CMC"),
			TEXT("/Game/ThirdParty/GASP/Blueprints/BP_SandboxCharacter"),
			TEXT("/Game/ThirdParty/GASP/Characters/BP_SandboxCharacter"),
			TEXT("/Game/ThirdParty/GASP/BP_SandboxCharacter"),
		};
		for (const TCHAR* Candidate : KnownPackages)
		{
			if (UClass* Found = TryLoadCharacterBlueprintClass(Candidate))
			{
				OutResolvedPackage = Candidate;
				return Found;
			}
		}

		// 2. Recursive package scan of Content/ThirdParty/GASP/ in priority order:
		//    BP_SandboxCharacter_CMC -> BP_SandboxCharacter -> any ACharacter-derived Blueprint.
		const FString GaspContentDir = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("ThirdParty"), TEXT("GASP"));
		if (!FPaths::DirectoryExists(GaspContentDir))
		{
			return nullptr;
		}

		TArray<FString> AssetFiles;
		IFileManager::Get().FindFilesRecursive(AssetFiles, *GaspContentDir, TEXT("*.uasset"), true, false);
		AssetFiles.Sort();

		TArray<FString> PriorityCMC;
		TArray<FString> PrioritySandbox;
		TArray<FString> PriorityCharacterBP;
		TArray<FString> FallbackPackages;

		for (const FString& FilePath : AssetFiles)
		{
			FString LongPackageName;
			if (!FPackageName::TryConvertFilenameToLongPackageName(FilePath, LongPackageName))
			{
				continue;
			}
			const FString AssetName = FPackageName::GetLongPackageAssetName(LongPackageName);
			if (AssetName.Equals(TEXT("BP_SandboxCharacter_CMC"), ESearchCase::IgnoreCase))
			{
				PriorityCMC.Add(LongPackageName);
			}
			else if (AssetName.Equals(TEXT("BP_SandboxCharacter"), ESearchCase::IgnoreCase))
			{
				PrioritySandbox.Add(LongPackageName);
			}
			else if (AssetName.StartsWith(TEXT("BP_"), ESearchCase::IgnoreCase)
				&& (AssetName.Contains(TEXT("Character"), ESearchCase::IgnoreCase)
					|| AssetName.Contains(TEXT("Sandbox"), ESearchCase::IgnoreCase)))
			{
				PriorityCharacterBP.Add(LongPackageName);
			}
			else if (AssetName.StartsWith(TEXT("BP_"), ESearchCase::IgnoreCase))
			{
				FallbackPackages.Add(LongPackageName);
			}
		}

		const TArray<FString>* SearchBuckets[] = {
			&PriorityCMC,
			&PrioritySandbox,
			&PriorityCharacterBP,
			&FallbackPackages,
		};

		for (const TArray<FString>* Bucket : SearchBuckets)
		{
			for (const FString& PackageName : *Bucket)
			{
				if (UClass* Found = TryLoadCharacterBlueprintClass(PackageName))
				{
					OutResolvedPackage = PackageName;
					return Found;
				}
			}
		}

		return nullptr;
	}

	FAutoConsoleCommandWithWorldAndArgs CmdSpawnGASPRef(
		TEXT("hurl.Debug.SpawnGASPRef"),
		TEXT("Phase 1.2: Spawns a migrated GASP reference character 220 cm beside the player on TestPitch. Optional arg: 'possess'."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World || !World->IsGameWorld())
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Debug.SpawnGASPRef requires an active game world (e.g. TestPitch)."));
				return;
			}

			bool bPossess = false;
			for (const FString& Arg : Args)
			{
				if (Arg.TrimStartAndEnd().Equals(TEXT("possess"), ESearchCase::IgnoreCase))
				{
					bPossess = true;
				}
			}

			FString ResolvedPackage;
			UClass* GaspClass = FindMigratedGASPCharacterClass(ResolvedPackage);
			if (!GaspClass && FPackageName::DoesPackageExist(TEXT("/Game/ThirdParty/GASP/ABP_GASP_CMC_Ref")))
			{
				GaspClass = AHurlGASPRefCharacter::StaticClass();
				ResolvedPackage = TEXT("/Game/ThirdParty/GASP/ABP_GASP_CMC_Ref (AHurlGASPRefCharacter)");
			}
			if (!GaspClass)
			{
				UE_LOG(LogHurlingGame, Warning,
					TEXT("hurl.Debug.SpawnGASPRef: No GASP character found under /Game/ThirdParty/GASP/ ")
					TEXT("(checked ABP_GASP_CMC_Ref / BP_SandboxCharacter_CMC). Migrate GASP into Content\\ThirdParty\\GASP\\ first."));
				return;
			}

			APlayerController* PC = World->GetFirstPlayerController();
			const APawn* PlayerPawn = PC ? PC->GetPawn() : nullptr;

			FVector SpawnLocation(0.0, GaspSpawnSideOffsetCm, HurlingPractice::CapsuleHalfHeight + 2.0);
			FRotator SpawnRotation(0.0, 0.0, 0.0);
			if (PlayerPawn)
			{
				const FVector PlayerLoc = PlayerPawn->GetActorLocation();
				const FRotator PlayerRot(0.0, PlayerPawn->GetActorRotation().Yaw, 0.0);
				const FVector Forward2D = PlayerRot.Vector().GetSafeNormal2D();
				FVector Right2D = FVector::CrossProduct(FVector::UpVector, Forward2D).GetSafeNormal2D();
				if (Right2D.IsNearlyZero())
				{
					Right2D = FVector::RightVector;
				}
				SpawnLocation = PlayerLoc + Right2D * GaspSpawnSideOffsetCm;
				SpawnRotation = PlayerRot;
			}

			FActorSpawnParameters SpawnParams;
			SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
			ACharacter* SpawnedGasp = World->SpawnActor<ACharacter>(GaspClass, SpawnLocation, SpawnRotation, SpawnParams);
			if (!SpawnedGasp)
			{
				UE_LOG(LogHurlingGame, Error,
					TEXT("hurl.Debug.SpawnGASPRef: Failed to spawn GASP reference character '%s' at (%.1f, %.1f, %.1f)."),
					*ResolvedPackage, SpawnLocation.X, SpawnLocation.Y, SpawnLocation.Z);
				return;
			}

			SpawnedGasp->Tags.AddUnique(GaspRefActorTag);

			if (bPossess && PC)
			{
				PC->Possess(SpawnedGasp);
				PC->SetViewTarget(SpawnedGasp);
			}

			UE_LOG(LogHurlingGame, Display,
				TEXT("hurl.Debug.SpawnGASPRef: Spawned '%s' (%s) at (%.1f, %.1f, %.1f) yaw=%.1f (possessed=%d)."),
				*GaspClass->GetName(),
				*ResolvedPackage,
				SpawnedGasp->GetActorLocation().X,
				SpawnedGasp->GetActorLocation().Y,
				SpawnedGasp->GetActorLocation().Z,
				SpawnedGasp->GetActorRotation().Yaw,
				(bPossess && PC && PC->GetPawn() == SpawnedGasp) ? 1 : 0);
		}));
}

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace
{
	constexpr double TapeTestFixedFps = 60.0;
	constexpr double TapeTestFixedDt = 1.0 / TapeTestFixedFps;
	constexpr double TapePassTimeoutSec = 90.0;
	constexpr double DeterminismToleranceCm = 1.0;

	bool FindStandaloneClientTestWorld(
		AHurlingPracticeController*& OutPC,
		AHurlingPracticeMode*& OutMode,
		UHurlInputRecorder*& OutRecorder,
		UHurlAnimMetricsSubsystem*& OutMetrics)
	{
		OutPC = nullptr;
		OutMode = nullptr;
		OutRecorder = nullptr;
		OutMetrics = nullptr;

		if (!GEngine)
		{
			return false;
		}
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (!World || !World->IsGameWorld() || !World->HasBegunPlay())
			{
				continue;
			}
			auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
			auto* PC = World->GetFirstPlayerController<AHurlingPracticeController>();
			if (!Mode || !PC || !Mode->GetSliotar())
			{
				continue;
			}
			UHurlInputRecorder* Recorder = PC->GetInputRecorder();
			UHurlAnimMetricsSubsystem* Metrics = World->GetSubsystem<UHurlAnimMetricsSubsystem>();
			if (Recorder && Metrics)
			{
				OutPC = PC;
				OutMode = Mode;
				OutRecorder = Recorder;
				OutMetrics = Metrics;
				return true;
			}
		}
		return false;
	}

	void TapTestControllerKey(APlayerController& PC, const FKey& Key)
	{
		for (const EInputEvent Event : {IE_Pressed, IE_Released})
		{
			PC.InputKey(FInputKeyEventArgs(
				nullptr,
				FInputDeviceId::CreateFromInternalId(0),
				Key,
				Event,
				Event == IE_Pressed ? 1.f : 0.f,
				false,
				FPlatformTime::Cycles64()));
		}
	}

	void EnsureBroadcastCameraView(AHurlingPracticeController& PC)
	{
		for (int32 Attempt = 0; Attempt < static_cast<int32>(EHurlingCameraView::Count); ++Attempt)
		{
			if (PC.GetCameraView() == EHurlingCameraView::Broadcast)
			{
				return;
			}
			TapTestControllerKey(PC, EKeys::Gamepad_DPad_Right);
		}
	}

	class FRunAAATapeLatentCommand final : public IAutomationLatentCommand
	{
	public:
		FRunAAATapeLatentCommand(
			FAutomationTestBase& InTest,
			AHurlingPracticeController& InPC,
			AHurlingPracticeMode& InMode,
			const FString& InTapeName,
			bool bInCheckDeterminism)
			: Test(InTest)
			, Controller(&InPC)
			, Mode(&InMode)
			, TapeName(InTapeName)
			, bCheckDeterminism(bInCheckDeterminism)
			, PassDeadline(FPlatformTime::Seconds() + TapePassTimeoutSec)
		{
		}

		virtual ~FRunAAATapeLatentCommand() override
		{
			RestoreGlobalTiming();
		}

		virtual bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* PracticeMode = Mode.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			UHurlInputRecorder* Recorder = PC ? PC->GetInputRecorder() : nullptr;
			UHurlAnimMetricsSubsystem* Metrics = World ? World->GetSubsystem<UHurlAnimMetricsSubsystem>() : nullptr;

			if (!PC || !PracticeMode || !World || !Recorder || !Metrics)
			{
				Test.AddError(FString::Printf(
					TEXT("HurlingGame.AAA.%s lost game world or subsystem references during pass %d."),
					*TapeName, PassIndex + 1));
				Cleanup(PC, PracticeMode, Recorder);
				return true;
			}

			if (FPlatformTime::Seconds() > PassDeadline)
			{
				Test.AddError(FString::Printf(
					TEXT("HurlingGame.AAA.%s timed out on pass %d at frame %d/%d."),
					*TapeName,
					PassIndex + 1,
					Recorder->GetPlaybackFrameIndex(),
					Recorder->GetTotalPlaybackFrames()));
				Cleanup(PC, PracticeMode, Recorder);
				return true;
			}

			switch (Phase)
			{
			case EPhase::PreparePass:
				if (PC->IsPaused())
				{
					PC->SetPause(false);
				}
				if (Recorder->IsPlaying() || Recorder->IsRecording())
				{
					Recorder->StopTape();
				}
				if (!bAppliedFixedStep)
				{
					bSavedUseFixedTimeStep = FApp::UseFixedTimeStep();
					SavedFixedDeltaTime = FApp::GetFixedDeltaTime();
					FApp::SetUseFixedTimeStep(true);
					FApp::SetFixedDeltaTime(TapeTestFixedDt);
					bAppliedFixedStep = true;
				}
				PracticeMode->SetDrill(*PC, EPracticeDrill::Solo);
				EnsureBroadcastCameraView(*PC);
				if (PC->PlayerInput)
				{
					PC->PlayerInput->FlushPressedKeys();
				}
				// Wait one fixed-step tick so frame 0 of StartPlayback executes with exact 1/60s DeltaTime.
				Phase = EPhase::StartPass;
				return false;

			case EPhase::StartPass:
				if (!Test.TestTrue(
					FString::Printf(TEXT("StartPlayback('%s') pass %d succeeded"), *TapeName, PassIndex + 1),
					Recorder->StartPlayback(TapeName)))
				{
					Cleanup(PC, PracticeMode, Recorder);
					return true;
				}
				PassDeadline = FPlatformTime::Seconds() + TapePassTimeoutSec;
				Phase = EPhase::WaitForPlayback;
				return false;

			case EPhase::WaitForPlayback:
				if (Recorder->IsPlaying())
				{
					return false;
				}
				if (!Test.TestTrue(
					FString::Printf(TEXT("Tape '%s' pass %d finished cleanly"), *TapeName, PassIndex + 1),
					Recorder->HasFinishedPlayback()))
				{
					Cleanup(PC, PracticeMode, Recorder);
					return true;
				}

				{
					const FHurlAnimMetricsSummary& Summary = Metrics->GetLastSummary();
					const FVector EndLocation = Recorder->GetPlaybackEndLocation();
					const float EndYawDeg = static_cast<float>(Recorder->GetPlaybackEndRotation().Yaw);

					Test.TestTrue(
						FString::Printf(TEXT("Tape '%s' pass %d recorded > 0 metric frames (got %d)"),
							*TapeName, PassIndex + 1, Summary.Frames),
						Summary.Frames > 0);

					const FString SummaryText = FString::Printf(
						TEXT("HurlingGame.AAA [%s pass %d] frames=%d end=(%.2f,%.2f,%.2f) yaw=%.2f skate=%.2f/%.2f cm/s (n=%d) pops=%d (max=%.2f cm) latency=%.2f/%df (jog90=%.2ff n=%d) dbCost=%.3f/%.3f anim=%.3f/%.3f ms (30p=%.3f ms)"),
						*TapeName,
						PassIndex + 1,
						Summary.Frames,
						EndLocation.X,
						EndLocation.Y,
						EndLocation.Z,
						EndYawDeg,
						Summary.FootSkateMeanCmS,
						Summary.FootSkateP95CmS,
						Summary.ContactSamples,
						Summary.PosePops,
						Summary.MaxBoneDeltaCm,
						Summary.LatencyMeanFrames,
						Summary.LatencyMaxFrames,
						Summary.Jog90LatencyMeanFrames,
						Summary.LatencyEvents,
						Summary.DbCostMean,
						Summary.DbCostP95,
						Summary.AnimMsMean,
						Summary.AnimMsP95,
						Summary.Anim30pEquivMsMean);
					UE_LOG(LogHurlingGame, Display, TEXT("%s"), *SummaryText);
					Test.AddInfo(SummaryText);

					if (bCheckDeterminism && PassIndex == 0)
					{
						Pass1EndLocation = EndLocation;
						PassIndex = 1;
						PassDeadline = FPlatformTime::Seconds() + TapePassTimeoutSec;
						Phase = EPhase::PreparePass;
						return false;
					}

					if (bCheckDeterminism && PassIndex == 1)
					{
						const double DivergenceCm = FVector::Dist(Pass1EndLocation, EndLocation);
						const FString DetMsg = FString::Printf(
							TEXT("SliceSolo replay determinism < %.1f cm (measured %.4f cm; pass1=(%.2f,%.2f,%.2f), pass2=(%.2f,%.2f,%.2f))"),
							DeterminismToleranceCm,
							DivergenceCm,
							Pass1EndLocation.X, Pass1EndLocation.Y, Pass1EndLocation.Z,
							EndLocation.X, EndLocation.Y, EndLocation.Z);
						UE_LOG(LogHurlingGame, Display, TEXT("HurlingGame.AAA [determinism] %s"), *DetMsg);
						Test.AddInfo(DetMsg);
						Test.TestTrue(DetMsg, DivergenceCm < DeterminismToleranceCm);
					}
				}

				Cleanup(PC, PracticeMode, Recorder);
				return true;
			}

			Cleanup(PC, PracticeMode, Recorder);
			return true;
		}

	private:
		enum class EPhase : uint8
		{
			PreparePass,
			StartPass,
			WaitForPlayback
		};

		void RestoreGlobalTiming()
		{
			if (bAppliedFixedStep)
			{
				FApp::SetUseFixedTimeStep(bSavedUseFixedTimeStep);
				FApp::SetFixedDeltaTime(SavedFixedDeltaTime);
				bAppliedFixedStep = false;
			}
		}

		void Cleanup(AHurlingPracticeController* PC, AHurlingPracticeMode* PracticeMode, UHurlInputRecorder* Recorder)
		{
			if (Recorder && (Recorder->IsPlaying() || Recorder->IsRecording()))
			{
				Recorder->StopTape();
			}
			if (PC && PC->PlayerInput)
			{
				PC->PlayerInput->FlushPressedKeys();
			}
			RestoreGlobalTiming();
			if (PC && PracticeMode)
			{
				PracticeMode->SetDrill(*PC, EPracticeDrill::Solo);
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		FString TapeName;
		bool bCheckDeterminism = false;
		EPhase Phase = EPhase::PreparePass;
		int32 PassIndex = 0;
		double PassDeadline = 0.0;
		FVector Pass1EndLocation = FVector::ZeroVector;
		bool bAppliedFixedStep = false;
		bool bSavedUseFixedTimeStep = false;
		double SavedFixedDeltaTime = TapeTestFixedDt;
	};

	bool EnqueueAAATapeTest(FAutomationTestBase& Test, const TCHAR* TapeName, bool bCheckDeterminism)
	{
		AHurlingPracticeController* PC = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		UHurlInputRecorder* Recorder = nullptr;
		UHurlAnimMetricsSubsystem* Metrics = nullptr;

		if (!FindStandaloneClientTestWorld(PC, Mode, Recorder, Metrics))
		{
			Test.AddError(TEXT("Run HurlingGame.AAA.* tape tests in the standalone client game world."));
			return false;
		}

		const FString TapePath = UHurlInputRecorder::ResolveTapeReadPath(TapeName);
		if (!Test.TestTrue(
			FString::Printf(TEXT("Input tape '%s' exists on disk (%s)"), TapeName, *TapePath),
			!TapePath.IsEmpty() && FPaths::FileExists(TapePath)))
		{
			return false;
		}

		ADD_LATENT_AUTOMATION_COMMAND(FRunAAATapeLatentCommand(Test, *PC, *Mode, TapeName, bCheckDeterminism));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAAASliceSoloTest, "HurlingGame.AAA.SliceSolo",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAAASliceSoloTest::RunTest(const FString&)
{
	return EnqueueAAATapeTest(*this, TEXT("slice_solo"), /*bCheckDeterminism=*/true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAAASliceStrafeTest, "HurlingGame.AAA.SliceStrafe",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAAASliceStrafeTest::RunTest(const FString&)
{
	return EnqueueAAATapeTest(*this, TEXT("slice_strafe"), /*bCheckDeterminism=*/false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAAASliceFlicksTest, "HurlingGame.AAA.SliceFlicks",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAAASliceFlicksTest::RunTest(const FString&)
{
	return EnqueueAAATapeTest(*this, TEXT("slice_flicks"), /*bCheckDeterminism=*/false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAAASliceCarryTest, "HurlingGame.AAA.SliceCarry",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAAASliceCarryTest::RunTest(const FString&)
{
	return EnqueueAAATapeTest(*this, TEXT("slice_carry"), /*bCheckDeterminism=*/false);
}

namespace
{
	class FRunGASPRefLatentCommand final : public IAutomationLatentCommand
	{
	public:
		FRunGASPRefLatentCommand(FAutomationTestBase& InTest, APlayerController& InPC)
			: Test(InTest), PC(&InPC), Deadline(FPlatformTime::Seconds() + 30.0)
		{
		}

		bool Update() override
		{
			if (!PC.IsValid() || !PC->GetWorld() || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("HurlingGame.AAA.GASPRefSpawnAndMove timed out."));
				Cleanup();
				return true;
			}

			UWorld* World = PC->GetWorld();
			if (!RefChar.IsValid())
			{
				PC->ConsoleCommand(TEXT("hurl.Debug.SpawnGASPRef"), /*bWriteToLog=*/false);
				for (TActorIterator<AHurlGASPRefCharacter> It(World); It; ++It)
				{
					if (IsValid(*It) && It->ActorHasTag(GaspRefActorTag))
					{
						RefChar = *It;
						break;
					}
				}
				if (!Test.TestTrue(TEXT("hurl.Debug.SpawnGASPRef spawns AHurlGASPRefCharacter"), RefChar.IsValid()))
				{
					return true;
				}
				StartLoc = RefChar->GetActorLocation();
				return false;
			}

			AHurlGASPRefCharacter* Gasp = RefChar.Get();
			UHurlGASPAnimInstance* Anim = Cast<UHurlGASPAnimInstance>(Gasp->GetMesh() ? Gasp->GetMesh()->GetAnimInstance() : nullptr);
			if (!Test.TestNotNull(TEXT("GASP Ref pawn uses UHurlGASPAnimInstance (ABP_GASP_CMC_Ref)"), Anim))
			{
				Cleanup();
				return true;
			}

			++Frame;
			if (Frame <= 15)
			{
				Gasp->SetSprint(false);
				Gasp->SetMoveInput(FVector2D::ZeroVector);
			}
			else if (Frame <= 55)
			{
				Gasp->SetSprint(false);
				Gasp->SetMoveInput(FVector2D(1.0, 0.0));
			}
			else if (Frame <= 90)
			{
				Gasp->SetSprint(true);
				Gasp->SetMoveInput(FVector2D(1.0, 0.0));
			}
			else if (Frame <= 125)
			{
				Gasp->SetSprint(false);
				Gasp->SetMoveInput(FVector2D(0.0, 1.0));
			}
			else if (Frame <= 155)
			{
				Gasp->SetSprint(false);
				Gasp->SetMoveInput(FVector2D::ZeroVector);
			}

			const FString DBName = Anim->GetLastSelectedDatabaseName();
			const FString AnimName = Anim->GetLastSelectedAnimName();
			if (!DBName.IsEmpty())
			{
				SeenDatabases.Add(DBName);
			}
			if (!AnimName.IsEmpty())
			{
				SeenAnims.Add(AnimName);
			}

			if (Frame >= 155)
			{
				const double TravelCm = FVector::Dist2D(StartLoc, Gasp->GetActorLocation());
				UE_LOG(LogHurlingGame, Display,
					TEXT("HurlingGame.AAA.GASPRefSpawnAndMove: loadedDBs=%d updates=%d seenDBs=%d seenAnims=%d travel=%.1fcm lastDB=%s lastAnim=%s playRate=%.2f"),
					Anim->GetLoadedDatabaseCount(), Anim->GetSearchUpdateCount(), SeenDatabases.Num(), SeenAnims.Num(),
					TravelCm, *DBName, *AnimName, Anim->GetLastPlayRate());

				Test.TestTrue(TEXT("GASP Ref loaded >= 10 Dense Pose Search databases"), Anim->GetLoadedDatabaseCount() >= 10);
				Test.TestTrue(TEXT("Native UE 5.8 Pose Search executed updates"), Anim->GetSearchUpdateCount() > 10);
				Test.TestTrue(TEXT("Native Pose Search selected >= 2 distinct GASP databases"), SeenDatabases.Num() >= 2);
				Test.TestTrue(TEXT("Native Pose Search selected >= 2 distinct GASP anims"), SeenAnims.Num() >= 2);
				Test.TestTrue(TEXT("GASP Ref CMC character moved > 500 cm"), TravelCm > 500.0);
				Cleanup();
				return true;
			}
			return false;
		}

	private:
		void Cleanup()
		{
			if (RefChar.IsValid())
			{
				RefChar->Destroy();
				RefChar.Reset();
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<APlayerController> PC;
		TWeakObjectPtr<AHurlGASPRefCharacter> RefChar;
		FVector StartLoc = FVector::ZeroVector;
		int32 Frame = 0;
		double Deadline = 0.0;
		TSet<FString> SeenDatabases;
		TSet<FString> SeenAnims;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAAAGASPRefTest, "HurlingGame.AAA.GASPRefSpawnAndMove",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAAAGASPRefTest::RunTest(const FString&)
{
	AHurlingPracticeController* PC = nullptr;
	AHurlingPracticeMode* Mode = nullptr;
	UHurlInputRecorder* Recorder = nullptr;
	UHurlAnimMetricsSubsystem* Metrics = nullptr;
	if (!FindStandaloneClientTestWorld(PC, Mode, Recorder, Metrics))
	{
		AddError(TEXT("Run HurlingGame.AAA.GASPRefSpawnAndMove in the standalone client game world."));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FRunGASPRefLatentCommand(*this, *PC));
	return true;
}

namespace
{
	// Phase 5 Acceptance: verifies spine_03 yaw range with BallCarry is within 15% of off-ball running
	// (no upper-body spine freeze!) and zero hurley-thigh clipping.
	class FCheckPhase5HurleyCarry final : public IAutomationLatentCommand
	{
	public:
		FCheckPhase5HurleyCarry(FAutomationTestBase& InTest, AHurlingPracticeController& InPC, AHurlingPracticeMode& InMode)
			: Test(InTest), PC(&InPC), Mode(&InMode), Deadline(FPlatformTime::Seconds() + 30.0)
		{
		}

		bool Update() override
		{
			if (!PC.IsValid() || !Mode.IsValid() || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("Phase5HurleyCarry timed out."));
				Cleanup();
				return true;
			}
			AHurlingPracticeController* Ctrl = PC.Get();
			AHurlingPracticeMode* Practice = Mode.Get();
			AHurlingPlayer* Player = Cast<AHurlingPlayer>(Ctrl->GetPawn());
			AHurlingSliotar* Ball = Practice->GetSliotar();
			if (!Player || !Ball)
			{
				return false;
			}

			const auto SampleSpineYawAndClearance = [Player](double& MinYaw, double& MaxYaw, double& MinThighClearCm)
			{
				const UHurlMetaHumanRigComponent* MHRig = Player->GetMetaHumanRig();
				const USkeletalMeshComponent* Visual = (MHRig && MHRig->IsActive() && MHRig->GetMetaHumanBody())
					? static_cast<const USkeletalMeshComponent*>(MHRig->GetMetaHumanBody())
					: Player->GetMesh();
				if (!Visual || !Visual->GetSkeletalMeshAsset())
				{
					return;
				}
				const FTransform PelvisW = Visual->GetSocketTransform(TEXT("pelvis"), RTS_World);
				const FTransform Spine3W = Visual->GetSocketTransform(TEXT("spine_03"), RTS_World);
				const FRotator RelRot = PelvisW.InverseTransformRotation(Spine3W.GetRotation()).Rotator();
				const double RelYaw = FMath::UnwindDegrees(RelRot.Yaw);
				MinYaw = FMath::Min(MinYaw, RelYaw);
				MaxYaw = FMath::Max(MaxYaw, RelYaw);

				const FVector GripW = Player->GetHurleyGripWorld();
				const FVector BasW = Player->GetHurleyBasWorld();
				const FVector ThighR = Visual->GetSocketLocation(TEXT("thigh_r"));
				const FVector CalfR = Visual->GetSocketLocation(TEXT("calf_r"));
				FVector P1, P2;
				FMath::SegmentDistToSegmentSafe(GripW, BasW, ThighR, CalfR, P1, P2);
				MinThighClearCm = FMath::Min(MinThighClearCm, FVector::Dist(P1, P2));
			};

			if (Phase == 0)
			{
				Practice->SetDrill(*Ctrl, EPracticeDrill::Solo);
				Player->ResetAt(FTransform(FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->PlaceLoose(FVector(0.0, -3900.0, 6.5)); // Off-ball run (OneHandRun)
				Ctrl->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), EKeys::Gamepad_LeftX, IE_Axis, 0.f, false, FPlatformTime::Cycles64()));
				PhaseFrames = 0;
				Phase = 1;
				return false;
			}
			if (Phase == 1)
			{
				++PhaseFrames;
				if (PhaseFrames == 20)
				{
					Ctrl->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), EKeys::Gamepad_LeftX, IE_Axis, 1.f, false, FPlatformTime::Cycles64()));
				}
				if (PhaseFrames > 40)
				{
					SampleSpineYawAndClearance(OffBallMinYaw, OffBallMaxYaw, MinThighClearCm);
				}
				if (PhaseFrames >= 120)
				{
					Ctrl->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), EKeys::Gamepad_LeftX, IE_Axis, 0.f, false, FPlatformTime::Cycles64()));
					Player->ResetAt(FTransform(FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
					Ball->GiveTo(*Player); // BallCarry run
					PhaseFrames = 0;
					Phase = 2;
				}
				return false;
			}
			if (Phase == 2)
			{
				++PhaseFrames;
				if (PhaseFrames == 20)
				{
					Ctrl->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), EKeys::Gamepad_LeftX, IE_Axis, 1.f, false, FPlatformTime::Cycles64()));
				}
				if (PhaseFrames > 40)
				{
					SampleSpineYawAndClearance(CarryMinYaw, CarryMaxYaw, MinThighClearCm);
				}
				if (PhaseFrames >= 120)
				{
					const double OffBallRange = FMath::Max(0.0, OffBallMaxYaw - OffBallMinYaw);
					const double CarryRange = FMath::Max(0.0, CarryMaxYaw - CarryMinYaw);
					const double RelDiffPct = (OffBallRange > 0.5)
						? (FMath::Abs(CarryRange - OffBallRange) / OffBallRange * 100.0)
						: 0.0;
					UE_LOG(LogHurlingGame, Display,
						TEXT("Phase5HurleyCarry: offBallSpine03Yaw=%.2f deg carrySpine03Yaw=%.2f deg diff=%.1f%% minThighClear=%.1f cm"),
						OffBallRange, CarryRange, RelDiffPct, MinThighClearCm);

					Test.TestTrue(FString::Printf(TEXT("spine_03 yaw range with BallCarry is within 15%% of off-ball (off=%.2f, carry=%.2f, diff=%.1f%%)"),
						OffBallRange, CarryRange, RelDiffPct), RelDiffPct <= 15.0);
					Test.TestTrue(FString::Printf(TEXT("Hurley stays clear of thigh capsule (min clearance %.1f cm)"), MinThighClearCm),
						MinThighClearCm > 4.0);
					Cleanup();
					return true;
				}
				return false;
			}
			Cleanup();
			return true;
		}

	private:
		void Cleanup()
		{
			if (PC.IsValid())
			{
				PC->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), EKeys::Gamepad_LeftX, IE_Axis, 0.f, false, FPlatformTime::Cycles64()));
				if (Mode.IsValid())
				{
					Mode->SetDrill(*PC, EPracticeDrill::Solo);
				}
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		double Deadline = 0.0;
		int32 Phase = 0;
		int32 PhaseFrames = 0;
		double OffBallMinYaw = 999.0, OffBallMaxYaw = -999.0;
		double CarryMinYaw = 999.0, CarryMaxYaw = -999.0;
		double MinThighClearCm = 999.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAAAPhase5HurleyCarryTest, "HurlingGame.AAA.Phase5HurleyCarry",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlAAAPhase5HurleyCarryTest::RunTest(const FString&)
{
	AHurlingPracticeController* PC = nullptr;
	AHurlingPracticeMode* Mode = nullptr;
	UHurlInputRecorder* Recorder = nullptr;
	UHurlAnimMetricsSubsystem* Metrics = nullptr;
	if (!FindStandaloneClientTestWorld(PC, Mode, Recorder, Metrics))
	{
		AddError(TEXT("Run HurlingGame.AAA.Phase5HurleyCarry in the standalone client game world."));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FCheckPhase5HurleyCarry(*this, *PC, *Mode));
	return true;
}

#endif
