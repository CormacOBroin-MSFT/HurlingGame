#include "HurlingPracticeController.h"

#include "Components/InputComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "HurlAnimMetrics.h"
#include "HurlBeAProTuning.h"
#include "HurlCameraTuning.h"
#include "HurlCameraUserSettings.h"
#include "HurlInputRecorder.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPlayer.h"
#include "HurlingPlayerState.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "HAL/IConsoleManager.h"

namespace
{
	constexpr double GuardHoldTime = .22;
	constexpr double SwitchStickDeadZone = .32;

	/** Console camera names: broadcast | endtoend | proangled | pro (the Pro slot: the Be a Pro follow cam until P8b). */
	bool ParseHurlCameraToken(const FString& Token, EHurlingCameraView& OutView)
	{
		if (Token.Equals(TEXT("broadcast"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("bc"), ESearchCase::IgnoreCase))
		{
			OutView = EHurlingCameraView::Broadcast;
		}
		else if (Token.Equals(TEXT("endtoend"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("end-to-end"), ESearchCase::IgnoreCase)
			|| Token.Equals(TEXT("e2e"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("upfield"), ESearchCase::IgnoreCase))
		{
			OutView = EHurlingCameraView::EndToEnd;
		}
		else if (Token.Equals(TEXT("proangled"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("angled"), ESearchCase::IgnoreCase)
			|| Token.Equals(TEXT("northwest"), ESearchCase::IgnoreCase))
		{
			OutView = EHurlingCameraView::ProAngled;
		}
		else if (Token.Equals(TEXT("pro"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("beapro"), ESearchCase::IgnoreCase)
			|| Token.Equals(TEXT("be-a-pro"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("follow"), ESearchCase::IgnoreCase))
		{
			OutView = EHurlingCameraView::BeAPro;
		}
		else
		{
			return false;
		}
		return true;
	}

	FAutoConsoleCommandWithWorldAndArgs CmdCameraView(
		TEXT("hurl.Camera.View"),
		TEXT("Select the match camera: broadcast | endtoend | proangled | pro (no argument prints it). The choice is saved."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
			if (!PC)
			{
				return;
			}
			EHurlingCameraView View = PC->GetCameraView();
			if (!Args.IsEmpty())
			{
				if (!ParseHurlCameraToken(Args[0].TrimStartAndEnd(), View))
				{
					UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Camera.View: unknown camera '%s'. Use broadcast | endtoend | proangled | pro."), *Args[0]);
					return;
				}
				PC->SelectCameraView(View);
			}
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.Camera.View = %s (%s)"), PC->GetCameraViewName(), *PC->GetCameraClosenessName());
		}));

	FAutoConsoleCommandWithWorldAndArgs CmdCameraCloseness(
		TEXT("hurl.Camera.Closeness"),
		TEXT("Camera closeness preset: hurl.Camera.Closeness <broadcast | endtoend | proangled | pro> <0-4> (0 = closest, 4 = widest; ")
		TEXT("out-of-range values clamp). With only a camera it prints that camera's preset; with no argument, every camera's. Saved."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
			if (!PC)
			{
				return;
			}
			const auto Print = [PC](EHurlingCameraView View)
			{
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Camera.Closeness %s = %d (%s)"), AHurlingPracticeController::GetCameraViewName(View),
					PC->GetCameraCloseness(View), *PC->GetCameraClosenessName(View));
			};
			if (Args.IsEmpty())
			{
				for (const EHurlingCameraView View : UHurlCameraUserSettings::GetCycle(true))
				{
					Print(View);
				}
				return;
			}
			EHurlingCameraView View;
			if (!ParseHurlCameraToken(Args[0].TrimStartAndEnd(), View))
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Camera.Closeness: unknown camera '%s'. Use broadcast | endtoend | proangled | pro."), *Args[0]);
				return;
			}
			if (Args.Num() > 1)
			{
				const FString Value = Args[1].TrimStartAndEnd();
				if (!Value.IsNumeric())
				{
					UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Camera.Closeness: '%s' is not a preset number (0-%d)."), *Value, PC->GetCameraClosenessCount() - 1);
					return;
				}
				const int32 Requested = FCString::Atoi(*Value);
				PC->SetCameraCloseness(View, Requested);
				if (PC->GetCameraCloseness(View) != Requested)
				{
					UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Camera.Closeness: %d is out of range; clamped to %d."), Requested, PC->GetCameraCloseness(View));
				}
			}
			Print(View);
		}));

	FAutoConsoleCommandWithWorldAndArgs CmdTackleIcon(
		TEXT("hurl.Tackle.Icon"),
		TEXT("Tackle context icon above the rival X would challenge: on | off | 1 | 0 (no argument prints the setting)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
			if (!PC)
			{
				return;
			}
			if (!Args.IsEmpty())
			{
				const FString Token = Args[0].TrimStartAndEnd();
				if (Token.Equals(TEXT("on"), ESearchCase::IgnoreCase) || Token == TEXT("1"))
				{
					PC->SetTackleIconEnabled(true);
				}
				else if (Token.Equals(TEXT("off"), ESearchCase::IgnoreCase) || Token == TEXT("0"))
				{
					PC->SetTackleIconEnabled(false);
				}
				else
				{
					UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Tackle.Icon: unknown value '%s'. Use on | off | 1 | 0."), *Token);
					return;
				}
			}
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.Tackle.Icon = %s"), PC->IsTackleIconEnabled() ? TEXT("on") : TEXT("off"));
		}));

	FAutoConsoleCommandWithWorldAndArgs CmdPassAssist(
		TEXT("hurl.Pass.Assist"),
		TEXT("Through-ball assist level: assisted | semi | manual | 0..2"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
			if (!PC)
			{
				return;
			}
			if (Args.IsEmpty())
			{
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Pass.Assist = %s"), PC->GetPassAssistName());
				return;
			}
			const FString Token = Args[0].TrimStartAndEnd();
			if (Token.Equals(TEXT("assisted"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("0")))
			{
				PC->SetPassAssist(EHurlPassAssist::Assisted);
			}
			else if (Token.Equals(TEXT("semi"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("1")))
			{
				PC->SetPassAssist(EHurlPassAssist::Semi);
			}
			else if (Token.Equals(TEXT("manual"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("2")))
			{
				PC->SetPassAssist(EHurlPassAssist::Manual);
			}
			else
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Pass.Assist: unknown level '%s'. Use assisted | semi | manual | 0..2."), *Token);
				return;
			}
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.Pass.Assist -> %s"), PC->GetPassAssistName());
		}));

	FAutoConsoleCommandWithWorldAndArgs CmdBeAPro(
		TEXT("hurl.BeAPro"),
		TEXT("Be a Pro: play one fixed hurler all match. hurl.BeAPro <2-15 | position tag (cf, fb, mf...) | on | off>; no argument prints the setting."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
			auto* Mode = World ? World->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!PC || !Mode)
			{
				return;
			}
			const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
			const HurlingMatch::FOptions& Options = Mode->GetMatchOptions();
			if (!Args.IsEmpty())
			{
				const FString Token = Args[0].TrimStartAndEnd();
				if (Token.Equals(TEXT("off"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("team"), ESearchCase::IgnoreCase)
					|| Token == TEXT("0"))
				{
					Mode->SetBeAPro(*PC, false, Options.ProShirt);
				}
				else if (Token.Equals(TEXT("on"), ESearchCase::IgnoreCase))
				{
					Mode->SetBeAPro(*PC, true, Pro.IsSelectableShirt(Options.ProShirt) ? Options.ProShirt : Pro.DefaultShirtNumber);
				}
				else
				{
					const int32 Shirt = UHurlBeAProTuning::ParseShirtToken(Token);
					if (!Pro.IsSelectableShirt(Shirt))
					{
						UE_LOG(LogHurlingGame, Warning, TEXT("hurl.BeAPro: '%s' is not an outfield position. Use %d-%d, a tag (cf, fb, mf...), on or off."),
							*Token, Pro.MinShirtNumber, Pro.MaxShirtNumber);
						return;
					}
					Mode->SetBeAPro(*PC, true, Shirt);
				}
			}
			const HurlingMatch::FOptions& Now = Mode->GetMatchOptions();
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.BeAPro = %s"), Now.bBeAPro
				? *FString::Printf(TEXT("on, #%d %s"), Now.ProShirt, UHurlBeAProTuning::GetPositionName(Now.ProShirt)) : TEXT("off (team play)"));
		}));
}

