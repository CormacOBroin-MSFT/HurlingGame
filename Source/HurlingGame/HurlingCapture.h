#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlingCapture.generated.h"

// Development and review tool. Launch the game with
//   -AshfieldCapture="<scenario>;<output directory>;<seconds>|<seconds>|...[;<camera>]"
// and the controller plays a scripted scenario while a viewport screenshot is saved at each listed time, after which the
// game quits. Combine with -RenderOffScreen -ResX=1920 -ResY=1080 to capture without a visible window.
// Scenarios: stand, walk, run, sprint, guard, pickup (scoop the loose ball then run), strike (pick up, run, charge
// and strike), solo (pick up, run, solo), sprint-strike (balance the ball at speed, release RT, then strike),
// contact (two-on-one drill: run at the defenders, shoulder, poke) and
// save (contact drill: stage a low shot down the middle for the keeper). Point and goal shoot from set marks;
// touchline checks camera clearance near the stand.
// The optional camera, "x|y|z|targetX|targetY|targetZ|fov[|1]" in world centimetres (offsets from the player's feet when
// it ends in |1), replaces the broadcast view with a fixed review camera so a single asset can be inspected up close;
// the player's colour grade is kept.
UCLASS()
class UHurlingCaptureSubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:
	struct FStep
	{
		double At;
		FKey Key;
		EInputEvent Event;
		float Value;
	};

	bool Tick(float DeltaSeconds);
	void Send(const FKey& Key, EInputEvent Event, float Value) const;
	bool PlaceReviewPlayer();
	void ApplyReviewCamera();
	void WriteBenchReport() const;

	TArray<FStep> Script;
	TArray<double> Stills;
	TArray<double> ReviewCamera;
	TArray<double> FrameMs;
	TArray<double> GpuMs;
	FString OutputDirectory;
	FString Scenario;
	FString BenchCsvPath;
	FTSTicker::FDelegateHandle Ticker;
	double Elapsed = 0.0;
	double WaitedFor = 0.0;
	double BenchDuration = 0.0;
	double BenchStartWall = 0.0;
	double LastFrameWall = 0.0;
	int32 NextStep = 0;
	int32 NextStill = 0;
	double QuitAt = -1.0;
	bool bBenchmark = false;
	bool bReviewCameraApplied = false;
	bool bSettled = false;
};
