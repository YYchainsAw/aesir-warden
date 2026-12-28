// Copyright (c) 2026 YYchainsAw. All rights reserved. Third-party assets belong to their respective owners.


#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirBossDropGate.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "AesirWarden.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Combat/AesirHealthComponent.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "UI/AesirMainMenuWidget.h"
#include "WorldPartition/WorldPartitionSubsystem.h"

AAesirLevelFlowDirector::AAesirLevelFlowDirector()
{
	PrimaryActorTick.bCanEverTick = false;
	MainMenuWidgetClass = UAesirMainMenuWidget::StaticClass();
	StartupStreamingSource = CreateDefaultSubobject<UWorldPartitionStreamingSourceComponent>(TEXT("StartupStreamingSource"));
	StartupStreamingSource->Priority = EStreamingSourcePriority::High;
#if WITH_EDITOR
	SetIsSpatiallyLoaded(false);
#endif
}

void AAesirLevelFlowDirector::BeginPlay()
{
	Super::BeginPlay();

	// The local single-player level must have one camera/input owner.
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It)
	{
		if (*It != this && It->bOwnsLevelFlow)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("Level flow: duplicate director %s; %s already owns the flow."),
				*GetName(), *It->GetName());
			StartupStreamingSource->DisableStreamingSource();
			return;
		}
	}
	bOwnsLevelFlow = true;

	if (!IsValid(MenuCamera) || !MainMenuWidgetClass)
	{
		UE_LOG(LogAesirWarden, Error, TEXT("Level flow: configure MenuCamera and MainMenuWidgetClass on %s."), *GetName());
		return;
	}
	if (IsValid(OpeningSequenceActor) && OpeningSequenceActor->PlaybackSettings.bAutoPlay)
	{
		UE_LOG(LogAesirWarden, Error, TEXT("Level flow: disable Auto Play on the opening Sequence actor before starting the level."));
		return;
	}

	InitializationStartedAt = GetWorld()->GetTimeSeconds();
	// The first game tick may already contain movement and mouse deltas. Only
	// widget creation needs to wait for possession and Blueprint BeginPlay.
	if (APlayerController* Local = UGameplayStatics::GetPlayerController(this, 0); Local && Local->IsLocalController())
	{
		PlayerControllerRef = Local;
		PlayerPawnRef = Local->GetPawn();
		AcquireInputLocks();
		Local->FlushPressedKeys();
	}
	// Initialize on a later frame, after GameMode's spawn/possession and Blueprint BeginPlay work.
	GetWorldTimerManager().SetTimer(InitializationTimerHandle, this,
		&AAesirLevelFlowDirector::TryInitializeFlow, 0.1f, true);
}

void AAesirLevelFlowDirector::TryInitializeFlow()
{
	if (!RefreshPlayerReferences())
	{
		if (GetWorld()->GetTimeSeconds() - InitializationStartedAt >= InitializationTimeout)
		{
			GetWorldTimerManager().ClearTimer(InitializationTimerHandle);
			ReleaseInputLocks();
			UE_LOG(LogAesirWarden, Error, TEXT("Level flow: initialization timed out waiting for local player 0 and its pawn."));
		}
		return;
	}

	GetWorldTimerManager().ClearTimer(InitializationTimerHandle);
	MainMenuRef = CreateWidget<UUserWidget>(PlayerControllerRef.Get(), MainMenuWidgetClass);
	if (!IsValid(MainMenuRef))
	{
		ReleaseInputLocks();
		UE_LOG(LogAesirWarden, Error, TEXT("Level flow: failed to create main menu widget."));
		return;
	}

	bInitialized = true;
	if (auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>())
	{
		Mode->RegisterMatchPlayer(PlayerPawnRef.Get());
		if (IsValid(PrimaryMatchBoss)) Mode->RegisterMatchBoss(PrimaryMatchBoss);
	}
	if (UAesirMainMenuWidget* Menu = Cast<UAesirMainMenuWidget>(MainMenuRef))
	{
		Menu->OnStartRequested.AddUniqueDynamic(this, &AAesirLevelFlowDirector::HandleStartRequested);
		Menu->OnQuitRequested.AddUniqueDynamic(this, &AAesirLevelFlowDirector::HandleQuitRequested);
	}
	OnMainMenuCreated(MainMenuRef.Get());
	if (IsActorBeingDestroyed())
	{
		return;
	}
	const auto* Mode = GetWorld()->GetAuthGameMode<AGameModeBase>();
	if (!Mode || UGameplayStatics::ParseOption(Mode->OptionsString, TEXT("AesirRetry")) != TEXT("1"))
	{
		EnterMainMenu();
		return;
	}

	bRetryPending = true;
	PrepareRetryCheckpoint(Mode->OptionsString);
	InitializationStartedAt = GetWorld()->GetTimeSeconds();
	AcquireInputLocks();
	PlayerControllerRef->SetInputMode(FInputModeUIOnly());
	PlayerControllerRef->FlushPressedKeys();
	PlayerControllerRef->SetShowMouseCursor(false);
	GetWorldTimerManager().SetTimer(RetryStreamingTimerHandle, this, &ThisClass::TryCompleteRetry, 0.1f, true);
	TryCompleteRetry();
}

