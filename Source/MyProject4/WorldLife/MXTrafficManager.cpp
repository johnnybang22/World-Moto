// MXTrafficManager.cpp - see the header. Units: cm, cm/s, seconds. "The player" = the possessed pawn (the bike); "the view" = the camera
// (the free camera when it flies, so traffic lives around whatever Johnny looks at).
#include "MXTrafficManager.h"
#include "MXTrafficGraph.h"
#include "MXWorldLifeSubsystem.h"
#include "../v2/MXBikeV2Component.h"
#include "../v2/MXCombatComponent.h"
#include "MXNpcCharacter.h"
#include "MXCrowdManager.h"
#include "Engine/World.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "DrawDebugHelpers.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
constexpr float kAccelCurveLat = 260.0f;    // cm/s^2 lateral a driver accepts in a bend
constexpr float kBrake = 650.0f;            // cm/s^2 comfortable braking
constexpr float kBrakeHard = 1100.0f;       // cm/s^2 for the bike
constexpr float kFollowT = 1.5f;            // s headway
constexpr float kFollowMin = 250.0f;        // cm bumper gap at rest
constexpr float kYieldLook = 4000.0f;       // cm before a stop line the yield check starts
constexpr float kBoxApproach = 3500.0f;     // cm: a priority car this close to the node (or 2.5 s away) blocks a yielder
constexpr float kParkSpeed = 220.0f;        // cm/s pulling in
constexpr float kReverseSpeed = 160.0f;     // cm/s pulling out
constexpr float kTraceEvery = 0.2f;         // s between ground traces per vehicle
constexpr float kSpawnEvery = 0.5f;
constexpr float kBikeCorridor = 3500.0f;    // cm ahead a driver watches for the bike
}

AMXTrafficManager::AMXTrafficManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	Rand.Initialize(20261107);
}

void AMXTrafficManager::Init(UMXWorldLifeSubsystem* InOwner, FMXTrafficGraph* InGraph)
{
	Owner = InOwner;
	Graph = InGraph;
	LoadSpecs();
	BlockDriveSpots();
}

void AMXTrafficManager::EndPlay(const EEndPlayReason::Type Reason)
{
	for (AMXTrafficVehicle* V : Vehicles) if (V) V->Destroy();
	for (AMXTrafficVehicle* V : Pool) if (V) V->Destroy();
	Vehicles.Reset(); Pool.Reset();
	Super::EndPlay(Reason);
}

// ---- specs -------------------------------------------------------------------------------------------------------------------------
static FVector JVec(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, const FVector& Def)
{
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (O->TryGetArrayField(Key, A) && A->Num() >= 3) return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
	if (A && A->Num() == 2) return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), 0.0);
	return Def;
}

void AMXTrafficManager::LoadSpecs()
{
	Specs.Reset();
	FString Path = FPaths::ProjectDir() / TEXT("Data/WorldLife/vehicles.json");   // 11-11: Data/, the old Content copy a fallback
	if (!FPaths::FileExists(Path)) Path = FPaths::ProjectContentDir() / TEXT("WorldLife") / TEXT("vehicles.json");
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (FFileHelper::LoadFileToString(Text, *Path))
	{
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		FJsonSerializer::Deserialize(Reader, Root);
	}
	const TArray<TSharedPtr<FJsonValue>>* JV = nullptr;
	if (Root.IsValid() && Root->TryGetArrayField(TEXT("vehicles"), JV))
	{
		for (const TSharedPtr<FJsonValue>& V : *JV)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FMXVehicleSpec S;
			S.Name = O->GetStringField(TEXT("name"));
			S.Kind = FName(*O->GetStringField(TEXT("kind")));
			S.BodyMesh = O->GetStringField(TEXT("body"));
			S.BodyScale = JVec(O, TEXT("body_scale"), FVector(1, 1, 1));
			S.BodyOffset = JVec(O, TEXT("body_offset"), FVector::ZeroVector);
			const FVector BR = JVec(O, TEXT("body_rotation"), FVector::ZeroVector);
			S.BodyRotation = FRotator(BR.X, BR.Y, BR.Z);
			S.WheelMesh = O->HasField(TEXT("wheel")) ? O->GetStringField(TEXT("wheel")) : FString();
			S.WheelMeshRear = O->HasField(TEXT("wheel_rear")) ? O->GetStringField(TEXT("wheel_rear")) : FString();
			S.FarMesh = O->HasField(TEXT("far")) ? O->GetStringField(TEXT("far")) : FString();
			S.MassKg = O->HasField(TEXT("mass")) ? (float)O->GetNumberField(TEXT("mass")) : (S.Kind == TEXT("truck") ? 6000.0f : 1500.0f);
			S.bDriver = O->HasField(TEXT("driver"));
			S.DriverSeat = JVec(O, TEXT("driver"), FVector::ZeroVector);
			const TArray<TSharedPtr<FJsonValue>>* JB = nullptr;
			if (O->TryGetArrayField(TEXT("boxes"), JB))
				for (const TSharedPtr<FJsonValue>& BV : *JB)
				{
					const TArray<TSharedPtr<FJsonValue>>& A = BV->AsArray();
					if (A.Num() < 6) continue;
					S.BoxCentres.Add(FVector(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber()));
					S.BoxExtents.Add(FVector(A[3]->AsNumber(), A[4]->AsNumber(), A[5]->AsNumber()));
				}
			S.ColorParam = O->HasField(TEXT("color_param")) ? O->GetStringField(TEXT("color_param")) : FString();
			S.ColorSlot = O->HasField(TEXT("color_slot")) ? (int32)O->GetNumberField(TEXT("color_slot")) : 0;
			const TArray<TSharedPtr<FJsonValue>>* JL = nullptr;
			if (O->TryGetArrayField(TEXT("lights"), JL))
				for (const TSharedPtr<FJsonValue>& LV : *JL)
				{
					const TSharedPtr<FJsonObject> LO = LV->AsObject();
					FMXVehicleLightSpec L;
					L.Pos = JVec(LO, TEXT("pos"), FVector::ZeroVector);
					const FVector Sz = JVec(LO, TEXT("size"), FVector(20, 10, 0));
					L.Size = FVector2D(Sz.X, Sz.Y);
					L.Kind = FName(*LO->GetStringField(TEXT("kind")));
					L.bFacesBack = L.Kind != TEXT("head");
					L.Yaw = LO->HasField(TEXT("yaw")) ? (float)LO->GetNumberField(TEXT("yaw")) : 0.0f;
					S.Lights.Add(L);
				}
			S.WheelScale = JVec(O, TEXT("wheel_scale"), FVector(1, 1, 1));
			const FVector WR = JVec(O, TEXT("wheel_rotation"), FVector::ZeroVector);
			S.WheelRotation = FRotator(WR.X, WR.Y, WR.Z);
			S.WheelRadius = O->HasField(TEXT("wheel_radius")) ? O->GetNumberField(TEXT("wheel_radius")) : 33.0;
			const TArray<TSharedPtr<FJsonValue>>* JW = nullptr;
			if (O->TryGetArrayField(TEXT("wheels"), JW))
				for (const TSharedPtr<FJsonValue>& W : *JW) { const TArray<TSharedPtr<FJsonValue>>& A = W->AsArray(); if (A.Num() >= 3) S.Wheels.Add(FVector(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber())); }
			S.Length = O->HasField(TEXT("length")) ? O->GetNumberField(TEXT("length")) : 450.0;
			S.Width = O->HasField(TEXT("width")) ? O->GetNumberField(TEXT("width")) : 185.0;
			S.Height = O->HasField(TEXT("height")) ? O->GetNumberField(TEXT("height")) : 150.0;
			S.MaxKmh = O->HasField(TEXT("max_kmh")) ? O->GetNumberField(TEXT("max_kmh")) : 120.0;
			S.Accel = O->HasField(TEXT("accel")) ? O->GetNumberField(TEXT("accel")) : 280.0;
			S.Weight = O->HasField(TEXT("weight")) ? O->GetNumberField(TEXT("weight")) : 1.0;
			S.ParkWeight = O->HasField(TEXT("park_weight")) ? O->GetNumberField(TEXT("park_weight")) : 1.0;
			const TArray<TSharedPtr<FJsonValue>>* JC = nullptr;
			if (O->TryGetArrayField(TEXT("colors"), JC))
				for (const TSharedPtr<FJsonValue>& C : *JC) { const TArray<TSharedPtr<FJsonValue>>& A = C->AsArray(); if (A.Num() >= 3) S.Colors.Add(FLinearColor(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber(), 1.0f)); }
			Specs.Add(S);
		}
	}
	if (Specs.Num() == 0)
	{
		FMXVehicleSpec S;
		S.Name = TEXT("fallback_box"); S.BodyMesh = TEXT("/Engine/BasicShapes/Cube.Cube"); S.BodyScale = FVector(4.4f, 1.8f, 1.2f); S.BodyOffset = FVector(0, 0, 92);
		S.Colors.Add(FLinearColor(0.7f, 0.1f, 0.1f));
		Specs.Add(S);
	}
	UE_LOG(LogTemp, Log, TEXT("MXLife traffic: %d vehicle specs from %s"), Specs.Num(), *Path);
}

