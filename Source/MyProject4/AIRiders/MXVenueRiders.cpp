// MXVenueRiders.cpp - VEHICLES 2026-11-11: see MXVenueRiders.h
#include "MXVenueRiders.h"
#include "MXRaceEvents.h"
#include "MXAIRidersSubsystem.h"
#include "MXLeaderboard.h"
#include "../v2/MXRaceFlags.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXBikeV2Component.h"
#include "../v2/MXTrackLayout.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "UObject/UObjectIterator.h"

namespace MXVR
{
constexpr double AInCm = 15000.0, AOutCm = 17000.0;   // tier A: take at 150 m from the lap, leave at 170 m
constexpr double BCm = 40000.0;                        // tier B: within 400 m and on screen
constexpr double BKeepS = 2.0;                         // ... kept this long after it leaves the view
constexpr int32 NumPuppets = 16, NumFull = 6;
constexpr double ShadowCm = 8000.0, LowLodCm = 15000.0, Every2Cm = 5000.0, Every4Cm = 15000.0;
static int32 Idx(double M, const mxai::Path& P) { return FMath::Clamp(int32(M / P.Step), 0, P.Num() - 1); }
static double Lane(int32 I) { return double((I % 3) - 1) * 0.8; }
}

static FAutoConsoleCommandWithWorld GMXVenueStatusCmd(TEXT("MXVenue.Status"), TEXT("VEHICLES track races: the tiers, the riders, ms"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		if (UMXVenueRidersSubsystem* S = W ? W->GetSubsystem<UMXVenueRidersSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("MXVenue %s"), *S->GetStatus());
	}));

bool UMXVenueRidersSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UMXVenueRidersSubsystem::GetStatId() const { RETURN_QUICK_DECLARE_CYCLE_STAT(UMXVenueRidersSubsystem, STATGROUP_Tickables); }

void UMXVenueRidersSubsystem::Deinitialize()
{
	for (const TWeakObjectPtr<AMXAIRider>& R : PoolP) if (R.IsValid()) R->Destroy();
	for (const TWeakObjectPtr<AMXAIRider>& R : PoolF) if (R.IsValid()) R->Destroy();
	PoolP.Reset(); PoolF.Reset(); Slots.Reset();
	Super::Deinitialize();
}

static UMXVehicleComponent* MXVR_PlayerVehicle(const UWorld* W)
{
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	const APawn* P = PC ? PC->GetPawn() : nullptr;
	if (UMXVehicleComponent* VC = P ? P->FindComponentByClass<UMXVehicleComponent>() : nullptr) return VC;
	for (TObjectIterator<UMXVehicleComponent> It; It; ++It) if (It->GetWorld() == W && !It->IsTemplate()) return *It;
	return nullptr;
}

static const mxb::GroundFn* MXVR_Ground(const UMXVehicleComponent* VC)
{
	const UMXBikeV2Component* B = VC && VC->GetOwner() ? VC->GetOwner()->FindComponentByClass<UMXBikeV2Component>() : nullptr;
	const mxb::GroundFn* G = B ? &B->GetGroundFn() : nullptr;
	return G && *G ? G : nullptr;
}

// ---- the pools: one actor a frame at load, all hidden; never spawned or destroyed per race
void UMXVenueRidersSubsystem::BuildPools(UMXVehicleComponent* VC)
{
	if (SpawnBudget <= 0 || (PoolP.Num() >= MXVR::NumPuppets && PoolF.Num() >= MXVR::NumFull)) return;
	UWorld* W = GetWorld();
	UMXAIRidersSubsystem* AI = W ? W->GetSubsystem<UMXAIRidersSubsystem>() : nullptr;
	if (!AI || !AI->PrepareLook(VC)) return;
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	SP.ObjectFlags |= RF_Transient;
	AMXAIRider* R = W->SpawnActor<AMXAIRider>(AMXAIRider::StaticClass(), FTransform(FVector(0.0, 0.0, -100000.0)), SP);
	if (!R) return;
	SpawnBudget--;
	if (PoolP.Num() < MXVR::NumPuppets)
	{
		AI->ApplyLook(R, PoolP.Num());
		R->MakePuppet(UMXAIRidersSubsystem::LookBikeId(PoolP.Num()));
		R->SetActorHiddenInGame(true);
		PoolP.Add(R);
		FSlot S; S.bShadow = false; Slots.Add(S);   // MakePuppet turned the shadows off
	}
	else
	{
		AI->ApplyLook(R, PoolF.Num());
		R->SetActorHiddenInGame(true);
		PoolF.Add(R);
	}
}

