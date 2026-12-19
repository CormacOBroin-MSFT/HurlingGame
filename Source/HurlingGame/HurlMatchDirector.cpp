#include "HurlMatchDirector.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "HurlerMotionTable.h"
#include "HurlAITuning.h"
#include "HurlBeAProTuning.h"
#include "HurlCameraTuning.h"
#include "HurlDeadBallCameraRig.h"
#include "HurlDrillDirector.h"
#include "HurlMatchRules.h"
#include "HurlModeShared.h"
#include "HurlPlayResolver.h"
#include "HurlPlayerCameraManager.h"
#include "HurlPlaytestSim.h"
#include "HurlProDirector.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSidelineCast.h"
#include "HurlingSliotar.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfShellActor.h"
#include "Kismet/GameplayStatics.h"
#include "MatchCameraDirector.h"
#include "SliotarStateComponent.h"
#include "Sound/SoundBase.h"

namespace
{
	using namespace HurlingPractice;
	using namespace HurlingMatch;

	using HurlMatchRules::InsidePitch;
	using HurlModeShared::AtMark;
}

void UHurlMatchDirector::RecordMatchShot(const AHurlingPlayer& Player)
{
	if (IsMatch() && !IsPlayStopped())
	{
		++(Player.IsHome() ? MatchState->HomeScore : MatchState->AwayScore).Attempts;
	}
}

bool UHurlMatchDirector::StartSimMatch(float SimHalfSeconds, const FVector2D& ThrowInOffset, int32 Seed)
{
	auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	if (!Controller || !Cast<AHurlPlayerCameraManager>(Controller->PlayerCameraManager)
		|| !Sliotar || MatchState->HomeTeam.Num() != TeamSize || MatchState->AwayTeam.Num() != TeamSize)
	{
		return false;
	}
	if (!MatchState->PreSimHalfLength)
	{
		MatchState->PreSimHalfLength = MatchState->MatchHalfLength;
		Controller->SetSimulationSpectator(true);
	}
	MatchState->MatchHalfLength = SimHalfSeconds;
	SimThrowIn = ThrowInOffset;
	SetMatchSeed(Seed);
	MatchState->SimMatchStart = GetWorld()->GetTimeSeconds();
	ResetMatch(*Controller);
	return true;
}

void UHurlMatchDirector::StopSimMatch()
{
	if (MatchState->PreSimHalfLength)
	{
		MatchState->MatchHalfLength = *MatchState->PreSimHalfLength;
		MatchState->PreSimHalfLength.Reset();
		if (auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>())
		{
			Controller->SetSimulationSpectator(false);
		}
	}
}

bool UHurlMatchDirector::SpawnMatchPlayers()
{
	if (MatchState->HomeTeam.Num() == TeamSize && MatchState->AwayTeam.Num() == TeamSize)
	{
		return true;
	}
	for (const bool bHome : {true, false})
	{
		auto& Team = bHome ? MatchState->HomeTeam : MatchState->AwayTeam;
		const double Attack = bHome ? 1.0 : -1.0;
		for (int32 Index = 0; Index < TeamSize; ++Index)
		{
			const EHurlerRole HurlerRole = Index == 0 ? (bHome ? EHurlerRole::HomeKeeper : EHurlerRole::Keeper)
				: (bHome ? EHurlerRole::Support : EHurlerRole::Visitor);
			AHurlingPlayer* Player = bHome && Index == 10 ? GetCaptain()
				: SpawnHurler(AtMark(Formation(Index, Attack), Attack), HurlerRole, Index + 1);
			if (!IsValid(Player))
			{
				UE_LOG(LogHurlingGame, Error, TEXT("Could not fill %s match shirt %d."), bHome ? TEXT("home") : TEXT("away"), Index + 1);
				DestroyOtherPlayers();
				return false;
			}
			Player->SetMatchClub(MatchState->MatchOptions.ClubIndex(bHome));
			Team.Add(Player);
		}
	}
	return true;
}

void UHurlMatchDirector::ResetMatch(AHurlingPracticeController& Controller)
{
	// The cleared score and the new throw-in stoppage are published together, once everything is in place.
	FHurlPhaseBatch Transition(MatchState);
	AIRng().Initialize(MatchSeed());
	MatchState->ResetScores();
	MatchState->MatchHalf = 1;
	MatchState->MatchTimeLeft = MatchState->MatchHalfLength;
	MatchState->Contest = {};
	MatchState->RepResult = nullptr;
	SetPieceTime = 0.f;
	MatchState->PreviousCarryPosition = FVector::ZeroVector;
	PlayResolver->ResetForMatch();
	DrillDirector->ResetForMatch();
	Sliotar->ClearHistory();
	if (Sliotar->GetStateComponent())
	{
		Sliotar->GetStateComponent()->ResetState();
	}
	MatchState->ScoreBannerRemaining = 0.f;
	if (Pitch)
	{
		if (Pitch->GetSidelineCast())
		{
			const FClub& HomeClub = MatchState->MatchOptions.Club(true);
			const FClub& AwayClub = MatchState->MatchOptions.Club(false);
			Pitch->GetSidelineCast()->SetClubColors(HomeClub.Jersey, HomeClub.Trim, AwayClub.Jersey, AwayClub.Trim);
			Pitch->GetSidelineCast()->SetTrackedBall(Sliotar);
			Pitch->GetSidelineCast()->ResetSignals();
		}
		if (Pitch->GetLiveProps())
		{
			const FClub& HomeClub = MatchState->MatchOptions.Club(true);
			const FClub& AwayClub = MatchState->MatchOptions.Club(false);
			Pitch->GetLiveProps()->UpdateScoreboard(
				HomeClub.Name, HomeClub.Code, 0, 0, HomeClub.Jersey,
				AwayClub.Name, AwayClub.Code, 0, 0, AwayClub.Jersey,
				MatchState->MatchHalf, MatchState->MatchTimeLeft, MatchState->MatchHalfLength);
		}
		if (Pitch->GetTurfShells())
		{
			Pitch->GetTurfShells()->ClearTurfMarks();
		}
	}
	for (bool bHome : {true, false})
	{
		for (AHurlingPlayer* Hurler : GetMatchTeam(bHome))
		{
			if (IsValid(Hurler))
			{
				Hurler->ResetKitWear();
			}
		}
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
	{
		Replay->ResetBuffer();
	}
	if (auto* Director = GetWorld()->GetSubsystem<UMatchCameraDirector>())
	{
		Director->ResetDirector(true);
	}
	if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller.PlayerCameraManager))
	{
		CamMgr->ResetCameraRig();
	}
	ProDirector->ResetState();
	// Each mode opens on its saved camera: Broadcast in team play and the Pro camera in Be a Pro until one is chosen.
	Controller.ApplySavedCamera(IsBeAPro());
	PlaceMatchFormation(Controller);
	const UHurlAITuning& InitAITuning = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& InitAIPreset = InitAITuning.GetPreset(MatchState->MatchOptions.Difficulty);
	for (bool bHome : {true, false})
	{
		for (AHurlingPlayer* Hurler : GetMatchTeam(bHome))
		{
			if (IsValid(Hurler))
			{
				Hurler->ResetForNewMatch();
				Hurler->SeedInitialScanCooldown(AIRng().FRandRange(InitAITuning.InitialScanCooldownMinSec, InitAIPreset.ScanIntervalMaxSec));
			}
		}
	}
	Sliotar->PlaceLoose(FVector(0, 0, BallRadius));
	QueueMatchRestart(ERestart::ThrowIn, FVector::ZeroVector, true, TEXT("First half - win the throw-in"), 1.2f);
}

void UHurlMatchDirector::PlaceMatchFormation(AHurlingPracticeController& Controller)
{
	for (bool bHome : {true, false})
	{
		const double Attack = AttackEnd(bHome);
		const auto& Team = GetMatchTeam(bHome);
		for (int32 Index = 0; Index < Team.Num(); ++Index)
		{
			if (!Team[Index]->ResetAt(AtMark(Formation(Index, Attack), Attack)))
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("Could not reset match player %d at the throw-in."), Index + 1);
			}
		}
	}
	Controller.ClearReception();
	// Be a Pro keeps the human on his own hurler; team play starts on midfield (#8).
	AHurlingPlayer* Start = IsBeAPro() && GetProHurler() ? GetProHurler() : MatchState->HomeTeam[7].Get();
	Controller.SelectHurler(*Start, false);
}

