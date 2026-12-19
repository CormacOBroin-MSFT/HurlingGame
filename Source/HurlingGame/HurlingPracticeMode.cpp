#include "HurlingPracticeMode.h"

#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerStart.h"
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
#include "HurlPlayerCameraManager.h"
#include "HurlPlaytestSim.h"
#include "Kismet/GameplayStatics.h"
#include "MatchCameraDirector.h"
#include "Sound/SoundBase.h"

namespace
{
	using namespace HurlingPractice;
	constexpr float ClearanceWarning = 1.15f;
	constexpr float ClearanceStart = 1.65f;
	constexpr double KeeperMaxWidth = GoalHalfWidth - 80;
	const FVector2D DefenderMarks[] = {{StartX + 1360, -180}, {StartX + 1530, -1140}, {StartX + 1590, 1080}};
	constexpr double FirstTouchX = GoalLine - 4500.0;
	constexpr float RepDuration = 30.f;

	FTransform At(double X, double Y, double Yaw = 0.0)
	{
		return FTransform(FRotator(0, Yaw, 0), FVector(X, Y, CapsuleHalfHeight + 2.0));
	}

	FTransform DefenderStart(int32 Index, bool bDefending)
	{
		const FVector2D Mark = bDefending && Index == 0 ? FVector2D(StartX + 800, 0) : DefenderMarks[Index];
		return At(Mark.X, Mark.Y, 180);
	}

	FVector OnPitch(const FVector& Position)
	{
		return FVector(FMath::Clamp(Position.X, -GoalLine + 140, GoalLine - 140),
			FMath::Clamp(Position.Y, -Touchline + 140, Touchline - 140), Position.Z);
	}

	// Solve for the entry point along the whole physics step, not just its end position.
	TOptional<double> FlightEntry(const FVector& From, const FVector& Step, const FVector& Centre, double Radius)
	{
		const FVector Offset = From - Centre;
		const double C = Offset.SizeSquared() - FMath::Square(Radius);
		if (C <= 0.0)
		{
			return 0.0;
		}
		const double A = Step.SizeSquared();
		const double B = FVector::DotProduct(Offset, Step);
		const double Discriminant = B * B - A * C;
		if (B >= 0.0 || Discriminant < 0.0 || A <= UE_SMALL_NUMBER)
		{
			return {};
		}
		const double Time = (-B - FMath::Sqrt(Discriminant)) / A;
		return Time <= 1.0 ? TOptional<double>(Time) : TOptional<double>();
	}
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
}

void AHurlingPracticeMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);
	const bool bIsTestPitch = MapName.Contains(TEXT("TestPitch"));
	PendingLaunch.Drill = UGameplayStatics::HasOption(Options, TEXT("SoloPractice")) ? EPracticeDrill::Solo
		: UGameplayStatics::HasOption(Options, TEXT("FirstTouch")) ? EPracticeDrill::FirstTouch
		: UGameplayStatics::HasOption(Options, TEXT("QuickMatch")) || UGameplayStatics::HasOption(Options, TEXT("HalfSeconds"))
			? EPracticeDrill::Match : bIsTestPitch ? EPracticeDrill::Solo : EPracticeDrill::Setup;
	PendingLaunch.HalfLength = FMath::Clamp(UGameplayStatics::GetIntOption(Options, TEXT("HalfSeconds"),
		static_cast<int32>(HurlingMatch::HalfSeconds)), 15, 2100);
	const FString DiffOpt = UGameplayStatics::ParseOption(Options, TEXT("Difficulty"));
	if (DiffOpt.Equals(TEXT("Amateur"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::Amateur;
	}
	else if (DiffOpt.Equals(TEXT("Club"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::Club;
	}
	else if (DiffOpt.Equals(TEXT("InterCounty"), ESearchCase::IgnoreCase) || DiffOpt.Equals(TEXT("Inter-county"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::InterCounty;
	}
	else if (DiffOpt.Equals(TEXT("AllStar"), ESearchCase::IgnoreCase) || DiffOpt.Equals(TEXT("All-Star"), ESearchCase::IgnoreCase))
	{
		PendingLaunch.Options.Difficulty = HurlingMatch::EDifficulty::AllStar;
	}
	MatchAIRng.Initialize(MatchSeedValue);
	// Phase 7: ?BeAPro[=shirt or position tag] starts the match as one fixed hurler.
	const UHurlBeAProTuning& ProTuning = UHurlBeAProTuning::GetDefault();
	PendingLaunch.Options.ProShirt = ProTuning.DefaultShirtNumber;
	if (UGameplayStatics::HasOption(Options, TEXT("BeAPro")))
	{
		const int32 ProShirt = UHurlBeAProTuning::ParseShirtToken(UGameplayStatics::ParseOption(Options, TEXT("BeAPro")));
		PendingLaunch.Options.bBeAPro = true;
		PendingLaunch.Options.ProShirt = ProTuning.IsSelectableShirt(ProShirt) ? ProShirt : ProTuning.DefaultShirtNumber;
	}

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
}

FHurlProState& AHurlingPracticeMode::ProLedger() const
{
	const APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	AHurlingPlayerState* Human = Controller ? Controller->GetPlayerState<AHurlingPlayerState>() : nullptr;
	return Human ? Human->Pro : ScratchPro;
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

bool AHurlingPracticeMode::SpawnDrillPlayers()
{
	using namespace HurlingPractice;
	if (!IsValid(Teammate))
	{
		Teammate = SpawnHurler(At(StartX + 680, -660), EHurlerRole::Support, 13);
	}
	const int32 Count = IsFirstTouchDrill() ? 2 : UE_ARRAY_COUNT(DefenderMarks);
	while (Defenders.Num() > Count)
	{
		if (IsValid(Defenders.Last()))
		{
			Defenders.Last()->Destroy();
		}
		Defenders.Pop();
	}
	Defenders.SetNum(Count);
	bool bDefendersReady = true;
	for (int32 Index = 0; Index < Defenders.Num(); ++Index)
	{
		if (!IsValid(Defenders[Index]))
		{
			Defenders[Index] = SpawnHurler(DefenderStart(Index, false), EHurlerRole::Visitor, 5 + Index);
		}
		bDefendersReady &= IsValid(Defenders[Index]);
	}
	if (!IsValid(Keeper))
	{
		Keeper = SpawnHurler(At(KeeperLine, 0, 180), EHurlerRole::Keeper, 1);
	}
	if (!Teammate || !bDefendersReady || !Keeper)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Unable to spawn the contact drill's runners or keeper."));
		return false;
	}
	return true;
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
		if (SpawnMatchPlayers())
		{
			ResetMatch(Controller);
			if (Pitch)
			{
				Pitch->ShowPracticeMarkers(false, false);
			}
			return;
		}
		MatchState->SetActivity(EPracticeDrill::Solo);
	}
	if (IsContactDrill() && !SpawnDrillPlayers())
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
			ResetMatch(Controller);
		}
		return;
	}
	if (bDefending && !IsContactDrill())
	{
		NotifyPlayer(TEXT("Switch to the defence drill to start a defensive rep."));
		return;
	}

	Controller.SelectHurler(*Captain, false);
	Controller.ClearReception();
	if (auto* Director = GetWorld()->GetSubsystem<UMatchCameraDirector>())
	{
		Director->ResetDirector(true);
	}
	if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller.PlayerCameraManager))
	{
		CamMgr->ResetCameraRig();
	}
	const bool bFirstTouch = IsFirstTouchDrill();
	bool bReady = Captain->ResetAt(bFirstTouch ? At(FirstTouchX - 240, 0) : StartTransform());
	if (IsContactDrill())
	{
		bReady &= Teammate->ResetAt(bFirstTouch ? At(FirstTouchX + 460, -700)
			: bDefending ? At(StartX + 80, 650) : At(StartX + 680, -660));
		bReady &= Keeper->ResetAt(At(KeeperLine, 0, 180));
		for (int32 Index = 0; Index < Defenders.Num(); ++Index)
		{
			bReady &= Defenders[Index]->ResetAt(bFirstTouch
				? At(FirstTouchX + (Index == 0 ? 720 : 1530), Index == 0 ? 330 : -490, 180)
				: DefenderStart(Index, bDefending));
		}
	}
	if (!bReady)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("One or more hurlers could not return to their drill starting position."));
		NotifyPlayer(TEXT("Reset failed. Restart the play session."));
		return;
	}

	PressingDefender.Reset();
	ClearPlannedRun();
	RivalCarryTime = KeeperShotAge = 0.f;
	KeeperRead = {};
	bRepEngaged = bDefending;
	bRepStarted = false;
	MatchState->RepTimeLeft = RepDuration;
	MatchState->RepResult = nullptr;
	if (bFirstTouch)
	{
		Sliotar->PlaceLoose(FVector(FirstTouchX, 0, BallRadius));
		Sliotar->ClearHistory();
		NotifyPlayer(TEXT("Scoop the sliotar, then carry or use your runner."));
		return;
	}
	Sliotar->GiveTo(bDefending ? *Defenders[0] : *Captain);
	NotifyPlayer(bDefending ? TEXT("Rival on the ball. Win it or block the clearance.")
		: IsContactDrill() ? TEXT("Draw a defender, then look for the blue runner.") : TEXT("Back on the mark."));
}

bool AHurlingPracticeMode::IsClearanceComing() const
{
	const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr;
	return IsContactDrill() && !IsMatch() && Carrier && !Carrier->IsHome()
		&& RivalCarryTime >= (IsFirstTouchDrill() ? 2.3f : ClearanceWarning);
}

AHurlingPlayer* AHurlingPracticeMode::GetTeammate(const AHurlingPlayer& Player) const
{
	return IsContactDrill() ? (&Player == Captain ? Teammate.Get() : &Player == Teammate ? Captain.Get() : nullptr) : nullptr;
}

AHurlingPlayer* AHurlingPracticeMode::GetKeeper() const { return Keeper; }

