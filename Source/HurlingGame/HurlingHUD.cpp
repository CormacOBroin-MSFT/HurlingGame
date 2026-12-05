#include "HurlingHUD.h"

#include "Engine/Canvas.h"
#include "CanvasItem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"

namespace
{
	const FLinearColor Ink(0.016f, 0.037f, 0.046f, 0.88f);
	const FLinearColor White(0.93f, 0.97f, 0.96f);
	const FLinearColor Quiet(0.65f, 0.76f, 0.76f);
	const FLinearColor Mint(0.34f, 0.94f, 0.65f);
	const FLinearColor Gold(1.0f, 0.76f, 0.30f);
	const FLinearColor Rival(1.0f, 0.43f, 0.31f);

	const TCHAR* ShotResult(HurlingPractice::EResult Result)
	{
		using HurlingPractice::EResult;
		switch (Result)
		{
		case EResult::Goal: return TEXT("GOAL");
		case EResult::Point: return TEXT("POINT");
		case EResult::Wide: return TEXT("WIDE / POST");
		case EResult::Short: return TEXT("SHORT OF POSTS");
		case EResult::OutOfBounds: return TEXT("OUT OF BOUNDS");
		case EResult::Reset: return TEXT("SHOT RESET");
		case EResult::Blocked: return TEXT("BLOCKED");
		case EResult::Saved: return TEXT("KEEPER SAVE");
		default: return TEXT("IN FLIGHT");
		}
	}
}

