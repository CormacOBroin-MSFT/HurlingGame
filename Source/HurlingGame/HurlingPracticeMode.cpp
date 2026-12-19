#include "HurlingPracticeMode.h"

#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerStart.h"
#include "HurlDrillDirector.h"
#include "HurlHandlingTuning.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingGame.h"
#include "HurlingHUD.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPortraitRig.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSidelineCast.h"
#include "HurlingSliotar.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfShellActor.h"
#include "HurlingVisuals.h"
#include "HurlMatchDirector.h"
#include "HurlPlayResolver.h"
#include "HurlProDirector.h"
#include "HurlTeamBrain.h"
#include "HurlPlayerCameraManager.h"
#include "HurlPlaytestSim.h"
#include "Kismet/GameplayStatics.h"
#include "MatchCameraDirector.h"
#include "Sound/SoundBase.h"

namespace
{
	using namespace HurlingPractice;
}

AHurlingPracticeMode::AHurlingPracticeMode()
{
	PrimaryActorTick.bCanEverTick = true;
	DefaultPawnClass = AHurlingPlayer::StaticClass();
	PlayerControllerClass = AHurlingPracticeController::StaticClass();
	HUDClass = AHurlingHUD::StaticClass();
	GameStateClass = AHurlingGameState::StaticClass();
	PlayerStateClass = AHurlingPlayerState::StaticClass();
	WhistleSound = HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_Whistle"));
	DrillDirector = CreateDefaultSubobject<UHurlDrillDirector>(TEXT("DrillDirector"));
	MatchDirector = CreateDefaultSubobject<UHurlMatchDirector>(TEXT("MatchDirector"));
	ProDirector = CreateDefaultSubobject<UHurlProDirector>(TEXT("ProDirector"));
	PlayResolver = CreateDefaultSubobject<UHurlPlayResolver>(TEXT("PlayResolver"));
	HomeBrain = CreateDefaultSubobject<UHurlTeamBrain>(TEXT("HomeTeamBrain"));
	HomeBrain->SetSide(true);
	AwayBrain = CreateDefaultSubobject<UHurlTeamBrain>(TEXT("AwayTeamBrain"));
	AwayBrain->SetSide(false);
}

void AHurlingPracticeMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);
	PendingLaunch = FHurlLaunchOptions::Parse(MapName, Options);
	const bool bIsTestPitch = PendingLaunch.bTestPitch;
	MatchAIRng.Initialize(MatchSeedValue);

	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Pitch = GetWorld()->SpawnActor<AHurlingPitch>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
	PortraitRig = GetWorld()->SpawnActor<AHurlingPortraitRig>(AHurlingPortraitRig::DefaultStudioLocation(), FRotator::ZeroRotator, Spawn);
	const FVector Mark = HurlingPractice::StartTransform().GetLocation();
	const APlayerStart* PlayerStart = GetWorld()->SpawnActor<APlayerStart>(Mark, FRotator::ZeroRotator, Spawn);
	Sliotar = GetWorld()->SpawnActor<AHurlingSliotar>(Mark, FRotator::ZeroRotator, Spawn);
	if (!Pitch || !PlayerStart || !Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Failed to spawn the practice stadium, starting mark, or sliotar."));
	}
	if (Pitch)
	{
		Pitch->ShowPracticeMarkers(!IsMatch() && !IsSetup() && !bIsTestPitch, !IsContactDrill() && !bIsTestPitch);
		if (Pitch->GetSidelineCast() && Sliotar)
		{
			Pitch->GetSidelineCast()->SetTrackedBall(Sliotar);
		}
	}
}

void AHurlingPracticeMode::InitGameState()
{
	Super::InitGameState();
	MatchState = Cast<AHurlingGameState>(GameState);
	if (!MatchState)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("The practice mode needs AHurlingGameState as its game state class."));
		return;
	}
	if (!bLaunchPushed)
	{
		bLaunchPushed = true;
		MatchState->Drill = PendingLaunch.Drill;
		MatchState->MatchOptions = PendingLaunch.Options;
		MatchState->MatchHalfLength = PendingLaunch.HalfLength;
		MatchState->Sliotar = Sliotar;
		MatchState->Pitch = Pitch;
		MatchState->PortraitRig = PortraitRig;
		MatchState->SyncPhase();
	}
	for (UHurlModeService* Part : {static_cast<UHurlModeService*>(DrillDirector), static_cast<UHurlModeService*>(MatchDirector),
		static_cast<UHurlModeService*>(ProDirector), static_cast<UHurlModeService*>(PlayResolver)})
	{
		Part->Bind(*MatchState);
	}
	HomeBrain->Bind(*MatchState);
	AwayBrain->Bind(*MatchState);
}