int32 AMXTrafficManager::PickSpec(bool bForParking, int32 Seed) const
{
	float Total = 0.0f;
	for (const FMXVehicleSpec& S : Specs) Total += S.Weight * (bForParking ? S.ParkWeight : 1.0f);
	if (Total <= 0.0f) return 0;
	FRandomStream R(Seed);
	float Pick = R.FRand() * Total;
	for (int32 I = 0; I < Specs.Num(); I++)
	{
		Pick -= Specs[I].Weight * (bForParking ? Specs[I].ParkWeight : 1.0f);
		if (Pick <= 0.0f) return I;
	}
	return Specs.Num() - 1;
}

// ---- pool ----------------------------------------------------------------------------------------------------------------------------
AMXTrafficVehicle* AMXTrafficManager::Acquire(int32 SpecIdx)
{
	AMXTrafficVehicle* V = nullptr;
	for (int32 I = 0; I < Pool.Num(); I++)
		if (Pool[I] && Pool[I]->SpecIndex == SpecIdx) { V = Pool[I]; Pool.RemoveAtSwap(I); break; }
	if (!V && Pool.Num() > 0 && Pool.Num() + Vehicles.Num() > 90) { V = Pool.Pop(); }   // reuse any rather than grow forever
	if (!V)
	{
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SP.ObjectFlags |= RF_Transient;
		V = GetWorld()->SpawnActor<AMXTrafficVehicle>(AMXTrafficVehicle::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (!V) return nullptr;
	}
	if (V->SpecIndex != SpecIdx || !V->Body->GetStaticMesh())
	{
		V->SpecIndex = SpecIdx;
		V->Configure(Specs[FMath::Clamp(SpecIdx, 0, Specs.Num() - 1)], Rand.RandRange(0, 1000), Rand.RandRange(1, 1 << 30));
	}
	else
	{
		FRandomStream R(Rand.RandRange(1, 1 << 30));
		V->SpeedFactor = R.FRandRange(0.9f, 1.12f);
	}
	V->State = EMXTrafficState::Driving;
	V->Spot = INDEX_NONE; V->Path.Reset(); V->PathCum.Reset(); V->PathS = 0.0f; V->ParkedT = 0.0f; V->LastSpotChecked = INDEX_NONE;
	V->GroundZ = 0.0f; V->NextTraceT = 0.0f; V->WaitT = 0.0f; V->PursuitT = 0.0f; V->LostT = 0.0f; V->bSiren = false;
	V->SetBraking(false);
	V->SetActiveVisual(true);
	if (UMXWorldLifeSubsystem* O = Owner.Get()) V->SetSolid(O->bCarsSolid);
	V->bPoseInit = false;
	Vehicles.Add(V);
	SpawnsTotal++;
	return V;
}

void AMXTrafficManager::Recycle(AMXTrafficVehicle* V)
{
	if (!V) return;
	if (Graph && Graph->Parking.IsValidIndex(V->Spot) && Graph->Parking[V->Spot].Occupant == V) Graph->Parking[V->Spot].Occupant = nullptr;
	V->Spot = INDEX_NONE;
	V->Seg = INDEX_NONE;
	V->Speed = 0.0f;
	V->SetActiveVisual(false);
	V->SetActorLocation(FVector(0, 0, -100000.0f));
	Vehicles.RemoveSingleSwap(V);
	Pool.Add(V);
}

void AMXTrafficManager::PlaceOnLane(AMXTrafficVehicle* V, int32 SegId, float S, float Speed)
{
	const FMXTrafficSeg& Seg = Graph->Segments[SegId];
	V->State = EMXTrafficState::Driving;
	V->Seg = SegId;
	V->S = FMath::Clamp(S, 0.0f, Seg.Length);
	V->NextSeg = ChooseNext(SegId, V->Seed + (int32)S);
	V->Speed = Speed;
	const FVector P = Graph->PointAt(Seg, V->S);
	const FVector D = Graph->DirAt(Seg, V->S);
	V->GroundZ = GroundZAt(P, P.Z);
	V->NextTraceT = TimeS + Rand.FRandRange(0.0f, kTraceEvery);
	ApplyPose(V, P, D, 0.0f, 0.0f, 0.0f);
}

void AMXTrafficManager::PlaceParked(AMXTrafficVehicle* V, int32 SpotIdx)
{
	FMXParkingSpot& Spot = Graph->Parking[SpotIdx];
	V->State = EMXTrafficState::Parked;
	V->Spot = SpotIdx;
	V->Seg = Spot.Seg;
	V->S = Graph->Segments[Spot.Seg].Cum.IsValidIndex(Spot.Idx) ? Graph->Segments[Spot.Seg].Cum[Spot.Idx] : 0.0f;
	V->NextSeg = ChooseNext(Spot.Seg, V->Seed);
	V->Speed = 0.0f;
	V->ParkedT = Rand.FRandRange(90.0f, 900.0f);
	Spot.Occupant = V;
	const FVector Fwd = FRotator(0, Spot.Yaw, 0).Vector();
	// the path it will reverse out along: from the lane point to the spot
	const FMXTrafficSeg& Seg = Graph->Segments[Spot.Seg];
	const FVector LaneP = Graph->PointAt(Seg, V->S);
	const FVector LaneD = Graph->DirAt(Seg, V->S);
	BuildPath(V, LaneP, LaneD, Spot.P, Fwd);
	V->PathS = V->PathCum.Num() ? V->PathCum.Last() : 0.0f;
	V->GroundZ = GroundZAt(Spot.P, Spot.P.Z);
	ApplyPose(V, Spot.P, Fwd, 0.0f, 0.0f, 0.0f);
}

AMXTrafficVehicle* AMXTrafficManager::SpawnAt(const FVector& P, FName Kind, float SpeedCmS)
{
	if (!Graph) return nullptr;
	int32 SegId; float S, D;
	if (!Graph->Nearest(P, 6000.0f, SegId, S, D)) return nullptr;
	int32 SpecIdx = INDEX_NONE;
	for (int32 I = 0; I < Specs.Num(); I++) if (Specs[I].Kind == Kind) { SpecIdx = I; break; }
	if (SpecIdx == INDEX_NONE) SpecIdx = PickSpec(false, Rand.RandRange(1, 1 << 30));
	AMXTrafficVehicle* V = Acquire(SpecIdx);
	if (V) PlaceOnLane(V, SegId, S, SpeedCmS);
	return V;
}

int32 AMXTrafficManager::ChooseNext(int32 SegId, int32 Seed) const
{
	if (!Graph || !Graph->Segments.IsValidIndex(SegId)) return INDEX_NONE;
	const FMXTrafficSeg& Seg = Graph->Segments[SegId];
	if (Seg.Next.Num() == 0) return INDEX_NONE;
	if (Seg.bTurn) return Seg.Next[0];
	// a lane piece: weight the turns - straight on x3, a U-turn only when it is the only way
	FRandomStream R(Seed * 7919 + SegId);
	const FVector D0 = Graph->DirAt(Seg, Seg.Length - 1.0f);
	float Total = 0.0f;
	TArray<float> W;
	for (int32 N : Seg.Next)
	{
		const FMXTrafficSeg& T = Graph->Segments[N];
		float Wt = 1.0f;
		if (T.bUTurn) Wt = Seg.Next.Num() > 1 ? 0.0f : 1.0f;
		else if (T.Pts.Num() >= 2)
		{
			const FVector D1 = (T.Pts.Last() - T.Pts[0]).GetSafeNormal2D();
			const float Dot = FVector::DotProduct(FVector(D0.X, D0.Y, 0).GetSafeNormal(), D1);
			Wt = Dot > 0.85f ? 3.0f : 1.0f;
		}
		W.Add(Wt); Total += Wt;
	}
	float Pick = R.FRand() * Total;
	for (int32 I = 0; I < W.Num(); I++) { Pick -= W[I]; if (Pick <= 0.0f) return Seg.Next[I]; }
	return Seg.Next.Last();
}

// ---- the player and the view -------------------------------------------------------------------------------------------------------
void AMXTrafficManager::UpdatePlayer(float Dt)
{
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	APawn* P = PC ? PC->GetPawn() : nullptr;
	bPlayerValid = P != nullptr;
	if (P)
	{
		PlayerPrevLoc = PlayerLoc;
		PlayerLoc = P->GetActorLocation();
		if (Dt > 1e-4f) PlayerVel = FMath::Lerp(PlayerVel, (PlayerLoc - PlayerPrevLoc) / Dt, 0.5f);
		if (FVector::DistSquared(PlayerLoc, PlayerPrevLoc) > FMath::Square(5000.0f)) PlayerVel = FVector::ZeroVector;   // a teleport
		PlayerSpeedKph = PlayerVel.Size2D() * 0.036f;
		int32 SegId; float S, D;
		if (Graph->Nearest(PlayerLoc, 1500.0f, SegId, S, D))
		{
			PlayerSeg = SegId; PlayerS = S; PlayerLaneDist = D;
			const FMXTrafficSeg& Seg = Graph->Segments[SegId];
			bPlayerOnRoad = D < Seg.HalfWidth * 2.0f + 60.0f && FMath::Abs(PlayerLoc.Z - Graph->PointAt(Seg, S).Z) < 400.0f;
			PlayerRoad = bPlayerOnRoad ? Seg.Road : FString();
		}
		else { PlayerSeg = INDEX_NONE; PlayerLaneDist = 1e9f; bPlayerOnRoad = false; PlayerRoad.Reset(); }
	}
	if (PC && PC->PlayerCameraManager)
	{
		ViewLoc = PC->PlayerCameraManager->GetCameraLocation();
		ViewDir = PC->PlayerCameraManager->GetCameraRotation().Vector();
	}
	else if (P) { ViewLoc = PlayerLoc; ViewDir = P->GetActorForwardVector(); }
	// 11-10: people on foot (a second police unit drove through an officer crossing to the bike, o07)
	PeopleLoc.Reset(); PeopleVel.Reset();
	if (UMXWorldLifeSubsystem* O = Owner.Get())
		if (AMXCrowdManager* Crowd = O->GetCrowd())
			for (AActor* A : Crowd->GetNpcActors())
				if (A && A != P) { PeopleLoc.Add(A->GetActorLocation()); PeopleVel.Add(A->GetVelocity()); }
}

bool AMXTrafficManager::IsVisibleFrom(const FVector& P, const FVector& VLoc, const FVector& VDir, float NearCm) const
{
	const FVector To = P - VLoc;
	const float Dist = To.Size();
	if (Dist < NearCm) return true;
	if (Dist > 32000.0f) return false;
	return FVector::DotProduct(To / Dist, VDir) > 0.25f;
}

// ---- spawning ------------------------------------------------------------------------------------------------------------------------
void AMXTrafficManager::SpawnDespawn(float Dt)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	if (!O) return;
	const float Radius = FMath::Max(O->TrafficRadiusM, 100.0f) * 100.0f;
	const float SpawnMin = Radius * 0.3f;
	const float Despawn = Radius * 1.25f;
	const FVector Focus = ViewLoc;

	// recycle what is far away (or everything when the switch is off)
	for (int32 I = Vehicles.Num() - 1; I >= 0; I--)
	{
		AMXTrafficVehicle* V = Vehicles[I];
		if (!V) { Vehicles.RemoveAtSwap(I); continue; }
		const bool bParkedKind = V->State == EMXTrafficState::Parked;
		const bool bPolice = V->Spec.Kind == TEXT("police") || V->Spec.Kind == TEXT("policebike");
		if (bPolice) continue;   // AMXPoliceManager owns the police cars (patrol and chase) and recycles them itself
		const float D = FVector::Dist2D(V->GetActorLocation(), Focus);
		const bool bOff = bParkedKind ? !O->bParkedCars : !O->bTraffic;
		if (bOff || D > Despawn * (bParkedKind ? 1.0f : 1.0f) && (D > Despawn * 1.4f || !IsVisibleFrom(V->GetActorLocation(), ViewLoc, ViewDir, 8000.0f)))
			Recycle(V);
	}
	NumDriving = NumParked = 0;
	for (AMXTrafficVehicle* V : Vehicles) { if (V->State == EMXTrafficState::Parked) NumParked++; else NumDriving++; }
	NumPooled = Pool.Num();

	Graph->SegmentsNear(Focus, Radius, NearSegs);
	LaneLenNear = Graph->LaneLengthNear(Focus, Radius);
	LaneKmNear = LaneLenNear / 100000.0f;
	TargetDriving = 0;
	if (O->bTraffic && LaneKmNear > 0.2f)
		TargetDriving = FMath::Clamp(FMath::RoundToInt(O->TrafficDensity * LaneKmNear), FMath::Min(4, O->TrafficMaxVehicles), FMath::Max(0, O->TrafficMaxVehicles));

	int32 Budget = 2;
	for (int32 Try = 0; Try < 24 && NumDriving < TargetDriving && Budget > 0 && NearSegs.Num() > 0; Try++)
	{
		const int32 SegId = NearSegs[Rand.RandRange(0, NearSegs.Num() - 1)];
		const FMXTrafficSeg& Seg = Graph->Segments[SegId];
		if (Seg.Length < 600.0f) continue;
		const float S = Rand.FRandRange(100.0f, Seg.Length - 100.0f);
		const FVector P = Graph->PointAt(Seg, S);
		const float D = FVector::Dist2D(P, Focus);
		if (D < SpawnMin || D > Radius) continue;
		if (IsVisibleFrom(P, ViewLoc, ViewDir, 9000.0f) && D < 30000.0f) continue;
		bool bClear = true;
		if (const TArray<AMXTrafficVehicle*>* On = Occupancy.Find(SegId))
			for (AMXTrafficVehicle* W : *On) if (FMath::Abs(W->S - S) < 2500.0f) { bClear = false; break; }
		if (!bClear) continue;
		AMXTrafficVehicle* V = Acquire(PickSpec(false, Rand.RandRange(1, 1 << 30)));
		if (!V) break;
		PlaceOnLane(V, SegId, S, Seg.SpeedLimit * 0.7f * O->TrafficSpeedScale);
		NumDriving++; Budget--;
	}
	// parked cars at the lots near the view
	if (O->bParkedCars && Graph->Parking.Num() > 0)
	{
		const float ParkR = FMath::Min(Radius, 30000.0f);
		int32 Near = 0, Free = 0;
		for (const FMXParkingSpot& Sp : Graph->Parking)
			if (!Sp.bBlocked && FVector::DistSquared2D(Sp.P, Focus) < ParkR * ParkR) { Near++; if (!Sp.Occupant.IsValid()) Free++; }
		const int32 Target = FMath::Min(O->ParkedMaxVehicles, FMath::RoundToInt(Near * 0.45f));
		int32 PBudget = 2;
		for (int32 Try = 0; Try < 30 && NumParked < Target && PBudget > 0 && Free > 0; Try++)
		{
			const int32 Idx = Rand.RandRange(0, Graph->Parking.Num() - 1);
			FMXParkingSpot& Sp = Graph->Parking[Idx];
			if (Sp.bBlocked || Sp.Occupant.IsValid() || FVector::DistSquared2D(Sp.P, Focus) > ParkR * ParkR) continue;
			if (IsVisibleFrom(Sp.P, ViewLoc, ViewDir, 6000.0f) && FVector::Dist2D(Sp.P, Focus) < 30000.0f) continue;   // never appear in view inside 300 m
			AMXTrafficVehicle* V = Acquire(PickSpec(true, Rand.RandRange(1, 1 << 30)));
			if (!V) break;
			PlaceParked(V, Idx);
			NumParked++; PBudget--; Free--;
		}
	}
}

