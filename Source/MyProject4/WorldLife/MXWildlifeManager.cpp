// MXWildlifeManager.cpp - see the header.
#include "MXWildlifeManager.h"
#include "MXWorldLifeSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/AnimSequence.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/PlatformTime.h"

AMXAnimal::AMXAnimal()
{
	PrimaryActorTick.bCanEverTick = false;
	Capsule = CreateDefaultSubobject<UCapsuleComponent>(TEXT("Capsule"));
	RootComponent = Capsule;
	Capsule->SetCollisionProfileName(TEXT("Pawn"));
	Capsule->SetGenerateOverlapEvents(false);
	Mesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Mesh"));
	Mesh->SetupAttachment(Capsule);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	Mesh->bEnableUpdateRateOptimizations = true;
	Mesh->SetGenerateOverlapEvents(false);
}

AMXWildlifeManager::AMXWildlifeManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
}

void AMXWildlifeManager::Init(UMXWorldLifeSubsystem* InLife, const FString& Path)
{
	Life = InLife;
	FString Text;
	TSharedPtr<FJsonObject> J;
	if (!FFileHelper::LoadFileToString(Text, *Path) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), J) || !J.IsValid())
	{
		LoadInfo = FString::Printf(TEXT("animals: no data (%s)"), *Path);
		return;
	}
	ActivateCm = J->GetNumberField(TEXT("activate_m")) * 100.0f;
	MaxShown = (int32)J->GetNumberField(TEXT("max_shown"));
	auto LoadAnim = [this](const FString& P) -> UAnimSequence*
	{
		UAnimSequence* A = P.IsEmpty() ? nullptr : LoadObject<UAnimSequence>(nullptr, *P);
		if (A) Keep.Add(A);
		return A;
	};
	TMap<FString, int32> KindIdx;
	int32 Missing = 0;
	for (const auto& KV : J->GetObjectField(TEXT("kinds"))->Values)
	{
		const TSharedPtr<FJsonObject> K = KV.Value->AsObject();
		FKind D;
		D.Name = KV.Key;
		D.Mesh = LoadObject<USkeletalMesh>(nullptr, *K->GetStringField(TEXT("mesh")));
		if (!D.Mesh) { Missing++; continue; }
		Keep.Add(D.Mesh);
		for (const TSharedPtr<FJsonValue>& V : K->GetArrayField(TEXT("idle")))
			if (UAnimSequence* A = LoadAnim(V->AsString())) D.Idle.Add(A);
		FString S;
		if (K->TryGetStringField(TEXT("alert"), S)) D.Alert = LoadAnim(S);
		if (K->TryGetStringField(TEXT("walk"), S)) D.Walk = LoadAnim(S);
		if (K->TryGetStringField(TEXT("run"), S)) D.Run = LoadAnim(S);
		if (K->TryGetStringField(TEXT("takeoff"), S)) D.TakeOff = LoadAnim(S);
		D.Scale = K->GetNumberField(TEXT("scale"));
		D.YawOff = K->GetNumberField(TEXT("yaw_off"));
		D.RadiusCm = K->GetNumberField(TEXT("radius_cm"));
		D.HalfHCm = K->GetNumberField(TEXT("half_h_cm"));
		D.WalkCms = K->GetNumberField(TEXT("walk_cms"));
		D.RunCms = K->GetNumberField(TEXT("run_cms"));
		D.FleeM = K->GetNumberField(TEXT("flee_m"));
		D.Mass = (int32)K->GetNumberField(TEXT("mass"));
		D.bSolid = K->GetBoolField(TEXT("solid"));
		bool bF = false;
		D.bFlier = K->TryGetBoolField(TEXT("flier"), bF) && bF;
		if (D.Idle.Num() == 0 || !D.Walk || !D.Run) { Missing++; continue; }
		KindIdx.Add(D.Name, Kinds.Add(D));
	}
	for (const TSharedPtr<FJsonValue>& V : J->GetArrayField(TEXT("herds")))
	{
		const TSharedPtr<FJsonObject> H = V->AsObject();
		FHerd Hd;
		Hd.Centre = FVector(H->GetNumberField(TEXT("x")), H->GetNumberField(TEXT("y")), 0.0);
		Hd.R = H->GetNumberField(TEXT("r"));
		for (const TSharedPtr<FJsonValue>& K : H->GetArrayField(TEXT("k")))
			if (const int32* I = KindIdx.Find(K->AsString())) Hd.Kinds.Add(*I);
		if (Hd.Kinds.Num()) Herds.Add(Hd);
	}
	NumHerds = Herds.Num();
	LoadInfo = FString::Printf(TEXT("animals: %d kinds (%d missing), %d herds"), Kinds.Num(), Missing, NumHerds);
	UE_LOG(LogTemp, Log, TEXT("MXLife %s"), *LoadInfo);
}

