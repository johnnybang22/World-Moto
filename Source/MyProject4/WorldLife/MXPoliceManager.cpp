// MXPoliceManager.cpp - see the header. Units: cm, cm/s, seconds.
#include "MXPoliceManager.h"
#include "MXTrafficManager.h"
#include "MXTrafficVehicle.h"
#include "MXTrafficGraph.h"
#include "MXWorldLifeSubsystem.h"
#include "../v2/MXBikeV2Component.h"
#include "../v2/MXCombatComponent.h"
#include "../v2/MXOnFootCharacter.h"
#include "MXCrowdManager.h"
#include "MXNpcCharacter.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "ProfilingDebugging/CsvProfiler.h"

namespace
{
constexpr float kPatrolRadius = 40000.0f;   // patrol cars live within this of the view
constexpr float kFreeRange = 7000.0f;       // within this of the bike a unit drives free (cut-off)
constexpr float kBackToLanes = 14000.0f;    // further than this (and the bike on a road): back to the lanes
constexpr float kBustRange = 500.0f;
// the home base apron (ROADS/TOWN, world metres x -150..-106, y -136..-96) in UE cm
const FBox kHome(FVector(-15000.0f, 9600.0f, -100000.0f), FVector(-10600.0f, 13600.0f, 100000.0f));
}

AMXPoliceManager::AMXPoliceManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	Rand.Initialize(911);
}

void AMXPoliceManager::Init(UMXWorldLifeSubsystem* InOwner, AMXTrafficManager* InTraffic)
{
	Owner = InOwner;
	Traffic = InTraffic;
	if (InTraffic) AddTickPrerequisiteActor(InTraffic);   // after the traffic has moved and tracked the bike this frame
}

bool AMXPoliceManager::BikePaused() const
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	APawn* P = PC ? PC->GetPawn() : nullptr;
	if (!P) return true;
	// read the pawn's flags by name (CAMERA + MAP's pawn; no header dependency): the bike held (free camera / teleport) or a replay
	for (const TCHAR* Name : { TEXT("bBikeHeld"), TEXT("bReplayActive"), TEXT("bTeleportPending") })
		if (const FBoolProperty* B = FindFProperty<FBoolProperty>(P->GetClass(), Name))
			if (B->GetPropertyValue_InContainer(P)) return true;
	return false;
}

float AMXPoliceManager::LaneDistance(const FVector& P) const
{
	AMXTrafficManager* T = Traffic.Get();
	if (!T || !T->GetGraph()) return 1e9f;
	int32 Seg; float S, D;
	return T->GetGraph()->Nearest(P, 8000.0f, Seg, S, D) ? D : 1e9f;
}

bool AMXPoliceManager::FindLaneToward(const FVector& P, const FVector& Target, float MaxCm, int32& OutSeg, float& OutS) const
{
	AMXTrafficManager* T = Traffic.Get();
	if (!T || !T->GetGraph()) return false;
	const FMXTrafficGraph* G = T->GetGraph();
	const FVector ToT = (Target - P).GetSafeNormal2D();
	TArray<int32> Segs;
	G->SegmentsNear(P, MaxCm, Segs);
	float Best = 1e18f;
	OutSeg = INDEX_NONE;
	for (int32 Id : Segs)
	{
		const FMXTrafficSeg& Seg = G->Segments[Id];
		for (int32 I = 1; I < Seg.Pts.Num(); I++)
		{
			const FVector A = Seg.Pts[I - 1], B = Seg.Pts[I];
			const FVector AB = B - A;
			const float L2 = AB.SizeSquared2D();
			const float U = L2 > 1e-3f ? FMath::Clamp(FVector::DotProduct(FVector(P - A), AB) / L2, 0.0f, 1.0f) : 0.0f;
			const float Dd = FVector::Dist2D(P, A + AB * U);
			if (Dd > MaxCm) continue;
			const float Dot = FVector::DotProduct(AB.GetSafeNormal2D(), ToT);
			if (Dot < 0.3f) continue;
			const float Score = Dd - 600.0f * Dot;
			if (Score < Best) { Best = Score; OutSeg = Id; OutS = Seg.Cum[I - 1] + (Seg.Cum[I] - Seg.Cum[I - 1]) * U; }
		}
	}
	return OutSeg != INDEX_NONE;
}

bool AMXPoliceManager::HasSight(const AMXTrafficVehicle* V, const FVector& P) const
{
	// from the driver's eye to the rider's helmet and to the bike: sight if either line is clear. The bike pawn itself (its collision boxes)
	// is ignored, or every line would end on it.
	const FVector From = V->GetActorLocation() + FVector(0, 0, 160.0f);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXPoliceSight), false, V);
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController()) if (APawn* Pawn = PC->GetPawn()) Q.AddIgnoredActor(Pawn);
	FHitResult Hit;
	if (!GetWorld()->LineTraceSingleByChannel(Hit, From, P + FVector(0, 0, 170.0f), ECC_WorldStatic, Q)) return true;
	return !GetWorld()->LineTraceSingleByChannel(Hit, From, P + FVector(0, 0, 60.0f), ECC_WorldStatic, Q);
}

