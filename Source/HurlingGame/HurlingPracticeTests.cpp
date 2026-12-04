#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HurlingPlayer.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingCrossingTest, "Hurling.Practice.PostCrossing",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlingCrossingTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	const double Before = GoalLine - 150;
	const double After = GoalLine + 50;
	TestTrue(TEXT("A low shot between the posts is a goal"),
		CrossedPosts(FVector(Before, 60, 127), FVector(After, 30, 97)) == EResult::Goal);
	TestTrue(TEXT("Height at the line, not at the frame endpoint, determines a point"),
		CrossedPosts(FVector(Before, 0, 470), FVector(After, 0, 221)) == EResult::Point);
	TestTrue(TEXT("A shot outside the posts is wide"),
		CrossedPosts(FVector(Before, 390, 350), FVector(After, 340, 380)) == EResult::Wide);
	TestTrue(TEXT("The ball must clear the crossbar"),
		CrossedPosts(FVector(Before, 0, 245), FVector(After, 0, 258)) == EResult::Wide);
	TestTrue(TEXT("Travelling back from behind the posts cannot score"),
		CrossedPosts(FVector(After, 0, 100), FVector(Before, 0, 100)) == EResult::Unresolved);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingAssistTest, "Hurling.Practice.DirectionalAssistance",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlingAssistTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	const FVector Origin = StartTransform().GetLocation();
	TestEqual(TEXT("Up selects the far-side pass gate"), FindPassGate(Origin, ScreenUp), 0);
	TestEqual(TEXT("Down selects the near-side pass gate"), FindPassGate(Origin, -ScreenUp), 1);
	TestEqual(TEXT("A pass behind you is not redirected to a gate"), FindPassGate(Origin, -ScreenRight), INDEX_NONE);
	TestEqual(TEXT("A distant gate does not hijack the pass"), FindPassGate(Origin - ScreenUp * 4000, ScreenUp), INDEX_NONE);
	TestTrue(TEXT("A clearly lateral shot remains lateral"), AimAtPosts(Origin, ScreenUp).Equals(ScreenUp));
	return true;
}

