// MXDriveSubsystem.h - drivable trucks and vans (DRIVE job, 2026-11-08). Spawns the parked vehicles of Data/Drive/drive.json for the
// map (the home base apron and the track paddocks), and runs what the player does with them on foot:
//   D-pad Left / E at the driver door      get in (the walker hides in the seat, stays possessed; the view goes to the vehicle)
//   D-pad Left / E while driving (slow)    get out at the driver door
//   D-pad Left / E at the back, bike near  load the bike: the tailgate / doors open, a ramp, the bike rolls up into the bed / box and is
//                                          strapped there (attached; its sim stays paused - it is already parked while you walk)
//   D-pad Left / E at a loaded one's back  unload it: down the ramp, turned round behind the vehicle, the sim reset there; ride off as usual
// One interact button (PRODUCTION's controls table): whichever of door / back / bike is nearest wins; Y / F also loads / unloads.
// Switch: console mx.Drive 1 (default) / 0 = none spawned (the old game). Console: MXDrive.Spawn [pickup|van], MXDrive.Enter, MXDrive.Exit,
// MXDrive.Load, MXDrive.Unload, MXDrive.Status. Actor tags for WORLD LIFE's police: the walker carries "MXDriveDriving" while driving,
// the bike pawn "MXDriveLoaded" while it rides in a vehicle, every vehicle "MXDriveVehicle".
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MXDriveVehicle.h"
#include "MXDriveCargo.h"
#include "MXDriveSubsystem.generated.h"

class AMXOnFootCharacter;
class UMXDriveRadio;
class APlayerController;

UCLASS()
class MYPROJECT4_API UMXDriveSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return false; }

	// what the console commands and the checks call
	AMXDriveVehicle* SpawnNearPlayer(const FString& Kind);
	bool EnterNearest(bool bAnyDistance);
	bool ExitVehicle(bool bForce = false);   // refused above 12 km/h unless forced (a teleport, the switch going off)
	bool LoadNearest(bool bAnyDistance);
	bool UnloadNearest(bool bAnyDistance);
	FString StatusLine() const;

	// the WORLD page's "Drivable trucks" row (CAMERA + MAP's framework, key Drive.bDrivable); console mx.Drive 0 also turns it off
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") bool bDrivable = true;

	// the car radio (MXDriveRadio.h): WORLD rows "Car radio" / "Radio volume" / "Your music folder" (keys Drive.<prop>)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") bool bCarRadio = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") float RadioVolume = 0.7f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXDrive") FString MusicFolderInfo;   // read-out: "F:/MXApex/Music (23 songs)"
	FString MusicFolder = TEXT("F:/MXApex/Music");   // GameUserSettings.ini [MXApex.Drive] MusicFolder; console MXDrive.MusicFolder <path>
	void SetMusicFolder(const FString& Folder);
	UPROPERTY(Transient) UMXDriveRadio* Radio = nullptr;
	void RadioNext();
	void RadioTrack(int32 Dir);
	// delivery jobs (MXDeliveryJobs.h): WORLD row "Delivery jobs"
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") bool bDeliveryJobs = true;
	// the glowing ring + light column + off-screen arrow at a job's pick-up / drop-off (MXJobMarker.h): WORLD row "Delivery markers"; OFF = waypoint + text line only
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXDrive") bool bJobMarkers = true;

	// ---- cargo (MXDriveCargo.h; DRIVE 2026-11-12). Johnny: "items will be acquired and be brought along in the vehicles or you have to go home to
	// change". Server-authoritative, keyed by player id (a string: the profile's GUID). The truck's list is the truth for Where = "Vehicle:<id>".
	static TFunction<FString(const APlayerController*)> PlayerIdProvider;   // PRODUCTION sets: the profile's PlayerId (default "P<player state id>")
	// Johnny 2026-11-12: "I dont want to be limited during tests": the swap rule and the home-only loading are enforced only while PRODUCTION's
	// Limits switch (MXLimits, default 0) is ON. LimitsProvider reads it (PRODUCTION sets it from their header); until then the local flag, default OFF
	// (console MXDrive.Limits 0|1). Cargo, ownership and the crate work either way.
	static TFunction<bool()> LimitsProvider;
	bool bLimitsLocal = false;
	bool LimitsOn() const { return LimitsProvider ? LimitsProvider() : bLimitsLocal; }
	static TFunction<bool(const FString&, const FVector&)> HomeZoneTest;     // PRODUCTION's AMXPrivateZone (default: 60 m of the home apron)
	FString LocalPlayerId() const;
	bool IsServer() const;
	bool InHomeZone(const FString& PlayerId, const FVector& At) const;
	AMXDriveVehicle* FindVehicle(const FString& VehicleId) const;
	TArray<FString> VehiclesOf(const FString& PlayerId) const;
	int32 CargoCapacity(const FString& VehicleId) const;
	int32 CargoUsed(const FString& VehicleId) const;
	const TArray<FMXCargoItem>* CargoOf(const FString& VehicleId) const;
	FString WhereOf(const FString& InstanceId) const;                       // "Vehicle:<id>" or ""
	EMXCargoResult CargoAdd(const FString& PlayerId, const FString& VehicleId, const FMXCargoItem& Item);   // owner + room only
	EMXCargoResult CargoRemove(const FString& PlayerId, const FString& VehicleId, const FString& InstanceId, FMXCargoItem* Out = nullptr);
	EMXCargoResult CargoLoadAtHome(const FString& PlayerId, const FString& VehicleId, const FMXCargoItem& Item, const FVector& PlayerAt);
	EMXCargoResult CargoUnloadAtHome(const FString& PlayerId, const FString& VehicleId, const FString& InstanceId, const FVector& PlayerAt, FMXCargoItem* Out = nullptr);
	FString CargoBuy(const FString& PlayerId, const FVector& ShopAt, const FMXCargoItem& Item, float RadiusCm = 3000.0f);   // vehicle id, or "" (deliver home)
	bool CanSwapHere(const FString& PlayerId, const FVector& At, const FString& InstanceId = FString()) const;   // the swap rule
	TArray<TPair<FString, TArray<FMXCargoItem>>> CargoSnapshot(const FString& PlayerId) const;               // for the profile save
	void CargoRestore(const FString& VehicleId, const TArray<FMXCargoItem>& Items);                         // at profile load
	FString CargoText(const AMXDriveVehicle* V) const;
	FMXCargoChanged OnCargoChanged;   // (PlayerId, VehicleId): refresh a screen / save
	FMXCargoOpen OnCargoOpen;         // the interact button at a vehicle's passenger-side cargo point: PRODUCTION's cargo screen binds here
	float HomeRadiusCm = 6000.0f;

	UPROPERTY(Transient) TArray<AMXDriveVehicle*> Vehicles;
	UPROPERTY(Transient) AMXDriveVehicle* Driving = nullptr;      // the one the player drives
	UPROPERTY(Transient) AMXDriveVehicle* Carrier = nullptr;      // the one the bike rides in (or is being loaded into / out of)

	float DoorRadiusCm = 170.0f;    // get in within this of the door point
	float BackRadiusCm = 300.0f;    // load / unload within this of the back point
	float BikeReachCm = 450.0f;     // the bike must be within this of the back point to load it

