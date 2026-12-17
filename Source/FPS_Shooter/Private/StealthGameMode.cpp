#include "StealthGameMode.h"

#include "EngineUtils.h"
#include "Engine/TargetPoint.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/PointLight.h"
#include "Kismet/GameplayStatics.h"
#include "NavigationSystem.h"
#include "SoundHearingNPC.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthHUD.h"
#include "StealthKeycard.h"
#include "StealthPlayerController.h"
#include "TimerManager.h"
#include "CoreGlobals.h"
#include "Misc/ConfigCacheIni.h"

DEFINE_LOG_CATEGORY_STATIC(LogStealthMission, Log, All);

namespace
{
// ResearchFacility floor coordinates. Leave the keycard door, the server
// junction and the entire approach to extraction free of assigned stops.
const FVector Plant[] = {{4610,1230,4}, {4860,860,4}, {4610,1050,4}};
const FVector Laboratories[] = {{3190,2490,4}, {2510,2230,4}, {2410,2700,4}};
const FVector Control[] = {{2670,1310,4}, {2850,795,4}, {2540,305,4}, {2120,735,4}};
const TConstArrayView<FVector> Sectors[] = {Plant, Laboratories, Control};
constexpr float SecurityLightIntensity = 2100.f;
constexpr float SecurityLightDuration = 22.f;
}

AStealthGameMode::AStealthGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	DefaultPawnClass = AStealthCharacter::StaticClass();
	HUDClass = AStealthHUD::StaticClass();
	PlayerControllerClass = AStealthPlayerController::StaticClass();
}

