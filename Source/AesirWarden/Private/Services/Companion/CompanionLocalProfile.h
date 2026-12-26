// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"

namespace CompanionLocalProfile
{
	// Per OS user, shared by PIE and standalone. Never stores a bearer or a run.
	FString Path();
	FString Load(const FString& Filename, const FString& ServiceUrl, const FString& GameId, FString* PlayerId = nullptr);
	bool Store(const FString& Filename, const FString& ServiceUrl, const FString& GameId, const FString& SaveId, const FString& PlayerId = FString());
}
