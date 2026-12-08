// MXDriveCargo.cpp - the cargo side of UMXDriveSubsystem (see MXDriveCargo.h). Server-authoritative, keyed by player id.
#include "MXDriveCargo.h"
#include "MXDriveSubsystem.h"
#include "MXDriveVehicle.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"

TFunction<FString(const APlayerController*)> UMXDriveSubsystem::PlayerIdProvider;
TFunction<bool(const FString&, const FVector&)> UMXDriveSubsystem::HomeZoneTest;
TFunction<bool()> UMXDriveSubsystem::LimitsProvider;

namespace
{
const uint64 KeyCargo = 0x4D58445256000003ull;
constexpr float OwnTruckReachCm = 500.0f;    // PRODUCTION's swap rule: within 5 m of your own truck with the item in it
constexpr float LoadReachCm = 1500.0f;       // loading / unloading at home: the truck within this of you
}

FString UMXDriveSubsystem::LocalPlayerId() const
{
	const APlayerController* P = PC();
	if (!P) return TEXT("local");
	if (PlayerIdProvider) { const FString Id = PlayerIdProvider(P); if (!Id.IsEmpty()) return Id; }
	return P->PlayerState ? FString::Printf(TEXT("P%d"), P->PlayerState->GetPlayerId()) : FString(TEXT("local"));
}

bool UMXDriveSubsystem::IsServer() const
{
	return GetWorld() && GetWorld()->GetNetMode() != NM_Client;
}

bool UMXDriveSubsystem::InHomeZone(const FString& PlayerId, const FVector& At) const
{
	if (HomeZoneTest) return HomeZoneTest(PlayerId, At);
	for (const FVector& H : HomePoints) if (FVector::Dist2D(H, At) < HomeRadiusCm) return true;   // the home apron lot
	return false;
}

AMXDriveVehicle* UMXDriveSubsystem::FindVehicle(const FString& VehicleId) const
{
	for (AMXDriveVehicle* V : Vehicles) if (IsValid(V) && V->VehicleId == VehicleId) return V;
	return nullptr;
}

TArray<FString> UMXDriveSubsystem::VehiclesOf(const FString& PlayerId) const
{
	TArray<FString> Out;
	for (const AMXDriveVehicle* V : Vehicles) if (IsValid(V) && V->OwnerId == PlayerId) Out.Add(V->VehicleId);
	return Out;
}

int32 UMXDriveSubsystem::CargoCapacity(const FString& VehicleId) const
{
	const AMXDriveVehicle* V = FindVehicle(VehicleId);
	return V ? V->GetSpec().CargoSlots : 0;
}

int32 UMXDriveSubsystem::CargoUsed(const FString& VehicleId) const
{
	const AMXDriveVehicle* V = FindVehicle(VehicleId);
	int32 N = 0;
	if (V) for (const FMXCargoItem& I : V->CargoItems) N += I.Slots;
	return N;
}

const TArray<FMXCargoItem>* UMXDriveSubsystem::CargoOf(const FString& VehicleId) const
{
	const AMXDriveVehicle* V = FindVehicle(VehicleId);
	return V ? &V->CargoItems : nullptr;
}

FString UMXDriveSubsystem::WhereOf(const FString& InstanceId) const
{
	for (const AMXDriveVehicle* V : Vehicles)
		if (IsValid(V) && V->CargoItems.ContainsByPredicate([&](const FMXCargoItem& I) { return I.InstanceId == InstanceId; }))
			return TEXT("Vehicle:") + V->VehicleId;
	return FString();
}

EMXCargoResult UMXDriveSubsystem::CargoAdd(const FString& PlayerId, const FString& VehicleId, const FMXCargoItem& Item)
{
	if (!IsServer()) return EMXCargoResult::NotServer;
	AMXDriveVehicle* V = FindVehicle(VehicleId);
	if (!V) return EMXCargoResult::NoVehicle;
	if (V->OwnerId != PlayerId) return EMXCargoResult::NotYours;
	if (!WhereOf(Item.InstanceId).IsEmpty()) return EMXCargoResult::Duplicate;
	if (CargoUsed(VehicleId) + FMath::Max(1, Item.Slots) > V->GetSpec().CargoSlots) return EMXCargoResult::Full;
	FMXCargoItem I = Item;
	I.Slots = FMath::Max(1, I.Slots);
	V->CargoItems.Add(I);
	V->RefreshCargoVisual();
	OnCargoChanged.Broadcast(PlayerId, VehicleId);
	return EMXCargoResult::Ok;
}

