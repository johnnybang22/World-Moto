// MXDriveVehicle.cpp - see the header. Units inside: cm, kg, s (forces kg cm / s^2, torques kg cm^2 / s^2).
#include "MXDriveVehicle.h"
#include "../v2/MXOnFootCharacter.h"
#include "../v2/MXSettingsComponent.h"
#include "../v2/MXGameSettings.h"
#include "../v2/MXBikeV2TestPawn.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/AudioComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/PlayerController.h"
#include "Camera/CameraComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Sound/SoundWaveProcedural.h"
#include "Kismet/GameplayStatics.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "HAL/PlatformTime.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
constexpr float GCm = 981.0f;        // gravity, cm/s^2
constexpr float HStep = 1.0f / 120.0f;
constexpr int32 MaxSteps = 6;
constexpr int32 GRate = 48000;
}

AMXDriveVehicle::AMXDriveVehicle()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	Root = CreateDefaultSubobject<UBoxComponent>(TEXT("Root"));
	RootComponent = Root;
	Root->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Root->SetCollisionObjectType(ECC_Vehicle);
	Root->SetCollisionResponseToAllChannels(ECR_Block);
	Root->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);   // our wheel rays, the bike's ground rays and the walker's look
	Root->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Root->SetCanEverAffectNavigation(false);
	Root->SetHiddenInGame(true);
	CabBox = CreateDefaultSubobject<UBoxComponent>(TEXT("CabBox"));
	CabBox->SetupAttachment(Root);
	CabBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CabBox->SetCollisionObjectType(ECC_Vehicle);
	CabBox->SetCollisionResponseToAllChannels(ECR_Block);
	CabBox->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	CabBox->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	CabBox->SetCanEverAffectNavigation(false);
	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(Root);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetCanEverAffectNavigation(false);
	Body->SetCachedMaxDrawDistance(60000.0f);   // PRODUCTION's parked-car budget: 600 m
	for (int32 I = 0; I < 4; I++)
	{
		UStaticMeshComponent* Wm = CreateDefaultSubobject<UStaticMeshComponent>(*FString::Printf(TEXT("Wheel%d"), I));
		Wm->SetupAttachment(Root);
		Wm->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Wm->SetCanEverAffectNavigation(false);
		Wm->SetCachedMaxDrawDistance(25000.0f);
		WheelMeshes.Add(Wm);
	}
	Ramp = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Ramp"));
	Ramp->SetupAttachment(Root);
	Ramp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Ramp->SetCanEverAffectNavigation(false);
	Ramp->SetVisibility(false);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (Cube.Succeeded()) Ramp->SetStaticMesh(Cube.Object);
	Cargo = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Cargo"));
	Cargo->SetupAttachment(Root);
	Cargo->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Cargo->SetCanEverAffectNavigation(false);
	Cargo->SetVisibility(false);
	if (Cube.Succeeded()) Cargo->SetStaticMesh(Cube.Object);
	Arm = CreateDefaultSubobject<USpringArmComponent>(TEXT("Arm"));
	Arm->SetupAttachment(Root);
	Arm->SetUsingAbsoluteRotation(true);
	Arm->bDoCollisionTest = true;
	Arm->ProbeChannel = ECC_Camera;
	Arm->bEnableCameraLag = true;
	Arm->CameraLagSpeed = 9.0f;
	ChaseCam = CreateDefaultSubobject<UCameraComponent>(TEXT("ChaseCam"));
	ChaseCam->SetupAttachment(Arm, USpringArmComponent::SocketName);
	ChaseCam->SetFieldOfView(80.0f);
	CabCam = CreateDefaultSubobject<UCameraComponent>(TEXT("CabCam"));
	CabCam->SetupAttachment(Root);
	CabCam->SetFieldOfView(85.0f);
	CabCam->SetAutoActivate(false);
	Tags.Add(TEXT("MXDriveVehicle"));   // WORLD LIFE: a player's car (police / traffic rules)
}

