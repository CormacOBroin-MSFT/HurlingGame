#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"

// Playtest Fixes Plan, Phase 6: tackling in a live Club match. These tests drive the game only through controller input
// and gameplay calls that already exist on 71a028a, so they also run on the pre-Phase 6 build to record its behaviour.

namespace HurlTacklePTWorld
{
	const FVector TackleTestMark(-1500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
	constexpr double TackleTestLiveAfterSec = .20;
	constexpr double TackleTestSettleSec = .35;
	constexpr double TackleTestResolveSec = .45;
	/** Shoulder charge speed staged for the tests, above the 2.3 m/s charging speed (cm/s). */
	constexpr double TackleTestChargeCmS = 520.0;
	/** Gap between the players' centres when a contact is staged (cm). */
	constexpr double TackleTestGapCm = 120.0;
	/** Phase 6 spec: the strike toss lasts 0.25-0.4 s; one 60 Hz frame of measuring slack either side. */
	constexpr double TackleTestTossMinSec = .25;
	constexpr double TackleTestTossMaxSec = .40;
	constexpr double TackleTestFrameSlackSec = .02;
	/** The LT jockey shuffle (UHurlTackleTuning::JockeyMaxSpeedCmS 450 cm/s) plus the movement component's overshoot. */
	constexpr double TackleTestJockeyMaxCmS = 480.0;

	void SendTackleInput(APlayerController& Controller, const FKey& Key, EInputEvent Event, float Value = 1.f)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Released ? 0.f : Value, false, FPlatformTime::Cycles64()));
	}

	AHurlingPracticeController* PrepareTackleWorld(FAutomationTestBase& Test)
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
		Test.AddError(TEXT("Run this tackling test in the game's standalone client."));
		return nullptr;
	}

	/** Everyone except the named hurlers goes to the far touchlines. */
	void ClearTackleField(AHurlingPracticeMode& Mode, const TArray<const AHurlingPlayer*>& Keep)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && !Keep.Contains(Other))
				{
					Other->ResetAt(FTransform(FVector(-5200.0 + 160.0 * (Index++ % 20), bHome ? 3900.0 : -3900.0,
						HurlingPractice::CapsuleHalfHeight + 2.0)));
				}
			}
		}
	}

	FTransform TackleFacing(const FVector& At, const FVector& Toward)
	{
		return FTransform((Toward - At).GetSafeNormal2D().Rotation(), At);
	}

	/** Puts the human beside, behind or in front of the rival and gives him the staged velocity at the press. */
	void StageTackler(AHurlingPlayer& Human, const AHurlingPlayer& Rival, const FVector& Offset, const FVector& Velocity)
	{
		const FVector At = Rival.GetActorLocation() + Offset;
		Human.ResetAt(TackleFacing(At, Rival.GetActorLocation()));
		Human.GetCharacterMovement()->Velocity = Velocity;
	}

	int32 HomeContacts(const AHurlingPracticeMode& Mode)
	{
		const auto& Contest = Mode.GetContest();
		return Contest.Shoulders + Contest.Nudges + Contest.Tackles;
	}

	class FTackleWorldSequence : public IAutomationLatentCommand
	{
	protected:
		FTackleWorldSequence(FAutomationTestBase& InTest, AHurlingPracticeController& InController, double Budget)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + Budget)
		{
		}

		~FTackleWorldSequence() override
		{
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				for (const FKey& Key : {EKeys::Gamepad_FaceButton_Left, EKeys::Gamepad_FaceButton_Right, EKeys::Gamepad_FaceButton_Top,
					EKeys::Gamepad_FaceButton_Bottom, EKeys::Gamepad_LeftShoulder, EKeys::Gamepad_RightShoulder})
				{
					SendTackleInput(*PC, Key, IE_Released);
				}
				for (const FKey& Axis : {EKeys::Gamepad_LeftX, EKeys::Gamepad_LeftY, EKeys::Gamepad_LeftTriggerAxis, EKeys::Gamepad_RightTriggerAxis})
				{
					SendTackleInput(*PC, Axis, IE_Axis, 0.f);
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
			}
		}

		/** Returns true once a fresh, live match is ready for staging. */
		bool ResetForTrial(AHurlingPracticeController& PC, AHurlingPracticeMode& Mode, double Now)
		{
			if (!bResetIssued)
			{
				Mode.ResetDrill(PC, false);
				bResetIssued = true;
				ResetAt = Now;
				return false;
			}
			if (Mode.IsPlayStopped() || Now - ResetAt < TackleTestLiveAfterSec)
			{
				return false;
			}
			bResetIssued = false;
			return true;
		}

		bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		bool bResetIssued = false;
		double ResetAt = 0.0;
	};

	/**
	 * The final input map off and on the ball: X at a carrier with the ball in the hand never wins it, B off the ball is the
	 * shoulder, Y off the ball is no longer a shoulder, LT holds the jockey stance, LB still guards, X still scoops.
	 */
	class FCheckTackleInputMap final : public FTackleWorldSequence
	{
	public:
		FCheckTackleInputMap(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FTackleWorldSequence(InTest, InController, 150.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Tackle input map test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Human = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Rival = Mode->GetMatchTeam(false)[9];
			switch (Step)
			{
			case 0:
				// X at a rival carrier with the sliotar in his hand, from his carry-hand side and from his other side.
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Rival});
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark));
					Ball.GiveTo(*Rival);
					const double Side = HandTrial % 2 == 0 ? 1.0 : -1.0;
					StageTackler(*Human, *Rival, FVector(0.0, Side * TackleTestGapCm, 0.0), FVector::ZeroVector);
					SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Pressed);
					At = Now;
					Step = 1;
				}
				break;
			case 1:
				SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Released);
				if (Now - At >= TackleTestResolveSec)
				{
					const bool bWon = Ball.GetCarrier() != Rival;
					const bool bFoul = Mode->GetMatchRestart() == HurlingMatch::ERestart::Free;
					const FString Message = Mode->GetMatchMessage();
					HandWins += bWon && !bFoul ? 1 : 0;
					HandFouls += bFoul ? 1 : 0;
					HandWrongReason += bFoul && !Message.StartsWith(TEXT("Striking the hand")) ? 1 : 0;
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap X at an in-hand carrier (%s side): %s%s"),
						HandTrial % 2 == 0 ? TEXT("carry-hand") : TEXT("off-hand"),
						bFoul ? TEXT("free - ") : bWon ? TEXT("ball won") : TEXT("whiff"), bFoul ? *Message : TEXT(""));
					Step = ++HandTrial < HandTrials ? 0 : 2;
				}
				break;
			case 2:
				// B off the ball: a side-on charge at a rival carrier.
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Rival});
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark));
					Ball.GiveTo(*Rival);
					StageTackler(*Human, *Rival, FVector(0.0, -TackleTestGapCm, 0.0), FVector(0.0, TackleTestChargeCmS, 0.0));
					ContactsBefore = Mode->GetContest().Shoulders;
					SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					At = Now;
					Step = 3;
				}
				break;
			case 3:
				SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				if (Now - At >= TackleTestResolveSec)
				{
					const int32 Shoulders = Mode->GetContest().Shoulders - ContactsBefore;
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap B off the ball, side-on at %.1f m/s: %d shoulder(s), restart %d"),
						TackleTestChargeCmS / 100.0, Shoulders, static_cast<int32>(Mode->GetMatchRestart()));
					Test.TestEqual(TEXT("B without the sliotar is the shoulder (a side-on charge lands)"), Shoulders, 1);
					Test.TestTrue(TEXT("A side-on shoulder on the ball carrier is legal"), Mode->GetMatchRestart() == HurlingMatch::ERestart::None);
					Step = 4;
				}
				break;
			case 4:
				// Y off the ball: the same staging is no longer a shoulder.
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Rival});
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark));
					Ball.GiveTo(*Rival);
					StageTackler(*Human, *Rival, FVector(0.0, -TackleTestGapCm, 0.0), FVector(0.0, TackleTestChargeCmS, 0.0));
					ContactsBefore = HomeContacts(*Mode);
					SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Pressed);
					At = Now;
					Step = 5;
				}
				break;
			case 5:
				SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Released);
				if (Now - At >= TackleTestResolveSec)
				{
					const int32 Contacts = HomeContacts(*Mode) - ContactsBefore;
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap Y off the ball: %d contact(s), carrier kept the ball %d"),
						Contacts, Ball.GetCarrier() == Rival ? 1 : 0);
					Test.TestEqual(TEXT("Y without the sliotar makes no contact (the shoulder moved to B)"), Contacts, 0);
					Test.TestTrue(TEXT("Y without the sliotar leaves the rival carrier alone"),
						Ball.GetCarrier() == Rival && Mode->GetMatchRestart() == HurlingMatch::ERestart::None);
					Step = 6;
				}
				break;
			case 6:
				// Hold LT: the jockey stance caps the speed and faces the ball carrier, even with the stick and RT pushed.
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Rival});
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark + FVector(1500.0, 0.0, 0.0)));
					Ball.GiveTo(*Rival);
					Human->ResetAt(FTransform(TackleTestMark));
					SendTackleInput(*PC, EKeys::Gamepad_LeftTriggerAxis, IE_Axis, 1.f);
					SendTackleInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis, 1.f);
					SendTackleInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, -1.f);
					At = Now;
					Step = 7;
				}
				break;
			case 7:
				if (Now - At >= JockeyHoldSec)
				{
					const FVector Velocity = Human->GetVelocity();
					const double Speed = FVector(Velocity.X, Velocity.Y, 0.0).Size();
					const double Facing = FVector::DotProduct(Human->GetActorForwardVector().GetSafeNormal2D(),
						(Ball.GetActorLocation() - Human->GetActorLocation()).GetSafeNormal2D());
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap hold LT + RT, stick across: %.2f m/s, facing the carrier %.2f (dot)"),
						Speed / 100.0, Facing);
					Test.TestTrue(FString::Printf(TEXT("Holding LT off the ball is the jockey stance: speed capped (%.2f m/s)"), Speed / 100.0),
						Speed <= TackleTestJockeyMaxCmS);
					Test.TestTrue(FString::Printf(TEXT("The jockey stance faces the ball carrier (dot %.2f)"), Facing), Facing >= JockeyFacingDot);
					SendTackleInput(*PC, EKeys::Gamepad_LeftTriggerAxis, IE_Axis, 0.f);
					SendTackleInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis, 0.f);
					SendTackleInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
					Step = 8;
				}
				break;
			case 8:
				// Hold LB off the ball: still the guard.
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Rival});
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark + FVector(900.0, 0.0, 0.0)));
					Ball.GiveTo(*Rival);
					Human->ResetAt(FTransform(TackleTestMark));
					SendTackleInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
					At = Now;
					Step = 9;
				}
				break;
			case 9:
				if (Now - At >= GuardHoldSec)
				{
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap hold LB off the ball: guarding %d"), Human->IsGuarding() ? 1 : 0);
					Test.TestTrue(TEXT("Holding LB off the ball still guards"), Human->IsGuarding());
					SendTackleInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
					Step = 10;
				}
				break;
			case 10:
				// X at a loose sliotar in reach still scoops it.
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human});
					PC->SelectHurler(*Human, false);
					Human->ResetAt(FTransform(TackleTestMark));
					Ball.PlaceLoose(TackleTestMark + FVector(ScoopGapCm, 0.0, HurlingPractice::BallRadius - TackleTestMark.Z));
					At = Now;
					Step = 11;
				}
				break;
			case 11:
				if (Now - At >= TackleTestSettleSec * .5)
				{
					SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Pressed);
					At = Now;
					Step = 12;
				}
				break;
			case 12:
				SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Released);
				if (Ball.GetCarrier() == Human || Now - At > TackleTestResolveSec * 2.0)
				{
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap X at a loose ball in reach: scooped %d"), Ball.GetCarrier() == Human ? 1 : 0);
					Test.TestTrue(TEXT("X at a loose sliotar in reach still scoops it"), Ball.GetCarrier() == Human);
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap X at an in-hand carrier: %d trials, %d won, %d frees (%d with another reason)"),
						HandTrials, HandWins, HandFouls, HandWrongReason);
					Test.TestEqual(TEXT("X can never win the sliotar from a carrier's hand"), HandWins, 0);
					Test.TestEqual(TEXT("A stick that catches the carrier's hand is whistled as 'Striking the hand'"), HandWrongReason, 0);
					Step = 13;
				}
				break;
			case 13:
				// X pressed at a carrier in reach who strikes it away before the stick lands: an attempt that came too late.
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Rival});
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark));
					Ball.GiveTo(*Rival);
					StageTackler(*Human, *Rival, FVector(0.0, TackleTestGapCm, 0.0), FVector::ZeroVector);
					SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Pressed);
					At = Now;
					Step = 14;
				}
				break;
			case 14:
				SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Left, IE_Released);
				if (Now - At >= LateReleaseSec)
				{
					bLatePressedOnCarrier = Ball.GetCarrier() == Rival;
					Ball.Pass(LatePassVelocity, nullptr, false, false);
					At = Now;
					Step = 15;
				}
				break;
			case 15:
				if (Now - At >= TackleTestResolveSec)
				{
					const FString Cue = Human->GetPracticeCue();
					UE_LOG(LogTemp, Display, TEXT("[PT6] InputMap X at a carrier in reach who strikes first: cue '%s', restart %d"),
						*Cue, static_cast<int32>(Mode->GetMatchRestart()));
					Test.TestTrue(TEXT("A stick tackle that lands after the carrier has struck it away is an attempt that came too late"),
						bLatePressedOnCarrier && Cue.StartsWith(TEXT("Too late")) && Ball.GetCarrier() != Human
						&& Mode->GetMatchRestart() == HurlingMatch::ERestart::None);
					return true;
				}
				break;
			default:
				break;
			}
			return false;
		}

	private:
		static constexpr int32 HandTrials = 4;
		static constexpr double JockeyHoldSec = 1.0;
		static constexpr double JockeyFacingDot = .80;
		static constexpr double GuardHoldSec = .35;
		/** Outside the 0.9 m automatic pick-up, inside the 1.75 m X scoop. */
		static constexpr double ScoopGapCm = 140.0;
		/** The carrier releases this long after X, before the 0.12 s stick contact. */
		static constexpr double LateReleaseSec = .05;
		/** A 20 m pass away from the tackler. */
		inline static const FVector LatePassVelocity = FVector(-2000.0, 0.0, 300.0);
		int32 Step = 0;
		int32 HandTrial = 0;
		int32 HandWins = 0;
		int32 HandFouls = 0;
		int32 HandWrongReason = 0;
		int32 ContactsBefore = 0;
		bool bLatePressedOnCarrier = false;
		double At = 0.0;
	};

	/** Toss-to-contact of a planted point (unpressured and with a marker 1.5 m away) and of a hurley pass, in a live match. */
	class FCheckTossWindowInWorld final : public FTackleWorldSequence
	{
	public:
		FCheckTossWindowInWorld(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FTackleWorldSequence(InTest, InController, 90.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Toss window test timed out in trial %d phase %d."), Trial, Phase));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Striker = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Mate = Mode->GetMatchTeam(true)[10];
			AHurlingPlayer* Marker = Mode->GetMatchTeam(false)[9];
			const bool bPass = Trial == 2;
			const bool bPressured = Trial == 1;
			if (bPressured && Phase > 0)
			{
				// The marker stands 1.5 m off the striker without tackling: he is held in a stumble.
				Marker->ReceiveContact(FVector::ZeroVector, MarkerHoldSec);
			}
			switch (Phase)
			{
			case 0:
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Striker, Mate, Marker});
					PC->SelectHurler(*Striker, false);
					Striker->ResetAt(FTransform(TackleTestMark));
					Ball.GiveTo(*Striker);
					Mate->ResetAt(FTransform(TackleTestMark + FVector(bPass ? PassMateCm : 0.0, bPass ? 0.0 : FarAwayCm, 0.0)));
					Marker->ResetAt(FTransform(TackleTestMark + FVector(0.0, bPressured ? MarkerGapCm : -FarAwayCm, 0.0)));
					Marker->ReceiveContact(FVector::ZeroVector, MarkerHoldSec);
					TossAt.Reset();
					At = Now;
					Phase = 1;
				}
				break;
			case 1:
				if (Now - At >= TackleTestSettleSec)
				{
					SendTackleInput(*PC, bPass ? EKeys::Gamepad_FaceButton_Bottom : EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					At = Now;
					Phase = 2;
				}
				break;
			case 2:
			case 3:
				// A plays the pass on the press, B on the release: watch for the toss from the press.
				if (!TossAt && Striker->IsTossingSliotar())
				{
					TossAt = Now;
				}
				if (Phase == 2)
				{
					if (Now - At >= TapSec)
					{
						SendTackleInput(*PC, bPass ? EKeys::Gamepad_FaceButton_Bottom : EKeys::Gamepad_FaceButton_Right, IE_Released);
						Phase = 3;
					}
					break;
				}
				if (Ball.GetLauncher() == Striker && (Ball.GetState() == ESliotarState::Shot || Ball.GetState() == ESliotarState::Pass))
				{
					Windows[Trial] = TossAt ? Now - *TossAt : -1.0;
					UE_LOG(LogTemp, Display, TEXT("[PT6] TossWindowInWorld %s: toss to contact %.3f s"), TrialName(Trial), Windows[Trial]);
					++Trial;
					Phase = 0;
				}
				else if (Now - At > LaunchTimeoutSec)
				{
					UE_LOG(LogTemp, Display, TEXT("[PT6] TossWindowInWorld %s: nothing was struck"), TrialName(Trial));
					++Trial;
					Phase = 0;
				}
				break;
			default:
				break;
			}
			if (Trial < TrialCount)
			{
				return false;
			}
			for (int32 Index = 0; Index < TrialCount; ++Index)
			{
				Test.TestTrue(FString::Printf(TEXT("The %s toss lasts 0.25-0.4 s from toss to contact (%.3f s)"), TrialName(Index), Windows[Index]),
					Windows[Index] >= TackleTestTossMinSec - TackleTestFrameSlackSec && Windows[Index] <= TackleTestTossMaxSec + TackleTestFrameSlackSec);
			}
			Test.TestTrue(FString::Printf(TEXT("The toss is longer when unpressured (%.3f s) than with a marker 1.5 m away (%.3f s)"), Windows[0], Windows[1]),
				Windows[0] > Windows[1] + MinPressureGapSec);
			return true;
		}

	private:
		static const TCHAR* TrialName(int32 Index)
		{
			return Index == 0 ? TEXT("unpressured planted point") : Index == 1 ? TEXT("pressured planted point") : TEXT("unpressured hurley pass");
		}

		static constexpr int32 TrialCount = 3;
		static constexpr double TapSec = .10;
		static constexpr double LaunchTimeoutSec = 1.5;
		static constexpr double MarkerGapCm = 150.0;
		static constexpr double PassMateCm = 2000.0;
		static constexpr double FarAwayCm = 3500.0;
		static constexpr float MarkerHoldSec = 2.f;
		static constexpr double MinPressureGapSec = .04;
		int32 Trial = 0;
		int32 Phase = 0;
		double At = 0.0;
		TOptional<double> TossAt;
		double Windows[TrialCount] = {-1.0, -1.0, -1.0};
	};

	/** An AI marker closing on a human who holds the sliotar in his hand never takes it with the stick. */
	class FCheckAIRulesInWorld final : public FTackleWorldSequence
	{
	public:
		FCheckAIRulesInWorld(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FTackleWorldSequence(InTest, InController, 60.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("AI tackle rules test timed out in phase %d."), Phase));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Human = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Marker = Mode->GetMatchTeam(false)[6];
			switch (Phase)
			{
			case 0:
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Marker});
					PC->SelectHurler(*Human, false);
					Human->ResetAt(FTransform(TackleTestMark));
					Ball.GiveTo(*Human);
					Marker->ResetAt(TackleFacing(TackleTestMark + FVector(MarkerGapCm, 0.0, 0.0), TackleTestMark));
					MinGapCm = TNumericLimits<double>::Max();
					At = Now;
					Phase = 1;
				}
				break;
			case 1:
				MinGapCm = FMath::Min(MinGapCm, FVector::Dist2D(Human->GetActorLocation(), Marker->GetActorLocation()));
				if (Ball.GetCarrier() != Human || Mode->GetMatchRestart() != HurlingMatch::ERestart::None || Now - At >= HoldSec)
				{
					const bool bKept = Ball.GetCarrier() == Human;
					const bool bFoul = Mode->GetMatchRestart() == HurlingMatch::ERestart::Free;
					UE_LOG(LogTemp, Display, TEXT("[PT6] AIRulesInWorld: AI marker on an in-hand human for %.2f s (closest %.0f cm): %s%s"),
						Now - At, MinGapCm, bKept ? TEXT("ball kept") : bFoul ? TEXT("free - ") : TEXT("ball taken"),
						bFoul ? Mode->GetMatchMessage() : TEXT(""));
					Test.TestTrue(FString::Printf(TEXT("The AI marker closed to tackling range (%.0f cm)"), MinGapCm), MinGapCm <= MarkerReachCm);
					Test.TestTrue(TEXT("The AI never takes the sliotar from a carrier's hand with the stick"), bKept && !bFoul);
					return true;
				}
				break;
			default:
				break;
			}
			return false;
		}

	private:
		static constexpr double MarkerGapCm = 130.0;
		static constexpr double MarkerReachCm = 190.0;
		static constexpr double HoldSec = 2.0;
		int32 Phase = 0;
		double At = 0.0;
		double MinGapCm = 0.0;
	};

	/** B charges from behind, front-on and off the ball are whistled with the right reason; a whistled tackle replays slowly. */
	class FCheckShoulderFoulsInWorld final : public FTackleWorldSequence
	{
	public:
		FCheckShoulderFoulsInWorld(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FTackleWorldSequence(InTest, InController, 120.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Replay = PC ? PC->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>() : nullptr;
			if (!Mode || !Replay || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Shoulder foul test timed out in trial %d phase %d."), Trial, Phase));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Human = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Rival = Mode->GetMatchTeam(false)[9];
			// The rival faces -X, his run toward the home goal: behind him is +X, in front -X.
			static const FVector Offsets[TrialCount] = {
				FVector(TackleTestGapCm, 0.0, 0.0), FVector(-TackleTestGapCm, 0.0, 0.0), FVector(0.0, -TackleTestGapCm, 0.0)};
			static const TCHAR* const Reasons[TrialCount] = {TEXT("Charge from behind"), TEXT("Frontal charge"), TEXT("Not playing the ball")};
			const bool bReplayTrial = Trial == 0;
			switch (Phase)
			{
			case 0:
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearTackleField(*Mode, {Human, Rival});
					PC->SelectHurler(*Human, false);
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark));
					Ball.GiveTo(*Rival);
					Human->ResetAt(FTransform(TackleTestMark + Offsets[Trial] * 4.0));
					Replay->SetAllowInAutomation(bReplayTrial);
					At = Now;
					Phase = 1;
				}
				break;
			case 1:
				// Let the replay buffer fill before the challenge, then put the rival back on his mark, standing, with the ball.
				if (Now - At >= (bReplayTrial ? ReplayBufferSec : 0.0))
				{
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), TackleTestMark));
					if (Trial == 2)
					{
						// Off the ball: the sliotar is loose 35 m away, straight along his run.
						Ball.PlaceLoose(TackleTestMark + FVector(-3500.0, 0.0, HurlingPractice::BallRadius - TackleTestMark.Z));
					}
					else
					{
						Ball.GiveTo(*Rival);
					}
					StageTackler(*Human, *Rival, Offsets[Trial], -Offsets[Trial].GetSafeNormal2D() * TackleTestChargeCmS);
					SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					At = Now;
					Phase = 2;
				}
				break;
			case 2:
				SendTackleInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				if (Mode->GetMatchRestart() != HurlingMatch::ERestart::None || Now - At >= TackleTestResolveSec)
				{
					const FString Message = Mode->GetMatchMessage();
					const bool bFree = Mode->GetMatchRestart() == HurlingMatch::ERestart::Free;
					UE_LOG(LogTemp, Display, TEXT("[PT6] ShoulderFoulsInWorld %s: %s"), Reasons[Trial], bFree ? *Message : TEXT("no whistle"));
					Test.TestTrue(FString::Printf(TEXT("B %s is a free with the reason '%s' (%s)"),
						Trial == 0 ? TEXT("from behind") : Trial == 1 ? TEXT("front-on") : TEXT("off the ball"), Reasons[Trial],
						bFree ? *Message : TEXT("no whistle")), bFree && Message.StartsWith(Reasons[Trial]));
					At = Now;
					Phase = bReplayTrial ? 3 : 4;
				}
				break;
			case 3:
				if (Replay->IsPlayingReplay() || Now - At >= ReplayWaitSec)
				{
					const FString Banner = Replay->GetReplayBannerText();
					UE_LOG(LogTemp, Display, TEXT("[PT6] ShoulderFoulsInWorld replay: %s"), Replay->IsPlayingReplay() ? *Banner : TEXT("none"));
					Test.TestTrue(FString::Printf(TEXT("A whistled tackle replays in slow motion (%s)"), *Banner),
						Replay->IsPlayingReplay() && Banner.Contains(TEXT("TACKLE")));
					Replay->SkipReplay();
					Replay->SetAllowInAutomation(false);
					Phase = 4;
				}
				break;
			case 4:
				Phase = 0;
				if (++Trial >= TrialCount)
				{
					return true;
				}
				break;
			default:
				break;
			}
			return false;
		}

	private:
		static constexpr int32 TrialCount = 3;
		static constexpr double ReplayBufferSec = .8;
		static constexpr double ReplayWaitSec = .3;
		int32 Trial = 0;
		int32 Phase = 0;
		double At = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_InputMap, "HurlingGame.PT.Tackle.InputMap",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_InputMap::RunTest(const FString&)
{
	if (auto* PC = HurlTacklePTWorld::PrepareTackleWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlTacklePTWorld::FCheckTackleInputMap(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_TossWindowInWorld, "HurlingGame.PT.Tackle.TossWindowInWorld",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_TossWindowInWorld::RunTest(const FString&)
{
	if (auto* PC = HurlTacklePTWorld::PrepareTackleWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlTacklePTWorld::FCheckTossWindowInWorld(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_AIRulesInWorld, "HurlingGame.PT.Tackle.AIRulesInWorld",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_AIRulesInWorld::RunTest(const FString&)
{
	if (auto* PC = HurlTacklePTWorld::PrepareTackleWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlTacklePTWorld::FCheckAIRulesInWorld(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlTacklePT_ShoulderFoulsInWorld, "HurlingGame.PT.Tackle.ShoulderFoulsInWorld",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlTacklePT_ShoulderFoulsInWorld::RunTest(const FString&)
{
	if (auto* PC = HurlTacklePTWorld::PrepareTackleWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlTacklePTWorld::FCheckShoulderFoulsInWorld(*this, *PC));
		return true;
	}
	return false;
}

#endif