// ---- driving -------------------------------------------------------------------------------------------------------------------------
float AMXTrafficManager::GroundZAt(const FVector& P, float Fallback) const
{
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXTrafficGround), true);   // complex: the road meshes' and the landscape's real surface
	const FCollisionObjectQueryParams OQ(ECC_WorldStatic);               // static ground only: never a car (WorldDynamic boxes), never the bike
	if (GetWorld()->LineTraceSingleByObjectType(Hit, P + FVector(0, 0, 300.0f), P - FVector(0, 0, 600.0f), OQ, Q)) return Hit.ImpactPoint.Z;
	return Fallback;
}

void AMXTrafficManager::ApplyPose(AMXTrafficVehicle* V, const FVector& P, const FVector& Dir, float Dt, float DeltaS, float SteerDeg)
{
	// 11-08 ground follow (Johnny: "the vehicles sometimes glitch with the floor"): the car stands on the ground under its wheels, not on the
	// lane's baked heights. Four traces each update (front / rear axle, left / right track; the manager's distance tiers already thin the
	// updates out far away), pitch and roll from them, and a short settle (~70 ms) so a seam between road pieces does not jerk the body.
	const FVector F = FVector(Dir.X, Dir.Y, 0.0f).GetSafeNormal();
	const FVector R(-F.Y, F.X, 0.0f);
	const float HalfWb = V->Spec.Wheels.Num() >= 3 ? FMath::Max(FMath::Abs(V->Spec.Wheels[0].X - V->Spec.Wheels[2].X) * 0.5f, 80.0f) : 140.0f;
	const float HalfTr = V->Spec.Wheels.Num() >= 2 ? FMath::Max(FMath::Abs(V->Spec.Wheels[0].Y - V->Spec.Wheels[1].Y) * 0.5f, 50.0f) : 80.0f;
	const FVector Mid = V->Spec.Wheels.Num() >= 4 ? FVector((V->Spec.Wheels[0].X + V->Spec.Wheels[2].X) * 0.5f, 0, 0) : FVector::ZeroVector;
	const FVector C = P + F * Mid.X;
	const float Fallback = V->bPoseInit ? V->TargetZ : P.Z;
	const float Zf = GroundZAt(C + F * HalfWb, Fallback), Zr = GroundZAt(C - F * HalfWb, Fallback);
	const float Zl = GroundZAt(C - R * HalfTr, Fallback), Zrt = GroundZAt(C + R * HalfTr, Fallback);
	V->TargetZ = FMath::Max((Zf + Zr) * 0.5f, (Zl + Zrt) * 0.5f);   // the higher pair: a wheel never sinks into a crown or a kerb
	V->TargetPitch = FMath::RadiansToDegrees(FMath::Atan2(Zf - Zr, 2.0f * HalfWb));
	V->TargetRoll = FMath::RadiansToDegrees(FMath::Atan2(Zl - Zrt, 2.0f * HalfTr));
	const float A = (!V->bPoseInit || Dt <= 0.0f) ? 1.0f : 1.0f - FMath::Exp(-Dt / 0.07f);
	V->GroundZ = V->bPoseInit ? FMath::Lerp(V->GroundZ, V->TargetZ, A) : V->TargetZ;
	const float Pitch = V->bPoseInit ? FMath::Lerp(V->Pitch, V->TargetPitch, A) : V->TargetPitch;
	const float Roll = V->bPoseInit ? FMath::Lerp(V->Roll, V->TargetRoll, A) : V->TargetRoll;
	V->bPoseInit = true;
	const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(Dir.Y, Dir.X));
	// the root sits on the ground under the wheelbase centre: shift back from the axle centre to the root along the body
	const FVector Root(P.X, P.Y, V->GroundZ - Mid.X * FMath::Tan(FMath::DegreesToRadians(Pitch)));
	V->SetPose(Root, Yaw, Pitch, Roll);
	V->SetMoveVelocity(Dt > 0.0f ? F * (DeltaS / Dt) : FVector::ZeroVector);
	V->UpdateWheels(DeltaS, SteerDeg);
}

