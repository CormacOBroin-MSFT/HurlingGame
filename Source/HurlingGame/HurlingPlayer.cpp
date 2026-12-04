#include "HurlingPlayer.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/PackageName.h"
#include "HurlingGame.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "HurlingVisuals.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr float RunSpeed = 560.f;
	constexpr float SprintSpeed = 770.f;
	constexpr float BroadcastDistance = 2380.f;
	constexpr double StickDeadZone = 0.18;
	constexpr float WindupTime = 0.09f;
	constexpr float ContactTime = 0.17f;
	constexpr float FollowThroughTime = 0.33f;
	constexpr float StrikeDuration = 0.58f;
	constexpr float ContestContactTime = .12f;
	constexpr float ContestDuration = .56f;
	constexpr float SavePoseDuration = .66f;
	constexpr double BladeReach = 76.0;
	const FVector BaseCameraOffset(410, -120, 55);

	FVector2D ShapeStick(const FVector2D& RawStick)
	{
		const double Length = RawStick.Size();
		if (Length <= StickDeadZone)
		{
			return FVector2D::ZeroVector;
		}
		const double Travel = (FMath::Min(Length, 1.0) - StickDeadZone) / (1.0 - StickDeadZone);
		return RawStick * (Travel * FMath::Sqrt(Travel) / Length);
	}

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
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	bUseControllerRotationYaw = false;
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	Movement->bRunPhysicsWithNoController = true;
	Movement->bOrientRotationToMovement = true;
	Movement->RotationRate = FRotator(0, 660, 0);
	Movement->MaxWalkSpeed = RunSpeed;
	Movement->MaxAcceleration = 1950.f;
	Movement->MinAnalogWalkSpeed = 95.f;
	Movement->BrakingDecelerationWalking = 1700.f;
	Movement->GroundFriction = 6.f;
	Movement->bUseSeparateBrakingFriction = true;
	Movement->BrakingFriction = 3.f;
	Movement->BrakingFrictionFactor = 1.f;

	BroadcastArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("BroadcastCameraArm"));
	BroadcastArm->SetupAttachment(GetCapsuleComponent());
	BroadcastArm->SetAbsolute(false, true, false);
	BroadcastArm->SetRelativeRotation(FRotator(HurlingPractice::BroadcastPitch, HurlingPractice::BroadcastYaw, 0));
	BroadcastArm->TargetArmLength = BroadcastDistance;
	BroadcastArm->TargetOffset = BaseCameraOffset;
	BroadcastArm->bDoCollisionTest = false;
	BroadcastArm->bEnableCameraLag = true;
	BroadcastArm->CameraLagSpeed = 5.5f;
	BroadcastArm->CameraLagMaxDistance = 380.f;

	UCameraComponent* Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("PracticeCamera"));
	Camera->SetupAttachment(BroadcastArm, USpringArmComponent::SocketName);
	Camera->SetFieldOfView(HurlingPractice::BroadcastFov);

	VisualRoot = CreateDefaultSubobject<USceneComponent>(TEXT("ProceduralRig"));
	VisualRoot->SetupAttachment(GetCapsuleComponent());
	VisualRoot->SetRelativeLocation(FVector(0, 0, -HurlingPractice::CapsuleHalfHeight));

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	const auto Shape = [](const TCHAR* Name) { return HurlingVisuals::Find<UStaticMesh>(TEXT("Meshes"), Name); };
	BaseMaterial = HurlingVisuals::Find<UMaterialInterface>(TEXT("Materials"), TEXT("M_Kit"));
	FootstepSound = HurlingVisuals::Find<USoundBase>(TEXT("Audio"), TEXT("SW_GrassStep"));
	Torso = MakeMesh(TEXT("Jersey"), Shape(TEXT("SM_Jersey")));
	Shorts = MakeMesh(TEXT("Shorts"), Shape(TEXT("SM_Shorts")));
	Neck = MakeMesh(TEXT("Neck"), Cylinder.Object);
	Head = MakeMesh(TEXT("Head"), Shape(TEXT("SM_Head")));
	Helmet = MakeMesh(TEXT("Helmet"), Shape(TEXT("SM_Helmet")));
	FaceGuard = MakeMesh(TEXT("FaceGuard"), Shape(TEXT("SM_Grille")));
	Shaft = MakeMesh(TEXT("AshShaft"), Cylinder.Object);
	Blade = MakeMesh(TEXT("HurleyBlade"), Shape(TEXT("SM_Blade")));
	Grip = MakeMesh(TEXT("GripTape"), Cylinder.Object);

	UStaticMesh* SleeveShape = Shape(TEXT("SM_Sleeve"));
	UStaticMesh* LimbShape = Shape(TEXT("SM_Limb"));
	UStaticMesh* SockShape = Shape(TEXT("SM_Sock"));
	UStaticMesh* BootShape = Shape(TEXT("SM_Boot"));
	for (int32 Index = 0; Index < 2; ++Index)
	{
		const FString Side = Index == 0 ? TEXT("Left") : TEXT("Right");
		Limbs[Index] = {
			MakeMesh(*(Side + TEXT("Sleeve")), SleeveShape),
			MakeMesh(*(Side + TEXT("Forearm")), LimbShape),
			MakeMesh(*(Side + TEXT("Hand")), Sphere.Object),
			MakeMesh(*(Side + TEXT("Thigh")), LimbShape),
			MakeMesh(*(Side + TEXT("Sock")), SockShape),
			MakeMesh(*(Side + TEXT("Boot")), BootShape)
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
		UE_LOG(LogHurlingGame, Error, TEXT("The Ashfield player kit material could not be loaded."));
		return;
	}
	const FColor JerseyTint = IsKeeper() ? FColor(78, 47, 150) : IsHome() ? FColor(33, 99, 123) : FColor(154, 43, 35);
	auto* Jersey = HurlingVisuals::Tint(BaseMaterial, this, JerseyTint);
	auto* Navy = HurlingVisuals::Tint(BaseMaterial, this, FColor(25, 34, 49));
	auto* Skin = HurlingVisuals::Tint(BaseMaterial, this, FColor(189, 130, 107));
	auto* Gold = HurlingVisuals::Tint(BaseMaterial, this, IsHome() ? FColor(242, 170, 39) : FColor(236, 220, 184));
	auto* Ash = HurlingVisuals::Tint(BaseMaterial, this, FColor(192, 149, 93));
	auto* Linen = HurlingVisuals::Tint(BaseMaterial, this, FColor(227, 233, 223));
	auto* Iris = HurlingVisuals::Tint(BaseMaterial, this, FColor(76, 58, 48));
	auto* Hair = HurlingVisuals::Tint(BaseMaterial, this, FColor(50, 37, 32));
	auto* Steel = HurlingVisuals::Tint(BaseMaterial, this, FColor(82, 91, 94));
	Steel->SetScalarParameterValue(TEXT("Metallic"), .54f);
	Steel->SetScalarParameterValue(TEXT("Roughness"), .44f);

	UMaterialInterface* Face = Skin;
	if (DrillRole == EHurlerRole::Captain && FPackageName::DoesPackageExist(TEXT("/Game/Ashfield/LocalLikeness/M_LocalFace")))
	{
		if (UMaterialInterface* Local = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/Ashfield/LocalLikeness/M_LocalFace.M_LocalFace")))
		{
			Face = Local;
			if (FPackageName::DoesPackageExist(TEXT("/Game/Ashfield/LocalLikeness/SM_LocalHead")))
			{
				if (UStaticMesh* LocalHead = LoadObject<UStaticMesh>(nullptr,
					TEXT("/Game/Ashfield/LocalLikeness/SM_LocalHead.SM_LocalHead")))
				{
					Head->SetStaticMesh(LocalHead);
				}
				else
				{
					UE_LOG(LogHurlingGame, Warning, TEXT("The optional local sculpt could not be loaded."));
				}
			}
		}
		else
		{
			UE_LOG(LogHurlingGame, Warning, TEXT("The optional local likeness material could not be loaded."));
		}
	}

	Torso->SetMaterialByName(TEXT("Jersey"), Jersey);
	Torso->SetMaterialByName(TEXT("JerseyTrim"), Gold);
	Shorts->SetMaterialByName(TEXT("Shorts"), Navy);
	Neck->SetMaterial(0, Skin);
	Head->SetMaterialByName(TEXT("Skin"), Skin);
	Head->SetMaterialByName(TEXT("Face"), Face);
	Head->SetMaterialByName(TEXT("Eye"), Linen);
	Head->SetMaterialByName(TEXT("Iris"), Iris);
	Head->SetMaterialByName(TEXT("Pupil"), Navy);
	Head->SetMaterialByName(TEXT("Hair"), Hair);
	Helmet->SetMaterialByName(TEXT("Helmet"), Gold);
	Helmet->SetMaterialByName(TEXT("HelmetTrim"), Navy);
	FaceGuard->SetMaterialByName(TEXT("Steel"), Steel);
	Shaft->SetMaterial(0, Ash);
	Blade->SetMaterial(0, Ash);
	Grip->SetMaterial(0, Navy);
	for (const FLimbMeshes& Side : Limbs)
	{
		Side.UpperArm->SetMaterialByName(TEXT("Jersey"), Jersey);
		Side.UpperArm->SetMaterialByName(TEXT("JerseyTrim"), Gold);
		Side.Forearm->SetMaterial(0, Skin);
		Side.Hand->SetMaterial(0, IsKeeper() ? Linen : Skin);
		Side.Thigh->SetMaterial(0, Skin);
		Side.Shin->SetMaterialByName(TEXT("Sock"), Linen);
		Side.Shin->SetMaterialByName(TEXT("Jersey"), Jersey);
		Side.Boot->SetMaterialByName(TEXT("Boot"), Navy);
		Side.Boot->SetMaterialByName(TEXT("BootSole"), Linen);
	}
}

void AHurlingPlayer::BeginPlay()
{
	Super::BeginPlay();
	TintPlayer();
	PracticeMode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	if (PracticeMode)
	{
		Sliotar = PracticeMode->GetSliotar();
	}
	if (!Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("No practice sliotar was available to the player."));
		ShowCue(TEXT("Ball unavailable. Restart this practice session."));
		return;
	}
	UpdatePose(0.f);
}