void AHurlingPracticeMode::OnScore(bool bGoal, double ScoringEnd)
{
	if (Pitch)
	{
		Pitch->ReactToScore(ScoringEnd);
		if (Pitch->GetSidelineCast())
		{
			Pitch->GetSidelineCast()->SignalScore(bGoal, ScoringEnd);
		}
	}
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		if (bGoal)
		{
			Audio->PlayGoalRoar();
		}
		else
		{
			Audio->PlayPAChime();
		}
	}
	if (IsMatch())
	{
		const bool bHomeScored = AttackEnd(true) == ScoringEnd;
		const HurlingMatch::FClub& Club = MatchState->MatchOptions.Club(bHomeScored);
		const HurlingMatch::FScore& Score = GetMatchScore(bHomeScored);
		MatchState->ScoreBannerText = FString::Printf(TEXT("%s   •   %s %d-%02d"),
			bGoal ? TEXT("GOAL!") : TEXT("POINT!"), Club.Name, Score.Goals, Score.Points);
		MatchState->ScoreBannerColor = Club.Jersey;
		MatchState->ScoreBannerRemaining = 3.2f;
		// PT P8c: the replay starts StrikerViewTailSec after the crossing (TickMatch), once the tail is recorded.
		if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
		{
			Replay->QueueScoreReplay(bGoal, ScoringEnd,
				FVector(ScoringEnd * HurlingPractice::GoalLine, 0.0, bGoal ? 130.0 : 420.0));
		}
	}
	else
	{
		MatchState->ScoreBannerText = bGoal ? TEXT("GOAL!") : TEXT("POINT!");
		MatchState->ScoreBannerColor = FColor(33, 99, 123);
		MatchState->ScoreBannerRemaining = 2.4f;
	}
}

AHurlingPlayer* AHurlingPracticeMode::FindBestAIPassTarget(const AHurlingPlayer& Passer, double& OutScore, const FVector& PreferredDir) const
{
	OutScore = -1.e6;
	if (!IsMatch())
	{
		return nullptr;
	}
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& Preset = AITuning.GetPreset(MatchState->MatchOptions.Difficulty);
	const bool bSetPiece = IsSetPieceTaker(Passer);
	const bool bPuckOut = bSetPiece && GetReadySetPiece() == HurlingMatch::ERestart::PuckOut;
	const double NowSec = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const FVector PasserPos = Passer.GetActorLocation();
	const FVector PasserForward = Passer.GetActorForwardVector().GetSafeNormal2D();
	const double Attack = Passer.AttackEnd();

	TArray<FVector, TInlineAllocator<15>> OpponentPositions;
	double NearestOppToPasserCm = 100000.0;
	for (const AHurlingPlayer* Opp : GetMatchTeam(!Passer.IsHome()))
	{
		if (!IsValid(Opp))
		{
			continue;
		}
		const FVector OppPos = Opp->GetActorLocation();
		OpponentPositions.Add(OppPos);
		NearestOppToPasserCm = FMath::Min(NearestOppToPasserCm, FVector::Dist2D(PasserPos, OppPos));
	}

	AHurlingPlayer* BestTarget = nullptr;
	for (AHurlingPlayer* Candidate : GetMatchTeam(Passer.IsHome()))
	{
		if (!IsValid(Candidate) || Candidate == &Passer)
		{
			continue;
		}
		const FVector CandPos = Candidate->GetActorLocation();
		const double DistCm = FVector::Dist2D(PasserPos, CandPos);
		const bool bShortHand = !bSetPiece && DistCm <= static_cast<double>(AITuning.HandPassMaxRangeCm);
		const float NominalSpeed = bShortHand ? AITuning.HandPassNominalSpeedCmS : AITuning.HurleyPassNominalSpeedCmS;
		const float FlightSec = FMath::Clamp(static_cast<float>(DistCm) / FMath::Max(NominalSpeed, 1.f),
			AITuning.PassFlightMinSec, AITuning.PassFlightMaxSec);
		const FVector CandVel2D(Candidate->GetVelocity().X, Candidate->GetVelocity().Y, 0.0);
		const FVector LeadDest = OnPitch(CandPos + CandVel2D * FlightSec);

		double NearestOppToCandCm = 100000.0;
		for (const FVector& OppPos : OpponentPositions)
		{
			NearestOppToCandCm = FMath::Min(NearestOppToCandCm, FVector::Dist2D(CandPos, OppPos));
		}

		FHurlAIPassEvalInput EvalIn;
		EvalIn.PasserPos = PasserPos;
		EvalIn.PasserForward = PasserForward;
		EvalIn.TargetPos = CandPos;
		EvalIn.TargetVelocity = CandVel2D;
		EvalIn.PreferredDir = PreferredDir;
		EvalIn.AttackEnd = Attack;
		EvalIn.TimeOnBallSec = Passer.GetAITimeOnBall();
		EvalIn.NearestOpponentToPasserCm = static_cast<float>(NearestOppToPasserCm);
		EvalIn.NearestOpponentToTargetCm = static_cast<float>(NearestOppToCandCm);
		EvalIn.InterceptionRisk = AITuning.ComputeInterceptionLaneRisk(PasserPos, LeadDest, FlightSec, OpponentPositions);
		// Be a Pro: a live call from the human counts as a fresh scan of him (he is seen even outside the vision cone).
		const bool bCalled = IsHearingProCall(Passer, *Candidate);
		EvalIn.bRecentlyScanned = Passer.HasRecentlyScanned(Candidate, NowSec, AITuning.ScanMemorySec) || bCalled;
		EvalIn.bIsPuckOut = bPuckOut;
		EvalIn.bIsSetPiece = bSetPiece;

		const FHurlAIPassEvalResult Eval = AITuning.EvaluatePassCandidate(EvalIn, Preset);
		// The call adds weight but every Phase 2 cost term stays, and it is never added into a lane a rival covers.
		const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
		const double CallBonus = bCalled && EvalIn.InterceptionRisk <= Pro.CallMaxInterceptionRisk
			? static_cast<double>(Pro.CallScoreBonus) : 0.0;
		if (Eval.bEligible && Eval.TotalScore + CallBonus > OutScore)
		{
			OutScore = Eval.TotalScore + CallBonus;
			BestTarget = Candidate;
		}
	}
	return BestTarget;
}

AHurlingPlayer* AHurlingPracticeMode::FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const
{
	if (IsMatch())
	{
		if (!Passer.IsPlayerControlled())
		{
			double UnusedScore = 0.0;
			return FindBestAIPassTarget(Passer, UnusedScore, Direction);
		}
		const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
		AHurlingPlayer* Target = nullptr;
		double Best = -1.e6;
		const bool bSetPiece = IsSetPieceTaker(Passer);
		const bool bPuckOut = bSetPiece && GetReadySetPiece() == HurlingMatch::ERestart::PuckOut;
		const double MinDist = bPuckOut ? static_cast<double>(AITuning.PuckOutMinPassDistanceCm) : static_cast<double>(AITuning.MinPassDistanceCm);
		const double MaxDist = static_cast<double>(AITuning.MaxPassDistanceCm);
		const double CosOpenAssist = FMath::Cos(FMath::DegreesToRadians(AITuning.HumanPassAssistMaxAngleDeg));
		const double CosSetPieceAssist = FMath::Cos(FMath::DegreesToRadians(AITuning.HumanPassAssistSetPieceAngleDeg));
		for (AHurlingPlayer* Candidate : GetMatchTeam(Passer.IsHome()))
		{
			if (!IsValid(Candidate) || Candidate == &Passer)
			{
				continue;
			}
			const FVector Delta = Candidate->GetActorLocation() - Passer.GetActorLocation();
			const double Distance = Delta.Size2D();
			const double Alignment = FVector::DotProduct(Direction, Delta.GetSafeNormal2D());
			const double MinAlign = (bSetPiece || Distance <= static_cast<double>(AITuning.HandPassMaxRangeCm)) ? CosSetPieceAssist : CosOpenAssist;
			if (Distance < MinDist || Distance > MaxDist || Alignment < MinAlign)
			{
				continue;
			}
			const AHurlingPlayer* Marker = NearestMatchPlayer(!Passer.IsHome(), Candidate->GetActorLocation());
			const double Room = Marker ? FVector::Dist2D(Candidate->GetActorLocation(), Marker->GetActorLocation())
				: static_cast<double>(AITuning.ReceiverSpaceCapCm);
			const double Score = Alignment * 2.5 - Distance / static_cast<double>(AITuning.BaseDistanceCostDivisorCm)
				+ FMath::Min(Room / static_cast<double>(AITuning.ReceiverSpaceCapCm), 1.0) * 0.38;
			if (Score > Best)
			{
				Best = Score;
				Target = Candidate;
			}
		}
		return Target;
	}
	AHurlingPlayer* Runner = GetTeammate(Passer);
	if (!Runner)
	{
		return nullptr;
	}
	const FVector Delta = Runner->GetActorLocation() - Passer.GetActorLocation();
	const double Distance = Delta.Size2D();
	return Distance >= 195 && Distance <= 2700 && FVector::DotProduct(Direction, Delta.GetSafeNormal2D()) >= .22
		? Runner : nullptr;
}