void AStealthGameMode::SetDifficulty(EStealthDifficulty NewDifficulty)
{
	Difficulty = NewDifficulty;
	if (!GIsAutomationTesting && GConfig)
	{
		GConfig->SetInt(TEXT("Gameplay"), TEXT("Difficulty"), static_cast<int32>(Difficulty), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
	for (TActorIterator<ASoundHearingNPC> It(GetWorld()); It; ++It)
	{
		It->ApplyDifficultyDamageMultiplier(GetNPCDamageMultiplier());
	}
}

float AStealthGameMode::GetNPCDamageMultiplier() const
{
	switch (Difficulty)
	{
	case EStealthDifficulty::Recruit: return 0.05f;
	case EStealthDifficulty::Private: return 0.7f;
	case EStealthDifficulty::Veteran: return 1.0f;
	default: return 0.7f;
	}
}

AStealthLaboratoryGameMode::AStealthLaboratoryGameMode()
{
	bExtendedObjectives = true;
	static ConstructorHelpers::FObjectFinder<USoundBase> Alert(TEXT("/Game/Audio/Stealth/ArchiveAlert"));
	ArchiveAlert = Alert.Object;
}

void AStealthLaboratoryGameMode::StartPlay()
{
	Super::StartPlay();
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		AActor* Actor = *It;
		const FString Label = Actor->GetActorNameOrLabel();
		if (Label.Contains(TEXT("Cabinet"), ESearchCase::IgnoreCase)
			|| Label.Contains(TEXT("Locker"), ESearchCase::IgnoreCase))
		{
			Actor->Tags.AddUnique(TEXT("Mission.HidingSpot"));
		}
	}
	for (TActorIterator<ASoundHearingNPC> It(GetWorld()); It; ++It)
	{
		if (It->ActorHasTag(TEXT("Mission.InitialGuard"))) { InitialGuards.Add(*It); }
	}
	for (TActorIterator<ATargetPoint> It(GetWorld()); It; ++It)
	{
		if (It->ActorHasTag(TEXT("Mission.ReserveSpawn"))) { ReserveSpawns.Add(*It); }
	}
}

void AStealthLaboratoryGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (IsHuntedActive()) { UpdateHunted(); }
	if (GetMissionState() != EStealthMissionState::Playing || GetReinforcementsPerWave() == 0
		|| InitialGuards.IsEmpty() || ReserveSpawns.IsEmpty()) { return; }
	for (const TWeakObjectPtr<ASoundHearingNPC>& Guard : InitialGuards)
	{
		if (Guard.IsValid() && !Guard->IsDead()) { return; }
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (!SpawningWave.IsSet())
	{
		if (!ActiveReserve.IsEmpty())
		{
			ActiveReserve.RemoveAll([](const TWeakObjectPtr<ASoundHearingNPC>& Guard)
			{
				return !Guard.IsValid() || Guard->IsDead();
			});
			if (!ActiveReserve.IsEmpty()) { return; }
			NextReserveSpawn = Now + 8.0f;
		}
		const EStealthMissionStep Step = GetMissionStep();
		if (Now < NextReserveSpawn || DispatchedSteps.Contains(Step)) { return; }
		DispatchedSteps.Add(Step);
		SpawningWave = Step;
	}
	if (Now >= NextReserveSpawn)
	{
		NextReserveSpawn = Now + 0.7f;
		SpawnReserveGuard();
	}
}

int32 AStealthLaboratoryGameMode::GetReinforcementsPerWave() const
{
	switch (GetDifficulty())
	{
	case EStealthDifficulty::Recruit: return 0;
	case EStealthDifficulty::Private: return 1;
	case EStealthDifficulty::Veteran: return 3;
	default: return 1;
	}
}

void AStealthLaboratoryGameMode::SpawnReserveGuard()
{
	static const FVector DispatchLocations[] = {
		FVector(4380, 1715, 0), FVector(2490, 1300, 0), FVector(4760, 1690, 0),
		FVector(5040, 1690, 0)
	};
	static const FName PatrolRoutes[] = { TEXT("Intel"), TEXT("South"), TEXT("Courtyard") };
	// Keep the normal wave budget and timing, but spread the final wave
	// across rooms instead of sending the entire squad to the exit.
	const FVector Destination = SpawningWave.GetValue() == EStealthMissionStep::Extract
		? Sectors[GuardsSpawnedInWave][0]
		: DispatchLocations[static_cast<int32>(SpawningWave.GetValue())] +
			FVector(GuardsSpawnedInWave * 55, (GuardsSpawnedInWave % 2 == 0 ? -45 : 45), 0);
	for (int32 Offset = 0; Offset < ReserveSpawns.Num(); ++Offset)
	{
		const ATargetPoint* Point = ReserveSpawns[(GuardsSpawnedInWave + Offset) % ReserveSpawns.Num()].Get();
		if (!Point) { continue; }
		const FTransform Transform = Point->GetActorTransform();
		auto* Guard = GetWorld()->SpawnActorDeferred<ASoundHearingNPC>(ASoundHearingNPC::StaticClass(), Transform,
			nullptr, nullptr, ESpawnActorCollisionHandlingMethod::DontSpawnIfColliding);
		if (!Guard) { continue; }
		Guard->PatrolRouteName = PatrolRoutes[GuardsSpawnedInWave];
		Guard->Tags.Add(TEXT("Mission.ReserveGuard"));
		Guard->FinishSpawning(Transform);
		if (!IsValid(Guard)) { continue; }
		ActiveReserve.Add(Guard);
		if (auto* AI = Cast<AStealthAIController>(Guard->GetController()))
		{
			AI->InvestigateLocation(Destination);
		}
		if (++GuardsSpawnedInWave >= GetReinforcementsPerWave())
		{
			SpawningWave.Reset();
			GuardsSpawnedInWave = 0;
		}
		return;
	}
}

void AStealthLaboratoryGameMode::OnArchiveVerified()
{
	// VerifyArchive commits the mission step before invoking this hook.
	// The PA is not a sound ray, a player action or a report of a sighting.
	HuntedStart = GetWorld()->GetTimeSeconds();
	if (ArchiveAlert)
	{
		PublicAddress = UGameplayStatics::SpawnSound2D(this, ArchiveAlert, .8f);
	}
	for (const FVector& Mount : {FVector(6120,1640,205), FVector(5260,1700,255),
		FVector(4370,1710,260), FVector(2580,1590,260)})
	{
		auto* Lamp = GetWorld()->SpawnActor<APointLight>(Mount, FRotator::ZeroRotator);
		if (!Lamp) { continue; }
		Lamp->Tags.Add(TEXT("Mission.HuntedLight"));
		auto* Light = CastChecked<UPointLightComponent>(Lamp->GetLightComponent());
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetCastShadows(false);
		Light->SetAttenuationRadius(320.f);
		Light->SetLightColor(FLinearColor(1.f,.145f,.035f));
		Light->SetIntensity(0.f);
		EmergencyLights.Add(Lamp);
	}
	// Pull the idle archive patrol away from the door during the announcement.
	// Existing evidence, including a real sighting at the terminal, wins.
	for (TActorIterator<ASoundHearingNPC> It(GetWorld()); It; ++It)
	{
		if (It->PatrolRouteName != TEXT("Intel")) { continue; }
		auto* AI = Cast<AStealthAIController>(It->GetController());
		if (AI && AI->StartSecuritySearch(Plant))
		{
			PlantResponder = AI;
			break;
		}
	}
}

bool AStealthLaboratoryGameMode::IsSecurityAnnouncementActive() const
{
	return IsHuntedActive() && GetWorld()->GetTimeSeconds() - HuntedStart < 7.5;
}

void AStealthLaboratoryGameMode::DispatchSecuritySearches()
{
	// Re-evaluate availability after the head start. Exclude active investigations
	// and never send a second order to the archive responder.
	TArray<AStealthAIController*> Available;
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It)
	{
		if (*It != PlantResponder.Get() && It->CanTakeSecurityOrder()) { Available.Add(*It); }
	}
	const bool bPlantCovered = PlantResponder.IsValid() && IsValid(PlantResponder->GetPawn());
	int32 Remaining = (Available.Num() + (bPlantCovered ? 0 : 1)) / 2;
	TArray<TConstArrayView<FVector>> OpenSectors;
	for (int32 I = bPlantCovered ? 1 : 0; I < UE_ARRAY_COUNT(Sectors); ++I) { OpenSectors.Add(Sectors[I]); }
	while (Remaining-- > 0 && !Available.IsEmpty() && !OpenSectors.IsEmpty())
	{
		// Match the closest free guard and room. Only fixed room positions
		// and responder positions participate in this assignment.
		double Best = TNumericLimits<double>::Max();
		int32 Chosen = 0, Room = 0;
		for (int32 G = 0; G < Available.Num(); ++G)
		{
			const FVector Here = Available[G]->GetPawn()->GetActorLocation();
			for (int32 R = 0; R < OpenSectors.Num(); ++R)
			{
				const double Distance = FVector::DistSquared2D(Here, OpenSectors[R][0]);
				if (Distance < Best) { Best = Distance; Chosen = G; Room = R; }
			}
		}
		Available[Chosen]->StartSecuritySearch(OpenSectors[Room]);
		Available.RemoveAtSwap(Chosen);
		OpenSectors.RemoveAtSwap(Room);
	}
}

