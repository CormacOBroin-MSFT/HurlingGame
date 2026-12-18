#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraActor.h"
#include "CineCameraActor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlCameraMetrics.h"
#include "HurlCameraTuning.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingHUD.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "MatchCameraDirector.h"
#include "Misc/AutomationTest.h"
#include "SliotarPredictor.h"
#include "SliotarStateComponent.h"

// PT P8b: the FIFA-style Pro camera (HurlingGame.PT.Camera.Pro.*). Every test drives the real camera manager frame by frame
// on scripted play (the hurlers and the sliotar placed each frame, the sliotar's state events fired at their times), except
// NoSetPieceHijack, which plays restarts through the match, and RadarOrientation, which checks the radar's pure mapping.
//
// Built with HURL_PT8B_LEGACY_RED 1 these tests compile against 41aa178 (the Phase 7 follow cam in the Pro slot): the same
// scenarios run on its Pro camera, and checks that need an API 41aa178 lacks (ball focus, the arrival ring, the arrow's
// distance, the radar mapping, the swing spring) report a failure. The spec values the tests hold the camera to are the
// plan's (owner decisions of 17 Dec 2026), so both builds are judged by the same bars.
#ifndef HURL_PT8B_LEGACY_RED
#define HURL_PT8B_LEGACY_RED 0
#endif

namespace HurlP8bPro
{
	using namespace HurlingPractice;

	/** Plan spec: the Pro camera faces the opposition goal, swinging at most this far toward the play (deg). */
	constexpr double P8bProSwingMaxDeg = 35.0;
	/** Ball focus swings the view onto the sliotar inside this (deg). */
	constexpr double P8bProFocusMaxDeg = 70.0;
	/** Slack on the yaw bands for the lens's spring and frame quantisation (deg). */
	constexpr double P8bProYawTolDeg = 0.75;
	/** The lens never turns faster than this outside ball focus (deg/s), and no more than this in one frame (deg): a switch
	 *  under 25 m at 30 fps. */
	constexpr double P8bProYawRateCapDegS = 60.0;
	constexpr double P8bProYawStepMaxDeg = 2.0;
	/** The swing reaches halfway to a new heading in the tuned half-life (s), within this share of it. */
	constexpr double P8bProSwingHalfwaySec = 0.45;
	constexpr double P8bProSwingHalfwayTolFrac = 0.2;
	/** Tracking back at a sprint: the pro never closes inside this share of the preset's distance along the attack. */
	constexpr double P8bProSprintCmS = 750.0;
	constexpr double P8bProTrackBackMinFrac = 0.7;
	/** Team play: a switch further than this is a cut (cm). */
	constexpr double P8bProSwitchCutCm = 2500.0;
	/** The pro's own long strike: the lens may open by at most this (deg), the pro's feet sit no lower than this on screen,
	 *  for about this long (s); then it settles back to the preset within this (deg). */
	constexpr double P8bProRelaxFovAddDeg = 5.0;
	constexpr double P8bProRelaxFeetMaxY = 0.92;
	constexpr double P8bProRelaxSec = 2.0;
	constexpr double P8bProRelaxSettleSlackSec = 0.8;
	constexpr double P8bProRelaxSettleFovDeg = 0.5;
	/** Ball focus: reaches the ball's bearing (clamped) within this (s) to this tolerance (deg); returns inside the swing band
	 *  within this after release (s). */
	constexpr double P8bProFocusReachSec = 1.0;
	constexpr double P8bProFocusTolDeg = 5.0;
	constexpr double P8bProFocusReturnSec = 0.6;
	/** Own goal: the lens stays this far in front of the ball-stop net (cm, the stadium clearance margin). */
	constexpr double P8bProBackstopClearCm = 100.0;
	constexpr double P8bProBackstopX = 7875.0;
	constexpr int32 P8bProFrameRates[] = {30, 60, 144};
	constexpr int32 P8bProPresetCount = 5;
	constexpr double P8bProZ = CapsuleHalfHeight + 2.0;

	UWorld* P8bFindWorld()
	{
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (UWorld* W = Ctx.World(); W && W->IsGameWorld() && W->HasBegunPlay())
			{
				return W;
			}
		}
		return nullptr;
	}

	struct FP8bRig
	{
		AHurlingPracticeController* PC = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlPlayerCameraManager* CamMgr = nullptr;
		UMatchCameraDirector* Director = nullptr;
		AHurlingSliotar* Ball = nullptr;
		USliotarStateComponent* State = nullptr;
		AHurlingPlayer* Pro = nullptr;
		AHurlingPlayer* Mate = nullptr;
		AHurlingPlayer* Mate2 = nullptr;
		AHurlingPlayer* Keeper = nullptr;
		AHurlingPlayer* Rival = nullptr;
		double Attack = 1.0;
	};

	bool P8bGetRig(FAutomationTestBase& Test, FP8bRig& Out)
	{
		UWorld* W = P8bFindWorld();
		Out.PC = W ? W->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
		Out.Mode = W ? W->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		Out.CamMgr = Out.PC ? Cast<AHurlPlayerCameraManager>(Out.PC->PlayerCameraManager) : nullptr;
		Out.Director = W ? W->GetSubsystem<UMatchCameraDirector>() : nullptr;
		Out.Ball = Out.Mode ? Out.Mode->GetSliotar() : nullptr;
		Out.State = Out.Ball ? Out.Ball->GetStateComponent() : nullptr;
		if (Out.Mode && Out.PC && Out.Mode->GetMatchTeam(true).Num() < 11)
		{
			Out.Mode->SetDrill(*Out.PC, EPracticeDrill::Match);
		}
		const auto& Home = Out.Mode ? Out.Mode->GetMatchTeam(true) : TArray<TObjectPtr<AHurlingPlayer>>();
		const auto& Away = Out.Mode ? Out.Mode->GetMatchTeam(false) : TArray<TObjectPtr<AHurlingPlayer>>();
		Out.Pro = Home.Num() > 10 ? Home[10].Get() : nullptr;
		Out.Mate = Home.Num() > 7 ? Home[7].Get() : nullptr;
		Out.Mate2 = Home.Num() > 4 ? Home[4].Get() : nullptr;
		Out.Keeper = Home.Num() > 0 ? Home[0].Get() : nullptr;
		Out.Rival = Away.Num() > 5 ? Away[5].Get() : nullptr;
		Out.Attack = Out.Pro && Out.Pro->AttackEnd() < 0.0 ? -1.0 : 1.0;
		return Test.TestTrue(TEXT("Pro camera rig: world, controller, camera manager, director, sliotar and the hurlers"),
			Out.PC && Out.CamMgr && Out.Director && Out.Ball && Out.State && Out.Pro && Out.Mate && Out.Mate2 && Out.Keeper && Out.Rival);
	}

	/** A point in the pro's attacking frame: Along toward the goal he attacks (cm from the centre spot), Lateral across. */
	FVector P8bAt(const FP8bRig& Rig, double Along, double Lateral, double Z = P8bProZ)
	{
		return FVector(Rig.Attack * Along, Lateral, Z);
	}

	double P8bAttackYaw(const FP8bRig& Rig)
	{
		return Rig.Attack >= 0.0 ? 0.0 : 180.0;
	}

	void P8bPlace(AHurlingPlayer& Player, const FVector& Pos, const FVector& Vel = FVector::ZeroVector)
	{
		Player.SetActorLocation(Pos, false, nullptr, ETeleportType::TeleportPhysics);
		if (auto* Move = Player.GetCharacterMovement())
		{
			Move->Velocity = Vel;
		}
	}

	void P8bPlaceBall(FP8bRig& Rig, const FVector& Pos, const FVector& Vel, float Dt)
	{
		Rig.Ball->SetActorLocation(Pos, false, nullptr, ETeleportType::TeleportPhysics);
		Rig.State->UpdatePostPhysicsState(Pos, Vel, Dt);
	}

	/** Puts the camera on Subject (the Pro camera at Preset) with the sliotar at BallPos held by Holder (or loose) and cuts. */
	void P8bStage(FP8bRig& Rig, AHurlingPlayer& Subject, int32 Preset, const FVector& BallPos, AHurlingPlayer* Holder, float Dt,
		EHurlingCameraView View = EHurlingCameraView::BeAPro)
	{
		Rig.PC->SetCameraView(View);
		Rig.PC->SetCameraCloseness(View, Preset);
		Rig.PC->SelectHurler(Subject, false);
		Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
		Rig.Director->BindToSliotar(Rig.Ball);
		Rig.State->ResetState();
		if (Holder)
		{
			Rig.State->NotifyPossessionGained(Holder, true);
		}
		else
		{
			Rig.State->NotifyLoose(BallPos, nullptr);
		}
		Rig.State->UpdatePostPhysicsState(BallPos, FVector::ZeroVector, Dt);
		Rig.Director->ResetDirector(true);
		Rig.CamMgr->ResetCameraRig();
	}

	/** The sliotar's flight (gravity, quadratic drag, damping) at 1/1440 s, as the match's physics and the predictor fly it. */
	void P8bBallistic(const FVector& Origin, const FVector& Vel0, double ElapsedSec, FVector& OutPos, FVector& OutVel)
	{
		constexpr double SubDt = 1.0 / 1440.0;
		const int32 Steps = FMath::Max(0, FMath::RoundToInt(ElapsedSec / SubDt));
		FVector Pos = Origin;
		FVector Vel = Vel0;
		for (int32 I = 0; I < Steps; ++I)
		{
			const double Speed = Vel.Size();
			const FVector Drag = Speed > 1e-3 ? (-FSliotarPredictor::DefaultQuadraticDragCm * Speed * Vel) : FVector::ZeroVector;
			Vel += (FVector(0.0, 0.0, -980.0) + Drag - 0.015 * Vel) * SubDt;
			Pos += Vel * SubDt;
			if (Pos.Z < BallRadius)
			{
				Pos.Z = BallRadius;
				Vel.Z = FMath::Abs(Vel.Z) * 0.48;
				Vel.X *= 0.85;
				Vel.Y *= 0.85;
			}
		}
		OutPos = Pos;
		OutVel = Vel;
	}

	/** The sliotar's flight with the match's wind and gravity (as the ball's physics flies it) at 1/1440 s, no bounce. */
	void P8bWindyFlight(const FVector& Origin, const FVector& Vel0, const FVector& Wind, double GravityZ, double ElapsedSec,
		FVector& OutPos, FVector& OutVel)
	{
		constexpr double SubDt = 1.0 / 1440.0;
		const int32 Steps = FMath::Max(0, FMath::RoundToInt(ElapsedSec / SubDt));
		FVector Pos = Origin;
		FVector Vel = Vel0;
		for (int32 I = 0; I < Steps; ++I)
		{
			const double Speed = Vel.Size();
			const FVector Drag = Speed > 1e-3 ? (-FSliotarPredictor::DefaultQuadraticDragCm * Speed * Vel) : FVector::ZeroVector;
			Vel += (FVector(0.0, 0.0, GravityZ) + Wind + Drag - 0.015 * Vel) * SubDt;
			Pos += Vel * SubDt;
		}
		OutPos = Pos;
		OutVel = Vel;
	}

	/** Where (and when) that flight first comes down through ChestZ. False if it never does inside 5 s. */
	bool P8bChestCrossing(const FVector& Origin, const FVector& Vel0, const FVector& Wind, double GravityZ, double ChestZ,
		FVector& OutAt, double& OutSec)
	{
		constexpr double SubDt = 1.0 / 1440.0;
		FVector Pos = Origin;
		FVector Vel = Vel0;
		for (int32 I = 1; I <= FMath::RoundToInt(5.0 / SubDt); ++I)
		{
			const FVector Prev = Pos;
			const double Speed = Vel.Size();
			const FVector Drag = Speed > 1e-3 ? (-FSliotarPredictor::DefaultQuadraticDragCm * Speed * Vel) : FVector::ZeroVector;
			Vel += (FVector(0.0, 0.0, GravityZ) + Wind + Drag - 0.015 * Vel) * SubDt;
			Pos += Vel * SubDt;
			if (Vel.Z < 0.0 && Prev.Z >= ChestZ && Pos.Z < ChestZ)
			{
				const double Alpha = (Prev.Z - ChestZ) / FMath::Max(Prev.Z - Pos.Z, 1e-9);
				OutAt = FMath::Lerp(Prev, Pos, Alpha);
				OutSec = (I - 1 + Alpha) * SubDt;
				return true;
			}
		}
		return false;
	}

	struct FP8bSample
	{
		double TimeSec = 0.0;
		float Dt = 0.f;
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		float FovDeg = 0.f;
		float Aspect = 16.f / 9.f;
		bool bCut = false;
		FVector2D ProUV = FVector2D::ZeroVector;
		bool bProFront = false;
		FVector2D FeetUV = FVector2D::ZeroVector;
		bool bFeetFront = false;
		FVector2D BallUV = FVector2D::ZeroVector;
		bool bBallFront = false;
		bool bArrow = false;
		FVector ProPos = FVector::ZeroVector;
		FVector BallPos = FVector::ZeroVector;

		bool ProOnScreen() const { return bProFront && ProUV.X >= 0.0 && ProUV.X <= 1.0 && ProUV.Y >= 0.0 && ProUV.Y <= 1.0; }
		bool BallOnScreen() const { return bBallFront && BallUV.X >= 0.0 && BallUV.X <= 1.0 && BallUV.Y >= 0.0 && BallUV.Y <= 1.0; }
	};

	/** Ticks the camera one frame and records what it shows of Subject and the sliotar. */
	FP8bSample P8bTick(FP8bRig& Rig, const AHurlingPlayer& Subject, double T, float Dt, bool bForceCut = false)
	{
		Rig.PC->UpdateCameraManager(Dt);
		const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
		FP8bSample S;
		S.TimeSec = T;
		S.Dt = Dt;
		S.Location = POV.Location;
		S.Rotation = POV.Rotation;
		S.FovDeg = POV.FOV;
		S.Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : Rig.CamMgr->ResolveViewportAspectRatio();
		S.bCut = bForceCut || Rig.CamMgr->bGameCameraCutThisFrame || Rig.CamMgr->DidRigCut();
		S.ProPos = Subject.GetActorLocation();
		S.BallPos = Rig.Ball->GetActorLocation();
		S.bProFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(S.ProPos, S.Location, S.Rotation, S.FovDeg, S.Aspect, S.ProUV);
		S.bFeetFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(S.ProPos - FVector(0.0, 0.0, CapsuleHalfHeight),
			S.Location, S.Rotation, S.FovDeg, S.Aspect, S.FeetUV);
		S.bBallFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(S.BallPos, S.Location, S.Rotation, S.FovDeg, S.Aspect, S.BallUV);
		S.bArrow = Rig.CamMgr->IsBallOffScreen();
		return S;
	}

	double P8bYawOff(const FP8bRig& Rig, const FP8bSample& S)
	{
		return FMath::FindDeltaAngleDegrees(P8bAttackYaw(Rig), static_cast<double>(S.Rotation.Yaw));
	}

	/** The worst yaw off the attacking direction over the non-cut samples (deg), and how many leave the band. */
	double P8bWorstYawOff(const FP8bRig& Rig, const TArray<FP8bSample>& Samples, double Band, int32& OutOutside)
	{
		double Worst = 0.0;
		OutOutside = 0;
		for (const FP8bSample& S : Samples)
		{
			if (S.bCut)
			{
				continue;
			}
			const double Off = FMath::Abs(P8bYawOff(Rig, S));
			Worst = FMath::Max(Worst, Off);
			OutOutside += Off > Band + P8bProYawTolDeg ? 1 : 0;
		}
		return Worst;
	}

	/** The fastest the shown yaw turned between non-cut frames (deg/s) and the largest single-frame step (deg). */
	void P8bYawRates(const TArray<FP8bSample>& Samples, double& OutMaxRate, double& OutMaxStep)
	{
		OutMaxRate = 0.0;
		OutMaxStep = 0.0;
		for (int32 I = 1; I < Samples.Num(); ++I)
		{
			if (Samples[I].bCut || Samples[I - 1].bCut)
			{
				continue;
			}
			const double Step = FMath::Abs(FMath::FindDeltaAngleDegrees(static_cast<double>(Samples[I - 1].Rotation.Yaw), static_cast<double>(Samples[I].Rotation.Yaw)));
			OutMaxStep = FMath::Max(OutMaxStep, Step);
			OutMaxRate = FMath::Max(OutMaxRate, Step / FMath::Max(static_cast<double>(Samples[I].Dt), 1e-4));
		}
	}

	FHurlCameraTelemetrySample P8bTelemetry(const FP8bSample& S)
	{
		FHurlCameraTelemetrySample T;
		T.TimeSec = S.TimeSec;
		T.DeltaSec = S.Dt;
		T.Location = S.Location;
		T.Rotation = S.Rotation;
		T.FovDeg = S.FovDeg;
		T.Aspect = S.Aspect;
		T.bInPlay = true;
		T.bCut = S.bCut;
		T.BallUV = S.BallUV;
		T.bBallInFront = S.bBallFront;
		T.PlayerUV = S.ProUV;
		T.bPlayerInFront = S.bProFront;
		return T;
	}

	/** Does the sightline from Cam to Target cross a goal line between the posts under the crossbar (through the net)? */
	bool P8bSightlineUnderCrossbar(const FVector& Cam, const FVector& Target)
	{
		for (const double End : {-1.0, 1.0})
		{
			const double CamAlong = Cam.X * End;
			const double TargetAlong = Target.X * End;
			if ((CamAlong - GoalLine) * (TargetAlong - GoalLine) >= 0.0)
			{
				continue;
			}
			const double T = (CamAlong - GoalLine) / (CamAlong - TargetAlong);
			const FVector At = FMath::Lerp(Cam, Target, T);
			if (FMath::Abs(At.Y) <= PostOffset && At.Z <= CrossbarHeight + CrossbarThickness)
			{
				return true;
			}
		}
		return false;
	}

	/** Every way a Pro lens can be inside the goal or see play through it (empty = clear). */
	FString P8bGoalViolation(const FVector& Cam, const FVector& Boots)
	{
		const double Along = FMath::Abs(Cam.X);
		if (Along > GoalLine && FMath::Abs(Cam.Y) <= PostOffset)
		{
			return FString::Printf(TEXT("lens inside the goal (%.0f cm behind the line between the posts)"), Along - GoalLine);
		}
		if (Along > P8bProBackstopX - P8bProBackstopClearCm)
		{
			return FString::Printf(TEXT("lens %.0f cm from the ball-stop net (needs %.0f)"), P8bProBackstopX - Along, P8bProBackstopClearCm);
		}
		if (P8bSightlineUnderCrossbar(Cam, Boots))
		{
			return TEXT("sightline to the pro's boots through the goal, under the crossbar");
		}
		return FString();
	}

	void P8bRestore(FP8bRig& Rig)
	{
#if !HURL_PT8B_LEGACY_RED
		Rig.CamMgr->SetBallFocusHeld(false);
#endif
		Rig.PC->SetCameraCloseness(EHurlingCameraView::BeAPro, 2);
		Rig.PC->SetCameraView(EHurlingCameraView::Broadcast);
		Rig.State->ResetState();
		Rig.CamMgr->ResetCameraRig();
	}

	void P8bInput(AHurlingPracticeController& PC, const FKey& Key, EInputEvent Event)
	{
		PC.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), Key, Event,
			Event == IE_Pressed ? 1.f : 0.f, false, FPlatformTime::Cycles64()));
		PC.PlayerTick(1.f / 60.f);
	}
}