void AHurlingPracticeMode::LinkPass(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, bool bHandPass)
{
	ClearPlannedRun();
	if (!IsValid(Runner))
	{
		if (IsSetPieceTaker(Passer))
		{
			Sliotar->Pass(Direction * 2450.0 + FVector(0, 0, 590.0), nullptr, false);
			return;
		}
		Passer.ShowCue(TEXT("Aim toward your teammate to pass."));
		return;
	}
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FVector Origin = Sliotar->GetActorLocation();
	const double Distance = FVector::Dist2D(Origin, Runner->GetActorLocation());
	const double NominalSpeed = bHandPass
		? static_cast<double>(AITuning.HandPassNominalSpeedCmS)
		: static_cast<double>(AITuning.HurleyPassNominalSpeedCmS);
	const double Flight = FMath::Clamp(Distance / FMath::Max(NominalSpeed, 1.0),
		static_cast<double>(AITuning.PassFlightMinSec), static_cast<double>(AITuning.PassFlightMaxSec));
	const FVector Running = FVector(Runner->GetVelocity().X, Runner->GetVelocity().Y, 0);
	const FVector Target = OnPitch(Runner->GetActorLocation() + Running * Flight + FVector(0, 0, 26));
	PassRunTarget = OnPitch(Target + Running.GetSafeNormal2D() * 105);
	FVector Velocity = (Target - Origin) / Flight;
	Velocity.Z -= .5 * GetWorld()->GetGravityZ() * Flight;

	// Phase 2.3: Apply deterministic Gaussian direction/power error & mishits for both AI teams and bounded human assist.
	if (IsMatch())
	{
		const FVector PlanarDir = FVector(Velocity.X, Velocity.Y, 0.0).GetSafeNormal2D();
		const FHurlPassErrorSample Err = SampleMatchStrikeError(Passer, PlanarDir, Distance, bHandPass, Passer.IsStrikingOffHurley(), true);
		const FVector HorizVel = FVector(Velocity.X, Velocity.Y, 0.0).RotateAngleAxis(static_cast<double>(Err.DirectionErrorDeg), FVector::UpVector)
			* static_cast<double>(Err.PowerMultiplier);
		const double Coupling = static_cast<double>(Err.bMishit ? AITuning.MishitPowerVertCoupling : AITuning.PowerErrorVertCoupling);
		const double VertScale = FMath::Lerp(1.0, static_cast<double>(Err.PowerMultiplier), Coupling);
		Velocity = FVector(HorizVel.X, HorizVel.Y, Velocity.Z * VertScale);
	}

	Sliotar->Pass(Velocity, Runner, false, bHandPass);
	Passer.ShowCue(bHandPass ? TEXT("Hand pass into your teammate's run.") : TEXT("Hurley pass into your teammate's run."));
}

AHurlingPlayer* AHurlingPracticeMode::FindThroughBallReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const
{
	const UHurlPassingTuning& Passing = UHurlPassingTuning::GetDefault();
	TArray<AHurlingPlayer*, TInlineAllocator<15>> Candidates;
	if (IsMatch())
	{
		for (AHurlingPlayer* Candidate : GetMatchTeam(Passer.IsHome()))
		{
			if (IsValid(Candidate) && Candidate != &Passer && !Candidate->IsKeeper() && !Candidate->IsPlayerControlled())
			{
				Candidates.Add(Candidate);
			}
		}
	}
	else if (AHurlingPlayer* Runner = GetTeammate(Passer))
	{
		Candidates.Add(Runner);
	}
	AHurlingPlayer* Best = nullptr;
	double BestScore = TNumericLimits<double>::Lowest();
	for (AHurlingPlayer* Candidate : Candidates)
	{
		const FVector CandidateAt = Candidate->GetActorLocation();
		const AHurlingPlayer* Marker = IsMatch() ? NearestMatchPlayer(!Passer.IsHome(), CandidateAt) : ClosestDefender(CandidateAt);
		const double Space = Marker ? FVector::Dist2D(CandidateAt, Marker->GetActorLocation()) : static_cast<double>(Passing.ThroughSpaceCapCm);
		const TOptional<double> Score = Passing.ScoreThroughBallCandidate(Passer.GetActorLocation(), Direction, CandidateAt,
			Candidate->GetVelocity(), Passer.AttackEnd(), Space);
		if (Score && *Score > BestScore)
		{
			BestScore = *Score;
			Best = Candidate;
		}
	}
	return Best;
}

FHurlPassFlightEnv AHurlingPracticeMode::GetPassFlightEnv() const
{
	FHurlPassFlightEnv Env;
	Env.GravityZ = GetWorld()->GetGravityZ();
	Env.Wind = GetBallWindAcceleration();
	return Env;
}

FHurlPassRunner AHurlingPracticeMode::MakePassRunner(const AHurlingPlayer& Runner, const AHurlingPlayer& Passer, EHurlPassKind Kind) const
{
	const UHurlPassingTuning& Passing = UHurlPassingTuning::GetDefault();
	if (PlannedRun.Runner.Get() == &Runner && !PlannedRun.bLaunched && PlannedRun.RunSpeedCmS > 0.f)
	{
		// He has been on the run the Y release gave him: lead that run, less whatever acceleration is still to come.
		FHurlPassRunner Run;
		Run.Position = Runner.GetActorLocation();
		Run.MaxSpeedCmS = Runner.GetMaxRunSpeed();
		Run.RunVelocity = PlannedRun.RunDir * static_cast<double>(PlannedRun.RunSpeedCmS);
		const double Along = FVector::DotProduct(FVector(Runner.GetVelocity().X, Runner.GetVelocity().Y, 0.0), PlannedRun.RunDir);
		Run.StartLagSec = Passing.StartRunLagSec * static_cast<float>(FMath::Clamp(1.0 - Along / PlannedRun.RunSpeedCmS, 0.0, 1.0));
		Run.bStartedRun = Run.StartLagSec > 0.f;
		return Run;
	}
	return Kind == EHurlPassKind::Lob
		? Passing.MakeLobRunner(Runner.GetActorLocation(), Runner.GetVelocity(), Runner.GetMaxRunSpeed())
		: Passing.MakeThroughRunner(Runner.GetActorLocation(), Runner.GetVelocity(), Passer.GetActorLocation(), Passer.AttackEnd(),
			Runner.GetMaxRunSpeed());
}

void AHurlingPracticeMode::BeginPassRun(const AHurlingPlayer& Passer, AHurlingPlayer* Runner)
{
	ClearPlannedRun();
	if (!IsValid(Runner) || Runner->IsPlayerControlled())
	{
		return;
	}
	const FHurlPassRunner Run = MakePassRunner(*Runner, Passer, EHurlPassKind::Through);
	PlannedRun.Runner = Runner;
	PlannedRun.Passer = &Passer;
	PlannedRun.RunDir = Run.RunVelocity.GetSafeNormal2D();
	PlannedRun.RunSpeedCmS = static_cast<float>(Run.RunVelocity.Size2D());
	PlannedRun.StartedAt = GetWorld()->GetTimeSeconds();
}

void AHurlingPracticeMode::LaunchThroughBall(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction, float Power,
	EHurlPassAssist Assist)
{
	const UHurlPassingTuning& Passing = UHurlPassingTuning::GetDefault();
	const FVector Origin = Sliotar->GetActorLocation();
	const bool bLocked = IsValid(Runner) && Assist != EHurlPassAssist::Manual;
	const FHurlPassRunner Run = bLocked ? MakePassRunner(*Runner, Passer, EHurlPassKind::Through) : FHurlPassRunner();
	const FHurlPassSolution Solution = Passing.SolveThroughBall(Assist, Origin, Direction, Power, bLocked ? &Run : nullptr, GetPassFlightEnv());
	ReleasePlannedPass(Passer, bLocked ? Runner : nullptr, Solution, EHurlPassKind::Through);
	Passer.ShowCue(bLocked ? TEXT("Through ball into your teammate's run.") : TEXT("Through ball into space."));
}

void AHurlingPracticeMode::LaunchLob(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FVector& Direction)
{
	const UHurlPassingTuning& Passing = UHurlPassingTuning::GetDefault();
	const FVector Origin = Sliotar->GetActorLocation();
	const FHurlPassFlightEnv Env = GetPassFlightEnv();
	const FHurlPassSolution Solution = IsValid(Runner)
		? Passing.SolveLobLead(Origin, MakePassRunner(*Runner, Passer, EHurlPassKind::Lob), Env)
		: Passing.SolveLob(Origin, OnPitch(Origin + Direction.GetSafeNormal2D() * static_cast<double>(Passing.LobSpaceDistanceCm)), Env);
	ReleasePlannedPass(Passer, Runner, Solution, EHurlPassKind::Lob);
	Passer.ShowCue(IsValid(Runner) ? TEXT("Lob over the top to your teammate.") : TEXT("Lob into space."));
}

void AHurlingPracticeMode::ReleasePlannedPass(AHurlingPlayer& Passer, AHurlingPlayer* Runner, const FHurlPassSolution& Solution,
	EHurlPassKind Kind)
{
	const UHurlPassingTuning& Passing = UHurlPassingTuning::GetDefault();
	const FHurlPassFlightEnv Env = GetPassFlightEnv();
	const FVector Origin = Sliotar->GetActorLocation();
	FVector Velocity = Solution.Velocity;
	if (IsMatch())
	{
		// Phase 2.3 error with the kind's larger sigma, the human assist bounds and the Phase 3 solo scale stacked.
		const FHurlPassErrorSample Error = SampleMatchPassError(Passer, FVector(Velocity.X, Velocity.Y, 0.0).GetSafeNormal2D(),
			FVector::Dist2D(Origin, Solution.Target), Kind, Passer.IsStrikingOffHurley());
		Velocity = UHurlPassingTuning::ApplyError(Velocity, Error, UHurlAITuning::GetDefault());
	}
	// The locked receiver meets the struck ball; otherwise the teammate who can reach it with the least effort runs onto it.
	AHurlingPlayer* Receiver = IsValid(Runner) && !Runner->IsPlayerControlled() ? Runner : nullptr;
	FHurlPassMeet Meet;
	if (Receiver)
	{
		Meet = Passing.PlanReceiverMeet(Origin, Velocity, MakePassRunner(*Receiver, Passer, Kind), Env);
	}
	else
	{
		TArray<AHurlingPlayer*, TInlineAllocator<15>> Candidates;
		if (IsMatch())
		{
			for (AHurlingPlayer* Candidate : GetMatchTeam(Passer.IsHome()))
			{
				Candidates.Add(Candidate);
			}
		}
		else
		{
			Candidates.Add(GetTeammate(Passer));
		}
		double Effort = TNumericLimits<double>::Max();
		for (AHurlingPlayer* Candidate : Candidates)
		{
			if (!IsValid(Candidate) || Candidate == &Passer || Candidate->IsKeeper() || Candidate->IsPlayerControlled())
			{
				continue;
			}
			const FHurlPassMeet Option = Passing.PlanReceiverMeet(Origin, Velocity, MakePassRunner(*Candidate, Passer, Kind), Env);
			const double Needed = Option.RunSpeedCmS / FMath::Max(static_cast<double>(Candidate->GetMaxRunSpeed()), 1.0);
			if (Option.bReachable && Needed < Effort)
			{
				Effort = Needed;
				Receiver = Candidate;
				Meet = Option;
			}
		}
		if (!Receiver)
		{
			Meet = Passing.PlanReceiverMeet(Origin, Velocity, FHurlPassRunner(), Env);
		}
	}
	Sliotar->Pass(Velocity, Receiver, false, false);
	const double Now = GetWorld()->GetTimeSeconds();
	ClearPlannedRun();
	PlannedRun.Passer = &Passer;
	PlannedRun.bLaunched = true;
	PlannedRun.bLob = Kind == EHurlPassKind::Lob;
	PlannedRun.StartedAt = Now;
	PlannedRun.DropPoint = Meet.DropPoint;
	if (Receiver && Meet.bValid)
	{
		PlannedRun.Runner = Receiver;
		PlannedRun.RunDir = Meet.RunDir;
		PlannedRun.RunSpeedCmS = static_cast<float>(Meet.RunSpeedCmS);
		PlannedRun.MeetPoint = Meet.MeetPoint;
		PlannedRun.MeetAt = Now + Meet.MeetSec;
		// If the ball is still in the air after the planned meet, the receiver falls back to chasing it from here.
		PassRunTarget = OnPitch(Meet.MeetPoint + Meet.RunDir * static_cast<double>(Passing.RunCarrotCm));
	}
}