void UHurlMatchDirector::QueueMatchRestart(ERestart Restart, const FVector& Place, bool bHome, FString Message, float Delay)
{
	FHurlPhaseBatch Transition(MatchState);
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
	{
		Stats->EndPass(Sliotar->GetActorLocation());
		Stats->EndShot();
		Stats->AbandonPossession();
	}
	MatchState->SetRestart(Restart);
	MatchState->RestartTime = Delay;
	MatchState->RestartAt = Place;
	MatchState->ReadySetPiece = ERestart::None;
	MatchState->SetPieceTaker.Reset();
	MatchState->GroundSetPiece.Reset();
	MatchState->PuckOutOrigin.Reset();
	MatchState->bHomeRestarts = bHome;
	MatchState->MatchMessage = MoveTemp(Message);
	HomeChaser.Reset();
	AwayChaser.Reset();
	PlayResolver->ClearPlannedRun();
	BeginMatchCarry(nullptr, EHurlPossessionStart::Caught);
	if (Restart == ERestart::Free || Restart == ERestart::Penalty || Restart == ERestart::Halftime || Restart == ERestart::FullTime)
	{
		if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
		{
			Audio->PlayWhistle(Restart == ERestart::FullTime, Restart == ERestart::Halftime || Restart == ERestart::Penalty);
		}
		else if (GetWhistleSound())
		{
			UGameplayStatics::PlaySound2D(&GetMode(), GetWhistleSound(), Restart == ERestart::FullTime ? .55f : .42f);
		}
	}
	if (Sliotar && Sliotar->GetStateComponent())
	{
		Sliotar->GetStateComponent()->NotifyWhistle(Restart, Place, bHome);
	}
}

void UHurlMatchDirector::TakeMatchRestart(AHurlingPracticeController& Controller)
{
	// Live is published only once the half, the clock and the set-piece taker are all in place.
	FHurlPhaseBatch Transition(MatchState);
	const ERestart Restart = MatchState->MatchRestart;
	FVector Location = HurlMatchRules::RestartPlace(Restart, MatchState->RestartAt);
	const bool bThrowIn = Restart == ERestart::ThrowIn || Restart == ERestart::Halftime;
	if (bThrowIn && MatchState->PreSimHalfLength)
	{
		Location.X += SimThrowIn.X;
		Location.Y += SimThrowIn.Y;
	}
	if (Restart == ERestart::Halftime)
	{
		MatchState->MatchHalf = 2;
		MatchState->MatchTimeLeft = MatchState->MatchHalfLength;
		PlaceMatchFormation(Controller);
	}
	Controller.ClearReception();
	AHurlingPlayer* Taker = nullptr;
	if (!bThrowIn)
	{
		Taker = Restart == ERestart::PuckOut ? GetMatchTeam(MatchState->bHomeRestarts)[0].Get() : PlayResolver->NearestMatchPlayer(MatchState->bHomeRestarts, Location);
		const double Attack = AttackEnd(MatchState->bHomeRestarts);
		const FVector Aim(Attack, Restart == ERestart::Sideline ? -.85 * FMath::Sign(Location.Y) : 0.0, 0);
		FTransform Stance(Aim.Rotation(), FVector(Location.X, Location.Y, CapsuleHalfHeight + 2.0));
		if (Taker && Restart != ERestart::PuckOut)
		{
			const auto* Anim = Cast<UHurlerAnimInstance>(Taker->GetMesh()->GetAnimInstance());
			if (Anim && Anim->HasClip(EHurlerClip::StrikeGroundStand))
			{
				const FVector Contact = HurlerMotion::ContactPoint(EHurlerClip::StrikeGroundStand, FVector(-42, 58, BallRadius));
				const FVector Offset = Stance.GetRotation().RotateVector(Taker->GetMesh()->GetRelativeTransform().TransformPosition(Contact));
				Stance.AddToTranslation(-FVector(Offset.X, Offset.Y, 0));
				MatchState->GroundSetPiece = FVector(Location.X, Location.Y, BallRadius);
			}
			else
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("Ground stroke missing: using a strike from the hand for this restart."));
			}
		}
		if (!Taker || !Taker->ResetAt(Stance))
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("No available hurler for the match restart; dropping the ball at the mark."));
			MatchState->GroundSetPiece.Reset();
			Taker = nullptr;
		}
	}
	MatchState->SetRestart(ERestart::None);
	ProDirector->NoteStoppageWithPassInFlight();
	Sliotar->PlaceLoose(FVector(Location.X, Location.Y, bThrowIn ? 195.0 : BallRadius));
	if (Taker)
	{
		MatchState->ReadySetPiece = Restart;
		MatchState->SetPieceTaker = Taker;
		if (IsBeAPro() && MatchState->bHomeRestarts)
		{
			// Be a Pro: the pro takes his own set piece; an AI teammate's goes after a short beat (time to call for it).
			const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
			SetPieceTime = Taker == GetProHurler() ? Pro.HumanTakerTimeoutSec : Pro.AITakerDelaySec;
		}
		else
		{
			SetPieceTime = MatchState->bHomeRestarts ? UHurlAITuning::GetDefault().SetPieceHomeTakerTimeoutSec : UHurlAITuning::GetDefault().SetPieceAwayTakerDelaySec;
		}
		Sliotar->GiveTo(*Taker);
		const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
		Taker->BeginAIReception(EHurlReceptionKind::SetPiece, GetWorld()->GetTimeSeconds(), false, false, 0.f,
			AITuning.GetPreset(MatchState->MatchOptions.Difficulty), AITuning);
		PrepareSetPiece(*Taker, Location);
		if (Sliotar->GetStateComponent())
		{
			Sliotar->GetStateComponent()->NotifyDeadBall(Restart, Location, MatchState->bHomeRestarts, Taker);
		}
	}
	else if (Sliotar && Sliotar->GetStateComponent())
	{
		Sliotar->GetStateComponent()->NotifyDeadBall(Restart, Location, MatchState->bHomeRestarts, nullptr);
	}
	if (!bThrowIn)
	{
		// Team play hands the human the home taker (or the nearest hurler); Be a Pro never leaves the pro.
		AHurlingPlayer* Next = IsBeAPro() ? GetProHurler() : MatchState->bHomeRestarts && Taker ? Taker : PlayResolver->NearestMatchPlayer(true, Location);
		if (Next)
		{
			Controller.SelectHurler(*Next, true);
		}
		// Step 6: Hard-cut to dedicated dead-ball ACineCameraActor for Free, 65, Sideline, and Penalty restarts,
		// and cleanly cut the live camera rig onto the keeper's puck-out setup at the stoppage restart.
		// PT P8b: in Be a Pro the dead-ball camera is only for the pro's own set piece; anyone else's keeps the camera on him.
		const bool bDeadBallCamera = !IsBeAPro() || (Taker && Taker == GetProHurler());
		if (bDeadBallCamera && (Restart == ERestart::Free || Restart == ERestart::SixtyFive || Restart == ERestart::Sideline || Restart == ERestart::Penalty))
		{
			if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller.PlayerCameraManager))
			{
				if (AHurlDeadBallCameraRig* Rig = CamMgr->GetOrCreateDeadBallRig())
				{
					Rig->ActivateForRestart(&Controller, Restart, Taker, Location, AttackEnd(MatchState->bHomeRestarts));
				}
			}
		}
		else if (Restart == ERestart::PuckOut)
		{
			if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller.PlayerCameraManager))
			{
				CamMgr->ResetCameraRig();
			}
		}
	}
	NotifyPlayer(*MatchState->MatchMessage);
}

