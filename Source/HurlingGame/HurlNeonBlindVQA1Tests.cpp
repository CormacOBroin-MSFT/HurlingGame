#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind adversarial tests for fix-visual-qa-1 (V1 - V5)
// Written strictly from fix-visual-qa-1-spec.md against committed base 30e103e,
// without inspecting any uncommitted implementation changes in the worktree.
//
// Assumed helper APIs (not yet present at 30e103e):
// 1. V1 pure HUD layout helpers (assumed static on AHurlingHUD in HurlingHUD.h,
//    matching existing static helpers WorldDirectionOnScreen / AimPrompt /
//    RadarUV / BallArrowLabel):
//    - FBox2D AHurlingHUD::ComputeSafeZone(const FVector2D& ViewportSize)
//    - FHurlTopRightOverlayLayout AHurlingHUD::ComputeTopRightOverlayLayout(
//          const FVector2D& ViewportSize,
//          const FVector2D& CameraBadgeTextSize,
//          bool bBeAPro,
//          const FVector2D& BeAProPillTextSize,
//          bool bInReplay,
//          const FVector2D& ReplayBannerTextSize,
//          const FVector2D& SkipPillTextSize)
//      with FBox2D fields: CameraBadgeRect, CameraBadgeTextRect,
//      BeAProPillRect, BeAProPillTextRect, ReplayBannerRect,
//      ReplayBannerTextRect, SkipPillRect, SkipPillTextRect.
//    - FHurlPauseModalLayout AHurlingHUD::ComputePauseModalLayout(
//          const FVector2D& ViewportSize,
//          bool bBeAPro,
//          const TArray<FVector2D>& GuideLineTextSizes)
//      with fields: FBox2D ModalRect, TArray<FBox2D> GuideLineRects.
//    - FHurlFullTimeRatingLayout AHurlingHUD::ComputeFullTimeRatingLayout(
//          const FVector2D& ViewportSize,
//          const TArray<FVector2D>& RatingLineTextSizes)
//      with fields: FBox2D ModalRect, FBox2D RatingCardRect,
//      TArray<FBox2D> RatingLineRects.
// 2. V5 dead-ball camera badge helper (assumed static on AHurlingHUD):
//    - FString AHurlingHUD::ResolveCameraBadgeText(
//          const AHurlingPracticeController& Controller)
//      returning the top-right camera badge text for the current view target
//      (empty or "SET PIECE" while AHurlDeadBallCameraRig owns the view;
//      never containing the user camera name while the dead-ball rig is active).
//
// Spec ambiguities noted during authoring:
// 1. V1 pure helper signatures & rect types: the spec requires "pure helper
//    functions (rects in, rects out)" testable headless, without prescribing
//    exact C++ function names, parameter lists, or rect types (FBox2D vs
//    FVector4 vs custom rect struct). Assumed static AHurlingHUD helpers
//    returning FBox2D structs above.
// 2. V1 safe-zone definition: the spec states "everything inside the safe zone"
//    without giving a numeric inset percentage (e.g. 2% vs 3% vs 5% or Margin).
//    These tests query AHurlingHUD::ComputeSafeZone(ViewportSize) and verify
//    it sits strictly inside [0, ViewportSize] with non-negative inset, then
//    assert every element rect lies within that safe zone.
// 3. V1 pause modal wrapping vs widening: the spec allows either wrapping long
//    controller guide lines or widening the modal card. These tests pass
//    measured single-line extents and assert every returned GuideLineRect fits
//    inside ModalRect without vertical overlap; if the implementation wraps a
//    line into multiple rects, GuideLineRects.Num() >= GuideLineTextSizes.Num()
//    is permitted.
// 4. V2 off-ball distance & ball-in-frame margin: the spec says "~40 m" and
//    "inside the frame or the arrow shown", without specifying exact UV edge
//    margin for "inside the frame". These tests stage 40 m separation and
//    accept ball UV in [0, 1]^2 (in front) OR CamMgr->IsBallOffScreen().
// 5. V3 goal-frame clearance margin & net depth: the spec requires no goalpost
//    or crossbar segment between the lens and the player's centre and the lens
//    outside the net/post volume, reusing P8a analytical data. Goal net depth
//    (200 cm behind GoalLine + 2 * PostHalfThickness) is taken from
//    AHurlingPitch::BuildNets at 30e103e; sightline clearance uses the post
//    radius (PostHalfThickness = 7 cm) plus a small 5 cm clearance guard.
// 6. V4 referee material parameter name, ClothFuzz & white-trim threshold: the
//    spec says "linear luminance <= 0.05" for the black jersey base colour and
//    "white trim", without naming the exact shader parameters. These tests
//    enumerate declared vector parameters on the referee's Jersey, Shorts,
//    Socks and JerseyTrim MIDs via GetAllVectorParameterInfo() (checking
//    Rec.709 linear luminance <= 0.05 on base-colour params and luminance >=
//    0.60, chroma <= 0.12 on white trim) AND check the cloth sheen/fuzz scalar
//    parameter (ClothFuzz <= 0.10) on Jersey, JerseyTrim, Shorts and Socks so
//    the default ~0.76 grey cloth sheen fails on 30e103e.
// 7. V5 dead-ball camera badge presentation: the spec allows either "SET PIECE"
//    or hiding the camera part when HurlDeadBallCameraRig owns the view, and
//    does not name a HUD helper to inspect the badge string headless. Assumed
//    AHurlingHUD::ResolveCameraBadgeText(Controller) and accept either an
//    empty string or a string containing "SET PIECE" (never the user camera
//    name).
// 8. V5 End-to-End High position: the spec mentions "about 28 m up and 40 m
//    back" alongside the hard pitch range [-38, -32] deg and existing
//    closeness/stadium-clearance bars. Only the hard pitch range [-38, -32]
//    and the closeness/stadium-clearance bars are asserted strictly.
// 9. V6 keeper stance flag & carry-layer observability: the spec allows either
//    gating FHurlerPoseInput::bKeeper directly or adding a new field
//    bKeeperGoalStance, and CarryLayerAlpha is currently an internal local in
//    FAnimNode_HurlPostProcess rather than a public getter on
//    UHurlerAnimInstance. To stay agnostic to the field choice while still
//    failing on 30e103e, V6 checks Pose Search database/anim telemetry
//    (GetPoseSearchTelemetry -> not PSD_Hurling_Keeper / not Crouch), pelvis
//    bone height vs standing outfield idle (within 8 cm), and both carry anim
//    inputs (CarryAlpha, HurleyCarryState == BallCarry) and the evaluated
//    hand_l carry pose height relative to an outfield BallCarry reference
//    (within 15 cm).
// 10. V6 post-release duration & puck-out staging: "for about 0.5 s after
//    release" is sampled across 0.50 s of real frames after the sliotar leaves
//    the keeper's hand. Both human (HomeTeam[0]) and AI (AwayTeam[0]) puck-outs
//    are staged through the real match restart flow (wide via ObserveMatchBall
//    + TakePendingMatchRestartForTest) so Mode->IsSetPieceTaker(*Keeper) and
//    Keeper->HasSliotar() hold genuinely before sampling.
// =============================================================================

#include "CineCameraActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlBeAProTuning.h"
#include "HurlCameraMetrics.h"
#include "HurlCameraTuning.h"
#include "HurlCameraUserSettings.h"
#include "HurlDeadBallCameraRig.h"
#include "HurlerAnim.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingGameState.h"
#include "HurlingHUD.h"
#include "HurlingMatch.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSidelineCast.h"
#include "HurlingSliotar.h"
#include "MatchCameraDirector.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SliotarStateComponent.h"

namespace HurlNeonBlindVQA1
{
	using namespace HurlingPractice;

	constexpr float Vqa1FixedDt = 1.f / 60.f;
	constexpr int32 Vqa1PresetCount = 5;
	constexpr double Vqa1PlayerZ = CapsuleHalfHeight + 2.0;
	constexpr double Vqa1PlayerHeightCm = CapsuleHalfHeight * 2.0;
	constexpr double Vqa1CloseToWideMinRatio = 2.5;
	constexpr double Vqa1StepMinRatio = 1.2;
	constexpr double Vqa1GoalNetDepthCm = 200.0;
	constexpr double Vqa1SightlinePostClearanceCm = PostHalfThickness + 5.0;
	constexpr double Vqa1RefereeBlackMaxLinearLum = 0.05;
	constexpr double Vqa1RefereeWhiteMinLinearLum = 0.60;
	constexpr double Vqa1RefereeWhiteMaxChroma = 0.12;
	constexpr float Vqa1RefereeMaxClothFuzz = 0.10f;
	constexpr double Vqa1ProAngledVeryCloseMinDistCm = 1000.0;
	constexpr double Vqa1EndToEndHighMinPitchDeg = -38.0;
	constexpr double Vqa1EndToEndHighMaxPitchDeg = -32.0;

