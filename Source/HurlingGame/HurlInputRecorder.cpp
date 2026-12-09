#include "HurlInputRecorder.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Policies/PrettyJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UnrealClient.h"

namespace
{
	const FVector OffBallSliotarLocation(0.0, -3900.0, 6.5);
	constexpr int32 AutoPlaySettleFrames = 4;
	constexpr int32 MaxQuitScreenshotWaitFrames = 10;
	constexpr int32 MaxAncestorSearchDepth = 6;

	TAutoConsoleVariable<int32> CVarUseLegacyMM(
		TEXT("hurl.Anim.UseLegacyMM"),
		0,
		TEXT("0 = native UE 5.8 Pose Search + Chooser path (default from Phase 3); 1 = legacy FHurlingMotionMatcher fallback."),
		ECVF_Default);

	FString SanitizeTapeName(const FString& RawName)
	{
		FString Clean = RawName.TrimStartAndEnd();
		Clean.TrimQuotesInline();
		if (Clean.EndsWith(TEXT(".json"), ESearchCase::IgnoreCase))
		{
			Clean.LeftChopInline(5);
		}
		return Clean;
	}

	FString ResolveDirectoryPath(const FString& RawDir, bool bPreferExisting = false)
	{
		FString Clean = RawDir.TrimStartAndEnd();
		Clean.TrimQuotesInline();
		if (Clean.IsEmpty())
		{
			return FString();
		}
		if (!FPaths::IsRelative(Clean))
		{
			return FPaths::ConvertRelativePathToFull(Clean);
		}
		const FString FromProject = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Clean);
		if (!bPreferExisting || FPaths::DirectoryExists(FromProject))
		{
			return FromProject;
		}
		const FString FromLaunch = FPaths::ConvertRelativePathToFull(FPaths::LaunchDir(), Clean);
		if (FPaths::DirectoryExists(FromLaunch))
		{
			return FromLaunch;
		}
		return FromProject;
	}

	bool ReadBoolOrNumberField(const FJsonObject& JsonObj, const TCHAR* FieldName, bool DefaultValue = false)
	{
		bool bValue = DefaultValue;
		if (JsonObj.TryGetBoolField(FieldName, bValue))
		{
			return bValue;
		}
		double NumValue = 0.0;
		if (JsonObj.TryGetNumberField(FieldName, NumValue))
		{
			return NumValue != 0.0;
		}
		return DefaultValue;
	}

	double ReadNumberField(const FJsonObject& JsonObj, const TCHAR* FieldName, double DefaultValue = 0.0)
	{
		double Value = DefaultValue;
		return JsonObj.TryGetNumberField(FieldName, Value) ? Value : DefaultValue;
	}

	UHurlInputRecorder* FindRecorderInWorld(UWorld* World)
	{
		if (!World)
		{
			return nullptr;
		}
		if (APlayerController* FirstPC = World->GetFirstPlayerController())
		{
			if (UHurlInputRecorder* Recorder = FirstPC->FindComponentByClass<UHurlInputRecorder>())
			{
				return Recorder;
			}
		}
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			if (APlayerController* PC = It->Get())
			{
				if (UHurlInputRecorder* Recorder = PC->FindComponentByClass<UHurlInputRecorder>())
				{
					return Recorder;
				}
			}
		}
		return nullptr;
	}

	FAutoConsoleCommandWithWorldAndArgs CmdTapeRecord(
		TEXT("hurl.Tape.Record"),
		TEXT("Start recording a deterministic 60 fps input tape. Usage: hurl.Tape.Record <name>"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1 || Args[0].TrimStartAndEnd().IsEmpty())
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("Usage: hurl.Tape.Record <name>"));
				return;
			}
			if (UHurlInputRecorder* Recorder = FindRecorderInWorld(World))
			{
				Recorder->StartRecording(Args[0]);
			}
			else
			{
				UE_LOG(LogHurlingGame, Error, TEXT("hurl.Tape.Record: no UHurlInputRecorder found on active PlayerController."));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs CmdTapeStop(
		TEXT("hurl.Tape.Stop"),
		TEXT("Stop active input tape recording (saving to JSON) or stop active playback. Usage: hurl.Tape.Stop"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* World)
		{
			if (UHurlInputRecorder* Recorder = FindRecorderInWorld(World))
			{
				Recorder->StopTape();
			}
			else
			{
				UE_LOG(LogHurlingGame, Error, TEXT("hurl.Tape.Stop: no UHurlInputRecorder found on active PlayerController."));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs CmdTapePlay(
		TEXT("hurl.Tape.Play"),
		TEXT("Play back a deterministic 60 fps input tape. Usage: hurl.Tape.Play <name> [video_frame_dir]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1 || Args[0].TrimStartAndEnd().IsEmpty())
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("Usage: hurl.Tape.Play <name> [video_frame_dir]"));
				return;
			}
			if (UHurlInputRecorder* Recorder = FindRecorderInWorld(World))
			{
				const FString VideoDir = Args.Num() >= 2 ? Args[1] : FString();
				Recorder->StartPlayback(Args[0], VideoDir);
			}
			else
			{
				UE_LOG(LogHurlingGame, Error, TEXT("hurl.Tape.Play: no UHurlInputRecorder found on active PlayerController."));
			}
		}));
}

bool HurlAnimCVars::UseLegacyMotionMatcher()
{
	return CVarUseLegacyMM.GetValueOnAnyThread() != 0;
}

