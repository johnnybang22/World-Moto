// MXAIRider.h - VEHICLES AI RIDERS (2026-11-11, Johnny: "Can you make AI riders that ride around"; plan: Tools/handoff/BOARD.md).
// One AI rider: a roster bike's six part meshes (named like the player's: Body, SteerPivot, FrontSuspension, FrontWheelPivot, Swingarm,
// RearWheelPivot) + the rider as a poseable mesh. No collision.
// STEP 1, GHOST: it replays a stretch of one of Johnny's own rides, F:/MXApex/Replays/<Map>_*.mxr (AMXBikeV2TestPawn's MXR1 recorder
// format, read here read-only), on the map it was ridden on. UMXAIRidersSubsystem loads the files, cuts the riding stretches, owns the riders.
// STEP 2, RACER: its own mxb::BikeSim (a roster parameter set) on the PLAYER bike's ground function (UMXBikeV2Component::GetGroundFn: no
// second terrain, it reads the player's ruts, digs none), ridden by mxai::Driver (MXAIDriver.h) along a venue layout's line; the parts
// placed from the core's frames as UMXBikeV2Component::ApplyTransforms does; down -> back on the line 2.5 s later (RespawnIndex).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXAIDriver.h"
#include "../v2/MXBRiderContact.h"   // 11-12: mxb::RiderPush (rider-to-rider contact)
#include "MXAIRider.generated.h"

class UStaticMeshComponent;
class UPoseableMeshComponent;
class USkinnedAsset;
class UMaterialInterface;
class UCameraComponent;

// a transform as the file stores it (no scale): 28 bytes, so a long ride's rider bones stay small in memory
struct FMXGhostXf
{
	FQuat4f Q = FQuat4f::Identity;
	FVector3f P = FVector3f::ZeroVector;
	FTransform Get() const { return FTransform(FQuat(Q), FVector(P)); }
};

struct FMXGhostFrame
{
	float T = 0.0f;              // ride seconds
	FMXGhostXf Root;             // the chassis (actor root), world cm
	FMXGhostXf Parts[6];         // SteerPivot, FrontSuspension, FrontWheelPivot, Swingarm, RearWheelPivot, RiderPivot: relative to the root
	uint8 PartMask = 0;
	uint8 RiderMesh = 3;         // 0 the mannequin, 1 MX Bikes' rider mesh, 2 the mannequin ragdoll, 3 none
	uint8 Flags = 0;             // 1 crashed, 2 standing, 4 engine on, 8 chin cam, 16 bones relative to the root
	float SpeedKph = 0.0f;
	int32 Bone0 = 0, NumBones = 0;   // its bones in FMXGhostRide::Bones
};

// one recorded ride, loaded on a worker thread (no UObjects)
struct FMXGhostRide
{
	FString File, Map;
	float RateHz = 30.0f;
	TArray<FName> BoneNames[2];          // [0] the mannequin, [1] MX Bikes' rider mesh
	TArray<FMXGhostFrame> Frames;
	TArray<FMXGhostXf> Bones;
	TArray<FIntPoint> Segments;          // the riding stretches: first / last frame (on the bike, moving, no respawn jump inside)
	float SegmentSeconds(int32 S) const { return Frames[Segments[S].Y].T - Frames[Segments[S].X].T; }
	float RiddenSeconds() const { float Sum = 0.0f; for (int32 S = 0; S < Segments.Num(); S++) Sum += SegmentSeconds(S); return Sum; }
	// reads an MXR1 file and cuts its stretches; null + Error when it is not one (any thread)
	static TSharedPtr<FMXGhostRide> Load(const FString& Path, FString& Error);
};

UCLASS(NotPlaceable, Transient)
class MYPROJECT4_API AMXAIRider : public AActor
{
	GENERATED_BODY()

public:
	AMXAIRider();
	virtual void BeginPlay() override;