void AHurlingPlayer::SetupPlayerInputComponent(UInputComponent* Input)
{
	Super::SetupPlayerInputComponent(Input);
	Input->BindAxis(TEXT("MoveUp"));
	Input->BindAxis(TEXT("MoveRight"));
	Input->BindAction(TEXT("Solo"), IE_Pressed, this, &AHurlingPlayer::Solo);
	Input->BindAction(TEXT("Pass"), IE_Pressed, this, &AHurlingPlayer::Pass);
	Input->BindAction(TEXT("Scoop"), IE_Pressed, this, &AHurlingPlayer::Scoop);
	Input->BindAction(TEXT("Shoulder"), IE_Pressed, this, &AHurlingPlayer::Shoulder);
}

void AHurlingPlayer::ApplyDriveInput(const FVector2D& RawStick, float RawSprint, bool bGuard, float DeltaSeconds)
{
	if (IsMoveInputIgnored() || (PracticeMode && PracticeMode->IsRepFinished()))
	{
		return;
	}

	const FVector2D Keyboard(GetInputAxisValue(TEXT("MoveRight")), GetInputAxisValue(TEXT("MoveUp")));
	const FVector2D Input = Keyboard.IsNearlyZero() ? ShapeStick(RawStick) : Keyboard.GetSafeNormal();
	const float Sprint = FMath::Clamp((RawSprint - 0.09f) / 0.87f, 0.f, 1.f);
	const FVector Direction = HurlingPractice::ScreenRight * Input.X + HurlingPractice::ScreenUp * Input.Y;
	Move(Direction, static_cast<float>(Input.Size()), FMath::Lerp(RunSpeed, SprintSpeed, Sprint),
		bGuard && PracticeMode && PracticeMode->IsContactDrill(), DeltaSeconds);
}

