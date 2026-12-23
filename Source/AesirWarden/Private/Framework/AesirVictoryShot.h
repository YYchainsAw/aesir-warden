#pragma once

#include "CoreMinimal.h"

namespace AesirVictory
{
	constexpr float FallTime = 1.45f;
	constexpr float FadeDuration = .44f;
	constexpr float FadeAt = .89f;
	constexpr float SlowAt = .86f;
	constexpr float ExecutionReach = 175.f;
	constexpr float ShotTimeout = 8.f;

	// Normalized time in the 2.4 s sword lift. Contact is at 7/60 and the
	// blade pulls free between 42/60 and 46/60. The camera uses this same clock.
	inline float PlayRate(float Position)
	{
		if (Position >= SlowAt) return .1f;
		if ((Position >= .075f && Position < .18f) || (Position >= .685f && Position < .775f)) return 1.f;
		return .5f;
	}

	inline bool InArena(const FVector& A, const FVector& B)
	{
		return FMath::Abs(A.Z - B.Z) < 280. && FVector::DistSquared2D(A, B) < FMath::Square(3000.);
	}
}
