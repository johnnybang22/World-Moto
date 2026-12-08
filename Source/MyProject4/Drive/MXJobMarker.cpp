// MXJobMarker.cpp - see the header.
#include "MXJobMarker.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"
#include "Rendering/DrawElements.h"
#include "Fonts/SlateFontInfo.h"
#include "Styling/CoreStyle.h"
#include "Math/RotationMatrix.h"

namespace
{
constexpr float BeamRadiusCm = 330.0f;
float Pulse(float TimeS, float Hz) { return 0.5f + 0.5f * FMath::Sin(TimeS * Hz * 2.0f * PI); }
}

AMXJobMarker::AMXJobMarker()
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = false;   // client-local: only the job's own player has one
	SetCanBeDamaged(false);
	USceneComponent* R = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(R);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Plane(TEXT("/Engine/BasicShapes/Plane.Plane"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cyl(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	auto Setup = [&](UStaticMeshComponent* C, UStaticMesh* M)
	{
		C->SetupAttachment(R);
		C->SetStaticMesh(M);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(false);
		C->SetCanEverAffectNavigation(false);
		C->bNeverDistanceCull = true;          // the column is the far marker: never cull it by distance
		C->bAffectDynamicIndirectLighting = false;
		C->bVisibleInReflectionCaptures = false;
		C->bVisibleInRayTracing = false;
	};
	Ring = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Ring"));
	Beam = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Beam"));
	Setup(Ring, Plane.Succeeded() ? Plane.Object : nullptr);
	Setup(Beam, Cyl.Succeeded() ? Cyl.Object : nullptr);
}

void AMXJobMarker::SetTarget(const FVector& P, const FLinearColor& Color, float RadiusCm)
{
	Place = P;
	Tint = Color;
	Radius = RadiusCm;
	bGrounded = false;
	SetActorLocation(P + FVector(0, 0, 20.0f));
	if (!RingMat)
		if (UMaterialInterface* Mr = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Drive/Materials/M_Drive_GlowRing.M_Drive_GlowRing"))) RingMat = UMaterialInstanceDynamic::Create(Mr, this);
	if (!BeamMat)
		if (UMaterialInterface* Mb = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Drive/Materials/M_Drive_GlowBeam.M_Drive_GlowBeam"))) BeamMat = UMaterialInstanceDynamic::Create(Mb, this);
	if (RingMat) Ring->SetMaterial(0, RingMat);
	if (BeamMat) Beam->SetMaterial(0, BeamMat);
	// the column: 300 m tall, its base on the ground; the disc: a 100 cm plane scaled to the ring's diameter (+ the rim)
	Beam->SetRelativeScale3D(FVector(BeamRadiusCm * 2.0f / 100.0f, BeamRadiusCm * 2.0f / 100.0f, BeamHeight / 100.0f));
	Beam->SetRelativeLocation(FVector(0, 0, BeamHeight * 0.5f));
	if (BeamMat) BeamMat->SetScalarParameterValue(TEXT("Height"), BeamHeight);
	Refresh(1e6f, false, 0.0f);
}

void AMXJobMarker::Refresh(float DistCm, bool bInside, float TimeS)
{
	// approach 0 (far) .. 1 (at the centre) over the last 60 m
	const float A = FMath::Clamp((6000.0f - DistCm) / 6000.0f, 0.0f, 1.0f);
	const float Hz = bInside ? 4.0f : 0.8f + 2.4f * A;
	const float Pl = Pulse(TimeS, Hz);
	// the ring starts wide (the far read) and contracts to the hand-over radius as you arrive; the pulse breathes it
	const float Rs = Radius * (1.0f + 0.30f * (1.0f - A) + 0.05f * Pl);
	Ring->SetRelativeScale3D(FVector(Rs * 2.0f / 100.0f, Rs * 2.0f / 100.0f, 1.0f));
	FLinearColor C = Tint;
	if (bInside) C = FMath::Lerp(Tint, FLinearColor(1.0f, 1.0f, 1.0f), 0.65f);
	if (RingMat)
	{
		RingMat->SetVectorParameterValue(TEXT("Color"), C);
		RingMat->SetScalarParameterValue(TEXT("Intensity"), (5.0f + 3.0f * Pl) * (bInside ? 1.5f : 1.0f));
		RingMat->SetScalarParameterValue(TEXT("RingRadius"), 0.45f);
	}
	if (BeamMat)
	{
		BeamMat->SetVectorParameterValue(TEXT("Color"), C);
		BeamMat->SetScalarParameterValue(TEXT("Intensity"), FMath::Lerp(5.0f, 1.1f, A) * (0.85f + 0.15f * Pl));   // dimmer up close: do not blind the camera
	}
}

// five rays through the streamed ground: the disc sits on it (tilted to the slope, 20 cm above the highest hit)
void AMXJobMarker::TryGround(float DistCm)
{
	UWorld* W = GetWorld();
	if (!W || bGrounded || DistCm < 3000.0f || DistCm > 60000.0f) return;
	const float Off = FMath::Min(Radius * 0.6f, 800.0f);
	const FVector Dir[5] = { FVector(0, 0, 0), FVector(Off, 0, 0), FVector(-Off, 0, 0), FVector(0, Off, 0), FVector(0, -Off, 0) };
	float Z[5]; bool bHit[5];
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXJobMarker), false, this);
	for (int32 I = 0; I < 5; I++)
	{
		FHitResult H;
		const FVector S = Place + Dir[I] + FVector(0, 0, 2500.0f);
		bHit[I] = W->LineTraceSingleByChannel(H, S, S - FVector(0, 0, 6500.0f), ECC_Visibility, Q);
		Z[I] = bHit[I] ? float(H.ImpactPoint.Z) : Place.Z;
	}
	if (!bHit[0] || FMath::Abs(Z[0] - Place.Z) > 200.0f) return;   // not streamed in yet, or a roof / bridge: keep the data's height (it is measured on the ground)
	float Top = Z[0];
	for (int32 I = 1; I < 5; I++) { if (!bHit[I] || FMath::Abs(Z[I] - Z[0]) > 200.0f) Z[I] = Z[0]; Top = FMath::Max(Top, Z[I]); }
	const FVector Tx(2.0f * Off, 0.0f, Z[1] - Z[2]), Ty(0.0f, 2.0f * Off, Z[3] - Z[4]);
	const FVector N = FVector::CrossProduct(Tx, Ty).GetSafeNormal();
	SetActorLocation(FVector(Place.X, Place.Y, Top + 20.0f));
	Ring->SetWorldRotation(FRotationMatrix::MakeFromZX(N.Z > 0.5f ? N : FVector::UpVector, FVector::ForwardVector).Rotator());
	bGrounded = true;
}

// ---- the off-screen arrow ---------------------------------------------------------------------------------------------------------------------
void SMXJobArrow::Construct(const FArguments& InArgs)
{
	Data = InArgs._Data;
	SetVisibility(EVisibility::HitTestInvisible);
}

int32 SMXJobArrow::OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool) const
{
	if (!Data.IsValid() || !Data->bShow) return Layer;
	const FVector2f P = Data->Pos;
	const FVector2f D(FMath::Cos(Data->Angle), FMath::Sin(Data->Angle));
	const FVector2f Pn(-D.Y, D.X);
	const FLinearColor C = Data->Color;
	// a bold chevron-arrow (outline in black first, then the colour on top)
	auto Draw = [&](const FLinearColor& Col, float Th, int32 L)
	{
		TArray<FVector2f> Head;
		Head.Add(P - D * 22.0f + Pn * 20.0f);
		Head.Add(P + D * 26.0f);
		Head.Add(P - D * 22.0f - Pn * 20.0f);
		FSlateDrawElement::MakeLines(Out, L, G.ToPaintGeometry(), Head, ESlateDrawEffect::None, Col, true, Th);
		TArray<FVector2f> Tail;
		Tail.Add(P - D * 30.0f);
		Tail.Add(P + D * 6.0f);
		FSlateDrawElement::MakeLines(Out, L, G.ToPaintGeometry(), Tail, ESlateDrawEffect::None, Col, true, Th);
	};
	Draw(FLinearColor(0, 0, 0, 0.75f), 11.0f, Layer);
	Draw(C, 6.0f, Layer + 1);
	// the label, pulled toward the screen's inside
	const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Bold", 16);
	const FVector2f Size = G.GetLocalSize();
	FVector2f T = P - D * 60.0f - FVector2f(140.0f, 10.0f);
	T.X = FMath::Clamp(T.X, 8.0f, FMath::Max(8.0f, Size.X - 330.0f));
	T.Y = FMath::Clamp(T.Y, 8.0f, FMath::Max(8.0f, Size.Y - 30.0f));
	FSlateDrawElement::MakeText(Out, Layer + 1, G.ToPaintGeometry(FVector2f(320.0f, 24.0f), FSlateLayoutTransform(T + FVector2f(2.0f, 2.0f))), Data->Label, Font, ESlateDrawEffect::None, FLinearColor(0, 0, 0, 0.85f));
	FSlateDrawElement::MakeText(Out, Layer + 2, G.ToPaintGeometry(FVector2f(320.0f, 24.0f), FSlateLayoutTransform(T)), Data->Label, Font, ESlateDrawEffect::None, C);
	return Layer + 3;
}
