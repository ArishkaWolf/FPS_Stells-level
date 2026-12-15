#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/LineBatchComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "NPCHearingComponent.h"
#include "NoiseMakerPickup.h"
#include "SoundHearingNPC.h"
#include "SoundRayEmitterComponent.h"
#include "SoundRayInteractionComponent.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthDoor.h"
#include "StealthEquipment.h"
#include "StealthGameMode.h"
#include "StealthObjective.h"
#include "StealthPlayerController.h"

namespace
{
	constexpr auto SoundFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	struct FSoundTestWorld
	{
		UWorld* World;
		AStealthCharacter* Player;
		AStealthPlayerController* PC;
		ASoundHearingNPC* Guard;
		AStealthGameMode* Mission;
		FSoundTestWorld()
		{
			UWorld::InitializationValues Values;
			Values.AllowAudioPlayback(false).CreatePhysicsScene(true).CreateNavigation(false)
				.CreateAISystem(true).ShouldSimulatePhysics(false).SetTransactional(false);
			World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
			GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
			World->SetGameInstance(NewObject<UGameInstance>(GEngine));
			const FURL URL(nullptr, TEXT("/Engine/Maps/Entry?game=/Script/FPS_Shooter.StealthGameMode"), TRAVEL_Absolute);
			World->SetGameMode(URL);
			World->InitializeActorsForPlay(URL);
			PC = World->SpawnActor<AStealthPlayerController>();
			Player = Spawn<AStealthCharacter>(FVector(-3000, 0, 200));
			PC->Possess(Player);
			Mission = World->GetAuthGameMode<AStealthGameMode>();
			World->BeginPlay();
			Player->GetCharacterMovement()->DisableMovement();
			Mission->Tick(0.01f);
			Player->SetActorLocation(FVector(-2000, 0, 200));
			Mission->Tick(0.01f);
			Guard = Spawn<ASoundHearingNPC>(FVector(300, 0, 200));
			Guard->GetCharacterMovement()->DisableMovement();
			Guard->GetController()->SetActorTickEnabled(false);
			Guard->HearingComponent->HearingRadius = 30.0f;
		}
		~FSoundTestWorld()
		{
			World->BeginTearingDown();
			World->EndPlay(EEndPlayReason::Quit);
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}
		template<typename T> T* Spawn(FVector Location)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			return World->SpawnActor<T>(T::StaticClass(), Location, FRotator::ZeroRotator, Params);
		}
		AActor* Source(FVector Location)
		{
			AActor* Actor = Spawn<AActor>(Location);
			USceneComponent* Root = NewObject<USceneComponent>(Actor);
			Actor->SetRootComponent(Root); Actor->AddInstanceComponent(Root); Root->RegisterComponent();
			Actor->SetActorLocation(Location);
			return Actor;
		}
		USoundRayEmitterComponent* Emitter(AActor* Source)
		{
			USoundRayEmitterComponent* Component = NewObject<USoundRayEmitterComponent>(Source);
			Source->AddInstanceComponent(Component);
			Component->bAutoEmitFootsteps = false; Component->bDirectionalSound = true;
			Component->RayPitchDegrees = 0; Component->MaxDistance = 1000;
			Component->AttenuationPerMeter = 0.04f; Component->MaxReflections = 0;
			Component->RegisterComponent();
			return Component;
		}
		void Wall(FVector Location, FVector Extent)
		{
			AActor* Actor = Source(Location);
			UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
			Actor->AddInstanceComponent(Box); Box->SetupAttachment(Actor->GetRootComponent());
			Box->SetBoxExtent(Extent); Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Box->SetCollisionResponseToAllChannels(ECR_Ignore); Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			Box->RegisterComponent();
		}
		FSoundRayEvent Event(ESoundEventType Type, float Strength, FVector Position, float Memory = 12.0f)
		{
			FSoundRayEvent Event;
			Event.EventId = FGuid::NewGuid(); Event.Type = Type;
			Event.Strength = Event.EmittedStrength = Strength;
			Event.SourceLocation = Event.HeardLocation = Event.ArrivalLocation = Position;
			Event.TimeSeconds = World->GetTimeSeconds(); Event.MemoryDuration = Memory;
			Event.SourceActor = Event.SourceOwner = Player;
			return Event;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHidingKnowledge, "FPS_Shooter.Hiding.WitnessAndInspection", SoundFlags)
bool FHidingKnowledge::RunTest(const FString& Parameters)
{
	FSoundTestWorld S;
	S.Player->SetActorLocation({800,0,200});
	S.Guard->SetActorRotation(FRotator::ZeroRotator);
	auto* Locker = S.Source({950,0,200});
	Locker->Tags.Add(TEXT("Mission.HidingSpot"));
	auto* Box = NewObject<UBoxComponent>(Locker);
	Locker->AddInstanceComponent(Box);
	Box->SetupAttachment(Locker->GetRootComponent());
	Box->SetBoxExtent({35,60,130});
	Box->SetCollisionProfileName(TEXT("BlockAll"));
	Box->RegisterComponent();
	auto* AI = CastChecked<AStealthAIController>(S.Guard->GetController());
	AI->Tick(.01f);
	const FVector Before = S.Player->GetActorLocation();
	S.Player->EnterHidingSpot(Locker);
	TestTrue(TEXT("Entry observed at the actual moment"), S.Player->IsHiding() && AI->GetRememberedHidingSpot() == Locker);
	TestFalse(TEXT("Entry takes time"), S.Player->IsConcealed());
	TestTrue(TEXT("No teleport on entry"), Before.Equals(S.Player->GetActorLocation()));
	TestEqual(TEXT("Collision retained"), S.Player->GetCapsuleComponent()->GetCollisionEnabled(), ECollisionEnabled::QueryAndPhysics);
	S.Player->Tick(.5f);
	S.Guard->SetActorLocation({650,0,200});
	AI->Tick(.1f);
	TestTrue(TEXT("Readable inspection begins"), AI->IsCheckingHidingSpot() && S.Player->IsHiding());
	for (int I=0; I<20 && S.Player->IsHiding(); ++I) { AI->Tick(.1f); }
	TestFalse(TEXT("Inspection reveals player"), S.Player->IsHiding());
	TestEqual(TEXT("Discovery begins pursuit"), AI->GetAIState(), EStealthAIState::Chase);
	TestEqual(TEXT("No automatic defeat or inspection damage"), S.Player->GetHealth(), 100.f);
	TestTrue(TEXT("Exit uses the same safe position"), Before.Equals(S.Player->GetActorLocation()));
	TestEqual(TEXT("Exit walking"), S.Player->GetCharacterMovement()->MovementMode.GetValue(), MOVE_Walking);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHidingUnseen, "FPS_Shooter.Hiding.UnseenAndBlockedExit", SoundFlags)
bool FHidingUnseen::RunTest(const FString& Parameters)
{
	FSoundTestWorld S;
	S.Player->SetActorLocation({800,0,200});
	S.Guard->SetActorRotation(FRotator(0,180,0));
	auto* Locker = S.Source({950,0,200});
	Locker->Tags.Add(TEXT("Mission.HidingSpot"));
	auto* Box = NewObject<UBoxComponent>(Locker);
	Locker->AddInstanceComponent(Box); Box->SetupAttachment(Locker->GetRootComponent());
	Box->SetBoxExtent({35,60,130}); Box->SetCollisionProfileName(TEXT("BlockAll")); Box->RegisterComponent();
	auto* AI = CastChecked<AStealthAIController>(S.Guard->GetController());
	S.Player->EnterHidingSpot(Locker);
	TestTrue(TEXT("Unobserved entry"), S.Player->IsHiding());
	TestNull(TEXT("No knowledge of unseen locker"), AI->GetRememberedHidingSpot());
	S.Player->Tick(.5f);
	AI->Tick(.2f);
	TestFalse(TEXT("Concealed player has no sight samples"), AI->IsPlayerVisible());
	auto* Blocker = S.Source(S.Player->GetActorLocation());
	auto* Block = NewObject<UBoxComponent>(Blocker);
	Blocker->AddInstanceComponent(Block); Block->SetupAttachment(Blocker->GetRootComponent());
	Block->SetBoxExtent({65,65,140}); Block->SetCollisionProfileName(TEXT("BlockAll")); Block->RegisterComponent();
	TestFalse(TEXT("Exit refuses overlap"), S.Player->ExitHidingSpot());
	TestTrue(TEXT("Blocked exit stays in cover"), S.Player->IsHiding());
	Blocker->Destroy();
	S.Player->RevealHidingSpot();
	TestFalse(TEXT("Inspection cannot leave invulnerable concealment"), S.Player->IsConcealed());
	TestTrue(TEXT("Exit succeeds once obstruction removed"), S.Player->ExitHidingSpot());
	S.Wall({870,0,200},{10,80,140});
	S.Player->EnterHidingSpot(Locker);
	TestFalse(TEXT("Cannot enter through a wall"), S.Player->IsHiding());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHidingTransition, "FPS_Shooter.Hiding.DuringEntryAndEmptyInspection", SoundFlags)
bool FHidingTransition::RunTest(const FString& Parameters)
{
	FSoundTestWorld S;
	S.Player->SetActorLocation({800,0,200});
	S.Guard->SetActorRotation(FRotator(0,180,0));
	auto* Locker = S.Source({950,0,200});
	Locker->Tags.Add(TEXT("Mission.HidingSpot"));
	auto* Box = NewObject<UBoxComponent>(Locker);
	Locker->AddInstanceComponent(Box); Box->SetupAttachment(Locker->GetRootComponent());
	Box->SetBoxExtent({35,60,130}); Box->SetCollisionProfileName(TEXT("BlockAll")); Box->RegisterComponent();
	auto* AI = CastChecked<AStealthAIController>(S.Guard->GetController());
	S.Player->EnterHidingSpot(Locker);
	TestNull(TEXT("Initially behind observer"),AI->GetRememberedHidingSpot());
	S.Guard->SetActorRotation(FRotator::ZeroRotator);
	AI->Tick(.1f);
	TestTrue(TEXT("Turning observer sees the entry transition"), AI->GetRememberedHidingSpot() == Locker);
	TestTrue(TEXT("Early E exit is allowed"), S.Player->ExitHidingSpot());
	S.Player->SetActorLocation({-2000,0,200});
	S.Guard->SetActorLocation({650,0,200});
	for (int I=0; I<20; ++I) { AI->Tick(.1f); }
	TestNull(TEXT("Empty locker inspection clears the object"),AI->GetRememberedHidingSpot());
	TestFalse(TEXT("Empty inspection does not confirm pursuit"),AI->HasActivePursuit());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEquipmentMaskTest, "FPS_Shooter.SoundEvents.Equipment.ListenerMaskAndRecovery", SoundFlags)
bool FEquipmentMaskTest::RunTest(const FString& Parameters)
{
	FSoundTestWorld Scene;
	auto* Hearing = Scene.Guard->HearingComponent.Get();
	auto* Panel = Scene.Spawn<AStealthEquipment>(FVector(300,500,200));
	Panel->Startup->SoundOffset = FVector(0,-400,0);
	auto* Emitter = Scene.Emitter(Scene.Source(FVector(0,0,200)));
	Scene.Guard->GetMesh()->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	auto Step = [&]()
	{
		Emitter->EmitSoundEvent(ESoundEventType::Footstep, .22f, 500.f, Scene.Player);
		return Hearing->LastReceivedSoundStrength;
	};
	const float Baseline = Step();
	TestTrue(TEXT("Direct quiet step reaches the guard"), FMath::IsNearlyEqual(Baseline, .1f));
	IStealthInteractable::Execute_Interact(Panel, Scene.Player);
	const auto Start = Panel->Startup->GetLastEmittedEvent();
	TestTrue(TEXT("Separate motor event with initiating player"), Panel->IsRunning()
		&& Start.Type == ESoundEventType::Interaction && Start.SourceOwner == Scene.Player
		&& Start.SourceActor == Panel && Start.SourceLocation.Equals(FVector(300,100,200)));
	const int32 Before = Hearing->HearingEventId;
	Step();
	TestEqual(TEXT("Below background does not enter memory"), Hearing->HearingEventId, Before);
	TestEqual(TEXT("Emission stays unchanged"), Emitter->GetLastEmittedEvent().EmittedStrength, .22f);
	TestEqual(TEXT("Earlier step and startup retained"), Hearing->GetRememberedSoundCount(), 2);
	for (int32 Tick = 0; Tick < 160; ++Tick) { Scene.World->Tick(LEVELTICK_All, .1f); }
	TestEqual(TEXT("Motor loop does not supply fresh evidence after search timeout"), Hearing->HearingEventId, Before);

	// Same signal, three listeners. Changing the emitter position cannot move the masking field.
	auto* Edge = Scene.Spawn<ASoundHearingNPC>({300,700,200});
	auto* Far = Scene.Spawn<ASoundHearingNPC>({300,1200,200});
	auto Sample = Scene.Event(ESoundEventType::Landing, .20f, FVector(300,100,200));
	for (auto* NPC : {Scene.Guard, Edge, Far})
	{
		NPC->HearingComponent->ClearSoundMemory();
		NPC->HearingComponent->HearSoundEvent(Sample);
	}
	const float NearStrength = Hearing->LastReceivedSoundStrength;
	const float EdgeStrength = Edge->HearingComponent->LastReceivedSoundStrength;
	TestTrue(TEXT("Partial masking falls off at the listener"), NearStrength > 0 && NearStrength < EdgeStrength
		&& EdgeStrength < Sample.Strength && Far->HearingComponent->LastReceivedSoundStrength == Sample.Strength);
	TestEqual(TEXT("Emitted metadata retained"), Hearing->LastHeardEvent.EmittedStrength, Sample.EmittedStrength);
	Scene.Wall({300,50,200}, {30,5,80});
	TestTrue(TEXT("A wall attenuates the background"), AStealthEquipment::NoiseAt(*Scene.Guard) < .04f);
	Hearing->ClearSoundMemory();
	TestTrue(TEXT("Screened listener can hear the same ray"), Step() > .06f);

	for (auto Type : {ESoundEventType::Gunshot, ESoundEventType::Door, ESoundEventType::Interaction,
		ESoundEventType::ThrownObject, ESoundEventType::Footstep, ESoundEventType::Landing})
	{
		Hearing->ClearSoundMemory();
		auto Loud = Scene.Event(Type, .95f, FVector::ZeroVector);
		Loud.Strength = .15f;
		Hearing->HearSoundEvent(Loud);
		TestEqual(TEXT("Priority cues and loud actions survive"), Hearing->LastReceivedSoundStrength, Loud.Strength);
	}
	IStealthInteractable::Execute_Interact(Panel, Scene.Player);
	TestFalse(TEXT("Equipment off"), Panel->IsRunning());
	TestTrue(TEXT("Stopping does not replay startup"), Panel->Startup->GetLastEmittedEvent().EventId == Start.EventId);
	TestEqual(TEXT("No residual masking"), AStealthEquipment::NoiseAt(*Scene.Guard), 0.f);
	Hearing->ClearSoundMemory();
	TestEqual(TEXT("Identical step restored immediately"), Step(), Baseline);
	IStealthInteractable::Execute_Interact(Panel, Scene.Player);
	TestTrue(TEXT("Restart generates a new identity"), Panel->Startup->GetLastEmittedEvent().EventId != Start.EventId);
	Panel->Destroy();
	TestEqual(TEXT("Removed motor leaves no background"), AStealthEquipment::NoiseAt(*Scene.Guard), 0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSoundMetadataTest, "FPS_Shooter.SoundEvents.RayMetadataAndLegacyAPI", SoundFlags)
bool FSoundMetadataTest::RunTest(const FString& Parameters)
{
	FSoundTestWorld Scene;
	// Isolate empty-space attenuation from the listener mesh acting as a reflecting obstacle.
	Scene.Guard->GetMesh()->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	AActor* Source = Scene.Source(FVector(0, 0, 200));
	Source->SetOwner(Scene.Player);
	USoundRayEmitterComponent* Emitter = Scene.Emitter(Source);
	for (ESoundEventType Type : { ESoundEventType::Footstep, ESoundEventType::Landing, ESoundEventType::Gunshot,
		ESoundEventType::ThrownObject, ESoundEventType::Door, ESoundEventType::Interaction })
	{
		Scene.Guard->HearingComponent->ClearSoundMemory();
		Emitter->EmitSoundEvent(Type);
		FNPCHearingStimulus Heard;
		if (!TestTrue(TEXT("Typed event reaches NPC through the existing ray"), Scene.Guard->HearingComponent->GetBestSound(Heard))) { continue; }
		TestEqual(TEXT("Event type arrives"), Heard.Event.Type, Type);
		TestTrue(TEXT("Identity shared with emitter"), Heard.Event.EventId == Emitter->GetLastEmittedEvent().EventId);
		TestTrue(TEXT("Source actor and responsible owner preserved"), Heard.Event.SourceActor == Source && Heard.Event.SourceOwner == Scene.Player);
		TestTrue(TEXT("Emission position preserved"), Heard.Event.SourceLocation.Equals(FVector(0, 0, 200)));
		TestTrue(TEXT("Direct sound localizes to source"), Heard.Location.Equals(Heard.Event.SourceLocation));
		TestTrue(TEXT("Arrival point remains on ray at listener"), Heard.Event.ArrivalLocation.Equals(Scene.Guard->GetActorLocation(), 0.1f));
		TestEqual(TEXT("Emission timestamp preserved"), Heard.Event.TimeSeconds, double(Scene.World->GetTimeSeconds()));
		TestTrue(TEXT("Distance attenuation preserved"), FMath::IsNearlyEqual(Heard.Strength, 0.88f, 0.001f));
	}
	Emitter->EmitSoundEvent(ESoundEventType::Gunshot, 1.6f, 3000);
	TestEqual(TEXT("Overrides do not change footstep volume"), Emitter->Volume, 1.0f);
	TestEqual(TEXT("Overrides do not change propagation distance"), Emitter->MaxDistance, 1000.0f);
	Scene.Guard->HearingComponent->ClearSoundMemory();
	Emitter->EmitFootstepSound();
	TestEqual(TEXT("Legacy emission remains a footstep"), Scene.Guard->HearingComponent->LastHeardEvent.Type, ESoundEventType::Footstep);
	Scene.Guard->HearingComponent->ClearSoundMemory();
	Scene.Guard->HearingComponent->HearSoundAtLocation(FVector(500, 0, 200), 0.5f);
	TestTrue(TEXT("Legacy hearing API remains functional"), Scene.Guard->HearingComponent->HasHeardSound());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSoundReflectionsTest, "FPS_Shooter.SoundEvents.ReflectionsAbsorptionAndOcclusion", SoundFlags)
bool FSoundReflectionsTest::RunTest(const FString& Parameters)
{
	FSoundTestWorld Scene;
	Scene.Guard->SetActorLocation(FVector(200, 800, 200));
	AActor* Source = Scene.Source(FVector(0, 0, 200)); Source->SetActorRotation(FRotator(0, 45, 0));
	USoundRayEmitterComponent* Emitter = Scene.Emitter(Source);
	Emitter->Volume = 1.2f; Emitter->MaxDistance = 1600; Emitter->WallAbsorption = 0.5f;
	Scene.Wall(FVector(510, 500, 200), FVector(10, 1500, 200));
	Emitter->EmitSoundEvent(ESoundEventType::ThrownObject);
	TestFalse(TEXT("Off-axis listener cannot hear without reflection"), Scene.Guard->HearingComponent->HasHeardSound());
	Emitter->MaxReflections = 1;
	Emitter->EmitSoundEvent(ESoundEventType::ThrownObject);
	FNPCHearingStimulus Heard;
	if (TestTrue(TEXT("Reflected ray reaches listener"), Scene.Guard->HearingComponent->GetBestSound(Heard)))
	{
		TestEqual(TEXT("Reflection count delivered"), Heard.Event.ReflectionCount, 1);
		TestTrue(TEXT("Original source position survives reflection"), Heard.Event.SourceLocation.Equals(Source->GetActorLocation()));
		TestTrue(TEXT("Reflected evidence localizes near reflecting wall"), Heard.Location.X > 490 && Heard.Location.Y > 490);
		TestTrue(TEXT("Wall absorption and distance attenuation preserved"), FMath::IsNearlyEqual(Heard.Strength, 0.2906f, 0.01f));
	}
	Scene.Guard->HearingComponent->ClearSoundMemory();
	Emitter->WallAbsorption = 1.0f;
	Emitter->EmitSoundEvent(ESoundEventType::ThrownObject);
	TestFalse(TEXT("Full absorption stops reflected sound"), Scene.Guard->HearingComponent->HasHeardSound());
	Emitter->WallAbsorption = 0.0f;
	Emitter->EmitSoundEvent(ESoundEventType::ThrownObject);
	TestTrue(TEXT("Less absorption yields stronger reflection"), Scene.Guard->HearingComponent->CurrentSoundStrength > 0.7f);
	Scene.Guard->HearingComponent->ClearSoundMemory();
	Scene.Guard->SetActorLocation(FVector(600, 500, 200)); Scene.Guard->HearingComponent->HearingRadius = 220;
	Emitter->EmitSoundEvent(ESoundEventType::Gunshot);
	TestFalse(TEXT("Hearing radius cannot leak through solid wall"), Scene.Guard->HearingComponent->HasHeardSound());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSoundTypedPriorityTest, "FPS_Shooter.SoundEvents.TypeStrengthAgeDistanceAndMemory", SoundFlags)
bool FSoundTypedPriorityTest::RunTest(const FString& Parameters)
{
	FSoundTestWorld Scene;
	UNPCHearingComponent* Hearing = Scene.Guard->HearingComponent;
	const FVector Position(500, 0, 200);
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Footstep, 0.8f, Position));
	FSoundRayEvent Gunshot = Scene.Event(ESoundEventType::Gunshot, 0.4f, Position);
	Hearing->HearSoundEvent(Gunshot);
	FNPCHearingStimulus Best;
	Hearing->GetBestSound(Best);
	TestEqual(TEXT("Quieter gunshot can outrank a louder footstep"), Best.Event.Type, ESoundEventType::Gunshot);
	TestEqual(TEXT("Different event types at same position are retained"), Hearing->GetRememberedSoundCount(), 2);
	Gunshot.Strength = 0.2f; Hearing->HearSoundEvent(Gunshot);
	TestEqual(TEXT("Weaker reflection does not add another event"), Hearing->GetRememberedSoundCount(), 2);
	Gunshot.Strength = 0.6f; Hearing->HearSoundEvent(Gunshot); Hearing->GetBestSound(Best);
	TestEqual(TEXT("Strongest arrival of one event wins"), Best.Strength, 0.6f);
	Hearing->ClearSoundMemory();
	FSoundRayEvent Far = Scene.Event(ESoundEventType::Gunshot, 0.6f, FVector(4000, 0, 200));
	Far.HeardLocation = Scene.Guard->GetActorLocation();
	Hearing->HearSoundEvent(Far);
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Gunshot, 0.5f, Position));
	Hearing->GetBestSound(Best);
	TestTrue(TEXT("Distance uses original source, not the nearby arrival segment"), Best.Event.SourceLocation.Equals(Position));
	Scene.Player->SetActorLocation(FVector(8000, 0, 200));
	TestTrue(TEXT("Evidence position does not follow a moving owner"), Best.Event.SourceLocation.Equals(Position));
	Hearing->ClearSoundMemory();
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Gunshot, 0.9f, Position, 6.0f));
	static_cast<UActorComponent*>(Hearing)->TickComponent(5.0f, LEVELTICK_All, nullptr);
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Footstep, 0.5f, Position));
	Hearing->GetBestSound(Best);
	TestEqual(TEXT("Fresh sound outranks aged gunshot"), Best.Event.Type, ESoundEventType::Footstep);
	Hearing->ClearSoundMemory();
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Door, 0.9f, Position, 1.0f));
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Interaction, 0.3f, Position, 60.0f));
	static_cast<UActorComponent*>(Hearing)->TickComponent(1.1f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("Each source keeps its own memory duration"), Hearing->GetRememberedSoundCount(), 1);
	Hearing->GetBestSound(Best);
	TestEqual(TEXT("Long-lived event survives short-lived source"), Best.Event.Type, ESoundEventType::Interaction);
	Hearing->ClearSoundMemory();
	AStealthAIController* AI = CastChecked<AStealthAIController>(Scene.Guard->GetController());
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Footstep, 0.5f, Position));
	AI->Tick(0.02f);
	const FVector ShotPosition(700, 700, 200);
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Gunshot, 0.4f, ShotPosition));
	AI->Tick(0.02f);
	TestTrue(TEXT("NPC redirects toward a more salient typed event"), AI->GetInvestigationLocation().Equals(ShotPosition));
	Hearing->HearSoundEvent(Scene.Event(ESoundEventType::Footstep, 0.75f, Position));
	AI->Tick(0.02f);
	TestTrue(TEXT("Current gunshot retains type weight during hysteresis comparison"), AI->GetInvestigationLocation().Equals(ShotPosition));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSoundGameplaySourcesTest, "FPS_Shooter.SoundEvents.LandingDoorsAndInteractions", SoundFlags)