void AMXDriveVehicle::Configure(const FMXDriveSpec& InSpec, int32 ColorIndex)
{
	Spec = InSpec;
	VehicleName = Spec.Label;
	Bc = Spec.Coll.GetCenter();
	Root->SetBoxExtent(Spec.Coll.GetExtent());
	if (Spec.Cab.IsValid)
	{
		CabBox->SetRelativeLocation(Spec.Cab.GetCenter() - Bc);
		CabBox->SetBoxExtent(Spec.Cab.GetExtent());
		CabBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	}
	UStaticMesh* BM = LoadObject<UStaticMesh>(nullptr, *Spec.Body);
	Body->SetStaticMesh(BM);
	Body->SetRelativeLocation(-Bc);
	PaintMIDs.Reset();
	if (Spec.Colors.Num() > 0 && BM)
	{
		const FLinearColor C = Spec.Colors[FMath::Abs(ColorIndex) % Spec.Colors.Num()];
		for (int32 S : Spec.PaintSlots)
			if (S >= 0 && S < Body->GetNumMaterials())
				if (UMaterialInstanceDynamic* M = Body->CreateAndSetMaterialInstanceDynamic(S)) { M->SetVectorParameterValue(FName(*Spec.PaintParam), C); PaintMIDs.Add(M); }
		if (Spec.PlainPaintSlot >= 0 && Spec.PlainPaintSlot < Body->GetNumMaterials())
			if (UMaterialInstanceDynamic* M = Body->CreateAndSetMaterialInstanceDynamic(Spec.PlainPaintSlot)) { M->SetVectorParameterValue(TEXT("Color"), C); PaintMIDs.Add(M); }
	}
	UStaticMesh* WF = LoadObject<UStaticMesh>(nullptr, *Spec.Wheel);
	UStaticMesh* WR = Spec.WheelRear.IsEmpty() ? WF : LoadObject<UStaticMesh>(nullptr, *Spec.WheelRear);
	for (int32 I = 0; I < 4; I++) WheelMeshes[I]->SetStaticMesh(Spec.Wheels.IsValidIndex(I) ? (I < 2 ? WF : WR) : nullptr);
	for (UStaticMeshComponent* H : HingeMeshes) if (H) H->DestroyComponent();
	HingeMeshes.Reset();
	for (int32 I = 0; I < Spec.Hinged.Num(); I++)
	{
		UStaticMeshComponent* H = NewObject<UStaticMeshComponent>(this, *FString::Printf(TEXT("Hinge%d"), I));
		H->SetupAttachment(Root);
		H->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		H->SetCanEverAffectNavigation(false);
		H->SetCachedMaxDrawDistance(30000.0f);
		H->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, *Spec.Hinged[I].Mesh));
		H->RegisterComponent();
		// the hinged meshes share the body's paint slots (they were cut out of it)
		if (Spec.Colors.Num() > 0)
			for (int32 S : Spec.PaintSlots)
				if (S >= 0 && S < H->GetNumMaterials())
					if (UMaterialInstanceDynamic* M = H->CreateAndSetMaterialInstanceDynamic(S)) M->SetVectorParameterValue(FName(*Spec.PaintParam), Spec.Colors[FMath::Abs(ColorIndex) % Spec.Colors.Num()]);
		HingeMeshes.Add(H);
	}
	SetHingesOpen(0.0f);
	// the delivery crate: by the tailgate / doors, on the floor (a bike in the bed rides ahead of it)
	Cargo->SetRelativeLocation(FVector(Spec.BedRearX + 45.0f, Spec.Floor.Y + 30.0f, Spec.Floor.Z + 28.0f) - Bc);
	Cargo->SetRelativeScale3D(FVector(0.62f, 0.55f, 0.56f));
	if (UMaterialInterface* Crate = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Drive/Materials/MI_Drive_Liner.MI_Drive_Liner"))) Cargo->SetMaterial(0, Crate);
	if (UMaterialInterface* Alu = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Drive/Materials/MI_Drive_Alu.MI_Drive_Alu"))) Ramp->SetMaterial(0, Alu);
	// rigid body
	const FVector E = Spec.Coll.GetSize() / 100.0f;   // m, for the box inertia
	const float L = FMath::Max(E.X, 3.0f), Wd = FMath::Max(E.Y, 1.5f), Ht = 1.5f;
	Inertia = FVector(Wd * Wd + Ht * Ht, L * L + Ht * Ht, L * L + Wd * Wd) * (Spec.MassKg / 12.0f) * 10000.0f * 0.85f;   // kg cm^2
	const FTransform A = GetActorTransform();   // spawned with the actor at the body origin
	Q = A.GetRotation();
	P = A.GetLocation() + Q.RotateVector(Spec.Com);
	V = W = FVector::ZeroVector;
	MoveBody(0.0f);
	Arm->TargetArmLength = Spec.ChaseDist;
	Arm->SocketOffset = FVector(0, 0, Spec.ChaseHeight);
	Arm->SetRelativeLocation(Spec.Com - Bc);
	CabCam->SetRelativeLocation(Spec.Eye - Bc);
	ChaseYaw = A.Rotator().Yaw;
	UpdateVisuals(0.0f);
	Wake();
}

FTransform AMXDriveVehicle::BodyTransform() const
{
	return FTransform(Q, P - Q.RotateVector(Spec.Com));
}

void AMXDriveVehicle::Wake()
{
	bAsleep = false;
	StillT = 0.0f;
	SetActorTickEnabled(true);
}

void AMXDriveVehicle::IgnoreWhileMoving(AActor* A, bool bIgnore)
{
	if (!A) return;
	Root->IgnoreActorWhenMoving(A, bIgnore);
	Ignored.RemoveAll([A](const TWeakObjectPtr<AActor>& X) { return !X.IsValid() || X.Get() == A; });
	if (bIgnore) Ignored.Add(A);
}

void AMXDriveVehicle::StartDriving(APlayerController* PC)
{
	Driver = PC;
	bDriven = true;
	bReverse = false;
	Gear = 1;
	LookYaw = LookPitch = 0.0f;
	ChaseYaw = GetActorRotation().Yaw;
	bPrevCamBtn = true;
	SetCabView(bCabView);
	Wake();
	if (!EngineAudio)
	{
		EngineWave = NewObject<USoundWaveProcedural>(this);
		EngineWave->SetSampleRate(GRate);
		EngineWave->NumChannels = 1;
		EngineWave->Duration = INDEFINITELY_LOOPING_DURATION;
		EngineWave->SoundGroup = SOUNDGROUP_Default;
		EngineWave->bLooping = false;
		EngineAudio = UGameplayStatics::CreateSound2D(GetWorld(), EngineWave, 1.0f, 1.0f, 0.0f, nullptr, false, false);
		if (EngineAudio) EngineAudio->bAutoDestroy = false;
	}
	EngRpmSm = Spec.IdleRpm;
	if (EngineAudio) EngineAudio->Play();
}

void AMXDriveVehicle::StopDriving()
{
	bDriven = false;
	Driver = nullptr;
	InThrottle = InBrake = InSteer = 0.0f;
	Throttle = 0.0f;
	bHandbrake = true;   // parked: the handbrake on until it is driven again
	if (EngineAudio) EngineAudio->Stop();
	Wake();              // settles, then sleeps
}

void AMXDriveVehicle::EndPlay(const EEndPlayReason::Type Reason)
{
	if (EngineAudio) { EngineAudio->Stop(); EngineAudio->DestroyComponent(); EngineAudio = nullptr; }
	Super::EndPlay(Reason);
}

bool AMXDriveVehicle::MenuOpen() const
{
	const APlayerController* PC = Driver.Get();
	const APawn* Pn = PC ? PC->GetPawn() : nullptr;
	const APawn* BP = Pn ? AMXOnFootCharacter::RidePawnOf(const_cast<APawn*>(Pn)) : nullptr;
	const UMXSettingsComponent* M = BP ? BP->FindComponentByClass<UMXSettingsComponent>() : nullptr;
	return M && M->IsMenuOpen();
}

void AMXDriveVehicle::SetCabView(bool bCab)
{
	bCabView = bCab;
	ChaseCam->SetActive(!bCab);
	CabCam->SetActive(bCab);
	// the hidden walker never shows; in the cab the body's own interior is the view
}

// ---- input ------------------------------------------------------------------------------------------------------------------------------
void AMXDriveVehicle::ReadInput(float Dt)
{
	APlayerController* PC = Driver.Get();
	float Th = 0.0f, Br = 0.0f, St = 0.0f;
	bool bHb = false;
	if (bScriptInput || !PC || MenuOpen())
	{
		if (bScriptInput) { Th = InThrottle; Br = InBrake; St = InSteer; bHb = bInHandbrake; }
		else bHb = !bDriven;
	}
	else
	{
		auto Axis = [PC](const FKey& K) { const float v = PC->GetInputAnalogKeyState(K); return FMath::Abs(v) < 0.12f ? 0.0f : v; };
		auto Down = [PC](const FKey& K) { return PC->IsInputKeyDown(K) ? 1.0f : 0.0f; };
		Th = FMath::Clamp(Axis(EKeys::Gamepad_RightTriggerAxis) + Down(EKeys::W) + Down(EKeys::Up), 0.0f, 1.0f);
		Br = FMath::Clamp(Axis(EKeys::Gamepad_LeftTriggerAxis) + Down(EKeys::S) + Down(EKeys::Down), 0.0f, 1.0f);
		St = FMath::Clamp(Axis(EKeys::Gamepad_LeftX) + Down(EKeys::D) + Down(EKeys::Right) - Down(EKeys::A) - Down(EKeys::Left), -1.0f, 1.0f);
		bHb = PC->IsInputKeyDown(EKeys::Gamepad_FaceButton_Bottom) || PC->IsInputKeyDown(EKeys::SpaceBar);
		const bool bCam = PC->IsInputKeyDown(EKeys::Gamepad_RightThumbstick) || PC->IsInputKeyDown(EKeys::C);
		if (bCam && !bPrevCamBtn) SetCabView(!bCabView);
		bPrevCamBtn = bCam;
		// look around: right stick / mouse; springs back to straight ahead after a moment
		const float Lx = Axis(EKeys::Gamepad_RightX), Ly = Axis(EKeys::Gamepad_RightY);
		const float Mx = PC->GetInputAnalogKeyState(EKeys::MouseX), My = PC->GetInputAnalogKeyState(EKeys::MouseY);
		if (FMath::Abs(Lx) + FMath::Abs(Ly) > 0.0f || FMath::Abs(Mx) + FMath::Abs(My) > 0.01f)
		{
			LookYaw = FMath::Clamp(LookYaw + Lx * 160.0f * Dt + Mx * 1.5f, -170.0f, 170.0f);
			LookPitch = FMath::Clamp(LookPitch + Ly * 90.0f * Dt + My * 1.5f, -35.0f, 30.0f);
			LookIdleT = 0.0f;
		}
		else if ((LookIdleT += Dt) > 1.2f)
		{
			LookYaw = FMath::FInterpTo(LookYaw, 0.0f, Dt, 3.0f);
			LookPitch = FMath::FInterpTo(LookPitch, 0.0f, Dt, 3.0f);
		}
	}
	// GTA-style reverse: the brake held at a stop backs up; the throttle at a stop goes forward again
	const float Fwd = FVector::DotProduct(V, Q.GetForwardVector());
	if (!bReverse && Br > 0.2f && Th < 0.1f && Fwd < 60.0f) bReverse = true;
	else if (bReverse && Th > 0.2f && Fwd > -60.0f) bReverse = false;
	Throttle = bReverse ? Br : Th;
	Brake = bReverse ? Th : Br;
	bHandbrake = bHb;
	// steering: speed-sensitive lock, rate-limited
	const float Lock = Spec.MaxSteerDeg / (1.0f + FMath::Abs(SpeedKmh) / 45.0f);
	SteerDeg = FMath::FInterpConstantTo(SteerDeg, St * Lock, Dt, 140.0f);
}

// ---- the engine -------------------------------------------------------------------------------------------------------------------------
float AMXDriveVehicle::EngineTorque(float R) const
{
	if (R > Spec.RedlineRpm) return 0.0f;
	const float X = (R - Spec.PeakRpm) / Spec.PeakRpm;
	return Spec.TorqueNm * FMath::Clamp(1.0f - 0.55f * X * X, 0.45f, 1.0f);
}

void AMXDriveVehicle::UpdateEngine(float Dt)
{
	// the driven wheels' road speed -> the engine through the gear; a torque converter holds it up off idle at a crawl
	const float Fwd = FVector::DotProduct(V, Q.GetForwardVector());
	const float WheelRadS = FMath::Abs(Fwd) / FMath::Max(Spec.WheelRadius, 10.0f);
	const float Ratio = (bReverse ? Spec.ReverseRatio : (Spec.Gears.IsValidIndex(Gear - 1) ? Spec.Gears[Gear - 1] : 1.0f)) * Spec.FinalDrive;
	const float FromWheels = WheelRadS * Ratio * 60.0f / (2.0f * UE_PI);
	const float Stall = Spec.IdleRpm + Throttle * (Spec.PeakRpm * 0.75f - Spec.IdleRpm);
	Rpm = FMath::Clamp(FMath::Max(FromWheels, Stall), Spec.IdleRpm, Spec.RedlineRpm + 150.0f);
	// the automatic box
	ShiftT = FMath::Max(0.0f, ShiftT - Dt);
	if (bReverse) Gear = -1;
	else
	{
		if (Gear < 1) Gear = 1;
		if (ShiftT <= 0.0f)
		{
			if (FromWheels > Spec.RedlineRpm * 0.88f && Gear < Spec.Gears.Num()) { Gear++; ShiftT = 0.35f; }
			else if (Gear > 1 && FromWheels < Spec.RedlineRpm * (Throttle > 0.6f ? 0.5f : 0.36f)) { Gear--; ShiftT = 0.3f; }
		}
	}
}

// ---- the physics step ---------------------------------------------------------------------------------------------------------------------
void AMXDriveVehicle::Step(float H)
{
	UWorld* World = GetWorld();
	const FVector Up = Q.GetUpVector(), Fw = Q.GetForwardVector(), Rt = Q.GetRightVector();
	const float M = Spec.MassKg;
	FVector F(0.0f, 0.0f, -GCm * M), Tau(0.0f);
	const float SuspSpan = Spec.SuspUpCm + Spec.SuspDownCm;
	const float Wn = 2.0f * UE_PI * Spec.SuspHz;
	const float Kw = (M / 4.0f) * Wn * Wn;                                    // the frequency sets the stiffness; preload fills the rest
	const float Preload = M * GCm / 4.0f - Kw * Spec.SuspDownCm;
	const float C = 2.0f * Spec.SuspDamp * FMath::Sqrt(Kw * M / 4.0f);
	FCollisionQueryParams QP(SCENE_QUERY_STAT(MXDriveWheel), true, this);
	for (const TWeakObjectPtr<AActor>& A : Ignored) if (A.IsValid()) QP.AddIgnoredActor(A.Get());
	float Comp[4] = { 0, 0, 0, 0 };
	FHitResult Hits[4];
	const float R = Spec.WheelRadius;
	WheelsOnGround = 0;
	for (int32 I = 0; I < 4 && I < Spec.Wheels.Num(); I++)
	{
		const FVector Hard = BodyTransform().TransformPosition(FVector(Spec.Wheels[I].X, Spec.Wheels[I].Y, Spec.Wheels[I].Z + Spec.SuspUpCm));
		const float Len = SuspSpan + R;
		FHitResult& Hit = Hits[I];
		Wh[I].bHit = World->LineTraceSingleByChannel(Hit, Hard, Hard - Up * Len, ECC_Visibility, QP) && Hit.bBlockingHit && !Hit.bStartPenetrating;
		Wh[I].S = Wh[I].bHit ? FMath::Clamp(Hit.Distance - R, -6.0f, SuspSpan) : SuspSpan;
		Comp[I] = Wh[I].bHit ? SuspSpan - Wh[I].S : 0.0f;
		WheelsOnGround += Wh[I].bHit ? 1 : 0;
	}
	bWaitGround = WheelsOnGround == 0 && !World->LineTraceTestByChannel(P, P - FVector(0, 0, 800.0f), ECC_Visibility, QP);
	if (bWaitGround && !bDriven) return;   // nothing under it yet (a venue not streamed in): hold still
	const float Fd = FVector::DotProduct(V, Fw);
	const float Ratio = (bReverse ? Spec.ReverseRatio : (Spec.Gears.IsValidIndex(Gear - 1) ? Spec.Gears[Gear - 1] : 1.0f)) * Spec.FinalDrive;
	const float Conv = FMath::Abs(Fd) < 280.0f ? 1.15f : 1.0f;   // torque converter at a crawl
	const float Rot = 1.0f + 0.004f * Ratio * Ratio;               // the engine and drivetrain's spinning mass (the low gears pull less)
	float DriveN = (ShiftT > 0.15f || !bDriven) ? 0.0f : Throttle * EngineTorque(Rpm) * Ratio * Conv * 0.85f / (R / 100.0f) / Rot;   // N at the road
	if (bReverse) DriveN = (Fd < -800.0f) ? 0.0f : -DriveN;       // reverse tops out near 29 km/h
	const float DriveF = DriveN * 100.0f;   // kg cm / s^2
	const int32 NDriven = Spec.bAwd ? 4 : 2;
	for (int32 I = 0; I < 4 && I < Spec.Wheels.Num(); I++)
	{
		if (!Wh[I].bHit) { Wh[I].Fz = 0.0f; continue; }
		const FHitResult& Hit = Hits[I];
		const FVector Hard = BodyTransform().TransformPosition(FVector(Spec.Wheels[I].X, Spec.Wheels[I].Y, Spec.Wheels[I].Z + Spec.SuspUpCm));
		const FVector Vp = V + FVector::CrossProduct(W, Hard - P);
		const float VUp = FVector::DotProduct(Vp, Up);
		const int32 Other = I ^ 1;   // the same axle's other wheel
		const float Roll = Spec.AntiRoll * Kw * (Comp[I] - Comp[Other]);
		float Fz = Preload + Kw * Comp[I] + Roll - C * (VUp < 0.0f ? 0.8f : 1.25f) * VUp;
		if (Wh[I].S < 1.5f) Fz += Kw * 12.0f * (1.5f - Wh[I].S) - C * 2.0f * FMath::Min(VUp, 0.0f);   // the bump stop
		Fz = FMath::Max(Fz, 0.0f);
		Wh[I].Fz = Fz;
		// the tyre: forward / side in the contact plane
		const FVector N = Hit.ImpactNormal;
		const float Sd = (I < 2) ? FMath::DegreesToRadians(SteerDeg) : 0.0f;
		const FVector Wf = Fw * FMath::Cos(Sd) + Rt * FMath::Sin(Sd);
		const FVector Fdir = (Wf - N * FVector::DotProduct(Wf, N)).GetSafeNormal();
		const FVector Sdir = FVector::CrossProduct(N, Fdir).GetSafeNormal();
		const FVector Pc = Hit.ImpactPoint;
		const FVector Vc = V + FVector::CrossProduct(W, Pc - P);
		const float Vx = FVector::DotProduct(Vc, Fdir), Vy = FVector::DotProduct(Vc, Sdir);
		const bool bRear = I >= 2;
		const float Mu = Spec.Grip * (bHandbrake && bRear ? 0.55f : 1.0f);
		const float Mw = M * Fz / FMath::Max(M * GCm, 1.0f);   // the mass this wheel carries (its share of the load)
		// lateral: a slip-angle curve, never more than what stops the side slip this step
		const float Alpha = FMath::Atan2(Vy, FMath::Max(FMath::Abs(Vx), 150.0f));
		const float Ax = Alpha / 0.11f;
		float Fy = -Mu * Fz * Ax / FMath::Sqrt(1.0f + Ax * Ax);   // a soft saturation, peak near 10 deg of slip
		const float FyStop = -Vy * Mw / H;
		if (FMath::Abs(Fy) > FMath::Abs(FyStop)) Fy = FyStop;
		// longitudinal: drive + brakes + rolling
		float Fx = 0.0f;
		if (Spec.bAwd || bRear) Fx += DriveF / NDriven;
		float BrakeF = Brake * Spec.BrakeG * M * GCm * (bRear ? 0.4f : 0.6f) * 0.5f;
		if (bHandbrake && bRear) BrakeF = FMath::Max(BrakeF, 0.7f * M * GCm * 0.5f);
		BrakeF += 0.015f * Fz;   // rolling resistance
		const float StopX = FMath::Abs(Vx) * Mw / H;
		Fx -= FMath::Sign(Vx) * FMath::Min(BrakeF, StopX);
		// the friction circle
		const float Fmax = Mu * Fz;
		const float Ft = FMath::Sqrt(Fx * Fx + Fy * Fy);
		if (Ft > Fmax && Ft > 0.0f) { Fx *= Fmax / Ft; Fy *= Fmax / Ft; }
		const FVector Tyre = Fdir * Fx + Sdir * Fy;
		F += Up * Fz + Tyre;
		Tau += FVector::CrossProduct(Hard - P, Up * Fz) + FVector::CrossProduct(Pc - P, Tyre);
		Wh[I].Vx = Vx;
	}
	// air
	const float Sp = V.Size();
	if (Sp > 1.0f) F -= V / Sp * (0.5f * 1.225f * Spec.CdA * FMath::Square(Sp / 100.0f) * 100.0f);
	// integrate (semi-implicit Euler); the angular part in the body frame
	V += F / M * H;
	const FVector TauB = Q.UnrotateVector(Tau);
	FVector Wb = Q.UnrotateVector(W);
	Wb += FVector(TauB.X / Inertia.X, TauB.Y / Inertia.Y, TauB.Z / Inertia.Z) * H;
	Wb *= (WheelsOnGround > 0 ? 0.999f : 0.9995f);
	W = Q.RotateVector(Wb);
	P += V * H;
	const FQuat Dq(W.X * H * 0.5f, W.Y * H * 0.5f, W.Z * H * 0.5f, 0.0f);
	Q = (Q + Dq * Q).GetNormalized();
}

// the actor follows the body; the root box is swept so walls, buildings and cars stop it
void AMXDriveVehicle::MoveBody(float Dt)
{
	const FTransform B = BodyTransform();
	const FVector Want = B.TransformPosition(Bc);
	FHitResult Hit;
	if (Dt <= 0.0f) { SetActorLocationAndRotation(Want, Q, false, nullptr, ETeleportType::TeleportPhysics); return; }
	SetActorLocationAndRotation(Want, Q, true, &Hit, ETeleportType::None);
	if (Hit.bBlockingHit)
	{
		const FVector N = Hit.Normal;
		if (Hit.bStartPenetrating && Hit.PenetrationDepth > 0.0f) AddActorWorldOffset(N * (Hit.PenetrationDepth + 0.5f), false);
		const float Vn = FVector::DotProduct(V, N);
		if (Vn < 0.0f) V -= N * Vn * 1.25f;   // a little bounce
		V *= 0.92f;
		W *= 0.6f;
		// the body follows where the box was allowed to go
		const FVector Got = GetActorLocation();
		P += Got - Want;
	}
}

void AMXDriveVehicle::Recover()
{
	StuckT = 0.0f;
	FCollisionQueryParams QP(SCENE_QUERY_STAT(MXDriveRecover), true, this);
	for (const TWeakObjectPtr<AActor>& A : Ignored) if (A.IsValid()) QP.AddIgnoredActor(A.Get());
	const FVector Back = -FVector(Q.GetForwardVector().X, Q.GetForwardVector().Y, 0.0f).GetSafeNormal() * 250.0f;   // a step back off what it hit
	const FVector At = P + Back;
	FHitResult H;
	const float Gz = GetWorld()->LineTraceSingleByChannel(H, At + FVector(0, 0, 600.0f), At - FVector(0, 0, 2000.0f), ECC_Visibility, QP) ? float(H.ImpactPoint.Z) : float(P.Z) - Spec.Com.Z;
	Q = FQuat(FRotator(0.0f, Q.Rotator().Yaw, 0.0f));
	P = FVector(At.X, At.Y, Gz) + Q.RotateVector(Spec.Com) + FVector(0, 0, 40.0f);
	V = W = FVector::ZeroVector;
	SetActorLocationAndRotation(BodyTransform().TransformPosition(Bc), Q, false, nullptr, ETeleportType::TeleportPhysics);
	UE_LOG(LogTemp, Log, TEXT("MXDrive: %s back on its wheels (it was stuck)"), *Spec.Label);
}

// ---- visuals ---------------------------------------------------------------------------------------------------------------------------
void AMXDriveVehicle::UpdateVisuals(float Dt)
{
	for (int32 I = 0; I < 4; I++)
	{
		UStaticMeshComponent* Wm = WheelMeshes[I];
		if (!Wm->GetStaticMesh() || !Spec.Wheels.IsValidIndex(I)) continue;
		const FVector At = Spec.Wheels[I];
		const float Z = At.Z + Spec.SuspUpCm - FMath::Max(Wh[I].S, 0.0f);
		if (!Wh[I].bHit) Wh[I].Vx *= FMath::Max(0.0f, 1.0f - Dt * 0.5f);   // a wheel in the air keeps turning, slowly less
		Wh[I].Angle = FMath::Fmod(Wh[I].Angle + FMath::RadiansToDegrees(Wh[I].Vx * Dt / FMath::Max(Spec.WheelRadius, 10.0f)), 360.0f);
		// the mesh is a LEFT wheel (outer face -Y, axle Y; WORLD LIFE's convention): right wheels turn 180 about Z, then spin, then steer
		const bool bRight = (I % 2) == 1;
		const FQuat Base(FRotator(0.0f, bRight ? 180.0f : 0.0f, 0.0f));
		const FQuat Spin(FRotator(-Wh[I].Angle, 0.0f, 0.0f));
		const FQuat Steer(FRotator(0.0f, I < 2 ? SteerDeg : 0.0f, 0.0f));
		Wm->SetRelativeLocationAndRotation(FVector(At.X, At.Y, Z) - Bc, Steer * Spin * Base);
	}
}

void AMXDriveVehicle::SetHingesOpen(float Alpha01)
{
	const float A = FMath::Clamp(Alpha01, 0.0f, 1.0f);
	const float E = A * A * (3.0f - 2.0f * A);
	for (int32 I = 0; I < HingeMeshes.Num() && I < Spec.Hinged.Num(); I++)
	{
		const FMXDriveHinge& Hd = Spec.Hinged[I];
		const FQuat Rq(Hd.Axis.GetSafeNormal(), FMath::DegreesToRadians(Hd.OpenDeg * E));
		HingeMeshes[I]->SetRelativeLocationAndRotation(Hd.Hinge - Bc - Rq.RotateVector(Hd.Hinge), Rq);
	}
}

void AMXDriveVehicle::SetCargo(bool bOn)
{
	bCargo = bOn;
	RefreshCargoVisual();
}

void AMXDriveVehicle::RefreshCargoVisual()
{
	if (Cargo) Cargo->SetVisibility(bCargo || CargoItems.Num() > 0);
}

void AMXDriveVehicle::SetRamp(bool bShow, const FVector& TopBody, const FVector& FootWorld)
{
	Ramp->SetVisibility(bShow);
	if (!bShow) return;
	// a 40 cm wide aluminium plank (the engine cube is 100 cm, centred) from the floor's rear edge down to the ground
	const FVector Top = BodyToWorld(TopBody);
	const FVector D = FootWorld - Top;
	const float L = D.Size();
	const FRotator Rot = D.Rotation();
	Ramp->SetWorldLocationAndRotation((Top + FootWorld) * 0.5f, Rot);
	Ramp->SetWorldScale3D(FVector(L / 100.0f, 0.42f, 0.04f));
}

// ---- the camera ------------------------------------------------------------------------------------------------------------------------
void AMXDriveVehicle::UpdateCamera(float Dt)
{
	if (!bDriven) return;
	const FRotator BodyRot = Q.Rotator();
	if (bCabView)
	{
		CabCam->SetWorldRotation(FRotator(FMath::Clamp(BodyRot.Pitch, -30.0f, 30.0f) * 0.5f + LookPitch - 4.0f, BodyRot.Yaw + LookYaw, BodyRot.Roll * 0.5f));
		return;
	}
	// the chase camera trails the direction of travel (the body's yaw when slow), smoothed
	const FVector Hv(V.X, V.Y, 0.0f);
	float Target = BodyRot.Yaw;
	if (Hv.Size() > 300.0f && FVector::DotProduct(Hv, Q.GetForwardVector()) > 0.0f)
		Target = BodyRot.Yaw + 0.35f * FMath::FindDeltaAngleDegrees(BodyRot.Yaw, Hv.Rotation().Yaw);
	ChaseYaw = ChaseYaw + FMath::FindDeltaAngleDegrees(ChaseYaw, Target) * FMath::Clamp(Dt * 4.0f, 0.0f, 1.0f);
	Arm->SetWorldRotation(FRotator(-13.0f + LookPitch, ChaseYaw + LookYaw, 0.0f));
}

// ---- engine sound: a synthesised V6 / V8 (firing frequency + harmonics + a sub for the uneven beat, noise with load) -----------------
void AMXDriveVehicle::UpdateAudio()
{
	if (!EngineWave || !EngineAudio || !bDriven) return;
	// paused with the game (a non-UI sound) and while the free camera holds the bike, like the bike's own engine voices
	const APlayerController* PC = Driver.Get();
	const AMXBikeV2TestPawn* BP = PC && PC->GetPawn() ? Cast<AMXBikeV2TestPawn>(AMXOnFootCharacter::RidePawnOf(PC->GetPawn())) : nullptr;
	const bool bHold = BP && BP->bFreeCamActive;
	EngineAudio->SetPaused(bHold);
	if (bHold) return;
	const UMXGameSettings* G = UMXGameSettings::Get();
	const float Vol = G ? FMath::Clamp(G->EngineVolume, 0.0f, 2.0f) : 1.0f;   // the GAME page's Engine volume (Master is applied globally)
	const int32 Have = EngineWave->GetAvailableAudioByteCount() / 2;
	const int32 Want = int32(0.09f * GRate) - Have;
	if (Want <= 0) return;
	TArray<int16> Pcm;
	Pcm.SetNumUninitialized(Want);
	const float TargetRpm = Rpm, TargetLoad = Throttle;
	const float Cyl = FMath::Max(Spec.Cylinders, 4.0f);
	for (int32 I = 0; I < Want; I++)
	{
		EngRpmSm += (TargetRpm - EngRpmSm) * 0.0006f;
		EngLoad += (TargetLoad - EngLoad) * 0.0004f;
		const double Fire = EngRpmSm / 60.0 * Cyl * 0.5;   // firings per second
		EnginePhase += Fire / GRate;
		if (EnginePhase > 1e6) EnginePhase -= 1e6;
		const float Ph = float(FMath::Fmod(EnginePhase, 1.0)) * 2.0f * UE_PI;
		const float Sub = float(FMath::Fmod(EnginePhase * 0.5, 1.0)) * 2.0f * UE_PI;
		Rng ^= Rng << 13; Rng ^= Rng >> 17; Rng ^= Rng << 5;
		const float Nz = float(Rng & 0xFFFF) / 32768.0f - 1.0f;
		float S = 0.55f * FMath::Sin(Ph) + 0.28f * FMath::Sin(2.0f * Ph + 0.6f) + 0.16f * FMath::Sin(3.0f * Ph + 1.1f)
		        + 0.22f * FMath::Sin(Sub) + (0.10f + 0.35f * EngLoad) * Nz * (0.5f + 0.5f * FMath::Sin(Ph));
		const float Cut = FMath::Clamp(0.05f + EngRpmSm / 9000.0f * 0.25f + EngLoad * 0.12f, 0.02f, 0.6f);
		EngLP += Cut * (S - EngLP);
		EngLP2 += Cut * (EngLP - EngLP2);
		EngAmp += ((0.20f + 0.5f * EngLoad) * Vol - EngAmp) * 0.0005f;
		Pcm[I] = int16(FMath::Clamp(EngLP2 * EngAmp, -1.0f, 1.0f) * 30000.0f);
	}
	EngineWave->QueueAudio(reinterpret_cast<const uint8*>(Pcm.GetData()), Want * sizeof(int16));
}

// ---- tick --------------------------------------------------------------------------------------------------------------------------------
void AMXDriveVehicle::Tick(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(MXDrive);
	const double T0 = FPlatformTime::Seconds();
	Super::Tick(DeltaTime);
	const float Dt = FMath::Min(DeltaTime, 0.1f);
	ReadInput(Dt);
	UpdateEngine(Dt);
	Acc += Dt;
	int32 N = 0;
	while (Acc >= HStep && N < MaxSteps) { Step(HStep); Acc -= HStep; N++; }
	if (N == MaxSteps) Acc = 0.0f;
	MoveBody(Dt);
	SpeedKmh = FVector::DotProduct(V, Q.GetForwardVector()) * 0.036f;
	UpdateVisuals(Dt);
	UpdateCamera(Dt);
	UpdateAudio();
	// stuck: perched on something with fewer than two wheels down, or on its roof, and not moving -> back on its wheels
	if (bDriven)
	{
		const bool bStuck = (WheelsOnGround < 2 || Q.GetUpVector().Z < 0.3f) && V.Size() < 60.0f;
		StuckT = bStuck ? StuckT + Dt : 0.0f;
		if (StuckT > 2.5f) Recover();
	}
	// parked and still: sleep (no tick) until woken
	if (!bDriven)
	{
		const bool bStill = V.Size() < 4.0f && W.Size() < 0.03f && WheelsOnGround >= 3;
		StillT = bStill ? StillT + Dt : 0.0f;
		bNeedsSettle = bWaitGround;
		if (StillT > 1.0f || bWaitGround) { V = W = FVector::ZeroVector; bAsleep = true; SetActorTickEnabled(false); }
	}
	LastTickMs = float((FPlatformTime::Seconds() - T0) * 1000.0);
}