void AHurlingPlayer::GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds)
{
	const FVector Direction = Planar(Destination - GetActorLocation());
	const float Strength = static_cast<float>(FMath::Clamp((Direction.Size() - 24.0) / 130.0, 0.0, 1.0));
	Move(Direction, Strength, RunSpeed * Pace, bGuard, DeltaSeconds);
}

void AHurlingPlayer::Move(const FVector& Direction, float Strength, float SpeedLimit, bool bGuard, float DeltaSeconds)
{
	bGuarding = bGuard;
	const bool bBrace = IsGuarding();
	const float Speed = static_cast<float>(GetVelocity().Size2D());
	const float Momentum = FMath::Clamp((Speed - 120.f) / (SprintSpeed - 120.f), 0.f, 1.f);

	UCharacterMovementComponent* Movement = GetCharacterMovement();
	const bool bPlayerDriven = IsPlayerControlled() && RecoveryTime <= 0.f && !bBrace;
	Movement->MaxWalkSpeed = bBrace ? FMath::Min(IsKeeper() ? 445.f : 325.f, SpeedLimit) : SpeedLimit;
	Movement->MaxAcceleration = bPlayerDriven ? FMath::Lerp(2650.f, 1950.f, Momentum) : 1950.f;
	Movement->BrakingDecelerationWalking = bPlayerDriven ? 1960.f : 1700.f;
	Movement->GroundFriction = FMath::Lerp(bPlayerDriven ? 7.f : 6.f, 3.1f, Momentum);
	Movement->RotationRate.Yaw = FMath::Lerp(bPlayerDriven ? 750.0 : 660.0, 310.0, Momentum);
	Movement->bOrientRotationToMovement = !bBrace || HasSliotar();
	if (!Movement->bOrientRotationToMovement && Sliotar)
	{
		FVector Threat = Planar(Sliotar->GetActorLocation() - GetActorLocation());
		if (IsKeeper())
		{
			Threat.X = FMath::Min(Threat.X, -220.0);
		}
		if (!Threat.IsNearlyZero(15.0))
		{
			FRotator Facing = GetActorRotation();
			Facing.Yaw = FMath::FixedTurn(Facing.Yaw, Threat.Rotation().Yaw, 620.0 * DeltaSeconds);
			SetActorRotation(Facing);
		}
	}

	if (Strength >= .01f)
	{
		DriveDirection = Direction.GetSafeNormal2D();
		AddMovementInput(DriveDirection, Strength * (RecoveryTime > 0.f ? .34f : 1.f));
	}
}

