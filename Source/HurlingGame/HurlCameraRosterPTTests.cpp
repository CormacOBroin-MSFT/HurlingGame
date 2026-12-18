#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/FileManager.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingHUD.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"

// PT P8a: the camera roster (D-pad left/right, an instant cut), the saved camera and closeness choices, the stick against
// every camera in both halves, and the half-time hard cut.
//
// Built with HURL_PT8A_LEGACY_RED 1 these tests compile against 45094ef: they drive the same D-pad, console and match flow,
// and every check that needs an API 45094ef lacks (the camera settings, the HUD's camera frame) reports a failure.
#ifndef HURL_PT8A_LEGACY_RED
#define HURL_PT8A_LEGACY_RED 0
#endif

#if !HURL_PT8A_LEGACY_RED
#include "HurlCameraUserSettings.h"
#endif

namespace HurlP8aRoster
{
	/** Shirts the tests play: team play starts on #8, Be a Pro on #11. */
	constexpr int32 P8aRosterTeamShirt = 8;
	constexpr int32 P8aRosterProShirt = 11;
	constexpr double P8aRosterLiveAfterSec = .25;
	/** The halves the half-time tests play (s): long enough to stage the play and check the cameras. */
	constexpr float P8aRosterSimHalfSec = 4.f;
	/** The play at the whistle: the human's hurler and the loose sliotar near the centre (within 12 m, so no ball teleport). */
	const FVector P8aRosterHurlerSpot(-600.0, 700.0, HurlingPractice::CapsuleHalfHeight + 2.0);
	const FVector P8aRosterBallSpot(-300.0, 400.0, HurlingPractice::BallRadius);
	constexpr double P8aRosterCentreMaxCm = 1200.0;
	/** The stick's up against the camera's forward (deg): Broadcast and the follow cam are camera-relative; Pro Angled keeps
	 *  Broadcast's controls by design (its lens is turned 18 deg upfield); End-to-End attacks up the screen. */
	constexpr double P8aRosterBroadcastTolDeg = 10.0;
	constexpr double P8aRosterEndToEndTolDeg = 5.0;
	constexpr double P8aRosterProAngledTolDeg = 25.0;
	constexpr double P8aRosterProTolDeg = 8.0;
	/** A yaw change this large between two frames is a turn the player would see as a swing unless it is a cut (deg). */
	constexpr double P8aRosterSwingDeg = 30.0;
	/** Recorded after the second half's throw-in (s). */
	constexpr double P8aRosterAfterRestartSec = 2.0;
	/** How far the lens may still turn over those seconds once the cut has landed it on the new half (deg): End-to-End is
	 *  locked down the pitch; the Pro camera keeps orbiting its hurler with the play, but never re-swings the ends (180). */
	constexpr double P8aRosterAfterCutEndToEndDeg = 20.0;
	constexpr double P8aRosterAfterCutProDeg = 60.0;

