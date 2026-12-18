#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "HurlCameraMetrics.h"
#include "HurlCameraTuning.h"
#include "HurlingHUD.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingGame.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSidelineCast.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "MatchCameraDirector.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "SliotarPredictor.h"
#include "SliotarStateComponent.h"

// Phase 7: built with HURL_PT7_LEGACY_RED 1 the Be a Pro camera tests compile against ad2a5e7, which has no Be a Pro view:
// they run its default (Pro Angled) view on the same fixed-player scenario and record how far it is from the follow-cam spec.
#ifndef HURL_PT7_LEGACY_RED
#define HURL_PT7_LEGACY_RED 0
#endif

// PT P8a: built with HURL_PT8A_LEGACY_RED 1 the P8a camera tests compile against 45094ef (one global zoom, no closeness
// presets, no camera settings, no stadium bounds in the tuning): presets map to its five zoom levels and checks that need an
// API it lacks report a failure. The tests that use only the new API (ZoomDepth's closeness rewrite) are left out.
#ifndef HURL_PT8A_LEGACY_RED
#define HURL_PT8A_LEGACY_RED 0
#endif
#if !HURL_PT8A_LEGACY_RED
#include "HurlCameraUserSettings.h"
#endif

// Phase 7 follow-up: built with HURL_PT7_FOLLOWUP_RED 1 the Be a Pro crossing test compiles against 96ee104 (and the first
// version of its camera), which has no off-screen ball arrow: it counts as never shown.
#ifndef HURL_PT7_FOLLOWUP_RED
#define HURL_PT7_FOLLOWUP_RED 0
#endif

namespace
{
	constexpr int32 TestFrameRates[] = {30, 60, 144};
	constexpr double LiveScenarioDurationSec = 10.2;
	/** PT P8b: the Pro camera faces the attacking goal, swinging at most this far (deg, plus spring slack), with the pro in the
	 *  lower part of the frame (his centre's median at least this far down it) and his preset's height and distance (the
	 *  distance's median within this share of it). */
	constexpr double CamTestProSwingMaxDeg = 35.75;
	constexpr double CamTestProMedianScreenYMin = 0.6;
	constexpr double CamTestProPresetDistanceTolFrac = 0.15;
	constexpr double CamTestProPresetHeightTolCm = 50.0;
	/** Phase 7 spec: the Be a Pro follow cam sits 4-6 m up and 7-10 m behind the pro (cm). */
	constexpr double CamTestProMinHeightCm = 400.0;
	constexpr double CamTestProMaxHeightCm = 600.0;
	constexpr double CamTestProMinDistanceCm = 700.0;
	constexpr double CamTestProMaxDistanceCm = 1000.0;

	enum class EPTCameraModeUnderTest : uint8
	{
		ProAngled,
		Broadcast,
		EndToEnd,
		BeAPro,
	};

	const TCHAR* ModeLabel(EPTCameraModeUnderTest Mode)
	{
		switch (Mode)
		{
		case EPTCameraModeUnderTest::ProAngled: return TEXT("ProAngled");
		case EPTCameraModeUnderTest::Broadcast: return TEXT("Broadcast");
		case EPTCameraModeUnderTest::EndToEnd:  return TEXT("EndToEnd");
		case EPTCameraModeUnderTest::BeAPro:    return TEXT("BeAPro");
		default:                                return TEXT("Unknown");
		}
	}

	EHurlingCameraView ResolveViewEnum(EPTCameraModeUnderTest Mode)
	{
		switch (Mode)
		{
		case EPTCameraModeUnderTest::ProAngled: return EHurlingCameraView::ProAngled;
		case EPTCameraModeUnderTest::Broadcast: return EHurlingCameraView::Broadcast;
		case EPTCameraModeUnderTest::EndToEnd:  return EHurlingCameraView::EndToEnd;
#if !HURL_PT7_LEGACY_RED
		case EPTCameraModeUnderTest::BeAPro:    return EHurlingCameraView::BeAPro;
#endif
		default:                                return EHurlingCameraView::ProAngled;
		}
	}