void AAesirLevelFlowDirector::PrepareRetryCheckpoint(const FString& Options)
{
	// Both checkpoint actors are non-spatial and have stable names in the authored map.
	const FName GateName(*UGameplayStatics::ParseOption(Options, TEXT("AesirRetryGate")));
	const FName LessonName(*UGameplayStatics::ParseOption(Options, TEXT("AesirRetryLesson")));
	if (!GateName.IsNone())
	{
		for (TActorIterator<AAesirBossDropGate> It(GetWorld()); It; ++It)
		{
			if (It->GetFName() != GateName) continue;
			RetryGate = *It;
			return;
		}
	}
	else if (!LessonName.IsNone())
	{
		for (TActorIterator<AAesirCombatTutorial> It(GetWorld()); It; ++It)
		{
			if (It->GetFName() != LessonName) continue;
			RetryLesson = *It;
			if (GetWorld()->GetWorldPartition())
			{
				auto* Source = NewObject<UWorldPartitionStreamingSourceComponent>(*It, NAME_None, RF_Transient);
				Source->Priority = EStreamingSourcePriority::High;
				Source->RegisterComponent();
				Source->EnableStreamingSource();
				RetryLessonSource = Source;
			}
			return;
		}
	}
	else
	{
		return;
	}
	UE_LOG(LogAesirWarden, Warning, TEXT("Level flow: retry checkpoint missing, using campfire."));
}

void AAesirLevelFlowDirector::ReleaseRetryCheckpoint()
{
	if (UWorldPartitionStreamingSourceComponent* Source = RetryLessonSource.Get())
	{
		Source->DisableStreamingSource();
		Source->DestroyComponent();
	}
	RetryLessonSource.Reset();
	RetryLesson.Reset();
	RetryGate.Reset();
}

void AAesirLevelFlowDirector::TryCompleteRetry()
{
	if (!bRetryPending || CurrentState != EAesirLevelFlowState::Uninitialized || IsActorBeingDestroyed())
	{
		GetWorldTimerManager().ClearTimer(RetryStreamingTimerHandle);
		return;
	}
	HideGameplayHUD();
	const double Elapsed = GetWorld()->GetTimeSeconds() - InitializationStartedAt;
	if ((RetryGate.IsValid() && !RetryGate->IsRetryReady()) ||
		(RetryLesson.IsValid() && !RetryLesson->IsReadyForRetry()) ||
		(RetryLessonSource.IsValid() && !RetryLessonSource->IsStreamingCompleted()))
	{
		if (Elapsed < FMath::Min(10.0f, GameplayStreamingTimeout)) return;
		ReleaseRetryCheckpoint();
		UE_LOG(LogAesirWarden, Warning, TEXT("Level flow: retry checkpoint not ready, using campfire."));
	}
	if (EnterExploration())
	{
		ACharacter* Player = Cast<ACharacter>(PlayerPawnRef.Get());
		bool bRestored = false;
		if (Player && RetryGate.IsValid())
		{
			bRestored = RetryGate->BeginTransfer(*this, *PlayerControllerRef, *Player, true);
		}
		else if (Player && RetryLesson.IsValid() &&
			UGameplayStatics::ParseOption(GetWorld()->GetAuthGameMode()->OptionsString, TEXT("AesirBridge")) == TEXT("1"))
		{
			// The tutorial exit blocker intersects the bridge landing trace on a fresh map.
			RetryLesson->RestoreCompletedLesson();
			bRestored = AesirEncounter::MoveToBridge(*Player) || AesirEncounter::MoveToMarker(*Player, *RetryLesson.Get());
			if (bRestored)
			{
				PlayerControllerRef->SetControlRotation(Player->GetActorRotation());
				UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_RETRY: %s"), *Player->GetActorLocation().ToCompactString());
			}
		}
		else if (Player && RetryLesson.IsValid() && AesirEncounter::MoveToMarker(*Player, *RetryLesson.Get()))
		{
			PlayerControllerRef->SetControlRotation(RetryLesson->GetActorRotation());
			bRestored = true;
			UE_LOG(LogAesirWarden, Display, TEXT("Level flow: retry restored gameplay at the tutorial."));
		}
		ReleaseRetryCheckpoint();
		if (bRestored)
		{
			if (const auto* Mode = GetWorld()->GetAuthGameMode<AGameModeBase>())
			{
				for (TActorIterator<AAesirCompanionAIController> It(GetWorld()); It; ++It)
					It->RestoreDiscoveryCheckpoint(Mode->OptionsString);
			}
		}
		else
		{
			UE_LOG(LogAesirWarden, Display, TEXT("Level flow: retry restored gameplay at the level start."));
		}
		return;
	}
	if (GetWorld()->GetTimeSeconds() - InitializationStartedAt >= GameplayStreamingTimeout)
	{
		bRetryPending = false;
		ReleaseRetryCheckpoint();
		GetWorldTimerManager().ClearTimer(RetryStreamingTimerHandle);
		OpeningFailureStatus = NSLOCTEXT("AesirMenu", "RetryStreamingTimedOut", "重试准备超时，请从菜单重新开始");
		UE_LOG(LogAesirWarden, Warning, TEXT("Level flow: retry could not restore gameplay; presenting the start menu."));
		EnterMainMenu();
	}
}

bool AAesirLevelFlowDirector::RefreshPlayerReferences()
{
	APlayerController* Controller = UGameplayStatics::GetPlayerController(this, 0);
	if (!IsValid(Controller) || !Controller->IsLocalController() || !IsValid(Controller->GetPawn()))
	{
		return false;
	}
	PlayerControllerRef = Controller;
	PlayerPawnRef = Controller->GetPawn();
	return true;
}

