#include "StealthAIController.h"

#include "Components/CapsuleComponent.h"
#include "EngineUtils.h"
#include "SoundHearingNPC.h"

bool AStealthAIController::HasCheckedBody(const ASoundHearingNPC* Body) const
{
	return Body && CheckedBodies.Contains(Body->GetBodyId());
}

void AStealthAIController::ScanForBodies(float DeltaSeconds)
{
	TimeToBodyScan -= DeltaSeconds;
	if (TimeToBodyScan > 0.f) { return; }
	TimeToBodyScan = .35f;
	if (bPlayerVisible || HasActivePursuit() || HidingTarget.IsValid() || bInvestigatingBody
		|| (AIState != EStealthAIState::Patrol && AIState != EStealthAIState::Search)) { return; }

	const FVector Eye = ControlledNPC->GetActorLocation() + FVector(0,0,70);
	const FVector Forward = ControlledNPC->GetActorForwardVector().GetSafeNormal2D();
	const float MinDot = FMath::Cos(FMath::DegreesToRadians(SightAngleDegrees * .5f));
	float BestDistance = FMath::Square(FMath::Min(BodySightRadius, SightRadius));
	ASoundHearingNPC* Nearest = nullptr;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(BodySight), true, ControlledNPC.Get());
	for (TActorIterator<ASoundHearingNPC> It(GetWorld()); It; ++It)
	{
		if (!It->IsDead() || HasCheckedBody(*It) || It->IsHidden()) { continue; }
		// Death disables collision. Trace to the fallen torso rather than the
		// old standing capsule centre, so a low partition can hide the body.
		const FVector Torso = It->GetActorLocation() - FVector(0,0,It->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() - 24.f);
		const FVector Offset = Torso - Eye;
		if (Offset.SizeSquared() >= BestDistance || Forward.Dot(Offset.GetSafeNormal2D()) < MinDot) { continue; }
		if (GetWorld()->LineTraceTestByChannel(Eye, Torso, ECC_Visibility, Query)) { continue; }
		BestDistance = Offset.SizeSquared();
		Nearest = *It;
	}
	if (!Nearest) { return; }
	CheckedBodies.Add(Nearest->GetBodyId());
	bInvestigatingBody = true;
	bHasSoundFocus = false;
	const FVector Location = Nearest->GetActorLocation();
	SetAIState(EStealthAIState::Suspicious, Location);
	ControlledNPC->Speak(EGuardLine::Body);
	ShareReport({Nearest->GetBodyId(), EGuardObservation::Body, ESoundEventType::Interaction,
		Location, GetWorld()->GetTimeSeconds(), 1.f});
}

void AStealthAIController::RememberReport(const FGuid& Id)
{
	if (RecentReports.Num() >= 32) { RecentReports.RemoveAt(0); }
	RecentReports.Add(Id);
}

void AStealthAIController::ReportNoise(const FNPCHearingStimulus& Sound)
{
	ControlledNPC->Speak(EGuardLine::Noise);
	const FSoundRayEvent& Event = Sound.Event;
	if (!Event.EventId.IsValid()) { return; }
	const float Confidence = FMath::Clamp(Sound.Strength / (1.f + Event.ReflectionCount), .1f, 1.f);
	ShareReport({Event.EventId, EGuardObservation::Noise, Event.Type, Sound.Location, Event.TimeSeconds, Confidence});
}

void AStealthAIController::ShareReport(const FGuardReport& Report)
{
	if (RecentReports.Contains(Report.Id)) { return; }
	RememberReport(Report.Id);
	if (GetWorld()->GetTimeSeconds() - Report.ObservedAt > 4.0 || Report.Confidence < .2f) { return; }
	AStealthAIController* Partner = nullptr;
	const FVector Mouth = ControlledNPC->GetActorLocation() + FVector(0,0,65);
	float Best = FMath::Square(CommunicationRadius);
	for (TActorIterator<AStealthAIController> It(GetWorld()); It; ++It)
	{
		const auto* Other = It->ControlledNPC.Get();
		if (*It == this || !Other || Other->IsDead() || !It->IsActorTickEnabled()
			|| It->AIState != EStealthAIState::Patrol || It->bPlayerVisible || It->RecentReports.Contains(Report.Id)
			|| It->CheckedBodies.Contains(Report.Id)) { continue; }
		const FVector Ear = Other->GetActorLocation() + FVector(0,0,65);
		const float Distance = FVector::DistSquared(Mouth, Ear);
		if (Distance >= Best) { continue; }
		FCollisionQueryParams Query(SCENE_QUERY_STAT(GuardCall), false, ControlledNPC.Get());
		Query.AddIgnoredActor(Other);
		if (GetWorld()->LineTraceTestByChannel(Mouth, Ear, ECC_Visibility, Query)) { continue; }
		Partner = *It;
		Best = Distance;
	}
	if (Partner) { Partner->ReceiveReport(Report); }
}

void AStealthAIController::ReceiveReport(const FGuardReport& Report)
{
	// A single hop. No new emission, player reference or pursuit flag.
	RememberReport(Report.Id);
	LastReceivedReport = Report;
	LastReceivedReport.Confidence *= .8f;
	if (Report.Kind == EGuardObservation::Body) { CheckedBodies.Add(Report.Id); }
	// Cover the flank from the current patrol position. After a short look
	// resume the interrupted route instead of converging on the first guard.
	const FVector Here = ControlledNPC->GetActorLocation();
	const FVector Toward = (Report.Location - Here).GetSafeNormal2D();
	const FVector Flank = Toward.IsNearlyZero() ? ControlledNPC->GetActorRightVector()
		: Toward.RotateAngleAxis(45.f, FVector::UpVector);
	SetAIState(EStealthAIState::Suspicious, Here + Flank * 400.f);
	bSupporting = true;
}
