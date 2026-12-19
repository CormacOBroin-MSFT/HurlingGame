#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlTackleTuning.h"
#include "HurlerAnim.h"
#include "HurlingKinesthetics.h"
#include "HurlingPractice.h"
#include "HurlTackleComponent.generated.h"

/** Tackles made and taken: the contact in progress, the jockey and the shoulder battle (jostle). */
UCLASS()
class UHurlTackleComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	bool StartContact(HurlingPractice::EContact Action);
	EHurlTackleKind PreviewStickTackle(const AHurlingPlayer*& OutTarget, bool& bOutInReach) const;
	float GetTackleTimingErrorSec(EHurlTackleKind Kind) const;
	bool IsJockeying() const;
	bool IsJockeySet() const;
	void PlayTackleClip(EHurlerClip Clip);
	void Shoulder();
	void GroundFlick();
	bool TickJostleWith(AHurlingPlayer& Defender, float DeltaSeconds);
	void ReceiveContact(const FVector& VelocityDelta, float Recovery);
	void SetJockeyInput(bool bHeld) { bJockeyInput = bHeld; }

	/** Tick steps: the jostle's decay when no shoulder battle ran this frame, the jockey hold, the contact in progress. */
	void StepJostleDecay(float DeltaSeconds);
	void StepJockey(float DeltaSeconds);
	void StepContact(float DeltaSeconds);

	HurlingPractice::EContact GetContact() const { return Contact; }
	float GetContactAge() const { return ContactAge; }
	bool IsContactPending() const { return bContactPending; }
	const FVector& GetContactMomentum() const { return ContactMomentum; }
	EHurlerClip GetContactClip() const { return ContactClip; }
	const AHurlingPlayer* GetContactTarget() const;
	EHurlTackleKind GetContactTackleKind() const { return ContactTackleKind; }
	bool WasContactFromJockey() const { return bContactFromJockey; }
	bool IsJockeyInput() const { return bJockeyInput; }
	float GetJockeyHeldSec() const { return JockeyHeldSec; }
	const FHurlingJostleState& GetJostleState() const { return JostleState; }
	bool IsJostledThisTick() const { return bJostledThisTick; }

private:
	HurlingPractice::EContact Contact = HurlingPractice::EContact::None;
	float ContactAge = 0.f;
	bool bContactPending = false;
	FVector ContactMomentum = FVector::ZeroVector;
	EHurlerClip ContactClip = EHurlerClip::None;
	TWeakObjectPtr<const AHurlingPlayer> ContactTarget;
	EHurlTackleKind ContactTackleKind = EHurlTackleKind::None;
	bool bContactFromJockey = false;
	/** LT jockey: held this frame, and how long the stance (or an AI marker's close tracking) has been held. */
	bool bJockeyInput = false;
	float JockeyHeldSec = 0.f;
	FHurlingJostleState JostleState;
	bool bJostledThisTick = false;
};
