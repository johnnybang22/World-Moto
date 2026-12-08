// MXDoorSubsystem.cpp - openable doors, see the header.
#include "MXDoorSubsystem.h"
#include "../v2/MXOnFootCharacter.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UObjectIterator.h"

static TAutoConsoleVariable<int32> CVarMXDoors(TEXT("mx.Doors"), 1,
	TEXT("1 (default): door leaves in the town and home base open on foot (D-pad Left / E). 0: they stay shut (the old game)."));

// leaf meshes, all pivoted on the hinge (Door_01: the leaf runs along -Y from the origin; store-front leaves along +-Y; the outhouse +X)
static bool IsDoorLeaf(const UStaticMesh* M)
{
	if (!M) return false;
	const FString N = M->GetName();
	return N == TEXT("Door_01") || N == TEXT("Outhouse_Door") || N.StartsWith(TEXT("store_front_door_a_")) || N.StartsWith(TEXT("store_front_door_b_"));
}

static FTransform Swung(const FTransform& Closed, float Deg)
{
	FTransform T = Closed;
	T.SetRotation(Closed.GetRotation() * FQuat(FVector::UpVector, FMath::DegreesToRadians(Deg)));
	return T;
}

bool UMXDoorSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) return false;
	const UWorld* W = Cast<UWorld>(Outer);
	return W && (W->WorldType == EWorldType::Game || W->WorldType == EWorldType::PIE);
}

TStatId UMXDoorSubsystem::GetStatId() const { RETURN_QUICK_DECLARE_CYCLE_STAT(UMXDoorSubsystem, STATGROUP_Tickables); }

void UMXDoorSubsystem::Rescan()
{
	const UWorld* W = GetWorld();
	// forget doors whose holder went away (a sub-level streamed out); pick up holders that streamed in
	Doors.RemoveAll([](const FMXDoor& D) { return !D.Comp.IsValid(); });
	for (auto It = Seen.CreateIterator(); It; ++It) if (!It->IsValid()) It.RemoveCurrent();
	for (TObjectIterator<UInstancedStaticMeshComponent> It; It; ++It) {
		UInstancedStaticMeshComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || Seen.Contains(C)) continue;
		const UStaticMesh* M = C->GetStaticMesh();
		if (!IsDoorLeaf(M)) continue;
		Seen.Add(C);
		const FVector Leaf = M->GetBoundingBox().GetCenter();
		for (int32 i = 0; i < C->GetInstanceCount(); ++i) {
			FMXDoor D;
			D.Comp = C; D.Index = i; D.LeafLocal = Leaf;
			C->GetInstanceTransform(i, D.Closed, true);
			Doors.Add(D);
		}
	}
}

void UMXDoorSubsystem::Apply(FMXDoor& D)
{
	if (UInstancedStaticMeshComponent* C = D.Comp.Get())
		C->UpdateInstanceTransform(D.Index, Swung(D.Closed, D.Angle), true, true, true);
}

bool UMXDoorSubsystem::ToggleNearest(const FVector& At, float MaxDist, const FVector& From, bool b2D)
{
	FMXDoor* Best = nullptr; float BestD = MaxDist;
	for (FMXDoor& D : Doors) {
		const float d = b2D ? FVector::Dist2D(D.Centre(), At) : FVector::Dist(D.Centre(), At);
		if (d < BestD) { BestD = d; Best = &D; }
	}
	if (!Best) return false;
	if (Best->Target != 0.0f) { Best->Target = 0.0f; return true; }
	// open away from the player: of the two ways, the one that takes the leaf farther from him
	const FVector A = Swung(Best->Closed, OpenDeg).TransformPosition(Best->LeafLocal);
	const FVector B = Swung(Best->Closed, -OpenDeg).TransformPosition(Best->LeafLocal);
	Best->Target = FVector::DistSquared2D(A, From) >= FVector::DistSquared2D(B, From) ? OpenDeg : -OpenDeg;
	return true;
}

