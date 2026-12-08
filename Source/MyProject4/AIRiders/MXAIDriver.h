// MXAIDriver.h - VEHICLES AI RIDERS step 2 (2026-11-11): the AI rider's driver, UE-free (the game's AMXAIRider and the offline harness
// Tools/vehicles/ai/ai_harness.cpp run the same code). It rides an mxb::BikeSim along a racing line:
//   Path      the line (a venue layout's Lap / StartLane, sim metres) resampled every 2 m, its curvature, and a SPEED PLAN: Johnny's own
//             speed there when a recording of him on this line exists (SetRecordedSpeeds), else the corner limit sqrt(alat / k) over a 12 m
//             window, both capped by vmax and smoothed backwards by the braking limit (v^2 = v_next^2 + 2 decel ds) and forwards by accel
//   Driver    pure pursuit on the line (+ its lane offset) -> the lean the turn needs, atan(v^2 k / g), as the core's lean command
//             (in.steer = lean / the core's full-stick lean limit, balance assist on); throttle / brakes on the speed plan (PI, the front
//             brake leading); gears from the rpm; a rider ahead in the same lane within 8 m -> its speed, a lane step to the freer side
// The caller steps the sim (2000 Hz), reads Crashed() (the core's crash latch or fallen) and respawns on the line (RespawnAt).
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include "../v2/MXBSim.h"   // (the harness: /I Source/MyProject4/AIRiders)

namespace mxai {
using mxb::V3;

inline double WrapPi(double a) { while (a > 3.141592653589793) a -= 6.283185307179586; while (a < -3.141592653589793) a += 6.283185307179586; return a; }

struct Path
{
	std::vector<V3> P;          // sim m, every Step
	std::vector<double> K;      // signed curvature (1/m; + = turning right, toward +Y with X forward), 12 m smoothed
	std::vector<double> V;      // the speed plan (m/s)
	std::vector<double> Rec;    // Johnny's recorded speed here (m/s; 0 = none)
	std::vector<double> G;      // the ground grade along the line (rad, + = up), from the line's own heights
	std::vector<double> Jump;   // the take-off speed planned at a lip (m/s; 0 = no lip here)
	bool bClosed = true;
	double Step = 2.0, Length = 0.0;

	int Num() const { return int(P.size()); }
	int Wrap(int i) const { const int n = Num(); return bClosed ? ((i % n) + n) % n : std::clamp(i, 0, n - 1); }