AHurlingPracticeController::AHurlingPracticeController()
{
	PlayerCameraManagerClass = AHurlPlayerCameraManager::StaticClass();
	InputRecorder = CreateDefaultSubobject<UHurlInputRecorder>(TEXT("InputRecorder"));
}

void AHurlingPracticeController::BeginPlay()
{
	Super::BeginPlay();
	// Drills and team play open on the saved team-play camera; a Be a Pro match applies its own when it starts.
	ApplySavedCamera(false);
	if (InputRecorder)
	{
		InputRecorder->OnPlaybackStarted.AddUObject(this, &AHurlingPracticeController::HandleTapePlaybackStarted);
		InputRecorder->OnPlaybackFinished.AddUObject(this, &AHurlingPracticeController::HandleTapePlaybackFinished);
	}
	PostActorTickHandle = FWorldDelegates::OnWorldPostActorTick.AddUObject(
		this, &AHurlingPracticeController::HandleWorldPostActorTick);
}

void AHurlingPracticeController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (PostActorTickHandle.IsValid())
	{
		FWorldDelegates::OnWorldPostActorTick.Remove(PostActorTickHandle);
		PostActorTickHandle.Reset();
	}
	if (InputRecorder)
	{
		InputRecorder->OnPlaybackStarted.RemoveAll(this);
		InputRecorder->OnPlaybackFinished.RemoveAll(this);
	}
	Super::EndPlay(EndPlayReason);
}

void AHurlingPracticeController::HandleTapePlaybackStarted(const FString& TapeName)
{
	if (UWorld* World = GetWorld())
	{
		if (UHurlAnimMetricsSubsystem* Metrics = World->GetSubsystem<UHurlAnimMetricsSubsystem>())
		{
			bMetricsSessionOwnedByTape = true;
			LatestStickWorldDir = FVector::ZeroVector;
			Metrics->BeginSession(TapeName, Cast<AHurlingPlayer>(GetPawn()));
		}
	}
}