void AStealthLaboratoryGameMode::UpdateHunted()
{
	const float Age = float(GetWorld()->GetTimeSeconds() - HuntedStart);
	if (Age >= SecurityLightDuration) { EndHunted(); return; }
	if (!bOrdersSent && Age >= DispatchDelay)
	{
		bOrdersSent = true;
		DispatchSecuritySearches();
	}
	const float Brightness = FMath::SmoothStep(0.f, .65f, Age)
		* FMath::SmoothStep(0.f, 2.f, SecurityLightDuration - Age);
	for (const auto& Lamp : EmergencyLights)
	{
		if (!Lamp.IsValid()) { continue; }
		auto* Light = Lamp->GetLightComponent();
		const float Intensity = SecurityLightIntensity * Brightness;
		if (Light->Intensity != Intensity) { Light->SetIntensity(Intensity); }
	}
}

void AStealthLaboratoryGameMode::OnMissionEnded()
{
	EndHunted();
}

void AStealthLaboratoryGameMode::EndHunted()
{
	HuntedStart = -1.;
	if (PublicAddress.IsValid()) { PublicAddress->Stop(); }
	for (const auto& Lamp : EmergencyLights)
	{
		if (Lamp.IsValid()) { Lamp->Destroy(); }
	}
	EmergencyLights.Reset();
}