TSharedRef<FJsonObject> FHurlInputTape::ToJsonObject() const
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("schema_version"), static_cast<double>(SchemaVersion));
	Root->SetStringField(TEXT("name"), Name);
	Root->SetNumberField(TEXT("fps"), Fps);
	Root->SetNumberField(TEXT("fixed_dt"), FixedDt);

	TArray<TSharedPtr<FJsonValue>> StartLocArray;
	StartLocArray.Reserve(3);
	StartLocArray.Add(MakeShared<FJsonValueNumber>(StartLocation.X));
	StartLocArray.Add(MakeShared<FJsonValueNumber>(StartLocation.Y));
	StartLocArray.Add(MakeShared<FJsonValueNumber>(StartLocation.Z));
	Root->SetArrayField(TEXT("start_location"), StartLocArray);

	Root->SetNumberField(TEXT("start_yaw_deg"), static_cast<double>(StartYawDeg));
	Root->SetBoolField(TEXT("carry_ball"), bCarryBall);

	TArray<TSharedPtr<FJsonValue>> FrameValues;
	FrameValues.Reserve(Frames.Num());
	for (const FHurlTapeFrame& Frame : Frames)
	{
		TSharedRef<FJsonObject> FrameObj = MakeShared<FJsonObject>();
		FrameObj->SetNumberField(TEXT("f"), static_cast<double>(Frame.FrameIndex));
		FrameObj->SetNumberField(TEXT("dt"), Frame.DeltaTime);
		FrameObj->SetNumberField(TEXT("lx"), static_cast<double>(Frame.LeftStickX));
		FrameObj->SetNumberField(TEXT("ly"), static_cast<double>(Frame.LeftStickY));
		FrameObj->SetNumberField(TEXT("rx"), static_cast<double>(Frame.RightStickX));
		FrameObj->SetNumberField(TEXT("ry"), static_cast<double>(Frame.RightStickY));
		FrameObj->SetNumberField(TEXT("rt"), static_cast<double>(Frame.RightTrigger));
		FrameObj->SetNumberField(TEXT("lt"), static_cast<double>(Frame.LeftTrigger));
		FrameObj->SetBoolField(TEXT("pass"), Frame.bPass);
		FrameObj->SetBoolField(TEXT("shoot"), Frame.bShoot);
		FrameObj->SetBoolField(TEXT("solo"), Frame.bSolo);
		FrameObj->SetBoolField(TEXT("scoop"), Frame.bScoop);
		FrameObj->SetBoolField(TEXT("shoulder"), Frame.bShoulder);
		FrameObj->SetBoolField(TEXT("guard"), Frame.bGuard);
		FrameObj->SetBoolField(TEXT("r3"), Frame.bRightStickClick);
		FrameValues.Add(MakeShared<FJsonValueObject>(FrameObj));
	}
	Root->SetArrayField(TEXT("frames"), FrameValues);
	return Root;
}

bool FHurlInputTape::FromJsonObject(const TSharedRef<FJsonObject>& Root)
{
	const int32 ParsedSchema = static_cast<int32>(FMath::RoundToInt(ReadNumberField(*Root, TEXT("schema_version"), 0.0)));
	if (ParsedSchema != CurrentSchemaVersion)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Unsupported input tape schema_version=%d (expected %d)."),
			ParsedSchema, CurrentSchemaVersion);
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* FrameValues = nullptr;
	if (!Root->TryGetArrayField(TEXT("frames"), FrameValues))
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Input tape JSON is missing required 'frames' array."));
		return false;
	}

	FHurlInputTape Parsed;
	Parsed.SchemaVersion = ParsedSchema;
	Root->TryGetStringField(TEXT("name"), Parsed.Name);
	Parsed.Fps = ReadNumberField(*Root, TEXT("fps"), DefaultFps);
	if (Parsed.Fps <= 0.0)
	{
		Parsed.Fps = DefaultFps;
	}
	Parsed.FixedDt = ReadNumberField(*Root, TEXT("fixed_dt"), 1.0 / Parsed.Fps);
	if (Parsed.FixedDt <= 0.0)
	{
		Parsed.FixedDt = 1.0 / Parsed.Fps;
	}

	const TArray<TSharedPtr<FJsonValue>>* StartLocArray = nullptr;
	if (Root->TryGetArrayField(TEXT("start_location"), StartLocArray) && StartLocArray->Num() == 3)
	{
		Parsed.StartLocation = FVector(
			(*StartLocArray)[0]->AsNumber(),
			(*StartLocArray)[1]->AsNumber(),
			(*StartLocArray)[2]->AsNumber());
	}
	Parsed.StartYawDeg = static_cast<float>(ReadNumberField(*Root, TEXT("start_yaw_deg"), 0.0));
	Parsed.bCarryBall = ReadBoolOrNumberField(*Root, TEXT("carry_ball"), false);

	Parsed.Frames.Reserve(FrameValues->Num());
	for (int32 Index = 0; Index < FrameValues->Num(); ++Index)
	{
		const TSharedPtr<FJsonValue>& EntryVal = (*FrameValues)[Index];
		const TSharedPtr<FJsonObject> EntryObj = EntryVal.IsValid() ? EntryVal->AsObject() : nullptr;
		if (!EntryObj.IsValid())
		{
			UE_LOG(LogHurlingGame, Error, TEXT("Input tape frame %d is not a JSON object."), Index);
			return false;
		}
		FHurlTapeFrame Frame;
		Frame.FrameIndex = static_cast<int32>(FMath::RoundToInt(ReadNumberField(*EntryObj, TEXT("f"), static_cast<double>(Index))));
		Frame.DeltaTime = ReadNumberField(*EntryObj, TEXT("dt"), Parsed.FixedDt);
		Frame.LeftStickX = static_cast<float>(ReadNumberField(*EntryObj, TEXT("lx"), 0.0));
		Frame.LeftStickY = static_cast<float>(ReadNumberField(*EntryObj, TEXT("ly"), 0.0));
		Frame.RightStickX = static_cast<float>(ReadNumberField(*EntryObj, TEXT("rx"), 0.0));
		Frame.RightStickY = static_cast<float>(ReadNumberField(*EntryObj, TEXT("ry"), 0.0));
		Frame.RightTrigger = static_cast<float>(ReadNumberField(*EntryObj, TEXT("rt"), 0.0));
		Frame.LeftTrigger = static_cast<float>(ReadNumberField(*EntryObj, TEXT("lt"), 0.0));
		Frame.bPass = ReadBoolOrNumberField(*EntryObj, TEXT("pass"), false);
		Frame.bShoot = ReadBoolOrNumberField(*EntryObj, TEXT("shoot"), false);
		Frame.bSolo = ReadBoolOrNumberField(*EntryObj, TEXT("solo"), false);
		Frame.bScoop = ReadBoolOrNumberField(*EntryObj, TEXT("scoop"), false);
		Frame.bShoulder = ReadBoolOrNumberField(*EntryObj, TEXT("shoulder"), false);
		Frame.bGuard = ReadBoolOrNumberField(*EntryObj, TEXT("guard"), false);
		Frame.bRightStickClick = ReadBoolOrNumberField(*EntryObj, TEXT("r3"), false);
		Parsed.Frames.Add(Frame);
	}

	*this = MoveTemp(Parsed);
	return true;
}

bool FHurlInputTape::SerializeToJsonString(FString& OutJson) const
{
	OutJson.Reset();
	const TSharedRef<FJsonObject> Root = ToJsonObject();
	const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&OutJson);
	return FJsonSerializer::Serialize(Root, Writer);
}

bool FHurlInputTape::DeserializeFromJsonString(const FString& InJson)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(InJson);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Failed to parse input tape JSON."));
		return false;
	}
	return FromJsonObject(Root.ToSharedRef());
}

