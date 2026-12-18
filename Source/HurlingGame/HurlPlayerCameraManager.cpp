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
#include "HurlCameraUserSettings.h"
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
		/** Be a Pro stand-ins count on the vertical only (0 horizontal weight), eased out by their vertical weight. */
		double HorizontalWeight = 1.0;
		double VerticalWeight = 1.0;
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
				if (Pt.HorizontalWeight <= 0.0)
				{
					continue;
				}
				bAllInFront = false;
				MaxHalfTanH = FMath::Max(MaxHalfTanH, 1.5);
				continue;
			}
			const double AbsRight = FMath::Abs(FVector::DotProduct(Delta, Right)) + Pt.PaddingCm;
			const double AbsUp = FMath::Abs(FVector::DotProduct(Delta, Up)) + Pt.PaddingCm;
			const double ReqH = AbsRight / (Depth * SafeInner) * Pt.HorizontalWeight;
			const double ReqV = (AbsUp * SafeAspect) / (Depth * SafeInner) * Pt.VerticalWeight;
			MaxHalfTanH = FMath::Max(MaxHalfTanH, FMath::Max(ReqH, ReqV));
		}

		OutRequiredFovDeg = static_cast<float>(FMath::RadiansToDegrees(2.0 * FMath::Atan(MaxHalfTanH)));
		return bAllInFront;
	}

	// Rotation from CamPos that centres the angular extents (yaw and pitch, with padding) of Points: the best-case framing
	// direction for a close camera, where the points' midpoint is far from their angular centre.
	FRotator CenterRotationOnPoints(const FVector& CamPos, const TArrayView<const FFramingFitPoint> Points)
	{
		FVector Mid = FVector::ZeroVector;
		for (const FFramingFitPoint& Pt : Points)
		{
			Mid += Pt.Position;
		}
		Mid /= FMath::Max(Points.Num(), 1);
		const FRotator Base(0.0, (Mid - CamPos).Rotation().Yaw, 0.0);
		const FVector Fwd = Base.Vector();
		const FVector Right = FRotationMatrix(Base).GetScaledAxis(EAxis::Y);
		double MinYaw = TNumericLimits<double>::Max(), MaxYaw = TNumericLimits<double>::Lowest();
		double MinPitch = TNumericLimits<double>::Max(), MaxPitch = TNumericLimits<double>::Lowest();
		for (const FFramingFitPoint& Pt : Points)
		{
			const FVector D = Pt.Position - CamPos;
			const double Depth = FMath::Max(FVector::DotProduct(D, Fwd), 1.0);
			const double Lateral = FVector::DotProduct(D, Right);
			const double Ground = FMath::Sqrt(Depth * Depth + Lateral * Lateral);
			MinYaw = FMath::Min(MinYaw, FMath::RadiansToDegrees(FMath::Atan2(Lateral - Pt.PaddingCm, Depth)));
			MaxYaw = FMath::Max(MaxYaw, FMath::RadiansToDegrees(FMath::Atan2(Lateral + Pt.PaddingCm, Depth)));
			MinPitch = FMath::Min(MinPitch, FMath::RadiansToDegrees(FMath::Atan2(D.Z - Pt.PaddingCm, Ground)));
			MaxPitch = FMath::Max(MaxPitch, FMath::RadiansToDegrees(FMath::Atan2(D.Z + Pt.PaddingCm, Ground)));
		}
		if (MinYaw > MaxYaw)
		{
			return Base;
		}
		return FRotator(0.5 * (MinPitch + MaxPitch), FMath::UnwindDegrees(Base.Yaw + 0.5 * (MinYaw + MaxYaw)), 0.0);
	}

	// Be a Pro splits ball priority in two: its first share squeezes the pro's framing box to his centre, the rest lets him go.
	void SplitProBallPriority(double Prio, double CompressShare, double& OutCompress, double& OutDrop)
	{
		OutCompress = FMath::Clamp(Prio / FMath::Max(CompressShare, UE_KINDA_SMALL_NUMBER), 0.0, 1.0);
		OutDrop = FMath::Clamp((Prio - CompressShare) / FMath::Max(1.0 - CompressShare, UE_KINDA_SMALL_NUMBER), 0.0, 1.0);
	}

	// Be a Pro: a stand-in for a point of the pro's box that holds only his height in the frame, so the lens can turn to the
	// play and still keep him in on the vertical. PitchDrop eases it out.
	FFramingFitPoint ProVerticalStandIn(const FFramingFitPoint& Pt, double PitchDrop)
	{
		return {Pt.Position, Pt.PaddingCm, 0.0, 1.0 - PitchDrop};
	}

	// Pitch from CamPos at CamYaw that centres the on-screen vertical extents of Points (their elevation in the lens's
	// vertical plane, which is exactly what a pitch turns), and that extent (deg). False if a point is not in front.
	bool CentrePitchAtYaw(const FVector& CamPos, double CamYaw, const TArrayView<const FFramingFitPoint> Points, double MinDepth,
		double& OutPitch, double& OutSpan)
	{
		const FVector Fwd = FRotator(0.0, CamYaw, 0.0).Vector();
		double MinEl = TNumericLimits<double>::Max(), MaxEl = TNumericLimits<double>::Lowest();
		bool bFront = true;
		for (const FFramingFitPoint& Pt : Points)
		{
			const FVector D = Pt.Position - CamPos;
			const double Depth = FVector::DotProduct(D, Fwd);
			if (Depth < MinDepth)
			{
				bFront = false;
				continue;
			}
			MinEl = FMath::Min(MinEl, FMath::RadiansToDegrees(FMath::Atan2(D.Z - Pt.PaddingCm, Depth)));
			MaxEl = FMath::Max(MaxEl, FMath::RadiansToDegrees(FMath::Atan2(D.Z + Pt.PaddingCm, Depth)));
		}
		if (MinEl > MaxEl)
		{
			return false;
		}
		OutPitch = 0.5 * (MinEl + MaxEl);
		OutSpan = MaxEl - MinEl;
		return bFront;
	}

	// Usable vertical angle (deg) of a lens of horizontal FovDeg inside InnerFrac of the frame.
	double UsableVerticalAngleDeg(float FovDeg, float AspectRatio, double InnerFrac)
	{
		const double HalfTanV = FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(FovDeg))) / FMath::Max(static_cast<double>(AspectRatio), 0.5);
		return FMath::RadiansToDegrees(2.0 * FMath::Atan(InnerFrac * HalfTanV));
	}

	// Be a Pro: turns Rot back toward Point (seen from CamPos) just as far as it takes to hold it inside KeepFrac of a
	// FovDeg lens, yaw then pitch. Returns how far it turned (deg).
	double KeepPointOnScreen(const FVector& CamPos, FRotator& Rot, const FVector& Point, float FovDeg, float AspectRatio, double KeepFrac)
	{
		const double HalfTanH = KeepFrac * FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(FovDeg)));
		const double MaxYawOff = FMath::RadiansToDegrees(FMath::Atan(HalfTanH));
		const double MaxPitchOff = FMath::RadiansToDegrees(FMath::Atan(HalfTanH / FMath::Max(static_cast<double>(AspectRatio), 0.5)));
		const FVector D = Point - CamPos;
		double Turned = 0.0;
		const double YawOff = FMath::FindDeltaAngleDegrees(static_cast<double>(Rot.Yaw), static_cast<double>(D.Rotation().Yaw));
		if (FMath::Abs(YawOff) > MaxYawOff)
		{
			const double Turn = YawOff - FMath::Sign(YawOff) * MaxYawOff;
			Rot.Yaw = FMath::UnwindDegrees(Rot.Yaw + Turn);
			Turned += FMath::Abs(Turn);
		}
		const double Depth = FVector::DotProduct(D, FRotator(0.0, Rot.Yaw, 0.0).Vector());
		if (Depth > UE_KINDA_SMALL_NUMBER)
		{
			const double PitchOff = FMath::RadiansToDegrees(FMath::Atan2(D.Z, Depth)) - static_cast<double>(Rot.Pitch);
			if (FMath::Abs(PitchOff) > MaxPitchOff)
			{
				const double Turn = PitchOff - FMath::Sign(PitchOff) * MaxPitchOff;
				Rot.Pitch += Turn;
				Turned += FMath::Abs(Turn);
			}
		}
		return Turned;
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

	// PT P8a: the lowest a lens at CamPos may sit to clear the ends of the ground (the stadium meshes have no collision): it
	// stays above the end terrace and the +X scoreboard it is over, and its sightline down to RefGroundPos passes over the
	// ball-stop net, the terrace's front fence, its back and the scoreboard (UHurlCameraTuning Stadium, stadium_layout.json).
	double ComputeEndStandClearZ(const FVector& RefGroundPos, const FVector& CamPos, const UHurlCameraTuning& T)
	{
		const double End = CamPos.X >= 0.0 ? 1.0 : -1.0;
		const double CamAlong = CamPos.X * End;
		const double RefAlong = RefGroundPos.X * End;
		const double Margin = static_cast<double>(T.StadiumClearMarginCm);
		const double Feather = static_cast<double>(T.StadiumClearFeatherCm);
		double MinZ = CamPos.Z;
		// Over a structure: the lens itself clears its top, fading in over the feather so it never steps.
		const auto Over = [&](double FrontX, double BackX, double HalfWidth, double TopZ)
		{
			const double Along = FMath::SmoothStep(FrontX - Margin - Feather, FrontX - Margin, CamAlong)
				* (1.0 - FMath::SmoothStep(BackX + Margin, BackX + Margin + Feather, CamAlong));
			const double Across = 1.0 - FMath::SmoothStep(HalfWidth + Margin, HalfWidth + Margin + Feather, FMath::Abs(CamPos.Y));
			MinZ = FMath::Lerp(MinZ, FMath::Max(MinZ, TopZ + Margin), Along * Across);
		};
		// Behind an edge: the line to the target clears its top where it crosses it.
		const auto Sightline = [&](double EdgeX, double HalfWidth, double TopZ)
		{
			if (CamAlong <= EdgeX || RefAlong >= EdgeX)
			{
				return;
			}
			const double TLine = FMath::Min((CamAlong - EdgeX) / FMath::Max(1.0, CamAlong - RefAlong), 0.9);
			const double AtY = FMath::Lerp(CamPos.Y, RefGroundPos.Y, TLine);
			const double Across = 1.0 - FMath::SmoothStep(HalfWidth, HalfWidth + Feather, FMath::Abs(AtY));
			const double ReqZ = RefGroundPos.Z + (TopZ + Margin - RefGroundPos.Z) / (1.0 - TLine);
			MinZ = FMath::Lerp(MinZ, FMath::Max(MinZ, ReqZ), Across);
		};
		Over(static_cast<double>(T.EndTerraceFrontXCm), static_cast<double>(T.EndTerraceBackXCm),
			static_cast<double>(T.EndTerraceHalfWidthCm), static_cast<double>(T.EndTerraceTopZCm));
		Sightline(static_cast<double>(T.BackstopXCm), static_cast<double>(T.BackstopHalfWidthCm), static_cast<double>(T.BackstopTopZCm));
		Sightline(static_cast<double>(T.EndTerraceFrontXCm), static_cast<double>(T.EndTerraceHalfWidthCm), static_cast<double>(T.EndTerraceFrontTopZCm));
		Sightline(static_cast<double>(T.EndTerraceBackXCm), static_cast<double>(T.EndTerraceHalfWidthCm), static_cast<double>(T.EndTerraceTopZCm));
		if (End > 0.0)
		{
			Over(static_cast<double>(T.ScoreboardFrontXCm), static_cast<double>(T.ScoreboardBackXCm),
				static_cast<double>(T.ScoreboardHalfWidthCm), static_cast<double>(T.ScoreboardTopZCm));
			Sightline(static_cast<double>(T.ScoreboardFrontXCm), static_cast<double>(T.ScoreboardHalfWidthCm), static_cast<double>(T.ScoreboardTopZCm));
		}
		return MinZ;
	}

	// PT P8a: how far behind its defending goal line an End-to-End lens of PresetHeightCm may go. A lens that clears the
	// ball-stop net may sit back over the end terrace, the higher the further (cm).
	double ComputeEndToEndBehindGoalAllowance(double PresetHeightCm, const UHurlCameraTuning& T)
	{
		const double ClearNet = static_cast<double>(T.BackstopTopZCm + T.StadiumClearMarginCm);
		const double Alpha = FMath::SmoothStep(ClearNet, ClearNet + static_cast<double>(T.EndToEndBehindGoalHeightRampCm), PresetHeightCm);
		return FMath::Lerp(static_cast<double>(T.EndToEndMaxBehindGoalCm), static_cast<double>(T.EndToEndHighBehindGoalCm), Alpha);
	}
}

