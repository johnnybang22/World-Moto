// MXDriveSubsystem.cpp - see the header.
#include "MXDriveSubsystem.h"
#include "MXDriveVehicle.h"
#include "MXDriveRadio.h"
#include "Misc/ConfigCacheIni.h"
#include "../v2/MXPhone.h"   // PRODUCTION's phone: while it is open it has the D-pad / A / B / X
#include "../v2/MXOnFootCharacter.h"
#include "../v2/MXBikeV2TestPawn.h"
#include "../v2/MXBikeV2Component.h"
#include "../v2/MXCombatComponent.h"
#include "../v2/MXInteractable.h"   // PRODUCTION: buy points and anything else the button can use on foot
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CsvProfiler.h"

static TAutoConsoleVariable<int32> CVarMXDrive(TEXT("mx.Drive"), 1,
	TEXT("DRIVE: drivable pickup / van parked at the home base and the track paddocks (get in with D-pad Left / E, load the bike with Y / F). 0 = none (the game before 2026-11-08)."));

namespace
{
const uint64 KeyPrompt = 0x4D58445256000001ull, KeyDrive = 0x4D58445256000002ull;
const FName TagDriving(TEXT("MXDriveDriving")), TagLoaded(TEXT("MXDriveLoaded"));
constexpr float RampSlopeTan = 0.36f;   // ~20 deg

FVector JVec(const TSharedPtr<FJsonObject>& O, const TCHAR* K, const FVector& Def)
{
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (!O->TryGetArrayField(K, A) || A->Num() < 3) return Def;
	return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
}
FVector JVecV(const TSharedPtr<FJsonValue>& V)
{
	const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
	return A.Num() >= 3 ? FVector(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber()) : FVector::ZeroVector;
}
FBox JBox(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (!O->TryGetArrayField(K, A) || A->Num() < 2) return FBox(ForceInit);
	return FBox(JVecV((*A)[0]), JVecV((*A)[1]));
}
float JNum(const TSharedPtr<FJsonObject>& O, const TCHAR* K, float Def)
{
	double D = Def;
	O->TryGetNumberField(K, D);
	return float(D);
}
FString JStr(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	FString S;
	O->TryGetStringField(K, S);
	return S;
}
float Smooth(float A) { A = FMath::Clamp(A, 0.0f, 1.0f); return A * A * (3.0f - 2.0f * A); }
}

bool UMXDriveSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) return false;
	const UWorld* W = Cast<UWorld>(Outer);
	return W && (W->WorldType == EWorldType::Game || W->WorldType == EWorldType::PIE);
}

void UMXDriveSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void UMXDriveSubsystem::Deinitialize()
{
	Vehicles.Reset();
	Driving = Carrier = nullptr;
	Super::Deinitialize();
}

TStatId UMXDriveSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMXDriveSubsystem, STATGROUP_Tickables);
}

// ---- specs + spawning ----------------------------------------------------------------------------------------------------------------------
bool UMXDriveSubsystem::LoadSpecs()
{
	bTriedSpecs = true;
	Specs.Reset();
	// raw data lives in Data/Drive (the editor auto-imports .json dropped under Content); the old Content/Drive copy is a fallback
	FString Fn = FPaths::ProjectDir() / TEXT("Data/Drive/drive.json");
	if (!FPaths::FileExists(Fn)) Fn = FPaths::ProjectContentDir() / TEXT("Drive/drive.json");
	if (!FFileHelper::LoadFileToString(JsonText, *Fn)) { UE_LOG(LogTemp, Warning, TEXT("MXDrive: no %s"), *Fn); return false; }
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonText), Root) || !Root.IsValid()) { UE_LOG(LogTemp, Warning, TEXT("MXDrive: bad json")); return false; }
	const TArray<TSharedPtr<FJsonValue>>* Vs = nullptr;
	if (!Root->TryGetArrayField(TEXT("vehicles"), Vs)) return false;
	for (const TSharedPtr<FJsonValue>& VV : *Vs)
	{
		const TSharedPtr<FJsonObject> O = VV->AsObject();
		FMXDriveSpec S;
		S.Name = JStr(O, TEXT("name")); S.Label = JStr(O, TEXT("label"));
		S.Body = JStr(O, TEXT("body")); S.Wheel = JStr(O, TEXT("wheel")); S.WheelRear = JStr(O, TEXT("wheel_rear"));
		S.WheelRadius = JNum(O, TEXT("wheel_radius"), 36.0f);
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (O->TryGetArrayField(TEXT("wheels"), A)) for (const auto& X : *A) S.Wheels.Add(JVecV(X));
		if (O->TryGetArrayField(TEXT("paint_slots"), A)) for (const auto& X : *A) S.PaintSlots.Add(int32(X->AsNumber()));
		S.PaintParam = JStr(O, TEXT("paint_param"));
		S.PlainPaintSlot = int32(JNum(O, TEXT("plain_paint_slot"), -1.0f));
		if (O->TryGetArrayField(TEXT("colors"), A)) for (const auto& X : *A) { const FVector C = JVecV(X); S.Colors.Add(FLinearColor(C.X, C.Y, C.Z)); }
		if (O->TryGetArrayField(TEXT("hinged"), A))
			for (const auto& X : *A)
			{
				const TSharedPtr<FJsonObject> H = X->AsObject();
				FMXDriveHinge Hg;
				Hg.Mesh = JStr(H, TEXT("mesh")); Hg.Hinge = JVec(H, TEXT("hinge"), FVector::ZeroVector); Hg.Axis = JVec(H, TEXT("axis"), FVector(0, 0, 1));
				Hg.OpenDeg = JNum(H, TEXT("open"), 90.0f);
				S.Hinged.Add(Hg);
			}
		S.Coll = JBox(O, TEXT("coll")); S.Cab = JBox(O, TEXT("cab"));
		S.MassKg = JNum(O, TEXT("mass_kg"), 1800.0f); S.Com = JVec(O, TEXT("com"), S.Com);
		S.TorqueNm = JNum(O, TEXT("torque_nm"), 330.0f); S.PeakRpm = JNum(O, TEXT("peak_rpm"), 3000.0f); S.IdleRpm = JNum(O, TEXT("idle_rpm"), 750.0f);
		S.RedlineRpm = JNum(O, TEXT("redline_rpm"), 5200.0f); S.ReverseRatio = JNum(O, TEXT("reverse"), 3.0f); S.FinalDrive = JNum(O, TEXT("final"), 3.73f);
		S.Cylinders = JNum(O, TEXT("cylinders"), 6.0f);
		S.CargoSlots = int32(JNum(O, TEXT("cargo"), S.Name == TEXT("van") ? 24.0f : S.Name == TEXT("pickup") ? 10.0f : 6.0f));
		if (O->TryGetArrayField(TEXT("gears"), A)) for (const auto& X : *A) S.Gears.Add(float(X->AsNumber()));
		bool bAwd = false; O->TryGetBoolField(TEXT("awd"), bAwd); S.bAwd = bAwd;
		S.SuspUpCm = JNum(O, TEXT("susp_up"), 9.0f); S.SuspDownCm = JNum(O, TEXT("susp_down"), 12.0f); S.SuspHz = JNum(O, TEXT("susp_hz"), 1.45f);
		S.SuspDamp = JNum(O, TEXT("susp_damp"), 0.4f); S.AntiRoll = JNum(O, TEXT("anti_roll"), 0.5f);
		S.Grip = JNum(O, TEXT("grip"), 1.0f); S.MaxSteerDeg = JNum(O, TEXT("max_steer"), 36.0f); S.BrakeG = JNum(O, TEXT("brake_g"), 0.85f); S.CdA = JNum(O, TEXT("cda"), 1.0f);
		S.Eye = JVec(O, TEXT("eye"), S.Eye); S.Seat = JVec(O, TEXT("seat"), S.Seat); S.Door = JVec(O, TEXT("door"), S.Door);
		S.Rear = JVec(O, TEXT("rear"), S.Rear); S.Floor = JVec(O, TEXT("floor"), S.Floor); S.BedRearX = JNum(O, TEXT("bed_rear_x"), S.BedRearX);
		const FVector Ch = JVec(O, TEXT("chase"), FVector(S.ChaseDist, S.ChaseHeight, 0.0f));
		if (O->TryGetArrayField(TEXT("chase"), A) && A->Num() >= 2) { S.ChaseDist = (*A)[0]->AsNumber(); S.ChaseHeight = (*A)[1]->AsNumber(); }
		(void)Ch;
		if (S.Gears.Num() == 0) S.Gears = { 3.0f, 1.7f, 1.0f, 0.75f };
		Specs.Add(S);
	}
	return Specs.Num() > 0;
}