bool FHurlInputTape::SaveToFile(const FString& FilePath) const
{
	FString JsonText;
	if (!SerializeToJsonString(JsonText))
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Failed to serialize input tape '%s' to JSON."), *Name);
		return false;
	}
	const FString Directory = FPaths::GetPath(FilePath);
	if (!Directory.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*Directory, true);
	}
	if (!FFileHelper::SaveStringToFile(JsonText, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Failed to write input tape file '%s'."), *FilePath);
		return false;
	}
	return true;
}

bool FHurlInputTape::LoadFromFile(const FString& FilePath)
{
	FString JsonText;
	if (!FFileHelper::LoadFileToString(JsonText, *FilePath))
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Failed to read input tape file '%s'."), *FilePath);
		return false;
	}
	return DeserializeFromJsonString(JsonText);
}

UHurlInputRecorder::UHurlInputRecorder()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

FString UHurlInputRecorder::ResolveTapeWritePath(const FString& InTapeName, const FString& InDirOverride)
{
	const FString CleanName = SanitizeTapeName(InTapeName);
	FString EffectiveDir = ResolveDirectoryPath(InDirOverride);
	if (EffectiveDir.IsEmpty())
	{
		FString CliDir;
		if (FParse::Value(FCommandLine::Get(), TEXT("HurlTapeDir="), CliDir))
		{
			EffectiveDir = ResolveDirectoryPath(CliDir);
		}
	}
	if (EffectiveDir.IsEmpty())
	{
		EffectiveDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("InputTapes"));
	}
	return FPaths::Combine(EffectiveDir, CleanName + TEXT(".json"));
}

FString UHurlInputRecorder::ResolveTapeReadPath(const FString& InTapeName, const FString& InDirOverride)
{
	FString RawTrimmed = InTapeName.TrimStartAndEnd();
	RawTrimmed.TrimQuotesInline();
	if (RawTrimmed.IsEmpty())
	{
		return FString();
	}

	if (FPaths::FileExists(RawTrimmed))
	{
		return FPaths::ConvertRelativePathToFull(RawTrimmed);
	}

	const FString CleanName = SanitizeTapeName(RawTrimmed);
	const FString FileName = CleanName + TEXT(".json");

	// 1. Explicit directory override parameter or -HurlTapeDir=<dir> CLI switch.
	FString OverrideDir = ResolveDirectoryPath(InDirOverride, true);
	if (OverrideDir.IsEmpty())
	{
		FString CliDir;
		if (FParse::Value(FCommandLine::Get(), TEXT("HurlTapeDir="), CliDir))
		{
			OverrideDir = ResolveDirectoryPath(CliDir, true);
		}
	}
	if (!OverrideDir.IsEmpty())
	{
		const FString OverrideCandidate = FPaths::Combine(OverrideDir, FileName);
		if (FPaths::FileExists(OverrideCandidate))
		{
			return OverrideCandidate;
		}
	}

	// 2. Current project's Saved/InputTapes directory.
	const FString ProjectSavedCandidate = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("InputTapes"), FileName);
	if (FPaths::FileExists(ProjectSavedCandidate))
	{
		return FPaths::ConvertRelativePathToFull(ProjectSavedCandidate);
	}

	// 3. Walk up parent directories (e.g. from Saved/Fleet/P0B/C or Saved/StageMain to repo root Saved/InputTapes).
	FString SearchDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	FPaths::NormalizeDirectoryName(SearchDir);
	for (int32 Depth = 0; Depth < MaxAncestorSearchDepth; ++Depth)
	{
		const FString ParentDir = FPaths::GetPath(SearchDir);
		if (ParentDir.IsEmpty() || ParentDir == SearchDir)
		{
			break;
		}
		SearchDir = ParentDir;
		const FString AncestorCandidate = FPaths::Combine(SearchDir, TEXT("Saved"), TEXT("InputTapes"), FileName);
		if (FPaths::FileExists(AncestorCandidate))
		{
			return AncestorCandidate;
		}
	}

	return !OverrideDir.IsEmpty()
		? FPaths::Combine(OverrideDir, FileName)
		: FPaths::ConvertRelativePathToFull(ProjectSavedCandidate);
}

void UHurlInputRecorder::BeginPlay()
{
	Super::BeginPlay();

	const TCHAR* CmdLine = FCommandLine::Get();
	FString CliDir;
	if (FParse::Value(CmdLine, TEXT("HurlTapeDir="), CliDir))
	{
		CliDir.TrimQuotesInline();
		if (!CliDir.IsEmpty())
		{
			TapeDirOverride = CliDir;
		}
	}

	FString CliVideoDir;
	if (FParse::Value(CmdLine, TEXT("HurlTapeVideoDir="), CliVideoDir))
	{
		CliVideoDir.TrimQuotesInline();
		if (!CliVideoDir.IsEmpty())
		{
			CliVideoFrameDir = ResolveDirectoryPath(CliVideoDir);
		}
	}

	bQuitOnPlaybackComplete = FParse::Param(CmdLine, TEXT("HurlTapeQuit"));

	FString CliTapeName;
	if (FParse::Value(CmdLine, TEXT("HurlTapePlay="), CliTapeName))
	{
		CliTapeName.TrimQuotesInline();
		if (!CliTapeName.IsEmpty())
		{
			PendingAutoPlayTape = CliTapeName;
			AutoPlaySettleFramesRemaining = AutoPlaySettleFrames;
			UE_LOG(LogHurlingGame, Display, TEXT("HurlTapeAutoPlay queued: tape='%s' settleFrames=%d quit=%d"),
				*PendingAutoPlayTape, AutoPlaySettleFramesRemaining, bQuitOnPlaybackComplete ? 1 : 0);
		}
	}
}

void UHurlInputRecorder::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Mode == EHurlTapeMode::Playing)
	{
		ReleaseInjectedInputs();
		Mode = EHurlTapeMode::Idle;
		bHasActivePlaybackFrame = false;
	}
	else if (Mode == EHurlTapeMode::Recording)
	{
		StopTape();
	}
	RestoreTimingOverrides();
	Super::EndPlay(EndPlayReason);
}

