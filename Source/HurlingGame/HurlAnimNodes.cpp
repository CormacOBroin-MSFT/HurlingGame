#include "HurlAnimNodes.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/Skeleton.h"
#include "BoneContainer.h"
#include "BonePose.h"
#include "Engine/SkeletalMeshSocket.h"
#include "HurlAnimMetrics.h"
#include "HurlArchetypeAnimProfile.h"
#include "HurlerMotionTable.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlingPlayer.h"
#include "HurlingBallWarper.h"

namespace
{
	float SmoothStep01(float Value)
	{
		const float T = FMath::Clamp(Value, 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	FCompactPoseBoneIndex FindCompactBone(const FBoneContainer& Bones, const TCHAR* Name)
	{
		const int32 MeshIndex = Bones.GetPoseBoneIndexForBoneName(FName(Name));
		return MeshIndex == INDEX_NONE
			? FCompactPoseBoneIndex(INDEX_NONE)
			: Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex));
	}

	void SafeSetBoneCS(FCSPose<FCompactPose>& Pose, FCompactPoseBoneIndex Bone, const FTransform& NewTM)
	{
		if (Bone.GetInt() == INDEX_NONE)
		{
			return;
		}
		const FBoneTransform Entry(Bone, NewTM);
		Pose.SafeSetCSBoneTransforms(MakeArrayView(&Entry, 1));
	}

	void RotateBoneCS(FCSPose<FCompactPose>& Pose, FCompactPoseBoneIndex Bone, const FQuat& Delta)
	{
		if (Bone.GetInt() == INDEX_NONE)
		{
			return;
		}
		FTransform TM = Pose.GetComponentSpaceTransform(Bone);
		TM.SetRotation((Delta * TM.GetRotation()).GetNormalized());
		SafeSetBoneCS(Pose, Bone, TM);
	}

	bool IsSequenceCompatibleWithPose(const UAnimSequence* Seq, const FPoseContext& Context)
	{
		if (!Seq)
		{
			return false;
		}
		const USkeleton* TargetSkel = Context.Pose.GetBoneContainer().GetSkeletonAsset();
		const USkeleton* SeqSkel = Seq->GetSkeleton();
		return TargetSkel != nullptr && SeqSkel != nullptr && TargetSkel == SeqSkel;
	}

	bool SampleCompatibleSequence(const UAnimSequence* Seq, double Time, bool bLoop, FPoseContext& Out)
	{
		Out.ResetToRefPose();
		if (!IsSequenceCompatibleWithPose(Seq, Out))
		{
			return false;
		}
		const double Length = FMath::Max(static_cast<double>(Seq->GetPlayLength()), 1e-4);
		const double Clamped = bLoop
			? FMath::Fmod(FMath::Max(Time, 0.0), Length)
			: FMath::Clamp(Time, 0.0, Length);
		FAnimationPoseData PoseData(Out);
		Seq->GetAnimationPose(PoseData, FAnimExtractContext(Clamped, false, FDeltaTimeRecord(), bLoop));
		return true;
	}

	bool SampleCompatibleLoop(const UAnimSequence* Seq, float Phase, FPoseContext& Out)
	{
		if (!Seq)
		{
			Out.ResetToRefPose();
			return false;
		}
		const double Length = FMath::Max(static_cast<double>(Seq->GetPlayLength()), 1e-4);
		return SampleCompatibleSequence(Seq, static_cast<double>(Phase) * Length, true, Out);
	}

	void BlendPosesUniform(FCompactPose& Dest, const FCompactPose& Other, float Alpha)
	{
		const float Clamped = FMath::Clamp(Alpha, 0.f, 1.f);
		if (Clamped <= UE_KINDA_SMALL_NUMBER)
		{
			return;
		}
		for (const FCompactPoseBoneIndex Idx : Dest.ForEachBoneIndex())
		{
			Dest[Idx].BlendWith(Other[Idx], Clamped);
		}
	}

	// Analytical 2-bone IK in component space with explicit maximum extension clamp (98.5% prevents knee/elbow pops).
	bool SolveTwoBoneIKClamped(
		FCSPose<FCompactPose>& InOutCSPose,
		FCompactPoseBoneIndex RootBone,
		FCompactPoseBoneIndex MidBone,
		FCompactPoseBoneIndex EndBone,
		const FVector& TargetPosCS,
		const FVector& PoleHintDirCS,
		float Alpha,
		double MaxExtensionRatio = 0.985,
		bool bPreserveEndRotation = true)
	{
		const float ClampedAlpha = FMath::Clamp(Alpha, 0.f, 1.f);
		if (ClampedAlpha <= UE_KINDA_SMALL_NUMBER
			|| RootBone.GetInt() == INDEX_NONE
			|| MidBone.GetInt() == INDEX_NONE
			|| EndBone.GetInt() == INDEX_NONE)
		{
			return false;
		}

		FTransform RootTM = InOutCSPose.GetComponentSpaceTransform(RootBone);
		FTransform MidTM = InOutCSPose.GetComponentSpaceTransform(MidBone);
		FTransform EndTM = InOutCSPose.GetComponentSpaceTransform(EndBone);

		const FVector P0 = RootTM.GetLocation();
		const FVector P1 = MidTM.GetLocation();
		const FVector P2 = EndTM.GetLocation();
		const FQuat OriginalEndRot = EndTM.GetRotation();

		const double L1 = (P1 - P0).Size();
		const double L2 = (P2 - P1).Size();
		if (L1 < 1.0 || L2 < 1.0)
		{
			return false;
		}

		FVector BlendedTarget = FMath::Lerp(P2, TargetPosCS, static_cast<double>(ClampedAlpha));
		const FVector RootToTarget = BlendedTarget - P0;
		const double RawDist = RootToTarget.Size();
		if (RawDist < 1e-3)
		{
			return false;
		}

		const double MinReach = FMath::Abs(L1 - L2) + 0.5;
		const double MaxReach = (L1 + L2) * FMath::Clamp(MaxExtensionRatio, 0.85, 0.995);
		const double ClampedDist = FMath::Clamp(RawDist, MinReach, MaxReach);
		const FVector TargetDir = RootToTarget / RawDist;
		BlendedTarget = P0 + TargetDir * ClampedDist;

		// Preserve animated bend plane, falling back to anatomical pole hint when nearly straight.
		const FVector OrigRootToEnd = (P2 - P0).GetSafeNormal();
		FVector BendDir = (P1 - P0) - OrigRootToEnd * FVector::DotProduct(P1 - P0, OrigRootToEnd);
		if (BendDir.SizeSquared() > 0.25 && !OrigRootToEnd.IsNearlyZero())
		{
			const FQuat PlaneSwing = FQuat::FindBetweenNormals(OrigRootToEnd, TargetDir);
			BendDir = PlaneSwing.RotateVector(BendDir);
		}
		else
		{
			BendDir = PoleHintDirCS;
		}
		BendDir = BendDir - TargetDir * FVector::DotProduct(BendDir, TargetDir);
		if (!BendDir.Normalize(1e-4))
		{
			BendDir = PoleHintDirCS - TargetDir * FVector::DotProduct(PoleHintDirCS, TargetDir);
			if (!BendDir.Normalize(1e-4))
			{
				return false;
			}
		}

		const double CosUpper = FMath::Clamp((L1 * L1 + ClampedDist * ClampedDist - L2 * L2) / (2.0 * L1 * ClampedDist), -1.0, 1.0);
		const double SinUpper = FMath::Sqrt(FMath::Max(0.0, 1.0 - CosUpper * CosUpper));
		const FVector NewP1 = P0 + TargetDir * (L1 * CosUpper) + BendDir * (L1 * SinUpper);

		const FVector OldUpperDir = (P1 - P0).GetSafeNormal();
		const FVector NewUpperDir = (NewP1 - P0).GetSafeNormal();
		if (OldUpperDir.IsNearlyZero() || NewUpperDir.IsNearlyZero())
		{
			return false;
		}

		const FQuat UpperDelta = FQuat::FindBetweenNormals(OldUpperDir, NewUpperDir);
		RootTM.SetRotation((UpperDelta * RootTM.GetRotation()).GetNormalized());
		SafeSetBoneCS(InOutCSPose, RootBone, RootTM);

		MidTM = InOutCSPose.GetComponentSpaceTransform(MidBone);
		EndTM = InOutCSPose.GetComponentSpaceTransform(EndBone);
		const FVector OldLowerDir = (EndTM.GetLocation() - MidTM.GetLocation()).GetSafeNormal();
		const FVector NewLowerDir = (BlendedTarget - MidTM.GetLocation()).GetSafeNormal();
		if (!OldLowerDir.IsNearlyZero() && !NewLowerDir.IsNearlyZero())
		{
			const FQuat LowerDelta = FQuat::FindBetweenNormals(OldLowerDir, NewLowerDir);
			MidTM.SetRotation((LowerDelta * MidTM.GetRotation()).GetNormalized());
			SafeSetBoneCS(InOutCSPose, MidBone, MidTM);
		}

		if (bPreserveEndRotation)
		{
			FTransform UpdatedEndTM = InOutCSPose.GetComponentSpaceTransform(EndBone);
			UpdatedEndTM.SetRotation(FQuat::Slerp(UpdatedEndTM.GetRotation(), OriginalEndRot, ClampedAlpha).GetNormalized());
			SafeSetBoneCS(InOutCSPose, EndBone, UpdatedEndTM);
		}
		return true;
	}

	void SyncIKFootToFK(FCSPose<FCompactPose>& CSPose, FCompactPoseBoneIndex FKFoot, FCompactPoseBoneIndex IKFoot)
	{
		if (FKFoot.GetInt() != INDEX_NONE && IKFoot.GetInt() != INDEX_NONE)
		{
			SafeSetBoneCS(CSPose, IKFoot, CSPose.GetComponentSpaceTransform(FKFoot));
		}
	}

	double ComputeRefPoseBoneZ(const FBoneContainer& Bones, FCompactPoseBoneIndex Bone)
	{
		if (Bone.GetInt() == INDEX_NONE)
		{
			return 0.0;
		}
		FTransform Accum = FTransform::Identity;
		for (FCompactPoseBoneIndex Walk = Bone; Walk.GetInt() != INDEX_NONE; Walk = Bones.GetParentBoneIndex(Walk))
		{
			Accum = Accum * Bones.GetRefPoseTransform(Walk);
		}
		return Accum.GetLocation().Z;
	}
}

// -------------------------------------------------------------------------------------------------------------------
// FAnimNode_HurlBallReach
// -------------------------------------------------------------------------------------------------------------------

void FAnimNode_HurlBallReach::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	Source.Initialize(Context);
	CachedReachWarp = FHurlingReachWarp();
}

void FAnimNode_HurlBallReach::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	FAnimNode_Base::CacheBones_AnyThread(Context);
	Source.CacheBones(Context);
}

void FAnimNode_HurlBallReach::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	GetEvaluateGraphExposedInputs().Execute(Context);
	Source.Update(Context);

	if (const UHurlerAnimInstance* Instance = Context.AnimInstanceProxy
		? Cast<UHurlerAnimInstance>(Context.AnimInstanceProxy->GetAnimInstanceObject())
		: nullptr)
	{
		CachedReachWarp = Instance->GetEvalSnapshot().Input.BallReachWarp;
	}
	else
	{
		CachedReachWarp = FHurlingReachWarp();
	}
}

void FAnimNode_HurlBallReach::Evaluate_AnyThread(FPoseContext& Output)
{
	// Measure total worker-thread graph evaluation cost for ABP_Hurler_MM (MotionMatching through BallReach).
	UHurlAnimMetricsSubsystem::FScopedAnimEvalTimer AnimEvalTimer;

	Source.Evaluate(Output);
	if (CachedReachWarp.bActive)
	{
		HurlingBallWarper::ApplyBallReachWarp(Output.Pose, Output.Pose.GetBoneContainer(), CachedReachWarp);
	}
}

void FAnimNode_HurlBallReach::GatherDebugData(FNodeDebugData& DebugData)
{
	FString DebugLine = DebugData.GetNodeName(this);
	DebugLine += FString::Printf(TEXT(" (Active=%d)"), CachedReachWarp.bActive ? 1 : 0);
	DebugData.AddDebugItem(DebugLine);
	Source.GatherDebugData(DebugData);
}

