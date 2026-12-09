#include "HurlingStadiumLiveProps.h"

#include "CanvasItem.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Canvas.h"
#include "Engine/CanvasRenderTarget2D.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/StaticMesh.h"
#include "Fonts/SlateFontInfo.h"
#include "HurlingGame.h"
#include "HurlingPracticeMode.h"
#include "HurlingTurfDetailComponent.h"
#include "HurlingVenue.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	// Aligned to SM_Stadium_Scoreboard (Tools/BuildStadiumDetails.py):
	// Cabinet panel face fx = 10230.0, white 3D frame bars extend to X = 10225.5.
	// Screen quad sits at X = 10228.0 (2 cm pitch-side of panel plane, 2.5 cm behind frame dividers).
	const FVector ScoreboardScreenLocation(10228.0, 0.0, 923.5);
	constexpr int32 ScoreboardTexW = 512;
	constexpr int32 ScoreboardTexH = 256;

	constexpr int32 MaxTurfParticles = 96;
	constexpr int32 MaxDustParticles = 48;
	const FTransform HiddenParticleTransform(FQuat::Identity, FVector(0.0, 0.0, -500.0), FVector::ZeroVector);

	struct FConcourseLightSpec
	{
		const TCHAR* Name;
		FVector Location;
		float Intensity;
		float Radius;
	};

	// Exact Unreal coordinates (UE Y = -Blender Y) inside the 4 lower-tier Main Stand vomitories,
	// central player tunnel portal, and upper deck rear concourse soffit (zero spill onto pitch |Y| < 4250).
	const FConcourseLightSpec ConcourseLightSpecs[] = {
		{TEXT("ConcourseVomitory_1"), FVector(-5200.0, -5760.0, 315.0), 1800.f, 1100.f},
		{TEXT("ConcourseVomitory_2"), FVector(-2000.0, -5760.0, 315.0), 1800.f, 1100.f},
		{TEXT("ConcourseVomitory_3"), FVector(2000.0, -5760.0, 315.0), 1800.f, 1100.f},
		{TEXT("ConcourseVomitory_4"), FVector(5200.0, -5760.0, 315.0), 1800.f, 1100.f},
		{TEXT("PlayerTunnelPortal"), FVector(0.0, -5430.0, 215.0), 1400.f, 1000.f},
		{TEXT("UpperConcourseWest"), FVector(-4200.0, -6550.0, 625.0), 2200.f, 1150.f},
		{TEXT("UpperConcourseCentre"), FVector(0.0, -6550.0, 625.0), 2200.f, 1150.f},
		{TEXT("UpperConcourseEast"), FVector(4200.0, -6550.0, 625.0), 2200.f, 1150.f},
	};

	FLinearColor ScoreInkForBackground(const FColor& InBg)
	{
		const float Lum = (0.299f * InBg.R + 0.587f * InBg.G + 0.114f * InBg.B) / 255.f;
		return Lum > 0.60f ? FLinearColor(0.04f, 0.05f, 0.06f, 1.0f) : FLinearColor(0.96f, 0.97f, 0.98f, 1.0f);
	}
}

bool AHurlingStadiumLiveProps::FScoreboardState::Matches(const FScoreboardState& Other) const
{
	return bValid && Other.bValid
		&& HomeGoals == Other.HomeGoals
		&& HomePoints == Other.HomePoints
		&& AwayGoals == Other.AwayGoals
		&& AwayPoints == Other.AwayPoints
		&& Half == Other.Half
		&& ElapsedWholeSec == Other.ElapsedWholeSec
		&& AddedMinutes == Other.AddedMinutes
		&& HomeColor == Other.HomeColor
		&& AwayColor == Other.AwayColor
		&& HomeCode == Other.HomeCode
		&& AwayCode == Other.AwayCode
		&& HomeName == Other.HomeName
		&& AwayName == Other.AwayName;
}

