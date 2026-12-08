// MXCrowdManager.cpp - see the header. Units: cm, cm/s, seconds.
#include "MXCrowdManager.h"
#include "MXTrafficGraph.h"
#include "MXWorldLifeSubsystem.h"
#include "MXNpcCharacter.h"
#include "../v2/MXTrackLayout.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/AnimSequence.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Camera/PlayerCameraManager.h"
#include "Misc/FileHelper.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "../v2/MXClock.h"            // 11-11 PRODUCTION's world clock (residents' day plans)
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "CanvasItem.h"

namespace
{
constexpr int32 kPool = 140;               // components made once, reused
constexpr float kDrawCm = 15000.0f;        // drawn to 150 m
constexpr float kWalkRadius = 16000.0f;    // walkers live within this of the view
constexpr float kVenueRadius = 40000.0f;   // a venue's spectators appear within this of the view
constexpr float kPaddockRadius = 25000.0f;
constexpr float kWatchRadius = 4500.0f;    // turn to watch the bike
constexpr float kDodgeLook = 1.1f;         // s of the bike's travel looked ahead for a dodge
constexpr float kDodgeRadius = 260.0f;     // cm from the bike's line that counts as "in the way"
const TCHAR* const kMeshes[] = { TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"), TEXT("/Game/Characters/Mannequins/Meshes/SKM_Quinn_Simple.SKM_Quinn_Simple") };
const TCHAR* const kAnims[] = { TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"), TEXT("/Game/WorldLife/Anims/Anim_FemaleWalk.Anim_FemaleWalk"),
                                TEXT("/Game/WorldLife/Anims/Anim_OldManWalk.Anim_OldManWalk") };
// clothing-ish tints for the mannequin's "Paint Tint"
const FLinearColor kTints[] = { {0.05f, 0.06f, 0.09f}, {0.5f, 0.06f, 0.05f}, {0.12f, 0.2f, 0.42f}, {0.6f, 0.58f, 0.52f}, {0.18f, 0.28f, 0.14f},
                                {0.55f, 0.38f, 0.15f}, {0.3f, 0.3f, 0.32f}, {0.65f, 0.25f, 0.35f}, {0.08f, 0.35f, 0.4f}, {0.75f, 0.7f, 0.2f} };
}

AMXCrowdManager::AMXCrowdManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	Rand.Initialize(1107);
}

void AMXCrowdManager::Init(UMXWorldLifeSubsystem* InOwner, FMXTrafficGraph* InTrafficGraph, const FString& PeopleJson)
{
	Owner = InOwner;
	TrafficGraph = InTrafficGraph;
	for (const TCHAR* P : kMeshes) if (USkeletalMesh* M = LoadObject<USkeletalMesh>(nullptr, P)) Meshes.Add(M);
	for (const TCHAR* P : kAnims) Anims.Add(LoadObject<UAnimSequence>(nullptr, P));
	LoadPeople(PeopleJson);
	// 11-11: the residents sit next to the people data (Data/WorldLife/<Map>_residents.json; the Content copy a fallback)
	{
		FString RP = PeopleJson.Replace(TEXT("_people.json"), TEXT("_residents.json"));
		if (!FPaths::FileExists(RP)) RP = FPaths::ProjectDir() / TEXT("Data/WorldLife") / FPaths::GetCleanFilename(RP);
		LoadResidents(RP);
	}
	People.Reserve(kPool);   // FMXCivilian pointers stay valid: the array never grows past this
	UE_LOG(LogTemp, Log, TEXT("MXLife crowd: %s; meshes %d, anims %s/%s/%s"), *DataInfo, Meshes.Num(),
		Anims[0] ? TEXT("idle") : TEXT("-"), Anims[1] ? TEXT("walk") : TEXT("-"), Anims[2] ? TEXT("oldwalk") : TEXT("-"));
}

static FVector JV(const TArray<TSharedPtr<FJsonValue>>& A)
{
	return A.Num() >= 3 ? FVector(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber()) : FVector::ZeroVector;
}

void AMXCrowdManager::LoadPeople(const FString& Path)
{
	Walks.Reset(); Doors.Reset();
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (FFileHelper::LoadFileToString(Text, *Path))
	{
		const TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Text);
		FJsonSerializer::Deserialize(R, Root);
	}
	if (!Root.IsValid()) { DataInfo = FString::Printf(TEXT("no people data (%s)"), *Path); return; }
	float Km = 0.0f;
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("walks")))
	{
		FWalkLine W;
		W.Bounds = FBox(ForceInit);
		for (const TSharedPtr<FJsonValue>& P : V->AsObject()->GetArrayField(TEXT("pts"))) { W.Pts.Add(JV(P->AsArray())); W.Bounds += W.Pts.Last(); }
		W.Cum.SetNum(W.Pts.Num());
		for (int32 I = 0; I < W.Pts.Num(); I++) W.Cum[I] = I == 0 ? 0.0f : W.Cum[I - 1] + FVector::Dist2D(W.Pts[I], W.Pts[I - 1]);
		W.Length = W.Cum.Num() ? W.Cum.Last() : 0.0f;
		if (W.Length > 500.0f) { Km += W.Length / 100000.0f; Walks.Add(MoveTemp(W)); }
	}
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("doors")))
	{
		const TSharedPtr<FJsonObject> O = V->AsObject();
		Doors.Add({ JV(O->GetArrayField(TEXT("p"))), (float)O->GetNumberField(TEXT("yaw")), O->GetStringField(TEXT("zone")) == TEXT("commercial") });
	}
	DataInfo = FString::Printf(TEXT("%d sidewalks (%.1f km), %d doors"), Walks.Num(), Km, Doors.Num());
}

