#include "HurlPlayerCameraManager.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "CineCameraActor.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HurlCameraMetrics.h"
#include "HurlCameraTuning.h"
#include "HurlDeadBallCameraRig.h"
#include "HurlPlaytestSim.h"
#include "HurlingCameraOptics.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "MatchCameraSettings.h"
#include "SliotarStateComponent.h"

namespace
{
	struct FFramingFitPoint
	{
		FVector Position = FVector::ZeroVector;
		double PaddingCm = 0.0;
	};

	// Computes the minimum horizontal FOV (degrees) required so every point in Points sits inside InnerFrac of the screen.
	bool EvaluateFramingRequiredFov(
		const FVector& CamPos,
		const FRotator& CamRot,
		float AspectRatio,
		double TargetInnerFrac,
		const TArrayView<const FFramingFitPoint> Points,
		float& OutRequiredFovDeg)
	{
		const FRotationMatrix RotMat(CamRot);
		const FVector Fwd = RotMat.GetScaledAxis(EAxis::X);
		const FVector Right = RotMat.GetScaledAxis(EAxis::Y);
		const FVector Up = RotMat.GetScaledAxis(EAxis::Z);
		const double SafeInner = FMath::Clamp(TargetInnerFrac, 0.25, 0.95);
		const double SafeAspect = FMath::Max(static_cast<double>(AspectRatio), 0.5);

		double MaxHalfTanH = 0.0;
		bool bAllInFront = true;
		for (const FFramingFitPoint& Pt : Points)
		{
			const FVector Delta = Pt.Position - CamPos;
			const double Depth = FVector::DotProduct(Delta, Fwd);
			if (Depth <= 120.0)
			{
				bAllInFront = false;
				MaxHalfTanH = FMath::Max(MaxHalfTanH, 1.5);
				continue;
			}
			const double AbsRight = FMath::Abs(FVector::DotProduct(Delta, Right)) + Pt.PaddingCm;
			const double AbsUp = FMath::Abs(FVector::DotProduct(Delta, Up)) + Pt.PaddingCm;
			const double ReqH = AbsRight / (Depth * SafeInner);
			const double ReqV = (AbsUp * SafeAspect) / (Depth * SafeInner);
			MaxHalfTanH = FMath::Max(MaxHalfTanH, FMath::Max(ReqH, ReqV));
		}

		OutRequiredFovDeg = static_cast<float>(FMath::RadiansToDegrees(2.0 * FMath::Atan(MaxHalfTanH)));
		return bAllInFront;
	}

	double ComputeNearTerraceClearZ(const FVector& RefGroundPos, const FVector& CamPos, const UHurlCameraTuning& T)
	{
		if (CamPos.Y <= static_cast<double>(T.NearTerraceFrontYCm))
		{
			return CamPos.Z;
		}
		const double DyTotal = FMath::Max(1.0, CamPos.Y - RefGroundPos.Y);
		double MinZ = CamPos.Z;

		const double FrontT = (static_cast<double>(T.NearTerraceFrontYCm) - RefGroundPos.Y) / DyTotal;
		if (FrontT > 0.05 && FrontT < 1.0)
		{
			const double ReqZ = RefGroundPos.Z + (static_cast<double>(T.NearTerraceFrontClearZCm) - RefGroundPos.Z) / FrontT;
			MinZ = FMath::Max(MinZ, ReqZ);
		}
		if (CamPos.Y > static_cast<double>(T.NearTerraceBackYCm))
		{
			const double BackT = (static_cast<double>(T.NearTerraceBackYCm) - RefGroundPos.Y) / DyTotal;
			if (BackT > 0.05 && BackT < 1.0)
			{
				const double ReqZ = RefGroundPos.Z + (static_cast<double>(T.NearTerraceBackClearZCm) - RefGroundPos.Z) / BackT;
				MinZ = FMath::Max(MinZ, ReqZ);
			}
		}
		return MinZ;
	}

	double ComputeCrossbarClearZ(const FVector& RefGroundPos, const FVector& CamPos, double AttackSign, const UHurlCameraTuning& T)
	{
		using namespace HurlingPractice;
		const double OwnGoalX = -AttackSign * GoalLine;
		const double CamRel = (CamPos.X - OwnGoalX) * AttackSign;
		const double TargetRel = (RefGroundPos.X - OwnGoalX) * AttackSign;
		if (CamRel >= 0.0 || TargetRel <= 5.0)
		{
			return CamPos.Z;
		}
		const double Span = TargetRel - CamRel;
		const double TLine = (-CamRel) / FMath::Max(1.0, Span);
		const double AtGoalY = FMath::Lerp(CamPos.Y, RefGroundPos.Y, TLine);
		const double PostBlend = 1.0 - FMath::SmoothStep(PostOffset, PostOffset + 450.0, FMath::Abs(AtGoalY));
		if (PostBlend <= 0.001 || TLine <= 0.05 || TLine >= 0.98)
		{
			return CamPos.Z;
		}
		const double ClearHeight = CrossbarHeight + CrossbarThickness + static_cast<double>(T.CrossbarClearMarginCm);
		const double ReqZ = RefGroundPos.Z + (ClearHeight - RefGroundPos.Z) / (1.0 - TLine);
		return FMath::Lerp(CamPos.Z, FMath::Max(CamPos.Z, ReqZ), PostBlend);
	}
}

AHurlPlayerCameraManager::AHurlPlayerCameraManager()
{
	bAlwaysApplyModifiers = false;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
}

const AHurlingPlayer* AHurlPlayerCameraManager::GetCameraHurler() const
{
	const auto* PracticePC = Cast<AHurlingPracticeController>(PCOwner);
	return PracticePC ? PracticePC->GetCameraHurler() : nullptr;
}

void AHurlPlayerCameraManager::UpdateCamera(float DeltaTime)
{
	bRigCut = false;
	bEvaluatedRigThisUpdate = false;
	Super::UpdateCamera(DeltaTime);

	if (UWorld* W = GetWorld())
	{
		// Record live match replay sample AFTER movement, animation, and post-physics have completed (Phase 1.2.1 & 1.5).
		if (const auto* Mode = W->GetAuthGameMode<AHurlingPracticeMode>(); Mode && Mode->IsMatch())
		{
			if (auto* Replay = W->GetSubsystem<UHurlingReplaySubsystem>(); Replay && !Replay->IsPlayingReplay())
			{
				Replay->RecordFrame(DeltaTime, Mode->GetSliotar(), Mode->GetMatchTeam(true), Mode->GetMatchTeam(false));
			}
		}
		if (auto* Sim = W->GetSubsystem<UHurlPlaytestSim>())
		{
			Sim->CaptureCamera(*this, GetCameraHurler(), DeltaTime);
		}
	}
}

void AHurlPlayerCameraManager::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (IsValid(DeadBallRig))
	{
		DeadBallRig->Destroy();
		DeadBallRig = nullptr;
	}
	Super::EndPlay(EndPlayReason);
}

AHurlDeadBallCameraRig* AHurlPlayerCameraManager::GetOrCreateDeadBallRig()
{
	if (!IsValid(DeadBallRig) && GetWorld())
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		DeadBallRig = GetWorld()->SpawnActor<AHurlDeadBallCameraRig>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (DeadBallRig)
		{
			DeadBallRig->EnsureCamerasSpawned();
		}
	}
	return DeadBallRig.Get();
}

void AHurlPlayerCameraManager::ResetCameraRig()
{
	bRigInitialized = false;
	bEvaluatedRigThisUpdate = false;
	bLastFrameUsedExternalCamera = false;
	bHasPrevRawInputs = false;
	ViewModeBlendRemaining = 0.f;
	TargetSwitchBlendRemaining = 0.f;
	LastActivePlayer.Reset();
	LastTrackedBallPos = FVector::ZeroVector;
	SmoothedPlayerPos = FVector::ZeroVector;
	SmoothedPlayerVel = FVector::ZeroVector;
	SmoothedBallPos = FVector::ZeroVector;
	SmoothedBallVel = FVector::ZeroVector;
	SmoothedLandingPos = FVector::ZeroVector;
	EffectiveLandingWeight = 0.f;
	FilteredPlayerVel = FVector::ZeroVector;
	FilteredBallVel = FVector::ZeroVector;
	SmoothedLookAheadDir = FVector(1.0, 0.0, 0.0);
	SmoothedLookAheadDirVel = FVector::ZeroVector;
	CurrentLookAheadVec = FVector::ZeroVector;
	CurrentLookAheadVel = FVector::ZeroVector;
	SprintGate.Reset(false);
	SprintBlend = 0.f;
	LookAheadGate.Reset(false);
	LookAheadEnableBlend = 0.f;
	WideFramingGate.Reset(false);
	WideFramingBlend = 0.f;
	DeadZonedFocus = FVector::ZeroVector;
	BallPriorityAlpha = 0.f;
	ShotFlightTrackAlpha = 0.f;
	SmoothedZoomNorm = 0.f;
	CurrentOcclusionOffset = FVector::ZeroVector;
	CurrentOcclusionVel = FVector::ZeroVector;
	CurrentCamVel = FVector::ZeroVector;
	PreFilteredCamPos = FVector::ZeroVector;
	PreFilteredCamVel = FVector::ZeroVector;
	bPrevBallAirborne = false;
	FlightRemainingTrackedSec = 0.f;
	PrevTargetLandingWeight = 0.f;
	SmoothedLookTarget = FVector::ZeroVector;
	SmoothedLookTargetVel = FVector::ZeroVector;
	CurrentYawVelDegS = 0.0;
	CurrentPitchVelDegS = 0.0;
	CurrentFovVel = 0.f;
	bActivePlayerOffScreen = false;
	ActivePlayerOffScreenDir = FVector2D(1.0, 0.0);
	PeakYawSpeedDegS = 0.f;
	SafeFrameBreakCount = 0;
}

float AHurlPlayerCameraManager::ResolveViewportAspectRatio() const
{
	if (PCOwner)
	{
		int32 W = 0, H = 0;
		PCOwner->GetViewportSize(W, H);
		if (W > 0 && H > 0)
		{
			return FMath::Clamp(static_cast<float>(W) / static_cast<float>(H), 1.2f, 3.6f);
		}
	}
	return 16.f / 9.f;
}

bool AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
	const FVector& WorldPoint,
	const FVector& CamLoc,
	const FRotator& CamRot,
	float HorizontalFovDeg,
	float AspectRatio,
	FVector2D& OutUV)
{
	const FRotationMatrix RotMat(CamRot);
	const FVector Forward = RotMat.GetScaledAxis(EAxis::X);
	const FVector Right = RotMat.GetScaledAxis(EAxis::Y);
	const FVector Up = RotMat.GetScaledAxis(EAxis::Z);

	const FVector Delta = WorldPoint - CamLoc;
	const double Depth = FVector::DotProduct(Delta, Forward);
	if (Depth <= 10.0)
	{
		OutUV = FVector2D(-1.0, -1.0);
		return false;
	}

	const double HalfTanH = FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(HorizontalFovDeg)));
	const double HalfTanV = HalfTanH / FMath::Max(static_cast<double>(AspectRatio), 0.5);

	const double RightCoord = FVector::DotProduct(Delta, Right) / (Depth * HalfTanH);
	const double UpCoord = FVector::DotProduct(Delta, Up) / (Depth * HalfTanV);

	OutUV.X = 0.5 + 0.5 * RightCoord;
	OutUV.Y = 0.5 - 0.5 * UpCoord;
	return true;
}

void AHurlPlayerCameraManager::StepRigForTest(float DeltaTime, FMinimalViewInfo& OutPOV)
{
	bEvaluatedRigThisUpdate = false;
	EvaluateUnifiedMatchRig(DeltaTime, OutPOV);
}

