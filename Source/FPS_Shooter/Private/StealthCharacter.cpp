#include "StealthCharacter.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "FallingSoundSphere.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Particles/ParticleSystem.h"
#include "SoundRayEmitterComponent.h"
#include "StealthGameMode.h"
#include "StealthPlayerController.h"
#include "StealthDoor.h"
#include "StealthAIController.h"
#include "Sound/SoundMix.h"
#include "Sound/SoundClass.h"
#include "StealthArmsAnimInstance.h"
#include "StealthInteractable.h"
#include "StealthSupplyPickup.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	const FName HidingSpotTag(TEXT("Mission.HidingSpot"));

	bool IsHidingSpot(const AActor* Actor)
	{
		return Actor && Actor->ActorHasTag(HidingSpotTag);
	}

	void AddNegatedModifier(UInputMappingContext* Context, FEnhancedActionKeyMapping& Mapping)
	{
		Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(Context));
	}

	void AddSwizzleModifier(UInputMappingContext* Context, FEnhancedActionKeyMapping& Mapping)
	{
		UInputModifierSwizzleAxis* Swizzle = NewObject<UInputModifierSwizzleAxis>(Context);
		Swizzle->Order = EInputAxisSwizzle::YXZ;
		Mapping.Modifiers.Add(Swizzle);
	}
}

AStealthCharacter::AStealthCharacter()
{
	PrimaryActorTick.bCanEverTick = true;

	GetCapsuleComponent()->InitCapsuleSize(42.0f, 96.0f);
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = true;
	bUseControllerRotationRoll = false;

	UCharacterMovementComponent* Movement = GetCharacterMovement();
	Movement->bOrientRotationToMovement = false;
	Movement->RotationRate = FRotator(0.0f, 500.0f, 0.0f);
	Movement->JumpZVelocity = 0.0f;
	Movement->GetNavAgentPropertiesRef().bCanJump = false;
	JumpMaxCount = 0;
	Movement->AirControl = 0.35f;
	Movement->MaxWalkSpeed = WalkSpeed;
	Movement->MaxWalkSpeedCrouched = CrouchSpeed;
	Movement->GetNavAgentPropertiesRef().bCanCrouch = true;
	Movement->SetCrouchedHalfHeight(60.0f);

	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
	FollowCamera->SetupAttachment(GetCapsuleComponent());
	FollowCamera->SetRelativeLocation(FVector(0.0f, 0.0f, 64.0f));
	FollowCamera->bUsePawnControlRotation = true;

	FirstPersonArms = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("FirstPersonArms"));
	FirstPersonArms->SetupAttachment(FollowCamera);
	FirstPersonArms->SetRelativeLocation(HipArmsLocation);
	FirstPersonArms->SetOnlyOwnerSee(true);
	FirstPersonArms->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FirstPersonArms->CastShadow = false;
	FirstPersonArms->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;

	WeaponMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("WeaponMesh"));
	WeaponMesh->SetupAttachment(FirstPersonArms, TEXT("GripPoint"));
	WeaponMesh->SetOnlyOwnerSee(true);
	WeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	WeaponMesh->CastShadow = false;
	WeaponMesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);

	TreatmentPouch = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("TreatmentPouch"));
	TreatmentPouch->SetupAttachment(FirstPersonArms, TEXT("hand_l"));
	// Fit the pouch between the curled fingertips and thumb of the rifle grip.
	TreatmentPouch->SetRelativeLocation(FVector(5.9, -3.93, -3.2));
	TreatmentPouch->SetRelativeRotation(FRotationMatrix::MakeFromXY(
		FVector(-.269, -.822, -.503), FVector(.612, .257, -.748)).Rotator());
	TreatmentPouch->SetRelativeScale3D(FVector(.13, .07, .045));
	TreatmentPouch->SetOnlyOwnerSee(true);
	TreatmentPouch->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	TreatmentPouch->SetVisibility(false);
	TreatmentPouch->CastShadow = false;
	static ConstructorHelpers::FObjectFinder<UStaticMesh> PouchMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	TreatmentPouch->SetStaticMesh(PouchMesh.Object);
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> PouchFinish(TEXT("/Game/Industrial/Materials/M_SupplyCase.M_SupplyCase"));
	TreatmentPouch->SetMaterial(0, PouchFinish.Object);

	SoundEmitter = CreateDefaultSubobject<USoundRayEmitterComponent>(TEXT("SoundEmitter"));
	SoundEmitter->Volume = WalkFootstepVolume;
	SoundEmitter->RayCount = 8;
	SoundEmitter->RayPitchDegrees = -4.0f;
	SoundEmitter->AttenuationPerMeter = 0.06f;
	SoundEmitter->WallAbsorption = 0.65f;
	SoundEmitter->MaxDistance = WalkFootstepDistance;
	SoundEmitter->MaxReflections = 1;
	SoundEmitter->FootstepInterval = 0.48f;
	SoundEmitter->MinSpeedForFootsteps = 25.0f;
	SoundEmitter->bDrawDebug = false;
	SoundEmitter->SetLaboratoryFootstepDefaults();

	static ConstructorHelpers::FObjectFinder<USkeletalMesh> MannyMesh(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny.SKM_Manny"));
	if (MannyMesh.Succeeded())
	{
		GetMesh()->SetSkeletalMesh(MannyMesh.Object);
		GetMesh()->SetRelativeLocation(FVector(0.0f, 0.0f, -90.0f));
		GetMesh()->SetRelativeRotation(FRotator(0.0f, -90.0f, 0.0f));
		GetMesh()->SetOwnerNoSee(true);
		StealthBallistics::ConfigureMannequinHitMesh(*GetMesh());
	}

	static ConstructorHelpers::FClassFinder<UAnimInstance> MannyAnimBlueprint(TEXT("/Game/Characters/Mannequins/Animations/ABP_Manny"));
	if (MannyAnimBlueprint.Succeeded())
	{
		GetMesh()->SetAnimInstanceClass(MannyAnimBlueprint.Class);
	}

	static ConstructorHelpers::FObjectFinder<USkeletalMesh> ArmsMesh(TEXT("/Game/FirstPersonArms/Character/Mesh/SK_Mannequin_Arms.SK_Mannequin_Arms"));
	if (ArmsMesh.Succeeded())
	{
		FirstPersonArms->SetSkeletalMesh(ArmsMesh.Object);
	}

	static ConstructorHelpers::FObjectFinder<USkeletalMesh> GunMesh(TEXT("/Game/MilitaryWeapSilver/Weapons/Assault_Rifle_A.Assault_Rifle_A"));
	if (GunMesh.Succeeded())
	{
		WeaponMesh->SetSkeletalMesh(GunMesh.Object);
	}

	static ConstructorHelpers::FObjectFinder<UAnimSequence> RifleIdle(TEXT("/Game/FirstPersonArms/Animations/FP_Rifle_Idle.FP_Rifle_Idle"));
	ArmsIdleAnimation = RifleIdle.Object;
	static ConstructorHelpers::FObjectFinder<UAnimSequence> RifleRun(TEXT("/Game/FirstPersonArms/Animations/FP_Rifle_Run.FP_Rifle_Run"));
	ArmsRunAnimation = RifleRun.Object;
	static ConstructorHelpers::FObjectFinder<UAnimSequence> RifleFire(TEXT("/Game/FirstPersonArms/Animations/FP_Rifle_Fire.FP_Rifle_Fire"));
	ArmsFireAnimation = RifleFire.Object;
	static ConstructorHelpers::FObjectFinder<UAnimSequence> RifleReload(TEXT("/Game/FirstPersonArms/Animations/FP_Assault_Rifle_Reload.FP_Assault_Rifle_Reload"));
	WeaponReloadAnimation = RifleReload.Object;
	static ConstructorHelpers::FObjectFinder<USoundBase> RifleReloadSound(TEXT("/Game/MilitaryWeapSilver/Sound/Rifle/Cues/Rifle_Reload_Cue.Rifle_Reload_Cue"));
	ReloadSound = RifleReloadSound.Object;
	static ConstructorHelpers::FObjectFinder<USoundBase> LandingImpact(TEXT("/Game/Audio/Stealth/Landing_Impact.Landing_Impact"));
	LandingSound = LandingImpact.Object;
	static ConstructorHelpers::FObjectFinder<USoundBase> RifleFireSound(TEXT("/Game/MilitaryWeapSilver/Sound/Rifle/Cues/RifleA_Fire_Cue.RifleA_Fire_Cue"));
	FireSound = RifleFireSound.Object;
	static ConstructorHelpers::FObjectFinder<UParticleSystem> RifleMuzzleFlash(TEXT("/Game/MilitaryWeapSilver/FX/P_AssaultRifle_MuzzleFlash.P_AssaultRifle_MuzzleFlash"));
	MuzzleFlash = RifleMuzzleFlash.Object;
	ImpactEffects.LoadDefaults();

	NoiseMakerClass = AFallingSoundSphere::StaticClass();
	AmmoInMagazine = MagazineSize;
	CurrentHealth = MaxHealth;
	CreateInputMapping();
}