void UHurlInputRecorder::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (bPendingQuitAfterScreenshot)
	{
		const bool bWaitingForShot = !VideoFrameDir.IsEmpty()
			&& FApp::CanEverRender()
			&& FScreenshotRequest::IsScreenshotRequested()
			&& QuitWaitFrames < MaxQuitScreenshotWaitFrames;
		if (bWaitingForShot)
		{
			++QuitWaitFrames;
			return;
		}
		bPendingQuitAfterScreenshot = false;
		UE_LOG(LogHurlingGame, Display, TEXT("HurlTapeQuit: exiting cleanly after playback completion."));
		FPlatformMisc::RequestExitWithStatus(false, 0);
		return;
	}

	if (!PendingAutoPlayTape.IsEmpty())
	{
		if (AutoPlaySettleFramesRemaining > 0)
		{
			--AutoPlaySettleFramesRemaining;
			return;
		}

		const APlayerController* PC = Cast<APlayerController>(GetOwner());
		if (!PC || !Cast<AHurlingPlayer>(PC->GetPawn()))
		{
			return;
		}

		const FString TapeToRun = PendingAutoPlayTape;
		PendingAutoPlayTape.Reset();
		if (!StartPlayback(TapeToRun, CliVideoFrameDir))
		{
			UE_LOG(LogHurlingGame, Error, TEXT("HurlTapeAutoPlay failed to start tape '%s'."), *TapeToRun);
			if (bQuitOnPlaybackComplete)
			{
				FPlatformMisc::RequestExitWithStatus(false, 1);
			}
		}
	}
}

bool UHurlInputRecorder::StartRecording(const FString& InTapeName)
{
	const FString CleanName = SanitizeTapeName(InTapeName);
	if (CleanName.IsEmpty())
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("StartRecording rejected empty tape name."));
		return false;
	}

	if (Mode != EHurlTapeMode::Idle)
	{
		StopTape();
	}

	ActiveTape = FHurlInputTape{};
	ActiveTape.SchemaVersion = FHurlInputTape::CurrentSchemaVersion;
	ActiveTape.Name = CleanName;
	ActiveTape.Fps = FHurlInputTape::DefaultFps;
	ActiveTape.FixedDt = FHurlInputTape::DefaultFixedDt;

	if (const APlayerController* PC = Cast<APlayerController>(GetOwner()))
	{
		if (const AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(PC->GetPawn()))
		{
			ActiveTape.StartLocation = Hurler->GetActorLocation();
			ActiveTape.StartYawDeg = static_cast<float>(Hurler->GetActorRotation().Yaw);
			ActiveTape.bCarryBall = Hurler->HasSliotar();
		}
	}

	ApplyTimingOverrides(ActiveTape.Fps, ActiveTape.FixedDt);
	Mode = EHurlTapeMode::Recording;
	bHasFinishedPlayback = false;
	bHasActivePlaybackFrame = false;

	UE_LOG(LogHurlingGame, Display, TEXT("HurlTapeRecordStarted: name=%s start=(%.2f,%.2f,%.2f) yaw=%.2f carry=%d"),
		*ActiveTape.Name,
		ActiveTape.StartLocation.X,
		ActiveTape.StartLocation.Y,
		ActiveTape.StartLocation.Z,
		ActiveTape.StartYawDeg,
		ActiveTape.bCarryBall ? 1 : 0);
	return true;
}

bool UHurlInputRecorder::StopTape()
{
	if (Mode == EHurlTapeMode::Idle)
	{
		return false;
	}

	if (Mode == EHurlTapeMode::Recording)
	{
		const FString OutPath = ResolveTapeWritePath(ActiveTape.Name, TapeDirOverride);
		const bool bSaved = ActiveTape.SaveToFile(OutPath);
		Mode = EHurlTapeMode::Idle;
		RestoreTimingOverrides();
		if (bSaved)
		{
			UE_LOG(LogHurlingGame, Display, TEXT("HurlTapeSaved: name=%s frames=%d path=%s"),
				*ActiveTape.Name, ActiveTape.Frames.Num(), *OutPath);
		}
		return bSaved;
	}

	// Stopping playback early.
	ReleaseInjectedInputs();
	Mode = EHurlTapeMode::Idle;
	bHasActivePlaybackFrame = false;
	bPlaybackInitialized = false;
	bPendingQuitAfterScreenshot = false;
	RestoreTimingOverrides();
	UE_LOG(LogHurlingGame, Display, TEXT("HurlTapePlaybackStopped: name=%s frame=%d/%d"),
		*ActiveTape.Name, PlaybackFrameIndex, ActiveTape.Frames.Num());
	return true;
}

bool UHurlInputRecorder::StartPlayback(const FString& InTapeName, const FString& InOptionalVideoFrameDir)
{
	if (InTapeName.TrimStartAndEnd().IsEmpty())
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("StartPlayback rejected empty tape name."));
		return false;
	}

	if (Mode != EHurlTapeMode::Idle)
	{
		StopTape();
	}

	const FString TapePath = ResolveTapeReadPath(InTapeName, TapeDirOverride);
	if (TapePath.IsEmpty() || !FPaths::FileExists(TapePath))
	{
		UE_LOG(LogHurlingGame, Error, TEXT("StartPlayback could not find input tape '%s' (checked '%s')."),
			*InTapeName, *TapePath);
		return false;
	}

	FHurlInputTape LoadedTape;
	if (!LoadedTape.LoadFromFile(TapePath))
	{
		return false;
	}
	if (LoadedTape.Frames.IsEmpty())
	{
		UE_LOG(LogHurlingGame, Error, TEXT("StartPlayback rejected tape '%s' because it contains 0 frames."), *TapePath);
		return false;
	}

	ActiveTape = MoveTemp(LoadedTape);
	if (ActiveTape.Name.IsEmpty())
	{
		ActiveTape.Name = SanitizeTapeName(InTapeName);
	}

	VideoFrameDir = !InOptionalVideoFrameDir.IsEmpty()
		? ResolveDirectoryPath(InOptionalVideoFrameDir)
		: CliVideoFrameDir;
	if (!VideoFrameDir.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*VideoFrameDir, true);
	}

	Mode = EHurlTapeMode::Playing;
	PlaybackFrameIndex = 0;
	bPlaybackInitialized = false;
	bHasActivePlaybackFrame = false;
	bHasFinishedPlayback = false;
	bPendingQuitAfterScreenshot = false;
	QuitWaitFrames = 0;
	CurrentPlaybackFrame = FHurlTapeFrame{};
	PrevPlaybackFrame = FHurlTapeFrame{};
	PlaybackEndLocation = FVector::ZeroVector;
	PlaybackEndRotation = FRotator::ZeroRotator;

	UE_LOG(LogHurlingGame, Display, TEXT("HurlTapePlayStarted: name=%s frames=%d fps=%.2f path=%s videoDir=%s"),
		*ActiveTape.Name,
		ActiveTape.Frames.Num(),
		ActiveTape.Fps,
		*TapePath,
		VideoFrameDir.IsEmpty() ? TEXT("<none>") : *VideoFrameDir);
	return true;
}

