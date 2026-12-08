// MXRaceEventFormat.cpp - VEHICLES 2026-11-12 (Johnny: "motos should be 2 moto format for mx and tripple crown for sx"; "knobby bikes
// shouldnt be on sm courses"). Part of UMXRaceEventsSubsystem.
//   EVENTS (MXVenueModel.h): MX / SM = moto 1 + moto 2 in consecutive schedule slots (+ Best Whip where an MX track has a whip jump),
//   SX = the Triple Crown, main 1 / 2 / 3. Every race's finishing order (the numbers', or the real riders' / the player's race) is reported
//   here; at the event's last race the OVERALL is made (MX / SM: moto points 25-22-20-18-16-15.., the last moto breaks a tie; SX: lowest sum of
//   positions, a missed main = last + 1, the last main breaks a tie) -> the leaderboard (a win = an overall win) and the wallet (top 3 paid on
//   the OVERALL; the holeshot stays per moto / main). Phone and HUD: "Moto 1 of 2" / "Main 2 of 3" and the running overall.
//   COURSE TYPES: a venue's course type comes from its layout name (..._SX, ..._SM / Suika_SM); supermoto venues take supermoto bikes only
//   (AI and sign-up), MX / SX venues knobby MX bikes only; a sign-up on the wrong type is refused with a phone message naming the right one.
#include "MXRaceEvents.h"
#include "MXLeaderboard.h"
#include "MXWalletCall.h"
#include "../v2/MXRaceHud.h"
#include "../v2/MXVehicleComponent.h"
#include "Engine/World.h"

mxvr::ECourse UMXRaceEventsSubsystem::CourseOf(const FString& Layout) const
{
	const int32 I = FindTrack(Layout);
	return Tracks.IsValidIndex(I) ? Tracks[I].Course : mxvr::CourseFromName(TCHAR_TO_UTF8(*Layout));
}

// the bikes a course takes: supermoto bikes (17 in wheels, slicks) on SM, knobby MX bikes on MX / SX
bool UMXRaceEventsSubsystem::IsSupermotoVehicle(const FString& VehicleId) { return VehicleId == TEXT("SM450") || VehicleId == TEXT("SplatSM"); }
FString UMXRaceEventsSubsystem::WrongBikeText(const FString& Layout, const FString& VehicleId) const
{
	const mxvr::ECourse C = CourseOf(Layout);
	bool bBike = false;
	for (int32 V = 0; V < UMXVehicleComponent::GetVehicleCount(); V++)
		if (UMXVehicleComponent::GetVehicleDef(V).Id == VehicleId) { bBike = UMXVehicleComponent::GetVehicleDef(V).Kind == EMXVehicleKind::Bike; break; }
	const bool bSM = IsSupermotoVehicle(VehicleId);
	const FString Where = Layout.Replace(TEXT("_"), TEXT(" "));
	if (C == mxvr::ECourse::SM && !bSM) return FString::Printf(TEXT("%s is a supermoto track: ride a supermoto (the MSM 450SM) to sign up"), *Where);
	if (C != mxvr::ECourse::SM && (!bBike || bSM)) return FString::Printf(TEXT("%s is a %s track: ride a motocross bike (knobby tyres) to sign up"), *Where, C == mxvr::ECourse::SX ? TEXT("supercross") : TEXT("motocross"));
	return FString();
}

FString UMXRaceEventsSubsystem::RoundText(int32 I, int64 K) const
{
	if (!Tracks.IsValidIndex(I)) return FString();
	const mxvr::Track& T = Tracks[I];
	const int32 M = T.MotoOf(K);
	if (M <= 0) return FString();
	return T.Course == mxvr::ECourse::SX ? FString::Printf(TEXT("Main %d of %d"), M, T.EventRaces()) : FString::Printf(TEXT("Moto %d of %d"), M, T.EventRaces());
}

