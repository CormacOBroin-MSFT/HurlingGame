#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlAITuning.h"
#include "HurlCameraTuning.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"

// Playtest Fixes Plan, Phase 7: Be a Pro. The human plays one fixed hurler, calls for the sliotar with A off the ball,
// follows an off-ball positioning indicator and earns a match rating; AI teammates keep their roles.
//
// Built with HURL_PT7_LEGACY_RED 1 these tests compile against ad2a5e7 (before Be a Pro). They enter the mode the same way
// (the hurl.BeAPro console command, which ad2a5e7 does not have) and drive the same controller input, so they record how the
// pre-Phase 7 game behaves: the human is switched off his hurler, A off the ball does nothing, nearest-player chasing.
// Checks that need an API ad2a5e7 lacks (indicator, rating, camera weights) report it as a failure.
#ifndef HURL_PT7_LEGACY_RED
#define HURL_PT7_LEGACY_RED 0
#endif

#if !HURL_PT7_LEGACY_RED
#include "HurlBeAProTuning.h"
#endif

namespace HurlProPT
{
	/** The hurler the tests play: #11, centre-forward (the Be a Pro default). */
	constexpr int32 ProTestShirt = 11;
	constexpr double ProTestLiveAfterSec = .25;
	constexpr double ProTestSettleSec = .30;
	/** Phase 7 spec values, also used by the legacy build, which has no UHurlBeAProTuning. */
	constexpr double ProTestAITakerDelaySec = 1.2;
	constexpr double ProTestCallWindowSec = 1.5;
	/** An AI set piece is released within its delay plus the strike's wind-up and one restart tick (s). */
	constexpr double ProTestSetPieceSlackSec = 1.0;
	/** The carrier holds the sliotar this long before the call: past Phase 2's control, decision and minimum carry (s). */
	constexpr double ProTestHoldBeforeCallSec = 2.4;
	/** No pass lands on the frame of the press: the carrier's think interval and pass wind-up still run (s). */
	constexpr double ProTestMinResponseSec = .10;
	/** The pro stands this far directly behind the carrier (outside his vision cone and his scans; cm). */
	constexpr double ProTestBehindCm = 1400.0;
	/** Hurlers cleared out of the call tests stand frozen at the far end, beyond any pass (cm). */
	constexpr double ProTestFarEndX = 6600.0;
	/** Camera checks: Phase 7 follow-cam band (cm) and the planar weights (pro 1.5 : ball 1.0). */
	constexpr double ProTestCamMinHeightCm = 400.0;
	constexpr double ProTestCamMaxHeightCm = 600.0;
	constexpr double ProTestCamMinDistanceCm = 700.0;
	constexpr double ProTestCamMaxDistanceCm = 1000.0;
	constexpr double ProTestPlayerWeight = 1.5;
	constexpr double ProTestBallWeight = 1.0;
	constexpr double ProTestCamRunSec = 2.6;
	constexpr double ProTestCamSampleAfterSec = 1.0;
	/** Indicator target vs the role spot (the ball rolls a little between the tick and the check; cm). */
	constexpr double ProTestIndicatorTolCm = 120.0;
	/** Discipline: the gap a chasing defender must close, and the most the far full-forward may close (cm). */
	constexpr double ProTestChaseGainCm = 300.0;
	constexpr double ProTestFarForwardMaxGainCm = 100.0;
	constexpr double ProTestDisciplineWatchSec = 1.4;
	/** Stick latch: a 90-degree follow-cam orbit in 0.6 s (150 deg/s) with the stick held up. */
	constexpr double ProTestSwingDeg = 90.0;
	constexpr double ProTestSwingSec = 0.6;
	constexpr double ProTestRunUpSec = 0.8;
	constexpr double ProTestRunMinSpeedCmS = 150.0;
	/** Most the run may bend through the swing, and the tolerance once it has re-latched (deg). */
	constexpr double ProTestLatchMaxBendDeg = 15.0;
	constexpr double ProTestRelatchTolDeg = 20.0;
	/** The camera holds still this long before the held stick must have followed it (s). */
	constexpr double ProTestSettledFollowSec = 1.4;
	/** Call until decision: A is pressed this long before the carrier gathers the sliotar (s), and a heard call is live
	 *  for at most the Phase 7 follow-up cap (s). */
	constexpr double ProTestCallBeforeCatchSec = 0.3;
	constexpr double ProTestCallHeardMaxSec = 4.0;

#if HURL_PT7_LEGACY_RED
	// ad2a5e7 has three views; the follow cam would be a fourth, which it never selects.
	const EHurlingCameraView ProTestFollowView = static_cast<EHurlingCameraView>(3);
#else
	const EHurlingCameraView ProTestFollowView = EHurlingCameraView::BeAPro;
#endif