void AStealthCharacter::BeginPlay()
{
	Super::BeginPlay();
	CurrentHealth = FMath::Max(1.0f, MaxHealth);
	AmmoInMagazine = FMath::Max(1, MagazineSize);
	ReserveAmmo = FMath::Clamp(ReserveAmmo, 0, GetReserveAmmoCapacity());
	if (UMaterialInstanceDynamic* PouchFinish = TreatmentPouch->CreateDynamicMaterialInstance(0))
	{
		PouchFinish->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.19f, 0.04f, 0.03f));
	}
	ApplyInputMapping();
	FirstPersonArms->SetRelativeLocation(HipArmsLocation);
	FirstPersonArms->SetAnimationMode(EAnimationMode::AnimationSingleNode);
	FollowCamera->SetFieldOfView(HipFieldOfView);
	if (ArmsIdleAnimation)
	{
		FirstPersonArms->PlayAnimation(ArmsIdleAnimation, true);
		FirstPersonArms->TickAnimation(0.0f, false);
		FirstPersonArms->RefreshBoneTransforms();
	}
	CalibrateWeapon();
	FirstPersonArms->SetAnimInstanceClass(UStealthArmsAnimInstance::StaticClass());
	FirstPersonArms->AddTickPrerequisiteActor(this);
}

void AStealthCharacter::PawnClientRestart()
{
	Super::PawnClientRestart();
	ApplyInputMapping();
}

void AStealthCharacter::ApplyInputMapping()
{
	if (APlayerController* PlayerController = Cast<APlayerController>(Controller))
	{
		if (ULocalPlayer* LocalPlayer = PlayerController->GetLocalPlayer())
		{
			if (UEnhancedInputLocalPlayerSubsystem* InputSubsystem = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
			{
				InputSubsystem->RemoveMappingContext(InputMappingContext);
				InputSubsystem->AddMappingContext(InputMappingContext, 0);
			}
		}
	}
}

void AStealthCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bIsHiding)
	{
		HidingElapsed += DeltaSeconds;
		if (!CurrentHidingSpot.IsValid()) { ExitHidingSpot(); }
		if (Controller)
		{
			FRotator View = Controller->GetControlRotation();
			if (HidingElapsed < .45f) { View = FMath::RInterpTo(View, HidingView, DeltaSeconds, 10.f); }
			else
			{
				View.Yaw = HidingView.Yaw + FMath::Clamp(FMath::FindDeltaAngleDegrees(HidingView.Yaw, View.Yaw), -32.f, 32.f);
				View.Pitch = FMath::ClampAngle(View.Pitch, -24.f, 24.f);
			}
			Controller->SetControlRotation(View);
		}
	}
	if (CurrentHealth <= 0.0f)
	{
		UpdateDeathPose(DeltaSeconds);
		return;
	}
	if (const AStealthGameMode* GameMode = GetWorld()->GetAuthGameMode<AStealthGameMode>();
		GameMode && GameMode->GetMissionState() != EStealthMissionState::Playing)
	{
		return;
	}
	if (GetCharacterMovement()->IsFalling())
	{
		PeakFallSpeed = FMath::Max(PeakFallSpeed, -GetVelocity().Z);
	}
	HitFeedback = FMath::FInterpConstantTo(HitFeedback, 0.0f, DeltaSeconds, 3.0f);
	HitConfirmSeconds = FMath::Max(0.0f, HitConfirmSeconds - DeltaSeconds);
	AmmoPickupFeedback = FMath::Max(0.0f, AmmoPickupFeedback - DeltaSeconds);
	UpdateHealing(DeltaSeconds);
	UpdateReload(DeltaSeconds);
	bIsAiming = bWantsToAim && !bIsReloading && !IsHealing() && CanPerformMissionAction();
	UpdateMovementState();
	TimeUntilNextShot = FMath::Max(0.0f, TimeUntilNextShot - DeltaSeconds);
	FireAnimationTimeRemaining = FMath::Max(0.0f, FireAnimationTimeRemaining - DeltaSeconds);
	if ((bWantsToFire || bFireBuffered) && TimeUntilNextShot <= 0.0f)
	{
		FireWeapon();
	}
	UpdateFirstPersonAnimation(DeltaSeconds);
	UpdateFirstPersonPose(DeltaSeconds);
}

void AStealthCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	UEnhancedInputComponent* EnhancedInput = CastChecked<UEnhancedInputComponent>(PlayerInputComponent);
	EnhancedInput->BindAction(MoveAction, ETriggerEvent::Triggered, this, &AStealthCharacter::Move);
	EnhancedInput->BindAction(LookAction, ETriggerEvent::Triggered, this, &AStealthCharacter::Look);
	EnhancedInput->BindAction(SprintAction, ETriggerEvent::Started, this, &AStealthCharacter::StartSprint);
	EnhancedInput->BindAction(SprintAction, ETriggerEvent::Completed, this, &AStealthCharacter::StopSprint);
	EnhancedInput->BindAction(SprintAction, ETriggerEvent::Canceled, this, &AStealthCharacter::StopSprint);
	EnhancedInput->BindAction(CrouchAction, ETriggerEvent::Started, this, &AStealthCharacter::ToggleCrouch);
	EnhancedInput->BindAction(InteractAction, ETriggerEvent::Started, this, &AStealthCharacter::Interact);
	EnhancedInput->BindAction(ThrowAction, ETriggerEvent::Started, this, &AStealthCharacter::ThrowNoiseMaker);
	EnhancedInput->BindAction(FireAction, ETriggerEvent::Started, this, &AStealthCharacter::StartFire);
	EnhancedInput->BindAction(FireAction, ETriggerEvent::Completed, this, &AStealthCharacter::StopFire);
	EnhancedInput->BindAction(FireAction, ETriggerEvent::Canceled, this, &AStealthCharacter::StopFire);
	EnhancedInput->BindAction(ReloadAction, ETriggerEvent::Started, this, &AStealthCharacter::ReloadWeapon);
	EnhancedInput->BindAction(AimAction, ETriggerEvent::Started, this, &AStealthCharacter::StartAim);
	EnhancedInput->BindAction(AimAction, ETriggerEvent::Completed, this, &AStealthCharacter::StopAim);
	EnhancedInput->BindAction(AimAction, ETriggerEvent::Canceled, this, &AStealthCharacter::StopAim);
}

void AStealthCharacter::AddNoiseMakers(int32 Amount)
{
	NoiseMakerCount = FMath::Clamp(NoiseMakerCount + Amount, 0, 5);
}

void AStealthCharacter::CreateInputMapping()
{
	InputMappingContext = NewObject<UInputMappingContext>(this, TEXT("StealthInputMapping"));

	MoveAction = NewObject<UInputAction>(this, TEXT("MoveAction"));
	MoveAction->ValueType = EInputActionValueType::Axis2D;

	FEnhancedActionKeyMapping& Forward = InputMappingContext->MapKey(MoveAction, EKeys::W);
	AddSwizzleModifier(InputMappingContext, Forward);
	FEnhancedActionKeyMapping& Backward = InputMappingContext->MapKey(MoveAction, EKeys::S);
	AddSwizzleModifier(InputMappingContext, Backward);
	AddNegatedModifier(InputMappingContext, Backward);
	InputMappingContext->MapKey(MoveAction, EKeys::D);
	FEnhancedActionKeyMapping& Left = InputMappingContext->MapKey(MoveAction, EKeys::A);
	AddNegatedModifier(InputMappingContext, Left);
	InputMappingContext->MapKey(MoveAction, EKeys::Gamepad_Left2D);

	LookAction = NewObject<UInputAction>(this, TEXT("LookAction"));
	LookAction->ValueType = EInputActionValueType::Axis2D;
	InputMappingContext->MapKey(LookAction, EKeys::Mouse2D);
	InputMappingContext->MapKey(LookAction, EKeys::Gamepad_Right2D);

	SprintAction = NewObject<UInputAction>(this, TEXT("SprintAction"));
	SprintAction->ValueType = EInputActionValueType::Boolean;
	InputMappingContext->MapKey(SprintAction, EKeys::LeftShift);
	InputMappingContext->MapKey(SprintAction, EKeys::Gamepad_LeftThumbstick);

	CrouchAction = NewObject<UInputAction>(this, TEXT("CrouchAction"));
	CrouchAction->ValueType = EInputActionValueType::Boolean;
	InputMappingContext->MapKey(CrouchAction, EKeys::LeftControl);
	InputMappingContext->MapKey(CrouchAction, EKeys::C);
	InputMappingContext->MapKey(CrouchAction, EKeys::Gamepad_FaceButton_Right);

	InteractAction = NewObject<UInputAction>(this, TEXT("InteractAction"));
	InteractAction->ValueType = EInputActionValueType::Boolean;
	InputMappingContext->MapKey(InteractAction, EKeys::E);
	InputMappingContext->MapKey(InteractAction, EKeys::Gamepad_FaceButton_Bottom);

	ThrowAction = NewObject<UInputAction>(this, TEXT("ThrowAction"));
	ThrowAction->ValueType = EInputActionValueType::Boolean;
	InputMappingContext->MapKey(ThrowAction, EKeys::Q);
	InputMappingContext->MapKey(ThrowAction, EKeys::Gamepad_RightShoulder);

	FireAction = NewObject<UInputAction>(this, TEXT("FireAction"));
	FireAction->ValueType = EInputActionValueType::Boolean;
	InputMappingContext->MapKey(FireAction, EKeys::LeftMouseButton);
	InputMappingContext->MapKey(FireAction, EKeys::Gamepad_RightTrigger);

	ReloadAction = NewObject<UInputAction>(this, TEXT("ReloadAction"));
	ReloadAction->ValueType = EInputActionValueType::Boolean;
	InputMappingContext->MapKey(ReloadAction, EKeys::R);
	InputMappingContext->MapKey(ReloadAction, EKeys::Gamepad_FaceButton_Left);

	AimAction = NewObject<UInputAction>(this, TEXT("AimAction"));
	AimAction->ValueType = EInputActionValueType::Boolean;
	InputMappingContext->MapKey(AimAction, EKeys::RightMouseButton);
	InputMappingContext->MapKey(AimAction, EKeys::Gamepad_LeftTrigger);
}

