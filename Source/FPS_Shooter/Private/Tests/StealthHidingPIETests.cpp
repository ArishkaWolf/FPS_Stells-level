#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "EngineUtils.h"
#include "Engine/GameViewportClient.h"
#include "Slate/SceneViewport.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "StealthCharacter.h"
#include "StealthGameMode.h"
#include "StealthAIController.h"
#include "SoundHearingNPC.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"

namespace
{
class FHidingPIE : public IAutomationLatentCommand
{
public:
	explicit FHidingPIE(FAutomationTestBase& InTest) : Test(InTest) {}
	bool Update() override
	{
		if (FPlatformTime::Seconds()-Start > 80) { Test.AddError(TEXT("Hiding PIE timeout")); return true; }
		auto* W = AutomationCommon::GetAnyGameWorld();
		if (!W || W->WorldType != EWorldType::PIE || !W->HasBegunPlay()) { return false; }
		auto* PC = W->GetFirstPlayerController();
		auto* P = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		if (!P || W->GetTimeSeconds() < 1) { return false; }
		if (Phase == 0)
		{
			P->SetActorLocation({900,2300,98});
			W->GetAuthGameMode<AStealthGameMode>()->Tick(.01f);
			for (TActorIterator<AActor> It(W); It; ++It)
			{
				if (It->GetActorNameOrLabel() == TEXT("Access / Cabinet 01")) { Locker=*It; break; }
			}
			if (!Test.TestTrue(TEXT("Real laboratory cabinet is usable"), Locker.IsValid() && Locker->ActorHasTag(TEXT("Mission.HidingSpot")))) { return true; }
			P->SetActorLocation({220,2330,98});
			PC->SetControlRotation(FRotator(0,180,0));
			if (auto* VC = W->GetGameViewport(); VC && VC->GetGameViewport()) { VC->GetGameViewport()->SetFixedViewportSize(1280,720); }
			Deadline=W->GetTimeSeconds()+.4f;
			++Phase;
			return false;
		}
		if (W->GetTimeSeconds()<Deadline) { return false; }
		if (Phase == 1)
		{
			Test.TestEqual(TEXT("E finds real cabinet"), P->GetInteractionPrompt().ToString(), FString(TEXT("Спрятаться в шкафу")));
			Before=P->GetActorLocation();
			Tap(*PC);
			if (!Test.TestTrue(TEXT("E enters cabinet"), P->IsHiding())) { return true; }
			Deadline=W->GetTimeSeconds()+.8f;
			++Phase;
			return false;
		}
		if (Phase == 2)
		{
			Test.TestTrue(TEXT("Concealment after transition"), P->IsConcealed());
			Test.TestTrue(TEXT("View narrowed"), P->FindComponentByClass<UCameraComponent>()->FieldOfView < 65);
			Test.TestTrue(TEXT("No relocation inside wall"), Before.Equals(P->GetActorLocation(),1));
			FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("LaboratoryWork/Screenshots/Hiding.png"),false,false);
			Deadline=W->GetTimeSeconds()+.2f;
			++Phase;
			return false;
		}
		if (Phase == 3)
		{
			PC->SetControlRotation(FRotator(80,180,0));
			Deadline=W->GetTimeSeconds()+.2f;
			++Phase;
			return false;
		}
		if (Phase == 4)
		{
			Test.TestTrue(TEXT("View bounded inside locker"), FMath::Abs(FMath::FindDeltaAngleDegrees(0.f,float(PC->GetControlRotation().Yaw))) <= 32.1f);
			Tap(*PC);
			Test.TestFalse(TEXT("E exits"),P->IsHiding());
			Test.TestEqual(TEXT("Collision after exit"),P->GetCapsuleComponent()->GetCollisionEnabled(),ECollisionEnabled::QueryAndPhysics);
			Deadline=W->GetTimeSeconds()+.8f;
			++Phase;
			return false;
		}
		if (Phase == 5)
		{
			Test.TestTrue(TEXT("FOV restored"),P->FindComponentByClass<UCameraComponent>()->FieldOfView > 85);
			// Give a fresh observer only a known search position near an empty cabinet.
			P->SetActorLocation({900,2630,98});
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Inspector=W->SpawnActor<ASoundHearingNPC>(FVector(360,2330,98),FRotator(0,180,0),Params);
			auto* AI=Inspector.IsValid()?Cast<AStealthAIController>(Inspector->GetController()):nullptr;
			if (!Test.TestNotNull(TEXT("Search observer"),AI)) { return true; }
			AI->InvestigateLocation({310,2330,98});
			Deadline=W->GetTimeSeconds()+.8f;
			++Phase;
			return false;
		}
		auto* AI=Inspector.IsValid()?Cast<AStealthAIController>(Inspector->GetController()):nullptr;
		Test.TestTrue(TEXT("Search selects nearby empty furniture using known origin"),
			AI && AI->GetRememberedHidingSpot()==Locker.Get() && !P->IsHiding());
		Test.TestFalse(TEXT("Candidate is not confirmation of pursuit"),AI && AI->HasActivePursuit());
		Test.TestEqual(TEXT("No automatic defeat"), P->GetHealth(),100.f);
		if (auto* VC=W->GetGameViewport(); VC && VC->GetGameViewport()) { VC->GetGameViewport()->SetFixedViewportSize(0,0); }
		return true;
	}
private:
	void Tap(APlayerController& PC)
	{
		PC.InputKey(FInputKeyParams(EKeys::E,IE_Pressed,1)); PC.PlayerTick(.016f);
		PC.InputKey(FInputKeyParams(EKeys::E,IE_Released,0)); PC.PlayerTick(.016f);
	}
	FAutomationTestBase& Test;
	TWeakObjectPtr<AActor> Locker;
	TWeakObjectPtr<ASoundHearingNPC> Inspector;
	FVector Before;
	int32 Phase=0;
	float Deadline=0;
	double Start=FPlatformTime::Seconds();
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHidingPIETest,"FPS_Shooter.Hiding.CabinetPIE",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FHidingPIETest::RunTest(const FString& Parameters)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"),true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FHidingPIE(*this));
	return true;
}
#endif
