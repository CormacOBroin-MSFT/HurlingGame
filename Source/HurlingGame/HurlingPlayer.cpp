#include "HurlingPlayer.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/SpringArmComponent.h"
#include "HurlingGame.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "HurlingVisuals.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr float RunSpeed = 610.f;
	constexpr float SprintSpeed = 840.f;
	constexpr float WindupTime = 0.09f;
	constexpr float ContactTime = 0.17f;
	constexpr float FollowThroughTime = 0.33f;
	constexpr float StrikeDuration = 0.58f;
	constexpr double StrikeReach = 177.0;
	constexpr double BladeReach = 76.0;

	FVector Planar(const FVector& Vector)
	{
		return FVector(Vector.X, Vector.Y, 0);
	}

	double Ease(double Time, double Duration)
	{
		const double Alpha = FMath::Clamp(Time / Duration, 0.0, 1.0);
		return Alpha * Alpha * (3.0 - 2.0 * Alpha);
	}

	void Segment(UStaticMeshComponent* Mesh, const FVector& Start, const FVector& End, double Diameter)
	{
		const FVector Delta = End - Start;
		Mesh->SetRelativeLocation((Start + End) * 0.5);
		Mesh->SetRelativeRotation(FQuat::FindBetweenNormals(FVector::UpVector, Delta.GetSafeNormal()));
		Mesh->SetRelativeScale3D(FVector(Diameter, Diameter, Delta.Size()) / 100.0);
	}
}

AHurlingPlayer::AHurlingPlayer()
{
	PrimaryActorTick.bCanEverTick = true;
	GetCapsuleComponent()->InitCapsuleSize(28.f, static_cast<float>(HurlingPractice::CapsuleHalfHeight));
	bUseControllerRotationYaw = true;
	GetCharacterMovement()->bOrientRotationToMovement = false;
	GetCharacterMovement()->MaxWalkSpeed = RunSpeed;
	GetCharacterMovement()->MaxAcceleration = 2400.f;
	GetCharacterMovement()->BrakingDecelerationWalking = 2000.f;

	USpringArmComponent* Arm = CreateDefaultSubobject<USpringArmComponent>(TEXT("PracticeCameraArm"));
	Arm->SetupAttachment(GetCapsuleComponent());
	Arm->TargetArmLength = 480.f;
	Arm->TargetOffset = FVector(0, 0, 49);
	Arm->SocketOffset = FVector(0, 81, 24);
	Arm->bUsePawnControlRotation = true;
	Arm->bEnableCameraLag = true;
	Arm->CameraLagSpeed = 12.f;
	Arm->CameraLagMaxDistance = 70.f;
	Arm->ProbeSize = 12.f;

	UCameraComponent* Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("PracticeCamera"));
	Camera->SetupAttachment(Arm, USpringArmComponent::SocketName);
	Camera->SetFieldOfView(76.f);

	VisualRoot = CreateDefaultSubobject<USceneComponent>(TEXT("ProceduralRig"));
	VisualRoot->SetupAttachment(GetCapsuleComponent());
	VisualRoot->SetRelativeLocation(FVector(0, 0, -HurlingPractice::CapsuleHalfHeight));

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	BaseMaterial = HurlingVisuals::FindTintMaterial();
	Torso = MakeMesh(TEXT("Jersey"), Sphere.Object);
	Shorts = MakeMesh(TEXT("Shorts"), Sphere.Object);
	Head = MakeMesh(TEXT("Head"), Sphere.Object);
	Helmet = MakeMesh(TEXT("Helmet"), Sphere.Object);
	FaceGuard = MakeMesh(TEXT("FaceGuard"), Cylinder.Object);
	Shaft = MakeMesh(TEXT("AshShaft"), Cylinder.Object);
	Blade = MakeMesh(TEXT("HurleyBlade"), Sphere.Object);
	Grip = MakeMesh(TEXT("GripTape"), Cylinder.Object);

	for (int32 Index = 0; Index < 2; ++Index)
	{
		const FString Side = Index == 0 ? TEXT("Left") : TEXT("Right");
		Limbs[Index] = {
			MakeMesh(*(Side + TEXT("Sleeve")), Sphere.Object),
			MakeMesh(*(Side + TEXT("Forearm")), Sphere.Object),
			MakeMesh(*(Side + TEXT("Hand")), Sphere.Object),
			MakeMesh(*(Side + TEXT("Thigh")), Sphere.Object),
			MakeMesh(*(Side + TEXT("Sock")), Cylinder.Object),
			MakeMesh(*(Side + TEXT("Boot")), Sphere.Object)
		};
	}
}

