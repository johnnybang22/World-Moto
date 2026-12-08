// MXWorldLifeSubsystem.h - WORLD LIFE (Tools/handoff/BOARD.md): traffic on the roads, civilians in town and at the tracks, police that
// chase the bike. One world subsystem per game world; on a map that has Content/WorldLife/<Map>_traffic.json it spawns the managers.
// Every feature ships ON with a switch here (the settings menu's WORLD page binds these through CAMERA + MAP's EMXSettingTarget::WorldLife;
// the console has MXLife.* too). Code: Source/MyProject4/WorldLife; content: Content/WorldLife; the sub-level MXWorld_Life holds the
// static dressing (parked vehicles at the lots that are never driven, crowd anchors).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MXTrafficGraph.h"   // full type for TUniquePtr<FMXTrafficGraph> Graph: UHT's generated ctor/dtor (and every TU that includes this header) must see it (C4150 otherwise). Plain C++, CoreMinimal only: no include cycle.
#include "MXWorldLifeSubsystem.generated.h"

class AMXTrafficManager;
class AMXCrowdManager;
class AMXPoliceManager;
class AMXRockManager;
class AMXWildlifeManager;
class AHUD;
class UCanvas;
class AMXTrafficVehicle;

// what the player is on right now (the police rules: only a dirt bike / supermoto on the road is an offence by itself)
UENUM(BlueprintType)
enum class EMXPlayerMode : uint8 { None, Motorbike, Bicycle, Board, OnFoot, Driving };

// a crime the police may hear about (AMXPoliceManager reads the recent ones): where, how bad (0..1, heat), what, when (world seconds)
struct FMXCrime { FVector Where = FVector::ZeroVector; float Severity = 0.0f; FName Kind; double Time = 0.0; };

UCLASS()
class MYPROJECT4_API UMXWorldLifeSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	// ---- TRAFFIC ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bTraffic = true;              // cars and trucks on the roads
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") float TrafficDensity = 4.0f;        // driving cars per km of lane near the view
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") int32 TrafficMaxVehicles = 22;      // driving cars at once (cost cap)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") float TrafficRadiusM = 320.0f;      // spawn ring radius (recycled past 1.25x = 400 m, the budget's cull distance)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bParkedCars = true;           // cars parked at driveways, lots and paddocks
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") int32 ParkedMaxVehicles = 14;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bTrafficBrakesForBike = true; // drivers slow down and stop for the bike in their lane
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") float TrafficSpeedScale = 1.0f;     // every limit x this
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bCarsSolid = true;            // 11-08: land the bike on cars, stand and jump on them (box collision the bike's ground trace sees)
	// ---- CIVILIANS ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bCivilians = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") float CrowdDensity = 1.0f;          // people per spot / sidewalk length x this
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") int32 CrowdMaxWalkers = 40;         // walkers at once (cost cap)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bCivilianFights = true;       // 11-08: people near you are real characters: collision, ragdoll, hit back
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") int32 NpcMax = 8;                   // people promoted to characters at once (cost cap)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bResidents = true;            // 11-11 Johnny: named townspeople with a house and a day on the clock
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bNameTags = true;             // their names over their heads when you are close
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bCivilianSolid = true;        // 11-11 Johnny: "npc collision same as the police": everyone within reach is a character, past NpcMax
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bWildlife = true;             // 11-12 Johnny: deer, coyotes, foxes, pigs, crows in open country; they run / fly from you
	// ---- POLICE ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bPolice = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") float PoliceAggression = 1.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bPoliceOnFoot = true;         // 11-08: officers get out and use batons when you are on foot or stopped
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bRocks = true;                // 11-10 Johnny: rocks to pick up and throw on foot (RIDER RIG's Attack(Throw))
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bRockAim = true;              // 11-11 Johnny: a crosshair while aiming, the rock arcs to what it is on
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bRocksAnywhere = true;        // the pick-up always finds one (OFF = only the rocks lying about)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bPoliceBeatBike = true;       // 11-10 Johnny: a crashed bike gets the batons, not the rider; no escaping while down
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bPoliceSolidCars = true;      // 11-11 Johnny: chasing units keep to the ground and apart (no stacking, no climbing buildings)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bOfficerModel = true;         // 11-09: Johnny's police officer model (SKM_MXOfficer); OFF = the grey mannequin
	// ---- DEBUG ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="MXv2|WorldLife") bool  bDebugDraw = false;           // counts on the HUD + lane lines near the view

	// read-outs
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|WorldLife") bool bGraphLoaded = false;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|WorldLife") FString GraphInfo;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|WorldLife") int32 WantedLevel = 0;   // 0 .. 5 (MXPolice)

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UMXWorldLifeSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickable() const override { return bGraphLoaded; }

	// AMXBikeV2HUD calls this with the menu closed (CAMERA + MAP's hook): the wanted stars and the police line, debug counts when on
	void DrawHUD(AHUD* HUD, UCanvas* Canvas);
	UFUNCTION(BlueprintPure, Category="MXv2|WorldLife") FString GetStatsText() const;
	AMXTrafficManager* GetTraffic() const { return Traffic; }
	AMXCrowdManager* GetCrowd() const { return Crowd; }
	AMXPoliceManager* GetPolice() const { return Police; }
	AMXRockManager* GetRocks() const { return Rocks; }
	AMXWildlifeManager* GetWildlife() const { return Wildlife; }
	FMXTrafficGraph* GetGraph() const { return Graph.Get(); }
	static UMXWorldLifeSubsystem* Get(const UWorld* World);

	// ---- 11-08 hooks ----
	UFUNCTION(BlueprintPure, Category="MXv2|WorldLife") EMXPlayerMode GetPlayerMode() const;
	// a crime the police may react to (the crowd, the traffic and the NPCs call it; Severity ~ heat: 0.5 = an assault, 0.4 = ramming a car)
	void ReportCrime(const FVector& Where, float Severity, FName Kind);
	const TArray<FMXCrime>& GetRecentCrimes() const { return Crimes; }
	// skitching (VEHICLES ROSTER): the car nearest WorldCm (within MaxDistCm) that can be held onto, and its nearest rear grab point
	UFUNCTION(BlueprintCallable, Category="MXv2|WorldLife") AMXTrafficVehicle* FindSkitchCar(const FVector& WorldCm, float MaxDistCm, FTransform& OutGrab) const;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|WorldLife") int32 CrimesReported = 0;

private:
	UPROPERTY(Transient) AMXTrafficManager* Traffic = nullptr;
	UPROPERTY(Transient) AMXCrowdManager* Crowd = nullptr;
	UPROPERTY(Transient) AMXPoliceManager* Police = nullptr;
	UPROPERTY(Transient) AMXRockManager* Rocks = nullptr;
	UPROPERTY(Transient) AMXWildlifeManager* Wildlife = nullptr;
	FString PeoplePath;
	FString AnimalsPath;
	TArray<FMXCrime> Crimes;   // the last 15 s
	TUniquePtr<FMXTrafficGraph> Graph;
	void LoadGraph(UWorld& World);
	void EnsureManagers();
};
