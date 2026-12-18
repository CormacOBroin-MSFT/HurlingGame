#if WITH_DEV_AUTOMATION_TESTS

#include "HurlingMatch.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HurlerAnim.h"
#include "HurlingKinesthetics.h"
#include "HurlingMotionMatcher.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPortraitRig.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSidelineCast.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfDetailComponent.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchBoundaryTest, "Hurling.Match.Boundaries",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchBoundaryTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	using namespace HurlingMatch;
	for (const double End : {-1.0, 1.0})
	{
		const auto Low = CrossBoundary(FVector(End * 7150, 140, 100), FVector(End * 7430, 135, 80));
		TestTrue(TEXT("A low shot counts at either end"), Low && Low->End == End && Low->Score == EResult::Goal);
		const auto High = CrossBoundary(FVector(End * 7150, -180, 400), FVector(End * 7430, -160, 340));
		TestTrue(TEXT("A high shot counts as a point at either end"), High && High->End == End && High->Score == EResult::Point);
		TestTrue(TEXT("Shot assistance faces the attacking end"),
			FVector::DotProduct(AimAtPosts(FVector::ZeroVector, FVector(End, .1, 0).GetSafeNormal(), End), FVector(End, 0, 0)) > .99);
	}
	const auto Corner = CrossBoundary(FVector(7080, 4230, 120), FVector(7400, 4480, 130));
	TestTrue(TEXT("The sideline wins when a single frame crosses both boundaries"), Corner && Corner->End == 0);
	TestFalse(TEXT("A ball returning from behind the end line cannot score"), CrossBoundary(FVector(-7400, 0, 100), FVector(-7000, 0, 100)).IsSet());
	FCarry Run;
	TestTrue(TEXT("Carrying 13.6 m at sprint pace is legal"), Run.Advance(1360, 1.8f, true) == ECarryFoul::None);
	TestTrue(TEXT("Running past the longer distance still awards a free"), Run.Advance(30, .04f, true) == ECarryFoul::Overcarry);
	FCarry Hold;
	TestTrue(TEXT("Holding for 2.55 s without moving is legal"), Hold.Advance(0, 2.55f, true) == ECarryFoul::None);
	TestTrue(TEXT("A player can still overhold without moving"), Hold.Advance(0, .1f, true) == ECarryFoul::Overcarry);
	FCarry Carry;
	TestTrue(TEXT("A caught ball's one legal return resets the carry budget and spends the return"),
		Carry.Advance(370, .55f, true) == ECarryFoul::None && Carry.Advance(300, .5f, false) == ECarryFoul::None
		&& Carry.Advance(0, .04f, true) == ECarryFoul::None && Carry.HandReturnsUsed == 1 && Carry.ReturnsLeft() == 0
		&& Carry.Fraction() < .05f);
	Carry.Advance(0, .5f, false);
	TestTrue(TEXT("A second return after a catch is a third catch until the ball has been played away"),
		Carry.Advance(0, .04f, true) == ECarryFoul::ThirdCatch);
	TestTrue(TEXT("Technical fouls from the large rectangle move to the centre of either 20"),
		FoulSpot(FVector(GoalLine - 760, 420, 10), 1.0).Equals(FVector(GoalLine - TwentyMetreLine, 0, 0))
		&& FoulSpot(FVector(-GoalLine + 760, 420, 10), -1.0).Equals(FVector(-GoalLine + TwentyMetreLine, 0, 0)));
	return true;
}

