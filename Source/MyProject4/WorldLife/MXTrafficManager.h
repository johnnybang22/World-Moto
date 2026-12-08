// MXTrafficManager.h - WORLD LIFE: the traffic. Spawned by UMXWorldLifeSubsystem on a map that has a lane graph
// (Content/WorldLife/<Map>_traffic.json). Keeps a ring of vehicles around the view (spawned out of sight between SpawnMinM and
// SpawnRadiusM, recycled past DespawnRadiusM), drives them along the lanes (speed limits, curve speeds, car following, right of way
// at the junctions, braking for the bike), parks some of them at the driveways / lots / paddocks and keeps parked cars at the lots
// near the view. All kinematic: one loop over N vehicles per frame plus one ground trace per vehicle every ~0.2 s.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXTrafficVehicle.h"
#include "../v2/MXBikeV2Component.h"   // FMXBikeContact (PHYSICS's OnBikeContact, 11-10)
#include "MXTrafficManager.generated.h"

class FMXTrafficGraph;
class UMXWorldLifeSubsystem;
class UCanvas;

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXTrafficManager : public AActor
{
	GENERATED_BODY()

public:
	AMXTrafficManager();
	void Init(UMXWorldLifeSubsystem* InOwner, FMXTrafficGraph* InGraph);
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	// read-outs (the HUD's debug line, the headless checks)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 NumDriving = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 NumParked = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 NumPooled = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 NumWaiting = 0;      // stopped for right of way / a leader
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 TargetDriving = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") float LaneKmNear = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 BikeHits = 0;         // bike / vehicle contacts (crashes if the switch is on)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 SpawnsTotal = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") float TickMs = 0.0f;         // this manager's last tick (game thread)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") bool bPlayerOnRoad = false;  // the bike within a lane's width of a lane
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") FString PlayerRoad;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") float PlayerSpeedKph = 0.0f;

	const TArray<AMXTrafficVehicle*>& GetVehicles() const { return Vehicles; }
	const TArray<FMXVehicleSpec>& GetSpecs() const { return Specs; }
	FMXTrafficGraph* GetGraph() const { return Graph; }
	FVector GetPlayerLocation() const { return PlayerLoc; }
	FVector GetPlayerVelocity() const { return PlayerVel; }
	int32 GetPlayerSeg() const { return PlayerSeg; }
	float GetPlayerS() const { return PlayerS; }
	// a vehicle of a spec kind spawned on the lane nearest P (the police use this); null = no lane / no spec
	AMXTrafficVehicle* SpawnAt(const FVector& P, FName Kind, float SpeedCmS);
	// a vehicle taken out of the traffic (back to the pool)
	void Recycle(AMXTrafficVehicle* V);
	// a vehicle's planned next segment picked (lanes: a random turn, straight preferred; turns: the departure piece)
	int32 ChooseNext(int32 SegId, int32 Seed) const;
	// the regular driving step for one vehicle (the police call it for their patrol state too): speed, position, pose
	void DriveOne(AMXTrafficVehicle* V, float Dt, float LimitScale, bool bIgnoreYield);
	// the vehicle closest ahead of V along its path within MaxAhead (cm): gap (bumper to bumper) and its speed; false = none
	bool FindLeader(const AMXTrafficVehicle* V, float MaxAhead, float& OutGap, float& OutSpeed) const;
	void DrawDebug(UCanvas* Canvas, float S) const;
	FString StatsLine() const;

private:
	void LoadSpecs();
	void BlockDriveSpots();
	// 11-10 PHYSICS contact handoff: the bike's OnBikeContact (PHYSICS decides the bike's side and crashes); we take the other body's share
	void BindBikeContacts();
	TWeakObjectPtr<class UMXBikeV2Component> BoundBike;
	TMap<TWeakObjectPtr<AActor>, float> ContactCd;
public:
	UFUNCTION() void OnBikeContact(const FMXBikeContact& Contact);
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 BikeContacts = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") int32 PedestrianHits = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Traffic") FString LastContact;
private:
	void UpdatePlayer(float Dt);
	void SpawnDespawn(float Dt);
	AMXTrafficVehicle* Acquire(int32 SpecIdx);
	int32 PickSpec(bool bForParking, int32 Seed) const;
	void PlaceOnLane(AMXTrafficVehicle* V, int32 SegId, float S, float Speed);
	void PlaceParked(AMXTrafficVehicle* V, int32 SpotIdx);
	void ApplyPose(AMXTrafficVehicle* V, const FVector& P, const FVector& Dir, float Dt, float DeltaS, float SteerDeg);
	bool YieldBlocked(const AMXTrafficVehicle* V, int32 TurnSeg, float DistToEnd) const;
	void TryPark(AMXTrafficVehicle* V);
	void TickParking(AMXTrafficVehicle* V, float Dt);
	void BuildPath(AMXTrafficVehicle* V, const FVector& A, const FVector& DA, const FVector& B, const FVector& DB) const;
	bool IsVisibleFrom(const FVector& P, const FVector& ViewLoc, const FVector& ViewDir, float NearCm) const;
	void CheckBikeHits();
	float GroundZAt(const FVector& P, float Fallback) const;

	UPROPERTY() TArray<AMXTrafficVehicle*> Vehicles;   // live: driving, parking, parked, police
	UPROPERTY() TArray<AMXTrafficVehicle*> Pool;
	UPROPERTY() TArray<FMXVehicleSpec> Specs;
	TWeakObjectPtr<UMXWorldLifeSubsystem> Owner;
	FMXTrafficGraph* Graph = nullptr;
	// per-frame occupancy: segment -> the vehicles on it (sorted by S), rebuilt each tick
	TMap<int32, TArray<AMXTrafficVehicle*>> Occupancy;
	float SpawnT = 0.0f;
	float TimeS = 0.0f;
	FRandomStream Rand;
	// the player (the bike): location, velocity by finite difference, its lane
	FVector PlayerLoc = FVector::ZeroVector, PlayerPrevLoc = FVector::ZeroVector, PlayerVel = FVector::ZeroVector;
	int32 PlayerSeg = INDEX_NONE;
	float PlayerS = 0.0f, PlayerLaneDist = 1e9f;
	bool bPlayerValid = false;
	// 11-10: the people on foot (crowd characters: civilians, officers) this tick - drivers brake for them like for the bike
	TArray<FVector> PeopleLoc, PeopleVel;
	float BikeHitCooldown = 0.0f;
	bool bSolidApplied = true;
	// the view (what spawns must stay out of)
	FVector ViewLoc = FVector::ZeroVector, ViewDir = FVector::ForwardVector;
	TArray<int32> NearSegs;   // lane pieces within the spawn radius (refreshed with the spawn tick)
	float LaneLenNear = 0.0f;
};
