#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/HUDHitBox.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "NoiseMakerPickup.h"
#include "Slate/SceneViewport.h"
#include "SoundHearingNPC.h"
#include "SoundRayEmitterComponent.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthExitZone.h"
#include "StealthGameMode.h"
#include "StealthHUD.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"

namespace
{
const FIntPoint Resolutions[] = {{1024, 768}, {1920, 1080}, {2560, 1080}};
const FName RestartBox(TEXT("RestartMission"));
}

class FStealthHUDViewportCheck final : public IAutomationLatentCommand
{
public:
	explicit FStealthHUDViewportCheck(FAutomationTestBase& InTest) : Test(InTest) {}

	bool Update() override
	{
		const double Now = FPlatformTime::Seconds();
		if (Now - Started > 150)
		{
			Test.AddError(FString::Printf(TEXT("HUD check timed out in stage %d, resolution %d"), Stage, ResolutionIndex));
			return true;
		}
		UWorld* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		if (Stage == 3 && World == PreviousWorld.Get()) { return false; }
		if (World->GetTimeSeconds() < 1.5f) { return false; }

		UGameViewportClient* Client = World->GetGameViewport();
		FSceneViewport* Viewport = Client ? Client->GetGameViewport() : nullptr;
		APlayerController* PC = World->GetFirstPlayerController();
		AStealthCharacter* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		AStealthHUD* HUD = PC ? Cast<AStealthHUD>(PC->GetHUD()) : nullptr;
		AStealthGameMode* Mission = World->GetAuthGameMode<AStealthGameMode>();
		if (!Viewport || !HUD || !Player || !Mission) { Test.AddError(TEXT("Missing PIE viewport, player, mission or HUD")); return true; }

		if (Stage == 0)
		{
			if (!Prepare(*World, *PC, *Player, *Mission)) { return true; }
			Stage = 1;
			ReadyAt = Now + 0.5;
			return false;
		}
		if (Now < ReadyAt || FScreenshotRequest::IsScreenshotRequested()) { return false; }

		if (Stage == 3)
		{
			Test.TestEqual(TEXT("Click restarts a live mission"), Mission->GetMissionState(), EStealthMissionState::Playing);
			Test.TestEqual(TEXT("Restart restores health"), Player->GetHealth(), 100.0f);
			Test.TestEqual(TEXT("Restart clears damage"), Mission->GetMissionStats().DamageTaken, 0.f);
			Test.TestEqual(TEXT("Restart clears chases"), Mission->GetMissionStats().DetectionEpisodes, 0);
			Test.TestTrue(TEXT("Clock belongs to the new attempt"), Mission->GetMissionTime() <= World->GetTimeSeconds() + .1f);
			for (TActorIterator<AStealthExitZone> It(World); It; ++It)
			{
				Player->SetActorLocation(It->GetActorLocation());
				Mission->Tick(0.01f);
				if (bMixed)
				{
					for (TActorIterator<ASoundHearingNPC> Guard(World); Guard; ++Guard)
					{
						UGameplayStatics::ApplyDamage(*Guard, 1000.f, PC, Player, UDamageType::StaticClass());
						break;
					}
					UGameplayStatics::ApplyDamage(Player, 14.5f, nullptr, nullptr, UDamageType::StaticClass());
				}
				Mission->CollectObjective(Player);
				Mission->UploadData(Player);
				Mission->CollectKeycard(Player);
				Mission->VerifyArchive(Player);
				It->Tick(0.01f);
				break;
			}
			Test.TestEqual(TEXT("Victory shows the mission result"), Mission->GetMissionState(), EStealthMissionState::Won);
			Stage = 4;
			Test.TestEqual(TEXT("Rating after restart"), Mission->GetMissionRating(),
				bMixed ? EStealthRating::Mixed : EStealthRating::Ghost);
			ResolutionIndex = 0;
			ReadyAt = Now + 0.25;
			return false;
		}

		const FIntPoint Size = Resolutions[ResolutionIndex];
		if (Viewport->GetSizeXY() != Size)
		{
			Viewport->SetFixedViewportSize(Size.X, Size.Y);
			ReadyAt = Now + 0.25;
			return false;
		}
		if (Stage == 1)
		{
			Test.TestEqual(TEXT("All four visible reactions are drawn"), HUD->DrawnGuardMarkers.Num(), 4);
			Test.TestEqual(TEXT("Only the observer gives a bearing"), HUD->DrawnThreatDirections.Num(), 1);
			for (int32 I = 0; I < HUD->DrawnGuardMarkers.Num(); ++I)
			{
				const auto& Rect = HUD->DrawnGuardMarkers[I];
				for (int32 J = 0; J < I; ++J)
				{
					Test.TestFalse(TEXT("Guard markers do not overlap"), Rect.Intersect(HUD->DrawnGuardMarkers[J]));
				}
			}
			Test.TestEqual(TEXT("Only the focused pickup supplies the prompt"), Player->GetInteractionPrompt().ToString(), FString(TEXT("Взять приманки (+1)")));
			Capture(TEXT("Playing"), Size);
			if (++ResolutionIndex == UE_ARRAY_COUNT(Resolutions))
			{
				ResolutionIndex = 0;
				Stage = 2;
			}
		}
		else if (Stage == 2 && Mission->GetMissionState() == EStealthMissionState::Playing)
		{
			UGameplayStatics::ApplyDamage(Player, 1000, nullptr, nullptr, UDamageType::StaticClass());
			Test.TestEqual(TEXT("Defeat shows the mission result"), Mission->GetMissionState(), EStealthMissionState::Lost);
			Test.TestEqual(TEXT("Defeat has no completion rating"), Mission->GetMissionRating(), EStealthRating::Unrated);
			Test.TestEqual(TEXT("Damage excludes overkill"), Mission->GetMissionStats().DamageTaken, 100.f);
			Test.TestEqual(TEXT("Only one confirmed chase"), Mission->GetMissionStats().DetectionEpisodes, 1);
			Test.TestEqual(TEXT("Noise reactions are not visual suspicions"), Mission->GetMissionStats().VisualSuspicions, 0);
		}
		else if (Stage == 2 && !Mission->IsMissionResultReady())
		{
			return false;
		}
		else
		{
			const double Scale = FMath::Min(Size.X / 960.0, Size.Y / 540.0);
			const FVector2D ButtonCenter(Size.X * 0.5, Size.Y * 0.5 + 119.5 * Scale);
			const FHUDHitBox* Button = HUD->GetHitBoxWithName(RestartBox);
			Test.TestTrue(TEXT("Restart hit box is under its visible center"), Button && Button->Contains(ButtonCenter));
			if (Stage == 4)
			{
				Capture(bMixed ? TEXT("Mixed") : TEXT("Victory"), Size);
				if (ResolutionIndex + 1 < UE_ARRAY_COUNT(Resolutions)) { ++ResolutionIndex; }
				else { Stage = 5; }
			}
			else if (Stage == 5 && bMixed)
			{
				Viewport->SetFixedViewportSize(0, 0);
				return true;
			}
			else if (!bCapturedResult)
			{
				Capture(TEXT("Defeat"), Size);
				bCapturedResult = true;
			}
			else if (ResolutionIndex < UE_ARRAY_COUNT(Resolutions) - 1)
			{
				++ResolutionIndex;
				bCapturedResult = false;
			}
			else
			{
				bMixed = Stage == 5;
				PreviousWorld = World;
				Test.TestTrue(TEXT("A click in the button dispatches restart"),
					HUD->UpdateAndDispatchHitBoxClickEvents(ButtonCenter, IE_Pressed));
				Stage = 3;
			}
		}
		ReadyAt = Now + 0.25;
		return false;
	}

private:
	bool Prepare(UWorld& World, APlayerController& PC, AStealthCharacter& Player, AStealthGameMode& Mission)
	{
		FVector Clearing = FVector::ZeroVector;
		for (TActorIterator<AActor> It(&World); It; ++It)
		{
			if (It->ActorHasTag(TEXT("Greybox.QA.Movement"))) { Clearing = It->GetActorLocation(); break; }
		}
		if (Clearing.IsNearlyZero()) { Test.AddError(TEXT("Missing HUD test clearing")); return false; }
		for (TActorIterator<AStealthAIController> It(&World); It; ++It) { It->SetActorTickEnabled(false); }
		Player.SetActorLocation(Clearing);
		PC.SetControlRotation(FRotator::ZeroRotator);
		Mission.Tick(0.01f);
		Test.TestTrue(TEXT("Empty view has no interaction prompt"), Player.GetInteractionPrompt().IsEmpty());
		UGameplayStatics::ApplyDamage(&Player, 28, nullptr, nullptr, UDamageType::StaticClass());
		Player.Crouch();

		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		const FTransform PickupTransform(FRotator::ZeroRotator, Clearing + FVector(270, 0, 22), FVector(0.65f));
		World.SpawnActor<ANoiseMakerPickup>(ANoiseMakerPickup::StaticClass(), PickupTransform, Params);
		const EStealthAIState States[] = {EStealthAIState::Suspicious, EStealthAIState::Investigate, EStealthAIState::Search, EStealthAIState::Chase};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(States); ++Index)
		{
			const FVector Position = Clearing + FVector(550, (Index - 1.5) * 155, 0);
			const bool bChase = States[Index] == EStealthAIState::Chase;
			const FRotator Facing(0, bChase ? (Clearing - Position).Rotation().Yaw : 0, 0);
			ASoundHearingNPC* Guard = World.SpawnActor<ASoundHearingNPC>(Position, Facing, Params);
			AStealthAIController* AI = Guard ? Cast<AStealthAIController>(Guard->GetController()) : nullptr;
			if (!Test.TestNotNull(TEXT("Guard fixture has its gameplay controller"), AI)) { return false; }
			Guard->GetCharacterMovement()->DisableMovement();
			if (!bChase)
			{
				Guard->HearingComponent->HearSoundAtLocation(Position + FVector(Index == 2 ? 40 : 500, 0, 0), Index == 0 ? 0.06f : 0.8f);
			}
			AI->Tick(bChase ? 4.0f : 0.02f);
			Test.TestEqual(TEXT("Fixture enters its gameplay alert state"), AI->GetAIState(), States[Index]);
			AI->SetActorTickEnabled(false);
		}
		return true;
	}

	void Capture(const TCHAR* Screen, FIntPoint Size)
	{
		const FString Directory = FPaths::ProjectSavedDir() / TEXT("InterfaceWork/Screenshots");
		IFileManager::Get().MakeDirectory(*Directory, true);
		const FString Name = FString::Printf(TEXT("%s-%dx%d.png"), Screen, Size.X, Size.Y);
		FScreenshotRequest::RequestScreenshot(Directory / Name, false, false);
		Test.AddInfo(FString::Printf(TEXT("Rendered HUD %s at %dx%d"), Screen, Size.X, Size.Y));
	}

	FAutomationTestBase& Test;
	TWeakObjectPtr<UWorld> PreviousWorld;
	int32 Stage = 0, ResolutionIndex = 0;
	double Started = FPlatformTime::Seconds(), ReadyAt = 0;
	bool bCapturedResult = false;
	bool bMixed = false;
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStealthHUDViewportTest, "FPS_Shooter.UI.ResponsiveHUDPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FStealthHUDViewportTest::RunTest(const FString& Parameters)
{
	if (FParse::Param(FCommandLine::Get(), TEXT("nullrhi")))
	{
		AddInfo(TEXT("HUD screenshot test requires a rendered PIE viewport"));
		return true;
	}
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FStealthHUDViewportCheck(*this));
	return true;
}

