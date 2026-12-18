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
#include "HurlArchetypeAnimProfile.h"
#include "HurlGASPRefCharacter.h"
#include "HurlInputRecorder.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlerAnim.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPhase78PresentationTest, "HurlingGame.AAA.Phase78Presentation",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlPhase78PresentationTest::RunTest(const FString&)
{
	// Locate an active game world for spawning actors & exercising world subsystems.
	UWorld* GameWorld = nullptr;
	if (GEngine)
	{
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
			{
				GameWorld = W;
				break;
			}
		}
	}

	// ========================================================================================================
	// 1. Phase 7: UHurlArchetypeAnimProfile — all 6 AcceleRATE movement profiles & subtle bounded signatures
	// ========================================================================================================
	{
		const UHurlArchetypeAnimProfile& DefaultAsset = UHurlArchetypeAnimProfile::GetDefault();
		TestEqual(TEXT("Phase 7 DataAsset exposes all 6 AcceleRATE profiles"),
			DefaultAsset.Profiles.Num(), UHurlArchetypeAnimProfile::ArchetypeCount);

		TSet<FName> UniqueKeys;
		for (int32 Idx = 0; Idx < UHurlArchetypeAnimProfile::ArchetypeCount; ++Idx)
		{
			const FHurlArchetypeAnimData& P = UHurlArchetypeAnimProfile::GetDefaultProfile(Idx);
			TestEqual(FString::Printf(TEXT("Archetype %d index matches"), Idx), P.ArchetypeIndex, Idx);
			TestTrue(FString::Printf(TEXT("Archetype %d StrideLengthBias bounded [0.90..1.10]"), Idx),
				P.StrideLengthBias >= 0.90f && P.StrideLengthBias <= 1.10f);
			TestTrue(FString::Printf(TEXT("Archetype %d SpineLeanOffsetDeg bounded [-4..4]"), Idx),
				P.SpineLeanOffsetDeg >= -4.0f && P.SpineLeanOffsetDeg <= 4.0f);
			TestTrue(FString::Printf(TEXT("Archetype %d ShoulderSwayScale bounded [0.85..1.15]"), Idx),
				P.ShoulderSwayScale >= 0.85f && P.ShoulderSwayScale <= 1.15f);
			TestTrue(FString::Printf(TEXT("Archetype %d ArmSwingScale bounded [0.85..1.15]"), Idx),
				P.ArmSwingScale >= 0.85f && P.ArmSwingScale <= 1.15f);
			TestTrue(FString::Printf(TEXT("Archetype %d PelvisCrouchOffsetCm bounded [-4..4]"), Idx),
				P.PelvisCrouchOffsetCm >= -4.0f && P.PelvisCrouchOffsetCm <= 4.0f);
			TestTrue(FString::Printf(TEXT("GetArchetypeStrideScale(%d) matches profile"), Idx),
				FMath::IsNearlyEqual(UHurlArchetypeAnimProfile::GetArchetypeStrideScale(Idx), P.StrideLengthBias, 1e-4f));
			UniqueKeys.Add(UHurlArchetypeAnimProfile::GetArchetypeChooserKey(Idx));
		}
		TestEqual(TEXT("All 6 archetype Chooser keys are distinct"), UniqueKeys.Num(), 6);

		const FHurlArchetypeAnimData& Explosive = UHurlArchetypeAnimProfile::GetDefaultProfile(2);
		const FHurlArchetypeAnimData& Lengthy = UHurlArchetypeAnimProfile::GetDefaultProfile(3);
		const FHurlArchetypeAnimData& Agile = UHurlArchetypeAnimProfile::GetDefaultProfile(4);
		TestTrue(TEXT("Explosive & Agile crouch lower than Lengthy"),
			Explosive.PelvisCrouchOffsetCm <= -2.5f && Agile.PelvisCrouchOffsetCm <= -2.5f && Lengthy.PelvisCrouchOffsetCm >= 0.8f);
		TestTrue(TEXT("Lengthy stride bias exceeds Explosive stride bias"),
			UHurlArchetypeAnimProfile::GetArchetypeStrideScale(3) > UHurlArchetypeAnimProfile::GetArchetypeStrideScale(2));
	}

	// ========================================================================================================
	// 3. Section 8.3: UHurlingAudioSubsystem — dynamic crowd bed & swells, ash clash, 3 distinct strike layers,
	//    speed-varied grass boot impacts (quiet walk/idle), and sprint breathing (> 650 cm/s)
	// ========================================================================================================
	if (GameWorld)
	{
		UHurlingAudioSubsystem* Audio = GameWorld->GetSubsystem<UHurlingAudioSubsystem>();
		TestNotNull(TEXT("UHurlingAudioSubsystem exists in game world"), Audio);
		if (Audio)
		{
			// 3A. Dynamic crowd bed driven by ball X proximity + attack momentum + point/goal swells
			Audio->UpdateMatchCrowdState(0.f, 0.1f, 0.f);
			const float MidfieldCrowd = Audio->GetCrowdBedIntensity();
			Audio->UpdateMatchCrowdState(6800.f, 0.9f, 0.f);
			const float AttackCrowd = Audio->GetCrowdBedIntensity();
			TestTrue(TEXT("Crowd bed rises cleanly with goal proximity and attack momentum"),
				AttackCrowd > MidfieldCrowd + 0.30f);

			Audio->PlayPointSwell();
			const float PointSwell = Audio->GetPointSwellLevel();
			Audio->PlayGoalRoar();
			const float GoalSwell = Audio->GetGoalSwellLevel();
			TestTrue(TEXT("Point swell and Goal roar swell activate with distinct intensities"),
				PointSwell > 0.4f && GoalSwell > PointSwell);

			// 3B. Ash-on-ash hurley clash
			const int32 PrevClashes = Audio->GetHurleyClashPlayCount();
			Audio->PlayHurleyClash(FVector::ZeroVector, 0.9f);
			TestEqual(TEXT("PlayHurleyClash registers ash-on-ash clash layer"),
				Audio->GetHurleyClashPlayCount(), PrevClashes + 1);

			// 3C. 3 distinct sliotar strike layers (HandPass, GroundStrike, AirStrike)
			const int32 PrevHP = Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::HandPass);
			const int32 PrevGS = Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::GroundStrike);
			const int32 PrevAS = Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::AirStrike);
			Audio->PlayHandPass(FVector(100.0, 0.0, 120.0));
			TestEqual(TEXT("Hand-pass strike layer increments"), Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::HandPass), PrevHP + 1);
			Audio->PlayGroundStrike(FVector(200.0, 0.0, 10.0), 0.9f);
			TestEqual(TEXT("Ground strike layer increments"), Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::GroundStrike), PrevGS + 1);
			Audio->PlayAirStrike(FVector(300.0, 0.0, 130.0), 0.95f);
			TestEqual(TEXT("Air strike layer increments"), Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::AirStrike), PrevAS + 1);
			TestTrue(TEXT("Last strike layer tracks AirStrike"), Audio->GetLastStrikeLayer() == EHurlSliotarStrikeLayer::AirStrike);

			float HpPeak = 0.f, HpZcr = 0.f; int32 HpCount = 0;
			float GsPeak = 0.f, GsZcr = 0.f; int32 GsCount = 0;
			float AsPeak = 0.f, AsZcr = 0.f; int32 AsCount = 0;
			const bool bOkHP = Audio->GetStrikeLayerAcousticProfile(EHurlSliotarStrikeLayer::HandPass, HpPeak, HpZcr, HpCount);
			const bool bOkGS = Audio->GetStrikeLayerAcousticProfile(EHurlSliotarStrikeLayer::GroundStrike, GsPeak, GsZcr, GsCount);
			const bool bOkAS = Audio->GetStrikeLayerAcousticProfile(EHurlSliotarStrikeLayer::AirStrike, AsPeak, AsZcr, AsCount);
			TestTrue(FString::Printf(TEXT("All 3 sliotar strike layers synthesize distinct non-empty acoustic waveforms (ZCR: GS=%.0f HP=%.0f AS=%.0f Hz)"),
				GsZcr, HpZcr, AsZcr),
				bOkHP && bOkGS && bOkAS
				&& HpPeak > 0.35f && GsPeak > 0.35f && AsPeak > 0.35f
				&& AsZcr > HpZcr + 400.f && AsZcr > GsZcr + 400.f
				&& FMath::Abs(HpZcr - GsZcr) > 25.f);

			// 3D. Speed-varied grass boot impacts (normal walk/idle stays silent!)
			const int32 PrevBoots = Audio->GetBootImpactPlayCount();
			Audio->PlayBootImpact(FVector(0.0, 0.0, 0.0), 150.f); // walk -> silent
			TestEqual(TEXT("Walking footsteps remain silent by design"), Audio->GetBootImpactPlayCount(), PrevBoots);
			Audio->PlayBootImpact(FVector(100.0, 0.0, 0.0), 460.f); // run
			const float RunBootVol = Audio->GetLastBootImpactVolume();
			Audio->PlayBootImpact(FVector(400.0, 0.0, 0.0), 760.f); // sprint
			const float SprintBootVol = Audio->GetLastBootImpactVolume();
			TestTrue(FString::Printf(TEXT("Grass boot impacts activate above 380 cm/s and scale with speed (run=%.2f sprint=%.2f)"),
				RunBootVol, SprintBootVol),
				Audio->GetBootImpactPlayCount() == PrevBoots + 2 && SprintBootVol > RunBootVol + 0.10f);

			// 3E. Sprint breathing (> 650 cm/s)
			Audio->UpdateSprintBreathing(500.f, 0.f, 0.f);
			TestFalse(TEXT("Sprint breathing stays off below 650 cm/s"), Audio->IsSprintBreathingActive());
			Audio->UpdateSprintBreathing(740.f, 2.5f, 0.f);
			TestTrue(TEXT("Sprint breathing activates smoothly above 650 cm/s"),
				Audio->IsSprintBreathingActive() && Audio->GetSprintBreathIntensity() > 0.35f);
			Audio->UpdateSprintBreathing(300.f, 0.f, 0.f);
			TestFalse(TEXT("Sprint breathing clears when slowing below 650 cm/s"), Audio->IsSprintBreathingActive());
		}
	}

	// ========================================================================================================
	// 4. Section 8.4: UHurlingReplaySubsystem — 12.0 s ring buffer (360+ frames @ 30 Hz), 3 replay cam angles,
	//    Section 8.0.3 central-60% framing guard, and 150 cm lens occlusion clearance
	// ========================================================================================================
	if (GameWorld)
	{
		UHurlingReplaySubsystem* Replay = GameWorld->GetSubsystem<UHurlingReplaySubsystem>();
		TestNotNull(TEXT("UHurlingReplaySubsystem exists in game world"), Replay);
		if (Replay)
		{
			TestTrue(TEXT("Replay max buffered duration is 12.0 s"),
				FMath::IsNearlyEqual(UHurlingReplaySubsystem::MaxBufferedSeconds, 12.0, 1e-4));

			// Locate or spawn a temporary sliotar so RecordFrame can exercise the full 12.0 s ring buffer.
			AHurlingSliotar* Ball = nullptr;
			bool bSpawnedTempBall = false;
			if (const AHurlingGameState* MatchState = GameWorld->GetGameState<AHurlingGameState>())
			{
				Ball = MatchState->GetSliotar();
			}
			if (!IsValid(Ball))
			{
				FActorSpawnParameters Spawn;
				Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				Ball = GameWorld->SpawnActor<AHurlingSliotar>(FVector(5000.0, 0.0, 120.0), FRotator::ZeroRotator, Spawn);
				bSpawnedTempBall = IsValid(Ball);
			}

			if (IsValid(Ball))
			{
				const bool bPrevAllow = Replay->GetAllowInAutomation();
				Replay->SetAllowInAutomation(true);
				Replay->ResetBuffer();

				TArray<TObjectPtr<AHurlingPlayer>> EmptyTeam;
				// Feed 420 frames at 30 Hz (14.0 s) and verify rolling 12.0 s ring window (360+ frames).
				for (int32 Frame = 0; Frame < 420; ++Frame)
				{
					Replay->RecordFrame(1.f / 30.f, Ball, EmptyTeam, EmptyTeam);
				}
				const double BufferedSec = Replay->GetBufferedDurationSeconds();
				TestTrue(FString::Printf(TEXT("12 s ring buffer retains ~12.0 s @ 30 Hz (frames=%d, span=%.2fs)"),
					Replay->GetBufferedFrameCount(), BufferedSec),
					Replay->GetBufferedFrameCount() >= 360 && BufferedSec >= 11.9 && BufferedSec <= 12.15);

				// Verify the 4 replay angles parse (PT P8c: + striker) & the 3 fixed ones produce distinct vantages
				EHurlReplayCamAngle ParsedAngle = EHurlReplayCamAngle::Broadcast;
				TestTrue(TEXT("ParseReplayCameraAngle parses broadcast/low/behindgoal/striker"),
					UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("broadcast"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::Broadcast
					&& UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("low"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::LowTracking
					&& UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("behindgoal"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::BehindGoal
					&& UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("striker"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::StrikerView);

				const FVector SampleBall(6900.0, 120.0, 180.0);
				const FVector SampleStriker(5600.0, -180.0, 95.0);
				const FVector PosBroadcast = UHurlingReplaySubsystem::ComputeReplayAnglePosition(
					EHurlReplayCamAngle::Broadcast, 0.5f, SampleBall, SampleStriker, true, 1.0, -1.0);
				const FVector PosLow = UHurlingReplaySubsystem::ComputeReplayAnglePosition(
					EHurlReplayCamAngle::LowTracking, 0.5f, SampleBall, SampleStriker, true, 1.0, -1.0);
				const FVector PosBehind = UHurlingReplaySubsystem::ComputeReplayAnglePosition(
					EHurlReplayCamAngle::BehindGoal, 0.5f, SampleBall, SampleStriker, true, 1.0, -1.0);
				TestTrue(TEXT("All 3 replay camera angles occupy distinct Broadcast / LowTracking / BehindGoal positions"),
					PosBroadcast.Z >= 1300.0
					&& PosLow.Z < 400.0
					&& PosBehind.X > HurlingPractice::GoalLine
					&& FVector::Dist(PosBroadcast, PosLow) > 1200.0
					&& FVector::Dist(PosLow, PosBehind) > 600.0);

				// Verify the fallback cycle (no recorded strike: StrikerView is never in it) across 3 consecutive replays
				Replay->ClearReplayCameraOverride();
				TSet<uint8> SeenAngles;
				for (int32 ReplayIdx = 0; ReplayIdx < 3; ++ReplayIdx)
				{
					Replay->TriggerScoreReplay(true, 1.0, SampleBall, 2.0f, 0.5f);
					TestTrue(TEXT("Replay enters playback"), Replay->IsPlayingReplay());
					SeenAngles.Add(static_cast<uint8>(Replay->GetActiveReplayCameraAngle()));
					Replay->SkipReplay();
				}
				TestEqual(TEXT("Consecutive replays without a scorer cycle cleanly across the 3 fallback angles"), SeenAngles.Num(), 3);
				TestFalse(TEXT("The fallback cycle never uses Striker's View"),
					SeenAngles.Contains(static_cast<uint8>(EHurlReplayCamAngle::StrikerView)));

				// The manual cycle (CycleReplayCameraAngle) visits all 4 angles, Striker's View included.
				TSet<uint8> ManualAngles;
				for (int32 Step = 0; Step < static_cast<int32>(EHurlReplayCamAngle::Count); ++Step)
				{
					ManualAngles.Add(static_cast<uint8>(Replay->CycleReplayCameraAngle()));
				}
				TestEqual(TEXT("CycleReplayCameraAngle visits all 4 replay angles"), ManualAngles.Num(), 4);

				// Verify Section 8.0.3 central-60% subject framing check & 150 cm lens occlusion clearance
				const FVector TestCamPos(0.0, 1500.0, 300.0);
				const FVector TestSubject(0.0, 0.0, 120.0);
				const FRotator AimAtSubject = (TestSubject - TestCamPos).GetSafeNormal().Rotation();
				TestTrue(TEXT("Centered subject passes central-60% framing guard"),
					UHurlingReplaySubsystem::IsSubjectInCentral60Frame(TestCamPos, AimAtSubject, 42.f, TestSubject));
				TestFalse(TEXT("Off-frame subject fails central-60% framing guard"),
					UHurlingReplaySubsystem::IsSubjectInCentral60Frame(TestCamPos, AimAtSubject, 42.f, FVector(1200.0, 0.0, 120.0)));

				const TArray<FVector> Occluders = {TestCamPos + FVector(0.0, -35.0, 0.0)};
				const FVector ClearedPos = Replay->ResolveLensOcclusionForTest(TestCamPos, TestSubject, Occluders);
				TestTrue(FString::Printf(TEXT("Occlusion guard enforces >= 150 cm clearance (dist=%.1f cm)"),
					FVector::Dist(ClearedPos, Occluders[0])),
					FVector::Dist(ClearedPos, Occluders[0]) >= UHurlingReplaySubsystem::MinLensClearanceCm);

				Replay->ResetBuffer();
				Replay->SetAllowInAutomation(bPrevAllow);
				if (bSpawnedTempBall)
				{
					Ball->Destroy();
				}
			}
		}
	}

	return true;
}

#endif
