#include "HurlingSliotar.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HurlPlaytestSim.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfShellActor.h"
#include "HurlingVenue.h"
#include "HurlingVisuals.h"
#include "Kismet/GameplayStatics.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "SliotarPredictor.h"
#include "SliotarStateComponent.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"

AHurlingSliotar::AHurlingSliotar()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Sliotar"));
	SetRootComponent(Mesh);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	Mesh->SetStaticMesh(Sphere.Object);
	BaseMaterial = HurlingVisuals::FindTintMaterial();
	HurleySound = HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_Hurley"));
	BounceSound = HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_Bounce"));
	PostSound = HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_Post"));
	ScoreSound = HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_ScoreCrowd"));
	NetSound = HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_NetHit"));
	Mesh->SetRelativeScale3D(FVector(2 * HurlingPractice::BallRadius / 100.0));
	Mesh->SetCollisionProfileName(TEXT("PhysicsActor"));
	Mesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	Mesh->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetUseCCD(true);
	Mesh->SetNotifyRigidBodyCollision(true);
	Mesh->SetLinearDamping(0.015f);
	Mesh->SetAngularDamping(0.55f);

	StateComponent = CreateDefaultSubobject<USliotarStateComponent>(TEXT("SliotarState"));
}

void AHurlingSliotar::BeginPlay()
{
	Super::BeginPlay();
	if (Mesh->GetStaticMesh() && BaseMaterial)
	{
		Mesh->SetMaterial(0, HurlingVisuals::Tint(BaseMaterial, Mesh, FColor(255, 235, 181)));
	}
	else
	{
		UE_LOG(LogHurlingGame, Error, TEXT("The sliotar sphere mesh or material could not be loaded."));
	}
	// The authored leather sliotar (7 cm across) rides the physics sphere, enlarged to the same readable gameplay size.
	if (UStaticMesh* Leather = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Pitch/Sliotar"), TEXT("SM_Sliotar")))
	{
		auto* Visual = NewObject<UStaticMeshComponent>(this, TEXT("SliotarLeatherVisual"));
		Visual->SetupAttachment(Mesh);
		Visual->SetStaticMesh(Leather);
		Visual->SetRelativeScale3D(FVector(100.0 / 7.0));
		Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Visual->SetCanEverAffectNavigation(false);
		Visual->RegisterComponent();
		LeatherVisual = Visual;
		Mesh->SetVisibility(false);
	}
	UPhysicalMaterial* Leather = NewObject<UPhysicalMaterial>(this, TEXT("SliotarLeather"));
	Leather->Friction = 0.46f;
	Leather->Restitution = 0.48f;
	Mesh->SetPhysMaterialOverride(Leather);
	Mesh->SetMassOverrideInKg(NAME_None, 0.11f, true);
	Mesh->OnComponentHit.AddDynamic(this, &AHurlingSliotar::OnBallHit);
}

void AHurlingSliotar::GiveTo(AHurlingPlayer& Player)
{
	const bool bNewCarrier = Carrier.Get() != &Player;
	const bool bWasInAir = (State == ESliotarState::Pass || State == ESliotarState::Shot)
		&& GetActorLocation().Z > 45.0;
	if (!IsInPossession())
	{
		if (State == ESliotarState::Shot && LastShot.Result == HurlingPractice::EResult::Unresolved)
		{
			LastShot.Result = HurlingPractice::EResult::Reset;
		}
		Mesh->SetSimulatePhysics(false);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	else if (Carrier.Get() != &Player)
	{
		Carrier->LoseSliotar();
	}
	Carrier = &Player;
	if (bNewCarrier)
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			Stats->EndPass(GetActorLocation(), Player.IsHome());
			const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>();
			if (!MatchState->IsSetPieceTaker(Player))
			{
				Stats->Collect(GetWorld()->GetTimeSeconds());
			}
		}
	}
	MarkTouch(Player);
	FlightTrail.Reset();
	Launcher.Reset();
	PuckOutFlightOrigin.Reset();
	PassReceiver.Reset();
	Dispossessed.Reset();
	LastTackler.Reset();
	bPracticeGatePass = false;
	bNetContactPending = false;
	NetContactAt.Reset();
	SpilledAt = -1.0;
	MoveWithCarrier(Player, false);
	PreviousBallLocation = GetActorLocation();
	if (StateComponent)
	{
		StateComponent->NotifyPossessionGained(&Player, bWasInAir);
	}
}