// ---- spot groups: venues (track layouts) and paddocks ---------------------------------------------------------------------------------
void AMXCrowdManager::RefreshGroups()
{
	// keep the existing groups' indices stable: only add new ones (a venue streamed in later), never reorder
	auto Has = [&](const FString& Name) { for (const FSpotGroup& G : Groups) if (G.Name == Name) return true; return false; };
	UWorld* W = GetWorld();
	int32 Venues = 0;
	for (TActorIterator<AMXTrackLayout> It(W); It; ++It)
	{
		AMXTrackLayout* L = *It;
		Venues++;
		const FString Name = FString::Printf(TEXT("venue:%s"), *L->GetPathName());
		if (Has(Name)) continue;
		// one crowd per venue: a layout whose gate is within 250 m of an existing venue group joins it (Colorado has six layouts)
		{
			FVector GateP = L->GetActorLocation();
			if (L->GateSlotsCm.Num() > 0) { GateP = FVector::ZeroVector; for (const FVector& S : L->GateSlotsCm) GateP += S; GateP /= L->GateSlotsCm.Num(); }
			bool bJoined = false;
			for (const FSpotGroup& X : Groups) if (X.bVenue && FVector::Dist2D(X.Centre, GateP) < 25000.0f) { bJoined = true; break; }
			if (bJoined) { FSpotGroup Marker; Marker.Name = Name; Groups.Add(MoveTemp(Marker)); continue; }   // remembered, no spots
		}
		FSpotGroup G; G.bVenue = true; G.Name = Name;
		// the gate: the slots' centre, the riders facing GridYawDeg
		FVector Gate = L->GetActorLocation();
		if (L->GateSlotsCm.Num() > 0) { Gate = FVector::ZeroVector; for (const FVector& S : L->GateSlotsCm) Gate += S; Gate /= L->GateSlotsCm.Num(); }
		const float GridYaw = L->GateSlotsCm.Num() > 0 ? (float)L->GridYawDeg : L->GetActorRotation().Yaw;
		const FVector Fwd = FRotator(0, GridYaw, 0).Vector(), Right = FRotator(0, GridYaw + 90.0f, 0).Vector();
		const float RowHalf = L->GateSlotsCm.Num() > 1 ? FVector::Dist2D(L->GateSlotsCm[0], L->GateSlotsCm.Last()) * 0.5f : 1500.0f;
		G.Centre = Gate;
		// the lap, sampled every 4 m (for "not on the track" and for the trackside spots)
		TArray<FVector> Lap;
		if (L->Lap && L->Lap->GetNumberOfSplinePoints() > 1)
		{
			const float Len = L->Lap->GetSplineLength();
			for (float D = 0.0f; D < Len; D += 400.0f) Lap.Add(L->Lap->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World));
		}
		auto OffTrack = [&](const FVector& P, float Min)
		{
			for (const FVector& Q : Lap) if (FVector::DistSquared2D(P, Q) < Min * Min) return false;
			return true;
		};
		// 1. behind the gate, facing the start straight: two loose rows
		for (int32 I = 0; I < 26; I++)
		{
			const float Along = Rand.FRandRange(-RowHalf - 400.0f, RowHalf + 400.0f);
			const float Back = Rand.FRandRange(900.0f, 1600.0f);
			const FVector P = Gate - Fwd * Back + Right * Along;
			if (!OffTrack(P, 650.0f)) continue;
			G.Spots.Add(FTransform(FRotator(0, GridYaw + Rand.FRandRange(-25.0f, 25.0f), 0), P));
		}
		// 2. trackside clusters on the lap's first 500 m (the start, the first turn and jump) and a few further on
		if (Lap.Num() > 10)
		{
			const int32 Step = 10;   // 40 m
			for (int32 I = 0; I < Lap.Num(); I += Step)
			{
				const bool bNearStart = I * 400.0f < 50000.0f;
				if (!bNearStart && Rand.FRand() > 0.25f) continue;
				const FVector A = Lap[I], B = Lap[FMath::Min(I + 1, Lap.Num() - 1)];
				const FVector T = (B - A).GetSafeNormal2D();
				const FVector N(-T.Y, T.X, 0.0f);
				const float SideSign = Rand.FRand() < 0.5f ? 1.0f : -1.0f;
				const FVector Base = A + N * SideSign * Rand.FRandRange(950.0f, 1300.0f);
				if (!OffTrack(Base, 750.0f)) continue;
				const int32 N_ = Rand.RandRange(2, 6);
				for (int32 K = 0; K < N_; K++)
				{
					const FVector P = Base + T * Rand.FRandRange(-350.0f, 350.0f) + N * SideSign * Rand.FRandRange(-120.0f, 200.0f);
					if (!OffTrack(P, 700.0f)) continue;
					const float FaceYaw = (A - P).Rotation().Yaw;
					G.Spots.Add(FTransform(FRotator(0, FaceYaw + Rand.FRandRange(-20.0f, 20.0f), 0), P));
				}
			}
		}
		if (G.Spots.Num() > 0) Groups.Add(MoveTemp(G));
	}
	NumVenues = Venues;
	// paddocks: people by the parked cars at the access roads' ends (the traffic graph's paddock spots, one group per road end)
	if (TrafficGraph)
		for (int32 I = 0; I < TrafficGraph->Parking.Num(); I++)
		{
			const FMXParkingSpot& Sp = TrafficGraph->Parking[I];
			if (Sp.Kind != TEXT("paddock")) continue;
			const FString Name = FString::Printf(TEXT("paddock:%d"), FMath::FloorToInt(Sp.P.X / 3000.0f) * 100000 + FMath::FloorToInt(Sp.P.Y / 3000.0f));
			FSpotGroup* G = nullptr;
			for (FSpotGroup& X : Groups) if (X.Name == Name) { G = &X; break; }
			if (!G) { FSpotGroup NG; NG.Name = Name; NG.Centre = Sp.P; Groups.Add(MoveTemp(NG)); G = &Groups.Last(); }
			if (G->Spots.Num() >= 10) continue;
			// beside the car's door, facing it or a friend
			const FVector Side = FRotator(0, Sp.Yaw + 90.0f, 0).Vector();
			for (int32 K = 0; K < 2; K++)
			{
				const FVector P = Sp.P + Side * (K == 0 ? 220.0f : -220.0f) + FRotator(0, Sp.Yaw, 0).Vector() * Rand.FRandRange(-150.0f, 150.0f);
				G->Spots.Add(FTransform(FRotator(0, Sp.Yaw + (K == 0 ? -90.0f : 90.0f) + Rand.FRandRange(-40.0f, 40.0f), 0), P));
			}
		}
}

// ---- pool -----------------------------------------------------------------------------------------------------------------------------
FMXCivilian* AMXCrowdManager::Acquire(EMXCivKind Kind, int32 Seed, int32 ForceMesh)
{
	FMXCivilian* C = nullptr;
	for (FMXCivilian& X : People) if (!X.bActive) { C = &X; break; }
	if (!C)
	{
		if (People.Num() >= kPool || Meshes.Num() == 0) return nullptr;
		C = &People.AddDefaulted_GetRef();
		USkeletalMeshComponent* M = NewObject<USkeletalMeshComponent>(this);
		M->SetupAttachment(GetRootComponent());
		M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		M->SetCanEverAffectNavigation(false);
		M->SetGenerateOverlapEvents(false);
		M->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
		M->bEnableUpdateRateOptimizations = true;
		M->SetCachedMaxDrawDistance(kDrawCm);
		M->SetAbsolute(true, true, true);
		M->RegisterComponent();
		C->Mesh = M;
	}
	FRandomStream R(Seed);
	const int32 RandMesh = R.RandRange(0, Meshes.Num() - 1);
	const int32 MeshIdx = Meshes.IsValidIndex(ForceMesh) ? ForceMesh : RandMesh;
	if (C->Mesh->GetSkeletalMeshAsset() != Meshes[MeshIdx]) { C->Mesh->SetSkeletalMeshAsset(Meshes[MeshIdx]); C->Paint = nullptr; }
	C->Mesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
	if (!C->Paint) C->Paint = C->Mesh->CreateDynamicMaterialInstance(0);
	C->Tint = kTints[R.RandRange(0, UE_ARRAY_COUNT(kTints) - 1)];
	C->bQuinn = MeshIdx == 1;
	C->Npc = INDEX_NONE;
	if (C->Paint) C->Paint->SetVectorParameterValue(TEXT("Paint Tint"), C->Tint);
	C->Kind = Kind;
	C->bActive = true;
	C->Group = INDEX_NONE; C->Walk = INDEX_NONE;
	C->Res = INDEX_NONE; C->Route = INDEX_NONE; C->RouteDir = 1.0f; C->Plan = INDEX_NONE;
	C->PauseT = 0.0f; C->DodgeT = 0.0f; C->WatchT = 0.0f; C->GroundZ = 0.0f; C->NextTraceT = 0.0f;
	C->Anim = -1;
	C->Scale = R.FRandRange(0.93f, 1.06f);
	C->WalkClip = R.FRand() < 0.18f ? 2 : 1;
	C->Speed = C->WalkClip == 2 ? R.FRandRange(85.0f, 100.0f) : R.FRandRange(120.0f, 145.0f);
	C->WalkAnimSpeed = C->WalkClip == 2 ? 92.0f : 132.0f;   // what each clip shows at rate 1 (the pack's walks play in place)
	C->Side = R.FRandRange(-90.0f, 90.0f);
	C->Mesh->SetWorldScale3D(FVector(C->Scale));
	C->Mesh->SetVisibility(true);
	C->Mesh->SetComponentTickEnabled(true);
	return C;
}