	void ProTestInput(APlayerController& Controller, const FKey& Key, EInputEvent Event, float Value = 1.f)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Released ? 0.f : Value, false, FPlatformTime::Cycles64()));
	}

	FVector ProTestGround(double X, double Y)
	{
		return FVector(X, Y, HurlingPractice::CapsuleHalfHeight + 2.0);
	}

	AHurlingPracticeController* ProTestPrepareWorld(FAutomationTestBase& Test)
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
		Test.AddError(TEXT("Run the Be a Pro tests in the game's standalone client."));
		return nullptr;
	}

	class FProTestSequence : public IAutomationLatentCommand
	{
	protected:
		FProTestSequence(FAutomationTestBase& InTest, AHurlingPracticeController& InController, double Budget)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + Budget)
		{
		}

		~FProTestSequence() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			if (!PC)
			{
				return;
			}
			for (const FKey& Key : {EKeys::Gamepad_FaceButton_Bottom, EKeys::Gamepad_LeftShoulder, EKeys::Gamepad_LeftThumbstick,
				EKeys::Gamepad_DPad_Right})
			{
				ProTestInput(*PC, Key, IE_Released);
			}
			for (const FKey& Axis : {EKeys::Gamepad_LeftX, EKeys::Gamepad_LeftY})
			{
				ProTestInput(*PC, Axis, IE_Axis, 0.f);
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
			if (auto* Replay = PC->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
			{
				Replay->SkipReplay();
				Replay->SetAllowInAutomation(false);
			}
			// Back to team play on its default camera (PT P8a: Broadcast), so the tests after these start from the usual match.
			PC->ConsoleCommand(TEXT("hurl.BeAPro off"));
			PC->SetCameraView(EHurlingCameraView::Broadcast);
			if (auto* Mode = PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
			{
				Mode->ResetDrill(*PC, false);
			}
		}

		AHurlingPracticeMode* GetMode() const
		{
			const AHurlingPracticeController* PC = Controller.Get();
			return PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		}

		bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }

		/** Enters Be a Pro on #11 through its console command and returns true once the match is live with the human on him. */
		bool EnterLive(AHurlingPracticeController& PC, AHurlingPracticeMode& Mode, double Now)
		{
			if (!bResetIssued)
			{
				PC.ConsoleCommand(FString::Printf(TEXT("hurl.BeAPro %d"), ProTestShirt));
				Mode.ResetDrill(PC, false);
				bResetIssued = true;
				ResetAt = Now;
				return false;
			}
			if (Mode.IsPlayStopped() || Now - ResetAt < ProTestLiveAfterSec)
			{
				return false;
			}
			bResetIssued = false;
#if HURL_PT7_LEGACY_RED
			// ad2a5e7 starts team play on #8: hand the human #11 so the same scenario runs.
			PC.SelectHurler(*Mode.GetMatchTeam(true)[ProTestShirt - 1], false);
#endif
			return true;
		}

		AHurlingPlayer* GetPro(const AHurlingPracticeMode& Mode) const
		{
			return Mode.GetMatchTeam(true)[ProTestShirt - 1].Get();
		}

		/** Puts a hurler at Spot and holds him there (no movement until the test ends). */
		void Freeze(AHurlingPlayer& Player, const FVector& Spot, const FRotator& Facing)
		{
			Player.ResetAt(FTransform(Facing, Spot));
			Player.GetCharacterMovement()->StopMovementImmediately();
			Player.GetCharacterMovement()->SetComponentTickEnabled(false);
			FrozenPlayers.AddUnique(&Player);
		}

		/** Everyone except Keep stands frozen along the far end of the pitch (Attack's end), clear of any pass. */
		void FreezeAllBut(AHurlingPracticeMode& Mode, const TArray<const AHurlingPlayer*>& Keep, double Attack)
		{
			int32 Slot = 0;
			for (const bool bHome : {true, false})
			{
				for (AHurlingPlayer* Player : Mode.GetMatchTeam(bHome))
				{
					if (IsValid(Player) && !Keep.Contains(Player))
					{
						const double Y = -3900.0 + 270.0 * (Slot % 30);
						const double X = Attack * (ProTestFarEndX + 160.0 * (Slot / 30));
						++Slot;
						Freeze(*Player, ProTestGround(X, Y), FRotator::ZeroRotator);
					}
				}
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		bool bResetIssued = false;
		double ResetAt = 0.0;
		int32 Step = 0;
		double At = 0.0;
		TArray<TWeakObjectPtr<AHurlingPlayer>> FrozenPlayers;
	};

	/**
	 * The human stays on his hurler all match: LB tap and L3 do not switch, a teammate winning the sliotar does not take
	 * him off it, and restarts keep him on the pro while the AI plays the set piece (a sideline cut and a puck-out).
	 */
	class FCheckProFixedPlayer final : public FProTestSequence
	{
	public:
		FCheckProFixedPlayer(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 120.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			if (!PC || !Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Be a Pro fixed-player test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Pro = GetPro(*Mode);
			const auto& Home = Mode->GetMatchTeam(true);
			const double Attack = Home[0]->AttackEnd();
			if (Step >= 1 && PC->GetPawn() != Pro)
			{
				++StepsOffPro;
			}
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now))
				{
					Test.TestTrue(FString::Printf(TEXT("Entering Be a Pro (hurl.BeAPro %d) puts the human on #%d"), ProTestShirt, ProTestShirt),
						PC->GetPawn() == Pro);
					PC->SelectHurler(*Pro, false);
					StepsOffPro = 0;
					// LB tapped (switch in team play) and L3 (the switch button) together.
					ProTestInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
					ProTestInput(*PC, EKeys::Gamepad_LeftThumbstick, IE_Pressed);
					At = Now;
					Step = 1;
				}
				break;
			case 1:
				ProTestInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
				ProTestInput(*PC, EKeys::Gamepad_LeftThumbstick, IE_Released);
				At = Now;
				Step = 2;
				break;
			case 2:
				if (Now - At >= ProTestSettleSec)
				{
					Test.TestEqual(TEXT("LB tap and the switch button leave the human on his hurler (frames off him)"), StepsOffPro, 0);
					// A teammate wins the sliotar: team play hands the human the new carrier.
					AHurlingPlayer* Mate = Home[7];
					Ball.GiveTo(*Mate);
					Mode->OnCollection(*Mate);
					StepsOffPro = 0;
					At = Now;
					Step = 3;
				}
				break;
			case 3:
				if (Now - At >= ProTestSettleSec)
				{
					Test.TestEqual(TEXT("A teammate winning the sliotar does not take the human off his hurler (frames off him)"), StepsOffPro, 0);
					// Sideline cut in the home half, next to midfielder #8: he is the natural taker, not the pro.
					AHurlingPlayer* Taker = Home[7];
					const FVector Inside(-1500.0 * Attack, HurlingPractice::Touchline - 120.0, HurlingPractice::BallRadius);
					Taker->ResetAt(FTransform(FRotator::ZeroRotator, ProTestGround(Inside.X, Inside.Y - 180.0)));
					Ball.PlaceLoose(Inside);
					Mode->ObserveMatchBall(Inside, Inside + FVector(0.0, 400.0, 0.0));
					StepsOffPro = 0;
					ReadyAt = -1.0;
					RestartKind = TEXT("sideline cut");
					At = Now;
					Step = 4;
				}
				break;
			case 4:
			case 5:
				if (TrackSetPiece(*PC, *Mode, *Pro, Now))
				{
					if (Step == 5)
					{
						return true;
					}
					// A wide at the home end (away shooting): the home keeper's puck-out.
					const double AwayEnd = -Attack;
					const double WideY = HurlingPractice::GoalHalfWidth + 900.0;
					const FVector Before(AwayEnd * (HurlingPractice::GoalLine - 150.0), WideY, 120.0);
					const FVector After(AwayEnd * (HurlingPractice::GoalLine + 150.0), WideY, 120.0);
					Ball.PlaceLoose(Before);
					Mode->ObserveMatchBall(Before, After);
					StepsOffPro = 0;
					ReadyAt = -1.0;
					RestartKind = TEXT("puck-out");
					At = Now;
					Step = 5;
				}
				break;
			default:
				return true;
			}
			return false;
		}

	private:
		/** True once the restart has been played (or given up on). */
		bool TrackSetPiece(AHurlingPracticeController& PC, AHurlingPracticeMode& Mode, AHurlingPlayer& Pro, double Now)
		{
			const bool bReady = Mode.GetReadySetPiece() != HurlingMatch::ERestart::None;
			if (ReadyAt < 0.0)
			{
				if (bReady)
				{
					ReadyAt = Now;
					const AHurlingPlayer* Taker = Mode.GetSliotar()->GetCarrier();
					Test.TestTrue(FString::Printf(TEXT("The %s goes to an AI taker (#%d), not the pro"), RestartKind,
						Taker ? Taker->GetShirtNumber() : -1), Taker && Taker != &Pro);
				}
				else if (Now - At > 4.0)
				{
					Test.AddError(FString::Printf(TEXT("The %s was never set up."), RestartKind));
					return true;
				}
				return false;
			}
			const double Waited = Now - ReadyAt;
			if (!bReady || Waited > ProTestAITakerDelaySec + ProTestSetPieceSlackSec)
			{
				UE_LOG(LogTemp, Display, TEXT("[PT7] %s: AI taker played it after %.2f s (ready=%d), frames off the pro %d"),
					RestartKind, Waited, bReady ? 1 : 0, StepsOffPro);
				Test.TestTrue(FString::Printf(TEXT("The AI plays the %s within %.1f s + %.1f s (%.2f s)"), RestartKind,
					ProTestAITakerDelaySec, ProTestSetPieceSlackSec, Waited), !bReady);
				Test.TestEqual(FString::Printf(TEXT("Through the %s the human stays on his hurler (frames off him)"), RestartKind),
					StepsOffPro, 0);
				return true;
			}
			return false;
		}

		int32 StepsOffPro = 0;
		double ReadyAt = -1.0;
		const TCHAR* RestartKind = TEXT("");
	};

	/**
	 * A off the ball calls for the sliotar. An AI carrier who has the pro directly behind him (outside his vision cone and
	 * never scanned) does not pass to him uncalled; called, he hears it and passes after his normal think and wind-up.
	 * Into a lane a rival covers, the call is not answered.
	 */
	class FCheckProCallForPass final : public FProTestSequence
	{
	public:
		FCheckProCallForPass(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 150.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			if (!PC || !Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Call-for-pass test timed out at step %d (trial %d)."), Step, Trial));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Pro = GetPro(*Mode);
			AHurlingPlayer* Carrier = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Rival = Mode->GetMatchTeam(false)[5];
			const double Attack = Carrier->AttackEnd();
			const bool bBlockedTrial = Trial == 1;
			if (Step >= 2)
			{
				if (Ball.GetState() == ESliotarState::Pass && Ball.GetLauncher() == Carrier && PassAt < 0.0)
				{
					PassAt = Now;
					PassReceiver = Ball.GetReceiver();
				}
				if (PassAt < 0.0)
				{
					KeepBehind(*Pro, *Carrier, bBlockedTrial ? Rival : nullptr, Attack);
				}
			}
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now))
				{
					Step = 1;
				}
				break;
			case 1:
			{
				TArray<const AHurlingPlayer*> Keep = {Pro, Carrier};
				if (bBlockedTrial)
				{
					Keep.Add(Rival);
				}
				FreezeAllBut(*Mode, Keep, Attack);
				const FVector Start = ProTestGround(-2600.0 * Attack, 0.0);
				Carrier->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), Start));
				Ball.GiveTo(*Carrier);
				const UHurlAITuning& AI = UHurlAITuning::GetDefault();
				Carrier->BeginAIReception(EHurlReceptionKind::CleanCatch, Now, false, false, 0.f,
					AI.GetPreset(HurlingMatch::EDifficulty::Club), AI);
				Carrier->ClearAIScanMemory();
				KeepBehind(*Pro, *Carrier, bBlockedTrial ? Rival : nullptr, Attack);
				PassAt = -1.0;
				PassReceiver = nullptr;
				At = Now;
				Step = 2;
				break;
			}
			case 2:
				// Uncalled, the carrier never picks out the pro behind him.
				if (Ball.GetCarrier() != Carrier && PassAt < 0.0)
				{
					Test.AddError(FString::Printf(TEXT("Trial %d: the carrier lost the sliotar before the call."), Trial));
					return true;
				}
				if (Now - At >= ProTestHoldBeforeCallSec)
				{
					if (!bBlockedTrial)
					{
						Test.TestTrue(TEXT("Uncalled, the AI carrier does not pass to the pro directly behind him"),
							PassAt < 0.0 || PassReceiver != Pro);
					}
					if (PassAt >= 0.0)
					{
						Test.AddError(FString::Printf(TEXT("Trial %d: the carrier passed before the call."), Trial));
						return true;
					}
#if !HURL_PT7_LEGACY_RED
					const auto* Audio = PC->GetWorld()->GetSubsystem<UHurlingAudioSubsystem>();
					ShoutsBefore = Audio ? Audio->GetCallForPassPlayCount() : 0;
#endif
					ProTestInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
					PressAt = Now;
					Step = 3;
				}
				break;
			case 3:
				ProTestInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
				Step = 4;
				break;
			case 4:
			{
				const bool bPassedToPro = PassAt >= 0.0 && PassReceiver == Pro;
				const bool bWindowOver = Now - PressAt > ProTestCallWindowSec + ProTestSetPieceSlackSec;
				// After a pass, give the match a tick or two to register the answer before checking it.
				if (!bWindowOver && (PassAt < 0.0 || Now - PassAt < ProTestSettleSec))
				{
					break;
				}
				CheckCallOutcome(*PC, *Mode, *Pro, *Carrier, bPassedToPro, Now);
				if (Trial == 0)
				{
					Trial = 1;
					Step = 0;
					break;
				}
				return true;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		/** The pro directly behind the carrier; in the blocked trial a rival stands on the lane between them. */
		static void KeepBehind(AHurlingPlayer& Pro, const AHurlingPlayer& Carrier, AHurlingPlayer* Rival, double Attack)
		{
			const FVector From = Carrier.GetActorLocation();
			const FVector Behind = From - FVector(Attack * ProTestBehindCm, 0.0, 0.0);
			Pro.ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), ProTestGround(Behind.X, Behind.Y)));
			if (Rival)
			{
				const FVector Lane = FMath::Lerp(From, Behind, .5);
				Rival->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), ProTestGround(Lane.X, Lane.Y)));
			}
		}

		void CheckCallOutcome(AHurlingPracticeController& PC, const AHurlingPracticeMode& Mode, const AHurlingPlayer& Pro,
			const AHurlingPlayer& Carrier, bool bPassedToPro, double Now)
		{
			const double Response = bPassedToPro ? PassAt - PressAt : -1.0;
			UE_LOG(LogTemp, Display, TEXT("[PT7] CallForPass trial %d: passed to pro %d, response %.3f s"), Trial, bPassedToPro ? 1 : 0, Response);
			if (Trial == 0)
			{
				Test.TestTrue(FString::Printf(TEXT("Called with A off the ball, the AI carrier passes to the pro (response %.2f s)"), Response),
					bPassedToPro);
				Test.TestTrue(FString::Printf(TEXT("The answer goes through the carrier's think and wind-up: %.2f s, between %.2f s and the %.1f s call window"),
					Response, ProTestMinResponseSec, ProTestCallWindowSec),
					bPassedToPro && Response >= ProTestMinResponseSec && Response <= ProTestCallWindowSec + .05);
			}
			else
			{
				Test.TestFalse(TEXT("A call into a lane a rival covers is not answered"), bPassedToPro);
			}
#if HURL_PT7_LEGACY_RED
			Test.AddError(TEXT("ad2a5e7 has no call for a pass (no call state, no shout)."));
#else
			const auto& Call = Mode.GetProCall();
			const auto* Audio = PC.GetWorld()->GetSubsystem<UHurlingAudioSubsystem>();
			Test.TestEqual(TEXT("The call is shouted once (audio acknowledgement)"),
				Audio ? Audio->GetCallForPassPlayCount() - ShoutsBefore : 0, 1);
			Test.TestTrue(FString::Printf(TEXT("The carrier hears the call at once and looks round (HUD acknowledgement; heard after %.2f s)"),
				Call.HeardAt - Call.PressedAt),
				Call.Listener.Get() == &Carrier && Call.HeardAt >= Call.PressedAt && Call.HeardAt - Call.PressedAt <= ProTestSettleSec);
			if (Trial == 0)
			{
				Test.TestTrue(FString::Printf(TEXT("The answered call is logged with its response time (%.2f s)"), Mode.GetProStats().LastCallResponseSec),
					Call.bAnswered && FMath::IsNearlyEqual(Mode.GetProStats().LastCallResponseSec, static_cast<float>(Response), .05f)
					&& Mode.GetProStats().CallsAnswered == 1);
			}
			else
			{
				Test.TestFalse(TEXT("The blocked call is not counted as answered"), Call.bAnswered);
			}
#endif
		}

		int32 Trial = 0;
		double PressAt = 0.0;
		double PassAt = -1.0;
		const AHurlingPlayer* PassReceiver = nullptr;
		int32 ShoutsBefore = 0;
	};

	/**
	 * The off-ball positioning indicator: out of position it shows the role spot the AI shape gives his shirt, it clears
	 * once he is there, and it stays off while he is in the play.
	 */
	class FCheckProIndicator final : public FProTestSequence
	{
	public:
		FCheckProIndicator(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 90.0)
		{
		}

		bool Update() override
		{
#if HURL_PT7_LEGACY_RED
			Test.AddError(TEXT("ad2a5e7 has no off-ball positioning indicator."));
			return true;
#else
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			if (!PC || !Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Positioning indicator test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Pro = GetPro(*Mode);
			const double Attack = Pro->AttackEnd();
			const FVector LooseAt(-3000.0 * Attack, 1500.0, HurlingPractice::BallRadius);
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now))
				{
					// Nobody can reach the sliotar: the shape (and the role spot) holds still while the pro moves.
					FreezeAllBut(*Mode, {Pro}, Attack);
					Ball.PlaceLoose(LooseAt);
					// Deep in his own half, 40+ m from where a centre-forward should be and far from the ball.
					Pro->ResetAt(FTransform(FRotator::ZeroRotator, ProTestGround(-5200.0 * Attack, -2600.0)));
					At = Now;
					Step = 1;
				}
				break;
			case 1:
				if (Now - At >= ProTestSettleSec)
				{
					const auto& Ind = Mode->GetProIndicator();
					const FVector Spot = Mode->GetRoleSpot(true, ProTestShirt - 1);
					UE_LOG(LogTemp, Display, TEXT("[PT7] Indicator: visible %d, target (%.0f, %.0f), role spot (%.0f, %.0f), %.1f m away"),
						Ind.bVisible ? 1 : 0, Ind.Target.X, Ind.Target.Y, Spot.X, Spot.Y, Ind.DistanceCm / 100.0);
					Test.TestTrue(FString::Printf(TEXT("Out of position (%.1f m from his role spot) the indicator shows"), Ind.DistanceCm / 100.0),
						Ind.bValid && Ind.bVisible);
					Test.TestTrue(FString::Printf(TEXT("The indicator points at the role spot of his shirt (%.0f cm off)"), FVector::Dist2D(Ind.Target, Spot)),
						FVector::Dist2D(Ind.Target, Spot) <= ProTestIndicatorTolCm);
					Test.TestTrue(TEXT("The indicator's distance is the pro's distance to it"),
						FMath::IsNearlyEqual(Ind.DistanceCm, FVector::Dist2D(Pro->GetActorLocation(), Ind.Target), 30.0));
					// He goes there.
					Pro->ResetAt(FTransform(FRotator::ZeroRotator, ProTestGround(Ind.Target.X, Ind.Target.Y)));
					OffBallBefore = Mode->GetProStats().OffBallSec;
					InPositionBefore = Mode->GetProStats().InPositionSec;
					At = Now;
					Step = 2;
				}
				break;
			case 2:
				if (Now - At >= ProTestSettleSec)
				{
					const auto& Ind = Mode->GetProIndicator();
					Test.TestFalse(FString::Printf(TEXT("On his role spot (%.1f m) the indicator clears"), Ind.DistanceCm / 100.0), Ind.bVisible);
					const FHurlProStats& Stats = Mode->GetProStats();
					Test.TestTrue(TEXT("Time on his role spot counts as in position for the rating"),
						Stats.InPositionSec - InPositionBefore >= (Stats.OffBallSec - OffBallBefore) * .9f && Stats.OffBallSec > OffBallBefore);
					// Out of position again, but in the play: right by the sliotar.
					Pro->ResetAt(FTransform(FRotator::ZeroRotator, ProTestGround(LooseAt.X + 300.0, LooseAt.Y - 300.0)));
					At = Now;
					Step = 3;
				}
				break;
			case 3:
				if (Now - At >= ProTestSettleSec)
				{
					const auto& Ind = Mode->GetProIndicator();
					Test.TestTrue(FString::Printf(TEXT("Far from his role spot (%.1f m) but in the play, no indicator"), Ind.DistanceCm / 100.0),
						!Ind.bVisible && Ind.DistanceCm >= UHurlBeAProTuning::GetDefault().IndicatorShowDistanceCm);
					return true;
				}
				break;
			default:
				return true;
			}
			return false;
