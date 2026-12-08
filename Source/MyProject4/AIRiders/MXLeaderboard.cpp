// MXLeaderboard.cpp - VEHICLES 2026-11-11: see MXLeaderboard.h
#include "MXLeaderboard.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ConfigCacheIni.h"
#include "../v2/MXTimingComponent.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXFacts.h"

namespace MXBoard
{
	static const TCHAR* Names[] = { TEXT("Dakota Reyes"), TEXT("Max Kowalski"), TEXT("Tyler Brandt"), TEXT("Jesse Moreau"), TEXT("Cody Hale"),
	                                TEXT("Luca Ferri"), TEXT("Ryan Okafor"), TEXT("Sam Lindqvist"), TEXT("Nico Alvarez"), TEXT("Brody Walsh"),
	                                TEXT("Kai Tanaka"), TEXT("Austin Pike") };
	static FString File() { return FPaths::ProjectSavedDir() / TEXT("MXLeaderboard.txt"); }
	static constexpr int32 Keep = 10;
}

FString UMXLeaderboardSubsystem::AIRacerName(int32 Index)
{
	const int32 N = UE_ARRAY_COUNT(MXBoard::Names);
	return MXBoard::Names[((Index % N) + N) % N];
}

FString UMXLeaderboardSubsystem::LapText(double S)
{
	const int32 M = int32(S / 60.0);
	return FString::Printf(TEXT("%d:%05.2f"), M, S - M * 60.0);
}

UMXLeaderboardSubsystem* UMXLeaderboardSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UMXLeaderboardSubsystem>() : nullptr;
}

void UMXLeaderboardSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Load();
	TWeakObjectPtr<UMXLeaderboardSubsystem> Weak(this);
	// NPC facts (read only): the last races and the boards
	MXFacts::Register(TEXT("race_results"), this, [Weak](UWorld*, TArray<FMXFact>& Out)
	{
		if (!Weak.IsValid()) return;
		const UMXLeaderboardSubsystem* B = Weak.Get();
		for (int32 i = 0; i < B->LastRaces.Num(); i++)
		{
			const FRace& R = B->LastRaces[i];
			if (R.Names.Num() == 0) continue;
			const int32 P = R.Names.IndexOfByKey(B->GetPlayerName());
			FMXFact F;
			F.Rank = i;
			F.AgeS = float((FDateTime::Now() - R.When).GetTotalSeconds());
			F.Text = FString::Printf(TEXT("The race at %s was won by %s"), *Track(R.Layout), *B->Who(R.Names[0]));
			if (P > 0) F.Text += FString::Printf(TEXT("; the player finished %d of %d"), P + 1, R.Names.Num());
			else if (P == 0) F.Text += FString::Printf(TEXT(", ahead of %d riders"), R.Names.Num() - 1);
			F.Text += TEXT(".");
			Out.Add(F);
		}
	});
	MXFacts::Register(TEXT("leaderboard"), this, [Weak](UWorld*, TArray<FMXFact>& Out)
	{
		if (!Weak.IsValid()) return;
		const UMXLeaderboardSubsystem* B = Weak.Get();
		const TArray<FMXBoardLap> L = B->GetTopLaps(FString(), 3);
		const FString T = Track(B->Resolve(FString()));
		int32 Rank = 0;
		if (L.Num() > 0)
		{
			Out.Add({ NAME_None, FString::Printf(TEXT("%s holds the %s lap record, %s on the %s."), *B->Who(L[0].Name), *T, *LapText(L[0].Seconds), *L[0].Bike), Rank++, 0.0f });
			for (int32 i = 1; i < L.Num(); i++)
				Out.Add({ NAME_None, FString::Printf(TEXT("%s is number %d on the %s lap board, %.1f seconds off the record."), *B->Who(L[i].Name), i + 1, *T, L[i].Seconds - L[0].Seconds), Rank++, 0.0f });
		}
		const TArray<FMXBoardRacer> W = B->GetTopRacers(3);
		for (int32 i = 0; i < W.Num(); i++)
			if (W[i].Wins > 0)
				Out.Add({ NAME_None, i == 0 ? FString::Printf(TEXT("%s has the most race wins, %d from %d races."), *B->Who(W[i].Name), W[i].Wins, W[i].Races)
				                            : FString::Printf(TEXT("%s has %d race wins."), *B->Who(W[i].Name), W[i].Wins), Rank++, 0.0f });
	});
	if (!IConsoleManager::Get().FindConsoleObject(TEXT("MXBoard.List")))
		CmdList = IConsoleManager::Get().RegisterConsoleCommand(TEXT("MXBoard.List"), TEXT("VEHICLES: print the leaderboards"),
			FConsoleCommandDelegate::CreateLambda([Weak]() { if (Weak.IsValid()) UE_LOG(LogTemp, Warning, TEXT("MXBoard %s"), *Weak->ListText()); }), ECVF_Default);
	if (!IConsoleManager::Get().FindConsoleObject(TEXT("MXBoard.Clear")))
		CmdClear = IConsoleManager::Get().RegisterConsoleCommand(TEXT("MXBoard.Clear"), TEXT("VEHICLES: clear the leaderboards"),
			FConsoleCommandDelegate::CreateLambda([Weak]() { if (Weak.IsValid()) Weak->ClearBoards(); }), ECVF_Default);
}