UHurlTeamBrain* AHurlingPracticeMode::GetTeamBrain(bool bHome) const
{
	return bHome ? HomeBrain.Get() : AwayBrain.Get();
}

UHurlModeDirector* AHurlingPracticeMode::GetActiveDirector() const
{
	if (IsSetup())
	{
		return nullptr;
	}
	if (IsMatch())
	{
		return MatchDirector.Get();
	}
	return DrillDirector.Get();
}

void AHurlingPracticeMode::RestartPlayer(AController* NewPlayer)
{
	RestartPlayerAtTransform(NewPlayer, HurlingPractice::StartTransform());
	if (auto* PlayerController = Cast<AHurlingPracticeController>(NewPlayer))
	{
		Captain = Cast<AHurlingPlayer>(PlayerController->GetPawn());
		if (Captain && Sliotar)
		{
			SetDrill(*PlayerController, GetActivity());
		}
	}
}

AHurlingPlayer* AHurlingPracticeMode::SpawnHurler(const FTransform& Transform, EHurlerRole InRole, int32 ShirtNumber)
{
	AHurlingPlayer* Hurler = GetWorld()->SpawnActorDeferred<AHurlingPlayer>(DefaultPawnClass, Transform, nullptr,
		nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (Hurler)
	{
		Hurler->SetDrillRole(InRole, ShirtNumber);
		Hurler->FinishSpawning(Transform);
	}
	return Hurler;
}

void AHurlingPracticeMode::CycleDrill(AHurlingPracticeController& Controller)
{
	const EPracticeDrill Drill = GetActivity();
	SetDrill(Controller, Drill == EPracticeDrill::FirstTouch ? EPracticeDrill::Contact
		: Drill == EPracticeDrill::Contact ? EPracticeDrill::Solo
		: Drill == EPracticeDrill::Setup ? EPracticeDrill::FirstTouch : EPracticeDrill::Setup);
}

void AHurlingPracticeMode::SetDrill(AHurlingPracticeController& Controller, EPracticeDrill NewDrill)
{
	if (!Captain || !Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Cannot change Ashfield drills without the captain and sliotar."));
		return;
	}
	// One settled transition: the new activity and, for a match, its throw-in stoppage are published together.
	FHurlPhaseBatch Transition(MatchState);
	if (MatchState->Drill != NewDrill && (IsMatch() || NewDrill == EPracticeDrill::Match))
	{
		Controller.SelectHurler(*Captain, false);
		DestroyOtherPlayers();
	}
	MatchState->SetActivity(NewDrill);
	MatchState->Contest = {};
	Sliotar->ClearHistory();
	if (!IsMatch())
	{
		Captain->SetMatchClub(INDEX_NONE);
	}
	if (IsSetup())
	{
		MatchState->RepResult = nullptr;
		Controller.SelectHurler(*Captain, false);
		Controller.ClearReception();
		DestroyOtherPlayers();
		if (!Captain->ResetAt(HurlingPractice::StartTransform()))
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("Could not place the captain for match setup."));
		}
		Sliotar->GiveTo(*Captain);
		if (Pitch)
		{
			Pitch->ShowPracticeMarkers(false, false);
		}
		return;
	}
	if (IsMatch())
	{
		if (MatchDirector->SpawnMatchPlayers())
		{
			MatchDirector->ResetMatch(Controller);
			if (Pitch)
			{
				Pitch->ShowPracticeMarkers(false, false);
			}
			return;
		}
		MatchState->SetActivity(EPracticeDrill::Solo);
	}
	if (IsContactDrill() && !DrillDirector->SpawnDrillPlayers())
	{
		MatchState->SetActivity(EPracticeDrill::Solo);
	}
	if (!IsContactDrill())
	{
		Controller.SelectHurler(*Captain, false);
		DestroyOtherPlayers();
	}
	ResetDrill(Controller, false);
	if (Pitch)
	{
		const bool bTestPitch = GetWorld() && GetWorld()->GetMapName().Contains(TEXT("TestPitch"));
		Pitch->ShowPracticeMarkers(!bTestPitch, !IsContactDrill() && !bTestPitch);
	}
	if (MatchState->Drill != NewDrill)
	{
		NotifyPlayer(NewDrill == EPracticeDrill::Match ? TEXT("Match unavailable. Solo practice is active.")
			: TEXT("Defence drill unavailable. Solo practice is active."));
	}
}

