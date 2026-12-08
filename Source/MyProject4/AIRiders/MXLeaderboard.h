// MXLeaderboard.h - VEHICLES 2026-11-11 (COORD for Johnny: "keep a leaderboard (best laps per layout, race wins, player + AI names) that
// PRODUCTION's phone and WORLD LIFE's talking NPCs can read").
// A game-instance subsystem; the data lives in Saved/MXLeaderboard.txt, tab-separated LAP / RACER lines (survives map changes and restarts).
//   LAPS  the player's valid timed laps (polled from the player's UMXTimingComponent: LastLapS / bLastLapValid), one best per name per layout,
//         top 10 kept per "<Map>/<Layout>". AI racers' race pace (race time / laps ridden) goes in too, marked bAI.
//   RACES every AI race finish (UMXAIRidersSubsystem::FinishRace with pay = a real race): the finishing order by name -> wins / podiums / races.
// READERS (C++ include this header, or reflection / Blueprint on /Script/MyProject4.MXLeaderboardSubsystem):
//   GetTopLaps(Layout, N)      the lap board of one layout ("" = the player's current one); Layout is "<Map>/<Layout>" or just the layout name
//   GetTopRacers(N)            most wins (then podiums)
//   GetLayouts()               every layout with a lap board
//   GetLeaderText(Layout)      one or two plain sentences for an NPC ("Johnny holds the Aztec lap record, 1:52.3 on the YZ250F. Most race wins: ...")
//   GetPlayerName()            [MXApex.Leaderboard] PlayerName in GameUserSettings.ini, default "Johnny"
// Default ON with the switch back: VEHICLE row 'Leaderboard' (UMXVehicleComponent::bLeaderboard) OFF = nothing is recorded (reads still work).
// NPC FACTS (PRODUCTION's v2/MXFacts.h): registers 'race_results' (the last races: winner, the player's place, AgeS) and 'leaderboard'
// (rank 0 = the lap record here, then the most wins); the player is called "the player" in them.
// Console: MXBoard.List, MXBoard.Clear (asks nothing: clears the file's boards).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "HAL/IConsoleManager.h"
#include "MXLeaderboard.generated.h"

USTRUCT(BlueprintType)
struct FMXBoardLap
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") FString Name;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") double Seconds = 0.0;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") FString Bike;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") bool bAI = false;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") FString When;     // ISO date-time
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") FString Text;     // "1:52.34  Johnny  YZ250F"
};

USTRUCT(BlueprintType)
struct FMXBoardRacer
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") FString Name;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") int32 Wins = 0;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") int32 Podiums = 0;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") int32 Races = 0;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") bool bAI = false;
	UPROPERTY(BlueprintReadOnly, Category="MXv2|Leaderboard") FString Text;     // "Johnny  3 wins, 5 podiums, 7 races"
};

UCLASS()
class MYPROJECT4_API UMXLeaderboardSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UMXLeaderboardSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickable() const override { return !IsTemplate(); }
	virtual ETickableTickType GetTickableTickType() const override { return IsTemplate() ? ETickableTickType::Never : ETickableTickType::Conditional; }

	UFUNCTION(BlueprintPure, Category="MXv2|Leaderboard") TArray<FMXBoardLap> GetTopLaps(const FString& Layout, int32 N = 10) const;
	UFUNCTION(BlueprintPure, Category="MXv2|Leaderboard") TArray<FMXBoardRacer> GetTopRacers(int32 N = 10) const;
	UFUNCTION(BlueprintPure, Category="MXv2|Leaderboard") TArray<FString> GetLayouts() const;
	UFUNCTION(BlueprintPure, Category="MXv2|Leaderboard") FString GetLeaderText(const FString& Layout) const;
	UFUNCTION(BlueprintPure, Category="MXv2|Leaderboard") FString GetPlayerName() const;
	UFUNCTION(BlueprintPure, Category="MXv2|Leaderboard") FString GetCurrentLayout() const { return CurrentLayout; }
	UFUNCTION(BlueprintCallable, Category="MXv2|Leaderboard") FString ListText() const;

	// writers (VEHICLES' AI races call these; anyone may)
	UFUNCTION(BlueprintCallable, Category="MXv2|Leaderboard") void RecordLap(const FString& Layout, const FString& Name, double Seconds, const FString& Bike, bool bAI);
	UFUNCTION(BlueprintCallable, Category="MXv2|Leaderboard") void RecordRace(const FString& Layout, const TArray<FString>& OrderNames, const TArray<bool>& OrderAI);
	UFUNCTION(BlueprintCallable, Category="MXv2|Leaderboard") void ClearBoards();

	static FString AIRacerName(int32 Index);   // the AI racers' names (fixed list, by racer slot)
	static FString LapText(double S);          // 1:52.34
	static UMXLeaderboardSubsystem* Get(const UObject* WorldContext);

private:
	FString Resolve(const FString& Layout) const;
	void Load();
	void Save() const;
	bool Enabled() const;
	TMap<FString, TArray<FMXBoardLap>> Laps;
	TMap<FString, FMXBoardRacer> Racers;
	struct FRace { FString Layout; TArray<FString> Names; TArray<bool> AI; FDateTime When; };
	TArray<FRace> LastRaces;   // newest first, at most 5
	FString Who(const FString& Name) const { return Name == GetPlayerName() ? FString(TEXT("the player")) : Name; }
	static FString Track(const FString& Layout);
	FString CurrentLayout;            // "<Map>/<Layout>" of the player's timing
	double SeenLapS = -1.0;
	FString SeenKey;
	double NextPoll = 0.0;
	IConsoleObject* CmdList = nullptr;
	IConsoleObject* CmdClear = nullptr;
};
