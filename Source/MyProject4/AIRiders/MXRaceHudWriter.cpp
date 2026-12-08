// MXRaceHudWriter.cpp - VEHICLES 2026-11-11: the player's own race -> MXRaceHud.h (CAMERA+MAP's race HUD) + MXRaceFlags.h for its track
// (the real bikes). Part of UMXAIRidersSubsystem; called from UpdateRace (~10 Hz) and FinishRace.
#include "MXAIRidersSubsystem.h"
#include "MXLeaderboard.h"
#include "MXRaceEvents.h"
#include "../v2/MXRaceHud.h"
#include "../v2/MXRaceFlags.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXTimingComponent.h"
#include "Engine/World.h"

namespace MXRH
{
static double Speed(const mxb::V3& V) { return FMath::Sqrt(V.x * V.x + V.y * V.y + V.z * V.z); }
}

FString UMXAIRidersSubsystem::RacerName(int32 I) const
{
	return RacerNames.IsValidIndex(I) ? RacerNames[I] : UMXLeaderboardSubsystem::AIRacerName(I);
}

void UMXAIRidersSubsystem::WriteRaceHud(UMXVehicleComponent* VC, UMXTimingComponent* TC)
{
	UWorld* W = GetWorld();
	if (!W || !VC || !TC || !RaceLine.IsValid() || W->GetTimeSeconds() < NextHudAt) return;
	NextHudAt = W->GetTimeSeconds() + 0.1;
	const int32 MyIdx = FMath::Max(PlayerRaceIdx, 0);   // staged (before the drop): on the gate, the start of the race line
	const mxai::Path& L = *RaceLine;
	const int32 LapN = FMath::Max(1, RaceLapN);
	const int32 Laps = FMath::Max(1, TC->RaceLaps);
	const int32 FinishIdx = RaceStartN + Laps * LapN;
	const double LapM = LapN * L.Step;
	const bool bMeDone = TC->PhaseText == TEXT("finished");
	auto TrackM = [&](int32 Idx) { return Idx < RaceStartN ? 0.0 : double((Idx - RaceStartN) % LapN) * L.Step; };
	auto LapOf = [&](int32 Idx) { return FMath::Clamp((Idx - RaceStartN) / LapN + 1, 1, Laps); };
	const UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(W);
	const FString MeName = LB ? LB->GetPlayerName() : FString(TEXT("Johnny"));
	const FString MeId = MXRaceHud::LocalId();
	// the field by progress (metres along the race line); a finished rider ranks by the order it crossed (the HUD shows the field, not the clock)
	struct FE { int32 R; double M; double V; FVector At; bool bDown; bool bDone; };
	TArray<FE> F;
	const FVector PCm = VC->GetOwner()->GetActorLocation();
	F.Add({ -1, MyIdx * L.Step + (bMeDone ? 1e6 : 0.0), PlayerVelCms.Size() / 100.0, PCm, false, bMeDone });
	for (int32 I = 0; I < Riders.Num(); I++)
		if (const AMXAIRider* R = Riders[I].Get())
		{
			const bool bDone = R->GetLineIdx() >= FinishIdx;
			F.Add({ I, R->GetLineIdx() * L.Step + (bDone ? 1e6 - I : 0.0), MXRH::Speed(R->RacerOther().Vel), R->GetActorLocation(), R->IsDown(), bDone });
		}
	F.Sort([](const FE& A, const FE& B) { return A.M > B.M; });
	FMXRaceHud& H = MXRaceHud::Edit(MeId);
	H.bActive = true; H.Track = TC->LayoutNameOut; H.Kind = TEXT("race"); H.Updated = W->GetTimeSeconds();
	if (const UMXRaceEventsSubsystem* REh = W->GetSubsystem<UMXRaceEventsSubsystem>()) { H.RoundText = REh->PlayerRoundText(); H.OverallText = REh->PlayerOverallText(); }
	H.Phase = RacePhase.IsEmpty() ? TEXT("staged") : RacePhase;
	H.GateState = RacePhase == TEXT("staged") ? TEXT("down") : TEXT("dropped");
	H.CountdownS = -1.0;
	H.Total = F.Num(); H.FieldSize = F.Num(); H.Entered = F.Num();
	H.Laps = Laps; H.Lap = FMath::Clamp(FMath::Max(1, TC->LapNo), 1, Laps);
	H.HoleshotName = HoleshotName; H.bHoleshotMine = LastRaceHoleshot == 1;
	H.Riders.Reset();
	const double Lead = F.Num() ? F[0].M : 0.0;
	for (int32 P = 0; P < F.Num(); P++)
	{
		const FE& E = F[P];
		FMXHudRider X;
		X.Id = E.R < 0 ? MeId : FString(); X.Name = E.R < 0 ? MeName : RacerName(E.R);
		X.Position = P + 1; X.Location = E.At; X.bDown = E.bDown; X.bFinished = E.bDone;
		X.Lap = E.R < 0 ? H.Lap - 1 : LapOf(int32((E.M > 5e5 ? E.M - 1e6 : E.M) / L.Step)) - 1;
		X.GapS = P == 0 ? 0.0 : FMath::Min(Lead - E.M, 5e5) / FMath::Max(6.0, E.V);
		H.Riders.Add(X);
		if (E.R < 0)
		{
			H.Position = P + 1;
			H.GapAheadS = P > 0 ? FMath::Min(F[P - 1].M - E.M, 5e5) / FMath::Max(6.0, E.V) : 0.0;
			H.AheadName = P > 0 ? (F[P - 1].R < 0 ? MeName : RacerName(F[P - 1].R)) : FString();
			H.GapBehindS = P + 1 < F.Num() ? FMath::Min(E.M - F[P + 1].M, 5e5) / FMath::Max(6.0, F[P + 1].V) : 0.0;
			H.BehindName = P + 1 < F.Num() ? RacerName(F[P + 1].R) : FString();
		}
	}
	// race control for this track from the real bikes (every 0.25 s): the session, yellow where a racer is down, the leader
	if (W->GetTimeSeconds() >= NextFlagsAt)
	{
		NextFlagsAt = W->GetTimeSeconds() + 0.25;
		FMXTrackFlags Fl;
		Fl.Track = TC->LayoutNameOut; Fl.Laps = Laps; Fl.LapM = LapM; Fl.bRealRiders = true; Fl.Updated = W->GetTimeSeconds();
		int32 Down = 0, Out = 0, LeadLap = 1;
		bool bAnyDone = false, bLeaderSet = false;
		for (const FE& E : F)
		{
			bAnyDone |= E.bDone;
			if (E.bDone) continue;
			Out++;
			const int32 Idx = int32(E.M / L.Step);
			LeadLap = FMath::Max(LeadLap, LapOf(Idx));
			if (!bLeaderSet) { bLeaderSet = true; Fl.LeaderTrackM = TrackM(Idx); Fl.bLeaderHasLocation = Idx >= RaceStartN; Fl.LeaderLocation = E.At; }
			if (!E.bDown) { DownSinceP.Remove(E.R); continue; }
			Down++;
			FMXFlagIncident In;
			In.Flag = EMXRaceFlag::Yellow; In.TrackM = TrackM(Idx); In.bHasLocation = true; In.Location = E.At; In.Rider = E.R < 0 ? MeName : RacerName(E.R);
			if (!DownSinceP.Contains(E.R)) DownSinceP.Add(E.R, W->GetTimeSeconds());
			In.Since = DownSinceP[E.R];
			Fl.Incidents.Add(In);
		}
		Fl.Lap = LeadLap;
		if (RacePhase == TEXT("running") || RacePhase == TEXT("finished"))
		{
			Fl.Session = bAnyDone ? EMXRaceFlag::Checkered : (LeadLap >= Laps ? EMXRaceFlag::White : EMXRaceFlag::Green);
			if (Out > 1 && Down * 2 >= Out) Fl.Session = EMXRaceFlag::Red;
		}
		MXRaceFlags::Set(Fl);
	}
	// his flags: the session's, and a yellow up to 150 m ahead of him
	H.Flag = EMXRaceFlag::None; H.bYellowAhead = false; H.YellowAtM = 0.0;
	if (const FMXTrackFlags* Fl = MXRaceFlags::Get(TC->LayoutNameOut))
	{
		H.Flag = Fl->Session;
		const double Me = TrackM(MyIdx);
		for (const FMXFlagIncident& In : Fl->Incidents)
		{
			double Ahead = In.TrackM - Me;
			if (Ahead < 0.0) Ahead += LapM;
			if (Ahead > 1.0 && Ahead < 150.0 && (!H.bYellowAhead || Ahead < H.YellowAtM)) { H.bYellowAhead = true; H.YellowAtM = Ahead; }
		}
	}
}