AMXDriveVehicle* UMXDriveSubsystem::SpawnVehicle(const FString& Kind, const FTransform& At, int32 Color)
{
	const FMXDriveSpec* S = Specs.FindByPredicate([&](const FMXDriveSpec& X) { return X.Name == Kind; });
	if (!S || !GetWorld()) return nullptr;
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AMXDriveVehicle* V = GetWorld()->SpawnActor<AMXDriveVehicle>(AMXDriveVehicle::StaticClass(), At, SP);
	if (!V) return nullptr;
	V->Configure(*S, Color);
	Vehicles.Add(V);
	return V;
}

void UMXDriveSubsystem::SpawnParked()
{
	if (!bTriedSpecs) LoadSpecs();
	if (Specs.Num() == 0) return;
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonText), Root) || !Root.IsValid()) return;
	const TSharedPtr<FJsonObject>* Spots = nullptr;
	if (!Root->TryGetObjectField(TEXT("spots"), Spots)) return;
	const FString MapName = UWorld::RemovePIEPrefix(GetWorld()->GetMapName());
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (!(*Spots)->TryGetArrayField(MapName, List)) { UE_LOG(LogTemp, Log, TEXT("MXDrive: no spots for %s"), *MapName); return; }
	for (const TSharedPtr<FJsonValue>& X : *List)
	{
		const TSharedPtr<FJsonObject> O = X->AsObject();
		const FVector P = JVec(O, TEXT("p"), FVector::ZeroVector);
		const float Yaw = JNum(O, TEXT("yaw"), 0.0f);
		AMXDriveVehicle* Sp = SpawnVehicle(JStr(O, TEXT("vehicle")), FTransform(FRotator(0.0f, Yaw, 0.0f), P + FVector(0, 0, 3.0f)), int32(JNum(O, TEXT("color"), 0.0f)));
		if (Sp)   // cargo identity: "<Map>:<spot index>"; the home-apron ones are the local player's
		{
			Sp->VehicleId = FString::Printf(TEXT("%s:%d"), *MapName, Vehicles.Num() - 1);
			if (JStr(O, TEXT("label")) == TEXT("home")) { Sp->bHomeTruck = true; Sp->OwnerId = LocalPlayerId(); HomePoints.Add(P); }
			ApplyPendingCargo(Sp);
		}
	}
	UE_LOG(LogTemp, Log, TEXT("MXDrive: %d vehicles parked on %s"), Vehicles.Num(), *MapName);
}

AMXDriveVehicle* UMXDriveSubsystem::SpawnNearPlayer(const FString& Kind)
{
	if (!bTriedSpecs) LoadSpecs();
	APlayerController* P = PC();
	APawn* Pn = P ? P->GetPawn() : nullptr;
	if (!Pn) return nullptr;
	const FRotator Yaw(0.0f, Pn->GetActorRotation().Yaw, 0.0f);
	FVector L = Pn->GetActorLocation() + Yaw.RotateVector(FVector(900.0f, 0.0f, 0.0f));
	FHitResult H;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXDriveSpawn), true, Pn);
	if (GetWorld()->LineTraceSingleByChannel(H, L + FVector(0, 0, 500), L - FVector(0, 0, 1500), ECC_Visibility, Q)) L.Z = H.ImpactPoint.Z;
	AMXDriveVehicle* Nv = SpawnVehicle(Kind.IsEmpty() ? TEXT("pickup") : Kind, FTransform(Yaw, L + FVector(0, 0, 3.0f)), Vehicles.Num());
	if (Nv) { Nv->VehicleId = FString::Printf(TEXT("spawn:%d"), Vehicles.Num() - 1); Nv->OwnerId = LocalPlayerId(); }
	return Nv;
}

// ---- who is who ------------------------------------------------------------------------------------------------------------------------
APlayerController* UMXDriveSubsystem::PC() const
{
	return GetWorld() ? UGameplayStatics::GetPlayerController(GetWorld(), 0) : nullptr;
}

AMXOnFootCharacter* UMXDriveSubsystem::Walker() const
{
	const APlayerController* P = PC();
	return P ? Cast<AMXOnFootCharacter>(P->GetPawn()) : nullptr;
}

APawn* UMXDriveSubsystem::BikePawn() const
{
	if (AMXOnFootCharacter* Wk = Walker()) return Wk->GetBikePawn();
	const APlayerController* P = PC();
	if (AMXBikeV2TestPawn* B = P ? Cast<AMXBikeV2TestPawn>(P->GetPawn()) : nullptr) return B;
	for (TActorIterator<AMXBikeV2TestPawn> It(GetWorld()); It; ++It) return *It;
	return nullptr;
}

