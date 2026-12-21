#pragma once

#include "CoreMinimal.h"

namespace AesirVictory
{
	constexpr float FallTime = 1.45f;
	constexpr float ReactionTime = 1.25f;
	constexpr float FOV = 51.f;

	inline bool InArena(const FVector& A, const FVector& B)
	{
		return FMath::Abs(A.Z - B.Z) < 280. && FVector::DistSquared2D(A, B) < FMath::Square(3000.);
	}

	inline FVector Eye(const FVector& Focus, const FVector& Forward, double Angle)
	{
		return Focus + Forward.RotateAngleAxis(Angle, FVector::UpVector) * 216. + FVector(0, 0, 16);
	}

	inline FRotator Aim(const FVector& Focus, const FVector& Eye, double Angle)
	{
		// Leave the middle of the frame clear for the victory dialogue.
		FRotator Rotation = (Focus - Eye).Rotation();
		Rotation.Yaw += Angle < 0. ? -15. : 15.;
		return Rotation;
	}
}
