// MXRaceContest.cpp - VEHICLES 2026-11-11 (COORD, Johnny's GAME-SHAPE ROUND): BEST WHIP contests in the track-race schedule, the race HUD's
// data before the drop (MXRaceHud.h), and the whip jumps found on each layout. Part of UMXRaceEventsSubsystem.
//   A Best Whip cycle (MXVenueModel.h: a track with a big jump, every 3rd cycle): no gate; signed-up humans ride to the jump while it runs and
//   get 3 jumps, each scored by PHYSICS from the bike's attitude in the air -> SubmitWhipScore(PlayerId, Score, Detail). PHYSICS asks
//   IsWhipContestOn(PlayerId, OutJumpCm) to know a contest jump is live for that player. The AI riders' scores are the numbers'. At the end:
//   the ranking, the wallet (AwardRaceFinish: top 3 paid), the leaderboard ("<Map>/<Layout> (Best Whip)"), the HUD's results.
//   Everything is keyed by player id (MXRaceHud::LocalId() = "P1" until the multiplayer layer gives real ones).
#include "MXRaceEvents.h"
#include "MXLeaderboard.h"
#include "MXWalletCall.h"
#include "MXAIDriver.h"
#include "../v2/MXRaceHud.h"
#include "../v2/MXBWhipScore.h"
#include "../v2/MXBikeV2Component.h"
#include "../v2/MXTrackLayout.h"
#include "../v2/MXVehicleComponent.h"
#include "Components/SplineComponent.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace MXRC
{
constexpr double WhipMinTakeOffMs = 14.0;   // a lip whose planned take-off is 14 m/s+ (PHYSICS: a whip jump is 14-20 m/s, 1.2-2 s of air)
constexpr double NearJumpCm = 30000.0;      // the contest is "on" for a player within 300 m of the jump
constexpr double ScoreJumpCm = 15000.0;     // a score counts within 150 m of the take-off
constexpr int32 Attempts = 3;
}

static FAutoConsoleCommandWithWorldAndArgs GMXVenueWhipCmd(TEXT("MXVenue.Whip"), TEXT("VEHICLES Best Whip (test): MXVenue.Whip <score 0..100> - a jump's score for the local player"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		UMXRaceEventsSubsystem* S = W ? W->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr;
		if (!S || Args.Num() == 0) return;
		const bool bOk = S->SubmitWhipScore(MXRaceHud::LocalId(), FCString::Atof(*Args[0]), TEXT("console test"));
		UE_LOG(LogTemp, Warning, TEXT("MXVenue whip score %s: %s"), *Args[0], bOk ? TEXT("counted") : TEXT("not counted (no contest on / not at the jump / no attempts left)"));
	}));

// ---- the whip jumps: each layout's fastest lip (once per layout, remembered per map in Saved/MXRaceWhip_<map>.txt)
void UMXRaceEventsSubsystem::LoadWhipJumps()
{
	bWhipLoaded = true;
	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *(FPaths::ProjectSavedDir() / FString::Printf(TEXT("MXRaceWhip_%s.txt"), *MapName)));
	for (const FString& L : Lines)
	{
		TArray<FString> P;
		L.ParseIntoArray(P, TEXT("|"));
		if (P.Num() != 5) continue;
		FWhipJump J; J.SpeedMs = FCString::Atod(*P[1]); J.TakeOffCm = FVector(FCString::Atod(*P[2]), FCString::Atod(*P[3]), FCString::Atod(*P[4]));
		J.bValid = J.SpeedMs >= MXRC::WhipMinTakeOffMs;
		WhipJumps.Add(P[0], J);
	}
}

void UMXRaceEventsSubsystem::SaveWhipJumps() const
{
	FString S;
	for (const TPair<FString, FWhipJump>& It : WhipJumps)
		S += FString::Printf(TEXT("%s|%.1f|%.1f|%.1f|%.1f\n"), *It.Key, It.Value.SpeedMs, It.Value.TakeOffCm.X, It.Value.TakeOffCm.Y, It.Value.TakeOffCm.Z);
	FFileHelper::SaveStringToFile(S, *(FPaths::ProjectSavedDir() / FString::Printf(TEXT("MXRaceWhip_%s.txt"), *MapName)));
}

