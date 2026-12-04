#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "HurlingPractice.h"
#include "HurlingPracticeMode.generated.h"

class AHurlingPitch;
class AHurlingPlayer;
class AHurlingPracticeController;
class AHurlingSliotar;
enum class EHurlerRole : uint8;

UCLASS()
class AHurlingPracticeMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AHurlingPracticeMode();
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void RestartPlayer(AController* NewPlayer) override;
	AHurlingSliotar* GetSliotar() const { return Sliotar; }
	bool IsContactDrill() const { return bContactDrill; }
	bool IsClearanceComing() const;
	const HurlingPractice::FContest& GetContest() const { return Contest; }
	AHurlingPlayer* GetTeammate(const AHurlingPlayer& Player) const;
	const TArray<TObjectPtr<AHurlingPlayer>>& GetDefenders() const { return Defenders; }
	AHurlingPlayer* GetKeeper() const;
	AHurlingPlayer* FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;

	void SetContactDrill(AHurlingPracticeController& Controller, bool bEnabled);
	void ResetDrill(AHurlingPracticeController& Controller, bool bDefending);
	void SwitchSupport(AHurlingPracticeController& Controller);
	void LinkPass(AHurlingPlayer& Passer, const FVector& Direction);
	void ResolveContact(AHurlingPlayer& Initiator, HurlingPractice::EContact Action, const FVector& Approach);
	bool ContestFlight(const FVector& Previous, const FVector& Current);
	void OnCollection(AHurlingPlayer& Collector);

private:
	virtual void Tick(float DeltaSeconds) override;
	bool SpawnDrillPlayers();
	AHurlingPlayer* SpawnHurler(const FTransform& Transform, EHurlerRole InRole);
	void NotifyPlayer(const TCHAR* Cue) const;
	void TickSupport(AHurlingPlayer& Runner, const AHurlingPlayer& Controlled, float DeltaSeconds);
	AHurlingPlayer* ClosestDefender(const FVector& Position, const FVector& Facing = FVector::ZeroVector,
		const AHurlingPlayer* Preferred = nullptr) const;
	void TickDefenders(float DeltaSeconds);
	void TickKeeper(float DeltaSeconds);

	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<AHurlingPitch> Pitch;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Captain;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Teammate;

	UPROPERTY()
	TArray<TObjectPtr<AHurlingPlayer>> Defenders;

	UPROPERTY()
	TObjectPtr<AHurlingPlayer> Keeper;

	bool bContactDrill = true;
	bool bRepEngaged = false;
	HurlingPractice::FContest Contest;
	FVector PassRunTarget = FVector::ZeroVector;
	TWeakObjectPtr<AHurlingPlayer> PressingDefender;
	float RivalCarryTime = 0.f;
	float PressureTime = 0.f;
	float KeeperShotAge = 0.f;
	double KeeperSetY = 0.0;
};