bool AMXTrafficManager::FindLeader(const AMXTrafficVehicle* V, float MaxAhead, float& OutGap, float& OutSpeed) const
{
	bool bFound = false;
	OutGap = MaxAhead; OutSpeed = 0.0f;
	int32 SegId = V->Seg;
	float From = V->S;
	float Base = 0.0f;   // path distance to the start of the current hop
	int32 Next = V->NextSeg;
	for (int32 Hop = 0; Hop < 4 && Graph->Segments.IsValidIndex(SegId) && Base < MaxAhead; Hop++)
	{
		const FMXTrafficSeg& Seg = Graph->Segments[SegId];
		if (const TArray<AMXTrafficVehicle*>* On = Occupancy.Find(SegId))
			for (const AMXTrafficVehicle* W : *On)
			{
				if (W == V || W->S <= From) continue;
				const float Gap = Base + (W->S - From) - W->Spec.Length * 0.5f - V->Spec.Length * 0.5f;
				if (Gap < OutGap) { OutGap = Gap; OutSpeed = W->Speed; bFound = true; }
				break;   // sorted by S: the first past From is the nearest
			}
		if (bFound) break;
		Base += Seg.Length - From;
		From = 0.0f;
		SegId = Next;
		Next = Graph->Segments.IsValidIndex(SegId) ? (Graph->Segments[SegId].Next.Num() ? Graph->Segments[SegId].Next[0] : INDEX_NONE) : INDEX_NONE;
	}
	return bFound;
}

