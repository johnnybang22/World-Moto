// MXRockManager.cpp - see the header.
#include "MXRockManager.h"
#include "MXWorldLifeSubsystem.h"
#include "../v2/MXCombatComponent.h"
#include "MXCrowdManager.h"
#include "../v2/MXOnFootCharacter.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Canvas.h"
#include "MXNpcCharacter.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "ProfilingDebugging/CsvProfiler.h"

namespace
{
const TCHAR* const kRockMesh = TEXT("/Game/OpenWorld/Kit/Houses/RuralCabin/Meshes/Props/Rock_1.Rock_1");
constexpr int32 kRockPool = 24;
constexpr int32 kRockGroundWant = 8;          // lying about within kRockScatterCm of the player
constexpr float kRockRadiusCm = 6.5f;         // a 13 cm rock, ~1 kg
constexpr float kRockScatterCm = 2500.0f;
constexpr float kRockForgetCm = 6000.0f;      // ground rocks further than this go back to the pool
constexpr float kRockReachCm = 170.0f;        // the hand finds a ground rock within this
constexpr float kRockSettleS = 6.0f;          // a thrown rock lies where it landed after this (a pickup again)
constexpr float kRockHurtMinCmS = 600.0f;     // slower than this it only bumps
}

AMXRockManager::AMXRockManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.0f;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Rand.Initialize(1110);
}

void AMXRockManager::Init(UMXWorldLifeSubsystem* InOwner)
{
	Owner = InOwner;
	UStaticMesh* RM = LoadObject<UStaticMesh>(nullptr, kRockMesh);
	float MeshScale = 1.0f;
	if (RM) { const float Ext = RM->GetBounds().BoxExtent.GetMax(); MeshScale = Ext > 0.1f ? kRockRadiusCm * 1.15f / Ext : 1.0f; }
	for (int32 I = 0; I < kRockPool; I++)
	{
		USphereComponent* B = NewObject<USphereComponent>(this, *FString::Printf(TEXT("Rock%02d"), I));
		B->InitSphereRadius(kRockRadiusCm);
		B->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		B->SetCollisionObjectType(ECC_PhysicsBody);
		B->SetCollisionResponseToAllChannels(ECR_Block);
		B->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		B->SetNotifyRigidBodyCollision(true);
		B->BodyInstance.bUseCCD = true;
		B->SetMassOverrideInKg(NAME_None, 1.0f, true);
		B->SetLinearDamping(0.05f);
		B->SetAngularDamping(0.4f);
		B->SetHiddenInGame(true);
		B->SetupAttachment(RootComponent);
		B->RegisterComponent();
		B->OnComponentHit.AddDynamic(this, &AMXRockManager::OnRockHit);
		UStaticMeshComponent* M = NewObject<UStaticMeshComponent>(this, *FString::Printf(TEXT("RockMesh%02d"), I));
		M->SetStaticMesh(RM ? RM : LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")));
		if (!RM) MeshScale = kRockRadiusCm * 2.0f / 100.0f;
		M->SetRelativeScale3D(FVector(MeshScale));
		M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		M->SetCastShadow(true);
		M->SetCachedMaxDrawDistance(8000.0f);
		M->SetupAttachment(B);
		M->RegisterComponent();
		M->SetHiddenInGame(true);
		Bodies.Add(B);
		FRock R; R.Body = B; R.Mesh = M;
		Rocks.Add(R);
	}
}

void AMXRockManager::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UMXCombatComponent* C = Bound.Get())
	{
		C->OnThrowGrab.RemoveDynamic(this, &AMXRockManager::PickUpNearestRock);
		C->OnThrowRelease.RemoveDynamic(this, &AMXRockManager::ReleaseRock);
	}
	Super::EndPlay(Reason);
}

