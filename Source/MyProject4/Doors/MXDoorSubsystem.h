// MXDoorSubsystem.h - openable doors (ROADS/TOWN, 2026-11-10). Every door leaf already placed as an instance in the town and home base
// (RuralCabin Door_01 in Kit_Town_Instances / Kit_Home_Instances; also any outhouse or split store-front leaf) swings open on foot:
//   walk up to a door (within ~1.8 m, facing it)   "D-pad Left / E: open door"; press: it swings ~95 deg away from you in ~0.5 s
//   press again                                   it closes
// The leaf meshes are pivoted on their hinge, so a swing is a turn of the instance about its own origin (UpdateInstanceTransform,
// the collision moves with it). Nothing is saved: doors start shut on every load. While a door is in reach the subsystem takes the
// walker's interact button (AMXOnFootCharacter::bInteractTaken, like DRIVE), so the press does not also mount the bike.
// Switch: console mx.Doors 1 (default) / 0 = doors stay shut (the old game). Console: MXDoor.Toggle [x y] (world metres, x east,
// y north; no args = the door nearest the player), MXDoor.Status.
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MXDoorSubsystem.generated.h"

class UInstancedStaticMeshComponent;

USTRUCT()
struct FMXDoor
{
	GENERATED_BODY()
	TWeakObjectPtr<UInstancedStaticMeshComponent> Comp;
	int32 Index = 0;
	FTransform Closed;                          // world transform when shut
	FVector LeafLocal = FVector::ZeroVector;    // the leaf's centre in the mesh's own space (the origin is the hinge)
	float Angle = 0.0f;                         // now, degrees
	float Target = 0.0f;                        // 0 = shut, +-OpenDeg = open
	FVector Centre() const { return Closed.TransformPosition(LeafLocal); }   // world, leaf centre when shut
};

UCLASS()
class MYPROJECT4_API UMXDoorSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return false; }

	// open the door nearest At (away from From) or close it if it is open; b2D compares positions without height
	bool ToggleNearest(const FVector& At, float MaxDistCm, const FVector& From, bool b2D = false);
	FString Status() const;

	float ReachCm = 180.0f;       // the leaf's centre within this of the walker
	float OpenDeg = 95.0f;
	float SwingDegPerS = 190.0f;

private:
	void Rescan();
	void Apply(FMXDoor& D);
	TArray<FMXDoor> Doors;
	TSet<TWeakObjectPtr<UInstancedStaticMeshComponent>> Seen;
	float RescanT = 0.0f;
	bool bPrevUse = false;
};
