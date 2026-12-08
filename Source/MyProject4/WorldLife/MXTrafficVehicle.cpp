// MXTrafficVehicle.cpp - see the header.
#include "MXTrafficVehicle.h"
#include "Components/StaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "MXWorldLifeSubsystem.h"

namespace
{
const TCHAR* const kLightMat = TEXT("/Game/WorldLife/Materials/M_WL_Light.M_WL_Light");
const TCHAR* const kPlane = TEXT("/Engine/BasicShapes/Plane.Plane");   // 100 x 100 cm, facing +Z
const TCHAR* const kOfficerMesh = TEXT("/Game/WorldLife/Officer/SKM_MXOfficer.SKM_MXOfficer");

// turn Bone (component space) so the line Bone -> Child points along Dir; children follow. Idempotent (a second call is a no-op).
void MXAimBone(UPoseableMeshComponent* P, const FName Bone, const FName Child, const FVector& Dir)
{
	if (P->GetBoneIndex(Bone) == INDEX_NONE || P->GetBoneIndex(Child) == INDEX_NONE) return;
	const FVector A = P->GetBoneLocationByName(Bone, EBoneSpaces::ComponentSpace);
	const FVector B = P->GetBoneLocationByName(Child, EBoneSpaces::ComponentSpace);
	const FQuat Delta = FQuat::FindBetweenNormals((B - A).GetSafeNormal(), Dir.GetSafeNormal());
	const FQuat Cur = P->GetBoneRotationByName(Bone, EBoneSpaces::ComponentSpace).Quaternion();
	P->SetBoneRotationByName(Bone, (Delta * Cur).Rotator(), EBoneSpaces::ComponentSpace);
}
constexpr float kTail = 4.0f, kBrakeLight = 30.0f, kHead = 25.0f, kBar = 60.0f;
}

AMXTrafficVehicle::AMXTrafficVehicle()
{
	PrimaryActorTick.bCanEverTick = false;   // the manager moves it
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);
	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(Root);
	// PRODUCTION's budget: visible to 400 m after the presets' view distance scale (High = 0.8): 500 m here, on both the level-design
	// value (what cull distance volumes and the scalability refresh start from) and the cached one
	Body->LDMaxDrawDistance = 50000.0f;
	Body->SetCachedMaxDrawDistance(50000.0f);
	FarBody = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("FarBody"));
	FarBody->SetupAttachment(Root);
	FarBody->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FarBody->SetCanEverAffectNavigation(false);
	FarBody->LDMaxDrawDistance = 50000.0f;
	FarBody->SetCachedMaxDrawDistance(50000.0f);
	FarBody->SetVisibility(false);
	for (int32 I = 0; I < 4; I++)
	{
		UStaticMeshComponent* W = CreateDefaultSubobject<UStaticMeshComponent>(*FString::Printf(TEXT("Wheel%d"), I));
		W->SetupAttachment(Root);
		W->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		W->SetCanEverAffectNavigation(false);
		W->SetCachedMaxDrawDistance(9000.0f);
		WheelMeshes.Add(W);
	}
	// 11-08: the meshes do not collide; two boxes do (the hull, the cabin / cargo box). WorldDynamic, so the traffic's own ground queries
	// (WorldStatic objects only) never stand a car on another; tagged MXDynamicGround, so the PHYSICS trace cache never keeps a roof
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetCanEverAffectNavigation(false);
	Body->SetGenerateOverlapEvents(false);
	for (int32 I = 0; I < 2; I++)
	{
		UBoxComponent* B = CreateDefaultSubobject<UBoxComponent>(*FString::Printf(TEXT("Box%d"), I));
		B->SetupAttachment(Root);
		B->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		B->SetCollisionObjectType(ECC_WorldDynamic);
		B->SetCollisionResponseToAllChannels(ECR_Block);
		B->SetCanEverAffectNavigation(false);
		B->SetGenerateOverlapEvents(false);
		B->CanCharacterStepUpOn = ECB_Yes;
		B->ComponentTags.Add(TEXT("MXDynamicGround"));
		B->SetHiddenInGame(true);
		Boxes.Add(B);
	}
}

