#if WITH_DEV_AUTOMATION_TESTS

#include "ActiveSound.h"
#include "Audio.h"
#include "AudioDevice.h"
#include "AudioThread.h"
#include "Camera/CameraComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/TargetPoint.h"
#include "Slate/SceneViewport.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerInput.h"
#include "GameFramework/PlayerStart.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "NoiseMakerPickup.h"
#include "Sound/SoundBase.h"
#include "SoundHearingNPC.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthGameMode.h"
#include "StealthPatrolPoint.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"

namespace
{
class FAirlockCheck final : public IAutomationLatentCommand
{
public:
	explicit FAirlockCheck(FAutomationTestBase& InTest) : Test(InTest) {}

	bool Update() override
	{
		if (FPlatformTime::Seconds() - Started > 100)
		{
			Test.AddError(FString::Printf(TEXT("Airlock timeout, stage %d, patrol stops %d"), Stage, Stops));
			return true;
		}
		UWorld* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		APlayerController* PC = World->GetFirstPlayerController();
		auto* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		auto* Mission = World->GetAuthGameMode<AStealthGameMode>();
		if (!Player || !Mission) { return false; }
		const float Time = World->GetTimeSeconds();
		if (!Guard.IsValid())
		{
			if (!FindActors(*World, *Player)) { return true; }
			if (!FParse::Param(FCommandLine::Get(), TEXT("nullrhi")) && World->GetGameViewport())
			{
				ViewportClient = World->GetGameViewport();
				if (auto* Viewport = ViewportClient->GetGameViewport()) { Viewport->SetFixedViewportSize(1280, 720); }
			}
		}
		const FVector Eye = Player->FindComponentByClass<UCameraComponent>()->GetComponentLocation();
		if (Stage == 0)
		{
			const auto* AI = Cast<AStealthAIController>(Guard->GetController());
			if (!Mission->IsActorProtected(Player) || Mission->GetDetectionLevel() > 0 || Mission->IsPlayerPursued()
				|| !AI || AI->GetAIState() != EStealthAIState::Patrol || Player->GetHealth() < 100)
			{
				Test.AddError(TEXT("The live patrol or safe start was interrupted during observation"));
				return true;
			}
			if (Time >= .4f && !bCapturedStart) { Capture(TEXT("Arrival")); bCapturedStart = true; }
			if (Time >= .65f)
			{
				const FVector Delta = Watch - Player->GetActorLocation();
				if (Delta.Y < -20) { Player->AddMovementInput(Delta.GetSafeNormal2D()); }
				PC->SetControlRotation(FRotator(-3, -77, 0));
			}
			const FVector Position = Guard->GetActorLocation();
			const FVector Chest = Position + FVector(0, 0, 35);
			FCollisionQueryParams Query(SCENE_QUERY_STAT(AirlockView), true, Player);
			Query.AddIgnoredActor(Guard.Get());
			const bool bVisible = FVector::DotProduct((Chest - Eye).GetSafeNormal(), PC->GetControlRotation().Vector()) > .8
				&& !World->LineTraceTestByChannel(Eye, Chest, ECC_Visibility, Query);
			if (FirstSight < 0 && !bVisible) { Listen(*World, Time); }
			if (bVisible && FirstSight < 0)
			{
				FirstSight = Time;
				if (World->GetAudioDevice().IsValid())
				{
					Test.TestTrue(TEXT("Spatial Gate steps reach the mixer before visual contact"),
						FirstStep->Load() >= 0 && FirstStep->Load() + .25f < Time);
				}
				else { Test.AddInfo(TEXT("No audio device, mixer check skipped")); }
				Test.AddInfo(FString::Printf(TEXT("First Gate step %.2fs, first sight %.2fs"), FirstStep->Load(), Time));
			}
			const bool bAtWatch = FVector::Dist2D(Player->GetActorLocation(), Watch) < 35.0;
			if (bVisible && bAtWatch && Position.X > 555 && Position.X < 675 && !bCapturedGuard)
			{
				Capture(TEXT("Observation"));
				bCapturedGuard = true;
			}
			if (FirstSight > 0 && !bVisible) { bPassedOpening = true; }
			if (FVector::Dist2D(Position, Patrol[Stops % Patrol.Num()]) < 120 && Guard->GetVelocity().Size2D() < 10)
			{
				++Stops;
			}
			if (Stops <= Patrol.Num()) { return false; }
			Test.TestTrue(TEXT("Walked to cover, saw the guard and an opening in the patrol"),
				bAtWatch && bCapturedGuard && bPassedOpening);
			Test.AddInfo(FString::Printf(TEXT("Gate returned to its first stop at %.2fs. Watch distance from start %.0f cm"),
				Time, FVector::Dist2D(Player->GetActorLocation(), Mission->GetSafeZoneCenter())));
			CheckRoutes(*World, *Player);
			Player->Crouch();
			Next(Time);
			return false;
		}
		if (Time < ReadyAt || FScreenshotRequest::IsScreenshotRequested()) { return false; }
		switch (Stage)
		{
		case 1:
		{
			FCollisionQueryParams Query(SCENE_QUERY_STAT(AirlockCover), true, Player);
			Query.AddIgnoredActor(Guard.Get());
			FHitResult Hit;
			Test.TestTrue(TEXT("The partition screens the crouched observer from the returning patrol"),
				Player->bIsCrouched && World->LineTraceSingleByChannel(Hit, Eye,
					Guard->GetActorLocation() + FVector(0, 0, 64), ECC_Visibility, Query)
				&& Hit.GetActor() && Hit.GetActor()->ActorHasTag(TEXT("Airlock.Cover")));
			Capture(TEXT("Cover"));
			break;
		}
		case 2:
			Player->UnCrouch();
			break;
		case 3:
			PC->SetControlRotation((FVector(249,1918,213) - Eye).Rotation());
			break;
		case 4:
			Capture(TEXT("Directory"));
			break;
		case 5:
			PC->SetControlRotation(FRotator(0, 95, 0));
			break;
		case 6:
			Capture(TEXT("Service"));
			break;
		case 7:
			Aim(*PC, *Player, FVector(711, 2163, 98), MainSupply->GetActorLocation());
			break;
		case 8:
			Capture(TEXT("MainPickup"));
			break;
		case 9:
			Collect(*PC, *Player);
			break;
		case 10:
			Aim(*PC, *Player, FVector(456, 2886, 98), ServiceSupply->GetActorLocation());
			break;
		case 11:
			Collect(*PC, *Player);
			Test.TestFalse(TEXT("Both airlock distractions collected"), MainSupply.IsValid() || ServiceSupply.IsValid());
			return true;
		}
		Next(Time);
		return false;
	}

