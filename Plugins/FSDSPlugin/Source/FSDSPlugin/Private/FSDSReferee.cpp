#include "FSDSReferee.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMeshActor.h"
#include "GameFramework/Pawn.h"

AFSDSReferee::AFSDSReferee()
{
	PrimaryActorTick.bCanEverTick = true;

	// Root component
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("RefereeRoot"));

	// Finish line trigger — positioned later from orange cones
	FinishLineTrigger = CreateDefaultSubobject<UBoxComponent>(TEXT("FinishLineTrigger"));
	FinishLineTrigger->SetupAttachment(RootComponent);
	FinishLineTrigger->SetBoxExtent(FVector(100.f, 500.f, 200.f)); // 1m deep, 10m wide, 4m tall
	FinishLineTrigger->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	FinishLineTrigger->SetCollisionResponseToAllChannels(ECR_Overlap);
	FinishLineTrigger->SetGenerateOverlapEvents(true);
	FinishLineTrigger->SetVisibility(false);
	FinishLineTrigger->SetHiddenInGame(true);
}

void AFSDSReferee::BeginPlay()
{
	Super::BeginPlay();

	// Bind finish line overlap
	FinishLineTrigger->OnComponentBeginOverlap.AddDynamic(this, &AFSDSReferee::OnFinishLineOverlap);

	UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Initialized (cone hit threshold: %.0f cm)"), ConeHitThreshold);
}

