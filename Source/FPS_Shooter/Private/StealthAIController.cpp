#include "StealthAIController.h"

#include "Components/CapsuleComponent.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationSystem.h"
#include "NPCHearingComponent.h"
#include "SoundHearingNPC.h"
#include "StealthCharacter.h"
#include "StealthGameMode.h"
#include "StealthPatrolPoint.h"

DEFINE_LOG_CATEGORY_STATIC(LogStealthAI, Log, All);

namespace
{
	// Lower body, chest and head, relative to the current capsule center and half-height.
	constexpr float SightSampleHeights[] = { -0.5f, 0.22f, 0.75f };
}

AStealthAIController::AStealthAIController()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.05f;
	bSetControlRotationFromPawnOrientation = false;
}

void AStealthAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	ControlledNPC = Cast<ASoundHearingNPC>(InPawn);
	CheckedBodies.Reset();
	RecentReports.Reset();
	LastReceivedReport = {};
	TimeToBodyScan = 0.f;
	bStoppedForDeath = false;
	bPlayerVisible = false;
	SetActorTickEnabled(true);
	PlayerPawn = UGameplayStatics::GetPlayerPawn(this, 0);
	GatherPatrolPoints();
	DetectionLevel = 0.0f;
	TimeSincePlayerSeen = BIG_NUMBER;
	bHasSoundFocus = false;
	LastProcessedHearingEventId = ControlledNPC.IsValid() && ControlledNPC->HearingComponent
		? ControlledNPC->HearingComponent->HearingEventId : 0;
	SetAIState(EStealthAIState::Patrol);
}

void AStealthAIController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!ControlledNPC.IsValid() || ControlledNPC->IsDead()) { return; }
	if (const AStealthGameMode* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>();
		Mission && Mission->GetMissionState() != EStealthMissionState::Playing)
	{
		StopMovement();
		CancelBurst();
		return;
	}
	if (!PlayerPawn.IsValid()) { PlayerPawn = UGameplayStatics::GetPlayerPawn(this, 0); }
	StateTime += DeltaSeconds;
	TimeUntilNextShot = FMath::Max(0.0f, TimeUntilNextShot - DeltaSeconds);
	TimeUntilMoveRefresh -= DeltaSeconds;
	UpdateSight(DeltaSeconds);
	if (UpdateHidingInspection(DeltaSeconds)) { return; }
	UpdateHearing(DeltaSeconds);
	ScanForBodies(DeltaSeconds);
	UpdateState(DeltaSeconds);
}

FText AStealthAIController::GetStateDisplayName() const
{
	switch (AIState)
	{
	case EStealthAIState::Suspicious: return NSLOCTEXT("StealthAI", "Suspicious", "НАСТОРОЖИЛСЯ");
	case EStealthAIState::Investigate: return NSLOCTEXT("StealthAI", "Investigate", "ПРОВЕРЯЕТ ШУМ");
	case EStealthAIState::Search: return NSLOCTEXT("StealthAI", "Search", "ИЩЕТ");
	case EStealthAIState::Chase: return NSLOCTEXT("StealthAI", "Chase", "ПРЕСЛЕДУЕТ");
	default: return NSLOCTEXT("StealthAI", "Patrol", "ПАТРУЛИРУЕТ");
	}
}

void AStealthAIController::GatherPatrolPoints()
{
	PatrolPoints.Reset();
	if (!ControlledNPC.IsValid() || !GetWorld()) { return; }
	for (TActorIterator<AStealthPatrolPoint> It(GetWorld()); It; ++It)
	{
		if (It->RouteName == ControlledNPC->PatrolRouteName) { PatrolPoints.Add(*It); }
	}
	PatrolPoints.Sort([](const TWeakObjectPtr<AStealthPatrolPoint>& Left, const TWeakObjectPtr<AStealthPatrolPoint>& Right)
	{
		return Left.IsValid() && Right.IsValid() && Left->Order < Right->Order;
	});
	PatrolIndex = PatrolPoints.IsEmpty() ? INDEX_NONE : 0;
}

