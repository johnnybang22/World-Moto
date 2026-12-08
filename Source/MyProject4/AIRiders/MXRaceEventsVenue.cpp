// MXRaceEventsVenue.cpp - VEHICLES 2026-11-11: TRACK RACES (COORD for Johnny: "i want every track every 20 min riders line up at gates for
// a race ... during downtime practice"; "make sure the clock doesnt reset while not rendering npc riders, so people can expect patterns";
// "go to an official stand and sign up. first come first serve, humans will take spots of npc riders").
// UMXRaceEventsSubsystem's venue mode (UMXVehicleComponent::bVenueRaces, default ON; OFF = the old random race events): every known track
// runs MXVenueModel.h's schedule ON THE WORLD CLOCK (MXClock: game time, which pauses with the game and starts at 08:00 on a map load), so
// race N at a track has a fixed game time whether or not anyone is there - the same pattern every session. This file: the phone's event
// list, sign-up (entry lists), results (the leaderboard, the NPC facts) and race control for every track not drawn as tier A
// (MXRaceFlags.h). The riders you SEE are UMXVenueRidersSubsystem's (MXVenueRiders.h). CSV: MXRaceC.
#include "MXRaceEvents.h"
#include "MXLeaderboard.h"
#include "MXAIRidersSubsystem.h"
#include "MXVenueRiders.h"
#include "../v2/MXRaceFlags.h"
#include "../v2/MXRaceHud.h"
#include "../v2/MXClock.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXTimingComponent.h"
#include "../v2/MXTrackLayout.h"
#include "Components/SplineComponent.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CsvProfiler.h"

double UMXRaceEventsSubsystem::ClockOffsetS = 0.0;

// the world clock in seconds (game time at the real-time rate: 24 game hours = MXClock's day length); + the test skip
double UMXRaceEventsSubsystem::ClockNow() const
{
	const double Day = FMath::Max(MXClock::State().DayLengthS, 1.0);
	return MXClock::Total(GetWorld()) * Day / 24.0 + ClockOffsetS;
}

// test only: the clock on (never back) to the start of that phase of that track; returns the seconds skipped (-1 = no such track / phase)
double UMXRaceEventsSubsystem::SkipTo(const FString& Phase, const FString& Layout)
{
	const int32 I = Layout.IsEmpty() ? 0 : FindTrack(Layout);
	if (!Tracks.IsValidIndex(I)) return -1.0;
	const double T0 = ClockNow();
	const mxvr::EPhase Now = mxvr::StateAt(Tracks[I], T0).Phase;
	for (double D = 1.0; D < Tracks[I].IntervalS * 2.0; D += 1.0)
	{
		const mxvr::EPhase P = mxvr::StateAt(Tracks[I], T0 + D).Phase;
		if (P != Now && Phase.Equals(UTF8_TO_TCHAR(mxvr::PhaseName(P)), ESearchCase::IgnoreCase)) { ClockOffsetS += D; NextModelAt = 0.0; return D; }
	}
	return -1.0;
}

static FAutoConsoleCommandWithWorldAndArgs GMXVenueSkipCmd(TEXT("MXVenue.Skip"), TEXT("VEHICLES track races (test): MXVenue.Skip <practice|gather|staged|race|results> [layout]: the race clock on to that phase"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		UMXRaceEventsSubsystem* S = W ? W->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr;
		if (!S || Args.Num() == 0) return;
		const double D = S->SkipTo(Args[0], Args.Num() > 1 ? Args[1] : FString());
		UE_LOG(LogTemp, Warning, TEXT("MXVenue skip to %s: %.0f s on (offset now %.0f s)"), *Args[0], D, UMXRaceEventsSubsystem::ClockOffsetS);
	}));
