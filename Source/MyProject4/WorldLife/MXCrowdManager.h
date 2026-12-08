// MXCrowdManager.h - WORLD LIFE: the civilians. Spawned by UMXWorldLifeSubsystem on a map with Content/WorldLife/<Map>_people.json
// (Tools/worldlife/t02_people_graph.py: the town sidewalks and building doors). Three kinds of people, all pooled skeletal mesh
// components on this one actor (no per-person actor, no character movement, no AI controller):
//   walkers     on the town sidewalks near the view, back and forth with pauses at doors
//   loiterers   standing at doors and in the track paddocks (the paddock parking spots)
//   spectators  behind each track's start gate and along its lap near the start (from the AMXTrackLayout actors at run time)
// Reactions to the bike: people within WatchRadius turn to watch it; anyone the bike is about to run into steps back out of its line.
// Cost: one animation (single node, ticks only when rendered, update-rate optimisations) and one transform per person per frame, a
// ground trace every ~0.4 s for walkers; drawn to 150 m.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXNpcCharacter.h"   // EMXNpcRole, the character pool
#include "MXCrowdManager.generated.h"

class USkeletalMeshComponent;
class USkeletalMesh;
class UAnimSequence;
class UMaterialInstanceDynamic;
class UMXWorldLifeSubsystem;
class FMXTrafficGraph;
class UCanvas;

UENUM()
enum class EMXCivKind : uint8 { Walker, Loiterer, Spectator, Resident };   // 11-11: + Resident (a named townsperson on their day plan)

USTRUCT()
struct FMXCivilian
{
	GENERATED_BODY()
	UPROPERTY() USkeletalMeshComponent* Mesh = nullptr;
	UPROPERTY() UMaterialInstanceDynamic* Paint = nullptr;
	EMXCivKind Kind = EMXCivKind::Loiterer;
	bool bActive = false;
	int32 Group = INDEX_NONE;    // spectators / loiterers: the spot group (a venue or a paddock) they belong to
	// walkers
	int32 Walk = INDEX_NONE;     // sidewalk polyline
	float S = 0.0f;              // arc length on it (cm)
	float Dir = 1.0f;            // +1 along, -1 back
	float Speed = 130.0f;        // cm/s
	float PauseT = 0.0f;         // seconds left standing
	float Side = 0.0f;           // lateral offset on the sidewalk (cm)
	// everyone
	FVector Home = FVector::ZeroVector;   // where it stands (loiterers / spectators) or the last walk point
	float HomeYaw = 0.0f;        // the yaw it faces when nothing is going on
	FVector Pos = FVector::ZeroVector;
	float Yaw = 0.0f;
	float GroundZ = 0.0f;
	float NextTraceT = 0.0f;
	float DodgeT = 0.0f;         // seconds left stepping back
	FVector DodgeDir = FVector::ZeroVector;
	float WatchT = 0.0f;         // seconds left watching the bike
	int32 Anim = 0;              // 0 idle, 1 walk, 2 old walk, 3 step back
	float Scale = 1.0f;
	float WalkAnimSpeed = 130.0f; // cm/s the walk clip shows at rate 1
	int32 WalkClip = 1;
	// 11-08: promoted to a real character (AMXNpcCharacter: collision, ragdoll, fights back) while near the player; the pooled mesh hides
	int32 Npc = INDEX_NONE;
	FLinearColor Tint = FLinearColor::White;
	bool bQuinn = false;
	// 11-11 residents: who it is (index into the residents data), the route it walks (S above = arc length on it, cm), +1 to the place / -1 home
	int32 Res = INDEX_NONE;
	int32 Route = INDEX_NONE;
	float RouteDir = 1.0f;
	int32 Plan = INDEX_NONE;     // which trip of its day
};

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXCrowdManager : public AActor
{
	GENERATED_BODY()

public:
	AMXCrowdManager();
	void Init(UMXWorldLifeSubsystem* InOwner, FMXTrafficGraph* InTrafficGraph, const FString& PeopleJson);
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumWalkers = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumLoiterers = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumSpectators = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumDodging = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumWatching = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumVenues = 0;      // track layouts seen
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 DodgesTotal = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") float TickMs = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") FString DataInfo;
	FString StatsLine() const;

	// 11-08: the character pool (civilians near the player, police officers on foot). Acquire returns null when the pool is full.
	AMXNpcCharacter* AcquireNpc(EMXNpcRole AsRole, const FVector& Where, float YawDeg, int32 Seed, const FLinearColor& Tint, bool bQuinn);
	void ReleaseNpc(AMXNpcCharacter* Npc);
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumNpcs = 0;        // characters active (civilians + officers)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumNpcAngry = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumNpcDown = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 Promotions = 0;
	UFUNCTION(BlueprintCallable, Category="MXv2|Crowd") TArray<AActor*> GetNpcActors() const;

	// 11-11 RESIDENTS (Johnny: "each Npc a name, their own house, does things"): Data/WorldLife/<Map>_residents.json (t03_residents.py from
	// ROADS/TOWN's houses / places / sidewalks): 2,000+ named people, 1-3 per house, each with a job, a temper and a day plan on PRODUCTION's
	// MXClock (home -> walk to work / a shop / a diner / the beach -> there a while -> walk home; home at night). Nobody is simulated far
	// away: every 0.5 s the clock says where each one is; those out and near the view appear there (walking their route or standing at
	// the place), walk on at their own pace and go indoors at their front door. Switches bResidents / bNameTags on UMXWorldLifeSubsystem.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumResidentsData = 0;   // people in the data
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumResidents = 0;       // shown now
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumResidentsWalking = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") int32 NumResidentsOut = 0;    // out of their house now (anywhere)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Crowd") FString ClockText;
	UFUNCTION(BlueprintCallable, Category="MXv2|Crowd") FString GetResidentName(const AActor* NpcOrNull, FVector Near) const;   // checks: who is there
	void DrawNames(UCanvas* Canvas, float S) const;

