#include "HurlerAnim.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "BonePose.h"
#include "HurlAnimMetrics.h"
#include "HurlerMotionTable.h"
#include "HurlingBallWarper.h"
#include "HurlingGame.h"
#include "HurlingMotionMatcher.h"
#include "HurlingSkillChooser.h"
#include "Misc/PackageName.h"

namespace
{
	const TCHAR* const ClipNames[] = {
#define ASHFIELD_CLIP_NAME(Id, Name) TEXT(Name),
		ASHFIELD_HURLER_CLIPS(ASHFIELD_CLIP_NAME)
#undef ASHFIELD_CLIP_NAME
	};
	static_assert(UE_ARRAY_COUNT(ClipNames) == static_cast<size_t>(EHurlerClip::Count));

	// Locomotion knots: idle, walk, jog, run, sprint.
	constexpr float Knots[] = {0.f, HurlerAnim::WalkSpeed, HurlerAnim::JogSpeed, HurlerAnim::RunSpeed, HurlerAnim::SprintSpeed};
	constexpr EHurlerClip FreeLoops[] = {EHurlerClip::IdleFree, EHurlerClip::WalkFree, EHurlerClip::JogFree,
		EHurlerClip::RunFree, EHurlerClip::SprintFree};
	constexpr EHurlerClip CarryLoops[] = {EHurlerClip::IdleCarry, EHurlerClip::WalkCarry, EHurlerClip::JogCarry,
		EHurlerClip::RunCarry, EHurlerClip::SprintCarry};
	const TCHAR* const MocapLoopNames[] = {
		TEXT("Mocap_Idle"), TEXT("Mocap_Walk"), TEXT("Mocap_Jog"), TEXT("Mocap_Run"), TEXT("Mocap_Sprint")
	};
	static_assert(UE_ARRAY_COUNT(MocapLoopNames) == UE_ARRAY_COUNT(Knots));

	void Bracket(float Speed, int32& Low, int32& High, float& Alpha)
	{
		Speed = FMath::Max(Speed, 0.f);
		if (Speed >= Knots[UE_ARRAY_COUNT(Knots) - 1])
		{
			Low = High = UE_ARRAY_COUNT(Knots) - 1;
			Alpha = 0.f;
			return;
		}
		Low = 0;
		while (Low + 1 < static_cast<int32>(UE_ARRAY_COUNT(Knots)) - 1 && Speed >= Knots[Low + 1])
		{
			++Low;
		}
		High = Low + 1;
		Alpha = (Speed - Knots[Low]) / (Knots[High] - Knots[Low]);
	}

	float Ease(float Value)
	{
		Value = FMath::Clamp(Value, 0.f, 1.f);
		return Value * Value * (3.f - 2.f * Value);
	}

	// Walks the fallback chain until a clip that exists is found (None when nothing in the chain exists).
	template <typename HasClip>
	EHurlerClip ResolveClip(EHurlerClip Clip, HasClip Has)
	{
		static const TPair<EHurlerClip, EHurlerClip> Fallbacks[] = {
			{EHurlerClip::IdleCarry, EHurlerClip::IdleFree}, {EHurlerClip::WalkCarry, EHurlerClip::WalkFree},
			{EHurlerClip::JogCarry, EHurlerClip::JogFree}, {EHurlerClip::RunCarry, EHurlerClip::RunFree},
			{EHurlerClip::SprintCarry, EHurlerClip::SprintFree}, {EHurlerClip::GuardIdleCarry, EHurlerClip::GuardIdle},
			{EHurlerClip::GuardIdle, EHurlerClip::IdleFree}, {EHurlerClip::KeeperSet, EHurlerClip::GuardIdle},
			{EHurlerClip::GuardFwd, EHurlerClip::WalkFree}, {EHurlerClip::GuardBack, EHurlerClip::WalkFree},
			{EHurlerClip::GuardLeft, EHurlerClip::WalkFree}, {EHurlerClip::GuardRight, EHurlerClip::WalkFree},
			{EHurlerClip::StrikePointRun, EHurlerClip::StrikePointStand}, {EHurlerClip::StrikeGoalRun, EHurlerClip::StrikeGoalStand},
			{EHurlerClip::StrikePassRun, EHurlerClip::StrikePassStand}, {EHurlerClip::StrikeClearRun, EHurlerClip::StrikeClearStand},
			{EHurlerClip::StrikeGoalStand, EHurlerClip::StrikePointStand}, {EHurlerClip::StrikePassStand, EHurlerClip::StrikePointStand},
			{EHurlerClip::StrikeClearStand, EHurlerClip::StrikePointStand}, {EHurlerClip::WalkFree, EHurlerClip::IdleFree},
			{EHurlerClip::JogFree, EHurlerClip::WalkFree}, {EHurlerClip::RunFree, EHurlerClip::JogFree},
			{EHurlerClip::SprintFree, EHurlerClip::RunFree}, {EHurlerClip::KeeperClear, EHurlerClip::StrikeClearStand},
			{EHurlerClip::KeeperGather, EHurlerClip::ReceiveCatch}, {EHurlerClip::CelebratePoint, EHurlerClip::CelebrateGoal},
			{EHurlerClip::CatchHighField, EHurlerClip::ReceiveCatch}, {EHurlerClip::StrikeWeakSideRun, EHurlerClip::StrikePointRun},
			{EHurlerClip::StrikeAerialPull, EHurlerClip::StrikePointRun}, {EHurlerClip::HookBehind, EHurlerClip::BlockHook},
		};
		for (int32 Step = 0; Step < 8 && Clip != EHurlerClip::None; ++Step)
		{
			if (Has(Clip))
			{
				return Clip;
			}
			EHurlerClip Next = EHurlerClip::None;
			for (const auto& Pair : Fallbacks)
			{
				if (Pair.Key == Clip)
				{
					Next = Pair.Value;
					break;
				}
			}
			Clip = Next;
		}
		return EHurlerClip::None;
	}