bool AAesirLevelFlowDirector::EnterMainMenu()
{
	// Returning from combat will require a full level reset, rather than reusing stale combat state.
	if (!bInitialized || !bOwnsLevelFlow || bRetryPending || CurrentState != EAesirLevelFlowState::Uninitialized ||
		!RefreshPlayerReferences() || !IsValid(MenuCamera) || !IsValid(MainMenuRef))
	{
		return false;
	}

	PresentMainMenu();
	return true;
}

void AAesirLevelFlowDirector::PresentMainMenu()
{
	bMenuFocusInitialized = false;
	AcquireInputLocks();
	PlayerControllerRef->SetViewTargetWithBlend(MenuCamera.Get(), 0.0f);
	MainMenuRef->AddToViewport(MainMenuZOrder);
	MainMenuRef->SetIsFocusable(true);

	FInputModeUIOnly InputMode;
	InputMode.SetWidgetToFocus(MainMenuRef->TakeWidget());
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	PlayerControllerRef->SetInputMode(InputMode);
	PlayerControllerRef->FlushPressedKeys();
	PlayerControllerRef->SetShowMouseCursor(true);
	PrepareMainMenuPresentation();
	SetFlowState(EAesirLevelFlowState::MainMenu);
	GetWorldTimerManager().SetTimer(MenuStreamingTimerHandle, this,
		&AAesirLevelFlowDirector::RefreshMenuStreamingState, 0.1f, true);
	RefreshMenuStreamingState();
}

bool AAesirLevelFlowDirector::IsStartupStreamingReady() const
{
	if (!GetWorld() || !GetWorld()->GetWorldPartition())
	{
		return true;
	}
	const UWorldPartitionSubsystem* Partition = GetWorld()->GetSubsystem<UWorldPartitionSubsystem>();
	return Partition && StartupStreamingSource->IsStreamingCompleted() && Partition->IsStreamingCompleted();
}

void AAesirLevelFlowDirector::RefreshMenuStreamingState()
{
	if (CurrentState == EAesirLevelFlowState::MainMenu || CurrentState == EAesirLevelFlowState::OpeningCinematic)
	{
		HideGameplayHUD();
	}
	if (CurrentState != EAesirLevelFlowState::MainMenu)
	{
		return;
	}
	const bool bWasReady = bStartupStreamingReady;
	bStartupStreamingReady = IsStartupStreamingReady();
	if (UAesirMainMenuWidget* Menu = Cast<UAesirMainMenuWidget>(MainMenuRef))
	{
		Menu->SetStartAvailability(bStartupStreamingReady,
			bStartupStreamingReady ? OpeningFailureStatus : NSLOCTEXT("AesirMenu", "PreparingStart", "正在准备营火与前路…"));
		if (bStartupStreamingReady != bWasReady || !bMenuFocusInitialized)
		{
			Menu->FocusDefaultAction();
			bMenuFocusInitialized = true;
		}
	}
	if (bRetryPending && bStartupStreamingReady)
	{
		bRetryPending = false;
		if (RequestStartGame()) SkipOpeningCinematic();
	}
}

void AAesirLevelFlowDirector::HideGameplayHUD()
{
	for (const TSubclassOf<UUserWidget>& HUDClass : GameplayHUDWidgetClasses)
	{
		if (!HUDClass)
		{
			continue;
		}
		TArray<UUserWidget*> Widgets;
		UWidgetBlueprintLibrary::GetAllWidgetsOfClass(this, Widgets, HUDClass, true);
		for (UUserWidget* Widget : Widgets)
		{
			if (IsValid(Widget) && Widget != MainMenuRef)
			{
				if (!HiddenGameplayHUD.Contains(Widget))
				{
					HiddenGameplayHUD.Add(Widget, Widget->GetVisibility());
				}
				Widget->SetVisibility(ESlateVisibility::Collapsed);
			}
		}
	}
}

void AAesirLevelFlowDirector::RestoreGameplayHUD()
{
	for (const auto& Entry : HiddenGameplayHUD)
	{
		if (UUserWidget* Widget = Entry.Key.Get())
		{
			Widget->SetVisibility(Entry.Value);
		}
	}
	HiddenGameplayHUD.Empty();
}

void AAesirLevelFlowDirector::HandleStartRequested()
{
	RequestStartGame();
}

void AAesirLevelFlowDirector::HandleQuitRequested()
{
	RequestQuitGame();
}

bool AAesirLevelFlowDirector::RequestQuitGame()
{
	if (CurrentState != EAesirLevelFlowState::MainMenu || !IsValid(PlayerControllerRef))
	{
		return false;
	}
	UKismetSystemLibrary::QuitGame(this, PlayerControllerRef.Get(), EQuitPreference::Quit, false);
	return true;
}

bool AAesirLevelFlowDirector::RequestStartGame()
{
	if (!bInitialized || CurrentState != EAesirLevelFlowState::MainMenu || !RefreshPlayerReferences())
	{
		return false;
	}

	bStartupStreamingReady = IsStartupStreamingReady();
	if (!bStartupStreamingReady)
	{
		return false;
	}
	bRetryPending = false;
	OpeningFailureStatus = FText::GetEmpty();
	MainMenuRef->RemoveFromParent();
	PlayerControllerRef->SetShowMouseCursor(false);
	// Keep UI-only routing throughout the opening: movement locks alone do not block GAS attack inputs.
	PlayerControllerRef->SetInputMode(FInputModeUIOnly());
	PlayerControllerRef->FlushPressedKeys();
	// Set the gate before notifying Blueprint listeners, which may call completion/skip synchronously.
	bOpeningPresentationPending = true;
	SetFlowState(EAesirLevelFlowState::OpeningCinematic);
	if (CurrentState != EAesirLevelFlowState::OpeningCinematic || bCameraHandoffStarted || IsActorBeingDestroyed())
	{
		return true;
	}

	if (!BeginOpeningPresentation())
	{
		CompleteOpeningPresentation();
	}
	return CurrentState != EAesirLevelFlowState::MainMenu;
}