int32 UMXVenueRidersSubsystem::NumFull(const mxvr::Track& T) const
{
	const UMXVehicleComponent* VC = MXVR_PlayerVehicle(GetWorld());
	const int32 Cap = VC ? FMath::Clamp(VC->VenueFullRiders, 0, MXVR::NumFull) : 4;
	return FMath::Min3(T.Racers, Cap, PoolF.Num());
}

void UMXVenueRidersSubsystem::HidePuppet(int32 I)
{
	if (!Slots.IsValidIndex(I) || !Slots[I].bShown) return;
	if (AMXAIRider* A = PoolP[I].Get()) A->SetActorHiddenInGame(true);
	Slots[I].bShown = false;
}

// back to nothing at a track: the puppets hidden, the full riders parked (their cores stay; a new StartRacer replaces them)
void UMXVenueRidersSubsystem::Release(UMXRaceEventsSubsystem* RE)
{
	if (RE && bClaimed && (Mode == 1 || Mode == 2)) RE->ForgetRealResult(RE->TrackLayout(Track), K);   // left mid-race: the numbers decide it
	for (int32 I = 0; I < PoolP.Num(); I++) HidePuppet(I);
	for (const TWeakObjectPtr<AMXAIRider>& R : PoolF) if (R.IsValid()) R->SetActorHiddenInGame(true);
	Track = INDEX_NONE; Tier = 0; Layout.Reset(); Line.Reset(); RaceLine.Reset();
	K = -1; Mode = -1; St.Reset(); FinishOrder.Reset(); bClaimed = false; DownSince.Reset();
}

// once a second: the one track that gets riders, and which tier
void UMXVenueRidersSubsystem::Pick(UMXVehicleComponent* VC, UMXRaceEventsSubsystem* RE)
{
	UWorld* W = GetWorld();
	const FVector P = VC->GetOwner()->GetActorLocation();
	FVector Cam = P; FVector Fwd = FVector::ForwardVector; float Fov = 90.0f;
	if (const APlayerController* PC = W->GetFirstPlayerController())
		if (PC->PlayerCameraManager) { Cam = PC->PlayerCameraManager->GetCameraLocation(); Fwd = PC->PlayerCameraManager->GetCameraRotation().Vector(); Fov = PC->PlayerCameraManager->GetFOVAngle(); }
	AMXTrackLayout* Best = nullptr; int32 BestT = INDEX_NONE; double BestD = 1e18;
	for (TActorIterator<AMXTrackLayout> It(W); It; ++It)
	{
		AMXTrackLayout* L = *It;
		if (!L->Lap || L->Lap->GetNumberOfSplinePoints() < 4) continue;
		const int32 T = RE->FindTrack(L->LayoutName.ToString());
		if (T == INDEX_NONE) continue;
		const double D = FVector::Dist(L->Lap->FindLocationClosestToWorldLocation(P, ESplineCoordinateSpace::World), P);
		if (D < BestD) { BestD = D; Best = L; BestT = T; }
	}
	int32 WantTier = 0;
	const bool bSame = Best && BestT == Track && Layout.Get() == Best;
	if (Best && !RE->IsPlayerRacing())
	{
		if (MXVR_Ground(VC) && PoolF.Num() > 0 && (BestD < MXVR::AInCm || (bSame && Tier == 2 && BestD < MXVR::AOutCm))) WantTier = 2;
		else if (BestD < MXVR::BCm)
		{
			// on screen: any of 16 points round the lap within 400 m and inside the view cone (+15 deg)
			const float Len = Best->Lap->GetSplineLength();
			const double CosHalf = FMath::Cos(FMath::DegreesToRadians(FMath::Min(double(Fov) * 0.5 + 15.0, 89.0)));
			bool bIn = false;
			for (int32 I = 0; I < 16 && !bIn; I++)
			{
				const FVector Q = Best->Lap->GetLocationAtDistanceAlongSpline(Len * float(I) / 16.0f, ESplineCoordinateSpace::World);
				const FVector Dv = Q - Cam;
				const double Dl = Dv.Size();
				bIn = Dl < MXVR::BCm && (Dl < 1.0 || FVector::DotProduct(Dv / Dl, Fwd) > CosHalf);
			}
			if (bIn) LastInView = W->GetTimeSeconds();
			if (W->GetTimeSeconds() - LastInView < MXVR::BKeepS) WantTier = 1;
		}
	}
	if (!bSame || WantTier != Tier)
	{
		Release(RE);
		if (WantTier > 0)
		{
			Track = BestT; Layout = Best; Tier = WantTier;
			if (Tier == 2)
			{
				std::vector<mxb::V3> Pts;
				const float Len = Best->Lap->GetSplineLength();
				for (float D = 0.0f; D < Len; D += 200.0f)
				{
					const FVector Q = Best->Lap->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
					Pts.push_back(mxb::V3(Q.X / 100.0, Q.Y / 100.0, Q.Z / 100.0));
				}
				TSharedPtr<mxai::Path> Pa = MakeShared<mxai::Path>();
				Pa->Build(Pts, true);
				Pa->PlanJumps();
				Pa->PlanSpeeds(3.0, 15.0, 6.0, 4.0);
				Line = Pa;
			}
			UE_LOG(LogTemp, Warning, TEXT("MXVenue %s riders at %s (%.0f m away)"), Tier == 2 ? TEXT("A (full)") : TEXT("B (puppets)"), *Best->LayoutName.ToString(), BestD / 100.0);
		}
	}
}