AMXTrafficVehicle* AMXPoliceManager::SpawnUnit(bool bAhead)
{
	AMXTrafficManager* T = Traffic.Get();
	if (!T || !T->GetGraph()) return nullptr;
	const FMXTrafficGraph* G = T->GetGraph();
	const FVector Bike = T->GetPlayerLocation();
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	const FVector View = PC && PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraLocation() : Bike;
	const FVector ViewDir = PC && PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraRotation().Vector() : FVector::ForwardVector;
	// a lane point 150-300 m away (ahead of the bike on its road when bAhead), out of the view's sight cone
	FVector Want = Bike;
	const FVector Vel = T->GetPlayerVelocity();
	if (bAhead && Vel.Size2D() > 300.0f) Want = Bike + Vel.GetSafeNormal2D() * Rand.FRandRange(20000.0f, 30000.0f);
	else Want = Bike + FRotator(0, Rand.FRandRange(0.0f, 360.0f), 0).Vector() * Rand.FRandRange(15000.0f, 30000.0f);
	for (int32 Try = 0; Try < 10; Try++)
	{
		const FVector P = Want + FRotator(0, Rand.FRandRange(0.0f, 360.0f), 0).Vector() * Rand.FRandRange(0.0f, 4000.0f) * Try;
		int32 Seg; float S, D;
		if (!G->Nearest(P, 9000.0f, Seg, S, D)) continue;
		const FVector L = G->PointAt(G->Segments[Seg], S);
		const float DB = FVector::Dist2D(L, Bike);
		if (DB < 9000.0f) continue;
		if (DB < 25000.0f && FVector::DotProduct((L - View).GetSafeNormal(), ViewDir) > 0.4f) continue;   // not popping in on screen
		// on the lane that heads toward the bike (the other one of the same road when this one runs away from it)
		FVector At = L;
		int32 TSeg; float TS;
		if (FindLaneToward(L, Bike, 1200.0f, TSeg, TS)) At = G->PointAt(G->Segments[TSeg], TS);
		if (AMXTrafficVehicle* V = T->SpawnAt(At, TEXT("police"), 1500.0f)) return V;
	}
	// no lane 150-300 m out (the player is in the open, away from the roads): the nearest lane within 1.5 km, whatever the view
	{
		int32 Seg; float S, D;
		if (G->Nearest(Bike, 150000.0f, Seg, S, D))
		{
			const FVector L = G->PointAt(G->Segments[Seg], S);
			FVector At = L;
			int32 TSeg; float TS;
			if (FindLaneToward(L, Bike, 1200.0f, TSeg, TS)) At = G->PointAt(G->Segments[TSeg], TS);
			if (AMXTrafficVehicle* V = T->SpawnAt(At, TEXT("police"), 1500.0f)) return V;
		}
	}
	return nullptr;
}

void AMXPoliceManager::ReleaseUnit(int32 Index)
{
	RecallOfficers(UnitList[Index], true);
	if (AMXTrafficVehicle* V = UnitList[Index].Car.Get())
	{
		V->SetSiren(false);
		if (AMXTrafficManager* T = Traffic.Get()) T->Recycle(V);
	}
	UnitList.RemoveAtSwap(Index);
}

void AMXPoliceManager::StartChase(const TCHAR* Why)
{
	if (State == EMXPoliceState::Pursuit || State == EMXPoliceState::Evading) return;
	State = EMXPoliceState::Pursuit;
	Wanted = FMath::Max(Wanted, 1);
	Heat = 1.0f;
	ChaseTimeS = 0.0f; LostS = 0.0f; StarT = 0.0f; BustT = 0.0f;
	Chases++;
	if (UnitList.Num() == 0) if (AMXTrafficVehicle* V = SpawnUnit(false)) UnitList.Add({ V });
	// riding the road when it starts: a second unit comes the other way, ahead of the bike (the cut-off)
	if (AMXTrafficManager* T = Traffic.Get())
		if (T->bPlayerOnRoad && T->PlayerSpeedKph > 30.0f)
			if (AMXTrafficVehicle* V = SpawnUnit(true)) UnitList.Add({ V });
	for (FUnit& U : UnitList) if (AMXTrafficVehicle* V = U.Car.Get()) { V->State = EMXTrafficState::Pursuit; V->SetSiren(true); U.bFree = false; U.Yaw = V->GetActorRotation().Yaw; }
	StatusText = TEXT("POLICE - PULL OVER");
	StatusT = 3.0f;
	UE_LOG(LogTemp, Display, TEXT("MXLife police: chase started (%s), %d unit(s)"), Why, UnitList.Num());
}

void AMXPoliceManager::EndChase(EMXPoliceState Outcome)
{
	State = Outcome;
	if (Outcome == EMXPoliceState::Busted) { Busts++; StatusText = TEXT("BUSTED"); }
	else if (Outcome == EMXPoliceState::Escaped) { Escapes++; if (StatusText != TEXT("SAFE AT HOME")) StatusText = TEXT("ESCAPED"); }
	StatusT = 4.0f;
	Wanted = 0; Heat = 0.0f; ChaseTimeS = 0.0f; LostS = 0.0f;
	// the units go back to the traffic as patrol cars (the far ones are recycled by UpdatePatrol); officers back in their cars first
	for (FUnit& U : UnitList) RecallOfficers(U, false);
	for (FUnit& U : UnitList)
		if (AMXTrafficVehicle* V = U.Car.Get())
		{
			V->SetSiren(false);
			V->State = EMXTrafficState::Stopped;
			V->ParkedT = Rand.FRandRange(4.0f, 9.0f);   // sits a moment, then rejoins the lanes
		}
	UE_LOG(LogTemp, Display, TEXT("MXLife police: chase ended: %s"), *StatusText);
}

