#include "HurlingMatch.h"
#include "HurlingPracticeMode.h"

#include "Engine/World.h"
#include "Components/SkeletalMeshComponent.h"
#include "HurlerMotionTable.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingGame.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSidelineCast.h"
#include "HurlCameraTuning.h"
#include "HurlDeadBallCameraRig.h"
#include "HurlPlaytestSim.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingSliotar.h"
#include "MatchCameraDirector.h"
#include "MatchCameraSettings.h"
#include "SliotarStateComponent.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfShellActor.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"

namespace
{
	using namespace HurlingPractice;
	using namespace HurlingMatch;

	constexpr double FieldMargin = 145.0;

	FVector InsidePitch(const FVector& At)
	{
		return FVector(FMath::Clamp(At.X, -GoalLine + FieldMargin, GoalLine - FieldMargin),
			FMath::Clamp(At.Y, -Touchline + FieldMargin, Touchline - FieldMargin), At.Z);
	}

	FTransform AtMark(FVector Position, double Attack)
	{
		Position.Z = CapsuleHalfHeight + 2.0;
		return FTransform(FRotator(0, Attack > 0 ? 0 : 180, 0), Position);
	}
}

void HurlingMatch::FOptions::Adjust(ESetupRow Row, int32 Direction)
{
	const auto Wrap = [Direction](int32 Value, int32 Count) { return (Value + Direction + Count) % Count; };
	switch (Row)
	{
	case ESetupRow::Home:
	case ESetupRow::Away:
	{
		const bool bHome = Row == ESetupRow::Home;
		int32& Selected = bHome ? Home : Away;
		do
		{
			Selected = Wrap(Selected, UE_ARRAY_COUNT(Clubs));
		} while (Selected == ClubIndex(!bHome));
		break;
	}
	case ESetupRow::Length: HalfLength = Wrap(HalfLength, UE_ARRAY_COUNT(HalfLengths)); break;
	case ESetupRow::Difficulty:
		Difficulty = static_cast<EDifficulty>(Wrap(static_cast<int32>(Difficulty), static_cast<int32>(EDifficulty::Count)));
		break;
	default: break;
	}
}

FString HurlingMatch::PlayerName(int32 Club, int32 ShirtNumber)
{
	static const TCHAR* const First[] = {TEXT("Aidan"), TEXT("Cian"), TEXT("Dara"), TEXT("Eoin"), TEXT("Finn"),
		TEXT("Jack"), TEXT("Liam"), TEXT("Niall"), TEXT("Oisin"), TEXT("Ronan"), TEXT("Sean"), TEXT("Tom")};
	static const TCHAR* const Last[] = {TEXT("Bell"), TEXT("Byrne"), TEXT("Cahill"), TEXT("Carroll"), TEXT("Casey"),
		TEXT("Clancy"), TEXT("Crowley"), TEXT("Daly"), TEXT("Doyle"), TEXT("Dunne"), TEXT("Flynn"), TEXT("Hogan"),
		TEXT("Kane"), TEXT("Kelly"), TEXT("Keogh"), TEXT("Moran"), TEXT("Nash"), TEXT("Quinn"), TEXT("Ryan"),
		TEXT("Shaw"), TEXT("Smyth"), TEXT("Walsh"), TEXT("Ward"), TEXT("White")};
	const int32 Index = FMath::Clamp(ShirtNumber, 1, TeamSize) - 1;
	const int32 Team = FMath::Max(Club, 0);
	return FString::Printf(TEXT("%s %s"), First[(Index + Team * 3) % UE_ARRAY_COUNT(First)],
		Last[(Index + Team * 7) % UE_ARRAY_COUNT(Last)]);
}

void AHurlingPracticeMode::AdjustMatchOption(HurlingMatch::ESetupRow Row, int32 Direction)
{
	if (IsSetup() && (Direction == 1 || Direction == -1))
	{
		MatchOptions.Adjust(Row, Direction);
	}
}

void AHurlingPracticeMode::StartSelectedMatch(AHurlingPracticeController& Controller)
{
	if (IsSetup())
	{
		MatchHalfLength = HurlingMatch::HalfLengths[MatchOptions.HalfLength];
		SetDrill(Controller, EPracticeDrill::Match);
	}
}

void AHurlingPracticeMode::RecordMatchShot(const AHurlingPlayer& Player)
{
	if (IsMatch() && !IsPlayStopped())
	{
		++(Player.IsHome() ? HomeScore : AwayScore).Attempts;
	}
}

