#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerInput.h"
#include "GameFramework/PlayerStart.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "NavigationSystem.h"
#include "SoundHearingNPC.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthDoor.h"
#include "StealthExitZone.h"
#include "StealthGameMode.h"
#include "StealthKeycard.h"
#include "StealthObjective.h"
#include "StealthPatrolPoint.h"
#include "Tests/AutomationCommon.h"

namespace StealthWalkthrough
{
enum class EWalkAction : uint8
{
	Move, Stand, Crouch, Wait, Until, WaitForTurn, Collect, Upload, Distract, TakeSpare,
	OpenArchive, Verify, OpenServer, CloseServer, Extract
};

struct FWalkStep
{
	FWalkStep(double X, double Y) : Point(X,Y) {}
	FWalkStep(EWalkAction InAction, const TCHAR* InLabel, float InSeconds = 0.f) : Action(InAction), Label(InLabel), Seconds(InSeconds) {}

	FVector2D Point = FVector2D::ZeroVector;
	EWalkAction Action = EWalkAction::Move;
	const TCHAR* Label = TEXT("Move");
	float Seconds = 0.f;
};

// Centimetres on ResearchFacility. Only the horizontal input direction is driven.
// The capsule, collision, acceleration, door leaves and every patrol run normally.
const FWalkStep Route[] = {
	// Reach the server from the technical passage, keeping the screens between us and Maintenance.
	{EWalkAction::Until, TEXT("Observe from airlock"), 1.f},
	{400,2660}, {400,3295}, {1120,3295}, {1470,3100}, {1920,3100}, {2250,3290},
	{3230,3290}, {3780,3100}, {4260,3100}, {4520,3300}, {4900,3300}, {4900,2855},
	{4780,2855}, {4530,2855}, {4530,2712}, {4408,2712}, {EWalkAction::Collect, TEXT("Server data")},

	// Leave via lab B and cross before Gate turns east. Stay low along the dispatcher desks.
	{EWalkAction::Stand, TEXT("Lab B")}, {4230,2712}, {4230,2070}, {3400,2070}, {3400,1700},
	{2970,1640}, {EWalkAction::Crouch, TEXT("Dispatcher approach")}, {2500,1580}, {2490,1430},
	{2390,1220}, {2095,1220}, {2095,820}, {2275,826}, {EWalkAction::Upload, TEXT("Dispatcher upload")},
	{2110,700}, {EWalkAction::Distract, TEXT("Throw decoy away from side passage")},
	{EWalkAction::Stand, TEXT("Security side passage")}, {1800,700}, {1745,844},
	{EWalkAction::TakeSpare, TEXT("Security 06 spare")}, {1800,700}, {2095,700}, {2095,1220},
	{2490,1220}, {EWalkAction::Crouch, TEXT("Return to dispatcher")},

	// Courtyard turns towards the labs and Gate is still at the west end.
	{2670,1300}, {EWalkAction::WaitForTurn, TEXT("Wait for corridor window"), 71.05f},
	{2530,1390}, {2530,1570}, {5050,1700}, {EWalkAction::OpenArchive, TEXT("Archive door")},
	{EWalkAction::Wait, TEXT("Clear swinging door"), .85f}, {5820,1640},
	{EWalkAction::Verify, TEXT("Archive verification and Hunted")},

	// Stay out of the doorway during Hunted. Break the line of sight back to the plant.
	{5640,1300}, {EWalkAction::Wait, TEXT("Wait inside archive"), 26.f},
	{5520,1700}, {4540,1720}, {EWalkAction::OpenServer, TEXT("Enter server room")},
	{EWalkAction::Wait, TEXT("Clear server door"), .9f}, {4540,2170},
	{EWalkAction::CloseServer, TEXT("Close server door")},

	// Cross behind Maintenance on the next lab inspection, then let Gate turn away.
	{4540,2855}, {4900,2855}, {EWalkAction::Wait, TEXT("Wait behind racks"), 23.f},
	{4900,3300}, {4520,3300}, {4260,3100}, {3780,3100}, {3230,3290},
	{EWalkAction::Stand, TEXT("Leave technical corridor")}, {2250,3290}, {1920,3100},
	{1470,3100}, {1120,3295}, {400,3295}, {400,2660}, {EWalkAction::Crouch, TEXT("Return to airlock")},
	{630,2220}, {EWalkAction::Wait, TEXT("Wait behind partition"), 3.f}, {630,1840}, {505,1630},
	{505,1200}, {EWalkAction::Stand, TEXT("Exit approach")}, {EWalkAction::Extract, TEXT("Evacuate")}
};

class FStealthWalk : public IAutomationLatentCommand
{
public:
	explicit FStealthWalk(FAutomationTestBase& InTest) : Test(InTest)
	{
		// Run the entire world at the same simulation step as the route suite, even in an interactive editor.
		FApp::SetFixedDeltaTime(1.0 / 30.0);
		FApp::SetUseFixedTimeStep(true);
	}