void AHurlingPracticeController::HandleTapePlaybackFinished(const FString& TapeName)
{
	(void)TapeName;
	if (!bMetricsSessionOwnedByTape)
	{
		return;
	}
	bMetricsSessionOwnedByTape = false;
	if (UWorld* World = GetWorld())
	{
		if (UHurlAnimMetricsSubsystem* Metrics = World->GetSubsystem<UHurlAnimMetricsSubsystem>())
		{
			Metrics->FinishAndExport();
		}
	}
}

void AHurlingPracticeController::HandleWorldPostActorTick(UWorld* InWorld, ELevelTick TickType, float DeltaSeconds)
{
	if (InWorld != GetWorld() || TickType != LEVELTICK_All || IsPaused())
	{
		return;
	}
	UHurlAnimMetricsSubsystem* Metrics = InWorld->GetSubsystem<UHurlAnimMetricsSubsystem>();
	if (!Metrics || (!Metrics->IsSessionActive() && !Metrics->IsMetricsOverlayEnabled()))
	{
		return;
	}
	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Hurler)
	{
		return;
	}
	int32 ActiveHurlers = 0;
	for (TActorIterator<AHurlingPlayer> It(InWorld); It; ++It)
	{
		if (IsValid(*It))
		{
			++ActiveHurlers;
		}
	}
	const float MatchCost = Hurler->GetMotionMatcherState().LastMatchCost;
	Metrics->SampleFrame(Hurler, LatestStickWorldDir, MatchCost, ActiveHurlers, DeltaSeconds);
}

void AHurlingPracticeController::SetupInputComponent()
{
	Super::SetupInputComponent();
	InputComponent->BindAction(TEXT("ResetPractice"), IE_Pressed, this, &AHurlingPracticeController::QueueReset).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("DefendRep"), IE_Pressed, this, &AHurlingPracticeController::QueueDefend).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("ToggleDrill"), IE_Pressed, this, &AHurlingPracticeController::OpenMenu).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("SwitchHurler"), IE_Pressed, this, &AHurlingPracticeController::QueueSwitch);
	InputComponent->BindAction(TEXT("SwitchOrGuard"), IE_Pressed, this, &AHurlingPracticeController::PressSwitchBumper);
	InputComponent->BindAction(TEXT("SwitchOrGuard"), IE_Released, this, &AHurlingPracticeController::ReleaseSwitchBumper);
	InputComponent->BindAction(TEXT("SelectSwitchTarget"), IE_Pressed, this, &AHurlingPracticeController::PressRightStick);
	InputComponent->BindAction(TEXT("SelectSwitchTarget"), IE_Released, this, &AHurlingPracticeController::ReleaseRightStick);
	InputComponent->BindAction(TEXT("NextCameraView"), IE_Pressed, this, &AHurlingPracticeController::NextCameraView).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("PreviousCameraView"), IE_Pressed, this, &AHurlingPracticeController::PreviousCameraView).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("NextSetupRow"), IE_Pressed, this, &AHurlingPracticeController::NextSetupRow).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("Pass"), IE_Pressed, this, &AHurlingPracticeController::ConfirmOrPass).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("Shoot"), IE_Pressed, this, &AHurlingPracticeController::PressShoot).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("Shoot"), IE_Released, this, &AHurlingPracticeController::ReleaseShoot);
	InputComponent->BindAction(TEXT("ThroughBall"), IE_Pressed, this, &AHurlingPracticeController::PressThroughBall).bExecuteWhenPaused = true;
	InputComponent->BindAction(TEXT("ThroughBall"), IE_Released, this, &AHurlingPracticeController::ReleaseThroughBall);
	InputComponent->BindAction(TEXT("Scoop"), IE_Pressed, this, &AHurlingPracticeController::PressStickTackle).bExecuteWhenPaused = true;
}

void AHurlingPracticeController::PressSwitchBumper()
{
	const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	auto* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (Mode && Hurler && Mode->CanSwitchHurler(*Hurler) && !ReceiveChargeAt)
	{
		SwitchPressHurler = Hurler;
		SwitchPressAt = GetWorld()->GetTimeSeconds();
	}
}

void AHurlingPracticeController::ReleaseSwitchBumper()
{
	if (SwitchPressAt && SwitchPressHurler.Get() == GetPawn()
		&& GetWorld()->GetTimeSeconds() - *SwitchPressAt < GuardHoldTime)
	{
		QueueSwitch();
	}
	SwitchPressAt.Reset();
	SwitchPressHurler.Reset();
}

const AHurlingPlayer* AHurlingPracticeController::GetSwitchPreview() const
{
	return SwitchPreview.Get();
}

void AHurlingPracticeController::PressRightStick()
{
	// PT P8b: R3 is ball focus (a hold) in the Pro camera; on every other camera it keeps its tap-to-pick switch role.
	if (CameraView == EHurlingCameraView::BeAPro)
	{
		SetBallFocus(true);
		return;
	}
	ToggleSwitchSelection();
}

void AHurlingPracticeController::ReleaseRightStick()
{
	SetBallFocus(false);
}

void AHurlingPracticeController::SetBallFocus(bool bHeld)
{
	if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(PlayerCameraManager))
	{
		CamMgr->SetBallFocusHeld(bHeld && CameraView == EHurlingCameraView::BeAPro && !IsPaused());
	}
}