void AAesirLevelFlowDirector::PrepareMainMenuPresentation()
{
}

bool AAesirLevelFlowDirector::BeginOpeningPresentation()
{
	return false;
}

void AAesirLevelFlowDirector::FinishOpeningPresentation(bool bSkipped)
{
}

bool AAesirLevelFlowDirector::TrySkipOpeningPresentation()
{
	return false;
}

bool AAesirLevelFlowDirector::IsGameplayCameraReady() const
{
	return true;
}

float AAesirLevelFlowDirector::GetGameplayCameraBlendTime() const
{
	return OpeningBlendTime;
}

void AAesirLevelFlowDirector::AbortOpeningPresentation(FText FailureStatus)
{
	if (!bInitialized || CurrentState != EAesirLevelFlowState::OpeningCinematic || IsActorBeingDestroyed())
	{
		return;
	}
	// Retire the gates before cleanup: montage/sequence callbacks can be synchronous.
	bOpeningPresentationPending = false;
	bCameraHandoffStarted = false;
	bWaitingForGameplayStreaming = false;
	GetWorldTimerManager().ClearTimer(CameraHandoffTimerHandle);
	UnbindOpeningSequence();
	if (IsValid(ActiveOpeningPlayer))
	{
		ActiveOpeningPlayer->Stop();
	}
	ActiveOpeningPlayer = nullptr;
	if (IsValid(PlayerControllerRef) && IsValid(MenuCamera))
	{
		PlayerControllerRef->SetViewTargetWithBlend(MenuCamera.Get(), 0.0f);
	}
	FinishOpeningPresentation(true);
	OpeningFailureStatus = MoveTemp(FailureStatus);
	InitializationStartedAt = GetWorld()->GetTimeSeconds();
	GetWorldTimerManager().SetTimer(InitializationTimerHandle, this,
		&AAesirLevelFlowDirector::RecoverMainMenuAfterOpeningFailure, 0.1f, true);
	RecoverMainMenuAfterOpeningFailure();
}

void AAesirLevelFlowDirector::RecoverMainMenuAfterOpeningFailure()
{
	if (IsActorBeingDestroyed() || CurrentState != EAesirLevelFlowState::OpeningCinematic)
	{
		GetWorldTimerManager().ClearTimer(InitializationTimerHandle);
		return;
	}
	if (RefreshPlayerReferences() && IsValid(MenuCamera) && IsValid(MainMenuRef))
	{
		GetWorldTimerManager().ClearTimer(InitializationTimerHandle);
		// Possession can change while an opening is being cancelled. Transfer only
		// our input counters and widget ownership to the controller we now possess.
		ReleaseInputLocks();
		MainMenuRef->SetOwningPlayer(PlayerControllerRef.Get());
		PresentMainMenu();
	}
	else if (GetWorld()->GetTimeSeconds() - InitializationStartedAt >= InitializationTimeout)
	{
		GetWorldTimerManager().ClearTimer(InitializationTimerHandle);
		UE_LOG(LogAesirWarden, Error, TEXT("Level flow: opening recovery timed out waiting for a possessed player; gameplay remains locked."));
	}
}

void AAesirLevelFlowDirector::CompleteOpeningPresentation()
{
	if (CurrentState != EAesirLevelFlowState::OpeningCinematic || !bOpeningPresentationPending || IsActorBeingDestroyed())
	{
		return;
	}
	bOpeningPresentationPending = false;
	FinishOpeningPresentation(false);
	PlayOpeningSequenceOrHandoff();
}

void AAesirLevelFlowDirector::PlayOpeningSequenceOrHandoff()
{
	if (IsValid(OpeningSequenceActor))
	{
		ActiveOpeningPlayer = OpeningSequenceActor->GetSequencePlayer();
		if (IsValid(ActiveOpeningPlayer) && ActiveOpeningPlayer->IsValid())
		{
			// This director owns input locks; the sequence must neither loop nor pause at its end.
			FMovieSceneSequencePlaybackSettings Settings = OpeningSequenceActor->PlaybackSettings;
			Settings.bAutoPlay = false;
			Settings.LoopCount.Value = 0;
			Settings.bPauseAtEnd = false;
			Settings.bDisableMovementInput = false;
			Settings.bDisableLookAtInput = false;
			Settings.bRandomStartTime = false;
			Settings.StartTime = 0.0f;
			Settings.PlayRate = 1.0f;
			ActiveOpeningPlayer->SetPlaybackSettings(Settings);
			// Changing playback settings alone does not rewind the existing sequence player.
			ActiveOpeningPlayer->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(
				ActiveOpeningPlayer->GetStartTime().Time, EUpdatePositionMethod::Jump));
			if (CurrentState != EAesirLevelFlowState::OpeningCinematic || bCameraHandoffStarted || IsActorBeingDestroyed())
			{
				return;
			}
			ActiveOpeningPlayer->OnFinished.AddUniqueDynamic(this, &AAesirLevelFlowDirector::HandleOpeningSequenceFinished);
			ActiveOpeningPlayer->OnStop.AddUniqueDynamic(this, &AAesirLevelFlowDirector::HandleOpeningSequenceFinished);
			ActiveOpeningPlayer->Play();
			return;
		}
		UE_LOG(LogAesirWarden, Warning, TEXT("Level flow: opening sequence has no initialized player; using camera blend."));
		ActiveOpeningPlayer = nullptr;
	}

	BeginGameplayCameraHandoff();
}

