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
				Send(EKeys::W, IE_Released);
				Send(EKeys::LeftShift, IE_Released);
				Test.AddError(FString::Printf(TEXT("Practice did not advance past phase %d."), Phase));
				return true;
			}

			const double Now = Player->GetWorld()->GetTimeSeconds();
			switch (Phase)
			{
			case 0:
				Test.TestTrue(TEXT("Start with ball in hand"), Ball->GetState() == ESliotarState::Carried);
				Start = Player->GetActorLocation();
				RunAt = Now;
				Send(EKeys::W, IE_Pressed);
				Send(EKeys::LeftShift, IE_Pressed);
				++Phase;
				break;
			case 1:
				if (Now - RunAt >= 0.45)
				{
					Test.TestTrue(TEXT("Sprint moved forward with the ball"), Player->GetActorLocation().X > Start.X + 100);
					Test.TestTrue(TEXT("Sprint exceeds the run pace"), Player->GetVelocity().Size2D() > 700);
					CarryZ = Ball->GetActorLocation().Z;
					Tap(EKeys::SpaceBar);
					++Phase;
				}
				break;
			case 2:
				if (Ball->GetState() == ESliotarState::Solo && Ball->GetSoloAge() >= 0.29f)
				{
					Test.TestTrue(TEXT("Solo rises above the carried ball"), Ball->GetActorLocation().Z > CarryZ + 25);
					Tap(EKeys::LeftMouseButton);
					++Phase;
				}
				break;
			case 3:
				if (Ball->GetState() == ESliotarState::Shot)
				{
					Send(EKeys::W, IE_Released);
					Send(EKeys::LeftShift, IE_Released);
					Test.TestTrue(TEXT("Green timing boosts launch pace"),
						Ball->GetLastShot().bTimed && Ball->GetLastShot().SpeedMetresPerSecond > 30);
					++Phase;
				}
				break;
			case 4:
				if (Ball->GetLastShot().bLanded)
				{
					const FShot& Shot = Ball->GetLastShot();
					Test.TestTrue(TEXT("The timed strike clears the crossbar"), Shot.Result == EResult::Point);
					Test.TestTrue(TEXT("The first bounce records a useful range"), Shot.RangeMetres > 25 && Shot.RangeMetres < 65);
					Test.TestTrue(TEXT("Landing makes the ball loose"), Ball->GetState() == ESliotarState::Loose);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 5:
				if (Ball->GetState() == ESliotarState::Carried)
				{
					Test.TestTrue(TEXT("R returns the player to the mark"),
						FVector::Dist2D(Player->GetActorLocation(), Start) < 10);
					Test.TestEqual(TEXT("R preserves the completed attempt"), Ball->GetLastShot().Number, 1);
					Test.TestTrue(TEXT("R preserves best range"), Ball->GetBestRange() > 25);
					return true;
				}
				break;
			}
			return false;
		}

	private:
		void Send(const FKey& Key, EInputEvent Event) const
		{
			const float Amount = Event == IE_Released ? 0.f : 1.f;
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
		const double Deadline = FPlatformTime::Seconds() + 12.0;
		int32 Phase = 0;
		FVector Start = FVector::ZeroVector;
		double RunAt = 0;
		double CarryZ = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingLoopTest, "Hurling.Practice.RunSoloStrikeReset",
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
