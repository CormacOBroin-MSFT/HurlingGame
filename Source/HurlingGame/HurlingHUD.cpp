#include "HurlingHUD.h"

#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Fonts/SlateFontInfo.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HurlAnimMetrics.h"
#include "HurlBeAProTuning.h"
#include "HurlCameraTuning.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingGameState.h"
#include "HurlingPlayer.h"
#include "HurlingPlayerState.h"
#include "HurlingPortraitRig.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSliotar.h"
#include "MatchCameraDirector.h"
#include "MatchCameraSettings.h"
#include "Misc/App.h"
#include "SliotarStateComponent.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	TAutoConsoleVariable<int32> CVarHurlDebugHUD(
		TEXT("hurl.Debug.HUD"),
		0,
		TEXT("Show debug HUD telemetry (wind/speed pill) during normal match play (0 = hidden, 1 = visible)."),
		ECVF_Default);

	const FLinearColor DarkGlass(0.03f, 0.045f, 0.055f, 0.86f);
	const FLinearColor ScoreBg(0.055f, 0.065f, 0.075f, 0.94f);
	const FLinearColor ClockBg(0.93f, 0.94f, 0.92f, 0.96f);
	const FLinearColor DarkText(0.06f, 0.07f, 0.08f, 1.0f);
	const FLinearColor ShadowCol(0.0f, 0.0f, 0.0f, 0.45f);
	const FLinearColor White(0.95f, 0.97f, 0.96f, 1.0f);
	const FLinearColor Quiet(0.72f, 0.78f, 0.78f, 1.0f);
	const FLinearColor Mint(0.28f, 0.88f, 0.56f, 1.0f);
	const FLinearColor Gold(0.96f, 0.76f, 0.24f, 1.0f);
	const FLinearColor Rival(0.92f, 0.34f, 0.26f, 1.0f);

	FLinearColor ContrastInk(const FColor& Bg)
	{
		const float Lum = (0.299f * Bg.R + 0.587f * Bg.G + 0.114f * Bg.B) / 255.f;
		return Lum > 0.58f ? DarkText : White;
	}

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

FVector2D AHurlingHUD::WorldDirectionOnScreen(const FVector& WorldDirection, double CameraYawDeg)
{
	// Screen up is the lens's forward on the ground, screen right its right.
	const FVector Up = FRotator(0.0, CameraYawDeg, 0.0).Vector();
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Up);
	return FVector2D(FVector::DotProduct(WorldDirection, Right), -FVector::DotProduct(WorldDirection, Up));
}

const TCHAR* AHurlingHUD::AimPrompt(double Attack, double CameraYawDeg)
{
	const FVector2D Goal = WorldDirectionOnScreen(FVector(Attack, 0.0, 0.0), CameraYawDeg);
	if (FMath::Abs(Goal.Y) > FMath::Abs(Goal.X))
	{
		return Goal.Y < 0.0 ? TEXT("Aim upfield") : TEXT("Aim downfield");
	}
	return Goal.X > 0.0 ? TEXT("Aim right") : TEXT("Aim left");
}

FVector2D AHurlingHUD::RadarUV(const FVector& World, double CameraYawDeg, bool& bOutPortrait)
{
	using namespace HurlingPractice;
	// The camera's forward snapped to the nearest pitch axis is the radar's up; its right is the radar's right.
	const double Yaw = FMath::DegreesToRadians(CameraYawDeg);
	const double Cos = FMath::Cos(Yaw);
	const double Sin = FMath::Sin(Yaw);
	bOutPortrait = FMath::Abs(Cos) >= FMath::Abs(Sin);
	const FVector Up = bOutPortrait ? FVector(Cos >= 0.0 ? 1.0 : -1.0, 0.0, 0.0) : FVector(0.0, Sin >= 0.0 ? 1.0 : -1.0, 0.0);
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Up);
	const double UpHalf = bOutPortrait ? GoalLine : Touchline;
	const double RightHalf = bOutPortrait ? Touchline : GoalLine;
	return FVector2D(0.5 + FVector::DotProduct(World, Right) / (2.0 * RightHalf), 0.5 - FVector::DotProduct(World, Up) / (2.0 * UpHalf));
}

FString AHurlingHUD::BallArrowLabel(double DistanceCm)
{
	return FString::Printf(TEXT("BALL • %d m"), FMath::RoundToInt32(DistanceCm / 100.0));
}

namespace
{
	// fix-visual-qa-1 V1: HUD layout metrics at UI scale 1 (1600 x 900).
	constexpr float HudMargin = 24.f;
	constexpr float PillPadX = 12.f;
	constexpr float PillPadY = 4.f;
	constexpr float PillMinH = 24.f;
	constexpr float SkipMinH = 26.f;
	constexpr float StackGap = 4.f;
	constexpr float BannerPadX = 18.f;
	constexpr float BannerPadTop = 6.f;
	constexpr float BannerBarSpace = 9.f;
	constexpr float BannerMinH = 34.f;
	constexpr float BannerGap = 12.f;
	constexpr float ScorebugW = 206.f;
	constexpr float ScorebugH = 83.f;
	constexpr float ModalBaseW = 580.f;
	constexpr float ModalPadX = 26.f;
	constexpr float ModalPadBottom = 24.f;
	constexpr float GuideLinePitch = 22.f;
	constexpr float PauseModalH = 638.f;
	constexpr float PauseGuideTop = 514.f;
	constexpr float SetupModalH = 558.f;
	constexpr float SetupGuideTop = 434.f;
	constexpr float RatingModalH = 420.f;
	constexpr float RatingTop = 231.f;
	constexpr float RatingBoxInsetX = 18.f;
	constexpr float RatingTextInsetX = 12.f;
	constexpr float RatingBoxMinH = 108.f;
	constexpr float RatingFirstDetail = 41.f;
	constexpr float RatingPadBottom = 8.f;
	constexpr float RatingFooterGap = 21.f;
	constexpr float RatingFooterToBottom = 60.f;

	FBox2D MakeRect(float X, float Y, float W, float H)
	{
		return FBox2D(FVector2D(X, Y), FVector2D(X + W, Y + H));
	}

	/** A text rect of Size centred in Backdrop. */
	FBox2D CentreText(const FBox2D& Backdrop, const FVector2D& Size)
	{
		const FVector2D Centre = Backdrop.GetCenter();
		return FBox2D(Centre - Size * 0.5, Centre + Size * 0.5);
	}

	bool Overlaps(const FBox2D& A, const FBox2D& B)
	{
		return A.bIsValid && B.bIsValid && A.Min.X < B.Max.X && A.Max.X > B.Min.X && A.Min.Y < B.Max.Y && A.Max.Y > B.Min.Y;
	}

	/** Lines of text stacked from Top at X, one rect per line (the HUD wraps its text at separators and words before
	 *  measuring). Every size is drawn at TextScale; a line still wider than MaxW (an unbreakable string) is scaled down to
	 *  fit, its own scale in OutScales. Returns the bottom of the last line. */
	float StackLines(const TArray<FVector2D>& Sizes, int32 FirstLine, int32 LastLine, float X, float Top, float MaxW, float MinPitch,
		float TextScale, TArray<FBox2D>& OutRects, TArray<int32>& OutSource, TArray<float>& OutScales)
	{
		float Y = Top;
		float Bottom = Top;
		bool bFirst = true;
		for (int32 Line = FirstLine; Line <= LastLine && Line < Sizes.Num(); ++Line)
		{
			const FVector2D Size(FMath::Max(Sizes[Line].X, 1.0) * TextScale, FMath::Max(Sizes[Line].Y, 1.0) * TextScale);
			const float Fit = FMath::Min(1.f, FMath::Max(MaxW, 1.f) / static_cast<float>(Size.X));
			if (!bFirst)
			{
				Y = FMath::Max(Y + MinPitch, Bottom + 2.f * TextScale);
			}
			bFirst = false;
			OutRects.Add(MakeRect(X, Y, static_cast<float>(Size.X) * Fit, static_cast<float>(Size.Y) * Fit));
			OutSource.Add(Line);
			OutScales.Add(TextScale * Fit);
			Bottom = Y + static_cast<float>(Size.Y) * Fit;
		}
		return Bottom;
	}

	/** Centres a W x H card in the viewport, kept inside Safe. */
	FBox2D CentreCard(const FVector2D& Viewport, const FBox2D& Safe, float W, float H)
	{
		const float X = FMath::Clamp((static_cast<float>(Viewport.X) - W) * 0.5f, static_cast<float>(Safe.Min.X), FMath::Max(static_cast<float>(Safe.Min.X), static_cast<float>(Safe.Max.X) - W));
		const float Y = FMath::Clamp((static_cast<float>(Viewport.Y) - H) * 0.5f, static_cast<float>(Safe.Min.Y), FMath::Max(static_cast<float>(Safe.Min.Y), static_cast<float>(Safe.Max.Y) - H));
		return MakeRect(X, Y, W, H);
	}

	/** A modal laid out at UI scale S times ContentScale; if its content is taller than the safe zone, the whole card (its
	 *  offsets and its text) shrinks by the shortfall so everything stays inside. */
	template <typename LayoutFn>
	auto FitModalToSafeZone(const FBox2D& Safe, LayoutFn&& Layout)
	{
		auto Out = Layout(1.f);
		const float SafeH = static_cast<float>(Safe.GetSize().Y);
		if (Out.ContentHeight > SafeH)
		{
			Out = Layout(FMath::Max(0.05f, SafeH / Out.ContentHeight * 0.995f));
		}
		return Out;
	}

	/** The controller-guide modal (Setup or Pause): widened to its widest guide line, unbreakable lines scaled to fit. */
	FHurlPauseModalLayout LayoutGuideModal(const FVector2D& Viewport, float BaseH, float GuideTop, const TArray<FVector2D>& Sizes)
	{
		const float S = AHurlingHUD::ComputeUIScale(Viewport);
		const FBox2D Safe = AHurlingHUD::ComputeSafeZone(Viewport);
		const float SafeW = static_cast<float>(Safe.GetSize().X);
		float Widest = 0.f;
		for (const FVector2D& Size : Sizes)
		{
			Widest = FMath::Max(Widest, static_cast<float>(Size.X));
		}
		return FitModalToSafeZone(Safe, [&](float K)
		{
			const float MS = S * K;
			const float W = FMath::Min(FMath::Max(ModalBaseW * MS, Widest * K + 2.f * ModalPadX * MS), SafeW);
			FHurlPauseModalLayout Out;
			Out.ContentScale = K;
			// Laid out from a card top of 0, then moved with the centred card.
			const float Bottom = StackLines(Sizes, 0, Sizes.Num() - 1, ModalPadX * MS, GuideTop * MS, W - 2.f * ModalPadX * MS,
				GuideLinePitch * MS, K, Out.GuideLineRects, Out.GuideLineSource, Out.GuideLineScale);
			Out.ContentHeight = FMath::Max(BaseH * MS, Bottom + ModalPadBottom * MS);
			Out.ModalRect = CentreCard(Viewport, Safe, W, FMath::Min(Out.ContentHeight, static_cast<float>(Safe.GetSize().Y)));
			for (FBox2D& Rect : Out.GuideLineRects)
			{
				Rect = Rect.ShiftBy(Out.ModalRect.Min);
			}
			return Out;
		});
	}

	/** Text of Size drawn centred in Backdrop, scaled down (OutScale) if it is wider than the backdrop less PadX each side. */
	FBox2D FitTextIn(const FBox2D& Backdrop, const FVector2D& Size, float PadX, float& OutScale)
	{
		const double InnerW = FMath::Max(Backdrop.GetSize().X - 2.0 * PadX, 1.0);
		const double InnerH = FMath::Max(Backdrop.GetSize().Y, 1.0);
		OutScale = static_cast<float>(FMath::Min(1.0, FMath::Min(InnerW / FMath::Max(Size.X, 1.0), InnerH / FMath::Max(Size.Y, 1.0))));
		return CentreText(Backdrop, Size * OutScale);
	}
}

float AHurlingHUD::ComputeUIScale(const FVector2D& ViewportSize)
{
	// Height-bound on screens wider than 16:9, so an ultrawide HUD is no taller than a 16:9 one of the same height. A small
	// window scales down with it (the modals also shrink to the safe zone).
	const float ByWidth = static_cast<float>(ViewportSize.X) / 1600.f;
	const float ByHeight = static_cast<float>(ViewportSize.Y) / 900.f;
	return FMath::Clamp(FMath::Min(ByWidth, ByHeight), 0.35f, 2.2f);
}

FBox2D AHurlingHUD::ComputeSafeZone(const FVector2D& ViewportSize)
{
	const float Margin = FMath::Min(HudMargin * ComputeUIScale(ViewportSize), 0.25f * static_cast<float>(FMath::Min(ViewportSize.X, ViewportSize.Y)));
	return FBox2D(FVector2D(Margin, Margin), ViewportSize - FVector2D(Margin, Margin));
}