bool AHurlingPracticeMode::StartSimMatch(float SimHalfSeconds, const FVector2D& ThrowInOffset)
{
	auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	if (!Controller || !Cast<AHurlPlayerCameraManager>(Controller->PlayerCameraManager)
		|| !Sliotar || HomeTeam.Num() != TeamSize || AwayTeam.Num() != TeamSize)
	{
		return false;
	}
	if (!PreSimHalfLength)
	{
		PreSimHalfLength = MatchHalfLength;
		Controller->SetSimulationSpectator(true);
	}
	MatchHalfLength = SimHalfSeconds;
	SimThrowIn = ThrowInOffset;
	SimMatchStart = GetWorld()->GetTimeSeconds();
	ResetMatch(*Controller);
	return true;
}

void AHurlingPracticeMode::StopSimMatch()
{
	if (PreSimHalfLength)
	{
		MatchHalfLength = *PreSimHalfLength;
		PreSimHalfLength.Reset();
		if (auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>())
		{
			Controller->SetSimulationSpectator(false);
		}
	}
}

double AHurlingPracticeMode::GetBallWindTime() const
{
	const double Now = GetWorld()->GetTimeSeconds();
	return PreSimHalfLength ? Now - SimMatchStart : Now;
}

void AHurlingPracticeMode::DestroyOtherPlayers()
{
	for (const auto* Squad : {&HomeTeam, &AwayTeam, &Defenders})
	{
		for (AHurlingPlayer* Player : *Squad)
		{
			if (IsValid(Player) && Player != Captain)
			{
				Player->Destroy();
			}
		}
	}
	for (AHurlingPlayer* Player : {Teammate.Get(), Keeper.Get()})
	{
		if (IsValid(Player))
		{
			Player->Destroy();
		}
	}
	HomeTeam.Reset();
	AwayTeam.Reset();
	Defenders.Reset();
	Teammate = Keeper = nullptr;
}

bool AHurlingPracticeMode::SpawnMatchPlayers()
{
	if (HomeTeam.Num() == TeamSize && AwayTeam.Num() == TeamSize)
	{
		return true;
	}
	for (const bool bHome : {true, false})
	{
		auto& Team = bHome ? HomeTeam : AwayTeam;
		const double Attack = bHome ? 1.0 : -1.0;
		for (int32 Index = 0; Index < TeamSize; ++Index)
		{
			const EHurlerRole HurlerRole = Index == 0 ? (bHome ? EHurlerRole::HomeKeeper : EHurlerRole::Keeper)
				: (bHome ? EHurlerRole::Support : EHurlerRole::Visitor);
			AHurlingPlayer* Player = bHome && Index == 10 ? Captain.Get()
				: SpawnHurler(AtMark(Formation(Index, Attack), Attack), HurlerRole, Index + 1);
			if (!IsValid(Player))
			{
				UE_LOG(LogHurlingGame, Error, TEXT("Could not fill %s match shirt %d."), bHome ? TEXT("home") : TEXT("away"), Index + 1);
				DestroyOtherPlayers();
				return false;
			}
			Player->SetMatchClub(MatchOptions.ClubIndex(bHome));
			Team.Add(Player);
		}
	}
	return true;
}