void AFSDSReferee::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	// Wait for physics to settle before recording cone positions
	if (!bPositionsRecorded)
	{
		PositionSnapshotTimer += DeltaTime;
		if (PositionSnapshotTimer >= PositionSnapshotDelay)
		{
			// Snapshot current positions as "original" (after physics settled)
			for (auto& Pair : ConeOriginalPositions)
			{
				if (Pair.Key && IsValid(Pair.Key))
				{
					Pair.Value = Pair.Key->GetActorLocation();
					// Record the settled POSE too, so a repeat run can put a
					// knocked-over cone back upright and not merely back in
					// the right spot.
					ConeOriginalTransforms.Add(Pair.Key, Pair.Key->GetActorTransform());
				}
			}
			bPositionsRecorded = true;
			UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Cone positions recorded after %.1fs settle"), PositionSnapshotDelay);
		}
	}

	// Check all registered cones for displacement (only after positions recorded)
	if (bPositionsRecorded)
	{
		for (auto& Pair : ConeOriginalPositions)
		{
			AActor* ConeActor = Pair.Key;
			if (!ConeActor || !IsValid(ConeActor)) continue;
			if (HitCones.Contains(ConeActor)) continue;

			FVector CurrentPos = ConeActor->GetActorLocation();
			FVector OriginalPos = Pair.Value;
			float Displacement = FVector::Dist(CurrentPos, OriginalPos);

			// "Down or out": moved more than the threshold, or tipped over
			// even if it stayed put. Tilt is measured from the cone's own
			// settled orientation, not world up, so a mesh whose pivot is
			// not authored Z-up is not counted as down at spawn.
			const FTransform* Settled = ConeOriginalTransforms.Find(ConeActor);
			const FVector Up0 = Settled ? Settled->GetUnitAxis(EAxis::Z) : FVector::UpVector;
			const float UpDot = FMath::Clamp((float)FVector::DotProduct(ConeActor->GetActorUpVector(), Up0), -1.f, 1.f);
			const float TiltDeg = FMath::RadiansToDegrees(FMath::Acos(UpDot));
			const bool bDisplaced = Displacement > ConeHitThreshold;
			const bool bTipped = TiltDeg > ConeTipThresholdDeg;

			if (bDisplaced || bTipped)
			{
				HitCones.Add(ConeActor);
				State.DooCounter++;

				FFSDSConeHit Hit;
				Hit.TimeSeconds = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
				Hit.ConeIndex = ConeIndices.Contains(ConeActor) ? ConeIndices[ConeActor] : -1;
				Hit.ConeName = ConeActor->GetName();
				Hit.Color = ConeColors.Contains(ConeActor) ? ConeColors[ConeActor] : EFSDSConeColor::Unknown;
				Hit.OriginalLocation = FVector2D(OriginalPos.X, OriginalPos.Y);
				Hit.DisplacementCm = Displacement;
				Hit.TiltDeg = TiltDeg;
				Hit.Reason = bDisplaced ? TEXT("displaced") : TEXT("tipped");
				APawn* Car = GetWorld() && GetWorld()->GetFirstPlayerController() ?
					GetWorld()->GetFirstPlayerController()->GetPawn() : nullptr;
				if (Car)
				{
					Hit.bHasCar = true;
					Hit.CarLocation = FVector2D(Car->GetActorLocation().X, Car->GetActorLocation().Y);
					Hit.CarSpeedCmS = Car->GetVelocity().Size();
				}
				State.DooEvents.Add(Hit);

				UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Cone %s %s: displaced %.1f cm, tilt %.0f deg (DOO count: %d)"),
					*Hit.ConeName, *Hit.Reason, Displacement, TiltDeg, State.DooCounter);
			}
		}
	}

	// One-way track: there is no crossing to start the clock, so it starts
	// when the car sets off. (Acceleration starts it when the event is set.)
	if (bOneWayTrack && bFinishLineValid && !bLapTimerRunning && !State.bFinished)
	{
		const APlayerController* PC = GetWorld()->GetFirstPlayerController();
		const APawn* Car = PC ? PC->GetPawn() : nullptr;
		constexpr float SetOffCmPerS = 50.f;
		if (Car && Car->GetVelocity().Size2D() > SetOffCmPerS)
		{
			LapStartTime = GetWorld()->GetTimeSeconds();
			bLapTimerRunning = true;
			UE_LOG(LogTemp, Log, TEXT("FSDS Referee: one-way run started at %.2f s"), LapStartTime);
		}
	}

	// Out-of-bounds detection (throttled to avoid per-frame cost)
	OffTrackTimer += DeltaTime;
	if (OffTrackTimer >= OffTrackCheckInterval && State.Cones.Num() > 10)
	{
		OffTrackTimer = 0.f;

		// Find the vehicle pawn
		APawn* Vehicle = GetWorld()->GetFirstPlayerController() ?
			GetWorld()->GetFirstPlayerController()->GetPawn() : nullptr;

		if (Vehicle)
		{
			FVector VehiclePos = Vehicle->GetActorLocation();
			FVector2D CarPos2D(VehiclePos.X, VehiclePos.Y);

			// Don't start counting off-track until the car has actually
			// moved away from spawn. On events like Acceleration the
			// spawn position lies between the start gate (y=0) and the
			// first regular cone row (y=5 m), a gap wider than the
			// IsInsideTrack algorithm's "sum of nearest blue+yellow
			// distances" threshold. Without this gate the car registers
			// two OCs at t=0 before the operator has even hit Start.
			//
			// 200 cm (2 m) is past the start gate (orange cones at y=3)
			// and into the normal cone-lined stretch where IsInsideTrack
			// reliably classifies position.
			constexpr float OC_SPAWN_GUARD_CM = 200.f;
			const float DistFromSpawn =
				FVector2D::Distance(CarPos2D, State.CarStartLocation);

			if (DistFromSpawn >= OC_SPAWN_GUARD_CM)
			{
				bool bCurrentlyOffTrack = !IsInsideTrack(CarPos2D);

				if (bCurrentlyOffTrack && !bWasOffTrack)
				{
					// Transition: on-track → off-track
					State.OffTrackCounter++;
					UE_LOG(LogTemp, Log, TEXT("FSDS Referee: OFF TRACK (OC count: %d)"), State.OffTrackCounter);
				}
				bWasOffTrack = bCurrentlyOffTrack;
			}
		}
	}

	// Debounce: reset finish zone flag when vehicle exits
	if (bVehicleInsideFinishZone)
	{
		// Check if vehicle has left the trigger zone
		TArray<AActor*> OverlappingActors;
		FinishLineTrigger->GetOverlappingActors(OverlappingActors);
		bool bStillInside = false;
		for (AActor* A : OverlappingActors)
		{
			if (Cast<APawn>(A))
			{
				bStillInside = true;
				break;
			}
		}
		if (!bStillInside)
		{
			bVehicleInsideFinishZone = false;
		}
	}
}

int32 AFSDSReferee::ConeHit(FString ConeName)
{
	State.DooCounter++;
	UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Cone hit '%s' (DOO count: %d)"), *ConeName, State.DooCounter);
	return State.DooCounter;
}

int32 AFSDSReferee::LapCompleted(float LapTime)
{
	State.Laps.Add(LapTime);
	UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Lap %d completed in %.3f seconds"), State.Laps.Num(), LapTime);
	return State.Laps.Num();
}