void AHurlingPlayer::ShowCue(const TCHAR* Text)
{
	PracticeCue = Text;
	CueUntil = GetWorld()->GetTimeSeconds() + 2.0;
}

FVector AHurlingPlayer::CarryPosition() const
{
	const FVector Local = CarryLocal + FVector(53, 0, 86) * SoloArc();
	return VisualRoot->GetComponentTransform().TransformPosition(Local);
}

double AHurlingPlayer::SoloArc() const
{
	return SoloAnimationAge < HurlingPractice::SoloDuration
		? FMath::Sin(UE_PI * SoloAnimationAge / HurlingPractice::SoloDuration) : 0.0;
}

bool AHurlingPlayer::CanSwing() const
{
	return HasSliotar() && StrikeAge >= StrikeDuration && QueuedSwing == ESwing::None
		&& Contact == HurlingPractice::EContact::None && RecoveryTime <= 0.f && (!PracticeMode || !PracticeMode->IsRepFinished());
}

bool AHurlingPlayer::HasSliotar() const
{
	return Sliotar && Sliotar->GetCarrier() == this;
}

bool AHurlingPlayer::IsGuarding() const
{
	return bGuarding && RecoveryTime <= 0.f && Contact == HurlingPractice::EContact::None
		&& StrikeAge >= StrikeDuration && !IsChargingShot();
}

int32 AHurlingPlayer::GetPassTarget() const
{
	return CanSwing() && !IsChargingShot()
		? HurlingPractice::FindPassGate(Sliotar->GetActorLocation(), DriveDirection) : INDEX_NONE;
}

void AHurlingPlayer::ClearToward(const FVector& Destination)
{
	if (CanSwing())
	{
		DriveDirection = (Destination - GetActorLocation()).GetSafeNormal2D();
		QueuedSwing = ESwing::Clearance;
	}
}

void AHurlingPlayer::LoseSliotar()
{
	ShotStartedAt.Reset();
	QueuedShotAim.Reset();
	QueuedSwing = Swing = ESwing::None;
	bReleasePending = false;
	StrikeAge = SoloAnimationAge = 1.f;
}

void AHurlingPlayer::ReceiveContact(const FVector& VelocityDelta, float Recovery)
{
	RecoveryTime = FMath::Max(RecoveryTime, Recovery);
	GetCharacterMovement()->AddImpulse(VelocityDelta, true);
	if (FootstepSound && VelocityDelta.SizeSquared2D() > FMath::Square(200.0))
	{
		UGameplayStatics::PlaySoundAtLocation(this, FootstepSound, GetActorLocation(), .64f, .72f);
	}
}

void AHurlingPlayer::ReactToSave(const FVector& ContactPoint, double ParrySide)
{
	SaveSide = GetActorQuat().UnrotateVector(FVector(0, ParrySide, 0)).Y < 0 ? -1.0 : 1.0;
	SaveHeight = FMath::Clamp(ContactPoint.Z - GetActorLocation().Z - 30.0, -40.0, 48.0);
	SaveTime = SavePoseDuration;
	if (FMath::Abs(GetActorLocation().Y + ParrySide * 70) < HurlingPractice::GoalHalfWidth - 30)
	{
		GetCharacterMovement()->AddImpulse(FVector(0, ParrySide * 295.0, 0), true);
	}
}

bool AHurlingPlayer::StartContact(HurlingPractice::EContact Action)
{
	if (!PracticeMode || !PracticeMode->IsContactDrill() || PracticeMode->IsRepFinished() || Contact != HurlingPractice::EContact::None
		|| RecoveryTime > 0.f || StrikeAge < StrikeDuration || IsChargingShot() || QueuedSwing != ESwing::None)
	{
		return false;
	}
	Contact = Action;
	ContactAge = 0.f;
	ContactMomentum = Planar(GetVelocity());
	bContactPending = true;
	return true;
}

float AHurlingPlayer::GetShotPower() const
{
	return IsChargingShot()
		? FMath::Clamp(static_cast<float>(GetWorld()->GetTimeSeconds() - *ShotStartedAt) / HurlingPractice::ChargeDuration, 0.f, 1.f)
		: 0.f;
}

void AHurlingPlayer::Solo()
{
	if (CanSwing() && !IsChargingShot() && Sliotar->GetState() == ESliotarState::Carried)
	{
		SoloAnimationAge = 0.f;
		Sliotar->MoveWithCarrier(*this, true);
		PracticeCue.Reset();
	}
}

void AHurlingPlayer::Pass()
{
	if (CanSwing() && !IsChargingShot())
	{
		QueuedSwing = ESwing::Pass;
	}
}

