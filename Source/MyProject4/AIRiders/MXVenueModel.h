// MXVenueModel.h - VEHICLES 2026-11-11 (COORD for Johnny: "i want every track every 20 min riders line up at gates for a race be mindful of
// how busy that will make a computer so do draw distance or whatever best method is and, during downtime practice").
// The NUMBERS for every track: a deterministic lap-time model. Same inputs = same answer, so a track nobody is near costs nothing until
// someone asks (the phone, an NPC, a puppet, the full racers when the player arrives): no actors, no ticking.
//   schedule  every IntervalS (20 min) per track, each at its own offset (golden-ratio spacing by discovery order: never all at once)
//   cycle k   race k starts at OffsetS + k * IntervalS (seconds of the real clock, so it carries on across loads and maps)
//   phases    PRACTICE (from the last race's results to 2 min before the next) -> GATHER (riders to the gate) -> STAGED (30 s) ->
//             RACE (Laps laps; ends when the last rider is in) -> RESULTS (60 s) -> PRACTICE ...
//   riders    Racers per track, each with a skill (lap time x 0.94 .. 1.06), names from a pool (the same pros travel between tracks)
//   race      lap time = base (lap length / 40 km/h) x skill x (1 +- 1.5 %) + a crash (8 % a lap: 6 .. 15 s); lap 1 adds the start lane
//   practice  stints of 2 .. 5 laps at 3 .. 15 % off race pace, then pulled off for 30 .. 90 s, then out again
// Plain C++ (std only) so Tools/vehicles/races/venue_model_test.cpp tests it without Unreal. Copied into Source/MyProject4/AIRiders.
#pragma once
#include <cstdint>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>
#include <cctype>

