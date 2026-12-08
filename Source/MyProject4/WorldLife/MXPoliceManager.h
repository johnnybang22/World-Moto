// MXPoliceManager.h - WORLD LIFE: police chases. Spawned by UMXWorldLifeSubsystem next to the traffic (it uses the traffic's vehicles,
// lanes and bike tracking). A pursuit model meant to be fun on a dirt bike:
//   PATROL   1-2 police SUVs drive with the traffic around the view.
//   NOTICE   a patrol car with sight of the bike builds "heat" while the bike rides the road / the town (faster when speeding, close or
//            hitting traffic); full heat = a chase at 1 star.
//   PURSUIT  cars follow the lanes toward the bike at police speed (no right of way); within ~70 m, or once the bike leaves the lane, they
//            drive free toward a cut-off point ahead of the bike. Off the road they crawl, and past ~40 m from any road they stop at the edge.
//            The wanted level climbs with time and offences (1-5 stars) and brings more units, spawned ahead on the bike's road.
//   ESCAPE   no unit with sight of the bike for EscapeAfterS (more at higher levels): the chase ends ("ESCAPED"). Riding into the home base
//            apron ends it too ("SAFE AT HOME").
//   BUSTED   a unit within 5 m of a stopped (or crashed) bike for 2.5 s: BUSTED, the bike goes home (RespawnHome), the chase ends.
// The HUD shows the stars and one status line (UMXWorldLifeSubsystem::DrawHUD). Chases pause while the bike is held (free camera,
// teleport) or a replay plays.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXPoliceManager.generated.h"

class AMXTrafficManager;
class AMXTrafficVehicle;
class AMXNpcCharacter;
class UMXWorldLifeSubsystem;

UENUM()
enum class EMXPoliceState : uint8 { Calm, Noticing, Pursuit, Evading, Busted, Escaped };

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXPoliceManager : public AActor
{
	GENERATED_BODY()

public:
	AMXPoliceManager();
	void Init(UMXWorldLifeSubsystem* InOwner, AMXTrafficManager* InTraffic);
	virtual void Tick(float DeltaSeconds) override;

	// read-outs
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") EMXPoliceState State = EMXPoliceState::Calm;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") float Heat = 0.0f;          // 0..1, a chase at 1
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") int32 Wanted = 0;           // 0..5
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") int32 Units = 0;            // police cars alive
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") int32 UnitsWithSight = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") float LostS = 0.0f;         // seconds without any unit's sight
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") float ChaseTimeS = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") float NearestUnitM = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") int32 Chases = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") int32 Busts = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") int32 Escapes = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") FString StatusText;       // the HUD's line
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") int32 OfficersOnFoot = 0;  // 11-08
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") FString OffenceText;      // why they noticed (the rules)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Police") float TickMs = 0.0f;

	// tuning (x PoliceAggression where it says so)
	UPROPERTY(EditAnywhere, Category="MXv2|Police") float NoticeRangeM = 110.0f;   // x aggression
	UPROPERTY(EditAnywhere, Category="MXv2|Police") float NoticeTimeS = 2.5f;      // seconds of sight on the road to a chase (/ aggression)
	UPROPERTY(EditAnywhere, Category="MXv2|Police") float EscapeAfterS = 14.0f;         // + 4 s per star, x aggression
	UPROPERTY(EditAnywhere, Category="MXv2|Police") float StarEveryS = 35.0f;      // a star per this long in a chase (/ aggression)
	UPROPERTY(EditAnywhere, Category="MXv2|Police") float OffRoadKmh = 28.0f;      // the cars' speed off the road
	UPROPERTY(EditAnywhere, Category="MXv2|Police") float OffRoadLimitM = 40.0f;   // and how far from a road they go

	// console / checks: start a chase now (the nearest patrol or a new unit), end it
	void StartChase(const TCHAR* Why);
	void EndChase(EMXPoliceState Outcome);
	FString StatsLine() const;
	// the police cars alive (checks and debug views)
	UFUNCTION(BlueprintCallable, Category="MXv2|Police") TArray<AActor*> GetUnitActors() const;

private:
	struct FUnit { TWeakObjectPtr<AMXTrafficVehicle> Car; bool bFree = false; float SightT = 0.0f; bool bSight = false; float Yaw = 0.0f; float StuckT = 0.0f;
	               int32 UTurnSeg = INDEX_NONE; float UTurnS = 0.0f;   // a U-turn in progress: free driving onto this lane point, then back on the lanes
	               TArray<TWeakObjectPtr<AMXNpcCharacter>> Officers; bool bOfficersOut = false; float OutT = 0.0f; };   // 11-08: officers on foot from this car
	void DeployOfficers(FUnit& U, AMXTrafficVehicle* V, AActor* Player);
	void RecallOfficers(FUnit& U, bool bNow);
	void TickOfficers(float Dt);
	static void FindBikeParts(class APawn* Pawn, class USceneComponent*& OutFrame, class USceneComponent*& OutRider);
	void UpdatePatrol(float Dt);
	void UpdateNotice(float Dt);
	void UpdatePursuit(float Dt);
	void DriveFree(FUnit& U, AMXTrafficVehicle* V, const FVector& Target, float MaxSpeed, float Dt);
	void DriveLanes(FUnit& U, AMXTrafficVehicle* V, float Dt);
	bool HasSight(const AMXTrafficVehicle* V, const FVector& P) const;
	bool BikePaused() const;
	AMXTrafficVehicle* SpawnUnit(bool bAhead);
	void ReleaseUnit(int32 Index);
	float LaneDistance(const FVector& P) const;
	// a lane piece near P (within MaxCm) whose direction there points toward Target: false = none
	bool FindLaneToward(const FVector& P, const FVector& Target, float MaxCm, int32& OutSeg, float& OutS) const;

	TWeakObjectPtr<UMXWorldLifeSubsystem> Owner;
	TWeakObjectPtr<AMXTrafficManager> Traffic;
	TArray<FUnit> UnitList;
	FRandomStream Rand;
	float TimeS = 0.0f, StatusT = 0.0f, BustT = 0.0f, StarT = 0.0f, PatrolT = 0.0f;
	bool bPrevCrashed = false;
	int32 PrevBikeHits = 0;
	double LastCrimeSeen = 0.0;   // the newest crime already turned into heat
};