void UHurlMatchDirector::PrepareSetPiece(const AHurlingPlayer& Taker, const FVector& Mark)
{
	const double Attack = Taker.AttackEnd();
	const double End = MatchState->ReadySetPiece == ERestart::PuckOut ? -Attack : Attack;
	for (bool bHome : {true, false})
	{
		const auto& Team = GetMatchTeam(bHome);
		for (int32 Index = 0; Index < Team.Num(); ++Index)
		{
			AHurlingPlayer* Other = Team[Index];
			if (Other == &Taker)
			{
				continue;
			}
			const FVector At = Other->GetActorLocation();
			FVector Target = At;
			if (MatchState->ReadySetPiece == ERestart::PuckOut || MatchState->ReadySetPiece == ERestart::Penalty)
			{
				if (MatchState->ReadySetPiece == ERestart::Penalty && Other->IsKeeper() && bHome != Taker.IsHome())
				{
					Target = FVector(GoalLine * End, 0, At.Z);
				}
				else if (At.X * End > GoalLine - TwentyMetreLine - 150.0)
				{
					Target.X = End * (GoalLine - TwentyMetreLine - (MatchState->ReadySetPiece == ERestart::Penalty ? 1450.0 : 210.0)
						- 82.0 * Index - 55.0 * int32(bHome));
				}
			}
			else
			{
				const double Space = (MatchState->ReadySetPiece == ERestart::Sideline ? 1300.0 : 2000.0) + 60.0;
				if (FVector::DistSquared2D(At, Mark) < FMath::Square(Space))
				{
					// Fan players into the pitch when a mark is close to a line rather than clamping them onto it.
					const FVector Infield = Mark.SizeSquared2D() > 25.0 ? (-Mark).GetSafeNormal2D() : FVector::ForwardVector;
					const double Angle = (Index - 7) * 7.0 + (bHome ? -4.0 : 4.0);
					Target = InsidePitch(Mark + Infield.RotateAngleAxis(Angle, FVector::UpVector) * (Space + 80.0 * int32(bHome)));
				}
			}
			if (!Target.Equals(At, 1.0) && !Other->ResetAt(AtMark(Target, Other->AttackEnd())))
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("Could not move shirt %d out of the set-piece space."), Other->GetShirtNumber());
			}
		}
	}
}

void UHurlMatchDirector::ReleaseMatchSetPiece(AHurlingPlayer& Player, const FVector& Origin)
{
	if (IsSetPieceTaker(Player))
	{
		const ERestart ReleasedRestart = MatchState->ReadySetPiece;
		if (MatchState->ReadySetPiece == ERestart::PuckOut)
		{
			MatchState->PuckOutOrigin = Origin;
		}
		MatchState->ReadySetPiece = ERestart::None;
		MatchState->SetPieceTaker.Reset();
		MatchState->GroundSetPiece.Reset();

		// Step 6: Blend smoothly (0.4-0.6 s) from dead-ball ACineCameraActor back to the broadcast rail camera.
		// On a Penalty, hold the fixed goal-mouth setup frame slightly longer via the blend so the strike enters frame.
		if (auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>())
		{
			if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller->PlayerCameraManager))
			{
				if (AHurlDeadBallCameraRig* Rig = CamMgr->GetOrCreateDeadBallRig())
				{
					const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
					const float BlendSec = ReleasedRestart == ERestart::Penalty
						? Tuning.DeadBallPenaltyBlendBackSec
						: Tuning.DeadBallBlendBackSec;
					Rig->BlendBackToBroadcast(Controller, Controller->GetCameraHurler(), BlendSec);
				}
			}
		}
	}
}

void UHurlMatchDirector::AwardMatchFoul(const AHurlingPlayer& Offender, const FVector& At, const TCHAR* Reason, bool bAggressive)
{
	if (IsProHurler(Offender))
	{
		++ProLedger().Stats.FoulsConceded;
	}
	const HurlMatchRules::FFoulDecision Foul = HurlMatchRules::DecideFoulRestart(Offender.AttackEnd(), At, bAggressive);
	QueueMatchRestart(Foul.Restart, Foul.Spot, !Offender.IsHome(),
		FString::Printf(TEXT("%s - %s %s"), Reason, MatchState->MatchOptions.Club(!Offender.IsHome()).Name,
			Foul.bPenalty ? TEXT("penalty") : TEXT("free")));
}

bool UHurlMatchDirector::CanCollectMatchBall(const AHurlingPlayer& Player) const
{
	if (!IsMatch())
	{
		return true;
	}
	const FVector Ball = Sliotar->GetActorLocation();
	return FMath::Abs(Ball.X) < GoalLine && FMath::Abs(Ball.Y) < Touchline && CanPlayPuckOut(Player, Ball)
		&& (Player.IsPlayerControlled() || Player.IsKeeper() || &Player == (Player.IsHome() ? HomeChaser.Get() : AwayChaser.Get())
			|| FVector::DistSquared2D(Ball, Player.GetActorLocation()) < FMath::Square(52.0));
}

void UHurlMatchDirector::BeginMatchCarry(AHurlingPlayer* Carrier, EHurlPossessionStart Start)
{
	MatchState->LastMatchCarrier = Carrier;
	MatchState->MatchCarry.Begin(Start, UHurlHandlingTuning::GetDefault().Rules);
	if (Carrier)
	{
		MatchState->PreviousCarryPosition = Carrier->GetActorLocation();
	}
}

void UHurlMatchDirector::ObserveMatchBall(const FVector& Previous, const FVector& Current)
{
	// A score and its restart are one transition: the score event, then the stoppage.
	FHurlPhaseBatch Transition(MatchState);
	if (IsPlayStopped() || GetReadySetPiece() != ERestart::None)
	{
		return;
	}
	const TOptional<FExit> Cross = CrossBoundary(Previous, Current);
	if (!Cross)
	{
		return;
	}
	const AHurlingPlayer* Touch = Sliotar->GetLastTouch();
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
	{
		Stats->EndPass(Cross->At);
	}
	using HurlMatchRules::EBoundaryKind;
	const HurlMatchRules::FBoundaryDecision Decision = HurlMatchRules::DecideBoundaryRestart(*Cross, AttackEnd(true),
		Touch != nullptr, Touch && Touch->IsHome(), Sliotar->IsInPossession(), Sliotar->WasHandPassed());
	const bool bAttackHome = Decision.bAttackHome;
	if (Decision.Kind == EBoundaryKind::Goal || Decision.Kind == EBoundaryKind::Point)
	{
		const bool bGoal = Decision.Kind == EBoundaryKind::Goal;
		MatchState->AddScore(bAttackHome, bGoal);
		if (IsBeAPro() && bAttackHome && Sliotar->GetLauncher() && Sliotar->GetLauncher() == GetProHurler())
		{
			++(bGoal ? ProLedger().Stats.Goals : ProLedger().Stats.Points);
			ProDirector->ClearPassPending();
		}
		Sliotar->AnnounceScore(bGoal, Cross->End);
		QueueMatchRestart(Decision.Restart, Decision.Place, Decision.bHomeRestarts,
			FString::Printf(TEXT("%s %s - %s puck-out"), MatchState->MatchOptions.Club(bAttackHome).Name,
				bGoal ? TEXT("goal") : TEXT("point"), MatchState->MatchOptions.Club(!bAttackHome).Name), Decision.Delay);
	}
	else if (Decision.Kind == EBoundaryKind::Sideline)
	{
		QueueMatchRestart(Decision.Restart, Decision.Place, Decision.bHomeRestarts,
			FString::Printf(TEXT("%s sideline cut"), MatchState->MatchOptions.Club(Decision.bHomeRestarts).Name), Decision.Delay);
	}
	else if (Decision.Kind == EBoundaryKind::SixtyFive)
	{
		QueueMatchRestart(Decision.Restart, Decision.Place, Decision.bHomeRestarts,
			FString::Printf(TEXT("%s 65"), MatchState->MatchOptions.Club(bAttackHome).Name), Decision.Delay);
	}
	else
	{
		if (Sliotar && Sliotar->GetStateComponent())
		{
			Sliotar->GetStateComponent()->NotifyWide(Cross->End);
		}
		if (Decision.bNearMiss)
		{
			if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
			{
				Audio->PlayNearMiss();
			}
		}
		QueueMatchRestart(Decision.Restart, Decision.Place, Decision.bHomeRestarts,
			Decision.Kind == EBoundaryKind::HandPassNoScore ? TEXT("No score from a hand pass")
				: FString::Printf(TEXT("Wide - %s puck-out"), MatchState->MatchOptions.Club(!bAttackHome).Name), Decision.Delay);
	}
}