// the event's standings so far: each entrant's positions in the races reported; empty = none reported yet
bool UMXRaceEventsSubsystem::EventStandings(int32 I, int64 Ev, TArray<FString>& OutNames, TArray<TArray<int32>>& OutPos, int32& OutRaces) const
{
	if (!Tracks.IsValidIndex(I)) return false;
	const mxvr::Track& T = Tracks[I];
	OutNames.Reset(); OutPos.Reset(); OutRaces = 0;
	for (int32 r = 0; r < T.EventRaces(); r++)
	{
		const TArray<FString>* O = RaceOrders.Find(FString::Printf(TEXT("%s#%lld"), *Venues[I].Name, T.FirstOf(Ev) + r));
		if (!O) break;
		OutRaces = r + 1;
		for (int32 p = 0; p < O->Num(); p++)
		{
			int32 e = OutNames.IndexOfByKey((*O)[p]);
			if (e == INDEX_NONE) { e = OutNames.Add((*O)[p]); OutPos.AddDefaulted(); }
			OutPos[e].SetNum(r + 1); OutPos[e][r] = p + 1;
		}
		for (TArray<int32>& Pz : OutPos) Pz.SetNum(r + 1);   // absent from this race = 0
	}
	return OutRaces > 0;
}

TArray<FString> UMXRaceEventsSubsystem::OverallNames(int32 I, int64 Ev, int32* OutRaces) const
{
	TArray<FString> Names; TArray<TArray<int32>> Pos; int32 Races = 0;
	TArray<FString> Out;
	if (!EventStandings(I, Ev, Names, Pos, Races)) return Out;
	std::vector<std::vector<int>> P;
	for (const TArray<int32>& Pz : Pos) { std::vector<int> v; for (int32 x : Pz) v.push_back(x); P.push_back(v); }
	for (int e : mxvr::Overall(Tracks[I].Course, P, Tracks[I].Racers + 1)) Out.Add(Names[e]);
	if (OutRaces) *OutRaces = Races;
	return Out;
}

FString UMXRaceEventsSubsystem::OverallText(int32 I, int64 K, const FString& Me) const
{
	if (!Tracks.IsValidIndex(I) || Tracks[I].MotoOf(K) <= 0) return FString();
	int32 Races = 0;
	const TArray<FString> O = OverallNames(I, Tracks[I].EventOf(K), &Races);
	if (O.Num() == 0) return FString();
	FString S = FString::Printf(TEXT("overall after %s %d:"), Tracks[I].Course == mxvr::ECourse::SX ? TEXT("main") : TEXT("moto"), Races);
	for (int32 p = 0; p < O.Num() && p < 3; p++) S += FString::Printf(TEXT(" %d %s"), p + 1, *O[p]);
	const int32 Mine = Me.IsEmpty() ? INDEX_NONE : O.IndexOfByKey(Me);
	if (Mine >= 3) S += FString::Printf(TEXT(" ... %d you"), Mine + 1);
	return S;
}

// a race's finishing order (names): the numbers' (CommitModelRace), the track riders' (UMXVenueRidersSubsystem), the player's race
// (ReportPlayerRace). The event's last race -> the overall.
void UMXRaceEventsSubsystem::ReportRace(const FString& Layout, int64 K, const TArray<FString>& Order)
{
	const int32 I = FindTrack(Layout);
	if (!Tracks.IsValidIndex(I) || Order.Num() == 0) return;
	const FString Key = FString::Printf(TEXT("%s#%lld"), *Layout, K);
	if (RaceOrders.Contains(Key)) return;   // reported once (the real one comes first: the numbers skip a race ridden for real)
	RaceOrders.Add(Key, Order);
	LastWinner.Add(Layout, Order[0]);
	const mxvr::Track& T = Tracks[I];
	UE_LOG(LogTemp, Warning, TEXT("MXRace %s %s (%lld): %s"), *Layout, *RoundText(I, K), K, *FString::Join(Order, TEXT(", ")));
	if (T.MotoOf(K) == T.EventRaces()) FinishEvent(I, T.EventOf(K));
}