bool AHurlingPracticeController::IsBallFocusHeld() const
{
	const auto* CamMgr = Cast<AHurlPlayerCameraManager>(PlayerCameraManager);
	return CamMgr && CamMgr->IsBallFocusHeld();
}

void AHurlingPracticeController::ToggleSwitchSelection()
{
	const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	const auto* Hurler = Cast<AHurlingPlayer>(GetPawn());
	bSelectingSwitchTarget = !bSelectingSwitchTarget && Mode && Mode->IsMatch() && Hurler && Mode->CanSwitchHurler(*Hurler);
	SwitchPreview.Reset();
}

void AHurlingPracticeController::UpdateSwitchSelection()
{
	if (!bSelectingSwitchTarget)
	{
		return;
	}
	const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	const auto* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Mode || !Mode->IsMatch() || !Hurler || !Mode->CanSwitchHurler(*Hurler))
	{
		ClearSwitchSelection();
		return;
	}
	const FVector2D Stick(PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightX), PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightY));
	if (Stick.SizeSquared() >= FMath::Square(SwitchStickDeadZone))
	{
		FVector Eye;
		FRotator Angle;
		GetPlayerViewPoint(Eye, Angle);
		const FVector Up = FRotator(0, Angle.Yaw, 0).Vector();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Up);
		SwitchPreview = Mode->FindSwitchTarget(*Hurler, (Right * Stick.X + Up * Stick.Y).GetSafeNormal2D());
	}
}

void AHurlingPracticeController::ClearSwitchSelection()
{
	bSelectingSwitchTarget = false;
	SwitchPreview.Reset();
	SwitchPressHurler.Reset();
	SwitchPressAt.Reset();
}

void AHurlingPracticeController::SetCameraView(EHurlingCameraView NewView)
{
	constexpr int32 Count = static_cast<int32>(EHurlingCameraView::Count);
	const int32 Clamped = FMath::Clamp(static_cast<int32>(NewView), 0, Count - 1);
	const EHurlingCameraView Previous = CameraView;
	CameraView = static_cast<EHurlingCameraView>(Clamped);
	if (CameraView != Previous)
	{
		// PT P8b: R3's held ball focus and its switch-target pick never carry over to another camera.
		bSelectingSwitchTarget = false;
		SwitchPreview.Reset();
		SetBallFocus(false);
	}
}

void AHurlingPracticeController::SelectCameraView(EHurlingCameraView NewView)
{
	SetCameraView(NewView);
	const auto* State = GetWorld() ? GetWorld()->GetGameState<AHurlingGameState>() : nullptr;
	const bool bBeAPro = State && State->IsBeAPro();
	if (UHurlCameraUserSettings::IsInCycle(CameraView, bBeAPro))
	{
		UHurlCameraUserSettings& Settings = UHurlCameraUserSettings::Get();
		Settings.SetCamera(bBeAPro, CameraView);
		Settings.Save();
	}
}

void AHurlingPracticeController::ApplySavedCamera(bool bBeAPro)
{
	SetCameraView(UHurlCameraUserSettings::Get().GetCamera(bBeAPro));
}

int32 AHurlingPracticeController::GetCameraViewCycleCount() const
{
	const auto* State = GetWorld() ? GetWorld()->GetGameState<AHurlingGameState>() : nullptr;
	return UHurlCameraUserSettings::GetCycle(State && State->IsBeAPro()).Num();
}

void AHurlingPracticeController::CycleCameraView(int32 Direction)
{
	if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>(); Mode && Mode->IsSetup())
	{
		Mode->AdjustMatchOption(SetupRow, Direction);
		return;
	}
	const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
	const bool bBeAPro = State && State->IsBeAPro();
	const auto Cycle = UHurlCameraUserSettings::GetCycle(bBeAPro);
	const int32 Current = Cycle.Find(CameraView);
	// A camera outside the cycle (the Pro camera after leaving Be a Pro) carries on from either end.
	const int32 Next = Current == INDEX_NONE ? (Direction > 0 ? 0 : Cycle.Num() - 1)
		: (Current + Direction % Cycle.Num() + Cycle.Num()) % Cycle.Num();
	// The camera manager cuts straight to the new camera (no blend), and the choice is saved for this mode.
	SelectCameraView(Cycle[Next]);
}

int32 AHurlingPracticeController::GetCameraCloseness(EHurlingCameraView View) const
{
	return UHurlCameraUserSettings::Get().GetPreset(View);
}

int32 AHurlingPracticeController::GetCameraClosenessCount() const
{
	return UHurlCameraUserSettings::PresetCount;
}

void AHurlingPracticeController::SetCameraCloseness(EHurlingCameraView View, int32 Preset)
{
	UHurlCameraUserSettings& Settings = UHurlCameraUserSettings::Get();
	Settings.SetPreset(View, Preset);
	Settings.Save();
}

void AHurlingPracticeController::AdjustCameraCloseness(int32 Direction)
{
	SetCameraCloseness(CameraView, GetCameraCloseness() + Direction);
}

FString AHurlingPracticeController::GetCameraClosenessName(EHurlingCameraView View) const
{
	return UHurlCameraTuning::GetDefault().GetClosenessPreset(View, GetCameraCloseness(View)).Name;
}