bool UHurlInputRecorder::ConsumePlaybackDriveOverride(
	FVector2D& OutLeftStick,
	float& OutSprint,
	bool& OutGuard,
	bool& OutSolo,
	FVector2D& OutRightStick) const
{
	if (Mode != EHurlTapeMode::Playing || !bHasActivePlaybackFrame)
	{
		return false;
	}
	OutLeftStick = FVector2D(CurrentPlaybackFrame.LeftStickX, CurrentPlaybackFrame.LeftStickY);
	OutSprint = CurrentPlaybackFrame.RightTrigger;
	OutGuard = CurrentPlaybackFrame.bGuard;
	OutSolo = CurrentPlaybackFrame.bSolo;
	OutRightStick = FVector2D(CurrentPlaybackFrame.RightStickX, CurrentPlaybackFrame.RightStickY);
	return true;
}

void UHurlInputRecorder::TickFromController(float InDeltaTime, UPlayerInput* InPlayerInput)
{
	if (Mode == EHurlTapeMode::Recording)
	{
		RecordCurrentFrame(InDeltaTime, InPlayerInput);
		return;
	}

	if (Mode != EHurlTapeMode::Playing)
	{
		return;
	}

	if (!bPlaybackInitialized)
	{
		InitializePlaybackFrameZero(InPlayerInput);
	}

	if (PlaybackFrameIndex >= ActiveTape.Frames.Num())
	{
		CompletePlayback();
		return;
	}

	const int32 AppliedIndex = PlaybackFrameIndex;
	CurrentPlaybackFrame = ActiveTape.Frames[AppliedIndex];
	bHasActivePlaybackFrame = true;

	InjectFrameInputs(CurrentPlaybackFrame, PrevPlaybackFrame);
	PrevPlaybackFrame = CurrentPlaybackFrame;
	++PlaybackFrameIndex;

	OnTapeFrameApplied.Broadcast(AppliedIndex, CurrentPlaybackFrame, InDeltaTime);

	if (!VideoFrameDir.IsEmpty() && FApp::CanEverRender())
	{
		const FString FramePath = FPaths::Combine(VideoFrameDir, FString::Printf(TEXT("frame_%05d.png"), AppliedIndex));
		FScreenshotRequest::RequestScreenshot(FramePath, true, false);
	}
}

void UHurlInputRecorder::RecordCurrentFrame(float InDeltaTime, UPlayerInput* InPlayerInput)
{
	if (!InPlayerInput)
	{
		return;
	}

	FHurlTapeFrame Frame;
	Frame.FrameIndex = ActiveTape.Frames.Num();
	Frame.DeltaTime = static_cast<double>(InDeltaTime);

	float LeftX = InPlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftX);
	float LeftY = InPlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftY);
	if (FMath::Square(LeftX) + FMath::Square(LeftY) < 1e-4f)
	{
		const double KbX = (InPlayerInput->IsPressed(EKeys::D) ? 1.0 : 0.0)
			- (InPlayerInput->IsPressed(EKeys::A) ? 1.0 : 0.0);
		const double KbY = (InPlayerInput->IsPressed(EKeys::W) ? 1.0 : 0.0)
			- (InPlayerInput->IsPressed(EKeys::S) ? 1.0 : 0.0);
		const FVector2D KbVec = FVector2D(KbX, KbY).GetSafeNormal();
		LeftX = static_cast<float>(KbVec.X);
		LeftY = static_cast<float>(KbVec.Y);
	}

	Frame.LeftStickX = LeftX;
	Frame.LeftStickY = LeftY;
	Frame.RightStickX = InPlayerInput->GetRawKeyValue(EKeys::Gamepad_RightX);
	Frame.RightStickY = InPlayerInput->GetRawKeyValue(EKeys::Gamepad_RightY);
	Frame.RightTrigger = InPlayerInput->IsPressed(EKeys::LeftShift)
		? 1.f : InPlayerInput->GetRawKeyValue(EKeys::Gamepad_RightTriggerAxis);
	Frame.LeftTrigger = InPlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftTriggerAxis);

	Frame.bPass = InPlayerInput->IsPressed(EKeys::Gamepad_FaceButton_Bottom) || InPlayerInput->IsPressed(EKeys::J);
	Frame.bShoot = InPlayerInput->IsPressed(EKeys::Gamepad_FaceButton_Right) || InPlayerInput->IsPressed(EKeys::K);
	Frame.bSolo = InPlayerInput->IsPressed(EKeys::Gamepad_RightShoulder) || InPlayerInput->IsPressed(EKeys::SpaceBar);
	Frame.bScoop = InPlayerInput->IsPressed(EKeys::Gamepad_FaceButton_Left) || InPlayerInput->IsPressed(EKeys::E);
	Frame.bShoulder = InPlayerInput->IsPressed(EKeys::Gamepad_FaceButton_Top) || InPlayerInput->IsPressed(EKeys::F);
	Frame.bGuard = InPlayerInput->IsPressed(EKeys::Gamepad_LeftShoulder) || InPlayerInput->IsPressed(EKeys::Q);
	Frame.bRightStickClick = InPlayerInput->IsPressed(EKeys::Gamepad_RightThumbstick);

	ActiveTape.Frames.Add(Frame);
}

void UHurlInputRecorder::InitializePlaybackFrameZero(UPlayerInput* InPlayerInput)
{
	ApplyTimingOverrides(ActiveTape.Fps, ActiveTape.FixedDt);
	if (InPlayerInput)
	{
		InPlayerInput->FlushPressedKeys();
	}
	PrevPlaybackFrame = FHurlTapeFrame{};

	UWorld* World = GetWorld();
	APlayerController* PC = Cast<APlayerController>(GetOwner());
	if (World && PC)
	{
		AHurlingPracticeMode* PracticeMode = World->GetAuthGameMode<AHurlingPracticeMode>();
		AHurlingPracticeController* PracticePC = Cast<AHurlingPracticeController>(PC);
		if (PracticeMode && PracticePC && (PracticeMode->IsSetup() || PracticeMode->IsRepFinished()))
		{
			PracticeMode->SetDrill(*PracticePC, EPracticeDrill::Solo);
		}
		if (PracticePC)
		{
			PracticePC->ClearReception();
		}

		if (AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(PC->GetPawn()))
		{
			Hurler->CancelShotCharge();
			const FTransform StartTransform(
				FRotator(0.0, static_cast<double>(ActiveTape.StartYawDeg), 0.0),
				ActiveTape.StartLocation);
			if (!Hurler->ResetAt(StartTransform))
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("HurlTapePlay: ResetAt failed for tape '%s' at (%.1f,%.1f,%.1f)."),
					*ActiveTape.Name, ActiveTape.StartLocation.X, ActiveTape.StartLocation.Y, ActiveTape.StartLocation.Z);
			}

			AHurlingSliotar* Ball = PracticeMode ? PracticeMode->GetSliotar() : nullptr;
			if (!Ball)
			{
				Ball = Cast<AHurlingSliotar>(UGameplayStatics::GetActorOfClass(World, AHurlingSliotar::StaticClass()));
			}
			if (Ball)
			{
				Ball->ClearHistory();
				if (ActiveTape.bCarryBall)
				{
					Ball->GiveTo(*Hurler);
				}
				else
				{
					Ball->PlaceLoose(OffBallSliotarLocation);
				}
			}
		}
	}

	bPlaybackInitialized = true;
	OnPlaybackStarted.Broadcast(ActiveTape.Name);
}