	~FAirlockCheck() override
	{
		if (ViewportClient.IsValid())
		{
			if (auto* Viewport = ViewportClient->GetGameViewport()) { Viewport->SetFixedViewportSize(0, 0); }
		}
	}

private:
	bool FindActors(UWorld& World, AStealthCharacter& Player)
	{
		bool bHasStart = false;
		for (TActorIterator<APlayerStart> It(&World); It; ++It)
		{
			bHasStart = true;
			Test.TestTrue(TEXT("Original airlock start is unchanged"), It->GetActorLocation().Equals(FVector(490,2510,98), 1)
				&& FMath::IsNearlyEqual(It->GetActorRotation().Yaw, -81.0, .1));
		}
		for (TActorIterator<ATargetPoint> It(&World); It; ++It)
		{
			if (It->ActorHasTag(TEXT("Airlock.Watch"))) { Watch = It->GetActorLocation(); }
		}
		for (TActorIterator<ASoundHearingNPC> It(&World); It; ++It)
		{
			if (It->PatrolRouteName == TEXT("Gate")) { Guard = *It; }
		}
		for (TActorIterator<AStealthPatrolPoint> It(&World); It; ++It)
		{
			if (It->RouteName == TEXT("Gate")) { Patrol.Add(It->Order, It->GetActorLocation()); }
		}
		for (TActorIterator<ANoiseMakerPickup> It(&World); It; ++It)
		{
			if (It->ActorHasTag(TEXT("Airlock.MainPickup"))) { MainSupply = *It; }
			if (It->ActorHasTag(TEXT("Airlock.ServicePickup"))) { ServiceSupply = *It; }
		}
		Test.TestTrue(TEXT("Player starts in the airlock"), bHasStart && FVector::Dist2D(Player.GetActorLocation(), FVector(490,2510,98)) < 5);
		return Test.TestTrue(TEXT("Both pickups, watch position, Gate guard and four stops exist"),
			MainSupply.IsValid() && ServiceSupply.IsValid() && !Watch.IsZero() && Guard.IsValid()
			&& Patrol.Num() == 4 && Patrol.Contains(0) && Patrol.Contains(1) && Patrol.Contains(2) && Patrol.Contains(3));
	}

