// MXDriveRadio.h - the car radio (DRIVE, 2026-11-11; Johnny: "music when you hop in car", "can i use my own music?").
//
// On while you drive a truck / van (UMXDriveSubsystem turns it on at the door and off when you get out). D-pad Up / Q = next station:
//   MX FM      music synthesised in code (a 128 bpm 4-chord loop with drums, bass, arpeggio and pad that varies every 8 bars; no files)
//   MY MUSIC   Johnny's own files, played from disk at run time (mp3 / m4a / wav / flac / wma; ogg only if Windows has a codec for it)
//              through UE's Media Framework (UMediaPlayer + WmfMedia, enabled by default on Win64): shuffled, RB / ] next track,
//              LB / [ previous; nothing is imported into Content or shipped. Folder: UMXDriveSubsystem::MusicFolder (default
//              F:\MXApex\Music; console MXDrive.MusicFolder <path>, kept in GameUserSettings.ini [MXApex.Drive]). Shown only when
//              the folder has music. It pauses when you get out and resumes the same song when you get back in.
//   stations   from Data/Drive/radio.json ({"stations": [{"name": "...", "tracks": ["/Game/Drive/Radio/<asset>"]}]}), CC0 only,
//              credited in KIT_CREDITS; each runs on its own clock like a real station (tuning in lands mid-song)
//   Radio off
// Switches: the WORLD rows "Car radio" / "Radio volume" (UMXDriveSubsystem::bCarRadio / RadioVolume). Non-UI sounds: paused with the game.
#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "MXDriveRadio.generated.h"

class UAudioComponent;
class USoundWaveProcedural;
class USoundWave;
class UMediaPlayer;
class UMediaSoundComponent;

UCLASS(Transient)
class MYPROJECT4_API UMXDriveRadio : public UObject
{
	GENERATED_BODY()

public:
	void Init(const FString& InMusicFolder);   // reads Content/Drive/radio.json, scans the music folder
	void SetMusicFolder(const FString& Folder);
	void TurnOn();
	void TurnOff();
	void Next();                       // the next station; after the last one "Radio off"
	void NextTrack(int32 Dir);         // MY MUSIC: +1 next, -1 previous
	void Tick(float Dt, float Volume, bool bHold);
	FString StationName() const;
	bool IsOn() const { return bOn; }
	bool IsMyMusic() const;
	int32 NumStations() const { return Kinds.Num(); }
	int32 NumMyTracks() const { return MyFiles.Num(); }
	virtual UWorld* GetWorld() const override { return GetOuter() ? GetOuter()->GetWorld() : nullptr; }

	UPROPERTY(Transient) UAudioComponent* FileComp = nullptr;
	UPROPERTY(Transient) UAudioComponent* SynthComp = nullptr;
	UPROPERTY(Transient) USoundWaveProcedural* SynthWave = nullptr;
	UPROPERTY(Transient) TArray<USoundWave*> Cache;   // tracks loaded so far (kept so a re-tune does not reload)
	UPROPERTY(Transient) UMediaPlayer* Player = nullptr;
	UPROPERTY(Transient) UMediaSoundComponent* MediaSound = nullptr;
	UPROPERTY(Transient) AActor* Holder = nullptr;    // owns MediaSound (a component needs an actor)

	int32 Station = 0;                 // index into Kinds; NumStations() = off

private:
	enum class EKind : uint8 { Synth, Mine, File };
	struct FKind { EKind Kind; int32 File; };
	struct FFileStation { FString Name; TArray<FString> Tracks; };
	void BuildKinds();
	void ScanMusic();
	void Tune();
	void StopAll(bool bPauseMine);
	void PlayFileAt(double StationClock);
	void PlayMine(bool bResume);
	USoundWave* LoadTrack(const FString& Path);
	void FillSynth(int32 Samples, float Volume);
	float Noise();

	TArray<FKind> Kinds;
	TArray<FFileStation> Files;
	FString MusicFolder;
	TArray<FString> MyFiles;           // shuffled
	int32 MyIndex = 0, MyLoaded = -1;
	bool bMyStarted = false;           // the open track has started playing (so stopping again = it ended)
	float MyWaitS = 0.0f;
	bool bOn = false;
	float Vol = 0.7f;
	int32 PlayingTrack = -1;
	// MX FM state
	double SampleT = 0.0;              // samples since the station began (a station clock: it keeps time while you are out)
	float KickEnv = 0.0f, KickPh = 0.0f, SnareEnv = 0.0f, HatEnv = 0.0f, BassPh = 0.0f, LeadPh = 0.0f, Pad1 = 0.0f, Pad2 = 0.0f, Pad3 = 0.0f;
	float BassF = 110.0f, LeadF = 440.0f, BassEnv = 0.0f, LeadEnv = 0.0f, PadF[3] = { 220.0f, 261.6f, 329.6f };
	float BassLP = 0.0f, LeadLP = 0.0f, PadLP = 0.0f, HatLP = 0.0f, SnLP = 0.0f, Out = 0.0f;
	int64 LastStep = -1;
	uint32 Rng = 0x2545F491u;
};