// -------------------------------------------------------------------------------------------------------------------
// FAnimNode_HurlPostProcess
// -------------------------------------------------------------------------------------------------------------------

void FAnimNode_HurlPostProcess::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	Source.Initialize(Context);
	CachedSerial = 0;
	CachedBoneCount = -1;
	ResetStabilizerState();
}

void FAnimNode_HurlPostProcess::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	FAnimNode_Base::CacheBones_AnyThread(Context);
	Source.CacheBones(Context);
	if (Context.AnimInstanceProxy)
	{
		RefreshBoneCache(Context.AnimInstanceProxy->GetRequiredBones());
	}
}

void FAnimNode_HurlPostProcess::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	GetEvaluateGraphExposedInputs().Execute(Context);
	Source.Update(Context);

	if (const UHurlerAnimInstance* Instance = Context.AnimInstanceProxy
		? Cast<UHurlerAnimInstance>(Context.AnimInstanceProxy->GetAnimInstanceObject())
		: nullptr)
	{
		CachedSnapshot = Instance->GetEvalSnapshot();
	}
}

void FAnimNode_HurlPostProcess::ResetDynamics(ETeleportType InTeleportType)
{
	if (InTeleportType == ETeleportType::ResetPhysics)
	{
		ResetStabilizerState();
	}
}

void FAnimNode_HurlPostProcess::ResetStabilizerState()
{
	LeftFootLock.Reset();
	RightFootLock.Reset();
	bHasPrevFrame = false;
	PrevCompToWorld = FTransform::Identity;
	PrevPelvisWorldRot = FQuat::Identity;
	bHasPrevPelvisRot = false;
	PrevSpineWorldRot = FQuat::Identity;
	bHasPrevSpineRot = false;
	for (int32 Idx = 0; Idx < 5; ++Idx)
	{
		PrevTrackedWorld[Idx] = FVector::ZeroVector;
		bHasPrevTracked[Idx] = false;
	}
}

void FAnimNode_HurlPostProcess::RefreshBoneCache(const FBoneContainer& Bones)
{
	if (CachedSerial == Bones.GetSerialNumber() && CachedBoneCount == Bones.GetCompactPoseNumBones())
	{
		return;
	}
	CachedSerial = Bones.GetSerialNumber();
	CachedBoneCount = Bones.GetCompactPoseNumBones();

	Pelvis = FindCompactBone(Bones, TEXT("pelvis"));
	Spine[0] = FindCompactBone(Bones, TEXT("spine_01"));
	Spine[1] = FindCompactBone(Bones, TEXT("spine_02"));
	Spine[2] = FindCompactBone(Bones, TEXT("spine_03"));
	Spine[3] = FindCompactBone(Bones, TEXT("spine_04"));
	Spine[4] = FindCompactBone(Bones, TEXT("spine_05"));

	Neck[0] = FindCompactBone(Bones, TEXT("neck_01"));
	Neck[1] = FindCompactBone(Bones, TEXT("neck_02"));
	if (Neck[0].GetInt() == INDEX_NONE)
	{
		Neck[0] = FindCompactBone(Bones, TEXT("neck"));
	}
	Head = FindCompactBone(Bones, TEXT("head"));

	ThighL = FindCompactBone(Bones, TEXT("thigh_l"));
	CalfL = FindCompactBone(Bones, TEXT("calf_l"));
	FootL = FindCompactBone(Bones, TEXT("foot_l"));
	BallL = FindCompactBone(Bones, TEXT("ball_l"));
	IKFootL = FindCompactBone(Bones, TEXT("ik_foot_l"));

	ThighR = FindCompactBone(Bones, TEXT("thigh_r"));
	CalfR = FindCompactBone(Bones, TEXT("calf_r"));
	FootR = FindCompactBone(Bones, TEXT("foot_r"));
	BallR = FindCompactBone(Bones, TEXT("ball_r"));
	IKFootR = FindCompactBone(Bones, TEXT("ik_foot_r"));

	UpperArmL = FindCompactBone(Bones, TEXT("upperarm_l"));
	LowerArmL = FindCompactBone(Bones, TEXT("lowerarm_l"));
	HandL = FindCompactBone(Bones, TEXT("hand_l"));
	UpperArmR = FindCompactBone(Bones, TEXT("upperarm_r"));
	LowerArmR = FindCompactBone(Bones, TEXT("lowerarm_r"));
	HandR = FindCompactBone(Bones, TEXT("hand_r"));

	UpperBodyMask.Init(0, CachedBoneCount);
	if (Spine[0].GetInt() != INDEX_NONE)
	{
		for (int32 Idx = 0; Idx < CachedBoneCount; ++Idx)
		{
			for (FCompactPoseBoneIndex Walk(Idx); Walk.GetInt() != INDEX_NONE; Walk = Bones.GetParentBoneIndex(Walk))
			{
				if (Walk == Spine[0])
				{
					UpperBodyMask[Idx] = 1;
					break;
				}
			}
		}
	}

	HeadRefRotCS = FQuat::Identity;
	for (FCompactPoseBoneIndex Walk = Head; Walk.GetInt() != INDEX_NONE; Walk = Bones.GetParentBoneIndex(Walk))
	{
		HeadRefRotCS = Bones.GetRefPoseTransform(Walk).GetRotation() * HeadRefRotCS;
	}

	const double RefFootLZ = ComputeRefPoseBoneZ(Bones, FootL);
	const double RefBallLZ = ComputeRefPoseBoneZ(Bones, BallL);
	RefAnkleOffsetLCm = (FootL.GetInt() != INDEX_NONE && BallL.GetInt() != INDEX_NONE)
		? FMath::Clamp(RefFootLZ - RefBallLZ, 0.0, 12.0) : 8.0;

	const double RefFootRZ = ComputeRefPoseBoneZ(Bones, FootR);
	const double RefBallRZ = ComputeRefPoseBoneZ(Bones, BallR);
	RefAnkleOffsetRCm = (FootR.GetInt() != INDEX_NONE && BallR.GetInt() != INDEX_NONE)
		? FMath::Clamp(RefFootRZ - RefBallRZ, 0.0, 12.0) : 8.0;
}

