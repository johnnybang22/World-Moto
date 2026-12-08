// MXRaceEvents.h - VEHICLES RACE EVENTS (2026-11-11, Johnny: "races happening"; COORD 15:42; PRODUCTION's phone, v2/MXPhone.h).
// Races start on a schedule at the track layouts the world has (a venue map: its layouts; MX World: the venues' layouts loaded or seen
// before, remembered in Saved/MXRaceVenues.txt). The phone's Races tab (this subsystem IS the app) lists them: A = a waypoint to the
// gate, X = join. Joined + at the gate (60 m) from a minute before the start until 90 s after it: the player's timing goes to a Session 2
// RACE of the event's laps there with the event's AI racers (UMXAIRidersSubsystem: the gate, the race line, the finish -> the wallet,
// AwardRaceFinish). After the flag the session, the AI count and the mode go back to what they were. Default ON: the player's
// UMXVehicleComponent bRaceEvents (menu WORLD 'Race events'), OFF = no events, no tab rows.
// Console: MXRace.List, MXRace.Next (a new event now, 30 s out, at the nearest layout), MXRace.Join <n>.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "../v2/MXPhone.h"
#include "MXVenueModel.h"
#include "MXRaceEvents.generated.h"

class UMXVehicleComponent;
class UMXTimingComponent;

UENUM(BlueprintType)
enum class EMXRaceEventState : uint8 { Upcoming, Open, Running, Done };

USTRUCT(BlueprintType)
struct FMXRaceEvent
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") FName Id;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") bool bContest = false;   // a Best Whip contest (no gate), not a race
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") FString Title;      // "Aztec 3 laps, 6 riders"
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") FString Layout;     // the AMXTrackLayout's LayoutName
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") FVector Location = FVector::ZeroVector;   // the gate (world cm)
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") double StartsAt = 0.0;   // world seconds
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") EMXRaceEventState State = EMXRaceEventState::Upcoming;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") int32 Laps = 2;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") int32 Racers = 5;   // the player included
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") int32 Prize = 5000;  // 1st (the wallet's table)
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") bool bJoined = false;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") int32 Holeshot = -1;  // the race's holeshot: 1 yours, 0 an AI's, -1 none yet
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Races") int32 Result = 0;   // the player's position (0 = none)
	double DoneAt = 0.0;
};

class UMXRaceEventsSubsystem;
// the phone's Races tab: IMXPhoneApp is plain C++ (no UInterface), so the subsystem holds one as a member and it forwards here
struct FMXRacesPhoneApp : public IMXPhoneApp
{
	UMXRaceEventsSubsystem* Owner = nullptr;
	virtual FName GetAppId() const override { return TEXT("races"); }
	virtual FString GetAppName() const override { return TEXT("Races"); }
	virtual int32 GetAppOrder() const override { return 20; }
	virtual FString GetBadge(UWorld* World) const override;
	virtual FString GetEmptyText() const override { return TEXT("No races on right now: the next one is coming."); }
	virtual void GetRows(UWorld* World, TArray<FMXPhoneRow>& Out) const override;
	virtual void OnAction(UWorld* World, FName RowId, int32 Button) override;
};