using namespace HurlP8bPro;

// ============================================================================================================
// DownPitch: the lens faces the attacking goal at every preset, swinging no more than 35 degrees, whatever the ball does
// (behind the pro, beside him, crossing behind him, far ahead and wide).
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProDownPitchTest, "HurlingGame.PT.Camera.Pro.DownPitch",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProDownPitchTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	struct FCase
	{
		const TCHAR* Name;
		double ProAlong, ProLateral, ProRunAlong;
		double BallAlong, BallLateral, BallZ;
		double BallSweepLateralCmS;
	};
	// Ball offsets are from the pro, in his attacking frame.
	const FCase Cases[] = {
		{TEXT("ball 20 m straight behind"), 0.0, 0.0, 0.0, -2000.0, 0.0, BallRadius, 0.0},
		{TEXT("ball behind and wide"), -1000.0, 1500.0, 0.0, -1500.0, -1200.0, BallRadius, 0.0},
		{TEXT("ball square to his side"), 1500.0, -2500.0, 0.0, 0.0, 2000.0, BallRadius, 0.0},
		{TEXT("ball far ahead and wide"), 2000.0, 3000.0, 0.0, 4000.0, -3500.0, BallRadius, 0.0},
		{TEXT("ball crossing behind him in the air"), 0.0, -1000.0, 0.0, -1500.0, -2000.0, 300.0, 1600.0},
		{TEXT("jogging upfield, loose ball 8 m behind"), -2000.0, 500.0, 400.0, -800.0, 100.0, BallRadius, 0.0},
	};
	constexpr float Dt = 1.f / 60.f;
	constexpr double CaseSec = 2.5;
	for (const int32 Preset : {0, 2, P8bProPresetCount - 1})
	{
		for (const FCase& Case : Cases)
		{
			const auto ProAt = [&](double T) { return P8bAt(Rig, Case.ProAlong + Case.ProRunAlong * T, Case.ProLateral); };
			const auto BallAt = [&](double T)
			{
				return ProAt(T) + FVector(Rig.Attack * Case.BallAlong, Case.BallLateral + Case.BallSweepLateralCmS * T, Case.BallZ - P8bProZ);
			};
			P8bPlace(*Rig.Pro, ProAt(0.0), FVector(Rig.Attack * Case.ProRunAlong, 0.0, 0.0));
			P8bStage(Rig, *Rig.Pro, Preset, BallAt(0.0), nullptr, Dt);
			TArray<FP8bSample> Samples;
			for (int32 Frame = 0; Frame < FMath::RoundToInt(CaseSec / Dt); ++Frame)
			{
				const double T = Frame * Dt;
				P8bPlace(*Rig.Pro, ProAt(T), FVector(Rig.Attack * Case.ProRunAlong, 0.0, 0.0));
				P8bPlaceBall(Rig, BallAt(T), FVector(0.0, Case.BallSweepLateralCmS, 0.0), Dt);
				Samples.Add(P8bTick(Rig, *Rig.Pro, T, Dt, Frame == 0));
			}
			int32 Outside = 0;
			const double Worst = P8bWorstYawOff(Rig, Samples, P8bProSwingMaxDeg, Outside);
			int32 ProOn = 0, Live = 0;
			for (const FP8bSample& S : Samples)
			{
				if (!S.bCut)
				{
					++Live;
					ProOn += S.ProOnScreen() ? 1 : 0;
				}
			}
			AddInfo(FString::Printf(TEXT("[PT8b] DownPitch preset %d, %s: yaw at most %.1f deg off the attack (%d frames past %.0f), pro on screen %d / %d"),
				Preset, Case.Name, Worst, Outside, P8bProSwingMaxDeg, ProOn, Live));
			TestEqual(FString::Printf(TEXT("Preset %d, %s: the lens stays within %.0f deg of the attacking direction (worst %.1f deg)"),
				Preset, Case.Name, P8bProSwingMaxDeg, Worst), Outside, 0);
			TestEqual(FString::Printf(TEXT("Preset %d, %s: the pro stays on screen"), Preset, Case.Name), ProOn, Live);
		}
	}
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// SwingRate: the lens never turns faster than its cap (no 200 deg/s orbit) as balls cross in front of and behind the pro
// at 30 / 60 / 144 fps, and the swing reaches halfway to a new heading in its tuned half-life.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProSwingRateTest, "HurlingGame.PT.Camera.Pro.SwingRate",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProSwingRateTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	// The pro jogs upfield. A team-mate 25 m ahead on the left wing plays a cross-field ball to the right wing (in the air
	// 1.5 s), which is then played back over the pro's head to 20 m behind him (1.6 s): the Phase 7 camera orbits after it.
	constexpr double JogCmS = 300.0;
	constexpr double CrossStartT = 0.6, CrossSec = 1.5, BackStartT = 2.4, BackSec = 1.6, RunSec = 5.0;
	const auto ProAt = [&](double T) { return P8bAt(Rig, -1500.0 + JogCmS * T, 0.0); };
	const FVector CrossFrom = P8bAt(Rig, -1500.0 + JogCmS * CrossStartT + 2500.0, -2500.0, 120.0);
	const FVector CrossTo = P8bAt(Rig, -1500.0 + JogCmS * (CrossStartT + CrossSec) + 2500.0, 2500.0, 120.0);
	const FVector BackTo = P8bAt(Rig, -1500.0 + JogCmS * (BackStartT + BackSec) - 2000.0, 600.0, 120.0);
	const auto Throw = [](const FVector& From, const FVector& To, double Sec) { return (To - From) / Sec + FVector(0.0, 0.0, 0.5 * 980.0 * Sec); };
	const FVector CrossVel = Throw(CrossFrom, CrossTo, CrossSec);
	const FVector BackVel = Throw(CrossTo, BackTo, BackSec);
	const auto BallAt = [&](double T, FVector& Vel) -> FVector
	{
		FVector Pos;
		if (T < CrossStartT)
		{
			Vel = FVector::ZeroVector;
			return CrossFrom;
		}
		if (T < BackStartT)
		{
			// The parabola stands on the far wing until the return ball is struck.
			const double U = FMath::Min(T - CrossStartT, CrossSec);
			P8bBallistic(CrossFrom, CrossVel, U, Pos, Vel);
			return U >= CrossSec ? CrossTo : Pos;
		}
		P8bBallistic(CrossTo, BackVel, FMath::Min(T - BackStartT, BackSec), Pos, Vel);
		return Pos;
	};
	for (const int32 Fps : P8bProFrameRates)
	{
		const float Dt = 1.f / static_cast<float>(Fps);
		FVector BallVel;
		P8bPlace(*Rig.Pro, ProAt(0.0), FVector(Rig.Attack * JogCmS, 0.0, 0.0));
		P8bPlace(*Rig.Mate, CrossFrom - FVector(0.0, 0.0, 120.0 - P8bProZ));
		P8bStage(Rig, *Rig.Pro, 2, BallAt(0.0, BallVel), Rig.Mate, Dt);
		bool bCross = false, bBack = false;
		TArray<FP8bSample> Samples;
		for (int32 Frame = 0; Frame < FMath::RoundToInt(RunSec * Fps); ++Frame)
		{
			const double T = static_cast<double>(Frame) / Fps;
			P8bPlace(*Rig.Pro, ProAt(T), FVector(Rig.Attack * JogCmS, 0.0, 0.0));
			const FVector Ball = BallAt(T, BallVel);
			Rig.Ball->SetActorLocation(Ball, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bCross && T >= CrossStartT - 1e-6)
			{
				bCross = true;
				Rig.State->NotifyStrike(Rig.Mate, Rig.Mate2, Ball, BallVel, false, false);
			}
			if (!bBack && T >= BackStartT - 1e-6)
			{
				bBack = true;
				Rig.State->NotifyStrike(Rig.Mate2, Rig.Keeper, Ball, BallVel, false, false);
			}
			Rig.State->UpdatePostPhysicsState(Ball, BallVel, Dt);
			Samples.Add(P8bTick(Rig, *Rig.Pro, T, Dt, Frame == 0));
		}
		double MaxRate = 0.0, MaxStep = 0.0;
		P8bYawRates(Samples, MaxRate, MaxStep);
		int32 Outside = 0;
		const double Worst = P8bWorstYawOff(Rig, Samples, P8bProSwingMaxDeg, Outside);
		AddInfo(FString::Printf(TEXT("[PT8b] SwingRate @ %dfps: fastest turn %.1f deg/s (largest frame step %.2f deg), yaw at most %.1f deg off the attack"),
			Fps, MaxRate, MaxStep, Worst));
		TestTrue(FString::Printf(TEXT("SwingRate @ %dfps: the lens never turns faster than %.0f deg/s (fastest %.1f deg/s)"), Fps, P8bProYawRateCapDegS, MaxRate),
			MaxRate <= P8bProYawRateCapDegS);
		TestEqual(FString::Printf(TEXT("SwingRate @ %dfps: no orbit, the lens stays within %.0f deg of the attack (worst %.1f)"), Fps, P8bProSwingMaxDeg, Worst),
			Outside, 0);
	}

	// Half-life: the pro still, a team-mate 30 m ahead of him with the sliotar runs 10 m wider. The swing's heading follows
	// its target as a critically damped spring that reaches halfway in the tuned time: replayed with that spring alone from
	// the targets it was given, the heading matches; and the step response of that spring is halfway in ProSwingHalfLifeSec.
	{
		constexpr float Dt = 1.f / 60.f;
		constexpr int32 Substeps = 4;
		const FVector Pro = P8bAt(Rig, -1000.0, 0.0);
		const auto MateAt = [&](double T) { return P8bAt(Rig, 2000.0, 1000.0 * FMath::SmoothStep(0.0, 0.25, T)); };
		P8bPlace(*Rig.Pro, Pro);
		P8bPlace(*Rig.Mate, MateAt(0.0));
		P8bStage(Rig, *Rig.Pro, 2, MateAt(0.0) + FVector(0.0, 0.0, 30.0), Rig.Mate, Dt);
		for (int32 Frame = 0; Frame < 60; ++Frame)
		{
			P8bPlace(*Rig.Pro, Pro);
			P8bPlace(*Rig.Mate, MateAt(0.0));
			P8bPlaceBall(Rig, MateAt(0.0) + FVector(0.0, 0.0, 30.0), FVector::ZeroVector, Dt);
			P8bTick(Rig, *Rig.Pro, Frame * Dt, Dt);
		}
#if HURL_PT8B_LEGACY_RED
		AddError(TEXT("41aa178's Pro slot has no swing spring with a tuned half-life (the Phase 7 orbit)."));
#else
		const UHurlCameraTuning& CamT = UHurlCameraTuning::GetDefault();
		const double SpringHL = static_cast<double>(CamT.ProSwingHalfLifeSec) * UE_LN2 / 1.6783;
		double Replay = Rig.CamMgr->GetProHeadingYawDeg();
		double ReplayVel = 0.0;
		const double Start = Replay;
		double MaxDev = 0.0, Final = 0.0, HalfwaySec = -1.0;
		TArray<double> Headings;
		for (int32 Frame = 0; Frame < 180; ++Frame)
		{
			const double T = Frame * Dt;
			P8bPlace(*Rig.Pro, Pro);
			P8bPlace(*Rig.Mate, MateAt(T));
			P8bPlaceBall(Rig, MateAt(T) + FVector(0.0, 0.0, 30.0), FVector::ZeroVector, Dt);
			P8bTick(Rig, *Rig.Pro, T, Dt);
			for (int32 Sub = 0; Sub < Substeps; ++Sub)
			{
				UMatchCameraDirector::StepCriticallyDampedAngleDeg(Replay, ReplayVel, Rig.CamMgr->GetProHeadingTargetYawDeg(), SpringHL, Dt / Substeps);
			}
			MaxDev = FMath::Max(MaxDev, FMath::Abs(FMath::FindDeltaAngleDegrees(Replay, Rig.CamMgr->GetProHeadingYawDeg())));
			Headings.Add(FMath::FindDeltaAngleDegrees(Start, Rig.CamMgr->GetProHeadingYawDeg()));
		}
		Final = Headings.Last();
		for (int32 I = 0; I < Headings.Num() && HalfwaySec < 0.0; ++I)
		{
			HalfwaySec = FMath::Abs(Headings[I]) >= 0.5 * FMath::Abs(Final) ? (I + 1) * Dt : -1.0;
		}
		// The spring alone, from rest, stepped by 10 deg.
		double Step = 0.0, StepVel = 0.0, StepHalfwaySec = -1.0;
		for (int32 I = 0; I < 240 && StepHalfwaySec < 0.0; ++I)
		{
			UMatchCameraDirector::StepCriticallyDampedAngleDeg(Step, StepVel, 10.0, SpringHL, 1.0 / 240.0);
			StepHalfwaySec = Step >= 5.0 ? (I + 1) / 240.0 : -1.0;
		}
		AddInfo(FString::Printf(TEXT("[PT8b] SwingRate half-life: a %.1f deg swing (the team-mate 10 m wider) reached halfway in %.3f s; replayed with a spring halfway in %.2f s it is within %.2f deg all the way; that spring's step response is halfway in %.3f s"),
			Final, HalfwaySec, CamT.ProSwingHalfLifeSec, MaxDev, StepHalfwaySec));
		TestTrue(FString::Printf(TEXT("The team-mate 10 m wider swings the heading (%.1f deg)"), Final), FMath::Abs(Final) >= 5.0);
		TestTrue(FString::Printf(TEXT("The tuned swing half-life is the spec's %.2f s (%.2f s)"), P8bProSwingHalfwaySec, CamT.ProSwingHalfLifeSec),
			FMath::IsNearlyEqual(static_cast<double>(CamT.ProSwingHalfLifeSec), P8bProSwingHalfwaySec, 0.01));
		TestTrue(FString::Printf(TEXT("The swing is that spring (within 0.5 deg of the replay; %.2f)"), MaxDev), MaxDev <= 0.5);
		TestTrue(FString::Printf(TEXT("Its step response is halfway in the half-life (%.3f s, %.2f s +-%.0f%%)"), StepHalfwaySec, CamT.ProSwingHalfLifeSec,
			P8bProSwingHalfwayTolFrac * 100.0),
			FMath::Abs(StepHalfwaySec - static_cast<double>(CamT.ProSwingHalfLifeSec)) <= static_cast<double>(CamT.ProSwingHalfLifeSec) * P8bProSwingHalfwayTolFrac);
#endif
	}
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// TrackBackSprint: a rival carries the sliotar past the pro toward his goal and the pro sprints back after him at 7.5 m/s
// at the closest preset: he runs toward the lens, which keeps facing up the pitch (no orbit), backs off ahead of him and
// keeps him framed.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProTrackBackSprintTest, "HurlingGame.PT.Camera.Pro.TrackBackSprint",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProTrackBackSprintTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	constexpr double TurnT = 1.0, AccelSec = 0.6, RunSec = 4.5, RivalCmS = 820.0, StartAlong = 2000.0;
	const auto ProAlongAt = [&](double T, double& OutVel)
	{
		if (T < TurnT)
		{
			OutVel = 0.0;
			return StartAlong;
		}
		const double U = T - TurnT;
		const double UA = FMath::Min(U, AccelSec);
		const double Accel = P8bProSprintCmS / AccelSec;
		OutVel = -(UA < AccelSec ? Accel * UA : P8bProSprintCmS);
		return StartAlong - 0.5 * Accel * UA * UA - P8bProSprintCmS * FMath::Max(0.0, U - AccelSec);
	};
	const UHurlCameraTuning& CamT = UHurlCameraTuning::GetDefault();
	const double PresetDist = static_cast<double>(CamT.GetClosenessPreset(EHurlingCameraView::BeAPro, 0).DistanceCm);
	for (const int32 Fps : P8bProFrameRates)
	{
		const float Dt = 1.f / static_cast<float>(Fps);
		double ProVel = 0.0;
		const auto RivalAt = [&](double T) { return P8bAt(Rig, StartAlong + 1000.0 - RivalCmS * T, 150.0); };
		P8bPlace(*Rig.Pro, P8bAt(Rig, ProAlongAt(0.0, ProVel), 400.0));
		P8bPlace(*Rig.Rival, RivalAt(0.0));
		P8bStage(Rig, *Rig.Pro, 0, RivalAt(0.0) + FVector(0.0, 0.0, 30.0), Rig.Rival, Dt);
		TArray<FP8bSample> Samples;
		double MinAlongGap = TNumericLimits<double>::Max();
		int32 InFrame = 0, Behind = 0, Live = 0;
		for (int32 Frame = 0; Frame < FMath::RoundToInt(RunSec * Fps); ++Frame)
		{
			const double T = static_cast<double>(Frame) / Fps;
			const double Along = ProAlongAt(T, ProVel);
			P8bPlace(*Rig.Pro, P8bAt(Rig, Along, 400.0), FVector(Rig.Attack * ProVel, 0.0, 0.0));
			P8bPlace(*Rig.Rival, RivalAt(T), FVector(-Rig.Attack * RivalCmS, 0.0, 0.0));
			P8bPlaceBall(Rig, RivalAt(T) + FVector(0.0, 0.0, 30.0), FVector(-Rig.Attack * RivalCmS, 0.0, 0.0), Dt);
			const FP8bSample S = P8bTick(Rig, *Rig.Pro, T, Dt, Frame == 0);
			Samples.Add(S);
			if (S.bCut)
			{
				continue;
			}
			++Live;
			const double Gap = (S.ProPos.X - S.Location.X) * Rig.Attack;
			MinAlongGap = FMath::Min(MinAlongGap, Gap);
			Behind += S.bProFront ? 0 : 1;
			InFrame += HurlCameraMetrics::IsInsideSafeFrame(S.ProUV, S.bProFront) ? 1 : 0;
		}
		int32 Outside = 0;
		const double Worst = P8bWorstYawOff(Rig, Samples, P8bProSwingMaxDeg, Outside);
		AddInfo(FString::Printf(TEXT("[PT8b] TrackBackSprint @ %dfps (Very Close, %.1f m): closest the pro came %.2f m in front of the lens along the pitch, in the 85%% frame %d / %d, behind the lens %d, yaw at most %.1f deg off the attack"),
			Fps, PresetDist / 100.0, MinAlongGap / 100.0, InFrame, Live, Behind, Worst));
		TestEqual(FString::Printf(TEXT("TrackBackSprint @ %dfps: the pro never gets behind the lens"), Fps), Behind, 0);
		TestTrue(FString::Printf(TEXT("TrackBackSprint @ %dfps: he stays at least %.0f%% of the preset's %.1f m in front of it (closest %.2f m)"),
			Fps, P8bProTrackBackMinFrac * 100.0, PresetDist / 100.0, MinAlongGap / 100.0), MinAlongGap >= P8bProTrackBackMinFrac * PresetDist);
		TestEqual(FString::Printf(TEXT("TrackBackSprint @ %dfps: the pro is in the 85%% frame every frame"), Fps), InFrame, Live);
		TestEqual(FString::Printf(TEXT("TrackBackSprint @ %dfps: the lens keeps facing up the pitch, no orbit (worst %.1f deg)"), Fps, Worst), Outside, 0);
	}
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// OwnGoalClamp: the pro on and around his own goal line, at every preset: the lens never sits in the goal or near the
// ball-stop net, never looks at him through the net, and keeps him on screen.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProOwnGoalClampTest, "HurlingGame.PT.Camera.Pro.OwnGoalClamp",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProOwnGoalClampTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	struct FCase
	{
		const TCHAR* Name;
		double Along, Lateral, RunLateralCmS;
	};
	const FCase Cases[] = {
		{TEXT("on his goal line in the mouth"), -GoalLine + 50.0, 0.0, 0.0},
		{TEXT("on his goal line by the post"), -GoalLine + 60.0, 250.0, 0.0},
		{TEXT("just outside the post"), -GoalLine + 100.0, -600.0, 0.0},
		{TEXT("3 m out in front of goal"), -GoalLine + 300.0, -150.0, 0.0},
		{TEXT("8 m out, wide"), -GoalLine + 800.0, 1500.0, 0.0},
		{TEXT("running along his end line"), -GoalLine + 150.0, -1500.0, 400.0},
		{TEXT("in the corner"), -GoalLine + 100.0, Touchline - 100.0, 0.0},
	};
	constexpr float Dt = 1.f / 60.f;
	constexpr double CaseSec = 2.0;
	int32 Poses = 0, Violations = 0, OffScreen = 0;
	FString First;
	for (int32 Preset = 0; Preset < P8bProPresetCount; ++Preset)
	{
		for (const FCase& Case : Cases)
		{
			const auto ProAt = [&](double T) { return P8bAt(Rig, Case.Along, Case.Lateral + Case.RunLateralCmS * T); };
			const FVector Ball = P8bAt(Rig, Case.Along + 1500.0, 300.0, BallRadius);
			P8bPlace(*Rig.Pro, ProAt(0.0));
			P8bStage(Rig, *Rig.Pro, Preset, Ball, nullptr, Dt);
			double MaxBehind = -TNumericLimits<double>::Max();
			for (int32 Frame = 0; Frame < FMath::RoundToInt(CaseSec / Dt); ++Frame)
			{
				const double T = Frame * Dt;
				P8bPlace(*Rig.Pro, ProAt(T), FVector(0.0, Case.RunLateralCmS, 0.0));
				P8bPlaceBall(Rig, Ball, FVector::ZeroVector, Dt);
				const FP8bSample S = P8bTick(Rig, *Rig.Pro, T, Dt);
				++Poses;
				MaxBehind = FMath::Max(MaxBehind, FMath::Abs(S.Location.X) - GoalLine);
				const FString Why = P8bGoalViolation(S.Location, S.ProPos - FVector(0.0, 0.0, CapsuleHalfHeight));
				if (!Why.IsEmpty() && Violations++ == 0)
				{
					First = FString::Printf(TEXT("preset %d, %s, lens %s: %s"), Preset, Case.Name, *S.Location.ToCompactString(), *Why);
				}
				if (!S.ProOnScreen() && OffScreen++ == 0 && First.IsEmpty())
				{
					First = FString::Printf(TEXT("preset %d, %s: pro off screen (UV %.2f, %.2f)"), Preset, Case.Name, S.ProUV.X, S.ProUV.Y);
				}
			}
			AddInfo(FString::Printf(TEXT("[PT8b] OwnGoalClamp preset %d, %s: lens at most %.2f m behind the goal line"), Preset, Case.Name, MaxBehind / 100.0));
		}
	}
	AddInfo(FString::Printf(TEXT("[PT8b] OwnGoalClamp: %d lens poses, %d in the goal / at the ball-stop net / looking through the net, %d with the pro off screen%s%s"),
		Poses, Violations, OffScreen, First.IsEmpty() ? TEXT("") : TEXT("; first: "), *First));
	TestEqual(TEXT("The lens never sits in the goal, at the ball-stop net or looks at the pro through the net"), Violations, 0);
	TestEqual(TEXT("The pro stays on screen at his own goal"), OffScreen, 0);
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// LongStrikeFraming: the pro's own 90 m point. He is framed at contact, the sliotar is framed or arrowed all the way through
// its apex, and the framing relaxes for about 2 s (lens at most 5 deg wider, his feet no lower than 0.92 of the screen, the
// yaw in its band), then settles back to the preset.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProLongStrikeFramingTest, "HurlingGame.PT.Camera.Pro.LongStrikeFraming",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProLongStrikeFramingTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	const UHurlCameraTuning& CamT = UHurlCameraTuning::GetDefault();
	const float PresetFov = CamT.GetClosenessPreset(EHurlingCameraView::BeAPro, 2).FovDeg;
	constexpr double StrikeT = 1.0, RunSec = 5.5;
	const FVector Pro0 = P8bAt(Rig, GoalLine - 9000.0, 600.0);
	// A 90 m point: 31 m/s at 27 deg toward the posts.
	const FVector Origin = Pro0 + FVector(Rig.Attack * 40.0, 0.0, 30.0);
	const FVector Target = P8bAt(Rig, GoalLine, 0.0, 0.0);
	const FVector Flat = (Target - Origin).GetSafeNormal2D();
	const FVector StrikeVel = Flat * (3100.0 * FMath::Cos(FMath::DegreesToRadians(27.0))) + FVector(0.0, 0.0, 3100.0 * FMath::Sin(FMath::DegreesToRadians(27.0)));
	for (const int32 Fps : P8bProFrameRates)
	{
		const float Dt = 1.f / static_cast<float>(Fps);
		const auto ProAt = [&](double T) { return Pro0 + FVector(Rig.Attack * 200.0 * FMath::Max(0.0, T - StrikeT - 0.4), 0.0, 0.0); };
		P8bPlace(*Rig.Pro, ProAt(0.0));
		P8bStage(Rig, *Rig.Pro, 2, Origin, Rig.Pro, Dt);
		bool bStruck = false;
		double ApexT = StrikeT;
		TArray<FP8bSample> Samples;
		for (int32 Frame = 0; Frame < FMath::RoundToInt(RunSec * Fps); ++Frame)
		{
			const double T = static_cast<double>(Frame) / Fps;
			P8bPlace(*Rig.Pro, ProAt(T));
			FVector Ball = Origin, BallVel = FVector::ZeroVector;
			if (T >= StrikeT - 1e-6)
			{
				P8bBallistic(Origin, StrikeVel, T - StrikeT, Ball, BallVel);
				if (BallVel.Z > 0.0)
				{
					ApexT = T;
				}
			}
			Rig.Ball->SetActorLocation(Ball, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bStruck && T >= StrikeT - 1e-6)
			{
				bStruck = true;
				Rig.State->NotifyStrike(Rig.Pro, nullptr, Ball, BallVel, false, false);
			}
			Rig.State->UpdatePostPhysicsState(Ball, BallVel, Dt);
			Samples.Add(P8bTick(Rig, *Rig.Pro, T, Dt, Frame == 0));
		}
		const FP8bSample* Contact = Samples.FindByPredicate([&](const FP8bSample& S) { return S.TimeSec >= StrikeT - 1e-6; });
		int32 ThroughApex = 0, SeenOrArrowed = 0, RelaxFrames = 0, RelaxFeetBad = 0;
		double MaxFovAdd = 0.0, MaxFeet = 0.0, MinRelaxFeet = 1.0, PlateauFovAdd = 0.0;
		for (const FP8bSample& S : Samples)
		{
			if (S.bCut)
			{
				continue;
			}
			MaxFovAdd = FMath::Max(MaxFovAdd, static_cast<double>(S.FovDeg - PresetFov));
			if (S.TimeSec >= StrikeT && S.TimeSec <= ApexT)
			{
				++ThroughApex;
				SeenOrArrowed += S.BallOnScreen() || S.bArrow ? 1 : 0;
			}
			if (S.TimeSec >= StrikeT + 0.6 && S.TimeSec <= StrikeT + P8bProRelaxSec - 0.2)
			{
				++RelaxFrames;
				MaxFeet = FMath::Max(MaxFeet, S.FeetUV.Y);
				MinRelaxFeet = FMath::Min(MinRelaxFeet, S.FeetUV.Y);
				PlateauFovAdd = FMath::Max(PlateauFovAdd, static_cast<double>(S.FovDeg - PresetFov));
				RelaxFeetBad += S.bFeetFront && S.FeetUV.Y <= P8bProRelaxFeetMaxY + 0.01 ? 0 : 1;
			}
		}
		const FP8bSample& Settled = Samples.Last();
		const bool bSettledFrameFound = Settled.TimeSec >= StrikeT + P8bProRelaxSec + P8bProRelaxSettleSlackSec;
		int32 Outside = 0;
		const double Worst = P8bWorstYawOff(Rig, Samples, P8bProSwingMaxDeg, Outside);
		AddInfo(FString::Printf(TEXT("[PT8b] LongStrikeFraming @ %dfps: pro at contact UV (%.2f, %.2f); ball framed or arrowed %d / %d frames to the apex (%.2f s in); lens up to +%.1f deg (+%.1f in the relaxed window); feet %.3f..%.3f of the screen there; FOV %.1f deg at %.1f s; yaw at most %.1f deg off"),
			Fps, Contact ? Contact->ProUV.X : -1.0, Contact ? Contact->ProUV.Y : -1.0, SeenOrArrowed, ThroughApex, ApexT - StrikeT, MaxFovAdd, PlateauFovAdd,
			MinRelaxFeet, MaxFeet, Settled.FovDeg, Settled.TimeSec - StrikeT, Worst));
		TestTrue(FString::Printf(TEXT("LongStrikeFraming @ %dfps: the pro is framed at contact"), Fps), Contact && HurlCameraMetrics::IsInsideSafeFrame(Contact->ProUV, Contact->bProFront));
		TestEqual(FString::Printf(TEXT("LongStrikeFraming @ %dfps: the sliotar is framed or arrowed through the apex"), Fps), SeenOrArrowed, ThroughApex);
		TestTrue(FString::Printf(TEXT("LongStrikeFraming @ %dfps: the lens opens at most %.0f deg (+%.1f)"), Fps, P8bProRelaxFovAddDeg, MaxFovAdd),
			MaxFovAdd <= P8bProRelaxFovAddDeg + 0.1);
		TestTrue(FString::Printf(TEXT("LongStrikeFraming @ %dfps: the framing relaxes for the strike (lens +%.1f deg)"), Fps, PlateauFovAdd),
			PlateauFovAdd >= P8bProRelaxFovAddDeg - 1.0);
		TestEqual(FString::Printf(TEXT("LongStrikeFraming @ %dfps: his feet stay at or above %.2f of the screen while relaxed (lowest %.3f)"), Fps, P8bProRelaxFeetMaxY, MaxFeet),
			RelaxFeetBad, 0);
		TestTrue(FString::Printf(TEXT("LongStrikeFraming @ %dfps: settled back to the preset's %.0f deg %.1f s after the strike (%.1f deg)"), Fps, PresetFov,
			P8bProRelaxSec + P8bProRelaxSettleSlackSec, Settled.FovDeg),
			bSettledFrameFound && FMath::Abs(Settled.FovDeg - PresetFov) <= P8bProRelaxSettleFovDeg);
		TestEqual(FString::Printf(TEXT("LongStrikeFraming @ %dfps: the lens stays within %.0f deg of the attack (worst %.1f)"), Fps, P8bProSwingMaxDeg, Worst), Outside, 0);
	}
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// BallFocus: R3 held in the Pro camera swings the view onto the sliotar (inside 70 deg) and back on release; on Broadcast
// R3 keeps its switch-target pick, and a camera change clears both.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProBallFocusTest, "HurlingGame.PT.Camera.Pro.BallFocus",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProBallFocusTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	constexpr float Dt = 1.f / 60.f;
	const FVector Pro = P8bAt(Rig, -500.0, 0.0);
	struct FCase
	{
		const TCHAR* Name;
		double BearingDeg;
	};
	const FCase Cases[] = {{TEXT("ahead and wide (50 deg)"), 50.0}, {TEXT("behind him (125 deg)"), 125.0}};
	for (const FCase& Case : Cases)
	{
		const double BallYaw = P8bAttackYaw(Rig) + Case.BearingDeg;
		const FVector Ball = Pro + FRotator(0.0, BallYaw, 0.0).Vector() * 1800.0 + FVector(0.0, 0.0, BallRadius - P8bProZ);
		P8bPlace(*Rig.Pro, Pro);
		P8bStage(Rig, *Rig.Pro, 2, Ball, nullptr, Dt);
		const auto Run = [&](double Sec, TArray<FP8bSample>& Out)
		{
			for (int32 Frame = 0; Frame < FMath::RoundToInt(Sec / Dt); ++Frame)
			{
				P8bPlace(*Rig.Pro, Pro);
				P8bPlaceBall(Rig, Ball, FVector::ZeroVector, Dt);
				Out.Add(P8bTick(Rig, *Rig.Pro, Frame * Dt, Dt));
			}
		};
		TArray<FP8bSample> Before, Held, After;
		Run(1.0, Before);
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Pressed);
		Run(P8bProFocusReachSec + 0.5, Held);
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Released);
		Run(1.0, After);
		const double Want = FMath::Clamp(Case.BearingDeg * (Rig.Attack >= 0.0 ? 1.0 : 1.0), -P8bProFocusMaxDeg, P8bProFocusMaxDeg);
		double ReachedAt = -1.0, MaxHeldOff = 0.0;
		for (const FP8bSample& S : Held)
		{
			const double Off = P8bYawOff(Rig, S);
			MaxHeldOff = FMath::Max(MaxHeldOff, FMath::Abs(Off));
			if (ReachedAt < 0.0 && FMath::Abs(Off - Want) <= P8bProFocusTolDeg)
			{
				ReachedAt = S.TimeSec;
			}
		}
		double BackAt = -1.0;
		for (const FP8bSample& S : After)
		{
			if (BackAt < 0.0 && FMath::Abs(P8bYawOff(Rig, S)) <= P8bProSwingMaxDeg + P8bProYawTolDeg)
			{
				BackAt = S.TimeSec;
			}
		}
		const double BeforeOff = P8bYawOff(Rig, Before.Last());
		const double HeldOff = P8bYawOff(Rig, Held.Last());
		const double AfterOff = P8bYawOff(Rig, After.Last());
		AddInfo(FString::Printf(TEXT("[PT8b] BallFocus, ball %s: yaw %.1f deg off the attack before, %.1f held (reached %.1f within %.0f deg at %.2f s, never past %.1f), %.1f after (back in the %.0f deg band at %.2f s)"),
			Case.Name, BeforeOff, HeldOff, Want, P8bProFocusTolDeg, ReachedAt, MaxHeldOff, AfterOff, P8bProSwingMaxDeg, BackAt));
		TestTrue(FString::Printf(TEXT("Ball %s: R3 held swings the view onto it (%.1f deg, want %.1f) within %.1f s"), Case.Name, HeldOff, Want, P8bProFocusReachSec),
			ReachedAt >= 0.0 && ReachedAt <= P8bProFocusReachSec);
		TestTrue(FString::Printf(TEXT("Ball %s: the focus swing stays inside %.0f deg (%.1f)"), Case.Name, P8bProFocusMaxDeg, MaxHeldOff),
			MaxHeldOff <= P8bProFocusMaxDeg + P8bProYawTolDeg);
		TestTrue(FString::Printf(TEXT("Ball %s: released, the view returns inside its %.0f deg band within %.1f s (%.2f s)"), Case.Name, P8bProSwingMaxDeg,
			P8bProFocusReturnSec, BackAt), BackAt >= 0.0 && BackAt <= P8bProFocusReturnSec);
	}

	// Team play: on Broadcast R3 is the switch-target pick (tap to toggle) and moves no camera; on the Pro camera it is ball
	// focus and picks nothing; a camera change or a pause clears both.
	{
		const FVector Ball = Pro + FVector(Rig.Attack * 600.0, 0.0, BallRadius - P8bProZ);
		P8bPlace(*Rig.Pro, Pro);
		P8bPlace(*Rig.Mate, Pro + FVector(Rig.Attack * 900.0, 700.0, 0.0));
		P8bStage(Rig, *Rig.Pro, 2, Ball, Rig.Pro, Dt, EHurlingCameraView::Broadcast);
		P8bTick(Rig, *Rig.Pro, 0.0, Dt);
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Pressed);
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Released);
		const bool bBroadcastPicks = Rig.PC->IsSelectingSwitchTarget();