private:
	struct FSeq
	{
		bool bActive = false, bUnload = false;
		float T = 0.0f;
		int32 Phase = 0;            // 0 doors open, 1 to the ramp foot, 2 along the ramp, 3 doors shut (load) / turn away (unload)
		FTransform Start;           // the bike's world transform when it began
		float FrontExt = 100.0f, RearExt = 100.0f, Lift = 50.0f;   // the bike: nose / tail from its origin (cm), its origin above the ground
		float X0 = 0.0f, X1 = 0.0f; // body-frame x of the bike's origin at the ramp foot / in the slot
		float FootX = 0.0f, GroundZ = 0.0f;   // body frame: the ramp's foot, the ground there
		FTransform End;             // unload: where the bike ends (world)
	};

	bool LoadSpecs();
	void SpawnParked();
	AMXDriveVehicle* SpawnVehicle(const FString& Kind, const FTransform& At, int32 Color);
	APlayerController* PC() const;
	AMXOnFootCharacter* Walker() const;
	APawn* BikePawn() const;
	void TickOnFoot(float Dt, AMXOnFootCharacter* Wk);
	void TickDriving(float Dt);
	void TickSeq(float Dt);
	void StartSeq(AMXDriveVehicle* V, bool bUnload);
	FTransform SlotPose(AMXDriveVehicle* V, float X) const;   // the bike's world pose with its origin at body-frame x along the load line
	float ProfileZ(float X) const;                            // the load line's height (ground -> ramp -> floor) at body-frame x
	void ApplyMountBlock(AMXOnFootCharacter* Wk, bool bBlock);
	AMXDriveVehicle* NearestDoor(const FVector& At, float& OutDist) const;
	AMXDriveVehicle* NearestBack(const FVector& At, float& OutDist) const;
	bool BikeTeleporting() const;

	TArray<FMXDriveSpec> Specs;
	FString JsonText;
	bool bSpawned = false, bTriedSpecs = false;
	float WakeT = 0.0f;
	bool bPrevEnter = true, bPrevLoad = true;
	float SavedMountRadius = -1.0f;
	float LoadedLift = -1.0f, LoadedFront = -1.0f, LoadedRear = -1.0f;   // the bike as measured when it was loaded (the unload reuses it)
	float BlockedMsgT = 0.0f;
	TArray<FVector> HomePoints;                                  // the home-apron spots (the default home zone)
	TMap<FString, TArray<FMXCargoItem>> PendingCargo;            // restored cargo of vehicles that have not spawned yet
	void ApplyPendingCargo(AMXDriveVehicle* V);
	FVector CargoPoint(const AMXDriveVehicle* V) const;          // the passenger-side point by the bed where the walker opens the cargo
	AMXDriveVehicle* NearestCargo(const FVector& At, const FString& PlayerId, float& OutDist) const;
	void OpenCargo(AMXDriveVehicle* V);
	float RadioMsgT = 0.0f;             // the station name shows bright this long after a change
	bool bPrevRadio = true, bPrevTrackN = true, bPrevTrackP = true;           // "no room behind" shows this long           // the bike's origin over the ground when it was loaded (its unload uses it)
	TWeakObjectPtr<AMXOnFootCharacter> BlockedWalker;
	TArray<TWeakObjectPtr<UActorComponent>> PausedWalkerComps;   // the walker's components whose tick we stopped while he drives
	FSeq Seq;
};
