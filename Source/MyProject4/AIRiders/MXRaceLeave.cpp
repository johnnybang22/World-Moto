// MXRaceLeave.cpp - VEHICLES 2026-11-12 (COORD, found by PHYSICS): LEAVING A RACE. A teleport away from a staged gate left the player entered:
// the gate held for him, his slot taken. Now leaving the venue withdraws the entry: a teleport / respawn home (a jump of 50 m+ in a frame),
// switching vehicle, or riding off (300 m+ from the lap, or 2 km from the gate when the layout is not loaded) while staged / racing; while
// only signed up, a teleport / vehicle switch that takes him from within 500 m of the gate to beyond it. Withdrawing: the entry removed (the
// place goes back to an AI rider, sign-up open again if before staging), the race ended for him (the timing back to its session: the gate
// hold dropped; UMXAIRidersSubsystem ends its race), the real-result claim dropped (the numbers decide it), the HUD cleared, the phone told.
// Part of UMXRaceEventsSubsystem.
#include "MXRaceEvents.h"
#include "../v2/MXRaceHud.h"
#include "../v2/MXTrackLayout.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXTimingComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"

namespace MXRL
{
constexpr double JumpCm = 5000.0;          // moved 50 m+ in one frame = a teleport / respawn
constexpr double NearGateCm = 50000.0;     // signed up: "at the venue" = within 500 m of the gate
constexpr double OffLapCm = 30000.0;       // staged / racing: 300 m+ from the lap = left
constexpr double FarGateCm = 200000.0;     // ... or 2 km from the gate when the layout is not loaded
}

void UMXRaceEventsSubsystem::CheckPlayerLeft(const UMXVehicleComponent* VCc, double Now)
{
	UMXVehicleComponent* VC = const_cast<UMXVehicleComponent*>(VCc);
	AActor* O = VC ? VC->GetOwner() : nullptr;
	if (!O) return;
	const FVector P = O->GetActorLocation();
	// a jump of 50 m+ in a frame = a teleport; not in the 3 s after his race started (the gate puts him on his slot)
	const bool bJump = bHaveLastPos && FVector::Dist(P, LastPlayerPos) > MXRL::JumpCm && !(Active != NAME_None && Now - ActiveSince < 3.0);
	const bool bSwitch = bHaveLastPos && (LastPlayerOwner.Get() != O || LastPlayerVehicle != VC->Vehicle);
	const FVector Prev = LastPlayerPos;
	LastPlayerPos = P; LastPlayerOwner = O; LastPlayerVehicle = VC->Vehicle; bHaveLastPos = true;
	// his race: the one he is riding (Active), else the next one he signed up for
	const FString Me = MXRaceHud::LocalId();
	FString Layout;
	if (Active != NAME_None) { if (const FMXRaceEvent* E = FindC(Active)) Layout = E->Layout; }
	else
		for (const TPair<FString, TArray<FString>>& E : Entries)
			if (E.Value.Contains(Me)) { E.Key.Split(TEXT("#"), &Layout, nullptr); break; }
	if (Layout.IsEmpty()) return;
	const int32 I = FindTrack(Layout);
	if (!Venues.IsValidIndex(I)) return;
	const FVector Gate = Venues[I].Gate;
	FString Why;
	if (Active != NAME_None)
	{
		const AMXTrackLayout* L = LayoutActors.FindRef(Layout).Get();
		const double Off = (L && L->Lap) ? FVector::Dist(L->Lap->FindLocationClosestToWorldLocation(P, ESplineCoordinateSpace::World), P) : -1.0;
		if (bJump) Why = TEXT("teleported");
		else if (bSwitch) Why = TEXT("switched vehicle");
		else if (Off > MXRL::OffLapCm || (Off < 0.0 && FVector::Dist2D(P, Gate) > MXRL::FarGateCm)) Why = TEXT("rode away from the track");
	}
	else if ((bJump || bSwitch) && FVector::Dist2D(Prev, Gate) < MXRL::NearGateCm && FVector::Dist2D(P, Gate) > MXRL::NearGateCm)
		Why = bJump ? TEXT("teleported away") : TEXT("switched vehicle away");
	if (!Why.IsEmpty()) WithdrawPlayer(Me, Layout, Why, VC);
}

void UMXRaceEventsSubsystem::WithdrawPlayer(const FString& PlayerId, const FString& Layout, const FString& Why, UMXVehicleComponent* VC)
{
	const int32 I = FindTrack(Layout);
	int64 K = -1;
	for (TPair<FString, TArray<FString>>& E : Entries)
		if (E.Value.Remove(PlayerId) > 0) { FString L, Ks; if (E.Key.Split(TEXT("#"), &L, &Ks)) K = FCString::Atoi64(*Ks); }   // the place back to an AI rider
	if (PlayerId == MXRaceHud::LocalId() && Active != NAME_None)
	{
		if (Tracks.IsValidIndex(I) && K < 0) K = mxvr::StateAt(Tracks[I], ClockNow()).K;
		if (K >= 0) ForgetRealResult(Layout, K);   // the numbers decide it now (tier A's riders, if he is still near, claim it again)
		UMXTimingComponent* TC = VC && VC->GetOwner() ? VC->GetOwner()->FindComponentByClass<UMXTimingComponent>() : nullptr;
		EndRace(VC, TC);   // the timing back to its session (the gate hold dropped); the AI riders end their race with it
	}
	Contests.Remove(PlayerId);
	if (PlayerId == MXRaceHud::LocalId())
	{
		JoinedVenueId = NAME_None;
		MXPhone::ClearWaypoint();
		MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("Withdrawn from %s: you %s"), *Layout.Replace(TEXT("_"), TEXT(" ")), *Why));
	}
	MXRaceHud::Clear(PlayerId);
	UE_LOG(LogTemp, Warning, TEXT("MXVenue withdraw: %s from %s (race %lld): %s"), *PlayerId, *Layout, K, *Why);
}