AHurlingStadiumLiveProps::AHurlingStadiumLiveProps()
	: BurstRng(1884)
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;

	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("StadiumLivePropsOrigin")));
	RootComponent->SetMobility(EComponentMobility::Static);

	TurfDetail = CreateDefaultSubobject<UHurlingTurfDetailComponent>(TEXT("TurfDetail"));
	TurfDetail->SetupAttachment(RootComponent);

	static ConstructorHelpers::FObjectFinder<UFont> RobotoFinder(TEXT("/Engine/EngineFonts/Roboto.Roboto"));
	if (RobotoFinder.Succeeded())
	{
		ScoreboardFont = RobotoFinder.Object;
	}
	static ConstructorHelpers::FObjectFinder<UStaticMesh> PlaneFinder(TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (PlaneFinder.Succeeded())
	{
		FallbackPlaneMesh = PlaneFinder.Object;
	}
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	if (SphereFinder.Succeeded())
	{
		DustSphereMesh = SphereFinder.Object;
	}
}

void AHurlingStadiumLiveProps::BeginPlay()
{
	Super::BeginPlay();

	SetupScoreboard();
	SetupConcourseLights();
	SetupBurstPools();
	if (bAutoSpawnExtraSurroundings)
	{
		SpawnExtraSurroundings();
	}

	// Render initial live scoreboard state immediately so match/practice views show an active LED board at 00:00.
	UpdateScoreboard(
		TEXT("ASHFIELD"), TEXT("ASH"), 0, 0, FColor(33, 99, 123),
		TEXT("KILROSS"), TEXT("KIL"), 0, 0, FColor(154, 43, 35),
		1, 180.f, 180.f);
}

void AHurlingStadiumLiveProps::SetupScoreboard()
{
	UStaticMesh* ScreenMesh = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Pitch/Grass3D"), TEXT("SM_ScoreboardScreen"));
	const bool bUsingAuthoredQuad = ScreenMesh != nullptr;
	if (!ScreenMesh)
	{
		ScreenMesh = FallbackPlaneMesh.Get();
	}
	if (!ScreenMesh)
	{
		return;
	}

	ScoreboardScreen = NewObject<UStaticMeshComponent>(this, TEXT("LiveScoreboardScreen"));
	AddInstanceComponent(ScoreboardScreen);
	ScoreboardScreen->SetupAttachment(RootComponent);
	ScoreboardScreen->SetMobility(EComponentMobility::Static);
	ScoreboardScreen->SetStaticMesh(ScreenMesh);
	ScoreboardScreen->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ScoreboardScreen->SetCanEverAffectNavigation(false);
	ScoreboardScreen->SetCastShadow(false);
	ScoreboardScreen->bAffectDistanceFieldLighting = false;
	ScoreboardScreen->bAffectDynamicIndirectLighting = false;

	if (bUsingAuthoredQuad)
	{
		ScoreboardScreen->SetWorldLocationAndRotation(ScoreboardScreenLocation, FRotator::ZeroRotator);
		ScoreboardScreen->SetWorldScale3D(FVector::OneVector);
	}
	else
	{
		ScoreboardScreen->SetWorldLocationAndRotation(ScoreboardScreenLocation, FRotator(90.0, 180.0, 0.0));
		ScoreboardScreen->SetWorldScale3D(FVector(3.03, 9.20, 1.0));
	}

	ScoreboardRT = UCanvasRenderTarget2D::CreateCanvasRenderTarget2D(
		this, UCanvasRenderTarget2D::StaticClass(), ScoreboardTexW, ScoreboardTexH);
	if (ScoreboardRT)
	{
		ScoreboardRT->ClearColor = FLinearColor(0.012f, 0.018f, 0.026f, 1.0f);
		ScoreboardRT->OnCanvasRenderTargetUpdate.AddDynamic(this, &AHurlingStadiumLiveProps::HandleScoreboardCanvasUpdate);
	}

	UMaterialInterface* BaseScoreMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Pitch/Grass3D"), TEXT("M_ScoreboardLive"));
	if (!BaseScoreMat && ScreenMesh->GetMaterial(0))
	{
		BaseScoreMat = ScreenMesh->GetMaterial(0);
	}
	if (BaseScoreMat)
	{
		ScoreboardMaterial = UMaterialInstanceDynamic::Create(BaseScoreMat, this);
		if (ScoreboardRT)
		{
			ScoreboardMaterial->SetTextureParameterValue(TEXT("ScreenTex"), ScoreboardRT);
		}
		ScoreboardMaterial->SetScalarParameterValue(TEXT("EmissiveBoost"), 1.45f);
		ScoreboardScreen->SetMaterial(0, ScoreboardMaterial);
	}

	ScoreboardScreen->RegisterComponent();
}