private:
	struct FWalkLine { TArray<FVector> Pts; TArray<float> Cum; float Length = 0.0f; FBox Bounds; };
	struct FDoor { FVector P; float Yaw; bool bShop; };
	struct FSpotGroup { FVector Centre; TArray<FTransform> Spots; bool bVenue = false; FString Name; bool bLive = false;
	                    TArray<int32> Order; int32 Want = 0; int32 Filled = 0; };   // filled a few people per spawn tick (no spike after a teleport)

	void LoadPeople(const FString& Path);
	void RefreshGroups();                 // venues from the layout actors + paddocks from the parking spots
	void SpawnDespawn();
	FMXCivilian* Acquire(EMXCivKind Kind, int32 Seed, int32 ForceMesh = -1);
	void Release(FMXCivilian& C);
	void Promote(int32 CivIndex);
	void Demote(int32 CivIndex);
	void UpdatePromotions(float Dt);
	void SetAnim(FMXCivilian& C, int32 Anim, float Rate);
	void TickCiv(FMXCivilian& C, float Dt);
	FVector WalkPoint(const FWalkLine& W, float S, FVector* OutDir) const;
	float Ground(const FVector& P, float Fallback) const;
	void UpdatePlayer(float Dt);
	// residents
	struct FResPlan { float Leave = 0.0f, Back = 0.0f; int32 Place = INDEX_NONE, Route = INDEX_NONE; };
	struct FResident { FString Name; int32 House = INDEX_NONE; float Temper = 0.5f; float SpeedCms = 125.0f; bool bFemale = false, bOld = false; TArray<FResPlan> Day; };
	struct FResWant { uint8 Mode = 0; int32 Plan = INDEX_NONE; float Dir = 1.0f; float Frac = 0.0f; };   // Mode 0 home, 1 walking, 2 at the place
	void LoadResidents(const FString& Path);
	FResWant ResidentWant(int32 R, double Hour) const;
	FVector PlaceSpot(int32 R, int32 PlanIdx, float* OutYaw) const;
	void SpawnResidents(int32& SpawnBudget);
	float SnapToLine(const FWalkLine& W, const FVector& P) const;
	TArray<FResident> Residents;
	TArray<int32> ResCiv;          // resident -> People index (INDEX_NONE: not shown)
	TArray<FWalkLine> Routes;      // house entrance -> place entrance (cm)
	TArray<FVector> HouseE, PlaceE;
	TArray<float> PlaceYaw;

	UPROPERTY() TArray<FMXCivilian> People;
	UPROPERTY() TArray<AMXNpcCharacter*> Npcs;    // the character pool (active and hidden)
	float PromoteT = 0.0f;
	UPROPERTY() TArray<USkeletalMesh*> Meshes;
	UPROPERTY() TArray<UAnimSequence*> Anims;   // 0 idle, 1 walk, 2 old man walk
	TArray<FWalkLine> Walks;
	TArray<FDoor> Doors;
	TArray<FSpotGroup> Groups;
	TWeakObjectPtr<UMXWorldLifeSubsystem> Owner;
	FMXTrafficGraph* TrafficGraph = nullptr;
	FRandomStream Rand;
	float TimeS = 0.0f, SpawnT = 0.0f, GroupT = 0.0f;
	FVector ViewLoc = FVector::ZeroVector, ViewDir = FVector::ForwardVector;
	FVector PlayerLoc = FVector::ZeroVector, PlayerPrev = FVector::ZeroVector, PlayerVel = FVector::ZeroVector;
	bool bPlayer = false;
};