void UMXLeaderboardSubsystem::Deinitialize()
{
	MXFacts::Unregister(this);
	if (CmdList) IConsoleManager::Get().UnregisterConsoleObject(CmdList);
	if (CmdClear) IConsoleManager::Get().UnregisterConsoleObject(CmdClear);
	CmdList = CmdClear = nullptr;
	Super::Deinitialize();
}

FString UMXLeaderboardSubsystem::GetPlayerName() const
{
	FString N;
	if (GConfig) GConfig->GetString(TEXT("MXApex.Leaderboard"), TEXT("PlayerName"), N, GGameUserSettingsIni);
	return N.IsEmpty() ? FString(TEXT("Johnny")) : N;
}

bool UMXLeaderboardSubsystem::Enabled() const
{
	const UGameInstance* GI = GetGameInstance();
	const UWorld* W = GI ? GI->GetWorld() : nullptr;
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	const APawn* P = PC ? PC->GetPawn() : nullptr;
	const UMXVehicleComponent* VC = P ? P->FindComponentByClass<UMXVehicleComponent>() : nullptr;
	return !VC || VC->bLeaderboard;
}

void UMXLeaderboardSubsystem::Tick(float DeltaTime)
{
	UGameInstance* GI = GetGameInstance();
	UWorld* W = GI ? GI->GetWorld() : nullptr;
	if (!W || !W->IsGameWorld() || !W->HasBegunPlay()) return;
	const double Now = W->GetRealTimeSeconds();
	if (Now < NextPoll) return;
	NextPoll = Now + 0.25;
	const APlayerController* PC = W->GetFirstPlayerController();
	const APawn* P = PC ? PC->GetPawn() : nullptr;
	const UMXTimingComponent* TC = P ? P->FindComponentByClass<UMXTimingComponent>() : nullptr;
	if (!TC || TC->LayoutNameOut.IsEmpty()) return;
	FString Map = W->GetMapName();
	Map.RemoveFromStart(W->StreamingLevelsPrefix);
	CurrentLayout = Map + TEXT("/") + TC->LayoutNameOut;
	const FString Key = CurrentLayout + TEXT("/") + TC->BikeId;
	if (Key != SeenKey) { SeenKey = Key; SeenLapS = TC->LastLapS; return; }   // a new layout / bike / map: the lap already shown is not new
	if (TC->LastLapS != SeenLapS)
	{
		SeenLapS = TC->LastLapS;
		if (TC->bLastLapValid && TC->LastLapS > 5.0 && Enabled())
			RecordLap(CurrentLayout, GetPlayerName(), TC->LastLapS, TC->BikeId, false);
	}
}

FString UMXLeaderboardSubsystem::Resolve(const FString& Layout) const
{
	if (Layout.IsEmpty()) return CurrentLayout;
	if (Laps.Contains(Layout)) return Layout;
	if (CurrentLayout.EndsWith(TEXT("/") + Layout)) return CurrentLayout;   // just the layout name: the current map first
	for (const auto& It : Laps)
		if (It.Key.EndsWith(TEXT("/") + Layout)) return It.Key;
	return Layout;
}

void UMXLeaderboardSubsystem::RecordLap(const FString& Layout, const FString& Name, double Seconds, const FString& Bike, bool bAI)
{
	if (Layout.IsEmpty() || Name.IsEmpty() || Seconds <= 0.0) return;
	TArray<FMXBoardLap>& B = Laps.FindOrAdd(Layout);
	const int32 Old = B.IndexOfByPredicate([&](const FMXBoardLap& L) { return L.Name == Name; });
	if (Old != INDEX_NONE && B[Old].Seconds <= Seconds) return;   // one best per name
	if (Old != INDEX_NONE) B.RemoveAt(Old);
	FMXBoardLap L;
	L.Name = Name; L.Seconds = Seconds; L.Bike = Bike; L.bAI = bAI; L.When = FDateTime::Now().ToIso8601();
	B.Add(L);
	B.Sort([](const FMXBoardLap& A, const FMXBoardLap& C) { return A.Seconds < C.Seconds; });
	if (B.Num() > MXBoard::Keep) B.SetNum(MXBoard::Keep);
	const int32 Pos = B.IndexOfByPredicate([&](const FMXBoardLap& X) { return X.Name == Name; });
	if (Pos != INDEX_NONE)
		UE_LOG(LogTemp, Warning, TEXT("MXBoard lap: %s %s on %s (%s) - P%d on the board"), *Name, *LapText(Seconds), *Layout, *Bike, Pos + 1);
	Save();
}

