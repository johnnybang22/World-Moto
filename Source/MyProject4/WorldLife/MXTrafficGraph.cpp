// MXTrafficGraph.cpp - see the header.
#include "MXTrafficGraph.h"
#include "Misc/FileHelper.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

static FVector ReadVec(const TArray<TSharedPtr<FJsonValue>>& A)
{
	return A.Num() >= 3 ? FVector(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber()) : FVector::ZeroVector;
}

bool FMXTrafficGraph::Load(const FString& JsonPath, FString& OutError)
{
	Segments.Reset(); Nodes.Reset(); Parking.Reset(); Cells.Reset(); LaneLengthCm = 0.0f;
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *JsonPath)) { OutError = FString::Printf(TEXT("cannot read %s"), *JsonPath); return false; }
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) { OutError = FString::Printf(TEXT("bad json in %s"), *JsonPath); return false; }

	const TArray<TSharedPtr<FJsonValue>>* JNodes = nullptr;
	if (Root->TryGetArrayField(TEXT("nodes"), JNodes))
	{
		Nodes.SetNum(JNodes->Num());
		for (const TSharedPtr<FJsonValue>& V : *JNodes)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			const int32 Id = O->GetIntegerField(TEXT("id"));
			if (!Nodes.IsValidIndex(Id)) continue;
			FMXTrafficNode& N = Nodes[Id];
			N.Id = Id;
			N.bJunction = O->GetStringField(TEXT("kind")) == TEXT("junction");
			N.P = ReadVec(O->GetArrayField(TEXT("p")));
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* JSegs = nullptr;
	if (!Root->TryGetArrayField(TEXT("segments"), JSegs) || JSegs->Num() == 0) { OutError = TEXT("no segments"); return false; }
	Segments.SetNum(JSegs->Num());
	for (const TSharedPtr<FJsonValue>& V : *JSegs)
	{
		const TSharedPtr<FJsonObject> O = V->AsObject();
		const int32 Id = O->GetIntegerField(TEXT("id"));
		if (!Segments.IsValidIndex(Id)) continue;
		FMXTrafficSeg& S = Segments[Id];
		S.Id = Id;
		S.bTurn = O->GetStringField(TEXT("kind")) == TEXT("turn");
		S.Road = O->GetStringField(TEXT("road"));
		S.SpeedLimit = O->GetNumberField(TEXT("speed_kmh")) / 3.6 * 100.0;
		S.HalfWidth = O->GetNumberField(TEXT("width_cm")) * 0.5f;
		S.bGravel = O->GetStringField(TEXT("surface")) == TEXT("gravel");
		for (const TSharedPtr<FJsonValue>& PV : O->GetArrayField(TEXT("pts"))) S.Pts.Add(ReadVec(PV->AsArray()));
		S.Cum.SetNum(S.Pts.Num());
		S.Bounds = FBox(ForceInit);
		for (int32 I = 0; I < S.Pts.Num(); I++)
		{
			S.Cum[I] = I == 0 ? 0.0f : S.Cum[I - 1] + (S.Pts[I] - S.Pts[I - 1]).Size2D();
			S.Bounds += S.Pts[I];
		}
		S.Length = S.Cum.Num() ? S.Cum.Last() : 0.0f;
		if (S.bTurn)
		{
			S.Node = O->GetIntegerField(TEXT("node"));
			S.FromNode = O->GetIntegerField(TEXT("frm"));   // the approach piece
			S.TurnTo = O->GetIntegerField(TEXT("to"));
			S.bUTurn = O->HasField(TEXT("uturn")) && O->GetBoolField(TEXT("uturn"));
			S.Next.Add(S.TurnTo);
			for (const TSharedPtr<FJsonValue>& YV : O->GetArrayField(TEXT("yield_to"))) S.YieldTo.Add((int32)YV->AsNumber());
		}
		else
		{
			S.FromNode = O->GetIntegerField(TEXT("from_node"));
			S.ToNode = O->GetIntegerField(TEXT("to_node"));
			LaneLengthCm += S.Length;
		}
	}
	// wire the turns to their approaches and nodes
	for (FMXTrafficSeg& S : Segments)
	{
		if (!S.bTurn) continue;
		if (Segments.IsValidIndex(S.FromNode)) Segments[S.FromNode].Next.Add(S.Id);
		if (Nodes.IsValidIndex(S.Node)) Nodes[S.Node].Turns.Add(S.Id);
	}
	for (const FMXTrafficSeg& S : Segments)
		if (!S.bTurn && Nodes.IsValidIndex(S.ToNode)) Nodes[S.ToNode].Approaches.Add(S.Id);
	// the spatial hash (lane pieces)
	for (const FMXTrafficSeg& S : Segments)
	{
		if (S.bTurn) continue;
		for (int32 I = 0; I < S.Pts.Num(); I++) Cells.FindOrAdd(CellOf(S.Pts[I])).Add(TPair<int32, int32>(S.Id, I));
	}
	const TArray<TSharedPtr<FJsonValue>>* JPark = nullptr;
	if (Root->TryGetArrayField(TEXT("parking"), JPark))
	{
		for (const TSharedPtr<FJsonValue>& V : *JPark)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FMXParkingSpot P;
			P.P = ReadVec(O->GetArrayField(TEXT("p")));
			P.Yaw = O->GetNumberField(TEXT("yaw"));
			P.Kind = FName(*O->GetStringField(TEXT("kind")));
			P.Seg = O->GetIntegerField(TEXT("seg"));
			P.Idx = O->GetIntegerField(TEXT("idx"));
			Parking.Add(P);
		}
	}
	return true;
}

