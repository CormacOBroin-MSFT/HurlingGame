#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlerAnim.h"
#include "HurlerMotionTable.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlingPlayer.h"
#include "SkeletalMeshComponentBudgeted.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Materials/Material.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingPenaltyArcTest, "Hurling.Practice.PenaltyArc",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlingPenaltyArcTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	for (double End : {-1.0, 1.0})
	{
		const FVector Centre(End * (GoalLine - 2000), 0, 0);
		TestTrue(TEXT("The arc meets both sides of the 20 m line"),
			PenaltyArcPoint(End, 0).Equals(Centre + FVector(0, 1300, 0), .1)
			&& PenaltyArcPoint(End, 1).Equals(Centre - FVector(0, 1300, 0), .1));
		TestTrue(TEXT("The apex is 33 m from the endline, towards midfield"),
			PenaltyArcPoint(End, .5).Equals(FVector(End * (GoalLine - 3300), 0, 0), .1));
		const FVector Quarter = PenaltyArcPoint(End, .25);
		TestTrue(TEXT("The curved section remains 13 m from the midpoint of the 20 m line"),
			FMath::IsNearlyEqual(FVector::Dist2D(Centre, Quarter), 1300.0, .1));
	}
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
	AHurlingPracticeController* PrepareDrill(EPracticeDrill Drill)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld() && World->HasBegunPlay())
			{
				auto* PC = World->GetFirstPlayerController<AHurlingPracticeController>();
				auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
				if (PC && Mode && Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					Mode->SetDrill(*PC, Drill);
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

	void TapInput(APlayerController& Controller, const FKey& Key)
	{
		SendInput(Controller, Key, IE_Pressed);
		SendInput(Controller, Key, IE_Released);
	}

	/** Phase 6: a match-stream seed whose first draw (a tackle's success roll) is under any realistic success chance. */
	int32 PracticeTackleWinningSeed()
	{
		constexpr float PracticeTackleRollCeiling = .02f;
		for (int32 Seed = 1;; ++Seed)
		{
			FRandomStream Probe(Seed);
			if (Probe.GetFraction() < PracticeTackleRollCeiling)
			{
				return Seed;
			}
		}
	}

	bool InCameraFrame(const FVector& Point, const FVector& View, const FRotator& Angle, const UCameraComponent& Lens)
	{
		const FVector Offset = Angle.UnrotateVector(Point - View);
		const double SafeHalfWidth = Offset.X * FMath::Tan(FMath::DegreesToRadians(Lens.FieldOfView * .5)) * .90;
		return Offset.X > 0 && FMath::Abs(Offset.Y) < SafeHalfWidth && FMath::Abs(Offset.Z) < SafeHalfWidth / Lens.AspectRatio;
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
				Send(EKeys::Gamepad_LeftShoulder, IE_Released);
				Send(EKeys::Gamepad_RightShoulder, IE_Released);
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
				if (Now - PhaseAt >= 0.95)
				{
					Test.TestTrue(TEXT("Right sprints downfield in screen direction"),
						Player->GetActorLocation().X > Start.X + 150 && FMath::Abs(Player->GetActorLocation().Y - Start.Y) < 20);
					Test.TestTrue(TEXT("Sprint exceeds the run pace"), Player->GetVelocity().Size2D() > 700);
					Send(EKeys::Gamepad_RightShoulder, IE_Pressed);
					PhaseAt = Now;
					++Phase;
				}
				break;
			case 2:
				if (Now - PhaseAt >= .34)
				{
					Test.TestTrue(TEXT("Holding RB loads the sliotar onto the bas"), Ball->GetState() == ESliotarState::Solo);
					Send(EKeys::D, IE_Released);
					Send(EKeys::W, IE_Pressed);
					PhaseAt = Now;
					++Phase;
				}
				break;
			case 3:
				if (!bReleasedSolo && Now - PhaseAt >= 1.15)
				{
					const FVector Bas = Player->GetHurleyBasWorld();
					const FVector Offset = Ball->GetActorLocation() - Bas;
					const FVector Face = Player->IsUsingMetaHumanRig()
						? (Offset.GetSafeNormal())
						: [&]()
						{
							const USkeletalMeshComponent* Body = Player->GetMesh();
							const FVector Shaft = (Bas - Body->GetSocketLocation(TEXT("hurley_grip_r"))).GetSafeNormal();
							const FVector Palm = Body->GetSocketLocation(TEXT("middle_01_r")) - Body->GetSocketLocation(TEXT("hand_r"));
							return FVector::VectorPlaneProject(Palm, Shaft).GetSafeNormal();
						}();
					Test.TestTrue(FString::Printf(TEXT("Held solo keeps the ball above the flat face through the turn (face Z %.2f, offset %s)"),
						Face.Z, *Offset.ToCompactString()),
						Ball->GetState() == ESliotarState::Solo && Ball->GetCarrier() == Player && FMath::Abs(Face.Z) > .90
						&& Offset.Z > BallRadius && FMath::IsNearlyEqual(Offset.Size(), BallRadius + 1.5, 1.0));
					Test.TestTrue(TEXT("The hurler can still run and steer with the ball on the bas"),
						Player->GetActorLocation().Y < Start.Y - 400.0);
					Send(EKeys::Gamepad_RightShoulder, IE_Released);
					bReleasedSolo = true;
				}
				if (bReleasedSolo && Ball->GetState() == ESliotarState::Carried)
				{
					Send(EKeys::W, IE_Released);
					Send(EKeys::LeftShift, IE_Released);
					Test.TestTrue(TEXT("Releasing RB brings the sliotar back to the same hurler's hand"),
						Ball->GetCarrier() == Player && Ball->GetActorLocation().Equals(Player->GetCarryHandWorld(), 2.0));
					CheckCamera(*PC, *Player);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 4:
				if (AtMark(*Player, *Ball))
				{
					Send(EKeys::Gamepad_LeftShoulder, IE_Pressed);
					Tap(EKeys::Gamepad_FaceButton_Right);
					++Phase;
				}
				break;
			case 5:
				if (Ball->GetLastShot().Number == 1 && Ball->GetLastShot().bLanded)
				{
					const FShot& Shot = Ball->GetLastShot();
					Send(EKeys::Gamepad_LeftShoulder, IE_Released);
					Test.TestTrue(TEXT("A bumper-modified tap aims low and scores a goal"), Shot.bGoalAttempt && Shot.Result == EResult::Goal && Shot.Power < 0.1f);
					const double RemainingPace = Ball->GetFlightVelocity().Size2D();
					Test.TestTrue(FString::Printf(TEXT("The goal net stops the low strike (net %d, bounce %.2f m, pace %.1f cm/s)"),
						static_cast<int32>(Shot.Net), Shot.RangeMetres, RemainingPace),
						Shot.Net == EShotNet::Goal && Shot.RangeMetres > 24 && Shot.RangeMetres < 27 && RemainingPace < 150);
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
					Test.TestTrue(TEXT("The separate ball-stop net catches the high strike after the point counts"), Shot.Net == EShotNet::Backstop
						&& Shot.RangeMetres > 28 && Shot.RangeMetres < 32 && Ball->GetFlightVelocity().Size2D() < 150);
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
					const FVector LongShotMark(GoalLine - 4500, 0, CapsuleHalfHeight + 2.0);
					if (!Test.TestTrue(TEXT("Set up the long strike from the 45"), PC->GetPawn()->TeleportTo(LongShotMark, FRotator::ZeroRotator)))
					{
						return true;
					}
					PhaseAt = Now;
					Send(EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					++Phase;
				}
				break;
			case 16:
				if (Now - PhaseAt >= .73)
				{
					Send(EKeys::Gamepad_FaceButton_Right, IE_Released);
					++Phase;
				}
				break;
			case 17:
				if (Ball->GetLastShot().Number == 3 && Ball->GetActorLocation().X > GoalLine - 300)
				{
					Test.TestTrue(TEXT("The wind drifts an otherwise straight long shot"), Ball->GetActorLocation().Y > 13);
					const auto Trail = Ball->GetFlightTrail();
					Test.TestTrue(TEXT("The trail follows recent positions behind the ball"),
						Trail.Num() >= 3 && Trail[0].Position.X < Ball->GetActorLocation().X - 100
						&& Trail.Last().Position.Equals(Ball->GetActorLocation(), 45)
						&& Now - Trail[0].At < AHurlingSliotar::TrailLifetime + .04);
					FVector View;
					FRotator Angle;
					PC->GetPlayerViewPoint(View, Angle);
					const UCameraComponent* Lens = Player->FindComponentByClass<UCameraComponent>();
					if (!Test.TestNotNull(TEXT("The broadcast camera supplies the current lens"), Lens))
					{
						return true;
					}
					const FVector Aim = View + Angle.Vector() * (View.Y / -Angle.Vector().Y);
					const bool bBallInFrame = InCameraFrame(Ball->GetActorLocation(), View, Angle, *Lens);
					const bool bPostsInFrame = InCameraFrame(FVector(GoalLine, -PostOffset, PostHeight), View, Angle, *Lens)
						&& InCameraFrame(FVector(GoalLine, PostOffset, PostHeight), View, Angle, *Lens)
						&& InCameraFrame(FVector(GoalLine, 0, 0), View, Angle, *Lens);
					Test.TestTrue(FString::Printf(TEXT("The camera follows the shot and frames ball and posts (lead %.0f cm, ball %d, posts %d)"),
						Aim.X - Player->GetActorLocation().X, bBallInFrame, bPostsInFrame),
						Aim.X - Player->GetActorLocation().X > 2900 && bBallInFrame && bPostsInFrame);
					const FVector FarUpright = Angle.UnrotateVector(FVector(GoalLine, -PostOffset, PostHeight) - View);
					const FVector NearUpright = Angle.UnrotateVector(FVector(GoalLine, PostOffset, PostHeight) - View);
					Test.TestTrue(TEXT("The goal-end pan keeps the two uprights visibly apart"),
						FMath::Abs(FarUpright.Y * NearUpright.X - NearUpright.Y * FarUpright.X)
						> .018 * FarUpright.X * NearUpright.X);
					++Phase;
				}
				break;
			case 18:
				if (Ball->GetLastShot().bLanded)
				{
					Test.TestTrue(TEXT("The long strike clears the bar"), Ball->GetLastShot().Result == EResult::Point);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 19:
				if (AtMark(*Player, *Ball))
				{
					Test.TestTrue(TEXT("Reset clears the trail rather than drawing back to the mark"), Ball->GetFlightTrail().IsEmpty());
					Tap(EKeys::Gamepad_FaceButton_Right);
					++Phase;
				}
				break;
			case 20:
				if (Ball->GetLastShot().Number == 4 && Ball->GetLastShot().bLanded)
				{
					const FShot& Shot = Ball->GetLastShot();
					Test.TestTrue(TEXT("Unmodified B aims for a point even at tap power"),
						!Shot.bGoalAttempt && Shot.Power < .1f && Shot.Result == EResult::Point);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 21:
				if (AtMark(*Player, *Ball))
				{
					PhaseAt = Now;
					Send(EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					++Phase;
				}
				break;
			case 22:
				if (Now - PhaseAt >= .73)
				{
					Send(EKeys::Gamepad_LeftShoulder, IE_Pressed);
					Send(EKeys::Gamepad_FaceButton_Right, IE_Released);
					++Phase;
				}
				break;
			case 23:
				if (Ball->GetLastShot().Number == 5 && Ball->GetLastShot().bLanded)
				{
					Send(EKeys::Gamepad_LeftShoulder, IE_Released);
					const FShot& Shot = Ball->GetLastShot();
					Test.TestTrue(TEXT("Adding LB during a full charge changes the target, not the power"),
						Shot.bGoalAttempt && Shot.Power > .95f && Shot.Result == EResult::Goal && Shot.SpeedMetresPerSecond > 30);
					Tap(EKeys::R);
					++Phase;
				}
				break;
			case 24:
				if (AtMark(*Player, *Ball))
				{
					if (!Test.TestTrue(TEXT("Set up the close point attempt"),
						PC->GetPawn()->TeleportTo(FVector(GoalLine - 320, 0, CapsuleHalfHeight + 2.0), FRotator::ZeroRotator)))
					{
						return true;
					}
					Tap(EKeys::Gamepad_FaceButton_Right);
					++Phase;
				}
				break;
			case 25:
				if (Ball->GetLastShot().Number == 6 && Ball->GetLastShot().Result != EResult::Unresolved)
				{
					Test.TestTrue(TEXT("An unmodified strike close to goal still aims above the crossbar"),
						Ball->GetLastShot().Result == EResult::Point);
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
			const UCameraComponent* Lens = Player.FindComponentByClass<UCameraComponent>();
			const FVector FromPlayer = Location - Player.GetActorLocation();
			const FVector Feet = Player.GetActorLocation() - FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight);
			const FVector Head = Feet + FVector(0.0, 0.0, 184.5);
			double ScreenHeightPct = 0.0;
			int32 ViewW = 0, ViewH = 0;
			PC.GetViewportSize(ViewW, ViewH);
			FVector2D ScreenFeet = FVector2D::ZeroVector;
			FVector2D ScreenHead = FVector2D::ZeroVector;
			if (ViewW > 0 && ViewH > 0
				&& PC.ProjectWorldLocationToScreen(Feet, ScreenFeet, true)
				&& PC.ProjectWorldLocationToScreen(Head, ScreenHead, true))
			{
				ScreenHeightPct = 100.0 * (ScreenFeet.Y - ScreenHead.Y) / static_cast<double>(ViewH);
			}
			else if (Lens)
			{
				const double Aspect = (ViewW > 0 && ViewH > 0)
					? static_cast<double>(ViewW) / static_cast<double>(ViewH)
					: static_cast<double>(Lens->AspectRatio);
				const auto ProjectY = [&](const FVector& Point)
				{
					const FVector Relative = Rotation.UnrotateVector(Point - Location);
					const double HalfHeight = Relative.X * FMath::Tan(FMath::DegreesToRadians(Lens->FieldOfView * .5)) / Aspect;
					return .5 - .5 * Relative.Z / HalfHeight;
				};
				ScreenHeightPct = 100.0 * (ProjectY(Feet) - ProjectY(Head));
			}
			Test.AddInfo(FString::Printf(TEXT("Broadcast CheckCamera: FromPlayer=%s, pitch=%.1f, FOV=%.1f, playerHeight=%.2f%% (viewport=%dx%d)"),
				*FromPlayer.ToCompactString(), Rotation.Pitch, Lens ? Lens->FieldOfView : 0.f, ScreenHeightPct, ViewW, ViewH));
			Test.TestTrue(FString::Printf(TEXT("Midfield framing stays side-on from the tightened broadcast gantry (%s, pitch %.1f, FOV %.1f)"),
				*FromPlayer.ToCompactString(), Rotation.Pitch, Lens ? Lens->FieldOfView : 0.f),
				Lens && Lens->FieldOfView >= 40.f && Lens->FieldOfView <= 46.f
				&& FMath::IsNearlyEqual(Rotation.Yaw, HurlingPractice::BroadcastYaw, 3.0) && Rotation.Pitch >= -28.0 && Rotation.Pitch <= -21.0
				&& FromPlayer.Y > 2100 && FromPlayer.Y < 2750 && FromPlayer.Z > 980 && FromPlayer.Z < 1380);
			Test.TestTrue(FString::Printf(TEXT("Broadcast midfield player screen height stays within 11-15%% (measured %.2f%%)"),
				ScreenHeightPct), ScreenHeightPct >= 11.0 && ScreenHeightPct <= 15.0);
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
		const double Deadline = FPlatformTime::Seconds() + 24.0;
		int32 Phase = 0;
		FVector Start = FVector::ZeroVector;
		double PhaseAt = 0;
		bool bReleasedSolo = false;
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

	class FPlayContactDrill : public IAutomationLatentCommand
	{
	public:
		FPlayContactDrill(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPlayer* Controlled = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			AHurlingPracticeMode* Mode = Controlled ? Controlled->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Test.TestNotNull(TEXT("Contact drill has a possessed hurler and mode"), Mode))
			{
				return true;
			}
			const AHurlingSliotar* Ball = Mode->GetSliotar();
			const auto& Stats = Mode->GetContest();
			const double Now = Controlled->GetWorld()->GetTimeSeconds();
			if (Now - PhaseAt > 4.0 && Phase != EPhase::Start)
			{
				SendInput(*PC, EKeys::D, IE_Released);
				SendInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
				Test.AddError(FString::Printf(TEXT("Contact phase %d timed out. Links %d, tackles %d, blocks %d, ball state %d."),
					static_cast<int32>(Phase), Stats.Links, Stats.Tackles, Stats.Blocks, static_cast<int32>(Ball->GetState())));
				return true;
			}

			const auto& Defenders = Mode->GetDefenders();
			AHurlingPlayer* Rival = Defenders.IsEmpty() ? nullptr : Defenders[0].Get();
			switch (Phase)
			{
			case EPhase::Start:
				if (!Test.TestTrue(TEXT("The drill starts in possession with a distinct ally and three defenders"),
					Mode->IsContactDrill() && Ball->GetCarrier() == Controlled && Rival && !Rival->IsHome()
					&& Mode->GetTeammate(*Controlled) && Mode->GetTeammate(*Controlled) != Rival
					&& Defenders.Num() == 3 && Defenders[1] && Defenders[2]))
				{
					return true;
				}
				Test.TestTrue(TEXT("There is defensive cover on both sides of the central defender"),
					Defenders[1]->GetActorLocation().Y < Rival->GetActorLocation().Y - 500
					&& Defenders[2]->GetActorLocation().Y > Rival->GetActorLocation().Y + 500);
				Captain = Controlled;
				Runner = Mode->GetTeammate(*Controlled);
				TapInput(*PC, EKeys::Tab);
				Next(EPhase::Link, Now);
				break;
			case EPhase::Link:
				if (Now - PhaseAt >= .16)
				{
					Test.TestTrue(TEXT("Manual switch cannot abandon your side's possession"), Controlled == Captain.Get());
					Test.TestTrue(TEXT("The off-ball teammate makes a run"), Runner->GetVelocity().Size2D() > 80);
					TapInput(*PC, EKeys::Gamepad_FaceButton_Bottom);
					Next(EPhase::Receive, Now);
				}
				break;
			case EPhase::Receive:
				if (Stats.Links == 1)
				{
					Test.TestTrue(TEXT("Receiving transfers both the sliotar and control"), Ball->GetCarrier() == Runner.Get()
						&& Controlled == Runner.Get() && !Captain->HasSliotar());
					Test.TestTrue(TEXT("Switching possession keeps the runner moving"), Controlled->GetVelocity().Size2D() > 45);
					TapInput(*PC, EKeys::K);
					Next(EPhase::Finish, Now);
				}
				break;
			case EPhase::Finish:
				if (Ball->GetLastShot().Number == 1)
				{
					Test.TestTrue(TEXT("The receiver can strike without returning control to the captain"),
						Ball->GetLauncher() == Runner.Get() && Ball->GetCarrier() == nullptr && Controlled == Runner.Get());
					TapInput(*PC, EKeys::C);
					Next(EPhase::Guard, Now);
				}
				break;
			case EPhase::Guard:
				if (Rival && Ball->GetCarrier() == Rival)
				{
					Test.TestTrue(TEXT("Defensive reset returns control to the captain"), Controlled == Captain.Get());
					SendInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
					Next(EPhase::Block, Now);
				}
				break;
			case EPhase::Block:
				if (Stats.Blocks == 1)
				{
					Test.TestTrue(TEXT("A guarded clearance deflects into a loose ball"), Ball->GetLauncher() == Rival
						&& Ball->GetState() == ESliotarState::Loose && Ball->GetCarrier() == nullptr);
					SendInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
					TapInput(*PC, EKeys::C);
					Next(EPhase::Unguarded, Now);
				}
				break;
			case EPhase::Unguarded:
				if (Ball->GetState() == ESliotarState::Pass && Ball->GetActorLocation().X < StartX - 160)
				{
					Test.TestEqual(TEXT("An unguarded clearance flies past without a free block"), Stats.Blocks, 1);
					TapInput(*PC, EKeys::C);
					Next(EPhase::Whiff, Now);
				}
				break;
			case EPhase::Whiff:
				if (Ball->GetCarrier() == Rival)
				{
					TapInput(*PC, EKeys::E);
					Next(EPhase::Chase, Now);
				}
				break;
			case EPhase::Chase:
				if (Now - PhaseAt >= .22)
				{
					Test.TestTrue(TEXT("An out-of-reach poke does not take possession"), Stats.Tackles == 0 && Ball->GetCarrier() == Rival);
					SendInput(*PC, EKeys::D, IE_Pressed);
					Next(EPhase::Tackle, Now);
				}
				break;
			case EPhase::Tackle:
				if (Ball->GetCarrier() == Rival && FVector::Dist2D(Controlled->GetActorLocation(), Rival->GetActorLocation()) < 158)
				{
					// Phase 6: the stick cannot win a ball in the hand, so the rival goes on a solo; the flick lands as the
					// sliotar settles on his bas. The match stream is seeded so the flick's success roll comes up.
					Rival->TrySolo();
					Mode->SeedMatchAIRng(PracticeTackleWinningSeed());
					TapInput(*PC, EKeys::Gamepad_FaceButton_Left);
					Next(EPhase::PokeHit, Now);
				}
				break;
			case EPhase::PokeHit:
				if (Stats.Tackles == 1)
				{
					Test.TestTrue(TEXT("The close flick knocks the sliotar off the bas"), Ball->GetState() == ESliotarState::Loose);
					SendInput(*PC, EKeys::D, IE_Released);
					TapInput(*PC, EKeys::C);
					Next(EPhase::Nudge, Now);
				}
				break;
			case EPhase::Nudge:
				if (Ball->GetCarrier() == Rival)
				{
					StageContact(*Controlled, *Rival, FVector(-123, 0, 0), 0.0, FVector::ZeroVector);
					// Phase 6: B (K on the keyboard) off the ball is the shoulder.
					TapInput(*PC, EKeys::K);
					Next(EPhase::NudgeHit, Now);
				}
				break;
			case EPhase::NudgeHit:
				if (Stats.Nudges == 1)
				{
					Test.TestTrue(TEXT("A low-speed nudge does not dispossess the rival"), Ball->GetCarrier() == Rival && Stats.Tackles == 1);
					TapInput(*PC, EKeys::C);
					Next(EPhase::Shoulder, Now);
				}
				break;
			case EPhase::Shoulder:
				if (Ball->GetCarrier() == Rival)
				{
					StageContact(*Controlled, *Rival, FVector(0, -141, 0), 90.0, FVector(0, 570, 0));
					Mode->SeedMatchAIRng(PracticeTackleWinningSeed());
					TapInput(*PC, EKeys::Gamepad_FaceButton_Right);
					Next(EPhase::ShoulderHit, Now);
				}
				break;
			case EPhase::ShoulderHit:
				if (Stats.Shoulders == 1)
				{
					Test.TestTrue(TEXT("A committed side-on shoulder knocks the sliotar loose"),
						Stats.Tackles == 2 && Ball->GetState() == ESliotarState::Loose);
					TapInput(*PC, EKeys::Gamepad_LeftThumbstick);
					Next(EPhase::Select, Now);
				}
				break;
			case EPhase::Select:
				if (Controlled == Runner.Get())
				{
					TapInput(*PC, EKeys::M);
					Next(EPhase::Solo, Now);
				}
				break;
			case EPhase::Solo:
				if (!Mode->IsContactDrill())
				{
					Test.TestTrue(TEXT("Solo toggle restores the original hurler, no bots, and the ball"),
						Controlled == Captain.Get() && Ball->GetCarrier() == Controlled && Defenders.IsEmpty()
						&& !Mode->GetTeammate(*Controlled) && !Mode->GetKeeper());
					return true;
				}
				break;
			}
			return false;
		}

	private:
		enum class EPhase : uint8
		{
			Start, Link, Receive, Finish, Guard, Block, Unguarded, Whiff, Chase, Tackle, PokeHit,
			Nudge, NudgeHit, Shoulder, ShoulderHit, Select, Solo
		};

		void Next(EPhase NewPhase, double Now)
		{
			Phase = NewPhase;
			PhaseAt = Now;
		}

		void StageContact(AHurlingPlayer& Controlled, const AHurlingPlayer& Rival, const FVector& Offset,
			double Yaw, const FVector& Velocity)
		{
			Test.TestTrue(TEXT("Stage a clear contact angle"), Controlled.ResetAt(FTransform(FRotator(0, Yaw, 0),
				Rival.GetActorLocation() + Offset + FVector(0, 0, 2))));
			Controlled.GetCharacterMovement()->Velocity = Velocity;
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPlayer> Captain;
		TWeakObjectPtr<AHurlingPlayer> Runner;
		EPhase Phase = EPhase::Start;
		double PhaseAt = 0.0;
	};

	class FPlayGoalEnd : public IAutomationLatentCommand
	{
	public:
		FPlayGoalEnd(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPlayer* Shooter = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			auto* Mode = Shooter ? Shooter->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Test.TestNotNull(TEXT("Goal end drill has a mode"), Mode) || !Mode->GetKeeper() || Mode->GetDefenders().IsEmpty())
			{
				Test.AddError(TEXT("The keeper or field defender did not spawn."));
				return true;
			}
			AHurlingSliotar* Ball = Mode->GetSliotar();
			const FShot& Shot = Ball->GetLastShot();
			const double Now = Shooter->GetWorld()->GetTimeSeconds();
			if (FPlatformTime::Seconds() > Deadline)
			{
				SendInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				Test.AddError(FString::Printf(TEXT("Goal end stalled at phase %d (shot %d, result %d, net %d, ball state %d)."),
					Phase, Shot.Number, static_cast<int32>(Shot.Result), static_cast<int32>(Shot.Net), static_cast<int32>(Ball->GetState())));
				return true;
			}
			if (Phase == 0)
			{
				const AHurlingPlayer* Keeper = Mode->GetKeeper();
				Test.TestTrue(TEXT("A distinct defending keeper starts in front of the goal"),
					Keeper->IsKeeper() && !Keeper->IsHome() && Keeper->GetActorLocation().X < GoalLine
					&& Keeper->GetActorLocation().X > GoalLine - 200);
				PhaseAt = Now;
				++Phase;
			}
			else if (Phase == 1)
			{
				if (Now - PhaseAt < 1.18)
				{
					SendInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, -1.f);
				}
				else
				{
					SendInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
					PhaseAt = Now;
					++Phase;
				}
			}
			else if (Phase == 2 && Now - PhaseAt >= .36)
			{
				const FVector KeeperPosition = Mode->GetKeeper()->GetActorLocation();
				Test.TestTrue(FString::Printf(TEXT("The keeper tracks a wide carry before the shot (Y %.0f cm)"), KeeperPosition.Y),
					Shooter->GetActorLocation().Y > 470 && KeeperPosition.Y > 200 && KeeperPosition.Y < GoalHalfWidth);
				const auto& Defenders = Mode->GetDefenders();
				Test.TestTrue(TEXT("Pressure advances and cover stays spread as the attack moves wide"),
					Defenders.Num() == 3 && Defenders[0]->GetActorLocation().X < StartX + 1080
					&& Defenders[2]->GetActorLocation().Y - Defenders[1]->GetActorLocation().Y > 1350);
				Mode->ResetDrill(*PC, false);
				StageFinish(*Mode, *Shooter, 0);
				SendInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
				TapInput(*PC, EKeys::Gamepad_FaceButton_Right);
				++Phase;
			}
			else if (Phase == 3 && Shot.Number == 1 && Shot.Result != EResult::Unresolved)
			{
				Test.TestTrue(TEXT("A low shot down the middle is parried back before the goal line"),
					Shot.Result == EResult::Saved && Ball->GetState() == ESliotarState::Loose
					&& Ball->GetActorLocation().X < GoalLine && Ball->GetFlightVelocity().X < 0);
				PhaseAt = Now;
				++Phase;
			}
			else if (Phase == 4 && Now - PhaseAt >= .16)
			{
				Test.TestTrue(TEXT("A save includes a visible lateral lunge"), FMath::Abs(Mode->GetKeeper()->GetActorLocation().Y) > 20);
				Mode->ResetDrill(*PC, false);
				// Phase 4 keeper: a soft tap into the corner is now reachable, so strike it hard and low (right stick down).
				StageFinish(*Mode, *Shooter, 28);
				SendInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Pressed);
				SendInput(*PC, EKeys::Gamepad_RightY, IE_Axis, -1.f);
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
				CornerChargeAt = Now;
				++Phase;
			}
			else if (Phase == 5 && CornerChargeAt.IsSet())
			{
				SendInput(*PC, EKeys::Gamepad_RightY, IE_Axis, -1.f);
				if (Now - CornerChargeAt.GetValue() >= .73)
				{
					SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
					CornerChargeAt.Reset();
				}
			}
			else if (Phase == 5 && Shot.Number == 2 && (Shot.bLanded || Shot.Result == EResult::Saved || Shot.Result == EResult::Blocked))
			{
				SendInput(*PC, EKeys::Gamepad_RightY, IE_Axis, 0.f);
				if (Shot.bLanded && !GoalLandedAt.IsSet())
				{
					GoalLandedAt = Now;
				}
				if (GoalLandedAt.IsSet() && Now - GoalLandedAt.GetValue() < .28)
				{
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("A hard, low shot into the open corner beats the keeper and reaches the goal net (result %d, net %d, %.1f m/s, ball %s)"),
					static_cast<int32>(Shot.Result), static_cast<int32>(Shot.Net), Shot.SpeedMetresPerSecond, *Ball->GetActorLocation().ToCompactString()),
					Shot.Result == EResult::Goal && Shot.Net == EShotNet::Goal);
				const UCameraComponent* Lens = Shooter->FindComponentByClass<UCameraComponent>();
				FVector View;
				FRotator Angle;
				PC->GetPlayerViewPoint(View, Angle);
				const FVector NearPost = Angle.UnrotateVector(FVector(GoalLine, PostOffset, PostHeight) - View);
				const double HalfWidth = Lens ? NearPost.X * FMath::Tan(FMath::DegreesToRadians(Lens->FieldOfView * .5f)) : 0;
				Test.TestTrue(TEXT("A scored low shot holds the goal in frame after touching down"),
					Ball->HasRecentNetContact() && NearPost.X > 0 && FMath::Abs(NearPost.Y) < HalfWidth);
				SendInput(*PC, EKeys::Gamepad_LeftShoulder, IE_Released);
				Mode->ResetDrill(*PC, false);
				Test.TestFalse(TEXT("Reset clears the goal-end camera hold"), Ball->HasRecentNetContact());
				StageFinish(*Mode, *Shooter, 0);
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
				PhaseAt = Now;
				++Phase;
			}
			else if (Phase == 6 && Now - PhaseAt >= .73)
			{
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				++Phase;
			}
			else if (Phase == 7 && Shot.Number == 3 && (Shot.bLanded || Shot.Result == EResult::Saved || Shot.Result == EResult::Blocked))
			{
				Test.TestTrue(TEXT("The keeper does not stop a point and the backstop catches the strike"),
					Shot.Result == EResult::Point && Shot.Net == EShotNet::Backstop);
				Mode->ResetDrill(*PC, false);
				Ball->KnockLoose(FVector(GoalLine - 240, 110, 30), FVector::ZeroVector);
				++Phase;
			}
			else if (Phase == 8 && Ball->GetCarrier() == Mode->GetKeeper())
			{
				Test.TestTrue(TEXT("On a gather, the player retains control of the attacker"), PC->GetPawn() == Shooter);
				++Phase;
			}
			else if (Phase == 9 && Ball->GetLauncher() == Mode->GetKeeper())
			{
				Test.TestTrue(TEXT("The keeper clears the gathered ball back upfield"),
					Ball->GetState() == ESliotarState::Pass && Ball->GetFlightVelocity().X < -1000);
				return true;
			}
			return false;
		}

	private:
		void StageFinish(AHurlingPracticeMode& Mode, AHurlingPlayer& Shooter, double AimYaw)
		{
			FTransform Mark = HurlingPractice::StartTransform();
			bool bClearLane = true;
			int32 Index = 0;
			for (AHurlingPlayer* Defender : Mode.GetDefenders())
			{
				bClearLane &= Defender->ResetAt(FTransform(Mark.GetLocation() + FVector(-1400, 1200 + 500 * Index++, 0)));
			}
			Mark.SetRotation(FRotator(0, AimYaw, 0).Quaternion());
			const bool bShooterReady = Shooter.ResetAt(Mark);
			Test.TestTrue(TEXT("Stage the shooter with a clear lane to the keeper"), bClearLane && bShooterReady);
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 17.0;
		int32 Phase = 0;
		double PhaseAt = 0.0;
		TOptional<double> GoalLandedAt;
		TOptional<double> CornerChargeAt;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingLoopTest, "Hurling.Practice.BroadcastControlLoop",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingLoopTest::RunTest(const FString&)
{
	if (auto* Controller = PrepareDrill(EPracticeDrill::Solo))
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
	if (auto* Controller = PrepareDrill(EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckAnalogMotion(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingContactTest, "Hurling.Practice.TeamContactLoop",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingContactTest::RunTest(const FString&)
{
	if (auto* Controller = PrepareDrill(EPracticeDrill::Contact))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FPlayContactDrill(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingGoalEndTest, "Hurling.Practice.GoalEnd",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlingGoalEndTest::RunTest(const FString&)
{
	if (auto* Controller = PrepareDrill(EPracticeDrill::Contact))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FPlayGoalEnd(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

namespace
{
	class FFirstTouchRep : public IAutomationLatentCommand
	{
	public:
		FFirstTouchRep(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController) {}

		bool Update() override
		{
			using namespace HurlingPractice;
			auto* PC = Controller.Get();
			auto* Controlled = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			auto* Mode = Controlled ? Controlled->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Test.TestNotNull(TEXT("The first-touch drill has a possessed hurler"), Mode))
			{
				return true;
			}
			auto* Ball = Mode->GetSliotar();
			const double Now = Controlled->GetWorld()->GetTimeSeconds();
			if (FPlatformTime::Seconds() > Deadline)
			{
				SendInput(*PC, EKeys::D, IE_Released);
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				Test.AddError(FString::Printf(TEXT("First-touch rep stalled at phase %d (ball %d, links %d)."),
					Phase, static_cast<int32>(Ball->GetState()), Mode->GetContest().Links));
				return true;
			}
			switch (Phase)
			{
			case -1:
				if (Now - ReadyAt < .45)
				{
					break;
				}
				Test.TestTrue(TEXT("The clock and sliotar stay put until the player starts"),
					Mode->GetRepTimeLeft() >= 30.f && Ball->GetFlightVelocity().Size2D() < 5
					&& FMath::Abs(Ball->GetActorLocation().X - (GoalLine - 4500)) < 10);
				SendInput(*PC, EKeys::D, IE_Pressed);
				Phase = 1;
				break;
			case 0:
				if (!Test.TestTrue(TEXT("The drill opens with two defenders and a loose ball near the 45"),
					Mode->IsFirstTouchDrill() && Mode->GetDefenders().Num() == 2 && Ball->GetState() == ESliotarState::Loose
					&& FMath::Abs(Ball->GetActorLocation().X - (GoalLine - 4500)) < 30))
				{
					return true;
				}
				Captain = Controlled;
				Runner = Mode->GetTeammate(*Controlled);
				ReadyAt = Now;
				Phase = -1;
				break;
			case 1:
				if (FVector::Dist2D(Ball->GetActorLocation(), Controlled->GetActorLocation()) < 158)
				{
					TapInput(*PC, EKeys::Gamepad_FaceButton_Left);
					++Phase;
				}
				break;
			case 2:
				if (Ball->GetCarrier() == Controlled)
				{
					CarriedFromX = Controlled->GetActorLocation().X;
					++Phase;
				}
				break;
			case 3:
				if (Controlled->GetActorLocation().X > CarriedFromX + 100)
				{
					Test.TestTrue(TEXT("A scoop can turn into a carry, not just a pass"), Ball->GetCarrier() == Controlled);
					SendInput(*PC, EKeys::D, IE_Released);
					TapInput(*PC, EKeys::Gamepad_FaceButton_Bottom);
					++Phase;
				}
				break;
			case 4:
				if (Ball->GetReceiver() == Runner.Get()
					&& FVector::Dist(Ball->GetActorLocation(), Runner->GetActorLocation() + FVector(0, 0, 33)) < 395)
				{
					Test.TestTrue(TEXT("The shot is pressed before the catch"), !Ball->IsInPossession() && Controlled == Captain.Get());
					TapInput(*PC, EKeys::Gamepad_FaceButton_Right);
					++Phase;
				}
				break;
			case 5:
				if (Ball->GetCarrier() == Runner.Get())
				{
					Test.TestTrue(TEXT("The receiver keeps their stride through the handoff"),
						Controlled == Runner.Get() && Controlled->GetVelocity().Size2D() > 45);
					CaughtAt = Now;
					++Phase;
				}
				break;
			case 6:
				if (Ball->GetLastShot().Number == 1)
				{
					// Phase 6 makes the toss a readable 0.25-0.4 s. The old 0.3 s budget allowed about 0.16 s beyond its 0.14 s toss.
					const double FirstTouchBudget = .16 + Runner->GetTossWindowSec();
					UE_LOG(LogTemp, Display, TEXT("[PT6] FirstTouchRep: catch to launch %.3f s (toss %.3f s, budget %.3f s)"),
						Now - CaughtAt, Runner->GetTossWindowSec(), FirstTouchBudget);
					Test.TestTrue(TEXT("The buffered strike comes from the receiver on the first touch"),
						Ball->GetLauncher() == Runner.Get() && Now - CaughtAt < FirstTouchBudget && !Ball->GetLastShot().bGoalAttempt);
					Mode->ResetDrill(*PC, false);
					// Stage a loss of possession without resetting the rep after it happens.
					Ball->GiveTo(*Mode->GetDefenders()[0]);
					TapInput(*PC, EKeys::Gamepad_LeftThumbstick);
					++Phase;
				}
				break;
			case 7:
				if (Controlled == Runner.Get())
				{
					Test.TestTrue(TEXT("A turnover keeps the rep live and allows a manual switch"), !Mode->IsRepFinished());
					Ball->KnockLoose(FVector(3000, Touchline + 100, BallRadius + 10), FVector::ZeroVector);
					++Phase;
				}
				break;
			case 8:
				if (Mode->IsRepFinished())
				{
					Test.TestTrue(TEXT("Crossing the touchline ends the rep"), FString(Mode->GetRepResult()) == TEXT("BALL OUT"));
					TapInput(*PC, EKeys::Gamepad_Special_Left);
					++Phase;
				}
				break;
			case 9:
				if (!Mode->IsRepFinished())
				{
					Test.TestTrue(TEXT("View restores the captain, loose ball and clock"), Controlled == Captain.Get()
						&& Ball->GetState() == ESliotarState::Loose && Mode->GetRepTimeLeft() > 29.8f);
					Ball->GiveTo(*Controlled);
					TapInput(*PC, EKeys::Gamepad_FaceButton_Bottom);
					++Phase;
				}
				break;
			case 10:
				if (Ball->GetReceiver() == Runner.Get())
				{
					HeldAt = Now;
					SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					++Phase;
				}
				break;
			case 11:
				if (Ball->GetCarrier() == Runner.Get())
				{
					Test.TestTrue(TEXT("A held shot charge transfers across the catch without resetting"),
						Controlled == Runner.Get() && Controlled->IsChargingShot() && Controlled->GetShotPower() > .2f);
					++Phase;
				}
				break;
			case 12:
				if (Now - HeldAt > .74)
				{
					Test.TestEqual(TEXT("Holding through the catch does not release the shot"), Ball->GetLastShot().Number, 0);
					SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
					++Phase;
				}
				break;
			case 13:
				if (Ball->GetLastShot().Number == 1)
				{
					Test.TestTrue(TEXT("Release after the catch strikes with the retained charge"),
						Ball->GetLauncher() == Runner.Get() && Ball->GetLastShot().Power > .95f);
					return true;
				}
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPlayer> Captain, Runner;
		const double Deadline = FPlatformTime::Seconds() + 13.0;
		double CarriedFromX = 0.0;
		double CaughtAt = 0.0;
		double HeldAt = 0.0;
		double ReadyAt = 0.0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAshfieldFirstTouchTest, "Hurling.Practice.FirstTouchRep",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FAshfieldFirstTouchTest::RunTest(const FString&)
{
	if (auto* Controller = PrepareDrill(EPracticeDrill::FirstTouch))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FFirstTouchRep(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

namespace
{
	// The skeleton contract (sockets), the carried sliotar riding the left hand, the gait animating the legs, and a
	// charged strike whose hurley sweet spot meets the sliotar. The clip checks only run once clips are imported.
	class FCheckHurlerAnimation : public IAutomationLatentCommand
	{
	public:
		FCheckHurlerAnimation(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			APlayerController* PC = Controller.Get();
			AHurlingPlayer* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			const AHurlingSliotar* Ball = Player ? Player->GetSliotar() : nullptr;
			if (!Test.TestNotNull(TEXT("The drill has a hurler and a sliotar"), Ball))
			{
				return true;
			}
			USkeletalMeshComponent* Body = Player->GetMesh();
			const double Now = FPlatformTime::Seconds();
			if (Now > Deadline)
			{
				SendInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, 0.f);
				SendInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis, 0.f);
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				Test.AddError(FString::Printf(TEXT("The animation check did not finish (phase %d)."), Phase));
				return true;
			}
			const FName Hand(TEXT("ball_carry_l")), Bas(TEXT("hurley_bas_r"));
			const bool bMetaHuman = Player->IsUsingMetaHumanRig();
			const USkeletalMeshComponent* VisualBody = (bMetaHuman && Player->GetMetaHumanRig() && Player->GetMetaHumanRig()->GetMetaHumanBody())
				? static_cast<const USkeletalMeshComponent*>(Player->GetMetaHumanRig()->GetMetaHumanBody())
				: Body;
			switch (Phase)
			{
			case 0:
			{
				Test.TestNotNull(TEXT("The hurler has a skeletal mesh"), VisualBody->GetSkeletalMeshAsset());
				if (bMetaHuman)
				{
					for (const TCHAR* Socket : {TEXT("BallCarry_L"), TEXT("HurleyGrip_R"), TEXT("HelmetMount"), TEXT("foot_l"), TEXT("foot_r")})
					{
						Test.TestTrue(FString::Printf(TEXT("The MetaHuman skeleton exposes %s"), Socket), VisualBody->DoesSocketExist(Socket));
					}
					const UHurlMetaHumanRigComponent* MHRig = Player->GetMetaHumanRig();
					Test.TestTrue(TEXT("The MetaHuman holds a hurley with Bas and GripL sockets"),
						MHRig && MHRig->GetHurleyMesh() && MHRig->GetHurleyMesh()->GetStaticMesh()
						&& MHRig->GetHurleyMesh()->DoesSocketExist(TEXT("Bas"))
						&& MHRig->GetHurleyMesh()->DoesSocketExist(TEXT("GripL")));
					Test.TestTrue(TEXT("The MetaHuman wears a GAA helmet"),
						MHRig && MHRig->GetHelmetMesh() && MHRig->GetHelmetMesh()->GetStaticMesh());
				}
				else
				{
					for (const TCHAR* Socket : {TEXT("ball_carry_l"), TEXT("hurley_grip_r"), TEXT("hurley_bas_r"), TEXT("foot_l"), TEXT("foot_r")})
					{
						Test.TestTrue(FString::Printf(TEXT("The skeleton exposes %s"), Socket), Body->DoesSocketExist(Socket));
					}
					TInlineComponentArray<UStaticMeshComponent*> Gear;
					Player->GetComponents(Gear);
					const auto HasGear = [&Gear, Body](FName Socket, FName Shape)
					{
						return Gear.ContainsByPredicate([Body, Socket, Shape](const UStaticMeshComponent* Part)
						{
							return Part->GetAttachParent() == Body && Part->GetAttachSocketName() == Socket
								&& Part->IsVisible() && Part->GetStaticMesh() && Part->GetStaticMesh()->GetFName() == Shape;
						});
					};
					Test.TestTrue(TEXT("The player holds a hurley in the animated grip"),
						Body->GetMaterialIndex(TEXT("Hurley")) != INDEX_NONE || HasGear(TEXT("hurley_grip_r"), TEXT("SM_AshfieldHurley")));
					Test.TestTrue(TEXT("The player wears a helmet with a face cage"),
						(Body->GetMaterialIndex(TEXT("Helmet")) != INDEX_NONE && Body->GetMaterialIndex(TEXT("Cage")) != INDEX_NONE)
						|| (HasGear(TEXT("head"), TEXT("SM_Helmet")) && HasGear(TEXT("head"), TEXT("SM_Grille"))));
					const int32 Numbers = Body->GetMaterialIndex(TEXT("Numbers"));
					if (Numbers != INDEX_NONE)
					{
						const UMaterialInterface* Shirt = Body->GetMaterial(Body->GetMaterialIndex(TEXT("Jersey")));
						const UMaterialInterface* Digits = Body->GetMaterial(Numbers);
						Test.TestTrue(TEXT("The hero uses the authored cloth and masked shirt numbers rather than the flat prototype tint"),
							Shirt && Shirt->GetMaterial()->GetFName() == TEXT("M_HurlerJersey")
							&& Digits && Digits->GetMaterial()->GetFName() == TEXT("M_HurlerNumbers"));
					}
				}
				const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Body->GetAnimInstance());
				Test.TestNotNull(TEXT("The hurler runs the C++ animation instance"), Anim);
				bClips = Anim && Anim->HasClips();
				PhaseAt = Now;
				Phase = 1;
				break;
			}
			case 1:
				if (Now - PhaseAt >= .6)
				{
					if (Player->HasSliotar())
					{
						Test.TestTrue(TEXT("A carried sliotar rides the left hand"),
							FVector::Dist(Ball->GetActorLocation(), Player->GetCarryHandWorld()) < 12.0);
					}
					if (!bClips || !Player->HasSliotar())
					{
						return true;
					}
					SendInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, 1.f);
					SendInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis, .7f);
					PhaseAt = Now;
					Phase = 2;
				}
				break;
			case 2:
			{
				const FVector Stride = VisualBody->GetSocketLocation(TEXT("foot_l")) - VisualBody->GetSocketLocation(TEXT("foot_r"));
				Stretch = FMath::Max(Stretch, FMath::Abs(FVector::DotProduct(Stride, Player->GetActorForwardVector())));
				if (Player->HasSliotar())
				{
					Test.TestTrue(TEXT("The sliotar stays in the hand while running"),
						FVector::Dist(Ball->GetActorLocation(), Player->GetCarryHandWorld()) < 14.0);
				}
				if (Now - PhaseAt >= 2.2)
				{
					Test.TestTrue(FString::Printf(TEXT("The running gait opens the stride (%.0f cm)"), Stretch), Stretch > 30.0);
					SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
					PhaseAt = Now;
					Phase = 3;
				}
				break;
			}
			case 3:
				if (Now - PhaseAt >= .5)
				{
					SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
					PhaseAt = Now;
					Phase = 4;
				}
				break;
			case 4:
			{
				if (Ball->GetState() == ESliotarState::Shot || Now - PhaseAt > 2.0)
				{
					const double Gap = FVector::Dist(Ball->GetShotOrigin(), Player->GetHurleyBasWorld());
					UE_LOG(LogTemp, Display, TEXT("[PT4] RunningStrikeContact: launch %.2f m/s from %.0f cm, %.1f cm from the posed bas"),
						Ball->GetLastShot().SpeedMetresPerSecond, Ball->GetShotOrigin().Z, Gap);
					Test.TestTrue(FString::Printf(TEXT("A running strike launches from the posed hurley sweet spot (gap %.1f cm)"), Gap),
						Ball->GetState() == ESliotarState::Shot && Gap < 22.0);
					const FVector Lead = VisualBody->GetSocketLocation(TEXT("foot_l"));
					const FVector Rear = VisualBody->GetSocketLocation(TEXT("foot_r"));
					const double Step = FVector::DotProduct(Lead - Rear, Player->GetActorForwardVector());
					const double Pace = Player->GetVelocity().Size2D();
					Test.TestTrue(FString::Printf(TEXT("The running point strike braces without stopping (lead %.1f cm, speed %.1f cm/s)"),
						Step, Pace), (bMetaHuman ? (Step > 10.0) : (Step > 30.0)) && Pace > 100.0 && Pace < 450.0);
					SendInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, 0.f);
					SendInput(*PC, EKeys::Gamepad_RightTriggerAxis, IE_Axis, 0.f);
					PhaseAt = Now;
					Phase = 5;
				}
				break;
			}
			case 5:
			{
				const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Body->GetAnimInstance());
				const bool bSettledOffBall = Anim && !Player->HasSliotar()
					&& Anim->GetInput().CarryAlpha < 0.05f
					&& Anim->GetInput().GuardAlpha < 0.05f
					&& Anim->GetInput().ActionWeight < 0.05f
					&& Anim->GetInput().SkillOverlayWeight < 0.05f;
				if ((bSettledOffBall && Now - PhaseAt >= 0.45) || Now - PhaseAt >= 2.2)
				{
					const FTransform MeshInv = VisualBody->GetComponentTransform().Inverse();
					const FVector HandCS = MeshInv.TransformPosition(VisualBody->GetSocketLocation(TEXT("hand_r")));
					const FVector GripCS = MeshInv.TransformPosition(Player->GetHurleyGripWorld());
					const FVector BasCS = MeshInv.TransformPosition(Player->GetHurleyBasWorld());
					const FVector ShaftDir = (BasCS - GripCS).GetSafeNormal();
					const double PitchDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(ShaftDir.Z, -1.0, 1.0)));
					Test.AddInfo(FString::Printf(
						TEXT("Off-ball hurley carry: hand=%s, bas=%s, shaft=%s, pitch=%.1f deg"),
						*HandCS.ToCompactString(), *BasCS.ToCompactString(), *ShaftDir.ToCompactString(), PitchDeg));
					if (bMetaHuman)
					{
						Test.TestTrue(FString::Printf(
							TEXT("MetaHuman off-ball hurley carry sits forward-down clear of turf (pitch %.1f deg, basZ %.1f)"),
							PitchDeg, BasCS.Z),
							bSettledOffBall && PitchDeg <= -5.0 && PitchDeg >= -65.0 && BasCS.Z >= 12.0);
					}
					else
					{
						Test.TestTrue(FString::Printf(
							TEXT("Off-ball hurley carry angles forward-down clear of leg and turf (pitch %.1f deg, handX %.1f, basX %.1f, basZ %.1f)"),
							PitchDeg, HandCS.X, BasCS.X, BasCS.Z),
							bSettledOffBall && PitchDeg <= -18.0 && PitchDeg >= -35.0
							&& ShaftDir.Y > 0.65 && HandCS.X <= -17.0 && BasCS.X <= -17.0 && BasCS.Z >= 34.0);
					}
					return true;
				}
				break;
			}
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 12.0;
		double PhaseAt = 0.0;
		double Stretch = 0.0;
		int32 Phase = 0;
		bool bClips = false;
	};

	class FCheckStrikeFootwork : public IAutomationLatentCommand
	{
	public:
		FCheckStrikeFootwork(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			auto* PC = Controller.Get();
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Test.TestNotNull(TEXT("The footwork review has a player and drill"), Player) || !Mode)
			{
				return true;
			}
			auto* Ball = Mode->GetSliotar();
			const USkeletalMeshComponent& Body = *Player->GetMesh();
			const USkeletalMeshComponent& VisualBody = (Player->IsUsingMetaHumanRig()
				&& Player->GetMetaHumanRig() && Player->GetMetaHumanRig()->GetMetaHumanBody())
				? *static_cast<const USkeletalMeshComponent*>(Player->GetMetaHumanRig()->GetMetaHumanBody())
				: Body;
			const auto* Anim = Cast<UHurlerAnimInstance>(Body.GetAnimInstance());
			const EHurlerClip Clip = Clips[Rep];
			const bool bMoving = Clip != EHurlerClip::StrikeGoalStand;
			const bool bPass = Clip == EHurlerClip::StrikePassRun;
			const bool bClear = Clip == EHurlerClip::StrikeClearRun;
			const bool bGoal = Clip == EHurlerClip::StrikeGoalRun || Clip == EHurlerClip::StrikeGoalStand;
			const FString Name = HurlerAnim::ClipName(Clip);
			const double Now = Player->GetWorld()->GetTimeSeconds();
			if (!Anim || !Anim->HasClip(Clip) || FPlatformTime::Seconds() > Deadline)
			{
				SendInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, 0.f);
				Test.AddError(Name + TEXT(" did not finish the running/standing review."));
				return true;
			}
			if (Phase == 0)
			{
				if (!Test.TestTrue(TEXT("Place the hurler for the next strike"), Player->ResetAt(StartTransform())))
				{
					return true;
				}
				Ball->GiveTo(*Player);
				SendInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, bMoving ? 1.f : 0.f);
				StartingHeight = Player->GetActorLocation().Z;
				PhaseAt = Now;
				Phase = 1;
			}
			else if (Phase == 1 && Now - PhaseAt > .45)
			{
				if (bPass)
				{
					TapInput(*PC, EKeys::Gamepad_FaceButton_Bottom);
				}
				else if (bClear)
				{
					Player->ClearToward(Player->GetActorLocation() + ScreenRight * 3000.0);
				}
				else
				{
					Test.TestTrue(Name + TEXT(" queues"), Player->TryAIShot(ScreenRight, .70f, bGoal));
				}
				PhaseAt = Now;
				Phase = 2;
			}
			else if (Phase == 2)
			{
				const FHurlerPoseInput& Pose = Anim->GetInput();
				const float Plant = HurlerMotion::EventTime(Clip, TEXT("lead_plant"), -1.f);
				const float Release = HurlerMotion::EventTime(Clip, TEXT("lead_release"), -1.f);
				const float Toss = HurlerMotion::EventTime(Clip, TEXT("toss_start"), -1.f);
				const float Impact = HurlerMotion::EventTime(Clip, TEXT("contact"), -1.f);
				if (Pose.Action == Clip && Player->HasSliotar() && Pose.ActionTime > Toss && Pose.ActionTime < Impact)
				{
					const FVector Position = Ball->GetActorLocation();
					if (TossSamples++ == 0)
					{
						TossOrigin = Position;
					}
					TossTravel = FVector::DotProduct(Position - TossOrigin, Player->GetActorForwardVector());
				}
				if (Pose.Action == Clip && Pose.ActionTime >= Plant && Pose.ActionTime <= Release
					&& Pose.ActionWeight * Pose.ActionLower > .98f)
				{
					const FVector Boot = VisualBody.GetSocketLocation(TEXT("foot_l"));
					if (Samples++ == 0)
					{
						PlantLocation = Boot;
						PlantActor = Player->GetActorLocation();
					}
					Drift = FMath::Max(Drift, FVector::Dist(Boot, PlantLocation));
					Travel = FMath::Max(Travel, FVector::Dist2D(PlantActor, Player->GetActorLocation()));
					HeightChange = FMath::Max(HeightChange, FMath::Abs(Player->GetActorLocation().Z - StartingHeight));
				}
				if (!bLaunched && Pose.Action == Clip && Ball->GetLauncher() == Player && !Player->HasSliotar())
				{
					bLaunched = bPass || bClear ? Ball->GetState() == ESliotarState::Pass && !Ball->WasHandPassed()
						: Ball->GetLastShot().bGoalAttempt == bGoal;
					CheckGrip(Body, *Player, Name);
				}
				if (Now - PhaseAt > .54)
				{
					Test.TestTrue(Name + TEXT(" reaches contact and releases the requested stroke"), bLaunched);
					Test.TestTrue(Name + TEXT(" tosses the ball forwards before impact"), TossSamples >= 2 && TossTravel > 7.0);
					Test.TestTrue(FString::Printf(TEXT("%s moves through a fixed lead boot (samples %d, drift %.2f cm, travel %.2f cm)"),
						*Name, Samples, Drift, Travel), Samples >= 3 && Drift < 4.0 && Travel > (bMoving ? 10.0 : 4.0));
					Test.TestTrue(Name + TEXT(" does not lift the capsule off the turf"), HeightChange < 4.0);
					Samples = TossSamples = 0;
					TossTravel = 0.0;
					Drift = Travel = HeightChange = 0.0;
					bLaunched = false;
					Phase = 0;
					if (++Rep == UE_ARRAY_COUNT(Clips))
					{
						SendInput(*PC, EKeys::Gamepad_LeftX, IE_Axis, 0.f);
						return true;
					}
				}
			}
			return false;
		}

	private:
		void CheckGrip(const USkeletalMeshComponent& Body, const AHurlingPlayer& Player, const FString& Name)
		{
			if (Player.IsUsingMetaHumanRig())
			{
				const UHurlMetaHumanRigComponent* MHRig = Player.GetMetaHumanRig();
				const USkeletalMeshComponent* MHBody = MHRig ? static_cast<const USkeletalMeshComponent*>(MHRig->GetMetaHumanBody()) : nullptr;
				if (!Test.TestTrue(TEXT("The MetaHuman hurley attaches via HurleyGrip_R socket"),
					MHBody && MHBody->DoesSocketExist(TEXT("HurleyGrip_R")) && MHRig->GetHurleyMesh() && MHRig->GetHurleyMesh()->GetStaticMesh()))
				{
					return;
				}
				const FVector Mount = Player.GetHurleyGripWorld();
				const FVector Bas = Player.GetHurleyBasWorld();
				const FVector Shaft = (Bas - Mount).GetSafeNormal();
				const double ShaftLen = FVector::Dist(Bas, Mount);
				Test.TestTrue(FString::Printf(TEXT("%s MetaHuman hurley shaft length is valid (%.1f cm)"), *Name, ShaftLen),
					ShaftLen > 40.0 && ShaftLen < 90.0 && Shaft.IsNormalized());
				const double GuideGap = FVector::Dist(Player.GetCarryHandWorld(), Mount + Shaft * 12.0);
				Test.TestTrue(FString::Printf(TEXT("%s keeps the guide hand near the shaft during strike (gap %.1f cm)"), *Name, GuideGap),
					GuideGap < 28.0);
				return;
			}
			const FName GripBone(TEXT("hurley_grip_r")), HandBone(TEXT("hand_r"));
			const FReferenceSkeleton& Skeleton = Body.GetSkeletalMeshAsset()->GetRefSkeleton();
			const int32 MountIndex = Skeleton.FindBoneIndex(GripBone);
			if (!Test.TestTrue(TEXT("The hurley mount is parented to the right hand"),
				MountIndex != INDEX_NONE && Skeleton.GetParentIndex(MountIndex) == Skeleton.FindBoneIndex(HandBone)))
			{
				return;
			}
			const FVector Fist = Body.GetSocketTransform(HandBone).TransformPosition(Skeleton.GetRefBonePose()[MountIndex].GetTranslation());
			const FVector Mount = Body.GetSocketLocation(GripBone);
			const FVector Shaft = (Body.GetSocketLocation(TEXT("hurley_bas_r")) - Mount).GetSafeNormal();
			const FVector Butt = Mount - Shaft * 22.0;
			const double Overhang = FVector::DotProduct(Fist - Butt, Shaft);
			Test.TestTrue(FString::Printf(TEXT("%s seats the right fist at the butt (%.1f cm cap to fist centre)"), *Name, Overhang),
				Overhang > 3.5 && Overhang < 6.5 && FVector::Dist(Fist, Butt + Shaft * Overhang) < 1.0);
			const double GuideGap = FVector::Dist(Body.GetSocketLocation(TEXT("ball_carry_l")), Fist + Shaft * 10.0);
			Test.TestTrue(FString::Printf(TEXT("%s locks the guide hand toward the bas (gap %.1f cm)"), *Name, GuideGap), GuideGap < 6.0);
			Test.TestTrue(Name + TEXT(" sweeps out to the side rather than chopping straight down"),
				FMath::Abs(Shaft.Z) < .64 && FVector::DotProduct(Shaft, Player.GetActorRightVector()) > .6);
		}

		static constexpr EHurlerClip Clips[] = {EHurlerClip::StrikePointRun, EHurlerClip::StrikeGoalRun,
			EHurlerClip::StrikePassRun, EHurlerClip::StrikeClearRun, EHurlerClip::StrikeGoalStand};

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 14.0;
		FVector PlantLocation = FVector::ZeroVector;
		FVector PlantActor = FVector::ZeroVector;
		FVector TossOrigin = FVector::ZeroVector;
		double PhaseAt = 0.0, StartingHeight = 0.0;
		double Drift = 0.0, Travel = 0.0, HeightChange = 0.0;
		double TossTravel = 0.0;
		int32 Phase = 0, Samples = 0, TossSamples = 0;
		uint32 Rep = 0;
		bool bLaunched = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlerAnimationTest, "Hurling.Practice.HurlerAnimation",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlerAnimationTest::RunTest(const FString&)
{
	if (auto* Controller = PrepareDrill(EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckHurlerAnimation(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlerFootworkTest, "Hurling.Practice.StrikeFootwork",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlerFootworkTest::RunTest(const FString&)
{
	if (auto* Controller = PrepareDrill(EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckStrikeFootwork(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

namespace
{
	class FCheckCameraViews : public IAutomationLatentCommand
	{
	public:
		FCheckCameraViews(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), CheckAt(InController.GetWorld()->GetTimeSeconds() + .9)
		{
		}

		bool Update() override
		{
			using namespace HurlingPractice;
			AHurlingPracticeController* PC = Controller.Get();
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			auto* Mode = Player ? Player->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Ball = Mode ? Mode->GetSliotar() : nullptr;
			const auto* Lens = Player ? Player->FindComponentByClass<UCameraComponent>() : nullptr;
			if (!Test.TestNotNull(TEXT("The camera review has a ball"), Ball)
				|| !Test.TestNotNull(TEXT("The camera review has an active lens"), Lens))
			{
				return true;
			}
			if (FPlatformTime::Seconds() > Deadline)
			{
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				SendInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
				UHurlCameraUserSettings::SetStorageOverride(FString());
				PC->SetCameraView(EHurlingCameraView::Broadcast);
				Test.AddError(FString::Printf(TEXT("The camera review did not advance past phase %d."), Phase));
				return true;
			}
			const double Now = Player->GetWorld()->GetTimeSeconds();
			if (Now < CheckAt)
			{
				return false;
			}
			FVector View;
			FRotator Angle;
			PC->GetPlayerViewPoint(View, Angle);
			// PT P8a / P8b: Broadcast is the team-play default and the D-pad cycles Broadcast, End-to-End, Pro, Pro Angled.
			if (!bCheckedDefault)
			{
				Test.TestTrue(FString::Printf(TEXT("Default camera view is Broadcast, side-on (yaw %.1f)"), Angle.Yaw),
					PC->GetCameraView() == EHurlingCameraView::Broadcast && FMath::Abs(FMath::FindDeltaAngleDegrees(Angle.Yaw, BroadcastYaw)) <= 9.0);
				TapInput(*PC, EKeys::Gamepad_DPad_Left);
				bCheckedDefault = true;
				CheckAt = Now + .9;
				return false;
			}
			switch (Phase)
			{
			case 0:
				Test.TestTrue(TEXT("D-pad Left wraps from Broadcast to Pro Angled, turning upfield without changing controls"),
					PC->GetCameraView() == EHurlingCameraView::ProAngled && Angle.Yaw > BroadcastYaw + 14.0);
				TapInput(*PC, EKeys::Gamepad_Special_Left);
				CheckAt = Now + .15;
				break;
			case 1:
				Test.TestTrue(TEXT("A reset retains Pro Angled"), PC->GetCameraView() == EHurlingCameraView::ProAngled);
				if (!Test.TestTrue(TEXT("Stage a point attempt from 55 metres"),
					Player->ResetAt(FTransform(FVector(GoalLine - 5500, 0, CapsuleHalfHeight + 2.0)))))
				{
					return true;
				}
				Ball->GiveTo(*Player);
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
				CheckAt = Now + .75;
				break;
			case 2:
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				break;
			case 3:
				if (!ObserveFlight(*Ball, View, Angle, *Lens, 1.0, TEXT("Pro Angled")))
				{
					return false;
				}
				Test.TestTrue(TEXT("The long controller strike clears the crossbar"), Ball->GetLastShot().Result == EResult::Point);
				// PT P8b: the Pro camera sits between End-to-End and Pro Angled in team play too.
				TapInput(*PC, EKeys::Gamepad_DPad_Left);
				CheckAt = Now + .3;
				break;
			case 4:
				if (!bSawProCamera)
				{
					Test.TestTrue(TEXT("D-pad Left from Pro Angled selects the Pro camera"), PC->GetCameraView() == EHurlingCameraView::BeAPro);
					bSawProCamera = true;
					TapInput(*PC, EKeys::Gamepad_DPad_Left);
					CheckAt = Now + 1.15;
					return false;
				}
				Test.TestTrue(TEXT("D-pad Left again selects End-to-End"), PC->GetCameraView() == EHurlingCameraView::EndToEnd);
				if (!Test.TestTrue(TEXT("Stage the behind-play view on the defensive 20"),
					Player->ResetAt(FTransform(FVector(-GoalLine + 2000, -600, CapsuleHalfHeight + 2.0)))))
				{
					return true;
				}
				Ball->GiveTo(*Player);
				CheckAt = Now + 1.25;
				break;
			case 5:
			{
				const FVector Foot = Player->GetActorLocation() - FVector(0, 0, CapsuleHalfHeight);
				// PT P8a: End-to-End's Standard preset is the raised Madden look: the pitch ahead, not the far posts 125 m away.
				Test.TestTrue(TEXT("End-to-End frames the player and looks 35 m down the pitch from behind him"),
					Angle.Vector().X > .88 && View.X < Player->GetActorLocation().X - 1400
					&& InCameraFrame(Foot, View, Angle, *Lens)
					&& InCameraFrame(Foot + FVector(3500.0, 0.0, 0.0), View, Angle, *Lens));
				Test.TestTrue(TEXT("The behind-play input basis follows the attacking end after halftime"),
					PC->ScreenToField(FVector2D(0, 1), -1.0).Equals(-FVector::ForwardVector)
					&& PC->ScreenToField(FVector2D(1, 0), -1.0).Equals(-FVector::RightVector));
				SendInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, .8f);
				CheckAt = Now + .32;
				break;
			}
			case 6:
				Test.TestTrue(TEXT("Pushing the stick up runs and aims toward the far posts in End-to-End"),
					Player->GetVelocity().X > 290.0 && FMath::Abs(Player->GetVelocity().Y) < 30.0
					&& Player->GetDriveDirection().X > .98);
				SendInput(*PC, EKeys::Gamepad_LeftY, IE_Axis, 0.f);
				if (!Test.TestTrue(TEXT("Stage the keeper's End-to-End puck-out angle"),
					Player->ResetAt(FTransform(FVector(-GoalLine + 320.0, 0, CapsuleHalfHeight + 2.0)))))
				{
					return true;
				}
				CheckAt = Now + 1.25;
				break;
			case 7:
			{
				const FVector Foot = Player->GetActorLocation() - FVector(0, 0, CapsuleHalfHeight);
				const double AtLine = (-GoalLine - View.X) / FMath::Max(1.0, Foot.X - View.X);
				Test.TestTrue(TEXT("The End-to-End puck-out view can see the taker's boots over the own crossbar"),
					InCameraFrame(Foot, View, Angle, *Lens) && (View.X >= -GoalLine
						|| FMath::Lerp(View.Z, Foot.Z, AtLine) > CrossbarHeight + CrossbarThickness));
				if (!Test.TestTrue(TEXT("Stage an End-to-End point from the 45"),
					Player->ResetAt(FTransform(FVector(GoalLine - 4500, 0, CapsuleHalfHeight + 2.0)))))
				{
					return true;
				}
				Ball->GiveTo(*Player);
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Pressed);
				CheckAt = Now + .75;
				break;
			}
			case 8:
				SendInput(*PC, EKeys::Gamepad_FaceButton_Right, IE_Released);
				break;
			case 9:
				if (!ObserveFlight(*Ball, View, Angle, *Lens, 1.0, TEXT("End-to-End")))
				{
					return false;
				}
				Test.TestTrue(TEXT("The point clears the crossbar in End-to-End"), Ball->GetLastShot().Result == EResult::Point);
				TapInput(*PC, EKeys::Gamepad_Special_Left);
				TapInput(*PC, EKeys::Gamepad_DPad_Left);
				CheckAt = Now + 1.3;
				break;
			case 10:
				Test.TestTrue(TEXT("D-pad Left cycles from End-to-End to Broadcast"),
					PC->GetCameraView() == EHurlingCameraView::Broadcast);
				if (!Test.TestTrue(TEXT("Move the player onto the near touchline in Broadcast"),
					Player->ResetAt(FTransform(FVector(1500.0, Touchline - 150.0, CapsuleHalfHeight + 2.0)))))
				{
					return true;
				}
				Ball->GiveTo(*Player);
				CheckAt = Now + 1.3;
				break;
			case 11:
			{
				const FVector Foot = Player->GetActorLocation() - FVector(0, 0, CapsuleHalfHeight);
				const auto RayHeightAtY = [&](double TargetY)
				{
					const double T = (TargetY - Foot.Y) / FMath::Max(1.0, View.Y - Foot.Y);
					return FMath::Lerp(Foot.Z, View.Z, T);
				};
				const bool bClearFront = View.Y < 5680.0 || RayHeightAtY(5680.0) > 610.0;
				const bool bClearBack = View.Y < 6460.0 || RayHeightAtY(6460.0) > 700.0;
				Test.TestTrue(FString::Printf(TEXT("Broadcast on the near touchline clears the terrace canopy (eye=%s, frontZ=%.0f, backZ=%.0f)"),
					*View.ToCompactString(), RayHeightAtY(5680.0), RayHeightAtY(6460.0)),
					InCameraFrame(Foot, View, Angle, *Lens) && bClearFront && bClearBack);
				TapInput(*PC, EKeys::Gamepad_DPad_Left);
				break;
			}
			case 12:
				Test.TestTrue(TEXT("D-pad Left returns from Broadcast to Pro Angled"),
					PC->GetCameraView() == EHurlingCameraView::ProAngled);
				// The D-pad saved each camera: leave the run's settings (and the view) at their defaults for the next test.
				UHurlCameraUserSettings::SetStorageOverride(FString());
				PC->SetCameraView(EHurlingCameraView::Broadcast);
				return true;
			}
			++Phase;
			return false;
		}

	private:
		bool ObserveFlight(const AHurlingSliotar& Ball, const FVector& View, const FRotator& Angle, const UCameraComponent& Lens,
			double End, const TCHAR* Camera = TEXT("Shot Follow"))
		{
			using namespace HurlingPractice;
			const FVector At = Ball.GetActorLocation();
			const double Gap = GoalLine - End * At.X;
			if (Ball.GetState() != ESliotarState::Shot || FVector::Dist2D(At, Ball.GetShotOrigin()) < 220.0)
			{
				return false;
			}
			++FlightSamples;
			BallMisses += !InCameraFrame(At, View, Angle, Lens);
			if (Gap > 2500.0)
			{
				return false;
			}
			++PostSamples;
			for (double Side : {-PostOffset, PostOffset})
			{
				PostMisses += !InCameraFrame(FVector(End * GoalLine, Side, 0), View, Angle, Lens)
					|| !InCameraFrame(FVector(End * GoalLine, Side, PostHeight), View, Angle, Lens);
			}
			if (Gap > 0.0)
			{
				return false;
			}
			Test.TestTrue(FString::Printf(TEXT("%s keeps the %sward long flight in view (%d of %d frames missed)"),
				Camera, End > 0.0 ? TEXT("right") : TEXT("left"), BallMisses, FlightSamples), FlightSamples >= 15 && BallMisses == 0);
			Test.TestTrue(FString::Printf(TEXT("%s frames both full uprights on approach (%d samples, %d misses)"),
				Camera, PostSamples, PostMisses), PostSamples >= 8 && PostMisses == 0);
			Test.TestTrue(TEXT("The camera looks into the direction of the flight at the target end"), End * (Angle.Yaw - BroadcastYaw) > 24.0);
			FlightSamples = BallMisses = PostSamples = PostMisses = 0;
			return true;
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline = FPlatformTime::Seconds() + 23.0;
		double CheckAt = 0.0;
		double BroadcastPitch = 0.0;
		float BroadcastFov = 0.f;
		bool bSawProCamera = false;
		int32 Phase = 0;
		bool bCheckedDefault = false;
		int32 FlightSamples = 0, BallMisses = 0, PostSamples = 0, PostMisses = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlerCameraViewsTest, "Hurling.Practice.CameraViews",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlerCameraViewsTest::RunTest(const FString&)
{
	if (auto* Controller = PrepareDrill(EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCheckCameraViews(*this, *Controller));
		return true;
	}
	AddError(TEXT("Run this practice test in the game's standalone client."));
	return false;
}

#endif