void AStealthCharacter::Move(const FInputActionValue& Value)
{
	const FVector2D MovementInput = Value.Get<FVector2D>();
	if (!Controller)
	{
		return;
	}

	const FRotator ControlRotation = Controller->GetControlRotation();
	const FRotator YawRotation(0.0f, ControlRotation.Yaw, 0.0f);
	AddMovementInput(FRotationMatrix(YawRotation).GetUnitAxis(EAxis::X), MovementInput.Y);
	AddMovementInput(FRotationMatrix(YawRotation).GetUnitAxis(EAxis::Y), MovementInput.X);
}

void AStealthCharacter::Look(const FInputActionValue& Value)
{
	const FVector2D LookInput = Value.Get<FVector2D>();
	const AStealthPlayerController* PC = Cast<AStealthPlayerController>(GetController());
	const float AimMultiplier = bIsAiming && PC ? PC->GetAimSensitivityMultiplier() : 1.0f;
	const float Sensitivity = PC ? PC->GetMouseSensitivity() : 1.0f;
	const float Scale = Sensitivity * FMath::Lerp(1.0f, AimMultiplier, AimAlpha);
	AddControllerYawInput(LookInput.X * Scale);
	AddControllerPitchInput(-LookInput.Y * Scale);
}

void AStealthCharacter::StartSprint()
{
	bWantsToSprint = true;
}

void AStealthCharacter::StopSprint()
{
	bWantsToSprint = false;
}

void AStealthCharacter::ToggleCrouch()
{
	if (bIsCrouched)
	{
		UnCrouch();
	}
	else
	{
		Crouch();
	}
}

void AStealthCharacter::Interact()
{
	if (bIsHiding)
	{
		ExitHidingSpot();
		return;
	}
	if (!CanPerformMissionAction() || IsHealing())
	{
		return;
	}
	if (AActor* Target = FindInteractionTarget())
	{
		if (IsHidingSpot(Target))
		{
			EnterHidingSpot(Target);
			return;
		}
		if (const AStealthDoor* Door = Cast<AStealthDoor>(Target); Door && Door->IsAccessDenied()) { return; }
		if (!Target->IsA<AStealthSupplyPickup>()) { CancelReload(); }
		IStealthInteractable::Execute_Interact(Target, this);
	}
}

FText AStealthCharacter::GetAccessWarning() const
{
	if (!CanPerformMissionAction()) { return FText::GetEmpty(); }
	for (TActorIterator<AStealthDoor> It(GetWorld()); It; ++It)
	{
		if (It->ShowsAccessWarningTo(*this)) { return AStealthDoor::AccessDeniedText(); }
	}
	return FText::GetEmpty();
}

FText AStealthCharacter::GetInteractionPrompt() const
{
	if (bIsHiding)
	{
		return NSLOCTEXT("StealthUI", "ExitHidingSpot", "Нажмите E, чтобы выйти из укрытия");
	}
	AActor* Target = CanPerformMissionAction() && !IsHealing() ? FindInteractionTarget() : nullptr;
	if (const AStealthSupplyPickup* Supply = Cast<AStealthSupplyPickup>(Target))
	{
		return Supply->GetPromptFor(*this);
	}
	if (IsHidingSpot(Target))
	{
		return NSLOCTEXT("StealthUI", "EnterHidingSpot", "Спрятаться в шкафу");
	}
	return Target ? IStealthInteractable::Execute_GetInteractionPrompt(Target) : FText::GetEmpty();
}

AActor* AStealthCharacter::FindInteractionTarget() const
{
	FHitResult Hit;
	const FVector Start = FollowCamera->GetComponentLocation();
	const FVector End = Start + GetViewRotation().Vector() * InteractionDistance;
	FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(StealthInteraction), false, this);

	if (GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, QueryParams)
		&& Hit.GetActor()
		&& (Hit.GetActor()->Implements<UStealthInteractable>() || IsHidingSpot(Hit.GetActor())))
	{
		return Hit.GetActor();
	}
	return nullptr;
}

void AStealthCharacter::EnterHidingSpot(AActor* HidingSpot)
{
	if (!IsHidingSpot(HidingSpot) || bIsHiding || !CanPerformMissionAction()) { return; }
	FVector Origin, Extent;
	HidingSpot->GetActorBounds(true, Origin, Extent);
	if (FVector::Dist(GetActorLocation(), Origin) > Extent.Size() + InteractionDistance) { return; }
	FCollisionQueryParams Query(SCENE_QUERY_STAT(HidingEntry), true, this);
	FHitResult Hit;
	if (!GetWorld()->LineTraceSingleByChannel(Hit, FollowCamera->GetComponentLocation(), Origin, ECC_Visibility, Query)
		|| Hit.GetActor() != HidingSpot) { return; }
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It) { It->ObserveHidingEntry(HidingSpot); }
	ReleaseHeldActions();
	CancelReload();
	CancelHealing();
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->DisableMovement();
	// Keep the capsule on the accessible side. Never teleport into the mesh.
	FirstPersonArms->SetHiddenInGame(true, true);
	bIsHiding = true;
	HidingElapsed = 0.f;
	bHidingExposed = false;
	CurrentHidingSpot = HidingSpot;
	HidingView = (GetActorLocation() - Origin).GetSafeNormal2D().Rotation();
	SetHidingAudio(true);
}

