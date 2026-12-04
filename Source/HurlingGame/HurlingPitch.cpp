#include "HurlingPitch.h"

#include "Components/BoxComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "HurlingGame.h"
#include "HurlingPractice.h"
#include "HurlingVisuals.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr double ApronDepth = 5500.0;

	void Box(UInstancedStaticMeshComponent& Batch, const FVector& Centre, const FVector& Size)
	{
		Batch.AddInstance(FTransform(FQuat::Identity, Centre, Size / 100.0));
	}
}

AHurlingPitch::AHurlingPitch()
{
	using namespace HurlingPractice;

	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("StadiumOrigin")));
	RootComponent->SetMobility(EComponentMobility::Static);

	UBoxComponent* Ground = CreateDefaultSubobject<UBoxComponent>(TEXT("PlayableGround"));
	Ground->SetupAttachment(RootComponent);
	Ground->SetMobility(EComponentMobility::Static);
	Ground->SetBoxExtent(FVector(StandFrontX + ApronDepth, StandFrontY + ApronDepth, 35));
	Ground->SetRelativeLocation(FVector(0, 0, -35));
	Ground->SetCollisionProfileName(TEXT("BlockAll"));
	Ground->ComponentTags.Add(GroundTag);

	UDirectionalLightComponent* Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("AfternoonSun"));
	Sun->SetupAttachment(RootComponent);
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->SetRelativeRotation(FRotator(-48, 24, 0));
	Sun->SetIntensity(2.8f);
	Sun->SetLightColor(FColor(255, 242, 219));
	Sun->SetAtmosphereSunLight(true);
	Sun->SetForwardShadingPriority(1);
	Sun->DynamicShadowDistanceMovableLight = 17000.f;

	UDirectionalLightComponent* Fill = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("ShadedSideFill"));
	Fill->SetupAttachment(RootComponent);
	Fill->SetMobility(EComponentMobility::Movable);
	Fill->SetRelativeRotation(FRotator(-38, -146, 0));
	Fill->SetIntensity(0.65f);
	Fill->SetCastShadows(false);
	Fill->SetAtmosphereSunLight(false);

	USkyAtmosphereComponent* Atmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("Atmosphere"));
	Atmosphere->SetupAttachment(RootComponent);

	USkyLightComponent* Ambient = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyFill"));
	Ambient->SetupAttachment(RootComponent);
	Ambient->SetMobility(EComponentMobility::Movable);
	Ambient->SetIntensity(0.9f);
	Ambient->SetRealTimeCaptureEnabled(true);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Shape(TEXT("/Engine/BasicShapes/Cube.Cube"));
	Cube = Shape.Object;
	BaseMaterial = HurlingVisuals::FindTintMaterial();
}

UInstancedStaticMeshComponent& AHurlingPitch::MakeBatch(FName Name, FColor Colour, bool bBlocksPlay)
{
	UInstancedStaticMeshComponent* Batch = NewObject<UInstancedStaticMeshComponent>(this, Name);
	AddInstanceComponent(Batch);
	Batch->SetupAttachment(RootComponent);
	Batch->SetMobility(EComponentMobility::Static);
	Batch->SetStaticMesh(Cube);
	Batch->SetMaterial(0, HurlingVisuals::Tint(BaseMaterial, Batch, Colour));
	Batch->SetCollisionProfileName(bBlocksPlay ? TEXT("BlockAll") : TEXT("NoCollision"));
	Batch->SetCanEverAffectNavigation(false);
	Batch->RegisterComponent();
	return *Batch;
}