/** Per-frame context every camera evaluator shares. */
struct FHurlRigFrame
{
	const UHurlCameraTuning& T;
	EHurlingCameraView View = EHurlingCameraView::ProAngled;
	bool bBeAPro = false;
	float Aspect = 16.f / 9.f;
	double AttackSign = 1.0;
	double ModeWp = 1.0;
	double ModeWb = 1.0;
	bool bHardCut = false;
	/** End-to-End attacks up the screen for the human's team: it flips only at half-time, never on a turnover. */
	double EndToEndAttackSign = 1.0;
	bool bIsPuckOutSetup = false;
	bool bPuckOutInFlight = false;
	bool bIsLiveShot = false;
	bool bHoldGoalMouth = false;
	double DirAttackEndSign = 1.0;
	/** PT P8a: a pass in the air to a team-mate frames its receiver too (every camera but Be a Pro). */
	bool bFrameReceiver = false;
};

/** One solve's inputs (the smoothed play at a substep) and the framing quantities derived from them. */
struct FHurlRigSolve
{
	FVector PlayerPos = FVector::ZeroVector;
	FVector BallPos = FVector::ZeroVector;
	FVector LandingPos = FVector::ZeroVector;
	float LandingWeight = 0.f;
	FVector Focus = FVector::ZeroVector;
	float BallPriority = 0.f;
	/** The camera's closeness preset this solve uses (owned by UHurlCameraTuning). */
	const FHurlCameraClosenessPreset* Preset = nullptr;
	/** The pass receiver framed with the play (FHurlRigFrame::bFrameReceiver). */
	FVector ReceiverPos = FVector::ZeroVector;

	double UltrawideScale = 1.0;
	double Prio = 0.0;
	FVector BlendedLanding = FVector::ZeroVector;
	double PlayerHalfH = 0.0;
	double BallPad = 0.0;
	FVector CenterAll = FVector::ZeroVector;
	FVector CenterBall = FVector::ZeroVector;
	double PostApproach = 0.0;
	double ShotEnd = 1.0;
	double FitCompress = 0.0;
	double FitDrop = 0.0;
	FVector FitPlayerPos = FVector::ZeroVector;
	TArray<FFramingFitPoint, TInlineAllocator<10>> ActiveFitPts;
	TArray<FFramingFitPoint, TInlineAllocator<8>> BallOnlyPts;
	FVector EffectiveCenter = FVector::ZeroVector;
	FVector EffectiveFocus = FVector::ZeroVector;
	float SafeTargetInner = 0.68f;
	float MinFov = 28.f;
	float MaxFov = 55.f;
};

/** A camera's solved desired pose (Be a Pro also reports the heading it wants and how far it let the pro go). */
struct FHurlRigPose
{
	FVector CamPos = FVector::ZeroVector;
	FVector LookTarget = FVector::ZeroVector;
	float FovDeg = 0.f;
	bool bHitClampFallback = false;
	double ProHeadingYaw = 0.0;
	double ProPitchDrop = 1.0;
};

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
	TargetSwitchBlendRemaining = 0.f;
	LastClosenessPreset = INDEX_NONE;
	ClosenessOffsetPos = FVector::ZeroVector;
	ClosenessOffsetPosVel = FVector::ZeroVector;
	ClosenessOffsetYawDeg = 0.0;
	ClosenessOffsetYawVel = 0.0;
	ClosenessOffsetPitchDeg = 0.0;
	ClosenessOffsetPitchVel = 0.0;
	ClosenessOffsetFovDeg = 0.f;
	ClosenessOffsetFovVel = 0.f;
	StrikeHeldFovDeg = 0.f;
	StrikeHoldRemainingSec = 0.f;
	bStrikeFovHeld = false;
	bStrikeFovReleasing = false;
	StrikeLeadAlpha = 0.f;
	StrikeLeadHoldRemainingSec = 0.f;
	PrevFrameReceiver.Reset();
	PrevReceiverPos = FVector::ZeroVector;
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
	ProFocusOffset = FVector::ZeroVector;
	ProFlightAimAlpha = 0.f;
	BallPriorityAlpha = 0.f;
	ShotFlightTrackAlpha = 0.f;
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

FVector AHurlPlayerCameraManager::ComputeWorldOcclusionOffset(const FVector& FocusPos, const FVector& DesiredCamPos, bool bStaticOnly) const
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
	const bool bBlocked = bStaticOnly
		? W->SweepSingleByObjectType(
			Hit,
			RayStart,
			DesiredCamPos,
			FQuat::Identity,
			FCollisionObjectQueryParams(ECC_WorldStatic),
			FCollisionShape::MakeSphere(T.OcclusionProbeRadiusCm),
			Query)
		: W->SweepSingleByChannel(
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

// The framing quantities every camera solves from: the weighted centres, the shot's posts, the fit points and the ball
// priority split (Phase 1.3).
void AHurlPlayerCameraManager::PrepareRigSolve(const FHurlRigFrame& Frame, FHurlRigSolve& S) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	const float Aspect = Frame.Aspect;
	const bool bBeAPro = Frame.bBeAPro;
	const double AttackSign = Frame.AttackSign;
	const double ModeWp = Frame.ModeWp;
	const double ModeWb = Frame.ModeWb;
	const bool bIsPuckOutSetup = Frame.bIsPuckOutSetup;
	const bool bPuckOutInFlight = Frame.bPuckOutInFlight;
	const bool bIsLiveShot = Frame.bIsLiveShot;
	const FVector& SubPlayerPos = S.PlayerPos;
	const FVector& SubBallPos = S.BallPos;
	const FVector& SubLandingPos = S.LandingPos;
	const float SubLandingWeight = S.LandingWeight;
	const FVector& SubFocus = S.Focus;
	const float SubBallPriority = S.BallPriority;
	const double UltrawideScale = (Aspect > T.UltrawideAspectThreshold)
		? FMath::Clamp(1.778 / static_cast<double>(Aspect), static_cast<double>(T.UltrawideMinDistanceScale), 1.0)
		: 1.0;

	const double Prio = FMath::Clamp(static_cast<double>(SubBallPriority), 0.0, 1.0);
	const FVector BlendedLanding = FMath::Lerp(SubFocus, SubLandingPos, static_cast<double>(SubLandingWeight));
	const double PlayerHalfH = static_cast<double>(bBeAPro ? T.BeAProPlayerFramingHalfHeightCm : T.PlayerFramingHalfHeightCm);
	const double BallPad = static_cast<double>(bBeAPro ? T.BeAProBallFramingPaddingCm : T.BallFramingPaddingCm);

	// PT P8a: a long strike's landing-point lead takes over the striker's weight here too (StrikeLeadAlpha; 0 elsewhere).
	const double Wp = ModeWp * (1.0 - static_cast<double>(StrikeLeadAlpha * T.StrikeLeadPlayerFade));
	const double Wb = ModeWb;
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
	if (bIsLiveShot && !Frame.bHoldGoalMouth)
	{
		ShotEnd = !FMath::IsNearlyZero(Frame.DirAttackEndSign) ? FMath::Sign(Frame.DirAttackEndSign) : AttackSign;
		PostApproach = 1.0 - FMath::SmoothStep(
			static_cast<double>(T.ShotPostApproachFullDistCm),
			static_cast<double>(T.ShotPostApproachStartDistCm),
			FMath::Max(0.0, GoalLine - ShotEnd * SubBallPos.X));
		const FVector PostMid(ShotEnd * GoalLine, 0.0, PostHeight * 0.45);
		CenterBall = FMath::Lerp(CenterBall, PostMid, PostApproach * static_cast<double>(T.ShotPostFocusBlend));
	}

	// Continuous C-infinity framing fit points: smoothly blends the active player point onto CenterBall as Prio -> 1 (zero step cliffs!).
	// Be a Pro first squeezes the pro's box to his centre, then lets him go.
	double FitCompress = Prio, FitDrop = Prio;
	if (bBeAPro)
	{
		SplitProBallPriority(Prio, static_cast<double>(T.BeAProBallPriorityCompressShare), FitCompress, FitDrop);
	}
	const FVector FitPlayerPos = FMath::Lerp(SubPlayerPos, CenterBall, FitDrop);
	const double FitPlayerHalfH = PlayerHalfH * (1.0 - FitCompress);
	const double FitPlayerPad = (bBeAPro ? static_cast<double>(T.BeAProPlayerFramingPadCm) : 55.0) * (1.0 - FitCompress) + 10.0;

	TArray<FFramingFitPoint, TInlineAllocator<10>>& ActiveFitPts = S.ActiveFitPts;
	ActiveFitPts.Add({FitPlayerPos + FVector(0.0, 0.0, FitPlayerHalfH), FitPlayerPad});
	ActiveFitPts.Add({FitPlayerPos - FVector(0.0, 0.0, FitPlayerHalfH), FitPlayerPad});
	ActiveFitPts.Add({SubBallPos, BallPad});
	if (SubLandingWeight > 0.02f && !bPuckOutInFlight)
	{
		ActiveFitPts.Add({BlendedLanding, BallPad * static_cast<double>(SubLandingWeight)});
	}
	if (Frame.bFrameReceiver)
	{
		// The receiver gets the active player's box (and gives way to the sliotar the same way), so a switch to him mid-pass
		// finds him already in shot at every closeness.
		const FVector FitReceiverPos = FMath::Lerp(S.ReceiverPos, CenterBall, FitDrop);
		ActiveFitPts.Add({FitReceiverPos + FVector(0.0, 0.0, FitPlayerHalfH), FitPlayerPad});
		ActiveFitPts.Add({FitReceiverPos - FVector(0.0, 0.0, FitPlayerHalfH), FitPlayerPad});
	}
	if (PostApproach > 0.01)
	{
		ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine, -PostOffset, 0.0), PostApproach), 35.0});
		ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine,  PostOffset, 0.0), PostApproach), 35.0});
		ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine, -PostOffset, PostHeight), PostApproach), 35.0});
		ActiveFitPts.Add({FMath::Lerp(SubBallPos, FVector(ShotEnd * GoalLine,  PostOffset, PostHeight), PostApproach), 35.0});
	}

	TArray<FFramingFitPoint, TInlineAllocator<8>>& BallOnlyPts = S.BallOnlyPts;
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
	const FVector EffectiveFocus = FMath::Lerp(SubFocus, CenterBall, FitDrop);

	const float SafeTargetInner = T.SafeFrameTargetInnerFrac;
	const float MinFov = T.GlobalMinFovDeg;
	const float MaxFov = T.GlobalMaxFovDeg;

	S.UltrawideScale = UltrawideScale;
	S.Prio = Prio;
	S.BlendedLanding = BlendedLanding;
	S.PlayerHalfH = PlayerHalfH;
	S.BallPad = BallPad;
	S.CenterAll = CenterAll;
	S.CenterBall = CenterBall;
	S.PostApproach = PostApproach;
	S.ShotEnd = ShotEnd;
	S.FitCompress = FitCompress;
	S.FitDrop = FitDrop;
	S.FitPlayerPos = FitPlayerPos;
	S.EffectiveCenter = EffectiveCenter;
	S.EffectiveFocus = EffectiveFocus;
	S.SafeTargetInner = SafeTargetInner;
	S.MinFov = MinFov;
	S.MaxFov = MaxFov;
}