static FAutoConsoleCommandWithWorldAndArgs GMXVenueSignUpCmd(TEXT("MXVenue.SignUp"), TEXT("VEHICLES track races: sign the player up for the next race at <layout> (none = the nearest)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		UMXRaceEventsSubsystem* S = W ? W->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr;
		if (!S) return;
		const APlayerController* PC = W->GetFirstPlayerController();
		const FVector P = PC && PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector::ZeroVector;
		const bool bOk = Args.Num() ? S->SignUp(Args[0]) : !S->SignUpNearest(P).IsNone();
		UE_LOG(LogTemp, Warning, TEXT("MXVenue sign-up %s: %s"), Args.Num() ? *Args[0] : TEXT("(nearest)"), bOk ? TEXT("in") : TEXT("refused (closed / full / no track)"));
	}));

int32 UMXRaceEventsSubsystem::FindTrack(const FString& Layout) const
{
	for (int32 I = 0; I < Venues.Num() && I < Tracks.Num(); I++) if (Venues[I].Name == Layout) return I;
	return INDEX_NONE;
}

FString UMXRaceEventsSubsystem::TrackLayout(int32 I) const { return Venues.IsValidIndex(I) ? Venues[I].Name : FString(); }
FVector UMXRaceEventsSubsystem::TrackGate(int32 I) const { return Venues.IsValidIndex(I) ? Venues[I].Gate : FVector::ZeroVector; }

void UMXRaceEventsSubsystem::NoteRealResult(const FString& Layout, int64 K)
{
	RealResults.Add(FString::Printf(TEXT("%s#%lld"), *Layout, K));
}

// ---- ENTRY LISTS: per race, the humans signed up (first come first served); each takes the place of the last AI rider on the list
bool UMXRaceEventsSubsystem::SignUp(const FString& Layout)
{
	const UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(GetWorld());
	return SignUpPlayer(Layout, MXRaceHud::LocalId(), LB ? LB->GetPlayerName() : FString(TEXT("Johnny")));
}

// entries are by PLAYER ID (server-authoritative data, multiplayer from the start); the name is for lists and results
bool UMXRaceEventsSubsystem::SignUpPlayer(const FString& Layout, const FString& PlayerId, const FString& DisplayName)
{
	const int32 I = FindTrack(Layout);
	if (!Tracks.IsValidIndex(I) || PlayerId.IsEmpty()) return false;
	const mxvr::TrackState S = mxvr::StateAt(Tracks[I], ClockNow());
	if (S.Phase != mxvr::EPhase::Practice && S.Phase != mxvr::EPhase::Gather) return false;   // closes at staging
	if (PlayerId == MXRaceHud::LocalId())   // the right bike for the course (supermoto on SM, knobby MX on MX / SX)
		if (const UMXVehicleComponent* PV = FindPlayerVehicle())
		{
			const FString Why = WrongBikeText(Layout, PV->GetAppliedId());
			if (!Why.IsEmpty()) { MXPhone::Notify(TEXT("races"), Why); UE_LOG(LogTemp, Warning, TEXT("MXVenue sign-up refused: %s"), *Why); return false; }
		}
	for (TPair<FString, TArray<FString>>& E : Entries) E.Value.Remove(PlayerId);   // one race at a time
	TArray<FString>& L = Entries.FindOrAdd(FString::Printf(TEXT("%s#%lld"), *Layout, S.K));
	if (L.Num() >= Tracks[I].Racers) return false;   // full: every place taken by a human
	L.AddUnique(PlayerId);
	PlayerNames.Add(PlayerId, DisplayName.IsEmpty() ? PlayerId : DisplayName);
	const bool bWhip = S.Kind == mxvr::EKind::Whip;
	if (PlayerId == MXRaceHud::LocalId())   // this machine's player: the phone + the waypoint (the gate, or a contest's jump)
	{
		JoinedVenueId = FName(*FString::Printf(TEXT("t%d_k%lld"), I, S.K));
		const FWhipJump* J = WhipJumps.Find(Layout);
		MXPhone::SetWaypoint(bWhip && J ? J->TakeOffCm : Venues[I].Gate, FString::Printf(TEXT("%s: %s"), bWhip ? TEXT("Best Whip") : TEXT("Race"), *Layout.Replace(TEXT("_"), TEXT(" "))));
		MXPhone::Notify(TEXT("races"), bWhip ? FString::Printf(TEXT("Signed up: Best Whip at %s - 3 jumps at the big jump while it runs"), *Layout.Replace(TEXT("_"), TEXT(" ")))
		                                     : FString::Printf(TEXT("Signed up: %s - be at the gate before staging"), *Layout.Replace(TEXT("_"), TEXT(" "))));
	}
	UE_LOG(LogTemp, Warning, TEXT("MXVenue sign-up: %s (%s) for %s %s %lld (%d humans)"), *PlayerId, *DisplayName, *Layout, UTF8_TO_TCHAR(mxvr::KindName(S.Kind)), S.K, L.Num());
	return true;
}