	void BlendInto(FCompactPose& Destination, const FCompactPose& Other, float Alpha)
	{
		if (Alpha <= UE_KINDA_SMALL_NUMBER)
		{
			return;
		}
		for (const FCompactPoseBoneIndex Index : Destination.ForEachBoneIndex())
		{
			Destination[Index].BlendWith(Other[Index], Alpha);
		}
	}
}

const TCHAR* HurlerAnim::ClipName(EHurlerClip Clip)
{
	return Clip < EHurlerClip::Count ? ClipNames[static_cast<int32>(Clip)] : TEXT("None");
}

// -------------------------------------------------------------------------------------------------------------------
// Proxy: runs on animation worker threads, so it only touches the data copied for it in PreUpdate.
// -------------------------------------------------------------------------------------------------------------------

struct FHurlerAnimProxy : public FAnimInstanceProxy
{
	explicit FHurlerAnimProxy(UAnimInstance* InInstance) : FAnimInstanceProxy(InInstance) {}

	virtual void PreUpdate(UAnimInstance* InInstance, float DeltaSeconds) override
	{
		FAnimInstanceProxy::PreUpdate(InInstance, DeltaSeconds);
		if (const UHurlerAnimInstance* Instance = Cast<UHurlerAnimInstance>(InInstance))
		{
			Input = Instance->Input;
			if (Clips.Num() != Instance->Sequences.Num())
			{
				Clips.Reset();
				for (const UAnimSequence* Sequence : Instance->Sequences)
				{
					Clips.Add(Sequence);
				}
			}
			if (MocapClips.Num() != Instance->MocapLoops.Num())
			{
				MocapClips.Reset();
				for (const UAnimSequence* Sequence : Instance->MocapLoops)
				{
					MocapClips.Add(Sequence);
				}
			}
		}
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		UHurlAnimMetricsSubsystem::FScopedAnimEvalTimer AnimEvalTimer;
		Output.ResetToRefPose();
		if (Clips.IsEmpty())
		{
			return true;
		}
		RefreshBoneCache();

		FPoseContext Base(this);
		const bool bUsedMotionMatcher = BuildMatchedLocomotion(Base);
		if (!bUsedMotionMatcher)
		{
			BuildLocomotion(Base);
		}
		bool bFullLowerAction = false;
		if (Input.SkillOverlaySeq != nullptr && Input.SkillOverlayWeight > UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext Skill(this);
			SampleSequenceAt(Input.SkillOverlaySeq, Input.SkillOverlayTime, Input.bSkillOverlayLoop, Skill);
			const float Weight = FMath::Clamp(Input.SkillOverlayWeight, 0.f, 1.f);
			bFullLowerAction = Weight * Input.SkillOverlayLower > 0.55f;
			for (const FCompactPoseBoneIndex Index : Base.Pose.ForEachBoneIndex())
			{
				const bool bUpper = UpperBody.IsValidIndex(Index.GetInt()) && UpperBody[Index.GetInt()];
				Base.Pose[Index].BlendWith(Skill.Pose[Index], Weight * (bUpper ? 1.f : Input.SkillOverlayLower));
			}
		}
		else if (Input.Action != EHurlerClip::None && Input.ActionWeight > UE_KINDA_SMALL_NUMBER && Resolve(Input.Action) != EHurlerClip::None)
		{
			FPoseContext Action(this);
			Sample(Input.Action, Input.ActionTime, false, Action);
			const float Weight = Input.ActionWeight;
			bFullLowerAction = Weight * Input.ActionLower > 0.55f;
			for (const FCompactPoseBoneIndex Index : Base.Pose.ForEachBoneIndex())
			{
				const bool bUpper = UpperBody.IsValidIndex(Index.GetInt()) && UpperBody[Index.GetInt()];
				Base.Pose[Index].BlendWith(Action.Pose[Index], Weight * (bUpper ? 1.f : Input.ActionLower));
			}
		}
		Base.Pose.NormalizeRotations();
		Output.Pose = Base.Pose;
		Output.Pose[FCompactPoseBoneIndex(0)].AddToTranslation(FVector(0, Input.StrikeForwardCorrection, 0));

		const FBoneContainer& BoneSet = GetRequiredBones();
		if (bUsedMotionMatcher && !bFullLowerAction)
		{
			if (FMath::Abs(Input.WarpVelocityAngleRad) > 0.02f || FMath::Abs(Input.WarpStrideScale - 1.f) > 0.03f)
			{
				HurlingMotionWarp::ApplyOrientationAndStrideWarping(
					Output.Pose, BoneSet, Input.WarpVelocityAngleRad, Input.WarpStrideScale);
			}
			if (Input.bEnableFootLock && Input.DeltaSeconds > 0.f)
			{
				HurlingMotionWarp::ApplyTwoBoneFootLockIK(
					Output.Pose, BoneSet, GetComponentTransform(), FootLockState,
					Input.bMatchedContactL, Input.bMatchedContactR, Input.GroundZ, Input.DeltaSeconds);
			}
			else
			{
				FootLockState.Reset();
			}
		}
		else
		{
			FootLockState.Reset();
		}

		ApplyProcedural(Output.Pose);
		if (Input.BallReachWarp.bActive)
		{
			HurlingBallWarper::ApplyBallReachWarp(Output.Pose, BoneSet, Input.BallReachWarp);
		}
		Output.Pose.NormalizeRotations();
		return true;
	}