EMXCargoResult UMXDriveSubsystem::CargoRemove(const FString& PlayerId, const FString& VehicleId, const FString& InstanceId, FMXCargoItem* Out)
{
	if (!IsServer()) return EMXCargoResult::NotServer;
	AMXDriveVehicle* V = FindVehicle(VehicleId);
	if (!V) return EMXCargoResult::NoVehicle;
	if (V->OwnerId != PlayerId) return EMXCargoResult::NotYours;
	const int32 Ix = V->CargoItems.IndexOfByPredicate([&](const FMXCargoItem& I) { return I.InstanceId == InstanceId; });
	if (Ix == INDEX_NONE) return EMXCargoResult::NotFound;
	if (Out) *Out = V->CargoItems[Ix];
	V->CargoItems.RemoveAt(Ix);
	V->RefreshCargoVisual();
	OnCargoChanged.Broadcast(PlayerId, VehicleId);
	return EMXCargoResult::Ok;
}

// home -> truck: the player stands in their home zone with the truck within reach of them
EMXCargoResult UMXDriveSubsystem::CargoLoadAtHome(const FString& PlayerId, const FString& VehicleId, const FMXCargoItem& Item, const FVector& PlayerAt)
{
	if (!IsServer()) return EMXCargoResult::NotServer;
	const AMXDriveVehicle* V = FindVehicle(VehicleId);
	if (!V) return EMXCargoResult::NoVehicle;
	if (LimitsOn())
	{
		if (!InHomeZone(PlayerId, PlayerAt)) return EMXCargoResult::NotAtHome;
		if (FVector::Dist2D(V->GetActorLocation(), PlayerAt) > LoadReachCm) return EMXCargoResult::TooFar;
	}
	return CargoAdd(PlayerId, VehicleId, Item);
}

// truck -> home
EMXCargoResult UMXDriveSubsystem::CargoUnloadAtHome(const FString& PlayerId, const FString& VehicleId, const FString& InstanceId, const FVector& PlayerAt, FMXCargoItem* Out)
{
	if (!IsServer()) return EMXCargoResult::NotServer;
	const AMXDriveVehicle* V = FindVehicle(VehicleId);
	if (!V) return EMXCargoResult::NoVehicle;
	if (LimitsOn())
	{
		if (!InHomeZone(PlayerId, PlayerAt)) return EMXCargoResult::NotAtHome;
		if (FVector::Dist2D(V->GetActorLocation(), PlayerAt) > LoadReachCm) return EMXCargoResult::TooFar;
	}
	return CargoRemove(PlayerId, VehicleId, InstanceId, Out);
}

// a shop purchase: into the player's truck that is parked within RadiusCm of the shop counter and has room (the roomiest wins);
// returns its id, or "" (PRODUCTION then delivers the item home)
FString UMXDriveSubsystem::CargoBuy(const FString& PlayerId, const FVector& ShopAt, const FMXCargoItem& Item, float RadiusCm)
{
	if (!IsServer()) return FString();
	AMXDriveVehicle* Best = nullptr;
	int32 BestRoom = 0;
	for (AMXDriveVehicle* V : Vehicles)
	{
		if (!IsValid(V) || V->OwnerId != PlayerId || V == Driving || FVector::Dist2D(V->GetActorLocation(), ShopAt) > RadiusCm) continue;
		const int32 Room = V->GetSpec().CargoSlots - CargoUsed(V->VehicleId);
		if (Room >= FMath::Max(1, Item.Slots) && Room > BestRoom) { Best = V; BestRoom = Room; }
	}
	if (!Best) return FString();
	return CargoAdd(PlayerId, Best->VehicleId, Item) == EMXCargoResult::Ok ? Best->VehicleId : FString();
}

// PRODUCTION's swap rule: fit / wear / change only in your home zone, or within 5 m of your own truck / van with the item in it.
// InstanceId empty = "is there any own truck within 5 m" (the screen greys the whole page when not).
bool UMXDriveSubsystem::CanSwapHere(const FString& PlayerId, const FVector& At, const FString& InstanceId) const
{
	if (!LimitsOn()) return true;   // no limits while testing
	if (InHomeZone(PlayerId, At)) return true;
	for (const AMXDriveVehicle* V : Vehicles)
	{
		if (!IsValid(V) || V->OwnerId != PlayerId || FVector::Dist(V->GetActorLocation(), At) > OwnTruckReachCm + 250.0f) continue;   // 5 m from its body, ~2.5 m = the centre
		if (InstanceId.IsEmpty() || V->CargoItems.ContainsByPredicate([&](const FMXCargoItem& I) { return I.InstanceId == InstanceId; })) return true;
	}
	return false;
}

