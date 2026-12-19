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
#include "HurlingGameState.h"
#include "HurlingLookSettings.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "MatchCameraSettings.h"
#include "SliotarPredictor.h"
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

	// PT P8b Pro camera: how far toward a goal line (from the centre, along X) a lens at lateral Y may sit. In front of the
	// goal mouth it stays in field of the line, out of the net; beside it, at most ProMaxBehindGoalCm behind the line (well
	// short of the ball-stop net). Feathered across the mouth's edge so it never steps.
	double ProLensMaxAlongCm(double LensY, const UHurlCameraTuning& T)
	{
		using namespace HurlingPractice;
		const double MouthHalf = PostOffset + static_cast<double>(T.ProGoalMouthMarginCm);
		const double InMouth = 1.0 - FMath::SmoothStep(MouthHalf, MouthHalf + static_cast<double>(T.ProGoalMouthFeatherCm), FMath::Abs(LensY));
		return FMath::Lerp(GoalLine + static_cast<double>(T.ProMaxBehindGoalCm), GoalLine - static_cast<double>(T.ProGoalMouthClearCm), InMouth);
	}

	// PT P8b: projects a Pro lens back inside its bounds (either goal, the touchlines, the lowest lens height).
	void ClampProLensBounds(FVector& Pos, const UHurlCameraTuning& T)
	{
		using namespace HurlingPractice;
		const double MaxY = Touchline + static_cast<double>(T.ProMaxBeyondTouchlineCm);
		Pos.Y = FMath::Clamp(Pos.Y, -MaxY, MaxY);
		const double MaxAlong = ProLensMaxAlongCm(Pos.Y, T);
		Pos.X = FMath::Clamp(Pos.X, -MaxAlong, MaxAlong);
		Pos.Z = FMath::Max(Pos.Z, static_cast<double>(T.MinCameraHeightCm));
	}

	// PT P8b: the Pro lens DistCm behind the pro along Fwd and HeightCm up, pulled in toward him where it would cross his own
	// goal line (lowering with the distance, so he keeps his place on screen), and stepping out to the side of the goal
	// mouth when it would end up on top of him.
	FVector SolveProLens(const FVector& Pro, const FVector& Fwd, double DistCm, double HeightCm, double AttackSign, const UHurlCameraTuning& T)
	{
		using namespace HurlingPractice;
		const FVector Pro2D(Pro.X, Pro.Y, 0.0);
		const double ProOwn = -Pro.X * AttackSign;
		const double FwdOwn = Fwd.X * AttackSign;
		double Dist = DistCm;
		if (FwdOwn > UE_KINDA_SMALL_NUMBER)
		{
			// The lens's lateral position moves with the pull-in, and with it the goal-mouth bound: a few passes settle it.
			constexpr int32 SolvePasses = 3;
			for (int32 Pass = 0; Pass < SolvePasses; ++Pass)
			{
				const double LensY = Pro.Y - Fwd.Y * Dist;
				Dist = FMath::Min(DistCm, FMath::Max(0.0, (ProLensMaxAlongCm(LensY, T) - ProOwn) / FwdOwn));
			}
		}
		FVector Lens = Pro2D - Fwd * Dist;
		const double MinPull = static_cast<double>(T.ProMinPullInDistCm);
		if (Dist < MinPull)
		{
			// Too close to stay behind him: step out sideways, toward the touchline on his side, to keep MinPull from him.
			const double Side = FMath::Abs(Pro.Y) > 1.0 ? FMath::Sign(Pro.Y) : 1.0;
			Lens.Y = Pro.Y + Side * FMath::Sqrt(FMath::Max(0.0, MinPull * MinPull - Dist * Dist));
			const double LensOwn = FMath::Min(ProOwn + DistCm * FMath::Max(FwdOwn, 0.0), ProLensMaxAlongCm(Lens.Y, T));
			Lens.X = -LensOwn * AttackSign;
		}
		const double Reach = FVector::Dist2D(Lens, Pro2D) / FMath::Max(DistCm, 1.0);
		Lens.Z = FMath::Min(HeightCm, FMath::Max(static_cast<double>(T.ProMinPullInHeightCm), HeightCm * Reach));
		ClampProLensBounds(Lens, T);
		return Lens;
	}

	// PT P8b: the heading the Pro lens wants: the attacking direction, swung toward the sliotar's bearing from the pro (a
	// ball behind him or at his feet fades out) and in toward the goal mouth on the wings, inside ProSwingMaxDeg; ball focus
	// (FocusAlpha) swings it onto the ball's bearing inside ProBallFocusMaxDeg.
	double ComputeProHeadingYaw(const UHurlCameraTuning& T, double AttackSign, const FVector& Pro, const FVector& Ball, double FocusAlpha, bool bPuckOutSetup)
	{
		using namespace HurlingPractice;
		const double AttackYaw = AttackSign >= 0.0 ? 0.0 : 180.0;
		const FVector ToBall(Ball.X - Pro.X, Ball.Y - Pro.Y, 0.0);
		const double BallDist = ToBall.Size();
		const double BallRel = BallDist > 1.0 ? FMath::FindDeltaAngleDegrees(AttackYaw, static_cast<double>(ToBall.Rotation().Yaw)) : 0.0;
		const double MaxSwing = static_cast<double>(T.ProSwingMaxDeg);
		double Swing = 0.0;
		if (!bPuckOutSetup)
		{
			const double InFront = 1.0 - FMath::SmoothStep(static_cast<double>(T.ProSwingBehindStartDeg), static_cast<double>(T.ProSwingBehindEndDeg), FMath::Abs(BallRel));
			const double Away = FMath::SmoothStep(static_cast<double>(T.ProSwingBallMinCm), static_cast<double>(T.ProSwingBallFullCm), BallDist);
			const double BallSwing = FMath::Clamp(BallRel, -MaxSwing, MaxSwing) * static_cast<double>(T.ProSwingBallWeight) * InFront * Away;
			const FVector ToGoal(AttackSign * GoalLine - Pro.X, -Pro.Y, 0.0);
			const double GoalRel = ToGoal.IsNearlyZero() ? 0.0 : FMath::FindDeltaAngleDegrees(AttackYaw, static_cast<double>(ToGoal.Rotation().Yaw));
			const double Wing = FMath::SmoothStep(static_cast<double>(T.ProGoalBiasStartYCm), static_cast<double>(T.ProGoalBiasFullYCm), FMath::Abs(Pro.Y));
			Swing = FMath::Clamp(BallSwing + GoalRel * static_cast<double>(T.ProGoalBiasWeight) * Wing, -MaxSwing, MaxSwing);
		}
		const double MaxFocus = static_cast<double>(T.ProBallFocusMaxDeg);
		const double FocusReach = FMath::SmoothStep(static_cast<double>(T.ProBallFocusMinCm), static_cast<double>(T.ProSwingBallMinCm), BallDist);
		const double FocusSwing = FMath::Lerp(Swing, FMath::Clamp(BallRel, -MaxFocus, MaxFocus), FocusReach);
		return FMath::UnwindDegrees(AttackYaw + FMath::Lerp(Swing, FocusSwing, FMath::Clamp(FocusAlpha, 0.0, 1.0)));
	}

	// Critically damped springs here reach halfway after 1.678 / omega; the springs take omega = ln 2 / half-life.
	constexpr double CritDampedHalfwayOmegaT = 1.6783;
	double HalfwayToSpringHalfLife(double HalfwaySec)
	{
		return HalfwaySec * UE_LN2 / CritDampedHalfwayOmegaT;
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

	// fix-visual-qa-1 V3: moves a Pro Angled lens the least it can so that it is outside both goals' posts and nets and its
	// sightline to Target passes ProAngledGoalFrameClearCm clear of every upright and crossbar (analytical: the goal frames
	// are a camera obstacle only through their ball collision, which this view ignores). A few passes settle the corrections.
	FVector ClearProAngledGoalFrames(FVector Lens, const FVector& Target, const UHurlCameraTuning& T)
	{
		using namespace HurlingPractice;
		const double Clear = static_cast<double>(T.ProAngledGoalFrameClearCm);
		if (Clear <= 0.0)
		{
			return Lens;
		}
		const double RoofZ = CrossbarHeight + CrossbarThickness;
		const double BarZ = CrossbarHeight + CrossbarThickness * 0.5;
		constexpr int32 Passes = 4;
		for (int32 Pass = 0; Pass < Passes; ++Pass)
		{
			bool bMoved = false;
			for (const double End : {-1.0, 1.0})
			{
				const double GoalX = End * GoalLine;
				// In the net (or at its mouth): over the roof.
				const double Along = Lens.X * End;
				if (Along > GoalLine - PostHalfThickness - Clear && Along < GoalLine + static_cast<double>(T.ProAngledGoalNetDepthCm) + Clear
					&& FMath::Abs(Lens.Y) < PostOffset + PostHalfThickness + Clear && Lens.Z < RoofZ + Clear)
				{
					Lens.Z = RoofZ + Clear;
					bMoved = true;
				}
				const struct { FVector A, B; bool bUpright; } Parts[] = {
					{FVector(GoalX, -PostOffset, 0.0), FVector(GoalX, -PostOffset, PostHeight), true},
					{FVector(GoalX, PostOffset, 0.0), FVector(GoalX, PostOffset, PostHeight), true},
					{FVector(GoalX, -PostOffset, BarZ), FVector(GoalX, PostOffset, BarZ), false},
				};
				for (const auto& Part : Parts)
				{
					// The lens itself beside an upright: out sideways.
					if (Part.bUpright && FMath::Abs(Lens.X - GoalX) < PostHalfThickness + Clear
						&& FMath::Abs(Lens.Y - Part.A.Y) < PostHalfThickness + Clear && Lens.Z < PostHeight + Clear)
					{
						const double Side = FMath::Abs(Lens.Y) >= PostOffset ? FMath::Sign(Part.A.Y) : -FMath::Sign(Part.A.Y);
						Lens.Y = Part.A.Y + Side * (PostHalfThickness + Clear);
						bMoved = true;
					}
					// The sightline past it: the lens moves away from the part, by the shortfall scaled up by how close to the
					// hurler the sightline passes it (a lens move shifts the sightline there by 1 - s of it).
					FVector OnSight, OnPart;
					FMath::SegmentDistToSegmentSafe(Lens, Target, Part.A, Part.B, OnSight, OnPart);
					FVector Away = OnSight - OnPart;
					if (Part.bUpright)
					{
						Away.Z = 0.0;
					}
					else
					{
						Away.Y = 0.0;
					}
					const double Dist = Away.Size();
					const double Need = (Part.bUpright ? PostHalfThickness : CrossbarThickness * 0.5) + Clear;
					if (Dist >= Need)
					{
						continue;
					}
					// Past the crossbar the lens only ever rises (never toward the ground or under the bar).
					const bool bAwayValid = Away.Normalize();
					if (!Part.bUpright)
					{
						const double Rise = bAwayValid && Away.Z > 0.0 ? Need - Dist : Need + Dist;
						const double SightLen = FMath::Max(FVector::Dist(Lens, Target), 1.0);
						const double Lever = FMath::Max(1.0 - FVector::Dist(Lens, OnSight) / SightLen, 0.05);
						Lens.Z += FMath::Min(Rise / Lever + 1.0, 600.0);
						bMoved = true;
						continue;
					}
					if (!bAwayValid)
					{
						Away = FVector(0.0, FMath::Sign(Part.A.Y), 0.0);
					}
					const double SightLen = FMath::Max(FVector::Dist(Lens, Target), 1.0);
					const double Lever = FMath::Max(1.0 - FVector::Dist(Lens, OnSight) / SightLen, 0.05);
					Lens += Away * FMath::Min((Need - Dist) / Lever + 1.0, 600.0);
					bMoved = true;
				}
			}
			if (!bMoved)
			{
				break;
			}
		}
		return Lens;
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
	/** fix-visual-qa-1 V2: how far the Pro Angled closeness hold is in (0..1): eased in while the controlled hurler is off
	 *  the ball (latched at the frame start, like every discrete event), out while he is on it. */
	double ProHoldWeight = 0.0;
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

/** A camera's solved desired pose (the Pro camera also reports the heading it wants). */
struct FHurlRigPose
{
	FVector CamPos = FVector::ZeroVector;
	FVector LookTarget = FVector::ZeroVector;
	float FovDeg = 0.f;
	bool bHitClampFallback = false;
	double ProHeadingYaw = 0.0;
	/** fix-visual-qa-1 V2: the widest the live framing guard may open the lens (0: no cap). */
	float MaxFovDeg = 0.f;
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
		if (const auto* State = W->GetGameState<AHurlingGameState>(); State && State->IsMatch())
		{
			if (auto* Replay = W->GetSubsystem<UHurlingReplaySubsystem>(); Replay && !Replay->IsPlayingReplay())
			{
				Replay->RecordFrame(DeltaTime, State->GetSliotar(), State->GetTeam(true), State->GetTeam(false));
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

bool AHurlPlayerCameraManager::IsDeadBallRigViewing() const
{
	return IsValid(DeadBallRig) && DeadBallRig->IsActiveDeadBallCamera(GetViewTarget());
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
	bProHeadingValid = false;
	ProHeadingYawVelDegS = 0.0;
	bBallFocusInput = false;
	bBallFocusLatched = false;
	BallFocusAlpha = 0.f;
	BallFocusVel = 0.f;
	ProFocusDynamics = 0.f;
	ProTrackVel = FVector::ZeroVector;
	ProRelaxRemainingSec = 0.f;
	ProRelaxAlpha = 0.f;
	ProRelaxVel = 0.f;
	ResetArrivalRing();
	bBallOffScreen = false;
	BallOffScreenDistanceCm = 0.0;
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
		// The arrival ring belongs to the live Pro camera: it never carries over a cut away.
		ResetArrivalRing();
		Super::UpdateViewTarget(OutVT, DeltaTime);
		return;
	}
	if (UWorld* W = GetWorld())
	{
		if (const auto* Replay = W->GetSubsystem<UHurlingReplaySubsystem>(); Replay && Replay->IsPlayingReplay())
		{
			bLastFrameUsedExternalCamera = true;
			ResetArrivalRing();
			Super::UpdateViewTarget(OutVT, DeltaTime);
			return;
		}
	}

	AHurlingPlayer* TargetHurler = Cast<AHurlingPlayer>(OutVT.Target);
	if (!TargetHurler)
	{
		ResetArrivalRing();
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

FVector AHurlPlayerCameraManager::ComputeWorldOcclusionOffset(const FVector& FocusPos, const FVector& DesiredCamPos, bool bStaticOnly, bool bIgnoreGoalFrames) const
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
	if (const auto* State = W->GetGameState<AHurlingGameState>())
	{
		if (const AHurlingSliotar* Ball = State->GetSliotar())
		{
			Query.AddIgnoredActor(Ball);
		}
		for (const AHurlingPlayer* P : State->GetTeam(true)) { if (IsValid(P)) { Query.AddIgnoredActor(P); } }
		for (const AHurlingPlayer* P : State->GetTeam(false)) { if (IsValid(P)) { Query.AddIgnoredActor(P); } }
		if (const AHurlingPitch* Pitch = bIgnoreGoalFrames ? State->GetPitch() : nullptr)
		{
			TInlineComponentArray<UPrimitiveComponent*> Parts(Pitch);
			for (const UPrimitiveComponent* Part : Parts)
			{
				if (Part->ComponentHasTag(HurlingPractice::GoalNetTag) || Part->ComponentHasTag(HurlingPractice::PostTag)
					|| Part->ComponentHasTag(HurlingPractice::BackstopTag))
				{
					Query.AddIgnoredComponent(Part);
				}
			}
		}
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
	// (The Pro camera never gives the sliotar priority: it frames the pro and arrows the ball.)
	const double FitCompress = Prio, FitDrop = Prio;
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

// PT P8b Pro (FIFA's Be a Pro camera): behind and above the controlled hurler, facing the opposition goal, turning only a
// limited way toward the play. The sliotar may leave the screen; the BALL arrow, the arrival ring and the radar carry it.
void AHurlPlayerCameraManager::EvaluateBeAPro(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& T = Frame.T;
	const FHurlCameraClosenessPreset& Preset = *S.Preset;
	const FVector& Pro = S.PlayerPos;
	const FVector& Ball = S.BallPos;
	const double AttackYaw = Frame.AttackSign >= 0.0 ? 0.0 : 180.0;
	const double Focus = static_cast<double>(BallFocusAlpha);
	const double Relax = static_cast<double>(ProRelaxAlpha);

	// The heading it wants (the swing spring carries the lens there between solves); a cut takes it at once.
	Out.ProHeadingYaw = ComputeProHeadingYaw(T, Frame.AttackSign, Pro, Ball, Focus, Frame.bIsPuckOutSetup);
	const double HeadingYaw = (Frame.bHardCut || !bProHeadingValid) ? Out.ProHeadingYaw : ProHeadingYawDeg;
	const FVector Fwd = FRotator(0.0, HeadingYaw, 0.0).Vector();

	// Tracking back: the pro running at the lens pushes it back ahead of him.
	const double Closing = FMath::Max(0.0, -FVector::DotProduct(ProTrackVel, Fwd));
	const double Dist = static_cast<double>(Preset.DistanceCm) + Closing * static_cast<double>(T.ProBackpedalLeadSec);
	const FVector CamPos = SolveProLens(Pro, Fwd, Dist, static_cast<double>(Preset.HeightCm), Frame.AttackSign, T);

	// Aim from the live lens (the desired pose on a cut): the heading inside its band, turned only as far as keeps the pro on
	// screen.
	const FVector AimOrigin = Frame.bHardCut ? CamPos : CurrentCamPos;
	// The aim takes the pro where he is, not where the smoothed root trails him (by its lag at his speed): this close, a
	// sprint at the lens would otherwise run him off the bottom of the frame.
	const FVector AimPro = Pro + ProTrackVel * (2.0 * static_cast<double>(T.VisualRootHalfLifeSec) / static_cast<double>(UE_LN2));
	const float Fov = FMath::Clamp(Preset.FovDeg + static_cast<float>(Relax) * T.ProStrikeRelaxFovAddDeg, T.GlobalMinFovDeg, T.GlobalMaxFovDeg);
	const double HalfTanH = FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(Fov)));
	const double HalfTanV = HalfTanH / FMath::Max(static_cast<double>(Frame.Aspect), 0.5);
	const double Band = FMath::Lerp(static_cast<double>(T.ProSwingMaxDeg), static_cast<double>(T.ProBallFocusMaxDeg), Focus);
	double Yaw = FMath::UnwindDegrees(AttackYaw + FMath::Clamp(FMath::FindDeltaAngleDegrees(AttackYaw, HeadingYaw), -Band, Band));
	const FVector ToPro = AimPro - AimOrigin;
	if (ToPro.Size2D() > static_cast<double>(T.ProMinAimDepthCm))
	{
		const double MaxOff = FMath::RadiansToDegrees(FMath::Atan(static_cast<double>(T.ProKeepOnScreenFrac) * HalfTanH));
		const double Off = FMath::FindDeltaAngleDegrees(Yaw, static_cast<double>(ToPro.Rotation().Yaw));
		if (FMath::Abs(Off) > MaxOff)
		{
			Yaw = FMath::UnwindDegrees(Yaw + Off - FMath::Sign(Off) * MaxOff);
		}
	}

	// Tilt: the pro's centre a third up from the bottom, his feet never below ProFeetMaxScreenY; a high ball in front tilts
	// the lens up as far as that allows; his own long strike relaxes it (feet up to the relaxed line, the lens wider).
	const FVector YawFwd = FRotator(0.0, Yaw, 0.0).Vector();
	const FVector YawRight = FVector::CrossProduct(FVector::UpVector, YawFwd);
	const double ProDepth = FMath::Max(FVector::DotProduct(FVector(ToPro.X, ToPro.Y, 0.0), YawFwd), static_cast<double>(T.ProMinAimDepthCm));
	const auto PitchFor = [HalfTanV](double ElevationDeg, double ScreenY)
	{
		return ElevationDeg + FMath::RadiansToDegrees(FMath::Atan((2.0 * ScreenY - 1.0) * HalfTanV));
	};
	const double CentreElev = FMath::RadiansToDegrees(FMath::Atan2(ToPro.Z, ProDepth));
	const double FeetElev = FMath::RadiansToDegrees(FMath::Atan2(ToPro.Z - CapsuleHalfHeight, ProDepth));
	const double RelaxFeetY = static_cast<double>(T.ProStrikeRelaxFeetScreenY);
	double Pitch = FMath::Lerp(PitchFor(CentreElev, static_cast<double>(T.ProScreenY)), PitchFor(FeetElev, RelaxFeetY), Relax);
	const FVector ToBall = Ball - AimOrigin;
	const double BallDepth = FVector::DotProduct(FVector(ToBall.X, ToBall.Y, 0.0), YawFwd);
	if (BallDepth > UE_KINDA_SMALL_NUMBER)
	{
		const double Lateral = FMath::Abs(FVector::DotProduct(ToBall, YawRight)) / (BallDepth * HalfTanH);
		const double InView = (1.0 - FMath::SmoothStep(static_cast<double>(T.ProBallTiltEdgeFrac), 1.0, Lateral))
			* FMath::SmoothStep(static_cast<double>(T.ProMinAimDepthCm), static_cast<double>(T.ProMinPullInDistCm), BallDepth);
		const double BallNeed = PitchFor(FMath::RadiansToDegrees(FMath::Atan2(ToBall.Z, BallDepth)), static_cast<double>(T.ProBallTopScreenY));
		Pitch = FMath::Max(Pitch, FMath::Lerp(Pitch, BallNeed, InView));
	}
	Pitch = FMath::Clamp(Pitch, static_cast<double>(Preset.MinPitchDeg), static_cast<double>(Preset.MaxPitchDeg));
	Pitch = FMath::Min(Pitch, PitchFor(FeetElev, FMath::Lerp(static_cast<double>(T.ProFeetMaxScreenY), RelaxFeetY, Relax)));

	const FRotator Rot(Pitch, Yaw, 0.0);
	Out.CamPos = CamPos;
	Out.LookTarget = AimOrigin + Rot.Vector() * (ToPro.Size() + static_cast<double>(T.BeAProLookDepthPastProCm));
	Out.FovDeg = Fov;
	Out.bHitClampFallback = false;
}

// Pro Angled: the diagonal "northwest" view (Phase 1.4). fix-visual-qa-1 V2: the closeness presets keep their order and
// spacing in the same play. The widest preset frames the play as it always has; each closer one may widen to keep the
// sliotar only while it still shows the controlled hurler ProAngledHoldStepRatio times as tall as the next wider preset
// does here (and Very Close ProAngledHoldSpanRatio times Very Wide); a sliotar that no longer fits gets the BALL arrow.
void AHurlPlayerCameraManager::EvaluateProAngled(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const
{
	const UHurlCameraTuning& T = Frame.T;
	const TArray<FHurlCameraClosenessPreset>& Presets = T.ProAngledPresets;
	const int32 Index = Presets.IndexOfByPredicate([&S](const FHurlCameraClosenessPreset& P) { return &P == S.Preset; });
	double Floor = 0.0;
	const double HoldWeight = FMath::Clamp(Frame.ProHoldWeight, 0.0, 1.0);
	if (HoldWeight > 0.0 && Index != INDEX_NONE && Index < Presets.Num() - 1 && T.ProAngledHoldStepRatio > 0.f)
	{
		FHurlRigSolve Wider = S;
		double Next = 0.0;
		double Widest = 0.0;
		const auto FloorFor = [&](int32 Preset)
		{
			return FMath::Max(static_cast<double>(T.ProAngledHoldStepRatio) * Next,
				Preset == 0 ? static_cast<double>(T.ProAngledHoldSpanRatio) * Widest : 0.0);
		};
		for (int32 Preset = Presets.Num() - 1; Preset > Index; --Preset)
		{
			Wider.Preset = &Presets[Preset];
			FHurlRigPose WiderPose;
			Next = SolveProAngledPreset(Frame, Wider, Preset == Presets.Num() - 1 ? 0.0 : FloorFor(Preset), WiderPose);
			if (Preset == Presets.Num() - 1)
			{
				Widest = Next;
			}
		}
		Floor = FloorFor(Index);
	}
	SolveProAngledPreset(Frame, S, Floor, Out);
}

double AHurlPlayerCameraManager::SolveProAngledPreset(const FHurlRigFrame& Frame, const FHurlRigSolve& S, double FloorHeight, FHurlRigPose& Out) const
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

	// fix-visual-qa-1 V2: the closeness holds off the ball (see EvaluateProAngled). Past the floor the pose eases back toward
	// the preset's own shot of the hurler (the same lens, centred on him), and a sliotar left out gets the BALL edge arrow.
	const FVector Feet = SubPlayerPos - FVector(0.0, 0.0, CapsuleHalfHeight);
	// How tall a pose shows him, faded out over the last FrameFadeUV of the screen to its edge (0 out of the shot: a lens past
	// him toward the ball has him behind it), so the presets' floors follow him continuously off the edge of a wider shot.
	constexpr double FrameFadeUV = 0.1;
	constexpr double SafeEdgeUV = 0.1;
	const auto ProjectHurler = [&](const FVector& Pos, const FVector& Look, float Fov, FRotator& OutRot, FVector2D& OutUV)
	{
		OutRot = (Look - Pos).Rotation();
		OutRot.Pitch = FMath::Clamp(OutRot.Pitch, MinPitch, MaxPitch);
		OutRot.Roll = 0.0;
		return ProjectWorldToNormalizedScreen(SubPlayerPos, Pos, OutRot, Fov, Aspect, OutUV);
	};
	const auto ShownHeight = [&](const FVector& Pos, const FVector& Look, float Fov)
	{
		FRotator Rot;
		FVector2D UV;
		if (!ProjectHurler(Pos, Look, Fov, Rot, UV))
		{
			return 0.0;
		}
		const double Inside = FMath::Min(FMath::Min(UV.X, 1.0 - UV.X), FMath::Min(UV.Y, 1.0 - UV.Y));
		return FMath::SmoothStep(0.0, FrameFadeUV, Inside)
			* static_cast<double>(HurlCameraMetrics::ComputePlayerScreenHeightFrac(Feet, CapsuleHalfHeight * 2.0, Pos, Rot, Fov, Aspect));
	};
	if (FloorHeight > 0.0)
	{
		const FVector OwnLook(SubPlayerPos.X, SubPlayerPos.Y,
			FMath::Clamp(SubPlayerPos.Z, static_cast<double>(T.LookTargetMinZCm), static_cast<double>(T.LookTargetMaxZCm)));
		const FVector OwnPos = MakeProPos(OwnLook, BaseDist, BaseHeight);
		// How far a blend toward the framed pose keeps the hold: his height over the floor (log) and his clearance of the
		// safe-frame edge, whichever is shorter (>= 0 holds). Continuous in the play, so the held pose moves smoothly and the
		// same at any frame rate.
		const auto Margin = [&](double Alpha)
		{
			const FVector Pos = FMath::Lerp(OwnPos, CandPos, Alpha);
			const FVector Look = FMath::Lerp(OwnLook, LookPt, Alpha);
			const float Fov = FMath::Lerp(ModeProTightFov, SolvedFov, static_cast<float>(Alpha));
			FRotator Rot;
			FVector2D UV;
			if (!ProjectHurler(Pos, Look, Fov, Rot, UV))
			{
				return -1.0;
			}
			const double EdgeClear = (FMath::Min(FMath::Min(UV.X, 1.0 - UV.X), FMath::Min(UV.Y, 1.0 - UV.Y)) - SafeEdgeUV) * 4.0;
			const double HeightClear = FMath::Loge(FMath::Max(ShownHeight(Pos, Look, Fov), 1e-5) / FloorHeight);
			return FMath::Min(EdgeClear, HeightClear);
		};
		double Lo = 1.0;
		const double MarginAtFramed = Margin(1.0);
		if (MarginAtFramed < 0.0)
		{
			// Illinois regula falsi from the own shot (0, held) to the framed pose (1, not held): the blend where the margin
			// reaches 0, approached from the held side.
			double A = 0.0;
			double B = 1.0;
			double MA = Margin(0.0);
			double MB = MarginAtFramed;
			Lo = 0.0;
			if (MA > 0.0)
			{
				constexpr int32 Iterations = 12;
				int32 Side = 0;
				for (int32 Step = 0; Step < Iterations; ++Step)
				{
					const double X = FMath::Clamp(A + MA * (B - A) / FMath::Max(MA - MB, 1e-9), A, B);
					const double MX = Margin(X);
					if (MX >= 0.0)
					{
						A = X;
						MA = MX;
						if (Side == -1)
						{
							MB *= 0.5;
						}
						Side = -1;
					}
					else
					{
						B = X;
						MB = MX;
						if (Side == 1)
						{
							MA *= 0.5;
						}
						Side = 1;
					}
				}
				Lo = A;
			}
		}		// The live framing guard may open the lens only as far as keeps him above the floor (the held pose's lens).
		const FVector HeldPos = FMath::Lerp(OwnPos, CandPos, Lo);
		const FVector HeldLook = FMath::Lerp(OwnLook, LookPt, Lo);
		const float HeldFov = FMath::Lerp(ModeProTightFov, SolvedFov, static_cast<float>(Lo));
		const double Kept = ShownHeight(HeldPos, HeldLook, HeldFov);
		const double HalfTan = FMath::Tan(FMath::DegreesToRadians(0.5 * static_cast<double>(HeldFov))) * FMath::Max(Kept / FloorHeight, 1.0);
		Out.MaxFovDeg = static_cast<float>(FMath::RadiansToDegrees(2.0 * FMath::Atan(HalfTan)));
		// The hold eases in and out with its weight: the pose blends from the framed one (weight 0) to the held one.
		const double Blend = FMath::Lerp(1.0, Lo, FMath::Clamp(Frame.ProHoldWeight, 0.0, 1.0));
		CandPos = FMath::Lerp(OwnPos, CandPos, Blend);
		LookPt = FMath::Lerp(OwnLook, LookPt, Blend);
		SolvedFov = FMath::Lerp(ModeProTightFov, SolvedFov, static_cast<float>(Blend));
	}
	const double Shown = ShownHeight(CandPos, LookPt, SolvedFov);

	// fix-visual-qa-1 V3: no upright or crossbar between the lens and the controlled hurler, and the lens out of the posts
	// and nets; the minimum height and the terrace and end-stand clearance hold on either side of it (it only lifts the
	// lens over the bar, and steps it sideways past an upright).
	const FVector ClearRef(LookPt.X, FMath::Max(SubPlayerPos.Y, SubBallPos.Y), 0.0);
	const auto KeepAboveStadium = [&](FVector& Pos)
	{
		Pos.Z = FMath::Max(Pos.Z, static_cast<double>(T.MinCameraHeightCm));
		Pos.Z = FMath::Max(Pos.Z, ComputeNearTerraceClearZ(ClearRef, Pos, T));
		Pos.Z = ComputeEndStandClearZ(ClearRef, Pos, T);
	};
	FVector Cleared = ClearProAngledGoalFrames(CandPos, SubPlayerPos, T);
	if (!Cleared.Equals(CandPos, 0.01))
	{
		KeepAboveStadium(Cleared);
		Cleared = ClearProAngledGoalFrames(Cleared, SubPlayerPos, T);
	}
	CandPos = Cleared;

	OutDesiredCamPos = CandPos;
	OutDesiredLookTarget = LookPt;
	OutDesiredFovDeg = SolvedFov;
	return Shown;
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
	else if (Frame.View == EHurlingCameraView::BeAPro)
	{
		// PT P8b: the Pro lens never heads for the goal mouth, the net or past the ball-stop net.
		ClampProLensBounds(FeedforwardCamPos, T);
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

void AHurlPlayerCameraManager::ResetArrivalRing()
{
	ArrivalRing = FHurlArrivalRing();
	bArrivalArmed = false;
	ArrivalKeyStart = FVector::ZeroVector;
	ArrivalKeyVel = FVector::ZeroVector;
	ArrivalReceiver.Reset();
	ArrivalElapsedSec = 0.f;
	ArrivalTotalSec = 0.f;
}

// PT P8b: the arrival ring for a pass to the controlled hurler struck from off screen: the catch point at chest height on
// the sliotar's predicted flight, its radius shrinking with the time left. It clears on the catch, a deflection (a new
// prediction), a bounce, or a change of receiver.
void AHurlPlayerCameraManager::UpdateArrivalRing(const FMatchCameraDirectorOutput& DirOut, const USliotarStateComponent* BallState,
	const AHurlingPlayer* ActivePlayer, bool bBallOnScreen, float Dt, const FVector& BallPos, bool bPuckOutInFlight)
{
	const UHurlCameraTuning& T = UHurlCameraTuning::GetDefault();
	if (!BallState || !ActivePlayer || bPuckOutInFlight)
	{
		bArrivalArmed = false;
	}
	else
	{
		const FSliotarFlightPrediction& Pred = BallState->GetPrediction();
		const bool bToHim = DirOut.bBallAirborne && Pred.bValid && BallState->GetIntendedTarget() == ActivePlayer;
		const bool bSameFlight = Pred.StartPosition.Equals(ArrivalKeyStart, 1.0) && Pred.StartVelocity.Equals(ArrivalKeyVel, 1.0);
		if (bArrivalArmed)
		{
			ArrivalElapsedSec += Dt;
			const bool bBounced = BallPos.Z < static_cast<double>(T.ProArrivalBounceZCm);
			if (!bToHim || !bSameFlight || ArrivalReceiver.Get() != ActivePlayer || bBounced || ArrivalElapsedSec >= ArrivalTotalSec)
			{
				bArrivalArmed = false;
			}
		}
		if (!bArrivalArmed && bToHim && !bSameFlight)
		{
			ArrivalKeyStart = Pred.StartPosition;
			ArrivalKeyVel = Pred.StartVelocity;
			ArrivalReceiver = ActivePlayer;
			// The flight prediction's own wind and gravity (the match's, at the strike), brought down to chest height.
			FSliotarPredictorParams Params = BallState->GetPredictionParams();
			Params.CatchHeightCm = static_cast<double>(T.ProArrivalCatchHeightCm);
			const FSliotarFlightPrediction Chest = FSliotarPredictor::Simulate(Pred.StartPosition, Pred.StartVelocity, 0.0, Params);
			ArrivalTotalSec = Chest.TimeToCatchLanding;
			// Armed mid-flight (the Pro camera chosen while the pass is in the air): the time already flown is the total less
			// the sliotar's own time to go, flown on from where it is now with the same wind and gravity. Its velocity tells the
			// rising half of a lob from the falling one, which can pass through the same point.
			const FSliotarFlightPrediction ToGo = FSliotarPredictor::Simulate(BallPos, BallState->GetCachedVelocity(), 0.0, Params);
			// Already below the catch height on the way down: nothing left to show.
			ArrivalElapsedSec = ToGo.bHasCatchLanding ? FMath::Max(0.f, ArrivalTotalSec - ToGo.TimeToCatchLanding) : ArrivalTotalSec;
			ArrivalRing.CatchPoint = Chest.CatchLandingPoint;
			// A sliotar already this low has bounced: the flight it was struck on is over.
			const bool bBounced = BallPos.Z < static_cast<double>(T.ProArrivalBounceZCm);
			bArrivalArmed = Chest.bHasCatchLanding && ArrivalTotalSec - ArrivalElapsedSec > UE_KINDA_SMALL_NUMBER && !bBallOnScreen
				&& !bBounced;
		}
	}
	ArrivalRing.bVisible = bArrivalArmed;
	if (bArrivalArmed)
	{
		ArrivalRing.TimeLeftSec = FMath::Max(0.f, ArrivalTotalSec - ArrivalElapsedSec);
		ArrivalRing.RadiusAlpha = ArrivalRing.TimeLeftSec / ArrivalTotalSec;
		ArrivalRing.RadiusCm = FMath::Lerp(T.ProArrivalRingMinRadiusCm, T.ProArrivalRingMaxRadiusCm, ArrivalRing.RadiusAlpha);
	}
	else
	{
		ArrivalRing.TimeLeftSec = 0.f;
		ArrivalRing.RadiusAlpha = 0.f;
		ArrivalRing.RadiusCm = 0.f;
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
	// PT P8b: the Pro camera frames the controlled hurler with the shared weights (no Phase 7 1.5 : 1.0 weighting); it never
	// gives the sliotar priority.
	const bool bBeAPro = ViewMode == EHurlingCameraView::BeAPro;
	const double ModeWp = static_cast<double>(T.ActivePlayerWeight);
	const double ModeWb = static_cast<double>(T.BallWeight);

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
	const auto* MatchState = W ? W->GetGameState<AHurlingGameState>() : nullptr;
	const int32 MatchHalf = MatchState && MatchState->IsMatch() ? MatchState->GetMatchHalf() : 0;
	const bool bHalfChanged = bRigInitialized && MatchHalf != LastMatchHalf;
	LastMatchHalf = MatchHalf;
	// End-to-End attacks up the screen for the human's (home) team in a match, so it flips only at half-time, never on a
	// turnover or when a spectated hurler changes side.
	const double EndToEndAttackSign = MatchState && MatchState->IsMatch() ? MatchState->AttackEnd(true) : AttackSign;

	// PT P8b: in the Pro camera a switch to a hurler far from the last one (team play) is a clean cut, detected from the raw
	// jump before anything blends; nearer switches keep the Phase 1.2.6 blend, as on every other camera.
	const bool bProSwitchCut = bBeAPro && bRigInitialized && bHasPrevRawInputs && LastActivePlayer.IsValid()
		&& ActivePlayer != LastActivePlayer.Get()
		&& FVector::Dist2D(CurrRawPlayerPos, PrevRawPlayerPos) > static_cast<double>(T.ProSwitchCutDistanceCm);

	const bool bHardCut = !bRigInitialized || DirOut.bRequestHardCut || bExtremeTeleport || bViewChanged || bHalfChanged || bProSwitchCut;
	bRigCut |= bHardCut;
	// A closeness change frames this frame with the old preset and glides to the new one from its end; a cut takes it at once.
	if (bHardCut)
	{
		PrevPreset = nullptr;
	}
	const FHurlCameraClosenessPreset& FramePreset = PrevPreset ? *PrevPreset : Preset;

	// Detect active-player switch (Phase 1.2.6: blend over 0.4-0.6 s with spring, never in one frame).
	// Note: during [T - Dt, T] we step using PrevRawPlayerPos (the player active BEFORE T), and latch the switch
	// AT T so 30, 60, and 144 fps all begin blending at the exact same timestamp T (never retroactively at T - Dt).
	const bool bPlayerSwitchedThisFrame = (!bHardCut && ActivePlayer != LastActivePlayer.Get() && LastActivePlayer.IsValid());
	LastActivePlayer = ActivePlayer;

	// Detect user camera view switch (PT P8b: ball focus never carries over to another camera).
	if (!bRigInitialized || LastViewMode != static_cast<uint8>(ViewMode))
	{
		LastViewMode = static_cast<uint8>(ViewMode);
		bProHeadingValid = false;
		bBallFocusLatched = false;
		BallFocusAlpha = 0.f;
		BallFocusVel = 0.f;
		ProFocusDynamics = 0.f;
	}
	if (!bBeAPro)
	{
		bBallFocusInput = false;
		bBallFocusLatched = false;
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
	// fix-visual-qa-1 V2: the controlled hurler is off the ball when it is not his, not coming to him and not one he just
	// played (his own strike in the air, or his loose ball while it is near him or freshly loose). Latched at the frame-end
	// timestamp like every discrete event: this frame eases the Pro Angled hold toward the state at its start.
	bool bOffTheBallNow = ActivePlayer && BallState && BallState->GetOwnerPlayer() != ActivePlayer
		&& BallState->GetIntendedTarget() != ActivePlayer;
	if (bOffTheBallNow && BallState->GetLastTouchPlayer() == ActivePlayer)
	{
		const ESliotarAuthState AuthState = BallState->GetBallState();
		const bool bLoose = AuthState == ESliotarAuthState::Loose || AuthState == ESliotarAuthState::Contested;
		const bool bNear = FVector::Dist2D(CurrRawBallPos, CurrRawPlayerPos) <= static_cast<double>(T.ProAngledOwnBallRangeCm);
		const bool bFresh = W && W->GetTimeSeconds() - BallState->GetLastStateChangeTime() <= static_cast<double>(T.ProAngledOwnLooseGraceSec);
		bOffTheBallNow = bLoose && !bNear && !bFresh;
	}
	const bool bFrameOffTheBall = bHardCut ? bOffTheBallNow : bPrevHurlerOffTheBall;
	if (bHardCut)
	{
		ProAngledHoldWeight = bFrameOffTheBall ? 1.0 : 0.0;
	}
	Frame.ProHoldWeight = ProAngledHoldWeight * (1.0 - FMath::SmoothStep(static_cast<double>(T.ProAngledHoldExtremeStartCm),
		static_cast<double>(FMath::Max(T.ProAngledHoldExtremeFullCm, T.ProAngledHoldExtremeStartCm + 1.f)),
		FVector::Dist2D(bHardCut ? CurrRawPlayerPos : SmoothedPlayerPos, bHardCut ? CurrRawBallPos : SmoothedBallPos)));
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
	// The Pro camera also reports the heading it wants (its swing spring carries the lens there between solves).
	double SolvedProHeadingYaw = 0.0;
	float SolvedMaxFov = 0.f;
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
		}
		else
		{
			EvaluateProAngled(Frame, S, Pose);
		}
		OutDesiredCamPos = Pose.CamPos;
		OutDesiredLookTarget = Pose.LookTarget;
		OutDesiredFovDeg = Pose.FovDeg;
		OutHitClampFallback = Pose.bHitClampFallback;
		SolvedMaxFov = Pose.MaxFovDeg;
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
		ProRelaxRemainingSec = 0.f;
		ProRelaxAlpha = 0.f;
		ProRelaxVel = 0.f;
		ProTrackVel = FVector::ZeroVector;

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
			: ComputeWorldOcclusionOffset(InitLook, InitCamPos, false, ViewMode == EHurlingCameraView::ProAngled);
		if (bBeAPro)
		{
			ProHeadingYawDeg = SolvedProHeadingYaw;
			ProHeadingTargetYawDeg = SolvedProHeadingYaw;
			ProHeadingYawVelDegS = 0.0;
			bProHeadingValid = true;
		}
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
			: ComputeWorldOcclusionOffset(SmoothedLookTarget, CurrentCamPos - CurrentOcclusionOffset, false, ViewMode == EHurlingCameraView::ProAngled);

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
				// PT P8b, inside the substeps so 30 / 60 / 144 fps match: ball focus eases in while R3 is held (latched at the last
				// frame end) and back out on release; the pro's own long strike relaxes the framing while it is in the air.
				const bool bFocus = bBallFocusLatched;
				UMatchCameraDirector::StepCriticallyDampedFloat(BallFocusAlpha, BallFocusVel, bFocus ? 1.f : 0.f,
					static_cast<float>(HalfwayToSpringHalfLife(static_cast<double>(bFocus ? T.ProBallFocusInHalfLifeSec : T.ProBallFocusOutHalfLifeSec))), SubDtF);
				BallFocusAlpha = FMath::Clamp(BallFocusAlpha, 0.f, 1.f);
				// The focus's quick swing dynamics stay on after release until the heading is back inside its band, so the
				// view comes back as briskly as it went.
				const double ProAttackYaw = AttackSign >= 0.0 ? 0.0 : 180.0;
				const double Band = static_cast<double>(T.ProSwingMaxDeg);
				if (BallFocusAlpha >= ProFocusDynamics)
				{
					ProFocusDynamics = BallFocusAlpha;
				}
				else if (FMath::Abs(FMath::FindDeltaAngleDegrees(ProAttackYaw, ProHeadingYawDeg)) <= Band
					&& FMath::Abs(FMath::FindDeltaAngleDegrees(ProAttackYaw, CurrentYawDeg)) <= Band)
				{
					UMatchCameraDirector::StepExpDecayFloat(ProFocusDynamics, BallFocusAlpha, T.ProBallFocusOutHalfLifeSec, SubDtF);
				}
				// The pro's velocity the follow leads with: his smoothed root's, but while a team-play switch blends the smoothed
				// root across the gap the filtered raw velocity (the glide is not the hurler running).
				const double SwitchVelAlpha = FMath::SmoothStep(0.0, 0.25, static_cast<double>(TargetSwitchBlendRemaining));
				ProTrackVel = FMath::Lerp(SmoothedPlayerVel, FilteredPlayerVel, SwitchVelAlpha);
				ProTrackVel.Z = 0.0;
				ProRelaxRemainingSec = bPrevBallAirborne ? FMath::Max(0.f, ProRelaxRemainingSec - SubDtF) : 0.f;
				UMatchCameraDirector::StepCriticallyDampedFloat(ProRelaxAlpha, ProRelaxVel, ProRelaxRemainingSec > 0.f ? 1.f : 0.f,
					static_cast<float>(HalfwayToSpringHalfLife(static_cast<double>(T.ProStrikeRelaxBlendHalfLifeSec))), SubDtF);
				ProRelaxAlpha = FMath::Clamp(ProRelaxAlpha, 0.f, 1.f);
			}

			// 3F. Analytic framing solver for the camera's closeness preset (1.3 & 1.4) + live pose ball-priority check
			// fix-visual-qa-1 V2: the Pro Angled hold eases linearly in time (the same at any frame rate).
			ProAngledHoldWeight = FMath::Clamp(ProAngledHoldWeight + (bFrameOffTheBall ? SubDt : -SubDt)
				/ FMath::Max(static_cast<double>(T.ProAngledHoldBlendSec), 1e-3), 0.0, 1.0);
			// Phase 1.3: past ProAngledHoldExtremeStartCm of separation the hold hands over to the extreme-separation fallback
			// (the sliotar framed, the hurler's arrow), continuously in the smoothed separation.
			const double ProExtreme = FMath::SmoothStep(static_cast<double>(T.ProAngledHoldExtremeStartCm),
				static_cast<double>(FMath::Max(T.ProAngledHoldExtremeFullCm, T.ProAngledHoldExtremeStartCm + 1.f)), FVector::Dist2D(SmoothedPlayerPos, SmoothedBallPos));
			const double ProHoldNow = ProAngledHoldWeight * (1.0 - ProExtreme);
			Frame.ProHoldWeight = ProHoldNow;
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
				// The swing ("Speed"): halfway to a new heading in ProSwingHalfLifeSec, at a bounded rate; ball focus swings faster.
				ProHeadingTargetYawDeg = SolvedProHeadingYaw;
				const double Focus = static_cast<double>(ProFocusDynamics);
				UMatchCameraDirector::StepBoundedSpringAngleDeg(ProHeadingYawDeg, ProHeadingYawVelDegS, SolvedProHeadingYaw,
					HalfwayToSpringHalfLife(FMath::Lerp(static_cast<double>(T.ProSwingHalfLifeSec), static_cast<double>(T.ProBallFocusSwingHalfLifeSec), Focus)),
					FMath::Lerp(static_cast<double>(T.ProSwingMaxRateDegS), static_cast<double>(T.ProBallFocusMaxRateDegS), Focus),
					FMath::Lerp(static_cast<double>(T.ProSwingAccelDegS2), static_cast<double>(T.ProBallFocusAccelDegS2), Focus), SubDt);
			}

			// Continuous ball-priority ramp (zero binary threshold cliffs!):
			// activates smoothly when player + ball approach/exceed 55 deg from the live lens,
			// when the ball nears the safe-frame edge at max FOV (Phase 1.3),
			// or during a live shot / puck-out when the striker/keeper stays back while the ball flies downfield.
			// PT P8b: the Pro camera never hands the sliotar priority (shots and puck-outs included): it frames the pro, and the
			// BALL arrow, the arrival ring and the radar carry the play it does not show.
			float TargetBallPrio = 0.f;
			if (!bBeAPro)
			{
				const FVector MidPair = (SmoothedPlayerPos + SmoothedBallPos) * 0.5;
				TArray<FFramingFitPoint, TInlineAllocator<3>> PairPts;
				PairPts.Add({SmoothedBallPos, static_cast<double>(T.BallFramingPaddingCm)});
				PairPts.Add({SmoothedPlayerPos, static_cast<double>(T.PlayerFramingHalfHeightCm)});
				float LivePairFov = 0.f;
				const bool bPairFront = EvaluateFramingRequiredFov(
					CurrentCamPos, (MidPair - CurrentCamPos).Rotation(), Aspect, static_cast<double>(T.SafeFrameHardInnerFrac) - 0.02, PairPts, LivePairFov);
				TargetBallPrio = bPairFront ? static_cast<float>(FMath::SmoothStep(
					static_cast<double>(T.GlobalMaxFovDeg + T.LiveFovFallbackStartMarginDeg),
					static_cast<double>(T.GlobalMaxFovDeg + T.LiveFovFallbackFullMarginDeg),
					static_cast<double>(LivePairFov))) : 1.f;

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
					const float EdgePrio = static_cast<float>((1.0 - FMath::SmoothStep(0.055, static_cast<double>(T.LiveBallEdgePriorityMarginFrac), MinBallEdge))
						* AtMaxFovBlend);
					TargetBallPrio = FMath::Max(TargetBallPrio, EdgePrio);
				}
				if (ViewMode == EHurlingCameraView::ProAngled)
				{
					// fix-visual-qa-1 V2: off the ball Pro Angled keeps the hurler and points the BALL arrow at a sliotar it
					// cannot show (the extreme-separation fallback aside).
					TargetBallPrio *= static_cast<float>(1.0 - ProHoldNow);
				}
			}
			const double StationaryFactor = 1.0 - FMath::SmoothStep(
				static_cast<double>(T.StationaryStrikerMinSpeedCmS),
				static_cast<double>(T.StationaryStrikerMaxSpeedCmS),
				FilteredPlayerVel.Size2D());
			const bool bStationaryShotFlight = bIsLiveShot && bPrevBallAirborne && !bBeAPro;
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

			const float AimFastBlend = FMath::Max(ShotFlightTrackAlpha, static_cast<float>(BallPriorityAlpha * StationaryFactor));
			double ActivePosHL = bBeAPro ? static_cast<double>(T.BeAProPositionHalfLifeSec) : FMath::Lerp(
				static_cast<double>(T.PositionHalfLifeSec),
				static_cast<double>(bPuckOutInFlight ? T.LongBallFlightPositionHalfLifeSec : T.ShotFlightPositionHalfLifeSec),
				static_cast<double>(ShotFlightTrackAlpha));
			// The Pro lens aims straight from its solved angles on one short rotation spring (its heading is already a spring).
			const double FlightAimHL = static_cast<double>(T.LongBallFlightAimHalfLifeSec);
			const double ActiveLookHL = bBeAPro ? static_cast<double>(T.ProAimHalfLifeSec) : FMath::Lerp(
				static_cast<double>(T.LookTargetHalfLifeSec),
				FlightAimHL,
				static_cast<double>(AimFastBlend));
			const double ActiveRotHL = bBeAPro ? static_cast<double>(T.ProAimHalfLifeSec) : FMath::Lerp(
				static_cast<double>(T.RotationHalfLifeSec),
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
			// The Pro camera follows the pro himself: his smoothed root velocity, ahead by the follow lag plus the root filter's own lag.
			double FeedforwardLagSec = SpringLagSec;
			double FeedforwardGain = static_cast<double>(T.VelocityFeedforwardGain);
			if (bBeAPro)
			{
				TrackedPlayVel = ProTrackVel;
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
				// And the swing round him (tangential speed of the arm), ahead by the follow lag alone.
				const FVector Arm(DesiredCamPos.X - SmoothedPlayerPos.X, DesiredCamPos.Y - SmoothedPlayerPos.Y, 0.0);
				const FVector OrbitVel = FVector::CrossProduct(FVector::UpVector, Arm) * FMath::DegreesToRadians(ProHeadingYawVelDegS);
				FeedforwardOffset = (FeedforwardOffset + (OrbitVel * SpringLagSec).GetClampedToMaxSize(static_cast<double>(T.BeAProOrbitFeedForwardMaxCm)))
					.GetClampedToMaxSize(static_cast<double>(T.VelocityFeedforwardMaxCm));
			}
			FVector FeedforwardCamPos = FinalDesiredCamPos + FeedforwardOffset;
			if (bBeAPro)
			{
				// Tracking back: the follow's target never lets the pro close inside ProMinDistanceFrac of the preset's distance
				// (or of the pulled-in lens's) along the heading, so the springs back the lens off ahead of him.
				const FVector Heading = FRotator(0.0, ProHeadingYawDeg, 0.0).Vector();
				const FVector DesiredToPro(SmoothedPlayerPos.X - DesiredCamPos.X, SmoothedPlayerPos.Y - DesiredCamPos.Y, 0.0);
				const double MinAlong = FMath::Min(static_cast<double>(FramePreset.DistanceCm * T.ProMinDistanceFrac), FVector::DotProduct(DesiredToPro, Heading));
				const FVector TargetToPro(SmoothedPlayerPos.X - FeedforwardCamPos.X, SmoothedPlayerPos.Y - FeedforwardCamPos.Y, 0.0);
				FeedforwardCamPos -= Heading * FMath::Max(0.0, MinAlong - FVector::DotProduct(TargetToPro, Heading));
			}
			ClampViewFeedforward(Frame, FramePreset, FeedforwardCamPos);

			const double HeightHL = FMath::Max(ActivePosHL, static_cast<double>(T.HeightPullbackHalfLifeSec));
			const double AxisHL_X = bBeAPro ? ActivePosHL
				: (ViewMode == EHurlingCameraView::EndToEnd) ? FMath::Lerp(ActivePosHL, HeightHL, 0.48) : ActivePosHL;
			const double AxisHL_Y = bBeAPro ? ActivePosHL : HeightHL;
			const double AxisHL_Z = bBeAPro ? static_cast<double>(T.BeAProHeightHalfLifeSec) : HeightHL;
			// The Pro camera follows a sprinting hurler, so it brakes harder and only eases off right at a zero crossing.
			const double TurnBandInner = bBeAPro ? static_cast<double>(T.BeAProTurnaroundBandInnerCmS) : 45.0;
			const double TurnBandOuter = bBeAPro ? static_cast<double>(T.BeAProTurnaroundBandOuterCmS) : 180.0;
			// The Pro lens may brake and catch up harder while it is moving fast relative to the pro (a sprint cut back at it),
			// so it can always stop where it should instead of letting him run into it.
			const double ProCatchUp = bBeAPro ? FMath::SmoothStep(static_cast<double>(T.ProCatchUpRelSpeedStartCmS),
				static_cast<double>(T.ProCatchUpRelSpeedFullCmS), (CurrentCamVel - ProTrackVel).Size2D()) : 0.0;
			const double ModeMaxAccel = bBeAPro
				? FMath::Lerp(static_cast<double>(T.BeAProMaxCameraAccelCmS2), static_cast<double>(T.ProCatchUpAccelCmS2), ProCatchUp)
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

			StepAxisPreAndCam(PreFilteredCamPos.X, PreFilteredCamVel.X, CurrentCamPos.X, CurrentCamVel.X, FeedforwardCamPos.X, AxisHL_X, bPuckOutInFlight && !bBeAPro);
			StepAxisPreAndCam(PreFilteredCamPos.Y, PreFilteredCamVel.Y, CurrentCamPos.Y, CurrentCamVel.Y, FeedforwardCamPos.Y, AxisHL_Y, false);
			StepAxisPreAndCam(PreFilteredCamPos.Z, PreFilteredCamVel.Z, CurrentCamPos.Z, CurrentCamVel.Z, FeedforwardCamPos.Z, AxisHL_Z, false);
			if (CurrentCamVel.SizeSquared() > FMath::Square(ModeMaxSpeed))
			{
				CurrentCamVel = CurrentCamVel.GetClampedToMaxSize(ModeMaxSpeed);
			}
			if (bBeAPro)
			{
				// Last resort if the springs still trail a sprint at the lens: a gentle leash keeps him at least
				// ProLeashDistanceFrac of the preset's distance in front of it. Then the lens is held inside its bounds (out of
				// the goal mouth and net, short of the ball-stop net, near the touchlines).
				const FVector Heading = FRotator(0.0, ProHeadingYawDeg, 0.0).Vector();
				const FVector ToPro(SmoothedPlayerPos.X - CurrentCamPos.X, SmoothedPlayerPos.Y - CurrentCamPos.Y, 0.0);
				const FVector DesiredToPro(SmoothedPlayerPos.X - DesiredCamPos.X, SmoothedPlayerPos.Y - DesiredCamPos.Y, 0.0);
				const double MinAlong = FMath::Min(static_cast<double>(FramePreset.DistanceCm * T.ProLeashDistanceFrac),
					FVector::DotProduct(DesiredToPro, Heading));
				const double Shortfall = MinAlong - FVector::DotProduct(ToPro, Heading);
				if (Shortfall > 0.0)
				{
					const FVector Correction = -Heading * (Shortfall
						* UMatchCameraDirector::ExpDecayAlpha(static_cast<double>(T.ProMinDistanceHalfLifeSec), SubDt));
					CurrentCamPos += Correction;
					PreFilteredCamPos += Correction;
				}
				ClampProLensBounds(CurrentCamPos, T);
				ClampProLensBounds(PreFilteredCamPos, T);
			}

			// Aim look-target tracks fast 30 m/s strikes without physical dolly accel clamping
			// (angular acceleration is bounded cleanly on Yaw/Pitch below).
			UMatchCameraDirector::StepBoundedSpringVector(
				SmoothedLookTarget, SmoothedLookTargetVel, DesiredLookTarget,
				ActiveLookHL,
				static_cast<double>(T.MaxCameraSpeedCmS) * 2.0,
				0.0,
				SubDt);

			// The Pro camera aims straight from its solved angles (already from the live lens): one rotation spring, no second
			// look-target spring stacking its lag, its yaw rate capped at ProMaxYawRateDegS (faster only for ball focus).
			const FRotator AimRot = bBeAPro ? (DesiredLookTarget - SolveCamPos).Rotation() : (SmoothedLookTarget - CurrentCamPos).Rotation();
			double TargetYawDeg = FMath::UnwindDegrees(static_cast<double>(AimRot.Yaw));
			double MinPitch = 0.0;
			double MaxPitch = 0.0;
			ResolveViewAim(Frame, FramePreset, TargetYawDeg, MinPitch, MaxPitch);
			const double TargetPitchDeg = FMath::Clamp(static_cast<double>(AimRot.Pitch), MinPitch, MaxPitch);
			const double YawSpeedCap = bBeAPro
				? FMath::Lerp(static_cast<double>(T.ProMaxYawRateDegS), static_cast<double>(T.ProBallFocusMaxRateDegS), static_cast<double>(ProFocusDynamics))
				: static_cast<double>(T.MaxYawSpeedDegPerSec);
			const double YawAccelCap = bBeAPro
				? FMath::Lerp(static_cast<double>(T.MaxAngularAccelDegS2), static_cast<double>(T.ProBallFocusAccelDegS2), static_cast<double>(ProFocusDynamics))
				: static_cast<double>(T.MaxAngularAccelDegS2);
			UMatchCameraDirector::StepBoundedSpringAngleDeg(
				CurrentYawDeg, CurrentYawVelDegS, TargetYawDeg,
				ActiveRotHL,
				YawSpeedCap,
				YawAccelCap,
				SubDt);
			// The Pro lens tilts on its own quicker spring, so a sprint at the lens never runs the pro off the bottom of the frame.
			UMatchCameraDirector::StepBoundedSpringAngleDeg(
				CurrentPitchDeg, CurrentPitchVelDegS, TargetPitchDeg,
				bBeAPro ? static_cast<double>(T.ProTiltHalfLifeSec) : ActiveRotHL,
				static_cast<double>(bBeAPro ? T.ProMaxTiltRateDegS : T.MaxPitchSpeedDegPerSec),
				static_cast<double>(bBeAPro ? T.ProTiltAccelDegS2 : T.MaxAngularAccelDegS2),
				SubDt);

			// Keep live ball (+ continuously weighted player + approaching shot uprights) inside safe frame via smooth FOV!
			// (Not the Pro camera: its lens is the preset's, the sliotar may leave it.)
			if (!bBeAPro)
			{
				const FRotator LiveRot(CurrentPitchDeg, CurrentYawDeg, 0.0);
				TArray<FFramingFitPoint, TInlineAllocator<8>> LiveGuardPts;
				LiveGuardPts.Add({StepRawBallPos, static_cast<double>(T.BallFramingPaddingCm)});
				const double GuardDrop = static_cast<double>(BallPriorityAlpha);
				const FVector GuardPlayerPos = FMath::Lerp(StepRawPlayerPos, StepRawBallPos, GuardDrop);
				const double GuardHalfH = static_cast<double>(T.PlayerFramingHalfHeightCm) * (1.0 - GuardDrop);
				const double GuardPad = 45.0 * (1.0 - GuardDrop) + 5.0;
				LiveGuardPts.Add({GuardPlayerPos + FVector(0.0, 0.0, GuardHalfH), GuardPad});
				LiveGuardPts.Add({GuardPlayerPos - FVector(0.0, 0.0, GuardHalfH), GuardPad});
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
				if (SolvedMaxFov > 0.f)
				{
					// fix-visual-qa-1 V2: Pro Angled keeps its closeness: the guard opens the lens for the sliotar only up to the
					// hold's limit (beyond it the BALL arrow takes over), but always as far as keeps the hurler himself in frame.
					const double HalfH = static_cast<double>(T.PlayerFramingHalfHeightCm);
					const FFramingFitPoint HurlerPts[] = {
						{StepRawPlayerPos + FVector(0.0, 0.0, HalfH), 50.0},
						{StepRawPlayerPos - FVector(0.0, 0.0, HalfH), 50.0},
					};
					float HurlerReqFov = DesiredFov;
					EvaluateFramingRequiredFov(CurrentCamPos, LiveRot, Aspect, static_cast<double>(T.SafeFrameHardInnerFrac) - 0.16, HurlerPts, HurlerReqFov);
					const float HeldReqFov = FMath::Max(HurlerReqFov, FMath::Min(LiveReqFov, FMath::Max(SolvedMaxFov, DesiredFov)));
					LiveReqFov = FMath::Lerp(LiveReqFov, HeldReqFov, static_cast<float>(ProHoldNow));
				}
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
			if (bBeAPro)
			{
				// The Pro lens is the preset's (eased already: the strike relaxation and the closeness glide are springs).
				CurrentFovDeg = DesiredFov;
				CurrentFovVel = 0.f;
			}
			else
			{
				UMatchCameraDirector::StepBoundedSpringFloat(
					CurrentFovDeg, CurrentFovVel, DesiredFov,
					FovHL, T.MaxZoomOutRateDegPerSec, bStrikeRelease ? T.StrikeFovReleaseRateDegPerSec : T.MaxZoomInRateDegPerSec, SubDtF);
			}
			CurrentFovDeg = FMath::Clamp(CurrentFovDeg, T.GlobalMinFovDeg, T.GlobalMaxFovDeg);

			// 3I. Closeness glide: the shown lens's offset from the rig springs back to zero.
			// A critically damped spring from rest is halfway after 1.678 / omega; the springs take omega = ln 2 / HL.
			const double GlideHL = HalfwayToSpringHalfLife(static_cast<double>(T.ClosenessBlendHalfLifeSec));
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
			// PT P8b: the pro's own long strike relaxes the Pro camera's framing while it is in the air (up to ProStrikeRelaxSec).
			if (bBeAPro && DirOut.PredictedFlightDistCm >= T.ProStrikeRelaxMinCarryCm && BallState && ActivePlayer
				&& BallState->GetLastTouchPlayer() == ActivePlayer)
			{
				ProRelaxRemainingSec = T.ProStrikeRelaxSec;
			}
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
	bPrevHurlerOffTheBall = bOffTheBallNow;
	PrevReceiverPos = ReceiverNow ? ReceiverNow->GetVisualFocusLocation() : FVector::ZeroVector;
	// PT P8b: R3 ball focus is read by the next frame's substeps (latched at this frame-end timestamp).
	bBallFocusLatched = bBeAPro && bBallFocusInput;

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
	// PT P8b Pro camera (and Pro Angled, whose closeness holds off the ball): the sliotar off screen (or at its very edge) gets
	// the BALL edge arrow with its distance.
	const double ArrowEdge = static_cast<double>(T.ProBallArrowEdgeFrac);
	bBallOffScreen = (bBeAPro || ViewMode == EHurlingCameraView::ProAngled) && (!bBallInFront || BallUV.X < ArrowEdge || BallUV.X > 1.0 - ArrowEdge || BallUV.Y < ArrowEdge || BallUV.Y > 1.0 - ArrowEdge);
	BallOffScreenDistanceCm = 0.0;
	if (bBallOffScreen)
	{
		BallOffScreenDir = ScreenDirTo(CurrRawBallPos);
		BallOffScreenDistanceCm = FVector::Dist2D(CurrRawBallPos, CurrRawPlayerPos);
	}
	if (bBeAPro)
	{
		UpdateArrivalRing(DirOut, BallState, ActivePlayer, !bBallOffScreen, Dt, CurrRawBallPos, bPuckOutInFlight);
	}
	else
	{
		// Off the Pro camera nothing is latched, so choosing Pro while a pass is in the air arms the ring for it.
		ResetArrivalRing();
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
