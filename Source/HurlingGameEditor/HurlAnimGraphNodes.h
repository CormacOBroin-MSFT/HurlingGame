#pragma once

#include "CoreMinimal.h"
#include "AnimGraphNode_Base.h"
#include "HurlAnimNodes.h"
#include "HurlAnimGraphNodes.generated.h"

UCLASS(MinimalAPI)
class UAnimGraphNode_HurlBallReach : public UAnimGraphNode_Base
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	FAnimNode_HurlBallReach Node;

	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FLinearColor GetNodeTitleColor() const override;
	virtual FText GetTooltipText() const override;
	virtual FString GetNodeCategory() const override;
};

UCLASS(MinimalAPI)
class UAnimGraphNode_HurlPostProcess : public UAnimGraphNode_Base
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	FAnimNode_HurlPostProcess Node;

	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FLinearColor GetNodeTitleColor() const override;
	virtual FText GetTooltipText() const override;
	virtual FString GetNodeCategory() const override;
};

UCLASS(MinimalAPI)
class UAnimGraphNode_HurlMetaHumanFootPin : public UAnimGraphNode_Base
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	FAnimNode_HurlMetaHumanFootPin Node;

	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FLinearColor GetNodeTitleColor() const override;
	virtual FText GetTooltipText() const override;
	virtual FString GetNodeCategory() const override;
};