FName UMXRaceEventsSubsystem::SignUpNearest(FVector LocationCm)
{
	int32 Best = INDEX_NONE; double BestD = 1e18;
	for (int32 I = 0; I < Venues.Num() && I < Tracks.Num(); I++)
	{
		const double D = FVector::DistSquared2D(Venues[I].Gate, LocationCm);
		if (D < BestD) { BestD = D; Best = I; }
	}
	return Best != INDEX_NONE && SignUp(Venues[Best].Name) ? JoinedVenueId : NAME_None;
}

TArray<FString> UMXRaceEventsSubsystem::GetEntryList(const FString& Layout) const
{
	TArray<FString> Out;
	const int32 I = FindTrack(Layout);
	if (!Tracks.IsValidIndex(I)) return Out;
	const mxvr::Track& T = Tracks[I];
	const mxvr::TrackState S = mxvr::StateAt(T, ClockNow());
	if (const TArray<FString>* H = Entries.Find(FString::Printf(TEXT("%s#%lld"), *Layout, S.K)))
		for (const FString& Id : *H) Out.Add(PlayerNames.Contains(Id) ? PlayerNames[Id] : Id);
	const int32 Humans = Out.Num();
	for (int32 R = 0; R < T.Racers - Humans; R++) Out.Add(UTF8_TO_TCHAR(T.Name(R)));
	return Out;
}

int32 UMXRaceEventsSubsystem::HumansEntered(const FString& Layout, int64 K) const
{
	const TArray<FString>* H = Entries.Find(FString::Printf(TEXT("%s#%lld"), *Layout, K));
	return H ? H->Num() : 0;
}

// the model's tracks = the venues in their discovery order (a new one never moves the others' start times)
void UMXRaceEventsSubsystem::RefreshTracks(const UMXVehicleComponent* VC)
{
	const double Interval = FMath::Clamp(double(VC->VenueRaceIntervalMin), 5.0, 120.0) * 60.0;
	const int32 Racers = FMath::Clamp(VC->VenueRacers, 1, 16);
	bool bChanged = Tracks.Num() != Venues.Num();
	for (int32 I = 0; I < Venues.Num() && !bChanged; I++)
		bChanged = Tracks[I].IntervalS != Interval || Tracks[I].Racers != Racers || FMath::Abs(Tracks[I].LapM - FMath::Max(200.0, Venues[I].LapM > 0.0 ? Venues[I].LapM : 1500.0)) > 1.0 || Tracks[I].bWhipJump != HasWhipJump(Venues[I].Name);
	if (!bChanged) return;
	Tracks.SetNum(Venues.Num());
	for (int32 I = 0; I < Venues.Num(); I++)
		Tracks[I].Init(TCHAR_TO_UTF8(*(MapName + TEXT("/") + Venues[I].Name)), I, Venues[I].LapM > 0.0 ? Venues[I].LapM : 1500.0,
		               Venues[I].StartM > 0.0 ? Venues[I].StartM : 120.0, Racers, Interval);
	for (int32 I = 0; I < Venues.Num(); I++)
	{
		Tracks[I].bWhipJump = HasWhipJump(Venues[I].Name);   // Best Whip as an MX event's third slot there
		Tracks[I].Course = mxvr::CourseFromName(TCHAR_TO_UTF8(*Venues[I].Name));   // MX / SX / SM: the event format + the bikes
	}
}