bool UMXDriveSubsystem::BikeTeleporting() const
{
	const AMXBikeV2TestPawn* B = Cast<AMXBikeV2TestPawn>(BikePawn());
	return B && B->bTeleportPending;
}

AMXDriveVehicle* UMXDriveSubsystem::NearestDoor(const FVector& At, float& OutDist) const
{
	AMXDriveVehicle* Best = nullptr;
	OutDist = 1e9f;
	for (AMXDriveVehicle* V : Vehicles)
	{
		if (!IsValid(V)) continue;
		const FVector D = V->BodyToWorld(V->GetSpec().Door);
		if (FMath::Abs(D.Z - At.Z) > 300.0f) continue;
		const float Dd = FVector::Dist2D(D, At);
		if (Dd < OutDist) { OutDist = Dd; Best = V; }
	}
	return Best;
}

AMXDriveVehicle* UMXDriveSubsystem::NearestBack(const FVector& At, float& OutDist) const
{
	AMXDriveVehicle* Best = nullptr;
	OutDist = 1e9f;
	for (AMXDriveVehicle* V : Vehicles)
	{
		if (!IsValid(V)) continue;
		const FMXDriveSpec& S = V->GetSpec();
		const FVector B = V->BodyToWorld(FVector(S.BedRearX - 120.0f, S.Floor.Y, 0.0f));
		if (FMath::Abs(B.Z - At.Z) > 300.0f) continue;
		const float Dd = FVector::Dist2D(B, At);
		if (Dd < OutDist) { OutDist = Dd; Best = V; }
	}
	return Best;
}

// RIDER RIG's hook: while a door, the truck's back or a load has the interact button, the walker neither mounts nor picks up the bike
// and hides its ride prompt (it clears bInteractTaken after reading it each frame, so this is set every frame it applies)
void UMXDriveSubsystem::ApplyMountBlock(AMXOnFootCharacter* Wk, bool bBlock)
{
	if (bBlock && Wk) Wk->bInteractTaken = true;
}

// ---- get in / out ----------------------------------------------------------------------------------------------------------------------
bool UMXDriveSubsystem::EnterNearest(bool bAnyDistance)
{
	AMXOnFootCharacter* Wk = Walker();
	APlayerController* P = PC();
	if (!Wk || !P || Driving || Seq.bActive) return false;
	float Dd = 0.0f;
	AMXDriveVehicle* V = NearestDoor(Wk->GetActorLocation(), Dd);
	if (!V || (!bAnyDistance && Dd > DoorRadiusCm)) return false;
	const FMXDriveSpec& S = V->GetSpec();
	Wk->GetCharacterMovement()->StopMovementImmediately();
	Wk->GetCharacterMovement()->DisableMovement();
	Wk->SetActorEnableCollision(false);
	Wk->SetActorHiddenInGame(true);
	Wk->SetActorTickEnabled(false);
	if (USkeletalMeshComponent* Mesh = Wk->GetMesh()) Mesh->bPauseAnims = true;
	// every component stops too: RIDER RIG's combat component would read the moving truck he sits in as a car hitting him (ragdoll)
	PausedWalkerComps.Reset();
	for (UActorComponent* C : Wk->GetComponents())
		if (C && C->IsComponentTickEnabled()) { C->SetComponentTickEnabled(false); PausedWalkerComps.Add(C); }
	if (UMXCombatComponent* Cb = Wk->FindComponentByClass<UMXCombatComponent>())
		for (AMXDriveVehicle* Vh : Vehicles) if (IsValid(Vh)) Cb->IgnoreVehicle(Vh);   // standing by a parked one is no hit either
	Wk->AttachToActor(V, FAttachmentTransformRules::KeepWorldTransform);
	Wk->SetActorLocationAndRotation(V->BodyToWorld(S.Seat), FRotator(0.0f, V->GetActorRotation().Yaw, 0.0f));
	Wk->Tags.AddUnique(TagDriving);
	V->IgnoreWhileMoving(Wk, true);
	if (APawn* B = BikePawn()) V->IgnoreWhileMoving(B, true);
	ApplyMountBlock(Wk, true);
	V->StartDriving(P);
	if (V->OwnerId.IsEmpty()) V->OwnerId = LocalPlayerId();   // the first to get in claims a paddock vehicle
	if (Radio && bCarRadio) { Radio->TurnOn(); RadioMsgT = 3.0f; }
	P->SetViewTargetWithBlend(V, 0.45f, VTBlend_Cubic);
	Driving = V;
	bPrevEnter = true;
	UE_LOG(LogTemp, Log, TEXT("MXDrive: in the %s"), *S.Label);
	return true;
}

bool UMXDriveSubsystem::ExitVehicle(bool bForce)
{
	AMXDriveVehicle* V = Driving;
	if (!IsValid(V)) { Driving = nullptr; return false; }
	if (!bForce && FMath::Abs(V->GetSpeedKmh()) > 12.0f)
	{
		UE_LOG(LogTemp, Log, TEXT("MXDrive: not out at %.0f km/h (slow down under 12)"), V->GetSpeedKmh());
		return false;
	}
	AMXOnFootCharacter* Wk = Walker();
	APlayerController* P = PC();
	V->StopDriving();
	Driving = nullptr;
	if (Radio) Radio->TurnOff();
	if (!Wk)
	{
		UE_LOG(LogTemp, Log, TEXT("MXDrive: out of the %s (no walker: the controller is elsewhere)"), *V->GetSpec().Label);
		return true;
	}
	const FMXDriveSpec& S = V->GetSpec();
	const float Hh = Wk->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	const float Rr = Wk->GetCapsuleComponent()->GetScaledCapsuleRadius();
	// the driver's door; the other side, then the back, when something stands there
	const FVector Tries[3] = { S.Door, FVector(S.Door.X, -S.Door.Y, 0.0f), FVector(S.BedRearX - 140.0f, 0.0f, 0.0f) };
	FVector Put = V->BodyToWorld(S.Door);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXDriveExit), true, Wk);
	Q.AddIgnoredActor(V);
	if (APawn* B = BikePawn()) Q.AddIgnoredActor(B);
	for (const FVector& T : Tries)
	{
		FVector L = V->BodyToWorld(T);
		FHitResult H;
		if (GetWorld()->LineTraceSingleByChannel(H, L + FVector(0, 0, 250), L - FVector(0, 0, 600), ECC_Visibility, Q)) L.Z = H.ImpactPoint.Z + Hh + 2.0f;
		else L.Z += Hh + 20.0f;
		const bool bBlocked = GetWorld()->OverlapBlockingTestByChannel(L, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(Rr, Hh - 4.0f), Q);
		Put = L;
		if (!bBlocked) break;
	}
	Wk->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	const float Yaw = V->GetActorRotation().Yaw;
	Wk->SetActorLocationAndRotation(Put, FRotator(0.0f, Yaw, 0.0f), false, nullptr, ETeleportType::TeleportPhysics);
	Wk->SetActorHiddenInGame(false);
	Wk->SetActorEnableCollision(true);
	Wk->SetActorTickEnabled(true);
	if (USkeletalMeshComponent* Mesh = Wk->GetMesh()) Mesh->bPauseAnims = false;
	for (const TWeakObjectPtr<UActorComponent>& C : PausedWalkerComps) if (C.IsValid()) C->SetComponentTickEnabled(true);
	PausedWalkerComps.Reset();
	Wk->GetCharacterMovement()->StopMovementImmediately();
	Wk->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	Wk->Tags.Remove(TagDriving);
	V->IgnoreWhileMoving(Wk, false);
	if (P)
	{
		P->SetViewTargetWithBlend(Wk, 0.4f, VTBlend_Cubic);
		P->SetControlRotation(FRotator(-12.0f, Yaw + 60.0f, 0.0f));
	}
	bPrevEnter = true;
	UE_LOG(LogTemp, Log, TEXT("MXDrive: out of the %s at (%.0f %.0f %.0f)"), *S.Label, Put.X, Put.Y, Put.Z);
	return true;
}