void AHurlingPlayer::BeginShot()
{
	if (CanSwing() && !IsChargingShot())
	{
		ShotStartedAt = GetWorld()->GetTimeSeconds();
	}
}

bool AHurlingPlayer::IsGoalModifierHeld() const
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	return PC && (PC->IsInputKeyDown(EKeys::Gamepad_LeftShoulder) || PC->IsInputKeyDown(EKeys::Q));
}

void AHurlingPlayer::EndShot()
{
	if (IsChargingShot())
	{
		ShotPower = GetShotPower();
		bGoalAttempt = IsGoalModifierHeld();
		ShotStartedAt.Reset();
		if (CanSwing())
		{
			QueuedSwing = ESwing::Shot;
		}
	}
}

void AHurlingPlayer::ResumeShotCharge(double StartedAt)
{
	StrikeAge = 1.f;
	if (CanSwing())
	{
		ShotStartedAt = StartedAt;
	}
}

void AHurlingPlayer::QueueReceivedShot(float Power, bool bGoal, const FVector& Aim)
{
	if (!HasSliotar())
	{
		return;
	}
	StrikeAge = 1.f;
	if (CanSwing())
	{
		ShotPower = Power;
		bGoalAttempt = bGoal;
		QueuedSwing = ESwing::Shot;
		QueuedShotAim = Aim.IsNearlyZero()
			? (FVector(HurlingPractice::GoalLine, 0, 0) - GetActorLocation()).GetSafeNormal2D() : Aim;
		ShowCue(TEXT("First-touch strike."));
	}
}

void AHurlingPlayer::PlayBall()
{
	using namespace HurlingPractice;
	const FVector Origin = Sliotar->GetActorLocation();
	if (Swing == ESwing::Pass)
	{
		if (PracticeMode && PracticeMode->IsContactDrill())
		{
			PracticeMode->LinkPass(*this, SwingDirection);
		}
		else
		{
			const int32 Gate = FindPassGate(Origin, SwingDirection);
			FVector Velocity = SwingDirection * 1390.0 + FVector(0, 0, 140);
			if (Gate != INDEX_NONE)
			{
				const FVector Delta = PassGates[Gate] - Origin;
				const double FlightTime = FMath::Clamp(Delta.Size2D() / 1700.0, 0.35, 1.45);
				Velocity = Delta / FlightTime;
				Velocity.Z += BallRadius / FlightTime - 0.5 * GetWorld()->GetGravityZ() * FlightTime;
			}
			Sliotar->Pass(Velocity);
		}
	}
	else if (Swing == ESwing::Clearance)
	{
		Sliotar->Pass(SwingDirection * 1630.0 + FVector(0, 0, 218), nullptr, false);
	}
	else
	{
		const FVector Direction = AimAtPosts(Origin, SwingDirection);
		const double Speed = FMath::Lerp(2260.0, 3180.0, ShotPower);
		const bool bTowardPosts = Origin.X < GoalLine && Direction.X > .65;
		double Loft = FMath::DegreesToRadians(bGoalAttempt ? 9.0 : 20.0);
		if (!bGoalAttempt && bTowardPosts)
		{
			// A point attempt needs extra loft at close range, not more speed.
			const double Distance = (GoalLine - Origin.X) / Direction.X;
			Loft = FMath::Clamp(FMath::Atan2(CrossbarHeight + 100.0 - Origin.Z, Distance), Loft,
				FMath::DegreesToRadians(65.0));
		}
		const double ForwardSpeed = Speed * FMath::Cos(Loft);
		double Lift = Speed * FMath::Sin(Loft);
		if (bGoalAttempt && bTowardPosts)
		{
			// Aim through the lower half of the mouth without turning a long goal attempt into a lob.
			const double Travel = FMath::Max(.12, (GoalLine - Origin.X) / (Direction.X * ForwardSpeed));
			Lift = FMath::Clamp((115.0 - Origin.Z) / Travel - .5 * GetWorld()->GetGravityZ() * Travel,
				-.21 * ForwardSpeed, .25 * ForwardSpeed);
		}
		Sliotar->Strike(Direction * ForwardSpeed + FVector(0, 0, Lift), ShotPower, bGoalAttempt);
	}
	SoloAnimationAge = 1.f;
}

bool AHurlingPlayer::TryCollect(double Reach, double Height)
{
	if (!Sliotar || !Sliotar->CanCollect(*this) || (PracticeMode && PracticeMode->IsRepFinished()))
	{
		return false;
	}
	const FVector Ball = Sliotar->GetActorLocation();
	if (FVector::DistSquared2D(Ball, GetActorLocation()) > FMath::Square(Reach)
		|| Ball.Z < HurlingPractice::BallRadius * 0.5
		|| Ball.Z > GetActorLocation().Z + Height)
	{
		return false;
	}
	Sliotar->GiveTo(*this);
	if (PracticeMode)
	{
		PracticeMode->OnCollection(*this);
	}
	return true;
}