void AMXRockManager::SetState(int32 I, ERockState S)
{
	FRock& R = Rocks[I];
	R.State = S;
	R.T = 0.0f;
	USphereComponent* B = R.Body;
	const bool bShow = S != ERockState::Free;
	B->SetHiddenInGame(true);   // the sphere itself is never drawn
	R.Mesh->SetHiddenInGame(!bShow);
	switch (S)
	{
	case ERockState::Free:
	case ERockState::Ground:
	case ERockState::Held:
		if (B->IsSimulatingPhysics()) B->SetSimulatePhysics(false);
		B->SetCollisionEnabled(ECollisionEnabled::NoCollision);   // a pickup never trips the walker or the bike
		break;
	case ERockState::Flying:
		B->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		B->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);    // out of the thrower's own capsule first (Tick turns it back on)
		B->SetSimulatePhysics(true);
		break;
	}
	if (S == ERockState::Free) B->SetWorldLocation(FVector(0, 0, -100000.0f));
}

int32 AMXRockManager::TakeFree()
{
	for (int32 I = 0; I < Rocks.Num(); I++) if (Rocks[I].State == ERockState::Free) return I;
	// none free: the oldest ground rock furthest from the player
	int32 Best = INDEX_NONE; float BestT = -1.0f;
	for (int32 I = 0; I < Rocks.Num(); I++) if (Rocks[I].State == ERockState::Ground && Rocks[I].T > BestT) { BestT = Rocks[I].T; Best = I; }
	return Best;
}

bool AMXRockManager::GroundAt(const FVector& P, FVector& Out) const
{
	FHitResult H;
	const FCollisionObjectQueryParams OQ(ECC_WorldStatic);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXRockGround), true, this);
	if (!GetWorld()->LineTraceSingleByObjectType(H, P + FVector(0, 0, 500.0f), P - FVector(0, 0, 1500.0f), OQ, Q)) return false;
	if (H.ImpactNormal.Z < 0.75f) return false;   // walls, steep banks
	Out = H.ImpactPoint + FVector(0, 0, kRockRadiusCm * 0.7f);
	return true;
}

void AMXRockManager::Scatter(const FVector& Around)
{
	NumOnGround = 0;
	for (int32 I = 0; I < Rocks.Num(); I++)
	{
		FRock& R = Rocks[I];
		if (R.State != ERockState::Ground) continue;
		if (FVector::DistSquared2D(R.Body->GetComponentLocation(), Around) > FMath::Square(kRockForgetCm)) { SetState(I, ERockState::Free); continue; }
		NumOnGround++;
	}
	for (int32 Try = 0; Try < 4 && NumOnGround < kRockGroundWant; Try++)
	{
		const int32 I = TakeFree();
		if (I == INDEX_NONE || Rocks[I].State != ERockState::Free) break;
		const FVector P = Around + FRotator(0, Rand.FRandRange(0.0f, 360.0f), 0).Vector() * Rand.FRandRange(400.0f, kRockScatterCm);
		FVector G;
		if (!GroundAt(P, G)) continue;
		Rocks[I].Body->SetWorldLocationAndRotation(G, FRotator(Rand.FRandRange(0, 360), Rand.FRandRange(0, 360), 0));
		SetState(I, ERockState::Ground);
		NumOnGround++;
	}
}

void AMXRockManager::BindPlayer()
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	APawn* P = PC ? PC->GetPawn() : nullptr;
	UMXCombatComponent* C = P ? P->FindComponentByClass<UMXCombatComponent>() : nullptr;   // the walker has one; the bike pawn does not
	if (C == Bound.Get()) return;
	if (UMXCombatComponent* Old = Bound.Get())
	{
		Old->OnThrowGrab.RemoveDynamic(this, &AMXRockManager::PickUpNearestRock);
		Old->OnThrowRelease.RemoveDynamic(this, &AMXRockManager::ReleaseRock);
	}
	Bound = C;
	BoundOwner = P;
	if (C)
	{
		C->IgnoreVehicle(this);   // 11-10: a rock is not a vehicle (COMBAT's DetectVehicles: 0.9 x 18^2 = 291 damage); rock hits go through OnRockHit
		C->OnThrowGrab.AddUniqueDynamic(this, &AMXRockManager::PickUpNearestRock);
		C->OnThrowRelease.AddUniqueDynamic(this, &AMXRockManager::ReleaseRock);
	}
}