	UWorld* FindPTGameWorld()
	{
		if (!GEngine)
		{
			return nullptr;
		}
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
			{
				return W;
			}
		}
		return nullptr;
	}

	void TapKey(AHurlingPracticeController& PC, const FKey& Key)
	{
		const auto Send = [&PC, &Key](EInputEvent Event)
		{
			PC.InputKey(FInputKeyEventArgs(
				nullptr,
				FInputDeviceId::CreateFromInternalId(0),
				Key,
				Event,
				Event == IE_Pressed ? 1.f : 0.f,
				false,
				FPlatformTime::Cycles64()));
		};
		Send(IE_Pressed);
		PC.PlayerTick(1.f / 60.f);
		Send(IE_Released);
		PC.PlayerTick(1.f / 60.f);
	}

	bool SelectCameraView(AHurlingPracticeController& PC, EHurlingCameraView DesiredView)
	{
		for (int32 Attempt = 0; Attempt < static_cast<int32>(EHurlingCameraView::Count) + 1; ++Attempt)
		{
			if (PC.GetCameraView() == DesiredView)
			{
				return true;
			}
			TapKey(PC, EKeys::Gamepad_DPad_Right);
		}
		return PC.GetCameraView() == DesiredView;
	}

	struct FScenarioFrameState
	{
		FVector PlayerAPos = FVector::ZeroVector;
		FVector PlayerAVel = FVector::ZeroVector;
		FVector PlayerBPos = FVector::ZeroVector;
		FVector PlayerBVel = FVector::ZeroVector;
		bool bUsePlayerB = false;

		FVector BallPos = FVector::ZeroVector;
		FVector BallVel = FVector::ZeroVector;
		bool bAirbornePass = false;
		bool bAirborneLongStrike = false;
		bool bContestedScramble = false;
	};

	// Exact continuous-time sliotar ballistic integrator (1/1440 s fixed substeps) matching AHurlingSliotar physics.
	void EvaluateBallisticState(
		const FVector& Origin,
		const FVector& InitVel,
		double ElapsedSec,
		FVector& OutPos,
		FVector& OutVel)
	{
		using namespace HurlingPractice;
		constexpr double SubDt = 1.0 / 1440.0;
		const int32 Steps = FMath::Max(0, FMath::RoundToInt(ElapsedSec / SubDt));
		FVector Pos = Origin;
		FVector Vel = InitVel;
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

	void EvaluatePlayerAPose(double T, FVector& OutPos, FVector& OutVel)
	{
		using namespace HurlingPractice;
		const double Z = CapsuleHalfHeight + 2.0;

		const auto EvalStage1 = [Z](double U, FVector& Pos, FVector& Vel)
		{
			const double SpeedX = 740.0 * FMath::SmoothStep(0.0, 0.55, U);
			const double SpeedY = 480.0 * FMath::Sin(U * 2.4);
			Vel = FVector(SpeedX, SpeedY, 0.0);
			const double DistX = (U < 0.55)
				? 740.0 * (U * U * U / (0.55 * 0.55) - U * U * U * U / (2.0 * 0.55 * 0.55 * 0.55))
				: 740.0 * (U - 0.275);
			Pos = FVector(
				-1800.0 + DistX,
				300.0 + (480.0 / 2.4) * (1.0 - FMath::Cos(U * 2.4)),
				Z);
		};

		if (T < 0.7)
		{
			OutPos = FVector(-1800.0, 300.0, Z);
			OutVel = FVector::ZeroVector;
			return;
		}
		if (T < 2.1)
		{
			EvalStage1(T - 0.7, OutPos, OutVel);
			return;
		}

		FVector Base21, Base21Vel;
		EvalStage1(1.4, Base21, Base21Vel);

		const auto EvalStage2 = [&Base21](double U, FVector& Pos, FVector& Vel)
		{
			const double Heading = FMath::Cos(U * UE_PI * 1.35);
			Vel = FVector(
				680.0 * Heading,
				620.0 * FMath::SmoothStep(0.0, 0.6, U) * (1.0 - 0.5 * FMath::SmoothStep(0.8, 1.3, U)),
				0.0);
			Pos = FVector(
				Base21.X + (680.0 / (UE_PI * 1.35)) * FMath::Sin(U * UE_PI * 1.35),
				FMath::Min(Touchline - 280.0, Base21.Y + 420.0 * U),
				Base21.Z);
		};

		if (T < 3.4)
		{
			EvalStage2(T - 2.1, OutPos, OutVel);
			return;
		}

		FVector Base34, Base34Vel;
		EvalStage2(1.3, Base34, Base34Vel);
		const double U = FMath::Min(T - 3.4, 2.0);
		OutPos = Base34 + FVector(180.0 * U, -140.0 * U, 0.0);
		OutVel = U < 2.0 ? FVector(180.0, -140.0, 0.0) : FVector::ZeroVector;
	}

	// Deterministic continuous-time playtest camera stress scenario (identical ground truth at 30 / 60 / 144 fps):
	//   [0.0..0.7s] Static dead-zone hold
	//   [0.7..2.1s] Accelerate -> Sprint (>7.2 m/s) -> sharp 135-deg cut & deceleration across 5.5-6.5 m/s hysteresis band
	//   [2.1..3.4s] Near-touchline run (Y -> +3800 cm) + rapid 180-deg sprint cut
	//   [3.4..4.8s] 18 m pass + active-player switch to PlayerB (tests target-switch spring & pass framing)
	//   [4.8..7.5s] 55 m long strike upfield while active player advances toward landing zone (tests landing-point lead + safe frame)
	//   [7.5..9.0s] Contested loose scramble with jittery micro-bounces + possession turnover
	//   [9.0..10.2s] Smooth settle to stationary dead zone
	FScenarioFrameState EvaluateLiveScenario(double T)
	{
		using namespace HurlingPractice;
		const double Z = CapsuleHalfHeight + 2.0;
		FScenarioFrameState S;

		constexpr double PassStartT = 3.5;              // Exact integer frame at 30/60/144 fps (105 / 210 / 504)
		constexpr double SwitchT = 11.0 / 3.0;          // 3.6667 s -> exact integer frame (110 / 220 / 528)
		constexpr double CatchT = 25.0 / 6.0;           // 4.1667 s -> exact integer frame (125 / 250 / 600)
		constexpr double StrikeStartT = 5.0;            // Exact integer frame (150 / 300 / 720)
		constexpr double ScrambleStartT = 7.5;          // Exact integer frame (225 / 450 / 1080)
		constexpr double FinalCatchT = 9.0;             // Exact integer frame (270 / 540 / 1296)
		constexpr double PassDur = CatchT - PassStartT; // 2/3 s
		constexpr double CarryDur = StrikeStartT - CatchT; // 5/6 s
		constexpr double FlightDur = ScrambleStartT - StrikeStartT; // 2.5 s

		EvaluatePlayerAPose(T, S.PlayerAPos, S.PlayerAVel);

		FVector AtPassA, AtPassAVel;
		EvaluatePlayerAPose(PassStartT, AtPassA, AtPassAVel);

		// Player B continuous path (teammate 16.5 m ahead-infield, catches pass at CatchT, strikes long at StrikeStartT, chases downfield)
		const FVector BStart(AtPassA.X + 1650.0, FMath::Clamp(AtPassA.Y - 900.0, -2500.0, 2500.0), Z);
		if (T < CatchT - 1e-6)
		{
			S.PlayerBPos = BStart;
			S.PlayerBVel = FVector::ZeroVector;
		}
		else if (T < StrikeStartT - 1e-6)
		{
			const double U = T - CatchT;
			S.PlayerBPos = BStart + FVector(280.0 * U, -90.0 * U, 0.0);
			S.PlayerBVel = FVector(280.0, -90.0, 0.0);
		}
		else if (T < ScrambleStartT - 1e-6)
		{
			const double U = T - StrikeStartT;
			const FVector StrikeStart = BStart + FVector(280.0 * CarryDur, -90.0 * CarryDur, 0.0);
			// Active player follows the long strike downfield at strong running pace (~6.2 m/s)
			const double Dist = 620.0 * U;
			S.PlayerBPos = StrikeStart + FVector(Dist, -80.0 * U, 0.0);
			S.PlayerBVel = FVector(620.0, -80.0, 0.0);
		}
		else if (T < FinalCatchT - 1e-6)
		{
			const double U = T - ScrambleStartT;
			const FVector At75 = BStart + FVector(280.0 * CarryDur + 620.0 * FlightDur, -90.0 * CarryDur - 80.0 * FlightDur, 0.0);
			S.PlayerBPos = At75 + FVector(420.0 * U, 110.0 * FMath::Sin(U * 2.1), 0.0);
			S.PlayerBVel = FVector(420.0, 110.0 * 2.1 * FMath::Cos(U * 2.1), 0.0);
		}
		else
		{
			const double U = T - FinalCatchT;
			const FVector At90 = BStart + FVector(280.0 * CarryDur + 620.0 * FlightDur + 420.0 * 1.5, -90.0 * CarryDur - 80.0 * FlightDur + 110.0 * FMath::Sin(1.5 * 2.1), 0.0);
			// Decelerate smoothly to a complete stop by t=9.5 to exercise dead zone settling
			const double StopAlpha = FMath::SmoothStep(0.0, 0.5, U);
			S.PlayerBPos = At90 + FVector(90.0 * StopAlpha, 0.0, 0.0);
			S.PlayerBVel = U < 0.5 ? FVector(180.0 * (1.0 - StopAlpha), 0.0, 0.0) : FVector::ZeroVector;
		}

		// Active player & sliotar timeline
		if (T < PassStartT - 1e-6)
		{
			S.bUsePlayerB = false;
			// Carried ball + subtle hand/solo bob to verify camera tracks smooth visual root, not hand jitter
			S.BallPos = S.PlayerAPos + FVector(38.0, 18.0, 14.0 + 9.0 * FMath::Sin(T * 18.0));
			S.BallVel = S.PlayerAVel;
		}
		else if (T < CatchT - 1e-6)
		{
			S.bUsePlayerB = (T >= SwitchT - 1e-6); // Switch to receiver mid-pass (tests target-switch spring!)
			S.bAirbornePass = true;
			const FVector PassOrigin = AtPassA + FVector(35.0, 0.0, 20.0);
			const FVector PassVel = (BStart + FVector(0.0, 0.0, 30.0) - PassOrigin) / PassDur + FVector(0.0, 0.0, 0.5 * 980.0 * PassDur);
			EvaluateBallisticState(PassOrigin, PassVel, T - PassStartT, S.BallPos, S.BallVel);
		}
		else if (T < StrikeStartT - 1e-6)
		{
			S.bUsePlayerB = true;
			S.BallPos = S.PlayerBPos + FVector(36.0, 16.0, 12.0);
			S.BallVel = S.PlayerBVel;
		}
		else if (T < ScrambleStartT - 1e-6)
		{
			S.bUsePlayerB = true;
			S.bAirborneLongStrike = true;
			const FVector StrikeOrigin = BStart + FVector(280.0 * CarryDur + 40.0, -90.0 * CarryDur, 20.0);
			// ~55 m lofted hurling strike (25.5 m/s forward, 13.8 m/s up -> ~2.5 s hang time!)
			const FVector StrikeVel(2550.0, -120.0, 1380.0);
			EvaluateBallisticState(StrikeOrigin, StrikeVel, T - StrikeStartT, S.BallPos, S.BallVel);
		}
		else if (T < FinalCatchT - 1e-6)
		{
			S.bUsePlayerB = true;
			S.bContestedScramble = true;
			const FVector StrikeOrigin = BStart + FVector(280.0 * CarryDur + 40.0, -90.0 * CarryDur, 20.0);
			FVector LandPos, LandVel;
			EvaluateBallisticState(StrikeOrigin, FVector(2550.0, -120.0, 1380.0), FlightDur, LandPos, LandVel);
			const double U = T - ScrambleStartT;
			// Rapid loose-ball bounce & scramble jitter around landing area
			S.BallPos = FVector(
				LandPos.X + 45.0 * FMath::Sin(U * 14.0),
				LandPos.Y + 60.0 * FMath::Cos(U * 11.0),
				BallRadius + FMath::Abs(48.0 * FMath::Sin(U * 16.0)));
			S.BallVel = FVector(630.0 * FMath::Cos(U * 14.0), -660.0 * FMath::Sin(U * 11.0), 0.0);
		}
		else
		{
			S.bUsePlayerB = true;
			S.BallPos = S.PlayerBPos + FVector(36.0, 16.0, 12.0);
			S.BallVel = S.PlayerBVel;
		}

		return S;
	}

	/** Executes the deterministic live-play scenario at a specific fixed FPS and captures full camera telemetry. */
	/** PT P8a: selects the camera's closeness preset (0 = closest .. 4 = widest); 45094ef maps it to its global zoom level. */
	void P8aSetCloseness(AHurlingPracticeController& PC, EHurlingCameraView View, int32 Preset)
	{
#if HURL_PT8A_LEGACY_RED
		(void)View;
		PC.SetCameraZoomLevel(static_cast<EHurlingCameraZoom>(FMath::Clamp(Preset, 0, 4)));
#else
		PC.SetCameraCloseness(View, Preset);
#endif
	}

	int32 P8aGetCloseness(const AHurlingPracticeController& PC, EHurlingCameraView View)
	{
#if HURL_PT8A_LEGACY_RED
		(void)View;
		return static_cast<int32>(PC.GetCameraZoomLevel());
#else
		return PC.GetCameraCloseness(View);
#endif
	}

	bool RunLiveScenarioAtFps(
		FAutomationTestBase& Test,
		EPTCameraModeUnderTest Mode,
		int32 FixedFps,
		TArray<FHurlCameraTelemetrySample>& OutSamples,
		int32 ClosenessPreset = INDEX_NONE,
		TArray<uint8>* OutBallArrow = nullptr,
		double* OutAttackSign = nullptr)
	{
		OutSamples.Reset();
		if (OutBallArrow)
		{
			OutBallArrow->Reset();
		}
		UWorld* W = FindPTGameWorld();
		if (!Test.TestNotNull(TEXT("Active game world available"), W))
		{
			return false;
		}
		auto* PC = W->GetFirstPlayerController<AHurlingPracticeController>();
		auto* GameMode = W->GetAuthGameMode<AHurlingPracticeMode>();
		if (!Test.TestNotNull(TEXT("PracticeController available"), PC) || !Test.TestNotNull(TEXT("PracticeMode available"), GameMode))
		{
			return false;
		}
		auto* CamMgr = Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager);
		auto* Director = W->GetSubsystem<UMatchCameraDirector>();
		auto* Ball = GameMode->GetSliotar();
		if (!Test.TestNotNull(TEXT("AHurlPlayerCameraManager active"), CamMgr)
			|| !Test.TestNotNull(TEXT("UMatchCameraDirector active"), Director)
			|| !Test.TestNotNull(TEXT("AHurlingSliotar active"), Ball))
		{
			return false;
		}
		auto* StateComp = Ball->GetStateComponent();
		if (!Test.TestNotNull(TEXT("USliotarStateComponent attached"), StateComp))
		{
			return false;
		}

		// Ensure we have two distinct home players (PlayerA and PlayerB) regardless of prior map/mode state
		const auto& HomeTeam = GameMode->GetMatchTeam(true);
		AHurlingPlayer* PlayerA = HomeTeam.Num() > 7 ? HomeTeam[7].Get() : Cast<AHurlingPlayer>(PC->GetPawn());
		AHurlingPlayer* PlayerB = HomeTeam.Num() > 10 ? HomeTeam[10].Get() : nullptr;
		AHurlingPlayer* SpawnedTempB = nullptr;
		if (!PlayerB && PlayerA)
		{
			FActorSpawnParameters SpawnParams;
			SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			SpawnedTempB = W->SpawnActor<AHurlingPlayer>(PlayerA->GetClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
			PlayerB = SpawnedTempB;
		}
		if (!Test.TestNotNull(TEXT("PlayerA available"), PlayerA) || !Test.TestNotNull(TEXT("PlayerB available"), PlayerB))
		{
			if (SpawnedTempB) { SpawnedTempB->Destroy(); }
			return false;
		}

		const EHurlingCameraView TargetView = ResolveViewEnum(Mode);
		// Be a Pro plays one fixed hurler: the camera stays on PlayerA for the whole scenario (no switch to the receiver).
		const bool bFixedPlayer = Mode == EPTCameraModeUnderTest::BeAPro;
		if (bFixedPlayer)
		{
			// The follow cam joins the D-pad cycle only in a Be a Pro match, so the scenario selects it directly.
			PC->SetCameraView(TargetView);
		}
		if (!Test.TestTrue(FString::Printf(TEXT("Select camera mode %s"), ModeLabel(Mode)), SelectCameraView(*PC, TargetView)))
		{
			return false;
		}
		const int32 SavedPreset = P8aGetCloseness(*PC, TargetView);
		if (ClosenessPreset != INDEX_NONE)
		{
			P8aSetCloseness(*PC, TargetView, ClosenessPreset);
		}

		const float Dt = 1.f / static_cast<float>(FixedFps);
		const int32 TotalFrames = FMath::RoundToInt(LiveScenarioDurationSec * static_cast<double>(FixedFps));

		// Reset initial world poses cleanly before frame 0
		const FScenarioFrameState Init = EvaluateLiveScenario(0.0);
		Ball->PlaceLoose(Init.BallPos);
		PlayerA->SetActorLocationAndRotation(Init.PlayerAPos, FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
		PlayerB->SetActorLocationAndRotation(Init.PlayerBPos, FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
		if (auto* MoveA = PlayerA->GetCharacterMovement()) { MoveA->Velocity = FVector::ZeroVector; }
		if (auto* MoveB = PlayerB->GetCharacterMovement()) { MoveB->Velocity = FVector::ZeroVector; }
		Ball->SetActorLocation(Init.BallPos, false, nullptr, ETeleportType::TeleportPhysics);

		PC->SelectHurler(*PlayerA, false);
		Director->BindToSliotar(Ball);
		StateComp->ResetState();
		StateComp->NotifyPossessionGained(PlayerA, true);
		StateComp->UpdatePostPhysicsState(Init.BallPos, FVector::ZeroVector, Dt);
		Director->ResetDirector(true);
		CamMgr->ResetCameraRig();

		bool bFiredPass = false;
		bool bFiredCatch = false;
		bool bFiredLongStrike = false;
		bool bFiredLoose = false;
		bool bFiredFinalCatch = false;
		bool bSwitchedToB = false;

		OutSamples.Reserve(TotalFrames);

		for (int32 Frame = 0; Frame < TotalFrames; ++Frame)
		{
			const double T = static_cast<double>(Frame) / static_cast<double>(FixedFps);
			const FScenarioFrameState St = EvaluateLiveScenario(T);

			PlayerA->SetActorLocation(St.PlayerAPos, false, nullptr, ETeleportType::TeleportPhysics);
			PlayerB->SetActorLocation(St.PlayerBPos, false, nullptr, ETeleportType::TeleportPhysics);
			if (auto* MoveA = PlayerA->GetCharacterMovement()) { MoveA->Velocity = St.PlayerAVel; }
			if (auto* MoveB = PlayerB->GetCharacterMovement()) { MoveB->Velocity = St.PlayerBVel; }
			Ball->SetActorLocation(St.BallPos, false, nullptr, ETeleportType::TeleportPhysics);

			// Fire authoritative ball & switch events at their exact continuous-time crossings
			if (!bFiredPass && St.bAirbornePass)
			{
				bFiredPass = true;
				StateComp->NotifyStrike(PlayerA, PlayerB, St.BallPos, St.BallVel, false, false);
			}
			if (!bSwitchedToB && St.bUsePlayerB && !bFixedPlayer)
			{
				bSwitchedToB = true;
				PC->SelectHurler(*PlayerB, true);
			}
			if (!bFiredCatch && T >= (25.0 / 6.0) - 1e-6)
			{
				bFiredCatch = true;
				StateComp->NotifyPossessionGained(PlayerB, true);
			}
			if (!bFiredLongStrike && St.bAirborneLongStrike)
			{
				bFiredLongStrike = true;
				StateComp->NotifyStrike(PlayerB, nullptr, St.BallPos, St.BallVel, false, false);
			}
			if (!bFiredLoose && St.bContestedScramble)
			{
				bFiredLoose = true;
				StateComp->NotifyLoose(St.BallPos, PlayerB);
			}
			if (!bFiredFinalCatch && T >= 9.0 - 1e-6)
			{
				bFiredFinalCatch = true;
				StateComp->NotifyPossessionGained(PlayerB, false);
			}

			StateComp->UpdatePostPhysicsState(St.BallPos, St.BallVel, Dt);
			PC->UpdateCameraManager(Dt);

			const FMinimalViewInfo& POV = CamMgr->GetCameraCacheView();
			const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : CamMgr->ResolveViewportAspectRatio();
			const AHurlingPlayer* ActivePlayer = St.bUsePlayerB && !bFixedPlayer ? PlayerB : PlayerA;

			FHurlCameraTelemetrySample Sample;
			Sample.TimeSec = T;
			Sample.DeltaSec = Dt;
			Sample.Location = POV.Location;
			Sample.Rotation = POV.Rotation;
			Sample.FovDeg = POV.FOV;
			Sample.Aspect = Aspect;
			Sample.bInPlay = true;
			Sample.bReplay = false;
			Sample.bCut = (Frame == 0) || CamMgr->bGameCameraCutThisFrame || CamMgr->DidRigCut();
			Sample.bBallInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
				St.BallPos, POV.Location, POV.Rotation, POV.FOV, Aspect, Sample.BallUV);
			Sample.bPlayerInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
				ActivePlayer->GetActorLocation(), POV.Location, POV.Rotation, POV.FOV, Aspect, Sample.PlayerUV);
			const FVector FeetPos = ActivePlayer->GetActorLocation() - FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight);
			Sample.PlayerScreenHeightFrac = HurlCameraMetrics::ComputePlayerScreenHeightFrac(
				FeetPos, HurlingPractice::CapsuleHalfHeight * 2.0, POV.Location, POV.Rotation, POV.FOV, Aspect);

			OutSamples.Add(Sample);
			if (OutBallArrow)
			{
				OutBallArrow->Add(CamMgr->IsBallOffScreen() ? 1 : 0);
			}
		}
		if (OutAttackSign)
		{
			*OutAttackSign = PlayerA->AttackEnd() < 0.0 ? -1.0 : 1.0;
		}

		// Leave clean camera state
		PC->SelectHurler(*PlayerA, false);
		P8aSetCloseness(*PC, TargetView, SavedPreset);
		if (bFixedPlayer)
		{
			PC->SetCameraView(EHurlingCameraView::ProAngled);
		}
		if (SpawnedTempB)
		{
			SpawnedTempB->Destroy();
		}
		return true;
	}

	/** Records a realistic scoring sequence and plays back the replay at the specified fixed FPS. */
	bool RunReplayScenarioAtFps(
		FAutomationTestBase& Test,
		int32 FixedFps,
		TArray<FHurlCameraTelemetrySample>& OutSamples,
		int32& OutRecordedFrames,
		double& OutRecordedSpanSec,
		double& OutMeanSampleDt,
		double& OutMaxSampleDt)
	{
		OutSamples.Reset();
		OutRecordedFrames = 0;
		OutRecordedSpanSec = 0.0;
		OutMeanSampleDt = 0.0;
		OutMaxSampleDt = 0.0;

		UWorld* W = FindPTGameWorld();
		if (!Test.TestNotNull(TEXT("Active game world available for replay"), W))
		{
			return false;
		}
		auto* PC = W->GetFirstPlayerController<AHurlingPracticeController>();
		auto* GameMode = W->GetAuthGameMode<AHurlingPracticeMode>();
		auto* Replay = W->GetSubsystem<UHurlingReplaySubsystem>();
		if (!Test.TestNotNull(TEXT("PracticeController"), PC)
			|| !Test.TestNotNull(TEXT("PracticeMode"), GameMode)
			|| !Test.TestNotNull(TEXT("UHurlingReplaySubsystem"), Replay))
		{
			return false;
		}
		auto* CamMgr = Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager);
		auto* Ball = GameMode->GetSliotar();
		if (!Test.TestNotNull(TEXT("CamMgr"), CamMgr) || !Test.TestNotNull(TEXT("Ball"), Ball))
		{
			return false;
		}

		const auto& HomeTeam = GameMode->GetMatchTeam(true);
		const auto& AwayTeam = GameMode->GetMatchTeam(false);
		AHurlingPlayer* Scorer = HomeTeam.Num() > 13 ? HomeTeam[13].Get() : Cast<AHurlingPlayer>(PC->GetPawn());
		if (!Test.TestNotNull(TEXT("Scorer available"), Scorer))
		{
			return false;
		}
		TArray<TObjectPtr<AHurlingPlayer>> LocalHome;
		if (HomeTeam.Num() == 0)
		{
			LocalHome.Add(Scorer);
		}
		const TArray<TObjectPtr<AHurlingPlayer>>& RecordHome = HomeTeam.Num() > 0 ? HomeTeam : LocalHome;

		const bool bPrevAllow = Replay->GetAllowInAutomation();
		Replay->SetAllowInAutomation(true);
		Replay->ResetBuffer();
		Replay->SetReplayCameraAngle(EHurlReplayCamAngle::LowTracking, true);

		// Place an obstructing away player right along the LowTracking path so the 150 cm lens occlusion guard is exercised!
		AHurlingPlayer* Blocker = AwayTeam.Num() > 4 ? AwayTeam[4].Get() : nullptr;

		// Record 3.2 s of realistic buildup -> strike at t=1.8s -> goal crossing at t=3.2s at FixedFps.
		Ball->PlaceLoose(FVector(3800.0, -240.0, HurlingPractice::BallRadius));
		const float Dt = 1.f / static_cast<float>(FixedFps);
		constexpr double RecordDurationSec = 3.2;
		const int32 RecordSteps = FMath::RoundToInt(RecordDurationSec * static_cast<double>(FixedFps));
		const double Z = HurlingPractice::CapsuleHalfHeight + 2.0;

		for (int32 I = 0; I < RecordSteps; ++I)
		{
			const double T = static_cast<double>(I) / static_cast<double>(FixedFps);
			const FVector ScorerPos(3800.0 + 620.0 * FMath::Min(T, 2.2), -240.0 + 90.0 * T, Z);
			Scorer->SetActorLocationAndRotation(ScorerPos, FRotator(0.0, 5.0, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
			if (Blocker)
			{
				// Positioned on the LowTracking sideline arc (~5600, -1040, 93) to stress smooth occlusion avoidance
				Blocker->SetActorLocationAndRotation(FVector(5600.0, -1040.0, Z), FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
			}

			FVector BallPos = ScorerPos + FVector(38.0, 14.0, 18.0);
			if (T >= 1.8)
			{
				const FVector StrikeOrigin(3800.0 + 620.0 * 1.8 + 40.0, -240.0 + 90.0 * 1.8, Z + 20.0);
				FVector DummyVel;
				EvaluateBallisticState(StrikeOrigin, FVector(2400.0, 80.0, 480.0), T - 1.8, BallPos, DummyVel);
			}
			Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
			Replay->RecordFrame(Dt, Ball, RecordHome, AwayTeam);
		}

		OutRecordedFrames = Replay->GetBufferedFrameCount();
		OutRecordedSpanSec = Replay->GetBufferedDurationSeconds();
		if (OutRecordedFrames > 1)
		{
			OutMeanSampleDt = OutRecordedSpanSec / static_cast<double>(OutRecordedFrames - 1);
			OutMaxSampleDt = OutMeanSampleDt;
		}

		// Trigger a 4.8 s slow-motion replay (0.45x -> 2.16 s history covering buildup + strike + goal!)
		const FVector GoalFocus(HurlingPractice::GoalLine, 0.0, 140.0);
		Replay->TriggerScoreReplay(true, 1.0, GoalFocus, 4.8f, 0.45f);
		if (!Test.TestTrue(TEXT("Replay entered playback"), Replay->IsPlayingReplay()))
		{
			Replay->SetAllowInAutomation(bPrevAllow);
			return false;
		}

		const int32 MaxPlayFrames = FMath::RoundToInt(5.5 * static_cast<double>(FixedFps));
		FVector PrevCamPos = FVector::ZeroVector;
		EHurlReplayCamAngle PrevAngle = Replay->GetActiveReplayCameraAngle();
		for (int32 Frame = 0; Frame < MaxPlayFrames && Replay->IsPlayingReplay(); ++Frame)
		{
			const double T = static_cast<double>(Frame) / static_cast<double>(FixedFps);
			if (Frame > 0)
			{
				Replay->TickReplay(Dt, PC);
			}
			if (!Replay->IsPlayingReplay())
			{
				break;
			}
			PC->UpdateCameraManager(Dt);

			const FMinimalViewInfo& POV = CamMgr->GetCameraCacheView();
			const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : CamMgr->ResolveViewportAspectRatio();
			const EHurlReplayCamAngle CurAngle = Replay->GetActiveReplayCameraAngle();
			const bool bAngleCut = (Frame == 0) || (CurAngle != PrevAngle);
			PrevAngle = CurAngle;

			// Compute nearest character capsule distance to lens (players + sideline officials)
			float MinOccDist = 10000.f;
			for (const AHurlingPlayer* P : RecordHome)
			{
				if (IsValid(P))
				{
					MinOccDist = FMath::Min(MinOccDist, static_cast<float>(FVector::Dist(POV.Location, P->GetActorLocation())));
				}
			}
			for (const AHurlingPlayer* P : AwayTeam)
			{
				if (IsValid(P))
				{
					MinOccDist = FMath::Min(MinOccDist, static_cast<float>(FVector::Dist(POV.Location, P->GetActorLocation())));
				}
			}

			const FVector BallLoc = Ball->GetActorLocation();
			FHurlCameraTelemetrySample Sample;
			Sample.TimeSec = T;
			Sample.DeltaSec = Dt;
			Sample.Location = POV.Location;
			Sample.Rotation = POV.Rotation;
			Sample.FovDeg = POV.FOV;
			Sample.Aspect = Aspect;
			Sample.bInPlay = false;
			Sample.bReplay = true;
			Sample.bCut = bAngleCut;
			Sample.bBallInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
				BallLoc, POV.Location, POV.Rotation, POV.FOV, Aspect, Sample.BallUV);
			Sample.bPlayerInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
				Scorer->GetActorLocation(), POV.Location, POV.Rotation, POV.FOV, Aspect, Sample.PlayerUV);
			Sample.bReplaySubjectInCentral60 = UHurlingReplaySubsystem::IsSubjectInCentral60Frame(
				POV.Location, POV.Rotation, POV.FOV, BallLoc)
				|| UHurlingReplaySubsystem::IsSubjectInCentral60Frame(
					POV.Location, POV.Rotation, POV.FOV, Scorer->GetActorLocation() + FVector(0.0, 0.0, 45.0));
			Sample.ReplayMinOccluderDistCm = MinOccDist;
			Sample.ReplayShotIndex = static_cast<int32>(CurAngle);
			OutSamples.Add(Sample);
			PrevCamPos = POV.Location;
		}

		Replay->SkipReplay();
		Replay->ResetBuffer();
		Replay->SetAllowInAutomation(bPrevAllow);
		return true;
	}

	/**
	 * Phase 7: the Be a Pro camera must be a follow cam on the fixed hurler, 4-6 m up and 7-10 m behind him (cm).
	 * Height holds on every frame; the distance is the follow spring's, so it is held on the median and reported in full.
	 */
	void CheckBeAProFollowGeometry(FAutomationTestBase& Test, const TArray<FHurlCameraTelemetrySample>& Samples, int32 Fps, const TCHAR* Tag,
		double AttackSign, int32 ClosenessPreset = INDEX_NONE)
	{
		TArray<double> Heights;
		TArray<double> Distances;
		TArray<double> ProScreenY;
		double WorstYawOff = 0.0;
		const double AttackYaw = AttackSign >= 0.0 ? 0.0 : 180.0;
		for (const FHurlCameraTelemetrySample& S : Samples)
		{
			if (S.bCut)
			{
				continue;
			}
			const FVector Pro = EvaluateLiveScenario(S.TimeSec).PlayerAPos;
			Heights.Add(S.Location.Z);
			Distances.Add(FVector::Dist2D(S.Location, Pro));
			ProScreenY.Add(S.PlayerUV.Y);
			WorstYawOff = FMath::Max(WorstYawOff, FMath::Abs(FMath::FindDeltaAngleDegrees(AttackYaw, static_cast<double>(S.Rotation.Yaw))));
		}
		ProScreenY.Sort();
		const double MedianProY = ProScreenY.Num() ? ProScreenY[ProScreenY.Num() / 2] : 0.0;
		// PT P8b: the FIFA-style Pro camera faces the attacking goal (no orbit) with the pro in the lower part of the frame.
		Test.AddInfo(FString::Printf(TEXT("[PT.Camera.%s.BeAPro @ %dfps] yaw at most %.1f deg off the attack; the pro's centre at median %.3f of the screen height"),
			Tag, Fps, WorstYawOff, MedianProY));
		Test.TestTrue(FString::Printf(TEXT("BeAPro @ %dfps: the lens faces the attacking goal, swinging at most %.0f deg (worst %.1f)"), Fps, CamTestProSwingMaxDeg, WorstYawOff),
			WorstYawOff <= CamTestProSwingMaxDeg);
		Test.TestTrue(FString::Printf(TEXT("BeAPro @ %dfps: the pro sits in the lower part of the frame (median %.3f >= %.2f)"), Fps, MedianProY, CamTestProMedianScreenYMin),
			MedianProY >= CamTestProMedianScreenYMin);
		if (ClosenessPreset != INDEX_NONE && Heights.Num() > 0)
		{
			Heights.Sort();
			Distances.Sort();
			const FHurlCameraClosenessPreset& P = UHurlCameraTuning::GetDefault().GetClosenessPreset(ResolveViewEnum(EPTCameraModeUnderTest::BeAPro), ClosenessPreset);
			const double MedianDistance = Distances[Distances.Num() / 2];
			Test.AddInfo(FString::Printf(TEXT("[PT.Camera.%s.BeAPro preset %d @ %dfps] height %.2f..%.2f m | distance median %.2f m (preset %.2f m / %.2f m)"),
				Tag, ClosenessPreset, Fps, Heights[0] / 100.0, Heights.Last() / 100.0, MedianDistance / 100.0, P.HeightCm / 100.0, P.DistanceCm / 100.0));
			Test.TestTrue(FString::Printf(TEXT("BeAPro preset %d @ %dfps: height %.2f..%.2f m at the preset's %.2f m"), ClosenessPreset, Fps, Heights[0] / 100.0,
				Heights.Last() / 100.0, P.HeightCm / 100.0),
				FMath::Abs(Heights[0] - P.HeightCm) <= CamTestProPresetHeightTolCm && FMath::Abs(Heights.Last() - P.HeightCm) <= CamTestProPresetHeightTolCm);
			Test.TestTrue(FString::Printf(TEXT("BeAPro preset %d @ %dfps: median distance %.2f m at the preset's %.2f m"), ClosenessPreset, Fps, MedianDistance / 100.0,
				P.DistanceCm / 100.0), FMath::Abs(MedianDistance - P.DistanceCm) <= P.DistanceCm * CamTestProPresetDistanceTolFrac);
			return;
		}
		if (!Test.TestTrue(TEXT("Be a Pro scenario produced non-cut frames"), Heights.Num() > 0))
		{
			return;
		}
		Heights.Sort();
		Distances.Sort();
		const double MedianDistance = Distances[Distances.Num() / 2];
		const double P05Distance = Distances[Distances.Num() / 20];
		const double P95Distance = Distances[Distances.Num() - 1 - Distances.Num() / 20];
		Test.AddInfo(FString::Printf(TEXT("[PT.Camera.%s.BeAPro @ %dfps] height %.2f..%.2f m (median %.2f) | distance %.2f..%.2f m (p05 %.2f, median %.2f, p95 %.2f)"),
			Tag, Fps, Heights[0] / 100.0, Heights.Last() / 100.0, Heights[Heights.Num() / 2] / 100.0,
			Distances[0] / 100.0, Distances.Last() / 100.0, P05Distance / 100.0, MedianDistance / 100.0, P95Distance / 100.0));
		Test.TestTrue(FString::Printf(TEXT("BeAPro @ %dfps: camera height %.2f..%.2f m inside 4-6 m"), Fps, Heights[0] / 100.0, Heights.Last() / 100.0),
			Heights[0] >= CamTestProMinHeightCm && Heights.Last() <= CamTestProMaxHeightCm);
		Test.TestTrue(FString::Printf(TEXT("BeAPro @ %dfps: follow distance median %.2f m inside 7-10 m"), Fps, MedianDistance / 100.0),
			MedianDistance >= CamTestProMinDistanceCm && MedianDistance <= CamTestProMaxDistanceCm);
	}

	bool RunModeJitterTest(FAutomationTestBase& Test, EPTCameraModeUnderTest Mode, int32 ClosenessPreset = INDEX_NONE)
	{
		using namespace HurlCameraMetrics;
		TArray<FHurlCameraTelemetrySample> Runs[3];
		for (int32 Idx = 0; Idx < 3; ++Idx)
		{
			const int32 Fps = TestFrameRates[Idx];
			double Attack = 1.0;
			if (!RunLiveScenarioAtFps(Test, Mode, Fps, Runs[Idx], ClosenessPreset, nullptr, &Attack))
			{
				return false;
			}
			if (Mode == EPTCameraModeUnderTest::BeAPro)
			{
				CheckBeAProFollowGeometry(Test, Runs[Idx], Fps, TEXT("Jitter"), Attack, ClosenessPreset);
			}
			const FHurlCameraMetricsReport R = Evaluate(Runs[Idx], false);
			Test.AddInfo(FString::Printf(TEXT("[PT.Camera.Jitter.%s @ %dfps] %s"), ModeLabel(Mode), Fps, *R.ToSummaryString()));

			Test.TestTrue(
				FString::Printf(TEXT("%s @ %dfps: Position jitter RMS %.3f cm < %.2f cm"), ModeLabel(Mode), Fps, R.PositionJitterRmsCm, TargetPosJitterRmsCm),
				R.SmoothnessEvaluatedSamples > 0 && R.PositionJitterRmsCm < TargetPosJitterRmsCm);
			Test.TestTrue(
				FString::Printf(TEXT("%s @ %dfps: Position jitter max %.3f cm < %.2f cm"), ModeLabel(Mode), Fps, R.PositionJitterMaxCm, TargetPosJitterMaxCm),
				R.SmoothnessEvaluatedSamples > 0 && R.PositionJitterMaxCm < TargetPosJitterMaxCm);
			Test.TestTrue(
				FString::Printf(TEXT("%s @ %dfps: Rotation jitter RMS %.4f deg < %.3f deg"), ModeLabel(Mode), Fps, R.RotationJitterRmsDeg, TargetRotJitterRmsDeg),
				R.SmoothnessEvaluatedSamples > 0 && R.RotationJitterRmsDeg < TargetRotJitterRmsDeg);
			Test.TestTrue(
				FString::Printf(TEXT("%s @ %dfps: Rotation jitter max %.4f deg < %.3f deg"), ModeLabel(Mode), Fps, R.RotationJitterMaxDeg, TargetRotJitterMaxDeg),
				R.SmoothnessEvaluatedSamples > 0 && R.RotationJitterMaxDeg < TargetRotJitterMaxDeg);
			Test.TestTrue(
				FString::Printf(TEXT("%s @ %dfps: Direction reversals %.2f /min < %.2f /min (%d frames)"), ModeLabel(Mode), Fps, R.DirectionReversalsPerMin, TargetReversalsPerMin, R.DirectionReversalFrames),
				R.DirectionReversalsPerMin < TargetReversalsPerMin);
		}

		// Frame-time independence: 30 vs 60 vs 144 fps camera paths must match within 5 cm!
		const FHurlPathComparisonResult Cmp30_60 = ComparePaths(Runs[0], Runs[1]);
		const FHurlPathComparisonResult Cmp60_144 = ComparePaths(Runs[1], Runs[2]);
		const FHurlPathComparisonResult Cmp30_144 = ComparePaths(Runs[0], Runs[2]);
		Test.AddInfo(FString::Printf(TEXT("[PT.Camera.Jitter.%s FrameTimeDiff] 30v60=%.2fcm@%.2fs (rms %.2f) | 60v144=%.2fcm@%.2fs (rms %.2f) | 30v144=%.2fcm@%.2fs (rms %.2f)"),
			ModeLabel(Mode), Cmp30_60.MaxDiffCm, Cmp30_60.MaxDiffAtTimeSec, Cmp30_60.RmsDiffCm,
			Cmp60_144.MaxDiffCm, Cmp60_144.MaxDiffAtTimeSec, Cmp60_144.RmsDiffCm,
			Cmp30_144.MaxDiffCm, Cmp30_144.MaxDiffAtTimeSec, Cmp30_144.RmsDiffCm));

		Test.TestTrue(
			FString::Printf(TEXT("%s: 30 vs 60 fps path max diff %.2f cm < %.1f cm"), ModeLabel(Mode), Cmp30_60.MaxDiffCm, TargetFrameTimeMatchCm),
			Cmp30_60.ComparedSamples > 20 && Cmp30_60.MaxDiffCm < TargetFrameTimeMatchCm);
		Test.TestTrue(
			FString::Printf(TEXT("%s: 60 vs 144 fps path max diff %.2f cm < %.1f cm"), ModeLabel(Mode), Cmp60_144.MaxDiffCm, TargetFrameTimeMatchCm),
			Cmp60_144.ComparedSamples > 20 && Cmp60_144.MaxDiffCm < TargetFrameTimeMatchCm);
		Test.TestTrue(
			FString::Printf(TEXT("%s: 30 vs 144 fps path max diff %.2f cm < %.1f cm"), ModeLabel(Mode), Cmp30_144.MaxDiffCm, TargetFrameTimeMatchCm),
			Cmp30_144.ComparedSamples > 20 && Cmp30_144.MaxDiffCm < TargetFrameTimeMatchCm);
		return true;
	}

	bool RunModeFramingTest(FAutomationTestBase& Test, EPTCameraModeUnderTest Mode, int32 ClosenessPreset = INDEX_NONE)
	{
		using namespace HurlCameraMetrics;
		const float GlobalMinFov = UHurlCameraTuning::GetDefault().GlobalMinFovDeg;
		for (int32 Fps : TestFrameRates)
		{
			TArray<FHurlCameraTelemetrySample> Samples;
			TArray<uint8> BallArrow;
			double Attack = 1.0;
			if (!RunLiveScenarioAtFps(Test, Mode, Fps, Samples, ClosenessPreset, &BallArrow, &Attack))
			{
				return false;
			}
			const FHurlCameraMetricsReport R = Evaluate(Samples, false);
			const bool bPro = Mode == EPTCameraModeUnderTest::BeAPro;
			Test.AddInfo(FString::Printf(TEXT("[PT.Camera.Framing.%s @ %dfps] %s"), ModeLabel(Mode), Fps, *R.ToSummaryString()));
			if (Fps == 60 && (R.BallSafeFramePct < TargetBallSafeFramePct || R.PlayerSafeFramePct < TargetPlayerSafeFramePct))
			{
				int32 Printed = 0;
				for (const FHurlCameraTelemetrySample& Sm : Samples)
				{
					if (!Sm.bCut && (!IsInsideSafeFrame(Sm.BallUV, Sm.bBallInFront) || !IsInsideSafeFrame(Sm.PlayerUV, Sm.bPlayerInFront)))
					{
						if (Printed++ < 6 || Printed % 40 == 0)
						{
							Test.AddInfo(FString::Printf(TEXT("  [MISS t=%.2f] cam=(%.0f,%.0f,%.0f) rot=(%.1f,%.1f) fov=%.1f ballUV=(%.2f,%.2f,f=%d) playerUV=(%.2f,%.2f,f=%d)"),
								Sm.TimeSec, Sm.Location.X, Sm.Location.Y, Sm.Location.Z, Sm.Rotation.Pitch, Sm.Rotation.Yaw, Sm.FovDeg,
								Sm.BallUV.X, Sm.BallUV.Y, Sm.bBallInFront ? 1 : 0, Sm.PlayerUV.X, Sm.PlayerUV.Y, Sm.bPlayerInFront ? 1 : 0));
						}
					}
				}
			}

			if (bPro)
			{
				// PT P8b: FIFA's Pro camera is not built to keep the ball in shot: it is framed (on screen) or the BALL arrow
				// points to it, every frame (the 99 % in-frame bar is the far cameras').
				int32 Live = 0, FramedOrArrowed = 0;
				for (int32 I = 0; I < Samples.Num(); ++I)
				{
					const FHurlCameraTelemetrySample& Sm = Samples[I];
					if (Sm.bCut)
					{
						continue;
					}
					++Live;
					const bool bOnScreen = Sm.bBallInFront && Sm.BallUV.X >= 0.0 && Sm.BallUV.X <= 1.0 && Sm.BallUV.Y >= 0.0 && Sm.BallUV.Y <= 1.0;
					FramedOrArrowed += bOnScreen || (BallArrow.IsValidIndex(I) && BallArrow[I]) ? 1 : 0;
				}
				Test.AddInfo(FString::Printf(TEXT("[PT.Camera.Framing.%s @ %dfps] ball framed or arrowed %d / %d frames"), ModeLabel(Mode), Fps, FramedOrArrowed, Live));
				Test.TestTrue(FString::Printf(TEXT("%s @ %dfps: Ball framed or arrowed %d / %d frames (100%%)"), ModeLabel(Mode), Fps, FramedOrArrowed, Live),
					Live > 0 && FramedOrArrowed == Live);
			}
			else
			{
				Test.TestTrue(
					FString::Printf(TEXT("%s @ %dfps: Ball inside inner-85%% safe frame %.2f%% >= %.1f%%"), ModeLabel(Mode), Fps, R.BallSafeFramePct, TargetBallSafeFramePct),
					R.InPlayNonCutSamples > 0 && R.BallSafeFramePct >= TargetBallSafeFramePct);
			}
			Test.TestTrue(
				FString::Printf(TEXT("%s @ %dfps: Active player inside inner-85%% safe frame %.2f%% >= %.1f%%"), ModeLabel(Mode), Fps, R.PlayerSafeFramePct, TargetPlayerSafeFramePct),
				R.InPlayNonCutSamples > 0 && R.PlayerSafeFramePct >= TargetPlayerSafeFramePct);
			Test.TestTrue(
				FString::Printf(TEXT("%s @ %dfps: FOV [%.1f..%.1f] stays within [%.0f..55] deg"), ModeLabel(Mode), Fps, R.MinFovDeg, R.MaxFovDeg, GlobalMinFov),
				R.MinFovDeg >= GlobalMinFov - 0.1f && R.MaxFovDeg <= 55.1f);

			if (bPro)
			{
				CheckBeAProFollowGeometry(Test, Samples, Fps, TEXT("Framing"), Attack, ClosenessPreset);
			}
			else if (ClosenessPreset != INDEX_NONE)
			{
				// PT P8a preset runs: the Phase 1 framing bars above; the preset's geometry is checked at the centre spot.
			}
			else if (Mode == EPTCameraModeUnderTest::ProAngled)
			{
				Test.TestTrue(
					FString::Printf(TEXT("ProAngled @ %dfps: Mean player screen height %.1f%% >= 9.0%%"), Fps, R.MeanPlayerScreenHeightFrac * 100.f),
					R.MeanPlayerScreenHeightFrac >= TargetProAngledPlayerHeightFrac);
			}
			else if (Mode == EPTCameraModeUnderTest::Broadcast)
			{
				// PT P8a Broadcast Normal: the gantry holds 35 m beyond the touchline (plus its sprint / wide adds, 4 m) and 13.2 m
				// up (lifted at most 6 m to see over the near terrace); the lens does the widening. Phase 1 held 12-18 m / 35-50 m.
				double MinZ = TNumericLimits<double>::Max(), MaxZ = -TNumericLimits<double>::Max();
				double MinTouchDist = TNumericLimits<double>::Max(), MaxTouchDist = -TNumericLimits<double>::Max();
				for (const FHurlCameraTelemetrySample& S : Samples)
				{
					if (!S.bCut)
					{
						MinZ = FMath::Min(MinZ, S.Location.Z);
						MaxZ = FMath::Max(MaxZ, S.Location.Z);
						const double DistFromTouch = S.Location.Y - HurlingPractice::Touchline;
						MinTouchDist = FMath::Min(MinTouchDist, DistFromTouch);
						MaxTouchDist = FMath::Max(MaxTouchDist, DistFromTouch);
					}
				}
				Test.TestTrue(
					FString::Printf(TEXT("Broadcast @ %dfps: Elevation [%.1f..%.1f m] inside [13.2..19.2 m]"), Fps, MinZ / 100.0, MaxZ / 100.0),
					MinZ >= 1310.0 && MaxZ <= 1930.0);
				Test.TestTrue(
					FString::Printf(TEXT("Broadcast @ %dfps: Distance from touchline [%.1f..%.1f m] inside [35..39.5 m]"), Fps, MinTouchDist / 100.0, MaxTouchDist / 100.0),
					MinTouchDist >= 3490.0 && MaxTouchDist <= 3960.0);
			}
		}
		return true;
	}
}