// ---- load / unload ----------------------------------------------------------------------------------------------------------------------
bool UMXDriveSubsystem::LoadNearest(bool bAnyDistance)
{
	AMXOnFootCharacter* Wk = Walker();
	if (!Wk || Driving || Seq.bActive || Carrier) return false;
	float Bd = 0.0f;
	AMXDriveVehicle* V = NearestBack(Wk->GetActorLocation(), Bd);
	if (!V || (!bAnyDistance && Bd > BackRadiusCm)) return false;
	StartSeq(V, false);
	return Seq.bActive;
}

bool UMXDriveSubsystem::UnloadNearest(bool bAnyDistance)
{
	if (Driving || Seq.bActive || !IsValid(Carrier)) return false;
	AMXOnFootCharacter* Wk = Walker();
	if (!Wk) return false;
	if (!bAnyDistance && FVector::Dist2D(Wk->GetActorLocation(), Carrier->BodyToWorld(FVector(Carrier->GetSpec().BedRearX - 120.0f, 0, 0))) > BackRadiusCm) return false;
	StartSeq(Carrier, true);
	return Seq.bActive;
}

float UMXDriveSubsystem::ProfileZ(float X) const
{
	if (X <= Seq.FootX) return Seq.GroundZ;
	const AMXDriveVehicle* V = Carrier;
	const float RearX = V ? V->GetSpec().BedRearX : 0.0f, FloorZ = V ? V->GetSpec().Floor.Z : 60.0f;
	if (X >= RearX) return FloorZ;
	return FMath::Lerp(Seq.GroundZ, FloorZ, (X - Seq.FootX) / FMath::Max(RearX - Seq.FootX, 1.0f));
}

FTransform UMXDriveSubsystem::SlotPose(AMXDriveVehicle* V, float X) const
{
	const float Xf = X + 0.62f * Seq.FrontExt, Xr = X - 0.62f * Seq.RearExt;
	const float Zf = ProfileZ(Xf), Zr = ProfileZ(Xr);
	const float Pitch = FMath::RadiansToDegrees(FMath::Atan2(Zf - Zr, FMath::Max(Xf - Xr, 1.0f)));
	const FTransform Local(FRotator(Pitch, 0.0f, 0.0f), FVector(X, V->GetSpec().Floor.Y, 0.5f * (Zf + Zr) + Seq.Lift));
	return Local * V->BodyTransform();
}