bool AHurlingPracticeMode::IsPlannedRunActive(const AHurlingPlayer& Runner) const
{
	if (PlannedRun.Runner.Get() != &Runner)
	{
		return false;
	}
	const UHurlPassingTuning& Passing = UHurlPassingTuning::GetDefault();
	const double Now = GetWorld()->GetTimeSeconds();
	if (!PlannedRun.bLaunched)
	{
		const AHurlingPlayer* Passer = PlannedRun.Passer.Get();
		return Passer && Sliotar->GetCarrier() == Passer && Now - PlannedRun.StartedAt <= Passing.ProvisionalRunMaxSec;
	}
	return Sliotar->GetState() == ESliotarState::Pass && Sliotar->GetReceiver() == &Runner
		&& Now <= PlannedRun.MeetAt + Passing.RunGraceSec;
}

void AHurlingPracticeMode::TickPlannedRun(AHurlingPlayer& Runner, float DeltaSeconds)
{
	const UHurlPassingTuning& Passing = UHurlPassingTuning::GetDefault();
	const FVector Position = Runner.GetActorLocation();
	FVector Dir = PlannedRun.RunDir;
	double Speed = PlannedRun.RunSpeedCmS;
	if (PlannedRun.bLaunched)
	{
		// Time the run so he reaches the meet point as the ball does, never stopping and never turning back for it.
		const double Remaining = PlannedRun.MeetAt - GetWorld()->GetTimeSeconds();
		const FVector ToMeet = FVector(PlannedRun.MeetPoint.X - Position.X, PlannedRun.MeetPoint.Y - Position.Y, 0.0);
		const double Distance = ToMeet.Size();
		const double Along = FVector::DotProduct(ToMeet, PlannedRun.RunDir);
		const double Floor = Speed * Passing.RunMinSpeedFrac;
		if (Remaining > 0.0 && Distance > Passing.RunArriveRadiusCm && Along > 0.0)
		{
			Dir = ToMeet / Distance;
			Speed = FMath::Clamp(Distance / Remaining, Floor, static_cast<double>(Runner.GetMaxRunSpeed()));
		}
		else if (PlannedRun.RunSpeedCmS < Passing.RunningMinSpeedCmS)
		{
			// Not a run (a lob dropped onto him): settle on the spot and wait for it.
			Runner.RunTimedTo(FVector(PlannedRun.MeetPoint.X, PlannedRun.MeetPoint.Y, Position.Z), Passing.RunningMinSpeedCmS, DeltaSeconds);
			return;
		}
		else if (Remaining > 0.0 && Along <= 0.0)
		{
			Speed = Floor;
		}
	}
	Runner.RunTimedTo(Position + Dir * static_cast<double>(Passing.RunCarrotCm), static_cast<float>(Speed), DeltaSeconds);
}

FHurlPassErrorContext AHurlingPracticeMode::MakePassErrorContext(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
	double DistanceCm, bool bHandPass, bool bOffSolo, bool bAllowMishit) const
{
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& Preset = AITuning.GetPreset(MatchState->MatchOptions.Difficulty);
	const AHurlingPlayer* NearestOpp = NearestMatchPlayer(!Striker.IsHome(), Striker.GetActorLocation(), nullptr, FVector::ZeroVector, true);
	const double NearestOppCm = NearestOpp ? FVector::Dist2D(Striker.GetActorLocation(), NearestOpp->GetActorLocation()) : 10000.0;
	const FVector LocalAim = Striker.GetActorQuat().UnrotateVector(PlanarDirection.GetSafeNormal2D());
	const float LocalAimAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(LocalAim.Y, FMath::Max(LocalAim.X, 0.05))));

	FHurlPassErrorContext ErrorCtx;
	ErrorCtx.DistanceCm = static_cast<float>(DistanceCm);
	ErrorCtx.NearestOpponentCm = static_cast<float>(NearestOppCm);
	ErrorCtx.PasserSpeedCmS = static_cast<float>(Striker.GetVelocity().Size2D());
	ErrorCtx.bWeakSide = LocalAimAngleDeg < AITuning.WeakSideAngleThresholdDeg;
	ErrorCtx.bIsHuman = Striker.IsPlayerControlled();
	ErrorCtx.bHandPass = bHandPass;
	ErrorCtx.SigmaScale = bOffSolo ? UHurlHandlingTuning::GetDefault().ComputeSoloStrikeErrorScale(Preset.SkillFactor) : 1.f;
	ErrorCtx.bAllowMishit = bAllowMishit;
	return ErrorCtx;
}

FHurlPassErrorSample AHurlingPracticeMode::SampleMatchStrikeError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
	double DistanceCm, bool bHandPass, bool bOffSolo, bool bAllowMishit)
{
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	return AITuning.SamplePassError(MakePassErrorContext(Striker, PlanarDirection, DistanceCm, bHandPass, bOffSolo, bAllowMishit),
		AITuning.GetPreset(MatchState->MatchOptions.Difficulty), MatchAIRng);
}

FHurlPassErrorSample AHurlingPracticeMode::SampleMatchPassError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
	double DistanceCm, EHurlPassKind Kind, bool bOffSolo)
{
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	return UHurlPassingTuning::GetDefault().SampleError(Kind,
		MakePassErrorContext(Striker, PlanarDirection, DistanceCm, /*bHandPass=*/false, bOffSolo, /*bAllowMishit=*/true),
		AITuning.GetPreset(MatchState->MatchOptions.Difficulty), AITuning, MatchAIRng);
}

FHurlStrikeErrorSample AHurlingPracticeMode::SampleMatchShotError(const AHurlingPlayer& Striker, const FVector& PlanarDirection,
	double DistanceCm, EHurlStrikeKind Kind, float Charge, bool bOffSolo)
{
	const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
	const AHurlingPlayer* NearestOpp = NearestMatchPlayer(!Striker.IsHome(), Striker.GetActorLocation(), nullptr, FVector::ZeroVector, true);
	const FVector LocalAim = Striker.GetActorQuat().UnrotateVector(PlanarDirection.GetSafeNormal2D());
	FHurlStrikeErrorContext Ctx;
	Ctx.Kind = Kind;
	Ctx.DistanceCm = static_cast<float>(DistanceCm);
	Ctx.NearestOpponentCm = NearestOpp ? static_cast<float>(FVector::Dist2D(Striker.GetActorLocation(), NearestOpp->GetActorLocation()))
		: Strike.PressureOuterCm * 2.f;
	Ctx.StrikerSpeedCmS = static_cast<float>(Striker.GetVelocity().Size2D());
	Ctx.bWeakSide = FMath::RadiansToDegrees(FMath::Atan2(LocalAim.Y, FMath::Max(LocalAim.X, .05))) < Strike.WeakSideAngleDeg;
	Ctx.Stamina = Striker.GetStamina();
	Ctx.Charge = Charge;
	Ctx.SkillFactor = GetStrikeSkillFactor();
	Ctx.bIsHuman = Striker.IsPlayerControlled();
	Ctx.SigmaScale = bOffSolo ? UHurlHandlingTuning::GetDefault().ComputeSoloStrikeErrorScale(Ctx.SkillFactor) : 1.f;
	return Strike.SampleStrikeError(Ctx, MatchAIRng);
}

float AHurlingPracticeMode::GetStrikeSkillFactor() const
{
	return UHurlAITuning::GetDefault().GetPreset(MatchState->MatchOptions.Difficulty).SkillFactor;
}

FVector AHurlingPracticeMode::GetBallWindAcceleration() const
{
	return HurlingPractice::WindAccelerationAt(GetBallWindTime());
}

AHurlingPlayer* AHurlingPracticeMode::GetDefendingKeeper(const AHurlingPlayer& Shooter) const
{
	if (IsMatch())
	{
		const auto& Opponents = GetMatchTeam(!Shooter.IsHome());
		return Opponents.IsEmpty() ? nullptr : Opponents[0].Get();
	}
	return IsContactDrill() && Shooter.IsHome() ? Keeper.Get() : nullptr;
}

void AHurlingPracticeMode::BeginShotKeeperRead(const AHurlingPlayer& Shooter)
{
	AHurlingPlayer* Defender = GetDefendingKeeper(Shooter);
	KeeperRead.Keeper = Defender;
	KeeperRead.bOpen = IsValid(Defender);
	KeeperRead.StruckAt = GetWorld()->GetTimeSeconds();
	KeeperRead.KeeperY = Defender ? Defender->GetActorLocation().Y : 0.0;
}

bool AHurlingPracticeMode::CanSwitchHurler(const AHurlingPlayer& Current) const
{
	return IsContactDrill() && !IsPlayStopped() && Sliotar && GetReadySetPiece() == HurlingMatch::ERestart::None
		&& Current.IsHome() && !Current.HasSliotar() && (IsMatch() || GetTeammate(Current)) && !IsBeAPro();
}