// ---- B: a puppet where the numbers have it
static FVector MXVR_GateSlot(const AMXTrackLayout* L, int32 I, int32 N)
{
	const FVector S0 = L->StartLane && L->StartLane->GetNumberOfSplinePoints() >= 2 ? L->StartLane->GetLocationAtSplinePoint(0, ESplineCoordinateSpace::World)
	                                                                                    : L->Lap->GetLocationAtSplinePoint(0, ESplineCoordinateSpace::World);
	const int32 Mi = L->GateSlotsCm.Num() / 2;
	const int32 Kk = Mi + ((I % 2) ? (I + 1) / 2 : -(I / 2));
	if (L->GateSlotsCm.IsValidIndex(Kk) && FVector::Dist2D(L->GateSlotsCm[Kk], S0) < 8000.0) return L->GateSlotsCm[Kk];
	const FVector R = FRotator(0.0, L->GridYawDeg, 0.0).RotateVector(FVector(0.0, 1.0, 0.0));
	return S0 + R * (150.0 * double(I - N / 2));
}

void UMXVenueRidersSubsystem::PlacePuppet(int32 I, const mxvr::RiderState& M, const AMXTrackLayout* L, const mxvr::Track& T, const FVector& Cam)
{
	AMXAIRider* A = PoolP.IsValidIndex(I) ? PoolP[I].Get() : nullptr;
	if (!A || !L) return;
	if (!M.bOnTrack) { HidePuppet(I); return; }
	FSlot& S = Slots[I];
	const double Dc = FVector::Dist(A->GetActorLocation(), Cam);
	// moved every frame within 50 m, every 2nd to 150 m, every 4th beyond (a newly shown one now)
	const uint64 Every = Dc < MXVR::Every2Cm ? 1 : (Dc < MXVR::Every4Cm ? 2 : 4);
	if (S.bShown && ((Frame + uint64(I)) % Every) != 0) return;
	if (!S.bShown && ShowBudget <= 0) return;   // at most 2 shown a frame
	const bool bSMCourse = T.Course == mxvr::ECourse::SM;
	if (!S.bShown && S.bSM != bSMCourse)   // the course type changed: re-dressed before it is shown (supermoto <-> MX)
		if (UMXAIRidersSubsystem* AI = GetWorld()->GetSubsystem<UMXAIRidersSubsystem>())
		{
			AI->ApplyLook(A, I, bSMCourse); A->MakePuppet(UMXAIRidersSubsystem::LookBikeId(I, bSMCourse));
			S.bSM = bSMCourse; S.bShadow = false; S.bLowLod = false;
		}
	FVector Pos; FRotator Rot;
	if (M.bAtGate) { Pos = MXVR_GateSlot(L, I, T.Racers); Rot = FRotator(0.0, L->GridYawDeg, 0.0); }
	else
	{
		const bool bLane = M.bOnStartLane && L->StartLane && L->StartLane->GetNumberOfSplinePoints() >= 2;
		const USplineComponent* Sp = bLane ? L->StartLane : L->Lap;
		const float D = float(bLane ? M.S / FMath::Max(1.0, T.StartM) * Sp->GetSplineLength() : M.S / FMath::Max(1.0, T.LapM) * Sp->GetSplineLength());
		Pos = Sp->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World)
		    + Sp->GetRightVectorAtDistanceAlongSpline(D, ESplineCoordinateSpace::World) * (MXVR::Lane(I) * 100.0);
		Rot = Sp->GetTangentAtDistanceAlongSpline(D, ESplineCoordinateSpace::World).GetSafeNormal().Rotation();
	}
	A->SetActorLocationAndRotation(Pos + FVector(0.0, 0.0, A->PuppetLiftCm), Rot, false, nullptr, ETeleportType::TeleportPhysics);
	if (!S.bShown) { A->SetActorHiddenInGame(false); S.bShown = true; ShowBudget--; }
	// shadows within 80 m only; the lowest LOD past 150 m
	const bool bShadow = Dc < MXVR::ShadowCm, bLow = Dc > MXVR::LowLodCm;
	if (bShadow != S.bShadow || bLow != S.bLowLod)
	{
		TInlineComponentArray<UPrimitiveComponent*> Ps;
		A->GetComponents(Ps);
		for (UPrimitiveComponent* C : Ps)
		{
			if (bShadow != S.bShadow) C->SetCastShadow(bShadow);
			if (bLow != S.bLowLod)
			{
				if (UStaticMeshComponent* SM = Cast<UStaticMeshComponent>(C)) SM->SetForcedLodModel(bLow && SM->GetStaticMesh() ? SM->GetStaticMesh()->GetNumLODs() : 0);
				else if (USkinnedMeshComponent* SK = Cast<USkinnedMeshComponent>(C)) SK->SetForcedLOD(bLow ? SK->GetNumLODs() : 0);
			}
		}
		S.bShadow = bShadow; S.bLowLod = bLow;
	}
}