class FStealthFeedbackCheck final : public IAutomationLatentCommand
{
public:
	explicit FStealthFeedbackCheck(FAutomationTestBase& InTest) : Test(InTest) {}

	bool Update() override
	{
		if (FPlatformTime::Seconds() - Start > 100) { Test.AddError(TEXT("Feedback PIE timeout")); return true; }
		UWorld* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		const double Now = World->GetTimeSeconds();
		if (Now < Ready || FScreenshotRequest::IsScreenshotRequested()) { return false; }
		auto* PC = World->GetFirstPlayerController();
		auto* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		auto* HUD = PC ? Cast<AStealthHUD>(PC->GetHUD()) : nullptr;
		auto* Client = World->GetGameViewport();
		auto* Viewport = Client ? Client->GetGameViewport() : nullptr;
		if (!Player || !HUD || !Viewport) { Test.AddError(TEXT("Missing feedback viewport")); return true; }
		if (Step >= 2 && Step <= 14 && !Guard.IsValid()) { Test.AddError(TEXT("Missing guard fixture")); return true; }
		auto* AI = Guard.IsValid() ? CastChecked<AStealthAIController>(Guard->GetController()) : nullptr;
		auto* Emitter = Player->GetSoundEmitter();
		Ready = Now + .22;
		switch (Step++)
		{
		case 0:
			Viewport->SetFixedViewportSize(1280,720);
			for (TActorIterator<AStealthAIController> It(World); It; ++It) { It->SetActorTickEnabled(false); }
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->ActorHasTag(TEXT("Greybox.QA.Movement"))) { Origin = It->GetActorLocation(); }
				if (It->GetActorNameOrLabel() == TEXT("Access / Cabinet 01")) { Locker = *It; }
			}
			if (!Test.TestTrue(TEXT("Test clearing and locker"), !Origin.IsZero() && Locker.IsValid())) { return true; }
			Player->SetActorLocation(Origin);
			PC->SetControlRotation(FRotator::ZeroRotator);
			World->GetAuthGameMode<AStealthGameMode>()->Tick(.01f);
			Ready = Now + 1.1;
			break;
		case 1:
		{
			Test.TestTrue(TEXT("Quiet HUD has no active feedback"), HUD->DrawnGuardMarkers.IsEmpty()
				&& HUD->DrawnThreatDirections.IsEmpty() && HUD->DisplayedDetection == 0.f && HUD->DrawnLoudness == 0.f);
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Guard = World->SpawnActor<ASoundHearingNPC>(Origin + FVector(550,0,0), FRotator::ZeroRotator, Params);
			Guard->GetCharacterMovement()->DisableMovement();
			Guard->VoiceRange = 0.f;
			AI = CastChecked<AStealthAIController>(Guard->GetController());
			AI->SetActorTickEnabled(false);
			Guard->SoundEmitter->EmitSoundEvent(ESoundEventType::Footstep, 1.f, 50.f);
			break;
		}
		case 2:
			Test.TestEqual(TEXT("A guard's footsteps leave the player meter silent"), HUD->DrawnLoudness, 0.f);
			Capture(TEXT("Quiet"));
			break;
		case 3:
		{
			// A separate source attributed to the player. Deliver one ray to the intended listener.
			auto* Source = World->SpawnActor<AActor>();
			auto* Decoy = NewObject<USoundRayEmitterComponent>(Source);
			Decoy->RegisterComponent();
			Decoy->EmitSoundEventAtLocation(ESoundEventType::ThrownObject, Origin + FVector(920,0,0), 1.15f, 50.f, Player);
			Guard->HearingComponent->HearSoundEvent(Decoy->GetLastEmittedEvent());
			AI->Tick(.02f);
			Source->Destroy();
			Test.TestTrue(TEXT("Guard investigates decoy without seeing player"), AI->IsInvestigatingSound() && !AI->IsPlayerVisible());
			Ready = Now + .06;
			break;
		}
		case 4:
			Test.TestTrue(TEXT("Visible reaction without visual threat"), HUD->DrawnGuardMarkers.Num() == 1
				&& HUD->DrawnThreatDirections.IsEmpty() && HUD->DisplayedDetection == 0.f);
			Test.TestEqual(TEXT("Peak follows original emission"), HUD->DrawnLoudness, 1.15f, .01f);
			Capture(TEXT("Noise"));
			break;
		case 5:
			Test.TestTrue(TEXT("Loudness fades smoothly"), HUD->DrawnLoudness > 0.f && HUD->DrawnLoudness < 1.15f);
			Wall = World->SpawnActor<AActor>();
			{
				auto* Box = NewObject<UBoxComponent>(Wall.Get());
				Wall->SetRootComponent(Box);
				Box->SetBoxExtent({12,130,140});
				Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
				Box->SetCollisionResponseToAllChannels(ECR_Ignore);
				Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
				Box->RegisterComponent();
				Box->SetWorldLocation(Origin + FVector(270,0,0));
			}
			Ready = Now + .8;
			break;
		case 6:
			Test.TestTrue(TEXT("Wall blocks marker, noise expires"), HUD->DrawnGuardMarkers.IsEmpty() && HUD->DrawnLoudness == 0.f);
			Wall->SetActorEnableCollision(false);
			Guard->SetActorRotation(FRotator(0,180,0));
			AI->Tick(.32f);
			Emitter->EmitSoundEvent(ESoundEventType::Footstep, .12f, 10.f);
			Ready = Now + .04;
			break;
		case 7:
			Test.TestTrue(TEXT("Detection interpolates across frames"), HUD->DisplayedDetection > .01f
				&& HUD->DisplayedDetection < AI->GetDetectionLevel());
			Test.TestEqual(TEXT("Quiet step has a small peak"), HUD->DrawnLoudness, .12f, .01f);
			Test.TestTrue(TEXT("Observer in front"), HUD->DrawnThreatDirections.Num() == 1 && HUD->DrawnThreatDirections[0].Y < -.95);
			Capture(TEXT("Suspicion"));
			break;
		case 8:
		{
			Test.TestEqual(TEXT("Meter converges"), HUD->DisplayedDetection, AI->GetDetectionLevel(), .02f);
			// Two independent lines of sight with different detection levels.
			const FVector Offset(480,-245,0);
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Other = World->SpawnActor<ASoundHearingNPC>(Origin + Offset, (-Offset).Rotation(), Params);
			Other->GetCharacterMovement()->DisableMovement();
			Other->VoiceRange = 0.f;
			auto* SecondAI = CastChecked<AStealthAIController>(Other->GetController());
			SecondAI->SetActorTickEnabled(false);
			SecondAI->Tick(.62f);
			Test.TestTrue(TEXT("Second observer has greater exposure"), SecondAI->GetDetectionLevel() > AI->GetDetectionLevel());
			Ready = Now + .35;
			break;
		}
		case 9:
			Test.TestTrue(TEXT("Distinct simultaneous threats"), HUD->DrawnThreatDirections.Num() == 2
				&& HUD->DrawnGuardMarkers.Num() == 2);
			Test.TestEqual(TEXT("Meter follows greatest exposure"), HUD->DisplayedDetection,
				World->GetAuthGameMode<AStealthGameMode>()->GetDetectionLevel(), .02f);
			Capture(TEXT("Observers"));
			break;
		case 10:
			Other->Destroy();
			PC->SetControlRotation(FRotator(0,-90,0));
			break;
		case 11:
			Test.TestTrue(TEXT("Camera turn moves threat to right without off-screen label"), HUD->DrawnGuardMarkers.IsEmpty()
				&& HUD->DrawnThreatDirections.Num() == 1 && HUD->DrawnThreatDirections[0].X > .95);
			Capture(TEXT("Right"));
			break;
		case 12:
			PC->SetControlRotation(FRotator(0,180,0));
			break;
		case 13:
			Test.TestTrue(TEXT("Observer behind camera"), HUD->DrawnThreatDirections.Num() == 1 && HUD->DrawnThreatDirections[0].Y > .95);
			PC->SetControlRotation(FRotator::ZeroRotator);
			Wall->SetActorEnableCollision(true);
			break;
		case 14:
			Test.TestTrue(TEXT("Wall immediately suppresses stale bearings and labels"), HUD->DrawnThreatDirections.IsEmpty()
				&& HUD->DrawnGuardMarkers.IsEmpty());
			AI->Tick(2.f);
			Wall->Destroy();
			Guard->Destroy();
			// Enter an actual cabinet with the same interaction used in the mission.
			Player->SetActorLocation({220,2330,98});
			PC->SetControlRotation(FRotator(0,180,0));
			break;
		case 15:
			Player->EnterHidingSpot(Locker.Get());
			Ready = Now + .9;
			break;
		case 16:
			Test.TestTrue(TEXT("Concealed view has no stale directional feedback"), Player->IsConcealed()
				&& HUD->DrawnGuardMarkers.IsEmpty() && HUD->DrawnThreatDirections.IsEmpty() && HUD->DisplayedDetection == 0.f);
			Capture(TEXT("Locker"));
			break;
		case 17:
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Guard = World->SpawnActor<ASoundHearingNPC>(FVector(360,2330,98), FRotator::ZeroRotator, Params);
			Guard->GetCharacterMovement()->DisableMovement();
			AI = CastChecked<AStealthAIController>(Guard->GetController());
			AI->SetActorTickEnabled(false);
			AI->InvestigateLocation({600,2330,98});
			break;
		}
		case 18:
			Test.TestTrue(TEXT("Reaction inside the viewing slot"), HUD->DrawnGuardMarkers.Num() == 1
				&& HUD->DrawnThreatDirections.IsEmpty());
			Capture(TEXT("LockerGuard"));
			break;
		case 19:
			Guard->SetActorLocation({360,2390,98});
			break;
		case 20:
			Test.TestTrue(TEXT("Peripheral mask hides labels outside the slot"), HUD->DrawnGuardMarkers.IsEmpty());
			break;
		default:
			Viewport->SetFixedViewportSize(0,0);
			return true;
		}
		return false;
	}
private:
	void Capture(const TCHAR* Screen)
	{
		const FString Directory = FPaths::ProjectSavedDir() / TEXT("InterfaceWork/Screenshots");
		IFileManager::Get().MakeDirectory(*Directory, true);
		FScreenshotRequest::RequestScreenshot(Directory / FString::Printf(TEXT("Feedback-%s.png"), Screen), false, false);
	}

	FAutomationTestBase& Test;
	TWeakObjectPtr<ASoundHearingNPC> Guard, Other;
	TWeakObjectPtr<AActor> Wall, Locker;
	FVector Origin = FVector::ZeroVector;
	int32 Step = 0;
	double Start = FPlatformTime::Seconds(), Ready = 1.5;
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStealthFeedbackTest, "FPS_Shooter.UI.StealthFeedbackPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FStealthFeedbackTest::RunTest(const FString& Parameters)
{
	if (!FApp::CanEverRender()) { AddInfo(TEXT("Stealth HUD needs a rendered viewport")); return true; }
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FStealthFeedbackCheck(*this));
	return true;
}

#endif