void UMXDriveSubsystem::StartSeq(AMXDriveVehicle* V, bool bUnload)
{
	APawn* Bike = BikePawn();
	if (!V || !Bike) return;
	const FMXDriveSpec& S = V->GetSpec();
	Seq = FSeq();
	Seq.bActive = true;
	Seq.bUnload = bUnload;
	Carrier = V;
	// the bike's length from its front axle (the sim's, in the bike's own frame): the nose a tyre past it, the tail a wheelbase + tyre back
	// (the components' bounds also hold the hidden rider rig and ragdoll, far bigger than the bike)
	float AxleX = 75.0f;
	if (const UMXBikeV2Component* BCm = Bike->FindComponentByClass<UMXBikeV2Component>())
		AxleX = FMath::Clamp(float(Bike->GetActorTransform().InverseTransformPosition(BCm->GetFrontAxleCm()).X), 20.0f, 140.0f);
	Seq.FrontExt = AxleX + 36.0f;
	Seq.RearExt = FMath::Max(150.0f - AxleX + 36.0f, 50.0f);
	if (bUnload && LoadedFront > 0.0f) { Seq.FrontExt = LoadedFront; Seq.RearExt = LoadedRear; }   // the sim's axle is stale while it rides
	else if (!bUnload) { LoadedFront = Seq.FrontExt; LoadedRear = Seq.RearExt; }
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXDriveLoad), true, Bike);
	Q.AddIgnoredActor(V);
	if (AMXOnFootCharacter* Wk = Walker()) Q.AddIgnoredActor(Wk);
	FHitResult H;
	if (!bUnload)
	{
		const FVector BL = Bike->GetActorLocation();
		Seq.Lift = GetWorld()->LineTraceSingleByChannel(H, BL + FVector(0, 0, 50), BL - FVector(0, 0, 400), ECC_Visibility, Q)
			? FMath::Clamp(float(BL.Z - H.ImpactPoint.Z), 10.0f, 150.0f) : 55.0f;
		LoadedLift = Seq.Lift;
	}
	else Seq.Lift = LoadedLift > 0.0f ? LoadedLift : 55.0f;
	// the ramp: from the floor's rear edge down at ~20 deg to the ground behind
	Seq.FootX = S.BedRearX - S.Floor.Z / RampSlopeTan;
	const FVector FootW = V->BodyToWorld(FVector(Seq.FootX, S.Floor.Y, 0.0f));
	Seq.GroundZ = GetWorld()->LineTraceSingleByChannel(H, FootW + FVector(0, 0, 200), FootW - FVector(0, 0, 400), ECC_Visibility, Q)
		? float(V->BodyTransform().InverseTransformPosition(H.ImpactPoint).Z) : 0.0f;
	Seq.X1 = S.Floor.X - Seq.FrontExt;
	Seq.X0 = Seq.FootX - Seq.FrontExt - 40.0f;
	Seq.Start = Bike->GetActorTransform();
	if (bUnload)
	{
		// it ends behind the vehicle, turned round to ride away; a wall, fence or car there (or on the ramp's foot) = no unload
		FVector E = V->BodyToWorld(FVector(FMath::Min(S.Rear.X, Seq.X0 - 60.0f), S.Rear.Y, 0.0f));
		E.Z = GetWorld()->LineTraceSingleByChannel(H, E + FVector(0, 0, 250), E - FVector(0, 0, 500), ECC_Visibility, Q) ? H.ImpactPoint.Z + Seq.Lift : E.Z + Seq.Lift;
		Seq.End = FTransform(FRotator(0.0f, V->GetActorRotation().Yaw + 180.0f, 0.0f), E);
		const FQuat Yq = FRotator(0.0f, V->GetActorRotation().Yaw, 0.0f).Quaternion();
		const FVector Mid = V->BodyToWorld(FVector(0.5f * (Seq.FootX + Seq.X0), S.Floor.Y, Seq.GroundZ));
		// simple collision by overlap; fences, gates and walls with complex-only collision by traces (complex) from the bed's edge
		const FVector Edge = V->BodyToWorld(FVector(S.BedRearX, S.Floor.Y, S.Floor.Z + 30.0f));
		FCollisionQueryParams QC = Q;
		QC.bTraceComplex = true;
		// by object type (a fence may ignore the Visibility / Pawn channels and still be solid: it stopped the truck's own sweep)
		FCollisionObjectQueryParams Obj;
		Obj.AddObjectTypesToQuery(ECC_WorldStatic);
		Obj.AddObjectTypesToQuery(ECC_WorldDynamic);
		Obj.AddObjectTypesToQuery(ECC_Vehicle);
		bool bBlocked =
			GetWorld()->OverlapAnyTestByObjectType(E + FVector(0, 0, Seq.Lift + 70.0f), Yq, Obj, FCollisionShape::MakeBox(FVector(110, 40, 45)), Q) ||
			GetWorld()->OverlapAnyTestByObjectType(Mid + FVector(0, 0, 80.0f), Yq, Obj, FCollisionShape::MakeBox(FVector(90, 35, 45)), Q);
		const FVector Back = (E - V->BodyToWorld(FVector(S.BedRearX, S.Floor.Y, 0.0f))).GetSafeNormal2D();
		for (const float Up : { 45.0f, 100.0f })
			for (const float Side : { -30.0f, 30.0f })
			{
				const FVector Off = FVector(-Back.Y, Back.X, 0.0f) * Side;
				const FVector To = E + Back * 110.0f + Off + FVector(0, 0, Up);   // past the bike's tail where it ends
				bBlocked |= GetWorld()->LineTraceTestByObjectType(Edge + Off, To, Obj, QC);
			}
		if (bBlocked)
		{
			Seq.bActive = false;
			BlockedMsgT = 3.0f;
			UE_LOG(LogTemp, Log, TEXT("MXDrive: no room behind the %s to unload"), *S.Label);
			return;
		}
		Bike->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	}
	V->Wake();
	V->SetRamp(true, FVector(S.BedRearX, S.Floor.Y, S.Floor.Z), V->BodyToWorld(FVector(Seq.FootX, S.Floor.Y, Seq.GroundZ)));
	V->IgnoreWhileMoving(Bike, true);
	UE_LOG(LogTemp, Log, TEXT("MXDrive: %s the bike (%s): nose %.0f tail %.0f lift %.0f cm, ramp foot x %.0f ground %.0f"),
	       bUnload ? TEXT("unloading") : TEXT("loading"), *S.Label, Seq.FrontExt, Seq.RearExt, Seq.Lift, Seq.FootX, Seq.GroundZ);
}

void UMXDriveSubsystem::TickSeq(float Dt)
{
	AMXDriveVehicle* V = Carrier;
	APawn* Bike = BikePawn();
	if (!IsValid(V) || !Bike) { Seq.bActive = false; return; }
	Seq.T += Dt;
	const float Open = 0.5f, Push = 0.9f, Roll = 1.8f, Close = 0.6f, Turn = 1.1f;
	UMXBikeV2Component* BC = Bike->FindComponentByClass<UMXBikeV2Component>();
	if (BC && BC->IsComponentTickEnabled()) BC->SetComponentTickEnabled(false);   // never runs while it is handled
	if (!Seq.bUnload)
	{
		if (Seq.Phase == 0)   // the doors open while the bike is pushed in line behind the ramp
		{
			V->SetHingesOpen(Seq.T / Open);
			const float A = Smooth(Seq.T / Push);
			const FTransform To = SlotPose(V, Seq.X0);
			Bike->SetActorLocationAndRotation(FMath::Lerp(Seq.Start.GetLocation(), To.GetLocation(), A), FQuat::Slerp(Seq.Start.GetRotation(), To.GetRotation(), A));
			if (Seq.T >= FMath::Max(Open, Push)) { Seq.Phase = 1; Seq.T = 0.0f; }
		}
		else if (Seq.Phase == 1)   // up the ramp to the front of the bed / box
		{
			const FTransform To = SlotPose(V, FMath::Lerp(Seq.X0, Seq.X1, Smooth(Seq.T / Roll)));
			Bike->SetActorTransform(To);
			if (Seq.T >= Roll) { Seq.Phase = 2; Seq.T = 0.0f; V->SetRamp(false, FVector::ZeroVector, FVector::ZeroVector); }
		}
		else   // strapped in, doors shut
		{
			V->SetHingesOpen(1.0f - Seq.T / Close);
			if (Seq.T >= Close)
			{
				Bike->SetActorTransform(SlotPose(V, Seq.X1));
				Bike->AttachToActor(V, FAttachmentTransformRules::KeepWorldTransform);
				Bike->Tags.AddUnique(TagLoaded);
				Seq.bActive = false;
				UE_LOG(LogTemp, Log, TEXT("MXDrive: the bike is loaded in the %s"), *V->GetSpec().Label);
			}
		}
	}
	else
	{
		if (Seq.Phase == 0) { V->SetHingesOpen(Seq.T / Open); if (Seq.T >= Open) { Seq.Phase = 1; Seq.T = 0.0f; } }
		else if (Seq.Phase == 1)   // backed down the ramp
		{
			Bike->SetActorTransform(SlotPose(V, FMath::Lerp(Seq.X1, Seq.X0, Smooth(Seq.T / Roll))));
			if (Seq.T >= Roll) { Seq.Phase = 2; Seq.T = 0.0f; Seq.Start = Bike->GetActorTransform(); V->SetRamp(false, FVector::ZeroVector, FVector::ZeroVector); }
		}
		else   // turned round behind the vehicle; the doors shut
		{
			V->SetHingesOpen(1.0f - Seq.T / Close);
			const float A = Smooth(Seq.T / Turn);
			Bike->SetActorLocationAndRotation(FMath::Lerp(Seq.Start.GetLocation(), Seq.End.GetLocation(), A), FQuat::Slerp(Seq.Start.GetRotation(), Seq.End.GetRotation(), A));
			if (Seq.T >= FMath::Max(Turn, Close))
			{
				V->SetHingesOpen(0.0f);
				Bike->SetActorTransform(Seq.End);
				Bike->Tags.Remove(TagLoaded);
				V->IgnoreWhileMoving(Bike, false);
				if (BC) BC->ResetBike();   // the sim stands here now; it runs again when he gets on (RIDER RIG's Remount)
				Carrier = nullptr;
				Seq.bActive = false;
				UE_LOG(LogTemp, Log, TEXT("MXDrive: the bike is unloaded behind the %s"), *V->GetSpec().Label);
			}
		}
	}
}