void UMXRaceEventsSubsystem::DetectWhipJumps()
{
	if (!bWhipLoaded) LoadWhipJumps();
	bool bNew = false;
	for (const TPair<FString, TWeakObjectPtr<AMXTrackLayout>>& It : LayoutActors)
	{
		const AMXTrackLayout* L = It.Value.Get();
		if (!L || !L->Lap || L->Lap->GetNumberOfSplinePoints() < 4 || WhipJumps.Contains(It.Key)) continue;
		std::vector<mxb::V3> Pts;
		const float Len = L->Lap->GetSplineLength();
		for (float D = 0.0f; D < Len; D += 200.0f)
		{
			const FVector Q = L->Lap->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
			Pts.push_back(mxb::V3(Q.X / 100.0, Q.Y / 100.0, Q.Z / 100.0));
		}
		mxai::Path P;
		P.Build(Pts, true);
		P.PlanJumps();
		FWhipJump J;
		for (int32 i = 0; i < P.Num(); i++)
			if (P.Jump[size_t(i)] > J.SpeedMs) { J.SpeedMs = P.Jump[size_t(i)]; J.TakeOffCm = FVector(P.P[size_t(i)].x, P.P[size_t(i)].y, P.P[size_t(i)].z) * 100.0; }
		J.bValid = J.SpeedMs >= MXRC::WhipMinTakeOffMs;
		WhipJumps.Add(It.Key, J);
		bNew = true;
		UE_LOG(LogTemp, Warning, TEXT("MXVenue whip jump at %s: take-off %.1f m/s%s"), *It.Key, J.SpeedMs, J.bValid ? TEXT(" - Best Whip contests here") : TEXT(" (too small: races only)"));
	}
	if (bNew && MapName.StartsWith(TEXT("MXWorld"))) SaveWhipJumps();
}

bool UMXRaceEventsSubsystem::HasWhipJump(const FString& Layout) const
{
	const FWhipJump* J = WhipJumps.Find(Layout);
	return J && J->bValid;
}

// ---- the contest, per player
static FVector MXRC_PlayerAt(const UWorld* W)   // the local player (until the multiplayer layer maps ids to pawns)
{
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	return PC && PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector(1e12, 1e12, 1e12);
}

bool UMXRaceEventsSubsystem::IsWhipContestOn(const FString& PlayerId, FVector& OutJumpCm) const
{
	const FContest* C = Contests.Find(PlayerId);
	if (!C || C->bDone || C->Attempts >= MXRC::Attempts) return false;
	const int32 I = FindTrack(C->Layout);
	if (!Tracks.IsValidIndex(I)) return false;
	const mxvr::TrackState S = mxvr::StateAt(Tracks[I], ClockNow());
	const FWhipJump* J = WhipJumps.Find(C->Layout);
	if (S.Phase != mxvr::EPhase::Race || S.K != C->K || !J) return false;
	OutJumpCm = J->TakeOffCm;
	return FVector::Dist(MXRC_PlayerAt(GetWorld()), J->TakeOffCm) < MXRC::NearJumpCm;
}

bool UMXRaceEventsSubsystem::SubmitWhipScore(const FString& PlayerId, float Score, const FString& Detail)
{
	FVector Jump;
	if (!IsWhipContestOn(PlayerId, Jump) || FVector::Dist(MXRC_PlayerAt(GetWorld()), Jump) > MXRC::ScoreJumpCm) return false;
	FContest& C = Contests[PlayerId];
	C.Attempts++;
	C.Last = FMath::Clamp(double(Score), 0.0, 100.0);
	C.Best = FMath::Max(C.Best, C.Last);
	C.LastText = Detail;
	if (C.Attempts == 1) NoteRealResult(C.Layout, C.K);   // a human jumped: this contest's result is the real one
	MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("Best Whip jump %d: %.1f (best %.1f)"), C.Attempts, C.Last, C.Best));
	UE_LOG(LogTemp, Warning, TEXT("MXVenue whip: %s jump %d at %s scored %.1f (%s), best %.1f"), *PlayerId, C.Attempts, *C.Layout, C.Last, *Detail, C.Best);
	return true;
}