void UMXVenueRidersSubsystem::TickB(UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now, int32 From)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(MXRaceB);
	const AMXTrackLayout* L = Layout.Get();
	FVector Cam = L ? L->GetActorLocation() : FVector::ZeroVector;
	if (const APlayerController* PC = GetWorld()->GetFirstPlayerController()) if (PC->PlayerCameraManager) Cam = PC->PlayerCameraManager->GetCameraLocation();
	const int32 N = FMath::Min(T.Racers, PoolP.Num());
	for (int32 I = 0; I < PoolP.Num(); I++)
	{
		if (I < From || I >= N) { HidePuppet(I); continue; }
		PlacePuppet(I, mxvr::RiderIn(T, X, I, Now), L, T, Cam);
	}
}

// ---- A: full riders by the schedule (the first NumFull of the field; the rest are B riders)
void UMXVenueRidersSubsystem::BuildRaceLine(int32 Laps)
{
	const AMXTrackLayout* L = Layout.Get();
	if (!L) return;
	std::vector<mxb::V3> Pts;
	double StartLen = 0.0;
	if (L->StartLane && L->StartLane->GetNumberOfSplinePoints() >= 2)
	{
		const float SL = L->StartLane->GetSplineLength();
		for (float D = 0.0f; D < SL; D += 200.0f)
		{
			const FVector Q = L->StartLane->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
			Pts.push_back(mxb::V3(Q.X / 100.0, Q.Y / 100.0, Q.Z / 100.0));
		}
		StartLen = SL / 100.0;
	}
	const float Len = L->Lap->GetSplineLength();
	// the lap from where the start lane joins it, Laps + 2 times (they ride on past the flag)
	const FVector Join = Pts.empty() ? L->Lap->GetLocationAtSplinePoint(0, ESplineCoordinateSpace::World) : FVector(Pts.back().x, Pts.back().y, Pts.back().z) * 100.0;
	const float D0 = L->Lap->GetDistanceAlongSplineAtSplineInputKey(L->Lap->FindInputKeyClosestToWorldLocation(Join));
	for (int32 Kk = 0; Kk < Laps + 2; Kk++)
		for (float D = 0.0f; D < Len; D += 200.0f)
		{
			const FVector Q = L->Lap->GetLocationAtDistanceAlongSpline(FMath::Fmod(D0 + D, Len), ESplineCoordinateSpace::World);
			Pts.push_back(mxb::V3(Q.X / 100.0, Q.Y / 100.0, Q.Z / 100.0));
		}
	TSharedPtr<mxai::Path> P = MakeShared<mxai::Path>();
	P->Build(Pts, false);
	P->PlanJumps();
	P->PlanSpeeds(3.0, 15.0, 6.0, 4.0);
	RaceLine = P;
	RaceStartN = FMath::Max(1, int32(StartLen / P->Step));
	LapN = FMath::Max(1, int32(double(Len) / 100.0 / P->Step));
	FinishIdx = FMath::Min(P->Num() - 1, RaceStartN + Laps * LapN);
}