void AHurlingPracticeController::SetPassAssist(EHurlPassAssist NewAssist)
{
	constexpr int32 Count = static_cast<int32>(EHurlPassAssist::Count);
	PassAssist = static_cast<EHurlPassAssist>(FMath::Clamp(static_cast<int32>(NewAssist), 0, Count - 1));
}

void AHurlingPracticeController::CyclePassAssist(int32 Direction)
{
	constexpr int32 Count = static_cast<int32>(EHurlPassAssist::Count);
	PassAssist = static_cast<EHurlPassAssist>((static_cast<int32>(PassAssist) + Direction % Count + Count) % Count);
}

const TCHAR* AHurlingPracticeController::GetPassAssistName() const
{
	switch (PassAssist)
	{
	case EHurlPassAssist::Semi:     return TEXT("Semi");
	case EHurlPassAssist::Manual:   return TEXT("Manual");
	case EHurlPassAssist::Assisted:
	default:                        return TEXT("Assisted");
	}
}

bool AHurlingPracticeController::IsTackleIconEnabled() const
{
	return bTackleIcon.Get(UHurlTackleTuning::GetDefault().bShowContextIconByDefault);
}

void AHurlingPracticeController::MoveSetupRow(int32 Direction)
{
	const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
	if (State && State->IsSetup())
	{
		constexpr int32 Count = static_cast<int32>(HurlingMatch::ESetupRow::Count);
		SetupRow = static_cast<HurlingMatch::ESetupRow>((static_cast<int32>(SetupRow) + Direction + Count) % Count);
		return;
	}
	if (IsPaused() || (State && State->IsMatch()))
	{
		AdjustCameraCloseness(Direction);
	}
}

void AHurlingPracticeController::QueueDefend()
{
	const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
	if (State && State->IsSetup())
	{
		MoveSetupRow(-1);
	}
	else if (IsPaused() || (State && State->IsMatch()))
	{
		AdjustCameraCloseness(-1);
	}
	else
	{
		Command = EDrillCommand::Defend;
	}
}

void AHurlingPracticeController::QueueReset()
{
	if (IsPaused() && !SetPause(false))
	{
		return;
	}
	Command = EDrillCommand::Reset;
}

void AHurlingPracticeController::OpenMenu()
{
	if (bSimulationSpectator)
	{
		return;
	}
	const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
	if (State && State->IsMatch() && State->GetRestart() != HurlingMatch::ERestart::FullTime)
	{
		if (!IsPaused())
		{
			ClearReception();
			ClearSwitchSelection();
			SetBallFocus(false);
			if (auto* Hurler = Cast<AHurlingPlayer>(GetPawn()))
			{
				Hurler->CancelShotCharge();
			}
		}
		SetPause(!IsPaused());
	}
	else
	{
		Command = EDrillCommand::Toggle;
	}
}

void AHurlingPracticeController::ConfirmOrPass()
{
	if (bSimulationSpectator)
	{
		return;
	}
	if (IsPaused())
	{
		SetPause(false);
		return;
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>(); Replay && Replay->IsPlayingReplay())
	{
		Replay->SkipReplay();
		return;
	}
	if (const auto* State = GetWorld()->GetGameState<AHurlingGameState>())
	{
		if (State->IsSetup())
		{
			Command = EDrillCommand::StartMatch;
			return;
		}
		if (State->IsMatch() && State->GetRestart() == HurlingMatch::ERestart::FullTime)
		{
			QueueReset();
			return;
		}
	}
	if (auto* Hurler = Cast<AHurlingPlayer>(GetPawn()))
	{
		// Be a Pro: A off the ball calls for a pass (FIFA Pro Clubs); A has no other use without the sliotar.
		if (!Hurler->HasSliotar())
		{
			if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>(); Mode && Mode->IsBeAPro())
			{
				Mode->CallForPass(*Hurler);
				return;
			}
		}
		// LB held through A makes it a lob, so letting LB go must not also switch hurlers.
		if (IsInputKeyDown(EKeys::Gamepad_LeftShoulder) || IsInputKeyDown(EKeys::Q))
		{
			SwitchPressAt.Reset();
			SwitchPressHurler.Reset();
		}
		Hurler->Pass();
	}
}

void AHurlingPracticeController::PressThroughBall()
{
	if (bSimulationSpectator)
	{
		return;
	}
	if (IsPaused())
	{
		const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
		if (State && State->IsMatch() && State->GetRestart() != HurlingMatch::ERestart::FullTime)
		{
			CyclePassAssist(1);
		}
		return;
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>(); Replay && Replay->IsPlayingReplay())
	{
		return;
	}
	if (auto* Hurler = Cast<AHurlingPlayer>(GetPawn()))
	{
		// Off the ball Y never shoulders. With a pass on its way to a teammate it queues a first-time through ball,
		// like B queues a first-time shot; otherwise it does nothing.
		if (!Hurler->HasSliotar())
		{
			const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
			const auto* Ball = Hurler->GetSliotar();
			if (State && (State->IsFirstTouchDrill() || State->IsMatch()) && !State->IsPlayStopped()
				&& Ball && Ball->GetReceiver() && Ball->GetReceiver()->IsHome())
			{
				ClearReception();
				IntendedReceiver = Ball->GetReceiver();
				ReceiveThroughAt = GetWorld()->GetTimeSeconds();
				Hurler->ShowCue(TEXT("First-time through ball queued."));
			}
			return;
		}
		Hurler->PressThroughBall();
	}
}