bool AMXTrafficManager::YieldBlocked(const AMXTrafficVehicle* V, int32 TurnSeg, float DistToEnd) const
{
	const FMXTrafficSeg& T = Graph->Segments[TurnSeg];
	if (T.YieldTo.Num() == 0) return false;
	// priority traffic about to reach the node
	for (int32 A : T.YieldTo)
	{
		const FMXTrafficSeg& Ap = Graph->Segments[A];
		if (const TArray<AMXTrafficVehicle*>* On = Occupancy.Find(A))
			for (const AMXTrafficVehicle* W : *On)
			{
				const float ToNode = Ap.Length - W->S;
				if (W->Speed > 40.0f && ToNode < FMath::Max(kBoxApproach, W->Speed * 2.5f)) return true;
				if (ToNode < 600.0f) return true;   // sitting at the box
			}
		if (bPlayerValid && PlayerSeg == A && PlayerLaneDist < Ap.HalfWidth + 150.0f)
		{
			const float ToNode = Ap.Length - PlayerS;
			if (ToNode < FMath::Max(kBoxApproach, PlayerVel.Size2D() * 2.5f)) return true;
		}
	}
	// the box itself: anyone on a turn through this node
	if (Graph->Nodes.IsValidIndex(T.Node))
		for (int32 Tid : Graph->Nodes[T.Node].Turns)
			if (const TArray<AMXTrafficVehicle*>* On = Occupancy.Find(Tid))
				for (const AMXTrafficVehicle* W : *On) if (W != V) return true;
	return false;
}

void AMXTrafficManager::DriveOne(AMXTrafficVehicle* V, float Dt, float LimitScale, bool bIgnoreYield)
{
	if (!Graph->Segments.IsValidIndex(V->Seg)) { Recycle(V); return; }
	const FMXTrafficSeg* Seg = &Graph->Segments[V->Seg];
	const float DistToEnd = Seg->Length - V->S;
	const float MaxSpeed = V->Spec.MaxKmh / 3.6f * 100.0f;

	// 0. 11-08 skitching: someone holds on behind
	float SkitchCap = 1e9f;
	if (V->GetSkitcher())
	{
		V->SkitchT += Dt;
		SkitchCap = V->SkitchT < 30.0f ? 70.0f / 3.6f * 100.0f : 0.0f;   // then he has had enough: brakes to a stop
	}
	// 1. the limit here and on the next segment (brake in time for a slower one)
	float Target = FMath::Min(Seg->SpeedLimit * (Seg->bGravel ? 0.85f : 1.0f) * V->SpeedFactor * LimitScale, MaxSpeed);
	if (Graph->Segments.IsValidIndex(V->NextSeg))
	{
		const FMXTrafficSeg& N = Graph->Segments[V->NextSeg];
		const float NextLimit = N.SpeedLimit * V->SpeedFactor * LimitScale;
		Target = FMath::Min(Target, FMath::Sqrt(NextLimit * NextLimit + 2.0f * kBrake * FMath::Max(DistToEnd, 0.0f)));
	}
	// 2. the bend ahead
	const float Ang = FMath::Abs(Graph->TurnAhead(V->Seg, V->S, 1500.0f));
	if (Ang > 0.02f)
	{
		const float R = 1500.0f / Ang;
		Target = FMath::Min(Target, FMath::Sqrt(kAccelCurveLat * R));
	}
	// 3. the car ahead
	float Gap, LeadSpeed;
	bool bBrakeHard = false;
	if (FindLeader(V, 6000.0f, Gap, LeadSpeed))
	{
		const float Want = kFollowMin + V->Speed * kFollowT * V->Patience;
		if (Gap < Want)
		{
			const float Follow = FMath::Max(0.0f, LeadSpeed + (Gap - Want) * 1.2f);
			Target = FMath::Min(Target, Gap < kFollowMin * 0.6f ? 0.0f : Follow);
		}
	}
	// 4. the bike in the corridor ahead (the player's own lane or crossing it)
	UMXWorldLifeSubsystem* O = Owner.Get();
	if (bPlayerValid && O && O->bTrafficBrakesForBike && FVector::DistSquared2D(PlayerLoc, V->GetActorLocation()) < FMath::Square(kBikeCorridor + 500.0f))
	{
		const FTransform X = V->GetActorTransform();
		const FVector L = X.InverseTransformPosition(PlayerLoc);
		const bool bDriving = O->GetPlayerMode() == EMXPlayerMode::Driving;
		const float HalfW = Seg->HalfWidth + (bDriving ? 220.0f : 120.0f);
		if (L.X > 0.0f && L.X < kBikeCorridor && FMath::Abs(L.Y) < HalfW && FMath::Abs(L.Z) < 400.0f)
		{
			const float BikeAlong = FVector::DotProduct(PlayerVel, X.GetUnitAxis(EAxis::X));
			const float G = L.X - V->Spec.Length * 0.5f - 120.0f;
			const float Want = kFollowMin + V->Speed * (kFollowT + 0.5f);
			if (G < Want)
			{
				Target = FMath::Min(Target, G < 300.0f ? 0.0f : FMath::Max(0.0f, BikeAlong + (G - Want) * 1.5f));
				bBrakeHard = BikeAlong < V->Speed * 0.5f;
			}
		}
	}
	// 4b. 11-10: people on foot in the lane ahead (same switch as the bike: drivers watch the road); slow for them, stop short of them
	if (O && O->bTrafficBrakesForBike)
	{
		const FTransform X = V->GetActorTransform();
		const float HalfW = V->Spec.Width * 0.5f + 90.0f;
		for (int32 I = 0; I < PeopleLoc.Num(); I++)
		{
			if (FVector::DistSquared2D(PeopleLoc[I], X.GetLocation()) > FMath::Square(kBikeCorridor)) continue;
			const FVector L = X.InverseTransformPosition(PeopleLoc[I]);
			if (L.X <= 0.0f || L.X > kBikeCorridor || FMath::Abs(L.Y) > HalfW || FMath::Abs(L.Z) > 400.0f) continue;
			const float Along = FMath::Max(0.0f, (float)FVector::DotProduct(PeopleVel[I], X.GetUnitAxis(EAxis::X)));
			const float G = L.X - V->Spec.Length * 0.5f - 150.0f;
			const float Want = kFollowMin + V->Speed * (kFollowT + 0.5f);
			if (G < Want)
			{
				Target = FMath::Min(Target, G < 250.0f ? 0.0f : FMath::Max(0.0f, Along + (G - Want) * 1.5f));
				bBrakeHard = true;
			}
		}
	}
	// 5. right of way at the next node
	bool bWaiting = false;
	if (!bIgnoreYield && !Seg->bTurn && Graph->Segments.IsValidIndex(V->NextSeg) && DistToEnd < kYieldLook)
	{
		if (V->WaitT < 14.0f && YieldBlocked(V, V->NextSeg, DistToEnd))
		{
			const float Stop = FMath::Sqrt(2.0f * kBrake * FMath::Max(DistToEnd - 120.0f, 0.0f));
			Target = FMath::Min(Target, Stop);
			if (DistToEnd < 160.0f) Target = 0.0f;
			bWaiting = true;
		}
	}
	V->WaitT = (bWaiting && V->Speed < 30.0f) ? V->WaitT + Dt : FMath::Max(0.0f, V->WaitT - Dt * 0.5f);
	if (bWaiting) NumWaiting++;

	// 6. accelerate / brake toward the target
	Target = FMath::Clamp(FMath::Min(Target, SkitchCap), 0.0f, MaxSpeed);
	const bool bBraking = Target < V->Speed - 30.0f;
	if (Target > V->Speed) V->Speed = FMath::Min(Target, V->Speed + V->Spec.Accel * Dt);
	else V->Speed = FMath::Max(Target, V->Speed - (bBrakeHard ? kBrakeHard : kBrake) * Dt);
	V->SetBraking(bBraking);

	// 7. advance, hop segments
	const float DeltaS = V->Speed * Dt;
	V->S += DeltaS;
	int32 Hops = 0;
	while (V->S >= Seg->Length && Hops++ < 3)
	{
		if (!Graph->Segments.IsValidIndex(V->NextSeg)) { Recycle(V); return; }
		V->S -= Seg->Length;
		V->Seg = V->NextSeg;
		Seg = &Graph->Segments[V->Seg];
		V->NextSeg = ChooseNext(V->Seg, V->Seed + Rand.RandRange(0, 1000));
		V->LastSpotChecked = INDEX_NONE;
	}
	// 8. the pose: on the lane, the wheels steered by the bend 6 m ahead
	const FVector P = Graph->PointAt(*Seg, V->S);
	const FVector D = Graph->DirAt(*Seg, V->S);
	const float Wheelbase = V->Spec.Wheels.Num() >= 3 ? FMath::Abs(V->Spec.Wheels[0].X - V->Spec.Wheels[2].X) : 280.0f;
	const float AngSteer = Graph->TurnAhead(V->Seg, V->S, 600.0f);
	const float Steer = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan(Wheelbase * AngSteer / 600.0f)), -35.0f, 35.0f);
	ApplyPose(V, P, D, Dt, DeltaS, Steer);
	// 9. maybe pull into a spot it is passing
	if (!Seg->bTurn && O && O->bParkedCars && V->Spec.ParkWeight > 0.0f && V->Speed < 1500.0f) TryPark(V);
}