void AMXRockManager::PickUpNearestRock(AActor* Thrower)
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	if (!O || !O->bRocks || HeldIdx != INDEX_NONE) return;
	UMXCombatComponent* C = Thrower ? Thrower->FindComponentByClass<UMXCombatComponent>() : Bound.Get();
	if (!C) return;
	USceneComponent* Hand = nullptr;
	FName Socket;
	C->GetThrowHand(Hand, Socket);
	if (!Hand) return;
	const FVector HandP = Hand->GetSocketLocation(Socket);
	int32 Best = INDEX_NONE; float BestD = FMath::Square(kRockReachCm);
	for (int32 I = 0; I < Rocks.Num(); I++)
	{
		if (Rocks[I].State != ERockState::Ground) continue;
		const float D = FVector::DistSquared(Rocks[I].Body->GetComponentLocation(), HandP);
		if (D < BestD) { BestD = D; Best = I; }
	}
	// none in reach: the ground gives one (Johnny wants to throw, not to hunt for stones)
	if (Best == INDEX_NONE && O->bRocksAnywhere) Best = TakeFree();
	if (Best == INDEX_NONE) return;
	FRock& R = Rocks[Best];
	SetState(Best, ERockState::Held);
	R.Body->AttachToComponent(Hand, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Socket);
	R.Body->SetWorldLocation(C->GetThrowHandLocation());   // 11-11 RIDER RIG: the palm (GetThrowHand is the wrist); the offset rides along
	R.Thrower = Thrower ? Thrower : BoundOwner.Get();
	R.bScored = false;
	HeldIdx = Best;
	LastIdx = Best;
	bHolding = true;
	Grabs++;
}

void AMXRockManager::ReleaseRock(FVector Dir, float SpeedCmS, AActor* AimTarget)
{
	if (HeldIdx == INDEX_NONE) return;   // nothing was picked up: the throw is just the motion
	const bool bAimed = bAiming;         // the crosshair's aim point (UpdateAim, this tick or the last)
	FRock& R = Rocks[HeldIdx];
	const int32 I = HeldIdx;
	HeldIdx = INDEX_NONE;
	bHolding = false;
	R.Body->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	const FVector P0 = R.Body->GetComponentLocation();
	FVector V = Dir.GetSafeNormal() * SpeedCmS;
	if (bAimed)
	{
		// 11-11 RIDER RIG: Dir is already the low arc from the palm to the aim point I gave them (SetThrowAimPoint); out of reach: 45 deg
		V = Dir.GetSafeNormal() * FMath::Max(SpeedCmS, 100.0f);
		LastLaunchPitchDeg = float(V.Rotation().Pitch);
		AimedThrows++;
	}
	// an aim target (a rider / pawn in RIDER RIG's cone): lead it and drop the rock onto its chest
	else if (AimTarget)
	{
		const float G = FMath::Abs(GetWorld()->GetGravityZ());
		FVector Tgt = AimTarget->GetActorLocation() + FVector(0, 0, 40.0f);
		float Tf = FVector::Dist(P0, Tgt) / FMath::Max(SpeedCmS, 100.0f);
		Tgt += AimTarget->GetVelocity() * Tf;
		Tf = FVector::Dist(P0, Tgt) / FMath::Max(SpeedCmS, 100.0f);
		FVector Need = (Tgt - P0) / FMath::Max(Tf, 0.05f);
		Need.Z += 0.5f * G * Tf;
		V = Need.GetClampedToMaxSize(SpeedCmS * 1.25f);
	}
	SetState(I, ERockState::Flying);
	R.Body->SetPhysicsLinearVelocity(V);
	R.Body->SetPhysicsAngularVelocityInDegrees(FVector(Rand.FRandRange(-720, 720), Rand.FRandRange(-720, 720), Rand.FRandRange(-720, 720)));
	Throws++;
}