	struct FVqa1WorldRig
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* PC = nullptr;
		AHurlPlayerCameraManager* CamMgr = nullptr;
		UMatchCameraDirector* Director = nullptr;
		AHurlingSliotar* Ball = nullptr;
		USliotarStateComponent* State = nullptr;
		AHurlingPlayer* PlayerA = nullptr;
		AHurlingPlayer* PlayerB = nullptr;
	};

	UWorld* Vqa1FindGameWorld()
	{
		if (!GEngine)
		{
			return nullptr;
		}
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* Candidate = Context.World();
			if (Candidate && Candidate->IsGameWorld() && Candidate->HasBegunPlay())
			{
				return Candidate;
			}
		}
		return nullptr;
	}

	bool Vqa1AcquireRig(FAutomationTestBase& Test, FVqa1WorldRig& Out)
	{
		Out = FVqa1WorldRig();
		Out.World = Vqa1FindGameWorld();
		if (!Test.TestNotNull(TEXT("VQA1: active game world available"), Out.World))
		{
			return false;
		}
		Out.Mode = Out.World->GetAuthGameMode<AHurlingPracticeMode>();
		Out.PC = Out.World->GetFirstPlayerController<AHurlingPracticeController>();
		if (!Test.TestNotNull(TEXT("VQA1: AHurlingPracticeMode"), Out.Mode)
			|| !Test.TestNotNull(TEXT("VQA1: AHurlingPracticeController"), Out.PC))
		{
			return false;
		}
		if (Out.Mode->GetMatchTeam(true).Num() < 11)
		{
			Out.Mode->SetDrill(*Out.PC, EPracticeDrill::Match);
		}
		Out.CamMgr = Cast<AHurlPlayerCameraManager>(Out.PC->PlayerCameraManager);
		Out.Director = Out.World->GetSubsystem<UMatchCameraDirector>();
		Out.Ball = Out.Mode->GetSliotar();
		Out.State = Out.Ball ? Out.Ball->GetStateComponent() : nullptr;
		const auto& Home = Out.Mode->GetMatchTeam(true);
		Out.PlayerA = Home.Num() > 7 ? Home[7].Get() : Cast<AHurlingPlayer>(Out.PC->GetPawn());
		Out.PlayerB = Home.Num() > 10 ? Home[10].Get() : nullptr;

		return Test.TestNotNull(TEXT("VQA1: AHurlPlayerCameraManager"), Out.CamMgr)
			&& Test.TestNotNull(TEXT("VQA1: UMatchCameraDirector"), Out.Director)
			&& Test.TestNotNull(TEXT("VQA1: AHurlingSliotar"), Out.Ball)
			&& Test.TestNotNull(TEXT("VQA1: USliotarStateComponent"), Out.State)
			&& Test.TestNotNull(TEXT("VQA1: controlled hurler PlayerA"), Out.PlayerA);
	}

	/** RAII guard restoring camera view, all per-camera closeness presets, view target and rig state. */
	class FVqa1CameraRestoreGuard final
	{
	public:
		explicit FVqa1CameraRestoreGuard(const FVqa1WorldRig& InRig)
			: PC(InRig.PC)
			, CamMgr(InRig.CamMgr)
			, SavedView(InRig.PC ? InRig.PC->GetCameraView() : EHurlingCameraView::Broadcast)
			, SavedViewTarget(InRig.PC ? InRig.PC->GetViewTarget() : nullptr)
		{
			if (PC)
			{
				Views = UHurlCameraUserSettings::GetCycle(true);
				for (const EHurlingCameraView View : Views)
				{
					SavedPresets.Add(PC->GetCameraCloseness(View));
				}
			}
		}

		~FVqa1CameraRestoreGuard()
		{
			if (PC)
			{
				for (int32 I = 0; I < Views.Num(); ++I)
				{
					PC->SetCameraCloseness(Views[I], SavedPresets[I]);
				}
				PC->SetCameraView(SavedView);
				if (SavedViewTarget.IsValid())
				{
					PC->SetViewTarget(SavedViewTarget.Get());
				}
			}
			if (CamMgr)
			{
				CamMgr->ResetCameraRig();
			}
		}

		FVqa1CameraRestoreGuard(const FVqa1CameraRestoreGuard&) = delete;
		FVqa1CameraRestoreGuard& operator=(const FVqa1CameraRestoreGuard&) = delete;

	private:
		AHurlingPracticeController* PC = nullptr;
		AHurlPlayerCameraManager* CamMgr = nullptr;
		EHurlingCameraView SavedView = EHurlingCameraView::Broadcast;
		TWeakObjectPtr<AActor> SavedViewTarget;
		TArray<EHurlingCameraView> Views;
		TArray<int32> SavedPresets;
	};

	void Vqa1PlacePlayer(AHurlingPlayer& Player, const FVector& Pos, const FVector& Vel = FVector::ZeroVector)
	{
		Player.SetActorLocation(Pos, false, nullptr, ETeleportType::TeleportPhysics);
		if (auto* Move = Player.GetCharacterMovement())
		{
			Move->Velocity = Vel;
		}
	}

	/** Stages PlayerA holding or separated from the ball, hard-cuts the camera rig, and settles for SettleFrames. */
	void Vqa1StageAndSettle(
		const FVqa1WorldRig& Rig,
		EHurlingCameraView View,
		int32 Preset,
		const FVector& PlayerPos,
		const FVector& BallPos,
		bool bPlayerHoldsBall,
		int32 SettleFrames = 90)
	{
		Rig.PC->SetCameraView(View);
		Rig.PC->SetCameraCloseness(View, Preset);
		Vqa1PlacePlayer(*Rig.PlayerA, PlayerPos);
		Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
		Rig.PC->SelectHurler(*Rig.PlayerA, false);
		Rig.Director->BindToSliotar(Rig.Ball);
		Rig.State->ResetState();
		if (bPlayerHoldsBall)
		{
			Rig.State->NotifyPossessionGained(Rig.PlayerA, true);
		}
		else
		{
			Rig.State->NotifyLoose(BallPos, nullptr);
		}
		Rig.State->UpdatePostPhysicsState(BallPos, FVector::ZeroVector, Vqa1FixedDt);
		Rig.Director->ResetDirector(true);
		Rig.CamMgr->ResetCameraRig();

		for (int32 Frame = 0; Frame < SettleFrames; ++Frame)
		{
			Vqa1PlacePlayer(*Rig.PlayerA, PlayerPos);
			Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
			Rig.State->UpdatePostPhysicsState(BallPos, FVector::ZeroVector, Vqa1FixedDt);
			Rig.PC->UpdateCameraManager(Vqa1FixedDt);
		}
	}

	double Vqa1MeasurePlayerScreenHeight(const FVqa1WorldRig& Rig, const FVector& PlayerPos)
	{
		const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
		const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : Rig.CamMgr->ResolveViewportAspectRatio();
		return HurlCameraMetrics::ComputePlayerScreenHeightFrac(
			PlayerPos - FVector(0.0, 0.0, CapsuleHalfHeight),
			Vqa1PlayerHeightCm,
			POV.Location,
			POV.Rotation,
			POV.FOV,
			Aspect);
	}

	// ---- V1 rect geometry helpers ----
	bool Vqa1RectValid(const FBox2D& R)
	{
		return R.bIsValid && R.Max.X > R.Min.X && R.Max.Y > R.Min.Y;
	}

	bool Vqa1RectContains(const FBox2D& Outer, const FBox2D& Inner, double TolPx = 0.5)
	{
		return Vqa1RectValid(Outer) && Vqa1RectValid(Inner)
			&& Inner.Min.X >= Outer.Min.X - TolPx
			&& Inner.Min.Y >= Outer.Min.Y - TolPx
			&& Inner.Max.X <= Outer.Max.X + TolPx
			&& Inner.Max.Y <= Outer.Max.Y + TolPx;
	}

	bool Vqa1RectsOverlap(const FBox2D& A, const FBox2D& B, double TolPx = 0.5)
	{
		if (!Vqa1RectValid(A) || !Vqa1RectValid(B))
		{
			return false;
		}
		return A.Min.X < B.Max.X - TolPx
			&& A.Max.X > B.Min.X + TolPx
			&& A.Min.Y < B.Max.Y - TolPx
			&& A.Max.Y > B.Min.Y + TolPx;
	}

	/** Deterministic synthetic text extent model scaled to viewport width (mirrors AHurlingHUD scale clamp). */
	FVector2D Vqa1MeasureText(const FString& Text, int32 PtSize, const FVector2D& ViewportSize)
	{
		const float Scale = FMath::Clamp(static_cast<float>(ViewportSize.X) / 1600.f, 0.65f, 2.2f);
		const float ScaledPt = static_cast<float>(FMath::Clamp(FMath::RoundToInt(PtSize * Scale), 8, 64));
		const float CharAdvancePx = ScaledPt * 0.62f;
		const float LineHeightPx = ScaledPt * 1.35f;
		return FVector2D(FMath::Max(1.0, static_cast<double>(Text.Len()) * CharAdvancePx), LineHeightPx);
	}

	// ---- V3 analytical 3D goal & segment clearance helpers ----
	double Vqa1SegmentToSegmentDistSq(const FVector& P1, const FVector& Q1, const FVector& P2, const FVector& Q2)
	{
		const FVector D1 = Q1 - P1;
		const FVector D2 = Q2 - P2;
		const FVector R = P1 - P2;
		const double A = FVector::DotProduct(D1, D1);
		const double E = FVector::DotProduct(D2, D2);
		const double F = FVector::DotProduct(D2, R);
		constexpr double Eps = 1e-8;

		double S = 0.0;
		double T = 0.0;
		if (A <= Eps && E <= Eps)
		{
			return FVector::DistSquared(P1, P2);
		}
		if (A <= Eps)
		{
			T = FMath::Clamp(F / E, 0.0, 1.0);
		}
		else
		{
			const double C = FVector::DotProduct(D1, R);
			if (E <= Eps)
			{
				S = FMath::Clamp(-C / A, 0.0, 1.0);
			}
			else
			{
				const double B = FVector::DotProduct(D1, D2);
				const double Denom = A * E - B * B;
				S = (Denom > Eps) ? FMath::Clamp((B * F - C * E) / Denom, 0.0, 1.0) : 0.0;
				T = (B * S + F) / E;
				if (T < 0.0)
				{
					T = 0.0;
					S = FMath::Clamp(-C / A, 0.0, 1.0);
				}
				else if (T > 1.0)
				{
					T = 1.0;
					S = FMath::Clamp((B - C) / A, 0.0, 1.0);
				}
			}
		}
		const FVector C1 = P1 + D1 * S;
		const FVector C2 = P2 + D2 * T;
		return FVector::DistSquared(C1, C2);
	}

	double Vqa1PointToSegmentDist(const FVector& P, const FVector& A, const FVector& B)
	{
		return FMath::Sqrt(Vqa1SegmentToSegmentDistSq(P, P, A, B));
	}

	struct FVqa1GoalSegment
	{
		const TCHAR* Name = TEXT("");
		FVector A = FVector::ZeroVector;
		FVector B = FVector::ZeroVector;
		double RadiusCm = PostHalfThickness;
	};

	void Vqa1BuildGoalSegments(double End, TArray<FVqa1GoalSegment>& OutSegments)
	{
		const double PostX = End * GoalLine;
		const double BarZ = CrossbarHeight + CrossbarThickness * 0.5;
		OutSegments.Add({TEXT("LeftUpright"), FVector(PostX, -PostOffset, 0.0), FVector(PostX, -PostOffset, PostHeight), PostHalfThickness});
		OutSegments.Add({TEXT("RightUpright"), FVector(PostX, PostOffset, 0.0), FVector(PostX, PostOffset, PostHeight), PostHalfThickness});
		OutSegments.Add({TEXT("Crossbar"), FVector(PostX, -PostOffset, BarZ), FVector(PostX, PostOffset, BarZ), CrossbarThickness * 0.5});
	}

	bool Vqa1IsPointInsideGoalNetVolume(const FVector& P, double End)
	{
		const double FrontX = End * (GoalLine - PostHalfThickness);
		const double BackX = End * (GoalLine + PostHalfThickness * 2.0 + Vqa1GoalNetDepthCm);
		const double MinX = FMath::Min(FrontX, BackX);
		const double MaxX = FMath::Max(FrontX, BackX);
		const double HalfY = PostOffset + PostHalfThickness;
		const double RoofZ = CrossbarHeight + CrossbarThickness;
		return P.X >= MinX && P.X <= MaxX
			&& FMath::Abs(P.Y) <= HalfY
			&& P.Z >= 0.0 && P.Z <= RoofZ;
	}

	// ---- V4 colour helpers ----
	double Vqa1LinearLuminance(const FLinearColor& C)
	{
		return 0.2126 * static_cast<double>(C.R)
			+ 0.7152 * static_cast<double>(C.G)
			+ 0.0722 * static_cast<double>(C.B);
	}

	double Vqa1LinearChroma(const FLinearColor& C)
	{
		const double MaxC = FMath::Max3(static_cast<double>(C.R), static_cast<double>(C.G), static_cast<double>(C.B));
		const double MinC = FMath::Min3(static_cast<double>(C.R), static_cast<double>(C.G), static_cast<double>(C.B));
		return MaxC - MinC;
	}

	bool Vqa1IsBaseColourParamName(const FString& Name)
	{
		if (Name.Contains(TEXT("Trim"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Secondary"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Normal"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Rough"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Spec"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Emissive"), ESearchCase::IgnoreCase))
		{
			return false;
		}
		return Name.Contains(TEXT("Color"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Colour"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Base"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Tint"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Albedo"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Primary"), ESearchCase::IgnoreCase)
			|| Name.Contains(TEXT("Jersey"), ESearchCase::IgnoreCase);
	}

	// ---- V5 stadium clearance helpers (mirrors P8a analytical stadium_layout.json check) ----
	struct FVqa1StadiumBounds
	{
		double BackstopX = 0.0, BackstopHalfY = 0.0, BackstopTopZ = 0.0;
		double TerraceFrontX = 0.0, TerraceFrontTopZ = 0.0, TerraceBackX = 0.0, TerraceTopZ = 0.0, TerraceHalfY = 0.0;
		double BoardFrontX = 0.0, BoardBackX = 0.0, BoardHalfY = 0.0, BoardTopZ = 0.0;
	};

	bool Vqa1ReadStadiumBounds(FAutomationTestBase& Test, FVqa1StadiumBounds& Out)
	{
		FString Text;
		const FString Path = FPaths::ProjectContentDir() / TEXT("Ashfield/Data/stadium_layout.json");
		TSharedPtr<FJsonObject> Root;
		if (!Test.TestTrue(TEXT("VQA1: stadium_layout.json loads and parses"),
			FFileHelper::LoadFileToString(Text, *Path)
			&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root)
			&& Root.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FJsonObject>* Info = nullptr;
		const TSharedPtr<FJsonObject>* Stop = nullptr;
		const TSharedPtr<FJsonObject>* Terrace = nullptr;
		const TSharedPtr<FJsonObject>* Board = nullptr;
		if (!Test.TestTrue(TEXT("VQA1: stadium_layout.json contains ballstop, end_terrace and scoreboard"),
			Root->TryGetObjectField(TEXT("info"), Info)
			&& (*Info)->TryGetObjectField(TEXT("ballstop"), Stop)
			&& (*Info)->TryGetObjectField(TEXT("end_terrace"), Terrace)
			&& (*Info)->TryGetObjectField(TEXT("scoreboard"), Board)))
		{
			return false;
		}
		Out.BackstopX = (*Stop)->GetNumberField(TEXT("x"));
		Out.BackstopHalfY = (*Stop)->GetNumberField(TEXT("half_width_y"));
		Out.BackstopTopZ = (*Stop)->GetNumberField(TEXT("top_z"));
		Out.TerraceFrontX = (*Terrace)->GetNumberField(TEXT("front_x"));
		Out.TerraceFrontTopZ = (*Terrace)->GetNumberField(TEXT("front_fence_top_z"));
		Out.TerraceBackX = (*Terrace)->GetNumberField(TEXT("back_x"));
		Out.TerraceTopZ = (*Terrace)->GetNumberField(TEXT("back_fence_top_z"));
		Out.TerraceHalfY = (*Terrace)->GetNumberField(TEXT("half_width_y"));
		Out.BoardFrontX = (*Board)->GetNumberField(TEXT("front_x"));
		Out.BoardBackX = (*Board)->GetNumberField(TEXT("back_x"));
		Out.BoardHalfY = (*Board)->GetNumberField(TEXT("half_width_y"));
		Out.BoardTopZ = (*Board)->GetNumberField(TEXT("top_z"));
		return true;
	}

	double Vqa1SightlineZAt(const FVector& Cam, const FVector& Target, double EdgeX, double HalfY)
	{
		const double End = Cam.X >= 0.0 ? 1.0 : -1.0;
		const double CamAlong = Cam.X * End;
		const double TargetAlong = Target.X * End;
		if (CamAlong <= EdgeX || TargetAlong >= EdgeX)
		{
			return TNumericLimits<double>::Max();
		}
		const double Alpha = (CamAlong - EdgeX) / (CamAlong - TargetAlong);
		const FVector At = FMath::Lerp(Cam, Target, Alpha);
		return FMath::Abs(At.Y) <= HalfY ? At.Z : TNumericLimits<double>::Max();
	}

	FString Vqa1StadiumViolation(const FVqa1StadiumBounds& S, const FVector& Cam, const FVector& Target)
	{
		const double CamAlong = FMath::Abs(Cam.X);
		if (CamAlong >= S.TerraceFrontX && CamAlong <= S.TerraceBackX
			&& FMath::Abs(Cam.Y) <= S.TerraceHalfY && Cam.Z < S.TerraceTopZ)
		{
			return FString::Printf(TEXT("lens inside end terrace (z %.0f < %.0f)"), Cam.Z, S.TerraceTopZ);
		}
		if (Cam.X >= S.BoardFrontX && Cam.X <= S.BoardBackX
			&& FMath::Abs(Cam.Y) <= S.BoardHalfY && Cam.Z < S.BoardTopZ)
		{
			return FString::Printf(TEXT("lens inside scoreboard (z %.0f < %.0f)"), Cam.Z, S.BoardTopZ);
		}
		struct FEdge { const TCHAR* Name; double X; double HalfY; double TopZ; bool bPlusXOnly; };
		const FEdge Edges[] = {
			{TEXT("ball-stop net"), S.BackstopX, S.BackstopHalfY, S.BackstopTopZ, false},
			{TEXT("end terrace front"), S.TerraceFrontX, S.TerraceHalfY, S.TerraceFrontTopZ, false},
			{TEXT("end terrace back"), S.TerraceBackX, S.TerraceHalfY, S.TerraceTopZ, false},
			{TEXT("scoreboard"), S.BoardFrontX, S.BoardHalfY, S.BoardTopZ, true},
			{TEXT("crossbar"), GoalLine, PostOffset, CrossbarHeight + CrossbarThickness, false},
		};
		for (const FEdge& E : Edges)
		{
			if (E.bPlusXOnly && Cam.X < 0.0)
			{
				continue;
			}
			const double ZAt = Vqa1SightlineZAt(Cam, Target, E.X, E.HalfY);
			if (ZAt < E.TopZ)
			{
				return FString::Printf(TEXT("sightline crosses %s (z %.0f < %.0f)"), E.Name, ZAt, E.TopZ);
			}
		}
		return FString();
	}
}

// =============================================================================
// V1. Pure HUD layout helpers (headless, 4 resolutions, worst-case strings)
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindVQA1HUDLayoutTest, "HurlingGame.RF.NeonBlind.VQA1.HUDLayout",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindVQA1HUDLayoutTest::RunTest(const FString&)
{
	using namespace HurlNeonBlindVQA1;

	const FVector2D Resolutions[] = {
		FVector2D(1280.0, 720.0),
		FVector2D(1920.0, 1080.0),
		FVector2D(2560.0, 1440.0),
		FVector2D(3440.0, 1440.0),
	};

	// Worst-case strings: longest replay banner, skip pill, Be a Pro pill (worst-case shirt #15 & longest name/tag),
	// camera badge, pause menu controller lines (team play and Be a Pro), and full-time Be a Pro rating card lines.
	const FString WorstCameraBadge = TEXT("PRO ANGLED  •  VERY CLOSE  •  D-PAD");
	const FString StandardReplayBanner = TEXT("INSTANT REPLAY  •  POINT  •  STRIKER'S VIEW");
	const FString LongestReplayBanner = TEXT("INSTANT REPLAY  •  GOAL  •  STRIKER'S VIEW  •  EXTRA TIME");
	const FString SkipPillText = TEXT("A   SKIP REPLAY");

	// Find longest position name & tag across all selectable Be a Pro shirts (2..15) for worst-case shirt/name lengths.
	FString LongestPosName;
	FString LongestPosTag;
	for (int32 Shirt = 2; Shirt <= 15; ++Shirt)
	{
		const FString PosName(UHurlBeAProTuning::GetPositionName(Shirt));
		const FString PosTag(UHurlBeAProTuning::GetPositionTag(Shirt));
		if (PosName.Len() > LongestPosName.Len()) { LongestPosName = PosName; }
		if (PosTag.Len() > LongestPosTag.Len()) { LongestPosTag = PosTag; }
	}
	const FString WorstBeAProPill = FString::Printf(TEXT("BE A PRO  •  #15 %s  •  RATING 10.0"), *LongestPosName.ToUpper());
	const FString StandardBeAProPill = FString::Printf(TEXT("BE A PRO  •  #15 %s  •  RATING 9.8"), *LongestPosTag.ToUpper());

	const TArray<FString> TeamPlayGuideLines = {
		TEXT("LS Move   •   RT Sprint   •   Hold RB Solo on bas   •   D-pad L/R Camera   •   U/D Closeness"),
		TEXT("A Pass   •   LB + A Lob   •   Hold Y Through ball   •   B Point   •   LB + B Goal"),
		TEXT("Off the ball:  X Tackle / Scoop / Jump catch   •   B Shoulder   •   Hold LT Jockey   •   Hold LB Guard"),
		TEXT("Tap LB Switch nearest   •   R3 + RS + Tap LB Pick teammate (Pro camera: hold R3 Ball focus)   •   B then A Feint"),
	};
	const TArray<FString> BeAProGuideLines = {
		TEXT("LS Move   •   RT Sprint   •   Hold RB Solo on bas   •   D-pad L/R Camera   •   U/D Closeness"),
		TEXT("A Pass   •   LB + A Lob   •   Hold Y Through ball   •   B Point   •   LB + B Goal"),
		TEXT("Off the ball:  X Tackle / Scoop / Jump catch   •   B Shoulder   •   Hold LT Jockey   •   Hold LB Guard"),
		TEXT("Be a Pro:  A off the ball Call for pass   •   Hold R3 Ball focus   •   B then A Feint"),
	};

	const TArray<FString> WorstFullTimeRatingLines = {
		FString::Printf(TEXT("YOUR RATING   10.0     #15 %s"), *LongestPosName),
		TEXT("Touches 99   •   Passes 99 / 99   •   Scores 12-99 (99 shots)"),
		TEXT("Tackles won 99 / 99   •   Frees conceded 99   •   In position 100%   •   Calls answered 99 / 99"),
		TEXT("Involvement +10.0   •   Passing +10.0   •   Scoring +10.0   •   Defending +10.0   •   Positioning +10.0"),
	};

	for (const FVector2D& VP : Resolutions)
	{
		const FString ResTag = FString::Printf(TEXT("%.0fx%.0f"), VP.X, VP.Y);
		const FBox2D ViewportBox(FVector2D::ZeroVector, VP);
		const FBox2D SafeZone = AHurlingHUD::ComputeSafeZone(VP);

		TestTrue(FString::Printf(TEXT("V1 [%s]: safe zone is valid and inside viewport"), *ResTag),
			Vqa1RectContains(ViewportBox, SafeZone, 0.01));

		// 1a. Top-right overlay + replay banner + skip pill + Be a Pro pill (standard & worst-case strings).
		for (const FString& BeAProText : {StandardBeAProPill, WorstBeAProPill})
		{
			for (const FString& BannerText : {StandardReplayBanner, LongestReplayBanner})
			{
				const FVector2D BadgeSize = Vqa1MeasureText(WorstCameraBadge, 9, VP);
				const FVector2D ProSize = Vqa1MeasureText(BeAProText, 9, VP);
				const FVector2D BannerSize = Vqa1MeasureText(BannerText, 13, VP);
				const FVector2D SkipSize = Vqa1MeasureText(SkipPillText, 10, VP);

				const auto Layout = AHurlingHUD::ComputeTopRightOverlayLayout(
					VP, BadgeSize, true, ProSize, true, BannerSize, SkipSize);

				// Every backdrop/pill inside safe zone.
				TestTrue(FString::Printf(TEXT("V1 [%s]: camera badge inside safe zone"), *ResTag),
					Vqa1RectContains(SafeZone, Layout.CameraBadgeRect));
				TestTrue(FString::Printf(TEXT("V1 [%s]: Be a Pro pill inside safe zone"), *ResTag),
					Vqa1RectContains(SafeZone, Layout.BeAProPillRect));
				TestTrue(FString::Printf(TEXT("V1 [%s]: replay banner inside safe zone"), *ResTag),
					Vqa1RectContains(SafeZone, Layout.ReplayBannerRect));
				TestTrue(FString::Printf(TEXT("V1 [%s]: skip pill inside safe zone"), *ResTag),
					Vqa1RectContains(SafeZone, Layout.SkipPillRect));

				// All text inside its backdrop.
				TestTrue(FString::Printf(TEXT("V1 [%s]: camera badge text inside backdrop"), *ResTag),
					Vqa1RectContains(Layout.CameraBadgeRect, Layout.CameraBadgeTextRect));
				TestTrue(FString::Printf(TEXT("V1 [%s]: Be a Pro pill text inside backdrop"), *ResTag),
					Vqa1RectContains(Layout.BeAProPillRect, Layout.BeAProPillTextRect));
				TestTrue(FString::Printf(TEXT("V1 [%s]: replay banner text inside backdrop"), *ResTag),
					Vqa1RectContains(Layout.ReplayBannerRect, Layout.ReplayBannerTextRect));
				TestTrue(FString::Printf(TEXT("V1 [%s]: skip pill text inside backdrop"), *ResTag),
					Vqa1RectContains(Layout.SkipPillRect, Layout.SkipPillTextRect));

				// Zero overlaps between named top-bar elements (V1.1 skip pill vs Be a Pro pill, plus all pairs).
				TestFalse(FString::Printf(TEXT("V1 [%s]: skip pill does not overlap Be a Pro pill"), *ResTag),
					Vqa1RectsOverlap(Layout.SkipPillRect, Layout.BeAProPillRect));
				TestFalse(FString::Printf(TEXT("V1 [%s]: skip pill does not overlap camera badge"), *ResTag),
					Vqa1RectsOverlap(Layout.SkipPillRect, Layout.CameraBadgeRect));
				TestFalse(FString::Printf(TEXT("V1 [%s]: Be a Pro pill does not overlap camera badge"), *ResTag),
					Vqa1RectsOverlap(Layout.BeAProPillRect, Layout.CameraBadgeRect));
				TestFalse(FString::Printf(TEXT("V1 [%s]: replay banner does not overlap camera badge"), *ResTag),
					Vqa1RectsOverlap(Layout.ReplayBannerRect, Layout.CameraBadgeRect));
				TestFalse(FString::Printf(TEXT("V1 [%s]: replay banner does not overlap Be a Pro pill"), *ResTag),
					Vqa1RectsOverlap(Layout.ReplayBannerRect, Layout.BeAProPillRect));
				TestFalse(FString::Printf(TEXT("V1 [%s]: replay banner does not overlap skip pill"), *ResTag),
					Vqa1RectsOverlap(Layout.ReplayBannerRect, Layout.SkipPillRect));
			}
		}

		// 1b. Measured-extent responsiveness: wider replay banner text widens the backdrop (not fixed pixel width).
		{
			const FVector2D ShortBanner = Vqa1MeasureText(TEXT("REPLAY"), 13, VP);
			const FVector2D LongBanner = Vqa1MeasureText(LongestReplayBanner, 13, VP);
			const FVector2D BadgeSize = Vqa1MeasureText(WorstCameraBadge, 9, VP);
			const FVector2D ProSize = Vqa1MeasureText(StandardBeAProPill, 9, VP);
			const FVector2D SkipSize = Vqa1MeasureText(SkipPillText, 10, VP);
			const auto ShortLayout = AHurlingHUD::ComputeTopRightOverlayLayout(VP, BadgeSize, true, ProSize, true, ShortBanner, SkipSize);
			const auto LongLayout = AHurlingHUD::ComputeTopRightOverlayLayout(VP, BadgeSize, true, ProSize, true, LongBanner, SkipSize);
			TestTrue(FString::Printf(TEXT("V1 [%s]: replay banner backdrop widens with measured text width"), *ResTag),
				LongLayout.ReplayBannerRect.GetSize().X > ShortLayout.ReplayBannerRect.GetSize().X + 1.0);
		}

		// 1c. Pause modal controller guide lines (team play and Be a Pro).
		for (const bool bBeAPro : {false, true})
		{
			const TArray<FString>& Lines = bBeAPro ? BeAProGuideLines : TeamPlayGuideLines;
			TArray<FVector2D> Extents;
			for (const FString& Line : Lines)
			{
				Extents.Add(Vqa1MeasureText(Line, 11, VP));
			}
			const auto PauseLayout = AHurlingHUD::ComputePauseModalLayout(VP, bBeAPro, Extents);
			const TCHAR* ModeTag = bBeAPro ? TEXT("BeAPro") : TEXT("TeamPlay");

			TestTrue(FString::Printf(TEXT("V1 [%s] Pause %s: modal inside safe zone"), *ResTag, ModeTag),
				Vqa1RectContains(SafeZone, PauseLayout.ModalRect));
			TestTrue(FString::Printf(TEXT("V1 [%s] Pause %s: every guide line produced at least one rect"), *ResTag, ModeTag),
				PauseLayout.GuideLineRects.Num() >= Extents.Num());

			for (int32 I = 0; I < PauseLayout.GuideLineRects.Num(); ++I)
			{
				TestTrue(FString::Printf(TEXT("V1 [%s] Pause %s: guide line %d inside modal card"), *ResTag, ModeTag, I),
					Vqa1RectContains(PauseLayout.ModalRect, PauseLayout.GuideLineRects[I]));
				if (I > 0)
				{
					TestFalse(FString::Printf(TEXT("V1 [%s] Pause %s: guide line %d does not overlap previous line"), *ResTag, ModeTag, I),
						Vqa1RectsOverlap(PauseLayout.GuideLineRects[I - 1], PauseLayout.GuideLineRects[I]));
				}
			}
		}

		// 1d. Full-time Be a Pro rating card (worst-case stats and longest position name).
		{
			TArray<FVector2D> RatingExtents;
			for (int32 I = 0; I < WorstFullTimeRatingLines.Num(); ++I)
			{
				const int32 Pt = (I == 0) ? 18 : (I == WorstFullTimeRatingLines.Num() - 1 ? 10 : 11);
				RatingExtents.Add(Vqa1MeasureText(WorstFullTimeRatingLines[I], Pt, VP));
			}
			const auto RatingLayout = AHurlingHUD::ComputeFullTimeRatingLayout(VP, RatingExtents);

			TestTrue(FString::Printf(TEXT("V1 [%s] FullTime: outer modal inside safe zone"), *ResTag),
				Vqa1RectContains(SafeZone, RatingLayout.ModalRect));
			TestTrue(FString::Printf(TEXT("V1 [%s] FullTime: teal rating card inside outer modal"), *ResTag),
				Vqa1RectContains(RatingLayout.ModalRect, RatingLayout.RatingCardRect));
			TestTrue(FString::Printf(TEXT("V1 [%s] FullTime: every rating line produced at least one rect"), *ResTag),
				RatingLayout.RatingLineRects.Num() >= RatingExtents.Num());

			for (int32 I = 0; I < RatingLayout.RatingLineRects.Num(); ++I)
			{
				TestTrue(FString::Printf(TEXT("V1 [%s] FullTime: rating line %d inside teal rating card"), *ResTag, I),
					Vqa1RectContains(RatingLayout.RatingCardRect, RatingLayout.RatingLineRects[I]));
				if (I > 0)
				{
					TestFalse(FString::Printf(TEXT("V1 [%s] FullTime: rating line %d does not overlap previous line"), *ResTag, I),
						Vqa1RectsOverlap(RatingLayout.RatingLineRects[I - 1], RatingLayout.RatingLineRects[I]));
				}
			}
		}
	}

	return true;
}

// =============================================================================
// V2. Pro Angled closeness off the ball (~40 m separation in team play)
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindVQA1ProAngledOffBallTest, "HurlingGame.RF.NeonBlind.VQA1.ProAngledOffBallCloseness",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindVQA1ProAngledOffBallTest::RunTest(const FString&)
{
	using namespace HurlNeonBlindVQA1;

	FVqa1WorldRig Rig;
	if (!Vqa1AcquireRig(*this, Rig))
	{
		return false;
	}
	const FVqa1CameraRestoreGuard RestoreGuard(Rig);

	// Controlled hurler in team play ~40 m away from the loose sliotar.
	const FVector PlayerPos(-2000.0, 0.0, Vqa1PlayerZ);
	const FVector BallPos(2000.0, 400.0, BallRadius);
	const double SeparationM = FVector::Dist2D(PlayerPos, BallPos) / 100.0;
	AddInfo(FString::Printf(TEXT("[VQA1.V2] Pro Angled off-ball separation: %.1f m"), SeparationM));

	double ScreenHeights[Vqa1PresetCount] = {};
	for (int32 Preset = 0; Preset < Vqa1PresetCount; ++Preset)
	{
		Vqa1StageAndSettle(Rig, EHurlingCameraView::ProAngled, Preset, PlayerPos, BallPos, /*bPlayerHoldsBall=*/false);
		ScreenHeights[Preset] = Vqa1MeasurePlayerScreenHeight(Rig, PlayerPos);

		const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
		const float Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : Rig.CamMgr->ResolveViewportAspectRatio();
		FVector2D BallUV = FVector2D::ZeroVector;
		const bool bBallInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
			BallPos, POV.Location, POV.Rotation, POV.FOV, Aspect, BallUV);
		const bool bBallInFrame = bBallInFront
			&& BallUV.X >= 0.0 && BallUV.X <= 1.0
			&& BallUV.Y >= 0.0 && BallUV.Y <= 1.0;
		const bool bArrowShown = Rig.CamMgr->IsBallOffScreen();

		AddInfo(FString::Printf(TEXT("[VQA1.V2] Preset %d: player height %.2f%%, ballInFrame=%d (UV=%.2f,%.2f), arrow=%d"),
			Preset, ScreenHeights[Preset] * 100.0, bBallInFrame ? 1 : 0, BallUV.X, BallUV.Y, bArrowShown ? 1 : 0));

		TestTrue(FString::Printf(TEXT("V2 preset %d: ball is either inside the frame or the off-screen ball arrow is shown"), Preset),
			bBallInFrame || bArrowShown);
		if (bArrowShown)
		{
			TestTrue(FString::Printf(TEXT("V2 preset %d: off-screen ball arrow direction is unit length"), Preset),
				FMath::IsNearlyEqual(Rig.CamMgr->GetBallOffScreenDir().Size(), 1.0, 0.05));
		}
	}

	const double CloseToWide = ScreenHeights[0] / FMath::Max(ScreenHeights[Vqa1PresetCount - 1], 1e-6);
	TestTrue(FString::Printf(TEXT("V2: Very Close / Very Wide player height ratio %.2fx >= %.1fx"),
		CloseToWide, Vqa1CloseToWideMinRatio), CloseToWide >= Vqa1CloseToWideMinRatio);

	for (int32 Preset = 1; Preset < Vqa1PresetCount; ++Preset)
	{
		const double StepRatio = ScreenHeights[Preset - 1] / FMath::Max(ScreenHeights[Preset], 1e-6);
		TestTrue(FString::Printf(TEXT("V2: adjacent step %d -> %d player height ratio %.2fx >= %.1fx"),
			Preset - 1, Preset, StepRatio, Vqa1StepMinRatio), StepRatio >= Vqa1StepMinRatio);
	}

	return true;
}

// =============================================================================
// V3. Pro Angled Very Close near end lines and corners: goal-frame & net clearance
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindVQA1ProAngledGoalClearanceTest, "HurlingGame.RF.NeonBlind.VQA1.ProAngledGoalClearance",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindVQA1ProAngledGoalClearanceTest::RunTest(const FString&)
{
	using namespace HurlNeonBlindVQA1;

	FVqa1WorldRig Rig;
	if (!Vqa1AcquireRig(*this, Rig))
	{
		return false;
	}
	const FVqa1CameraRestoreGuard RestoreGuard(Rig);

	TArray<FVqa1GoalSegment> AllGoalSegments;
	Vqa1BuildGoalSegments(-1.0, AllGoalSegments);
	Vqa1BuildGoalSegments(+1.0, AllGoalSegments);

	struct FGoalProbe
	{
		const TCHAR* Label;
		FVector PlayerPos;
	};

	TArray<FGoalProbe> Probes;
	for (const double End : {-1.0, +1.0})
	{
		// Probes directly in front of the goal mouth and just outside the -Y post so the Very Close
		// Pro Angled diagonal ray crosses the goal-net ball-collision box (reproducing the 30e103e
		// occlusion-sweep snap onto the net/posts) as well as end-line, post, and corner probes.
		Probes.Add({End > 0.0 ? TEXT("+X goalmouth tight centre") : TEXT("-X goalmouth tight centre"),
			FVector(End * (GoalLine - 40.0), 0.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X goalmouth tight -Y") : TEXT("-X goalmouth tight -Y"),
			FVector(End * (GoalLine - 50.0), -180.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X goalmouth tight +Y") : TEXT("-X goalmouth tight +Y"),
			FVector(End * (GoalLine - 50.0), 150.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X outside -Y post net sweep") : TEXT("-X outside -Y post net sweep"),
			FVector(End * (GoalLine - 40.0), -(PostOffset + 60.0), Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X goalmouth 80cm") : TEXT("-X goalmouth 80cm"),
			FVector(End * (GoalLine - 80.0), -120.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X goalmouth centre") : TEXT("-X goalmouth centre"),
			FVector(End * (GoalLine - 150.0), 0.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X near left post") : TEXT("-X near left post"),
			FVector(End * (GoalLine - 150.0), -PostOffset, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X near right post") : TEXT("-X near right post"),
			FVector(End * (GoalLine - 150.0), PostOffset, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X endline wide -Y") : TEXT("-X endline wide -Y"),
			FVector(End * (GoalLine - 200.0), -800.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X endline wide +Y") : TEXT("-X endline wide +Y"),
			FVector(End * (GoalLine - 200.0), 800.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X diagonal post line") : TEXT("-X diagonal post line"),
			FVector(End * (GoalLine - 450.0), -300.0, Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X corner -Y") : TEXT("-X corner -Y"),
			FVector(End * (GoalLine - 200.0), -(Touchline - 250.0), Vqa1PlayerZ)});
		Probes.Add({End > 0.0 ? TEXT("+X corner +Y") : TEXT("-X corner +Y"),
			FVector(End * (GoalLine - 200.0), (Touchline - 250.0), Vqa1PlayerZ)});
	}

	for (const FGoalProbe& Probe : Probes)
	{
		const FVector BallPos = Probe.PlayerPos + FVector(38.0, 16.0, 12.0);
		Vqa1StageAndSettle(Rig, EHurlingCameraView::ProAngled, /*Preset=*/0, Probe.PlayerPos, BallPos, /*bPlayerHoldsBall=*/true);

		const FVector Lens = Rig.CamMgr->GetCameraCacheView().Location;
		const FVector PlayerCentre = Probe.PlayerPos;
		const double LensPlanarDistCm = FVector::Dist2D(Lens, PlayerCentre);

		// 1. Lens must not be pulled onto the goal-net ball-collision volume by an occlusion snap.
		TestTrue(FString::Printf(TEXT("V3 [%s]: lens keeps framing distance %.0f cm >= %.0f cm (no net-collision snap)"),
			Probe.Label, LensPlanarDistCm, Vqa1ProAngledVeryCloseMinDistCm),
			LensPlanarDistCm >= Vqa1ProAngledVeryCloseMinDistCm);

		// 2. Lens outside both goal net volumes.
		TestFalse(FString::Printf(TEXT("V3 [%s]: lens outside -X goal net volume (lens=%.0f,%.0f,%.0f)"),
			Probe.Label, Lens.X, Lens.Y, Lens.Z), Vqa1IsPointInsideGoalNetVolume(Lens, -1.0));
		TestFalse(FString::Printf(TEXT("V3 [%s]: lens outside +X goal net volume (lens=%.0f,%.0f,%.0f)"),
			Probe.Label, Lens.X, Lens.Y, Lens.Z), Vqa1IsPointInsideGoalNetVolume(Lens, +1.0));

		// 3. Lens outside every post/crossbar volume and sightline to player's centre unobstructed by any post or crossbar.
		for (const FVqa1GoalSegment& Seg : AllGoalSegments)
		{
			const double LensDist = Vqa1PointToSegmentDist(Lens, Seg.A, Seg.B);
			TestTrue(FString::Printf(TEXT("V3 [%s]: lens clear of %s (dist=%.1f cm > %.1f cm)"),
				Probe.Label, Seg.Name, LensDist, Seg.RadiusCm), LensDist > Seg.RadiusCm);

			const double SightDist = FMath::Sqrt(Vqa1SegmentToSegmentDistSq(Lens, PlayerCentre, Seg.A, Seg.B));
			TestTrue(FString::Printf(TEXT("V3 [%s]: sightline to player centre clear of %s (dist=%.1f cm > %.1f cm)"),
				Probe.Label, Seg.Name, SightDist, Vqa1SightlinePostClearanceCm),
				SightDist > Vqa1SightlinePostClearanceCm);
		}
	}

	return true;
}

// =============================================================================
// V4. Referee jersey material base colour (linear luminance <= 0.05) & white trim
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindVQA1RefereeKitTest, "HurlingGame.RF.NeonBlind.VQA1.RefereeKitColour",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindVQA1RefereeKitTest::RunTest(const FString&)
{
	using namespace HurlNeonBlindVQA1;

	UWorld* World = Vqa1FindGameWorld();
	if (!TestNotNull(TEXT("V4: active game world available"), World))
	{
		return false;
	}

	AHurlingSidelineCast* CastActor = nullptr;
	for (TActorIterator<AHurlingSidelineCast> It(World); It; ++It)
	{
		CastActor = *It;
		break;
	}
	if (!TestNotNull(TEXT("V4: AHurlingSidelineCast present in world"), CastActor))
	{
		return false;
	}

	USkeletalMeshComponent* RefBody = Cast<USkeletalMeshComponent>(CastActor->GetRefereeBody());
	if (!TestNotNull(TEXT("V4: referee body is a USkeletalMeshComponent"), RefBody))
	{
		return false;
	}

	const TArray<FName> SlotNames = RefBody->GetMaterialSlotNames();
	bool bCheckedJersey = false;
	bool bCheckedTrim = false;
	bool bCheckedJerseyFuzz = false;

	for (int32 SlotIdx = 0; SlotIdx < SlotNames.Num(); ++SlotIdx)
	{
		const FString Slot = SlotNames[SlotIdx].ToString();
		const bool bIsJersey = Slot.Equals(TEXT("Jersey"), ESearchCase::IgnoreCase);
		const bool bIsShorts = Slot.Equals(TEXT("Shorts"), ESearchCase::IgnoreCase);
		const bool bIsSocks = Slot.Equals(TEXT("Socks"), ESearchCase::IgnoreCase);
		const bool bIsTrim = Slot.StartsWith(TEXT("JerseyTrim"), ESearchCase::IgnoreCase);
		if (!bIsJersey && !bIsShorts && !bIsSocks && !bIsTrim)
		{
			continue;
		}

		UMaterialInterface* Mat = RefBody->GetMaterial(SlotIdx);
		if (!TestNotNull(FString::Printf(TEXT("V4: referee slot '%s' has a valid material"), *Slot), Mat))
		{
			continue;
		}

		// Check ClothFuzz / sheen scalar parameter on every cloth slot (Jersey, JerseyTrim, Shorts, Socks):
		// default ~0.76 fuzz washes the black kit out to medium/light grey.
		TArray<FMaterialParameterInfo> ScalarInfos;
		TArray<FGuid> ScalarIds;
		Mat->GetAllScalarParameterInfo(ScalarInfos, ScalarIds);
		for (const FMaterialParameterInfo& SInfo : ScalarInfos)
		{
			const FString SName = SInfo.Name.ToString();
			if (SName.Contains(TEXT("Fuzz"), ESearchCase::IgnoreCase)
				|| SName.Contains(TEXT("Sheen"), ESearchCase::IgnoreCase))
			{
				float FuzzVal = 1.f;
				if (Mat->GetScalarParameterValue(SInfo, FuzzVal))
				{
					AddInfo(FString::Printf(TEXT("[VQA1.V4] Slot '%s' scalar '%s' = %.3f"), *Slot, *SName, FuzzVal));
					TestTrue(FString::Printf(TEXT("V4: referee '%s' scalar '%s' %.3f <= %.2f"),
						*Slot, *SName, FuzzVal, Vqa1RefereeMaxClothFuzz),
						FuzzVal <= Vqa1RefereeMaxClothFuzz);
					if (bIsJersey)
					{
						bCheckedJerseyFuzz = true;
					}
				}
			}
		}

		TArray<FMaterialParameterInfo> VecInfos;
		TArray<FGuid> VecIds;
		Mat->GetAllVectorParameterInfo(VecInfos, VecIds);

		if (bIsJersey || bIsShorts || bIsSocks)
		{
			int32 BaseParamsChecked = 0;
			for (const FMaterialParameterInfo& Info : VecInfos)
			{
				const FString ParamName = Info.Name.ToString();
				FLinearColor Value = FLinearColor::White;
				if (!Mat->GetVectorParameterValue(Info, Value))
				{
					continue;
				}
				if (Vqa1IsBaseColourParamName(ParamName))
				{
					const double Lum = Vqa1LinearLuminance(Value);
					AddInfo(FString::Printf(TEXT("[VQA1.V4] Slot '%s' param '%s' = (%.4f, %.4f, %.4f) lum=%.4f"),
						*Slot, *ParamName, Value.R, Value.G, Value.B, Lum));
					TestTrue(FString::Printf(TEXT("V4: referee '%s' parameter '%s' linear luminance %.4f <= %.2f"),
						*Slot, *ParamName, Lum, Vqa1RefereeBlackMaxLinearLum),
						Lum <= Vqa1RefereeBlackMaxLinearLum);
					++BaseParamsChecked;
				}
				else if (ParamName.Contains(TEXT("Trim"), ESearchCase::IgnoreCase))
				{
					const double Lum = Vqa1LinearLuminance(Value);
					const double Chroma = Vqa1LinearChroma(Value);
					TestTrue(FString::Printf(TEXT("V4: referee '%s' trim parameter '%s' is white (lum=%.3f >= %.2f, chroma=%.3f <= %.2f)"),
						*Slot, *ParamName, Lum, Vqa1RefereeWhiteMinLinearLum, Chroma, Vqa1RefereeWhiteMaxChroma),
						Lum >= Vqa1RefereeWhiteMinLinearLum && Chroma <= Vqa1RefereeWhiteMaxChroma);
					bCheckedTrim = true;
				}
			}
			TestTrue(FString::Printf(TEXT("V4: referee '%s' material exposes at least one base-colour vector parameter"), *Slot),
				BaseParamsChecked > 0);
			if (bIsJersey)
			{
				bCheckedJersey = BaseParamsChecked > 0;
			}
		}
		else if (bIsTrim)
		{
			int32 TrimParamsChecked = 0;
			for (const FMaterialParameterInfo& Info : VecInfos)
			{
				const FString ParamName = Info.Name.ToString();
				FLinearColor Value = FLinearColor::Black;
				if (!Mat->GetVectorParameterValue(Info, Value))
				{
					continue;
				}
				if (ParamName.Contains(TEXT("Color"), ESearchCase::IgnoreCase)
					|| ParamName.Contains(TEXT("Colour"), ESearchCase::IgnoreCase)
					|| ParamName.Contains(TEXT("Base"), ESearchCase::IgnoreCase)
					|| ParamName.Contains(TEXT("Trim"), ESearchCase::IgnoreCase)
					|| ParamName.Contains(TEXT("Tint"), ESearchCase::IgnoreCase))
				{
					const double Lum = Vqa1LinearLuminance(Value);
					const double Chroma = Vqa1LinearChroma(Value);
					AddInfo(FString::Printf(TEXT("[VQA1.V4] Trim slot '%s' param '%s' = (%.4f, %.4f, %.4f) lum=%.4f chroma=%.4f"),
						*Slot, *ParamName, Value.R, Value.G, Value.B, Lum, Chroma));
					TestTrue(FString::Printf(TEXT("V4: referee trim slot '%s' param '%s' is white (lum=%.3f >= %.2f, chroma=%.3f <= %.2f)"),
						*Slot, *ParamName, Lum, Vqa1RefereeWhiteMinLinearLum, Chroma, Vqa1RefereeWhiteMaxChroma),
						Lum >= Vqa1RefereeWhiteMinLinearLum && Chroma <= Vqa1RefereeWhiteMaxChroma);
					++TrimParamsChecked;
				}
			}
			bCheckedTrim = bCheckedTrim || (TrimParamsChecked > 0);
		}
	}

	TestTrue(TEXT("V4: verified referee Jersey slot base colour"), bCheckedJersey);
	TestTrue(TEXT("V4: verified referee Jersey slot ClothFuzz/sheen <= 0.10"), bCheckedJerseyFuzz);
	TestTrue(TEXT("V4: verified referee white trim"), bCheckedTrim);
	return true;
}

// =============================================================================
// V5a. Camera badge while HurlDeadBallCameraRig owns the view
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindVQA1DeadBallBadgeTest, "HurlingGame.RF.NeonBlind.VQA1.DeadBallCameraBadge",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindVQA1DeadBallBadgeTest::RunTest(const FString&)
{
	using namespace HurlNeonBlindVQA1;

	FVqa1WorldRig Rig;
	if (!Vqa1AcquireRig(*this, Rig))
	{
		return false;
	}
	const FVqa1CameraRestoreGuard RestoreGuard(Rig);

	AHurlDeadBallCameraRig* DeadBallRig = Rig.CamMgr->GetOrCreateDeadBallRig();
	if (!TestNotNull(TEXT("V5a: AHurlDeadBallCameraRig created"), DeadBallRig))
	{
		return false;
	}
	DeadBallRig->EnsureCamerasSpawned();

	const FVector Spot(2500.0, 0.0, Vqa1PlayerZ);
	Vqa1PlacePlayer(*Rig.PlayerA, Spot);
	Rig.PC->SelectHurler(*Rig.PlayerA, false);

	const EHurlingCameraView UserViews[] = {
		EHurlingCameraView::Broadcast,
		EHurlingCameraView::EndToEnd,
		EHurlingCameraView::ProAngled,
		EHurlingCameraView::BeAPro,
	};
	const HurlingMatch::ERestart Restarts[] = {
		HurlingMatch::ERestart::Free,
		HurlingMatch::ERestart::SixtyFive,
		HurlingMatch::ERestart::Sideline,
		HurlingMatch::ERestart::Penalty,
	};

	for (const EHurlingCameraView View : UserViews)
	{
		Rig.PC->SetCameraView(View);
		const FString UserCameraName(AHurlingPracticeController::GetCameraViewName(View));

		// In live play (dead-ball rig inactive), badge shows the user camera name.
		Rig.PC->SetViewTarget(Rig.PlayerA);
		TestFalse(TEXT("V5a: dead-ball rig does not own view during live play"),
			DeadBallRig->IsActiveDeadBallCamera(Rig.PC->GetViewTarget()));
		const FString LiveBadge = AHurlingHUD::ResolveCameraBadgeText(*Rig.PC);
		TestTrue(FString::Printf(TEXT("V5a [%s]: live badge '%s' shows user camera name"), *UserCameraName, *LiveBadge),
			LiveBadge.Contains(UserCameraName, ESearchCase::IgnoreCase));

		// While the dead-ball rig owns the view, badge must NOT claim the user camera name.
		for (const HurlingMatch::ERestart Restart : Restarts)
		{
			ACineCameraActor* CineCam = DeadBallRig->ActivateForRestart(Rig.PC, Restart, Rig.PlayerA, Spot, 1.0);
			if (!TestNotNull(TEXT("V5a: dead-ball rig activated cine camera"), CineCam))
			{
				continue;
			}
			TestTrue(TEXT("V5a: dead-ball rig owns view target"),
				DeadBallRig->IsActiveDeadBallCamera(Rig.PC->GetViewTarget()));

			const FString DeadBallBadge = AHurlingHUD::ResolveCameraBadgeText(*Rig.PC);
			TestFalse(FString::Printf(TEXT("V5a [%s]: dead-ball badge '%s' does not claim user camera"),
				*UserCameraName, *DeadBallBadge),
				DeadBallBadge.Contains(UserCameraName, ESearchCase::IgnoreCase));
			TestTrue(FString::Printf(TEXT("V5a [%s]: dead-ball badge '%s' is hidden or shows SET PIECE"),
				*UserCameraName, *DeadBallBadge),
				DeadBallBadge.IsEmpty() || DeadBallBadge.Contains(TEXT("SET PIECE"), ESearchCase::IgnoreCase));
		}

		// Restore back to live target before next iteration.
		DeadBallRig->BlendBackToBroadcast(Rig.PC, Rig.PlayerA, 0.f);
		Rig.PC->SetViewTarget(Rig.PlayerA);
	}

	return true;
}

// =============================================================================
// V5b. End-to-End High pitch [-38, -32] deg + closeness & stadium-clearance bars
// =============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindVQA1EndToEndHighTest, "HurlingGame.RF.NeonBlind.VQA1.EndToEndHighPitchAndBars",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindVQA1EndToEndHighTest::RunTest(const FString&)
{
	using namespace HurlNeonBlindVQA1;

	// 1. Tuning asset / CDO preset pitch check (EndToEndPresets[4] == High).
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const FHurlCameraClosenessPreset& HighPreset = Tuning.GetClosenessPreset(EHurlingCameraView::EndToEnd, Vqa1PresetCount - 1);
	AddInfo(FString::Printf(TEXT("[VQA1.V5b] EndToEnd High preset '%s': dist=%.0f cm, height=%.0f cm, fov=%.1f deg, pitch=%.1f deg"),
		*HighPreset.Name, HighPreset.DistanceCm, HighPreset.HeightCm, HighPreset.FovDeg, HighPreset.PitchDeg));
	TestTrue(FString::Printf(TEXT("V5b: EndToEnd High preset pitch %.1f deg inside [%.0f, %.0f] deg"),
		HighPreset.PitchDeg, Vqa1EndToEndHighMinPitchDeg, Vqa1EndToEndHighMaxPitchDeg),
		HighPreset.PitchDeg >= Vqa1EndToEndHighMinPitchDeg && HighPreset.PitchDeg <= Vqa1EndToEndHighMaxPitchDeg);

	FVqa1WorldRig Rig;
	if (!Vqa1AcquireRig(*this, Rig))
	{
		return false;
	}
	const FVqa1CameraRestoreGuard RestoreGuard(Rig);

	// 2. Closeness bars across all 5 End-to-End presets at centre spot + live High pitch check.
	const FVector CentrePos(0.0, 0.0, Vqa1PlayerZ);
	const FVector CentreBall = CentrePos + FVector(38.0, 16.0, 12.0);
	double ScreenHeights[Vqa1PresetCount] = {};
	double Distances[Vqa1PresetCount] = {};
	double Heights[Vqa1PresetCount] = {};

	for (int32 Preset = 0; Preset < Vqa1PresetCount; ++Preset)
	{
		Vqa1StageAndSettle(Rig, EHurlingCameraView::EndToEnd, Preset, CentrePos, CentreBall, /*bPlayerHoldsBall=*/true);
		const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
		ScreenHeights[Preset] = Vqa1MeasurePlayerScreenHeight(Rig, CentrePos);
		Distances[Preset] = FVector::Dist2D(POV.Location, CentrePos);
		Heights[Preset] = POV.Location.Z;

		if (Preset == Vqa1PresetCount - 1)
		{
			AddInfo(FString::Printf(TEXT("[VQA1.V5b] EndToEnd High settled live POV: dist=%.1f m, height=%.1f m, pitch=%.1f deg"),
				Distances[Preset] / 100.0, Heights[Preset] / 100.0, POV.Rotation.Pitch));
			TestTrue(FString::Printf(TEXT("V5b: EndToEnd High live settled pitch %.1f deg inside [%.0f, %.0f] deg"),
				POV.Rotation.Pitch, Vqa1EndToEndHighMinPitchDeg, Vqa1EndToEndHighMaxPitchDeg),
				POV.Rotation.Pitch >= Vqa1EndToEndHighMinPitchDeg && POV.Rotation.Pitch <= Vqa1EndToEndHighMaxPitchDeg);
		}
	}

	const double CloseToWide = ScreenHeights[0] / FMath::Max(ScreenHeights[Vqa1PresetCount - 1], 1e-6);
	TestTrue(FString::Printf(TEXT("V5b: End-to-End Very Close / High player height ratio %.2fx >= %.1fx"),
		CloseToWide, Vqa1CloseToWideMinRatio), CloseToWide >= Vqa1CloseToWideMinRatio);

	for (int32 Preset = 1; Preset < Vqa1PresetCount; ++Preset)
	{
		const double StepRatio = ScreenHeights[Preset - 1] / FMath::Max(ScreenHeights[Preset], 1e-6);
		TestTrue(FString::Printf(TEXT("V5b: End-to-End step %d -> %d player height ratio %.2fx >= %.1fx"),
			Preset - 1, Preset, StepRatio, Vqa1StepMinRatio), StepRatio >= Vqa1StepMinRatio);
		TestTrue(FString::Printf(TEXT("V5b: End-to-End step %d -> %d increases distance (%.0f -> %.0f cm) and does not lower lens (%.0f -> %.0f cm)"),
			Preset - 1, Preset, Distances[Preset - 1], Distances[Preset], Heights[Preset - 1], Heights[Preset]),
			Distances[Preset] > Distances[Preset - 1] && Heights[Preset] >= Heights[Preset - 1] - 1.0);
	}

	// 3. End-to-End stadium-clearance bars near both ends & corners (presets 0, 2, 4).
	FVqa1StadiumBounds Stadium;
	if (!Vqa1ReadStadiumBounds(*this, Stadium))
	{
		return false;
	}

	const double Attack = Rig.PlayerA->AttackEnd() >= 0.f ? 1.0 : -1.0;
	const FVector ClearanceSpots[] = {
		FVector(-Attack * (GoalLine - 2000.0), 0.0, Vqa1PlayerZ),
		FVector(-Attack * (GoalLine - 400.0), 0.0, Vqa1PlayerZ),
		FVector(-Attack * (GoalLine - 400.0), -(Touchline - 400.0), Vqa1PlayerZ),
		FVector(-Attack * (GoalLine - 400.0), (Touchline - 400.0), Vqa1PlayerZ),
		FVector(Attack * (GoalLine - 400.0), 0.0, Vqa1PlayerZ),
		FVector(0.0, 0.0, Vqa1PlayerZ),
	};

	for (const int32 Preset : {0, 2, Vqa1PresetCount - 1})
	{
		for (const FVector& Spot : ClearanceSpots)
		{
			const FVector BallSpot = Spot + FVector(38.0, 16.0, 12.0);
			Vqa1StageAndSettle(Rig, EHurlingCameraView::EndToEnd, Preset, Spot, BallSpot, /*bPlayerHoldsBall=*/true, 60);
			const FVector Lens = Rig.CamMgr->GetCameraCacheView().Location;
			const FString Violation = Vqa1StadiumViolation(Stadium, Lens, Spot);
			TestTrue(FString::Printf(TEXT("V5b: End-to-End preset %d at (%.0f, %.0f) clears stadium (%s)"),
				Preset, Spot.X, Spot.Y, Violation.IsEmpty() ? TEXT("ok") : *Violation),
				Violation.IsEmpty());
		}
	}

	return true;
}

// =============================================================================
// V6. Keeper puck-out stance (human & AI keeper holding ball + 0.5 s post-release;
//     off-ball defending still uses keeper stance) — driven on real frames via
//     IAutomationLatentCommand so hurlers, Pose Search and ball release tick live.
// =============================================================================
namespace HurlNeonBlindVQA1
{
	constexpr double Vqa1KeeperPelvisTolCm = 8.0;
	constexpr double Vqa1KeeperCarryHandTolCm = 15.0;
	constexpr double Vqa1KeeperBaselineSettleSec = 0.30;
	constexpr double Vqa1KeeperHoldSettleSec = 0.45;
	constexpr double Vqa1KeeperHoldTransitionMaxSec = 0.75;
	constexpr double Vqa1KeeperDefendSettleSec = 0.50;
	constexpr double Vqa1KeeperReleaseTimeoutSec = 4.0;
	constexpr double Vqa1KeeperWallBudgetSec = 30.0;

	double Vqa1MeasurePelvisHeightAboveFeetCm(const AHurlingPlayer& Player)
	{
		const USkeletalMeshComponent* Mesh = Player.GetMesh();
		if (!Mesh)
		{
			return -1.0;
		}
		const double FeetZ = Player.GetActorLocation().Z - CapsuleHalfHeight;
		return Mesh->GetSocketLocation(FName(TEXT("pelvis"))).Z - FeetZ;
	}

	double Vqa1MeasureCarryHandAbovePelvisCm(const AHurlingPlayer& Player)
	{
		const USkeletalMeshComponent* Mesh = Player.GetMesh();
		if (!Mesh)
		{
			return 0.0;
		}
		return Mesh->GetSocketLocation(FName(TEXT("hand_l"))).Z
			- Mesh->GetSocketLocation(FName(TEXT("pelvis"))).Z;
	}

	void Vqa1AssertKeeperNotCrouching(
		FAutomationTestBase& Test,
		const AHurlingPlayer& Keeper,
		const UHurlerAnimInstance& Anim,
		double OutfieldIdlePelvisCm,
		const TCHAR* PhaseLabel)
	{
		FString DbName;
		FString AnimName;
		float SearchCost = 0.f;
		bool bPivotWindow = false;
		bool bSelectedPivotDB = false;
		const bool bHasTelemetry = Anim.GetPoseSearchTelemetry(DbName, AnimName, SearchCost, bPivotWindow, bSelectedPivotDB);

		if (Anim.IsNativePoseSearchGraph())
		{
			Test.TestTrue(FString::Printf(TEXT("V6 [%s]: Pose Search telemetry available"), PhaseLabel), bHasTelemetry);
			Test.TestFalse(FString::Printf(TEXT("V6 [%s]: Pose Search DB '%s' is not the keeper crouch set"), PhaseLabel, *DbName),
				DbName.Contains(TEXT("Keeper"), ESearchCase::IgnoreCase));
			const bool bIsCrouchClip = AnimName.Contains(TEXT("Crouch"), ESearchCase::IgnoreCase)
				&& !AnimName.Contains(TEXT("Crouch_to_Stand"), ESearchCase::IgnoreCase);
			Test.TestFalse(FString::Printf(TEXT("V6 [%s]: selected anim '%s' is not a crouch clip"), PhaseLabel, *AnimName),
				bIsCrouchClip);
		}
		else
		{
			Test.TestFalse(FString::Printf(TEXT("V6 [%s]: legacy anim input does not request keeper crouch stance"), PhaseLabel),
				Anim.GetInput().bKeeper);
		}

		const double KeeperPelvisCm = Vqa1MeasurePelvisHeightAboveFeetCm(Keeper);
		const double MinStandingPelvisCm = OutfieldIdlePelvisCm - Vqa1KeeperPelvisTolCm;
		Test.AddInfo(FString::Printf(TEXT("[VQA1.V6] %s: DB='%s' Anim='%s' Pelvis=%.1f cm (outfield idle=%.1f cm, min=%.1f cm)"),
			PhaseLabel, *DbName, *AnimName, KeeperPelvisCm, OutfieldIdlePelvisCm, MinStandingPelvisCm));
		Test.TestTrue(FString::Printf(TEXT("V6 [%s]: pelvis height %.1f cm is not more than %.0f cm below standing outfield idle %.1f cm"),
			PhaseLabel, KeeperPelvisCm, Vqa1KeeperPelvisTolCm, OutfieldIdlePelvisCm),
			KeeperPelvisCm >= MinStandingPelvisCm);
	}

	class FVqa1KeeperPuckOutCommand final : public IAutomationLatentCommand
	{
	public:
		FVqa1KeeperPuckOutCommand(
			FAutomationTestBase& InTest,
			const FVqa1WorldRig& InRig,
			AHurlingPlayer& InHomeKeeper,
			AHurlingPlayer& InAwayKeeper,
			AHurlingPlayer& InOutfieldRef,
			AHurlingPlayer& InAwayOutfield)
			: Test(InTest)
			, World(InRig.World)
			, Mode(InRig.Mode)
			, PC(InRig.PC)
			, CamMgr(InRig.CamMgr)
			, Ball(InRig.Ball)
			, HomeKeeper(&InHomeKeeper)
			, AwayKeeper(&InAwayKeeper)
			, OutfieldRef(&InOutfieldRef)
			, AwayOutfield(&InAwayOutfield)
			, SavedPawn(InRig.PC ? Cast<AHurlingPlayer>(InRig.PC->GetPawn()) : nullptr)
			, SavedView(InRig.PC ? InRig.PC->GetCameraView() : EHurlingCameraView::Broadcast)
			, SavedViewTarget(InRig.PC ? InRig.PC->GetViewTarget() : nullptr)
			, WallDeadlineSec(FPlatformTime::Seconds() + Vqa1KeeperWallBudgetSec)
		{
			if (InRig.PC)
			{
				SavedViews = UHurlCameraUserSettings::GetCycle(true);
				for (const EHurlingCameraView View : SavedViews)
				{
					SavedPresets.Add(InRig.PC->GetCameraCloseness(View));
				}
			}
		}

		~FVqa1KeeperPuckOutCommand() override
		{
			if (AHurlingPracticeController* Ctrl = PC.Get())
			{
				for (int32 I = 0; I < SavedViews.Num(); ++I)
				{
					Ctrl->SetCameraCloseness(SavedViews[I], SavedPresets[I]);
				}
				Ctrl->SetCameraView(SavedView);
				if (AHurlingPlayer* OrigPawn = SavedPawn.Get())
				{
					Ctrl->SelectHurler(*OrigPawn, false);
				}
				if (AActor* OrigVT = SavedViewTarget.Get())
				{
					Ctrl->SetViewTarget(OrigVT);
				}
			}
			if (AHurlPlayerCameraManager* Mgr = CamMgr.Get())
			{
				Mgr->ResetCameraRig();
			}
		}

		virtual bool Update() override
		{
			if (FPlatformTime::Seconds() > WallDeadlineSec)
			{
				Test.AddError(TEXT("V6: KeeperPuckOutStance timed out waiting for real frames."));
				return true;
			}
			UWorld* W = World.Get();
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Ctrl = PC.Get();
			AHurlingSliotar* Sliotar = Ball.Get();
			AHurlingPlayer* HomeK = HomeKeeper.Get();
			AHurlingPlayer* AwayK = AwayKeeper.Get();
			AHurlingPlayer* OutRef = OutfieldRef.Get();
			AHurlingPlayer* AwayOut = AwayOutfield.Get();
			if (!W || !M || !Ctrl || !Sliotar || !HomeK || !AwayK || !OutRef || !AwayOut)
			{
				Test.AddError(TEXT("V6: required world/match actors became invalid mid-test."));
				return true;
			}

			const double Now = W->GetTimeSeconds();
			AHurlingPlayer* ActiveKeeper = (CaseIdx == 0) ? HomeK : AwayK;
			AHurlingPlayer* OpposingAttacker = (CaseIdx == 0) ? AwayOut : OutRef;
			const TCHAR* CaseLabel = (CaseIdx == 0) ? TEXT("HumanKeeper") : TEXT("AIKeeper");

			switch (Stage)
			{
			case EStage::EnsureLiveMatch:
			{
				if (M->GetMatchRestart() != HurlingMatch::ERestart::None)
				{
					M->TakePendingMatchRestartForTest(*Ctrl);
					return false;
				}
				if (M->IsPlayStopped())
				{
					return false;
				}
				const FVector RefSpot(0.0, 0.0, Vqa1PlayerZ);
				Vqa1PlacePlayer(*OutRef, RefSpot);
				Ctrl->SelectHurler(*OutRef, false);
				OutRef->LoseSliotar();
				Sliotar->PlaceLoose(FVector(0.0, 1800.0, BallRadius));
				StageStartSec = Now;
				Stage = EStage::WaitOutfieldIdle;
				return false;
			}
			case EStage::WaitOutfieldIdle:
			{
				Vqa1PlacePlayer(*OutRef, FVector(0.0, 0.0, Vqa1PlayerZ));
				if (Now - StageStartSec < Vqa1KeeperBaselineSettleSec)
				{
					return false;
				}
				OutfieldIdlePelvisCm = Vqa1MeasurePelvisHeightAboveFeetCm(*OutRef);
				Test.TestTrue(FString::Printf(TEXT("V6: valid standing outfield idle pelvis height (%.1f cm)"), OutfieldIdlePelvisCm),
					OutfieldIdlePelvisCm > 60.0 && OutfieldIdlePelvisCm < 130.0);
				Sliotar->GiveTo(*OutRef);
				StageStartSec = Now;
				Stage = EStage::WaitOutfieldCarry;
				return false;
			}
			case EStage::WaitOutfieldCarry:
			{
				Vqa1PlacePlayer(*OutRef, FVector(0.0, 0.0, Vqa1PlayerZ));
				if (Now - StageStartSec < Vqa1KeeperBaselineSettleSec)
				{
					return false;
				}
				Test.TestTrue(TEXT("V6: outfield reference holds sliotar before measuring carry baseline"),
					OutRef->HasSliotar() && Sliotar->GetCarrier() == OutRef);
				OutfieldCarryHandAbovePelvisCm = Vqa1MeasureCarryHandAbovePelvisCm(*OutRef);
				OutRef->LoseSliotar();
				CaseIdx = 0;
				Stage = EStage::TriggerRealPuckOut;
				return false;
			}
			case EStage::TriggerRealPuckOut:
			{
				if (M->GetMatchRestart() != HurlingMatch::ERestart::None)
				{
					M->TakePendingMatchRestartForTest(*Ctrl);
					return false;
				}
				if (M->IsPlayStopped())
				{
					return false;
				}
				// Stage a genuine puck-out restart via a wide across the keeper's own end line
				// (touched last by the opposing side), then take the restart so the match makes
				// the keeper the real set-piece taker standing on his puck-out spot.
				const double Attack = ActiveKeeper->AttackEnd() >= 0.0 ? 1.0 : -1.0;
				const double OwnEnd = -Attack;
				CurrentTargetUpfield = FVector(Attack * 2000.0, 0.0, Vqa1PlayerZ);
				Sliotar->PlaceLoose(FVector(OwnEnd * (GoalLine - 100.0), 900.0, 120.0));
				Sliotar->MarkTouch(*OpposingAttacker);
				M->ObserveMatchBall(
					FVector(OwnEnd * (GoalLine - 30.0), 900.0, 120.0),
					FVector(OwnEnd * (GoalLine + 30.0), 900.0, 110.0));
				Test.TestTrue(FString::Printf(TEXT("V6 [%s]: wide queues real PuckOut restart"), CaseLabel),
					M->GetMatchRestart() == HurlingMatch::ERestart::PuckOut);
				M->TakePendingMatchRestartForTest(*Ctrl);
				bForcedReleaseSent = false;
				StageStartSec = Now;
				Stage = EStage::WaitKeeperPuckOutHold;
				return false;
			}
			case EStage::WaitKeeperPuckOutHold:
			{
				if (M->GetReadySetPiece() != HurlingMatch::ERestart::PuckOut || !M->IsSetPieceTaker(*ActiveKeeper))
				{
					if (Now - StageStartSec < 2.0)
					{
						return false;
					}
					Test.AddError(FString::Printf(TEXT("V6 [%s]: keeper never became PuckOut set-piece taker"), CaseLabel));
					return AdvanceKeeperOrDefend();
				}
				const double HoldElapsed = Now - StageStartSec;
				if (HoldElapsed < Vqa1KeeperHoldSettleSec)
				{
					return false;
				}
				if (HoldElapsed < Vqa1KeeperHoldTransitionMaxSec && ActiveKeeper->HasSliotar())
				{
					if (const USkeletalMeshComponent* WaitMesh = ActiveKeeper->GetMesh())
					{
						if (const auto* WaitAnim = Cast<UHurlerAnimInstance>(WaitMesh->GetAnimInstance()))
						{
							if (WaitAnim->GetLastSelectedAnimName().Contains(TEXT("Crouch_to_Stand"), ESearchCase::IgnoreCase))
							{
								return false;
							}
						}
					}
				}

				// Assert the keeper genuinely holds the ball as the active PuckOut taker before sampling.
				const bool bHoldsBall = ActiveKeeper->HasSliotar()
					&& Sliotar->GetCarrier() == ActiveKeeper
					&& M->IsSetPieceTaker(*ActiveKeeper)
					&& M->GetReadySetPiece() == HurlingMatch::ERestart::PuckOut;
				if (!Test.TestTrue(FString::Printf(TEXT("V6 [%s]: keeper holds sliotar as active PuckOut taker before sampling"), CaseLabel),
					bHoldsBall))
				{
					return AdvanceKeeperOrDefend();
				}
				if (CaseIdx == 0)
				{
					Test.TestTrue(TEXT("V6 [HumanKeeper]: human controller possesses HomeKeeper for puck-out"),
						Ctrl->GetPawn() == ActiveKeeper);
				}

				USkeletalMeshComponent* KeeperMesh = ActiveKeeper->GetMesh();
				UHurlerAnimInstance* KeeperAnim = KeeperMesh ? Cast<UHurlerAnimInstance>(KeeperMesh->GetAnimInstance()) : nullptr;
				if (!Test.TestNotNull(FString::Printf(TEXT("V6 [%s]: skeletal mesh"), CaseLabel), KeeperMesh)
					|| !Test.TestNotNull(FString::Printf(TEXT("V6 [%s]: UHurlerAnimInstance"), CaseLabel), KeeperAnim))
				{
					return AdvanceKeeperOrDefend();
				}

				const FString HoldPhaseLabel = FString::Printf(TEXT("%s.Holding"), CaseLabel);
				Vqa1AssertKeeperNotCrouching(Test, *ActiveKeeper, *KeeperAnim, OutfieldIdlePelvisCm, *HoldPhaseLabel);

				const FHurlerPoseInput& HoldIn = KeeperAnim->GetInput();
				Test.TestTrue(FString::Printf(TEXT("V6 [%s]: carry input active (CarryAlpha=%.2f >= 0.5, state=BallCarry)"),
					*HoldPhaseLabel, HoldIn.CarryAlpha),
					HoldIn.CarryAlpha >= 0.5f && HoldIn.HurleyCarryState == EHurleyCarry::BallCarry);

				const double KeeperCarryHandCm = Vqa1MeasureCarryHandAbovePelvisCm(*ActiveKeeper);
				Test.TestTrue(FString::Printf(TEXT("V6 [%s]: carry layer pose active (hand_l above pelvis %.1f cm within %.0f cm of outfield BallCarry %.1f cm)"),
					*HoldPhaseLabel, KeeperCarryHandCm, Vqa1KeeperCarryHandTolCm, OutfieldCarryHandAbovePelvisCm),
					FMath::Abs(KeeperCarryHandCm - OutfieldCarryHandAbovePelvisCm) <= Vqa1KeeperCarryHandTolCm);

				if (CaseIdx == 0)
				{
					ActiveKeeper->ClearToward(CurrentTargetUpfield);
					bForcedReleaseSent = true;
				}
				StageStartSec = Now;
				Stage = EStage::WaitKeeperRelease;
				return false;
			}
			case EStage::WaitKeeperRelease:
			{
				if (ActiveKeeper->HasSliotar())
				{
					if (!bForcedReleaseSent && Now - StageStartSec >= 1.5)
					{
						ActiveKeeper->ClearToward(CurrentTargetUpfield);
						bForcedReleaseSent = true;
					}
					if (Now - StageStartSec < Vqa1KeeperReleaseTimeoutSec)
					{
						return false;
					}
					Test.AddError(FString::Printf(TEXT("V6 [%s]: keeper did not release the puck-out within %.1f s"),
						CaseLabel, Vqa1KeeperReleaseTimeoutSec));
					return AdvanceKeeperOrDefend();
				}
				ReleaseTimeSec = Now;
				PostCheckIdx = 0;
				Stage = EStage::CheckPostRelease;
				return false;
			}
			case EStage::CheckPostRelease:
			{
				static constexpr double CheckOffsetsSec[3] = {0.15, 0.35, 0.50};
				const double Elapsed = Now - ReleaseTimeSec;
				if (Elapsed < CheckOffsetsSec[PostCheckIdx])
				{
					return false;
				}
				USkeletalMeshComponent* KeeperMesh = ActiveKeeper->GetMesh();
				UHurlerAnimInstance* KeeperAnim = KeeperMesh ? Cast<UHurlerAnimInstance>(KeeperMesh->GetAnimInstance()) : nullptr;
				if (Test.TestNotNull(FString::Printf(TEXT("V6 [%s]: post-release anim instance"), CaseLabel), KeeperAnim))
				{
					const FString PostPhaseLabel = FString::Printf(TEXT("%s.PostRelease_%.2fs"), CaseLabel, Elapsed);
					Vqa1AssertKeeperNotCrouching(Test, *ActiveKeeper, *KeeperAnim, OutfieldIdlePelvisCm, *PostPhaseLabel);
				}
				++PostCheckIdx;
				if (PostCheckIdx >= UE_ARRAY_COUNT(CheckOffsetsSec))
				{
					return AdvanceKeeperOrDefend();
				}
				return false;
			}
			case EStage::StageDefending:
			{
				if (M->GetMatchRestart() != HurlingMatch::ERestart::None)
				{
					M->TakePendingMatchRestartForTest(*Ctrl);
					return false;
				}
				const double HomeAttack = HomeK->AttackEnd() >= 0.0 ? 1.0 : -1.0;
				CurrentDefendSpot = FVector(-HomeAttack * KeeperLine, 0.0, Vqa1PlayerZ);
				CurrentThreatSpot = FVector(-HomeAttack * (GoalLine - 1800.0), 300.0, Vqa1PlayerZ);
				Ctrl->SelectHurler(*OutRef, false);
				Vqa1PlacePlayer(*HomeK, CurrentDefendSpot);
				HomeK->SetActorRotation(FRotator(0.0, HomeAttack > 0.0 ? 0.0 : 180.0, 0.0));
				Vqa1PlacePlayer(*AwayOut, CurrentThreatSpot);
				Sliotar->GiveTo(*AwayOut);
				StageStartSec = Now;
				Stage = EStage::WaitDefending;
				return false;
			}
			case EStage::WaitDefending:
			{
				Vqa1PlacePlayer(*HomeK, CurrentDefendSpot);
				Vqa1PlacePlayer(*AwayOut, CurrentThreatSpot);
				if (Now - StageStartSec < Vqa1KeeperDefendSettleSec)
				{
					return false;
				}
				USkeletalMeshComponent* HomeMesh = HomeK->GetMesh();
				UHurlerAnimInstance* HomeAnim = HomeMesh ? Cast<UHurlerAnimInstance>(HomeMesh->GetAnimInstance()) : nullptr;
				if (Test.TestNotNull(TEXT("V6 [Defending]: HomeKeeper mesh"), HomeMesh)
					&& Test.TestNotNull(TEXT("V6 [Defending]: HomeKeeper anim instance"), HomeAnim))
				{
					FString DbName;
					FString AnimName;
					float SearchCost = 0.f;
					bool bPivotWindow = false;
					bool bSelectedPivotDB = false;
					HomeAnim->GetPoseSearchTelemetry(DbName, AnimName, SearchCost, bPivotWindow, bSelectedPivotDB);
					Test.AddInfo(FString::Printf(TEXT("[VQA1.V6] Defending off-ball: DB='%s' Anim='%s' bKeeper=%d"),
						*DbName, *AnimName, HomeAnim->GetInput().bKeeper ? 1 : 0));

					if (HomeAnim->IsNativePoseSearchGraph())
					{
						Test.TestTrue(FString::Printf(TEXT("V6 [Defending]: off-ball defending keeper still selects keeper stance DB (got '%s')"), *DbName),
							DbName.Contains(TEXT("Keeper"), ESearchCase::IgnoreCase));
					}
					else
					{
						Test.TestTrue(TEXT("V6 [Defending]: off-ball defending keeper still sets keeper stance input"),
							HomeAnim->GetInput().bKeeper);
					}
				}
				return true;
			}
			}
			return true;
		}

	private:
		enum class EStage : uint8
		{
			EnsureLiveMatch,
			WaitOutfieldIdle,
			WaitOutfieldCarry,
			TriggerRealPuckOut,
			WaitKeeperPuckOutHold,
			WaitKeeperRelease,
			CheckPostRelease,
			StageDefending,
			WaitDefending,
		};

		bool AdvanceKeeperOrDefend()
		{
			++CaseIdx;
			if (CaseIdx < 2)
			{
				Stage = EStage::TriggerRealPuckOut;
			}
			else
			{
				Stage = EStage::StageDefending;
			}
			return false;
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<UWorld> World;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlPlayerCameraManager> CamMgr;
		TWeakObjectPtr<AHurlingSliotar> Ball;
		TWeakObjectPtr<AHurlingPlayer> HomeKeeper;
		TWeakObjectPtr<AHurlingPlayer> AwayKeeper;
		TWeakObjectPtr<AHurlingPlayer> OutfieldRef;
		TWeakObjectPtr<AHurlingPlayer> AwayOutfield;

		TWeakObjectPtr<AHurlingPlayer> SavedPawn;
		EHurlingCameraView SavedView = EHurlingCameraView::Broadcast;
		TWeakObjectPtr<AActor> SavedViewTarget;
		TArray<EHurlingCameraView> SavedViews;
		TArray<int32> SavedPresets;

		EStage Stage = EStage::EnsureLiveMatch;
		int32 CaseIdx = 0;
		int32 PostCheckIdx = 0;
		bool bForcedReleaseSent = false;
		double StageStartSec = 0.0;
		double ReleaseTimeSec = 0.0;
		double WallDeadlineSec = 0.0;
		double OutfieldIdlePelvisCm = 0.0;
		double OutfieldCarryHandAbovePelvisCm = 0.0;
		FVector CurrentTargetUpfield = FVector::ZeroVector;
		FVector CurrentDefendSpot = FVector::ZeroVector;
		FVector CurrentThreatSpot = FVector::ZeroVector;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindVQA1KeeperPuckOutStanceTest, "HurlingGame.RF.NeonBlind.VQA1.KeeperPuckOutStance",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindVQA1KeeperPuckOutStanceTest::RunTest(const FString&)
{
	using namespace HurlNeonBlindVQA1;

	FVqa1WorldRig Rig;
	if (!Vqa1AcquireRig(*this, Rig))
	{
		return false;
	}

	// Reset match state cleanly before staging real puck-out restarts.
	Rig.Mode->SetDrill(*Rig.PC, EPracticeDrill::Match);

	const auto& HomeTeam = Rig.Mode->GetMatchTeam(true);
	const auto& AwayTeam = Rig.Mode->GetMatchTeam(false);
	AHurlingPlayer* HomeKeeper = HomeTeam.Num() > 0 ? HomeTeam[0].Get() : nullptr;
	AHurlingPlayer* AwayKeeper = AwayTeam.Num() > 0 ? AwayTeam[0].Get() : nullptr;
	AHurlingPlayer* OutfieldRef = HomeTeam.Num() > 7 ? HomeTeam[7].Get() : Rig.PlayerA;
	AHurlingPlayer* AwayOutfield = AwayTeam.Num() > 7 ? AwayTeam[7].Get() : nullptr;

	if (!TestNotNull(TEXT("V6: HomeKeeper (HomeTeam[0])"), HomeKeeper)
		|| !TestNotNull(TEXT("V6: AwayKeeper (AwayTeam[0])"), AwayKeeper)
		|| !TestNotNull(TEXT("V6: OutfieldRef"), OutfieldRef)
		|| !TestNotNull(TEXT("V6: AwayOutfield"), AwayOutfield))
	{
		return false;
	}
	TestTrue(TEXT("V6: HomeKeeper is a keeper"), HomeKeeper->IsKeeper());
	TestTrue(TEXT("V6: AwayKeeper is a keeper"), AwayKeeper->IsKeeper());

	ADD_LATENT_AUTOMATION_COMMAND(FVqa1KeeperPuckOutCommand(
		*this, Rig, *HomeKeeper, *AwayKeeper, *OutfieldRef, *AwayOutfield));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