void UMXRaceEventsSubsystem::FinishContest(FContest& C)
{
	C.bDone = true;
	const int32 I = FindTrack(C.Layout);
	if (!Tracks.IsValidIndex(I) || C.Attempts == 0) return;   // never jumped: the numbers' result stands
	const mxvr::Track& T = Tracks[I];
	const mxvr::Race& R = mxvr::RaceOf(T, C.K);
	// the human takes the place of the last AI rider on the list (first come first served)
	const int32 NAI = FMath::Max(0, T.Racers - FMath::Max(1, HumansEntered(C.Layout, C.K)));
	TArray<TPair<double, int32>> Ord;   // (score, rider; -1 = the human)
	Ord.Emplace(C.Best, -1);
	for (int32 i = 0; i < NAI; i++) Ord.Emplace(R.Score[size_t(i)], i);
	Ord.StableSort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key > B.Key; });
	const UMXLeaderboardSubsystem* LBc = UMXLeaderboardSubsystem::Get(GetWorld());
	const FString Me = PlayerNames.FindRef(C.PlayerId).IsEmpty() ? (LBc ? LBc->GetPlayerName() : C.PlayerId) : PlayerNames.FindRef(C.PlayerId);
	TArray<FString> Names; TArray<bool> AI;
	int32 MyPos = 0;
	FMXRaceHud& H = MXRaceHud::Edit(C.PlayerId);
	H.Results.Reset();
	for (int32 p = 0; p < Ord.Num(); p++)
	{
		const bool bMe = Ord[p].Value < 0;
		const FString N = bMe ? Me : FString(UTF8_TO_TCHAR(T.Name(Ord[p].Value)));
		Names.Add(N); AI.Add(!bMe);
		if (bMe) MyPos = p + 1;
		FMXHudResult X; X.Position = p + 1; X.Name = N; X.Id = bMe ? C.PlayerId : FString(); X.Score = Ord[p].Key; X.bHuman = bMe;
		H.Results.Add(X);
	}
	H.bResults = true; H.Updated = GetWorld()->GetTimeSeconds();
	if (UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(GetWorld())) LB->RecordRace(MapName + TEXT("/") + C.Layout + TEXT(" (Best Whip)"), Names, AI);
	LastWinner.Add(C.Layout, Names.Num() ? Names[0] : FString());
	const bool bPaid = MXWallet::Call(GetWorld(), TEXT("AwardRaceFinish"), { MXWallet::Int(TEXT("Position"), MyPos), MXWallet::Int(TEXT("Racers"), Ord.Num()) });
	MXPhone::Notify(TEXT("races"), FString::Printf(TEXT("Best Whip at %s: you were P%d of %d (%.1f)"), *C.Layout.Replace(TEXT("_"), TEXT(" ")), MyPos, Ord.Num(), C.Best));
	UE_LOG(LogTemp, Warning, TEXT("MXVenue whip result %s: %s P%d of %d (best %.1f)%s: %s"), *C.Layout, *C.PlayerId, MyPos, Ord.Num(), C.Best,
	       bPaid ? TEXT(", wallet paid") : TEXT(", no wallet (yet)"), *FString::Join(Names, TEXT(", ")));
}