void AMXCrowdManager::Release(FMXCivilian& C)
{
	if (C.Npc != INDEX_NONE) Demote(int32(&C - People.GetData()));
	if (ResCiv.IsValidIndex(C.Res)) ResCiv[C.Res] = INDEX_NONE;   // 11-11: back to "not shown" (the clock places them next time)
	C.Res = INDEX_NONE; C.Route = INDEX_NONE;
	C.bActive = false;
	if (C.Mesh) { C.Mesh->SetVisibility(false); C.Mesh->SetComponentTickEnabled(false); }
}

void AMXCrowdManager::SetAnim(FMXCivilian& C, int32 Anim, float Rate)
{
	if (!C.Mesh) return;
	const int32 Clip = Anim == 3 ? C.WalkClip : Anim;   // 3 = stepping back: the walk played backwards
	if (C.Anim != Anim && Anims.IsValidIndex(Clip) && Anims[Clip])
	{
		C.Mesh->PlayAnimation(Anims[Clip], true);
		C.Mesh->SetPosition(Rand.FRandRange(0.0f, Anims[Clip]->GetPlayLength()), false);
		C.Anim = Anim;
	}
	C.Mesh->SetPlayRate(Rate);
}

float AMXCrowdManager::Ground(const FVector& P, float Fallback) const
{
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXCrowdGround), false);
	if (GetWorld()->LineTraceSingleByChannel(Hit, P + FVector(0, 0, 300.0f), P - FVector(0, 0, 600.0f), ECC_WorldStatic, Q)) return Hit.ImpactPoint.Z;
	return Fallback;
}

FVector AMXCrowdManager::WalkPoint(const FWalkLine& W, float S, FVector* OutDir) const
{
	S = FMath::Clamp(S, 0.0f, W.Length);
	int32 I = 1;
	while (I < W.Cum.Num() - 1 && W.Cum[I] < S) I++;
	const float L = W.Cum[I] - W.Cum[I - 1];
	const float T = L > 1e-3f ? (S - W.Cum[I - 1]) / L : 0.0f;
	if (OutDir) *OutDir = (W.Pts[I] - W.Pts[I - 1]).GetSafeNormal2D();
	return FMath::Lerp(W.Pts[I - 1], W.Pts[I], T);
}

// ---- spawning -------------------------------------------------------------------------------------------------------------------------
void AMXCrowdManager::SpawnDespawn()
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	const bool bOn = O && O->bCivilians;
	const float Density = O ? FMath::Max(O->CrowdDensity, 0.0f) : 1.0f;
	// release: off, too far, or its group gone out of range
	for (FMXCivilian& C : People)
	{
		if (!C.bActive) continue;
		const float D = FVector::Dist2D(C.Pos, ViewLoc);
		bool bFar = false;
		if (C.Kind == EMXCivKind::Walker) bFar = D > kWalkRadius * 1.25f;
		else if (Groups.IsValidIndex(C.Group)) bFar = FVector::Dist2D(Groups[C.Group].Centre, ViewLoc) > (Groups[C.Group].bVenue ? kVenueRadius : kPaddockRadius) * 1.2f;
		else bFar = D > kWalkRadius * 1.25f;
		if (!bOn || bFar) Release(C);
	}
	if (!bOn) { for (FSpotGroup& G : Groups) G.bLive = false; return; }
	// at most this many people made per spawn tick (0.5 s): a venue's crowd fills over ~2.5 s behind the teleport's fade instead of in one frame
	int32 SpawnBudget = 6;
	// groups coming into range: fill them once (they stay until the view leaves)
	for (int32 GI = 0; GI < Groups.Num(); GI++)
	{
		FSpotGroup& G = Groups[GI];
		const bool bIn = FVector::Dist2D(G.Centre, ViewLoc) < (G.bVenue ? kVenueRadius : kPaddockRadius);
		bool bAny = false;
		for (const FMXCivilian& C : People) if (C.bActive && C.Group == GI) { bAny = true; break; }
		if (!bIn) { G.bLive = false; continue; }
		if (!G.bLive)
		{
			if (bAny) continue;   // still emptying from a previous visit
			int32 Spectators = 0;
			for (const FMXCivilian& C : People) if (C.bActive && C.Kind == EMXCivKind::Spectator) Spectators++;
			const int32 SpectatorRoom = FMath::Max(0, FMath::RoundToInt(60.0f * Density) - Spectators);   // all venues together
			G.Want = FMath::Min(G.Spots.Num(), FMath::RoundToInt((G.bVenue ? 30.0f : 6.0f) * Density));
			if (G.bVenue) G.Want = FMath::Min(G.Want, SpectatorRoom);
			if (G.Want <= 0) continue;
			G.bLive = true;
			G.Filled = 0;
			G.Order.Reset(); for (int32 I = 0; I < G.Spots.Num(); I++) G.Order.Add(I);
			for (int32 I = G.Order.Num() - 1; I > 0; I--) G.Order.Swap(I, Rand.RandRange(0, I));
		}
		for (; G.Filled < G.Want && SpawnBudget > 0; G.Filled++, SpawnBudget--)
		{
			FMXCivilian* C = Acquire(G.bVenue ? EMXCivKind::Spectator : EMXCivKind::Loiterer, Rand.RandRange(1, 1 << 30));
			if (!C) { G.Filled = G.Want; break; }
			const FTransform& T = G.Spots[G.Order[G.Filled]];
			C->Group = GI;
			C->Home = T.GetLocation();
			C->HomeYaw = T.Rotator().Yaw;
			C->Pos = C->Home;
			C->Yaw = C->HomeYaw;
			C->GroundZ = Ground(C->Pos, C->Pos.Z);
			C->NextTraceT = 0.0f;   // standing: traced at spawn, again only while it moves
			SetAnim(*C, 0, Rand.FRandRange(0.85f, 1.15f));
		}
	}
	// walkers on the sidewalks near the view
	float NearLen = 0.0f;
	TArray<int32> Near;
	for (int32 I = 0; I < Walks.Num(); I++)
		if (Walks[I].Bounds.ComputeSquaredDistanceToPoint(ViewLoc) < kWalkRadius * kWalkRadius)
		{
			Near.Add(I);
			for (int32 K = 1; K < Walks[I].Pts.Num(); K++)
				if (FVector::DistSquared2D(Walks[I].Pts[K], ViewLoc) < kWalkRadius * kWalkRadius) NearLen += Walks[I].Cum[K] - Walks[I].Cum[K - 1];
		}
	const int32 MaxWalkers = O ? O->CrowdMaxWalkers : 40;
	const int32 Target = FMath::Min(MaxWalkers, FMath::RoundToInt(NearLen / 100.0f / 100.0f * 3.0f * Density));   // ~3 per 100 m of sidewalk
	int32 Walkers = 0;
	for (const FMXCivilian& C : People) if (C.bActive && C.Kind == EMXCivKind::Walker) Walkers++;
	for (int32 Try = 0; Try < 12 && Walkers < Target && Near.Num() > 0 && SpawnBudget > 0; Try++)
	{
		const int32 WI = Near[Rand.RandRange(0, Near.Num() - 1)];
		const FWalkLine& W = Walks[WI];
		const float S = Rand.FRandRange(0.0f, W.Length);
		FVector Dir;
		const FVector P = WalkPoint(W, S, &Dir);
		const float D = FVector::Dist2D(P, ViewLoc);
		if (D > kWalkRadius) continue;
		// out of sight when close: behind the view, or beyond 60 m
		if (D < 6000.0f && FVector::DotProduct((P - ViewLoc).GetSafeNormal(), ViewDir) > 0.3f) continue;
		FMXCivilian* C = Acquire(EMXCivKind::Walker, Rand.RandRange(1, 1 << 30));
		if (!C) break;
		C->Walk = WI; C->S = S; C->Dir = Rand.FRand() < 0.5f ? 1.0f : -1.0f;
		C->Pos = P; C->Yaw = (Dir * C->Dir).Rotation().Yaw; C->HomeYaw = C->Yaw;
		C->GroundZ = Ground(P, P.Z);
		C->NextTraceT = TimeS + Rand.FRandRange(0.0f, 0.4f);
		SetAnim(*C, 1, C->Speed / C->WalkAnimSpeed);
		Walkers++;
		SpawnBudget--;
	}
	// loiterers at shop doors in the town (a few, only near the view)
	int32 DoorPeople = 0;
	for (const FMXCivilian& C : People) if (C.bActive && C.Kind == EMXCivKind::Loiterer && C.Group == INDEX_NONE) DoorPeople++;
	const int32 DoorTarget = FMath::RoundToInt(Target * 0.3f);
	for (int32 Try = 0; Try < 8 && DoorPeople < DoorTarget && Doors.Num() > 0 && SpawnBudget > 0; Try++)
	{
		const FDoor& Dr = Doors[Rand.RandRange(0, Doors.Num() - 1)];
		const float D = FVector::Dist2D(Dr.P, ViewLoc);
		if (D > kWalkRadius * 0.8f || D < 3000.0f || (!Dr.bShop && Rand.FRand() > 0.3f)) continue;
		FMXCivilian* C = Acquire(EMXCivKind::Loiterer, Rand.RandRange(1, 1 << 30));
		if (!C) break;
		const FVector Out = FRotator(0, Dr.Yaw, 0).Vector();
		C->Home = Dr.P + Out * Rand.FRandRange(150.0f, 350.0f) + FRotator(0, Dr.Yaw + 90.0f, 0).Vector() * Rand.FRandRange(-250.0f, 250.0f);
		C->HomeYaw = Dr.Yaw + Rand.FRandRange(-60.0f, 60.0f);
		C->Pos = C->Home; C->Yaw = C->HomeYaw;
		C->GroundZ = Ground(C->Pos, C->Pos.Z);
		C->NextTraceT = 0.0f;
		SetAnim(*C, 0, Rand.FRandRange(0.85f, 1.15f));
		DoorPeople++;
		SpawnBudget--;
	}
	SpawnResidents(SpawnBudget);
}