#if HURL_PT8B_LEGACY_RED
		const bool bBroadcastFocus = false;
#else
		const bool bBroadcastFocus = Rig.CamMgr->IsBallFocusHeld();
#endif
		TestTrue(TEXT("Broadcast: an R3 tap starts the switch-target pick"), bBroadcastPicks);
		TestFalse(TEXT("Broadcast: R3 is not ball focus"), bBroadcastFocus);
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Pressed);
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Released);
		TestFalse(TEXT("Broadcast: a second R3 tap cancels the pick"), Rig.PC->IsSelectingSwitchTarget());

		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Pressed);
		Rig.PC->SetCameraView(EHurlingCameraView::BeAPro);
		TestFalse(TEXT("A camera change clears the switch-target pick"), Rig.PC->IsSelectingSwitchTarget());
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Released);

		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Pressed);
		TestFalse(TEXT("Pro camera: R3 does not start the switch-target pick"), Rig.PC->IsSelectingSwitchTarget());
#if HURL_PT8B_LEGACY_RED
		AddError(TEXT("41aa178 has no ball focus (R3 is the switch-target pick on every camera)."));
#else
		TestTrue(TEXT("Pro camera: R3 held is ball focus"), Rig.PC->IsBallFocusHeld());
		Rig.PC->SetCameraView(EHurlingCameraView::EndToEnd);
		TestFalse(TEXT("A camera change clears ball focus"), Rig.CamMgr->IsBallFocusHeld());