void AHurlingPlayer::Scoop()
{
	if (!Sliotar)
	{
		return;
	}
	if (const AHurlingPlayer* Carrier = Sliotar->GetCarrier(); Carrier && IsHome() != Carrier->IsHome())
	{
		StartContact(HurlingPractice::EContact::Poke);
	}
	else if (Sliotar->GetState() == ESliotarState::Loose && !TryCollect(175.0, 55.0))
	{
		ShowCue(TEXT("Get closer to scoop the sliotar."));
	}
}

void AHurlingPlayer::Shoulder()
{
	StartContact(HurlingPractice::EContact::Shoulder);
}

bool AHurlingPlayer::ResetAt(const FTransform& Start)
{
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->ClearAccumulatedForces();
	ConsumeMovementInputVector();
	if (!TeleportTo(Start.GetLocation(), Start.Rotator(), false, true))
	{
		return false;
	}
	DriveDirection = Start.GetRotation().GetForwardVector();
	LoseSliotar();
	Contact = HurlingPractice::EContact::None;
	bContactPending = bGuarding = false;
	RecoveryTime = SaveTime = 0.f;
	GaitBlend = SprintBlend = 0.f;
	GaitDirection = FVector::ForwardVector;
	PracticeCue.Reset();
	UpdatePose(0.f);
	return true;
}

void AHurlingPlayer::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!PracticeCue.IsEmpty() && GetWorld()->GetTimeSeconds() >= CueUntil)
	{
		PracticeCue.Reset();
	}
	if (QueuedSwing != ESwing::None)
	{
		Swing = QueuedSwing;
		QueuedSwing = ESwing::None;
		SwingDirection = QueuedShotAim.Get(DriveDirection);
		if (!QueuedShotAim.IsSet())
		{
			PracticeCue.Reset();
		}
		QueuedShotAim.Reset();
		StrikeAge = 0.f;
		bReleasePending = true;
	}
	RecoveryTime = FMath::Max(0.f, RecoveryTime - DeltaSeconds);
	SaveTime = FMath::Max(0.f, SaveTime - DeltaSeconds);
	if (Contact != HurlingPractice::EContact::None)
	{
		ContactAge += DeltaSeconds;
		if (bContactPending && ContactAge >= ContestContactTime)
		{
			bContactPending = false;
			if (RecoveryTime <= 0.f)
			{
				PracticeMode->ResolveContact(*this, Contact, ContactMomentum);
			}
		}
		if (ContactAge >= ContestDuration)
		{
			Contact = HurlingPractice::EContact::None;
		}
	}
	StrikeAge = FMath::Min(1.f, StrikeAge + DeltaSeconds * (Swing == ESwing::Pass ? 1.65f : 1.15f));
	SoloAnimationAge = FMath::Min(1.f, SoloAnimationAge + DeltaSeconds);
	UpdatePose(DeltaSeconds);
	UpdateCamera(DeltaSeconds);
	if (!Sliotar || (PracticeMode && PracticeMode->IsRepFinished()))
	{
		return;
	}
	if (HasSliotar())
	{
		Sliotar->MoveWithCarrier(*this, SoloAnimationAge < HurlingPractice::SoloDuration);
		if (bReleasePending && StrikeAge >= ContactTime)
		{
			bReleasePending = false;
			PlayBall();
		}
	}
	else if (!IsKeeper() || HurlingPractice::IsKeeperPickupArea(Sliotar->GetActorLocation()))
	{
		TryCollect(90.0, 0.0);
	}
}