// ============================================================================================================
// Pure unit tests verifying the Phase 1.1 metric calculators themselves
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraMetricsUnitTest, "HurlingGame.PT.Camera.Metrics",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlPTCameraMetricsUnitTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;

	// 1. Constant-velocity linear trajectory has 0.000 cm jitter, 0.000 deg rot jitter, 0 reversals, 0 cm 30/60/144 diff.
	TArray<FHurlCameraTelemetrySample> Linear30, Linear60, Linear144;
	auto BuildLinear = [](int32 Fps, TArray<FHurlCameraTelemetrySample>& Out)
	{
		const int32 N = Fps * 3;
		for (int32 I = 0; I < N; ++I)
		{
			const double T = static_cast<double>(I) / static_cast<double>(Fps);
			FHurlCameraTelemetrySample S;
			S.TimeSec = T;
			S.DeltaSec = 1.f / static_cast<float>(Fps);
			S.Location = FVector(100.0 + 400.0 * T, 2500.0 - 50.0 * T, 1400.0);
			S.Rotation = FRotator(-22.0, -90.0 + 4.0 * T, 0.0);
			S.bInPlay = true;
			S.bBallInFront = true;
			S.BallUV = FVector2D(0.5, 0.5);
			S.bPlayerInFront = true;
			S.PlayerUV = FVector2D(0.4, 0.6);
			Out.Add(S);
		}
	};
	BuildLinear(30, Linear30);
	BuildLinear(60, Linear60);
	BuildLinear(144, Linear144);

	const FHurlCameraMetricsReport LinRep = Evaluate(Linear60, false);
	TestTrue(TEXT("Constant-velocity path has ~0 position jitter"), LinRep.PositionJitterMaxCm < 1e-4);
	TestTrue(TEXT("Constant-velocity path has ~0 rotation jitter"), LinRep.RotationJitterMaxDeg < 1e-3);
	TestEqual(TEXT("Constant-velocity path has 0 reversals"), LinRep.DirectionReversalFrames, 0);
	TestEqual(TEXT("Centered ball is 100% inside safe frame"), LinRep.BallSafeFramePct, 100.0);
	TestTrue(TEXT("Linear path matches within <0.01 cm between 30 and 144 fps"),
		ComparePaths(Linear30, Linear144).MaxDiffCm < 0.01);

	// 1b. Smooth constant-acceleration parabolic pan (500 cm/s^2, zero jitter) passes through the 0.25 s centred low-pass cleanly.
	TArray<FHurlCameraTelemetrySample> Parabolic60 = Linear60;
	for (int32 I = 0; I < Parabolic60.Num(); ++I)
	{
		const double T = Parabolic60[I].TimeSec;
		Parabolic60[I].Location.X = 100.0 + 250.0 * T * T;
	}
	const FHurlCameraMetricsReport ParaRep = Evaluate(Parabolic60, false);
	TestTrue(TEXT("Smooth constant-acceleration pan has ~0 high-frequency jitter"), ParaRep.PositionJitterMaxCm < 0.05);

	// 2. Alternating +-4 cm frame-to-frame judder triggers position jitter > 0.5 cm RMS, max > 2 cm, and high reversals.
	TArray<FHurlCameraTelemetrySample> Jittery = Linear60;
	for (int32 I = 0; I < Jittery.Num(); ++I)
	{
		Jittery[I].Location.X += (I % 2 == 0) ? 4.0 : -4.0;
		Jittery[I].Location.Y += (I % 2 == 0) ? 2.0 : -2.0;
		Jittery[I].Rotation.Yaw += (I % 2 == 0) ? 0.25 : -0.25;
	}
	const FHurlCameraMetricsReport JitRep = Evaluate(Jittery, false);
	TestTrue(TEXT("Synthetic +-4 cm jitter exceeds 0.5 cm RMS and 2 cm max"),
		JitRep.PositionJitterRmsCm > 2.5 && JitRep.PositionJitterMaxCm > 3.5);
	TestTrue(TEXT("Synthetic +-0.25 deg jitter exceeds 0.03 deg RMS and 0.15 deg max"),
		JitRep.RotationJitterRmsDeg > 0.15 && JitRep.RotationJitterMaxDeg > 0.20);
	TestTrue(TEXT("Synthetic jitter triggers high direction reversals"), JitRep.DirectionReversalsPerMin > 100.0);

	// 2b. Realistic 15 Hz +/-1.5 cm micro-shake & 3 cm capsule steps still fail > 0.5 cm RMS / > 2 cm max!
	TArray<FHurlCameraTelemetrySample> MicroShake = Parabolic60;
	for (int32 I = 0; I < MicroShake.Num(); ++I)
	{
		const double T = MicroShake[I].TimeSec;
		MicroShake[I].Location.X += 1.5 * FMath::Sin(2.0 * PI * 15.0 * T);
		if ((I % 18) == 0)
		{
			MicroShake[I].Location.Z += 3.0;
		}
	}
	const FHurlCameraMetricsReport ShakeRep = Evaluate(MicroShake, false);
	TestTrue(TEXT("15 Hz micro-shake + 3 cm capsule step fails jitter targets"),
		ShakeRep.PositionJitterRmsCm > 0.8 && ShakeRep.PositionJitterMaxCm > 2.5);

	// 3. Safe-frame inner-85% boundary check (0.075..0.925).
	TestTrue(TEXT("UV (0.08, 0.92) is inside inner 85%"), IsInsideSafeFrame(FVector2D(0.08, 0.92), true));
	TestFalse(TEXT("UV (0.07, 0.50) is outside inner 85%"), IsInsideSafeFrame(FVector2D(0.07, 0.50), true));
	TestFalse(TEXT("Behind-camera point is outside safe frame"), IsInsideSafeFrame(FVector2D(0.50, 0.50), false));

	return true;
}