void UMXDoorSubsystem::Tick(float Dt)
{
	Super::Tick(Dt);
	RescanT -= Dt;
	if (RescanT <= 0.0f) { Rescan(); RescanT = 3.0f; }
	const bool bOn = CVarMXDoors.GetValueOnGameThread() != 0;

	// swing (with the switch off every door goes back to shut)
	for (FMXDoor& D : Doors) {
		const float Tg = bOn ? D.Target : 0.0f;
		if (D.Angle == Tg) continue;
		D.Angle = FMath::FInterpConstantTo(D.Angle, Tg, Dt, SwingDegPerS);
		Apply(D);
	}
	if (!bOn) { bPrevUse = false; return; }

	// on foot: the nearest leaf in reach, roughly in front of the walker
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	AMXOnFootCharacter* Wk = PC ? Cast<AMXOnFootCharacter>(PC->GetPawn()) : nullptr;
	if (!Wk) { bPrevUse = false; return; }
	const FVector P = Wk->GetActorLocation();
	const FVector Fwd = Wk->GetActorForwardVector().GetSafeNormal2D();
	const FMXDoor* Best = nullptr; float BestD = ReachCm;
	for (const FMXDoor& D : Doors) {
		const FVector C = D.Centre();
		if (FMath::Abs(C.Z - P.Z) > 160.0f) continue;
		const FVector To = C - P;
		const float d = To.Size2D();
		if (d >= BestD) continue;
		if (d > 60.0f && FVector::DotProduct(To.GetSafeNormal2D(), Fwd) < 0.2f) continue;
		BestD = d; Best = &D;
	}
	const bool bUse = PC->IsInputKeyDown(EKeys::Gamepad_DPad_Left) || PC->IsInputKeyDown(EKeys::E);
	if (Best && !Wk->GetCharacterMovement()->IsFalling()) {
		Wk->bInteractTaken = true;   // the walker reads and clears it each frame: this press neither mounts nor shows the ride prompt
		if (GEngine) GEngine->AddOnScreenDebugMessage(uint64(0x4D58444F), 0.0f, FColor(255, 160, 20),
			Best->Target != 0.0f ? TEXT("D-pad Left / E: close door") : TEXT("D-pad Left / E: open door"));
		if (bUse && !bPrevUse) ToggleNearest(Best->Centre(), 1.0f, P);
	}
	bPrevUse = bUse;
}

FString UMXDoorSubsystem::Status() const
{
	int32 Open = 0; TSet<const UInstancedStaticMeshComponent*> Comps;
	for (const FMXDoor& D : Doors) { if (D.Target != 0.0f || D.Angle != 0.0f) ++Open; Comps.Add(D.Comp.Get()); }
	return FString::Printf(TEXT("MXDoor: %d doors in %d holders, %d open or moving, mx.Doors %d"), Doors.Num(), Comps.Num(), Open,
		CVarMXDoors.GetValueOnGameThread());
}

static FAutoConsoleCommandWithWorldAndArgs CmdMXDoorToggle(TEXT("MXDoor.Toggle"),
	TEXT("MXDoor.Toggle [x y]: open / close the door nearest world metres (x east, y north), or the one nearest the player"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		UMXDoorSubsystem* S = W ? W->GetSubsystem<UMXDoorSubsystem>() : nullptr;
		if (!S) return;
		const APlayerController* PC = W->GetFirstPlayerController();
		const FVector From = PC && PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector::ZeroVector;
		const bool bAt = Args.Num() >= 2;
		const FVector At = bAt ? FVector(FCString::Atof(*Args[0]) * 100.0f, -FCString::Atof(*Args[1]) * 100.0f, 0.0f) : From;
		const bool bOk = S->ToggleNearest(At, 1.0e9f, From, bAt);
		UE_LOG(LogTemp, Warning, TEXT("MXDoor.Toggle %s -> %s | %s"), *At.ToString(), bOk ? TEXT("ok") : TEXT("no door"), *S->Status());
	}));

static FAutoConsoleCommandWithWorld CmdMXDoorStatus(TEXT("MXDoor.Status"), TEXT("Door count and how many are open"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		if (UMXDoorSubsystem* S = W ? W->GetSubsystem<UMXDoorSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("%s"), *S->Status());
	}));