namespace mxvr
{
inline uint64_t Mix(uint64_t X)   // splitmix64
{
	X += 0x9E3779B97F4A7C15ull;
	X = (X ^ (X >> 30)) * 0xBF58476D1CE4E5B9ull;
	X = (X ^ (X >> 27)) * 0x94D049BB133111EBull;
	return X ^ (X >> 31);
}
inline double U(uint64_t Seed, int64_t A, int64_t B = 0, int64_t C = 0, int64_t D = 0)   // uniform [0, 1)
{
	uint64_t H = Mix(Seed ^ Mix(uint64_t(A) * 0x100000001B3ull ^ Mix(uint64_t(B) + 0x51ull) ^ Mix(uint64_t(C) * 31ull + 7ull) ^ Mix(uint64_t(D) * 131ull + 3ull)));
	return double(H >> 11) * (1.0 / 9007199254740992.0);
}
inline uint64_t SeedOf(const std::string& Key)   // FNV-1a
{
	uint64_t H = 1469598103934665603ull;
	for (unsigned char Ch : Key) { H ^= Ch; H *= 1099511628211ull; }
	return Mix(H);
}

static const char* const NamePool[] = { "Dakota Reyes", "Max Kowalski", "Tyler Brandt", "Jesse Moreau", "Cody Hale", "Luca Ferri", "Ryan Okafor",
	"Sam Lindqvist", "Nico Alvarez", "Brody Walsh", "Kai Tanaka", "Austin Pike", "Mason Grier", "Eli Vasquez", "Jonas Berg", "Theo Laurent",
	"Wes Callahan", "Dante Russo", "Finn Mercer", "Owen Strand", "Rafa Ortega", "Liam Doyle", "Ty Becker", "Hugo Martel" };
constexpr int NumNames = int(sizeof(NamePool) / sizeof(NamePool[0]));   // 24

enum class EPhase : uint8_t { Practice, Gather, Staged, Race, Results };
// what a cycle is: a race, or a BEST WHIP contest (tracks with a big enough jump, every 3rd cycle: 3 jumps each, the best score wins;
// PHYSICS scores the human's jumps from the bike's attitude), or FMX (a placeholder: never scheduled until Johnny's trick animations exist)
enum class EKind : uint8_t { Race, Whip, Fmx };
enum class ECourse : uint8_t { MX, SX, SM };
inline const char* CourseName(ECourse C) { return C == ECourse::SX ? "SX" : (C == ECourse::SM ? "SM" : "MX"); }
inline ECourse CourseFromName(const std::string& Layout)   // "Hopper_SX" -> SX, "Suika_SM" / "..._SM" -> SM, else MX
{
	std::string U; for (char c : Layout) U += char(c >= 'a' && c <= 'z' ? c - 32 : c);
	auto Tok = [&](const char* t) { const std::string s(t); size_t p = U.find(s);
		while (p != std::string::npos) { const bool a = p == 0 || !isalnum((unsigned char)U[p - 1]); const bool b = p + s.size() >= U.size() || !isalnum((unsigned char)U[p + s.size()]);
			if (a && b) return true; p = U.find(s, p + 1); } return false; };
	if (Tok("SX") || Tok("SUPERCROSS")) return ECourse::SX;
	if (Tok("SM") || Tok("SUPERMOTO")) return ECourse::SM;
	return ECourse::MX;
}
// AMA-style moto points (MX overall): 25, 22, 20, 18, 16, 15 .. 1 for 20th
inline int MotoPoints(int Pos) { static const int P[] = { 25, 22, 20, 18, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1 }; return Pos >= 1 && Pos <= 20 ? P[Pos - 1] : 0; }
// the event's OVERALL from each entrant's finishing position per race (0 = did not start / finish): MX / SM by points (tie: the better
// last moto), SX Triple Crown by the lowest sum of positions (a missed main counts as last + 1; tie: the better last main).
// Returns entrant indices in overall order.
inline std::vector<int> Overall(ECourse C, const std::vector<std::vector<int>>& Pos, int FieldSize)
{
	const int N = int(Pos.size());
	std::vector<int> Ord(N); for (int i = 0; i < N; i++) Ord[i] = i;
	auto LastRace = [&](int i) { return Pos[i].empty() || Pos[i].back() <= 0 ? 1000 : Pos[i].back(); };
	if (C == ECourse::SX)
	{
		auto Sum = [&](int i) { int s = 0; for (int p : Pos[i]) s += p > 0 ? p : FieldSize + 1; return s; };
		std::stable_sort(Ord.begin(), Ord.end(), [&](int a, int b) { return Sum(a) != Sum(b) ? Sum(a) < Sum(b) : LastRace(a) < LastRace(b); });
	}
	else
	{
		auto Pts = [&](int i) { int s = 0; for (int p : Pos[i]) s += MotoPoints(p); return s; };
		std::stable_sort(Ord.begin(), Ord.end(), [&](int a, int b) { return Pts(a) != Pts(b) ? Pts(a) > Pts(b) : LastRace(a) < LastRace(b); });
	}
	return Ord;
}
inline const char* KindName(EKind K) { return K == EKind::Whip ? "Best Whip" : (K == EKind::Fmx ? "FMX" : "race"); }
inline const char* PhaseName(EPhase P)
{
	switch (P) { case EPhase::Practice: return "practice"; case EPhase::Gather: return "gather"; case EPhase::Staged: return "staged";
	             case EPhase::Race: return "race"; default: return "results"; }
}

struct Race;

struct Track
{
	std::string Key;            // "<Map>/<Layout>"
	uint64_t Seed = 0;
	double LapM = 1500.0;       // the lap's length
	double StartM = 150.0;      // the start lane (gate -> the lap)
	int Racers = 6;
	double IntervalS = 1200.0;  // 20 min
	double OffsetS = 0.0;       // this track's first race: its discovery index on the golden-ratio sequence (any number of tracks stays spread;
	                            // a newly found track never moves the others)
	double BaseKph = 40.0;      // the AI's average race pace
	bool bWhipJump = false;     // a jump fit for a Best Whip contest (the caller sets it: UMXRaceEventsSubsystem from the layout's longest jump)
	ECourse Course = ECourse::MX;   // MX / SX / SM (the caller sets it from the venue data): the event format + the bikes allowed
	mutable std::vector<Race> Cache;       // the last few races made (RaceOf): a race only changes every IntervalS
	mutable std::vector<int64_t> CacheK;
	void Init(const std::string& InKey, int Index, double InLapM, double InStartM, int InRacers, double InIntervalS)
	{
		Key = InKey; Seed = SeedOf(InKey); LapM = std::max(200.0, InLapM); StartM = std::max(0.0, InStartM);
		Racers = std::max(1, std::min(InRacers, NumNames)); IntervalS = std::max(300.0, InIntervalS);
		Cache.clear(); CacheK.clear();
		OffsetS = std::fmod(0.13 + 0.6180339887498949 * double(Index), 1.0) * IntervalS;
	}
	double BaseLapS() const { return LapM / (BaseKph / 3.6); }
	int Laps() const   // a race of about 5 minutes, 2 .. 5 laps, and never longer than the interval allows
	{
		int L = int(std::lround(330.0 / BaseLapS()));
		L = std::max(2, std::min(L, 5));
		while (L > 1 && (L * BaseLapS() * 1.25 + StartM / (BaseKph / 3.6)) > IntervalS - 360.0) L--;
		return L;
	}
	double Skill(int R) const { return 0.94 + 0.12 * U(Seed, 11, R); }   // x lap time
	const char* Name(int R) const { return NamePool[(int(Seed % uint64_t(NumNames)) + R * 5) % NumNames]; }   // 5 and 24 coprime: distinct
	double StartOf(int64_t K) const { return OffsetS + double(K) * IntervalS; }
	int64_t CycleAt(double T) const { return int64_t(std::floor((T - OffsetS) / IntervalS)); }   // the race at or before T
	// EVENTS (Johnny: "motos should be 2 moto format for mx and tripple crown for sx"): an event = consecutive slots of one track:
	//   MX / SM: moto 1, moto 2 (+ a Best Whip contest as a third slot where the track has a whip jump; SM: never)
	//   SX: main 1, main 2, main 3 (the Triple Crown; no whip contest)
	int EventSlots() const { return Course == ECourse::SX ? 3 : ((bWhipJump && Course == ECourse::MX) ? 3 : 2); }
	int EventRaces() const { return Course == ECourse::SX ? 3 : 2; }
	int64_t EventOf(int64_t K) const { const int64_t P = EventSlots(); return K >= 0 ? K / P : -((-K + P - 1) / P); }
	int SlotOf(int64_t K) const { const int64_t P = EventSlots(); return int(((K % P) + P) % P); }
	int64_t FirstOf(int64_t Ev) const { return Ev * EventSlots(); }
	EKind KindOf(int64_t K) const { return SlotOf(K) >= EventRaces() ? EKind::Whip : EKind::Race; }
	int MotoOf(int64_t K) const { return KindOf(K) == EKind::Race ? SlotOf(K) + 1 : 0; }   // 1-based moto / main; 0 = not a race
	double Talent(int R) const { return 1.0 - (Skill(R) - 0.94) / 0.12; }   // 0 .. 1 (1 = the fastest)
};

constexpr double GatherS = 120.0, StagedS = 30.0, ResultsS = 60.0;

// ---- the race of cycle K
struct RaceRider
{
	std::vector<double> Cum;   // Cum[l] = seconds from the drop to the end of lap l (l = 0 .. Laps-1)
	std::vector<double> DownS; // DownS[l] = seconds lost to a crash in lap l (0 = none)
	std::vector<double> DownAt;// where in lap l it happened (0 .. 1 of the lap's riding)
	double FinishS = 0.0;
	double BestLapS = 0.0;     // its best full lap (lap 2 on; lap 1 carries the start lane)
	int Crashes = 0;
};
struct Race
{
	int64_t K = 0;
	EKind Kind = EKind::Race;
	int Laps = 0;
	std::vector<RaceRider> R;
	std::vector<double> Score;    // Best Whip: each rider's best of 3 (0 .. 100; a crash scores 0)
	double DurationS = 0.0;     // the last rider in
	std::vector<int> Order;     // finishing order (rider indices)
};
inline Race MakeRace(const Track& T, int64_t K)
{
	Race Out; Out.K = K; Out.Kind = T.KindOf(K); Out.Laps = Out.Kind == EKind::Race ? T.Laps() : 0;
	if (Out.Kind != EKind::Race)   // BEST WHIP: 3 jumps each, in turn, about 20 s apart
	{
		for (int i = 0; i < T.Racers; i++)
		{
			double Best = 0.0;
			for (int a = 0; a < 3; a++)
				if (U(T.Seed, 41, K, i, a) >= 0.06) Best = std::max(Best, std::min(100.0, 50.0 + 35.0 * T.Talent(i) + 15.0 * (U(T.Seed, 42, K, i, a) - 0.5)));
			Out.Score.push_back(Best);
			RaceRider RR; RR.FinishS = 30.0 + 20.0 * (2 * T.Racers + i); Out.R.push_back(RR);   // its last jump
			Out.Order.push_back(i);
		}
		Out.DurationS = 30.0 + 20.0 * 3 * T.Racers;
		std::stable_sort(Out.Order.begin(), Out.Order.end(), [&](int A, int B) { return Out.Score[size_t(A)] > Out.Score[size_t(B)]; });
		return Out;
	}
	const double Base = T.BaseLapS(), StartS = T.StartM / (T.BaseKph / 3.6);
	for (int i = 0; i < T.Racers; i++)
	{
		RaceRider RR;
		double C = 0.0;
		for (int l = 0; l < Out.Laps; l++)
		{
			double Lt = Base * T.Skill(i) * (1.0 + 0.03 * (U(T.Seed, 21, K, i, l) - 0.5));
			if (l == 0) Lt += StartS * T.Skill(i);
			double Dn = 0.0;
			if (U(T.Seed, 22, K, i, l) < 0.08) { Dn = 6.0 + 9.0 * U(T.Seed, 23, K, i, l); RR.Crashes++; }
			RR.DownS.push_back(Dn); RR.DownAt.push_back(0.1 + 0.8 * U(T.Seed, 24, K, i, l));
			Lt += Dn;
			if (l > 0) RR.BestLapS = RR.BestLapS > 0.0 ? std::min(RR.BestLapS, Lt) : Lt;   // its best full lap (lap 1 carries the start lane)
			C += Lt;
			RR.Cum.push_back(C);
		}
		RR.FinishS = C;
		if (RR.BestLapS <= 0.0) RR.BestLapS = C;
		Out.DurationS = std::max(Out.DurationS, C);
		Out.R.push_back(RR);
	}
	for (int i = 0; i < T.Racers; i++) Out.Order.push_back(i);
	std::stable_sort(Out.Order.begin(), Out.Order.end(), [&](int A, int B) { return Out.R[size_t(A)].FinishS < Out.R[size_t(B)].FinishS; });
	return Out;
}

// the race of cycle K, made once and kept (game thread only)
inline const Race& RaceOf(const Track& T, int64_t K)
{
	for (size_t i = 0; i < T.CacheK.size(); i++) if (T.CacheK[i] == K) return T.Cache[i];
	if (T.Cache.size() >= 3) { T.Cache.erase(T.Cache.begin()); T.CacheK.erase(T.CacheK.begin()); }
	T.Cache.push_back(MakeRace(T, K)); T.CacheK.push_back(K);
	return T.Cache.back();
}

// the numbers' OVERALL of event Ev (every AI rider rode every race of it): rider indices in overall order
inline std::vector<int> OverallOf(const Track& T, int64_t Ev, std::vector<std::vector<int>>* OutPos = nullptr);

// ---- where a rider is
struct RiderState
{
	EPhase Phase = EPhase::Practice;
	bool bOnTrack = false;       // false = pulled off / in the pits (draw nothing), or finished and parked
	bool bOnStartLane = false;   // true: S is along the start lane (gate -> the lap); else along the lap
	bool bAtGate = false;        // gather / staged: on its gate slot
	double S = 0.0;              // metres along the start lane or the lap
	double Progress = 0.0;       // race: metres covered since the drop (the order); practice: 0
	int Lap = 0;                 // race: laps done
	bool bFinished = false;
	double SpeedMs = 0.0;
	bool bDown = false;          // race: crashed, stopped where it went down (a yellow flag there)
};

struct TrackState
{
	EPhase Phase = EPhase::Practice;
	int64_t K = 0;               // the race this phase belongs to (practice / gather / staged: the NEXT race)
	double StartsAt = 0.0;       // that race's drop (real clock)
	double PhaseLeftS = 0.0;
	double Tau = 0.0;            // race / results: seconds since the drop
	int Laps = 0;
	EKind Kind = EKind::Race;    // what the cycle K is
};

inline TrackState StateAt(const Track& T, double Now, Race* OutRace = nullptr)
{
	TrackState S;
	const int64_t K = T.CycleAt(Now);
	const double Sk = T.StartOf(K);
	const Race& R = RaceOf(T, K);
	const double Tau = Now - Sk;
	S.Kind = R.Kind;
	if (Tau < R.DurationS) { S.Phase = EPhase::Race; S.K = K; S.StartsAt = Sk; S.Tau = Tau; S.PhaseLeftS = R.DurationS - Tau; S.Laps = R.Laps; if (OutRace) *OutRace = R; return S; }
	if (Tau < R.DurationS + ResultsS) { S.Phase = EPhase::Results; S.K = K; S.StartsAt = Sk; S.Tau = Tau; S.PhaseLeftS = R.DurationS + ResultsS - Tau; S.Laps = R.Laps; if (OutRace) *OutRace = R; return S; }
	const double Next = T.StartOf(K + 1);
	S.K = K + 1; S.StartsAt = Next; S.Kind = T.KindOf(K + 1); S.Laps = S.Kind == EKind::Race ? T.Laps() : 0;
	if (Now < Next - GatherS) { S.Phase = EPhase::Practice; S.PhaseLeftS = Next - GatherS - Now; }
	else if (Now < Next - StagedS) { S.Phase = EPhase::Gather; S.PhaseLeftS = Next - StagedS - Now; }
	else { S.Phase = EPhase::Staged; S.PhaseLeftS = Next - Now; }
	return S;
}

// the race rider at Tau seconds after the drop
inline RiderState RaceRiderAt(const Track& T, const Race& R, int i, double Tau)
{
	if (R.Kind != EKind::Race)   // a contest: riding laps (over the jump) at practice pace, spread round the lap
	{
		RiderState O; O.Phase = EPhase::Race; O.bOnTrack = true;
		const double Pace = T.BaseLapS() * T.Skill(i) * 1.08;
		O.S = std::fmod(U(T.Seed, 43, R.K, i) * T.LapM + Tau / Pace * T.LapM, T.LapM); O.SpeedMs = T.LapM / Pace;
		return O;
	}
	RiderState O; O.Phase = EPhase::Race; O.bOnTrack = true;
	const RaceRider& RR = R.R[size_t(i)];
	if (Tau >= RR.FinishS) { O.bFinished = true; O.Lap = R.Laps; O.Progress = T.StartM + R.Laps * T.LapM + (1e6 - RR.FinishS); O.S = 0.0; O.bOnTrack = false; return O; }
	int l = 0;
	while (l < R.Laps - 1 && Tau >= RR.Cum[size_t(l)]) l++;
	const double T0 = l == 0 ? 0.0 : RR.Cum[size_t(l - 1)], T1 = RR.Cum[size_t(l)];
	// the lap's riding time is (T1 - T0 - Dn); a crash stops the rider at DownAt of it for Dn seconds
	const double Dn = RR.DownS[size_t(l)], Ride = std::max(1e-6, T1 - T0 - Dn), Cs = T0 + RR.DownAt[size_t(l)] * Ride;
	double Rt = Tau - T0;
	if (Dn > 0.0 && Tau >= Cs) { if (Tau < Cs + Dn) { Rt = Cs - T0; O.bDown = true; } else Rt -= Dn; }
	const double F = std::max(0.0, std::min(1.0, Rt / Ride));
	const double Len = l == 0 ? T.StartM + T.LapM : T.LapM;
	const double D = F * Len;
	O.Lap = l;
	O.SpeedMs = O.bDown ? 0.0 : Len / Ride;
	if (l == 0 && D < T.StartM) { O.bOnStartLane = true; O.S = D; O.Progress = D; }
	else { O.S = l == 0 ? D - T.StartM : D; O.Progress = T.StartM + l * T.LapM + O.S; }
	return O;
}

// practice: Window0 = when this practice began (the last race's results over), Now within the practice phase
inline RiderState PracticeRiderAt(const Track& T, int64_t NextK, int i, double Window0, double Now)
{
	RiderState O; O.Phase = EPhase::Practice;
	double t = Window0 + 15.0 * U(T.Seed, 31, NextK, i);   // they head out one by one
	double S0 = U(T.Seed, 32, NextK, i) * T.LapM;          // and spread round the lap
	const double Base = T.BaseLapS() * T.Skill(i);
	for (int j = 0; j < 64 && t <= Now; j++)
	{
		const int Laps = 2 + int(4.0 * U(T.Seed, 33, NextK, i, j));
		const double Pace = Base * (1.03 + 0.12 * U(T.Seed, 34, NextK, i, j));
		const double Ride = Laps * Pace, Pit = 30.0 + 60.0 * U(T.Seed, 35, NextK, i, j);
		if (Now < t + Ride)
		{
			const double D = S0 + (Now - t) / Pace * T.LapM;
			O.bOnTrack = true; O.S = std::fmod(D, T.LapM); O.SpeedMs = T.LapM / Pace;
			return O;
		}
		if (Now < t + Ride + Pit) { O.bOnTrack = false; return O; }   // pulled off
		S0 = 0.0;   // out again from the start of the lap (the pit exit)
		t += Ride + Pit;
	}
	return O;   // before its first stint: in the pits
}

struct Snapshot
{
	TrackState S;
	Race R;                // the race (race / results phases)
	double Window0 = 0.0;  // practice: when it began (the last race's results over)
};
inline Snapshot Snap(const Track& T, double Now)
{
	Snapshot X;
	X.S = StateAt(T, Now, &X.R);
	if (X.S.Phase == EPhase::Practice || ((X.S.Phase == EPhase::Gather || X.S.Phase == EPhase::Staged) && X.S.Kind != EKind::Race))
		X.Window0 = T.StartOf(X.S.K - 1) + RaceOf(T, X.S.K - 1).DurationS + ResultsS;
	return X;
}
inline RiderState RiderIn(const Track& T, const Snapshot& X, int i, double Now)
{
	if (X.S.Phase == EPhase::Race) return RaceRiderAt(T, X.R, i, X.S.Tau);
	RiderState O; O.Phase = X.S.Phase;
	if (X.S.Phase == EPhase::Results) { O.bFinished = true; return O; }
	if ((X.S.Phase == EPhase::Gather || X.S.Phase == EPhase::Staged) && X.S.Kind == EKind::Race) { O.bAtGate = true; O.bOnTrack = true; return O; }
	return PracticeRiderAt(T, X.S.K, i, X.Window0, Now);
}

inline RiderState RiderAt(const Track& T, int i, double Now)
{
	Race R;
	const TrackState S = StateAt(T, Now, &R);
	if (S.Phase == EPhase::Race) return RaceRiderAt(T, R, i, S.Tau);
	RiderState O; O.Phase = S.Phase;
	if (S.Phase == EPhase::Results) { O.bFinished = true; O.bOnTrack = false; return O; }
	if ((S.Phase == EPhase::Gather || S.Phase == EPhase::Staged) && S.Kind == EKind::Race) { O.bAtGate = true; O.bOnTrack = true; return O; }
	const Race& Last = RaceOf(T, S.K - 1);
	return PracticeRiderAt(T, S.K, i, T.StartOf(S.K - 1) + Last.DurationS + ResultsS, Now);
}
inline std::vector<int> OverallOf(const Track& T, int64_t Ev, std::vector<std::vector<int>>* OutPos)
{
	std::vector<std::vector<int>> Pos(size_t(T.Racers));
	for (int r = 0; r < T.EventRaces(); r++)
	{
		const Race& R = RaceOf(T, T.FirstOf(Ev) + r);
		for (int p = 0; p < int(R.Order.size()); p++) Pos[size_t(R.Order[size_t(p)])].push_back(p + 1);
	}
	if (OutPos) *OutPos = Pos;
	return Overall(T.Course, Pos, T.Racers);
}
}   // namespace mxvr