// ---- patrol: keep 1-2 police cars in the traffic near the view ----------------------------------------------------------------------
void AMXPoliceManager::UpdatePatrol(float Dt)
{
	AMXTrafficManager* T = Traffic.Get();
	UMXWorldLifeSubsystem* O = Owner.Get();
	for (int32 I = UnitList.Num() - 1; I >= 0; I--)
	{
		AMXTrafficVehicle* V = UnitList[I].Car.Get();
		const bool bGone = !V || V->IsHidden() || V->Seg == INDEX_NONE && V->State == EMXTrafficState::Driving;
		const bool bFar = V && FVector::Dist2D(V->GetActorLocation(), T->GetPlayerLocation()) > kPatrolRadius * 1.3f;
		if (bGone) { UnitList.RemoveAtSwap(I); continue; }
		if (!O->bPolice || (bFar && State != EMXPoliceState::Pursuit && State != EMXPoliceState::Evading)) ReleaseUnit(I);
	}
	if (!O->bPolice) return;
	PatrolT -= Dt;
	const int32 WantPatrol = (T->GetGraph() && T->LaneKmNear > 1.0f) ? (T->LaneKmNear > 6.0f ? 2 : 1) : 0;
	if (State != EMXPoliceState::Pursuit && State != EMXPoliceState::Evading && UnitList.Num() < WantPatrol && PatrolT <= 0.0f)
	{
		PatrolT = 8.0f;
		if (AMXTrafficVehicle* V = SpawnUnit(false)) UnitList.Add({ V });
	}
	// a unit that sat after a chase rejoins the lanes as a patrol car
	for (FUnit& U : UnitList)
		if (AMXTrafficVehicle* V = U.Car.Get())
			if (V->State == EMXTrafficState::Stopped)
			{
				V->ParkedT -= Dt;
				if (V->ParkedT <= 0.0f && T->GetGraph())
				{
					int32 Seg; float S, D;
					if (T->GetGraph()->Nearest(V->GetActorLocation(), 6000.0f, Seg, S, D)) { V->State = EMXTrafficState::Driving; V->Seg = Seg; V->S = S; V->NextSeg = T->ChooseNext(Seg, V->Seed); V->Speed = 0.0f; U.bFree = false; }
					else V->ParkedT = 5.0f;
				}
			}
}

// ---- noticing --------------------------------------------------------------------------------------------------------------------
void AMXPoliceManager::UpdateNotice(float Dt)
{
	AMXTrafficManager* T = Traffic.Get();
	UMXWorldLifeSubsystem* O = Owner.Get();
	const float Agg = FMath::Max(O->PoliceAggression, 0.1f);
	const FVector Bike = T->GetPlayerLocation();
	// 11-08 rules (Johnny: "cops should not pursue you unless you are on a dirtbike or supermoto. walking driving should not trigger a pursuit
	// unless misbehaving"): riding the road / the town is an offence only on a motorbike (not road legal); misbehaving (crimes) in any mode
	const EMXPlayerMode PMode = O->GetPlayerMode();
	const bool bMotor = PMode == EMXPlayerMode::Motorbike;
	const bool bOnRoad = bMotor && T->bPlayerOnRoad && T->PlayerSpeedKph > 12.0f;   // riding the road, not standing on it
	float Rate = 0.0f;
	if (bOnRoad)
	{
		Rate = 1.0f;
		if (T->GetGraph() && T->GetGraph()->Segments.IsValidIndex(T->GetPlayerSeg()))
		{
			const float Limit = T->GetGraph()->Segments[T->GetPlayerSeg()].SpeedLimit * 0.036f;
			if (T->PlayerSpeedKph > Limit + 15.0f) Rate += 1.5f;
		}
	}
	PrevBikeHits = T->BikeHits;   // ramming now arrives as a crime report
	// crimes: a unit that sees the spot (within notice range) turns them into heat at once; one nobody sees still adds a third (a witness calls it in)
	for (const FMXCrime& Cr : O->GetRecentCrimes())
	{
		if (Cr.Time <= LastCrimeSeen) continue;
		LastCrimeSeen = Cr.Time;
		bool bWitnessed = false;
		for (FUnit& U : UnitList)
			if (AMXTrafficVehicle* V = U.Car.Get())
				if (FVector::Dist(V->GetActorLocation(), Cr.Where) < NoticeRangeM * 100.0f * Agg && HasSight(V, Cr.Where)) bWitnessed = true;
		Heat += Cr.Severity * Agg * (bWitnessed ? 1.6f : 0.35f);
		OffenceText = Cr.Kind.ToString();
		State = EMXPoliceState::Noticing;
	}
	if (bOnRoad) OffenceText = TEXT("motorbike on the road");
	bool bSeen = false;
	NearestUnitM = 1e6f;
	for (FUnit& U : UnitList)
		if (AMXTrafficVehicle* V = U.Car.Get())
		{
			const float D = FVector::Dist(V->GetActorLocation(), Bike);
			NearestUnitM = FMath::Min(NearestUnitM, D / 100.0f);
			if (D < NoticeRangeM * 100.0f * Agg && HasSight(V, Bike)) { bSeen = true; Rate *= D < 3000.0f ? 2.0f : 1.0f; }
		}
	if (bSeen && Rate > 0.0f) { Heat += Dt * Rate * Agg / FMath::Max(NoticeTimeS, 0.2f); State = EMXPoliceState::Noticing; }
	else { Heat = FMath::Max(0.0f, Heat - Dt * 0.15f); if (Heat <= 0.0f && State == EMXPoliceState::Noticing) State = EMXPoliceState::Calm; }
	if (Heat >= 1.0f) StartChase(TEXT("noticed on the road"));
}