UStaticMeshComponent* AHurlingPlayer::MakeMesh(FName Name, UStaticMesh* Shape)
{
	UStaticMeshComponent* Part = CreateDefaultSubobject<UStaticMeshComponent>(Name);
	Part->SetupAttachment(VisualRoot);
	Part->SetStaticMesh(Shape);
	Part->SetCollisionProfileName(TEXT("NoCollision"));
	Part->SetCanEverAffectNavigation(false);
	return Part;
}

void AHurlingPlayer::TintPlayer()
{
	if (!BaseMaterial)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("The player rig's engine shape material could not be loaded."));
		return;
	}
	auto* Jersey = HurlingVisuals::Tint(BaseMaterial, this, FColor(29, 163, 138));
	auto* Navy = HurlingVisuals::Tint(BaseMaterial, this, FColor(27, 44, 58));
	auto* Skin = HurlingVisuals::Tint(BaseMaterial, this, FColor(185, 125, 82));
	auto* Gold = HurlingVisuals::Tint(BaseMaterial, this, FColor(248, 176, 56));
	auto* Ash = HurlingVisuals::Tint(BaseMaterial, this, FColor(205, 161, 98));
	auto* Linen = HurlingVisuals::Tint(BaseMaterial, this, FColor(229, 239, 230));

	Torso->SetMaterial(0, Jersey);
	Shorts->SetMaterial(0, Navy);
	Head->SetMaterial(0, Skin);
	Helmet->SetMaterial(0, Gold);
	FaceGuard->SetMaterial(0, Navy);
	Shaft->SetMaterial(0, Ash);
	Blade->SetMaterial(0, Ash);
	Grip->SetMaterial(0, Navy);
	for (const FLimbMeshes& Side : Limbs)
	{
		Side.UpperArm->SetMaterial(0, Jersey);
		Side.Forearm->SetMaterial(0, Skin);
		Side.Hand->SetMaterial(0, Skin);
		Side.Thigh->SetMaterial(0, Skin);
		Side.Shin->SetMaterial(0, Linen);
		Side.Boot->SetMaterial(0, Navy);
	}
}

void AHurlingPlayer::BeginPlay()
{
	Super::BeginPlay();
	TintPlayer();
	if (const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
	{
		Sliotar = Mode->GetSliotar();
	}
	if (!Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("No practice sliotar was available to the player."));
		ShowCue(TEXT("Ball unavailable. Restart this practice session."));
		return;
	}
	UpdatePose(0.f);
	Sliotar->CarryAt(CarryPosition());
}

void AHurlingPlayer::SetupPlayerInputComponent(UInputComponent* Input)
{
	Super::SetupPlayerInputComponent(Input);
	Input->BindAxis(TEXT("RunForward"), this, &AHurlingPlayer::RunForward);
	Input->BindAxis(TEXT("RunRight"), this, &AHurlingPlayer::RunRight);
	Input->BindAxis(TEXT("AimYaw"), this, &AHurlingPlayer::AimYaw);
	Input->BindAxis(TEXT("AimPitch"), this, &AHurlingPlayer::AimPitch);
	Input->BindAction(TEXT("Sprint"), IE_Pressed, this, &AHurlingPlayer::StartSprint);
	Input->BindAction(TEXT("Sprint"), IE_Released, this, &AHurlingPlayer::EndSprint);
	Input->BindAction(TEXT("Solo"), IE_Pressed, this, &AHurlingPlayer::Solo);
	Input->BindAction(TEXT("Strike"), IE_Pressed, this, &AHurlingPlayer::Strike);
	Input->BindAction(TEXT("Scoop"), IE_Pressed, this, &AHurlingPlayer::Scoop);
	Input->BindAction(TEXT("ResetPractice"), IE_Pressed, this, &AHurlingPlayer::ResetPractice);
}

void AHurlingPlayer::RunForward(float Value) { AddMovementInput(GetActorForwardVector(), Value); }
void AHurlingPlayer::RunRight(float Value) { AddMovementInput(GetActorRightVector(), Value); }
void AHurlingPlayer::AimYaw(float Value) { AddControllerYawInput(Value * 0.85f); }
void AHurlingPlayer::AimPitch(float Value) { AddControllerPitchInput(Value * 0.75f); }
void AHurlingPlayer::StartSprint() { GetCharacterMovement()->MaxWalkSpeed = SprintSpeed; }
void AHurlingPlayer::EndSprint() { GetCharacterMovement()->MaxWalkSpeed = RunSpeed; }