void AStealthGameMode::StartPlay()
{
	int32 SavedDifficulty = static_cast<int32>(EStealthDifficulty::Private);
	if (GIsAutomationTesting)
	{
		Difficulty = EStealthDifficulty::Veteran;
	}
	else if (GConfig)
	{
		GConfig->GetInt(TEXT("Gameplay"), TEXT("Difficulty"), SavedDifficulty, GGameUserSettingsIni);
		Difficulty = static_cast<EStealthDifficulty>(FMath::Clamp(SavedDifficulty, 0, 2));
	}
	// Initialize before Super starts AI and other actors.
	if (const APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0))
	{
		SafeZoneCenter = Player->GetActorLocation();
		bSafeZoneInitialized = true;
	}
	Super::StartPlay();
	for (TActorIterator<ASoundHearingNPC> It(GetWorld()); It; ++It)
	{
		It->ApplyDifficultyDamageMultiplier(GetNPCDamageMultiplier());
	}
	// Replace stale prototype tiles using the current mission bounds so all destinations are reachable.
	if (UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld()))
	{
		Navigation->Build();
	}
}

void AStealthGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (MissionState != EStealthMissionState::Playing)
	{
		return;
	}
	Stats.ElapsedSeconds += DeltaSeconds;
	const APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
	if (Player && !bSafeZoneInitialized)
	{
		SafeZoneCenter = Player->GetActorLocation();
		bSafeZoneInitialized = true;
	}
	if (Player && !bInfiltrationStarted && !IsActorProtected(Player))
	{
		bInfiltrationStarted = true;
		UE_LOG(LogStealthMission, Display, TEXT("Player left staging area. Infiltration started."));
	}
}

EStealthRating AStealthGameMode::GetMissionRating() const
{
	if (MissionState != EStealthMissionState::Won) { return EStealthRating::Unrated; }
	if (Stats.GuardsNeutralized > 0 || Stats.DetectionEpisodes >= 2) { return EStealthRating::Mixed; }
	if (Stats.DetectionEpisodes == 1) { return EStealthRating::UnseenEscape; }
	if (Stats.VisualSuspicions > 0 || Stats.DamageTaken > 0.f) { return EStealthRating::QuietInfiltration; }
	return EStealthRating::Ghost;
}

void AStealthGameMode::RecordChaseStart()
{
	// Called before the controller commits Chase. The existing evacuation
	// predicate includes the search after losing sight, even across guards.
	if (MissionState == EStealthMissionState::Playing && !IsPlayerPursued())
	{
		++Stats.DetectionEpisodes;
	}
}

void AStealthGameMode::RecordVisualSuspicion()
{
	if (MissionState != EStealthMissionState::Playing || IsPlayerPursued()) { return; }
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It)
	{
		if (IsValid(It->GetPawn()) && It->HasVisualSuspicion()) { return; }
	}
	++Stats.VisualSuspicions;
}

void AStealthGameMode::RecordGuardNeutralized()
{
	if (MissionState == EStealthMissionState::Playing) { ++Stats.GuardsNeutralized; }
}

void AStealthGameMode::RecordPlayerDamage(const AActor* Player, float AppliedDamage)
{
	if (MissionState == EStealthMissionState::Playing && IsMissionPlayer(Player) && AppliedDamage > 0.f)
	{
		Stats.DamageTaken += AppliedDamage;
	}
}

void AStealthGameMode::RecordDecoyUsed(const AActor* Player)
{
	if (MissionState == EStealthMissionState::Playing && IsMissionPlayer(Player)) { ++Stats.DecoysUsed; }
}

bool AStealthGameMode::IsMissionPlayer(const AActor* Actor) const
{
	const AStealthCharacter* Player = Cast<AStealthCharacter>(Actor);
	return IsValid(Player) && Player == UGameplayStatics::GetPlayerPawn(this, 0) && Player->GetHealth() > 0.0f;
}

bool AStealthGameMode::IsActorProtected(const AActor* Actor) const
{
	// Protection ends permanently on first departure: returning cannot grant invulnerability.
	return IsValid(Actor) && bSafeZoneInitialized && !bInfiltrationStarted
		&& FVector::DistSquared2D(Actor->GetActorLocation(), SafeZoneCenter) <= FMath::Square(SafeZoneRadius)
		&& FMath::Abs(Actor->GetActorLocation().Z - SafeZoneCenter.Z) < 250.0f;
}

