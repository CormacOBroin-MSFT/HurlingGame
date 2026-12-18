#include "HurlPlayerCameraManager.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "CineCameraActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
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
#include "MatchCameraDirector.h"
#include "MatchCameraSettings.h"
#include "SliotarStateComponent.h"

AHurlPlayerCameraManager::AHurlPlayerCameraManager()
{
	bAlwaysApplyModifiers = false;
}

const AHurlingPlayer* AHurlPlayerCameraManager::GetCameraHurler() const
{
	const auto* PracticePC = Cast<AHurlingPracticeController>(PCOwner);
	return PracticePC ? PracticePC->GetCameraHurler() : nullptr;
}

void AHurlPlayerCameraManager::UpdateCamera(float DeltaTime)
{
	bRigCut = false;
	Super::UpdateCamera(DeltaTime);
	if (auto* Sim = GetWorld()->GetSubsystem<UHurlPlaytestSim>())
	{
		Sim->CaptureCamera(*this, GetCameraHurler(), DeltaTime);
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
	bUpfieldInitialized = false;
	ViewModeBlendTimer = 0.f;
	LastTrackedBallPos = FVector::ZeroVector;
	SmoothedFocus = FVector::ZeroVector;
	SmoothedFocusVel = FVector::ZeroVector;
	CurrentRailXVel = CurrentRailYVel = CurrentRailZVel = 0.0;
	CurrentYawVelDegS = CurrentPitchVelDegS = 0.0;
	CurrentFovVel = 0.f;
	LastUpfieldAnchor = FVector::ZeroVector;
	UpfieldCamVel = UpfieldLookVel = FVector::ZeroVector;
	UpfieldFovVel = 0.f;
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
	EvaluateBroadcastRailRig(DeltaTime, OutPOV);
}

void AHurlPlayerCameraManager::UpdateViewTarget(FTViewTarget& OutVT, float DeltaTime)
{
	// Let external camera actors (Replays, Capture review cameras, Dead-ball ACineCameraActors) run natively!
	if (OutVT.Target && (OutVT.Target->IsA<ACameraActor>() || OutVT.Target->IsA<ACineCameraActor>()))
	{
		Super::UpdateViewTarget(OutVT, DeltaTime);
		return;
	}
	if (UWorld* W = GetWorld())
	{
		if (const auto* Replay = W->GetSubsystem<UHurlingReplaySubsystem>(); Replay && Replay->IsPlayingReplay())
		{
			Super::UpdateViewTarget(OutVT, DeltaTime);
			return;
		}
	}

	// Only take over when viewing a gameplay hurler (the match camera uses NO USpringArmComponent).
	AHurlingPlayer* TargetHurler = Cast<AHurlingPlayer>(OutVT.Target);
	if (!TargetHurler)
	{
		Super::UpdateViewTarget(OutVT, DeltaTime);
		return;
	}

	const AHurlingPracticeController* PracticePC = Cast<AHurlingPracticeController>(PCOwner);
	const EHurlingCameraView ViewMode = PracticePC ? PracticePC->GetCameraView() : EHurlingCameraView::Broadcast;

	if (ViewMode == EHurlingCameraView::Upfield)
	{
		EvaluateUpfieldRig(DeltaTime, OutVT.POV);
	}
	else
	{
		EvaluateBroadcastRailRig(DeltaTime, OutVT.POV);
	}

	// Apply ACES Filmic broadcast optics & keep player's legacy lens FOV synced for tests querying UCameraComponent::FieldOfView.
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	OutVT.POV.PostProcessBlendWeight = 1.f;
	HurlingCameraOptics::ApplyBroadcastPostProcess(OutVT.POV.PostProcessSettings, Look, false, 0.f);
	if (UCameraComponent* PlayerLens = TargetHurler->FindComponentByClass<UCameraComponent>())
	{
		PlayerLens->SetFieldOfView(OutVT.POV.FOV);
	}
}

void AHurlPlayerCameraManager::EvaluateBroadcastRailRig(float DeltaTime, FMinimalViewInfo& OutPOV)
{
	using namespace HurlingPractice;

	UWorld* W = GetWorld();
	UMatchCameraDirector* Director = W ? W->GetSubsystem<UMatchCameraDirector>() : nullptr;
	const UMatchCameraSettings& S = UMatchCameraSettings::GetDefault();
	const AHurlingPracticeController* PracticePC = Cast<AHurlingPracticeController>(PCOwner);
	const EHurlingCameraView ViewMode = PracticePC ? PracticePC->GetCameraView() : EHurlingCameraView::Broadcast;

	const float Dt = FMath::Clamp(DeltaTime, 0.f, 0.1f);
	const float Aspect = ResolveViewportAspectRatio();

	// 1. Evaluate Layer 3 (Director) to get mode, raw focus point, target FOV, fit points & half-lives.
	FMatchCameraDirectorOutput DirOut;
	if (Director)
	{
		DirOut = Director->Evaluate(Dt);
	}
	else
	{
		const AHurlingPlayer* Player = GetCameraHurler();
		const FVector Fallback = Player ? Player->GetActorLocation() : FVector::ZeroVector;
		DirOut.RawFocusPoint = Fallback;
		DirOut.InputBallPos = Fallback;
		DirOut.FitPoints.Add(Fallback);
	}

	const USliotarStateComponent* BallStatePre = Director ? Director->GetBoundStateComponent() : nullptr;
	const FVector TrueBallPosPre = BallStatePre ? BallStatePre->GetInterpolatedPosition() : DirOut.InputBallPos;
	const bool bTeleportJump = bRigInitialized && FVector::Dist2D(TrueBallPosPre, LastTrackedBallPos) > 1200.0;
	LastTrackedBallPos = TrueBallPosPre;

	const bool bHardCut = !bRigInitialized || DirOut.bRequestHardCut || bTeleportJump;
	bRigCut |= bHardCut;
	if (!bRigInitialized || LastViewMode != static_cast<uint8>(ViewMode))
	{
		LastViewMode = static_cast<uint8>(ViewMode);
		ViewModeBlendTimer = 0.85f;
	}
	else if (ViewModeBlendTimer > 0.f)
	{
		ViewModeBlendTimer = FMath::Max(0.f, ViewModeBlendTimer - Dt);
	}
	// When Possession starts in Broadcast, snap FOV smoothly inside [40..45.5] deg without lagging at an old Shot/Tactical FOV.

	// 2. Virtual Sideline Rail Geometry (stand side, sliding parallel to touchline; NEVER orbits or rolls).
	// D-Pad L/R selects Broadcast (default 5-layer rail), Tactical (high/wide ~21 m gantry), or ShotFollow (angled upfield).
	double DesiredHeightCm = static_cast<double>(S.BroadcastHeightCm);
	double DesiredSetbackCm = static_cast<double>(S.RailDistanceBehindSidelineCm);
	float ModeFovOffset = 0.f;
	double ExtraYawDeg = 0.0;
	double ExtraPitchDeg = 0.0;

	if (ViewMode == EHurlingCameraView::Tactical)
	{
		DesiredHeightCm += 1350.0;
		DesiredSetbackCm += 850.0;
		ModeFovOffset = 10.0f;
		ExtraPitchDeg = -14.5;
	}
	else if (ViewMode == EHurlingCameraView::ShotFollow)
	{
		DesiredHeightCm = FMath::Max(1100.0, DesiredHeightCm - 180.0);
		DesiredSetbackCm = FMath::Max(1950.0, DesiredSetbackCm - 320.0);
		ModeFovOffset = -2.0f;
		ExtraYawDeg = 26.0 * DirOut.AttackEndSign;
	}

	// 21:9 ultrawide compensation: keep players crisp without showing extra empty sideline grass.
	if (Aspect > 1.90f)
	{
		const double UltraScale = FMath::Clamp(1.778 / static_cast<double>(Aspect), 0.78, 1.0);
		DesiredSetbackCm *= UltraScale;
	}

	// Keep the focus & rail clear of the near terrace canopy (Y=5700..6480, Z=585..675) when play hugs the near touchline.
	const AHurlingPlayer* CameraHurler = GetCameraHurler();
	const double AnchorY = DirOut.Mode == EMatchCameraMode::Possession && CameraHurler
		? CameraHurler->GetActorLocation().Y
		: DirOut.RawFocusPoint.Y;
	const double ClampedFocusY = FMath::Clamp(AnchorY, -Touchline, Touchline - 120.0);
	const double DesiredRailY = ClampedFocusY + DesiredSetbackCm;
	const double NearStandAlpha = FMath::SmoothStep(StandFrontY - 800.0, StandFrontY + 400.0, DesiredRailY);
	const double CanopyClearZ = FMath::Lerp(DesiredHeightCm, FMath::Max(DesiredHeightCm, 1750.0), NearStandAlpha);

	const double ShotFollowOffsetX = (ViewMode == EHurlingCameraView::ShotFollow) ? (-1450.0 * DirOut.AttackEndSign) : 0.0;
	const double DesiredRailX = FMath::Clamp(DirOut.RawFocusPoint.X + ShotFollowOffsetX, -static_cast<double>(S.RailMaxXCm), static_cast<double>(S.RailMaxXCm));
	const double DesiredRailZ = CanopyClearZ;

	// 3. Layer 5 Smoother: advance rail position & smoothed focus via critically damped springs (zero constant-alpha Lerp).
	if (bHardCut)
	{
		SmoothedFocus = DirOut.RawFocusPoint;
		SmoothedFocusVel = FVector::ZeroVector;
		CurrentRailX = DesiredRailX;
		CurrentRailXVel = 0.0;
		CurrentRailY = DesiredRailY;
		CurrentRailYVel = 0.0;
		CurrentRailZ = DesiredRailZ;
		CurrentRailZVel = 0.0;
	}
	else
	{
		UMatchCameraDirector::StepCriticallyDampedVector(SmoothedFocus, SmoothedFocusVel, DirOut.RawFocusPoint,
			static_cast<double>(DirOut.PanTiltHalfLifeSec), static_cast<double>(Dt));

		const bool bSwitchingView = ViewModeBlendTimer > 0.f;
		const double RailHLX = bSwitchingView ? 0.16 : static_cast<double>(DirOut.RailHalfLifeSec);
		const double RailHLYZ = bSwitchingView ? 0.16 : FMath::Min(RailHLX, 0.12);
		float RX = static_cast<float>(CurrentRailX), RXv = static_cast<float>(CurrentRailXVel);
		UMatchCameraDirector::StepCriticallyDampedFloat(RX, RXv, static_cast<float>(DesiredRailX), static_cast<float>(RailHLX), Dt);
		CurrentRailX = RX; CurrentRailXVel = RXv;
		FVector RailYZ(0.0, CurrentRailY, CurrentRailZ);
		FVector RailYZVel(0.0, CurrentRailYVel, CurrentRailZVel);
		UMatchCameraDirector::StepCriticallyDampedVector(RailYZ, RailYZVel, FVector(0.0, DesiredRailY, DesiredRailZ), RailHLYZ, static_cast<double>(Dt));
		CurrentRailY = RailYZ.Y; CurrentRailYVel = RailYZVel.Y;
		CurrentRailZ = RailYZ.Z; CurrentRailZVel = RailYZVel.Z;
	}

	const FVector CamLoc(CurrentRailX, CurrentRailY, CurrentRailZ);

	// 4. Layer 4 Framer: Dead Zone (30% x 25%), Soft Zone (70% x 60%), and Fit-Points FOV target.
	// Compute raw look rotation toward focus (with upper-third bias during high aerial contests, and full-upright framing on shots).
	FVector AimTarget = DirOut.RawFocusPoint;
	if (DirOut.bKeepBallUpperThird)
	{
		AimTarget.Z = FMath::Max(AimTarget.Z - 140.0, 90.0);
	}
	else if (DirOut.Mode == EMatchCameraMode::Shot && !DirOut.bHoldGoalMouth)
	{
		// Blend vertically toward the midpoint of the 13 m uprights so both full uprights & the ball fit cleanly!
		const FVector PostMid(DirOut.AttackEndSign * GoalLine, 0.0, PostHeight * 0.48);
		AimTarget = FMath::Lerp(AimTarget, PostMid, 0.45);
	}

	const FRotator RawLookRot = (AimTarget - CamLoc).Rotation();
	double TargetYawDeg = FMath::UnwindDegrees(static_cast<double>(RawLookRot.Yaw));
	if (ViewMode == EHurlingCameraView::Broadcast || ViewMode == EHurlingCameraView::Tactical)
	{
		// Keep Broadcast / Tactical anchored cleanly side-on during Possession while allowing full pan during Flight/Shot!
		if (DirOut.Mode == EMatchCameraMode::Possession)
		{
			const double MaxPossessionPan = 2.2;
			const double DeltaFromSide = FMath::FindDeltaAngleDegrees(BroadcastYaw, TargetYawDeg);
			TargetYawDeg = FMath::UnwindDegrees(BroadcastYaw + FMath::Clamp(DeltaFromSide * 0.15, -MaxPossessionPan, MaxPossessionPan));
		}
	}
	else if (ViewMode == EHurlingCameraView::ShotFollow)
	{
		// Natural upfield angle from the offset rail position directly toward the focus/posts.
		TargetYawDeg = FMath::UnwindDegrees(static_cast<double>(RawLookRot.Yaw));
	}
	const double MaxAllowedPitch = (DirOut.Mode == EMatchCameraMode::Shot) ? 6.0 : -8.0;
	double TargetPitchDeg = FMath::Clamp(static_cast<double>(RawLookRot.Pitch) + ExtraPitchDeg, -56.0, MaxAllowedPitch);

	// Apply screen-space Dead Zone & Soft Zone when not hard-cutting, not switching views, and not framing a live Shot!
	float ZoneDriveX = 1.f;
	float ZoneDriveY = 1.f;
	FVector2D FocusUV(0.5, 0.5);
	if (!bHardCut && ViewModeBlendTimer <= 0.f && DirOut.Mode != EMatchCameraMode::Shot)
	{
		if (ProjectWorldToNormalizedScreen(AimTarget, CamLoc, FRotator(CurrentPitchDeg, CurrentYawDeg, 0.0), CurrentFovDeg, Aspect, FocusUV))
		{
			const float HalfDeadX = S.DeadZoneWidthFrac * 0.5f;
			const float HalfDeadY = S.DeadZoneHeightFrac * 0.5f;
			const float HalfSoftX = FMath::Max(HalfDeadX + 0.05f, S.SoftZoneWidthFrac * 0.5f);
			const float HalfSoftY = FMath::Max(HalfDeadY + 0.05f, S.SoftZoneHeightFrac * 0.5f);

			const float OffX = FMath::Abs(static_cast<float>(FocusUV.X) - 0.5f);
			const float OffY = FMath::Abs(static_cast<float>(FocusUV.Y) - 0.5f);

			if (OffX <= HalfDeadX)
			{
				ZoneDriveX = 0.f;
			}
			else if (OffX < HalfSoftX)
			{
				ZoneDriveX = FMath::SmoothStep(HalfDeadX, HalfSoftX, OffX);
			}

			if (OffY <= HalfDeadY)
			{
				ZoneDriveY = 0.f;
			}
			else if (OffY < HalfSoftY)
			{
				ZoneDriveY = FMath::SmoothStep(HalfDeadY, HalfSoftY, OffY);
			}
		}
	}

	// Blend desired rotation by soft-zone drive (inside dead zone -> holds current yaw/pitch steady).
	const double FramedYawTarget = FMath::UnwindDegrees(
		CurrentYawDeg + FMath::FindDeltaAngleDegrees(CurrentYawDeg, TargetYawDeg) * static_cast<double>(ZoneDriveX));
	const double FramedPitchTarget = FMath::Lerp(CurrentPitchDeg, TargetPitchDeg, static_cast<double>(ZoneDriveY));

	// Compute desired FOV widened smoothly to fit all Director FitPoints (ball + landing zone or ball + posts).
	const float ViewMaxFov = (ViewMode == EHurlingCameraView::Tactical)
		? FMath::Max(S.MaxFovDeg, 62.f)
		: ((DirOut.Mode == EMatchCameraMode::Shot) ? S.SafeFrameEmergencyMaxFovDeg : FMath::Max(DirOut.MaxFovDeg, S.MaxFovDeg));
	float DesiredFov = FMath::Clamp(DirOut.TargetFovDeg + ModeFovOffset, S.MinFovDeg, ViewMaxFov);
	const FRotator ProposedRot(TargetPitchDeg, TargetYawDeg, 0.0);
	const FRotationMatrix ProposedMat(ProposedRot);
	const FVector PropFwd = ProposedMat.GetScaledAxis(EAxis::X);
	const FVector PropRight = ProposedMat.GetScaledAxis(EAxis::Y);
	const FVector PropUp = ProposedMat.GetScaledAxis(EAxis::Z);
	const double SafeHalfSpan = FMath::Clamp(0.5 - static_cast<double>(S.SafeFrameMarginFrac), 0.25, 0.46);

	for (const FVector& Pt : DirOut.FitPoints)
	{
		const FVector Delta = Pt - CamLoc;
		const double Depth = FVector::DotProduct(Delta, PropFwd);
		if (Depth <= 100.0)
		{
			continue;
		}
		const double ReqTanH = FMath::Abs(FVector::DotProduct(Delta, PropRight)) / (Depth * SafeHalfSpan * 2.0);
		const double ReqTanV = (FMath::Abs(FVector::DotProduct(Delta, PropUp)) * static_cast<double>(Aspect)) / (Depth * SafeHalfSpan * 2.0);
		const double ReqFovH = FMath::RadiansToDegrees(2.0 * FMath::Atan(FMath::Max(ReqTanH, ReqTanV)));
		DesiredFov = FMath::Max(DesiredFov, static_cast<float>(ReqFovH));
	}
	DesiredFov = FMath::Clamp(DesiredFov, DirOut.MinFovDeg, ViewMaxFov);

	// 5. Layer 5 Smoother: advance Yaw, Pitch, FOV springs & enforce MaxYawSpeedDegPerSec (~90 deg/s).
	const double PrevYawDeg = CurrentYawDeg;
	if (bHardCut)
	{
		CurrentYawDeg = TargetYawDeg;
		CurrentYawVelDegS = 0.0;
		CurrentPitchDeg = TargetPitchDeg;
		CurrentPitchVelDegS = 0.0;
		CurrentFovDeg = DesiredFov;
		CurrentFovVel = 0.f;
		bRigInitialized = true;
	}
	else
	{
		const bool bSwitchingView = ViewModeBlendTimer > 0.f;
		const double PanHL = bSwitchingView ? 0.14 : static_cast<double>(DirOut.PanTiltHalfLifeSec);
		const float FovHL = bSwitchingView ? 0.18f : DirOut.FovHalfLifeSec;
		UMatchCameraDirector::StepCriticallyDampedAngleDeg(CurrentYawDeg, CurrentYawVelDegS, FramedYawTarget, PanHL, static_cast<double>(Dt));
		UMatchCameraDirector::StepCriticallyDampedAngleDeg(CurrentPitchDeg, CurrentPitchVelDegS, FramedPitchTarget, PanHL, static_cast<double>(Dt));
		UMatchCameraDirector::StepCriticallyDampedFloat(CurrentFovDeg, CurrentFovVel, DesiredFov, FovHL, Dt);

		// Safety cap on yaw speed (spec: ~90 deg/s).
		if (Dt > KINDA_SMALL_NUMBER)
		{
			const double MaxYawDelta = static_cast<double>(S.MaxYawSpeedDegPerSec) * static_cast<double>(Dt);
			const double RawYawDelta = FMath::FindDeltaAngleDegrees(PrevYawDeg, CurrentYawDeg);
			if (FMath::Abs(RawYawDelta) > MaxYawDelta)
			{
				CurrentYawDeg = FMath::UnwindDegrees(PrevYawDeg + FMath::Sign(RawYawDelta) * MaxYawDelta);
				CurrentYawVelDegS = FMath::Clamp(CurrentYawVelDegS, -static_cast<double>(S.MaxYawSpeedDegPerSec), static_cast<double>(S.MaxYawSpeedDegPerSec));
			}
		}
	}

	// 6. Layer 4 Hard Safe-Frame Limit (exact camera-local post-spring clamp — ball NEVER leaves the safe frame!).
	const USliotarStateComponent* BallState = Director ? Director->GetBoundStateComponent() : nullptr;
	const FVector TrueBallPos = BallState ? BallState->GetInterpolatedPosition() : DirOut.InputBallPos;
	const double Margin = static_cast<double>(S.SafeFrameMarginFrac);

	FVector2D BallUV(0.5, 0.5);
	bool bBallInFront = ProjectWorldToNormalizedScreen(TrueBallPos, CamLoc, FRotator(CurrentPitchDeg, CurrentYawDeg, 0.0), CurrentFovDeg, Aspect, BallUV);

	for (int32 Iter = 0; Iter < 3; ++Iter)
	{
		const bool bOut = !bBallInFront || BallUV.X < Margin || BallUV.X > (1.0 - Margin) || BallUV.Y < Margin || BallUV.Y > (1.0 - Margin);
		if (!bOut)
		{
			break;
		}
		const FRotator CurrRot(CurrentPitchDeg, CurrentYawDeg, 0.0);
		const FRotationMatrix RotMat(CurrRot);
		const FVector Delta = TrueBallPos - CamLoc;
		const double Depth = FVector::DotProduct(Delta, RotMat.GetScaledAxis(EAxis::X));
		const double LocalRight = FVector::DotProduct(Delta, RotMat.GetScaledAxis(EAxis::Y));
		const double LocalUp = FVector::DotProduct(Delta, RotMat.GetScaledAxis(EAxis::Z));

		if (Depth <= 25.0)
		{
			const FRotator Direct = Delta.Rotation();
			CurrentYawDeg = Direct.Yaw;
			CurrentPitchDeg = FMath::Clamp(static_cast<double>(Direct.Pitch), -64.0, -4.0);
		}
		else
		{
			const double SafeFrac = FMath::Max(0.15, 1.0 - 2.0 * Margin - 0.015);
			const double TanH = FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(CurrentFovDeg)));
			const double TanV = TanH / FMath::Max(static_cast<double>(Aspect), 0.5);

			const double AngH = FMath::RadiansToDegrees(FMath::Atan2(LocalRight, Depth));
			const double MaxSafeH = FMath::RadiansToDegrees(FMath::Atan(TanH * SafeFrac));
			if (FMath::Abs(AngH) > MaxSafeH)
			{
				const double Excess = FMath::Abs(AngH) - MaxSafeH;
				const float ExpandedFov = FMath::Clamp(CurrentFovDeg + static_cast<float>(Excess * 1.15), CurrentFovDeg, S.SafeFrameEmergencyMaxFovDeg);
				CurrentFovDeg = ExpandedFov;
				const double NewMaxSafeH = FMath::RadiansToDegrees(FMath::Atan(FMath::Tan(FMath::DegreesToRadians(0.5 * ExpandedFov)) * SafeFrac));
				if (FMath::Abs(AngH) > NewMaxSafeH)
				{
					CurrentYawDeg = FMath::UnwindDegrees(CurrentYawDeg + FMath::Sign(AngH) * (FMath::Abs(AngH) - NewMaxSafeH));
				}
			}

			const double UpdatedTanV = FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(CurrentFovDeg))) / FMath::Max(static_cast<double>(Aspect), 0.5);
			const double AngV = FMath::RadiansToDegrees(FMath::Atan2(LocalUp, Depth));
			const double MaxSafeV = FMath::RadiansToDegrees(FMath::Atan(UpdatedTanV * SafeFrac));
			if (FMath::Abs(AngV) > MaxSafeV)
			{
				CurrentPitchDeg = FMath::Clamp(CurrentPitchDeg + FMath::Sign(AngV) * (FMath::Abs(AngV) - MaxSafeV), -64.0, -4.0);
			}
		}

		bBallInFront = ProjectWorldToNormalizedScreen(TrueBallPos, CamLoc, FRotator(CurrentPitchDeg, CurrentYawDeg, 0.0), CurrentFovDeg, Aspect, BallUV);
	}

	const bool bPostClampBreak = !bBallInFront || BallUV.X < (Margin - 0.005) || BallUV.X > (1.0 - Margin + 0.005)
		|| BallUV.Y < (Margin - 0.005) || BallUV.Y > (1.0 - Margin + 0.005);

	const float YawSpeedDegS = (!bHardCut && Dt > KINDA_SMALL_NUMBER)
		? static_cast<float>(FMath::Abs(FMath::FindDeltaAngleDegrees(PrevYawDeg, CurrentYawDeg)) / static_cast<double>(Dt))
		: 0.f;
	PeakYawSpeedDegS = FMath::Max(PeakYawSpeedDegS, YawSpeedDegS);

	if (bPostClampBreak)
	{
		++SafeFrameBreakCount;
		UE_LOG(LogHurlingGame, Warning,
			TEXT("CameraSafeFrameBreak: mode=%s state=%s ballUV=(%.3f,%.3f) fov=%.1f yaw=%.1f"),
			UMatchCameraSettings::GetModeName(DirOut.Mode),
			BallState ? USliotarStateComponent::GetBallStateName(BallState->GetBallState()) : TEXT("None"),
			BallUV.X, BallUV.Y, CurrentFovDeg, CurrentYawDeg);
	}

	// Write final camera POV (strictly 0 roll!).
	OutPOV.Location = CamLoc;
	OutPOV.Rotation = FRotator(static_cast<float>(CurrentPitchDeg), static_cast<float>(CurrentYawDeg), 0.f);
	OutPOV.FOV = CurrentFovDeg;

	// Publish diagnostics & world debug draw + optional CSV record.
	if (Director)
	{
		Director->LastSmoothedFocus = SmoothedFocus;
		Director->LastCameraLocation = OutPOV.Location;
		Director->LastCameraRotation = OutPOV.Rotation;
		Director->LastCameraFovDeg = OutPOV.FOV;
		Director->LastYawSpeedDegS = YawSpeedDegS;
		Director->LastBallScreenUV = BallUV;
		Director->bLastBallOnScreen = bBallInFront;
		ProjectWorldToNormalizedScreen(SmoothedFocus, OutPOV.Location, OutPOV.Rotation, OutPOV.FOV, Aspect, Director->LastFocusScreenUV);
		if (bPostClampBreak)
		{
			++Director->TotalSafeFrameBreaks;
		}
		Director->DrawWorldDebug(SmoothedFocus);
		Director->RecordTelemetryFrame(W ? W->GetTimeSeconds() : 0.0, OutPOV.Location, OutPOV.Rotation, OutPOV.FOV, YawSpeedDegS, bPostClampBreak);
	}
}

