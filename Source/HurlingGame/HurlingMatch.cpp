#include "HurlingMatch.h"
#include "HurlingPracticeMode.h"

#include "Engine/World.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingSliotar.h"

namespace
{
	using namespace HurlingPractice;
	using namespace HurlingMatch;

	constexpr double CarryAllowance = 460.0;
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
	LastSwitchAt = -10.0;
	Contest = {};
	RepResult = nullptr;
	Sliotar->ClearHistory();
	PlaceMatchFormation(Controller);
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

void AHurlingPracticeMode::QueueMatchRestart(ERestart Restart, const FVector& Place, bool bHome, const TCHAR* Message, float Delay)
{
	MatchRestart = Restart;
	RestartTime = Delay;
	RestartAt = Place;
	bHomeRestarts = bHome;
	MatchMessage = Message;
	LastMatchCarrier.Reset();
	HomeChaser.Reset();
	AwayChaser.Reset();
	CarryTravel = 0;
	DecisionTime = 0.f;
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
	const bool bThrowIn = Restart == ERestart::ThrowIn || Restart == ERestart::Halftime;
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
		if (!Taker || !Taker->ResetAt(AtMark(Location, AttackEnd(bHomeRestarts))))
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("No available hurler for the match restart; dropping the ball at the mark."));
			Taker = nullptr;
		}
	}
	MatchRestart = ERestart::None;
	Sliotar->PlaceLoose(FVector(Location.X, Location.Y, bThrowIn ? 195.0 : BallRadius));
	if (Taker)
	{
		Sliotar->GiveTo(*Taker);
		DecisionTime = .32f;
	}
	if (!bThrowIn)
	{
		AHurlingPlayer* Next = bHomeRestarts && Taker ? Taker : NearestMatchPlayer(true, Location);
		if (Next)
		{
			Controller.SelectHurler(*Next, true);
		}
	}
	NotifyPlayer(MatchMessage);
}

bool AHurlingPracticeMode::CanCollectMatchBall(const AHurlingPlayer& Player) const
{
	if (!IsMatch())
	{
		return true;
	}
	const FVector Ball = Sliotar->GetActorLocation();
	return FMath::Abs(Ball.X) < GoalLine && FMath::Abs(Ball.Y) < Touchline
		&& (Player.IsPlayerControlled() || Player.IsKeeper() || &Player == (Player.IsHome() ? HomeChaser.Get() : AwayChaser.Get())
			|| FVector::DistSquared2D(Ball, Player.GetActorLocation()) < FMath::Square(52.0));
}

float AHurlingPracticeMode::GetCarryFraction() const
{
	return IsMatch() ? static_cast<float>(FMath::Clamp(CarryTravel / CarryAllowance, 0.0, 1.0)) : 0.f;
}

void AHurlingPracticeMode::ObserveMatchBall(const FVector& Previous, const FVector& Current)
{
	if (IsPlayStopped())
	{
		return;
	}
	const TOptional<FExit> Cross = CrossBoundary(Previous, Current);
	if (!Cross)
	{
		return;
	}
	const AHurlingPlayer* Touch = Sliotar->GetLastTouch();
	if (Cross->End == 0)
	{
		const bool bRestartHome = !Touch || !Touch->IsHome();
		QueueMatchRestart(ERestart::Sideline, Cross->At, bRestartHome,
			bRestartHome ? TEXT("Ashfield sideline cut") : TEXT("Rivals sideline cut"));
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
			bAttackHome ? (bGoal ? TEXT("ASHFIELD GOAL - rivals puck-out") : TEXT("ASHFIELD POINT - rivals puck-out"))
				: (bGoal ? TEXT("RIVALS GOAL - Ashfield puck-out") : TEXT("RIVALS POINT - Ashfield puck-out")), 1.65f);
	}
	else if (Touch && Touch->IsHome() != bAttackHome)
	{
		QueueMatchRestart(ERestart::SixtyFive, FVector(Cross->End * (GoalLine - 6500.0), Cross->At.Y, 0), bAttackHome,
			bAttackHome ? TEXT("Ashfield 65") : TEXT("Rivals 65"));
	}
	else
	{
		QueueMatchRestart(ERestart::PuckOut, FVector(Cross->End * (GoalLine - 320.0), 0, 0), !bAttackHome,
			bDirectAttackingHandPass && (Cross->Score == EResult::Goal || Cross->Score == EResult::Point) ? TEXT("No score from a hand pass")
				: bAttackHome ? TEXT("Wide - rivals puck-out") : TEXT("Wide - Ashfield puck-out"));
	}
}