#endif
		}

	private:
		float OffBallBefore = 0.f;
		float InPositionBefore = 0.f;
	};

	/**
	 * AI teammates keep their roles: a loose sliotar deep in the home half is chased by a defender whose role covers it,
	 * not by the full-forward who happens to be standing next to it.
	 */
	class FCheckProDiscipline final : public FProTestSequence
	{
	public:
		FCheckProDiscipline(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 90.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			if (!PC || !Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Discipline test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const auto& Home = Mode->GetMatchTeam(true);
			AHurlingPlayer* FullForward = Home[13];
			const double Attack = Home[0]->AttackEnd();
			const FVector LooseAt(-4600.0 * Attack, 600.0, HurlingPractice::BallRadius);
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now))
				{
					// The rivals stand off; the home side is where the throw-in left it.
					for (AHurlingPlayer* Rival : Mode->GetMatchTeam(false))
					{
						Freeze(*Rival, ProTestGround(Attack * ProTestFarEndX, -3900.0 + 520.0 * Rival->GetShirtNumber()), FRotator::ZeroRotator);
					}
					FullForward->ResetAt(FTransform(FRotator::ZeroRotator, ProTestGround(LooseAt.X + 300.0 * Attack, LooseAt.Y + 300.0)));
					Ball.PlaceLoose(LooseAt);
					for (int32 Index = 1; Index <= 6; ++Index)
					{
						DefenderGapAtStart[Index] = FVector::Dist2D(Home[Index]->GetActorLocation(), LooseAt);
					}
					ForwardGapAtStart = FVector::Dist2D(FullForward->GetActorLocation(), LooseAt);
					At = Now;
					Step = 1;
				}
				break;
			case 1:
				if (Ball.GetCarrier() == FullForward)
				{
					bForwardCollected = true;
				}
				if (Now - At >= ProTestDisciplineWatchSec || bForwardCollected)
				{
					const double ForwardGap = FVector::Dist2D(FullForward->GetActorLocation(), Ball.GetActorLocation());
					double BestGain = 0.0;
					int32 BestShirt = 0;
					for (int32 Index = 1; Index <= 6; ++Index)
					{
						const double Gain = DefenderGapAtStart[Index] - FVector::Dist2D(Home[Index]->GetActorLocation(), Ball.GetActorLocation());
						const bool bCollected = Ball.GetCarrier() == Home[Index];
						if (Gain > BestGain || bCollected)
						{
							BestGain = bCollected ? DefenderGapAtStart[Index] : Gain;
							BestShirt = Home[Index]->GetShirtNumber();
						}
					}
					UE_LOG(LogTemp, Display, TEXT("[PT7] Discipline: #14 gap %.0f -> %.0f cm (collected %d); best defender #%d closed %.0f cm"),
						ForwardGapAtStart, ForwardGap, bForwardCollected ? 1 : 0, BestShirt, BestGain);
					Test.TestTrue(FString::Printf(TEXT("The full-forward next to a loose ball deep in his own half keeps his role (gap %.1f -> %.1f m)"),
						ForwardGapAtStart / 100.0, ForwardGap / 100.0),
						!bForwardCollected && ForwardGapAtStart - ForwardGap <= ProTestFarForwardMaxGainCm);
					Test.TestTrue(FString::Printf(TEXT("A defender whose role covers it goes for it (#%d closed %.1f m)"), BestShirt, BestGain / 100.0),
						BestGain >= ProTestChaseGainCm);
					return true;
				}
				break;
			default:
				return true;
			}
			return false;
		}

	private:
		double DefenderGapAtStart[7] = {};
		double ForwardGapAtStart = 0.0;
		bool bForwardCollected = false;
	};

	/**
	 * The match rating responds to involvement: the model rewards touches, passing, scores, tackles and positioning and
	 * marks down fouls, giveaways and a passenger's match; live, a touch and a completed pass raise the pro's rating.
	 */
	class FCheckProRating final : public FProTestSequence
	{
	public:
		FCheckProRating(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 90.0)
		{
		}

		bool Update() override
		{
#if HURL_PT7_LEGACY_RED
			Test.AddError(TEXT("ad2a5e7 has no Be a Pro match rating."));
			return true;
#else
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			if (!PC || !Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Rating test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Pro = GetPro(*Mode);
			AHurlingPlayer* Mate = Mode->GetMatchTeam(true)[9];
			const double Attack = Pro->AttackEnd();
			switch (Step)
			{
			case 0:
				CheckModel();
				Step = 1;
				break;
			case 1:
				if (EnterLive(*PC, *Mode, Now))
				{
					// The rest stand off behind him: his only pass is to the teammate 14 m ahead.
					FreezeAllBut(*Mode, {Pro, Mate}, -Attack);
					Pro->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), ProTestGround(-1000.0 * Attack, 0.0)));
					Mate->ResetAt(FTransform(FVector(-Attack, 0.0, 0.0).Rotation(), ProTestGround(400.0 * Attack, 0.0)));
					At = Now;
					Step = 2;
				}
				break;
			case 2:
				if (Now - At >= ProTestSettleSec)
				{
					RatingBefore = Mode->GetProRating();
					StatsBefore = Mode->GetProStats();
					Ball.GiveTo(*Pro);
					Mode->OnCollection(*Pro);
					At = Now;
					Step = 3;
				}
				break;
			case 3:
				if (Now - At >= ProTestSettleSec)
				{
					// A on the ball: a pass to the teammate 14 m in front of him.
					ProTestInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
					Step = 4;
				}
				break;
			case 4:
				ProTestInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
				At = Now;
				Step = 5;
				break;
			case 5:
				if (Ball.GetCarrier() == Mate || Now - At > 4.0)
				{
					At = Now;
					Step = 6;
				}
				break;
			case 6:
				if (Now - At >= ProTestSettleSec)
				{
					const FHurlProStats& Stats = Mode->GetProStats();
					const float RatingAfter = Mode->GetProRating();
					UE_LOG(LogTemp, Display, TEXT("[PT7] Rating live: %.2f -> %.2f (touches %d -> %d, passes completed %d -> %d)"),
						RatingBefore, RatingAfter, StatsBefore.Touches, Stats.Touches, StatsBefore.PassesCompleted, Stats.PassesCompleted);
					Test.TestTrue(FString::Printf(TEXT("The pro's touch is counted (%d -> %d)"), StatsBefore.Touches, Stats.Touches),
						Stats.Touches == StatsBefore.Touches + 1);
					Test.TestTrue(FString::Printf(TEXT("His completed pass is counted (%d -> %d)"), StatsBefore.PassesCompleted, Stats.PassesCompleted),
						Stats.PassesAttempted == StatsBefore.PassesAttempted + 1 && Stats.PassesCompleted == StatsBefore.PassesCompleted + 1);
					const UHurlBeAProTuning& Tuning = UHurlBeAProTuning::GetDefault();
					const float Expected = Tuning.TouchWeight + Tuning.PassCompletedWeight;
					Test.TestTrue(FString::Printf(TEXT("Live, the touch and completed pass raise his rating (%.2f -> %.2f, +%.2f expected)"),
						RatingBefore, RatingAfter, Expected),
						RatingAfter - RatingBefore >= Expected * .75f);
					return true;
				}
				break;
			default:
				return true;
			}
			return false;