	void SampleSequenceAt(const UAnimSequence* Sequence, double Time, bool bLoop, FPoseContext& Out) const
	{
		Out.ResetToRefPose();
		if (!Sequence)
		{
			return;
		}
		const double Length = FMath::Max(static_cast<double>(Sequence->GetPlayLength()), 1e-4);
		const double Clamped = bLoop ? FMath::Fmod(FMath::Max(Time, 0.0), Length) : FMath::Clamp(Time, 0.0, Length);
		FAnimationPoseData Data(Out);
		Sequence->GetAnimationPose(Data, FAnimExtractContext(Clamped, false, FDeltaTimeRecord(), bLoop));
	}

	// Evaluates the Motion-Matching clip (+ cubic inertialized cross-fade from previous clip).
	// When carrying the sliotar in the left hand, layers the authored carry upper-body over the matched lower body
	// so ball_carry_l stays locked cleanly while feet, pelvis, cuts, stops, and starts come from real 120 Hz mocap.
	bool BuildMatchedLocomotion(FPoseContext& Out)
	{
		if (!Input.MatchedActiveSeq || Input.bKeeper)
		{
			return false;
		}
		SampleSequenceAt(Input.MatchedActiveSeq, Input.MatchedActiveTime, Input.bMatchedActiveLoop, Out);
		if (Input.MatchedPrevSeq && Input.MatchedBlendAlpha < 1.f - UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext PrevPose(this);
			SampleSequenceAt(Input.MatchedPrevSeq, Input.MatchedPrevTime, Input.bMatchedPrevLoop, PrevPose);
			FPoseContext Blended(this);
			HurlingMotionWarp::BlendMatchedPoses(Blended.Pose, PrevPose.Pose, Out.Pose, Input.MatchedBlendAlpha);
			Out.Pose = Blended.Pose;
		}
		const float Carry = FMath::Clamp(Input.CarryAlpha, 0.f, 1.f);
		if (Carry > UE_KINDA_SMALL_NUMBER && !UpperBody.IsEmpty())
		{
			FPoseContext CarryUpper(this);
			BuildGaitSet(CarryUpper, true);
			for (const FCompactPoseBoneIndex Index : Out.Pose.ForEachBoneIndex())
			{
				if (UpperBody.IsValidIndex(Index.GetInt()) && UpperBody[Index.GetInt()])
				{
					Out.Pose[Index].BlendWith(CarryUpper.Pose[Index], Carry);
				}
			}
		}
		return true;
	}

	bool Has(EHurlerClip Clip) const
	{
		const int32 Index = static_cast<int32>(Clip);
		return Clips.IsValidIndex(Index) && Clips[Index] != nullptr;
	}

	// The clip to use when one is missing from the imported set: carry loops fall back to the free ones, run strikes to
	// standing strikes, guard and keeper stances to each other and to idle.
	EHurlerClip Resolve(EHurlerClip Clip) const
	{
		return ResolveClip(Clip, [this](EHurlerClip Candidate) { return Has(Candidate); });
	}

	void Sample(EHurlerClip Clip, double Time, bool bLoop, FPoseContext& Out) const
	{
		Out.ResetToRefPose();
		Clip = Resolve(Clip);
		if (Clip == EHurlerClip::None)
		{
			return;
		}
		const UAnimSequence* Sequence = Clips[static_cast<int32>(Clip)];
		const double Length = Sequence->GetPlayLength();
		const double Clamped = bLoop ? FMath::Fmod(FMath::Max(Time, 0.0), FMath::Max(Length, 1e-4))
			: FMath::Clamp(Time, 0.0, Length);
		FAnimationPoseData Data(Out);
		Sequence->GetAnimationPose(Data, FAnimExtractContext(Clamped, false, FDeltaTimeRecord(), bLoop));
	}