// ---- per person -----------------------------------------------------------------------------------------------------------------------
void AMXCrowdManager::TickCiv(FMXCivilian& C, float Dt)
{
	const float Dist = bPlayer ? FVector::Dist2D(C.Pos, PlayerLoc) : 1e9f;
	const float BikeSpeed = PlayerVel.Size2D();
	// 1. a dodge: the bike's line over the next second passes within kDodgeRadius
	if (bPlayer && C.DodgeT <= 0.0f && BikeSpeed > 400.0f && Dist < BikeSpeed * kDodgeLook + 300.0f)
	{
		const FVector V = PlayerVel.GetSafeNormal2D();
		const FVector Rel = C.Pos - PlayerLoc;
		const float Along = FVector::DotProduct(Rel, V);
		const float Lat = FVector::CrossProduct(V, Rel.GetSafeNormal2D() * Rel.Size2D()).Z;
		if (Along > -100.0f && FMath::Abs(Lat) < kDodgeRadius)
		{
			C.DodgeT = 1.1f;
			C.DodgeDir = FVector(-V.Y, V.X, 0.0f) * (Lat >= 0.0f ? 1.0f : -1.0f);   // sideways, away from the line
			DodgesTotal++;
		}
	}
	float MoveSpeed = 0.0f;
	FVector MoveDir = FVector::ZeroVector;
	float WantYaw = C.Yaw;
	if (C.DodgeT > 0.0f)
	{
		C.DodgeT -= Dt;
		MoveSpeed = 320.0f;
		MoveDir = C.DodgeDir;
		WantYaw = (PlayerLoc - C.Pos).Rotation().Yaw;   // facing the bike while stepping back
		SetAnim(C, 3, -MoveSpeed / C.WalkAnimSpeed * 0.8f);
		NumDodging++;
		if (C.DodgeT <= 0.0f && C.Kind != EMXCivKind::Walker && C.Route == INDEX_NONE) C.Home = C.Pos;   // stand where it ended up
	}
	else
	{
		// 2. watching: the bike within kWatchRadius (spectators: 3x further), turns toward it
		const float WatchR = C.Kind == EMXCivKind::Spectator ? kWatchRadius * 3.0f : kWatchRadius;
		if (bPlayer && Dist < WatchR && (BikeSpeed > 150.0f || Dist < 1500.0f)) C.WatchT = 2.5f;
		else C.WatchT = FMath::Max(0.0f, C.WatchT - Dt);
		const bool bWatching = C.WatchT > 0.0f;
		if (bWatching) NumWatching++;
		if (C.Kind == EMXCivKind::Walker)
		{
			if (C.PauseT > 0.0f || bWatching)
			{
				C.PauseT = FMath::Max(0.0f, C.PauseT - Dt);
				SetAnim(C, 0, 1.0f);
				WantYaw = bWatching ? (PlayerLoc - C.Pos).Rotation().Yaw : C.Yaw;
			}
			else if (Walks.IsValidIndex(C.Walk))
			{
				const FWalkLine& W = Walks[C.Walk];
				C.S += C.Dir * C.Speed * Dt;
				if (C.S <= 0.0f || C.S >= W.Length) { C.Dir = -C.Dir; C.S = FMath::Clamp(C.S, 0.0f, W.Length); C.PauseT = Rand.FRandRange(1.0f, 4.0f); }
				else if (Rand.FRand() < Dt * 0.02f) C.PauseT = Rand.FRandRange(2.0f, 7.0f);   // stops now and then
				FVector Dir;
				const FVector P = WalkPoint(W, C.S, &Dir) + FVector(-Dir.Y, Dir.X, 0.0f) * C.Side;
				C.Pos = FVector(P.X, P.Y, C.Pos.Z);
				WantYaw = (Dir * C.Dir).Rotation().Yaw;
				SetAnim(C, 1, C.Speed / C.WalkAnimSpeed / C.Scale);
			}
		}
		else if (C.Kind == EMXCivKind::Resident && Routes.IsValidIndex(C.Route))
		{
			// 11-11: a resident on the way (to the place, or home); watching the bike stops them for a moment
			if (bWatching)
			{
				SetAnim(C, 0, 1.0f);
				WantYaw = (PlayerLoc - C.Pos).Rotation().Yaw;
			}
			else
			{
				const FWalkLine& W = Routes[C.Route];
				C.S += C.RouteDir * C.Speed * Dt;
				if (C.RouteDir > 0.0f && C.S >= W.Length) { C.Route = INDEX_NONE; }   // there: the standing branch walks it onto its spot
				else if (C.RouteDir < 0.0f && C.S <= 0.0f) { Release(C); return; }   // home: in through the front door
				else
				{
					FVector Dir;
					const FVector P = WalkPoint(W, C.S, &Dir) + FVector(-Dir.Y, Dir.X, 0.0f) * C.Side * 0.6f;
					C.Pos = FVector(P.X, P.Y, C.Pos.Z);
					WantYaw = (Dir * C.RouteDir).Rotation().Yaw;
					SetAnim(C, 1, C.Speed / C.WalkAnimSpeed / C.Scale);
				}
			}
		}
		else
		{
			// standing: drift back home after a dodge, face home yaw or the bike
			const FVector ToHome = (C.Home - C.Pos) * FVector(1, 1, 0);
			if (ToHome.Size() > 60.0f && !bWatching)
			{
				MoveSpeed = 110.0f; MoveDir = ToHome.GetSafeNormal();
				WantYaw = ToHome.Rotation().Yaw;
				SetAnim(C, 1, MoveSpeed / C.WalkAnimSpeed);
			}
			else
			{
				WantYaw = bWatching ? (PlayerLoc - C.Pos).Rotation().Yaw : C.HomeYaw;
				SetAnim(C, 0, 1.0f);
			}
		}
	}
	if (MoveSpeed > 0.0f) C.Pos += MoveDir * MoveSpeed * Dt;
	C.Yaw = FMath::FixedTurn(C.Yaw, WantYaw, (C.DodgeT > 0.0f ? 360.0f : 160.0f) * Dt);
	if ((C.Kind == EMXCivKind::Walker || C.Route != INDEX_NONE || MoveSpeed > 0.0f) && TimeS >= C.NextTraceT)
	{
		C.NextTraceT = TimeS + 0.4f;
		C.GroundZ = Ground(C.Pos, C.GroundZ != 0.0f ? C.GroundZ : C.Pos.Z);
	}
	// the mannequin faces +Y in its mesh space: -90 yaw makes it face the component's +X
	C.Mesh->SetWorldLocationAndRotation(FVector(C.Pos.X, C.Pos.Y, C.GroundZ), FRotator(0.0f, C.Yaw - 90.0f, 0.0f));
}