FVector FMXTrafficGraph::PointAt(const FMXTrafficSeg& Seg, float S) const
{
	if (Seg.Pts.Num() == 0) return FVector::ZeroVector;
	if (Seg.Pts.Num() == 1 || S <= 0.0f) return Seg.Pts[0];
	if (S >= Seg.Length) return Seg.Pts.Last();
	int32 I = 1;
	while (I < Seg.Cum.Num() - 1 && Seg.Cum[I] < S) I++;
	const float L = Seg.Cum[I] - Seg.Cum[I - 1];
	const float T = L > 1e-3f ? (S - Seg.Cum[I - 1]) / L : 0.0f;
	return FMath::Lerp(Seg.Pts[I - 1], Seg.Pts[I], T);
}

FVector FMXTrafficGraph::DirAt(const FMXTrafficSeg& Seg, float S) const
{
	if (Seg.Pts.Num() < 2) return FVector::ForwardVector;
	int32 I = 1;
	while (I < Seg.Cum.Num() - 1 && Seg.Cum[I] < S) I++;
	return (Seg.Pts[I] - Seg.Pts[I - 1]).GetSafeNormal();
}

float FMXTrafficGraph::TurnAhead(int32 SegId, float S, float Ahead) const
{
	if (!Segments.IsValidIndex(SegId)) return 0.0f;
	const FMXTrafficSeg* Seg = &Segments[SegId];
	const FVector D0 = DirAt(*Seg, S);
	float Left = Ahead;
	float Pos = S;
	FVector D1 = D0;
	for (int32 Hops = 0; Hops < 3 && Left > 0.0f; Hops++)
	{
		const float Step = FMath::Min(Left, Seg->Length - Pos);
		Pos += Step; Left -= Step;
		D1 = DirAt(*Seg, FMath::Max(Pos - 1.0f, 0.0f));
		if (Left <= 0.0f || Seg->Next.Num() == 0) break;
		Seg = &Segments[Seg->Next[0]];
		Pos = 0.0f;
	}
	const float Dot = FMath::Clamp(FVector::DotProduct(FVector(D0.X, D0.Y, 0).GetSafeNormal(), FVector(D1.X, D1.Y, 0).GetSafeNormal()), -1.0f, 1.0f);
	return FMath::Acos(Dot);
}

bool FMXTrafficGraph::Nearest(const FVector& P, float MaxDist, int32& OutSeg, float& OutS, float& OutDist, bool bLanesOnly) const
{
	OutSeg = INDEX_NONE; OutDist = MaxDist;
	const FIntPoint C = CellOf(P);
	const int32 R = FMath::Max(1, FMath::CeilToInt(MaxDist / CellCm));
	TSet<int32> Seen;
	for (int32 DX = -R; DX <= R; DX++)
		for (int32 DY = -R; DY <= R; DY++)
		{
			const TArray<TPair<int32, int32>>* List = Cells.Find(FIntPoint(C.X + DX, C.Y + DY));
			if (!List) continue;
			for (const TPair<int32, int32>& E : *List)
			{
				const FMXTrafficSeg& Seg = Segments[E.Key];
				// the two polyline edges around this point
				for (int32 I = FMath::Max(E.Value, 1); I <= FMath::Min(E.Value + 1, Seg.Pts.Num() - 1); I++)
				{
					const FVector A = Seg.Pts[I - 1], B = Seg.Pts[I];
					const FVector AB = B - A;
					const float L2 = AB.SizeSquared2D();
					const float T = L2 > 1e-3f ? FMath::Clamp(FVector::DotProduct(FVector(P - A), AB) / L2, 0.0f, 1.0f) : 0.0f;
					const FVector Q = A + AB * T;
					const float D = FVector::Dist2D(P, Q);
					if (D < OutDist) { OutDist = D; OutSeg = Seg.Id; OutS = Seg.Cum[I - 1] + (Seg.Cum[I] - Seg.Cum[I - 1]) * T; }
				}
			}
		}
	if (!bLanesOnly && OutSeg == INDEX_NONE)
	{
		for (const FMXTrafficSeg& Seg : Segments)
		{
			if (!Seg.bTurn || Seg.Bounds.ComputeSquaredDistanceToPoint(P) > MaxDist * MaxDist) continue;
			for (int32 I = 1; I < Seg.Pts.Num(); I++)
			{
				const float D = FMath::PointDistToSegment(P, Seg.Pts[I - 1], Seg.Pts[I]);
				if (D < OutDist) { OutDist = D; OutSeg = Seg.Id; OutS = Seg.Cum[I - 1]; }
			}
		}
	}
	return OutSeg != INDEX_NONE;
}

void FMXTrafficGraph::SegmentsNear(const FVector& P, float Radius, TArray<int32>& Out) const
{
	Out.Reset();
	const float R2 = Radius * Radius;
	for (const FMXTrafficSeg& S : Segments)
		if (!S.bTurn && S.Bounds.ComputeSquaredDistanceToPoint(P) <= R2) Out.Add(S.Id);
}

float FMXTrafficGraph::LaneLengthNear(const FVector& P, float Radius) const
{
	float L = 0.0f;
	const float R2 = Radius * Radius;
	for (const FMXTrafficSeg& S : Segments)
	{
		if (S.bTurn) continue;
		for (int32 I = 1; I < S.Pts.Num(); I++)
			if (FVector::DistSquared2D(S.Pts[I], P) <= R2) L += S.Cum[I] - S.Cum[I - 1];
	}
	return L;
}