void UMXLeaderboardSubsystem::RecordRace(const FString& Layout, const TArray<FString>& OrderNames, const TArray<bool>& OrderAI)
{
	if (!Enabled()) return;
	for (int32 i = 0; i < OrderNames.Num(); i++)
	{
		FMXBoardRacer& R = Racers.FindOrAdd(OrderNames[i]);
		R.Name = OrderNames[i];
		R.bAI = OrderAI.IsValidIndex(i) && OrderAI[i];
		R.Races++;
		if (i == 0) R.Wins++;
		if (i < 3) R.Podiums++;
	}
	LastRaces.Insert({ Layout, OrderNames, OrderAI, FDateTime::Now() }, 0);
	if (LastRaces.Num() > 5) LastRaces.SetNum(5);
	UE_LOG(LogTemp, Warning, TEXT("MXBoard race on %s: %s"), *Layout, *FString::Join(OrderNames, TEXT(", ")));
	Save();
}

void UMXLeaderboardSubsystem::ClearBoards()
{
	Laps.Reset(); Racers.Reset(); LastRaces.Reset(); Save();
	UE_LOG(LogTemp, Warning, TEXT("MXBoard cleared"));
}

TArray<FMXBoardLap> UMXLeaderboardSubsystem::GetTopLaps(const FString& Layout, int32 N) const
{
	TArray<FMXBoardLap> Out;
	if (const TArray<FMXBoardLap>* B = Laps.Find(Resolve(Layout)))
		for (int32 i = 0; i < B->Num() && i < N; i++)
		{
			FMXBoardLap L = (*B)[i];
			L.Text = FString::Printf(TEXT("%s  %s  %s%s"), *LapText(L.Seconds), *L.Name, *L.Bike, L.bAI ? TEXT(" (race pace)") : TEXT(""));
			Out.Add(L);
		}
	return Out;
}

TArray<FMXBoardRacer> UMXLeaderboardSubsystem::GetTopRacers(int32 N) const
{
	TArray<FMXBoardRacer> Out;
	Racers.GenerateValueArray(Out);
	Out.Sort([](const FMXBoardRacer& A, const FMXBoardRacer& B)
		{ return A.Wins != B.Wins ? A.Wins > B.Wins : (A.Podiums != B.Podiums ? A.Podiums > B.Podiums : A.Races < B.Races); });
	if (Out.Num() > N) Out.SetNum(N);
	for (FMXBoardRacer& R : Out)
		R.Text = FString::Printf(TEXT("%s  %d win%s, %d podium%s, %d race%s"), *R.Name, R.Wins, R.Wins == 1 ? TEXT("") : TEXT("s"),
		                         R.Podiums, R.Podiums == 1 ? TEXT("") : TEXT("s"), R.Races, R.Races == 1 ? TEXT("") : TEXT("s"));
	return Out;
}

TArray<FString> UMXLeaderboardSubsystem::GetLayouts() const
{
	TArray<FString> K;
	Laps.GetKeys(K);
	K.Sort();
	return K;
}

FString UMXLeaderboardSubsystem::Track(const FString& Layout)
{
	FString T = Layout;
	T.Split(TEXT("/"), nullptr, &T);
	return T.Replace(TEXT("_"), TEXT(" "));
}

FString UMXLeaderboardSubsystem::GetLeaderText(const FString& Layout) const
{
	const FString Key = Resolve(Layout);
	FString Track = Key;
	Track.Split(TEXT("/"), nullptr, &Track);
	Track.ReplaceInline(TEXT("_"), TEXT(" "));
	FString Out;
	const TArray<FMXBoardLap> L = GetTopLaps(Key, 2);
	if (L.Num() > 0)
	{
		Out = FString::Printf(TEXT("%s holds the %s lap record, %s on the %s."), *L[0].Name, *Track, *LapText(L[0].Seconds), *L[0].Bike);
		if (L.Num() > 1) Out += FString::Printf(TEXT(" %s is next, %.1f seconds back."), *L[1].Name, L[1].Seconds - L[0].Seconds);
	}
	else if (!Track.IsEmpty()) Out = FString::Printf(TEXT("Nobody has set a lap record at %s yet."), *Track);
	const TArray<FMXBoardRacer> R = GetTopRacers(1);
	if (R.Num() > 0 && R[0].Wins > 0)
		Out += FString::Printf(TEXT("%sMost race wins: %s with %d."), Out.IsEmpty() ? TEXT("") : TEXT(" "), *R[0].Name, R[0].Wins);
	return Out;
}

