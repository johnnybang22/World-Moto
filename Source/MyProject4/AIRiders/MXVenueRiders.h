// MXVenueRiders.h - VEHICLES 2026-11-11: the riders you SEE at the tracks for TRACK RACES (MXVenueModel.h's schedule, run by
// UMXRaceEventsSubsystem). Johnny: "be mindful of how busy that will make a computer so do draw distance or whatever best method is".
// PRODUCTION's budget (board 22:55): all tiers together game <= 2.5 ms, render <= 0.5 ms, GPU <= 0.5 ms, no frame over 50 ms; ONE track
// at a time has riders (A or B), every other track is numbers only (C, UMXRaceEventsSubsystem, once a second).
//   A  the nearest track within 150 m of its lap (leave at 170 m), not while the player races (his race is UMXAIRidersSubsystem's):
//      up to VenueFullRiders (4) full riders (physics core + driver, MXAIDriver.h) practising / at the gate / racing by the schedule
//      (arriving mid-session they start where the numbers have them); the rest of the field as B riders; the race result is the real one.
//   B  the nearest track within 400 m AND on screen (kept 2 s after it leaves the view): puppets (roster bike + the racers' rider pose,
//      no physics, no collision) moved by the numbers; moved every frame within 50 m, every 2nd frame to 150 m, every 4th beyond;
//      shadows only within 80 m; lowest LOD past 150 m; at most 2 shown per frame.
//   POOLS: 16 puppets + 6 full riders made once at map load (one a frame), hidden; never spawned or destroyed per race.
// Race control: tier A writes its track's flags (MXRaceFlags.h) every 0.25 s from the real bikes; C writes the others.
// CSV (PRODUCTION's tour): MXRaceA / MXRaceB here, MXRaceC in UMXRaceEventsSubsystem. Console: MXVenue.Status.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MXAIRider.h"
#include "MXVenueModel.h"
#include "MXVenueRiders.generated.h"

class AMXTrackLayout;
class UMXVehicleComponent;
class UMXRaceEventsSubsystem;

UCLASS()
class MYPROJECT4_API UMXVenueRidersSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	bool IsNearActive() const { return Tier == 2; }                  // tier A riders out (UMXAIRidersSubsystem stands down)
	int32 FlagTrack() const { return Tier == 2 ? Track : INDEX_NONE; }  // the track whose flags tier A writes
	FString GetStatus() const;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Races") FString Info;
	float AMs = 0.0f, BMs = 0.0f;   // smoothed game-thread ms

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FSlot   // a pooled puppet's draw state
	{
		bool bShown = false;
		bool bShadow = true;
		bool bLowLod = false;
		bool bSM = false;   // dressed as the supermoto (an SM venue)
	};
	void BuildPools(UMXVehicleComponent* VC);
	void Pick(UMXVehicleComponent* VC, UMXRaceEventsSubsystem* RE);
	void Release(UMXRaceEventsSubsystem* RE);
	void TickA(float Dt, UMXVehicleComponent* VC, UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now);
	void TickB(UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now, int32 From);
	void PlacePuppet(int32 I, const mxvr::RiderState& M, const AMXTrackLayout* L, const mxvr::Track& T, const FVector& Cam);
	void HidePuppet(int32 I);
	void BuildRaceLine(int32 Laps);
	void StageA(const mxb::GroundFn& G, int32 FieldN);
	void FinishA(UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now);
	void WriteFlagsA(UMXRaceEventsSubsystem* RE, const mxvr::Track& T, const mxvr::Snapshot& X, double Now);
	int32 NumFull(const mxvr::Track& T) const;

	TArray<TWeakObjectPtr<AMXAIRider>> PoolP;   // puppets
	TArray<FSlot> Slots;
	TArray<TWeakObjectPtr<AMXAIRider>> PoolF;   // full riders
	int32 Track = INDEX_NONE;
	int32 Tier = 0;                             // 0 none, 1 B, 2 A
	TWeakObjectPtr<AMXTrackLayout> Layout;
	double LastInView = -100.0;
	// tier A
	TSharedPtr<const mxai::Path> Line, RaceLine;
	int32 RaceStartN = 0, FinishIdx = 0, LapN = 1;
	int64 K = -1;
	int32 Mode = -1;            // 0 practice, 1 staged, 2 racing, 3 done
	TArray<int32> St;           // per full rider: 0 parked (hidden, no physics), 1 riding the lap, 2 gate / racing, 3 finished
	TArray<int32> FinishOrder;  // rider indices in finishing order (full and puppet riders)
	bool bClaimed = false;
	double SimClock = 0.0;
	double NextFlags = 0.0;
	TMap<int32, double> DownSince;
	// frame bookkeeping
	double NextPick = 0.0;
	int32 SpawnBudget = 0, ShowBudget = 0;
	uint64 Frame = 0;
	FString MapName;
};