void AHurlingPitch::BeginPlay()
{
	Super::BeginPlay();
	using namespace HurlingPractice;

	if (!Cube || !BaseMaterial)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Cannot build Ashfield stadium: the engine cube or material is missing."));
		return;
	}

	auto& Apron = MakeBatch(TEXT("Apron"), FColor(103, 113, 108));
	Box(Apron, FVector(0, 0, -15), FVector(2 * (StandFrontX + ApronDepth), 2 * (StandFrontY + ApronDepth), 26));

	auto& GrassA = MakeBatch(TEXT("MownGrass"), FColor(75, 135, 62));
	auto& GrassB = MakeBatch(TEXT("AlternateGrass"), FColor(65, 123, 56));
	constexpr int32 Strips = 14;
	constexpr double StripWidth = 2 * GoalLine / Strips;
	for (int32 Strip = 0; Strip < Strips; ++Strip)
	{
		Box(Strip % 2 ? GrassA : GrassB, FVector(-GoalLine + StripWidth * (Strip + 0.5), 0, -2.5),
			FVector(StripWidth, 2 * Touchline, 5));
	}

	auto& Lines = MakeBatch(TEXT("PitchMarkings"), FColor(235, 243, 231));
	Lines.SetCastShadow(false);
	const auto AcrossPitch = [&Lines](double X)
	{
		Box(Lines, FVector(X, 0, 0.7), FVector(10, 2 * Touchline + 10, 1));
	};
	AcrossPitch(0);

	auto& Mark = MakeBatch(TEXT("PracticeMark"), FColor(250, 186, 66));
	const double MarkX = StartTransform().GetLocation().X;
	Box(Mark, FVector(MarkX, -72, 0.9), FVector(110, 9, 1));
	Box(Mark, FVector(MarkX, 72, 0.9), FVector(110, 9, 1));

	auto& Gates = MakeBatch(TEXT("PassGates"), FColor(85, 204, 235));
	Gates.SetCastShadow(false);
	constexpr int32 RingSegments = 16;
	for (const FVector& Gate : PassGates)
	{
		for (int32 Segment = 0; Segment < RingSegments; ++Segment)
		{
			const double Angle = UE_TWO_PI * Segment / RingSegments;
			const FVector Position = Gate + FVector(FMath::Cos(Angle) * GateRadius, FMath::Sin(Angle) * GateRadius, 1.5);
			const FQuat Tangent(FVector::UpVector, Angle + UE_HALF_PI);
			Gates.AddInstance(FTransform(Tangent, Position, FVector(0.52, 0.13, 0.02)));
		}
	}

	auto& Posts = MakeBatch(TEXT("GoalPosts"), FColor(245, 241, 231), true);
	auto& Wall = MakeBatch(TEXT("RetainingWalls"), FColor(33, 54, 60), true);
	auto& Fascia = MakeBatch(TEXT("GoldTrim"), FColor(247, 179, 68));
	auto& Concrete = MakeBatch(TEXT("Terraces"), FColor(124, 142, 143));
	auto& Seats = MakeBatch(TEXT("TealSeating"), FColor(31, 120, 115));
	auto& Roof = MakeBatch(TEXT("StandCanopies"), FColor(44, 71, 79));
	constexpr double Thickness = 2 * PostHalfThickness;
	constexpr double PostHeight = 710;
	for (double Side : {-1.0, 1.0})
	{
		Box(Lines, FVector(0, Side * Touchline, 0.8), FVector(2 * GoalLine + 10, 10, 1));
		for (double Offset : {0.0, 1300.0, 2000.0, 4500.0, 6500.0})
		{
			AcrossPitch(Side * (GoalLine - Offset));
		}

		for (double PostSide : {-1.0, 1.0})
		{
			Box(Posts, FVector(Side * GoalLine, PostSide * PostOffset, PostHeight * 0.5),
				FVector(Thickness, Thickness, PostHeight));
		}
		Box(Posts, FVector(Side * GoalLine, 0, CrossbarHeight), FVector(Thickness, 2 * PostOffset, Thickness));

		Box(Wall, FVector(0, Side * StandFrontY, 62), FVector(2 * StandFrontX, 32, 124));
		Box(Wall, FVector(Side * StandFrontX, 0, 62), FVector(32, 2 * StandFrontY + 32, 124));
		Box(Fascia, FVector(0, Side * (StandFrontY - 17), 111), FVector(2 * StandFrontX, 4, 9));
		Box(Fascia, FVector(Side * (StandFrontX - 17), 0, 111), FVector(4, 2 * StandFrontY, 9));

		for (int32 Row = 0; Row < 8; ++Row)
		{
			const double Height = 142 + Row * 43;
			const double Depth = 100 + Row * 167;
			for (int32 Bay = 0; Bay < 6; ++Bay)
			{
				const double X = (Bay - 2.5) * 2390;
				const double Y = Side * (StandFrontY + Depth);
				Box(Concrete, FVector(X, Y, Height * 0.5), FVector(2260, 166, Height));
				Box(Seats, FVector(X, Y, Height + 12), FVector(2180, 71, 24));
			}
			for (int32 Bay = 0; Bay < 4; ++Bay)
			{
				const double X = Side * (StandFrontX + Depth);
				const double Y = (Bay - 1.5) * 2350;
				Box(Concrete, FVector(X, Y, Height * 0.5), FVector(166, 2210, Height));
				Box(Seats, FVector(X, Y, Height + 12), FVector(71, 2130, 24));
			}
		}

		const double RoofY = Side * (StandFrontY + 1000);
		Box(Roof, FVector(0, RoofY, 690), FVector(9800, 1610, 45));
		Box(Fascia, FVector(0, RoofY - Side * 815, 684), FVector(9800, 27, 24));
		for (double X : {-4780.0, -2390.0, 0.0, 2390.0, 4780.0})
		{
			Box(Roof, FVector(X, Side * (StandFrontY + 1610), 340), FVector(48, 48, 680));
		}
	}

	const FVector SignCentre(StandFrontX + 850, 1570, 590);
	Box(Roof, SignCentre, FVector(40, 1540, 225));

	UTextRenderComponent* Sign = NewObject<UTextRenderComponent>(this, TEXT("AshfieldSign"));
	AddInstanceComponent(Sign);
	Sign->SetupAttachment(RootComponent);
	Sign->SetRelativeLocation(SignCentre - FVector(21, 0, 0));
	Sign->SetRelativeRotation(FRotator(0, 180, 0));
	Sign->SetHorizontalAlignment(EHTA_Center);
	Sign->SetVerticalAlignment(EVRTA_TextCenter);
	Sign->SetText(FText::FromString(TEXT("ASHFIELD  /  TRAINING")));
	Sign->SetTextRenderColor(FColor(255, 226, 172));
	Sign->SetWorldSize(105);
	Sign->RegisterComponent();
}