void AStealthAIController::UpdateSight(float DeltaSeconds)
{
	if (const auto* Player = Cast<AStealthCharacter>(PlayerPawn.Get());
		Player && Player->IsHiding() && HidingTarget.IsValid() && Player->GetHidingSpot() == HidingTarget.Get())
	{
		bPlayerVisible = false;
		TimeSincePlayerSeen += DeltaSeconds;
		return;
	}
	const FPlayerSight Sight = GetVisiblePlayerSamples();
	bPlayerVisible = Sight.VisibleSamples > 0;
	if (const auto* Player = Cast<AStealthCharacter>(PlayerPawn.Get());
		bPlayerVisible && Player && Player->IsEnteringHidingSpot())
	{
		ObserveHidingEntry(Player->GetHidingSpot());
		return;
	}
	if (!bPlayerVisible)
	{
		TimeSincePlayerSeen += DeltaSeconds;
		// Pursuit has its own lost-sight timer, independent of the visual meter.
		DetectionLevel = FMath::Max(0.0f, DetectionLevel - DetectionDecayRate * DeltaSeconds);
		return;
	}

	LastKnownPlayerLocation = Sight.Location;
	LastSeenAt = GetWorld()->GetTimeSeconds();
	TimeSincePlayerSeen = 0.0f;
	DetectionLevel = FMath::Clamp(DetectionLevel + GetSightDetectionRate(Sight) * DeltaSeconds, 0.0f, 1.0f);
	if (AIState == EStealthAIState::Chase) { return; }
	if (DetectionLevel >= 1.0f)
	{
		SetAIState(EStealthAIState::Chase, Sight.Location);
	}
	else if (DetectionLevel >= SuspiciousDetectionThreshold)
	{
		bHasSoundFocus = false;
		if (AIState != EStealthAIState::Suspicious || bSupporting)
		{
			ControlledNPC->Speak(EGuardLine::Suspicion);
			SetAIState(EStealthAIState::Suspicious, Sight.Location);
		}
		else
		{
			SearchOrigin = Sight.Location;
			SetFocalPoint(Sight.Location);
		}
		// Suspicious can also originate from a noise, a body or a partner.
		// Mark the first actual sighting even if the state was already active.
		if (!bVisualSuspicion)
		{
			if (auto* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>()) { Mission->RecordVisualSuspicion(); }
			bVisualSuspicion = true;
		}
	}
}

float AStealthAIController::GetSightDetectionRate(const FPlayerSight& Sight) const
{
	const float Range = FMath::SmoothStep(0.0f, SightRadius, Sight.Distance);
	const float Close = CloseSightDistance > 0.0f
		? FMath::Lerp(CloseSightMultiplier, 1.0f, FMath::SmoothStep(0.0f, CloseSightDistance, Sight.Distance)) : 1.0f;
	const float Angle = FMath::Lerp(PeripheralSightMultiplier, 1.0f, Sight.CenterWeight);
	const float Exposure = FMath::Lerp(SingleSampleMultiplier, 1.0f,
		float(Sight.VisibleSamples - 1) / (UE_ARRAY_COUNT(SightSampleHeights) - 1));
	const float Speed = FMath::Clamp(float(PlayerPawn->GetVelocity().Size2D()) / FMath::Max(FullVisibilitySpeed, 1.0f), 0.0f, 1.0f);
	const ACharacter* PlayerCharacter = Cast<ACharacter>(PlayerPawn.Get());
	const float Posture = PlayerCharacter && PlayerCharacter->bIsCrouched ? CrouchedSightMultiplier : 1.0f;
	return DetectionRate * FMath::Lerp(1.0f, FarSightMultiplier, Range) * Close * Angle * Exposure
		* FMath::Lerp(1.0f, MovingSightMultiplier, Speed) * Posture;
}