void UHurlMatchDirector::TickActivity(float DeltaSeconds)
{
	LastTickFrame = GFrameCounter;
	if (auto* Sim = GetWorld()->GetSubsystem<UHurlPlaytestSim>(); Sim && Sim->Advance(GetMode()))
	{
		return;
	}
	auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	if (!Controller || !Sliotar || MatchState->HomeTeam.Num() != TeamSize || MatchState->AwayTeam.Num() != TeamSize)
	{
		return;
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
	{
		Replay->TickPendingScoreReplay(DeltaSeconds);
		if (Replay->IsPlayingReplay())
		{
			Replay->TickReplay(DeltaSeconds, Controller);
			return;
		}
		// Live match replay frames are captured post-movement / post-physics inside AHurlPlayerCameraManager::UpdateCamera.
	}
	ProDirector->TickControl(*Controller);
	if (Pitch && Pitch->GetLiveProps())
	{
		const FClub& HomeClub = MatchState->MatchOptions.Club(true);
		const FClub& AwayClub = MatchState->MatchOptions.Club(false);
		Pitch->GetLiveProps()->UpdateScoreboard(
			HomeClub.Name, HomeClub.Code, MatchState->HomeScore.Goals, MatchState->HomeScore.Points, HomeClub.Jersey,
			AwayClub.Name, AwayClub.Code, MatchState->AwayScore.Goals, MatchState->AwayScore.Points, AwayClub.Jersey,
			MatchState->MatchHalf, MatchState->MatchTimeLeft, MatchState->MatchHalfLength);
	}
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		const FVector BallLoc = Sliotar->GetActorLocation();
		float Tension = static_cast<float>(FMath::SmoothStep(GoalLine * 0.42, GoalLine * 0.94, FMath::Abs(BallLoc.X)));
		if (Sliotar->GetState() == ESliotarState::Shot)
		{
			Tension = FMath::Max(Tension, 0.92f);
		}
		Audio->UpdateCrowdTension(MatchState->MatchRestart == ERestart::None ? Tension : 0.f, DeltaSeconds);
	}
	if (MatchState->MatchRestart != ERestart::None)
	{
		if (MatchState->MatchRestart != ERestart::FullTime && (MatchState->RestartTime -= DeltaSeconds) <= 0.f)
		{
			TakeMatchRestart(*Controller);
		}
		return;
	}
	if (GetReadySetPiece() != ERestart::None)
	{
		AHurlingPlayer* Taker = MatchState->SetPieceTaker.Get();
		if ((SetPieceTime -= DeltaSeconds) <= 0.f)
		{
			Taker->CancelShotCharge();
			const double Attack = Taker->AttackEnd();
			const FVector At = Taker->GetActorLocation();
			const FVector TowardGoal = (FVector(GoalLine * Attack, 0, 0) - At).GetSafeNormal2D();
			const bool bPenalty = MatchState->ReadySetPiece == ERestart::Penalty;
			const bool bShoot = bPenalty || ((MatchState->ReadySetPiece == ERestart::Free || MatchState->ReadySetPiece == ERestart::SixtyFive)
				&& GoalLine - At.X * Attack < UHurlAITuning::GetDefault().SetPieceShotMaxRangeCm && TowardGoal.X * Attack > UHurlAITuning::GetDefault().SetPieceShotMinForwardDot);
			const float SetPiecePower = !bShoot ? 0.f : bPenalty ? UHurlAITuning::GetDefault().GoalShotPower
				: UHurlStrikeTuning::GetDefault().SolveAIPointPower(Sliotar->GetActorLocation(), TowardGoal, Attack,
					Taker->GetCurrentStrikeStance(), GetWorld()->GetGravityZ());
			if (!bShoot || !Taker->TryAIShot(TowardGoal, SetPiecePower, bPenalty))
			{
				const FVector Aim = FVector(Attack, -FMath::Clamp(At.Y / UHurlAITuning::GetDefault().SetPieceAimLateralSpanCm, -1.0, 1.0), 0).GetSafeNormal2D();
				if (!Taker->TryAIPass(Aim))
				{
					Taker->ClearToward(At + Aim * UHurlAITuning::GetDefault().SetPieceClearDistCm);
				}
			}
		}
		return;
	}

	if (!GetMode().IsMatchClockFrozenForTest())
	{
		MatchState->MatchTimeLeft = FMath::Max(0.f, MatchState->MatchTimeLeft - DeltaSeconds);
	}
	if (MatchState->MatchTimeLeft <= 0.f)
	{
		QueueMatchRestart(HurlMatchRules::HalfExpiryRestart(MatchState->MatchHalf), FVector::ZeroVector, true,
			MatchState->MatchHalf == 1 ? TEXT("HALF-TIME - switching ends")
			: MatchState->HomeScore.Total() == MatchState->AwayScore.Total() ? TEXT("FULL-TIME - draw")
			: FString::Printf(TEXT("FULL-TIME - %s win"), MatchState->MatchOptions.Club(MatchState->HomeScore.Total() > MatchState->AwayScore.Total()).Name), 3.f);
		return;
	}
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const FVector Ball = Sliotar->GetActorLocation();
	if (MatchState->PuckOutOrigin && FVector::DistSquared2D(Ball, *MatchState->PuckOutOrigin) >= FMath::Square(PuckOutDistance))
	{
		MatchState->PuckOutOrigin.Reset();
	}
	if (Carrier)
	{
		const FVector At = Carrier->GetActorLocation();
		const bool bSame = Carrier == MatchState->LastMatchCarrier;
		if (!bSame)
		{
			BeginMatchCarry(Carrier, EHurlPossessionStart::Caught);
		}
		// Once the shot is committed, its wind-up cannot spend the carry budget or waive a recatch.
		const bool bCountCarry = !Carrier->IsShotCommitted();
		const int32 ReturnsBefore = MatchState->MatchCarry.HandReturnsUsed;
		const ECarryFoul Foul = MatchState->MatchCarry.Advance(bSame && bCountCarry ? FVector::Dist2D(At, MatchState->PreviousCarryPosition) : 0.0,
			bCountCarry ? DeltaSeconds : 0.f,
			Sliotar->GetState() == ESliotarState::Carried && !Carrier->IsTossingSliotar());
		MatchState->PreviousCarryPosition = At;
		if (Foul == ECarryFoul::None && MatchState->MatchCarry.HandReturnsUsed > ReturnsBefore && MatchState->MatchCarry.ReturnsLeft() == 0)
		{
			Carrier->NotifyHandReturnsExhausted();
		}
		if (Foul != ECarryFoul::None)
		{
			if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
			{
				++Stats->HandlingFouls;
			}
			AwardMatchFoul(*Carrier, At, Foul == ECarryFoul::ThirdCatch ? TEXT("Third catch") : TEXT("Overcarrying"));
			return;
		}
	}
	else
	{
		BeginMatchCarry(nullptr, EHurlPossessionStart::Caught);
	}
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& AI = AITuning.GetPreset(MatchState->MatchOptions.Difficulty);
	const double NowSec = GetWorld()->GetTimeSeconds();

	// Phase 2.2: Periodic shoulder-check scans (with head-turn hook) for every AI hurler on both teams.
	for (const bool bSide : {true, false})
	{
		const auto& Squad = GetMatchTeam(bSide);
		for (AHurlingPlayer* Hurler : Squad)
		{
			if (IsValid(Hurler) && !Hurler->IsPlayerControlled())
			{
				Hurler->TickAIScan(DeltaSeconds, NowSec, Squad, AI, AITuning, AIRng());
			}
		}
	}

	if (Carrier && !Carrier->IsPlayerControlled()
		&& (Sliotar->GetState() == ESliotarState::Carried || Sliotar->GetState() == ESliotarState::Solo))
	{
		// If carrier acquired the ball outside OnCollection (e.g., direct GiveTo in a test), seed a clean reception.
		if (Carrier->GetAIReceptionState().Kind == EHurlReceptionKind::None)
		{
			const AHurlingPlayer* ImmediateOpp = PlayResolver->NearestMatchPlayer(!Carrier->IsHome(), Carrier->GetActorLocation(), nullptr, FVector::ZeroVector, true);
			const bool bUnderPress = ImmediateOpp
				&& FVector::DistSquared2D(Carrier->GetActorLocation(), ImmediateOpp->GetActorLocation())
					<= FMath::Square(static_cast<double>(AITuning.ControlPressureRadiusCm));
			Carrier->BeginAIReception(EHurlReceptionKind::CleanCatch, NowSec, bUnderPress, false, 0.f, AI, AITuning);
		}
		Carrier->TickAIReception(DeltaSeconds);
		FHurlAIReceptionState& Rec = Carrier->GetMutableAIReceptionState();

		const double Attack = Carrier->AttackEnd();
		const FVector Position = Carrier->GetActorLocation();
		const FVector CarrierFwd = Carrier->GetActorForwardVector().GetSafeNormal2D();
		const double Range = GoalLine - Position.X * Attack;
		const FVector AimGoal = (FVector(GoalLine * Attack, 0, 0) - Position).GetSafeNormal2D();
		const AHurlingPlayer* Pressure = PlayResolver->NearestMatchPlayer(!Carrier->IsHome(), Position, nullptr, FVector::ZeroVector, true);
		const double NearestOppCm = Pressure ? FVector::Dist2D(Position, Pressure->GetActorLocation()) : AITuning.NoOpponentDistanceCm;
		const bool bPressed = NearestOppCm < static_cast<double>(AI.PressRangeCm);
		const bool bClosePressure = NearestOppCm < static_cast<double>(AITuning.ClosePressureDistCm);
		const UHurlStrikeTuning& StrikeTuning = UHurlStrikeTuning::GetDefault();
		const auto PointPower = [&]()
		{
			return StrikeTuning.SolveAIPointPower(Position, AimGoal, Attack, Carrier->GetCurrentStrikeStance(), GetWorld()->GetGravityZ());
		};
		// Unpressured strikers also take on longer points while the strike model still rates them as likely to score.
		const auto LongPointOn = [&](float ShotPower)
		{
			if (bPressed || Range >= static_cast<double>(AI.PointRangeCm + StrikeTuning.AILongPointMaxExtraRangeCm))
			{
				return false;
			}
			FHurlStrikeErrorContext Ctx;
			Ctx.DistanceCm = static_cast<float>(FVector::Dist2D(Position, FVector(GoalLine * Attack, 0, 0)));
			Ctx.NearestOpponentCm = static_cast<float>(NearestOppCm);
			Ctx.StrikerSpeedCmS = static_cast<float>(Carrier->GetVelocity().Size2D());
			Ctx.Stamina = Carrier->GetStamina();
			Ctx.Charge = ShotPower;
			Ctx.SkillFactor = GetStrikeSkillFactor();
			return StrikeTuning.EstimatePointSuccess(Ctx, (GoalHalfWidth - BallRadius) * FMath::Abs(AimGoal.X))
				>= StrikeTuning.AILongPointMinSuccess;
		};

		// Phase 2.1: First-time strikes allowed ONLY when ball arrived in air at good height, player faces target,
		// and skill roll passes (hard-capped <= 25% of receptions).
		if (Sliotar->GetState() == ESliotarState::Carried && Rec.bArrivedInAir && !Rec.bFirstTimeStrikeRolled)
		{
			Rec.bFirstTimeStrikeRolled = true;
			const bool bShotWindow = Range < static_cast<double>(AI.PointRangeCm) && Range > static_cast<double>(AITuning.ShotMinRangeCm)
				&& AimGoal.X * Attack > static_cast<double>(AITuning.ShotMinForwardDot)
				&& (!bPressed || Range < static_cast<double>(AITuning.PressuredShotMaxRangeCm));
			FVector FirstTimeTargetDir = FVector::ZeroVector;
			AHurlingPlayer* FirstTimeMate = nullptr;
			bool bFirstTimeShoot = false;
			if (bShotWindow)
			{
				FirstTimeTargetDir = AimGoal;
				bFirstTimeShoot = true;
			}
			else
			{
				double MateScore = -1.e6;
				FirstTimeMate = PlayResolver->FindBestAIPassTarget(*Carrier, MateScore);
				if (FirstTimeMate && MateScore >= static_cast<double>(AITuning.MinOpenPassScore))
				{
					FirstTimeTargetDir = (FirstTimeMate->GetActorLocation() - Position).GetSafeNormal2D();
				}
				else
				{
					FirstTimeMate = nullptr;
				}
			}
			if (!FirstTimeTargetDir.IsNearlyZero())
			{
				const float FacingAngleDeg = static_cast<float>(FMath::RadiansToDegrees(
					FMath::Acos(FMath::Clamp(FVector::DotProduct(CarrierFwd, FirstTimeTargetDir), -1.0, 1.0))));
				const float Prob = AITuning.ComputeFirstTimeStrikeProbability(
					AI, Carrier->GetAIAwareness(), Rec.bArrivedInAir, Rec.ArrivalHeightCm, FacingAngleDeg);
				if (Prob > 0.f && AIRng().GetFraction() < Prob)
				{
					Rec.bFirstTimeStrikeApproved = true;
					if (bFirstTimeShoot)
					{
						const bool bGoal = Range < static_cast<double>(AITuning.GoalAttemptRangeCm)
							&& FMath::Abs(Position.Y) < static_cast<double>(bPressed ? AITuning.GoalAttemptMaxYPressuredCm : AITuning.GoalAttemptMaxYUnpressuredCm);
						Carrier->TryAIShot(AimGoal, bGoal ? AITuning.GoalShotPower : PointPower(), bGoal);
					}
					else if (FirstTimeMate)
					{
						Carrier->TryAIPassTo(*FirstTimeMate);
					}
					Rec.ActionCooldownSec = AI.ThinkRetryIntervalSec;
				}
			}
		}

		// Normal action evaluation ONLY after both control phase and decision phase have completed. A carrier out of
		// hand returns is still deciding while it solos, because it can only play the ball off the hurley.
		const bool bSoloLocked = Sliotar->GetState() == ESliotarState::Solo && MatchState->MatchCarry.ReturnsLeft() == 0;
		if ((Sliotar->GetState() == ESliotarState::Carried || bSoloLocked) && Carrier->IsAIReadyToAct() && Rec.ActionCooldownSec <= 0.f)
		{
			const bool bShotAngle = Range > static_cast<double>(AITuning.ShotMinRangeCm)
				&& AimGoal.X * Attack > static_cast<double>(AITuning.ShotMinForwardDot);
			const bool bGoal = Range < static_cast<double>(AITuning.GoalAttemptRangeCm)
				&& FMath::Abs(Position.Y) < static_cast<double>(bPressed ? AITuning.GoalAttemptMaxYPressuredCm : AITuning.GoalAttemptMaxYUnpressuredCm);
			const bool bPresetRange = Range < static_cast<double>(AI.PointRangeCm);
			const float Power = bShotAngle && !bGoal && (bPresetRange || !bPressed) ? PointPower() : 1.f;
			const bool bInRange = bShotAngle && (bPresetRange || (!bGoal && LongPointOn(Power)));
			const bool bShot = bInRange && (!bPressed || Range < static_cast<double>(AITuning.PressuredShotMaxRangeCm))
				&& Carrier->TryAIShot(AimGoal, bGoal ? AITuning.GoalShotPower : Power, bGoal);
			// Be a Pro: whether passing was open to him on this decision (a call he heard is weighed now) and who he passed to.
			bool bPassOpen = bShot;
			const AHurlingPlayer* PassedTo = nullptr;

			if (!bShot)
			{
				double BestPassScore = -1.e6;
				AHurlingPlayer* BestMate = PlayResolver->FindBestAIPassTarget(*Carrier, BestPassScore);
				const float CarryFrac = MatchState->MatchCarry.Fraction();
				const float TimeOnBall = Carrier->GetAITimeOnBall();

				// Check if an opponent sits directly ahead in the carrier's running lane.
				bool bLaneBlocked = false;
				const FVector UpfieldDir(Attack, 0.0, 0.0);
				for (const AHurlingPlayer* Opp : GetMatchTeam(!Carrier->IsHome()))
				{
					if (!IsValid(Opp))
					{
						continue;
					}
					const FVector ToOpp = Opp->GetActorLocation() - Position;
					const double DistSq = ToOpp.SizeSquared2D();
					if (DistSq < FMath::Square(static_cast<double>(AITuning.CarryLaneClearDistCm))
						&& FVector::DotProduct(UpfieldDir, ToOpp.GetSafeNormal2D()) > AITuning.CarryLaneBlockMinDot)
					{
						bLaneBlocked = true;
						break;
					}
				}

				bool bActed = false;
				if (Carrier->IsKeeper())
				{
					bPassOpen = true;
					bActed = BestMate && BestPassScore >= static_cast<double>(AITuning.MinUrgentPassScore)
						&& Carrier->TryAIPassTo(*BestMate);
					PassedTo = bActed ? BestMate : nullptr;
					if (!bActed)
					{
						Carrier->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * AITuning.ClearCentreFactor, 0));
						bActed = true;
					}
				}
				else if (bSoloLocked)
				{
					// No hand returns left: keep soloing into space, otherwise pass or strike it off the hurley.
					const bool bKeepSoloing = !bClosePressure && !bLaneBlocked
						&& Carrier->GetSoloBalanceSec() < UHurlHandlingTuning::GetDefault().AILockedSoloMaxSec;
					const double PassBar = static_cast<double>(bKeepSoloing ? AITuning.PreferPassOverCarryScore : AITuning.MinUrgentPassScore);
					bPassOpen = true;
					if (BestMate && BestPassScore >= PassBar)
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
					if (!bActed && !bKeepSoloing)
					{
						Carrier->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * AITuning.ClearCentreFactor, 0));
					}
				}
				else if (!bClosePressure && CarryFrac < AITuning.PassUrgencyCarryFraction)
				{
					// Prefer carrying/soloing into open space or selecting crisp short/medium passes.
					bPassOpen = TimeOnBall >= AITuning.UnpressuredMinCarrySec;
					if (BestMate && BestPassScore >= static_cast<double>(AITuning.PreferPassOverCarryScore)
						&& TimeOnBall >= AITuning.UnpressuredMinCarrySec)
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
					else if (!bLaneBlocked && CarryFrac >= AITuning.SoloAttemptCarryFraction)
					{
						bActed = Carrier->TrySolo();
					}
					else if (bPressed && BestMate && BestPassScore >= static_cast<double>(AITuning.MinOpenPassScore)
						&& TimeOnBall >= AITuning.UnpressuredMinCarrySec)
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
				}
				else
				{
					// Under close pressure or approaching carry budget: offload to best visible option, solo if clear, or clear upfield.
					bPassOpen = true;
					if (BestMate && BestPassScore >= static_cast<double>(AITuning.MinUrgentPassScore))
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
					if (!bActed && !bClosePressure)
					{
						bActed = Carrier->TrySolo();
					}
					if (!bActed && (CarryFrac >= AITuning.ForcedClearCarryFraction || bClosePressure))
					{
						Carrier->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * AITuning.ClearCentreFactor, 0));
					}
				}
			}
			if (bPassOpen)
			{
				ProDirector->NoteProCallDecision(*Carrier, PassedTo);
			}
			Rec.ActionCooldownSec = AI.ThinkRetryIntervalSec;
		}
	}
	GuideMatchSide(true, Ball, Carrier, DeltaSeconds);
	GuideMatchSide(false, Ball, Carrier, DeltaSeconds);
	ProDirector->TickPlay(DeltaSeconds);
	// In AI-vs-AI spectator sim, mirror a human tapping LB off-ball to track the active home chaser (no gameplay/AI impact).
	// A Be a Pro sim stays on the pro, as the human would.
	if (Controller->IsSimulationSpectator() && IsBeAPro())
	{
		if (AHurlingPlayer* Pro = GetProHurler(); Pro && Controller->GetCameraHurler() != Pro)
		{
			Controller->SelectHurler(*Pro, true);
		}
	}
	else if (Controller->IsSimulationSpectator() && (!Carrier || !Carrier->IsHome()) && HomeChaser.IsValid())
	{
		const AHurlingPlayer* CurrentSpec = Controller->GetCameraHurler();
		if (!CurrentSpec || (CurrentSpec != HomeChaser.Get()
			&& FVector::Dist2D(HomeChaser->GetActorLocation(), Ball) + 600.0 < FVector::Dist2D(CurrentSpec->GetActorLocation(), Ball)))
		{
			Controller->SelectHurler(*HomeChaser, true);
		}
	}
}