void AFSDSReferee::AppendYellowCone(FTransform ConeTransform)
{
	AppendCone(ConeTransform, EFSDSConeColor::Yellow);
}

void AFSDSReferee::AppendBlueCone(FTransform ConeTransform)
{
	AppendCone(ConeTransform, EFSDSConeColor::Blue);
}

void AFSDSReferee::AppendBigOrangeCone(FTransform ConeTransform)
{
	AppendCone(ConeTransform, EFSDSConeColor::OrangeLarge);
}

void AFSDSReferee::AppendSmallOrangeCone(FTransform ConeTransform)
{
	AppendCone(ConeTransform, EFSDSConeColor::OrangeSmall);
}

void AFSDSReferee::LoadStartPos(FVector Pos)
{
	State.CarStartLocation = FVector2D(Pos.X, Pos.Y);
	UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Start position set to (%.1f, %.1f)"), Pos.X, Pos.Y);
}

void AFSDSReferee::RegisterConeActor(AActor* ConeActor, EFSDSConeColor Color)
{
	if (!ConeActor) return;

	// Store original position for displacement tracking
	ConeOriginalPositions.Add(ConeActor, ConeActor->GetActorLocation());
	ConeColors.Add(ConeActor, Color);
	ConeIndices.Add(ConeActor, ConeIndices.Num());
	ConeOriginalTransforms.Add(ConeActor, ConeActor->GetActorTransform());

	// Enable physics on the cone so it can be knocked over
	UStaticMeshComponent* MeshComp = nullptr;
	if (AStaticMeshActor* SMA = Cast<AStaticMeshActor>(ConeActor))
	{
		MeshComp = SMA->GetStaticMeshComponent();
	}
	else
	{
		MeshComp = ConeActor->FindComponentByClass<UStaticMeshComponent>();
	}

	if (MeshComp)
	{
		// Set collision profile BEFORE enabling physics (order matters in Chaos)
		MeshComp->SetCollisionProfileName(TEXT("PhysicsActor"));
		MeshComp->SetSimulatePhysics(true);
		MeshComp->SetMassOverrideInKg(NAME_None, 1.0f); // ~1 kg traffic cone
		MeshComp->SetGenerateOverlapEvents(true);

		// Allow Chaos to sleep this cone as soon as it settles.
		// Without this, all cones simulate every physics tick even when stationary.
		if (FBodyInstance* BI = MeshComp->GetBodyInstance())
		{
			BI->SleepFamily = ESleepFamily::Sensitive;
		}
	}

	// The finish gate depends on every big orange cone and on the first track
	// cone (see UpdateFinishLine), so recompute when either arrives.
	const bool bTrackCone = Color == EFSDSConeColor::Blue || Color == EFSDSConeColor::Yellow;
	if (Color == EFSDSConeColor::OrangeLarge || (bTrackCone && !bFinishAnchoredToTrack))
	{
		UpdateFinishLine();
	}
}

