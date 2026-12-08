// MXRaceEvents.cpp - VEHICLES RACE EVENTS (2026-11-11): see the header.
#include "MXRaceEvents.h"
#include "MXAIRidersSubsystem.h"
#include "MXLeaderboard.h"
#include "../v2/MXFacts.h"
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
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/UObjectIterator.h"

namespace MXRaceEv
{
constexpr int32 MaxLive = 3;            // events listed at once (not done)
constexpr double LeadMin = 150.0, LeadRnd = 90.0;    // s from the announcement to the start
constexpr double GapMin = 240.0, GapRnd = 180.0;     // s between announcements
constexpr double OpenBefore = 60.0;     // the gate opens this long before the start ...
constexpr double OpenAfter = 90.0;      // ... and stays open this long after it (late riders)
constexpr double GateRadiusCm = 6000.0; // joined + this close to the gate = the race lines up
constexpr double DoneKeepS = 90.0;      // a done event stays listed this long
}

static FAutoConsoleCommandWithWorld GMXRaceListCmd(TEXT("MXRace.List"), TEXT("VEHICLES race events: the list"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		if (UMXRaceEventsSubsystem* S = W ? W->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("MXRace %s"), *S->GetStatus());
	}));
static FAutoConsoleCommandWithWorld GMXRaceNextCmd(TEXT("MXRace.Next"), TEXT("VEHICLES race events: a new event at the nearest layout, 30 s out"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		if (UMXRaceEventsSubsystem* S = W ? W->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("MXRace next: %s"), *S->ScheduleNow(30.0).ToString());
	}));
static FAutoConsoleCommandWithWorldAndArgs GMXRaceJoinCmd(TEXT("MXRace.Join"), TEXT("VEHICLES race events: join event <n> of MXRace.List (0 = the first)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		UMXRaceEventsSubsystem* S = W ? W->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr;
		if (!S) return;
		const TArray<FMXRaceEvent> E = S->GetRaceEvents();
		int32 N = Args.Num() ? FCString::Atoi(*Args[0]) : 0;
		if (N < 0 && !S->LastScheduledId.IsNone())   // track races: -1 = MXRace.Next's race, by id (the list catches up a tick later)
		{
			const bool bOk = S->JoinRaceEvent(S->LastScheduledId);
			UE_LOG(LogTemp, Warning, TEXT("MXRace join %s: %s"), *S->LastScheduledId.ToString(), bOk ? TEXT("signed up") : TEXT("refused (see the line above)"));
			return;
		}
		if (N < 0) N += E.Num();   // -1 = the newest (MXRace.Next's)
		UE_LOG(LogTemp, Warning, TEXT("MXRace join %d: %s"), N, E.IsValidIndex(N) && S->JoinRaceEvent(E[N].Id) ? *E[N].Title : TEXT("no such event"));
	}));