void AHurlingStadiumLiveProps::SetupConcourseLights()
{
	ConcourseLights.Reset();
	const FColor Warm3400K(255, 206, 148);
	for (const FConcourseLightSpec& Spec : ConcourseLightSpecs)
	{
		auto* Light = NewObject<UPointLightComponent>(this, Spec.Name);
		AddInstanceComponent(Light);
		Light->SetupAttachment(RootComponent);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetWorldLocation(Spec.Location);
		Light->SetIntensityUnits(ELightUnits::Unitless);
		Light->bUseInverseSquaredFalloff = true;
		Light->SetIntensity(Spec.Intensity);
		Light->SetAttenuationRadius(Spec.Radius);
		Light->SetSourceRadius(40.f);
		Light->bUseTemperature = false;
		Light->SetLightColor(Warm3400K);
		Light->SetCastShadows(false);
		Light->bAffectTranslucentLighting = false;
		Light->RegisterComponent();
		ConcourseLights.Add(Light);
	}
}

void AHurlingStadiumLiveProps::SetupBurstPools()
{
	UStaticMesh* DivotMesh = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Pitch/Grass3D"), TEXT("SM_TurfClump_B"));
	UMaterialInterface* DivotMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Pitch/Grass3D"), TEXT("M_TurfDivot"));
	if (!DivotMesh)
	{
		DivotMesh = DustSphereMesh.Get();
	}

	if (DivotMesh)
	{
		TurfBurstBatch = NewObject<UInstancedStaticMeshComponent>(this, TEXT("TurfDivotBurstBatch"));
		AddInstanceComponent(TurfBurstBatch);
		TurfBurstBatch->SetupAttachment(RootComponent);
		TurfBurstBatch->SetMobility(EComponentMobility::Movable);
		TurfBurstBatch->SetStaticMesh(DivotMesh);
		if (DivotMat)
		{
			TurfBurstBatch->SetMaterial(0, DivotMat);
		}
		TurfBurstBatch->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		TurfBurstBatch->SetCanEverAffectNavigation(false);
		TurfBurstBatch->SetCastShadow(false);
		TurfBurstBatch->bAffectDistanceFieldLighting = false;
		TurfBurstBatch->bAffectDynamicIndirectLighting = false;
		TurfBurstBatch->RegisterComponent();

		TurfParticles.SetNum(MaxTurfParticles);
		TurfScratchTransforms.Init(HiddenParticleTransform, MaxTurfParticles);
		TurfBurstBatch->AddInstances(TurfScratchTransforms, false, true);
	}

	UMaterialInterface* DustMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Pitch/Grass3D"), TEXT("M_NetDust"));
	if (DustSphereMesh)
	{
		NetDustBatch = NewObject<UInstancedStaticMeshComponent>(this, TEXT("GoalNetDustBurstBatch"));
		AddInstanceComponent(NetDustBatch);
		NetDustBatch->SetupAttachment(RootComponent);
		NetDustBatch->SetMobility(EComponentMobility::Movable);
		NetDustBatch->SetStaticMesh(DustSphereMesh.Get());
		if (DustMat)
		{
			NetDustBatch->SetMaterial(0, DustMat);
		}
		NetDustBatch->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		NetDustBatch->SetCanEverAffectNavigation(false);
		NetDustBatch->SetCastShadow(false);
		NetDustBatch->bAffectDistanceFieldLighting = false;
		NetDustBatch->bAffectDynamicIndirectLighting = false;
		NetDustBatch->RegisterComponent();

		DustParticles.SetNum(MaxDustParticles);
		DustScratchTransforms.Init(HiddenParticleTransform, MaxDustParticles);
		NetDustBatch->AddInstances(DustScratchTransforms, false, true);
	}
}