bool AStealthCharacter::ExitHidingSpot()
{
	if (!bIsHiding) { return true; }
	FCollisionQueryParams Query(SCENE_QUERY_STAT(HidingExit), false, this);
	if (GetWorld()->OverlapBlockingTestByChannel(GetActorLocation(), GetActorQuat(), ECC_Pawn,
		FCollisionShape::MakeCapsule(GetCapsuleComponent()->GetScaledCapsuleRadius(),
			GetCapsuleComponent()->GetScaledCapsuleHalfHeight()), Query)) { return false; }
	bIsHiding = false;
	CurrentHidingSpot.Reset();
	GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	FirstPersonArms->SetHiddenInGame(false, true);
	SetHidingAudio(false);
	return true;
}

void AStealthCharacter::SetHidingAudio(bool bEnabled)
{
	if (!IsLocallyControlled()) { return; }
	if (bEnabled && !HidingMix)
	{
		HidingMix = NewObject<USoundMix>(this);
		FSoundClassAdjuster Adjuster;
		Adjuster.SoundClassObject = LoadObject<USoundClass>(nullptr, TEXT("/Engine/EngineSounds/Master.Master"));
		Adjuster.VolumeAdjuster = .60f;
		Adjuster.LowPassFilterFrequency = 2400.f;
		Adjuster.bApplyToChildren = true;
		HidingMix->SoundClassEffects.Add(Adjuster);
		HidingMix->FadeInTime = .3f;
		HidingMix->FadeOutTime = .2f;
		UGameplayStatics::PushSoundMixModifier(this, HidingMix);
	}
	else if (!bEnabled && HidingMix)
	{
		UGameplayStatics::PopSoundMixModifier(this, HidingMix);
		HidingMix = nullptr;
	}
}

void AStealthCharacter::EndPlay(const EEndPlayReason::Type Reason)
{
	SetHidingAudio(false);
	Super::EndPlay(Reason);
}

void AStealthCharacter::ThrowNoiseMaker()
{
	if (!CanPerformMissionAction() || IsHealing() || NoiseMakerCount <= 0 || !NoiseMakerClass)
	{
		return;
	}
	CancelReload();

	const FVector Direction = FollowCamera->GetForwardVector();
	const FVector SpawnLocation = FollowCamera->GetComponentLocation() + Direction * 120.0f;
	FActorSpawnParameters SpawnParams;
	SpawnParams.Owner = this;
	SpawnParams.Instigator = this;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;

	if (AFallingSoundSphere* NoiseMaker = GetWorld()->SpawnActor<AFallingSoundSphere>(NoiseMakerClass, SpawnLocation, Direction.Rotation(), SpawnParams))
	{
		NoiseMaker->CollisionComponent->SetPhysicsLinearVelocity(Direction * NoiseMakerThrowSpeed + GetVelocity());
		--NoiseMakerCount;
		if (auto* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>()) { Mission->RecordDecoyUsed(this); }
	}
}

void AStealthCharacter::StartFire()
{
	if (!CanPerformMissionAction() || bIsReloading || IsHealing())
	{
		return;
	}
	bWantsToFire = true;
	if (TimeUntilNextShot <= 0.0f)
	{
		FireWeapon();
	}
	else
	{
		bFireBuffered = AmmoInMagazine > 0;
	}
}

void AStealthCharacter::StopFire()
{
	bWantsToFire = false;
}

void AStealthCharacter::FireWeapon()
{
	bFireBuffered = false;
	if (!CanPerformMissionAction() || bIsReloading || IsHealing() || AmmoInMagazine <= 0)
	{
		bWantsToFire = false;
		return;
	}

	--AmmoInMagazine;
	TimeUntilNextShot = FireInterval;

	if (ArmsFireAnimation)
	{
		FireAnimationTimeRemaining = ArmsFireAnimation->GetPlayLength();
	}
	ArmsState = EStealthArmsState::Fire;
	if (MuzzleFlash)
	{
		UGameplayStatics::SpawnEmitterAttached(MuzzleFlash, WeaponMesh, TEXT("MuzzleFlash"));
	}
	if (FireSound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, FireSound, FollowCamera->GetComponentLocation());
	}

	SoundEmitter->EmitSoundEvent(ESoundEventType::Gunshot, GunshotVolume, GunshotDistance, this);

	const FVector Eye = FollowCamera->GetComponentLocation();
	const FVector Muzzle = WeaponMesh->DoesSocketExist(TEXT("MuzzleFlash"))
		? WeaponMesh->GetSocketLocation(TEXT("MuzzleFlash")) : Eye;
	const float Spread = FMath::Clamp(FMath::Lerp(HipSpreadDegrees, AimSpreadDegrees, AimAlpha), 0.0f, 12.0f);
	const FVector ShotDirection = FMath::VRandCone(FollowCamera->GetForwardVector(), FMath::DegreesToRadians(Spread));
	if (StealthBallistics::Fire(*this, Eye, Muzzle, Eye, ShotDirection, WeaponRange, WeaponDamage, ImpactEffects))
	{
		HitConfirmSeconds = HitConfirmDuration;
	}
}

void AStealthCharacter::ReloadWeapon()
{
	if (!CanPerformMissionAction() || bIsReloading || IsHealing() || AmmoInMagazine >= MagazineSize || ReserveAmmo <= 0)
	{
		return;
	}
	bIsReloading = true;
	ReloadElapsed = 0.0f;
	bWantsToFire = false;
	bFireBuffered = false;
	bIsAiming = false;
	FireAnimationTimeRemaining = 0.0f;
	ArmsState = EStealthArmsState::Reload;
	if (WeaponReloadAnimation)
	{
		WeaponMesh->SetAnimation(WeaponReloadAnimation);
	}
	if (ReloadSound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, ReloadSound, GetActorLocation());
	}
}

void AStealthCharacter::StartAim()
{
	bWantsToAim = CanPerformMissionAction();
	bIsAiming = bWantsToAim && !bIsReloading && !IsHealing();
}