static FString MXRV_Clock(double InS)
{
	const int32 S = FMath::Max(0, int32(InS));
	return FString::Printf(TEXT("%d:%02d"), S / 60, S % 60);
}

void UMXRaceEventsSubsystem::CommitModelRace(int32 I, int64 K)
{
	const mxvr::Track& T = Tracks[I];
	const FString Key = FString::Printf(TEXT("%s#%lld"), *Venues[I].Name, K);
	Entries.Remove(Key);   // that race is over: its entry list too
	if (RealResults.Contains(Key)) return;   // ridden for real (the player's race, or tier A's riders)
	UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(GetWorld());
	const mxvr::Race& R = mxvr::RaceOf(T, K);
	TArray<FString> Names; TArray<bool> AI;
	for (int32 i : R.Order) { Names.Add(UTF8_TO_TCHAR(T.Name(i))); AI.Add(true); }
	const bool bContest = R.Kind != mxvr::EKind::Race;
	const FString Lay = MapName + TEXT("/") + Venues[I].Name + (bContest ? TEXT(" (Best Whip)") : TEXT(""));
	if (LB)
	{
		if (bContest) LB->RecordRace(Lay, Names, AI);   // a race goes into its event's overall (ReportRace below)
		if (!bContest) for (int32 i = 0; i < T.Racers; i++)
			LB->RecordLap(Lay, UTF8_TO_TCHAR(T.Name(i)), R.R[size_t(i)].BestLapS, UMXAIRidersSubsystem::LookBikeName(i), true);
	}
	LastWinner.Add(Venues[I].Name, Names.Num() ? Names[0] : FString());
	if (!bContest) ReportRace(Venues[I].Name, K, Names);   // moto / main -> the event (its last race makes the overall)
	Entries.Remove(Key);
	UE_LOG(LogTemp, Warning, TEXT("MXRace track race %s (%lld, numbers): %s"), *Venues[I].Name, K, *FString::Join(Names, TEXT(", ")));
}

// race control from the numbers (every track not drawn as tier A)
void UMXRaceEventsSubsystem::WriteModelFlags(int32 I, const mxvr::Snapshot& X, double Now, double WorldNow)
{
	const mxvr::Track& T = Tracks[I];
	FMXTrackFlags F;
	F.Track = Venues[I].Name; F.LapM = T.LapM; F.Laps = X.S.Laps; F.Updated = WorldNow;
	const AMXTrackLayout* L = LayoutActors.FindRef(Venues[I].Name).Get();
	if (X.S.Phase == mxvr::EPhase::Race && X.R.Kind == mxvr::EKind::Race)
	{
		int32 Down = 0, Out = 0, Lead = 0, Fin = 0;
		double BestProg = -1.0;
		for (int32 i = 0; i < T.Racers; i++)
		{
			const mxvr::RiderState M = mxvr::RaceRiderAt(T, X.R, i, X.S.Tau);
			Fin += M.bFinished;
			if (M.bFinished) continue;
			Out++;
			Lead = FMath::Max(Lead, M.Lap + 1);
			if (M.Progress > BestProg)   // the leader on the track (the first not yet in)
			{
				BestProg = M.Progress;
				F.LeaderTrackM = M.bOnStartLane ? 0.0 : M.S;
				F.bLeaderHasLocation = L && L->Lap && !M.bOnStartLane;
				if (F.bLeaderHasLocation)
					F.LeaderLocation = L->Lap->GetLocationAtDistanceAlongSpline(float(M.S / FMath::Max(1.0, T.LapM) * L->Lap->GetSplineLength()), ESplineCoordinateSpace::World);
			}
			if (!M.bDown) continue;
			Down++;
			FMXFlagIncident In;
			In.Flag = EMXRaceFlag::Yellow; In.TrackM = M.bOnStartLane ? 0.0 : M.S; In.Rider = UTF8_TO_TCHAR(T.Name(i));
			// it went down this many seconds ago: the lap's crash start (the numbers know it exactly)
			const mxvr::RaceRider& RR = X.R.R[size_t(i)];
			const double T0 = M.Lap == 0 ? 0.0 : RR.Cum[size_t(M.Lap - 1)];
			const double Ride = FMath::Max(1e-6, RR.Cum[size_t(M.Lap)] - T0 - RR.DownS[size_t(M.Lap)]);
			In.Since = WorldNow - (X.S.Tau - (T0 + RR.DownAt[size_t(M.Lap)] * Ride));
			if (L && L->Lap && !M.bOnStartLane)
			{
				In.bHasLocation = true;
				In.Location = L->Lap->GetLocationAtDistanceAlongSpline(float(M.S / FMath::Max(1.0, T.LapM) * L->Lap->GetSplineLength()), ESplineCoordinateSpace::World);
			}
			F.Incidents.Add(In);
		}
		F.Lap = FMath::Min(Lead, X.S.Laps);
		F.Session = Fin > 0 ? EMXRaceFlag::Checkered : (X.S.Laps > 0 && Lead >= X.S.Laps ? EMXRaceFlag::White : EMXRaceFlag::Green);
		if (Out > 1 && Down * 2 >= Out) F.Session = EMXRaceFlag::Red;
	}
	else if (X.S.Phase == mxvr::EPhase::Results && X.R.Kind == mxvr::EKind::Race) { F.Session = EMXRaceFlag::Checkered; F.Lap = X.S.Laps; }
	MXRaceFlags::Set(F);
}