void AAesirLevelFlowDirector::HandleOpeningSequenceFinished()
{
	BeginGameplayCameraHandoff();
}

void AAesirLevelFlowDirector::ApplyGameplayStartMarker()
{
	if (bGameplayStartProcessed || GameplayStartMarker.IsNull())
	{
		return;
	}

	bGameplayStartProcessed = true;
	const AActor* Marker = GameplayStartMarker.Get();
	APawn* Pawn = PlayerPawnRef.Get();
	if (!IsValid(Marker) || !IsValid(Pawn))
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Level flow: gameplay start marker unavailable; preserving the placed spawn."));
		return;
	}

	FVector Position = Marker->GetActorLocation();
	const FRotator Facing(0.0, Marker->GetActorRotation().Yaw, 0.0);
	ACharacter* Character = Cast<ACharacter>(Pawn);
	if (Character)
	{
		const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
		const FCollisionShape Shape = FCollisionShape::MakeCapsule(
			Capsule->GetScaledCapsuleRadius(), FMath::Max(Capsule->GetScaledCapsuleRadius(), Capsule->GetScaledCapsuleHalfHeight() - 1.0f));
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirGameplayStart), false, Pawn);
		const FCollisionResponseParams Response(Capsule->GetCollisionResponseToChannels());
		const FVector MarkerPosition = Position;
		bool bHasClearance = false;
		// A marker placed on uneven stone may intersect the capsule by a few centimeters.
		for (const double Clearance : {0.0, 24.0, 48.0, 72.0})
		{
			Position = MarkerPosition + FVector(0.0, 0.0, Clearance);
			if (!GetWorld()->OverlapBlockingTestByChannel(Position, Facing.Quaternion(), Capsule->GetCollisionObjectType(), Shape, Query, Response))
			{
				bHasClearance = true;
				break;
			}
		}
		if (!bHasClearance)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Level flow: gameplay start marker %s is blocked; preserving the placed spawn."), *Marker->GetName());
			return;
		}
	}

	if (!Pawn->TeleportTo(Position, Facing))
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Level flow: could not place the player at %s; preserving the placed spawn."), *Marker->GetName());
		return;
	}
	if (Character)
	{
		UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
		Movement->StopMovementImmediately();
		Movement->SetMovementMode(MOVE_Walking);
	}
	PlayerControllerRef->SetControlRotation(Facing);
	UE_LOG(LogAesirWarden, Display, TEXT("Level flow: gameplay start marker applied at %s."), *Position.ToCompactString());
}

void AAesirLevelFlowDirector::BeginGameplayCameraHandoff()
{
	if (CurrentState != EAesirLevelFlowState::OpeningCinematic || bCameraHandoffStarted || bOpeningPresentationPending)
	{
		return;
	}
	if (!RefreshPlayerReferences())
	{
		AbortOpeningPresentation(NSLOCTEXT("AesirMenu", "OpeningLostPawn", "角色尚未就绪，请重新开始"));
		return;
	}

	bCameraHandoffStarted = true;
	UnbindOpeningSequence();
	if (IsStartupStreamingReady())
	{
		ApplyGameplayStartMarker();
	}
	const float BlendTime = FMath::Max(0.0f, GetGameplayCameraBlendTime());
	PlayerControllerRef->SetViewTargetWithBlend(PlayerPawnRef.Get(), BlendTime, VTBlend_Cubic, 0.0f, true);
	if (BlendTime <= 0.0f)
	{
		CompleteGameplayCameraHandoff();
	}
	else
	{
		GetWorldTimerManager().SetTimer(CameraHandoffTimerHandle, this,
			&AAesirLevelFlowDirector::CompleteGameplayCameraHandoff, BlendTime, false);
	}
}

void AAesirLevelFlowDirector::CompleteGameplayCameraHandoff()
{
	if (CurrentState != EAesirLevelFlowState::OpeningCinematic)
	{
		return;
	}
	if (IsStartupStreamingReady())
	{
		if (!EnterExploration())
		{
			AbortOpeningPresentation(NSLOCTEXT("AesirMenu", "OpeningHandoffFailed", "无法进入探索，请重新开始"));
		}
		return;
	}
	if (!bWaitingForGameplayStreaming)
	{
		bWaitingForGameplayStreaming = true;
		GameplayStreamingStartedAt = GetWorld()->GetTimeSeconds();
		GetWorldTimerManager().SetTimer(CameraHandoffTimerHandle, this,
			&AAesirLevelFlowDirector::CompleteGameplayCameraHandoff, 0.1f, true);
	}
	else if (GetWorld()->GetTimeSeconds() - GameplayStreamingStartedAt >= GameplayStreamingTimeout)
	{
		GetWorldTimerManager().ClearTimer(CameraHandoffTimerHandle);
		bWaitingForGameplayStreaming = false;
		bCameraHandoffStarted = false;
		UE_LOG(LogAesirWarden, Error, TEXT("Level flow: gameplay streaming timed out; returning to the menu with input locked."));
		PresentMainMenu();
	}
}