	void SampleLoop(EHurlerClip Clip, float Phase, FPoseContext& Out) const
	{
		Clip = Resolve(Clip);
		const double Length = Clip != EHurlerClip::None ? Clips[static_cast<int32>(Clip)]->GetPlayLength() : 0.0;
		Sample(Clip, Phase * Length, true, Out);
	}

	void SampleSequenceLoop(const UAnimSequence* Sequence, float Phase, FPoseContext& Out) const
	{
		Out.ResetToRefPose();
		if (!Sequence)
		{
			return;
		}
		const double Length = Sequence->GetPlayLength();
		const double Clamped = FMath::Fmod(FMath::Max(Phase * Length, 0.0), FMath::Max(Length, 1e-4));
		FAnimationPoseData Data(Out);
		Sequence->GetAnimationPose(Data, FAnimExtractContext(Clamped, false, FDeltaTimeRecord(), true));
	}

	// Phase-synchronised blend of the loops for one set (free or carrying the sliotar).
	// Uses optical mocap locomotion for free running and for the lower body while carrying the sliotar so every
	// hurler moves with natural human weight transfer while keeping ball_carry_l locked to the authored carry pose.
	void BuildGaitSet(FPoseContext& Out, bool bCarry)
	{
		const EHurlerClip* Loops = bCarry ? CarryLoops : FreeLoops;
		int32 Low, High;
		float Alpha;
		Bracket(Input.Speed, Low, High, Alpha);
		const auto Pick = [&](int32 Knot, FPoseContext& Target)
		{
			const float Phase = Knot == 0 ? Input.IdlePhase : Input.GaitPhase;
			const UAnimSequence* Mocap = MocapClips.IsValidIndex(Knot) ? MocapClips[Knot] : nullptr;
			if (!bCarry && Mocap)
			{
				SampleSequenceLoop(Mocap, Phase, Target);
				return;
			}
			SampleLoop(Loops[Knot], Phase, Target);
			if (bCarry && Mocap && !UpperBody.IsEmpty())
			{
				FPoseContext LowerMocap(this);
				SampleSequenceLoop(Mocap, Phase, LowerMocap);
				for (const FCompactPoseBoneIndex Index : Target.Pose.ForEachBoneIndex())
				{
					if (!UpperBody.IsValidIndex(Index.GetInt()) || !UpperBody[Index.GetInt()])
					{
						Target.Pose[Index] = LowerMocap.Pose[Index];
					}
				}
			}
		};
		Pick(Low, Out);
		if (High != Low && Alpha > UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext Upper(this);
			Pick(High, Upper);
			BlendInto(Out.Pose, Upper.Pose, Alpha);
		}
	}

	void BuildGuardSet(FPoseContext& Out, bool bCarry)
	{
		const EHurlerClip Idle = Input.bKeeper ? EHurlerClip::KeeperSet
			: bCarry ? EHurlerClip::GuardIdleCarry : EHurlerClip::GuardIdle;
		SampleLoop(Idle, Input.IdlePhase, Out);
		const float Move = FMath::Clamp(Input.Speed / HurlerAnim::GuardSpeed, 0.f, 1.f);
		if (Move < 0.02f)
		{
			return;
		}
		const float Forward = FMath::Max(Input.MoveLocal.Y, 0.f), Back = FMath::Max(-Input.MoveLocal.Y, 0.f);
		const float Right = FMath::Max(Input.MoveLocal.X, 0.f), Left = FMath::Max(-Input.MoveLocal.X, 0.f);
		const float Total = Forward + Back + Right + Left;
		if (Total < UE_KINDA_SMALL_NUMBER)
		{
			return;
		}
		FPoseContext Moving(this);
		bool bFirst = true;
		float Accumulated = 0.f;
		const auto Add = [&](EHurlerClip Clip, float Weight)
		{
			if (Weight <= UE_KINDA_SMALL_NUMBER || Resolve(Clip) == EHurlerClip::None)
			{
				return;
			}
			if (bFirst)
			{
				SampleLoop(Clip, Input.GuardPhase, Moving);
				bFirst = false;
			}
			else
			{
				FPoseContext Other(this);
				SampleLoop(Clip, Input.GuardPhase, Other);
				BlendInto(Moving.Pose, Other.Pose, Weight / (Accumulated + Weight));
			}
			Accumulated += Weight;
		};
		Add(EHurlerClip::GuardFwd, Forward);
		Add(EHurlerClip::GuardBack, Back);
		Add(EHurlerClip::GuardRight, Right);
		Add(EHurlerClip::GuardLeft, Left);
		if (!bFirst)
		{
			BlendInto(Out.Pose, Moving.Pose, Ease(Move));
		}
	}

