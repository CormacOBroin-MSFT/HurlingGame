#include "HurlPlaytestSim.h"

#include "Camera/CameraTypes.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HurlPlayerCameraManager.h"
#include "HurlCameraUserSettings.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
	constexpr double MaxMinutes = 70.0;
	constexpr double MinMinutes = 0.001;
	constexpr int32 CameraBufferChars = 256 * 1024;
	constexpr double ThrowInSpreadCm = 30.0;
	const TCHAR* CameraHeader = TEXT("match,seed,frame,seconds,dt,in_play,replay,view,cut,camera_x_cm,camera_y_cm,camera_z_cm,")
		TEXT("pitch_deg,yaw_deg,roll_deg,fov_deg,aspect,ball_u,ball_v,ball_in_front,player_u,player_v,player_in_front,player_shirt,player_home,ball_arrow,player_attack\n");

	FAutoConsoleCommandWithWorldAndArgs RunSim(
		TEXT("hurl.Sim.Run"),
		TEXT("Run seeded AI-vs-AI matches on a fixed-step QuickMatch map: hurl.Sim.Run <matches> <minutes> <seed>."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (auto* Sim = World ? World->GetSubsystem<UHurlPlaytestSim>() : nullptr)
			{
				Sim->Start(Args);
			}
			else
			{
				UE_LOG(LogHurlingGame, Error, TEXT("hurl.Sim.Run requires a local game world."));
			}
		}));

	double Percentage(int32 Count, int32 Total)
	{
		return Total > 0 ? 100.0 * Count / Total : 0.0;
	}

	bool ParseNonnegativeInt(const FString& Text, int32& Out)
	{
		TCHAR* End = nullptr;
		const int64 Value = FCString::Strtoi64(*Text, &End, 10);
		if (End == *Text || *End != '\0' || Value < 0 || Value > MAX_int32)
		{
			return false;
		}
		Out = static_cast<int32>(Value);
		return true;
	}
}

bool HurlPlaytest::FRunOptions::Parse(const TArray<FString>& Args, FRunOptions& Out)
{
	FRunOptions Parsed;
	if (Args.Num() != 3 || !ParseNonnegativeInt(Args[0], Parsed.Matches)
		|| !Args[1].IsNumeric() || !LexTryParseString(Parsed.Minutes, *Args[1]) || !ParseNonnegativeInt(Args[2], Parsed.Seed)
		|| Parsed.Matches <= 0 || !FMath::IsFinite(Parsed.Minutes)
		|| Parsed.Minutes < MinMinutes || Parsed.Minutes > MaxMinutes
		|| Parsed.Seed > MAX_int32 - (Parsed.Matches - 1))
	{
		return false;
	}
	Out = Parsed;
	return true;
}

FVector2D HurlPlaytest::ThrowInForSeed(int32 Seed)
{
	FRandomStream Random(Seed);
	const double X = Random.FRandRange(-ThrowInSpreadCm, ThrowInSpreadCm);
	const double Y = Random.FRandRange(-ThrowInSpreadCm, ThrowInSpreadCm);
	return FVector2D(X, Y);
}

const TCHAR* HurlPlaytest::FMatchStats::CsvHeader()
{
	return TEXT("match,seed,minutes,passes,passes_per_min,pass_lt_10m,pass_10_to_20m,pass_20_to_40m,pass_gt_40m,")
		TEXT("pass_gt_40m_pct,home_switches_gt_35m,away_switches_gt_35m,switch_pct,completed_passes,completion_pct,")
		TEXT("receive_release_samples,median_receive_release_s,shots_lt_21m,scores_lt_21m,shots_21_to_45m,scores_21_to_45m,")
		TEXT("shots_45_to_65m,scores_45_to_65m,shots_gt_65m,scores_gt_65m,goal_attempts,goal_attempt_saves,keeper_saves,")
		TEXT("tackles_attempted,tackles_won,tackle_fouls,handling_fouls,jostle_spills\n");
}

int32 HurlPlaytest::FMatchStats::ShotBand(double DistanceCm)
{
	return DistanceCm < 2100.0 ? 0 : DistanceCm < 4500.0 ? 1 : DistanceCm <= 6500.0 ? 2 : 3;
}