#endif
		}

	private:
#if !HURL_PT7_LEGACY_RED
		void CheckModel()
		{
			const UHurlBeAProTuning& T = UHurlBeAProTuning::GetDefault();
			const FHurlProStats Fresh;
			Test.TestTrue(TEXT("Before any play the rating is the base"), FMath::IsNearlyEqual(T.ComputeRating(Fresh), T.RatingBase, .001f));

			// Ten minutes of a busy, well-placed forward.
			FHurlProStats Busy;
			Busy.PlayedSec = 600.f;
			Busy.OffBallSec = 540.f;
			Busy.InPositionSec = 430.f;
			Busy.Touches = 12;
			Busy.PassesAttempted = 8;
			Busy.PassesCompleted = 7;
			Busy.PassesLost = 1;
			Busy.Shots = 3;
			Busy.Points = 2;
			Busy.TacklesAttempted = 3;
			Busy.TacklesWon = 2;
			Busy.CallsMade = 4;
			Busy.CallsAnswered = 2;
			// Ten minutes as a passenger: no actions, mostly out of position.
			FHurlProStats Passenger;
			Passenger.PlayedSec = 600.f;
			Passenger.OffBallSec = 600.f;
			Passenger.InPositionSec = 150.f;
			const FHurlProRatingBreakdown BusyR = T.ComputeRatingBreakdown(Busy);
			const FHurlProRatingBreakdown PassengerR = T.ComputeRatingBreakdown(Passenger);
			UE_LOG(LogTemp, Display, TEXT("[PT7] Rating model: busy %.2f (touch %.2f pass %.2f score %.2f def %.2f pos %.2f inv %.2f), passenger %.2f (pos %.2f inv %.2f)"),
				BusyR.Rating, BusyR.Touches, BusyR.Passing, BusyR.Scoring, BusyR.Defending, BusyR.Positioning, BusyR.Involvement,
				PassengerR.Rating, PassengerR.Positioning, PassengerR.Involvement);
			Test.TestTrue(FString::Printf(TEXT("An involved, well-placed match rates well above the base (%.2f)"), BusyR.Rating),
				BusyR.Rating >= T.RatingBase + 1.f);
			Test.TestTrue(FString::Printf(TEXT("A passenger's match rates below the base (%.2f)"), PassengerR.Rating),
				PassengerR.Rating <= T.RatingBase - .5f && PassengerR.Positioning < 0.f && PassengerR.Involvement < 0.f);

			FHurlProStats Dirty = Busy;
			Dirty.FoulsConceded = 2;
			Dirty.Dispossessed = 2;
			Test.TestTrue(TEXT("Fouls and giveaways mark the rating down"), T.ComputeRating(Dirty) < BusyR.Rating - .5f);

			FHurlProStats Scorer = Busy;
			++Scorer.Goals;
			Test.TestTrue(TEXT("A goal raises the rating"), T.ComputeRating(Scorer) > BusyR.Rating + .5f);

			FHurlProStats Huge = Busy;
			Huge.Goals = 6;
			Huge.Points = 12;
			FHurlProStats Awful = Passenger;
			Awful.FoulsConceded = 10;
			Awful.Dispossessed = 10;
			Test.TestTrue(TEXT("The rating stays within its scale"),
				T.ComputeRating(Huge) <= T.RatingMax + .001f && T.ComputeRating(Awful) >= T.RatingMin - .001f);
		}