	void BuildLocomotion(FPoseContext& Out)
	{
		const float Carry = FMath::Clamp(Input.CarryAlpha, 0.f, 1.f);
		const float Guard = FMath::Clamp(Input.GuardAlpha, 0.f, 1.f);
		const auto BuildStance = [&](FPoseContext& Target, bool bGuard)
		{
			const auto BuildSet = [&](FPoseContext& Set, bool bCarry)
			{
				if (bGuard)
				{
					BuildGuardSet(Set, bCarry);
				}
				else
				{
					BuildGaitSet(Set, bCarry);
				}
			};
			BuildSet(Target, Carry > 0.5f);
			if (Carry > UE_KINDA_SMALL_NUMBER && Carry < 1.f - UE_KINDA_SMALL_NUMBER)
			{
				FPoseContext Other(this);
				BuildSet(Other, Carry <= 0.5f);
				BlendInto(Target.Pose, Other.Pose, Carry > 0.5f ? 1.f - Carry : Carry);
			}
		};
		BuildStance(Out, Guard > 0.5f);
		if (Guard > UE_KINDA_SMALL_NUMBER && Guard < 1.f - UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext Other(this);
			BuildStance(Other, Guard <= 0.5f);
			BlendInto(Out.Pose, Other.Pose, Guard > 0.5f ? 1.f - Guard : Guard);
		}
	}

