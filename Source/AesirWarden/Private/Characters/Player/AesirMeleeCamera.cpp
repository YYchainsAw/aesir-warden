// Copyright (c) 2026 YYchainsAw. All rights reserved.
#include "Characters/Player/AesirMeleeCamera.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Camera/CameraTypes.h"
#include "Combat/AesirTargetingComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "HAL/IConsoleManager.h"

FVector AesirMeleeCamera::Resolve(const UWorld& World, const FVector& Pivot, const FVector& Desired,
	const FCollisionQueryParams& Query, ECollisionChannel Channel, float Radius,
	const FVector& Cached, float DeltaTime)
{
	const auto Probe = FCollisionShape::MakeSphere(Radius);
	auto Sweep = [&](const FVector& Eye, FHitResult& Hit)
	{
		return World.SweepSingleByChannel(Hit, Pivot, Eye, FQuat::Identity, Channel, Probe, Query);
	};
	// Slide along the impact plane instead of collapsing the shoulder into
	// the player's back. A second plane handles a corner or low ceiling.
	auto Constrain = [&](FVector Eye)
	{
		FHitResult Hit;
		for (int32 I = 0; I < 2; ++I)
		{
			if (!Sweep(Eye, Hit)) return Eye;
			if (Hit.bStartPenetrating) return Pivot;
			Eye = Slide(Eye, Hit.Location, Hit.Normal);
		}
		return Sweep(Eye, Hit) ? Hit.Location : Eye;
	};
	const FVector Safe = Constrain(Desired);
	if (Cached.IsNearlyZero(.5)) return Safe;

	// Contract immediately, release gradually. The interpolated position
	// must be swept again, since it may lie behind a different obstruction.
	const FVector Return = FMath::Lerp(Desired + Cached, Safe, 1. - FMath::Exp(-9.f * DeltaTime));
	return Return.Equals(Safe, .5) ? Safe : Constrain(Return);
}

void AAesirPlayerCharacter::FrameMeleeCamera(float DeltaTime, FMinimalViewInfo& View)
{
	const auto* PC = Cast<APlayerController>(GetController());
	const auto* Boom = GetCameraBoom();
	if (!PC || !PC->IsLocalController() || PC->GetViewTarget() != this || IsGASDead() ||
		IsCameraGuideActive() || GreetingBlend > 0.f || !Boom || !Boom->bDoCollisionTest || !GetWorld())
	{
		CameraShoulderBlend = CameraFocusDepth = 0.f;
		CameraWallOffset = FVector::ZeroVector;
		return;
	}

	const auto* Target = TargetingComponent ? TargetingComponent->GetCurrentTarget() : nullptr;
	const float Gap = Target ? FVector::Dist2D(GetActorLocation(), Target->GetActorLocation()) : 0.f;
	static const auto* Motion = IConsoleManager::Get().FindConsoleVariable(TEXT("aesir.Combat.ImpactShake"));
	const float Scale = Motion ? FMath::Clamp(Motion->GetFloat(), 0.f, 1.f) : 1.f;
	const float Shoulder = Target ? AesirMeleeCamera::Shoulder(Gap, ChargeFocus, Scale) : 0.f;
	CameraShoulderBlend = FMath::Lerp(CameraShoulderBlend, Shoulder, 1.f - FMath::Exp(-8.f * DeltaTime));
	if (CameraShoulderBlend < .001f) CameraShoulderBlend = 0.f;
	if (Target) CameraFocusDepth = FMath::Min(140.f, Gap * .52f);
	if (!Target && CameraShoulderBlend == 0.f)
	{
		CameraWallOffset = FVector::ZeroVector;
		return;
	}

	const FVector Pivot = GetActorLocation() + FVector::UpVector * 36.;
	const FVector Base = Boom->IsCollisionFixApplied() ? Boom->GetUnfixedCameraPosition() : View.Location;
	const FRotator Yaw(0., View.Rotation.Yaw, 0.);
	const FVector Desired = Base + Yaw.RotateVector(FVector(0., 215., 64.)) * CameraShoulderBlend;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirMeleeCamera), false, this);
	if (Target) Query.AddIgnoredActor(Target);
	// The arena cap overhangs the collision wall by 11 cm and rises 18 cm above it.
	const float Radius = FMath::Max(32.f, Boom->ProbeSize);
	const FVector Eye = AesirMeleeCamera::Resolve(*GetWorld(), Pivot, Desired, Query, Boom->ProbeChannel,
		Radius, Yaw.RotateVector(CameraWallOffset), DeltaTime);
	CameraWallOffset = Yaw.UnrotateVector(Eye - Desired);

	// Reframe around the point on the original optical axis between both
	// fighters. This retains manual pitch input and never changes attack aim.
	const double Depth = FVector::Distance(Base, Pivot) + CameraFocusDepth;
	const FVector Aim = Base + View.Rotation.Vector() * Depth;
	const float Weight = Target ? 1.f : FMath::SmoothStep(0.f, .35f, CameraShoulderBlend);
	View.Location = Weight >= 1.f ? Eye : AesirMeleeCamera::Resolve(*GetWorld(), Pivot,
		FMath::Lerp(View.Location, Eye, Weight), Query, Boom->ProbeChannel, Boom->ProbeSize, FVector::ZeroVector, DeltaTime);
	View.Rotation = FQuat::Slerp(View.Rotation.Quaternion(), (Aim - Eye).Rotation().Quaternion(), Weight).Rotator();
}