void AMXTrafficVehicle::Configure(const FMXVehicleSpec& InSpec, int32 ColorIndex, int32 InSeed)
{
	Spec = InSpec;
	// 11-10 PHYSICS contact handoff: each box carries this vehicle's mass as a component tag "MXMass:<kg>"
	for (UBoxComponent* B : Boxes)
	{
		if (!B) continue;
		B->ComponentTags.RemoveAll([](const FName& T) { return T.ToString().StartsWith(TEXT("MXMass:")); });
		B->ComponentTags.Add(FName(*FString::Printf(TEXT("MXMass:%.0f"), Spec.MassKg)));
	}
	Seed = InSeed;
	FRandomStream R(InSeed);
	SpeedFactor = R.FRandRange(0.9f, 1.12f);
	Patience = R.FRandRange(0.8f, 1.3f);
	if (UStaticMesh* BM = LoadObject<UStaticMesh>(nullptr, *Spec.BodyMesh))
	{
		Body->SetStaticMesh(BM);
		Body->SetRelativeScale3D(Spec.BodyScale);
		Body->SetRelativeLocation(Spec.BodyOffset);
		Body->SetRelativeRotation(Spec.BodyRotation);
	}
	PaintMID = nullptr;
	if (Spec.Colors.Num() > 0 && Body->GetNumMaterials() > 0)
	{
		const FLinearColor C = Spec.Colors[FMath::Abs(ColorIndex) % Spec.Colors.Num()];
		PaintMID = Body->CreateAndSetMaterialInstanceDynamic(FMath::Clamp(Spec.ColorSlot, 0, Body->GetNumMaterials() - 1));
		if (PaintMID)
		{
			if (!Spec.ColorParam.IsEmpty()) PaintMID->SetVectorParameterValue(FName(*Spec.ColorParam), C);
			PaintMID->SetVectorParameterValue(TEXT("Color"), C);
			PaintMID->SetVectorParameterValue(TEXT("BaseColor"), C);
		}
	}
	// the collision boxes: the spec's, or a hull + a cabin from the size
	{
		TArray<FVector> C = Spec.BoxCentres, E = Spec.BoxExtents;
		if (C.Num() == 0)
		{
			C = { FVector(0, 0, Spec.Height * 0.36f), FVector(-Spec.Length * 0.08f, 0, Spec.Height * 0.78f) };
			E = { FVector(Spec.Length * 0.49f, Spec.Width * 0.44f, Spec.Height * 0.2f), FVector(Spec.Length * 0.26f, Spec.Width * 0.38f, Spec.Height * 0.2f) };
		}
		for (int32 I = 0; I < Boxes.Num(); I++)
		{
			const bool bUse = C.IsValidIndex(I) && E.IsValidIndex(I);
			Boxes[I]->SetRelativeLocation(bUse ? C[I] : FVector::ZeroVector);
			Boxes[I]->SetBoxExtent(bUse ? E[I] : FVector(1, 1, 1), false);
			Boxes[I]->SetCollisionEnabled(bUse ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
		}
	}
	bPoseInit = false;
	Skitcher = nullptr; SkitchT = 0.0f;
	// the far car: the same paint on the same slot (the far mesh is the pack's whole vehicle, same material slots)
	FarPaintMID = nullptr;
	UStaticMesh* FM = Spec.FarMesh.IsEmpty() ? nullptr : LoadObject<UStaticMesh>(nullptr, *Spec.FarMesh);
	FarBody->SetStaticMesh(FM);
	if (FM)
	{
		FarBody->bOverrideMinLOD = true;   // its LOD0 is the full 130k-triangle pack mesh: never needed past 60 m
		FarBody->MinLOD = 1;
		if (Spec.Colors.Num() > 0 && FarBody->GetNumMaterials() > 0)
		{
			const FLinearColor C = Spec.Colors[FMath::Abs(ColorIndex) % Spec.Colors.Num()];
			FarPaintMID = FarBody->CreateAndSetMaterialInstanceDynamic(FMath::Clamp(Spec.ColorSlot, 0, FarBody->GetNumMaterials() - 1));
			if (FarPaintMID && !Spec.ColorParam.IsEmpty()) FarPaintMID->SetVectorParameterValue(FName(*Spec.ColorParam), C);
		}
	}
	bFar = true;
	SetFar(false);
	UStaticMesh* WM = Spec.WheelMesh.IsEmpty() ? nullptr : LoadObject<UStaticMesh>(nullptr, *Spec.WheelMesh);
	UStaticMesh* WMR = Spec.WheelMeshRear.IsEmpty() ? WM : LoadObject<UStaticMesh>(nullptr, *Spec.WheelMeshRear);
	for (int32 I = 0; I < WheelMeshes.Num(); I++)
	{
		UStaticMeshComponent* W = WheelMeshes[I];
		UStaticMesh* Mesh = I < 2 ? WM : WMR;
		const bool bUse = Mesh && Spec.Wheels.IsValidIndex(I);
		W->SetStaticMesh(bUse ? Mesh : nullptr);
		W->SetVisibility(bUse);
		if (bUse)
		{
			W->SetRelativeLocation(Spec.Wheels[I]);
			W->SetRelativeScale3D(Spec.WheelScale);
		}
	}
	// light cards: created once per actor (a pooled actor keeps its spec), unlit emissive planes
	for (UStaticMeshComponent* C : LightCards) if (C) C->DestroyComponent();
	LightCards.Reset(); LightMIDs.Reset(); LightLevels.Reset();
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, kPlane);
	UMaterialInterface* LM = LoadObject<UMaterialInterface>(nullptr, kLightMat);
	if (Plane && LM)
		for (const FMXVehicleLightSpec& L : Spec.Lights)
		{
			UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
			C->SetupAttachment(Root);
			C->SetStaticMesh(Plane);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetCastShadow(false);
			C->SetCanEverAffectNavigation(false);
			C->SetCachedMaxDrawDistance(9000.0f);
			C->SetRelativeLocation(L.Pos);
			// the plane faces +Z: pitch it to face -X (tail) or +X (head); the bar faces up (seen from everywhere)
			const bool bBar = L.Kind == TEXT("bar_red") || L.Kind == TEXT("bar_blue");
			// every card stands up (two-sided material: a tail card is seen from behind, a bar card from front and back, its Yaw 90 twin from the sides)
			C->SetRelativeRotation(FRotator(0.0f, L.Yaw, 0.0f).Quaternion() * FRotator(L.bFacesBack ? 90.0f : -90.0f, 0.0f, 0.0f).Quaternion());
			C->SetRelativeScale3D(bBar ? FVector(L.Size.Y / 100.0f, L.Size.X / 100.0f, 1.0f) : FVector(L.Size.Y / 100.0f, L.Size.X / 100.0f, 1.0f));
			C->RegisterComponent();
			UMaterialInstanceDynamic* MID = C->CreateAndSetMaterialInstanceDynamicFromMaterial(0, LM);
			FLinearColor Col(1.0f, 0.02f, 0.01f);
			if (L.Kind == TEXT("head")) Col = FLinearColor(1.0f, 0.95f, 0.8f);
			else if (L.Kind == TEXT("bar_blue")) Col = FLinearColor(0.02f, 0.1f, 1.0f);
			if (MID) MID->SetVectorParameterValue(TEXT("Color"), Col);
			LightCards.Add(C);
			LightMIDs.Add(MID);
		}
	// 11-09: the police driver (Johnny's officer on SK_Mannequin), a poseable mesh posed sitting once (no animation tick), lowest LODs
	const UMXWorldLifeSubsystem* Life = UMXWorldLifeSubsystem::Get(GetWorld());
	USkeletalMesh* DM = (Spec.bDriver && Life && Life->bOfficerModel) ? LoadObject<USkeletalMesh>(nullptr, kOfficerMesh) : nullptr;
	if (DM && !Driver)
	{
		Driver = NewObject<UPoseableMeshComponent>(this, TEXT("Driver"));
		Driver->SetupAttachment(Root);
		Driver->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Driver->SetCastShadow(false);
		Driver->SetCachedMaxDrawDistance(FarCm);
		Driver->RegisterComponent();
	}
	if (Driver)
	{
		if (DM && Driver->GetSkinnedAsset() != DM) Driver->SetSkinnedAssetAndUpdate(DM, true);
		bDriverShown = DM != nullptr;
		if (DM) { Driver->SetForcedLOD(3); PoseDriver(); }   // forced LOD index 3 = the mesh's LOD2 (seen through the glass)
		Driver->SetVisibility(bDriverShown && !bFar);
	}
	bBraking = true; bLights = true; bSiren = true;   // force the first Set* through
	SetBraking(false); SetLights(false); SetSiren(false);
	WheelAngle = 0.0f;
	SteerDeg = 0.0f;
	UpdateWheels(0.0f, 0.0f);
}