void AMXCrowdManager::UpdatePlayer(float Dt)
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	APawn* P = PC ? PC->GetPawn() : nullptr;
	bPlayer = P != nullptr;
	if (P)
	{
		PlayerPrev = PlayerLoc;
		PlayerLoc = P->GetActorLocation();
		if (Dt > 1e-4f) PlayerVel = FMath::Lerp(PlayerVel, (PlayerLoc - PlayerPrev) / Dt, 0.5f);
		if (FVector::DistSquared(PlayerLoc, PlayerPrev) > FMath::Square(5000.0f)) PlayerVel = FVector::ZeroVector;
	}
	if (PC && PC->PlayerCameraManager) { ViewLoc = PC->PlayerCameraManager->GetCameraLocation(); ViewDir = PC->PlayerCameraManager->GetCameraRotation().Vector(); }
	else if (P) ViewLoc = PlayerLoc;
}

void AMXCrowdManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(WorldLife);
	const double T0 = FPlatformTime::Seconds();
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	TimeS += Dt;
	UpdatePlayer(Dt);
	GroupT -= Dt;
	if (GroupT <= 0.0f) { GroupT = 5.0f; RefreshGroups(); }
	SpawnT -= Dt;
	if (SpawnT <= 0.0f) { SpawnT = 0.5f; SpawnDespawn(); }
	NumWalkers = NumLoiterers = NumSpectators = NumDodging = NumWatching = 0;
	for (FMXCivilian& C : People)
	{
		if (!C.bActive) continue;
		switch (C.Kind) { case EMXCivKind::Walker: NumWalkers++; break; case EMXCivKind::Loiterer: NumLoiterers++; break; case EMXCivKind::Resident: break; default: NumSpectators++; }
		if (C.Npc == INDEX_NONE) TickCiv(C, Dt);
	}
	UpdatePromotions(Dt);
	NumResidents = NumResidentsWalking = 0;
	for (const FMXCivilian& C : People) if (C.bActive && C.Kind == EMXCivKind::Resident) { NumResidents++; if (C.Route != INDEX_NONE) NumResidentsWalking++; }
	TickMs = (float)((FPlatformTime::Seconds() - T0) * 1000.0);
}

// ---- 11-11 residents -------------------------------------------------------------------------------------------------------------------
float AMXCrowdManager::SnapToLine(const FWalkLine& W, const FVector& P) const
{
	float BestD = 1e18f, BestS = 0.0f;
	for (int32 I = 1; I < W.Pts.Num(); I++)
	{
		const FVector A = W.Pts[I - 1], AB = W.Pts[I] - W.Pts[I - 1];
		const float L2 = AB.SizeSquared2D();
		const float U = L2 > 1e-3f ? FMath::Clamp(FVector::DotProduct(FVector(P - A) * FVector(1, 1, 0), AB * FVector(1, 1, 0)) / L2, 0.0f, 1.0f) : 0.0f;
		const float D = FVector::DistSquared2D(P, A + AB * U);
		if (D < BestD) { BestD = D; BestS = W.Cum[I - 1] + (W.Cum[I] - W.Cum[I - 1]) * U; }
	}
	return BestS;
}