void UHurlInputRecorder::CompletePlayback()
{
	ReleaseInjectedInputs();

	if (const APlayerController* PC = Cast<APlayerController>(GetOwner()))
	{
		if (const APawn* ControlledPawn = PC->GetPawn())
		{
			PlaybackEndLocation = ControlledPawn->GetActorLocation();
			PlaybackEndRotation = ControlledPawn->GetActorRotation();
		}
	}

	UE_LOG(LogHurlingGame, Display, TEXT("HurlTapeComplete: name=%s frames=%d end=(%.2f,%.2f,%.2f) yaw=%.2f"),
		*ActiveTape.Name,
		ActiveTape.Frames.Num(),
		PlaybackEndLocation.X,
		PlaybackEndLocation.Y,
		PlaybackEndLocation.Z,
		PlaybackEndRotation.Yaw);

	const FString FinishedTapeName = ActiveTape.Name;
	Mode = EHurlTapeMode::Idle;
	bHasActivePlaybackFrame = false;
	bPlaybackInitialized = false;
	bHasFinishedPlayback = true;

	RestoreTimingOverrides();
	OnPlaybackFinished.Broadcast(FinishedTapeName);

	if (bQuitOnPlaybackComplete && Mode == EHurlTapeMode::Idle)
	{
		bPendingQuitAfterScreenshot = true;
		QuitWaitFrames = 0;
	}
}

void UHurlInputRecorder::InjectFrameInputs(const FHurlTapeFrame& InCurrent, const FHurlTapeFrame& InPrevious) const
{
	SendControllerKey(EKeys::Gamepad_LeftX, IE_Axis, InCurrent.LeftStickX);
	SendControllerKey(EKeys::Gamepad_LeftY, IE_Axis, InCurrent.LeftStickY);
	SendControllerKey(EKeys::Gamepad_RightX, IE_Axis, InCurrent.RightStickX);
	SendControllerKey(EKeys::Gamepad_RightY, IE_Axis, InCurrent.RightStickY);
	SendControllerKey(EKeys::Gamepad_RightTriggerAxis, IE_Axis, InCurrent.RightTrigger);
	SendControllerKey(EKeys::Gamepad_LeftTriggerAxis, IE_Axis, InCurrent.LeftTrigger);

	const auto EmitButtonEdge = [this](const FKey& Key, bool bWasDown, bool bIsDown)
	{
		if (!bWasDown && bIsDown)
		{
			SendControllerKey(Key, IE_Pressed);
		}
		else if (bWasDown && !bIsDown)
		{
			SendControllerKey(Key, IE_Released);
		}
	};

	EmitButtonEdge(EKeys::Gamepad_FaceButton_Bottom, InPrevious.bPass, InCurrent.bPass);
	EmitButtonEdge(EKeys::Gamepad_FaceButton_Right, InPrevious.bShoot, InCurrent.bShoot);
	EmitButtonEdge(EKeys::Gamepad_RightShoulder, InPrevious.bSolo, InCurrent.bSolo);
	EmitButtonEdge(EKeys::Gamepad_FaceButton_Left, InPrevious.bScoop, InCurrent.bScoop);
	EmitButtonEdge(EKeys::Gamepad_FaceButton_Top, InPrevious.bShoulder, InCurrent.bShoulder);
	EmitButtonEdge(EKeys::Gamepad_LeftShoulder, InPrevious.bGuard, InCurrent.bGuard);
	EmitButtonEdge(EKeys::Gamepad_RightThumbstick, InPrevious.bRightStickClick, InCurrent.bRightStickClick);
}

void UHurlInputRecorder::ReleaseInjectedInputs()
{
	const FHurlTapeFrame NeutralFrame{};
	InjectFrameInputs(NeutralFrame, PrevPlaybackFrame);
	PrevPlaybackFrame = NeutralFrame;
	CurrentPlaybackFrame = NeutralFrame;
}

void UHurlInputRecorder::SendControllerKey(const FKey& Key, EInputEvent Event, float AnalogValue) const
{
	if (APlayerController* PC = Cast<APlayerController>(GetOwner()))
	{
		const float Amount = Event == IE_Axis ? AnalogValue : (Event == IE_Released ? 0.f : 1.f);
		PC->InputKey(FInputKeyEventArgs(
			nullptr,
			FInputDeviceId::CreateFromInternalId(0),
			Key,
			Event,
			Amount,
			false,
			FPlatformTime::Cycles64()));
	}
}