// ---- parking -------------------------------------------------------------------------------------------------------------------------
void AMXTrafficManager::BuildPath(AMXTrafficVehicle* V, const FVector& A, const FVector& DA, const FVector& B, const FVector& DB) const
{
	V->Path.Reset(); V->PathCum.Reset();
	const float Dist = FVector::Dist2D(A, B);
	const float C = FMath::Max(Dist * 0.45f, 200.0f);
	const FVector C0 = A + DA.GetSafeNormal2D() * C, C1 = B - DB.GetSafeNormal2D() * C;
	const int32 N = FMath::Max(6, FMath::CeilToInt(Dist / 100.0f));
	for (int32 I = 0; I <= N; I++)
	{
		const float T = (float)I / N, U = 1.0f - T;
		FVector P = U * U * U * A + 3 * U * U * T * C0 + 3 * U * T * T * C1 + T * T * T * B;
		P.Z = FMath::Lerp(A.Z, B.Z, T);
		V->Path.Add(P);
		V->PathCum.Add(I == 0 ? 0.0f : V->PathCum.Last() + FVector::Dist2D(V->Path[I - 1], P));
	}
}

void AMXTrafficManager::TryPark(AMXTrafficVehicle* V)
{
	const FMXTrafficSeg& Seg = Graph->Segments[V->Seg];
	// spots hanging off this piece (few per piece; the scan is over the piece's spots only)
	for (int32 I = 0; I < Graph->Parking.Num(); I++)
	{
		FMXParkingSpot& Sp = Graph->Parking[I];
		if (Sp.Seg != V->Seg || !Seg.Cum.IsValidIndex(Sp.Idx)) continue;
		const float LaneS = Seg.Cum[Sp.Idx];
		if (V->S < LaneS - 400.0f || V->S > LaneS + 100.0f || V->LastSpotChecked == I) continue;
		V->LastSpotChecked = I;
		if (Sp.bBlocked || Sp.Occupant.IsValid()) continue;
		if (FVector::DistSquared2D(Sp.P, Graph->PointAt(Seg, LaneS)) > FMath::Square(1800.0f)) continue;
		const float Chance = (Sp.Kind == TEXT("paddock") ? 0.10f : 0.07f) * V->Spec.ParkWeight;
		if (Rand.FRand() > Chance) continue;
		// nobody right behind (they would run into the slowing car)
		bool bClear = true;
		if (const TArray<AMXTrafficVehicle*>* On = Occupancy.Find(V->Seg))
			for (const AMXTrafficVehicle* W : *On) if (W != V && W->S < V->S && V->S - W->S < 1500.0f) { bClear = false; break; }
		if (!bClear) continue;
		const FVector A = V->GetActorLocation();
		const FVector DA = V->GetActorForwardVector();
		const FVector Fwd = FRotator(0, Sp.Yaw, 0).Vector();
		BuildPath(V, A, DA, Sp.P, Fwd);
		V->PathS = 0.0f;
		V->Spot = I;
		V->S = LaneS;   // where it rejoins
		Sp.Occupant = V;
		V->State = EMXTrafficState::PullingIn;
		return;
	}
}

void AMXTrafficManager::TickParking(AMXTrafficVehicle* V, float Dt)
{
	FMXParkingSpot* Sp = Graph->Parking.IsValidIndex(V->Spot) ? &Graph->Parking[V->Spot] : nullptr;
	if (!Sp || V->Path.Num() < 2) { V->State = EMXTrafficState::Driving; V->Spot = INDEX_NONE; return; }
	auto PathPoint = [&](float S, FVector& OutP, FVector& OutD)
	{
		const float Total = V->PathCum.Last();
		S = FMath::Clamp(S, 0.0f, Total);
		int32 I = 1;
		while (I < V->PathCum.Num() - 1 && V->PathCum[I] < S) I++;
		const float L = V->PathCum[I] - V->PathCum[I - 1];
		const float T = L > 1e-3f ? (S - V->PathCum[I - 1]) / L : 0.0f;
		OutP = FMath::Lerp(V->Path[I - 1], V->Path[I], T);
		OutD = (V->Path[I] - V->Path[I - 1]).GetSafeNormal();
	};
	const float Total = V->PathCum.Last();
	FVector P, D;
	if (V->State == EMXTrafficState::PullingIn)
	{
		const float Left = Total - V->PathS;
		const float Target = FMath::Min(kParkSpeed, FMath::Sqrt(2.0f * 200.0f * FMath::Max(Left, 0.0f)) + 20.0f);
		V->Speed = V->Speed > Target ? FMath::Max(Target, V->Speed - kBrake * Dt) : FMath::Min(Target, V->Speed + 200.0f * Dt);
		V->PathS += V->Speed * Dt;
		PathPoint(V->PathS, P, D);
		ApplyPose(V, P, D, Dt, V->Speed * Dt, 0.0f);
		V->SetBraking(V->Speed < 60.0f);
		if (V->PathS >= Total - 1.0f)
		{
			V->State = EMXTrafficState::Parked;
			V->Speed = 0.0f;
			V->ParkedT = Rand.FRandRange(25.0f, 150.0f);
			ApplyPose(V, Sp->P, FRotator(0, Sp->Yaw, 0).Vector(), 0.0f, 0.0f, 0.0f);
			V->SetBraking(false);
		}
	}
	else if (V->State == EMXTrafficState::Parked)
	{
		V->ParkedT -= Dt;
		UMXWorldLifeSubsystem* O = Owner.Get();
		if (V->ParkedT > 0.0f || !O || !O->bTraffic) return;
		// leave only with the lane clear around the rejoin point, and never under the player's nose
		bool bClear = FVector::DistSquared2D(PlayerLoc, Sp->P) > FMath::Square(1200.0f);
		if (const TArray<AMXTrafficVehicle*>* On = Occupancy.Find(Sp->Seg))
			for (const AMXTrafficVehicle* W : *On) if (FMath::Abs(W->S - V->S) < 2500.0f) { bClear = false; break; }
		if (!bClear) { V->ParkedT = 3.0f; return; }
		V->State = EMXTrafficState::PullingOut;
		V->PathS = Total;
		V->Speed = 0.0f;
	}
	else if (V->State == EMXTrafficState::PullingOut)
	{
		V->Speed = FMath::Min(kReverseSpeed, V->Speed + 150.0f * Dt);
		V->PathS -= V->Speed * Dt;
		PathPoint(V->PathS, P, D);
		ApplyPose(V, P, D, Dt, -V->Speed * Dt, 0.0f);   // facing along the path, rolling backwards
		V->SetLights(true);
		if (V->PathS <= 0.0f)
		{
			Sp->Occupant = nullptr;
			const int32 SpotIdx = V->Spot;
			V->Spot = INDEX_NONE;
			V->SetLights(false);
			PlaceOnLane(V, Sp->Seg, V->S, 0.0f);
			V->LastSpotChecked = SpotIdx;
		}
	}
}