void AStealthCharacter::StopAim()
{
	bIsAiming = false;
	bWantsToAim = false;
}

float AStealthCharacter::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent,
	AController* EventInstigator, AActor* DamageCauser)
{
	if ((!CanPerformMissionAction() && !(bIsHiding && bHidingExposed && CurrentHealth > 0.f))
		|| !FMath::IsFinite(DamageAmount) || DamageAmount <= 0.0f)
	{
		return 0.0f;
	}
	const float AppliedDamage = FMath::Clamp(
		Super::TakeDamage(DamageAmount, DamageEvent, EventInstigator, DamageCauser), 0.0f, CurrentHealth);
	if (AppliedDamage <= 0.0f) { return 0.0f; }
	CancelHealing();
	if (auto* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>()) { Mission->RecordPlayerDamage(this, AppliedDamage); }
	CurrentHealth -= AppliedDamage;
	HitFeedback = FMath::Max(HitFeedback, FMath::GetMappedRangeValueClamped(
		FVector2D(1.0f, 35.0f), FVector2D(0.35f, 1.0f), AppliedDamage));
	if (CurrentHealth <= 0.0f)
	{
		DeathCameraStart = FollowCamera->GetComponentRotation();
		DeathArmsStart = FirstPersonArms->GetRelativeLocation();
		FollowCamera->bUsePawnControlRotation = false;
		FollowCamera->SetWorldRotation(DeathCameraStart);
		StopMissionActions();
		if (AStealthGameMode* GameMode = GetWorld()->GetAuthGameMode<AStealthGameMode>())
		{
			GameMode->DefeatPlayer(this);
		}
	}
	return AppliedDamage;
}

void AStealthCharacter::UpdateDeathPose(float DeltaSeconds)
{
	DeathElapsed += DeltaSeconds;
	const float Alpha = FMath::SmoothStep(0.0f, DeathPresentationDuration, DeathElapsed);
	FollowCamera->SetWorldRotation(DeathCameraStart + FRotator(-18.0f, 0.0f, 16.0f) * Alpha);
	FirstPersonArms->SetRelativeLocation(DeathArmsStart - FVector(10.0f, 0.0f, 48.0f) * Alpha);
}

bool AStealthCharacter::CanPerformMissionAction() const
{
	if (bIsHiding) { return false; }
	const AStealthGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AStealthGameMode>() : nullptr;
	return CurrentHealth > 0.0f && (!GameMode ||
		(GameMode->GetMissionState() == EStealthMissionState::Playing && !GameMode->IsActorProtected(this)));
}

void AStealthCharacter::ReleaseHeldActions()
{
	bWantsToFire = false;
	bFireBuffered = false;
	bWantsToSprint = false;
	StopAim();
}

void AStealthCharacter::StopMissionActions()
{
	ReleaseHeldActions();
	CancelReload();
	CancelHealing();
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->DisableMovement();
	SoundEmitter->SetComponentTickEnabled(false);
}

void AStealthCharacter::UpdateFirstPersonAnimation(float DeltaSeconds)
{
	ArmsState = IsHealing() ? EStealthArmsState::Heal
		: bIsReloading ? EStealthArmsState::Reload
		: FireAnimationTimeRemaining > 0.0f ? EStealthArmsState::Fire
		: bIsAiming ? EStealthArmsState::Aim
		: bIsCrouched ? EStealthArmsState::Crouch
		: GetVelocity().SizeSquared2D() > FMath::Square(20.0f) ? EStealthArmsState::Run : EStealthArmsState::Idle;
}

void AStealthCharacter::UpdateMovementState()
{
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	const bool bHealing = IsHealing();
	if (bIsCrouched)
	{
		Movement->MaxWalkSpeed = bHealing ? CrouchSpeed * 0.65f
			: bIsAiming ? FMath::Min(CrouchSpeed, AimCrouchSpeed) : CrouchSpeed;
		Movement->MaxWalkSpeedCrouched = Movement->MaxWalkSpeed;
		SoundEmitter->Volume = CrouchFootstepVolume;
		SoundEmitter->MaxDistance = CrouchFootstepDistance;
		SoundEmitter->FootstepInterval = 0.62f;
		SoundEmitter->FootstepPlaybackVolume = 0.30f;
		return;
	}

	const bool bCanSprint = bWantsToSprint && !bIsAiming && !bIsReloading && !bHealing && GetVelocity().SizeSquared2D() > 1.0f;
	Movement->MaxWalkSpeed = bIsAiming ? FMath::Min(WalkSpeed, AimWalkSpeed)
		: bHealing ? WalkSpeed * 0.42f : bIsReloading ? WalkSpeed * 0.7f : bCanSprint ? SprintSpeed : WalkSpeed;
	SoundEmitter->Volume = bCanSprint ? SprintFootstepVolume : WalkFootstepVolume;
	SoundEmitter->MaxDistance = bCanSprint ? SprintFootstepDistance : WalkFootstepDistance;
	SoundEmitter->FootstepInterval = bCanSprint ? 0.32f : 0.48f;
	SoundEmitter->FootstepPlaybackVolume = bCanSprint ? 0.88f : 0.62f;
}

void AStealthCharacter::CalibrateWeapon()
{
	// Assault_Rifle_A points along model +Y. The old GripPoint socket was authored for SK_FPGun.
	const FTransform Hand = FirstPersonArms->GetSocketTransform(TEXT("hand_r"), RTS_World);
	RestGrip = FirstPersonArms->GetSocketTransform(TEXT("hand_r"), RTS_Component);
	const FTransform OldGrip = FirstPersonArms->GetSocketTransform(TEXT("GripPoint"), RTS_World).GetRelativeTransform(Hand);
	const FQuat WeaponWorldRotation = FRotationMatrix::MakeFromYZ(FollowCamera->GetForwardVector(), FollowCamera->GetUpVector()).ToQuat();
	const FQuat GripRotation = Hand.GetRotation().Inverse() * WeaponWorldRotation * WeaponGripTransform.GetRotation();
	const FVector ModelGrip = WeaponMesh->GetSocketTransform(TEXT("Grip_Bone"), RTS_Component).GetLocation();
	WeaponMesh->AttachToComponent(FirstPersonArms, FAttachmentTransformRules::SnapToTargetNotIncludingScale, TEXT("hand_r"));
	WeaponMesh->SetRelativeTransform(FTransform(GripRotation,
		OldGrip.GetLocation() + WeaponGripTransform.GetLocation() - GripRotation.RotateVector(ModelGrip), WeaponGripTransform.GetScale3D()));
	RebuildAimArmsTransform();
}