bool UMXRaceEventsSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UMXRaceEventsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	PhoneApp.Owner = this;
	MXPhone::RegisterApp(&PhoneApp);
	bRegistered = true;
	// NPC facts (read only): the next race events, rank 0 = the soonest; start times on the game clock (MXClock)
	TWeakObjectPtr<UMXRaceEventsSubsystem> Weak(this);
	MXFacts::Register(TEXT("races_upcoming"), this, [Weak](UWorld* W, TArray<FMXFact>& Out)
	{
		if (!Weak.IsValid() || !W) return;
		const double Now = W->GetTimeSeconds();
		TArray<const FMXRaceEvent*> L;
		for (const FMXRaceEvent& E : Weak->Events) if (E.State != EMXRaceEventState::Done) L.Add(&E);
		L.Sort([](const FMXRaceEvent& A, const FMXRaceEvent& B) { return A.StartsAt < B.StartsAt; });
		for (int32 i = 0; i < L.Num(); i++)
		{
			const FMXRaceEvent& E = *L[i];
			const FString Where = E.Layout.Replace(TEXT("_"), TEXT(" "));
			FString T;
			if (E.State == EMXRaceEventState::Running) T = FString::Printf(TEXT("A race is running right now at %s, %d laps with %d riders."), *Where, E.Laps, E.Racers);
			else
			{
				const double InS = FMath::Max(0.0, E.StartsAt - Now);
				const double Hps = MXClock::HoursPerSecond();
				FString At;
				if (Hps > 0.0) { const int32 M = FMath::FloorToInt32(FMath::Fmod(MXClock::Hours(W) + InS * Hps, 24.0) * 60.0) % 1440; At = FString::Printf(TEXT("at %02d:%02d"), M / 60, M % 60); }
				else At = FString::Printf(TEXT("in %d minutes"), FMath::Max(1, FMath::RoundToInt32(InS / 60.0)));
				T = FString::Printf(TEXT("%s race is at %s %s, %d laps with %d riders, top 3 paid ($%d,%03d to win) and $1,000 for the holeshot."),
				                    i == 0 ? TEXT("The next") : TEXT("Another"), *Where, *At, E.Laps, E.Racers, E.Prize / 1000, E.Prize % 1000);
			}
			if (E.bJoined) T += TEXT(" The player has entered it.");
			Out.Add({ NAME_None, T, i, 0.0f });
		}
	});
}

void UMXRaceEventsSubsystem::Deinitialize()
{
	MXFacts::Unregister(this);
	MXRaceFlags::Reset();   // race control belongs to this world
	MXRaceHud::Reset();
	if (bRegistered) MXPhone::UnregisterApp(&PhoneApp);
	bRegistered = false;
	Super::Deinitialize();
}

TStatId UMXRaceEventsSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMXRaceEventsSubsystem, STATGROUP_Tickables);
}

UMXVehicleComponent* UMXRaceEventsSubsystem::FindPlayerVehicle() const
{
	const UWorld* W = GetWorld();
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	const APawn* P = PC ? PC->GetPawn() : nullptr;
	if (UMXVehicleComponent* VC = P ? P->FindComponentByClass<UMXVehicleComponent>() : nullptr) return VC;
	for (TObjectIterator<UMXVehicleComponent> It; It; ++It) if (It->GetWorld() == W && !It->IsTemplate()) return *It;
	return nullptr;
}

// ---- the venues: the layouts with a gate (the map marker's rule: the gate slots' middle, or the start lane's start when the slots sit
// on a moved sub-level's old spot); MX World remembers the ones it has seen (its venues stream in and out)
void UMXRaceEventsSubsystem::LoadVenues()
{
	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *(FPaths::ProjectSavedDir() / FString::Printf(TEXT("MXRaceVenues_%s.txt"), *MapName)));
	for (const FString& L : Lines)
	{
		TArray<FString> P;
		L.ParseIntoArray(P, TEXT("|"));
		if (P.Num() != 4 && P.Num() != 6) continue;
		FVenue V; V.Name = P[0]; V.Gate = FVector(FCString::Atod(*P[1]), FCString::Atod(*P[2]), FCString::Atod(*P[3]));
		if (P.Num() == 6) { V.LapM = FCString::Atod(*P[4]); V.StartM = FCString::Atod(*P[5]); }   // the lap + start lane lengths (track races)
		if (!Venues.ContainsByPredicate([&](const FVenue& X) { return X.Name == V.Name; })) Venues.Add(V);
	}
}

void UMXRaceEventsSubsystem::SaveVenues() const
{
	FString S;
	for (const FVenue& V : Venues) S += FString::Printf(TEXT("%s|%.1f|%.1f|%.1f|%.1f|%.1f\n"), *V.Name, V.Gate.X, V.Gate.Y, V.Gate.Z, V.LapM, V.StartM);
	FFileHelper::SaveStringToFile(S, *(FPaths::ProjectSavedDir() / FString::Printf(TEXT("MXRaceVenues_%s.txt"), *MapName)));
}