#endif
		P8bInput(*Rig.PC, EKeys::Gamepad_RightThumbstick, IE_Released);
	}
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// TeamPlaySwitch: the Pro camera in team play. A switch to a team-mate 12 m away blends (no frame turns more than 2 deg, the
// yaw rate stays under its cap, the Phase 1 smoothness bars hold at 30 / 60 / 144 fps); one to a team-mate 40 m away is a
// clean cut straight onto him.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProTeamPlaySwitchTest, "HurlingGame.PT.Camera.Pro.TeamPlaySwitch",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProTeamPlaySwitchTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	// The controlled hurler jogs upfield with the sliotar and hand-passes it 12 m to a team-mate ahead and inside, who the
	// human is switched to on the catch; a second pass then goes 40 m across and the switch follows it.
	// Events on frames every rate shares (multiples of 1/6 s), so the 30 / 60 / 144 fps paths compare like for like.
	constexpr double JogCmS = 300.0, PassT = 1.0, PassSec = 4.0 / 6.0, LongT = 3.0, LongSec = 7.0 / 6.0, RunSec = 5.0;
	const FVector AStart = P8bAt(Rig, -2500.0, 800.0);
	const auto AAt = [&](double T) { return AStart + FVector(Rig.Attack * JogCmS * T, 0.0, 0.0); };
	const auto BAt = [&](double T) { return AAt(T) + FVector(Rig.Attack * 900.0, -800.0, 0.0); };
	const auto CAt = [&](double T) { return BAt(LongT) + FVector(Rig.Attack * (1500.0 + JogCmS * (T - LongT)), -3700.0, 0.0); };
	TArray<FHurlCameraTelemetrySample> Runs[3];
	for (int32 RateIndex = 0; RateIndex < UE_ARRAY_COUNT(P8bProFrameRates); ++RateIndex)
	{
		const int32 Fps = P8bProFrameRates[RateIndex];
		const float Dt = 1.f / static_cast<float>(Fps);
		P8bPlace(*Rig.Pro, AAt(0.0));
		P8bPlace(*Rig.Mate, BAt(0.0));
		P8bPlace(*Rig.Mate2, CAt(LongT));
		P8bStage(Rig, *Rig.Pro, 2, AAt(0.0) + FVector(0.0, 0.0, 30.0), Rig.Pro, Dt);
		const FVector PassVel = (BAt(PassT + PassSec) - AAt(PassT)) / PassSec + FVector(0.0, 0.0, 0.5 * 980.0 * PassSec);
		const FVector LongVel = (CAt(LongT + LongSec) - BAt(LongT)) / LongSec + FVector(0.0, 0.0, 0.5 * 980.0 * LongSec);
		bool bPass = false, bCatch = false, bLong = false, bLongCatch = false;
		int32 CutAtLong = 0, CutsElsewhere = 0;
		AHurlingPlayer* Subject = Rig.Pro;
		TArray<FP8bSample> Samples;
		double LensFromC = -1.0;
		for (int32 Frame = 0; Frame < FMath::RoundToInt(RunSec * Fps); ++Frame)
		{
			const double T = static_cast<double>(Frame) / Fps;
			P8bPlace(*Rig.Pro, AAt(T), FVector(Rig.Attack * JogCmS, 0.0, 0.0));
			P8bPlace(*Rig.Mate, BAt(FMath::Min(T, LongT)), T < LongT ? FVector(Rig.Attack * JogCmS, 0.0, 0.0) : FVector::ZeroVector);
			P8bPlace(*Rig.Mate2, CAt(FMath::Max(T, LongT)), FVector(Rig.Attack * JogCmS, 0.0, 0.0));
			FVector Ball, BallVel = FVector::ZeroVector;
			if (T < PassT)
			{
				Ball = AAt(T) + FVector(0.0, 0.0, 30.0);
			}
			else if (T < PassT + PassSec)
			{
				P8bBallistic(AAt(PassT) + FVector(0.0, 0.0, 30.0), PassVel, T - PassT, Ball, BallVel);
			}
			else if (T < LongT)
			{
				Ball = BAt(T) + FVector(0.0, 0.0, 30.0);
			}
			else if (T < LongT + LongSec)
			{
				P8bBallistic(BAt(LongT) + FVector(0.0, 0.0, 30.0), LongVel, T - LongT, Ball, BallVel);
			}
			else
			{
				Ball = CAt(T) + FVector(0.0, 0.0, 30.0);
			}
			Rig.Ball->SetActorLocation(Ball, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bPass && T >= PassT - 1e-6)
			{
				bPass = true;
				Rig.State->NotifyStrike(Rig.Pro, Rig.Mate, Ball, BallVel, false, true);
			}
			bool bSwitchFar = false;
			if (!bCatch && T >= PassT + PassSec - 1e-6)
			{
				bCatch = true;
				Rig.State->NotifyPossessionGained(Rig.Mate, true);
				Rig.PC->SelectHurler(*Rig.Mate, true);
				Subject = Rig.Mate;
			}
			if (!bLong && T >= LongT - 1e-6)
			{
				bLong = true;
				Rig.State->NotifyStrike(Rig.Mate, Rig.Mate2, Ball, BallVel, false, false);
			}
			if (!bLongCatch && T >= LongT + LongSec - 1e-6)
			{
				bLongCatch = true;
				Rig.State->NotifyPossessionGained(Rig.Mate2, true);
				Rig.PC->SelectHurler(*Rig.Mate2, true);
				Subject = Rig.Mate2;
				bSwitchFar = true;
			}
			Rig.State->UpdatePostPhysicsState(Ball, BallVel, Dt);
			FP8bSample S = P8bTick(Rig, *Subject, T, Dt, Frame == 0);
			if (Frame > 0 && S.bCut)
			{
				(bSwitchFar ? CutAtLong : CutsElsewhere) += 1;
			}
			if (bSwitchFar)
			{
				LensFromC = FVector::Dist2D(S.Location, S.ProPos);
			}
			Samples.Add(S);
			Runs[RateIndex].Add(P8bTelemetry(S));
		}
		// The near switch: from the catch to the long pass.
		TArray<FP8bSample> Near;
		TArray<FHurlCameraTelemetrySample> NearTel;
		for (const FP8bSample& S : Samples)
		{
			if (S.TimeSec >= PassT && S.TimeSec < LongT + LongSec - 1e-6)
			{
				Near.Add(S);
				NearTel.Add(P8bTelemetry(S));
			}
		}
		double MaxRate = 0.0, MaxStep = 0.0;
		P8bYawRates(Near, MaxRate, MaxStep);
		double PeakAccel = 0.0, PeakAccelAt = 0.0;
		for (int32 I = 1; I + 1 < Samples.Num(); ++I)
		{
			if (Samples[I - 1].bCut || Samples[I].bCut || Samples[I + 1].bCut)
			{
				continue;
			}
			const double A = ((Samples[I + 1].Location - Samples[I].Location) - (Samples[I].Location - Samples[I - 1].Location)).Size() / FMath::Square(static_cast<double>(Dt));
			if (A > PeakAccel)
			{
				PeakAccel = A;
				PeakAccelAt = Samples[I].TimeSec;
			}
		}
		AddInfo(FString::Printf(TEXT("[PT8b] TeamPlaySwitch @ %dfps: peak lens acceleration %.0f cm/s^2 at %.2f s"), Fps, PeakAccel, PeakAccelAt));
		const FHurlCameraMetricsReport R = Evaluate(NearTel, false);
		const UHurlCameraTuning& CamT = UHurlCameraTuning::GetDefault();
		const double PresetDist = static_cast<double>(CamT.GetClosenessPreset(EHurlingCameraView::BeAPro, 2).DistanceCm);
		AddInfo(FString::Printf(TEXT("[PT8b] TeamPlaySwitch @ %dfps: 12 m switch: largest frame turn %.2f deg, fastest %.1f deg/s, %s; 40 m switch: %d cut(s) on the switch frame (%d elsewhere), lens %.1f m from the new hurler on it"),
			Fps, MaxStep, MaxRate, *R.ToSummaryString(), CutAtLong, CutsElsewhere, LensFromC / 100.0));
		TestTrue(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: the 12 m switch never turns the lens more than %.0f deg in a frame (%.2f)"), Fps, P8bProYawStepMaxDeg, MaxStep),
			MaxStep <= P8bProYawStepMaxDeg);
		TestTrue(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: ... nor faster than %.0f deg/s (%.1f)"), Fps, P8bProYawRateCapDegS, MaxRate), MaxRate <= P8bProYawRateCapDegS);
		TestTrue(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: position jitter RMS %.3f < %.2f cm, max %.3f < %.2f cm"), Fps, R.PositionJitterRmsCm, TargetPosJitterRmsCm,
			R.PositionJitterMaxCm, TargetPosJitterMaxCm), R.PositionJitterRmsCm < TargetPosJitterRmsCm && R.PositionJitterMaxCm < TargetPosJitterMaxCm);
		TestTrue(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: rotation jitter RMS %.4f < %.3f deg, max %.4f < %.3f deg"), Fps, R.RotationJitterRmsDeg, TargetRotJitterRmsDeg,
			R.RotationJitterMaxDeg, TargetRotJitterMaxDeg), R.RotationJitterRmsDeg < TargetRotJitterRmsDeg && R.RotationJitterMaxDeg < TargetRotJitterMaxDeg);
		TestTrue(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: direction reversals %.2f < %.1f /min"), Fps, R.DirectionReversalsPerMin, TargetReversalsPerMin),
			R.DirectionReversalsPerMin < TargetReversalsPerMin);
		TestEqual(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: the 12 m switch is not a cut"), Fps), CutsElsewhere, 0);
		TestEqual(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: the 40 m switch (over %.0f m) is a cut on its frame"), Fps, P8bProSwitchCutCm / 100.0), CutAtLong, 1);
		TestTrue(FString::Printf(TEXT("TeamPlaySwitch @ %dfps: the cut lands on the new hurler (lens %.1f m from him)"), Fps, LensFromC / 100.0),
			LensFromC > 0.0 && LensFromC <= 1.5 * PresetDist);
	}
	const FHurlPathComparisonResult Cmp = ComparePaths(Runs[0], Runs[2]);
	AddInfo(FString::Printf(TEXT("[PT8b] TeamPlaySwitch 30 v 144 fps path: %.2f cm at %.2f s"), Cmp.MaxDiffCm, Cmp.MaxDiffAtTimeSec));
	TestTrue(FString::Printf(TEXT("TeamPlaySwitch: 30 vs 144 fps paths within %.0f cm (%.2f)"), TargetFrameTimeMatchCm, Cmp.MaxDiffCm),
		Cmp.ComparedSamples > 20 && Cmp.MaxDiffCm < TargetFrameTimeMatchCm);
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// ArrivalRing: a pass to the pro from a team-mate behind him (off screen): a ring on its predicted catch point (chest height)
// that shrinks monotonically to the catch and clears on it; a pass from in front shows none; a deflection clears it. The BALL
// arrow carries the sliotar's distance from him.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProArrivalRingTest, "HurlingGame.PT.Camera.Pro.ArrivalRing",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProArrivalRingTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	constexpr float Dt = 1.f / 60.f;
	constexpr double StrikeT = 0.5, FlightSec = 1.6;
	const FVector Pro = P8bAt(Rig, 0.0, 300.0);
	struct FCase
	{
		const TCHAR* Name;
		double FromAlong, FromLateral;
		bool bExpectRing;
		bool bDeflect;
	};
	const FCase Cases[] = {
		{TEXT("from 25 m behind him"), -2500.0, -900.0, true, false},
		{TEXT("from 20 m in front"), 2000.0, 500.0, false, false},
		{TEXT("from behind, deflected half way"), -2500.0, 900.0, true, true},
	};
	for (const FCase& Case : Cases)
	{
		const FVector From = Pro + FVector(Rig.Attack * Case.FromAlong, Case.FromLateral, 0.0);
		const FVector Origin = From + FVector(0.0, 0.0, 40.0);
		const FVector Catch = Pro + FVector(0.0, 0.0, 140.0 - P8bProZ);
		const FVector Vel = (Catch - Origin) / FlightSec + FVector(0.0, 0.0, 0.5 * 980.0 * FlightSec);
		P8bPlace(*Rig.Pro, Pro);
		P8bPlace(*Rig.Mate, From);
		P8bStage(Rig, *Rig.Pro, 2, Origin, Rig.Mate, Dt);
		bool bStruck = false, bDeflected = false, bCaught = false;
		int32 RingFrames = 0, Growth = 0, AfterCatch = 0, AfterDeflect = 0, ArrowFrames = 0, ArrowDistBad = 0;
		double PrevRadius = TNumericLimits<double>::Max(), FirstRadius = 0.0, LastRadius = 0.0, CatchErrCm = -1.0;
		FString LabelSeen;
		for (int32 Frame = 0; Frame < FMath::RoundToInt((StrikeT + FlightSec + 0.6) / Dt); ++Frame)
		{
			const double T = Frame * Dt;
			P8bPlace(*Rig.Pro, Pro);
			FVector Ball = Origin, BallVel = FVector::ZeroVector;
			const double Flight = T - StrikeT;
			const bool bInFlight = Flight >= -1e-6 && Flight < FlightSec - 1e-6;
			if (bInFlight)
			{
				P8bBallistic(Origin, Vel, Flight, Ball, BallVel);
			}
			else if (Flight >= FlightSec - 1e-6)
			{
				Ball = Pro + FVector(Rig.Attack * 30.0, 15.0, 20.0);
			}
			Rig.Ball->SetActorLocation(Ball, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bStruck && bInFlight)
			{
				bStruck = true;
				Rig.State->NotifyStrike(Rig.Mate, Rig.Pro, Ball, BallVel, false, false);
			}
			if (Case.bDeflect && !bDeflected && Flight >= 0.5 * FlightSec)
			{
				bDeflected = true;
				Rig.State->NotifyDeflect(Rig.Rival, Ball, BallVel * 0.8);
			}
			if (!bCaught && Flight >= FlightSec - 1e-6)
			{
				bCaught = true;
				Rig.State->NotifyPossessionGained(Rig.Pro, true);
			}
			Rig.State->UpdatePostPhysicsState(Ball, BallVel, Dt);
			const FP8bSample S = P8bTick(Rig, *Rig.Pro, T, Dt);
#if !HURL_PT8B_LEGACY_RED
			if (S.bArrow)
			{
				++ArrowFrames;
				const double Want = FVector::Dist2D(Ball, Pro);
				ArrowDistBad += FMath::Abs(Rig.CamMgr->GetBallOffScreenDistanceCm() - Want) <= 50.0 ? 0 : 1;
				LabelSeen = AHurlingHUD::BallArrowLabel(Rig.CamMgr->GetBallOffScreenDistanceCm());
			}
			const FHurlArrivalRing& Ring = Rig.CamMgr->GetArrivalRing();
			if (Ring.bVisible)
			{
				if (RingFrames++ == 0)
				{
					FirstRadius = Ring.RadiusCm;
					// Where the flight comes down through chest height.
					FVector P, V;
					for (double U = 0.0; U < 3.0; U += 1.0 / 240.0)
					{
						P8bBallistic(Origin, Vel, U, P, V);
						if (V.Z < 0.0 && P.Z <= 140.0)
						{
							CatchErrCm = FVector::Dist2D(P, Ring.CatchPoint);
							break;
						}
					}
				}
				Growth += Ring.RadiusCm > PrevRadius + 0.01 ? 1 : 0;
				PrevRadius = Ring.RadiusCm;
				LastRadius = Ring.RadiusCm;
				AfterCatch += bCaught ? 1 : 0;
				AfterDeflect += bDeflected ? 1 : 0;
			}
#endif
		}
#if HURL_PT8B_LEGACY_RED
		AddError(FString::Printf(TEXT("Pass %s: 41aa178 has no arrival ring and no distance on the BALL arrow."), Case.Name));
#else
		AddInfo(FString::Printf(TEXT("[PT8b] ArrivalRing, pass %s: ring up %d frames, radius %.0f -> %.0f cm (grew on %d frames), catch point %.0f cm off the chest-height crossing; after the catch %d, after the deflection %d; BALL arrow %d frames (%d with the wrong distance), e.g. '%s'"),
			Case.Name, RingFrames, FirstRadius, LastRadius, Growth, CatchErrCm, AfterCatch, AfterDeflect, ArrowFrames, ArrowDistBad, *LabelSeen));
		if (Case.bExpectRing)
		{
			TestTrue(FString::Printf(TEXT("Pass %s: the arrival ring appears"), Case.Name), RingFrames > 10);
			TestEqual(FString::Printf(TEXT("Pass %s: its radius only shrinks"), Case.Name), Growth, 0);
			TestTrue(FString::Printf(TEXT("Pass %s: it marks the chest-height catch point (%.0f cm off)"), Case.Name, CatchErrCm), CatchErrCm >= 0.0 && CatchErrCm <= 150.0);
			TestEqual(FString::Printf(TEXT("Pass %s: it clears on the catch"), Case.Name), AfterCatch, 0);
			if (Case.bDeflect)
			{
				TestEqual(FString::Printf(TEXT("Pass %s: it clears on the deflection"), Case.Name), AfterDeflect, 0);
			}
			else
			{
				TestTrue(FString::Printf(TEXT("Pass %s: it shrinks to the catch (%.0f -> %.0f cm)"), Case.Name, FirstRadius, LastRadius), LastRadius < 0.25 * FirstRadius);
			}
			TestTrue(FString::Printf(TEXT("Pass %s: the BALL arrow is up while the sliotar is behind him"), Case.Name), ArrowFrames > 10);
			TestEqual(FString::Printf(TEXT("Pass %s: the BALL arrow carries its distance from him"), Case.Name), ArrowDistBad, 0);
		}
		else
		{
			TestEqual(FString::Printf(TEXT("Pass %s: no ring for a pass he can see"), Case.Name), RingFrames, 0);
		}
#endif
	}
#if !HURL_PT8B_LEGACY_RED
	TestEqual(TEXT("The arrow label reads BALL • 34 m"), AHurlingHUD::BallArrowLabel(3420.0), FString(TEXT("BALL • 34 m")));
#endif
	P8bRestore(Rig);
	return true;
}

