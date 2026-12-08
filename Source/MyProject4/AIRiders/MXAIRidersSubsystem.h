// MXAIRidersSubsystem.h - VEHICLES AI RIDERS (2026-11-11, Johnny: "Can you make AI riders that ride around"; plan: Tools/handoff/BOARD.md).
// Owns the map's AI riders (AMXAIRider). The switches live on the player's UMXVehicleComponent (bAIRiders default ON, AIRiderCount,
// AIRiderMode; menu WORLD rows 'AI riders' / 'AI rider count' / 'AI rider mode', read-out AIRiderInfo), so they save with the vehicle.
// STEP 1 GHOSTS: Johnny's rides recorded on this map (F:/MXApex/Replays/<Map>_*.mxr, newest first, up to 12 files / 400 MB) are read on
// worker threads, cut into riding stretches, and the riders replay them (each a roster bike: AK, YZ250F, CRF450F, MX250X in turn),
// staggered over the stretches so several ride at once; a rider whose stretch ends takes the next one.
// STEP 2 RACERS (mode 0, the default): on a map with a track layout (AMXTrackLayout) within 800 m of the player, the riders are racers on
// its Lap line (MXAIDriver.h: speed plan from the corners / crests / jumps, lateral control, traffic): each its own core on the player's
// ground (UMXBikeV2Component::GetGroundFn), stepped here at 2000 Hz with the driver at 100 Hz, posed like the player's rider sits. A map
// without a layout (MX World) keeps the ghosts.
// Console: MXAI.Status (the riders + ms), MXAI.Reload (re-read the files). Cost read-out: GameMsPerRider (game thread, smoothed).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Async/Future.h"
#include "MXAIRider.h"
#include "MXAIRidersSubsystem.generated.h"

class UMXVehicleComponent;

UCLASS()
class MYPROJECT4_API UMXAIRidersSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	// the riders now and what they ride (MXAI.Status, the -game check)
	UFUNCTION(BlueprintCallable, Category="MXv2|AI") FString GetStatus() const;
	// drop the riders and the loaded rides; they come back from the files
	UFUNCTION(BlueprintCallable, Category="MXv2|AI") void Reload();
	UFUNCTION(BlueprintPure, Category="MXv2|AI") int32 GetRiderCount() const { return Riders.Num(); }
	UFUNCTION(BlueprintPure, Category="MXv2|AI") AMXAIRider* GetRider(int32 Index) const { return Riders.IsValidIndex(Index) ? Riders[Index].Get() : nullptr; }
	// RACE: the player's finish now, NOT paid (MXAI.RaceFinish: the -game check) -> the position (0 = no race running)
	UFUNCTION(BlueprintCallable, Category="MXv2|AI") int32 DebugFinishRace();
	// TRACK RACES (MXVenueRiders.h) borrow the racers' look and names
	bool PrepareLook(UMXVehicleComponent* VC);      // the rider meshes + the player's pose taken (false = not yet)
	void ApplyLook(AMXAIRider* R, int32 I, bool bSM = false);   // roster bike I % 4 (bSM: the 450SM supermoto) + the rider in the racers' pose
	static FString LookBikeId(int32 I, bool bSM = false);       // its physics set
	static FString LookBikeName(int32 I, bool bSM = false);     // its menu name
	TArray<FString> RacerNames;                       // the next race's AI names (a track race's roster); empty = the leaderboard's list
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|AI") int32 LastRacePosition = 0;   // the player's last race: P (0 = none)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|AI") int32 LastRaceRacers = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|AI") int32 LastRaceHoleshot = -1;   // the last race's holeshot: 1 the player's (paid), 0 an AI's, -1 none

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|AI") float GameMsPerRider = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|AI") float GameMsTotal = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|AI") FString Info;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	UMXVehicleComponent* FindPlayerVehicle() const;
	void StartLoading();
	void PollLoading();
	void LoadMore();
	bool GrabRiderLook(UMXVehicleComponent* VC);
	void SyncRiderCount(int32 Want);
	void AssignNext(AMXAIRider* R, int32 RiderIndex, bool bFirst);
	void DestroyRiders();
	// racers
	bool SetupLine(UMXVehicleComponent* VC);          // the nearest layout's Lap -> Line (false = none within 800 m)
	bool GrabPlayerPose(UMXVehicleComponent* VC);     // the player's rider pose for the racers
	void SyncRacerCount(int32 Want, UMXVehicleComponent* VC, const mxb::GroundFn& G);
	void TickRacers(float Dt, UMXVehicleComponent* VC, const mxb::GroundFn& G);
	// RACE: the player's UMXTimingComponent in Session 2 RACE: staged -> the racers on its gate slots, the race line (the start path +
	// the lap again and again, open); running -> go; finished -> the position (racers further along the race line) -> the wallet
	void UpdateRace(UMXVehicleComponent* VC, const mxb::GroundFn& G);
	void StageRace(class UMXTimingComponent* TC, const mxb::GroundFn& G);
	int32 FinishRace(bool bPay);
	void EndRace();
	TSharedPtr<const mxai::Path> RaceLine;
	FString RacePhase;
	int32 PlayerRaceIdx = -1;
	int32 RaceStartN = 0;
	double RaceEndAt = -1.0;
	FString RaceNote;
	// the race HUD (MXRaceHudWriter.cpp): MXRaceHud.h + MXRaceFlags.h for the player's race
	FString RacerName(int32 I) const;
	void WriteRaceHud(UMXVehicleComponent* VC, class UMXTimingComponent* TC);
	void WriteRaceResults();
	FString HoleshotName;
	double NextHudAt = 0.0, NextFlagsAt = 0.0;
	TMap<int32, double> DownSinceP;
	int32 RaceLapN = 0;          // leaderboard: one lap in race-line points
	double RaceGoAt = -1.0;      // leaderboard: world time of the drop
	int32 HoleshotIdx = -1;      // on the race line: the layout's holeshot point, else the first real turn
	bool bHoleshotDone = false;
	TSharedPtr<const mxai::Path> Line;
	FString LineName;
	bool bRacers = false;
	int32 LastMode = -1;
	double NextLineTry = 0.0;
	double SimClock = 0.0;
	FVector PrevPlayerCm = FVector::ZeroVector;
	bool bHavePrevPlayer = false;
	FVector PlayerVelCms = FVector::ZeroVector;
	UPROPERTY() TObjectPtr<USkinnedAsset> PoseAsset;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> PoseMats;
	TArray<FTransform> PoseBones;
	FTransform PoseRel;

	UPROPERTY() TArray<TObjectPtr<AMXAIRider>> Riders;
	UPROPERTY() TObjectPtr<USkinnedAsset> MannequinAsset;
	UPROPERTY() TObjectPtr<USkinnedAsset> GameRiderAsset;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> MannequinMats;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> GameRiderMats;
	bool bLookGrabbed = false;
	double LookWaitSince = -1.0;

	FString MapName;
	bool bLoadStarted = false;
	TArray<TFuture<TSharedPtr<FMXGhostRide>>> Pending;
	TArray<FString> PendingFiles;
	TArray<TPair<FString, int64>> Queue;   // ride files not read yet, in reading order
	int64 RideBytes = 0;                    // file bytes of the rides kept (the memory cap)
	int32 Scanned = 0;
	TArray<TSharedPtr<const FMXGhostRide>> Rides;
	TArray<FIntPoint> Stretches;   // (ride, segment) over every loaded ride, in play order
	int32 NextStretch = 0;
	TArray<FString> LoadNotes;
	int32 LastWant = -1;
};
