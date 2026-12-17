#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Animation/AnimSequence.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "NPCHearingComponent.h"
#include "SoundHearingNPC.h"
#include "SoundRayEmitterComponent.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthGameMode.h"
#include "StealthNPCAnimInstance.h"
#include "StealthPatrolPoint.h"
#include "StealthPlayerController.h"

namespace
{
	constexpr auto NPCFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	struct FNPCTestWorld
	{
		UWorld* World;
		AStealthGameMode* Mission;
		AStealthPlayerController* PC;
		AStealthCharacter* Player;
		ASoundHearingNPC* Guard;
		AStealthAIController* AI;
		FNPCTestWorld()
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
			Player = Spawn<AStealthCharacter>(FVector(0, 0, 200));
			PC->Possess(Player);
			Mission = World->GetAuthGameMode<AStealthGameMode>();
			World->BeginPlay();
			Player->GetCharacterMovement()->DisableMovement();
			Mission->Tick(0.01f);
			Player->SetActorLocation(FVector(-3000, 0, 200));
			Mission->Tick(0.01f);
			Guard = Spawn<ASoundHearingNPC>(FVector(0, 0, 200));
			Guard->GetCharacterMovement()->DisableMovement();
			AI = CastChecked<AStealthAIController>(Guard->GetController());
		}
		~FNPCTestWorld()
		{
			World->BeginTearingDown();
			World->EndPlay(EEndPlayReason::Quit);
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}
		template<typename T> T* Spawn(const FVector& Location)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			return World->SpawnActor<T>(T::StaticClass(), Location, FRotator::ZeroRotator, Params);
		}
		void CrouchPlayer()
		{
			UCharacterMovementComponent* Movement = Player->GetCharacterMovement();
			Movement->SetMovementMode(MOVE_Walking);
			Movement->Crouch();
		}
		void Advance(float Seconds)
		{
			for (float Elapsed = 0; Elapsed < Seconds - KINDA_SMALL_NUMBER; )
			{
				const float Step = FMath::Min(0.02f, Seconds - Elapsed);
				// Deterministic actor/component time for isolated worlds without an engine tick loop.
				if (!Guard->IsDead())
				{
					static_cast<UActorComponent*>(Guard->HearingComponent)->TickComponent(Step, LEVELTICK_All, nullptr);
					AI->Tick(Step);
				}
				static_cast<AActor*>(Guard)->Tick(Step);
				Elapsed += Step;
			}
		}
		AActor* Cover(const FVector& Location, const FVector& Extent)
		{
			AActor* Actor = Spawn<AActor>(Location);
			UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
			Actor->SetRootComponent(Box);
			Actor->AddInstanceComponent(Box);
			Box->SetBoxExtent(Extent);
			Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Box->SetCollisionResponseToAllChannels(ECR_Ignore);
			Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			Box->RegisterComponent();
			Box->SetWorldLocation(Location);
			return Actor;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCSecurityOrderTest, "FPS_Shooter.NPC.Hunted.SecurityOrder", NPCFlags)