namespace HurlP8bPro
{
	/** A windy catch point is this close to the flight's real chest-height crossing (cm); the wind must move it 3x this. */
	constexpr double P8bArrivalWindTolCm = 30.0;
	/** The ring's time left on the frame it arms is this close to the flight's (s). */
	constexpr double P8bArrivalTimeTolSec = 0.1;

	struct FP8bWindyPass
	{
		int32 RingFrames = 0;
		int32 RingFramesBeforePro = 0;
		double CatchErrCm = -1.0;
		double TimeLeftErrSec = -1.0;
		double WindDriftCm = 0.0;
		double ArmedAtFlightSec = -1.0;
		bool bCrosses = false;
	};

	/**
	 * A pass to the pro from a team-mate behind him, flown with the match's wind and gravity. SwitchToProAtSec < 0: on the Pro
	 * camera throughout; else on Broadcast until that far into the flight, then the Pro camera. The pass is followed to just
	 * before the catch.
	 */
	FP8bWindyPass P8bRunWindyPass(FP8bRig& Rig, double FromAlong, double FromLateral, double FlightSec, double SwitchToProAtSec)
	{
		constexpr float Dt = 1.f / 60.f;
		constexpr double StrikeT = 0.5;
		FP8bWindyPass Out;
		const double ChestZ = static_cast<double>(UHurlCameraTuning::GetDefault().ProArrivalCatchHeightCm);
		const FVector Pro = P8bAt(Rig, 0.0, 300.0);
		const FVector From = Pro + FVector(Rig.Attack * FromAlong, FromLateral, 0.0);
		const FVector Origin = From + FVector(0.0, 0.0, 40.0);
		const FVector Catch = Pro + FVector(0.0, 0.0, ChestZ - P8bProZ);
		const FVector Vel = (Catch - Origin) / FlightSec + FVector(0.0, 0.0, 0.5 * 980.0 * FlightSec);
		const FVector Wind = HurlingPractice::WindAccelerationAt(Rig.Mode->GetBallWindTime());
		const double GravityZ = static_cast<double>(Rig.PC->GetWorld()->GetGravityZ());
		FVector WindyCatch, StillCatch;
		double WindyCatchSec = 0.0, StillCatchSec = 0.0;
		Out.bCrosses = P8bChestCrossing(Origin, Vel, Wind, GravityZ, ChestZ, WindyCatch, WindyCatchSec)
			&& P8bChestCrossing(Origin, Vel, FVector::ZeroVector, GravityZ, ChestZ, StillCatch, StillCatchSec);
		if (!Out.bCrosses)
		{
			return Out;
		}
		Out.WindDriftCm = FVector::Dist2D(WindyCatch, StillCatch);

		const bool bSwitch = SwitchToProAtSec >= 0.0;
		P8bPlace(*Rig.Pro, Pro);
		P8bPlace(*Rig.Mate, From);
		Rig.PC->SetCameraCloseness(EHurlingCameraView::BeAPro, 2);
		P8bStage(Rig, *Rig.Pro, 2, Origin, Rig.Mate, Dt, bSwitch ? EHurlingCameraView::Broadcast : EHurlingCameraView::BeAPro);
		bool bStruck = false, bOnPro = !bSwitch;
		for (int32 Frame = 0; Frame * Dt < StrikeT + WindyCatchSec - 2.0 * Dt; ++Frame)
		{
			const double T = Frame * Dt;
			const double Flight = T - StrikeT;
			P8bPlace(*Rig.Pro, Pro);
			FVector Ball = Origin, BallVel = FVector::ZeroVector;
			if (Flight >= -1e-6)
			{
				P8bWindyFlight(Origin, Vel, Wind, GravityZ, Flight, Ball, BallVel);
			}
			if (!bOnPro && Flight >= SwitchToProAtSec)
			{
				bOnPro = true;
				Rig.PC->SetCameraView(EHurlingCameraView::BeAPro);
			}
			Rig.Ball->SetActorLocation(Ball, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bStruck && Flight >= -1e-6)
			{
				bStruck = true;
				Rig.State->NotifyStrike(Rig.Mate, Rig.Pro, Ball, BallVel, false, false);
			}
			Rig.State->UpdatePostPhysicsState(Ball, BallVel, Dt);
			P8bTick(Rig, *Rig.Pro, T, Dt);
#if !HURL_PT8B_LEGACY_RED
			const FHurlArrivalRing& Ring = Rig.CamMgr->GetArrivalRing();
			if (Ring.bVisible)
			{
				Out.RingFramesBeforePro += bOnPro ? 0 : 1;
				if (Out.RingFrames++ == 0)
				{
					Out.CatchErrCm = FVector::Dist2D(Ring.CatchPoint, WindyCatch);
					Out.TimeLeftErrSec = FMath::Abs(static_cast<double>(Ring.TimeLeftSec) - (WindyCatchSec - Flight));
					Out.ArmedAtFlightSec = Flight;
				}
			}
#endif
		}
		return Out;
	}
}