bool FSoundGameplaySourcesTest::RunTest(const FString& Parameters)
{
	FSoundTestWorld Scene;
	Scene.Player->GetSoundEmitter()->EmitFootstepSound();
	TestTrue(TEXT("Possessed pawn footsteps identify the pawn rather than its controller"),
		Scene.Player->GetSoundEmitter()->GetLastEmittedEvent().SourceOwner == Scene.Player);
	const float FootstepVolume = Scene.Player->GetSoundEmitter()->Volume;
	const float FootstepDistance = Scene.Player->GetSoundEmitter()->MaxDistance;
	Scene.Player->GetCharacterMovement()->Velocity = FVector(0, 0, -350);
	Scene.Player->Landed(FHitResult());
	const FSoundRayEvent Soft = Scene.Player->GetSoundEmitter()->GetLastEmittedEvent();
	Scene.Player->GetCharacterMovement()->Velocity = FVector(0, 0, -950);
	Scene.Player->Landed(FHitResult());
	const FSoundRayEvent Hard = Scene.Player->GetSoundEmitter()->GetLastEmittedEvent();
	TestEqual(TEXT("Landing uses its event type"), Hard.Type, ESoundEventType::Landing);
	TestTrue(TEXT("Faster impact increases strength and range"), Hard.Strength > Soft.Strength && Hard.RayDistance > Soft.RayDistance);
	TestEqual(TEXT("Landing preserves footstep volume"), Scene.Player->GetSoundEmitter()->Volume, FootstepVolume);
	TestEqual(TEXT("Landing preserves footstep distance"), Scene.Player->GetSoundEmitter()->MaxDistance, FootstepDistance);
	TestNotNull(TEXT("Landing audio asset retained"), Scene.Player->GetLandingSound());
	Scene.Player->SetActorLocation(FVector(1000, 0, 200));
	Scene.Guard->FireDamage = 0.0f;
	TestTrue(TEXT("Guard can still fire"), Scene.Guard->FireWeaponAt(Scene.Player));
	TestEqual(TEXT("NPC gun uses Gunshot event"), Scene.Guard->SoundEmitter->GetLastEmittedEvent().Type, ESoundEventType::Gunshot);
	TestTrue(TEXT("NPC gunshot identifies its owner"), Scene.Guard->SoundEmitter->GetLastEmittedEvent().SourceOwner == Scene.Guard);
	AStealthDoor* Door = Scene.Spawn<AStealthDoor>(FVector(1500, 0, 0));
	FHitResult DoorHit;
	TestTrue(TEXT("Closed door blocks a visibility trace"), Scene.World->LineTraceSingleByChannel(DoorHit,
		FVector(1400, 50, 100), FVector(1600, 50, 100), ECC_Visibility) && DoorHit.GetActor() == Door);
	TestTrue(TEXT("Opening door changes state"), Door->SetOpen(true, Scene.Player));
	TestEqual(TEXT("Door movement emits Door event"), Door->SoundEmitter->GetLastEmittedEvent().Type, ESoundEventType::Door);
	TestTrue(TEXT("Door event identifies responsible actor"), Door->SoundEmitter->GetLastEmittedEvent().SourceOwner == Scene.Player);
	const FGuid OpeningId = Door->SoundEmitter->GetLastEmittedEvent().EventId;
	TestFalse(TEXT("Repeated open is not a second action"), Door->SetOpen(true, Scene.Player));
	TestTrue(TEXT("Repeated state does not duplicate sound"), Door->SoundEmitter->GetLastEmittedEvent().EventId == OpeningId);
	Door->Tick(0.7f);
	TestTrue(TEXT("Door leaf animates to the full swing angle"),
		FMath::IsNearlyEqual(FMath::Abs(Door->DoorMesh->GetRelativeRotation().Yaw), FMath::Abs(Door->OpenAngle)));
	TestFalse(TEXT("Open door clears the passage trace"), Scene.World->LineTraceSingleByChannel(DoorHit,
		FVector(1400, 50, 100), FVector(1600, 50, 100), ECC_Visibility));
	IStealthInteractable::Execute_Interact(Door, Scene.Player);
	TestFalse(TEXT("Existing interaction interface closes door"), Door->IsOpen());
	TestTrue(TEXT("Closing emits a fresh event"), Door->SoundEmitter->GetLastEmittedEvent().EventId != OpeningId);
	Door->Tick(0.7f);
	TestTrue(TEXT("Closing restores door collision across passage"), Scene.World->LineTraceSingleByChannel(DoorHit,
		FVector(1400, 50, 100), FVector(1600, 50, 100), ECC_Visibility) && DoorHit.GetActor() == Door);
	TestNotNull(TEXT("Door audio available and replaceable"), Door->SoundEmitter->DoorCloseAudio.Get());
	ANoiseMakerPickup* Pickup = Scene.Spawn<ANoiseMakerPickup>(FVector(100, 0, 200));
	USoundRayInteractionComponent* PickupSound = Pickup->FindComponentByClass<USoundRayInteractionComponent>();
	const int32 NoiseMakers = Scene.Player->GetNoiseMakerCount();
	IStealthInteractable::Execute_Interact(Pickup, Scene.Player);
	TestTrue(TEXT("Pickup still grants inventory"), Scene.Player->GetNoiseMakerCount() > NoiseMakers);
	TestEqual(TEXT("Successful pickup emits Interaction"), PickupSound->GetLastEmittedEvent().Type, ESoundEventType::Interaction);
	AStealthObjective* Objective = Scene.Spawn<AStealthObjective>(FVector(100, 0, 200));
	USoundRayInteractionComponent* ObjectiveSound = Objective->FindComponentByClass<USoundRayInteractionComponent>();
	IStealthInteractable::Execute_Interact(Objective, Scene.Player);
	TestTrue(TEXT("Intel interaction still succeeds"), Scene.Mission->HasObjective());
	TestEqual(TEXT("Successful intel interaction emits Interaction"), ObjectiveSound->GetLastEmittedEvent().Type, ESoundEventType::Interaction);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSoundDebugTest, "FPS_Shooter.SoundEvents.DebugOnlyByConsole", SoundFlags)
