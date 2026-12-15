#if WITH_DEV_AUTOMATION_TESTS

#include "ActiveSound.h"
#include "AudioDevice.h"
#include "AudioThread.h"
#include "Camera/CameraComponent.h"
#include "Components/AudioComponent.h"
#include "EngineUtils.h"
#include "Engine/GameViewportClient.h"
#include "Slate/SceneViewport.h"
#include "GameFramework/PlayerInput.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "NavigationSystem.h"
#include "NPCHearingComponent.h"
#include "Sound/SoundWave.h"
#include "SoundHearingNPC.h"
#include "SoundRayInteractionComponent.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthEquipment.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"

namespace
{
class FEquipmentCrossing final : public IAutomationLatentCommand
{
public:
	FEquipmentCrossing(FAutomationTestBase& InTest, bool bInPump) : Test(InTest), bPump(bInPump) {}

	~FEquipmentCrossing() override
	{
		if (Viewport.IsValid() && Viewport->GetGameViewport()) { Viewport->GetGameViewport()->SetFixedViewportSize(0,0); }
	}

	bool Update() override
	{
		auto* World = AutomationCommon::GetAnyGameWorld();
		if (FPlatformTime::Seconds() - Start > 100) { Test.AddError(TEXT("Equipment PIE timeout")); return true; }
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		auto* PC = World->GetFirstPlayerController();
		auto* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		const float Time = World->GetTimeSeconds();
		if (!Player || Time < .5f || UNavigationSystemV1::IsNavigationBeingBuiltOrLocked(World)) { return false; }
		if (!bReady)
		{
			if (!FParse::Param(FCommandLine::Get(), TEXT("nullrhi")) && World->GetGameViewport())
			{
				Viewport = World->GetGameViewport();
				if (auto* VP = Viewport->GetGameViewport()) { VP->SetFixedViewportSize(1280,720); }
			}
			for (TActorIterator<AStealthEquipment> It(World); It; ++It)
			{
				if ((It->GetActorLocation().Y < 1500) == bPump) { Equipment = *It; }
			}
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It)
			{
				if (It->PatrolRouteName == (bPump ? TEXT("Intel") : TEXT("Maintenance"))) { Guard = *It; }
			}
			if (!Test.TestTrue(TEXT("Panel off and guard active"), Equipment.IsValid() && !Equipment->IsRunning()
				&& Guard.IsValid() && Guard->GetController() && Guard->GetController()->IsActorTickEnabled())) { return true; }
			const auto* Loop = Cast<USoundWave>(Equipment->Motor->Sound);
			Test.TestTrue(TEXT("Looping spatial motor and distinct startup clip"), Loop && Loop->bLooping
				&& Equipment->Startup->InteractionAudio && Equipment->Startup->InteractionAudio != Loop);
			// Start at cover beside the panel; the patrol continues on its authored route.
			Player->Crouch();
			Player->SetActorLocation(bPump ? FVector(4310,1325,98) : FVector(1510,3170,98));
			Nodes = bPump ? TArray<FVector2D>{{4570,1370},{4570,1700},{4415,1700}}
				: TArray<FVector2D>{{1570,3090},{1960,3090},{2400,3090},{2400,2790}};
			bReady = true;
			return false;
		}
		if (!Equipment.IsValid() || !Guard.IsValid()) { Test.AddError(TEXT("Lost fixture")); return true; }
		auto* AI = CastChecked<AStealthAIController>(Guard->GetController());
		const FVector Here = Player->GetActorLocation();
		const FVector G = Guard->GetActorLocation();
		for (TActorIterator<ASoundHearingNPC> It(World); It; ++It)
		{
			const auto* Controller = Cast<AStealthAIController>(It->GetController());
			if (Controller && Controller->HasActivePursuit())
			{
				Test.AddError(FString::Printf(TEXT("Spotted by %s at %.2f player %s guard %s"),
					*It->PatrolRouteName.ToString(), Time, *Here.ToString(), *It->GetActorLocation().ToString()));
				return true;
			}
		}
		if (Time > 28 || Player->GetHealth() < 100)
		{
			Test.AddError(FString::Printf(TEXT("Crossing t=%.2f node=%d player=%s guard=%s yaw=%.1f state=%d target=%s"),
				Time, Node, *Here.ToString(), *G.ToString(), Guard->GetActorRotation().Yaw,
				int32(AI->GetAIState()), *AI->GetInvestigationLocation().ToString()));
			return true;
		}
		if (Activated < 0.f)
		{
			const auto* Camera = Player->FindComponentByClass<UCameraComponent>();
			PC->SetControlRotation((Equipment->GetActorLocation() - Camera->GetComponentLocation()).Rotation());
			// Wait for Intel to cross the doorway, or time the lab entry after
			// Courtyard's inspection of the incubator next to that entrance.
			if (Time < 1.15f || (bPump ? G.X < 4550 : G.X < 3380)) { return false; }
			if (!Test.TestEqual(TEXT("Russian E prompt at the real panel"), Player->GetInteractionPrompt().ToString(),
				Equipment->StartPrompt.ToString())) { return true; }
			PC->InputKey(FInputKeyParams(EKeys::E, IE_Pressed, 1));
			PC->PlayerTick(.016f);
			PC->InputKey(FInputKeyParams(EKeys::E, IE_Released, 0));
			PC->PlayerTick(.016f);
			if (!Test.TestTrue(TEXT("E starts motor"), Equipment->IsRunning())) { return true; }
			Test.TestEqual(TEXT("Prompt switches to off"), Player->GetInteractionPrompt().ToString(), Equipment->StopPrompt.ToString());
			Signal = Equipment->Startup->GetLastEmittedEvent();
			Test.TestTrue(TEXT("Patrol heard the real startup"), Signal.EventId.IsValid()
				&& Guard->HearingComponent->LastHeardEvent.EventId == Signal.EventId);
			Activated = Time;
			Test.AddInfo(FString::Printf(TEXT("Motor at %s started at %.2f guard %s"), *Signal.SourceLocation.ToString(), Time, *G.ToString()));
			return false;
		}
		const float Elapsed = Time - Activated;
		if (AI->GetAIState() == EStealthAIState::Investigate && AI->GetInvestigationLocation().Equals(Signal.SourceLocation, 5))
		{
			bInvestigated = true;
		}
		if (!bPhoto && Elapsed > .3f && !FParse::Param(FCommandLine::Get(), TEXT("nullrhi")))
		{
			const FString Dir = FPaths::ProjectSavedDir() / TEXT("LaboratoryWork/Screenshots");
			IFileManager::Get().MakeDirectory(*Dir, true);
			FScreenshotRequest::RequestScreenshot(Dir / (bPump ? TEXT("Pump.png") : TEXT("Fan.png")), false, false);
			bPhoto = true;
		}
		if (Time > NextAudio)
		{
			ObserveMixer(*World);
			NextAudio = Time + .10f;
		}
		if (Elapsed < (bPump ? 1.55f : .4f)) { return false; }
		const FVector Delta = FVector(Nodes[Node], Here.Z) - Here;
		PC->SetControlRotation(Delta.Rotation());
		const auto Step = Player->GetSoundEmitter()->GetLastEmittedEvent();
		if (Step.EventId.IsValid() && Step.Type == ESoundEventType::Footstep && Step.TimeSeconds > Activated)
		{
			// The product .12f * 1.30f and the decimal literal .156f differ by one float ULP.
			bMetal |= FMath::IsNearlyEqual(Step.EmittedStrength, .156f, 1.e-6f);
			bLab |= FMath::IsNearlyEqual(Step.EmittedStrength, .12f, 1.e-6f);
		}
		if (Delta.Size2D() > 10)
		{
			Player->AddMovementInput(Delta.GetSafeNormal());
			return false;
		}
		if (++Node < Nodes.Num()) { return false; }
		Test.TestTrue(TEXT("Guard investigated the motor instead of the player"), bInvestigated);
		Test.TestTrue(TEXT("Motor never repeats the startup event"), Signal.EventId == Equipment->Startup->GetLastEmittedEvent().EventId);
		Test.TestTrue(TEXT("Ordinary crouching steps"), bLab);
		if (!bPump) { Test.TestTrue(TEXT("Automatic crouching steps on steel"), bMetal); }
		if (World->GetAudioDevice().IsValid())
		{
			Test.TestTrue(TEXT("Mixer played startup and working motor"), (Audio->Load() & 3) == 3);
			if (!bPump) { Test.TestTrue(TEXT("Local metal step in the mixer"), (Audio->Load() & 4) != 0); }
		}
		Test.AddInfo(FString::Printf(TEXT("Crossed in %.2fs; guard %s, mixer=%u"), Elapsed, *G.ToString(), Audio->Load()));
		return true;
	}

private:
	void ObserveMixer(UWorld& World)
	{
		const auto Device = World.GetAudioDevice();
		if (!Device.IsValid()) { return; }
		FAudioThread::RunCommandOnAudioThread([Device, Kinds=Audio, Pump=bPump]()
		{
			for (const FActiveSound* Sound : Device->GetActiveSounds())
			{
				if (!Sound->GetSound()) { continue; }
				const FString Name = Sound->GetSound()->GetName();
				if (Name == (Pump ? TEXT("PumpStart") : TEXT("FanStart"))) { *Kinds |= uint8(1); }
				if (Name == (Pump ? TEXT("PumpRun") : TEXT("FanRun"))) { *Kinds |= uint8(2); }
				if (Name.StartsWith(TEXT("GratingStep")) && !Sound->bLocationDefined) { *Kinds |= uint8(4); }
			}
		});
	}

	FAutomationTestBase& Test;
	const bool bPump;
	TWeakObjectPtr<AStealthEquipment> Equipment;
	TWeakObjectPtr<UGameViewportClient> Viewport;
	TWeakObjectPtr<ASoundHearingNPC> Guard;
	TSharedRef<TAtomic<uint8>, ESPMode::ThreadSafe> Audio = MakeShared<TAtomic<uint8>, ESPMode::ThreadSafe>(0);
	FSoundRayEvent Signal;
	TArray<FVector2D> Nodes;
	double Start = FPlatformTime::Seconds();
	float Activated = -1, NextAudio = 0;
	int32 Node = 0;
	bool bReady = false, bInvestigated = false, bPhoto = false, bMetal = false, bLab = false;
};
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FEquipmentPIE, "FPS_Shooter.SoundEvents.Equipment.CrossingPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FEquipmentPIE::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	Names = {TEXT("Fan"), TEXT("Pump")};
	Commands = Names;
}

bool FEquipmentPIE::RunTest(const FString& Name)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FEquipmentCrossing(*this, Name == TEXT("Pump")));
	return true;
}

#endif
