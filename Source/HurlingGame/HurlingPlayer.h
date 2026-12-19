#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "HurlAITuning.h"
#include "HurlAnimDriverComponent.h"
#include "HurlAppearanceComponent.h"
#include "HurlBallCarryComponent.h"
#include "HurlFieldingComponent.h"
#include "HurlLocomotionComponent.h"
#include "HurlPassingTuning.h"
#include "HurlStrikeComponent.h"
#include "HurlStrikeIntentComponent.h"
#include "HurlTackleComponent.h"
#include "HurlTackleTuning.h"
#include "HurlerAnim.h"
#include "HurlingKinesthetics.h"
#include "HurlingMotionMatcher.h"
#include "HurlingPractice.h"
#include "HurlingSkillChooser.h"
#include "HurlingPlayer.generated.h"

class AHurlingPracticeMode;
class AHurlingPracticeController;
class AHurlingSliotar;
class UCameraComponent;
class UHurlMetaHumanRigComponent;
class UMaterialInterface;
class USkeletalMesh;
class USpringArmComponent;

enum class EHurlerRole : uint8 { Captain, Support, Visitor, Keeper, HomeKeeper };

struct FHurlAIReceptionState
{
	EHurlReceptionKind Kind = EHurlReceptionKind::None;
	float ControlRemainingSec = 0.f;
	float DecisionRemainingSec = 0.f;
	float TimeOnBallSec = 0.f;
	float ActionCooldownSec = 0.f;
	bool bArrivedInAir = false;
	float ArrivalHeightCm = 0.f;
	bool bFirstTimeStrikeRolled = false;
	bool bFirstTimeStrikeApproved = false;

	void Reset()
	{
		*this = FHurlAIReceptionState{};
	}
};

struct FHurlAIScannedTeammate
{
	TWeakObjectPtr<const AHurlingPlayer> Player;
	double ScannedAtSec = -100.0;
};