// ---- driving ------------------------------------------------------------------------------------------------------------------------
void AMXPoliceManager::DriveLanes(FUnit& U, AMXTrafficVehicle* V, float Dt)
{
	AMXTrafficManager* T = Traffic.Get();
	const FMXTrafficGraph* G = T->GetGraph();
	const FVector Bike = T->GetPlayerLocation();
	// greedy routing: at the end of a lane piece take the turn whose departure ends nearest the bike
	if (G->Segments.IsValidIndex(V->Seg) && !G->Segments[V->Seg].bTurn)
	{
		const FMXTrafficSeg& Seg = G->Segments[V->Seg];
		float Best = 1e18f;
		for (int32 N : Seg.Next)
		{
			const FMXTrafficSeg& Turn = G->Segments[N];
			if (!G->Segments.IsValidIndex(Turn.TurnTo)) continue;
			const FMXTrafficSeg& Dep = G->Segments[Turn.TurnTo];
			// the departure piece's closest point to the bike (its ends and middle are enough at this scale)
			float D = FMath::Min3(FVector::DistSquared2D(Dep.Pts[0], Bike), FVector::DistSquared2D(Dep.Pts.Last(), Bike), FVector::DistSquared2D(Dep.Pts[Dep.Pts.Num() / 2], Bike));
			if (Turn.bUTurn) D *= 1.3f;
			if (D < Best) { Best = D; V->NextSeg = N; }
		}
		// the bike is behind: a U-turn onto the other lane (free driving to a point 15 m up it, then back on the lanes) instead of a loop
		const FVector Fwd = V->GetActorForwardVector();
		if (FVector::DotProduct((Bike - V->GetActorLocation()).GetSafeNormal2D(), Fwd) < -0.3f)
		{
			int32 TSeg; float TS;
			if (FindLaneToward(V->GetActorLocation(), Bike, 1500.0f, TSeg, TS))
			{
				U.bFree = true; U.Yaw = V->GetActorRotation().Yaw;
				U.UTurnSeg = TSeg; U.UTurnS = FMath::Min(TS + 1500.0f, G->Segments[TSeg].Length);
				return;
			}
		}
	}
	const float SavedMax = V->Spec.MaxKmh;
	V->State = EMXTrafficState::Driving;
	T->DriveOne(V, Dt, 1.7f, true);   // police speed: 1.7 x the limit, no right of way
	V->State = EMXTrafficState::Pursuit;
	V->Spec.MaxKmh = SavedMax;
}

