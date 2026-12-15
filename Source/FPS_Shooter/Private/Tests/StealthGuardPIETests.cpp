#if WITH_DEV_AUTOMATION_TESTS
#include "ActiveSound.h"
#include "AudioDevice.h"
#include "AudioThread.h"
#include "Misc/AutomationTest.h"
#include "EngineUtils.h"
#include "Engine/GameViewportClient.h"
#include "Kismet/GameplayStatics.h"
#include "Slate/SceneViewport.h"
#include "Sound/SoundBase.h"
#include "SoundHearingNPC.h"
#include "StealthAIController.h"
#include "StealthHUD.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"

namespace
{
class FGuardDialoguePIE : public IAutomationLatentCommand
{
public:
	explicit FGuardDialoguePIE(FAutomationTestBase& InTest) : Test(InTest) {}
	bool Update() override
	{
		if (FPlatformTime::Seconds() - Start > 80) { Test.AddError(TEXT("Dialogue PIE timeout")); return true; }
		auto* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		auto* PC = World->GetFirstPlayerController();
		const double Now = World->GetTimeSeconds();
		if (!PC || !PC->GetPawn() || Now < 1.) { return false; }
		auto* HUD = Cast<AStealthHUD>(PC->GetHUD());
		if (!Test.TestNotNull(TEXT("Mission HUD"), HUD)) { return true; }
		if (!Guard.IsValid())
		{
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It)
			{
				if (It->PatrolRouteName == TEXT("Gate")) { Guard = *It; break; }
			}
			if (!Test.TestTrue(TEXT("Gate guard"), Guard.IsValid())) { return true; }
			for (const auto Line : {EGuardLine::Noise, EGuardLine::Body, EGuardLine::Lost, EGuardLine::Suspicion, EGuardLine::Clear})
			{
				const auto* Cue = Guard->Dialogue.Find(Line);
				if (!Test.TestTrue(TEXT("Voice and localized caption assigned"),
					Cue && Cue->Audio && Cue->Audio->GetDuration() > .5f && !Cue->Subtitle.IsEmpty())) { return true; }
			}
			if (auto* VC = World->GetGameViewport(); VC && VC->GetGameViewport()) { VC->GetGameViewport()->SetFixedViewportSize(1280,720); }
			Test.TestTrue(TEXT("Nearby speech"), Guard->Speak(EGuardLine::Noise));
			Test.TestFalse(TEXT("Speech throttled"), Guard->Speak(EGuardLine::Noise));
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Fallen = World->SpawnActor<ASoundHearingNPC>(FVector(630,1700,98), FRotator::ZeroRotator, Params);
			UGameplayStatics::ApplyDamage(Fallen.Get(), 1000.f, nullptr, nullptr, nullptr);
			Deadline = Now + 18.;
			return false;
		}
		auto* AI = CastChecked<AStealthAIController>(Guard->GetController());
		if (!bReported)
		{
			if (Now > Deadline) { Test.AddError(TEXT("Gate never saw the fallen guard")); return true; }
			if (!AI->HasCheckedBody(Fallen.Get())) { return false; }
			Test.TestTrue(TEXT("Body discovery drives HUD"), HUD->GetGuardSubtitle().EqualTo(Guard->Dialogue[EGuardLine::Body].Subtitle));
			Test.TestFalse(TEXT("Discovery does not start pursuit"), AI->HasActivePursuit());
			if (FApp::CanEverRender())
			{
				FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/TEXT("LaboratoryWork/Screenshots/GuardSubtitle.png"),false,false);
			}
			bReported = true;
			Deadline = Now + 5.2;
			return false;
		}
		const auto Device = World->GetAudioDevice();
		if (Device.IsValid() && !HeardBody->Load() && Now >= NextSample)
		{
			NextSample = Now + .1;
			FAudioThread::RunCommandOnAudioThread([Device, Heard=HeardBody]()
			{
				for (const FActiveSound* Sound : Device->GetActiveSounds())
				{
					if (Sound->GetSound() && Sound->GetSound()->GetName() == TEXT("Body")) { Heard->Store(true); }
				}
			});
		}
		if (Now < Deadline) { return false; }
		if (Device.IsValid()) { Test.TestTrue(TEXT("Discovery voice reached audio mixer"), HeardBody->Load()); }
		Test.TestTrue(TEXT("Caption expired"), HUD->GetGuardSubtitle().IsEmpty());
		Test.TestFalse(TEXT("Per-line cooldown survives subtitle expiry"), Guard->Speak(EGuardLine::Body));
		return true;
	}
private:
	FAutomationTestBase& Test;
	TSharedRef<TAtomic<bool>, ESPMode::ThreadSafe> HeardBody = MakeShared<TAtomic<bool>, ESPMode::ThreadSafe>(false);
	double NextSample = 0.;
	TWeakObjectPtr<ASoundHearingNPC> Guard, Fallen;
	double Start = FPlatformTime::Seconds(), Deadline = 0.;
	bool bReported = false;
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGuardDialogueTest,"FPS_Shooter.NPC.Communication.DialoguePIE",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FGuardDialogueTest::RunTest(const FString& Parameters)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"),true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FGuardDialoguePIE(*this));
	return true;
}
#endif