void AHurlingSliotar::MoveWithCarrier(const AHurlingPlayer& Player, bool bSolo, bool bBasContact)
{
	check(Carrier.Get() == &Player);
	const FVector Position = Player.CarryPosition();
	if (bBasContact && HurleySound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, HurleySound, Position, .32f, 1.26f);
	}
	State = bSolo ? ESliotarState::Solo : ESliotarState::Carried;
	SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);
	if (StateComponent)
	{
		StateComponent->NotifySoloState(const_cast<AHurlingPlayer*>(&Player), bSolo);
	}
}

void AHurlingSliotar::PlaceLoose(const FVector& Position)
{
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
	{
		Stats->EndPass(GetActorLocation());
		Stats->EndShot();
		Stats->AbandonPossession();
	}
	if (AHurlingPlayer* PreviousCarrier = Carrier.Get())
	{
		PreviousCarrier->LoseSliotar();
	}
	Launcher.Reset();
	PassReceiver.Reset();
	Dispossessed.Reset();
	LastTackler.Reset();
	LastTouch.Reset();
	bLastTouchWasHandPass = false;
	SpilledAt = -1.0;
	bPracticeGatePass = false;
	Mesh->SetSimulatePhysics(false);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);
	Launch(ESliotarState::Loose, FVector::ZeroVector);
	Mesh->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	if (StateComponent)
	{
		StateComponent->NotifyLoose(Position, nullptr);
	}
}

void AHurlingSliotar::Launch(ESliotarState NextState, const FVector& Velocity)
{
	PuckOutFlightOrigin.Reset();
	if (Carrier.IsValid() && (NextState == ESliotarState::Pass || NextState == ESliotarState::Shot))
	{
		if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
		{
			if (Mode->GetReadySetPiece() == HurlingMatch::ERestart::PuckOut && Mode->IsSetPieceTaker(*Carrier.Get()))
			{
				PuckOutFlightOrigin = GetActorLocation();
			}
			Mode->ReleaseMatchSetPiece(*Carrier.Get(), GetActorLocation());
		}
	}
	Carrier.Reset();
	FlightTrail.Reset();
	bNetContactPending = false;
	NetContactAt.Reset();
	PreviousBallLocation = GetActorLocation();
	State = NextState;
	Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Mesh->SetSimulatePhysics(true);
	Mesh->SetPhysicsLinearVelocity(Velocity);
	Mesh->SetPhysicsAngularVelocityInRadians(FVector(0, 16, 5));
	Mesh->WakeAllRigidBodies();
}

void AHurlingSliotar::Pass(const FVector& Velocity, AHurlingPlayer* Receiver, bool bCountPracticeGate, bool bHandPass)
{
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()); Stats && Carrier.IsValid())
	{
		Stats->Release(GetWorld()->GetTimeSeconds());
		if (Receiver)
		{
			Stats->StartPass(GetActorLocation(), Carrier->IsHome());
		}
	}
	Launcher = Carrier;
	PassReceiver = Receiver;
	bPracticeGatePass = bCountPracticeGate;
	bLastTouchWasHandPass = bHandPass;
	if (bPracticeGatePass)
	{
		++LastPass.Attempts;
		LastPass.bLanded = false;
		LastPass.LandedGate = INDEX_NONE;
	}
	if (bHandPass)
	{
		if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
		{
			Audio->PlayHandPass(GetActorLocation());
		}
	}
	else if (HurleySound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, HurleySound, GetActorLocation(), .64f, 1.03f);
	}
	AHurlingPlayer* Striker = Carrier.Get();
	const FVector Origin = GetActorLocation();
	Launch(ESliotarState::Pass, Velocity);
	if (StateComponent)
	{
		StateComponent->NotifyStrike(Striker, Receiver, Origin, Velocity, PuckOutFlightOrigin.IsSet(), bHandPass);
	}
}