void FAnimNode_HurlPostProcess::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);

	const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
	if (Output.Pose.GetNumBones() == 0)
	{
		return;
	}
	RefreshBoneCache(Bones);

	const FHurlerPoseInput& Input = CachedSnapshot.Input;
	const float Dt = FMath::Max(CachedSnapshot.DeltaSeconds > 0.f ? CachedSnapshot.DeltaSeconds : Input.DeltaSeconds, 0.f);

	// ---------------------------------------------------------------------------------------------------------------
	// Stage A: Keepers (retargeted UE5 clips directly until Phase 6) + UE5 Action & Directional Skill Overlays
	// ---------------------------------------------------------------------------------------------------------------
	if (Input.bKeeperGoalStance && CachedSnapshot.UE5KeeperIdleSeq)
	{
		FPoseContext KeeperPose(Output);
		if (SampleCompatibleLoop(CachedSnapshot.UE5KeeperIdleSeq, Input.IdlePhase, KeeperPose))
		{
			const float MoveAlpha = FMath::Clamp(Input.Speed / HurlerAnim::GuardSpeed, 0.f, 1.f);
			if (MoveAlpha >= 0.02f)
			{
				const float Fwd = FMath::Max(Input.MoveLocal.Y, 0.f);
				const float Back = FMath::Max(-Input.MoveLocal.Y, 0.f);
				const float Right = FMath::Max(Input.MoveLocal.X, 0.f);
				const float Left = FMath::Max(-Input.MoveLocal.X, 0.f);
				const float Total = Fwd + Back + Right + Left;
				if (Total > UE_KINDA_SMALL_NUMBER)
				{
					FPoseContext Moving(Output);
					bool bFirst = true;
					float Accum = 0.f;
					const auto AddDir = [&](const UAnimSequence* DirSeq, float Weight)
					{
						if (Weight <= UE_KINDA_SMALL_NUMBER || !DirSeq)
						{
							return;
						}
						if (bFirst)
						{
							if (SampleCompatibleLoop(DirSeq, Input.GuardPhase, Moving))
							{
								bFirst = false;
								Accum = Weight;
							}
						}
						else
						{
							FPoseContext Other(Output);
							if (SampleCompatibleLoop(DirSeq, Input.GuardPhase, Other))
							{
								BlendPosesUniform(Moving.Pose, Other.Pose, Weight / (Accum + Weight));
								Accum += Weight;
							}
						}
					};
					AddDir(CachedSnapshot.UE5KeeperGuardFwdSeq, Fwd);
					AddDir(CachedSnapshot.UE5KeeperGuardBackSeq, Back);
					AddDir(CachedSnapshot.UE5KeeperGuardRightSeq, Right);
					AddDir(CachedSnapshot.UE5KeeperGuardLeftSeq, Left);
					if (!bFirst)
					{
						BlendPosesUniform(KeeperPose.Pose, Moving.Pose, SmoothStep01(MoveAlpha));
					}
				}
			}
			Output.Pose = KeeperPose.Pose;
		}
	}

	bool bFullLowerOverlay = false;
	if (CachedSnapshot.UE5SkillSeq && Input.SkillOverlayWeight > 0.01f)
	{
		FPoseContext SkillPose(Output);
		if (SampleCompatibleSequence(CachedSnapshot.UE5SkillSeq, Input.SkillOverlayTime, Input.bSkillOverlayLoop, SkillPose))
		{
			const float Weight = FMath::Clamp(Input.SkillOverlayWeight, 0.f, 1.f);
			const float LowerWeight = FMath::Clamp(Input.SkillOverlayLower, 0.f, 1.f);
			// A pending hurley strike takes the overlay's pelvis rotation (the hips drive the swing), so its contact pose does
			// not depend on the run cycle; the legs keep the lower-body weight.
			const float PelvisRotWeight = FMath::Max(LowerWeight, FMath::Clamp(Input.SkillOverlayPelvisRotWeight, 0.f, 1.f));
			// A pending running strike also pulls the base pelvis translation to the running-stance reference first.
			const float PelvisTransAlpha = LowerWeight < 0.5f ? FMath::Clamp(Weight * Input.SkillOverlayPelvisTransWeight, 0.f, 1.f) : 0.f;
			bFullLowerOverlay = (Weight * LowerWeight) >= 0.5f;
			for (const FCompactPoseBoneIndex Idx : Output.Pose.ForEachBoneIndex())
			{
				const bool bUpper = UpperBodyMask.IsValidIndex(Idx.GetInt()) && UpperBodyMask[Idx.GetInt()] != 0;
				const float BoneAlpha = Weight * (bUpper ? 1.f : LowerWeight);
				if (Idx == Pelvis && PelvisTransAlpha > UE_KINDA_SMALL_NUMBER)
				{
					Output.Pose[Idx].SetLocation(FMath::Lerp(Output.Pose[Idx].GetLocation(), FVector(Input.SkillOverlayRunPelvisRef), PelvisTransAlpha));
				}
				if (Idx == Pelvis && PelvisRotWeight > LowerWeight)
				{
					const FQuat Rotation = FQuat::Slerp(Output.Pose[Idx].GetRotation(), SkillPose.Pose[Idx].GetRotation(),
						Weight * PelvisRotWeight).GetNormalized();
					Output.Pose[Idx].BlendWith(SkillPose.Pose[Idx], BoneAlpha);
					Output.Pose[Idx].SetRotation(Rotation);
				}
				else if (BoneAlpha > UE_KINDA_SMALL_NUMBER)
				{
					Output.Pose[Idx].BlendWith(SkillPose.Pose[Idx], BoneAlpha);
				}
			}
		}
	}
	else if (CachedSnapshot.UE5ActionSeq && Input.ActionWeight > 0.01f)
	{
		FPoseContext ActionPose(Output);
		if (SampleCompatibleSequence(CachedSnapshot.UE5ActionSeq, Input.ActionTime, false, ActionPose))
		{
			const float Weight = FMath::Clamp(Input.ActionWeight, 0.f, 1.f);
			const float LowerWeight = FMath::Clamp(Input.ActionLower, 0.f, 1.f);
			bFullLowerOverlay = (Weight * LowerWeight) >= 0.5f;
			for (const FCompactPoseBoneIndex Idx : Output.Pose.ForEachBoneIndex())
			{
				const bool bUpper = UpperBodyMask.IsValidIndex(Idx.GetInt()) && UpperBodyMask[Idx.GetInt()] != 0;
				const float BoneAlpha = Weight * (bUpper ? 1.f : LowerWeight);
				if (BoneAlpha > UE_KINDA_SMALL_NUMBER)
				{
					Output.Pose[Idx].BlendWith(ActionPose.Pose[Idx], BoneAlpha);
				}
			}
		}
	}

	if (FMath::Abs(Input.StrikeForwardCorrection) > UE_KINDA_SMALL_NUMBER)
	{
		Output.Pose[FCompactPoseBoneIndex(0)].AddToTranslation(FVector(0.0, Input.StrikeForwardCorrection, 0.0));
	}

	// Phase 5: Advance 0.2 s smooth EHurleyCarry weights before CS init so DefendHook's additive -10 cm
	// pelvis crouch drop applies in local pose space and propagates cleanly to all children with 0 pose pops.
	const int32 ActiveCarryIdx = FMath::Clamp(static_cast<int32>(Input.HurleyCarryState), 0, 5);
	const float CarryBlendSpeed = (Dt > 1e-5f) ? (Dt / 0.20f) : 1.f;
	float CarryWeightSum = 0.f;
	for (int32 s = 0; s < 6; ++s)
	{
		const float TargetW = (s == ActiveCarryIdx) ? 1.f : 0.f;
		CarryStateWeights[s] = FMath::FInterpConstantTo(CarryStateWeights[s], TargetW, 1.f, CarryBlendSpeed);
		CarryWeightSum += CarryStateWeights[s];
	}
	if (CarryWeightSum > 1e-4f)
	{
		for (int32 s = 0; s < 6; ++s)
		{
			CarryStateWeights[s] /= CarryWeightSum;
		}
	}
	const float ActionBusy = FMath::Max(Input.ActionWeight, Input.SkillOverlayWeight);
	const bool bSoloCarryActive = !Input.bKeeperGoalStance && Input.HurleyCarryState == EHurleyCarry::Solo && Input.ActionLower < 0.5f;
	// fix-visual-qa-1 V6: the keeper's goal stance fades the carry layer out (and back in when he takes the ball).
	const float StanceOff = 1.f - FMath::Clamp(Input.KeeperStanceAlpha, 0.f, 1.f);
	const float CarryLayerAlpha = bSoloCarryActive
		? 1.f
		: (ActionBusy < 0.85f
			? SmoothStep01(FMath::Clamp((0.85f - ActionBusy) / 0.35f, 0.f, 1.f)) * StanceOff
			: 0.f);
	const float WDefendPre = CarryStateWeights[static_cast<int32>(EHurleyCarry::DefendHook)] * CarryLayerAlpha;
	if (WDefendPre > 1e-3f && Pelvis.GetInt() != INDEX_NONE)
	{
		Output.Pose[Pelvis].AddToTranslation(FVector(0.0, 0.0, -10.0 * static_cast<double>(WDefendPre)));
	}

	// Phase 7: Subtle archetype movement signature (PelvisCrouchOffsetCm in local space before CSPose.InitPose
	// so leg IK cleanly absorbs the -3 cm Agile/Explosive crouch or +1 cm Lengthy lift with 0 pose pops).
	const FHurlArchetypeAnimData& ArchProfile = UHurlArchetypeAnimProfile::GetDefaultProfile(Input.ArchetypeIndex);
	const float ArchStanceAlpha = CarryLayerAlpha * FMath::Lerp(0.45f, 1.0f, SmoothStep01(FMath::Clamp(Input.Speed / 400.f, 0.f, 1.f)));
	const float ArchRunAlpha = CarryLayerAlpha * SmoothStep01(FMath::Clamp((Input.Speed - 120.f) / 380.f, 0.f, 1.f));
	const float ArchPelvisCm = FMath::Clamp(ArchProfile.PelvisCrouchOffsetCm, -4.f, 4.f) * ArchStanceAlpha;
	if (FMath::Abs(ArchPelvisCm) > 1e-3f && Pelvis.GetInt() != INDEX_NONE)
	{
		Output.Pose[Pelvis].AddToTranslation(FVector(0.0, 0.0, static_cast<double>(ArchPelvisCm)));
	}
	Output.Pose.NormalizeRotations();

	// ---------------------------------------------------------------------------------------------------------------
	// Component-space post-processes: B (Lean + Look), P7 (Archetype Signature), D (Off-ball hurley), C (Foot-Lock IK)
	// ---------------------------------------------------------------------------------------------------------------
	FCSPose<FCompactPose> CSPose;
	CSPose.InitPose(Output.Pose);
	bool bModifiedCS = false;

	// ---- Stage B: Procedural Lean (spine_01..05, including Phase 7 ±4 deg SpineLeanOffsetDeg) & Head Look ----
	const float ArchSpineLeanRad = FMath::DegreesToRadians(FMath::Clamp(ArchProfile.SpineLeanOffsetDeg, -4.f, 4.f)) * ArchStanceAlpha;
	const float TotalLeanForward = Input.LeanForward + ArchSpineLeanRad;
	const bool bLean = (FMath::Abs(TotalLeanForward) > 1e-3f || FMath::Abs(Input.LeanRight) > 1e-3f)
		&& Spine[0].GetInt() != INDEX_NONE;
	if (bLean)
	{
		const FVector Tilted = FVector(-FMath::Sin(Input.LeanRight), FMath::Sin(TotalLeanForward), 1.0).GetSafeNormal();
		const FQuat LeanQuat = FQuat::FindBetweenNormals(FVector::ZAxisVector, Tilted);
		static constexpr float RawSpineShare[5] = {0.28f, 0.24f, 0.20f, 0.16f, 0.12f};
		float ValidSum = 0.f;
		for (int32 I = 0; I < 5; ++I)
		{
			if (Spine[I].GetInt() != INDEX_NONE)
			{
				ValidSum += RawSpineShare[I];
			}
		}
		if (ValidSum > UE_KINDA_SMALL_NUMBER)
		{
			for (int32 I = 0; I < 5; ++I)
			{
				if (Spine[I].GetInt() != INDEX_NONE)
				{
					RotateBoneCS(CSPose, Spine[I], FQuat::Slerp(FQuat::Identity, LeanQuat, RawSpineShare[I] / ValidSum));
				}
			}
			bModifiedCS = true;
		}
	}

	if (Input.LookWeight > 1e-3f && Head.GetInt() != INDEX_NONE)
	{
		const FTransform HeadSpace = CSPose.GetComponentSpaceTransform(Head);
		const FQuat Current = HeadSpace.GetRotation() * HeadRefRotCS.Inverse();
		const FVector Facing = Current.RotateVector(FVector::YAxisVector);
		FVector Wanted = (Input.LookLocal - HeadSpace.GetLocation()).GetSafeNormal();
		if (!Wanted.IsNearlyZero())
		{
			constexpr double ConeLimitRad = FMath::DegreesToRadians(75.0);
			const double Angle = FMath::Acos(FMath::Clamp(FVector::DotProduct(Wanted, FVector::YAxisVector), -1.0, 1.0));
			if (Angle > ConeLimitRad)
			{
				Wanted = FMath::Lerp(FVector::YAxisVector, Wanted, ConeLimitRad / Angle).GetSafeNormal();
			}
			const FQuat Swing = FQuat::FindBetweenNormals(Facing, Wanted);
			const FQuat Weighted = FQuat::Slerp(FQuat::Identity, Swing, FMath::Clamp(Input.LookWeight, 0.f, 1.f));
			if (Neck[0].GetInt() != INDEX_NONE && Neck[1].GetInt() != INDEX_NONE)
			{
				RotateBoneCS(CSPose, Neck[0], FQuat::Slerp(FQuat::Identity, Weighted, 0.20f));
				RotateBoneCS(CSPose, Neck[1], FQuat::Slerp(FQuat::Identity, Weighted, 0.25f));
				RotateBoneCS(CSPose, Head, FQuat::Slerp(FQuat::Identity, Weighted, 0.55f));
			}
			else
			{
				RotateBoneCS(CSPose, Neck[0], FQuat::Slerp(FQuat::Identity, Weighted, 0.35f));
				RotateBoneCS(CSPose, Head, FQuat::Slerp(FQuat::Identity, Weighted, 0.65f));
			}
			bModifiedCS = true;
		}
	}

	// ---- Phase 7 Subtle Shoulder Sway & Arm Swing Signature on clavicle_l/r & upperarm_l/r during running ----
	// A skill overlay owns the arms and shoulders: the run's archetype sway fades out under it.
	const float ArchSwayAlpha = ArchRunAlpha * (1.f - FMath::Clamp(Input.SkillOverlayWeight, 0.f, 1.f));
	if (ArchSwayAlpha > 1e-3f)
	{
		const float SwayBias = FMath::Clamp(ArchProfile.ShoulderSwayScale, 0.85f, 1.15f) - 1.f;
		const float ArmBias = FMath::Clamp(ArchProfile.ArmSwingScale, 0.85f, 1.15f) - 1.f;
		const double GaitWave = FMath::Sin(static_cast<double>(Input.GaitPhase) * 2.0 * PI);

		if (FMath::Abs(SwayBias) > 1e-4f)
		{
			const FCompactPoseBoneIndex ClavicleL = FindCompactBone(Bones, TEXT("clavicle_l"));
			const FCompactPoseBoneIndex ClavicleR = FindCompactBone(Bones, TEXT("clavicle_r"));
			const double SwayYawDeg = static_cast<double>(SwayBias) * 14.0 * static_cast<double>(ArchSwayAlpha) * GaitWave;
			const double SwayRollDeg = static_cast<double>(SwayBias) * 8.0 * static_cast<double>(ArchSwayAlpha) * GaitWave;
			if (ClavicleL.GetInt() != INDEX_NONE)
			{
				const FQuat ClavLDelta = (FQuat(FVector::ZAxisVector, FMath::DegreesToRadians(SwayYawDeg))
					* FQuat(FVector::YAxisVector, FMath::DegreesToRadians(SwayRollDeg))).GetNormalized();
				RotateBoneCS(CSPose, ClavicleL, ClavLDelta);
				bModifiedCS = true;
			}
			if (ClavicleR.GetInt() != INDEX_NONE)
			{
				const FQuat ClavRDelta = (FQuat(FVector::ZAxisVector, FMath::DegreesToRadians(SwayYawDeg))
					* FQuat(FVector::YAxisVector, FMath::DegreesToRadians(-SwayRollDeg))).GetNormalized();
				RotateBoneCS(CSPose, ClavicleR, ClavRDelta);
				bModifiedCS = true;
			}
		}

		if (FMath::Abs(ArmBias) > 1e-4f)
		{
			const float TwoHandActive = FMath::Clamp(
				CarryStateWeights[static_cast<int32>(EHurleyCarry::TwoHandReady)]
				+ CarryStateWeights[static_cast<int32>(EHurleyCarry::DefendHook)], 0.f, 1.f);
			const float LeftArmFree = (1.f - FMath::Clamp(Input.CarryAlpha, 0.f, 1.f)) * (1.f - TwoHandActive);
			const double SwingDeg = static_cast<double>(ArmBias) * 26.0 * static_cast<double>(ArchSwayAlpha) * GaitWave;
			if (UpperArmL.GetInt() != INDEX_NONE && LeftArmFree > 1e-3f)
			{
				RotateBoneCS(CSPose, UpperArmL, FQuat(FVector::XAxisVector, FMath::DegreesToRadians(SwingDeg * static_cast<double>(LeftArmFree))));
				bModifiedCS = true;
			}
			if (UpperArmR.GetInt() != INDEX_NONE)
			{
				RotateBoneCS(CSPose, UpperArmR, FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-SwingDeg * 0.70)));
				bModifiedCS = true;
			}
		}
	}

	// ---- Stage D: Phase 5 Mesh-Space Additive EHurleyCarry Upper-Body System (Section 5.1 & 5.2) ----
	// Base pose stays 100% Motion Matching: spine_01..05 yaw counter-rotation is NEVER overwritten.
	if (CarryLayerAlpha > 1e-3f && UpperArmR.GetInt() != INDEX_NONE && LowerArmR.GetInt() != INDEX_NONE && HandR.GetInt() != INDEX_NONE)
	{
		const float WOneHand  = CarryStateWeights[static_cast<int32>(EHurleyCarry::OneHandRun)] * CarryLayerAlpha;
		const float WSprint   = CarryStateWeights[static_cast<int32>(EHurleyCarry::SprintPump)] * CarryLayerAlpha;
		const float WTwoHand  = CarryStateWeights[static_cast<int32>(EHurleyCarry::TwoHandReady)] * CarryLayerAlpha;
		const float WBall     = CarryStateWeights[static_cast<int32>(EHurleyCarry::BallCarry)] * CarryLayerAlpha;
		const float WSolo     = CarryStateWeights[static_cast<int32>(EHurleyCarry::Solo)] * CarryLayerAlpha;
		const float WDefend   = WDefendPre;

		// Right arm & wrist additive hurley carry pose (never touches spine_01..05!).
		const float RightArmW = FMath::Clamp(WOneHand + WSprint + WTwoHand + WBall + WSolo + WDefend, 0.f, 1.f);
		if (RightArmW > 1e-3f)
		{
			const FTransform UpperTM = CSPose.GetComponentSpaceTransform(UpperArmR);
			const FTransform HandTM = CSPose.GetComponentSpaceTransform(HandR);
			constexpr double MinSafeHandX = -21.0;
			const double ArmDrop = FMath::Max(15.0, UpperTM.GetLocation().Z - HandTM.GetLocation().Z);
			const double MaxSafeAdductDeg = (HandTM.GetLocation().X < MinSafeHandX)
				? FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((MinSafeHandX - HandTM.GetLocation().X) / ArmDrop, 0.0, 0.45)))
				: 0.0;

			// SprintPump: subtle opposite-knee-timed hip pump; OneHandRun: relaxed adduction close to leg;
			// Solo: raise forearm to mid-height (waist/navel level) with hurley held parallel to the ground.
			const double PumpWave = FMath::Sin(static_cast<double>(Input.GaitPhase) * 2.0 * PI);
			const double AdductDeg = FMath::Min(10.0, MaxSafeAdductDeg) * static_cast<double>(WOneHand + WSprint + WBall)
				+ 4.0 * static_cast<double>(WTwoHand + WDefend)
				- 6.0 * static_cast<double>(WSolo);
			const double ShoulderPitchDeg = -8.0 * static_cast<double>(WOneHand + WBall)
				+ (-12.0 + 9.0 * PumpWave) * static_cast<double>(WSprint)
				+ 12.0 * static_cast<double>(WTwoHand)
				+ 18.0 * static_cast<double>(WDefend)
				+ 22.0 * static_cast<double>(WSolo);

			const FQuat UpperDelta = (FQuat(FVector(0.0, -1.0, 0.0), FMath::DegreesToRadians(AdductDeg))
				* FQuat(FVector::XAxisVector, FMath::DegreesToRadians(ShoulderPitchDeg))).GetNormalized();
			RotateBoneCS(CSPose, UpperArmR, UpperDelta);

			const double ForearmDeg = -4.0 * static_cast<double>(WOneHand)
				+ (-8.0 + 6.0 * PumpWave) * static_cast<double>(WSprint)
				+ 16.0 * static_cast<double>(WTwoHand + WDefend)
				+ 6.0 * static_cast<double>(WBall)
				+ 62.0 * static_cast<double>(WSolo);
			RotateBoneCS(CSPose, LowerArmR, FQuat(FVector::XAxisVector, FMath::DegreesToRadians(ForearmDeg)));

			// Compute weighted target hurley shaft direction in component space (+Y forward, -X right, +Z up).
			static const FQuat HurleyGripQ = FRotator(25.4483, -70.5396, -51.7657).Quaternion();
			static const FVector HurleyShaftInHandR = HurleyGripQ.GetAxisZ().GetSafeNormal();
			static const FVector HurleyFaceInHandR = HurleyGripQ.GetAxisY().GetSafeNormal();
			const FVector DirOneHand  = FVector(-0.10, 0.89, -0.44).GetSafeNormal(); // ~26 deg forward-down beside right leg
			const FVector DirSprint   = FVector(-0.14, 0.86, -0.49).GetSafeNormal(); // low by hip, swinging with opposite knee
			const FVector DirTwoHand  = FVector(0.68, 0.56, -0.47).GetSafeNormal();  // ~45 deg across body, bas at knee height
			const FVector DirBall     = FVector(-0.08, 0.90, -0.42).GetSafeNormal(); // ready to solo
			const FVector DirSolo     = FVector(0.24, 0.97, 0.01).GetSafeNormal();   // parallel to the ground at mid-height!
			const FVector DirDefend   = FVector(0.32, 0.82, -0.48).GetSafeNormal();  // out front ~30 cm off ground

			const FVector BlendedDir = (DirOneHand * WOneHand
				+ DirSprint * WSprint
				+ DirTwoHand * WTwoHand
				+ DirBall * WBall
				+ DirSolo * WSolo
				+ DirDefend * WDefend).GetSafeNormal();

			if (!BlendedDir.IsNearlyZero())
			{
				const FTransform PostHandTM = CSPose.GetComponentSpaceTransform(HandR);
				const FVector CurrShaftCS = PostHandTM.TransformVectorNoScale(HurleyShaftInHandR).GetSafeNormal();
				FQuat AlignDelta = FQuat::FindBetweenNormals(CurrShaftCS, BlendedDir);
				if (WSolo > 0.05f)
				{
					// Roll the wrist around the horizontal shaft so the flat face of the bas points straight up (+Z).
					const FVector RotFaceCS = AlignDelta.RotateVector(PostHandTM.TransformVectorNoScale(HurleyFaceInHandR)).GetSafeNormal();
					const FVector FaceProj = (RotFaceCS - BlendedDir * FVector::DotProduct(RotFaceCS, BlendedDir)).GetSafeNormal();
					const FVector UpProj = (FVector::UpVector - BlendedDir * FVector::DotProduct(FVector::UpVector, BlendedDir)).GetSafeNormal();
					if (!FaceProj.IsNearlyZero() && !UpProj.IsNearlyZero())
					{
						const FQuat RollToUp = FQuat::FindBetweenNormals(FaceProj, UpProj);
						AlignDelta = (FQuat::Slerp(FQuat::Identity, RollToUp, WSolo) * AlignDelta).GetNormalized();
					}
				}
				const float AlignStrength = FMath::Lerp(0.82f, 0.96f, WSolo) * RightArmW;
				RotateBoneCS(CSPose, HandR, FQuat::Slerp(FQuat::Identity, AlignDelta, AlignStrength));
			}
			bModifiedCS = true;
		}

		// 3. BallCarry: additive left-arm bend holding sliotar close to chest while keeping spine_01..05 100% Motion Matched!
		if (WBall > 1e-3f && UpperArmL.GetInt() != INDEX_NONE && LowerArmL.GetInt() != INDEX_NONE)
		{
			RotateBoneCS(CSPose, UpperArmL, FQuat(FVector::XAxisVector, FMath::DegreesToRadians(18.0 * static_cast<double>(WBall))));
			RotateBoneCS(CSPose, LowerArmL,
				(FQuat(FVector(0.0, 0.0, 1.0), FMath::DegreesToRadians(-28.0 * static_cast<double>(WBall)))
				 * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(38.0 * static_cast<double>(WBall)))).GetNormalized());
			bModifiedCS = true;
		}
	}

	// ---- Stage C: Analytical Foot-Lock & Contact Grounding + Continuous Inter-Frame Pop Damper ----
	const FTransform CompToWorld = Output.AnimInstanceProxy ? Output.AnimInstanceProxy->GetComponentTransform() : FTransform::Identity;
	const double ScaleZ = FMath::Max(FMath::Abs(CompToWorld.GetScale3D().Z), 0.01);
	const double TeleportDistCm = FMath::Max(100.0, 1800.0 * static_cast<double>(Dt));
	const bool bTeleportOrFirst = !bHasPrevFrame || Dt <= 1e-5f || Dt > 0.25f
		|| FVector::Dist(CompToWorld.GetLocation(), PrevCompToWorld.GetLocation()) > TeleportDistCm;

	if (bTeleportOrFirst)
	{
		ResetStabilizerState();
	}

	const FVector ActorRootDelta = bHasPrevFrame ? (CompToWorld.GetLocation() - PrevCompToWorld.GetLocation()) : FVector::ZeroVector;
	const double DtScale = FMath::Clamp(static_cast<double>(Dt) / (1.0 / 60.0), 0.72, 1.05);
	const double MaxPelvisExcessCm = FMath::Clamp(3.6 * DtScale, 2.8, 3.9);
	const double MaxHandExcessCm = FMath::Clamp(4.0 * DtScale, 3.0, 4.2);
	const double MaxFootJumpCm = FMath::Clamp(4.2 * DtScale, 3.2, 4.5);

	const bool bAllowLocomotionDamp = !bFullLowerOverlay && Input.ActionLower < 0.5f && Input.SkillOverlayLower < 0.5f;

	// 1. Damp Pelvis & Spine[0] FIRST (parent before children!) during locomotion so subsequent Foot-Lock IK solves
	//    against the final pelvis and sudden 180-deg turn flips stay smoothly within arm/leg IK reach.
	if (bAllowLocomotionDamp && bHasPrevFrame && Dt > 1e-5f && Pelvis.GetInt() != INDEX_NONE && bHasPrevTracked[0])
	{
		FTransform PelvisTM = CSPose.GetComponentSpaceTransform(Pelvis);
		bool bPelvisChanged = false;

		const FVector CurrWorld = CompToWorld.TransformPosition(PelvisTM.GetLocation());
		const FVector ExpectedWorld = PrevTrackedWorld[0] + ActorRootDelta;
		const FVector Excess = CurrWorld - ExpectedWorld;
		if (Excess.SizeSquared() > MaxPelvisExcessCm * MaxPelvisExcessCm)
		{
			const FVector ClampedWorld = ExpectedWorld + Excess.GetClampedToMaxSize(MaxPelvisExcessCm);
			PelvisTM.SetLocation(CompToWorld.InverseTransformPosition(ClampedWorld));
			bPelvisChanged = true;
		}

		if (bHasPrevPelvisRot)
		{
			const FQuat CurrWorldRot = (CompToWorld.GetRotation() * PelvisTM.GetRotation()).GetNormalized();
			const double MaxRotRad = FMath::DegreesToRadians(14.0 * DtScale);
			const double AngDist = PrevPelvisWorldRot.AngularDistance(CurrWorldRot);
			if (AngDist > MaxRotRad && AngDist > 1e-4)
			{
				const FQuat ClampedWorldRot = FQuat::Slerp(PrevPelvisWorldRot, CurrWorldRot, MaxRotRad / AngDist).GetNormalized();
				PelvisTM.SetRotation((CompToWorld.GetRotation().Inverse() * ClampedWorldRot).GetNormalized());
				bPelvisChanged = true;
			}
		}

		if (bPelvisChanged)
		{
			SafeSetBoneCS(CSPose, Pelvis, PelvisTM);
			bModifiedCS = true;
		}

		if (Spine[0].GetInt() != INDEX_NONE && bHasPrevSpineRot)
		{
			FTransform SpineTM = CSPose.GetComponentSpaceTransform(Spine[0]);
			const FQuat CurrSpineWorldRot = (CompToWorld.GetRotation() * SpineTM.GetRotation()).GetNormalized();
			const double MaxSpineRotRad = FMath::DegreesToRadians(16.0 * DtScale);
			const double SpineAngDist = PrevSpineWorldRot.AngularDistance(CurrSpineWorldRot);
			if (SpineAngDist > MaxSpineRotRad && SpineAngDist > 1e-4)
			{
				const FQuat ClampedSpineRot = FQuat::Slerp(PrevSpineWorldRot, CurrSpineWorldRot, MaxSpineRotRad / SpineAngDist).GetNormalized();
				SpineTM.SetRotation((CompToWorld.GetRotation().Inverse() * ClampedSpineRot).GetNormalized());
				SafeSetBoneCS(CSPose, Spine[0], SpineTM);
				bModifiedCS = true;
			}
		}
	}

	const bool bAllowFootLock = Input.KeeperStanceAlpha < 0.999f
		&& !bFullLowerOverlay
		&& Input.ActionLower < 0.5f
		&& Input.SkillOverlayLower < 0.5f
		&& CachedSnapshot.bSlopeAllowsFootPlacement
		&& Input.bEnableFootLock
		&& Dt > 1e-5f;

	const FVector2D Vel2D(CachedSnapshot.ActorVelocityWS.X, CachedSnapshot.ActorVelocityWS.Y);
	const bool bHasVelDir = Vel2D.SizeSquared() > 400.0;
	const FVector2D VelDir2D = bHasVelDir ? Vel2D.GetSafeNormal() : FVector2D::ZeroVector;
	const double GroundZ = static_cast<double>(Input.GroundZ);

	// 2. Analytical 2-bone Foot-Lock & Contact Grounding with closed-loop MetaHuman retarget offset compensation.
	auto ProcessFootLock = [&](
		FFootLockChannel& Channel,
		int32 TrackedSlot,
		FCompactPoseBoneIndex Thigh,
		FCompactPoseBoneIndex Calf,
		FCompactPoseBoneIndex Foot,
		FCompactPoseBoneIndex Ball,
		FCompactPoseBoneIndex IKFoot,
		double AnkleOffsetLocalCm,
		const FVector& RetargetOffsetCS)
	{
		if (Thigh.GetInt() == INDEX_NONE || Calf.GetInt() == INDEX_NONE || Foot.GetInt() == INDEX_NONE)
		{
			Channel.Reset();
			return;
		}

		// Critically-damped first-order lead cancels 1-frame FK-retarget lag during stance without overshoot.
		FVector EffectiveOffsetCS = RetargetOffsetCS;
		if (Channel.bHasPrevRetargetOffset && Channel.bLocked)
		{
			EffectiveOffsetCS += ((RetargetOffsetCS - Channel.PrevRetargetOffsetCS) * 0.35).GetClampedToMaxSize(0.45);
		}
		Channel.PrevRetargetOffsetCS = RetargetOffsetCS;
		Channel.bHasPrevRetargetOffset = true;

		const FVector AnimFootCS = CSPose.GetComponentSpaceTransform(Foot).GetLocation();
		const FVector RenderedFootCS = AnimFootCS + EffectiveOffsetCS;
		const FVector AnimFootWorld = CompToWorld.TransformPosition(RenderedFootCS);
		const double AnkleOffsetWorldCm = AnkleOffsetLocalCm * ScaleZ;

		double SoleZ = (AnimFootWorld.Z - GroundZ) - AnkleOffsetWorldCm;
		if (Ball.GetInt() != INDEX_NONE)
		{
			const FVector RenderedBallCS = CSPose.GetComponentSpaceTransform(Ball).GetLocation() + EffectiveOffsetCS;
			const FVector AnimBallWorld = CompToWorld.TransformPosition(RenderedBallCS);
			SoleZ = FMath::Min(AnimBallWorld.Z - GroundZ, SoleZ);
		}

		const double AnimVertSpeedCmS = (Channel.bHasPrevAnimFoot && Dt > 1e-5f)
			? FMath::Abs((AnimFootWorld.Z - Channel.PrevAnimFootWorld.Z) / static_cast<double>(Dt))
			: 0.0;
		Channel.PrevAnimFootWorld = AnimFootWorld;
		Channel.bHasPrevAnimFoot = true;

		if (!bAllowFootLock)
		{
			Channel.bLocked = false;
			Channel.LockAlpha = FMath::Max(0.f, Channel.LockAlpha - Dt / 0.09f);
		}
		else
		{
			const FVector HipCS = CSPose.GetComponentSpaceTransform(Thigh).GetLocation();
			const FVector HipWorld = CompToWorld.TransformPosition(HipCS);
			const FVector2D HipXY(HipWorld.X, HipWorld.Y);
			const FVector2D RenderedFootXY(AnimFootWorld.X, AnimFootWorld.Y);
			const double MinGroundAnkleZ = GroundZ + AnkleOffsetWorldCm + 0.8;
			const double GroundTargetAnkleZ = GroundZ + AnkleOffsetWorldCm + 1.5;

			if (!Channel.bLocked)
			{
				// Lock as the cleat enters stance contact so even the first contact frame sits pinned on turf.
				if (SoleZ < 5.5 && AnimVertSpeedCmS < 65.0 && Input.Speed < 850.f)
				{
					bool bCanLockNow = true;
					FVector2D LockAnchorXY = RenderedFootXY;
					if (bHasPrevTracked[TrackedSlot])
					{
						const FVector PrevRenderedWorld = PrevTrackedWorld[TrackedSlot]
							+ CompToWorld.TransformVector(RetargetOffsetCS);
						const FVector2D PrevXY(PrevRenderedWorld.X, PrevRenderedWorld.Y);
						const double DistFromPrevXY = FVector2D::Distance(PrevXY, RenderedFootXY);
						if (DistFromPrevXY > 5.0)
						{
							// Foot is still sweeping across a blend transition (> 5 cm away from last rendered position);
							// let swing clearance step it cleanly over the turf first instead of dragging at 240 cm/s.
							bCanLockNow = false;
						}
						else
						{
							const double PrevSoleZ = (PrevRenderedWorld.Z - GroundZ) - AnkleOffsetWorldCm;
							if (PrevSoleZ < 5.5)
							{
								LockAnchorXY = PrevXY;
							}
						}
					}

					if (bCanLockNow)
					{
						Channel.bLocked = true;
						Channel.LockedWorldXY = LockAnchorXY;
						Channel.LockedAnkleWorldZ = FMath::Max(AnimFootWorld.Z, MinGroundAnkleZ);
						Channel.LockAlpha = 1.f;
					}
					else if (Channel.LockAlpha > 0.f)
					{
						Channel.LockAlpha = FMath::Max(0.f, Channel.LockAlpha - Dt / 0.09f);
					}
				}
				else if (Channel.LockAlpha > 0.f)
				{
					Channel.LockAlpha = FMath::Max(0.f, Channel.LockAlpha - Dt / 0.09f);
				}
			}
			else
			{
				const double StretchFromAnimXY = FVector2D::Distance(Channel.LockedWorldXY, RenderedFootXY);
				const double BehindHipCm = bHasVelDir
					? FVector2D::DotProduct(HipXY - Channel.LockedWorldXY, VelDir2D)
					: 0.0;
				const bool bShouldRelease = (SoleZ > 6.5)
					|| (BehindHipCm > 46.0)
					|| (StretchFromAnimXY > 46.0)
					|| (Input.Speed >= 850.f)
					|| (Input.bCutFlickActive && StretchFromAnimXY > 42.0);

				if (bShouldRelease)
				{
					Channel.bLocked = false;
					Channel.LockAlpha = FMath::Max(0.f, Channel.LockAlpha - Dt / 0.09f);
				}
				else
				{
					Channel.LockAlpha = FMath::Min(1.f, Channel.LockAlpha + Dt / 0.025f);
					Channel.LockedAnkleWorldZ = FMath::FInterpConstantTo(
						Channel.LockedAnkleWorldZ, GroundTargetAnkleZ, static_cast<double>(Dt), 4.0);
				}
			}

			if (Channel.LockAlpha > 1e-4f)
			{
				const float BlendAlpha = SmoothStep01(Channel.LockAlpha) * StanceOff;
				if (Channel.bLocked)
				{
					const double TargetZ = FMath::Max(Channel.LockedAnkleWorldZ, MinGroundAnkleZ);
					const FVector DesiredRenderedWorld(Channel.LockedWorldXY.X, Channel.LockedWorldXY.Y, TargetZ);
					const FVector DriverTargetCS = CompToWorld.InverseTransformPosition(DesiredRenderedWorld) - EffectiveOffsetCS;
					if (SolveTwoBoneIKClamped(CSPose, Thigh, Calf, Foot, DriverTargetCS, FVector::YAxisVector, BlendAlpha, 0.985, true))
					{
						SyncIKFootToFK(CSPose, Foot, IKFoot);
						bModifiedCS = true;
						const FVector SolvedCS = CSPose.GetComponentSpaceTransform(Foot).GetLocation();
						if (FVector::Dist2D(SolvedCS, DriverTargetCS) > 6.0)
						{
							Channel.bLocked = false;
						}
					}
				}
				else
				{
					// Release phase: interpolate XY smoothly back toward FK while lifting Z cleanly off the turf (push-off arc).
					const double ReleaseX = FMath::Lerp(AnimFootWorld.X, Channel.LockedWorldXY.X, static_cast<double>(BlendAlpha));
					const double ReleaseY = FMath::Lerp(AnimFootWorld.Y, Channel.LockedWorldXY.Y, static_cast<double>(BlendAlpha));
					const double LiftArc = 6.5 * static_cast<double>(FMath::Sin(PI * FMath::Clamp(1.f - Channel.LockAlpha, 0.2f, 0.9f)));
					const double TargetZ = FMath::Max(FMath::Max(AnimFootWorld.Z, Channel.LockedAnkleWorldZ) + LiftArc, GroundZ + AnkleOffsetWorldCm + 6.4);
					const FVector DesiredRenderedWorld(ReleaseX, ReleaseY, TargetZ);
					const FVector DriverTargetCS = CompToWorld.InverseTransformPosition(DesiredRenderedWorld) - EffectiveOffsetCS;
					if (SolveTwoBoneIKClamped(CSPose, Thigh, Calf, Foot, DriverTargetCS, FVector::YAxisVector, 1.f, 0.985, true))
					{
						SyncIKFootToFK(CSPose, Foot, IKFoot);
						bModifiedCS = true;
					}
				}
			}
			else if (AnimFootWorld.Z < MinGroundAnkleZ)
			{
				const FVector GroundedRenderedWorld(AnimFootWorld.X, AnimFootWorld.Y, MinGroundAnkleZ);
				const FVector DriverGroundedCS = CompToWorld.InverseTransformPosition(GroundedRenderedWorld) - EffectiveOffsetCS;
				if (SolveTwoBoneIKClamped(CSPose, Thigh, Calf, Foot, DriverGroundedCS, FVector::YAxisVector, 1.f, 0.985, true))
				{
					SyncIKFootToFK(CSPose, Foot, IKFoot);
					bModifiedCS = true;
				}
			}
			return;
		}

		if (Channel.LockAlpha > 1e-4f)
		{
			const FVector DesiredRenderedWorld(Channel.LockedWorldXY.X, Channel.LockedWorldXY.Y, Channel.LockedAnkleWorldZ);
			const FVector DriverTargetCS = CompToWorld.InverseTransformPosition(DesiredRenderedWorld) - EffectiveOffsetCS;
			const float BlendAlpha = SmoothStep01(Channel.LockAlpha) * StanceOff;
			if (SolveTwoBoneIKClamped(CSPose, Thigh, Calf, Foot, DriverTargetCS, FVector::YAxisVector, BlendAlpha, 0.985, true))
			{
				SyncIKFootToFK(CSPose, Foot, IKFoot);
				bModifiedCS = true;
			}
		}
	};

	ProcessFootLock(LeftFootLock, 1, ThighL, CalfL, FootL, BallL, IKFootL, RefAnkleOffsetLCm, CachedSnapshot.RetargetFootOffsetL_CS);
	ProcessFootLock(RightFootLock, 2, ThighR, CalfR, FootR, BallR, IKFootR, RefAnkleOffsetRCm, CachedSnapshot.RetargetFootOffsetR_CS);

	// 3. Limb Pose-Pop Damper + swing-phase turf clearance (locomotion only; never clamps authored full-body strikes).
	if (bAllowLocomotionDamp && bHasPrevFrame && Dt > 1e-5f)
	{
		auto DampFoot = [&](
			int32 Slot,
			bool bIsLocked,
			FCompactPoseBoneIndex RootB,
			FCompactPoseBoneIndex MidB,
			FCompactPoseBoneIndex EndB,
			FCompactPoseBoneIndex BallB,
			FCompactPoseBoneIndex SyncIKBone,
			double AnkleOffsetLocalCm,
			const FVector& RetargetOffsetCS)
		{
			if (EndB.GetInt() == INDEX_NONE || !bHasPrevTracked[Slot])
			{
				return;
			}
			const FVector CurrWorld = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(EndB).GetLocation());
			if (bIsLocked)
			{
				const FVector WorldDelta = CurrWorld - PrevTrackedWorld[Slot];
				if (WorldDelta.SizeSquared() > MaxFootJumpCm * MaxFootJumpCm)
				{
					FVector DesiredDelta = WorldDelta;
					const double RetargetZ = CompToWorld.TransformVector(RetargetOffsetCS).Z;
					const double CurrSoleZ = (PrevTrackedWorld[Slot].Z + DesiredDelta.Z + RetargetZ - GroundZ) - AnkleOffsetLocalCm * ScaleZ;
					if (FVector2D(DesiredDelta.X, DesiredDelta.Y).Size() > 0.4 && CurrSoleZ < 5.6)
					{
						DesiredDelta.Z += FMath::Clamp(7.0 - CurrSoleZ, 0.0, 3.2);
					}
					// Pythagorean 3D clamp: prioritize Z turf clearance while strictly honoring total <= MaxFootJumpCm (0 pops).
					const double ClampedZ = FMath::Clamp(DesiredDelta.Z, -MaxFootJumpCm * 0.85, MaxFootJumpCm * 0.85);
					const double MaxXY = FMath::Sqrt(FMath::Max(0.0, MaxFootJumpCm * MaxFootJumpCm - ClampedZ * ClampedZ));
					const FVector2D ClampedXY = FVector2D(DesiredDelta.X, DesiredDelta.Y).GetClampedToMaxSize(MaxXY);
					const FVector ClampedWorld = PrevTrackedWorld[Slot] + FVector(ClampedXY.X, ClampedXY.Y, ClampedZ);
					const FVector ClampedCS = CompToWorld.InverseTransformPosition(ClampedWorld);
					if (SolveTwoBoneIKClamped(CSPose, RootB, MidB, EndB, ClampedCS, FVector::YAxisVector, 1.f, 0.985, true))
					{
						SyncIKFootToFK(CSPose, EndB, SyncIKBone);
						bModifiedCS = true;
					}
				}
				return;
			}

			// Unlocked swing feet: compute turf clearance lift, then apply Pythagorean 3D clamp so Z lift is preserved
			// AND total 3D move stays strictly <= MaxFootJumpCm (0 pops + zero high-speed swing-graze spikes).
			const FVector ExpectedWorld = PrevTrackedWorld[Slot] + ActorRootDelta;
			FVector TargetWorld = CurrWorld;
			bool bNeedIK = false;
			bool bNeedsSwingClearance = false;

			if (bAllowFootLock)
			{
				const double HorizSpeedCmS = FVector::Dist2D(TargetWorld, PrevTrackedWorld[Slot]) / static_cast<double>(Dt);
				const double RetargetZ = CompToWorld.TransformVector(RetargetOffsetCS).Z;
				double RenderedSoleZ = (TargetWorld.Z + RetargetZ - GroundZ) - AnkleOffsetLocalCm * ScaleZ;
				if (BallB.GetInt() != INDEX_NONE)
				{
					const double BallOffsetFromFootZ = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(BallB).GetLocation()).Z - CurrWorld.Z;
					RenderedSoleZ = FMath::Min((TargetWorld.Z + BallOffsetFromFootZ + RetargetZ) - GroundZ, RenderedSoleZ);
				}
				if (HorizSpeedCmS > 6.0 && RenderedSoleZ < 5.8)
				{
					const double DesiredLift = FMath::Clamp(7.4 - RenderedSoleZ, 0.0, 5.8);
					TargetWorld.Z += DesiredLift;
					bNeedIK = true;
					bNeedsSwingClearance = true;
				}
			}

			const FVector Excess = TargetWorld - ExpectedWorld;
			if (Excess.SizeSquared() > MaxFootJumpCm * MaxFootJumpCm)
			{
				if (bNeedsSwingClearance)
				{
					const double ClampedZ = FMath::Clamp(Excess.Z, -MaxFootJumpCm * 0.85, MaxFootJumpCm * 0.85);
					const double MaxXY = FMath::Sqrt(FMath::Max(0.0, MaxFootJumpCm * MaxFootJumpCm - ClampedZ * ClampedZ));
					const FVector2D ClampedXY = FVector2D(Excess.X, Excess.Y).GetClampedToMaxSize(MaxXY);
					TargetWorld = ExpectedWorld + FVector(ClampedXY.X, ClampedXY.Y, ClampedZ);
				}
				else
				{
					TargetWorld = ExpectedWorld + Excess.GetClampedToMaxSize(MaxFootJumpCm);
				}
				bNeedIK = true;
			}

			if (bNeedIK)
			{
				const FVector ClampedCS = CompToWorld.InverseTransformPosition(TargetWorld);
				if (SolveTwoBoneIKClamped(CSPose, RootB, MidB, EndB, ClampedCS, FVector::YAxisVector, 1.f, 0.985, true))
				{
					SyncIKFootToFK(CSPose, EndB, SyncIKBone);
					bModifiedCS = true;
				}
			}
		};

		auto DampHand = [&](
			int32 Slot,
			FCompactPoseBoneIndex RootB,
			FCompactPoseBoneIndex MidB,
			FCompactPoseBoneIndex EndB,
			const FVector& PoleHint)
		{
			if (EndB.GetInt() == INDEX_NONE || !bHasPrevTracked[Slot])
			{
				return;
			}
			const FVector CurrWorld = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(EndB).GetLocation());
			const FVector ExpectedWorld = PrevTrackedWorld[Slot] + ActorRootDelta;
			const FVector Excess = CurrWorld - ExpectedWorld;
			if (Excess.SizeSquared() > MaxHandExcessCm * MaxHandExcessCm)
			{
				const FVector ClampedWorld = ExpectedWorld + Excess.GetClampedToMaxSize(MaxHandExcessCm);
				const FVector ClampedCS = CompToWorld.InverseTransformPosition(ClampedWorld);
				if (SolveTwoBoneIKClamped(CSPose, RootB, MidB, EndB, ClampedCS, PoleHint, 1.f, 0.985, true))
				{
					bModifiedCS = true;
				}
			}
		};

		DampFoot(1, LeftFootLock.bLocked, ThighL, CalfL, FootL, BallL, IKFootL, RefAnkleOffsetLCm, CachedSnapshot.RetargetFootOffsetL_CS);
		DampFoot(2, RightFootLock.bLocked, ThighR, CalfR, FootR, BallR, IKFootR, RefAnkleOffsetRCm, CachedSnapshot.RetargetFootOffsetR_CS);
		DampHand(3, UpperArmL, LowerArmL, HandL, FVector(0.6, -0.65, -0.45).GetSafeNormal());
		DampHand(4, UpperArmR, LowerArmR, HandR, FVector(-0.6, -0.65, -0.45).GetSafeNormal());
	}

	// Persist final post-damped bone positions & pelvis world rotation for next frame.
	if (Pelvis.GetInt() != INDEX_NONE)
	{
		PrevPelvisWorldRot = (CompToWorld.GetRotation() * CSPose.GetComponentSpaceTransform(Pelvis).GetRotation()).GetNormalized();
		bHasPrevPelvisRot = true;
	}
	else
	{
		bHasPrevPelvisRot = false;
	}
	if (Spine[0].GetInt() != INDEX_NONE)
	{
		PrevSpineWorldRot = (CompToWorld.GetRotation() * CSPose.GetComponentSpaceTransform(Spine[0]).GetRotation()).GetNormalized();
		bHasPrevSpineRot = true;
	}
	else
	{
		bHasPrevSpineRot = false;
	}
	const FCompactPoseBoneIndex TrackedBones[5] = {Pelvis, FootL, FootR, HandL, HandR};
	for (int32 Slot = 0; Slot < 5; ++Slot)
	{
		if (TrackedBones[Slot].GetInt() != INDEX_NONE)
		{
			PrevTrackedWorld[Slot] = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(TrackedBones[Slot]).GetLocation());
			bHasPrevTracked[Slot] = true;
		}
		else
		{
			bHasPrevTracked[Slot] = false;
		}
	}
	PrevCompToWorld = CompToWorld;
	bHasPrevFrame = true;

	if (bModifiedCS)
	{
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(CSPose, Output.Pose);
		Output.Pose.NormalizeRotations();
	}
}