void AHurlingPracticeMode::TickMatch(float DeltaSeconds)
{
	auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	if (!Controller || !Sliotar || HomeTeam.Num() != TeamSize || AwayTeam.Num() != TeamSize)
	{
		return;
	}
	if (MatchRestart != ERestart::None)
	{
		if (MatchRestart != ERestart::FullTime && (RestartTime -= DeltaSeconds) <= 0.f)
		{
			TakeMatchRestart(*Controller);
		}
		return;
	}
	MatchTimeLeft = FMath::Max(0.f, MatchTimeLeft - DeltaSeconds);
	if (MatchTimeLeft <= 0.f)
	{
		QueueMatchRestart(MatchHalf == 1 ? ERestart::Halftime : ERestart::FullTime, FVector::ZeroVector, true,
			MatchHalf == 1 ? TEXT("HALF-TIME - switching ends")
			: HomeScore.Total() > AwayScore.Total() ? TEXT("FULL-TIME - Ashfield win")
			: HomeScore.Total() < AwayScore.Total() ? TEXT("FULL-TIME - rivals win") : TEXT("FULL-TIME - draw"), 3.f);
		return;
	}
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const FVector Ball = Sliotar->GetActorLocation();
	if (Carrier && Sliotar->GetState() == ESliotarState::Carried)
	{
		const FVector At = Carrier->GetActorLocation();
		CarryTravel = Carrier == LastMatchCarrier ? CarryTravel + FVector::Dist2D(At, PreviousCarryPosition) : 0.0;
		LastMatchCarrier = Carrier;
		PreviousCarryPosition = At;
		if (CarryTravel > CarryAllowance)
		{
			QueueMatchRestart(ERestart::Free, At, !Carrier->IsHome(),
				Carrier->IsHome() ? TEXT("Overcarrying - rivals free") : TEXT("Overcarrying - Ashfield free"));
			return;
		}
	}
	else
	{
		LastMatchCarrier.Reset();
		CarryTravel = 0.0;
	}
	DecisionTime = FMath::Max(0.f, DecisionTime - DeltaSeconds);
	if (Carrier && !Carrier->IsPlayerControlled() && DecisionTime <= 0.f && !Carrier->IsChargingShot())
	{
		const double Attack = Carrier->AttackEnd();
		const FVector Position = Carrier->GetActorLocation();
		const double Range = GoalLine - Position.X * Attack;
		const FVector Aim = (FVector(GoalLine * Attack, 0, 0) - Position).GetSafeNormal2D();
		const bool bInRange = Range < 3775 && Range > 500 && Aim.X * Attack > .72;
		const bool bGoal = Range < 1700 && FMath::Abs(Position.Y) < 730;
		const bool bShot = bInRange && Carrier->TryAIShot(Aim, bGoal ? .58f : .91f, bGoal);
		const AHurlingPlayer* Pressure = NearestMatchPlayer(!Carrier->IsHome(), Position);
		const bool bPressed = Pressure && FVector::DistSquared2D(Position, Pressure->GetActorLocation()) < FMath::Square(520.0);
		bool bPass = false;
		if (!bShot && (Carrier->IsKeeper() || bPressed || CarryTravel > 230.0))
		{
			const double Side = Position.Y >= 0 ? -1.0 : 1.0;
			bPass = Carrier->TryAIPass(FVector(Attack, .22 * Side, 0).GetSafeNormal())
				|| Carrier->TryAIPass(FVector(Attack * .40, Side, 0).GetSafeNormal())
				|| Carrier->TryAIPass(FVector(-Attack, 0, 0));
		}
		if (!bShot && !bPass && (CarryTravel > 300.0 || Carrier->IsKeeper()))
		{
			Carrier->ClearToward(Position + FVector(Attack * 2800.0, -Position.Y * .40, 0));
		}
		DecisionTime = .22f;
	}
	GuideMatchSide(true, Ball, Carrier, DeltaSeconds);
	GuideMatchSide(false, Ball, Carrier, DeltaSeconds);
}

void AHurlingPracticeMode::GuideMatchSide(bool bHome, const FVector& Ball, AHurlingPlayer* Carrier, float DeltaSeconds)
{
	const auto& Team = GetMatchTeam(bHome);
	const bool bAttacking = Carrier && Carrier->IsHome() == bHome;
	const double Attack = AttackEnd(bHome);
	auto& Chaser = bHome ? HomeChaser : AwayChaser;
	AHurlingPlayer* Nearest = bAttacking ? nullptr : NearestMatchPlayer(bHome, Ball);
	if (!Nearest || !Chaser.IsValid() || FVector::Dist2D(Nearest->GetActorLocation(), Ball) + 360.0
		< FVector::Dist2D(Chaser->GetActorLocation(), Ball))
	{
		Chaser = Nearest;
	}
	const AHurlingPlayer* Receiver = Sliotar->GetReceiver();
	const FVector BallVelocity = Sliotar->GetFlightVelocity();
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
			const FVector Target = Carrier ? Carrier->GetActorLocation() + Carrier->GetVelocity() * .15
				: Ball + (BallVelocity * .18).GetClampedToMaxSize2D(430.0);
			Player->GuideTo(InsidePitch(Target), 1.16f, false, DeltaSeconds);
			if (Carrier && FVector::DistSquared2D(Position, Ball) < FMath::Square(154.0))
			{
				Player->StartContact(EContact::Poke);
			}
			continue;
		}
		FVector Shape = Formation(Index, Attack);
		const double Shift = FMath::Clamp(Ball.X * .68 + (bAttacking ? 540.0 : -310.0) * Attack, -4200.0, 4200.0);
		// Compress the unit toward the end in play instead of stacking several lines on one point.
		Shape.X = Shape.X * (1.0 - FMath::Abs(Shift) * .000071) + Shift;
		Shape.Y = Shape.Y * .86 + Ball.Y * .26;
		if (!bAttacking && Index <= 6 && Ball.X * Attack < -900)
		{
			const AHurlingPlayer* Mark = NearestMatchPlayer(!bHome, Shape, Carrier);
			if (Mark && FVector::DistSquared2D(Shape, Mark->GetActorLocation()) < FMath::Square(1550.0))
			{
				const FVector GoalSide = Mark->GetActorLocation() - FVector(Attack * 260.0, 0, 0);
				Shape = FMath::Lerp(Shape, GoalSide, .54);
			}
		}
		const bool bInLane = !bAttacking && FVector::DistSquared2D(Position, Ball) < FMath::Square(1200.0);
		Player->GuideTo(InsidePitch(Shape), bAttacking ? .83f : .87f, bInLane, DeltaSeconds);
	}
}
