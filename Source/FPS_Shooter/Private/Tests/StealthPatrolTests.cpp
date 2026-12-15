#if WITH_DEV_AUTOMATION_TESTS

#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "SoundHearingNPC.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthGameMode.h"
#include "StealthPatrolPoint.h"
#include "Tests/AutomationCommon.h"

namespace
{
struct FPatrolObservation
{
	TWeakObjectPtr<ASoundHearingNPC> Guard;
	int32 Count = 0;
	int32 Visits = 0;
	const AStealthPatrolPoint* Stop = nullptr;
	float Arrival = 0, First = 0;
	float MinYaw = 0, MaxYaw = 0;
	bool bInspected = false;
};

struct FPatrolCrossing
{
	FName Route;
	int32 StopOrder;
	FVector Start;
	TArray<FVector> Path;
};

class FPatrolCircuitCommand final : public IAutomationLatentCommand
{
public:
	explicit FPatrolCircuitCommand(FAutomationTestBase& InTest) : Test(InTest) {}

	bool Update() override
	{
		if (FPlatformTime::Seconds() - Started > 320)
		{
			Test.AddError(TEXT("Timed out waiting for live patrols"));
			return true;
		}
		UWorld* World = AutomationCommon::GetAnyGameWorld();
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		auto* PC = World->GetFirstPlayerController();
		auto* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		auto* Mission = World->GetAuthGameMode<AStealthGameMode>();
		if (!Mission || !Player) { return false; }
		const float Time = World->GetTimeSeconds();
		if (Routes.IsEmpty())
		{
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It)
			{
				Routes.FindOrAdd(It->PatrolRouteName).Guard = *It;
			}
			for (TActorIterator<AStealthPatrolPoint> It(World); It; ++It)
			{
				if (auto* Route = Routes.Find(It->RouteName)) { ++Route->Count; }
			}
			if (!Test.TestEqual(TEXT("Five live routes"), Routes.Num(), Crossings.Num())) { return true; }
			for (const auto& Crossing : Crossings)
			{
				const auto* Route = Routes.Find(Crossing.Route);
				if (!Test.TestTrue(TEXT("All crossing routes have points"), Route && Route->Count >= 4)) { return true; }
			}
			Player->Crouch();
			InitialDecoys = Player->GetNoiseMakerCount();
		}
		if (Time > 275)
		{
			Test.AddError(FString::Printf(TEXT("Missed crossing %d at %.1fs"), CrossingIndex, Time));
			return true;
		}
		bool bComplete = true;
		for (auto& Pair : Routes)
		{
			auto& Route = Pair.Value;
			const auto* Guard = Route.Guard.Get();
			const auto* AI = Guard ? Cast<AStealthAIController>(Guard->GetController()) : nullptr;
			if (!AI || Guard->IsDead() || AI->GetAIState() != EStealthAIState::Patrol)
			{
				Test.AddError(FString::Printf(TEXT("%s left patrol during crossing %d at %.2f, player %s, guard %s"),
					*Pair.Key.ToString(), CrossingIndex, Time, *Player->GetActorLocation().ToString(),
					Guard ? *Guard->GetActorLocation().ToString() : TEXT("missing")));
				return true;
			}
			for (const auto& Other : Routes)
			{
				if (Pair.Key != Other.Key && Other.Value.Guard.IsValid())
				{
					MinSpacing = FMath::Min(MinSpacing, FVector::Dist2D(Guard->GetActorLocation(), Other.Value.Guard->GetActorLocation()));
				}
			}
			const auto* Stop = AI->GetPatrolStop();
			if (Stop != Route.Stop)
			{
				if (Stop)
				{
					if (!Test.TestEqual(*FString::Printf(TEXT("%s stop order"), *Pair.Key.ToString()), Stop->Order, Route.Visits % Route.Count)) { return true; }
					Test.TestTrue(TEXT("Actually arrived on station"), FVector::Dist2D(Guard->GetActorLocation(), Stop->GetActorLocation()) < 50);
					if (Route.Visits == 0) { Route.First = Time; }
					if (Route.Visits == 2 * Route.Count)
					{
						Test.AddInfo(FString::Printf(TEXT("%s completed two circuits, mean %.2fs, %d stops"),
							*Pair.Key.ToString(), (Time - Route.First) * .5f, Route.Count));
					}
					Route.Arrival = Time;
					Route.MinYaw = Route.MaxYaw = 0;
					Route.bInspected = false;
					++Route.Visits;
				}
				else if (Route.Stop)
				{
					Test.TestTrue(TEXT("Stayed for the configured wait"), Time - Route.Arrival + .12f >= Route.Stop->WaitTime);
					if (Route.Stop->StopBehavior == EPatrolStopBehavior::ScanSector)
					{
						Test.TestTrue(TEXT("Both sides scanned"), Route.MinYaw < -20 && Route.MaxYaw > 20);
					}
					if (Route.Stop->StopBehavior == EPatrolStopBehavior::InspectEquipment)
					{
						Test.TestTrue(TEXT("Faced equipment with inspection clip"), Route.bInspected);
					}
				}
				Route.Stop = Stop;
			}
			if (Stop)
			{
				const float Offset = FMath::FindDeltaAngleDegrees(Stop->GetLookYaw(Guard->GetActorLocation()), float(Guard->GetActorRotation().Yaw));
				Route.MinYaw = FMath::Min(Route.MinYaw, Offset);
				Route.MaxYaw = FMath::Max(Route.MaxYaw, Offset);
				Route.bInspected |= AI->IsInspectingEquipment() && Guard->GetInspectionAnimation() && FMath::Abs(Offset) < 6;
			}
			if (Time - Route.Arrival > 18)
			{
				Test.AddError(FString::Printf(TEXT("%s stuck after %d stops at %s"), *Pair.Key.ToString(), Route.Visits, *Guard->GetActorLocation().ToString()));
				return true;
			}
			bComplete &= Route.Visits > 2 * Route.Count;
		}
		if (!bComplete) { return false; }