void UHurlMatchDirector::GuideMatchSide(bool bHome, const FVector& Ball, AHurlingPlayer* Carrier, float DeltaSeconds)
{
	const auto& Team = GetMatchTeam(bHome);
	const bool bAttacking = Carrier && Carrier->IsHome() == bHome;
	const double Attack = AttackEnd(bHome);
	const auto* Receiver = Sliotar->GetReceiver();
	const FVector BallVelocity = Sliotar->GetFlightVelocity();
	const double Horizon = Ball.Z > UHurlAITuning::GetDefault().PursuitHighBallHeightCm ? UHurlAITuning::GetDefault().PursuitHighBallHorizonSec : UHurlAITuning::GetDefault().PursuitLowBallHorizonSec;
	// Defenders read a human lob's drop point instead of chasing the ball's line, so the drop can be contested.
	const AHurlingPlayer* Lobber = PlayResolver->GetPlannedRun().Passer.Get();
	const bool bReadLobDrop = PlayResolver->GetPlannedRun().bLob && PlayResolver->GetPlannedRun().bLaunched && Sliotar->GetState() == ESliotarState::Pass
		&& Lobber && Sliotar->GetLauncher() == Lobber && Lobber->IsHome() != bHome;
	const FVector Pursuit = Sliotar->GetPuckOutFlightOrigin() ? PlayResolver->PuckOutContestPoint()
		: Carrier ? Carrier->GetActorLocation() + Carrier->GetVelocity() * UHurlAITuning::GetDefault().PursuitCarrierLeadSec
		: bReadLobDrop ? InsidePitch(PlayResolver->GetPlannedRun().DropPoint)
		: Ball + (BallVelocity * Horizon).GetClampedToMaxSize2D(UHurlAITuning::GetDefault().PursuitMaxLeadCm);
	auto& Chaser = bHome ? HomeChaser : AwayChaser;
	// Be a Pro: the human's teammates keep their roles. Only a hurler whose role spot is within his line's leash of the play
	// chases, supports or runs, and the AI never counts on the human to be the one pressing.
	const bool bDiscipline = bHome && IsBeAPro();
	const AHurlingPlayer* ProSkip = bDiscipline && GetProHurler() && GetProHurler()->IsPlayerControlled() ? GetProHurler() : nullptr;
	AHurlingPlayer* Nearest = bAttacking ? nullptr
		: bDiscipline ? NearestDisciplinedPlayer(bHome, Pursuit, Ball, bAttacking, Carrier, ProSkip, nullptr)
		: PlayResolver->NearestMatchPlayer(bHome, Pursuit);
	if (bDiscipline && Chaser.IsValid() && (Chaser.Get() == ProSkip || !IsWithinRoleLeash(*Chaser, Pursuit, Ball, bAttacking, Carrier)))
	{
		Chaser.Reset();
	}
	if (!Nearest || !Chaser.IsValid() || FVector::Dist2D(Nearest->GetActorLocation(), Pursuit) + UHurlAITuning::GetDefault().ChaserSwitchHysteresisCm
		< FVector::Dist2D(Chaser->GetActorLocation(), Pursuit))
	{
		Chaser = Nearest;
	}
	// Bring a second nearby player into contested breakdowns so midfield play forms realistic hurling clusters.
	AHurlingPlayer* SupportChaser = !bAttacking && Chaser.IsValid()
		? (bDiscipline ? NearestDisciplinedPlayer(bHome, Pursuit, Ball, bAttacking, Carrier, Chaser.Get(), ProSkip)
			: PlayResolver->NearestMatchPlayer(bHome, Pursuit, Chaser.Get())) : nullptr;
	if (SupportChaser && (SupportChaser->IsPlayerControlled()
		|| FVector::DistSquared2D(SupportChaser->GetActorLocation(), Pursuit) > FMath::Square(UHurlAITuning::GetDefault().SupportChaserMaxRangeCm)))
	{
		SupportChaser = nullptr;
	}
	AHurlingPlayer* Outlet[2] = {};
	FVector Runs[2];
	if (bAttacking)
	{
		for (int32 Side = 0; Side < 2; ++Side)
		{
			Runs[Side] = InsidePitch(Ball + FVector(Attack * (Side == 0 ? UHurlAITuning::GetDefault().OutletForwardRunDepthCm : UHurlAITuning::GetDefault().OutletSupportRunDepthCm), Side == 0 ? UHurlAITuning::GetDefault().OutletForwardRunLateralCm : UHurlAITuning::GetDefault().OutletSupportRunLateralCm, 0));
			double Best = FMath::Square(UHurlAITuning::GetDefault().OutletSearchRadiusCm);
			for (AHurlingPlayer* Candidate : Team)
			{
				if (Candidate == Carrier || Candidate->IsKeeper() || Candidate->IsPlayerControlled() || Candidate == Outlet[0]
					|| (bDiscipline && !IsWithinRoleLeash(*Candidate, Runs[Side], Ball, bAttacking, Carrier)))
				{
					continue;
				}
				const double Cost = FVector::DistSquared2D(Candidate->GetActorLocation(), Runs[Side]);
				if (Cost < Best)
				{
					Best = Cost;
					Outlet[Side] = Candidate;
				}
			}
		}
	}
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& AI = AITuning.GetPreset(MatchState->MatchOptions.Difficulty);
	TArray<const AHurlingPlayer*, TInlineAllocator<6>> AssignedMarks;
	for (int32 Index = 0; Index < Team.Num(); ++Index)
	{
		AHurlingPlayer* Player = Team[Index];
		if (Player->IsPlayerControlled())
		{
			continue;
		}
		const FVector Position = Player->GetActorLocation();
		if (Player == Carrier)
		{
			FVector DriveDir = FVector(Attack, -FMath::Clamp(Position.Y / AITuning.CarrierDriveLateralSpanCm, -AITuning.CarrierDriveMaxLateral, AITuning.CarrierDriveMaxLateral), 0.0).GetSafeNormal2D();
			const AHurlingPlayer* ClosestDef = PlayResolver->NearestMatchPlayer(!bHome, Position);
			double ClosestDefDistCm = AITuning.NoOpponentDistanceCm;
			if (ClosestDef)
			{
				ClosestDefDistCm = FVector::Dist2D(Position, ClosestDef->GetActorLocation());
				if (ClosestDefDistCm < static_cast<double>(AITuning.CarrierEvadeRadiusCm))
				{
					// Break away from the nearest marker into open grass instead of running into their tackle.
					const FVector AwayFromDef = (Position - ClosestDef->GetActorLocation()).GetSafeNormal2D();
					const double EvadeBlend = 1.0 - (ClosestDefDistCm / FMath::Max(static_cast<double>(AITuning.CarrierEvadeRadiusCm), 1.0));
					const double SidelineBias = Position.Y >= 0.0 ? -1.0 : 1.0;
					const FVector OpenSide(0.0, SidelineBias * AITuning.CarrierEvadeOpenSideLateral, 0.0);
					DriveDir = (DriveDir + (AwayFromDef + OpenSide) * (static_cast<double>(AITuning.CarrierEvadeWeight) * EvadeBlend)).GetSafeNormal2D();
				}
			}
			const FVector CarrierDest = InsidePitch(Position + DriveDir * AITuning.CarrierDriveLookAheadCm);
			const bool bEvadingCloseDef = ClosestDefDistCm < static_cast<double>(AITuning.CarrierEvadeRadiusCm);
			const bool bCarrierSprint = (bEvadingCloseDef || ClosestDefDistCm > static_cast<double>(AITuning.CarryLaneClearDistCm))
				&& Player->GetStamina() >= (bEvadingCloseDef ? AITuning.StaminaSprintResumeThreshold : AITuning.AISprintCarrierMinStamina);
			Player->GuideTo(CarrierDest, AITuning.CarrierBasePace, false, DeltaSeconds, bCarrierSprint);
			continue;
		}
		if (PlayResolver->IsPlannedRunActive(*Player))
		{
			// Through ball or lob receiver: the run he started (or kept) on the release, timed to meet the ball in stride.
			PlayResolver->TickPlannedRun(*Player, DeltaSeconds);
			continue;
		}
		if (Player == Receiver)
		{
			FVector TrackTarget = PlayResolver->GetPassRunTarget();
			if (Sliotar->GetState() == ESliotarState::Pass)
			{
				const FVector LiveIntercept = InsidePitch(Ball + FVector(BallVelocity.X, BallVelocity.Y, 0.0) * static_cast<double>(AITuning.ReceiverFlightTrackHorizonSec));
				TrackTarget = FMath::Lerp(PlayResolver->GetPassRunTarget(), LiveIntercept, static_cast<double>(AITuning.ReceiverLiveBallTrackWeight));
			}
			const bool bReceiverSprint = FVector::Dist2D(Position, TrackTarget) > static_cast<double>(AITuning.AISprintMinDistanceCm);
			Player->GuideTo(TrackTarget, AITuning.ReceiverRunPace, false, DeltaSeconds, bReceiverSprint);
			continue;
		}
		if (Player->IsKeeper())
		{
			double Cover = FMath::Clamp(Ball.Y * AITuning.KeeperCoverBallYFactor, -AITuning.KeeperCoverMaxYCm, AITuning.KeeperCoverMaxYCm);
			double Depth = -KeeperLine * Attack;
			if (Sliotar->GetState() == ESliotarState::Shot && BallVelocity.X * Attack < -AITuning.KeeperShotReadMinSpeedCmS)
			{
				const double Travel = FMath::Clamp((Depth - Ball.X) / BallVelocity.X, 0.0, AITuning.KeeperShotReadMaxTravelSec);
				Cover = FMath::Clamp(Ball.Y + Travel * BallVelocity.Y, -AITuning.KeeperCoverMaxYCm, AITuning.KeeperCoverMaxYCm);
				if (PlayResolver->GetKeeperRead().Keeper.Get() == Player)
				{
					// Hold the set position until he reacts, then step toward the lane within his visible correction.
					const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
					const bool bReacted = GetWorld()->GetTimeSeconds() - PlayResolver->GetKeeperRead().StruckAt
						>= Strike.ComputeKeeperReactionSec(GetStrikeSkillFactor());
					const double Correction = static_cast<double>(Strike.KeeperLaneCorrectionCm);
					Cover = bReacted ? FMath::Clamp(Cover, PlayResolver->GetKeeperRead().KeeperY - Correction, PlayResolver->GetKeeperRead().KeeperY + Correction)
						: PlayResolver->GetKeeperRead().KeeperY;
				}
			}
			if (Sliotar->GetState() == ESliotarState::Loose && IsKeeperPickupArea(Ball, -Attack))
			{
				Depth = Ball.X;
				Cover = Ball.Y;
			}
			Player->GuideTo(FVector(Depth, Cover, 0), AITuning.KeeperCoverPace, true, DeltaSeconds, false);
			continue;
		}
		if (Player == Chaser.Get())
		{
			if (Carrier && Carrier->GetFeintState().ShouldFreezeDefender(Carrier->GetActorLocation(), Position))
			{
				// Dummy strike feint caught the defender flat-footed!
				Player->GuideTo(Position, 0.f, true, DeltaSeconds, false);
				continue;
			}
			const FVector ChaseTarget = InsidePitch(Pursuit);
			const double ChaseDistCm = FVector::Dist2D(Position, ChaseTarget);
			const double MinChaseSprintCm = Carrier
				? static_cast<double>(AITuning.AIDefenderJockeyDistCm)
				: static_cast<double>(AITuning.AISprintMinDistanceCm);
			const bool bChaseSprint = ChaseDistCm > MinChaseSprintCm
				&& ChaseDistCm < static_cast<double>(AITuning.AISprintChaseMaxDistanceCm * AI.SprintAggression);
			Player->GuideTo(ChaseTarget, AI.ChasePace, false, DeltaSeconds, bChaseSprint);
			if (Carrier)
			{
				const double GapSq = FVector::DistSquared2D(Position, Ball);
				bool bJostleDispossessed = false;
				if (GapSq < FMath::Square(FHurlingJostleState::EngageDistanceCm))
				{
					bJostleDispossessed = Carrier->TickJostleWith(*Player, DeltaSeconds);
				}
				const bool bCarrierPastGather = Carrier->IsPlayerControlled()
					|| Carrier->GetAITimeOnBall() >= AITuning.AITackleMinCarrierHoldSec;
				if (!bJostleDispossessed && bCarrierPastGather)
				{
					// Phase 6: the same ball-state rules as the human: press the hand, flick the solo, hook or block the toss.
					Player->TickAITackle(*Carrier, DeltaSeconds, AI, AIRng());
				}
				else
				{
					Player->ResetAITackle();
				}
			}
			else
			{
				Player->ResetAITackle();
			}
			continue;
		}
		if (Player == SupportChaser)
		{
			const double SideSign = Position.Y >= Pursuit.Y ? 1.0 : -1.0;
			const FVector SupportSpot = InsidePitch(Pursuit + FVector(-Attack * AITuning.SupportSpotDepthCm, SideSign * AITuning.SupportSpotLateralCm, 0.0));
			const double SupportDistCm = FVector::Dist2D(Position, SupportSpot);
			const bool bSupportSprint = SupportDistCm > static_cast<double>(AITuning.AISprintMinDistanceCm)
				&& SupportDistCm < static_cast<double>(AITuning.AISprintSupportMaxDistanceCm * AI.SprintAggression);
			Player->GuideTo(SupportSpot, AI.ChasePace * AITuning.SupportChaserPaceScale, false, DeltaSeconds, bSupportSprint);
			continue;
		}
		if (Player == Outlet[0] || Player == Outlet[1])
		{
			const FVector RunSpot = Runs[Player == Outlet[0] ? 0 : 1];
			const bool bOutletSprint = FVector::Dist2D(Position, RunSpot) > static_cast<double>(AITuning.AISprintOutletMinDistanceCm);
			Player->GuideTo(RunSpot, AITuning.OutletRunPace, false, DeltaSeconds, bOutletSprint);
			continue;
		}
		const FVector ShapeDest = InsidePitch(ComputeMatchShape(bHome, Index, Ball, bAttacking, Carrier, &AssignedMarks));
		const bool bInLane = !bAttacking && FVector::DistSquared2D(Position, Ball) < FMath::Square(AITuning.ShapeInLaneRadiusCm);
		const bool bRecoverSprint = !bAttacking && !bInLane
			&& ((Position.X - ShapeDest.X) * Attack) > static_cast<double>(AITuning.AISprintRecoverThresholdCm);
		Player->GuideTo(ShapeDest, bAttacking ? AITuning.ShapeAttackPace : AITuning.ShapeDefendPace, bInLane, DeltaSeconds, bRecoverSprint);
	}
	if (bDiscipline)
	{
		// Where the pro's role wants him: his slot in the same shape, marking a rival the AI defenders left free.
		if (const AHurlingPlayer* Pro = GetProHurler())
		{
			const int32 ProIndex = Team.IndexOfByKey(Pro);
			if (ProIndex != INDEX_NONE)
			{
				TArray<const AHurlingPlayer*, TInlineAllocator<6>> FreeMarks = AssignedMarks;
				ProDirector->SetRoleTarget(InsidePitch(ComputeMatchShape(bHome, ProIndex, Ball, bAttacking, Carrier, &FreeMarks)));
			}
		}
	}
}