void UMXVenueRidersSubsystem::StageA(const mxb::GroundFn& G, int32 FieldN)
{
	const AMXTrackLayout* L = Layout.Get();
	if (!L || !RaceLine.IsValid()) return;
	for (int32 I = 0; I < St.Num(); I++)
		if (AMXAIRider* A = PoolF[I].Get())
		{
			A->StageRacer(RaceLine, MXVR_GateSlot(L, I, FieldN), L->GridYawDeg, G);
			A->SetActorHiddenInGame(false);
			St[I] = 2;
		}
}

// the race's real result: the full riders by the line, the B riders by the numbers, all in metres from the gate
void UMXVenueRidersSubsystem::FinishA(UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now)
{
	TArray<TPair<double, int32>> Ord;
	for (int32 I = 0; I < T.Racers; I++)
	{
		double M;
		const int32 F = FinishOrder.IndexOfByKey(I);
		if (F != INDEX_NONE) M = 1e9 - F;
		else if (I < St.Num() && PoolF.IsValidIndex(I) && PoolF[I].IsValid() && RaceLine.IsValid()) M = PoolF[I]->GetLineIdx() * RaceLine->Step;
		else
		{
			const mxvr::Race& R = mxvr::RaceOf(T, K);
			const mxvr::RiderState S = mxvr::RaceRiderAt(T, R, I, FMath::Max(0.0, Now - T.StartOf(K)));
			M = S.bFinished ? 1e8 - R.R[size_t(I)].FinishS : S.Progress;
		}
		Ord.Emplace(M, I);
	}
	Ord.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key > B.Key; });
	TArray<FString> Names; TArray<bool> AI;
	for (const TPair<double, int32>& O : Ord) { Names.Add(UTF8_TO_TCHAR(T.Name(O.Value))); AI.Add(true); }
	const FString Lay = RE->TrackLayout(Track);
	RE->ReportRace(Lay, K, Names);   // a moto / main of the event: its overall goes to the leaderboard
	UE_LOG(LogTemp, Warning, TEXT("MXVenue race %s (%lld, ridden for real): %s"), *Lay, K, *FString::Join(Names, TEXT(", ")));
	Mode = 3; bClaimed = false;
	for (int32 I = 0; I < St.Num(); I++) { if (AMXAIRider* A = PoolF[I].Get()) A->SetActorHiddenInGame(true); St[I] = 0; }   // off the track; practice brings them back
}