void AMXTrafficVehicle::SetPose(const FVector& Location, float YawDeg, float PitchDeg, float RollDeg)
{
	Yaw = YawDeg; Pitch = PitchDeg; Roll = RollDeg;
	SetActorLocationAndRotation(Location, FRotator(PitchDeg, YawDeg, RollDeg), false, nullptr, ETeleportType::TeleportPhysics);
}

void AMXTrafficVehicle::UpdateWheels(float DeltaS, float InSteerDeg)
{
	if (Spec.WheelRadius > 1.0f) WheelAngle = FMath::Fmod(WheelAngle + FMath::RadiansToDegrees(DeltaS / Spec.WheelRadius), 360.0f);
	SteerDeg = InSteerDeg;
	for (int32 I = 0; I < WheelMeshes.Num(); I++)
	{
		UStaticMeshComponent* W = WheelMeshes[I];
		if (!W->GetStaticMesh()) continue;
		// the mesh is a LEFT wheel (outer face -Y): right wheels (1, 3) turn 180 about Z first; then the spin about the axle (Y), then the steer
		const bool bRight = (I % 2) == 1;
		const FQuat Base = FQuat(FRotator(0.0f, bRight ? 180.0f : 0.0f, 0.0f)) * FQuat(Spec.WheelRotation);
		const FQuat Spin(FRotator(-WheelAngle, 0.0f, 0.0f));
		const FQuat Steer(FRotator(0.0f, I < 2 ? SteerDeg : 0.0f, 0.0f));
		W->SetRelativeRotation(Steer * Spin * Base);
	}
}