	// the look: roster vehicle VehicleIndex's meshes (UMXVehicleComponent::GetVehicleDef), the two rider meshes the player's pawn shows
	// (the mannequin / MX Bikes' rider) with their materials
	void SetupLook(int32 VehicleIndex, USkinnedAsset* Mannequin, const TArray<UMaterialInterface*>& MannequinMats,
	               USkinnedAsset* GameRider, const TArray<UMaterialInterface*>& GameRiderMats);
	// ghost: ride stretch Seg of Ride from OffsetS seconds into it
	void StartGhost(TSharedPtr<const FMXGhostRide> Ride, int32 Seg, float OffsetS);
	// advance the ghost; false = its stretch is over (the subsystem hands it the next). bPoseRider false = the rider's bones keep their pose
	bool TickGhost(float Dt, bool bPoseRider);
	float GetSpeedKph() const { return SpeedKph; }

	// ---- racer ----
	void StartRacer(TSharedPtr<const mxai::Path> InLine, const FString& BikeId, int32 AtIdx, double Lane, double Skill, const mxb::GroundFn& Ground);
	bool IsRacer() const { return Sim.IsValid(); }
	bool IsDown() const { return DownT >= 0.0; }
	void RacerControl(const std::vector<mxai::Other>& Others, double Dt);   // ~100 Hz, before the substeps
	void RacerStep(double H, const mxb::GroundFn& Ground);   // 11-12: + the rider-contact push, a test placement (MXAIRider.cpp)
	// 11-12 PHYSICS RIDER CONTACT (MXBRiderContact.h): the push the solve (UMXAIRidersSubsystem::Tick) hands this racer for its next frame of
	// substeps; the frame it last stepped (only a racer that steps is in the solve)
	mxb::RiderPush RiderPush;
	uint64 LastStepFrame = 0;
	double ContactLastT = -10.0;
	int32 ContactHits = 0;
	mxb::BikeSim* GetSimForContact() const { return Sim.Get(); }
	// 11-12 TEST PROFILE ONLY (Tools/mxharness_v2/rTEL_game_bump.py): stand this racer at Cm facing YawDeg rolling at Kmh, then ridden straight
	// at Kmh by a speed hold (no driver; bHold: on the brakes, upright) until TestEnd
	UFUNCTION(BlueprintCallable, Category="MXv2|AI|Test") void TestPlace(FVector Cm, float YawDeg, float Kmh, bool bHold);
	UFUNCTION(BlueprintCallable, Category="MXv2|AI|Test") void TestEnd() { bTest = false; bTestPending = false; }
	UFUNCTION(BlueprintPure, Category="MXv2|AI|Test") float TestSpeedKph() const { return Sim ? float(Sim->speed() * 3.6) : -1.0f; }
	UFUNCTION(BlueprintPure, Category="MXv2|AI|Test") bool TestIsDown() const { return IsDown(); }
	UFUNCTION(BlueprintPure, Category="MXv2|AI|Test") bool TestIsRacer() const { return IsRacer(); }
	UFUNCTION(BlueprintPure, Category="MXv2|AI|Test") int32 TestContactHits() const { return ContactHits; }
	UFUNCTION(BlueprintPure, Category="MXv2|AI|Test") FVector TestLocationCm() const { return GetActorLocation(); }
	bool bTest = false, bTestPending = false, bTestHold = false;
	FVector TestCm = FVector::ZeroVector;
	float TestYawDeg = 0.0f, TestKph = 0.0f;
	void RacerAfterSteps(double Now, const mxb::GroundFn& Ground);           // down / back on the line, the parts
	mxai::Other RacerOther() const;
	// the rider's pose for a racer: the player's rider mesh as it sits on the bike (bone-space pose, its place on the bike)
	void SetStaticRiderPose(USkinnedAsset* Asset, const TArray<UMaterialInterface*>& Mats, const TArray<FTransform>& BoneSpace, const FTransform& Rel);
	int32 RacerCrashes = 0;
	int32 GetLaps() const { return Drv.Laps; }
	// RACE (the player's Session 2 race, UMXAIRidersSubsystem): staged on a gate slot of the race line, held on the brakes until
	// ReleaseRacer (the drop + a reaction); SetRacerLine = onto another line where it is (no teleport: the race over, back to the lap)
	void StageRacer(TSharedPtr<const mxai::Path> InLine, const FVector& SlotCm, double YawDeg, const mxb::GroundFn& Ground);
	void ReleaseRacer(double DelayS) { ReleaseIn = FMath::Max(DelayS, 0.0); }
	void SetRacerLine(TSharedPtr<const mxai::Path> InLine, int32 AtIdx, double Lane);
	int32 GetLineIdx() const { return Drv.Idx; }
	bool IsHeld() const { return bHeld; }
	// TRACK RACES (MXVenueRiders.h)
	void PlaceOnLine(TSharedPtr<const mxai::Path> InLine, int32 AtIdx, double Lane, const mxb::GroundFn& Ground);   // onto a line at a point, now
	void MakePuppet(const FString& BikeId);   // settled once on flat ground, then no physics (its owner moves it); no shadows, no collision
	float PuppetLiftCm = 0.0f;               // a puppet's chassis above the ground
	FString Describe() const;