void AHurlingPlayer::ShowCue(const TCHAR* Text)
{
	PracticeCue = Text;
	CueUntil = GetWorld()->GetTimeSeconds() + 2.0;
}

FVector AHurlingPlayer::CarryPosition() const
{
	return VisualRoot->GetComponentTransform().TransformPosition(CarryLocal);
}

bool AHurlingPlayer::WithinReach(double Radius) const
{
	return FVector::DistSquared(Sliotar->GetActorLocation(), GetActorLocation()) <= FMath::Square(Radius);
}

void AHurlingPlayer::Solo()
{
	if (!Sliotar || StrikeAge < StrikeDuration)
	{
		return;
	}
	if (Sliotar->GetState() == ESliotarState::Carried)
	{
		Sliotar->CarryAt(CarryPosition());
		Sliotar->Pop(Planar(GetVelocity()) + GetActorForwardVector() * 85.0 + FVector(0, 0, 326));
		SoloAnimationAge = 0.f;
		PracticeCue.Reset();
	}
	else if (Sliotar->GetState() == ESliotarState::Loose)
	{
		ShowCue(TEXT("Scoop the sliotar with E first."));
	}
}

void AHurlingPlayer::Strike()
{
	if (!Sliotar || StrikeAge < StrikeDuration)
	{
		return;
	}
	const ESliotarState State = Sliotar->GetState();
	if (State != ESliotarState::Carried && !(State == ESliotarState::Solo && WithinReach(StrikeReach)))
	{
		ShowCue(TEXT("No sliotar in reach. Scoop it with E or reset with R."));
		return;
	}

	bTimedStrike = State == ESliotarState::Solo && HurlingPractice::IsTimedSolo(Sliotar->GetSoloAge());
	StrikeAge = 0.f;
	bReleasePending = true;
	PracticeCue.Reset();
}

void AHurlingPlayer::ReleaseStrike()
{
	const ESliotarState State = Sliotar->GetState();
	if (State != ESliotarState::Carried && !(State == ESliotarState::Solo && WithinReach(StrikeReach)))
	{
		ShowCue(TEXT("The swing missed. Stay with the sliotar after the solo."));
		return;
	}

	const FRotator Aim = GetControlRotation();
	const double Pitch = FMath::UnwindDegrees(Aim.Pitch);
	const double Loft = FMath::Clamp(14.0 + (Pitch - HurlingPractice::ViewPitch) * 0.48, 5.0, 28.0);
	const FVector Velocity = FRotator(Loft, Aim.Yaw, 0).Vector() * (bTimedStrike ? 3120.0 : 2260.0)
		+ Planar(GetVelocity()) * 0.2;
	Sliotar->Strike(Velocity, bTimedStrike);
	ShowCue(bTimedStrike ? TEXT("Clean timing! Watch the flight.") : TEXT("Standard strike. Time a solo for more pace."));
}

void AHurlingPlayer::Scoop()
{
	if (!Sliotar || Sliotar->GetState() != ESliotarState::Loose)
	{
		return;
	}
	if (!WithinReach(220.0))
	{
		ShowCue(TEXT("Get within about two metres to scoop."));
		return;
	}
	Sliotar->CarryAt(CarryPosition());
	ShowCue(TEXT("Sliotar recovered."));
}

void AHurlingPlayer::ResetPractice()
{
	if (!Sliotar)
	{
		return;
	}
	const FTransform Start = HurlingPractice::StartTransform();
	GetCharacterMovement()->StopMovementImmediately();
	if (!TeleportTo(Start.GetLocation(), FRotator::ZeroRotator, false, true))
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("Unable to move the player back to the practice mark."));
		ShowCue(TEXT("Reset failed. Restart the practice session."));
		return;
	}
	if (Controller)
	{
		Controller->SetControlRotation(FRotator(HurlingPractice::ViewPitch, 0, 0));
	}
	bReleasePending = false;
	StrikeAge = SoloAnimationAge = 1.f;
	GaitBlend = SprintBlend = 0.f;
	UpdatePose(0.f);
	Sliotar->CarryAt(CarryPosition());
	ShowCue(TEXT("Back on the mark. Try another shot."));
}