void UMXRaceEventsSubsystem::RefreshVenues()
{
	bool bNew = false;
	for (TActorIterator<AMXTrackLayout> It(GetWorld()); It; ++It)
	{
		const AMXTrackLayout* L = *It;
		if (!L->Lap || L->Lap->GetNumberOfSplinePoints() < 4) continue;
		FVector P = L->GetActorLocation();
		if (L->GateSlotsCm.Num() > 0)
		{
			P = FVector::ZeroVector;
			for (const FVector& G : L->GateSlotsCm) P += G;
			P /= double(L->GateSlotsCm.Num());
		}
		if (L->StartLane && L->StartLane->GetNumberOfSplinePoints() >= 2)
		{
			const FVector P0 = L->StartLane->GetLocationAtSplinePoint(0, ESplineCoordinateSpace::World);
			if (L->GateSlotsCm.Num() == 0 || FVector::Dist2D(P, P0) > 5000.0) P = P0;
		}
		const FString Name = L->LayoutName.ToString();
		const double LapM = L->Lap->GetSplineLength() / 100.0;
		const double StartM = (L->StartLane && L->StartLane->GetNumberOfSplinePoints() >= 2) ? L->StartLane->GetSplineLength() / 100.0 : 0.0;
		if (FVenue* V = Venues.FindByPredicate([&](const FVenue& X) { return X.Name == Name; }))
		{
			if (!V->Gate.Equals(P, 100.0) || FMath::Abs(V->LapM - LapM) > 5.0 || FMath::Abs(V->StartM - StartM) > 5.0) { V->Gate = P; V->LapM = LapM; V->StartM = StartM; bNew = true; }
		}
		else { FVenue NV; NV.Name = Name; NV.Gate = P; NV.LapM = LapM; NV.StartM = StartM; Venues.Add(NV); bNew = true; }
	}
	if (bNew && MapName.StartsWith(TEXT("MXWorld"))) SaveVenues();
}

FMXRaceEvent* UMXRaceEventsSubsystem::Find(FName Id) { return Events.FindByPredicate([Id](const FMXRaceEvent& E) { return E.Id == Id; }); }
const FMXRaceEvent* UMXRaceEventsSubsystem::FindC(FName Id) const { return Events.FindByPredicate([Id](const FMXRaceEvent& E) { return E.Id == Id; }); }

bool UMXRaceEventsSubsystem::MakeEvent(double StartsAt, bool bNearest)
{
	const UMXVehicleComponent* VC = FindPlayerVehicle();
	if (!VC || Venues.Num() == 0) return false;
	const FVector P = VC->GetOwner()->GetActorLocation();
	// a venue with no event on yet: the nearest (MXRace.Next) or one of the 3 nearest at random
	TArray<int32> Free;
	for (int32 I = 0; I < Venues.Num(); I++)
		if (!Events.ContainsByPredicate([&](const FMXRaceEvent& E) { return E.State != EMXRaceEventState::Done && E.Layout == Venues[I].Name; })) Free.Add(I);
	if (Free.Num() == 0) return false;
	Free.Sort([&](int32 A, int32 B) { return FVector::DistSquared2D(Venues[A].Gate, P) < FVector::DistSquared2D(Venues[B].Gate, P); });
	const FVenue& V = Venues[Free[bNearest ? 0 : FMath::RandRange(0, FMath::Min(2, Free.Num() - 1))]];
	FMXRaceEvent E;
	E.Id = FName(*FString::Printf(TEXT("race%d"), ++Serial));
	E.Layout = V.Name;
	E.Location = V.Gate;
	E.StartsAt = StartsAt;
	E.Laps = FMath::RandRange(2, 3);
	E.Racers = FMath::RandRange(5, 8);
	E.Title = FString::Printf(TEXT("%s %d laps, %d riders"), *V.Name.Replace(TEXT("_"), TEXT(" ")), E.Laps, E.Racers);
	Events.Add(E);
	const double Now = GetWorld()->GetTimeSeconds();
	MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("Race at %s in %s"), *V.Name.Replace(TEXT("_"), TEXT(" ")), *WhenText(E, Now).Replace(TEXT("starts in "), TEXT(""))));
	UE_LOG(LogTemp, Warning, TEXT("MXRace new: %s at %.0f %.0f %.0f, starts in %.0f s"), *E.Title, V.Gate.X, V.Gate.Y, V.Gate.Z, StartsAt - Now);
	return true;
}

