#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "NPCHearingComponent.h"
#include "StealthAIController.generated.h"

class AStealthPatrolPoint;
class ASoundHearingNPC;

enum class EGuardObservation : uint8 { Noise, Body, LostContact };

// Value snapshot only. A recipient cannot follow the original actor through this report.
struct FGuardReport
{
	FGuid Id;
	EGuardObservation Kind = EGuardObservation::Noise;
	ESoundEventType SoundType = ESoundEventType::Interaction;
	FVector Location = FVector::ZeroVector;
	double ObservedAt = 0;
	float Confidence = 0.f;
};

UENUM(BlueprintType)
enum class EStealthAIState : uint8
{
	Patrol,
	Investigate,
	Search,
	Chase,
	// Append to preserve values serialized by existing levels/blueprints.
	Suspicious
};

UCLASS()
class FPS_SHOOTER_API AStealthAIController : public AAIController
{
	GENERATED_BODY()

public:
	AStealthAIController();

	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION(BlueprintPure, Category="Stealth AI")
	EStealthAIState GetAIState() const { return AIState; }
	bool IsPlayerVisible() const { return bPlayerVisible; }
	bool HasVisualSuspicion() const { return bVisualSuspicion && !bStoppedForDeath; }

	UFUNCTION(BlueprintPure, Category="Stealth AI")
	float GetDetectionLevel() const { return DetectionLevel; }

	UFUNCTION(BlueprintPure, Category="Stealth AI")
	bool HasActivePursuit() const { return !bStoppedForDeath && (AIState == EStealthAIState::Chase || bSearchingForPlayer); }

	UFUNCTION(BlueprintPure, Category="Stealth AI")
	FText GetStateDisplayName() const;

	void ReactToDamage(AActor* DamageSource);
	void InvestigateLocation(const FVector& Location);
	bool CanTakeSecurityOrder() const;
	bool StartSecuritySearch(TConstArrayView<FVector> Points);
	bool IsSecuritySearch() const { return bSecuritySearch; }
	void StopForDeath();
	FVector GetInvestigationLocation() const { return SearchOrigin; }
	FVector GetLastKnownPlayerLocation() const { return LastKnownPlayerLocation; }
	FVector GetCurrentSearchPoint() const;
	int32 GetSearchPointCount() const { return SearchPoints.Num(); }
	int32 GetSearchPointsVisited() const { return SearchPointsVisited; }
	bool IsLookingAround() const { return bSearchLooking; }
	void ObserveHidingEntry(AActor* Spot);
	AActor* GetRememberedHidingSpot() const { return HidingTarget.Get(); }
	bool IsCheckingHidingSpot() const { return HidingCheckTime >= 0.f; }
	UPROPERTY(EditAnywhere, Category="Search", meta=(ClampMin="0.5"))
	float HidingInspectionDelay = 1.4f;
	const AStealthPatrolPoint* GetPatrolStop() const;
	bool IsInspectingEquipment() const;
	const FGuardReport& GetLastReceivedReport() const { return LastReceivedReport; }
	bool IsSupportingGuard() const { return bSupporting; }
	bool IsInvestigatingSound() const { return AIState == EStealthAIState::Investigate && bHasSoundFocus; }
	bool HasCheckedBody(const ASoundHearingNPC* Body) const;

	UPROPERTY(EditAnywhere, Category="Awareness", meta=(ClampMin="0", Units="cm"))
	float BodySightRadius = 1150.f;
	UPROPERTY(EditAnywhere, Category="Awareness", meta=(ClampMin="0", Units="cm"))
	float CommunicationRadius = 850.f;
	UPROPERTY(EditAnywhere, Category="Awareness", meta=(ClampMin="0.5"))
	float SupportDuration = 2.4f;

protected:
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Stealth AI")
	EStealthAIState AIState = EStealthAIState::Patrol;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Stealth AI", meta=(ClampMin="0.0", ClampMax="1.0"))
	float DetectionLevel = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0"))
	float SightRadius = 1850.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="1.0", ClampMax="179.0"))
	float SightAngleDegrees = 95.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0"))
	float DetectionRate = 1.3f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0"))
	float DetectionDecayRate = 0.25f;

	// Distance over which the close-range bonus falls back to the base rate.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0", Units="cm"))
	float CloseSightDistance = 450.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="1.0"))
	float CloseSightMultiplier = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0", ClampMax="1.0"))
	float FarSightMultiplier = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0", ClampMax="1.0"))
	float PeripheralSightMultiplier = 0.3f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0", ClampMax="1.0"))
	float SingleSampleMultiplier = 1.0f / 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0", ClampMax="1.0"))
	float CrouchedSightMultiplier = 0.55f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="1.0", Units="cm/s"))
	float FullVisibilitySpeed = 650.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="1.0"))
	float MovingSightMultiplier = 1.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.0"))
	float LoseSightDelay = 2.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Hearing", meta=(ClampMin="0.0"))
	float InvestigateSoundThreshold = 0.12f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Hearing", meta=(ClampMin="0.0"))
	float SuspiciousSoundThreshold = 0.035f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Sight", meta=(ClampMin="0.01", ClampMax="0.9"))
	float SuspiciousDetectionThreshold = 0.12f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Search", meta=(ClampMin="0.1"))
	float SuspiciousDuration = 0.65f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Search", meta=(ClampMin="0.0"))
	float SearchDuration = 14.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Search", meta=(ClampMin="0.0"))
	float SearchRadius = 450.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Search", meta=(ClampMin="2", ClampMax="8"))
	int32 SearchPointCount = 5;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Search", meta=(ClampMin="0.1"))
	float SearchLookDuration = 0.9f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Search", meta=(ClampMin="0.5"))
	float SearchPointTimeout = 4.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Combat", meta=(ClampMin="0.0"))
	float FireRange = 1450.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Combat", meta=(ClampMin="0.1"))
	float FireInterval = 0.55f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Combat", meta=(ClampMin="1", ClampMax="8"))
	int32 BurstSize = 3;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Combat", meta=(ClampMin="0.05"))
	float BurstShotInterval = 0.16f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Combat", meta=(ClampMin="0.2"))
	float BurstPause = 1.05f;