void AHurlingPracticeMode::ResetMatch(AHurlingPracticeController& Controller)
{
	HomeScore = AwayScore = {};
	MatchHalf = 1;
	MatchTimeLeft = MatchHalfLength;
	Contest = {};
	RepResult = nullptr;
	SetPieceTime = 0.f;
	PreviousCarryPosition = FVector::ZeroVector;
	PassRunTarget = FVector::ZeroVector;
	PressingDefender.Reset();
	RivalCarryTime = PressureTime = KeeperShotAge = 0.f;
	KeeperSetY = 0.0;
	Sliotar->ClearHistory();
	if (Sliotar->GetStateComponent())
	{
		Sliotar->GetStateComponent()->ResetState();
	}
	ScoreBannerRemaining = 0.f;
	if (Pitch)
	{
		if (Pitch->GetSidelineCast())
		{
			const FClub& HomeClub = MatchOptions.Club(true);
			const FClub& AwayClub = MatchOptions.Club(false);
			Pitch->GetSidelineCast()->SetClubColors(HomeClub.Jersey, HomeClub.Trim, AwayClub.Jersey, AwayClub.Trim);
			Pitch->GetSidelineCast()->SetTrackedBall(Sliotar);
			Pitch->GetSidelineCast()->ResetSignals();
		}
		if (Pitch->GetLiveProps())
		{
			const FClub& HomeClub = MatchOptions.Club(true);
			const FClub& AwayClub = MatchOptions.Club(false);
			Pitch->GetLiveProps()->UpdateScoreboard(
				HomeClub.Name, HomeClub.Code, 0, 0, HomeClub.Jersey,
				AwayClub.Name, AwayClub.Code, 0, 0, AwayClub.Jersey,
				MatchHalf, MatchTimeLeft, MatchHalfLength);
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
	PlaceMatchFormation(Controller);
	for (bool bHome : {true, false})
	{
		for (AHurlingPlayer* Hurler : GetMatchTeam(bHome))
		{
			if (IsValid(Hurler))
			{
				Hurler->ResetForNewMatch();
			}
		}
	}
	Sliotar->PlaceLoose(FVector(0, 0, BallRadius));
	QueueMatchRestart(ERestart::ThrowIn, FVector::ZeroVector, true, TEXT("First half - win the throw-in"), 1.2f);
}

void AHurlingPracticeMode::PlaceMatchFormation(AHurlingPracticeController& Controller)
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
	Controller.SelectHurler(*HomeTeam[7], false);
}

void AHurlingPracticeMode::QueueMatchRestart(ERestart Restart, const FVector& Place, bool bHome, FString Message, float Delay)
{
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
	{
		Stats->EndPass(Sliotar->GetActorLocation());
		Stats->EndShot();
		Stats->AbandonPossession();
	}
	MatchRestart = Restart;
	RestartTime = Delay;
	RestartAt = Place;
	ReadySetPiece = ERestart::None;
	SetPieceTaker.Reset();
	GroundSetPiece.Reset();
	PuckOutOrigin.Reset();
	bHomeRestarts = bHome;
	MatchMessage = MoveTemp(Message);
	LastMatchCarrier.Reset();
	HomeChaser.Reset();
	AwayChaser.Reset();
	MatchCarry = {};
	DecisionTime = 0.f;
	if (Restart == ERestart::Free || Restart == ERestart::Penalty || Restart == ERestart::Halftime || Restart == ERestart::FullTime)
	{
		if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
		{
			Audio->PlayWhistle(Restart == ERestart::FullTime, Restart == ERestart::Halftime || Restart == ERestart::Penalty);
		}
		else if (WhistleSound)
		{
			UGameplayStatics::PlaySound2D(this, WhistleSound, Restart == ERestart::FullTime ? .55f : .42f);
		}
	}
	if (Sliotar && Sliotar->GetStateComponent())
	{
		Sliotar->GetStateComponent()->NotifyWhistle(Restart, Place, bHome);
	}
}

AHurlingPlayer* AHurlingPracticeMode::NearestMatchPlayer(bool bHome, const FVector& Position,
	const AHurlingPlayer* Skip, const FVector& Facing, bool bIncludeKeeper) const
{
	AHurlingPlayer* Best = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	for (AHurlingPlayer* Player : GetMatchTeam(bHome))
	{
		if (!IsValid(Player) || Player == Skip || (Player->IsKeeper() && !bIncludeKeeper))
		{
			continue;
		}
		const FVector Delta = Player->GetActorLocation() - Position;
		const double Distance = Delta.SizeSquared2D();
		if (Distance < BestDistance && (Facing.IsNearlyZero() || FVector::DotProduct(Facing, Delta.GetSafeNormal2D()) >= .20))
		{
			BestDistance = Distance;
			Best = Player;
		}
	}
	return Best;
}

void AHurlingPracticeMode::TakeMatchRestart(AHurlingPracticeController& Controller)
{
	const ERestart Restart = MatchRestart;
	FVector Location = InsidePitch(RestartAt);
	if (Restart == ERestart::Sideline)
	{
		Location.Y = FMath::Sign(RestartAt.Y) * (Touchline - BallRadius);
	}
	const bool bThrowIn = Restart == ERestart::ThrowIn || Restart == ERestart::Halftime;
	if (bThrowIn && PreSimHalfLength)
	{
		Location.X += SimThrowIn.X;
		Location.Y += SimThrowIn.Y;
	}
	if (Restart == ERestart::Halftime)
	{
		MatchHalf = 2;
		MatchTimeLeft = MatchHalfLength;
		PlaceMatchFormation(Controller);
	}
	Controller.ClearReception();
	AHurlingPlayer* Taker = nullptr;
	if (!bThrowIn)
	{
		Taker = Restart == ERestart::PuckOut ? GetMatchTeam(bHomeRestarts)[0].Get() : NearestMatchPlayer(bHomeRestarts, Location);
		const double Attack = AttackEnd(bHomeRestarts);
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
				GroundSetPiece = FVector(Location.X, Location.Y, BallRadius);
			}
			else
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("Ground stroke missing: using a strike from the hand for this restart."));
			}
		}
		if (!Taker || !Taker->ResetAt(Stance))
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("No available hurler for the match restart; dropping the ball at the mark."));
			GroundSetPiece.Reset();
			Taker = nullptr;
		}
	}
	MatchRestart = ERestart::None;
	Sliotar->PlaceLoose(FVector(Location.X, Location.Y, bThrowIn ? 195.0 : BallRadius));
	if (Taker)
	{
		ReadySetPiece = Restart;
		SetPieceTaker = Taker;
		SetPieceTime = bHomeRestarts ? 6.f : .75f;
		Sliotar->GiveTo(*Taker);
		PrepareSetPiece(*Taker, Location);
		if (Sliotar->GetStateComponent())
		{
			Sliotar->GetStateComponent()->NotifyDeadBall(Restart, Location, bHomeRestarts, Taker);
		}
	}
	else if (Sliotar && Sliotar->GetStateComponent())
	{
		Sliotar->GetStateComponent()->NotifyDeadBall(Restart, Location, bHomeRestarts, nullptr);
	}
	if (!bThrowIn)
	{
		AHurlingPlayer* Next = bHomeRestarts && Taker ? Taker : NearestMatchPlayer(true, Location);
		if (Next)
		{
			Controller.SelectHurler(*Next, true);
		}
		// Step 6: Hard-cut to dedicated dead-ball ACineCameraActor for Free, 65, Sideline, and Penalty restarts,
		// and cleanly cut the live camera rig onto the keeper's puck-out setup at the stoppage restart.
		if (Restart == ERestart::Free || Restart == ERestart::SixtyFive || Restart == ERestart::Sideline || Restart == ERestart::Penalty)
		{
			if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller.PlayerCameraManager))
			{
				if (AHurlDeadBallCameraRig* Rig = CamMgr->GetOrCreateDeadBallRig())
				{
					Rig->ActivateForRestart(&Controller, Restart, Taker, Location, AttackEnd(bHomeRestarts));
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
	NotifyPlayer(*MatchMessage);
}

void AHurlingPracticeMode::PrepareSetPiece(const AHurlingPlayer& Taker, const FVector& Mark)
{
	const double Attack = Taker.AttackEnd();
	const double End = ReadySetPiece == ERestart::PuckOut ? -Attack : Attack;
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
			if (ReadySetPiece == ERestart::PuckOut || ReadySetPiece == ERestart::Penalty)
			{
				if (ReadySetPiece == ERestart::Penalty && Other->IsKeeper() && bHome != Taker.IsHome())
				{
					Target = FVector(GoalLine * End, 0, At.Z);
				}
				else if (At.X * End > GoalLine - TwentyMetreLine - 150.0)
				{
					Target.X = End * (GoalLine - TwentyMetreLine - (ReadySetPiece == ERestart::Penalty ? 1450.0 : 210.0)
						- 82.0 * Index - 55.0 * int32(bHome));
				}
			}
			else
			{
				const double Space = (ReadySetPiece == ERestart::Sideline ? 1300.0 : 2000.0) + 60.0;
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

HurlingMatch::ERestart AHurlingPracticeMode::GetReadySetPiece() const
{
	return IsMatch() && SetPieceTaker.IsValid() && Sliotar && SetPieceTaker.Get() == Sliotar->GetCarrier()
		? ReadySetPiece : ERestart::None;
}

bool AHurlingPracticeMode::IsSetPieceTaker(const AHurlingPlayer& Player) const
{
	return SetPieceTaker.Get() == &Player && GetReadySetPiece() != ERestart::None;
}

TOptional<FVector> AHurlingPracticeMode::GetGroundSetPiece(const AHurlingPlayer& Player) const
{
	return IsSetPieceTaker(Player) ? GroundSetPiece : TOptional<FVector>();
}

void AHurlingPracticeMode::ReleaseMatchSetPiece(AHurlingPlayer& Player, const FVector& Origin)
{
	if (IsSetPieceTaker(Player))
	{
		const ERestart ReleasedRestart = ReadySetPiece;
		if (ReadySetPiece == ERestart::PuckOut)
		{
			PuckOutOrigin = Origin;
		}
		ReadySetPiece = ERestart::None;
		SetPieceTaker.Reset();
		GroundSetPiece.Reset();
		DecisionTime = .15f;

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

bool AHurlingPracticeMode::CanPlayPuckOut(const AHurlingPlayer& Player, const FVector& At) const
{
	return !IsMatch() || !PuckOutOrigin || Player.IsHome() != bHomeRestarts || Sliotar->GetLauncher() == &Player
		|| FVector::DistSquared2D(At, *PuckOutOrigin) >= FMath::Square(PuckOutDistance);
}

FVector AHurlingPracticeMode::PuckOutContestPoint() const
{
	const FVector At = Sliotar->GetActorLocation();
	if (Sliotar->GetState() == ESliotarState::Loose)
	{
		return At;
	}
	if (Sliotar->GetReceiver())
	{
		return PassRunTarget;
	}
	const double Gravity = -GetWorld()->GetGravityZ();
	if (Gravity <= UE_SMALL_NUMBER)
	{
		return At;
	}
	const FVector Velocity = Sliotar->GetFlightVelocity();
	const double Height = FMath::Max(0.0, At.Z - BallRadius);
	const double Landing = (Velocity.Z + FMath::Sqrt(FMath::Square(Velocity.Z) + 2.0 * Gravity * Height)) / Gravity;
	return InsidePitch(At + Velocity * FMath::Clamp(Landing, 0.0, 2.5));
}

void AHurlingPracticeMode::AwardMatchFoul(const AHurlingPlayer& Offender, const FVector& At, const TCHAR* Reason, bool bAggressive)
{
	const double Attack = -Offender.AttackEnd();
	const bool bPenalty = bAggressive && At.X * Attack >= GoalLine - LargeRectangleDepth
		&& FMath::Abs(At.Y) < LargeRectangleHalfWidth;
	QueueMatchRestart(bPenalty ? ERestart::Penalty : ERestart::Free, FoulSpot(At, Attack), !Offender.IsHome(),
		FString::Printf(TEXT("%s - %s %s"), Reason, MatchOptions.Club(!Offender.IsHome()).Name,
			bPenalty ? TEXT("penalty") : TEXT("free")));
}

bool AHurlingPracticeMode::CanCollectMatchBall(const AHurlingPlayer& Player) const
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

float AHurlingPracticeMode::GetCarryFraction() const
{
	return IsMatch() ? MatchCarry.Fraction() : 0.f;
}

void AHurlingPracticeMode::ObserveMatchBall(const FVector& Previous, const FVector& Current)
{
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
	if (Cross->End == 0)
	{
		const bool bRestartHome = !Touch || !Touch->IsHome();
		QueueMatchRestart(ERestart::Sideline, Cross->At, bRestartHome,
			FString::Printf(TEXT("%s sideline cut"), MatchOptions.Club(bRestartHome).Name));
		return;
	}
	const bool bAttackHome = AttackEnd(true) == Cross->End;
	const bool bDirectAttackingHandPass = Sliotar->WasHandPassed() && Touch && Touch->IsHome() == bAttackHome;
	const bool bCanScore = !Sliotar->IsInPossession() && !bDirectAttackingHandPass;
	const bool bGoal = Cross->Score == EResult::Goal && bCanScore;
	const bool bPoint = Cross->Score == EResult::Point && bCanScore;
	if (bGoal || bPoint)
	{
		FScore& Score = bAttackHome ? HomeScore : AwayScore;
		++(bGoal ? Score.Goals : Score.Points);
		Sliotar->AnnounceScore(bGoal, Cross->End);
		QueueMatchRestart(ERestart::PuckOut, FVector(Cross->End * (GoalLine - 320.0), 0, 0), !bAttackHome,
			FString::Printf(TEXT("%s %s - %s puck-out"), MatchOptions.Club(bAttackHome).Name,
				bGoal ? TEXT("goal") : TEXT("point"), MatchOptions.Club(!bAttackHome).Name), 1.65f);
	}
	else if (Touch && Touch->IsHome() != bAttackHome)
	{
		QueueMatchRestart(ERestart::SixtyFive, FVector(Cross->End * (GoalLine - 6500.0), Cross->At.Y, 0), bAttackHome,
			FString::Printf(TEXT("%s 65"), MatchOptions.Club(bAttackHome).Name));
	}
	else
	{
		if (Sliotar && Sliotar->GetStateComponent())
		{
			Sliotar->GetStateComponent()->NotifyWide(Cross->End);
		}
		if (FMath::Abs(Cross->At.Y) < PostOffset + 450.0)
		{
			if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
			{
				Audio->PlayNearMiss();
			}
		}
		QueueMatchRestart(ERestart::PuckOut, FVector(Cross->End * (GoalLine - 320.0), 0, 0), !bAttackHome,
			bDirectAttackingHandPass && (Cross->Score == EResult::Goal || Cross->Score == EResult::Point) ? TEXT("No score from a hand pass")
				: FString::Printf(TEXT("Wide - %s puck-out"), MatchOptions.Club(!bAttackHome).Name));
	}
}

void AHurlingPracticeMode::TickMatch(float DeltaSeconds)
{
	if (auto* Sim = GetWorld()->GetSubsystem<UHurlPlaytestSim>(); Sim && Sim->Advance(*this))
	{
		return;
	}
	auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	if (!Controller || !Sliotar || HomeTeam.Num() != TeamSize || AwayTeam.Num() != TeamSize)
	{
		return;
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
	{
		if (Replay->IsPlayingReplay())
		{
			Replay->TickReplay(DeltaSeconds, Controller);
			return;
		}
		// Live match replay frames are captured post-movement / post-physics inside AHurlPlayerCameraManager::UpdateCamera.
	}
	if (Pitch && Pitch->GetLiveProps())
	{
		const FClub& HomeClub = MatchOptions.Club(true);
		const FClub& AwayClub = MatchOptions.Club(false);
		Pitch->GetLiveProps()->UpdateScoreboard(
			HomeClub.Name, HomeClub.Code, HomeScore.Goals, HomeScore.Points, HomeClub.Jersey,
			AwayClub.Name, AwayClub.Code, AwayScore.Goals, AwayScore.Points, AwayClub.Jersey,
			MatchHalf, MatchTimeLeft, MatchHalfLength);
	}
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		const FVector BallLoc = Sliotar->GetActorLocation();
		float Tension = static_cast<float>(FMath::SmoothStep(GoalLine * 0.42, GoalLine * 0.94, FMath::Abs(BallLoc.X)));
		if (Sliotar->GetState() == ESliotarState::Shot)
		{
			Tension = FMath::Max(Tension, 0.92f);
		}
		Audio->UpdateCrowdTension(MatchRestart == ERestart::None ? Tension : 0.f, DeltaSeconds);
	}
	if (MatchRestart != ERestart::None)
	{
		if (MatchRestart != ERestart::FullTime && (RestartTime -= DeltaSeconds) <= 0.f)
		{
			TakeMatchRestart(*Controller);
		}
		return;
	}
	if (GetReadySetPiece() != ERestart::None)
	{
		AHurlingPlayer* Taker = SetPieceTaker.Get();
		if ((SetPieceTime -= DeltaSeconds) <= 0.f)
		{
			Taker->CancelShotCharge();
			const double Attack = Taker->AttackEnd();
			const FVector At = Taker->GetActorLocation();
			const FVector TowardGoal = (FVector(GoalLine * Attack, 0, 0) - At).GetSafeNormal2D();
			const bool bPenalty = ReadySetPiece == ERestart::Penalty;
			const bool bShoot = bPenalty || ((ReadySetPiece == ERestart::Free || ReadySetPiece == ERestart::SixtyFive)
				&& GoalLine - At.X * Attack < 6700 && TowardGoal.X * Attack > .72);
			if (!bShoot || !Taker->TryAIShot(TowardGoal, 1.f, bPenalty))
			{
				const FVector Aim = FVector(Attack, -FMath::Clamp(At.Y / 3900.0, -1.0, 1.0), 0).GetSafeNormal2D();
				if (!Taker->TryAIPass(Aim))
				{
					Taker->ClearToward(At + Aim * 3000.0);
				}
			}
		}
		return;
	}

	MatchTimeLeft = FMath::Max(0.f, MatchTimeLeft - DeltaSeconds);
	if (MatchTimeLeft <= 0.f)
	{
		QueueMatchRestart(MatchHalf == 1 ? ERestart::Halftime : ERestart::FullTime, FVector::ZeroVector, true,
			MatchHalf == 1 ? TEXT("HALF-TIME - switching ends")
			: HomeScore.Total() == AwayScore.Total() ? TEXT("FULL-TIME - draw")
			: FString::Printf(TEXT("FULL-TIME - %s win"), MatchOptions.Club(HomeScore.Total() > AwayScore.Total()).Name), 3.f);
		return;
	}
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const FVector Ball = Sliotar->GetActorLocation();
	if (PuckOutOrigin && FVector::DistSquared2D(Ball, *PuckOutOrigin) >= FMath::Square(PuckOutDistance))
	{
		PuckOutOrigin.Reset();
	}
	if (Carrier)
	{
		const FVector At = Carrier->GetActorLocation();
		const bool bSame = Carrier == LastMatchCarrier;
		if (!bSame)
		{
			MatchCarry = {};
		}
		LastMatchCarrier = Carrier;
		// Once the shot is committed, its wind-up cannot spend the carry budget or waive a recatch.
		const bool bCountCarry = !Carrier->IsShotCommitted();
		const ECarryFoul Foul = MatchCarry.Advance(bSame && bCountCarry ? FVector::Dist2D(At, PreviousCarryPosition) : 0.0,
			bCountCarry ? DeltaSeconds : 0.f,
			Sliotar->GetState() == ESliotarState::Carried && !Carrier->IsTossingSliotar());
		PreviousCarryPosition = At;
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
		LastMatchCarrier.Reset();
		MatchCarry = {};
	}
	DecisionTime = FMath::Max(0.f, DecisionTime - DeltaSeconds);
	if (Carrier && !Carrier->IsPlayerControlled() && DecisionTime <= 0.f && Sliotar->GetState() == ESliotarState::Carried)
	{
		const FAIProfile& AI = AIProfiles[static_cast<int32>(Carrier->IsHome() ? EDifficulty::Senior : MatchOptions.Difficulty)];
		const double Attack = Carrier->AttackEnd();
		const FVector Position = Carrier->GetActorLocation();
		const double Range = GoalLine - Position.X * Attack;
		const FVector Aim = (FVector(GoalLine * Attack, 0, 0) - Position).GetSafeNormal2D();
		const AHurlingPlayer* Pressure = NearestMatchPlayer(!Carrier->IsHome(), Position);
		const bool bPressed = Pressure && FVector::DistSquared2D(Position, Pressure->GetActorLocation()) < FMath::Square(AI.PressRange);
		const bool bInRange = Range < AI.PointRange && Range > 375 && Aim.X * Attack > .72;
		const bool bGoal = Range < 1700 && FMath::Abs(Position.Y) < (bPressed ? 440 : 730);
		const float Power = FMath::GetMappedRangeValueClamped(FVector2f(1800, 5000), FVector2f(.46f, 1.f), static_cast<float>(Range));
		const bool bShot = bInRange && (!bPressed || Range < 3200)
			&& Carrier->TryAIShot(Aim, bGoal ? .68f : Power, bGoal);
		bool bPass = false;
		if (!bShot && (Carrier->IsKeeper() || bPressed || MatchCarry.Fraction() > .40f))
		{
			const double Side = Position.Y >= 0 ? -1.0 : 1.0;
			bPass = Carrier->TryAIPass(FVector(Attack, .22 * Side, 0).GetSafeNormal())
				|| Carrier->TryAIPass(FVector(Attack * .40, Side, 0).GetSafeNormal())
				|| Carrier->TryAIPass(FVector(-Attack, 0, 0));
		}
		if (!bShot && !bPass && (MatchCarry.Fraction() > .64f || Carrier->IsKeeper()))
		{
			if (bPressed || Carrier->IsKeeper() || MatchCarry.Catches > 1 || !Carrier->TrySolo())
			{
				Carrier->ClearToward(Position + FVector(Attack * 2800.0, -Position.Y * .40, 0));
			}
		}
		DecisionTime = AI.ThinkDelay;
	}
	GuideMatchSide(true, Ball, Carrier, DeltaSeconds);
	GuideMatchSide(false, Ball, Carrier, DeltaSeconds);
	// In AI-vs-AI spectator sim, mirror a human tapping LB off-ball to track the active home chaser (no gameplay/AI impact).
	if (Controller->IsSimulationSpectator() && (!Carrier || !Carrier->IsHome()) && HomeChaser.IsValid())
	{
		const AHurlingPlayer* CurrentSpec = Controller->GetCameraHurler();
		if (!CurrentSpec || (CurrentSpec != HomeChaser.Get()
			&& FVector::Dist2D(HomeChaser->GetActorLocation(), Ball) + 600.0 < FVector::Dist2D(CurrentSpec->GetActorLocation(), Ball)))
		{
			Controller->SelectHurler(*HomeChaser, true);
		}
	}
}

void AHurlingPracticeMode::GuideMatchSide(bool bHome, const FVector& Ball, AHurlingPlayer* Carrier, float DeltaSeconds)
{
	const auto& Team = GetMatchTeam(bHome);
	const bool bAttacking = Carrier && Carrier->IsHome() == bHome;
	const double Attack = AttackEnd(bHome);
	const auto* Receiver = Sliotar->GetReceiver();
	const FVector BallVelocity = Sliotar->GetFlightVelocity();
	const double Horizon = Ball.Z > 120 ? .55 : .18;
	const FVector Pursuit = Sliotar->GetPuckOutFlightOrigin() ? PuckOutContestPoint()
		: Carrier ? Carrier->GetActorLocation() + Carrier->GetVelocity() * .15
		: Ball + (BallVelocity * Horizon).GetClampedToMaxSize2D(1450);
	auto& Chaser = bHome ? HomeChaser : AwayChaser;
	AHurlingPlayer* Nearest = bAttacking ? nullptr : NearestMatchPlayer(bHome, Pursuit);
	if (!Nearest || !Chaser.IsValid() || FVector::Dist2D(Nearest->GetActorLocation(), Pursuit) + 360.0
		< FVector::Dist2D(Chaser->GetActorLocation(), Pursuit))
	{
		Chaser = Nearest;
	}
	// Bring a second nearby player into contested breakdowns so midfield play forms realistic hurling clusters.
	AHurlingPlayer* SupportChaser = !bAttacking && Chaser.IsValid()
		? NearestMatchPlayer(bHome, Pursuit, Chaser.Get()) : nullptr;
	if (SupportChaser && (SupportChaser->IsPlayerControlled()
		|| FVector::DistSquared2D(SupportChaser->GetActorLocation(), Pursuit) > FMath::Square(1650.0)))
	{
		SupportChaser = nullptr;
	}
	AHurlingPlayer* Outlet[2] = {};
	FVector Runs[2];
	if (bAttacking)
	{
		for (int32 Side = 0; Side < 2; ++Side)
		{
			Runs[Side] = InsidePitch(Ball + FVector(Attack * (Side == 0 ? 1080.0 : -370.0), Side == 0 ? -1040.0 : 1210.0, 0));
			double Best = FMath::Square(2450.0);
			for (AHurlingPlayer* Candidate : Team)
			{
				if (Candidate == Carrier || Candidate->IsKeeper() || Candidate->IsPlayerControlled() || Candidate == Outlet[0])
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
			Player->GuideTo(InsidePitch(Position + FVector(Attack * 900, -Position.Y * .30, 0)), .76f, false, DeltaSeconds);
			continue;
		}
		if (Player == Receiver)
		{
			Player->GuideTo(PassRunTarget, .98f, false, DeltaSeconds);
			continue;
		}
		if (Player->IsKeeper())
		{
			double Cover = FMath::Clamp(Ball.Y * .18, -245.0, 245.0);
			double Depth = -KeeperLine * Attack;
			if (Sliotar->GetState() == ESliotarState::Shot && BallVelocity.X * Attack < -300)
			{
				const double Travel = FMath::Clamp((Depth - Ball.X) / BallVelocity.X, 0.0, 1.5);
				Cover = FMath::Clamp(Ball.Y + Travel * BallVelocity.Y, -245.0, 245.0);
			}
			if (Sliotar->GetState() == ESliotarState::Loose && IsKeeperPickupArea(Ball, -Attack))
			{
				Depth = Ball.X;
				Cover = Ball.Y;
			}
			Player->GuideTo(FVector(Depth, Cover, 0), .90f, true, DeltaSeconds);
			continue;
		}
		if (Player == Chaser.Get())
		{
			if (Carrier && Carrier->GetFeintState().ShouldFreezeDefender(Carrier->GetActorLocation(), Position))
			{
				// Dummy strike feint caught the defender flat-footed!
				Player->GuideTo(Position, 0.f, true, DeltaSeconds);
				continue;
			}
			const FAIProfile& AI = AIProfiles[static_cast<int32>(bHome ? EDifficulty::Senior : MatchOptions.Difficulty)];
			Player->GuideTo(InsidePitch(Pursuit), AI.ChasePace, false, DeltaSeconds);
			if (Carrier)
			{
				const double GapSq = FVector::DistSquared2D(Position, Ball);
				bool bJostleDispossessed = false;
				if (GapSq < FMath::Square(FHurlingJostleState::EngageDistanceCm))
				{
					bJostleDispossessed = Carrier->TickJostleWith(*Player, DeltaSeconds);
				}
				if (!bJostleDispossessed && GapSq < FMath::Square(144.0))
				{
					Player->TickAIPokePressure(DeltaSeconds, AI.TackleTelegraph, AI.TackleCooldown);
				}
				else
				{
					Player->ResetAIPokePressure();
				}
			}
			else
			{
				Player->ResetAIPokePressure();
			}
			continue;
		}
		if (Player == SupportChaser)
		{
			const FAIProfile& AI = AIProfiles[static_cast<int32>(bHome ? EDifficulty::Senior : MatchOptions.Difficulty)];
			const double SideSign = Position.Y >= Pursuit.Y ? 1.0 : -1.0;
			const FVector SupportSpot = Pursuit + FVector(-Attack * 180.0, SideSign * 210.0, 0.0);
			Player->GuideTo(InsidePitch(SupportSpot), AI.ChasePace * .94f, false, DeltaSeconds);
			continue;
		}
		if (Player == Outlet[0] || Player == Outlet[1])
		{
			Player->GuideTo(Runs[Player == Outlet[0] ? 0 : 1], .92f, false, DeltaSeconds);
			continue;
		}
		FVector Shape = Formation(Index, Attack);
		const double Shift = FMath::Clamp(Ball.X * .68 + (bAttacking ? 540.0 : -310.0) * Attack, -4200.0, 4200.0);
		// Compress the unit toward the end in play instead of stacking several lines on one point.
		Shape.X = Shape.X * (1.0 - FMath::Abs(Shift) * .000071) + Shift;
		Shape.Y = Shape.Y * .86 + Ball.Y * .26;
		if (!bAttacking && Index <= 6 && Ball.X * Attack < -900)
		{
			const AHurlingPlayer* Mark = nullptr;
			double Best = FMath::Square(1550.0);
			for (const AHurlingPlayer* Candidate : GetMatchTeam(!bHome))
			{
				if (Candidate != Carrier && !Candidate->IsKeeper() && !AssignedMarks.Contains(Candidate))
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
				AssignedMarks.Add(Mark);
				const FVector GoalSide = Mark->GetActorLocation() - FVector(Attack * 260.0, 0, 0);
				Shape = FMath::Lerp(Shape, GoalSide, .54);
			}
		}
		const bool bInLane = !bAttacking && FVector::DistSquared2D(Position, Ball) < FMath::Square(1200.0);
		Player->GuideTo(InsidePitch(Shape), bAttacking ? .83f : .87f, bInLane, DeltaSeconds);
	}
}