AHurlingPlayer* AHurlingPracticeMode::FindSwitchTarget(const AHurlingPlayer& Current, const FVector& Aim) const
{
	if (!CanSwitchHurler(Current))
	{
		return nullptr;
	}
	if (!IsMatch())
	{
		return GetTeammate(Current);
	}
	const bool bPuckOut = Sliotar->GetPuckOutFlightOrigin().IsSet();
	const FVector ContestAt = bPuckOut ? PuckOutContestPoint() : Sliotar->GetActorLocation();
	if (Aim.IsNearlyZero())
	{
		return NearestMatchPlayer(true, ContestAt, &Current, FVector::ZeroVector, true);
	}

	const FVector Origin = bPuckOut ? ContestAt : Current.GetActorLocation();
	double Best = -1.e6;
	AHurlingPlayer* Target = nullptr;
	for (AHurlingPlayer* Candidate : MatchState->HomeTeam)
	{
		if (!IsValid(Candidate) || Candidate == &Current)
		{
			continue;
		}
		const FVector Delta = Candidate->GetActorLocation() - Origin;
		const double Fit = FVector::DotProduct(Aim, Delta.GetSafeNormal2D());
		if (Fit >= .55)
		{
			const double Score = Fit * 2.0 - Delta.Size2D() / 3600.0;
			if (Score > Best)
			{
				Best = Score;
				Target = Candidate;
			}
		}
	}
	return Target;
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

void AHurlingPracticeMode::NotifyPlayer(const TCHAR* Cue) const
{
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (AHurlingPlayer* Player = Controller ? Cast<AHurlingPlayer>(Controller->GetPawn()) : nullptr)
	{
		Player->ShowCue(Cue);
	}
}

void AHurlingPracticeMode::OnCollection(AHurlingPlayer& Collector, EHurlReceptionKind ReceptionKind,
	bool bArrivedInAir, float ArrivalHeightCm)
{
	MatchState->PuckOutOrigin.Reset();
	ClearPlannedRun();
	if (IsMatch())
	{
		const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
		const FHurlAIDifficultyPreset& Preset = AITuning.GetPreset(MatchState->MatchOptions.Difficulty);
		const AHurlingPlayer* NearestOpp = NearestMatchPlayer(!Collector.IsHome(), Collector.GetActorLocation(), nullptr, FVector::ZeroVector, true);
		const bool bUnderPressure = NearestOpp
			&& FVector::DistSquared2D(Collector.GetActorLocation(), NearestOpp->GetActorLocation())
				<= FMath::Square(static_cast<double>(AITuning.ControlPressureRadiusCm));
		const EHurlReceptionKind ResolvedKind = IsSetPieceTaker(Collector) ? EHurlReceptionKind::SetPiece : ReceptionKind;
		BeginMatchCarry(&Collector, ResolvedKind == EHurlReceptionKind::GroundLift
			? EHurlPossessionStart::LiftedFromGround : EHurlPossessionStart::Caught);
		Collector.BeginAIReception(ResolvedKind, GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0,
			bUnderPressure, bArrivedInAir, ArrivalHeightCm, Preset, AITuning);
	}
	// Team play hands the human whoever wins the sliotar; Be a Pro keeps him on his own hurler.
	if (IsContactDrill() && Collector.IsHome() && !IsBeAPro())
	{
		if (auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>())
		{
			Controller->SelectHurler(Collector, true);
		}
	}
	if (Collector.IsHome())
	{
		Collector.ShowCue(TEXT("Sliotar recovered."));
	}
	else
	{
		RivalCarryTime = 0.f;
		NotifyPlayer(Collector.IsKeeper() ? TEXT("Keeper gathers. Get ready for the clearance.")
			: TEXT("A defender recovered the sliotar."));
	}
}

void AHurlingPracticeMode::ResolveContact(AHurlingPlayer& Initiator, HurlingPractice::EContact Action, const FVector& Approach)
{
	if (IsPlayStopped() || GetReadySetPiece() != HurlingMatch::ERestart::None)
	{
		return;
	}
	using HurlingPractice::EContact;
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const bool bShoulder = Action == EContact::Shoulder;
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	AHurlingPlayer* Opponent = Carrier && Carrier->IsHome() != Initiator.IsHome() ? Carrier : nullptr;
	const AHurlingPlayer* Target = Initiator.GetContactTarget();
	if (!bShoulder && Target && Target != Opponent)
	{
		// Pressed at a carrier in reach who struck, passed or lost the sliotar before it landed: an attempt that came too late.
		ResolveMissedTackle(Initiator, *Target, Initiator.GetContactTackleKind(), TEXT(" (too late)"));
		Initiator.ShowCue(TEXT("Too late. The sliotar has gone."));
		return;
	}
	if (!Opponent && bShoulder)
	{
		// Off the carrier the shoulder meets whoever is in front of the tackler; it is legal only if both are playing the ball.
		Opponent = FindChallengedOpponent(Initiator, Tackle.ShoulderReachCm);
	}
	if (!Opponent)
	{
		Initiator.ShowCue(bShoulder ? TEXT("No one to shoulder. Get side-on to a rival going for the ball.")
			: TEXT("Challenge the ball carrier."));
		return;
	}
	const bool bOnCarrier = Opponent == Carrier;
	const FVector Offset = Opponent->GetActorLocation() - Initiator.GetActorLocation();
	const FVector Toward = Offset.GetSafeNormal2D();

	// Phase 6.0: the ball state is checked again as the tackle lands, and it decides what the stick can do.
	FHurlTackleContext Ctx;
	Ctx.BallState = bOnCarrier ? Opponent->GetTackleBallState() : GetBallTackleState();
	Ctx.ApproachAngleDeg = HurlTackle::ApproachAngleDeg(Opponent->GetActorForwardVector(), -Offset);
	Ctx.Kind = bShoulder ? EHurlTackleKind::Shoulder : Tackle.SelectStickTackle(Ctx.BallState, Ctx.ApproachAngleDeg);
	const double Reach = bShoulder ? Tackle.ShoulderReachCm : Tackle.StickReachCm;
	if (Offset.Size2D() > Reach || FMath::Abs(Offset.Z) > Tackle.MaxVerticalSeparationCm
		|| FVector::DotProduct(Initiator.GetActorForwardVector(), Toward) < Tackle.MinFacingDot)
	{
		// Out of reach: the swing meets nothing, and costs nothing more than the action. Pressed in reach, it was an attempt.
		if (bOnCarrier && Target == Opponent)
		{
			ResolveMissedTackle(Initiator, *Opponent, Ctx.Kind, TEXT(" (out of reach)"));
		}
		else if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
		{
			Audio->PlayTackleFeedback(EHurlTackleOutcome::Missed, !bShoulder, false, Opponent->GetActorLocation());
		}
		Initiator.ShowCue(TEXT("Missed. Get close and face the challenge."));
		return;
	}
	if (bOnCarrier)
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			++Stats->Tackles;
		}
	}
	Ctx.bCarryHandSide = HurlTackle::IsCarryHandSide(Opponent->GetActorForwardVector(), -Offset);
	Ctx.TimingErrorSec = bOnCarrier ? Opponent->GetTackleTimingErrorSec(Ctx.Kind) : 0.f;
	Ctx.ClosingSpeedCmS = static_cast<float>(FVector::DotProduct(Approach, Toward));
	const FVector CarrierVelocity = Opponent->GetVelocity();
	Ctx.CarrierEscapeSpeedCmS = static_cast<float>(FVector::DotProduct(FVector(CarrierVelocity.X, CarrierVelocity.Y, 0.0), Toward));
	Ctx.TacklerBalance = Initiator.GetAthleteProfile().BalanceScale;
	Ctx.CarrierBalance = Opponent->GetAthleteProfile().BalanceScale;
	Ctx.TacklerSkill = GetStrikeSkillFactor();
	Ctx.bJockeySet = Initiator.WasContactFromJockey();
	Ctx.bCarrierShielding = bOnCarrier && Opponent->IsGuarding();
	const FVector Ball = Sliotar->GetActorLocation();
	Ctx.bPlayingBall = bOnCarrier || (FVector::Dist2D(Ball, Initiator.GetActorLocation()) <= Tackle.PlayingBallDistCm
		&& FVector::Dist2D(Ball, Opponent->GetActorLocation()) <= Tackle.PlayingBallDistCm);
	ApplyTackleResult(Initiator, *Opponent, Ctx, Tackle.ResolveTackle(Ctx, MatchAIRng), bOnCarrier);
}

void AHurlingPracticeMode::ResolveMissedTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Target, EHurlTackleKind Kind,
	const TCHAR* Note)
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
	{
		++Stats->Tackles;
	}
	const bool bStillCarrying = Sliotar->GetCarrier() == &Target;
	const FVector Offset = Target.GetActorLocation() - Initiator.GetActorLocation();
	FHurlTackleContext Ctx;
	Ctx.Kind = Kind;
	Ctx.BallState = bStillCarrying ? Target.GetTackleBallState() : GetBallTackleState();
	Ctx.ApproachAngleDeg = HurlTackle::ApproachAngleDeg(Target.GetActorForwardVector(), -Offset);
	Ctx.TimingErrorSec = bStillCarrying ? Target.GetTackleTimingErrorSec(Kind) : Tackle.IdealWindowSec + Tackle.TimingFalloffSec;
	Ctx.bJockeySet = Initiator.WasContactFromJockey();
	Ctx.bMissedContact = true;
	// Resolved like any tackle (the same fixed draws) so the seeded stream does not depend on how the attempt failed.
	const FHurlTackleResult Result = Tackle.ResolveTackle(Ctx, MatchAIRng);
	LogTackleAttempt(Initiator, Ctx, Result, Note);
	if (IsBeAPro())
	{
		RecordProTackle(Initiator, Target, EHurlTackleOutcome::Missed);
	}
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		Audio->PlayTackleFeedback(Result.Outcome, Kind != EHurlTackleKind::Shoulder, false, Target.GetActorLocation());
	}
}