void AHurlingPlayer::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!PracticeCue.IsEmpty() && GetWorld()->GetTimeSeconds() >= CueUntil)
	{
		PracticeCue.Reset();
	}
	StrikeAge = FMath::Min(1.f, StrikeAge + DeltaSeconds);
	SoloAnimationAge = FMath::Min(1.f, SoloAnimationAge + DeltaSeconds);
	UpdatePose(DeltaSeconds);
	if (!Sliotar)
	{
		return;
	}
	if (bReleasePending && StrikeAge >= ContactTime)
	{
		bReleasePending = false;
		ReleaseStrike();
	}

	if (Sliotar->GetState() == ESliotarState::Carried)
	{
		Sliotar->CarryAt(CarryPosition());
	}
	else if (Sliotar->GetState() == ESliotarState::Solo && !bReleasePending)
	{
		const float Age = Sliotar->GetSoloAge();
		if (Age >= HurlingPractice::SoloCatchTime && WithinReach(146.0))
		{
			Sliotar->CarryAt(CarryPosition());
		}
		else if (Age >= HurlingPractice::SoloEndTime)
		{
			Sliotar->EndSolo();
			ShowCue(TEXT("Solo dropped. Run over and scoop with E."));
		}
	}
}

void AHurlingPlayer::UpdatePose(float DeltaSeconds)
{
	const FVector LocalVelocity = GetActorQuat().UnrotateVector(Planar(GetVelocity()));
	const float Speed = static_cast<float>(LocalVelocity.Size());
	GaitBlend = FMath::FInterpTo(GaitBlend, FMath::Min(Speed / RunSpeed, 1.f), DeltaSeconds, 10.f);
	SprintBlend = FMath::FInterpTo(SprintBlend,
		FMath::Clamp((Speed - RunSpeed) / (SprintSpeed - RunSpeed), 0.f, 1.f), DeltaSeconds, 8.f);
	if (Speed > 12.f)
	{
		GaitDirection = FMath::VInterpTo(GaitDirection, LocalVelocity.GetSafeNormal(), DeltaSeconds, 12.f);
	}
	GaitPhase = FMath::Fmod(GaitPhase + DeltaSeconds * Speed * UE_TWO_PI / FMath::Lerp(320.0, 402.0, SprintBlend), UE_TWO_PI);

	const double Bob = GaitBlend * FMath::Abs(FMath::Sin(GaitPhase)) * 4.5;
	const FVector Hips(0, 0, 96 + Bob);
	const FVector Chest = Hips + FVector(0, 0, 40) + GaitDirection * (4 + 11 * SprintBlend) * GaitBlend;
	Torso->SetRelativeLocation((Hips + Chest) * 0.5);
	Torso->SetRelativeRotation(FQuat::FindBetweenNormals(FVector::UpVector, (Chest - Hips).GetSafeNormal()));
	Torso->SetRelativeScale3D(FVector(0.30, 0.44, 0.52));
	Shorts->SetRelativeLocation(Hips);
	Shorts->SetRelativeScale3D(FVector(0.29, 0.37, 0.24));
	Head->SetRelativeLocation(Chest + FVector(2, 0, 21));
	Head->SetRelativeScale3D(FVector(0.205, 0.20, 0.272));
	Helmet->SetRelativeLocation(Chest + FVector(1, 0, 29));
	Helmet->SetRelativeScale3D(FVector(0.255, 0.245, 0.21));
	Segment(FaceGuard, Chest + FVector(13, -9, 17), Chest + FVector(13, 9, 17), 3);

	FVector LeftHand = FVector(43, 22, 101 + Bob);
	if (Sliotar && Sliotar->GetState() != ESliotarState::Carried)
	{
		LeftHand = FVector(22, -30, 97 + Bob) + GaitDirection * (17 * GaitBlend * FMath::Sin(GaitPhase));
	}
	FVector RightHand = FVector(18 + 7 * GaitBlend * FMath::Sin(GaitPhase), 29, 100 + Bob);
	FVector HurleyDirection = FVector(0.81, 0.22, -0.5);
	if (StrikeAge < StrikeDuration)
	{
		const FVector WindHand(-18, 30, 137);
		const FVector WindDirection(-0.74, 0.61, 0.31);
		const FVector FollowHand(5, -27, 143);
		const FVector FollowDirection(0.02, -0.82, 0.57);
		if (bReleasePending && Sliotar)
		{
			const FVector Ball = VisualRoot->GetComponentTransform().InverseTransformPosition(Sliotar->GetActorLocation());
			ContactDirection = FVector(0.925, -0.38, 0.0).GetSafeNormal();
			ContactWrist = Ball - ContactDirection * BladeReach;
		}
		if (StrikeAge < WindupTime)
		{
			const double Alpha = Ease(StrikeAge, WindupTime);
			RightHand = FMath::Lerp(RightHand, WindHand, Alpha);
			HurleyDirection = FMath::Lerp(HurleyDirection, WindDirection, Alpha);
		}
		else if (StrikeAge < ContactTime)
		{
			const double Alpha = Ease(StrikeAge - WindupTime, ContactTime - WindupTime);
			RightHand = FMath::Lerp(WindHand, ContactWrist, Alpha);
			HurleyDirection = FMath::Lerp(WindDirection, ContactDirection, Alpha);
		}
		else if (StrikeAge < FollowThroughTime)
		{
			const double Alpha = Ease(StrikeAge - ContactTime, FollowThroughTime - ContactTime);
			RightHand = FMath::Lerp(ContactWrist, FollowHand, Alpha);
			HurleyDirection = FMath::Lerp(ContactDirection, FollowDirection, Alpha);
		}
		else
		{
			const double Alpha = Ease(StrikeAge - FollowThroughTime, StrikeDuration - FollowThroughTime);
			RightHand = FMath::Lerp(FollowHand, RightHand, Alpha);
			HurleyDirection = FMath::Lerp(FollowDirection, HurleyDirection, Alpha);
		}
	}
	else if (SoloAnimationAge < 0.58f)
	{
		const double Tap = SoloAnimationAge < 0.12f ? Ease(SoloAnimationAge, 0.12) : 1.0 - Ease(SoloAnimationAge - 0.12, 0.46);
		RightHand = FMath::Lerp(RightHand, FVector(-12, 45, 95), Tap);
		HurleyDirection = FMath::Lerp(HurleyDirection, FVector(0.89, -0.23, 0.42), Tap);
	}
	CarryLocal = LeftHand + FVector(9, 3, 7);

	for (int32 Index = 0; Index < 2; ++Index)
	{
		const FLimbMeshes& Limb = Limbs[Index];
		const double Side = Index == 0 ? -1.0 : 1.0;
		const double Phase = GaitPhase + Index * UE_PI;
		const double Lift = FMath::Max(0.0, FMath::Sin(Phase)) * FMath::Lerp(12.0, 24.0, SprintBlend) * GaitBlend;
		const double Step = FMath::Cos(Phase) * FMath::Lerp(30.0, 47.0, SprintBlend) * GaitBlend;
		const FVector Foot = FVector(3, 14 * Side, 10 + Lift) + GaitDirection * Step;
		const FVector Hip = Hips + FVector(0, 11 * Side, -3);
		const FVector Knee = (Hip + Foot) * 0.5 + FVector(10 + 0.4 * Lift, 2 * Side, 0);
		Segment(Limb.Thigh, Hip, Knee, 19);
		Segment(Limb.Shin, Knee, Foot, 13);
		Limb.Boot->SetRelativeLocation(Foot + FVector(7, 0, -3));
		Limb.Boot->SetRelativeScale3D(FVector(0.30, 0.145, 0.13));

		const FVector Hand = Index == 0 ? LeftHand : RightHand;
		const FVector Shoulder = Chest + FVector(0, Side * 18, -2);
		const FVector Elbow = (Shoulder + Hand) * 0.5 + FVector(-9, Side * 8, -9);
		Segment(Limb.UpperArm, Shoulder, Elbow, 15);
		Segment(Limb.Forearm, Elbow, Hand, 10);
		Limb.Hand->SetRelativeLocation(Hand);
		Limb.Hand->SetRelativeScale3D(FVector(0.13, 0.10, 0.10));
	}

	HurleyDirection.Normalize();
	Segment(Shaft, RightHand - HurleyDirection * 11, RightHand + HurleyDirection * 68, 3.8);
	Segment(Grip, RightHand - HurleyDirection * 10, RightHand + HurleyDirection * 14, 5.6);
	Blade->SetRelativeLocation(RightHand + HurleyDirection * BladeReach);
	Blade->SetRelativeRotation(FQuat::FindBetweenNormals(FVector::UpVector, HurleyDirection));
	Blade->SetRelativeScale3D(FVector(0.24, 0.07, 0.26));
}