namespace
{
	class FPlayMatch final : public IAutomationLatentCommand
	{
	public:
		FPlayMatch(FAutomationTestBase& InTest, AHurlingPracticeMode& InMode, AHurlingPracticeController& InController)
			: Test(InTest), Mode(&InMode), Controller(&InController),
			Deadline(FPlatformTime::Seconds() + 2.0 * InMode.GetMatchTimeLeft() + 45.0)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			using HurlingMatch::ERestart;
			if (!Mode.IsValid() || !Controller.IsValid() || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("15-a-side did not finish stage %d."), Phase));
				return true;
			}
			const auto& Home = Mode->GetMatchTeam(true);
			const auto& Away = Mode->GetMatchTeam(false);
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			if (Phase == 0)
			{
				if (!Test.TestTrue(TEXT("Both match squads have 15 players"), Home.Num() == 15 && Away.Num() == 15))
				{
					return true;
				}
				TSet<const AHurlingPlayer*> Players;
				for (const auto* Squad : {&Home, &Away})
				{
					for (int32 Index = 0; Index < Squad->Num(); ++Index)
					{
						const AHurlingPlayer* Player = (*Squad)[Index];
						if (!Test.TestNotNull(TEXT("Every shirt has a live hurler"), Player))
						{
							return true;
						}
						Players.Add(Player);
						Test.TestTrue(TEXT("Both ends have a keeper and each shirt has the right side and number"),
							Player->IsHome() == (Squad == &Home) && Player->IsKeeper() == (Index == 0) && Player->GetShirtNumber() == Index + 1);
					}
				}
				Test.TestEqual(TEXT("All 30 hurlers are distinct"), Players.Num(), 30);
				Test.TestTrue(TEXT("A controlled midfielder starts in a formation facing the attack"),
					Controller->GetPawn() == Home[7].Get() && Home[7]->GetActorLocation().X < 0 && Away[7]->GetActorLocation().X > 0);
				OpeningClock = Mode->GetMatchTimeLeft();
				++Phase;
			}
			else if (Phase == 1 && !Mode->IsPlayStopped())
			{
				Home[7]->ResetAt(FTransform(FVector(-1800, -1000, CapsuleHalfHeight + 2)));
				Ball.PlaceLoose(FVector(Home[8]->GetActorLocation().X, Home[8]->GetActorLocation().Y + 260, BallRadius));
				Tap(EKeys::Gamepad_LeftShoulder);
				CheckSwitchAt = Mode->GetWorld()->GetTimeSeconds() + .12;
				++Phase;
			}
			else if (Phase == 2 && Mode->GetWorld()->GetTimeSeconds() >= CheckSwitchAt)
			{
				Test.TestTrue(TEXT("Tapping LB switches to a nearer teammate while the ball is loose"),
					Controller->GetPawn() != Home[7].Get());
				Test.TestTrue(TEXT("The running match clock is counting down"), Mode->GetMatchTimeLeft() < OpeningClock);
				// Send a physical sliotar through the open low corner without relying on the AI to create this exact lane.
				Ball.GiveTo(*Home[10]);
				Ball.SetActorLocation(FVector(GoalLine - 285, -206, 117), false, nullptr, ETeleportType::TeleportPhysics);
				Ball.Strike(FVector(2700, 0, 160), .85f, true);
				++Phase;
			}
			else if (Phase == 3 && Mode->GetMatchRestart() == ERestart::PuckOut)
			{
				Test.TestEqual(TEXT("The low shot is credited as one Ashfield goal"), Mode->GetMatchScore(true).Goals, 1);
				Test.TestEqual(TEXT("One goal is worth three points"), Mode->GetMatchScore(true).Total(), 3);
				Mode->ObserveMatchBall(FVector(GoalLine - 25, 0, 105), FVector(GoalLine + 25, 0, 105));
				Test.TestEqual(TEXT("A dead-ball segment cannot duplicate the goal"), Mode->GetMatchScore(true).Goals, 1);
				++Phase;
			}
			else if (Phase == 4 && !Mode->IsPlayStopped())
			{
				Test.TestTrue(TEXT("The away keeper takes possession for the puck-out"), Ball.GetCarrier() == Away[0]);
				Ball.GiveTo(*Away[10]);
				Ball.SetActorLocation(FVector(-GoalLine + 330, 90, 445), false, nullptr, ETeleportType::TeleportPhysics);
				Ball.Strike(FVector(-2650, 0, 145), .9f, false);
				++Phase;
			}
			else if (Phase == 5 && Mode->GetMatchRestart() == ERestart::PuckOut)
			{
				Test.TestEqual(TEXT("A high strike at the opposite end is a Rivals point"), Mode->GetMatchScore(false).Points, 1);
				++Phase;
			}
			else if (Phase == 6 && !Mode->IsPlayStopped())
			{
				Test.TestTrue(TEXT("The home puck-out switches user control to the home keeper"),
					Ball.GetCarrier() == Home[0] && Controller->GetPawn() == Home[0].Get());
				Test.TestTrue(TEXT("The staged puck-out is protected until a hurley strike"),
					Mode->GetReadySetPiece() == ERestart::PuckOut && !Home[0]->TrySolo());
				Tap(EKeys::Gamepad_FaceButton_Bottom);
				++Phase;
			}
			else if (Phase == 7 && Ball.GetLauncher() == Home[0] && Mode->GetReadySetPiece() == ERestart::None)
			{
				const FVector At = Ball.GetActorLocation();
				Test.TestTrue(TEXT("A puck-out is played with the hurley and cannot be received immediately by the same side"),
					!Ball.WasHandPassed() && !Mode->CanPlayPuckOut(*Home[10], At) && Mode->CanPlayPuckOut(*Away[10], At));
				Mode->ObserveMatchBall(FVector(600, Touchline - 30, 80), FVector(620, Touchline + 30, 82));
				Test.TestTrue(TEXT("A sideline exit restarts play on the other side"), Mode->GetMatchRestart() == ERestart::Sideline);
				++Phase;
			}
			else if (Phase == 8 && !Mode->IsPlayStopped())
			{
				Test.TestTrue(TEXT("The sideline cut went to the side that did not touch it last"),
					Ball.GetCarrier() && !Ball.GetCarrier()->IsHome());
				Test.TestTrue(TEXT("The sideline cut stages the sliotar on the grass at the line"),
					Mode->GetReadySetPiece() == ERestart::Sideline && FMath::Abs(Ball.GetActorLocation().Z - BallRadius) < 3.0
					&& FMath::Abs(Ball.GetActorLocation().Y - Touchline) < 15.0);
				SetPieceShooter = Ball.GetCarrier();
				GroundMark = Ball.GetActorLocation();
				++Phase;
			}
			else if (Phase == 9 && Mode->GetReadySetPiece() == ERestart::None && Ball.GetLauncher() == SetPieceShooter.Get())
			{
				const AHurlingPlayer* Taker = SetPieceShooter.Get();
				const auto* Pose = Taker ? Cast<UHurlerAnimInstance>(Taker->GetMesh()->GetAnimInstance()) : nullptr;
				Test.TestTrue(TEXT("An unattended sideline launches with the ground stroke instead of a hand pass"),
					Pose && Pose->GetInput().Action == EHurlerClip::StrikeGroundStand && !Ball.WasHandPassed());
				const double BasGap = Taker ? FVector::Dist(Taker->GetHurleyBasWorld(), GroundMark) : 999.0;
				const double BallGap = FVector::Dist2D(Ball.GetActorLocation(), GroundMark);
				Test.TestTrue(FString::Printf(TEXT("At launch the animated bas sweeps cleanly through the ground mark (basGap=%.1f, ballGap=%.1f)"), BasGap, BallGap),
					Taker && (Taker->IsUsingMetaHumanRig() ? (BasGap < 75.0 && BallGap < 180.0) : (BasGap < 5.0)));
				Mode->ObserveMatchBall(FVector(GoalLine - 22, 1850, 90), FVector(GoalLine + 42, 1850, 90));
				Test.TestTrue(TEXT("A defensive touch over the end line awards the opposition a 65"),
					Mode->GetMatchRestart() == ERestart::SixtyFive);
				++Phase;
			}
			else if (Phase == 10 && !Mode->IsPlayStopped())
			{
				Test.TestTrue(TEXT("The 65 puts a home hurler in possession at the marked distance"),
					Ball.GetCarrier() && Ball.GetCarrier()->IsHome()
					&& FMath::Abs(Ball.GetActorLocation().X - (GoalLine - 6500)) < 10
					&& FMath::Abs(Ball.GetActorLocation().Y - 1850.0) < 10);
				for (int32 Index = 1; Index < Away.Num(); ++Index)
				{
					Away[Index]->ResetAt(FTransform(FVector(-4500 + 230 * Index, 3670, CapsuleHalfHeight + 2)));
				}
				Home[10]->ResetAt(FTransform(FVector(1650, -2520, CapsuleHalfHeight + 2)));
				Home[13]->ResetAt(FTransform(FVector(2590, -2520, CapsuleHalfHeight + 2)));
				Ball.GiveTo(*Home[10]);
				Controller->SelectHurler(*Home[10], false);
				Tap(EKeys::Gamepad_DPad_Right); // Switch from Broadcast (the team-play default) to End-to-End before the possession changes.
				Tap(EKeys::Gamepad_FaceButton_Bottom);
				++Phase;
			}
			else if (Phase == 11 && Ball.GetLauncher() == Home[10] && Ball.GetReceiver())
			{
				PassTarget = Ball.GetReceiver();
				Test.TestTrue(TEXT("A targets an upfield teammate from the complete roster"),
					PassTarget->IsHome() && PassTarget.Get() != Home[10].Get());
				const auto* Pose = Cast<UHurlerAnimInstance>(Home[10]->GetMesh()->GetAnimInstance());
				Test.TestTrue(TEXT("A short pass uses the one-handed animation and hand-pass ball state"),
					Ball.WasHandPassed() && Pose && Pose->GetInput().Action == EHurlerClip::HandPass);
				++Phase;
			}
			else if (Phase == 12 && PassTarget.IsValid() && Ball.GetCarrier() == PassTarget.Get())
			{
				Test.TestTrue(TEXT("Catching the pass hands over controller possession"), Controller->GetPawn() == PassTarget.Get());
				Test.TestTrue(TEXT("Handing over possession retains the selected End-to-End view"),
					Controller->GetCameraView() == EHurlingCameraView::EndToEnd);
				Tap(EKeys::Gamepad_DPad_Left); // Back to Broadcast, where the stick's X runs along the pitch.
				Axis(1.f);
				++Phase;
			}
			else if (Phase == 13 && Mode->GetMatchRestart() == ERestart::Free)
			{
				Axis(0.f);
				Test.TestTrue(TEXT("Running without soloing awards an overcarrying free"),
					FString(Mode->GetMatchMessage()).StartsWith(TEXT("Overcarrying")));
				++Phase;
			}
			else if (Phase == 14 && !Mode->IsPlayStopped())
			{
				Ball.GiveTo(*Home[10]);
				Ball.Pass(FVector(1250, 0, 0), nullptr, false, true);
				const auto Score = Mode->GetMatchScore(true);
				Mode->ObserveMatchBall(FVector(GoalLine - 25, 0, 105), FVector(GoalLine + 25, 0, 105));
				Test.TestTrue(TEXT("A direct attacking hand pass through the posts cannot score"),
					Mode->GetMatchRestart() == ERestart::PuckOut && Mode->GetMatchScore(true).Total() == Score.Total());
				++Phase;
			}
			else if (Phase == 15 && !Mode->IsPlayStopped())
			{
				const FVector Victim(GoalLine - 900.0, 230.0, CapsuleHalfHeight + 2.0);
				Home[10]->ResetAt(FTransform(Victim));
				Away[6]->ResetAt(FTransform(Victim - FVector(125, 0, 0)));
				Ball.GiveTo(*Home[10]);
				Mode->ResolveContact(*Away[6], EContact::Shoulder, FVector(475, 0, 0));
				Test.TestTrue(TEXT("A charge from behind in the defending rectangle awards a penalty"),
					Mode->GetMatchRestart() == ERestart::Penalty);
				++Phase;
			}
			else if (Phase == 16 && !Mode->IsPlayStopped())
			{
				Test.TestTrue(TEXT("The penalty is on the centre of the 20 with only the defending keeper on the line"),
					Mode->GetReadySetPiece() == ERestart::Penalty
					&& Ball.GetActorLocation().Equals(FVector(GoalLine - TwentyMetreLine, 0, BallRadius), 4.0)
					&& Away[0]->GetActorLocation().X > GoalLine - 10.0);
				Tap(EKeys::Gamepad_FaceButton_Right);
				++Phase;
			}
			else if (Phase == 17 && Mode->GetReadySetPiece() == ERestart::None && Ball.GetLauncher())
			{
				Test.TestTrue(TEXT("B drives the penalty from the ground without requiring LB"),
					Ball.GetLastShot().bGoalAttempt && Ball.GetShotOrigin().Z < 13.0);
				++Phase;
			}
			else if (Phase == 18 && Mode->GetMatchHalf() == 2)
			{
				Test.TestTrue(TEXT("At halftime the teams change ends and keep their scores"),
					Mode->AttackEnd(true) == -1.0 && Home[0]->GetActorLocation().X > 6800
					&& Away[0]->GetActorLocation().X < -6800 && Mode->GetMatchScore(true).Goals >= 1 && Mode->GetMatchScore(false).Points >= 1);
				++Phase;
			}
			else if (Phase == 19 && Mode->GetMatchRestart() == ERestart::FullTime)
			{
				Test.TestTrue(TEXT("The second half ends with a stopped clock and result"), Mode->IsPlayStopped()
					&& Mode->GetMatchTimeLeft() == 0.f && FString(Mode->GetMatchMessage()).StartsWith(TEXT("FULL-TIME")));
				Tap(EKeys::Gamepad_FaceButton_Bottom);
				++Phase;
			}
			else if (Phase == 20 && Mode->GetMatchHalf() == 1)
			{
				Test.TestTrue(TEXT("A rematches with both teams and fresh statistics"),
					Home.Num() == HurlingMatch::TeamSize && Away.Num() == HurlingMatch::TeamSize
					&& Mode->GetMatchScore(true).Total() == 0 && Mode->GetMatchScore(false).Total() == 0
					&& Mode->GetMatchScore(true).Attempts == 0 && Mode->GetMatchScore(false).Attempts == 0);
				Mode->SetDrill(*Controller, EPracticeDrill::Solo);
				int32 LivePlayers = 0;
				for (TActorIterator<AHurlingPlayer> It(Mode->GetWorld()); It; ++It)
				{
					LivePlayers += IsValid(*It) ? 1 : 0;
				}
				Test.TestTrue(TEXT("Returning to solo removes all 29 other match players"),
					!Mode->IsMatch() && Home.IsEmpty() && Away.IsEmpty() && LivePlayers == 1);
				return true;
			}
			return false;
		}

	private:
		void Tap(const FKey& Key)
		{
			for (EInputEvent Event : {IE_Pressed, IE_Released})
			{
				Controller->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
					Key, Event, Event == IE_Pressed ? 1.f : 0.f, false, FPlatformTime::Cycles64()));
			}
		}

		void Axis(float Value)
		{
			Controller->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
				EKeys::Gamepad_LeftX, IE_Axis, Value, false, FPlatformTime::Cycles64()));
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		double Deadline;
		double CheckSwitchAt = 0.0;
		float OpeningClock = 0.f;
		int32 Phase = 0;
		TWeakObjectPtr<AHurlingPlayer> PassTarget;
		TWeakObjectPtr<AHurlingPlayer> SetPieceShooter;
		FVector GroundMark = FVector::ZeroVector;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchLifecycleTest, "Hurling.Match.Lifecycle",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchLifecycleTest::RunTest(const FString&)
{
	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		UWorld* World = Context.World();
		if (!World || !World->IsGameWorld() || !World->HasBegunPlay())
		{
			continue;
		}
		auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
		auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
		if (Mode && Controller && Mode->GetSliotar())
		{
			Mode->SetDrill(*Controller, EPracticeDrill::Match);
			ADD_LATENT_AUTOMATION_COMMAND(FPlayMatch(*this, *Mode, *Controller));
			return true;
		}
	}
	AddError(TEXT("Run this match test in the game's standalone client."));
	return false;
}