void HurlPlaytest::FMatchStats::Collect(double Now)
{
	ReceivedAt = Now;
	EndShot();
}

void HurlPlaytest::FMatchStats::Release(double Now)
{
	if (ReceivedAt)
	{
		ReleaseTimes.Add(FMath::Max(0.0, Now - *ReceivedAt));
		ReceivedAt.Reset();
	}
}

void HurlPlaytest::FMatchStats::StartPass(const FVector& At, bool bHome)
{
	EndShot();
	PassOrigin = At;
	bHomePass = bHome;
	++Passes;
}

void HurlPlaytest::FMatchStats::EndPass(const FVector& At, TOptional<bool> CatchTeam)
{
	if (!PassOrigin)
	{
		return;
	}
	const FVector Delta = At - *PassOrigin;
	const double Length = Delta.Size2D();
	const bool bLong = Length > 4000.0;
	++PassBands[Length < 1000.0 ? 0 : Length < 2000.0 ? 1 : bLong ? 3 : 2];
	LongPasses += bLong;
	Switches[bHomePass ? 0 : 1] += FMath::Abs(Delta.Y) > 3500.0;
	Completed += CatchTeam.IsSet() && *CatchTeam == bHomePass;
	PassOrigin.Reset();
}

void HurlPlaytest::FMatchStats::StartShot(double DistanceCm, bool bGoal)
{
	ActiveShotBand = ShotBand(DistanceCm);
	++Shots[ActiveShotBand];
	bGoalShot = bGoal;
	GoalAttempts += bGoal;
}

void HurlPlaytest::FMatchStats::EndShot(bool bScored, bool bSaved)
{
	if (ActiveShotBand != INDEX_NONE)
	{
		Scores[ActiveShotBand] += bScored;
		Saves += bSaved;
		GoalAttemptSaves += bSaved && bGoalShot;
		ActiveShotBand = INDEX_NONE;
	}
}

FString HurlPlaytest::FMatchStats::CsvRow(int32 Match, int32 Seed, double Minutes) const
{
	TArray<double> Ordered = ReleaseTimes;
	Ordered.Sort();
	const int32 Num = Ordered.Num();
	const FString Median = Num > 0
		? FString::Printf(TEXT("%.6f"), (Ordered[(Num - 1) / 2] + Ordered[Num / 2]) * .5)
		: FString();
	return FString::Printf(
		TEXT("%d,%d,%.6f,%d,%.6f,%d,%d,%d,%d,%.6f,%d,%d,%.6f,%d,%.6f,%d,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n"),
		Match, Seed, Minutes, Passes, Passes / Minutes, PassBands[0], PassBands[1], PassBands[2], PassBands[3],
		Percentage(LongPasses, Passes), Switches[0], Switches[1], Percentage(Switches[0] + Switches[1], Passes),
		Completed, Percentage(Completed, Passes), Num, *Median, Shots[0], Scores[0], Shots[1], Scores[1],
		Shots[2], Scores[2], Shots[3], Scores[3], GoalAttempts, GoalAttemptSaves, Saves,
		Tackles, TacklesWon, TackleFouls, HandlingFouls, JostleSpills);
}

bool UHurlPlaytestSim::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld();
}

void UHurlPlaytestSim::Deinitialize()
{
	if (bRunning)
	{
		Finish(nullptr, false);
	}
	Super::Deinitialize();
}

HurlPlaytest::FMatchStats* UHurlPlaytestSim::ActiveStats(UWorld* World)
{
	UHurlPlaytestSim* Sim = World->GetSubsystem<UHurlPlaytestSim>();
	return Sim && Sim->bRunning && Sim->Match > 0 ? &Sim->Stats : nullptr;
}