void AMXCrowdManager::LoadResidents(const FString& Path)
{
	Residents.Reset(); ResCiv.Reset(); Routes.Reset(); HouseE.Reset(); PlaceE.Reset(); PlaceYaw.Reset();
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (FFileHelper::LoadFileToString(Text, *Path)) FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root);
	if (!Root.IsValid()) { UE_LOG(LogTemp, Log, TEXT("MXLife residents: none (%s)"), *Path); return; }
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("houses"))) HouseE.Add(JV(V->AsObject()->GetArrayField(TEXT("e"))));
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("places")))
	{
		PlaceE.Add(JV(V->AsObject()->GetArrayField(TEXT("e"))));
		PlaceYaw.Add(float(V->AsObject()->GetNumberField(TEXT("yaw"))));
	}
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("routes")))
	{
		const TArray<TSharedPtr<FJsonValue>>& F = V->AsObject()->GetArrayField(TEXT("pts"));
		FWalkLine W;
		W.Bounds = FBox(ForceInit);
		for (int32 I = 0; I + 2 < F.Num(); I += 3) { W.Pts.Add(FVector(F[I]->AsNumber(), F[I + 1]->AsNumber(), F[I + 2]->AsNumber())); W.Bounds += W.Pts.Last(); }
		W.Cum.SetNum(W.Pts.Num());
		for (int32 I = 0; I < W.Pts.Num(); I++) W.Cum[I] = I == 0 ? 0.0f : W.Cum[I - 1] + FVector::Dist2D(W.Pts[I], W.Pts[I - 1]);
		W.Length = W.Cum.Num() ? W.Cum.Last() : 0.0f;
		Routes.Add(MoveTemp(W));
	}
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("people")))
	{
		const TSharedPtr<FJsonObject>& O = V->AsObject();
		FResident R;
		R.Name = O->GetStringField(TEXT("n"));
		R.House = int32(O->GetNumberField(TEXT("h")));
		R.bFemale = O->GetNumberField(TEXT("f")) > 0.5;
		R.bOld = O->GetNumberField(TEXT("age")) >= 70.0;
		R.SpeedCms = float(O->GetNumberField(TEXT("sp"))) * 100.0f;
		const FString T = O->GetStringField(TEXT("t"));
		R.Temper = T == TEXT("grumpy") ? 0.9f : (T == TEXT("nervous") ? 0.1f : 0.45f);
		for (const TSharedPtr<FJsonValue>& D : O->GetArrayField(TEXT("day")))
		{
			const TArray<TSharedPtr<FJsonValue>>& A = D->AsArray();
			if (A.Num() < 5) continue;
			FResPlan P;
			P.Leave = float(A[0]->AsNumber()); P.Place = int32(A[1]->AsNumber()); P.Route = int32(A[2]->AsNumber()); P.Back = float(A[4]->AsNumber());
			if (PlaceE.IsValidIndex(P.Place)) R.Day.Add(P);
		}
		Residents.Add(MoveTemp(R));
	}
	ResCiv.Init(INDEX_NONE, Residents.Num());
	NumResidentsData = Residents.Num();
	UE_LOG(LogTemp, Log, TEXT("MXLife residents: %d people, %d houses, %d places, %d routes (%s)"), Residents.Num(), HouseE.Num(), PlaceE.Num(), Routes.Num(), *Path);
}

AMXCrowdManager::FResWant AMXCrowdManager::ResidentWant(int32 Ri, double Hour) const
{
	FResWant Want;
	const FResident& R = Residents[Ri];
	if (MXClock::IsNight(GetWorld())) return Want;   // everyone home at night
	const double Hps = MXClock::HoursPerSecond();      // 0 with the clock off (always 13:00): nobody is on the way, they are there
	for (int32 K = 0; K < R.Day.Num(); K++)
	{
		const FResPlan& P = R.Day[K];
		const bool bWalk = Routes.IsValidIndex(P.Route);
		// a walked trip takes its real walking time on the game clock; a driven one: away half an hour, then there
		const double TripH = bWalk ? double(Routes[P.Route].Length) / FMath::Max(R.SpeedCms, 50.0f) * Hps : 0.5;
		if (bWalk && Hour >= P.Leave && Hour < P.Leave + TripH) { Want.Mode = 1; Want.Plan = K; Want.Dir = 1.0f; Want.Frac = float((Hour - P.Leave) / TripH); return Want; }
		if (Hour >= P.Leave + TripH && Hour < P.Back) { Want.Mode = 2; Want.Plan = K; return Want; }
		if (bWalk && Hour >= P.Back && Hour < P.Back + TripH) { Want.Mode = 1; Want.Plan = K; Want.Dir = -1.0f; Want.Frac = float(1.0 - (Hour - P.Back) / TripH); return Want; }
	}
	return Want;
}

FVector AMXCrowdManager::PlaceSpot(int32 Ri, int32 PlanIdx, float* OutYaw) const
{
	const FResPlan& P = Residents[Ri].Day[PlanIdx];
	FRandomStream S(Ri * 7919 + PlanIdx * 131 + 17);
	const float Yaw = PlaceYaw[P.Place];
	const FVector Out = FRotator(0, Yaw, 0).Vector(), Side = FRotator(0, Yaw + 90.0f, 0).Vector();
	if (OutYaw) *OutYaw = S.FRand() < 0.5f ? Yaw + 180.0f + S.FRandRange(-40.0f, 40.0f) : Yaw + S.FRandRange(-70.0f, 70.0f);   // at the window / the street
	return PlaceE[P.Place] + Out * S.FRandRange(80.0f, 380.0f) + Side * S.FRandRange(-350.0f, 350.0f);
}

void AMXCrowdManager::SpawnResidents(int32& SpawnBudget)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	UWorld* W = GetWorld();
	ClockText = MXClock::Text(W);
	if (!O || !O->bResidents || Residents.Num() == 0)
	{
		for (FMXCivilian& C : People) if (C.bActive && C.Kind == EMXCivKind::Resident) Release(C);
		return;
	}
	const double Hour = MXClock::Hours(W);
	NumResidentsOut = 0;
	for (int32 Ri = 0; Ri < Residents.Num(); Ri++)
	{
		const FResWant Want = ResidentWant(Ri, Hour);
		if (Want.Mode != 0) NumResidentsOut++;
		if (ResCiv.IsValidIndex(Ri) && People.IsValidIndex(ResCiv[Ri]))
		{
			// shown: it walks at its own pace; only the turn for home comes from the clock
			FMXCivilian& C = People[ResCiv[Ri]];
			const bool bHomeTime = Want.Mode == 0 || (Want.Mode == 1 && Want.Dir < 0.0f) || (Want.Mode != 0 && Want.Plan != C.Plan);
			if (bHomeTime && C.Route == INDEX_NONE && C.Npc == INDEX_NONE && C.DodgeT <= 0.0f)
			{
				const int32 Rt = Residents[Ri].Day.IsValidIndex(C.Plan) ? Residents[Ri].Day[C.Plan].Route : INDEX_NONE;
				if (Routes.IsValidIndex(Rt)) { C.Route = Rt; C.RouteDir = -1.0f; C.S = SnapToLine(Routes[Rt], C.Pos); }
				else if (FVector::DotProduct((C.Pos - ViewLoc).GetSafeNormal(), ViewDir) < 0.2f) Release(C);   // drove: gone once out of sight
			}
			continue;
		}
		if (Want.Mode == 0 || SpawnBudget <= 0) continue;
		const FResPlan& P = Residents[Ri].Day[Want.Plan];
		float Yaw = 0.0f;
		FVector Pos;
		if (Want.Mode == 1)
		{
			const FWalkLine& Rw = Routes[P.Route];
			FVector Dir;
			Pos = WalkPoint(Rw, Rw.Length * FMath::Clamp(Want.Frac, 0.0f, 1.0f), &Dir);
			Yaw = (Dir * Want.Dir).Rotation().Yaw;
		}
		else Pos = PlaceSpot(Ri, Want.Plan, &Yaw);
		const float D = FVector::Dist2D(Pos, ViewLoc);
		if (D > kWalkRadius) continue;
		if (D < 6000.0f && FVector::DotProduct((Pos - ViewLoc).GetSafeNormal(), ViewDir) > 0.3f) continue;   // never pops up in view
		const FResident& R = Residents[Ri];
		FMXCivilian* C = Acquire(EMXCivKind::Resident, Ri * 7919 + 101, R.bFemale ? 1 : 0);
		if (!C) break;
		C->Res = Ri;
		ResCiv[Ri] = int32(C - People.GetData());
		C->Plan = Want.Plan;
		C->Speed = R.SpeedCms;
		C->WalkClip = R.bOld ? 2 : 1;
		C->WalkAnimSpeed = R.bOld ? 92.0f : 132.0f;
		float SpotYaw = 0.0f;
		C->Home = PlaceSpot(Ri, Want.Plan, &SpotYaw);
		C->HomeYaw = SpotYaw;
		C->Pos = Pos; C->Yaw = Yaw;
		if (Want.Mode == 1) { C->Route = P.Route; C->RouteDir = Want.Dir; C->S = Routes[P.Route].Length * FMath::Clamp(Want.Frac, 0.0f, 1.0f); SetAnim(*C, 1, C->Speed / C->WalkAnimSpeed); }
		else SetAnim(*C, 0, Rand.FRandRange(0.85f, 1.15f));
		C->GroundZ = Ground(Pos, Pos.Z);
		C->NextTraceT = TimeS + Rand.FRandRange(0.0f, 0.4f);
		SpawnBudget--;
	}
}