void AStealthAIController::UpdateHearing(float DeltaSeconds)
{
	SoundFocus.Age += DeltaSeconds;
	UNPCHearingComponent* Hearing = ControlledNPC->HearingComponent;
	if (!Hearing) { return; }
	FNPCHearingStimulus Sound;
	if (!Hearing->GetBestSound(Sound, LastProcessedHearingEventId, 4.0f)) { return; }
	// Consume each selected observation once: old evidence cannot restart a completed search.
	LastProcessedHearingEventId = Sound.Id;
	if (Sound.Event.EventId.IsValid() && RecentReports.Contains(Sound.Event.EventId)) { return; }
	const AActor* Source = Sound.Event.EventId.IsValid() ? Sound.Event.SourceOwner.Get() : PlayerPawn.Get();
	if (Source && Source->IsA<ASoundHearingNPC>()) { return; }
	if (const AStealthGameMode* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>();
		Mission && Mission->IsActorProtected(Source)) { return; }
	if (bPlayerVisible || Sound.Age > 4.0f) { return; }
	if (Sound.Event.Type == ESoundEventType::ThrownObject && AIState == EStealthAIState::Chase)
	{
		// A thrown decoy can break pursuit once the player has left sight.
		bSearchingForPlayer = false;
		bHasSoundFocus = true;
		SoundFocus = Sound;
		SetAIState(EStealthAIState::Investigate, Sound.Location);
		ReportNoise(Sound);
		return;
	}
	if (AIState == EStealthAIState::Chase) { return; }
	const float Priority = Hearing->GetSoundPriority(Sound);
	if (Priority < SuspiciousSoundThreshold) { return; }
	if (bHasSoundFocus && AIState != EStealthAIState::Patrol)
	{
		// Hysteresis avoids oscillation between similar reflections and footsteps.
		if (Priority < Hearing->GetSoundPriority(SoundFocus) * 1.15f) { return; }
	}
	const bool bSameArea = bHasSoundFocus && FVector::DistSquared2D(SearchOrigin, Sound.Location) < FMath::Square(120.0f);
	bHasSoundFocus = true;
	SoundFocus = Sound;
	if (bSameArea && AIState != EStealthAIState::Patrol
		&& !(AIState == EStealthAIState::Suspicious && Priority >= InvestigateSoundThreshold)) { return; }
	// A sound can redirect a confirmed search but must not erase its pursuit flag.
	const EStealthAIState Reaction = bSearchingForPlayer ? EStealthAIState::Search
		: Priority >= InvestigateSoundThreshold ? EStealthAIState::Investigate : EStealthAIState::Suspicious;
	SetAIState(Reaction, Sound.Location);
	if (Reaction == EStealthAIState::Suspicious) { ControlledNPC->Speak(EGuardLine::Suspicion); }
	if (Reaction == EStealthAIState::Investigate) { ReportNoise(Sound); }
}

void AStealthAIController::UpdateState(float DeltaSeconds)
{
	switch (AIState)
	{
	case EStealthAIState::Patrol:
		UpdatePatrol(DeltaSeconds);
		break;
	case EStealthAIState::Suspicious:
		if (bSupporting)
		{
			if (StateTime >= SupportDuration) { SetAIState(EStealthAIState::Patrol); }
			break;
		}
		if (StateTime >= SuspiciousDuration && !bPlayerVisible)
		{
			SetAIState(EStealthAIState::Investigate, SearchOrigin);
			if (bHasSoundFocus) { ReportNoise(SoundFocus); }
		}
		break;
	case EStealthAIState::Investigate:
		if (HasReachedDestination(SearchOrigin) || (GetMoveStatus() == EPathFollowingStatus::Idle && StateTime >= 5.0f))
		{
			SetAIState(EStealthAIState::Search, SearchOrigin);
		}
		else if (GetMoveStatus() == EPathFollowingStatus::Idle && TimeUntilMoveRefresh <= 0.0f)
		{
			TimeUntilMoveRefresh = 0.4f;
			MoveToLocation(SearchOrigin, 65.0f, true, true, true, false, nullptr, false);
		}
		break;
	case EStealthAIState::Search:
		UpdateSearch(DeltaSeconds);
		break;
	case EStealthAIState::Chase:
		if (TimeSincePlayerSeen > LoseSightDelay || !PlayerPawn.IsValid())
		{
			SetAIState(EStealthAIState::Search, LastKnownPlayerLocation);
			ControlledNPC->Speak(EGuardLine::Lost);
			ShareReport({FGuid::NewGuid(), EGuardObservation::LostContact, ESoundEventType::Interaction,
				LastKnownPlayerLocation, LastSeenAt, .75f});
			break;
		}
		if (bPlayerVisible && FVector::Dist(ControlledNPC->GetActorLocation(), LastKnownPlayerLocation) <= FireRange)
		{
			StopMovement();
			SetTurningInPlace(true);
			SetFocus(PlayerPawn.Get());
			const FVector AimDirection = (LastKnownPlayerLocation - ControlledNPC->GetActorLocation()).GetSafeNormal2D();
			const bool bFacingTarget = FVector::DotProduct(ControlledNPC->GetActorForwardVector(), AimDirection)
				>= FMath::Cos(FMath::DegreesToRadians(10.0f));
			if (bFacingTarget && TimeUntilNextShot <= 0.0f)
			{
				if (ShotsRemainingInBurst == 0) { ShotsRemainingInBurst = FMath::Max(1, BurstSize); }
				if (ControlledNPC->FireWeaponAt(PlayerPawn.Get()))
				{
					--ShotsRemainingInBurst;
					TimeUntilNextShot = ShotsRemainingInBurst > 0 ? BurstShotInterval : BurstPause;
				}
				else { CancelBurst(); }
			}
		}
		else
		{
			CancelBurst();
			ClearFocus(EAIFocusPriority::Gameplay);
			SetTurningInPlace(false);
			if (TimeUntilMoveRefresh <= 0.0f)
			{
				TimeUntilMoveRefresh = 0.2f;
				MoveToLocation(LastKnownPlayerLocation, 65.0f, true, true, true, false, nullptr, false);
			}
		}
		break;
	}
}