// Broadcast: the side-on gantry on the near-stand rail (Phase 1.4).
void AHurlPlayerCameraManager::EvaluateBroadcast(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	const float Aspect = Frame.Aspect;
	const FVector& SubPlayerPos = S.PlayerPos;
	const FVector& SubBallPos = S.BallPos;
	const double UltrawideScale = S.UltrawideScale;
	const double Prio = S.Prio;
	const FVector& CenterBall = S.CenterBall;
	const auto& ActiveFitPts = S.ActiveFitPts;
	const auto& BallOnlyPts = S.BallOnlyPts;
	const FVector& EffectiveCenter = S.EffectiveCenter;
	const FVector& EffectiveFocus = S.EffectiveFocus;
	const float SafeTargetInner = S.SafeTargetInner;
	const float MinFov = S.MinFov;
	const float MaxFov = S.MaxFov;
	const FHurlCameraClosenessPreset& Preset = *S.Preset;
	bool& OutHitClampFallback = Out.bHitClampFallback;
	FVector& OutDesiredCamPos = Out.CamPos;
	FVector& OutDesiredLookTarget = Out.LookTarget;
	float& OutDesiredFovDeg = Out.FovDeg;

	// The side-on gantry on its rail beyond the near touchline at the preset's distance and elevation (lifted only to see
	// over the near terrace). Closeness is the lens, as on TV: play too wide for the preset widens the lens up to
	// GlobalMaxFovDeg with the gantry held, so it comes straight back; wider still hands priority to the sliotar.
	const double PresetTouch = static_cast<double>(Preset.DistanceCm);
	const double PresetElev = static_cast<double>(Preset.HeightCm);
	const double MaxElev = PresetElev + static_cast<double>(T.BroadcastClearanceLiftCm);
	const float PresetFov = FMath::Clamp(Preset.FovDeg, MinFov, MaxFov);
	const double MinPitch = static_cast<double>(Preset.MinPitchDeg);
	const double MaxPitch = static_cast<double>(Preset.MaxPitchDeg);

	const double BaseTouch = FMath::Max(PresetTouch,
		(PresetTouch
			+ static_cast<double>(T.BroadcastSprintDistanceAddCm) * static_cast<double>(SprintBlend)
			+ static_cast<double>(T.BroadcastWideBiasDistanceAddCm) * static_cast<double>(WideFramingBlend)) * UltrawideScale);

	FVector LookPt = FMath::Lerp(EffectiveFocus, EffectiveCenter, 0.65);
	const double HighBallMidZ = Prio > 0.55 ? CenterBall.Z : (0.5 * (SubPlayerPos.Z + SubBallPos.Z));
	LookPt.Z = FMath::Clamp(FMath::Max(LookPt.Z, HighBallMidZ), 85.0, 950.0);
	const double RailMaxX = static_cast<double>(T.BroadcastRailMaxXCm);
	const auto PlaceGantry = [&](const FVector& Look)
	{
		FVector Pos(FMath::Clamp(Look.X, -RailMaxX, RailMaxX), Touchline + BaseTouch, PresetElev);
		Pos.Z = FMath::Clamp(ComputeNearTerraceClearZ(FVector(Look.X, FMath::Max(SubPlayerPos.Y, SubBallPos.Y), 0.0), Pos, T), PresetElev, MaxElev);
		return Pos;
	};
	const auto AimAt = [&](const FVector& Pos, const FVector& Look)
	{
		FRotator Rot = (Look - Pos).Rotation();
		Rot.Pitch = FMath::Clamp(Rot.Pitch, MinPitch, MaxPitch);
		Rot.Roll = 0.0;
		return Rot;
	};

	FVector CandPos = PlaceGantry(LookPt);
	FRotator CandRot = AimAt(CandPos, LookPt);
	float ReqFov = PresetFov;
	EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);
	float SolvedFov = FMath::Max(PresetFov, ReqFov);
	if (SolvedFov > MaxFov)
	{
		OutHitClampFallback = true;
		const FVector BallLook(CenterBall.X, CenterBall.Y, FMath::Clamp(CenterBall.Z, 90.0, 950.0));
		LookPt = FMath::Lerp(LookPt, BallLook, Prio);
		CandPos = PlaceGantry(LookPt);
		CandRot = AimAt(CandPos, LookPt);
		EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, BallOnlyPts, ReqFov);
		SolvedFov = FMath::Max(PresetFov, ReqFov);
	}
	SolvedFov = FMath::Clamp(SolvedFov, PresetFov, MaxFov);

	OutDesiredCamPos = CandPos;
	OutDesiredLookTarget = LookPt;
	OutDesiredFovDeg = SolvedFov;
}

// End-to-End: behind the attacking direction, with the landing-point lead on long strikes (Phase 1.4).
void AHurlPlayerCameraManager::EvaluateEndToEnd(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	const float Aspect = Frame.Aspect;
	const double AttackSign = Frame.EndToEndAttackSign;
	const FVector& SubPlayerPos = S.PlayerPos;
	const FVector& SubBallPos = S.BallPos;
	const FVector& SubLandingPos = S.LandingPos;
	const float SubLandingWeight = S.LandingWeight;
	const double UltrawideScale = S.UltrawideScale;
	const FHurlCameraClosenessPreset& Preset = *S.Preset;
	const double Prio = S.Prio;
	const FVector& BlendedLanding = S.BlendedLanding;
	const FVector& CenterBall = S.CenterBall;
	const double PostApproach = S.PostApproach;
	const double ShotEnd = S.ShotEnd;
	const FVector& FitPlayerPos = S.FitPlayerPos;
	const auto& ActiveFitPts = S.ActiveFitPts;
	const auto& BallOnlyPts = S.BallOnlyPts;
	const FVector& EffectiveCenter = S.EffectiveCenter;
	const FVector& EffectiveFocus = S.EffectiveFocus;
	const float SafeTargetInner = S.SafeTargetInner;
	const float MinFov = S.MinFov;
	const float MaxFov = S.MaxFov;
	bool& OutHitClampFallback = Out.bHitClampFallback;
	FVector& OutDesiredCamPos = Out.CamPos;
	FVector& OutDesiredLookTarget = Out.LookTarget;
	float& OutDesiredFovDeg = Out.FovDeg;

	// 1.4 End-to-End: behind attacking direction, using landing-point lead on long strikes!
	// PT P8a: "NFL top to bottom". The preset's setback, height and lens, aimed down the pitch at its pitch; the lens may go
	// back over the end terrace once it is high enough to clear the ball-stop net, and every sightline clears the stadium.
	const double PresetBehind = static_cast<double>(Preset.DistanceCm);
	const double MaxBehind = PresetBehind + static_cast<double>(T.EndToEndPullBehindAddCm);
	const double BaseBehind = FMath::Clamp(
		(PresetBehind
			+ static_cast<double>(T.EndToEndSprintDistanceAddCm) * static_cast<double>(SprintBlend)
			+ static_cast<double>(T.EndToEndWideBiasDistanceAddCm) * static_cast<double>(WideFramingBlend)) * UltrawideScale,
		PresetBehind * static_cast<double>(T.UltrawideMinDistanceScale),
		MaxBehind);
	const double MaxHeight = static_cast<double>(Preset.HeightCm + T.EndToEndPullHeightAddCm);
	const double BaseHeight = FMath::Clamp(static_cast<double>(Preset.HeightCm), static_cast<double>(T.MinCameraHeightCm), MaxHeight);
	const float ModeEndTightFov = FMath::Clamp(Preset.FovDeg, MinFov, MaxFov);
	const double MinPitch = static_cast<double>(Preset.MinPitchDeg);
	const double MaxPitch = static_cast<double>(Preset.MaxPitchDeg);
	// The forward look lead puts the preset's pitch through a point this far past the focus from its nominal setback.
	const double LeadRise = static_cast<double>(Preset.HeightCm) - (EffectiveFocus.Z + 90.0);
	const double PresetLead = Preset.PitchDeg < -1.f
		? FMath::Max(0.0, LeadRise / FMath::Tan(FMath::DegreesToRadians(-static_cast<double>(Preset.PitchDeg))) - PresetBehind)
		: 0.0;
	const FVector ClearRef(SubPlayerPos.X, SubPlayerPos.Y, 0.0);
	const auto ClearStadium = [&](FVector& Pos)
	{
		Pos.Z = FMath::Clamp(ComputeCrossbarClearZ(ClearRef, Pos, AttackSign, T), static_cast<double>(T.MinCameraHeightCm), MaxHeight);
		Pos.Z = ComputeEndStandClearZ(ClearRef, Pos, T);
	};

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
		PresetLead,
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

	// Behind the goal the lens may sit back as far as its height allows (over the net and terrace), but no further than keeps
	// the crossbar below its sightline to play close to the line (at the preset's height) when that play is between the posts.
	const double HeightAllowance = ComputeEndToEndBehindGoalAllowance(static_cast<double>(Preset.HeightCm), T);
	const double CrossbarTop = CrossbarHeight + CrossbarThickness + static_cast<double>(T.CrossbarClearMarginCm);
	const double RearFromLine = FMath::Max(0.0, RearAlongAttack + GoalLine);
	const double CrossbarAllowance = FMath::Max(static_cast<double>(T.EndToEndMaxBehindGoalCm),
		RearFromLine * FMath::Max(0.0, static_cast<double>(Preset.HeightCm) - CrossbarTop) / CrossbarTop);
	const double BetweenPosts = 1.0 - FMath::SmoothStep(PostOffset, PostOffset + static_cast<double>(T.StadiumClearFeatherCm), FMath::Abs(FitPlayerPos.Y));
	const double MinCamXAlongAttack = -(GoalLine + FMath::Lerp(HeightAllowance, FMath::Min(HeightAllowance, CrossbarAllowance), BetweenPosts));
	double CamXAlongAttack = FMath::Max(MinCamXAlongAttack, RearAlongAttack - Behind);
	double CamY = BaseLook.Y * static_cast<double>(T.EndToEndLateralFollowScale);

	FVector CandPos(AttackSign * CamXAlongAttack, CamY, Height);
	ClearStadium(CandPos);

	FRotator CandRot = (BaseLook - CandPos).Rotation();
	CandRot.Pitch = FMath::Clamp(CandRot.Pitch, MinPitch, MaxPitch);
	CandRot.Roll = 0.0;

	float ReqFov = ModeEndTightFov;
	bool bAllInFront = EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);

	const float EndPullTriggerFov = FMath::Min(ModeEndTightFov + T.EndToEndPullTriggerMarginDeg, MaxFov - 2.f);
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
		ClearStadium(CandPos);
		CandRot = (BaseLook - CandPos).Rotation();
		CandRot.Pitch = FMath::Clamp(CandRot.Pitch, MinPitch, MaxPitch);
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
		ClearStadium(CandPos);
		BaseLook = FMath::Lerp(BaseLook, BallLook, Prio);
		CandRot = (BaseLook - CandPos).Rotation();
		CandRot.Pitch = FMath::Clamp(CandRot.Pitch, MinPitch, MaxPitch);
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

