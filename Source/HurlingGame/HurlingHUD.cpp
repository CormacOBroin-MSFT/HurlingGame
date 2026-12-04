#include "HurlingHUD.h"

#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "HurlingPlayer.h"
#include "HurlingSliotar.h"

namespace
{
	const FLinearColor Ink(0.016f, 0.037f, 0.046f, 0.88f);
	const FLinearColor White(0.93f, 0.97f, 0.96f);
	const FLinearColor Quiet(0.65f, 0.76f, 0.76f);
	const FLinearColor Mint(0.34f, 0.94f, 0.65f);
	const FLinearColor Gold(1.0f, 0.76f, 0.30f);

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
		default: return TEXT("IN FLIGHT");
		}
	}
}

void AHurlingHUD::DrawHUD()
{
	Super::DrawHUD();
	const AHurlingPlayer* Player = Cast<AHurlingPlayer>(GetOwningPawn());
	if (!Canvas || !Player)
	{
		return;
	}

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

	Panel(Margin, Margin, 336, 102, Mint);
	Text(TEXT("ASHFIELD  /  TRAINING GROUND"), Gold, Margin + 16 * S, Margin + 11 * S);
	Text(TEXT("HURLING PRACTICE"), White, Margin + 16 * S, Margin + 33 * S, true);
	Text(TEXT("Below the bar: goal. Above: point."), Quiet, Margin + 16 * S, Margin + 73 * S);

	constexpr float ControlsWidth = 563.f;
	constexpr float StatusWidth = 402.f;
	const float ControlsY = Height - Margin - 67 * S;
	Panel(Margin, ControlsY, ControlsWidth, 67, Mint);
	Text(TEXT("WASD  Run    /    SHIFT  Sprint    /    MOUSE  Aim"), White, Margin + 16 * S, ControlsY + 10 * S);
	Text(TEXT("SPACE  Solo    /    LEFT CLICK  Strike    /    E  Scoop    /    R  Reset"), Quiet, Margin + 16 * S, ControlsY + 38 * S);

	const float AimX = Width * 0.5f;
	const float AimY = Height * 0.5f;
	DrawLine(AimX - 10 * S, AimY, AimX - 3 * S, AimY, White, 1.5f);
	DrawLine(AimX + 3 * S, AimY, AimX + 10 * S, AimY, White, 1.5f);

	const AHurlingSliotar* Ball = Player->GetSliotar();
	if (!Ball)
	{
		Text(TEXT("Ball unavailable. Restart practice."), Gold, Margin, ControlsY - 28 * S);
		return;
	}

	const auto& Shot = Ball->GetLastShot();
	const float ShotX = Width - Margin - 245 * S;
	Panel(ShotX, Margin, 245, 121, Gold);
	const float LabelX = ShotX + 15 * S;
	if (Shot.Number == 0)
	{
		Text(TEXT("SHOT LAB"), Gold, LabelX, Margin + 11 * S);
		Text(TEXT("Take a shot"), White, LabelX, Margin + 34 * S, true);
		Text(TEXT("Flight and first bounce appear here."), Quiet, LabelX, Margin + 87 * S);
	}
	else
	{
		Text(FString::Printf(TEXT("SHOT %02d   /   %s"), Shot.Number, Shot.bTimed ? TEXT("TIMED SOLO") : TEXT("STANDARD")),
			Gold, LabelX, Margin + 9 * S);
		Text(ShotResult(Shot.Result), White, LabelX, Margin + 31 * S, true);
		Text(FString::Printf(TEXT("%.1f m/s launch speed"), Shot.SpeedMetresPerSecond), Quiet, LabelX, Margin + 72 * S);
		const FString Range = Shot.bLanded
			? FString::Printf(TEXT("%.1f m bounce   /   %.1f m best"), Shot.RangeMetres, Ball->GetBestRange())
			: FString::Printf(TEXT("Best bounce: %.1f m"), Ball->GetBestRange());
		Text(Range, Quiet, LabelX, Margin + 94 * S);
	}

	const ESliotarState State = Ball->GetState();
	const float StatusX = Width - Margin - StatusWidth * S;
	const float StatusY = StatusX > 2 * Margin + ControlsWidth * S ? ControlsY : ControlsY - 79 * S;
	Panel(StatusX, StatusY, StatusWidth, 67, State == ESliotarState::Solo ? Gold : Mint);
	const FString& Cue = Player->GetPracticeCue();
	if (State == ESliotarState::Solo)
	{
		using namespace HurlingPractice;
		const float Age = Ball->GetSoloAge();
		const float BarX = StatusX + 14 * S;
		const float BarY = StatusY + 42 * S;
		const float BarWidth = (StatusWidth - 28.f) * S;
		const bool bTimed = IsTimedSolo(Age);
		Text(bTimed ? TEXT("GOOD TIMING  /  STRIKE NOW") : TEXT("SOLO  /  STRIKE IN THE GREEN"), bTimed ? Mint : White,
			BarX, StatusY + 10 * S);
		DrawRect(FLinearColor(0.12f, 0.20f, 0.23f), BarX, BarY, BarWidth, 10 * S);
		DrawRect(Mint, BarX + BarWidth * SoloWindowOpen / SoloEndTime, BarY,
			BarWidth * (SoloWindowClose - SoloWindowOpen) / SoloEndTime, 10 * S);
		DrawRect(White, BarX + BarWidth * FMath::Clamp(Age / SoloEndTime, 0.f, 1.f) - 2 * S, BarY - 3 * S, 4 * S, 16 * S);
	}
	else
	{
		const TCHAR* Status = State == ESliotarState::Carried ? TEXT("SLIOTAR CARRIED")
			: State == ESliotarState::Shot ? TEXT("FOLLOW THE SHOT") : TEXT("LOOSE SLIOTAR");
		const TCHAR* Hint = State == ESliotarState::Carried ? TEXT("Click for a shot, or Space to solo first.")
			: State == ESliotarState::Shot ? TEXT("First bounce sets your range.") : TEXT("Run to the ball and press E, or reset with R.");
		Text(Status, Mint, StatusX + 14 * S, StatusY + 10 * S);
		Text(Cue.IsEmpty() ? FString(Hint) : Cue, White, StatusX + 14 * S, StatusY + 37 * S);
	}

	if (State != ESliotarState::Carried)
	{
		FVector2D Screen;
		if (GetOwningPlayerController()->ProjectWorldLocationToScreen(Ball->GetActorLocation() + FVector(0, 0, 18), Screen, true)
			&& Screen.X > 10 && Screen.X < Width - 10 && Screen.Y > 10 && Screen.Y < Height - 10)
		{
			DrawLine(Screen.X - 5 * S, Screen.Y - 4 * S, Screen.X, Screen.Y, Gold, 2.f);
			DrawLine(Screen.X, Screen.Y, Screen.X + 5 * S, Screen.Y - 4 * S, Gold, 2.f);
		}
	}
}