FString AMXCrowdManager::GetResidentName(const AActor* NpcOrNull, FVector Near) const
{
	float Best = 1e18f;
	FString Out;
	for (const FMXCivilian& C : People)
	{
		if (!C.bActive || !Residents.IsValidIndex(C.Res)) continue;
		const AActor* A = Npcs.IsValidIndex(C.Npc) ? Npcs[C.Npc] : nullptr;
		if (NpcOrNull && A == NpcOrNull) return Residents[C.Res].Name;
		const float D = FVector::DistSquared2D(A ? A->GetActorLocation() : C.Pos, Near);
		if (!NpcOrNull && D < Best) { Best = D; Out = Residents[C.Res].Name; }
	}
	return Out;
}

void AMXCrowdManager::DrawNames(UCanvas* Canvas, float S) const
{
	// a name over each resident within 15 m in front of the camera (the characters' heads, else the pooled mesh's)
	if (!Canvas || !GEngine || !bPlayer) return;
	for (const FMXCivilian& C : People)
	{
		if (!C.bActive || !Residents.IsValidIndex(C.Res)) continue;
		const AActor* A = Npcs.IsValidIndex(C.Npc) ? Npcs[C.Npc] : nullptr;
		const FVector P = A ? A->GetActorLocation() + FVector(0, 0, 115.0f) : FVector(C.Pos.X, C.Pos.Y, C.GroundZ + 205.0f * C.Scale);
		const float D = FVector::Dist(P, ViewLoc);
		if (FVector::Dist2D(P, PlayerLoc) > 1500.0f || FVector::DotProduct((P - ViewLoc) / FMath::Max(D, 1.0f), ViewDir) < 0.5f) continue;
		const FVector Scr = Canvas->Project(P);
		FCanvasTextItem T(FVector2D(Scr.X, Scr.Y), FText::FromString(Residents[C.Res].Name), GEngine->GetSmallFont(), FLinearColor(1.0f, 1.0f, 1.0f, FMath::Clamp(2.0f - D / 900.0f, 0.3f, 1.0f)));
		T.Scale = FVector2D(S, S) * 1.1f;
		T.bCentreX = true;
		T.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(T);
	}
}

FString AMXCrowdManager::StatsLine() const
{
	return FString::Printf(TEXT("people %d walking %d standing %d spectators (%d venues) | %d watching %d dodging (%d dodges) | %d characters (%d angry, %d down) | %s residents %d shown (%d walking) %d out of %d | %.2f ms"),
		NumWalkers, NumLoiterers, NumSpectators, NumVenues, NumWatching, NumDodging, DodgesTotal, NumNpcs, NumNpcAngry, NumNpcDown,
		*ClockText, NumResidents, NumResidentsWalking, NumResidentsOut, NumResidentsData, TickMs);
}

// ---- 11-08: the characters (collision, ragdoll, fights) ------------------------------------------------------------------------------
AMXNpcCharacter* AMXCrowdManager::AcquireNpc(EMXNpcRole AsRole, const FVector& Where, float YawDeg, int32 Seed, const FLinearColor& Tint, bool bQuinn)
{
	AMXNpcCharacter* N = nullptr;
	for (AMXNpcCharacter* X : Npcs) if (X && !X->IsActive()) { N = X; break; }
	if (!N)
	{
		if (Npcs.Num() >= 22) return nullptr;   // NpcMax civilians + 4 officers + the 11-11 solid overflow (people within reach); each is a full character
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SP.ObjectFlags |= RF_Transient;
		N = GetWorld()->SpawnActor<AMXNpcCharacter>(AMXNpcCharacter::StaticClass(), Where + FVector(0, 0, 92.0f), FRotator(0, YawDeg, 0), SP);
		if (!N) return nullptr;
		Npcs.Add(N);
	}
	N->Activate(AsRole, Where, YawDeg, Seed, Tint, bQuinn);
	return N;
}

void AMXCrowdManager::ReleaseNpc(AMXNpcCharacter* N)
{
	if (N) N->Deactivate();
}

TArray<AActor*> AMXCrowdManager::GetNpcActors() const
{
	TArray<AActor*> Out;
	for (AMXNpcCharacter* N : Npcs) if (N && N->IsActive()) Out.Add(N);
	return Out;
}

void AMXCrowdManager::Promote(int32 CivIndex)
{
	FMXCivilian& C = People[CivIndex];
	const float Yaw = C.Yaw;
	AMXNpcCharacter* N = AcquireNpc(EMXNpcRole::Civilian, FVector(C.Pos.X, C.Pos.Y, C.GroundZ), Yaw, CivIndex * 7919 + 13, C.Tint, C.bQuinn);
	if (!N) return;
	N->CrowdIndex = CivIndex;
	N->SetHome(C.Kind == EMXCivKind::Walker ? FVector(C.Pos.X, C.Pos.Y, C.GroundZ) : FVector(C.Home.X, C.Home.Y, C.GroundZ), C.HomeYaw);
	C.Npc = Npcs.IndexOfByKey(N);
	if (Residents.IsValidIndex(C.Res)) N->Temper = Residents[C.Res].Temper;   // 11-11: friendly / grumpy / nervous
	if (C.Mesh) C.Mesh->SetVisibility(false);
	Promotions++;
}