	void Build(const std::vector<V3>& Pts, bool bInClosed, double InStep = 2.0)
	{
		bClosed = bInClosed; Step = InStep; P.clear();
		std::vector<V3> Q = Pts;
		if (bClosed && Q.size() > 1) Q.push_back(Q.front());
		double carry = 0.0;
		for (size_t i = 0; i + 1 < Q.size(); i++)
		{
			const V3 a = Q[i], b = Q[i + 1];
			const double L = mxb::len(b - a);
			double s = carry;
			while (s < L) { P.push_back(a + (b - a) * (s / std::max(L, 1e-9))); s += Step; }
			carry = s - L;
		}
		if (!bClosed && !Q.empty()) P.push_back(Q.back());
		Length = Step * Num();
		K.assign(Num(), 0.0);
		const int w = 3;   // +-6 m
		for (int i = 0; i < Num(); i++)
		{
			const V3 a = P[Wrap(i - w)], b = P[i], c = P[Wrap(i + w)];
			const double h1 = std::atan2(b.y - a.y, b.x - a.x), h2 = std::atan2(c.y - b.y, c.x - b.x);
			K[i] = WrapPi(h2 - h1) / (w * Step);   // the two chords' midpoints are w steps apart
		}
		Rec.assign(Num(), 0.0);
		G.assign(Num(), 0.0);
		for (int i = 0; i < Num(); i++) G[i] = std::atan2(P[Wrap(i + 1)].z - P[Wrap(i - 1)].z, 2.0 * Step);
		Jump.assign(Num(), 0.0);
	}
	// JUMPS: a lip = the top of a face (grade over 14 deg for 3 m+, then it eases or drops). Its take-off speed: the speed whose arc from the
	// lip (launched at the face's angle) meets the ground with the least speed INTO the ground (the landing's downslope taken), >= 5 m/s;
	// the approach is held at sqrt(v^2 + 2 g h) of the face below it (the face eats speed) and nothing brakes on a face
	void PlanJumps()
	{
		const int n = Num();
		Jump.assign(n, 0.0);
		for (int i = 2; i < n; i++)
		{
			const int a = Wrap(i - 1), b = Wrap(i - 2);
			if (!(G[a] > 0.24 && G[b] > 0.24 && G[i] < G[a] - 0.12)) continue;   // the face ends here
			const double th = 0.5 * (G[a] + G[b]);
			const V3 lip = P[a];
			double bestV = 0.0, bestCost = 1e9;
			for (double v = 5.0; v <= 24.0; v += 0.5)
			{
				const double vx = v * std::cos(th), vz = v * std::sin(th);
				double cost = 1e9;
				for (int k = 1; k < 60; k++)   // up to 120 m on
				{
					const int j = Wrap(a + k);
					const double d = k * Step, tt = d / vx, z = lip.z + 0.2 + vz * tt - 4.905 * tt * tt;
					if (z > P[j].z) continue;
					const double vzi = vz - 9.81 * tt;                                // vertical speed at touch-down
					const double gs = G[j];                                            // the ground's slope there
					const double vn = std::fabs(vzi * std::cos(gs) - vx * std::sin(gs)); // speed into the ground
					cost = vn + (k < 3 ? 5.0 : 0.0);                                   // a case on the lip
					break;
				}
				if (cost < bestCost) { bestCost = cost; bestV = v; }
			}
			Jump[a] = bestV;
		}
	}
	V3 Tangent(int i) const { V3 d = P[Wrap(i + 1)] - P[Wrap(i - 1)]; d.z = 0; const double l = mxb::len(d); return l > 1e-6 ? d / l : V3(1, 0, 0); }
	V3 Right(int i) const { const V3 t = Tangent(i); return V3(-t.y, t.x, 0.0); }   // X fwd, Y right: right of (tx, ty) = (-ty, tx)
	// nearest point, searching hint-back .. hint+ahead (hint < 0: everywhere)
	int Nearest(const V3& p, int hint, int back = 10, int ahead = 40) const
	{
		int best = 0; double bd = 1e30;
		if (hint < 0) { for (int i = 0; i < Num(); i++) { const double d = std::hypot(p.x - P[i].x, p.y - P[i].y); if (d < bd) { bd = d; best = i; } } return best; }
		for (int k = -back; k <= ahead; k++) { const int i = Wrap(hint + k); const double d = std::hypot(p.x - P[i].x, p.y - P[i].y); if (d < bd) { bd = d; best = i; } }
		return best;
	}
	// lateral offset of p from the line at i (m, + = right)
	double Lateral(const V3& p, int i) const { const V3 r = Right(i); return (p.x - P[i].x) * r.x + (p.y - P[i].y) * r.y; }

