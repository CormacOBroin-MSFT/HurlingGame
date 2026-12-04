#include "HurlingSliotar.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HurlingGame.h"
#include "HurlingVisuals.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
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
	Mesh->SetRelativeScale3D(FVector(2 * HurlingPractice::BallRadius / 100.0));
	Mesh->SetCollisionProfileName(TEXT("PhysicsActor"));
	Mesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	Mesh->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetUseCCD(true);
	Mesh->SetNotifyRigidBodyCollision(true);
	Mesh->SetLinearDamping(0.015f);
	Mesh->SetAngularDamping(0.55f);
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
	UPhysicalMaterial* Leather = NewObject<UPhysicalMaterial>(this, TEXT("SliotarLeather"));
	Leather->Friction = 0.46f;
	Leather->Restitution = 0.48f;
	Mesh->SetPhysMaterialOverride(Leather);
	Mesh->SetMassOverrideInKg(NAME_None, 0.11f, true);
	Mesh->OnComponentHit.AddDynamic(this, &AHurlingSliotar::OnBallHit);
}

void AHurlingSliotar::CarryAt(const FVector& Position)
{
	if (!IsInPossession())
	{
		if (State == ESliotarState::Shot && LastShot.Result == HurlingPractice::EResult::Unresolved)
		{
			LastShot.Result = HurlingPractice::EResult::Reset;
		}
		Mesh->SetSimulatePhysics(false);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		State = ESliotarState::Carried;
	}
	MoveWithPlayer(Position, false);
}

void AHurlingSliotar::MoveWithPlayer(const FVector& Position, bool bSolo)
{
	check(IsInPossession());
	State = bSolo ? ESliotarState::Solo : ESliotarState::Carried;
	SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);
}

void AHurlingSliotar::Launch(ESliotarState NextState, const FVector& Velocity)
{
	State = NextState;
	Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Mesh->SetSimulatePhysics(true);
	Mesh->SetPhysicsLinearVelocity(Velocity);
	Mesh->SetPhysicsAngularVelocityInRadians(FVector(0, 16, 5));
	Mesh->WakeAllRigidBodies();
}

void AHurlingSliotar::Pass(const FVector& Velocity)
{
	++LastPass.Attempts;
	LastPass.bLanded = false;
	LastPass.LandedGate = INDEX_NONE;
	Launch(ESliotarState::Pass, Velocity);
}

void AHurlingSliotar::Strike(const FVector& Velocity, float Power)
{
	ShotOrigin = PreviousBallLocation = GetActorLocation();
	const int32 Number = LastShot.Number + 1;
	LastShot = {};
	LastShot.Number = Number;
	LastShot.SpeedMetresPerSecond = Velocity.Size() / 100.0;
	LastShot.Power = Power;
	Launch(ESliotarState::Shot, Velocity);
}

void AHurlingSliotar::TrackCrossing(const FVector& Current)
{
	if (LastShot.Result == HurlingPractice::EResult::Unresolved)
	{
		LastShot.Result = HurlingPractice::CrossedPosts(PreviousBallLocation, Current);
	}
	PreviousBallLocation = Current;
}

void AHurlingSliotar::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (State == ESliotarState::Shot)
	{
		const FVector Current = GetActorLocation();
		TrackCrossing(Current);
		if (Current.Z < -150.0 && LastShot.Result == HurlingPractice::EResult::Unresolved)
		{
			LastShot.Result = HurlingPractice::EResult::OutOfBounds;
		}
	}
	if ((State == ESliotarState::Shot || State == ESliotarState::Pass) && GetActorLocation().Z < -150.0)
	{
		State = ESliotarState::Loose;
	}
}

void AHurlingSliotar::OnBallHit(UPrimitiveComponent*, AActor*, UPrimitiveComponent* OtherComponent,
	FVector, const FHitResult& Hit)
{
	using namespace HurlingPractice;
	if (!OtherComponent || !OtherComponent->ComponentHasTag(GroundTag))
	{
		return;
	}
	if (State == ESliotarState::Shot)
	{
		TrackCrossing(FVector(Hit.ImpactPoint.X, Hit.ImpactPoint.Y, BallRadius));
		LastShot.RangeMetres = FVector::Dist2D(ShotOrigin, Hit.ImpactPoint) / 100.0;
		LastShot.bLanded = true;
		BestRange = FMath::Max(BestRange, LastShot.RangeMetres);
		if (LastShot.Result == EResult::Unresolved)
		{
			LastShot.Result = EResult::Short;
		}
		State = ESliotarState::Loose;
	}
	else if (State == ESliotarState::Pass)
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
		State = ESliotarState::Loose;
	}
}
