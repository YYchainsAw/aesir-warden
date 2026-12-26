// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Parse.h"

struct FAesirBossLaunchPolicy
{
	bool bManaged;
	bool bUseRL;

	static FAesirBossLaunchPolicy Resolve(const TCHAR* Args, bool bManagedDefault, bool bBlueprintRL = false)
	{
		FString Policy;
		FParse::Value(Args, TEXT("AesirBossPolicy="), Policy);
		Policy.TrimStartAndEndInline();
		if (Policy.Equals(TEXT("BT"), ESearchCase::IgnoreCase) ||
			Policy.Equals(TEXT("BehaviorTree"), ESearchCase::IgnoreCase))
			return {false, false};

		FString ServiceUrl;
		const bool bExternal = FParse::Value(Args, TEXT("AesirBossServiceUrl="), ServiceUrl);
		const bool bManaged = FParse::Param(Args, TEXT("AesirBossManaged")) || (bManagedDefault && !bExternal);
		const bool bExplicitRL = Policy.Equals(TEXT("RL"), ESearchCase::IgnoreCase) ||
			Policy.Equals(TEXT("ReinforcementLearning"), ESearchCase::IgnoreCase);
		return {bManaged, bManaged || bExplicitRL || bBlueprintRL};
	}
};