// once a second: every track's numbers -> the event list (sorted by start), results committed once, race control
void UMXRaceEventsSubsystem::TickVenueRaces(const UMXVehicleComponent* VC, double Now)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(MXRaceC);
	RefreshTracks(VC);
	CheckPlayerLeft(VC, Now);   // left the venue (teleport / vehicle switch / riding off): out of the race
	TickPlayers(Now);
	TickWhipJudges(Now);   // PHYSICS's whip judge on a contest player's bike, every frame
	if (Now < NextModelAt) return;
	NextModelAt = Now + 1.0;
	const double CNow = ClockNow();
	const UMXVenueRidersSubsystem* VR = GetWorld()->GetSubsystem<UMXVenueRidersSubsystem>();
	const int32 FlagTrack = VR ? VR->FlagTrack() : INDEX_NONE;
	TArray<FMXRaceEvent> Out;
	for (int32 I = 0; I < Tracks.Num(); I++)
	{
		const mxvr::Track& T = Tracks[I];
		const mxvr::Snapshot X = mxvr::Snap(T, CNow);
		const mxvr::TrackState& S = X.S;
		// results: the race that just finished (once; nothing older than this session is back-filled)
		const int64 DoneK = S.Phase == mxvr::EPhase::Results ? S.K : S.K - 1;
		int64& C = Committed.FindOrAdd(I, DoneK);
		if (DoneK > C) { C = DoneK; CommitModelRace(I, DoneK); }
		const FMXRaceEvent* ActiveE = Active != NAME_None ? FindC(Active) : nullptr;
		if (I != FlagTrack && !(ActiveE && ActiveE->Layout == Venues[I].Name)) WriteModelFlags(I, X, CNow, Now);
		FMXRaceEvent E;
		E.Id = FName(*FString::Printf(TEXT("t%d_k%lld"), I, S.K));
		E.Layout = Venues[I].Name;
		E.Location = Venues[I].Gate;
		E.StartsAt = Now + (S.StartsAt - CNow);
		E.Laps = S.Laps;
		E.Racers = T.Racers;   // the field: humans signed up take AI places
		E.Prize = 5000;
		const FString Name = Venues[I].Name.Replace(TEXT("_"), TEXT(" "));
		switch (S.Phase)
		{
		case mxvr::EPhase::Practice: E.State = EMXRaceEventState::Upcoming; break;
		case mxvr::EPhase::Gather: case mxvr::EPhase::Staged: E.State = EMXRaceEventState::Open; break;
		case mxvr::EPhase::Race: E.State = EMXRaceEventState::Running; break;
		default: E.State = EMXRaceEventState::Done; E.DoneAt = Now; break;
		}
		const int32 Humans = HumansEntered(Venues[I].Name, S.K);
		E.bContest = S.Kind != mxvr::EKind::Race;
		E.Title = E.bContest ? FString::Printf(TEXT("Best Whip at %s, %d riders, 3 jumps each%s"), *Name, T.Racers, Humans ? *FString::Printf(TEXT(" (%d signed up)"), Humans) : TEXT(""))
		                     : FString::Printf(TEXT("%s %d laps, %d riders%s"), *Name, E.Laps, T.Racers, Humans ? *FString::Printf(TEXT(" (%d signed up)"), Humans) : TEXT(""));
		if (!E.bContest) E.Title = FString::Printf(TEXT("%s %s - %s"), *E.Title, UTF8_TO_TCHAR(mxvr::CourseName(T.Course)), *RoundText(I, S.K));   // "... MX - Moto 1 of 2"
		if (S.Phase == mxvr::EPhase::Results) if (const FString* W = LastWinner.Find(Venues[I].Name)) if (!W->IsEmpty()) E.Title += FString::Printf(TEXT(" - won by %s"), **W);
		if (!E.bContest) { const FString Ov = OverallText(I, S.K, FString()); if (!Ov.IsEmpty()) E.Title += TEXT(" | ") + Ov; }
		if (S.Phase == mxvr::EPhase::Practice) E.Title += S.PhaseLeftS < 300.0 ? TEXT(" (sign-up open)") : TEXT(" (practice on)");
		if (S.Phase == mxvr::EPhase::Staged) E.Title += TEXT(" (sign-up closed)");
		E.bJoined = E.Id == JoinedVenueId;
		if (E.Id == Active) { if (const FMXRaceEvent* A = FindC(Active)) E = *A; }   // the player's race: as StartRace / EndRace keep it
		Out.Add(E);
	}
	Out.Sort([](const FMXRaceEvent& A, const FMXRaceEvent& B)
	{
		const int32 Ra = A.State == EMXRaceEventState::Running ? 0 : (A.State == EMXRaceEventState::Done ? 2 : 1);
		const int32 Rb = B.State == EMXRaceEventState::Running ? 0 : (B.State == EMXRaceEventState::Done ? 2 : 1);
		return Ra != Rb ? Ra < Rb : A.StartsAt < B.StartsAt;
	});
	// the phone: the running ones, the next 6, the just-finished; the player's own always
	TArray<FMXRaceEvent> Keep;
	int32 Up = 0;
	for (const FMXRaceEvent& E : Out)
		if (E.Id == Active || E.bJoined || E.State != EMXRaceEventState::Upcoming || Up++ < 6) Keep.Add(E);
	// a notification as a race opens its gate within 2 km of the player
	if (const AActor* O = VC->GetOwner())
		for (const FMXRaceEvent& E : Keep)
			if (E.State == EMXRaceEventState::Open && !Notified.Contains(E.Id) && FVector::Dist2D(O->GetActorLocation(), E.Location) < 200000.0)
			{
				Notified.Add(E.Id);
				MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("%s: riders to the gate, drop in %s"), *E.Layout.Replace(TEXT("_"), TEXT(" ")), *MXRV_Clock(E.StartsAt - Now)));
			}
	Events = Keep;
}

