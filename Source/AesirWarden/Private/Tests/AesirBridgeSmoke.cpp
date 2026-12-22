// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirHealthComponent.h"
#include "Camera/CameraActor.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Components/Button.h"
#include "Components/CapsuleComponent.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "UI/AesirCombatResultWidget.h"
#include "UObject/Package.h"

namespace AesirBridgeSmoke
{
struct FRun
{
	enum class EStep { Start, Stream, Follow, Talk, Close, Resume, Fall, Retry };
	EStep Step = EStep::Start;
	TWeakObjectPtr<UGameInstance> Game;
	TWeakObjectPtr<UWorld> Initial;
	TWeakObjectPtr<UWorldPartitionStreamingSourceComponent> Source;
	double Deadline = FPlatformTime::Seconds() + 320.;
	double TalkAt = 0.;
	double StartedFollow = 0.;
	FVector LastAlice = FVector::ZeroVector;

	bool Finish(const TCHAR* Failure = nullptr) const
	{
		if (Failure)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("BRIDGE_SMOKE_FAIL: step=%d %s"), int32(Step), Failure);
		}
		else
		{
			UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_SMOKE_PASS: catch_up=1 fall=1 checkpoint=1"));
		}
		FPlatformMisc::RequestExitWithStatus(false, Failure ? 1 : 0);
		return false;
	}

	// Find an empty shaft alongside the bridge and let gravity cross the lethal plane.
	static bool StartFall(ACharacter& Player)
	{
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(AesirBridgeSmoke), false, &Player);
		for (double X : {10200., 9400., 11100., 12000.})
		for (double Y : {3650., 1050., 4300., 350.})
		{
			const FVector Start(X, Y, 1450.);
			if (Player.GetWorld()->SweepTestByChannel(Start, FVector(X, Y, 250.), FQuat::Identity,
				ECC_Pawn, Player.GetCapsuleComponent()->GetCollisionShape(), Params)) continue;
			if (!Player.TeleportTo(Start, Player.GetActorRotation())) continue;
			Player.GetCharacterMovement()->StopMovementImmediately();
			Player.GetCharacterMovement()->SetMovementMode(MOVE_Falling);
			return true;
		}
		return false;
	}

	bool Tick()
	{
		if (FPlatformTime::Seconds() > Deadline) return Finish(TEXT("timeout"));
		UWorld* World = Game.IsValid() ? Game->GetWorld() : nullptr;
		if (!World || !World->HasBegunPlay() || (Step == EStep::Retry && World == Initial.Get())) return true;
		auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		auto* PC = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
		auto* Player = PC ? Cast<ACharacter>(PC->GetPawn()) : nullptr;
		TActorIterator<AAesirLevelFlowDirector> Flow(World);
		TActorIterator<AAesirCombatTutorial> Lesson(World);
		if (!Mode || !PC || !Player || !Flow || !Lesson) return true;
		const auto Phase = Flow->GetFlowState();
		if (Phase == EAesirLevelFlowState::Uninitialized) return true;
		const auto* Health = Player->FindComponentByClass<UAesirHealthComponent>();
		if (!Health) return Finish(TEXT("no player health"));
		if (Step == EStep::Retry)
		{
			const FVector Position = Player->GetActorLocation();
			if (Phase != EAesirLevelFlowState::Exploration || !Lesson->IsComplete() || PC->IsMoveInputIgnored() ||
				Health->IsDead() || Mode->GetMatchResult() != EAesirMatchResult::None ||
				FVector::Dist(Position, FVector(7390,405,2640)) > 170.)
				return Finish(TEXT("retry did not restore control and completed lesson at the bridge"));
			return Finish();
		}
		if (Step == EStep::Fall)
		{
			if (Mode->GetMatchResult() == EAesirMatchResult::None) return true;
			if (!Health->IsDead() || !Mode->CanRetryBridge() || Mode->CanRetryBoss() || Mode->CanRetryTutorial() ||
				Player->GetActorLocation().Z > 600.) return Finish(TEXT("wrong death or retry type"));
			auto* Widget = PC->GetCombatResultWidget();
			if (!Widget || !Widget->IsInViewport()) return true;
			auto* Retry = Cast<UButton>(Widget->GetWidgetFromName(TEXT("BTN_Restart")));
			if (!Retry || !Retry->IsVisible() || !Retry->GetIsEnabled()) return Finish(TEXT("retry unavailable"));
			Step = EStep::Retry;
			Retry->OnClicked.Broadcast();
			return true;
		}
		if (Step == EStep::Start)
		{
			if (Phase == EAesirLevelFlowState::MainMenu) { Flow->RequestStartGame(); return true; }
			if (Phase == EAesirLevelFlowState::OpeningCinematic) { Flow->SkipOpeningCinematic(); return true; }
			if (Phase != EAesirLevelFlowState::Exploration || Health->IsDead()) return Finish(TEXT("campfire unsafe"));
			auto* Stream = NewObject<UWorldPartitionStreamingSourceComponent>(*Lesson, NAME_None, RF_Transient);
			Stream->RegisterComponent();
			Stream->EnableStreamingSource();
			Source = Stream;
			Step = EStep::Stream;
			return true;
		}
		AAesirCompanionCharacter* Alice = nullptr;
		for (TActorIterator<AAesirCompanionCharacter> It(World); It; ++It)
			if (It->GetCompanionId() == TEXT("companion.alice")) { Alice = *It; break; }
		if (!Alice || Phase != EAesirLevelFlowState::Exploration || Health->IsDead())
			return Finish(TEXT("lost living exploration party"));
		if (Step == EStep::Stream)
		{
			if (!Source.IsValid() || !Source->IsStreamingCompleted() || !Lesson->IsReadyForRetry()) return true;
			Lesson->RestoreCompletedLesson();
			LastAlice = Alice->GetActorLocation();
			if (!AesirEncounter::MoveToBridge(*Player) || FVector::Dist(Player->GetActorLocation(), LastAlice) < 5000.)
				return Finish(TEXT("could not stage separation at bridge"));
			Step = EStep::Follow;
			StartedFollow = World->GetTimeSeconds();
			return true;
		}
		const double Age = World->GetTimeSeconds() - StartedFollow;
		const FVector Here = Alice->GetActorLocation();
		const FVector Offset = Here - Player->GetActorLocation();
		if (Step == EStep::Talk)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::E, IE_Released, 0));
			Step = EStep::Close;
			return true;
		}
		if (Step == EStep::Close)
		{
			if (Age - TalkAt < 1.6) return true;
			const auto* Camera = Cast<ACameraActor>(PC->GetViewTarget());
			if (!PC->IsCompanionChatOpen() || !PC->IsMoveInputIgnored() || !Camera ||
				FVector::DotProduct(Camera->GetActorForwardVector(), (Here + FVector(0,0,56) - Camera->GetActorLocation()).GetSafeNormal()) < .92)
				return Finish(TEXT("nearby E did not frame Alice and open the chat"));
			FScreenshotRequest::RequestScreenshot(TEXT("ChatNearAlice"), true, false);
			Step = EStep::Resume;
			return true;
		}
		if (Step == EStep::Resume)
		{
			if (Age - TalkAt < 1.95) return true;
			if (PC->IsCompanionChatOpen()) { PC->CloseCompanionChat(); return true; }
			if (Age - TalkAt < 2.55) return true;
			if (PC->GetViewTarget() != Player || PC->IsMoveInputIgnored() || PC->IsLookInputIgnored())
				return Finish(TEXT("chat did not restore camera and controls"));
			UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_CHAT_PASS: near=1 camera=1 controls=1"));
			if (!StartFall(*Player)) return Finish(TEXT("no clear fall beside bridge"));
			Step = EStep::Fall;
			return true;
		}
		if (FVector::Dist(Here, LastAlice) < 1500.)
		{
			LastAlice = Here;
			return Age < 10. ? true : Finish(TEXT("no catch-up teleport"));
		}
		UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_SMOKE_FOLLOW: age=%.2f offset=%s"), Age, *Offset.ToCompactString());
		if (Age < 1.95 || FMath::Abs(Offset.Size2D()-300.) > 70. || FMath::Abs(Offset.Z) > 180. ||
			FVector::DotProduct(Player->GetActorForwardVector(), Offset.GetSafeNormal2D()) > -.5)
			return Finish(TEXT("unexpected catch-up timing or landing"));
		if (FParse::Param(FCommandLine::Get(), TEXT("AesirChatProbe")))
		{
			TalkAt = Age;
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::E, IE_Pressed, 1.f));
			Step = EStep::Talk;
			return true;
		}
		if (!StartFall(*Player)) return Finish(TEXT("no clear fall beside bridge"));
		Step = EStep::Fall;
		return true;
	}
};

FAutoConsoleCommandWithWorld Command(TEXT("Aesir.Bridge.Smoke"),
	TEXT("Run in standalone Main to verify Alice catch-up, physical bridge death and retry. Exits when done."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main"))
		{
			UE_LOG(LogAesirWarden, Error, TEXT("BRIDGE_SMOKE_FAIL: requires /Game/Main -game"));
			if (!GIsEditor) FPlatformMisc::RequestExitWithStatus(false, 1);
			return;
		}
		auto Run = MakeShared<FRun>();
		Run->Initial = World;
		Run->Game = World->GetGameInstance();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Run](float) { return Run->Tick(); }));
	}));
}
#endif
