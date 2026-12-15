#include "StealthEquipment.h"

#include "Components/AudioComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Sound/SoundWave.h"
#include "Sound/SoundAttenuation.h"
#include "SoundRayInteractionComponent.h"
#include "StealthCharacter.h"
#include "UObject/ConstructorHelpers.h"

TArray<TWeakObjectPtr<AStealthEquipment>> AStealthEquipment::RunningSources;

AStealthEquipment::AStealthEquipment()
{
	PrimaryActorTick.bCanEverTick = false;
	Panel = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Panel"));
	SetRootComponent(Panel);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Switch(TEXT("/Game/Laboratory/Geometry/SM_EquipmentSwitch"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Lamp(TEXT("/Game/Laboratory/Materials/M_LampTeal"));
	Panel->SetStaticMesh(Switch.Object);
	Panel->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Panel->SetCollisionResponseToAllChannels(ECR_Ignore);
	Panel->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Panel->SetCanEverAffectNavigation(false);
	RunningLamp = Lamp.Object;

	static ConstructorHelpers::FObjectFinder<USoundWave> Start(TEXT("/Game/Audio/Stealth/FanStart"));
	static ConstructorHelpers::FObjectFinder<USoundWave> Loop(TEXT("/Game/Audio/Stealth/FanRun"));
	Startup = CreateDefaultSubobject<USoundRayInteractionComponent>(TEXT("Startup"));
	Startup->InteractionVolume = 1.15f;
	Startup->InteractionDistance = 1500.f;
	Startup->InteractionAudio = Start.Object;
	Startup->RayCount = 40;
	Startup->AttenuationPerMeter = 0.045f;
	Startup->ForgetSpeed = 1.f / 12.f;
	auto* StartAttenuation = CreateDefaultSubobject<USoundAttenuation>(TEXT("StartAttenuation"));
	StartAttenuation->Attenuation.AttenuationShapeExtents = FVector(350, 0, 0);
	StartAttenuation->Attenuation.FalloffDistance = 1500.f;
	Startup->ActionAttenuation = StartAttenuation;
	Motor = CreateDefaultSubobject<UAudioComponent>(TEXT("Motor"));
	Motor->SetupAttachment(Panel);
	Motor->bAutoActivate = false;
	Motor->SetSound(Loop.Object);
	Motor->bOverrideAttenuation = true;
	Motor->AttenuationOverrides.AttenuationShapeExtents = FVector(100, 0, 0);
	Motor->AttenuationOverrides.bEnableOcclusion = true;
	Motor->AttenuationOverrides.OcclusionVolumeAttenuation = 0.28f;
	Motor->AttenuationOverrides.OcclusionLowPassFilterFrequency = 950.f;
	Motor->OcclusionCheckInterval = 0.25f;
	StartPrompt = NSLOCTEXT("StealthUI", "StartFan", "Включить вентиляцию");
	StopPrompt = NSLOCTEXT("StealthUI", "StopFan", "Выключить вентиляцию");
}

FText AStealthEquipment::GetInteractionPrompt_Implementation() const
{
	return bRunning ? StopPrompt : StartPrompt;
}

void AStealthEquipment::Interact_Implementation(AStealthCharacter* InteractingCharacter)
{
	if (!IsValid(InteractingCharacter) || !InteractingCharacter->CanPerformMissionAction()) { return; }
	bRunning = !bRunning;
	Panel->SetMaterialByName(TEXT("LampAmber"), bRunning ? RunningLamp.Get() : nullptr);
	if (bRunning)
	{
		Motor->SetRelativeLocation(Startup->SoundOffset);
		Motor->AttenuationOverrides.FalloffDistance = FMath::Max(1.f, NoiseRadius - 100.f);
		Startup->NotifyInteraction(InteractingCharacter);
		RunningSources.AddUnique(this);
		Motor->FadeIn(.65f, .8f);
	}
	else
	{
		RunningSources.Remove(this);
		Motor->FadeOut(.18f, 0.f);
	}
}

void AStealthEquipment::EndPlay(const EEndPlayReason::Type Reason)
{
	RunningSources.Remove(this);
	bRunning = false;
	Motor->Stop();
	Super::EndPlay(Reason);
}

float AStealthEquipment::NoiseAt(const AActor& Listener)
{
	const FVector Here = Listener.GetActorLocation();
	float Power = 0.f;
	for (const auto& Ref : RunningSources)
	{
		const AStealthEquipment* Source = Ref.Get();
		if (!Source || Source->GetWorld() != Listener.GetWorld() || Source->NoiseRadius <= 0.f) { continue; }
		const FVector Origin = Source->Motor->GetComponentLocation();
		const float Distance = FVector::Dist(Origin, Here);
		if (Distance >= Source->NoiseRadius) { continue; }
		float Level = Source->NoiseStrength * (1.f - Distance / Source->NoiseRadius);
		FCollisionQueryParams Query(SCENE_QUERY_STAT(EquipmentOcclusion), false, Source);
		Query.AddIgnoredActor(&Listener);
		if (Listener.GetWorld()->LineTraceTestByChannel(Origin, Here, ECC_Visibility, Query))
		{
			Level *= Source->OccludedFraction;
		}
		Power += Level * Level;
	}
	return FMath::Sqrt(Power);
}