// Be a Pro (Phase 7): the follow cam behind and above the fixed hurler.
void AHurlPlayerCameraManager::EvaluateBeAPro(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	const float Aspect = Frame.Aspect;
	const double AttackSign = Frame.AttackSign;
	const bool bHardCut = Frame.bHardCut;
	const FVector& SubPlayerPos = S.PlayerPos;
	const FVector& SubBallPos = S.BallPos;
	const FHurlCameraClosenessPreset& Preset = *S.Preset;
	const double PlayerHalfH = S.PlayerHalfH;
	const double BallPad = S.BallPad;
	const FVector& CenterBall = S.CenterBall;
	const double FitCompress = S.FitCompress;
	const double FitDrop = S.FitDrop;
	const auto& ActiveFitPts = S.ActiveFitPts;
	const auto& BallOnlyPts = S.BallOnlyPts;
	const FVector& EffectiveFocus = S.EffectiveFocus;
	const float MinFov = S.MinFov;
	const float MaxFov = S.MaxFov;
	double& SolvedProHeadingYaw = Out.ProHeadingYaw;
	double& SolvedProPitchDrop = Out.ProPitchDrop;
	bool& OutHitClampFallback = Out.bHitClampFallback;
	FVector& OutDesiredCamPos = Out.CamPos;
	FVector& OutDesiredLookTarget = Out.LookTarget;
	float& OutDesiredFovDeg = Out.FovDeg;

	// Phase 7 Be a Pro: a hybrid behind-and-above follow cam on the fixed hurler (4-6 m up, 7-10 m back). It sits behind
	// him on the line toward the weighted focus (pro 1.5 : ball 1.0), blended with the attacking direction when the play
	// is on top of him, so the sliotar stays in view; pitch and yaw centre the pro and the play.
	// PT P8a: the Phase 7 bands are Normal's (BeAProDistanceCm / BeAProHeightCm); the other presets scale them.
	const double DistScale = static_cast<double>(Preset.DistanceCm) / static_cast<double>(T.BeAProDistanceCm);
	const double HeightScale = static_cast<double>(Preset.HeightCm) / static_cast<double>(T.BeAProHeightCm);
	const double MinDist = static_cast<double>(T.BeAProMinDistanceCm) * DistScale;
	const double MaxDist = FMath::Lerp(static_cast<double>(T.BeAProMaxDistanceCm), static_cast<double>(T.BeAProWideMaxDistanceCm),
		static_cast<double>(ProWideAlpha)) * DistScale;
	const double MinHeight = static_cast<double>(T.BeAProMinHeightCm) * HeightScale;
	const double MaxHeight = static_cast<double>(T.BeAProMaxHeightCm) * HeightScale;
	const double BaseDist = FMath::Clamp(static_cast<double>(Preset.DistanceCm), MinDist, MaxDist);
	const double BaseHeight = FMath::Clamp(static_cast<double>(Preset.HeightCm), MinHeight, MaxHeight);
	const float ModeProFov = FMath::Clamp(Preset.FovDeg, MinFov, MaxFov);

	const FVector ToFocus(EffectiveFocus.X - SubPlayerPos.X, EffectiveFocus.Y - SubPlayerPos.Y, 0.0);
	const double HeadingAlpha = FMath::SmoothStep(
		static_cast<double>(T.BeAProHeadingFocusMinCm), static_cast<double>(T.BeAProHeadingFocusFullCm), ToFocus.Size())
		* static_cast<double>(T.BeAProHeadingFocusBlend);
	const double AttackYaw = AttackSign >= 0.0 ? 0.0 : 180.0;
	const double FocusYaw = ToFocus.IsNearlyZero() ? AttackYaw : static_cast<double>(ToFocus.Rotation().Yaw);
	SolvedProHeadingYaw = FMath::UnwindDegrees(AttackYaw + FMath::FindDeltaAngleDegrees(AttackYaw, FocusYaw) * HeadingAlpha);
	// The camera orbits round the pro to a new heading instead of cutting across him when the play swaps sides.
	const double HeadingYaw = (bHardCut || !bProHeadingValid) ? SolvedProHeadingYaw : ProHeadingYawDeg;
	const FRotator HeadingRot(0.0, HeadingYaw, 0.0);
	const FVector Fwd = HeadingRot.Vector();

	// The play end: the sliotar itself on the ground; in flight it follows the live sliotar and its landing, so a rising
	// strike never runs off the top.
	const FVector AimPlayFree = FMath::Lerp(SubBallPos, CenterBall, static_cast<double>(ProFlightAimAlpha));
	// Points to centre: the pro (his framing box scaled by BoxScale, or left out) and the play.
	const FVector AimPlay = FMath::Lerp(AimPlayFree, CenterBall, FitDrop);
	const auto BuildAimPts = [&](double BoxScale, bool bWithPro, TArray<FFramingFitPoint, TInlineAllocator<4>>& OutPts)
	{
		OutPts.Reset();
		if (bWithPro)
		{
			const double AimPlayerHalfH = PlayerHalfH * BoxScale;
			const double AimPlayerPad = static_cast<double>(T.BeAProPlayerFramingPadCm) * BoxScale + 10.0;
			OutPts.Add({SubPlayerPos + FVector(0.0, 0.0, AimPlayerHalfH), AimPlayerPad});
			OutPts.Add({SubPlayerPos - FVector(0.0, 0.0, AimPlayerHalfH), AimPlayerPad});
		}
		OutPts.Add({AimPlay, BallPad});
		// The sliotar itself is always framed (the dead-banded play end trails it), and in flight it gets lead room for
		// its climb or fall.
		const double LeadPad = FMath::Abs(SmoothedBallVel.Z) * static_cast<double>(T.BeAProFlightLeadSec);
		OutPts.Add({SubBallPos, BallPad + LeadPad * static_cast<double>(ProFlightAimAlpha)});
	};
	TArray<FFramingFitPoint, TInlineAllocator<4>> AimPtsWithPro;
	TArray<FFramingFitPoint, TInlineAllocator<4>> AimPtsProCentre;
	TArray<FFramingFitPoint, TInlineAllocator<4>> AimPtsPlay;
	BuildAimPts(1.0, true, AimPtsWithPro);
	BuildAimPts(0.0, true, AimPtsProCentre);
	BuildAimPts(0.0, false, AimPtsPlay);

	const auto PlaceFollow = [&](double Dist, double Height) -> FVector
	{
		FVector Pos = FVector(SubPlayerPos.X, SubPlayerPos.Y, 0.0) - Fwd * Dist;
		Pos.Z = Height;
		return Pos;
	};
	// Yaw and pitch from Origin that centre the angular extents of Pts, measured about the direction to them (so a lens
	// still swinging round to a new heading keeps looking at the play).
	const auto CentreFrom = [&](const FVector& Origin, const TArray<FFramingFitPoint, TInlineAllocator<4>>& Pts, FRotator& OutRot) -> bool
	{
		FVector Mean = FVector::ZeroVector;
		for (const FFramingFitPoint& Pt : Pts)
		{
			Mean += Pt.Position;
		}
		const FVector ToMean = (Mean / FMath::Max(Pts.Num(), 1) - Origin).GetSafeNormal2D();
		const double BaseYaw = ToMean.IsNearlyZero() ? HeadingYaw : static_cast<double>(ToMean.Rotation().Yaw);
		const FRotator BaseRot(0.0, BaseYaw, 0.0);
		const FVector BaseFwd = BaseRot.Vector();
		const FVector BaseRight = FRotationMatrix(BaseRot).GetScaledAxis(EAxis::Y);
		double MinYaw = TNumericLimits<double>::Max(), MaxYaw = TNumericLimits<double>::Lowest();
		double MinPitch = TNumericLimits<double>::Max(), MaxPitch = TNumericLimits<double>::Lowest();
		bool bFront = true;
		for (const FFramingFitPoint& Pt : Pts)
		{
			const FVector D = Pt.Position - Origin;
			const double Depth = FVector::DotProduct(D, BaseFwd);
			if (Depth < static_cast<double>(T.BeAProMinFitDepthCm))
			{
				bFront = false;
				continue;
			}
			const double Lateral = FVector::DotProduct(D, BaseRight);
			const double Ground = FMath::Sqrt(Depth * Depth + Lateral * Lateral);
			MinYaw = FMath::Min(MinYaw, FMath::RadiansToDegrees(FMath::Atan2(Lateral - Pt.PaddingCm, Depth)));
			MaxYaw = FMath::Max(MaxYaw, FMath::RadiansToDegrees(FMath::Atan2(Lateral + Pt.PaddingCm, Depth)));
			MinPitch = FMath::Min(MinPitch, FMath::RadiansToDegrees(FMath::Atan2(D.Z - Pt.PaddingCm, Ground)));
			MaxPitch = FMath::Max(MaxPitch, FMath::RadiansToDegrees(FMath::Atan2(D.Z + Pt.PaddingCm, Ground)));
		}
		const double YawOffset = MinYaw <= MaxYaw ? 0.5 * (MinYaw + MaxYaw) : 0.0;
		const double Pitch = MinPitch <= MaxPitch ? 0.5 * (MinPitch + MaxPitch) : static_cast<double>(Preset.MinPitchDeg);
		OutRot = FRotator(FMath::Clamp(Pitch, static_cast<double>(Preset.MinPitchDeg), static_cast<double>(Preset.MaxPitchDeg)),
			FMath::UnwindDegrees(BaseYaw + YawOffset), 0.0);
		return bFront;
	};

	// The pull is judged with the pro in: while the ball has priority the camera still backs off to bring him back.
	FVector CandPos = PlaceFollow(BaseDist, BaseHeight);
	FRotator CandRot;
	bool bFront = CentreFrom(CandPos, AimPtsWithPro, CandRot);
	float ReqFov = ModeProFov;
	bFront &= EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, T.BeAProSafeFrameTargetInnerFrac, AimPtsWithPro, ReqFov);
	// Wider play pulls the camera back and down inside its 7-10 m / 4-6 m band before the lens widens further; wide play
	// (the pair outgrowing the live lens) takes the whole pull.
	const double Pull = !bFront ? 1.0
		: FMath::Max(FMath::Clamp(static_cast<double>(ReqFov - ModeProFov) / static_cast<double>(T.BeAProPullFovSpanDeg), 0.0, 1.0),
			static_cast<double>(ProWideAlpha));
	CandPos = PlaceFollow(FMath::Lerp(BaseDist, MaxDist, Pull), FMath::Lerp(BaseHeight, MinHeight, Pull));

	// Aim from the live lens, which trails the desired pose in height and pull, so the frame it actually shows is
	// centred. Ball priority blends the aim angles (the pro's box, then his centre, then the play alone), never the
	// points, which are tens of metres apart.
	const FVector AimOrigin = bHardCut ? CandPos : CurrentCamPos;
	FRotator ProRot, ProCentreRot, PlayRot;
	CentreFrom(AimOrigin, AimPtsWithPro, ProRot);
	CentreFrom(AimOrigin, AimPtsProCentre, ProCentreRot);
	CentreFrom(AimOrigin, AimPtsPlay, PlayRot);
	const auto BlendRot = [](const FRotator& A, const FRotator& B, double Alpha)
	{
		return FRotator(FMath::Lerp(A.Pitch, B.Pitch, Alpha),
			FMath::UnwindDegrees(A.Yaw + FMath::FindDeltaAngleDegrees(A.Yaw, B.Yaw) * Alpha), 0.0);
	};
	const FRotator KeepRot = BlendRot(ProRot, ProCentreRot, FitCompress);
	CandRot = BlendRot(KeepRot, PlayRot, FitDrop);
	// Play too wide for the lens turns the yaw to it, but the pitch keeps the pro's height in (centred with the play on
	// the turned lens) as long as they fit the frame on the vertical: he only drops off the top or bottom when they
	// truly cannot share it.
	TArray<FFramingFitPoint, TInlineAllocator<4>> KeepPts;
	BuildAimPts(1.0 - FitCompress, true, KeepPts);
	double KeepPitch = KeepRot.Pitch, KeepSpan = 180.0;
	if (!CentrePitchAtYaw(AimOrigin, CandRot.Yaw, KeepPts, static_cast<double>(T.BeAProMinFitDepthCm), KeepPitch, KeepSpan))
	{
		KeepSpan = 180.0;
	}
	KeepPitch = FMath::Clamp(KeepPitch, static_cast<double>(Preset.MinPitchDeg), static_cast<double>(Preset.MaxPitchDeg));
	const double UsableV = UsableVerticalAngleDeg(MaxFov, Aspect, static_cast<double>(T.SafeFrameHardInnerFrac) - 0.02);
	const double PitchDrop = FitDrop * FMath::SmoothStep(UsableV - static_cast<double>(T.BeAProVerticalKeepMarginDeg), UsableV, KeepSpan);
	CandRot.Pitch = FMath::Lerp(FMath::Lerp(static_cast<double>(KeepRot.Pitch), KeepPitch, FitDrop), static_cast<double>(PlayRot.Pitch), PitchDrop);
	SolvedProPitchDrop = PitchDrop;
	// The pro never leaves the screen: the turn to the play stops where he would cross its edge and the lens opens
	// fully; play still outside the frame gets the off-screen arrow (the Phase 1.3 fallback).
	const double KeepTurnDeg = KeepPointOnScreen(AimOrigin, CandRot, SubPlayerPos, MaxFov, Aspect, static_cast<double>(T.BeAProProScreenKeepFrac));
	CandRot.Pitch = FMath::Clamp(static_cast<double>(CandRot.Pitch), static_cast<double>(Preset.MinPitchDeg), static_cast<double>(Preset.MaxPitchDeg));
	// The look target only carries the aim direction: hold it a steady depth past the pro so the flying ball or a new
	// landing spot never drags it along the ray faster than its spring can follow.
	const double LookDepth = FVector::Dist2D(SubPlayerPos, AimOrigin) + static_cast<double>(T.BeAProLookDepthPastProCm);
	const FVector CandLook = AimOrigin + CandRot.Vector() * LookDepth;
	TArray<FFramingFitPoint, TInlineAllocator<12>> ProFovPts(ActiveFitPts);
	if (FitDrop > 0.01)
	{
		const double KeepHalfH = PlayerHalfH * (1.0 - FitCompress);
		const double KeepPad = static_cast<double>(T.BeAProPlayerFramingPadCm) * (1.0 - FitCompress) + 10.0;
		ProFovPts.Add(ProVerticalStandIn({SubPlayerPos + FVector(0.0, 0.0, KeepHalfH), KeepPad}, PitchDrop));
		ProFovPts.Add(ProVerticalStandIn({SubPlayerPos - FVector(0.0, 0.0, KeepHalfH), KeepPad}, PitchDrop));
	}
	const bool bAllInFront = EvaluateFramingRequiredFov(AimOrigin, CandRot, Aspect, T.BeAProSafeFrameTargetInnerFrac, ProFovPts, ReqFov);
	float SolvedFov = FMath::Max(ModeProFov, ReqFov);
	if (!bAllInFront || SolvedFov > MaxFov)
	{
		OutHitClampFallback = true;
		EvaluateFramingRequiredFov(AimOrigin, CandRot, Aspect, T.BeAProSafeFrameTargetInnerFrac, BallOnlyPts, ReqFov);
		SolvedFov = FMath::Clamp(FMath::Max(ModeProFov, ReqFov), MinFov, MaxFov);
	}
	else
	{
		SolvedFov = FMath::Clamp(SolvedFov, MinFov, MaxFov);
	}
	SolvedFov = FMath::Lerp(SolvedFov, MaxFov, static_cast<float>(FMath::SmoothStep(0.0, static_cast<double>(T.BeAProProScreenKeepFovRampDeg), KeepTurnDeg)));

	OutDesiredCamPos = CandPos;
	OutDesiredLookTarget = CandLook;
	OutDesiredFovDeg = SolvedFov;
}