void AHurlingSliotar::Strike(const FVector& Velocity, float Power, bool bGoalAttempt)
{
	Launcher = Carrier;
	if (AHurlingPlayer* Shooter = Launcher.Get())
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			Stats->Release(GetWorld()->GetTimeSeconds());
			const FVector Posts(HurlingPractice::GoalLine * Shooter->AttackEnd(), 0.0, 0.0);
			Stats->StartShot(FVector::Dist2D(GetActorLocation(), Posts), bGoalAttempt);
		}
		if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
		{
			Mode->RecordMatchShot(*Shooter);
			Mode->BeginShotKeeperRead(*Shooter);
		}
	}
	PassReceiver.Reset();
	ShotOrigin = PreviousBallLocation = GetActorLocation();
	const int32 Number = LastShot.Number + 1;
	LastShot = {};
	LastShot.Number = Number;
	LastShot.SpeedMetresPerSecond = Velocity.Size() / 100.0;
	LastShot.Power = Power;
	LastShot.bGoalAttempt = bGoalAttempt;
	if (HurleySound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, HurleySound, ShotOrigin, FMath::Lerp(.83f, 1.f, Power), .98f);
	}
	if (ShotOrigin.Z < 35.0)
	{
		if (const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>(); MatchState && MatchState->GetPitch())
		{
			const FVector MarkAt(ShotOrigin.X, ShotOrigin.Y, 2.0);
			if (MatchState->GetPitch()->GetLiveProps())
			{
				MatchState->GetPitch()->GetLiveProps()->SpawnTurfBurst(MarkAt, Velocity.GetSafeNormal(), 14);
			}
			if (MatchState->GetPitch()->GetTurfShells())
			{
				MatchState->GetPitch()->GetTurfShells()->StampTurfMark(MarkAt, Velocity.Rotation().Yaw, 1.05f);
			}
		}
	}
	AHurlingPlayer* Striker = Carrier.Get();
	Launch(ESliotarState::Shot, Velocity);
	if (StateComponent)
	{
		StateComponent->NotifyStrike(Striker, nullptr, ShotOrigin, Velocity, PuckOutFlightOrigin.IsSet(), false);
	}
}

void AHurlingSliotar::KnockLoose(const FVector& Position, const FVector& Velocity, AHurlingPlayer* Tackler)
{
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
	{
		Stats->EndPass(Position);
		Stats->EndShot();
		Stats->AbandonPossession();
	}
	const bool bWasInFlight = (State == ESliotarState::Shot || State == ESliotarState::Pass);
	Dispossessed = Carrier;
	LastTackler = Tackler;
	if (AHurlingPlayer* PreviousCarrier = Carrier.Get())
	{
		PreviousCarrier->LoseSliotar();
	}
	SpilledAt = GetWorld()->GetTimeSeconds();
	PassReceiver.Reset();
	if (State == ESliotarState::Shot && LastShot.Result == HurlingPractice::EResult::Unresolved)
	{
		LastShot.Result = HurlingPractice::EResult::Blocked;
	}
	if (HurleySound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, HurleySound, Position, .45f, 1.18f);
	}
	SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);
	Launch(ESliotarState::Loose, Velocity);
	if (StateComponent)
	{
		if (bWasInFlight && Velocity.Size() > 250.0)
		{
			StateComponent->NotifyDeflect(Tackler, Position, Velocity);
		}
		else
		{
			StateComponent->NotifyLoose(Position, Tackler);
		}
	}
}

void AHurlingSliotar::ParryShot(const FVector& Position, const FVector& Velocity)
{
	check(State == ESliotarState::Shot && LastShot.Result == HurlingPractice::EResult::Unresolved);
	LastShot.Result = HurlingPractice::EResult::Saved;
	if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
	{
		Stats->EndShot(false, true);
	}
	KnockLoose(Position, Velocity);
}

