// MXAIRider.cpp - VEHICLES AI RIDERS (2026-11-11): one AI rider (see the header). The MXR1 reader below mirrors
// AMXBikeV2TestPawn::ReplaySerialize (v2/MXBikeV2Replay.cpp) for reading only: a format change there must be made here too.
#include "MXAIRider.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXBParamsRoster.h"
#include "../v2/MXMetaRiderSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Camera/CameraComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/MemoryReader.h"

namespace MXAIR
{
constexpr uint32 ReplayMagic = 0x3152584D;   // MXR1
const TCHAR* const PartNames[6] = { TEXT("SteerPivot"), TEXT("FrontSuspension"), TEXT("FrontWheelPivot"), TEXT("Swingarm"), TEXT("RearWheelPivot"), TEXT("RiderPivot") };
const TCHAR* const PartStems[5] = { TEXT("steer"), TEXT("fsusp"), TEXT("wheel_f"), TEXT("rsusp"), TEXT("wheel_r") };

void ReadXf(FArchive& Ar, FMXGhostXf& X)
{
	Ar << X.Q.X << X.Q.Y << X.Q.Z << X.Q.W << X.P.X << X.P.Y << X.P.Z;
	X.Q.Normalize();
}

FTransform Blend(const FMXGhostXf& A, const FMXGhostXf& B, float Alpha)
{
	return FTransform(FQuat::Slerp(FQuat(A.Q), FQuat(B.Q), Alpha), FMath::Lerp(FVector(A.P), FVector(B.P), double(Alpha)));
}

// a frame the ghost can show: the rider on the bike, not crashed, all five parts. MX Bikes' rider mesh needs root-relative bones (flag 16,
// recorded from 2026-11-10); the mannequin's component sits at the root, so its older frames are root-relative already
bool Rideable(const FMXGhostFrame& F)
{
	return (F.RiderMesh == 0 || (F.RiderMesh == 1 && (F.Flags & 16))) && !(F.Flags & 1) && F.NumBones > 0 && (F.PartMask & 0x1F) == 0x1F;
}
}