FString UMXLeaderboardSubsystem::ListText() const
{
	FString S = FString::Printf(TEXT("%d lap boards, %d racers (now on %s):"), Laps.Num(), Racers.Num(), *CurrentLayout);
	for (const FString& K : GetLayouts())
	{
		S += TEXT("\n  ") + K + TEXT(":");
		for (const FMXBoardLap& L : GetTopLaps(K, 5)) S += TEXT("  [") + L.Text + TEXT("]");
	}
	for (const FMXBoardRacer& R : GetTopRacers(8)) S += TEXT("\n  ") + R.Text;
	S += TEXT("\n  NPC: ") + GetLeaderText(FString());
	// every NPC fact (MXFacts: the race events', the boards' and any other session's topics) as WORLD LIFE's prompt gets them
	const UGameInstance* GI = GetGameInstance();
	if (UWorld* W = GI ? GI->GetWorld() : nullptr) S += TEXT("\n  FACTS:\n") + MXFacts::Text(W, 5);
	return S;
}

void UMXLeaderboardSubsystem::Load()
{
	TArray<FString> Lines;
	if (!FFileHelper::LoadFileToStringArray(Lines, *MXBoard::File())) return;
	for (const FString& Ln : Lines)
	{
		TArray<FString> C;
		Ln.ParseIntoArray(C, TEXT("\t"), false);
		if (C.Num() >= 7 && C[0] == TEXT("LAP"))
		{
			FMXBoardLap L;
			L.Name = C[2]; L.Seconds = FCString::Atod(*C[3]); L.Bike = C[4]; L.bAI = C[5] == TEXT("1"); L.When = C[6];
			Laps.FindOrAdd(C[1]).Add(L);
		}
		else if (C.Num() >= 4 && C[0] == TEXT("RACE"))
		{
			FRace R; R.Layout = C[1]; FDateTime::ParseIso8601(*C[2], R.When);
			TArray<FString> P; C[3].ParseIntoArray(P, TEXT(";"));
			for (const FString& X : P) { FString N, A; if (X.Split(TEXT("|"), &N, &A)) { R.Names.Add(N); R.AI.Add(A == TEXT("1")); } }
			if (LastRaces.Num() < 5) LastRaces.Add(R);
		}
		else if (C.Num() >= 6 && C[0] == TEXT("RACER"))
		{
			FMXBoardRacer R;
			R.Name = C[1]; R.Wins = FCString::Atoi(*C[2]); R.Podiums = FCString::Atoi(*C[3]); R.Races = FCString::Atoi(*C[4]); R.bAI = C[5] == TEXT("1");
			Racers.Add(R.Name, R);
		}
	}
	for (auto& It : Laps) It.Value.Sort([](const FMXBoardLap& A, const FMXBoardLap& C) { return A.Seconds < C.Seconds; });
}

void UMXLeaderboardSubsystem::Save() const
{
	FString S = TEXT("# MX Apex leaderboards (VEHICLES' MXLeaderboard). LAP layout name seconds bike ai when / RACER name wins podiums races ai\n");
	for (const auto& It : Laps)
		for (const FMXBoardLap& L : It.Value)
			S += FString::Printf(TEXT("LAP\t%s\t%s\t%.3f\t%s\t%d\t%s\n"), *It.Key, *L.Name, L.Seconds, *L.Bike, L.bAI ? 1 : 0, *L.When);
	for (const auto& It : Racers)
		S += FString::Printf(TEXT("RACER\t%s\t%d\t%d\t%d\t%d\n"), *It.Value.Name, It.Value.Wins, It.Value.Podiums, It.Value.Races, It.Value.bAI ? 1 : 0);
	for (const FRace& R : LastRaces)
	{
		TArray<FString> P;
		for (int32 i = 0; i < R.Names.Num(); i++) P.Add(R.Names[i] + TEXT("|") + (R.AI.IsValidIndex(i) && R.AI[i] ? TEXT("1") : TEXT("0")));
		S += FString::Printf(TEXT("RACE\t%s\t%s\t%s\n"), *R.Layout, *R.When.ToIso8601(), *FString::Join(P, TEXT(";")));
	}
	FFileHelper::SaveStringToFile(S, *MXBoard::File(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}