// ============================================================================================================
// ArrivalRingWind: the ring marks where a pass really comes down through chest height in the match's wind (the same wind and
// gravity the sliotar's flight prediction uses), not where it would in still air.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProArrivalRingWindTest, "HurlingGame.PT.Camera.Pro.ArrivalRingWind",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProArrivalRingWindTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	const FP8bWindyPass Run = P8bRunWindyPass(Rig, -3500.0, -900.0, 3.0, -1.0);
	AddInfo(FString::Printf(TEXT("[PT8b] ArrivalRingWind: the wind moves the chest-height catch %.0f cm; ring up %d frames, armed %.2f s into the flight, "
		"catch point %.1f cm off the windy crossing, time left %.3f s off"), Run.WindDriftCm, Run.RingFrames, Run.ArmedAtFlightSec,
		Run.CatchErrCm, Run.TimeLeftErrSec));
	TestTrue(TEXT("The pass comes down through chest height"), Run.bCrosses);
	TestTrue(FString::Printf(TEXT("The wind moves the catch point %.0f cm (>= %.0f, so the check means something)"), Run.WindDriftCm, 3.0 * P8bArrivalWindTolCm),
		Run.WindDriftCm >= 3.0 * P8bArrivalWindTolCm);
#if HURL_PT8B_LEGACY_RED
	AddError(TEXT("41aa178 has no arrival ring."));