void AMXCrowdManager::Demote(int32 CivIndex)
{
	FMXCivilian& C = People[CivIndex];
	if (!Npcs.IsValidIndex(C.Npc)) { C.Npc = INDEX_NONE; return; }
	AMXNpcCharacter* N = Npcs[C.Npc];
	if (N)
	{
		const FVector P = N->GetActorLocation();
		C.Pos = FVector(P.X, P.Y, C.Pos.Z);
		C.Yaw = N->GetActorRotation().Yaw;
		C.GroundZ = Ground(C.Pos, P.Z - 90.0f);
		if (C.Kind == EMXCivKind::Resident && Routes.IsValidIndex(C.Route)) C.S = SnapToLine(Routes[C.Route], C.Pos);   // 11-11
		else if (C.Kind != EMXCivKind::Walker) C.Home = C.Pos;
		else if (Walks.IsValidIndex(C.Walk))
		{
			// back onto its sidewalk where it is now
			const FWalkLine& W = Walks[C.Walk];
			float BestD = 1e18f;
			for (int32 I = 1; I < W.Pts.Num(); I++)
			{
				const FVector A = W.Pts[I - 1], B = W.Pts[I];
				const FVector AB = B - A;
				const float L2 = AB.SizeSquared2D();
				const float U = L2 > 1e-3f ? FMath::Clamp(FVector::DotProduct(FVector(C.Pos - A), AB) / L2, 0.0f, 1.0f) : 0.0f;
				const float D = FVector::DistSquared2D(C.Pos, A + AB * U);
				if (D < BestD) { BestD = D; C.S = W.Cum[I - 1] + (W.Cum[I] - W.Cum[I - 1]) * U; }
			}
		}
		ReleaseNpc(N);
		N->CrowdIndex = INDEX_NONE;
	}
	C.Npc = INDEX_NONE;
	C.Anim = -1;
	if (C.Mesh && C.bActive) C.Mesh->SetVisibility(true);
}

void AMXCrowdManager::UpdatePromotions(float Dt)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	const bool bOn = O && O->bCivilians && O->bCivilianFights && bPlayer;
	PromoteT -= Dt;
	// walkers that are characters keep walking their sidewalk: a goal 12 m ahead, moved on as they get there
	for (FMXCivilian& C : People)
	{
		if (!C.bActive || C.Npc == INDEX_NONE || !Npcs.IsValidIndex(C.Npc) || C.Kind != EMXCivKind::Walker || !Walks.IsValidIndex(C.Walk)) continue;
		AMXNpcCharacter* N = Npcs[C.Npc];
		if (!N || (N->Mode != EMXNpcMode::Idle && N->Mode != EMXNpcMode::Walk)) continue;
		const FWalkLine& W = Walks[C.Walk];
		C.S += C.Dir * C.Speed * Dt;
		if (C.S <= 0.0f || C.S >= W.Length) { C.Dir = -C.Dir; C.S = FMath::Clamp(C.S, 0.0f, W.Length); }
		FVector Dir;
		const FVector G = WalkPoint(W, FMath::Clamp(C.S + C.Dir * 1200.0f, 0.0f, W.Length), &Dir) + FVector(-Dir.Y, Dir.X, 0.0f) * C.Side;
		N->SetWalkGoal(G, C.Speed);
	}
	// 11-11: residents that are characters keep walking their route (a goal 12 m on along it); at the end they stand there
	for (FMXCivilian& C : People)
	{
		if (!C.bActive || C.Npc == INDEX_NONE || !Npcs.IsValidIndex(C.Npc) || C.Kind != EMXCivKind::Resident || !Routes.IsValidIndex(C.Route)) continue;
		AMXNpcCharacter* N = Npcs[C.Npc];
		if (!N || (N->Mode != EMXNpcMode::Idle && N->Mode != EMXNpcMode::Walk)) continue;
		const FWalkLine& W = Routes[C.Route];
		C.S = FMath::Clamp(C.S + C.RouteDir * C.Speed * Dt, 0.0f, W.Length);
		if ((C.RouteDir > 0.0f && C.S >= W.Length) || (C.RouteDir < 0.0f && C.S <= 0.0f)) { C.Route = INDEX_NONE; C.Home = N->GetActorLocation(); continue; }
		N->SetWalkGoal(WalkPoint(W, FMath::Clamp(C.S + C.RouteDir * 1200.0f, 0.0f, W.Length), nullptr), C.Speed);
	}
	if (PromoteT > 0.0f) return;
	PromoteT = (O && O->bCivilianSolid) ? 0.1f : 0.25f;
	NumNpcs = NumNpcAngry = NumNpcDown = 0;
	for (AMXNpcCharacter* N : Npcs)
		if (N && N->IsActive())
		{
			NumNpcs++;
			if (N->Mode == EMXNpcMode::Angry) NumNpcAngry++;
			if (N->Combat && N->Combat->IsDown()) NumNpcDown++;
		}
	// demote: switched off, or far from the player and calm
	for (int32 I = 0; I < People.Num(); I++)
	{
		FMXCivilian& C = People[I];
		if (C.Npc == INDEX_NONE || !Npcs.IsValidIndex(C.Npc)) continue;
		AMXNpcCharacter* N = Npcs[C.Npc];
		const float D = N ? FVector::Dist2D(N->GetActorLocation(), PlayerLoc) : 1e9f;
		if (!bOn || (D > 3500.0f && (!N || !N->IsBusy())) || D > 8000.0f) Demote(I);
	}
	if (!bOn) return;
	// promote: the nearest pooled people within 22 m of the player, up to NpcMax civilians
	int32 Civ = 0;
	for (const FMXCivilian& C : People) if (C.bActive && C.Npc != INDEX_NONE) Civ++;
	int32 Room = FMath::Max(0, O->NpcMax - Civ);
	if (Room == 0 && !O->bCivilianSolid) return;
	TArray<TPair<float, int32>> Near;
	for (int32 I = 0; I < People.Num(); I++)
	{
		const FMXCivilian& C = People[I];
		if (!C.bActive || C.Npc != INDEX_NONE) continue;
		// 11-10: also near where a fast bike will be in 1.2 s (they need a capsule before it reaches them)
		const float D = FMath::Min(FVector::Dist2D(C.Pos, PlayerLoc), FVector::Dist2D(C.Pos, PlayerLoc + PlayerVel * 1.2f));
		if (D < 2200.0f) Near.Add(TPair<float, int32>(D, I));
	}
	Near.Sort([](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key < B.Key; });
	// 11-11 Johnny: "make the npc collision same as the police" (officers are always characters): everyone within 9 m of the player or of where
	// a fast bike will be in 1.2 s gets a capsule now, past NpcMax: the calm characters furthest away (beyond 9 m) go back to meshes first
	const float kSolidCm = 900.0f;
	int32 Must = 0;
	if (O->bCivilianSolid) for (const TPair<float, int32>& P : Near) if (P.Key < kSolidCm) Must++;
	if (Must > Room)
	{
		TArray<TPair<float, int32>> Far;
		for (int32 I = 0; I < People.Num(); I++)
		{
			const FMXCivilian& C = People[I];
			if (C.Npc == INDEX_NONE || !Npcs.IsValidIndex(C.Npc)) continue;
			const AMXNpcCharacter* N = Npcs[C.Npc];
			const float D = N ? FMath::Min(FVector::Dist2D(N->GetActorLocation(), PlayerLoc), FVector::Dist2D(N->GetActorLocation(), PlayerLoc + PlayerVel * 1.2f)) : 1e9f;
			if (D > kSolidCm && (!N || !N->IsBusy())) Far.Add(TPair<float, int32>(D, I));
		}
		Far.Sort([](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key > B.Key; });
		for (int32 K = 0; K < Far.Num() && Must > Room; K++) { Demote(Far[K].Value); Room++; }
	}
	for (int32 K = 0; K < FMath::Min(FMath::Max(Room, Must), Near.Num()); K++) Promote(Near[K].Value);
}