TArray<TPair<FString, TArray<FMXCargoItem>>> UMXDriveSubsystem::CargoSnapshot(const FString& PlayerId) const
{
	TArray<TPair<FString, TArray<FMXCargoItem>>> Out;
	for (const AMXDriveVehicle* V : Vehicles)
		if (IsValid(V) && V->OwnerId == PlayerId && V->CargoItems.Num()) Out.Emplace(V->VehicleId, V->CargoItems);
	for (const TPair<FString, TArray<FMXCargoItem>>& P : PendingCargo) if (P.Value.Num() && !FindVehicle(P.Key)) Out.Emplace(P.Key, P.Value);
	return Out;
}

// at profile load: the vehicle may not exist yet (it spawns with the map): kept and applied when it does
void UMXDriveSubsystem::CargoRestore(const FString& VehicleId, const TArray<FMXCargoItem>& Items)
{
	if (AMXDriveVehicle* V = FindVehicle(VehicleId)) { V->CargoItems = Items; V->RefreshCargoVisual(); }
	else PendingCargo.Add(VehicleId, Items);
}

void UMXDriveSubsystem::ApplyPendingCargo(AMXDriveVehicle* V)
{
	if (TArray<FMXCargoItem>* P = PendingCargo.Find(V->VehicleId)) { V->CargoItems = *P; V->RefreshCargoVisual(); PendingCargo.Remove(V->VehicleId); }
}

// the passenger-side cargo point of a vehicle (world), where the walker opens the cargo
FVector UMXDriveSubsystem::CargoPoint(const AMXDriveVehicle* V) const
{
	const FMXDriveSpec& S = V->GetSpec();
	return V->BodyToWorld(FVector(S.Floor.X, S.Door.Y < 0.0f ? -S.Door.Y : S.Door.Y, S.Door.Z));
}

AMXDriveVehicle* UMXDriveSubsystem::NearestCargo(const FVector& At, const FString& PlayerId, float& OutDist) const
{
	AMXDriveVehicle* Best = nullptr;
	OutDist = 1e9f;
	for (AMXDriveVehicle* V : Vehicles)
	{
		if (!IsValid(V) || V->OwnerId != PlayerId) continue;
		const FVector C = CargoPoint(V);
		if (FMath::Abs(C.Z - At.Z) > 300.0f) continue;
		const float D = FVector::Dist2D(C, At);
		if (D < OutDist) { OutDist = D; Best = V; }
	}
	return Best;
}

FString UMXDriveSubsystem::CargoText(const AMXDriveVehicle* V) const
{
	FString S = FString::Printf(TEXT("%s cargo %d / %d:"), *V->GetSpec().Label, CargoUsed(V->VehicleId), V->GetSpec().CargoSlots);
	if (V->CargoItems.Num() == 0) S += TEXT(" empty");
	for (const FMXCargoItem& I : V->CargoItems) S += FString::Printf(TEXT(" %s%s"), *I.ItemId.ToString(), I.Slots > 1 ? *FString::Printf(TEXT("(x%d)"), I.Slots) : TEXT(""));
	return S;
}

// the interact button at the cargo point: PRODUCTION's cargo screen opens through OnCargoOpen; with nothing bound the list shows on screen
void UMXDriveSubsystem::OpenCargo(AMXDriveVehicle* V)
{
	if (!V) return;
	const FString Me = V->OwnerId;
	if (OnCargoOpen.IsBound()) { OnCargoOpen.Broadcast(Me, V->VehicleId); return; }
	if (GEngine) GEngine->AddOnScreenDebugMessage(KeyCargo, 6.0f, FColor(255, 220, 120), CargoText(V) + (InHomeZone(Me, V->GetActorLocation()) ? TEXT("   (at home)") : TEXT("")));
	UE_LOG(LogTemp, Log, TEXT("MXDrive: %s"), *CargoText(V));
}

