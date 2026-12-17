#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "EngineUtils.h"
#include "Engine/GameViewportClient.h"
#include "Slate/SceneViewport.h"
#include "UnrealClient.h"
#include "Misc/CommandLine.h"
#include "HAL/FileManager.h"
#include "GameFramework/PlayerInput.h"
#include "Misc/AutomationTest.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "SoundHearingNPC.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthDoor.h"
#include "StealthGameMode.h"
#include "Tests/AutomationCommon.h"

namespace
{
class FFacilityRoute final : public IAutomationLatentCommand
{
public:
	FFacilityRoute(FAutomationTestBase& InTest, const FString& InRoute) : Test(InTest), Route(InRoute)
	{
		if (Route == TEXT("Main"))
		{
			// Let Gate finish one circuit, then pass the lab doors while Courtyard is inside.
			Departure = 31.7f;
			Points = {{640,2300},{640,1700},{1390,1700},{2210,1700},{4500,1700},{4540,2150},{4540,2700},{4408,2712}};
			DoorNode = 4;
		}
		else if (Route == TEXT("Service"))
		{
			Points = {{400,2660},{400,3295},{1120,3295},{1470,3100},{1920,3100},{2250,3290},
				{3230,3290},{3780,3100},{4260,3100},{4520,3300},{4900,3300},{4900,2855},
				{4780,2855},{4530,2855},{4530,2712},{4408,2712}};
		}
		else if (Route == TEXT("Retreat"))
		{
			Departure = 5.1f;
			Points = {{640,2300},{640,1820},{640,2170},{610,2630},{1540,2630},{1540,2305},{1800,2305},{1830,2500}};
		}
		else if (Route == TEXT("Switch"))
		{
			// Approach A from the service hall, retreat through the same frame and re-enter.
			Points = {{400,2660},{400,3295},{1120,3295},{1470,3100},{1920,3100},{2250,3290},
				{2400,3290},{2400,2790},{2400,3150},{2400,2500},{3280,2500},{3280,2780},
				{3500,2780},{3500,2070},{4230,2070},{4230,2712},{4408,2712}};
		}
		else
		{
			Points = {{700,2630},{1540,2630},{1540,2305},{1800,2305},{1830,2500},{3280,2500},
				{3280,2780},{3500,2780},{3500,2070},{4230,2070},{4230,2712},{4408,2712}};
		}
	}

	~FFacilityRoute() override
	{
		if (ViewportClient.IsValid())
		{
			if (auto* VP = ViewportClient->GetGameViewport()) { VP->SetFixedViewportSize(0,0); }
		}
	}

