#include "HurlBroadcastCamera.h"

#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HurlingCameraOptics.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingLookSettings.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HurlArchetypeAnimProfile.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingReplaySubsystem.h"
#include "Misc/AutomationTest.h"
#endif

namespace
{
	EHurlBroadcastCamMode GGlobalBroadcastCamMode = EHurlBroadcastCamMode::Broadcast;

	FAutoConsoleCommand GCameraModeConsoleCmd(
		TEXT("hurl.Camera.Mode"),
		TEXT("Switch broadcast camera mode: broadcast | pro | playerlock"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (Args.IsEmpty())
			{
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Camera.Mode = %s"),
					AHurlBroadcastCamera::GetCameraModeName(AHurlBroadcastCamera::GetGlobalCameraMode()));
				return;
			}
			EHurlBroadcastCamMode Parsed = EHurlBroadcastCamMode::Broadcast;
			if (!AHurlBroadcastCamera::ParseCameraMode(Args[0], Parsed))
			{
				UE_LOG(LogHurlingGame, Warning,
					TEXT("hurl.Camera.Mode: unknown mode '%s'. Use broadcast | pro | playerlock."), *Args[0]);
				return;
			}
			AHurlBroadcastCamera::SetGlobalCameraMode(Parsed);
			if (GEngine)
			{
				for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
				{
					if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
					{
						for (TActorIterator<AHurlBroadcastCamera> It(W); It; ++It)
						{
							if (IsValid(*It))
							{
								(*It)->SetCameraMode(Parsed);
							}
						}
					}
				}
			}
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.Camera.Mode -> %s"),
				AHurlBroadcastCamera::GetCameraModeName(Parsed));
		}));
}

AHurlBroadcastCamera::AHurlBroadcastCamera()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;

	CameraComponent = CreateDefaultSubobject<UCameraComponent>(TEXT("BroadcastCameraComponent"));
	RootComponent = CameraComponent;
	CameraComponent->SetFieldOfView(DefaultBroadcastFovDeg);
	CameraComponent->bConstrainAspectRatio = false;
	CameraMode = GGlobalBroadcastCamMode;
}

void AHurlBroadcastCamera::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	ApplyOpticsDefaults();
}

void AHurlBroadcastCamera::BeginPlay()
{
	Super::BeginPlay();
	CameraMode = GGlobalBroadcastCamMode;
	ApplyOpticsDefaults();
}

void AHurlBroadcastCamera::ApplyOpticsDefaults()
{
	if (!IsValid(CameraComponent))
	{
		return;
	}
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	HurlingCameraOptics::ApplyBroadcastPostProcess(CameraComponent->PostProcessSettings, Look, false, 0.f);
	CameraComponent->SetFieldOfView(CurrentFovDeg);
}

void AHurlBroadcastCamera::SetGlobalCameraMode(EHurlBroadcastCamMode NewMode)
{
	GGlobalBroadcastCamMode = NewMode;
}

EHurlBroadcastCamMode AHurlBroadcastCamera::GetGlobalCameraMode()
{
	return GGlobalBroadcastCamMode;
}

const TCHAR* AHurlBroadcastCamera::GetCameraModeName(EHurlBroadcastCamMode Mode)
{
	switch (Mode)
	{
	case EHurlBroadcastCamMode::Broadcast:  return TEXT("Broadcast");
	case EHurlBroadcastCamMode::EndOnPro:   return TEXT("EndOnPro");
	case EHurlBroadcastCamMode::PlayerLock: return TEXT("PlayerLock");
	default:                                return TEXT("Broadcast");
	}
}