		// Stage only the endpoints between independent runs. Keep movement, vision, hearing and all five patrols live.
		const FPatrolCrossing& Crossing = Crossings[CrossingIndex];
		const auto& Window = Routes.FindChecked(Crossing.Route);
		if (Node == INDEX_NONE)
		{
			if (!Window.Stop || Window.Stop->Order != Crossing.StopOrder || Time - Window.Arrival > .15f) { return false; }
			Player->SetActorLocation(Crossing.Start);
			Departure = Time;
			Node = 0;
		}
		if (Time - Departure > 12.0f)
		{
			Test.AddError(FString::Printf(TEXT("%s crossing blocked at %s"), *Crossing.Route.ToString(), *Player->GetActorLocation().ToString()));
			return true;
		}
		const FVector Delta = Crossing.Path[Node] - Player->GetActorLocation();
		if (Delta.Size2D() > 15)
		{
			Player->AddMovementInput(Delta.GetSafeNormal2D());
			return false;
		}
		if (++Node < Crossing.Path.Num()) { return false; }
		Test.TestTrue(TEXT("Crossed in crouch outside start protection"), Player->bIsCrouched && !Mission->IsActorProtected(Player));
		Test.AddInfo(FString::Printf(TEXT("Passed %s in %.2fs at t=%.2fs"), *Crossing.Route.ToString(), Time - Departure, Time));
		Player->GetCharacterMovement()->StopMovementImmediately();
		Player->SetActorLocation(FVector(210,2600,62));
		Node = INDEX_NONE;
		if (++CrossingIndex < Crossings.Num()) { return false; }
		Test.AddInfo(FString::Printf(TEXT("Minimum patrol spacing %.0f cm"), MinSpacing));
		Test.TestTrue(TEXT("No bunching"), MinSpacing > 240);
		Test.TestEqual(TEXT("No distractions used"), Player->GetNoiseMakerCount(), InitialDecoys);
		Test.TestTrue(TEXT("No damage"), Player->GetHealth() == 100);
		return true;
	}

private:
	FAutomationTestBase& Test;
	double Started = FPlatformTime::Seconds();
	double MinSpacing = BIG_NUMBER;
	TMap<FName, FPatrolObservation> Routes;
	int32 CrossingIndex = 0, InitialDecoys = 0, Node = INDEX_NONE;
	float Departure = 0;
	const TArray<FPatrolCrossing> Crossings = {
		{TEXT("Gate"), 1, {630,2240,62}, {{630,1700,62}, {1340,1700,62}}},
		{TEXT("Courtyard"), 3, {2110,2495,62}, {{3220,2495,62}}},
		{TEXT("South"), 2, {2490,1430,62}, {{2390,1220,62}, {2095,1220,62}, {2095,700,62}, {1800,700,62}}},
		{TEXT("Intel"), 3, {4090,1710,62}, {{5030,1710,62}}},
		{TEXT("Maintenance"), 3, {2500,3275,62}, {{3830,3275,62}}}
	};
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStealthPatrolCircuitTest, "FPS_Shooter.NPC.PatrolCircuitsPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FStealthPatrolCircuitTest::RunTest(const FString& Parameters)
{
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FPatrolCircuitCommand(*this));
	return true;
}
#endif