void AMXTrafficVehicle::SetLightLevel(int32 Index, float Intensity)
{
	if (LightMIDs.IsValidIndex(Index) && LightMIDs[Index]) LightMIDs[Index]->SetScalarParameterValue(TEXT("Intensity"), Intensity);
	if (LightLevels.Num() < LightMIDs.Num()) LightLevels.SetNumZeroed(LightMIDs.Num());
	if (LightLevels.IsValidIndex(Index)) LightLevels[Index] = Intensity;
	if (LightCards.IsValidIndex(Index) && LightCards[Index]) LightCards[Index]->SetVisibility(Intensity > 0.01f && !bFar);
}

void AMXTrafficVehicle::SetFar(bool bInFar)
{
	if (!FarBody->GetStaticMesh()) bInFar = false;   // no far mesh in the spec: always the near set
	if (bInFar == bFar) return;
	bFar = bInFar;
	FarBody->SetVisibility(bFar);
	Body->SetVisibility(!bFar);
	if (Driver) Driver->SetVisibility(!bFar && bDriverShown);
	for (UStaticMeshComponent* W : WheelMeshes) W->SetVisibility(!bFar && W->GetStaticMesh() != nullptr);
	for (int32 I = 0; I < LightCards.Num(); I++)
		if (LightCards[I]) LightCards[I]->SetVisibility(!bFar && LightLevels.IsValidIndex(I) && LightLevels[I] > 0.01f);
}

void AMXTrafficVehicle::SetBraking(bool bOn)
{
	if (bOn == bBraking) return;
	bBraking = bOn;
	for (int32 I = 0; I < Spec.Lights.Num(); I++)
		if (Spec.Lights[I].Kind == TEXT("tail")) SetLightLevel(I, bOn ? kBrakeLight : kTail);
}

void AMXTrafficVehicle::SetLights(bool bOn)
{
	if (bOn == bLights) return;
	bLights = bOn;
	for (int32 I = 0; I < Spec.Lights.Num(); I++)
		if (Spec.Lights[I].Kind == TEXT("head")) SetLightLevel(I, bOn ? kHead : 0.0f);
}

void AMXTrafficVehicle::SetSiren(bool bOn)
{
	if (bOn == bSiren) return;
	bSiren = bOn;
	for (int32 I = 0; I < Spec.Lights.Num(); I++)
		if (Spec.Lights[I].Kind == TEXT("bar_red") || Spec.Lights[I].Kind == TEXT("bar_blue")) SetLightLevel(I, bOn ? kBar : 0.6f);
}

void AMXTrafficVehicle::TickSiren(float TimeS)
{
	if (!bSiren) return;
	const int32 Phase = FMath::FloorToInt(TimeS * 6.0f) % 4;   // red, blue, red, blue at 6 Hz with a double flash
	for (int32 I = 0; I < Spec.Lights.Num(); I++)
	{
		const FName K = Spec.Lights[I].Kind;
		if (K == TEXT("bar_red")) SetLightLevel(I, (Phase == 0 || Phase == 1) ? kBar : 0.3f);
		else if (K == TEXT("bar_blue")) SetLightLevel(I, (Phase == 2 || Phase == 3) ? kBar : 0.3f);
	}
}