bool AStealthAIController::CanTakeSecurityOrder() const
{
	return IsActorTickEnabled() && ControlledNPC.IsValid() && !ControlledNPC->IsDead()
		&& AIState == EStealthAIState::Patrol && !HasActivePursuit() && !bPlayerVisible
		&& !HidingTarget.IsValid() && !bHasSoundFocus;
}

bool AStealthAIController::StartSecuritySearch(TConstArrayView<FVector> Points)
{
	if (!CanTakeSecurityOrder() || Points.IsEmpty()) { return false; }
	// A sweep is a route, not evidence. Never set LastKnownPlayerLocation or bSearchingForPlayer.
	SetAIState(EStealthAIState::Search, Points[0], Points);
	return true;
}

void AStealthAIController::SetAIState(EStealthAIState NewState, const FVector& FocusLocation,
	TConstArrayView<FVector> OrderedPoints)
{
	EndPatrolStop();
	bSecuritySearch = !OrderedPoints.IsEmpty();
	const EStealthAIState PreviousState = AIState;
	bVisualSuspicion = false;
	bSupporting = false;
	if (NewState == EStealthAIState::Patrol || NewState == EStealthAIState::Chase) { bInvestigatingBody = false; }
	CancelBurst();
	if (NewState == EStealthAIState::Chase)
	{
		if (PreviousState != EStealthAIState::Chase)
		{
			if (auto* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>()) { Mission->RecordChaseStart(); }
		}
		HidingTarget.Reset();
		HidingCheckTime = -1.f;
		bSearchingForPlayer = true;
		bHasSoundFocus = false;
		TimeUntilNextShot = FireInterval;
	}
	else if (NewState == EStealthAIState::Patrol)
	{
		HidingTarget.Reset();
		CheckedHidingSpots.Reset();
		HidingCheckTime = -1.f;
		bSearchingForPlayer = false;
		bHasSoundFocus = false;
		DetectionLevel = 0.0f;
		if (ControlledNPC.IsValid() && ControlledNPC->HearingComponent)
		{
			LastProcessedHearingEventId = ControlledNPC->HearingComponent->HearingEventId;
		}
	}
	AIState = NewState;
	ClearFocus(EAIFocusPriority::Gameplay);
	StateTime = 0.0f;
	TimeUntilMoveRefresh = 0.0f;
	PatrolStallTime = 0.0f;
	bSearchLooking = false;
	StopMovement();
	SetTurningInPlace(false);
	if (PreviousState != NewState)
	{
		UE_LOG(LogStealthAI, Verbose, TEXT("%s: %s -> %s"), *GetNameSafe(GetPawn()),
			*UEnum::GetValueAsString(PreviousState), *UEnum::GetValueAsString(NewState));
	}
	if (!ControlledNPC.IsValid()) { return; }
	if (PreviousState == EStealthAIState::Search && NewState == EStealthAIState::Patrol)
	{
		ControlledNPC->Speak(EGuardLine::Clear);
	}
	switch (AIState)
	{
	case EStealthAIState::Patrol:
		ControlledNPC->GetCharacterMovement()->MaxWalkSpeed = ControlledNPC->PatrolSpeed;
		MoveToCurrentPatrolPoint();
		break;
	case EStealthAIState::Suspicious:
		SearchOrigin = FocusLocation;
		SetTurningInPlace(true);
		SetFocalPoint(FocusLocation);
		break;
	case EStealthAIState::Investigate:
		SearchOrigin = FocusLocation;
		ControlledNPC->GetCharacterMovement()->MaxWalkSpeed = ControlledNPC->InvestigateSpeed;
		MoveToLocation(SearchOrigin, 65.0f, true, true, true, false, nullptr, false);
		break;
	case EStealthAIState::Search:
		SearchOrigin = FocusLocation;
		ControlledNPC->GetCharacterMovement()->MaxWalkSpeed = ControlledNPC->InvestigateSpeed;
		if (bSecuritySearch)
		{
			// A new observation can interrupt via the usual state transitions.
			// Never add radial offsets or locker guesses to a facility order.
			SearchPoints.Reset(OrderedPoints.Num());
			SearchPoints.Append(OrderedPoints.GetData(), OrderedPoints.Num());
			SearchPointIndex = SearchPointsVisited = 0;
		}
		else { BuildSearchPoints(); }
		MoveToSearchPoint();
		break;
	case EStealthAIState::Chase:
		LastKnownPlayerLocation = FocusLocation;
		LastSeenAt = GetWorld()->GetTimeSeconds();
		ControlledNPC->GetCharacterMovement()->MaxWalkSpeed = ControlledNPC->ChaseSpeed;
		MoveToLocation(LastKnownPlayerLocation, 65.0f, true, true, true, false, nullptr, false);
		break;
	}
}