void AHurlingStadiumLiveProps::UpdateScoreboard(
	const FString& InHomeName, const FString& InHomeCode, int32 InHomeGoals, int32 InHomePoints, const FColor& InHomeColor,
	const FString& InAwayName, const FString& InAwayCode, int32 InAwayGoals, int32 InAwayPoints, const FColor& InAwayColor,
	int32 InHalf, float InTimeLeftSec, float InHalfLengthSec)
{
	float EffectiveHalfLengthSec = InHalfLengthSec;
	if (FMath::IsNearlyEqual(InHalfLengthSec, 180.f))
	{
		if (const UWorld* WorldObj = GetWorld())
		{
			if (const AHurlingPracticeMode* Mode = WorldObj->GetAuthGameMode<AHurlingPracticeMode>())
			{
				EffectiveHalfLengthSec = FMath::Max(1.f, Mode->GetMatchHalfLength());
			}
		}
	}

	const float SafeHalfLength = FMath::Max(1.f, EffectiveHalfLengthSec);
	const float ElapsedSec = FMath::Max(0.f, SafeHalfLength - InTimeLeftSec);
	const int32 HalfWholeSec = FMath::Max(1, FMath::RoundToInt(SafeHalfLength));

	FScoreboardState NextState;
	NextState.HomeName = InHomeName.ToUpper();
	NextState.HomeCode = InHomeCode.ToUpper();
	NextState.HomeGoals = FMath::Max(0, InHomeGoals);
	NextState.HomePoints = FMath::Max(0, InHomePoints);
	NextState.HomeColor = InHomeColor;
	NextState.AwayName = InAwayName.ToUpper();
	NextState.AwayCode = InAwayCode.ToUpper();
	NextState.AwayGoals = FMath::Max(0, InAwayGoals);
	NextState.AwayPoints = FMath::Max(0, InAwayPoints);
	NextState.AwayColor = InAwayColor;
	NextState.Half = FMath::Clamp(InHalf, 0, 4);
	if (ElapsedSec > SafeHalfLength + 1e-3f)
	{
		NextState.ElapsedWholeSec = HalfWholeSec;
		NextState.AddedMinutes = FMath::Max(1, FMath::CeilToInt((ElapsedSec - SafeHalfLength) / 60.f));
	}
	else
	{
		NextState.ElapsedWholeSec = FMath::Clamp(FMath::FloorToInt(ElapsedSec + 1e-3f), 0, HalfWholeSec);
		NextState.AddedMinutes = 0;
	}
	NextState.bValid = true;

	if (ScoreState.Matches(NextState))
	{
		return;
	}
	ScoreState = NextState;

	if (ScoreboardRT && FApp::CanEverRender())
	{
		ScoreboardRT->UpdateResource();
	}
}