	void P8aRosterInput(APlayerController& PC, const FKey& Key, EInputEvent Event, float Value = 1.f)
	{
		PC.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), Key, Event,
			Event == IE_Released ? 0.f : Value, false, FPlatformTime::Cycles64()));
	}

	void P8aRosterTap(AHurlingPracticeController& PC, const FKey& Key)
	{
		P8aRosterInput(PC, Key, IE_Pressed);
		PC.PlayerTick(1.f / 60.f);
		P8aRosterInput(PC, Key, IE_Released);
		PC.PlayerTick(1.f / 60.f);
	}

	AHurlingPracticeController* P8aRosterPrepare(FAutomationTestBase& Test)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld() && World->HasBegunPlay())
			{
				auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
				auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
				if (Mode && Controller && Mode->GetSliotar())
				{
					Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
					Mode->SetDrill(*Controller, EPracticeDrill::Match);
					return Controller;
				}
			}
		}
		Test.AddError(TEXT("Run the camera roster tests in the game's standalone client."));
		return nullptr;
	}

	/** The camera's yaw and the stick's up (and right) on the pitch, from a fresh hard cut onto View. */
	struct FP8aStickFrame
	{
		double CameraYawDeg = 0.0;
		FVector StickUp = FVector::ZeroVector;
		FVector StickRight = FVector::ZeroVector;
		bool bCut = false;
	};

	FP8aStickFrame P8aRosterReadFrame(const AHurlingPracticeController& PC, const AHurlingPlayer& Hurler)
	{
		FP8aStickFrame Out;
		const auto* CamMgr = Cast<AHurlPlayerCameraManager>(PC.PlayerCameraManager);
		Out.CameraYawDeg = CamMgr ? CamMgr->GetCameraCacheView().Rotation.Yaw : 0.0;
		Out.bCut = CamMgr && (CamMgr->DidRigCut() || CamMgr->bGameCameraCutThisFrame);
		Out.StickUp = PC.ScreenToField(FVector2D(0.0, 1.0), Hurler.AttackEnd()).GetSafeNormal2D();
		Out.StickRight = PC.ScreenToField(FVector2D(1.0, 0.0), Hurler.AttackEnd()).GetSafeNormal2D();
		return Out;
	}

	const TCHAR* P8aRosterViewName(EHurlingCameraView View)
	{
		switch (View)
		{
		case EHurlingCameraView::Broadcast: return TEXT("Broadcast");
		case EHurlingCameraView::EndToEnd:  return TEXT("End-to-End");
		case EHurlingCameraView::BeAPro:    return TEXT("Pro");
		case EHurlingCameraView::ProAngled:
		default:                            return TEXT("Pro Angled");
		}
	}

	double P8aRosterAngleDeg(const FVector& A, const FVector& B)
	{
		return FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(A.GetSafeNormal2D(), B.GetSafeNormal2D()), -1.0, 1.0)));
	}

	double P8aRosterStickTolDeg(EHurlingCameraView View)
	{
		switch (View)
		{
		case EHurlingCameraView::Broadcast: return P8aRosterBroadcastTolDeg;
		case EHurlingCameraView::EndToEnd:  return P8aRosterEndToEndTolDeg;
		case EHurlingCameraView::ProAngled: return P8aRosterProAngledTolDeg;
		default:                            return P8aRosterProTolDeg;
		}
	}

	/** Hard-cuts View onto the play and checks the stick (and the HUD's wind / prompt frame) against the camera. */
	void P8aRosterCheckStick(FAutomationTestBase& Test, AHurlingPracticeController& PC, const AHurlingPlayer& Hurler,
		EHurlingCameraView View, int32 Half, const TCHAR* Context)
	{
		auto* CamMgr = Cast<AHurlPlayerCameraManager>(PC.PlayerCameraManager);
		PC.SetCameraView(View);
		CamMgr->ResetCameraRig();
		PC.UpdateCameraManager(1.f / 60.f);
		const FP8aStickFrame F = P8aRosterReadFrame(PC, Hurler);
		const FVector Forward = FRotator(0.0, F.CameraYawDeg, 0.0).Vector();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
		const double UpErr = P8aRosterAngleDeg(F.StickUp, Forward);
		const double RightErr = P8aRosterAngleDeg(F.StickRight, Right);
		const double Tol = P8aRosterStickTolDeg(View);
		UE_LOG(LogTemp, Display, TEXT("[PT8a] StickMapping %s half %d %s: camera yaw %.1f, stick up %.1f deg and right %.1f deg off the lens"),
			PC.GetCameraViewName(), Half, Context, F.CameraYawDeg, UpErr, RightErr);
		Test.TestTrue(FString::Printf(TEXT("%s, half %d (%s): stick up runs %.1f deg off the camera's forward (<= %.0f)"),
			PC.GetCameraViewName(), Half, Context, UpErr, Tol), UpErr <= Tol);
		Test.TestTrue(FString::Printf(TEXT("%s, half %d (%s): stick right runs %.1f deg off the camera's right (<= %.0f)"),
			PC.GetCameraViewName(), Half, Context, RightErr, Tol), RightErr <= Tol);
#if HURL_PT8A_LEGACY_RED
		Test.AddError(TEXT("45094ef's HUD reads the wind and the Shot Lab prompt from an End-to-End flag, not the camera's yaw."));
#else
		// The HUD's wind arrow and prompt read in the same frame: the stick's up is screen up for the camera's actual yaw.
		const FVector2D OnScreen = AHurlingHUD::WorldDirectionOnScreen(F.StickUp, F.CameraYawDeg);
		const double HudErr = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(-OnScreen.GetSafeNormal().Y, -1.0, 1.0)));
		Test.TestTrue(FString::Printf(TEXT("%s, half %d: the HUD draws the stick's up %.1f deg off screen up (<= %.0f)"),
			PC.GetCameraViewName(), Half, HudErr, Tol), HudErr <= Tol);
