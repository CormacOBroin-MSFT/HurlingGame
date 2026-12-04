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
			const float Amount = Event == IE_Axis ? AnalogValue : Event == IE_Released ? 0.f : 1.f;
			Controller->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), Key, Event,
				Amount, false, FPlatformTime::Cycles64()));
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
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingLoopTest, "Hurling.Practice.BroadcastControlLoop",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingLoopTest::RunTest(const FString&)
{
	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		UWorld* World = Context.World();
		if (World && World->IsGameWorld() && World->HasBegunPlay())
		{
			if (APlayerController* Controller = World->GetFirstPlayerController())
			{
				ADD_LATENT_AUTOMATION_COMMAND(FPlayPractice(*this, *Controller));
				return true;
			}
		}
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

#endif
