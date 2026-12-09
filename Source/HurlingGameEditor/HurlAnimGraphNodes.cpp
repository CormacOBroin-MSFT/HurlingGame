#include "HurlAnimGraphNodes.h"

FText UAnimGraphNode_HurlBallReach::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	(void)TitleType;
	return NSLOCTEXT("HurlingAnimNodes", "HurlBallReachTitle", "Hurl Ball Reach Warp");
}

FLinearColor UAnimGraphNode_HurlBallReach::GetNodeTitleColor() const
{
	return FLinearColor(0.18f, 0.62f, 0.36f);
}

FText UAnimGraphNode_HurlBallReach::GetTooltipText() const
{
	return NSLOCTEXT("HurlingAnimNodes", "HurlBallReachTooltip",
		"Applies bounded component-space Active-Touch ball reach warp via HurlingBallWarper::ApplyBallReachWarp.");
}

FString UAnimGraphNode_HurlBallReach::GetNodeCategory() const
{
	return TEXT("Hurling");
}

FText UAnimGraphNode_HurlPostProcess::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	(void)TitleType;
	return NSLOCTEXT("HurlingAnimNodes", "HurlPostProcessTitle", "Hurl Post Process");
}

FLinearColor UAnimGraphNode_HurlPostProcess::GetNodeTitleColor() const
{
	return FLinearColor(0.16f, 0.52f, 0.72f);
}

FText UAnimGraphNode_HurlPostProcess::GetTooltipText() const
{
	return NSLOCTEXT("HurlingAnimNodes", "HurlPostProcessTooltip",
		"Applies UE5 action/skill overlays, Phase 5 mesh-space additive EHurleyCarry, Phase 7 archetype signatures, lean/look, and pop damping.");
}

FString UAnimGraphNode_HurlPostProcess::GetNodeCategory() const
{
	return TEXT("Hurling");
}

FText UAnimGraphNode_HurlMetaHumanFootPin::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	(void)TitleType;
	return NSLOCTEXT("HurlingAnimNodes", "HurlMetaHumanFootPinTitle", "Hurl MetaHuman Foot Pin");
}

FLinearColor UAnimGraphNode_HurlMetaHumanFootPin::GetNodeTitleColor() const
{
	return FLinearColor(0.22f, 0.68f, 0.56f);
}

FText UAnimGraphNode_HurlMetaHumanFootPin::GetTooltipText() const
{
	return NSLOCTEXT("HurlingAnimNodes", "HurlMetaHumanFootPinTooltip",
		"Post-retarget analytical 2-bone foot-pinning, Left-Hand GripL IK, and hurley-thigh clearance directly on MetaHumanBody.");
}

FString UAnimGraphNode_HurlMetaHumanFootPin::GetNodeCategory() const
{
	return TEXT("Hurling");
}