void AMXPoliceManager::DriveFree(FUnit& U, AMXTrafficVehicle* V, const FVector& Target, float MaxSpeed, float Dt)
{
	const FVector P = V->GetActorLocation();
	const FVector To = (Target - P) * FVector(1, 1, 0);
	const float Dist = To.Size();
	// a bicycle model: the yaw rate a 35 degree steer gives at this speed, a little more at walking pace (they shunt)
	const float Wheelbase = V->Spec.Wheels.Num() >= 3 ? FMath::Abs(V->Spec.Wheels[0].X - V->Spec.Wheels[2].X) : 280.0f;
	const float MaxYawRate = FMath::RadiansToDegrees(FMath::Max(FMath::Abs(V->Speed), 250.0f) / Wheelbase * FMath::Tan(FMath::DegreesToRadians(35.0f)));
	const float WantYaw = To.Rotation().Yaw;
	const float DYaw = FMath::FindDeltaAngleDegrees(U.Yaw, WantYaw);
	U.Yaw = FMath::FixedTurn(U.Yaw, WantYaw, MaxYawRate * Dt);
	// speed: brake for a sharp turn and for the target, else full
	float Want = MaxSpeed;
	if (FMath::Abs(DYaw) > 60.0f) Want = FMath::Min(Want, 900.0f);
	Want = FMath::Min(Want, FMath::Sqrt(2.0f * 900.0f * FMath::Max(Dist - 300.0f, 0.0f)) + 100.0f);
	V->Speed = Want > V->Speed ? FMath::Min(Want, V->Speed + V->Spec.Accel * Dt) : FMath::Max(Want, V->Speed - 1100.0f * Dt);
	const FVector Fwd = FRotator(0, U.Yaw, 0).Vector();
	FVector NewP = P + Fwd * V->Speed * Dt;
	UMXWorldLifeSubsystem* O = Owner.Get();
	const bool bSolid = O && O->bPoliceSolidCars;
	// 11-11 Johnny: "police cars are glitching into each other": nothing kept the free-driving units apart. Every car within 10 m is a
	// circle (~0.32 x the two lengths): no driving into it (slowed), pushed out of it along the line between the two
	if (AMXTrafficManager* T = bSolid ? Traffic.Get() : nullptr)
		for (AMXTrafficVehicle* Oth : T->GetVehicles())
		{
			if (!Oth || Oth == V || Oth->IsHidden()) continue;
			FVector D = NewP - Oth->GetActorLocation();
			D.Z = 0.0f;
			const float Dd = float(D.Size());
			const float Rr = (V->Spec.Length + Oth->Spec.Length) * 0.32f + 40.0f;
			if (Dd >= Rr || Dd < 1.0f) continue;
			NewP += D / Dd * (Rr - Dd);
			if (FVector::DotProduct(-D / Dd, Fwd) > 0.3f) V->Speed = FMath::Min(V->Speed, 150.0f);
		}
	// the ground: a trace every frame while free (few cars, short chases)
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXPoliceGround), false, V);
	float Pitch = 0.0f;
	// 11-11 Johnny: "... and over buildings into the sky". The channel trace from 3 m up hit other cars' boxes (they block every channel), people
	// and roofs, and a slow car (step under 1 cm) took any rise, the next frame tracing from up there again. Solid: the static world only,
	// from 1.2 m up, and at most a kerb (25 cm) + 35 % of the step at any speed
	const bool bHit = bSolid
		? GetWorld()->LineTraceSingleByObjectType(Hit, NewP + FVector(0, 0, 120.0f), NewP - FVector(0, 0, 800.0f), FCollisionObjectQueryParams(ECC_WorldStatic), Q)
		: GetWorld()->LineTraceSingleByChannel(Hit, NewP + FVector(0, 0, 300.0f), NewP - FVector(0, 0, 800.0f), ECC_WorldStatic, Q);
	if (bHit)
	{
		// too steep to climb (> 35%): stop there
		const float Step = V->Speed * Dt;
		const float Climb = (Hit.ImpactPoint.Z - P.Z) / FMath::Max(Step, 1.0f);
		const bool bTooSteep = bSolid ? (Hit.bStartPenetrating || Hit.ImpactPoint.Z - P.Z > 25.0f + 0.35f * Step) : (Climb > 0.35f && Step > 1.0f);
		if (bTooSteep) { V->Speed *= 0.3f; NewP = P; }
		else { NewP.Z = Hit.ImpactPoint.Z; Pitch = -FMath::RadiansToDegrees(FMath::Atan2(Hit.ImpactNormal.X * Fwd.X + Hit.ImpactNormal.Y * Fwd.Y, Hit.ImpactNormal.Z)); }
	}
	U.StuckT = (V->Speed < 100.0f && Dist > 800.0f) ? U.StuckT + Dt : 0.0f;
	const float Steer = FMath::Clamp(DYaw, -35.0f, 35.0f);
	V->SetBraking(Want < V->Speed - 50.0f);
	V->SetPose(NewP, U.Yaw, Pitch, 0.0f);
	V->UpdateWheels(V->Speed * Dt, Steer);
}