	void Listen(UWorld& World, float Time)
	{
		const FAudioDeviceHandle Device = World.GetAudioDevice();
		if (!Device.IsValid() || FirstStep->Load() >= 0) { return; }
		FAudioThread::RunCommandOnAudioThread([Device, Time, Owner = Guard->GetUniqueID(), Step = FirstStep]()
		{
			if (Step->Load() >= 0) { return; }
			for (const FActiveSound* Sound : Device->GetActiveSounds())
			{
				if (!Sound->bLocationDefined || Sound->GetOwnerID() != Owner || !Sound->GetSound()
					|| !Sound->GetSound()->GetName().StartsWith(TEXT("LaboratoryStep"))) { continue; }
				for (const auto& Wave : Sound->GetWaveInstances())
				{
					if (Wave.Value && Wave.Value->GetVolumeWithDistanceAndOcclusionAttenuation() > 0.02f)
					{
						Step->Store(Time);
						return;
					}
				}
			}
		});
	}

	void CheckRoutes(UWorld& World, AStealthCharacter& Player)
	{
		const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(AirlockClearance), false, &Player);
		const auto Sweep = [&](FVector A, FVector B)
		{
			return World.SweepTestByChannel(A, B, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(42,96), Query);
		};
		Test.TestTrue(TEXT("Counter has physical collision"), Sweep({470,2210,100}, {470,2010,100}));
		Test.TestFalse(TEXT("Clear lane past counter and main door"), Sweep({630,2320,100}, {630,1800,100}));
		Test.TestFalse(TEXT("Clear lane to technical passage"), Sweep({400,2620,100}, {400,3130,100}));
		for (const FVector End : {FVector(850, 1700, 5), FVector(600, 3200, 5)})
		{
			FNavLocation A, B;
			const FVector Extent(55,55,150);
			const bool bFound = Nav && Nav->ProjectPointToNavigation(Watch, A, Extent) && Nav->ProjectPointToNavigation(End, B, Extent);
			const UNavigationPath* Path = bFound ? UNavigationSystemV1::FindPathToLocationSynchronously(&World, A.Location, B.Location) : nullptr;
			Test.TestTrue(FString::Printf(TEXT("Complete route from observation to %s"), *End.ToString()),
				Path && Path->IsValid() && !Path->IsPartial());
		}
	}

	static void Aim(APlayerController& PC, AStealthCharacter& Player, FVector From, FVector To)
	{
		Player.SetActorLocation(From);
		PC.SetControlRotation((To - Player.FindComponentByClass<UCameraComponent>()->GetComponentLocation()).Rotation());
	}

	void Collect(APlayerController& PC, AStealthCharacter& Player)
	{
		const int32 Before = Player.GetNoiseMakerCount();
		PC.InputKey(FInputKeyParams(EKeys::E, IE_Pressed, 1.0f));
		PC.PlayerTick(.016f);
		PC.InputKey(FInputKeyParams(EKeys::E, IE_Released, 0.0f));
		PC.PlayerTick(.016f);
		Test.TestEqual(TEXT("E collects a distraction"), Player.GetNoiseMakerCount(), Before + 1);
	}

	void Next(float Time) { ++Stage; ReadyAt = Time + .45f; }

	static void Capture(const TCHAR* Name)
	{
		if (FParse::Param(FCommandLine::Get(), TEXT("nullrhi"))) { return; }
		const FString Dir = FPaths::ProjectSavedDir() / TEXT("Airlock");
		IFileManager::Get().MakeDirectory(*Dir, true);
		FScreenshotRequest::RequestScreenshot(Dir / FString(Name) + TEXT(".png"), false, false);
	}

	FAutomationTestBase& Test;
	TWeakObjectPtr<UGameViewportClient> ViewportClient;
	TWeakObjectPtr<ASoundHearingNPC> Guard;
	TWeakObjectPtr<ANoiseMakerPickup> MainSupply, ServiceSupply;
	TMap<int32, FVector> Patrol;
	FVector Watch = FVector::ZeroVector;
	TSharedRef<TAtomic<float>, ESPMode::ThreadSafe> FirstStep = MakeShared<TAtomic<float>, ESPMode::ThreadSafe>(-1.f);
	double Started = FPlatformTime::Seconds();
	float FirstSight = -1, ReadyAt = 0;
	int32 Stage = 0, Stops = 0;
	bool bCapturedStart = false, bCapturedGuard = false, bPassedOpening = false;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAirlockPIETest, "FPS_Shooter.Mission.AirlockPatrolPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAirlockPIETest::RunTest(const FString& Parameters)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FAirlockCheck(*this));
	return true;
}

#endif
