// MXNpcCharacter.cpp - see the header.
#include "MXNpcCharacter.h"
#include "MXWorldLifeSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/AnimInstance.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"

namespace
{
constexpr float kFightAt = 0.55f;        // anger that starts a fight (a temper-1 person gets there with one punch)
constexpr float kCalmAfterS = 9.0f;      // seconds without provocation to calm down
constexpr float kChaseGiveUpCm = 2500.0f;
const TCHAR* const kManny = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");
const TCHAR* const kQuinn = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Quinn_Simple.SKM_Quinn_Simple");
// 11-09: Johnny's police officer, re-skinned onto SK_Mannequin (Tools/worldlife/bl/o03_reskin_officer.py, ue/o04_import_officer.py)
const TCHAR* const kOfficer = TEXT("/Game/WorldLife/Officer/SKM_MXOfficer.SKM_MXOfficer");
}

AMXNpcCharacter::AMXNpcCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	AutoPossessAI = EAutoPossessAI::Disabled;
	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	GetCapsuleComponent()->InitCapsuleSize(34.0f, 90.0f);
	// 11-10 PHYSICS contact handoff: the bike's ground / wall query sees the capsule (WorldStatic channel), a 75 kg body that never becomes
	// the bike's ground (MXDynamicGround: PHYSICS's trace cache skips it); the impulse comes back through OnBikeContact (AMXTrafficManager)
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
	GetCapsuleComponent()->ComponentTags.Add(TEXT("MXDynamicGround"));
	GetCapsuleComponent()->ComponentTags.Add(TEXT("MXMass:75"));
	USkeletalMeshComponent* M = GetMesh();
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> Manny(kManny);
	static ConstructorHelpers::FClassFinder<UAnimInstance> Abp(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed"));
	if (Manny.Succeeded()) M->SetSkeletalMeshAsset(Manny.Object);
	if (Abp.Succeeded()) { M->SetAnimationMode(EAnimationMode::AnimationBlueprint); M->SetAnimInstanceClass(Abp.Class); }
	M->SetRelativeLocationAndRotation(FVector(0, 0, -90.0f), FRotator(0, -90.0f, 0));
	M->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	M->bEnableUpdateRateOptimizations = true;
	M->SetCachedMaxDrawDistance(15000.0f);
	UCharacterMovementComponent* CM = GetCharacterMovement();
	CM->bRunPhysicsWithNoController = true;    // no AI controller: the state machine below steers with AddMovementInput
	CM->bOrientRotationToMovement = true;
	CM->RotationRate = FRotator(0, 540.0f, 0);
	CM->MaxWalkSpeed = 160.0f;
	bUseControllerRotationYaw = false;
	Combat = CreateDefaultSubobject<UMXCombatComponent>(TEXT("Combat"));
}

void AMXNpcCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (Combat)
	{
		Combat->OnHit.AddDynamic(this, &AMXNpcCharacter::HandleHit);
		Combat->OnAttack.AddDynamic(this, &AMXNpcCharacter::HandleAttack);
	}
}

void AMXNpcCharacter::Activate(EMXNpcRole InRole, const FVector& Where, float YawDeg, int32 Seed, const FLinearColor& Tint, bool bQuinn)
{
	FRandomStream R(Seed);
	NpcRole = InRole;
	bActive = true;
	Anger = 0.0f; HitsTaken = 0; HitsLanded = 0; CalmT = 99.0f; AttackCd = 0.0f; ModeT = 0.0f; BumpCd = 0.0f; bTaunted = false;
	Temper = InRole == EMXNpcRole::Officer ? 1.0f : R.FRandRange(0.1f, 1.0f);
	Mode = InRole == EMXNpcRole::Officer ? EMXNpcMode::Officer : EMXNpcMode::Idle;
	Target = nullptr; TargetFrame = nullptr; TargetRider = nullptr; BikeSwings = 0;
	Home = Where; HomeYaw = YawDeg; Goal = Where;
	const UMXWorldLifeSubsystem* Life = UMXWorldLifeSubsystem::Get(GetWorld());
	USkeletalMesh* OfficerMesh = (InRole == EMXNpcRole::Officer && Life && Life->bOfficerModel) ? LoadObject<USkeletalMesh>(nullptr, kOfficer) : nullptr;
	USkeletalMesh* SM = OfficerMesh ? OfficerMesh : LoadObject<USkeletalMesh>(nullptr, bQuinn ? kQuinn : kManny);
	if (SM && GetMesh()->GetSkeletalMeshAsset() != SM)
	{
		GetMesh()->EmptyOverrideMaterials();    // the mannequin's tint override must not land on the officer's slot 0
		GetMesh()->SetSkeletalMeshAsset(SM);
		Paint = nullptr;
	}
	if (!OfficerMesh)
	{
		if (!Paint) Paint = GetMesh()->CreateDynamicMaterialInstance(0);
		if (Paint) Paint->SetVectorParameterValue(TEXT("Paint Tint"), Tint);
	}
	if (Combat) { Combat->Revive(); Combat->bInvulnerable = false; }
	SetActorHiddenInGame(false);
	SetActorEnableCollision(true);
	SetActorTickEnabled(true);
	GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	GetCharacterMovement()->MaxWalkSpeed = InRole == EMXNpcRole::Officer ? 520.0f : 160.0f;
	TeleportTo(Where + FVector(0, 0, 92.0f), FRotator(0, YawDeg, 0), false, true);
}