void AFSDSReferee::UpdateFinishLine()
{
	// Collect all big orange cone positions
	TArray<FVector> OrangePositions;
	for (const auto& Cone : State.Cones)
	{
		if (Cone.Color == EFSDSConeColor::OrangeLarge)
		{
			OrangePositions.Add(FVector(Cone.Location.X, Cone.Location.Y, 0.f));
		}
	}

	if (OrangePositions.Num() >= 2)
	{
		// Acceleration and similar events carry TWO orange gates (start and
		// finish). Averaging all of them lands the trigger at the midpoint
		// of the track, causing the car to fire "finished" on the drive-by.
		// Pick only the cluster farthest from the START gate as the finish.
		//
		// The start gate is the one nearest the first track cone, the same
		// rule AFSDSConeSpawner::ComputeStartGatePose uses to spawn the car,
		// so the far gate is the one farthest from that cone. This used to
		// measure from the map origin, which only worked while the start
		// gate sat near (0,0): Mission Control recentres every track on
		// load, which puts both acceleration gates the same distance from
		// the origin, and the tie picked the start gate (the run "finished"
		// 3 m after launch). Without a track cone yet, fall back to the
		// origin. One-gate tracks are unaffected: every orange is in the
		// one cluster either way.
		// The seed is the farthest orange; any orange within CLUSTER_RADIUS
		// of it joins the cluster.
		constexpr float CLUSTER_RADIUS_CM = 1500.f; // 15 m in UE units

		FVector Anchor = FVector::ZeroVector;
		bFinishAnchoredToTrack = false;
		for (const auto& Cone : State.Cones)
		{
			if (Cone.Color == EFSDSConeColor::Blue || Cone.Color == EFSDSConeColor::Yellow)
			{
				Anchor = FVector(Cone.Location.X, Cone.Location.Y, 0.f);
				bFinishAnchoredToTrack = true;
				break;
			}
		}

		int32 SeedIdx = 0;
		float SeedDistSq = FVector::DistSquared2D(OrangePositions[0], Anchor);
		for (int32 i = 1; i < OrangePositions.Num(); i++)
		{
			const float DistSq = FVector::DistSquared2D(OrangePositions[i], Anchor);
			if (DistSq > SeedDistSq)
			{
				SeedDistSq = DistSq;
				SeedIdx = i;
			}
		}

		TArray<FVector> FinishCluster;
		for (const FVector& P : OrangePositions)
		{
			if (FVector::Dist2D(P, OrangePositions[SeedIdx]) <= CLUSTER_RADIUS_CM)
			{
				FinishCluster.Add(P);
			}
		}

		if (FinishCluster.Num() < 2)
		{
			// Degenerate: fall back to using all oranges rather than no gate
			FinishCluster = OrangePositions;
		}
		// Oranges left out of the finish cluster are a separate start gate.
		bOneWayTrack = FinishCluster.Num() < OrangePositions.Num();

		// Compute finish line center and direction from the cluster
		FVector Sum = FVector::ZeroVector;
		for (const FVector& P : FinishCluster)
		{
			Sum += P;
		}
		FinishLineCenter = Sum / FinishCluster.Num();

		// Gate axis runs between the first two oranges in the cluster.
		// FinishLineDirection is perpendicular — the car's approach axis.
		FVector LineDir = (FinishCluster[1] - FinishCluster[0]).GetSafeNormal();
		FinishLineDirection = FVector(-LineDir.Y, LineDir.X, 0.f); // 90° rotation

		// Position and orient the finish line trigger.
		// The box is authored with local +X = thin depth and local +Y =
		// wide along gate. We rotate so local +X aligns with the car's
		// approach (FinishLineDirection), which leaves local +Y aligned
		// with LineDir — i.e. the 5 m wide face of the box covers the
		// full gate width even if the car drifts toward either edge.
		float LineWidth = FVector::Dist(FinishCluster[0], FinishCluster[1]);
		FinishLineTrigger->SetWorldLocation(FVector(FinishLineCenter.X, FinishLineCenter.Y, 100.f));
		FinishLineTrigger->SetBoxExtent(FVector(100.f, LineWidth / 2.f + 100.f, 200.f));
		FinishLineTrigger->SetWorldRotation(FinishLineDirection.Rotation());

		bFinishLineValid = true;
		UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Finish line at (%.0f, %.0f) width=%.0f cm, %d/%d orange cones in finish cluster%s"),
			FinishLineCenter.X, FinishLineCenter.Y, LineWidth, FinishCluster.Num(), OrangePositions.Num(),
			bOneWayTrack ? TEXT(" (one-way track: one pass finishes)") : TEXT(""));
	}
}

void AFSDSReferee::ResetState()
{
	State.DooCounter = 0;
	State.DooEvents.Empty();
	State.OffTrackCounter = 0;
	State.Laps.Empty();
	State.bFinished = false;
	State.Cones.Empty();
	ConeOriginalPositions.Empty();
	ConeColors.Empty();
	ConeIndices.Empty();
	ConeOriginalTransforms.Empty();
	HitCones.Empty();
	bLapTimerRunning = false;
	bVehicleInsideFinishZone = false;
	bFinishLineValid = false;
	bFinishAnchoredToTrack = false;
	bOneWayTrack = false;
	bWasOffTrack = false;
	bPositionsRecorded = false;
	PositionSnapshotTimer = 0.f;
	LapStartTime = 0.0;
	UE_LOG(LogTemp, Log, TEXT("FSDS Referee: State reset"));
}