// ---- the per-frame part -------------------------------------------------------------------------------------------------------------------
void UMXDriveSubsystem::TickOnFoot(float Dt, AMXOnFootCharacter* Wk)
{
	APlayerController* P = PC();
	const FVector L = Wk->GetActorLocation();
	float Dd = 0.0f, Bd = 0.0f;
	AMXDriveVehicle* DoorV = Seq.bActive ? nullptr : NearestDoor(L, Dd);
	if (Dd > DoorRadiusCm) DoorV = nullptr;
	APawn* Bike = BikePawn();
	const float MountR = Wk->MountRadiusCm;
	const float BikeD = (Bike && !Carrier) ? float(FVector::Dist2D(L, Bike->GetActorLocation())) : 1e9f;
	AMXDriveVehicle* BackV = Seq.bActive ? nullptr : NearestBack(L, Bd);
	if (Bd > BackRadiusCm) BackV = nullptr;
	bool bCanLoad = false, bCanUnload = false;
	if (BackV)
	{
		if (Carrier == BackV) bCanUnload = true;
		else if (!Carrier && Bike && FMath::Abs(BackV->GetSpeedKmh()) < 2.0f
		         && FVector::Dist2D(Bike->GetActorLocation(), BackV->BodyToWorld(FVector(BackV->GetSpec().BedRearX - 120.0f, 0, 0))) < BikeReachCm)
			bCanLoad = true;
	}
	// ONE interact button (PRODUCTION's controls table): D-pad Left / E does whatever is nearest - drive (the door), load / unload (the
	// back), ride (the bike: RIDER RIG's own handler, left alone). Y / F still loads / unloads.
	float Cd = 0.0f;
	AMXDriveVehicle* CargoV = Seq.bActive ? nullptr : NearestCargo(L, LocalPlayerId(), Cd);   // the passenger side by the bed of your own vehicle
	if (Cd > DoorRadiusCm) CargoV = nullptr;
	const float CargoScore = CargoV ? Cd : 1e9f;
	const float DoorScore = DoorV ? Dd : 1e9f;
	const float BackScore = (bCanLoad || bCanUnload) ? Bd : 1e9f;
	const float BikeScore = BikeD <= MountR ? BikeD : 1e9f;
	// PRODUCTION's interactables (a property's buy point): the nearest one that CanInteract within its own radius
	float UseD = 1e9f;
	AActor* UseA = Seq.bActive ? nullptr : MXInteract::Nearest(Wk, UseD);
	IMXInteractable* Use = UseA ? Cast<IMXInteractable>(UseA) : nullptr;
	const float UseScore = Use ? UseD : 1e9f;
	const bool bUseWins = UseScore < 1e9f && UseScore <= DoorScore && UseScore <= BackScore && UseScore <= BikeScore && UseScore <= CargoScore;
	const bool bDoorWins = !bUseWins && DoorScore < 1e9f && DoorScore <= BackScore && DoorScore <= BikeScore && DoorScore <= CargoScore;
	const bool bBackWins = !bUseWins && !bDoorWins && BackScore < 1e9f && BackScore <= BikeScore && BackScore <= CargoScore;
	const bool bCargoWins = !bUseWins && !bDoorWins && !bBackWins && CargoScore < 1e9f && CargoScore <= BikeScore;
	ApplyMountBlock(Wk, bUseWins || bDoorWins || bBackWins || bCargoWins || Carrier != nullptr || Seq.bActive);
	if (!P) return;
	const bool bPhone = MXPhone::IsOpen();
	const bool bEnter = !bPhone && (P->IsInputKeyDown(EKeys::Gamepad_DPad_Left) || P->IsInputKeyDown(EKeys::E));
	const bool bLoad = !bPhone && (P->IsInputKeyDown(EKeys::Gamepad_FaceButton_Top) || P->IsInputKeyDown(EKeys::F));
	const bool bOnGround = !Wk->GetCharacterMovement()->IsFalling();
	if (bEnter && !bPrevEnter && bUseWins && bOnGround) Use->Interact(Wk);
	else if (bEnter && !bPrevEnter && bDoorWins && bOnGround) EnterNearest(false);
	else if (bEnter && !bPrevEnter && bCargoWins && bOnGround) OpenCargo(CargoV);
	else if (((bEnter && !bPrevEnter && bBackWins) || (bLoad && !bPrevLoad)) && (bCanLoad || bCanUnload) && bOnGround) StartSeq(BackV, bCanUnload);
	bPrevEnter = bEnter || bPhone;
	bPrevLoad = bLoad || bPhone;
	if (!GEngine || Driving) return;
	FString Msg;
	BlockedMsgT = FMath::Max(0.0f, BlockedMsgT - Dt);
	if (Seq.bActive) Msg = Seq.bUnload ? TEXT("Unloading the bike...") : TEXT("Loading the bike...");
	else if (BlockedMsgT > 0.0f && Carrier) Msg = FString::Printf(TEXT("No room behind the %s to unload: move it"), *Carrier->GetSpec().Label.ToLower());
	else if (bUseWins) Msg = FString::Printf(TEXT("D-pad Left / E: %s"), *Use->GetInteractPrompt(Wk).ToString());
	else if (bDoorWins) Msg = FString::Printf(TEXT("D-pad Left / E: drive the %s"), *DoorV->GetSpec().Label.ToLower());
	else if (bCargoWins) Msg = FString::Printf(TEXT("D-pad Left / E: cargo (%d / %d)"), CargoUsed(CargoV->VehicleId), CargoV->GetSpec().CargoSlots);
	else if (bBackWins && bCanLoad) Msg = FString::Printf(TEXT("D-pad Left / E: load the bike into the %s"), *BackV->GetSpec().Label.ToLower());
	else if (bBackWins && bCanUnload) Msg = TEXT("D-pad Left / E: unload the bike");
	else if (BackV && !Carrier && Bike) Msg = TEXT("Bring the bike to the back to load it");
	if (!Msg.IsEmpty()) GEngine->AddOnScreenDebugMessage(KeyPrompt, 0.0f, FColor(120, 220, 255), Msg);
}