void AMXPoliceManager::UpdatePursuit(float Dt)
{
	AMXTrafficManager* T = Traffic.Get();
	UMXWorldLifeSubsystem* O = Owner.Get();
	const float Agg = FMath::Max(O->PoliceAggression, 0.1f);
	const FVector Bike = T->GetPlayerLocation();
	const FVector BikeVel = T->GetPlayerVelocity();
	ChaseTimeS += Dt;
	// stars: time in the chase
	StarT += Dt * Agg;
	if (StarT > StarEveryS && Wanted < 5) { StarT = 0.0f; Wanted++; StatusText = FString::Printf(TEXT("WANTED %d"), Wanted); StatusT = 2.0f; }
	PrevBikeHits = T->BikeHits;
	for (const FMXCrime& Cr : O->GetRecentCrimes())
	{
		if (Cr.Time <= LastCrimeSeen) continue;
		LastCrimeSeen = Cr.Time;
		if (Cr.Severity >= 0.4f && Wanted < 5) { Wanted++; StatusText = FString::Printf(TEXT("WANTED %d"), Wanted); StatusT = 2.0f; }
	}
	// units: 1 + wanted / 2, the new ones ahead on the bike's road
	const int32 WantUnits = FMath::Min(1 + (Wanted + 1) / 2, 4);
	if (UnitList.Num() < WantUnits && FMath::Fmod(ChaseTimeS, 6.0f) < Dt)
		if (AMXTrafficVehicle* V = SpawnUnit(true)) { V->State = EMXTrafficState::Pursuit; V->SetSiren(true); UnitList.Add({ V, false, 0.0f, false, (float)V->GetActorRotation().Yaw }); }

	const float BikeLane = LaneDistance(Bike);
	const bool bBikeOffRoad = BikeLane > 1500.0f;
	UnitsWithSight = 0;
	NearestUnitM = 1e6f;
	for (FUnit& U : UnitList)
	{
		AMXTrafficVehicle* V = U.Car.Get();
		if (!V) continue;
		V->TickSiren(TimeS);
		V->SetFar(FVector::Dist2D(V->GetActorLocation(), Bike) > AMXTrafficVehicle::FarCm);
		V->SetDriverShown(!U.bOfficersOut);   // 11-09: the driver is one of the officers on foot
		{
			const EMXPlayerMode PM = O->GetPlayerMode();
			const bool bTarget = PM == EMXPlayerMode::OnFoot || BikeVel.Size2D() < 140.0f;
			const float DC = FVector::Dist2D(V->GetActorLocation(), Bike);
			APlayerController* PCx = GetWorld()->GetFirstPlayerController();
			if (O->bPoliceOnFoot && !U.bOfficersOut && bTarget && DC < 2200.0f && PCx && PCx->GetPawn()) DeployOfficers(U, V, PCx->GetPawn());
			// 11-10: a crashed bike: the officers go for its frame, clear of the rider
			if (U.bOfficersOut && PCx && PCx->GetPawn())
			{
				USceneComponent* Frame = nullptr;
				USceneComponent* Rider = nullptr;
				APawn* BikePawn = AMXOnFootCharacter::RidePawnOf(PCx->GetPawn());
				const UMXBikeV2Component* BC = BikePawn ? BikePawn->FindComponentByClass<UMXBikeV2Component>() : nullptr;
				if (O->bPoliceBeatBike && BC && BC->bCrashed)
				{
					FindBikeParts(BikePawn, Frame, Rider);
					if (BikePawn != PCx->GetPawn()) Rider = PCx->GetPawn()->GetRootComponent();   // ejected: the walker lying there is the rider
				}
				for (const TWeakObjectPtr<AMXNpcCharacter>& Of : U.Officers)
				{
					if (!Of.IsValid()) continue;
					Of->SetTargetBike(Frame, Rider);
					// 11-10: a second unit arriving at chase speed ran an officer over (o07); the units' own cars never knock their officers down
					if (Of->Combat) for (const FUnit& UU : UnitList) Of->Combat->IgnoreVehicle(UU.Car.Get());
				}
				if (Frame && StatusT <= 0.0f) { StatusText = TEXT("POLICE - AWAY FROM THE BIKE"); StatusT = 1.0f; }
			}
			if (U.bOfficersOut)
			{
				U.OutT += Dt;
				V->Speed = 0.0f; V->SetBraking(true);
				// the player got away from them (rode off, ran far): back in the car after a while
				if ((!bTarget && DC > 4000.0f && U.OutT > 4.0f) || DC > 9000.0f) RecallOfficers(U, false);
				NearestUnitM = FMath::Min(NearestUnitM, DC / 100.0f);
				UnitsWithSight++;   // its officers are right there
				continue;   // a parked unit does not drive
			}
		}
		const FVector P = V->GetActorLocation();
		const float D = FVector::Dist2D(P, Bike);
		NearestUnitM = FMath::Min(NearestUnitM, D / 100.0f);
		U.SightT -= Dt;
		// sight: 250 m, 400 m while the bike is on a road (a long straight is no hiding place)
		if (U.SightT <= 0.0f) { U.SightT = 0.25f; U.bSight = D < (bBikeOffRoad ? 25000.0f : 40000.0f) && HasSight(V, Bike); }
		if (U.bSight) UnitsWithSight++;
		// lanes or free
		if (!U.bFree && (D < kFreeRange || (bBikeOffRoad && D < kBackToLanes))) { U.bFree = true; U.Yaw = V->GetActorRotation().Yaw; }
		else if (U.bFree && U.UTurnSeg == INDEX_NONE && D > kBackToLanes && !bBikeOffRoad && T->GetGraph())
		{
			int32 Seg; float S, LD;
			if (T->GetGraph()->Nearest(P, 1500.0f, Seg, S, LD)) { U.bFree = false; V->Seg = Seg; V->S = S; V->NextSeg = T->ChooseNext(Seg, V->Seed); }
		}
		if (!U.bFree) { DriveLanes(U, V, Dt); continue; }
		// a U-turn far from the bike: drive onto the other lane's point, then back on the lanes
		if (U.UTurnSeg != INDEX_NONE && D >= kFreeRange && T->GetGraph()->Segments.IsValidIndex(U.UTurnSeg))
		{
			const FMXTrafficSeg& TS = T->GetGraph()->Segments[U.UTurnSeg];
			const FVector Goal = T->GetGraph()->PointAt(TS, U.UTurnS);
			DriveFree(U, V, Goal, 1100.0f, Dt);
			if (FVector::Dist2D(V->GetActorLocation(), Goal) < 450.0f || U.StuckT > 4.0f)
			{
				U.bFree = false; V->Seg = U.UTurnSeg; V->S = U.UTurnS; V->NextSeg = T->ChooseNext(U.UTurnSeg, V->Seed); U.UTurnSeg = INDEX_NONE; U.StuckT = 0.0f;
			}
			continue;
		}
		U.UTurnSeg = INDEX_NONE;
		// free: aim at a cut-off point ahead of the bike (further ahead the faster it goes), never past where a car can drive
		FVector Target = Bike + BikeVel * FMath::Clamp(D / 2500.0f, 0.3f, 1.5f);
		float Max = V->Spec.MaxKmh / 3.6f * 100.0f;
		const float MyLane = LaneDistance(P);
		if (MyLane > 1200.0f) Max = FMath::Min(Max, OffRoadKmh / 3.6f * 100.0f);   // off the road: a crawl
		if (bBikeOffRoad && LaneDistance(Target) > OffRoadLimitM * 100.0f)
		{
			// the bike is beyond where cars go: hold at the road edge nearest it
			int32 Seg; float S, LD;
			if (T->GetGraph()->Nearest(Bike, 30000.0f, Seg, S, LD)) Target = T->GetGraph()->PointAt(T->GetGraph()->Segments[Seg], S);
			else Target = P;   // no road within 300 m of the bike: stay put
			if (MyLane > OffRoadLimitM * 100.0f) Max = 0.0f;
		}
		// a person on foot is arrested, not run over: the car stops ~5 m short of a walker
		if (O->GetPlayerMode() == EMXPlayerMode::OnFoot) Max = FMath::Min(Max, FMath::Max(0.0f, (FVector::Dist2D(V->GetActorLocation(), Bike) - 500.0f) * 1.2f));
		DriveFree(U, V, Target, Max, Dt);
		if (U.StuckT > 6.0f && D > 6000.0f && T->GetGraph())   // wedged: back to the nearest lane
		{
			int32 Seg; float S, LD;
			if (T->GetGraph()->Nearest(P, 4000.0f, Seg, S, LD)) { U.bFree = false; V->Seg = Seg; V->S = S; V->NextSeg = T->ChooseNext(Seg, V->Seed); U.StuckT = 0.0f; }
		}
	}
	// busted: a unit right there and the bike stopped or crashed
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	APawn* RidePawn = PC ? AMXOnFootCharacter::RidePawnOf(PC->GetPawn()) : nullptr;   // the bike, also for the walker a crash ejected
	UMXBikeV2Component* BikeComp = RidePawn ? RidePawn->FindComponentByClass<UMXBikeV2Component>() : nullptr;
	const bool bCrashed = BikeComp && BikeComp->bCrashed;
	const UMXCombatComponent* PlayerCombat = PC && PC->GetPawn() ? PC->GetPawn()->FindComponentByClass<UMXCombatComponent>() : nullptr;
	float NearestOfficer = 1e9f;
	for (const FUnit& U2 : UnitList)
		for (const TWeakObjectPtr<AMXNpcCharacter>& Of : U2.Officers)
			if (Of.IsValid()) NearestOfficer = FMath::Min(NearestOfficer, (float)FVector::Dist2D(Of->GetActorLocation(), Bike));
	// down (a baton knockdown) or beaten to 30 health, with an officer at arm's length
	const bool bPlayerDown = PlayerCombat && (PlayerCombat->IsDown() || (PlayerCombat->Health <= 30.0f && NearestOfficer < 250.0f));
	// 11-10: a crashed bike with officers on foot: busted after ~7 s of them beating it (officers at the bike), not on the unit's arrival
	const bool bBeatBike = bCrashed && O->bPoliceBeatBike && O->bPoliceOnFoot;
	const bool bBusting = bBeatBike ? NearestOfficer < 300.0f
	                                : ((NearestUnitM * 100.0f < kBustRange && (BikeVel.Size2D() < 150.0f || bCrashed)) || (bPlayerDown && NearestOfficer < 400.0f));
	if (bBusting) BustT += Dt;
	else BustT = FMath::Max(0.0f, BustT - Dt);
	if (BustT > (bBeatBike ? 7.0f : 2.5f))
	{
		EndChase(EMXPoliceState::Busted);
		if (BikeComp) BikeComp->RespawnHome();
		// on foot: back up on your feet with full health (the walker carries RIDER RIG's COMBAT component)
		if (PC && PC->GetPawn()) if (UMXCombatComponent* PCmb = PC->GetPawn()->FindComponentByClass<UMXCombatComponent>()) PCmb->Revive();
		return;
	}
	// home: the apron ends it
	if (kHome.IsInsideXY(Bike)) { StatusText = TEXT("SAFE AT HOME"); EndChase(EMXPoliceState::Escaped); return; }
	// escape: nobody sees the bike for long enough
	const float Need = (EscapeAfterS + 4.0f * (Wanted - 1)) * Agg;
	// out of sight: the escape clock runs at half speed while the bike stays on a road (the radio keeps the cars on it)
	// officers on foot within 30 m see the player too (no escaping while being arrested)
	if (NearestOfficer < 3000.0f) UnitsWithSight++;
	if (bBeatBike || (bCrashed && O->bPoliceBeatBike)) UnitsWithSight++;   // 11-10: down is not getting away: the radio knows where he went down
	if (UnitsWithSight == 0) { LostS += bBikeOffRoad ? Dt : Dt * 0.5f; State = EMXPoliceState::Evading; }
	else { LostS = FMath::Max(0.0f, LostS - Dt * 2.0f); State = EMXPoliceState::Pursuit; }
	if (LostS >= Need) EndChase(EMXPoliceState::Escaped);
	if (StatusT <= 0.0f)
		StatusText = State == EMXPoliceState::Evading ? FString::Printf(TEXT("EVADING  %.0f s"), FMath::Max(0.0f, Need - LostS)) : FString::Printf(TEXT("POLICE CHASE  %.0f m"), NearestUnitM);
}