void AHurlingPracticeMode::LogTackleAttempt(const AHurlingPlayer& Initiator, const FHurlTackleContext& Ctx, const FHurlTackleResult& Result,
	const TCHAR* Note) const
{
	UE_LOG(LogHurlingGame, Log, TEXT("[Tackle] %s #%d %s on %s from %.0f deg, timing %+.2f s, chance %.2f%s%s -> outcome %d %s"),
		Initiator.IsPlayerControlled() ? TEXT("Player") : TEXT("AI"), Initiator.GetShirtNumber(), UHurlTackleTuning::GetKindName(Ctx.Kind),
		UHurlTackleTuning::GetBallStateName(Ctx.BallState), Ctx.ApproachAngleDeg, Ctx.TimingErrorSec, Result.SuccessChance,
		Ctx.bJockeySet ? TEXT(" (jockey)") : TEXT(""), Note, static_cast<int32>(Result.Outcome), UHurlTackleTuning::GetFoulReason(Result.Foul));
}

void AHurlingPracticeMode::ApplyTackleResult(AHurlingPlayer& Initiator, AHurlingPlayer& Opponent, const FHurlTackleContext& Ctx,
	const FHurlTackleResult& Result, bool bOnCarrier)
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const bool bShoulder = Ctx.Kind == EHurlTackleKind::Shoulder;
	const bool bStick = !bShoulder;
	LogTackleAttempt(Initiator, Ctx, Result, TEXT(""));
	if (bOnCarrier && IsBeAPro())
	{
		RecordProTackle(Initiator, Opponent, Result.Outcome);
	}
	const FVector Toward = (Opponent.GetActorLocation() - Initiator.GetActorLocation()).GetSafeNormal2D();
	const FVector Sideways = FVector::CrossProduct(FVector::UpVector, Toward);
	const FVector At = Opponent.GetActorLocation();
	HurlPlaytest::FMatchStats* Stats = UHurlPlaytestSim::ActiveStats(GetWorld());
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		Audio->PlayTackleFeedback(Result.Outcome, bStick, Result.bStickContact, At);
	}
	const auto ShoulderMarks = [this, &Opponent, &Initiator, &Toward]()
	{
		if (!Pitch)
		{
			return;
		}
		const FVector FootAt = Opponent.GetActorLocation() - FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight - 4.0);
		if (Pitch->GetLiveProps())
		{
			Pitch->GetLiveProps()->SpawnTurfBurst(FootAt, (Toward + FVector(0.0, 0.0, 0.45)).GetSafeNormal(), 12);
		}
		if (Pitch->GetTurfShells())
		{
			Pitch->GetTurfShells()->StampTurfMark(FootAt, Toward.Rotation().Yaw, 1.15f);
		}
		Opponent.AddKitWear(0.16f, 0.18f, 0.05f);
		Initiator.AddKitWear(0.10f, 0.12f, 0.04f);
	};

	switch (Result.Outcome)
	{
	case EHurlTackleOutcome::Won:
	{
		if (Stats && bOnCarrier)
		{
			++Stats->TacklesWon;
		}
		const FVector Profile = Ctx.Kind == EHurlTackleKind::Flick ? Tackle.FlickBallVelocity
			: Ctx.Kind == EHurlTackleKind::Hook ? Tackle.HookBallVelocity
			: Ctx.Kind == EHurlTackleKind::Block ? Tackle.BlockBallVelocity : Tackle.ShoulderBallVelocity;
		Sliotar->MarkTouch(Initiator);
		Sliotar->KnockLoose(Sliotar->GetActorLocation(), Toward * Profile.X + Sideways * Profile.Y + FVector(0.0, 0.0, Profile.Z), &Initiator);
		Opponent.ReceiveContact(Toward * (bShoulder ? Tackle.ShoulderImpulseCmS : Tackle.StickImpulseCmS),
			bShoulder ? Tackle.ShoulderWonRecoverySec : Tackle.StickWonRecoverySec);
		// The tackler commits briefly to the follow-through instead of vacuum-stealing on frame 1.
		Initiator.CommitAfterTackle(Tackle.TacklerFollowThroughSec);
		Initiator.GetCharacterMovement()->AddImpulse(-Toward * Tackle.FollowThroughPushCmS, true);
		if (bShoulder)
		{
			ShoulderMarks();
			Initiator.PlayTackleClip(EHurlerClip::ShoulderCharge);
		}
		if (Initiator.IsHome())
		{
			++MatchState->Contest.Tackles;
			MatchState->Contest.Shoulders += bShoulder ? 1 : 0;
		}
		else
		{
			NotifyPlayer(TEXT("Tackled! The sliotar is loose."));
		}
		if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
		{
			Replay->NotifyReplayEvent(EHurlReplayEventType::Tackle);
		}
		Initiator.ShowCue(Ctx.Kind == EHurlTackleKind::Flick ? TEXT("Flicked off the bas. Sliotar loose!")
			: Ctx.Kind == EHurlTackleKind::Hook ? TEXT("Hooked! The strike is stopped.")
			: Ctx.Kind == EHurlTackleKind::Block ? TEXT("Blocked! Chase the loose sliotar.") : TEXT("Shoulder won. Sliotar loose!"));
		break;
	}
	case EHurlTackleOutcome::Foul:
	{
		if (Stats)
		{
			++Stats->TackleFouls;
		}
		const TCHAR* Reason = UHurlTackleTuning::GetFoulReason(Result.Foul);
		Opponent.ReceiveContact(Toward * (bShoulder ? Tackle.ShoulderImpulseCmS : Tackle.StickImpulseCmS), Tackle.BrushRecoverySec);
		Initiator.PlayTackleClip(EHurlerClip::Nudge);
		if (IsMatch())
		{
			AwardMatchFoul(Initiator, Opponent.GetActorLocation(), Reason, true);
			auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
			if (Replay && Replay->AreTackleReplaysEnabled())
			{
				Replay->TriggerTackleReplay(At, FString(Reason).ToUpper());
			}
		}
		else if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
		{
			Audio->PlayWhistle(false, false);
		}
		Initiator.ShowCue(*FString::Printf(TEXT("Foul: %s."), Reason));
		if (!Initiator.IsHome())
		{
			NotifyPlayer(*FString::Printf(TEXT("Foul on you: %s. Free."), Reason));
		}
		break;
	}
	case EHurlTackleOutcome::OffBalance:
		Opponent.ReceiveContact(Toward * Tackle.ShoulderImpulseCmS, Tackle.OffBalanceRecoverySec);
		ShoulderMarks();
		Initiator.PlayTackleClip(EHurlerClip::ShoulderCharge);
		MatchState->Contest.Shoulders += Initiator.IsHome() ? 1 : 0;
		Initiator.ShowCue(bOnCarrier ? TEXT("Shoulder won. Space to play.") : TEXT("Shoulder won. Knocked him off the ball."));
		break;
	case EHurlTackleOutcome::Nudge:
		Opponent.ReceiveContact(Toward * Tackle.NudgeImpulseCmS, Tackle.BrushRecoverySec);
		MatchState->Contest.Nudges += Initiator.IsHome() ? 1 : 0;
		Initiator.ShowCue(TEXT("Nudge. No change of possession."));
		break;
	case EHurlTackleOutcome::Shielded:
		Initiator.ShowCue(TEXT("Shielded. Try the open side."));
		break;
	default:
		// A whiff: the tackler over-reaches; a failed block in front of the striker can take the swing.
		Initiator.CommitAfterTackle(Tackle.WhiffRecoverySec);
		Initiator.PlayTackleClip(EHurlerClip::StumbleRecover);
		if (Result.bTacklerStruck)
		{
			Initiator.ReceiveContact(-Toward * Tackle.StickImpulseCmS, Tackle.StruckRecoverySec);
		}
		Initiator.ShowCue(Ctx.Kind == EHurlTackleKind::StickAtHand ? TEXT("No tackle: the sliotar is in his hand. Shoulder or press.")
			: Result.bTacklerStruck ? TEXT("Late block. You took the swing.")
			: Ctx.Kind == EHurlTackleKind::None ? TEXT("Missed.") : *FString::Printf(TEXT("Missed the %s."), *FString(UHurlTackleTuning::GetKindName(Ctx.Kind)).ToLower()));
		break;
	}
}

double AHurlingPracticeMode::GetNearestOpponentDistanceCm(const AHurlingPlayer& Player, const FVector& From) const
{
	double Best = TNumericLimits<double>::Max();
	const auto Consider = [&Best, &From, &Player](const AHurlingPlayer* Other)
	{
		if (IsValid(Other) && Other != &Player && Other->IsHome() != Player.IsHome())
		{
			Best = FMath::Min(Best, FVector::Dist2D(Other->GetActorLocation(), From));
		}
	};
	if (IsMatch())
	{
		for (const AHurlingPlayer* Other : GetMatchTeam(!Player.IsHome()))
		{
			Consider(Other);
		}
		return Best;
	}
	Consider(Captain);
	Consider(Teammate);
	Consider(Keeper);
	for (const AHurlingPlayer* Defender : Defenders)
	{
		Consider(Defender);
	}
	return Best;
}

EHurlTackleBallState AHurlingPracticeMode::GetBallTackleState() const
{
	if (const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr)
	{
		return Carrier->GetTackleBallState();
	}
	return Sliotar && (Sliotar->GetState() == ESliotarState::Pass || Sliotar->GetState() == ESliotarState::Shot)
		? EHurlTackleBallState::Airborne : EHurlTackleBallState::Loose;
}

AHurlingPlayer* AHurlingPracticeMode::FindChallengedOpponent(const AHurlingPlayer& Initiator, double Reach) const
{
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	AHurlingPlayer* Best = nullptr;
	double BestDistance = Reach;
	const auto Consider = [&](AHurlingPlayer* Other)
	{
		if (!IsValid(Other) || Other->IsHome() == Initiator.IsHome())
		{
			return;
		}
		const FVector Offset = Other->GetActorLocation() - Initiator.GetActorLocation();
		const double Distance = Offset.Size2D();
		if (Distance <= BestDistance && FVector::DotProduct(Initiator.GetActorForwardVector(), Offset.GetSafeNormal2D()) >= Tackle.MinFacingDot)
		{
			BestDistance = Distance;
			Best = Other;
		}
	};
	if (IsMatch())
	{
		for (AHurlingPlayer* Other : GetMatchTeam(!Initiator.IsHome()))
		{
			Consider(Other);
		}
		return Best;
	}
	Consider(Captain);
	Consider(Teammate);
	Consider(Keeper);
	for (AHurlingPlayer* Defender : Defenders)
	{
		Consider(Defender);
	}
	return Best;
}

