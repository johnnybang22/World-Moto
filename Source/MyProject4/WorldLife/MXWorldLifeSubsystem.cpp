// MXWorldLifeSubsystem.cpp - see the header.
#include "MXWorldLifeSubsystem.h"
#include "MXTrafficGraph.h"
#include "MXTrafficManager.h"
#include "MXCrowdManager.h"
#include "MXPoliceManager.h"
#include "MXRockManager.h"
#include "MXWildlifeManager.h"
#include "MXTrafficVehicle.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXBikeV2Component.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/Canvas.h"
#include "GameFramework/HUD.h"
#include "Misc/Paths.h"
#include "HAL/IConsoleManager.h"

UMXWorldLifeSubsystem* UMXWorldLifeSubsystem::Get(const UWorld* World)
{
	return World ? World->GetSubsystem<UMXWorldLifeSubsystem>() : nullptr;
}

bool UMXWorldLifeSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) return false;
	const UWorld* W = Cast<UWorld>(Outer);
	return W && (W->WorldType == EWorldType::Game || W->WorldType == EWorldType::PIE);
}

void UMXWorldLifeSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Graph = MakeUnique<FMXTrafficGraph>();
}

void UMXWorldLifeSubsystem::Deinitialize()
{
	Traffic = nullptr;
	Graph.Reset();
	Super::Deinitialize();
}

void UMXWorldLifeSubsystem::LoadGraph(UWorld& World)
{
	FString MapName = World.GetMapName();
	MapName.RemoveFromStart(World.StreamingLevelsPrefix);
	// 11-11: raw data lives in Data/WorldLife (the editor auto-imports .json dropped under Content); the old Content/WorldLife copy is a fallback
	auto DataFile = [](const FString& Name)
	{
		const FString D = FPaths::ProjectDir() / TEXT("Data/WorldLife") / Name;
		return FPaths::FileExists(D) ? D : FPaths::ProjectContentDir() / TEXT("WorldLife") / Name;
	};
	const FString Path = DataFile(MapName + TEXT("_traffic.json"));
	PeoplePath = DataFile(MapName + TEXT("_people.json"));
	AnimalsPath = DataFile(MapName + TEXT("_animals.json"));
	FString Err;
	bGraphLoaded = FPaths::FileExists(Path) && Graph->Load(Path, Err);
	int32 Lanes = 0, Turns = 0;
	for (const FMXTrafficSeg& S : Graph->Segments) (S.bTurn ? Turns : Lanes)++;
	GraphInfo = bGraphLoaded
		? FString::Printf(TEXT("%s: %d lane pieces (%.1f km), %d turns, %d nodes, %d parking spots"), *MapName, Lanes, Graph->LaneLengthCm / 100000.0f, Turns, Graph->Nodes.Num(), Graph->Parking.Num())
		: FString::Printf(TEXT("%s: no lane graph (%s)"), *MapName, Err.IsEmpty() ? *Path : *Err);
	UE_LOG(LogTemp, Log, TEXT("MXLife: %s"), *GraphInfo);
}

void UMXWorldLifeSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	LoadGraph(InWorld);
	EnsureManagers();
}

