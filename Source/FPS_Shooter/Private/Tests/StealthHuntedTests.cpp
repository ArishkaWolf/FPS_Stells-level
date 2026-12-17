#if WITH_DEV_AUTOMATION_TESTS

#include "ActiveSound.h"
#include "AudioDevice.h"
#include "AudioThread.h"
#include "Camera/CameraComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/DamageEvents.h"
#include "Engine/GameViewportClient.h"
#include "Engine/PointLight.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerInput.h"
#include "Misc/AutomationTest.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "Slate/SceneViewport.h"
#include "Sound/SoundBase.h"
#include "SoundHearingNPC.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthDoor.h"
#include "StealthExitZone.h"
#include "StealthGameMode.h"
#include "StealthObjective.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"

namespace
{
class FHuntedPlay : public IAutomationLatentCommand
{
public:
	FHuntedPlay(FAutomationTestBase& InTest, int32 Count) : Test(InTest), Survivors(Count) {}

	bool Update() override
	{
		if (FPlatformTime::Seconds() - Start > 120.) { Test.AddError(TEXT("Hunted PIE timeout")); return true; }
		UWorld* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()
			|| World->GetTimeSeconds() < 1.f || UNavigationSystemV1::IsNavigationBeingBuiltOrLocked(World)) { return false; }
		auto* PC = World->GetFirstPlayerController();
		auto* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		auto* Mission = World->GetAuthGameMode<AStealthLaboratoryGameMode>();
		if (!Player || !Mission) { return false; }
		const double Now = World->GetTimeSeconds();
		if (Phase == 6)
		{
			if (PreviousWorld.Get() == World) { return false; }
			Test.TestTrue(TEXT("Restart clears alert, archive and lights"), !Mission->IsHuntedActive()
				&& !Mission->CanExtract() && CountLights(*World) == 0);
			return true;
		}
		if (Phase == 0)
		{
			if (auto* VC = World->GetGameViewport(); VC && VC->GetGameViewport())
			{
				VC->GetGameViewport()->SetFixedViewportSize(1280,720);
			}
			Mission->SetDifficulty(Survivors == 5 ? EStealthDifficulty::Veteran
				: Survivors == 1 ? EStealthDifficulty::Private : EStealthDifficulty::Recruit);
			for (TActorIterator<AStealthOperationsTerminal> It(World); It; ++It)
			{
				if (It->bVerifiesArchive) { Archive = *It; }
			}
			for (TActorIterator<AStealthDoor> It(World); It; ++It)
			{
				if (It->bRequiresKeycard) { Door = *It; }
				if (FVector::Dist2D(It->GetActorLocation(), {4394,1900,0}) < 10.) { Server = *It; }
			}
			for (TActorIterator<AStealthExitZone> It(World); It; ++It) { Exit = *It; }
			if (!Test.TestTrue(TEXT("ResearchFacility fixtures"), Door.IsValid() && Server.IsValid()
				&& Archive.IsValid() && Exit.IsValid())) { return true; }
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It)
			{
				if (Survivors == 5 || (Survivors == 1 && It->PatrolRouteName == TEXT("South"))) { continue; }
				It->TakeDamage(1000.f, FDamageEvent(), nullptr, nullptr);
				It->Destroy(); // Isolate the alert from independent corpse discoveries.
			}
			Player->SetActorLocation({5820,1640,98});
			PC->SetControlRotation((Archive->GetActorLocation() - Player->FindComponentByClass<UCameraComponent>()->GetComponentLocation()).Rotation());
			Mission->Tick(.01f);
			Test.TestFalse(TEXT("Premature verification rejected"), Mission->VerifyArchive(Player));
			Test.TestFalse(TEXT("No alert after rejected action"), Mission->IsHuntedActive());
			Test.TestTrue(TEXT("Complete prerequisite steps"), Mission->CollectObjective(Player)
				&& Mission->CollectKeycard(Player) && Mission->UploadData(Player));
			Ready = Now + .35;
			++Phase;
			return false;
		}
		if (Now < Ready) { return false; }
		if (Phase == 1)
		{
			Test.TestEqual(TEXT("Target the real terminal"), Player->GetInteractionPrompt().ToString(),
				FString(TEXT("Сверить данные с резервным архивом")));
			PC->InputKey(FInputKeyParams(EKeys::E,IE_Pressed,1)); PC->PlayerTick(.016f);
			PC->InputKey(FInputKeyParams(EKeys::E,IE_Released,0)); PC->PlayerTick(.016f);
			if (!Test.TestTrue(TEXT("E starts Hunted and unlocks extraction"), Mission->IsHuntedActive()
				&& Mission->IsSecurityAnnouncementActive() && Mission->CanExtract())) { return true; }
			AlertAt = Now;
			Test.TestFalse(TEXT("Verify cannot repeat"), Mission->VerifyArchive(Player));
			Archive->Interact_Implementation(Player);
			Test.TestEqual(TEXT("Only one set of lamps"), CountLights(*World), 4);
			Ready = Now + .9;
			++Phase;
			return false;
		}
		const double Age = Now - AlertAt;
		if (Phase == 2)
		{
			Test.TestEqual(TEXT("Only archive patrol initially diverted"), CheckSearches(*World), Survivors == 5 ? 1 : 0);
			Test.TestEqual(TEXT("Emergency lighting active"), CountLights(*World, true), 4);
			if (Survivors == 5) { Capture(TEXT("Announcement")); }
			const auto Device = World->GetAudioDevice();
			if (Device.IsValid())
			{
				FAudioThread::RunCommandOnAudioThread([Device, Count=Announcements]()
				{
					for (const FActiveSound* Sound : Device->GetActiveSounds())
					{
						if (Sound->GetSound() && Sound->GetSound()->GetName() == TEXT("ArchiveAlert")) { ++(*Count); }
					}
				});
			}
			Ready = AlertAt + 5.85;
			++Phase;
			return false;
		}
		if (Phase == 3)
		{
			if (World->GetAudioDevice().IsValid()) { Test.TestEqual(TEXT("Single announcement on mixer"), Announcements->Load(), 1); }
			const int32 Assigned = CheckSearches(*World);
			Test.TestEqual(TEXT("Security search is not a detection"), Mission->GetMissionStats().DetectionEpisodes, 0);
			Test.TestEqual(TEXT("Security search is not suspicion"), Mission->GetMissionStats().VisualSuspicions, 0);
			Test.TestTrue(TEXT("Delayed search scales with living patrols"), Survivors == 5
				? Assigned >= 2 && Assigned <= 3 : Assigned == Survivors);
			Test.TestTrue(TEXT("Facility alarm does not expose the player"), !Mission->IsPlayerPursued()
				&& Mission->GetDetectionLevel() == 0.f && Mission->GetMissionStage() == EStealthMissionStage::Extraction);
			if (Survivors != 1)
			{
				PC->SetControlRotation(FRotator(0,180,0));
				Test.TestTrue(TEXT("Archive door remains operable"), Door->SetOpen(true, Player));
				Test.TestTrue(TEXT("Server access remains operable"), Server->SetOpen(true, Player));
			}
			if (Survivors == 1)
			{
				if (!Test.TestTrue(TEXT("One searcher"), Responder.IsValid())) { return true; }
				auto* Guard = CastChecked<ASoundHearingNPC>(Responder->GetPawn());
				Guard->FireDamage = 0.f;
				Guard->SetActorLocationAndRotation({5530,1640,98}, FRotator::ZeroRotator);
				Responder->Tick(1.f);
				Test.TestTrue(TEXT("Real sight overrides order"), Responder->IsPlayerVisible()
					&& Responder->HasActivePursuit() && !Responder->IsSecuritySearch());
				Test.TestFalse(TEXT("Actual chase prevents extraction"), Mission->TryCompleteMission(Player));
				Test.TestEqual(TEXT("Sight during Hunted counts"), Mission->GetMissionStats().DetectionEpisodes, 1);
				Test.TestFalse(TEXT("No orders during chase"), Responder->CanTakeSecurityOrder());
				Guard->SetActorLocation({2670,1310,98});
			}
			Ready = Now + 1.;
			++Phase;
			return false;
		}
		if (Phase == 4 && Survivors == 5)
		{
			Capture(TEXT("Junction"));
			CheckPath(*World, Player->GetActorLocation(), {4980,1700,4});
			CheckPath(*World, {4980,1700,4}, {3500,1700,4});
			CheckPath(*World, {4980,1700,4}, {4540,2270,4});
			CheckPath(*World, {4540,2270,4}, {4900,3300,4});
			CheckPath(*World, {3500,1700,4}, Exit->GetActorLocation());
			// A complete path might use a detour. Sweep the actual fork as well,
			// including the moving door leaves and the live patrols.
			const FCollisionQueryParams Query(SCENE_QUERY_STAT(HuntedFork), false, Player);
			const auto Passage = [&](const TCHAR* Name, FVector From, FVector To)
			{
				FHitResult Hit;
				const bool Blocked = World->SweepSingleByChannel(Hit, From, To, FQuat::Identity, ECC_Pawn,
					FCollisionShape::MakeCapsule(46,96), Query);
				if (Blocked)
				{
					Test.AddError(FString::Printf(TEXT("%s blocked by %s at %s (normal %s)"), Name,
						*(Hit.GetActor() ? Hit.GetActor()->GetActorNameOrLabel() : FString(TEXT("Unknown"))), *Hit.ImpactPoint.ToString(), *Hit.ImpactNormal.ToString()));
				}
			};
			// Same floor clearance and 4 cm radius margin as RoutesPIE.
			Passage(TEXT("Archive door"), {5450,1700,100}, {4500,1700,100});
			Passage(TEXT("West along main corridor"), {4500,1700,100}, {3900,1700,100});
			Passage(TEXT("Server entrance"), {4500,1700,100}, {4540,1990,100});
			Passage(TEXT("Aisle beside equipment"), {4540,1990,100}, {4540,2270,100});
			Test.TestTrue(TEXT("Real choice of exits while alert remains active"), Mission->IsHuntedActive() && !Mission->IsPlayerPursued());
			Ready = Now + .25;
			++Phase;
			return false;
		}
		if (Survivors != 5)
		{
			if (Survivors == 0)
			{
				// Traverse both branches with CharacterMovement, including the 2.4 cm
				// raised floor arrows. A horizontal sweep alone cannot model stepping.
				static const FVector2D Goals[] = {{5400,1700}, {4500,1700}, {3900,1700},
					{4500,1700}, {4540,1990}, {4540,2270}};
				if (Node < UE_ARRAY_COUNT(Goals))
				{
					const FVector2D Delta = Goals[Node] - FVector2D(Player->GetActorLocation());
					if (Age > 22.)
					{
						Test.AddError(FString::Printf(TEXT("Blocked on retreat to %s at %s"),
							*Goals[Node].ToString(), *Player->GetActorLocation().ToString()));
						return true;
					}
					if (Delta.Size() <= 16.) { ++Node; return false; }
					const FVector Direction(Delta.GetSafeNormal(),0.);
					PC->SetControlRotation(Direction.Rotation());
					Player->AddMovementInput(Direction);
					return false;
				}
			}
			if (Age < 22.5) { return false; }
			Test.TestTrue(TEXT("Lights and alert expire"), !Mission->IsHuntedActive() && !Mission->IsSecurityAnnouncementActive()
				&& CountLights(*World) == 0);
			if (Survivors == 1)
			{
				Test.TestFalse(TEXT("Lost contact eventually clears pursuit"), Mission->IsPlayerPursued());
			}
			int32 Alive = 0;
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It) { if (!It->IsDead()) { ++Alive; } }
			Test.TestEqual(TEXT("No unbudgeted reinforcements"), Alive, Survivors);
		}
		Player->SetActorLocation(Exit->GetActorLocation());
		Player->UpdateOverlaps();
		Exit->Tick(.1f);
		if (!Test.TestEqual(TEXT("Live extraction zone grants victory"), Mission->GetMissionState(), EStealthMissionState::Won)) { return true; }
		Test.TestTrue(TEXT("Victory removes alert"), !Mission->IsHuntedActive() && CountLights(*World) == 0);
		if (Survivors != 5) { return true; }
		PreviousWorld = World;
		Phase = 6;
		Mission->RestartMission();
		return false;
	}