void AMXWildlifeManager::EndPlay(const EEndPlayReason::Type Reason)
{
	for (AMXAnimal* A : Pool) if (IsValid(A)) A->Destroy();
	Pool.Reset();
	Lives.Reset();
	Super::EndPlay(Reason);
}

bool AMXWildlifeManager::GroundAt(const FVector& At, float& OutZ) const
{
	FHitResult Hit;
	FCollisionObjectQueryParams Obj(ECC_WorldStatic);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXWildGround), false);
	const FVector From(At.X, At.Y, At.Z + 300.0);
	const FVector To(At.X, At.Y, At.Z - 3000.0);
	if (!GetWorld()->LineTraceSingleByObjectType(Hit, From, To, Obj, Q) || Hit.bStartPenetrating) return false;
	OutZ = Hit.ImpactPoint.Z;
	return OutZ > -4500.0f;   // the sea (WORLD GROUND: sea level -45 m)
}

AMXAnimal* AMXWildlifeManager::TakeFromPool()
{
	for (AMXAnimal* A : Pool)
		if (IsValid(A) && A->IsHidden()) return A;
	FActorSpawnParameters SP;
	SP.ObjectFlags |= RF_Transient;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AMXAnimal* A = GetWorld()->SpawnActor<AMXAnimal>(AMXAnimal::StaticClass(), FVector(0, 0, -100000), FRotator::ZeroRotator, SP);
	if (A) Pool.Add(A);
	return A;
}

