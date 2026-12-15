#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "StealthInteractable.h"
#include "StealthKeycard.generated.h"

UCLASS()
class FPS_SHOOTER_API AStealthKeycard : public AActor, public IStealthInteractable
{
	GENERATED_BODY()

public:
	AStealthKeycard();
	bool IsSpare() const;
	virtual void Interact_Implementation(AStealthCharacter* InteractingCharacter) override;
	virtual FText GetInteractionPrompt_Implementation() const override;
};

// Separate from the pickup so the empty holder stays on the desk.
UCLASS()
class FPS_SHOOTER_API AStealthKeycardStand : public AActor
{
	GENERATED_BODY()

public:
	AStealthKeycardStand();
};