UCLASS()
class AHurlingPlayer final : public ACharacter
{
	GENERATED_BODY()

public:
	AHurlingPlayer();
	void ApplyDriveInput(const FVector2D& RawStick, float RawSprint, bool bGuard, float DeltaSeconds, bool bSolo = false);
	void GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds, bool bWantsSprint = false);
	/** AI timed run: steer at Destination holding SpeedCmS (capped by this hurler's top speed and stamina). */
	void RunTimedTo(const FVector& Destination, float SpeedCmS, float DeltaSeconds);
	/** Fastest this hurler can run right now (sprint, or run pace when exhausted; cm/s). */
	float GetMaxRunSpeed() const;
	void SetDrillRole(EHurlerRole InRole, int32 InShirtNumber) { DrillRole = InRole; ShirtNumber = InShirtNumber; }
	void SetMatchClub(int32 ClubIndex);
	void ApplyTeamLook();
	UHurlMetaHumanRigComponent* GetMetaHumanRig() const { return MetaHumanRig; }
	UHurlAppearanceComponent* GetAppearance() const { return AppearancePart; }
	UHurlLocomotionComponent* GetLocomotion() const { return LocomotionPart; }
	UHurlAnimDriverComponent* GetAnimDriver() const { return AnimDriverPart; }
	UHurlTackleComponent* GetTackle() const { return TacklePart; }
	UHurlFieldingComponent* GetFielding() const { return FieldingPart; }
	UHurlBallCarryComponent* GetBallCarry() const { return BallCarryPart; }
	UHurlStrikeComponent* GetStrike() const { return StrikePart; }
	UHurlStrikeIntentComponent* GetStrikeIntent() const { return StrikeIntentPart; }
	bool IsUsingMetaHumanRig() const;
	/** Visual body center derived from the rendered skeletal mesh (never the raw collision capsule). */
	FVector GetVisualFocusLocation() const;
	bool IsHome() const { return DrillRole == EHurlerRole::Captain || DrillRole == EHurlerRole::Support || DrillRole == EHurlerRole::HomeKeeper; }
	bool IsKeeper() const { return DrillRole == EHurlerRole::Keeper || DrillRole == EHurlerRole::HomeKeeper; }
	double AttackEnd() const;
	bool TryAIPass(const FVector& Direction);
	bool TryAIPassTo(AHurlingPlayer& Target);
	bool TryAIShot(const FVector& Direction, float Power, bool bGoal);
	bool TrySolo();
	/** Seconds the sliotar has sat balanced on the bas in the current solo. */
	float GetSoloBalanceSec() const { return BallCarryPart->GetSoloBalanceSec(); }
	bool IsSoloing() const { return BallCarryPart->IsSoloing(); }
	/** A strike or pass played straight off the hurley from the solo: the sliotar never returns to the hand. */
	bool IsStrikingOffHurley() const { return bPopUpStrike; }
	/** Called by the match ledger once the carrier spends the last legal hurley-to-hand return. */
	void NotifyHandReturnsExhausted();

	// Phase 2 AI reception control, scanning (with head-turn hook), and stamina APIs.
	void BeginAIReception(EHurlReceptionKind Kind, double NowSec, bool bUnderPressure, bool bArrivedInAir,
		float ArrivalHeightCm, const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning);
	void TickAIReception(float DeltaSeconds);
	const FHurlAIReceptionState& GetAIReceptionState() const { return AIReception; }
	FHurlAIReceptionState& GetMutableAIReceptionState() { return AIReception; }
	bool IsAIReadyToAct() const;
	float GetAITimeOnBall() const { return AIReception.TimeOnBallSec; }
	float GetAIAwareness() const { return UHurlAITuning::GetDefault().ComputePlayerAwareness(ShirtNumber, GetArchetypeIndex()); }

	void TickAIScan(float DeltaSeconds, double NowSec, const TArray<TObjectPtr<AHurlingPlayer>>& Teammates,
		const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& Tuning, FRandomStream& Rng);
	void RecordScannedTeammate(const AHurlingPlayer* Teammate, double NowSec);
	/** Be a Pro: this carrier heard the human call for the sliotar. He has seen the caller (a fresh scan) and looks round at him. */
	void HearCall(const AHurlingPlayer& Caller, double NowSec, float HeadTurnSec, float LookHeightCm);
	void SeedInitialScanCooldown(float CooldownSec) { ScanCooldownSec = FMath::Max(0.f, CooldownSec); }
	void ClearAIScanMemory();
	bool HasRecentlyScanned(const AHurlingPlayer* Teammate, double NowSec, float MemorySec) const;
	bool IsScanningHeadTurnActive() const { return ScanHeadTurnRemainingSec > 0.f; }
	FVector GetScanLookTargetWorld() const { return ScanLookWorldTarget; }

	float GetStamina() const { return LocomotionPart->GetStamina(); }
	bool IsStaminaExhausted() const { return LocomotionPart->IsStaminaExhausted(); }
	void SetStaminaForTest(float NewValue, bool bExhausted = false) { LocomotionPart->SetStaminaForTest(NewValue, bExhausted); }
	bool IsTossingSliotar() const;
	void AimSetPiece(const FVector& Direction);
	int32 GetShirtNumber() const { return ShirtNumber; }
	int32 GetMatchClub() const { return MatchClub; }
	int32 GetArchetypeIndex() const { return FMath::Max(AppearancePart->ArchetypeIndex, 0); }
	const FHurlingAthleteProfile& GetAthleteProfile() const { return FHurlingAthleteProfile::ForArchetype(GetArchetypeIndex()); }
	const FHurlingMotionMatcherState& GetMotionMatcherState() const { return AnimDriverPart->GetMotionMatcherState(); }
	const FHurlingJostleState& GetJostleState() const { return TacklePart->GetJostleState(); }
	const FHurlingFeintState& GetFeintState() const { return FeintState; }
	FName GetActiveSkillId() const { return AnimDriverPart->GetActiveSkillId(); }
	float GetActiveSkillAge() const { return AnimDriverPart->GetActiveSkillAge(); }
	EHurlerClip GetSwingClip() const { return SwingClip; }
	// Tests only: the next hurley strike plays this Strike skill overlay instead of the chooser's (NAME_None to clear).
	void SetStrikeOverlayOverrideForTest(FName SkillId) { StrikeOverlayOverride = SkillId; }
	bool TryStrikeFeint();
	bool TryJumpCatch(const FVector& TargetWorld = FVector::ZeroVector);
	bool IsHighFieldLeaping() const { return FieldingPart->IsHighFieldLeaping(); }
	bool IsHighBallOverhead(FVector* OutInterceptWorld = nullptr) const;
	bool TickJostleWith(AHurlingPlayer& Defender, float DeltaSeconds);

	// ---- Phase 6 tackling ----
	/** Clip seconds per real second of every strike clip (outside the toss window). */
	static constexpr float StrikeClipRate = HurlPlayerShared::StrikeClipRate;
	/** Where this carrier's sliotar is for a tackle (InHand, OnHurley or StrikeToss); Loose when he has none. */
	EHurlTackleBallState GetTackleBallState() const;
	/** Real seconds until the committed strike meets the ball (negative when no strike is coming). */
	float GetStrikeTimeToContactSec() const;
	/** Toss-to-contact window of the current strike (s), 0 when the strike has no toss. */
	float GetTossWindowSec() const { return TossWindowSec; }
	/** Seconds from now to the moment the solo's sliotar next sits on the bas (0 if it is there now). */
	float GetTimeToBasContactSec() const;
	/** How far a stick tackle landing now is from its ideal instant for this kind (s; negative = early). */
	float GetTackleTimingErrorSec(EHurlTackleKind Kind) const;
	/** X preview: the rival carrier X would challenge and the tackle it would play (StickAtHand = the no-tackle icon). */
	EHurlTackleKind PreviewStickTackle(const AHurlingPlayer*& OutTarget, bool& bOutInReach) const;
	/** B off the ball: the shoulder. */
	void PressShoulder() { TacklePart->Shoulder(); }
	/** LT held this frame (set by the controller before the drive input). */
	void SetJockeyInput(bool bHeld) { TacklePart->SetJockeyInput(bHeld); }
	/** The LT jockey (DefendHook) stance: facing the ball carrier at a capped shuffle. */
	bool IsJockeying() const;
	/** The stance (or an AI marker's close tracking) has been held long enough to give the tackle its jockey credit. */
	bool IsJockeySet() const;
	/** Whether the tackle in progress was pressed from a set jockey. */
	bool WasContactFromJockey() const { return TacklePart->WasContactFromJockey(); }
	/** The rival carrier the tackle in progress was pressed at while he was in reach (null if none was). */
	const AHurlingPlayer* GetContactTarget() const { return TacklePart->GetContactTarget(); }
	/** The stick tackle X called for at the press (flick, hook, block or the no-tackle swing). */
	EHurlTackleKind GetContactTackleKind() const { return TacklePart->GetContactTackleKind(); }
	/** AI marker: decides (by the same ball-state rules as the human) when to flick, hook, block or shoulder the carrier. */
	bool TickAITackle(const AHurlingPlayer& Carrier, float DeltaSeconds, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng);
	void ResetAITackle();
	/** Tackle feedback: the tackler's animation for the result, and the carrier's reaction. */
	void PlayTackleClip(EHurlerClip Clip);
	void PlayReaction(EHurlerClip Clip);
	/** Commits the tackler after the tackle resolves (whiff overreach, follow-through, struck by a swing). */
	void CommitAfterTackle(float RecoverySec) { RecoveryTime = FMath::Max(RecoveryTime, RecoverySec); }
	/** A first-time through ball: Y held before the catch keeps charging; released before it, played on the catch. */
	void ResumeThroughCharge(double StartedAt);
	void QueueReceivedThroughBall(double HeldSec);
	HurlingPractice::EStrikeStance GetCurrentStrikeStance() const;
	FColor GetHelmetColor() const { return AppearancePart->GetHelmetColor(); }
	FColor GetSkinColor() const { return AppearancePart->GetSkinColor(); }
	FColor GetHairColor() const { return AppearancePart->GetHairColor(); }
	USkeletalMesh* GetArchetypeMesh() const;
	FVector GetCarryHandWorld() const;
	FVector GetHurleyGripWorld() const;
	FVector GetHurleyBasWorld() const;
	FVector GetHurleyBasFaceWorld() const;
	void NotifyPassCatch(bool bHighField, const FVector& CatchWorld = FVector::ZeroVector);
	void NotifyHookAttempt(bool bFromBehind);
	void Pass();
	/** Y / Triangle: with the sliotar it charges a through ball (hold = power). Off the ball it does nothing here (the controller queues a first-time through ball on an incoming pass). */
	void PressThroughBall();
	void ReleaseThroughBall();
	bool IsChargingThroughBall() const { return ThroughStartedAt.IsSet(); }
	/** Through-ball meter value while Y is held (0-1). */
	float GetThroughBallPower() const;
	bool ResetAt(const FTransform& Start);
	void ResetForNewMatch();
	void ReactToSave(const FVector& ContactPoint, double ParrySide);
	void ShowCue(const TCHAR* Text);
	void ReceiveContact(const FVector& VelocityDelta, float Recovery);
	bool StartContact(HurlingPractice::EContact Action);
	void ClearToward(const FVector& Destination);
	void LoseSliotar();
	bool HasSliotar() const;
	bool IsGuarding() const;
	FVector CarryPosition() const;
	const FVector& GetDriveDirection() const { return LocomotionPart->GetDriveDirection(); }
	const AHurlingSliotar* GetSliotar() const { return Sliotar; }
	const FString& GetPracticeCue() const { return PracticeCue; }
	int32 GetPassTarget() const;
	bool IsChargingShot() const { return ShotStartedAt.IsSet(); }
	/** fix-visual-qa-1 V6: the keeper in his goal stance (the crouch set): off the ball, not the set-piece taker, not
	 *  charging or swinging, and KeeperStanceResumeSec past the last of those (a puck-out's follow-through finishes
	 *  standing). Holding the sliotar he stands and carries like any hurler. */
	bool IsInKeeperGoalStance() const;
	/** The keeper is playing the ball: holding it, the set-piece taker, charging or swinging. */
	bool IsKeeperOnTheBall() const;
	bool IsShotCommitted() const { return QueuedSwing == ESwing::Shot || (Swing == ESwing::Shot && bReleasePending); }
	void CancelShotCharge() { ShotStartedAt.Reset(); }
	float GetShotPower() const;
	bool IsGoalModifierHeld() const;
	void BeginShot();
	void EndShot();
	void ResumeShotCharge(double StartedAt);
	void QueueReceivedShot(float Power, bool bGoal, const FVector& Aim, float LoftInput = 0.f);
	/** X / Square: the contextual stick tackle on a rival carrier, the high-field leap, the scoop, or a ground flick. */
	void Scoop();
	/** Right-stick vertical while charging (-1 drive it low/flat, +1 loft it); locked in when the strike is released. */
	void SetStrikeLoftInput(float Value) { StrikeLoftInput = FMath::Clamp(Value, -1.f, 1.f); }
	float GetStrikeLoftInput() const { return StrikeLoftInput; }
	// Reactions to a score: the striker celebrates, the keeper who conceded a goal is dejected.
	void AddKitWear(float MudDelta, float GrassDelta, float SweatDelta = 0.f);
	void ResetKitWear();
	void CelebrateScore(bool bGoal);
	void Concede();
	// The keeper has gathered the sliotar.
	void GatherSliotar();