void AStealthAIController::OnUnPossess()
{
	EndPatrolStop();
	ControlledNPC.Reset();
	Super::OnUnPossess();
}

const AStealthPatrolPoint* AStealthAIController::GetPatrolStop() const
{
	return bAtPatrolStop && PatrolPoints.IsValidIndex(PatrolIndex) ? PatrolPoints[PatrolIndex].Get() : nullptr;
}

bool AStealthAIController::IsInspectingEquipment() const
{
	if (IsCheckingHidingSpot()) { return true; }
	const auto* Point = GetPatrolStop();
	return Point && Point->StopBehavior == EPatrolStopBehavior::InspectEquipment && PatrolStopTime >= 0.0f;
}

void AStealthAIController::UpdatePatrol(float DeltaSeconds)
{
	if (!PatrolPoints.IsValidIndex(PatrolIndex)) { return; }
	const AStealthPatrolPoint* Point = PatrolPoints[PatrolIndex].Get();
	if (!Point) { AdvancePatrol(); return; }

	const FVector Here = ControlledNPC->GetActorLocation();
	if (!bAtPatrolStop)
	{
		if (!HasReachedDestination(Point->GetActorLocation(), 35.0f))
		{
			// Allow a dynamic navmesh rebuild, but don't retry a blocked leg forever.
			if (FVector::DistSquared2D(Here, PatrolProgressLocation) > FMath::Square(25.0))
			{
				PatrolProgressLocation = Here;
				PatrolStallTime = 0.0f;
			}
			PatrolStallTime += DeltaSeconds;
			if (PatrolStallTime >= 6.0f)
			{
				UE_LOG(LogStealthAI, Warning, TEXT("Patrol %s blocked before point %d"), *Point->RouteName.ToString(), Point->Order);
				StopMovement();
				AdvancePatrol();
			}
			else if (GetMoveStatus() == EPathFollowingStatus::Idle && TimeUntilMoveRefresh <= 0.0f)
			{
				MoveToCurrentPatrolPoint();
			}
			return;
		}

		StopMovement();
		if (Point->WaitTime <= 0.0f) { AdvancePatrol(); return; }
		bAtPatrolStop = true;
		PatrolStopTime = 0.0f;
		auto* Movement = ControlledNPC->GetCharacterMovement();
		SavedTurnRate = Movement->RotationRate.Yaw;
		if (Point->StopBehavior != EPatrolStopBehavior::Wait)
		{
			SetTurningInPlace(true);
			Movement->RotationRate.Yaw = FMath::Max(Point->TurnSpeed, 10.0f);
			// Reserve time for the initial turn, independent of the requested observation time.
			const float Angle = FMath::FindDeltaAngleDegrees(float(ControlledNPC->GetActorRotation().Yaw), Point->GetLookYaw(Here));
			PatrolStopTime = -FMath::Abs(Angle) / Movement->RotationRate.Yaw;
		}
	}
	else { PatrolStopTime += DeltaSeconds; }

	if (PatrolStopTime >= Point->WaitTime) { AdvancePatrol(); return; }
	if (Point->StopBehavior == EPatrolStopBehavior::Wait) { return; }
	float Yaw = Point->GetLookYaw(Here);
	if (Point->StopBehavior == EPatrolStopBehavior::ScanSector && PatrolStopTime > 0.0f)
	{
		// Center, right, left, center. Keep the angular velocity within the pawn's turn rate.
		const float Amplitude = FMath::Min(Point->SectorHalfAngle, Point->TurnSpeed * Point->WaitTime / (2.0f * PI));
		Yaw += Amplitude * FMath::Sin(2.0f * PI * PatrolStopTime / Point->WaitTime);
	}
	SetFocalPoint(Here + FRotator(0, Yaw, 0).Vector() * 500.0f);
}

void AStealthAIController::EndPatrolStop()
{
	if (!bAtPatrolStop) { return; }
	bAtPatrolStop = false;
	ClearFocus(EAIFocusPriority::Gameplay);
	if (ControlledNPC.IsValid())
	{
		ControlledNPC->GetCharacterMovement()->RotationRate.Yaw = SavedTurnRate;
		SetTurningInPlace(false);
	}
}