FVector AHurlingSliotar::GetFlightVelocity() const
{
	return Mesh->GetPhysicsLinearVelocity();
}

bool AHurlingSliotar::HasRecentNetContact() const
{
	return NetContactAt.IsSet() && GetWorld()->GetTimeSeconds() - NetContactAt.GetValue() < 1.1;
}

bool AHurlingSliotar::CanCollect(const AHurlingPlayer& Player) const
{
	const double Delay = Dispossessed.Get() == &Player ? DispossessedPickupLockout
		: LastTackler.Get() == &Player ? TacklerPickupDelay : ThirdPartyPickupDelay;
	return State == ESliotarState::Loose && GetWorld()->GetTimeSeconds() - SpilledAt >= Delay;
}

void AHurlingSliotar::ClearHistory()
{
	LastShot = {};
	LastPass = {};
	BestRange = 0.0;
}

AHurlingPlayer* AHurlingSliotar::GetCarrier() const { return Carrier.Get(); }
AHurlingPlayer* AHurlingSliotar::GetLauncher() const { return Launcher.Get(); }
AHurlingPlayer* AHurlingSliotar::GetReceiver() const { return PassReceiver.Get(); }

void AHurlingSliotar::MarkTouch(AHurlingPlayer& Player)
{
	LastTouch = &Player;
	bLastTouchWasHandPass = false;
}

void AHurlingSliotar::AnnounceScore(bool bGoal, double End)
{
	if (State == ESliotarState::Shot && LastShot.Result == HurlingPractice::EResult::Unresolved)
	{
		LastShot.Result = bGoal ? HurlingPractice::EResult::Goal : HurlingPractice::EResult::Point;
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			Stats->EndShot(true);
		}
	}
	if (StateComponent)
	{
		StateComponent->NotifyScore(bGoal, End);
	}
	if (ScoreSound)
	{
		UGameplayStatics::PlaySound2D(this, ScoreSound, bGoal ? .56f : .45f);
	}
	if (AHurlingPlayer* Striker = GetLauncher(); Striker && Striker->AttackEnd() == End)
	{
		Striker->CelebrateScore(bGoal);
	}
	if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
	{
		Mode->OnScore(bGoal, End);
		AHurlingPlayer* Keeper = Mode->GetKeeper();
		if (Mode->IsMatch())
		{
			const auto& Defending = Mode->GetMatchTeam(Mode->AttackEnd(true) != End);
			Keeper = Defending.IsEmpty() ? nullptr : Defending[0].Get();
		}
		if (bGoal && Keeper)
		{
			Keeper->Concede();
		}
	}
}

void AHurlingSliotar::TrackCrossing(const FVector& Current)
{
	if (LastShot.Result == HurlingPractice::EResult::Unresolved)
	{
		LastShot.Result = HurlingPractice::CrossedPosts(PreviousBallLocation, Current);
		if (LastShot.Result == HurlingPractice::EResult::Goal || LastShot.Result == HurlingPractice::EResult::Point)
		{
			AnnounceScore(LastShot.Result == HurlingPractice::EResult::Goal, 1.0);
		}
	}
}

bool AHurlingSliotar::ResolveFlight(const FVector& Current)
{
	const bool bFlying = State == ESliotarState::Shot || State == ESliotarState::Pass;
	if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
	{
		const auto Exit = Mode->IsMatch() ? HurlingMatch::CrossBoundary(PreviousBallLocation, Current)
			: TOptional<HurlingMatch::FExit>();
		if (bFlying && Mode->ContestFlight(PreviousBallLocation, Exit ? Exit->At : Current))
		{
			return true;
		}
		if (Mode->IsMatch())
		{
			if (Exit)
			{
				Mode->ObserveMatchBall(PreviousBallLocation, Current);
			}
			PreviousBallLocation = Current;
			return false;
		}
	}
	if (State == ESliotarState::Shot)
	{
		TrackCrossing(Current);
	}
	PreviousBallLocation = Current;
	return false;
}