void AMXRockManager::OnRockHit(UPrimitiveComponent* HitComp, AActor* Other, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	const int32 I = Bodies.IndexOfByKey(Cast<USphereComponent>(HitComp));
	if (I == INDEX_NONE) return;
	FRock& R = Rocks[I];
	if (R.State != ERockState::Flying || R.bScored || !Other || Other == R.Thrower.Get()) return;
	const FVector V = R.Body->GetPhysicsLinearVelocity();
	if (V.Size() < kRockHurtMinCmS) return;
	UMXCombatComponent* C = Other->FindComponentByClass<UMXCombatComponent>();
	if (!C) { LastHit = Other->GetName(); return; }   // a wall, a car, the bike (riders without a COMBAT component: no reaction yet)
	R.bScored = true;
	FMXHit H;
	H.Damage = 10.0f + V.Size() * 0.009f;              // ~26 at the throw's 18 m/s
	H.ImpulseCmS = V * 0.12f;
	H.Kind = EMXHitKind::Other;
	H.Instigator = R.Thrower.Get();
	// the head (the top of the capsule): a knockdown
	H.bKnockdown = Hit.ImpactPoint.Z > Other->GetActorLocation().Z + 50.0f;
	C->TakeHit(H);   // their HandleHit makes them angry and tells the police (assault / assault_officer) when the thrower is the player
	Hits++;
	LastHit = FString::Printf(TEXT("%s%s"), *Other->GetName(), H.bKnockdown ? TEXT(" (head)") : TEXT(""));
	R.Body->SetPhysicsLinearVelocity(-V * 0.15f);       // it drops off them
}

FVector AMXRockManager::GetLastRockLocation() const
{
	return Rocks.IsValidIndex(LastIdx) ? Rocks[LastIdx].Body->GetComponentLocation() : FVector::ZeroVector;
}

void AMXRockManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(WorldLife);
	UMXWorldLifeSubsystem* O = Owner.Get();
	if (!O) return;
	if (!O->bRocks)
	{
		for (int32 I = 0; I < Rocks.Num(); I++) if (Rocks[I].State != ERockState::Free) SetState(I, ERockState::Free);
		HeldIdx = INDEX_NONE; bHolding = false;
		return;
	}
	BindPlayer();
	UpdateAim();
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	for (int32 I = 0; I < Rocks.Num(); I++)
	{
		FRock& R = Rocks[I];
		R.T += Dt;
		if (R.State != ERockState::Flying) continue;
		if (R.T > 0.12f && R.Body->GetCollisionResponseToChannel(ECC_Pawn) != ECR_Block) R.Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
		const bool bStill = R.T > 1.0f && R.Body->GetPhysicsLinearVelocity().SizeSquared() < FMath::Square(20.0f);
		if (R.T > kRockSettleS || bStill || R.Body->GetComponentLocation().Z < -50000.0f)
		{
			const FVector At = R.Body->GetComponentLocation();
			SetState(I, ERockState::Ground);   // lies where it landed: a pickup again
			R.Body->SetWorldLocation(At);
		}
	}
	ScatterT -= Dt;
	if (ScatterT <= 0.0f)
	{
		ScatterT = 0.5f;
		// 11-10: people never take a flying rock as a vehicle hit (it knocked the thrower flat at the release and killed a civilian outright)
		if (AMXCrowdManager* Crowd = O->GetCrowd())
			for (AActor* A : Crowd->GetNpcActors())
				if (AMXNpcCharacter* N = Cast<AMXNpcCharacter>(A)) if (N->Combat) N->Combat->IgnoreVehicle(this);
		APlayerController* PC = GetWorld()->GetFirstPlayerController();
		if (APawn* P = PC ? PC->GetPawn() : nullptr) Scatter(P->GetActorLocation());
	}
}