void AHurlPlayerCameraManager::EvaluateUpfieldRig(float DeltaTime, FMinimalViewInfo& OutPOV)
{
	using namespace HurlingPractice;

	UWorld* W = GetWorld();
	UMatchCameraDirector* Director = W ? W->GetSubsystem<UMatchCameraDirector>() : nullptr;
	const AHurlingPlayer* Player = GetCameraHurler();
	const float Dt = FMath::Clamp(DeltaTime, 0.f, 0.1f);
	const float Aspect = ResolveViewportAspectRatio();

	FMatchCameraDirectorOutput DirOut;
	if (Director)
	{
		DirOut = Director->Evaluate(Dt);
	}

	const double Attack = Player ? Player->AttackEnd() : DirOut.AttackEndSign;
	const FVector Anchor = Player ? Player->GetActorLocation() : DirOut.RawFocusPoint;
	const FVector GoalPoint(Attack * GoalLine, 0.0, 260.0);

	// Behind the active hurler looking downfield toward the attacked posts (pure spring, zero SpringArm!).
	const bool bOwnGoalPuckOut = (Anchor.X * Attack < -GoalLine + 650.0);
	const double BehindDist = bOwnGoalPuckOut ? 310.0 : 1850.0;
	const double HeightCm = bOwnGoalPuckOut ? 68.0 : 490.0;
	FVector DesiredPos(Anchor.X - Attack * BehindDist, Anchor.Y * 0.80, Anchor.Z + HeightCm);
	if (bOwnGoalPuckOut)
	{
		// Stay inside own goal line at keeper shoulder height so taker's boots and midfield are cleanly visible.
		DesiredPos.X = FMath::Clamp(DesiredPos.X, -GoalLine + 10.0, GoalLine - 10.0);
		DesiredPos.Z = FMath::Clamp(DesiredPos.Z, 140.0, 155.0);
	}
	FVector DesiredLook = FVector(Anchor.X + Attack * (bOwnGoalPuckOut ? 560.0 : 2600.0), Anchor.Y * 0.45, bOwnGoalPuckOut ? -95.0 : 195.0);
	float DesiredFov = 58.f;
	if (DirOut.Mode == EMatchCameraMode::Shot || DirOut.Mode == EMatchCameraMode::InFlight)
	{
		const USliotarStateComponent* StateComp = Director ? Director->GetBoundStateComponent() : nullptr;
		const FVector BallP = StateComp ? StateComp->GetInterpolatedPosition() : DirOut.InputBallPos;
		DesiredLook = FMath::Lerp(DesiredLook, BallP, 0.55);
		DesiredLook.Z = FMath::Max(DesiredLook.Z, 260.0);
		DesiredFov = 62.f;
	}

	const bool bUpfieldTeleport = bUpfieldInitialized && FVector::Dist2D(Anchor, LastUpfieldAnchor) > 800.0;
	LastUpfieldAnchor = Anchor;
	if (!bUpfieldInitialized || DirOut.bRequestHardCut || bUpfieldTeleport)
	{
		bRigCut = true;
		UpfieldCamPos = DesiredPos;
		UpfieldCamVel = FVector::ZeroVector;
		UpfieldLookAt = DesiredLook;
		UpfieldLookVel = FVector::ZeroVector;
		UpfieldFovDeg = DesiredFov;
		UpfieldFovVel = 0.f;
		bUpfieldInitialized = true;
	}
	else
	{
		UMatchCameraDirector::StepCriticallyDampedVector(UpfieldCamPos, UpfieldCamVel, DesiredPos, 0.28, static_cast<double>(Dt));
		UMatchCameraDirector::StepCriticallyDampedVector(UpfieldLookAt, UpfieldLookVel, DesiredLook, 0.20, static_cast<double>(Dt));
		UMatchCameraDirector::StepCriticallyDampedFloat(UpfieldFovDeg, UpfieldFovVel, DesiredFov, 0.45f, Dt);
	}

	const FRotator LookRot = (UpfieldLookAt - UpfieldCamPos).Rotation();
	OutPOV.Location = UpfieldCamPos;
	OutPOV.Rotation = FRotator(LookRot.Pitch, LookRot.Yaw, 0.f);
	OutPOV.FOV = UpfieldFovDeg;

	if (Director)
	{
		Director->LastSmoothedFocus = UpfieldLookAt;
		Director->LastCameraLocation = OutPOV.Location;
		Director->LastCameraRotation = OutPOV.Rotation;
		Director->LastCameraFovDeg = OutPOV.FOV;
		Director->DrawWorldDebug(UpfieldLookAt);
		FVector2D BallUV(0.5, 0.5);
		const USliotarStateComponent* BallState = Director->GetBoundStateComponent();
		const FVector TrueBall = BallState ? BallState->GetInterpolatedPosition() : DirOut.InputBallPos;
		Director->bLastBallOnScreen = ProjectWorldToNormalizedScreen(TrueBall, OutPOV.Location, OutPOV.Rotation, OutPOV.FOV, Aspect, BallUV);
		Director->LastBallScreenUV = BallUV;
	}
}
