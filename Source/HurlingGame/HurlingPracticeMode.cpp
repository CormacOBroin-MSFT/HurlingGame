#include "HurlingPracticeMode.h"

#include "Engine/World.h"
#include "GameFramework/PlayerStart.h"
#include "HurlingGame.h"
#include "HurlingHUD.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingSliotar.h"
#include "Kismet/GameplayStatics.h"

namespace
{
	using namespace HurlingPractice;
	constexpr float ClearanceWarning = 1.15f;
	constexpr float ClearanceStart = 1.65f;

	FTransform At(double X, double Y, double Yaw = 0.0)
	{
		return FTransform(FRotator(0, Yaw, 0), FVector(X, Y, CapsuleHalfHeight + 2.0));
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
}

void AHurlingPracticeMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);
	bContactDrill = !UGameplayStatics::HasOption(Options, TEXT("SoloPractice"));

	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Pitch = GetWorld()->SpawnActor<AHurlingPitch>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
	const FVector Mark = HurlingPractice::StartTransform().GetLocation();
	const APlayerStart* PlayerStart = GetWorld()->SpawnActor<APlayerStart>(Mark, FRotator::ZeroRotator, Spawn);
	Sliotar = GetWorld()->SpawnActor<AHurlingSliotar>(Mark, FRotator::ZeroRotator, Spawn);
	if (!Pitch || !PlayerStart || !Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Failed to spawn the practice stadium, starting mark, or sliotar."));
	}
	if (Pitch)
	{
		Pitch->ShowPassGates(!bContactDrill);
	}
}

void AHurlingPracticeMode::RestartPlayer(AController* NewPlayer)
{
	RestartPlayerAtTransform(NewPlayer, HurlingPractice::StartTransform());
	if (auto* PlayerController = Cast<AHurlingPracticeController>(NewPlayer))
	{
		Captain = Cast<AHurlingPlayer>(PlayerController->GetPawn());
		if (Captain && Sliotar)
		{
			SetContactDrill(*PlayerController, bContactDrill);
		}
	}
}

AHurlingPlayer* AHurlingPracticeMode::SpawnHurler(const FTransform& Transform, EHurlerRole InRole)
{
	AHurlingPlayer* Hurler = GetWorld()->SpawnActorDeferred<AHurlingPlayer>(DefaultPawnClass, Transform, nullptr,
		nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (Hurler)
	{
		Hurler->SetDrillRole(InRole);
		Hurler->FinishSpawning(Transform);
	}
	return Hurler;
}

bool AHurlingPracticeMode::SpawnDrillPlayers()
{
	using namespace HurlingPractice;
	if (!IsValid(Teammate))
	{
		Teammate = SpawnHurler(At(StartX + 680, -660), EHurlerRole::Support);
	}
	if (!IsValid(Visitor))
	{
		Visitor = SpawnHurler(At(StartX + 1360, -180, 180), EHurlerRole::Visitor);
	}
	if (!IsValid(Keeper))
	{
		Keeper = SpawnHurler(At(KeeperLine, 0, 180), EHurlerRole::Keeper);
	}
	if (!Teammate || !Visitor || !Keeper)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Unable to spawn the contact drill's runners or keeper."));
		return false;
	}
	return true;
}

void AHurlingPracticeMode::SetContactDrill(AHurlingPracticeController& Controller, bool bEnabled)
{
	if (!Captain || !Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Cannot change Ashfield drills without the captain and sliotar."));
		return;
	}
	bContactDrill = bEnabled && SpawnDrillPlayers();
	Contest = {};
	ResetDrill(Controller, false);
	Sliotar->ClearHistory();
	if (!bContactDrill)
	{
		for (AHurlingPlayer* Hurler : {Teammate.Get(), Visitor.Get(), Keeper.Get()})
		{
			if (IsValid(Hurler))
			{
				Hurler->Destroy();
			}
		}
		Teammate = Visitor = Keeper = nullptr;
	}
	if (Pitch)
	{
		Pitch->ShowPassGates(!bContactDrill);
	}
	if (bEnabled && !bContactDrill)
	{
		NotifyPlayer(TEXT("2-on-1 unavailable. Solo practice is active."));
	}
}