void UMXVenueRidersSubsystem::WriteFlagsA(UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now)
{
	const UWorld* W = GetWorld();
	const AMXTrackLayout* L = Layout.Get();
	if (!W || !L || W->GetTimeSeconds() < NextFlags) return;
	NextFlags = W->GetTimeSeconds() + 0.25;
	FMXTrackFlags F;
	F.Track = RE->TrackLayout(Track); F.LapM = T.LapM; F.Laps = X.S.Laps; F.bRealRiders = true; F.Updated = W->GetTimeSeconds();
	int32 Down = 0, Out = 0, LeadLap = 0;
	double BestProg = -1.0;
	const float Len = FMath::Max(1.0f, L->Lap->GetSplineLength());
	for (int32 I = 0; I < T.Racers; I++)
	{
		bool bDown = false; FVector At = FVector::ZeroVector; bool bAt = false; double TrackM = 0.0, Prog = -1.0;
		if (I < St.Num())
		{
			AMXAIRider* A = PoolF[I].Get();
			if (St[I] == 0 || !A) continue;
			Out++;
			bDown = A->IsDown();
			At = A->GetActorLocation(); bAt = true;
			TrackM = L->Lap->GetDistanceAlongSplineAtSplineInputKey(L->Lap->FindInputKeyClosestToWorldLocation(At)) / Len * T.LapM;
			if (RaceLine.IsValid() && Mode == 2)
			{
				LeadLap = FMath::Max(LeadLap, FMath::Clamp((A->GetLineIdx() - RaceStartN) / LapN + 1, 1, FMath::Max(1, X.S.Laps)));
				if (St[I] == 2) Prog = A->GetLineIdx() * RaceLine->Step;   // not yet in
				if (A->GetLineIdx() < RaceStartN) TrackM = 0.0;            // still on the start lane
			}
		}
		else
		{
			const mxvr::RiderState M = mxvr::RiderIn(T, X, I, Now);
			if (!M.bOnTrack) continue;
			Out++;
			bDown = M.bDown; TrackM = M.bOnStartLane ? 0.0 : M.S;
			if (X.S.Phase == mxvr::EPhase::Race) { LeadLap = FMath::Max(LeadLap, M.Lap + 1); if (!M.bFinished) Prog = M.Progress; }
			if (L->Lap && !M.bOnStartLane) { bAt = true; At = L->Lap->GetLocationAtDistanceAlongSpline(float(M.S / FMath::Max(1.0, T.LapM) * Len), ESplineCoordinateSpace::World); }
		}
		if (Prog > BestProg)   // the leader on the track (the first not yet in)
		{
			BestProg = Prog;
			F.LeaderTrackM = TrackM; F.bLeaderHasLocation = bAt && TrackM > 0.0; F.LeaderLocation = At;
		}
		if (bDown)
		{
			Down++;
			const double* Since = DownSince.Find(I);
			FMXFlagIncident In;
			In.Flag = EMXRaceFlag::Yellow; In.TrackM = TrackM; In.Rider = UTF8_TO_TCHAR(T.Name(I)); In.bHasLocation = bAt; In.Location = At;
			In.Since = Since ? *Since : W->GetTimeSeconds();
			if (!Since) DownSince.Add(I, In.Since);
			F.Incidents.Add(In);
		}
		else DownSince.Remove(I);
	}
	F.Lap = LeadLap;
	if ((X.S.Phase == mxvr::EPhase::Race && X.S.Kind == mxvr::EKind::Race) || Mode == 2)
	{
		F.Session = FinishOrder.Num() > 0 ? EMXRaceFlag::Checkered : (X.S.Laps > 0 && LeadLap >= X.S.Laps ? EMXRaceFlag::White : EMXRaceFlag::Green);
		if (Out > 1 && Down * 2 >= Out) F.Session = EMXRaceFlag::Red;
	}
	else if (X.S.Phase == mxvr::EPhase::Results && X.S.Kind == mxvr::EKind::Race) F.Session = EMXRaceFlag::Checkered;
	MXRaceFlags::Set(F);
}

