// MXTrafficVehicle.h - WORLD LIFE: one traffic vehicle (car, truck, police car / bike). A kinematic actor: a body mesh, four wheel meshes
// and a few light cards, moved along the lane graph by AMXTrafficManager (no Chaos vehicle: a few hundred bytes of state per car and one
// ground trace every few frames). The visual comes from a spec in Content/WorldLife/vehicles.json: the bodies and wheels are Johnny's
// "Vehicle Variety Pack Volume 2" cut into a body + a spinning wheel by Tools/worldlife/ue/v03_build_vehicles.py.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXTrafficVehicle.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class UBoxComponent;
class UPoseableMeshComponent;

USTRUCT()
struct FMXVehicleLightSpec
{
	GENERATED_BODY()
	FVector Pos = FVector::ZeroVector;     // local cm (x fwd, y right, z up), the card's centre
	FVector2D Size = FVector2D(20, 10);    // cm (width across the car, height)
	FName Kind = TEXT("tail");             // tail (dim, bright when braking) / head / bar_red / bar_blue (the police bar, flashing)
	bool bFacesBack = true;                // tail lights face -x, head lights +x
	float Yaw = 0.0f;                      // a vertical card turned about Z (90 = facing the side: the light bar's side cards)
};

USTRUCT()
struct FMXVehicleSpec
{
	GENERATED_BODY()
	FString Name;
	FName Kind = TEXT("car");          // car / truck / police / policebike
	FString BodyMesh;                  // object path
	FVector BodyScale = FVector(1, 1, 1);
	FVector BodyOffset = FVector::ZeroVector;
	FRotator BodyRotation = FRotator::ZeroRotator;
	FString WheelMesh;                 // the front-left wheel, its axle at the origin (right wheels: turned 180 deg)
	FString WheelMeshRear;             // empty = WheelMesh
	FVector WheelScale = FVector(1, 1, 1);
	FRotator WheelRotation = FRotator::ZeroRotator;   // applied so the wheel's axle is the local Y (the basic-shape cylinder needs one)
	float WheelRadius = 33.0f;         // cm
	TArray<FVector> Wheels;            // local positions (x fwd, y right, z up): FL, FR, RL, RR; the first two steer
	float Length = 450.0f;             // cm, nose to tail
	float Width = 185.0f;
	float Height = 150.0f;
	float MaxKmh = 120.0f;
	float Accel = 280.0f;              // cm/s^2
	float Weight = 1.0f;               // spawn weight
	TArray<FLinearColor> Colors;       // body paint choices
	FString ColorParam;                // the body material's paint parameter ("03c - Masked Colour" on the Variety Pack)
	int32 ColorSlot = 0;               // the body's material slot that gets the paint
	float ParkWeight = 1.0f;           // 0 = never parks
	TArray<FMXVehicleLightSpec> Lights;
	FString FarMesh;                   // the whole vehicle as one mesh (wheels baked in), shown past FarCm instead of body + wheels + lights
	TArray<FVector> BoxCentres;        // 11-08: collision boxes (local cm): the hull, the cabin / cargo box; empty = made from Length / Width / Height
	TArray<FVector> BoxExtents;
	float MassKg = 1500.0f;            // 11-10: PHYSICS's mass-correct contacts read it from the boxes' "MXMass:<kg>" tag ("mass" in the spec)
	bool bDriver = false;              // 11-09: a seated officer (Johnny's police model) at DriverSeat: the pelvis, local cm ("driver" in the spec)
	FVector DriverSeat = FVector::ZeroVector;
};