namespace
{
	APlayerController* FindPracticeController()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld() && World->HasBegunPlay())
			{
				APlayerController* PC = World->GetFirstPlayerController();
				if (PC && Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					return PC;
				}
			}
		}
		return nullptr;
	}

	void SendInput(APlayerController& Controller, const FKey& Key, EInputEvent Event, float AnalogValue = 0.f)
	{
		const float Amount = Event == IE_Axis ? AnalogValue : Event == IE_Released ? 0.f : 1.f;
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), Key, Event,
			Amount, false, FPlatformTime::Cycles64()));
	}

	class FPlayPractice : public IAutomationLatentCommand
	{
	public:
		FPlayPractice(FAutomationTestBase& InTest, APlayerController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			APlayerController* PC = Controller.Get();
			const AHurlingPlayer* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			const AHurlingSliotar* Ball = Player ? Player->GetSliotar() : nullptr;
			if (!Test.TestNotNull(TEXT("Practice player owns the scene's sliotar"), Ball))
			{
				return true;
			}
			if (FPlatformTime::Seconds() > Deadline)
			{
				Send(EKeys::D, IE_Released);
				Send(EKeys::W, IE_Released);
				Send(EKeys::LeftShift, IE_Released);
				Send(EKeys::Gamepad_LeftY, IE_Axis, 0.f);
				Send(EKeys::Gamepad_FaceButton_Right, IE_Released);
				Test.AddError(FString::Printf(TEXT("Practice did not advance past phase %d."), Phase));
				return true;
			}

			const double Now = Player->GetWorld()->GetTimeSeconds();
			switch (Phase)
			{
			case 0:
				Test.TestTrue(TEXT("Start with ball in hand"), Ball->GetState() == ESliotarState::Carried);
				Start = Player->GetActorLocation();
				CheckCamera(*PC, *Player);
				PhaseAt = Now;
				Send(EKeys::D, IE_Pressed);
				Send(EKeys::LeftShift, IE_Pressed);
				++Phase;
				break;
			case 1:
				if (Now - PhaseAt >= 0.45)
				{
					Test.TestTrue(TEXT("Right sprints downfield in screen direction"),
						Player->GetActorLocation().X > Start.X + 150 && FMath::Abs(Player->GetActorLocation().Y - Start.Y) < 20);
					Test.TestTrue(TEXT("Sprint exceeds the run pace"), Player->GetVelocity().Size2D() > 700);
					CarryZ = Ball->GetActorLocation().Z;
					Tap(EKeys::SpaceBar);
					++Phase;
				}
				break;
			case 2:
				if (Ball->GetState() == ESliotarState::Solo && Ball->GetActorLocation().Z > CarryZ + 40)
				{
					Send(EKeys::D, IE_Released);
					Send(EKeys::W, IE_Pressed);
					++Phase;
				}
				break;
			case 3:
				if (Ball->GetState() == ESliotarState::Carried)
				{
					Send(EKeys::W, IE_Released);
					Send(EKeys::LeftShift, IE_Released);
					Test.TestTrue(TEXT("Turning upfield during the solo keeps possession"),
						Player->GetActorLocation().Y < Start.Y - 100
						&& FVector::Dist2D(Player->GetActorLocation(), Ball->GetActorLocation()) < 100);
					CheckCamera(*PC, *Player);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 4:
				if (AtMark(*Player, *Ball))
				{
					Tap(EKeys::K);
					++Phase;
				}
				break;
			case 5:
				if (Ball->GetLastShot().Number == 1 && Ball->GetLastShot().bLanded)
				{
					const FShot& Shot = Ball->GetLastShot();
					Test.TestTrue(TEXT("A tap produces a low goal from the mark"), Shot.Result == EResult::Goal && Shot.Power < 0.1f);
					Test.TestTrue(TEXT("The goal has a measured first bounce"), Shot.RangeMetres > 20);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 6:
				if (AtMark(*Player, *Ball))
				{
					PhaseAt = Now;
					Send(EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					++Phase;
				}
				break;
			case 7:
				if (Now - PhaseAt >= 0.73)
				{
					Test.TestTrue(TEXT("Holding shoot charges but does not release the ball"),
						Player->GetShotPower() > 0.95f && Ball->GetLastShot().Number == 1 && Ball->IsInPossession());
					Send(EKeys::Gamepad_FaceButton_Right, IE_Released);
					++Phase;
				}
				break;
			case 8:
				if (Ball->GetLastShot().Number == 2 && Ball->GetLastShot().bLanded)
				{
					const FShot& Shot = Ball->GetLastShot();
					Test.TestTrue(TEXT("A charged strike has more pace and clears the bar"),
						Shot.Result == EResult::Point && Shot.SpeedMetresPerSecond > 30 && Shot.Power > 0.95f);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 9:
				if (AtMark(*Player, *Ball))
				{
					PhaseAt = Now;
					Send(EKeys::W, IE_Pressed);
					++Phase;
				}
				break;
			case 10:
				if (Now - PhaseAt >= 0.14)
				{
					Tap(EKeys::J);
					Send(EKeys::W, IE_Released);
					++Phase;
				}
				break;
			case 11:
				if (Ball->GetLastPass().bLanded)
				{
					Test.TestEqual(TEXT("The up-directed pass lands in the far-side gate"), Ball->GetLastPass().LandedGate, 0);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 12:
				if (AtMark(*Player, *Ball))
				{
					PhaseAt = Now;
					Send(EKeys::Gamepad_LeftY, IE_Axis, -1.f);
					++Phase;
				}
				break;
			case 13:
				if (Now - PhaseAt < 0.14)
				{
					Send(EKeys::Gamepad_LeftY, IE_Axis, -1.f);
				}
				else
				{
					Test.TestTrue(TEXT("Stick down moves toward the near side"), Player->GetActorLocation().Y > Start.Y + 12);
					Tap(EKeys::Gamepad_FaceButton_Bottom);
					Send(EKeys::Gamepad_LeftY, IE_Axis, 0.f);
					++Phase;
				}
				break;
			case 14:
				if (Ball->GetLastPass().Attempts == 2 && Ball->GetLastPass().bLanded)
				{
					Test.TestEqual(TEXT("The stick-directed pass lands in the near-side gate"), Ball->GetLastPass().LandedGate, 1);
					Test.TestEqual(TEXT("R preserves the two successful passes"), Ball->GetLastPass().OnTarget, 2);
					Test.TestEqual(TEXT("Passes do not count as shots"), Ball->GetLastShot().Number, 2);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 15:
				if (AtMark(*Player, *Ball))
				{
					Test.TestTrue(TEXT("R preserves best bounce distance"), Ball->GetBestRange() > 25);
					return true;
				}
				break;
			}
			return false;
		}

	private:
		bool AtMark(const AHurlingPlayer& Player, const AHurlingSliotar& Ball) const
		{
			return Ball.GetState() == ESliotarState::Carried && FVector::Dist2D(Player.GetActorLocation(), Start) < 10;
		}

		void CheckCamera(APlayerController& PC, const AHurlingPlayer& Player) const
		{
			FVector Location;
			FRotator Rotation;
			PC.GetPlayerViewPoint(Location, Rotation);
			Test.TestTrue(TEXT("Camera remains wide and side-on through a turn"),
				FMath::IsNearlyEqual(Rotation.Yaw, -90.0, 3.0) && Rotation.Pitch < -30
				&& Location.Z - Player.GetActorLocation().Z > 1600);
		}

		void Send(const FKey& Key, EInputEvent Event, float AnalogValue = 0.f) const
		{
			SendInput(*Controller, Key, Event, AnalogValue);
		}

		void Tap(const FKey& Key) const
		{
			Send(Key, IE_Pressed);
			Send(Key, IE_Released);
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<APlayerController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 18.0;
		int32 Phase = 0;
		FVector Start = FVector::ZeroVector;
		double PhaseAt = 0;
		double CarryZ = 0;
	};

	class FCheckAnalogMotion : public IAutomationLatentCommand
	{
	public:
		FCheckAnalogMotion(FAutomationTestBase& InTest, APlayerController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			APlayerController* PC = Controller.Get();
			const AHurlingPlayer* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Test.TestNotNull(TEXT("Controller has a practice player"), Player))
			{
				return true;
			}

			static constexpr FInputSample Samples[] = {
				{0.11f, 0.11f, 0.f, 0.3}, // Drift
				{0.33f, 0.33f, 0.f, 0.65}, // Walk
				{1.f, 0.f, 0.f, 0.65}, // Run
				{1.f, 0.f, 0.5f, 0.5}, // Partial trigger
				{1.f, 0.f, 1.f, 0.5}, // Full sprint
				{0.f, 1.f, 1.f, 0.08}, // First instant of a cut
				{0.f, 1.f, 1.f, 0.38}, // Settle into the cut
				{0.f, 0.f, 0.f, 0.5} // Brake
			};

			const double Now = Player->GetWorld()->GetTimeSeconds();
			if (!PhaseAt.IsSet())
			{
				PhaseAt = Now;
			}
			if (Now - *PhaseAt >= Samples[Phase].Duration)
			{
				CheckPhase(*Player);
				PhaseAt = Now;
				++Phase;
				if (Phase == UE_ARRAY_COUNT(Samples))
				{
					SendInput(*PC, EKeys::R, IE_Pressed);
					SendInput(*PC, EKeys::R, IE_Released);
					return true;
				}
			}

			const FInputSample& Sample = Samples[Phase];
			SendInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, Sample.StickX);
			SendInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, Sample.StickY);
			SendInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis, Sample.Trigger);
			return false;
		}

	private:
		struct FInputSample
		{
			float StickX;
			float StickY;
			float Trigger;
			double Duration;
		};

		void CheckPhase(const AHurlingPlayer& Player)
		{
			const FVector Velocity = Player.GetVelocity();
			const double Speed = Velocity.Size2D();
			switch (Phase)
			{
			case 0:
				Test.TestTrue(TEXT("Small diagonal drift does not move the player"), Speed < 2);
				break;
			case 1:
				WalkSpeed = Speed;
				Test.TestTrue(TEXT("A shallow diagonal input walks without snapping to a cardinal axis"),
					Speed > 75 && Speed < 200 && Velocity.X > 40 && FMath::Abs(Velocity.X + Velocity.Y) < 20);
				break;
			case 2:
				RunSpeed = Speed;
				Test.TestTrue(TEXT("Full stick travel is substantially quicker than walking"), RunSpeed > WalkSpeed + 320);
				break;
			case 3:
				PartialSpeed = Speed;
				Test.TestTrue(TEXT("Half trigger adds an intermediate pace"), PartialSpeed > RunSpeed + 45);
				break;
			case 4:
				TopSpeed = Speed;
				Test.TestTrue(TEXT("Full trigger adds more speed than half trigger"), TopSpeed > PartialSpeed + 45);
				break;
			case 5:
				Test.TestTrue(TEXT("A sprint cut keeps momentum while losing speed"),
					Velocity.X > 350 && Velocity.Y < -100 && Speed < TopSpeed - 25);
				Test.TestTrue(TEXT("A sprint cut does not snap body facing"),
					FMath::Abs(FMath::UnwindDegrees(Player.GetActorRotation().Yaw)) < 48);
				break;
			case 6:
				Test.TestTrue(TEXT("The player completes the cut and moves in the new direction"), Velocity.Y < -620);
				BrakeStart = Player.GetActorLocation();
				break;
			case 7:
			{
				const double BrakeDistance = FVector::Dist2D(BrakeStart, Player.GetActorLocation());
				Test.TestTrue(TEXT("Releasing the controls brakes without snapping or skating"), Speed < 10 && BrakeDistance > 40 && BrakeDistance < 170);
				Test.AddInfo(FString::Printf(TEXT("Walk/run/half-trigger/sprint: %.1f / %.1f / %.1f / %.1f cm/s; stopped in %.1f cm."),
					WalkSpeed, RunSpeed, PartialSpeed, TopSpeed, BrakeDistance));
				break;
			}
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<APlayerController> Controller;
		int32 Phase = 0;
		TOptional<double> PhaseAt;
		FVector BrakeStart = FVector::ZeroVector;
		double WalkSpeed = 0;
		double RunSpeed = 0;
		double PartialSpeed = 0;
		double TopSpeed = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingLoopTest, "Hurling.Practice.BroadcastControlLoop",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingLoopTest::RunTest(const FString&)
{
	if (APlayerController* Controller = FindPracticeController())
	{
		ADD_LATENT_AUTOMATION_COMMAND(FPlayPractice(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingAnalogTest, "Hurling.Practice.ControllerPaceAndCut",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingAnalogTest::RunTest(const FString&)
{
	if (APlayerController* Controller = FindPracticeController())
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckAnalogMotion(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

#endif