void AHurlingPracticeMode::ResetDrill(AHurlingPracticeController& Controller, bool bDefending)
{
	using namespace HurlingPractice;
	if (!Captain || !Sliotar)
	{
		return;
	}
	if (bDefending && !bContactDrill)
	{
		NotifyPlayer(TEXT("Switch to 2-on-1 to start a defensive rep."));
		return;
	}

	Controller.SelectHurler(*Captain, false);
	const bool bCaptainReady = Captain->ResetAt(StartTransform());
	const bool bOthersReady = !bContactDrill
		|| (Teammate->ResetAt(bDefending ? At(StartX + 80, 650) : At(StartX + 680, -660))
			&& Visitor->ResetAt(bDefending ? At(StartX + 800, 0, 180) : At(StartX + 1360, -180, 180))
			&& Keeper->ResetAt(At(KeeperLine, 0, 180)));
	if (!bCaptainReady || !bOthersReady)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("One or more hurlers could not return to their drill starting position."));
		NotifyPlayer(TEXT("Reset failed. Restart the play session."));
		return;
	}

	VisitorCarryTime = VisitorPressureTime = 0.f;
	bRepEngaged = bDefending;
	Sliotar->GiveTo(bDefending ? *Visitor : *Captain);
	NotifyPlayer(bDefending ? TEXT("Rival on the ball. Win it or block the clearance.")
		: bContactDrill ? TEXT("Pass to the blue runner or take on the rival.") : TEXT("Back on the mark."));
}

bool AHurlingPracticeMode::IsClearanceComing() const
{
	return bContactDrill && Sliotar->GetCarrier() == Visitor && VisitorCarryTime >= ClearanceWarning;
}

AHurlingPlayer* AHurlingPracticeMode::GetTeammate(const AHurlingPlayer& Player) const
{
	return bContactDrill ? (&Player == Captain ? Teammate.Get() : &Player == Teammate ? Captain.Get() : nullptr) : nullptr;
}

AHurlingPlayer* AHurlingPracticeMode::GetVisitor() const { return Visitor; }
AHurlingPlayer* AHurlingPracticeMode::GetKeeper() const { return Keeper; }