	~FStealthWalk() override
	{
		FApp::SetUseFixedTimeStep(bPreviousFixed);
		FApp::SetFixedDeltaTime(PreviousDelta);
	}

	bool Update() override
	{
		auto* World = AutomationCommon::GetAnyGameWorld();
		if (FPlatformTime::Seconds() - Start > 360) { Test.AddError(TEXT("PIE walkthrough timed out")); return true; }
		if (!World || World->WorldType != EWorldType::PIE || !World->HasBegunPlay()) { return false; }
		auto* PC = World->GetFirstPlayerController();
		auto* Player = PC ? Cast<AStealthCharacter>(PC->GetPawn()) : nullptr;
		auto* Mission = World->GetAuthGameMode<AStealthLaboratoryGameMode>();
		if (!Player || !Mission || World->GetTimeSeconds() < .5f) { return false; }
		const float Time = World->GetTimeSeconds();
		const FVector Here = Player->GetActorLocation();
		if (Guards.IsEmpty())
		{
			if (UNavigationSystemV1::IsNavigationBeingBuiltOrLocked(World)) { return false; }
			for (TActorIterator<ASoundHearingNPC> It(World); It; ++It) { Guards.Add(*It); }
			for (TActorIterator<AStealthObjective> It(World); It; ++It) { Data = *It; }
			for (TActorIterator<AStealthOperationsTerminal> It(World); It; ++It)
			{
				if (It->bVerifiesArchive) { Archive = *It; }
				else { Upload = *It; }
			}
			for (TActorIterator<AStealthKeycard> It(World); It; ++It) { if (It->IsSpare()) { Card = *It; } }
			for (TActorIterator<AStealthDoor> It(World); It; ++It)
			{
				if (It->bRequiresKeycard) { Door = *It; }
				else if (It->GetActorLocation().Y > 1800) { Server = *It; }
			}
			for (TActorIterator<AStealthExitZone> It(World); It; ++It) { Exit = *It; }
			TActorIterator<APlayerStart> Spawn(World);
			if (!Spawn || FVector::Dist2D(Spawn->GetActorLocation(), Here) > 30 || Guards.Num() != 5 ||
				!Data.IsValid() || !Archive.IsValid() || !Upload.IsValid() || !Card.IsValid() ||
				!Door.IsValid() || Door->IsOpen() || !Server.IsValid() || Server->IsOpen() || !Exit.IsValid() ||
				Mission->GetMissionStep() != EStealthMissionStep::RetrieveData || Mission->HasKeycard() ||
				!Mission->IsActorProtected(Player))
			{
				Test.AddError(FString::Printf(TEXT("Unexpected initial setup at %s"), *Here.ToString()));
				return true;
			}
			Previous = Here;
			Ammo = Player->GetAmmoInMagazine() + Player->GetReserveAmmo();
			Player->Crouch();
		}
		const double Travel = FVector::Dist2D(Previous, Here);
		Distance += Travel;
		if (Player->bIsCrouched) { CrouchedDistance += Travel; }
		Previous = Here;
		const auto& Stats = Mission->GetMissionStats();
		auto Report = [&](const FString& Event)
		{
			FString Line = FString::Printf(TEXT("%.2f\t%d\t%.0f\t%.0f\t%s\t%s\t%d\t%d"), Time, Node, Here.X, Here.Y,
				Player->bIsCrouched ? TEXT("low") : TEXT("up"), *Event, Stats.VisualSuspicions, Stats.DecoysUsed);
			for (auto& Ref : Guards)
			{
				const auto* Guard = Ref.Get();
				const auto* AI = Guard ? Cast<AStealthAIController>(Guard->GetController()) : nullptr;
				if (!AI) { Line += TEXT("\tmissing"); continue; }
				const FVector Pos = Guard->GetActorLocation();
				const auto* Stop = AI->GetPatrolStop();
				Line += FString::Printf(TEXT("\t%s %.0f,%.0f yaw=%.0f %s stop=%d sight=%.2f"), *Guard->PatrolRouteName.ToString(),
					Pos.X, Pos.Y, Guard->GetActorRotation().Yaw, AI->IsSecuritySearch() ? TEXT("Hunted") :
					*StaticEnum<EStealthAIState>()->GetNameStringByValue(int64(AI->GetAIState())),
					Stop ? Stop->Order : -1, AI->GetDetectionLevel());
			}
			Trace += Line + LINE_TERMINATOR;
			if (Event != TEXT(".") && Event != TEXT("Move")) { Test.AddInfo(Line); }
		};
		auto Finish = [&](bool bWon, const FString& Reason)
		{
			const FString Summary = FString::Printf(TEXT("%s at %.2fs (%.0f, %.0f), node %d, %.1fm, crouch %.1fm, ")
				TEXT("detections %d, suspicions %d, neutralizations %d, damage %.2f, decoys %d, peak %.2f by %s at %.2fs, %s, %s"),
				*Reason, Stats.ElapsedSeconds, Here.X, Here.Y, Node, Distance / 100, CrouchedDistance / 100,
				Stats.DetectionEpisodes, Stats.VisualSuspicions, Stats.GuardsNeutralized, Stats.DamageTaken,
				Stats.DecoysUsed, Peak, *Observer.ToString(), PeakTime,
				*StaticEnum<EStealthDifficulty>()->GetNameStringByValue(int64(Mission->GetDifficulty())),
				*StaticEnum<EStealthRating>()->GetNameStringByValue(int64(Mission->GetMissionRating())));
			Report(Summary);
			if (!bWon) { Test.AddError(Summary); }
			const FString File = FPaths::ProjectSavedDir() / TEXT("Automation/FullStealthWalkthrough.tsv");
			if (!FFileHelper::SaveStringToFile(Trace, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				Test.AddError(TEXT("Unable to write ") + File);
			}
			return true;
		};
		for (auto& Ref : Guards)
		{
			const auto* Guard = Ref.Get();
			const auto* AI = Guard ? Cast<AStealthAIController>(Guard->GetController()) : nullptr;
			if (!AI || !AI->IsActorTickEnabled() || !Guard->IsActorTickEnabled() || Guard->IsDead() || Guard->GetShotsFired())
			{
				return Finish(false, TEXT("Inactive, dead or firing patrol"));
			}
			if (AI->GetDetectionLevel() > Peak)
			{
				Peak = AI->GetDetectionLevel();
				Observer = Guard->PatrolRouteName;
				PeakTime = Time;
			}
			if (AI->HasActivePursuit()) { return Finish(false, TEXT("Confirmed chase by ") + Guard->PatrolRouteName.ToString()); }
		}
		if (Time >= Sample) { Report(TEXT(".")); Sample = Time + 1.f; }
		if (Time > 250) { return Finish(false, TEXT("Route timeout")); }
		if (Travel > 60.) { return Finish(false, TEXT("Discontinuous player movement")); }
		if (Player->GetAmmoInMagazine() + Player->GetReserveAmmo() != Ammo)
		{
			return Finish(false, TEXT("Player ammunition changed"));
		}
		if (Stats.DetectionEpisodes || Stats.GuardsNeutralized || Stats.DamageTaken > 0.f ||
			Player->GetHealth() != 100 || Mission->GetMissionState() == EStealthMissionState::Lost)
		{
			return Finish(false, TEXT("Stealth conditions broken"));
		}
		if (Mission->GetMissionState() == EStealthMissionState::Won)
		{
			const bool bComplete = Node == UE_ARRAY_COUNT(Route) - 1 && Mission->CanExtract() &&
				Mission->HasObjective() && Mission->HasUploadedData() && Mission->HasKeycard() &&
				!Mission->IsActorProtected(Player) && CrouchedDistance > 1000 && Stats.DecoysUsed == 1 &&
				Exit.IsValid() && Exit->IsOverlappingActor(Player);
			return Finish(bComplete, bComplete ? TEXT("Victory") : TEXT("Unexpected early finish"));
		}
		if (Time < Resume) { return false; }
		if (bWaitingForTurn)
		{
			// A clock alone cannot tell whether the crossing is clear.
			bool bClear = false;
			for (auto& Ref : Guards)
			{
				if (Ref->PatrolRouteName != TEXT("Courtyard")) { continue; }
				const auto* AI = CastChecked<AStealthAIController>(Ref->GetController());
				bClear = Ref->GetActorForwardVector().Y > .8 && AI->GetAIState() == EStealthAIState::Patrol;
			}
			if (!bClear && Time - Resume > 3.f) { return Finish(false, TEXT("Courtyard never turned away")); }
			if (!bClear) { return false; }
			bWaitingForTurn = false;
		}
		if (Node >= UE_ARRAY_COUNT(Route)) { return Finish(false, TEXT("Exit trigger did not complete mission")); }
		const FWalkStep& Step = Route[Node];
		switch (Step.Action)
		{
		case EWalkAction::Move:
		case EWalkAction::Extract:
		{
			const FVector Goal = Step.Action == EWalkAction::Extract ? Exit->GetActorLocation() : FVector(Step.Point, Here.Z);
			const FVector Delta = Goal - Here;
			if (Delta.Size2D() > (Player->bIsCrouched ? 10 : 17))
			{
				if (Delta.Size2D() + 2 < Best) { Best = Delta.Size2D(); LastProgress = Time; }
				if (Time - LastProgress > 2)
				{
					return Finish(false, FString::Printf(TEXT("Blocked approaching %s"), *Goal.ToString()));
				}
				PC->SetControlRotation(Delta.GetSafeNormal2D().Rotation());
				Player->AddMovementInput(Delta.GetSafeNormal2D());
				return false;
			}
			break;
		}
		case EWalkAction::Until:
		case EWalkAction::WaitForTurn:
			Resume = Step.Seconds;
			bWaitingForTurn = Step.Action == EWalkAction::WaitForTurn;
			break;
		case EWalkAction::Wait: Resume = Time + Step.Seconds; break;
		case EWalkAction::Stand: Player->UnCrouch(); break;
		case EWalkAction::Crouch: Player->Crouch(); break;
		default:
			if (!Use(*PC, *Player, *Mission, Step.Action))
			{
				return Finish(false, FString::Printf(TEXT("Interaction failed: %s (%s)"), Step.Label,
					*Player->GetInteractionPrompt().ToString()));
			}
			break;
		}
		Report(Step.Label);
		Best = BIG_NUMBER;
		++Node;
		return false;
	}

private:
	bool Use(APlayerController& PC, AStealthCharacter& Player, AStealthLaboratoryGameMode& Mission, EWalkAction Action)
	{
		FVector Aim;
		switch (Action)
		{
		case EWalkAction::Collect: Aim = Data->GetActorLocation(); break;
		case EWalkAction::Upload: Aim = Upload->GetActorLocation(); break;
		case EWalkAction::Distract: Aim = {2900,330,155}; break;
		case EWalkAction::TakeSpare:
			if (!Card.IsValid() || Mission.HasKeycard()) { return false; }
			Aim = Card->GetActorLocation() - Card->GetActorUpVector() * 8;
			break;
		case EWalkAction::OpenArchive:
			if (!Mission.HasKeycard() || Door->IsOpen()) { return false; }
			Aim = Door->DoorMesh->GetComponentLocation();
			break;
		case EWalkAction::Verify: Aim = Archive->GetActorLocation(); break;
		case EWalkAction::OpenServer:
		case EWalkAction::CloseServer:
			if (Server->IsOpen() != (Action == EWalkAction::CloseServer)) { return false; }
			Aim = Server->DoorMesh->GetComponentLocation();
			break;
		default: return false;
		}

		const auto* Camera = Player.FindComponentByClass<UCameraComponent>();
		PC.SetControlRotation((Aim - Camera->GetComponentLocation()).Rotation());
		const FKey Key = Action == EWalkAction::Distract ? EKeys::Q : EKeys::E;
		const int32 Before = Player.GetNoiseMakerCount();
		PC.InputKey(FInputKeyParams(Key, IE_Pressed, 1));
		PC.PlayerTick(.016f);
		PC.InputKey(FInputKeyParams(Key, IE_Released, 0));
		PC.PlayerTick(.016f);

		switch (Action)
		{
		case EWalkAction::Collect: return Mission.HasObjective() && Mission.GetMissionStep() == EStealthMissionStep::UploadData;
		case EWalkAction::Upload: return Mission.HasUploadedData() && Mission.GetMissionStep() == EStealthMissionStep::RecoverKeycard;
		case EWalkAction::Distract: return Player.GetNoiseMakerCount() == Before - 1;
		case EWalkAction::TakeSpare: return Mission.HasKeycard() && !Card.IsValid() && Mission.GetMissionStep() == EStealthMissionStep::VerifyArchive;
		case EWalkAction::OpenArchive: return Door->IsOpen();
		case EWalkAction::Verify: return Mission.IsHuntedActive() && Mission.GetMissionStep() == EStealthMissionStep::Extract;
		case EWalkAction::OpenServer: return Server->IsOpen();
		case EWalkAction::CloseServer: return !Server->IsOpen();
		default: return false;
		}
	}

	FAutomationTestBase& Test;
	TArray<TWeakObjectPtr<ASoundHearingNPC>> Guards;
	TWeakObjectPtr<AStealthObjective> Data;
	TWeakObjectPtr<AStealthOperationsTerminal> Archive, Upload;
	TWeakObjectPtr<AStealthKeycard> Card;
	TWeakObjectPtr<AStealthDoor> Door, Server;
	TWeakObjectPtr<AStealthExitZone> Exit;
	FString Trace = TEXT("seconds\tnode\tx\ty\tpose\tevent\tsuspicions\tdecoys\tNPC1\tNPC2\tNPC3\tNPC4\tNPC5\n");
	FName Observer;
	float Peak = 0, PeakTime = 0;
	double CrouchedDistance = 0;
	FVector Previous = FVector::ZeroVector;
	const bool bPreviousFixed = FApp::UseFixedTimeStep();
	const double PreviousDelta = FApp::GetFixedDeltaTime();
	double Start = FPlatformTime::Seconds(), Distance = 0, Best = BIG_NUMBER;
	float Resume = 0, Sample = 0, LastProgress = 0;
	bool bWaitingForTurn = false;
	int32 Node = 0, Ammo = 0;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFullStealthWalkthrough, "FPS_Shooter.Mission.FullStealthWalkthrough",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFullStealthWalkthrough::RunTest(const FString& Parameters)
{
	const auto Walk = MakeShared<StealthWalkthrough::FStealthWalk>(*this);
	if (!AutomationOpenMap(TEXT("/Game/Laboratory/Maps/ResearchFacility"), true)) { return false; }
	FAutomationTestFramework::Get().EnqueueLatentCommand(Walk);
	return true;
}

#endif