void AFSDSReferee::ResetForRepeatRun()
{
	// Counters and lap state only. The cone registry, the cone list used by
	// the off-course test, and the finish-line trigger all survive — they
	// describe the TRACK, which a repeat run does not change.
	State.DooCounter = 0;
	State.DooEvents.Empty();
	State.OffTrackCounter = 0;
	State.Laps.Empty();
	// Before the teleport: a finished run would otherwise ignore the spawn overlap.
	State.bFinished = false;
	HitCones.Empty();
	bLapTimerRunning = false;
	bVehicleInsideFinishZone = false;
	bWasOffTrack = false;
	LapStartTime = 0.0;

	// Put the cones back. Required, not cosmetic: HitCones was just cleared,
	// so any cone still sitting past ConeHitThreshold from its recorded pose
	// would re-trip the displacement test on the very first tick and score a
	// phantom DOO before the car has moved.
	int32 Restored = 0, Missing = 0;
	for (const TPair<AActor*, FVector>& Pair : ConeOriginalPositions)
	{
		AActor* ConeActor = Pair.Key;
		if (!ConeActor || !IsValid(ConeActor)) { Missing++; continue; }

		// Kill any residual motion first, or the physics body carries its
		// velocity straight through the teleport and drifts off again.
		if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(ConeActor->GetRootComponent()))
		{
			if (Prim->IsSimulatingPhysics())
			{
				Prim->SetPhysicsLinearVelocity(FVector::ZeroVector);
				Prim->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
			}
		}

		const FTransform* Settled = ConeOriginalTransforms.Find(ConeActor);
		const bool bMoved = !ConeActor->GetActorLocation().Equals(Pair.Value, 1.0f);

		if (Settled)
		{
			// TeleportPhysics so the body does not try to sweep back through
			// whatever it was resting against.
			ConeActor->SetActorTransform(*Settled, false, nullptr, ETeleportType::TeleportPhysics);
		}
		else
		{
			// Registered before the settle snapshot ran — location only.
			ConeActor->SetActorLocation(Pair.Value, false, nullptr, ETeleportType::TeleportPhysics);
		}
		if (bMoved) Restored++;
	}

	// If the settle snapshot has not run yet, let it run against the restored
	// poses rather than freezing whatever the previous run left behind.
	if (!bPositionsRecorded)
	{
		PositionSnapshotTimer = 0.f;
	}

	UE_LOG(LogTemp, Log,
		TEXT("FSDS Referee: repeat-run reset — counters cleared, %d cone(s) restored ")
		TEXT("(%d registered, %d stale), finish line %s, cone list %d. ")
		TEXT("Scoring stays LIVE across this reset."),
		Restored, ConeOriginalPositions.Num(), Missing,
		bFinishLineValid ? TEXT("kept") : TEXT("NOT VALID — track never loaded?"),
		State.Cones.Num());
}

void AFSDSReferee::AppendCone(FTransform Transform, EFSDSConeColor Color)
{
	FFSDSCone Cone;
	Cone.Location = FVector2D(Transform.GetTranslation().X, Transform.GetTranslation().Y);
	Cone.Color = Color;
	State.Cones.Add(Cone);
}

void AFSDSReferee::OnConeOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor,
	UPrimitiveComponent* OtherComp, int32 OtherBodyIndex,
	bool bFromSweep, const FHitResult& SweepResult)
{
	// Not used currently — displacement check in Tick is more reliable
}

void AFSDSReferee::SetEventType(EFSDSEventType Type, int32 NumLaps)
{
	State.EventType = Type;
	State.bFinished = false;

	switch (Type)
	{
	case EFSDSEventType::Acceleration:
		State.RequiredLaps = 1; // Single run
		ConeHitThreshold = 15.0f;
		// Acceleration is a single-gate event: the car launches from
		// the start and crosses the finish line exactly once. The
		// classic two-crossing timing (first crossing starts, second
		// completes) cannot fire here because there is no second
		// crossing. Pre-start the timer at event-set time — typically
		// the moment the operator clicks Start in Mission Control —
		// so the one finish-line overlap records the run time and
		// completes the event. Ideal FS Acceleration timing would use
		// a dedicated start-gate trigger on the orange cones at y≈5;
		// this approximation trades ~100 ms of operator reaction time
		// for not needing a second trigger box.
		State.Laps.Empty();
		LapStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		bLapTimerRunning = true;
		bVehicleInsideFinishZone = false;
		UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Event = Acceleration (1 run, timer started at %.2f s)"),
			LapStartTime);
		break;
	case EFSDSEventType::Skidpad:
		State.RequiredLaps = 4; // 2 right + 2 left laps
		ConeHitThreshold = 15.0f;
		UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Event = Skidpad (4 crossings)"));
		break;
	case EFSDSEventType::Autocross:
		State.RequiredLaps = 1; // Single lap
		ConeHitThreshold = 15.0f;
		UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Event = Autocross (1 lap)"));
		break;
	case EFSDSEventType::Trackdrive:
	default:
		State.RequiredLaps = FMath::Max(1, NumLaps);
		ConeHitThreshold = 15.0f;
		UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Event = Trackdrive (%d laps)"), State.RequiredLaps);
		break;
	}
}