void UHurlPlaytestSim::Start(const TArray<FString>& Args)
{
	if (bRunning)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Sim.Run: a run is already active."));
		return;
	}
	bQuitOnFinish = FParse::Param(FCommandLine::Get(), TEXT("HurlSimQuit"));
	const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	if (!HurlPlaytest::FRunOptions::Parse(Args, Options) || GetWorld()->GetNetMode() != NM_Standalone
		|| !Mode || !Mode->IsMatch() || !FApp::UseFixedTimeStep() || FApp::GetFixedDeltaTime() <= 0.0)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("hurl.Sim.Run <matches> <minutes> <seed> requires a standalone QuickMatch with a fixed step (-UseFixedTimeStep -FPS=60)."));
		Finish(nullptr, false);
		return;
	}
	FString Name;
	if (!FParse::Value(FCommandLine::Get(), TEXT("HurlSimName="), Name))
	{
		Name = FString::Printf(TEXT("sim_%d_%s"), Options.Seed, *FDateTime::UtcNow().ToString());
	}
	if (Name.IsEmpty() || Name == TEXT(".") || Name == TEXT("..") || FPaths::MakeValidFileName(Name) != Name)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("hurl.Sim.Run: HurlSimName must be a single valid filename stem."));
		Finish(nullptr, false);
		return;
	}
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("Sim");
	IFileManager::Get().MakeDirectory(*Dir, true);
	StatsPath = Dir / (Name + TEXT(".csv"));
	CameraPath = Dir / (Name + TEXT("_camera.csv"));
	if (!IFileManager::Get().FileExists(*StatsPath))
	{
		CameraFile.Reset(IFileManager::Get().CreateFileWriter(*CameraPath, FILEWRITE_NoReplaceExisting));
	}
	if (!CameraFile)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("hurl.Sim.Run: cannot create run '%s' in %s (existing results are not overwritten)."), *Name, *Dir);
		Finish(nullptr, false);
		return;
	}
	Rows = HurlPlaytest::FMatchStats::CsvHeader();
	CameraBuffer = CameraHeader;
	CameraBuffer.Reserve(CameraBufferChars);
	Match = 0;
	// Each match opens on the default cameras, not the player's saved choice, so the camera stream depends only on the seed.
	UHurlCameraUserSettings::Get().BeginSimDefaults();
	bRunning = true;
}

bool UHurlPlaytestSim::Advance(AHurlingPracticeMode& Mode)
{
	if (!bRunning)
	{
		return false;
	}
	if ((!CameraFile || CameraFile->IsError()) || (Match > 0 && Frame == 0))
	{
		UE_LOG(LogHurlingGame, Error, TEXT("hurl.Sim.Run: camera data could not be recorded."));
		Finish(&Mode, false);
		return true;
	}
	if (Match > 0 && Mode.GetMatchRestart() != HurlingMatch::ERestart::FullTime)
	{
		return false;
	}
	if (Match > 0)
	{
		Rows += Stats.CsvRow(Match, Options.Seed + (Match - 1), Options.Minutes);
		UE_LOG(LogHurlingGame, Display, TEXT("hurl.Sim.Run: match %d/%d, seed %d, camera frames %d."),
			Match, Options.Matches, Options.Seed + (Match - 1), Frame);
		if (Match == Options.Matches)
		{
			Finish(&Mode, true);
			return true;
		}
	}
	++Match;
	Frame = 0;
	MatchElapsed = 0.0;
	Stats = {};
	const int32 MatchSeed = Options.Seed + (Match - 1);
	FMath::RandInit(MatchSeed);
	if (!Mode.StartSimMatch(static_cast<float>(Options.Minutes * 30.0), HurlPlaytest::ThrowInForSeed(MatchSeed), MatchSeed))
	{
		UE_LOG(LogHurlingGame, Error, TEXT("hurl.Sim.Run: failed to initialize AI-vs-AI match %d."), Match);
		Finish(&Mode, false);
	}
	else if (const auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>())
	{
		UE_LOG(LogHurlingGame, Display, TEXT("hurl.Sim.Run: match %d camera %s (closeness %d)."),
			Match, Controller->GetCameraViewName(), Controller->GetCameraCloseness());
	}
	return true;
}