bool AHurlingPracticeMode::ContestFlight(const FVector& Previous, const FVector& Current)
{
	using namespace HurlingPractice;
	const AHurlingPlayer* Sender = Sliotar->GetLauncher();
	if (!IsContactDrill() || IsPlayStopped() || !Sender
		|| (Sliotar->GetState() == ESliotarState::Shot && Sliotar->GetLastShot().Result != EResult::Unresolved))
	{
		return false;
	}
	const FVector Step = Current - Previous;
	const FVector Inbound = -Step.GetSafeNormal2D();
	AHurlingPlayer* Receiver = Sliotar->GetReceiver();
	TOptional<double> First;
	if (Receiver)
	{
		const bool bLeaping = Receiver->IsHighFieldLeaping();
		const FVector CatchCentre = Receiver->GetActorLocation() + FVector(0, 0, bLeaping ? 96.0 : 26.0);
		const double CatchRadius = bLeaping ? 126.0 : 108.0;
		const double CeilingZ = bLeaping ? HighFieldCeilingZ : StandingCatchCeilingZ;
		First = FlightEntry(Previous, Step, CatchCentre, CatchRadius);
		if (First)
		{
			const FVector HitAt = Previous + Step * *First;
			if (HitAt.Z > CeilingZ || !CanPlayPuckOut(*Receiver, HitAt))
			{
				First.Reset();
			}
		}
	}
	// Allow any other actively high-fielding (leaping) hurler to pluck a high airborne pass out of the sky!
	if (!First && Sliotar->GetState() == ESliotarState::Pass)
	{
		const auto TryLeapContest = [&](AHurlingPlayer* Candidate)
		{
			if (!IsValid(Candidate) || Candidate == Sender || Candidate->IsKeeper() || !Candidate->IsHighFieldLeaping())
			{
				return;
			}
			const TOptional<double> LeapHit = FlightEntry(Previous, Step, Candidate->GetActorLocation() + FVector(0, 0, 96.0), 124.0);
			if (LeapHit && (!First || *LeapHit < *First))
			{
				const FVector HitAt = Previous + Step * *LeapHit;
				if (HitAt.Z <= HighFieldCeilingZ && CanPlayPuckOut(*Candidate, HitAt))
				{
					First = LeapHit;
					Receiver = Candidate;
				}
			}
		};
		if (IsMatch())
		{
			for (bool bSide : {true, false})
			{
				for (AHurlingPlayer* Candidate : GetMatchTeam(bSide)) { TryLeapContest(Candidate); }
			}
		}
		else
		{
			TryLeapContest(Captain);
			TryLeapContest(Teammate);
			for (AHurlingPlayer* Defender : Defenders) { TryLeapContest(Defender); }
		}
	}
	AHurlingPlayer* Blocker = nullptr;

	const auto CheckBlock = [&Previous, &Step, &Inbound, &First, &Blocker](AHurlingPlayer* Candidate)
	{
		if (!IsValid(Candidate) || !Candidate->IsGuarding()
			|| FVector::DotProduct(Inbound, Candidate->GetActorForwardVector()) < .23)
		{
			return;
		}
		const FVector Reach = Candidate->GetActorLocation() + Candidate->GetActorForwardVector() * 38 + FVector(0, 0, 46);
		const TOptional<double> Hit = FlightEntry(Previous, Step, Reach, 105);
		if (Hit.IsSet() && (!First.IsSet() || *Hit <= *First))
		{
			First = Hit;
			Blocker = Candidate;
		}
	};
	if (IsMatch())
	{
		for (AHurlingPlayer* Candidate : GetMatchTeam(!Sender->IsHome()))
		{
			if (Candidate && !Candidate->IsKeeper())
			{
				CheckBlock(Candidate);
			}
		}
	}
	else if (Sender->IsHome())
	{
		for (AHurlingPlayer* Defender : Defenders)
		{
			CheckBlock(Defender);
		}
	}
	else
	{
		CheckBlock(Captain);
		CheckBlock(Teammate);
	}
	AHurlingPlayer* ShotKeeper = GetDefendingKeeper(*Sender);
	const double Attack = Sender->AttackEnd();
	if (IsValid(ShotKeeper) && Sliotar->GetState() == ESliotarState::Shot && Step.X * Attack > 0
		&& KeeperRead.bOpen && KeeperRead.Keeper.Get() == ShotKeeper)
	{
		// The save is decided where the shot crosses the keeper's plane, from his set position, reaction and reach.
		const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
		const double PlaneX = ShotKeeper->GetActorLocation().X - Strike.KeeperPlaneOffsetCm * Attack;
		const double Before = (Previous.X - PlaneX) * Attack;
		const double After = (Current.X - PlaneX) * Attack;
		if (Before < 0.0 && After >= 0.0)
		{
			const double Alpha = Before / (Before - After);
			const FVector Hit = Previous + Step * Alpha;
			if (Hit.X * Attack < GoalLine && FMath::Abs(Hit.Y) <= GoalHalfWidth + Strike.KeeperOutsidePostCm
				&& (!First.IsSet() || Alpha < *First))
			{
				KeeperRead.bOpen = false;
				const double CrossedAt = GetWorld()->GetTimeSeconds() - (1.0 - Alpha) * GetWorld()->GetDeltaSeconds();
				FHurlKeeperSaveInput Read;
				Read.KeeperSkill = GetStrikeSkillFactor();
				Read.ArrivalSec = static_cast<float>(FMath::Max(0.0, CrossedAt - KeeperRead.StruckAt));
				Read.LateralCm = static_cast<float>(FMath::Abs(Hit.Y - KeeperRead.KeeperY));
				Read.HeightCm = static_cast<float>(Hit.Z);
				Read.SpeedMS = static_cast<float>(Sliotar->GetFlightVelocity().Size() / 100.0);
				const FHurlKeeperSaveEval Eval = Strike.EvaluateKeeperSave(Read);
				const bool bSaved = MatchAIRng.GetFraction() < Eval.SaveChance;
				const double Side = Hit.Y < ShotKeeper->GetActorLocation().Y ? -1.0 : 1.0;
				if (bSaved)
				{
					ShotKeeper->ReactToSave(Hit, Side);
					Sliotar->MarkTouch(*ShotKeeper);
					Sliotar->ParryShot(Hit, FVector(-510 * Attack, Side * 570, 190));
					NotifyPlayer(TEXT("Keeper saved it. Follow the rebound."));
					return true;
				}
				if (Read.LateralCm < Eval.MaxReachCm + Strike.BeatenDiveMarginCm && Read.HeightCm <= Strike.MaxReachHeightCm)
				{
					ShotKeeper->ReactToSave(Hit, Side);
				}
			}
		}
	}
	if (Blocker)
	{
		MatchState->PuckOutOrigin.Reset();
		Sliotar->MarkTouch(*Blocker);
		Blocker->NotifyHookAttempt(false);
		if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
		{
			Audio->PlayHurleyHook(Previous + Step * *First);
		}
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Inbound);
		const FVector Hit = Previous + Step * *First;
		Sliotar->KnockLoose(Hit, Inbound * 320.0 + Side * 530.0 + FVector(0, 0, 160));
		if (Blocker->IsHome())
		{
			++MatchState->Contest.Blocks;
		}
		NotifyPlayer(Blocker->IsHome() ? TEXT("Blocked! Chase the loose sliotar.") : TEXT("A defender got a hurley on it."));
		return true;
	}
	if (Receiver && First.IsSet())
	{
		const FVector CatchAt = Previous + Step * *First;
		const bool bWasLeaping = Receiver->IsHighFieldLeaping();
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			Stats->EndPass(CatchAt, Receiver->IsHome());
		}
		Sliotar->GiveTo(*Receiver);
		Receiver->NotifyPassCatch(bWasLeaping, CatchAt);
		++MatchState->Contest.Links;
		OnCollection(*Receiver, EHurlReceptionKind::CleanCatch, /*bArrivedInAir=*/true, static_cast<float>(CatchAt.Z));
		if (Receiver->IsHome())
		{
			Receiver->ShowCue(TEXT("Pass received. You're on the ball."));
			if (auto* PC = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>())
			{
				PC->CompleteReception(*Receiver);
			}
		}
		return true;
	}
	return false;
}

void AHurlingPracticeMode::TickSupport(AHurlingPlayer& Runner, const AHurlingPlayer& Controlled, float DeltaSeconds)
{
	if (IsPlannedRunActive(Runner))
	{
		TickPlannedRun(Runner, DeltaSeconds);
		return;
	}
	if (Sliotar->GetReceiver() == &Runner)
	{
		Runner.GuideTo(PassRunTarget, .88f, false, DeltaSeconds);
		return;
	}
	const FVector Ball = Sliotar->GetActorLocation();
	if (Sliotar->GetState() == ESliotarState::Loose
		&& FVector::Dist2D(Runner.GetActorLocation(), Ball) + 145 < FVector::Dist2D(Controlled.GetActorLocation(), Ball))
	{
		Runner.GuideTo(OnPitch(Ball), .87f, false, DeltaSeconds);
		return;
	}
	const FVector Position = Controlled.GetActorLocation();
	const FVector Width(800, Position.Y < -300 ? 680 : -680, 0);
	Runner.GuideTo(OnPitch(Position + Width), .81f, false, DeltaSeconds);
}

AHurlingPlayer* AHurlingPracticeMode::ClosestDefender(const FVector& Position, const FVector& Facing, const AHurlingPlayer* Preferred) const
{
	AHurlingPlayer* Closest = nullptr;
	double Best = TNumericLimits<double>::Max();
	for (AHurlingPlayer* Defender : Defenders)
	{
		if (IsValid(Defender))
		{
			const FVector Offset = Defender->GetActorLocation() - Position;
			const double Distance = Offset.Size2D() + (Preferred && Defender != Preferred ? 120.0 : 0.0);
			if (Distance < Best && (Facing.IsNearlyZero() || FVector::DotProduct(Offset.GetSafeNormal2D(), Facing) >= .20))
			{
				Closest = Defender;
				Best = Distance;
			}
		}
	}
	return Closest;
}