FVector UHurlMatchDirector::ComputeMatchShape(bool bHome, int32 Index, const FVector& Ball, bool bAttacking,
	const AHurlingPlayer* Carrier, TArray<const AHurlingPlayer*, TInlineAllocator<6>>* AssignedMarks) const
{
	const double Attack = AttackEnd(bHome);
	FVector Shape = Formation(Index, Attack);
	const double Shift = FMath::Clamp(Ball.X * UHurlAITuning::GetDefault().ShapeBallShiftScale + (bAttacking ? UHurlAITuning::GetDefault().ShapeAttackShiftCm : UHurlAITuning::GetDefault().ShapeDefendShiftCm) * Attack, -UHurlAITuning::GetDefault().ShapeMaxShiftCm, UHurlAITuning::GetDefault().ShapeMaxShiftCm);
	// Compress the unit toward the end in play instead of stacking several lines on one point.
	Shape.X = Shape.X * (1.0 - FMath::Abs(Shift) * UHurlAITuning::GetDefault().ShapeCompressionPerCm) + Shift;
	Shape.Y = Shape.Y * UHurlAITuning::GetDefault().ShapeWidthScale + Ball.Y * UHurlAITuning::GetDefault().ShapeBallYPull;
	if (AssignedMarks && !bAttacking && Index <= UHurlAITuning::GetDefault().ShapeMarkerMaxIndex && Ball.X * Attack < -UHurlAITuning::GetDefault().ShapeMarkingBallDepthCm)
	{
		const AHurlingPlayer* Mark = nullptr;
		double Best = FMath::Square(UHurlAITuning::GetDefault().ShapeMarkSearchRadiusCm);
		for (const AHurlingPlayer* Candidate : GetMatchTeam(!bHome))
		{
			if (Candidate != Carrier && !Candidate->IsKeeper() && !AssignedMarks->Contains(Candidate))
			{
				const double Cost = FVector::DistSquared2D(Candidate->GetActorLocation(), Shape);
				if (Cost < Best)
				{
					Mark = Candidate;
					Best = Cost;
				}
			}
		}
		if (Mark)
		{
			AssignedMarks->Add(Mark);
			const FVector GoalSide = Mark->GetActorLocation() - FVector(Attack * UHurlAITuning::GetDefault().ShapeMarkGoalSideCm, 0, 0);
			Shape = FMath::Lerp(Shape, GoalSide, UHurlAITuning::GetDefault().ShapeMarkBlend);
		}
	}
	return Shape;
}