// ~10 times a second: every signed-up player's HUD before the drop, the contests (start / end), the HUD cleared after the results
void UMXRaceEventsSubsystem::TickPlayers(double Now)
{
	const UWorld* W = GetWorld();
	if (!W || Now < NextHudAt) return;
	NextHudAt = Now + 0.1;
	const double CNow = ClockNow();
	TSet<FString> Seen;
	for (const TPair<FString, TArray<FString>>& E : Entries)
	{
		FString Layout, KStr;
		if (!E.Key.Split(TEXT("#"), &Layout, &KStr)) continue;
		const int32 I = FindTrack(Layout);
		if (!Tracks.IsValidIndex(I)) continue;
		const int64 K = FCString::Atoi64(*KStr);
		const mxvr::Track& T = Tracks[I];
		const mxvr::TrackState S = mxvr::StateAt(T, CNow);
		if (S.K != K) continue;   // that race is over (or not yet: never)
		const bool bWhip = S.Kind == mxvr::EKind::Whip;
		for (const FString& Id : E.Value)
		{
			Seen.Add(Id);
			if (!bWhip && Active != NAME_None && Id == MXRaceHud::LocalId()) continue;   // his race is on: UMXAIRidersSubsystem writes the HUD
			FMXRaceHud& H = MXRaceHud::Edit(Id);
			H.bActive = true; H.Track = Layout; H.Kind = UTF8_TO_TCHAR(mxvr::KindName(S.Kind));
			H.RoundText = RoundText(I, K); H.OverallText = OverallText(I, K, PlayerNames.FindRef(Id));
			H.Entered = E.Value.Num(); H.FieldSize = T.Racers; H.Laps = S.Laps; H.Updated = W->GetTimeSeconds();
			H.CountdownS = S.Phase == mxvr::EPhase::Race || S.Phase == mxvr::EPhase::Results ? -1.0 : S.StartsAt - CNow;
			H.Phase = S.Phase == mxvr::EPhase::Practice ? TEXT("signed up") : (S.Phase == mxvr::EPhase::Gather ? TEXT("gather") : (S.Phase == mxvr::EPhase::Staged ? TEXT("staged") : (bWhip ? TEXT("contest") : TEXT("running"))));
			H.GateState = bWhip ? TEXT("") : (S.Phase == mxvr::EPhase::Practice || S.Phase == mxvr::EPhase::Gather ? TEXT("open") : (S.Phase == mxvr::EPhase::Staged ? TEXT("closed") : TEXT("dropped")));
			if (const FWhipJump* J = bWhip ? WhipJumps.Find(Layout) : nullptr) { H.bHasJump = true; H.JumpCm = J->TakeOffCm; }
			if (!bWhip) continue;
			// the contest: on while it runs; 3 jumps; over at the results
			FContest& C = Contests.FindOrAdd(Id);
			if (C.Layout != Layout || C.K != K) { C = FContest(); C.PlayerId = Id; C.Layout = Layout; C.K = K; }
			H.AttemptsLeft = MXRC::Attempts - C.Attempts; H.BestScore = C.Best; H.LastScore = C.Last; H.LastScoreText = C.LastText;
		}
	}
	// contests whose time is up: the results (once)
	for (TPair<FString, FContest>& It : Contests)
	{
		FContest& C = It.Value;
		if (C.bDone) continue;
		const int32 I = FindTrack(C.Layout);
		if (!Tracks.IsValidIndex(I)) { C.bDone = true; continue; }
		const mxvr::TrackState S = mxvr::StateAt(Tracks[I], CNow);
		if (S.K != C.K || S.Phase == mxvr::EPhase::Results) FinishContest(C);
	}
	// the local player's HUD: kept 60 s after its results, else gone when he is in nothing
	const FString Me = MXRaceHud::LocalId();
	if (!Seen.Contains(Me) && Active == NAME_None)
		if (const FMXRaceHud* H = MXRaceHud::All().Find(Me))
			if (!H->bResults || W->GetTimeSeconds() - H->Updated > 60.0) MXRaceHud::Clear(Me);
}

// ---- PHYSICS's judge (v2/MXBWhipScore.h, UE-free): every frame for each player in a live contest, on his own bike's core; a finished
// jump near the contest jump is submitted (SubmitWhipScore checks the place and the attempts). The local player's bike today; on a
// server, each player's owner-simulated bike runs this and reports its score.
static TMap<FString, mxb::WhipJudge> GMXWhipJudges;
static double GMXWhipLastAt = -1.0;