bool FNPCSecurityOrderTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	const FVector Posts[] = {{240,80,200}, {500,160,200}};
	TestTrue(TEXT("Available patrol accepts a room assignment"), Scene.AI->StartSecuritySearch(Posts));
	TestFalse(TEXT("No duplicate order during the sweep"), Scene.AI->StartSecuritySearch(Posts));
	TestEqual(TEXT("Only prepared stops"), Scene.AI->GetSearchPointCount(), 2);
	TestFalse(TEXT("Security assignment is not pursuit"), Scene.Mission->IsPlayerPursued());
	Scene.Advance(2.5f);
	TestEqual(TEXT("Progress to the second post"), Scene.AI->GetCurrentSearchPoint(), Posts[1]);
	Scene.Advance(2.5f);
	TestEqual(TEXT("Bounded sweep resumes patrol"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	TestTrue(TEXT("Patrol available for a new assignment"), Scene.AI->StartSecuritySearch(Posts));
	const FVector Sound(-560,100,200);
	Scene.Guard->HearingComponent->HearSoundAtLocation(Sound, .9f);
	Scene.Advance(.1f);
	TestTrue(TEXT("Hearing interrupts security order"), !Scene.AI->IsSecuritySearch()
		&& Scene.AI->IsInvestigatingSound() && Scene.AI->GetInvestigationLocation().Equals(Sound));
	TestFalse(TEXT("An order cannot override the investigation"), Scene.AI->StartSecuritySearch(Posts));
	Scene.Player->SetActorLocation({250,0,200});
	Scene.Guard->SetActorRotation(FRotator::ZeroRotator);
	Scene.Advance(1.f);
	TestTrue(TEXT("Sight still confirms pursuit"), Scene.AI->HasActivePursuit());
	TestFalse(TEXT("A real chase cannot be cleared by a security order"), Scene.AI->StartSecuritySearch(Posts));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCBodyTest, "FPS_Shooter.NPC.Communication.Body", NPCFlags)
bool FNPCBodyTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	auto* Fallen = Scene.Spawn<ASoundHearingNPC>({650,0,200});
	auto* Partner = Scene.Spawn<ASoundHearingNPC>({0,540,200});
	auto* Support = CastChecked<AStealthAIController>(Partner->GetController());
	UGameplayStatics::ApplyDamage(Fallen, 1000.f, nullptr, nullptr, nullptr);
	TestTrue(TEXT("Neutralized guard has a stable body identity"), Fallen->IsDead() && Fallen->GetBodyId().IsValid());
	Scene.Guard->SetActorRotation(FRotator(0,100,0));
	Scene.Advance(.4f);
	TestFalse(TEXT("Body outside cone"), Scene.AI->HasCheckedBody(Fallen));
	Scene.Guard->SetActorRotation(FRotator::ZeroRotator);
	Scene.Guard->SetActorLocation({-700,0,200});
	Scene.Advance(.4f);
	TestFalse(TEXT("Body beyond range"), Scene.AI->HasCheckedBody(Fallen));
	Scene.Guard->SetActorLocation({0,0,200});
	auto* Wall = Scene.Cover({325,0,200},{12,120,150});
	Scene.Advance(.4f);
	TestFalse(TEXT("Opaque wall hides body"), Scene.AI->HasCheckedBody(Fallen));
	Wall->Destroy();
	Scene.Advance(.4f);
	TestTrue(TEXT("Observer remembers visible body"), Scene.AI->HasCheckedBody(Fallen));
	TestEqual(TEXT("Discovery alerts"), Scene.AI->GetAIState(), EStealthAIState::Suspicious);
	TestTrue(TEXT("Body reported once"), Support->GetLastReceivedReport().Kind == EGuardObservation::Body
		&& Support->GetLastReceivedReport().Id == Fallen->GetBodyId() && Support->HasCheckedBody(Fallen));
	Scene.Advance(.7f);
	TestEqual(TEXT("Observer investigates"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	TestEqual(TEXT("Body is the destination"), Scene.AI->GetInvestigationLocation(), Fallen->GetActorLocation());
	Scene.Advance(4.9f);
	TestEqual(TEXT("Local search"), Scene.AI->GetAIState(), EStealthAIState::Search);
	TestFalse(TEXT("No pursuit from body"), Scene.AI->HasActivePursuit());
	Scene.Advance(3.f);
	Scene.Guard->SetActorRotation(FRotator::ZeroRotator);
	Scene.Advance(1.f);
	TestEqual(TEXT("Checked body does not restart search"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCNoiseReportTest, "FPS_Shooter.NPC.Communication.Noise", NPCFlags)
bool FNPCNoiseReportTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	auto* Partner = Scene.Spawn<ASoundHearingNPC>({0,550,200});
	auto* Support = CastChecked<AStealthAIController>(Partner->GetController());
	auto* Third = Scene.Spawn<ASoundHearingNPC>({0,1140,200});
	auto* Distant = CastChecked<AStealthAIController>(Third->GetController());
	auto* Dead = Scene.Spawn<ASoundHearingNPC>({-250,0,200});
	UGameplayStatics::ApplyDamage(Dead,1000.f,nullptr,nullptr,nullptr);
	auto* Wall = Scene.Cover({0,270,200},{150,12,150});
	FSoundRayEvent Noise;
	Noise.EventId = FGuid::NewGuid();
	Noise.Type = ESoundEventType::ThrownObject;
	Noise.TimeSeconds = Scene.World->GetTimeSeconds() - .25;
	Noise.SourceOwner = Scene.Player;
	Noise.SourceLocation = {-820,0,200};
	Noise.HeardLocation = {-490,0,200};
	Noise.Strength = .45f;
	Noise.ReflectionCount = 1;
	Scene.Guard->HearingComponent->HearSoundEvent(Noise);
	Scene.AI->Tick(.01f);
	TestEqual(TEXT("Throw triggers investigation"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	TestFalse(TEXT("Call blocked by wall"), Support->GetLastReceivedReport().Id.IsValid());
	Wall->Destroy();
	Noise.EventId = FGuid::NewGuid();
	Noise.HeardLocation = {380,160,200};
	Noise.Strength = .9f;
	Scene.Guard->HearingComponent->HearSoundEvent(Noise);
	Partner->HearingComponent->HearSoundEvent(Noise);
	Scene.AI->Tick(.01f);
	Support->Tick(.01f);
	const FGuardReport& Report = Support->GetLastReceivedReport();
	TestTrue(TEXT("Single living partner receives typed evidence"), Report.Id == Noise.EventId
		&& Report.Kind == EGuardObservation::Noise && Report.SoundType == Noise.Type);
	TestEqual(TEXT("Original observation time"), Report.ObservedAt, Noise.TimeSeconds);
	TestEqual(TEXT("Apparent reflection, never emitter or player"), Report.Location, Noise.HeardLocation);
	TestEqual(TEXT("Reflections and indirect observation lower confidence"), Report.Confidence, .36f, 1.e-6f);
	TestEqual(TEXT("First guard follows the noise"), Scene.AI->GetInvestigationLocation(), Noise.HeardLocation);
	TestTrue(TEXT("Second covers another sector even when it also heard the throw"),
		Support->IsSupportingGuard() && !Support->GetInvestigationLocation().Equals(Report.Location));
	Support->Tick(2.6f);
	TestEqual(TEXT("Partner resumes route"), Support->GetAIState(), EStealthAIState::Patrol);
	TestFalse(TEXT("No relay to guard within partner range"), Distant->GetLastReceivedReport().Id.IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCLostReportTest, "FPS_Shooter.NPC.Communication.LastContact", NPCFlags)
bool FNPCLostReportTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	auto* Partner = Scene.Spawn<ASoundHearingNPC>({0,600,200});
	auto* Support = CastChecked<AStealthAIController>(Partner->GetController());
	const FVector LastSeen(420,0,200);
	Scene.Player->SetActorLocation(LastSeen);
	Scene.Advance(1.3f);
	TestEqual(TEXT("Observer has visual contact"), Scene.AI->GetAIState(), EStealthAIState::Chase);
	Scene.Player->SetActorLocation({-2500,0,200});
	Scene.Advance(2.4f);
	const FGuardReport& Report = Support->GetLastReceivedReport();
	TestTrue(TEXT("Lost contact report received"), Report.Id.IsValid() && Report.Kind == EGuardObservation::LostContact);
	TestEqual(TEXT("Frozen last sighting"), Report.Location, LastSeen);
	Scene.Player->SetActorLocation({-2900,300,200});
	Support->Tick(.1f);
	TestEqual(TEXT("No live tracking"), Report.Location, LastSeen);
	TestFalse(TEXT("Only direct observer has pursuit"), Support->HasActivePursuit());
	TestTrue(TEXT("Original pursuit search remains active"), Scene.AI->HasActivePursuit());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCPatrolInterruptTest, "FPS_Shooter.NPC.PatrolInterruption", NPCFlags)
bool FNPCPatrolInterruptTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	const FVector Location(0, 1000, 200);
	auto* Point = Scene.Spawn<AStealthPatrolPoint>(Location);
	Point->RouteName = Scene.Guard->PatrolRouteName;
	Point->StopBehavior = EPatrolStopBehavior::InspectEquipment;
	Point->WaitTime = 8.0f;
	Point->TurnSpeed = 75.0f;
	Point->LookTarget = Scene.Spawn<ATargetPoint>(Location + FVector(320,0,0));
	Scene.Guard = Scene.Spawn<ASoundHearingNPC>(Location);
	Scene.AI = CastChecked<AStealthAIController>(Scene.Guard->GetController());
	auto* Movement = Scene.Guard->GetCharacterMovement();
	Movement->DisableMovement();
	const double OriginalRate = Movement->RotationRate.Yaw;
	Scene.Advance(.1f);
	TestTrue(TEXT("Inspecting at a configured point"), Scene.AI->IsInspectingEquipment() && Movement->RotationRate.Yaw == 75);
	Scene.Guard->HearingComponent->HearSoundAtLocation(Location + FVector(0,450,0), .8f);
	Scene.Advance(.1f);
	TestEqual(TEXT("Sound interrupts inspection"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	TestTrue(TEXT("Patrol gaze released"), !Scene.AI->GetPatrolStop() && Movement->RotationRate.Yaw == OriginalRate);
	Scene.Advance(7.0f);
	TestTrue(TEXT("Resumed the interrupted stop"), Scene.AI->GetPatrolStop() == Point && Scene.AI->IsInspectingEquipment());
	Scene.Player->SetActorLocation(Location + FVector(500,0,0));
	Scene.Advance(1.4f);
	TestEqual(TEXT("Visual contact interrupts the stop"), Scene.AI->GetAIState(), EStealthAIState::Chase);
	TestTrue(TEXT("Pursuit uses normal rotation"), !Scene.AI->IsInspectingEquipment() && Movement->RotationRate.Yaw == OriginalRate);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCWeakSoundTest, "FPS_Shooter.NPC.WeakSoundSuspicionCycle", NPCFlags)
bool FNPCWeakSoundTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	TestEqual(TEXT("Initial Patrol"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	Scene.Guard->HearingComponent->HearSoundAtLocation(FVector(500, 200, 200), 0.08f);
	Scene.Advance(0.02f);
	TestEqual(TEXT("Patrol -> Suspicious on weak sound"), Scene.AI->GetAIState(), EStealthAIState::Suspicious);
	TestFalse(TEXT("Unconfirmed sound does not block extraction"), Scene.Mission->IsPlayerPursued());
	TestTrue(TEXT("Suspicion stops and turns toward sound"), Scene.Guard->GetVelocity().IsNearlyZero()
		&& Scene.Guard->GetCharacterMovement()->bUseControllerDesiredRotation);
	Scene.Advance(0.7f);
	TestEqual(TEXT("Suspicious -> Investigate after listening"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	Scene.Advance(5.05f);
	TestEqual(TEXT("Investigate -> Search on unreachable destination timeout"), Scene.AI->GetAIState(), EStealthAIState::Search);
	Scene.Advance(1.5f);
	TestEqual(TEXT("Search -> Patrol"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	Scene.Advance(2.0f);
	TestEqual(TEXT("Old sound cannot restart completed search"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	Scene.Player->SetActorLocation(FVector(-600, 0, 200));
	Scene.Player->GetSoundEmitter()->EmitSoundEvent(ESoundEventType::Footstep);
	Scene.Advance(0.02f);
	TestEqual(TEXT("An audible footstep triggers an investigation"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	Scene.Player->SetActorLocation(FVector(-1750, 0, 200));
	Scene.Player->GetSoundEmitter()->EmitSoundEvent(ESoundEventType::Gunshot, 1.85f, 3300.0f);
	Scene.Advance(0.02f);
	TestTrue(TEXT("A more distant gunshot takes priority over a footstep"),
		Scene.AI->GetInvestigationLocation().Equals(Scene.Player->GetActorLocation()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCSightModifiersTest, "FPS_Shooter.NPC.Sight.DistanceAngleAndMotion", NPCFlags)
bool FNPCSightModifiersTest::RunTest(const FString& Parameters)
{
	const auto Measure = [this](float Distance, float Angle = 0, float Speed = 0, bool bCrouch = false)
	{
		FNPCTestWorld Scene;
		Scene.Player->SetActorLocation(FVector(Distance, 0, 200));
		Scene.Guard->SetActorRotation(FRotator(0, Angle, 0));
		if (bCrouch)
		{
			Scene.CrouchPlayer();
			TestTrue(TEXT("Character actually crouched"), Scene.Player->bIsCrouched);
		}
		Scene.Player->GetCharacterMovement()->Velocity = FVector(0, Speed, 0);
		Scene.Advance(0.1f);
		return Scene.AI->GetDetectionLevel();
	};
	const float Front = Measure(600);
	const float Far = Measure(1700);
	const float Edge = Measure(600, 45);
	const float Walk = Measure(600, 0, 350);
	const float Run = Measure(600, 0, 650);
	const float Crouched = Measure(600, 0, 0, true);
	TestTrue(TEXT("Distance slows detection within range"), Far > 0 && Far < Front);
	TestEqual(TEXT("Beyond radius"), Measure(1900), 0.0f);
	TestTrue(TEXT("Peripheral detection is weaker than central"), Edge > 0 && Edge < Front);
	TestEqual(TEXT("Just outside the sight cone"), Measure(600, 50), 0.0f);
	TestTrue(TEXT("Faster horizontal movement raises visibility"), Front < Walk && Walk < Run && Run < 1.0f);
	TestTrue(TEXT("Crouching slows detection without cover"), Crouched > 0 && Crouched < Front);
	AddInfo(FString::Printf(TEXT("100 ms: front %.3f, far %.3f, edge %.3f, walk %.3f, run %.3f, crouch %.3f"),
		Front, Far, Edge, Walk, Run, Crouched));

	FNPCTestWorld Near;
	Near.Player->SetActorLocation(FVector(120, 0, 200));
	Near.Advance(0.1f);
	TestTrue(TEXT("Close sight is fast but still gradual"), Near.AI->GetDetectionLevel() > Front && !Near.AI->HasActivePursuit());
	Near.Advance(0.3f);
	TestEqual(TEXT("Close contact is confirmed within 400 ms"), Near.AI->GetAIState(), EStealthAIState::Chase);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCSightCoverTest, "FPS_Shooter.NPC.Sight.CapsuleAndCover", NPCFlags)
bool FNPCSightCoverTest::RunTest(const FString& Parameters)
{
	// With the wall halfway to the player, successive heights hide legs, chest and head.
	const auto Measure = [this](float WallTop, bool bCrouch = false)
	{
		FNPCTestWorld Scene;
		Scene.Player->SetActorLocation(FVector(600, 0, 200));
		if (bCrouch)
		{
			Scene.CrouchPlayer();
			TestTrue(TEXT("Crouch reduces capsule height and keeps feet planted"),
				Scene.Player->bIsCrouched && FMath::IsNearlyEqual(Scene.Player->GetActorLocation().Z
					- Scene.Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), 104.0, 0.1));
		}
		Scene.Cover(FVector(300, 0, WallTop * .5), FVector(5, 120, WallTop * .5));
		Scene.Advance(0.2f);
		TestEqual(TEXT("Sight and exposure agree"), Scene.AI->IsPlayerVisible(), Scene.AI->GetDetectionLevel() > 0);
		return Scene.AI->GetDetectionLevel();
	};
	const float Full = Measure(190);
	const float UpperBody = Measure(225);
	const float Head = Measure(255);
	TestTrue(TEXT("Three distinct exposure levels"), Full > UpperBody && UpperBody > Head && Head > 0.0f);
	TestEqual(TEXT("Solid cover blocks every sample"), Measure(300), 0.0f);
	TestTrue(TEXT("Standing head clears the partition"), Measure(243) > 0);
	TestEqual(TEXT("Crouched head stays below the same partition"), Measure(243, true), 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCSightMemoryTest, "FPS_Shooter.NPC.Sight.GlimpseAndDecay", NPCFlags)
bool FNPCSightMemoryTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	Scene.Player->SetActorLocation(FVector(600, 0, 200));
	Scene.Advance(0.04f);
	const float Glimpse = Scene.AI->GetDetectionLevel();
	TestTrue(TEXT("No minimum suspicion on first sight"), Glimpse > 0 && Glimpse < 0.12f);
	TestEqual(TEXT("A glimpse leaves patrol intact"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	AActor* Wall = Scene.Cover(FVector(300, 0, 200), FVector(30, 200, 200));
	Scene.Advance(0.08f);
	TestTrue(TEXT("Losing sight gradually reduces suspicion"), Scene.AI->GetDetectionLevel() > 0
		&& Scene.AI->GetDetectionLevel() < Glimpse && !Scene.AI->IsPlayerVisible());
	Scene.Advance(0.3f);
	TestEqual(TEXT("A short glimpse decays completely"), Scene.AI->GetDetectionLevel(), 0.0f);
	TestEqual(TEXT("No investigation for a subthreshold glimpse"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	Wall->SetActorEnableCollision(false);
	Scene.Advance(0.3f);
	const float Suspicion = Scene.AI->GetDetectionLevel();
	TestEqual(TEXT("Sustained sight raises suspicion"), Scene.AI->GetAIState(), EStealthAIState::Suspicious);
	TestFalse(TEXT("Unconfirmed visual contact permits extraction"), Scene.Mission->IsPlayerPursued());
	TestEqual(TEXT("HUD receives the partial level"), Scene.Mission->GetDetectionLevel(), Suspicion);
	Scene.Advance(0.2f);
	TestTrue(TEXT("Detection builds while suspicious"), Scene.AI->GetDetectionLevel() > Suspicion && !Scene.AI->HasActivePursuit());
	Scene.Advance(0.6f);
	TestEqual(TEXT("Sustained sight saturates the meter"), Scene.AI->GetDetectionLevel(), 1.0f);
	TestTrue(TEXT("Confirmed sight blocks extraction"), Scene.Mission->IsPlayerPursued());
	Wall->SetActorEnableCollision(true);
	Scene.Advance(0.4f);
	TestTrue(TEXT("Lost sight decays without immediately clearing pursuit"),
		Scene.AI->GetDetectionLevel() < 1.0f && Scene.Mission->IsPlayerPursued());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCPartialSightTest, "FPS_Shooter.NPC.PartialSightSuspicionCycle", NPCFlags)
bool FNPCPartialSightTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	Scene.Player->SetActorLocation(FVector(600, 0, 200));
	Scene.Cover(FVector(300, 0, 150), FVector(30, 150, 103));
	FHitResult Hit;
	FCollisionQueryParams SightParams(SCENE_QUERY_STAT(NPCTestSight), true, Scene.Guard);
	SightParams.AddIgnoredActor(Scene.Player);
	TestTrue(TEXT("Low body sample is occluded"), Scene.World->LineTraceSingleByChannel(Hit,
		FVector(0, 0, 270), FVector(600, 0, 175), ECC_Visibility, SightParams));
	TestFalse(TEXT("Head sample is exposed"), Scene.World->LineTraceSingleByChannel(Hit,
		FVector(0, 0, 270), FVector(600, 0, 260), ECC_Visibility, SightParams));
	Scene.Advance(0.6f);
	TestEqual(TEXT("Patrol -> Suspicious from partial visual exposure"), Scene.AI->GetAIState(), EStealthAIState::Suspicious);
	TestTrue(TEXT("Partial detection remains below confirmation"), Scene.AI->GetDetectionLevel() > 0.12f && Scene.AI->GetDetectionLevel() < 1.0f);
	const FVector Observed = Scene.AI->GetLastKnownPlayerLocation();
	Scene.Player->SetActorLocation(FVector(-3000, 0, 200));
	Scene.Advance(0.5f);
	TestEqual(TEXT("Lost glimpse -> Investigate"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	TestTrue(TEXT("Visual investigation uses observation, not hidden player"), Scene.AI->GetInvestigationLocation().Equals(Observed));
	Scene.Advance(5.05f);
	TestEqual(TEXT("Visual Investigate -> Search"), Scene.AI->GetAIState(), EStealthAIState::Search);
	Scene.Advance(1.5f);
	TestEqual(TEXT("Visual Search -> Patrol"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCSoundPriorityTest, "FPS_Shooter.NPC.SoundPriorityAndStrongSoundCycle", NPCFlags)
bool FNPCSoundPriorityTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	UNPCHearingComponent* Hearing = Scene.Guard->HearingComponent;
	Hearing->HearSoundAtLocation(FVector(1200, 0, 200), 0.9f);
	Hearing->HearSoundAtLocation(FVector(200, 200, 200), 0.3f);
	FNPCHearingStimulus Best;
	TestTrue(TEXT("Evidence retained"), Hearing->GetBestSound(Best));
	TestEqual(TEXT("Strength outweighs proximity for a much louder sound"), Best.Strength, 0.9f);
	Scene.Advance(0.02f);
	TestEqual(TEXT("Patrol -> Investigate for strong sound"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	Hearing->HearSoundAtLocation(FVector(400, 200, 200), 0.8f);
	Scene.Advance(0.02f);
	TestTrue(TEXT("Closer, slightly quieter sound wins by priority"), Scene.AI->GetInvestigationLocation().Equals(FVector(400, 200, 200)));
	const int32 BeforeReflections = Hearing->HearingEventId;
	for (int32 Index = 0; Index < 30; ++Index) { Hearing->HearSoundAtLocation(FVector(410, 200, 200), 0.4f); }
	TestEqual(TEXT("Nearby weaker reflected rays are coalesced"), Hearing->HearingEventId, BeforeReflections);
	Hearing->HearSoundAtLocation(FVector(-600, 0, 200), 0.05f);
	Scene.Advance(0.02f);
	TestTrue(TEXT("Weak distraction cannot steal a strong investigation"), Scene.AI->GetInvestigationLocation().Equals(FVector(400, 200, 200)));
	Scene.Advance(4.2f);
	Hearing->HearSoundAtLocation(FVector(200, -200, 200), 0.5f);
	Scene.Advance(0.02f);
	TestTrue(TEXT("Recent moderate sound outranks old loud evidence"), Scene.AI->GetInvestigationLocation().Equals(FVector(200, -200, 200)));
	Scene.Advance(5.05f);
	TestEqual(TEXT("Strong sound Investigate -> Search"), Scene.AI->GetAIState(), EStealthAIState::Search);
	Scene.Advance(1.5f);
	TestEqual(TEXT("Strong sound Search -> Patrol"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCBurstChaseTest, "FPS_Shooter.NPC.ChaseBurstsAndEscapeCycle", NPCFlags)
bool FNPCBurstChaseTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	Scene.Guard->FireDamage = 0.0f;
	Scene.Player->SetActorLocation(FVector(600, 0, 200));
	Scene.AI->Tick(0.016f);
	TestFalse(TEXT("One normal sight update cannot confirm a player"), Scene.AI->HasActivePursuit());
	for (int32 Step = 0; Step < 75 && !Scene.AI->HasActivePursuit(); ++Step) { Scene.Advance(0.02f); }
	TestEqual(TEXT("Continued exposure starts chase"), Scene.AI->GetAIState(), EStealthAIState::Chase);
	TestEqual(TEXT("No immediate fire at detection"), Scene.Guard->GetShotsFired(), 0);
	Scene.Guard->SetActorRotation(FRotator(0, 20, 0));
	Scene.AI->Tick(0.54f);
	TestEqual(TEXT("Reaction delay maintained"), Scene.Guard->GetShotsFired(), 0);
	Scene.AI->Tick(0.02f);
	TestEqual(TEXT("Guard must turn toward target before shooting"), Scene.Guard->GetShotsFired(), 0);
	Scene.Guard->SetActorRotation(FRotator::ZeroRotator);
	Scene.AI->Tick(0.01f);
	Scene.AI->Tick(0.17f);
	Scene.AI->Tick(0.17f);
	TestEqual(TEXT("Controlled burst contains three shots"), Scene.Guard->GetShotsFired(), 3);
	Scene.AI->Tick(0.7f);
	TestEqual(TEXT("Pause between bursts"), Scene.Guard->GetShotsFired(), 3);
	Scene.AI->Tick(0.36f);
	TestEqual(TEXT("Next burst starts after pause"), Scene.Guard->GetShotsFired(), 4);
	Scene.Cover(FVector(300, 0, 250), FVector(30, 200, 250));
	Scene.AI->Tick(0.2f);
	TestEqual(TEXT("Losing visibility cancels the remaining burst"), Scene.Guard->GetShotsFired(), 4);
	const FVector Observed = Scene.AI->GetLastKnownPlayerLocation();
	Scene.Player->SetActorLocation(FVector(5000, 0, 200));
	Scene.AI->Tick(2.3f);
	TestEqual(TEXT("Chase -> Search after lost sight delay"), Scene.AI->GetAIState(), EStealthAIState::Search);
	TestTrue(TEXT("Search origin is last observation"), Scene.AI->GetInvestigationLocation().Equals(Observed));
	TestTrue(TEXT("Confirmed Search blocks extraction"), Scene.Mission->IsPlayerPursued());
	Scene.AI->Tick(1.5f);
	TestEqual(TEXT("Chase search -> Patrol"), Scene.AI->GetAIState(), EStealthAIState::Patrol);
	TestFalse(TEXT("Pursuit clears after search"), Scene.Mission->IsPlayerPursued());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNPCCombatTest, "FPS_Shooter.NPC.SpreadDamageAnimationAndDeath", NPCFlags)
bool FNPCCombatTest::RunTest(const FString& Parameters)
{
	FNPCTestWorld Scene;
	Scene.Player->SetActorLocation(FVector(600, 0, 200));
	Scene.Player->GetMesh()->TickAnimation(0.0f, false);
	Scene.Player->GetMesh()->RefreshBoneTransforms();
	Scene.Guard->FireDamage = 0.0f;
	TestNotNull(TEXT("Native NPC animation graph active"), Cast<UStealthNPCAnimInstance>(Scene.Guard->GetMesh()->GetAnimInstance()));
	for (UAnimSequence* Clip : { Scene.Guard->GetIdleAnimation(), Scene.Guard->GetWalkAnimation(), Scene.Guard->GetRunAnimation(),
		Scene.Guard->GetFireAnimation(), Scene.Guard->GetHitAnimation(), Scene.Guard->GetDeathAnimation() })
	{
		if (TestNotNull(TEXT("Existing NPC animation available"), Clip))
		{
			TestEqual(TEXT("Animation uses Manny skeleton"), Clip->GetSkeleton(), Scene.Guard->GetMesh()->GetSkeletalMeshAsset()->GetSkeleton());
		}
	}
	FVector FirstDirection;
	bool bVaried = false;
	for (int32 Index = 0; Index < 20; ++Index)
	{
		TestTrue(TEXT("Alive guard fires"), Scene.Guard->FireWeaponAt(Scene.Player));
		const FVector Direction = Scene.Guard->GetLastShotDirection();
		if (Index == 0) { FirstDirection = Direction; }
		else { bVaried |= !Direction.Equals(FirstDirection, 0.00001f); }
		TestTrue(TEXT("Spread stays inside configured cone"), FVector::DotProduct(Direction, Scene.Guard->GetLastShotAimDirection())
			>= FMath::Cos(FMath::DegreesToRadians(Scene.Guard->FireSpreadDegrees)) - 0.00001f);
	}
	TestTrue(TEXT("Spread varies between shots"), bVaried);
	TestEqual(TEXT("Firing triggers recoil clip"), Scene.Guard->GetFireAnimationAge(), 0.0f);
	Scene.Guard->FireDamage = 14.0f;
	Scene.Guard->FireSpreadDegrees = 0.0f;
	Scene.Guard->FireWeaponAt(Scene.Player);
	TestTrue(TEXT("Unobstructed gunfire damages health"), Scene.Player->GetHealth() < 100.0f && Scene.Player->GetHealth() > 0.0f);
	AActor* CoverActor = Scene.Cover(FVector(300, 0, 250), FVector(30, 200, 250));
	const float HealthBehindCover = Scene.Player->GetHealth();
	Scene.Guard->FireWeaponAt(Scene.Player);
	TestEqual(TEXT("Muzzle trace respects cover"), Scene.Player->GetHealth(), HealthBehindCover);
	UGameplayStatics::ApplyDamage(Scene.Guard, -10, Scene.PC, Scene.Player, UDamageType::StaticClass());
	TestEqual(TEXT("Negative damage cannot heal"), Scene.Guard->GetHealth(), 100.0f);
	UGameplayStatics::ApplyDamage(Scene.Guard, 30, Scene.PC, Scene.Player, UDamageType::StaticClass());
	TestEqual(TEXT("Nonlethal damage consumes guard health"), Scene.Guard->GetHealth(), 70.0f);
	TestEqual(TEXT("Damage triggers hit clip"), Scene.Guard->GetHitAnimationAge(), 0.0f);
	TestEqual(TEXT("Unseen attacker triggers investigation"), Scene.AI->GetAIState(), EStealthAIState::Investigate);
	CoverActor->SetActorEnableCollision(false);
	UGameplayStatics::ApplyDamage(Scene.Guard, 1, Scene.PC, Scene.Player, UDamageType::StaticClass());
	TestTrue(TEXT("Damage from a visible player immediately confirms pursuit"), Scene.AI->HasActivePursuit());
	TestEqual(TEXT("Visible attacker confirms full detection"), Scene.AI->GetDetectionLevel(), 1.0f);
	UGameplayStatics::ApplyDamage(Scene.Guard, 1000, Scene.PC, Scene.Player, UDamageType::StaticClass());
	TestTrue(TEXT("Lethal damage enters death state"), Scene.Guard->IsDead());
	TestEqual(TEXT("Health clamps at zero"), Scene.Guard->GetHealth(), 0.0f);
	TestFalse(TEXT("Death leaves visible actor for animation"), Scene.Guard->IsActorBeingDestroyed());
	TestFalse(TEXT("Corpse does not block movement"), Scene.Guard->GetActorEnableCollision());
	TestNull(TEXT("Dead guard is unpossessed"), Scene.Guard->GetController());
	TestFalse(TEXT("Dead guard cannot retain pursuit"), Scene.AI->HasActivePursuit());
	TestFalse(TEXT("Dead guard cannot fire"), Scene.Guard->FireWeaponAt(Scene.Player));
	const int32 HeardBefore = Scene.Guard->HearingComponent->HearingEventId;
	Scene.Guard->HearingComponent->HearSoundAtLocation(Scene.Player->GetActorLocation(), 1.0f);
	TestEqual(TEXT("Dead guard ignores sound rays"), Scene.Guard->HearingComponent->HearingEventId, HeardBefore);
	Scene.Advance(0.3f);
	TestTrue(TEXT("Death clip advances while AI stopped"), Scene.Guard->GetDeathAnimationAge() >= 0.29f);
	const FTransform SpawnTransform(FVector(1500, 0, 200));
	ASoundHearingNPC* ToughGuard = Scene.World->SpawnActorDeferred<ASoundHearingNPC>(ASoundHearingNPC::StaticClass(),
		SpawnTransform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	ToughGuard->MaxHealth = 200.0f;
	ToughGuard->FinishSpawning(SpawnTransform);
	TestEqual(TEXT("Placed instance MaxHealth initializes at BeginPlay"), ToughGuard->GetHealth(), 200.0f);
	return true;
}

#endif