FHurlTopRightOverlayLayout AHurlingHUD::ComputeTopRightOverlayLayout(const FVector2D& ViewportSize, const FVector2D& CameraBadgeTextSize,
	bool bBeAPro, const FVector2D& BeAProPillTextSize, bool bInReplay, const FVector2D& ReplayBannerTextSize, const FVector2D& SkipPillTextSize)
{
	const float S = ComputeUIScale(ViewportSize);
	const FBox2D Safe = ComputeSafeZone(ViewportSize);
	const float SafeW = static_cast<float>(Safe.GetSize().X);
	FHurlTopRightOverlayLayout Out;

	// One right-aligned column, as wide as its widest text (at most half the safe zone; wider text is scaled to fit): the
	// camera badge, the Be a Pro pill, the skip pill.
	float ColumnW = static_cast<float>(CameraBadgeTextSize.X);
	ColumnW = FMath::Max(ColumnW, bBeAPro ? static_cast<float>(BeAProPillTextSize.X) : 0.f);
	ColumnW = FMath::Max(ColumnW, bInReplay ? static_cast<float>(SkipPillTextSize.X) : 0.f);
	ColumnW = FMath::Min(ColumnW + 2.f * PillPadX * S, 0.5f * SafeW);
	const float ColumnX = static_cast<float>(Safe.Max.X) - ColumnW;
	float Y = static_cast<float>(Safe.Min.Y);
	const auto Pill = [&](const FVector2D& TextSize, float MinH, FBox2D& OutRect, FBox2D& OutText, float& OutScale)
	{
		const float H = FMath::Max(MinH * S, static_cast<float>(TextSize.Y) + 2.f * PillPadY * S);
		OutRect = MakeRect(ColumnX, Y, ColumnW, H);
		OutText = FitTextIn(OutRect, TextSize, PillPadX * S * 0.5f, OutScale);
		Y += H + StackGap * S;
	};
	Pill(CameraBadgeTextSize, PillMinH, Out.CameraBadgeRect, Out.CameraBadgeTextRect, Out.CameraBadgeTextScale);
	if (bBeAPro)
	{
		Pill(BeAProPillTextSize, PillMinH, Out.BeAProPillRect, Out.BeAProPillTextRect, Out.BeAProPillTextScale);
	}
	if (!bInReplay)
	{
		return Out;
	}
	Pill(SkipPillTextSize, SkipMinH, Out.SkipPillRect, Out.SkipPillTextRect, Out.SkipPillTextScale);

	// The replay banner: its measured text plus padding (at most the safe zone's width, wider text scaled to fit), centred
	// at the top, clear of the scorebug and the column (between them if it fits, else below both).
	const float BannerW = FMath::Min(static_cast<float>(ReplayBannerTextSize.X) + 2.f * BannerPadX * S, SafeW);
	const float BannerH = FMath::Max(BannerMinH * S, static_cast<float>(ReplayBannerTextSize.Y) + (BannerPadTop + BannerBarSpace) * S);
	const FBox2D Scorebug = MakeRect(static_cast<float>(Safe.Min.X), static_cast<float>(Safe.Min.Y), ScorebugW * S, ScorebugH * S);
	const FBox2D Column(FVector2D(ColumnX, Safe.Min.Y), FVector2D(Safe.Max.X, Y));
	const float GapL = static_cast<float>(Scorebug.Max.X) + BannerGap * S;
	const float GapR = ColumnX - BannerGap * S;
	float BannerX = (static_cast<float>(ViewportSize.X) - BannerW) * 0.5f;
	float BannerY = static_cast<float>(Safe.Min.Y);
	if (BannerW <= GapR - GapL)
	{
		BannerX = FMath::Clamp(BannerX, GapL, GapR - BannerW);
	}
	else
	{
		BannerX = FMath::Clamp(BannerX, static_cast<float>(Safe.Min.X), static_cast<float>(Safe.Max.X) - BannerW);
		const FBox2D Trial = MakeRect(BannerX, BannerY, BannerW, BannerH);
		float Below = BannerY;
		for (const FBox2D& Avoid : {Scorebug, Column})
		{
			if (Overlaps(Trial, Avoid))
			{
				Below = FMath::Max(Below, static_cast<float>(Avoid.Max.Y) + BannerGap * S);
			}
		}
		BannerY = FMath::Min(Below, static_cast<float>(Safe.Max.Y) - BannerH);
	}
	Out.ReplayBannerRect = MakeRect(BannerX, BannerY, BannerW, BannerH);
	// The text sits above the progress bar.
	const FBox2D TextArea = MakeRect(BannerX, BannerY, BannerW, BannerH - BannerBarSpace * S);
	Out.ReplayBannerTextRect = FitTextIn(TextArea, ReplayBannerTextSize, BannerPadX * S * 0.5f, Out.ReplayBannerTextScale);
	return Out;
}

FHurlPauseModalLayout AHurlingHUD::ComputePauseModalLayout(const FVector2D& ViewportSize, bool bBeAPro, const TArray<FVector2D>& GuideLineTextSizes)
{
	// Team play and Be a Pro share the card; only their last guide line differs, and it comes in measured.
	(void)bBeAPro;
	return LayoutGuideModal(ViewportSize, PauseModalH, PauseGuideTop, GuideLineTextSizes);
}

FHurlFullTimeRatingLayout AHurlingHUD::ComputeFullTimeRatingLayout(const FVector2D& ViewportSize, const TArray<FVector2D>& RatingLineTextSizes)
{
	const float S = ComputeUIScale(ViewportSize);
	const FBox2D Safe = ComputeSafeZone(ViewportSize);
	const float SafeW = static_cast<float>(Safe.GetSize().X);
	float Widest = 0.f;
	for (const FVector2D& Size : RatingLineTextSizes)
	{
		Widest = FMath::Max(Widest, static_cast<float>(Size.X));
	}
	return FitModalToSafeZone(Safe, [&](float K)
	{
		const float MS = S * K;
		const float Inset = (RatingBoxInsetX + RatingTextInsetX) * MS;
		const float W = FMath::Min(FMath::Max(ModalBaseW * MS, Widest * K + 2.f * Inset), SafeW);
		FHurlFullTimeRatingLayout Out;
		Out.ContentScale = K;
		// From a card top of 0: the title row, then the detail lines from RatingFirstDetail down.
		const float BoxTop = RatingTop * MS;
		const float TextTop = BoxTop + 7.f * MS;
		const float MaxLineW = W - 2.f * Inset;
		float Bottom = TextTop;
		if (!RatingLineTextSizes.IsEmpty())
		{
			Bottom = StackLines(RatingLineTextSizes, 0, 0, Inset, TextTop, MaxLineW, GuideLinePitch * MS, K,
				Out.RatingLineRects, Out.RatingLineSource, Out.RatingLineScale);
			Bottom = StackLines(RatingLineTextSizes, 1, RatingLineTextSizes.Num() - 1, Inset,
				FMath::Max(BoxTop + RatingFirstDetail * MS, Bottom + 4.f * MS), MaxLineW, GuideLinePitch * MS, K,
				Out.RatingLineRects, Out.RatingLineSource, Out.RatingLineScale);
		}
		const float BoxH = FMath::Max(RatingBoxMinH * MS, Bottom + RatingPadBottom * MS - BoxTop);
		Out.FooterOffset = BoxTop + BoxH + RatingFooterGap * MS;
		Out.ContentHeight = FMath::Max(RatingModalH * MS, Out.FooterOffset + RatingFooterToBottom * MS);
		Out.ModalRect = CentreCard(ViewportSize, Safe, W, FMath::Min(Out.ContentHeight, static_cast<float>(Safe.GetSize().Y)));
		Out.RatingCardRect = MakeRect(static_cast<float>(Out.ModalRect.Min.X) + RatingBoxInsetX * MS, static_cast<float>(Out.ModalRect.Min.Y) + BoxTop,
			W - 2.f * RatingBoxInsetX * MS, BoxH);
		for (FBox2D& Rect : Out.RatingLineRects)
		{
			Rect = Rect.ShiftBy(Out.ModalRect.Min);
		}
		return Out;
	});
}
TArray<FString> AHurlingHUD::WrapHudText(const FString& Line, float MaxW, TFunctionRef<float(const FString&)> MeasureWidth)
{
	// Tokens joined by the "   •   " separator; a segment wider than MaxW on its own breaks into words. A single word wider
	// than MaxW stays whole (the layout draws that line scaled to fit).
	const FString Separator(TEXT("   •   "));
	TArray<FString> Segments;
	Line.ParseIntoArray(Segments, *Separator, true);
	TArray<TPair<FString, FString>> Tokens;
	for (const FString& Segment : Segments)
	{
		if (MeasureWidth(Segment) <= MaxW)
		{
			Tokens.Emplace(Segment, Separator);
			continue;
		}
		TArray<FString> Words;
		Segment.ParseIntoArrayWS(Words);
		for (int32 Word = 0; Word < Words.Num(); ++Word)
		{
			Tokens.Emplace(Words[Word], Word == 0 ? Separator : FString(TEXT(" ")));
		}
	}
	TArray<FString> Lines;
	FString Current;
	for (const TPair<FString, FString>& Token : Tokens)
	{
		const FString Joined = Current.IsEmpty() ? Token.Key : Current + Token.Value + Token.Key;
		if (!Current.IsEmpty() && MeasureWidth(Joined) > MaxW)
		{
			Lines.Add(Current);
			Current = Token.Key;
		}
		else
		{
			Current = Joined;
		}
	}
	if (!Current.IsEmpty())
	{
		Lines.Add(Current);
	}
	return Lines;
}
FHurlPauseModalLayout AHurlingHUD::ComputeSetupModalLayout(const FVector2D& ViewportSize, const TArray<FVector2D>& GuideLineTextSizes)
{
	return LayoutGuideModal(ViewportSize, SetupModalH, SetupGuideTop, GuideLineTextSizes);
}

FString AHurlingHUD::ResolveCameraBadgeText(const AHurlingPracticeController& Controller)
{
	// The dead-ball rig's cine cameras are not the user's camera: the badge says so rather than naming it.
	const auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller.PlayerCameraManager);
	if (CamMgr && CamMgr->IsDeadBallRigViewing())
	{
		return TEXT("SET PIECE");
	}
	return FString::Printf(TEXT("%s  •  %s  •  D-PAD"), *FString(Controller.GetCameraViewName()).ToUpper(),
		*Controller.GetCameraClosenessName().ToUpper());
}