void AHurlingPlayer::UpdateCamera(float DeltaSeconds)
{
	using namespace HurlingPractice;
	FVector Lead = BaseCameraOffset;
	float Distance = BroadcastDistance;
	bool bLiveShot = false;
	if (Sliotar && !HasSliotar())
	{
		const ESliotarState State = Sliotar->GetState();
		bLiveShot = State == ESliotarState::Shot;
		const FVector Ball = Sliotar->GetActorLocation();
		const FVector LookAhead = bLiveShot ? (Sliotar->GetFlightVelocity() * .16).GetClampedToMaxSize(480.0) : FVector::ZeroVector;
		const FVector Offset = Ball + LookAhead - GetActorLocation();
		Lead += (Planar(Offset) * (bLiveShot ? .82 : State == ESliotarState::Pass ? .56 : .36))
			.GetClampedToMaxSize(bLiveShot ? 6600.0 : 1650.0);
		if (bLiveShot)
		{
			Lead.X -= 480;
			Lead.Z += FMath::Clamp(Offset.Z * .48, 0.0, 600.0);
			Distance += static_cast<float>(FMath::Clamp((Offset.Size2D() - 850.0) * .40, 0.0, 2000.0));
		}
	}
	FVector Focus = GetActorLocation() + Lead;
	Focus.X = FMath::Clamp(Focus.X, -GoalLine - 380, GoalLine + 380);
	Focus.Y = FMath::Clamp(Focus.Y, -Touchline, Touchline);
	// Raise the near-side view above the stand roof while keeping screen directions fixed.
	const double NearStand = FMath::Clamp((Focus.Y - 2000.0) / 1900.0, 0.0, 1.0);
	const double Pitch = BroadcastPitch - 17.0 * NearStand - (bLiveShot ? 3.0 : 0.0);
	FRotator Angle = BroadcastArm->GetRelativeRotation();
	Angle.Pitch = FMath::FInterpTo(Angle.Pitch, Pitch, DeltaSeconds, 4.0);
	BroadcastArm->SetRelativeRotation(Angle);
	BroadcastArm->CameraLagSpeed = bLiveShot ? 8.f : 5.5f;
	BroadcastArm->CameraLagMaxDistance = bLiveShot ? 1100.f : 800.f;
	const FVector TargetOffset = Focus - GetActorLocation();
	BroadcastArm->TargetOffset = bLiveShot ? TargetOffset
		: FMath::VInterpTo(BroadcastArm->TargetOffset, TargetOffset, DeltaSeconds, 4.5f);
	BroadcastArm->TargetArmLength = FMath::FInterpTo(BroadcastArm->TargetArmLength, Distance, DeltaSeconds, 4.f);
}