// ============================================================================================================
// Phase 1.1 Jitter & Frame-Time Independence Tests (30 / 60 / 144 fps) per Camera Mode & Replay
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraJitterProAngledTest, "HurlingGame.PT.Camera.Jitter.ProAngled",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraJitterProAngledTest::RunTest(const FString&)
{
	return RunModeJitterTest(*this, EPTCameraModeUnderTest::ProAngled);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraJitterBroadcastTest, "HurlingGame.PT.Camera.Jitter.Broadcast",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraJitterBroadcastTest::RunTest(const FString&)
{
	return RunModeJitterTest(*this, EPTCameraModeUnderTest::Broadcast);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraJitterEndToEndTest, "HurlingGame.PT.Camera.Jitter.EndToEnd",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraJitterEndToEndTest::RunTest(const FString&)
{
	return RunModeJitterTest(*this, EPTCameraModeUnderTest::EndToEnd);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraJitterBeAProTest, "HurlingGame.PT.Camera.Jitter.BeAPro",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraJitterBeAProTest::RunTest(const FString&)
{
	return RunModeJitterTest(*this, EPTCameraModeUnderTest::BeAPro);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraJitterReplayTest, "HurlingGame.PT.Camera.Jitter.Replay",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraJitterReplayTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;
	TArray<FHurlCameraTelemetrySample> Runs[3];
	for (int32 Idx = 0; Idx < 3; ++Idx)
	{
		const int32 Fps = TestFrameRates[Idx];
		int32 RecFrames = 0;
		double RecSpan = 0.0, MeanDt = 0.0, MaxDt = 0.0;
		if (!RunReplayScenarioAtFps(*this, Fps, Runs[Idx], RecFrames, RecSpan, MeanDt, MaxDt))
		{
			return false;
		}
		const FHurlCameraMetricsReport R = Evaluate(Runs[Idx], true);
		AddInfo(FString::Printf(TEXT("[PT.Camera.Jitter.Replay @ %dfps] recFrames=%d (span=%.2fs, meanDt=%.4fs) | %s"),
			Fps, RecFrames, RecSpan, MeanDt, *R.ToSummaryString()));

		// Fixed 60 Hz capture check: 3.2 s should record ~192 samples regardless of 30 / 60 / 144 fps!
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps records at fixed 60 Hz (got %d frames for %.2fs, expected ~192)"), Fps, RecFrames, RecSpan),
			RecFrames >= 182 && RecFrames <= 202);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Position jitter RMS %.3f cm < %.2f cm"), Fps, R.PositionJitterRmsCm, TargetPosJitterRmsCm),
			R.SmoothnessEvaluatedSamples > 0 && R.PositionJitterRmsCm < TargetPosJitterRmsCm);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Position jitter max %.3f cm < %.2f cm"), Fps, R.PositionJitterMaxCm, TargetPosJitterMaxCm),
			R.SmoothnessEvaluatedSamples > 0 && R.PositionJitterMaxCm < TargetPosJitterMaxCm);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Rotation jitter RMS %.4f deg < %.3f deg"), Fps, R.RotationJitterRmsDeg, TargetRotJitterRmsDeg),
			R.SmoothnessEvaluatedSamples > 0 && R.RotationJitterRmsDeg < TargetRotJitterRmsDeg);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Rotation jitter max %.4f deg < %.3f deg"), Fps, R.RotationJitterMaxDeg, TargetRotJitterMaxDeg),
			R.SmoothnessEvaluatedSamples > 0 && R.RotationJitterMaxDeg < TargetRotJitterMaxDeg);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Direction reversals %.2f /min < %.2f /min"), Fps, R.DirectionReversalsPerMin, TargetReversalsPerMin),
			R.DirectionReversalsPerMin < TargetReversalsPerMin);
	}

	const FHurlPathComparisonResult Cmp30_60 = ComparePaths(Runs[0], Runs[1]);
	const FHurlPathComparisonResult Cmp60_144 = ComparePaths(Runs[1], Runs[2]);
	const FHurlPathComparisonResult Cmp30_144 = ComparePaths(Runs[0], Runs[2]);
	AddInfo(FString::Printf(TEXT("[PT.Camera.Jitter.Replay FrameTimeDiff] 30v60=%.2fcm | 60v144=%.2fcm | 30v144=%.2fcm"),
		Cmp30_60.MaxDiffCm, Cmp60_144.MaxDiffCm, Cmp30_144.MaxDiffCm));
	TestTrue(FString::Printf(TEXT("Replay 30 vs 60 fps path max diff %.2f cm < %.1f cm"), Cmp30_60.MaxDiffCm, TargetFrameTimeMatchCm),
		Cmp30_60.ComparedSamples > 15 && Cmp30_60.MaxDiffCm < TargetFrameTimeMatchCm);
	TestTrue(FString::Printf(TEXT("Replay 60 vs 144 fps path max diff %.2f cm < %.1f cm"), Cmp60_144.MaxDiffCm, TargetFrameTimeMatchCm),
		Cmp60_144.ComparedSamples > 15 && Cmp60_144.MaxDiffCm < TargetFrameTimeMatchCm);
	TestTrue(FString::Printf(TEXT("Replay 30 vs 144 fps path max diff %.2f cm < %.1f cm"), Cmp30_144.MaxDiffCm, TargetFrameTimeMatchCm),
		Cmp30_144.ComparedSamples > 15 && Cmp30_144.MaxDiffCm < TargetFrameTimeMatchCm);
	return true;
}

// ============================================================================================================
// Phase 1.1 Framing Tests per Camera Mode & Replay
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraFramingProAngledTest, "HurlingGame.PT.Camera.Framing.ProAngled",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraFramingProAngledTest::RunTest(const FString&)
{
	return RunModeFramingTest(*this, EPTCameraModeUnderTest::ProAngled);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraFramingBroadcastTest, "HurlingGame.PT.Camera.Framing.Broadcast",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraFramingBroadcastTest::RunTest(const FString&)
{
	return RunModeFramingTest(*this, EPTCameraModeUnderTest::Broadcast);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraFramingEndToEndTest, "HurlingGame.PT.Camera.Framing.EndToEnd",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraFramingEndToEndTest::RunTest(const FString&)
{
	return RunModeFramingTest(*this, EPTCameraModeUnderTest::EndToEnd);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraFramingBeAProTest, "HurlingGame.PT.Camera.Framing.BeAPro",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraFramingBeAProTest::RunTest(const FString&)
{
	return RunModeFramingTest(*this, EPTCameraModeUnderTest::BeAPro);
}

#if !HURL_PT7_LEGACY_RED
namespace
{
	// Phase 7 follow-up: the live smoke's worst Be a Pro cases, scripted at 30 / 60 / 144 fps. A teammate ahead plays the
	// sliotar back over the pro to a teammate behind him (the ball crosses behind the pro and past the lens), then a restart
	// cuts to a puck-out from his own keeper struck long over his head to land ahead and wide of him.
	constexpr double ProCrossDurationSec = 9.0;
	constexpr double ProCrossStrikeT = 1.0;
	constexpr double ProCrossFlightSec = 2.0;
	constexpr double ProCrossCatchT = ProCrossStrikeT + ProCrossFlightSec;
	constexpr double ProCrossRestartT = 4.0;
	constexpr double ProCrossPuckT = 5.2;
	constexpr double ProCrossPuckFlightSec = 3.0;
	constexpr double ProCrossPuckLandT = ProCrossPuckT + ProCrossPuckFlightSec;
	constexpr double ProCrossJogCmS = 300.0;
	constexpr double ProCrossSetupJogCmS = 80.0;
	constexpr double ProCrossChaseCmS = 450.0;
	constexpr double ProCrossChaseAccelSec = 0.6;
	/** After a catch or a landing the lens has this long to bring the sliotar back in (s). */
	constexpr double ProCrossSettleSec = 0.3;
	/** The off-screen arrow must be up whenever the sliotar is off screen (allowing its one-frame latch). */
	constexpr double ProCrossArrowMinPct = 99.0;
	/** The pro stays on screen throughout (PT P8b: 100 %; the play the lens does not show goes to the arrow, never him). */
	constexpr double ProCrossProOnScreenMinPct = 100.0;

	struct FProCrossState
	{
		FVector Pro = FVector::ZeroVector;
		FVector ProVel = FVector::ZeroVector;
		FVector Passer = FVector::ZeroVector;
		FVector Receiver = FVector::ZeroVector;
		FVector Keeper = FVector::ZeroVector;
		FVector Ball = FVector::ZeroVector;
		FVector BallVel = FVector::ZeroVector;
		bool bCrossFlight = false;
		bool bCaught = false;
		bool bRestart = false;
		bool bPuckFlight = false;
		bool bPuckLanded = false;
	};

	FProCrossState EvaluateProCrossScenario(double T, double Attack)
	{
		using namespace HurlingPractice;
		const double Z = CapsuleHalfHeight + 2.0;
		FProCrossState S;
		if (T < ProCrossRestartT - 1e-6)
		{
			// The pro jogs upfield; the passer is 15 m ahead and 5 m infield; the receiver 22 m behind and 7 m wide.
			const auto ProAt = [Attack, Z](double U) { return FVector(Attack * (-800.0 + ProCrossJogCmS * U), 150.0 * FMath::Sin(0.5 * U), Z); };
			S.Pro = ProAt(T);
			S.ProVel = FVector(Attack * ProCrossJogCmS, 75.0 * FMath::Cos(0.5 * T), 0.0);
			const auto PasserAt = [Attack, Z](double U) { return FVector(Attack * (700.0 + 100.0 * U), 500.0, Z); };
			S.Passer = PasserAt(T);
			S.Receiver = ProAt(ProCrossStrikeT) + FVector(Attack * -2200.0, -700.0, 0.0);
			if (T < ProCrossStrikeT - 1e-6)
			{
				S.Ball = S.Passer + FVector(Attack * 36.0, 16.0, 12.0);
				S.BallVel = FVector(Attack * 100.0, 0.0, 0.0);
			}
			else if (T < ProCrossCatchT - 1e-6)
			{
				S.bCrossFlight = true;
				const FVector Origin = PasserAt(ProCrossStrikeT) + FVector(Attack * 40.0, 0.0, 20.0);
				const FVector Vel = (S.Receiver + FVector(0.0, 0.0, 30.0) - Origin) / ProCrossFlightSec
					+ FVector(0.0, 0.0, 0.5 * 980.0 * ProCrossFlightSec);
				EvaluateBallisticState(Origin, Vel, T - ProCrossStrikeT, S.Ball, S.BallVel);
			}
			else
			{
				S.bCaught = true;
				S.Ball = S.Receiver + FVector(Attack * 36.0, 16.0, 12.0);
			}
			return S;
		}

		// Restart: a puck-out from the pro's own keeper, landing 22 m ahead of him and 19 m to the side.
		S.bRestart = true;
		const double OwnGoal = -Attack * GoalLine;
		S.Keeper = FVector(OwnGoal + Attack * 250.0, 0.0, Z);
		const FVector ProStart(OwnGoal + Attack * 4000.0, 600.0, Z);
		const FVector Land(OwnGoal + Attack * 6200.0, -1300.0, BallRadius);
		const FVector ProAtPuck = ProStart + FVector(Attack * ProCrossSetupJogCmS * (ProCrossPuckT - ProCrossRestartT), 0.0, 0.0);
		const FVector PuckOrigin = S.Keeper + FVector(Attack * 40.0, 0.0, 20.0);
		if (T < ProCrossPuckT - 1e-6)
		{
			S.Pro = ProStart + FVector(Attack * ProCrossSetupJogCmS * (T - ProCrossRestartT), 0.0, 0.0);
			S.ProVel = FVector(Attack * ProCrossSetupJogCmS, 0.0, 0.0);
			S.Ball = PuckOrigin;
			return S;
		}
		// He chases the landing: from his jog up to full pace at a constant push, then on at full pace.
		const double U = T - ProCrossPuckT;
		const FVector SetupVel(Attack * ProCrossSetupJogCmS, 0.0, 0.0);
		const FVector ChaseDir = (Land - ProAtPuck).GetSafeNormal2D();
		const FVector ChaseVel = ChaseDir * ProCrossChaseCmS;
		const double UA = FMath::Min(U, ProCrossChaseAccelSec);
		const FVector Accel = (ChaseVel - SetupVel) / ProCrossChaseAccelSec;
		S.Pro = ProAtPuck + SetupVel * UA + 0.5 * Accel * UA * UA + ChaseVel * FMath::Max(0.0, U - ProCrossChaseAccelSec);
		S.ProVel = U < ProCrossChaseAccelSec ? SetupVel + Accel * U : ChaseVel;
		const FVector PuckVel = (Land - PuckOrigin) / ProCrossPuckFlightSec + FVector(0.0, 0.0, 0.5 * 980.0 * ProCrossPuckFlightSec);
		EvaluateBallisticState(PuckOrigin, PuckVel, U, S.Ball, S.BallVel);
		S.bPuckFlight = T < ProCrossPuckLandT - 1e-6;
		S.bPuckLanded = !S.bPuckFlight;
		return S;
	}

	struct FProCrossRun
	{
		TArray<FHurlCameraTelemetrySample> Samples;
		int32 BallOffScreenFrames = 0;
		int32 ArrowShownFrames = 0;
		int32 ProOnScreenFrames = 0;
		int32 LiveFrames = 0;
	};

	bool RunProCrossScenarioAtFps(FAutomationTestBase& Test, int32 FixedFps, FProCrossRun& Out)
	{
		Out = FProCrossRun();
		UWorld* W = FindPTGameWorld();
		auto* PC = W ? W->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
		auto* GameMode = W ? W->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
		auto* Director = W ? W->GetSubsystem<UMatchCameraDirector>() : nullptr;
		auto* Ball = GameMode ? GameMode->GetSliotar() : nullptr;
		auto* StateComp = Ball ? Ball->GetStateComponent() : nullptr;
		if (!Test.TestTrue(TEXT("Crossing scenario: world, controller, camera, director and sliotar"), PC && GameMode && CamMgr && Director && StateComp))
		{
			return false;
		}
		const auto& HomeTeam = GameMode->GetMatchTeam(true);
		AHurlingPlayer* Pro = HomeTeam.Num() > 7 ? HomeTeam[7].Get() : nullptr;
		AHurlingPlayer* Passer = HomeTeam.Num() > 10 ? HomeTeam[10].Get() : nullptr;
		AHurlingPlayer* Receiver = HomeTeam.Num() > 4 ? HomeTeam[4].Get() : nullptr;
		AHurlingPlayer* Keeper = HomeTeam.Num() > 0 ? HomeTeam[0].Get() : nullptr;
		if (!Test.TestTrue(TEXT("Crossing scenario: pro, passer, receiver and keeper"), Pro && Passer && Receiver && Keeper))
		{
			return false;
		}
		const double Attack = Pro->AttackEnd() >= 0.f ? 1.0 : -1.0;
		PC->SetCameraView(EHurlingCameraView::BeAPro);
		if (!Test.TestTrue(TEXT("Crossing scenario: Be a Pro view"), PC->GetCameraView() == EHurlingCameraView::BeAPro))
		{
			return false;
		}

		const float Dt = 1.f / static_cast<float>(FixedFps);
		const int32 TotalFrames = FMath::RoundToInt(ProCrossDurationSec * static_cast<double>(FixedFps));
		const auto Place = [](AHurlingPlayer* P, const FVector& Pos, const FVector& Vel)
		{
			P->SetActorLocation(Pos, false, nullptr, ETeleportType::TeleportPhysics);
			if (auto* Move = P->GetCharacterMovement()) { Move->Velocity = Vel; }
		};
		const FProCrossState Init = EvaluateProCrossScenario(0.0, Attack);
		Place(Pro, Init.Pro, Init.ProVel);
		Place(Passer, Init.Passer, FVector::ZeroVector);
		Place(Receiver, Init.Receiver, FVector::ZeroVector);
		Place(Keeper, FVector(-Attack * HurlingPractice::GoalLine + Attack * 250.0, 0.0, Init.Pro.Z), FVector::ZeroVector);
		Ball->PlaceLoose(Init.Ball);
		PC->SelectHurler(*Pro, false);
		Director->BindToSliotar(Ball);
		StateComp->ResetState();
		StateComp->NotifyPossessionGained(Passer, true);
		StateComp->UpdatePostPhysicsState(Init.Ball, FVector::ZeroVector, Dt);
		Director->ResetDirector(true);
		CamMgr->ResetCameraRig();

		bool bFiredCross = false, bFiredCatch = false, bFiredRestart = false, bFiredPuck = false, bFiredLanded = false;
		Out.Samples.Reserve(TotalFrames);
		for (int32 Frame = 0; Frame < TotalFrames; ++Frame)
		{
			const double T = static_cast<double>(Frame) / static_cast<double>(FixedFps);
			const FProCrossState St = EvaluateProCrossScenario(T, Attack);
			bool bRestartCut = false;
			if (!bFiredRestart && St.bRestart)
			{
				// The real game repositions everyone and resets the rig on a restart.
				bFiredRestart = bRestartCut = true;
				Place(Passer, St.Pro + FVector(Attack * 1500.0, 900.0, 0.0), FVector::ZeroVector);
				Place(Receiver, St.Pro + FVector(Attack * 900.0, -1500.0, 0.0), FVector::ZeroVector);
				Place(Keeper, St.Keeper, FVector::ZeroVector);
				Place(Pro, St.Pro, St.ProVel);
				Ball->SetActorLocation(St.Ball, false, nullptr, ETeleportType::TeleportPhysics);
				StateComp->ResetState();
				StateComp->NotifyPossessionGained(Keeper, true);
				StateComp->UpdatePostPhysicsState(St.Ball, FVector::ZeroVector, Dt);
				Director->ResetDirector(true);
				CamMgr->ResetCameraRig();
			}
			Place(Pro, St.Pro, St.ProVel);
			if (!St.bRestart)
			{
				Place(Passer, St.Passer, FVector::ZeroVector);
				Place(Receiver, St.Receiver, FVector::ZeroVector);
			}
			Ball->SetActorLocation(St.Ball, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bFiredCross && St.bCrossFlight)
			{
				bFiredCross = true;
				StateComp->NotifyStrike(Passer, Receiver, St.Ball, St.BallVel, false, false);
			}
			if (!bFiredCatch && St.bCaught)
			{
				bFiredCatch = true;
				StateComp->NotifyPossessionGained(Receiver, true);
			}
			if (!bFiredPuck && St.bPuckFlight)
			{
				bFiredPuck = true;
				StateComp->NotifyStrike(Keeper, nullptr, St.Ball, St.BallVel, true, false);
			}
			if (!bFiredLanded && St.bPuckLanded)
			{
				bFiredLanded = true;
				StateComp->NotifyLoose(St.Ball, Keeper);
			}
			StateComp->UpdatePostPhysicsState(St.Ball, St.BallVel, Dt);
			PC->UpdateCameraManager(Dt);

			const FMinimalViewInfo& POV = CamMgr->GetCameraCacheView();
			const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : CamMgr->ResolveViewportAspectRatio();
			FHurlCameraTelemetrySample Sample;
			Sample.TimeSec = T;
			Sample.DeltaSec = Dt;
			Sample.Location = POV.Location;
			Sample.Rotation = POV.Rotation;
			Sample.FovDeg = POV.FOV;
			Sample.Aspect = Aspect;
			Sample.bInPlay = true;
			Sample.bReplay = false;
			Sample.bCut = Frame == 0 || bRestartCut || CamMgr->bGameCameraCutThisFrame || CamMgr->DidRigCut();
			Sample.bBallInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(St.Ball, POV.Location, POV.Rotation, POV.FOV, Aspect, Sample.BallUV);
			Sample.bPlayerInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(Pro->GetActorLocation(), POV.Location, POV.Rotation, POV.FOV, Aspect, Sample.PlayerUV);
			Out.Samples.Add(Sample);
			const bool bBallOnScreen = Sample.bBallInFront && Sample.BallUV.X >= 0.0 && Sample.BallUV.X <= 1.0 && Sample.BallUV.Y >= 0.0 && Sample.BallUV.Y <= 1.0;
			const bool bProOnScreen = Sample.bPlayerInFront && Sample.PlayerUV.X >= 0.0 && Sample.PlayerUV.X <= 1.0 && Sample.PlayerUV.Y >= 0.0 && Sample.PlayerUV.Y <= 1.0;
			if (!Sample.bCut)
			{
				++Out.LiveFrames;
				Out.ProOnScreenFrames += bProOnScreen ? 1 : 0;
			}
			if (!Sample.bCut && !bBallOnScreen)
			{
				++Out.BallOffScreenFrames;
#if !HURL_PT7_FOLLOWUP_RED
				Out.ArrowShownFrames += CamMgr->IsBallOffScreen() ? 1 : 0;
#endif
			}
		}
		PC->SelectHurler(*Pro, false);
		PC->SetCameraView(EHurlingCameraView::ProAngled);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraFramingBeAProCrossingTest, "HurlingGame.PT.Camera.Framing.BeAProCrossing",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraFramingBeAProCrossingTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;
	for (int32 Fps : TestFrameRates)
	{
		FProCrossRun Run;
		if (!RunProCrossScenarioAtFps(*this, Fps, Run))
		{
			return false;
		}
		const FHurlCameraMetricsReport R = Evaluate(Run.Samples, false);
		double MinZ = TNumericLimits<double>::Max(), MaxZ = TNumericLimits<double>::Lowest();
		for (const FHurlCameraTelemetrySample& S : Run.Samples)
		{
			if (!S.bCut)
			{
				MinZ = FMath::Min(MinZ, S.Location.Z);
				MaxZ = FMath::Max(MaxZ, S.Location.Z);
			}
		}
		const double ArrowPct = Run.BallOffScreenFrames > 0 ? 100.0 * Run.ArrowShownFrames / Run.BallOffScreenFrames : 100.0;
		const double ProOnScreenPct = Run.LiveFrames > 0 ? 100.0 * Run.ProOnScreenFrames / Run.LiveFrames : 0.0;
		// The ball held or at rest (before the cross-field ball, once it is caught, the puck-out set-up, once it has landed)
		// can always share the lens with the pro; the two long balls over his head cannot all the way.
		const auto BallInWindowPct = [&Run](double From, double To)
		{
			int32 In = 0, All = 0;
			for (const FHurlCameraTelemetrySample& S : Run.Samples)
			{
				if (!S.bCut && S.TimeSec >= From - 1e-6 && S.TimeSec < To - 1e-6)
				{
					++All;
					In += IsInsideSafeFrame(S.BallUV, S.bBallInFront) ? 1 : 0;
				}
			}
			return All > 0 ? 100.0 * In / All : 0.0;
		};
		const double HeldCarryPct = BallInWindowPct(0.0, ProCrossStrikeT);
		const double HeldCaughtPct = BallInWindowPct(ProCrossCatchT + ProCrossSettleSec, ProCrossRestartT);
		const double HeldSetupPct = BallInWindowPct(ProCrossRestartT, ProCrossPuckT);
		const double HeldLandedPct = BallInWindowPct(ProCrossPuckLandT + ProCrossSettleSec, ProCrossDurationSec);
		const double CrossFlightPct = BallInWindowPct(ProCrossStrikeT, ProCrossCatchT + ProCrossSettleSec);
		const double PuckFlightPct = BallInWindowPct(ProCrossPuckT, ProCrossPuckLandT + ProCrossSettleSec);
		AddInfo(FString::Printf(TEXT("[PT.Camera.Framing.BeAProCrossing @ %dfps] %s | height %.2f..%.2f m | pro on screen %.2f%% | ball off screen %d frames, arrow up %.1f%%"),
			Fps, *R.ToSummaryString(), MinZ / 100.0, MaxZ / 100.0, ProOnScreenPct, Run.BallOffScreenFrames, ArrowPct));
		AddInfo(FString::Printf(TEXT("[PT.Camera.Framing.BeAProCrossing @ %dfps] ball in 85%%: carried %.1f%%, cross-field ball %.1f%%, caught %.1f%%, puck-out set-up %.1f%%, puck-out flight %.1f%%, landed %.1f%%"),
			Fps, HeldCarryPct, CrossFlightPct, HeldCaughtPct, HeldSetupPct, PuckFlightPct, HeldLandedPct));
		if (Fps == 60)
		{
			int32 Printed = 0;
			for (const FHurlCameraTelemetrySample& Sm : Run.Samples)
			{
				if (!Sm.bCut && (!IsInsideSafeFrame(Sm.BallUV, Sm.bBallInFront) || !IsInsideSafeFrame(Sm.PlayerUV, Sm.bPlayerInFront)) && (Printed++ < 6 || Printed % 20 == 0))
				{
					AddInfo(FString::Printf(TEXT("  [MISS t=%.2f] rot=(%.1f,%.1f) fov=%.1f ballUV=(%.2f,%.2f,f=%d) proUV=(%.2f,%.2f,f=%d)"),
						Sm.TimeSec, Sm.Rotation.Pitch, Sm.Rotation.Yaw, Sm.FovDeg, Sm.BallUV.X, Sm.BallUV.Y, Sm.bBallInFront ? 1 : 0,
						Sm.PlayerUV.X, Sm.PlayerUV.Y, Sm.bPlayerInFront ? 1 : 0));
				}
			}
		}
		// PT P8b: the Pro camera faces up the pitch, so a ball held behind the pro is off screen by design: the bar is the
		// sliotar framed or arrowed on every frame (the held-ball windows above are reported only).
		TestTrue(FString::Printf(TEXT("BeAProCrossing @ %dfps: the sliotar is framed or arrowed every frame (arrow up on %.1f%% of off-screen frames)"), Fps, ArrowPct),
			ArrowPct >= 100.0);
		TestTrue(FString::Printf(TEXT("BeAProCrossing @ %dfps: pro on screen %.2f%% >= %.1f%%"), Fps, ProOnScreenPct, ProCrossProOnScreenMinPct),
			ProOnScreenPct >= ProCrossProOnScreenMinPct);
		TestTrue(FString::Printf(TEXT("BeAProCrossing @ %dfps: off-screen ball arrow up %.1f%% >= %.1f%%"), Fps, ArrowPct, ProCrossArrowMinPct),
			ArrowPct >= ProCrossArrowMinPct);
		TestTrue(FString::Printf(TEXT("BeAProCrossing @ %dfps: camera height %.2f..%.2f m inside 4-6 m"), Fps, MinZ / 100.0, MaxZ / 100.0),
			MinZ >= CamTestProMinHeightCm && MaxZ <= CamTestProMaxHeightCm);
	}
	return true;
}
#endif // !HURL_PT7_LEGACY_RED

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraFramingReplayTest, "HurlingGame.PT.Camera.Framing.Replay",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraFramingReplayTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;
	for (int32 Fps : TestFrameRates)
	{
		TArray<FHurlCameraTelemetrySample> Samples;
		int32 RecFrames = 0;
		double RecSpan = 0.0, MeanDt = 0.0, MaxDt = 0.0;
		if (!RunReplayScenarioAtFps(*this, Fps, Samples, RecFrames, RecSpan, MeanDt, MaxDt))
		{
			return false;
		}
		const FHurlCameraMetricsReport R = Evaluate(Samples, true);
		AddInfo(FString::Printf(TEXT("[PT.Camera.Framing.Replay @ %dfps] %s"), Fps, *R.ToSummaryString()));

		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Subject inside central 60%% %.2f%% >= 99.0%%"), Fps, R.ReplaySubjectCentral60Pct),
			R.InPlayNonCutSamples > 0 && R.ReplaySubjectCentral60Pct >= 99.0);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Min character capsule clearance %.1f cm >= %.1f cm"), Fps, R.ReplayMinOccluderClearanceCm, TargetReplayMinClearanceCm),
			R.ReplayMinOccluderClearanceCm >= TargetReplayMinClearanceCm);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Ball inside inner-85%% safe frame %.2f%% >= %.1f%%"), Fps, R.BallSafeFramePct, TargetBallSafeFramePct),
			R.InPlayNonCutSamples > 0 && R.BallSafeFramePct >= TargetBallSafeFramePct);
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Fixed 60 Hz recording (%d frames for %.2fs)"), Fps, RecFrames, RecSpan),
			RecFrames >= 182 && RecFrames <= 202);

		// Verify every replay shot lasts >= 2.0 s
		double ShotStartTime = Samples.IsEmpty() ? 0.0 : Samples[0].TimeSec;
		double MinShotDuration = TNumericLimits<double>::Max();
		int32 ShotCount = 0;
		for (int32 I = 1; I < Samples.Num(); ++I)
		{
			if (Samples[I].bCut)
			{
				const double ShotDur = Samples[I - 1].TimeSec - ShotStartTime;
				MinShotDuration = FMath::Min(MinShotDuration, ShotDur);
				ShotStartTime = Samples[I].TimeSec;
				++ShotCount;
			}
		}
		if (!Samples.IsEmpty())
		{
			const double LastDur = Samples.Last().TimeSec - ShotStartTime;
			MinShotDuration = FMath::Min(MinShotDuration, LastDur);
			++ShotCount;
		}
		TestTrue(
			FString::Printf(TEXT("Replay @ %dfps: Min shot duration %.2f s >= %.1f s (%d shots)"), Fps, MinShotDuration, TargetReplayMinShotDurationSec, ShotCount),
			ShotCount >= 1 && MinShotDuration >= TargetReplayMinShotDurationSec - 0.05);
	}
	return true;
}

