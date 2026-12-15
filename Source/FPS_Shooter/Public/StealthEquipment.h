#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "StealthInteractable.h"
#include "StealthEquipment.generated.h"

class UAudioComponent;
class USoundRayInteractionComponent;

// Panel position and motor position are deliberately separate. A player can
// operate the panel from cover while a patrol investigates the motor.
UCLASS()
class FPS_SHOOTER_API AStealthEquipment : public AActor, public IStealthInteractable
{
	GENERATED_BODY()
public:
	AStealthEquipment();
	virtual void Interact_Implementation(AStealthCharacter* InteractingCharacter) override;
	virtual FText GetInteractionPrompt_Implementation() const override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Equipment")
	TObjectPtr<UStaticMeshComponent> Panel;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Equipment")
	TObjectPtr<USoundRayInteractionComponent> Startup;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Equipment")
	TObjectPtr<UAudioComponent> Motor;

	UPROPERTY(EditAnywhere, Category="Equipment")
	FText StartPrompt;

	UPROPERTY(EditAnywhere, Category="Equipment")
	FText StopPrompt;

	UPROPERTY(EditAnywhere, Category="Equipment|Masking", meta=(ClampMin="1", Units="cm"))
	float NoiseRadius = 900.f;

	UPROPERTY(EditAnywhere, Category="Equipment|Masking", meta=(ClampMin="0", ClampMax="1"))
	float NoiseStrength = 0.21f;

	UPROPERTY(EditAnywhere, Category="Equipment|Masking", meta=(ClampMin="0", ClampMax="1"))
	float OccludedFraction = 0.15f;

	bool IsRunning() const { return bRunning; }
	static float NoiseAt(const AActor& Listener);

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	UPROPERTY()
	TObjectPtr<UMaterialInterface> RunningLamp;
	bool bRunning = false;
	static TArray<TWeakObjectPtr<AStealthEquipment>> RunningSources;
};