void AHurlingPlayer::UpdatePose(float DeltaSeconds)
{
	const FVector LocalVelocity = GetActorQuat().UnrotateVector(Planar(GetVelocity()));
	const float Speed = static_cast<float>(LocalVelocity.Size());
	const float RunBlend = FMath::Min(Speed / RunSpeed, 1.f);
	GaitBlend = FMath::FInterpTo(GaitBlend, FMath::Min(Speed / 135.f, 1.f), DeltaSeconds, 10.f);
	SprintBlend = FMath::FInterpTo(SprintBlend,
		FMath::Clamp((Speed - RunSpeed) / (SprintSpeed - RunSpeed), 0.f, 1.f), DeltaSeconds, 8.f);
	if (Speed > 12.f)
	{
		GaitDirection = FMath::VInterpTo(GaitDirection, LocalVelocity.GetSafeNormal(), DeltaSeconds, 12.f);
	}
	const double HalfStride = FMath::Lerp(18.0, 48.0, RunBlend) + 10 * SprintBlend;
	const double StanceFraction = FMath::Lerp(0.61, 0.40, RunBlend) - 0.07 * SprintBlend;
	// Match the backward travel of the stance foot to the ground speed.
	const double PreviousPhase = GaitPhase;
	GaitPhase = FMath::Fmod(GaitPhase + DeltaSeconds * Speed * StanceFraction / (2 * HalfStride), 1.0);
	if (FootstepSound && Speed > 75.f && GetCharacterMovement()->IsMovingOnGround()
		&& (GaitPhase < PreviousPhase || (PreviousPhase < 0.5 && GaitPhase >= 0.5)))
	{
		UGameplayStatics::PlaySoundAtLocation(this, FootstepSound, GetActorLocation(),
			FMath::Lerp(.25f, .52f, RunBlend), GaitPhase < PreviousPhase ? .96f : 1.04f);
	}
	const double StepAngle = GaitPhase * UE_TWO_PI;

	const bool bBrace = IsGuarding();
	const double ContestBlend = Contact != HurlingPractice::EContact::None
		? Ease(ContactAge, ContestContactTime) * (1.0 - Ease(ContactAge - ContestContactTime, .28)) : 0.0;
	const double SaveReach = Ease(SaveTime, SavePoseDuration);
	const bool bKeeperSet = IsKeeper() && bBrace;
	const double Bob = GaitBlend * FMath::Abs(FMath::Sin(StepAngle)) * FMath::Lerp(1.7, 4.5, RunBlend);
	const FVector Hips(0, 15 * SaveSide * SaveReach, 96 + Bob - (bKeeperSet ? 16 : bBrace ? 9 : 0) - 14 * SaveReach);
	const FVector Chest = Hips + FVector(0, 0, 40) + GaitDirection * (4 * RunBlend + 11 * SprintBlend)
		+ FVector(18 * ContestBlend - 12 * FMath::Clamp(RecoveryTime / .25f, 0.f, 1.f), 0, -6 * ContestBlend)
		+ FVector(16, SaveSide * 39, -14) * SaveReach;
	Torso->SetRelativeLocation((Hips + Chest) * 0.5);
	Torso->SetRelativeRotation(FQuat::FindBetweenNormals(FVector::UpVector, (Chest - Hips).GetSafeNormal()));
	Torso->SetRelativeScale3D(FVector(0.30, 0.44, 0.52));
	Shorts->SetRelativeLocation(Hips);
	Shorts->SetRelativeScale3D(FVector(0.29, 0.37, 0.24));
	Segment(Neck, Chest + FVector(0, 0, 3), Chest + FVector(2, 0, 16), 10);
	Head->SetRelativeLocation(Chest + FVector(2, 0, 21));
	Head->SetRelativeScale3D(FVector(0.205, 0.188, 0.253));
	Helmet->SetRelativeLocation(Chest + FVector(1, 0, 29));
	Helmet->SetRelativeScale3D(FVector(0.225, 0.21, 0.142));
	FaceGuard->SetRelativeLocation(Chest + FVector(0, 0, 21));
	FaceGuard->SetRelativeScale3D(FVector(0.213, 0.211, 0.195));

	FVector LeftHand = FVector(43, -9, 101 + Bob) + FVector(-19, -16, -9) * SoloArc();
	if (Sliotar && !HasSliotar())
	{
		LeftHand = FVector(22, -30, 97 + Bob) + GaitDirection * (17 * RunBlend * FMath::Sin(StepAngle));
	}
	CarryLocal = LeftHand + FVector(9, -3, 7);
	FVector RightHand = FVector(18 + 7 * RunBlend * FMath::Sin(StepAngle), 29, 100 + Bob);
	FVector HurleyDirection = FVector(0.81, 0.22, -0.5);
	if (StrikeAge < StrikeDuration)
	{
		const FVector WindHand(-18, 30, 137);
		const FVector WindDirection(-0.74, 0.61, 0.31);
		const FVector FollowHand(5, -27, 143);
		const FVector FollowDirection(0.02, -0.82, 0.57);
		if (bReleasePending && Sliotar)
		{
			const FVector Ball = VisualRoot->GetComponentTransform().InverseTransformPosition(CarryPosition());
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
	else if (SoloAnimationAge < HurlingPractice::SoloDuration)
	{
		const double Tap = SoloAnimationAge < 0.12f ? Ease(SoloAnimationAge, 0.12)
			: 1.0 - Ease(SoloAnimationAge - 0.12, HurlingPractice::SoloDuration - 0.12);
		RightHand = FMath::Lerp(RightHand, FVector(-12, 45, 95), Tap);
		HurleyDirection = FMath::Lerp(HurleyDirection, FVector(0.89, -0.23, 0.42), Tap);
	}
	else if (ContestBlend > 0.0)
	{
		const bool bPoke = Contact == HurlingPractice::EContact::Poke;
		RightHand = FMath::Lerp(RightHand, bPoke ? FVector(57, 15, 103) : FVector(24, 21, 120), ContestBlend);
		HurleyDirection = FMath::Lerp(HurleyDirection, bPoke ? FVector(.96, -.2, .08) : FVector(.34, -.62, .68), ContestBlend);
	}
	else if (bBrace)
	{
		RightHand = FVector(29, 27, 119);
		HurleyDirection = FVector(.21, -.91, .35);
		if (!HasSliotar())
		{
			LeftHand = FVector(43, -30, 138);
		}
	}
	if (SaveReach > 0.0)
	{
		RightHand = FMath::Lerp(RightHand, FVector(51, SaveSide * 63 + 11, 112 + SaveHeight), SaveReach);
		HurleyDirection = FMath::Lerp(HurleyDirection, FVector(.30, SaveSide, .30), SaveReach);
		if (!HasSliotar())
		{
			LeftHand = FMath::Lerp(LeftHand, FVector(31, SaveSide * 51 - 10, 124 + SaveHeight), SaveReach);
		}
	}

	for (int32 Index = 0; Index < 2; ++Index)
	{
		const FLimbMeshes& Limb = Limbs[Index];
		const double Side = Index == 0 ? -1.0 : 1.0;
		const double Phase = FMath::Fmod(GaitPhase + Index * 0.5, 1.0);
		const bool bStance = Phase < StanceFraction;
		const double SwingPhase = bStance ? 0.0 : (Phase - StanceFraction) / (1.0 - StanceFraction);
		const double Lift = FMath::Sin(UE_PI * SwingPhase) * (FMath::Lerp(8.0, 18.0, RunBlend) + 6 * SprintBlend) * GaitBlend;
		const double Step = (bStance ? FMath::Lerp(HalfStride, -HalfStride, Phase / StanceFraction)
			: FMath::Lerp(-HalfStride, HalfStride, Ease(SwingPhase, 1.0))) * GaitBlend;
		const double SetWidth = bKeeperSet ? 26.0 : 14.0;
		const double Plant = FMath::Max(0.0, Side * SaveSide) * 44.0 * SaveReach;
		const FVector Foot = FVector(3, Side * (SetWidth + Plant), 10 + Lift) + GaitDirection * Step;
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