// 11-11: the crosshair's aim point - the camera's ray through the screen centre (60 m), past the thrower, his bike and the rocks
void AMXRockManager::UpdateAim()
{
	UMXWorldLifeSubsystem* O = Owner.Get();
	// RIDER RIG 11-11: IsThrowAiming() - from the RB / Q press until OnThrowRelease (held: the wind-up waits for the let-go)
	bAiming = O && O->bRockAim && Bound.IsValid() && Bound->IsThrowAiming();
	if (!bAiming) { AimActor = nullptr; bAimOnPerson = false; return; }
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC || !PC->PlayerCameraManager) { bAiming = false; return; }
	const FVector CL = PC->PlayerCameraManager->GetCameraLocation();
	const FVector End = CL + PC->PlayerCameraManager->GetCameraRotation().Vector() * 6000.0f;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXRockAim), false, this);
	if (AActor* T = BoundOwner.Get()) Q.AddIgnoredActor(T);
	if (APawn* P = PC->GetPawn())
	{
		Q.AddIgnoredActor(P);
		if (APawn* B = AMXOnFootCharacter::RidePawnOf(P)) Q.AddIgnoredActor(B);
	}
	FCollisionObjectQueryParams Obj;
	Obj.AddObjectTypesToQuery(ECC_WorldStatic);
	Obj.AddObjectTypesToQuery(ECC_WorldDynamic);
	Obj.AddObjectTypesToQuery(ECC_Pawn);
	Obj.AddObjectTypesToQuery(ECC_PhysicsBody);
	Obj.AddObjectTypesToQuery(ECC_Vehicle);
	FHitResult H;
	if (GetWorld()->LineTraceSingleByObjectType(H, CL, End, Obj, Q)) { AimPoint = H.ImpactPoint; AimActor = H.GetActor(); }
	else { AimPoint = End; AimActor = nullptr; }
	bAimOnPerson = AimActor.IsValid() && AimActor->FindComponentByClass<UMXCombatComponent>() != nullptr;
	// RIDER RIG solves the arc from the palm to this point (OnThrowRelease's Dir); a moving person: his chest where he will be
	FVector P = AimPoint;
	if (AActor* A = AimActor.Get()) if (A->IsA<APawn>())
	{
		const FVector From = Bound->GetThrowHandLocation();
		P = A->GetActorLocation() + FVector(0.0f, 0.0f, 30.0f);
		P += A->GetVelocity() * (float(FVector::Dist(From, P)) / FMath::Max(Bound->ThrowSpeedCmS * 0.9f, 100.0f));
	}
	Bound->SetThrowAimPoint(P);
}

void AMXRockManager::DrawCrosshair(UCanvas* Canvas, float S) const
{
	if (!bAiming || !Canvas) return;
	const FVector2D C(Canvas->ClipX * 0.5f, Canvas->ClipY * 0.5f);
	const FLinearColor Col = bAimOnPerson ? FLinearColor(1.0f, 0.2f, 0.15f) : FLinearColor(1.0f, 1.0f, 1.0f);
	const float Gap = 6.0f * S, Len = 12.0f * S;
	const FVector2D Arms[4] = { FVector2D(1, 0), FVector2D(-1, 0), FVector2D(0, 1), FVector2D(0, -1) };
	for (int32 Pass = 0; Pass < 2; Pass++)   // a dark outline under the lines, so it reads on sky and on asphalt
		for (const FVector2D& A : Arms)
			Canvas->K2_DrawLine(C + A * Gap, C + A * (Gap + Len), Pass == 0 ? 4.0f * S : 2.0f * S, Pass == 0 ? FLinearColor(0, 0, 0, 0.6f) : Col);
	Canvas->K2_DrawLine(C - FVector2D(1.0f, 0.0f) * S, C + FVector2D(1.0f, 0.0f) * S, 2.0f * S, Col);   // the centre dot
}

FString AMXRockManager::StatsLine() const
{
	return FString::Printf(TEXT("rocks %d on the ground%s | grabs %d throws %d hits %d%s%s"), NumOnGround, bHolding ? TEXT(" (one in hand)") : TEXT(""),
		Grabs, Throws, Hits, LastHit.IsEmpty() ? TEXT("") : TEXT(" last "), *LastHit);
}