bool AStealthGameMode::IsPlayerPursued() const
{
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It)
	{
		if (IsValid(It->GetPawn()) && It->HasActivePursuit())
		{
			return true;
		}
	}
	return false;
}

float AStealthGameMode::GetDetectionLevel() const
{
	float Detection = 0.0f;
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It)
	{
		if (IsValid(It->GetPawn()))
		{
			Detection = FMath::Max(Detection, It->GetDetectionLevel());
		}
	}
	return Detection;
}

EStealthMissionStage AStealthGameMode::GetMissionStage() const
{
	if (!bInfiltrationStarted && IsActorProtected(UGameplayStatics::GetPlayerPawn(this, 0)))
	{
		return EStealthMissionStage::SafeZone;
	}
	if (IsPlayerPursued())
	{
		return EStealthMissionStage::Evade;
	}
	return CanExtract() ? EStealthMissionStage::Extraction : EStealthMissionStage::Infiltration;
}

EStealthMissionStep AStealthGameMode::GetMissionStep() const
{
	if (!bObjectiveCollected) { return EStealthMissionStep::RetrieveData; }
	if (bExtendedObjectives)
	{
		if (!bDataUploaded) { return EStealthMissionStep::UploadData; }
		if (!bKeycardCollected) { return EStealthMissionStep::RecoverKeycard; }
		if (!bArchiveVerified) { return EStealthMissionStep::VerifyArchive; }
	}
	return EStealthMissionStep::Extract;
}

bool AStealthGameMode::CanExtract() const
{
	return GetMissionStep() == EStealthMissionStep::Extract;
}

FString AStealthGameMode::GetObjectiveText() const
{
	switch (GetMissionStage())
	{
	case EStealthMissionStage::SafeZone:
		return TEXT("Покиньте безопасную зону");
	case EStealthMissionStage::Evade:
		return TEXT("Скройтесь из виду и переждите поиск");
	case EStealthMissionStage::Extraction:
		return TEXT("Доберитесь до точки эвакуации");
	default:
		break;
	}
	switch (GetMissionStep())
	{
	case EStealthMissionStep::UploadData:
		return TEXT("Загрузите данные в диспетчерской");
	case EStealthMissionStep::RecoverKeycard:
		return TEXT("Получите пропуск в аналитическую");
	case EStealthMissionStep::VerifyArchive:
		return TEXT("Откройте запертую аналитическую и сверьте архив");
	default:
		return TEXT("Заберите данные в серверной");
	}
}

FString AStealthGameMode::GetThreatText() const
{
	bool bInvestigating = false;
	bool bSuspicious = false;
	bool bSecuritySweep = false;
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It)
	{
		if (!IsValid(It->GetPawn()))
		{
			continue;
		}
		if (It->GetAIState() == EStealthAIState::Chase)
		{
			return TEXT("Вас заметили. Скройтесь из виду!");
		}
		bInvestigating |= It->GetAIState() != EStealthAIState::Patrol;
		bSecuritySweep |= It->IsSecuritySearch();
		bSuspicious |= It->GetAIState() == EStealthAIState::Suspicious;
	}
	return IsPlayerPursued() ? TEXT("Охрана ведёт поиск. Оставайтесь в укрытии.")
		: bSuspicious ? TEXT("Охранник насторожился. Двигайтесь тихо.")
		: bSecuritySweep ? TEXT("Охрана проверяет помещения.")
		: bInvestigating ? TEXT("Охрана проверяет шум. Оставайтесь в укрытии.")
		: TEXT("Вы скрыты. Присед приглушает шаги. [Q] бросает приманку.");
}

bool AStealthGameMode::CollectObjective(AActor* Collector)
{
	if (bObjectiveCollected || !CanAdvanceObjectives(Collector))
	{
		return false;
	}
	bInfiltrationStarted = true;
	bObjectiveCollected = true;
	UE_LOG(LogStealthMission, Display, TEXT("Intel secured."));
	return true;
}