void UMXDriveSubsystem::TickDriving(float Dt)
{
	AMXDriveVehicle* V = Driving;
	APlayerController* P = PC();
	if (!IsValid(V)) { Driving = nullptr; return; }
	if (!Walker())   // the controller went elsewhere (a teleport remounted the bike, a replay): the vehicle parks where it is
	{
		if (Radio) Radio->TurnOff();
		V->StopDriving();
		Driving = nullptr;
		return;
	}
	const bool bPhone = MXPhone::IsOpen();
	const bool bEnter = !bPhone && P && (P->IsInputKeyDown(EKeys::Gamepad_DPad_Left) || P->IsInputKeyDown(EKeys::E));
	const bool bSlow = FMath::Abs(V->GetSpeedKmh()) < 12.0f;
	if (bEnter && !bPrevEnter && bSlow) { bPrevEnter = true; ExitVehicle(); return; }
	bPrevEnter = bEnter || bPhone;
	bPrevLoad = true;
	// the radio: D-pad Up / Q next station; on MY MUSIC RB / ] next song, LB / [ previous
	const bool bRadioBtn = !bPhone && P && (P->IsInputKeyDown(EKeys::Gamepad_DPad_Up) || P->IsInputKeyDown(EKeys::Q));
	const bool bTrackN = !bPhone && P && (P->IsInputKeyDown(EKeys::Gamepad_RightShoulder) || P->IsInputKeyDown(EKeys::RightBracket));
	const bool bTrackP = !bPhone && P && (P->IsInputKeyDown(EKeys::Gamepad_LeftShoulder) || P->IsInputKeyDown(EKeys::LeftBracket));
	if (bRadioBtn && !bPrevRadio) RadioNext();
	if (bTrackN && !bPrevTrackN) RadioTrack(+1);
	if (bTrackP && !bPrevTrackP) RadioTrack(-1);
	bPrevRadio = bRadioBtn || bPhone; bPrevTrackN = bTrackN || bPhone; bPrevTrackP = bTrackP || bPhone;
	RadioMsgT = FMath::Max(0.0f, RadioMsgT - Dt);
	V->RadioNow = (Radio && Radio->IsOn()) ? Radio->StationName() : FString(TEXT("off"));
	if (GEngine)
	{
		const FString G = V->Gear < 0 ? TEXT("R") : FString::Printf(TEXT("D%d"), V->Gear);
		if (Radio && bCarRadio)
			GEngine->AddOnScreenDebugMessage(KeyDrive + 1, 0.0f, RadioMsgT > 0.0f ? FColor(255, 255, 255) : FColor(170, 170, 170),
				FString::Printf(TEXT("Radio: %s   |   D-pad Up / Q: station%s"), *Radio->StationName(), Radio->IsMyMusic() ? TEXT("   RB / LB: song") : TEXT("")));
		GEngine->AddOnScreenDebugMessage(KeyDrive, 0.0f, FColor(255, 200, 80),
			FString::Printf(TEXT("%s   %3.0f km/h   %s   %4.0f rpm%s   |   %s   R3 / C: camera"), *V->GetSpec().Label, FMath::Abs(V->GetSpeedKmh()), *G, V->Rpm,
			                Carrier == V ? TEXT("   bike on board") : TEXT(""), bSlow ? TEXT("D-pad Left / E: get out") : TEXT("slow down to get out")));
	}
}

void UMXDriveSubsystem::Tick(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(MXDrive);
	const bool bOn = bDrivable && CVarMXDrive.GetValueOnGameThread() != 0;
	if (!bOn)
	{
		if (bSpawned)   // switched off: out of the vehicle, the bike set down where it is, the vehicles gone
		{
			if (Driving) ExitVehicle(true);
			if (APawn* B = BikePawn()) { B->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform); B->Tags.Remove(TagLoaded); }
			Seq.bActive = false;
			Carrier = nullptr;
			ApplyMountBlock(nullptr, false);
			for (AMXDriveVehicle* V : Vehicles) if (IsValid(V)) V->Destroy();
			Vehicles.Reset();
			bSpawned = false;
		}
		return;
	}
	if (!bSpawned)
	{
		if (!PC() || !PC()->GetPawn()) return;
		bSpawned = true;
		SpawnParked();
	}
	Vehicles.RemoveAll([](AMXDriveVehicle* V) { return !IsValid(V); });
	if (!Radio)
	{
		FString Cfg;
		if (GConfig && GConfig->GetString(TEXT("MXApex.Drive"), TEXT("MusicFolder"), Cfg, GGameUserSettingsIni) && !Cfg.IsEmpty()) MusicFolder = Cfg;
		Radio = NewObject<UMXDriveRadio>(this);
		Radio->Init(MusicFolder);
		MusicFolderInfo = FString::Printf(TEXT("%s (%d songs)"), *MusicFolder, Radio->NumMyTracks());
	}
	if (Radio->IsOn() && (!bCarRadio || !Driving)) Radio->TurnOff();
	else if (!Radio->IsOn() && bCarRadio && Driving) Radio->TurnOn();
	{
		const AMXBikeV2TestPawn* BP = Cast<AMXBikeV2TestPawn>(BikePawn());
		Radio->Tick(DeltaTime, RadioVolume, BP && BP->bFreeCamActive);   // paused while the free camera holds the bike
	}
	// a teleport from the map: out of the vehicle, the bike let go (the teleport places it)
	if (BikeTeleporting())
	{
		if (Driving) ExitVehicle(true);
		if (Carrier)
		{
			if (APawn* B = BikePawn()) { B->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform); B->Tags.Remove(TagLoaded); }
			if (IsValid(Carrier)) { Carrier->SetHingesOpen(0.0f); Carrier->SetRamp(false, FVector::ZeroVector, FVector::ZeroVector); }
			Carrier = nullptr;
			Seq.bActive = false;
		}
	}
	// parked vehicles that found no ground (a venue not streamed in) try again when the camera comes near
	if ((WakeT -= DeltaTime) <= 0.0f)
	{
		WakeT = 0.5f;
		{ const FString Me = LocalPlayerId(); for (AMXDriveVehicle* Hv : Vehicles) if (IsValid(Hv) && Hv->bHomeTruck) Hv->OwnerId = Me; }   // the player id can change once PRODUCTION's profile loads
		const APlayerController* P = PC();
		const FVector Cam = (P && P->PlayerCameraManager) ? P->PlayerCameraManager->GetCameraLocation() : FVector::ZeroVector;
		for (AMXDriveVehicle* V : Vehicles)
			if (V->IsAsleep() && V->bNeedsSettle && FVector::Dist(V->GetActorLocation(), Cam) < 25000.0f) V->Wake();
	}
	// someone else put the rider back on a bike that rides in a truck (a replay, the free camera, RIDER RIG's RemountNow): let it go
	if (Carrier && !Seq.bActive)
		if (APawn* B = BikePawn())
			if (const UMXBikeV2Component* BC = B->FindComponentByClass<UMXBikeV2Component>(); BC && BC->IsComponentTickEnabled())
			{
				B->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
				B->Tags.Remove(TagLoaded);
				if (IsValid(Carrier)) Carrier->IgnoreWhileMoving(B, false);
				Carrier = nullptr;
				UE_LOG(LogTemp, Log, TEXT("MXDrive: the bike was taken back while loaded (its sim runs again): let go"));
			}
	if (Seq.bActive) TickSeq(DeltaTime);
	if (Driving) TickDriving(DeltaTime);
	else if (AMXOnFootCharacter* Wk = Walker()) TickOnFoot(DeltaTime, Wk);
	else { ApplyMountBlock(nullptr, false); bPrevEnter = bPrevLoad = true; }
}