	bool Update() override
	{
		if (FPlatformTime::Seconds() - Started > 150) { Test.AddError(TEXT("PIE route timeout")); return true; }
		UWorld* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		auto* PC = World->GetFirstPlayerController();
		auto* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		auto* Mission = World->GetAuthGameMode<AStealthGameMode>();
		if (!Player || !Mission) { return false; }
		const float Time = World->GetTimeSeconds();
		const FVector Here = Player->GetActorLocation();
		if (!bReady)
		{
			if (Time < 0.5f || UNavigationSystemV1::IsNavigationBeingBuiltOrLocked(World)) { return false; }
			if (!FParse::Param(FCommandLine::Get(), TEXT("nullrhi")) && World->GetGameViewport())
			{
				ViewportClient = World->GetGameViewport();
				if (auto* VP = ViewportClient->GetGameViewport()) { VP->SetFixedViewportSize(1280,720); }
			}
			Previous = Here;
			CaptureAfter = Departure + .28f;
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It) { Guards.Add(*It); }
			if (!Test.TestEqual(TEXT("All patrols present"), Guards.Num(), 5)) { return true; }
			for (TActorIterator<AStealthDoor> It(World); It; ++It)
			{
				if (FVector::Dist2D(It->GetActorLocation(), FVector(4394,1900,0)) < 10) { Door = *It; }
			}
			if (!Test.TestTrue(TEXT("Server entrance starts closed"), Door.IsValid() && !Door->IsOpen())) { return true; }
			if (Route == TEXT("Labs")) { CheckGeometry(*World, *Player); }
			Player->Crouch();
			bReady = true;
		}
		for (auto& Ref : Guards)
		{
			const auto* Guard = Ref.Get();
			const auto* AI = Guard ? Cast<AStealthAIController>(Guard->GetController()) : nullptr;
			if (!AI || !AI->IsActorTickEnabled() || Guard->IsDead())
			{
				Test.AddError(TEXT("Encounter requires five live controllers"));
				return true;
			}
			if (Route == TEXT("Retreat") && Guard->PatrolRouteName == TEXT("Gate"))
			{
				if (AI->GetAIState() == EStealthAIState::Chase) { bChased = true; }
				if (bChased && AI->GetAIState() == EStealthAIState::Search && !AI->IsPlayerVisible()) { bEscaped = true; }
			}
			if (AI->HasActivePursuit() && !Alerted.Contains(Guard->PatrolRouteName))
			{
				Alerted.Add(Guard->PatrolRouteName);
				Test.AddInfo(FString::Printf(TEXT("%s spotted player at %.2f, player %s, guard %s"),
					*Guard->PatrolRouteName.ToString(), Time, *Here.ToString(), *Guard->GetActorLocation().ToString()));
			}
		}
		Distance += FVector::Dist2D(Previous, Here);
		Previous = Here;
		if (Time > Departure + 65 || Player->GetHealth() <= 0)
		{
			Test.AddError(FString::Printf(TEXT("%s stopped at %s, node %d, t=%.2f"), *Route, *Here.ToString(), Node, Time));
			return true;
		}
		if (Time < Departure || Time < ResumeAt) { return false; }
		if (Node == Points.Num())
		{
			if (Route == TEXT("Retreat"))
			{
				if ((!bEscaped || Mission->IsPlayerPursued()) && Time < 60) { return false; }
				Test.TestTrue(TEXT("Gate lost the player after retreat through the airlock to the ward"),
					bChased && bEscaped && !Mission->IsActorProtected(Player) && Player->GetHealth() > 0);
				Test.TestFalse(TEXT("Confirmed search expires after breaking contact"), Mission->IsPlayerPursued());
				Test.TestEqual(TEXT("One pursuit during retreat"), Mission->GetMissionStats().DetectionEpisodes, 1);
				Test.AddInfo(FString::Printf(TEXT("Reached ward after pursuit at %.2fs with %.0f health"), Time, Player->GetHealth()));
				return true;
			}
			Use(*PC, *Player, FVector(4408,2844,100));
			Test.TestTrue(TEXT("E collects data in the server room"), Mission->HasObjective());
			Test.TestTrue(TEXT("No forced pursuit"), Alerted.IsEmpty());
			Test.TestEqual(TEXT("No distractions"), Player->GetNoiseMakerCount(), 3);
			Test.TestTrue(TEXT("No damage"), Player->GetHealth() == 100);
			Test.AddInfo(FString::Printf(TEXT("Route %s: %.2f m, terminal at %.2f s"), *Route, Distance / 100, Time));
			return true;
		}