#else
	TestTrue(TEXT("The arrival ring appears for the pass from behind"), Run.RingFrames > 10);
	TestTrue(FString::Printf(TEXT("The ring marks the windy chest-height crossing (%.1f cm off, <= %.0f)"), Run.CatchErrCm, P8bArrivalWindTolCm),
		Run.CatchErrCm >= 0.0 && Run.CatchErrCm <= P8bArrivalWindTolCm);
	TestTrue(FString::Printf(TEXT("Its time left matches the flight's (%.3f s off, <= %.2f)"), Run.TimeLeftErrSec, P8bArrivalTimeTolSec),
		Run.TimeLeftErrSec >= 0.0 && Run.TimeLeftErrSec <= P8bArrivalTimeTolSec);
#endif
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// ArrivalRingSwitch: switching to the Pro camera while a pass from behind is in the air arms the ring for it, on the catch
// point, with the flight's remaining time; no ring shows on the camera he switched from.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProArrivalRingSwitchTest, "HurlingGame.PT.Camera.Pro.ArrivalRingSwitch",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProArrivalRingSwitchTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	constexpr double SwitchAtSec = 0.6;
	const FP8bWindyPass Run = P8bRunWindyPass(Rig, -2500.0, -900.0, 1.6, SwitchAtSec);
	AddInfo(FString::Printf(TEXT("[PT8b] ArrivalRingSwitch: Broadcast to Pro %.2f s into the pass; ring up %d frames (%d before the switch), armed %.2f s "
		"into the flight, catch point %.1f cm off, time left %.3f s off"), SwitchAtSec, Run.RingFrames, Run.RingFramesBeforePro, Run.ArmedAtFlightSec,
		Run.CatchErrCm, Run.TimeLeftErrSec));
	TestTrue(TEXT("The pass comes down through chest height"), Run.bCrosses);
#if HURL_PT8B_LEGACY_RED
	AddError(TEXT("41aa178 has no arrival ring."));
#else
	TestEqual(TEXT("No ring on the Broadcast camera"), Run.RingFramesBeforePro, 0);
	TestTrue(FString::Printf(TEXT("Switching to Pro mid-pass arms the ring (up %d frames)"), Run.RingFrames), Run.RingFrames > 10);
	TestTrue(FString::Printf(TEXT("... on the frame of the switch (armed %.2f s into the flight)"), Run.ArmedAtFlightSec),
		Run.ArmedAtFlightSec >= SwitchAtSec - 1e-6 && Run.ArmedAtFlightSec <= SwitchAtSec + 1.0 / 60.0 + 1e-6);
	TestTrue(FString::Printf(TEXT("... on the catch point (%.1f cm off, <= %.0f)"), Run.CatchErrCm, P8bArrivalWindTolCm),
		Run.CatchErrCm >= 0.0 && Run.CatchErrCm <= P8bArrivalWindTolCm);
	TestTrue(FString::Printf(TEXT("... with the flight's remaining time (%.3f s off, <= %.2f)"), Run.TimeLeftErrSec, P8bArrivalTimeTolSec),
		Run.TimeLeftErrSec >= 0.0 && Run.TimeLeftErrSec <= P8bArrivalTimeTolSec);
#endif
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// RadarOrientation: the radar turns with the camera. Behind cameras looking down the pitch it is portrait, the end the camera
// faces at the top; side-on it is landscape, as before.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProRadarOrientationTest, "HurlingGame.PT.Camera.Pro.RadarOrientation",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProRadarOrientationTest::RunTest(const FString&)
{
	struct FCase
	{
		const TCHAR* Name;
		double Yaw;
		FVector World;
		FVector2D Want;
		bool bPortrait;
	};
	const FCase Cases[] = {
		{TEXT("Pro / End-to-End attacking +X: the +X goal at the top"), 0.0, FVector(GoalLine, 0.0, 0.0), FVector2D(0.5, 0.0), true},
		{TEXT("attacking +X: the +Y touchline on the right"), 20.0, FVector(0.0, Touchline, 0.0), FVector2D(1.0, 0.5), true},
		{TEXT("attacking -X: the +X goal at the bottom"), 180.0, FVector(GoalLine, 0.0, 0.0), FVector2D(0.5, 1.0), true},
		{TEXT("attacking -X: the +Y touchline on the left"), -160.0, FVector(0.0, Touchline, 0.0), FVector2D(0.0, 0.5), true},
		{TEXT("attacking +X: a point 20 m up and 10 m right"), -30.0, FVector(2000.0, 1000.0, 0.0), FVector2D(0.5 + 1000.0 / (2.0 * Touchline), 0.5 - 2000.0 / (2.0 * GoalLine)), true},
		{TEXT("Broadcast (looking -Y): the +X goal on the right"), -90.0, FVector(GoalLine, 0.0, 0.0), FVector2D(1.0, 0.5), false},
		{TEXT("Broadcast: the far (-Y) touchline at the top"), -90.0, FVector(0.0, -Touchline, 0.0), FVector2D(0.5, 0.0), false},
	};
	for (const FCase& Case : Cases)
	{
#if HURL_PT8B_LEGACY_RED
		// 41aa178's radar: fixed left to right whatever the camera.
		const bool bPortrait = false;
		const FVector2D Got(0.5 + Case.World.X / (2.0 * GoalLine), 0.5 + Case.World.Y / (2.0 * Touchline));
#else
		bool bPortrait = false;
		const FVector2D Got = AHurlingHUD::RadarUV(Case.World, Case.Yaw, bPortrait);
#endif
		AddInfo(FString::Printf(TEXT("[PT8b] RadarOrientation, yaw %.0f, %s: (%.3f, %.3f), %s"), Case.Yaw, Case.Name, Got.X, Got.Y, bPortrait ? TEXT("portrait") : TEXT("landscape")));
		TestTrue(FString::Printf(TEXT("Yaw %.0f, %s: at (%.3f, %.3f), want (%.3f, %.3f)"), Case.Yaw, Case.Name, Got.X, Got.Y, Case.Want.X, Case.Want.Y),
			Got.Equals(Case.Want, 1e-3));
		TestEqual(FString::Printf(TEXT("Yaw %.0f: %s radar"), Case.Yaw, Case.bPortrait ? TEXT("portrait") : TEXT("landscape")), bPortrait, Case.bPortrait);
	}
	return true;
}