void AHurlingPracticeMode::ResetDrill(AHurlingPracticeController& Controller, bool bDefending)
{
	using namespace HurlingPractice;
	if (!Captain || !Sliotar || IsSetup())
	{
		return;
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
	{
		Replay->CancelPendingScoreReplay();
	}
	if (IsMatch())
	{
		if (!bDefending)
		{
			MatchDirector->ResetMatch(Controller);
		}
		return;
	}
	DrillDirector->ResetRep(Controller, bDefending);
}

bool AHurlingPracticeMode::IsClearanceComing() const
{
	return DrillDirector->IsClearanceComing();
}

AHurlingPlayer* AHurlingPracticeMode::GetTeammate(const AHurlingPlayer& Player) const
{
	return DrillDirector->GetTeammate(Player);
}

const TArray<TObjectPtr<AHurlingPlayer>>& AHurlingPracticeMode::GetDefenders() const
{
	return DrillDirector->GetDefenders();
}

AHurlingPlayer* AHurlingPracticeMode::GetKeeper() const { return DrillDirector->GetKeeper(); }

void AHurlingPracticeMode::OnScore(bool bGoal, double ScoringEnd)
{
	PlayResolver->OnScore(bGoal, ScoringEnd);
}

AHurlingPlayer* AHurlingPracticeMode::FindBestAIPassTarget(const AHurlingPlayer& Passer, double& OutScore, const FVector& PreferredDir) const
{
	return PlayResolver->FindBestAIPassTarget(Passer, OutScore, PreferredDir);
}

AHurlingPlayer* AHurlingPracticeMode::FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const
{
	return PlayResolver->FindReceiver(Passer, Direction);
}

void AHurlingPracticeMode::LinkPass(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, bool bHandPass)
{
	PlayResolver->LinkPass(Passer, Runner, Direction, bHandPass);
}

AHurlingPlayer* AHurlingPracticeMode::FindThroughBallReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const
{
	return PlayResolver->FindThroughBallReceiver(Passer, Direction);
}

void AHurlingPracticeMode::BeginPassRun(const AHurlingPlayer& Passer, AHurlingPlayer* Runner)
{
	PlayResolver->BeginPassRun(Passer, Runner);
}

void AHurlingPracticeMode::LaunchThroughBall(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, float Power,
	EHurlPassAssist Assist)
{
	PlayResolver->LaunchThroughBall(Passer, Runner, Direction, Power, Assist);
}

void AHurlingPracticeMode::LaunchLob(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction)
{
	PlayResolver->LaunchLob(Passer, Runner, Direction);
}

FHurlPassErrorSample AHurlingPracticeMode::SampleMatchStrikeError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
	double DistanceCm, bool bHandPass, bool bOffSolo, bool bAllowMishit)
{
	return PlayResolver->SampleMatchStrikeError(Striker, PlanarDirection, DistanceCm, bHandPass, bOffSolo, bAllowMishit);
}

FHurlPassErrorSample AHurlingPracticeMode::SampleMatchPassError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
	double DistanceCm, EHurlPassKind Kind, bool bOffSolo)
{
	return PlayResolver->SampleMatchPassError(Striker, PlanarDirection, DistanceCm, Kind, bOffSolo);
}

FHurlStrikeErrorSample AHurlingPracticeMode::SampleMatchShotError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
	double DistanceCm, EHurlStrikeKind Kind, float Charge, bool bOffSolo)
{
	return PlayResolver->SampleMatchShotError(Striker, PlanarDirection, DistanceCm, Kind, Charge, bOffSolo);
}