void AStealthCharacter::RebuildAimArmsTransform()
{
	if (!WeaponMesh || !FirstPersonArms) { return; }
	const FTransform WeaponInArms = GetWeaponInHand() * RestGrip;
	const FQuat DesiredCameraRotation = FRotationMatrix::MakeFromYZ(FVector::ForwardVector, FVector::UpVector).ToQuat();
	const FQuat ArmsRotation = DesiredCameraRotation * WeaponInArms.GetRotation().Inverse();
	const FVector ArmsLocation = FVector(AimSightDistance, 0, 0) - ArmsRotation.RotateVector(WeaponInArms.TransformPosition(IronSightLocation));
	AimArmsTransform = FTransform(ArmsRotation, ArmsLocation);
}

FTransform AStealthCharacter::GetWeaponToArmsTransform() const
{
	return WeaponMesh && FirstPersonArms
		? WeaponMesh->GetComponentTransform().GetRelativeTransform(FirstPersonArms->GetComponentTransform())
		: FTransform::Identity;
}

void AStealthCharacter::UpdateFirstPersonPose(float DeltaSeconds)
{
	AimAlpha = FMath::FInterpTo(AimAlpha, bIsAiming ? 1.0f : 0.0f, DeltaSeconds, AimInterpSpeed);
	CrouchAlpha = FMath::FInterpTo(CrouchAlpha, bIsCrouched ? 1.0f : 0.0f, DeltaSeconds, 9.0f);
	FollowCamera->SetFieldOfView(bIsHiding ? FMath::FInterpTo(FollowCamera->FieldOfView, 58.f, DeltaSeconds, 8.f)
		: FMath::Lerp(HipFieldOfView, AimFieldOfView, AimAlpha));
	FTransform Target;
	Target.Blend(FTransform(FQuat::Identity, HipArmsLocation), AimArmsTransform, AimAlpha);
	FVector Offset(0, -CrouchAlpha, -2.0f * CrouchAlpha);
	Offset *= 1.0f - AimAlpha;
	const float Reload = GetReloadProgress();
	const float TargetTilt = FMath::SmoothStep(0.f, .16f, Reload) * (1.f - FMath::SmoothStep(.82f, 1.f, Reload));
	ReloadPoseTilt = FMath::FInterpTo(ReloadPoseTilt, TargetTilt, DeltaSeconds, 18.0f);
	const float Heal = GetHealingProgress();
	const float TargetHealingPose = FMath::SmoothStep(0.0f, 0.23f, Heal) * (1.0f - FMath::SmoothStep(0.76f, 1.0f, Heal));
	HealingPoseWeight = FMath::FInterpTo(HealingPoseWeight, TargetHealingPose, DeltaSeconds, 16.0f);
	// Give the supporting arm some weight as it pulls the magazine and seats it again.
	const float Pull = FMath::SmoothStep(.2f, .34f, Reload) * (1.f - FMath::SmoothStep(.34f, .55f, Reload));
	const float Seat = FMath::SmoothStep(.67f, .76f, Reload) * (1.f - FMath::SmoothStep(.76f, .84f, Reload));
	Offset += FVector(7, -5, 10) * ReloadPoseTilt + FVector(0, -.5, 1.2) * (Seat - Pull);
	Offset += FVector(5, 6, -6) * HealingPoseWeight;
	Offset += FVector(-1.5f, 0.0f, -2.0f) * HitFeedback;
	// A short, damped kick at the grip keeps the optics usable during a burst.
	const float Age = GetShotAnimationAge();
	const float Kick = FMath::SmoothStep(0.f, .035f, Age) * (1.f - FMath::SmoothStep(.035f, .15f, Age));
	Offset.X -= Kick * FMath::Lerp(1.6f, .8f, AimAlpha);
	const float Sprint = FMath::SmoothStep(WalkSpeed, SprintSpeed, float(GetVelocity().Size2D())) * (1.f - AimAlpha);
	const float Rise = Kick * FMath::Lerp(1.35f, .45f, AimAlpha) + .85f * (Seat - Pull) - 4.5f * Sprint;
	// Rotate around the grip, not the skeleton origin at the character's feet.
	const FVector Pivot = RestGrip.GetLocation();
	const FVector PivotInCamera = Target.TransformPosition(Pivot);
	const FQuat TiltedRotation = FQuat(FRotator(Rise, 0, 0))
		* FQuat::Slerp(FQuat::Identity, FQuat(FRotator(-16, 10, 14)), HealingPoseWeight)
		* FQuat::Slerp(FQuat::Identity, FQuat(FRotator(-5, -19, 39)), ReloadPoseTilt) * Target.GetRotation();
	Target.SetRotation(TiltedRotation);
	Target.SetLocation(PivotInCamera - TiltedRotation.RotateVector(Pivot));
	Target.AddToTranslation(Offset);
	if (const USkeletalMesh* Rifle = WeaponMesh->GetSkeletalMeshAsset(); Rifle &&
		(bIsReloading || ReloadPoseTilt > 0.01f || HealingPoseWeight > 0.01f))
	{
		const FBoxSphereBounds Bounds = Rifle->GetImportedBounds().TransformBy(GetWeaponInHand() * RestGrip * Target);
		const double RearDepth = Bounds.Origin.X - Bounds.BoxExtent.X;
		const double Clearance = GEngine->NearClipPlane + 2.0;
		Target.AddToTranslation(FVector(FMath::Max(0.0, Clearance - RearDepth), 0, 0));
	}
	FirstPersonArms->SetRelativeTransform(Target);
}