private:
	static int32 CountLights(UWorld& World, bool bLit = false)
	{
		int32 Count = 0;
		for (TActorIterator<APointLight> It(&World); It; ++It)
		{
			if (It->ActorHasTag(TEXT("Mission.HuntedLight")) && (!bLit || It->GetLightComponent()->Intensity > 0)) { ++Count; }
		}
		return Count;
	}

	void CheckPath(UWorld& World, FVector From, FVector To)
	{
		const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
		FNavLocation A, B;
		const FVector Extent(75,75,170);
		const bool bValid = Nav && Nav->ProjectPointToNavigation(From,A,Extent) && Nav->ProjectPointToNavigation(To,B,Extent);
		const auto* Path = bValid ? UNavigationSystemV1::FindPathToLocationSynchronously(&World,A.Location,B.Location) : nullptr;
		Test.TestTrue(FString::Printf(TEXT("Complete nav path %s -> %s"), *From.ToString(), *To.ToString()),
			Path && Path->IsValid() && !Path->IsPartial());
	}

	int32 CheckSearches(UWorld& World)
	{
		TArray<FVector> Orders;
		for (TActorIterator<AStealthAIController> It(&World); It; ++It)
		{
			if (!It->IsSecuritySearch()) { continue; }
			Responder = *It;
			const FVector Target = It->GetInvestigationLocation();
			Test.TestTrue(TEXT("Bounded local search without player memory"), It->GetAIState() == EStealthAIState::Search
				&& !It->HasActivePursuit() && It->GetLastKnownPlayerLocation().IsZero() && It->GetSearchPointCount() >= 3);
			Test.TestTrue(TEXT("No assigned post at the exit or archive"), Target.X > 1500 && Target.X < 4900);
			Test.TestFalse(TEXT("Independent sectors"), Orders.Contains(Target));
			Orders.Add(Target);
			CheckPath(World, It->GetPawn()->GetActorLocation(), It->GetCurrentSearchPoint());
		}
		return Orders.Num();
	}

	static void Capture(const TCHAR* Name)
	{
		if (FApp::CanEverRender())
		{
			FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("Hunted")/(FString(Name)+TEXT(".png")), false, false);
		}
	}

	FAutomationTestBase& Test;
	int32 Survivors, Phase = 0, Node = 0;
	double Start = FPlatformTime::Seconds(), Ready = 0., AlertAt = 0.;
	TWeakObjectPtr<AStealthOperationsTerminal> Archive;
	TWeakObjectPtr<AStealthDoor> Door, Server;
	TWeakObjectPtr<AStealthExitZone> Exit;
	TWeakObjectPtr<AStealthAIController> Responder;
	TWeakObjectPtr<UWorld> PreviousWorld;
	TSharedRef<TAtomic<int32>, ESPMode::ThreadSafe> Announcements = MakeShared<TAtomic<int32>, ESPMode::ThreadSafe>(0);
};
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FHuntedPIETest, "FPS_Shooter.Mission.Hunted",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
void FHuntedPIETest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	Names = {TEXT("FullPatrol"), TEXT("LastGuard"), TEXT("EmptyFacility")};
	Commands = {TEXT("5"), TEXT("1"), TEXT("0")};
}

bool FHuntedPIETest::RunTest(const FString& Parameters)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FHuntedPlay(*this, FCString::Atoi(*Parameters)));
	return true;
}

#endif