AHurlingPlayer* AHurlingPracticeMode::GetDefendingKeeper(const AHurlingPlayer& Shooter) const
{
	return PlayResolver->GetDefendingKeeper(Shooter);
}

void AHurlingPracticeMode::BeginShotKeeperRead(const AHurlingPlayer& Shooter)
{
	PlayResolver->BeginShotKeeperRead(Shooter);
}

bool AHurlingPracticeMode::CanSwitchHurler(const AHurlingPlayer& Current) const
{
	return PlayResolver->CanSwitchHurler(Current);
}

AHurlingPlayer* AHurlingPracticeMode::FindSwitchTarget(const AHurlingPlayer& Current, const FVector& Aim) const
{
	return PlayResolver->FindSwitchTarget(Current, Aim);
}

void AHurlingPracticeMode::OnCollection(AHurlingPlayer& Collector, EHurlReceptionKind ReceptionKind,
	bool bArrivedInAir, float ArrivalHeightCm)
{
	PlayResolver->OnCollection(Collector, ReceptionKind, bArrivedInAir, ArrivalHeightCm);
}

void AHurlingPracticeMode::ResolveContact(AHurlingPlayer& Initiator, HurlingPractice::EContact Action, const FVector& Approach)
{
	PlayResolver->ResolveContact(Initiator, Action, Approach);
}

double AHurlingPracticeMode::GetNearestOpponentDistanceCm(const AHurlingPlayer& Player, const FVector& From) const
{
	return PlayResolver->GetNearestOpponentDistanceCm(Player, From);
}

EHurlTackleBallState AHurlingPracticeMode::GetBallTackleState() const
{
	return PlayResolver->GetBallTackleState();
}

bool AHurlingPracticeMode::ContestFlight(const FVector& Previous, const FVector& Current)
{
	return PlayResolver->ContestFlight(Previous, Current);
}

float AHurlingPracticeMode::GetStrikeSkillFactor() const
{
	return UHurlAITuning::GetDefault().GetPreset(MatchState->MatchOptions.Difficulty).SkillFactor;
}

FVector AHurlingPracticeMode::GetBallWindAcceleration() const
{
	return HurlingPractice::WindAccelerationAt(GetBallWindTime());
}

void AHurlingPracticeMode::SwitchSupport(AHurlingPracticeController& Controller, AHurlingPlayer* Preferred)
{
	if (const auto* Controlled = Cast<AHurlingPlayer>(Controller.GetPawn()); Controlled && CanSwitchHurler(*Controlled))
	{
		AHurlingPlayer* Next = IsMatch() && IsValid(Preferred) && Preferred != Controlled && MatchState->HomeTeam.Contains(Preferred)
			? Preferred : FindSwitchTarget(*Controlled);
		if (Next)
		{
			Controller.SelectHurler(*Next, true);
		}
	}
}

void AHurlingPracticeMode::DestroyOtherPlayers()
{
	for (const auto* Squad : {&MatchState->HomeTeam, &MatchState->AwayTeam, &DrillDirector->Defenders})
	{
		for (AHurlingPlayer* Player : *Squad)
		{
			if (IsValid(Player) && Player != Captain)
			{
				Player->Destroy();
			}
		}
	}
	for (AHurlingPlayer* Player : {DrillDirector->Teammate.Get(), DrillDirector->Keeper.Get()})
	{
		if (IsValid(Player))
		{
			Player->Destroy();
		}
	}
	MatchState->HomeTeam.Reset();
	MatchState->AwayTeam.Reset();
	DrillDirector->Defenders.Reset();
	DrillDirector->Teammate = DrillDirector->Keeper = nullptr;
}

void AHurlingPracticeMode::RecordMatchShot(const AHurlingPlayer& Player)
{
	MatchDirector->RecordMatchShot(Player);
}

bool AHurlingPracticeMode::StartSimMatch(float SimHalfSeconds, const FVector2D& ThrowInOffset, int32 Seed)
{
	return MatchDirector->StartSimMatch(SimHalfSeconds, ThrowInOffset, Seed);
}