#else
		void CheckModel() {}
#endif

		float RatingBefore = 0.f;
#if !HURL_PT7_LEGACY_RED
		FHurlProStats StatsBefore;
#endif
	};

	/**
	 * Be a Pro starts on its follow cam, which joins the D-pad cycle only in this mode; the solver weights the pro 1.5 to the
	 * ball's 1.0, and as he runs the camera stays 4-6 m up and 7-10 m back.
	 */
	class FCheckProCamera final : public FProTestSequence
	{
	public:
		FCheckProCamera(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 90.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
			if (!PC || !Mode || !CamMgr || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Be a Pro camera test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Pro = GetPro(*Mode);
			const double Attack = Pro->AttackEnd();
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now))
				{
					Test.TestTrue(FString::Printf(TEXT("Be a Pro starts on its follow cam (view: %s)"), PC->GetCameraViewName()),
						PC->GetCameraView() == ProTestFollowView);
					FirstView = PC->GetCameraView();
					Visited.Reset();
					Presses = 0;
					Step = 1;
				}
				break;
			case 1:
				// Right on the D-pad round the whole cycle.
				Visited.AddUnique(static_cast<int32>(PC->GetCameraView()));
				if (Presses == 4)
				{
					Test.TestEqual(TEXT("In Be a Pro the D-pad cycles four views, including the follow cam"), Visited.Num(), 4);
					Test.TestTrue(TEXT("Four presses come back round to the follow cam"), PC->GetCameraView() == FirstView
						&& PC->GetCameraView() == ProTestFollowView);
					PC->SetCameraView(ProTestFollowView);
					// Nobody else moves; the sliotar lies 24 m ahead of the pro, a little to his left.
					FreezeAllBut(*Mode, {Pro}, -Attack);
					Pro->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), ProTestGround(-2200.0 * Attack, -600.0)));
					Ball.PlaceLoose(FVector(200.0 * Attack, 300.0, HurlingPractice::BallRadius));
					CamMgr->ResetCameraRig();
					At = Now;
					Step = 3;
					break;
				}
				ProTestInput(*PC, EKeys::Gamepad_DPad_Right, IE_Pressed);
				Step = 2;
				break;
			case 2:
				ProTestInput(*PC, EKeys::Gamepad_DPad_Right, IE_Released);
				++Presses;
				Step = 1;
				break;
			case 3:
				// The rig re-solved from a hard cut: its focus is the weighted pro/ball point.
				if (Now - At > 0.0)
				{
#if HURL_PT7_LEGACY_RED
					Test.AddError(TEXT("ad2a5e7's camera has no Be a Pro framing weights."));
#else
					const FVector2D Weights = CamMgr->GetLastFramingWeights();
					Test.TestTrue(FString::Printf(TEXT("The framing solver weights the pro %.2f and the ball %.2f"), Weights.X, Weights.Y),
						FMath::IsNearlyEqual(Weights.X, ProTestPlayerWeight, 1e-3) && FMath::IsNearlyEqual(Weights.Y, ProTestBallWeight, 1e-3));
					const UHurlCameraTuning& CamT = UHurlCameraTuning::GetDefault();
					Test.TestTrue(TEXT("Those weights are the camera tuning's Be a Pro values"),
						FMath::IsNearlyEqual(Weights.X, static_cast<double>(CamT.BeAProPlayerWeight), 1e-3)
						&& FMath::IsNearlyEqual(Weights.Y, static_cast<double>(CamT.BeAProBallWeight), 1e-3));
					const FVector P = Pro->GetVisualFocusLocation();
					const FVector B = Ball.GetActorLocation();
					const FVector Expected = (P * ProTestPlayerWeight + B * ProTestBallWeight) / (ProTestPlayerWeight + ProTestBallWeight);
					const double FocusErr = FVector::Dist2D(CamMgr->GetFramingFocus(), Expected);
					Test.TestTrue(FString::Printf(TEXT("The solver's focus is the 1.5 : 1.0 weighted pro/ball point (%.0f cm off)"), FocusErr),
						FocusErr <= ProTestIndicatorTolCm);
#endif
					ProTestInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 1.f);
					At = Now;
					Step = 4;
				}
				break;
			case 4:
			{
				// Running up the stick (camera-relative), then standing.
				if (Now - At >= ProTestCamRunSec)
				{
					ProTestInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
				}
				const double Since = Now - At;
				if (Since >= ProTestCamSampleAfterSec)
				{
					const FVector Cam = CamMgr->GetCameraLocation();
					const FVector ProAt = Pro->GetActorLocation();
					Heights.Add(Cam.Z);
					Distances.Add(FVector::Dist2D(Cam, ProAt));
					const FVector Look = CamMgr->GetCameraRotation().Vector();
					bAllInFront &= FVector::DotProduct(Look, ProAt - Cam) > 0.0 && FVector::DotProduct(Look, Ball.GetActorLocation() - Cam) > 0.0;
					RunDistanceCm = FMath::Max(RunDistanceCm, FVector::Dist2D(ProAt, ProTestGround(-2200.0 * Attack, -600.0)));
				}
				if (Since >= ProTestCamRunSec + 1.0)
				{
					Heights.Sort();
					Distances.Sort();
					const double MedianDistance = Distances.Num() ? Distances[Distances.Num() / 2] : 0.0;
					UE_LOG(LogTemp, Display, TEXT("[PT7] Be a Pro camera over %d frames: height %.2f..%.2f m, distance %.2f..%.2f m (median %.2f), ran %.1f m"),
						Heights.Num(), Heights.Num() ? Heights[0] / 100.0 : 0.0, Heights.Num() ? Heights.Last() / 100.0 : 0.0,
						Distances.Num() ? Distances[0] / 100.0 : 0.0, Distances.Num() ? Distances.Last() / 100.0 : 0.0, MedianDistance / 100.0,
						RunDistanceCm / 100.0);
					Test.TestTrue(TEXT("The pro ran on the stick"), RunDistanceCm > 500.0);
					Test.TestTrue(FString::Printf(TEXT("The follow cam stays 4-6 m up (%.2f-%.2f m)"),
						Heights.Num() ? Heights[0] / 100.0 : 0.0, Heights.Num() ? Heights.Last() / 100.0 : 0.0),
						Heights.Num() > 10 && Heights[0] >= ProTestCamMinHeightCm - 1.0 && Heights.Last() <= ProTestCamMaxHeightCm + 1.0);
					Test.TestTrue(FString::Printf(TEXT("The follow cam sits 7-10 m behind him (median %.2f m)"), MedianDistance / 100.0),
						MedianDistance >= ProTestCamMinDistanceCm && MedianDistance <= ProTestCamMaxDistanceCm);
					Test.TestTrue(TEXT("The pro and the sliotar both stay in front of the lens"), bAllInFront);
					return true;
				}
				break;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		EHurlingCameraView FirstView = EHurlingCameraView::ProAngled;
		TArray<int32> Visited;
		int32 Presses = 0;
		TArray<double> Heights;
		TArray<double> Distances;
		bool bAllInFront = true;
		double RunDistanceCm = 0.0;
	};

	/**
	 * Phase 7 follow-up: the left stick held through a camera swing. Pushed, it reads against the camera yaw of that moment
	 * and keeps the pro's run straight while the follow cam orbits 90 degrees round him; once the camera settles the held
	 * stick eases onto it, and a release and re-push reads the camera as it is.
	 */
	class FCheckProStickLatch final : public FProTestSequence
	{
	public:
		FCheckProStickLatch(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 60.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			if (!PC || !Mode || !PC->PlayerCameraManager || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Stick latch test timed out at step %d."), Step));
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Pro = GetPro(*Mode);
			const double Attack = Pro->AttackEnd();
			const double BaseYaw = Attack >= 0.0 ? 0.0 : 180.0;
			const double Since = Now - At;
			// The test drives the follow cam's yaw: the stick reads the camera view the controller sees each tick.
			double CamYaw = BaseYaw;
			switch (Step)
			{
			case 2:
				CamYaw = BaseYaw + ProTestSwingDeg * FMath::Clamp(Since / ProTestSwingSec, 0.0, 1.0);
				break;
			case 3:
				CamYaw = BaseYaw + ProTestSwingDeg;
				break;
			case 4:
			case 5:
				CamYaw = BaseYaw - ProTestSwingDeg;
				break;
			default:
				break;
			}
			if (Step >= 1)
			{
				FMinimalViewInfo POV = PC->PlayerCameraManager->GetCameraCacheView();
				POV.Rotation.Yaw = CamYaw;
				PC->PlayerCameraManager->SetCameraCachePOV(POV);
			}
			const FVector Vel = Pro->GetVelocity();
			const bool bRunning = Vel.Size2D() >= ProTestRunMinSpeedCmS;
			const double RunYaw = Vel.Rotation().Yaw;
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now))
				{
					FreezeAllBut(*Mode, {Pro}, Attack);
					Pro->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), ProTestGround(-3000.0 * Attack, 0.0)));
					Mode->GetSliotar()->PlaceLoose(FVector(Attack * ProTestFarEndX, 3000.0, HurlingPractice::BallRadius));
					At = Now;
					Step = 1;
				}
				break;
			case 1:
				// Settled camera, then the stick pushed straight up and held: he runs away from the lens.
				if (Since >= ProTestSettleSec && !bPushed)
				{
					ProTestInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 1.f);
					bPushed = true;
				}
				if (Since >= ProTestSettleSec + ProTestRunUpSec)
				{
					MaxBendDeg = 0.0;
					At = Now;
					Step = 2;
				}
				break;
			case 2:
				// The camera orbits 90 degrees round him with the stick still held.
				if (bRunning)
				{
					MaxBendDeg = FMath::Max(MaxBendDeg, FMath::Abs(FMath::FindDeltaAngleDegrees(BaseYaw, RunYaw)));
				}
				if (Since >= ProTestSwingSec)
				{
					Test.TestTrue(FString::Printf(TEXT("Held through a %.0f-degree camera swing, the stick keeps his run straight (bent %.1f deg <= %.0f)"),
						ProTestSwingDeg, MaxBendDeg, ProTestLatchMaxBendDeg), MaxBendDeg <= ProTestLatchMaxBendDeg);
					At = Now;
					Step = 3;
				}
				break;
			case 3:
				// The camera has stopped: the held stick eases onto it.
				if (Since >= ProTestSettledFollowSec)
				{
					const double Off = FMath::Abs(FMath::FindDeltaAngleDegrees(BaseYaw + ProTestSwingDeg, RunYaw));
					Test.TestTrue(FString::Printf(TEXT("Once the camera settles the held stick follows it (run %.1f deg off the new camera yaw <= %.0f)"),
						Off, ProTestRelatchTolDeg), bRunning && Off <= ProTestRelatchTolDeg);
					ProTestInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
					At = Now;
					Step = 4;
				}
				break;
			case 4:
				// Released while the camera cuts round; pushed again, up is the camera as it is now.
				if (Since >= ProTestSettleSec)
				{
					ProTestInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 1.f);
					At = Now;
					Step = 5;
				}
				break;
			case 5:
				if (Since >= ProTestRunUpSec)
				{
					const double Off = FMath::Abs(FMath::FindDeltaAngleDegrees(BaseYaw - ProTestSwingDeg, RunYaw));
					Test.TestTrue(FString::Printf(TEXT("A release and re-push reads the camera as it is (run %.1f deg off it <= %.0f)"),
						Off, ProTestRelatchTolDeg), bRunning && Off <= ProTestRelatchTolDeg);
					UE_LOG(LogTemp, Display, TEXT("[PT7] Stick latch: run bent %.1f deg through a %.0f-deg swing in %.2f s"),
						MaxBendDeg, ProTestSwingDeg, ProTestSwingSec);
					return true;
				}
				break;
			default:
				return true;
			}
			return false;
		}

	private:
		bool bPushed = false;
		double MaxBendDeg = 0.0;
	};

	/**
	 * Phase 7 follow-up: a call made as the carrier gathers the sliotar lives until his first real pass decision (Phase 2
	 * control, decision and minimum carry), past the flat scan-memory window, and is answered then.
	 */
	class FCheckProCallUntilDecision final : public FProTestSequence
	{
	public:
		FCheckProCallUntilDecision(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FProTestSequence(InTest, InController, 60.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = GetMode();
			if (!PC || !Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Call-until-decision test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Pro = GetPro(*Mode);
			AHurlingPlayer* Carrier = Mode->GetMatchTeam(true)[9];
			const double Attack = Carrier->AttackEnd();
			const FVector Start = ProTestGround(-2600.0 * Attack, 0.0);
			if (Step >= 2 && PassAt < 0.0)
			{
				if (Ball.GetState() == ESliotarState::Pass && Ball.GetLauncher() == Carrier)
				{
					PassAt = Now;
					PassReceiver = Ball.GetReceiver();
				}
				else
				{
					// The pro stays directly behind the carrier: outside his vision cone and never scanned.
					const FVector Behind = Carrier->GetActorLocation() - FVector(Attack * ProTestBehindCm, 0.0, 0.0);
					Pro->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), ProTestGround(Behind.X, Behind.Y)));
				}
			}
			switch (Step)
			{
			case 0:
				if (EnterLive(*PC, *Mode, Now))
				{
					Step = 1;
				}
				break;
			case 1:
			{
				FreezeAllBut(*Mode, {Pro, Carrier}, Attack);
				Carrier->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), Start));
				// The sliotar is coming to him: loose at his feet until he gathers it.
				Ball.PlaceLoose(Start + FVector(Attack * 600.0, 0.0, HurlingPractice::BallRadius - Start.Z));
				const FVector Behind = Start - FVector(Attack * ProTestBehindCm, 0.0, 0.0);
				Pro->ResetAt(FTransform(FVector(Attack, 0.0, 0.0).Rotation(), ProTestGround(Behind.X, Behind.Y)));
				PassAt = -1.0;
				PassReceiver = nullptr;
				At = Now;
				Step = 2;
				break;
			}
			case 2:
				if (Now - At >= ProTestSettleSec)
				{
					ProTestInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
					PressAt = Now;
					Step = 3;
				}
				break;
			case 3:
				ProTestInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
				if (Now - PressAt >= ProTestCallBeforeCatchSec)
				{
					// He gathers it just after the call: a fresh reception, his control and decision time still to run.
					Ball.GiveTo(*Carrier);
					const UHurlAITuning& AI = UHurlAITuning::GetDefault();
					Carrier->BeginAIReception(EHurlReceptionKind::CleanCatch, Now, false, false, 0.f,
						AI.GetPreset(HurlingMatch::EDifficulty::Club), AI);
					Carrier->ClearAIScanMemory();
					CaughtAt = Now;
					Step = 4;
				}
				break;
			case 4:
			{
				const bool bPassedToPro = PassAt >= 0.0 && PassReceiver == Pro;
				if (PassAt < 0.0 && Now - PressAt < ProTestCallHeardMaxSec + ProTestSetPieceSlackSec)
				{
					break;
				}
				if (PassAt >= 0.0 && Now - PassAt < ProTestSettleSec)
				{
					break;
				}
				const double Response = bPassedToPro ? PassAt - PressAt : -1.0;
				UE_LOG(LogTemp, Display, TEXT("[PT7] Call until decision: called %.2f s before the catch, passed to pro %d, response %.3f s (%.3f s after the catch)"),
					ProTestCallBeforeCatchSec, bPassedToPro ? 1 : 0, Response, bPassedToPro ? PassAt - CaughtAt : -1.0);
				Test.TestTrue(FString::Printf(TEXT("A call made as the carrier gathers the sliotar is answered at his first pass decision (response %.2f s)"), Response),
					bPassedToPro);
				Test.TestTrue(FString::Printf(TEXT("It outlives the flat %.1f s window: answered %.2f s after the press, by the %.1f s cap"),
					ProTestCallWindowSec, Response, ProTestCallHeardMaxSec),
					bPassedToPro && Response > ProTestCallWindowSec && Response <= ProTestCallHeardMaxSec + .05);
#if !HURL_PT7_LEGACY_RED
				Test.TestTrue(TEXT("The answered call is over (not live any more)"), !Mode->GetProCall().bActive);
#endif
				return true;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		double PressAt = 0.0;
		double CaughtAt = 0.0;
		double PassAt = -1.0;
		const AHurlingPlayer* PassReceiver = nullptr;
	};

	template <typename TCommand>
	bool ProTestLaunch(FAutomationTestBase& Test)
	{
		if (AHurlingPracticeController* PC = ProTestPrepareWorld(Test))
		{
			ADD_LATENT_AUTOMATION_COMMAND(TCommand(Test, *PC));
			return true;
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_FixedPlayer, "HurlingGame.PT.Pro.FixedPlayerAndRestarts",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_FixedPlayer::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProFixedPlayer>(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_CallForPass, "HurlingGame.PT.Pro.CallForPass",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_CallForPass::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProCallForPass>(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_PositioningIndicator, "HurlingGame.PT.Pro.PositioningIndicator",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_PositioningIndicator::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProIndicator>(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_TeammateDiscipline, "HurlingGame.PT.Pro.TeammateDiscipline",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_TeammateDiscipline::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProDiscipline>(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_Rating, "HurlingGame.PT.Pro.RatingRespondsToInvolvement",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_Rating::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProRating>(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_Camera, "HurlingGame.PT.Pro.CameraRig",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_Camera::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProCamera>(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_StickLatch, "HurlingGame.PT.Pro.StickLatchThroughOrbit",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_StickLatch::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProStickLatch>(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlProPT_CallUntilDecision, "HurlingGame.PT.Pro.CallLivesUntilDecision",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlProPT_CallUntilDecision::RunTest(const FString&)
{
	return HurlProPT::ProTestLaunch<HurlProPT::FCheckProCallUntilDecision>(*this);
}

#endif