// ---- tick ---------------------------------------------------------------------------------------------------------------------------
void AMXPoliceManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(WorldLife);
	const double T0 = FPlatformTime::Seconds();
	UMXWorldLifeSubsystem* O = Owner.Get();
	AMXTrafficManager* T = Traffic.Get();
	if (!O || !T) return;
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	TimeS += Dt;
	StatusT = FMath::Max(0.0f, StatusT - Dt);
	if (!O->bPolice && (State == EMXPoliceState::Pursuit || State == EMXPoliceState::Evading || State == EMXPoliceState::Noticing)) { EndChase(EMXPoliceState::Calm); StatusText.Reset(); }
	TickOfficers(Dt);
	UpdatePatrol(Dt);
	Units = UnitList.Num();
	if (O->bPolice && !BikePaused())
	{
		if (State == EMXPoliceState::Pursuit || State == EMXPoliceState::Evading) UpdatePursuit(Dt);
		else
		{
			if ((State == EMXPoliceState::Busted || State == EMXPoliceState::Escaped) && StatusT <= 0.0f) { State = EMXPoliceState::Calm; StatusText.Reset(); }
			UpdateNotice(Dt);
			if (State == EMXPoliceState::Noticing && StatusT <= 0.0f) StatusText = TEXT("");
		}
	}
	O->WantedLevel = Wanted;
	TickMs = (float)((FPlatformTime::Seconds() - T0) * 1000.0);
}