void UHurlPlaytestSim::CaptureCamera(const AHurlPlayerCameraManager& Camera, const AHurlingPlayer* ActivePlayer, float DeltaSeconds)
{
	if (!bRunning || Match == 0 || !CameraFile || CameraFile->IsError())
	{
		return;
	}
	const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
	const auto* Ball = State ? State->GetSliotar() : nullptr;
	if (!Ball)
	{
		return;
	}
	const FMinimalViewInfo& POV = Camera.GetCameraCacheView();
	const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : Camera.ResolveViewportAspectRatio();
	FVector2D BallUV(-1.0, -1.0), PlayerUV(-1.0, -1.0);
	const bool bBallProjected = Camera.ProjectWorldToNormalizedScreen(Ball->GetActorLocation(), POV.Location, POV.Rotation, POV.FOV, Aspect, BallUV);
	const bool bPlayerProjected = ActivePlayer && Camera.ProjectWorldToNormalizedScreen(
		ActivePlayer->GetActorLocation(), POV.Location, POV.Rotation, POV.FOV, Aspect, PlayerUV);
	const auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
	const bool bReplay = Replay && Replay->IsPlayingReplay();
	MatchElapsed += DeltaSeconds;
	const AActor* Target = Camera.GetViewTarget();
	const auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	const TCHAR* View = bReplay ? Replay->GetReplayCameraAngleName(Replay->GetActiveReplayCameraAngle())
		: Controller && Target && Target->IsA<AHurlingPlayer>() ? Controller->GetCameraViewName() : TEXT("External");
	CameraBuffer.Appendf(
		TEXT("%d,%d,%d,%.6f,%.8f,%d,%d,%s,%d,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,%d,%.6f,%.6f,%d,%d,%d,%d,%d\n"),
		Match, Options.Seed + (Match - 1), ++Frame, MatchElapsed, DeltaSeconds,
		!bReplay && !State->IsPlayStopped() && State->GetReadySetPiece() == HurlingMatch::ERestart::None,
		bReplay, View, Camera.bGameCameraCutThisFrame || Camera.DidRigCut(),
		POV.Location.X, POV.Location.Y, POV.Location.Z, POV.Rotation.Pitch, POV.Rotation.Yaw, POV.Rotation.Roll, POV.FOV, Aspect,
		BallUV.X, BallUV.Y, bBallProjected, PlayerUV.X, PlayerUV.Y, bPlayerProjected,
		ActivePlayer ? ActivePlayer->GetShirtNumber() : 0, ActivePlayer && ActivePlayer->IsHome(),
		Camera.IsBallOffScreen(), ActivePlayer && ActivePlayer->AttackEnd() < 0.0 ? -1 : 1);
	if (CameraBuffer.Len() >= CameraBufferChars)
	{
		FlushCamera();
	}
}

bool UHurlPlaytestSim::FlushCamera()
{
	if (!CameraFile)
	{
		return false;
	}
	const FTCHARToUTF8 Data(*CameraBuffer, CameraBuffer.Len());
	CameraFile->Serialize(const_cast<ANSICHAR*>(Data.Get()), Data.Length());
	CameraBuffer.Reset();
	return !CameraFile->IsError();
}

void UHurlPlaytestSim::Finish(AHurlingPracticeMode* Mode, bool bWriteResults)
{
	if (Mode)
	{
		Mode->StopSimMatch();
	}
	bool bSaved = false;
	if (CameraFile)
	{
		const bool bFlushed = FlushCamera();
		const bool bClosed = CameraFile->Close();
		bSaved = bWriteResults && bFlushed && bClosed
			&& FFileHelper::SaveStringToFile(Rows, *StatsPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,
				&IFileManager::Get(), FILEWRITE_NoReplaceExisting);
		CameraFile.Reset();
	}
	if (bSaved)
	{
		UE_LOG(LogHurlingGame, Display, TEXT("hurl.Sim.Run: saved %s and %s."), *StatsPath, *CameraPath);
	}
	else if (bRunning)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("hurl.Sim.Run: incomplete run; no verified stats written. Camera capture: %s."), *CameraPath);
	}
	bRunning = false;
	UHurlCameraUserSettings::Get().EndSimDefaults();
	if (Mode)
	{
		if (auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>())
		{
			const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
			Controller->ApplySavedCamera(State && State->IsBeAPro());
		}
	}
	if (bQuitOnFinish)
	{
		FPlatformMisc::RequestExitWithStatus(false, bSaved ? 0 : 1);
	}
}