		const FVector Goal(Points[Node], Here.Z);
		const FVector Delta = Goal - Here;
		PC->SetControlRotation(Delta.Rotation());
		if (Time >= CaptureAfter && Node != LastCapture && Delta.Size2D() > 120 && ViewportClient.IsValid() && !FScreenshotRequest::IsScreenshotRequested())
		{
			const FString Dir = FPaths::ProjectSavedDir() / TEXT("LaboratoryWork/Screenshots");
			IFileManager::Get().MakeDirectory(*Dir, true);
			FScreenshotRequest::RequestScreenshot(Dir / FString::Printf(TEXT("Route-%s-%02d.png"), *Route, Node), false, false);
			LastCapture = Node;
		}
		if (Delta.Size2D() > (Route == TEXT("Retreat") ? 24 : 10))
		{
			Player->AddMovementInput(Delta.GetSafeNormal2D());
			return false;
		}
		if (Route == TEXT("Retreat") && Node == 1)
		{
			if (!bChased) { return false; }
			Player->UnCrouch();
			PC->InputKey(FInputKeyParams(EKeys::LeftShift, IE_Pressed, 1));
		}
		if (Route == TEXT("Retreat") && Node == 3)
		{
			PC->InputKey(FInputKeyParams(EKeys::LeftShift, IE_Released, 0));
			Player->Crouch();
		}
		if (Route == TEXT("Main") && Node == 2) { Player->UnCrouch(); }
		if (Route == TEXT("Main") && Node == 3) { Player->Crouch(); }
		if (Route == TEXT("Labs") && Node == 1) { ResumeAt = Time + 7.0f; }
		if (Route == TEXT("Main") && Node == DoorNode + 1)
		{
			// Close only after clearing the swing radius and the character capsule.
			Test.TestTrue(TEXT("Clear of the swinging leaf"), FVector::Dist2D(Here, Door->GetActorLocation()) > 260);
			Use(*PC, *Player, Door->DoorMesh->GetComponentLocation());
			Test.TestFalse(TEXT("E closes the door behind the player"), Door->IsOpen());
			Player->Crouch();
		}
		if (Node == DoorNode)
		{
			Use(*PC, *Player, FVector(4500,1900,120));
			if (!Test.TestTrue(TEXT("E opens the steel door from the hall"), Door->IsOpen())) { return true; }
			Player->UnCrouch();
			ResumeAt = Time + Door->OpenDuration + .2f;
		}
		CaptureAfter = FMath::Max(Time, ResumeAt) + .28f;
		++Node;
		return false;
	}

private:
	static void Use(APlayerController& PC, AStealthCharacter& Player, FVector Target)
	{
		const auto* Camera = Player.FindComponentByClass<UCameraComponent>();
		PC.SetControlRotation((Target - Camera->GetComponentLocation()).Rotation());
		PC.InputKey(FInputKeyParams(EKeys::E, IE_Pressed, 1));
		PC.PlayerTick(.016f);
		PC.InputKey(FInputKeyParams(EKeys::E, IE_Released, 0));
		PC.PlayerTick(.016f);
	}