void AMXNpcCharacter::Deactivate()
{
	bActive = false;
	Target = nullptr;
	SetActorHiddenInGame(true);
	SetActorEnableCollision(false);
	SetActorTickEnabled(false);
	GetCharacterMovement()->StopMovementImmediately();
	SetActorLocation(FVector(0, 0, -100000.0f));
}

bool AMXNpcCharacter::IsBusy() const
{
	return Mode == EMXNpcMode::Angry || Mode == EMXNpcMode::Flee || (Combat && Combat->State != EMXCombatState::Idle) || CalmT < 3.0f;
}

void AMXNpcCharacter::SetWalkGoal(const FVector& InGoal, float SpeedCmS)
{
	Goal = InGoal; GoalSpeed = SpeedCmS;
	if (Mode == EMXNpcMode::Idle || Mode == EMXNpcMode::Walk || Mode == EMXNpcMode::Watch || Mode == EMXNpcMode::Return) Mode = EMXNpcMode::Walk;
}

void AMXNpcCharacter::MakeAngryAt(AActor* Who, float Amount)
{
	if (NpcRole == EMXNpcRole::Officer) { Target = Who; return; }
	Anger += Amount * (0.4f + Temper);
	CalmT = 0.0f;
	Target = Who;
	if (Anger >= kFightAt && Temper > 0.3f)
	{
		if (Mode != EMXNpcMode::Angry && !bTaunted && Combat && Combat->CanAct() && Who && FVector::Dist2D(Who->GetActorLocation(), GetActorLocation()) > 180.0f)
		{
			Face(Who->GetActorLocation(), 1.0f);
			Combat->Taunt();
			bTaunted = true;
		}
		Mode = EMXNpcMode::Angry;
	}
	else Mode = EMXNpcMode::Flee;
	ModeT = 0.0f;
}

void AMXNpcCharacter::HandleHit(const FMXHit& Hit)
{
	HitsTaken++;
	AActor* By = Hit.Instigator;
	if (!By || By == this) return;
	MakeAngryAt(By, Hit.Kind == EMXHitKind::Vehicle ? 0.8f : (Hit.Kind == EMXHitKind::Grab ? 0.5f : 0.4f + Hit.Damage / 40.0f));
	// a crime when the player (or what the player drives) did it: the police hear about it if they see it or a witness is near
	if (UMXWorldLifeSubsystem* L = UMXWorldLifeSubsystem::Get(GetWorld()))
	{
		APlayerController* PC = GetWorld()->GetFirstPlayerController();
		if (PC && (By == PC->GetPawn() || By->GetOwner() == PC->GetPawn()))
			L->ReportCrime(GetActorLocation(), NpcRole == EMXNpcRole::Officer ? 0.9f : 0.5f, NpcRole == EMXNpcRole::Officer ? TEXT("assault_officer") : TEXT("assault"));
	}
}

void AMXNpcCharacter::HandleAttack(EMXAttack Kind)
{
	HitsLanded++;
}

void AMXNpcCharacter::Face(const FVector& To, float Dt)
{
	const float Want = (To - GetActorLocation()).Rotation().Yaw;
	SetActorRotation(FRotator(0, FMath::FixedTurn(GetActorRotation().Yaw, Want, 360.0f * Dt), 0));
}

void AMXNpcCharacter::Steer(const FVector& To, float SpeedCmS, float Dt)
{
	GetCharacterMovement()->MaxWalkSpeed = SpeedCmS;
	const FVector D = (To - GetActorLocation()) * FVector(1, 1, 0);
	if (D.SizeSquared() > 400.0f) AddMovementInput(D.GetSafeNormal(), 1.0f);
}

void AMXNpcCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bActive || !Combat) return;
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	ModeT += Dt; CalmT += Dt;
	AttackCd = FMath::Max(0.0f, AttackCd - Dt);
	BumpCd = FMath::Max(0.0f, BumpCd - Dt);
	if (Combat->IsDown() || Combat->State == EMXCombatState::Held) return;
	AActor* T = Target.Get();
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	APawn* Player = PC ? PC->GetPawn() : nullptr;
	const FVector P = GetActorLocation();

	// bumped by the player on foot (walking into someone): a shove back and a little anger
	if (Player && BumpCd <= 0.0f && NpcRole == EMXNpcRole::Civilian && Player->IsA<ACharacter>())
	{
		const float D = FVector::Dist2D(Player->GetActorLocation(), P);
		if (D < 75.0f && Player->GetVelocity().Size2D() > 250.0f)
		{
			BumpCd = 2.0f;
			MakeAngryAt(Player, 0.25f);
			Face(Player->GetActorLocation(), 1.0f);
		}
	}

	switch (Mode)
	{
	case EMXNpcMode::Officer:
		if (T)
		{
			// a crashed bike: swing at its frame from the side away from the rider (the batons land on the motorcycle)
			const USceneComponent* Fr = TargetFrame.Get();
			const FVector Aim = Fr ? Fr->GetComponentLocation() : T->GetActorLocation();
			FVector Stand = Aim;
			if (Fr)
			{
				const USceneComponent* Rd = TargetRider.Get();
				FVector Away = Rd ? (Aim - Rd->GetComponentLocation()).GetSafeNormal2D() : FVector::ZeroVector;
				if (Away.IsNearlyZero()) Away = (P - Aim).GetSafeNormal2D();
				// 120 cm off the frame (the baton's 140 cm reaches it), the rider ~2 m away: out of the swing's 185 cm hit test;
				// a second officer stands 40 deg round so they do not share a spot
				Stand = Aim + Away.RotateAngleAxis((GetUniqueID() & 1) ? 40.0f : -40.0f, FVector::UpVector) * 120.0f;
			}
			const float Reach = Fr ? 70.0f : 130.0f;
			const float D = FVector::Dist2D(Stand, P);
			if (D > 130.0f && D < 400.0f && !bTaunted && Combat->CanAct()) { Face(Aim, 1.0f); Combat->Taunt(); bTaunted = true; AttackCd = 1.0f; }
			if (D > Reach) Steer(Stand, 520.0f, Dt);
			else
			{
				Face(Aim, Dt);
				if (AttackCd <= 0.0f && Combat->CanAct()) { Combat->Attack(EMXAttack::Baton); AttackCd = 1.1f; if (Fr) BikeSwings++; }
			}
		}
		break;
	case EMXNpcMode::Angry:
		if (!T || FVector::Dist2D(T->GetActorLocation(), P) > kChaseGiveUpCm || CalmT > kCalmAfterS)
		{
			Mode = EMXNpcMode::Return; Anger = 0.0f; Target = nullptr; break;
		}
		{
			const float D = FVector::Dist2D(T->GetActorLocation(), P);
			if (D > 110.0f) Steer(T->GetActorLocation(), 380.0f, Dt);
			else
			{
				Face(T->GetActorLocation(), Dt);
				if (AttackCd <= 0.0f && Combat->CanAct())
				{
					Combat->Attack(FMath::FRand() < 0.25f ? EMXAttack::Kick : EMXAttack::Punch);
					AttackCd = FMath::FRandRange(0.8f, 1.6f);
				}
			}
		}
		break;
	case EMXNpcMode::Flee:
		if (!T || CalmT > kCalmAfterS || FVector::Dist2D(T->GetActorLocation(), P) > 3000.0f) { Mode = EMXNpcMode::Return; Target = nullptr; break; }
		Steer(P + (P - T->GetActorLocation()).GetSafeNormal2D() * 500.0f, 420.0f, Dt);
		break;
	case EMXNpcMode::Return:
		if (FVector::Dist2D(Home, P) < 80.0f) { Mode = EMXNpcMode::Idle; break; }
		Steer(Home, 140.0f, Dt);
		break;
	case EMXNpcMode::Walk:
		if (FVector::Dist2D(Goal, P) < 60.0f) { Mode = EMXNpcMode::Idle; break; }
		Steer(Goal, GoalSpeed, Dt);
		break;
	case EMXNpcMode::Idle:
	case EMXNpcMode::Watch:
	default:
		// watch a passing bike / the player close by, else face home
		if (Player && FVector::Dist2D(Player->GetActorLocation(), P) < 1500.0f) { Face(Player->GetActorLocation(), Dt); Mode = EMXNpcMode::Watch; }
		else { Mode = EMXNpcMode::Idle; SetActorRotation(FRotator(0, FMath::FixedTurn(GetActorRotation().Yaw, HomeYaw, 120.0f * Dt), 0)); }
		break;
	}
}