void AStealthAIController::MoveToCurrentPatrolPoint()
{
	TimeUntilMoveRefresh = 0.4f;
	if (PatrolPoints.IsValidIndex(PatrolIndex) && PatrolPoints[PatrolIndex].IsValid())
	{
		MoveToLocation(PatrolPoints[PatrolIndex]->GetActorLocation(), 20.0f, false, true, true, false, nullptr, false);
	}
}

void AStealthAIController::AdvancePatrol()
{
	EndPatrolStop();
	PatrolStallTime = 0.0f;
	if (PatrolPoints.IsEmpty()) { return; }
	PatrolIndex = (PatrolIndex + 1) % PatrolPoints.Num();
	MoveToCurrentPatrolPoint();
}

void AStealthAIController::BuildSearchPoints()
{
	// Candidate selection uses only the known search origin and visible furniture.
	// It never asks the player which locker is occupied.
	if (!HidingTarget.IsValid() && ControlledNPC.IsValid())
	{
		float BestDistance = FMath::Square(SearchRadius);
		auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
		for (TActorIterator<AActor> It(GetWorld()); Nav && It; ++It)
		{
			if (!It->ActorHasTag(TEXT("Mission.HidingSpot")) || CheckedHidingSpots.Contains(*It)) { continue; }
			FVector Center, Extent;
			It->GetActorBounds(true, Center, Extent);
			const float Distance = FVector::DistSquared2D(Center, SearchOrigin);
			if (Distance > BestDistance) { continue; }
			const FVector Eye = ControlledNPC->GetActorLocation() + FVector(0,0,70);
			FHitResult Hit;
			FCollisionQueryParams Query(SCENE_QUERY_STAT(SearchLocker), true, ControlledNPC.Get());
			if (GetWorld()->LineTraceSingleByChannel(Hit, Eye, Center, ECC_Visibility, Query) && Hit.GetActor() != *It) { continue; }
			const FVector Direction = (SearchOrigin - Center).GetSafeNormal2D();
			FNavLocation Approach;
			if (!Nav->ProjectPointToNavigation(Center + Direction * (Extent.Size2D()+90.f), Approach, FVector(100,100,250))) { continue; }
			HidingTarget = *It;
			HidingApproach = Approach.Location;
			HidingTravelTime = 0.f;
			BestDistance = Distance;
		}
	}
	SearchPoints.Reset();
	SearchPointIndex = 0;
	SearchPointsVisited = 0;
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	if (!Navigation)
	{
		SearchPoints.Add(ControlledNPC->GetActorLocation());
		return;
	}
	const float BaseAngle = (SearchOrigin - ControlledNPC->GetActorLocation()).Rotation().Yaw;
	for (int32 Index = 0; Index < SearchPointCount; ++Index)
	{
		const float Angle = BaseAngle + (Index - 1) * 360.0f / FMath::Max(1, SearchPointCount - 1);
		const FVector Candidate = SearchOrigin + (Index == 0 ? FVector::ZeroVector
			: FRotator(0, Angle, 0).Vector() * SearchRadius * (Index % 2 == 0 ? 0.65f : 1.0f));
		FNavLocation Projected;
		if (!Navigation->ProjectPointToNavigation(Candidate, Projected, FVector(160, 160, 250))) { continue; }
		if (SearchPoints.ContainsByPredicate([&](const FVector& Point)
			{ return FVector::DistSquared2D(Point, Projected.Location) < FMath::Square(140.0f); })) { continue; }
		// MoveToLocation performs path following asynchronously; synchronous path construction here
		// multiplied navigation cost when several guards began searching together.
		SearchPoints.Add(Projected.Location);
	}
	if (SearchPoints.IsEmpty()) { SearchPoints.Add(ControlledNPC->GetActorLocation()); }
}

FVector AStealthAIController::GetCurrentSearchPoint() const
{
	return SearchPoints.IsValidIndex(SearchPointIndex) ? SearchPoints[SearchPointIndex] : SearchOrigin;
}

void AStealthAIController::MoveToSearchPoint()
{
	SearchPointTime = 0.0f;
	bSearchLooking = false;
	ClearFocus(EAIFocusPriority::Gameplay);
	SetTurningInPlace(false);
	if (MoveToLocation(GetCurrentSearchPoint(), 60.0f, true, true, true, false, nullptr, false)
		== EPathFollowingRequestResult::Failed) { BeginSearchLook(); }
}

