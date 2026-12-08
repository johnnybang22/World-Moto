// MXDriveRadio.cpp - see the header.
#include "MXDriveRadio.h"
#include "Components/AudioComponent.h"
#include "Sound/SoundWave.h"
#include "Sound/SoundWaveProcedural.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "MediaPlayer.h"
#include "MediaSoundComponent.h"

namespace
{
constexpr int32 GRate = 48000;
constexpr double Bpm = 128.0;
constexpr double StepSamples = GRate * 60.0 / Bpm / 4.0;   // a 16th note
float Midi(float M) { return 440.0f * FMath::Pow(2.0f, (M - 69.0f) / 12.0f); }
// A minor: Am F C G, one bar each (root MIDI note, minor?)
const float Roots[4] = { 45.0f, 41.0f, 48.0f, 43.0f };
const bool Minor[4] = { true, false, false, false };
// arpeggios over the chord (indices into root, third, fifth, octave...), three patterns the song picks between
const int32 Arps[3][16] = { { 0, 1, 2, 3, 2, 1, 0, 1, 2, 3, 4, 3, 2, 1, 2, 3 },
                            { 0, 2, 1, 3, 2, 4, 3, 5, 0, 2, 1, 3, 2, 4, 3, 2 },
                            { 3, -1, 2, -1, 1, 2, 3, -1, 4, -1, 3, 2, 1, -1, 0, -1 } };
const int32 BassPat[16] = { 0, -1, 0, 12, -1, 0, -1, 0, 0, -1, 0, 12, -1, 12, 0, -1 };
const TCHAR* const MusicExt[] = { TEXT("mp3"), TEXT("m4a"), TEXT("aac"), TEXT("wav"), TEXT("flac"), TEXT("wma"), TEXT("ogg") };
}

void UMXDriveRadio::Init(const FString& InMusicFolder)
{
	Files.Reset();
	FString Txt;
	if (FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectDir() / TEXT("Data/Drive/radio.json"))))
	{
		TSharedPtr<FJsonObject> Root;
		const TArray<TSharedPtr<FJsonValue>>* St = nullptr;
		if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Txt), Root) && Root.IsValid() && Root->TryGetArrayField(TEXT("stations"), St))
			for (const TSharedPtr<FJsonValue>& V : *St)
			{
				const TSharedPtr<FJsonObject> O = V->AsObject();
				FFileStation S;
				O->TryGetStringField(TEXT("name"), S.Name);
				const TArray<TSharedPtr<FJsonValue>>* Tr = nullptr;
				if (O->TryGetArrayField(TEXT("tracks"), Tr)) for (const auto& T : *Tr) S.Tracks.Add(T->AsString());
				if (S.Tracks.Num() > 0) Files.Add(S);
			}
	}
	MusicFolder = InMusicFolder;
	ScanMusic();
	BuildKinds();
}

void UMXDriveRadio::SetMusicFolder(const FString& Folder)
{
	StopAll(false);
	if (Player) Player->Close();
	MyLoaded = -1;
	MusicFolder = Folder;
	ScanMusic();
	BuildKinds();
	if (Station > NumStations()) Station = 0;
	if (bOn) Tune();
}

void UMXDriveRadio::ScanMusic()
{
	MyFiles.Reset();
	MyIndex = 0;
	if (MusicFolder.IsEmpty() || !IFileManager::Get().DirectoryExists(*MusicFolder)) return;
	for (const TCHAR* E : MusicExt)
	{
		TArray<FString> Found;
		IFileManager::Get().FindFilesRecursive(Found, *MusicFolder, *FString::Printf(TEXT("*.%s"), E), true, false);
		MyFiles.Append(Found);
	}
	// shuffle (a fresh order each session)
	FRandomStream R(int32(FDateTime::Now().GetTicks() & 0x7FFFFFFF));
	for (int32 I = MyFiles.Num() - 1; I > 0; I--) MyFiles.Swap(I, R.RandRange(0, I));
	UE_LOG(LogTemp, Log, TEXT("MXDrive radio: %d of your own songs in %s"), MyFiles.Num(), *MusicFolder);
}

void UMXDriveRadio::BuildKinds()
{
	Kinds.Reset();
	Kinds.Add({ EKind::Synth, -1 });
	if (MyFiles.Num() > 0) Kinds.Add({ EKind::Mine, -1 });
	for (int32 I = 0; I < Files.Num(); I++) Kinds.Add({ EKind::File, I });
}