void AHurlingPracticeController::ReleaseThroughBall()
{
	if (ReceiveThroughAt.IsSet())
	{
		ReceiveThroughReleasedAt = GetWorld()->GetTimeSeconds();
		return;
	}
	if (auto* Hurler = Cast<AHurlingPlayer>(GetPawn()))
	{
		Hurler->ReleaseThroughBall();
	}
}

void AHurlingPracticeController::PressStickTackle()
{
	if (bSimulationSpectator)
	{
		return;
	}
	if (IsPaused())
	{
		const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
		if (State && State->IsMatch() && State->GetRestart() != HurlingMatch::ERestart::FullTime)
		{
			SetTackleIconEnabled(!IsTackleIconEnabled());
		}
		return;
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>(); Replay && Replay->IsPlayingReplay())
	{
		return;
	}
	if (auto* Hurler = Cast<AHurlingPlayer>(GetPawn()))
	{
		Hurler->Scoop();
	}
}

const TCHAR* AHurlingPracticeController::GetCameraViewName() const
{
	return GetCameraViewName(CameraView);
}

const TCHAR* AHurlingPracticeController::GetCameraViewName(EHurlingCameraView View)
{
	switch (View)
	{
	case EHurlingCameraView::Broadcast: return TEXT("Broadcast");
	case EHurlingCameraView::EndToEnd:  return TEXT("End-to-End");
	case EHurlingCameraView::BeAPro:    return TEXT("Pro");
	case EHurlingCameraView::ProAngled:
	default:                            return TEXT("Pro Angled");
	}
}

FVector AHurlingPracticeController::ScreenToField(const FVector2D& Input, double AttackEnd) const
{
	FVector Up = CameraView == EHurlingCameraView::EndToEnd
		? FVector(AttackEnd, 0, 0) : HurlingPractice::ScreenUp;
	if (CameraView == EHurlingCameraView::BeAPro)
	{
		// The follow cam turns with the play, so the stick is relative to where it looks (up = away from the camera),
		// read against the yaw latched when it was pushed so a camera swing does not bend the run. A released stick reads the
		// camera as it is (PT P8a: also straight after a cut, before the next tick re-latches).
		const FVector Look = bProStickFrameValid && bProStickHeld ? FRotator(0.0, ProStickYawDeg, 0.0).Vector()
			: PlayerCameraManager ? PlayerCameraManager->GetCameraCacheView().Rotation.Vector().GetSafeNormal2D()
			: FVector::ZeroVector;
		Up = Look.IsNearlyZero() ? FVector(AttackEnd, 0, 0) : Look;
	}
	return FVector::CrossProduct(FVector::UpVector, Up) * Input.X + Up * Input.Y;
}

void AHurlingPracticeController::UpdateProStickFrame(const FVector2D& Stick, float DeltaTime)
{
	if (CameraView != EHurlingCameraView::BeAPro || !PlayerCameraManager)
	{
		bProStickFrameValid = false;
		bProStickHeld = false;
		return;
	}
	const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
	const double CamYaw = FRotator::NormalizeAxis(PlayerCameraManager->GetCameraCacheView().Rotation.Yaw);
	const double Dt = FMath::Max(static_cast<double>(DeltaTime), UE_KINDA_SMALL_NUMBER);
	const auto Ease = [Dt](double HalfLifeSec) { return 1.0 - FMath::Exp(-UE_LN2 * Dt / FMath::Max(HalfLifeSec, UE_KINDA_SMALL_NUMBER)); };
	if (!bProStickFrameValid)
	{
		ProStickYawDeg = CamYaw;
		ProStickPrevCamYawDeg = CamYaw;
		ProStickCamYawRateDegS = 0.0;
		ProStickSettledSec = 0.0;
		bProStickFrameValid = true;
	}
	const double RawRate = FMath::Abs(FMath::FindDeltaAngleDegrees(ProStickPrevCamYawDeg, CamYaw)) / Dt;
	ProStickCamYawRateDegS = FMath::Lerp(ProStickCamYawRateDegS, RawRate, Ease(static_cast<double>(Pro.StickYawRateHalfLifeSec)));
	ProStickPrevCamYawDeg = CamYaw;
	ProStickSettledSec = ProStickCamYawRateDegS < static_cast<double>(Pro.StickSettledYawRateDegS) ? ProStickSettledSec + Dt : 0.0;
	if (Stick.Size() < static_cast<double>(Pro.StickLatchDeadzone))
	{
		// Released: the next push reads the camera as it is.
		ProStickYawDeg = CamYaw;
		bProStickHeld = false;
		return;
	}
	if (!bProStickHeld)
	{
		ProStickYawDeg = CamYaw;
		bProStickHeld = true;
		return;
	}
	if (ProStickSettledSec >= static_cast<double>(Pro.StickSettleHoldSec))
	{
		// The swing is over: ease the held stick onto the camera's new heading.
		ProStickYawDeg = FRotator::NormalizeAxis(ProStickYawDeg
			+ FMath::FindDeltaAngleDegrees(ProStickYawDeg, CamYaw) * Ease(static_cast<double>(Pro.StickReLatchHalfLifeSec)));
	}
}

