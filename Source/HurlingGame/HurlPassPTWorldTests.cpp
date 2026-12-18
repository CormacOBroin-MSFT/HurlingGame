#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "Misc/Crc.h"

// Playtest Fixes Plan, Phase 5: the through ball (Y), the lob (LB + A) and the input map they share, measured in a live
// Club match. These tests only drive the game through controller input, console commands and public gameplay calls that
// already exist on 09bb0e3, so they run unchanged on the pre-Phase 5 build to record its behaviour.

namespace HurlPassPTWorld
{
	/** The passer stands here (home attacks +X in the first half); the outlet run spot is relative to the ball. */
	const FVector PasserMark(-2000.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
	/** GuideMatchSide's first outlet run: ball + (10.8 m upfield, 10.4 m toward -Y). */
	const FVector OutletOffset(1080.0, -1040.0, 0.0);
	constexpr double LiveAfterSec = .20;
	constexpr double SettleSec = .35;
	constexpr double LaunchTimeoutSec = 1.5;
	constexpr double FlightTimeoutSec = 4.0;
	/** In stride: never slower than this (cm/s) and never turned further than this from the run at the strike (degrees). */
	constexpr double StrideMinSpeedCmS = 250.0;
	constexpr double StrideMaxTurnDeg = 60.0;

	void SendPassInput(APlayerController& Controller, const FKey& Key, EInputEvent Event, float Value = 1.f)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Released ? 0.f : Value, false, FPlatformTime::Cycles64()));
	}

	AHurlingPracticeController* PreparePassWorld(FAutomationTestBase& Test)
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
		Test.AddError(TEXT("Run this passing test in the game's standalone client."));
		return nullptr;
	}

	/** Everyone except the named hurlers goes to the far touchlines: open space, no defenders. */
	void ClearField(AHurlingPracticeMode& Mode, const TArray<const AHurlingPlayer*>& Keep)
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

	FTransform Facing(const FVector& At, const FVector& Toward)
	{
		return FTransform((Toward - At).GetSafeNormal2D().Rotation(), At);
	}

	double PlanarSpeed(const FVector& V)
	{
		return FVector(V.X, V.Y, 0.0).Size();
	}

	double LaunchAngleDeg(const FVector& V)
	{
		return FMath::RadiansToDegrees(FMath::Atan2(V.Z, PlanarSpeed(V)));
	}

	double AzimuthDeg(const FVector& V)
	{
		return FMath::RadiansToDegrees(FMath::Atan2(V.Y, V.X));
	}

	/** Left stick pointing at a world direction in the default (Pro Angled) view: screen up is world -Y. */
	void AimStick(APlayerController& Controller, const FVector& WorldDir)
	{
		const FVector Dir = WorldDir.GetSafeNormal2D();
		SendPassInput(Controller, EKeys::Gamepad_LeftX, IE_Axis, static_cast<float>(Dir.X));
		SendPassInput(Controller, EKeys::Gamepad_LeftY, IE_Axis, static_cast<float>(-Dir.Y));
	}

	void CentreStick(APlayerController& Controller)
	{
		SendPassInput(Controller, EKeys::Gamepad_LeftX, IE_Axis, 0.f);
		SendPassInput(Controller, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
	}

	/** Shared trial clock: reset the match, wait for live play after the throw-in, then stage the trial. */
	class FPassWorldSequence : public IAutomationLatentCommand
	{
	protected:
		FPassWorldSequence(FAutomationTestBase& InTest, AHurlingPracticeController& InController, double Budget)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + Budget)
		{
		}

		~FPassWorldSequence() override
		{
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Released);
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				SendPassInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
				CentreStick(*PC);
				if (PC->IsPaused())
				{
					PC->SetPause(false);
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
			if (Mode.IsPlayStopped() || Now - ResetAt < LiveAfterSec)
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

	/** Assisted through balls to a receiver already sprinting onto the first outlet run, in open space. */
	class FCheckThroughBallInStride final : public FPassWorldSequence
	{
	public:
		FCheckThroughBallInStride(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FPassWorldSequence(InTest, InController, 420.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Through-ball stride test timed out after %d trials."), Trial));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const auto& Home = Mode->GetMatchTeam(true);
			if (Home.Num() < 12)
			{
				Test.AddError(TEXT("The match squads are missing."));
				return true;
			}
			AHurlingPlayer* Passer = Home[9];
			AHurlingPlayer* Receiver = Home[10];
			switch (Phase)
			{
			case 0:
				if (Trial == 0)
				{
					GEngine->Exec(PC->GetWorld(), TEXT("hurl.Pass.Assist assisted"));
				}
				if (ResetForTrial(*PC, *Mode, Now))
				{
					// Runs across the outlet spot from five headings and three start depths (seeded per trial).
					static constexpr double Headings[] = {-60.0, -30.0, 0.0, 30.0, 60.0};
					static constexpr double Depths[] = {1100.0, 1500.0, 1900.0};
					const double Heading = Headings[Trial % UE_ARRAY_COUNT(Headings)];
					const double Depth = Depths[(Trial / UE_ARRAY_COUNT(Headings)) % UE_ARRAY_COUNT(Depths)];
					RunDir = FVector(FMath::Cos(FMath::DegreesToRadians(Heading)), FMath::Sin(FMath::DegreesToRadians(Heading)), 0.0);
					const FVector Spot = PasserMark + OutletOffset;
					ClearField(*Mode, {Passer, Receiver});
					PC->SelectHurler(*Passer, false);
					Passer->ResetAt(Facing(PasserMark, Spot));
					Ball.GiveTo(*Passer);
					Receiver->ResetAt(FTransform(RunDir.Rotation(), Spot - RunDir * Depth));
					Mode->SeedMatchAIRng(static_cast<int32>(FCrc::MemCrc32(&Trial, sizeof(Trial), 55000)));
					At = Now;
					Phase = 1;
				}
				break;
			case 1:
				if (Ball.GetCarrier() != Passer || PC->GetPawn() != Passer)
				{
					Finish(TEXT("lost the ball before the pass"));
				}
				else if (Now - At >= RunUpSec)
				{
					// Point the stick at the runner's line, as a player would, then play it.
					AimStick(*PC, Receiver->GetActorLocation() + Receiver->GetVelocity() * AimLookAheadSec - Passer->GetActorLocation());
					Phase = 2;
				}
				break;
			case 2:
				CentreStick(*PC);
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Pressed);
				Phase = 3;
				break;
			case 3:
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Released);
				At = Now;
				Phase = 4;
				break;
			case 4:
				if (Ball.GetState() == ESliotarState::Pass && Ball.GetLauncher() == Passer)
				{
					StrikeRun = FVector(Receiver->GetVelocity().X, Receiver->GetVelocity().Y, 0.0);
					SpeedSum += StrikeRun.Size();
					MinSpeed = StrikeRun.Size();
					MaxTurn = 0.0;
					bGrounded = false;
					At = Now;
					++Released;
					Phase = 5;
				}
				else if (Now - At > LaunchTimeoutSec || Ball.GetCarrier() != Passer)
				{
					Finish(TEXT("no pass left the hurley"));
				}
				break;
			case 5:
			{
				const FVector Run(Receiver->GetVelocity().X, Receiver->GetVelocity().Y, 0.0);
				if (Ball.GetCarrier() == Receiver)
				{
					const bool bStride = !bGrounded && MinSpeed >= StrideMinSpeedCmS && MaxTurn <= StrideMaxTurnDeg;
					InStride += bStride ? 1 : 0;
					Caught += 1;
					Finish(bStride ? TEXT("in stride") : *FString::Printf(TEXT("caught, min speed %.0f cm/s, turn %.0f deg, grounded %d"),
						MinSpeed, MaxTurn, bGrounded ? 1 : 0));
					break;
				}
				MinSpeed = FMath::Min(MinSpeed, Run.Size());
				if (!StrikeRun.IsNearlyZero() && !Run.IsNearlyZero())
				{
					MaxTurn = FMath::Max(MaxTurn, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(
						FVector::DotProduct(Run.GetSafeNormal2D(), StrikeRun.GetSafeNormal2D()), -1.0, 1.0))));
				}
				bGrounded |= Ball.GetActorLocation().Z <= HurlingPractice::BallRadius + 3.0;
				if (Ball.GetCarrier() || Ball.GetState() != ESliotarState::Pass || Mode->IsPlayStopped() || Now - At > FlightTimeoutSec)
				{
					Finish(TEXT("not received"));
				}
				break;
			}
			default:
				break;
			}
			if (Trial < Trials)
			{
				return false;
			}
			const double Rate = 100.0 * InStride / Trials;
			UE_LOG(LogTemp, Display, TEXT("[PT5] ThroughBallInStride: %d Assisted through balls (Club, no defenders, seeded), %d struck, %d caught, %d in stride (%.1f%%); mean receiver speed at the strike %.2f m/s"),
				Trials, Released, Caught, InStride, Rate, Released ? SpeedSum / Released / 100.0 : 0.0);
			Test.TestTrue(FString::Printf(TEXT("Through balls to a running receiver in open space are received in stride >= 80%% (%.1f%%)"), Rate),
				Rate >= 80.0);
			return true;
		}

	private:
		void Finish(const TCHAR* Outcome)
		{
			UE_LOG(LogTemp, Display, TEXT("[PT5] ThroughBallInStride trial %d: %s"), Trial, Outcome);
			++Trial;
			Phase = 0;
		}

		static constexpr int32 Trials = 45;
		static constexpr double RunUpSec = .95;
		static constexpr double AimLookAheadSec = .80;
		int32 Phase = 0;
		int32 Trial = 0;
		int32 Released = 0;
		int32 Caught = 0;
		int32 InStride = 0;
		double At = 0.0;
		double SpeedSum = 0.0;
		double MinSpeed = 0.0;
		double MaxTurn = 0.0;
		bool bGrounded = false;
		FVector RunDir = FVector::ForwardVector;
		FVector StrikeRun = FVector::ZeroVector;
	};

	/** LB + A against A to the same standing receiver on the outlet spot, 15 m away. */
	class FCheckLobInWorld final : public FPassWorldSequence
	{
	public:
		FCheckLobInWorld(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FPassWorldSequence(InTest, InController, 150.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Lob test timed out at pass %d."), Trial));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const auto& Home = Mode->GetMatchTeam(true);
			AHurlingPlayer* Passer = Home[9];
			AHurlingPlayer* Receiver = Home[10];
			const bool bLob = Trial < Trials / 2;
			switch (Phase)
			{
			case 0:
				if (ResetForTrial(*PC, *Mode, Now))
				{
					const FVector Spot = PasserMark + OutletOffset;
					ClearField(*Mode, {Passer, Receiver});
					PC->SelectHurler(*Passer, false);
					Passer->ResetAt(Facing(PasserMark, Spot));
					Ball.GiveTo(*Passer);
					Receiver->ResetAt(Facing(Spot, PasserMark));
					Mode->SeedMatchAIRng(static_cast<int32>(FCrc::MemCrc32(&Trial, sizeof(Trial), 56000)));
					At = Now;
					Phase = 1;
				}
				break;
			case 1:
				if (Now - At >= SettleSec)
				{
					if (bLob)
					{
						SendPassInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
					}
					Phase = 2;
				}
				break;
			case 2:
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Pressed);
				At = Now;
				Phase = 3;
				break;
			case 3:
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Bottom, IE_Released);
				if (Now - At >= LbHoldSec)
				{
					if (bLob)
					{
						// A quick LB release would be a switch tap; used as the lob modifier it must not switch.
						SendPassInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
					}
					Phase = 4;
				}
				break;
			case 4:
				if (bLob && PC->GetPawn() != Passer && Ball.GetCarrier() != Receiver)
				{
					++Switched;
				}
				if (Ball.GetState() == ESliotarState::Pass && Ball.GetLauncher() == Passer)
				{
					const FVector V = Ball.GetFlightVelocity();
					(bLob ? LobAngles : PassAngles).Add(LaunchAngleDeg(V));
					(bLob ? LobFlat : PassFlat).Add(PlanarSpeed(V));
					At = Now;
					Phase = 5;
				}
				else if (Now - At > LaunchTimeoutSec)
				{
					Next(TEXT("no pass left the hurley"));
				}
				break;
			case 5:
				if (bLob && PC->GetPawn() != Passer && Ball.GetCarrier() != Receiver)
				{
					++Switched;
				}
				if (Ball.GetActorLocation().Z < 300.0)
				{
					const double Gap = FVector::Dist(Ball.GetActorLocation(), Receiver->GetActorLocation() + FVector(0.0, 0.0, 26.0));
					if (Gap < ClosestCm)
					{
						ClosestCm = Gap;
						ClosestNote = FString::Printf(TEXT("ball %s, receiver %s v %.0f, t %.2f"), *Ball.GetActorLocation().ToCompactString(),
							*Receiver->GetActorLocation().ToCompactString(), Receiver->GetVelocity().Size2D(), Now - At);
					}
				}
				if (Ball.GetCarrier() == Receiver)
				{
					(bLob ? LobCaught : PassCaught) += 1;
					Next(TEXT("caught"));
				}
				else if (Ball.GetCarrier() || Ball.GetState() != ESliotarState::Pass || Mode->IsPlayStopped() || Now - At > FlightTimeoutSec)
				{
					Next(*FString::Printf(TEXT("not caught (state %d, carrier %d, closest %.0f cm: %s)"), static_cast<int32>(Ball.GetState()),
						Ball.GetCarrier() ? Ball.GetCarrier()->GetShirtNumber() : -1, ClosestCm, *ClosestNote));
				}
				break;
			default:
				break;
			}
			if (Trial < Trials)
			{
				return false;
			}
			const auto Mean = [](const TArray<double>& Values)
			{
				double Sum = 0.0;
				for (const double Value : Values) { Sum += Value; }
				return Values.IsEmpty() ? 0.0 : Sum / Values.Num();
			};
			double MinLob = 90.0;
			double MaxLob = -90.0;
			for (const double Angle : LobAngles)
			{
				MinLob = FMath::Min(MinLob, Angle);
				MaxLob = FMath::Max(MaxLob, Angle);
			}
			UE_LOG(LogTemp, Display, TEXT("[PT5] LobInWorld: LB + A %d launched at %.1f-%.1f deg, %.2f m/s flat, %d caught; A %d launched at %.1f deg, %.2f m/s flat, %d caught; LB release switched %d times"),
				LobAngles.Num(), MinLob, MaxLob, Mean(LobFlat) / 100.0, LobCaught, PassAngles.Num(), Mean(PassAngles), Mean(PassFlat) / 100.0,
				PassCaught, Switched);
			Test.TestEqual(TEXT("Every LB + A lob and A pass left the hurley"), LobAngles.Num() + PassAngles.Num(), Trials);
			Test.TestTrue(FString::Printf(TEXT("LB + A launches at 40-55 degrees (%.1f-%.1f)"), MinLob, MaxLob),
				!LobAngles.IsEmpty() && MinLob >= 39.5 && MaxLob <= 55.5);
			Test.TestTrue(FString::Printf(TEXT("The lob is slower across the ground than the A pass (%.2f vs %.2f m/s)"), Mean(LobFlat) / 100.0, Mean(PassFlat) / 100.0),
				!LobFlat.IsEmpty() && Mean(LobFlat) < Mean(PassFlat));
			Test.TestTrue(FString::Printf(TEXT("The open-space lob drops onto the receiver (%d of %d)"), LobCaught, Trials / 2), LobCaught >= Trials / 2 - 1);
			Test.TestEqual(TEXT("Releasing LB after LB + A does not switch hurlers"), Switched, 0);
			return true;
		}

	private:
		void Next(const TCHAR* Outcome)
		{
			UE_LOG(LogTemp, Display, TEXT("[PT5] LobInWorld pass %d (%s): %s"), Trial, Trial < Trials / 2 ? TEXT("LB + A") : TEXT("A"), Outcome);
			ClosestCm = 1.e9;
			ClosestNote.Reset();
			++Trial;
			Phase = 0;
		}

		static constexpr int32 Trials = 6;
		static constexpr double LbHoldSec = .10;
		int32 Phase = 0;
		int32 Trial = 0;
		int32 Switched = 0;
		int32 LobCaught = 0;
		int32 PassCaught = 0;
		double At = 0.0;
		TArray<double> LobAngles;
		TArray<double> PassAngles;
		TArray<double> LobFlat;
		TArray<double> PassFlat;
		double ClosestCm = 1.e9;
		FString ClosestNote;
	};

	/** The bindings Phase 5 shares: Y off the ball (no longer a shoulder after Phase 6), LB taps switch, LB held through B goes for goal. */
	class FCheckPassInputMap final : public FPassWorldSequence
	{
	public:
		FCheckPassInputMap(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FPassWorldSequence(InTest, InController, 90.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Input map test timed out at step %d."), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Human = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Mate = Mode->GetMatchTeam(true)[10];
			AHurlingPlayer* RivalCarrier = Mode->GetMatchTeam(false)[9];
			switch (Step)
			{
			case 0:
				if (ResetForTrial(*PC, *Mode, Now))
				{
					// Y off the ball: side-on to a rival carrier, well inside shoulder reach.
					const FVector Where(-1500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
					const FVector RivalAt = Where + FVector(0.0, ShoulderGapCm, 0.0);
					ClearField(*Mode, {Human, RivalCarrier});
					PC->SelectHurler(*Human, false);
					Human->ResetAt(Facing(Where, RivalAt));
					RivalCarrier->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), RivalAt));
					Ball.GiveTo(*RivalCarrier);
					ContactsBefore = Mode->GetContest().Shoulders + Mode->GetContest().Nudges + Mode->GetContest().Tackles;
					Phase = Now;
					Step = 1;
				}
				break;
			case 1:
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Pressed);
				Step = 2;
				break;
			case 2:
				SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Released);
				Phase = Now;
				Step = 3;
				break;
			case 3:
				if (Now - Phase >= .45)
				{
					const int32 Contacts = Mode->GetContest().Shoulders + Mode->GetContest().Nudges + Mode->GetContest().Tackles;
					UE_LOG(LogTemp, Display, TEXT("[PT5] InputMap: Y off the ball made %d shoulder contact(s)"), Contacts - ContactsBefore);
					// Phase 6 moved the shoulder to B: Y is only ever the through ball (HurlingGame.PT.Tackle.InputMap covers B).
					Test.TestEqual(TEXT("Y without the sliotar no longer shoulders (Phase 6: the shoulder is B)"), Contacts - ContactsBefore, 0);
					Step = 4;
				}
				break;
			case 4:
				if (ResetForTrial(*PC, *Mode, Now))
				{
					// LB tap off the ball, with a loose sliotar beside a teammate.
					ClearField(*Mode, {Human, Mate});
					PC->SelectHurler(*Human, false);
					Human->ResetAt(FTransform(FVector(-2500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
					Mate->ResetAt(FTransform(FVector(-1000.0, 500.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
					Ball.PlaceLoose(FVector(-1000.0, 260.0, HurlingPractice::BallRadius));
					Phase = Now;
					Step = 5;
				}
				break;
			case 5:
				if (Now - Phase >= .25)
				{
					SendPassInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
					Phase = Now;
					Step = 6;
				}
				break;
			case 6:
				if (Now - Phase >= .06)
				{
					SendPassInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
					Phase = Now;
					Step = 7;
				}
				break;
			case 7:
				if (PC->GetPawn() != Human || Now - Phase > .5)
				{
					UE_LOG(LogTemp, Display, TEXT("[PT5] InputMap: LB tap switched to #%d"), Cast<AHurlingPlayer>(PC->GetPawn()) ? Cast<AHurlingPlayer>(PC->GetPawn())->GetShirtNumber() : -1);
					Test.TestTrue(TEXT("Tapping LB off the ball still switches hurlers"), PC->GetPawn() == Mate);
					Step = 8;
				}
				break;
			case 8:
			case 13:
				if (ResetForTrial(*PC, *Mode, Now))
				{
					// LB held through the B release goes for goal; B alone is a point attempt.
					const FVector Mark(HurlingPractice::GoalLine - 2000.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
					ClearField(*Mode, {Human});
					PC->SelectHurler(*Human, false);
					Human->ResetAt(FTransform(Mark));
					Ball.GiveTo(*Human);
					ShotsBefore = Ball.GetLastShot().Number;
					Phase = Now;
					Step += 1;
				}
				break;
			case 9:
			case 14:
				if (Now - Phase >= SettleSec)
				{
					if (Step == 9)
					{
						SendPassInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
					}
					SendPassInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					Phase = Now;
					Step += 1;
				}
				break;
			case 10:
			case 15:
				if (Now - Phase >= .30)
				{
					SendPassInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
					Phase = Now;
					Step += 1;
				}
				break;
			case 11:
			case 16:
				if (Ball.GetLastShot().Number > ShotsBefore)
				{
					SendPassInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
					const bool bGoal = Ball.GetLastShot().bGoalAttempt;
					if (Step == 11)
					{
						UE_LOG(LogTemp, Display, TEXT("[PT5] InputMap: LB + B struck a %s attempt"), bGoal ? TEXT("goal") : TEXT("point"));
						Test.TestTrue(TEXT("LB held through the B release still goes for goal"), bGoal);
						Step = 13;
					}
					else
					{
						Test.TestFalse(TEXT("B alone is still a point attempt"), bGoal);
						return true;
					}
				}
				else if (Now - Phase > 2.0)
				{
					Test.AddError(TEXT("The charged strike never left the hurley."));
					return true;
				}
				break;
			default:
				break;
			}
			return false;
		}

	private:
		static constexpr double ShoulderGapCm = 75.0;
		int32 Step = 0;
		double Phase = 0.0;
		int32 ContactsBefore = 0;
		int32 ShotsBefore = 0;
	};

	/** The assist setting from the console and from the pause menu, read back from where the through ball goes. */
	class FCheckAssistSetting final : public FPassWorldSequence
	{
	public:
		FCheckAssistSetting(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FPassWorldSequence(InTest, InController, 120.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Assist setting test timed out at pass %d."), Pass));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Passer = Mode->GetMatchTeam(true)[9];
			AHurlingPlayer* Receiver = Mode->GetMatchTeam(true)[10];
			const FVector Spot = PasserMark + OutletOffset;
			// The stick points 35 degrees off the teammate, inside the through-ball lock.
			const FVector Stick = (Spot - PasserMark).GetSafeNormal2D().RotateAngleAxis(StickOffsetDeg, FVector::UpVector);
			switch (Phase)
			{
			case 0:
				if (Pass == 0)
				{
					GEngine->Exec(PC->GetWorld(), TEXT("hurl.Pass.Assist manual"));
				}
				else if (Pass == 1)
				{
					// From Manual, one Y in the pause menu cycles round to Assisted.
					PC->SetPause(true);
					SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Pressed);
					SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Released);
				}
				Phase = 1;
				break;
			case 1:
				if (PC->IsPaused())
				{
					PC->SetPause(false);
				}
				if (ResetForTrial(*PC, *Mode, Now))
				{
					ClearField(*Mode, {Passer, Receiver});
					PC->SelectHurler(*Passer, false);
					Passer->ResetAt(FTransform(Stick.Rotation(), PasserMark));
					Ball.GiveTo(*Passer);
					Receiver->ResetAt(Facing(Spot, PasserMark));
					Mode->SeedMatchAIRng(static_cast<int32>(FCrc::MemCrc32(&Pass, sizeof(Pass), 57000)));
					At = Now;
					Phase = 2;
				}
				break;
			case 2:
				if (Now - At >= SettleSec)
				{
					SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Pressed);
					At = Now;
					Phase = 3;
				}
				break;
			case 3:
				if (Now - At >= HoldSec)
				{
					SendPassInput(*PC, EKeys::Gamepad_FaceButton_Top, IE_Released);
					At = Now;
					Phase = 4;
				}
				break;
			case 4:
				if (Ball.GetState() == ESliotarState::Pass && Ball.GetLauncher() == Passer)
				{
					Azimuths[Pass] = FMath::FindDeltaAngleDegrees(AzimuthDeg(Stick), AzimuthDeg(Ball.GetFlightVelocity()));
					UE_LOG(LogTemp, Display, TEXT("[PT5] AssistSetting pass %d (%s): launched %.1f deg off the stick (teammate %.1f deg off)"),
						Pass, Pass == 0 ? TEXT("console: manual") : TEXT("pause menu Y: assisted"), Azimuths[Pass], -StickOffsetDeg);
					++Pass;
					Phase = 0;
				}
				else if (Now - At > LaunchTimeoutSec)
				{
					UE_LOG(LogTemp, Display, TEXT("[PT5] AssistSetting pass %d: no pass left the hurley"), Pass);
					++Pass;
					Phase = 0;
				}
				break;
			default:
				break;
			}
			if (Pass < 2)
			{
				return false;
			}
			Test.TestTrue(FString::Printf(TEXT("hurl.Pass.Assist manual: the through ball follows the stick (%.1f deg off)"), Azimuths[0]),
				FMath::Abs(Azimuths[0]) < 12.0);
			Test.TestTrue(FString::Printf(TEXT("Y in the pause menu cycles Manual to Assisted: the through ball locks onto the teammate (%.1f deg off the stick)"), Azimuths[1]),
				Azimuths[1] < -15.0 && Azimuths[1] > -StickOffsetDeg - 20.0);
			return true;
		}

	private:
		static constexpr double StickOffsetDeg = 35.0;
		static constexpr double HoldSec = .40;
		int32 Phase = 0;
		int32 Pass = 0;
		double At = 0.0;
		double Azimuths[2] = {999.0, 999.0};
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_ThroughBallInStride, "HurlingGame.PT.Pass.ThroughBallInStride",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_ThroughBallInStride::RunTest(const FString&)
{
	if (auto* PC = HurlPassPTWorld::PreparePassWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlPassPTWorld::FCheckThroughBallInStride(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_LobInWorld, "HurlingGame.PT.Pass.LobInWorld",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_LobInWorld::RunTest(const FString&)
{
	if (auto* PC = HurlPassPTWorld::PreparePassWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlPassPTWorld::FCheckLobInWorld(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_InputMap, "HurlingGame.PT.Pass.InputMap",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_InputMap::RunTest(const FString&)
{
	if (auto* PC = HurlPassPTWorld::PreparePassWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlPassPTWorld::FCheckPassInputMap(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_AssistSetting, "HurlingGame.PT.Pass.AssistSetting",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_AssistSetting::RunTest(const FString&)
{
	if (auto* PC = HurlPassPTWorld::PreparePassWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlPassPTWorld::FCheckAssistSetting(*this, *PC));
		return true;
	}
	return false;
}

#endif
