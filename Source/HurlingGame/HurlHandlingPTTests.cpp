#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlAITuning.h"
#include "HurlHandlingTuning.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"

// Playtest Fixes Plan, Phase 3: GAA handling rule and the strike from the solo.

namespace
{
	HurlingMatch::ECarryFoul TakeBackIntoHand(HurlingMatch::FCarry& Carry)
	{
		Carry.Advance(0.0, .3f, false);
		return Carry.Advance(0.0, .04f, true);
	}

	void SendHandlingInput(APlayerController& Controller, const FKey& Key, EInputEvent Event)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Pressed ? 1.f : 0.f, false, FPlatformTime::Cycles64()));
	}

	AHurlingPracticeController* PrepareHandlingMatch(FAutomationTestBase& Test)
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
					Mode->SetDrill(*Controller, EPracticeDrill::Match);
					Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
					return Controller;
				}
			}
		}
		Test.AddError(TEXT("Run this handling test in the game's standalone client."));
		return nullptr;
	}

	/** Moves everyone except Keep well away from (-1200, 0) so no one contests the sliotar. */
	void ClearHandlingArea(AHurlingPracticeMode& Mode, const AHurlingPlayer* Keep)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && Other != Keep)
				{
					Other->ResetAt(FTransform(FVector(4200 + 150 * (Index++ % 16), bHome ? 3500 : -3500,
						HurlingPractice::CapsuleHalfHeight + 2.0)));
				}
			}
		}
	}

	class FHandlingLatentBase : public IAutomationLatentCommand
	{
	protected:
		FHandlingLatentBase(FAutomationTestBase& InTest, AHurlingPracticeController& InController, double Budget)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + Budget)
		{
		}

		~FHandlingLatentBase() override
		{
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendHandlingInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
			}
		}

		bool Fail(const TCHAR* What)
		{
			Test.AddError(FString::Printf(TEXT("%s (phase %d)."), What, Phase));
			return true;
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		double At = 0.0;
		int32 Phase = 0;
	};

	/** Swaps the live handling rules for one test and restores them however the test ends. */
	class FScopedHandlingRules
	{
	public:
		explicit FScopedHandlingRules(const FHurlHandlingRules& Override)
			: Tuning(const_cast<UHurlHandlingTuning*>(&UHurlHandlingTuning::GetDefault())), Saved(Tuning->Rules)
		{
			Tuning->Rules = Override;
		}

		~FScopedHandlingRules()
		{
			if (UHurlHandlingTuning* Live = Tuning.Get())
			{
				Live->Rules = Saved;
			}
		}

	private:
		TWeakObjectPtr<UHurlHandlingTuning> Tuning;
		FHurlHandlingRules Saved;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlHandlingPT_ReturnLedger, "HurlingGame.PT.Handling.ReturnLedger",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlHandlingPT_ReturnLedger::RunTest(const FString&)
{
	using namespace HurlingMatch;
	const FHurlHandlingRules Rules;
	FCarry Carry;
	Carry.Begin(EHurlPossessionStart::LiftedFromGround, Rules);
	TestEqual(TEXT("A ground lift allows two hurley-to-hand returns"), Carry.ReturnsLeft(), 2);
	TestTrue(TEXT("The first return after a lift is legal"), TakeBackIntoHand(Carry) == ECarryFoul::None && Carry.ReturnsLeft() == 1);
	TestTrue(TEXT("The second return after a lift is legal"), TakeBackIntoHand(Carry) == ECarryFoul::None && Carry.ReturnsLeft() == 0);
	TestTrue(TEXT("A third return after a lift is a foul"), TakeBackIntoHand(Carry) == ECarryFoul::ThirdCatch);

	Carry.Advance(500.0, 1.f, true);
	Carry.Begin(EHurlPossessionStart::Caught, Rules);
	TestTrue(TEXT("A new possession clears the return ledger and the carry budget"),
		Carry.HandReturnsUsed == 0 && Carry.ReturnsLeft() == 1 && Carry.Fraction() == 0.f
		&& Carry.Advance(0.0, .04f, true) == ECarryFoul::None);
	TestTrue(TEXT("A caught ball allows one return"), TakeBackIntoHand(Carry) == ECarryFoul::None);
	TestTrue(TEXT("A second return after a catch is a foul"), TakeBackIntoHand(Carry) == ECarryFoul::ThirdCatch);

	FHurlHandlingRules StrictLift;
	StrictLift.bLiftCountsAsHandTake = true;
	TestEqual(TEXT("Counting the lift as a hand take leaves one return"),
		StrictLift.AllowedHandReturns(EHurlPossessionStart::LiftedFromGround), 1);
	FHurlHandlingRules ThreeTakes;
	ThreeTakes.MaxHandTakes = 3;
	TestTrue(TEXT("Raising the hand-take limit adds a return to both kinds of possession"),
		ThreeTakes.AllowedHandReturns(EHurlPossessionStart::Caught) == 2
		&& ThreeTakes.AllowedHandReturns(EHurlPossessionStart::LiftedFromGround) == 3);
	FHurlHandlingRules OneTake;
	OneTake.MaxHandTakes = 1;
	Carry.Begin(EHurlPossessionStart::Caught, OneTake);
	TestTrue(TEXT("With one hand take a caught ball cannot come back to the hand"),
		Carry.ReturnsLeft() == 0 && TakeBackIntoHand(Carry) == ECarryFoul::ThirdCatch);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlHandlingPT_SoloStrikeError, "HurlingGame.PT.Handling.SoloStrikeError",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlHandlingPT_SoloStrikeError::RunTest(const FString&)
{
	using namespace HurlingMatch;
	const UHurlHandlingTuning& Handling = UHurlHandlingTuning::GetDefault();
	float Previous = TNumericLimits<float>::Max();
	bool bInBand = true, bFalls = true;
	for (const float Skill : {0.f, .25f, .5f, .75f, 1.f})
	{
		const float Scale = Handling.ComputeSoloStrikeErrorScale(Skill);
		bInBand &= Scale >= 1.2f - UE_KINDA_SMALL_NUMBER && Scale <= 1.3f + UE_KINDA_SMALL_NUMBER;
		bFalls &= Scale <= Previous;
		Previous = Scale;
	}
	TestTrue(TEXT("Striking off the solo adds 20-30% error"), bInBand);
	TestTrue(TEXT("Higher skill reduces the solo-strike penalty"), bFalls
		&& Handling.ComputeSoloStrikeErrorScale(0.f) > Handling.ComputeSoloStrikeErrorScale(1.f));

	const UHurlAITuning& AI = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& Club = AI.GetPreset(EDifficulty::Club);
	for (const bool bHuman : {false, true})
	{
		FHurlPassErrorContext Ctx;
		Ctx.DistanceCm = 4200.f;
		Ctx.NearestOpponentCm = 0.f;
		Ctx.bWeakSide = true;
		Ctx.bIsHuman = bHuman;
		FRandomStream Probe(1);
		TestTrue(TEXT("The pressured, weak-side test strike can mishit"), AI.SamplePassError(Ctx, Club, Probe).MishitChance > 0.f);
		Ctx.bAllowMishit = false;
		FHurlPassErrorContext OffSolo = Ctx;
		OffSolo.SigmaScale = 1.25f;
		bool bScaled = true, bNoMishit = true;
		for (int32 Seed = 0; Seed < 64; ++Seed)
		{
			FRandomStream BaseRng(Seed), SoloRng(Seed);
			const FHurlPassErrorSample Base = AI.SamplePassError(Ctx, Club, BaseRng);
			const FHurlPassErrorSample Solo = AI.SamplePassError(OffSolo, Club, SoloRng);
			bScaled &= FMath::IsNearlyEqual(Solo.DirectionSigmaDeg, 1.25f * Base.DirectionSigmaDeg, 1.e-3f)
				&& FMath::IsNearlyEqual(Solo.PowerSigmaFrac, 1.25f * Base.PowerSigmaFrac, 1.e-4f)
				&& FMath::IsNearlyEqual(Solo.DirectionErrorDeg, 1.25f * Base.DirectionErrorDeg, 1.e-3f)
				&& Base.DirectionSigmaDeg > 0.f;
			bNoMishit &= !Base.bMishit && !Solo.bMishit && Solo.MishitChance == 0.f;
		}
		TestTrue(bHuman ? TEXT("The solo penalty scales a human's assisted error sigmas and draws")
			: TEXT("The solo penalty scales an AI's error sigmas and draws"), bScaled);
		TestTrue(TEXT("A strike off the solo never rolls the pass mishit table"), bNoMishit);
	}
	return true;
}

namespace
{
	class FCheckLiftReturnsAndReset final : public FHandlingLatentBase
	{
	public:
		FCheckLiftReturnsAndReset(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FHandlingLatentBase(InTest, InController, 14.0)
		{
		}

		bool Update() override
		{
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || FPlatformTime::Seconds() > Deadline)
			{
				return Fail(TEXT("Lift handling test timed out"));
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const bool bHeld = Ball.GetCarrier() == Player && Ball.GetState() == ESliotarState::Carried;
			if (Phase == 0 && !Mode->IsPlayStopped())
			{
				ClearHandlingArea(*Mode, Player);
				Player->ResetAt(FTransform(FVector(-1200, 0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball.PlaceLoose(FVector(-1155, 0, HurlingPractice::BallRadius));
				At = Now;
				++Phase;
			}
			else if (Phase == 1 && bHeld)
			{
				Test.TestEqual(TEXT("Lifting the sliotar off the ground allows two returns"), Mode->GetHandReturnsLeft(*Player), 2);
				Phase = 2;
				StartSolo(*PC, Now);
			}
			else if ((Phase == 2 || Phase == 4) && Now - At > 1.0)
			{
				SendHandlingInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
				At = Now;
				++Phase;
			}
			else if ((Phase == 3 || Phase == 5) && Now - At > .55)
			{
				const int32 Expected = Phase == 3 ? 1 : 0;
				Test.TestTrue(FString::Printf(TEXT("Each legal return comes back to the hand without a free (%d left)"), Expected),
					bHeld && !Mode->IsPlayStopped() && Mode->GetHandReturnsLeft(*Player) == Expected);
				if (Phase == 3)
				{
					Phase = 4;
					StartSolo(*PC, Now);
				}
				else
				{
					// The sliotar touches the ground: the next pick-up is a new possession.
					const FVector Feet = Player->GetActorLocation() + Player->GetActorForwardVector().GetSafeNormal2D() * 45.0;
					Ball.PlaceLoose(FVector(Feet.X, Feet.Y, HurlingPractice::BallRadius));
					At = Now;
					++Phase;
				}
			}
			else if (Phase == 6 && bHeld)
			{
				Test.TestTrue(TEXT("A re-lift after the sliotar hits the ground resets the returns"),
					Mode->GetHandReturnsLeft(*Player) == 2 && !Mode->IsPlayStopped());
				return true;
			}
			else if ((Phase == 1 || Phase == 6) && Now - At > 2.5)
			{
				return Fail(TEXT("The hurler did not lift the loose sliotar"));
			}
			return false;
		}

	private:
		void StartSolo(APlayerController& PC, double Now)
		{
			SendHandlingInput(PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
			At = Now;
		}
	};

	class FCheckSoloStrikeOffHurley final : public FHandlingLatentBase
	{
	public:
		FCheckSoloStrikeOffHurley(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FHandlingLatentBase(InTest, InController, 12.0)
		{
		}

		bool Update() override
		{
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || FPlatformTime::Seconds() > Deadline)
			{
				return Fail(TEXT("Solo strike test timed out"));
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			if (Phase == 0 && !Mode->IsPlayStopped())
			{
				ClearHandlingArea(*Mode, Player);
				Player->ResetAt(FTransform(FVector(-1200, 0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball.GiveTo(*Player);
				SendHandlingInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
				At = Now;
				++Phase;
			}
			else if ((Phase == 1 || Phase == 3) && Now - At > 1.0)
			{
				SendHandlingInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
				At = Now;
				++Phase;
			}
			else if (Phase == 2 && Now - At > .55)
			{
				if (!Test.TestTrue(TEXT("The caught ball's one return is spent"), Ball.GetCarrier() == Player
					&& Ball.GetState() == ESliotarState::Carried && Mode->GetHandReturnsLeft(*Player) == 0 && !Mode->IsPlayStopped()))
				{
					return true;
				}
				SendHandlingInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
				At = Now;
				++Phase;
			}
			else if (Phase == 4 && Now - At > .55)
			{
				if (!Test.TestTrue(TEXT("Out of returns, the sliotar stays on the bas after RB is released"),
					Ball.GetCarrier() == Player && Ball.GetState() == ESliotarState::Solo && !Mode->IsPlayStopped()))
				{
					return true;
				}
				ShotsBefore = Ball.GetLastShot().Number;
				SendHandlingInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
				SendHandlingInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				At = Now;
				++Phase;
			}
			else if (Phase == 5)
			{
				bSawCatch |= Ball.GetCarrier() == Player && Ball.GetState() == ESliotarState::Carried;
				bSawPopUp |= Player->IsStrikingOffHurley();
				if (Ball.GetLastShot().Number > ShotsBefore || Mode->IsPlayStopped() || Now - At > 1.0)
				{
					const double Contact = Now - At;
					UE_LOG(LogTemp, Display, TEXT("[PT3] SoloStrikeOffHurley: input to bas contact %.3f s, launch %.2f m/s from %.0f cm"),
						Contact, Ball.GetLastShot().SpeedMetresPerSecond, Ball.GetShotOrigin().Z);
					Test.TestTrue(TEXT("B pops the sliotar up and strikes it off the hurley without a catch or a free"),
						Ball.GetLastShot().Number == ShotsBefore + 1 && Ball.GetLauncher() == Player
						&& bSawPopUp && !bSawCatch && !Mode->IsPlayStopped());
					Test.TestTrue(FString::Printf(TEXT("Input to bas contact is 0.35-0.5 s (%.3f s)"), Contact),
						Contact >= .35 && Contact <= .5);
					return true;
				}
			}
			return false;
		}

	private:
		int32 ShotsBefore = 0;
		bool bSawCatch = false;
		bool bSawPopUp = false;
	};

	class FCheckAIOffHurley final : public FHandlingLatentBase
	{
	public:
		FCheckAIOffHurley(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: FHandlingLatentBase(InTest, InController, 14.0), Rules(OneHandTake())
		{
		}

		bool Update() override
		{
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || FPlatformTime::Seconds() > Deadline)
			{
				return Fail(TEXT("AI solo test timed out"));
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingPlayer* Rival = Carrier.Get();
			if (Phase == 0 && !Mode->IsPlayStopped())
			{
				for (AHurlingPlayer* Candidate : Mode->GetMatchTeam(false))
				{
					if (IsValid(Candidate) && !Candidate->IsKeeper() && Candidate->GetShirtNumber() >= 8)
					{
						Rival = Candidate;
						break;
					}
				}
				if (!Rival)
				{
					return Fail(TEXT("No outfield rival to carry the sliotar"));
				}
				Carrier = Rival;
				int32 Index = 0;
				for (AHurlingPlayer* Home : Mode->GetMatchTeam(true))
				{
					// Behind the carrier, who attacks the home goal at -X.
					Home->ResetAt(FTransform(FVector(5600 + 90 * (Index % 8), Index < 8 ? 3600 : -3600,
						HurlingPractice::CapsuleHalfHeight + 2.0)));
					++Index;
				}
				Rival->ResetAt(FTransform(FRotator(0, 180, 0), FVector(3000, 0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball.GiveTo(*Rival);
				if (!Test.TestTrue(TEXT("The rival starts a solo"), Rival->TrySolo()))
				{
					return true;
				}
				At = Now;
				++Phase;
			}
			else if (Phase == 1 && Rival)
			{
				if (Ball.GetCarrier() == Rival)
				{
					// The solo opens with the sliotar in the hand for the toss; only a return after it leaves counts as a catch.
					bLeftHand |= Ball.GetState() == ESliotarState::Solo;
					bSawCatch |= bLeftHand && Ball.GetState() == ESliotarState::Carried;
					bSawPopUp |= Rival->IsStrikingOffHurley();
					bOutOfReturns |= Mode->GetHandReturnsLeft(*Rival) == 0;
					if (Now - At > UHurlHandlingTuning::GetDefault().AILockedSoloMaxSec + 2.0)
					{
						return Fail(TEXT("The rival kept soloing past its locked-solo limit"));
					}
					return false;
				}
				const ESliotarState State = Ball.GetState();
				Test.TestTrue(TEXT("The rival has no hand returns once its solo starts"), bOutOfReturns);
				Test.TestTrue(TEXT("Out of returns, the AI pops the sliotar up off the hurley"), bSawPopUp);
				Test.TestTrue(TEXT("The sliotar left the hand for the solo"), bLeftHand);
				Test.TestFalse(TEXT("The AI never takes the sliotar back into the hand"), bSawCatch);
				Test.TestFalse(TEXT("The AI does not hand-pass with no returns left"), Ball.WasHandPassed());
				Test.TestTrue(TEXT("The rival launched the sliotar"), Ball.GetLauncher() == Rival);
				Test.TestTrue(FString::Printf(TEXT("The sliotar is struck as a pass or shot (state %d)"), static_cast<int32>(State)),
					State == ESliotarState::Pass || State == ESliotarState::Shot);
				Test.TestFalse(FString::Printf(TEXT("No third-catch free (%s)"), *FString(Mode->GetMatchMessage())),
					FString(Mode->GetMatchMessage()).StartsWith(TEXT("Third catch")));
				return true;
			}
			return false;
		}

	private:
		static FHurlHandlingRules OneHandTake()
		{
			FHurlHandlingRules Override = UHurlHandlingTuning::GetDefault().Rules;
			Override.MaxHandTakes = 1;
			return Override;
		}

		FScopedHandlingRules Rules;
		TWeakObjectPtr<AHurlingPlayer> Carrier;
		bool bLeftHand = false;
		bool bSawCatch = false;
		bool bSawPopUp = false;
		bool bOutOfReturns = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlHandlingPT_LiftReturnsAndReset, "HurlingGame.PT.Handling.LiftReturnsAndReset",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlHandlingPT_LiftReturnsAndReset::RunTest(const FString&)
{
	if (auto* PC = PrepareHandlingMatch(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckLiftReturnsAndReset(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlHandlingPT_SoloStrikeOffHurley, "HurlingGame.PT.Handling.SoloStrikeOffHurley",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlHandlingPT_SoloStrikeOffHurley::RunTest(const FString&)
{
	if (auto* PC = PrepareHandlingMatch(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckSoloStrikeOffHurley(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlHandlingPT_AIOffHurley, "HurlingGame.PT.Handling.AIOffHurley",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlHandlingPT_AIOffHurley::RunTest(const FString&)
{
	if (auto* PC = PrepareHandlingMatch(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckAIOffHurley(*this, *PC));
		return true;
	}
	return false;
}

#endif