// Pro Angled: the diagonal "northwest" view (Phase 1.4).
void AHurlPlayerCameraManager::EvaluateProAngled(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	const float Aspect = Frame.Aspect;
	const double AttackSign = Frame.AttackSign;
	const bool bIsPuckOutSetup = Frame.bIsPuckOutSetup;
	const bool bPuckOutInFlight = Frame.bPuckOutInFlight;
	const FVector& SubPlayerPos = S.PlayerPos;
	const FVector& SubBallPos = S.BallPos;
	const float SubLandingWeight = S.LandingWeight;
	const double UltrawideScale = S.UltrawideScale;
	const FHurlCameraClosenessPreset& Preset = *S.Preset;
	const double MinPitch = static_cast<double>(Preset.MinPitchDeg);
	const double MaxPitch = static_cast<double>(Preset.MaxPitchDeg);
	const double Prio = S.Prio;
	const FVector& CenterBall = S.CenterBall;
	const auto& ActiveFitPts = S.ActiveFitPts;
	const auto& BallOnlyPts = S.BallOnlyPts;
	const FVector& EffectiveCenter = S.EffectiveCenter;
	const FVector& EffectiveFocus = S.EffectiveFocus;
	const float SafeTargetInner = S.SafeTargetInner;
	const float MinFov = S.MinFov;
	const float MaxFov = S.MaxFov;
	bool& OutHitClampFallback = Out.bHitClampFallback;
	FVector& OutDesiredCamPos = Out.CamPos;
	FVector& OutDesiredLookTarget = Out.LookTarget;
	float& OutDesiredFovDeg = Out.FovDeg;

	// 1.4 Pro Angled (Default "northwest" angled view): keep diagonal angle & openness, >= 9% player height!
	const double PuckOutAngleBlend = (bIsPuckOutSetup || bPuckOutInFlight) ? 1.0 : 0.0;
	const double EffectiveYawOffsetDeg = FMath::Lerp(
		static_cast<double>(T.ProAngledYawOffsetDeg),
		static_cast<double>(T.ProAngledPuckOutYawOffsetDeg),
		PuckOutAngleBlend);
	const double YawOffsetRad = FMath::DegreesToRadians(EffectiveYawOffsetDeg);
	const FVector DiagDir2D(-AttackSign * FMath::Sin(YawOffsetRad), FMath::Cos(YawOffsetRad), 0.0);

	const double PresetDist = static_cast<double>(Preset.DistanceCm);
	const double MaxDist = FMath::Max(static_cast<double>(T.ProAngledMaxDistanceCm), PresetDist);
	const double BaseDist = FMath::Clamp(
		(PresetDist
			+ static_cast<double>(T.ProAngledSprintDistanceAddCm) * static_cast<double>(SprintBlend)
			+ static_cast<double>(T.ProAngledWideBiasDistanceAddCm) * static_cast<double>(WideFramingBlend)) * UltrawideScale,
		PresetDist * static_cast<double>(T.UltrawideMinDistanceScale),
		MaxDist);
	const double MaxHeight = FMath::Max(static_cast<double>(T.ProAngledMaxHeightCm), static_cast<double>(Preset.HeightCm));
	const double BaseHeight = FMath::Clamp(static_cast<double>(Preset.HeightCm), static_cast<double>(T.MinCameraHeightCm), MaxHeight);
	const float ModeProTightFov = FMath::Clamp(Preset.FovDeg, MinFov, MaxFov - 6.f);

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
		Pos.Z = ComputeEndStandClearZ(RefGround, Pos, T);
		return Pos;
	};

	FVector CandPos = MakeProPos(LookPt, BaseDist, BaseHeight);
	FRotator CandRot = (LookPt - CandPos).Rotation();
	CandRot.Pitch = FMath::Clamp(CandRot.Pitch, MinPitch, MaxPitch);
	CandRot.Roll = 0.0;

	float ReqFov = ModeProTightFov;
	bool bAllInFront = EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);

	const float ProPullTriggerFov = FMath::Clamp(Preset.FovDeg + T.ProAngledPullTriggerMarginDeg, ModeProTightFov, MaxFov - 4.f);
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
		CandRot.Pitch = FMath::Clamp(CandRot.Pitch, MinPitch, MaxPitch);
		CandRot.Roll = 0.0;
		bAllInFront = EvaluateFramingRequiredFov(CandPos, CandRot, Aspect, SafeTargetInner, ActiveFitPts, ReqFov);
	}

	float SolvedFov = FMath::Max(ModeProTightFov, ReqFov);
	if (!bAllInFront || SolvedFov > MaxFov)
	{
		const FVector ClampPos = MakeProPos(LookPt, MaxDist, MaxHeight);
		FRotator ClampRot = (LookPt - ClampPos).Rotation();
		ClampRot.Pitch = FMath::Clamp(ClampRot.Pitch, MinPitch, MaxPitch);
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
			CandRot.Pitch = FMath::Clamp(CandRot.Pitch, MinPitch, MaxPitch);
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

// The follow springs' per-camera rails: Broadcast and Pro Angled travel inside their X clamps, End-to-End never goes further
// behind the defending goal than its allowance.
void AHurlPlayerCameraManager::ClampViewFeedforward(const FHurlRigFrame& Frame, const FHurlCameraClosenessPreset& Preset, FVector& FeedforwardCamPos) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	if (Frame.View == EHurlingCameraView::Broadcast)
	{
		FeedforwardCamPos.X = FMath::Clamp(FeedforwardCamPos.X, -static_cast<double>(T.BroadcastRailMaxXCm), static_cast<double>(T.BroadcastRailMaxXCm));
	}
	else if (Frame.View == EHurlingCameraView::ProAngled)
	{
		FeedforwardCamPos.X = FMath::Clamp(FeedforwardCamPos.X, -static_cast<double>(T.ProAngledMaxXCm), static_cast<double>(T.ProAngledMaxXCm));
	}
	else if (Frame.View == EHurlingCameraView::EndToEnd)
	{
		const double MinCamXAlongAttack = -(GoalLine + ComputeEndToEndBehindGoalAllowance(static_cast<double>(Preset.HeightCm), T));
		if (FeedforwardCamPos.X * Frame.EndToEndAttackSign < MinCamXAlongAttack)
		{
			FeedforwardCamPos.X = Frame.EndToEndAttackSign * MinCamXAlongAttack;
		}
	}
}

// The aim's per-camera pitch band, and Broadcast's yaw lock near side-on.
void AHurlPlayerCameraManager::ResolveViewAim(const FHurlRigFrame& Frame, const FHurlCameraClosenessPreset& Preset, double& TargetYawDeg, double& MinPitch, double& MaxPitch) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	// Every camera holds its aim inside its closeness preset's pitch band.
	MinPitch = static_cast<double>(Preset.MinPitchDeg);
	MaxPitch = static_cast<double>(Preset.MaxPitchDeg);
	if (Frame.View == EHurlingCameraView::Broadcast)
	{
		// Keep Broadcast deterministically anchored near side-on (-90 deg) across midfield play,
		// only allowing wider pan when play nears the endlines beyond the rail clamp or requires ball-priority tracking.
		const double EndlinePanNeed = FMath::SmoothStep(
			static_cast<double>(T.BroadcastRailMaxXCm) - 1400.0,
			static_cast<double>(T.BroadcastRailMaxXCm),
			FMath::Abs(SmoothedLookTarget.X));
		// PT P8a: and while the gantry is still travelling its rail to the play (after a long strike), so the lens pans to the
		// play at once instead of holding wide until the rail arrives.
		const double RailMaxX = static_cast<double>(T.BroadcastRailMaxXCm);
		const double RailLag = FMath::Max(FMath::Abs(FMath::Clamp(SmoothedLookTarget.X, -RailMaxX, RailMaxX) - CurrentCamPos.X),
			FMath::Abs(FMath::Clamp(SmoothedBallPos.X, -RailMaxX, RailMaxX) - CurrentCamPos.X));
		const double RailLagPan = FMath::SmoothStep(static_cast<double>(T.BroadcastRailLagPanStartCm), static_cast<double>(T.BroadcastRailLagPanFullCm), RailLag);
		const double FreePanAlpha = FMath::Clamp(FMath::Max3(EndlinePanNeed, static_cast<double>(BallPriorityAlpha) * 0.75, RailLagPan), 0.0, 1.0);
		const double DeltaFromSide = FMath::FindDeltaAngleDegrees(BroadcastYaw, TargetYawDeg);
		const double SideLockedYaw = FMath::UnwindDegrees(BroadcastYaw + FMath::Clamp(DeltaFromSide * 0.35, -8.0, 8.0));
		TargetYawDeg = FMath::UnwindDegrees(SideLockedYaw + FMath::FindDeltaAngleDegrees(SideLockedYaw, TargetYawDeg) * FreePanAlpha);
	}
}