private:
	friend class UHurlPlayerPart;
	friend class UHurlAppearanceComponent;
	friend class UHurlLocomotionComponent;
	friend class UHurlAnimDriverComponent;
	friend class UHurlTackleComponent;
	friend class UHurlFieldingComponent;
	friend class UHurlBallCarryComponent;
	friend class UHurlStrikeComponent;
	friend class UHurlStrikeIntentComponent;

	using ESwing = EHurlSwing;

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* Input) override;

	void BeginSoloInput();
	void ReleaseSoloInput() { BallCarryPart->ReleaseSoloInput(); }
	void AdvanceSolo(float DeltaSeconds);
	void ResetSolo();
	void BeginStrike();
	void AdvanceStrike(float DeltaSeconds);
	void FinishStrike();
	void StartStrikeTravel();
	void StopStrikeTravel();
	/** Real seconds the current strike clip takes between two clip times (the toss window slows the loading phase). */
	float StrikeRealSeconds(float FromClip, float ToClip) const { return TossWarp.RealSeconds(FromClip, ToClip); }
	void GroundFlick();
	bool CanSwing(bool bAllowSolo = false) const;
	bool TryCollect(double Reach, double Height);
	void PlayBall();
	// Reads UHurlingLookSettings: the lens, the arm and the colour grade of this player's broadcast camera.
	void ApplyLook();

	void UpdateAnimation(float DeltaSeconds);
	float StrikeClipTime() const;
	EHurlerClip StrikeClip(ESwing InSwing, bool bRun, bool bHandPass) const;
	bool CanHandPassTo(const AHurlingPlayer* Receiver) const;
	bool CanReturnSoloToHand() const;
	void StartPopUpStrike();
	FTransform CarryMeshTransform() const;
	FVector SocketWorld(FName Socket) const;
	/** Cosmetic only: keeps the carried sliotar on the freshly evaluated hand or bas and captures the toss start. */
	void SnapBallToHand();
	/** The strike's authored contact point in world space, independent of the evaluated pose. */
	FVector StrikeContactWorld() const;
	/** Launches the sliotar from the contact point once the strike reaches contact; runs at the end of Tick. */
	void ReleaseStrike();

	void StartSkillOverlay(const FHurlingSkillEntry* Entry, float LowerWeight = 0.35f, bool bLoop = false,
		const FVector& InterceptWorld = FVector::ZeroVector, bool bUseReachWarp = false);
	void ClearSkillOverlay();
	void ProcessInputBuffer();

	UPROPERTY()
	TObjectPtr<AHurlingPracticeMode> PracticeMode;

	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<USpringArmComponent> BroadcastArm;

	UPROPERTY()
	TObjectPtr<UCameraComponent> BroadcastCamera;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlMetaHumanRigComponent> MetaHumanRig = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlAppearanceComponent> AppearancePart;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlLocomotionComponent> LocomotionPart;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlAnimDriverComponent> AnimDriverPart;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlTackleComponent> TacklePart;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlFieldingComponent> FieldingPart;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlBallCarryComponent> BallCarryPart;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlStrikeComponent> StrikePart;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHurlStrikeIntentComponent> StrikeIntentPart;

	// Hub accessors (generated): state one part reads or writes and another owns, re-pointed when the owner moves.
	FVector& HubDriveDirection() { return LocomotionPart->DriveDirection; }
	const FVector& HubDriveDirection() const { return LocomotionPart->DriveDirection; }
	FVector& HubDesiredMoveVelocity() { return LocomotionPart->DesiredMoveVelocity; }
	const FVector& HubDesiredMoveVelocity() const { return LocomotionPart->DesiredMoveVelocity; }
	const FHurlingSkillEntry*& HubActiveSkillEntry() { return AnimDriverPart->ActiveSkillEntry; }
	const FHurlingSkillEntry* const& HubActiveSkillEntry() const { return AnimDriverPart->ActiveSkillEntry; }
	float& HubHitAge() { return AnimDriverPart->HitAge; }
	const float& HubHitAge() const { return AnimDriverPart->HitAge; }
	float& HubHitSide() { return AnimDriverPart->HitSide; }
	const float& HubHitSide() const { return AnimDriverPart->HitSide; }
	EHurlerClip& HubReactionClip() { return AnimDriverPart->ReactionClip; }
	const EHurlerClip& HubReactionClip() const { return AnimDriverPart->ReactionClip; }
	float& HubReactionAge() { return AnimDriverPart->ReactionAge; }
	const float& HubReactionAge() const { return AnimDriverPart->ReactionAge; }
	HurlingPractice::EContact& HubContact() { return TacklePart->Contact; }
	const HurlingPractice::EContact& HubContact() const { return TacklePart->Contact; }
	float& HubContactAge() { return TacklePart->ContactAge; }
	const float& HubContactAge() const { return TacklePart->ContactAge; }
	EHurlerClip& HubContactClip() { return TacklePart->ContactClip; }
	const EHurlerClip& HubContactClip() const { return TacklePart->ContactClip; }
	TOptional<float>& HubSoloAge() { return BallCarryPart->SoloAge; }
	const TOptional<float>& HubSoloAge() const { return BallCarryPart->SoloAge; }
	FHurlingSoloRhythm& HubSoloRhythm() { return BallCarryPart->SoloRhythm; }
	const FHurlingSoloRhythm& HubSoloRhythm() const { return BallCarryPart->SoloRhythm; }
	float& HubScoopAge() { return FieldingPart->ScoopAge; }
	const float& HubScoopAge() const { return FieldingPart->ScoopAge; }
	bool& HubScoopRun() { return FieldingPart->bScoopRun; }
	const bool& HubScoopRun() const { return FieldingPart->bScoopRun; }
	FVector& HubScoopOrigin() { return FieldingPart->ScoopOrigin; }
	const FVector& HubScoopOrigin() const { return FieldingPart->ScoopOrigin; }
	ESwing& HubSwing() { return Swing; }
	const ESwing& HubSwing() const { return Swing; }
	bool& HubReleasePending() { return bReleasePending; }
	const bool& HubReleasePending() const { return bReleasePending; }
	float& HubStrikeAge() { return StrikeAge; }
	const float& HubStrikeAge() const { return StrikeAge; }
	float& HubStrikeContactAt() { return StrikeContactAt; }
	const float& HubStrikeContactAt() const { return StrikeContactAt; }
	float& HubStrikeEntryAt() { return StrikeEntryAt; }
	const float& HubStrikeEntryAt() const { return StrikeEntryAt; }
	EHurlerClip& HubSwingClip() { return SwingClip; }
	const EHurlerClip& HubSwingClip() const { return SwingClip; }
	bool& HubHandPassSwing() { return bHandPassSwing; }
	const bool& HubHandPassSwing() const { return bHandPassSwing; }
	bool& HubPopUpStrike() { return bPopUpStrike; }
	const bool& HubPopUpStrike() const { return bPopUpStrike; }
	float& HubStrikeTravelEndAt() { return StrikeTravelEndAt; }
	const float& HubStrikeTravelEndAt() const { return StrikeTravelEndAt; }
	uint16& HubStrikeTravelId() { return StrikeTravelId; }
	const uint16& HubStrikeTravelId() const { return StrikeTravelId; }
	FVector& HubTossStartLocal() { return TossStartLocal; }
	const FVector& HubTossStartLocal() const { return TossStartLocal; }
	float& HubPopUpElapsed() { return PopUpElapsed; }
	const float& HubPopUpElapsed() const { return PopUpElapsed; }
	float& HubPopUpLead() { return PopUpLead; }
	const float& HubPopUpLead() const { return PopUpLead; }
	float& HubPopUpStrikeLead() { return PopUpStrikeLead; }
	const float& HubPopUpStrikeLead() const { return PopUpStrikeLead; }
	FVector& HubPopUpStartLocal() { return PopUpStartLocal; }
	const FVector& HubPopUpStartLocal() const { return PopUpStartLocal; }
	FVector& HubPopUpContactLocal() { return PopUpContactLocal; }
	const FVector& HubPopUpContactLocal() const { return PopUpContactLocal; }
	bool& HubStrikeFromSolo() { return bStrikeFromSolo; }
	const bool& HubStrikeFromSolo() const { return bStrikeFromSolo; }
	ESwing& HubQueuedSwing() { return QueuedSwing; }
	const ESwing& HubQueuedSwing() const { return QueuedSwing; }
	TOptional<FVector>& HubQueuedShotAim() { return QueuedShotAim; }
	const TOptional<FVector>& HubQueuedShotAim() const { return QueuedShotAim; }
	TWeakObjectPtr<AHurlingPlayer>& HubQueuedPassTarget() { return QueuedPassTarget; }
	const TWeakObjectPtr<AHurlingPlayer>& HubQueuedPassTarget() const { return QueuedPassTarget; }
	EHurlPassKind& HubQueuedPassKind() { return QueuedPassKind; }
	const EHurlPassKind& HubQueuedPassKind() const { return QueuedPassKind; }
	FHurlingFeintState& HubFeintState() { return FeintState; }
	const FHurlingFeintState& HubFeintState() const { return FeintState; }
	float& HubScanHeadTurnRemainingSec() { return ScanHeadTurnRemainingSec; }
	const float& HubScanHeadTurnRemainingSec() const { return ScanHeadTurnRemainingSec; }
	FVector& HubScanLookWorldTarget() { return ScanLookWorldTarget; }
	const FVector& HubScanLookWorldTarget() const { return ScanLookWorldTarget; }
	float& HubAITackleCooldown() { return AITackleCooldown; }
	const float& HubAITackleCooldown() const { return AITackleCooldown; }
	// End of hub accessors.

	FVector SwingDirection = FVector::ForwardVector;
	TOptional<FVector> QueuedShotAim;
	TWeakObjectPtr<AHurlingPlayer> QueuedPassTarget;
	TWeakObjectPtr<AHurlingPlayer> StrikeReceiver;

	// Phase 2 AI reception, shoulder-scan memory + head-turn hook, and stamina state.
	FHurlAIReceptionState AIReception;
	TArray<FHurlAIScannedTeammate, TInlineAllocator<15>> ScannedTeammates;
	float ScanCooldownSec = 0.f;
	float ScanHeadTurnRemainingSec = 0.f;
	int32 NextScanSide = 1;
	FVector ScanLookWorldTarget = FVector::ZeroVector;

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
	float AITackleCooldown = 0.f;
	/** Phase 6 AI tackle plan: the tackle chosen, the seconds left until it is pressed, and the time spent in range. */
	EHurlTackleKind AIPlannedTackle = EHurlTackleKind::None;
	float AIPlannedTackleIn = 0.f;
	float AIEngagedSec = 0.f;
	float StrikeAge = 0.f;
	ESwing QueuedSwing = ESwing::None;
	ESwing Swing = ESwing::None;
	EHurlerRole DrillRole = EHurlerRole::Captain;
	int32 ShirtNumber = 11;
	int32 MatchClub = INDEX_NONE;
	float RecoveryTime = 0.f;
	bool bReleasePending = false;
	bool bHandPassSwing = false;
	TOptional<double> ShotStartedAt;
	float ShotPower = 0.f;
	float StrikeLoftInput = 0.f;
	float ShotLoftInput = 0.f;
	bool bGoalAttempt = false;
	// Phase 5 passing options: the Y through-ball charge and the kind of pass queued and being struck.
	TOptional<double> ThroughStartedAt;
	EHurlPassKind QueuedPassKind = EHurlPassKind::Standard;
	EHurlPassKind SwingPassKind = EHurlPassKind::Standard;
	float ThroughPower = 0.f;
	EHurlPassAssist ThroughAssist = EHurlPassAssist::Assisted;
	FString PracticeCue;
	double CueUntil = 0.0;

	// FIFA-grade Motion Matching, directional skill overlay, active-touch warp, and kinesthetics state.
	FHurlingInputBuffer InputBuffer;
	FHurlingFeintState FeintState;
	FName StrikeOverlayOverride = NAME_None;
};