void AHurlingStadiumLiveProps::HandleScoreboardCanvasUpdate(UCanvas* InCanvas, int32 InWidth, int32 InHeight)
{
	if (!InCanvas || InWidth <= 0 || InHeight <= 0)
	{
		return;
	}

	const float W = static_cast<float>(InWidth);
	const float H = static_cast<float>(InHeight);
	UFont* ActiveFont = ScoreboardFont ? ScoreboardFont.Get() : (GEngine ? GEngine->GetMediumFont() : nullptr);

	const auto FillRect = [InCanvas](float InX, float InY, float InW, float InH, const FLinearColor& InColor)
	{
		FCanvasTileItem Tile(FVector2D(InX, InY), FVector2D(InW, InH), InColor);
		Tile.BlendMode = SE_BLEND_Opaque;
		InCanvas->DrawItem(Tile);
	};

	const auto DrawText = [InCanvas, ActiveFont](const FString& InText, const FLinearColor& InColor,
		float InX, float InY, int32 InPtSize, bool bInBold, bool bInCenterX)
	{
		if (!ActiveFont)
		{
			return;
		}
		FSlateFontInfo FontInfo(ActiveFont, InPtSize, bInBold ? FName(TEXT("Bold")) : FName(TEXT("Regular")));
		FCanvasTextItem Item(FVector2D(InX, InY), FText::FromString(InText), FontInfo, InColor);
		Item.bCentreX = bInCenterX;
		InCanvas->DrawItem(Item);
	};

	// Deep matte LED cabinet backing
	const FLinearColor BoardBg(0.014f, 0.020f, 0.030f, 1.0f);
	const FLinearColor PanelBg(0.022f, 0.032f, 0.048f, 1.0f);
	const FLinearColor LedAmber(1.00f, 0.78f, 0.16f, 1.0f);
	const FLinearColor LedWhite(0.96f, 0.98f, 0.99f, 1.0f);
	const FLinearColor LedMuted(0.70f, 0.76f, 0.80f, 1.0f);
	FillRect(0.f, 0.f, W, H, BoardBg);

	// 1. ScoreHeader panel (aligned to SM_Stadium_Scoreboard cutout: y 0..55 of 256)
	FillRect(4.f, 4.f, W - 8.f, 48.f, PanelBg);
	DrawText(TEXT("ASHFIELD PARK"), LedAmber, 18.f, 14.f, 20, true, false);

	const int32 Mins = ScoreState.ElapsedWholeSec / 60;
	const int32 Secs = ScoreState.ElapsedWholeSec % 60;
	FString HalfLabel;
	if (ScoreState.Half <= 1)
	{
		HalfLabel = TEXT("1ST");
	}
	else if (ScoreState.Half == 2)
	{
		HalfLabel = TEXT("2ND");
	}
	else
	{
		HalfLabel = TEXT("ET");
	}
	const FString ClockStr = ScoreState.AddedMinutes > 0
		? FString::Printf(TEXT("%s  %02d:%02d +%d"), *HalfLabel, Mins, Secs, ScoreState.AddedMinutes)
		: FString::Printf(TEXT("%s  %02d:%02d"), *HalfLabel, Mins, Secs);
	DrawText(ClockStr, LedWhite, W - 115.f, 13.f, ScoreState.AddedMinutes > 0 ? 18 : 21, true, true);

	// 2. ScoreLeft (Home: x 0..234, y 68..220) & ScoreRight (Away: x 278..512, y 68..220)
	const auto DrawTeamPanel = [&](float InX0, float InPanelW, const FString& InName, const FString& InCode,
		int32 InGoals, int32 InPoints, const FColor& InClubColor)
	{
		FillRect(InX0 + 4.f, 70.f, InPanelW - 8.f, 148.f, PanelBg);
		const FLinearColor ClubLinear = FLinearColor::FromSRGBColor(InClubColor);
		FillRect(InX0 + 4.f, 70.f, InPanelW - 8.f, 38.f, ClubLinear);

		const FString HeaderText = InName.IsEmpty() ? InCode : InName;
		DrawText(HeaderText, ScoreInkForBackground(InClubColor), InX0 + InPanelW * 0.5f, 77.f, 19, true, true);

		const FString ScoreStr = FString::Printf(TEXT("%d-%02d"), InGoals, InPoints);
		DrawText(ScoreStr, LedAmber, InX0 + InPanelW * 0.5f, 114.f, 44, true, true);

		const int32 TotalPts = InGoals * 3 + InPoints;
		const FString SubStr = FString::Printf(TEXT("%s  (%d)"), *InCode, TotalPts);
		DrawText(SubStr, LedMuted, InX0 + InPanelW * 0.5f, 184.f, 14, true, true);
	};

	DrawTeamPanel(0.f, 234.f, ScoreState.HomeName, ScoreState.HomeCode,
		ScoreState.HomeGoals, ScoreState.HomePoints, ScoreState.HomeColor);
	DrawTeamPanel(278.f, 234.f, ScoreState.AwayName, ScoreState.AwayCode,
		ScoreState.AwayGoals, ScoreState.AwayPoints, ScoreState.AwayColor);

	// 3. ScoreFooter panel (aligned to SM_Stadium_Scoreboard cutout: y 228..256)
	FillRect(4.f, 229.f, W - 8.f, 24.f, PanelBg);
	const int32 HomeTot = ScoreState.HomeGoals * 3 + ScoreState.HomePoints;
	const int32 AwayTot = ScoreState.AwayGoals * 3 + ScoreState.AwayPoints;
	const FString FooterStr = FString::Printf(TEXT("SENIOR HURLING   |   %s %d - %d %s"),
		*ScoreState.HomeCode, HomeTot, AwayTot, *ScoreState.AwayCode);
	DrawText(FooterStr, LedWhite, W * 0.5f, 232.f, 12, true, true);
}