void UMXRaceEventsSubsystem::FinishEvent(int32 I, int64 Ev)
{
	int32 Races = 0;
	const TArray<FString> O = OverallNames(I, Ev, &Races);
	if (O.Num() == 0) return;
	const FString Layout = Venues[I].Name;
	TArray<bool> AI;
	const UMXLeaderboardSubsystem* LBc = UMXLeaderboardSubsystem::Get(GetWorld());
	const FString Me = LBc ? LBc->GetPlayerName() : FString(TEXT("Johnny"));
	for (const FString& N : O) AI.Add(N != Me);
	if (UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(GetWorld())) LB->RecordRace(MapName + TEXT("/") + Layout, O, AI);   // a win = an overall win
	LastOverall.Add(Layout, O[0]);
	const int32 Mine = O.IndexOfByKey(Me);
	FString Pay;
	if (Mine != INDEX_NONE)   // he rode at least one race of it: the wallet on the OVERALL (top 3 paid)
	{
		const bool bPaid = MXWallet::Call(GetWorld(), TEXT("AwardRaceFinish"), { MXWallet::Int(TEXT("Position"), Mine + 1), MXWallet::Int(TEXT("Racers"), O.Num()) });
		MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("%s overall: you were %d of %d"), *Layout.Replace(TEXT("_"), TEXT(" ")), Mine + 1, O.Num()));
		Pay = FString::Printf(TEXT(", the player %d of %d%s"), Mine + 1, O.Num(), bPaid ? TEXT(" (wallet)") : TEXT(" (no wallet yet)"));
		FMXRaceHud& H = MXRaceHud::Edit(MXRaceHud::LocalId());
		H.OverallText = FString::Printf(TEXT("OVERALL: %d of %d (winner %s)"), Mine + 1, O.Num(), *O[0]);
	}
	UE_LOG(LogTemp, Warning, TEXT("MXRace %s OVERALL (%s, %d races): %s%s"), *Layout, Tracks[I].Course == mxvr::ECourse::SX ? TEXT("Triple Crown") : TEXT("2 motos"), Races, *FString::Join(O, TEXT(", ")), *Pay);
}

// the player's race (UMXAIRidersSubsystem::FinishRace): its order (his name among the AI's) -> this event
void UMXRaceEventsSubsystem::ReportPlayerRace(const TArray<FString>& Order)
{
	const FMXRaceEvent* E = Active != NAME_None ? FindC(Active) : nullptr;
	if (!E) return;
	const int32 I = FindTrack(E->Layout);
	if (!Tracks.IsValidIndex(I)) return;
	FString A, B;
	int64 K = mxvr::StateAt(Tracks[I], ClockNow()).K;
	if (Active.ToString().Split(TEXT("_k"), &A, &B)) K = FCString::Atoi64(*B);
	ReportRace(E->Layout, K, Order);
}

FString UMXRaceEventsSubsystem::PlayerRoundText() const
{
	const FMXRaceEvent* E = Active != NAME_None ? FindC(Active) : nullptr;
	if (!E) return FString();
	FString A, B; int64 K = -1;
	if (Active.ToString().Split(TEXT("_k"), &A, &B)) K = FCString::Atoi64(*B);
	return RoundText(FindTrack(E->Layout), K);
}

FString UMXRaceEventsSubsystem::PlayerOverallText() const
{
	const FMXRaceEvent* E = Active != NAME_None ? FindC(Active) : nullptr;
	if (!E) return FString();
	FString A, B; int64 K = -1;
	if (Active.ToString().Split(TEXT("_k"), &A, &B)) K = FCString::Atoi64(*B);
	const UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(GetWorld());
	return OverallText(FindTrack(E->Layout), K, LB ? LB->GetPlayerName() : FString());
}
