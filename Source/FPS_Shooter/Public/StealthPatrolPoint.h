#pragma once

#include "CoreMinimal.h"
#include "Engine/TargetPoint.h"
#include "StealthPatrolPoint.generated.h"

UENUM(BlueprintType)
enum class EPatrolStopBehavior : uint8
{
	Wait,
	LookAt,
	ScanSector,
	InspectEquipment
};

UCLASS()
class FPS_SHOOTER_API AStealthPatrolPoint : public ATargetPoint
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Patrol")
	FName RouteName = TEXT("Default");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Patrol")
	int32 Order = 0;

	/** Seconds on station after turning. Zero makes this a pass-through point. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Patrol", meta=(ClampMin="0.0", Units="s"))
	float WaitTime = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Patrol")
	EPatrolStopBehavior StopBehavior = EPatrolStopBehavior::Wait;

	/** Optional level actor. Otherwise the point's forward direction defines the gaze. */
	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category="Patrol", meta=(EditCondition="StopBehavior != EPatrolStopBehavior::Wait"))
	TObjectPtr<AActor> LookTarget;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Patrol", meta=(ClampMin="10", ClampMax="360", Units="deg/s", EditCondition="StopBehavior != EPatrolStopBehavior::Wait"))
	float TurnSpeed = 100.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Patrol", meta=(ClampMin="0", ClampMax="100", Units="deg", EditCondition="StopBehavior == EPatrolStopBehavior::ScanSector"))
	float SectorHalfAngle = 40.0f;

	float GetLookYaw(const FVector& Observer) const
	{
		if (IsValid(LookTarget))
		{
			const FVector Delta = LookTarget->GetActorLocation() - Observer;
			if (Delta.SizeSquared2D() > 1.0) { return Delta.Rotation().Yaw; }
		}
		return GetActorRotation().Yaw;
	}
};