void AHurlingStadiumLiveProps::SpawnTurfBurst(const FVector& InLocation, const FVector& InImpulseDir, int32 InCount)
{
	if (!TurfBurstBatch || TurfParticles.IsEmpty())
	{
		return;
	}
	const int32 EmitCount = FMath::Clamp(InCount, 1, 32);
	FVector BaseDir = InImpulseDir.GetSafeNormal();
	if (BaseDir.IsNearlyZero())
	{
		BaseDir = FVector::UpVector;
	}

	for (int32 Index = 0; Index < EmitCount; ++Index)
	{
		FBurstParticle& P = TurfParticles[TurfCursor];
		TurfCursor = (TurfCursor + 1) % TurfParticles.Num();
		if (!P.bActive)
		{
			++ActiveBurstCount;
		}
		P.bActive = true;
		P.Age = 0.f;
		P.Lifetime = BurstRng.FRandRange(0.45f, 0.65f);

		const FVector Jitter(
			BurstRng.FRandRange(-16.0, 16.0),
			BurstRng.FRandRange(-16.0, 16.0),
			BurstRng.FRandRange(1.0, 6.0));
		P.Position = FVector(InLocation.X, InLocation.Y, FMath::Max(InLocation.Z, 1.5)) + Jitter;

		const FVector SprayDir = (BaseDir * 0.65 + BurstRng.VRand() * 0.55 + FVector(0.0, 0.0, 0.85)).GetSafeNormal();
		const double Speed = BurstRng.FRandRange(180.0, 480.0);
		P.Velocity = SprayDir * Speed;
		P.Velocity.Z = FMath::Max(P.Velocity.Z, BurstRng.FRandRange(165.0, 390.0));

		P.Rotation = FRotator(BurstRng.FRandRange(-40.0, 40.0), BurstRng.FRandRange(0.0, 360.0), BurstRng.FRandRange(-40.0, 40.0));
		P.AngularVel = FRotator(
			BurstRng.FRandRange(-420.0, 420.0),
			BurstRng.FRandRange(-520.0, 520.0),
			BurstRng.FRandRange(-420.0, 420.0));

		const double ScaleS = BurstRng.FRandRange(0.24, 0.56);
		P.BaseScale = FVector(ScaleS, ScaleS * BurstRng.FRandRange(0.7, 1.25), ScaleS * BurstRng.FRandRange(0.75, 1.35));
	}

	SetActorTickEnabled(true);
}

void AHurlingStadiumLiveProps::SpawnNetDust(const FVector& InLocation, int32 InCount)
{
	if (!NetDustBatch || DustParticles.IsEmpty())
	{
		return;
	}
	const int32 EmitCount = FMath::Clamp(InCount, 1, 24);
	for (int32 Index = 0; Index < EmitCount; ++Index)
	{
		FBurstParticle& P = DustParticles[DustCursor];
		DustCursor = (DustCursor + 1) % DustParticles.Num();
		if (!P.bActive)
		{
			++ActiveBurstCount;
		}
		P.bActive = true;
		P.Age = 0.f;
		P.Lifetime = BurstRng.FRandRange(0.42f, 0.65f);

		P.Position = InLocation + BurstRng.VRand() * BurstRng.FRandRange(2.0, 18.0);
		P.Velocity = BurstRng.VRand() * BurstRng.FRandRange(35.0, 145.0) + FVector(0.0, 0.0, BurstRng.FRandRange(15.0, 75.0));
		P.Rotation = FRotator::ZeroRotator;
		P.AngularVel = FRotator::ZeroRotator;
		const double PuffScale = BurstRng.FRandRange(0.08, 0.22);
		P.BaseScale = FVector(PuffScale);
	}

	SetActorTickEnabled(true);
}