bool UMXDriveRadio::IsMyMusic() const
{
	return Kinds.IsValidIndex(Station) && Kinds[Station].Kind == EKind::Mine;
}

FString UMXDriveRadio::StationName() const
{
	if (!Kinds.IsValidIndex(Station)) return TEXT("Radio off");
	switch (Kinds[Station].Kind)
	{
	case EKind::Synth: return TEXT("MX FM");
	case EKind::Mine: return MyFiles.IsValidIndex(MyIndex) ? FString::Printf(TEXT("MY MUSIC: %s"), *FPaths::GetBaseFilename(MyFiles[MyIndex])) : FString(TEXT("MY MUSIC"));
	default: return Files.IsValidIndex(Kinds[Station].File) ? Files[Kinds[Station].File].Name : FString(TEXT("?"));
	}
}

void UMXDriveRadio::TurnOn() { bOn = true; Tune(); }
void UMXDriveRadio::TurnOff() { bOn = false; StopAll(true); }

void UMXDriveRadio::Next()
{
	Station = (Station + 1) % (NumStations() + 1);   // ... the last station, then off, then MX FM again
	if (bOn) Tune();
}

void UMXDriveRadio::NextTrack(int32 Dir)
{
	if (!IsMyMusic() || MyFiles.Num() == 0) return;
	MyIndex = (MyIndex + Dir + MyFiles.Num()) % MyFiles.Num();
	if (bOn) PlayMine(false);
}

void UMXDriveRadio::StopAll(bool bPauseMine)
{
	if (FileComp) FileComp->Stop();
	if (SynthComp) SynthComp->Stop();
	if (Player && (Player->IsPlaying() || Player->IsPreparing())) { if (bPauseMine) Player->Pause(); else Player->Close(); }
	PlayingTrack = -1;
}

void UMXDriveRadio::Tune()
{
	StopAll(true);
	UWorld* W = GetWorld();
	if (!bOn || !W || !Kinds.IsValidIndex(Station)) return;
	const FKind K = Kinds[Station];
	if (K.Kind == EKind::Synth)
	{
		if (!SynthComp)
		{
			SynthWave = NewObject<USoundWaveProcedural>(this);
			SynthWave->SetSampleRate(GRate);
			SynthWave->NumChannels = 1;
			SynthWave->Duration = INDEFINITELY_LOOPING_DURATION;
			SynthWave->SoundGroup = SOUNDGROUP_Music;
			SynthWave->bLooping = false;
			SynthComp = UGameplayStatics::CreateSound2D(W, SynthWave, 1.0f, 1.0f, 0.0f, nullptr, false, false);
			if (SynthComp) SynthComp->bAutoDestroy = false;
		}
		if (SynthWave) SynthWave->ResetAudio();
		SampleT = double(W->GetTimeSeconds()) * GRate;   // the station kept playing while you were out: its clock is the world's
		LastStep = -1;
		if (SynthComp) SynthComp->Play();
	}
	else if (K.Kind == EKind::Mine) PlayMine(true);
	else PlayFileAt(W->GetTimeSeconds() + Station * 97.0);
}

void UMXDriveRadio::PlayMine(bool bResume)
{
	UWorld* W = GetWorld();
	if (!W || !MyFiles.IsValidIndex(MyIndex)) return;
	if (!Player)
	{
		Player = NewObject<UMediaPlayer>(this);
		Player->PlayOnOpen = true;
		Player->SetLooping(false);
	}
	if (!Holder)
	{
		FActorSpawnParameters SP;
		SP.ObjectFlags |= RF_Transient;
		Holder = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SP);
	}
	if (!MediaSound && Holder)
	{
		MediaSound = NewObject<UMediaSoundComponent>(Holder, TEXT("MXMyMusic"));
		MediaSound->SetMediaPlayer(Player);
		MediaSound->bIsUISound = false;
		Holder->SetRootComponent(MediaSound);
		MediaSound->RegisterComponent();
	}
	if (bResume && MyLoaded == MyIndex && Player->IsReady()) { Player->Play(); return; }   // the same song, from where it was
	MyLoaded = MyIndex;
	bMyStarted = false;
	MyWaitS = 0.0f;
	if (!Player->OpenFile(MyFiles[MyIndex]))
	{
		UE_LOG(LogTemp, Warning, TEXT("MXDrive radio: cannot open %s"), *MyFiles[MyIndex]);
		MyWaitS = 1e9f;
	}
	UE_LOG(LogTemp, Log, TEXT("MXDrive radio: MY MUSIC %s"), *FPaths::GetCleanFilename(MyFiles[MyIndex]));
}