	// Which compact bones belong to the upper body (spine_01 and everything below it in the hierarchy) and the bones
	// the procedural layer drives. Cached against the bone container, which is shared and regenerated on LOD change.
	void RefreshBoneCache()
	{
		const FBoneContainer& Bones = GetRequiredBones();
		if (CachedSerial == Bones.GetSerialNumber() && CachedCount == Bones.GetCompactPoseNumBones())
		{
			return;
		}
		CachedSerial = Bones.GetSerialNumber();
		CachedCount = Bones.GetCompactPoseNumBones();
		const auto Find = [&Bones](const TCHAR* Name)
		{
			const int32 Mesh = Bones.GetPoseBoneIndexForBoneName(FName(Name));
			return Mesh == INDEX_NONE ? FCompactPoseBoneIndex(INDEX_NONE) : Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Mesh));
		};
		Spine[0] = Find(TEXT("spine_01"));
		Spine[1] = Find(TEXT("spine_02"));
		Spine[2] = Find(TEXT("spine_03"));
		Neck = Find(TEXT("neck"));
		Head = Find(TEXT("head"));
		UpperArmR = Find(TEXT("upperarm_r"));
		LowerArmR = Find(TEXT("lowerarm_r"));
		HandR = Find(TEXT("hand_r"));
		HurleyGripR = Find(TEXT("hurley_grip_r"));
		HurleyBasR = Find(TEXT("hurley_bas_r"));
		UpperBody.Init(0, CachedCount);
		for (int32 Index = 0; Index < CachedCount; ++Index)
		{
			for (FCompactPoseBoneIndex Walk(Index); Walk.GetInt() != INDEX_NONE; Walk = Bones.GetParentBoneIndex(Walk))
			{
				if (Walk == Spine[0])
				{
					UpperBody[Index] = 1;
					break;
				}
			}
		}
		HeadReferenceRotation = FQuat::Identity;
		for (FCompactPoseBoneIndex Walk = Head; Walk.GetInt() != INDEX_NONE; Walk = Bones.GetParentBoneIndex(Walk))
		{
			// FQuat multiplication applies the right operand first, so each parent goes on the left.
			HeadReferenceRotation = Bones.GetRefPoseTransform(Walk).GetRotation() * HeadReferenceRotation;
		}
	}

	// Swing the bone's component-space orientation about its own joint, leaving its parent chain alone.
	static void RotateInComponentSpace(FCSPose<FCompactPose>& Pose, FCompactPoseBoneIndex Bone, const FQuat& Delta)
	{
		if (Bone.GetInt() == INDEX_NONE)
		{
			return;
		}
		FTransform Transform = Pose.GetComponentSpaceTransform(Bone);
		Transform.SetRotation((Delta * Transform.GetRotation()).GetNormalized());
		Pose.SetComponentSpaceTransform(Bone, Transform);
	}

	void ApplyProcedural(FCompactPose& Pose)
	{
		const bool bLean = FMath::Abs(Input.LeanForward) > 1e-3f || FMath::Abs(Input.LeanRight) > 1e-3f;
		const bool bLook = Input.LookWeight > 1e-3f && Head.GetInt() != INDEX_NONE;
		const float BusyAlpha = FMath::Max(
			FMath::Max(Input.CarryAlpha, Input.GuardAlpha),
			FMath::Max(Input.ActionWeight, Input.SkillOverlayWeight));
		const float OffBallAlpha = (!Input.bKeeper && BusyAlpha < 0.25f
			&& UpperArmR.GetInt() != INDEX_NONE && LowerArmR.GetInt() != INDEX_NONE
			&& HandR.GetInt() != INDEX_NONE && HurleyGripR.GetInt() != INDEX_NONE && HurleyBasR.GetInt() != INDEX_NONE)
			? Ease(1.f - BusyAlpha / 0.25f)
			: 0.f;
		const bool bOffBallCarry = OffBallAlpha > 1e-3f;
		if (!bLean && !bLook && !bOffBallCarry)
		{
			return;
		}
		FCSPose<FCompactPose> Component;
		Component.InitPose(Pose);
		if (bLean && Spine[0].GetInt() != INDEX_NONE)
		{
			// In mesh space the character faces +Y with its left on +X; tilt the up axis toward the lean.
			const FVector Tilted = FVector(-FMath::Sin(Input.LeanRight), FMath::Sin(Input.LeanForward), 1.0).GetSafeNormal();
			const FQuat Lean = FQuat::FindBetweenNormals(FVector::ZAxisVector, Tilted);
			static constexpr float Share[] = {0.40f, 0.35f, 0.25f};
			for (int32 Index = 0; Index < 3; ++Index)
			{
				RotateInComponentSpace(Component, Spine[Index], FQuat::Slerp(FQuat::Identity, Lean, Share[Index]));
			}
		}
		if (bLook)
		{
			const FTransform HeadSpace = Component.GetComponentSpaceTransform(Head);
			const FQuat Current = HeadSpace.GetRotation() * HeadReferenceRotation.Inverse();
			const FVector Facing = Current.RotateVector(FVector::YAxisVector);
			FVector Wanted = (Input.LookLocal - HeadSpace.GetLocation()).GetSafeNormal();
			if (!Wanted.IsNearlyZero())
			{
				// Keep the head within an anatomical cone around the body's forward direction.
				const double Limit = FMath::DegreesToRadians(75.0);
				const double Angle = FMath::Acos(FMath::Clamp(FVector::DotProduct(Wanted, FVector::YAxisVector), -1.0, 1.0));
				if (Angle > Limit)
				{
					Wanted = FMath::Lerp(FVector::YAxisVector, Wanted, Limit / Angle).GetSafeNormal();
				}
				const FQuat Swing = FQuat::FindBetweenNormals(Facing, Wanted);
				const FQuat Weighted = FQuat::Slerp(FQuat::Identity, Swing, Input.LookWeight);
				RotateInComponentSpace(Component, Neck, FQuat::Slerp(FQuat::Identity, Weighted, 0.35f));
				RotateInComponentSpace(Component, Head, FQuat::Slerp(FQuat::Identity, Weighted, 0.65f));
			}
		}
		if (bOffBallCarry)
		{
			// Natural off-ball hurling carry: adduct right upper arm closer to torso (clamped for zero
			// hip/thigh clipping), relax the elevated mocap shoulder/forearm down to athletic waist height,
			// and distribute downward hurley pitch anatomically across hand_r (wrist ulnar drop) and
			// hurley_grip_r (relaxed diagonal palm carry) so the bas points forward-down ~25 deg below
			// horizontal close to the right leg. Modify strictly parent-before-child so FCSPose propagates
			// every joint cleanly to its descendants.
			const FTransform UpperArmTM = Component.GetComponentSpaceTransform(UpperArmR);
			const FTransform LowerBefore = Pose[LowerArmR] * UpperArmTM;
			const FTransform HandBefore = Pose[HandR] * LowerBefore;

			constexpr double MinSafeHandX = -21.0;
			const double ArmDrop = FMath::Max(15.0, UpperArmTM.GetLocation().Z - HandBefore.GetLocation().Z);
			const double MaxSafeAdductDeg = (HandBefore.GetLocation().X < MinSafeHandX)
				? FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((MinSafeHandX - HandBefore.GetLocation().X) / ArmDrop, 0.0, 0.5)))
				: 0.0;
			const double AdductDeg = FMath::Min(12.0, MaxSafeAdductDeg) * static_cast<double>(OffBallAlpha);
			const double ShoulderRelaxDeg = -10.0 * static_cast<double>(OffBallAlpha);
			const FQuat UpperDelta = (FQuat(FVector(0.0, -1.0, 0.0), FMath::DegreesToRadians(AdductDeg))
				* FQuat(FVector::XAxisVector, FMath::DegreesToRadians(ShoulderRelaxDeg))).GetNormalized();
			RotateInComponentSpace(Component, UpperArmR, UpperDelta);

			// Relax the elevated mocap forearm downward to hip/waist carry height while keeping a natural elbow bend.
			const double ForearmRelaxDeg = -18.0 * static_cast<double>(OffBallAlpha);
			RotateInComponentSpace(Component, LowerArmR, FQuat(FVector::XAxisVector, FMath::DegreesToRadians(ForearmRelaxDeg)));

			const FTransform HandTM = Component.GetComponentSpaceTransform(HandR);
			const FTransform GripBefore = Pose[HurleyGripR] * HandTM;
			const FTransform BasBefore = Pose[HurleyBasR] * GripBefore;
			const FVector ShaftVec = BasBefore.GetLocation() - GripBefore.GetLocation();
			const double ShaftLen = ShaftVec.Size();
			if (ShaftLen > 10.0)
			{
				const FVector ShaftDir = ShaftVec / ShaftLen;
				const double CurrentPitchDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(ShaftDir.Z, -1.0, 1.0)));
				const double MinGroundPitchDeg = FMath::RadiansToDegrees(FMath::Asin(
					FMath::Clamp((36.0 - GripBefore.GetLocation().Z) / ShaftLen, -0.9, 0.9)));
				const double TargetPitchDeg = FMath::Max(-25.0, MinGroundPitchDeg);
				const double TotalPitchDeg = FMath::Clamp(TargetPitchDeg - CurrentPitchDeg, -72.0, 10.0) * static_cast<double>(OffBallAlpha);
				const double HandPitchDeg = FMath::Clamp(TotalPitchDeg, -28.0, 10.0);
				const double GripPitchDeg = TotalPitchDeg - HandPitchDeg;

				const FVector ShaftHoriz = FVector(ShaftDir.X, ShaftDir.Y, 0.0).GetSafeNormal();
				const FVector PitchAxis = ShaftHoriz.IsNearlyZero()
					? FVector::XAxisVector
					: FVector::CrossProduct(ShaftHoriz, FVector::ZAxisVector).GetSafeNormal();
				const FVector SafePitchAxis = PitchAxis.IsNearlyZero() ? FVector::XAxisVector : PitchAxis;
				const FQuat HandPitchDelta(SafePitchAxis, FMath::DegreesToRadians(HandPitchDeg));

				const FVector PitchedShaft = HandPitchDelta.RotateVector(ShaftDir);
				const double OutwardYawDeg = FMath::RadiansToDegrees(FMath::Atan2(-PitchedShaft.X, FMath::Max(0.1, PitchedShaft.Y)));
				const double YawInDeg = FMath::Clamp(OutwardYawDeg - 5.0, 0.0, 12.0) * static_cast<double>(OffBallAlpha);
				const FQuat YawDelta(FVector(0.0, 0.0, -1.0), FMath::DegreesToRadians(YawInDeg));

				RotateInComponentSpace(Component, HandR, (YawDelta * HandPitchDelta).GetNormalized());

				if (FMath::Abs(GripPitchDeg) > 0.1)
				{
					const FTransform GripTM = Component.GetComponentSpaceTransform(HurleyGripR);
					const FTransform BasAfterHand = Pose[HurleyBasR] * GripTM;
					const FVector PostShaftDir = (BasAfterHand.GetLocation() - GripTM.GetLocation()).GetSafeNormal();
					const FVector PostHoriz = FVector(PostShaftDir.X, PostShaftDir.Y, 0.0).GetSafeNormal();
					const FVector GripAxisRaw = PostHoriz.IsNearlyZero()
						? FVector::XAxisVector
						: FVector::CrossProduct(PostHoriz, FVector::ZAxisVector).GetSafeNormal();
					const FVector GripAxis = GripAxisRaw.IsNearlyZero() ? FVector::XAxisVector : GripAxisRaw;
					RotateInComponentSpace(Component, HurleyGripR, FQuat(GripAxis, FMath::DegreesToRadians(GripPitchDeg)));
				}
			}
		}
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(Component, Pose);
	}

	FHurlerPoseInput Input;
	TArray<const UAnimSequence*> Clips;
	TArray<const UAnimSequence*> MocapClips;
	FHurlerFootLockState FootLockState;
	TArray<uint8> UpperBody;
	FCompactPoseBoneIndex Spine[3] = {FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE)};
	FCompactPoseBoneIndex Neck = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex Head = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex UpperArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex LowerArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HandR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HurleyGripR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HurleyBasR = FCompactPoseBoneIndex(INDEX_NONE);
	FQuat HeadReferenceRotation = FQuat::Identity;
	uint16 CachedSerial = 0;
	int32 CachedCount = -1;
};