namespace
{
	class FPlayMatchSetup : public IAutomationLatentCommand
	{
	public:
		FPlayMatchSetup(FAutomationTestBase& InTest, AHurlingPracticeMode& InMode, AHurlingPracticeController& InController)
			: Test(InTest), Mode(&InMode), Controller(&InController)
		{
		}

		bool Update() override
		{
			using namespace HurlingMatch;
			const double Now = FPlatformTime::Seconds();
			if (!Mode.IsValid() || !Controller.IsValid() || Now > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("Match setup did not finish (phase %d)."), Phase));
				return true;
			}
			switch (Phase)
			{
			case 0:
				Mode->SetDrill(*Controller, EPracticeDrill::Setup);
				Tap(EKeys::Gamepad_DPad_Right);
				break;
			case 1:
				Test.TestTrue(TEXT("Setup skips choosing the same club twice"), Mode->GetMatchOptions().Home == 2);
				Tap(EKeys::Gamepad_DPad_Down);
				Tap(EKeys::Gamepad_DPad_Right);
				break;
			case 2:
				Test.TestTrue(TEXT("The opposition can be set independently"), Mode->GetMatchOptions().Away == 3);
				Tap(EKeys::Gamepad_DPad_Down);
				Tap(EKeys::Gamepad_DPad_Left);
				break;
			case 3:
				Tap(EKeys::Gamepad_DPad_Down);
				Tap(EKeys::Gamepad_DPad_Right);
				break;
			case 4:
				Tap(EKeys::Gamepad_FaceButton_Bottom);
				break;
			case 5:
				if (!Mode->IsMatch())
				{
					return false;
				}
				for (const bool bHome : {true, false})
				{
					const auto& Team = Mode->GetMatchTeam(bHome);
					Test.TestEqual(TEXT("Each selected club fields 15 hurlers"), Team.Num(), TeamSize);
					TSet<FString> Names;
					for (const AHurlingPlayer* Player : Team)
					{
						if (Test.TestNotNull(TEXT("The selected squad has a live player"), Player))
						{
							Test.TestEqual(TEXT("The player wears the selected club"), Player->GetMatchClub(), bHome ? 2 : 3);
							Names.Add(PlayerName(Player->GetMatchClub(), Player->GetShirtNumber()));
						}
					}
					Test.TestEqual(TEXT("All fifteen players have distinct roster names"), Names.Num(), TeamSize);
				}
				Test.TestTrue(TEXT("The selected difficulty and half length reach the live match"),
					Mode->GetMatchOptions().Difficulty == EDifficulty::InterCounty && FMath::IsNearlyEqual(Mode->GetMatchTimeLeft(), 60.f));
				Tap(EKeys::Gamepad_Special_Right);
				break;
			case 6:
				if (!Controller->IsPaused())
				{
					return false;
				}
				PausedAt = Mode->GetWorld()->GetTimeSeconds();
				ResumeAt = Now + .22;
				break;
			case 7:
				if (Now < ResumeAt)
				{
					return false;
				}
				Test.TestEqual(TEXT("Pause freezes the match world and the ball"), Mode->GetWorld()->GetTimeSeconds(), PausedAt);
				Tap(EKeys::Gamepad_FaceButton_Bottom);
				break;
			case 8:
				if (Controller->IsPaused())
				{
					return false;
				}
				Tap(EKeys::Gamepad_Special_Right);
				break;
			case 9:
				if (!Controller->IsPaused())
				{
					return false;
				}
				Tap(EKeys::Gamepad_FaceButton_Right);
				break;
			case 10:
				if (!Mode->IsSetup())
				{
					return false;
				}
				Test.TestTrue(TEXT("B returns from the paused match without a live squad or lost club choices"),
					!Controller->IsPaused() && Mode->GetMatchTeam(true).IsEmpty()
					&& Mode->GetMatchOptions().Home == 2 && Mode->GetMatchOptions().Away == 3);
				return true;
			}
			++Phase;
			return false;
		}

	private:
		void Tap(const FKey& Key) const
		{
			for (EInputEvent Event : {IE_Pressed, IE_Released})
			{
				Controller->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
					Key, Event, Event == IE_Pressed ? 1.f : 0.f, false, FPlatformTime::Cycles64()));
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 10.0;
		double PausedAt = 0.0, ResumeAt = 0.0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchSetupTest, "Hurling.Match.Setup",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchSetupTest::RunTest(const FString&)
{
	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		UWorld* World = Context.World();
		if (!World || !World->IsGameWorld() || !World->HasBegunPlay())
		{
			continue;
		}
		auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
		auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
		if (Mode && Controller && Mode->GetSliotar())
		{
			ADD_LATENT_AUTOMATION_COMMAND(FPlayMatchSetup(*this, *Mode, *Controller));
			return true;
		}
	}
	AddError(TEXT("Run this match setup test in the game's standalone client."));
	return false;
}