// ============================================================================================================
// Phase 1.2-1.5 Behavior Tests: Hysteresis, Dead Zone, Off-Screen Fallback, Pause Menu, Replay Shot Cuts
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraBehaviorsTest, "HurlingGame.PT.Camera.Behaviors",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlPTCameraBehaviorsTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();

	// 1. Hysteresis gate (1.2.5): sprint enters > 6.5 m/s, exits < 5.5 m/s, >= 0.5 s minimum dwell.
	{
		FHurlHysteresisGate Gate;
		Gate.Reset(false);
		// Oscillating inside hysteresis band (5.6..6.4 m/s) never toggles.
		for (int32 I = 0; I < 60; ++I)
		{
			const float Speed = (I % 2 == 0) ? 560.f : 640.f;
			TestFalse(TEXT("Sprint gate stays inactive inside 5.5-6.5 m/s hysteresis band"),
				Gate.Update(Speed, Tuning.SprintEnterSpeedCmS, Tuning.SprintExitSpeedCmS, Tuning.MinHysteresisDwellSec, 1.f / 60.f));
		}
		// Exceeding 6.5 m/s activates sprint framing and holds across the >= 0.5 s minimum dwell even if speed dips immediately.
		TestTrue(TEXT("Sprint gate enters above 6.5 m/s"),
			Gate.Update(690.f, Tuning.SprintEnterSpeedCmS, Tuning.SprintExitSpeedCmS, Tuning.MinHysteresisDwellSec, 1.f / 60.f));
		for (int32 I = 0; I < 20; ++I) // 0.33 s < 0.55 s dwell
		{
			TestTrue(TEXT("Sprint gate holds during minimum dwell window"),
				Gate.Update(400.f, Tuning.SprintEnterSpeedCmS, Tuning.SprintExitSpeedCmS, Tuning.MinHysteresisDwellSec, 1.f / 60.f));
		}
		// After dwell expires, dropping below 5.5 m/s exits cleanly.
		for (int32 I = 0; I < 25; ++I)
		{
			Gate.Update(400.f, Tuning.SprintEnterSpeedCmS, Tuning.SprintExitSpeedCmS, Tuning.MinHysteresisDwellSec, 1.f / 60.f);
		}
		TestFalse(TEXT("Sprint gate exits below 5.5 m/s after dwell expires"), Gate.bActive);
	}

	UWorld* W = FindPTGameWorld();
	if (!TestNotNull(TEXT("Active game world available for behavior checks"), W))
	{
		return false;
	}
	auto* PC = W->GetFirstPlayerController<AHurlingPracticeController>();
	auto* GameMode = W->GetAuthGameMode<AHurlingPracticeMode>();
	auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
	auto* Director = W->GetSubsystem<UMatchCameraDirector>();
	auto* Ball = GameMode ? GameMode->GetSliotar() : nullptr;
	auto* Replay = W->GetSubsystem<UHurlingReplaySubsystem>();
	if (!TestNotNull(TEXT("PC"), PC) || !TestNotNull(TEXT("GameMode"), GameMode)
		|| !TestNotNull(TEXT("CamMgr"), CamMgr) || !TestNotNull(TEXT("Director"), Director)
		|| !TestNotNull(TEXT("Ball"), Ball) || !TestNotNull(TEXT("Replay"), Replay))
	{
		return false;
	}
	auto* StateComp = Ball->GetStateComponent();
	const auto& HomeTeam = GameMode->GetMatchTeam(true);
	const auto& AwayTeam = GameMode->GetMatchTeam(false);
	AHurlingPlayer* PlayerA = HomeTeam.Num() > 7 ? HomeTeam[7].Get() : Cast<AHurlingPlayer>(PC->GetPawn());
	if (!TestNotNull(TEXT("StateComp"), StateComp) || !TestNotNull(TEXT("PlayerA"), PlayerA))
	{
		return false;
	}

	// 2. Central ~4% dead zone (1.2.7): tiny oscillation inside dead zone produces near-zero camera drift.
	{
		PC->SetCameraView(EHurlingCameraView::ProAngled);
		const FVector BasePos(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
		PlayerA->SetActorLocationAndRotation(BasePos, FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
		if (auto* Move = PlayerA->GetCharacterMovement()) { Move->Velocity = FVector::ZeroVector; }
		Ball->SetActorLocation(BasePos + FVector(30.0, 0.0, 10.0), false, nullptr, ETeleportType::TeleportPhysics);
		PC->SelectHurler(*PlayerA, false);
		Director->BindToSliotar(Ball);
		StateComp->ResetState();
		StateComp->NotifyPossessionGained(PlayerA, true);
		StateComp->UpdatePostPhysicsState(Ball->GetActorLocation(), FVector::ZeroVector, 1.f / 60.f);
		Director->ResetDirector(true);
		CamMgr->ResetCameraRig();
		PC->UpdateCameraManager(1.f / 60.f);

		const FVector InitialCamLoc = CamMgr->GetCameraCacheView().Location;
		double MaxDriftCm = 0.0;
		for (int32 I = 0; I < 60; ++I)
		{
			// 8 cm micro-oscillation (~0.4% of screen width, well inside 4% dead zone)
			const FVector JitterOffset(8.0 * FMath::Sin(I * 0.6), 6.0 * FMath::Cos(I * 0.5), 0.0);
			PlayerA->SetActorLocation(BasePos + JitterOffset, false, nullptr, ETeleportType::TeleportPhysics);
			Ball->SetActorLocation(BasePos + JitterOffset + FVector(30.0, 0.0, 10.0), false, nullptr, ETeleportType::TeleportPhysics);
			StateComp->UpdatePostPhysicsState(Ball->GetActorLocation(), FVector::ZeroVector, 1.f / 60.f);
			PC->UpdateCameraManager(1.f / 60.f);
			MaxDriftCm = FMath::Max(MaxDriftCm, FVector::Dist(InitialCamLoc, CamMgr->GetCameraCacheView().Location));
		}
		TestTrue(FString::Printf(TEXT("Central dead zone suppresses micro-oscillation drift (max drift %.3f cm < 1.0 cm)"), MaxDriftCm),
			MaxDriftCm < 1.0);
	}

	// 3. Extreme separation fallback (1.3): player in midfield (-55 m) & ball at far corner (+60 m) ->
	//    prioritises ball inside safe frame and activates off-screen active-player arrow!
	{
		PC->SetCameraView(EHurlingCameraView::ProAngled);
		const FVector MidfieldPlayer(-5500.0, -2500.0, HurlingPractice::CapsuleHalfHeight + 2.0);
		const FVector FarBall(6000.0, 3200.0, 40.0);
		PlayerA->SetActorLocation(MidfieldPlayer, false, nullptr, ETeleportType::TeleportPhysics);
		Ball->SetActorLocation(FarBall, false, nullptr, ETeleportType::TeleportPhysics);
		StateComp->ResetState();
		StateComp->NotifyLoose(FarBall, nullptr);
		StateComp->UpdatePostPhysicsState(FarBall, FVector::ZeroVector, 1.f / 60.f);
		Director->ResetDirector(true);
		CamMgr->ResetCameraRig();
		for (int32 I = 0; I < 90; ++I)
		{
			StateComp->UpdatePostPhysicsState(FarBall, FVector::ZeroVector, 1.f / 60.f);
			PC->UpdateCameraManager(1.f / 60.f);
		}
		const FMinimalViewInfo& POV = CamMgr->GetCameraCacheView();
		const float Aspect = CamMgr->ResolveViewportAspectRatio();
		FVector2D BallUV;
		const bool bBallFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(FarBall, POV.Location, POV.Rotation, POV.FOV, Aspect, BallUV);
		TestTrue(TEXT("Extreme separation fallback keeps ball inside 85% safe frame"),
			IsInsideSafeFrame(BallUV, bBallFront));
		TestTrue(TEXT("Extreme separation fallback enables off-screen active-player arrow"),
			CamMgr->IsActivePlayerOffScreen() && FMath::IsNearlyEqual(CamMgr->GetActivePlayerOffScreenDir().Size(), 1.0, 0.05));
	}

	// 4. Pause-menu camera mode selection via D-pad (1.4).
	{
		const EHurlingCameraView SavedView = PC->GetCameraView();
		PC->SetCameraView(EHurlingCameraView::ProAngled);
		PC->SetPause(true);
		TestTrue(TEXT("Match paused before testing pause-menu camera switch"), PC->IsPaused());
		TapKey(*PC, EKeys::Gamepad_DPad_Right);
		TestEqual(TEXT("D-pad Right cycles ProAngled -> Broadcast while paused"), PC->GetCameraView(), EHurlingCameraView::Broadcast);
		TapKey(*PC, EKeys::Gamepad_DPad_Right);
		TestEqual(TEXT("D-pad Right cycles Broadcast -> EndToEnd while paused"), PC->GetCameraView(), EHurlingCameraView::EndToEnd);
		TapKey(*PC, EKeys::Gamepad_DPad_Left);
		TestEqual(TEXT("D-pad Left cycles EndToEnd -> Broadcast while paused"), PC->GetCameraView(), EHurlingCameraView::Broadcast);
		PC->SetPause(false);
		PC->SetCameraView(SavedView);
	}

	// 5. Replay shot selection (1.5): fixed 60 Hz timestamps, >= 2.0 s per shot, cuts ONLY on strike/catch moments!
	//    PT P8c: this score has no recorded strike (the sliotar is only placed, no launcher), so it keeps the legacy plan;
	//    a score with one opens on Striker's View (HurlingGame.PT.Replay.StrikerView.*).
	{
		const bool bPrevAllow = Replay->GetAllowInAutomation();
		Replay->SetAllowInAutomation(true);
		Replay->ResetBuffer();
		Replay->ClearReplayCameraOverride();

		// Record 3.0 s at 144 fps with an explicit Strike event at t = 1.60 s ->
		// In a 5.2 s replay at 0.45x (span = 2.34 s -> [0.66, 3.00]), the Strike sits at playback t = (1.60 - 0.66)/0.45 = 2.09 s,
		// leaving 2.09 s (>= 2.0 s) before the cut and 3.11 s (>= 2.0 s) after the cut!
		const float Dt144 = 1.f / 144.f;
		const int32 Steps = FMath::RoundToInt(3.0 * 144.0);
		bool bSentStrike = false;
		for (int32 I = 0; I < Steps; ++I)
		{
			const double T = static_cast<double>(I) / 144.0;
			const FVector ScorerPos(3500.0 + 450.0 * T, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			PlayerA->SetActorLocation(ScorerPos, false, nullptr, ETeleportType::TeleportPhysics);
			Ball->SetActorLocation(ScorerPos + FVector(40.0, 0.0, 20.0), false, nullptr, ETeleportType::TeleportPhysics);
			if (!bSentStrike && T >= 1.60)
			{
				bSentStrike = true;
				Replay->NotifyReplayEvent(EHurlReplayEventType::Strike);
			}
			Replay->RecordFrame(Dt144, Ball, HomeTeam, AwayTeam);
		}

		TArray<double> Timestamps;
		TestTrue(TEXT("Recorded replay timestamps available"), Replay->GetRecordedFrameTimestamps(Timestamps) && Timestamps.Num() >= 175);
		double MaxDtErr = 0.0;
		for (int32 I = 1; I < Timestamps.Num(); ++I)
		{
			MaxDtErr = FMath::Max(MaxDtErr, FMath::Abs((Timestamps[I] - Timestamps[I - 1]) - (1.0 / 60.0)));
		}
		TestTrue(FString::Printf(TEXT("Replay timestamps strictly fixed 60 Hz (max dt error %.6f s < 0.001 s)"), MaxDtErr),
			MaxDtErr < 0.001);

		Replay->TriggerScoreReplay(true, 1.0, FVector(HurlingPractice::GoalLine, 0.0, 140.0), 5.2f, 0.45f);
		const TArray<FReplayShotSegment>& Plan = Replay->GetShotPlan();
		TestEqual(TEXT("Strike event at t=2.09s splits 5.2s replay into 2 shots"), Plan.Num(), 2);
		for (const FReplayShotSegment& Seg : Plan)
		{
			const float Dur = Seg.EndPlaybackSec - Seg.StartPlaybackSec;
			TestTrue(FString::Printf(TEXT("Replay shot duration %.2f s >= 2.0 s"), Dur), Dur >= 2.0f - 1e-3f);
		}
		for (const FReplayShotSegment& Seg : Plan)
		{
			TestTrue(TEXT("A score without a recorded strike never uses Striker's View"), Seg.Angle != EHurlReplayCamAngle::StrikerView);
		}
		if (Plan.Num() == 2)
		{
			TestTrue(TEXT("Replay shot cut occurs on distinct camera angles"), Plan[0].Angle != Plan[1].Angle);
			TestTrue(FString::Printf(TEXT("Replay shot cut aligns with recorded Strike timestamp (cut=%.2fs, expected ~2.09s)"), Plan[0].EndPlaybackSec),
				FMath::Abs(Plan[0].EndPlaybackSec - 2.09f) < 0.10f);
		}
		Replay->SkipReplay();
		Replay->ResetBuffer();
		Replay->SetAllowInAutomation(bPrevAllow);
	}

	return true;
}

// ============================================================================================================
// Phase 1 Camera Zoom / Depth Test, PT P8a: per-camera closeness presets (clamped stepping, monotonic distance, crisp glides)
// ============================================================================================================
#if !HURL_PT8A_LEGACY_RED
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraZoomDepthTest, "HurlingGame.PT.Camera.ZoomDepth",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlPTCameraZoomDepthTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;
	UWorld* W = FindPTGameWorld();
	if (!TestNotNull(TEXT("Active game world available"), W))
	{
		return false;
	}
	auto* PC = W->GetFirstPlayerController<AHurlingPracticeController>();
	auto* GameMode = W->GetAuthGameMode<AHurlingPracticeMode>();
	auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
	auto* Director = W->GetSubsystem<UMatchCameraDirector>();
	auto* Ball = GameMode ? GameMode->GetSliotar() : nullptr;
	if (!TestNotNull(TEXT("PC"), PC) || !TestNotNull(TEXT("GameMode"), GameMode)
		|| !TestNotNull(TEXT("CamMgr"), CamMgr) || !TestNotNull(TEXT("Director"), Director)
		|| !TestNotNull(TEXT("Ball"), Ball))
	{
		return false;
	}
	auto* StateComp = Ball->GetStateComponent();
	const auto& HomeTeam = GameMode->GetMatchTeam(true);
	AHurlingPlayer* PlayerA = HomeTeam.Num() > 7 ? HomeTeam[7].Get() : Cast<AHurlingPlayer>(PC->GetPawn());
	if (!TestNotNull(TEXT("StateComp"), StateComp) || !TestNotNull(TEXT("PlayerA"), PlayerA))
	{
		return false;
	}

	const EHurlingCameraView SavedView = PC->GetCameraView();
	const auto Cameras = UHurlCameraUserSettings::GetCycle(true);
	TArray<int32> SavedPresets;
	for (const EHurlingCameraView View : Cameras)
	{
		SavedPresets.Add(PC->GetCameraCloseness(View));
	}
	const int32 Widest = PC->GetCameraClosenessCount() - 1;

	// 1. PT P8a: each camera's closeness (D-pad Up closer, Down wider) clamps at its closest and widest presets.
	PC->SetCameraView(EHurlingCameraView::Broadcast);
	PC->SetCameraCloseness(EHurlingCameraView::Broadcast, 2);
	PC->AdjustCameraCloseness(-10);
	TestEqual(TEXT("Stepping far in clamps at the closest preset"), PC->GetCameraCloseness(), 0);
	PC->AdjustCameraCloseness(10);
	TestEqual(TEXT("Stepping far out clamps at the widest preset"), PC->GetCameraCloseness(), Widest);
	TestEqual(TEXT("Five presets per camera"), PC->GetCameraClosenessCount(), 5);

	// 2. Verify monotonic distance scaling from the closest to the widest preset in every camera.
	const FVector MidPos(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
	const FVector BallMid = MidPos + FVector(38.0, 16.0, 12.0);
	PlayerA->SetActorLocation(MidPos, false, nullptr, ETeleportType::TeleportPhysics);
	if (auto* Move = PlayerA->GetCharacterMovement()) { Move->Velocity = FVector::ZeroVector; }
	Ball->SetActorLocation(BallMid, false, nullptr, ETeleportType::TeleportPhysics);
	PC->SelectHurler(*PlayerA, false);
	Director->BindToSliotar(Ball);
	StateComp->ResetState();
	StateComp->NotifyPossessionGained(PlayerA, true);
	StateComp->UpdatePostPhysicsState(BallMid, FVector::ZeroVector, 1.f / 60.f);

	for (const EHurlingCameraView Mode : Cameras)
	{
		PC->SetCameraView(Mode);
		double PrevDist = -1.0;
		for (int32 PIdx = 0; PIdx <= Widest; ++PIdx)
		{
			PC->SetCameraCloseness(Mode, PIdx);
			Director->ResetDirector(true);
			CamMgr->ResetCameraRig();
			PC->UpdateCameraManager(1.f / 60.f);
			const FMinimalViewInfo& POV = CamMgr->GetCameraCacheView();
			const double Dist = FVector::Dist2D(POV.Location, MidPos);
			const float MinFov = UHurlCameraTuning::GetDefault().GlobalMinFovDeg;
			TestTrue(FString::Printf(TEXT("%s %s FOV %.1f inside [%.0f..55] deg"), PC->GetCameraViewName(), *PC->GetCameraClosenessName(), POV.FOV, MinFov),
				POV.FOV >= MinFov - 0.1f && POV.FOV <= 55.1f);
			if (PrevDist > 0.0)
			{
				TestTrue(FString::Printf(TEXT("%s %s dist %.0f cm > prev %.0f cm"), PC->GetCameraViewName(), *PC->GetCameraClosenessName(), Dist, PrevDist),
					Dist > PrevDist + 20.0);
			}
			PrevDist = Dist;
		}
	}

	// 3. Live mid-play closeness changes (Normal -> Very Close at 1.0 s -> Very Wide at 2.5 s) glide crisply, never in one
	//    frame, are smooth outside the glides, and follow the same path at 30 / 60 / 144 fps.
	PC->SetCameraView(EHurlingCameraView::ProAngled);
	constexpr double ZoomTestFirstChangeSec = 1.0;
	constexpr double ZoomTestSecondChangeSec = 2.5;
	constexpr double ZoomTestGlideSec = 1.2;
	constexpr double ZoomTestRunSec = 5.0;
	TArray<FHurlCameraTelemetrySample> Runs[3];
	for (int32 RIdx = 0; RIdx < 3; ++RIdx)
	{
		const int32 Fps = TestFrameRates[RIdx];
		const float Dt = 1.f / static_cast<float>(Fps);
		const int32 TotalFrames = FMath::RoundToInt(ZoomTestRunSec * Fps);
		PC->SetCameraCloseness(EHurlingCameraView::ProAngled, 2);
		Director->ResetDirector(true);
		CamMgr->ResetCameraRig();

		double MaxFirstStepFrac = 0.0;
		double MaxStepFrac = 0.0;
		TArray<FVector> Rel;
		for (int32 Frame = 0; Frame < TotalFrames; ++Frame)
		{
			const double T = static_cast<double>(Frame) / static_cast<double>(Fps);
			if (T >= ZoomTestSecondChangeSec - 1e-6)
			{
				PC->SetCameraCloseness(EHurlingCameraView::ProAngled, Widest);
			}
			else if (T >= ZoomTestFirstChangeSec - 1e-6)
			{
				PC->SetCameraCloseness(EHurlingCameraView::ProAngled, 0);
			}
			const FVector PPos(-1200.0 + 480.0 * T, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			const FVector BPos = PPos + FVector(38.0, 16.0, 12.0);
			PlayerA->SetActorLocation(PPos, false, nullptr, ETeleportType::TeleportPhysics);
			if (auto* Move = PlayerA->GetCharacterMovement()) { Move->Velocity = FVector(480.0, 0.0, 0.0); }
			Ball->SetActorLocation(BPos, false, nullptr, ETeleportType::TeleportPhysics);
			StateComp->UpdatePostPhysicsState(BPos, FVector(480.0, 0.0, 0.0), Dt);
			PC->UpdateCameraManager(Dt);

			const FMinimalViewInfo& POV = CamMgr->GetCameraCacheView();
			const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : CamMgr->ResolveViewportAspectRatio();
			Rel.Add(POV.Location - PPos);

			FHurlCameraTelemetrySample Sm;
			Sm.TimeSec = T;
			Sm.DeltaSec = Dt;
			Sm.Location = POV.Location;
			Sm.Rotation = POV.Rotation;
			Sm.FovDeg = POV.FOV;
			Sm.Aspect = Aspect;
			Sm.bInPlay = true;
			// The deliberate closeness glides are judged on their own (below), not by the steady-play smoothness bars.
			const bool bInGlide = (T >= ZoomTestFirstChangeSec - 1e-6 && T < ZoomTestFirstChangeSec + ZoomTestGlideSec)
				|| (T >= ZoomTestSecondChangeSec - 1e-6 && T < ZoomTestSecondChangeSec + ZoomTestGlideSec);
			Sm.bCut = (Frame == 0) || CamMgr->DidRigCut() || bInGlide;
			Sm.bBallInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(BPos, POV.Location, POV.Rotation, POV.FOV, Aspect, Sm.BallUV);
			Sm.bPlayerInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(PPos, POV.Location, POV.Rotation, POV.FOV, Aspect, Sm.PlayerUV);
			Runs[RIdx].Add(Sm);
		}

		// Each glide, measured on the lens's offset from the running player: the first frame moves it only a little, no frame
		// takes a big share of the change, and it has settled by the end of the window.
		for (const double ChangeT : {ZoomTestFirstChangeSec, ZoomTestSecondChangeSec})
		{
			const int32 C = FMath::RoundToInt(ChangeT * Fps);
			const int32 E = FMath::Min(Rel.Num() - 1, C + FMath::RoundToInt(ZoomTestGlideSec * Fps) - 1);
			const double Change = FMath::Max(1.0, FVector::Dist(Rel[C], Rel[E]));
			MaxFirstStepFrac = FMath::Max(MaxFirstStepFrac, FVector::Dist(Rel[C + 1], Rel[C]) / Change);
			for (int32 I = C + 1; I <= E; ++I)
			{
				MaxStepFrac = FMath::Max(MaxStepFrac, FVector::Dist(Rel[I], Rel[I - 1]) / Change);
			}
		}

		const FHurlCameraMetricsReport Rep = Evaluate(Runs[RIdx], false);
		AddInfo(FString::Printf(TEXT("[PT.Camera.ZoomDepth @ %dfps] %s firstGlideStep=%.1f%% maxGlideStep=%.1f%%"),
			Fps, *Rep.ToSummaryString(), MaxFirstStepFrac * 100.0, MaxStepFrac * 100.0));
		// Per 60 fps frame: no more than 5 % on the first frame or 12 % on any (scaled to the frame's length).
		const double FrameScale = 60.0 / static_cast<double>(Fps);
		TestTrue(FString::Printf(TEXT("ZoomDepth @ %dfps: no one-frame pop (first glide frame %.1f%% of the change < %.1f%%)"), Fps, MaxFirstStepFrac * 100.0,
			5.0 * FrameScale), MaxFirstStepFrac < 0.05 * FrameScale);
		TestTrue(FString::Printf(TEXT("ZoomDepth @ %dfps: no frame takes more than %.1f%% of a glide (%.1f%%)"), Fps, 12.0 * FrameScale, MaxStepFrac * 100.0),
			MaxStepFrac < 0.12 * FrameScale);
		TestTrue(FString::Printf(TEXT("ZoomDepth @ %dfps: pos jitter RMS %.3f < 0.50 cm, max %.3f < 2.0 cm"), Fps, Rep.PositionJitterRmsCm, Rep.PositionJitterMaxCm),
			Rep.PositionJitterRmsCm < TargetPosJitterRmsCm && Rep.PositionJitterMaxCm < TargetPosJitterMaxCm);
		TestTrue(FString::Printf(TEXT("ZoomDepth @ %dfps: rot jitter RMS %.4f < 0.03 deg, max %.4f < 0.15 deg"), Fps, Rep.RotationJitterRmsDeg, Rep.RotationJitterMaxDeg),
			Rep.RotationJitterRmsDeg < TargetRotJitterRmsDeg && Rep.RotationJitterMaxDeg < TargetRotJitterMaxDeg);
		TestTrue(FString::Printf(TEXT("ZoomDepth @ %dfps: ball %.1f%% >= 99%% & player %.1f%% == 100%%"), Fps, Rep.BallSafeFramePct, Rep.PlayerSafeFramePct),
			Rep.BallSafeFramePct >= TargetBallSafeFramePct && Rep.PlayerSafeFramePct >= TargetPlayerSafeFramePct);
	}

	const FHurlPathComparisonResult Cmp30_144 = ComparePaths(Runs[0], Runs[2]);
	TestTrue(FString::Printf(TEXT("ZoomDepth: 30 vs 144 fps path max diff %.2f cm < 5.0 cm"), Cmp30_144.MaxDiffCm),
		Cmp30_144.ComparedSamples > 20 && Cmp30_144.MaxDiffCm < TargetFrameTimeMatchCm);

	PC->SetCameraView(SavedView);
	for (int32 I = 0; I < Cameras.Num(); ++I)
	{
		PC->SetCameraCloseness(Cameras[I], SavedPresets[I]);
	}
	return true;
}

#endif // !HURL_PT8A_LEGACY_RED

// ============================================================================================================
// PT P8a: closeness presets, stadium clearance, Broadcast long strikes, and the Phase 1 bars at presets 0 / 2 / 4
// ============================================================================================================
namespace
{
	/** The cameras with five closeness presets (Pro: the PT P8b FIFA-style camera). */
	const EHurlingCameraView P8aCameras[] = {EHurlingCameraView::Broadcast, EHurlingCameraView::EndToEnd,
		EHurlingCameraView::ProAngled, EHurlingCameraView::BeAPro};
	constexpr int32 P8aPresetCount = 5;
	/** Owner bars (17 Dec 2026): the player's on-screen height at Very Close is >= 2.5x Very Wide's, each step >= 1.2x. */
	constexpr double P8aCloseToWideMinRatio = 2.5;
	constexpr double P8aStepMinRatio = 1.2;
	/** Each preset's measured centre-spot screen height (fraction of the screen) must stay within this share of its band. */
	constexpr double P8aBandTolerance = 0.10;
	/** A closeness change: the first frame moves the lens less than this share of the change; 90 % / 99 % done by these (s). */
	constexpr double P8aGlideFirstFrameMaxFrac = 0.05;
	/** Owner: about a 0.12 s half-life. */
	constexpr double P8aGlideHalfSec = 0.15;
	constexpr double P8aGlide90Sec = 0.35;
	constexpr double P8aGlide99Sec = 0.60;
	constexpr double P8aCentreSettleSec = 1.5;
	constexpr double P8aPlayerHeightCm = HurlingPractice::CapsuleHalfHeight * 2.0;

	/**
	 * Measured player screen height (fraction of the screen height) at the centre spot, settled, 16:9, presets 0..4 (closest
	 * first): HurlingGame.PT.Camera.Closeness.* on the P8a build (the Pro row re-measured on the PT P8b Pro camera, which
	 * keeps P8a's presets). Broadcast, End-to-End, Pro Angled, Pro.
	 */
	const double P8aMeasuredScreenHeight[4][P8aPresetCount] = {
		{0.1305, 0.0980, 0.0760, 0.0568, 0.0426},
		{0.2049, 0.1540, 0.1096, 0.0795, 0.0583},
		{0.3050, 0.2465, 0.1791, 0.1285, 0.0948},
		{0.5776, 0.4516, 0.3676, 0.2829, 0.2132},
	};

	const TCHAR* P8aCameraLabel(EHurlingCameraView View)
	{
		switch (View)
		{
		case EHurlingCameraView::Broadcast: return TEXT("Broadcast");
		case EHurlingCameraView::EndToEnd:  return TEXT("EndToEnd");
		case EHurlingCameraView::BeAPro:    return TEXT("Pro");
		case EHurlingCameraView::ProAngled:
		default:                            return TEXT("ProAngled");
		}
	}

	int32 P8aCameraIndex(EHurlingCameraView View)
	{
		for (int32 I = 0; I < UE_ARRAY_COUNT(P8aCameras); ++I)
		{
			if (P8aCameras[I] == View)
			{
				return I;
			}
		}
		return 0;
	}

	struct FP8aRig
	{
		AHurlingPracticeController* PC = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlPlayerCameraManager* CamMgr = nullptr;
		UMatchCameraDirector* Director = nullptr;
		AHurlingSliotar* Ball = nullptr;
		USliotarStateComponent* State = nullptr;
		AHurlingPlayer* PlayerA = nullptr;
		AHurlingPlayer* PlayerB = nullptr;
	};

	bool P8aGetRig(FAutomationTestBase& Test, FP8aRig& Out)
	{
		UWorld* W = FindPTGameWorld();
		Out.PC = W ? W->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
		Out.Mode = W ? W->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		Out.CamMgr = Out.PC ? Cast<AHurlPlayerCameraManager>(Out.PC->PlayerCameraManager) : nullptr;
		Out.Director = W ? W->GetSubsystem<UMatchCameraDirector>() : nullptr;
		Out.Ball = Out.Mode ? Out.Mode->GetSliotar() : nullptr;
		Out.State = Out.Ball ? Out.Ball->GetStateComponent() : nullptr;
		if (Out.Mode && Out.Mode->GetMatchTeam(true).Num() < 11)
		{
			// The camera tests stage their own play; they need the match roster (the QuickMatch map starts a match).
			Out.Mode->SetDrill(*Out.PC, EPracticeDrill::Match);
		}
		const auto& Home = Out.Mode ? Out.Mode->GetMatchTeam(true) : TArray<TObjectPtr<AHurlingPlayer>>();
		Out.PlayerA = Home.Num() > 7 ? Home[7].Get() : nullptr;
		Out.PlayerB = Home.Num() > 10 ? Home[10].Get() : nullptr;
		return Test.TestTrue(TEXT("P8a camera rig: world, controller, camera manager, director, sliotar and two home hurlers"),
			Out.PC && Out.CamMgr && Out.Director && Out.Ball && Out.State && Out.PlayerA && Out.PlayerB);
	}

	void P8aPlace(AHurlingPlayer& Player, const FVector& Pos, const FVector& Vel = FVector::ZeroVector)
	{
		Player.SetActorLocation(Pos, false, nullptr, ETeleportType::TeleportPhysics);
		if (auto* Move = Player.GetCharacterMovement())
		{
			Move->Velocity = Vel;
		}
	}

	/** Stages PlayerA holding the sliotar at At (standing) and hard-cuts the rig onto it with View at Preset. */
	void P8aStageHeld(FP8aRig& Rig, EHurlingCameraView View, int32 Preset, const FVector& At, float Dt)
	{
		Rig.PC->SetCameraView(View);
		P8aSetCloseness(*Rig.PC, View, Preset);
		P8aPlace(*Rig.PlayerA, At);
		const FVector BallAt = At + FVector(38.0, 16.0, 12.0);
		Rig.Ball->SetActorLocation(BallAt, false, nullptr, ETeleportType::TeleportPhysics);
		Rig.PC->SelectHurler(*Rig.PlayerA, false);
		Rig.Director->BindToSliotar(Rig.Ball);
		Rig.State->ResetState();
		Rig.State->NotifyPossessionGained(Rig.PlayerA, true);
		Rig.State->UpdatePostPhysicsState(BallAt, FVector::ZeroVector, Dt);
		Rig.Director->ResetDirector(true);
		Rig.CamMgr->ResetCameraRig();
	}

	void P8aTick(FP8aRig& Rig, const FVector& At, float Dt)
	{
		P8aPlace(*Rig.PlayerA, At);
		const FVector BallAt = At + FVector(38.0, 16.0, 12.0);
		Rig.Ball->SetActorLocation(BallAt, false, nullptr, ETeleportType::TeleportPhysics);
		Rig.State->UpdatePostPhysicsState(BallAt, FVector::ZeroVector, Dt);
		Rig.PC->UpdateCameraManager(Dt);
	}

	struct FP8aShot
	{
		double HeightCm = 0.0;
		double DistanceCm = 0.0;
		float FovDeg = 0.f;
		double PitchDeg = 0.0;
		double ScreenHeight = 0.0;
	};

	FP8aShot P8aMeasure(const FP8aRig& Rig, const FVector& At)
	{
		const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
		const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : Rig.CamMgr->ResolveViewportAspectRatio();
		FP8aShot Shot;
		Shot.HeightCm = POV.Location.Z;
		Shot.DistanceCm = FVector::Dist2D(POV.Location, At);
		Shot.FovDeg = POV.FOV;
		Shot.PitchDeg = POV.Rotation.Pitch;
		Shot.ScreenHeight = HurlCameraMetrics::ComputePlayerScreenHeightFrac(At - FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight),
			P8aPlayerHeightCm, POV.Location, POV.Rotation, POV.FOV, Aspect);
		return Shot;
	}

	/** The settled look of a camera's preset with the player holding the sliotar on the centre spot. */
	FP8aShot P8aMeasureCentreSpot(FP8aRig& Rig, EHurlingCameraView View, int32 Preset)
	{
		const FVector Centre(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
		constexpr float Dt = 1.f / 60.f;
		P8aStageHeld(Rig, View, Preset, Centre, Dt);
		for (int32 Frame = 0; Frame < FMath::RoundToInt(P8aCentreSettleSec * 60.0); ++Frame)
		{
			P8aTick(Rig, Centre, Dt);
		}
		return P8aMeasure(Rig, Centre);
	}

	/** Measures all five presets of View at the centre spot and checks the owner bars (ratios) and the measured bands. */
	bool P8aCheckClosenessBars(FAutomationTestBase& Test, FP8aRig& Rig, EHurlingCameraView View, TArray<FP8aShot>& OutShots)
	{
		OutShots.Reset();
		for (int32 Preset = 0; Preset < P8aPresetCount; ++Preset)
		{
			OutShots.Add(P8aMeasureCentreSpot(Rig, View, Preset));
			const FP8aShot& S = OutShots.Last();
			Test.AddInfo(FString::Printf(TEXT("[PT8a] Closeness %s preset %d: height %.2f m, distance %.2f m, FOV %.1f deg, pitch %.1f deg, player %.2f%% of the screen height"),
				P8aCameraLabel(View), Preset, S.HeightCm / 100.0, S.DistanceCm / 100.0, S.FovDeg, S.PitchDeg, S.ScreenHeight * 100.0));
		}
		const double CloseToWide = OutShots[0].ScreenHeight / FMath::Max(OutShots.Last().ScreenHeight, 1e-6);
		Test.TestTrue(FString::Printf(TEXT("%s: closest preset shows the player %.2fx the widest's height (>= %.1fx)"), P8aCameraLabel(View), CloseToWide, P8aCloseToWideMinRatio),
			CloseToWide >= P8aCloseToWideMinRatio);
		for (int32 Preset = 1; Preset < P8aPresetCount; ++Preset)
		{
			const FP8aShot& Closer = OutShots[Preset - 1];
			const FP8aShot& Wider = OutShots[Preset];
			const double Step = Closer.ScreenHeight / FMath::Max(Wider.ScreenHeight, 1e-6);
			Test.TestTrue(FString::Printf(TEXT("%s: preset %d -> %d shrinks the player %.2fx (>= %.1fx)"), P8aCameraLabel(View), Preset - 1, Preset, Step, P8aStepMinRatio),
				Step >= P8aStepMinRatio);
			Test.TestTrue(FString::Printf(TEXT("%s: preset %d -> %d moves the lens back (%.0f -> %.0f cm) and not lower (%.0f -> %.0f cm)"),
				P8aCameraLabel(View), Preset - 1, Preset, Closer.DistanceCm, Wider.DistanceCm, Closer.HeightCm, Wider.HeightCm),
				Wider.DistanceCm > Closer.DistanceCm && Wider.HeightCm >= Closer.HeightCm - 1.0);
			Test.TestTrue(FString::Printf(TEXT("%s: preset %d -> %d does not narrow the lens (%.1f -> %.1f deg)"), P8aCameraLabel(View), Preset - 1, Preset, Closer.FovDeg, Wider.FovDeg),
				Wider.FovDeg >= Closer.FovDeg - 0.1f);
		}
		const int32 Cam = P8aCameraIndex(View);
		for (int32 Preset = 0; Preset < P8aPresetCount; ++Preset)
		{
			const double Band = P8aMeasuredScreenHeight[Cam][Preset];
			if (Band > 0.0)
			{
				Test.TestTrue(FString::Printf(TEXT("%s preset %d: player %.2f%% of the screen inside its measured band %.2f%% +-%.0f%%"),
					P8aCameraLabel(View), Preset, OutShots[Preset].ScreenHeight * 100.0, Band * 100.0, P8aBandTolerance * 100.0),
					FMath::Abs(OutShots[Preset].ScreenHeight - Band) <= Band * P8aBandTolerance);
			}
		}
		return true;
	}

	/** A closeness change mid-play: glides crisply (no one-frame pop) and settles (relative to the player, at 60 fps). */
	void P8aCheckClosenessGlide(FAutomationTestBase& Test, FP8aRig& Rig, EHurlingCameraView View, int32 From, int32 To)
	{
		const FVector At(-600.0, 300.0, HurlingPractice::CapsuleHalfHeight + 2.0);
		constexpr float Dt = 1.f / 60.f;
		constexpr double ChangeSec = 1.0;
		constexpr double RunSec = ChangeSec + P8aGlide99Sec + 0.8;
		P8aStageHeld(Rig, View, From, At, Dt);
		TArray<FVector> Rel;
		TArray<float> Fov;
		const int32 ChangeFrame = FMath::RoundToInt(ChangeSec * 60.0);
		for (int32 Frame = 0; Frame < FMath::RoundToInt(RunSec * 60.0); ++Frame)
		{
			if (Frame == ChangeFrame)
			{
				P8aSetCloseness(*Rig.PC, View, To);
			}
			P8aTick(Rig, At, Dt);
			const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
			Rel.Add(POV.Location - At);
			Fov.Add(POV.FOV);
		}
		const FVector Start = Rel[ChangeFrame - 1];
		const FVector End = Rel.Last();
		const double Change = FMath::Max(1.0, FVector::Dist(Start, End));
		const auto DoneAt = [&](double Sec)
		{
			const int32 I = FMath::Min(Rel.Num() - 1, ChangeFrame - 1 + FMath::RoundToInt(Sec * 60.0));
			return 1.0 - FVector::Dist(Rel[I], End) / Change;
		};
		// The change frame itself still shows the old preset; the glide starts on the next one.
		const double FirstFrame = FMath::Max(FVector::Dist(Rel[ChangeFrame], Start), FVector::Dist(Rel[ChangeFrame + 1], Rel[ChangeFrame])) / Change;
		const double DoneHalf = DoneAt(P8aGlideHalfSec);
		const double Done90 = DoneAt(P8aGlide90Sec);
		const double Done99 = DoneAt(P8aGlide99Sec);
		Test.AddInfo(FString::Printf(TEXT("[PT8a] Closeness %s glide %d -> %d: %.1f m change, first frame %.1f%%, %.1f%% done at %.2f s, %.1f%% at %.2f s, %.1f%% at %.2f s, FOV %.1f -> %.1f deg"),
			P8aCameraLabel(View), From, To, Change / 100.0, FirstFrame * 100.0, DoneHalf * 100.0, P8aGlideHalfSec, Done90 * 100.0, P8aGlide90Sec,
			Done99 * 100.0, P8aGlide99Sec, Fov[ChangeFrame - 1], Fov.Last()));
		Test.TestTrue(FString::Printf(TEXT("%s glide %d -> %d: no one-frame pop (first frame %.1f%% of the change < %.0f%%)"), P8aCameraLabel(View), From, To,
			FirstFrame * 100.0, P8aGlideFirstFrameMaxFrac * 100.0), FirstFrame < P8aGlideFirstFrameMaxFrac);
		Test.TestTrue(FString::Printf(TEXT("%s glide %d -> %d: halfway by %.2f s (%.1f%%)"), P8aCameraLabel(View), From, To, P8aGlideHalfSec, DoneHalf * 100.0),
			DoneHalf >= 0.5);
		Test.TestTrue(FString::Printf(TEXT("%s glide %d -> %d: crisp (%.1f%% done by %.2f s, >= 90%%)"), P8aCameraLabel(View), From, To, Done90 * 100.0, P8aGlide90Sec),
			Done90 >= 0.90);
		Test.TestTrue(FString::Printf(TEXT("%s glide %d -> %d: settled (%.1f%% done by %.2f s, >= 99%%)"), P8aCameraLabel(View), From, To, Done99 * 100.0, P8aGlide99Sec),
			Done99 >= 0.99);
	}

	bool RunP8aClosenessTest(FAutomationTestBase& Test, EHurlingCameraView View)
	{
		FP8aRig Rig;
		if (!P8aGetRig(Test, Rig))
		{
			return false;
		}
		const EHurlingCameraView SavedView = Rig.PC->GetCameraView();
		const int32 SavedPreset = P8aGetCloseness(*Rig.PC, View);
		TArray<FP8aShot> Shots;
		P8aCheckClosenessBars(Test, Rig, View, Shots);
		P8aCheckClosenessGlide(Test, Rig, View, 2, 0);
		P8aCheckClosenessGlide(Test, Rig, View, 0, P8aPresetCount - 1);
		P8aSetCloseness(*Rig.PC, View, SavedPreset);
		Rig.PC->SetCameraView(SavedView);
		return true;
	}

	/** The P1 jitter / framing scenario at presets 0, 2 and 4, after the preset's own bars at the centre spot. */
	bool RunP8aPresetTest(FAutomationTestBase& Test, EPTCameraModeUnderTest Mode, bool bJitter)
	{
		const EHurlingCameraView View = ResolveViewEnum(Mode);
		FP8aRig Rig;
		if (!P8aGetRig(Test, Rig))
		{
			return false;
		}
		const int32 SavedPreset = P8aGetCloseness(*Rig.PC, View);
		const FP8aShot Closest = P8aMeasureCentreSpot(Rig, View, 0);
		const FP8aShot Widest = P8aMeasureCentreSpot(Rig, View, P8aPresetCount - 1);
		const double Ratio = Closest.ScreenHeight / FMath::Max(Widest.ScreenHeight, 1e-6);
		Test.TestTrue(FString::Printf(TEXT("%s: the presets under test span %.2fx in player height (>= %.1fx)"), ModeLabel(Mode), Ratio, P8aCloseToWideMinRatio),
			Ratio >= P8aCloseToWideMinRatio);
		P8aSetCloseness(*Rig.PC, View, SavedPreset);
		for (const int32 Preset : {0, 2, P8aPresetCount - 1})
		{
			Test.AddInfo(FString::Printf(TEXT("[PT8a] %s %s at preset %d"), bJitter ? TEXT("Jitter") : TEXT("Framing"), ModeLabel(Mode), Preset));
			const bool bOk = bJitter ? RunModeJitterTest(Test, Mode, Preset) : RunModeFramingTest(Test, Mode, Preset);
			if (!bOk)
			{
				return false;
			}
		}
		return true;
	}

	// ---- Stadium clearance (stadium_layout.json; the stadium meshes have no collision) ----
	struct FP8aStadium
	{
		double BackstopX = 0.0, BackstopHalfY = 0.0, BackstopTopZ = 0.0;
		double TerraceFrontX = 0.0, TerraceFrontTopZ = 0.0, TerraceBackX = 0.0, TerraceTopZ = 0.0, TerraceHalfY = 0.0;
		double BoardFrontX = 0.0, BoardBackX = 0.0, BoardHalfY = 0.0, BoardTopZ = 0.0;
	};

	bool P8aReadStadium(FAutomationTestBase& Test, FP8aStadium& Out)
	{
		FString Text;
		const FString Path = FPaths::ProjectContentDir() / TEXT("Ashfield/Data/stadium_layout.json");
		TSharedPtr<FJsonObject> Root;
		if (!Test.TestTrue(TEXT("stadium_layout.json reads"), FFileHelper::LoadFileToString(Text, *Path)
			&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) && Root.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FJsonObject>* Info = nullptr;
		const TSharedPtr<FJsonObject>* Stop = nullptr;
		const TSharedPtr<FJsonObject>* Terrace = nullptr;
		const TSharedPtr<FJsonObject>* Board = nullptr;
		if (!Test.TestTrue(TEXT("stadium_layout.json has the ball-stop, end terrace and scoreboard bounds"),
			Root->TryGetObjectField(TEXT("info"), Info) && (*Info)->TryGetObjectField(TEXT("ballstop"), Stop)
			&& (*Info)->TryGetObjectField(TEXT("end_terrace"), Terrace) && (*Info)->TryGetObjectField(TEXT("scoreboard"), Board)))
		{
			return false;
		}
		Out.BackstopX = (*Stop)->GetNumberField(TEXT("x"));
		Out.BackstopHalfY = (*Stop)->GetNumberField(TEXT("half_width_y"));
		Out.BackstopTopZ = (*Stop)->GetNumberField(TEXT("top_z"));
		Out.TerraceFrontX = (*Terrace)->GetNumberField(TEXT("front_x"));
		Out.TerraceFrontTopZ = (*Terrace)->GetNumberField(TEXT("front_fence_top_z"));
		Out.TerraceBackX = (*Terrace)->GetNumberField(TEXT("back_x"));
		Out.TerraceTopZ = (*Terrace)->GetNumberField(TEXT("back_fence_top_z"));
		Out.TerraceHalfY = (*Terrace)->GetNumberField(TEXT("half_width_y"));
		Out.BoardFrontX = (*Board)->GetNumberField(TEXT("front_x"));
		Out.BoardBackX = (*Board)->GetNumberField(TEXT("back_x"));
		Out.BoardHalfY = (*Board)->GetNumberField(TEXT("half_width_y"));
		Out.BoardTopZ = (*Board)->GetNumberField(TEXT("top_z"));
		// The ball-stop poles listed in the layout sit on the same plane and width.
		const TArray<TSharedPtr<FJsonValue>>* Poles = nullptr;
		if ((*Info)->TryGetArrayField(TEXT("ballstop_pole_sockets_ue"), Poles) && Poles->Num() > 0)
		{
			const TArray<TSharedPtr<FJsonValue>>& Pole = (*Poles)[0]->AsArray();
			Test.TestTrue(TEXT("The ball-stop bounds match the pole sockets"),
				FMath::IsNearlyEqual(FMath::Abs(Pole[0]->AsNumber()), Out.BackstopX, 1.0) && FMath::IsNearlyEqual(FMath::Abs(Pole[1]->AsNumber()), Out.BackstopHalfY, 1.0));
		}
		return true;
	}

	/** Lowest a sightline from Cam to Target clears at the plane |X| = EdgeX within HalfY (or a large number if it does not cross). */
	double P8aSightlineZAt(const FVector& Cam, const FVector& Target, double EdgeX, double HalfY)
	{
		const double End = Cam.X >= 0.0 ? 1.0 : -1.0;
		const double CamAlong = Cam.X * End;
		const double TargetAlong = Target.X * End;
		if (CamAlong <= EdgeX || TargetAlong >= EdgeX)
		{
			return TNumericLimits<double>::Max();
		}
		const double T = (CamAlong - EdgeX) / (CamAlong - TargetAlong);
		const FVector At = FMath::Lerp(Cam, Target, T);
		return FMath::Abs(At.Y) <= HalfY ? At.Z : TNumericLimits<double>::Max();
	}

	/** Every way a lens at Cam looking at Target can be inside, or see through, the stadium's end structures (empty = clear). */
	FString P8aStadiumViolation(const FP8aStadium& S, const FVector& Cam, const FVector& Target)
	{
		using namespace HurlingPractice;
		const double CamAlong = FMath::Abs(Cam.X);
		if (CamAlong >= S.TerraceFrontX && CamAlong <= S.TerraceBackX && FMath::Abs(Cam.Y) <= S.TerraceHalfY && Cam.Z < S.TerraceTopZ)
		{
			return FString::Printf(TEXT("lens inside the end terrace (z %.0f < %.0f)"), Cam.Z, S.TerraceTopZ);
		}
		if (Cam.X >= S.BoardFrontX && Cam.X <= S.BoardBackX && FMath::Abs(Cam.Y) <= S.BoardHalfY && Cam.Z < S.BoardTopZ)
		{
			return TEXT("lens inside the scoreboard");
		}
		struct FEdge { const TCHAR* Name; double X, HalfY, TopZ; bool bPlusXOnly; };
		const FEdge Edges[] = {
			{TEXT("ball-stop net"), S.BackstopX, S.BackstopHalfY, S.BackstopTopZ, false},
			{TEXT("end terrace front"), S.TerraceFrontX, S.TerraceHalfY, S.TerraceFrontTopZ, false},
			{TEXT("end terrace back"), S.TerraceBackX, S.TerraceHalfY, S.TerraceTopZ, false},
			{TEXT("scoreboard"), S.BoardFrontX, S.BoardHalfY, S.BoardTopZ, true},
			{TEXT("crossbar"), GoalLine, PostOffset, CrossbarHeight + CrossbarThickness, false},
		};
		for (const FEdge& E : Edges)
		{
			if (E.bPlusXOnly && Cam.X < 0.0)
			{
				continue;
			}
			const double Z = P8aSightlineZAt(Cam, Target, E.X, E.HalfY);
			if (Z < E.TopZ)
			{
				return FString::Printf(TEXT("sightline under the %s (%.0f < %.0f cm)"), E.Name, Z, E.TopZ);
			}
		}
		return FString();
	}

	struct FP8aClearCase
	{
		FVector Player;
		FVector Ball;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraClosenessBroadcastTest, "HurlingGame.PT.Camera.Closeness.Broadcast",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraClosenessBroadcastTest::RunTest(const FString&)
{
	return RunP8aClosenessTest(*this, EHurlingCameraView::Broadcast);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraClosenessEndToEndTest, "HurlingGame.PT.Camera.Closeness.EndToEnd",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraClosenessEndToEndTest::RunTest(const FString&)
{
	return RunP8aClosenessTest(*this, EHurlingCameraView::EndToEnd);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraClosenessProAngledTest, "HurlingGame.PT.Camera.Closeness.ProAngled",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraClosenessProAngledTest::RunTest(const FString&)
{
	return RunP8aClosenessTest(*this, EHurlingCameraView::ProAngled);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraClosenessProTest, "HurlingGame.PT.Camera.Closeness.Pro",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraClosenessProTest::RunTest(const FString&)
{
	return RunP8aClosenessTest(*this, EHurlingCameraView::BeAPro);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsJitterBroadcastTest, "HurlingGame.PT.Camera.Presets.Jitter.Broadcast",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsJitterBroadcastTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::Broadcast, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsJitterEndToEndTest, "HurlingGame.PT.Camera.Presets.Jitter.EndToEnd",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsJitterEndToEndTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::EndToEnd, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsJitterProAngledTest, "HurlingGame.PT.Camera.Presets.Jitter.ProAngled",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsJitterProAngledTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::ProAngled, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsFramingBroadcastTest, "HurlingGame.PT.Camera.Presets.Framing.Broadcast",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsFramingBroadcastTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::Broadcast, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsFramingEndToEndTest, "HurlingGame.PT.Camera.Presets.Framing.EndToEnd",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsFramingEndToEndTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::EndToEnd, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsFramingProAngledTest, "HurlingGame.PT.Camera.Presets.Framing.ProAngled",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsFramingProAngledTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::ProAngled, false);
}

// PT P8b: the Pro camera's presets 0 / 2 / 4 on the Phase 1 scenario: its smoothness bars, and its framing bars (the pro in
// the 85 % frame, the sliotar framed or arrowed, the lens facing the attacking goal, the preset's height and distance).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsJitterProTest, "HurlingGame.PT.Camera.Presets.Jitter.Pro",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsJitterProTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::BeAPro, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraPresetsFramingProTest, "HurlingGame.PT.Camera.Presets.Framing.Pro",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraPresetsFramingProTest::RunTest(const FString&)
{
	return RunP8aPresetTest(*this, EPTCameraModeUnderTest::BeAPro, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraStadiumClearanceTest, "HurlingGame.PT.Camera.StadiumClearance",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraStadiumClearanceTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	FP8aStadium Stadium;
	FP8aRig Rig;
	if (!P8aReadStadium(*this, Stadium) || !P8aGetRig(*this, Rig))
	{
		return false;
	}
#if HURL_PT8A_LEGACY_RED
	AddError(TEXT("45094ef's camera tuning has no stadium bounds to keep in step with stadium_layout.json."));
#else
	// The camera's analytical clearance uses the tuning's copy of the bounds: it must match the layout.
	const UHurlCameraTuning& T = UHurlCameraTuning::GetDefault();
	TestTrue(TEXT("Tuning ball-stop bounds match stadium_layout.json"), FMath::IsNearlyEqual(static_cast<double>(T.BackstopXCm), Stadium.BackstopX, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.BackstopHalfWidthCm), Stadium.BackstopHalfY, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.BackstopTopZCm), Stadium.BackstopTopZ, 1.0));
	TestTrue(TEXT("Tuning end-terrace bounds match stadium_layout.json"), FMath::IsNearlyEqual(static_cast<double>(T.EndTerraceFrontXCm), Stadium.TerraceFrontX, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.EndTerraceFrontTopZCm), Stadium.TerraceFrontTopZ, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.EndTerraceBackXCm), Stadium.TerraceBackX, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.EndTerraceTopZCm), Stadium.TerraceTopZ, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.EndTerraceHalfWidthCm), Stadium.TerraceHalfY, 1.0));
	TestTrue(TEXT("Tuning scoreboard bounds match stadium_layout.json"), FMath::IsNearlyEqual(static_cast<double>(T.ScoreboardFrontXCm), Stadium.BoardFrontX, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.ScoreboardBackXCm), Stadium.BoardBackX, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.ScoreboardHalfWidthCm), Stadium.BoardHalfY, 1.0)
		&& FMath::IsNearlyEqual(static_cast<double>(T.ScoreboardTopZCm), Stadium.BoardTopZ, 1.0));
#endif

	// Play across the pitch, its ends and corners, and long balls; every camera and preset, each lens pose of a hard cut and
	// the second after it, judged against the layout's bounds (the lens and its sightline to the player's boots).
	TArray<FP8aClearCase> Cases;
	const double Z = CapsuleHalfHeight + 2.0;
	for (const double X : {-7100.0, -6600.0, -5250.0, -2500.0, 0.0, 2500.0, 5250.0, 6600.0, 7100.0})
	{
		for (const double Y : {-4000.0, -1200.0, 0.0, 1200.0, 4000.0})
		{
			Cases.Add({FVector(X, Y, Z), FVector(X + 38.0, Y + 16.0, Z + 12.0)});
		}
	}
	Cases.Add({FVector(-GoalLine + 300.0, 0.0, Z), FVector(-GoalLine + 4500.0, 2500.0, BallRadius)});
	Cases.Add({FVector(-GoalLine + 2000.0, -3000.0, Z), FVector(GoalLine - 2000.0, 3000.0, BallRadius)});
	Cases.Add({FVector(GoalLine - 300.0, 3500.0, Z), FVector(-1000.0, -3500.0, BallRadius)});

	constexpr float Dt = 1.f / 30.f;
	constexpr int32 FramesPerCase = 30;
	const EHurlingCameraView SavedView = Rig.PC->GetCameraView();
	int32 Poses = 0;
	// PT P8b: and the Pro camera, which must also never sit in a goal (behind the line between the posts).
	for (const EHurlingCameraView View : {EHurlingCameraView::Broadcast, EHurlingCameraView::EndToEnd, EHurlingCameraView::ProAngled, EHurlingCameraView::BeAPro})
	{
		const int32 SavedPreset = P8aGetCloseness(*Rig.PC, View);
		for (int32 Preset = 0; Preset < P8aPresetCount; ++Preset)
		{
			int32 Violations = 0;
			FString First;
			double MaxLensX = 0.0;
			for (const FP8aClearCase& Case : Cases)
			{
				P8aStageHeld(Rig, View, Preset, Case.Player, Dt);
				Rig.Ball->SetActorLocation(Case.Ball, false, nullptr, ETeleportType::TeleportPhysics);
				for (int32 Frame = 0; Frame < FramesPerCase; ++Frame)
				{
					P8aPlace(*Rig.PlayerA, Case.Player);
					Rig.Ball->SetActorLocation(Case.Ball, false, nullptr, ETeleportType::TeleportPhysics);
					Rig.State->UpdatePostPhysicsState(Case.Ball, FVector::ZeroVector, Dt);
					Rig.PC->UpdateCameraManager(Dt);
					const FVector Cam = Rig.CamMgr->GetCameraCacheView().Location;
					MaxLensX = FMath::Max(MaxLensX, FMath::Abs(Cam.X));
					FString Why = P8aStadiumViolation(Stadium, Cam, Case.Player - FVector(0.0, 0.0, CapsuleHalfHeight));
					if (Why.IsEmpty() && View == EHurlingCameraView::BeAPro && FMath::Abs(Cam.X) > GoalLine && FMath::Abs(Cam.Y) <= PostOffset)
					{
						Why = TEXT("Pro lens inside the goal");
					}
					++Poses;
					if (!Why.IsEmpty())
					{
						if (Violations++ == 0)
						{
							First = FString::Printf(TEXT("player %s, lens %s: %s"), *Case.Player.ToCompactString(), *Cam.ToCompactString(), *Why);
						}
					}
				}
			}
			AddInfo(FString::Printf(TEXT("[PT8a] StadiumClearance %s preset %d: %d cases, furthest lens |X| %.1f m, %d poses inside or seeing through the stadium%s%s"),
				P8aCameraLabel(View), Preset, Cases.Num(), MaxLensX / 100.0, Violations, First.IsEmpty() ? TEXT("") : TEXT(": first "), *First));
			TestEqual(FString::Printf(TEXT("%s preset %d: no lens pose inside or seeing through the ball-stop net, end terrace, scoreboard or crossbar"),
				P8aCameraLabel(View), Preset), Violations, 0);
		}
		P8aSetCloseness(*Rig.PC, View, SavedPreset);
	}

	// End-to-End's high presets keep their setback behind a player on his own 20: the allowance behind the goal scales with
	// the lens's height (over the ball-stop net and the end terrace, with the sightlines clear).
	{
		const FVector Own20(-GoalLine + TwentyMetreLine, 0.0, Z);
		const int32 SavedPreset = P8aGetCloseness(*Rig.PC, EHurlingCameraView::EndToEnd);
		P8aStageHeld(Rig, EHurlingCameraView::EndToEnd, P8aPresetCount - 1, Own20, Dt);
		for (int32 Frame = 0; Frame < 60; ++Frame)
		{
			P8aTick(Rig, Own20, Dt);
		}
		const FVector Cam = Rig.CamMgr->GetCameraCacheView().Location;
		const double BehindLine = -GoalLine - Cam.X;
		AddInfo(FString::Printf(TEXT("[PT8a] StadiumClearance End-to-End widest preset, player on his own 20: lens %.1f m behind the goal line, %.1f m up"),
			BehindLine / 100.0, Cam.Z / 100.0));
		TestTrue(FString::Printf(TEXT("End-to-End widest preset sits back over the end (%.1f m behind the goal line, >= 10 m)"), BehindLine / 100.0),
			BehindLine >= 1000.0);
		P8aSetCloseness(*Rig.PC, EHurlingCameraView::EndToEnd, SavedPreset);
	}
	Rig.PC->SetCameraView(SavedView);
	AddInfo(FString::Printf(TEXT("[PT8a] StadiumClearance checked %d lens poses"), Poses));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPTCameraBroadcastLongStrikeTest, "HurlingGame.PT.Camera.Broadcast.LongStrikeNoPump",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlPTCameraBroadcastLongStrikeTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	using namespace HurlCameraMetrics;
	FP8aRig Rig;
	if (!P8aGetRig(*this, Rig))
	{
		return false;
	}
	// A 70 m strike at Broadcast's closest preset: the striker on the near half, his teammate takes it 70 m upfield.
	constexpr double LongStrikeStrikeT = 1.0;
	constexpr double LongStrikeAfterSec = 3.0;
	constexpr double LongStrikeReturnSec = 1.5;
	constexpr double LongStrikeReturnFovTolDeg = 1.0;
	constexpr double LongStrikePumpTolDeg = 0.25;
	constexpr double LongStrikeMinWidenDeg = 5.0;
	constexpr double LongStrikeLeadSec = 1.0;
	constexpr double LongStrikeBallFramePct = 95.0;
	constexpr double LongStrikeCatchZ = 160.0;
	const double Z = CapsuleHalfHeight + 2.0;
	const FVector Striker(-3500.0, -600.0, Z);
	const FVector StrikeOrigin = Striker + FVector(40.0, 0.0, 20.0);
	const FVector StrikeVel(2840.0, 40.0, 1450.0);
	// Where the integrated flight comes down to catching height.
	double CatchT = 0.0;
	FVector CatchPos = StrikeOrigin;
	for (double U = 0.5; U < 6.0; U += 1.0 / 240.0)
	{
		FVector P, V;
		EvaluateBallisticState(StrikeOrigin, StrikeVel, U, P, V);
		if (V.Z < 0.0 && P.Z <= LongStrikeCatchZ)
		{
			CatchT = U;
			CatchPos = P;
			break;
		}
	}
	const FVector Receiver(CatchPos.X, CatchPos.Y, Z);
	AddInfo(FString::Printf(TEXT("[PT8a] LongStrike: %.1f m strike, caught after %.2f s"), FVector::Dist2D(CatchPos, StrikeOrigin) / 100.0, CatchT));
	if (!TestTrue(TEXT("The strike carries 60-80 m"), FVector::Dist2D(CatchPos, StrikeOrigin) > 6000.0 && FVector::Dist2D(CatchPos, StrikeOrigin) < 8000.0))
	{
		return false;
	}

	const int32 SavedPreset = P8aGetCloseness(*Rig.PC, EHurlingCameraView::Broadcast);
	const EHurlingCameraView SavedView = Rig.PC->GetCameraView();
	for (const int32 Fps : {30, 60})
	{
		const float Dt = 1.f / static_cast<float>(Fps);
		P8aStageHeld(Rig, EHurlingCameraView::Broadcast, 0, Striker, Dt);
		P8aPlace(*Rig.PlayerB, Receiver);
		// The preset's settled look before the strike.
		for (int32 Frame = 0; Frame < FMath::RoundToInt(LongStrikeStrikeT * Fps); ++Frame)
		{
			P8aTick(Rig, Striker, Dt);
		}
		const FMinimalViewInfo Settled = Rig.CamMgr->GetCameraCacheView();
		const double PresetFov = Settled.FOV;
		const double PresetTouch = Settled.Location.Y - Touchline;
		const double PresetZ = Settled.Location.Z;

		bool bStruck = false, bCaught = false;
		double MaxFlightFov = PresetFov, RunMaxFov = PresetFov, MaxFlightDrop = 0.0;
		double PostMinFov = 1000.0, MaxPostRise = 0.0, FovAtReturn = 0.0;
		double MaxGantryDrift = 0.0;
		int32 FlightFrames = 0, BallInFrame = 0, LeadFrames = 0, LeadOnScreen = 0;
		const int32 TotalFrames = FMath::RoundToInt((LongStrikeStrikeT + CatchT + LongStrikeAfterSec) * Fps);
		for (int32 Frame = FMath::RoundToInt(LongStrikeStrikeT * Fps); Frame < TotalFrames; ++Frame)
		{
			const double T = static_cast<double>(Frame) / Fps;
			const double U = T - LongStrikeStrikeT;
			FVector BallPos, BallVel = FVector::ZeroVector;
			const bool bFlight = U < CatchT - 1e-6;
			if (bFlight)
			{
				EvaluateBallisticState(StrikeOrigin, StrikeVel, U, BallPos, BallVel);
			}
			else
			{
				BallPos = Receiver + FVector(36.0, 16.0, 12.0);
			}
			P8aPlace(*Rig.PlayerA, Striker);
			P8aPlace(*Rig.PlayerB, Receiver);
			Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
			if (!bStruck)
			{
				bStruck = true;
				Rig.State->NotifyStrike(Rig.PlayerA, Rig.PlayerB, BallPos, BallVel, false, false);
			}
			if (!bFlight && !bCaught)
			{
				bCaught = true;
				Rig.State->NotifyPossessionGained(Rig.PlayerB, true);
				Rig.PC->SelectHurler(*Rig.PlayerB, true);
			}
			Rig.State->UpdatePostPhysicsState(BallPos, BallVel, Dt);
			Rig.PC->UpdateCameraManager(Dt);
			const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
			const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : Rig.CamMgr->ResolveViewportAspectRatio();
			MaxGantryDrift = FMath::Max(MaxGantryDrift, FMath::Max(POV.Location.Y - Touchline - PresetTouch, POV.Location.Z - PresetZ));
			if (bFlight)
			{
				++FlightFrames;
				FVector2D UV;
				BallInFrame += IsInsideSafeFrame(UV, AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(BallPos, POV.Location, POV.Rotation, POV.FOV, Aspect, UV)) ? 1 : 0;
				if (U >= 0.1)
				{
					RunMaxFov = FMath::Max(RunMaxFov, static_cast<double>(POV.FOV));
					MaxFlightDrop = FMath::Max(MaxFlightDrop, RunMaxFov - POV.FOV);
				}
				MaxFlightFov = FMath::Max(MaxFlightFov, static_cast<double>(POV.FOV));
				if (U >= CatchT - LongStrikeLeadSec)
				{
					// The landing-point lead: where it comes down is on screen as it arrives.
					++LeadFrames;
					FVector2D LandUV;
					const bool bFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(CatchPos, POV.Location, POV.Rotation, POV.FOV, Aspect, LandUV);
					LeadOnScreen += bFront && LandUV.X >= 0.0 && LandUV.X <= 1.0 && LandUV.Y >= 0.0 && LandUV.Y <= 1.0 ? 1 : 0;
				}
			}
			else
			{
				PostMinFov = FMath::Min(PostMinFov, static_cast<double>(POV.FOV));
				MaxPostRise = FMath::Max(MaxPostRise, POV.FOV - PostMinFov);
				if (U <= CatchT + LongStrikeReturnSec)
				{
					FovAtReturn = POV.FOV;
				}
			}
		}
		const double BallPct = FlightFrames > 0 ? 100.0 * BallInFrame / FlightFrames : 0.0;
		AddInfo(FString::Printf(TEXT("[PT8a] LongStrike @ %dfps: preset FOV %.1f, widest in flight %.1f, largest narrowing in flight %.2f deg, re-widening after the catch %.2f deg, FOV %.2f deg 1.5 s after the catch, gantry drift %.0f cm, ball in 85%% frame %.1f%%, landing on screen %d/%d"),
			Fps, PresetFov, MaxFlightFov, MaxFlightDrop, MaxPostRise, FovAtReturn, MaxGantryDrift, BallPct, LeadOnScreen, LeadFrames));
		TestTrue(FString::Printf(TEXT("@%dfps: the lens widens for the strike (%.1f -> %.1f deg)"), Fps, PresetFov, MaxFlightFov), MaxFlightFov >= PresetFov + LongStrikeMinWidenDeg);
		TestTrue(FString::Printf(TEXT("@%dfps: no zoom pumping in flight (narrowed %.2f deg from its widest)"), Fps, MaxFlightDrop), MaxFlightDrop <= LongStrikePumpTolDeg);
		TestTrue(FString::Printf(TEXT("@%dfps: one return after the catch (re-widened %.2f deg)"), Fps, MaxPostRise), MaxPostRise <= LongStrikePumpTolDeg);
		TestTrue(FString::Printf(TEXT("@%dfps: back to the preset within 1.5 s of the catch (%.2f vs %.2f deg)"), Fps, FovAtReturn, PresetFov),
			FMath::Abs(FovAtReturn - PresetFov) <= LongStrikeReturnFovTolDeg);
		TestTrue(FString::Printf(TEXT("@%dfps: the gantry holds its preset distance and height (drift %.0f cm <= 500 cm)"), Fps, MaxGantryDrift), MaxGantryDrift <= 500.0);
		TestTrue(FString::Printf(TEXT("@%dfps: the landing spot is on screen as the ball comes down (%d/%d frames)"), Fps, LeadOnScreen, LeadFrames),
			LeadFrames > 0 && LeadOnScreen == LeadFrames);
		TestTrue(FString::Printf(TEXT("@%dfps: ball inside the 85%% frame in flight %.1f%% (>= %.0f%%)"), Fps, BallPct, LongStrikeBallFramePct), BallPct >= LongStrikeBallFramePct);
	}
	P8aSetCloseness(*Rig.PC, EHurlingCameraView::Broadcast, SavedPreset);
	Rig.PC->SetCameraView(SavedView);
	Rig.PC->SelectHurler(*Rig.PlayerA, false);
	return true;
}

#endif