void AHurlingPracticeMode::StopSimMatch()
{
	MatchDirector->StopSimMatch();
}

void AHurlingPracticeMode::ReleaseMatchSetPiece(AHurlingPlayer& Player, const FVector& Origin)
{
	MatchDirector->ReleaseMatchSetPiece(Player, Origin);
}

bool AHurlingPracticeMode::CanCollectMatchBall(const AHurlingPlayer& Player) const
{
	return MatchDirector->CanCollectMatchBall(Player);
}

void AHurlingPracticeMode::ObserveMatchBall(const FVector& Previous, const FVector& Current)
{
	MatchDirector->ObserveMatchBall(Previous, Current);
}

void AHurlingPracticeMode::AdjustMatchOption(HurlingMatch::ESetupRow Row, int32 Direction)
{
	if (IsSetup() && (Direction == 1 || Direction == -1))
	{
		MatchState->MatchOptions.Adjust(Row, Direction);
	}
}

void AHurlingPracticeMode::StartSelectedMatch(AHurlingPracticeController& Controller)
{
	if (IsSetup())
	{
		MatchState->MatchHalfLength = HurlingMatch::HalfLengths[MatchState->MatchOptions.HalfLength];
		SetDrill(Controller, EPracticeDrill::Match);
	}
}

AHurlingPlayer* AHurlingPracticeMode::GetProHurler() const
{
	return ProDirector->GetProHurler();
}

bool AHurlingPracticeMode::CallForPass(AHurlingPlayer& Caller)
{
	return ProDirector->CallForPass(Caller);
}

bool AHurlingPracticeMode::IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const
{
	return ProDirector->IsHearingProCall(Passer, Candidate);
}

void AHurlingPracticeMode::NoteProCallDecision(const AHurlingPlayer& Carrier, const AHurlingPlayer* PassedTo)
{
	ProDirector->NoteProCallDecision(Carrier, PassedTo);
}

float AHurlingPracticeMode::GetProRating() const
{
	return ProDirector->GetProRating();
}

void AHurlingPracticeMode::SetBeAPro(AHurlingPracticeController& Controller, bool bEnable, int32 ShirtNumber)
{
	const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
	MatchState->MatchOptions.bBeAPro = bEnable;
	if (Pro.IsSelectableShirt(ShirtNumber))
	{
		MatchState->MatchOptions.ProShirt = ShirtNumber;
	}
	if (IsSetup())
	{
		return;
	}
	if (IsMatch())
	{
		MatchDirector->ResetMatch(Controller);
	}
	else
	{
		SetDrill(Controller, EPracticeDrill::Match);
	}
}

FVector AHurlingPracticeMode::GetRoleSpot(bool bHome, int32 Index) const
{
	return MatchDirector->GetRoleSpot(bHome, Index);
}

const AHurlingPracticeMode::FProCall& AHurlingPracticeMode::GetProCall() const
{
	return ProDirector->Ledger().Call;
}

const AHurlingPracticeMode::FProIndicator& AHurlingPracticeMode::GetProIndicator() const
{
	return ProDirector->Ledger().Indicator;
}

const FHurlProStats& AHurlingPracticeMode::GetProStats() const
{
	return ProDirector->Ledger().Stats;
}

void AHurlingPracticeMode::NotifyPlayer(const TCHAR* Cue) const
{
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (AHurlingPlayer* Player = Controller ? Cast<AHurlingPlayer>(Controller->GetPawn()) : nullptr)
	{
		Player->ShowCue(Cue);
	}
}

void AHurlingPracticeMode::TakePendingMatchRestartForTest(AHurlingPracticeController& Controller)
{
	if (IsMatch() && MatchState->GetRestart() != HurlingMatch::ERestart::None)
	{
		MatchDirector->TakeMatchRestart(Controller);
	}
}

void AHurlingPracticeMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	MatchState->ScoreBannerRemaining = FMath::Max(0.f, MatchState->ScoreBannerRemaining - DeltaSeconds);
	if (IsMatch())
	{
		MatchDirector->TickActivity(DeltaSeconds);
		return;
	}
	DrillDirector->TickActivity(DeltaSeconds);
}