USoundWave* UMXDriveRadio::LoadTrack(const FString& Path)
{
	for (USoundWave* S : Cache) if (S && S->GetPathName() == Path) return S;
	USoundWave* S = LoadObject<USoundWave>(nullptr, *Path);
	if (S) Cache.Add(S);
	return S;
}

void UMXDriveRadio::PlayFileAt(double StationClock)
{
	UWorld* W = GetWorld();
	if (!W || !Kinds.IsValidIndex(Station) || !Files.IsValidIndex(Kinds[Station].File)) return;
	const FFileStation& F = Files[Kinds[Station].File];
	TArray<USoundWave*> Waves;
	double Total = 0.0;
	for (const FString& P : F.Tracks) { USoundWave* S = LoadTrack(P); Waves.Add(S); Total += S ? FMath::Max(S->Duration, 1.0f) : 0.0; }
	if (Total <= 1.0) return;
	double T = FMath::Fmod(StationClock, Total);
	int32 I = 0;
	for (; I < Waves.Num(); I++) { const double D = Waves[I] ? FMath::Max(Waves[I]->Duration, 1.0f) : 0.0; if (T < D) break; T -= D; }
	I = FMath::Clamp(I, 0, Waves.Num() - 1);
	if (!Waves[I]) return;
	if (!FileComp)
	{
		FileComp = UGameplayStatics::CreateSound2D(W, Waves[I], Vol, 1.0f, 0.0f, nullptr, false, false);
		if (FileComp) FileComp->bAutoDestroy = false;
	}
	if (!FileComp) return;
	FileComp->SetSound(Waves[I]);
	FileComp->SetVolumeMultiplier(Vol);
	FileComp->Play(float(T));
	PlayingTrack = I;
}

float UMXDriveRadio::Noise()
{
	Rng ^= Rng << 13; Rng ^= Rng >> 17; Rng ^= Rng << 5;
	return float(Rng & 0xFFFF) / 32768.0f - 1.0f;
}