void UMXRaceEventsSubsystem::RefreshLayoutActors()
{
	LayoutActors.Reset();
	for (TActorIterator<AMXTrackLayout> It(GetWorld()); It; ++It) LayoutActors.Add(It->LayoutName.ToString(), *It);
	DetectWhipJumps();   // each new layout's biggest jump (Best Whip contests)
}

FString UMXRaceEventsSubsystem::VenueStatus() const
{
	const double CNow = ClockNow();
	FString S = FString::Printf(TEXT("%d tracks, every %.0f min, game time %s:"), Tracks.Num(), Tracks.Num() ? Tracks[0].IntervalS / 60.0 : 0.0, *MXClock::Text(GetWorld()));
	for (int32 I = 0; I < Tracks.Num(); I++)
	{
		const mxvr::TrackState X = mxvr::StateAt(Tracks[I], CNow);
		S += FString::Printf(TEXT(" | %s %s %s"), *Venues[I].Name, UTF8_TO_TCHAR(mxvr::PhaseName(X.Phase)),
		                     X.Phase == mxvr::EPhase::Race ? *FString::Printf(TEXT("%s in"), *MXRV_Clock(X.Tau)) : *FString::Printf(TEXT("drop in %s"), *MXRV_Clock(X.StartsAt - CNow)));
		if (const FMXTrackFlags* F = MXRaceFlags::Get(Venues[I].Name)) if (F->Session != EMXRaceFlag::None || F->Incidents.Num()) S += TEXT(" [") + MXRaceFlags::Describe(*F) + TEXT("]");
	}
	return S;
}