bool AHurlBroadcastCamera::ParseCameraMode(const FString& Token, EHurlBroadcastCamMode& OutMode)
{
	if (Token.Equals(TEXT("broadcast"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("0")))
	{
		OutMode = EHurlBroadcastCamMode::Broadcast;
		return true;
	}
	if (Token.Equals(TEXT("pro"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("endonpro"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("end-on"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("endon"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("1")))
	{
		OutMode = EHurlBroadcastCamMode::EndOnPro;
		return true;
	}
	if (Token.Equals(TEXT("playerlock"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("player-lock"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("player"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("lock"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("2")))
	{
		OutMode = EHurlBroadcastCamMode::PlayerLock;
		return true;
	}
	return false;
}

void AHurlBroadcastCamera::SetCameraMode(EHurlBroadcastCamMode NewMode)
{
	CameraMode = NewMode;
}

FVector AHurlBroadcastCamera::ComputeWeightedFocusPoint(const FHurlBroadcastCameraInput& Input)
{
	// Nearest-4 players to the ball for the 15% centroid component.
	FVector NearestFourCentroid = Input.bHasBallCarrier ? Input.BallCarrierLocation : Input.BallLocation;
	FVector NearestPlayer = NearestFourCentroid;

	if (!Input.PlayerLocations.IsEmpty())
	{
		TArray<TPair<double, int32>, TInlineAllocator<32>> DistPairs;
		DistPairs.Reserve(Input.PlayerLocations.Num());
		for (int32 Idx = 0; Idx < Input.PlayerLocations.Num(); ++Idx)
		{
			const double DistSq = FVector::DistSquared(Input.PlayerLocations[Idx], Input.BallLocation);
			DistPairs.Emplace(DistSq, Idx);
		}
		DistPairs.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B)
		{
			return A.Key < B.Key;
		});

		const int32 Count = FMath::Min(4, DistPairs.Num());
		NearestPlayer = Input.PlayerLocations[DistPairs[0].Value];
		FVector Sum = FVector::ZeroVector;
		for (int32 I = 0; I < Count; ++I)
		{
			Sum += Input.PlayerLocations[DistPairs[I].Value];
		}
		NearestFourCentroid = Sum / static_cast<double>(Count);
	}

	const FVector CarrierPos = Input.bHasBallCarrier ? Input.BallCarrierLocation : NearestPlayer;
	return Input.BallLocation * WeightBall
		+ CarrierPos * WeightCarrier
		+ NearestFourCentroid * WeightNearestFour;
}

FVector AHurlBroadcastCamera::ComputeLookAheadOffset(const FVector& BallVelocity)
{
	return (BallVelocity * LookAheadSeconds).GetClampedToMaxSize(MaxLookAheadCm);
}

double AHurlBroadcastCamera::ComputeSidelineDistanceForAspect(float AspectRatio)
{
	// 16:9 (~1.778) -> 3200 cm; 21:9 ultrawide (~2.333) tightens to ~2820 cm so ultrawide doesn't add empty grass.
	constexpr float Aspect16x9 = 16.f / 9.f;
	constexpr float Aspect21x9 = 21.f / 9.f;
	const float UltrawideAlpha = FMath::Clamp((AspectRatio - Aspect16x9) / (Aspect21x9 - Aspect16x9), 0.f, 1.f);
	return FMath::Clamp(
		FMath::Lerp(DefaultSidelineDistance16x9Cm, DefaultSidelineDistance21x9Cm, static_cast<double>(UltrawideAlpha)),
		MinSidelineDistanceCm,
		MaxSidelineDistanceCm);
}

void AHurlBroadcastCamera::StepCriticallyDampedSpring(
	FVector& InOutPosition,
	FVector& InOutVelocity,
	const FVector& Target,
	double HalfLifeSeconds,
	double DeltaSeconds)
{
	if (DeltaSeconds <= 0.0)
	{
		return;
	}
	const double SafeHalfLife = FMath::Max(HalfLifeSeconds, 1e-4);
	const double Omega = static_cast<double>(UE_LN2) / SafeHalfLife;
	const FVector Delta = InOutPosition - Target;
	const FVector Temp = (InOutVelocity + Delta * Omega) * DeltaSeconds;
	const double Decay = FMath::Exp(-Omega * DeltaSeconds);
	InOutPosition = Target + (Delta + Temp) * Decay;
	InOutVelocity = (InOutVelocity - Temp * Omega) * Decay;
}

void AHurlBroadcastCamera::StepCriticallyDampedScalar(
	float& InOutValue,
	float& InOutVelocity,
	float Target,
	float HalfLifeSeconds,
	float DeltaSeconds)
{
	if (DeltaSeconds <= 0.f)
	{
		return;
	}
	const float SafeHalfLife = FMath::Max(HalfLifeSeconds, 1e-4f);
	const float Omega = UE_LN2 / SafeHalfLife;
	const float Delta = InOutValue - Target;
	const float Temp = (InOutVelocity + Delta * Omega) * DeltaSeconds;
	const float Decay = FMath::Exp(-Omega * DeltaSeconds);
	InOutValue = Target + (Delta + Temp) * Decay;
	InOutVelocity = (InOutVelocity - Temp * Omega) * Decay;
}

void AHurlBroadcastCamera::TriggerImpactPunch(float Intensity)
{
	const float Clamped = FMath::Clamp(Intensity, 0.2f, 1.f);
	ImpactPunchTargetDeg = ImpactFovPunchDeg * Clamped;
	ImpactPunchHoldRemaining = FMath::Max(ImpactPunchHoldRemaining, 0.28f);
}

void AHurlBroadcastCamera::ComputeDesiredPose(
	const FHurlBroadcastCameraInput& Input,
	FVector& OutDesiredPos,
	FVector& OutDesiredLookAt,
	float& OutBaseFovDeg) const
{
	using namespace HurlingPractice;

	const FVector BaseFocus = ComputeWeightedFocusPoint(Input);
	const FVector LookAhead = ComputeLookAheadOffset(Input.BallVelocity);
	FVector Focus = BaseFocus + LookAhead;
	Focus.X = FMath::Clamp(Focus.X, -GoalLine - 350.0, GoalLine + 350.0);
	Focus.Y = FMath::Clamp(Focus.Y, -Touchline, Touchline);
	Focus.Z = FMath::Clamp(Focus.Z, 75.0, 950.0);

	const double Attack = FMath::IsNearlyZero(Input.AttackEnd) ? 1.0 : FMath::Sign(Input.AttackEnd);
	const double BallSpeedAlpha = FMath::Clamp(Input.BallVelocity.Size() / 3200.0, 0.0, 1.0);

	switch (CameraMode)
	{
	case EHurlBroadcastCamMode::EndOnPro:
	{
		// Elevated behind-the-posts end-on Pro camera tracking upfield along AttackEnd.
		const double DollyBehind = FMath::Lerp(2050.0, 2350.0, BallSpeedAlpha);
		const double CamX = FMath::Clamp(Focus.X - Attack * DollyBehind, -GoalLine - 1150.0, GoalLine + 1150.0);
		const double CamY = FMath::Clamp(Focus.Y * 0.48, -Touchline * 0.55, Touchline * 0.55);
		const double CamZ = FMath::Lerp(980.0, 1140.0, BallSpeedAlpha);
		OutDesiredPos = FVector(CamX, CamY, CamZ);
		OutDesiredLookAt = Focus + FVector(Attack * 380.0, 0.0, 60.0);
		OutBaseFovDeg = 46.f;
		break;
	}

	case EHurlBroadcastCamMode::PlayerLock:
	{
		// Over-the-shoulder tight tracking player-lock camera following carrier / primary player.
		const FVector Anchor = Input.bHasBallCarrier ? Input.BallCarrierLocation : BaseFocus;
		FVector Forward2D(Input.BallCarrierForward.X, Input.BallCarrierForward.Y, 0.0);
		if (!Forward2D.Normalize())
		{
			Forward2D = FVector(Attack, 0.0, 0.0);
		}
		const FVector Right2D(-Forward2D.Y, Forward2D.X, 0.0);
		OutDesiredPos = Anchor - Forward2D * 520.0 + Right2D * 125.0 + FVector(0.0, 0.0, 175.0);
		OutDesiredPos.Z = FMath::Max(OutDesiredPos.Z, 215.0);
		OutDesiredLookAt = FMath::Lerp(Anchor + Forward2D * 650.0 + FVector(0.0, 0.0, 55.0), Focus, 0.45);
		OutBaseFovDeg = 52.f;
		break;
	}

	case EHurlBroadcastCamMode::Broadcast:
	default:
	{
		// Elevated sideline gantry positioning: 1350-1550 cm high, 2720-3600 cm pullback scaled for 16:9 & 21:9.
		const double AspectDist = ComputeSidelineDistanceForAspect(Input.ViewportAspectRatio);
		const double SidelinePullback = FMath::Clamp(AspectDist + 320.0 * BallSpeedAlpha, MinSidelineDistanceCm, MaxSidelineDistanceCm);
		const double NearSideLift = FMath::SmoothStep(0.0, Touchline, Focus.Y) * 85.0;
		const double CamZ = FMath::Clamp(DefaultBroadcastHeightCm + 65.0 * BallSpeedAlpha + NearSideLift,
			MinBroadcastHeightCm, MaxBroadcastHeightCm);
		const double CamX = FMath::Clamp(Focus.X, -GoalLine + 350.0, GoalLine - 350.0);
		OutDesiredPos = FVector(CamX, Focus.Y + SidelinePullback, CamZ);
		OutDesiredLookAt = Focus;
		OutBaseFovDeg = FMath::Clamp(DefaultBroadcastFovDeg, MinBroadcastFovDeg, MaxBroadcastFovDeg);
		break;
	}
	}
}

void AHurlBroadcastCamera::UpdateTracking(const FHurlBroadcastCameraInput& Input, float DeltaSeconds)
{
	FVector DesiredPos = FVector::ZeroVector;
	FVector DesiredLookAt = FVector::ZeroVector;
	float DesiredBaseFov = DefaultBroadcastFovDeg;
	ComputeDesiredPose(Input, DesiredPos, DesiredLookAt, DesiredBaseFov);
	LastDesiredFocus = DesiredLookAt;

	const float ClampedDt = FMath::Clamp(DeltaSeconds, 0.f, 0.25f);
	if (!bSpringInitialized || Input.bSnapImmediately || ClampedDt <= 0.f)
	{
		SmoothedPosition = DesiredPos;
		PositionVelocity = FVector::ZeroVector;
		SmoothedLookAt = DesiredLookAt;
		LookAtVelocity = FVector::ZeroVector;
		BaseFovSmoothed = DesiredBaseFov;
		BaseFovVelocity = 0.f;
		bSpringInitialized = true;
	}
	else
	{
		StepCriticallyDampedSpring(SmoothedPosition, PositionVelocity, DesiredPos, PositionHalfLifeSec, static_cast<double>(ClampedDt));
		StepCriticallyDampedSpring(SmoothedLookAt, LookAtVelocity, DesiredLookAt, LookAtHalfLifeSec, static_cast<double>(ClampedDt));
		StepCriticallyDampedScalar(BaseFovSmoothed, BaseFovVelocity, DesiredBaseFov, 0.22f, ClampedDt);
	}

	// Update -3 deg impact FOV punch envelope (fast critically damped punch-in, smooth recovery).
	if (ClampedDt > 0.f)
	{
		if (ImpactPunchHoldRemaining > 0.f)
		{
			ImpactPunchHoldRemaining = FMath::Max(0.f, ImpactPunchHoldRemaining - ClampedDt);
			StepCriticallyDampedScalar(CurrentImpactPunchDeg, ImpactPunchVelocity, ImpactPunchTargetDeg, 0.035f, ClampedDt);
		}
		else
		{
			ImpactPunchTargetDeg = 0.f;
			StepCriticallyDampedScalar(CurrentImpactPunchDeg, ImpactPunchVelocity, 0.f, 0.16f, ClampedDt);
		}
	}

	const float MinAllowedFov = (CameraMode == EHurlBroadcastCamMode::Broadcast) ? MinBroadcastFovDeg : 28.f;
	const float MaxAllowedFov = (CameraMode == EHurlBroadcastCamMode::Broadcast) ? MaxBroadcastFovDeg : 68.f;
	CurrentFovDeg = FMath::Clamp(BaseFovSmoothed + CurrentImpactPunchDeg, MinAllowedFov, MaxAllowedFov);

	const FVector LookDir = (SmoothedLookAt - SmoothedPosition).GetSafeNormal();
	const FRotator LookRot = LookDir.IsNearlyZero() ? FRotator(-24.f, static_cast<float>(HurlingPractice::BroadcastYaw), 0.f) : LookDir.Rotation();
	SetActorLocationAndRotation(SmoothedPosition, LookRot, false, nullptr, ETeleportType::TeleportPhysics);

	if (IsValid(CameraComponent))
	{
		CameraComponent->SetFieldOfView(CurrentFovDeg);
	}
}

void AHurlBroadcastCamera::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bAutoTrackWorld)
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	const AHurlingGameState* MatchState = WorldObj->GetGameState<AHurlingGameState>();
	if (!MatchState || !MatchState->GetSliotar())
	{
		return;
	}

	FHurlBroadcastCameraInput Input;
	const AHurlingSliotar* Ball = MatchState->GetSliotar();
	Input.BallLocation = Ball->GetActorLocation();
	Input.BallVelocity = Ball->GetFlightVelocity();
	if (const AHurlingPlayer* Carrier = Ball->GetCarrier(); IsValid(Carrier))
	{
		Input.bHasBallCarrier = true;
		Input.BallCarrierLocation = Carrier->GetActorLocation();
		Input.BallCarrierForward = Carrier->GetActorForwardVector();
		Input.AttackEnd = Carrier->AttackEnd();
	}
	for (TActorIterator<AHurlingPlayer> It(WorldObj); It; ++It)
	{
		if (IsValid(*It))
		{
			Input.PlayerLocations.Add((*It)->GetActorLocation());
		}
	}
	if (const APlayerController* PC = WorldObj->GetFirstPlayerController())
	{
		int32 SizeX = 0, SizeY = 0;
		PC->GetViewportSize(SizeX, SizeY);
		if (SizeX > 0 && SizeY > 0)
		{
			Input.ViewportAspectRatio = static_cast<float>(SizeX) / static_cast<float>(SizeY);
		}
	}
	UpdateTracking(Input, DeltaSeconds);
}

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPhase78PresentationTest, "HurlingGame.AAA.Phase78Presentation",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlPhase78PresentationTest::RunTest(const FString&)
{
	// Locate an active game world for spawning actors & exercising world subsystems.
	UWorld* GameWorld = nullptr;
	if (GEngine)
	{
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
			{
				GameWorld = W;
				break;
			}
		}
	}

	// ========================================================================================================
	// 1. Phase 7: UHurlArchetypeAnimProfile — all 6 AcceleRATE movement profiles & subtle bounded signatures
	// ========================================================================================================
	{
		const UHurlArchetypeAnimProfile& DefaultAsset = UHurlArchetypeAnimProfile::GetDefault();
		TestEqual(TEXT("Phase 7 DataAsset exposes all 6 AcceleRATE profiles"),
			DefaultAsset.Profiles.Num(), UHurlArchetypeAnimProfile::ArchetypeCount);

		TSet<FName> UniqueKeys;
		for (int32 Idx = 0; Idx < UHurlArchetypeAnimProfile::ArchetypeCount; ++Idx)
		{
			const FHurlArchetypeAnimData& P = UHurlArchetypeAnimProfile::GetDefaultProfile(Idx);
			TestEqual(FString::Printf(TEXT("Archetype %d index matches"), Idx), P.ArchetypeIndex, Idx);
			TestTrue(FString::Printf(TEXT("Archetype %d StrideLengthBias bounded [0.90..1.10]"), Idx),
				P.StrideLengthBias >= 0.90f && P.StrideLengthBias <= 1.10f);
			TestTrue(FString::Printf(TEXT("Archetype %d SpineLeanOffsetDeg bounded [-4..4]"), Idx),
				P.SpineLeanOffsetDeg >= -4.0f && P.SpineLeanOffsetDeg <= 4.0f);
			TestTrue(FString::Printf(TEXT("Archetype %d ShoulderSwayScale bounded [0.85..1.15]"), Idx),
				P.ShoulderSwayScale >= 0.85f && P.ShoulderSwayScale <= 1.15f);
			TestTrue(FString::Printf(TEXT("Archetype %d ArmSwingScale bounded [0.85..1.15]"), Idx),
				P.ArmSwingScale >= 0.85f && P.ArmSwingScale <= 1.15f);
			TestTrue(FString::Printf(TEXT("Archetype %d PelvisCrouchOffsetCm bounded [-4..4]"), Idx),
				P.PelvisCrouchOffsetCm >= -4.0f && P.PelvisCrouchOffsetCm <= 4.0f);
			TestTrue(FString::Printf(TEXT("GetArchetypeStrideScale(%d) matches profile"), Idx),
				FMath::IsNearlyEqual(UHurlArchetypeAnimProfile::GetArchetypeStrideScale(Idx), P.StrideLengthBias, 1e-4f));
			UniqueKeys.Add(UHurlArchetypeAnimProfile::GetArchetypeChooserKey(Idx));
		}
		TestEqual(TEXT("All 6 archetype Chooser keys are distinct"), UniqueKeys.Num(), 6);

		const FHurlArchetypeAnimData& Explosive = UHurlArchetypeAnimProfile::GetDefaultProfile(2);
		const FHurlArchetypeAnimData& Lengthy = UHurlArchetypeAnimProfile::GetDefaultProfile(3);
		const FHurlArchetypeAnimData& Agile = UHurlArchetypeAnimProfile::GetDefaultProfile(4);
		TestTrue(TEXT("Explosive & Agile crouch lower than Lengthy"),
			Explosive.PelvisCrouchOffsetCm <= -2.5f && Agile.PelvisCrouchOffsetCm <= -2.5f && Lengthy.PelvisCrouchOffsetCm >= 0.8f);
		TestTrue(TEXT("Lengthy stride bias exceeds Explosive stride bias"),
			UHurlArchetypeAnimProfile::GetArchetypeStrideScale(3) > UHurlArchetypeAnimProfile::GetArchetypeStrideScale(2));
	}

	// ========================================================================================================
	// 2. Section 8.1: AHurlBroadcastCamera — 60/25/15 focus, critically damped springs, 0.4s/15m look-ahead,
	//    -3 deg FOV impact punch, 16:9 vs 21:9 scaling, and all 3 camera modes
	// ========================================================================================================
	{
		// 2A. Exact 60% ball + 25% carrier + 15% nearest-4 players weighted focus
		FHurlBroadcastCameraInput FocusInput;
		FocusInput.BallLocation = FVector(1000.0, 200.0, 100.0);
		FocusInput.bHasBallCarrier = true;
		FocusInput.BallCarrierLocation = FVector(1400.0, -200.0, 90.0);
		// 6 players: 4 near ball (avg = (1100, 100, 90)) + 2 far distractors that must be ignored.
		FocusInput.PlayerLocations = {
			FVector(1000.0, 0.0, 90.0),
			FVector(1200.0, 0.0, 90.0),
			FVector(1000.0, 200.0, 90.0),
			FVector(1200.0, 200.0, 90.0),
			FVector(-6000.0, 3500.0, 90.0),
			FVector(6500.0, -3800.0, 90.0),
		};
		const FVector ComputedFocus = AHurlBroadcastCamera::ComputeWeightedFocusPoint(FocusInput);
		const FVector ExpectedFocus = FocusInput.BallLocation * 0.60
			+ FocusInput.BallCarrierLocation * 0.25
			+ FVector(1100.0, 100.0, 90.0) * 0.15;
		TestTrue(TEXT("Broadcast camera computes exact 60/25/15 weighted focus using nearest 4 players"),
			ComputedFocus.Equals(ExpectedFocus, 0.01));

		// 2B. Ball velocity look-ahead: 0.4 s * velocity, clamped to 15 m (1500 cm)
		const FVector MidLookAhead = AHurlBroadcastCamera::ComputeLookAheadOffset(FVector(2000.0, 0.0, 0.0));
		TestTrue(TEXT("0.4 s look-ahead at 20 m/s equals 8 m (800 cm)"), MidLookAhead.Equals(FVector(800.0, 0.0, 0.0), 0.01));
		const FVector ClampedLookAhead = AHurlBroadcastCamera::ComputeLookAheadOffset(FVector(5000.0, 0.0, 0.0));
		TestTrue(TEXT("0.4 s look-ahead at 50 m/s clamps strictly to 15 m (1500 cm)"),
			FMath::IsNearlyEqual(ClampedLookAhead.Size(), 1500.0, 0.01));

		// 2C. Exact critically damped springs: zero overshoot, 0.20 s look-at faster than 0.35 s position, step invariance
		FVector PosSpring(0.0, 0.0, 0.0), PosVel(0.0, 0.0, 0.0);
		FVector LookSpring(0.0, 0.0, 0.0), LookVel(0.0, 0.0, 0.0);
		const FVector Target(2000.0, 0.0, 0.0);
		bool bZeroOvershoot = true;
		double PrevPosX = -1.0;
		double PosAt1s = 0.0, LookAt1s = 0.0;
		for (int32 Step = 1; Step <= 240; ++Step)
		{
			AHurlBroadcastCamera::StepCriticallyDampedSpring(PosSpring, PosVel, Target, AHurlBroadcastCamera::PositionHalfLifeSec, 1.0 / 60.0);
			AHurlBroadcastCamera::StepCriticallyDampedSpring(LookSpring, LookVel, Target, AHurlBroadcastCamera::LookAtHalfLifeSec, 1.0 / 60.0);
			if (PosSpring.X > Target.X + 1e-3 || LookSpring.X > Target.X + 1e-3 || PosSpring.X < PrevPosX - 1e-4)
			{
				bZeroOvershoot = false;
			}
			PrevPosX = PosSpring.X;
			if (Step == 60)
			{
				PosAt1s = PosSpring.X;
				LookAt1s = LookSpring.X;
			}
		}
		TestTrue(TEXT("Critically damped springs converge monotonically with zero overshoot"), bZeroOvershoot);
		TestTrue(TEXT("Look-at spring (0.20 s half-life) converges faster than position spring (0.35 s)"),
			LookAt1s > PosAt1s + 300.0);
		TestTrue(TEXT("Both springs converge within 1% of target by 4 s"),
			FMath::Abs(PosSpring.X - Target.X) < 20.0 && FMath::Abs(LookSpring.X - Target.X) < 2.0);

		// Closed-form time-step invariance check
		FVector BigPos(0.0, 0.0, 0.0), BigVel(0.0, 0.0, 0.0);
		FVector SmallPos(0.0, 0.0, 0.0), SmallVel(0.0, 0.0, 0.0);
		AHurlBroadcastCamera::StepCriticallyDampedSpring(BigPos, BigVel, Target, 0.35, 0.10);
		for (int32 Sub = 0; Sub < 10; ++Sub)
		{
			AHurlBroadcastCamera::StepCriticallyDampedSpring(SmallPos, SmallVel, Target, 0.35, 0.01);
		}
		TestTrue(TEXT("Closed-form critically damped spring is time-step invariant"), BigPos.Equals(SmallPos, 1e-3));

		// 2D. 16:9 vs 21:9 ultrawide sideline scaling & console parser
		const double Dist16x9 = AHurlBroadcastCamera::ComputeSidelineDistanceForAspect(16.f / 9.f);
		const double Dist21x9 = AHurlBroadcastCamera::ComputeSidelineDistanceForAspect(21.f / 9.f);
		TestTrue(TEXT("Sideline pullback scales tighter for 21:9 ultrawide within [2850..4100] cm"),
			Dist16x9 >= 2850.0 && Dist16x9 <= 4100.0 && Dist21x9 >= 2850.0 && Dist21x9 < Dist16x9);

		EHurlBroadcastCamMode ParsedMode = EHurlBroadcastCamMode::Broadcast;
		TestTrue(TEXT("ParseCameraMode parses broadcast/pro/playerlock"),
			AHurlBroadcastCamera::ParseCameraMode(TEXT("broadcast"), ParsedMode) && ParsedMode == EHurlBroadcastCamMode::Broadcast
			&& AHurlBroadcastCamera::ParseCameraMode(TEXT("pro"), ParsedMode) && ParsedMode == EHurlBroadcastCamMode::EndOnPro
			&& AHurlBroadcastCamera::ParseCameraMode(TEXT("playerlock"), ParsedMode) && ParsedMode == EHurlBroadcastCamMode::PlayerLock);

		// 2E. Spawn live AHurlBroadcastCamera to test optics, -3 deg impact punch, and all 3 camera modes
		if (GameWorld)
		{
			FActorSpawnParameters Spawn;
			Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AHurlBroadcastCamera* Cam = GameWorld->SpawnActor<AHurlBroadcastCamera>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
			TestNotNull(TEXT("AHurlBroadcastCamera spawns cleanly"), Cam);
			if (Cam)
			{
				TestTrue(TEXT("AHurlBroadcastCamera applies HurlingCameraOptics ACES Filmic post-process"),
					Cam->GetCameraComponent() != nullptr
					&& Cam->GetCameraComponent()->PostProcessSettings.bOverride_FilmSlope
					&& FMath::IsNearlyEqual(Cam->GetCameraComponent()->PostProcessSettings.FilmSlope, HurlingCameraOptics::FilmSlope, 1e-3f));

				FHurlBroadcastCameraInput LiveIn = FocusInput;
				LiveIn.bSnapImmediately = true;
				Cam->SetCameraMode(EHurlBroadcastCamMode::Broadcast);
				Cam->UpdateTracking(LiveIn, 1.f / 60.f);
				const FVector BroadcastPos = Cam->GetActorLocation();
				TestTrue(TEXT("Broadcast cam sits elevated 950..1350 cm high and 2850..4100 cm back"),
					BroadcastPos.Z >= 950.0 && BroadcastPos.Z <= 1350.0
					&& (BroadcastPos.Y - Cam->GetLastDesiredFocus().Y) >= 2850.0
					&& (BroadcastPos.Y - Cam->GetLastDesiredFocus().Y) <= 4100.0);
				TestTrue(TEXT("Default Broadcast FOV is 52 deg"), FMath::IsNearlyEqual(Cam->GetCurrentFovDeg(), 52.f, 0.1f));

				// Impact FOV punch (-3 deg -> ~49 deg)
				LiveIn.bSnapImmediately = false;
				Cam->TriggerImpactPunch(1.f);
				float MinPunchedFov = Cam->GetCurrentFovDeg();
				for (int32 Step = 0; Step < 18; ++Step)
				{
					Cam->UpdateTracking(LiveIn, 1.f / 60.f);
					MinPunchedFov = FMath::Min(MinPunchedFov, Cam->GetCurrentFovDeg());
				}
				TestTrue(FString::Printf(TEXT("TriggerImpactPunch punches Broadcast FOV by ~-3 deg (min=%.2f)"), MinPunchedFov),
					MinPunchedFov <= 49.4f && MinPunchedFov >= 48.8f);
				for (int32 Step = 0; Step < 120; ++Step)
				{
					Cam->UpdateTracking(LiveIn, 1.f / 60.f);
				}
				TestTrue(TEXT("Impact FOV punch recovers smoothly back to 52 deg"),
					FMath::IsNearlyEqual(Cam->GetCurrentFovDeg(), 52.f, 0.25f));

				// Alternative camera modes: EndOnPro & PlayerLock
				LiveIn.bSnapImmediately = true;
				Cam->SetCameraMode(EHurlBroadcastCamMode::EndOnPro);
				Cam->UpdateTracking(LiveIn, 1.f / 60.f);
				const FVector ProPos = Cam->GetActorLocation();

				Cam->SetCameraMode(EHurlBroadcastCamMode::PlayerLock);
				Cam->UpdateTracking(LiveIn, 1.f / 60.f);
				const FVector LockPos = Cam->GetActorLocation();

				TestTrue(TEXT("Broadcast, EndOnPro, and PlayerLock modes produce distinct camera vantages"),
					FVector::Dist(BroadcastPos, ProPos) > 1000.0
					&& FVector::Dist(BroadcastPos, LockPos) > 1000.0
					&& FVector::Dist(ProPos, LockPos) > 800.0
					&& LockPos.Z < ProPos.Z && ProPos.Z < BroadcastPos.Z);

				Cam->Destroy();
			}
		}
	}

	// ========================================================================================================
	// 3. Section 8.3: UHurlingAudioSubsystem — dynamic crowd bed & swells, ash clash, 3 distinct strike layers,
	//    speed-varied grass boot impacts (quiet walk/idle), and sprint breathing (> 650 cm/s)
	// ========================================================================================================
	if (GameWorld)
	{
		UHurlingAudioSubsystem* Audio = GameWorld->GetSubsystem<UHurlingAudioSubsystem>();
		TestNotNull(TEXT("UHurlingAudioSubsystem exists in game world"), Audio);
		if (Audio)
		{
			// 3A. Dynamic crowd bed driven by ball X proximity + attack momentum + point/goal swells
			Audio->UpdateMatchCrowdState(0.f, 0.1f, 0.f);
			const float MidfieldCrowd = Audio->GetCrowdBedIntensity();
			Audio->UpdateMatchCrowdState(6800.f, 0.9f, 0.f);
			const float AttackCrowd = Audio->GetCrowdBedIntensity();
			TestTrue(TEXT("Crowd bed rises cleanly with goal proximity and attack momentum"),
				AttackCrowd > MidfieldCrowd + 0.30f);

			Audio->PlayPointSwell();
			const float PointSwell = Audio->GetPointSwellLevel();
			Audio->PlayGoalRoar();
			const float GoalSwell = Audio->GetGoalSwellLevel();
			TestTrue(TEXT("Point swell and Goal roar swell activate with distinct intensities"),
				PointSwell > 0.4f && GoalSwell > PointSwell);

			// 3B. Ash-on-ash hurley clash
			const int32 PrevClashes = Audio->GetHurleyClashPlayCount();
			Audio->PlayHurleyClash(FVector::ZeroVector, 0.9f);
			TestEqual(TEXT("PlayHurleyClash registers ash-on-ash clash layer"),
				Audio->GetHurleyClashPlayCount(), PrevClashes + 1);

			// 3C. 3 distinct sliotar strike layers (HandPass, GroundStrike, AirStrike)
			const int32 PrevHP = Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::HandPass);
			const int32 PrevGS = Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::GroundStrike);
			const int32 PrevAS = Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::AirStrike);
			Audio->PlayHandPass(FVector(100.0, 0.0, 120.0));
			TestEqual(TEXT("Hand-pass strike layer increments"), Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::HandPass), PrevHP + 1);
			Audio->PlayGroundStrike(FVector(200.0, 0.0, 10.0), 0.9f);
			TestEqual(TEXT("Ground strike layer increments"), Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::GroundStrike), PrevGS + 1);
			Audio->PlayAirStrike(FVector(300.0, 0.0, 130.0), 0.95f);
			TestEqual(TEXT("Air strike layer increments"), Audio->GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer::AirStrike), PrevAS + 1);
			TestTrue(TEXT("Last strike layer tracks AirStrike"), Audio->GetLastStrikeLayer() == EHurlSliotarStrikeLayer::AirStrike);

			float HpPeak = 0.f, HpZcr = 0.f; int32 HpCount = 0;
			float GsPeak = 0.f, GsZcr = 0.f; int32 GsCount = 0;
			float AsPeak = 0.f, AsZcr = 0.f; int32 AsCount = 0;
			const bool bOkHP = Audio->GetStrikeLayerAcousticProfile(EHurlSliotarStrikeLayer::HandPass, HpPeak, HpZcr, HpCount);
			const bool bOkGS = Audio->GetStrikeLayerAcousticProfile(EHurlSliotarStrikeLayer::GroundStrike, GsPeak, GsZcr, GsCount);
			const bool bOkAS = Audio->GetStrikeLayerAcousticProfile(EHurlSliotarStrikeLayer::AirStrike, AsPeak, AsZcr, AsCount);
			TestTrue(FString::Printf(TEXT("All 3 sliotar strike layers synthesize distinct non-empty acoustic waveforms (ZCR: GS=%.0f HP=%.0f AS=%.0f Hz)"),
				GsZcr, HpZcr, AsZcr),
				bOkHP && bOkGS && bOkAS
				&& HpPeak > 0.35f && GsPeak > 0.35f && AsPeak > 0.35f
				&& AsZcr > HpZcr + 400.f && AsZcr > GsZcr + 400.f
				&& FMath::Abs(HpZcr - GsZcr) > 25.f);

			// 3D. Speed-varied grass boot impacts (normal walk/idle stays silent!)
			const int32 PrevBoots = Audio->GetBootImpactPlayCount();
			Audio->PlayBootImpact(FVector(0.0, 0.0, 0.0), 150.f); // walk -> silent
			TestEqual(TEXT("Walking footsteps remain silent by design"), Audio->GetBootImpactPlayCount(), PrevBoots);
			Audio->PlayBootImpact(FVector(100.0, 0.0, 0.0), 460.f); // run
			const float RunBootVol = Audio->GetLastBootImpactVolume();
			Audio->PlayBootImpact(FVector(400.0, 0.0, 0.0), 760.f); // sprint
			const float SprintBootVol = Audio->GetLastBootImpactVolume();
			TestTrue(FString::Printf(TEXT("Grass boot impacts activate above 380 cm/s and scale with speed (run=%.2f sprint=%.2f)"),
				RunBootVol, SprintBootVol),
				Audio->GetBootImpactPlayCount() == PrevBoots + 2 && SprintBootVol > RunBootVol + 0.10f);

			// 3E. Sprint breathing (> 650 cm/s)
			Audio->UpdateSprintBreathing(500.f, 0.f, 0.f);
			TestFalse(TEXT("Sprint breathing stays off below 650 cm/s"), Audio->IsSprintBreathingActive());
			Audio->UpdateSprintBreathing(740.f, 2.5f, 0.f);
			TestTrue(TEXT("Sprint breathing activates smoothly above 650 cm/s"),
				Audio->IsSprintBreathingActive() && Audio->GetSprintBreathIntensity() > 0.35f);
			Audio->UpdateSprintBreathing(300.f, 0.f, 0.f);
			TestFalse(TEXT("Sprint breathing clears when slowing below 650 cm/s"), Audio->IsSprintBreathingActive());
		}
	}

	// ========================================================================================================
	// 4. Section 8.4: UHurlingReplaySubsystem — 12.0 s ring buffer (360+ frames @ 30 Hz), 3 replay cam angles,
	//    Section 8.0.3 central-60% framing guard, and 150 cm lens occlusion clearance
	// ========================================================================================================
	if (GameWorld)
	{
		UHurlingReplaySubsystem* Replay = GameWorld->GetSubsystem<UHurlingReplaySubsystem>();
		TestNotNull(TEXT("UHurlingReplaySubsystem exists in game world"), Replay);
		if (Replay)
		{
			TestTrue(TEXT("Replay max buffered duration is 12.0 s"),
				FMath::IsNearlyEqual(UHurlingReplaySubsystem::MaxBufferedSeconds, 12.0, 1e-4));

			// Locate or spawn a temporary sliotar so RecordFrame can exercise the full 12.0 s ring buffer.
			AHurlingSliotar* Ball = nullptr;
			bool bSpawnedTempBall = false;
			if (const AHurlingGameState* MatchState = GameWorld->GetGameState<AHurlingGameState>())
			{
				Ball = MatchState->GetSliotar();
			}
			if (!IsValid(Ball))
			{
				FActorSpawnParameters Spawn;
				Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				Ball = GameWorld->SpawnActor<AHurlingSliotar>(FVector(5000.0, 0.0, 120.0), FRotator::ZeroRotator, Spawn);
				bSpawnedTempBall = IsValid(Ball);
			}

			if (IsValid(Ball))
			{
				const bool bPrevAllow = Replay->GetAllowInAutomation();
				Replay->SetAllowInAutomation(true);
				Replay->ResetBuffer();

				TArray<TObjectPtr<AHurlingPlayer>> EmptyTeam;
				// Feed 420 frames at 30 Hz (14.0 s) and verify rolling 12.0 s ring window (360+ frames).
				for (int32 Frame = 0; Frame < 420; ++Frame)
				{
					Replay->RecordFrame(1.f / 30.f, Ball, EmptyTeam, EmptyTeam);
				}
				const double BufferedSec = Replay->GetBufferedDurationSeconds();
				TestTrue(FString::Printf(TEXT("12 s ring buffer retains ~12.0 s @ 30 Hz (frames=%d, span=%.2fs)"),
					Replay->GetBufferedFrameCount(), BufferedSec),
					Replay->GetBufferedFrameCount() >= 360 && BufferedSec >= 11.9 && BufferedSec <= 12.15);

				// Verify the 4 replay angles parse (PT P8c: + striker) & the 3 fixed ones produce distinct vantages
				EHurlReplayCamAngle ParsedAngle = EHurlReplayCamAngle::Broadcast;
				TestTrue(TEXT("ParseReplayCameraAngle parses broadcast/low/behindgoal/striker"),
					UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("broadcast"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::Broadcast
					&& UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("low"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::LowTracking
					&& UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("behindgoal"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::BehindGoal
					&& UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("striker"), ParsedAngle) && ParsedAngle == EHurlReplayCamAngle::StrikerView);

				const FVector SampleBall(6900.0, 120.0, 180.0);
				const FVector SampleStriker(5600.0, -180.0, 95.0);
				const FVector PosBroadcast = UHurlingReplaySubsystem::ComputeReplayAnglePosition(
					EHurlReplayCamAngle::Broadcast, 0.5f, SampleBall, SampleStriker, true, 1.0, -1.0);
				const FVector PosLow = UHurlingReplaySubsystem::ComputeReplayAnglePosition(
					EHurlReplayCamAngle::LowTracking, 0.5f, SampleBall, SampleStriker, true, 1.0, -1.0);
				const FVector PosBehind = UHurlingReplaySubsystem::ComputeReplayAnglePosition(
					EHurlReplayCamAngle::BehindGoal, 0.5f, SampleBall, SampleStriker, true, 1.0, -1.0);
				TestTrue(TEXT("All 3 replay camera angles occupy distinct Broadcast / LowTracking / BehindGoal positions"),
					PosBroadcast.Z >= 1300.0
					&& PosLow.Z < 400.0
					&& PosBehind.X > HurlingPractice::GoalLine
					&& FVector::Dist(PosBroadcast, PosLow) > 1200.0
					&& FVector::Dist(PosLow, PosBehind) > 600.0);

				// Verify the fallback cycle (no recorded strike: StrikerView is never in it) across 3 consecutive replays
				Replay->ClearReplayCameraOverride();
				TSet<uint8> SeenAngles;
				for (int32 ReplayIdx = 0; ReplayIdx < 3; ++ReplayIdx)
				{
					Replay->TriggerScoreReplay(true, 1.0, SampleBall, 2.0f, 0.5f);
					TestTrue(TEXT("Replay enters playback"), Replay->IsPlayingReplay());
					SeenAngles.Add(static_cast<uint8>(Replay->GetActiveReplayCameraAngle()));
					Replay->SkipReplay();
				}
				TestEqual(TEXT("Consecutive replays without a scorer cycle cleanly across the 3 fallback angles"), SeenAngles.Num(), 3);
				TestFalse(TEXT("The fallback cycle never uses Striker's View"),
					SeenAngles.Contains(static_cast<uint8>(EHurlReplayCamAngle::StrikerView)));

				// The manual cycle (CycleReplayCameraAngle) visits all 4 angles, Striker's View included.
				TSet<uint8> ManualAngles;
				for (int32 Step = 0; Step < static_cast<int32>(EHurlReplayCamAngle::Count); ++Step)
				{
					ManualAngles.Add(static_cast<uint8>(Replay->CycleReplayCameraAngle()));
				}
				TestEqual(TEXT("CycleReplayCameraAngle visits all 4 replay angles"), ManualAngles.Num(), 4);

				// Verify Section 8.0.3 central-60% subject framing check & 150 cm lens occlusion clearance
				const FVector TestCamPos(0.0, 1500.0, 300.0);
				const FVector TestSubject(0.0, 0.0, 120.0);
				const FRotator AimAtSubject = (TestSubject - TestCamPos).GetSafeNormal().Rotation();
				TestTrue(TEXT("Centered subject passes central-60% framing guard"),
					UHurlingReplaySubsystem::IsSubjectInCentral60Frame(TestCamPos, AimAtSubject, 42.f, TestSubject));
				TestFalse(TEXT("Off-frame subject fails central-60% framing guard"),
					UHurlingReplaySubsystem::IsSubjectInCentral60Frame(TestCamPos, AimAtSubject, 42.f, FVector(1200.0, 0.0, 120.0)));

				const TArray<FVector> Occluders = {TestCamPos + FVector(0.0, -35.0, 0.0)};
				const FVector ClearedPos = Replay->ResolveLensOcclusionForTest(TestCamPos, TestSubject, Occluders);
				TestTrue(FString::Printf(TEXT("Occlusion guard enforces >= 150 cm clearance (dist=%.1f cm)"),
					FVector::Dist(ClearedPos, Occluders[0])),
					FVector::Dist(ClearedPos, Occluders[0]) >= UHurlingReplaySubsystem::MinLensClearanceCm);

				Replay->ResetBuffer();
				Replay->SetAllowInAutomation(bPrevAllow);
				if (bSpawnedTempBall)
				{
					Ball->Destroy();
				}
			}
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