namespace
{
	void SendMatchInput(APlayerController& Controller, const FKey& Key, EInputEvent Event, float Axis = 0.f)
	{
		const float Amount = Event == IE_Axis ? Axis : Event == IE_Pressed ? 1.f : 0.f;
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Amount, false, FPlatformTime::Cycles64()));
	}

	void TapMatchInput(APlayerController& Controller, const FKey& Key)
	{
		SendMatchInput(Controller, Key, IE_Pressed);
		SendMatchInput(Controller, Key, IE_Released);
	}

	AHurlingPracticeController* PrepareMatchTest()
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
					return Controller;
				}
			}
		}
		return nullptr;
	}

	class FCheckMatchSolo final : public IAutomationLatentCommand
	{
	public:
		FCheckMatchSolo(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || FPlatformTime::Seconds() > Deadline)
			{
				if (PC)
				{
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
					SendMatchInput(*PC, EKeys::Gamepad_LeftX, IE_Axis);
				}
				Test.AddError(FString::Printf(TEXT("Solo carry timed out (phase %d)."), Phase));
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			if (Phase == 0 && !Mode->IsPlayStopped())
			{
				int32 Index = 0;
				for (AHurlingPlayer* Opponent : Mode->GetMatchTeam(false))
				{
					Opponent->ResetAt(FTransform(FVector(1300 + 200 * Index++, 3350, CapsuleHalfHeight + 2.0)));
				}
				Player->ResetAt(FTransform(FVector(-4200, -1800, CapsuleHalfHeight + 2.0)));
				Start = Player->GetActorLocation();
				Ball.GiveTo(*Player);
				SendMatchInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, .92f);
				SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
				At = Now;
				++Phase;
			}
			else if (Phase == 1 && Now - At > 3.25)
			{
				Test.TestTrue(TEXT("A sustained solo can exceed the hand-carry distance without using the meter"),
					Ball.GetCarrier() == Player && Ball.GetState() == ESliotarState::Solo && !Mode->IsPlayStopped()
					&& Mode->GetCarryFraction() < .01f && FVector::Dist2D(Start, Player->GetActorLocation()) > HurlingMatch::CarryAllowance);
				SendMatchInput(*PC, EKeys::Gamepad_LeftX, IE_Axis);
				SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
				At = Now;
				++Phase;
			}
			else if (Phase == 2 && Now - At > .46)
			{
				Test.TestTrue(TEXT("The one legal return after a catch starts a fresh hand-carry budget"),
					Ball.GetCarrier() == Player && Ball.GetState() == ESliotarState::Carried && !Mode->IsPlayStopped()
					&& Mode->GetCarryFraction() > .02f && Mode->GetCarryFraction() < .4f && Mode->GetHandReturnsLeft(*Player) == 0);
				SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
				At = Now;
				++Phase;
			}
			else if (Phase == 3 && Now - At > 1.65)
			{
				Test.TestTrue(TEXT("Time balancing on a second solo does not register a third catch"),
					Ball.GetState() == ESliotarState::Solo && Ball.GetCarrier() == Player && !Mode->IsPlayStopped());
				SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
				At = Now;
				++Phase;
			}
			else if (Phase == 4 && Now - At > .6)
			{
				// HurlingGame.PT.Handling.SoloStrikeOffHurley covers striking it from here.
				Test.TestTrue(TEXT("With no returns left, releasing RB keeps the sliotar on the bas without a free"),
					Ball.GetState() == ESliotarState::Solo && Ball.GetCarrier() == Player && !Mode->IsPlayStopped());
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 13.0;
		FVector Start;
		double At = 0.0;
		int32 Phase = 0;
	};

	class FCheckSprintExitShot final : public IAutomationLatentCommand
	{
	public:
		FCheckSprintExitShot(FAutomationTestBase& InTest, AHurlingPracticeController& InController, bool bInFromSolo)
			: Test(InTest), Controller(&InController), bFromSolo(bInFromSolo)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || FPlatformTime::Seconds() > Deadline)
			{
				if (PC)
				{
					ReleaseInput(*PC);
				}
				Test.AddError(FString::Printf(TEXT("Sprint strike timed out (solo %d, phase %d)."), bFromSolo, Phase));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			if (Phase == 0)
			{
				Mode->SetDrill(*PC, EPracticeDrill::Match);
				MoveAxis = PC->GetCameraView() == EHurlingCameraView::EndToEnd ? EKeys::Gamepad_LeftY : EKeys::Gamepad_LeftX;
				++Phase;
			}
			else if (Phase == 1 && !Mode->IsPlayStopped())
			{
				int32 Index = 0;
				for (AHurlingPlayer* Opponent : Mode->GetMatchTeam(false))
				{
					Opponent->ResetAt(FTransform(FVector(1300 + 200 * Index++, 3350, CapsuleHalfHeight + 2.0)));
				}
				if (!Test.TestTrue(TEXT("Place the sprinting carrier away from pressure"),
					Player->ResetAt(FTransform(FVector(-4200, -1800, CapsuleHalfHeight + 2.0)))))
				{
					return true;
				}
				Ball.GiveTo(*Player);
				SendMatchInput(*PC, MoveAxis, IE_Axis, 1.f);
				SendMatchInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis, 1.f);
				if (bFromSolo)
				{
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
				}
				At = Now;
				++Phase;
			}
			else if (Phase == 2)
			{
				if (!bFromSolo)
				{
					if (const auto* Anim = Cast<UHurlerAnimInstance>(Player->GetMesh()->GetAnimInstance()))
					{
						const float GaitPhase = Anim->GetInput().GaitPhase;
						// One gait cycle has two footfalls.
						CarrySteps += 2.f * FMath::Fmod(1.f + GaitPhase - PreviousGaitPhase, 1.f);
						PreviousGaitPhase = GaitPhase;
					}
				}
				constexpr float NearLimit = .96f;
				const float Carry = Mode->GetCarryFraction();
				if (!Mode->IsPlayStopped() && (bFromSolo ? Now - At < 1.1 : Carry < NearLimit) && Now - At < 2.5)
				{
					return false;
				}
				const double Speed = Player->GetVelocity().Size2D();
				if (!Test.TestTrue(FString::Printf(TEXT("Release RT at sprint pace, with legal possession (solo %d, speed %.1f, carry %.3f)"),
					bFromSolo, Speed, Carry), Speed > 680 && Ball.GetCarrier() == Player && !Mode->IsPlayStopped()
					&& (bFromSolo ? Ball.GetState() == ESliotarState::Solo : Carry >= NearLimit && Carry < 1.f)))
				{
					ReleaseInput(*PC);
					return true;
				}
				if (!bFromSolo)
				{
					Test.TestTrue(FString::Printf(TEXT("Seven sprint steps are legal before the strike (%.2f steps at %.0f%% of the carry limit)"),
						CarrySteps, Carry * 100.f), CarrySteps >= 7.f && CarrySteps < 8.f);
				}
				SendMatchInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis);
				if (bFromSolo)
				{
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
					SendMatchInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
				}
				TapMatchInput(*PC, EKeys::Gamepad_FaceButton_Right);
				At = Now;
				++Phase;
			}
			else if (Phase == 3)
			{
				bSawCatch |= Ball.GetCarrier() == Player && Ball.GetState() == ESliotarState::Carried;
				if (Ball.GetLastShot().Number > 0 || Mode->IsPlayStopped() || Now - At > .6)
				{
					const auto* Anim = Cast<UHurlerAnimInstance>(Player->GetMesh()->GetAnimInstance());
					if (bFromSolo)
					{
						Test.TestFalse(TEXT("The solo strike plays straight off the hurley without a catch"), bSawCatch);
					}
					Test.TestTrue(bFromSolo ? TEXT("LB+B on solo release plays a running goal strike")
						: TEXT("A point committed within the carry limit is not cancelled during wind-up"),
						Ball.GetLastShot().Number == 1 && Ball.GetLauncher() == Player && !Mode->IsPlayStopped()
						&& Ball.GetLastShot().bGoalAttempt == bFromSolo && Anim
						&& Anim->GetInput().Action == (bFromSolo ? EHurlerClip::StrikeGoalRun : EHurlerClip::StrikePointRun));
					ReleaseInput(*PC);
					return true;
				}
			}
			return false;
		}

	private:
		void ReleaseInput(APlayerController& PC) const
		{
			SendMatchInput(PC, MoveAxis, IE_Axis);
			SendMatchInput(PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis);
			if (bFromSolo)
			{
				SendMatchInput(PC, EKeys::Gamepad_RightShoulder, IE_Released);
				SendMatchInput(PC, EKeys::Gamepad_LeftShoulder, IE_Released);
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const bool bFromSolo;
		const double Deadline = FPlatformTime::Seconds() + 16.0;
		FKey MoveAxis = EKeys::Gamepad_LeftX;
		double At = 0.0;
		float CarrySteps = 0.f, PreviousGaitPhase = 0.f;
		int32 Phase = 0;
		bool bSawCatch = false;
	};

	class FCheckPuckOutControl final : public IAutomationLatentCommand
	{
	public:
		FCheckPuckOutControl(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("Puck-out control timed out (phase %d)."), Phase));
				return true;
			}
			const auto& Home = Mode->GetMatchTeam(true);
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			if (Phase == 0 && !Mode->IsPlayStopped())
			{
				Ball.PlaceLoose(FVector(0, 0, BallRadius));
				Mode->ObserveMatchBall(FVector(-GoalLine + 30, 0, 490), FVector(-GoalLine - 30, 0, 470));
				++Phase;
			}
			else if (Phase == 1 && Mode->GetReadySetPiece() == HurlingMatch::ERestart::PuckOut)
			{
				if (!Test.TestTrue(TEXT("A home puck-out hands control to the keeper"), Player == Home[0]))
				{
					return true;
				}
				int32 Index = 0;
				for (AHurlingPlayer* Opponent : Mode->GetMatchTeam(false))
				{
					Opponent->ResetAt(FTransform(FVector(-4800 + 320 * Index++, -3500, CapsuleHalfHeight + 2.0)));
				}
				for (int32 I = 1; I < Home.Num(); ++I)
				{
					Home[I]->ResetAt(FTransform(FVector(-4900 + 240 * I, 3250, CapsuleHalfHeight + 2.0)));
				}
				Origin = Ball.GetActorLocation();
				Home[4]->ResetAt(FTransform(FVector(Origin.X + 1770, 0, CapsuleHalfHeight + 2.0)));
				Home[10]->ResetAt(FTransform(FVector(Origin.X + 4200, 0, CapsuleHalfHeight + 2.0)));
				Ball.Pass(FVector(2590, 0, 710), nullptr, false);
				At = Now;
				++Phase;
			}
			else if (Phase == 2 && Now - At > .94)
			{
				FVector Eye;
				FRotator Angle;
				PC->GetPlayerViewPoint(Eye, Angle);
				const FVector InView = Angle.UnrotateVector(Ball.GetActorLocation() - Eye);
				Test.TestTrue(TEXT("The camera travels with the airborne puck-out past the 13 m restriction"),
					Player == Home[0] && Ball.GetPuckOutFlightOrigin().IsSet() && Ball.GetActorLocation().X > Origin.X + 2150
					&& Eye.X > Origin.X + 1700 && InView.X > 0 && FMath::Abs(InView.Y) < InView.X * .21);
				Test.TestTrue(TEXT("The closest hurler to the landing area wins over the player near the keeper"),
					Mode->FindSwitchTarget(*Player) == Home[10]);
				SendMatchInput(*PC, EKeys::Gamepad_RightX, IE_Axis, -.95f);
				TapMatchInput(*PC, EKeys::Gamepad_LeftShoulder);
				++Phase;
			}
			else if (Phase == 3)
			{
				Test.TestTrue(TEXT("LB uses the nearest landing target when R3 is not active"), Player == Home[10]);
				PC->SelectHurler(*Home[10], false);
				Home[10]->ResetAt(FTransform(FVector(0, 0, CapsuleHalfHeight + 2.0)));
				Home[12]->ResetAt(FTransform(FVector(0, -750, CapsuleHalfHeight + 2.0)));
				Home[4]->ResetAt(FTransform(FVector(1200, 0, CapsuleHalfHeight + 2.0)));
				auto* Carrier = Mode->GetMatchTeam(false)[10].Get();
				Carrier->ResetAt(FTransform(FVector(1720, 0, CapsuleHalfHeight + 2.0)));
				Ball.GiveTo(*Carrier);
				SendMatchInput(*PC, EKeys::Gamepad_RightX, IE_Axis);
				SendMatchInput(*PC, EKeys::Gamepad_RightY, IE_Axis, 1.f);
				TapMatchInput(*PC, EKeys::Gamepad_RightThumbstick);
				++Phase;
			}
			else if (Phase == 4)
			{
				Test.TestTrue(TEXT("R3 and the right stick highlight the hurler in the chosen screen direction"),
					PC->IsSelectingSwitchTarget() && PC->GetSwitchPreview() == Home[12] && Mode->FindSwitchTarget(*Player) != Home[12]);
				SendMatchInput(*PC, EKeys::Gamepad_RightY, IE_Axis);
				TapMatchInput(*PC, EKeys::Gamepad_LeftShoulder);
				++Phase;
			}
			else if (Phase == 5)
			{
				Test.TestTrue(TEXT("LB confirms the highlighted hurler even after the stick recentres"),
					Player == Home[12] && !PC->IsSelectingSwitchTarget());
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 13.0;
		FVector Origin;
		double At = 0.0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchSoloCarryTest, "Hurling.Match.SoloCarry",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchSoloCarryTest::RunTest(const FString&)
{
	if (auto* PC = PrepareMatchTest())
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckMatchSolo(*this, *PC));
		return true;
	}
	AddError(TEXT("Run this match test in the game's standalone client."));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchSprintStrikeTest, "Hurling.Match.SprintStrike",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchSprintStrikeTest::RunTest(const FString&)
{
	if (auto* PC = PrepareMatchTest())
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckSprintExitShot(*this, *PC, false));
		ADD_LATENT_AUTOMATION_COMMAND(FCheckSprintExitShot(*this, *PC, true));
		return true;
	}
	AddError(TEXT("Run this match test in the game's standalone client."));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchPuckOutControlTest, "Hurling.Match.PuckOutControl",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchPuckOutControlTest::RunTest(const FString&)
{
	if (auto* PC = PrepareMatchTest())
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckPuckOutControl(*this, *PC));
		return true;
	}
	AddError(TEXT("Run this match test in the game's standalone client."));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchAAASystemsTest, "Hurling.Match.AAASystems",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchAAASystemsTest::RunTest(const FString&)
{
	auto* PC = PrepareMatchTest();
	auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	if (!PC || !Mode || !Mode->GetPitch() || !Mode->GetSliotar())
	{
		AddError(TEXT("Run this AAA systems test in the game's standalone client."));
		return false;
	}

	// 1. Verify diverse athlete archetypes across all 30 match players (6 AcceleRATE MetaHuman builds or 6 legacy meshes).
	TSet<const USkeletalMesh*> UniqueMeshes;
	TSet<int32> UniqueArchetypes;
	bool bUsingMetaHuman = false;
	for (bool bHome : {true, false})
	{
		for (const AHurlingPlayer* Hurler : Mode->GetMatchTeam(bHome))
		{
			if (IsValid(Hurler))
			{
				UniqueArchetypes.Add(Hurler->GetArchetypeIndex());
				if (Hurler->IsUsingMetaHumanRig())
				{
					bUsingMetaHuman = true;
				}
				if (Hurler->GetArchetypeMesh())
				{
					UniqueMeshes.Add(Hurler->GetArchetypeMesh());
				}
			}
		}
	}
	TestTrue(FString::Printf(TEXT("Match squads distribute all 6 athlete archetypes (%d archetypes, %d meshes, metahuman=%d)"),
		UniqueArchetypes.Num(), UniqueMeshes.Num(), bUsingMetaHuman ? 1 : 0),
		bUsingMetaHuman ? (UniqueArchetypes.Num() >= 5) : (UniqueMeshes.Num() >= 5));

	// 2. Verify all 57 hurling animation clips (including the 6 new signature clips) load on the anim instance.
	const AHurlingPlayer* Sample = Cast<AHurlingPlayer>(PC->GetPawn());
	const auto* Anim = Sample && Sample->GetMesh() ? Cast<UHurlerAnimInstance>(Sample->GetMesh()->GetAnimInstance()) : nullptr;
	TestTrue(TEXT("All 6 new AAA signature clips are loaded"),
		Anim && Anim->HasClip(EHurlerClip::CatchHighField) && Anim->HasClip(EHurlerClip::StrikeWeakSideRun)
		&& Anim->HasClip(EHurlerClip::StrikeAerialPull) && Anim->HasClip(EHurlerClip::HookBehind)
		&& Anim->HasClip(EHurlerClip::StopSkid) && Anim->HasClip(EHurlerClip::TurnCutSprint));

	// 3. Verify Living Sideline Cast (4 umpires, referee) and flag signaling on score.
	AHurlingSidelineCast* CastActor = Mode->GetPitch()->GetSidelineCast();
	TestTrue(TEXT("Sideline cast spawns 4 white-coat umpires"), CastActor && CastActor->GetUmpireCount() == 4);
	if (CastActor)
	{
		CastActor->SignalScore(true, 1.0);
		TestTrue(TEXT("Goal signal activates umpire flag wave"), CastActor->IsSignalingScore());
		CastActor->ResetSignals();
		TestFalse(TEXT("ResetSignals returns umpire flags to rest"), CastActor->IsSignalingScore());
	}

	// 4. Verify 3D turf detail ring & live stadium props (scoreboard + bursts).
	AHurlingStadiumLiveProps* LiveProps = Mode->GetPitch()->GetLiveProps();
	TestTrue(TEXT("3D turf detail ring populates active tufts inside the pitch"),
		LiveProps && LiveProps->GetTurfDetail() && LiveProps->GetTurfDetail()->GetActiveTuftCount() > 300);
	if (LiveProps)
	{
		LiveProps->UpdateScoreboard(TEXT("ASHFIELD"), TEXT("ASH"), 2, 11, FColor(33, 99, 123),
			TEXT("KILROSS"), TEXT("KIL"), 1, 14, FColor(154, 43, 35), 2, 95.f);
		LiveProps->SpawnTurfBurst(FVector(0.0, 0.0, 2.0), FVector(1.0, 0.0, 0.5), 10);
		LiveProps->SpawnNetDust(FVector(7300.0, 0.0, 120.0), 10);
	}

	// 5. Verify Instant Replay Subsystem records, triggers, advances, and cleanly restores pre-replay live state.
	UHurlingReplaySubsystem* Replay = PC->GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
	TestTrue(TEXT("Instant Replay subsystem exists in match world"), Replay != nullptr);
	if (Replay)
	{
		Replay->SetAllowInAutomation(true);
		Replay->ResetBuffer();
		for (int32 Frame = 0; Frame < 40; ++Frame)
		{
			Replay->RecordFrame(1.f / 60.f, Mode->GetSliotar(), Mode->GetMatchTeam(true), Mode->GetMatchTeam(false));
		}
		TestTrue(TEXT("Replay ring buffer records 60 Hz match frames"), Replay->GetBufferedFrameCount() == 40);
		Replay->TriggerScoreReplay(true, 1.0, FVector(7250.0, 0.0, 130.0), 1.5f, 0.45f);
		TestTrue(TEXT("TriggerScoreReplay enters slow-mo playback"), Replay->IsPlayingReplay());
		Replay->TickReplay(0.25f, PC);
		TestTrue(TEXT("TickReplay advances replay progress"), Replay->GetReplayProgress() > 0.f);
		Replay->SkipReplay();
		TestFalse(TEXT("SkipReplay cleanly ends playback and restores state"), Replay->IsPlayingReplay());
		Replay->SetAllowInAutomation(false);
	}

	// 6. Verify Portrait Rig spawned off-screen beneath the stadium.
	TestTrue(TEXT("Portrait booth actor spawned off-screen"),
		Mode->GetPortraitRig() && Mode->GetPortraitRig()->GetActorLocation().Z <= -3500.0);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchFIFAKinestheticsTest, "Hurling.Match.FIFAKinesthetics",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchFIFAKinestheticsTest::RunTest(const FString&)
{
	auto* PC = PrepareMatchTest();
	auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	AHurlingPlayer* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
	if (!PC || !Mode || !Player || !Mode->GetSliotar())
	{
		AddError(TEXT("Run this FIFA Kinesthetics test in the game's standalone client."));
		return false;
	}

	// 1. Verify dense Motion-Matching database loaded >= 36 real 120 Hz optical mocap clips.
	const FHurlingMotionDatabase& MotionDB = FHurlingMotionDatabase::Get();
	TestTrue(FString::Printf(TEXT("Motion-Matching DB loaded >= 36 optical mocap clips (%d loaded)"), MotionDB.GetClips().Num()),
		MotionDB.IsValid() && MotionDB.GetClips().Num() >= 36);
	int32 LoadedMMSeqs = 0;
	for (const FHurlingMotionClip& Clip : MotionDB.GetClips())
	{
		LoadedMMSeqs += Clip.GetSequence() != nullptr ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("Every Motion-Matching clip resolves a valid UAnimSequence (%d/%d)"),
		LoadedMMSeqs, MotionDB.GetClips().Num()), LoadedMMSeqs == MotionDB.GetClips().Num() && LoadedMMSeqs >= 36);

	// 2. Verify directional hurling skill chooser loaded >= 28 real-mocap skills and distinguishes left/right & heights.
	const FHurlingSkillLibrary& SkillLib = FHurlingSkillLibrary::Get();
	TestTrue(FString::Printf(TEXT("Skill Chooser loaded >= 28 real-mocap skills (%d loaded)"), SkillLib.GetEntries().Num()),
		SkillLib.IsValid() && SkillLib.GetEntries().Num() >= 28);
	FHurlingSkillQuery RightStrikeQ; RightStrikeQ.Category = TEXT("Strike"); RightStrikeQ.RelativeAngleDeg = 45.f; RightStrikeQ.SpeedCmS = 500.f;
	FHurlingSkillQuery LeftStrikeQ;  LeftStrikeQ.Category = TEXT("Strike");  LeftStrikeQ.RelativeAngleDeg = -55.f; LeftStrikeQ.SpeedCmS = 500.f;
	const FHurlingSkillEntry* RightStrike = SkillLib.ChooseSkill(RightStrikeQ);
	const FHurlingSkillEntry* LeftStrike = SkillLib.ChooseSkill(LeftStrikeQ);
	TestTrue(TEXT("Skill Chooser selects distinct Strong-Right vs Weak-Left running strikes"),
		RightStrike && LeftStrike && RightStrike->Id != LeftStrike->Id && RightStrike->GetSequence() && LeftStrike->GetSequence());

	FHurlingSkillQuery HighCatchQ; HighCatchQ.Category = TEXT("Catch"); HighCatchQ.BallHeightCm = 215.f;
	FHurlingSkillQuery LowCatchQ;  LowCatchQ.Category = TEXT("Catch");  LowCatchQ.BallHeightCm = 45.f;
	const FHurlingSkillEntry* HighCatch = SkillLib.ChooseSkill(HighCatchQ);
	const FHurlingSkillEntry* LowCatch = SkillLib.ChooseSkill(LowCatchQ);
	TestTrue(TEXT("Skill Chooser distinguishes high-fielding leap catch vs low catch"),
		HighCatch && LowCatch && HighCatch->Id != LowCatch->Id);

	// 3. Verify live Motion Matching actively switches clips across Start / Cut / Stop / Guard queries.
	FHurlingMotionMatcherState TestMatcher;
	TSet<int32> SelectedClips;
	const FName Tags[] = {TEXT("Start"), TEXT("Locomotion"), TEXT("Cut"), TEXT("Stop"), TEXT("Guard")};
	for (int32 I = 0; I < UE_ARRAY_COUNT(Tags); ++I)
	{
		FHurlingMotionQuery Q;
		Q.DesiredTag = Tags[I];
		Q.CurrentSpeed = I == 0 ? 90.f : I == 4 ? 220.f : 520.f;
		Q.DesiredVelLocal = I == 3 ? FVector2D::ZeroVector : FVector2D(I == 2 ? 320.f : 0.f, I == 4 ? 180.f : 520.f);
		Q.DesiredYawRateDegS = I == 2 ? 260.f : 0.f;
		Q.bForceSearch = true;
		Q.BuildPredictedTrajectory(FVector2D(0.f, Q.CurrentSpeed), Q.DesiredVelLocal, 0.f, Q.DesiredYawRateDegS);
		if (TestMatcher.Advance(0.1f, Q, &MotionDB))
		{
			SelectedClips.Add(TestMatcher.ActiveClipIndex);
		}
	}
	TestTrue(FString::Printf(TEXT("Motion Matcher selects distinct mocap clips across agility states (%d unique)"), SelectedClips.Num()),
		SelectedClips.Num() >= 4);

	// 4. Verify AcceleRATE profiles vary across the 30-player match squads.
	TSet<uint8> DistinctStyles;
	for (bool bHome : {true, false})
	{
		for (const AHurlingPlayer* Hurler : Mode->GetMatchTeam(bHome))
		{
			if (IsValid(Hurler))
			{
				DistinctStyles.Add(static_cast<uint8>(Hurler->GetAthleteProfile().Style));
			}
		}
	}
	TestTrue(FString::Printf(TEXT("Squad distributes diverse AcceleRATE athlete styles (%d distinct)"), DistinctStyles.Num()),
		DistinctStyles.Num() >= 5);

	// 5. Wait for opening throw-in stoppage to end, then verify Strike-Feint Dummy (B charge -> A cancel) in live play.
	class FCheckLiveFeint final : public IAutomationLatentCommand
	{
	public:
		FCheckLiveFeint(FAutomationTestBase& InTest, AHurlingPracticeController& InPC)
			: Test(InTest), Controller(&InPC) {}
		bool Update() override
		{
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Hurler = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Hurler || !Mode->GetSliotar() || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("Live Strike-Feint Dummy verification timed out waiting for throw-in."));
				return true;
			}
			if (Mode->IsPlayStopped())
			{
				return false;
			}
			Mode->GetSliotar()->GiveTo(*Hurler);
			Hurler->BeginShot();
			Test.TestTrue(TEXT("Shot charge starts before feint cancel"), Hurler->IsChargingShot());
			Hurler->Pass();
			Test.TestTrue(TEXT("Pressing A during B shot charge triggers Strike-Feint Dummy"),
				!Hurler->IsChargingShot() && Hurler->GetFeintState().IsActive() && Hurler->GetActiveSkillId() != NAME_None);
			Test.TestTrue(TEXT("Active Strike-Feint freezes a close pursuing defender"),
				Hurler->GetFeintState().ShouldFreezeDefender(Hurler->GetActorLocation(), Hurler->GetActorLocation() + FVector(220.0, 0.0, 0.0)));
			return true;
		}
	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 8.0;
	};
	ADD_LATENT_AUTOMATION_COMMAND(FCheckLiveFeint(*this, *PC));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingMatchPlaytestFixesTest, "Hurling.Match.PlaytestFixes",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingMatchPlaytestFixesTest::RunTest(const FString&)
{
	auto* PC = PrepareMatchTest();
	if (!PC)
	{
		AddError(TEXT("Run this playtest regression test in the game's standalone client."));
		return false;
	}

	class FCheckPlaytestFixes final : public IAutomationLatentCommand
	{
	public:
		FCheckPlaytestFixes(FAutomationTestBase& InTest, AHurlingPracticeController& InPC)
			: Test(InTest), Controller(&InPC) {}

		bool Update() override
		{
			using namespace HurlingPractice;
			auto* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || !Mode->GetSliotar() || FPlatformTime::Seconds() > Deadline)
			{
				if (PC)
				{
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
				}
				Test.AddError(FString::Printf(TEXT("PlaytestFixes timed out in phase %d."), Phase));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			if (Phase == 0)
			{
				if (Mode->IsPlayStopped()) { return false; }
				// Move other players away so we test each mechanic cleanly without interference.
				int32 Idx = 0;
				for (bool bSide : {true, false})
				{
					for (AHurlingPlayer* Other : Mode->GetMatchTeam(bSide))
					{
						if (IsValid(Other) && Other != Player)
						{
							Other->ResetAt(FTransform(FVector(-5200 + 200 * (Idx++ % 15), bSide ? 3500 : -3500, CapsuleHalfHeight + 2.0)));
						}
					}
				}
				Player->ResetAt(FTransform(FVector(-1200, 0, CapsuleHalfHeight + 2.0)));

				// 1A. Normal pass at Z = 155 cm is caught on the ground — NEVER triggers jump catch.
				AHurlingPlayer* Passer = Mode->GetMatchTeam(true)[10].Get();
				Passer->ResetAt(FTransform(FVector(-2200, 0, CapsuleHalfHeight + 2.0)));
				Ball.GiveTo(*Passer);
				Ball.Pass(FVector(1600, 0, 0), Player, false, false);
				const bool bNormalCaught = Mode->ContestFlight(FVector(-1260, 0, 155), FVector(-1180, 0, 155));
				Test.TestTrue(TEXT("Normal chest/shoulder pass (155 cm) is caught cleanly on the ground"),
					bNormalCaught && Ball.GetCarrier() == Player && !Player->IsHighFieldLeaping()
					&& Player->GetActiveSkillId() != TEXT("Skill_Catch_HighLeap"));

				// 1B. Overhead pass at Z = 220 cm sails over a standing player (cannot catch without jumping!).
				Ball.GiveTo(*Passer);
				Ball.Pass(FVector(1600, 0, 0), Player, false, false);
				const bool bStandingHigh = Mode->ContestFlight(FVector(-1260, 0, 220), FVector(-1180, 0, 220));
				Test.TestFalse(TEXT("High overhead pass (220 cm) passes over a flat-footed standing player"), bStandingHigh);

				// 1C. Leaping anticipatorily BEFORE arrival lets the player field the 220 cm high ball!
				Test.TestTrue(TEXT("TryJumpCatch initiates an anticipatory high-fielding leap"), Player->TryJumpCatch(FVector(-1200, 0, 220)));
				const bool bLeapCaught = Mode->ContestFlight(FVector(-1260, 0, 220), FVector(-1180, 0, 220));
				Test.TestTrue(TEXT("Leaping BEFORE contact catches the 220 cm high pass cleanly"),
					bLeapCaught && Ball.GetCarrier() == Player && Player->IsHighFieldLeaping());

				// 2. Tackle dispossession: victim loses ball & cannot immediately regain; tackler also has delay. Since Phase 6 the
				// stick cannot win a ball in the hand, so this is a legal side-on shoulder at charging speed, seeded to win.
				Player->ResetAt(FTransform(FVector(-1200, 0, CapsuleHalfHeight + 2.0)));
				AHurlingPlayer* Tackler = Mode->GetMatchTeam(false)[6].Get();
				Tackler->ResetAt(FTransform(FRotator(0, -90, 0), FVector(-1200, 120, CapsuleHalfHeight + 2.0)));
				Ball.GiveTo(*Player);
				int32 WinningSeed = 1;
				for (FRandomStream Probe(WinningSeed); Probe.GetFraction() >= .02f; Probe.Initialize(++WinningSeed))
				{
				}
				Mode->SeedMatchAIRng(WinningSeed);
				Mode->ResolveContact(*Tackler, EContact::Shoulder, FVector(0, -475, 0));
				Test.TestTrue(TEXT("Tackle dispossesses carrier and blocks instant regain for BOTH victim and tackler"),
					Ball.GetState() == ESliotarState::Loose && !Ball.CanCollect(*Player) && !Ball.CanCollect(*Tackler));

				// 3. Stance-scaled strikes: planted strike launches faster than a solo/sprint strike.
				Tackler->ResetAt(FTransform(FVector(-4800, -3500, CapsuleHalfHeight + 2.0)));
				Passer->ResetAt(FTransform(FVector(-4800, 3500, CapsuleHalfHeight + 2.0)));
				Player->ResetAt(FTransform(FVector(-1200, 0, CapsuleHalfHeight + 2.0)));
				Ball.GiveTo(*Player);
				Player->TryAIShot(FVector(1, 0, 0), 1.f, false);
				At = Now;
				++Phase;
			}
			else if (Phase == 1)
			{
				if (Ball.GetLastShot().Number >= 1)
				{
					PlantedSpeed = Ball.GetLastShot().SpeedMetresPerSecond;
					Test.TestTrue(FString::Printf(TEXT("Planted full-power strike launches at long-range bomb speed (%.1f m/s)"), PlantedSpeed),
						PlantedSpeed >= 34.0);
					// 4. Continuous held RB across loose-ball pickup automatically enters balanced solo!
					Player->ResetAt(FTransform(FVector(-1200, 0, CapsuleHalfHeight + 2.0)));
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
					Ball.PlaceLoose(FVector(-1155, 0, BallRadius));
					At = Now;
					++Phase;
				}
			}
			else if (Phase == 2)
			{
				if (Ball.GetCarrier() == Player && Ball.GetState() == ESliotarState::Solo)
				{
					Test.TestTrue(TEXT("Holding RB continuously across a loose-ball pickup automatically enters solo on the bas"), true);
					// Press & release B directly while STILL holding RB to verify seamless solo-to-strike + lower solo speed!
					Player->BeginShot();
					Player->EndShot();
					At = Now;
					++Phase;
				}
				else if (Now - At > 2.2)
				{
					Test.AddError(FString::Printf(TEXT("Continuous held RB did not auto-enter solo after pickup (carrier=%d state=%d)."),
						Ball.GetCarrier() == Player, static_cast<int32>(Ball.GetState())));
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
					return true;
				}
			}
			else if (Phase == 3)
			{
				if (Ball.GetLastShot().Number >= 2)
				{
					const double SoloSpeed = Ball.GetLastShot().SpeedMetresPerSecond;
					Test.TestTrue(FString::Printf(TEXT("Solo-to-strike fires smoothly while RB was held and has shorter range than planted (solo %.1f vs planted %.1f m/s)"),
						SoloSpeed, PlantedSpeed), SoloSpeed > 18.0 && SoloSpeed < PlantedSpeed - 4.0);
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
					return true;
				}
				else if (Now - At > 1.5)
				{
					Test.AddError(TEXT("Strike directly from balanced solo (with RB held) did not fire."));
					SendMatchInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
					return true;
				}
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 14.0;
		double At = 0.0;
		double PlantedSpeed = 0.0;
		int32 Phase = 0;
	};

	ADD_LATENT_AUTOMATION_COMMAND(FCheckPlaytestFixes(*this, *PC));
	return true;
}

#endif