void AHurlingHUD::DrawHUD()
{
	Super::DrawHUD();
	const AHurlingPlayer* Player = Cast<AHurlingPlayer>(GetOwningPawn());
	APlayerController* Controller = GetOwningPlayerController();
	if (!Canvas || !Player || !Controller)
	{
		return;
	}

	const auto* PracticeController = Cast<AHurlingPracticeController>(Controller);
	const bool bUpfield = PracticeController && PracticeController->GetCameraView() == EHurlingCameraView::Upfield;
	const float Width = Canvas->ClipX;
	const float Height = Canvas->ClipY;
	const float S = FMath::Clamp(Width / 1510.f, 0.60f, 2.f);
	const float Margin = 21.f * S;
	const auto Text = [this, S](const FString& Value, const FLinearColor& Colour, float X, float Y, bool bLarge = false)
	{
		DrawText(Value, Colour, X, Y, bLarge ? GEngine->GetLargeFont() : GEngine->GetMediumFont(), S);
	};
	const auto Panel = [this, S](float X, float Y, float W, float H, const FLinearColor& Accent)
	{
		DrawRect(Ink, X, Y, W * S, H * S);
		DrawRect(Accent, X, Y, 3.f * S, H * S);
	};
	const auto Project = [Controller, Width, Height](const FVector& World, FVector2D& Screen)
	{
		return Controller->ProjectWorldLocationToScreen(World, Screen, true)
			&& Screen.X > 12 && Screen.X < Width - 12 && Screen.Y > 12 && Screen.Y < Height - 12;
	};

	const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	const bool bMatch = Mode && Mode->IsMatch();
	const bool bFullTime = bMatch && Mode->GetMatchRestart() == HurlingMatch::ERestart::FullTime;
	if (Mode && PracticeController && (Mode->IsSetup() || Controller->IsPaused() || bFullTime))
	{
		using namespace HurlingMatch;
		const FOptions& Options = Mode->GetMatchOptions();
		const float X = (Width - 540.f * S) * .5f;
		const float Y = (Height - 328.f * S) * .5f;
		DrawRect(FLinearColor(.01f, .022f, .026f, .55f), 0, 0, Width, Height);
		Panel(X, Y, 540, 328, Mint);
		Text(TEXT("ASHFIELD PARK   /   LOCAL 15-A-SIDE"), Gold, X + 24 * S, Y + 18 * S);
		if (Mode->IsSetup())
		{
			Text(TEXT("MATCH SETUP"), White, X + 24 * S, Y + 45 * S, true);
			const TCHAR* Rows[] = {TEXT("Your club"), TEXT("Opposition"), TEXT("Half length"), TEXT("Difficulty")};
			const FString Values[] = {Options.Club(true).Name, Options.Club(false).Name,
				FString::Printf(TEXT("%d min"), HalfLengths[Options.HalfLength] / 60),
				DifficultyNames[static_cast<int32>(Options.Difficulty)]};
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Rows); ++Index)
			{
				const bool bSelected = Index == static_cast<int32>(PracticeController->GetSetupRow());
				const float RowY = Y + (92 + 39 * Index) * S;
				if (bSelected)
				{
					DrawRect(FLinearColor(.10f, .22f, .25f, .85f), X + 16 * S, RowY - 5 * S, 508 * S, 34 * S);
				}
				Text(Rows[Index], bSelected ? White : Quiet, X + 27 * S, RowY);
				Text(Values[Index], White, X + 276 * S, RowY);
				if (Index < 2)
				{
					const FClub& Club = Options.Club(Index == 0);
					DrawRect(FLinearColor::FromSRGBColor(Club.Jersey), X + 240 * S, RowY + 2 * S, 21 * S, 17 * S);
					DrawRect(FLinearColor::FromSRGBColor(Club.Trim), X + 240 * S, RowY + 16 * S, 21 * S, 3 * S);
				}
			}
			Text(TEXT("D-pad Up/Down  Select     Left/Right  Change"), Quiet, X + 24 * S, Y + 257 * S);
			Text(TEXT("A  Start match     Menu  Training drills"), Mint, X + 24 * S, Y + 287 * S);
		}
		else
		{
			const TCHAR* Headline = bFullTime ? Mode->GetMatchMessage() : TEXT("MATCH PAUSED");
			Text(Headline, White, X + 24 * S, Y + 45 * S, true);
			for (bool bHome : {true, false})
			{
				const FClub& Club = Options.Club(bHome);
				const FScore& Score = Mode->GetMatchScore(bHome);
				const float RowY = Y + (bHome ? 110 : 178) * S;
				DrawRect(FLinearColor::FromSRGBColor(Club.Jersey), X + 24 * S, RowY, 8 * S, 38 * S);
				Text(FString::Printf(TEXT("%s   %d-%02d"), Club.Name, Score.Goals, Score.Points),
					White, X + 46 * S, RowY - 2 * S, true);
				Text(FString::Printf(TEXT("%d total points  /  %d shots"), Score.Total(), Score.Attempts),
					Quiet, X + 46 * S, RowY + 26 * S);
			}
			Text(bFullTime ? TEXT("A  Rematch     B  Team setup") : TEXT("A / Menu  Resume     View  Restart     B  Team setup"),
				Mint, X + 24 * S, Y + 281 * S);
		}
		return;
	}

	const AHurlingSliotar* Ball = Player->GetSliotar();
	if (Ball)
	{
		const double Now = GetWorld()->GetTimeSeconds();
		const auto Trail = Ball->GetFlightTrail();
		for (int32 Index = 1; Index < Trail.Num(); ++Index)
		{
			FVector2D Start, End;
			if (Project(Trail[Index - 1].Position, Start) && Project(Trail[Index].Position, End))
			{
				const FVector2D Delta = End - Start;
				const float Fade = 1.f - FMath::Clamp(static_cast<float>((Now - Trail[Index - 1].At) / AHurlingSliotar::TrailLifetime), 0.f, 1.f);
				const float Thickness = FMath::Lerp(.6f, 2.f, Fade) * S;
				if (Delta.SizeSquared() > 1.0 && Fade > 0.f)
				{
					FCanvasTileItem Stroke(Start - FVector2D(0, Thickness * .5), FVector2D(Delta.Size() + .6, Thickness),
						FLinearColor(1.f, .90f, .68f, .64f * Fade * Fade));
					Stroke.BlendMode = SE_BLEND_Translucent;
					Stroke.Rotation = FRotator(0, FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X)), 0);
					Stroke.PivotPoint = FVector2D(0, .5);
					Canvas->DrawItem(Stroke);
				}
			}
		}
	}

	const bool bContest = Mode && Mode->IsContactDrill();
	const bool bFirstTouch = Mode && Mode->IsFirstTouchDrill();
	Panel(Margin, Margin, bMatch ? 328 : bFirstTouch ? 225 : 331, bMatch ? 102 : bFirstTouch ? 82 : 128, Mint);
	Text(bMatch ? TEXT("ASHFIELD PARK  /  15-A-SIDE")
		: bFirstTouch ? TEXT("ASHFIELD  /  THE 45") : bContest ? TEXT("ASHFIELD  /  CONTACT DRILL") : TEXT("ASHFIELD  /  BROADCAST DRILL"),
		Gold, Margin + 16 * S, Margin + 8 * S);
	if (bMatch)
	{
		const auto& Home = Mode->GetMatchScore(true);
		const auto& Away = Mode->GetMatchScore(false);
		const int32 Remaining = FMath::CeilToInt(Mode->GetMatchTimeLeft());
		const auto& Options = Mode->GetMatchOptions();
		Text(FString::Printf(TEXT("%s %d-%02d     %s %d-%02d"), Options.Club(true).Code, Home.Goals, Home.Points,
			Options.Club(false).Code, Away.Goals, Away.Points),
			White, Margin + 16 * S, Margin + 31 * S, true);
		Text(FString::Printf(TEXT("H%d   %02d:%02d   Attack %s"), Mode->GetMatchHalf(), Remaining / 60, Remaining % 60,
			bUpfield ? TEXT("upfield") : Mode->AttackEnd(true) > 0 ? TEXT("right") : TEXT("left")),
			Quiet, Margin + 16 * S, Margin + 57 * S);
	}
	else if (!bFirstTouch)
	{
		Text(bContest ? TEXT("2-ON-3 + KEEPER") : TEXT("PASS & FINISH"),
			White, Margin + 16 * S, Margin + 33 * S, true);
	}
	const FVector Wind = HurlingPractice::WindAt(GetWorld()->GetTimeSeconds());
	const float WindY = Margin + (bMatch ? 78 : bFirstTouch ? 58 : 100) * S;
	Text(FString::Printf(TEXT("WIND  %.1f m/s"), Wind.Size2D() / 100), Quiet, Margin + 16 * S, WindY);
	const double Attack = Player->AttackEnd();
	const FVector2D WindOnScreen = bUpfield ? FVector2D(Attack * Wind.Y, -Attack * Wind.X) : FVector2D(Wind.X, Wind.Y);
	const FVector2D Arrow = WindOnScreen.GetSafeNormal() * (9 * S);
	const FVector2D Wing(-Arrow.Y * .46, Arrow.X * .46);
	const FVector2D ArrowCentre(Margin + 153 * S, WindY + 8 * S);
	const FVector2D Tip = ArrowCentre + Arrow;
	const FVector2D Tail = Tip - Arrow * .64;
	DrawLine(ArrowCentre.X - Arrow.X, ArrowCentre.Y - Arrow.Y, Tip.X, Tip.Y, Gold, 2 * S);
	DrawLine(Tail.X + Wing.X, Tail.Y + Wing.Y, Tip.X, Tip.Y, Gold, 2 * S);
	DrawLine(Tail.X - Wing.X, Tail.Y - Wing.Y, Tip.X, Tip.Y, Gold, 2 * S);

	constexpr float ControlsWidth = 443.f;
	constexpr float StatusWidth = 374.f;
	const float ControlsHeight = bFirstTouch ? 67.f : bContest ? 122.f : 100.f;
	const float ControlsY = Height - Margin - ControlsHeight * S;
	const float IdentityY = ControlsY - 30.f * S;
	const int32 Number = Player->GetShirtNumber();
	const float IdentityWidth = bMatch ? 193.f : 165.f;
	Panel(Margin, IdentityY, IdentityWidth, 28, Gold);
	const FString Name = bMatch ? HurlingMatch::PlayerName(Player->GetMatchClub(), Number)
		: Number == 13 ? TEXT("RUNNER") : TEXT("CAPTAIN");
	Text(FString::Printf(TEXT("%02d  %s"), Number, *Name),
		White, Margin + 13 * S, IdentityY + 5 * S, true);
	if (PracticeController)
	{
		const float CameraX = Margin + (IdentityWidth + 8) * S;
		Panel(CameraX, IdentityY, ControlsWidth - IdentityWidth - 8, 28, Mint);
		Text(FString::Printf(TEXT("D-pad L/R  Camera: %s"), PracticeController->GetCameraViewName()),
			White, CameraX + 13 * S, IdentityY + 6 * S);
	}
	Panel(Margin, ControlsY, ControlsWidth, ControlsHeight, Mint);
	if (bMatch)
	{
		Text(TEXT("Left stick Move   RT Sprint   Hold RB Solo"), White, Margin + 16 * S, ControlsY + 10 * S);
		Text(TEXT("A Pass   B Point   LB+B Goal"), Quiet, Margin + 16 * S, ControlsY + 32 * S);
		Text(TEXT("X Tackle / Scoop   Y Shoulder   View Reset   Menu Pause"), Quiet, Margin + 16 * S, ControlsY + 54 * S);
		Text(TEXT("Tap LB Switch   Hold LB Guard   R3 Pick target"), Quiet, Margin + 16 * S, ControlsY + 76 * S);
	}
	else if (bFirstTouch)
	{
		const bool bAttack = Player->HasSliotar() || (Ball && Ball->GetReceiver());
		Text(bAttack ? TEXT("A Pass   B Point   LB+B Goal   Hold RB Solo") : TEXT("X Scoop / Tackle   Tap LB Switch   Hold LB Guard"),
			White, Margin + 16 * S, ControlsY + 10 * S);
		Text(TEXT("View Reset   Menu Change drill"), Quiet, Margin + 16 * S, ControlsY + 37 * S);
	}
	else
	{
		Text(TEXT("Left stick Move   RT Sprint   Hold RB Solo"), White, Margin + 16 * S, ControlsY + 10 * S);
		Text(TEXT("A  Pass     B  Point shot     LB + B  Goal shot"), Quiet, Margin + 16 * S, ControlsY + 32 * S);
		Text(bContest ? TEXT("Tap LB Switch   Hold LB Guard   D-pad Up Defend")
			: TEXT("X  Scoop     View  Reset"), Quiet, Margin + 16 * S, ControlsY + 54 * S);
		Text(bContest ? TEXT("X  Tackle / Scoop     Y  Shoulder")
			: TEXT("Menu  Match setup"), Quiet, Margin + 16 * S, ControlsY + 76 * S);
		if (bContest)
		{
			Text(TEXT("View  Attack reset     Menu  Solo practice"), Quiet, Margin + 16 * S, ControlsY + 98 * S);
		}
	}

	if (!Ball)
	{
		Text(TEXT("Ball unavailable. Restart practice."), Gold, Margin, ControlsY - 28 * S);
		return;
	}

	const ESliotarState State = Ball->GetState();
	if (bFirstTouch || bMatch)
	{
		using namespace HurlingPractice;
		if (!bMatch)
		{
			const EResult Result = Ball->GetLastShot().Result;
			const float ClockX = Margin + 16 * S;
			Text(FString::Printf(TEXT("%02d s"), FMath::CeilToInt(Mode->GetRepTimeLeft())), White, ClockX, Margin + 31 * S, true);
			Text(Result == EResult::Goal ? TEXT("1-00") : Result == EResult::Point ? TEXT("0-01") : TEXT("0-00"),
				Mint, ClockX + 105 * S, Margin + 31 * S, true);
		}

		const float RadarWidth = 186 * S;
		const float RadarHeight = 109 * S;
		const FVector2D Radar((Width - RadarWidth) * .5, Height - Margin - RadarHeight);
		// At narrow viewport widths put the radar just above the control panels.
		const float RadarY = Width > 1080 * S ? Radar.Y : ControlsY - RadarHeight - 80 * S;
		const FLinearColor Line(.67f, .82f, .74f, .55f);
		DrawRect(FLinearColor(.02f, .06f, .04f, .58f), Radar.X, RadarY, RadarWidth, RadarHeight);
		const auto FieldLine = [&](double X, double Y, double ToX, double ToY)
		{
			DrawLine(Radar.X + RadarWidth * X, RadarY + RadarHeight * Y,
				Radar.X + RadarWidth * ToX, RadarY + RadarHeight * ToY, Line);
		};
		FieldLine(0, 0, 1, 0);
		FieldLine(1, 0, 1, 1);
		FieldLine(1, 1, 0, 1);
		FieldLine(0, 1, 0, 0);
		FieldLine(.5, 0, .5, 1);
		for (double Edge : {0.0, 1.0})
		{
			const double Box = Edge == 0 ? .09 : .91;
			FieldLine(Edge, .39, Box, .39);
			FieldLine(Box, .39, Box, .61);
			FieldLine(Box, .61, Edge, .61);
		}
		const auto Dot = [&](const FVector& Position, const FLinearColor& Colour, float Size)
		{
			const float X = Radar.X + RadarWidth * FMath::Clamp(.5 + Position.X / (2 * GoalLine), .018, .982);
			const float Y = RadarY + RadarHeight * FMath::Clamp(.5 + Position.Y / (2 * Touchline), .028, .972);
			DrawRect(Colour, X - Size * S * .5, Y - Size * S * .5, Size * S, Size * S);
		};
		if (bMatch)
		{
			for (bool bHome : {true, false})
			{
				for (const AHurlingPlayer* Hurler : Mode->GetMatchTeam(bHome))
				{
					if (IsValid(Hurler) && Hurler != Player)
					{
						Dot(Hurler->GetActorLocation(), bHome ? Mint : Rival, 3.5f);
					}
				}
			}
		}
		else
		{
			if (const auto* Runner = Mode->GetTeammate(*Player))
			{
				Dot(Runner->GetActorLocation(), FLinearColor(.38f, .65f, 1.f), 4);
			}
			for (const AHurlingPlayer* Defender : Mode->GetDefenders())
			{
				Dot(Defender->GetActorLocation(), Rival, 4);
			}
			if (const auto* Keeper = Mode->GetKeeper())
			{
				Dot(Keeper->GetActorLocation(), Rival, 4);
			}
		}
		Dot(Player->GetActorLocation(), White, 6);
		Dot(Ball->GetActorLocation(), White, 3);
	}
	else if (bContest)
	{
		const auto& Stats = Mode->GetContest();
		Text(FString::Printf(TEXT("LINKS %d    TACKLES %d    BLOCKS %d"), Stats.Links, Stats.Tackles, Stats.Blocks),
			Quiet, Margin + 16 * S, Margin + 73 * S);
	}
	else
	{
		const auto& Pass = Ball->GetLastPass();
		FString PassStatus = TEXT("Land a pass in either blue gate.");
		if (Pass.Attempts > 0)
		{
			PassStatus = FString::Printf(TEXT("Passes on target: %d / %d"), Pass.OnTarget, Pass.Attempts);
			if (Pass.bLanded)
			{
				PassStatus += Pass.LandedGate == INDEX_NONE ? TEXT("   /   missed")
					: FString::Printf(TEXT("   /   gate %c"), TEXT('A') + Pass.LandedGate);
			}
		}
		Text(PassStatus, Quiet, Margin + 16 * S, Margin + 73 * S);
	}

	const auto& Shot = Ball->GetLastShot();
	const bool bNetHit = Shot.Net != HurlingPractice::EShotNet::None;
	const float ShotX = Width - Margin - 253 * S;
	if (!bFirstTouch && !bMatch)
	{
		Panel(ShotX, Margin, 253, bNetHit ? 142 : 121, Gold);
		const float LabelX = ShotX + 15 * S;
		if (Shot.Number == 0)
		{
			Text(TEXT("SHOT LAB"), Gold, LabelX, Margin + 11 * S);
			Text(bUpfield ? TEXT("Aim upfield") : TEXT("Aim right"), White, LabelX, Margin + 34 * S, true);
			Text(TEXT("Below: goal. Above: point."), Quiet, LabelX, Margin + 87 * S);
		}
		else
		{
			Text(FString::Printf(TEXT("SHOT %02d  /  %s  /  %d%%"), Shot.Number,
				Shot.bGoalAttempt ? TEXT("GOAL") : TEXT("POINT"), FMath::RoundToInt(Shot.Power * 100)),
				Gold, LabelX, Margin + 9 * S);
			Text(ShotResult(Shot.Result), White, LabelX, Margin + 31 * S, true);
			Text(FString::Printf(TEXT("%.1f m/s launch speed"), Shot.SpeedMetresPerSecond), Quiet, LabelX, Margin + 72 * S);
			const FString Range = Shot.bLanded
				? FString::Printf(TEXT("%.1f m bounce   /   %.1f m best"), Shot.RangeMetres, Ball->GetBestRange())
				: FString::Printf(TEXT("Best bounce: %.1f m"), Ball->GetBestRange());
			Text(Range, Quiet, LabelX, Margin + 94 * S);
			if (bNetHit)
			{
				Text(Shot.Net == HurlingPractice::EShotNet::Goal ? TEXT("Caught by goal net") : TEXT("Caught by ball-stop net"),
					Quiet, LabelX, Margin + 116 * S);
			}
		}
	}

	const float StatusX = Width - Margin - StatusWidth * S;
	const float StatusY = StatusX > 2 * Margin + ControlsWidth * S ? Height - Margin - 67 * S : ControlsY - 79 * S;
	const bool bCharging = Player->IsChargingShot();
	const auto SetPiece = bMatch ? Mode->GetReadySetPiece() : HurlingMatch::ERestart::None;
	const AHurlingPlayer* Carrier = Ball->GetCarrier();
	const bool bEnemyHasBall = Carrier && !Carrier->IsHome();
	Panel(StatusX, StatusY, StatusWidth, 67, bCharging ? Gold : bEnemyHasBall ? Rival : Mint);
	const FString& Cue = Player->GetPracticeCue();
	if (bMatch && Mode->IsPlayStopped())
	{
		Text(Mode->GetMatchMessage(), Gold, StatusX + 14 * S, StatusY + 10 * S);
		const auto Restart = Mode->GetMatchRestart();
		Text(Restart == HurlingMatch::ERestart::FullTime ? TEXT("View starts a new match.")
			: Restart == HurlingMatch::ERestart::ThrowIn ? TEXT("Get set to contest the sliotar.") : TEXT("Restarting play..."),
			White, StatusX + 14 * S, StatusY + 37 * S);
	}
	else if (bFirstTouch && Mode->IsRepFinished())
	{
		Text(Mode->GetRepResult(), Gold, StatusX + 14 * S, StatusY + 10 * S);
		Text(TEXT("Press View for another rep."), White, StatusX + 14 * S, StatusY + 37 * S);
	}
	else if (bCharging)
	{
		const float BarX = StatusX + 14 * S;
		const float BarY = StatusY + 42 * S;
		const float BarWidth = (StatusWidth - 28.f) * S;
		Text(Player->IsGoalModifierHeld() || SetPiece == HurlingMatch::ERestart::Penalty
			? TEXT("GOAL SHOT  /  RELEASE B") : TEXT("POINT SHOT  /  RELEASE B"),
			Gold, BarX, StatusY + 10 * S);
		DrawRect(FLinearColor(0.12f, 0.20f, 0.23f), BarX, BarY, BarWidth, 10 * S);
		DrawRect(Gold, BarX, BarY, BarWidth * Player->GetShotPower(), 10 * S);
	}
	else if (SetPiece != HurlingMatch::ERestart::None)
	{
		Text(Mode->GetMatchMessage(), Gold, StatusX + 14 * S, StatusY + 10 * S);
		Text(!Mode->IsSetPieceTaker(*Player) ? TEXT("Wait for the restart.")
			: SetPiece == HurlingMatch::ERestart::Penalty ? TEXT("Stick Aim   B Drive for goal")
			: TEXT("Stick Aim   A Puck   B Point"), White, StatusX + 14 * S, StatusY + 37 * S);
	}
	else
	{
		const TCHAR* Status = TEXT("IN POSSESSION");
		const TCHAR* Hint = TEXT("B aims high. Hold LB to aim low.");
		switch (State)
		{
		case ESliotarState::Solo: Status = TEXT("SOLO RUN"); Hint = TEXT("Hold RB to balance. Release to catch."); break;
		case ESliotarState::Pass:
			if (Ball->WasHandPassed())
			{
				const AHurlingPlayer* Sender = Ball->GetLauncher();
				Status = Sender && !Sender->IsHome() ? TEXT("RIVAL HAND PASS") : TEXT("HAND PASS");
				Hint = Sender && !Sender->IsHome() ? TEXT("Close down the receiver.") : TEXT("Follow the pass.");
			}
			else if (bContest && Ball->GetLauncher() && !Ball->GetLauncher()->IsHome())
			{
				Status = TEXT("RIVAL CLEARANCE");
				Hint = TEXT("Hold LB in the flight path to block.");
			}
			else
			{
				Status = TEXT("PASS IN FLIGHT");
				Hint = bFirstTouch ? TEXT("Press B before the catch for a first-touch shot.")
					: bMatch ? TEXT("Follow the pass, or queue a shot with B.")
					: bContest ? TEXT("Stay with your runner.") : TEXT("Land the first bounce inside the gate.");
			}
			break;
		case ESliotarState::Shot: Status = TEXT("SLIOTAR IN FLIGHT"); Hint = bFirstTouch ? TEXT("Follow the strike.") : TEXT("First bounce sets your range."); break;
		case ESliotarState::Loose: Status = TEXT("LOOSE SLIOTAR"); Hint = TEXT("Run onto the ball, or reset with View."); break;
		default: break;
		}
		const bool bWindup = bEnemyHasBall && Mode && Mode->IsClearanceComing();
		if (bEnemyHasBall)
		{
			Status = State == ESliotarState::Solo ? TEXT("RIVAL SOLO RUN") : bWindup ? TEXT("CLEARANCE COMING")
				: Carrier->IsKeeper() ? TEXT("KEEPER IN POSSESSION") : TEXT("RIVAL IN POSSESSION");
			Hint = bWindup ? TEXT("Get in the lane and hold LB.") : TEXT("Close down, then tackle or shoulder.");
		}
		else if (Player->IsGuarding())
		{
			Status = Player->HasSliotar() ? TEXT("SHIELDING") : TEXT("GUARDING");
			Hint = TEXT("Release guard to move at full pace.");
		}
		const bool bMatchCarry = bMatch && State == ESliotarState::Carried && Player->HasSliotar() && !Player->IsGuarding();
		const float Carry = bMatchCarry ? Mode->GetCarryFraction() : 0.f;
		const FLinearColor StatusColor = bEnemyHasBall ? Rival : Carry > .72f ? Gold : Mint;
		Text(Status, StatusColor, StatusX + 14 * S, StatusY + 10 * S);
		Text(Carry > .65f ? FString(TEXT("Hold RB to solo, or play the ball away.")) : Cue.IsEmpty() || bWindup ? FString(Hint) : Cue,
			White, StatusX + 14 * S, StatusY + 37 * S);
		if (bMatchCarry)
		{
			const float BarWidth = (StatusWidth - 28.f) * S;
			DrawRect(FLinearColor(.12f, .20f, .23f), StatusX + 14 * S, StatusY + 60 * S, BarWidth, 3 * S);
			DrawRect(StatusColor, StatusX + 14 * S, StatusY + 60 * S, BarWidth * Carry, 3 * S);
		}
	}

	FVector2D Screen;
	if (bMatch && PracticeController && PracticeController->IsSelectingSwitchTarget())
	{
		const AHurlingPlayer* Candidate = PracticeController->GetSwitchPreview();
		const float SelectY = StatusY - 61.f * S;
		Panel(StatusX, SelectY, StatusWidth, 55.f, Mint);
		const FString Label = Candidate
			? FString::Printf(TEXT("SWITCH TO %02d   %s"), Candidate->GetShirtNumber(),
				*HurlingMatch::PlayerName(Candidate->GetMatchClub(), Candidate->GetShirtNumber()))
			: FString(TEXT("CHOOSE A HURLER"));
		Text(Label, White, StatusX + 14 * S, SelectY + 8 * S);
		Text(TEXT("Right stick Aim   Tap LB Switch   R3 Cancel"), Quiet, StatusX + 14 * S, SelectY + 30 * S);
		if (Candidate && Project(Candidate->GetActorLocation() + FVector(0, 0, 130), Screen))
		{
			DrawLine(Screen.X - 7 * S, Screen.Y - 4 * S, Screen.X, Screen.Y + 3 * S, Mint, 3 * S);
			DrawLine(Screen.X, Screen.Y + 3 * S, Screen.X + 7 * S, Screen.Y - 4 * S, Mint, 3 * S);
		}
	}
	if (Project(Player->GetActorLocation() + FVector(0, 0, 114), Screen))
	{
		DrawLine(Screen.X - 7 * S, Screen.Y - 5 * S, Screen.X + 7 * S, Screen.Y - 5 * S, Mint, 2 * S);
		DrawLine(Screen.X - 7 * S, Screen.Y - 5 * S, Screen.X, Screen.Y + 2 * S, Mint, 2 * S);
		DrawLine(Screen.X, Screen.Y + 2 * S, Screen.X + 7 * S, Screen.Y - 5 * S, Mint, 2 * S);
	}
	if (State != ESliotarState::Carried && Project(Ball->GetActorLocation() + FVector(0, 0, 24), Screen))
	{
		const bool bPointFlight = State == ESliotarState::Shot && !Shot.bGoalAttempt;
		const float Size = (bPointFlight ? 7.f : 5.f) * S;
		for (float Side : {-1.f, 1.f})
		{
			if (bPointFlight)
			{
				DrawLine(Screen.X + Side * Size, Screen.Y - Size * .8f, Screen.X, Screen.Y, Ink, 4.f * S);
			}
			DrawLine(Screen.X + Side * Size, Screen.Y - Size * .8f, Screen.X, Screen.Y, Gold, 2 * S);
		}
	}

	if (bMatch)
	{
		const AHurlingPlayer* Target = Player->HasSliotar() ? Mode->FindReceiver(*Player, Player->GetDriveDirection()) : Ball->GetReceiver();
		if (Target && Target->IsHome() && Target != Player && Project(Target->GetActorLocation() + FVector(0, 0, 118), Screen))
		{
			DrawLine(Screen.X - 5 * S, Screen.Y - 4 * S, Screen.X, Screen.Y, Gold, 2 * S);
			DrawLine(Screen.X, Screen.Y, Screen.X + 5 * S, Screen.Y - 4 * S, Gold, 2 * S);
		}
	}
	else if (bContest)
	{
		const AHurlingPlayer* Runner = Mode->GetTeammate(*Player);
		const AHurlingPlayer* Target = Player->HasSliotar() ? Mode->FindReceiver(*Player, Player->GetDriveDirection()) : Ball->GetReceiver();
		const auto DrawHurlerLabel = [&](const AHurlingPlayer* Other)
		{
			if (Other && Project(Other->GetActorLocation() + FVector(0, 0, 118), Screen))
			{
				const bool bTarget = Other == Target;
				const bool bKeeper = Other->IsKeeper();
				const FLinearColor Accent = bKeeper || bTarget ? Gold : Other->IsHome() ? Mint : Rival;
				if (bFirstTouch)
				{
					if (bTarget)
					{
						DrawLine(Screen.X - 5 * S, Screen.Y - 4 * S, Screen.X, Screen.Y, Gold, 2 * S);
						DrawLine(Screen.X, Screen.Y, Screen.X + 5 * S, Screen.Y - 4 * S, Gold, 2 * S);
					}
					return;
				}
				const float HalfWidth = bKeeper ? 33.f : 27.f;
				DrawRect(Ink, Screen.X - HalfWidth * S, Screen.Y - 10 * S, 2 * HalfWidth * S, 17 * S);
				Text(bKeeper ? TEXT("KEEPER") : Other->IsHome() ? bTarget ? TEXT("LINK") : TEXT("ALLY") : TEXT("RIVAL"),
					Accent, Screen.X - (HalfWidth - 7) * S, Screen.Y - 10 * S);
			}
		};
		DrawHurlerLabel(Runner);
		for (const AHurlingPlayer* Defender : Mode->GetDefenders())
		{
			DrawHurlerLabel(Defender);
		}
		DrawHurlerLabel(Mode->GetKeeper());
	}
	else
	{
		const int32 PassTarget = Player->GetPassTarget();
		for (int32 Gate = 0; Gate < UE_ARRAY_COUNT(HurlingPractice::PassGates); ++Gate)
		{
			if (Project(HurlingPractice::PassGates[Gate], Screen))
			{
				const bool bSelected = Gate == PassTarget;
				DrawRect(bSelected ? Gold : Ink, Screen.X - 11 * S, Screen.Y - 11 * S, 22 * S, 22 * S);
				Text(FString::Printf(TEXT("%c"), TEXT('A') + Gate), bSelected ? Ink.CopyWithNewOpacity(1.f) : White,
					Screen.X - 5 * S, Screen.Y - 9 * S);
			}
		}
	}
}