void UMXRaceEventsSubsystem::TickWhipJudges(double Now)
{
	const double Dt = GMXWhipLastAt >= 0.0 ? FMath::Clamp(Now - GMXWhipLastAt, 0.0, 0.1) : 0.0;
	GMXWhipLastAt = Now;
	for (const TPair<FString, FContest>& It : Contests)
	{
		const FContest& C = It.Value;
		FVector Jump;
		if (C.bDone || !IsWhipContestOn(It.Key, Jump)) { GMXWhipJudges.Remove(It.Key); continue; }
		if (It.Key != MXRaceHud::LocalId()) continue;   // a remote player's bike is judged on his own machine
		const APlayerController* PC = GetWorld()->GetFirstPlayerController();
		const UMXBikeV2Component* Bike = PC && PC->GetPawn() ? PC->GetPawn()->FindComponentByClass<UMXBikeV2Component>() : nullptr;
		const mxb::BikeSim* Sim = Bike ? Bike->GetSim() : nullptr;
		if (!Sim || Dt <= 0.0) continue;
		mxb::WhipJudge& J = GMXWhipJudges.FindOrAdd(It.Key);
		const int32 Before = J.jumps;
		J.Update(*Sim, Dt);
		if (J.jumps == Before) continue;
		const mxb::WhipJudge::Result& R = J.last;
		const FString Detail = R.crashed ? FString(TEXT("crashed: 0"))
			: FString::Printf(TEXT("whip %.0f deg, tail %.0f deg, hang %.1f s, back %.2f s before landing (whip %.0f + hang %.0f + back %.0f)"),
			                  R.peakLeanDeg, R.peakTailDeg, R.hang, R.backS, R.whipPts, R.hangPts, R.backPts);
		SubmitWhipScore(It.Key, float(R.score), Detail);
	}
}

// ---- test read-out: the local player's race HUD data (MXRaceHud.h) and his contest, in the log
static FAutoConsoleCommandWithWorld GMXVenueHudCmd(TEXT("MXVenue.Hud"), TEXT("VEHICLES: print the local player's race HUD data (MXRaceHud.h)"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		const FMXRaceHud* H = MXRaceHud::Get(MXRaceHud::LocalId());
		if (!H) { UE_LOG(LogTemp, Warning, TEXT("MXVenue hud: none (not signed up / racing)")); return; }
		FString S = FString::Printf(TEXT("%s %s phase %s, countdown %.0f s, gate %s, entered %d/%d, P%d/%d, lap %d/%d, ahead %s %.1f s, behind %s %.1f s, flag %s%s, holeshot %s%s"),
			*H->Kind, *H->Track, *H->Phase, H->CountdownS, *H->GateState, H->Entered, H->FieldSize, H->Position, H->Total, H->Lap, H->Laps,
			*H->AheadName, H->GapAheadS, *H->BehindName, H->GapBehindS, MXRaceFlagName(H->Flag), H->bYellowAhead ? *FString::Printf(TEXT(" (yellow %.0f m ahead)"), H->YellowAtM) : TEXT(""),
			*H->HoleshotName, H->bHoleshotMine ? TEXT(" (his)") : TEXT(""));
		if (H->Kind != TEXT("race")) S += FString::Printf(TEXT(", jumps left %d, best %.1f, last %.1f (%s)%s"), H->AttemptsLeft, H->BestScore, H->LastScore, *H->LastScoreText, H->bHasJump ? TEXT(", jump known") : TEXT(""));
		S += FString::Printf(TEXT(", %d riders on the map"), H->Riders.Num());
		for (const FMXHudResult& R : H->Results) S += FString::Printf(TEXT(" | P%d %s %.1f s +%.1f%s"), R.Position, *R.Name, R.TimeS, R.GapS, R.Score > 0.0 ? *FString::Printf(TEXT(" score %.1f"), R.Score) : TEXT(""));
		UE_LOG(LogTemp, Warning, TEXT("MXVenue hud: %s"), *S);
	}));