// -------------------------------------------------------------------------------------------------------------------
// Anim instance (game thread)
// -------------------------------------------------------------------------------------------------------------------

FAnimInstanceProxy* UHurlerAnimInstance::CreateAnimInstanceProxy()
{
	return new FHurlerAnimProxy(this);
}

void UHurlerAnimInstance::NativeInitializeAnimation()
{
	Super::NativeInitializeAnimation();
	constexpr int32 ClipCount = static_cast<int32>(EHurlerClip::Count);
	// Cache the clip table once across all 30 hurlers instead of calling LoadObject 1,530 times on spawn.
	static TArray<TWeakObjectPtr<UAnimSequence>> CachedClips;
	static TArray<bool> CachedPresent;
	static bool bInitializedCache = false;
	if (!bInitializedCache)
	{
		CachedClips.SetNum(ClipCount);
		CachedPresent.Init(false, ClipCount);
	}
	Sequences.Reset(ClipCount);
	LoadedClips = 0;
	for (int32 Index = 0; Index < ClipCount; ++Index)
	{
		UAnimSequence* Sequence = CachedClips[Index].Get();
		if (!Sequence && (!bInitializedCache || CachedPresent[Index]))
		{
			const TCHAR* Name = ClipNames[Index];
			const FString Package = FString::Printf(TEXT("/Game/Ashfield/Hurler/Animation/A_%s"), Name);
			Sequence = FPackageName::DoesPackageExist(Package)
				? LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s.A_%s"), *Package, Name)) : nullptr;
			CachedClips[Index] = Sequence;
			CachedPresent[Index] = Sequence != nullptr;
		}
		Sequences.Add(Sequence);
		LoadedClips += Sequence ? 1 : 0;
	}
	if (!bInitializedCache)
	{
		bInitializedCache = true;
		UE_LOG(LogHurlingGame, Log, TEXT("The hurler animation set loaded %d of %d clips."), LoadedClips, ClipCount);
	}

	// Cache the 5 real optical mocap locomotion loops once across all 30 hurlers.
	constexpr int32 MocapCount = UE_ARRAY_COUNT(MocapLoopNames);
	static TArray<TWeakObjectPtr<UAnimSequence>> CachedMocap;
	static TArray<bool> CachedMocapPresent;
	static bool bInitializedMocapCache = false;
	if (!bInitializedMocapCache)
	{
		CachedMocap.SetNum(MocapCount);
		CachedMocapPresent.Init(false, MocapCount);
	}
	MocapLoops.Reset(MocapCount);
	LoadedMocapLoops = 0;
	for (int32 Index = 0; Index < MocapCount; ++Index)
	{
		UAnimSequence* Sequence = CachedMocap[Index].Get();
		if (!Sequence && (!bInitializedMocapCache || CachedMocapPresent[Index]))
		{
			const TCHAR* Name = MocapLoopNames[Index];
			const FString Package = FString::Printf(TEXT("/Game/Ashfield/Hurler/Locomotion/A_%s"), Name);
			Sequence = FPackageName::DoesPackageExist(Package)
				? LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s.A_%s"), *Package, Name)) : nullptr;
			CachedMocap[Index] = Sequence;
			CachedMocapPresent[Index] = Sequence != nullptr;
		}
		MocapLoops.Add(Sequence);
		LoadedMocapLoops += Sequence ? 1 : 0;
	}
	if (!bInitializedMocapCache)
	{
		bInitializedMocapCache = true;
		UE_LOG(LogHurlingGame, Log, TEXT("Ashfield mocap locomotion loaded %d of %d loops."), LoadedMocapLoops, MocapCount);
	}

	// Preload and GC-root the dense Motion-Matching database (42 A_MM_* clips) and 31 directional hurling skills (A_Skill_*).
	static bool bLoggedExtraLibraries = false;
	ExtraSequences.Reset();
	const FHurlingMotionDatabase& MotionDB = FHurlingMotionDatabase::Get();
	if (MotionDB.IsValid())
	{
		MotionDB.PreloadSequences();
		MotionDB.CollectSequences(ExtraSequences);
	}
	const FHurlingSkillLibrary& SkillLib = FHurlingSkillLibrary::Get();
	if (SkillLib.IsValid())
	{
		SkillLib.PreloadSequences();
		SkillLib.CollectSequences(ExtraSequences);
	}
	if (!bLoggedExtraLibraries)
	{
		bLoggedExtraLibraries = true;
		UE_LOG(LogHurlingGame, Display, TEXT("Ashfield FIFA Kinesthetics libraries ready: %d Motion-Matching clips, %d directional skill clips (%d rooted sequences)."),
			MotionDB.GetClips().Num(), SkillLib.GetEntries().Num(), ExtraSequences.Num());
	}
}

