// MXTrafficGraph.h - WORLD LIFE: the lane graph the traffic drives on, read from Content/WorldLife/<Map>_traffic.json (baked by
// Tools/worldlife/t01_traffic_graph.py from ROADS/TOWN's lanes.json). UE cm. Segments are lane pieces between nodes and short turn
// curves through each node; a vehicle follows one segment by arc length and picks the next from Next at its end. Turns carry the
// approach pieces they yield to (right of way: the minor road yields to the major, a left turn off the major yields to the oncoming).
#pragma once

#include "CoreMinimal.h"

struct FMXTrafficSeg
{
	int32 Id = 0;
	bool bTurn = false;        // a turn curve through a node (else a lane piece)
	bool bUTurn = false;
	FString Road;
	int32 Node = INDEX_NONE;   // turns: the node they cross
	int32 FromNode = INDEX_NONE, ToNode = INDEX_NONE;   // lane pieces
	int32 TurnTo = INDEX_NONE; // turns: the departure piece
	TArray<FVector> Pts;
	TArray<float> Cum;         // cumulative length at each point (cm)
	float Length = 0.0f;
	float SpeedLimit = 0.0f;   // cm/s
	float HalfWidth = 0.0f;    // half the lane width (cm)
	bool bGravel = false;
	TArray<int32> Next;        // lane piece: the turns leaving its end; turn: {TurnTo}
	TArray<int32> YieldTo;     // turns: approach pieces with priority
	FBox Bounds;
};

struct FMXTrafficNode
{
	int32 Id = 0;
	bool bJunction = false;
	FVector P = FVector::ZeroVector;
	TArray<int32> Turns;       // every turn through it (the "box")
	TArray<int32> Approaches;  // lane pieces ending here
};

struct FMXParkingSpot
{
	FVector P = FVector::ZeroVector;
	float Yaw = 0.0f;
	FName Kind;                // driveway / lot / paddock
	int32 Seg = INDEX_NONE;    // the nearest lane piece and point index (a driving car can pull in from there)
	int32 Idx = 0;
	TWeakObjectPtr<AActor> Occupant;   // run time
	bool bBlocked = false;             // 11-08: a DRIVE truck / van is parked here (Content/Drive/drive.json spots): never used
};

class FMXTrafficGraph
{
public:
	bool Load(const FString& JsonPath, FString& OutError);
	bool IsLoaded() const { return Segments.Num() > 0; }

	TArray<FMXTrafficSeg> Segments;
	TArray<FMXTrafficNode> Nodes;
	TArray<FMXParkingSpot> Parking;
	float LaneLengthCm = 0.0f;   // lane pieces only

	// a point / direction on a segment at arc length S (clamped)
	FVector PointAt(const FMXTrafficSeg& Seg, float S) const;
	FVector DirAt(const FMXTrafficSeg& Seg, float S) const;   // unit, horizontal-ish (keeps the lane's slope)
	// heading change (rad) over the next Ahead cm from S, following Next[0] past the end (for the curve speed)
	float TurnAhead(int32 SegId, float S, float Ahead) const;
	// nearest lane point to P within MaxDist (cm): the segment, its S and the distance; false = none
	bool Nearest(const FVector& P, float MaxDist, int32& OutSeg, float& OutS, float& OutDist, bool bLanesOnly = true) const;
	// lane pieces that come within Radius of P (by bounds), for spawning
	void SegmentsNear(const FVector& P, float Radius, TArray<int32>& Out) const;
	float LaneLengthNear(const FVector& P, float Radius) const;

private:
	// spatial hash of lane-piece points: cell -> (seg, point index)
	TMap<FIntPoint, TArray<TPair<int32, int32>>> Cells;
	static constexpr float CellCm = 5000.0f;
	FIntPoint CellOf(const FVector& P) const { return FIntPoint(FMath::FloorToInt(P.X / CellCm), FMath::FloorToInt(P.Y / CellCm)); }
};