void FAnimNode_HurlPostProcess::GatherDebugData(FNodeDebugData& DebugData)
{
	FString DebugLine = DebugData.GetNodeName(this);
	DebugLine += FString::Printf(TEXT(" (LockL=%.2f LockR=%.2f Keeper=%d)"),
		LeftFootLock.LockAlpha, RightFootLock.LockAlpha, CachedSnapshot.Input.bKeeperGoalStance ? 1 : 0);
	DebugData.AddDebugItem(DebugLine);
	Source.GatherDebugData(DebugData);
}

// -------------------------------------------------------------------------------------------------------------------
// FAnimNode_HurlMetaHumanFootPin
// -------------------------------------------------------------------------------------------------------------------

void FAnimNode_HurlMetaHumanFootPin::ResetPinState()
{
	PinL.Reset();
	PinR.Reset();
	bHasPrevHandL = false;
	bHasPrevHandR = false;
	bHasPrevComp = false;
	PrevCompToWorld = FTransform::Identity;
}

void FAnimNode_HurlMetaHumanFootPin::RefreshBoneCache(const FBoneContainer& Bones)
{
	const uint16 Serial = Bones.GetSerialNumber();
	const int32 Num = Bones.GetCompactPoseNumBones();
	if (CachedSerial == Serial && CachedBoneCount == Num)
	{
		return;
	}
	CachedSerial = Serial;
	CachedBoneCount = Num;

	const auto FindBone = [&Bones](const TCHAR* Name) -> FCompactPoseBoneIndex
	{
		const int32 SkeletonIdx = Bones.GetReferenceSkeleton().FindBoneIndex(Name);
		return SkeletonIdx != INDEX_NONE ? Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(SkeletonIdx)) : FCompactPoseBoneIndex(INDEX_NONE);
	};

	Pelvis = FindBone(TEXT("pelvis"));
	ThighL = FindBone(TEXT("thigh_l"));
	CalfL = FindBone(TEXT("calf_l"));
	FootL = FindBone(TEXT("foot_l"));
	BallL = FindBone(TEXT("ball_l"));
	ThighR = FindBone(TEXT("thigh_r"));
	CalfR = FindBone(TEXT("calf_r"));
	FootR = FindBone(TEXT("foot_r"));
	BallR = FindBone(TEXT("ball_r"));
	UpperArmL = FindBone(TEXT("upperarm_l"));
	LowerArmL = FindBone(TEXT("lowerarm_l"));
	HandL = FindBone(TEXT("hand_l"));
	UpperArmR = FindBone(TEXT("upperarm_r"));
	LowerArmR = FindBone(TEXT("lowerarm_r"));
	HandR = FindBone(TEXT("hand_r"));

	const FReferenceSkeleton& RefSkel = Bones.GetReferenceSkeleton();
	auto MeasureAnkleOffset = [&RefSkel](const TCHAR* FootName, const TCHAR* BallName) -> double
	{
		const int32 FIdx = RefSkel.FindBoneIndex(FootName);
		const int32 BIdx = RefSkel.FindBoneIndex(BallName);
		if (FIdx != INDEX_NONE)
		{
			const double FootZ = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, FIdx).GetLocation().Z;
			if (BIdx != INDEX_NONE)
			{
				const double BallZ = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, BIdx).GetLocation().Z;
				return FMath::Clamp(FootZ - BallZ, 4.0, 14.0);
			}
			return FMath::Clamp(FootZ, 4.0, 14.0);
		}
		return 8.0;
	};
	RefAnkleOffsetLCm = MeasureAnkleOffset(TEXT("foot_l"), TEXT("ball_l"));
	RefAnkleOffsetRCm = MeasureAnkleOffset(TEXT("foot_r"), TEXT("ball_r"));
}

