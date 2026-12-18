#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Camera/CameraComponent.h"
#include "Engine/GameViewportClient.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Slate/SceneViewport.h"
#include "Components/SkeletalMeshComponent.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "SoundHearingNPC.h"
#include "SoundRayEmitterComponent.h"
#include "FallingSoundSphere.h"
#include "StealthAIController.h"
#include "StealthArmsAnimInstance.h"
#include "StealthCharacter.h"
#include "StealthGameMode.h"
#include "StealthObjective.h"
#include "Tests/AutomationCommon.h"
#include "UnrealClient.h"

class FStealthCharacterPIECommand : public IAutomationLatentCommand
{
public:
	explicit FStealthCharacterPIECommand(FAutomationTestBase* InTest) : Test(InTest) {}

	virtual bool Update() override
	{
		UWorld* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay() || World->GetTimeSeconds() < 2.0f)
		{
			return false;
		}
		APlayerController* PC = World->GetFirstPlayerController();
		AStealthCharacter* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		if (!Player) { Test->AddError(TEXT("No first-person player in PIE")); return true; }
		const double StageTimeout = FParse::Param(FCommandLine::Get(), TEXT("nullrhi")) ? 20.0 : 120.0;
		if (FPlatformTime::Seconds() - WallStageStarted > StageTimeout)
		{
			Test->AddError(FString::Printf(TEXT("Character PIE stage %d timed out"), Stage));
			return true;
		}
		AStealthGameMode* Mission = World->GetAuthGameMode<AStealthGameMode>();
		UCameraComponent* Camera = Player->FindComponentByClass<UCameraComponent>();
		USkeletalMeshComponent* Arms = nullptr;
		USkeletalMeshComponent* Weapon = nullptr;
		TArray<USkeletalMeshComponent*> Meshes;
		Player->GetComponents(Meshes);
		for (USkeletalMeshComponent* Mesh : Meshes)
		{
			if (Mesh->GetFName() == TEXT("FirstPersonArms")) { Arms = Mesh; }
			if (Mesh->GetFName() == TEXT("WeaponMesh")) { Weapon = Mesh; }
		}
		if (!Camera || !Arms || !Weapon || !Mission) { Test->AddError(TEXT("Missing first-person components")); return true; }
		const auto Key = [PC](FKey InKey, bool bDown)
		{
			PC->InputKey(FInputKeyParams(InKey, bDown ? IE_Pressed : IE_Released, bDown ? 1.0 : 0.0));
		};
		const auto Tap = [&Key, PC](FKey InKey)
		{
			Key(InKey, true); PC->PlayerTick(0.016f); Key(InKey, false); PC->PlayerTick(0.016f);
		};
		if (Stage > 0 && Stage <= 11)
		{
			const FTransform InView = Camera->GetComponentTransform().Inverse();
			for (FName Bone : {TEXT("upperarm_l"), TEXT("upperarm_r"), TEXT("lowerarm_l"), TEXT("lowerarm_r")})
			{
				const FVector Joint = InView.TransformPosition(Arms->GetSocketLocation(Bone));
				// Include a sleeve radius when testing against the lower edge of the image.
				HighestSleeve = FMath::Max(HighestSleeve, Joint.Z + 8. + FMath::Max(0., Joint.X) * .32);
			}
			const FVector Palm = Weapon->GetComponentTransform().InverseTransformPosition(Arms->GetSocketLocation(TEXT("hand_l")));
			const float Reload = Player->GetReloadProgress();
			if (Reload > .26f && Reload < .72f)
			{
				MagazineError = FMath::Max(MagazineError, FVector::Dist(Palm, Player->GetMagazineGripLocation()));
				++ContactFrames;
			}
			if (Stage == 3 && World->GetTimeSeconds() - StageStarted > .11f && !bAimedShot)
			{
				Tap(EKeys::LeftMouseButton);
				bAimedShot = true;
			}
			if (Stage == 10 && Reload > 0 && PhaseIndex < UE_ARRAY_COUNT(Phases) && Reload >= Phases[PhaseIndex])
			{
				Capture(*World, FString::Printf(TEXT("Magazine-%d"), ++PhaseIndex));
			}
			if (Player->GetAimAlpha() > .99f && !Player->IsReloading())
			{
				const FVector Sight = InView.TransformPosition(Weapon->GetComponentTransform().TransformPosition(Player->GetIronSightLocation()));
				SightError = FMath::Max(SightError, FMath::Sqrt(Sight.Y * Sight.Y + Sight.Z * Sight.Z));
				if (Player->GetArmsState() == EStealthArmsState::Fire)
				{
					if (++AimedFireFrames == 3) { Capture(*World, TEXT("AimFire")); }
				}
			}
		}
		if (World->GetTimeSeconds() - StageStarted < Delay) { return false; }
		Delay = 0.35f;
		switch (Stage)
		{
		case 0:
			Resize(*World, 1280, 720);
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It)
			{
				It->GetCharacterMovement()->DisableMovement();
				if (AController* AI = It->GetController()) { AI->SetActorTickEnabled(false); }
			}
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->ActorHasTag(TEXT("Greybox.QA.Movement"))) { MovementClearing = It->GetActorLocation(); break; }
			}
			if (MovementClearing.IsNearlyZero()) { Test->AddError(TEXT("Missing input test clearing")); return true; }
			Player->SetActorLocation(MovementClearing);
			PC->SetControlRotation(FRotator::ZeroRotator);
			Mission->Tick(0.01f);
			Test->TestTrue(TEXT("First-person camera remains active"), Camera->IsActive() && Player->GetMesh()->bOwnerNoSee);
			Test->TestTrue(TEXT("Arms and rifle remain owner-only"), Arms->bOnlyOwnerSee && Weapon->bOnlyOwnerSee);
			Test->TestNotNull(TEXT("Native blended arms graph is active"), Cast<UStealthArmsAnimInstance>(Arms->GetAnimInstance()));
			Test->TestEqual(TEXT("Rifle follows the right hand"), Weapon->GetAttachSocketName(), FName(TEXT("hand_r")));
			Test->TestTrue(TEXT("Rifle bore faces the camera aim direction"), FVector::DotProduct(
				Weapon->GetComponentQuat().RotateVector(FVector::YAxisVector), Camera->GetForwardVector()) > 0.98f);
			Test->TestTrue(TEXT("Rifle grip is held near the right hand"), FVector::Dist(Weapon->GetSocketLocation(TEXT("Grip_Bone")), Arms->GetSocketLocation(TEXT("hand_r"))) < 20.0f);
			break;
		case 1:
			Capture(*World, TEXT("Hip"));
			Test->TestEqual(TEXT("Stationary arms idle"), Player->GetArmsState(), EStealthArmsState::Idle);
			Test->TestTrue(TEXT("Left hand supports the rifle foregrip"), FVector::Dist(Arms->GetSocketLocation(TEXT("hand_l")),
				Weapon->GetComponentTransform().TransformPosition(Player->GetForegripLocation())) < 3.0f);
			Key(EKeys::RightMouseButton, true);
			break;
		case 2:
		{
			const FVector Sight = Camera->GetComponentTransform().InverseTransformPosition(
				Weapon->GetComponentTransform().TransformPosition(Player->GetIronSightLocation()));
			Test->AddInfo(FString::Printf(TEXT("ADS sight in camera space: %s, FOV %.2f"), *Sight.ToString(), Camera->FieldOfView));
			Test->TestTrue(TEXT("ADS smoothly approaches configured FOV"), Camera->FieldOfView < 66.0f && Camera->FieldOfView >= 65.0f);
			Test->TestTrue(TEXT("ADS aligns sights with screen centre"), FMath::Abs(Sight.Y) < 2.0f && FMath::Abs(Sight.Z) < 2.0f);
			Test->TestEqual(TEXT("ADS arms state"), Player->GetArmsState(), EStealthArmsState::Aim);
			Capture(*World, TEXT("Aim"));
			Key(EKeys::LeftShift, true); Key(EKeys::W, true);
			break;
		}
		case 3:
			Test->TestTrue(TEXT("ADS blocks sprint and slows actual movement"), Player->GetVelocity().Size2D() <= 171.0f
				&& Player->GetCharacterMovement()->MaxWalkSpeed <= 170.0f);
			Key(EKeys::RightMouseButton, false); Key(EKeys::W, false); Key(EKeys::LeftShift, false);
			break;
		case 4:
			Test->TestTrue(TEXT("Releasing ADS restores hip FOV"), Camera->FieldOfView > 89.0f);
			Key(EKeys::W, true); Key(EKeys::LeftShift, true);
			break;
		case 5:
			Capture(*World, TEXT("Sprint"));
			Resize(*World, 1888, 834);
			Test->TestEqual(TEXT("Moving arms enter run"), Player->GetArmsState(), EStealthArmsState::Run);
			Test->TestEqual(TEXT("Sprint speed restored"), Player->GetCharacterMovement()->MaxWalkSpeed, 650.0f);
			Test->TestTrue(TEXT("Automatic footsteps retain player source owner"), Player->GetSoundEmitter()->GetLastEmittedEvent().SourceOwner == Player);
			Key(EKeys::W, false); Key(EKeys::LeftShift, false); Tap(EKeys::C);
			break;
		case 6:
			Test->TestTrue(TEXT("C toggles crouch"), Player->bIsCrouched);
			Test->TestEqual(TEXT("Crouch arms state"), Player->GetArmsState(), EStealthArmsState::Crouch);
			Capture(*World, TEXT("Crouch"));
			Key(EKeys::RightMouseButton, true);
			break;
		case 7:
			Capture(*World, TEXT("AimCrouch"));
			Resize(*World, 1280, 720);
			Test->TestEqual(TEXT("Crouched ADS speed reduced"), Player->GetCharacterMovement()->MaxWalkSpeedCrouched, 125.0f);
			Key(EKeys::RightMouseButton, false); Tap(EKeys::C); Key(EKeys::LeftMouseButton, true);
			Delay = 0.20f;
			break;
		case 8:
			Capture(*World, TEXT("Fire"));
			Test->TestTrue(TEXT("Held fire consumes rounds"), Player->GetAmmoInMagazine() < 30);
			Test->TestEqual(TEXT("Player shots use Gunshot events"), Player->GetSoundEmitter()->GetLastEmittedEvent().Type, ESoundEventType::Gunshot);
			Test->TestTrue(TEXT("Gunshot owner is the player"), Player->GetSoundEmitter()->GetLastEmittedEvent().SourceOwner == Player);
			Test->TestEqual(TEXT("Firing arms state"), Player->GetArmsState(), EStealthArmsState::Fire);
			Key(EKeys::LeftMouseButton, false);
			AmmoBeforeReload = Player->GetAmmoInMagazine();
			Tap(EKeys::R);
			Delay = 0.4f;
			break;
		case 9:
			Test->TestTrue(TEXT("Reload stays active over time"), Player->IsReloading());
			Test->TestEqual(TEXT("Reload arms state"), Player->GetArmsState(), EStealthArmsState::Reload);
			Test->TestEqual(TEXT("Reload does not transfer ammo early"), Player->GetAmmoInMagazine(), AmmoBeforeReload);
			Tap(EKeys::LeftMouseButton); Tap(EKeys::R);
			Test->TestEqual(TEXT("Cannot fire during reload"), Player->GetAmmoInMagazine(), AmmoBeforeReload);
			Capture(*World, TEXT("Reload"));
			Key(EKeys::RightMouseButton, true);
			Delay = 2.2f;
			break;
		case 10:
			Capture(*World, TEXT("ReturnToAim"));
			Test->TestFalse(TEXT("Reload completes"), Player->IsReloading());
			Test->TestEqual(TEXT("Reload fills magazine at completion"), Player->GetAmmoInMagazine(), 30);
			Test->TestEqual(TEXT("Reload transfers only missing rounds"), Player->GetReserveAmmo(), 90 - (30 - AmmoBeforeReload));
			Test->TestTrue(TEXT("Held ADS resumes after reload"), Player->GetAimAlpha() > 0.99f);
			Key(EKeys::RightMouseButton, false); Tap(EKeys::LeftMouseButton); Tap(EKeys::R);
			Delay = 1.03f; // Cancel with the magazine fully withdrawn.
			break;
		case 11:
			Test->AddInfo(FString::Printf(TEXT("Sleeve margin %.2f cm, sight error %.2f cm, magazine error %.2f cm"),
				-HighestSleeve, SightError, MagazineError));
			Test->TestTrue(TEXT("Shoulders and elbows clear the sightline throughout transitions"), HighestSleeve < 0.);
			Test->TestTrue(TEXT("Left wrist stays with the moving magazine"), ContactFrames > 0 && MagazineError < 2.);
			Test->TestEqual(TEXT("Sampled magazine withdrawal, insertion and return"), PhaseIndex, int32(UE_ARRAY_COUNT(Phases)));
			Test->TestTrue(TEXT("Firing in ADS keeps sights near center"), AimedFireFrames > 0 && SightError < 1.);
			Tap(EKeys::Q);
			Test->TestFalse(TEXT("Throwing cancels reload without blocking distraction"), Player->IsReloading());
			Test->TestEqual(TEXT("Q still consumes a noise maker"), Player->GetNoiseMakerCount(), 2);
			Test->TestEqual(TEXT("Cancelled reload grants no rounds"), Player->GetAmmoInMagazine(), 29);
			for (TActorIterator<AStealthObjective> It(World); It; ++It)
			{
				Player->SetActorLocation(It->GetActorLocation() - It->GetActorForwardVector() * 180.0 + FVector(0, 0, -2));
				PC->SetControlRotation((It->GetActorLocation() - Camera->GetComponentLocation()).Rotation());
				break;
			}
			break;
		case 12:
		{
			bool bThrownImpactObserved = false;
			for (TActorIterator<AFallingSoundSphere> It(World); It; ++It)
			{
				if (It->GetOwner() == Player && It->SoundEmitter->GetLastEmittedEvent().EventId.IsValid())
				{
					bThrownImpactObserved = true;
					Test->TestEqual(TEXT("Noise-maker collision emits ThrownObject"), It->SoundEmitter->GetLastEmittedEvent().Type, ESoundEventType::ThrownObject);
					Test->TestTrue(TEXT("Thrown object retains player source owner"), It->SoundEmitter->GetLastEmittedEvent().SourceOwner == Player);
				}
			}
			if (!bThrownImpactObserved) { return false; }
			Test->TestTrue(TEXT("Support hand returns after cancellation"), FVector::Dist(Arms->GetSocketLocation(TEXT("hand_l")),
				Weapon->GetComponentTransform().TransformPosition(Player->GetForegripLocation())) < 3.f);
			Tap(EKeys::E);
			Test->TestTrue(TEXT("E still interacts using the first-person camera trace"), Mission->HasObjective());
			PC->SetControlRotation(FRotator::ZeroRotator);
			Player->SetActorLocation(MovementClearing + FVector(0, 0, 120));
			Player->GetCharacterMovement()->Velocity = FVector::ZeroVector;
			Player->GetCharacterMovement()->SetMovementMode(MOVE_Falling);
			Delay = 0.8f;
			break;
		}
		case 13:
			if (Player->GetCharacterMovement()->IsFalling()) { return false; }
			SoftLanding = Player->GetLastLandingStrength();
			Test->TestTrue(TEXT("A fall generates a landing impact"), SoftLanding > 0.0f);
			Test->TestEqual(TEXT("Physical fall emits Landing event"), Player->GetSoundEmitter()->GetLastEmittedEvent().Type, ESoundEventType::Landing);
			Player->SetActorLocation(MovementClearing + FVector(0, 0, 200));
			Player->GetCharacterMovement()->Velocity = FVector::ZeroVector;
			Player->GetCharacterMovement()->SetMovementMode(MOVE_Falling);
			Delay = 1.8f;
			break;
		case 14:
			Resize(*World, 0, 0);
			if (Player->GetCharacterMovement()->IsFalling()) { return false; }
			Test->TestTrue(TEXT("Higher fall produces a stronger landing sound"), Player->GetLastLandingStrength() > SoftLanding);
			Test->TestFalse(TEXT("Jump is disabled on this level"), Player->CanJump());
			Test->TestEqual(TEXT("Full first-person control test preserves live mission"), Mission->GetMissionState(), EStealthMissionState::Playing);
			return true;
		}
		++Stage;
		StageStarted = World->GetTimeSeconds();
		WallStageStarted = FPlatformTime::Seconds();
		return false;
	}