// ============================================================================================================
// PuckOut: the Pro camera in team play. On a home puck-out the human has the keeper: the lens sits behind him in field of
// the goal line (never in the goal or near the ball-stop net), faces upfield so the stick still aims down the pitch, and
// keeps him on screen; when the puck-out is caught and the human switched to the receiver, it cuts to him. On the
// opposition's puck-out the lens stays on the controlled hurler.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProPuckOutTest, "HurlingGame.PT.Camera.Pro.PuckOut",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProPuckOutTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	constexpr float Dt = 1.f / 60.f;
	const UHurlCameraTuning& CamT = UHurlCameraTuning::GetDefault();
	const double PresetDist = static_cast<double>(CamT.GetClosenessPreset(EHurlingCameraView::BeAPro, 2).DistanceCm);
	// Home puck-out: the keeper on the spot 3.2 m out from his own goal, the receiver 50 m upfield.
	{
		const FVector Spot = P8bAt(Rig, -(GoalLine - 320.0), 0.0);
		const FVector Receiver = P8bAt(Rig, -(GoalLine - 5300.0), -1200.0);
		P8bPlace(*Rig.Keeper, Spot);
		P8bPlace(*Rig.Mate, Receiver);
		const FVector Origin = Spot + FVector(Rig.Attack * 40.0, 0.0, 20.0);
		P8bStage(Rig, *Rig.Keeper, 2, Origin, Rig.Keeper, Dt);
		Rig.State->NotifyDeadBall(HurlingMatch::ERestart::PuckOut, Spot, true, Rig.Keeper);
		Rig.Director->ResetDirector(true);
		Rig.CamMgr->ResetCameraRig();
		constexpr double SetupSec = 2.0, FlightSec = 2.4;
		const FVector Vel = (Receiver + FVector(0.0, 0.0, 60.0) - Origin) / FlightSec + FVector(0.0, 0.0, 0.5 * 980.0 * FlightSec);
		int32 Violations = 0, KeeperOff = 0, YawOut = 0, StickOff = 0, Setup = 0;
		FString First;
		double MinStickDot = 1.0, WorstYaw = 0.0;
		bool bStruck = false, bCaught = false;
		double ReceiverLens = -1.0;
		int32 ReceiverOff = 0, AfterSwitch = 0;
		AHurlingPlayer* Subject = Rig.Keeper;
		for (int32 Frame = 0; Frame < FMath::RoundToInt((SetupSec + FlightSec + 1.0) / Dt); ++Frame)
		{
			const double T = Frame * Dt;
			P8bPlace(*Rig.Keeper, Spot);
			P8bPlace(*Rig.Mate, Receiver);
			FVector Ball = Origin, BallVel = FVector::ZeroVector;
			const double Flight = T - SetupSec;
			if (Flight >= 0.0 && Flight < FlightSec)
			{
				P8bBallistic(Origin, Vel, Flight, Ball, BallVel);
			}
			else if (Flight >= FlightSec)
			{
				Ball = Receiver + FVector(0.0, 0.0, 30.0);
			}
			Rig.Ball->SetActorLocation(Ball, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bStruck && Flight >= 0.0)
			{
				bStruck = true;
				Rig.State->NotifyStrike(Rig.Keeper, Rig.Mate, Ball, BallVel, true, false);
			}
			if (!bCaught && Flight >= FlightSec)
			{
				bCaught = true;
				Rig.State->NotifyPossessionGained(Rig.Mate, true);
				Rig.PC->SelectHurler(*Rig.Mate, true);
				Subject = Rig.Mate;
			}
			Rig.State->UpdatePostPhysicsState(Ball, BallVel, Dt);
			const FP8bSample S = P8bTick(Rig, *Subject, T, Dt, Frame == 0);
			if (T < SetupSec)
			{
				++Setup;
				const FString Why = P8bGoalViolation(S.Location, Spot - FVector(0.0, 0.0, CapsuleHalfHeight));
				if (!Why.IsEmpty() && Violations++ == 0)
				{
					First = FString::Printf(TEXT("lens %s: %s"), *S.Location.ToCompactString(), *Why);
				}
				KeeperOff += S.ProOnScreen() ? 0 : 1;
				const double Off = FMath::Abs(P8bYawOff(Rig, S));
				WorstYaw = FMath::Max(WorstYaw, Off);
				YawOut += Off <= P8bProSwingMaxDeg + P8bProYawTolDeg ? 0 : 1;
				const double StickDot = FVector::DotProduct(Rig.PC->ScreenToField(FVector2D(0.0, 1.0), Rig.Attack).GetSafeNormal2D(), FVector(Rig.Attack, 0.0, 0.0));
				MinStickDot = FMath::Min(MinStickDot, StickDot);
				StickOff += StickDot >= FMath::Cos(FMath::DegreesToRadians(P8bProSwingMaxDeg)) ? 0 : 1;
			}
			if (bCaught)
			{
				++AfterSwitch;
				ReceiverOff += S.ProOnScreen() ? 0 : 1;
				ReceiverLens = FVector::Dist2D(S.Location, S.ProPos);
			}
		}
		AddInfo(FString::Printf(TEXT("[PT8b] PuckOut (home): %d set-up frames, %d with the lens in the goal / at the net / looking through it%s%s; keeper off screen %d; yaw at most %.1f deg off upfield; stick-up %.1f deg off down-pitch at worst; receiver off screen %d / %d after the switch, lens %.1f m from him"),
			Setup, Violations, First.IsEmpty() ? TEXT("") : TEXT(": "), *First, KeeperOff, WorstYaw,
			FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(MinStickDot, -1.0, 1.0))), ReceiverOff, AfterSwitch, ReceiverLens / 100.0));
		TestEqual(TEXT("Home puck-out: the lens never sits in the goal, at the ball-stop net or looks at the keeper through the net"), Violations, 0);
		TestEqual(TEXT("Home puck-out: the keeper stays on screen"), KeeperOff, 0);
		TestEqual(FString::Printf(TEXT("Home puck-out: the lens faces upfield (within %.0f deg; worst %.1f)"), P8bProSwingMaxDeg, WorstYaw), YawOut, 0);
		TestEqual(TEXT("Home puck-out: the left stick pushed up still aims down the pitch"), StickOff, 0);
		TestEqual(TEXT("Home puck-out: the receiver is on screen from the switch on"), ReceiverOff, 0);
		TestTrue(FString::Printf(TEXT("Home puck-out: the camera goes with the receiver (lens %.1f m from him)"), ReceiverLens / 100.0),
			ReceiverLens > 0.0 && ReceiverLens <= 1.5 * PresetDist);
	}
	// The opposition's puck-out: the human's hurler 30 m out from their goal; the lens stays on him, facing upfield.
	{
		const FVector Me = P8bAt(Rig, GoalLine - 3000.0, 800.0);
		const FVector TheirSpot = P8bAt(Rig, GoalLine - 320.0, 0.0);
		P8bPlace(*Rig.Pro, Me);
		P8bPlace(*Rig.Rival, TheirSpot);
		P8bStage(Rig, *Rig.Pro, 2, TheirSpot + FVector(0.0, 0.0, 30.0), Rig.Rival, Dt);
		Rig.State->NotifyDeadBall(HurlingMatch::ERestart::PuckOut, TheirSpot, false, Rig.Rival);
		Rig.Director->ResetDirector(true);
		Rig.CamMgr->ResetCameraRig();
		int32 Off = 0, Frames = 0;
		TArray<FP8bSample> Samples;
		for (int32 Frame = 0; Frame < 120; ++Frame)
		{
			P8bPlace(*Rig.Pro, Me);
			P8bPlace(*Rig.Rival, TheirSpot);
			P8bPlaceBall(Rig, TheirSpot + FVector(0.0, 0.0, 30.0), FVector::ZeroVector, Dt);
			const FP8bSample S = P8bTick(Rig, *Rig.Pro, Frame * Dt, Dt, Frame == 0);
			Samples.Add(S);
			++Frames;
			Off += S.ProOnScreen() ? 0 : 1;
		}
		int32 Outside = 0;
		const double Worst = P8bWorstYawOff(Rig, Samples, P8bProSwingMaxDeg, Outside);
		AddInfo(FString::Printf(TEXT("[PT8b] PuckOut (opposition): controlled hurler off screen %d / %d, yaw at most %.1f deg off upfield"), Off, Frames, Worst));
		TestEqual(TEXT("Opposition puck-out: the camera stays on the controlled hurler"), Off, 0);
		TestEqual(TEXT("Opposition puck-out: facing upfield"), Outside, 0);
	}
	P8bRestore(Rig);
	return true;
}

// ============================================================================================================
// NoSetPieceHijack (Be a Pro, live match): a sideline cut taken by an AI team-mate or by the opposition keeps the Pro camera
// on the pro; the dead-ball camera is only for his own set piece.
// ============================================================================================================
namespace HurlP8bPro
{
	class FP8bCheckSetPieces final : public IAutomationLatentCommand
	{
	public:
		FP8bCheckSetPieces(FAutomationTestBase& InTest, AHurlingPracticeController& InPC)
			: Test(InTest), PC(&InPC), Deadline(FPlatformTime::Seconds() + 120.0)
		{
		}

		~FP8bCheckSetPieces() override
		{
			for (const TWeakObjectPtr<AHurlingPlayer>& Frozen : FrozenPlayers)
			{
				if (AHurlingPlayer* Player = Frozen.Get())
				{
					Player->GetCharacterMovement()->SetComponentTickEnabled(true);
				}
			}
			if (AHurlingPracticeController* Controller = PC.Get())
			{
				Controller->ConsoleCommand(TEXT("hurl.BeAPro off"));
				Controller->SetCameraView(EHurlingCameraView::Broadcast);
				if (auto* Mode = Controller->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
				{
					Mode->ResetDrill(*Controller, false);
				}
			}
		}

		bool Update() override
		{
			AHurlingPracticeController* Controller = PC.Get();
			auto* Mode = Controller ? Controller->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Controller || !Mode || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("NoSetPieceHijack timed out at step %d."), Step));
				return true;
			}
			const double Now = Controller->GetWorld()->GetTimeSeconds();
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const auto& Home = Mode->GetMatchTeam(true);
			const auto& Away = Mode->GetMatchTeam(false);
			AHurlingPlayer* Pro = Home[10];
			const double Attack = Pro->AttackEnd() < 0.0 ? -1.0 : 1.0;
			switch (Step)
			{
			case 0:
				Controller->ConsoleCommand(TEXT("hurl.BeAPro 11"));
				Mode->ResetDrill(*Controller, false);
				At = Now;
				Step = 1;
				break;
			case 1:
				if (!Mode->IsPlayStopped() && Now - At > 0.3)
				{
					Controller->SetCameraView(EHurlingCameraView::BeAPro);
					Kind = 0;
					Step = 2;
				}
				break;
			case 2:
			{
				// Stage the next sideline: the AI team-mate's (the opposition touched it last), the opposition's (a team-mate
				// touched it last), then the pro's own, next to him.
				const FVector Mark(-1500.0 * Attack, HurlingPractice::Touchline - 120.0, HurlingPractice::BallRadius);
				AHurlingPlayer* Mate = Home[7];
				AHurlingPlayer* Rival = Away[7];
				Freeze(*Pro, FVector(Mark.X + (Kind == 2 ? 0.0 : 3500.0 * Attack), Mark.Y - (Kind == 2 ? 150.0 : 1200.0), P8bProZ));
				for (AHurlingPlayer* P : Home)
				{
					if (P != Pro)
					{
						Freeze(*P, FVector(P == Mate && Kind == 0 ? Mark.X : 6000.0 * -Attack, P == Mate && Kind == 0 ? Mark.Y - 200.0 : -3000.0 + 120.0 * P->GetShirtNumber(), P8bProZ));
					}
				}
				for (AHurlingPlayer* P : Away)
				{
					Freeze(*P, FVector(P == Rival && Kind == 1 ? Mark.X : 6000.0 * Attack, P == Rival && Kind == 1 ? Mark.Y - 200.0 : -3000.0 + 120.0 * P->GetShirtNumber(), P8bProZ));
				}
				Ball.PlaceLoose(Mark - FVector(0.0, 300.0, 0.0));
				Ball.MarkTouch(Kind == 1 ? *Mate : *Rival);
				Mode->ObserveMatchBall(Mark - FVector(0.0, 300.0, 0.0), Mark + FVector(0.0, 400.0, 0.0));
				Hijacked = 0;
				Watched = 0;
				bReady = false;
				At = Now;
				Step = 3;
				break;
			}
			case 3:
			{
				const bool bSetUp = Mode->GetReadySetPiece() != HurlingMatch::ERestart::None;
				const AActor* Target = Controller->PlayerCameraManager ? Controller->PlayerCameraManager->GetViewTarget() : nullptr;
				const bool bDeadBallCam = Target && (Target->IsA<ACameraActor>() || Target->IsA<ACineCameraActor>());
				if (bSetUp)
				{
					bReady = true;
					++Watched;
					Hijacked += bDeadBallCam ? 1 : 0;
					Taker = Ball.GetCarrier();
				}
				const double Wait = Kind == 2 ? 0.6 : 3.5;
				if ((bReady && (!bSetUp || Now - At > Wait)) || Now - At > 6.0)
				{
					const TCHAR* Names[] = {TEXT("AI team-mate's sideline"), TEXT("opposition sideline"), TEXT("pro's own sideline")};
					UE_LOG(LogTemp, Display, TEXT("[PT8b] NoSetPieceHijack, %s: set up %d, taker #%d (%s), %d / %d frames on the dead-ball camera"),
						Names[Kind], bReady ? 1 : 0, Taker.IsValid() ? Taker->GetShirtNumber() : -1,
						Taker.IsValid() ? (Taker->IsHome() ? TEXT("home") : TEXT("away")) : TEXT("-"), Hijacked, Watched);
					Test.TestTrue(FString::Printf(TEXT("The %s was set up"), Names[Kind]), bReady);
					if (Kind < 2)
					{
						Test.TestTrue(FString::Printf(TEXT("The %s is not the pro's"), Names[Kind]), Taker.Get() != Pro);
						Test.TestEqual(FString::Printf(TEXT("Be a Pro, %s: the Pro camera stays on the pro (frames on the dead-ball camera)"), Names[Kind]), Hijacked, 0);
					}
					else
					{
						Test.TestTrue(TEXT("The pro takes his own sideline"), Taker.Get() == Pro);
						Test.TestTrue(FString::Printf(TEXT("Be a Pro, the pro's own sideline: the dead-ball camera frames it (%d / %d frames)"), Hijacked, Watched), Hijacked > 0);
					}
					if (++Kind == 3)
					{
						return true;
					}
					Mode->ResetDrill(*Controller, false);
					At = Now;
					Step = 4;
				}
				break;
			}
			case 4:
				if (!Mode->IsPlayStopped() && Now - At > 0.3)
				{
					Controller->SetCameraView(EHurlingCameraView::BeAPro);
					Step = 2;
				}
				break;
			default:
				return true;
			}
			return false;
		}

	private:
		void Freeze(AHurlingPlayer& Player, const FVector& Spot)
		{
			Player.ResetAt(FTransform(FRotator::ZeroRotator, Spot));
			Player.GetCharacterMovement()->StopMovementImmediately();
			Player.GetCharacterMovement()->SetComponentTickEnabled(false);
			FrozenPlayers.AddUnique(&Player);
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		const double Deadline;
		int32 Step = 0;
		int32 Kind = 0;
		double At = 0.0;
		int32 Hijacked = 0;
		int32 Watched = 0;
		bool bReady = false;
		TWeakObjectPtr<const AHurlingPlayer> Taker;
		TArray<TWeakObjectPtr<AHurlingPlayer>> FrozenPlayers;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8bProNoSetPieceHijackTest, "HurlingGame.PT.Camera.Pro.NoSetPieceHijack",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8bProNoSetPieceHijackTest::RunTest(const FString&)
{
	FP8bRig Rig;
	if (!P8bGetRig(*this, Rig))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlP8bPro::FP8bCheckSetPieces(*this, *Rig.PC));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