	UPROPERTY(VisibleAnywhere, Category="MXv2|AI") TObjectPtr<UStaticMeshComponent> Body;
	UPROPERTY(VisibleAnywhere, Category="MXv2|AI") TArray<TObjectPtr<UStaticMeshComponent>> PartMeshes;   // the GPartNames order, 0..4
	UPROPERTY(VisibleAnywhere, Category="MXv2|AI") TObjectPtr<USceneComponent> RiderPivot;
	UPROPERTY(VisibleAnywhere, Category="MXv2|AI") TObjectPtr<UPoseableMeshComponent> Rider;
	// a chase camera behind the rider: SetViewTargetWithBlend(this rider) watches it (the checks' shots; later a spectate view)
	UPROPERTY(VisibleAnywhere, Category="MXv2|AI") TObjectPtr<UCameraComponent> SpectateCam;

private:
	void ApplyFrame(const FMXGhostFrame& A, const FMXGhostFrame& B, float Alpha, bool bPoseRider);
	void PoseRider(const FMXGhostFrame& A, const FMXGhostFrame& B, float Alpha);
	void UseRiderMesh(int32 Kind);   // 0 the mannequin, 1 MX Bikes' rider

	UPROPERTY() TObjectPtr<USkinnedAsset> MannequinAsset;
	UPROPERTY() TObjectPtr<USkinnedAsset> GameRiderAsset;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> MannequinMats;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> GameRiderMats;
	int32 RiderKind = -1;
	int32 VehicleIndex = 0;

	TSharedPtr<const FMXGhostRide> Ride;
	int32 Seg = 0;
	float SegT = 0.0f;      // seconds into the stretch
	int32 Cursor = 0;       // the last frame found (the search starts there)
	float SpeedKph = 0.0f;

	// the bone map for (Ride, RiderKind): the file's bone index of each mesh bone (-1 = not recorded: its reference pose)
	const FMXGhostRide* MapRide = nullptr;
	int32 MapKind = -1;
	TArray<int32> FileOfBone;
	TArray<FTransform> CompSpace;   // scratch

	// racer
	void RacerSpawn(int32 Idx, const mxb::GroundFn& Ground);
	void RacerSpawnAt(const mxb::V3& P, double Yaw, int32 Idx, const mxb::GroundFn& Ground);
	bool bHeld = false;          // staged at the gate: brakes on, no driver
	double ReleaseIn = -1.0;     // s to the go (< 0 = not dropped yet)
	void ApplySimTransforms();
	TUniquePtr<mxb::BikeSim> Sim;
	mxai::Driver Drv;
	mxb::Input In;
	TSharedPtr<const mxai::Path> Line;
	FString RacerBikeId;
	double DownT = -1.0;
	int32 LastCrashIdx = -1, Repeat = 0;
	TArray<FTransform> StaticPose;
};