private:
	FAutomationTestBase* Test;
	int32 Stage = 0;
	FVector MovementClearing = FVector::ZeroVector;
	int32 AmmoBeforeReload = 30;
	float SoftLanding = 0.0f;
	float StageStarted = 0.0f;
	float Delay = 0.0f;
	double WallStageStarted = FPlatformTime::Seconds();

	double HighestSleeve = -BIG_NUMBER, MagazineError = 0., SightError = 0.;
	int32 AimedFireFrames = 0, ContactFrames = 0, PhaseIndex = 0;
	bool bAimedShot = false;
	static constexpr float Phases[] = {.25f, .34f, .47f, .63f, .76f, .88f};

	static void Resize(UWorld& World, int32 Width, int32 Height)
	{
		auto* Client = World.GetGameViewport();
		auto* VP = Client ? Client->GetGameViewport() : nullptr;
		if (VP && !FParse::Param(FCommandLine::Get(), TEXT("nullrhi")))
		{
			VP->SetFixedViewportSize(Width, Height);
		}
	}

	void Capture(UWorld& World, const FString& Name) const
	{
		auto* Client = World.GetGameViewport();
		auto* VP = Client ? Client->GetGameViewport() : nullptr;
		if (!VP || FParse::Param(FCommandLine::Get(), TEXT("nullrhi"))) { return; }
		const FIntPoint Size = VP->GetSizeXY();
		TArray<FColor> Pixels;
		if (!GetViewportScreenShot(VP, Pixels) || Pixels.Num() != Size.X * Size.Y)
		{
			Test->AddError(TEXT("Unable to capture first-person pose ") + Name);
			return;
		}
		for (FColor& Pixel : Pixels) { Pixel.A = 255; }
		TArray64<uint8> PNG;
		FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, PNG);
		const FString Directory = FPaths::ProjectSavedDir() / TEXT("CharacterPolish/Screenshots");
		IFileManager::Get().MakeDirectory(*Directory, true);
		Test->TestTrue(TEXT("Saved pose ") + Name, FFileHelper::SaveArrayToFile(PNG, *(Directory / (Name + TEXT(".png")))));
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStealthCharacterPIETest, "FPS_Shooter.Character.FirstPersonControlsPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FStealthCharacterPIETest::RunTest(const FString& Parameters)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true))
	{
		AddError(TEXT("Cannot start character controls test in PIE"));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FStealthCharacterPIECommand(this));
	return true;
}

#endif