void AHurlingStadiumLiveProps::RefreshBurstBatch(UInstancedStaticMeshComponent* InBatch, TArray<FBurstParticle>& InPool,
	TArray<FTransform>& InScratch, float InDeltaTime, float InGravityZ, float InDrag, bool bInBounceGround)
{
	if (!InBatch || InPool.IsEmpty())
	{
		return;
	}

	bool bAnyChanged = false;
	const float DragFactor = FMath::Clamp(1.f - InDrag * InDeltaTime, 0.f, 1.f);

	for (int32 Index = 0; Index < InPool.Num(); ++Index)
	{
		FBurstParticle& P = InPool[Index];
		if (!P.bActive)
		{
			continue;
		}
		bAnyChanged = true;
		P.Age += InDeltaTime;
		if (P.Age >= P.Lifetime)
		{
			P.bActive = false;
			ActiveBurstCount = FMath::Max(0, ActiveBurstCount - 1);
			InScratch[Index] = HiddenParticleTransform;
			continue;
		}

		P.Velocity *= DragFactor;
		P.Velocity.Z += InGravityZ * InDeltaTime;
		P.Position += P.Velocity * InDeltaTime;

		if (bInBounceGround && P.Position.Z < 1.0)
		{
			P.Position.Z = 1.0;
			P.Velocity.Z = FMath::Abs(P.Velocity.Z) * 0.25;
			P.Velocity.X *= 0.55;
			P.Velocity.Y *= 0.55;
			P.AngularVel *= 0.45f;
		}

		P.Rotation += P.AngularVel * InDeltaTime;
		const float LifeFrac = FMath::Clamp(P.Age / FMath::Max(P.Lifetime, 0.05f), 0.f, 1.f);
		// Quick swell in then smooth taper out to zero scale
		const float Envelope = LifeFrac < 0.15f
			? FMath::Lerp(0.45f, 1.0f, LifeFrac / 0.15f)
			: FMath::InterpEaseOut(1.0f, 0.0f, (LifeFrac - 0.15f) / 0.85f, 1.6f);

		InScratch[Index] = FTransform(P.Rotation, P.Position, P.BaseScale * Envelope);
	}

	if (bAnyChanged)
	{
		InBatch->BatchUpdateInstancesTransforms(0, InScratch, true, true, true);
	}
}

void AHurlingStadiumLiveProps::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (ActiveBurstCount <= 0)
	{
		SetActorTickEnabled(false);
		return;
	}

	RefreshBurstBatch(TurfBurstBatch, TurfParticles, TurfScratchTransforms, DeltaTime, -980.f, 1.15f, true);
	RefreshBurstBatch(NetDustBatch, DustParticles, DustScratchTransforms, DeltaTime, -90.f, 3.8f, false);

	if (ActiveBurstCount <= 0)
	{
		SetActorTickEnabled(false);
	}
}

void AHurlingStadiumLiveProps::UpdateTurfFocus(const FVector& InWorldFocus)
{
	if (TurfDetail)
	{
		TurfDetail->UpdateFocus(InWorldFocus);
	}
}

void AHurlingStadiumLiveProps::SpawnExtraSurroundings()
{
	if (bExtraSurroundingsSpawned)
	{
		return;
	}
	bExtraSurroundingsSpawned = true;

	const TSharedPtr<FJsonObject> Data = HurlingVenue::ReadData(TEXT("surroundings_extra_layout.json"));
	const TSharedPtr<FJsonObject>* Instances = nullptr;
	if (!Data || !Data->TryGetObjectField(TEXT("instances"), Instances))
	{
		return;
	}

	int32 Total = 0;
	for (const auto& Pair : (*Instances)->Values)
	{
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!Pair.Value->TryGetArray(List) || List->IsEmpty())
		{
			continue;
		}
		UStaticMesh* Mesh = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Stadium/Foliage/Meshes"), FString(Pair.Key.ToView()));
		if (!Mesh)
		{
			continue;
		}
		auto* Batch = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
		AddInstanceComponent(Batch);
		Batch->SetupAttachment(RootComponent);
		Batch->SetMobility(EComponentMobility::Static);
		Batch->SetStaticMesh(Mesh);
		Batch->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Batch->SetCanEverAffectNavigation(false);
		Batch->SetCastShadow(false);
		Batch->bAffectDistanceFieldLighting = false;
		Batch->bAffectDynamicIndirectLighting = false;
		Batch->SetCullDistances(52000, 72000);

		for (const TSharedPtr<FJsonValue>& Entry : *List)
		{
			const TSharedPtr<FJsonObject>* Item = nullptr;
			FVector Loc;
			FVector Scale(1.0);
			if (Entry->TryGetObject(Item) && HurlingVenue::ReadVector(**Item, TEXT("location"), Loc))
			{
				HurlingVenue::ReadVector(**Item, TEXT("scale"), Scale);
				const double Yaw = (*Item)->GetNumberField(TEXT("yaw_degrees"));
				Batch->AddInstance(FTransform(FRotator(0.0, Yaw, 0.0), Loc, Scale));
				++Total;
			}
		}
		Batch->RegisterComponent();
	}

	if (Total > 0)
	{
		UE_LOG(LogHurlingGame, Display, TEXT("Ashfield extra woodland: %d instanced trees/shrubs placed across 3 extra CC0 species."), Total);
	}
}