void AHurlingSliotar::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const bool bTraceFlight = !bNetContactPending && (State == ESliotarState::Pass
		|| (State == ESliotarState::Shot && LastShot.Net == HurlingPractice::EShotNet::None));
	const double Now = GetWorld()->GetTimeSeconds();
	if (bNetContactPending)
	{
		// Dampen after collision callbacks and reduce spin so it doesn't drive the next bounce.
		bNetContactPending = false;
		const FVector Slow = (GetFlightVelocity() * .08).GetClampedToMaxSize2D(80.0);
		Mesh->SetPhysicsLinearVelocity(FVector(Slow.X, Slow.Y, FMath::Min(0.0, Slow.Z)));
		Mesh->SetPhysicsAngularVelocityInRadians(Mesh->GetPhysicsAngularVelocityInRadians() * .15);
	}
	else if (bTraceFlight)
	{
		const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>();
		const FVector WindAcceleration = HurlingPractice::WindAccelerationAt(MatchState ? MatchState->GetBallWindTime() : Now);
		const FVector Vel = GetFlightVelocity();
		const double Speed = Vel.Size();
		const FVector QuadDrag = (Speed > 1e-3)
			? (-FSliotarPredictor::DefaultQuadraticDragCm * Speed * Vel)
			: FVector::ZeroVector;
		Mesh->AddForce(WindAcceleration + QuadDrag, NAME_None, true);
	}
	const FVector Current = GetActorLocation();
	if (StateComponent)
	{
		StateComponent->UpdatePostPhysicsState(Current, GetFlightVelocity(), DeltaSeconds);
	}
	// Spec readability aid: subtle distance-scaled visual boost up to 1.5x when the sliotar is high/far in flight.
	if (LeatherVisual)
	{
		double Boost = 1.0;
		if (bTraceFlight)
		{
			if (const APlayerController* PC = GetWorld()->GetFirstPlayerController())
			{
				FVector CamLoc;
				FRotator CamRot;
				PC->GetPlayerViewPoint(CamLoc, CamRot);
				const double Dist = FVector::Dist(CamLoc, Current);
				Boost = FMath::Lerp(1.0, 1.5, FMath::SmoothStep(1800.0, 6200.0, Dist));
			}
		}
		LeatherVisual->SetRelativeScale3D(FVector((100.0 / 7.0) * Boost));
	}
	FlightTrail.RemoveAll([Now](const FTrailPoint& Point) { return Now - Point.At >= TrailLifetime; });
	if (bTraceFlight && (FlightTrail.IsEmpty() || Now - FlightTrail.Last().At >= 1.0 / 90))
	{
		FlightTrail.Add({Current, Now});
	}
	if (!ResolveFlight(Current) && Current.Z < -150.0 && (State == ESliotarState::Pass || State == ESliotarState::Shot))
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			Stats->EndPass(Current);
			Stats->EndShot();
		}
		if (State == ESliotarState::Shot && LastShot.Result == HurlingPractice::EResult::Unresolved)
		{
			LastShot.Result = HurlingPractice::EResult::OutOfBounds;
		}
		PassReceiver.Reset();
		State = ESliotarState::Loose;
		if (StateComponent)
		{
			StateComponent->NotifyLoose(Current, LastTouch.Get());
		}
	}
}