// the results board at the flag: the order, the human's time from the drop, the AI's estimated from the distance and their speed
void UMXAIRidersSubsystem::WriteRaceResults()
{
	UWorld* W = GetWorld();
	if (!W || !RaceLine.IsValid()) return;
	const mxai::Path& L = *RaceLine;
	const UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(W);
	const double MyT = RaceGoAt >= 0.0 ? W->GetTimeSeconds() - RaceGoAt : 0.0;
	const double MyV = FMath::Max(6.0, PlayerVelCms.Size() / 100.0);
	struct FE { int32 R; double M; };
	TArray<FE> F;
	F.Add({ -1, PlayerRaceIdx * L.Step });
	for (int32 I = 0; I < Riders.Num(); I++) if (const AMXAIRider* R = Riders[I].Get()) F.Add({ I, R->GetLineIdx() * L.Step });
	F.StableSort([](const FE& A, const FE& B) { return A.M > B.M; });
	FMXRaceHud& H = MXRaceHud::Edit(MXRaceHud::LocalId());
	H.Results.Reset();
	double T0 = 0.0;
	for (int32 P = 0; P < F.Num(); P++)
	{
		FMXHudResult X;
		X.Position = P + 1; X.bHuman = F[P].R < 0;
		X.Id = X.bHuman ? MXRaceHud::LocalId() : FString();
		X.Name = X.bHuman ? (LB ? LB->GetPlayerName() : FString(TEXT("Johnny"))) : RacerName(F[P].R);
		X.TimeS = MyT + (F[P].R < 0 ? 0.0 : (PlayerRaceIdx * L.Step - F[P].M) / MyV);   // ahead of him: less time
		if (P == 0) T0 = X.TimeS;
		X.GapS = X.TimeS - T0;
		H.Results.Add(X);
	}
	H.bResults = true; H.Phase = TEXT("finished"); H.Updated = W->GetTimeSeconds();
}