void AStealthAIController::BeginSearchLook()
{
	StopMovement();
	SetTurningInPlace(true);
	bSearchLooking = true;
	SearchPointTime = 0.0f;
	LookBaseYaw = ControlledNPC->GetActorRotation().Yaw;
	++SearchPointsVisited;
}

void AStealthAIController::UpdateSearch(float DeltaSeconds)
{
	if (StateTime >= SearchDuration)
	{
		SetAIState(EStealthAIState::Patrol);
		return;
	}
	SearchPointTime += DeltaSeconds;
	if (bSearchLooking)
	{
		// In an ordered room sweep, allow a full turn before leaving each post.
		const float LookTime = bSecuritySearch ? FMath::Max(2.25f, SearchLookDuration) : SearchLookDuration;
		const float Sweep = FMath::Sin(SearchPointTime / LookTime * 2.0f * PI) * 65.0f;
		SetFocalPoint(ControlledNPC->GetActorLocation() + FRotator(0, LookBaseYaw + Sweep, 0).Vector() * 500.0f);
		if (SearchPointTime >= LookTime)
		{
			if (++SearchPointIndex >= SearchPoints.Num()) { SetAIState(EStealthAIState::Patrol); }
			else { MoveToSearchPoint(); }
		}
	}
	else if (HasReachedDestination(GetCurrentSearchPoint()) || SearchPointTime >= SearchPointTimeout
		|| GetMoveStatus() == EPathFollowingStatus::Idle) { BeginSearchLook(); }
}

void AStealthAIController::SetTurningInPlace(bool bEnabled)
{
	if (!ControlledNPC.IsValid()) { return; }
	ControlledNPC->GetCharacterMovement()->bOrientRotationToMovement = !bEnabled;
	ControlledNPC->GetCharacterMovement()->bUseControllerDesiredRotation = bEnabled;
}

void AStealthAIController::CancelBurst()
{
	if (ShotsRemainingInBurst > 0) { TimeUntilNextShot = FMath::Max(TimeUntilNextShot, BurstPause); }
	ShotsRemainingInBurst = 0;
}

void AStealthAIController::ReactToDamage(AActor* DamageSource)
{
	if (!ControlledNPC.IsValid() || ControlledNPC->IsDead() || !IsValid(DamageSource)) { return; }
	if (!PlayerPawn.IsValid()) { PlayerPawn = UGameplayStatics::GetPlayerPawn(this, 0); }
	if (DamageSource != PlayerPawn.Get()) { return; }
	const FPlayerSight Sight = GetVisiblePlayerSamples();
	bPlayerVisible = Sight.VisibleSamples > 0;
	if (bPlayerVisible)
	{
		DetectionLevel = 1.0f;
		TimeSincePlayerSeen = 0.0f;
		SetAIState(EStealthAIState::Chase, Sight.Location);
	}
	else
	{
		bHasSoundFocus = false;
		SetAIState(bSearchingForPlayer ? EStealthAIState::Search : EStealthAIState::Investigate, DamageSource->GetActorLocation());
	}
}

void AStealthAIController::InvestigateLocation(const FVector& Location)
{
	if (ControlledNPC.IsValid()) { SetAIState(EStealthAIState::Investigate, Location); }
}

void AStealthAIController::StopForDeath()
{
	HidingTarget.Reset();
	HidingCheckTime = -1.f;
	EndPatrolStop();
	bStoppedForDeath = true;
	bSecuritySearch = false;
	bPlayerVisible = false;
	StopMovement();
	ClearFocus(EAIFocusPriority::Gameplay);
	CancelBurst();
	bSearchingForPlayer = false;
	DetectionLevel = 0.0f;
	SetActorTickEnabled(false);
}

