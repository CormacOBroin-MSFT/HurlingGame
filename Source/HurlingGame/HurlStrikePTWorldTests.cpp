#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "Misc/Crc.h"

// Playtest Fixes Plan, Phase 4: striking power, range, goals and the keeper, measured in the live Chaos world.
// These tests only drive the game through controller input and public gameplay calls, so they also run unchanged
// on the pre-Phase 4 build to record its behaviour.

namespace
{
	void SendStrikeInput(APlayerController& Controller, const FKey& Key, EInputEvent Event, float Value = 1.f)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Released ? 0.f : Value, false, FPlatformTime::Cycles64()));
	}

	AHurlingPracticeController* PrepareStrikeWorld(FAutomationTestBase& Test, EPracticeDrill Drill)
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
					Mode->SetDrill(*Controller, Drill);
					return Controller;
				}
			}
		}
		Test.AddError(TEXT("Run this striking test in the game's standalone client."));
		return nullptr;
	}

	double LaunchAngleDeg(const FVector& Velocity)
	{
		return FMath::RadiansToDegrees(FMath::Atan2(Velocity.Z, Velocity.Size2D()));
	}

	/** One full-power strike from the hand in solo practice (no aim error), with an optional held right-stick loft. */
	struct FMeasuredStrike
	{
		double ChargeFullSec = -1.0;
		double LaunchSpeedMS = 0.0;
		double LaunchAngleDeg = 0.0;
		double LaunchHeightCm = 0.0;
		double CarryM = 0.0;
		bool bLanded = false;
	};

	class FStrikeSequence : public IAutomationLatentCommand
	{
	protected:
		struct FPlan
		{
			FVector Mark = FVector::ZeroVector;
			float HoldSec = 1.f;
			float StickY = 0.f;
			bool bGoalModifier = false;
			bool bWaitForLanding = true;
		};

		FStrikeSequence(FAutomationTestBase& InTest, AHurlingPracticeController& InController, double Budget)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + Budget)
		{
		}

		~FStrikeSequence() override
		{
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendStrikeInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				SendStrikeInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
				SendStrikeInput(*PC, EKeys::Gamepad_RightY, IE_Axis, 0.f);
			}
		}

		/** Advances the current plan; returns true once its measurement is complete. */
		bool StepStrike(const FPlan& Plan, FMeasuredStrike& Out)
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player)
			{
				return false;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			switch (Step)
			{
			case 0:
				Player->ResetAt(FTransform(FRotator::ZeroRotator, Plan.Mark));
				Ball.GiveTo(*Player);
				At = Now;
				++Step;
				break;
			case 1:
				if (Now - At > .35 && Ball.GetCarrier() == Player)
				{
					ShotsBefore = Ball.GetLastShot().Number;
					if (Plan.bGoalModifier)
					{
						SendStrikeInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
					}
					SendStrikeInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					At = Now;
					++Step;
				}
				break;
			case 2:
				SendStrikeInput(*PC, EKeys::Gamepad_RightY, IE_Axis, Plan.StickY);
				if (Out.ChargeFullSec < 0.0 && Player->GetShotPower() >= .999f)
				{
					Out.ChargeFullSec = Now - At;
				}
				if (Now - At >= Plan.HoldSec)
				{
					SendStrikeInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
					At = Now;
					++Step;
				}
				break;
			case 3:
				SendStrikeInput(*PC, EKeys::Gamepad_RightY, IE_Axis, Plan.StickY);
				if (Ball.GetLastShot().Number > ShotsBefore && Ball.GetState() == ESliotarState::Shot)
				{
					SendStrikeInput(*PC, EKeys::Gamepad_RightY, IE_Axis, 0.f);
					SendStrikeInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
					const FVector Velocity = Ball.GetFlightVelocity();
					Out.LaunchSpeedMS = Ball.GetLastShot().SpeedMetresPerSecond;
					Out.LaunchAngleDeg = LaunchAngleDeg(Velocity);
					Out.LaunchHeightCm = Ball.GetShotOrigin().Z;
					At = Now;
					++Step;
					if (!Plan.bWaitForLanding)
					{
						Step = 0;
						return true;
					}
				}
				else if (Now - At > 2.0)
				{
					Test.AddError(TEXT("The charged strike never left the hurley."));
					Step = 0;
					return true;
				}
				break;
			case 4:
				if (Ball.GetLastShot().bLanded || Now - At > 8.0)
				{
					Out.bLanded = Ball.GetLastShot().bLanded;
					Out.CarryM = Ball.GetLastShot().RangeMetres;
					Step = 0;
					return true;
				}
				break;
			default:
				break;
			}
			return false;
		}

		bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		double At = 0.0;
		int32 Step = 0;
		int32 ShotsBefore = 0;
	};

	/** Strikes behind halfway are aimed along the pitch toward the far posts but land well short of the end line. */
	const FVector LongStrikeMark(-4000.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);

	class FCheckFullStrikeRange final : public FStrikeSequence
	{
	public:
		FCheckFullStrikeRange(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FStrikeSequence(InTest, InController, 30.0)
		{
		}

		bool Update() override
		{
			if (TimedOut())
			{
				Test.AddError(TEXT("Full strike range test timed out."));
				return true;
			}
			FPlan Plan;
			Plan.Mark = LongStrikeMark;
			if (!StepStrike(Plan, Result))
			{
				return false;
			}
			UE_LOG(LogTemp, Display, TEXT("[PT4] FullStrikeRange: charge-to-full %.3f s, launch %.2f m/s at %.1f deg from %.0f cm, carry %.2f m (landed %d)"),
				Result.ChargeFullSec, Result.LaunchSpeedMS, Result.LaunchAngleDeg, Result.LaunchHeightCm, Result.CarryM, Result.bLanded ? 1 : 0);
			Test.TestTrue(TEXT("The full strike lands on the pitch"), Result.bLanded);
			Test.TestTrue(FString::Printf(TEXT("A full, clean, unpressured strike carries 90-100 m in Chaos (%.2f m)"), Result.CarryM),
				Result.CarryM >= 90.0 && Result.CarryM <= 100.0);
			return true;
		}

	private:
		FMeasuredStrike Result;
	};

	class FCheckChargeAndLoft final : public FStrikeSequence
	{
	public:
		FCheckChargeAndLoft(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FStrikeSequence(InTest, InController, 45.0)
		{
		}

		bool Update() override
		{
			if (TimedOut())
			{
				Test.AddError(FString::Printf(TEXT("Charge and loft test timed out at strike %d."), Index));
				return true;
			}
			static constexpr int32 Count = 5;
			FPlan Plans[Count];
			for (int32 I = 0; I < 3; ++I)
			{
				Plans[I].Mark = LongStrikeMark;
				Plans[I].bWaitForLanding = false;
			}
			Plans[1].StickY = 1.f;
			Plans[2].StickY = -1.f;
			const FVector CloseMark(HurlingPractice::GoalLine - 2000.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			Plans[3].Mark = Plans[4].Mark = CloseMark;
			Plans[3].bWaitForLanding = Plans[4].bWaitForLanding = false;
			Plans[4].bGoalModifier = true;
			if (!StepStrike(Plans[Index], Results[Index]))
			{
				return false;
			}
			if (++Index < Count)
			{
				return false;
			}
			const FMeasuredStrike& Neutral = Results[0];
			UE_LOG(LogTemp, Display, TEXT("[PT4] ChargeAndLoft: charge-to-full %.3f s; long strike %.1f deg neutral, %.1f deg RS up, %.1f deg RS down; from 20 m point %.1f deg, goal %.1f deg"),
				Neutral.ChargeFullSec, Neutral.LaunchAngleDeg, Results[1].LaunchAngleDeg, Results[2].LaunchAngleDeg,
				Results[3].LaunchAngleDeg, Results[4].LaunchAngleDeg);
			Test.TestTrue(FString::Printf(TEXT("Charge time to 100%% is 0.6-0.8 s (%.3f s)"), Neutral.ChargeFullSec),
				Neutral.ChargeFullSec >= .6 && Neutral.ChargeFullSec <= .8);
			Test.TestTrue(FString::Printf(TEXT("Right stick up lofts the strike higher (%.1f vs %.1f deg)"),
				Results[1].LaunchAngleDeg, Neutral.LaunchAngleDeg), Results[1].LaunchAngleDeg >= Neutral.LaunchAngleDeg + 4.0);
			Test.TestTrue(FString::Printf(TEXT("Right stick down drives the strike flatter (%.1f vs %.1f deg)"),
				Results[2].LaunchAngleDeg, Neutral.LaunchAngleDeg), Results[2].LaunchAngleDeg <= Neutral.LaunchAngleDeg - 4.0);
			Test.TestTrue(FString::Printf(TEXT("A goal strike launches lower than a point from the same spot (%.1f vs %.1f deg)"),
				Results[4].LaunchAngleDeg, Results[3].LaunchAngleDeg), Results[4].LaunchAngleDeg <= Results[3].LaunchAngleDeg - 5.0);
			return true;
		}

	private:
		FMeasuredStrike Results[5];
		int32 Index = 0;
	};

	/** AI goal attempts from 13 m, central, struck hard, against the live match keeper. */
	class FCheckKeeperInWorld final : public IAutomationLatentCommand
	{
	public:
		FCheckKeeperInWorld(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 240.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("Keeper test timed out after %d shots."), Shots));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const auto& Home = Mode->GetMatchTeam(true);
			const auto& Away = Mode->GetMatchTeam(false);
			if (Home.Num() < 12 || Away.IsEmpty())
			{
				Test.AddError(TEXT("The match squads are missing."));
				return true;
			}
			AHurlingPlayer* Striker = Home[11];
			AHurlingPlayer* Keeper = Away[0];
			if (Phase == 0)
			{
				Mode->ResetDrill(*PC, false);
				At = Now;
				Phase = 1;
			}
			else if (Phase == 1 && !Mode->IsPlayStopped() && Now - At > .2)
			{
				int32 Index = 0;
				for (const bool bHome : {true, false})
				{
					for (AHurlingPlayer* Other : Mode->GetMatchTeam(bHome))
					{
						if (IsValid(Other) && Other != Striker && Other != Keeper && !Other->IsPlayerControlled())
						{
							Other->ResetAt(FTransform(FVector(-5200 + 160 * (Index++ % 20), bHome ? 3600 : -3600,
								HurlingPractice::CapsuleHalfHeight + 2.0)));
						}
						else if (Other && Other->IsPlayerControlled())
						{
							Other->ResetAt(FTransform(FVector(-6000, 0, HurlingPractice::CapsuleHalfHeight + 2.0)));
						}
					}
				}
				Keeper->ResetAt(FTransform(FRotator(0, 180, 0), FVector(HurlingPractice::KeeperLine, 0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Striker->ResetAt(FTransform(FVector(HurlingPractice::GoalLine - 1300, 0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball.GiveTo(*Striker);
				// Consecutive raw seeds give correlated first draws, so hash the shot index into the match stream's seed.
				Mode->SeedMatchAIRng(static_cast<int32>(FCrc::MemCrc32(&Shots, sizeof(Shots), 64000)));
				ShotsBefore = Ball.GetLastShot().Number;
				if (!Striker->TryAIShot(FVector::ForwardVector, .9f, true))
				{
					Test.AddError(TEXT("The striker could not take the shot."));
					return true;
				}
				At = Now;
				Phase = 2;
			}
			else if (Phase == 2)
			{
				const HurlingPractice::FShot& Shot = Ball.GetLastShot();
				const bool bStruck = Shot.Number > ShotsBefore;
				const bool bDone = bStruck && (Shot.Result == HurlingPractice::EResult::Goal || Shot.Result == HurlingPractice::EResult::Saved
					|| Mode->GetMatchRestart() != HurlingMatch::ERestart::None || Now - At > 2.5);
				if (bDone)
				{
					Goals += Shot.Result == HurlingPractice::EResult::Goal ? 1 : 0;
					Saves += Shot.Result == HurlingPractice::EResult::Saved ? 1 : 0;
					if (++Shots >= ShotCount)
					{
						const double Rate = 100.0 * Goals / ShotCount;
						UE_LOG(LogTemp, Display, TEXT("[PT4] KeeperInWorld: %d shots from 13 m central at 90%% power, %d goals (%.1f%%), %d saves, %d other"),
							ShotCount, Goals, Rate, Saves, ShotCount - Goals - Saves);
						Test.TestTrue(FString::Printf(TEXT("Live 13 m central hard shots beat the Club keeper about half the time (%.1f%%)"), Rate),
							Rate >= 35.0 && Rate <= 80.0);
						Test.TestTrue(FString::Printf(TEXT("The live keeper still makes saves (%d)"), Saves), Saves >= ShotCount / 8);
						return true;
					}
					Phase = 0;
				}
				else if (!bStruck && Now - At > 2.0)
				{
					Test.AddError(TEXT("The queued goal attempt was never struck."));
					return true;
				}
			}
			return false;
		}

	private:
		static constexpr int32 ShotCount = 40;
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		double At = 0.0;
		int32 Phase = 0;
		int32 Shots = 0;
		int32 Goals = 0;
		int32 Saves = 0;
		int32 ShotsBefore = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlStrikePT_FullStrikeRange, "HurlingGame.PT.Strike.FullStrikeRange",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlStrikePT_FullStrikeRange::RunTest(const FString&)
{
	if (auto* PC = PrepareStrikeWorld(*this, EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckFullStrikeRange(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlStrikePT_ChargeAndLoft, "HurlingGame.PT.Strike.ChargeAndLoft",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlStrikePT_ChargeAndLoft::RunTest(const FString&)
{
	if (auto* PC = PrepareStrikeWorld(*this, EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckChargeAndLoft(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlStrikePT_KeeperInWorld, "HurlingGame.PT.Strike.KeeperInWorld",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlStrikePT_KeeperInWorld::RunTest(const FString&)
{
	if (auto* PC = PrepareStrikeWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckKeeperInWorld(*this, *PC));
		return true;
	}
	return false;
}

#endif