// ---- MX FM: a 128 bpm loop in A minor (Am F C G), four on the floor, 16th arpeggios; every 8 bars a new pattern, every 4th section a
// breakdown (no drums). Mono, soft-clipped.
void UMXDriveRadio::FillSynth(int32 N, float Volume)
{
	TArray<int16> Pcm;
	Pcm.SetNumUninitialized(N);
	for (int32 K = 0; K < N; K++)
	{
		const int64 Step = int64(SampleT / StepSamples);
		const int32 S16 = int32(Step % 16);
		const int64 Bar = Step / 16;
		const int32 Ch = int32(Bar % 4);
		const int64 Section = Bar / 8;
		const uint32 H = uint32(Section * 2654435761u + 0x9E37u);
		const int32 Pat = int32(H % 3);
		const bool bBreak = (Section % 4) == 3;
		if (Step != LastStep)
		{
			LastStep = Step;
			const float R = Roots[Ch];
			const int32 Third = Minor[Ch] ? 3 : 4;
			if (!bBreak)
			{
				if (S16 % 4 == 0) { KickEnv = 1.0f; KickPh = 0.0f; }
				if (S16 == 4 || S16 == 12) SnareEnv = 1.0f;
				if (S16 % 2 == 1) HatEnv = (S16 % 4 == 2) ? 1.0f : 0.55f;
				if (S16 % 4 == 2) HatEnv = 1.0f;
			}
			const int32 B = BassPat[S16];
			if (B >= 0 && !bBreak) { BassF = Midi(R + B); BassEnv = 1.0f; }
			const int32 A = Arps[Pat][S16];
			if (A >= 0)
			{
				const int32 Deg[6] = { 0, Third, 7, 12, 12 + Third, 19 };
				LeadF = Midi(R + 24.0f + Deg[FMath::Clamp(A, 0, 5)]);
				LeadEnv = bBreak ? 0.7f : 1.0f;
			}
			PadF[0] = Midi(R + 12.0f); PadF[1] = Midi(R + 12.0f + Third); PadF[2] = Midi(R + 19.0f);
		}
		const float Dt = 1.0f / GRate;
		// drums
		const float KickF = 45.0f + 120.0f * KickEnv * KickEnv;
		KickPh += KickF * Dt;
		const float Kick = FMath::Sin(2.0f * UE_PI * KickPh) * KickEnv;
		KickEnv *= 0.99985f;
		const float Nz = Noise();
		SnLP += 0.35f * (Nz - SnLP);
		const float Snare = (Nz - SnLP * 0.5f) * SnareEnv + 0.35f * FMath::Sin(2.0f * UE_PI * 190.0f * float(SampleT) * Dt) * SnareEnv;
		SnareEnv *= 0.99975f;
		HatLP += 0.5f * (Nz - HatLP);
		const float Hat = (Nz - HatLP) * HatEnv;
		HatEnv *= 0.9992f;
		// bass: a filtered saw
		BassPh = FMath::Fmod(BassPh + BassF * Dt, 1.0f);
		const float Saw = 2.0f * BassPh - 1.0f;
		BassLP += (0.03f + 0.12f * BassEnv) * (Saw - BassLP);
		const float Bass = BassLP * (0.35f + 0.65f * BassEnv);
		BassEnv *= 0.99992f;
		// lead: a pulse arpeggio
		LeadPh = FMath::Fmod(LeadPh + LeadF * Dt, 1.0f);
		const float Pulse = LeadPh < 0.3f ? 1.0f : -1.0f;
		LeadLP += 0.18f * (Pulse - LeadLP);
		const float Lead = LeadLP * LeadEnv;
		LeadEnv *= 0.99982f;
		// pad: three detuned saws, dark
		Pad1 = FMath::Fmod(Pad1 + PadF[0] * 1.003f * Dt, 1.0f);
		Pad2 = FMath::Fmod(Pad2 + PadF[1] * 0.997f * Dt, 1.0f);
		Pad3 = FMath::Fmod(Pad3 + PadF[2] * 1.001f * Dt, 1.0f);
		PadLP += 0.02f * ((Pad1 + Pad2 + Pad3) * 2.0f / 3.0f - 1.0f - PadLP);
		float Mix = 0.85f * Kick + 0.28f * Snare + 0.10f * Hat + 0.42f * Bass + 0.14f * Lead + (bBreak ? 0.30f : 0.16f) * PadLP;
		Mix = Mix / (1.0f + FMath::Abs(Mix));   // soft clip
		Out += 0.5f * (Mix - Out);              // a touch of smoothing
		Pcm[K] = int16(FMath::Clamp(Out * Volume, -1.0f, 1.0f) * 30000.0f);
		SampleT += 1.0;
	}
	SynthWave->QueueAudio(reinterpret_cast<const uint8*>(Pcm.GetData()), N * sizeof(int16));
}

void UMXDriveRadio::Tick(float Dt, float Volume, bool bHold)
{
	Vol = FMath::Clamp(Volume, 0.0f, 2.0f);
	if (!bOn) return;
	if (SynthComp) SynthComp->SetPaused(bHold);
	if (FileComp) FileComp->SetPaused(bHold);
	if (IsMyMusic() && Player)
	{
		if (bHold) { if (Player->IsPlaying()) Player->Pause(); return; }
		if (MediaSound) MediaSound->SetVolumeMultiplier(Vol);
		if (Player->IsPlaying()) bMyStarted = true;
		else if (Player->IsReady() && !bMyStarted) Player->Play();
		else if (bMyStarted && !Player->IsPreparing() && !Player->IsBuffering()) NextTrack(+1);   // the song ended: the next one
		else if (!bMyStarted && (MyWaitS += Dt) > 8.0f) NextTrack(+1);                            // never started (no codec): skip it
		return;
	}
	if (bHold) return;
	if (Kinds.IsValidIndex(Station) && Kinds[Station].Kind == EKind::Synth && SynthWave && SynthComp)
	{
		const int32 Have = SynthWave->GetAvailableAudioByteCount() / 2;
		const int32 Want = int32(0.12f * GRate) - Have;
		if (Want > 0) FillSynth(Want, Vol * 0.8f);
		if (!SynthComp->IsPlaying()) SynthComp->Play();
	}
	else if (Kinds.IsValidIndex(Station) && Kinds[Station].Kind == EKind::File && FileComp)
	{
		FileComp->SetVolumeMultiplier(Vol);
		if (!FileComp->IsPlaying() && PlayingTrack >= 0 && GetWorld()) PlayFileAt(GetWorld()->GetTimeSeconds() + Station * 97.0 + 0.05);   // the next song
	}
}
