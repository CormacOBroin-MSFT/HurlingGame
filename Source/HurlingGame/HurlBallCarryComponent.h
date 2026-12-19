#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlTackleTuning.h"
#include "HurlingKinesthetics.h"
#include "HurlBallCarryComponent.generated.h"

/** The ball you hold: hand and hurley sockets, the carried ball's position, the cosmetic snap and the solo. */
UCLASS()
class UHurlBallCarryComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	/** The solo-flag head of AHurlingPlayer::ApplyDriveInput: the held solo input this frame. */
	void NoteSoloInput(bool bSolo);
	void BeginSoloInput();
	void ReleaseSoloInput() { bSoloHeld = false; if (!bSoloInputHeld) { bSoloSuppressedUntilRelease = false; } }
	bool TrySolo();
	void NotifyHandReturnsExhausted();
	void AdvanceSolo(float DeltaSeconds);
	void ResetSolo();
	/** Tick step: holding the solo input flows onto the bas as soon as possession and stance permit. */
	void StepHeldSolo();

	FVector SocketWorld(FName Socket) const;
	FVector GetCarryHandWorld() const;
	FVector GetHurleyGripWorld() const;
	FVector GetHurleyBasWorld() const;
	FVector GetHurleyBasFaceWorld() const;
	FTransform CarryMeshTransform() const;
	FVector CarryPosition() const;
	/** Cosmetic only: keeps the carried sliotar on the freshly evaluated hand or bas and captures the toss start. */
	void SnapBallToHand();
	EHurlTackleBallState GetTackleBallState() const;
	float GetTimeToBasContactSec() const;

	bool IsSoloing() const { return SoloAge.IsSet(); }
	const TOptional<float>& GetSoloAge() const { return SoloAge; }
	float GetAISoloHoldRemaining() const { return AISoloHoldRemaining; }
	bool IsSoloHeld() const { return bSoloHeld; }
	bool IsSoloInputHeld() const { return bSoloInputHeld; }
	bool IsSoloSuppressedUntilRelease() const { return bSoloSuppressedUntilRelease; }
	bool IsSoloBasContact() const { return bSoloBasContact; }
	float GetSoloBalanceSec() const { return SoloBalanceSec; }
	const FHurlingSoloRhythm& GetSoloRhythm() const { return SoloRhythm; }
	const FVector& GetSoloFaceInGrip() const { return SoloFaceInGrip; }

private:
	FVector SoloBasPosition() const;
	bool CanReturnSoloToHand() const;

	TOptional<float> SoloAge;
	float AISoloHoldRemaining = 0.f;
	bool bSoloHeld = false;
	bool bSoloInputHeld = false;
	bool bSoloSuppressedUntilRelease = false;
	bool bSoloBasContact = false;
	float SoloBalanceSec = 0.f;
	FHurlingSoloRhythm SoloRhythm;
	FVector SoloFaceInGrip = FVector::ZeroVector;
};
