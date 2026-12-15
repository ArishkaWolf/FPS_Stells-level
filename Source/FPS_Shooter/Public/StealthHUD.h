#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "StealthHUD.generated.h"

class AStealthGameMode;
class AStealthCharacter;
class UTexture2D;
class UAudioComponent;

UCLASS()
class FPS_SHOOTER_API AStealthHUD : public AHUD
{
	GENERATED_BODY()

public:
	AStealthHUD();
	virtual void DrawHUD() override;
	virtual void NotifyHitBoxClick(FName BoxName) override;
	bool ShowGuardSubtitle(const FText& Subtitle, float Duration, bool bUrgent);
	void SetGuardVoice(UAudioComponent* Audio);
	FText GetGuardSubtitle() const;

private:
	TWeakObjectPtr<UAudioComponent> GuardVoice;
	FText GuardSubtitle;
	double SubtitleUntil = 0;
	bool bUrgentSubtitle = false;
	void DrawGuardIndicators();
	void DrawMissionResult(const AStealthGameMode& Mission);
	void DrawTacticalMap(const AStealthGameMode& Mission, const AStealthCharacter& Character);

	TArray<FBox2D> MapObstacles;
	FBox2D MapBounds{ForceInit};

	UPROPERTY()
	TObjectPtr<UTexture2D> LaboratoryFloorPlan;
};