void UHurlInputRecorder::ApplyTimingOverrides(double InFps, double InFixedDt)
{
	if (bTimingOverridesActive)
	{
		return;
	}

	const double EffectiveFps = InFps > 0.0 ? InFps : FHurlInputTape::DefaultFps;
	const double EffectiveFixedDt = InFixedDt > 0.0 ? InFixedDt : (1.0 / EffectiveFps);

	bSavedUseFixedTimeStep = FApp::UseFixedTimeStep();
	SavedFixedDeltaTime = FApp::GetFixedDeltaTime();
	FApp::SetUseFixedTimeStep(true);
	FApp::SetFixedDeltaTime(EffectiveFixedDt);

	bOverrodeMaxFps = false;
	if (IConsoleVariable* MaxFpsCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
	{
		const uint32 SetByFlags = MaxFpsCVar->GetFlags() & ECVF_SetByMask;
		FString CliMaxFpsValue;
		const bool bCliForcedMaxFps = (SetByFlags == ECVF_SetByCommandline)
			|| FParse::Value(FCommandLine::Get(), TEXT("MaxFPS="), CliMaxFpsValue);
		if (!bCliForcedMaxFps)
		{
			SavedMaxFps = MaxFpsCVar->GetFloat();
			MaxFpsCVar->Set(static_cast<float>(EffectiveFps), ECVF_SetByConsole);
			bOverrodeMaxFps = true;
		}
	}

	bTimingOverridesActive = true;
}

void UHurlInputRecorder::RestoreTimingOverrides()
{
	if (!bTimingOverridesActive)
	{
		return;
	}

	const bool bCliForcedFixedStep = FParse::Param(FCommandLine::Get(), TEXT("UseFixedTimeStep"))
		|| FParse::Param(FCommandLine::Get(), TEXT("Benchmark"));
	if (!bCliForcedFixedStep)
	{
		FApp::SetUseFixedTimeStep(bSavedUseFixedTimeStep);
		FApp::SetFixedDeltaTime(SavedFixedDeltaTime);
	}

	if (bOverrodeMaxFps)
	{
		if (IConsoleVariable* MaxFpsCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
		{
			MaxFpsCVar->Set(SavedMaxFps, ECVF_SetByConsole);
		}
		bOverrodeMaxFps = false;
	}

	bTimingOverridesActive = false;
}

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlInputTapeSerializationTest, "Hurling.Anim.InputTapeSerialization",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlInputTapeSerializationTest::RunTest(const FString&)
{
	// 1. Verify hurl.Anim.UseLegacyMM CVar exists, defaults to 0 (Phase 3+), and toggles HurlAnimCVars::UseLegacyMotionMatcher().
	{
		IConsoleVariable* LegacyCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("hurl.Anim.UseLegacyMM"));
		TestNotNull(TEXT("hurl.Anim.UseLegacyMM console variable is registered"), LegacyCVar);
		if (LegacyCVar)
		{
			const int32 OriginalVal = LegacyCVar->GetInt();
			TestEqual(TEXT("hurl.Anim.UseLegacyMM defaults to 0 (Pose Search)"), OriginalVal, 0);
			TestFalse(TEXT("UseLegacyMotionMatcher() is false by default"), HurlAnimCVars::UseLegacyMotionMatcher());

			LegacyCVar->Set(1, ECVF_SetByConsole);
			TestTrue(TEXT("UseLegacyMotionMatcher() is true when CVar is 1"), HurlAnimCVars::UseLegacyMotionMatcher());

			LegacyCVar->Set(OriginalVal, ECVF_SetByConsole);
			TestFalse(TEXT("UseLegacyMotionMatcher() restores to false"), HurlAnimCVars::UseLegacyMotionMatcher());
		}
	}

	// 2. Build a multi-frame tape exercising all fields & IEEE-754 float precision.
	FHurlInputTape Original;
	Original.SchemaVersion = FHurlInputTape::CurrentSchemaVersion;
	Original.Name = TEXT("unit_test_roundtrip");
	Original.Fps = 60.0;
	Original.FixedDt = 0.016666666666666666;
	Original.StartLocation = FVector(4850.125, -312.75, 93.0);
	Original.StartYawDeg = -135.375f;
	Original.bCarryBall = true;

	{
		FHurlTapeFrame F0;
		F0.FrameIndex = 0;
		F0.DeltaTime = 0.016666666666666666;
		F0.LeftStickX = 0.1234567f;
		F0.LeftStickY = -0.9876543f;
		F0.RightStickX = 0.33333334f;
		F0.RightStickY = -0.6666667f;
		F0.RightTrigger = 0.70710677f;
		F0.LeftTrigger = 0.25f;
		F0.bPass = true;
		F0.bGuard = true;
		Original.Frames.Add(F0);

		FHurlTapeFrame F1;
		F1.FrameIndex = 1;
		F1.DeltaTime = 0.016666666666666666;
		F1.LeftStickX = -0.84210527f;
		F1.LeftStickY = 0.5393132f;
		F1.RightStickX = 0.f;
		F1.RightStickY = 1.f;
		F1.RightTrigger = 1.f;
		F1.LeftTrigger = 0.00012207031f;
		F1.bShoot = true;
		F1.bSolo = true;
		Original.Frames.Add(F1);

		FHurlTapeFrame F2;
		F2.FrameIndex = 2;
		F2.DeltaTime = 0.016666666666666666;
		F2.LeftStickX = 0.f;
		F2.LeftStickY = 0.f;
		F2.RightStickX = -0.5f;
		F2.RightStickY = 0.5f;
		F2.RightTrigger = 0.f;
		F2.LeftTrigger = 0.99999994f;
		F2.bScoop = true;
		F2.bShoulder = true;
		F2.bRightStickClick = true;
		Original.Frames.Add(F2);
	}

	// 3. Verify serialized JSON contains all exact schema keys.
	FString JsonString;
	TestTrue(TEXT("SerializeToJsonString succeeds"), Original.SerializeToJsonString(JsonString));
	{
		TSharedPtr<FJsonObject> ParsedRoot;
		TestTrue(TEXT("Serialized output parses as JSON object"),
			FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonString), ParsedRoot) && ParsedRoot.IsValid());
		if (ParsedRoot.IsValid())
		{
			TestTrue(TEXT("JSON has schema_version"), ParsedRoot->HasField(TEXT("schema_version")));
			TestTrue(TEXT("JSON has name"), ParsedRoot->HasField(TEXT("name")));
			TestTrue(TEXT("JSON has fps"), ParsedRoot->HasField(TEXT("fps")));
			TestTrue(TEXT("JSON has fixed_dt"), ParsedRoot->HasField(TEXT("fixed_dt")));
			TestTrue(TEXT("JSON has start_location"), ParsedRoot->HasField(TEXT("start_location")));
			TestTrue(TEXT("JSON has start_yaw_deg"), ParsedRoot->HasField(TEXT("start_yaw_deg")));
			TestTrue(TEXT("JSON has carry_ball"), ParsedRoot->HasField(TEXT("carry_ball")));
			TestTrue(TEXT("JSON has frames"), ParsedRoot->HasField(TEXT("frames")));
			const TArray<TSharedPtr<FJsonValue>>* JsonFrames = nullptr;
			if (TestTrue(TEXT("frames is an array of 3"), ParsedRoot->TryGetArrayField(TEXT("frames"), JsonFrames) && JsonFrames->Num() == 3))
			{
				const TSharedPtr<FJsonObject> Frame0Obj = (*JsonFrames)[0]->AsObject();
				if (TestTrue(TEXT("frame 0 is an object"), Frame0Obj.IsValid()))
				{
					const TCHAR* RequiredFrameFields[] = {
						TEXT("f"), TEXT("dt"), TEXT("lx"), TEXT("ly"), TEXT("rx"), TEXT("ry"),
						TEXT("rt"), TEXT("lt"), TEXT("pass"), TEXT("shoot"), TEXT("solo"),
						TEXT("scoop"), TEXT("shoulder"), TEXT("guard"), TEXT("r3")
					};
					for (const TCHAR* Field : RequiredFrameFields)
					{
						TestTrue(FString::Printf(TEXT("frame 0 has '%s'"), Field), Frame0Obj->HasField(Field));
					}
				}
			}
		}
	}

	// 4. Round-trip through disk under Saved/InputTapes using path resolvers, then clean up.
	const FString TestDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("InputTapes"), TEXT("_UnitTestTemp"));
	const FString WritePath = UHurlInputRecorder::ResolveTapeWritePath(TEXT("unit_test_roundtrip.json"), TestDir);
	TestTrue(TEXT("ResolveTapeWritePath strips duplicate .json extension"),
		WritePath.EndsWith(TEXT("unit_test_roundtrip.json")) && !WritePath.EndsWith(TEXT(".json.json")));

	TestTrue(TEXT("SaveToFile writes tape to disk"), Original.SaveToFile(WritePath));

	const FString ReadPath = UHurlInputRecorder::ResolveTapeReadPath(TEXT("unit_test_roundtrip"), TestDir);
	TestTrue(TEXT("ResolveTapeReadPath locates saved tape"), FPaths::FileExists(ReadPath));

	FHurlInputTape Loaded;
	const bool bLoadedOk = Loaded.LoadFromFile(ReadPath);
	IFileManager::Get().Delete(*WritePath, false, true);
	IFileManager::Get().DeleteDirectory(*TestDir, false, true);

	TestTrue(TEXT("LoadFromFile reads tape back from disk"), bLoadedOk);
	TestEqual(TEXT("schema_version preserved"), Loaded.SchemaVersion, Original.SchemaVersion);
	TestEqual(TEXT("name preserved"), Loaded.Name, Original.Name);
	TestTrue(TEXT("fps preserved"), FMath::IsNearlyEqual(Loaded.Fps, Original.Fps, 1e-12));
	TestTrue(TEXT("fixed_dt preserved"), FMath::IsNearlyEqual(Loaded.FixedDt, Original.FixedDt, 1e-15));
	TestTrue(TEXT("start_location preserved"), Loaded.StartLocation.Equals(Original.StartLocation, 1e-9));
	TestEqual(TEXT("start_yaw_deg exact float fidelity"), Loaded.StartYawDeg, Original.StartYawDeg, 0.f);
	TestEqual(TEXT("carry_ball preserved"), Loaded.bCarryBall, Original.bCarryBall);
	TestEqual(TEXT("frame count preserved"), Loaded.Frames.Num(), Original.Frames.Num());

	for (int32 Index = 0; Index < FMath::Min(Loaded.Frames.Num(), Original.Frames.Num()); ++Index)
	{
		const FHurlTapeFrame& Expected = Original.Frames[Index];
		const FHurlTapeFrame& Actual = Loaded.Frames[Index];
		TestEqual(FString::Printf(TEXT("frame %d f"), Index), Actual.FrameIndex, Expected.FrameIndex);
		TestEqual(FString::Printf(TEXT("frame %d dt exact"), Index), Actual.DeltaTime, Expected.DeltaTime, 0.0);
		TestEqual(FString::Printf(TEXT("frame %d lx exact"), Index), Actual.LeftStickX, Expected.LeftStickX, 0.f);
		TestEqual(FString::Printf(TEXT("frame %d ly exact"), Index), Actual.LeftStickY, Expected.LeftStickY, 0.f);
		TestEqual(FString::Printf(TEXT("frame %d rx exact"), Index), Actual.RightStickX, Expected.RightStickX, 0.f);
		TestEqual(FString::Printf(TEXT("frame %d ry exact"), Index), Actual.RightStickY, Expected.RightStickY, 0.f);
		TestEqual(FString::Printf(TEXT("frame %d rt exact"), Index), Actual.RightTrigger, Expected.RightTrigger, 0.f);
		TestEqual(FString::Printf(TEXT("frame %d lt exact"), Index), Actual.LeftTrigger, Expected.LeftTrigger, 0.f);
		TestEqual(FString::Printf(TEXT("frame %d pass"), Index), Actual.bPass, Expected.bPass);
		TestEqual(FString::Printf(TEXT("frame %d shoot"), Index), Actual.bShoot, Expected.bShoot);
		TestEqual(FString::Printf(TEXT("frame %d solo"), Index), Actual.bSolo, Expected.bSolo);
		TestEqual(FString::Printf(TEXT("frame %d scoop"), Index), Actual.bScoop, Expected.bScoop);
		TestEqual(FString::Printf(TEXT("frame %d shoulder"), Index), Actual.bShoulder, Expected.bShoulder);
		TestEqual(FString::Printf(TEXT("frame %d guard"), Index), Actual.bGuard, Expected.bGuard);
		TestEqual(FString::Printf(TEXT("frame %d r3"), Index), Actual.bRightStickClick, Expected.bRightStickClick);
	}

	// 5. Verify external schema tolerance (0/1 booleans) and schema_version rejection.
	{
		const FString IntBoolJson = TEXT(
			"{\"schema_version\":1,\"name\":\"intbool\",\"fps\":60,\"fixed_dt\":0.016666666666666666,"
			"\"start_location\":[0,0,93],\"start_yaw_deg\":90,\"carry_ball\":1,"
			"\"frames\":[{\"f\":0,\"dt\":0.016666666666666666,\"lx\":0.5,\"ly\":-0.25,"
			"\"rx\":0,\"ry\":0,\"rt\":1,\"lt\":0,"
			"\"pass\":1,\"shoot\":0,\"solo\":1,\"scoop\":0,\"shoulder\":1,\"guard\":0,\"r3\":1}]}");
		FHurlInputTape IntBoolTape;
		TestTrue(TEXT("Deserialize accepts 0/1 numeric booleans"), IntBoolTape.DeserializeFromJsonString(IntBoolJson));
		TestTrue(TEXT("carry_ball=1 parsed as true"), IntBoolTape.bCarryBall);
		if (TestEqual(TEXT("1 frame parsed"), IntBoolTape.Frames.Num(), 1))
		{
			TestTrue(TEXT("pass=1 parsed true"), IntBoolTape.Frames[0].bPass);
			TestFalse(TEXT("shoot=0 parsed false"), IntBoolTape.Frames[0].bShoot);
			TestTrue(TEXT("solo=1 parsed true"), IntBoolTape.Frames[0].bSolo);
			TestTrue(TEXT("shoulder=1 parsed true"), IntBoolTape.Frames[0].bShoulder);
			TestTrue(TEXT("r3=1 parsed true"), IntBoolTape.Frames[0].bRightStickClick);
		}

		const FString BadSchemaJson = TEXT("{\"schema_version\":99,\"frames\":[]}");
		FHurlInputTape BadTape;
		AddExpectedError(TEXT("Unsupported input tape schema_version=99"), EAutomationExpectedErrorFlags::Contains, 1);
		TestFalse(TEXT("Unsupported schema_version is rejected"), BadTape.DeserializeFromJsonString(BadSchemaJson));
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