void AFSDSReferee::OnFinishLineOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor,
	UPrimitiveComponent* OtherComp, int32 OtherBodyIndex,
	bool bFromSweep, const FHitResult& SweepResult)
{
	if (!bFinishLineValid) return;
	if (State.bFinished) return; // Event already complete

	// Only trigger on the vehicle pawn
	APawn* VehiclePawn = Cast<APawn>(OtherActor);
	if (!VehiclePawn) return;

	// Debounce: don't re-trigger while still in zone
	if (bVehicleInsideFinishZone) return;
	bVehicleInsideFinishZone = true;

	double CurrentTime = GetWorld()->GetTimeSeconds();

	if (!bLapTimerRunning)
	{
		// First crossing — start the timer
		LapStartTime = CurrentTime;
		bLapTimerRunning = true;
		UE_LOG(LogTemp, Log, TEXT("FSDS Referee: Lap timer started at %.2f s (%s)"),
			CurrentTime, *UEnum::GetValueAsString(State.EventType));
	}
	else
	{
		// Subsequent crossing — record lap/run
		float LapTime = (float)(CurrentTime - LapStartTime);

		// Minimum time to avoid false triggers
		float MinTime = (State.EventType == EFSDSEventType::Acceleration || bOneWayTrack) ? 1.0f : 3.0f;

		if (LapTime > MinTime)
		{
			LapCompleted(LapTime);
			LapStartTime = CurrentTime; // Start next lap

			// Check if event is finished. A one-way track has no second lap.
			if (State.Laps.Num() >= State.RequiredLaps || bOneWayTrack)
			{
				State.bFinished = true;
				UE_LOG(LogTemp, Log, TEXT("FSDS Referee: EVENT FINISHED — %d/%d laps, DOO=%d, OC=%d"),
					State.Laps.Num(), State.RequiredLaps, State.DooCounter, State.OffTrackCounter);
			}
		}
	}
}

float AFSDSReferee::DistToNearestCone(FVector2D Point, EFSDSConeColor Color) const
{
	float MinDist = TNumericLimits<float>::Max();
	for (const FFSDSCone& Cone : State.Cones)
	{
		if (Cone.Color != Color) continue;
		float Dist = FVector2D::Distance(Point, Cone.Location);
		if (Dist < MinDist) MinDist = Dist;
	}
	return MinDist;
}

bool AFSDSReferee::IsInsideTrack(FVector2D Point) const
{
	// Strategy: find the two nearest blue cones and two nearest yellow cones.
	// The car is "on track" if it's closer to the track centerline than
	// to the outer boundary. We approximate this by checking that the car
	// is between the blue and yellow cone lines.
	//
	// Simple approach: find the nearest blue and nearest yellow cone.
	// If both are within a reasonable distance AND the car is between them,
	// it's on track. If either is very far, the car has left the track.

	float DistBlue = DistToNearestCone(Point, EFSDSConeColor::Blue);
	float DistYellow = DistToNearestCone(Point, EFSDSConeColor::Yellow);

	// Track width tolerance: if both boundaries are within max track width, car is near track
	// Typical FS track width: 3-5m = 300-500cm. Allow some margin.
	float MaxTrackWidth = 600.f; // 6m in cm — generous limit

	// If either cone line is very far, car has left the track
	if (DistBlue > MaxTrackWidth && DistYellow > MaxTrackWidth)
	{
		return false; // Far from both boundaries
	}

	// Find the two nearest cones (one blue, one yellow) and check
	// if the car is between them using a perpendicular distance approach.
	// Simplified: car is on track if min(distBlue, distYellow) < MaxTrackWidth/2
	// AND the sum of distances is reasonable (less than track width + margin)
	float SumDist = DistBlue + DistYellow;
	if (SumDist > MaxTrackWidth * 1.5f)
	{
		return false; // Too far from both sides combined
	}

	return true;
}
