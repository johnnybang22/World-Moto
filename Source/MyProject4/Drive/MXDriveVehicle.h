// MXDriveVehicle.h - a drivable pickup / van (DRIVE job, 2026-11-08; Johnny: "can you add drivable vehicles where you can load you bike in
// your truck or van and drive it around").
//
// Its own small vehicle model (no Chaos Vehicles plugin, no skeletal mesh or physics asset): one rigid body integrated at 120 Hz, four
// suspension rays (spring + bump / rebound damper + bump stop + anti-roll), tyres with a slip-angle curve inside a friction circle, an
// engine torque curve through an automatic gearbox, brakes, a handbrake that locks and loosens the rear, aero drag and rolling resistance.
// Walls, buildings and other cars stop it through a sweep of the root box. Parked, it sleeps (no tick at all) until the player gets in or
// the subsystem wakes it to settle on the ground.
//
// Driving controls (polled from the player controller, like the rest of MX Apex): RT / W throttle, LT / S brake (held at a stop = reverse),
// left stick / A D steer, A / Space handbrake, R3 / C chase <-> cab camera, right stick / mouse look around, D-pad Left / E get out
// (UMXDriveSubsystem). The pause menu stays the bike pawn's (the walker stays possessed while driving; RidePawnOf finds the bike).
// Bodies: Johnny's Vehicle Variety Pack Vol 2 (WORLD LIFE's cut, Content/Drive from Tools/drive/ue/d03_build_bodies.py). Specs:
// Data/Drive/drive.json. All body-frame numbers are cm, x forward, y right, z up, ground at z 0 (the meshes' own frame).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXDriveCargo.h"
#include "MXDriveVehicle.generated.h"

class UBoxComponent;
class UStaticMeshComponent;
class USpringArmComponent;
class UCameraComponent;
class UAudioComponent;
class USoundWaveProcedural;
class UMaterialInstanceDynamic;
class APlayerController;

struct FMXDriveHinge
{
	FString Mesh;
	FVector Hinge = FVector::ZeroVector;   // a point on the axis (body frame)
	FVector Axis = FVector(0, 0, 1);
	float OpenDeg = 90.0f;
};