// ---- the bike against the cars -------------------------------------------------------------------------------------------------------
void AMXTrafficManager::CheckBikeHits()
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	if (!bPlayerValid || !O) return;
	BikeHitCooldown = FMath::Max(0.0f, BikeHitCooldown - GetWorld()->GetDeltaSeconds());
	if (BikeHitCooldown > 0.0f) return;
	for (AMXTrafficVehicle* V : Vehicles)
	{
		if (FVector::DistSquared(V->GetActorLocation(), PlayerLoc) > FMath::Square(1200.0f)) continue;
		const FVector L = V->GetActorTransform().InverseTransformPosition(PlayerLoc);
		if (FMath::Abs(L.X) > V->Spec.Length * 0.5f + 45.0f || FMath::Abs(L.Y) > V->Spec.Width * 0.5f + 45.0f || L.Z < -60.0f || L.Z > V->Spec.Height + 40.0f) continue;
		// on the roof (landed on it, or a walker standing there): the driver stops; no crash
		if (O->bCarsSolid && PlayerLoc.Z > V->GetRoofZ() - 60.0f)
		{
			if (V->State == EMXTrafficState::Driving) { V->Speed = FMath::Max(0.0f, V->Speed - 900.0f * GetWorld()->GetDeltaSeconds()); }
			continue;
		}
		// a walker (RIDER RIG's COMBAT component handles being hit by a car); only what the player rides or drives counts here
		if (APawn* PP = GetWorld()->GetFirstPlayerController() ? GetWorld()->GetFirstPlayerController()->GetPawn() : nullptr)
			if (PP->IsA<ACharacter>()) continue;
		const FVector CarVel = V->GetActorForwardVector() * V->Speed;
		if ((PlayerVel - CarVel).Size2D() < 250.0f) continue;   // a nudge at walking pace
		// who ran into whom: the bike crashes only when IT rides into the car (over 15 km/h, heading at it); a car that reaches a slow or
		// standing bike (a teleport onto the lane, the bike stopped in traffic) stops instead of knocking the rider off
		const FVector ToCar = (V->GetActorLocation() - PlayerLoc).GetSafeNormal2D();
		const bool bBikeRanIn = PlayerVel.Size2D() > 420.0f && FVector::DotProduct(PlayerVel, ToCar) > 0.0f;
		if (!bBikeRanIn)
		{
			if (V->State == EMXTrafficState::Driving) { V->Speed = 0.0f; V->WaitT = 0.0f; }
			continue;
		}
		// 11-10: the bike's side (stop, deflect, crash) is PHYSICS's (OnBikeContact); here the driver only brakes
		if (V->State == EMXTrafficState::Driving) { V->Speed = 0.0f; V->WaitT = 0.0f; }
		BikeHitCooldown = 1.0f;
		break;
	}
}

// ---- tick ----------------------------------------------------------------------------------------------------------------------------
void AMXTrafficManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Graph || !Graph->IsLoaded()) return;
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(WorldLife);
	const double T0 = FPlatformTime::Seconds();
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	TimeS += Dt;
	UpdatePlayer(Dt);
	if (UMXWorldLifeSubsystem* OS = Owner.Get())
		if (OS->bCarsSolid != bSolidApplied)
		{
			bSolidApplied = OS->bCarsSolid;
			for (AMXTrafficVehicle* V : Vehicles) if (V) V->SetSolid(bSolidApplied);
			for (AMXTrafficVehicle* V : Pool) if (V) V->SetSolid(bSolidApplied);
		}
	// occupancy for this frame
	Occupancy.Reset();
	for (AMXTrafficVehicle* V : Vehicles)
	{
		if (!V) continue;
		const bool bOnLane = V->State == EMXTrafficState::Driving || (V->State == EMXTrafficState::PullingIn && V->PathCum.Num() && V->PathS < V->PathCum.Last() * 0.4f)
			|| (V->State == EMXTrafficState::Pursuit && V->Seg != INDEX_NONE && FVector::DistSquared2D(V->GetActorLocation(), Graph->PointAt(Graph->Segments[V->Seg], V->S)) < 250000.0f);
		if (bOnLane && V->Seg != INDEX_NONE) Occupancy.FindOrAdd(V->Seg).Add(V);
	}
	for (TPair<int32, TArray<AMXTrafficVehicle*>>& E : Occupancy)
		E.Value.Sort([](const AMXTrafficVehicle& A, const AMXTrafficVehicle& B) { return A.S < B.S; });

	SpawnT -= Dt;
	if (SpawnT <= 0.0f) { SpawnT = kSpawnEvery; SpawnDespawn(Dt); }

	UMXWorldLifeSubsystem* O = Owner.Get();
	const float LimitScale = O ? O->TrafficSpeedScale : 1.0f;
	NumWaiting = 0;
	TArray<AMXTrafficVehicle*> Snapshot = Vehicles;   // DriveOne may recycle
	for (AMXTrafficVehicle* V : Snapshot)
	{
		if (!V || V->Seg == INDEX_NONE) continue;
		// the budget's tiers: every frame within 150 m, 10 Hz to 300 m, 2 Hz beyond (police are driven by AMXPoliceManager)
		const float D2 = FVector::DistSquared2D(V->GetActorLocation(), ViewLoc);
		V->SetFar(D2 > FMath::Square(AMXTrafficVehicle::FarCm));
		const float Every = D2 < FMath::Square(15000.0f) ? 0.0f : (D2 < FMath::Square(30000.0f) ? 0.1f : 0.5f);
		V->UpdateAccum += Dt;
		if (V->UpdateAccum < Every) continue;
		const float StepDt = FMath::Min(V->UpdateAccum, 0.5f);
		V->UpdateAccum = 0.0f;
		switch (V->State)
		{
		case EMXTrafficState::Driving: DriveOne(V, StepDt, LimitScale, false); break;
		case EMXTrafficState::PullingIn: case EMXTrafficState::Parked: case EMXTrafficState::PullingOut: TickParking(V, StepDt); break;
		default: break;   // Pursuit / Stopped: AMXPoliceManager
		}
	}
	BindBikeContacts();
	CheckBikeHits();
	if (O && O->bDebugDraw)
	{
		for (int32 SegId : NearSegs)
		{
			const FMXTrafficSeg& Seg = Graph->Segments[SegId];
			if (FVector::DistSquared2D(Seg.Bounds.GetCenter(), ViewLoc) > FMath::Square(25000.0f)) continue;
			for (int32 I = 1; I < Seg.Pts.Num(); I++) DrawDebugLine(GetWorld(), Seg.Pts[I - 1] + FVector(0, 0, 30), Seg.Pts[I] + FVector(0, 0, 30), FColor::Cyan, false, -1.0f, 0, 2.0f);
		}
	}
	TickMs = (float)((FPlatformTime::Seconds() - T0) * 1000.0);
}