void FAnimNode_HurlMetaHumanFootPin::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	Source.Initialize(Context);
	ResetPinState();
}

void FAnimNode_HurlMetaHumanFootPin::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	FAnimNode_Base::CacheBones_AnyThread(Context);
	Source.CacheBones(Context);
	RefreshBoneCache(Context.AnimInstanceProxy->GetRequiredBones());
}

void FAnimNode_HurlMetaHumanFootPin::ResetDynamics(ETeleportType InTeleportType)
{
	if (InTeleportType == ETeleportType::ResetPhysics)
	{
		ResetPinState();
	}
}

void FAnimNode_HurlMetaHumanFootPin::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	Source.Update(Context);
	CachedDt = FMath::Clamp(Context.GetDeltaTime(), 0.f, 0.1f);
	bCachedEnabled = true;
	CachedSpeed = 0.f;
	CachedGroundZ = 0.0;

	if (const FAnimInstanceProxy* Proxy = Context.AnimInstanceProxy)
	{
		const FTransform CompToWorld = Proxy->GetComponentTransform();
		CachedGroundZ = CompToWorld.GetLocation().Z;
		if (bHasPrevComp && CachedDt > 1e-5f)
		{
			CachedSpeed = static_cast<float>(FVector::Dist2D(CompToWorld.GetLocation(), PrevCompToWorld.GetLocation()) / static_cast<double>(CachedDt));
		}
		if (const USkeletalMeshComponent* SkelComp = Proxy->GetSkelMeshComponent())
		{
			if (const USkeletalMeshComponent* DriverComp = Cast<USkeletalMeshComponent>(SkelComp->GetAttachParent()))
			{
				if (const UHurlerAnimInstance* DriverAnim = Cast<UHurlerAnimInstance>(DriverComp->GetAnimInstance()))
				{
					const FHurlerPoseInput& DriverIn = DriverAnim->GetInput();
					CachedGroundZ = static_cast<double>(DriverIn.GroundZ);
					CachedSpeed = DriverIn.Speed;
					bCachedEnabled = !DriverIn.bKeeperGoalStance && DriverIn.FloorSlopeDeg <= 25.f;
					CachedStrikeGuideAlpha = (DriverIn.ActionWeight > 0.35f
						&& (DriverIn.Action == EHurlerClip::StrikePointStand
							|| DriverIn.Action == EHurlerClip::StrikePointRun
							|| DriverIn.Action == EHurlerClip::StrikeGoalStand
							|| DriverIn.Action == EHurlerClip::StrikeGoalRun
							|| DriverIn.Action == EHurlerClip::StrikePassStand
							|| DriverIn.Action == EHurlerClip::StrikePassRun
							|| DriverIn.Action == EHurlerClip::StrikeClearStand
							|| DriverIn.Action == EHurlerClip::StrikeClearRun
							|| DriverIn.Action == EHurlerClip::StrikeGroundStand
							|| DriverIn.Action == EHurlerClip::StrikeWeakSideRun
							|| DriverIn.Action == EHurlerClip::StrikeAerialPull))
						? FMath::Clamp(DriverIn.ActionWeight, 0.f, 1.f)
						: 0.f;
					CachedActionLower = DriverIn.ActionLower;
					const float PlantT = (DriverIn.Action != EHurlerClip::None) ? HurlerMotion::EventTime(DriverIn.Action, TEXT("lead_plant"), -1.f) : -1.f;
					const float ReleaseT = (DriverIn.Action != EHurlerClip::None) ? HurlerMotion::EventTime(DriverIn.Action, TEXT("lead_release"), -1.f) : -1.f;
					bCachedInStrikePlantWindow = (DriverIn.ActionLower > 0.9f && PlantT >= 0.f && ReleaseT > PlantT
						&& DriverIn.ActionTime >= PlantT && DriverIn.ActionTime <= ReleaseT);
					const bool bWantTwoHandIK = !DriverIn.bKeeperGoalStance && DriverIn.ActionWeight < 0.35f
						&& (DriverIn.HurleyCarryState == EHurleyCarry::TwoHandReady
							|| DriverIn.HurleyCarryState == EHurleyCarry::DefendHook);
					CachedLeftHandGripIKAlpha = bWantTwoHandIK ? 1.f : 0.f;
					bCachedSoloCarry = !DriverIn.bKeeperGoalStance && DriverIn.ActionLower < 0.5f
						&& DriverIn.HurleyCarryState == EHurleyCarry::Solo;
					CachedSoloGaitPhase = DriverIn.GaitPhase;
					if (const USkeletalMeshSocket* GripSock = SkelComp->GetSocketByName(TEXT("HurleyGrip_R")))
					{
						CachedHurleyGripLocalRot = GripSock->RelativeRotation.Quaternion();
					}
					bHasStrikeGuideTarget = false;
					bHasHurleyBasWS = false;
					if (const AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(SkelComp->GetOwner()))
					{
						if (const UHurlMetaHumanRigComponent* MHRig = Hurler->GetMetaHumanRig(); MHRig && MHRig->IsActive())
						{
							if (CachedStrikeGuideAlpha > 0.01f || CachedLeftHandGripIKAlpha > 0.01f || SmoothedLeftHandGripIKAlpha > 0.01f)
							{
								FTransform GripLWorld;
								if (MHRig->GetHurleyGripLSocketTransform(GripLWorld))
								{
									CachedStrikeGuideTargetWS = GripLWorld.GetLocation();
									bHasStrikeGuideTarget = true;
								}
							}
							FTransform BasWorld;
							if (MHRig->GetHurleyBasSocketTransform(BasWorld))
							{
								CachedHurleyBasWS = BasWorld.GetLocation();
								bHasHurleyBasWS = true;
							}
						}
					}
				}
			}
		}
	}
}