// ---- the file ----------------------------------------------------------------------------------------------------------------------------------
TSharedPtr<FMXGhostRide> FMXGhostRide::Load(const FString& Path, FString& Error)
{
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *Path)) { Error = TEXT("cannot read"); return nullptr; }
	FMemoryReader Ar(Bytes, true);
	TSharedPtr<FMXGhostRide> R = MakeShared<FMXGhostRide>();
	R->File = Path;
	uint32 Magic = 0;
	Ar << Magic;
	if (Magic != MXAIR::ReplayMagic) { Error = TEXT("not an MXR1 ride"); return nullptr; }
	Ar << R->Map;
	Ar << R->RateHz;
	for (int32 K = 0; K < 2; K++)
	{
		int32 N = 0;
		Ar << N;
		if (N < 0 || N > 1000 || Ar.IsError()) { Error = TEXT("bad bone list"); return nullptr; }
		R->BoneNames[K].SetNum(N);
		for (int32 I = 0; I < N; I++) { FString S; Ar << S; R->BoneNames[K][I] = FName(*S); }
	}
	int32 NF = 0;
	Ar << NF;
	if (NF < 2 || NF > 10000000 || Ar.IsError()) { Error = TEXT("no frames"); return nullptr; }
	R->Frames.SetNum(NF);
	for (int32 I = 0; I < NF && !Ar.IsError(); I++)
	{
		FMXGhostFrame& F = R->Frames[I];
		Ar << F.T;
		MXAIR::ReadXf(Ar, F.Root);
		Ar << F.PartMask << F.RiderMesh << F.Flags;
		for (int32 P = 0; P < 6; P++) if (F.PartMask & (1 << P)) MXAIR::ReadXf(Ar, F.Parts[P]);
		int32 NB = 0;
		Ar << NB;
		if (NB < 0 || NB > 1000) { Error = TEXT("bad bone count"); return nullptr; }
		F.Bone0 = R->Bones.Num();
		F.NumBones = NB;
		for (int32 B = 0; B < NB; B++) MXAIR::ReadXf(Ar, R->Bones.AddDefaulted_GetRef());
		float Rpm, Throttle, BrakeF, BrakeR, Pitch, Volume;
		int32 Gear;
		Ar << Rpm << F.SpeedKph << Throttle << BrakeF << BrakeR << Pitch << Volume << Gear;
	}
	if (Ar.IsError()) { Error = TEXT("truncated"); return nullptr; }
	R->Bones.Shrink();

	// the riding stretches: runs of rideable frames without a respawn jump (> 5 m between frames, or a time gap), cut where it stood
	// still for more than 3 s; standing ends trimmed; 12 s at least
	const TArray<FMXGhostFrame>& Fr = R->Frames;
	auto Jump = [&Fr](int32 I) {
		const float Dt = Fr[I].T - Fr[I - 1].T;
		const double D = FVector::Dist(FVector(Fr[I].Root.P), FVector(Fr[I - 1].Root.P));
		const double MaxCms = FMath::Max(Fr[I].SpeedKph, Fr[I - 1].SpeedKph) / 3.6 * 100.0;
		return Dt > 1.0f || Dt < 0.0f || D > 500.0 + 2.0 * MaxCms * Dt;   // more than twice the dash speed's travel + 5 m: a respawn
	};
	int32 I = 0;
	while (I < NF)
	{
		while (I < NF && !MXAIR::Rideable(Fr[I])) I++;
		const int32 RunA = I;
		I++;
		while (I < NF && MXAIR::Rideable(Fr[I]) && !Jump(I)) I++;
		const int32 RunB = I - 1;
		if (RunA >= NF || RunB <= RunA) continue;
		int32 SegA = -1, LastMoving = -1;
		for (int32 J = RunA; J <= RunB; J++)
		{
			if (Fr[J].SpeedKph < 5.0f) continue;
			if (SegA >= 0 && Fr[J].T - Fr[LastMoving].T > 3.0f)
			{
				if (Fr[LastMoving].T - Fr[SegA].T >= 12.0f) R->Segments.Add(FIntPoint(SegA, LastMoving));
				SegA = -1;
			}
			if (SegA < 0) SegA = J;
			LastMoving = J;
		}
		if (SegA >= 0 && Fr[LastMoving].T - Fr[SegA].T >= 12.0f) R->Segments.Add(FIntPoint(SegA, LastMoving));
	}
	if (R->Segments.Num() == 0) { Error = TEXT("no riding stretch of 12 s (on the bike, moving, recorded from 2026-11-10)"); return nullptr; }
	return R;
}

// ---- the actor -------------------------------------------------------------------------------------------------------------------------------
AMXAIRider::AMXAIRider()
{
	PrimaryActorTick.bCanEverTick = false;   // UMXAIRidersSubsystem drives it
	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	RootComponent = Body;
	for (int32 I = 0; I < 5; I++)
	{
		UStaticMeshComponent* C = CreateDefaultSubobject<UStaticMeshComponent>(MXAIR::PartNames[I]);
		C->SetupAttachment(Body);
		PartMeshes.Add(C);
	}
	RiderPivot = CreateDefaultSubobject<USceneComponent>(TEXT("RiderPivot"));
	RiderPivot->SetupAttachment(Body);
	Rider = CreateDefaultSubobject<UPoseableMeshComponent>(TEXT("AIRiderPose"));
	Rider->SetupAttachment(Body);
	TArray<UPrimitiveComponent*> Prims;
	Prims.Add(Body.Get());
	Prims.Add(Rider.Get());
	for (const TObjectPtr<UStaticMeshComponent>& C : PartMeshes) Prims.Add(C.Get());
	for (UPrimitiveComponent* P : Prims)
	{
		P->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		P->SetGenerateOverlapEvents(false);
		P->SetCanEverAffectNavigation(false);
	}
	Rider->SetVisibility(false);
	SetActorEnableCollision(false);
	SpectateCam = CreateDefaultSubobject<UCameraComponent>(TEXT("SpectateCam"));
	SpectateCam->SetupAttachment(Body);
	SpectateCam->SetRelativeLocationAndRotation(FVector(-480.0, 0.0, 190.0), FRotator(-12.0, 0.0, 0.0));
	SpectateCam->SetFieldOfView(80.0f);
}