	void PlanSpeeds(double ALat, double VMax, double Decel, double Accel, double RecScale = 1.0)
	{
		const int n = Num();
		V.assign(n, VMax);
		for (int i = 0; i < n; i++)
		{
			double k = 0.0;
			for (int j = -3; j <= 3; j++) k = std::max(k, std::fabs(K[Wrap(i + j)]));
			V[i] = std::min(VMax, std::sqrt(ALat / std::max(k, 1e-4)));
			if (Rec[i] > 0.5) V[i] = std::min(VMax, Rec[i] * RecScale);   // Johnny's own speed where he rode this line
		}
		// crests (convex in the vertical, not a planned lip): slow enough to stay on the ground over them, v^2 k_v < 0.8 g
		for (int i = 0; i < n; i++)
		{
			const double kv = (G[Wrap(i - 2)] - G[Wrap(i + 2)]) / (4.0 * Step);
			bool lip = false;
			for (int k = -2; k <= 2; k++) lip |= Jump[Wrap(i + k)] > 0.0;
			if (kv > 0.01 && !lip) V[i] = std::min(V[i], std::sqrt(0.8 * 9.81 / kv));
		}
		// the jumps' take-off speeds, carried down their faces (h = the climb from that point to the lip)
		for (int i = 0; i < n; i++)
		{
			if (Jump[i] <= 0.0) continue;
			V[i] = std::min(VMax, Jump[i]);
			for (int k = 1; k < 15; k++)
			{
				const int j = Wrap(i - k);
				if (G[j] < 0.10) break;
				const double h = std::max(0.0, P[i].z - P[j].z);
				V[j] = std::min(VMax, std::sqrt(Jump[i] * Jump[i] + 2.0 * 9.81 * h));
			}
		}
		const int passes = bClosed ? 2 : 1;
		for (int p = 0; p < passes; p++)
			for (int i = n - 2 + (bClosed ? 1 : 0); i >= 0; i--) { const int j = Wrap(i + 1); V[i] = std::min(V[i], std::sqrt(V[j] * V[j] + 2.0 * Decel * Step)); }
		for (int p = 0; p < passes; p++)
			for (int i = 1; i < n + (bClosed ? 1 : 0); i++) { const int a = Wrap(i - 1), b = Wrap(i); V[b] = std::min(V[b], std::sqrt(V[a] * V[a] + 2.0 * Accel * Step)); }
	}
	// Johnny's recorded speeds: (x, y, speed m/s) samples near the line (within MaxDist m) -> the median per point, gaps filled across
	void SetRecordedSpeeds(const std::vector<V3>& Samples, double MaxDist = 3.0)
	{
		const int n = Num();
		std::vector<std::vector<double>> B(n);
		int hint = -1;
		for (const V3& s : Samples)
		{
			const int i = Nearest(V3(s.x, s.y, 0), hint, 30, 60);
			const double d = std::hypot(s.x - P[i].x, s.y - P[i].y);
			if (d > 30.0) { hint = -1; continue; }
			hint = i;
			if (d <= MaxDist) B[i].push_back(s.z);
		}
		Rec.assign(n, 0.0);
		for (int i = 0; i < n; i++) if (B[i].size() >= 2) { auto& b = B[i]; std::nth_element(b.begin(), b.begin() + b.size() / 2, b.end()); Rec[i] = b[b.size() / 2]; }
		// short gaps (< 30 m) filled linearly
		for (int i = 0; i < n; i++)
		{
			if (Rec[i] > 0.0) continue;
			int a = i - 1, b = i + 1;
			while (b < i + 16 && Rec[Wrap(b)] <= 0.0) b++;
			if (Rec[Wrap(a)] > 0.0 && Rec[Wrap(b)] > 0.0 && b < i + 16) Rec[i] = Rec[Wrap(a)] + (Rec[Wrap(b)] - Rec[Wrap(a)]) * double(1) / double(b - a);
		}
	}
	int RecordedPoints() const { int c = 0; for (double r : Rec) c += r > 0.0; return c; }
};

inline double YawOf(const Path& L, int i) { const V3 t = L.Tangent(i); return std::atan2(t.y, t.x); }

struct Other { V3 Pos; V3 Vel; };   // another rider (AI or the player), sim m / m/s

#define MXAI_HAS_SLIDE 1   // the harness reads the 11-11 round-2 knobs when this is defined
struct DriverParams
{
	double LookMin = 8.0, LookPerV = 1.0;    // pursuit look-ahead: max(LookMin, LookPerV * v) m
	double LeanGain = 1.0;                   // x the lean the pursuit arc needs
	double LeanMax = 0.61;                   // rad (40 deg), never asked past this: dirt
	double SpeedKp = 0.18, SpeedKi = 0.08;   // throttle per (m/s) error, its integral
	double ThrottleMax = 1.0;
	double BrakeKp = 0.35;                   // lever per (m/s) over the plan
	double BrakeLeadT = 1.0;                 // s: the speed target is the plan here or this far ahead, the lower
	double LaneMax = 1.6;                    // m either side of the line
	double FollowGap = 8.0;                  // m: a rider closer ahead in the lane = follow / pass
	double Skill = 1.0;                      // x the speed plan (0.85 .. 1.0: the field spread)
	double PreviewT = 0.5;                   // s: the curvature feed-forward looks this far ahead (the lean lag)
	double LatKp = 0.4, LatKd = 1.0;         // lateral PD: m/s^2 per m of error, per m/s of error rate (soft: the harness, 11-11)
	double LeanTau = 0.08;                   // s: the lean command's low-pass (the bike cannot follow faster; a raw one oscillates)
	double SlipMax = 0.18;                   // rear slip ratio past which the throttle is cut back (traction)
	double AirLandT = 0.4, AirKp = 3.0, AirKd = 0.4;   // air pitch: the landing grade this far on (s), PD gains
	double LaunchThrottle = 0.55;            // throttle cap below 6 m/s (no wheelies / spin off the line)
	double SlideMax = 0.10;                  // rad: the rear stepping out (heading vs travel) past this cuts the throttle (power slides)
	double LeanThrottle = 0.6;               // throttle cap leaned: 1 - this x (|lean| - 15 deg) / 30 deg (floor 0.3)
	double ThrottleRate = 2.0;               // /s: how fast the throttle opens (it closes at once)
	double AirLevel = 0.5;                   // per control tick: the lean command decays to upright in the air (0 = off)
	double AirYawKp = 3.0;                   // air yaw stick per rad of heading off the flight line
};

struct Driver
{
	const Path* Line = nullptr;
	DriverParams Prm;
	int Idx = -1;
	double Lane = 0.0, LaneTarget = 0.0;   // m, + right
	double ThrI = 0.2;
	double LeanCmd = 0.0;                    // rad, low-passed
	double TcCut = 0.0;                      // traction cut 0..1
	double PrevThr = 0.0;                    // the last tick's throttle (the opening rate)
	double AbsR = 1.0;                       // the rear brake's ABS factor
	double StuckT = 0.0;                     // s below 1 m/s while the plan wants to go (wedged on a face, turned across)
	bool Stuck() const { return StuckT > 3.0; }   // the caller treats it as down (back on the line)
	double FaceLean = 1.0;                   // x the weight-back on a face (harness A/B)
	double PrevPitch = 0.0;                  // rad, the last control tick's (the air pitch rate)
	double LastTarget = 0.0;
	double Progress = 0.0;                  // metres ridden along the line (laps x length + s)
	int Laps = 0;

