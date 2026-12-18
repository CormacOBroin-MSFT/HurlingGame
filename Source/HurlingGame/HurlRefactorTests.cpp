#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "SliotarStateComponent.h"

// Refactor RF1: the strike release is gameplay, the mode ticks before the hurlers, and the two ball states agree.

namespace HurlRFTests
{
	constexpr double RFTestReleaseBudgetSec = 2.0;
	constexpr float RFTestShotPower = .2f;
	constexpr double RFTestHandPassGapCm = 600.0;

	AHurlingPracticeController* PrepareRFWorld(FAutomationTestBase& Test, EPracticeDrill Drill)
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
					Mode->SetDrill(*Controller, Drill);
					Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
					return Controller;
				}
			}
		}
		Test.AddError(TEXT("Run this refactor test in the game's standalone client."));
		return nullptr;
	}

	void SendRFInput(APlayerController& Controller, const FKey& Key, EInputEvent Event)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Pressed ? 1.f : 0.f, false, FPlatformTime::Cycles64()));
	}

	void ClearRFArea(AHurlingPracticeMode& Mode, const AHurlingPlayer* KeepA, const AHurlingPlayer* KeepB)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && Other != KeepA && Other != KeepB)
				{
					Other->ResetAt(FTransform(FVector(4200 + 150 * (Index++ % 16), bHome ? 3500 : -3500,
						HurlingPractice::CapsuleHalfHeight + 2.0)));
				}
			}
		}
	}

	/** Strikes with every skeletal mesh on the striker frozen, so no bone-finalized callback can ever fire. */
	class FCheckReleaseWithoutPose final : public IAutomationLatentCommand
	{
	public:
		FCheckReleaseWithoutPose(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 40.0)
		{
		}

		~FCheckReleaseWithoutPose() override
		{
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendRFInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
			}
			for (const TWeakObjectPtr<USkeletalMeshComponent>& Mesh : Frozen)
			{
				if (Mesh.IsValid())
				{
					Mesh->SetComponentTickEnabled(true);
				}
			}
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Captain = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Captain || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("The release test timed out."));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);
			switch (Phase)
			{
			case 0:
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				if (!Mate.IsValid())
				{
					for (AHurlingPlayer* Candidate : Mode->GetMatchTeam(Captain->IsHome()))
					{
						if (IsValid(Candidate) && Candidate != Captain && !Candidate->IsKeeper())
						{
							Mate = Candidate;
							break;
						}
					}
					if (!Mate.IsValid())
					{
						Test.AddError(TEXT("No teammate to receive the hand pass."));
						return true;
					}
					TArray<USkeletalMeshComponent*> Meshes;
					Captain->GetComponents<USkeletalMeshComponent>(Meshes);
					for (USkeletalMeshComponent* Mesh : Meshes)
					{
						Mesh->SetComponentTickEnabled(false);
						Frozen.Add(Mesh);
					}
					Test.TestTrue(TEXT("The striker's skeletal meshes are frozen"), !Frozen.IsEmpty());
				}
				{
					ClearRFArea(*Mode, Captain, Mate.Get());
					const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
					Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
					Mate->ResetAt(FTransform(Attack.Rotation(), Mark + Attack * RFTestHandPassGapCm));
					Ball.GiveTo(*Captain);
				}
				bSawPopUp = false;
				At = Now;
				Phase = 1;
				break;
			case 1:
				if (Now - At < .35)
				{
					return false;
				}
				ShotsBefore = Ball.GetLastShot().Number;
				if (Case == 0)
				{
					Test.TestTrue(TEXT("The hurley strike is accepted"), Captain->TryAIShot(Attack, RFTestShotPower, false));
				}
				else if (Case == 1)
				{
					SendRFInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
				}
				else
				{
					Test.TestTrue(TEXT("The hand pass is accepted"), Captain->TryAIPassTo(*Mate));
				}
				At = Now;
				Phase = Case == 1 ? 2 : 3;
				break;
			case 2:
				// Off the solo: the strike is queued while the sliotar is balanced on the bas, so it pops up first.
				if (Now - At < .7)
				{
					return false;
				}
				Test.TestTrue(TEXT("The striker is soloing before the pop-up strike"), Captain->IsSoloing());
				Test.TestTrue(TEXT("The pop-up strike is accepted"), Captain->TryAIShot(Attack, RFTestShotPower, false));
				SendRFInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
				At = Now;
				Phase = 3;
				break;
			case 3:
			{
				bSawPopUp |= Captain->IsStrikingOffHurley();
				const bool bLaunched = Ball.GetLauncher() == Captain
					&& (Ball.GetState() == ESliotarState::Shot || Ball.GetState() == ESliotarState::Pass);
				if (!bLaunched && Now - At < RFTestReleaseBudgetSec)
				{
					return false;
				}
				static const TCHAR* const Names[] = {TEXT("hurley strike"), TEXT("pop-up strike off the solo"), TEXT("hand pass")};
				Test.TestTrue(FString::Printf(TEXT("The %s leaves the hurler with no bone callback (%.2f s)"), Names[Case], Now - At), bLaunched);
				if (Case == 0)
				{
					Test.TestTrue(TEXT("The hurley strike is a shot"), Ball.GetLastShot().Number == ShotsBefore + 1);
				}
				else if (Case == 1)
				{
					Test.TestTrue(TEXT("The shot came off the hurley after a pop-up"), bSawPopUp && Ball.GetLastShot().Number == ShotsBefore + 1);
				}
				else
				{
					Test.TestTrue(TEXT("The pass was a hand pass"), Ball.WasHandPassed() && Ball.GetState() == ESliotarState::Pass);
				}
				if (++Case == 3)
				{
					return true;
				}
				Phase = 0;
				break;
			}
			default:
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPlayer> Mate;
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> Frozen;
		const double Deadline;
		double At = 0.0;
		int32 Phase = 0;
		int32 Case = 0;
		int32 ShotsBefore = 0;
		bool bSawPopUp = false;
	};

	class FCheckModeTicksFirst final : public IAutomationLatentCommand
	{
	public:
		FCheckModeTicksFirst(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Start(FPlatformTime::Seconds())
		{
		}

		bool Update() override
		{
			if (FPlatformTime::Seconds() - Start < .5)
			{
				return false;
			}
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Test.TestNotNull(TEXT("The practice mode is running"), Mode))
			{
				return true;
			}
			const AHurlingPlayer* Captain = Cast<AHurlingPlayer>(PC->GetPawn());
			int32 Pawns = 0;
			int32 Ordered = 0;
			bool bCaptainOrdered = false;
			for (TActorIterator<AHurlingPlayer> It(PC->GetWorld()); It; ++It)
			{
				AHurlingPlayer* Player = *It;
				++Pawns;
				const bool bAfterMode = Player->PrimaryActorTick.GetPrerequisites().ContainsByPredicate(
					[Mode](const FTickPrerequisite& Prerequisite)
					{
						return Prerequisite.PrerequisiteObject.Get() == Mode && Prerequisite.Get() == &Mode->PrimaryActorTick;
					});
				Ordered += bAfterMode ? 1 : 0;
				bCaptainOrdered |= bAfterMode && Player == Captain;
			}
			Test.TestTrue(FString::Printf(TEXT("The match has the captain and spawned hurlers (%d)"), Pawns), Captain && Pawns > 1);
			Test.TestTrue(TEXT("The captain ticks after the mode"), bCaptainOrdered);
			Test.TestEqual(TEXT("Every hurler ticks after the mode"), Ordered, Pawns);
			return true;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Start;
	};

	/** Walks the ball through every gameplay transition and checks the documented ESliotarState/ESliotarAuthState pairs. */
	class FCheckBallStateMapping final : public IAutomationLatentCommand
	{
	public:
		FCheckBallStateMapping(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 15.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("The ball state test timed out."));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			USliotarStateComponent* Auth = Ball.GetStateComponent();
			if (!Test.TestNotNull(TEXT("The sliotar has its state component"), Auth))
			{
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Mark(0.0, 2000.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			const FVector Away(2500.0, -1500.0, 60.0);
			const auto Expect = [&](const TCHAR* Step, ESliotarState Gameplay, std::initializer_list<ESliotarAuthState> Allowed)
			{
				const ESliotarAuthState Actual = Auth->GetBallState();
				bool bAllowed = false;
				for (const ESliotarAuthState State : Allowed)
				{
					bAllowed |= State == Actual;
				}
				Test.TestTrue(FString::Printf(TEXT("%s: gameplay %d (want %d), auth %s"), Step, static_cast<int32>(Ball.GetState()),
					static_cast<int32>(Gameplay), USliotarStateComponent::GetBallStateName(Actual)),
					Ball.GetState() == Gameplay && bAllowed);
			};
			using EAuth = ESliotarAuthState;
			switch (Phase)
			{
			case 0:
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				Player->ResetAt(FTransform(Mark));
				Ball.GiveTo(*Player);
				Expect(TEXT("Catch into the hand"), ESliotarState::Carried, {EAuth::InHand});
				Ball.MoveWithCarrier(*Player, true);
				Expect(TEXT("Solo on the hurley"), ESliotarState::Solo, {EAuth::OnHurley});
				Ball.MoveWithCarrier(*Player, false);
				Expect(TEXT("Solo back to the hand"), ESliotarState::Carried, {EAuth::InHand});
				Ball.Pass(FVector(900.0, 0.0, 300.0));
				Expect(TEXT("Pass"), ESliotarState::Pass, {EAuth::InFlight});
				Ball.GiveTo(*Player);
				Expect(TEXT("Pass caught"), ESliotarState::Carried, {EAuth::InHand});
				Ball.Strike(FVector(2000.0, 0.0, 800.0), .5f, false);
				Expect(TEXT("Strike"), ESliotarState::Shot, {EAuth::InFlight});
				Ball.ParryShot(Away, FVector(0.0, 600.0, 300.0));
				Expect(TEXT("Parried rebound"), ESliotarState::Loose, {EAuth::InFlight});
				At = Now;
				Phase = 1;
				break;
			case 1:
				if (Now - At < AHurlingSliotar::ThirdPartyPickupDelay + .05)
				{
					return false;
				}
				Test.TestTrue(TEXT("The parried rebound is collectable while the camera still tracks its flight"), Ball.CanCollect(*Player));
				Ball.KnockLoose(Away, FVector::ZeroVector);
				Expect(TEXT("Knocked loose on the ground"), ESliotarState::Loose, {EAuth::Loose, EAuth::Contested});
				Auth->NotifyDeadBall(HurlingMatch::ERestart::Free, Mark, Player->IsHome(), Player);
				Ball.GiveTo(*Player);
				Expect(TEXT("Set-piece taker holds the dead ball"), ESliotarState::Carried, {EAuth::DeadBall});
				Ball.MoveWithCarrier(*Player, true);
				Expect(TEXT("Dead ball on the hurley"), ESliotarState::Solo, {EAuth::DeadBall});
				Ball.MoveWithCarrier(*Player, false);
				Ball.Strike(FVector(2000.0, 0.0, 800.0), .5f, false);
				Expect(TEXT("Free struck"), ESliotarState::Shot, {EAuth::InFlight});
				Auth->NotifyScore(false, Player->AttackEnd());
				Expect(TEXT("Scored while the flight carries on"), ESliotarState::Shot, {EAuth::Scored});
				Ball.GiveTo(*Player);
				Expect(TEXT("Back in hand after the score"), ESliotarState::Carried, {EAuth::InHand});
				Ball.Pass(FVector(0.0, 0.0, -500.0));
				Ball.SetActorLocation(Away - FVector(0.0, 0.0, 400.0), false, nullptr, ETeleportType::TeleportPhysics);
				At = Now;
				Phase = 2;
				break;
			case 2:
				if (Ball.GetState() == ESliotarState::Pass && Now - At < 1.0)
				{
					return false;
				}
				Expect(TEXT("Out of bounds below the pitch"), ESliotarState::Loose, {EAuth::Loose, EAuth::Contested});
				Player->ResetAt(FTransform(Mark));
				Ball.GiveTo(*Player);
				return true;
			default:
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		double At = 0.0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_BallReleaseNotFromAnimCallback, "HurlingGame.RF.BallRelease.NotFromAnimCallback",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_BallReleaseNotFromAnimCallback::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckReleaseWithoutPose(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_TickOrderModeBeforePawns, "HurlingGame.RF.TickOrder.ModeBeforePawns",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_TickOrderModeBeforePawns::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckModeTicksFirst(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_BallStateConsistency, "HurlingGame.RF.BallState.Consistency",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_BallStateConsistency::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckBallStateMapping(*this, *PC));
		return true;
	}
	return false;
}

#endif
