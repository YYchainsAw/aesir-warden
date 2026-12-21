// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"

namespace AesirBossReveal
{
	// Fractions of Kwang's Recall, independent of playback speed.
	constexpr float HorizontalFOV = 65.f;
	constexpr float Draw = .135f;
	constexpr float Strike = .434f;
	constexpr float Hold = .49f;
	constexpr float TailRate = 3.4f;

	inline bool Crossed(float Previous, float Current, float Cue)
	{
		return Previous < Cue && Current >= Cue;
	}

	struct FShot
	{
		FVector Offset;
		float AimHeight;
		float Light;
	};

	inline FShot Sample(float Time, float Motion)
	{
		const float Lift = FMath::SmoothStep(.175f, .414f, Time);
		const float Pull = FMath::SmoothStep(Strike, .84f, Time);
		const float Windup = FMath::SmoothStep(0.f, .195f, Time);
		const float Arc = FMath::SmoothStep(0.f, .64f, Time);
		const float Flash = FMath::SmoothStep(.411f, Strike, Time) * (1.f - FMath::SmoothStep(Strike, .505f, Time));
		const float Fade = 1.f - FMath::SmoothStep(.53f, .82f, Time);
		const FVector Dynamic(465.f - 88.f * Windup + 428.f * Lift + 53.f * Pull,
			-161.f + 278.f * Arc, 37.f - 82.f * Windup + 43.f * Pull);
		return { FMath::Lerp(FVector(842., 0., 10.), Dynamic, Motion),
			FMath::Lerp(169.f, 12.f + 176.f * Lift - 30.f * Pull, Motion),
			(95.f + 565.f * Lift + 2850.f * Flash) * Fade };
	}
}
