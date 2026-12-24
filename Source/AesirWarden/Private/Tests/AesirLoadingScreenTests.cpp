// Copyright (c) 2026 YYchainsaw. All rights reserved.

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "UI/AesirLoadingScreenSubsystem.h"
#include "AesirWarden.h"
#include "Abilities/AesirAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "MoviePlayer.h"
#include "UnrealClient.h"

namespace AesirLoadingTests
{
FAutoConsoleCommandWithWorld Probe(TEXT("Aesir.Loading.Smoke"),
	TEXT("Capture the loading overlay and repeat travel in a standalone Entry world."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game ||
			World->GetOutermost()->GetName() != TEXT("/Engine/Maps/Entry")) return;

		TWeakObjectPtr<UGameInstance> Instance = World->GetGameInstance();
		TWeakObjectPtr<UWorld> Previous = World;
		const double Started = FPlatformTime::Seconds();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
			[Instance, Previous, Started, Step = 0, Count = 0, Deadline = 0.](float) mutable
		{
			const double Now = FPlatformTime::Seconds();
			if (!Instance.IsValid() || Now - Started > 75.)
			{
				UE_LOG(LogAesirWarden, Error, TEXT("LOADING_SMOKE_FAIL timeout step=%d"), Step);
				FPlatformMisc::RequestExitWithStatus(false, 1);
				return false;
			}
			UWorld* Current = Instance->GetWorld();
			if (!Current || !Current->HasBegunPlay() || Now < Deadline) return true;
			auto* Screen = Instance->GetSubsystem<UAesirLoadingScreenSubsystem>();
			if (!Screen) return true;
			auto* Mode = Current->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
			if (!Mode) return true;
			switch (Step)
			{
			case 0:
			{
				APawn* Hero = UGameplayStatics::GetPlayerPawn(Current, 0);
				if (!Hero || !Mode->IsMatchPlayer(Hero)) return true;
				auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Hero);
				if (!ASC) return true;
				ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 0.f);
				Step = 1;
				break;
			}
			case 1:
				if (Mode->GetMatchResult() != EAesirMatchResult::Defeat) return true;
				// Hold only the first overlay for a screenshot. Later actions must install their own.
				if (Count != 0) { Step = 3; break; }
				Screen->BeginReload();
				Step = 2;
				Deadline = Now + .35;
				break;
			case 2:
				FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("AesirLoading%d.png"), Count), true, false);
				Step = 3;
				Deadline = Now + .38;
				break;
			case 3:
				if (FScreenshotRequest::IsScreenshotRequested()) return true;
				Previous = Current;
				Step = 4;
				if (!(Count == 0 ? Mode->RequestRetryMatch() :
					Count == 1 ? Mode->RequestRestartFromBeginning() : Mode->RequestReturnToMenu()) || !Screen->IsShowing())
				{
					UE_LOG(LogAesirWarden, Error, TEXT("LOADING_SMOKE_FAIL action=%d rejected"), Count);
					FPlatformMisc::RequestExitWithStatus(false, 1);
					return false;
				}
				break;
			case 4:
				if (Current == Previous.Get() || Screen->IsShowing() ||
					(GetMoviePlayer() && GetMoviePlayer()->IsMovieCurrentlyPlaying())) return true;
				if (Mode->GetMatchResult() != EAesirMatchResult::None ||
					Current->URL.Op.Contains(TEXT("AesirRetry=1")) != (Count < 2))
				{
					UE_LOG(LogAesirWarden, Error, TEXT("LOADING_SMOKE_FAIL action=%d wrong destination"), Count);
					FPlatformMisc::RequestExitWithStatus(false, 1);
					return false;
				}
				if (++Count == 3)
				{
					UE_LOG(LogAesirWarden, Display, TEXT("LOADING_SMOKE_PASS retry=1 restart=1 menu=1 overlay=0"));
					FPlatformMisc::RequestExitWithStatus(false, 0);
					return false;
				}
				Step = 0;
				break;
			}
			return true;
		}));
	}));
}
#endif