// ---- the test commands in track-race mode (PRODUCTION's tour: MXRace.Next, then MXRace.Join -1 / 0): the event list is rebuilt from the
// schedule every second, so "Next" = the race clock on (test offset, forward only) until the NEAREST track's next RACE (not a contest)
// drops in max(InSeconds, 60) s - sign-up open (gather) - and "Join" = sign up for that race by its id, before the list has caught up.
FName UMXRaceEventsSubsystem::VenueScheduleNow(double InSeconds)
{
	const UWorld* W = GetWorld();
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	const FVector P = PC && PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector::ZeroVector;
	int32 Best = INDEX_NONE; double BestD = 1e18;
	for (int32 I = 0; I < Venues.Num() && I < Tracks.Num(); I++)
	{
		const double D = FVector::DistSquared2D(Venues[I].Gate, P);
		if (D < BestD) { BestD = D; Best = I; }
	}
	if (Best == INDEX_NONE) return NAME_None;
	const mxvr::Track& T = Tracks[Best];
	const double Lead = FMath::Max(InSeconds, 60.0);
	const double CNow = ClockNow();
	int64 K = T.CycleAt(CNow + Lead);
	while (T.StartOf(K) < CNow + Lead || T.KindOf(K) != mxvr::EKind::Race) K++;
	ClockOffsetS += T.StartOf(K) - (CNow + Lead);   // forward only: that race now drops in Lead seconds
	NextModelAt = 0.0;
	LastScheduledId = FName(*FString::Printf(TEXT("t%d_k%lld"), Best, K));
	UE_LOG(LogTemp, Warning, TEXT("MXRace next (track races): %s race %lld drops in %.0f s (test clock +%.0f s)"), *Venues[Best].Name, K, Lead, ClockOffsetS);
	return LastScheduledId;
}

bool UMXRaceEventsSubsystem::VenueJoin(FName Id)
{
	int32 I = INDEX_NONE; int64 K = -1;
	if (const FMXRaceEvent* E = FindC(Id)) I = FindTrack(E->Layout);
	if (I == INDEX_NONE)   // "t<track>_k<race>"
	{
		FString A, B;
		if (Id.ToString().Split(TEXT("_k"), &A, &B) && A.StartsWith(TEXT("t"))) { I = FCString::Atoi(*A.Mid(1)); K = FCString::Atoi64(*B); }
	}
	if (!Tracks.IsValidIndex(I)) { UE_LOG(LogTemp, Warning, TEXT("MXRace join %s: no such track race"), *Id.ToString()); return false; }
	const mxvr::TrackState S = mxvr::StateAt(Tracks[I], ClockNow());
	if (K >= 0 && K != S.K) { UE_LOG(LogTemp, Warning, TEXT("MXRace join %s: that race is not the next one at %s (race %lld is)"), *Id.ToString(), *Venues[I].Name, S.K); return false; }
	const bool bOk = SignUp(Venues[I].Name);
	if (!bOk) UE_LOG(LogTemp, Warning, TEXT("MXRace join %s: sign-up closed at %s (%s; it opens in practice, closes at staging) or the field is full"),
	                 *Id.ToString(), *Venues[I].Name, UTF8_TO_TCHAR(mxvr::PhaseName(S.Phase)));
	return bOk;
}