void UMXVenueRidersSubsystem::TickA(float Dt, UMXVehicleComponent* VC, UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(MXRaceA);
	const mxb::GroundFn* G = MXVR_Ground(VC);
	const AMXTrackLayout* L = Layout.Get();
	if (!G || !L || !Line.IsValid()) return;
	const int32 NF = NumFull(T);
	if (St.Num() != NF)   // the full riders' cores on the lap, parked until the numbers put them out
	{
		St.Init(0, NF);
		for (int32 I = 0; I < NF; I++)
			if (AMXAIRider* A = PoolF[I].Get())
			{
				const bool bSMc = T.Course == mxvr::ECourse::SM;   // supermoto riders at an SM venue
				if (UMXAIRidersSubsystem* AIs = GetWorld()->GetSubsystem<UMXAIRidersSubsystem>()) AIs->ApplyLook(A, I, bSMc);
				A->StartRacer(Line, UMXAIRidersSubsystem::LookBikeId(I, bSMc), 0, MXVR::Lane(I), 2.0 - T.Skill(I), *G); A->SetActorHiddenInGame(true);
			}
		Mode = -1;
	}
	const FString Lay = RE->TrackLayout(Track);
	auto Claim = [&]() { RE->NoteRealResult(Lay, K); bClaimed = true; FinishOrder.Reset(); };
	// a contest (Best Whip): no gate, no race; the riders keep riding laps over the jump (the numbers score them)
	const mxvr::EPhase Ph = (X.S.Kind != mxvr::EKind::Race && X.S.Phase != mxvr::EPhase::Results) ? mxvr::EPhase::Practice : X.S.Phase;
	switch (Ph)
	{
	case mxvr::EPhase::Practice:
		if (Mode == 1 || Mode == 2) FinishA(RE, T, X, Now);
		Mode = 0; RaceLine.Reset();
		for (int32 I = 0; I < NF; I++)
		{
			AMXAIRider* A = PoolF[I].Get();
			if (!A) continue;
			const mxvr::RiderState M = mxvr::RiderIn(T, X, I, Now);
			if (M.bOnTrack && St[I] != 1) { A->PlaceOnLine(Line, MXVR::Idx(M.S, *Line), MXVR::Lane(I), *G); A->SetActorHiddenInGame(false); St[I] = 1; }
			else if (!M.bOnTrack && St[I] != 0) { A->SetActorHiddenInGame(true); St[I] = 0; }   // pulled off
		}
		break;
	case mxvr::EPhase::Gather: case mxvr::EPhase::Staged:
		if (Mode != 1 || K != X.S.K) { K = X.S.K; BuildRaceLine(X.S.Laps); StageA(*G, T.Racers); Mode = 1; Claim(); }
		break;
	case mxvr::EPhase::Race:
		if (Mode == 1 && K == X.S.K)
		{
			for (int32 I = 0; I < NF; I++) if (AMXAIRider* A = PoolF[I].Get()) A->ReleaseRacer(0.15 + 0.06 * I + 0.15 * FMath::FRand());
			Mode = 2;
		}
		else if (Mode != 2 || K != X.S.K)   // arrived mid-race: everyone where the numbers have them
		{
			K = X.S.K; BuildRaceLine(X.S.Laps); Mode = 2; Claim();
			TArray<int32> Done;
			for (int32 I = 0; I < NF; I++)
			{
				AMXAIRider* A = PoolF[I].Get();
				if (!A) continue;
				const mxvr::RiderState M = mxvr::RaceRiderAt(T, X.R, I, X.S.Tau);
				if (M.bFinished) { Done.Add(I); A->SetActorHiddenInGame(true); St[I] = 3; continue; }
				A->PlaceOnLine(RaceLine, MXVR::Idx(M.Progress, *RaceLine), MXVR::Lane(I), *G);
				A->SetActorHiddenInGame(false); St[I] = 2;
			}
			Done.Sort([&X](int32 A, int32 B) { return X.R.R[size_t(A)].FinishS < X.R.R[size_t(B)].FinishS; });
			FinishOrder = Done;
		}
		break;
	default:   // results: the real race ends when the full riders are in, or 50 s after the numbers' last rider
		if (Mode == 2 && (FinishOrder.Num() >= NF || X.S.Tau > X.R.DurationS + 50.0)) FinishA(RE, T, X, Now);
		break;
	}
	if (Mode == 2)
	{
		for (int32 I = 0; I < NF; I++)
			if (St[I] == 2 && PoolF[I].IsValid() && PoolF[I]->GetLineIdx() >= FinishIdx) { St[I] = 3; FinishOrder.AddUnique(I); }
		if (FinishOrder.Num() >= NF && X.S.Phase != mxvr::EPhase::Race) FinishA(RE, T, X, Now);
	}
	// the physics: the riders out, 2000 Hz cores, the drivers at 100 Hz (UMXAIRidersSubsystem::TickRacers' loop)
	const double H = 1.0 / 2000.0;
	const int32 Steps = FMath::Clamp(FMath::RoundToInt(FMath::Min(Dt, 0.05f) * 2000.0f), 1, 100);
	const FVector PCm = VC->GetOwner()->GetActorLocation();
	const mxai::Other Player{ mxb::V3(PCm.X / 100.0, PCm.Y / 100.0, PCm.Z / 100.0), mxb::V3(0, 0, 0) };
	TArray<AMXAIRider*> Out;
	for (int32 I = 0; I < NF; I++) if (St[I] != 0 && PoolF[I].IsValid()) Out.Add(PoolF[I].Get());
	std::vector<mxai::Other> All, Others;
	for (int32 Kk = 0; Kk < Steps; Kk++)
	{
		if (Kk % 20 == 0)
		{
			All.clear();
			for (AMXAIRider* R : Out) All.push_back(!R->IsDown() ? R->RacerOther() : mxai::Other{ mxb::V3(1e9, 1e9, 1e9), mxb::V3(0, 0, 0) });
			for (int32 I = 0; I < Out.Num(); I++)
			{
				Others.clear();
				Others.push_back(Player);
				for (int32 J = 0; J < Out.Num(); J++) if (J != I) Others.push_back(All[size_t(J)]);
				Out[I]->RacerControl(Others, 0.01);
			}
		}
		for (AMXAIRider* R : Out) R->RacerStep(H, *G);
	}
	SimClock += Steps * H;
	for (AMXAIRider* R : Out) R->RacerAfterSteps(SimClock, *G);
	WriteFlagsA(RE, T, X, Now);
}

void UMXVenueRidersSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->HasBegunPlay()) return;
	Frame++;
	if (MapName.IsEmpty()) { MapName = W->GetMapName(); MapName.RemoveFromStart(W->StreamingLevelsPrefix); }
	UMXVehicleComponent* VC = MXVR_PlayerVehicle(W);
	UMXRaceEventsSubsystem* RE = W->GetSubsystem<UMXRaceEventsSubsystem>();
	if (!VC || !RE || !VC->bRaceEvents || !VC->bVenueRaces || !VC->GetOwner())
	{
		if (Tier != 0) Release(RE);
		Info = TEXT("Track races: off");
		if (VC) VC->VenueRaceInfo = Info;
		return;
	}
	SpawnBudget = 1; ShowBudget = 2;
	BuildPools(VC);
	if (W->GetTimeSeconds() >= NextPick) { NextPick = W->GetTimeSeconds() + 1.0; Pick(VC, RE); }
	const double Now = RE->ClockNow();
	double Ta = 0.0, Tb = 0.0;
	if (Tier != 0 && RE->GetTracks().IsValidIndex(Track) && Layout.IsValid())
	{
		const mxvr::Track& T = RE->GetTracks()[Track];
		const mxvr::Snapshot X = mxvr::Snap(T, Now);
		const double T0 = FPlatformTime::Seconds();
		if (Tier == 2) TickA(DeltaTime, VC, RE, T, X, Now);
		const double T1 = FPlatformTime::Seconds();
		TickB(RE, T, X, Now, Tier == 2 ? St.Num() : 0);
		const double T2 = FPlatformTime::Seconds();
		Ta = (T1 - T0) * 1000.0; Tb = (T2 - T1) * 1000.0;
	}
	else if (Tier != 0) Release(RE);
	AMs = FMath::Lerp(AMs, float(Ta), 0.05f);
	BMs = FMath::Lerp(BMs, float(Tb), 0.05f);
	int32 Shown = 0; for (const FSlot& S : Slots) Shown += S.bShown;
	int32 NOut = 0; for (int32 S : St) NOut += S != 0;
	Info = FString::Printf(TEXT("Track races: %d tracks; %s %s: %d full riders out (A %.2f ms), %d puppets shown (B %.2f ms); pools %d+%d; the rest numbers only"),
	                       RE->GetTracks().Num(), Tier == 2 ? TEXT("A at") : (Tier == 1 ? TEXT("B at") : TEXT("no riders")), Tier ? *RE->TrackLayout(Track) : TEXT(""),
	                       NOut, AMs, Shown, BMs, PoolP.Num(), PoolF.Num());
	VC->VenueRaceInfo = Info;
}

FString UMXVenueRidersSubsystem::GetStatus() const
{
	FString S = Info;
	const UMXRaceEventsSubsystem* RE = GetWorld() ? GetWorld()->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr;
	if (RE) S += TEXT(" | ") + RE->VenueStatus();
	if (Tier == 2)
	{
		S += FString::Printf(TEXT(" | A mode %d race %lld:"), Mode, K);
		for (int32 I = 0; I < St.Num(); I++)
			if (const AMXAIRider* A = PoolF[I].Get()) S += FString::Printf(TEXT(" [%d st %d idx %d%s%s]"), I, St[I], A->GetLineIdx(), A->IsHidden() ? TEXT(" hidden") : TEXT(""), A->IsDown() ? TEXT(" DOWN") : TEXT(""));
	}
	if (Tier != 0 && RE)
		if (const FMXTrackFlags* F = MXRaceFlags::Get(RE->TrackLayout(Track))) S += TEXT(" | flags ") + MXRaceFlags::Describe(*F);
	return S;
}
