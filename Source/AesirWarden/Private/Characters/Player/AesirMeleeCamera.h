// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "CollisionQueryParams.h"
#include "Engine/EngineTypes.h"

class UWorld;

namespace AesirMeleeCamera
{
	// Shoulder offset is applied to the final view. Control rotation still
	// follows the duel axis, including when the sword fills the foreground.
	inline float Shoulder(float Gap, float Charge, float Motion)
	{
		return (1.f - FMath::SmoothStep(145.f, 460.f, Gap)) * (1.f - Charge) * Motion;
	}

	inline FVector Slide(const FVector& Desired, const FVector& Contact, const FVector& Normal)
	{
		return Contact + FVector::VectorPlaneProject(Desired - Contact, Normal) + Normal * 2.;
	}

	FVector Resolve(const UWorld& World, const FVector& Pivot, const FVector& Desired,
		const FCollisionQueryParams& Query, ECollisionChannel Channel, float Radius,
		const FVector& Cached, float DeltaTime);
}