void AHurlingPracticeController::ClearReception()
{
	IntendedReceiver.Reset();
	ReceiveChargeAt.Reset();
	ReceiveReleasedAt.Reset();
	ReceiveThroughAt.Reset();
	ReceiveThroughReleasedAt.Reset();
}

void AHurlingPracticeController::PressShoot()
{
	ClearReception();
	ClearSwitchSelection();
	const auto* State = GetWorld()->GetGameState<AHurlingGameState>();
	if (State && State->IsMatch() && (IsPaused() || State->GetRestart() == HurlingMatch::ERestart::FullTime))
	{
		if (!IsPaused() || SetPause(false))
		{
			Command = EDrillCommand::TeamSetup;
		}
		return;
	}
	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Hurler)
	{
		return;
	}
	const auto* Ball = Hurler->GetSliotar();
	if (State && (State->IsFirstTouchDrill() || State->IsMatch()) && !State->IsPlayStopped()
		&& Ball && Ball->GetReceiver() && Ball->GetReceiver()->IsHome())
	{
		IntendedReceiver = Ball->GetReceiver();
		ReceiveChargeAt = GetWorld()->GetTimeSeconds();
		Hurler->ShowCue(TEXT("Shot queued for the runner."));
		return;
	}
	if (!Hurler->HasSliotar())
	{
		// Phase 6: off the ball B is the shoulder (B with the sliotar stays the shot).
		Hurler->PressShoulder();
		return;
	}
	Hurler->BeginShot();
}

void AHurlingPracticeController::ReleaseShoot()
{
	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Hurler)
	{
		return;
	}
	if (ReceiveChargeAt.IsSet())
	{
		ReceiveReleasedAt = GetWorld()->GetTimeSeconds();
		bReceiveGoal = Hurler->IsGoalModifierHeld();
		ReceiveLoft = PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightY);
		const double Right = PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftX)
			+ int32(IsInputKeyDown(EKeys::D)) - int32(IsInputKeyDown(EKeys::A));
		const double Up = PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftY)
			+ int32(IsInputKeyDown(EKeys::W)) - int32(IsInputKeyDown(EKeys::S));
		ReceiveAim = ScreenToField(FVector2D(Right, Up), Hurler->AttackEnd()).GetSafeNormal(FMath::Square(.18));
		return;
	}
	Hurler->SetStrikeLoftInput(PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightY));
	Hurler->EndShot();
}

void AHurlingPracticeController::CompleteReception(AHurlingPlayer& Receiver)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (GetPawn() == &Receiver && IntendedReceiver.Get() == &Receiver && ReceiveChargeAt.IsSet())
	{
		if (!ReceiveReleasedAt.IsSet())
		{
			Receiver.ResumeShotCharge(*ReceiveChargeAt);
		}
		else if (Now - *ReceiveReleasedAt <= .40)
		{
			const float Power = UHurlStrikeTuning::GetDefault().ChargeFromHeldSeconds(*ReceiveReleasedAt - *ReceiveChargeAt);
			Receiver.QueueReceivedShot(Power, bReceiveGoal, ReceiveAim, ReceiveLoft);
		}
	}
	else if (GetPawn() == &Receiver && IntendedReceiver.Get() == &Receiver && ReceiveThroughAt.IsSet())
	{
		// The first-time through ball: Y still held keeps charging; released just before the catch, it is played now.
		if (!ReceiveThroughReleasedAt.IsSet())
		{
			Receiver.ResumeThroughCharge(*ReceiveThroughAt);
		}
		else if (Now - *ReceiveThroughReleasedAt <= UHurlPassingTuning::GetDefault().FirstTimeThroughWindowSec)
		{
			Receiver.QueueReceivedThroughBall(*ReceiveThroughReleasedAt - *ReceiveThroughAt);
		}
	}
	ClearReception();
}

AHurlingPlayer* AHurlingPracticeController::GetCameraHurler() const
{
	return bSimulationSpectator ? SpectatedHurler.Get() : Cast<AHurlingPlayer>(GetPawn());
}

void AHurlingPracticeController::SetSimulationSpectator(bool bEnabled)
{
	if (bSimulationSpectator == bEnabled)
	{
		return;
	}
	AHurlingPlayer* Current = GetCameraHurler();
	bSimulationSpectator = bEnabled;
	ClearReception();
	ClearSwitchSelection();
	Command = EDrillCommand::None;
	if (bEnabled)
	{
		bAutoManageActiveCameraTarget = false;
		UnPossess();
		ChangeState(NAME_Inactive);
	}
	else
	{
		bAutoManageActiveCameraTarget = true;
		SpectatedHurler.Reset();
	}
	if (Current)
	{
		SelectHurler(*Current, false);
	}
}