bool AAesirLevelFlowDirector::EnterExploration()
{
	const bool bRetryHandoff = bRetryPending && CurrentState == EAesirLevelFlowState::Uninitialized;
	if (!bInitialized || (!bRetryHandoff && CurrentState != EAesirLevelFlowState::OpeningCinematic) || bOpeningPresentationPending ||
		!IsGameplayCameraReady() || !RefreshPlayerReferences() || !IsStartupStreamingReady())
	{
		return false;
	}

	GetWorldTimerManager().ClearTimer(CameraHandoffTimerHandle);
	GetWorldTimerManager().ClearTimer(MenuStreamingTimerHandle);
	GetWorldTimerManager().ClearTimer(RetryStreamingTimerHandle);
	bRetryPending = false;
	RestoreGameplayHUD();
	UnbindOpeningSequence();
	if (IsValid(ActiveOpeningPlayer) && (ActiveOpeningPlayer->IsPlaying() || ActiveOpeningPlayer->IsPaused()))
	{
		ActiveOpeningPlayer->GoToEndAndStop();
	}
	ActiveOpeningPlayer = nullptr;
	ApplyGameplayStartMarker();
	// Explicitly establish the gameplay camera even when a Blueprint calls this entry directly.
	PlayerControllerRef->SetViewTargetWithBlend(PlayerPawnRef.Get(), 0.0f);
	ReleaseInputLocks();
	PlayerControllerRef->SetInputMode(FInputModeGameOnly());
	PlayerControllerRef->FlushPressedKeys();
	PlayerControllerRef->SetShowMouseCursor(false);
	if (bRetryHandoff && PlayerControllerRef->PlayerCameraManager)
	{
		PlayerControllerRef->PlayerCameraManager->StartCameraFade(1.0f, 0.0f, 0.25f, FLinearColor::Black, false, false);
	}
	StartupStreamingSource->DisableStreamingSource();
	bWaitingForGameplayStreaming = false;
	SetFlowState(EAesirLevelFlowState::Exploration);
	return true;
}

bool AAesirLevelFlowDirector::SkipOpeningCinematic()
{
	if (CurrentState != EAesirLevelFlowState::OpeningCinematic || bCameraHandoffStarted)
	{
		return false;
	}
	if (bOpeningPresentationPending && TrySkipOpeningPresentation())
	{
		return true;
	}
	bOpeningPresentationPending = false;
	FinishOpeningPresentation(true);
	if (IsValid(ActiveOpeningPlayer))
	{
		ActiveOpeningPlayer->GoToEndAndStop();
	}
	// Stop and natural completion may both arrive; the handoff guard allows one transition.
	BeginGameplayCameraHandoff();
	return true;
}

bool AAesirLevelFlowDirector::BeginBossIntro(AAesirBossDropGate& Gate)
{
	if (!bInitialized || CurrentState != EAesirLevelFlowState::Exploration || ActiveBossDropGate.IsValid() ||
		!RefreshPlayerReferences() || PlayerControllerRef->IsMoveInputIgnored())
	{
		return false;
	}

	ActiveBossDropGate = &Gate;
	AcquireInputLocks();
	HideGameplayHUD();
	PlayerControllerRef->SetInputMode(FInputModeUIOnly());
	PlayerControllerRef->FlushPressedKeys();
	SetFlowState(EAesirLevelFlowState::BossIntro);
	return CurrentState == EAesirLevelFlowState::BossIntro && !IsActorBeingDestroyed();
}

bool AAesirLevelFlowDirector::CompleteBossIntro(const AAesirBossDropGate& Gate, AActor* Boss)
{
	if (CurrentState != EAesirLevelFlowState::BossIntro || ActiveBossDropGate.Get() != &Gate ||
		!StartBossCombat(Boss))
	{
		return false;
	}

	EncounterGateName = Gate.GetFName();
	ActiveBossDropGate.Reset();
	RestoreBossIntroGameplay();
	return true;
}

void AAesirLevelFlowDirector::CancelBossIntro(const AAesirBossDropGate& Gate)
{
	if (CurrentState != EAesirLevelFlowState::BossIntro || ActiveBossDropGate.Get() != &Gate)
	{
		return;
	}
	ActiveBossDropGate.Reset();
	RestoreBossIntroGameplay();
	SetFlowState(EAesirLevelFlowState::Exploration);
}

void AAesirLevelFlowDirector::RestoreBossIntroGameplay()
{
	ReleaseInputLocks();
	RestoreGameplayHUD();
	if (IsValid(PlayerControllerRef))
	{
		PlayerControllerRef->SetInputMode(FInputModeGameOnly());
		PlayerControllerRef->FlushPressedKeys();
		PlayerControllerRef->SetShowMouseCursor(false);
	}
}

bool AAesirLevelFlowDirector::BeginBossCombat(AActor* PrimaryHostile)
{
	return CurrentState == EAesirLevelFlowState::Exploration && StartBossCombat(PrimaryHostile);
}