#endif
	}

	class FP8aRosterSequence : public IAutomationLatentCommand
	{
	protected:
		FP8aRosterSequence(FAutomationTestBase& InTest, AHurlingPracticeController& InController, double Budget)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + Budget)
		{
		}

		~FP8aRosterSequence() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			if (!PC)
			{
				return;
			}
			for (const TWeakObjectPtr<AHurlingPlayer>& Frozen : FrozenPlayers)
			{
				if (AHurlingPlayer* Player = Frozen.Get())
				{
					Player->GetCharacterMovement()->SetComponentTickEnabled(true);
				}
			}
			if (PC->IsPaused())
			{
				PC->SetPause(false);
			}
			if (auto* Mode = PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
			{
				Mode->StopSimMatch();
			}
			PC->SetSimulationSpectator(false);
#if !HURL_PT8A_LEGACY_RED
			// Back to the automation run's own (default) camera settings: the player's GameUserSettings.ini is never touched.
			UHurlCameraUserSettings::SetStorageOverride(FString());
#endif
			PC->ConsoleCommand(TEXT("hurl.BeAPro off"));
			if (auto* Mode = PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
			{
				Mode->ResetDrill(*PC, false);
			}
			PC->SetCameraView(EHurlingCameraView::Broadcast);
		}

		AHurlingPracticeMode* GetMode() const
		{
			const AHurlingPracticeController* PC = Controller.Get();
			return PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		}

		bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }

		/** Starts a fresh match in team play or Be a Pro; true once it is live. */
		bool EnterLive(AHurlingPracticeController& PC, AHurlingPracticeMode& Mode, double Now, bool bBeAPro)
		{
			if (!bResetIssued)
			{
				PC.ConsoleCommand(bBeAPro ? FString::Printf(TEXT("hurl.BeAPro %d"), P8aRosterProShirt) : FString(TEXT("hurl.BeAPro off")));
				Mode.ResetDrill(PC, false);
				bResetIssued = true;
				ResetAt = Now;
				return false;
			}
			if (Mode.IsPlayStopped() || Now - ResetAt < P8aRosterLiveAfterSec)
			{
				return false;
			}
			bResetIssued = false;
			return true;
		}

		void Freeze(AHurlingPlayer& Player)
		{
			Player.GetCharacterMovement()->StopMovementImmediately();
			Player.GetCharacterMovement()->SetComponentTickEnabled(false);
			FrozenPlayers.AddUnique(&Player);
		}

		void FreezeAllBut(AHurlingPracticeMode& Mode, const AHurlingPlayer* Keep)
		{
			for (const bool bHome : {true, false})
			{
				for (AHurlingPlayer* Player : Mode.GetMatchTeam(bHome))
				{
					if (IsValid(Player) && Player != Keep)
					{
						Freeze(*Player);
					}
				}
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		bool bResetIssued = false;
		double ResetAt = 0.0;
		double At = 0.0;
		int32 Step = 0;
		TArray<TWeakObjectPtr<AHurlingPlayer>> FrozenPlayers;
	};

	/**
	 * Roster: Broadcast is the team-play default and the Pro camera Be a Pro's; the D-pad cycles Broadcast -> End-to-End ->
	 * Pro Angled (the Pro camera joins in Be a Pro) with an instant cut; D-pad up / down steps the camera's closeness; the
	 * choices are saved (an isolated settings file stands in for GameUserSettings.ini) and corrupt values clamp.
	 */
	class FP8aCheckRoster final : public FP8aRosterSequence
	{
	public:
		FP8aCheckRoster(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FP8aRosterSequence(InTest, InController, 60.0)
		{
		}

		~FP8aCheckRoster() override
		{
			IFileManager::Get().Delete(*SettingsFile());
		}

		static FString SettingsFile()
		{
			return FPaths::ProjectSavedDir() / TEXT("Automation") / TEXT("HurlCameraRosterTest.ini");
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
			if (!PC || !Mode || !CamMgr || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Camera roster test timed out at step %d."), Step));
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			switch (Step)
			{
			case 0:
			{
				// An isolated settings file: absent, so the settings are the defaults.
				IFileManager::Get().Delete(*SettingsFile());
#if HURL_PT8A_LEGACY_RED
				Test.AddError(TEXT("45094ef has no saved camera settings (UHurlCameraUserSettings)."));
#else
				UHurlCameraUserSettings::SetStorageOverride(SettingsFile());
				const UHurlCameraUserSettings& S = UHurlCameraUserSettings::Get();
				Test.TestTrue(TEXT("Settings use the isolated test file"), S.GetStorageFilename() == SettingsFile());
				Test.TestTrue(TEXT("Defaults: Broadcast in team play, the Pro camera in Be a Pro"),
					S.GetCamera(false) == EHurlingCameraView::Broadcast && S.GetCamera(true) == EHurlingCameraView::BeAPro);
				Test.TestTrue(TEXT("Default presets: Broadcast Normal (2), End-to-End Standard (1), Pro Angled Normal (2), Pro Normal (2)"),
					S.GetPreset(EHurlingCameraView::Broadcast) == 2 && S.GetPreset(EHurlingCameraView::EndToEnd) == 1
					&& S.GetPreset(EHurlingCameraView::ProAngled) == 2 && S.GetPreset(EHurlingCameraView::BeAPro) == 2);
#endif
				Step = 1;
				break;
			}
			case 1:
				if (EnterLive(*PC, *Mode, Now, false))
				{
					Test.TestTrue(FString::Printf(TEXT("Team play opens on Broadcast (view: %s)"), PC->GetCameraViewName()),
						PC->GetCameraView() == EHurlingCameraView::Broadcast);
					CheckCycle(*PC, *CamMgr, false);
					Step = 2;
				}
				break;
			case 2:
				// Closeness on the D-pad: End-to-End from Standard (1), down twice (wider), up once (closer).
				PC->SetCameraView(EHurlingCameraView::Broadcast);
				P8aRosterTap(*PC, EKeys::Gamepad_DPad_Right);
				Test.TestTrue(TEXT("D-pad Right from Broadcast selects End-to-End"), PC->GetCameraView() == EHurlingCameraView::EndToEnd);
#if !HURL_PT8A_LEGACY_RED
				Test.TestEqual(TEXT("End-to-End starts on Standard"), PC->GetCameraCloseness(), 1);
				P8aRosterTap(*PC, EKeys::Gamepad_DPad_Down);
				P8aRosterTap(*PC, EKeys::Gamepad_DPad_Down);
				Test.TestEqual(TEXT("D-pad Down twice: End-to-End preset 3"), PC->GetCameraCloseness(), 3);
				P8aRosterTap(*PC, EKeys::Gamepad_DPad_Up);
				Test.TestEqual(TEXT("D-pad Up: End-to-End preset 2"), PC->GetCameraCloseness(), 2);
				P8aRosterTap(*PC, EKeys::Gamepad_DPad_Down);
				Test.TestEqual(TEXT("Broadcast keeps its own preset"), PC->GetCameraCloseness(EHurlingCameraView::Broadcast), 2);
				{
					// Saved: reloading the isolated file brings back the camera and its preset.
					UHurlCameraUserSettings::SetStorageOverride(SettingsFile());
					const UHurlCameraUserSettings& S = UHurlCameraUserSettings::Get();
					Test.TestTrue(TEXT("Saved and reloaded: team play on End-to-End at preset 3"),
						S.GetCamera(false) == EHurlingCameraView::EndToEnd && S.GetPreset(EHurlingCameraView::EndToEnd) == 3);
					FConfigFile File;
					File.Read(SettingsFile());
					int32 Saved = INDEX_NONE;
					Test.TestTrue(TEXT("The file holds EndToEndCloseness=3 in the settings section"),
						File.GetInt(*UHurlCameraUserSettings::GetConfigSection(), TEXT("EndToEndCloseness"), Saved) && Saved == 3);
				}
#endif
				Step = 3;
				break;
			case 3:
				if (EnterLive(*PC, *Mode, Now, true))
				{
					Test.TestTrue(FString::Printf(TEXT("Be a Pro opens on the Pro camera (view: %s)"), PC->GetCameraViewName()),
						PC->GetCameraView() == EHurlingCameraView::BeAPro);
					CheckCycle(*PC, *CamMgr, true);
					// Be a Pro remembers its own camera: Pro Angled here, team play keeps End-to-End.
					PC->SetCameraView(EHurlingCameraView::BeAPro);
					P8aRosterTap(*PC, EKeys::Gamepad_DPad_Right);
					Step = 4;
				}
				break;
			case 4:
				if (EnterLive(*PC, *Mode, Now, false))
				{
					Test.TestTrue(FString::Printf(TEXT("Back in team play the saved End-to-End returns (view: %s)"), PC->GetCameraViewName()),
						PC->GetCameraView() == EHurlingCameraView::EndToEnd);
#if !HURL_PT8A_LEGACY_RED
					Test.TestTrue(TEXT("Be a Pro's own choice (Pro Angled) is saved separately"),
						UHurlCameraUserSettings::Get().GetCamera(true) == EHurlingCameraView::ProAngled);
#endif
					CheckCorruptAndConsole(*PC);
					return true;
				}
				break;
			default:
				return true;
			}
			return false;
		}

	private:
		/** Every D-pad press is a cut straight to the next camera's own pose, round the mode's cycle and back. */
		void CheckCycle(AHurlingPracticeController& PC, AHurlPlayerCameraManager& CamMgr, bool bBeAPro)
		{
			// PT P8b: the Pro camera is in the cycle in team play too.
			(void)bBeAPro;
			const TArray<EHurlingCameraView> Expected{EHurlingCameraView::Broadcast, EHurlingCameraView::EndToEnd, EHurlingCameraView::BeAPro,
				EHurlingCameraView::ProAngled};
			int32 Index = Expected.Find(PC.GetCameraView());
			if (!Test.TestTrue(TEXT("The opening camera is in the mode's cycle"), Index != INDEX_NONE))
			{
				return;
			}
			CamMgr.ResetCameraRig();
			PC.UpdateCameraManager(1.f / 60.f);
			for (const int32 Direction : {1, 1, 1, 1, -1, -1, -1, -1})
			{
				P8aRosterTap(PC, Direction > 0 ? EKeys::Gamepad_DPad_Right : EKeys::Gamepad_DPad_Left);
				Index = (Index + Direction + Expected.Num()) % Expected.Num();
				Test.TestTrue(FString::Printf(TEXT("D-pad %s selects %s (got %s)"), Direction > 0 ? TEXT("Right") : TEXT("Left"),
					P8aRosterViewName(Expected[Index]), PC.GetCameraViewName()), PC.GetCameraView() == Expected[Index]);
				const FVector Before = CamMgr.GetCameraCacheView().Location;
				PC.UpdateCameraManager(1.f / 60.f);
				const FMinimalViewInfo& POV = CamMgr.GetCameraCacheView();
				// The next frame is a hard cut onto the new camera's own pose: no blend from the old one.
				Test.TestTrue(FString::Printf(TEXT("Switching to %s is an instant cut (moved %.0f cm in one frame)"), PC.GetCameraViewName(),
					FVector::Dist(Before, POV.Location)), CamMgr.DidRigCut());
			}
		}

		void CheckCorruptAndConsole(AHurlingPracticeController& PC)
		{
#if HURL_PT8A_LEGACY_RED
			(void)PC;
			Test.AddError(TEXT("45094ef has no saved camera settings to clamp, nor hurl.Camera.Closeness."));
#else
			// Corrupt values in the file clamp when loaded.
			{
				FConfigFile File;
				const FString Section = UHurlCameraUserSettings::GetConfigSection();
				File.SetString(*Section, TEXT("TeamPlayCamera"), TEXT("9"));
				File.SetString(*Section, TEXT("BeAProCamera"), TEXT("-4"));
				File.SetString(*Section, TEXT("BroadcastCloseness"), TEXT("42"));
				File.SetString(*Section, TEXT("EndToEndCloseness"), TEXT("-3"));
				File.SetString(*Section, TEXT("ProAngledCloseness"), TEXT("abc"));
				File.SetString(*Section, TEXT("ProCloseness"), TEXT("7"));
				File.Dirty = true;
				File.Write(SettingsFile());
				// The config loader reports the non-numeric value as it skips it.
				Test.AddExpectedError(TEXT("import failed for ProAngledCloseness"), EAutomationExpectedErrorFlags::Contains, 0);
				UHurlCameraUserSettings::SetStorageOverride(SettingsFile());
				const UHurlCameraUserSettings& S = UHurlCameraUserSettings::Get();
				Test.TestTrue(TEXT("Corrupt team-play camera (9) falls back to Broadcast"), S.GetCamera(false) == EHurlingCameraView::Broadcast);
				Test.TestTrue(TEXT("Corrupt Be a Pro camera (-4, not a camera) falls back to the Pro camera"), S.GetCamera(true) == EHurlingCameraView::BeAPro);
				Test.TestEqual(TEXT("Broadcast closeness 42 clamps to the widest (4)"), S.GetPreset(EHurlingCameraView::Broadcast), 4);
				Test.TestEqual(TEXT("End-to-End closeness -3 clamps to the closest (0)"), S.GetPreset(EHurlingCameraView::EndToEnd), 0);
				Test.TestEqual(TEXT("Pro Angled closeness 'abc' keeps the default (2)"), S.GetPreset(EHurlingCameraView::ProAngled), 2);
				Test.TestEqual(TEXT("Pro closeness 7 clamps to the widest (4)"), S.GetPreset(EHurlingCameraView::BeAPro), 4);
				Test.TestTrue(TEXT("The clamped values are what is stored"), S.TeamPlayCamera == static_cast<int32>(EHurlingCameraView::Broadcast)
					&& S.BroadcastCloseness == 4 && S.EndToEndCloseness == 0 && S.ProAngledCloseness == 2 && S.ProCloseness == 4);
			}
			// hurl.Camera.Closeness <camera> <0-4>: out-of-range values clamp; the choice is saved.
			PC.ConsoleCommand(TEXT("hurl.Camera.Closeness endtoend 9"));
			Test.TestEqual(TEXT("hurl.Camera.Closeness endtoend 9 clamps to 4"), PC.GetCameraCloseness(EHurlingCameraView::EndToEnd), 4);
			PC.ConsoleCommand(TEXT("hurl.Camera.Closeness broadcast -2"));
			Test.TestEqual(TEXT("hurl.Camera.Closeness broadcast -2 clamps to 0"), PC.GetCameraCloseness(EHurlingCameraView::Broadcast), 0);
			PC.ConsoleCommand(TEXT("hurl.Camera.Closeness pro 1"));
			Test.TestEqual(TEXT("hurl.Camera.Closeness pro 1"), PC.GetCameraCloseness(EHurlingCameraView::BeAPro), 1);
			UHurlCameraUserSettings::SetStorageOverride(SettingsFile());
			Test.TestTrue(TEXT("Console choices are saved"), UHurlCameraUserSettings::Get().GetPreset(EHurlingCameraView::EndToEnd) == 4
				&& UHurlCameraUserSettings::Get().GetPreset(EHurlingCameraView::Broadcast) == 0);
#endif
		}
	};

	/**
	 * Half-time in a short match (team play or Be a Pro): the human's hurler and a loose sliotar near the centre at the
	 * whistle (within 12 m, so the restart is no ball teleport). The ends swap; the camera under test must turn round in a
	 * single cut, and (with bCheckSticks) the stick must match every camera in both halves and on every frame after the
	 * restart.
	 */
	class FP8aCheckHalftime final : public FP8aRosterSequence
	{
	public:
		FP8aCheckHalftime(FAutomationTestBase& InTest, AHurlingPracticeController& InController, bool bInBeAPro,
			EHurlingCameraView InView, bool bInCheckSticks)
			: FP8aRosterSequence(InTest, InController, 90.0), bBeAPro(bInBeAPro), View(InView), bCheckSticks(bInCheckSticks)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
			if (!PC || !Mode || !CamMgr || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Half-time camera test timed out at step %d (half %d)."), Step, Mode ? Mode->GetMatchHalf() : 0));
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now, bBeAPro))
				{
					// A short match the test can take to half-time; the human keeps his hurler.
					Mode->StartSimMatch(P8aRosterSimHalfSec, FVector2D::ZeroVector);
					PC->SetSimulationSpectator(false);
					Step = 1;
				}
				break;
			case 1:
				if (Mode->GetMatchHalf() == 1 && !Mode->IsPlayStopped())
				{
					Hurler = Cast<AHurlingPlayer>(PC->GetPawn());
					if (!Test.TestNotNull(TEXT("The human controls a hurler"), Hurler.Get()))
					{
						return true;
					}
					FreezeAllBut(*Mode, Hurler.Get());
					Hurler->ResetAt(FTransform(FVector(Hurler->AttackEnd(), 0.0, 0.0).Rotation(), P8aRosterHurlerSpot));
					Ball.PlaceLoose(P8aRosterBallSpot);
					if (bCheckSticks)
					{
						for (const EHurlingCameraView Camera : Cameras())
						{
							P8aRosterCheckStick(Test, *PC, *Hurler, Camera, 1, TEXT("staged"));
						}
						if (!bBeAPro)
						{
							// A team-play switch to another hurler keeps End-to-End attacking up the screen.
							AHurlingPlayer* Other = Mode->GetMatchTeam(true)[P8aRosterTeamShirt].Get();
							PC->SelectHurler(*Other, false);
							P8aRosterCheckStick(Test, *PC, *Other, EHurlingCameraView::EndToEnd, 1, TEXT("after a switch"));
							PC->SelectHurler(*Hurler, false);
						}
					}
					PC->SetCameraView(View);
					CamMgr->ResetCameraRig();
					Step = 2;
				}
				break;
			case 2:
			{
				// Record every frame from here to two seconds after the second half's throw-in.
				if (Mode->GetMatchRestart() == HurlingMatch::ERestart::Halftime && WhistleBallDistCm < 0.0)
				{
					WhistleBallDistCm = FVector::Dist2D(Ball.GetActorLocation(), FVector::ZeroVector);
				}
				Frames.Add(P8aRosterReadFrame(*PC, *Hurler));
				Halves.Add(Mode->GetMatchHalf());
				if (Mode->GetMatchHalf() == 2 && !Mode->IsPlayStopped())
				{
					if (RestartAt < 0.0)
					{
						RestartAt = Now;
					}
					if (Now - RestartAt >= P8aRosterAfterRestartSec)
					{
						Judge(*PC);
						if (bCheckSticks)
						{
							for (const EHurlingCameraView Camera : Cameras())
							{
								P8aRosterCheckStick(Test, *PC, *Hurler, Camera, 2, TEXT("after the restart"));
							}
						}
						return true;
					}
				}
				break;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		TArray<EHurlingCameraView> Cameras() const
		{
			// PT P8b: the Pro camera in team play too (it follows the controlled hurler).
			return bBeAPro ? TArray<EHurlingCameraView>{EHurlingCameraView::BeAPro, EHurlingCameraView::Broadcast, EHurlingCameraView::EndToEnd, EHurlingCameraView::ProAngled}
				: TArray<EHurlingCameraView>{EHurlingCameraView::Broadcast, EHurlingCameraView::EndToEnd, EHurlingCameraView::BeAPro, EHurlingCameraView::ProAngled};
		}

		void Judge(AHurlingPracticeController& PC)
		{
			// The frame the ends swap (the second half's first frame), and everything after it.
			const int32 Restart = Halves.IndexOfByKey(2);
			if (!Test.TestTrue(TEXT("The second half started while recording"), Restart > 0))
			{
				return;
			}
			const double BeforeYaw = Frames[Restart - 1].CameraYawDeg;
			const double CutYaw = Frames[Restart].CameraYawDeg;
			const double SettledYaw = Frames.Last().CameraYawDeg;
			double WorstUncutTurn = 0.0;
			int32 Mismatched = 0, Judged = 0;
			for (int32 I = Restart + 1; I < Frames.Num(); ++I)
			{
				if (!Frames[I].bCut)
				{
					WorstUncutTurn = FMath::Max(WorstUncutTurn, FMath::Abs(FMath::FindDeltaAngleDegrees(Frames[I - 1].CameraYawDeg, Frames[I].CameraYawDeg)));
				}
			}
			for (int32 I = Restart; I < Frames.Num(); ++I)
			{
				// The stick reads the camera as the frame began, so the cut frame itself is not judged.
				if (!Frames[I].bCut)
				{
					++Judged;
					const FVector Forward = FRotator(0.0, Frames[I].CameraYawDeg, 0.0).Vector();
					Mismatched += P8aRosterAngleDeg(Frames[I].StickUp, Forward) > P8aRosterStickTolDeg(View) ? 1 : 0;
				}
			}
			const double AfterCutTurn = FMath::Abs(FMath::FindDeltaAngleDegrees(CutYaw, SettledYaw));
			UE_LOG(LogTemp, Display, TEXT("[PT8a] Half-time %s (%s): ball %.1f m from the centre at the whistle; yaw %.1f before the ends swap, %.1f on the first second-half frame (cut %d), %.1f %.1f s later; largest uncut frame-to-frame turn %.1f deg; stick off the lens on %d of %d second-half frames"),
				PC.GetCameraViewName(), bBeAPro ? TEXT("Be a Pro") : TEXT("team play"), WhistleBallDistCm / 100.0, BeforeYaw, CutYaw,
				Frames[Restart].bCut ? 1 : 0, SettledYaw, P8aRosterAfterRestartSec, WorstUncutTurn, Mismatched, Judged);
			Test.TestTrue(FString::Printf(TEXT("%s: the sliotar was within 12 m of the centre at the whistle (%.1f m)"), PC.GetCameraViewName(), WhistleBallDistCm / 100.0),
				WhistleBallDistCm >= 0.0 && WhistleBallDistCm <= P8aRosterCentreMaxCm);
			Test.TestTrue(FString::Printf(TEXT("%s: the change of ends is a hard cut"), PC.GetCameraViewName()), Frames[Restart].bCut);
			const double AfterCutMax = bBeAPro ? P8aRosterAfterCutProDeg : P8aRosterAfterCutEndToEndDeg;
			Test.TestTrue(FString::Printf(TEXT("%s: nothing left to swing after the cut (%.1f deg over %.1f s, <= %.0f)"), PC.GetCameraViewName(), AfterCutTurn,
				P8aRosterAfterRestartSec, AfterCutMax), AfterCutTurn <= AfterCutMax);
			Test.TestTrue(FString::Printf(TEXT("%s: no visible swing (largest uncut turn %.1f deg per frame, <= 8)"), PC.GetCameraViewName(), WorstUncutTurn),
				WorstUncutTurn <= 8.0);
			if (View == EHurlingCameraView::EndToEnd)
			{
				Test.TestTrue(FString::Printf(TEXT("End-to-End turns round with the ends (%.1f -> %.1f deg)"), BeforeYaw, CutYaw),
					FMath::Abs(FMath::FindDeltaAngleDegrees(BeforeYaw, CutYaw)) >= 150.0);
			}
			if (bCheckSticks)
			{
				Test.TestEqual(FString::Printf(TEXT("%s: the stick matches the camera on every second-half frame"), PC.GetCameraViewName()), Mismatched, 0);
			}
		}

		const bool bBeAPro;
		const EHurlingCameraView View;
		const bool bCheckSticks;
		TWeakObjectPtr<AHurlingPlayer> Hurler;
		TArray<FP8aStickFrame> Frames;
		TArray<int32> Halves;
		double RestartAt = -1.0;
		double WhistleBallDistCm = -1.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8aRosterTest, "HurlingGame.PT.Camera.Roster",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FHurlP8aRosterTest::RunTest(const FString&)
{
	if (AHurlingPracticeController* PC = HurlP8aRoster::P8aRosterPrepare(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlP8aRoster::FP8aCheckRoster(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8aStickMappingTest, "HurlingGame.PT.Camera.StickMapping",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FHurlP8aStickMappingTest::RunTest(const FString&)
{
	if (AHurlingPracticeController* PC = HurlP8aRoster::P8aRosterPrepare(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlP8aRoster::FP8aCheckHalftime(*this, *PC, false, EHurlingCameraView::EndToEnd, true));
		ADD_LATENT_AUTOMATION_COMMAND(HurlP8aRoster::FP8aCheckHalftime(*this, *PC, true, EHurlingCameraView::BeAPro, true));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8aHalftimeHardCutTest, "HurlingGame.PT.Camera.HalftimeHardCut",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FHurlP8aHalftimeHardCutTest::RunTest(const FString&)
{
	if (AHurlingPracticeController* PC = HurlP8aRoster::P8aRosterPrepare(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlP8aRoster::FP8aCheckHalftime(*this, *PC, false, EHurlingCameraView::EndToEnd, false));
		ADD_LATENT_AUTOMATION_COMMAND(HurlP8aRoster::FP8aCheckHalftime(*this, *PC, true, EHurlingCameraView::BeAPro, false));
		return true;
	}
	return false;
}

#endif