void AMXWildlifeManager::Activate(int32 HI)
{
	FHerd& H = Herds[HI];
	if (!H.bGrounded)
	{
		// the herd's ground: trace from high up (the json has no heights)
		FHitResult Hit;
		const FVector C(H.Centre.X, H.Centre.Y, 300000.0);
		if (!GetWorld()->LineTraceSingleByObjectType(Hit, C, FVector(C.X, C.Y, -100000.0), FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionQueryParams(SCENE_QUERY_STAT(MXWildHerd), false))
			|| Hit.ImpactPoint.Z < -4500.0)
		{
			H.bBad = true;
			return;
		}
		H.Centre.Z = Hit.ImpactPoint.Z;
		H.bGrounded = true;
	}
	H.bActive = true;
	H.bScared = false;
	for (int32 i = 0; i < H.Kinds.Num(); ++i)
	{
		const FKind& K = Kinds[H.Kinds[i]];
		AMXAnimal* A = TakeFromPool();
		if (!A) break;
		const float Ang = FMath::FRand() * 2.0f * PI, Rd = FMath::Sqrt(FMath::FRand()) * H.R;
		FVector P = H.Centre + FVector(FMath::Cos(Ang) * Rd, FMath::Sin(Ang) * Rd, 0.0);
		float Z = H.Centre.Z;
		if (!GroundAt(FVector(P.X, P.Y, H.Centre.Z), Z)) { P = H.Centre; Z = H.Centre.Z; }
		P.Z = Z;
		FLive L;
		L.A = A;
		L.Kind = H.Kinds[i];
		L.Herd = HI;
		L.Pos = P;
		L.Yaw = FMath::FRand() * 360.0f;
		L.T = FMath::FRandRange(0.5f, 6.0f);
		L.Phase = FMath::FRand();
		A->Capsule->SetCapsuleSize(K.RadiusCm * K.Scale, FMath::Max(K.HalfHCm, K.RadiusCm) * K.Scale);
		A->Capsule->SetCollisionProfileName(K.bSolid ? TEXT("Pawn") : TEXT("NoCollision"));
		A->Mesh->SetSkeletalMesh(K.Mesh);
		A->Mesh->SetRelativeScale3D(FVector(K.Scale));
		A->Mesh->SetRelativeLocationAndRotation(FVector(0, 0, -FMath::Max(K.HalfHCm, K.RadiusCm) * K.Scale), FRotator(0, K.YawOff, 0));
		A->Tags.Reset();
		if (K.bSolid)
		{
			A->Tags.Add(TEXT("MXDynamicGround"));
			A->Tags.Add(*FString::Printf(TEXT("MXMass:%d"), K.Mass));
		}
		A->Tags.Add(TEXT("MXAnimal"));
		A->SetActorHiddenInGame(false);
		A->SetActorLocationAndRotation(P + FVector(0, 0, FMath::Max(K.HalfHCm, K.RadiusCm) * K.Scale), FRotator(0, L.Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
		int32 Slot = Lives.IndexOfByPredicate([](const FLive& X) { return X.A == nullptr; });
		if (Slot == INDEX_NONE) Slot = Lives.Add(L); else Lives[Slot] = L;
		Play(Lives[Slot], K.Idle[FMath::RandRange(0, K.Idle.Num() - 1)]);
		A->Mesh->SetPosition(L.Phase * 2.0f, false);   // not all in step
		H.Live.Add(Slot);
	}
}

void AMXWildlifeManager::Deactivate(int32 HI)
{
	FHerd& H = Herds[HI];
	for (int32 Slot : H.Live)
	{
		FLive& L = Lives[Slot];
		if (L.A)
		{
			L.A->SetActorHiddenInGame(true);
			L.A->Capsule->SetCollisionProfileName(TEXT("NoCollision"));
			L.A->Mesh->Stop();
			L.A->SetActorLocation(FVector(0, 0, -100000), false, nullptr, ETeleportType::TeleportPhysics);
		}
		L = FLive();
	}
	H.Live.Reset();
	H.bActive = false;
}

void AMXWildlifeManager::Play(FLive& L, UAnimSequence* Clip, bool bLoop)
{
	if (!Clip || L.Playing == Clip || !L.A) return;
	L.Playing = Clip;
	L.A->Mesh->PlayAnimation(Clip, bLoop);
}

TArray<AActor*> AMXWildlifeManager::GetAnimalActors() const
{
	TArray<AActor*> Out;
	for (const FLive& L : Lives) if (L.A && L.State != EState::Gone) Out.Add(L.A);
	return Out;
}

int32 AMXWildlifeManager::NearestHerd(FVector From, FVector& OutCentre) const
{
	int32 Best = -1;
	double BestD = 1e18;
	for (int32 i = 0; i < Herds.Num(); ++i)
	{
		if (Herds[i].bBad) continue;
		const double D = FVector::DistSquared2D(Herds[i].Centre, From);
		if (D < BestD) { BestD = D; Best = i; }
	}
	if (Best >= 0) OutCentre = Herds[Best].Centre;
	return Best;
}

void AMXWildlifeManager::UpdateOne(FLive& L, float Dt, const FVector& Player)
{
	const FKind& K = Kinds[L.Kind];
	FHerd& H = Herds[L.Herd];
	const float HalfH = FMath::Max(K.HalfHCm, K.RadiusCm) * K.Scale;
	const float DPl = FVector::Dist2D(L.Pos, Player);
	const float FleeCm = K.FleeM * 100.0f;
	L.T -= Dt;

	if (L.State == EState::Gone)
	{
		// a bird that flew off comes back to its herd once you have gone on
		if (L.T <= 0.0f && FVector::Dist2D(H.Centre, Player) > 6000.0f)
		{
			L.State = EState::Idle;
			L.Pos = H.Centre + FVector(FMath::FRandRange(-H.R, H.R) * 0.5f, FMath::FRandRange(-H.R, H.R) * 0.5f, 0.0);
			float Z;
			if (GroundAt(FVector(L.Pos.X, L.Pos.Y, H.Centre.Z), Z)) L.Pos.Z = Z; else L.Pos = H.Centre;
			L.A->SetActorHiddenInGame(false);
			L.Playing = nullptr;
			Play(L, K.Idle[0]);
			L.T = FMath::FRandRange(2.0f, 6.0f);
		}
		else return;
	}

	// scared: close, or coming at speed; the whole herd goes (a stampede / a flock lifting)
	const bool bThreat = DPl < FleeCm * 0.5f || (DPl < FleeCm && PlayerSpeed > 250.0f);
	if (bThreat && L.State != EState::Flee && L.State != EState::Fly)
	{
		if (!H.bScared) { H.bScared = true; Scares++; }
	}
	if (H.bScared && L.State != EState::Flee && L.State != EState::Fly)
	{
		L.State = K.bFlier ? EState::Fly : EState::Flee;
		L.T = K.bFlier ? 6.0f : FMath::FRandRange(4.0f, 7.0f);
		L.Goal = FVector::ZeroVector;
		if (K.bFlier && K.TakeOff) Play(L, K.TakeOff, false); else Play(L, K.Run);
	}
	else if (L.State == EState::Idle && DPl < FleeCm * 1.8f)
	{
		L.State = EState::Alert;   // heads up, facing you
		L.T = FMath::FRandRange(1.5f, 3.0f);
		Play(L, K.Alert ? K.Alert : K.Idle[0]);
	}

	FVector Move = FVector::ZeroVector;
	switch (L.State)
	{
	case EState::Idle:
		if (L.T <= 0.0f)
		{
			if (FMath::FRand() < 0.45f)
			{
				const float Ang = FMath::FRand() * 2.0f * PI, Rd = FMath::Sqrt(FMath::FRand()) * H.R;
				L.Goal = H.Centre + FVector(FMath::Cos(Ang) * Rd, FMath::Sin(Ang) * Rd, 0.0);
				L.State = EState::Walk;
				L.T = 20.0f;
				Play(L, K.Walk);
			}
			else
			{
				Play(L, K.Idle[FMath::RandRange(0, K.Idle.Num() - 1)]);
				L.T = FMath::FRandRange(4.0f, 9.0f);
			}
		}
		break;
	case EState::Alert:
	{
		const FVector To = Player - L.Pos;
		L.Yaw = FMath::FixedTurn(L.Yaw, FMath::RadiansToDegrees(FMath::Atan2(To.Y, To.X)), 180.0f * Dt);
		if (L.T <= 0.0f && DPl > FleeCm * 1.8f) { L.State = EState::Idle; L.T = 1.0f; Play(L, K.Idle[0]); }
		else if (L.T <= 0.0f) L.T = 1.0f;
		break;
	}
	case EState::Walk:
	{
		FVector To = L.Goal - L.Pos; To.Z = 0;
		if (To.Size() < 60.0f || L.T <= 0.0f) { L.State = EState::Idle; L.T = FMath::FRandRange(3.0f, 8.0f); Play(L, K.Idle[FMath::RandRange(0, K.Idle.Num() - 1)]); break; }
		L.Yaw = FMath::FixedTurn(L.Yaw, FMath::RadiansToDegrees(FMath::Atan2(To.Y, To.X)), 120.0f * Dt);
		Move = FRotator(0, L.Yaw, 0).Vector() * K.WalkCms * K.Scale * Dt;
		break;
	}
	case EState::Flee:
	{
		FVector Away = L.Pos - Player; Away.Z = 0;
		if (Away.IsNearlyZero()) Away = FVector(1, 0, 0);
		const float Want = FMath::RadiansToDegrees(FMath::Atan2(Away.Y, Away.X)) + FMath::Sin((GetWorld()->GetTimeSeconds() + L.Phase * 10.0f) * 0.7f) * 20.0f;
		L.Yaw = FMath::FixedTurn(L.Yaw, Want, 240.0f * Dt);
		Move = FRotator(0, L.Yaw, 0).Vector() * K.RunCms * Dt;
		if (L.T <= 0.0f && DPl > FleeCm * 2.2f)
		{
			L.State = EState::Idle;
			L.T = FMath::FRandRange(2.0f, 5.0f);
			Play(L, K.Idle[0]);
			H.Centre = FVector(L.Pos.X, L.Pos.Y, L.Pos.Z);   // the herd settles where it stopped
			H.bScared = false;
		}
		break;
	}
	case EState::Fly:
	{
		if (L.Playing == K.TakeOff && L.A->Mesh->GetPosition() > 0.4f) Play(L, K.Run);   // the take-off, then the flap loop
		FVector Away = L.Pos - Player; Away.Z = 0;
		if (Away.IsNearlyZero()) Away = FVector(0, 1, 0);
		L.Yaw = FMath::FixedTurn(L.Yaw, FMath::RadiansToDegrees(FMath::Atan2(Away.Y, Away.X)), 200.0f * Dt);
		L.Pos += FRotator(0, L.Yaw, 0).Vector() * K.RunCms * Dt + FVector(0, 0, 350.0f * Dt);
		if (L.T <= 0.0f)
		{
			L.State = EState::Gone;
			L.T = 40.0f;
			L.A->SetActorHiddenInGame(true);
			H.bScared = false;
		}
		L.A->SetActorLocationAndRotation(L.Pos + FVector(0, 0, HalfH), FRotator(0, L.Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
		return;
	}
	default: break;
	}

	if (!Move.IsNearlyZero())
	{
		const FVector Next = L.Pos + Move;
		float Z;
		if (GroundAt(FVector(Next.X, Next.Y, L.Pos.Z), Z) && FMath::Abs(Z - L.Pos.Z) < 60.0f + Move.Size2D() * 1.2f)
			L.Pos = FVector(Next.X, Next.Y, Z);
		else
			L.Yaw += 90.0f;   // a wall or a drop: turn away
	}
	L.A->SetActorLocationAndRotation(L.Pos + FVector(0, 0, HalfH), FRotator(0, L.Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
}

void AMXWildlifeManager::Tick(float Dt)
{
	Super::Tick(Dt);
	const double T0 = FPlatformTime::Seconds();
	const bool bOn = Life && Life->bWildlife && Kinds.Num() > 0;
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	const APawn* Pawn = PC ? PC->GetPawn() : nullptr;
	if (!bOn || !Pawn)
	{
		for (int32 i = 0; i < Herds.Num(); ++i) if (Herds[i].bActive) Deactivate(i);
		NumShown = NumFleeing = NumHerdsNear = 0;
		return;
	}
	const FVector Player = Pawn->GetActorLocation();
	if (bHavePrev && Dt > 0.0f) PlayerSpeed = FMath::Lerp(PlayerSpeed, (float)FVector::Dist2D(Player, PrevPlayer) / Dt, FMath::Min(1.0f, Dt * 4.0f));
	if (bHavePrev && FVector::Dist2D(Player, PrevPlayer) > 5000.0f) PlayerSpeed = 0.0f;   // a teleport, not a charge
	PrevPlayer = Player;
	bHavePrev = true;

	HerdT -= Dt;
	if (HerdT <= 0.0f)
	{
		HerdT = 0.5f;
		int32 Shown = 0, Near = 0;
		for (const FHerd& H : Herds) if (H.bActive) Shown += H.Live.Num();
		for (int32 i = 0; i < Herds.Num(); ++i)
		{
			FHerd& H = Herds[i];
			if (H.bBad) continue;
			const float D = FVector::Dist2D(H.Centre, Player);
			if (H.bActive && D > ActivateCm + 6000.0f) { Shown -= H.Live.Num(); Deactivate(i); }
			else if (!H.bActive && D < ActivateCm && Shown + H.Kinds.Num() <= MaxShown) { Activate(i); Shown += H.Live.Num(); }
			if (H.bActive) Near++;
		}
		NumHerdsNear = Near;
	}
	int32 Shown = 0, Fleeing = 0;
	for (FLive& L : Lives)
	{
		if (!L.A) continue;
		UpdateOne(L, Dt, Player);
		if (L.State != EState::Gone) Shown++;
		if (L.State == EState::Flee || L.State == EState::Fly) Fleeing++;
	}
	NumShown = Shown;
	NumFleeing = Fleeing;
	TickMs = FMath::Lerp(TickMs, (float)((FPlatformTime::Seconds() - T0) * 1000.0), 0.1f);
}

FString AMXWildlifeManager::StatsLine() const
{
	return FString::Printf(TEXT("animals %d herds near (%d in all), %d shown, %d running, %d scares | %.2f ms"), NumHerdsNear, NumHerds, NumShown, NumFleeing, Scares, TickMs);
}