FName UMXRaceEventsSubsystem::ScheduleNow(double InSeconds)
{
	RefreshVenues();
	if (Tracks.Num()) return VenueScheduleNow(InSeconds);   // track races: the nearest track's next race, sooner (test clock)
	const UWorld* W = GetWorld();
	return W && MakeEvent(W->GetTimeSeconds() + InSeconds, true) ? Events.Last().Id : NAME_None;
}

bool UMXRaceEventsSubsystem::JoinRaceEvent(FName Id)
{
	FMXRaceEvent* E = Find(Id);
	if (Tracks.Num()) return VenueJoin(Id);   // track races: the phone's Join = sign up (first come first served, closes at staging)
	if (!E || E->State == EMXRaceEventState::Done || E->State == EMXRaceEventState::Running) return false;
	for (FMXRaceEvent& O : Events) O.bJoined = false;   // one at a time
	E->bJoined = true;
	JoinedVenueId = Id;   // track races rebuild the list: the join is kept by id
	MXPhone::SetWaypoint(E->Location, FString::Printf(TEXT("Race: %s"), *E->Title));
	MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("Joined: %s - ride to the gate"), *E->Title));
	return true;
}

bool UMXRaceEventsSubsystem::WaypointRaceEvent(FName Id)
{
	const FMXRaceEvent* E = Find(Id);
	if (!E) return false;
	MXPhone::SetWaypoint(E->Location, FString::Printf(TEXT("Race: %s"), *E->Title));
	return true;
}

FString UMXRaceEventsSubsystem::WhenText(const FMXRaceEvent& E, double Now) const
{
	switch (E.State)
	{
	case EMXRaceEventState::Running: return TEXT("running");
	case EMXRaceEventState::Done: return E.Result > 0 ? FString::Printf(TEXT("finished: you were P%d"), E.Result) : TEXT("finished");
	case EMXRaceEventState::Open: return Now < E.StartsAt ? (E.bContest ? FString::Printf(TEXT("open: ride to the jump (starts in %d:%02d)"), int32(E.StartsAt - Now) / 60, int32(E.StartsAt - Now) % 60)
	                                                                   : FString::Printf(TEXT("open: ride to the gate (starts in %d:%02d)"), int32(E.StartsAt - Now) / 60, int32(E.StartsAt - Now) % 60))
	                                                      : TEXT("open: ride to the gate");
	default: { const int32 S = FMath::Max(0, int32(E.StartsAt - Now)); return FString::Printf(TEXT("starts in %d:%02d"), S / 60, S % 60); }
	}
}