void AHurlingPracticeMode::TickDefenders(float DeltaSeconds)
{
	using namespace HurlingPractice;
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const FVector Ball = Sliotar->GetActorLocation();
	const ESliotarState BallState = Sliotar->GetState();
	const bool bHomeCarry = Carrier && Carrier->IsHome();
	const bool bLoose = BallState == ESliotarState::Loose && Ball.X < GoalLine && !IsKeeperPickupArea(Ball);
	const bool bIncoming = Sliotar->GetLauncher() && Sliotar->GetLauncher()->IsHome()
		&& (BallState == ESliotarState::Pass || (BallState == ESliotarState::Shot && Sliotar->GetLastShot().Result == EResult::Unresolved));
	AHurlingPlayer* Press = (bHomeCarry || bLoose) ? ClosestDefender(Ball, FVector::ZeroVector, PressingDefender.Get()) : nullptr;
	if (PressingDefender.Get() != Press)
	{
		if (AHurlingPlayer* Previous = PressingDefender.Get())
		{
			Previous->ResetAITackle();
		}
		PressingDefender = Press;
	}

	for (int32 Index = 0; Index < Defenders.Num(); ++Index)
	{
		AHurlingPlayer* Defender = Defenders[Index];
		if (!IsValid(Defender))
		{
			continue;
		}
		if (Defender == Carrier)
		{
			const FVector Position = Defender->GetActorLocation();
			const double SettleX = FMath::Min(Position.X, StartX + 365);
			Defender->GuideTo(FVector(SettleX, Position.Y, 0), RivalCarryTime < ClearanceWarning ? .56f : 0.f, false, DeltaSeconds);
			if (RivalCarryTime >= ClearanceStart)
			{
				Defender->ClearToward(Position - FVector(2850, 0, 0));
			}
		}
		else if (Defender == Press && bHomeCarry)
		{
			const FVector CarrierPosition = Carrier->GetActorLocation();
			const FVector ToGoal = (FVector(GoalLine, 0, 0) - CarrierPosition).GetSafeNormal2D();
			const double Gap = FVector::Dist2D(Defender->GetActorLocation(), CarrierPosition);
			Defender->GuideTo(OnPitch(CarrierPosition + ToGoal * (Gap < 550 ? 133.0 : 265.0)), .93f, Gap < 460, DeltaSeconds);
			// Phase 6: the drill defender tackles by the same ball-state rules as the match AI (no stick on the hand).
			const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
			Defender->TickAITackle(*Carrier, DeltaSeconds, AITuning.GetPreset(MatchState->MatchOptions.Difficulty), MatchAIRng);
		}
		else if (Defender == Press && bLoose)
		{
			Defender->GuideTo(OnPitch(Ball), .87f, false, DeltaSeconds);
		}
		else
		{
			// Cover stays staggered behind the press; the outer players keep their lanes.
			const FVector2D Mark = DefenderMarks[Index];
			const double Depth = FMath::Clamp(Ball.X + 760.0, Mark.X - 1010.0, GoalLine - 460.0);
			const double Drift = FMath::Clamp(Ball.Y * .30, -520.0, 520.0);
			Defender->GuideTo(FVector(Depth, Mark.Y + Drift, 0), .76f, bHomeCarry || bIncoming, DeltaSeconds);
		}
	}
}

void AHurlingPracticeMode::TickKeeper(float DeltaSeconds)
{
	using namespace HurlingPractice;
	const FVector Ball = Sliotar->GetActorLocation();
	const FVector Position = Keeper->GetActorLocation();
	if (Keeper->HasSliotar())
	{
		KeeperShotAge = 0.f;
		Keeper->GuideTo(Position, 0.f, false, DeltaSeconds);
		if (RivalCarryTime >= ClearanceStart)
		{
			Keeper->ClearToward(Position - FVector(3000, 0, 0));
		}
		return;
	}

	double Depth = KeeperLine - FMath::GetMappedRangeValueClamped(FVector2D(650, 1700), FVector2D(165, 0), GoalLine - Ball.X);
	double Cover = Ball.Y * .63;
	const bool bShot = Sliotar->GetState() == ESliotarState::Shot && Sliotar->GetLastShot().Result == EResult::Unresolved;
	if (bShot)
	{
		if (KeeperShotAge == 0.f)
		{
			KeeperSetY = Position.Y;
		}
		KeeperShotAge += DeltaSeconds;
		Cover = KeeperSetY;
		Depth = Position.X;
		const FVector Velocity = Sliotar->GetFlightVelocity();
		const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
		if (KeeperShotAge >= Strike.ComputeKeeperReactionSec(GetStrikeSkillFactor()) && Velocity.X > 450)
		{
			const double Arrival = (Position.X - Ball.X) / Velocity.X;
			if (Arrival > 0.0)
			{
				const double Height = Ball.Z + Velocity.Z * Arrival + .5 * GetWorld()->GetGravityZ() * FMath::Square(Arrival);
				if (Height <= CrossbarHeight)
				{
					const double Lane = Ball.Y + Velocity.Y * Arrival;
					// Limit the correction once the strike is away, so the open corner still matters.
					Cover += FMath::Clamp(Lane - KeeperSetY, -static_cast<double>(Strike.KeeperLaneCorrectionCm),
						static_cast<double>(Strike.KeeperLaneCorrectionCm));
				}
			}
		}
	}
	else
	{
		KeeperShotAge = 0.f;
		if (Sliotar->GetState() == ESliotarState::Loose && IsKeeperPickupArea(Ball))
		{
			Depth = FMath::Min(Ball.X, KeeperLine);
			Cover = Ball.Y;
		}
	}
	Keeper->GuideTo(FVector(Depth, FMath::Clamp(Cover, -KeeperMaxWidth, KeeperMaxWidth), 0), .88f, true, DeltaSeconds);
}

bool AHurlingPracticeMode::TickFirstTouch(float DeltaSeconds, const AHurlingPlayer& Controlled)
{
	using namespace HurlingPractice;
	if (MatchState->RepResult)
	{
		return false;
	}
	bRepStarted = bRepStarted || !Controlled.GetVelocity().IsNearlyZero(10) || Sliotar->IsInPossession();
	if (!bRepStarted)
	{
		return false;
	}

	MatchState->RepTimeLeft = FMath::Max(0.f, MatchState->RepTimeLeft - DeltaSeconds);
	const EResult Shot = Sliotar->GetLastShot().Result;
	const FVector Ball = Sliotar->GetActorLocation();
	const auto* Sender = Sliotar->GetLauncher();
	if (Shot == EResult::Goal || Shot == EResult::Point)
	{
		MatchState->RepResult = Shot == EResult::Goal ? TEXT("GOAL") : TEXT("POINT");
	}
	else if (Sender && !Sender->IsHome() && Ball.X < FirstTouchX - 1000)
	{
		MatchState->RepResult = TEXT("RIVAL CLEARED");
	}
	else if (FMath::Abs(Ball.X) > GoalLine || FMath::Abs(Ball.Y) > Touchline || Ball.Z < -150)
	{
		MatchState->RepResult = TEXT("BALL OUT");
	}
	else if (MatchState->RepTimeLeft <= 0.f)
	{
		MatchState->RepResult = TEXT("TIME UP");
	}
	if (MatchState->RepResult)
	{
		return false;
	}

	const auto* Carrier = Sliotar->GetCarrier();
	const double Time = RepDuration - MatchState->RepTimeLeft;
	for (int32 Index = 0; Index < Defenders.Num(); ++Index)
	{
		AHurlingPlayer& Defender = *Defenders[Index];
		if (&Defender == Carrier)
		{
			const FVector Position = Defender.GetActorLocation();
			Defender.GuideTo(Position - FVector(700, 0, 0), .54f, false, DeltaSeconds);
			if (RivalCarryTime > 2.8f)
			{
				Defender.ClearToward(Position - FVector(2500, 0, 0));
			}
			continue;
		}
		const double Sweep = .5 - .5 * FMath::Cos(Time * (Index == 0 ? .85 : .58));
		const FVector Route = Index == 0 ? FVector(FirstTouchX + 720 - 540 * Sweep, 330 - 350 * Sweep, 0)
			: FVector(FirstTouchX + 1530 - 750 * Sweep, -490 + 490 * Sweep, 0);
		Defender.GuideTo(Route, .76f, FVector::DistSquared2D(Route, Ball) < FMath::Square(360.0), DeltaSeconds);
		if (Carrier && Carrier->IsHome())
		{
			// Phase 6: the same ball-state rules as the match AI.
			const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
			Defender.TickAITackle(*Carrier, DeltaSeconds, AITuning.GetPreset(MatchState->MatchOptions.Difficulty), MatchAIRng);
		}
		else
		{
			Defender.ResetAITackle();
		}
	}
	return true;
}

void AHurlingPracticeMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	MatchState->ScoreBannerRemaining = FMath::Max(0.f, MatchState->ScoreBannerRemaining - DeltaSeconds);
	if (IsMatch())
	{
		TickMatch(DeltaSeconds);
		return;
	}
	if (!IsContactDrill() || !IsValid(Teammate) || !IsValid(Keeper) || !Sliotar)
	{
		return;
	}
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const AHurlingPlayer* Controlled = Controller ? Cast<AHurlingPlayer>(Controller->GetPawn()) : nullptr;
	if (Controlled)
	{
		const AHurlingPlayer* Carrier = Sliotar->GetCarrier();
		RivalCarryTime = Carrier && !Carrier->IsHome() ? RivalCarryTime + DeltaSeconds : 0.f;
		if (IsFirstTouchDrill() && !TickFirstTouch(DeltaSeconds, *Controlled))
		{
			return;
		}
		if (AHurlingPlayer* Runner = GetTeammate(*Controlled))
		{
			TickSupport(*Runner, *Controlled, DeltaSeconds);
		}
		bRepEngaged = bRepEngaged || Carrier != Captain
			|| FVector::DistSquared2D(Captain->GetActorLocation(), HurlingPractice::StartTransform().GetLocation()) > FMath::Square(60.0);
		if (bRepEngaged && !IsFirstTouchDrill())
		{
			TickDefenders(DeltaSeconds);
		}
		TickKeeper(DeltaSeconds);
	}
}
