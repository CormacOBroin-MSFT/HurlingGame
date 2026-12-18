#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlPlaytestSim.generated.h"

class AHurlPlayerCameraManager;
class AHurlingPracticeMode;
class AHurlingPlayer;

namespace HurlPlaytest
{
	struct FRunOptions
	{
		int32 Matches = 0;
		double Minutes = 0.0;
		int32 Seed = 0;

		static bool Parse(const TArray<FString>& Args, FRunOptions& Out);
	};

	FVector2D ThrowInForSeed(int32 Seed);

	struct FMatchStats
	{
		static constexpr int32 BandCount = 4;
		static const TCHAR* CsvHeader();
		static int32 ShotBand(double DistanceCm);

		void Collect(double Now);
		void Release(double Now);
		void AbandonPossession() { ReceivedAt.Reset(); }
		void StartPass(const FVector& At, bool bHome);
		void EndPass(const FVector& At, TOptional<bool> CatchTeam = {});
		void StartShot(double DistanceCm, bool bGoal);
		void EndShot(bool bScored = false, bool bSaved = false);
		FString CsvRow(int32 Match, int32 Seed, double Minutes) const;

		int32 Passes = 0;
		int32 Completed = 0;
		int32 PassBands[BandCount] = {};
		int32 LongPasses = 0;
		int32 Switches[2] = {};
		int32 Shots[BandCount] = {};
		int32 Scores[BandCount] = {};
		int32 GoalAttempts = 0;
		int32 GoalAttemptSaves = 0;
		int32 Saves = 0;
		int32 Tackles = 0;
		int32 TacklesWon = 0;
		int32 TackleFouls = 0;
		int32 HandlingFouls = 0;
		int32 JostleSpills = 0;
		TArray<double> ReleaseTimes;

	private:
		TOptional<double> ReceivedAt;
		TOptional<FVector> PassOrigin;
		bool bHomePass = false;
		int32 ActiveShotBand = INDEX_NONE;
		bool bGoalShot = false;
	};
}

UCLASS()
class UHurlPlaytestSim final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Deinitialize() override;

	static HurlPlaytest::FMatchStats* ActiveStats(UWorld* World);
	void Start(const TArray<FString>& Args);
	bool Advance(AHurlingPracticeMode& Mode);
	void CaptureCamera(const AHurlPlayerCameraManager& Camera, const AHurlingPlayer* ActivePlayer, float DeltaSeconds);

private:
	bool FlushCamera();
	void Finish(AHurlingPracticeMode* Mode, bool bWriteResults);

	HurlPlaytest::FRunOptions Options;
	HurlPlaytest::FMatchStats Stats;
	TUniquePtr<FArchive> CameraFile;
	FString StatsPath;
	FString CameraPath;
	FString CameraBuffer;
	FString Rows;
	int32 Match = 0;
	int32 Frame = 0;
	double MatchElapsed = 0.0;
	bool bRunning = false;
	bool bQuitOnFinish = false;
};