AHurlingHUD::AHurlingHUD()
{
	static ConstructorHelpers::FObjectFinder<UFont> Roboto(TEXT("/Engine/EngineFonts/Roboto.Roboto"));
	if (Roboto.Succeeded())
	{
		BroadcastFont = Roboto.Object;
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
	// The wind arrow and the Shot Lab prompt follow the camera's actual yaw (any camera, either half).
	FVector ViewEye;
	FRotator ViewAngle;
	Controller->GetPlayerViewPoint(ViewEye, ViewAngle);
	const double ViewYawDeg = ViewAngle.Yaw;
	const float Width = Canvas->ClipX;
	const float Height = Canvas->ClipY;
	const float S = ComputeUIScale(FVector2D(Width, Height));
	const float Margin = 24.f * S;

	UFont* ActiveFont = BroadcastFont ? BroadcastFont.Get() : GEngine->GetMediumFont();
	const auto FontFor = [&](int32 PtSize, bool bBold)
	{
		const int32 ScaledPt = FMath::Clamp(FMath::RoundToInt(PtSize * S), 8, 64);
		return FSlateFontInfo(ActiveFont, ScaledPt, bBold ? FName(TEXT("Bold")) : FName(TEXT("Regular")));
	};
	// fix-visual-qa-1 V1: the drawn extent of a label (the layout is sized from it, never from fixed widths).
	const auto Measure = [&](const FString& Value, int32 PtSize, bool bBold = false) -> FVector2D
	{
		const FSlateFontInfo FontInfo = FontFor(PtSize, bBold);
		if (FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer())
		{
			return FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Value, FontInfo);
		}
		return FVector2D(Value.Len() * FontInfo.Size * 0.62, FontInfo.Size * 1.35);
	};
	const auto DrawLabel = [&](const FString& Value, const FLinearColor& Colour, float X, float Y, int32 PtSize,
		bool bBold = false, bool bCenterX = false, bool bShadow = true, float TextScale = 1.f)
	{
		FCanvasTextItem Item(FVector2D(X, Y), FText::FromString(Value), FontFor(PtSize, bBold), Colour);
		Item.bCentreX = bCenterX;
		Item.Scale = FVector2D(TextScale, TextScale);
		if (bShadow)
		{
			Item.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.55f), FVector2D(1.f, 1.5f));
		}
		Canvas->DrawItem(Item);
	};

	const auto Box = [&](float X, float Y, float W, float H, const FLinearColor& Col)
	{
		DrawRect(Col, X, Y, W, H);
	};

	const auto Card = [&](float X, float Y, float W, float H, const FLinearColor& Accent, bool bRightAccent = false)
	{
		Box(X + 3 * S, Y + 3 * S, W, H, ShadowCol);
		Box(X, Y, W, H, DarkGlass);
		Box(bRightAccent ? X + W - 4 * S : X, Y, 4 * S, H, Accent);
	};

	// Stylized club jersey + player helmet avatar badge matching TV broadcast player cards.
	const auto DrawBadge = [&](float X, float Y, float Size, const FColor& Jersey, const FColor& Trim, const FColor& Helmet, int32 Num)
	{
		const FLinearColor JCol = FLinearColor::FromSRGBColor(Jersey);
		const FLinearColor TCol = FLinearColor::FromSRGBColor(Trim);
		const FLinearColor HCol = FLinearColor::FromSRGBColor(Helmet);
		Box(X, Y, Size, Size, FLinearColor(0.08f, 0.11f, 0.13f, 0.96f));
		// Shoulders / jersey fill in lower half
		Box(X + Size * 0.12f, Y + Size * 0.54f, Size * 0.76f, Size * 0.42f, JCol);
		Box(X + Size * 0.12f, Y + Size * 0.54f, Size * 0.76f, Size * 0.08f, TCol);
		// Stylized helmet dome in upper half
		Box(X + Size * 0.24f, Y + Size * 0.11f, Size * 0.52f, Size * 0.36f, HCol);
		Box(X + Size * 0.28f, Y + Size * 0.31f, Size * 0.44f, Size * 0.16f, FLinearColor(0.22f, 0.24f, 0.26f, 0.85f));
		// Shirt number centred on jersey chest
		DrawLabel(FString::Printf(TEXT("%d"), Num), ContrastInk(Jersey), X + Size * 0.5f, Y + Size * 0.62f, 11, true, true, true);
	};

	// Renders a live 3D studio portrait from AHurlingPortraitRig when available, falling back to a crisp badge in headless runs.
	const auto DrawPortrait = [&](float X, float Y, float Size, bool bHomeSlot, const AHurlingPlayer* Subject,
		const FColor& Jersey, const FColor& Trim)
	{
		if (Subject)
		{
			if (const auto* StatePtr = GetWorld()->GetGameState<AHurlingGameState>())
			{
				if (AHurlingPortraitRig* Rig = StatePtr->GetPortraitRig(); Rig && FApp::CanEverRender() && !IsRunningCommandlet())
				{
					Rig->CapturePortrait(bHomeSlot, Jersey, Trim, Subject->GetHelmetColor(),
						Subject->GetSkinColor(), Subject->GetHairColor(), Subject->GetShirtNumber(), Subject->GetArchetypeMesh());
					if (UTextureRenderTarget2D* RT = Rig->GetPortraitTexture(bHomeSlot); RT && RT->GetResource())
					{
						Box(X - 1.f * S, Y - 1.f * S, Size + 2.f * S, Size + 2.f * S, FLinearColor(0.95f, 0.97f, 0.96f, 0.22f));
						FCanvasTileItem Tile(FVector2D(X, Y), RT->GetResource(), FVector2D(Size, Size), FLinearColor::White);
						Tile.BlendMode = SE_BLEND_Opaque;
						Canvas->DrawItem(Tile);
						// Small shirt number pip tucked in the bottom-right corner of the portrait frame.
						const float PipW = 18.f * S;
						const float PipH = 14.f * S;
						Box(X + Size - PipW, Y + Size - PipH, PipW, PipH, FLinearColor::FromSRGBColor(Jersey));
						DrawLabel(FString::Printf(TEXT("%d"), Subject->GetShirtNumber()), ContrastInk(Jersey),
							X + Size - PipW * 0.5f, Y + Size - PipH + 1.f * S, 8, true, true, false);
						return;
					}
				}
			}
			DrawBadge(X, Y, Size, Jersey, Trim, Subject->GetHelmetColor(), Subject->GetShirtNumber());
		}
	};

	const auto Project = [Controller, Width, Height](const FVector& World, FVector2D& Screen)
	{
		return Controller->ProjectWorldLocationToScreen(World, Screen, true)
			&& Screen.X > 12 && Screen.X < Width - 12 && Screen.Y > 12 && Screen.Y < Height - 12;
	};

	// Match state from the game state and the Be a Pro ledger from the human's player state. The mode is kept only for the
	// drill roster (teammate, defenders, keeper, clearance warning) and the receiver previews.
	const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	const auto* MatchState = GetWorld()->GetGameState<AHurlingGameState>();
	const auto* Human = PracticeController ? PracticeController->GetPlayerState<AHurlingPlayerState>() : nullptr;
	const FHurlProStats NoProStats;
	const FHurlProCall NoProCall;
	const FHurlProIndicator NoProIndicator;
	const FHurlProStats& HumanProStats = Human ? Human->GetProStats() : NoProStats;
	const FHurlProCall& HumanProCall = Human ? Human->GetProCall() : NoProCall;
	const FHurlProIndicator& HumanProIndicator = Human ? Human->GetProIndicator() : NoProIndicator;
	const bool bMatch = MatchState && MatchState->IsMatch();
	const bool bFullTime = bMatch && MatchState->GetRestart() == HurlingMatch::ERestart::FullTime;
	const auto* ReplaySub = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>();
	const bool bInReplay = ReplaySub && ReplaySub->IsPlayingReplay();

	// fix-visual-qa-1 V1: the top bar (camera badge, Be a Pro pill, replay banner and skip pill) laid out from measured text.
	struct FTopBar
	{
		FHurlTopRightOverlayLayout Layout;
		FString CameraText;
		FString ProText;
		FString BannerText;
		FString SkipText;
	};
	const auto MakeTopBar = [&]()
	{
		FTopBar Bar;
		Bar.CameraText = PracticeController ? ResolveCameraBadgeText(*PracticeController) : FString();
		const bool bPro = MatchState && MatchState->IsBeAPro();
		if (bPro)
		{
			const int32 ProShirt = MatchState->GetMatchOptions().ProShirt;
			Bar.ProText = FString::Printf(TEXT("BE A PRO  •  #%d %s  •  RATING %.1f"), ProShirt,
				UHurlBeAProTuning::GetPositionTag(ProShirt), (Human ? Human->GetProRating() : 0.f));
		}
		if (bInReplay)
		{
			Bar.BannerText = ReplaySub->GetReplayBannerText();
			Bar.SkipText = TEXT("A   SKIP REPLAY");
		}
		Bar.Layout = ComputeTopRightOverlayLayout(FVector2D(Width, Height), Measure(Bar.CameraText, 9, true), bPro,
			Measure(Bar.ProText, 9, true), bInReplay, Measure(Bar.BannerText, 13, true), Measure(Bar.SkipText, 10, true));
		return Bar;
	};

	// ---- Match Setup, Pause, and Full-Time overlays (with clean controller-only reference) ----
	if (MatchState && PracticeController && (MatchState->IsSetup() || Controller->IsPaused() || bFullTime))
	{
		using namespace HurlingMatch;
		const FOptions& Options = MatchState->GetMatchOptions();
		const bool bShowControls = MatchState->IsSetup() || Controller->IsPaused();
		const bool bProSummary = bFullTime && MatchState->IsBeAPro();
		const FString ModeValue = Options.bBeAPro
			? FString::Printf(TEXT("Pro  #%d %s"), Options.ProShirt, UHurlBeAProTuning::GetPositionName(Options.ProShirt))
			: FString(TEXT("Team play"));
		// fix-visual-qa-1 V1: the card is sized from its measured lines (the guide, or the Be a Pro rating), wrapping at the
		// separators, then at words, whatever still does not fit inside the safe zone; a card taller than the safe zone
		// shrinks as a whole (ContentScale), and a single word wider than the card is drawn scaled to fit.
		const FVector2D Viewport(Width, Height);
		const FString Separator(TEXT("   •   "));
		const auto Wrap = [&](const FString& Line, int32 PtSize, bool bBold, float MaxW, TArray<FString>& OutLines)
		{
			OutLines.Append(WrapHudText(Line, MaxW, [&](const FString& Text) { return static_cast<float>(Measure(Text, PtSize, bBold).X); }));
		};		const TCHAR* GuideText[] = {
			TEXT("LS Move   •   RT Sprint   •   Hold RB Solo on bas   •   D-pad L/R Camera   •   U/D Closeness"),
			TEXT("A Pass   •   LB + A Lob   •   Hold Y Through ball   •   B Point   •   LB + B Goal"),
			TEXT("Off the ball:  X Tackle / Scoop / Jump catch   •   B Shoulder   •   Hold LT Jockey   •   Hold LB Guard"),
			Options.bBeAPro ? TEXT("Be a Pro:  A off the ball Call for pass   •   Hold R3 Ball focus   •   B then A Feint")
				: TEXT("Tap LB Switch nearest   •   R3 + RS + Tap LB Pick teammate (Pro camera: hold R3 Ball focus)   •   B then A Feint"),
		};
		constexpr int32 GuidePt = 11;
		TArray<FString> GuideLines;
		TArray<int32> GuideLineOrigin;
		FHurlPauseModalLayout Guide;
		const auto LayoutGuide = [&](const TArray<FVector2D>& Sizes)
		{
			return MatchState->IsSetup() ? ComputeSetupModalLayout(Viewport, Sizes) : ComputePauseModalLayout(Viewport, Options.bBeAPro, Sizes);
		};
		if (bShowControls)
		{
			// Size the card from the whole lines, wrap them to its inner width (at the card's scale), then lay out what is drawn.
			TArray<FVector2D> Sizes;
			for (const TCHAR* Line : GuideText)
			{
				Sizes.Add(Measure(Line, GuidePt));
			}
			const FHurlPauseModalLayout Sized = LayoutGuide(Sizes);
			const float InnerW = (static_cast<float>(Sized.ModalRect.GetSize().X) - 52.f * S * Sized.ContentScale) / Sized.ContentScale;
			Sizes.Reset();
			for (int32 Line = 0; Line < UE_ARRAY_COUNT(GuideText); ++Line)
			{
				const int32 First = GuideLines.Num();
				Wrap(GuideText[Line], GuidePt, false, InnerW, GuideLines);
				for (int32 Wrapped = First; Wrapped < GuideLines.Num(); ++Wrapped)
				{
					GuideLineOrigin.Add(Line);
				}
			}
			for (const FString& Line : GuideLines)
			{
				Sizes.Add(Measure(Line, GuidePt));
			}
			Guide = LayoutGuide(Sizes);
		}

		const FHurlProStats& ProStats = HumanProStats;
		const FHurlProRatingBreakdown Rating = UHurlBeAProTuning::GetDefault().ComputeRatingBreakdown(ProStats);
		const FString RatingTitle = FString::Printf(TEXT("YOUR RATING   %.1f"), Rating.Rating);
		const FString RatingTag = FString::Printf(TEXT("#%d %s"), Options.ProShirt, UHurlBeAProTuning::GetPositionName(Options.ProShirt));
		const float RatingTagGap = 24.f * S;
		const FVector2D RatingTitleSize = Measure(RatingTitle, 18, true);
		const FVector2D RatingTagSize = Measure(RatingTag, 11, true);
		const FString RatingText[] = {
			FString::Printf(TEXT("Touches %d   •   Passes %d / %d   •   Scores %d-%02d (%d shots)"),
				ProStats.Touches, ProStats.PassesCompleted, ProStats.PassesAttempted, ProStats.Goals, ProStats.Points, ProStats.Shots),
			FString::Printf(TEXT("Tackles won %d / %d   •   Frees conceded %d   •   In position %d%%   •   Calls answered %d / %d"),
				ProStats.TacklesWon, ProStats.TacklesAttempted, ProStats.FoulsConceded,
				FMath::RoundToInt(ProStats.InPositionFraction() * 100.f), ProStats.CallsAnswered, ProStats.CallsMade),
			FString::Printf(TEXT("Involvement %+.1f   •   Passing %+.1f   •   Scoring %+.1f   •   Defending %+.1f   •   Positioning %+.1f"),
				Rating.Touches + Rating.Involvement, Rating.Passing, Rating.Scoring, Rating.Defending + Rating.Discipline, Rating.Positioning),
		};
		const int32 RatingPt[] = {11, 11, 10};
		const FLinearColor RatingInk[] = {White, White, Quiet};
		TArray<FString> RatingLines;
		TArray<int32> RatingLineStyle;
		FHurlFullTimeRatingLayout RatingLayout;
		if (bProSummary)
		{
			TArray<FVector2D> Sizes = {FVector2D(RatingTitleSize.X + RatingTagGap + RatingTagSize.X, FMath::Max(RatingTitleSize.Y, RatingTagSize.Y))};
			for (int32 Line = 0; Line < UE_ARRAY_COUNT(RatingText); ++Line)
			{
				Sizes.Add(Measure(RatingText[Line], RatingPt[Line]));
			}
			const FHurlFullTimeRatingLayout Sized = ComputeFullTimeRatingLayout(Viewport, Sizes);
			const float InnerW = (static_cast<float>(Sized.RatingCardRect.GetSize().X) - 24.f * S * Sized.ContentScale) / Sized.ContentScale;
			Sizes.SetNum(1);
			for (int32 Line = 0; Line < UE_ARRAY_COUNT(RatingText); ++Line)
			{
				const int32 First = RatingLines.Num();
				Wrap(RatingText[Line], RatingPt[Line], false, InnerW, RatingLines);
				for (int32 Wrapped = First; Wrapped < RatingLines.Num(); ++Wrapped)
				{
					RatingLineStyle.Add(Line);
					Sizes.Add(Measure(RatingLines[Wrapped], RatingPt[Line]));
				}
			}
			RatingLayout = ComputeFullTimeRatingLayout(Viewport, Sizes);
		}

		const FBox2D ModalRect = bShowControls ? Guide.ModalRect : bProSummary ? RatingLayout.ModalRect
			: [&] { const FBox2D Safe = ComputeSafeZone(Viewport); const float W = 580.f * S; const float H = 332.f * S;
				const FVector2D Min((Width - W) * 0.5f, FMath::Max(static_cast<float>(Safe.Min.Y), (Height - H) * 0.5f));
				return FBox2D(Min, Min + FVector2D(W, H)); }();
		// Everything on the card is laid out at the UI scale times the card's ContentScale (K) and drawn at K.
		const float K = bShowControls ? Guide.ContentScale : bProSummary ? RatingLayout.ContentScale : 1.f;
		const float MS = S * K;
		const auto DrawScaled = [&](const FString& Value, const FLinearColor& Colour, float LabelX, float LabelY, int32 PtSize, bool bBold, float Scale)
		{
			FCanvasTextItem Item(FVector2D(LabelX, LabelY), FText::FromString(Value), FontFor(PtSize, bBold), Colour);
			Item.Scale = FVector2D(Scale, Scale);
			Item.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.55f), FVector2D(1.f, 1.5f));
			Canvas->DrawItem(Item);
		};
		const auto ML = [&](const FString& Value, const FLinearColor& Colour, float LabelX, float LabelY, int32 PtSize, bool bBold = false)
		{
			DrawScaled(Value, Colour, LabelX, LabelY, PtSize, bBold, K);
		};
		const float ModalW = static_cast<float>(ModalRect.GetSize().X);
		const float ModalH = static_cast<float>(ModalRect.GetSize().Y);
		const float X = static_cast<float>(ModalRect.Min.X);
		const float Y = static_cast<float>(ModalRect.Min.Y);
		Box(0, 0, Width, Height, FLinearColor(0.01f, 0.018f, 0.024f, 0.62f));
		Card(X, Y, ModalW, ModalH, Mint);
		ML(TEXT("ASHFIELD PARK   •   15-A-SIDE HURLING"), Gold, X + 26 * MS, Y + 18 * MS, 11, true);
		if (MatchState->IsSetup())
		{
			ML(TEXT("MATCH SETUP"), White, X + 26 * MS, Y + 42 * MS, 22, true);
			const TCHAR* Rows[] = {TEXT("Your club"), TEXT("Opposition"), TEXT("Half length"), TEXT("Difficulty"), TEXT("Mode")};
			const FString Values[] = {Options.Club(true).Name, Options.Club(false).Name,
				FString::Printf(TEXT("%d min"), HalfLengths[Options.HalfLength] / 60),
				DifficultyNames[static_cast<int32>(Options.Difficulty)], ModeValue};
			static_assert(UE_ARRAY_COUNT(Rows) == static_cast<int32>(ESetupRow::Count));
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Rows); ++Index)
			{
				const bool bSelected = Index == static_cast<int32>(PracticeController->GetSetupRow());
				const float RowY = Y + (94 + 40 * Index) * MS;
				if (bSelected)
				{
					Box(X + 18 * MS, RowY - 5 * MS, ModalW - 36 * MS, 34 * MS, FLinearColor(0.11f, 0.24f, 0.28f, 0.88f));
				}
				ML(Rows[Index], bSelected ? White : Quiet, X + 30 * MS, RowY + 2 * MS, 13, bSelected);
				ML(Values[Index], White, X + 306 * MS, RowY + 2 * MS, 13, true);
				if (Index < 2)
				{
					const FClub& Club = Options.Club(Index == 0);
					Box(X + 264 * MS, RowY + 3 * MS, 24 * MS, 18 * MS, FLinearColor::FromSRGBColor(Club.Jersey));
					Box(X + 264 * MS, RowY + 17 * MS, 24 * MS, 4 * MS, FLinearColor::FromSRGBColor(Club.Trim));
				}
			}
			ML(TEXT("D-pad Up/Down  Select     Left/Right  Change"), Quiet, X + 26 * MS, Y + 304 * MS, 11);
			ML(TEXT("A  Start match     Menu  Training drills"), Mint, X + 26 * MS, Y + 330 * MS, 12, true);
		}
		else
		{
			const TCHAR* Headline = bFullTime ? *MatchState->GetMatchMessage() : TEXT("MATCH PAUSED");
			ML(Headline, White, X + 26 * MS, Y + 42 * MS, 20, true);
			for (bool bHome : {true, false})
			{
				const FClub& Club = Options.Club(bHome);
				const FScore& Score = MatchState->GetScore(bHome);
				const float RowY = Y + (bHome ? 104 : 174) * MS;
				Box(X + 26 * MS, RowY, 10 * MS, 46 * MS, FLinearColor::FromSRGBColor(Club.Jersey));
				ML(FString::Printf(TEXT("%s   %d-%02d"), Club.Name, Score.Goals, Score.Points),
					White, X + 48 * MS, RowY, 20, true);
				ML(FString::Printf(TEXT("%d total points  •  %d shots"), Score.Total(), Score.Attempts),
					Quiet, X + 48 * MS, RowY + 28 * MS, 11);
			}
			if (Controller->IsPaused() && !bFullTime)
			{
				const float CamRowY = Y + 236.f * MS;
				Box(X + 18 * MS, CamRowY - 5 * MS, ModalW - 36 * MS, 34 * MS, FLinearColor(0.11f, 0.24f, 0.28f, 0.88f));
				ML(TEXT("Camera"), White, X + 30 * MS, CamRowY + 2 * MS, 13, true);
				ML(FString::Printf(TEXT("<  %s  >"), PracticeController->GetCameraViewName()),
					Gold, X + 206 * MS, CamRowY + 2 * MS, 13, true);
				ML(TEXT("D-pad L/R"), Quiet, X + 458 * MS, CamRowY + 4 * MS, 11, true);

				const float ZoomRowY = Y + 276.f * MS;
				Box(X + 18 * MS, ZoomRowY - 5 * MS, ModalW - 36 * MS, 34 * MS, FLinearColor(0.11f, 0.24f, 0.28f, 0.88f));
				ML(TEXT("Closeness"), White, X + 30 * MS, ZoomRowY + 2 * MS, 13, true);
				ML(FString::Printf(TEXT("<  %s  >"), *PracticeController->GetCameraClosenessName()),
					Gold, X + 206 * MS, ZoomRowY + 2 * MS, 13, true);
				// One pip per preset of the selected camera, closest on the left.
				const int32 ZoomIdx = PracticeController->GetCameraCloseness();
				const int32 ZoomSteps = PracticeController->GetCameraClosenessCount();
				for (int32 Pip = 0; Pip < ZoomSteps; ++Pip)
				{
					const float PipX = X + (358.f + 16.f * Pip) * MS;
					const FLinearColor PipCol = (Pip == ZoomIdx) ? Gold
						: (Pip < ZoomIdx ? Mint : FLinearColor(1.f, 1.f, 1.f, 0.20f));
					Box(PipX, ZoomRowY + 7 * MS, 11 * MS, 10 * MS, PipCol);
				}
				ML(TEXT("D-pad U/D"), Quiet, X + 458 * MS, ZoomRowY + 4 * MS, 11, true);

				const float AssistRowY = Y + 316.f * MS;
				Box(X + 18 * MS, AssistRowY - 5 * MS, ModalW - 36 * MS, 34 * MS, FLinearColor(0.11f, 0.24f, 0.28f, 0.88f));
				ML(TEXT("Through-ball Assist"), White, X + 30 * MS, AssistRowY + 2 * MS, 13, true);
				ML(FString::Printf(TEXT("<  %s  >"), PracticeController->GetPassAssistName()),
					Gold, X + 206 * MS, AssistRowY + 2 * MS, 13, true);
				ML(TEXT("Y"), Quiet, X + 458 * MS, AssistRowY + 4 * MS, 11, true);

				const float IconRowY = Y + 356.f * MS;
				Box(X + 18 * MS, IconRowY - 5 * MS, ModalW - 36 * MS, 34 * MS, FLinearColor(0.11f, 0.24f, 0.28f, 0.88f));
				ML(TEXT("Tackle Icon"), White, X + 30 * MS, IconRowY + 2 * MS, 13, true);
				ML(FString::Printf(TEXT("<  %s  >"), PracticeController->IsTackleIconEnabled() ? TEXT("On") : TEXT("Off")),
					Gold, X + 206 * MS, IconRowY + 2 * MS, 13, true);
				ML(TEXT("X"), Quiet, X + 458 * MS, IconRowY + 4 * MS, 11, true);

				const float ModeRowY = Y + 396.f * MS;
				Box(X + 18 * MS, ModeRowY - 5 * MS, ModalW - 36 * MS, 34 * MS, FLinearColor(0.11f, 0.24f, 0.28f, 0.88f));
				ML(TEXT("Mode"), White, X + 30 * MS, ModeRowY + 2 * MS, 13, true);
				ML(ModeValue, Gold, X + 206 * MS, ModeRowY + 2 * MS, 13, true);
				ML(TEXT("B Setup"), Quiet, X + 458 * MS, ModeRowY + 4 * MS, 11, true);
			}
			if (bProSummary)
			{
				// Be a Pro at full time: the match rating and the involvement behind it, inside the card sized for them.
				const FBox2D& RateBox = RatingLayout.RatingCardRect;
				Box(RateBox.Min.X, RateBox.Min.Y, RateBox.GetSize().X, RateBox.GetSize().Y, FLinearColor(0.11f, 0.24f, 0.28f, 0.88f));
				int32 LastSource = INDEX_NONE;
				for (int32 Index = 0; Index < RatingLayout.RatingLineRects.Num(); ++Index)
				{
					const int32 Source = RatingLayout.RatingLineSource[Index];
					if (Source == LastSource)
					{
						continue;
					}
					LastSource = Source;
					const FBox2D& Rect = RatingLayout.RatingLineRects[Index];
					if (Source == 0)
					{
						const float LineScale = RatingLayout.RatingLineScale[Index];
						DrawScaled(RatingTitle, Gold, static_cast<float>(Rect.Min.X), static_cast<float>(Rect.Min.Y), 18, true, LineScale);
						DrawScaled(RatingTag, Quiet, static_cast<float>(Rect.Min.X + (RatingTitleSize.X + RatingTagGap) * LineScale),
							static_cast<float>(Rect.Max.Y - RatingTagSize.Y * LineScale) - 2.f * MS, 11, true, LineScale);
					}
					else if (RatingLines.IsValidIndex(Source - 1))
					{
						const int32 Style = RatingLineStyle[Source - 1];
						DrawScaled(RatingLines[Source - 1], RatingInk[Style], static_cast<float>(Rect.Min.X), static_cast<float>(Rect.Min.Y),
							RatingPt[Style], false, RatingLayout.RatingLineScale[Index]);
					}
				}
			}
			ML(bFullTime ? TEXT("A  Rematch     B  Team setup") : TEXT("A / Menu  Resume     View  Restart     B  Team setup"),
				Mint, X + 26 * MS, bProSummary ? Y + RatingLayout.FooterOffset : Y + (bFullTime ? 272.f : 446.f) * MS, 12, true);
		}
		if (bShowControls)
		{
			const float GuideY = Y + (MatchState->IsSetup() ? 408.f : 488.f) * MS;
			Box(X + 22 * MS, GuideY - 6 * MS, ModalW - 44 * MS, 1.5f * MS, FLinearColor(1.f, 1.f, 1.f, 0.14f));
			ML(TEXT("CONTROLLER"), Gold, X + 26 * MS, GuideY + 4 * MS, 10, true);
			int32 LastSource = INDEX_NONE;
			for (int32 Index = 0; Index < Guide.GuideLineRects.Num(); ++Index)
			{
				const int32 Source = Guide.GuideLineSource[Index];
				if (Source != LastSource && GuideLines.IsValidIndex(Source))
				{
					LastSource = Source;
					DrawScaled(GuideLines[Source], GuideLineOrigin[Source] == 0 ? White : Quiet,
						static_cast<float>(Guide.GuideLineRects[Index].Min.X), static_cast<float>(Guide.GuideLineRects[Index].Min.Y), GuidePt, false,
						Guide.GuideLineScale[Index]);
				}
			}
		}
		return;
	}

	// ---- Ball flight trail ----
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
						FLinearColor(1.f, .92f, .72f, .62f * Fade * Fade));
					Stroke.BlendMode = SE_BLEND_Translucent;
					Stroke.Rotation = FRotator(0, FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X)), 0);
					Stroke.PivotPoint = FVector2D(0, .5);
					Canvas->DrawItem(Stroke);
				}
			}
		}
	}

	// The drill roster reads below go to the mode.
	const bool bContest = Mode && MatchState && MatchState->IsContactDrill();
	const bool bFirstTouch = MatchState && MatchState->IsFirstTouchDrill();

	// ---- Top-Left: Broadcast TV Scorebug (Match) or Compact Drill Header ----
	const FVector Wind = HurlingPractice::WindAt(GetWorld()->GetTimeSeconds());
	const double Attack = Player->AttackEnd();
	const auto DrawWindArrow = [&](float CX, float CY)
	{
		const FVector2D WindOnScreen = WorldDirectionOnScreen(FVector(Wind.X, Wind.Y, 0.0), ViewYawDeg);
		const FVector2D Arrow = WindOnScreen.GetSafeNormal() * (7.5f * S);
		const FVector2D Wing(-Arrow.Y * .48f, Arrow.X * .48f);
		const FVector2D Tip = FVector2D(CX, CY) + Arrow;
		const FVector2D Tail = Tip - Arrow * .62f;
		DrawLine(CX - Arrow.X, CY - Arrow.Y, Tip.X, Tip.Y, Gold, 2.f * S);
		DrawLine(Tail.X + Wing.X, Tail.Y + Wing.Y, Tip.X, Tip.Y, Gold, 2.f * S);
		DrawLine(Tail.X - Wing.X, Tail.Y - Wing.Y, Tip.X, Tip.Y, Gold, 2.f * S);
	};

	if (bMatch)
	{
		const auto& Options = MatchState->GetMatchOptions();
		const auto& HomeClub = Options.Club(true);
		const auto& AwayClub = Options.Club(false);
		const auto& HomeScore = MatchState->GetScore(true);
		const auto& AwayScore = MatchState->GetScore(false);
		const float HalfLengthSec = FMath::Max(1.f, MatchState->GetMatchHalfLength());
		const float ElapsedSec = FMath::Max(0.f, HalfLengthSec - MatchState->GetMatchTimeLeft());
		const int32 HalfWholeSec = FMath::Max(1, FMath::RoundToInt(HalfLengthSec));
		FString ClockText;
		if (ElapsedSec > HalfLengthSec + 1e-3f)
		{
			const int32 AddedMinutes = FMath::Max(1, FMath::CeilToInt((ElapsedSec - HalfLengthSec) / 60.f));
			ClockText = FString::Printf(TEXT("H%d   %02d:%02d +%d"),
				MatchState->GetMatchHalf(), HalfWholeSec / 60, HalfWholeSec % 60, AddedMinutes);
		}
		else
		{
			const int32 ElapsedWholeSec = FMath::Clamp(FMath::FloorToInt(ElapsedSec + 1e-3f), 0, HalfWholeSec);
			ClockText = FString::Printf(TEXT("H%d   %02d:%02d"),
				MatchState->GetMatchHalf(), ElapsedWholeSec / 60, ElapsedWholeSec % 60);
		}

		const float BugW = 206.f * S;
		const float RowH = 29.f * S;
		const float BadgeW = 68.f * S;
		const float ClockH = 25.f * S;
		const float BugH = RowH * 2.f + ClockH;

		// Drop shadow
		Box(Margin + 3 * S, Margin + 3 * S, BugW, BugH, ShadowCol);

		// Row 1: Home team
		Box(Margin, Margin, BadgeW, RowH, FLinearColor::FromSRGBColor(HomeClub.Jersey));
		Box(Margin, Margin, 4 * S, RowH, FLinearColor::FromSRGBColor(HomeClub.Trim));
		DrawLabel(HomeClub.Code, ContrastInk(HomeClub.Jersey), Margin + BadgeW * 0.52f, Margin + 5 * S, 13, true, true, false);
		Box(Margin + BadgeW, Margin, BugW - BadgeW, RowH, ScoreBg);
		DrawLabel(FString::Printf(TEXT("%d-%02d"), HomeScore.Goals, HomeScore.Points),
			White, Margin + BadgeW + (BugW - BadgeW) * 0.5f, Margin + 4 * S, 15, true, true);

		// Row 2: Away team
		const float Row2Y = Margin + RowH;
		Box(Margin, Row2Y, BadgeW, RowH, FLinearColor::FromSRGBColor(AwayClub.Jersey));
		Box(Margin, Row2Y, 4 * S, RowH, FLinearColor::FromSRGBColor(AwayClub.Trim));
		DrawLabel(AwayClub.Code, ContrastInk(AwayClub.Jersey), Margin + BadgeW * 0.52f, Row2Y + 5 * S, 13, true, true, false);
		Box(Margin + BadgeW, Row2Y, BugW - BadgeW, RowH, ScoreBg);
		DrawLabel(FString::Printf(TEXT("%d-%02d"), AwayScore.Goals, AwayScore.Points),
			White, Margin + BadgeW + (BugW - BadgeW) * 0.5f, Row2Y + 4 * S, 15, true, true);
		Box(Margin, Row2Y, BugW, 1.f * S, FLinearColor(0.f, 0.f, 0.f, 0.35f));

		// Row 3: Crisp TV white GAA count-up clock strip
		const float ClockY = Row2Y + RowH;
		Box(Margin, ClockY, BugW, ClockH, ClockBg);
		DrawLabel(ClockText, DarkText, Margin + BugW * 0.5f, ClockY + 4 * S, 12, true, true, false);

		// Compact wind/speed telemetry pill hidden during normal broadcast play unless hurl.Debug.HUD != 0
		if (CVarHurlDebugHUD.GetValueOnGameThread() != 0)
		{
			const float WindY = ClockY + ClockH + 6 * S;
			Box(Margin, WindY, 114 * S, 22 * S, FLinearColor(0.03f, 0.045f, 0.055f, 0.68f));
			DrawLabel(FString::Printf(TEXT("%.1f m/s"), Wind.Size2D() / 100.0), Quiet, Margin + 10 * S, WindY + 3 * S, 10, true);
			DrawWindArrow(Margin + 94 * S, WindY + 11 * S);
		}

		// Top-Right minimal camera & zoom badge (controller-only), sized and stacked from its measured text (V1).
		if (PracticeController)
		{
			const FTopBar Bar = MakeTopBar();
			const auto Pill = [&](const FBox2D& Rect, const FBox2D& TextRect, const FString& Text, const FLinearColor& Ink, float Alpha, float TextScale)
			{
				Box(static_cast<float>(Rect.Min.X), static_cast<float>(Rect.Min.Y), static_cast<float>(Rect.GetSize().X),
					static_cast<float>(Rect.GetSize().Y), FLinearColor(0.03f, 0.045f, 0.055f, Alpha));
				DrawLabel(Text, Ink, static_cast<float>(TextRect.Min.X), static_cast<float>(TextRect.Min.Y), 9, true, false, true, TextScale);
			};
			Pill(Bar.Layout.CameraBadgeRect, Bar.Layout.CameraBadgeTextRect, Bar.CameraText, Quiet, 0.68f, Bar.Layout.CameraBadgeTextScale);
			if (MatchState->IsBeAPro())
			{
				// Be a Pro: the live match rating under the camera badge.
				Pill(Bar.Layout.BeAProPillRect, Bar.Layout.BeAProPillTextRect, Bar.ProText, Gold, 0.78f, Bar.Layout.BeAProPillTextScale);
				const FBox2D& ProRect = Bar.Layout.BeAProPillRect;
				Box(static_cast<float>(ProRect.Min.X), static_cast<float>(ProRect.Min.Y), 4 * S, static_cast<float>(ProRect.GetSize().Y), Gold);
			}
		}
	}
	else
	{
		const float HeadW = (bFirstTouch ? 236.f : 310.f) * S;
		const float HeadH = (bFirstTouch ? 86.f : 114.f) * S;
		Card(Margin, Margin, HeadW, HeadH, Mint);
		DrawLabel(bFirstTouch ? TEXT("ASHFIELD  •  THE 45")
			: bContest ? TEXT("ASHFIELD  •  CONTACT DRILL") : TEXT("ASHFIELD  •  SHOT LAB"),
			Gold, Margin + 14 * S, Margin + 8 * S, 10, true);
		if (bFirstTouch && Ball)
		{
			const auto Result = Ball->GetLastShot().Result;
			DrawLabel(FString::Printf(TEXT("%02d s"), FMath::CeilToInt(MatchState->GetRepTimeLeft())), White, Margin + 14 * S, Margin + 30 * S, 17, true);
			DrawLabel(Result == HurlingPractice::EResult::Goal ? TEXT("1-00") : Result == HurlingPractice::EResult::Point ? TEXT("0-01") : TEXT("0-00"),
				Mint, Margin + 110 * S, Margin + 30 * S, 17, true);
		}
		else
		{
			DrawLabel(bContest ? TEXT("2-ON-3 + KEEPER") : TEXT("PASS & FINISH"), White, Margin + 14 * S, Margin + 28 * S, 15, true);
			if (bContest)
			{
				const auto& Stats = MatchState->GetContest();
				DrawLabel(FString::Printf(TEXT("LINKS %d   TACKLES %d   BLOCKS %d"), Stats.Links, Stats.Tackles, Stats.Blocks),
					Quiet, Margin + 14 * S, Margin + 60 * S, 10);
			}
			else if (Ball)
			{
				const auto& Pass = Ball->GetLastPass();
				FString PassStatus = Pass.Attempts > 0
					? FString::Printf(TEXT("Passes on target: %d / %d"), Pass.OnTarget, Pass.Attempts)
					: TEXT("Land a pass in either blue gate.");
				DrawLabel(PassStatus, Quiet, Margin + 14 * S, Margin + 60 * S, 10);
			}
		}
		if (CVarHurlDebugHUD.GetValueOnGameThread() != 0)
		{
			const float WindY = Margin + (bFirstTouch ? 62.f : 86.f) * S;
			DrawLabel(FString::Printf(TEXT("WIND  %.1f m/s"), Wind.Size2D() / 100.0), Quiet, Margin + 14 * S, WindY, 10, true);
			DrawWindArrow(Margin + 136 * S, WindY + 8 * S);
		}
	}

	if (!Ball)
	{
		DrawLabel(TEXT("Ball unavailable. Restart session."), Gold, Margin, Height - 60 * S, 12, true);
		return;
	}

	const ESliotarState State = Ball->GetState();
	const auto& Shot = Ball->GetLastShot();

	// ---- Practice Shot Lab panel (top-right, practice drills only) ----
	if (!bFirstTouch && !bMatch)
	{
		const bool bNetHit = Shot.Net != HurlingPractice::EShotNet::None;
		const float ShotW = 248.f * S;
		const float ShotH = (bNetHit ? 132.f : 112.f) * S;
		const float ShotX = Width - Margin - ShotW;
		Card(ShotX, Margin, ShotW, ShotH, Gold, true);
		if (Shot.Number == 0)
		{
			DrawLabel(TEXT("SHOT LAB"), Gold, ShotX + 14 * S, Margin + 10 * S, 10, true);
			DrawLabel(AimPrompt(Attack, ViewYawDeg), White, ShotX + 14 * S, Margin + 34 * S, 15, true);
			DrawLabel(TEXT("B Point   •   LB+B Goal"), Quiet, ShotX + 14 * S, Margin + 74 * S, 10);
		}
		else
		{
			DrawLabel(FString::Printf(TEXT("SHOT %02d  •  %s  •  %d%%"), Shot.Number,
				Shot.bGoalAttempt ? TEXT("GOAL") : TEXT("POINT"), FMath::RoundToInt(Shot.Power * 100)),
				Gold, ShotX + 14 * S, Margin + 10 * S, 10, true);
			DrawLabel(ShotResult(Shot.Result), White, ShotX + 14 * S, Margin + 32 * S, 16, true);
			DrawLabel(FString::Printf(TEXT("%.1f m/s launch"), Shot.SpeedMetresPerSecond), Quiet, ShotX + 14 * S, Margin + 66 * S, 10);
			const FString Range = Shot.bLanded
				? FString::Printf(TEXT("%.1f m bounce  •  %.1f m best"), Shot.RangeMetres, Ball->GetBestRange())
				: FString::Printf(TEXT("Best bounce: %.1f m"), Ball->GetBestRange());
			DrawLabel(Range, Quiet, ShotX + 14 * S, Margin + 86 * S, 10);
			if (bNetHit)
			{
				DrawLabel(Shot.Net == HurlingPractice::EShotNet::Goal ? TEXT("Caught by goal net") : TEXT("Caught by ball-stop net"),
					Mint, ShotX + 14 * S, Margin + 106 * S, 10);
			}
		}
	}

	// ---- Bottom-Center Subtle Translucent Broadcast Pitch Radar ----
	// PT P8b: the radar turns with the camera (RadarUV): portrait, attacking up the screen, behind cameras that look down
	// the pitch (Pro, End-to-End); landscape for the side-on ones. An off-screen sliotar gets a larger marker.
	if (bFirstTouch || bMatch)
	{
		using namespace HurlingPractice;
		bool bPortrait = false;
		RadarUV(FVector::ZeroVector, ViewYawDeg, bPortrait);
		const float RadarLong = 204.f * S;
		const float RadarShort = 118.f * S;
		const float RadarW = bPortrait ? RadarShort : RadarLong;
		const float RadarH = bPortrait ? RadarLong : RadarShort;
		const float RadarX = (Width - RadarW) * 0.5f;
		const float RadarY = Height - Margin - RadarH;
		const FLinearColor LineCol(0.86f, 0.94f, 0.88f, 0.44f);
		Box(RadarX, RadarY, RadarW, RadarH, FLinearColor(0.02f, 0.06f, 0.035f, 0.42f));
		const auto ToRadar = [&](const FVector& World, double MinFrac, double MaxFrac)
		{
			bool bUnused = false;
			const FVector2D UV = RadarUV(World, ViewYawDeg, bUnused);
			return FVector2D(RadarX + RadarW * FMath::Clamp(UV.X, MinFrac, MaxFrac), RadarY + RadarH * FMath::Clamp(UV.Y, MinFrac, MaxFrac));
		};
		const auto FieldLine = [&](double X0, double Y0, double X1, double Y1)
		{
			const FVector2D A = ToRadar(FVector(X0, Y0, 0.0), 0.0, 1.0);
			const FVector2D B = ToRadar(FVector(X1, Y1, 0.0), 0.0, 1.0);
			DrawLine(A.X, A.Y, B.X, B.Y, LineCol, 1.f);
		};
		FieldLine(-GoalLine, -Touchline, GoalLine, -Touchline);
		FieldLine(GoalLine, -Touchline, GoalLine, Touchline);
		FieldLine(GoalLine, Touchline, -GoalLine, Touchline);
		FieldLine(-GoalLine, Touchline, -GoalLine, -Touchline);
		FieldLine(0.0, -Touchline, 0.0, Touchline);
		for (const double End : {-1.0, 1.0})
		{
			const double Line20 = End * (GoalLine - 2000.0);
			const double Line45 = End * (GoalLine - 4500.0);
			FieldLine(Line20, -Touchline, Line20, Touchline);
			FieldLine(Line45, -Touchline, Line45, Touchline);
			// The small box: 9 % of the radar's length deep, the middle 22 % of its width.
			const double BoxX = End * GoalLine * (1.0 - 2.0 * 0.09);
			const double BoxY = Touchline * 0.22;
			FieldLine(End * GoalLine, -BoxY, BoxX, -BoxY);
			FieldLine(BoxX, -BoxY, BoxX, BoxY);
			FieldLine(BoxX, BoxY, End * GoalLine, BoxY);
		}
		const auto Dot = [&](const FVector& Pos, const FLinearColor& Col, float Sz)
		{
			const FVector2D At = ToRadar(Pos, 0.02, 0.98);
			Box(At.X - Sz * S * 0.5f, At.Y - Sz * S * 0.5f, Sz * S, Sz * S, Col);
		};
		if (bMatch)
		{
			const FLinearColor HomeDot = FLinearColor::FromSRGBColor(MatchState->GetMatchOptions().Club(true).Jersey);
			const FLinearColor AwayDot = FLinearColor::FromSRGBColor(MatchState->GetMatchOptions().Club(false).Jersey);
			for (bool bHome : {true, false})
			{
				for (const AHurlingPlayer* Hurler : MatchState->GetTeam(bHome))
				{
					if (IsValid(Hurler) && Hurler != Player)
					{
						Dot(Hurler->GetActorLocation(), bHome ? HomeDot : AwayDot, 4.2f);
					}
				}
			}
		}
		else
		{
			if (const auto* Runner = Mode->GetTeammate(*Player)) { Dot(Runner->GetActorLocation(), Mint, 4.5f); }
			for (const AHurlingPlayer* Defender : Mode->GetDefenders()) { Dot(Defender->GetActorLocation(), Rival, 4.5f); }
			if (const auto* Keeper = Mode->GetKeeper()) { Dot(Keeper->GetActorLocation(), Rival, 4.5f); }
		}
		Dot(Player->GetActorLocation(), Gold, 7.5f);
		Dot(Player->GetActorLocation(), White, 4.5f);
		const auto* RadarCam = Cast<AHurlPlayerCameraManager>(Controller->PlayerCameraManager);
		if (RadarCam && RadarCam->IsBallOffScreen())
		{
			Dot(Ball->GetActorLocation(), Gold, 7.f);
		}
		Dot(Ball->GetActorLocation(), White, 3.2f);
	}

	// ---- Bottom-Left: Broadcast Active Player Card (with Helmet Badge & 7 Carry-Step Pips!) ----
	const AHurlingPlayer* Carrier = Ball->GetCarrier();
	const bool bEnemyHasBall = Carrier && !Carrier->IsHome();
	const bool bCharging = Player->IsChargingShot();
	const auto SetPiece = bMatch ? MatchState->GetReadySetPiece() : HurlingMatch::ERestart::None;
	{
		const float CardW = 306.f * S;
		const float CardH = 60.f * S;
		const float CardX = Margin;
		const float CardY = Height - Margin - CardH;
		const HurlingMatch::FClub* HomeClub = bMatch ? &MatchState->GetMatchOptions().Club(true) : nullptr;
		const FColor Jersey = HomeClub ? HomeClub->Jersey : FColor(33, 99, 123);
		const FColor Trim = HomeClub ? HomeClub->Trim : FColor(242, 170, 39);
		const FLinearColor Accent = bCharging ? Gold : State == ESliotarState::Solo && Player->HasSliotar() ? Mint : FLinearColor::FromSRGBColor(Trim);

		Card(CardX, CardY, CardW, CardH, Accent);
		DrawPortrait(CardX + 8 * S, CardY + 8 * S, 44 * S, true, Player, Jersey, Trim);

		const int32 Number = Player->GetShirtNumber();
		const FString Name = bMatch ? HurlingMatch::PlayerName(Player->GetMatchClub(), Number).ToUpper()
			: Number == 13 ? TEXT("RUNNER") : TEXT("CAPTAIN");
		DrawLabel(FString::Printf(TEXT("%02d  %s"), Number, *Name), White, CardX + 62 * S, CardY + 6 * S, 13, true);

		const float MeterX = CardX + 62 * S;
		const float MeterY = CardY + 29 * S;
		const float MeterW = CardW - 76 * S;

		if (bCharging)
		{
			const bool bGoal = Player->IsGoalModifierHeld() || SetPiece == HurlingMatch::ERestart::Penalty;
			const HurlingPractice::EStrikeStance Stance = Player->GetCurrentStrikeStance();
			const TCHAR* StanceTag = Stance == HurlingPractice::EStrikeStance::Planted ? TEXT("PLANTED LONG")
				: Stance == HurlingPractice::EStrikeStance::SoloRun ? TEXT("SOLO / SPRINT") : TEXT("ON THE RUN");
			const float Loft = Player->GetStrikeLoftInput();
			const float LoftDeadZone = UHurlStrikeTuning::GetDefault().StickLoftDeadZone;
			const TCHAR* LoftTag = Loft > LoftDeadZone ? (bGoal ? TEXT("RS HIGH") : TEXT("RS LOFT"))
				: Loft < -LoftDeadZone ? (bGoal ? TEXT("RS LOW") : TEXT("RS DRIVE")) : TEXT("RS HEIGHT");
			DrawLabel(FString::Printf(TEXT("%s  •  %s  •  %s"), bGoal ? TEXT("GOAL SHOT") : TEXT("POINT SHOT"), StanceTag, LoftTag),
				bGoal ? Rival : Gold, MeterX, MeterY, 8, true);
			// The last stretch of the meter is the overcharge zone: more power, but every error sigma rises.
			const float Power = Player->GetShotPower();
			const float OverStart = UHurlStrikeTuning::GetDefault().OverchargeStart;
			const FLinearColor Overcharge(1.f, .30f, .10f, 1.f);
			Box(MeterX, MeterY + 15 * S, MeterW, 7 * S, FLinearColor(0.12f, 0.16f, 0.18f, 0.95f));
			Box(MeterX + MeterW * OverStart, MeterY + 15 * S, MeterW * (1.f - OverStart), 7 * S, FLinearColor(0.42f, 0.08f, 0.06f, 0.95f));
			Box(MeterX, MeterY + 15 * S, MeterW * FMath::Min(Power, OverStart), 7 * S, bGoal ? Rival : Gold);
			if (Power > OverStart)
			{
				Box(MeterX + MeterW * OverStart, MeterY + 15 * S, MeterW * (Power - OverStart), 7 * S, Overcharge);
			}
			Box(MeterX + MeterW * OverStart - 1.f * S, MeterY + 13 * S, 2.f * S, 11 * S, White);
		}
		else if (Player->IsChargingThroughBall())
		{
			// Assisted solves the power for the runner; Semi and Manual take it from the hold.
			const EHurlPassAssist Assist = PracticeController ? PracticeController->GetPassAssist() : EHurlPassAssist::Assisted;
			const bool bAuto = Assist == EHurlPassAssist::Assisted;
			DrawLabel(FString::Printf(TEXT("THROUGH BALL  •  %s  •  %s"), PracticeController ? *FString(PracticeController->GetPassAssistName()).ToUpper() : TEXT("ASSISTED"),
				bAuto ? TEXT("RELEASE Y") : TEXT("HOLD Y FOR POWER")), Mint, MeterX, MeterY, 8, true);
			Box(MeterX, MeterY + 15 * S, MeterW, 7 * S, FLinearColor(0.12f, 0.16f, 0.18f, 0.95f));
			Box(MeterX, MeterY + 15 * S, MeterW * (bAuto ? 1.f : Player->GetThroughBallPower()), 7 * S, bAuto ? FLinearColor(Mint.R, Mint.G, Mint.B, .45f) : Mint);
		}
		else if (!Player->HasSliotar() && Player->IsHighBallOverhead())
		{
			DrawLabel(TEXT("X  JUMP CATCH"), Gold, MeterX, MeterY + 4 * S, 10, true);
		}
		else if (Player->HasSliotar() && State == ESliotarState::Solo)
		{
			const bool bNoReturns = bMatch && MatchState->GetHandReturnsLeft(*Player) == 0;
			DrawLabel(bNoReturns ? TEXT("NO RETURNS  •  B STRIKES OFF HURLEY") : TEXT("SOLO ON BAS  •  RELEASE RB"),
				bNoReturns ? Gold : Mint, MeterX, MeterY, 9, true);
			Box(MeterX, MeterY + 16 * S, MeterW, 5 * S, bNoReturns ? Gold : Mint);
		}
		else if (bMatch && Player->HasSliotar() && State == ESliotarState::Carried && SetPiece == HurlingMatch::ERestart::None)
		{
			// 7 discrete step pips matching the 7-step in-hand carry allowance
			const float Carry = MatchState->GetCarryFraction();
			const int32 UsedPips = FMath::Clamp(FMath::CeilToInt(Carry * 7.f), 0, 7);
			const float Gap = 4.f * S;
			const float PipW = (MeterW - Gap * 6.f) / 7.f;
			DrawLabel(Carry > .68f ? TEXT("HOLD RB TO SOLO  •  PLAY AWAY") : TEXT("CARRY STEPS"),
				Carry > .68f ? Gold : Quiet, MeterX, MeterY, 8, true);
			for (int32 Pip = 0; Pip < 7; ++Pip)
			{
				const bool bLit = Pip < UsedPips;
				const FLinearColor PipCol = !bLit ? FLinearColor(0.18f, 0.24f, 0.26f, 0.78f)
					: Pip >= 6 ? Rival : Pip >= 4 ? Gold : Mint;
				Box(MeterX + Pip * (PipW + Gap), MeterY + 14 * S, PipW, 7 * S, PipCol);
			}
		}
		else if (Player->GetFeintState().IsActive())
		{
			DrawLabel(TEXT("DUMMY FEINT!"), Gold, MeterX, MeterY + 4 * S, 10, true);
		}
		else if (Player->GetJostleState().bEngaged)
		{
			DrawLabel(TEXT("SHOULDER BATTLE"), Gold, MeterX, MeterY, 9, true);
			Box(MeterX, MeterY + 15 * S, MeterW, 6 * S, FLinearColor(0.12f, 0.16f, 0.18f, 0.95f));
			Box(MeterX, MeterY + 15 * S, MeterW * FMath::Clamp(Player->GetJostleState().BalanceStrain, 0.f, 1.f), 6 * S, Rival);
		}
		else if (Player->IsGuarding())
		{
			DrawLabel(Player->HasSliotar() ? (bMatch ? TEXT("SHIELDING  •  A LOB  •  B GOAL") : TEXT("SHIELDING")) : TEXT("GUARDING"),
				Quiet, MeterX, MeterY + 4 * S, 10, true);
		}
		else if (Player->IsJockeying())
		{
			DrawLabel(Player->IsJockeySet() ? TEXT("JOCKEY SET  •  X TACKLE  •  B SHOULDER") : TEXT("JOCKEY"),
				Player->IsJockeySet() ? Gold : Quiet, MeterX, MeterY + 4 * S, 10, true);
		}
		else if (bMatch && MatchState->IsBeAPro() && Carrier && Carrier->IsHome() && Carrier != Player)
		{
			// Be a Pro off the ball with a teammate on it: the call-for-pass prompt (controller only).
			const bool bCalling = HumanProCall.bActive || HumanProCall.bAwaitingAnswer;
			DrawLabel(bCalling ? FString::Printf(TEXT("CALLING  •  #%d ON THE BALL"), Carrier->GetShirtNumber())
				: FString(TEXT("A  CALL FOR PASS")), bCalling ? Gold : Mint, MeterX, MeterY + 4 * S, 10, true);
		}
		else
		{
			const FString ClubText = HomeClub ? FString(HomeClub->Name).ToUpper() : TEXT("ASHFIELD");
			DrawLabel(FString::Printf(TEXT("%s  •  %s"), *ClubText, *FString(Player->GetAthleteProfile().StyleName).ToUpper()),
				Quiet, MeterX, MeterY + 4 * S, 9);
		}

		// Hurley-to-hand returns left in this possession: two after a lift, one after a catch, then none.
		if (bMatch && Player->HasSliotar() && SetPiece == HurlingMatch::ERestart::None
			&& (State == ESliotarState::Carried || State == ESliotarState::Solo))
		{
			const int32 ReturnsLeft = FMath::Max(MatchState->GetHandReturnsLeft(*Player), 0);
			const float TabH = 18.f * S;
			const float TabY = CardY - TabH - 4.f * S;
			const float PipSize = 9.f * S;
			const float PipGap = 4.f * S;
			const float TabW = 120.f * S + ReturnsLeft * (PipSize + PipGap);
			Box(CardX, TabY, TabW, TabH, DarkGlass);
			Box(CardX, TabY, 4.f * S, TabH, ReturnsLeft > 0 ? Mint : Rival);
			DrawLabel(ReturnsLeft > 0 ? TEXT("HAND RETURNS") : TEXT("NO HAND RETURNS"), ReturnsLeft > 0 ? Quiet : Rival,
				CardX + 10.f * S, TabY + 3.f * S, 8, true);
			for (int32 Pip = 0; Pip < ReturnsLeft; ++Pip)
			{
				Box(CardX + 110.f * S + Pip * (PipSize + PipGap), TabY + (TabH - PipSize) * 0.5f, PipSize, PipSize, Mint);
			}
		}
	}

	// ---- Bottom-Right: Contextual Broadcast Card (R3 Switch / Stoppage / Set Piece / Rival Carrier) ----
	{
		const float CardW = 308.f * S;
		const float CardH = 56.f * S;
		const float CardX = Width - Margin - CardW;
		const float CardY = Height - Margin - CardH;

		if (bMatch && PracticeController && PracticeController->IsSelectingSwitchTarget())
		{
			const AHurlingPlayer* Candidate = PracticeController->GetSwitchPreview();
			Card(CardX, CardY, CardW, CardH, Mint, true);
			const FString Label = Candidate
				? FString::Printf(TEXT("SWITCH TO %02d  %s"), Candidate->GetShirtNumber(),
					*HurlingMatch::PlayerName(Candidate->GetMatchClub(), Candidate->GetShirtNumber()).ToUpper())
				: FString(TEXT("CHOOSE TEAMMATE"));
			DrawLabel(Label, Mint, CardX + 14 * S, CardY + 8 * S, 12, true);
			DrawLabel(TEXT("RS Aim  •  Tap LB Switch  •  R3 Cancel"), Quiet, CardX + 14 * S, CardY + 32 * S, 10);
			FVector2D Screen;
			if (Candidate && Project(Candidate->GetActorLocation() + FVector(0, 0, 130), Screen))
			{
				DrawLine(Screen.X - 7 * S, Screen.Y - 4 * S, Screen.X, Screen.Y + 3 * S, Mint, 3 * S);
				DrawLine(Screen.X, Screen.Y + 3 * S, Screen.X + 7 * S, Screen.Y - 4 * S, Mint, 3 * S);
			}
		}
		else if (bMatch && MatchState->IsPlayStopped())
		{
			Card(CardX, CardY, CardW, CardH, Gold, true);
			DrawLabel(FString(*MatchState->GetMatchMessage()).ToUpper(), Gold, CardX + 14 * S, CardY + 8 * S, 11, true);
			const auto Restart = MatchState->GetRestart();
			DrawLabel(Restart == HurlingMatch::ERestart::ThrowIn ? TEXT("Get set for the throw-in") : TEXT("Restarting play..."),
				White, CardX + 14 * S, CardY + 32 * S, 10);
		}
		else if (bMatch && SetPiece != HurlingMatch::ERestart::None)
		{
			Card(CardX, CardY, CardW, CardH, Gold, true);
			DrawLabel(FString(*MatchState->GetMatchMessage()).ToUpper(), Gold, CardX + 14 * S, CardY + 8 * S, 11, true);
			const bool bTeammateTakes = MatchState->IsBeAPro() && Carrier && Carrier->IsHome() && Carrier != Player;
			DrawLabel(bTeammateTakes ? *FString::Printf(TEXT("#%d takes it  •  A Call for a short one"), Carrier->GetShirtNumber())
				: !MatchState->IsSetPieceTaker(*Player) ? TEXT("Defend the restart")
				: SetPiece == HurlingMatch::ERestart::Penalty ? TEXT("LS Aim  •  B Drive low for goal")
				: TEXT("LS Aim  •  A Puck  •  B Point"), White, CardX + 14 * S, CardY + 32 * S, 10);
		}
		else if (bEnemyHasBall && bMatch)
		{
			// Mirror the bottom-left player card cleanly with the rival carrier (matching the target broadcast layout!)
			const auto& AwayClub = MatchState->GetMatchOptions().Club(false);
			const bool bWindup = Mode && Mode->IsClearanceComing();
			Card(CardX, CardY, CardW, CardH, bWindup ? Gold : Rival, true);
			DrawPortrait(CardX + CardW - 56 * S, CardY + 6 * S, 44 * S, false, Carrier, AwayClub.Jersey, AwayClub.Trim);
			const FString RivalName = HurlingMatch::PlayerName(Carrier->GetMatchClub(), Carrier->GetShirtNumber()).ToUpper();
			DrawLabel(FString::Printf(TEXT("%s  %02d"), *RivalName, Carrier->GetShirtNumber()), White, CardX + 14 * S, CardY + 8 * S, 13, true);
			DrawLabel(bWindup ? TEXT("CLEARANCE COMING  •  HOLD LB")
				: State == ESliotarState::Solo ? TEXT("RIVAL SOLO RUN")
				: Carrier->IsKeeper() ? TEXT("KEEPER IN POSSESSION") : TEXT("RIVAL POSSESSION"),
				bWindup ? Gold : Quiet, CardX + 14 * S, CardY + 32 * S, 10, true);
		}
		else if (bMatch && MatchState->IsBeAPro() && Carrier && Carrier->IsHome() && Carrier != Player)
		{
			// Be a Pro: the teammate on the ball, and whether he has heard the call.
			const auto& HomeClub = MatchState->GetMatchOptions().Club(true);
			const auto& Call = HumanProCall;
			const bool bHeard = Call.bAwaitingAnswer && Call.Listener.Get() == Carrier;
			Card(CardX, CardY, CardW, CardH, bHeard ? Gold : Mint, true);
			DrawPortrait(CardX + CardW - 56 * S, CardY + 6 * S, 44 * S, false, Carrier, HomeClub.Jersey, HomeClub.Trim);
			const FString MateName = HurlingMatch::PlayerName(Carrier->GetMatchClub(), Carrier->GetShirtNumber()).ToUpper();
			DrawLabel(FString::Printf(TEXT("%s  %02d"), *MateName, Carrier->GetShirtNumber()), White, CardX + 14 * S, CardY + 8 * S, 13, true);
			DrawLabel(bHeard ? TEXT("HEARD YOU  •  LOOKING FOR YOU") : TEXT("TEAMMATE ON THE BALL  •  A CALL"),
				bHeard ? Gold : Quiet, CardX + 14 * S, CardY + 32 * S, 10, true);
		}
		else if (!bMatch)
		{
			const FString& Cue = Player->GetPracticeCue();
			const TCHAR* Headline = bFirstTouch && MatchState->IsRepFinished() ? MatchState->GetRepResult()
				: bEnemyHasBall ? TEXT("RIVAL POSSESSION")
				: State == ESliotarState::Loose ? TEXT("LOOSE SLIOTAR")
				: State == ESliotarState::Shot ? TEXT("SLIOTAR IN FLIGHT")
				: State == ESliotarState::Pass ? TEXT("PASS IN FLIGHT") : TEXT("IN POSSESSION");
			Card(CardX, CardY, CardW, CardH, bEnemyHasBall ? Rival : Mint, true);
			DrawLabel(Headline, bEnemyHasBall ? Rival : Mint, CardX + 14 * S, CardY + 8 * S, 11, true);
			DrawLabel(Cue.IsEmpty() ? (bFirstTouch && MatchState->IsRepFinished() ? TEXT("Press View for another rep") : TEXT("Menu for match setup")) : *Cue,
				White, CardX + 14 * S, CardY + 32 * S, 10);
		}
	}

	// ---- Broadcast TV Score Stinger & Slow-Motion Replay Overlay ----
	if (bInReplay)
	{
		// The banner sized from its text at the top centre, the skip pill under the top-right stack (V1).
		const FTopBar Bar = MakeTopBar();
		const FBox2D& Pill = Bar.Layout.ReplayBannerRect;
		const float PillX = static_cast<float>(Pill.Min.X);
		const float PillY = static_cast<float>(Pill.Min.Y);
		const float PillW = static_cast<float>(Pill.GetSize().X);
		const float PillH = static_cast<float>(Pill.GetSize().Y);
		Card(PillX, PillY, PillW, PillH, Gold);
		DrawLabel(Bar.BannerText, Gold, static_cast<float>(Bar.Layout.ReplayBannerTextRect.Min.X),
			static_cast<float>(Bar.Layout.ReplayBannerTextRect.Min.Y), 13, true, false, true, Bar.Layout.ReplayBannerTextScale);
		const float BarW = PillW - 16 * S;
		Box(PillX + 8 * S, PillY + PillH - 5 * S, BarW, 3 * S, FLinearColor(1.f, 1.f, 1.f, 0.16f));
		Box(PillX + 8 * S, PillY + PillH - 5 * S, BarW * ReplaySub->GetReplayProgress(), 3 * S, Gold);

		const FBox2D& Skip = Bar.Layout.SkipPillRect;
		Box(static_cast<float>(Skip.Min.X), static_cast<float>(Skip.Min.Y), static_cast<float>(Skip.GetSize().X),
			static_cast<float>(Skip.GetSize().Y), DarkGlass);
		DrawLabel(Bar.SkipText, White, static_cast<float>(Bar.Layout.SkipPillTextRect.Min.X),
			static_cast<float>(Bar.Layout.SkipPillTextRect.Min.Y), 10, true, false, true, Bar.Layout.SkipPillTextScale);
		return;
	}
	if (MatchState && MatchState->GetScoreBannerRemaining() > 0.f && !MatchState->GetScoreBannerText().IsEmpty())
	{
		const float Alpha = FMath::Clamp(MatchState->GetScoreBannerRemaining() / 0.45f, 0.f, 1.f);
		const float BannerW = 420.f * S;
		const float BannerH = 44.f * S;
		const float BannerX = (Width - BannerW) * 0.5f;
		const float BannerY = Height - Margin - 178.f * S;
		const FLinearColor ClubTint = FLinearColor::FromSRGBColor(MatchState->GetScoreBannerColor());
		Box(BannerX + 3 * S, BannerY + 3 * S, BannerW, BannerH, FLinearColor(0.f, 0.f, 0.f, 0.45f * Alpha));
		Box(BannerX, BannerY, BannerW, BannerH, FLinearColor(0.03f, 0.045f, 0.055f, 0.90f * Alpha));
		Box(BannerX, BannerY, 6 * S, BannerH, FLinearColor(ClubTint.R, ClubTint.G, ClubTint.B, Alpha));
		Box(BannerX + BannerW - 6 * S, BannerY, 6 * S, BannerH, FLinearColor(Gold.R, Gold.G, Gold.B, Alpha));
		DrawLabel(MatchState->GetScoreBannerText(), FLinearColor(White.R, White.G, White.B, Alpha),
			BannerX + BannerW * 0.5f, BannerY + 11 * S, 15, true, true);
	}

	// ---- On-pitch markers (controlled hurler, sliotar, pass target, off-screen active player arrow) ----
	const auto DrawEdgeArrow = [&](const FVector2D& RawDir, const FLinearColor& Color, const FString& Label)
	{
		const FVector2D Dir = RawDir.GetSafeNormal();
		if (Dir.IsNearlyZero())
		{
			return;
		}
		const float EdgePad = 48.f * S;
		const float HalfW = FMath::Max(40.f, Width * 0.5f - EdgePad);
		const float HalfH = FMath::Max(40.f, Height * 0.5f - EdgePad);
		const float ScaleX = FMath::Abs(Dir.X) > 1e-4f ? (HalfW / FMath::Abs(static_cast<float>(Dir.X))) : 1e6f;
		const float ScaleY = FMath::Abs(Dir.Y) > 1e-4f ? (HalfH / FMath::Abs(static_cast<float>(Dir.Y))) : 1e6f;
		const float EdgeT = FMath::Min(ScaleX, ScaleY);
		const FVector2D Tip(Width * 0.5f + static_cast<float>(Dir.X) * EdgeT, Height * 0.5f + static_cast<float>(Dir.Y) * EdgeT);
		const FVector2D Perp(-Dir.Y, Dir.X);
		const FVector2D WingA = Tip - Dir * (16.f * S) + Perp * (10.f * S);
		const FVector2D WingB = Tip - Dir * (16.f * S) - Perp * (10.f * S);
		const FVector2D BadgePos = Tip - Dir * ((22.f + 3.6f * static_cast<float>(Label.Len())) * S);

		DrawLine(WingA.X, WingA.Y, Tip.X, Tip.Y, Color, 3.f * S);
		DrawLine(WingB.X, WingB.Y, Tip.X, Tip.Y, Color, 3.f * S);
		DrawLine(WingA.X, WingA.Y, WingB.X, WingB.Y, Color, 2.f * S);
		const float BadgeHalfW = FMath::Max(15.f, 3.6f * static_cast<float>(Label.Len()) + 6.f) * S;
		Box(BadgePos.X - BadgeHalfW, BadgePos.Y - 10.f * S, 2.f * BadgeHalfW, 20.f * S, DarkGlass);
		DrawLabel(Label, Color, BadgePos.X, BadgePos.Y - 8.f * S, 9, true, true);
	};
	FVector2D Screen;
	if (Project(Player->GetActorLocation() + FVector(0, 0, 114), Screen))
	{
		DrawLine(Screen.X - 7 * S, Screen.Y - 5 * S, Screen.X + 7 * S, Screen.Y - 5 * S, Mint, 2 * S);
		DrawLine(Screen.X - 7 * S, Screen.Y - 5 * S, Screen.X, Screen.Y + 2 * S, Mint, 2 * S);
		DrawLine(Screen.X, Screen.Y + 2 * S, Screen.X + 7 * S, Screen.Y - 5 * S, Mint, 2 * S);
	}
	else if (const auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller->PlayerCameraManager);
		CamMgr && CamMgr->IsActivePlayerOffScreen())
	{
		// Phase 1.3: When clamp limits force ball priority and active player is off-screen, render a directional edge arrow.
		DrawEdgeArrow(CamMgr->GetActivePlayerOffScreenDir(), Mint, FString::Printf(TEXT("#%d"), Player->GetShirtNumber()));
	}
	if (const auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller->PlayerCameraManager); CamMgr && CamMgr->IsBallOffScreen())
	{
		// PT P8b Pro camera: the sliotar off screen gets the edge arrow with how far it is from the hurler.
		DrawEdgeArrow(CamMgr->GetBallOffScreenDir(), Gold, BallArrowLabel(CamMgr->GetBallOffScreenDistanceCm()));
	}
	if (const auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller->PlayerCameraManager); CamMgr && CamMgr->GetArrivalRing().bVisible)
	{
		// PT P8b: a pass coming to him from off screen: a ring on the catch point that shrinks as the sliotar arrives.
		const FHurlArrivalRing& Ring = CamMgr->GetArrivalRing();
		const FVector Spot(Ring.CatchPoint.X, Ring.CatchPoint.Y, 4.0);
		constexpr int32 RingSegments = 20;
		FVector2D Prev;
		bool bPrevOk = Project(Spot + FVector(Ring.RadiusCm, 0, 0), Prev);
		for (int32 Segment = 1; Segment <= RingSegments; ++Segment)
		{
			const double Angle = UE_TWO_PI * Segment / RingSegments;
			FVector2D Next;
			const bool bNextOk = Project(Spot + FVector(Ring.RadiusCm * FMath::Cos(Angle), Ring.RadiusCm * FMath::Sin(Angle), 0), Next);
			if (bPrevOk && bNextOk)
			{
				DrawLine(Prev.X, Prev.Y, Next.X, Next.Y, Mint, 2.5f * S);
			}
			Prev = Next;
			bPrevOk = bNextOk;
		}
		if (Project(Spot + FVector(0, 0, 40), Screen))
		{
			DrawLabel(FString::Printf(TEXT("%.1f s"), Ring.TimeLeftSec), Mint, Screen.X, Screen.Y - 14.f * S, 9, true, true);
		}
	}
	if (bMatch && MatchState->IsBeAPro())
	{
		const UHurlBeAProTuning& ProTuning = UHurlBeAProTuning::GetDefault();
		const double NowSec = GetWorld()->GetTimeSeconds();
		// The call for a pass: acknowledged over the pro (calling, heard, on its way).
		const auto& Call = HumanProCall;
		const bool bShowAnswer = Call.bAnswered && NowSec - Call.AnsweredAt < ProTuning.CallAckDisplaySec;
		const bool bShowCall = Call.bActive || Call.bAwaitingAnswer;
		if ((bShowAnswer || bShowCall) && Project(Player->GetActorLocation() + FVector(0, 0, 150), Screen))
		{
			const AHurlingPlayer* Listener = Call.Listener.Get();
			const FString Text = bShowAnswer ? FString(TEXT("ON ITS WAY"))
				: Call.bAwaitingAnswer && Listener ? FString::Printf(TEXT("#%d HEARD YOU"), Listener->GetShirtNumber())
				: FString(TEXT("CALLING"));
			const FLinearColor Ink = bShowAnswer || Call.bAwaitingAnswer ? Mint : Gold;
			const float BadgeW = 112.f * S;
			const float BadgeH = 20.f * S;
			Box(Screen.X - BadgeW * .5f, Screen.Y - BadgeH, BadgeW, BadgeH, DarkGlass);
			Box(Screen.X - BadgeW * .5f, Screen.Y - 2.f * S, BadgeW, 2.f * S, Ink);
			DrawLabel(Text, Ink, Screen.X, Screen.Y - BadgeH + 3.f * S, 9, true, true);
		}

		// The off-ball positioning indicator: a ring on the pitch where the role wants him, or an edge arrow toward it.
		const auto& Indicator = HumanProIndicator;
		if (Indicator.bVisible)
		{
			const FVector Spot(Indicator.Target.X, Indicator.Target.Y, 4.0);
			const double Radius = static_cast<double>(ProTuning.IndicatorRingRadiusCm);
			constexpr int32 RingSegments = 16;
			FVector2D Prev;
			bool bPrevOk = Project(Spot + FVector(Radius, 0, 0), Prev);
			for (int32 Segment = 1; Segment <= RingSegments; ++Segment)
			{
				const double Angle = UE_TWO_PI * Segment / RingSegments;
				FVector2D Next;
				const bool bNextOk = Project(Spot + FVector(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle), 0), Next);
				if (bPrevOk && bNextOk)
				{
					DrawLine(Prev.X, Prev.Y, Next.X, Next.Y, Gold, 2.f * S);
				}
				Prev = Next;
				bPrevOk = bNextOk;
			}
			const FString Label = FString::Printf(TEXT("POSITION  •  %d m"), FMath::RoundToInt32(Indicator.DistanceCm / 100.0));
			if (Project(Spot + FVector(0, 0, 60), Screen))
			{
				DrawLabel(Label, Gold, Screen.X, Screen.Y - 16.f * S, 9, true, true);
			}
			else
			{
				const FMinimalViewInfo& View = Controller->PlayerCameraManager
					? Controller->PlayerCameraManager->GetCameraCacheView() : FMinimalViewInfo();
				const FRotationMatrix ViewAxes(View.Rotation);
				const FVector Delta = Spot - View.Location;
				FVector2D Dir(FVector::DotProduct(Delta, ViewAxes.GetScaledAxis(EAxis::Y)), -FVector::DotProduct(Delta, ViewAxes.GetScaledAxis(EAxis::Z)));
				if (FVector::DotProduct(Delta, ViewAxes.GetScaledAxis(EAxis::X)) < 0.0 && FMath::Abs(Dir.Y) < FMath::Abs(Dir.X) * .2f)
				{
					// Straight behind the camera: point down toward the bottom edge.
					Dir.Y = FMath::Abs(Dir.X) + 1.f;
				}
				if (Dir.Normalize())
				{
					const float EdgePad = 64.f * S;
					const float HalfW = FMath::Max(40.f, Width * 0.5f - EdgePad);
					const float HalfH = FMath::Max(40.f, Height * 0.5f - EdgePad);
					const float ScaleX = FMath::Abs(Dir.X) > 1e-4f ? HalfW / FMath::Abs(static_cast<float>(Dir.X)) : 1e6f;
					const float ScaleY = FMath::Abs(Dir.Y) > 1e-4f ? HalfH / FMath::Abs(static_cast<float>(Dir.Y)) : 1e6f;
					const float EdgeT = FMath::Min(ScaleX, ScaleY);
					const FVector2D Tip(Width * 0.5f + static_cast<float>(Dir.X) * EdgeT, Height * 0.5f + static_cast<float>(Dir.Y) * EdgeT);
					const FVector2D Perp(-Dir.Y, Dir.X);
					const FVector2D WingA = Tip - Dir * (14.f * S) + Perp * (9.f * S);
					const FVector2D WingB = Tip - Dir * (14.f * S) - Perp * (9.f * S);
					DrawLine(WingA.X, WingA.Y, Tip.X, Tip.Y, Gold, 3.f * S);
					DrawLine(WingB.X, WingB.Y, Tip.X, Tip.Y, Gold, 3.f * S);
					const FVector2D LabelAt = Tip - Dir * (40.f * S);
					DrawLabel(Label, Gold, LabelAt.X, LabelAt.Y - 8.f * S, 9, true, true);
				}
			}
		}
	}
	if (State != ESliotarState::Carried && Project(Ball->GetActorLocation() + FVector(0, 0, 24), Screen))
	{
		const bool bPointFlight = State == ESliotarState::Shot && !Shot.bGoalAttempt;
		const float Size = (bPointFlight ? 7.f : 5.f) * S;
		for (float Side : {-1.f, 1.f})
		{
			if (bPointFlight)
			{
				DrawLine(Screen.X + Side * Size, Screen.Y - Size * .8f, Screen.X, Screen.Y, ScoreBg, 4.f * S);
			}
			DrawLine(Screen.X + Side * Size, Screen.Y - Size * .8f, Screen.X, Screen.Y, Gold, 2 * S);
		}
	}

	// Phase 6.2: the tackle X would play, above the rival carrier (controller prompts only), or the no-tackle icon when
	// the sliotar is in his hand. A user setting: X in the pause menu or hurl.Tackle.Icon.
	if ((bMatch || bContest) && PracticeController && PracticeController->IsTackleIconEnabled() && !Player->HasSliotar())
	{
		const AHurlingPlayer* TackleTarget = nullptr;
		bool bInReach = false;
		const EHurlTackleKind Preview = Player->PreviewStickTackle(TackleTarget, bInReach);
		if (TackleTarget && Preview != EHurlTackleKind::None
			&& Project(TackleTarget->GetActorLocation() + FVector(0, 0, UHurlTackleTuning::GetDefault().IconHeightCm), Screen))
		{
			const bool bNoTackle = Preview == EHurlTackleKind::StickAtHand;
			const FLinearColor Ink = bNoTackle ? Rival : bInReach ? Gold : Quiet;
			const float BadgeW = (bNoTackle ? 128.f : 86.f) * S;
			const float BadgeH = 22.f * S;
			Box(Screen.X - BadgeW * .5f, Screen.Y - BadgeH, BadgeW, BadgeH, DarkGlass);
			Box(Screen.X - BadgeW * .5f, Screen.Y - 2.f * S, BadgeW, 2.f * S, Ink);
			if (bNoTackle)
			{
				// A struck-through ring: the stick cannot win a ball held in the hand.
				const float RingX = Screen.X - BadgeW * .5f + 13.f * S;
				const float RingY = Screen.Y - BadgeH * .5f - 1.f * S;
				const float Radius = 7.f * S;
				constexpr int32 Segments = 12;
				for (int32 Segment = 0; Segment < Segments; ++Segment)
				{
					const float A0 = UE_TWO_PI * Segment / Segments;
					const float A1 = UE_TWO_PI * (Segment + 1) / Segments;
					DrawLine(RingX + Radius * FMath::Cos(A0), RingY + Radius * FMath::Sin(A0),
						RingX + Radius * FMath::Cos(A1), RingY + Radius * FMath::Sin(A1), Ink, 1.6f * S);
				}
				DrawLine(RingX - Radius * .7f, RingY + Radius * .7f, RingX + Radius * .7f, RingY - Radius * .7f, Ink, 1.6f * S);
				DrawLabel(TEXT("NO TACKLE  •  B"), Ink, RingX + 12.f * S, Screen.Y - BadgeH + 3.f * S, 9, true);
			}
			else
			{
				DrawLabel(FString::Printf(TEXT("X  %s"), *FString(UHurlTackleTuning::GetKindName(Preview)).ToUpper()),
					Ink, Screen.X, Screen.Y - BadgeH + 3.f * S, 9, true, true);
			}
		}
	}

	if (bMatch)
	{
		// While Y is held the chevron marks the through ball's locked runner (none on Manual).
		const bool bThroughLock = Player->IsChargingThroughBall()
			&& (!PracticeController || PracticeController->GetPassAssist() != EHurlPassAssist::Manual);
		const AHurlingPlayer* Target = !Player->HasSliotar() ? Ball->GetReceiver()
			: !Mode ? nullptr
			: Player->IsChargingThroughBall() ? (bThroughLock ? Mode->FindThroughBallReceiver(*Player, Player->GetDriveDirection()) : nullptr)
			: Mode->FindReceiver(*Player, Player->GetDriveDirection());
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
				const float HalfWidth = bKeeper ? 34.f : 28.f;
				Box(Screen.X - HalfWidth * S, Screen.Y - 12 * S, 2 * HalfWidth * S, 18 * S, DarkGlass);
				DrawLabel(bKeeper ? TEXT("KEEPER") : Other->IsHome() ? bTarget ? TEXT("LINK") : TEXT("ALLY") : TEXT("RIVAL"),
					Accent, Screen.X, Screen.Y - 10 * S, 9, true, true);
			}
		};
		DrawHurlerLabel(Runner);
		for (const AHurlingPlayer* Defender : Mode->GetDefenders()) { DrawHurlerLabel(Defender); }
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
				Box(Screen.X - 12 * S, Screen.Y - 12 * S, 24 * S, 24 * S, bSelected ? Gold : DarkGlass);
				DrawLabel(FString::Printf(TEXT("%c"), TEXT('A') + Gate), bSelected ? DarkText : White,
					Screen.X, Screen.Y - 8 * S, 11, true, true, !bSelected);
			}
		}
	}

	if (const UHurlAnimMetricsSubsystem* Metrics = GetWorld()->GetSubsystem<UHurlAnimMetricsSubsystem>();
		Metrics && Metrics->IsMetricsOverlayEnabled())
	{
		Metrics->DrawOverlay(Canvas, ActiveFont, S);
	}

	// ---- Step 3: Hurling Camera & Ball-Tracking Debug Overlay (hurling.CamDebug 1) ----
	if (UMatchCameraDirector::IsDebugOverlayEnabled())
	{
		if (const UMatchCameraDirector* CamDir = GetWorld()->GetSubsystem<UMatchCameraDirector>())
		{
			const FMatchCameraDirectorOutput& Out = CamDir->GetLastOutput();
			const USliotarStateComponent* SliotarState = CamDir->GetBoundStateComponent();

			auto DrawZoneRect = [&](float MinU, float MinV, float MaxU, float MaxV, const FLinearColor& Col, float Thick, const TCHAR* Tag)
			{
				const float X0 = MinU * Width, Y0 = MinV * Height;
				const float X1 = MaxU * Width, Y1 = MaxV * Height;
				DrawLine(X0, Y0, X1, Y0, Col, Thick);
				DrawLine(X1, Y0, X1, Y1, Col, Thick);
				DrawLine(X1, Y1, X0, Y1, Col, Thick);
				DrawLine(X0, Y1, X0, Y0, Col, Thick);
				DrawLabel(Tag, Col, X0 + 6 * S, Y0 + 4 * S, 9, true);
			};

			// Dead zone (~4% central), Safe Frame (inner 85%) from UHurlCameraTuning
			const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
			const float DzW = Tuning.DeadZoneWidthFrac * 0.5f, DzH = Tuning.DeadZoneHeightFrac * 0.5f;
			const float Sm = (1.f - Tuning.SafeFrameHardInnerFrac) * 0.5f;
			DrawZoneRect(Sm, Sm, 1.f - Sm, 1.f - Sm, FLinearColor(0.95f, 0.28f, 0.25f, 0.72f), 1.8f * S, TEXT("SAFE FRAME (85%)"));
			DrawZoneRect(0.5f - DzW, 0.5f - DzH, 0.5f + DzW, 0.5f + DzH, FLinearColor(0.28f, 0.90f, 0.48f, 0.65f), 1.4f * S, TEXT("DEAD ZONE (4%)"));

			// On-screen crosshairs for smoothed focus (blue) and ball (gold/red if outside safe frame)
			const float Fx = static_cast<float>(CamDir->LastFocusScreenUV.X) * Width;
			const float Fy = static_cast<float>(CamDir->LastFocusScreenUV.Y) * Height;
			Box(Fx - 4 * S, Fy - 4 * S, 8 * S, 8 * S, FLinearColor(0.25f, 0.60f, 1.f, 0.95f));

			// Left Telemetry Panel
			const float PanW = 356.f * S;
			const float PanH = 198.f * S;
			const float PanX = Margin;
			const float PanY = Margin + 104.f * S;
			Box(PanX, PanY, PanW, PanH, FLinearColor(0.02f, 0.03f, 0.04f, 0.84f));
			Box(PanX, PanY, 4 * S, PanH, FLinearColor(0.28f, 0.86f, 0.98f, 0.95f));

			const TCHAR* BallStateStr = SliotarState ? USliotarStateComponent::GetBallStateName(SliotarState->GetBallState()) : TEXT("None");
			const int32 OwnerNum = SliotarState && SliotarState->GetOwnerPlayer() ? SliotarState->GetOwnerPlayer()->GetShirtNumber() : 0;
			const int32 LastTouchNum = SliotarState && SliotarState->GetLastTouchPlayer() ? SliotarState->GetLastTouchPlayer()->GetShirtNumber() : 0;
			const int32 PendingNum = Out.PendingOwner.IsValid() ? Out.PendingOwner->GetShirtNumber() : 0;

			float RowY = PanY + 8 * S;
			const float StepY = 17 * S;
			DrawLabel(TEXT("CAM DEBUG (hurling.CamDebug 1)"), FLinearColor(0.35f, 0.88f, 1.f, 1.f), PanX + 12 * S, RowY, 10, true); RowY += StepY;
			DrawLabel(FString::Printf(TEXT("Mode: %s (from %s, blend %.0f%%)"),
				UMatchCameraSettings::GetModeName(Out.Mode),
				UMatchCameraSettings::GetModeName(Out.PreviousMode),
				Out.ModeBlendAlpha * 100.f), White, PanX + 12 * S, RowY, 9); RowY += StepY;
			DrawLabel(FString::Printf(TEXT("Ball: %s  |  Owner: #%d  |  LastTouch: #%d"), BallStateStr, OwnerNum, LastTouchNum),
				White, PanX + 12 * S, RowY, 9); RowY += StepY;
			DrawLabel(FString::Printf(TEXT("Pending Owner: #%d  |  Hysteresis: %.2fs"), PendingNum, Out.PendingHysteresisRemainingSec),
				PendingNum > 0 ? Gold : Quiet, PanX + 12 * S, RowY, 9); RowY += StepY;
			DrawLabel(FString::Printf(TEXT("Weights  B:%.2f  L:%.2f  C:%.2f  G:%.2f"),
				Out.WeightBall, Out.WeightLanding, Out.WeightCarrier, Out.WeightGoal),
				Mint, PanX + 12 * S, RowY, 9); RowY += StepY;
			DrawLabel(FString::Printf(TEXT("FOV: %.1f deg  |  YawSpeed: %.1f deg/s"), CamDir->LastCameraFovDeg, CamDir->LastYawSpeedDegS),
				White, PanX + 12 * S, RowY, 9); RowY += StepY;
			DrawLabel(FString::Printf(TEXT("Ball UV: (%.2f, %.2f)  |  SafeBreaks: %d"),
				CamDir->LastBallScreenUV.X, CamDir->LastBallScreenUV.Y, CamDir->TotalSafeFrameBreaks),
				CamDir->TotalSafeFrameBreaks > 0 ? Rival : Mint, PanX + 12 * S, RowY, 9); RowY += StepY;
			if (SliotarState && SliotarState->GetPrediction().bValid)
			{
				const FSliotarFlightPrediction& P = SliotarState->GetPrediction();
				DrawLabel(FString::Printf(TEXT("Pred: %s  |  Dist %.1fm  |  T-Land %.2fs"),
					FSliotarPredictor::GetOutcomeName(P.Outcome),
					P.HorizontalDistanceCm / 100.f,
					P.GetRemainingTime(GetWorld()->GetTimeSeconds())),
					Gold, PanX + 12 * S, RowY, 9);
			}
			else
			{
				DrawLabel(TEXT("Pred: inactive"), Quiet, PanX + 12 * S, RowY, 9);
			}

			// Right Event Ticker (last 10 events with timestamps)
			if (SliotarState)
			{
				const TArray<FSliotarEventRecord>& Events = SliotarState->GetRecentEvents();
				const float EvW = 304.f * S;
				const float EvH = (26.f + FMath::Max(1, Events.Num()) * 16.f) * S;
				const float EvX = Width - Margin - EvW;
				const float EvY = Margin + 42.f * S;
				Box(EvX, EvY, EvW, EvH, FLinearColor(0.02f, 0.03f, 0.04f, 0.80f));
				Box(EvX + EvW - 4 * S, EvY, 4 * S, EvH, Gold);
				float EY = EvY + 6 * S;
				DrawLabel(TEXT("EVENT TICKER (LAST 10)"), Gold, EvX + 10 * S, EY, 9, true); EY += 16 * S;
				for (int32 I = Events.Num() - 1; I >= 0; --I)
				{
					const FSliotarEventRecord& Ev = Events[I];
					DrawLabel(FString::Printf(TEXT("[%6.2fs] %s  %s"), Ev.TimestampSec, *Ev.Name, *Ev.Detail),
						White, EvX + 10 * S, EY, 8);
					EY += 16 * S;
				}
			}
		}
	}
}