	void Reset(int AtIdx) { Idx = AtIdx; ThrI = 0.2; Lane = LaneTarget; LeanCmd = 0.0; TcCut = 0.0; PrevThr = 0.0; StuckT = 0.0; AbsR = 1.0; bLapArmed = false; }
	bool bLapArmed = false;   // a lap counts once the rider has been past half the line

	// one control update (call at ~100 Hz before the substeps); Others = everyone else near (AI + player)
	void Control(const mxb::BikeSim& B, mxb::Input& In, const std::vector<Other>& Others)
	{
		const Path& L = *Line;
		const V3 c = B.chassisOrigin();
		const int prev = Idx;
		Idx = L.Nearest(c, Idx);
		if (Idx > L.Num() / 3 && Idx < 2 * L.Num() / 3) bLapArmed = true;
		if (prev >= 0 && L.bClosed && bLapArmed && Idx < L.Num() / 4 && prev > 3 * L.Num() / 4) { Laps++; bLapArmed = false; }
		Progress = Laps * L.Length + Idx * L.Step;
		const V3 fw = B.R.col(0);
		const double v = std::max(0.0, B.forwardSpeed());
		// traffic: the nearest rider ahead in a 3 m wide corridor around my lane
		double vT = std::min(L.V[Idx], L.V[L.Wrap(Idx + int(std::round(v * Prm.BrakeLeadT / L.Step)))]) * Prm.Skill;
		const V3 t = L.Tangent(Idx);
		double gapAhead = 1e9, vAhead = 0.0, latAhead = 0.0;
		for (const Other& o : Others)
		{
			const V3 d = o.Pos - c;
			const double along = d.x * t.x + d.y * t.y;
			if (along < 0.5 || along > 3.0 * Prm.FollowGap) continue;
			const double lat = L.Lateral(o.Pos, L.Nearest(o.Pos, Idx, 5, 30)) - Lane;
			if (std::fabs(lat) > 1.6) continue;
			if (along < gapAhead) { gapAhead = along; vAhead = o.Vel.x * t.x + o.Vel.y * t.y; latAhead = lat; }
		}
		if (gapAhead < Prm.FollowGap)
		{
			vT = std::min(vT, std::max(0.0, vAhead - 0.5 * (Prm.FollowGap - gapAhead)));
			LaneTarget = std::clamp(Lane + (latAhead > 0.0 ? -2.0 : 2.0), -Prm.LaneMax, Prm.LaneMax);   // step away from it
		}
		else if (gapAhead > 2.5 * Prm.FollowGap) LaneTarget *= 0.995;   // drift back to the line when clear
		Lane += std::clamp(LaneTarget - Lane, -0.02, 0.02);   // ~2 m/s sideways at 100 Hz
		// lateral control: the line's curvature a preview time ahead (feed-forward; the lean lags ~0.3 s) + PD on the lateral error to my
		// lane (+ right) and the heading error -> the lateral acceleration wanted -> the lean, atan(a / g)
		const int pv = L.Wrap(Idx + int(std::round(std::max(2.0, v * Prm.PreviewT) / L.Step)));
		double kff = 0.0;
		for (int j = -2; j <= 2; j++) kff += L.K[L.Wrap(pv + j)];
		kff /= 5.0;
		const double ey = L.Lateral(c, Idx) - Lane;
		const double epsi = WrapPi(std::atan2(fw.y, fw.x) - YawOf(L, Idx));
		const double vv = std::max(v, 2.5);
		const double aLat = vv * vv * kff - Prm.LatKp * ey - Prm.LatKd * vv * std::sin(epsi);
		const double lean = std::clamp(Prm.LeanGain * std::atan(aLat / 9.81), -Prm.LeanMax, Prm.LeanMax);
		LeanCmd += (lean - LeanCmd) * std::min(1.0, 0.01 / std::max(Prm.LeanTau, 0.01));
		const double limit = std::max(B.leanHelpPhi > 0.05 ? B.leanHelpPhi : 0.85, 0.3);
		In.steer = std::clamp(LeanCmd / limit, -1.0, 1.0);
		In.balanceAssist = true;
		In.autoClutch = true;
		// speed
		LastTarget = vT;
		StuckT = (v < 1.0 && vT > 3.0) ? StuckT + 0.01 : 0.0;
		const double e = vT - v;
		ThrI = std::clamp(ThrI + Prm.SpeedKi * e * 0.01, 0.0, Prm.ThrottleMax);
		In.throttle = std::clamp(ThrI + Prm.SpeedKp * e, 0.0, Prm.ThrottleMax);
		const bool grounded = B.wsF.inContact || B.wsR.inContact;
		// traction: the rear's slip ratio over SlipMax cuts the throttle (fast down, slow back); a launch cap; a wheelie (nose up on the
		// ground past 12 deg) cuts it too
		const double slip = B.wsR.inContact ? B.slipRatioR() : 0.0;
		// the rear stepping out: the heading against the ground travel (both horizontal), on the ground above walking pace
		const double slide = (grounded && v > 3.0) ? std::fabs(WrapPi(std::atan2(fw.y, fw.x) - std::atan2(B.vcm.y, B.vcm.x))) : 0.0;
		TcCut = (slip > Prm.SlipMax || slide > Prm.SlideMax) ? std::min(1.0, TcCut + 0.25) : std::max(0.0, TcCut - 0.02);
		double cap = v < 6.0 ? Prm.LaunchThrottle + (1.0 - Prm.LaunchThrottle) * v / 6.0 : 1.0;
		cap = std::min(cap, std::max(0.3, 1.0 - Prm.LeanThrottle * (std::fabs(B.rollAngle()) - 0.26) / 0.52));
		if (B.wsR.inContact && !B.wsF.inContact && B.pitchAngle() > 0.21) cap = std::min(cap, 0.2);
		In.throttle = std::min(In.throttle * (1.0 - 0.8 * TcCut), cap);
		In.throttle = std::min(In.throttle, PrevThr + Prm.ThrottleRate * 0.01);
		ThrI = std::min(ThrI, cap);
		const double grade = L.G[Idx];
		if (e < -0.3 && grounded && grade < 0.12)   // never on a face (it would stall on it); steep downhill: the rear mostly
		{
			// less front brake the more it is leaned (the front tucks); the rear does the rest
			const double leanK = std::clamp(1.0 - std::fabs(B.rollAngle()) / 0.6, 0.25, 1.0);
			In.throttle = 0.0; ThrI = std::min(ThrI, 0.3);
			In.frontBrake = std::clamp(-Prm.BrakeKp * (e + 0.3), 0.0, 0.9) * leanK * (grade < -0.2 ? 0.5 : 1.0);
			In.rearBrake = std::clamp(-0.8 * Prm.BrakeKp * (e + 0.3), 0.0, 0.7) * (0.4 + 0.6 * leanK);
		}
		else { In.frontBrake = 0.0; In.rearBrake = 0.0; }
		if (!grounded) { In.frontBrake = 0.0; In.rearBrake = 0.0; }   // never brake in the air
		// ABS on the rear: it locking (slip ratio past -0.15) or stepping out lets the lever off (fast off, slow back on)
		AbsR = (B.slipRatioR() < -0.15 || slide > Prm.SlideMax) ? std::max(0.0, AbsR - 0.5) : std::min(1.0, AbsR + 0.05);
		In.rearBrake *= AbsR;
		In.stand = 1.0;
		In.leanX = 0.0; In.leanY = 0.0; In.airPitch = In.airRoll = In.airYaw = 0.0;
		// IN THE AIR: the bike pitched to the ground it will land on (the line's grade where it comes down, ~0.4 s on) and the roll levelled,
		// on the core's air stick channels (nose up +, roll right +); the body back on a face's lip (no nose-dive)
		const double pitch = B.pitchAngle(), roll = B.rollAngle();
		const double pitchRate = (pitch - PrevPitch) / 0.01;
		PrevPitch = pitch;
		if (!grounded)
		{
			const int land = L.Wrap(Idx + int(std::round(std::max(2.0, v * Prm.AirLandT) / L.Step)));
			const double want = 0.5 * (L.G[land] + L.G[L.Wrap(land + 1)]);
			In.airPitch = std::clamp(Prm.AirKp * (want - pitch) - Prm.AirKd * pitchRate, -1.0, 1.0);
			In.airRoll = std::clamp(-Prm.AirKp * roll, -1.0, 1.0);
			// the nose to the flight line (+ = nose right): a bike that leaves a rut / lip yawing lands sideways and goes down
			if (v > 2.0) In.airYaw = std::clamp(Prm.AirYawKp * WrapPi(std::atan2(B.vcm.y, B.vcm.x) - std::atan2(fw.y, fw.x)), -1.0, 1.0);
			In.throttle = std::min(In.throttle, 0.6);   // no wheel speed-up to kick the nose up on landing
			// the lean command back to upright in the air: it lands on straight bars (a full lean command on touchdown snaps them over)
			if (Prm.AirLevel > 0.0) { LeanCmd *= 1.0 - Prm.AirLevel; In.steer = std::clamp(LeanCmd / limit, -1.0, 1.0); }
		}
		else if (L.G[Idx] > 0.25) In.leanX = -0.4 * FaceLean;   // on a face: weight back
		PrevThr = In.throttle;
	}
	// gears (call at the control rate; the core shifts on shiftUp / shiftDown). Up on the tach while the rear grips; down from the GROUND
	// speed: each gear's rpm per m/s is learned while it drives (the auto-clutch drops the tach to idle under braking: a tach rule
	// downshifts to first at speed and the engine braking steps the rear out). No downshift leaned past 25 deg.
	double RpmPerV[16] = {};
	double ShiftCd = 0.0;
	void Shift(mxb::BikeSim& B, double Dt)
	{
		ShiftCd -= Dt;
		if (B.P.freewheel) return;
		const int top = int(B.P.gearRatios.size());
		const int g = B.gear;
		if (g < 1 || g > top || top > 15) return;
		const double v = std::max(0.0, B.forwardSpeed()), r = B.rpm(), slip = std::fabs(B.slipRatioR());
		const bool grounded = B.wsF.inContact || B.wsR.inContact;
		if (grounded && B.wsR.inContact && slip < 0.08 && v > 3.0 && B.clutchEng > 0.95 && r > 2500.0)
			RpmPerV[g] = RpmPerV[g] > 0.0 ? RpmPerV[g] + (r / v - RpmPerV[g]) * 0.05 : r / v;
		auto perV = [&](int k) -> double {
			if (RpmPerV[k] > 0.0) return RpmPerV[k];
			for (int j = 1; j <= top; j++) if (RpmPerV[j] > 0.0) return RpmPerV[j] * B.P.gearRatios[size_t(k - 1)] / B.P.gearRatios[size_t(j - 1)];
			return 0.0;
		};
		if (ShiftCd > 0.0) return;
		const double lim = B.P.limiterRPM > 1000.0 ? B.P.limiterRPM : 12000.0;
		// up on the tach only when the GROUND speed agrees (a spinning rear / a rear in the air reads high: up to 5th at 30 km/h, then it lugs)
		const double atV = perV(g) * v;
		if (grounded && B.wsR.inContact && slip < 0.15 && r > 0.80 * lim && (atV <= 0.0 || atV > 0.70 * lim) && g < top) { B.shiftUp(); ShiftCd = 0.4; return; }
		if (g > 1 && grounded && std::fabs(B.rollAngle()) < 0.44)
		{
			const double now = perV(g) * v, down = perV(g - 1) * v;
			if (now > 0.0 && now < 0.45 * lim && down < 0.75 * lim) { B.shiftDown(); ShiftCd = 0.4; }
		}
	}
};

// the respawn point: BackM metres back along the line from where it went down, then on back (up to 40 m) to a LEVEL spot (the ground 1 m
// either side within 15 cm, the grade under 8 deg: a spawn on a rut wall or a face tips straight over). Repeat = how many times in a row
// it went down near here: the second time it is put 25 m PAST the spot instead (an AI must not loop on one bad place)
inline int RespawnIndex(const Path& L, int AtIdx, const mxb::GroundFn* G = nullptr, int Repeat = 0, double BackM = 12.0)
{
	auto level = [&](int i) {
		if (!G) return true;
		const V3 p = L.P[i], r = L.Right(i), t = L.Tangent(i);
		const double zl = (*G)(p - r + V3(0, 0, 3)).point.z, zr = (*G)(p + r + V3(0, 0, 3)).point.z;
		const double zb = (*G)(p - t * 2.0 + V3(0, 0, 3)).point.z, zf = (*G)(p + t * 2.0 + V3(0, 0, 3)).point.z;
		if (!(std::fabs(zl - zr) < 0.15 && std::fabs(zf - zb) < 4.0 * 0.14)) return false;
		for (int j = 0; j <= int(20.0 / L.Step); j++) if (L.G[L.Wrap(i + j)] > 0.2) return false;   // a run-up: from a stop it cannot climb a face
		return true;
	};
	if (Repeat >= 1)
	{
		for (int k = 0; k < 60; k++) { const int i = L.Wrap(AtIdx + int(25.0 / L.Step) + k); if (level(i)) return i; }
		return L.Wrap(AtIdx + int(25.0 / L.Step));
	}
	const int b0 = int(BackM / L.Step);
	for (int k = 0; k < 40; k++) { const int i = L.Wrap(AtIdx - b0 - k); if (level(i)) return i; }
	return L.Wrap(AtIdx - b0);
}
inline double YawAt(const Path& L, int i) { const V3 t = L.Tangent(i); return std::atan2(t.y, t.x); }
}   // namespace mxai