FVector AStealthCharacter::GetMagazineGripLocation() const
{
	if (!WeaponMesh->DoesSocketExist(TEXT("Clip_Bone"))) { return MagazineGripLocation; }
	const FVector Clip = WeaponMesh->GetSocketTransform(TEXT("Clip_Bone"), RTS_Component).GetLocation();
	return Clip + FVector(5.0, -3.0, -6.0);
}

float AStealthCharacter::GetReloadProgress() const
{
	return bIsReloading ? FMath::Clamp(ReloadElapsed / FMath::Max(0.2f, ReloadDuration), 0.0f, 1.0f) : 0.0f;
}

bool AStealthCharacter::TryResupplyAmmo(int32 Amount)
{
	if (!CanPerformMissionAction() || IsHealing() || Amount <= 0) { return false; }
	const int32 Added = FMath::Min(Amount, GetReserveAmmoCapacity() - ReserveAmmo);
	if (Added <= 0) { return false; }
	ReserveAmmo += Added;
	LastAmmoPickup = Added;
	AmmoPickupFeedback = 1.6f;
	return true;
}

bool AStealthCharacter::TryStartHealing(AStealthSupplyPickup& Supply)
{
	if (!CanPerformMissionAction() || IsHealing() || GetHealthFraction() >= 1.0f ||
		Supply.GetKind() != EStealthSupplyKind::Medkit ||
		FVector::DistSquared(FollowCamera->GetComponentLocation(), Supply.GetActorLocation()) > FMath::Square(InteractionDistance + 15.0f))
	{
		return false;
	}
	CancelReload();
	ReleaseHeldActions();
	FireAnimationTimeRemaining = 0.0f;
	HealingElapsed = 0.0f;
	HealingSupply = &Supply;
	return true;
}

float AStealthCharacter::GetHealingProgress() const
{
	return IsHealing() ? FMath::Clamp(HealingElapsed / HealingDuration, 0.0f, 1.0f) : 0.0f;
}

void AStealthCharacter::CancelHealing()
{
	HealingSupply.Reset();
	HealingElapsed = 0.0f;
	TreatmentPouch->SetVisibility(false);
}

void AStealthCharacter::UpdateHealing(float DeltaSeconds)
{
	AStealthSupplyPickup* Supply = HealingSupply.Get();
	if (!Supply || !CanPerformMissionAction() ||
		FVector::DistSquared(FollowCamera->GetComponentLocation(), Supply->GetActorLocation()) > FMath::Square(InteractionDistance + 55.0f))
	{
		if (HealingElapsed > 0.0f || Supply) { CancelHealing(); }
		return;
	}
	HealingElapsed += DeltaSeconds;
	if (HealingElapsed >= HealingDuration)
	{
		CurrentHealth = FMath::Min(MaxHealth, CurrentHealth + FMath::Max(0.0f, Supply->GetHealingAmount()));
		CancelHealing();
		Supply->Consume(*this);
	}
	else
	{
		const float Progress = GetHealingProgress();
		TreatmentPouch->SetVisibility(Progress > 0.19f && Progress < 0.78f);
	}
}

float AStealthCharacter::GetShotAnimationAge() const
{
	return FireAnimationTimeRemaining > 0.0f && ArmsFireAnimation
		? ArmsFireAnimation->GetPlayLength() - FireAnimationTimeRemaining : BIG_NUMBER;
}

void AStealthCharacter::CancelReload()
{
	if (bIsReloading)
	{
		bIsReloading = false;
		ReloadElapsed = 0.0f;
		WeaponMesh->SetAnimation(nullptr);
		WeaponMesh->RefreshBoneTransforms();
	}
}

void AStealthCharacter::UpdateReload(float DeltaSeconds)
{
	if (!bIsReloading)
	{
		return;
	}
	ReloadElapsed += DeltaSeconds;
	if (ReloadElapsed >= FMath::Max(0.2f, ReloadDuration))
	{
		const int32 AmmoToLoad = FMath::Min(FMath::Max(0, MagazineSize - AmmoInMagazine), ReserveAmmo);
		AmmoInMagazine += AmmoToLoad;
		ReserveAmmo -= AmmoToLoad;
		CancelReload();
	}
	else if (WeaponReloadAnimation)
	{
		// The magazine and the support hand follow the same reload clock.
		WeaponMesh->SetPosition(GetReloadProgress() * WeaponReloadAnimation->GetPlayLength(), false);
		WeaponMesh->RefreshBoneTransforms();
	}
}

bool AStealthCharacter::CanJumpInternal_Implementation() const
{
	return false;
}

void AStealthCharacter::OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode)
{
	Super::OnMovementModeChanged(PrevMovementMode, PreviousCustomMode);
	if (GetCharacterMovement()->IsFalling() && PrevMovementMode != MOVE_Falling)
	{
		PeakFallSpeed = FMath::Max(0.0f, -GetVelocity().Z);
	}
}

void AStealthCharacter::Landed(const FHitResult& Hit)
{
	const float ImpactSpeed = FMath::Max(PeakFallSpeed, -GetVelocity().Z);
	Super::Landed(Hit);
	PeakFallSpeed = 0.0f;
	LastLandingStrength = 0.0f;
	const AStealthGameMode* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>();
	if (CurrentHealth <= 0.0f || ImpactSpeed < MinLandingSpeed
		|| (Mission && Mission->GetMissionState() != EStealthMissionState::Playing))
	{
		return;
	}
	const float ImpactAlpha = FMath::GetMappedRangeValueClamped(
		FVector2D(MinLandingSpeed, FMath::Max(MinLandingSpeed + 1.0f, HardLandingSpeed)), FVector2D(0, 1), ImpactSpeed);
	LastLandingStrength = FMath::Lerp(0.18f, 1.2f, ImpactAlpha * ImpactAlpha);
	if (LandingSound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, LandingSound, GetActorLocation(),
			FMath::Clamp(LastLandingStrength, 0.18f, 1.0f), FMath::Lerp(1.12f, 0.82f, ImpactAlpha));
	}
	SoundEmitter->EmitSoundEvent(ESoundEventType::Landing, LastLandingStrength,
		FMath::Lerp(SoftLandingDistance, HardLandingDistance, ImpactAlpha * ImpactAlpha), this);
}
