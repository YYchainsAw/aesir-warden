// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Components/Button.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "HAL/IConsoleManager.h"
#include "InputKeyEventArgs.h"
#include "Kismet/GameplayStatics.h"
#include "UI/AesirMainMenuWidget.h"
#include "UI/AesirPauseMenuWidget.h"
#include "UI/AesirSettingsMenuWidget.h"
#include "UnrealClient.h"

namespace AesirPauseSmoke
{
enum class EStep { Start, Explore, Pause, Settings, Inspect, Back, Resume, Boss, Continue, Reopen, Return, Travel };

static void SendEscape()
{
	auto& Slate = FSlateApplication::Get();
	const FKeyEvent Key(EKeys::Escape, FModifierKeysState(), 0, false, 0, 0);
	Slate.ProcessKeyDownEvent(Key);
	Slate.ProcessKeyUpEvent(Key);
}

static void Run(UWorld* InitialWorld)
{
	if (!InitialWorld || InitialWorld->WorldType != EWorldType::Game || !InitialWorld->GetGameInstance()) return;
	TWeakObjectPtr<UGameInstance> Instance = InitialWorld->GetGameInstance();
	TWeakObjectPtr<UWorld> Original = InitialWorld;
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
		[Instance, Original, Step = EStep::Start, Started = FPlatformTime::Seconds(), Frozen = 0., ReadyAt = 0.](float) mutable
	{
		auto Finish = [Step](const TCHAR* Error = nullptr)
		{
			if (Error)
			{
				UE_LOG(LogAesirWarden, Error, TEXT("PAUSE_SMOKE_FAIL step=%d %s"), int32(Step), Error);
			}
			else
			{
				UE_LOG(LogAesirWarden, Display, TEXT("PAUSE_SMOKE_PASS exploration settings resume boss return"));
			}
			FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
			return false;
		};
		if (!Instance.IsValid() || FPlatformTime::Seconds() - Started > 90.) return Finish(TEXT("Timeout"));
		UWorld* World = Instance->GetWorld();
		if (!World || (Step == EStep::Travel && World == Original.Get())) return true;
		auto* PC = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
		auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		TActorIterator<AAesirLevelFlowDirector> It(World);
		if (!PC || !Mode || !It) return true;
		auto* Flow = *It;
		auto Page = [World](UClass* Class) -> UUserWidget*
		{
			TArray<UUserWidget*> Found;
			UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World, Found, Class, true);
			return Found.Num() == 1 && Found[0]->IsVisible() ? Found[0] : nullptr;
		};
		auto* Pause = Page(UAesirPauseMenuWidget::StaticClass());
		auto Click = [Pause](FName Name)
		{
			auto* Button = Pause ? Cast<UButton>(Pause->GetWidgetFromName(Name)) : nullptr;
			if (!Button || !Button->GetIsEnabled()) return false;
			Button->OnClicked.Broadcast();
			return true;
		};
		auto Open = [PC]()
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::Escape, IE_Pressed, 1.f));
		};
		const bool bPaused = UGameplayStatics::IsGamePaused(World);
		if (Step == EStep::Start || Step == EStep::Travel)
		{
			if (Flow->GetFlowState() != EAesirLevelFlowState::MainMenu || !Page(UAesirMainMenuWidget::StaticClass())) return true;
			if (Step == EStep::Travel) return !bPaused && !Pause && !PC->IsPauseMenuOpen() ? Finish() : Finish(TEXT("Pause leaked across travel"));
			if (Flow->RequestStartGame()) Step = EStep::Explore;
			return true;
		}
		if (Step == EStep::Explore)
		{
			if (Flow->GetFlowState() == EAesirLevelFlowState::OpeningCinematic) Flow->SkipOpeningCinematic();
			if (Flow->GetFlowState() != EAesirLevelFlowState::Exploration || PC->IsMoveInputIgnored()) return true;
			if (!ReadyAt) ReadyAt = FPlatformTime::Seconds() + 1.5;
			if (FPlatformTime::Seconds() < ReadyAt) return true;
			Open();
			Step = EStep::Pause;
			return true;
		}
		if (Step == EStep::Pause || Step == EStep::Return || Step == EStep::Continue)
		{
			if (!Pause || !bPaused || !PC->IsPauseMenuOpen() || !PC->bShowMouseCursor || !PC->IsMoveInputIgnored())
				return Finish(TEXT("Escape failed to pause"));
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::Escape, IE_Released, 0.f));
			if (Step == EStep::Return)
			{
				if (FParse::Param(FCommandLine::Get(), TEXT("AesirPauseQuit")))
				{
					UE_LOG(LogAesirWarden, Display, TEXT("PAUSE_SMOKE_QUIT"));
					return Click(TEXT("Btn_Quit")) ? true : Finish(TEXT("Missing quit"));
				}
				Step = EStep::Travel;
				return Click(TEXT("Btn_ReturnToMenu")) ? true : Finish(TEXT("Missing return"));
			}
			Frozen = World->GetTimeSeconds();
			if (Step == EStep::Continue)
			{
				Step = EStep::Reopen;
				return Click(TEXT("Btn_Resume")) ? true : Finish(TEXT("Missing resume"));
			}
			FScreenshotRequest::RequestScreenshot(TEXT("PauseMenu"), true, false);
			Step = EStep::Settings;
			return true;
		}
		if (Step == EStep::Settings || Step == EStep::Inspect || Step == EStep::Back || Step == EStep::Resume)
		{
			if (!bPaused || World->GetTimeSeconds() != Frozen) return Finish(TEXT("Clock advanced while paused"));
			if (Step == EStep::Settings)
			{
				Step = EStep::Inspect;
				return Click(TEXT("Btn_Settings")) ? true : Finish(TEXT("Missing settings"));
			}
			if (Step == EStep::Inspect)
			{
				UUserWidget* Settings = Page(UAesirSettingsMenuWidget::StaticClass());
				if (Pause || !Settings || !Settings->GetWidgetFromName(TEXT("Btn_Apply")) ||
					!Settings->GetWidgetFromName(TEXT("Btn_Back"))) return Finish(TEXT("Missing settings controls"));
				UE_LOG(LogAesirWarden, Display, TEXT("PAUSE_SMOKE_SETTINGS %s"), *Settings->GetClass()->GetName());
				FScreenshotRequest::RequestScreenshot(TEXT("PauseSettings"), true, false);
				Step = EStep::Back;
				return true;
			}
			if (Step == EStep::Back)
			{
				SendEscape();
				Step = EStep::Resume;
				return true;
			}
			if (!Pause || Page(UAesirSettingsMenuWidget::StaticClass())) return Finish(TEXT("Expected pause after settings"));
			SendEscape();
			Step = EStep::Boss;
			return true;
		}
		if (Pause || PC->IsPauseMenuOpen() || PC->bShowMouseCursor || bPaused || PC->IsMoveInputIgnored() || PC->IsLookInputIgnored())
			return Finish(TEXT("Gameplay input not restored"));
		if (World->GetTimeSeconds() <= Frozen) return true;
		if (Step == EStep::Boss)
		{
			if (!Flow->BeginBossCombat(Mode->GetMatchBoss())) return Finish(TEXT("Failed to start boss"));
			Step = EStep::Continue;
		}
		else Step = EStep::Return;
		Open();
		return true;
	}), .35f);
}

static FAutoConsoleCommandWithWorld Command(TEXT("Aesir.Pause.Smoke"),
	TEXT("Verify pause from exploration through boss combat and menu travel."), FConsoleCommandWithWorldDelegate::CreateStatic(&Run));
}
#endif