void AHurlingSliotar::OnBallHit(UPrimitiveComponent*, AActor*, UPrimitiveComponent* OtherComponent,
	FVector NormalImpulse, const FHitResult& Hit)
{
	using namespace HurlingPractice;
	if (!OtherComponent)
	{
		return;
	}
	const bool bGround = OtherComponent->ComponentHasTag(GroundTag);
	const bool bPosts = OtherComponent->ComponentHasTag(PostTag);
	const bool bGoalNet = OtherComponent->ComponentHasTag(GoalNetTag);
	const bool bBackstop = OtherComponent->ComponentHasTag(BackstopTag);
	USoundBase* Impact = bPosts ? PostSound.Get() : (bGoalNet || bBackstop) ? NetSound.Get() : bGround ? BounceSound.Get() : nullptr;
	const double Strength = NormalImpulse.Size();
	const double Now = GetWorld()->GetTimeSeconds();
	if (Impact && Strength > 10.0 && Now - LastImpactAudio > .10)
	{
		LastImpactAudio = Now;
		const float Volume = static_cast<float>(FMath::Clamp(Strength / 105.0, .22, bPosts ? .85 : .63));
		UGameplayStatics::PlaySoundAtLocation(this, Impact, Hit.ImpactPoint, Volume);
	}
	if (bGoalNet || bBackstop)
	{
		if (const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>();
			MatchState && MatchState->GetPitch() && MatchState->GetPitch()->GetLiveProps() && Strength > 12.0)
		{
			MatchState->GetPitch()->GetLiveProps()->SpawnNetDust(Hit.ImpactPoint, bGoalNet ? 16 : 10);
		}
		if (ResolveFlight(GetActorLocation()))
		{
			return;
		}
		if (State == ESliotarState::Shot && LastShot.Net == EShotNet::None)
		{
			LastShot.Net = bGoalNet ? EShotNet::Goal : EShotNet::Backstop;
			NetContactAt = Now;
		}
		bNetContactPending = true;
		return;
	}
	if (!bGround)
	{
		if (bPosts && Strength > 15.0)
		{
			if (const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>();
				MatchState && MatchState->GetPitch() && MatchState->GetPitch()->GetLiveProps())
			{
				MatchState->GetPitch()->GetLiveProps()->SpawnNetDust(Hit.ImpactPoint, 10);
			}
			if (StateComponent && (State == ESliotarState::Shot || State == ESliotarState::Pass))
			{
				StateComponent->NotifyDeflect(OtherComponent->GetOwner(), Hit.ImpactPoint, GetFlightVelocity());
			}
		}
		return;
	}
	if (Strength > 22.0)
	{
		if (const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>();
			MatchState && MatchState->GetPitch() && MatchState->GetPitch()->GetLiveProps())
		{
			MatchState->GetPitch()->GetLiveProps()->SpawnTurfBurst(
				FVector(Hit.ImpactPoint.X, Hit.ImpactPoint.Y, 2.0),
				(GetFlightVelocity().GetSafeNormal2D() + FVector(0.0, 0.0, 0.55)).GetSafeNormal(), 10);
		}
	}
	const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>();
	if (ResolveFlight(MatchState && MatchState->IsMatch() ? GetActorLocation() : FVector(Hit.ImpactPoint.X, Hit.ImpactPoint.Y, BallRadius)))
	{
		return;
	}
	if (State == ESliotarState::Shot)
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			Stats->EndShot();
		}
		LastShot.RangeMetres = FVector::Dist2D(ShotOrigin, Hit.ImpactPoint) / 100.0;
		LastShot.bLanded = true;
		BestRange = FMath::Max(BestRange, LastShot.RangeMetres);
		if (LastShot.Result == EResult::Unresolved)
		{
			LastShot.Result = EResult::Short;
		}
		State = ESliotarState::Loose;
		if (StateComponent)
		{
			StateComponent->NotifyLoose(Hit.ImpactPoint, LastTouch.Get());
		}
	}
	else if (State == ESliotarState::Pass)
	{
		if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
		{
			Stats->EndPass(Hit.ImpactPoint);
		}
		if (bPracticeGatePass)
		{
			LastPass.bLanded = true;
			for (int32 Gate = 0; Gate < UE_ARRAY_COUNT(PassGates); ++Gate)
			{
				if (FVector::DistSquared2D(Hit.ImpactPoint, PassGates[Gate]) <= FMath::Square(GateRadius))
				{
					LastPass.LandedGate = Gate;
					++LastPass.OnTarget;
					break;
				}
			}
		}
		PassReceiver.Reset();
		State = ESliotarState::Loose;
		if (StateComponent)
		{
			StateComponent->NotifyLoose(Hit.ImpactPoint, LastTouch.Get());
		}
	}
}