void AMXAIRider::BeginPlay()
{
	Super::BeginPlay();
	// METAHUMAN RIDERS' follower: with the menu Rider 1 / 2 a MetaHuman rides this rider's mesh too (it hides when AIRiderPose is hidden)
	if (UMXMetaRiderSubsystem* M = UMXMetaRiderSubsystem::GetMetaRider(this)) M->WatchActor(this);
}

void AMXAIRider::SetupLook(int32 InVehicleIndex, USkinnedAsset* Mannequin, const TArray<UMaterialInterface*>& InMannequinMats,
                           USkinnedAsset* GameRider, const TArray<UMaterialInterface*>& InGameRiderMats)
{
	VehicleIndex = InVehicleIndex;
	const FMXVehicleDef D = UMXVehicleComponent::GetVehicleDef(VehicleIndex);
	auto Load = [&D](const TCHAR* Stem) { return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s/%s.%s"), *D.Content, Stem, Stem)); };
	Body->SetStaticMesh(Load(TEXT("chassis")));
	for (int32 I = 0; I < 5; I++) PartMeshes[I]->SetStaticMesh(Load(MXAIR::PartStems[I]));
	MannequinAsset = Mannequin;
	GameRiderAsset = GameRider;
	MannequinMats.Reset(); for (UMaterialInterface* M : InMannequinMats) MannequinMats.Add(M);
	GameRiderMats.Reset(); for (UMaterialInterface* M : InGameRiderMats) GameRiderMats.Add(M);
	RiderKind = -1;
	MapRide = nullptr;
}

void AMXAIRider::UseRiderMesh(int32 Kind)
{
	if (Kind == RiderKind) return;
	USkinnedAsset* A = Kind == 1 ? GameRiderAsset.Get() : MannequinAsset.Get();
	if (!A) A = Kind == 1 ? MannequinAsset.Get() : GameRiderAsset.Get();   // the other one rather than none
	RiderKind = Kind;
	MapRide = nullptr;
	if (!A) { Rider->SetVisibility(false); return; }
	Rider->SetSkinnedAssetAndUpdate(A);
	const TArray<TObjectPtr<UMaterialInterface>>& Mats = (A == GameRiderAsset.Get()) ? GameRiderMats : MannequinMats;
	for (int32 I = 0; I < Mats.Num(); I++) if (Mats[I]) Rider->SetMaterial(I, Mats[I]);
	Rider->SetRelativeTransform(FTransform::Identity);
}

void AMXAIRider::StartGhost(TSharedPtr<const FMXGhostRide> InRide, int32 InSeg, float OffsetS)
{
	Ride = InRide;
	Seg = Ride.IsValid() ? FMath::Clamp(InSeg, 0, Ride->Segments.Num() - 1) : 0;
	SegT = Ride.IsValid() ? FMath::Clamp(OffsetS, 0.0f, Ride->SegmentSeconds(Seg)) : 0.0f;
	Cursor = Ride.IsValid() ? Ride->Segments[Seg].X : 0;
	TickGhost(0.0f, true);
}

bool AMXAIRider::TickGhost(float Dt, bool bPoseRider)
{
	if (!Ride.IsValid() || Ride->Segments.Num() == 0) return false;
	const FIntPoint S = Ride->Segments[Seg];
	const TArray<FMXGhostFrame>& Fr = Ride->Frames;
	SegT += Dt;
	const float T = Fr[S.X].T + SegT;
	if (T >= Fr[S.Y].T) return false;
	if (Cursor < S.X || Cursor >= S.Y || Fr[Cursor].T > T) Cursor = S.X;
	while (Cursor + 1 < S.Y && Fr[Cursor + 1].T <= T) Cursor++;
	const FMXGhostFrame& A = Fr[Cursor];
	const FMXGhostFrame& B = Fr[Cursor + 1];
	const float Alpha = B.T > A.T ? FMath::Clamp((T - A.T) / (B.T - A.T), 0.0f, 1.0f) : 0.0f;
	ApplyFrame(A, B, Alpha, bPoseRider);
	SpeedKph = FMath::Lerp(A.SpeedKph, B.SpeedKph, Alpha);
	return true;
}

void AMXAIRider::ApplyFrame(const FMXGhostFrame& A, const FMXGhostFrame& B, float Alpha, bool bPoseRider)
{
	SetActorTransform(MXAIR::Blend(A.Root, B.Root, Alpha), false, nullptr, ETeleportType::TeleportPhysics);
	for (int32 I = 0; I < 6; I++)
	{
		if (!(A.PartMask & (1 << I))) continue;
		USceneComponent* C = I < 5 ? static_cast<USceneComponent*>(PartMeshes[I].Get()) : RiderPivot.Get();
		C->SetRelativeTransform(MXAIR::Blend(A.Parts[I], (B.PartMask & (1 << I)) ? B.Parts[I] : A.Parts[I], Alpha));
	}
	if (bPoseRider) PoseRider(A, B, Alpha);
}

void AMXAIRider::PoseRider(const FMXGhostFrame& A, const FMXGhostFrame& B, float Alpha)
{
	UseRiderMesh(A.RiderMesh == 1 ? 1 : 0);
	USkinnedAsset* Asset = Rider->GetSkinnedAsset();
	if (!Asset) return;
	const int32 Kind = (Asset == GameRiderAsset.Get()) ? 1 : 0;
	if (A.RiderMesh != Kind) { Rider->SetVisibility(false); return; }   // recorded on the other mesh, which this rider does not have
	const FReferenceSkeleton& RS = Asset->GetRefSkeleton();
	const int32 NB = RS.GetNum();
	if (MapRide != Ride.Get() || MapKind != Kind || FileOfBone.Num() != NB)
	{
		MapRide = Ride.Get();
		MapKind = Kind;
		FileOfBone.Init(-1, NB);
		const TArray<FName>& Names = Ride->BoneNames[Kind];
		for (int32 I = 0; I < Names.Num(); I++)
		{
			const int32 Idx = RS.FindBoneIndex(Names[I]);
			if (Idx != INDEX_NONE) FileOfBone[Idx] = I;
		}
	}
	TArray<FTransform>& BS = Rider->BoneSpaceTransforms;
	if (BS.Num() != NB) return;   // not allocated yet (the next frame)
	const TArray<FTransform>& RefLocal = RS.GetRefBonePose();
	const bool bBlend = B.RiderMesh == A.RiderMesh && B.NumBones == A.NumBones && (B.Flags & 16);
	CompSpace.SetNum(NB, EAllowShrinking::No);
	for (int32 I = 0; I < NB; I++)
	{
		const int32 P = RS.GetParentIndex(I);
		const int32 F = FileOfBone[I];
		if (F >= 0 && F < A.NumBones)
		{
			const FMXGhostXf& XA = Ride->Bones[A.Bone0 + F];
			CompSpace[I] = bBlend ? MXAIR::Blend(XA, Ride->Bones[B.Bone0 + F], Alpha) : XA.Get();
		}
		else CompSpace[I] = P >= 0 ? RefLocal[I] * CompSpace[P] : RefLocal[I];
	}
	for (int32 I = 0; I < NB; I++)
	{
		const int32 P = RS.GetParentIndex(I);
		BS[I] = P >= 0 ? CompSpace[I].GetRelativeTransform(CompSpace[P]) : CompSpace[I];
	}
	Rider->MarkRefreshTransformDirty();
	if (!Rider->IsVisible()) Rider->SetVisibility(true);
}

// ---- racer ----------------------------------------------------------------------------------------------------------------------------------
namespace MXAIR
{
FTransform FrameToUE(const mxb::Frame& F)   // UMXBikeV2Component's: FMatrix rows = the basis, sim m -> UE cm, the same axes
{
	const auto Dir = [](const mxb::V3& v) { return FVector(v.x, v.y, v.z).GetSafeNormal(); };
	return FTransform(FMatrix(Dir(F.ax), Dir(F.ay), Dir(F.az), FVector(F.pos.x * 100.0, F.pos.y * 100.0, F.pos.z * 100.0)));
}
bool Fallen(const mxb::BikeSim& B)
{
	return B.crashed || !B.riderOn || FMath::Abs(B.rollAngle()) > FMath::DegreesToRadians(80.0) || B.R.col(2).z < 0.15;
}
}

void AMXAIRider::StartRacer(TSharedPtr<const mxai::Path> InLine, const FString& BikeId, int32 AtIdx, double Lane, double Skill, const mxb::GroundFn& Ground)
{
	Ride.Reset();
	Line = InLine;
	RacerBikeId = BikeId;
	Sim = MakeUnique<mxb::BikeSim>(mxb::MakeParamsByName(TCHAR_TO_ANSI(*BikeId)));
	Drv = mxai::Driver();
	Drv.Line = Line.Get();
	Drv.Prm.Skill = Skill;
	Drv.LaneTarget = Drv.Lane = Lane;
	DownT = -1.0; LastCrashIdx = -1; Repeat = 0; RacerCrashes = 0;
	RacerSpawn(AtIdx, Ground);
}

void AMXAIRider::RacerSpawn(int32 Idx, const mxb::GroundFn& G)
{
	const mxai::Path& L = *Line;
	RacerSpawnAt(L.P[Idx] + L.Right(Idx) * Drv.Lane, mxai::YawAt(L, Idx), Idx, G);
}

void AMXAIRider::RacerSpawnAt(const mxb::V3& P, double Yaw, int32 Idx, const mxb::GroundFn& G)
{
	const mxb::GroundSample GS = G(mxb::V3(P.x, P.y, P.z + 3.0));
	Sim->reset(mxb::V3(P.x, P.y, GS.point.z + 0.12), Yaw);
	mxb::Input S; S.clutch = 1.0; S.autoClutch = false; S.balanceAssist = true; S.frontBrake = S.rearBrake = 1.0;
	for (int32 I = 0; I < 1000; I++) Sim->step(1.0 / 2000.0, S, G);   // 0.5 s on the suspension (UMXBikeV2Component::ResetBike settles too)
	Sim->clearCrash();
	Drv.Reset(Idx);
	In = mxb::Input();
	DownT = -1.0;
	Rider->SetVisibility(true);
	ApplySimTransforms();
}

void AMXAIRider::StageRacer(TSharedPtr<const mxai::Path> InLine, const FVector& SlotCm, double YawDeg, const mxb::GroundFn& G)
{
	if (!Sim || !InLine.IsValid() || InLine->Num() < 2) return;
	Line = InLine;
	Drv.Line = Line.Get();
	const mxai::Path& L = *Line;
	const mxb::V3 P(SlotCm.X / 100.0, SlotCm.Y / 100.0, SlotCm.Z / 100.0);
	const int32 Idx = L.Nearest(P, 0, 0, FMath::Min(L.Num() - 1, 200));   // on the start path (its first 400 m)
	Drv.LaneTarget = L.Lateral(P, Idx);   // Reset() starts the lane here (the slot), then it drifts onto the line
	Drv.Laps = 0; LastCrashIdx = -1; Repeat = 0; RacerCrashes = 0;   // the race's crashes count from the gate
	RacerSpawnAt(P, FMath::DegreesToRadians(YawDeg), Idx, G);
	Drv.LaneTarget = 0.0;
	bHeld = true; ReleaseIn = -1.0;
}

void AMXAIRider::SetRacerLine(TSharedPtr<const mxai::Path> InLine, int32 AtIdx, double Lane)
{
	if (!Sim || !InLine.IsValid()) return;
	Line = InLine;
	Drv.Line = Line.Get();
	Drv.Idx = FMath::Clamp(AtIdx, 0, Line->Num() - 1);
	Drv.LaneTarget = Lane;
	Drv.bLapArmed = false;
	LastCrashIdx = -1; Repeat = 0;
	bHeld = false; ReleaseIn = -1.0;
}

void AMXAIRider::TestPlace(FVector Cm, float YawDeg, float Kmh, bool bHold)
{
	TestCm = Cm; TestYawDeg = YawDeg; TestKph = FMath::Max(Kmh, 0.0f); bTestHold = bHold; bTestPending = true;   // done at the next RacerStep (the ground)
}

void AMXAIRider::RacerStep(double H, const mxb::GroundFn& Ground)
{
	if (bTestPending && Sim)   // 11-12 test profile only
	{
		bTestPending = false; bTest = true; bHeld = false; ReleaseIn = -1.0;
		RacerSpawnAt(mxb::V3(TestCm.X / 100.0, TestCm.Y / 100.0, TestCm.Z / 100.0), FMath::DegreesToRadians(double(TestYawDeg)), FMath::Max(Drv.Idx, 0), Ground);
		mxb::RiderContactTestSpeed(*Sim, double(TestKph) / 3.6);
		RiderPush.clear();
	}
	if (Sim && DownT < 0.0)
	{
		LastStepFrame = GFrameCounter;
		RiderPush.apply(*Sim, H);   // 11-12: the rider-contact push (+ a knock-down); none = nothing
		Sim->step(H, In, Ground);
	}
}

void AMXAIRider::RacerControl(const std::vector<mxai::Other>& Others, double Dt)
{
	if (!Sim || DownT >= 0.0) return;
	if (bTest)   // 11-12 test profile only: straight ahead at TestKph, or held on the brakes
	{
		In = mxb::Input(); In.balanceAssist = true; In.autoClutch = true;
		if (bTestHold) { In.frontBrake = In.rearBrake = 1.0; In.stand = 1.0; return; }
		const double E = double(TestKph) / 3.6 - Sim->forwardSpeed();
		In.throttle = FMath::Clamp(0.25 + 0.3 * E, 0.0, 1.0);
		if (E < -1.0) In.rearBrake = FMath::Clamp(-0.2 * E, 0.0, 1.0);
		Drv.Shift(*Sim, Dt);
		return;
	}
	if (bHeld)
	{
		if (ReleaseIn >= 0.0) { ReleaseIn -= Dt; if (ReleaseIn < 0.0) bHeld = false; }
		if (bHeld)
		{
			In = mxb::Input(); In.frontBrake = In.rearBrake = 1.0; In.balanceAssist = true; In.autoClutch = true; In.stand = 1.0;
			return;
		}
	}
	Drv.Control(*Sim, In, Others);
	Drv.Shift(*Sim, Dt);
}

void AMXAIRider::RacerAfterSteps(double Now, const mxb::GroundFn& G)
{
	if (!Sim) return;
	if (bHeld) Drv.StuckT = 0.0;   // on the gate: not stuck
	if (DownT < 0.0 && (MXAIR::Fallen(*Sim) || Drv.Stuck()))   // stuck: under 1 m/s for 3 s while the plan wants to go
	{
		DownT = Now;
		RacerCrashes++;
		Rider->SetVisibility(false);   // the rider is off (the bike lies where it went down)
	}
	if (DownT >= 0.0 && Now - DownT > 2.5)
	{
		const mxai::Path& L = *Line;
		const int32 D = FMath::Abs(Drv.Idx - LastCrashIdx);
		Repeat = (LastCrashIdx >= 0 && FMath::Min(D, L.Num() - D) < 8) ? Repeat + 1 : 0;
		LastCrashIdx = Drv.Idx;
		RacerSpawn(mxai::RespawnIndex(L, FMath::Max(Drv.Idx, 0), &G, Repeat), G);
		return;
	}
	ApplySimTransforms();
	SpeedKph = float(Sim->forwardSpeed() * 3.6);
}

void AMXAIRider::ApplySimTransforms()
{
	const mxb::Transforms T = Sim->transforms();
	SetActorTransform(MXAIR::FrameToUE(T.chassis), false, nullptr, ETeleportType::TeleportPhysics);
	const mxb::Frame* F[5] = { &T.steer, &T.fork, &T.wheelF, &T.swing, &T.wheelR };   // the PartNames order
	for (int32 I = 0; I < 5; I++) PartMeshes[I]->SetWorldTransform(MXAIR::FrameToUE(*F[I]), false, nullptr, ETeleportType::TeleportPhysics);
	RiderPivot->SetWorldTransform(MXAIR::FrameToUE(T.rider), false, nullptr, ETeleportType::TeleportPhysics);
}

mxai::Other AMXAIRider::RacerOther() const
{
	mxai::Other O;
	if (Sim) { O.Pos = Sim->chassisOrigin(); O.Vel = Sim->vcm; }
	return O;
}

void AMXAIRider::SetStaticRiderPose(USkinnedAsset* Asset, const TArray<UMaterialInterface*>& Mats, const TArray<FTransform>& BoneSpace, const FTransform& Rel)
{
	if (!Asset) { Rider->SetVisibility(false); return; }
	if (Rider->GetSkinnedAsset() != Asset) Rider->SetSkinnedAssetAndUpdate(Asset);
	for (int32 I = 0; I < Mats.Num(); I++) if (Mats[I]) Rider->SetMaterial(I, Mats[I]);
	RiderKind = Asset == GameRiderAsset.Get() ? 1 : 0;
	MapRide = nullptr;
	Rider->SetRelativeTransform(Rel);
	StaticPose = BoneSpace;
	if (Rider->BoneSpaceTransforms.Num() == StaticPose.Num()) { Rider->BoneSpaceTransforms = StaticPose; Rider->MarkRefreshTransformDirty(); }
	Rider->SetVisibility(true);
}

FString AMXAIRider::Describe() const
{
	const FMXVehicleDef D = UMXVehicleComponent::GetVehicleDef(VehicleIndex);
	if (Sim && Line.IsValid())
		return FString::Printf(TEXT("%s racer (%s) line %.0f/%.0f m lap %d %.0f km/h (plan %.0f) lane %+.1f crashes %d%s"), *D.Id, *RacerBikeId,
		                       Drv.Idx * Line->Step, Line->Length, Drv.Laps, SpeedKph, Drv.LastTarget * 3.6, Drv.Lane, RacerCrashes, DownT >= 0.0 ? TEXT(" DOWN") : TEXT(""));
	if (!Ride.IsValid()) return FString::Printf(TEXT("%s: idle"), *D.Id);
	return FString::Printf(TEXT("%s ghost %s #%d %.0f/%.0f s %.0f km/h"), *D.Id, *FPaths::GetBaseFilename(Ride->File), Seg, SegT, Ride->SegmentSeconds(Seg), SpeedKph);
}

// ---- TRACK RACES (MXVenueRiders.h)
void AMXAIRider::PlaceOnLine(TSharedPtr<const mxai::Path> InLine, int32 AtIdx, double Lane, const mxb::GroundFn& G)
{
	if (!Sim || !InLine.IsValid()) return;
	SetRacerLine(InLine, AtIdx, Lane);
	RacerSpawn(Drv.Idx, G);
}

void AMXAIRider::MakePuppet(const FString& BikeId)
{
	static TSharedPtr<mxai::Path> Flat;
	if (!Flat.IsValid())
	{
		Flat = MakeShared<mxai::Path>();
		std::vector<mxb::V3> P;
		for (int32 I = 0; I < 20; I++) P.push_back(mxb::V3(double(I) * 2.0, 0.0, 0.0));
		Flat->Build(P, false);
	}
	const mxb::GroundFn G = [](const mxb::V3& Q) { mxb::GroundSample S; S.point = mxb::V3(Q.x, Q.y, 0.0); return S; };
	StartRacer(Flat, BikeId, 5, 0.0, 1.0, G);
	PuppetLiftCm = float(GetActorLocation().Z);
	Sim.Reset();
	TInlineComponentArray<UPrimitiveComponent*> Ps;
	GetComponents(Ps);
	for (UPrimitiveComponent* C : Ps) { C->SetCastShadow(false); C->SetCollisionEnabled(ECollisionEnabled::NoCollision); }
}