bool UHurlerAnimInstance::HasClip(EHurlerClip Clip) const
{
	return Sequences.IsValidIndex(static_cast<int32>(Clip)) && Sequences[static_cast<int32>(Clip)] != nullptr;
}

bool UHurlerAnimInstance::CanPlay(EHurlerClip Clip) const
{
	return ResolveClip(Clip, [this](EHurlerClip Candidate) { return HasClip(Candidate); }) != EHurlerClip::None;
}

float UHurlerAnimInstance::ClipLength(EHurlerClip Clip) const
{
	const EHurlerClip Resolved = ResolveClip(Clip, [this](EHurlerClip Candidate) { return HasClip(Candidate); });
	return Resolved != EHurlerClip::None ? Sequences[static_cast<int32>(Resolved)]->GetPlayLength() : 0.f;
}

float UHurlerAnimInstance::GaitRate(float Speed, bool bCarry) const
{
	int32 Low, High;
	float Alpha;
	Bracket(Speed, Low, High, Alpha);
	const EHurlerClip* Loops = bCarry ? CarryLoops : FreeLoops;
	float Rate = 0.f, Weight = 0.f;
	for (const auto& [Knot, Share] : {TPair<int32, float>(Low, 1.f - Alpha), TPair<int32, float>(High, Alpha)})
	{
		const float Length = Knot > 0 ? ClipLength(Loops[Knot]) : 0.f;
		if (Share > 0.f && Length > 0.f)
		{
			const float Advertised = HurlerMotion::LoopSpeed(Loops[Knot]);
			Rate += Share * Speed / ((Advertised > 0.f ? Advertised : Knots[Knot]) * Length);
			Weight += Share;
		}
	}
	return Weight > 0.f ? Rate / Weight : 0.f;
}

float UHurlerAnimInstance::GuardRate(float Speed) const
{
	const float Length = ClipLength(EHurlerClip::GuardFwd);
	const float Advertised = HurlerMotion::LoopSpeed(EHurlerClip::GuardFwd);
	return Length > 0.f ? Speed / ((Advertised > 0.f ? Advertised : HurlerAnim::GuardSpeed) * Length) : 0.f;
}
