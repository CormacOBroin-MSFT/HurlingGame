#include "HurlingCapture.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "AssetCompilingManager.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ContentStreaming.h"
#include "RHI.h"
#include "ShaderCompiler.h"
#include "UnrealClient.h"

namespace
{
	constexpr double PuckOutReviewScoreAt = 2.45;
	constexpr double PuckOutReviewTakeAt = PuckOutReviewScoreAt + 2.0;

	bool ReadSwitch(FString& Value)
	{
		return FParse::Value(FCommandLine::Get(), TEXT("AshfieldCapture="), Value);
	}

	bool ReadBench(FString& Value)
	{
		return FParse::Value(FCommandLine::Get(), TEXT("AshfieldBench="), Value);
	}

	bool IsShotReview(const FString& Scenario)
	{
		return Scenario == TEXT("point") || Scenario == TEXT("goal")
			|| Scenario == TEXT("point-run") || Scenario == TEXT("goal-run")
			|| Scenario == TEXT("point-tactical") || Scenario == TEXT("point-follow") || Scenario == TEXT("point-upfield");
	}
}

bool UHurlingCaptureSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	FString Value;
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && (ReadSwitch(Value) || ReadBench(Value));
}

void UHurlingCaptureSubsystem::Send(const FKey& Key, EInputEvent Event, float Value) const
{
	if (APlayerController* Controller = GetWorld()->GetFirstPlayerController())
	{
		const float Amount = Event == IE_Axis ? Value : Event == IE_Released ? 0.f : 1.f;
		Controller->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), Key, Event,
			Amount, false, FPlatformTime::Cycles64()));
	}
}

void UHurlingCaptureSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	FString BenchValue;
	if (ReadBench(BenchValue))
	{
		TArray<FString> Parts;
		BenchValue.TrimQuotesInline();
		BenchValue.ParseIntoArray(Parts, TEXT(";"));
		if (Parts.Num() < 2)
		{
			UE_LOG(LogHurlingGame, Error, TEXT("-AshfieldBench expects \"seconds;csv_path[;upfield]\"."));
			return;
		}
		bBenchmark = true;
		BenchDuration = FMath::Max(2.0, FCString::Atod(*Parts[0]));
		BenchCsvPath = Parts[1];
		Scenario = Parts.Num() > 2 && Parts[2].Equals(TEXT("upfield"), ESearchCase::IgnoreCase)
			? TEXT("match-upfield") : TEXT("match");
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(BenchCsvPath), true);
		const auto Add = [this](double At, const FKey& Key, EInputEvent Event, float Amount = 0.f)
		{
			Script.Add({At, Key, Event, Amount});
		};
		if (Scenario == TEXT("match-upfield"))
		{
			for (double At : {.18, .30})
			{
				Add(At, EKeys::Gamepad_DPad_Left, IE_Pressed);
				Add(At + .05, EKeys::Gamepad_DPad_Left, IE_Released);
			}
		}
		Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UHurlingCaptureSubsystem::Tick));
		UE_LOG(LogHurlingGame, Display, TEXT("Real-time benchmark '%s' started for %.1f s -> %s"), *Scenario, BenchDuration, *BenchCsvPath);
		return;
	}
	FString Value;
	ReadSwitch(Value);
	TArray<FString> Parts;
	Value.TrimQuotesInline();
	Value.ParseIntoArray(Parts, TEXT(";"));
	if (Parts.Num() < 3)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("-AshfieldCapture expects \"scenario;directory;seconds|seconds\"."));
		return;
	}
	Scenario = Parts[0].ToLower();
	OutputDirectory = Parts[1];
	TArray<FString> Times;
	Parts[2].ParseIntoArray(Times, TEXT("|"));
	for (const FString& Time : Times)
	{
		Stills.Add(FCString::Atod(*Time));
	}
	Stills.Sort();
	if (Parts.Num() > 3)
	{
		TArray<FString> Numbers;
		Parts[3].ParseIntoArray(Numbers, TEXT("|"));
		if (Numbers.Num() == 7 || Numbers.Num() == 8)
		{
			for (const FString& Number : Numbers)
			{
				ReviewCamera.Add(FCString::Atod(*Number));
			}
		}
		else
		{
			UE_LOG(LogHurlingGame, Error, TEXT("The capture camera needs x|y|z|targetX|targetY|targetZ|fov[|1]."));
		}
	}
	IFileManager::Get().MakeDirectory(*OutputDirectory, true);

	const auto Add = [this](double At, const FKey& Key, EInputEvent Event, float Amount = 0.f)
	{
		Script.Add({At, Key, Event, Amount});
	};
	const FKey Right = EKeys::Gamepad_LeftX, Up = EKeys::Gamepad_LeftY, Trigger = EKeys::Gamepad_RightTriggerAxis;
	const bool bUpfield = Scenario.EndsWith(TEXT("-upfield"));
	if (bUpfield)
	{
		for (double At : {.18, .30})
		{
			Add(At, EKeys::Gamepad_DPad_Left, IE_Pressed);
			Add(At + .05, EKeys::Gamepad_DPad_Left, IE_Released);
		}
	}
	if (Scenario == TEXT("solo-balance"))
	{
		Add(.35, Right, IE_Axis, .54f);
		Add(.53, EKeys::Gamepad_RightShoulder, IE_Pressed);
		Add(2.85, EKeys::Gamepad_RightShoulder, IE_Released);
		Add(3.21, Right, IE_Axis, 0.f);
	}
	else if (Scenario == TEXT("sprint-strike"))
	{
		Add(.35, Right, IE_Axis, 1.f);
		Add(.35, Trigger, IE_Axis, 1.f);
		Add(.52, EKeys::Gamepad_RightShoulder, IE_Pressed);
		Add(1.45, Trigger, IE_Axis, 0.f);
		Add(1.46, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
		Add(1.54, EKeys::Gamepad_FaceButton_Right, IE_Released);
		Add(1.60, EKeys::Gamepad_RightShoulder, IE_Released);
		Add(2.30, Right, IE_Axis, 0.f);
	}
	else if (Scenario == TEXT("puckout-upfield"))
	{
		Add(PuckOutReviewTakeAt, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
		Add(PuckOutReviewTakeAt + .06, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
		Add(PuckOutReviewTakeAt + .38, EKeys::Gamepad_RightThumbstick, IE_Pressed);
		Add(PuckOutReviewTakeAt + .43, EKeys::Gamepad_RightThumbstick, IE_Released);
		Add(PuckOutReviewTakeAt + .48, EKeys::Gamepad_RightX, IE_Axis, .95f);
		Add(PuckOutReviewTakeAt + .61, EKeys::Gamepad_RightX, IE_Axis, 0.f);
		Add(PuckOutReviewTakeAt + .70, EKeys::Gamepad_LeftShoulder, IE_Pressed);
		Add(PuckOutReviewTakeAt + .76, EKeys::Gamepad_LeftShoulder, IE_Released);
	}
	else if (Scenario == TEXT("match-teams"))
	{
		Add(.18, EKeys::Gamepad_DPad_Right, IE_Pressed);
		Add(.25, EKeys::Gamepad_DPad_Right, IE_Released);
		Add(.9, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
		Add(.96, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
	}
	else if (Scenario == TEXT("walk"))
	{
		Add(.4, Right, IE_Axis, .45f);
	}
	else if (Scenario == TEXT("run"))
	{
		Add(.4, Right, IE_Axis, 1.f);
	}
	else if (Scenario == TEXT("sprint"))
	{
		Add(.4, Right, IE_Axis, 1.f);
		Add(.4, Trigger, IE_Axis, 1.f);
	}
	else if (Scenario == TEXT("guard"))
	{
		Add(.2, EKeys::Gamepad_LeftShoulder, IE_Pressed);
		Add(1.0, Up, IE_Axis, .8f);
	}
	else if (IsShotReview(Scenario) || Scenario == TEXT("pass-run") || Scenario == TEXT("clear-run"))
	{
		if (Scenario.EndsWith(TEXT("-run")))
		{
			Add(.25, Right, IE_Axis, .94f);
			Add(1.75, Right, IE_Axis, 0.f);
		}
		if (Scenario.StartsWith(TEXT("goal")))
		{
			Add(.4, EKeys::Gamepad_LeftShoulder, IE_Pressed);
			Add(1.4, EKeys::Gamepad_LeftShoulder, IE_Released);
		}
		if (IsShotReview(Scenario))
		{
			if (Scenario == TEXT("point-tactical") || Scenario == TEXT("point-follow"))
			{
				const FKey CameraKey = Scenario == TEXT("point-tactical") ? EKeys::Gamepad_DPad_Right : EKeys::Gamepad_DPad_Left;
				Add(.18, CameraKey, IE_Pressed);
				Add(.23, CameraKey, IE_Released);
			}
			Add(.5, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
			Add(1.25, EKeys::Gamepad_FaceButton_Right, IE_Released);
		}
		else if (Scenario == TEXT("pass-run"))
		{
			Add(1.25, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
			Add(1.32, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
		}
	}
	else if (Scenario == TEXT("pickup") || Scenario == TEXT("strike") || Scenario == TEXT("solo"))
	{
		Add(.5, EKeys::Gamepad_FaceButton_Left, IE_Pressed);
		Add(.55, EKeys::Gamepad_FaceButton_Left, IE_Released);
		Add(1.5, Right, IE_Axis, 1.f);
		Add(1.5, Trigger, IE_Axis, .6f);
		if (Scenario == TEXT("strike"))
		{
			Add(3.0, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
			Add(3.6, EKeys::Gamepad_FaceButton_Right, IE_Released);
		}
		else if (Scenario == TEXT("solo"))
		{
			Add(3.0, EKeys::Gamepad_RightShoulder, IE_Pressed);
			Add(3.05, EKeys::Gamepad_RightShoulder, IE_Released);
		}
	}
	else if (Scenario == TEXT("save"))
	{
		Add(.45, EKeys::Gamepad_LeftShoulder, IE_Pressed);
		Add(.50, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
		Add(.55, EKeys::Gamepad_FaceButton_Right, IE_Released);
		Add(.75, EKeys::Gamepad_LeftShoulder, IE_Released);
	}
	else if (Scenario == TEXT("contact"))
	{
		Add(1.6, Right, IE_Axis, 1.f);
		Add(1.6, Trigger, IE_Axis, .8f);
		Add(3.6, EKeys::Gamepad_FaceButton_Top, IE_Pressed);
		Add(3.65, EKeys::Gamepad_FaceButton_Top, IE_Released);
		Add(4.6, EKeys::Gamepad_FaceButton_Left, IE_Pressed);
		Add(4.65, EKeys::Gamepad_FaceButton_Left, IE_Released);
	}
	else if (Scenario == TEXT("hand-pass"))
	{
		Add(.55, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
		Add(.72, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
	}
	else if (Scenario == TEXT("match") || Scenario == TEXT("match-upfield"))
	{
		const FKey Forward = bUpfield ? Up : Right;
		const FKey Across = bUpfield ? Right : Up;
		Add(1.4, Across, IE_Axis, bUpfield ? .85f : -.85f);
		Add(1.4, Forward, IE_Axis, .54f);
		Add(3.10, EKeys::Gamepad_FaceButton_Left, IE_Pressed);
		Add(3.19, EKeys::Gamepad_FaceButton_Left, IE_Released);
		Add(3.3, Across, IE_Axis, 0.f);
		Add(3.3, Forward, IE_Axis, .8f);
		Add(3.62, EKeys::Gamepad_RightShoulder, IE_Pressed);
		Add(3.71, EKeys::Gamepad_RightShoulder, IE_Released);
		Add(4.41, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
		Add(4.50, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
		Add(4.60, Forward, IE_Axis, 0.f);
	}
	Script.Sort([](const FStep& A, const FStep& B) { return A.At < B.At; });
	Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UHurlingCaptureSubsystem::Tick));
	UE_LOG(LogHurlingGame, Display, TEXT("Capture scenario '%s' started; %d stills into %s."), *Scenario, Stills.Num(), *OutputDirectory);
}

bool UHurlingCaptureSubsystem::Tick(float DeltaSeconds)
{
	// Hold the clock until shaders, async assets and texture streaming have caught up, or stills show default materials.
	if (!bSettled)
	{
		WaitedFor += DeltaSeconds;
		const bool bBusy = (GShaderCompilingManager && GShaderCompilingManager->IsCompiling())
			|| FAssetCompilingManager::Get().GetNumRemainingAssets() > 0;
		if (bBusy && WaitedFor < 300.0)
		{
			return true;
		}
		if (GShaderCompilingManager)
		{
			GShaderCompilingManager->FinishAllCompilation();
		}
		FAssetCompilingManager::Get().FinishAllCompilation();
		IStreamingManager::Get().StreamAllResources(30.f);
		bSettled = true;
		UE_LOG(LogHurlingGame, Display, TEXT("Capture scene settled after %.1f s of compiling and streaming."), WaitedFor);
		if (!PlaceReviewPlayer())
		{
			UE_LOG(LogHurlingGame, Error, TEXT("Could not set up the '%s' capture."), *Scenario);
			FPlatformMisc::RequestExitWithStatus(false, 1);
			return false;
		}
		if (bBenchmark)
		{
			BenchStartWall = LastFrameWall = FPlatformTime::Seconds();
		}
		return true;
	}
	const double Previous = Elapsed;
	Elapsed += DeltaSeconds;
	if (bBenchmark)
	{
		const double NowWall = FPlatformTime::Seconds();
		const double WallMs = (NowWall - LastFrameWall) * 1000.0;
		LastFrameWall = NowWall;
		// Skip the first 2.0 s warm-up so shader/streaming settle does not skew warm gameplay percentiles.
		if (NowWall - BenchStartWall >= 2.0)
		{
			FrameMs.Add(WallMs);
			GpuMs.Add(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
		}
		while (Script.IsValidIndex(NextStep) && Script[NextStep].At <= Elapsed)
		{
			Send(Script[NextStep].Key, Script[NextStep].Event, Script[NextStep].Value);
			++NextStep;
		}
		if (NowWall - BenchStartWall >= 2.0 + BenchDuration)
		{
			WriteBenchReport();
			FPlatformMisc::RequestExit(false);
			return false;
		}
		return true;
	}
	if (!bReviewCameraApplied && ReviewCamera.Num() >= 7 && Elapsed >= .15)
	{
		ApplyReviewCamera();
	}
	while (Script.IsValidIndex(NextStep) && Script[NextStep].At <= Elapsed)
	{
		Send(Script[NextStep].Key, Script[NextStep].Event, Script[NextStep].Value);
		++NextStep;
	}
	if (Scenario == TEXT("clear-run") && Previous < 1.25 && Elapsed >= 1.25)
	{
		const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
		if (auto* Player = Controller ? Cast<AHurlingPlayer>(Controller->GetPawn()) : nullptr)
		{
			Player->ClearToward(Player->GetActorLocation() + Player->GetActorForwardVector() * 3000.0);
		}
	}
	if (Scenario == TEXT("puckout-upfield") && Previous < PuckOutReviewScoreAt && Elapsed >= PuckOutReviewScoreAt)
	{
		auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
		if (!Mode || Mode->IsPlayStopped())
		{
			UE_LOG(LogHurlingGame, Error, TEXT("Cannot begin the puck-out capture before the throw-in."));
			FPlatformMisc::RequestExitWithStatus(false, 1);
			return false;
		}
		using namespace HurlingPractice;
		Mode->GetSliotar()->PlaceLoose(FVector(-GoalLine + 30.0, 0, 510));
		Mode->ObserveMatchBall(FVector(-GoalLine + 30.0, 0, 510), FVector(-GoalLine - 30.0, 0, 490));
	}
	if (Stills.IsValidIndex(NextStill) && Stills[NextStill] <= Elapsed && !FScreenshotRequest::IsScreenshotRequested())
	{
		if (const APlayerController* PC = GetWorld()->GetFirstPlayerController())
		{
			FVector Eye = FVector::ZeroVector;
			FRotator Angle = FRotator::ZeroRotator;
			PC->GetPlayerViewPoint(Eye, Angle);
			const FVector PawnAt = PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector::ZeroVector;
			UE_LOG(LogHurlingGame, Display, TEXT("Capture view at %.2f s: eye=%s rot=%s pawn=%s"),
				Stills[NextStill], *Eye.ToCompactString(), *Angle.ToCompactString(), *PawnAt.ToCompactString());
		}
		const FString Path = FPaths::Combine(OutputDirectory, FString::Printf(TEXT("%s_%05.2f.png"), *Scenario, Stills[NextStill]));
		FScreenshotRequest::RequestScreenshot(Path, false, false);
		UE_LOG(LogHurlingGame, Display, TEXT("Capture still requested: %s"), *Path);
		QuitAt = Elapsed + 1.5;
		++NextStill;
	}
	if (QuitAt > 0.0 && Elapsed >= QuitAt && !Stills.IsValidIndex(NextStill))
	{
		FPlatformMisc::RequestExit(false);
		return false;
	}
	return true;
}

bool UHurlingCaptureSubsystem::PlaceReviewPlayer()
{
	using namespace HurlingPractice;
	const bool bTouchline = Scenario == TEXT("touchline");
	const bool bStrike = IsShotReview(Scenario) || Scenario == TEXT("pass-run") || Scenario == TEXT("clear-run")
		|| Scenario == TEXT("solo-balance") || Scenario == TEXT("sprint-strike");
	const bool bSave = Scenario == TEXT("save");
	auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	if (!Mode || !Mode->GetSliotar() || !Controller)
	{
		return false;
	}
	if (!bStrike && !bTouchline && !bSave)
	{
		Mode->SetDrill(*Controller, Scenario == TEXT("match-setup") || Scenario == TEXT("match-teams") ? EPracticeDrill::Setup
			: Scenario.StartsWith(TEXT("match")) || Scenario == TEXT("puckout-upfield") ? EPracticeDrill::Match
			: Scenario == TEXT("contact") || Scenario == TEXT("hand-pass") ? EPracticeDrill::Contact : EPracticeDrill::FirstTouch);
		return true;
	}
	Mode->SetDrill(*Controller, bTouchline || bSave ? EPracticeDrill::Contact : EPracticeDrill::Solo);
	auto* Player = Cast<AHurlingPlayer>(Controller->GetPawn());
	const FVector Position(Scenario.StartsWith(TEXT("point")) ? GoalLine - 4500 : StartX,
		bTouchline ? Touchline - 300 : 0, CapsuleHalfHeight + 2.0);
	if (!Player || !Player->ResetAt(FTransform(Position)))
	{
		return false;
	}
	Mode->GetSliotar()->GiveTo(*Player);
	if (bSave)
	{
		if (!Mode->GetKeeper())
		{
			return false;
		}
		int32 Index = 0;
		for (AHurlingPlayer* Defender : Mode->GetDefenders())
		{
			if (!Defender->ResetAt(FTransform(Position + FVector(-1400, 1200 + 500 * Index++, 0))))
			{
				return false;
			}
		}
	}
	return true;
}

void UHurlingCaptureSubsystem::ApplyReviewCamera()
{
	APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	if (!Pawn)
	{
		return;
	}
	bReviewCameraApplied = true;
	// A trailing 1 makes the positions offsets from the point on the ground below the player.
	const FVector Base = ReviewCamera.Num() == 8 && ReviewCamera[7] != 0.0
		? Pawn->GetActorLocation() - FVector(0, 0, HurlingPractice::CapsuleHalfHeight) : FVector::ZeroVector;
	const FVector Location = Base + FVector(ReviewCamera[0], ReviewCamera[1], ReviewCamera[2]);
	const FVector Target = Base + FVector(ReviewCamera[3], ReviewCamera[4], ReviewCamera[5]);
	FActorSpawnParameters Parameters;
	Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACameraActor* Review = GetWorld()->SpawnActor<ACameraActor>(Location, (Target - Location).Rotation(), Parameters);
	if (!Review)
	{
		return;
	}
	UCameraComponent* Lens = Review->GetCameraComponent();
	Lens->SetFieldOfView(static_cast<float>(ReviewCamera[6]));
	Lens->bConstrainAspectRatio = false;
	if (const UCameraComponent* Broadcast = Pawn->FindComponentByClass<UCameraComponent>())
	{
		Lens->PostProcessSettings = Broadcast->PostProcessSettings;
		Lens->PostProcessBlendWeight = 1.f;
	}
	Controller->SetViewTarget(Review);
	UE_LOG(LogHurlingGame, Display, TEXT("Review camera at %s looking at %s; the player stands at %s."),
		*Location.ToCompactString(), *Target.ToCompactString(), *Pawn->GetActorLocation().ToCompactString());
}

void UHurlingCaptureSubsystem::WriteBenchReport() const
{
	if (FrameMs.IsEmpty())
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("Benchmark collected zero frames."));
		return;
	}
	TArray<double> SortedFrame = FrameMs;
	TArray<double> SortedGpu = GpuMs;
	SortedFrame.Sort();
	SortedGpu.Sort();
	const auto Percentile = [](const TArray<double>& Data, double P)
	{
		const int32 Index = FMath::Clamp(FMath::CeilToInt(Data.Num() * P) - 1, 0, Data.Num() - 1);
		return Data[Index];
	};
	double SumFrame = 0.0, SumGpu = 0.0;
	for (double V : FrameMs) { SumFrame += V; }
	for (double V : GpuMs) { SumGpu += V; }
	const double AvgFrame = SumFrame / FrameMs.Num();
	const double AvgGpu = SumGpu / GpuMs.Num();
	const FPlatformMemoryStats Mem = FPlatformMemory::GetStats();
	UE_LOG(LogHurlingGame, Display,
		TEXT("AshfieldBench [%s] frames=%d avg=%.2f ms (%.1f fps) p95=%.2f ms p99=%.2f ms max=%.2f ms | gpuAvg=%.2f ms gpuP95=%.2f ms | ram=%.0f MB"),
		*Scenario, FrameMs.Num(), AvgFrame, 1000.0 / FMath::Max(AvgFrame, 0.001),
		Percentile(SortedFrame, 0.95), Percentile(SortedFrame, 0.99), SortedFrame.Last(),
		AvgGpu, Percentile(SortedGpu, 0.95), static_cast<double>(Mem.UsedPhysical) / (1024.0 * 1024.0));
	FString Csv = TEXT("frame,frame_ms,gpu_ms\n");
	for (int32 I = 0; I < FrameMs.Num(); ++I)
	{
		Csv += FString::Printf(TEXT("%d,%.3f,%.3f\n"), I, FrameMs[I], GpuMs[I]);
	}
	FFileHelper::SaveStringToFile(Csv, *BenchCsvPath);
}

void UHurlingCaptureSubsystem::Deinitialize()
{
	FTSTicker::GetCoreTicker().RemoveTicker(Ticker);
	Super::Deinitialize();
}