// ---- the race itself: the player's timing to a Session 2 race of the event's laps at its layout, the AI racers as many as the event's
void UMXRaceEventsSubsystem::StartRace(FMXRaceEvent& E, UMXVehicleComponent* VC, UMXTimingComponent* TC)
{
	if (!bSaved)
	{
		SavedSession = TC->Session; SavedLaps = TC->RaceLaps; SavedMinutes = TC->RaceMinutes;
		SavedSessionSection = TC->SessionSection;
		TC->SessionSection = TEXT("MXApex.SessionEvent");   // the event race is not saved as HIS session (a quit mid-race left it a race)
		SavedCount = VC->AIRiderCount; SavedMode = VC->AIRiderMode; bSavedAI = VC->bAIRiders;
		bSaved = true;
	}
	VC->bAIRiders = true; VC->AIRiderMode = 0; VC->AIRiderCount = FMath::Clamp(E.Racers - 1, 1, 15);
	TC->RaceLaps = E.Laps; TC->RaceMinutes = 0.0; TC->Session = 2;
	TC->SelectLayoutNear(E.Location);
	TC->Session = 2;   // arriving at a layout sets practice
	TC->RestartSession();
	E.State = EMXRaceEventState::Running;
	Active = E.Id;
	JoinedVenueId = NAME_None;
	// track races: the AI racers are this track's riders (names), and this race is ridden for real (not the numbers)
	if (UMXAIRidersSubsystem* AIS = GetWorld()->GetSubsystem<UMXAIRidersSubsystem>())
	{
		AIS->RacerNames.Reset();
		const int32 TI = VC->bVenueRaces ? FindTrack(E.Layout) : INDEX_NONE;
		if (Tracks.IsValidIndex(TI))
		{
			const int64 RK = mxvr::StateAt(Tracks[TI], ClockNow()).K;
			VC->AIRiderCount = FMath::Clamp(FMath::Min(Tracks[TI].Racers - FMath::Max(1, HumansEntered(E.Layout, RK)), VC->VenueFullRiders), 1, 15);
			for (int32 i = 0; i < VC->AIRiderCount; i++) AIS->RacerNames.Add(UTF8_TO_TCHAR(Tracks[TI].Name(i)));
			NoteRealResult(E.Layout, RK);
		}
	}
	ActivePhase.Reset();
	ActiveSince = GetWorld()->GetTimeSeconds();
	MXPhone::ClearWaypoint();
	MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("%s: line up, the gate drops soon"), *E.Title));
	UE_LOG(LogTemp, Warning, TEXT("MXRace start: %s (layout %s, %d AI racers)"), *E.Title, *TC->LayoutNameOut, VC->AIRiderCount);
}

void UMXRaceEventsSubsystem::EndRace(UMXVehicleComponent* VC, UMXTimingComponent* TC)
{
	FMXRaceEvent* E = Find(Active);
	const UWorld* W = GetWorld();
	if (E)
	{
		if (const UMXAIRidersSubsystem* AI = W ? W->GetSubsystem<UMXAIRidersSubsystem>() : nullptr)
		{
			if (ActivePhase == TEXT("finished")) E->Result = AI->LastRacePosition;
			E->Holeshot = AI->LastRaceHoleshot;
		}
		E->State = EMXRaceEventState::Done; E->DoneAt = W ? W->GetTimeSeconds() : 0.0; E->bJoined = false;
		UE_LOG(LogTemp, Warning, TEXT("MXRace end: %s, the player P%d, holeshot %d"), *E->Title, E->Result, E->Holeshot);
	}
	if (bSaved)
	{
		if (TC) { TC->RaceLaps = SavedLaps; TC->RaceMinutes = SavedMinutes; TC->Session = SavedSession; if (!SavedSessionSection.IsEmpty()) TC->SessionSection = SavedSessionSection; }   // a changed Session restarts it (practice: an out lap)
		if (VC) { VC->AIRiderCount = SavedCount; VC->AIRiderMode = SavedMode; VC->bAIRiders = bSavedAI; }
		bSaved = false;
	}
	Active = NAME_None;
	ActivePhase.Reset();
}

void UMXRaceEventsSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->HasBegunPlay()) return;
	if (MapName.IsEmpty())
	{
		MapName = W->GetMapName();
		MapName.RemoveFromStart(W->StreamingLevelsPrefix);
		if (MapName.StartsWith(TEXT("MXWorld"))) LoadVenues();
	}
	UMXVehicleComponent* VC = FindPlayerVehicle();
	if (!VC) return;
	UMXTimingComponent* TC = VC->GetOwner()->FindComponentByClass<UMXTimingComponent>();
	const double Now = W->GetTimeSeconds();
	if (!VC->bRaceEvents)
	{
		if (Active != NAME_None) EndRace(VC, TC);
		Events.Reset();
		Info = TEXT("Race events: off");
		return;
	}
	if (Now >= NextVenueScan) { RefreshVenues(); RefreshLayoutActors(); NextVenueScan = Now + 10.0; }
	if (Venues.Num() == 0 || !TC) { Info = TEXT("Race events: no track layouts here"); return; }
	// TRACK RACES (MXRaceEventsVenue.cpp): every track on the schedule; OFF = the random events (the old way)
	const bool bVenue = VC->bVenueRaces;
	if (bVenue) TickVenueRaces(VC, Now);
	else
	{
	if (Tracks.Num()) { Tracks.Reset(); Events.Reset(); }
	// the schedule: the first soon after the load, then every 4-7 min, up to 3 listed
	int32 Live = 0;
	for (const FMXRaceEvent& E : Events) Live += E.State != EMXRaceEventState::Done;
	if (NextEventAt < 0.0) NextEventAt = Now + 20.0;
	if (Live < MXRaceEv::MaxLive && Now >= NextEventAt)
	{
		MakeEvent(Now + MXRaceEv::LeadMin + MXRaceEv::LeadRnd * FMath::FRand(), false);
		NextEventAt = Now + MXRaceEv::GapMin + MXRaceEv::GapRnd * FMath::FRand();
	}
	}
	const FVector P = VC->GetOwner()->GetActorLocation();
	for (int32 I = Events.Num() - 1; I >= 0; I--)
	{
		FMXRaceEvent& E = Events[I];
		if (E.State == EMXRaceEventState::Done) { if (Now - E.DoneAt > MXRaceEv::DoneKeepS) Events.RemoveAt(I); continue; }
		if (E.Id == Active) continue;
		if (!bVenue)
		{
			E.State = Now < E.StartsAt - MXRaceEv::OpenBefore ? EMXRaceEventState::Upcoming
			        : (Now < E.StartsAt + MXRaceEv::OpenAfter ? EMXRaceEventState::Open : EMXRaceEventState::Done);
			if (E.State == EMXRaceEventState::Done) { E.DoneAt = Now; E.bJoined = false; continue; }
		}
		else if (E.State != EMXRaceEventState::Open) continue;   // track races: the gate is open in gather / staged
		if (E.bContest) continue;   // a contest has no gate (MXRaceContest.cpp runs it)
		if (E.bJoined && E.State == EMXRaceEventState::Open && Active == NAME_None && FVector::Dist2D(P, E.Location) < MXRaceEv::GateRadiusCm) StartRace(E, VC, TC);
	}
	// the race on: follow the timing; the flag + 10 s (the AI racers' finish read-out) = done; the session left = abandoned
	if (Active != NAME_None)
	{
		const FString Ph = TC->Session == 2 ? TC->PhaseText : FString();
		if (Ph != ActivePhase && Now - ActiveSince > 2.0)   // 2 s: the timing's own tick turns the restart into 'staged'
		{
			if (Ph == TEXT("finished")) FinishedAt = Now;
			if (Ph.IsEmpty() || Ph == TEXT("free") || Ph == TEXT("none")) { EndRace(VC, TC); }
			else ActivePhase = Ph;
		}
		if (ActivePhase == TEXT("finished") && Now - FinishedAt > 10.0) EndRace(VC, TC);
	}
	Info = FString::Printf(TEXT("Race events: %d listed at %d venues%s"), Events.Num(), Venues.Num(),
	                       Active != NAME_None ? *FString::Printf(TEXT(", racing %s"), *Active.ToString()) : TEXT(""));
}

FString UMXRaceEventsSubsystem::GetStatus() const
{
	const UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	FString S = Info;
	if (Tracks.Num()) S += TEXT(" | ") + VenueStatus();
	for (int32 I = 0; I < Events.Num(); I++)
		S += FString::Printf(TEXT(" | %d %s: %s%s"), I, *Events[I].Title, *WhenText(Events[I], Now), Events[I].bJoined ? TEXT(" (joined)") : TEXT(""));
	return S;
}