FVector UHurlMatchDirector::GetRoleSpot(bool bHome, int32 Index) const
{
	const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr;
	const FVector Ball = Sliotar ? Sliotar->GetActorLocation() : FVector::ZeroVector;
	return InsidePitch(ComputeMatchShape(bHome, Index, Ball, Carrier && Carrier->IsHome() == bHome, Carrier, nullptr));
}

bool UHurlMatchDirector::IsWithinRoleLeash(const AHurlingPlayer& Player, const FVector& Position, const FVector& Ball,
	bool bAttacking, const AHurlingPlayer* Carrier) const
{
	const bool bHome = Player.IsHome();
	const int32 Index = GetMatchTeam(bHome).IndexOfByKey(&Player);
	if (Index == INDEX_NONE)
	{
		return true;
	}
	const FVector Spot = ComputeMatchShape(bHome, Index, Ball, bAttacking, Carrier, nullptr);
	return FVector::DistSquared2D(Spot, Position) <= FMath::Square(static_cast<double>(UHurlBeAProTuning::GetDefault().GetRoleLeashCm(Player.GetShirtNumber())));
}

AHurlingPlayer* UHurlMatchDirector::NearestDisciplinedPlayer(bool bHome, const FVector& Position, const FVector& Ball,
	bool bAttacking, const AHurlingPlayer* Carrier, const AHurlingPlayer* SkipA, const AHurlingPlayer* SkipB) const
{
	AHurlingPlayer* Best = nullptr;
	AHurlingPlayer* Fallback = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	double FallbackDistance = TNumericLimits<double>::Max();
	for (AHurlingPlayer* Player : GetMatchTeam(bHome))
	{
		if (!IsValid(Player) || Player == SkipA || Player == SkipB || Player->IsKeeper())
		{
			continue;
		}
		const double Distance = FVector::DistSquared2D(Player->GetActorLocation(), Position);
		if (Distance < FallbackDistance)
		{
			FallbackDistance = Distance;
			Fallback = Player;
		}
		if (Distance < BestDistance && IsWithinRoleLeash(*Player, Position, Ball, bAttacking, Carrier))
		{
			BestDistance = Distance;
			Best = Player;
		}
	}
	// Nobody's role reaches the play: the nearest still goes, so a loose ball is never left alone.
	return Best ? Best : Fallback;
}