bool AAesirLevelFlowDirector::StartBossCombat(AActor* PrimaryHostile)
{
	const UAesirHealthComponent* Health = IsValid(PrimaryHostile)
		? PrimaryHostile->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	if (!bInitialized || !IsValid(Cast<AAesirEnemyCharacter>(PrimaryHostile)) || !IsValid(Health) ||
		Health->IsDead() || !GetGameInstance()) { return false; }
	auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (!Mode || Mode->GetMatchResult() != EAesirMatchResult::None || !Mode->RegisterMatchBoss(PrimaryHostile))
	{
		return false;
	}
	EncounterBoss = PrimaryHostile;
	PrimaryHostile->FindComponentByClass<UAesirHealthComponent>()->OnDeath.AddUniqueDynamic(
		this, &AAesirLevelFlowDirector::HandleEncounterBossDeath);
	SetFlowState(EAesirLevelFlowState::BossCombat);
	if (CurrentState == EAesirLevelFlowState::BossCombat && EncounterBoss.IsValid())
	{
		if (UCompanionCombatSubsystem* Combat = GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>())
		{
			Combat->BeginLocalBossEncounter(EncounterBoss.Get());
		}
		// Allow the already-started local fight to continue while a configured
		// companion finishes binding its run.
		GetWorldTimerManager().SetTimer(CompanionHandoffTimer, this,
			&AAesirLevelFlowDirector::TryBeginCompanionEncounter, 0.25f, true);
		TryBeginCompanionEncounter();
	}
	return CurrentState == EAesirLevelFlowState::BossCombat;
}

AActor* AAesirLevelFlowDirector::GetActiveEncounterBoss() const
{
	return CurrentState == EAesirLevelFlowState::BossCombat ? EncounterBoss.Get() : nullptr;
}

void AAesirLevelFlowDirector::TryBeginCompanionEncounter()
{
	AActor* Boss = EncounterBoss.Get();
	UGameInstance* Instance = GetGameInstance();
	if (CurrentState != EAesirLevelFlowState::BossCombat || !Boss || !Instance)
	{
		GetWorldTimerManager().ClearTimer(CompanionHandoffTimer);
		return;
	}
	auto* Chat = Instance->GetSubsystem<UCompanionChatSubsystem>();
	auto* Combat = Instance->GetSubsystem<UCompanionCombatSubsystem>();
	CompanionScoped::FBinding Binding;
	FString BaseUrl;
	AAesirCompanionCharacter* Companion = nullptr;
	if (!Chat || !Combat || !Chat->BeginCombatHandoff(Binding, BaseUrl, Companion)) return;
	if (CurrentState != EAesirLevelFlowState::BossCombat || EncounterBoss.Get() != Boss)
	{
		Chat->EndCombatHandoff();
		return;
	}
	Combat->OnEncounterClosed.RemoveAll(this);
	Combat->OnEncounterClosed.AddUObject(this, &AAesirLevelFlowDirector::HandleCompanionEncounterClosed);
	if (!Combat->BeginCombatEncounter(Binding, BaseUrl, Companion, Boss))
	{
		Chat->EndCombatHandoff();
		return;
	}
	GetWorldTimerManager().ClearTimer(CompanionHandoffTimer);
}

void AAesirLevelFlowDirector::EndBossCombat(bool bReturnToExploration)
{
	if (CurrentState == EAesirLevelFlowState::BossIntro && !bReturnToExploration)
	{
		ActiveBossDropGate.Reset();
		ReleaseInputLocks();
	}
	GetWorldTimerManager().ClearTimer(CompanionHandoffTimer);
	UGameInstance* Instance = GetGameInstance();
	UCompanionCombatSubsystem* Combat = Instance ? Instance->GetSubsystem<UCompanionCombatSubsystem>() : nullptr;
	if (Combat) { Combat->EndLocalBossEncounter(); }
	if (AActor* Boss = EncounterBoss.Get())
	{
		if (UAesirHealthComponent* Health = Boss->FindComponentByClass<UAesirHealthComponent>())
		{
			Health->OnDeath.RemoveDynamic(this, &AAesirLevelFlowDirector::HandleEncounterBossDeath);
		}
	}
	EncounterBoss.Reset();
	EncounterGateName = NAME_None;
	if (!bReturnToExploration)
	{
		HideGameplayHUD();
		SetFlowState(EAesirLevelFlowState::Results);
	}
	else if (CurrentState == EAesirLevelFlowState::BossCombat)
	{
		SetFlowState(EAesirLevelFlowState::Exploration);
	}
	if (Combat)
	{
		Combat->EndCombatEncounter();
		if (!Combat->IsEncounterActive()) { HandleCompanionEncounterClosed(); }
	}
}

void AAesirLevelFlowDirector::HandleEncounterBossDeath(AController*, AActor*)
{
	if (const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		Mode && Mode->GetMatchBoss() == EncounterBoss.Get()) return; // The match arbiter resolves simultaneous deaths.
	EndBossCombat(true);
}

void AAesirLevelFlowDirector::HandleCompanionEncounterClosed()
{
	if (GetGameInstance())
	{
		if (UCompanionChatSubsystem* Chat = GetGameInstance()->GetSubsystem<UCompanionChatSubsystem>())
		{
			Chat->EndCombatHandoff();
		}
	}
}

void AAesirLevelFlowDirector::AcquireInputLocks()
{
	if (bOwnsInputLocks && InputLockController.Get() != PlayerControllerRef.Get())
	{
		ReleaseInputLocks();
	}
	if (!bOwnsInputLocks && IsValid(PlayerControllerRef))
	{
		PlayerControllerRef->SetIgnoreMoveInput(true);
		PlayerControllerRef->SetIgnoreLookInput(true);
		InputLockController = PlayerControllerRef.Get();
		bOwnsInputLocks = true;
	}
}