void AHurlPlayerCameraManager::EvaluateUnifiedMatchRig(float DeltaTime, FMinimalViewInfo& OutPOV)
{
	using namespace HurlingPractice;

	UWorld* W = GetWorld();
	UMatchCameraDirector* Director = W ? W->GetSubsystem<UMatchCameraDirector>() : nullptr;
	const UHurlCameraTuning& T = UHurlCameraTuning::GetDefault();
	const AHurlingPracticeController* PracticePC = Cast<AHurlingPracticeController>(PCOwner);
	const EHurlingCameraView ViewMode = PracticePC ? PracticePC->GetCameraView() : EHurlingCameraView::ProAngled;
	// PT P8a: the selected camera's closeness preset (saved per camera).
	const int32 ClosenessIndex = PracticePC ? PracticePC->GetCameraCloseness(ViewMode) : UHurlCameraUserSettings::Get().GetPreset(ViewMode);
	const FHurlCameraClosenessPreset& Preset = T.GetClosenessPreset(ViewMode, ClosenessIndex);
	const FHurlCameraClosenessPreset* PrevPreset = LastClosenessPreset != INDEX_NONE && LastClosenessView == static_cast<uint8>(ViewMode)
		&& LastClosenessPreset != ClosenessIndex ? &T.GetClosenessPreset(ViewMode, LastClosenessPreset) : nullptr;
	LastClosenessPreset = ClosenessIndex;
	LastClosenessView = static_cast<uint8>(ViewMode);
	// Phase 7: the Be a Pro follow cam weights the fixed hurler 1.5 against the sliotar's 1.0 in the same framing solver.
	const bool bBeAPro = ViewMode == EHurlingCameraView::BeAPro;
	const double ModeWp = static_cast<double>(bBeAPro ? T.BeAProPlayerWeight : T.ActivePlayerWeight);
	const double ModeWb = static_cast<double>(bBeAPro ? T.BeAProBallWeight : T.BallWeight);
	LastFramingWeights = FVector2D(ModeWp, ModeWb);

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

	// PT P8a: changing camera is an instant cut (owner decision), and so is the half-time change of ends, whatever the ball
	// did: End-to-End and the Pro camera turn round with the team, never with a live 180-degree swing.
	const bool bViewChanged = bRigInitialized && LastViewMode != static_cast<uint8>(ViewMode);
	const auto* MatchMode = W ? W->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	const int32 MatchHalf = MatchMode && MatchMode->IsMatch() ? MatchMode->GetMatchHalf() : 0;
	const bool bHalfChanged = bRigInitialized && MatchHalf != LastMatchHalf;
	LastMatchHalf = MatchHalf;
	// End-to-End attacks up the screen for the human's (home) team in a match, so it flips only at half-time, never on a
	// turnover or when a spectated hurler changes side.
	const double EndToEndAttackSign = MatchMode && MatchMode->IsMatch() ? MatchMode->AttackEnd(true) : AttackSign;

	const bool bHardCut = !bRigInitialized || DirOut.bRequestHardCut || bExtremeTeleport || bViewChanged || bHalfChanged;
	bRigCut |= bHardCut;
	// A closeness change frames this frame with the old preset and glides to the new one from its end; a cut takes it at once.
	if (bHardCut)
	{
		PrevPreset = nullptr;
	}
	const FHurlCameraClosenessPreset& FramePreset = PrevPreset ? *PrevPreset : Preset;
	// Be a Pro's Phase 7 bands are Normal's; the other presets scale them.
	const double ProDistScale = static_cast<double>(FramePreset.DistanceCm) / static_cast<double>(T.BeAProDistanceCm);

	// Detect active-player switch (Phase 1.2.6: blend over 0.4-0.6 s with spring, never in one frame).
	// Note: during [T - Dt, T] we step using PrevRawPlayerPos (the player active BEFORE T), and latch the switch
	// AT T so 30, 60, and 144 fps all begin blending at the exact same timestamp T (never retroactively at T - Dt).
	const bool bPlayerSwitchedThisFrame = (!bHardCut && ActivePlayer != LastActivePlayer.Get() && LastActivePlayer.IsValid());
	LastActivePlayer = ActivePlayer;

	// Detect user camera view switch.
	if (!bRigInitialized || LastViewMode != static_cast<uint8>(ViewMode))
	{
		LastViewMode = static_cast<uint8>(ViewMode);
		bProHeadingValid = false;
		bProAimRateValid = false;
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

	FHurlRigFrame Frame{T, ViewMode, bBeAPro, Aspect, AttackSign, ModeWp, ModeWb, bHardCut, EndToEndAttackSign,
		bIsPuckOutSetup, bPuckOutInFlight, bIsLiveShot, DirOut.bHoldGoalMouth, DirOut.AttackEndSign};
	// Latched at the frame-end timestamp like every discrete event: this frame frames the receiver of the pass that was in
	// the air at its start, interpolated across the frame like the active player.
	const AHurlingPlayer* ReceiverNow = nullptr;
	if (!bBeAPro && BallState && DirOut.bBallAirborne && !bPuckOutInFlight && !bIsLiveShot)
	{
		ReceiverNow = BallState->GetIntendedTarget();
		if (ReceiverNow == ActivePlayer)
		{
			ReceiverNow = nullptr;
		}
	}
	const AHurlingPlayer* FrameReceiver = bHardCut ? ReceiverNow : PrevFrameReceiver.Get();
	const FVector ReceiverEndPos = FrameReceiver ? FrameReceiver->GetVisualFocusLocation() : FVector::ZeroVector;
	const FVector ReceiverStartPos = bHardCut ? ReceiverEndPos : PrevReceiverPos;
	Frame.bFrameReceiver = FrameReceiver != nullptr;
	FVector SolveReceiverPos = ReceiverEndPos;

	// Helper: solves desired camera position, look target, and FOV for a given substep state with the selected camera's evaluator.
	// Be a Pro also reports the heading it wants (the follow cam swings to it at a bounded orbit rate between solves).
	double SolvedProHeadingYaw = 0.0;
	// Be a Pro: how far the last solve let the pro go on the vertical too (0 = the lens still holds his height).
	double SolvedProPitchDrop = 1.0;
	const auto SolveDesiredPose = [&](
		const FVector& SubPlayerPos,
		const FVector& SubBallPos,
		const FVector& SubLandingPos,
		float SubLandingWeight,
		const FVector& SubFocus,
		float SubBallPriority,
		const FHurlCameraClosenessPreset& SubPreset,
		FVector& OutDesiredCamPos,
		FVector& OutDesiredLookTarget,
		float& OutDesiredFovDeg,
		bool& OutHitClampFallback)
	{
		FHurlRigSolve S;
		S.PlayerPos = SubPlayerPos;
		S.BallPos = SubBallPos;
		S.LandingPos = SubLandingPos;
		S.LandingWeight = SubLandingWeight;
		S.Focus = SubFocus;
		S.BallPriority = SubBallPriority;
		S.Preset = &SubPreset;
		S.ReceiverPos = SolveReceiverPos;
		PrepareRigSolve(Frame, S);
		FHurlRigPose Pose;
		if (ViewMode == EHurlingCameraView::Broadcast)
		{
			EvaluateBroadcast(Frame, S, Pose);
		}
		else if (ViewMode == EHurlingCameraView::EndToEnd)
		{
			EvaluateEndToEnd(Frame, S, Pose);
		}
		else if (bBeAPro)
		{
			EvaluateBeAPro(Frame, S, Pose);
			SolvedProHeadingYaw = Pose.ProHeadingYaw;
			SolvedProPitchDrop = Pose.ProPitchDrop;
		}
		else
		{
			EvaluateProAngled(Frame, S, Pose);
		}
		OutDesiredCamPos = Pose.CamPos;
		OutDesiredLookTarget = Pose.LookTarget;
		OutDesiredFovDeg = Pose.FovDeg;
		OutHitClampFallback = Pose.bHitClampFallback;
	};

	// 3. Hard-cut initialization (frame 0 or stoppage reset) vs sub-stepped smooth update (30 / 60 / 144 fps invariant!).
	const double PrevYawDeg = FMath::UnwindDegrees(CurrentYawDeg + ClosenessOffsetYawDeg);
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
		BallPriorityAlpha = bPuckOutInFlight && !bBeAPro ? 1.f : 0.f;
		ShotFlightTrackAlpha = 0.f;
		TargetSwitchBlendRemaining = 0.f;
		ClosenessOffsetPos = FVector::ZeroVector;
		ClosenessOffsetPosVel = FVector::ZeroVector;
		ClosenessOffsetYawDeg = 0.0;
		ClosenessOffsetYawVel = 0.0;
		ClosenessOffsetPitchDeg = 0.0;
		ClosenessOffsetPitchVel = 0.0;
		ClosenessOffsetFovDeg = 0.f;
		ClosenessOffsetFovVel = 0.f;
		StrikeHeldFovDeg = 0.f;
		StrikeHoldRemainingSec = 0.f;
		bStrikeFovHeld = false;
		bStrikeFovReleasing = false;
		StrikeLeadAlpha = 0.f;
		StrikeLeadHoldRemainingSec = 0.f;
		CurrentOcclusionOffset = FVector::ZeroVector;
		CurrentOcclusionVel = FVector::ZeroVector;

		const double Wp = ModeWp;
		const double Wb = ModeWb;
		const double Wl = static_cast<double>(EffectiveLandingWeight);
		DeadZonedFocus = (SmoothedPlayerPos * Wp + SmoothedBallPos * Wb + SmoothedLandingPos * Wl) / FMath::Max(Wp + Wb + Wl, 0.01);
		ProFocusOffset = DeadZonedFocus - SmoothedPlayerPos;
		ProFlightAimAlpha = DirOut.bBallAirborne ? 1.f : 0.f;

		FVector InitCamPos, InitLook;
		float InitFov = Preset.FovDeg;
		bool bInitFallback = false;
		SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus, BallPriorityAlpha, Preset,
			InitCamPos, InitLook, InitFov, bInitFallback);
		if (bInitFallback)
		{
			BallPriorityAlpha = 1.f;
			SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus, 1.f, Preset,
				InitCamPos, InitLook, InitFov, bInitFallback);
		}
		const FVector InitOcc = bBeAPro ? ComputeWorldOcclusionOffset(SmoothedPlayerPos, InitCamPos, true)
			: ComputeWorldOcclusionOffset(InitLook, InitCamPos);
		if (bBeAPro)
		{
			ProHeadingYawDeg = SolvedProHeadingYaw;
			ProHeadingYawVelDegS = 0.0;
			bProHeadingValid = true;
		}
		ProWideAlpha = 0.f;
		bProAimRateValid = false;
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
		// Be a Pro clears static geometry between the pro and the lens; the far rigs clear it between the look target and the lens.
		const FVector TargetWorldOcc = bBeAPro
			? ComputeWorldOcclusionOffset(SmoothedPlayerPos, CurrentCamPos - CurrentOcclusionOffset, true)
			: ComputeWorldOcclusionOffset(SmoothedLookTarget, CurrentCamPos - CurrentOcclusionOffset);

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
			SolveReceiverPos = FMath::Lerp(ReceiverStartPos, ReceiverEndPos, AlphaStep);

			// 3A. Smooth visual root + 0.4-0.6 s target-switch spring (1.2.2 & 1.2.6)
			if (TargetSwitchBlendRemaining > 0.f)
			{
				TargetSwitchBlendRemaining = FMath::Max(0.f, TargetSwitchBlendRemaining - SubDtF);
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
			// Be a Pro tracks a struck ball tightly whoever struck it: the follow cam is close enough for filter lag to show.
			const double AirborneBallBlend = FMath::Max(static_cast<double>(BallPriorityAlpha) * SubStationary,
				bBeAPro && bPrevBallAirborne ? 1.0 : 0.0);
			const double BallSmoothHL = FMath::Lerp(
				AdaptiveBaseBallHL,
				static_cast<double>(T.AirborneBallHalfLifeSec),
				AirborneBallBlend);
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
			const double ModeLookAheadScale = bBeAPro ? static_cast<double>(T.BeAProLookAheadScale) : 1.0;
			const double LookAheadMag = FMath::Clamp(
				static_cast<double>(CombinedSpeed2D) * static_cast<double>(T.LookAheadTimeSec)
					* SprintScale * WideAtten * static_cast<double>(LookAheadEnableBlend) * ModeLookAheadScale,
				0.0, static_cast<double>(T.LookAheadMaxCm));
			UMatchCameraDirector::StepCriticallyDampedVector(CurrentLookAheadVec, CurrentLookAheadVel,
				SmoothedLookAheadDir * LookAheadMag, static_cast<double>(T.VelocityFilterHalfLifeSec), SubDt);

			// 3E. Weighted focus center + 4% central dead zone (1.2.7)
			// PT P8a: when a long strike is taken by a team-mate (Broadcast and End-to-End), the follow's glide from the striker to
			// the receiver hands its pull on the focus to the sliotar, so the camera stays with the catch instead of being dragged
			// back up the field by the glide. (In flight the striker stays framed: the Phase 7 framing contract.)
			const bool bLeadsLongStrikes = ViewMode == EHurlingCameraView::Broadcast || ViewMode == EHurlingCameraView::EndToEnd;
			if (bLeadsLongStrikes && bPrevBallAirborne && DirOut.bIsLongStrike)
			{
				StrikeLeadHoldRemainingSec = T.StrikeLeadHoldAfterFlightSec;
			}
			else
			{
				StrikeLeadHoldRemainingSec = FMath::Max(0.f, StrikeLeadHoldRemainingSec - SubDtF);
			}
			const bool bStrikeLead = bLeadsLongStrikes && StrikeLeadHoldRemainingSec > 0.f && !bPrevBallAirborne && TargetSwitchBlendRemaining > 0.f;
			UMatchCameraDirector::StepExpDecayFloat(StrikeLeadAlpha, bStrikeLead ? 1.f : 0.f, T.StrikeLeadHalfLifeSec, SubDtF);
			const double Wp = ModeWp * (1.0 - static_cast<double>(StrikeLeadAlpha * T.StrikeLeadPlayerFade));
			const double Wb = ModeWb;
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
			if (bFocusInFront)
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
			if (bBeAPro)
			{
				// The follow cam moves with the pro, so a screen-space dead zone would strand the focus in the world. Hold its
				// offset from him in a distance-scaled dead band instead: the heading ignores scramble jitter, not the play.
				const FVector RawOffset = RawFocus - SmoothedPlayerPos;
				const double Band = static_cast<double>(T.BeAProFocusDeadBandMinCm)
					+ static_cast<double>(T.BeAProFocusDeadBandFrac) * RawOffset.Size();
				const double Excess = FMath::Max(0.0, FVector::Dist(RawOffset, ProFocusOffset) - Band)
					/ static_cast<double>(T.BeAProFocusFeatherCm);
				const double OffsetHL = static_cast<double>(bPrevBallAirborne ? T.BeAProFocusFlightHalfLifeSec : T.BeAProFocusHalfLifeSec);
				ProFocusOffset = FMath::Lerp(ProFocusOffset, RawOffset,
					UMatchCameraDirector::ExpDecayAlpha(OffsetHL, SubDt) * FMath::SmoothStep(0.0, 1.0, Excess));
				DeadZonedFocus = SmoothedPlayerPos + ProFocusOffset;
				UMatchCameraDirector::StepExpDecayFloat(ProFlightAimAlpha, bPrevBallAirborne ? 1.f : 0.f, T.BeAProFlightAimHalfLifeSec, SubDtF);
			}

			// 3F. Analytic framing solver for the camera's closeness preset (1.3 & 1.4) + live pose ball-priority check
			FVector DesiredCamPos, DesiredLookTarget;
			float DesiredFov = CurrentFovDeg;
			bool bHitFallback = false;
			const FVector SolveCamPos = CurrentCamPos;
			SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus,
				BallPriorityAlpha, FramePreset, DesiredCamPos, DesiredLookTarget, DesiredFov, bHitFallback);
			if (bBeAPro)
			{
				if (!bProHeadingValid)
				{
					ProHeadingYawDeg = SolvedProHeadingYaw;
					ProHeadingYawVelDegS = 0.0;
					bProHeadingValid = true;
				}
				// Wide play swings the camera round faster.
				const double Wide = static_cast<double>(ProWideAlpha);
				UMatchCameraDirector::StepBoundedSpringAngleDeg(ProHeadingYawDeg, ProHeadingYawVelDegS, SolvedProHeadingYaw,
					FMath::Lerp(static_cast<double>(T.BeAProHeadingHalfLifeSec), static_cast<double>(T.BeAProWideHeadingHalfLifeSec), Wide),
					FMath::Lerp(static_cast<double>(T.BeAProMaxOrbitDegPerSec), static_cast<double>(T.BeAProWideOrbitDegPerSec), Wide),
					FMath::Lerp(static_cast<double>(T.BeAProOrbitAccelDegS2), static_cast<double>(T.BeAProWideOrbitAccelDegS2), Wide), SubDt);
			}

			// Continuous ball-priority ramp (zero binary threshold cliffs!):
			// activates smoothly when player + ball approach/exceed 55 deg from the live lens,
			// when the ball nears the safe-frame edge at max FOV (Phase 1.3),
			// or during a live shot / puck-out when the striker/keeper stays back while the ball flies downfield.
			float TargetBallPrio = 0.f;
			{
				const FVector MidPair = (SmoothedPlayerPos + SmoothedBallPos) * 0.5;
				const double PairBallPad = static_cast<double>(bBeAPro ? T.BeAProBallFramingPaddingCm : T.BallFramingPaddingCm);
				TArray<FFramingFitPoint, TInlineAllocator<3>> PairPts;
				PairPts.Add({SmoothedBallPos, PairBallPad});
				PairPts.Add({SmoothedPlayerPos, static_cast<double>(bBeAPro ? T.BeAProPlayerFramingPadCm : T.PlayerFramingHalfHeightCm)});
				// The close follow cam judges the pair from its angular centre; the far rigs look at their midpoint.
				const FRotator LiveMidRot = bBeAPro ? CenterRotationOnPoints(CurrentCamPos, PairPts) : (MidPair - CurrentCamPos).Rotation();
				float LivePairFov = 0.f;
				const bool bPairFront = EvaluateFramingRequiredFov(
					CurrentCamPos, LiveMidRot, Aspect, static_cast<double>(T.SafeFrameHardInnerFrac) - 0.02, PairPts, LivePairFov);
				const auto FovOverflowPrio = [&T](float RequiredFov) -> float
				{
					return static_cast<float>(FMath::SmoothStep(
						static_cast<double>(T.GlobalMaxFovDeg + T.LiveFovFallbackStartMarginDeg),
						static_cast<double>(T.GlobalMaxFovDeg + T.LiveFovFallbackFullMarginDeg),
						static_cast<double>(RequiredFov)));
				};
				const float PairPrio = bPairFront ? FovOverflowPrio(LivePairFov) : 1.f;
				TargetBallPrio = PairPrio;
				if (bBeAPro)
				{
					// Wide: the pair needs (nearly) more than the widest lens from here, or the orbit is far behind its heading.
					const float MaxFovDeg = T.GlobalMaxFovDeg;
					const double PairWide = !bPairFront ? 1.0 : FMath::SmoothStep(
						static_cast<double>(MaxFovDeg + T.BeAProWidePairFovStartMarginDeg),
						static_cast<double>(MaxFovDeg + T.BeAProWidePairFovFullMarginDeg), static_cast<double>(LivePairFov));
					const double OrbitWide = FMath::SmoothStep(static_cast<double>(T.BeAProWideOrbitLagStartDeg),
						static_cast<double>(T.BeAProWideOrbitLagFullDeg),
						FMath::Abs(FMath::FindDeltaAngleDegrees(ProHeadingYawDeg, SolvedProHeadingYaw)));
					UMatchCameraDirector::StepExpDecayFloat(ProWideAlpha, static_cast<float>(FMath::Max(PairWide, OrbitWide)),
						T.BeAProWideHalfLifeSec, SubDtF);
				}

				// Be a Pro: the pro's whole framing box not fitting beside the ball only squeezes the box (the first share).
				float BoxPrio = 0.f;
				if (bBeAPro)
				{
					const double BoxHalfH = static_cast<double>(T.BeAProPlayerFramingHalfHeightCm);
					const double BoxPad = static_cast<double>(T.BeAProPlayerFramingPadCm);
					TArray<FFramingFitPoint, TInlineAllocator<3>> BoxPts;
					BoxPts.Add({SmoothedBallPos, PairBallPad});
					BoxPts.Add({SmoothedPlayerPos + FVector(0.0, 0.0, BoxHalfH), BoxPad});
					BoxPts.Add({SmoothedPlayerPos - FVector(0.0, 0.0, BoxHalfH), BoxPad});
					float LiveBoxFov = 0.f;
					const bool bBoxFront = EvaluateFramingRequiredFov(CurrentCamPos, CenterRotationOnPoints(CurrentCamPos, BoxPts), Aspect,
						static_cast<double>(T.SafeFrameHardInnerFrac) - 0.02, BoxPts, LiveBoxFov);
					BoxPrio = bBoxFront ? FovOverflowPrio(LiveBoxFov) : 1.f;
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
				float EdgePrio = 0.f;
				if (!bSmoothBallFront)
				{
					TargetBallPrio = 1.f;
				}
				else if (AtMaxFovBlend > 0.01)
				{
					const double MinBallEdge = FMath::Min(
						FMath::Min(SmoothBallUV.X, 1.0 - SmoothBallUV.X),
						FMath::Min(SmoothBallUV.Y, 1.0 - SmoothBallUV.Y));
					EdgePrio = static_cast<float>((1.0 - FMath::SmoothStep(0.055, static_cast<double>(T.LiveBallEdgePriorityMarginFrac), MinBallEdge))
						* AtMaxFovBlend);
					TargetBallPrio = FMath::Max(TargetBallPrio, EdgePrio);
				}
				if (bBeAPro && bSmoothBallFront)
				{
					// The ball at the edge, or the box not fitting, squeezes the box; only the pair not fitting lets the pro go.
					const float Share = T.BeAProBallPriorityCompressShare;
					TargetBallPrio = Share * FMath::Max3(BoxPrio, EdgePrio, PairPrio) + (1.f - Share) * PairPrio;
				}
			}
			const double StationaryFactor = 1.0 - FMath::SmoothStep(
				static_cast<double>(T.StationaryStrikerMinSpeedCmS),
				static_cast<double>(T.StationaryStrikerMaxSpeedCmS),
				FilteredPlayerVel.Size2D());
			// Be a Pro keeps the pro in shot during a strike: he is not necessarily the striker, and the follow cam already looks at the play.
			const bool bStationaryShotFlight = bIsLiveShot && bPrevBallAirborne && !bBeAPro;
			// Be a Pro keeps the pro in shot on a puck-out too: it is just another ball in the air for the follow cam.
			if (bPuckOutInFlight && !bBeAPro)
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

			// Be a Pro aims quickly while the sliotar is in the air (a smooth ballistic path), and calmly when it is held or loose.
			const float AimFastBlend = FMath::Max(ShotFlightTrackAlpha,
				FMath::Max(static_cast<float>(BallPriorityAlpha * StationaryFactor), bBeAPro ? ProFlightAimAlpha : 0.f));
			double ActivePosHL = bBeAPro ? static_cast<double>(T.BeAProPositionHalfLifeSec) : FMath::Lerp(
				static_cast<double>(T.PositionHalfLifeSec),
				static_cast<double>(bPuckOutInFlight ? T.LongBallFlightPositionHalfLifeSec : T.ShotFlightPositionHalfLifeSec),
				static_cast<double>(ShotFlightTrackAlpha));
			const double FlightAimHL = static_cast<double>(bBeAPro ? T.BeAProFlightLookHalfLifeSec : T.LongBallFlightAimHalfLifeSec);
			const double ActiveLookHL = FMath::Lerp(
				static_cast<double>(bBeAPro ? T.BeAProLookHalfLifeSec : T.LookTargetHalfLifeSec),
				FlightAimHL,
				static_cast<double>(AimFastBlend));
			const double ActiveRotHL = FMath::Lerp(
				static_cast<double>(bBeAPro ? T.BeAProRotationHalfLifeSec : T.RotationHalfLifeSec),
				FlightAimHL,
				static_cast<double>(AimFastBlend));
			const double PreFilterFactor = bBeAPro ? static_cast<double>(T.BeAProPreFilterHalfLifeScale) : FMath::Lerp(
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
			// Be a Pro follows the pro himself: his smoothed root velocity, ahead by the follow lag plus the root filter's own lag.
			double FeedforwardLagSec = SpringLagSec;
			double FeedforwardGain = static_cast<double>(T.VelocityFeedforwardGain);
			if (bBeAPro)
			{
				TrackedPlayVel = SmoothedPlayerVel;
				FeedforwardLagSec += (2.0 * static_cast<double>(T.VisualRootHalfLifeSec)) / static_cast<double>(UE_LN2);
				FeedforwardGain = static_cast<double>(T.BeAProVelocityFeedforwardGain);
			}
			TrackedPlayVel.Z = 0.0;
			if (ViewMode == EHurlingCameraView::Broadcast)
			{
				// Broadcast stays strictly on its stand-side touchline rail (X-axis travel only).
				TrackedPlayVel.Y = 0.0;
			}
			FVector FeedforwardOffset = (TrackedPlayVel * (FeedforwardLagSec * FeedforwardGain))
				.GetClampedToMaxSize(static_cast<double>(T.VelocityFeedforwardMaxCm));
			if (bBeAPro)
			{
				// And the swing of its orbit round him (tangential speed of the arm), ahead by the follow lag alone.
				const FVector Arm(DesiredCamPos.X - SmoothedPlayerPos.X, DesiredCamPos.Y - SmoothedPlayerPos.Y, 0.0);
				const FVector OrbitVel = FVector::CrossProduct(FVector::UpVector, Arm) * FMath::DegreesToRadians(ProHeadingYawVelDegS);
				FeedforwardOffset = (FeedforwardOffset + (OrbitVel * SpringLagSec).GetClampedToMaxSize(static_cast<double>(T.BeAProOrbitFeedForwardMaxCm)))
					.GetClampedToMaxSize(static_cast<double>(T.VelocityFeedforwardMaxCm));
			}
			FVector FeedforwardCamPos = FinalDesiredCamPos + FeedforwardOffset;
			ClampViewFeedforward(Frame, FramePreset, FeedforwardCamPos);

			const double HeightHL = FMath::Max(ActivePosHL, static_cast<double>(T.HeightPullbackHalfLifeSec));
			const double AxisHL_X = bBeAPro ? ActivePosHL
				: (ViewMode == EHurlingCameraView::EndToEnd) ? FMath::Lerp(ActivePosHL, HeightHL, 0.48) : ActivePosHL;
			const double AxisHL_Y = bBeAPro ? ActivePosHL : HeightHL;
			const double AxisHL_Z = bBeAPro ? static_cast<double>(T.BeAProHeightHalfLifeSec) : HeightHL;
			// Be a Pro follows a sprinting hurler, so it brakes harder and only eases off right at a zero crossing.
			const double TurnBandInner = bBeAPro ? static_cast<double>(T.BeAProTurnaroundBandInnerCmS) : 45.0;
			const double TurnBandOuter = bBeAPro ? static_cast<double>(T.BeAProTurnaroundBandOuterCmS) : 180.0;
			const double ProSwingAccelAlpha = bBeAPro
				? FMath::Max(static_cast<double>(ProWideAlpha), FMath::SmoothStep(static_cast<double>(T.BeAProWideAccelRelSpeedStartCmS),
					static_cast<double>(T.BeAProWideAccelRelSpeedFullCmS), (CurrentCamVel - SmoothedPlayerVel).Size2D()))
				: 0.0;
			const double ModeMaxAccel = bBeAPro
				? FMath::Lerp(static_cast<double>(T.BeAProMaxCameraAccelCmS2), static_cast<double>(T.BeAProWideMaxCameraAccelCmS2), ProSwingAccelAlpha)
				: static_cast<double>(T.MaxCameraAccelCmS2);
			const double ModeTurnAccel = static_cast<double>(bBeAPro ? T.BeAProTurnaroundAccelCmS2
				: (ViewMode == EHurlingCameraView::EndToEnd ? T.EndToEndTurnaroundAccelCmS2 : T.TurnaroundAccelCmS2));
			const double ModeMaxSpeed = static_cast<double>(bBeAPro ? T.BeAProMaxCameraSpeedCmS : T.MaxCameraSpeedCmS);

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
					: (1.0 - FMath::SmoothStep(TurnBandInner, TurnBandOuter, FMath::Abs(PrevVel)));
				const double NormalCap = bIsPuckOutForward
					? static_cast<double>(T.PuckOutForwardAccelCmS2)
					: ModeMaxAccel;
				const double AxisMaxAccel = FMath::Lerp(NormalCap, ModeTurnAccel, NearZeroBand);

				bool bClamped = false;
				const double MaxDv = AxisMaxAccel * SubDt;
				if (FMath::Abs(RawDv) > MaxDv)
				{
					NextVel = PrevVel + FMath::Sign(RawDv) * MaxDv;
					bClamped = true;
				}
				const double MaxSpd = ModeMaxSpeed;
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
			if (CurrentCamVel.SizeSquared() > FMath::Square(ModeMaxSpeed))
			{
				CurrentCamVel = CurrentCamVel.GetClampedToMaxSize(ModeMaxSpeed);
			}
			if (bBeAPro)
			{
				// A soft leash keeps the lens inside its 10 m reach of the pro when the follow springs trail a fast swing or a
				// sprint: the excess is taken off quickly but never in one step. (Closer in, the springs back off on their own.)
				const FVector Arm(CurrentCamPos.X - SmoothedPlayerPos.X, CurrentCamPos.Y - SmoothedPlayerPos.Y, 0.0);
				const double Radius = Arm.Size();
				const double BandMax = FMath::Lerp(static_cast<double>(T.BeAProMaxDistanceCm), static_cast<double>(T.BeAProWideMaxDistanceCm),
					static_cast<double>(ProWideAlpha)) * ProDistScale;
				const double Excess = Radius - BandMax - static_cast<double>(T.BeAProBandLeashSlackCm) * ProDistScale;
				if (Excess > 0.0)
				{
					const FVector Correction = -(Arm / Radius) * (Excess
						* UMatchCameraDirector::ExpDecayAlpha(static_cast<double>(T.BeAProBandLeashHalfLifeSec), SubDt));
					CurrentCamPos += Correction;
					PreFilteredCamPos += Correction;
				}
			}

			// Aim look-target tracks fast 30 m/s strikes without physical dolly accel clamping
			// (angular acceleration is bounded cleanly on Yaw/Pitch below).
			UMatchCameraDirector::StepBoundedSpringVector(
				SmoothedLookTarget, SmoothedLookTargetVel, DesiredLookTarget,
				ActiveLookHL,
				static_cast<double>(T.MaxCameraSpeedCmS) * 2.0,
				0.0,
				SubDt);

			// Be a Pro aims straight from its solved angles (already centred from the live lens): one rotation spring, no
			// second look-target spring stacking its lag on a rising strike.
			const FRotator AimRot = bBeAPro ? (DesiredLookTarget - SolveCamPos).Rotation() : (SmoothedLookTarget - CurrentCamPos).Rotation();
			double TargetYawDeg = FMath::UnwindDegrees(static_cast<double>(AimRot.Yaw));
			double MinPitch = 0.0;
			double MaxPitch = 0.0;
			ResolveViewAim(Frame, FramePreset, TargetYawDeg, MinPitch, MaxPitch);
			const double TargetPitchDeg = FMath::Clamp(static_cast<double>(AimRot.Pitch), MinPitch, MaxPitch);

			// Be a Pro: the lens turns at the eased rate of its own solved aim yaw (the pro's run, the orbit round him and the
			// play moving across the frame never lag) and tilts with the pro's bearing as far as he is in the aim; the springs
			// settle only what is left.
			if (bBeAPro)
			{
				const double BearingPitch = static_cast<double>((SmoothedPlayerPos - CurrentCamPos).Rotation().Pitch);
				if (bProAimRateValid && SubDt > UE_KINDA_SMALL_NUMBER)
				{
					const double MaxYawRate = static_cast<double>(T.BeAProMaxYawSpeedDegPerSec);
					const double RawYawRate = FMath::Clamp(FMath::FindDeltaAngleDegrees(ProAimPrevYawDeg, TargetYawDeg) / SubDt, -MaxYawRate, MaxYawRate);
					// Critically damped, so the rate has no kinks of its own for the lens to show.
					float YawRate = static_cast<float>(ProAimYawRateDegS), YawRateVel = static_cast<float>(ProAimYawRateAccel);
					UMatchCameraDirector::StepCriticallyDampedFloat(YawRate, YawRateVel, static_cast<float>(RawYawRate), T.BeAProAimRateHalfLifeSec, SubDtF);
					ProAimYawRateDegS = YawRate;
					ProAimYawRateAccel = YawRateVel;
					CurrentYawDeg = FMath::UnwindDegrees(CurrentYawDeg + ProAimYawRateDegS * static_cast<double>(T.BeAProAimRateFeedForwardGain) * SubDt);
					CurrentPitchDeg += FMath::FindDeltaAngleDegrees(ProBearingPitchDeg, BearingPitch) * (1.0 - SolvedProPitchDrop);
				}
				else
				{
					ProAimYawRateDegS = 0.0;
					ProAimYawRateAccel = 0.0;
				}
				ProAimPrevYawDeg = TargetYawDeg;
				ProBearingPitchDeg = BearingPitch;
				bProAimRateValid = true;
			}
			UMatchCameraDirector::StepBoundedSpringAngleDeg(
				CurrentYawDeg, CurrentYawVelDegS, TargetYawDeg,
				ActiveRotHL,
				static_cast<double>(bBeAPro ? T.BeAProMaxYawSpeedDegPerSec : T.MaxYawSpeedDegPerSec),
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
				LiveGuardPts.Add({StepRawBallPos, static_cast<double>(bBeAPro ? T.BeAProBallFramingPaddingCm : T.BallFramingPaddingCm)});
				const double PrioSub = static_cast<double>(BallPriorityAlpha);
				double GuardCompress = PrioSub, GuardDrop = PrioSub;
				if (bBeAPro)
				{
					SplitProBallPriority(PrioSub, static_cast<double>(T.BeAProBallPriorityCompressShare), GuardCompress, GuardDrop);
				}
				const FVector GuardPlayerPos = FMath::Lerp(StepRawPlayerPos, StepRawBallPos, GuardDrop);
				const double GuardHalfH = static_cast<double>(bBeAPro ? T.BeAProPlayerFramingHalfHeightCm : T.PlayerFramingHalfHeightCm) * (1.0 - GuardCompress);
				const double GuardPad = (bBeAPro ? static_cast<double>(T.BeAProPlayerFramingPadCm) : 45.0) * (1.0 - GuardCompress) + 5.0;
				LiveGuardPts.Add({GuardPlayerPos + FVector(0.0, 0.0, GuardHalfH), GuardPad});
				LiveGuardPts.Add({GuardPlayerPos - FVector(0.0, 0.0, GuardHalfH), GuardPad});
				if (bBeAPro && GuardDrop > 0.01)
				{
					// The pro's height stays in while the lens has only turned its yaw to the play.
					const double KeepHalfH = static_cast<double>(T.BeAProPlayerFramingHalfHeightCm) * (1.0 - GuardCompress);
					LiveGuardPts.Add(ProVerticalStandIn({StepRawPlayerPos + FVector(0.0, 0.0, KeepHalfH), GuardPad}, SolvedProPitchDrop));
					LiveGuardPts.Add(ProVerticalStandIn({StepRawPlayerPos - FVector(0.0, 0.0, KeepHalfH), GuardPad}, SolvedProPitchDrop));
				}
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

			// PT P8a: no zoom pumping on long strikes (Broadcast and End-to-End). While the sliotar is in the air the lens may
			// widen but never narrows; once it is down the lens holds briefly, then returns to the preset on a quick spring.
			if (ViewMode == EHurlingCameraView::Broadcast || ViewMode == EHurlingCameraView::EndToEnd)
			{
				if (bPrevBallAirborne && DirOut.bIsLongStrike)
				{
					StrikeHeldFovDeg = FMath::Max(StrikeHeldFovDeg, DesiredFov);
					StrikeHoldRemainingSec = T.StrikeFovHoldAfterFlightSec;
					bStrikeFovHeld = true;
					bStrikeFovReleasing = false;
				}
				else if (bStrikeFovHeld)
				{
					StrikeHoldRemainingSec -= SubDtF;
					if (StrikeHoldRemainingSec <= 0.f)
					{
						bStrikeFovHeld = false;
						bStrikeFovReleasing = true;
						StrikeHeldFovDeg = 0.f;
						StrikeHoldRemainingSec = T.StrikeFovReleaseMaxSec;
					}
				}
				else if (bStrikeFovReleasing)
				{
					// The quick return lasts until the lens is back at the preset (or the window closes), so a frame where the
					// play asks for a little more lens does not drop it to the slow everyday zoom-in.
					StrikeHoldRemainingSec -= SubDtF;
					if (StrikeHoldRemainingSec <= 0.f || CurrentFovDeg <= Preset.FovDeg + T.StrikeFovReleaseDoneDeg)
					{
						bStrikeFovReleasing = false;
					}
				}
				if (bStrikeFovHeld)
				{
					DesiredFov = FMath::Max(DesiredFov, StrikeHeldFovDeg);
				}
			}
			const bool bStrikeRelease = bStrikeFovReleasing && DesiredFov < CurrentFovDeg;
			const float FovHL = (DesiredFov >= CurrentFovDeg) ? T.FovZoomOutHalfLifeSec
				: (bStrikeRelease ? T.StrikeFovReleaseHalfLifeSec : T.FovZoomInHalfLifeSec);
			UMatchCameraDirector::StepBoundedSpringFloat(
				CurrentFovDeg, CurrentFovVel, DesiredFov,
				FovHL, T.MaxZoomOutRateDegPerSec, bStrikeRelease ? T.StrikeFovReleaseRateDegPerSec : T.MaxZoomInRateDegPerSec, SubDtF);
			CurrentFovDeg = FMath::Clamp(CurrentFovDeg, T.GlobalMinFovDeg, T.GlobalMaxFovDeg);

			// 3I. Closeness glide: the shown lens's offset from the rig springs back to zero.
			// A critically damped spring from rest is halfway after 1.678 / omega; the springs take omega = ln 2 / HL.
			constexpr double CritDampedHalfwayOmegaT = 1.6783;
			const double GlideHL = static_cast<double>(T.ClosenessBlendHalfLifeSec) * UE_LN2 / CritDampedHalfwayOmegaT;
			UMatchCameraDirector::StepCriticallyDampedVector(ClosenessOffsetPos, ClosenessOffsetPosVel, FVector::ZeroVector, GlideHL, SubDt);
			UMatchCameraDirector::StepCriticallyDampedAngleDeg(ClosenessOffsetYawDeg, ClosenessOffsetYawVel, 0.0, GlideHL, SubDt);
			UMatchCameraDirector::StepCriticallyDampedAngleDeg(ClosenessOffsetPitchDeg, ClosenessOffsetPitchVel, 0.0, GlideHL, SubDt);
			UMatchCameraDirector::StepCriticallyDampedFloat(ClosenessOffsetFovDeg, ClosenessOffsetFovVel, 0.f, static_cast<float>(GlideHL), SubDtF);
		}

		// PT P8a: a closeness change, latched at the frame-end timestamp like every discrete event (so 30 / 60 / 144 fps glide
		// alike). The rig moves to the new preset's pose relative to where it is (its springs and lag carry on as they were),
		// and the shown lens keeps an offset back to the old look that springs to zero, halfway in ClosenessBlendHalfLifeSec: crisp,
		// never a one-frame pop.
		if (PrevPreset)
		{
			FVector OldPos, OldLook, NewPos, NewLook;
			float OldFov = CurrentFovDeg;
			float NewFov = CurrentFovDeg;
			bool bUnusedFallback = false;
			SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus,
				BallPriorityAlpha, *PrevPreset, OldPos, OldLook, OldFov, bUnusedFallback);
			SolveDesiredPose(SmoothedPlayerPos, SmoothedBallPos, SmoothedLandingPos, EffectiveLandingWeight, DeadZonedFocus,
				BallPriorityAlpha, Preset, NewPos, NewLook, NewFov, bUnusedFallback);
			const FVector DeltaPos = NewPos - OldPos;
			const FRotator OldAim = (OldLook - OldPos).Rotation();
			const FRotator NewAim = (NewLook - NewPos).Rotation();
			const double DeltaYaw = FMath::FindDeltaAngleDegrees(static_cast<double>(OldAim.Yaw), static_cast<double>(NewAim.Yaw));
			const double DeltaPitch = static_cast<double>(NewAim.Pitch - OldAim.Pitch);
			const float ShiftedFov = FMath::Clamp(CurrentFovDeg + (NewFov - OldFov), T.GlobalMinFovDeg, T.GlobalMaxFovDeg);
			const float DeltaFov = ShiftedFov - CurrentFovDeg;
			CurrentCamPos += DeltaPos;
			PreFilteredCamPos += DeltaPos;
			SmoothedLookTarget += NewLook - OldLook;
			CurrentYawDeg = FMath::UnwindDegrees(CurrentYawDeg + DeltaYaw);
			CurrentPitchDeg += DeltaPitch;
			CurrentFovDeg = ShiftedFov;
			ClosenessOffsetPos -= DeltaPos;
			ClosenessOffsetYawDeg -= DeltaYaw;
			ClosenessOffsetPitchDeg -= DeltaPitch;
			ClosenessOffsetFovDeg -= DeltaFov;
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
	PrevFrameReceiver = ReceiverNow;
	PrevReceiverPos = ReceiverNow ? ReceiverNow->GetVisualFocusLocation() : FVector::ZeroVector;

	// 4. Write final POV (strictly zero roll, FOV in [28..55] deg) and keep player camera component FOV synchronized.
	const double ShownYawDeg = FMath::UnwindDegrees(CurrentYawDeg + ClosenessOffsetYawDeg);
	OutPOV.Location = CurrentCamPos + ClosenessOffsetPos;
	OutPOV.Rotation = FRotator(static_cast<float>(CurrentPitchDeg + ClosenessOffsetPitchDeg), static_cast<float>(ShownYawDeg), 0.f);
	OutPOV.FOV = FMath::Clamp(CurrentFovDeg + ClosenessOffsetFovDeg, T.GlobalMinFovDeg, T.GlobalMaxFovDeg);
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
	const auto ScreenDirTo = [&OutPOV](const FVector& World) -> FVector2D
	{
		const FRotationMatrix RotMat(OutPOV.Rotation);
		const FVector Delta = World - OutPOV.Location;
		FVector2D ScreenDir(FVector::DotProduct(Delta, RotMat.GetScaledAxis(EAxis::Y)), -FVector::DotProduct(Delta, RotMat.GetScaledAxis(EAxis::Z)));
		if (!ScreenDir.Normalize())
		{
			ScreenDir = FVector2D(1.0, 0.0);
		}
		return ScreenDir;
	};
	// Be a Pro: when the play and the pro can't share the lens the sliotar gets the Phase 1.3 edge arrow too.
	bBallOffScreen = bBeAPro && (!bBallInFront || BallUV.X < 0.0 || BallUV.X > 1.0 || BallUV.Y < 0.0 || BallUV.Y > 1.0);
	if (bBallOffScreen)
	{
		BallOffScreenDir = ScreenDirTo(CurrRawBallPos);
	}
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
		? static_cast<float>(FMath::Abs(FMath::FindDeltaAngleDegrees(PrevYawDeg, ShownYawDeg)) / static_cast<double>(Dt))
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