void AHurlingPracticeController::SelectHurler(AHurlingPlayer& Hurler, bool bBlend)
{
	if (bSimulationSpectator)
	{
		SpectatedHurler = &Hurler;
		AActor* PrevView = GetViewTarget();
		if (PrevView != &Hurler)
		{
			// Never use PendingViewTarget cubic blends (which either double-tick UpdateViewTarget
			// or fly unboundedly across 50 m in-play). Hurler-to-hurler transitions spring-blend
			// inside AHurlPlayerCameraManager; external-cam returns cut cleanly and re-seed.
			SetViewTarget(&Hurler);
		}
		return;
	}
	if (GetPawn() == &Hurler)
	{
		NoteControlledHurler(Hurler);
		if (!bBlend)
		{
			SetViewTarget(&Hurler);
		}
		return;
	}

	AActor* PreviousView = GetViewTarget();
	UCharacterMovementComponent* Movement = Hurler.GetCharacterMovement();
	const FVector IncomingVelocity = Movement->Velocity;
	TGuardValue<bool> ManageCamera(bAutoManageActiveCameraTarget, false);
	Possess(&Hurler);
	if (GetPawn() != &Hurler)
	{
		return;
	}
	ClearSwitchSelection();
	// Pawn::Restart stops movement during possession; a receiver should keep their stride.
	Movement->Velocity = IncomingVelocity;
	Movement->UpdateComponentVelocity();
	// Hurler-to-hurler transitions spring-blend smoothly inside AHurlPlayerCameraManager;
	// returning from an external dead-ball/replay camera cuts cleanly back to the live match rig.
	(void)bBlend;
	(void)PreviousView;
	SetViewTarget(&Hurler);
}

void AHurlingPracticeController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	if (const AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(InPawn))
	{
		NoteControlledHurler(*Hurler);
	}
}

void AHurlingPracticeController::OnUnPossess()
{
	Super::OnUnPossess();
	// Nobody is controlled until the next possession (the simulation spectator never possesses).
	if (AHurlingPlayerState* Human = GetPlayerState<AHurlingPlayerState>())
	{
		Human->SetControlledShirt(INDEX_NONE);
	}
}

void AHurlingPracticeController::NoteControlledHurler(const AHurlingPlayer& Hurler)
{
	if (AHurlingPlayerState* Human = GetPlayerState<AHurlingPlayerState>())
	{
		Human->SetControlledShirt(Hurler.GetShirtNumber());
	}
}

void AHurlingPracticeController::PostProcessInput(float DeltaTime, bool bGamePaused)
{
	Super::PostProcessInput(DeltaTime, bGamePaused);
	if (bGamePaused || !PlayerInput || bSimulationSpectator)
	{
		return;
	}

	UpdateSwitchSelection();
	if (Command != EDrillCommand::None)
	{
		const EDrillCommand Pending = Command;
		Command = EDrillCommand::None;
		AHurlingPlayer* Preferred = SwitchPreview.Get();
		ClearSwitchSelection();
		if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
		{
			switch (Pending)
			{
			case EDrillCommand::Reset: Mode->ResetDrill(*this, false); break;
			case EDrillCommand::Defend: Mode->ResetDrill(*this, true); break;
			case EDrillCommand::Toggle: Mode->CycleDrill(*this); break;
			case EDrillCommand::Switch: Mode->SwitchSupport(*this, Preferred); break;
			case EDrillCommand::StartMatch: Mode->StartSelectedMatch(*this); break;
			case EDrillCommand::TeamSetup: Mode->SetDrill(*this, EPracticeDrill::Setup); break;
			default: break;
			}
		}
		return;
	}

	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Hurler)
	{
		return;
	}
	if ((ReceiveChargeAt.IsSet() || ReceiveThroughAt.IsSet()) && (!Hurler->GetSliotar()
		|| Hurler->GetSliotar()->GetReceiver() != IntendedReceiver.Get()))
	{
		ClearReception();
	}
	if (InputRecorder)
	{
		InputRecorder->TickFromController(DeltaTime, PlayerInput);
	}

	// Read both raw axes together so Unreal's per-axis dead zones don't snap diagonals.
	FVector2D Stick(PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftX), PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftY));
	float Sprint = PlayerInput->IsPressed(EKeys::LeftShift) ? 1.f : PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightTriggerAxis);
	bool bGuard = PlayerInput->IsPressed(EKeys::Q) || (PlayerInput->IsPressed(EKeys::Gamepad_LeftShoulder)
		&& (!SwitchPressAt || GetWorld()->GetTimeSeconds() - *SwitchPressAt >= GuardHoldTime));
	bool bSolo = PlayerInput->IsPressed(EKeys::Gamepad_RightShoulder) || PlayerInput->IsPressed(EKeys::SpaceBar);
	FVector2D RightStickOverride = FVector2D::ZeroVector;
	float LoftStick = PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightY);
	if (InputRecorder && InputRecorder->ConsumePlaybackDriveOverride(Stick, Sprint, bGuard, bSolo, RightStickOverride))
	{
		LoftStick = static_cast<float>(RightStickOverride.Y);
	}
	UpdateProStickFrame(Stick, DeltaTime);
	// While a strike charges, the right stick's vertical sets its loft (the ball carrier cannot switch hurlers).
	Hurler->SetStrikeLoftInput(LoftStick);
	// Hold LT: the jockey (DefendHook) stance off the ball.
	Hurler->SetJockeyInput(PlayerInput->IsPressed(EKeys::LeftControl)
		|| PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftTriggerAxis) >= UHurlTackleTuning::GetDefault().JockeyTriggerThreshold);
	const FVector StickWorld = ScreenToField(Stick, Hurler->AttackEnd());
	LatestStickWorldDir = Stick.SizeSquared() >= FMath::Square(0.18) ? StickWorld.GetSafeNormal2D() : FVector::ZeroVector;
	Hurler->ApplyDriveInput(Stick, Sprint, bGuard, DeltaTime, bSolo);
}