void UMXDriveSubsystem::RadioNext()
{
	if (!Radio) return;
	Radio->Next();
	RadioMsgT = 3.0f;
	UE_LOG(LogTemp, Log, TEXT("MXDrive: radio %s"), *Radio->StationName());
}

void UMXDriveSubsystem::RadioTrack(int32 Dir)
{
	if (!Radio || !Radio->IsMyMusic()) return;
	Radio->NextTrack(Dir);
	RadioMsgT = 3.0f;
}

void UMXDriveSubsystem::SetMusicFolder(const FString& Folder)
{
	MusicFolder = Folder.TrimStartAndEnd().TrimQuotes();
	if (GConfig) { GConfig->SetString(TEXT("MXApex.Drive"), TEXT("MusicFolder"), *MusicFolder, GGameUserSettingsIni); GConfig->Flush(false, GGameUserSettingsIni); }
	if (Radio) Radio->SetMusicFolder(MusicFolder);
	MusicFolderInfo = FString::Printf(TEXT("%s (%d songs)"), *MusicFolder, Radio ? Radio->NumMyTracks() : 0);
}

FString UMXDriveSubsystem::StatusLine() const
{
	FString S = FString::Printf(TEXT("MXDrive: %d vehicles, driving %s, bike in %s, seq %s"), Vehicles.Num(),
	                            Driving ? *Driving->GetSpec().Label : TEXT("-"), Carrier ? *Carrier->GetSpec().Label : TEXT("-"),
	                            Seq.bActive ? (Seq.bUnload ? TEXT("unload") : TEXT("load")) : TEXT("-"));
	for (const AMXDriveVehicle* V : Vehicles)
		if (IsValid(V))
		{
			const FVector L = V->GetActorLocation();
			S += FString::Printf(TEXT(" | %s (%.0f %.0f %.0f) %s%.0f km/h wheels %d %.2f ms"), *V->GetSpec().Name, L.X, L.Y, L.Z,
			                     V->IsAsleep() ? TEXT("asleep ") : TEXT(""), V->GetSpeedKmh(), V->WheelsOnGround, V->LastTickMs);
		}
	return S;
}

// ---- console -------------------------------------------------------------------------------------------------------------------------------
namespace
{
UMXDriveSubsystem* Sub(UWorld* W) { return W ? W->GetSubsystem<UMXDriveSubsystem>() : nullptr; }
FAutoConsoleCommandWithWorldAndArgs CmdSpawn(TEXT("MXDrive.Spawn"), TEXT("MXDrive.Spawn [pickup|van]: a drivable vehicle 9 m ahead of the player"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{ if (UMXDriveSubsystem* S = Sub(W)) { AMXDriveVehicle* V = S->SpawnNearPlayer(A.Num() ? A[0] : FString()); UE_LOG(LogTemp, Log, TEXT("MXDrive: spawned %s"), V ? *V->GetName() : TEXT("nothing")); } }));
FAutoConsoleCommandWithWorldAndArgs CmdEnter(TEXT("MXDrive.Enter"), TEXT("Get into the nearest drivable vehicle (any distance)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) S->EnterNearest(true); }));
FAutoConsoleCommandWithWorldAndArgs CmdExit(TEXT("MXDrive.Exit"), TEXT("Get out of the vehicle"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) S->ExitVehicle(); }));
FAutoConsoleCommandWithWorldAndArgs CmdLoad(TEXT("MXDrive.Load"), TEXT("Load the bike into the nearest vehicle (any distance)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) S->LoadNearest(true); }));
FAutoConsoleCommandWithWorldAndArgs CmdUnload(TEXT("MXDrive.Unload"), TEXT("Unload the bike"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) S->UnloadNearest(true); }));
FAutoConsoleCommandWithWorldAndArgs CmdRadio(TEXT("MXDrive.RadioNext"), TEXT("The car radio's next station"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) S->RadioNext(); }));
FAutoConsoleCommandWithWorldAndArgs CmdSong(TEXT("MXDrive.MusicNext"), TEXT("MY MUSIC: the next song (MXDrive.MusicNext -1 = previous)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) S->RadioTrack(A.Num() && FCString::Atoi(*A[0]) < 0 ? -1 : 1); }));
FAutoConsoleCommandWithWorldAndArgs CmdFolder(TEXT("MXDrive.MusicFolder"), TEXT("MXDrive.MusicFolder <path>: where MY MUSIC reads your songs (kept in GameUserSettings.ini)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) { if (A.Num()) S->SetMusicFolder(FString::Join(A, TEXT(" "))); UE_LOG(LogTemp, Warning, TEXT("MXDrive: music folder %s"), *S->MusicFolderInfo); } }));
FAutoConsoleCommandWithWorldAndArgs CmdStatus(TEXT("MXDrive.Status"), TEXT("Log the drivable vehicles"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDriveSubsystem* S = Sub(W)) UE_LOG(LogTemp, Warning, TEXT("%s"), *S->StatusLine()); }));
}