bool FSoundDebugTest::RunTest(const FString& Parameters)
{
	FSoundTestWorld Scene;
	IConsoleVariable* Debug = IConsoleManager::Get().FindConsoleVariable(TEXT("SoundRays.Debug"));
	if (!TestNotNull(TEXT("Debug console command registered"), Debug)) { return false; }
	const int32 Previous = Debug->GetInt();
	Debug->Set(0, ECVF_SetByConsole);
	AActor* Source = Scene.Source(FVector(0, 0, 200));
	USoundRayEmitterComponent* Emitter = Scene.Emitter(Source); Emitter->bDrawDebug = true;
	const auto LineCount = [&Scene]()
	{
		int32 Count = 0;
		for (ULineBatchComponent* Batcher : { Scene.World->LineBatcher.Get(), Scene.World->PersistentLineBatcher.Get(), Scene.World->ForegroundLineBatcher.Get() })
		{
			if (Batcher) { Count += Batcher->BatchedLines.Num(); }
		}
		return Count;
	};
	Emitter->EmitFootstepSound();
	TestEqual(TEXT("Legacy serialized debug flag cannot draw by itself"), LineCount(), 0);
	static_cast<AActor*>(Scene.Guard)->Tick(0.01f);
	TestFalse(TEXT("NPC debug label hidden by default"), Scene.Guard->SoundLabel->IsVisible());
	Debug->Set(1, ECVF_SetByConsole); Emitter->EmitFootstepSound();
	TestTrue(TEXT("Console enables ray drawing"), LineCount() > 0);
	static_cast<AActor*>(Scene.Guard)->Tick(0.01f);
	TestTrue(TEXT("Console also enables NPC hearing label"), Scene.Guard->SoundLabel->IsVisible());
	Debug->Set(0, ECVF_SetByConsole); const int32 Before = LineCount(); Emitter->EmitFootstepSound();
	TestEqual(TEXT("Disabling command stops new debug geometry"), LineCount(), Before);
	static_cast<AActor*>(Scene.Guard)->Tick(0.01f);
	TestFalse(TEXT("Disabling command hides labels"), Scene.Guard->SoundLabel->IsVisible());
	Debug->Set(Previous, ECVF_SetByConsole);
	return true;
}

#endif