AStealthAIController::FPlayerSight AStealthAIController::GetVisiblePlayerSamples() const
{
	if (!ControlledNPC.IsValid() || ControlledNPC->IsDead() || !PlayerPawn.IsValid() || !GetWorld() || SightRadius <= 0.0f)
	{
		return {};
	}
	const AStealthCharacter* Player = Cast<AStealthCharacter>(PlayerPawn.Get());
	if (Player && (Player->GetHealth() <= 0.0f || Player->IsConcealed())) { return {}; }
	if (const AStealthGameMode* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>();
		Mission && Mission->IsActorProtected(PlayerPawn.Get())) { return {}; }

	const FVector Eye = ControlledNPC->GetActorLocation() + FVector(0, 0, 70);
	const FVector Target = PlayerPawn->GetActorLocation();
	const FVector ToPlayer = Target - Eye;
	const float Distance = ToPlayer.Size();
	if (Distance > SightRadius) { return {}; }
	const float Dot = FVector::DotProduct(ControlledNPC->GetActorForwardVector().GetSafeNormal2D(), ToPlayer.GetSafeNormal2D());
	const float MinDot = FMath::Cos(FMath::DegreesToRadians(SightAngleDegrees * 0.5f));
	if (Dot < MinDot) { return {}; }

	FCollisionQueryParams Params(SCENE_QUERY_STAT(StealthSight), true, ControlledNPC.Get());
	// Trace only the intervening geometry. An animated limb must not expose another sample.
	Params.AddIgnoredActor(PlayerPawn.Get());
	const float HalfHeight = Player ? Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
		: PlayerPawn->GetSimpleCollisionHalfHeight();
	FPlayerSight Sight;
	Sight.Location = Target;
	Sight.Distance = Distance;
	Sight.CenterWeight = FMath::GetRangePct(MinDot, 1.0f, FMath::Min(Dot, 1.0f));
	for (const float Fraction : SightSampleHeights)
	{
		const FVector Sample = Target + FVector(0, 0, HalfHeight * Fraction);
		if (!GetWorld()->LineTraceTestByChannel(Eye, Sample, ECC_Visibility, Params)) { ++Sight.VisibleSamples; }
	}
	return Sight;
}

void AStealthAIController::ObserveHidingEntry(AActor* Spot)
{
	if (!Spot || GetVisiblePlayerSamples().VisibleSamples == 0) { return; }
	// This is an observed action, independent of the most recent periodic sight tick.
	SetAIState(EStealthAIState::Search, PlayerPawn->GetActorLocation());
	HidingTarget = Spot;
	HidingApproach = PlayerPawn->GetActorLocation();
	HidingCheckTime = -1.f;
	HidingTravelTime = 0.f;
	MoveToLocation(HidingApproach, 130.f);
}

bool AStealthAIController::UpdateHidingInspection(float DeltaSeconds)
{
	if (!HidingTarget.IsValid() || (AIState != EStealthAIState::Search && AIState != EStealthAIState::Investigate)) { return false; }
	HidingTravelTime += DeltaSeconds;
	if (HidingTravelTime > SearchDuration)
	{
		CheckedHidingSpots.Add(HidingTarget);
		HidingTarget.Reset();
		HidingCheckTime = -1.f;
		return false;
	}
	if (!HasReachedDestination(HidingApproach, 175.f))
	{
		if (TimeUntilMoveRefresh <= 0.f)
		{
			TimeUntilMoveRefresh = .5f;
			MoveToLocation(HidingApproach, 130.f);
		}
		return true;
	}
	StopMovement();
	SetTurningInPlace(true);
	SetFocus(HidingTarget.Get());
	FHitResult DoorHit;
	FCollisionQueryParams DoorQuery(SCENE_QUERY_STAT(InspectLocker), true, ControlledNPC.Get());
	DoorQuery.AddIgnoredActor(PlayerPawn.Get());
	FVector Center, Extent;
	HidingTarget->GetActorBounds(true, Center, Extent);
	if (GetWorld()->LineTraceSingleByChannel(DoorHit, ControlledNPC->GetActorLocation()+FVector(0,0,70),
		Center, ECC_Visibility, DoorQuery) && DoorHit.GetActor() != HidingTarget.Get()) { return true; }
	HidingCheckTime = FMath::Max(0.f, HidingCheckTime) + DeltaSeconds;
	if (HidingCheckTime < HidingInspectionDelay) { return true; }
	auto* Player = Cast<AStealthCharacter>(PlayerPawn.Get());
	if (Player && Player->IsHiding() && Player->GetHidingSpot() == HidingTarget.Get())
	{
		// Inspection opens concealment, never deals damage or ends the mission.
		Player->RevealHidingSpot();
		Player->ExitHidingSpot();
		LastKnownPlayerLocation = Player->GetActorLocation();
		DetectionLevel = 1.f;
		SetAIState(EStealthAIState::Chase, LastKnownPlayerLocation);
	}
	else
	{
		CheckedHidingSpots.Add(HidingTarget);
		HidingTarget.Reset();
		HidingCheckTime = -1.f;
		SetAIState(EStealthAIState::Search, SearchOrigin);
	}
	return true;
}

bool AStealthAIController::HasReachedDestination(const FVector& Destination, float AcceptanceRadius) const
{
	return ControlledNPC.IsValid()
		&& FVector::DistSquared2D(ControlledNPC->GetActorLocation(), Destination) <= FMath::Square(AcceptanceRadius);
}
