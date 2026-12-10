#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingMatch.h"
#include "HurlDeadBallCameraRig.generated.h"

class ACineCameraActor;
class AHurlingPlayer;
class APlayerController;

/**
 * Step 6: Dedicated dead-ball ACineCameraActors per restart type (Free, 65, Sideline, Penalty).
 * Hard-cut to on stoppage; smoothly blended back to the broadcast rail (0.4-0.6 s) on strike.
 */
UCLASS()
class HURLINGGAME_API AHurlDeadBallCameraRig : public AActor
{
	GENERATED_BODY()

public:
	AHurlDeadBallCameraRig();

	/** Ensures the 4 restart ACineCameraActors exist in the world (idempotent). */
	void EnsureCamerasSpawned();

	/**
	 * Positions the restart's ACineCameraActor behind the taker framing the posts (Free/65/Penalty)
	 * or infield receivers (Sideline), then hard-cuts to it via SetViewTargetWithBlend(Cam, 0.f).
	 */
	ACineCameraActor* ActivateForRestart(
		APlayerController* PC,
		HurlingMatch::ERestart RestartType,
		const AHurlingPlayer* Taker,
		const FVector& Spot,
		double AttackEnd);

	/** Blends smoothly (0.4-0.6 s) from the dead-ball cine camera back to the player/broadcast target. */
	void BlendBackToBroadcast(APlayerController* PC, AActor* BroadcastTarget, float BlendSeconds = 0.50f);

	bool IsActiveDeadBallCamera(const AActor* ViewTarget) const;
	HurlingMatch::ERestart GetActiveRestartType() const { return ActiveRestart; }
	ACineCameraActor* GetCameraForRestart(HurlingMatch::ERestart RestartType) const;

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	ACineCameraActor* SpawnCineCamera(const TCHAR* Name);

	UPROPERTY(Transient)
	TObjectPtr<ACineCameraActor> FreeCam;

	UPROPERTY(Transient)
	TObjectPtr<ACineCameraActor> SixtyFiveCam;

	UPROPERTY(Transient)
	TObjectPtr<ACineCameraActor> SidelineCam;

	UPROPERTY(Transient)
	TObjectPtr<ACineCameraActor> PenaltyCam;

	HurlingMatch::ERestart ActiveRestart = HurlingMatch::ERestart::None;
};
