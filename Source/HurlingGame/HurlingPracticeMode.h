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
enum class EPracticeDrill : uint8 { FirstTouch, Contact, Solo };

UCLASS()
class AHurlingPracticeMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AHurlingPracticeMode();
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void RestartPlayer(AController* NewPlayer) override;
	AHurlingSliotar* GetSliotar() const { return Sliotar; }
	bool IsContactDrill() const { return Drill != EPracticeDrill::Solo; }
	bool IsFirstTouchDrill() const { return Drill == EPracticeDrill::FirstTouch; }
	bool IsRepFinished() const { return RepResult != nullptr; }
	const TCHAR* GetRepResult() const { return RepResult; }
	float GetRepTimeLeft() const { return RepTimeLeft; }
	bool IsClearanceComing() const;
	const HurlingPractice::FContest& GetContest() const { return Contest; }
	AHurlingPlayer* GetTeammate(const AHurlingPlayer& Player) const;
	const TArray<TObjectPtr<AHurlingPlayer>>& GetDefenders() const { return Defenders; }
	AHurlingPlayer* GetKeeper() const;
	AHurlingPlayer* FindReceiver(const AHurlingPlayer& Passer, const FVector& Direction) const;

	void SetDrill(AHurlingPracticeController& Controller, EPracticeDrill NewDrill);
	void CycleDrill(AHurlingPracticeController& Controller);
	void ResetDrill(AHurlingPracticeController& Controller, bool bDefending);
	void SwitchSupport(AHurlingPracticeController& Controller);
	void LinkPass(AHurlingPlayer& Passer, const FVector& Direction);
	void ResolveContact(AHurlingPlayer& Initiator, HurlingPractice::EContact Action, const FVector& Approach);
	bool ContestFlight(const FVector& Previous, const FVector& Current);
	void OnCollection(AHurlingPlayer& Collector);
	void OnScore();

private:
	virtual void Tick(float DeltaSeconds) override;
	bool SpawnDrillPlayers();
	AHurlingPlayer* SpawnHurler(const FTransform& Transform, EHurlerRole InRole, int32 ShirtNumber);
	void NotifyPlayer(const TCHAR* Cue) const;
	void TickSupport(AHurlingPlayer& Runner, const AHurlingPlayer& Controlled, float DeltaSeconds);
	AHurlingPlayer* ClosestDefender(const FVector& Position, const FVector& Facing = FVector::ZeroVector,
		const AHurlingPlayer* Preferred = nullptr) const;
	void TickDefenders(float DeltaSeconds);
	bool TickFirstTouch(float DeltaSeconds, const AHurlingPlayer& Controlled);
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

	EPracticeDrill Drill = EPracticeDrill::FirstTouch;
	bool bRepStarted = false;
	float RepTimeLeft = 30.f;
	const TCHAR* RepResult = nullptr;
	bool bRepEngaged = false;
	HurlingPractice::FContest Contest;
	FVector PassRunTarget = FVector::ZeroVector;
	TWeakObjectPtr<AHurlingPlayer> PressingDefender;
	float RivalCarryTime = 0.f;
	float PressureTime = 0.f;
	float KeeperShotAge = 0.f;
	double KeeperSetY = 0.0;
};