UENUM()
enum class EMXTrafficState : uint8
{
	Driving,
	PullingIn,   // off the lane onto a parking path
	Parked,
	PullingOut,  // reversing back to the lane
	Pursuit,     // police: chasing the player (MXPolice)
	Stopped      // police: given up / crashed, sits
};

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXTrafficVehicle : public AActor
{
	GENERATED_BODY()

public:
	AMXTrafficVehicle();

	void Configure(const FMXVehicleSpec& InSpec, int32 ColorIndex, int32 Seed);
	void SetPose(const FVector& Location, float YawDeg, float PitchDeg, float RollDeg);
	void UpdateWheels(float DeltaS, float SteerDeg);   // DeltaS = distance rolled this frame (cm, signed)
	void SetBraking(bool bOn);
	void SetLights(bool bOn);                          // head lights + reversing glow
	void SetSiren(bool bOn);
	void TickSiren(float TimeS);                       // the light bar's flash (only while bSiren)
	void SetActiveVisual(bool bOn);                    // pooled vehicles are hidden
	void SetDriverShown(bool bOn);                     // 11-09: the police manager hides the driver while the crew is out on foot
	// the far swap (performance budget: one mesh, ~4 draws, instead of body + 4 wheels + lights, ~12): the manager calls it by distance
	void SetFar(bool bInFar);
	bool IsFar() const { return bFar; }
	static constexpr float FarCm = 6000.0f;            // 60 m
	float UpdateAccum = 0.0f;                          // distance-tiered update: seconds not yet driven (the manager's tiers)
	// 11-08 collision: the boxes are WorldDynamic, tagged MXDynamicGround (the PHYSICS trace cache never stores them), and block the bike's
	// ground channel (WorldStatic) when bBikeGround: the bike lands on roofs, the walker stands and jumps on them
	void SetSolid(bool bBikeGround);
	void SetMoveVelocity(const FVector& VelCmS);       // the boxes' ComponentVelocity (a walker standing on the roof rides along)
	float GetRoofZ() const;                            // world z of the highest box top
	// 11-08 skitching hooks (VEHICLES ROSTER): two grab points on the rear bumper, the car's velocity, who holds on
	UFUNCTION(BlueprintCallable, Category="MXv2|Traffic") bool GetSkitchPoint(const FVector& NearWorldCm, FTransform& OutGrab) const;
	UFUNCTION(BlueprintPure, Category="MXv2|Traffic") FVector GetVehicleVelocity() const { return MoveVelocity; }
	UFUNCTION(BlueprintPure, Category="MXv2|Traffic") bool CanBeSkitched() const;
	UFUNCTION(BlueprintCallable, Category="MXv2|Traffic") void SetSkitcher(AActor* Rider);
	UFUNCTION(BlueprintCallable, Category="MXv2|Traffic") void ClearSkitcher();
	UFUNCTION(BlueprintPure, Category="MXv2|Traffic") AActor* GetSkitcher() const { return Skitcher.Get(); }
	float SkitchT = 0.0f;                              // seconds someone has been holding on (the driver's patience)
	// ground follow (AMXTrafficManager::ApplyPose): the traced target and the smoothed pose (a quick suspension settle)
	float TargetZ = 0.0f, TargetPitch = 0.0f, TargetRoll = 0.0f;
	bool bPoseInit = false;

	UPROPERTY(VisibleAnywhere, Category="MXv2|Traffic") USceneComponent* Root = nullptr;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Traffic") TArray<UBoxComponent*> Boxes;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Traffic") UStaticMeshComponent* Body = nullptr;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Traffic") UStaticMeshComponent* FarBody = nullptr;
	UPROPERTY(Transient) UMaterialInstanceDynamic* FarPaintMID = nullptr;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Traffic") TArray<UStaticMeshComponent*> WheelMeshes;
	UPROPERTY(Transient) TArray<UStaticMeshComponent*> LightCards;
	UPROPERTY(Transient) TArray<UMaterialInstanceDynamic*> LightMIDs;   // one per card, same order as Spec.Lights
	UPROPERTY(Transient) UMaterialInstanceDynamic* PaintMID = nullptr;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Traffic") UPoseableMeshComponent* Driver = nullptr;   // 11-09: posed once, no animation tick

	// ---- driver state (AMXTrafficManager owns the rules; kept here so the manager's loops stay flat) ----
	FMXVehicleSpec Spec;
	int32 SpecIndex = INDEX_NONE;
	EMXTrafficState State = EMXTrafficState::Driving;
	int32 Seg = INDEX_NONE;      // the segment it is on
	float S = 0.0f;              // arc length along it (cm)
	int32 NextSeg = INDEX_NONE;  // the segment it will take at the end
	float Speed = 0.0f;          // cm/s along the lane (negative while reversing)
	float SpeedFactor = 1.0f;    // this driver's share of the limit (0.9 .. 1.12)
	float Patience = 1.0f;       // seconds-ish scale for gaps
	float GroundZ = 0.0f;        // the last ground trace (cm), 0 = none yet
	float NextTraceT = 0.0f;
	float WaitT = 0.0f;          // time spent at a stop (yield) - lets a stuck car creep after a while
	bool bBraking = false;
	bool bLights = false;
	float Yaw = 0.0f, Pitch = 0.0f, Roll = 0.0f;
	float WheelAngle = 0.0f;
	float SteerDeg = 0.0f;
	// parking
	int32 Spot = INDEX_NONE;
	TArray<FVector> Path;        // PullingIn / PullingOut: the Bezier from the lane to the spot (world cm)
	TArray<float> PathCum;
	float PathS = 0.0f;
	float ParkedT = 0.0f;        // seconds left parked
	int32 LastSpotChecked = INDEX_NONE;
	// police
	float PursuitT = 0.0f;       // seconds in pursuit
	float LostT = 0.0f;          // seconds without sight of the player
	bool bSiren = false;
	int32 Seed = 0;

private:
	void SetLightLevel(int32 Index, float Intensity);
	FVector MoveVelocity = FVector::ZeroVector;
	TWeakObjectPtr<AActor> Skitcher;
	bool bFar = false;
	bool bDriverShown = true;
	void PoseDriver();
	TArray<float> LightLevels;
	bool bVisibleNow = true;
};
