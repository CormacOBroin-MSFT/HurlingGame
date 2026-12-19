#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlerAnim.h"
#include "HurlingMotionMatcher.h"
#include "HurlingSkillChooser.h"
#include "HurlAnimDriverComponent.generated.h"

/**
 * Game-thread animation driver: action choice, blends, look, lean, skid, the legacy matcher, the skill overlay, reactions and
 * the keeper stance, handed to UHurlerAnimInstance::SetInput.
 */
UCLASS()
class UHurlAnimDriverComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	void UpdateAnimation(float DeltaSeconds);
	/** The Tick step that advances (or ends) the skill overlay. */
	void StepSkillOverlay(float DeltaSeconds);
	bool IsKeeperOnTheBall() const;
	bool IsInKeeperGoalStance() const;
	void StartSkillOverlay(const FHurlingSkillEntry* Entry, float LowerWeight = 0.35f, bool bLoop = false,
		const FVector& InterceptWorld = FVector::ZeroVector, bool bUseReachWarp = false);
	void ClearSkillOverlay();
	void PlayReaction(EHurlerClip Clip);
	void CelebrateScore(bool bGoal);
	void Concede();
	void ReactToSave(const FVector& ContactPoint, double ParrySide);
	void NotifyHookAttempt(bool bFromBehind);

	float GetGaitPhase() const { return GaitPhase; }
	float GetGuardPhase() const { return GuardPhase; }
	float GetIdlePhase() const { return IdlePhase; }
	float GetCarryBlend() const { return CarryBlend; }
	float GetGuardBlend() const { return GuardBlend; }
	float GetActionBlend() const { return ActionBlend; }
	EHurlerClip GetActionClip() const { return ActionClip; }
	float GetActionTime() const { return ActionTime; }
	float GetActionLower() const { return ActionLower; }
	float GetLookBlend() const { return LookBlend; }
	const FVector& GetLookLocal() const { return LookLocal; }
	float GetLeanForward() const { return LeanForward; }
	float GetLeanRight() const { return LeanRight; }
	float GetPreviousSpeed() const { return PreviousSpeed; }
	float GetPreviousYaw() const { return PreviousYaw; }
	float GetPreviousYawRateDegS() const { return PreviousYawRateDegS; }
	float GetSkidCooldown() const { return SkidCooldown; }
	const FHurlingMotionMatcherState& GetMotionMatcherState() const { return MotionMatcher; }
	double GetKeeperStanceHeldUntil() const { return KeeperStanceHeldUntil; }
	float GetKeeperStanceBlend() const { return KeeperStanceBlend; }
	const FHurlingSkillEntry* GetActiveSkillEntry() const { return ActiveSkillEntry; }
	FName GetActiveSkillId() const { return ActiveSkillEntry ? ActiveSkillEntry->Id : NAME_None; }
	float GetActiveSkillAge() const { return ActiveSkillAge; }
	float GetActiveSkillLower() const { return ActiveSkillLower; }
	bool IsActiveSkillLoop() const { return bActiveSkillLoop; }
	bool IsActiveSkillReachWarp() const { return bActiveSkillReachWarp; }
	float GetStrikeOverlayPelvisAlpha() const { return StrikeOverlayPelvisAlpha; }
	const FVector& GetActiveBallInterceptWorld() const { return ActiveBallInterceptWorld; }
	float GetSaveTime() const { return SaveTime; }
	double GetSaveSide() const { return SaveSide; }
	double GetSaveHeight() const { return SaveHeight; }
	EHurlerClip GetReactionClip() const { return ReactionClip; }
	float GetReactionAge() const { return ReactionAge; }
	float GetHitAge() const { return HitAge; }
	float GetHitSide() const { return HitSide; }

private:
	struct FActionChoice
	{
		EHurlerClip Clip = EHurlerClip::None;
		float Time = 0.f;
		float Lower = 0.f;
	};

	FActionChoice ChooseAction() const;

	// Animation state, driven on the game thread and handed to UHurlerAnimInstance each tick.
	float GaitPhase = 0.f;
	float GuardPhase = 0.f;
	float IdlePhase = 0.f;
	float CarryBlend = 0.f;
	float GuardBlend = 0.f;
	float ActionBlend = 0.f;
	EHurlerClip ActionClip = EHurlerClip::None;
	float ActionTime = 0.f;
	float ActionLower = 0.f;
	float LookBlend = 0.f;
	FVector LookLocal = FVector::ZeroVector;
	float LeanForward = 0.f;
	float LeanRight = 0.f;
	float PreviousSpeed = 0.f;
	float PreviousYaw = 0.f;
	float PreviousYawRateDegS = 0.f;
	float SkidCooldown = 0.f;
	FHurlingMotionMatcherState MotionMatcher;
	/** fix-visual-qa-1 V6: world time until which the keeper stays out of his goal stance after his last touch, charge or
	 *  swing, and the stance's blend (1 = in the stance) for the carry layer, foot lock and foot placement. */
	double KeeperStanceHeldUntil = -1.0;
	float KeeperStanceBlend = 0.f;
	const FHurlingSkillEntry* ActiveSkillEntry = nullptr;
	float ActiveSkillAge = 0.f;
	float ActiveSkillLower = 0.35f;
	bool bActiveSkillLoop = false;
	bool bActiveSkillReachWarp = false;
	/** 1 while a hurley Strike overlay is pending, easing to 0 after the release (scales the overlay's pelvis rotation). */
	float StrikeOverlayPelvisAlpha = 0.f;
	FVector ActiveBallInterceptWorld = FVector::ZeroVector;
	float SaveTime = 0.f;
	double SaveSide = 0.0;
	double SaveHeight = 0.0;
	EHurlerClip ReactionClip = EHurlerClip::None;
	float ReactionAge = 10.f;
	float HitAge = 10.f;
	float HitSide = 0.f;
};