	void CheckGeometry(UWorld& World, AStealthCharacter& Player)
	{
		auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
		FCollisionQueryParams Query(SCENE_QUERY_STAT(InfiltrationRoutes), false, &Player);
		for (auto& Guard : Guards) { Query.AddIgnoredActor(Guard.Get()); }
		const auto Passage = [&](const TCHAR* Name, FVector A, FVector B)
		{
			for (int32 Direction = 0; Direction < 2; ++Direction)
			{
				FHitResult Hit;
				const bool Blocked = World.SweepSingleByChannel(Hit,A,B,FQuat::Identity,ECC_Pawn,FCollisionShape::MakeCapsule(46,96),Query);
				Test.TestFalse(FString::Printf(TEXT("%s blocked by %s"), Name, *GetNameSafe(Hit.GetActor())), Blocked);
				FNavLocation Start, End;
				const FVector Extent(40,40,130);
				const bool Valid = Nav && Nav->ProjectPointToNavigation(A,Start,Extent) && Nav->ProjectPointToNavigation(B,End,Extent);
				const auto* Path = Valid ? UNavigationSystemV1::FindPathToLocationSynchronously(&World,Start.Location,End.Location) : nullptr;
				Test.TestTrue(FString::Printf(TEXT("%s direct return on NavMesh"), Name),
					Path && Path->IsValid() && !Path->IsPartial() && Path->GetPathLength() < FVector::Dist(A,B)+60);
				Swap(A,B);
			}
		};
		Passage(TEXT("Airlock to ward"), {850,2630,100},{1500,2630,100});
		Passage(TEXT("Ward to A"), {1810,2500,100},{2250,2500,100});
		Passage(TEXT("A to B"), {2700,2500,100},{3260,2500,100});
		Passage(TEXT("B to server"), {3520,2070,100},{4230,2070,100});
		Passage(TEXT("Hall to ward"), {1400,1750,100},{1400,2030,100});
		Passage(TEXT("Hall to A"), {2500,1740,100},{2500,2200,100});
		Passage(TEXT("Hall to B"), {3400,1730,100},{3400,2160,100});
		Passage(TEXT("A to service"), {2400,2720,100},{2400,3240,100});
		Passage(TEXT("B to service"), {3600,2700,100},{3600,3260,100});
		Passage(TEXT("Service entrance"), {4900,3200,100},{4900,2850,100});
		for (const FVector Center : {FVector(880,3295,100), FVector(1700,3100,100), FVector(2840,3290,100),
			FVector(4030,3100,100), FVector(4700,3300,100)})
		{
			Passage(TEXT("Service bend"), Center - FVector(150,0,0), Center + FVector(150,0,0));
		}
		Query.bTraceComplex = true;
		Test.TestFalse(TEXT("Open main sightline"), World.LineTraceTestByChannel({640,1700,168},{4500,1700,168},ECC_Visibility,Query));
		for (double X : {880.,1700.,2840.,4030.,4700.})
		{
			FHitResult Hit;
			Test.TestTrue(TEXT("Opaque service cabinet"), World.LineTraceSingleByChannel(Hit,{X-260,3200,168},{X+260,3200,108},ECC_Visibility,Query)
				&& Hit.GetActor() && Hit.GetActor()->ActorHasTag(TEXT("Facility.ServiceCover")));
		}
		const auto CheckScreen = [&](FVector Center, FVector Direction)
		{
			const FVector Eye = Center - Direction * 230 + FVector(0,0,168);
			for (double Z : {32.,75.,107.})
			{
				FHitResult Hit;
				Test.TestTrue(TEXT("Partition screens crouch samples"), World.LineTraceSingleByChannel(Hit,Eye,Center + Direction * 75 + FVector(0,0,Z),ECC_Visibility,Query)
					&& Hit.GetActor() && Hit.GetActor()->ActorHasTag(TEXT("Facility.LabCover")));
			}
			Test.TestFalse(TEXT("Standing head clears divider"), World.LineTraceTestByChannel(Eye,Center + Direction * 75 + FVector(0,0,168),ECC_Visibility,Query));
		};
		CheckScreen({1690,2580,0}, FVector::ForwardVector);
		CheckScreen({2800,2365,0}, FVector::RightVector);
		CheckScreen({3400,2450,0}, FVector::ForwardVector);
	}

	FAutomationTestBase& Test;
	FString Route;
	TArray<FVector2D> Points;
	TArray<TWeakObjectPtr<ASoundHearingNPC>> Guards;
	TWeakObjectPtr<AStealthDoor> Door;
	TWeakObjectPtr<UGameViewportClient> ViewportClient;
	int32 LastCapture = INDEX_NONE;
	TSet<FName> Alerted;
	FVector Previous = FVector::ZeroVector;
	double Started = FPlatformTime::Seconds(), Distance = 0;
	float Departure = 1, ResumeAt = 0, CaptureAfter = 0;
	int32 Node = 0, DoorNode = INDEX_NONE;
	bool bReady = false, bChased = false, bEscaped = false;
};
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FFacilityRoutesPIE, "FPS_Shooter.Mission.RoutesPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FFacilityRoutesPIE::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	for (const FString Route : {FString(TEXT("Main")), FString(TEXT("Service")), FString(TEXT("Labs")),
		FString(TEXT("Switch")), FString(TEXT("Retreat"))})
	{
		Names.Add(Route);
		Commands.Add(Route);
	}
}

bool FFacilityRoutesPIE::RunTest(const FString& Route)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FFacilityRoute(*this,Route));
	return true;
}

#endif