AHurlingPlayer* AHurlingPracticeMode::FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const
{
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

void AHurlingPracticeMode::LinkPass(AHurlingPlayer& Passer, const FVector& Direction)
{
	AHurlingPlayer* Runner = FindReceiver(Passer, Direction);
	if (!Runner)
	{
		Passer.ShowCue(TEXT("Aim toward your teammate to pass."));
		return;
	}
	const FVector Origin = Sliotar->GetActorLocation();
	const double Distance = FVector::Dist2D(Origin, Runner->GetActorLocation());
	const double Flight = FMath::Clamp(Distance / 1950.0, .22, 1.28);
	const FVector Running = FVector(Runner->GetVelocity().X, Runner->GetVelocity().Y, 0);
	const FVector Target = OnPitch(Runner->GetActorLocation() + Running * Flight + FVector(0, 0, 34));
	PassRunTarget = OnPitch(Target + Running.GetSafeNormal2D() * 105);
	FVector Velocity = (Target - Origin) / Flight;
	Velocity.Z -= .5 * GetWorld()->GetGravityZ() * Flight;
	Sliotar->Pass(Velocity, Runner, false);
	Passer.ShowCue(TEXT("Pass played into your teammate's run."));
}

void AHurlingPracticeMode::SwitchSupport(AHurlingPracticeController& Controller)
{
	if (AHurlingPlayer* Controlled = Cast<AHurlingPlayer>(Controller.GetPawn()))
	{
		if (AHurlingPlayer* Other = GetTeammate(*Controlled))
		{
			if (Sliotar->GetCarrier() && Sliotar->GetCarrier()->IsHome())
			{
				Controlled->ShowCue(TEXT("Pass to switch while your side has the ball."));
			}
			else
			{
				Controller.SelectHurler(*Other, true);
			}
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

void AHurlingPracticeMode::OnCollection(AHurlingPlayer& Collector)
{
	if (bContactDrill && Collector.IsHome())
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
		NotifyPlayer(TEXT("The rival recovered the sliotar."));
	}
}

void AHurlingPracticeMode::ResolveContact(AHurlingPlayer& Initiator, HurlingPractice::EContact Action, const FVector& Approach)
{
	using HurlingPractice::EContact;
	AHurlingPlayer* Opponent = Sliotar->GetCarrier();
	const bool bChallengingCarrier = Opponent && Opponent->IsHome() != Initiator.IsHome();
	if (!bChallengingCarrier && Action == EContact::Shoulder && Initiator.HasSliotar())
	{
		Opponent = Visitor;
		if (!Initiator.IsHome())
		{
			Opponent = FVector::DistSquared2D(Initiator.GetActorLocation(), Captain->GetActorLocation())
				< FVector::DistSquared2D(Initiator.GetActorLocation(), Teammate->GetActorLocation()) ? Captain : Teammate;
		}
	}
	else if (!bChallengingCarrier)
	{
		Opponent = nullptr;
	}
	if (!Opponent)
	{
		Initiator.ShowCue(TEXT("Challenge the ball carrier or protect your own carry."));
		return;
	}

	const FVector Offset = Opponent->GetActorLocation() - Initiator.GetActorLocation();
	const FVector Toward = Offset.GetSafeNormal2D();
	const double Distance = Offset.Size2D();
	const bool bPoke = Action == EContact::Poke;
	if (Distance > (bPoke ? 190.0 : 155.0) || FMath::Abs(Offset.Z) > 85
		|| FVector::DotProduct(Initiator.GetActorForwardVector(), Toward) < .20)
	{
		Initiator.ShowCue(TEXT("Missed. Get close and face the challenge."));
		return;
	}

	const double Side = FVector::DotProduct(Opponent->GetActorForwardVector(), Toward);
	if (bPoke && Opponent->IsGuarding() && Side < -.12)
	{
		Initiator.ShowCue(TEXT("Shielded. Try the open side."));
		return;
	}
	const bool bShoulder = !bPoke && FMath::Abs(Side) < .70 && FVector::DotProduct(Approach, Toward) > 230.0;
	const bool bSpill = bChallengingCarrier && (bPoke || bShoulder);
	Opponent->ReceiveContact(Toward * (bPoke ? 85.0 : bShoulder ? 435.0 : 235.0),
		bPoke ? .18f : bShoulder ? .29f : .16f);
	if (bSpill)
	{
		const FVector Sideways = FVector::CrossProduct(FVector::UpVector, Toward);
		Sliotar->KnockLoose(Sliotar->GetActorLocation(), Toward * 350.0 + Sideways * 315.0 + FVector(0, 0, 85));
	}
	if (Initiator.IsHome())
	{
		Contest.Tackles += bSpill ? 1 : 0;
		Contest.Shoulders += bShoulder ? 1 : 0;
		Contest.Nudges += !bPoke && !bShoulder ? 1 : 0;
	}
	if (!Initiator.IsHome() && bSpill)
	{
		NotifyPlayer(TEXT("Tackled! The sliotar is loose."));
	}
	Initiator.ShowCue(bPoke ? TEXT("Poke tackle. Sliotar loose!")
		: bShoulder ? (bSpill ? TEXT("Shoulder won. Sliotar loose!") : TEXT("Shoulder won. Space to play."))
		: TEXT("Nudge. No change of possession."));
}

bool AHurlingPracticeMode::ContestFlight(const FVector& Previous, const FVector& Current)
{
	using namespace HurlingPractice;
	const AHurlingPlayer* Sender = Sliotar->GetLauncher();
	if (!bContactDrill || !Sender
		|| (Sliotar->GetState() == ESliotarState::Shot && Sliotar->GetLastShot().Result != EResult::Unresolved))
	{
		return false;
	}
	const FVector Step = Current - Previous;
	const FVector Inbound = -Step.GetSafeNormal2D();
	AHurlingPlayer* Receiver = Sliotar->GetReceiver();
	TOptional<double> First = Receiver
		? FlightEntry(Previous, Step, Receiver->GetActorLocation() + FVector(0, 0, 33), 113.0) : TOptional<double>();
	AHurlingPlayer* Blocker = nullptr;

	for (AHurlingPlayer* Candidate : {Captain.Get(), Teammate.Get(), Visitor.Get()})
	{
		if (!Candidate || Candidate->IsHome() == Sender->IsHome() || !Candidate->IsGuarding()
			|| FVector::DotProduct(Inbound, Candidate->GetActorForwardVector()) < .23)
		{
			continue;
		}
		const FVector Reach = Candidate->GetActorLocation() + Candidate->GetActorForwardVector() * 38 + FVector(0, 0, 46);
		const TOptional<double> Hit = FlightEntry(Previous, Step, Reach, 105);
		if (Hit.IsSet() && (!First.IsSet() || *Hit <= *First))
		{
			First = Hit;
			Blocker = Candidate;
		}
	}
	if (IsValid(Keeper) && Sender->IsHome() && Sliotar->GetState() == ESliotarState::Shot && Step.X > 0)
	{
		const FVector Reach = Keeper->GetActorLocation() + FVector(-38, 0, 12);
		const TOptional<double> Save = FlightEntry(Previous, Step, Reach, 102);
		if (Save.IsSet() && (!First.IsSet() || *Save < *First))
		{
			const FVector Hit = Previous + Step * *Save;
			if (Hit.X < GoalLine)
			{
				const double Side = Hit.Y < Keeper->GetActorLocation().Y ? -1.0 : 1.0;
				Keeper->ReactToSave(Hit);
				Sliotar->ParryShot(Hit, FVector(-510, Side * 570, 190));
				NotifyPlayer(TEXT("Keeper saved it. Follow the rebound."));
				return true;
			}
		}
	}
	if (Blocker)
	{
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Inbound);
		const FVector Hit = Previous + Step * *First;
		Sliotar->KnockLoose(Hit, Inbound * 320.0 + Side * 530.0 + FVector(0, 0, 160));
		if (Blocker->IsHome())
		{
			++Contest.Blocks;
		}
		NotifyPlayer(Blocker->IsHome() ? TEXT("Blocked! Chase the loose sliotar.") : TEXT("The rival got a hurley on it."));
		return true;
	}
	if (Receiver && First.IsSet())
	{
		Sliotar->GiveTo(*Receiver);
		++Contest.Links;
		OnCollection(*Receiver);
		Receiver->ShowCue(TEXT("Pass received. You're the runner now."));
		return true;
	}
	return false;
}

void AHurlingPracticeMode::TickSupport(AHurlingPlayer& Runner, const AHurlingPlayer& Controlled, float DeltaSeconds)
{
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

void AHurlingPracticeMode::TickVisitor(float DeltaSeconds)
{
	using namespace HurlingPractice;
	const AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const FVector Ball = Sliotar->GetActorLocation();
	const FVector Position = Visitor->GetActorLocation();
	if (Carrier == Visitor)
	{
		VisitorPressureTime = 0.f;
		VisitorCarryTime += DeltaSeconds;
		Visitor->GuideTo(FVector(StartX + 365, 0, 0), VisitorCarryTime < ClearanceWarning ? .56f : 0.f, false, DeltaSeconds);
		if (VisitorCarryTime >= ClearanceStart)
		{
			Visitor->ClearToward(FVector(StartX - 2200, 0, 0));
		}
		return;
	}
	VisitorCarryTime = 0.f;
	if (Carrier)
	{
		const FVector ToGoal = (FVector(GoalLine, 0, 0) - Carrier->GetActorLocation()).GetSafeNormal2D();
		const double Gap = FVector::Dist2D(Position, Carrier->GetActorLocation());
		const bool bJockey = Gap < 460;
		Visitor->GuideTo(OnPitch(Carrier->GetActorLocation() + ToGoal * (Gap < 550 ? 133.0 : 265.0)), .93f, bJockey, DeltaSeconds);
		VisitorPressureTime = Gap < 170 ? VisitorPressureTime + DeltaSeconds : 0.f;
		if (VisitorPressureTime > .48f && Visitor->StartContact(EContact::Poke))
		{
			VisitorPressureTime = 0.f;
		}
	}
	else
	{
		VisitorPressureTime = 0.f;
		const bool bLoose = Sliotar->GetState() == ESliotarState::Loose;
		const bool bIncoming = Sliotar->GetLauncher() && Sliotar->GetLauncher()->IsHome();
		const FVector Intercept = FVector(Position.X, Ball.Y, 0);
		Visitor->GuideTo(OnPitch(bLoose ? Ball : Intercept), bLoose ? .81f : .70f, !bLoose && bIncoming, DeltaSeconds);
	}
}

void AHurlingPracticeMode::TickKeeper(float DeltaSeconds)
{
	using namespace HurlingPractice;
	const FVector Ball = Sliotar->GetActorLocation();
	double Cover = Ball.Y * .25;
	if (Sliotar->GetState() == ESliotarState::Shot && Sliotar->GetLastShot().Result == EResult::Unresolved)
	{
		const FVector Velocity = Sliotar->GetFlightVelocity();
		if (Velocity.X > 450)
		{
			const double Arrival = (KeeperLine - Ball.X) / Velocity.X;
			if (Arrival > 0.0 && Arrival < .65)
			{
				const double Height = Ball.Z + Velocity.Z * Arrival + .5 * GetWorld()->GetGravityZ() * FMath::Square(Arrival);
				if (Height <= 215.0)
				{
					Cover = (Ball.Y + Velocity.Y * Arrival) * .38;
				}
			}
		}
	}
	Keeper->GuideTo(FVector(KeeperLine, FMath::Clamp(Cover, -190.0, 190.0), 0), .76f, true, DeltaSeconds);
}

void AHurlingPracticeMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bContactDrill || !IsValid(Teammate) || !IsValid(Visitor) || !IsValid(Keeper) || !Sliotar)
	{
		return;
	}
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const AHurlingPlayer* Controlled = Controller ? Cast<AHurlingPlayer>(Controller->GetPawn()) : nullptr;
	if (Controlled)
	{
		if (AHurlingPlayer* Runner = GetTeammate(*Controlled))
		{
			TickSupport(*Runner, *Controlled, DeltaSeconds);
		}
		bRepEngaged = bRepEngaged || Sliotar->GetCarrier() != Captain
			|| FVector::DistSquared2D(Captain->GetActorLocation(), HurlingPractice::StartTransform().GetLocation()) > FMath::Square(60.0);
		if (bRepEngaged)
		{
			TickVisitor(DeltaSeconds);
		}
		TickKeeper(DeltaSeconds);
	}
}