void AMXTrafficVehicle::SetSolid(bool bBikeGround)
{
	for (UBoxComponent* B : Boxes) if (B) B->SetCollisionResponseToChannel(ECC_WorldStatic, bBikeGround ? ECR_Block : ECR_Ignore);
}

void AMXTrafficVehicle::SetMoveVelocity(const FVector& VelCmS)
{
	MoveVelocity = VelCmS;
	for (UBoxComponent* B : Boxes) if (B) B->ComponentVelocity = VelCmS;
}

float AMXTrafficVehicle::GetRoofZ() const
{
	float Z = GetActorLocation().Z;
	for (const UBoxComponent* B : Boxes)
		if (B && B->GetCollisionEnabled() != ECollisionEnabled::NoCollision) Z = FMath::Max(Z, (float)B->Bounds.GetBox().Max.Z);
	return Z;
}

bool AMXTrafficVehicle::CanBeSkitched() const
{
	if (IsHidden() || Seg == INDEX_NONE) return false;
	if (State != EMXTrafficState::Driving) return false;   // not parked, not a police car chasing
	if (Spec.Kind == TEXT("police") || Spec.Kind == TEXT("policebike")) return false;
	return !Skitcher.IsValid();
}

bool AMXTrafficVehicle::GetSkitchPoint(const FVector& NearWorldCm, FTransform& OutGrab) const
{
	// the rear bumper, a third of the width either side of the centre, at bumper height; the grab faces the car's forward
	const FTransform X = GetActorTransform();
	const float Back = -Spec.Length * 0.5f - 15.0f, Side = Spec.Width * 0.3f, Up = FMath::Clamp(Spec.Height * 0.35f, 45.0f, 75.0f);
	const FVector L = X.TransformPosition(FVector(Back, -Side, Up)), R = X.TransformPosition(FVector(Back, Side, Up));
	const FVector P = FVector::DistSquared(L, NearWorldCm) < FVector::DistSquared(R, NearWorldCm) ? L : R;
	OutGrab = FTransform(GetActorRotation(), P);
	return true;
}

void AMXTrafficVehicle::SetSkitcher(AActor* Rider)
{
	Skitcher = Rider;
	SkitchT = 0.0f;
}

void AMXTrafficVehicle::ClearSkitcher()
{
	Skitcher = nullptr;
	SkitchT = 0.0f;
}

void AMXTrafficVehicle::SetDriverShown(bool bOn)
{
	if (!Driver || !Driver->GetSkinnedAsset() || bDriverShown == bOn) return;
	bDriverShown = bOn;
	Driver->SetVisibility(bOn && !bFar);
}

void AMXTrafficVehicle::PoseDriver()
{
	// the mannequin's mesh space: forward +Y, up +Z; each side's lateral sign from its own thigh
	for (const TCHAR* Side : { TEXT("l"), TEXT("r") })
	{
		const auto N = [Side](const TCHAR* B) { return FName(*FString::Printf(TEXT("%s_%s"), B, Side)); };
		const float Lat = FMath::Sign(Driver->GetBoneLocationByName(N(TEXT("thigh")), EBoneSpaces::ComponentSpace).X);
		MXAimBone(Driver, N(TEXT("thigh")), N(TEXT("calf")), FVector(Lat * 0.12f, 1.0f, -0.12f));
		MXAimBone(Driver, N(TEXT("calf")), N(TEXT("foot")), FVector(0.0f, 0.3f, -1.0f));
		MXAimBone(Driver, N(TEXT("foot")), N(TEXT("ball")), FVector(0.0f, 1.0f, -0.25f));
		MXAimBone(Driver, N(TEXT("upperarm")), N(TEXT("lowerarm")), FVector(Lat * 0.15f, 0.55f, -0.8f));
		MXAimBone(Driver, N(TEXT("lowerarm")), N(TEXT("hand")), FVector(-Lat * 0.25f, 1.0f, 0.35f));
	}
	// the pelvis on the seat; the mesh faces +Y, the car +X
	const FRotator R(0.0f, -90.0f, 0.0f);
	const FVector Pelvis = Driver->GetBoneLocationByName(TEXT("pelvis"), EBoneSpaces::ComponentSpace);
	Driver->SetRelativeLocationAndRotation(Spec.DriverSeat - R.RotateVector(Pelvis), R);
}

void AMXTrafficVehicle::SetActiveVisual(bool bOn)
{
	SetActorHiddenInGame(!bOn);
	SetActorEnableCollision(bOn);
}