// ---- 11-08: officers on foot ---------------------------------------------------------------------------------------------------------
void AMXPoliceManager::DeployOfficers(FUnit& U, AMXTrafficVehicle* V, AActor* Player)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	AMXCrowdManager* Crowd = O ? O->GetCrowd() : nullptr;
	if (!Crowd) return;
	const int32 N = Wanted >= 2 ? 2 : 1;
	const FVector Left = -V->GetActorRightVector();
	for (int32 I = 0; I < N; I++)
	{
		// out of the driver / passenger door, a step from the car
		const FVector Door = V->GetActorLocation() + V->GetActorForwardVector() * 40.0f + (I == 0 ? Left : -Left) * (V->Spec.Width * 0.5f + 70.0f);
		AMXNpcCharacter* Of = Crowd->AcquireNpc(EMXNpcRole::Officer, Door, V->GetActorRotation().Yaw + (I == 0 ? -90.0f : 90.0f), Rand.RandRange(1, 1 << 30),
		                                        FLinearColor(0.02f, 0.04f, 0.12f), false);
		if (!Of) break;
		Of->SetTarget(Player);
		U.Officers.Add(Of);
	}
	U.bOfficersOut = U.Officers.Num() > 0;
	U.OutT = 0.0f;
	if (U.bOfficersOut) { StatusText = TEXT("POLICE - GET DOWN"); StatusT = 2.5f; }
}

void AMXPoliceManager::RecallOfficers(FUnit& U, bool bNow)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	AMXCrowdManager* Crowd = O ? O->GetCrowd() : nullptr;
	AMXTrafficVehicle* V = U.Car.Get();
	for (TWeakObjectPtr<AMXNpcCharacter>& Of : U.Officers)
	{
		if (!Of.IsValid()) continue;
		if (bNow || !V || !Crowd) { if (Crowd) Crowd->ReleaseNpc(Of.Get()); continue; }
		// walk back to the door: TickOfficers releases them there (or after 10 s)
		Of->SetTarget(nullptr);
		Of->Mode = EMXNpcMode::Walk;
		Of->SetWalkGoal(V->GetActorLocation() - V->GetActorRightVector() * (V->Spec.Width * 0.5f + 40.0f), 300.0f);
		Of->CalmT = 0.0f;
	}
	if (bNow || !V || !Crowd) U.Officers.Reset();
	U.bOfficersOut = false;
}

// the crashed bike's frame ('Body') and the rider's pose ('GameRiderPose') on the bike pawn (read only; nullptr when the BP renames them)
void AMXPoliceManager::FindBikeParts(APawn* Pawn, USceneComponent*& OutFrame, USceneComponent*& OutRider)
{
	OutFrame = OutRider = nullptr;
	TInlineComponentArray<USceneComponent*> Parts(Pawn);
	for (USceneComponent* C : Parts)
	{
		if (C->GetFName() == TEXT("Body")) OutFrame = C;
		else if (C->GetFName() == TEXT("GameRiderPose")) OutRider = C;
	}
}

void AMXPoliceManager::TickOfficers(float Dt)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	AMXCrowdManager* Crowd = O ? O->GetCrowd() : nullptr;
	OfficersOnFoot = 0;
	for (FUnit& U : UnitList)
	{
		AMXTrafficVehicle* V = U.Car.Get();
		for (int32 I = U.Officers.Num() - 1; I >= 0; I--)
		{
			AMXNpcCharacter* Of = U.Officers[I].Get();
			if (!Of || !Of->IsActive()) { U.Officers.RemoveAt(I); continue; }
			OfficersOnFoot++;
			if (U.bOfficersOut) continue;
			// walking back: in the car at the door, or after 10 s
			const bool bBack = !V || FVector::Dist2D(Of->GetActorLocation(), V->GetActorLocation()) < V->Spec.Width * 0.5f + 160.0f || Of->CalmT > 10.0f;
			if (bBack && Crowd) { Crowd->ReleaseNpc(Of); U.Officers.RemoveAt(I); }
		}
	}
}

TArray<AActor*> AMXPoliceManager::GetUnitActors() const
{
	TArray<AActor*> Out;
	for (const FUnit& U : UnitList) if (AMXTrafficVehicle* V = U.Car.Get()) Out.Add(V);
	return Out;
}

FString AMXPoliceManager::StatsLine() const
{
	static const TCHAR* Names[] = { TEXT("calm"), TEXT("noticing"), TEXT("pursuit"), TEXT("evading"), TEXT("busted"), TEXT("escaped") };
	return FString::Printf(TEXT("police %s heat %.2f wanted %d units %d (sight %d) nearest %.0f m lost %.1f s | chases %d busts %d escapes %d %.2f ms"),
		Names[(int32)State], Heat, Wanted, Units, UnitsWithSight, NearestUnitM, LostS, Chases, Busts, Escapes, TickMs);
}