void UMXWorldLifeSubsystem::EnsureManagers()
{
	UWorld* W = GetWorld();
	if (!W || !bGraphLoaded) return;
	if (!Traffic)
	{
		FActorSpawnParameters SP;
		SP.ObjectFlags |= RF_Transient;
		Traffic = W->SpawnActor<AMXTrafficManager>(AMXTrafficManager::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (Traffic) Traffic->Init(this, Graph.Get());
	}
	if (!Police && Traffic)
	{
		FActorSpawnParameters SP;
		SP.ObjectFlags |= RF_Transient;
		Police = W->SpawnActor<AMXPoliceManager>(AMXPoliceManager::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (Police) Police->Init(this, Traffic);
	}
	if (!Rocks)
	{
		FActorSpawnParameters SP;
		SP.ObjectFlags |= RF_Transient;
		Rocks = W->SpawnActor<AMXRockManager>(AMXRockManager::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (Rocks) Rocks->Init(this);
	}
	if (!Crowd && FPaths::FileExists(PeoplePath))
	{
		FActorSpawnParameters SP;
		SP.ObjectFlags |= RF_Transient;
		Crowd = W->SpawnActor<AMXCrowdManager>(AMXCrowdManager::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (Crowd) Crowd->Init(this, Graph.Get(), PeoplePath);
	}
	if (!Wildlife && FPaths::FileExists(AnimalsPath))
	{
		FActorSpawnParameters SP;
		SP.ObjectFlags |= RF_Transient;
		Wildlife = W->SpawnActor<AMXWildlifeManager>(AMXWildlifeManager::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (Wildlife) Wildlife->Init(this, AnimalsPath);
	}
}

void UMXWorldLifeSubsystem::Tick(float DeltaTime)
{
	// the managers tick as actors; nothing per frame here yet (the police / crowd state machines come in MXPolice / MXCrowd)
}

// ---- 11-08 hooks --------------------------------------------------------------------------------------------------------------------
EMXPlayerMode UMXWorldLifeSubsystem::GetPlayerMode() const
{
	const UWorld* W = GetWorld();
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	const APawn* P = PC ? PC->GetPawn() : nullptr;
	if (!P) return EMXPlayerMode::None;
	// DRIVE (11-08): the walker stays possessed while driving (tag MXDriveDriving); a bike loaded in a truck rides at road speed (MXDriveLoaded)
	if (P->ActorHasTag(TEXT("MXDriveDriving")) || P->ActorHasTag(TEXT("MXDriveLoaded"))) return EMXPlayerMode::Driving;
	if (P->IsA<ACharacter>()) return EMXPlayerMode::OnFoot;   // RIDER RIG's walker (the NPCs are never possessed)
	if (const UMXVehicleComponent* VC = P->FindComponentByClass<UMXVehicleComponent>())
	{
		switch (UMXVehicleComponent::GetVehicleDef(VC->GetAppliedVehicle()).Kind)
		{
		case EMXVehicleKind::Bicycle: return EMXPlayerMode::Bicycle;
		case EMXVehicleKind::Board: return EMXPlayerMode::Board;
		default: return EMXPlayerMode::Motorbike;
		}
	}
	if (P->FindComponentByClass<UMXBikeV2Component>()) return EMXPlayerMode::Motorbike;
	return EMXPlayerMode::Driving;   // anything else the player drives (the drivable trucks / vans)
}

void UMXWorldLifeSubsystem::ReportCrime(const FVector& Where, float Severity, FName Kind)
{
	const UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	Crimes.RemoveAll([Now](const FMXCrime& C) { return Now - C.Time > 15.0; });
	FMXCrime C; C.Where = Where; C.Severity = Severity; C.Kind = Kind; C.Time = Now;
	Crimes.Add(C);
	CrimesReported++;
	UE_LOG(LogTemp, Log, TEXT("MXLife crime: %s %.2f at %s"), *Kind.ToString(), Severity, *Where.ToCompactString());
}

AMXTrafficVehicle* UMXWorldLifeSubsystem::FindSkitchCar(const FVector& WorldCm, float MaxDistCm, FTransform& OutGrab) const
{
	if (!Traffic) return nullptr;
	AMXTrafficVehicle* Best = nullptr;
	float BestD = MaxDistCm;
	for (AMXTrafficVehicle* V : Traffic->GetVehicles())
	{
		if (!V || !V->CanBeSkitched()) continue;
		FTransform G;
		if (!V->GetSkitchPoint(WorldCm, G)) continue;
		const float D = FVector::Dist(G.GetLocation(), WorldCm);
		if (D < BestD) { BestD = D; Best = V; OutGrab = G; }
	}
	return Best;
}

FString UMXWorldLifeSubsystem::GetStatsText() const
{
	FString S = GraphInfo;
	if (Traffic) S += TEXT("\n") + Traffic->StatsLine();
	if (Crowd) S += TEXT("\n") + Crowd->StatsLine();
	if (Police) S += TEXT("\n") + Police->StatsLine();
	if (Rocks) S += TEXT("\n") + Rocks->StatsLine();
	if (Wildlife) S += TEXT("\n") + Wildlife->StatsLine();
	return S;
}

void UMXWorldLifeSubsystem::DrawHUD(AHUD* HUD, UCanvas* Canvas)
{
	if (!Canvas || !GEngine) return;
	const float S = FMath::Max(Canvas->ClipX / 1920.0f, 0.5f);
	if (bDebugDraw && Traffic) Traffic->DrawDebug(Canvas, S);
	if (bDebugDraw && Crowd)
	{
		FCanvasTextItem T(FVector2D(36.0f * S, 140.0f * S), FText::FromString(Crowd->StatsLine()), GEngine->GetSmallFont(), FLinearColor(0.7f, 1.0f, 0.7f));
		T.Scale = FVector2D(S, S) * 1.2f;
		T.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(T);
	}
	if (bDebugDraw && Police)
	{
		FCanvasTextItem T(FVector2D(36.0f * S, 160.0f * S), FText::FromString(Police->StatsLine()), GEngine->GetSmallFont(), FLinearColor(0.7f, 0.8f, 1.0f));
		T.Scale = FVector2D(S, S) * 1.2f;
		T.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(T);
	}
	// 11-11: the rock's crosshair (only while aiming)
	if (Rocks && bRocks && bRockAim) Rocks->DrawCrosshair(Canvas, S);
	// 11-11: residents' names
	if (Crowd && bCivilians && bResidents && bNameTags) Crowd->DrawNames(Canvas, S);
	// the police line (under CAMERA + MAP's WRONG WAY line at 52 px and the ramp line at 84 px)
	if (Police && bPolice && !Police->StatusText.IsEmpty())
	{
		const bool bBad = Police->State == EMXPoliceState::Busted;
		const bool bGood = Police->State == EMXPoliceState::Escaped;
		const FLinearColor C = bBad ? FLinearColor(1.0f, 0.25f, 0.2f) : bGood ? FLinearColor(0.4f, 1.0f, 0.5f) : FLinearColor(0.55f, 0.75f, 1.0f);
		FCanvasTextItem T(FVector2D(Canvas->ClipX * 0.5f, 150.0f * S), FText::FromString(Police->StatusText), GEngine->GetLargeFont(), C);
		T.Scale = FVector2D(S, S) * 1.4f;
		T.bCentreX = true;
		T.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(T);
	}
	// the wanted stars (AMXPoliceManager sets WantedLevel)
	if (WantedLevel > 0)
	{
		UFont* F = GEngine->GetLargeFont();
		FString Stars;
		for (int32 I = 0; I < 5; I++) Stars += I < WantedLevel ? TEXT("*") : TEXT("-");
		FCanvasTextItem T(FVector2D(Canvas->ClipX * 0.5f - 60.0f * S, 90.0f * S), FText::FromString(Stars), F, FLinearColor(1.0f, 0.85f, 0.2f));
		T.Scale = FVector2D(S, S) * 2.0f;
		T.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(T);
	}
}

// ---- console: MXLife.* ---------------------------------------------------------------------------------------------------------------
static void MXLifeSetBool(UWorld* World, const TArray<FString>& Args, bool UMXWorldLifeSubsystem::* Member, const TCHAR* Name)
{
	UMXWorldLifeSubsystem* L = UMXWorldLifeSubsystem::Get(World);
	if (!L) return;
	if (Args.Num() > 0) L->*Member = Args[0] != TEXT("0") && Args[0] != TEXT("false") && Args[0] != TEXT("off");
	UE_LOG(LogTemp, Display, TEXT("MXLife.%s = %s"), Name, (L->*Member) ? TEXT("ON") : TEXT("OFF"));
}

static FAutoConsoleCommandWithWorldAndArgs GMXLifeTraffic(TEXT("MXLife.Traffic"), TEXT("0/1: traffic on the roads"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bTraffic, TEXT("Traffic")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeParked(TEXT("MXLife.ParkedCars"), TEXT("0/1: parked cars at the lots"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bParkedCars, TEXT("ParkedCars")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeDebug(TEXT("MXLife.Debug"), TEXT("0/1: traffic counts on the HUD + lane lines"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bDebugDraw, TEXT("Debug")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifePolice(TEXT("MXLife.Police"), TEXT("0/1: police chases"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bPolice, TEXT("Police")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeOfficer(TEXT("MXLife.OfficerModel"), TEXT("0/1: Johnny's police officer model (0 = the mannequin); officers already out keep theirs"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bOfficerModel, TEXT("OfficerModel")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeBeatBike(TEXT("MXLife.BeatBike"), TEXT("0/1: officers beat a crashed bike (not the rider); 0 = the old bust"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bPoliceBeatBike, TEXT("BeatBike")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeSolidCars(TEXT("MXLife.PoliceSolidCars"), TEXT("0/1: chasing police cars keep to the ground and apart (11-11); 0 = the old free driving"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bPoliceSolidCars, TEXT("PoliceSolidCars")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeCivSolid(TEXT("MXLife.CivilianSolid"), TEXT("0/1: every civilian within reach is solid like an officer (11-11); 0 = the NpcMax nearest only"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bCivilianSolid, TEXT("CivilianSolid")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeRocks(TEXT("MXLife.Rocks"), TEXT("0/1: rocks to pick up and throw on foot (RB / Q)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bRocks, TEXT("Rocks")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeRockAim(TEXT("MXLife.RockAim"), TEXT("0/1: a crosshair while aiming a rock; the rock arcs to what it is on (11-11)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bRockAim, TEXT("RockAim")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeResidents(TEXT("MXLife.Residents"), TEXT("0/1: named townspeople on their day plans (11-11)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bResidents, TEXT("Residents")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeNameTags(TEXT("MXLife.NameTags"), TEXT("0/1: residents' names over their heads when close (11-11)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bNameTags, TEXT("NameTags")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeWildlife(TEXT("MXLife.Wildlife"), TEXT("0/1: wild animals in open country (11-12)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bWildlife, TEXT("Wildlife")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeCivs(TEXT("MXLife.Civilians"), TEXT("0/1: civilians"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { MXLifeSetBool(W, A, &UMXWorldLifeSubsystem::bCivilians, TEXT("Civilians")); }));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeSpeed(TEXT("MXLife.TrafficSpeed"), TEXT("<scale>: every speed limit x this (0 = the traffic stops where it is)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UMXWorldLifeSubsystem* L = UMXWorldLifeSubsystem::Get(W);
		if (!L) return;
		if (A.Num() > 0) L->TrafficSpeedScale = FCString::Atof(*A[0]);
		UE_LOG(LogTemp, Display, TEXT("MXLife.TrafficSpeed = %.2f"), L->TrafficSpeedScale);
	}));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeDensity(TEXT("MXLife.Density"), TEXT("<cars per lane km>: traffic density"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UMXWorldLifeSubsystem* L = UMXWorldLifeSubsystem::Get(W);
		if (!L) return;
		if (A.Num() > 0) L->TrafficDensity = FCString::Atof(*A[0]);
		UE_LOG(LogTemp, Display, TEXT("MXLife.Density = %.2f"), L->TrafficDensity);
	}));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeChase(TEXT("MXLife.Chase"), TEXT("1: start a police chase now; 0: end it (escaped)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UMXWorldLifeSubsystem* L = UMXWorldLifeSubsystem::Get(W);
		if (!L || !L->GetPolice()) return;
		if (A.Num() > 0 && A[0] == TEXT("0")) L->GetPolice()->EndChase(EMXPoliceState::Escaped);
		else L->GetPolice()->StartChase(TEXT("console"));
	}));
static FAutoConsoleCommandWithWorldAndArgs GMXLifeStats(TEXT("MXLife.Stats"), TEXT("print the world life read-outs"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UMXWorldLifeSubsystem* L = UMXWorldLifeSubsystem::Get(W)) UE_LOG(LogTemp, Display, TEXT("MXLife stats: %s"), *L->GetStatsText());
	}));