// ---- the phone's Races tab
FString FMXRacesPhoneApp::GetBadge(UWorld* World) const { return Owner ? Owner->GetPhoneBadge(World) : FString(); }
void FMXRacesPhoneApp::GetRows(UWorld* World, TArray<FMXPhoneRow>& Out) const { if (Owner) Owner->GetPhoneRows(World, Out); }
void FMXRacesPhoneApp::OnAction(UWorld* World, FName RowId, int32 Button) { if (Owner) Owner->OnPhoneAction(World, RowId, Button); }

FString UMXRaceEventsSubsystem::GetPhoneBadge(UWorld* World) const
{
	const double Now = World ? World->GetTimeSeconds() : 0.0;
	for (const FMXRaceEvent& E : Events)
		if (E.bJoined || E.Id == Active) return FString::Printf(TEXT("Joined: %s, %s"), *E.Layout.Replace(TEXT("_"), TEXT(" ")), *WhenText(E, Now));
	return FString();
}

void UMXRaceEventsSubsystem::GetPhoneRows(UWorld* World, TArray<FMXPhoneRow>& Out) const
{
	const double Now = World ? World->GetTimeSeconds() : 0.0;
	for (const FMXRaceEvent& E : Events)
	{
		FMXPhoneRow R;
		R.Id = E.Id;
		R.Title = E.Title;
		R.Detail = WhenText(E, Now) + (E.bJoined ? TEXT(" - joined") : TEXT(""));
		R.Right = FString::Printf(TEXT("$%d,%03d"), E.Prize / 1000, E.Prize % 1000);
		const bool bLive = E.State == EMXRaceEventState::Upcoming || E.State == EMXRaceEventState::Open;
		R.Action = E.State != EMXRaceEventState::Done ? TEXT("Waypoint") : TEXT("");
		R.Action2 = bLive && !E.bJoined ? TEXT("Join") : TEXT("");
		if (E.State == EMXRaceEventState::Done) R.Accent = FLinearColor(0.5f, 0.5f, 0.5f, 1.0f);
		else if (E.bJoined || E.State == EMXRaceEventState::Running) R.Accent = FLinearColor(0.2f, 0.85f, 0.3f, 1.0f);
		R.bHasLocation = true;
		R.Location = E.Location;
		R.Detail += TEXT(" - top 3 paid, holeshot $1,000");
		Out.Add(R);
	}
	// the LEADERBOARD (MXLeaderboard.h): the lap records here + the most race wins
	if (const UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(World))
	{
		int32 K = 0;
		for (const FMXBoardLap& L : LB->GetTopLaps(FString(), 3))
		{
			FMXPhoneRow R; R.Id = FName(*FString::Printf(TEXT("board_lap_%d"), K)); R.Title = FString::Printf(TEXT("Lap record %d: %s"), ++K, *L.Name);
			R.Detail = LB->GetCurrentLayout().Replace(TEXT("_"), TEXT(" ")) + TEXT(" - ") + L.Bike + (L.bAI ? TEXT(" (race pace)") : TEXT(""));
			R.Right = UMXLeaderboardSubsystem::LapText(L.Seconds); R.Accent = FLinearColor(0.95f, 0.75f, 0.2f, 1.0f); Out.Add(R);
		}
		K = 0;
		for (const FMXBoardRacer& B : LB->GetTopRacers(3))
		{
			FMXPhoneRow R; R.Id = FName(*FString::Printf(TEXT("board_win_%d"), K)); R.Title = FString::Printf(TEXT("Wins %d: %s"), ++K, *B.Name);
			R.Detail = FString::Printf(TEXT("%d podiums, %d races"), B.Podiums, B.Races); R.Right = FString::Printf(TEXT("%d"), B.Wins);
			R.Accent = FLinearColor(0.95f, 0.75f, 0.2f, 1.0f); Out.Add(R);
		}
	}
}

void UMXRaceEventsSubsystem::OnPhoneAction(UWorld* World, FName RowId, int32 Button)
{
	if (RowId.ToString().StartsWith(TEXT("board_"))) return;   // leaderboard rows: read only
	if (Button == 1) JoinRaceEvent(RowId);
	else WaypointRaceEvent(RowId);
}