bool AStealthGameMode::CanAdvanceObjectives(const AActor* Actor) const
{
	return MissionState == EStealthMissionState::Playing && IsMissionPlayer(Actor) && !IsActorProtected(Actor);
}

bool AStealthGameMode::UploadData(AActor* Operator)
{
	if (!bExtendedObjectives || GetMissionStep() != EStealthMissionStep::UploadData || !CanAdvanceObjectives(Operator))
	{
		return false;
	}
	bDataUploaded = true;
	return true;
}

bool AStealthGameMode::CollectKeycard(AActor* Collector)
{
	if (!bExtendedObjectives || bKeycardCollected || !CanAdvanceObjectives(Collector))
	{
		return false;
	}
	bKeycardCollected = true;
	// Both pickups grant the same access, including before the dispatcher upload.
	for (TActorIterator<AStealthKeycard> It(GetWorld()); It; ++It)
	{
		It->Destroy();
	}
	return true;
}

bool AStealthGameMode::VerifyArchive(AActor* Operator)
{
	if (!bExtendedObjectives || GetMissionStep() != EStealthMissionStep::VerifyArchive || !CanAdvanceObjectives(Operator))
	{
		return false;
	}
	bArchiveVerified = true;
	OnArchiveVerified();
	return true;
}

bool AStealthGameMode::TryCompleteMission(AActor* ExitingActor)
{
	if (MissionState != EStealthMissionState::Playing || !CanExtract() || !IsMissionPlayer(ExitingActor)
		|| IsPlayerPursued())
	{
		return false;
	}
	FinishMission(EStealthMissionState::Won);
	return true;
}

void AStealthGameMode::DefeatPlayer(AActor* DefeatedActor)
{
	const AStealthCharacter* Player = Cast<AStealthCharacter>(DefeatedActor);
	if (MissionState == EStealthMissionState::Playing && IsValid(Player)
		&& Player == UGameplayStatics::GetPlayerPawn(this, 0) && Player->GetHealth() <= 0.0f)
	{
		FinishMission(EStealthMissionState::Lost);
	}
}

void AStealthGameMode::FinishMission(EStealthMissionState NewState)
{
	if (MissionState != EStealthMissionState::Playing || NewState == EStealthMissionState::Playing)
	{
		return;
	}
	MissionState = NewState;
	OnMissionEnded();
	UE_LOG(LogStealthMission, Display, TEXT("Mission %s after %.1f seconds."),
		NewState == EStealthMissionState::Won ? TEXT("WON") : TEXT("LOST"), Stats.ElapsedSeconds);
	if (AStealthCharacter* Player = Cast<AStealthCharacter>(UGameplayStatics::GetPlayerPawn(this, 0));
		Player && NewState == EStealthMissionState::Won)
	{
		Player->StopMissionActions();
	}
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It)
	{
		It->StopMovement();
		It->ClearFocus(EAIFocusPriority::Gameplay);
	}
	if (NewState == EStealthMissionState::Lost)
	{
		FTimerHandle Presentation;
		GetWorldTimerManager().SetTimer(Presentation, this, &AStealthGameMode::ShowMissionResult,
			AStealthCharacter::DeathPresentationDuration, false);
		return;
	}
	ShowMissionResult();
}

void AStealthGameMode::ShowMissionResult()
{
	if (bRestartRequested) { return; }
	bMissionResultReady = true;
	if (AStealthPlayerController* PC = Cast<AStealthPlayerController>(GetWorld()->GetFirstPlayerController()))
	{
		PC->ShowMissionResult();
	}
}

void AStealthGameMode::RestartMission()
{
	if (MissionState == EStealthMissionState::Playing || bRestartRequested)
	{
		return;
	}
	bRestartRequested = true;
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		PC->SetPause(false);
		PC->ResetIgnoreMoveInput();
		PC->ResetIgnoreLookInput();
		PC->bShowMouseCursor = false;
		PC->SetInputMode(FInputModeGameOnly());
	}
	UGameplayStatics::OpenLevel(this, FName(*UGameplayStatics::GetCurrentLevelName(this, true)));
}