void AAesirLevelFlowDirector::ReleaseInputLocks()
{
	if (bOwnsInputLocks)
	{
		if (APlayerController* Controller = InputLockController.Get())
		{
			// These APIs use counters. Do not reset locks owned by other systems.
			Controller->SetIgnoreMoveInput(false);
			Controller->SetIgnoreLookInput(false);
		}
		bOwnsInputLocks = false;
		InputLockController.Reset();
	}
}

void AAesirLevelFlowDirector::SetFlowState(EAesirLevelFlowState NewState)
{
	if (CurrentState == NewState)
	{
		return;
	}
	const EAesirLevelFlowState PreviousState = CurrentState;
	CurrentState = NewState;
	// Keep registration and policy warm-up intact for the drop gate's opening shot.
	if (const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>())
	{
		if (AActor* Boss = Mode->GetMatchBoss(); Boss && Boss->ActorHasTag(TEXT("Aesir.MatchBoss")))
		{
			if (NewState == EAesirLevelFlowState::MainMenu || NewState == EAesirLevelFlowState::Exploration)
				Boss->SetActorHiddenInGame(true);
			else if (NewState == EAesirLevelFlowState::BossIntro || NewState == EAesirLevelFlowState::BossCombat)
				Boss->SetActorHiddenInGame(false);
		}
	}
	UE_LOG(LogAesirWarden, Display, TEXT("Level flow: %s -> %s"),
		*UEnum::GetValueAsString(PreviousState), *UEnum::GetValueAsString(NewState));
	OnFlowStateChanged.Broadcast(PreviousState, NewState);
	// A listener may have synchronously requested another transition or destroyed this actor.
	if (CurrentState == NewState && !IsActorBeingDestroyed())
	{
		UWorld* World = GetWorld();
		if (UAesirEncounterAudioSubsystem* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
		{
			Audio->SetEncounterPhase(NewState);
		}
		ShowEncounterGuide(NewState);
		OnPhaseChanged(PreviousState, NewState);
	}
}

void AAesirLevelFlowDirector::ShowEncounterGuide(EAesirLevelFlowState Phase)
{
	const auto* Controller = Cast<AAesirCombatPrototypePlayerController>(PlayerControllerRef.Get());
	UWorld* World = GetWorld();
	if (!World || !Controller || !Controller->IsLocalPlayerController())
	{
		return;
	}
	UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>();
	if (!Feedback)
	{
		return;
	}
	const FLinearColor GuideColor(1.0f, 0.84f, 0.58f);
	if (Phase == EAesirLevelFlowState::Exploration)
	{
		const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		if (Mode && Mode->HasBossEntrance() && !RetryGate.IsValid() && !RetryLesson.IsValid())
		{
			Feedback->OnCombatCallout.Broadcast(
				NSLOCTEXT("AesirLevelFlow", "FollowArenaLights", "沿暖色灯标前往 Boss 竞技场"), GuideColor, 6.0f);
		}
	}

}

void AAesirLevelFlowDirector::UnbindOpeningSequence()
{
	if (IsValid(ActiveOpeningPlayer))
	{
		ActiveOpeningPlayer->OnFinished.RemoveDynamic(this, &AAesirLevelFlowDirector::HandleOpeningSequenceFinished);
		ActiveOpeningPlayer->OnStop.RemoveDynamic(this, &AAesirLevelFlowDirector::HandleOpeningSequenceFinished);
	}
}

void AAesirLevelFlowDirector::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (EncounterBoss.IsValid()) { EndBossCombat(false); }
	if (GetGameInstance())
	{
		if (UCompanionCombatSubsystem* Combat = GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>())
		{
			Combat->OnEncounterClosed.RemoveAll(this);
		}
	}
	bOpeningPresentationPending = false;
	FinishOpeningPresentation(true);
	GetWorldTimerManager().ClearTimer(InitializationTimerHandle);
	GetWorldTimerManager().ClearTimer(CameraHandoffTimerHandle);
	GetWorldTimerManager().ClearTimer(MenuStreamingTimerHandle);
	GetWorldTimerManager().ClearTimer(CompanionHandoffTimer);
	GetWorldTimerManager().ClearTimer(RetryStreamingTimerHandle);
	ReleaseRetryCheckpoint();
	RestoreGameplayHUD();
	UnbindOpeningSequence();
	if (IsValid(ActiveOpeningPlayer))
	{
		ActiveOpeningPlayer->Stop();
	}
	if (IsValid(MainMenuRef))
	{
		if (UAesirMainMenuWidget* Menu = Cast<UAesirMainMenuWidget>(MainMenuRef))
		{
			Menu->OnStartRequested.RemoveDynamic(this, &AAesirLevelFlowDirector::HandleStartRequested);
			Menu->OnQuitRequested.RemoveDynamic(this, &AAesirLevelFlowDirector::HandleQuitRequested);
		}
		MainMenuRef->RemoveFromParent();
	}
	ReleaseInputLocks();
	if (EndPlayReason == EEndPlayReason::Destroyed && bInitialized && IsValid(PlayerControllerRef))
	{
		PlayerControllerRef->SetInputMode(FInputModeGameOnly());
		PlayerControllerRef->SetShowMouseCursor(false);
		if (IsValid(PlayerControllerRef->GetPawn()))
		{
			PlayerControllerRef->SetViewTargetWithBlend(PlayerControllerRef->GetPawn(), 0.0f);
		}
	}
	bOwnsLevelFlow = false;
	Super::EndPlay(EndPlayReason);
}