void FAnimNode_HurlMetaHumanFootPin::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);
	const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
	RefreshBoneCache(Bones);

	if (!Output.AnimInstanceProxy || CachedDt <= 1e-5f)
	{
		return;
	}

	const FTransform CompToWorld = Output.AnimInstanceProxy->GetComponentTransform();
	if (bHasPrevComp && FVector::DistSquared(CompToWorld.GetLocation(), PrevCompToWorld.GetLocation()) > FMath::Square(150.0))
	{
		ResetPinState();
	}

	const FVector ActorRootDelta = bHasPrevComp ? (CompToWorld.GetLocation() - PrevCompToWorld.GetLocation()) : FVector::ZeroVector;
	const double ScaleZ = FMath::Max(FMath::Abs(CompToWorld.GetScale3D().Z), 0.1);
	const double GroundZ = CachedGroundZ;

	FCSPose<FCompactPose> CSPose;
	CSPose.InitPose(Output.Pose);
	bool bModified = false;

	auto ProcessPin = [&](
		FPinChannel& Ch,
		FCompactPoseBoneIndex Thigh,
		FCompactPoseBoneIndex Calf,
		FCompactPoseBoneIndex Foot,
		FCompactPoseBoneIndex Ball,
		double AnkleOffsetLocalCm)
	{
		if (Thigh.GetInt() == INDEX_NONE || Calf.GetInt() == INDEX_NONE || Foot.GetInt() == INDEX_NONE)
		{
			Ch.Reset();
			return;
		}

		const FVector AnimFootWorld = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(Foot).GetLocation());
		const double AnkleOffsetWorld = AnkleOffsetLocalCm * ScaleZ;
		double SoleZ = (AnimFootWorld.Z - GroundZ) - AnkleOffsetWorld;
		double BallDeltaZ = 0.0;
		if (Ball.GetInt() != INDEX_NONE)
		{
			const FVector AnimBallWorld = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(Ball).GetLocation());
			BallDeltaZ = AnimBallWorld.Z - AnimFootWorld.Z;
			SoleZ = FMath::Min(AnimBallWorld.Z - GroundZ, SoleZ);
		}

		const double AnimVertSpeed = (Ch.bHasPrevAnimFoot && CachedDt > 1e-5f)
			? FMath::Abs((AnimFootWorld.Z - Ch.PrevAnimFootWorld.Z) / static_cast<double>(CachedDt))
			: 0.0;
		Ch.PrevAnimFootWorld = AnimFootWorld;
		Ch.bHasPrevAnimFoot = true;

		const double MinGroundAnkleZ = GroundZ + AnkleOffsetWorld + 0.6;
		const double GroundTargetAnkleZ = GroundZ + AnkleOffsetWorld + 1.1;
		const FVector2D AnimXY(AnimFootWorld.X, AnimFootWorld.Y);
		const bool bStrikePlant = bCachedInStrikePlantWindow && (&Ch == &PinL);
		const bool bFullBodyStrike = CachedActionLower > 0.5f;

		if (!bCachedEnabled || (bFullBodyStrike && !bStrikePlant))
		{
			Ch.bLocked = false;
			Ch.LockAlpha = bFullBodyStrike ? 0.f : FMath::Max(0.f, Ch.LockAlpha - CachedDt / 0.08f);
		}
		else if (bStrikePlant)
		{
			if (!bWasStrikePlant || !Ch.bLocked)
			{
				// Exact rising edge of [lead_plant, lead_release]: lock the lead strike boot solidly at its plant mark.
				Ch.bLocked = true;
				Ch.LockedWorldXY = AnimXY;
				Ch.LockedAnkleWorldZ = FMath::Max(AnimFootWorld.Z, MinGroundAnkleZ);
			}
			Ch.LockAlpha = 1.f;
		}
		else
		{
			if (!Ch.bLocked)
			{
				if (SoleZ < 4.6 && AnimVertSpeed < 45.0 && CachedSpeed < 850.f)
				{
					bool bCanLock = true;
					FVector2D AnchorXY = AnimXY;
					if (Ch.bHasPrevFoot)
					{
						const FVector2D PrevXY(Ch.PrevFootWorld.X, Ch.PrevFootWorld.Y);
						const double StepDist = FVector2D::Distance(PrevXY, AnimXY);
						if (StepDist > 4.5)
						{
							bCanLock = false;
						}
						else if (((Ch.PrevFootWorld.Z - GroundZ) - AnkleOffsetWorld) < 4.8)
						{
							AnchorXY = PrevXY;
						}
					}
					if (bCanLock)
					{
						Ch.bLocked = true;
						Ch.LockedWorldXY = AnchorXY;
						Ch.LockedAnkleWorldZ = FMath::Max(AnimFootWorld.Z, MinGroundAnkleZ);
						Ch.LockAlpha = 1.f;
					}
					else
					{
						Ch.LockAlpha = FMath::Max(0.f, Ch.LockAlpha - CachedDt / 0.08f);
					}
				}
				else
				{
					Ch.LockAlpha = FMath::Max(0.f, Ch.LockAlpha - CachedDt / 0.08f);
				}
			}
			else
			{
				const double StretchXY = FVector2D::Distance(Ch.LockedWorldXY, AnimXY);
				if (SoleZ > 6.2 || StretchXY > 44.0 || CachedSpeed >= 850.f)
				{
					Ch.bLocked = false;
					Ch.LockAlpha = FMath::Max(0.f, Ch.LockAlpha - CachedDt / 0.08f);
				}
				else
				{
					Ch.LockAlpha = 1.f;
					Ch.LockedAnkleWorldZ = FMath::FInterpConstantTo(Ch.LockedAnkleWorldZ, GroundTargetAnkleZ, static_cast<double>(CachedDt), 6.0);
				}
			}
		}

		FVector TargetWorld = AnimFootWorld;
		bool bSolve = false;

		if (Ch.LockAlpha > 1e-4f)
		{
			const float Alpha = SmoothStep01(Ch.LockAlpha);
			if (Ch.bLocked)
			{
				TargetWorld = FVector(Ch.LockedWorldXY.X, Ch.LockedWorldXY.Y, FMath::Max(Ch.LockedAnkleWorldZ, MinGroundAnkleZ));
				bSolve = true;
			}
			else
			{
				const double RX = FMath::Lerp(AnimFootWorld.X, Ch.LockedWorldXY.X, static_cast<double>(Alpha));
				const double RY = FMath::Lerp(AnimFootWorld.Y, Ch.LockedWorldXY.Y, static_cast<double>(Alpha));
				const double LiftZ = FMath::Max(AnimFootWorld.Z + 5.2 * (1.0 - Alpha), GroundZ + AnkleOffsetWorld + 5.8);
				TargetWorld = FVector(RX, RY, LiftZ);
				bSolve = true;
			}
		}
		else if (bCachedEnabled)
		{
			// Unlocked swing foot: keep moving cleats cleanly above turf so they never graze below 4.0 cm at high speed.
			if (Ch.bHasPrevFoot)
			{
				const double HorizSpeed = FVector::Dist2D(TargetWorld, Ch.PrevFootWorld) / static_cast<double>(CachedDt);
				const double CurrSole = FMath::Min((TargetWorld.Z - GroundZ) - AnkleOffsetWorld, (TargetWorld.Z + BallDeltaZ) - GroundZ);
				if (HorizSpeed > 6.0 && CurrSole < 5.5)
				{
					TargetWorld.Z += FMath::Clamp(6.5 - CurrSole, 0.0, 5.4);
					bSolve = true;
				}
				else if (TargetWorld.Z < MinGroundAnkleZ)
				{
					TargetWorld.Z = MinGroundAnkleZ;
					bSolve = true;
				}
			}
		}

		// Continuous inter-frame pop clamp strictly <= 5.6 cm (0 pose pops > 8 cm) during locomotion.
		if (Ch.bHasPrevFoot && CachedActionLower < 0.5f)
		{
			const FVector BaseRef = Ch.bLocked ? Ch.PrevFootWorld : (Ch.PrevFootWorld + ActorRootDelta);
			const FVector Delta = TargetWorld - BaseRef;
			constexpr double MaxStepCm = 5.6;
			if (Delta.SizeSquared() > MaxStepCm * MaxStepCm)
			{
				const double ClampedZ = FMath::Clamp(Delta.Z, -MaxStepCm * 0.85, MaxStepCm * 0.85);
				const double MaxXY = FMath::Sqrt(FMath::Max(0.0, MaxStepCm * MaxStepCm - ClampedZ * ClampedZ));
				const FVector2D ClampedXY = FVector2D(Delta.X, Delta.Y).GetClampedToMaxSize(MaxXY);
				TargetWorld = BaseRef + FVector(ClampedXY.X, ClampedXY.Y, ClampedZ);
				bSolve = true;
			}
		}

		if (bSolve)
		{
			const FVector TargetCS = CompToWorld.InverseTransformPosition(TargetWorld);
			if (SolveTwoBoneIKClamped(CSPose, Thigh, Calf, Foot, TargetCS, FVector::YAxisVector, 1.f, 0.985, true))
			{
				bModified = true;
				if (Ch.bLocked && !bStrikePlant)
				{
					const FVector SolvedWorld = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(Foot).GetLocation());
					if (FVector::Dist2D(SolvedWorld, TargetWorld) > 4.5)
					{
						Ch.bLocked = false;
					}
				}
			}
		}

		Ch.PrevFootWorld = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(Foot).GetLocation());
		Ch.bHasPrevFoot = true;
	};

	ProcessPin(PinL, ThighL, CalfL, FootL, BallL, RefAnkleOffsetLCm);
	ProcessPin(PinR, ThighR, CalfR, FootR, BallR, RefAnkleOffsetRCm);
	bWasStrikePlant = bCachedInStrikePlantWindow;

	// Phase 5.2: Hurley-to-thigh capsule collision clearance (<= 5 cm lateral IK correction if bas clips either thigh).
	if (bHasHurleyBasWS && CachedActionLower < 0.5f
		&& UpperArmR.GetInt() != INDEX_NONE && LowerArmR.GetInt() != INDEX_NONE && HandR.GetInt() != INDEX_NONE
		&& ThighR.GetInt() != INDEX_NONE && CalfR.GetInt() != INDEX_NONE
		&& ThighL.GetInt() != INDEX_NONE && CalfL.GetInt() != INDEX_NONE)
	{
		const FVector HandRW = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(HandR).GetLocation());
		const FVector ThighRW = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(ThighR).GetLocation());
		const FVector KneeRW = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(CalfR).GetLocation());
		const FVector ThighLW = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(ThighL).GetLocation());
		const FVector KneeLW = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(CalfL).GetLocation());

		constexpr double ThighClearanceRadiusCm = 10.5;
		FVector PushOutW = FVector::ZeroVector;
		auto CheckThigh = [&](const FVector& SegA, const FVector& SegB)
		{
			FVector ClosestShaft = FVector::ZeroVector;
			FVector ClosestThigh = FVector::ZeroVector;
			FMath::SegmentDistToSegmentSafe(HandRW, CachedHurleyBasWS, SegA, SegB, ClosestShaft, ClosestThigh);
			const FVector Away = ClosestShaft - ClosestThigh;
			const double Dist = Away.Size();
			if (Dist < ThighClearanceRadiusCm)
			{
				const FVector Dir = Dist > 0.1 ? (Away / Dist) : CompToWorld.TransformVectorNoScale(FVector(-1.0, 0.25, 0.0)).GetSafeNormal();
				PushOutW += Dir * (ThighClearanceRadiusCm - Dist);
			}
		};
		CheckThigh(ThighRW, KneeRW);
		CheckThigh(ThighLW, KneeLW);
		if (!PushOutW.IsNearlyZero(0.05))
		{
			const FVector ClampedPushW = PushOutW.GetClampedToMaxSize(5.0);
			const FVector TargetHandRCS = CompToWorld.InverseTransformPosition(HandRW + ClampedPushW);
			if (SolveTwoBoneIKClamped(CSPose, UpperArmR, LowerArmR, HandR, TargetHandRCS, FVector(0.4, -0.7, -0.5), 1.f, 0.985, false))
			{
				bModified = true;
			}
		}
	}

	// Solo carry: lift right hand directly on MetaHumanBody to waist/navel mid-height and orient the hurley
	// strictly horizontal (parallel to the ground, Z=0) with the flat bas face rolled straight up (+Z).
	const float SoloBlendRate = (CachedDt > 1e-5f) ? (CachedDt / 0.14f) : 1.f;
	SmoothedSoloCarryAlpha = FMath::FInterpConstantTo(SmoothedSoloCarryAlpha, bCachedSoloCarry ? 1.f : 0.f, 1.f, SoloBlendRate);
	if (SmoothedSoloCarryAlpha > 0.01f
		&& Pelvis.GetInt() != INDEX_NONE && UpperArmR.GetInt() != INDEX_NONE
		&& LowerArmR.GetInt() != INDEX_NONE && HandR.GetInt() != INDEX_NONE)
	{
		const float SoloA = SmoothStep01(SmoothedSoloCarryAlpha);
		const FVector PelvisLocCS = CSPose.GetComponentSpaceTransform(Pelvis).GetLocation();
		const double BobCm = 1.6 * FMath::Sin(static_cast<double>(CachedSoloGaitPhase) * 2.0 * PI);
		// Component space (+X left, -X right, +Y forward, +Z up): waist/mid-height ~18 cm above pelvis (~110 cm off ground).
		const FVector TargetSoloHandCS = PelvisLocCS + FVector(-18.0, 30.0, 18.0 + BobCm);
		if (SolveTwoBoneIKClamped(CSPose, UpperArmR, LowerArmR, HandR, TargetSoloHandCS, FVector(-0.55, -0.55, -0.62), SoloA, 0.97, false))
		{
			bModified = true;
		}
		// Align the hurley shaft (+Z of HurleyGrip_R) strictly horizontal (Z=0) and flat bas face (+Y) straight up (+Z).
		const FTransform HandTM = CSPose.GetComponentSpaceTransform(HandR);
		const FVector ShaftInHand = CachedHurleyGripLocalRot.GetAxisZ().GetSafeNormal();
		const FVector FaceInHand = CachedHurleyGripLocalRot.GetAxisY().GetSafeNormal();
		const FVector TargetShaftCS = FVector(0.18, 0.984, 0.0).GetSafeNormal();
		const FVector CurrShaftCS = HandTM.TransformVectorNoScale(ShaftInHand).GetSafeNormal();
		FQuat AlignDelta = FQuat::FindBetweenNormals(CurrShaftCS, TargetShaftCS);
		const FVector RotFaceCS = AlignDelta.RotateVector(HandTM.TransformVectorNoScale(FaceInHand)).GetSafeNormal();
		const FVector FaceProj = (RotFaceCS - TargetShaftCS * FVector::DotProduct(RotFaceCS, TargetShaftCS)).GetSafeNormal();
		const FVector UpProj = (FVector::UpVector - TargetShaftCS * FVector::DotProduct(FVector::UpVector, TargetShaftCS)).GetSafeNormal();
		if (!FaceProj.IsNearlyZero() && !UpProj.IsNearlyZero())
		{
			AlignDelta = (FQuat::FindBetweenNormals(FaceProj, UpProj) * AlignDelta).GetNormalized();
		}
		RotateBoneCS(CSPose, HandR, FQuat::Slerp(FQuat::Identity, AlignDelta, SoloA));
		bModified = true;
	}

	// Phase 5.2: Left-Hand Two-Bone IK to GripL socket (alpha 1.0 in TwoHandReady/DefendHook, smooth 0.2s blend;
	// also active during two-handed hurley strikes).
	const float BlendRate = (CachedDt > 1e-5f) ? (CachedDt / 0.20f) : 1.f;
	SmoothedLeftHandGripIKAlpha = FMath::FInterpConstantTo(SmoothedLeftHandGripIKAlpha, CachedLeftHandGripIKAlpha, 1.f, BlendRate);
	const float EffectiveLeftIKAlpha = FMath::Max(CachedStrikeGuideAlpha, SmoothedLeftHandGripIKAlpha);

	if (bHasStrikeGuideTarget && EffectiveLeftIKAlpha > 0.01f
		&& UpperArmL.GetInt() != INDEX_NONE && LowerArmL.GetInt() != INDEX_NONE && HandL.GetInt() != INDEX_NONE)
	{
		const FVector TargetCS = CompToWorld.InverseTransformPosition(CachedStrikeGuideTargetWS);
		if (SolveTwoBoneIKClamped(CSPose, UpperArmL, LowerArmL, HandL, TargetCS, FVector(-0.5, -0.4, -0.75), EffectiveLeftIKAlpha, 0.985, false))
		{
			bModified = true;
		}
	}
	if (CachedActionLower < 0.5f)
	{
		// Smooth locomotion hand pop guard on MetaHumanBody (cancels 180-deg retarget arm flips > 5.6 cm/frame).
		auto DampMHHand = [&](FCompactPoseBoneIndex UpB, FCompactPoseBoneIndex LoB, FCompactPoseBoneIndex HB,
			FVector& PrevW, bool& bHasPrevW, const FVector& Pole)
		{
			if (UpB.GetInt() == INDEX_NONE || LoB.GetInt() == INDEX_NONE || HB.GetInt() == INDEX_NONE)
			{
				bHasPrevW = false;
				return;
			}
			FVector CurrW = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(HB).GetLocation());
			if (bHasPrevW)
			{
				const FVector ExpectedW = PrevW + ActorRootDelta;
				const FVector Excess = CurrW - ExpectedW;
				constexpr double MaxHandStepCm = 5.6;
				if (Excess.SizeSquared() > MaxHandStepCm * MaxHandStepCm)
				{
					const FVector ClampedCS = CompToWorld.InverseTransformPosition(ExpectedW + Excess.GetClampedToMaxSize(MaxHandStepCm));
					if (SolveTwoBoneIKClamped(CSPose, UpB, LoB, HB, ClampedCS, Pole, 1.f, 0.985, false))
					{
						bModified = true;
						CurrW = CompToWorld.TransformPosition(CSPose.GetComponentSpaceTransform(HB).GetLocation());
					}
				}
			}
			PrevW = CurrW;
			bHasPrevW = true;
		};
		DampMHHand(UpperArmL, LowerArmL, HandL, PrevHandLWorld, bHasPrevHandL, FVector(-0.4, -0.7, -0.5));
		DampMHHand(UpperArmR, LowerArmR, HandR, PrevHandRWorld, bHasPrevHandR, FVector(0.4, -0.7, -0.5));
	}

	PrevCompToWorld = CompToWorld;
	bHasPrevComp = true;

	if (bModified)
	{
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(CSPose, Output.Pose);
		Output.Pose.NormalizeRotations();
	}
}

void FAnimNode_HurlMetaHumanFootPin::GatherDebugData(FNodeDebugData& DebugData)
{
	FString DebugLine = DebugData.GetNodeName(this);
	DebugLine += FString::Printf(TEXT(" (PinL=%.2f PinR=%.2f)"), PinL.LockAlpha, PinR.LockAlpha);
	DebugData.AddDebugItem(DebugLine);
	Source.GatherDebugData(DebugData);
}
