// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AesirBossArenaPlatform.generated.h"

/** Stone deck and guard walls above the Chamber of Doom. The actor origin is at deck level. */
UCLASS(meta = (DisplayName = "Aesir Boss Arena Platform"))
class AESIRWARDEN_API AAesirBossArenaPlatform : public AActor
{
	GENERATED_BODY()

public:
	AAesirBossArenaPlatform();
};
