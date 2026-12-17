#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "StealthGameMode.generated.h"

UENUM(BlueprintType)
enum class EStealthMissionState : uint8
{
	Playing,
	Won,
	Lost
};

UENUM(BlueprintType)
enum class EStealthMissionStage : uint8
{
	SafeZone,
	Infiltration,
	Evade,
	Extraction
};

UENUM(BlueprintType)
enum class EStealthMissionStep : uint8
{
	RetrieveData,
	UploadData,
	RecoverKeycard,
	VerifyArchive,
	Extract
};

UENUM(BlueprintType)
enum class EStealthDifficulty : uint8
{
	Recruit,
	Private,
	Veteran
};

UENUM(BlueprintType)
enum class EStealthRating : uint8
{
	Unrated,
	Ghost,
	QuietInfiltration,
	UnseenEscape,
	Mixed
};

USTRUCT(BlueprintType)
struct FPS_SHOOTER_API FStealthMissionStats
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Mission")
	float ElapsedSeconds = 0.f;
	UPROPERTY(BlueprintReadOnly, Category="Mission")
	int32 DetectionEpisodes = 0;
	UPROPERTY(BlueprintReadOnly, Category="Mission")
	int32 VisualSuspicions = 0;
	UPROPERTY(BlueprintReadOnly, Category="Mission")
	int32 GuardsNeutralized = 0;
	UPROPERTY(BlueprintReadOnly, Category="Mission")
	float DamageTaken = 0.f;
	UPROPERTY(BlueprintReadOnly, Category="Mission")
	int32 DecoysUsed = 0;
};

UCLASS()
class FPS_SHOOTER_API AStealthGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AStealthGameMode();
	virtual void Tick(float DeltaSeconds) override;
	virtual void StartPlay() override;

	UFUNCTION(BlueprintCallable, Category="Mission")
	bool CollectObjective(AActor* Collector);

	UFUNCTION(BlueprintCallable, Category="Mission")
	bool TryCompleteMission(AActor* ExitingActor);

	UFUNCTION(BlueprintCallable, Category="Mission")
	void DefeatPlayer(AActor* DefeatedActor);

	UFUNCTION(BlueprintCallable, Category="Mission")
	void RestartMission();

	UFUNCTION(BlueprintPure, Category="Mission")
	bool IsActorProtected(const AActor* Actor) const;

	UFUNCTION(BlueprintPure, Category="Mission")
	bool IsPlayerPursued() const;

	UFUNCTION(BlueprintPure, Category="Mission")
	EStealthMissionStage GetMissionStage() const;

	UFUNCTION(BlueprintPure, Category="Mission")
	float GetMissionTime() const { return Stats.ElapsedSeconds; }

	const FStealthMissionStats& GetMissionStats() const { return Stats; }
	UFUNCTION(BlueprintPure, Category="Mission")
	EStealthRating GetMissionRating() const;

	void RecordChaseStart();
	void RecordVisualSuspicion();
	void RecordGuardNeutralized();
	void RecordPlayerDamage(const AActor* Player, float AppliedDamage);
	void RecordDecoyUsed(const AActor* Player);

	FString GetObjectiveText() const;
	FString GetThreatText() const;
	float GetDetectionLevel() const;
	FVector GetSafeZoneCenter() const { return SafeZoneCenter; }

	UFUNCTION(BlueprintPure, Category="Mission")
	bool HasObjective() const { return bObjectiveCollected; }

	EStealthMissionStep GetMissionStep() const;
	EStealthDifficulty GetDifficulty() const { return Difficulty; }
	void SetDifficulty(EStealthDifficulty NewDifficulty);
	float GetNPCDamageMultiplier() const;
	bool HasExtendedObjectives() const { return bExtendedObjectives; }
	bool HasUploadedData() const { return bDataUploaded; }
	bool HasKeycard() const { return bKeycardCollected; }
	bool CanExtract() const;
	bool UploadData(AActor* Operator);
	bool CollectKeycard(AActor* Collector);
	bool VerifyArchive(AActor* Operator);

	UFUNCTION(BlueprintPure, Category="Mission")
	EStealthMissionState GetMissionState() const { return MissionState; }
	bool IsMissionResultReady() const { return bMissionResultReady; }

protected:
	bool bExtendedObjectives = false;
	virtual void OnArchiveVerified() {}
	virtual void OnMissionEnded() {}

private:
	UPROPERTY(EditDefaultsOnly, Category="Mission", meta=(ClampMin="100.0"))
	float SafeZoneRadius = 350.0f;

	FVector SafeZoneCenter = FVector::ZeroVector;
	bool bSafeZoneInitialized = false;
	bool bInfiltrationStarted = false;
	bool bRestartRequested = false;
	bool bMissionResultReady = false;
	UPROPERTY(Transient, BlueprintReadOnly, Category="Mission", meta=(AllowPrivateAccess="true"))
	FStealthMissionStats Stats;
	EStealthDifficulty Difficulty = EStealthDifficulty::Private;

	UPROPERTY(VisibleAnywhere, Category="Mission")
	EStealthMissionState MissionState = EStealthMissionState::Playing;

	UPROPERTY(VisibleAnywhere, Category="Mission")
	bool bObjectiveCollected = false;
	bool bDataUploaded = false;
	bool bKeycardCollected = false;
	bool bArchiveVerified = false;
	bool CanAdvanceObjectives(const AActor* Actor) const;

	bool IsMissionPlayer(const AActor* Actor) const;
	void FinishMission(EStealthMissionState NewState);
	void ShowMissionResult();
};

UCLASS()
class FPS_SHOOTER_API AStealthLaboratoryGameMode : public AStealthGameMode
{
	GENERATED_BODY()

public:
	AStealthLaboratoryGameMode();
	virtual void StartPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	bool IsHuntedActive() const { return HuntedStart >= 0.; }
	bool IsSecurityAnnouncementActive() const;

private:
	virtual void OnArchiveVerified() override;
	virtual void OnMissionEnded() override;
	void UpdateHunted();
	void DispatchSecuritySearches();
	void EndHunted();
	double HuntedStart = -1.;
	bool bOrdersSent = false;
	TWeakObjectPtr<class AStealthAIController> PlantResponder;
	TArray<TWeakObjectPtr<class APointLight>> EmergencyLights;
	TWeakObjectPtr<class UAudioComponent> PublicAddress;
	UPROPERTY(EditDefaultsOnly, Category="Mission|Hunted")
	TObjectPtr<class USoundBase> ArchiveAlert;
	UPROPERTY(EditDefaultsOnly, Category="Mission|Hunted", meta=(ClampMin="2", ClampMax="10", Units="s"))
	float DispatchDelay = 5.5f;

	TArray<TWeakObjectPtr<class ASoundHearingNPC>> InitialGuards;
	TArray<TWeakObjectPtr<class ATargetPoint>> ReserveSpawns;
	TSet<EStealthMissionStep> DispatchedSteps;
	TOptional<EStealthMissionStep> SpawningWave;
	TArray<TWeakObjectPtr<class ASoundHearingNPC>> ActiveReserve;
	int32 GuardsSpawnedInWave = 0;
	float NextReserveSpawn = 0.0f;
	int32 GetReinforcementsPerWave() const;
	void SpawnReserveGuard();
};