private:
	TWeakObjectPtr<ASoundHearingNPC> ControlledNPC;
	TWeakObjectPtr<APawn> PlayerPawn;
	TArray<TWeakObjectPtr<AStealthPatrolPoint>> PatrolPoints;

	int32 PatrolIndex = INDEX_NONE;
	int32 LastProcessedHearingEventId = 0;
	float StateTime = 0.0f;
	bool bAtPatrolStop = false;
	float PatrolStopTime = 0.0f;
	float PatrolStallTime = 0.0f;
	FVector PatrolProgressLocation = FVector::ZeroVector;
	double SavedTurnRate = 0.0;
	float TimeSincePlayerSeen = BIG_NUMBER;
	float TimeUntilNextShot = 0.0f;
	float TimeUntilMoveRefresh = 0.0f;
	int32 ShotsRemainingInBurst = 0;
	bool bSearchingForPlayer = false;
	float TimeToBodyScan = 0.f;
	double LastSeenAt = 0;
	bool bSupporting = false;
	bool bInvestigatingBody = false;
	FGuardReport LastReceivedReport;
	TSet<FGuid> CheckedBodies;
	TArray<FGuid> RecentReports;
	void ScanForBodies(float DeltaSeconds);
	void ShareReport(const FGuardReport& Report);
	void ReceiveReport(const FGuardReport& Report);
	void RememberReport(const FGuid& Id);
	void ReportNoise(const FNPCHearingStimulus& Sound);
	TWeakObjectPtr<AActor> HidingTarget;
	TSet<TWeakObjectPtr<AActor>> CheckedHidingSpots;
	FVector HidingApproach;
	float HidingCheckTime = -1.f;
	float HidingTravelTime = 0.f;
	bool UpdateHidingInspection(float DeltaSeconds);
	bool bStoppedForDeath = false;
	bool bPlayerVisible = false;
	bool bVisualSuspicion = false;
	bool bHasSoundFocus = false;
	FNPCHearingStimulus SoundFocus;
	TArray<FVector> SearchPoints;
	bool bSecuritySearch = false;
	int32 SearchPointIndex = 0;
	int32 SearchPointsVisited = 0;
	bool bSearchLooking = false;
	float SearchPointTime = 0.0f;
	float LookBaseYaw = 0.0f;
	FVector LastKnownPlayerLocation = FVector::ZeroVector;
	FVector SearchOrigin = FVector::ZeroVector;

	void GatherPatrolPoints();
	void UpdateSight(float DeltaSeconds);
	void UpdateHearing(float DeltaSeconds);
	void UpdateState(float DeltaSeconds);
	void SetAIState(EStealthAIState NewState, const FVector& FocusLocation = FVector::ZeroVector,
		TConstArrayView<FVector> OrderedPoints = {});
	void MoveToCurrentPatrolPoint();
	void UpdatePatrol(float DeltaSeconds);
	void EndPatrolStop();
	void AdvancePatrol();
	void BuildSearchPoints();
	void MoveToSearchPoint();
	void BeginSearchLook();
	void UpdateSearch(float DeltaSeconds);
	void SetTurningInPlace(bool bEnabled);
	void CancelBurst();
	struct FPlayerSight
	{
		FVector Location = FVector::ZeroVector;
		float Distance = 0.0f;
		float CenterWeight = 0.0f;
		int32 VisibleSamples = 0;
	};
	FPlayerSight GetVisiblePlayerSamples() const;
	float GetSightDetectionRate(const FPlayerSight& Sight) const;
	bool HasReachedDestination(const FVector& Destination, float AcceptanceRadius = 110.0f) const;
};