struct FMXDriveSpec
{
	FString Name, Label, Body, Wheel, WheelRear, PaintParam;
	TArray<int32> PaintSlots;              // body slots that take PaintParam (the pack's own paint)
	int32 PlainPaintSlot = -1;             // our DrivePaint slot (M_Drive_Plain "Color")
	TArray<FLinearColor> Colors;
	float WheelRadius = 36.0f;
	TArray<FVector> Wheels;                // FL, FR, RL, RR: axle centres at rest (z = radius)
	TArray<FMXDriveHinge> Hinged;
	FBox Coll = FBox(FVector(-250, -90, 40), FVector(250, 90, 110));   // the root sweep box (body frame)
	FBox Cab = FBox(ForceInit);            // an extra blocking box (the cab above the bed), not swept
	float MassKg = 1800.0f;
	FVector Com = FVector(0, 0, 65);
	float TorqueNm = 330.0f, PeakRpm = 3200.0f, IdleRpm = 750.0f, RedlineRpm = 5200.0f, ReverseRatio = 3.4f, FinalDrive = 3.73f, Cylinders = 6.0f;
	TArray<float> Gears;
	bool bAwd = false;
	float SuspUpCm = 9.0f, SuspDownCm = 12.0f, SuspHz = 1.45f, SuspDamp = 0.38f, AntiRoll = 0.45f;
	float Grip = 1.0f, MaxSteerDeg = 36.0f, BrakeG = 0.85f, CdA = 0.95f;
	FVector Eye = FVector(-20, -38, 140);  // the cab camera
	FVector Door = FVector(20, -160, 0);   // where the walker stands to get in / is put when getting out (ground under it)
	FVector Seat = FVector(-20, -38, 80);  // where the hidden walker rides
	FVector Rear = FVector(-420, 0, 0);    // the bike is brought here (behind the bed / doors, on the ground)
	FVector Floor = FVector(-20, 0, 62);   // the load floor: x = where the bike's nose stops, y = its centre line, z = the floor
	float BedRearX = -245.0f;              // the floor's rear edge (the ramp's top)
	float ChaseDist = 720.0f, ChaseHeight = 230.0f;
	int32 CargoSlots = 8;                  // the cargo room in slots (UMXDriveSubsystem's cargo API); json "cargo"
};

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXDriveVehicle : public AActor
{
	GENERATED_BODY()

public:
	AMXDriveVehicle();
	virtual void Tick(float DeltaTime) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	void Configure(const FMXDriveSpec& InSpec, int32 ColorIndex);
	const FMXDriveSpec& GetSpec() const { return Spec; }

	// the driver: input from PC, the view on this vehicle's cameras (the subsystem hands the view over)
	void StartDriving(APlayerController* PC);
	void StopDriving();
	bool IsDriven() const { return bDriven; }
	void Wake();                                   // simulate again (parked, it sleeps)
	bool IsAsleep() const { return bAsleep; }
	bool bNeedsSettle = false;                     // asleep because there was no ground under it yet

	// body frame <-> world
	FTransform BodyTransform() const;
	FVector BodyToWorld(const FVector& B) const { return BodyTransform().TransformPosition(B); }

	// load sequence pieces (the subsystem runs the sequence)
	void SetHingesOpen(float Alpha01);
	void SetRamp(bool bShow, const FVector& TopBody, const FVector& FootWorld);
	void IgnoreWhileMoving(AActor* A, bool bIgnore);
	float GetSpeedKmh() const { return SpeedKmh; }

	UPROPERTY(VisibleAnywhere, Category="MXDrive") UBoxComponent* Root;
	UPROPERTY(VisibleAnywhere, Category="MXDrive") UBoxComponent* CabBox;
	UPROPERTY(VisibleAnywhere, Category="MXDrive") UStaticMeshComponent* Body;
	UPROPERTY(VisibleAnywhere, Category="MXDrive") UStaticMeshComponent* Ramp;
	UPROPERTY(VisibleAnywhere, Category="MXDrive") USpringArmComponent* Arm;
	UPROPERTY(VisibleAnywhere, Category="MXDrive") UCameraComponent* ChaseCam;
	UPROPERTY(VisibleAnywhere, Category="MXDrive") UCameraComponent* CabCam;
	UPROPERTY(Transient) TArray<UStaticMeshComponent*> WheelMeshes;
	UPROPERTY(Transient) TArray<UStaticMeshComponent*> HingeMeshes;
	UPROPERTY(Transient) UAudioComponent* EngineAudio = nullptr;
	UPROPERTY(Transient) USoundWaveProcedural* EngineWave = nullptr;

	// read-outs (the HUD line, the checks)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") float SpeedKmh = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") float Rpm = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") int32 Gear = 1;   // -1 reverse
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") int32 WheelsOnGround = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") bool bCabView = false;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") FString VehicleName;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") float LastTickMs = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") FString RadioNow;   // the station while driven (UMXDriveSubsystem)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") bool bCargo = false; // a delivery crate in the bed / box (MXDeliveryJobs)
	UPROPERTY(VisibleAnywhere, Category="MXDrive") UStaticMeshComponent* Cargo;
	void SetCargo(bool bOn);
	// cargo owned by a player (MXDriveCargo.h): set by the subsystem; PRODUCTION's inventory reads it as Where = "Vehicle:<VehicleId>"
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") FString VehicleId;   // stable: "<Map>:<spot index>", "spawn:N" for console spawns
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") FString OwnerId;   // the player id whose cargo / swap rule counts ("" = nobody yet: the first to get in claims it)
	bool bHomeTruck = false;      // a home-apron spot: the local player's (the private-home model owns it per player state)
	TArray<FMXCargoItem> CargoItems;
	void RefreshCargoVisual();    // the crate shows while there is a delivery crate or any cargo
	// inputs: the pad / keys when driven, or a script (bScriptInput: the checks drive through these)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") bool bScriptInput = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") float InThrottle = 0.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") float InBrake = 0.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") float InSteer = 0.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") bool bInHandbrake = false;
	UFUNCTION(BlueprintCallable, Category="MXDrive") void SetCabView(bool bCab);

private:
	struct FWheelState { float S = 0.0f; bool bHit = false; float Vx = 0.0f; float Angle = 0.0f; float Fz = 0.0f; };
	void ReadInput(float Dt);
	void Step(float H);
	void MoveBody(float Dt);
	void UpdateVisuals(float Dt);
	void UpdateCamera(float Dt);
	void UpdateEngine(float Dt);
	void UpdateAudio();
	float EngineTorque(float R) const;
	bool MenuOpen() const;

	FMXDriveSpec Spec;
	FVector Bc = FVector::ZeroVector;       // the root box centre (body frame)
	// rigid body: the centre of mass, world cm; velocity cm/s; angular velocity rad/s (world)
	FVector P = FVector::ZeroVector, V = FVector::ZeroVector, W = FVector::ZeroVector;
	FQuat Q = FQuat::Identity;
	FVector Inertia = FVector(1, 1, 1);     // body frame, kg cm^2
	float Acc = 0.0f;
	FWheelState Wh[4];
	float SteerDeg = 0.0f, Throttle = 0.0f, Brake = 0.0f, ShiftT = 0.0f;
	bool bHandbrake = false, bReverse = false;
	bool bDriven = false, bAsleep = false, bWaitGround = false;
	float StillT = 0.0f, StuckT = 0.0f;
	void Recover();
	TWeakObjectPtr<APlayerController> Driver;
	TArray<TWeakObjectPtr<AActor>> Ignored;
	// camera
	float LookYaw = 0.0f, LookPitch = 0.0f, ChaseYaw = 0.0f, LookIdleT = 0.0f;
	bool bPrevCamBtn = true;
	// engine sound (synthesised)
	double EnginePhase = 0.0;
	float EngLP = 0.0f, EngLP2 = 0.0f, EngAmp = 0.0f, EngRpmSm = 800.0f, EngLoad = 0.0f;
	uint32 Rng = 0x9E3779B9u;
	TArray<UMaterialInstanceDynamic*> PaintMIDs;
};
