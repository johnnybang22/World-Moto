// MXJobMarker.h - the glowing pick-up / drop-off ring of a delivery job (DRIVE, 2026-11-12; Johnny's play-test: "the delivery areas didnt seem obvious.
// make big glowing circle like crazy taxy but 2026 graphics").
//
// A flat emissive ring + soft filled disc on the ground (M_Drive_GlowRing) and a tall soft light column (M_Drive_GlowBeam), both unlit additive so
// they read in full daylight and at night, with no shadow and no lights: two static meshes, two dynamic material instances. It is a CLIENT-LOCAL
// actor (not replicated): only the player whose job it is has one, so nobody else sees your rings. Far away only the column shows; the ring
// contracts to the hand-over radius and pulses faster as you arrive, and turns white-hot when you are inside it (slow down to hand over).
// UMXDeliveryJobs owns one marker + one off-screen arrow (SMXJobArrow, a HUD overlay that points at the target when it is not on screen).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Widgets/SLeafWidget.h"
#include "MXJobMarker.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXJobMarker : public AActor
{
	GENERATED_BODY()

public:
	AMXJobMarker();

	// where, what colour, the hand-over radius (cm)
	void SetTarget(const FVector& P, const FLinearColor& Color, float RadiusCm);
	// every frame: the player's distance (cm) to the centre and whether the hand-over would happen (inside the radius)
	void Refresh(float DistCm, bool bInside, float TimeS);
	// sits the disc on the real ground once it is streamed in (one trace per second while the player is 30 m - 600 m away)
	void TryGround(float DistCm);
	bool IsGrounded() const { return bGrounded; }

	UPROPERTY(VisibleAnywhere, Category="MXJobs") UStaticMeshComponent* Ring;
	UPROPERTY(VisibleAnywhere, Category="MXJobs") UStaticMeshComponent* Beam;
	UPROPERTY(Transient) UMaterialInstanceDynamic* RingMat = nullptr;
	UPROPERTY(Transient) UMaterialInstanceDynamic* BeamMat = nullptr;

private:
	FVector Place = FVector::ZeroVector;
	FLinearColor Tint = FLinearColor(1.0f, 0.55f, 0.08f);
	float Radius = 1100.0f, BeamHeight = 30000.0f;
	bool bGrounded = false;
};

// what the off-screen arrow draws (filled by UMXDeliveryJobs every frame)
struct FMXJobArrowData
{
	bool bShow = false;
	FVector2f Pos = FVector2f::ZeroVector;   // on the screen's edge, in viewport pixels
	float Angle = 0.0f;                      // radians, the arrow points along (cos, sin) in screen space (y down)
	FString Label;                           // "Pick up: brake pads at X  420 m"
	FLinearColor Color = FLinearColor::White;
};

class SMXJobArrow : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SMXJobArrow) {}
		SLATE_ARGUMENT(TSharedPtr<FMXJobArrowData>, Data)
	SLATE_END_ARGS()
	void Construct(const FArguments& InArgs);
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                      int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(100.0, 100.0); }
private:
	TSharedPtr<FMXJobArrowData> Data;
};