// ---- console (test + hand use; the items are made up) ---------------------------------------------------------------------------------------
namespace
{
UMXDriveSubsystem* SubC(UWorld* W) { return W ? W->GetSubsystem<UMXDriveSubsystem>() : nullptr; }
AMXDriveVehicle* OwnTruck(UMXDriveSubsystem* S, const FString& Id) { const TArray<FString> L = S->VehiclesOf(Id); return L.Num() ? S->FindVehicle(L[0]) : nullptr; }

FAutoConsoleCommandWithWorldAndArgs CmdCargoAdd(TEXT("MXDrive.CargoAdd"), TEXT("MXDrive.CargoAdd <ItemId> [slots] [vehicleId|-] [InstanceId]: put an item into your (first) vehicle"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UMXDriveSubsystem* S = SubC(W);
		if (!S || A.Num() < 1) return;
		const FString Me = S->LocalPlayerId();
		AMXDriveVehicle* V = (A.Num() > 2 && A[2] != TEXT("-")) ? S->FindVehicle(A[2]) : OwnTruck(S, Me);
		FMXCargoItem I;
		I.ItemId = FName(*A[0]);
		I.Slots = A.Num() > 1 ? FCString::Atoi(*A[1]) : 1;
		I.InstanceId = A.Num() > 3 ? A[3] : FGuid::NewGuid().ToString();
		const EMXCargoResult R = V ? S->CargoAdd(Me, V->VehicleId, I) : EMXCargoResult::NoVehicle;
		UE_LOG(LogTemp, Warning, TEXT("MXDrive.CargoAdd %s %d: %s | %s"), *A[0], I.Slots, MXCargoResultText(R), V ? *S->CargoText(V) : TEXT(""));
	}));
FAutoConsoleCommandWithWorldAndArgs CmdLimits(TEXT("MXDrive.Limits"), TEXT("MXDrive.Limits 0|1: enforce DRIVE's swap / home-loading rules (until PRODUCTION's MXLimits is read; default 0)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UMXDriveSubsystem* S = SubC(W)) { if (A.Num()) S->bLimitsLocal = FCString::Atoi(*A[0]) != 0; UE_LOG(LogTemp, Warning, TEXT("MXDrive.Limits %d"), S->LimitsOn() ? 1 : 0); }
	}));
FAutoConsoleCommandWithWorldAndArgs CmdCargoList(TEXT("MXDrive.CargoList"), TEXT("List what rides in your vehicles"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UMXDriveSubsystem* S = SubC(W))
			for (const FString& Id : S->VehiclesOf(S->LocalPlayerId()))
				if (AMXDriveVehicle* V = S->FindVehicle(Id)) UE_LOG(LogTemp, Warning, TEXT("MXDrive.Cargo %s: %s"), *Id, *S->CargoText(V));
	}));
FAutoConsoleCommandWithWorldAndArgs CmdCargoClear(TEXT("MXDrive.CargoClear"), TEXT("Empty your vehicles' cargo"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UMXDriveSubsystem* S = SubC(W))
			for (const FString& Id : S->VehiclesOf(S->LocalPlayerId()))
				if (AMXDriveVehicle* V = S->FindVehicle(Id)) { V->CargoItems.Reset(); V->RefreshCargoVisual(); }
	}));
FAutoConsoleCommandWithWorldAndArgs CmdCargoSwap(TEXT("MXDrive.CargoSwapCheck"), TEXT("MXDrive.CargoSwapCheck [InstanceId|-] [X Y Z]: log whether the swap rule lets you change parts there (default: where you stand)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UMXDriveSubsystem* S = SubC(W);
		const APlayerController* P = W ? W->GetFirstPlayerController() : nullptr;
		const APawn* Pn = P ? P->GetPawn() : nullptr;
		if (!S || !Pn) return;
		const FVector At = A.Num() > 3 ? FVector(FCString::Atof(*A[1]), FCString::Atof(*A[2]), FCString::Atof(*A[3])) : Pn->GetActorLocation();
		const FString Id = (A.Num() && A[0] != TEXT("-")) ? A[0] : FString();
		UE_LOG(LogTemp, Warning, TEXT("MXDrive.CargoSwapCheck %s at %.0f %.0f: %s"), *Id, At.X, At.Y, S->CanSwapHere(S->LocalPlayerId(), At, Id) ? TEXT("allowed") : TEXT("refused"));
	}));
}