void AHurlPlayerCameraManager::UpdateViewTarget(FTViewTarget& OutVT, float DeltaTime)
{
	// Let external camera actors (Replays, Capture review cameras, Dead-ball ACineCameraActors) run natively.
	if (OutVT.Target && (OutVT.Target->IsA<ACameraActor>() || OutVT.Target->IsA<ACineCameraActor>()))
	{
		bLastFrameUsedExternalCamera = true;
		Super::UpdateViewTarget(OutVT, DeltaTime);
		return;
	}
	if (UWorld* W = GetWorld())
	{
		if (const auto* Replay = W->GetSubsystem<UHurlingReplaySubsystem>(); Replay && Replay->IsPlayingReplay())
		{
			bLastFrameUsedExternalCamera = true;
			Super::UpdateViewTarget(OutVT, DeltaTime);
			return;
		}
	}

	AHurlingPlayer* TargetHurler = Cast<AHurlingPlayer>(OutVT.Target);
	if (!TargetHurler)
	{
		Super::UpdateViewTarget(OutVT, DeltaTime);
		return;
	}

	if (bLastFrameUsedExternalCamera)
	{
		// Returning from a dead-ball cine camera or replay: cleanly cut & re-seed the live rig
		// on the new play instead of snapping/whipping from the stale pre-stoppage position.
		bLastFrameUsedExternalCamera = false;
		bRigInitialized = false;
	}

	if (!bEvaluatedRigThisUpdate)
	{
		EvaluateUnifiedMatchRig(DeltaTime, CachedRigPOV);
		bEvaluatedRigThisUpdate = true;
	}
	OutVT.POV = CachedRigPOV;

	// Apply ACES Filmic broadcast optics & keep player's legacy lens FOV synced for tests querying UCameraComponent::FieldOfView.
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	OutVT.POV.PostProcessBlendWeight = 1.f;
	HurlingCameraOptics::ApplyBroadcastPostProcess(OutVT.POV.PostProcessSettings, Look, false, 0.f);
	if (UCameraComponent* PlayerLens = TargetHurler->FindComponentByClass<UCameraComponent>())
	{
		PlayerLens->SetFieldOfView(OutVT.POV.FOV);
	}
}

FVector AHurlPlayerCameraManager::ComputeWorldOcclusionOffset(const FVector& FocusPos, const FVector& DesiredCamPos) const
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return FVector::ZeroVector;
	}
	const UHurlCameraTuning& T = UHurlCameraTuning::GetDefault();
	FCollisionQueryParams Query(SCENE_QUERY_STAT(HurlCameraOcclusion), false);
	Query.AddIgnoredActor(this);
	if (const AHurlingPlayer* Active = GetCameraHurler())
	{
		Query.AddIgnoredActor(Active);
	}
	if (const auto* Mode = W->GetAuthGameMode<AHurlingPracticeMode>())
	{
		if (const AHurlingSliotar* Ball = Mode->GetSliotar())
		{
			Query.AddIgnoredActor(Ball);
		}
		for (const AHurlingPlayer* P : Mode->GetMatchTeam(true)) { if (IsValid(P)) { Query.AddIgnoredActor(P); } }
		for (const AHurlingPlayer* P : Mode->GetMatchTeam(false)) { if (IsValid(P)) { Query.AddIgnoredActor(P); } }
	}

	const FVector RayStart = FocusPos + FVector(0.0, 0.0, 120.0);
	FHitResult Hit;
	const bool bBlocked = W->SweepSingleByChannel(
		Hit,
		RayStart,
		DesiredCamPos,
		FQuat::Identity,
		ECC_Camera,
		FCollisionShape::MakeSphere(T.OcclusionProbeRadiusCm),
		Query);
	if (!bBlocked || !Hit.bBlockingHit)
	{
		return FVector::ZeroVector;
	}
	const FVector SafePos = Hit.Location + Hit.Normal * static_cast<double>(T.OcclusionProbeRadiusCm * 1.25f);
	FVector Offset = SafePos - DesiredCamPos;
	if (DesiredCamPos.Z + Offset.Z < static_cast<double>(T.MinCameraHeightCm))
	{
		Offset.Z = static_cast<double>(T.MinCameraHeightCm) - DesiredCamPos.Z;
	}
	return Offset;
}

