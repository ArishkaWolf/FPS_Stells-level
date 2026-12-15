#include "StealthKeycard.h"

#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "StealthCharacter.h"
#include "StealthGameMode.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
void AddKeycardPart(AActor& Owner, FName Name, const FVector& Position, const FVector& SizeCm,
	UMaterialInterface* Material, const FRotator& Rotation = FRotator::ZeroRotator)
{
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	auto* Part = Owner.CreateDefaultSubobject<UStaticMeshComponent>(Name);
	Part->SetupAttachment(Owner.GetRootComponent());
	Part->SetStaticMesh(Cube.Object);
	Part->SetMaterial(0, Material);
	Part->SetRelativeLocationAndRotation(Position, Rotation);
	Part->SetRelativeScale3D(SizeCm / 100.0);
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Part->SetCanEverAffectNavigation(false);
}
}

AStealthKeycard::AStealthKeycard()
{
	auto* Target = CreateDefaultSubobject<UBoxComponent>(TEXT("LootTarget"));
	SetRootComponent(Target);
	Target->InitBoxExtent(FVector(24, 24, 18));
	Target->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Target->SetCollisionResponseToAllChannels(ECR_Ignore);
	Target->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Target->SetCanEverAffectNavigation(false);

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> CardFinish(TEXT("/Game/Laboratory/Materials/M_StripeAmber.M_StripeAmber"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> StripeFinish(TEXT("/Game/Industrial/Materials/M_MatteSteel.M_MatteSteel"));
	AddKeycardPart(*this, TEXT("Card"), FVector(0, 0, -8), FVector(13, 8.5, 1.2), CardFinish.Object);
	AddKeycardPart(*this, TEXT("Stripe"), FVector(0, -2, -7.3), FVector(12, 2, .2), StripeFinish.Object);
}

AStealthKeycardStand::AStealthKeycardStand()
{
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("DeskMount")));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Shell(TEXT("/Game/Laboratory/Materials/M_Graphite.M_Graphite"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Trim(TEXT("/Game/Laboratory/Materials/M_Brushed.M_Brushed"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Lamp(TEXT("/Game/Laboratory/Materials/M_LampTeal.M_LampTeal"));
	AddKeycardPart(*this, TEXT("Foot"), FVector(0, 0, 1.25), FVector(25, 18, 2.5), Shell.Object);
	AddKeycardPart(*this, TEXT("LightStrip"), FVector(0, 9, 1.25), FVector(18, .2, .5), Lamp.Object);
	const FRotator Tilt(0, 0, 50);
	const FVector Center(0, 0, 8.2);
	AddKeycardPart(*this, TEXT("Backing"), Center, FVector(20, 15, 1.6), Trim.Object, Tilt);
	AddKeycardPart(*this, TEXT("Retainer"), Center + Tilt.RotateVector(FVector(0, 4.8, 1.7)), FVector(16, 1, 2), Shell.Object, Tilt);

	auto* Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("DeskLight"));
	Light->SetupAttachment(RootComponent);
	Light->SetRelativeLocation(FVector(0, 17, 24));
	Light->SetLightColor(FLinearColor(.55f, .9f, .84f));
	Light->SetIntensity(3.0f);
	Light->SetAttenuationRadius(60.0f);
	Light->SetCastShadows(false);
}

bool AStealthKeycard::IsSpare() const
{
	return Cast<AStealthKeycardStand>(GetAttachParentActor()) != nullptr;
}

void AStealthKeycard::Interact_Implementation(AStealthCharacter* InteractingCharacter)
{
	if (AStealthGameMode* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>())
	{
		Mission->CollectKeycard(InteractingCharacter);
	}
}

FText AStealthKeycard::GetInteractionPrompt_Implementation() const
{
	return IsSpare() ? NSLOCTEXT("StealthUI", "SpareKeycard", "Взять запасной пропуск в аналитическую")
		: NSLOCTEXT("StealthUI", "LootKeycard", "Забрать пропуск охранника");
}
