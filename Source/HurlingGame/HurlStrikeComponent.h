#pragma once

#include "CoreMinimal.h"
#include "HurlPassingTuning.h"
#include "HurlPlayerPart.h"
#include "HurlTackleTuning.h"
#include "HurlerAnim.h"
#include "HurlingPractice.h"
#include "HurlStrikeComponent.generated.h"

/** Swing execution: clip choice, the toss warp, strike footwork, the pop-up, the contact point, the release and the launch. */
UCLASS()
class UHurlStrikeComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	/** Tick steps: begin the queued swing or advance the current one; launch the sliotar once the strike reaches contact
	 *  (the last statement of AHurlingPlayer::Tick). */
	void StepSwing(float DeltaSeconds);
	void StepRelease();

	void FinishStrike();
	void StopStrikeTravel();
	float StrikeClipTime() const;
	/** Real seconds the current strike clip takes between two clip times (the toss window slows the loading phase). */
	float StrikeRealSeconds(float FromClip, float ToClip) const { return TossWarp.RealSeconds(FromClip, ToClip); }
	void StartPopUpStrike();
	bool CanHandPassTo(const AHurlingPlayer* Receiver) const;
	bool IsTossingSliotar() const;
	float GetStrikeTimeToContactSec() const;
	HurlingPractice::EStrikeStance GetCurrentStrikeStance() const;
	void SetStrikeOverlayOverrideForTest(FName SkillId) { StrikeOverlayOverride = SkillId; }

	const FVector& GetSwingDirection() const { return SwingDirection; }
	const TWeakObjectPtr<AHurlingPlayer>& GetStrikeReceiver() const { return StrikeReceiver; }
	EHurlerClip GetSwingClip() const { return SwingClip; }
	float GetStrikeEntryAt() const { return StrikeEntryAt; }
	float GetStrikeContactAt() const { return StrikeContactAt; }
	float GetStrikeEndAt() const { return StrikeEndAt; }
	float GetStrikeTravelEndAt() const { return StrikeTravelEndAt; }
	uint16 GetStrikeTravelId() const { return StrikeTravelId; }
	bool IsStrikeRun() const { return bStrikeRun; }
	const FHurlStrikeTossWarp& GetTossWarp() const { return TossWarp; }
	float GetTossWindowSec() const { return TossWindowSec; }
	const FVector& GetTossStartLocal() const { return TossStartLocal; }
	bool IsStrikeFromSolo() const { return bStrikeFromSolo; }
	bool IsPopUpStrike() const { return bPopUpStrike; }
	/** A strike or pass played straight off the hurley from the solo (same as IsPopUpStrike). */
	bool IsStrikingOffHurley() const { return bPopUpStrike; }
	bool IsPopUpRun() const { return bPopUpRun; }
	float GetPopUpElapsed() const { return PopUpElapsed; }
	float GetPopUpLead() const { return PopUpLead; }
	float GetPopUpStrikeLead() const { return PopUpStrikeLead; }
	const FVector& GetPopUpStartLocal() const { return PopUpStartLocal; }
	const FVector& GetPopUpContactLocal() const { return PopUpContactLocal; }
	float GetStrikeLaunchSpeed() const { return StrikeLaunchSpeed; }
	float GetStrikeAge() const { return StrikeAge; }
	EHurlSwing GetSwing() const { return Swing; }
	bool IsReleasePending() const { return bReleasePending; }
	bool IsHandPassSwing() const { return bHandPassSwing; }
	EHurlPassKind GetSwingPassKind() const { return SwingPassKind; }
	FName GetStrikeOverlayOverride() const { return StrikeOverlayOverride; }

private:
	void BeginStrike();
	void AdvanceStrike(float DeltaSeconds);
	void StartStrikeTravel();
	EHurlerClip StrikeClip(ESwing InSwing, bool bRun, bool bHandPass) const;
	/** The strike's authored contact point in world space, independent of the evaluated pose. */
	FVector StrikeContactWorld() const;
	/** Launches the sliotar from the contact point once the strike reaches contact; runs at the end of Tick. */
	void ReleaseStrike();
	void PlayBall();

	FVector SwingDirection = FVector::ForwardVector;
	TWeakObjectPtr<AHurlingPlayer> StrikeReceiver;
	EHurlerClip SwingClip = EHurlerClip::None;
	float StrikeEntryAt = 0.f;
	float StrikeContactAt = 0.f;
	float StrikeEndAt = 0.f;
	float StrikeTravelEndAt = 0.f;
	uint16 StrikeTravelId = 0;
	bool bStrikeRun = false;
	/** Phase 6 strike toss window: slows the clip between the toss and the top of the backswing. */
	FHurlStrikeTossWarp TossWarp;
	float TossWindowSec = 0.f;
	FVector TossStartLocal = FVector::ZeroVector;
	bool bStrikeFromSolo = false;
	// Strike from the solo: the bas pops the sliotar up towards chest height and the strike meets it off the hurley.
	bool bPopUpStrike = false;
	bool bPopUpRun = false;
	float PopUpElapsed = 0.f;
	float PopUpLead = 0.f;
	float PopUpStrikeLead = 0.f;
	FVector PopUpStartLocal = FVector::ZeroVector;
	FVector PopUpContactLocal = FVector::ZeroVector;
	float StrikeLaunchSpeed = 0.f;
	float StrikeAge = 0.f;
	ESwing Swing = ESwing::None;
	bool bReleasePending = false;
	bool bHandPassSwing = false;
	EHurlPassKind SwingPassKind = EHurlPassKind::Standard;
	FName StrikeOverlayOverride = NAME_None;
};