void AHurlPlayerCameraManager::EvaluateUnifiedMatchRig(float DeltaTime, FMinimalViewInfo& OutPOV)
{
	using namespace HurlingPractice;

	UWorld* W = GetWorld();
	UMatchCameraDirector* Director = W ? W->GetSubsystem<UMatchCameraDirector>() : nullptr;
	const UHurlCameraTuning& T = UHurlCameraTuning::GetDefault();
	const AHurlingPracticeController* PracticePC = Cast<AHurlingPracticeController>(PCOwner);
	const EHurlingCameraView ViewMode = PracticePC ? PracticePC->GetCameraView() : EHurlingCameraView::ProAngled;
	const float TargetZoomNorm = PracticePC ? PracticePC->GetCameraZoomNormalized() : 0.f;

	const float Dt = FMath::Clamp(DeltaTime, 0.f, T.MaxDeltaTimeSec);
	const float Aspect = ResolveViewportAspectRatio();

	// 1. Evaluate Layer 3 Director (ball state, airborne landing prediction, mode context).
	FMatchCameraDirectorOutput DirOut;
	if (Director)
	{
		DirOut = Director->Evaluate(Dt);
	}
	else
	{
		const AHurlingPlayer* FallbackPlayer = GetCameraHurler();
		const FVector FallbackPos = FallbackPlayer ? FallbackPlayer->GetVisualFocusLocation() : FVector::ZeroVector;
		DirOut.RawFocusPoint = FallbackPos;
		DirOut.InputBallPos = FallbackPos;
		DirOut.InputLandingPos = FallbackPos;
	}

	// 2. Sample post-movement visual mesh position (never raw capsule!) and post-physics ball state.
	const AHurlingPlayer* ActivePlayer = GetCameraHurler();
	if (!ActivePlayer)
	{
		ActivePlayer = Cast<AHurlingPlayer>(GetViewTarget());
	}

	const USliotarStateComponent* BallState = Director ? Director->GetBoundStateComponent() : nullptr;
	const FVector CurrRawBallPos = BallState ? BallState->GetInterpolatedPosition() : DirOut.InputBallPos;
	const FVector CurrRawBallVel = BallState ? BallState->GetCachedVelocity() : DirOut.FilteredBallVelocity;
	const FVector CurrRawPlayerPos = ActivePlayer ? ActivePlayer->GetVisualFocusLocation() : CurrRawBallPos;
	const FVector CurrRawPlayerVel = ActivePlayer ? ActivePlayer->GetVelocity() : FVector::ZeroVector;
	const FVector CurrRawLandingPos = DirOut.bBallAirborne ? DirOut.InputLandingPos : CurrRawBallPos;

	const double AttackSign = ActivePlayer ? ActivePlayer->AttackEnd()
		: (!FMath::IsNearlyZero(DirOut.AttackEndSign) ? FMath::Sign(DirOut.AttackEndSign) : 1.0);

	// Only hard-cut on initialization, explicit stoppage hard cut, or a reset teleport exceeding HardCutTeleportDistanceCm (12 m).
	// Normal target switches NEVER hard-cut; they blend smoothly over 0.4-0.6 s via TargetSwitchBlendRemaining.
	const bool bExtremeTeleport = bRigInitialized
		&& FVector::Dist2D(CurrRawBallPos, LastTrackedBallPos) > static_cast<double>(T.HardCutTeleportDistanceCm);
	LastTrackedBallPos = CurrRawBallPos;

	const bool bHardCut = !bRigInitialized || DirOut.bRequestHardCut || bExtremeTeleport;
	bRigCut |= bHardCut;

	// Detect active-player switch (Phase 1.2.6: blend over 0.4-0.6 s with spring, never in one frame).
	// Note: during [T - Dt, T] we step using PrevRawPlayerPos (the player active BEFORE T), and latch the switch
	// AT T so 30, 60, and 144 fps all begin blending at the exact same timestamp T (never retroactively at T - Dt).
	const bool bPlayerSwitchedThisFrame = (!bHardCut && ActivePlayer != LastActivePlayer.Get() && LastActivePlayer.IsValid());
	LastActivePlayer = ActivePlayer;

	// Detect user camera view switch.
	if (!bRigInitialized || LastViewMode != static_cast<uint8>(ViewMode))
	{
		LastViewMode = static_cast<uint8>(ViewMode);
		ViewModeBlendRemaining = bHardCut ? 0.f : T.ViewModeBlendSec;
	}

	// Target landing weight: 0.8 while airborne, ramping smoothly to 1.0 over the final 1.5 s of flight (1.3).
	float TargetLandingWeight = 0.f;
	if (DirOut.bBallAirborne)
	{
		const float Ramp = 1.f - FMath::SmoothStep(0.f, T.LandingWeightRampRemainingSec, DirOut.FlightRemainingSec);
		TargetLandingWeight = FMath::Lerp(T.LandingWeightFlightStart, T.LandingWeightFlightEnd, Ramp);
	}

	const AHurlingSliotar* Ball = BallState ? Cast<AHurlingSliotar>(BallState->GetOwner()) : nullptr;
	const bool bIsPuckOutSetup = (DirOut.Mode == EMatchCameraMode::DeadBallSetup
		&& BallState && BallState->GetActiveRestartType() == HurlingMatch::ERestart::PuckOut);
	const bool bPuckOutInFlight = (Ball && Ball->GetPuckOutFlightOrigin().IsSet())
		|| (BallState && BallState->IsCurrentFlightPuckOut() && DirOut.bBallAirborne);
	const bool bIsLiveShot = (DirOut.Mode == EMatchCameraMode::Shot)
		|| (Ball && (Ball->GetState() == ESliotarState::Shot || Ball->HasRecentNetContact()));

	// Helper: solves desired camera position, look target, and FOV for a given substep state.
	const auto SolveDesiredPose = [&](
		const FVector& SubPlayerPos,
		const FVector& SubBallPos,
		const FVector& SubLandingPos,
		float SubLandingWeight,
		const FVector& SubFocus,
		float SubBallPriority,
		float SubZoomNorm,
		FVector& OutDesiredCamPos,
		FVector& OutDesiredLookTarget,
		float& OutDesiredFovDeg,
		bool& OutHitClampFallback)
	{
		OutHitClampFallback = false;
		const double UltrawideScale = (Aspect > T.UltrawideAspectThreshold)
			? FMath::Clamp(1.778 / static_cast<double>(Aspect), static_cast<double>(T.UltrawideMinDistanceScale), 1.0)
			: 1.0;

		const double ZoomNormClamped = FMath::Clamp(static_cast<double>(SubZoomNorm), -1.0, 1.0);
		const double ZoomDistScale = (ZoomNormClamped < 0.0)
			? FMath::Lerp(1.0, static_cast<double>(T.CameraZoomDistanceScaleMin), -ZoomNormClamped)
			: FMath::Lerp(1.0, static_cast<double>(T.CameraZoomDistanceScaleMax), ZoomNormClamped);
		const double ZoomHeightScale = FMath::Lerp(1.0, ZoomDistScale, static_cast<double>(T.CameraZoomHeightScaleInfluence));
		const float ZoomFovOffsetDeg = (SubZoomNorm < 0.f)
			? FMath::Lerp(0.f, T.CameraZoomFovOffsetMinDeg, FMath::Clamp(-SubZoomNorm, 0.f, 1.f))
			: FMath::Lerp(0.f, T.CameraZoomFovOffsetMaxDeg, FMath::Clamp(SubZoomNorm, 0.f, 1.f));

		const double Prio = FMath::Clamp(static_cast<double>(SubBallPriority), 0.0, 1.0);
		const FVector BlendedLanding = FMath::Lerp(SubFocus, SubLandingPos, static_cast<double>(SubLandingWeight));
		const double PlayerHalfH = static_cast<double>(T.PlayerFramingHalfHeightCm);
		const double BallPad = static_cast<double>(T.BallFramingPaddingCm);

		const double Wp = static_cast<double>(T.ActivePlayerWeight);
		const double Wb = static_cast<double>(T.BallWeight);
		const double Wl = static_cast<double>(SubLandingWeight);
		FVector CenterAll = (SubPlayerPos * Wp + SubBallPos * Wb + SubLandingPos * Wl) / FMath::Max(Wp + Wb + Wl, 0.01);
		if (bIsPuckOutSetup)
		{
			// Frame keeper + outfield receiving wave cleanly during puck-out setup.
			CenterAll.X = FMath::Clamp(CenterAll.X + AttackSign * static_cast<double>(T.PuckOutSetupLeadCm), -GoalLine + 500.0, GoalLine - 500.0);
		}
		FVector CenterBall = (SubBallPos * Wb + SubLandingPos * Wl) / FMath::Max(Wb + Wl, 0.01);
		if (bPuckOutInFlight)
		{
			// Cap planar downfield lead ahead of the airborne puck-out and preserve minimum setup lead
			// while EffectiveLandingWeight ramps up so the camera never dips backward on release.
			const FVector Delta2D(CenterBall.X - SubBallPos.X, CenterBall.Y - SubBallPos.Y, 0.0);
			const FVector Capped2D = Delta2D.GetClampedToMaxSize(static_cast<double>(T.PuckOutFlightLeadCapCm));
			const double MinLeadX = AttackSign * static_cast<double>(T.PuckOutSetupLeadCm);
			const double LeadX = (Capped2D.X * AttackSign < static_cast<double>(T.PuckOutSetupLeadCm))
				? MinLeadX
				: Capped2D.X;
			CenterBall.X = SubBallPos.X + LeadX;
			CenterBall.Y = SubBallPos.Y + Capped2D.Y;
		}
		double PostApproach = 0.0;
		double ShotEnd = AttackSign;
		if (bIsLiveShot && !DirOut.bHoldGoalMouth)
		{
			ShotEnd = !FMath::IsNearlyZero(DirOut.AttackEndSign) ? FMath::Sign(DirOut.AttackEndSign) : AttackSign;
			PostApproach = 1.0 - FMath::SmoothStep(
				static_cast<double>(T.ShotPostApproachFullDistCm),
				static_cast<double>(T.ShotPostApproachStartDistCm),
				FMath::Max(0.0, GoalLine - ShotEnd * SubBallPos.X));
			const FVector PostMid(ShotEnd * GoalLine, 0.0, PostHeight * 0.45);
			CenterBall = FMath::Lerp(CenterBall, PostMid, PostApproach * static_cast<double>(T.ShotPostFocusBlend));
		}

		// Continuous C-infinity framing fit points: smoothly blends the active player point onto CenterBall as Prio -> 1 (zero step cliffs!).
		const FVector FitPlayerPos = FMath::Lerp(SubPlayerPos, CenterBall, Prio);
		const double FitPlayerHalfH = PlayerHalfH * (1.0 - Prio);
		const double FitPlayerPad = 55.0 * (1.0 - Prio) + 10.0;

		TArray<FFramingFitPoint, TInlineAllocator<10>> ActiveFitPts;
		ActiveFitPts.Add({FitPlayerPos + FVector(0.0, 0.0, FitPlayerHalfH), FitPlayerPad});
		ActiveFitPts.Add({FitPlayerPos - FVector(0.0, 0.0, FitPlayerHalfH), FitPlayerPad});
		ActiveFitPts.Add({SubBallPos, BallPad});
		if (SubLandingWeight > 0.02f && !bPuckOutInFlight)
		{
			ActiveFitPts.Add({BlendedLanding, BallPad * static_cast<double>(SubLandingWeight)});
		}
		if (PostApproach > 0.01)
		{
			ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine, -PostOffset, 0.0), PostApproach), 35.0});
			ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine,  PostOffset, 0.0), PostApproach), 35.0});
			ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine, -PostOffset, PostHeight), PostApproach), 35.0});
			ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine,  PostOffset, PostHeight), PostApproach), 35.0});
		}

		TArray<FFramingFitPoint, TInlineAllocator<8>> BallOnlyPts;
		BallOnlyPts.Add({SubBallPos, BallPad});
		if (SubLandingWeight > 0.02f && !bPuckOutInFlight)
		{
			BallOnlyPts.Add({BlendedLanding, BallPad * static_cast<double>(SubLandingWeight)});
		}
		if (PostApproach > 0.01)
		{
			BallOnlyPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine, -PostOffset, 0.0), PostApproach), 35.0});
			BallOnlyPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine,  PostOffset, 0.0), PostApproach), 35.0});
			BallOnlyPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine, -PostOffset, PostHeight), PostApproach), 35.0});
			BallOnlyPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine,  PostOffset, PostHeight), PostApproach), 35.0});
		}

		const FVector EffectiveCenter = FMath::Lerp(CenterAll, CenterBall, Prio);
		const FVector EffectiveFocus = FMath::Lerp(SubFocus, CenterBall, Prio);

		const float SafeTargetInner = T.SafeFrameTargetInnerFrac;
		const float MinFov = T.GlobalMinFovDeg;
		const float MaxFov = T.GlobalMaxFovDeg;

		if (ViewMode == EHurlingCameraView::Broadcast)
		{
			// 1.4 Broadcast: side-on from stand, elevation 12-18 m, 35-50 m from touchline (at Normal zoom), tracks along touchline, FOV 30-40 deg.
			const double MinTouch = (ZoomNormClamped < 0.0)
				? FMath::Lerp(static_cast<double>(T.BroadcastMinTouchlineDistCm), static_cast<double>(T.CameraZoomBroadcastDistMinCm), -ZoomNormClamped)
				: static_cast<double>(T.BroadcastMinTouchlineDistCm);
			const double MaxTouch = static_cast<double>(T.BroadcastMaxTouchlineDistCm);
			const double MinElev = static_cast<double>(T.BroadcastMinElevationCm);
			const double MaxElev = static_cast<double>(T.BroadcastMaxElevationCm);
			const float ModeBroadcastDefaultFov = FMath::Clamp(T.BroadcastDefaultFovDeg + ZoomFovOffsetDeg, MinFov, T.BroadcastMaxFovDeg);
			const float ModeBroadcastMinFov = FMath::Min(T.BroadcastMinFovDeg, ModeBroadcastDefaultFov);

			double BaseTouch = FMath::Clamp(
				(static_cast<double>(T.BroadcastDefaultTouchlineDistCm) * ZoomDistScale
					+ static_cast<double>(T.BroadcastSprintDistanceAddCm) * static_cast<double>(SprintBlend)
					+ static_cast<double>(T.BroadcastWideBiasDistanceAddCm) * static_cast<double>(WideFramingBlend)) * UltrawideScale,
				MinTouch, MaxTouch);
			double BaseElev = FMath::Clamp(static_cast<double>(T.BroadcastDefaultElevationCm) * ZoomHeightScale, MinElev, MaxElev);

			FVector LookPt = FMath::Lerp(EffectiveFocus, EffectiveCenter, 0.65);
			const double HighBallMidZ = Prio > 0.55 ? CenterBall.Z : (0.5 * (SubPlayerPos.Z + SubBallPos.Z));
			LookPt.Z = FMath::Clamp(FMath::Max(LookPt.Z, HighBallMidZ), 85.0, 950.0);
			const double RailX = FMath::Clamp(LookPt.X, -static_cast<double>(T.BroadcastRailMaxXCm), static_cast<double>(T.BroadcastRailMaxXCm));

			FVector CandPos(RailX, Touchline + BaseTouch, BaseElev);
			CandPos.Z = FMath::Clamp(ComputeNearTerraceClearZ(FVector(LookPt.X, FMath::Max(SubPlayerPos.Y, SubBallPos.Y), 0.0), CandPos, T), MinElev, MaxElev);
			FRotator CandRot = (LookPt - CandPos).Rotation();
			CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.BroadcastMinPitchDeg), static_cast<double>(T.BroadcastMaxPitchDeg));
			CandRot.Roll = 0.0;

			float ReqFov = ModeBroadcastDefaultFov;
			EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);

			float SolvedFov = FMath::Max(ModeBroadcastDefaultFov, ReqFov);
			if (SolvedFov > T.BroadcastMaxFovDeg)
			{
				const double PullAlpha = FMath::Clamp(
					(static_cast<double>(SolvedFov - T.BroadcastMaxFovDeg)) / 14.0, 0.0, 1.0);
				const double WideTouch = FMath::Lerp(BaseTouch, MaxTouch, PullAlpha);
				const double WideElev = FMath::Lerp(BaseElev, MaxElev, PullAlpha);
				CandPos = FVector(RailX, Touchline + WideTouch, WideElev);
				CandPos.Z = FMath::Clamp(ComputeNearTerraceClearZ(FVector(LookPt.X, FMath::Max(SubPlayerPos.Y, SubBallPos.Y), 0.0), CandPos, T), MinElev, MaxElev);
				const FVector MidFit = FMath::Lerp((SubPlayerPos + SubBallPos) * 0.5, CenterBall, Prio);
				LookPt = FMath::Lerp(LookPt, FVector(MidFit.X, MidFit.Y, FMath::Clamp(MidFit.Z, 90.0, 950.0)), PullAlpha * 0.80);
				CandPos.X = FMath::Clamp(LookPt.X, -static_cast<double>(T.BroadcastRailMaxXCm), static_cast<double>(T.BroadcastRailMaxXCm));
				CandRot = (LookPt - CandPos).Rotation();
				CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.BroadcastMinPitchDeg), static_cast<double>(T.BroadcastMaxPitchDeg));
				CandRot.Roll = 0.0;
				EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);
				SolvedFov = FMath::Max(ModeBroadcastDefaultFov, ReqFov);
			}

			if (SolvedFov > MaxFov)
			{
				OutHitClampFallback = true;
				CandPos = FVector(FMath::Clamp(CenterBall.X, -static_cast<double>(T.BroadcastRailMaxXCm), static_cast<double>(T.BroadcastRailMaxXCm)), Touchline + MaxTouch, MaxElev);
				const FVector BallLook(CenterBall.X, CenterBall.Y, FMath::Clamp(CenterBall.Z, 90.0, 950.0));
				LookPt = FMath::Lerp(LookPt, BallLook, Prio);
				CandPos.X = FMath::Clamp(LookPt.X, -static_cast<double>(T.BroadcastRailMaxXCm), static_cast<double>(T.BroadcastRailMaxXCm));
				CandRot = (LookPt - CandPos).Rotation();
				CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.BroadcastMinPitchDeg), static_cast<double>(T.BroadcastMaxPitchDeg));
				CandRot.Roll = 0.0;
				EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, BallOnlyPts, ReqFov);
				SolvedFov = FMath::Clamp(FMath::Max(ModeBroadcastDefaultFov, ReqFov), ModeBroadcastMinFov, MaxFov);
			}
			else
			{
				SolvedFov = FMath::Clamp(SolvedFov, ModeBroadcastMinFov, MaxFov);
			}

			OutDesiredCamPos = CandPos;
			OutDesiredLookTarget = LookPt;
			OutDesiredFovDeg = SolvedFov;
		}
		else if (ViewMode == EHurlingCameraView::EndToEnd)
		{
			// 1.4 End-to-End: behind attacking direction, using landing-point lead on long strikes!
			const double MaxBehind = static_cast<double>(T.EndToEndMaxBehindCm);
			const double BaseBehind = FMath::Clamp(
				(static_cast<double>(T.EndToEndTightBehindCm) * ZoomDistScale
					+ static_cast<double>(T.EndToEndSprintDistanceAddCm) * static_cast<double>(SprintBlend)
					+ static_cast<double>(T.EndToEndWideBiasDistanceAddCm) * static_cast<double>(WideFramingBlend)) * UltrawideScale,
				static_cast<double>(T.EndToEndTightBehindCm) * static_cast<double>(T.CameraZoomDistanceScaleMin) * 0.75,
				MaxBehind);
			const double MaxHeight = static_cast<double>(T.EndToEndMaxHeightCm);
			const double BaseHeight = FMath::Clamp(
				static_cast<double>(T.EndToEndTightHeightCm) * ZoomHeightScale,
				static_cast<double>(T.MinCameraHeightCm),
				MaxHeight);
			const float ModeEndTightFov = FMath::Clamp(T.EndToEndTightFovDeg + ZoomFovOffsetDeg, MinFov, MaxFov - 4.f);

			double RearAlongAttack = FMath::Min(FitPlayerPos.X * AttackSign, SubBallPos.X * AttackSign);
			if (SubLandingWeight > 0.05f)
			{
				RearAlongAttack = FMath::Min(RearAlongAttack, BlendedLanding.X * AttackSign);
			}
			const double FrontAlongAttack = FMath::Max(
				FMath::Max(FitPlayerPos.X * AttackSign, SubBallPos.X * AttackSign),
				BlendedLanding.X * AttackSign);
			const double DepthSpan = FMath::Max(0.0, FrontAlongAttack - RearAlongAttack);
			const double LateralSpan = FMath::Max(
				FMath::Abs(FitPlayerPos.Y - SubBallPos.Y),
				SubLandingWeight > 0.05f ? FMath::Abs(FitPlayerPos.Y - BlendedLanding.Y) : 0.0);

			const double OwnGoalDist = FMath::Max(0.0, FitPlayerPos.X * AttackSign + GoalLine);
			const double NearOwnGoal = 1.0 - FMath::SmoothStep(
				static_cast<double>(T.EndToEndNearOwnGoalFullCm),
				static_cast<double>(T.EndToEndNearOwnGoalStartCm),
				OwnGoalDist);
			const double ForwardLead = FMath::Lerp(
				static_cast<double>(T.EndToEndForwardLookLeadCm) * FMath::Min(1.0, ZoomDistScale),
				static_cast<double>(T.EndToEndNearOwnGoalLookLeadCm),
				NearOwnGoal)
				* (1.0 - 0.6 * static_cast<double>(WideFramingBlend))
				* (1.0 - static_cast<double>(SubLandingWeight))
				* (1.0 - Prio);
			FVector BaseLook = EffectiveFocus + FVector(AttackSign * ForwardLead, 0.0, FMath::Lerp(90.0, 40.0, NearOwnGoal));
			if (SubLandingWeight > 0.01f)
			{
				const FVector StrikeFocus = FMath::Lerp(EffectiveCenter, SubLandingPos, static_cast<double>(T.EndToEndLandingLeadFraction));
				BaseLook = FMath::Lerp(BaseLook, StrikeFocus, static_cast<double>(SubLandingWeight));
			}
			if (PostApproach > 0.01)
			{
				BaseLook = FMath::Lerp(BaseLook, FVector(ShotEnd * GoalLine, 0.0, PostHeight * 0.45), PostApproach * 0.45);
			}
			BaseLook.Z = FMath::Clamp(BaseLook.Z, FMath::Lerp(110.0, 70.0, NearOwnGoal), 920.0);

			const double SpanExpand = FMath::Clamp(
				FMath::Max((DepthSpan - 1200.0) / 3800.0, (LateralSpan - 900.0) / 2800.0), 0.0, 1.0);
			// On forward strikes, favour elevation rise & FOV over sudden backward X-axis retreat
			// so End-to-End never reverses backward while the player is running upfield.
			const double BehindExpandScale = FMath::Lerp(0.55, 0.22, static_cast<double>(SubLandingWeight));
			double Behind = FMath::Lerp(BaseBehind, MaxBehind, SpanExpand * BehindExpandScale);
			double Height = FMath::Lerp(BaseHeight, MaxHeight, SpanExpand * 0.85);

			const double MinCamXAlongAttack = -(GoalLine + static_cast<double>(T.EndToEndMaxBehindGoalCm));
			double CamXAlongAttack = FMath::Max(MinCamXAlongAttack, RearAlongAttack - Behind);
			double CamY = BaseLook.Y * static_cast<double>(T.EndToEndLateralFollowScale);

			FVector CandPos(AttackSign * CamXAlongAttack, CamY, Height);
			CandPos.Z = FMath::Clamp(
				ComputeCrossbarClearZ(FVector(SubPlayerPos.X, SubPlayerPos.Y, 0.0), CandPos, AttackSign, T),
				static_cast<double>(T.MinCameraHeightCm), MaxHeight);

			FRotator CandRot = (BaseLook - CandPos).Rotation();
			CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.EndToEndMinPitchDeg), static_cast<double>(T.EndToEndMaxPitchDeg));
			CandRot.Roll = 0.0;

			float ReqFov = ModeEndTightFov;
			bool bAllInFront = EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);

			const float EndPullTriggerFov = FMath::Min(FMath::Max(T.EndToEndTightFovDeg, ModeEndTightFov) + 4.f, MaxFov - 2.f);
			const double SpreadPullGate = FMath::SmoothStep(350.0, 1400.0, FMath::Max(DepthSpan, LateralSpan));
			if (!bAllInFront || (ReqFov > EndPullTriggerFov && SpreadPullGate > 0.001))
			{
				const double ExtraPull = !bAllInFront
					? 1.0
					: FMath::Clamp(static_cast<double>(ReqFov - EndPullTriggerFov) / 22.0, 0.0, 1.0) * SpreadPullGate;
				Behind = FMath::Lerp(Behind, MaxBehind, ExtraPull);
				Height = FMath::Lerp(Height, MaxHeight, ExtraPull);
				CamXAlongAttack = FMath::Max(MinCamXAlongAttack, RearAlongAttack - Behind);
				const FVector MidFit = FMath::Lerp((SubPlayerPos + SubBallPos) * 0.5, CenterBall, Prio);
				const double PullLookForwardX = FMath::Max(MidFit.X * AttackSign, RearAlongAttack + 600.0 * (1.0 - NearOwnGoal)) * AttackSign;
				const double PullLookZ = FMath::Clamp(MidFit.Z + 80.0 * (1.0 - NearOwnGoal), FMath::Lerp(130.0, 65.0, NearOwnGoal), 920.0);
				BaseLook = FMath::Lerp(BaseLook, FVector(PullLookForwardX, MidFit.Y, PullLookZ), ExtraPull * 0.55 * (1.0 - 0.65 * NearOwnGoal));
				CamY = BaseLook.Y * static_cast<double>(T.EndToEndLateralFollowScale);
				CandPos = FVector(AttackSign * CamXAlongAttack, CamY, Height);
				CandPos.Z = FMath::Clamp(
					ComputeCrossbarClearZ(FVector(SubPlayerPos.X, SubPlayerPos.Y, 0.0), CandPos, AttackSign, T),
					static_cast<double>(T.MinCameraHeightCm), MaxHeight);
				CandRot = (BaseLook - CandPos).Rotation();
				CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.EndToEndMinPitchDeg), static_cast<double>(T.EndToEndMaxPitchDeg));
				CandRot.Roll = 0.0;
				bAllInFront = EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);
			}

			float SolvedFov = FMath::Max(ModeEndTightFov, ReqFov);
			if (!bAllInFront || SolvedFov > MaxFov)
			{
				OutHitClampFallback = true;
				const double BallRear = FMath::Min(SubBallPos.X * AttackSign, BlendedLanding.X * AttackSign);
				const double BallCamX = FMath::Max(MinCamXAlongAttack, BallRear - FMath::Min(MaxBehind, BaseBehind * 1.4));
				const FVector BallCandPos(AttackSign * BallCamX, CenterBall.Y * static_cast<double>(T.EndToEndLateralFollowScale), FMath::Lerp(BaseHeight, MaxHeight, 0.55));
				const FVector BallLook(CenterBall.X, CenterBall.Y, FMath::Clamp(CenterBall.Z, 130.0, 920.0));
				CandPos = FMath::Lerp(CandPos, BallCandPos, Prio);
				BaseLook = FMath::Lerp(BaseLook, BallLook, Prio);
				CandRot = (BaseLook - CandPos).Rotation();
				CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.EndToEndMinPitchDeg), static_cast<double>(T.EndToEndMaxPitchDeg));
				CandRot.Roll = 0.0;
				EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, BallOnlyPts, ReqFov);
				SolvedFov = FMath::Clamp(FMath::Max(ModeEndTightFov, ReqFov), MinFov, MaxFov);
			}
			else
			{
				SolvedFov = FMath::Clamp(SolvedFov, MinFov, MaxFov);
			}

			OutDesiredCamPos = CandPos;
			OutDesiredLookTarget = BaseLook;
			OutDesiredFovDeg = SolvedFov;
		}
		else
		{
			// 1.4 Pro Angled (Default "northwest" angled view): keep diagonal angle & openness, >= 9% player height!
			const double PuckOutAngleBlend = (bIsPuckOutSetup || bPuckOutInFlight) ? 1.0 : 0.0;
			const double EffectiveYawOffsetDeg = FMath::Lerp(
				static_cast<double>(T.ProAngledYawOffsetDeg),
				static_cast<double>(T.ProAngledPuckOutYawOffsetDeg),
				PuckOutAngleBlend);
			const double YawOffsetRad = FMath::DegreesToRadians(EffectiveYawOffsetDeg);
			const FVector DiagDir2D(-AttackSign * FMath::Sin(YawOffsetRad), FMath::Cos(YawOffsetRad), 0.0);

			const double MaxDist = static_cast<double>(T.ProAngledMaxDistanceCm);
			const double BaseDist = FMath::Clamp(
				(static_cast<double>(T.ProAngledTightDistanceCm) * ZoomDistScale
					+ static_cast<double>(T.ProAngledSprintDistanceAddCm) * static_cast<double>(SprintBlend)
					+ static_cast<double>(T.ProAngledWideBiasDistanceAddCm) * static_cast<double>(WideFramingBlend)) * UltrawideScale,
				static_cast<double>(T.ProAngledTightDistanceCm) * static_cast<double>(T.CameraZoomDistanceScaleMin) * 0.75,
				MaxDist);
			const double MaxHeight = static_cast<double>(T.ProAngledMaxHeightCm);
			const double BaseHeight = FMath::Clamp(
				static_cast<double>(T.ProAngledTightHeightCm) * ZoomHeightScale,
				static_cast<double>(T.MinCameraHeightCm),
				MaxHeight);
			const float ModeProTightFov = FMath::Clamp(T.ProAngledTightFovDeg + ZoomFovOffsetDeg, MinFov, MaxFov - 6.f);

			// Center LookPt symmetrically between ActivePlayer and Ball on ground/loose play,
			// while preserving landing-zone & goal-post lead on airborne strikes and puck-outs!
			const FVector PairMid = FMath::Lerp((SubPlayerPos + SubBallPos) * 0.5, CenterBall, Prio);
			const double PairSpread = FVector::Dist(SubPlayerPos, SubBallPos);
			const double SymAlpha = FMath::SmoothStep(
				static_cast<double>(T.ProAngledSymSpreadStartCm),
				static_cast<double>(T.ProAngledSymSpreadFullCm),
				PairSpread)
				* (1.0 - 0.35 * static_cast<double>(SubLandingWeight))
				* (1.0 - Prio);
			const double CenterWeight = bIsPuckOutSetup ? 0.90 : FMath::Lerp(0.55, 0.92, Prio);
			FVector LookPt = FMath::Lerp(FMath::Lerp(EffectiveFocus, EffectiveCenter, CenterWeight), PairMid, SymAlpha);
			const double LoftMidZ = (SubBallPos.Z > SubPlayerPos.Z + 120.0)
				? (0.72 * SubBallPos.Z + 0.28 * SubPlayerPos.Z)
				: (0.50 * (SubPlayerPos.Z + SubBallPos.Z));
			const double HighBallMidZ = FMath::Lerp(LoftMidZ, CenterBall.Z, Prio);
			LookPt.Z = FMath::Clamp(FMath::Max(LookPt.Z, HighBallMidZ), static_cast<double>(T.LookTargetMinZCm), static_cast<double>(T.LookTargetMaxZCm));

			auto MakeProPos = [&](const FVector& FocusCenter, double DistCm, double HeightCm) -> FVector
			{
				FVector Pos(
					FMath::Clamp(FocusCenter.X + DiagDir2D.X * DistCm, -static_cast<double>(T.ProAngledMaxXCm), static_cast<double>(T.ProAngledMaxXCm)),
					FocusCenter.Y + DiagDir2D.Y * DistCm,
					HeightCm);
				const FVector RefGround(FocusCenter.X, FMath::Max(SubPlayerPos.Y, SubBallPos.Y), 0.0);
				Pos.Z = FMath::Clamp(ComputeNearTerraceClearZ(RefGround, Pos, T), static_cast<double>(T.MinCameraHeightCm), MaxHeight);
				return Pos;
			};

			FVector CandPos = MakeProPos(LookPt, BaseDist, BaseHeight);
			FRotator CandRot = (LookPt - CandPos).Rotation();
			CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.ProAngledMinPitchDeg), static_cast<double>(T.ProAngledMaxPitchDeg));
			CandRot.Roll = 0.0;

			float ReqFov = ModeProTightFov;
			bool bAllInFront = EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);

			const float ProPullTriggerFov = FMath::Clamp(T.ProAngledPullTriggerFovDeg + ZoomFovOffsetDeg * 0.5f, ModeProTightFov, MaxFov - 4.f);
			if (!bAllInFront || ReqFov > ProPullTriggerFov)
			{
				const double TanTrigger = FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(ProPullTriggerFov)));
				const double TanReq = FMath::Tan(FMath::DegreesToRadians(0.5 * FMath::Clamp(static_cast<double>(ReqFov), 10.0, 140.0)));
				const double Ratio = !bAllInFront ? 2.5 : FMath::Max(1.0, TanReq / FMath::Max(TanTrigger, 0.05));

				const double PullFactor = FMath::Pow(Ratio, 0.85);
				const double WideDist = FMath::Clamp(BaseDist * PullFactor, BaseDist, MaxDist);
				const double PullFrac = (MaxDist > BaseDist) ? (WideDist - BaseDist) / (MaxDist - BaseDist) : 0.0;
				const double WideHeight = FMath::Lerp(BaseHeight, MaxHeight, FMath::Clamp(PullFrac * 1.15, 0.0, 1.0));

				const FVector MidFit = FMath::Lerp((SubPlayerPos + SubBallPos) * 0.5, CenterBall, Prio);
				const double PullLookZ = FMath::Clamp(FMath::Max(LookPt.Z, MidFit.Z), static_cast<double>(T.LookTargetMinZCm), static_cast<double>(T.LookTargetMaxZCm));
				LookPt = FMath::Lerp(LookPt, FVector(MidFit.X, MidFit.Y, PullLookZ), FMath::Clamp(PullFrac, 0.0, 1.0));
				CandPos = MakeProPos(LookPt, WideDist, WideHeight);
				CandRot = (LookPt - CandPos).Rotation();
				CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.ProAngledMinPitchDeg), static_cast<double>(T.ProAngledMaxPitchDeg));
				CandRot.Roll = 0.0;
				bAllInFront = EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);
			}

			float SolvedFov = FMath::Max(ModeProTightFov, ReqFov);
			if (!bAllInFront || SolvedFov > MaxFov)
			{
				const FVector ClampPos = MakeProPos(LookPt, MaxDist, MaxHeight);
				FRotator ClampRot = (LookPt - ClampPos).Rotation();
				ClampRot.Pitch = FMath::Clamp(ClampRot.Pitch, static_cast<double>(T.ProAngledMinPitchDeg), static_cast<double>(T.ProAngledMaxPitchDeg));
				ClampRot.Roll = 0.0;
				bAllInFront = EvaluateFramingRequiredFov(ClampPos, ClampRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);
				if (bAllInFront && ReqFov <= MaxFov)
				{
					CandPos = ClampPos;
					SolvedFov = FMath::Clamp(FMath::Max(ModeProTightFov, ReqFov), MinFov, MaxFov);
				}
				else
				{
					OutHitClampFallback = true;
					const FVector BallLook(CenterBall.X, CenterBall.Y, FMath::Clamp(CenterBall.Z, 85.0, 950.0));
					const FVector BallPosCam = MakeProPos(BallLook, FMath::Min(MaxDist, BaseDist * 1.45), FMath::Lerp(BaseHeight, MaxHeight, 0.45));
					CandPos = FMath::Lerp(ClampPos, BallPosCam, Prio);
					LookPt = FMath::Lerp(LookPt, BallLook, Prio);
					CandRot = (LookPt - CandPos).Rotation();
					CandRot.Pitch = FMath::Clamp(CandRot.Pitch, static_cast<double>(T.ProAngledMinPitchDeg), static_cast<double>(T.ProAngledMaxPitchDeg));
					CandRot.Roll = 0.0;
					EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, BallOnlyPts, ReqFov);
					SolvedFov = FMath::Clamp(FMath::Max(ModeProTightFov, ReqFov), MinFov, MaxFov);
				}
			}
			else
			{
				SolvedFov = FMath::Clamp(SolvedFov, MinFov, MaxFov);
			}

			OutDesiredCamPos = CandPos;
			OutDesiredLookTarget = LookPt;
			OutDesiredFovDeg = SolvedFov;
		}
	};

	// 3. Hard-cut initialization (frame 0 or stoppage reset) vs sub-stepped smooth update (30 / 60 / 144 fps invariant!).
	const double PrevYawDeg = CurrentYawDeg;
	if (bHardCut)
	{
		SmoothedPlayerPos = CurrRawPlayerPos;
		SmoothedPlayerVel = FVector::ZeroVector;
		SmoothedBallPos = CurrRawBallPos;
		SmoothedBallVel = FVector::ZeroVector;
		SmoothedLandingPos = CurrRawLandingPos;
		EffectiveLandingWeight = TargetLandingWeight;
		FilteredPlayerVel = CurrRawPlayerVel;
		FilteredBallVel = CurrRawBallVel;
		SmoothedLookAheadDir = FVector(AttackSign, 0.0, 0.0);
		SmoothedLookAheadDirVel = FVector::ZeroVector;
		CurrentLookAheadVec = FVector::ZeroVector;
		CurrentLookAheadVel = FVector::ZeroVector;
		SprintGate.Reset(CurrRawPlayerVel.Size2D() > T.SprintEnterSpeedCmS);
		SprintBlend = SprintGate.bActive ? 1.f : 0.f;
		LookAheadGate.Reset(CurrRawPlayerVel.Size2D() > T.LookAheadEnterSpeedCmS);
		LookAheadEnableBlend = LookAheadGate.bActive ? 1.f : 0.f;
		const float InitSpread = static_cast<float>(FVector::Dist2D(CurrRawPlayerPos, CurrRawBallPos));
		WideFramingGate.Reset(InitSpread > T.WideFramingEnterSpreadCm);
		WideFramingBlend = WideFramingGate.bActive ? 1.f : 0.f;
		BallPriorityAlpha = bPuckOutInFlight ? 1.f : 0.f;
		ShotFlightTrackAlpha = 0.f;
		SmoothedZoomNorm = TargetZoomNorm;
		TargetSwitchBlendRemaining = 0.f;
		CurrentOcclusionOffset = FVector::ZeroVector;
		CurrentOcclusionVel = FVector::ZeroVector;

		const double Wp = static_cast<double>(T.ActivePlayerWeight);
		const double Wb = static_cast<double>(T.BallWeight);
		const double Wl = static_cast<double>(EffectiveLandingWeight);
		DeadZonedFocus = (SmoothedPlayerPos * Wp + SmoothedBallPos * Wb + SmoothedLandingPos * Wl) / FMath::Max(Wp + Wb + Wl, 0.01);

		FVector InitCamPos, InitLook;
		float InitFov = T.ProAngledTightFovDeg;
		bool bInitFallback = false;
		SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus, BallPriorityAlpha, SmoothedZoomNorm,
			InitCamPos, InitLook, InitFov, bInitFallback);
		if (bInitFallback)
		{
			BallPriorityAlpha = 1.f;
			SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus, 1.f, SmoothedZoomNorm,
				InitCamPos, InitLook, InitFov, bInitFallback);
		}
		const FVector InitOcc = ComputeWorldOcclusionOffset(InitLook, InitCamPos);
		CurrentOcclusionOffset = InitOcc;
		CurrentCamPos = InitCamPos + InitOcc;
		CurrentCamVel = FVector::ZeroVector;
		PreFilteredCamPos = CurrentCamPos;
		PreFilteredCamVel = FVector::ZeroVector;
		SmoothedLookTarget = InitLook;
		SmoothedLookTargetVel = FVector::ZeroVector;
		const FRotator InitRot = (SmoothedLookTarget - CurrentCamPos).Rotation();
		CurrentYawDeg = FMath::UnwindDegrees(static_cast<double>(InitRot.Yaw));
		CurrentYawVelDegS = 0.0;
		CurrentPitchDeg = static_cast<double>(InitRot.Pitch);
		CurrentPitchVelDegS = 0.0;
		CurrentFovDeg = FMath::Clamp(InitFov, T.GlobalMinFovDeg, T.GlobalMaxFovDeg);
		CurrentFovVel = 0.f;

		PrevRawPlayerPos = CurrRawPlayerPos;
		PrevRawPlayerVel = CurrRawPlayerVel;
		PrevRawBallPos = CurrRawBallPos;
		PrevRawBallVel = CurrRawBallVel;
		PrevRawLandingPos = CurrRawLandingPos;
		PrevTargetLandingWeight = TargetLandingWeight;
		bPrevBallAirborne = DirOut.bBallAirborne;
		FlightRemainingTrackedSec = DirOut.bBallAirborne ? DirOut.FlightRemainingSec : 0.f;
		bHasPrevRawInputs = true;
		bRigInitialized = true;
	}
	else
	{
		if (!bHasPrevRawInputs)
		{
			PrevRawPlayerPos = CurrRawPlayerPos;
			PrevRawPlayerVel = CurrRawPlayerVel;
			PrevRawBallPos = CurrRawBallPos;
			PrevRawBallVel = CurrRawBallVel;
			PrevRawLandingPos = CurrRawLandingPos;
			PrevTargetLandingWeight = TargetLandingWeight;
			bPrevBallAirborne = DirOut.bBallAirborne;
			FlightRemainingTrackedSec = DirOut.bBallAirborne ? DirOut.FlightRemainingSec : 0.f;
			bHasPrevRawInputs = true;
		}

		// Keep discrete events aligned at frame-end timestamp T (never applied retroactively over [T - Dt, T]!).
		// This guarantees 30, 60, and 144 fps react to strikes, catches, and player switches at the exact same simulation time.
		const bool bStrikeStateChangedThisFrame = (DirOut.bBallAirborne != bPrevBallAirborne);
		const bool bStrikeStartedThisFrame = (DirOut.bBallAirborne && !bPrevBallAirborne);
		const bool bBallDiscontinuousThisFrame = FVector::Dist(PrevRawBallPos, CurrRawBallPos) > static_cast<double>(T.BallDiscontinuousStepCm);
		if (bStrikeStateChangedThisFrame)
		{
			// Never ramp raw velocity across the frame preceding a strike/catch impulse (keeps 30/60/144 fps invariant!).
		}
		const FVector FrameEndPlayerPos = bPlayerSwitchedThisFrame ? PrevRawPlayerPos : CurrRawPlayerPos;
		const FVector FrameEndPlayerVel = (bPlayerSwitchedThisFrame || bStrikeStateChangedThisFrame) ? PrevRawPlayerVel : CurrRawPlayerVel;
		const FVector FrameEndBallPos = bBallDiscontinuousThisFrame ? PrevRawBallPos : CurrRawBallPos;
		const FVector FrameEndBallVel = (bBallDiscontinuousThisFrame || bStrikeStateChangedThisFrame) ? PrevRawBallVel : CurrRawBallVel;
		const FVector FrameEndLandingPos = bStrikeStateChangedThisFrame ? PrevRawLandingPos : CurrRawLandingPos;

		// Compute world-geometry occlusion offset once per frame; smooth pull-in/release inside the substep loop!
		const FVector TargetWorldOcc = ComputeWorldOcclusionOffset(SmoothedLookTarget, CurrentCamPos - CurrentOcclusionOffset);

		const double MaxSubDt = FMath::Max(static_cast<double>(T.MaxSubstepSec), 1e-4);
		const int32 Substeps = FMath::Max(1, FMath::CeilToInt(static_cast<double>(Dt) / MaxSubDt));
		const double SubDt = static_cast<double>(Dt) / static_cast<double>(Substeps);
		const float SubDtF = static_cast<float>(SubDt);

		const bool bLooseOrContested = (DirOut.Mode == EMatchCameraMode::Loose || DirOut.Mode == EMatchCameraMode::Contested);

		for (int32 Step = 0; Step < Substeps; ++Step)
		{
			// Midpoint sampling across [T - Dt, T] gives second-order (O(SubDt^2)) accuracy across 30 / 60 / 144 fps!
			const double AlphaStep = (static_cast<double>(Step) + 0.5) / static_cast<double>(Substeps);
			const FVector StepRawPlayerPos = FMath::Lerp(PrevRawPlayerPos, FrameEndPlayerPos, AlphaStep);
			const FVector StepRawPlayerVel = FMath::Lerp(PrevRawPlayerVel, FrameEndPlayerVel, AlphaStep);
			const FVector StepRawBallPos = FMath::Lerp(PrevRawBallPos, FrameEndBallPos, AlphaStep);
			const FVector StepRawBallVel = FMath::Lerp(PrevRawBallVel, FrameEndBallVel, AlphaStep);
			const FVector StepRawLandingPos = FMath::Lerp(PrevRawLandingPos, FrameEndLandingPos, AlphaStep);

			// 3A. Smooth visual root + 0.4-0.6 s target-switch spring (1.2.2 & 1.2.6)
			if (TargetSwitchBlendRemaining > 0.f)
			{
				TargetSwitchBlendRemaining = FMath::Max(0.f, TargetSwitchBlendRemaining - SubDtF);
			}
			if (ViewModeBlendRemaining > 0.f)
			{
				ViewModeBlendRemaining = FMath::Max(0.f, ViewModeBlendRemaining - SubDtF);
			}
			const double SwitchBlendAlpha = FMath::SmoothStep(0.0, 0.25, static_cast<double>(TargetSwitchBlendRemaining));
			const double PlayerPosHL = FMath::Lerp(
				static_cast<double>(T.VisualRootHalfLifeSec),
				static_cast<double>(T.TargetSwitchHalfLifeSec),
				SwitchBlendAlpha);
			const double SubStationary = bPuckOutInFlight
				? 1.0
				: (1.0 - FMath::SmoothStep(
					static_cast<double>(T.StationaryStrikerMinSpeedCmS),
					static_cast<double>(T.StationaryStrikerMaxSpeedCmS),
					FilteredPlayerVel.Size2D()));
			const double FastLooseBlend = FMath::SmoothStep(
				static_cast<double>(T.FastLooseBallMinSpeedCmS),
				static_cast<double>(T.FastLooseBallMaxSpeedCmS),
				FilteredBallVel.Size2D());
			const double AdaptiveBaseBallHL = bLooseOrContested
				? FMath::Lerp(static_cast<double>(T.LooseBallHalfLifeSec), static_cast<double>(T.FastLooseBallHalfLifeSec), FastLooseBlend)
				: static_cast<double>(T.ActiveBallHalfLifeSec);
			const double BallSmoothHL = FMath::Lerp(
				AdaptiveBaseBallHL,
				static_cast<double>(T.AirborneBallHalfLifeSec),
				static_cast<double>(BallPriorityAlpha) * SubStationary);
			UMatchCameraDirector::StepCriticallyDampedVector(SmoothedPlayerPos, SmoothedPlayerVel, StepRawPlayerPos, PlayerPosHL, SubDt);
			UMatchCameraDirector::StepCriticallyDampedVector(SmoothedBallPos, SmoothedBallVel, StepRawBallPos, BallSmoothHL, SubDt);

			// 3B. Landing weight ramp (0.8 -> 1.0 over last 1.5 s) evaluated continuously per substep (30/60/144 fps invariant!)
			float StepTargetLandingWeight = 0.f;
			if (bPrevBallAirborne)
			{
				FlightRemainingTrackedSec = FMath::Max(0.f, FlightRemainingTrackedSec - SubDtF);
				const float Ramp = 1.f - FMath::SmoothStep(0.f, T.LandingWeightRampRemainingSec, FlightRemainingTrackedSec);
				StepTargetLandingWeight = FMath::Lerp(T.LandingWeightFlightStart, T.LandingWeightFlightEnd, Ramp);
			}
			const float LandingHL = (StepTargetLandingWeight >= EffectiveLandingWeight)
				? T.LandingLeadEnterHalfLifeSec
				: T.LandingLeadExitHalfLifeSec;
			UMatchCameraDirector::StepExpDecayVector(SmoothedLandingPos, StepRawLandingPos, static_cast<double>(T.LandingLeadEnterHalfLifeSec), SubDt);
			UMatchCameraDirector::StepExpDecayFloat(EffectiveLandingWeight, StepTargetLandingWeight, LandingHL, SubDtF);

			// 3C. Filter raw player & ball velocities with 0.3 s half-life (1.2.4)
			UMatchCameraDirector::StepExpDecayVector(FilteredPlayerVel, StepRawPlayerVel, static_cast<double>(T.VelocityFilterHalfLifeSec), SubDt);
			UMatchCameraDirector::StepExpDecayVector(FilteredBallVel, StepRawBallVel, static_cast<double>(T.VelocityFilterHalfLifeSec), SubDt);

			// 3D. Hysteresis gates (>= 0.5 s min dwell) for sprint, look-ahead on/off, and wide framing (1.2.5)
			const float PlayerSpeed2D = static_cast<float>(FilteredPlayerVel.Size2D());
			const bool bSprintActive = SprintGate.Update(
				PlayerSpeed2D, T.SprintEnterSpeedCmS, T.SprintExitSpeedCmS, T.MinHysteresisDwellSec, SubDtF);
			UMatchCameraDirector::StepExpDecayFloat(SprintBlend, bSprintActive ? 1.f : 0.f, T.SprintBlendHalfLifeSec, SubDtF);

			const FVector CombinedVel2D(
				FMath::Lerp(FilteredPlayerVel.X, FilteredBallVel.X, bPrevBallAirborne ? 0.55 : 0.15),
				FMath::Lerp(FilteredPlayerVel.Y, FilteredBallVel.Y, bPrevBallAirborne ? 0.55 : 0.15),
				0.0);
			const float CombinedSpeed2D = static_cast<float>(CombinedVel2D.Size());
			const bool bLookAheadActive = LookAheadGate.Update(
				CombinedSpeed2D, T.LookAheadEnterSpeedCmS, T.LookAheadExitSpeedCmS, T.MinHysteresisDwellSec, SubDtF);
			UMatchCameraDirector::StepExpDecayFloat(LookAheadEnableBlend, bLookAheadActive ? 1.f : 0.f, T.LookAheadEnableHalfLifeSec, SubDtF);

			const float SpreadCm = static_cast<float>(FMath::Max(
				FVector::Dist2D(SmoothedPlayerPos, SmoothedBallPos),
				EffectiveLandingWeight > 0.1f ? FVector::Dist2D(SmoothedPlayerPos, SmoothedLandingPos) * EffectiveLandingWeight : 0.0));
			const bool bWideActive = WideFramingGate.Update(
				SpreadCm, T.WideFramingEnterSpreadCm, T.WideFramingExitSpreadCm, T.MinHysteresisDwellSec, SubDtF);
			UMatchCameraDirector::StepExpDecayFloat(WideFramingBlend, bWideActive ? 1.f : 0.f, T.WideFramingBlendHalfLifeSec, SubDtF);

			// Look-ahead vector from 0.3 s filtered velocity only (never raw velocity!)
			const FVector GoalDir(AttackSign, 0.0, 0.0);
			const double GoalBias = static_cast<double>(T.LookAheadGoalBias);
			const FVector DesiredLADir = CombinedSpeed2D > 40.f
				? (CombinedVel2D.GetSafeNormal() * (1.0 - GoalBias) + GoalDir * GoalBias).GetSafeNormal()
				: GoalDir;
			UMatchCameraDirector::StepCriticallyDampedVector(SmoothedLookAheadDir, SmoothedLookAheadDirVel, DesiredLADir,
				static_cast<double>(T.LookAheadDirectionHalfLifeSec), SubDt);
			if (!SmoothedLookAheadDir.IsNearlyZero())
			{
				SmoothedLookAheadDir.Normalize();
			}
			const double SprintScale = FMath::Lerp(1.0, static_cast<double>(T.SprintLookAheadScale), static_cast<double>(SprintBlend));
			const double WideAtten = 1.0 - 0.65 * static_cast<double>(WideFramingBlend);
			const double LookAheadMag = FMath::Clamp(
				static_cast<double>(CombinedSpeed2D) * static_cast<double>(T.LookAheadTimeSec)
					* SprintScale * WideAtten * static_cast<double>(LookAheadEnableBlend),
				0.0, static_cast<double>(T.LookAheadMaxCm));
			UMatchCameraDirector::StepCriticallyDampedVector(CurrentLookAheadVec, CurrentLookAheadVel,
				SmoothedLookAheadDir * LookAheadMag, static_cast<double>(T.VelocityFilterHalfLifeSec), SubDt);

			// 3E. Weighted focus center + 4% central dead zone (1.2.7)
			const double Wp = static_cast<double>(T.ActivePlayerWeight);
			const double Wb = static_cast<double>(T.BallWeight);
			const double Wl = static_cast<double>(EffectiveLandingWeight)
				* (1.0 + ((bPrevBallAirborne && DirOut.bIsLongStrike) ? static_cast<double>(T.LongStrikeLandingBias) : 0.0));
			const FVector RawFocus = (SmoothedPlayerPos * Wp + SmoothedBallPos * Wb + SmoothedLandingPos * Wl)
				/ FMath::Max(Wp + Wb + Wl, 0.01) + CurrentLookAheadVec;

			const FRotator CurrRot(CurrentPitchDeg, CurrentYawDeg, 0.0);
			FVector2D FocusUV(0.5, 0.5), BallUVSub(0.5, 0.5), PlayerUVSub(0.5, 0.5);
			const bool bFocusInFront = ProjectWorldToNormalizedScreen(RawFocus, CurrentCamPos, CurrRot, CurrentFovDeg, Aspect, FocusUV);
			const bool bBallInFrontSub = ProjectWorldToNormalizedScreen(StepRawBallPos, CurrentCamPos, CurrRot, CurrentFovDeg, Aspect, BallUVSub);
			const bool bPlayerInFrontSub = ProjectWorldToNormalizedScreen(StepRawPlayerPos, CurrentCamPos, CurrRot, CurrentFovDeg, Aspect, PlayerUVSub);

			double DeadZoneDrive = 1.0;
			double EdgeUrgencySub = 0.0;
			if (bFocusInFront && ViewModeBlendRemaining <= 0.f)
			{
				const double HalfDeadW = static_cast<double>(T.DeadZoneWidthFrac) * 0.5;
				const double HalfDeadH = static_cast<double>(T.DeadZoneHeightFrac) * 0.5;
				const double Feather = FMath::Max(0.01, static_cast<double>(T.DeadZoneFeatherFrac));
				const double OffX = FMath::Abs(FocusUV.X - 0.5);
				const double OffY = FMath::Abs(FocusUV.Y - 0.5);
				const double Excess = FMath::Max(
					FMath::Max(0.0, OffX - HalfDeadW) / Feather,
					FMath::Max(0.0, OffY - HalfDeadH) / Feather);
				DeadZoneDrive = FMath::SmoothStep(0.0, 1.0, Excess);

				// Smoothly blend out target-switch override instead of hard-stepping at TargetSwitchBlendRemaining == 0.
				const double SwitchDrive = FMath::SmoothStep(0.0, 0.20, static_cast<double>(TargetSwitchBlendRemaining));
				DeadZoneDrive = FMath::Max(DeadZoneDrive, SwitchDrive);

				const double OverrideMargin = static_cast<double>(T.DeadZoneOverrideEdgeMarginFrac);
				auto EdgeUrgency = [OverrideMargin](const FVector2D& UV, bool bInFront) -> double
				{
					if (!bInFront) { return 1.0; }
					const double MinEdge = FMath::Min(FMath::Min(UV.X, 1.0 - UV.X), FMath::Min(UV.Y, 1.0 - UV.Y));
					return 1.0 - FMath::SmoothStep(OverrideMargin * 0.55, OverrideMargin, MinEdge);
				};
				EdgeUrgencySub = FMath::Max(EdgeUrgency(BallUVSub, bBallInFrontSub), EdgeUrgency(PlayerUVSub, bPlayerInFrontSub));
				DeadZoneDrive = FMath::Max(DeadZoneDrive, EdgeUrgencySub);
			}
			// Attenuate stale turnover look-ahead smoothly if ball or player approaches the safe-frame edge.
			const FVector EdgeGuardedFocus = FMath::Lerp(
				RawFocus,
				(SmoothedPlayerPos * Wp + SmoothedBallPos * Wb + SmoothedLandingPos * Wl) / FMath::Max(Wp + Wb + Wl, 0.01),
				EdgeUrgencySub);
			const double FocusAlpha = UMatchCameraDirector::ExpDecayAlpha(static_cast<double>(T.DeadZoneFocusHalfLifeSec), SubDt) * DeadZoneDrive;
			DeadZonedFocus = FMath::Lerp(DeadZonedFocus, EdgeGuardedFocus, FocusAlpha);

			// 3F. Smooth user zoom depth blend + analytic framing solver (1.3 & 1.4) + live pose ball-priority check
			UMatchCameraDirector::StepExpDecayFloat(SmoothedZoomNorm, TargetZoomNorm, T.CameraZoomBlendHalfLifeSec, SubDtF);
			FVector DesiredCamPos, DesiredLookTarget;
			float DesiredFov = CurrentFovDeg;
			bool bHitFallback = false;
			SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus,
				BallPriorityAlpha, SmoothedZoomNorm, DesiredCamPos, DesiredLookTarget, DesiredFov, bHitFallback);

			// Continuous ball-priority ramp (zero binary threshold cliffs!):
			// activates smoothly when player + ball approach/exceed 55 deg from the live lens,
			// when the ball nears the safe-frame edge at max FOV (Phase 1.3),
			// or during a live shot / puck-out when the striker/keeper stays back while the ball flies downfield.
			float TargetBallPrio = 0.f;
			{
				const FVector MidPair = (SmoothedPlayerPos + SmoothedBallPos) * 0.5;
				const FRotator LiveMidRot = (MidPair - CurrentCamPos).Rotation();
				TArray<FFramingFitPoint, TInlineAllocator<2>> PairPts;
				PairPts.Add({SmoothedBallPos, static_cast<double>(T.BallFramingPaddingCm)});
				PairPts.Add({SmoothedPlayerPos, static_cast<double>(T.PlayerFramingHalfHeightCm)});
				float LivePairFov = 0.f;
				const bool bPairFront = EvaluateFramingRequiredFov(
					CurrentCamPos, LiveMidRot, Aspect, static_cast<double>(T.SafeFrameHardInnerFrac) - 0.02, PairPts, LivePairFov);
				if (!bPairFront)
				{
					TargetBallPrio = 1.f;
				}
				else
				{
					TargetBallPrio = static_cast<float>(FMath::SmoothStep(
						static_cast<double>(T.GlobalMaxFovDeg + T.LiveFovFallbackStartMarginDeg),
						static_cast<double>(T.GlobalMaxFovDeg + T.LiveFovFallbackFullMarginDeg),
						static_cast<double>(LivePairFov)));
				}

				// Proactive edge guard: if the tracked ball approaches the outer edge while FOV is pegged at max clamp,
				// smoothly hand priority to the ball (Phase 1.3) without triggering early when both still fit.
				const double AtMaxFovBlend = FMath::SmoothStep(
					static_cast<double>(T.GlobalMaxFovDeg) - 1.0,
					static_cast<double>(T.GlobalMaxFovDeg) - 0.1,
					static_cast<double>(CurrentFovDeg));
				FVector2D SmoothBallUV(0.5, 0.5);
				const bool bSmoothBallFront = ProjectWorldToNormalizedScreen(
					SmoothedBallPos, CurrentCamPos, CurrRot, CurrentFovDeg, Aspect, SmoothBallUV);
				if (!bSmoothBallFront)
				{
					TargetBallPrio = 1.f;
				}
				else if (AtMaxFovBlend > 0.01)
				{
					const double MinBallEdge = FMath::Min(
						FMath::Min(SmoothBallUV.X, 1.0 - SmoothBallUV.X),
						FMath::Min(SmoothBallUV.Y, 1.0 - SmoothBallUV.Y));
					const double EdgePrio = (1.0 - FMath::SmoothStep(0.055, static_cast<double>(T.LiveBallEdgePriorityMarginFrac), MinBallEdge))
						* AtMaxFovBlend;
					TargetBallPrio = FMath::Max(TargetBallPrio, static_cast<float>(EdgePrio));
				}
			}
			const double StationaryFactor = 1.0 - FMath::SmoothStep(
				static_cast<double>(T.StationaryStrikerMinSpeedCmS),
				static_cast<double>(T.StationaryStrikerMaxSpeedCmS),
				FilteredPlayerVel.Size2D());
			const bool bStationaryShotFlight = bIsLiveShot && bPrevBallAirborne;
			if (bPuckOutInFlight)
			{
				TargetBallPrio = 1.f;
			}
			else if (bStationaryShotFlight && StationaryFactor > 0.001)
			{
				const double FlightSpread = FVector::Dist2D(SmoothedPlayerPos, SmoothedBallPos);
				const float FlightPrio = static_cast<float>(FMath::SmoothStep(
					static_cast<double>(T.BallPriorityFlightStartSpreadCm),
					static_cast<double>(T.BallPriorityFlightFullSpreadCm),
					FlightSpread) * StationaryFactor);
				TargetBallPrio = FMath::Max(TargetBallPrio, FlightPrio);
			}
			const float PrioHL = (TargetBallPrio > BallPriorityAlpha) ? T.BallPriorityEnterHalfLifeSec : T.DirectorModeBlendSec;
			UMatchCameraDirector::StepExpDecayFloat(BallPriorityAlpha, TargetBallPrio, PrioHL, SubDtF);

			// 3G. Smooth collision/occlusion spring (1.2.8 — pull-in vs release half-lives, never a 1-frame pop)
			const bool bPullingIn = TargetWorldOcc.SizeSquared() > CurrentOcclusionOffset.SizeSquared();
			const double OccHL = bPullingIn
				? static_cast<double>(T.OcclusionPullInHalfLifeSec)
				: static_cast<double>(T.OcclusionReleaseHalfLifeSec);
			UMatchCameraDirector::StepCriticallyDampedVector(CurrentOcclusionOffset, CurrentOcclusionVel, TargetWorldOcc, OccHL, SubDt);
			const FVector FinalDesiredCamPos = DesiredCamPos + CurrentOcclusionOffset;

			// 3H. Smooth acceleration-bounded S-curve position & orientation springs (zero stiffness cliffs, <= 25 m/s)
			const float TargetShotTrack = bPuckOutInFlight
				? 1.f
				: (bStationaryShotFlight ? static_cast<float>(StationaryFactor) : 0.f);
			UMatchCameraDirector::StepExpDecayFloat(ShotFlightTrackAlpha, TargetShotTrack, T.FlightTrackRampHalfLifeSec, SubDtF);

			const float AimFastBlend = FMath::Max(ShotFlightTrackAlpha, static_cast<float>(BallPriorityAlpha * StationaryFactor));
			double ActivePosHL = FMath::Lerp(
				static_cast<double>(T.PositionHalfLifeSec),
				static_cast<double>(bPuckOutInFlight ? T.LongBallFlightPositionHalfLifeSec : T.ShotFlightPositionHalfLifeSec),
				static_cast<double>(ShotFlightTrackAlpha));
			if (ViewModeBlendRemaining > 0.f)
			{
				ActivePosHL = FMath::Min(ActivePosHL, static_cast<double>(T.ViewModeSwitchHalfLifeSec));
			}
			const double ActiveLookHL = FMath::Lerp(
				static_cast<double>(T.LookTargetHalfLifeSec),
				static_cast<double>(T.LongBallFlightAimHalfLifeSec),
				static_cast<double>(AimFastBlend));
			const double ActiveRotHL = FMath::Lerp(
				static_cast<double>(T.RotationHalfLifeSec),
				static_cast<double>(T.LongBallFlightAimHalfLifeSec),
				static_cast<double>(AimFastBlend));
			const double PreFilterFactor = FMath::Lerp(
				static_cast<double>(T.PreFilterHalfLifeScale),
				static_cast<double>(T.FlightPreFilterHalfLifeScale),
				static_cast<double>(ShotFlightTrackAlpha));

			// Filtered-velocity feedforward cancels steady-state spring ramp lag while running
			// so the camera tracks right alongside the player (rock-steady yaw & aligned controls)
			// while keeping spring accelerations gently bounded (< 0.5 cm RMS / < 2 cm max).
			const double EffPosHL = ActivePosHL * (1.0 + PreFilterFactor);
			const double SpringLagSec = (2.0 * EffPosHL) / static_cast<double>(UE_LN2);
			FVector TrackedPlayVel = FMath::Lerp(
				FilteredPlayerVel,
				FilteredBallVel,
				FMath::Lerp(0.20, 0.90, static_cast<double>(BallPriorityAlpha)));
			TrackedPlayVel.Z = 0.0;
			if (ViewMode == EHurlingCameraView::Broadcast)
			{
				// Broadcast stays strictly on its stand-side touchline rail (X-axis travel only).
				TrackedPlayVel.Y = 0.0;
			}
			const FVector FeedforwardOffset = (TrackedPlayVel * (SpringLagSec * static_cast<double>(T.VelocityFeedforwardGain)))
				.GetClampedToMaxSize(static_cast<double>(T.VelocityFeedforwardMaxCm));
			FVector FeedforwardCamPos = FinalDesiredCamPos + FeedforwardOffset;
			if (ViewMode == EHurlingCameraView::Broadcast)
			{
				FeedforwardCamPos.X = FMath::Clamp(FeedforwardCamPos.X, -static_cast<double>(T.BroadcastRailMaxXCm), static_cast<double>(T.BroadcastRailMaxXCm));
			}
			else if (ViewMode == EHurlingCameraView::ProAngled)
			{
				FeedforwardCamPos.X = FMath::Clamp(FeedforwardCamPos.X, -static_cast<double>(T.ProAngledMaxXCm), static_cast<double>(T.ProAngledMaxXCm));
			}
			else if (ViewMode == EHurlingCameraView::EndToEnd)
			{
				const double MinCamXAlongAttack = -(GoalLine + static_cast<double>(T.EndToEndMaxBehindGoalCm));
				if (FeedforwardCamPos.X * AttackSign < MinCamXAlongAttack)
				{
					FeedforwardCamPos.X = AttackSign * MinCamXAlongAttack;
				}
			}

			const double HeightHL = FMath::Max(ActivePosHL, static_cast<double>(T.HeightPullbackHalfLifeSec));
			const double AxisHL_X = (ViewMode == EHurlingCameraView::EndToEnd) ? FMath::Lerp(ActivePosHL, HeightHL, 0.48) : ActivePosHL;
			const double AxisHL_Y = HeightHL;
			const double AxisHL_Z = HeightHL;

			// Separate planar pitch tracking (snappy) from calm vertical elevation/stand pullback,
			// and bound braking/zero-crossing acceleration (TurnaroundAccelCmS2 <= 520 cm/s^2)
			// so direction changes glide smoothly through zero without single-frame velocity flips.
			auto StepAxisPreAndCam = [&](double& PreVal, double& PreVel, double& CamVal, double& CamVel, double TargetVal, double HL, bool bAllowPuckOutBoost)
			{
				float Pf = static_cast<float>(PreVal), Pfv = static_cast<float>(PreVel);
				UMatchCameraDirector::StepCriticallyDampedFloat(Pf, Pfv, static_cast<float>(TargetVal), static_cast<float>(HL * PreFilterFactor), SubDtF);
				PreVal = Pf; PreVel = Pfv;

				const double PrevVal = CamVal;
				const double PrevVel = CamVel;
				float Cv = static_cast<float>(CamVal), Cvv = static_cast<float>(CamVel);
				UMatchCameraDirector::StepCriticallyDampedFloat(Cv, Cvv, static_cast<float>(PreVal), static_cast<float>(HL), SubDtF);
				double NextVel = static_cast<double>(Cvv);
				const double RawDv = NextVel - PrevVel;
				const bool bIsPuckOutForward = (bAllowPuckOutBoost && RawDv * AttackSign > 0.0 && PrevVel * AttackSign >= 4.0);
				// Only apply the gentle turnaround cap near zero velocity (|v| < 180 cm/s) so velocity crossings
				// stay strictly <= 520 cm/s^2 (zero 60 fps flips) without causing 20 m braking overshoot from high speed.
				const double NearZeroBand = bIsPuckOutForward
					? 0.0
					: (1.0 - FMath::SmoothStep(45.0, 180.0, FMath::Abs(PrevVel)));
				const double NormalCap = bIsPuckOutForward
					? static_cast<double>(T.PuckOutForwardAccelCmS2)
					: static_cast<double>(T.MaxCameraAccelCmS2);
				const double AxisMaxAccel = FMath::Lerp(NormalCap, static_cast<double>(T.TurnaroundAccelCmS2), NearZeroBand);

				bool bClamped = false;
				const double MaxDv = AxisMaxAccel * SubDt;
				if (FMath::Abs(RawDv) > MaxDv)
				{
					NextVel = PrevVel + FMath::Sign(RawDv) * MaxDv;
					bClamped = true;
				}
				const double MaxSpd = static_cast<double>(T.MaxCameraSpeedCmS);
				if (FMath::Abs(NextVel) > MaxSpd)
				{
					NextVel = FMath::Clamp(NextVel, -MaxSpd, MaxSpd);
					bClamped = true;
				}
				CamVal = bClamped ? (PrevVal + 0.5 * (PrevVel + NextVel) * SubDt) : static_cast<double>(Cv);
				CamVel = NextVel;
			};

			StepAxisPreAndCam(PreFilteredCamPos.X, PreFilteredCamVel.X, CurrentCamPos.X, CurrentCamVel.X, FeedforwardCamPos.X, AxisHL_X, bPuckOutInFlight);
			StepAxisPreAndCam(PreFilteredCamPos.Y, PreFilteredCamVel.Y, CurrentCamPos.Y, CurrentCamVel.Y, FeedforwardCamPos.Y, AxisHL_Y, false);
			StepAxisPreAndCam(PreFilteredCamPos.Z, PreFilteredCamVel.Z, CurrentCamPos.Z, CurrentCamVel.Z, FeedforwardCamPos.Z, AxisHL_Z, false);
			if (CurrentCamVel.SizeSquared() > FMath::Square(static_cast<double>(T.MaxCameraSpeedCmS)))
			{
				CurrentCamVel = CurrentCamVel.GetClampedToMaxSize(static_cast<double>(T.MaxCameraSpeedCmS));
			}

			// Aim look-target tracks fast 30 m/s strikes without physical dolly accel clamping
			// (angular acceleration is bounded cleanly on Yaw/Pitch below).
			UMatchCameraDirector::StepBoundedSpringVector(
				SmoothedLookTarget, SmoothedLookTargetVel, DesiredLookTarget,
				ActiveLookHL,
				static_cast<double>(T.MaxCameraSpeedCmS) * 2.0,
				0.0,
				SubDt);

			const FRotator AimRot = (SmoothedLookTarget - CurrentCamPos).Rotation();
			double TargetYawDeg = FMath::UnwindDegrees(static_cast<double>(AimRot.Yaw));
			double MinPitch = static_cast<double>(T.ProAngledMinPitchDeg);
			double MaxPitch = static_cast<double>(T.ProAngledMaxPitchDeg);
			if (ViewMode == EHurlingCameraView::Broadcast)
			{
				MinPitch = static_cast<double>(T.BroadcastMinPitchDeg);
				MaxPitch = static_cast<double>(T.BroadcastMaxPitchDeg);
				// Keep Broadcast deterministically anchored near side-on (-90 deg) across midfield play,
				// only allowing wider pan when play nears the endlines beyond the rail clamp or requires ball-priority tracking.
				const double EndlinePanNeed = FMath::SmoothStep(
					static_cast<double>(T.BroadcastRailMaxXCm) - 1400.0,
					static_cast<double>(T.BroadcastRailMaxXCm),
					FMath::Abs(SmoothedLookTarget.X));
				const double FreePanAlpha = FMath::Clamp(FMath::Max(EndlinePanNeed, static_cast<double>(BallPriorityAlpha) * 0.75), 0.0, 1.0);
				const double DeltaFromSide = FMath::FindDeltaAngleDegrees(BroadcastYaw, TargetYawDeg);
				const double SideLockedYaw = FMath::UnwindDegrees(BroadcastYaw + FMath::Clamp(DeltaFromSide * 0.35, -8.0, 8.0));
				TargetYawDeg = FMath::UnwindDegrees(SideLockedYaw + FMath::FindDeltaAngleDegrees(SideLockedYaw, TargetYawDeg) * FreePanAlpha);
			}
			else if (ViewMode == EHurlingCameraView::EndToEnd)
			{
				MinPitch = static_cast<double>(T.EndToEndMinPitchDeg);
				MaxPitch = static_cast<double>(T.EndToEndMaxPitchDeg);
			}
			const double TargetPitchDeg = FMath::Clamp(static_cast<double>(AimRot.Pitch), MinPitch, MaxPitch);

			UMatchCameraDirector::StepBoundedSpringAngleDeg(
				CurrentYawDeg, CurrentYawVelDegS, TargetYawDeg,
				ActiveRotHL,
				static_cast<double>(T.MaxYawSpeedDegPerSec),
				static_cast<double>(T.MaxAngularAccelDegS2),
				SubDt);
			UMatchCameraDirector::StepBoundedSpringAngleDeg(
				CurrentPitchDeg, CurrentPitchVelDegS, TargetPitchDeg,
				ActiveRotHL,
				static_cast<double>(T.MaxPitchSpeedDegPerSec),
				static_cast<double>(T.MaxAngularAccelDegS2),
				SubDt);

			// Keep live ball (+ continuously weighted player + approaching shot uprights) inside safe frame via smooth FOV!
			{
				const FRotator LiveRot(CurrentPitchDeg, CurrentYawDeg, 0.0);
				TArray<FFramingFitPoint, TInlineAllocator<8>> LiveGuardPts;
				LiveGuardPts.Add({StepRawBallPos, static_cast<double>(T.BallFramingPaddingCm)});
				const double PrioSub = static_cast<double>(BallPriorityAlpha);
				const FVector GuardPlayerPos = FMath::Lerp(StepRawPlayerPos, StepRawBallPos, PrioSub);
				LiveGuardPts.Add({GuardPlayerPos + FVector(0.0, 0.0, static_cast<double>(T.PlayerFramingHalfHeightCm) * (1.0 - PrioSub)), 45.0 * (1.0 - PrioSub) + 5.0});
				LiveGuardPts.Add({GuardPlayerPos - FVector(0.0, 0.0, static_cast<double>(T.PlayerFramingHalfHeightCm) * (1.0 - PrioSub)), 45.0 * (1.0 - PrioSub) + 5.0});
				if (bIsLiveShot && !DirOut.bHoldGoalMouth)
				{
					const double ShotEndSub = !FMath::IsNearlyZero(DirOut.AttackEndSign) ? FMath::Sign(DirOut.AttackEndSign) : AttackSign;
					const double LivePostApproach = 1.0 - FMath::SmoothStep(
						static_cast<double>(T.ShotPostApproachFullDistCm),
						static_cast<double>(T.ShotPostApproachStartDistCm),
						FMath::Max(0.0, GoalLine - ShotEndSub * SmoothedBallPos.X));
					if (LivePostApproach > 0.01)
					{
						LiveGuardPts.Add({FMath::Lerp(SmoothedBallPos, FVector(ShotEndSub * GoalLine, -PostOffset, 0.0), LivePostApproach), 30.0});
						LiveGuardPts.Add({FMath::Lerp(SmoothedBallPos, FVector(ShotEndSub * GoalLine,  PostOffset, 0.0), LivePostApproach), 30.0});
						LiveGuardPts.Add({FMath::Lerp(SmoothedBallPos, FVector(ShotEndSub * GoalLine, -PostOffset, PostHeight), LivePostApproach), 30.0});
						LiveGuardPts.Add({FMath::Lerp(SmoothedBallPos, FVector(ShotEndSub * GoalLine,  PostOffset, PostHeight), LivePostApproach), 30.0});
					}
				}
				float LiveReqFov = DesiredFov;
				EvaluateFramingRequiredFov(CurrentCamPos, LiveRot, Aspect, static_cast<double>(T.SafeFrameHardInnerFrac) - 0.16, LiveGuardPts, LiveReqFov);
				DesiredFov = FMath::Clamp(FMath::Max(DesiredFov, LiveReqFov), T.GlobalMinFovDeg, T.GlobalMaxFovDeg);
			}

			const float FovHL = (DesiredFov >= CurrentFovDeg) ? T.FovZoomOutHalfLifeSec : T.FovZoomInHalfLifeSec;
			UMatchCameraDirector::StepBoundedSpringFloat(
				CurrentFovDeg, CurrentFovVel, DesiredFov,
				FovHL, T.MaxZoomOutRateDegPerSec, T.MaxZoomInRateDegPerSec, SubDtF);
			CurrentFovDeg = FMath::Clamp(CurrentFovDeg, T.GlobalMinFovDeg, T.GlobalMaxFovDeg);
		}

		// Latch discrete transitions AT timestamp T so next frame's [T, T + Dt] starts cleanly at T on all frame rates!
		if (bPlayerSwitchedThisFrame)
		{
			TargetSwitchBlendRemaining = T.TargetSwitchBlendSec;
		}
		if (bStrikeStartedThisFrame)
		{
			SmoothedLandingPos = CurrRawLandingPos;
			FlightRemainingTrackedSec = DirOut.FlightRemainingSec;
		}
		else if (!DirOut.bBallAirborne)
		{
			FlightRemainingTrackedSec = 0.f;
		}
		PrevRawPlayerPos = CurrRawPlayerPos;
		PrevRawPlayerVel = CurrRawPlayerVel;
		PrevRawBallPos = CurrRawBallPos;
		PrevRawBallVel = CurrRawBallVel;
		PrevRawLandingPos = CurrRawLandingPos;
		PrevTargetLandingWeight = TargetLandingWeight;
		bPrevBallAirborne = DirOut.bBallAirborne;
	}

	// 4. Write final POV (strictly zero roll, FOV in [28..55] deg) and keep player camera component FOV synchronized.
	OutPOV.Location = CurrentCamPos;
	OutPOV.Rotation = FRotator(static_cast<float>(CurrentPitchDeg), static_cast<float>(CurrentYawDeg), 0.f);
	OutPOV.FOV = FMath::Clamp(CurrentFovDeg, T.GlobalMinFovDeg, T.GlobalMaxFovDeg);
	if (ActivePlayer)
	{
		if (UCameraComponent* PlayerCam = ActivePlayer->FindComponentByClass<UCameraComponent>())
		{
			PlayerCam->SetFieldOfView(OutPOV.FOV);
		}
	}

	// 5. Evaluate safe-frame telemetry & off-screen active-player arrow direction.
	FVector2D BallUV(0.5, 0.5);
	const bool bBallInFront = ProjectWorldToNormalizedScreen(CurrRawBallPos, OutPOV.Location, OutPOV.Rotation, OutPOV.FOV, Aspect, BallUV);
	const bool bBallSafeBreak = !HurlCameraMetrics::IsInsideSafeFrame(BallUV, bBallInFront, static_cast<double>(T.SafeFrameHardInnerFrac));

	FVector2D PlayerUV(0.5, 0.5);
	const bool bPlayerInFront = ProjectWorldToNormalizedScreen(CurrRawPlayerPos, OutPOV.Location, OutPOV.Rotation, OutPOV.FOV, Aspect, PlayerUV);
	bActivePlayerOffScreen = !bPlayerInFront || PlayerUV.X < 0.02 || PlayerUV.X > 0.98 || PlayerUV.Y < 0.02 || PlayerUV.Y > 0.98;
	if (bActivePlayerOffScreen)
	{
		const FRotationMatrix RotMat(OutPOV.Rotation);
		const FVector Delta = CurrRawPlayerPos - OutPOV.Location;
		const double RightComp = FVector::DotProduct(Delta, RotMat.GetScaledAxis(EAxis::Y));
		const double UpComp = FVector::DotProduct(Delta, RotMat.GetScaledAxis(EAxis::Z));
		FVector2D ScreenDir(RightComp, -UpComp);
		if (!ScreenDir.Normalize())
		{
			ScreenDir = FVector2D(1.0, 0.0);
		}
		ActivePlayerOffScreenDir = ScreenDir;
	}

	const float YawSpeedDegS = (!bHardCut && Dt > KINDA_SMALL_NUMBER)
		? static_cast<float>(FMath::Abs(FMath::FindDeltaAngleDegrees(PrevYawDeg, CurrentYawDeg)) / static_cast<double>(Dt))
		: 0.f;
	PeakYawSpeedDegS = FMath::Max(PeakYawSpeedDegS, YawSpeedDegS);

	if (bBallSafeBreak && !bHardCut)
	{
		++SafeFrameBreakCount;
	}

	if (Director)
	{
		Director->LastSmoothedFocus = SmoothedLookTarget;
		Director->LastCameraLocation = OutPOV.Location;
		Director->LastCameraRotation = OutPOV.Rotation;
		Director->LastCameraFovDeg = OutPOV.FOV;
		Director->LastYawSpeedDegS = YawSpeedDegS;
		Director->LastBallScreenUV = BallUV;
		Director->bLastBallOnScreen = bBallInFront;
		ProjectWorldToNormalizedScreen(SmoothedLookTarget, OutPOV.Location, OutPOV.Rotation, OutPOV.FOV, Aspect, Director->LastFocusScreenUV);
		if (bBallSafeBreak && !bHardCut)
		{
			++Director->TotalSafeFrameBreaks;
		}
		Director->DrawWorldDebug(SmoothedLookTarget);
		Director->RecordTelemetryFrame(W ? W->GetTimeSeconds() : 0.0, OutPOV.Location, OutPOV.Rotation, OutPOV.FOV, YawSpeedDegS, bBallSafeBreak && !bHardCut);
	}
}
