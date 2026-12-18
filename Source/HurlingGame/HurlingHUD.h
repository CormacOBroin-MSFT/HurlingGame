#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "HurlingHUD.generated.h"

class UFont;
class AHurlingPracticeController;

/** fix-visual-qa-1 V1: the top bar's backdrops and the text inside them (viewport pixels). Text wider than its backdrop
 *  is drawn scaled down (the *TextScale) so its rect stays inside. */
struct FHurlTopRightOverlayLayout
{
	FBox2D CameraBadgeRect = FBox2D(ForceInit);
	FBox2D CameraBadgeTextRect = FBox2D(ForceInit);
	FBox2D BeAProPillRect = FBox2D(ForceInit);
	FBox2D BeAProPillTextRect = FBox2D(ForceInit);
	FBox2D ReplayBannerRect = FBox2D(ForceInit);
	FBox2D ReplayBannerTextRect = FBox2D(ForceInit);
	FBox2D SkipPillRect = FBox2D(ForceInit);
	FBox2D SkipPillTextRect = FBox2D(ForceInit);
	float CameraBadgeTextScale = 1.f;
	float BeAProPillTextScale = 1.f;
	float ReplayBannerTextScale = 1.f;
	float SkipPillTextScale = 1.f;
};

/** fix-visual-qa-1 V1: the pause (or setup) modal card and one rect per drawn controller-guide line. */
struct FHurlPauseModalLayout
{
	FBox2D ModalRect = FBox2D(ForceInit);
	TArray<FBox2D> GuideLineRects;
	/** The guide line each rect draws (an index into the input lines) and the scale it is drawn at. */
	TArray<int32> GuideLineSource;
	TArray<float> GuideLineScale;
	/** The whole card's scale (1, or less when its content is taller than the safe zone): offsets are UI scale times it. */
	float ContentScale = 1.f;
	float ContentHeight = 0.f;
};

/** fix-visual-qa-1 V1: the full-time Be a Pro modal, its rating card and one rect per drawn rating line (title row first). */
struct FHurlFullTimeRatingLayout
{
	FBox2D ModalRect = FBox2D(ForceInit);
	FBox2D RatingCardRect = FBox2D(ForceInit);
	TArray<FBox2D> RatingLineRects;
	TArray<int32> RatingLineSource;
	TArray<float> RatingLineScale;
	/** The footer row's offset below the modal's top. */
	float FooterOffset = 0.f;
	float ContentScale = 1.f;
	float ContentHeight = 0.f;
};
UCLASS()
class AHurlingHUD final : public AHUD
{
	GENERATED_BODY()

public:
	AHurlingHUD();
	virtual void DrawHUD() override;

	/** PT P8a: a world direction on screen for a camera looking along CameraYawDeg (+X right, +Y down, ground plane), so the
	 *  wind arrow and the Shot Lab prompt read in the camera's actual frame for every camera and half. */
	static FVector2D WorldDirectionOnScreen(const FVector& WorldDirection, double CameraYawDeg);
	/** The Shot Lab prompt toward the attacking goal (Attack = +1 / -1) for a camera looking along CameraYawDeg. */
	static const TCHAR* AimPrompt(double Attack, double CameraYawDeg);
	/** PT P8b: where a world point sits on the radar (0..1, +X right, +Y down) for a camera looking along CameraYawDeg. The
	 *  radar turns with the camera, snapped to the pitch's axes: a camera looking along the pitch (Pro, End-to-End) gets
	 *  a portrait radar (bOutPortrait) with the end it faces at the top; a side-on one the landscape radar. */
	static FVector2D RadarUV(const FVector& World, double CameraYawDeg, bool& bOutPortrait);
	/** PT P8b: the Pro camera's off-screen sliotar arrow label with its distance from the hurler ("BALL • 34 m"). */
	static FString BallArrowLabel(double DistanceCm);

	/** fix-visual-qa-1 V1: the HUD's scale (1 at 1600 x 900; bound by the height on ultrawide screens). */
	static float ComputeUIScale(const FVector2D& ViewportSize);
	/** The safe zone every HUD element stays inside: the viewport inset by the HUD margin. */
	static FBox2D ComputeSafeZone(const FVector2D& ViewportSize);
	/** The top bar from measured text extents: the camera badge, the Be a Pro pill and the skip pill stacked at the top
	 *  right, and the replay banner at the top centre clear of them and of the scorebug. */
	static FHurlTopRightOverlayLayout ComputeTopRightOverlayLayout(const FVector2D& ViewportSize, const FVector2D& CameraBadgeTextSize,
		bool bBeAPro, const FVector2D& BeAProPillTextSize, bool bInReplay, const FVector2D& ReplayBannerTextSize,
		const FVector2D& SkipPillTextSize);
	/** The pause modal widened to its widest controller-guide line (up to the safe zone); the caller wraps the lines first
	 *  (WrapHudText), a line still wider is drawn scaled to fit, and a card taller than the safe zone shrinks (ContentScale). */
	static FHurlPauseModalLayout ComputePauseModalLayout(const FVector2D& ViewportSize, bool bBeAPro, const TArray<FVector2D>& GuideLineTextSizes);
	/** The full-time Be a Pro modal and rating card sized to the rating lines (title row first), fitted as the pause modal. */
	static FHurlFullTimeRatingLayout ComputeFullTimeRatingLayout(const FVector2D& ViewportSize, const TArray<FVector2D>& RatingLineTextSizes);
	/** The match-setup modal and its controller-guide lines, as the pause modal's. */
	static FHurlPauseModalLayout ComputeSetupModalLayout(const FVector2D& ViewportSize, const TArray<FVector2D>& GuideLineTextSizes);
	/** Wraps a HUD line to MaxW at its "•" separators, then at words; a word wider than MaxW stays whole (drawn scaled). */
	static TArray<FString> WrapHudText(const FString& Line, float MaxW, TFunctionRef<float(const FString&)> MeasureWidth);
	/** V5: the top-right camera badge; "SET PIECE" while the dead-ball rig owns the view, never the user camera. */
	static FString ResolveCameraBadgeText(const AHurlingPracticeController& Controller);

private:
	UPROPERTY()
	TObjectPtr<UFont> BroadcastFont;
};