UCLASS()
class MYPROJECT4_API UMXRaceEventsSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	UFUNCTION(BlueprintPure, Category="MXv2|Races") TArray<FMXRaceEvent> GetRaceEvents() const { return Events; }
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") bool JoinRaceEvent(FName Id);
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") bool WaypointRaceEvent(FName Id);
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") FName ScheduleNow(double InSeconds = 30.0);   // a new event at the nearest layout
	UFUNCTION(BlueprintPure, Category="MXv2|Races") FString GetStatus() const;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Races") FString Info;
	// ---- TRACK RACES (MXRaceEventsVenue.cpp): every track on MXVenueModel.h's schedule (UMXVehicleComponent::bVenueRaces)
	double ClockNow() const;   // the race clock: the world clock (MXClock game time) in seconds at the real-time rate (+ the test skip)
	// SIGN-UP (Johnny: "go to an official stand and sign up. first come first serve, humans will take spots of npc riders"): the next race
	// at a track, open in practice and gather, closed at staging; a human takes the place of the last AI rider on the entry list
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") bool SignUp(const FString& Layout);
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") FName SignUpNearest(FVector LocationCm);   // a sign-up stand: the nearest track
	UFUNCTION(BlueprintPure, Category="MXv2|Races") TArray<FString> GetEntryList(const FString& Layout) const;   // the next race: humans, then the AI
	int32 HumansEntered(const FString& Layout, int64 K) const;
	FName VenueScheduleNow(double InSeconds);   // MXRace.Next in track-race mode (test clock): the nearest track's next race in ~60 s
	bool VenueJoin(FName Id);                   // MXRace.Join / the phone's Join in track-race mode: sign up, by id
	// LEAVING (MXRaceLeave.cpp): a teleport / vehicle switch / riding off withdraws the player's entry (the place back to an AI rider)
	void WithdrawPlayer(const FString& PlayerId, const FString& Layout, const FString& Why, UMXVehicleComponent* VC);
	FName LastScheduledId;                      // MXRace.Next's race (MXRace.Join -1)
	// entries by PLAYER ID (server-authoritative; SignUp = the local player, MXRaceHud::LocalId())
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") bool SignUpPlayer(const FString& Layout, const FString& PlayerId, const FString& DisplayName);
	// BEST WHIP (MXRaceContest.cpp): PHYSICS scores a jump from the bike's attitude in the air and submits it; IsWhipContestOn says a
	// contest jump is live for that player (signed up, the contest running, within 300 m of the jump) and where its take-off is
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") bool SubmitWhipScore(const FString& PlayerId, float Score, const FString& Detail);
	UFUNCTION(BlueprintCallable, Category="MXv2|Races") bool IsWhipContestOn(const FString& PlayerId, FVector& OutJumpCm) const;
	bool HasWhipJump(const FString& Layout) const;
	// EVENTS + COURSE TYPES (MXRaceEventFormat.cpp): 2 motos (MX / SM), the Triple Crown (SX); the overall; bikes per course type
	mxvr::ECourse CourseOf(const FString& Layout) const;
	static bool IsSupermotoVehicle(const FString& VehicleId);
	FString WrongBikeText(const FString& Layout, const FString& VehicleId) const;   // "" = the right bike for that course
	FString RoundText(int32 I, int64 K) const;                                       // "Moto 1 of 2" / "Main 2 of 3"
	FString OverallText(int32 I, int64 K, const FString& Me) const;                  // the running overall
	void ReportRace(const FString& Layout, int64 K, const TArray<FString>& Order);   // a race's finishing order (names)
	void ReportPlayerRace(const TArray<FString>& Order);
	FString PlayerRoundText() const;
	FString PlayerOverallText() const;
	const TArray<mxvr::Track>& GetTracks() const { return Tracks; }
	int32 FindTrack(const FString& Layout) const;
	FString TrackLayout(int32 I) const;
	FVector TrackGate(int32 I) const;
	bool IsPlayerRacing() const { return Active != NAME_None; }
	void NoteRealResult(const FString& Layout, int64 K);   // this race is ridden for real: its result comes from the riders, not the numbers
	void ForgetRealResult(const FString& Layout, int64 K) { RealResults.Remove(FString::Printf(TEXT("%s#%lld"), *Layout, K)); }
	void SetLastWinner(const FString& Layout, const FString& Name) { LastWinner.Add(Layout, Name); }
	FString VenueStatus() const;
	double SkipTo(const FString& Phase, const FString& Layout);   // test: the clock on to that phase of that track ("" = the first); MXVenue.Skip
	static double ClockOffsetS;   // test only (MXVenue.Skip): added to the race clock

	// ---- the phone's Races tab (FMXRacesPhoneApp forwards here)
	FString GetPhoneBadge(UWorld* World) const;
	void GetPhoneRows(UWorld* World, TArray<FMXPhoneRow>& Out) const;
	void OnPhoneAction(UWorld* World, FName RowId, int32 Button);

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FVenue { FString Name; FVector Gate = FVector::ZeroVector; double LapM = 0.0, StartM = 0.0; };
	UMXVehicleComponent* FindPlayerVehicle() const;
	void RefreshVenues();
	void LoadVenues();
	void SaveVenues() const;
	FMXRaceEvent* Find(FName Id);
	const FMXRaceEvent* FindC(FName Id) const;
	bool MakeEvent(double StartsAt, bool bNearest);
	void StartRace(FMXRaceEvent& E, UMXVehicleComponent* VC, UMXTimingComponent* TC);
	void EndRace(UMXVehicleComponent* VC, UMXTimingComponent* TC);
	FString WhenText(const FMXRaceEvent& E, double Now) const;

	TArray<FVenue> Venues;
	TArray<FMXRaceEvent> Events;
	double NextEventAt = -1.0;
	double NextVenueScan = 0.0;
	int32 Serial = 0;
	bool bRegistered = false;
	FMXRacesPhoneApp PhoneApp;
	bool bVenuesDirty = false;
	// the race in progress (the event's id) and what it changed
	FName Active;
	FString ActivePhase;
	double ActiveSince = 0.0;
	double FinishedAt = 0.0;
	bool bSaved = false;
	int32 SavedSession = 1, SavedLaps = 5, SavedCount = 4, SavedMode = 0;
	FString SavedSessionSection;   // the player's saved-session section, put back when the event race ends
	double SavedMinutes = 0.0;
	bool bSavedAI = true;
	FString MapName;
	// track races
	TArray<mxvr::Track> Tracks;
	TMap<int32, int64> Committed;
	TSet<FString> RealResults;
	TMap<FString, FString> LastWinner;
	TSet<FName> Notified;
	FName JoinedVenueId;
	double NextModelAt = 0.0;
	void RefreshTracks(const UMXVehicleComponent* VC);
	void CommitModelRace(int32 I, int64 K);
	void TickVenueRaces(const UMXVehicleComponent* VC, double Now);
	void WriteModelFlags(int32 I, const mxvr::Snapshot& X, double Now, double WorldNow);
	void RefreshLayoutActors();
	TMap<FString, TArray<FString>> Entries;   // "<Layout>#<race>" -> the humans signed up, in order
	TMap<FString, TWeakObjectPtr<class AMXTrackLayout>> LayoutActors;
	// players (by id): names, contests; the whip jumps (MXRaceContest.cpp)
	TMap<FString, FString> PlayerNames;
	struct FWhipJump { bool bValid = false; double SpeedMs = 0.0; FVector TakeOffCm = FVector::ZeroVector; };
	TMap<FString, FWhipJump> WhipJumps;
	bool bWhipLoaded = false;
	void LoadWhipJumps();
	void SaveWhipJumps() const;
	void DetectWhipJumps();
	struct FContest { FString PlayerId; FString Layout; int64 K = -1; int32 Attempts = 0; double Best = 0.0, Last = 0.0; FString LastText; bool bDone = false; };
	TMap<FString, FContest> Contests;
	void TickPlayers(double Now);
	void TickWhipJudges(double Now);
	void FinishContest(FContest& C);
	double NextHudAt = 0.0;
	TMap<FString, TArray<FString>> RaceOrders;   // "<Layout>#<race>" -> its finishing order
	TMap<FString, FString> LastOverall;
	bool EventStandings(int32 I, int64 Ev, TArray<FString>& OutNames, TArray<TArray<int32>>& OutPos, int32& OutRaces) const;
	TArray<FString> OverallNames(int32 I, int64 Ev, int32* OutRaces) const;
	void FinishEvent(int32 I, int64 Ev);
	void CheckPlayerLeft(const UMXVehicleComponent* VC, double Now);
	FVector LastPlayerPos = FVector::ZeroVector;
	TWeakObjectPtr<AActor> LastPlayerOwner;
	int32 LastPlayerVehicle = -1;
	bool bHaveLastPos = false;
};