// ---- 11-10 PHYSICS contact handoff ----------------------------------------------------------------------------------------------------
void AMXTrafficManager::BindBikeContacts()
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	APawn* P = PC ? PC->GetPawn() : nullptr;
	UMXBikeV2Component* B = P ? P->FindComponentByClass<UMXBikeV2Component>() : nullptr;
	if (B == BoundBike.Get()) return;
	if (UMXBikeV2Component* Old = BoundBike.Get()) Old->OnBikeContact.RemoveDynamic(this, &AMXTrafficManager::OnBikeContact);
	BoundBike = B;
	if (B) B->OnBikeContact.AddUniqueDynamic(this, &AMXTrafficManager::OnBikeContact);
}

// the impulse is the share the BODY takes (PHYSICS: the bike's own share by m_other / (m_other + m_bike)); apply it as given, once per body
// per 0.4 s (the event fires every frame they touch)
void AMXTrafficManager::OnBikeContact(const FMXBikeContact& C)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	UPrimitiveComponent* Comp = C.Component;
	AActor* A = Comp ? Comp->GetOwner() : nullptr;
	if (!O || !A) return;
	const float Now = GetWorld()->GetTimeSeconds();
	if (const float* Last = ContactCd.Find(A)) if (Now - *Last < 0.4f) return;
	ContactCd.Add(A, Now);
	if (ContactCd.Num() > 64) ContactCd.Empty();
	BikeContacts++;
	APawn* BikePawn = BoundBike.IsValid() ? Cast<APawn>(BoundBike->GetOwner()) : nullptr;
	if (AMXNpcCharacter* N = Cast<AMXNpcCharacter>(A))
	{
		// a person: shoved by the bike's impulse; fast = run over (ragdoll), slow = a bump they stagger from; HandleHit -> angry + a crime
		if (N->Combat && C.RelSpeedCmS > 120.0f)
		{
			FMXHit H;
			H.Instigator = BikePawn;
			H.ImpulseCmS = C.ImpulseKgCmS / 75.0f;
			H.Damage = FMath::Clamp(C.RelSpeedCmS * 0.02f, 4.0f, 80.0f);
			H.Kind = C.RelSpeedCmS > 300.0f ? EMXHitKind::Vehicle : EMXHitKind::Other;
			H.bKnockdown = C.RelSpeedCmS > 300.0f;
			N->Combat->TakeHit(H);
			PedestrianHits++;
		}
		LastContact = FString::Printf(TEXT("person %s %.0f km/h"), *N->GetName(), C.RelSpeedCmS * 0.036f);
		return;
	}
	if (AMXTrafficVehicle* V = Cast<AMXTrafficVehicle>(A))
	{
		// a car (kinematic on its lane): the impulse over its mass changes its lane speed; a real knock stops the driver; ramming is a crime
		const FVector Dv = C.ImpulseKgCmS / FMath::Max(V->Spec.MassKg, 100.0f);
		V->Speed = FMath::Max(0.0f, V->Speed + (float)FVector::DotProduct(Dv, V->GetActorForwardVector()));
		if (C.RelSpeedCmS > 400.0f && V->State == EMXTrafficState::Driving) { V->Speed = 0.0f; V->WaitT = 0.0f; }
		if (C.RelSpeedCmS > 420.0f) { BikeHits++; O->ReportCrime(V->GetActorLocation(), 0.4f, TEXT("ram")); }
		LastContact = FString::Printf(TEXT("car %s %.0f km/h dv %.0f cm/s%s"), *V->Spec.Name, C.RelSpeedCmS * 0.036f, Dv.Size(), C.bCrashed ? TEXT(" CRASH") : TEXT(""));
	}
}

// 11-08 DRIVE: their parked trucks / vans (Content/Drive/drive.json "spots", per map) keep 7 m around them free of our parked cars
void AMXTrafficManager::BlockDriveSpots()
{
	if (!Graph) return;
	FString Text;
	FString DriveFn = FPaths::ProjectDir() / TEXT("Data/Drive/drive.json");   // DRIVE moved it to Data/ (11-11); the old Content copy a fallback
	if (!FPaths::FileExists(DriveFn)) DriveFn = FPaths::ProjectContentDir() / TEXT("Drive") / TEXT("drive.json");
	if (!FFileHelper::LoadFileToString(Text, *DriveFn)) return;
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) return;
	const TSharedPtr<FJsonObject>* Spots = nullptr;
	if (!Root->TryGetObjectField(TEXT("spots"), Spots)) return;
	FString MapName = GetWorld()->GetMapName();
	MapName.RemoveFromStart(GetWorld()->StreamingLevelsPrefix);
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (!(*Spots)->TryGetArrayField(MapName, List)) return;
	int32 Blocked = 0;
	for (const TSharedPtr<FJsonValue>& V : *List)
	{
		const TArray<TSharedPtr<FJsonValue>>& A = V->AsObject()->GetArrayField(TEXT("p"));
		if (A.Num() < 2) continue;
		const FVector P(A[0]->AsNumber(), A[1]->AsNumber(), 0.0);
		for (FMXParkingSpot& Sp : Graph->Parking)
			if (!Sp.bBlocked && FVector::DistSquared2D(Sp.P, P) < FMath::Square(700.0f)) { Sp.bBlocked = true; Blocked++; }
	}
	UE_LOG(LogTemp, Log, TEXT("MXLife traffic: %d parking spots kept clear for DRIVE's vehicles"), Blocked);
}

FString AMXTrafficManager::StatsLine() const
{
	return FString::Printf(TEXT("traffic %d driving (target %d, lanes %.1f km) %d parked %d waiting %d pooled %.2f ms | bike %s %.0f km/h hits %d"),
		NumDriving, TargetDriving, LaneKmNear, NumParked, NumWaiting, NumPooled, TickMs, bPlayerOnRoad ? *PlayerRoad : TEXT("off-road"), PlayerSpeedKph, BikeHits);
}

void AMXTrafficManager::DrawDebug(UCanvas* Canvas, float S) const
{
	if (!Canvas || !GEngine) return;
	UFont* F = GEngine->GetSmallFont();
	FCanvasTextItem T(FVector2D(36.0f * S, 120.0f * S), FText::FromString(StatsLine()), F, FLinearColor(1, 1, 0.6f));
	T.Scale = FVector2D(S, S) * 1.2f;
	T.EnableShadow(FLinearColor::Black);
	Canvas->DrawItem(T);
}
