// Copyright Epic Games, Inc. All Rights Reserved.


#include "Framework/AesirCombatPrototypePlayerController.h"
#include "EnhancedInputSubsystems.h"
#include "Camera/CameraActor.h"
#include "Components/PointLightComponent.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "TimerManager.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Engine/LocalPlayer.h"
#include "InputMappingContext.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "UI/AesirCombatResultWidget.h"
#include "AesirWarden.h"
#include "Widgets/Input/SVirtualJoystick.h"
#include "EnhancedInputComponent.h"
#include "InputAction.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Blueprint/WidgetTree.h"
#include "Combat/AesirHealthComponent.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Components/EditableTextBox.h"
#include "EngineUtils.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/ConfigCacheIni.h"
#include "UI/AesirCompanionChatWidget.h"
#include "Services/Companion/AliceVoiceSubsystem.h"
#include "UI/AesirPauseMenuWidget.h"
#include "Kismet/GameplayStatics.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionCombatSubsystem.h"

namespace
{
	/** UI-only routing bypasses the gameplay toggle binding, including for existing Blueprint panels. */
	class FCompanionChatInputProcessor final : public IInputProcessor
	{
	public:
		explicit FCompanionChatInputProcessor(AAesirCombatPrototypePlayerController* InController)
			: Controller(InController) {}
		virtual void Tick(float, FSlateApplication&, TSharedRef<ICursor>) override {}
		virtual bool HandleKeyDownEvent(FSlateApplication&, const FKeyEvent& Event) override
		{
			if (Event.GetKey() == EKeys::V && Controller.IsValid() && Controller->IsCompanionChatOpen())
			{
				if (!Event.IsRepeat() && !Event.IsControlDown() && !Event.IsAltDown() && !Event.IsShiftDown() && !Event.IsCommandDown())
					bVoice = Controller->BeginDialogueVoice();
				return bVoice;
			}
			if (Event.GetKey() == EKeys::Escape && Controller.IsValid() && Controller->IsCompanionChatOpen())
			{
				Controller->CloseCompanionChat();
				return true;
			}
			return false;
		}
		virtual bool HandleKeyUpEvent(FSlateApplication&, const FKeyEvent& Event) override
		{
			if (Event.GetKey() != EKeys::V || !bVoice) return false;
			bVoice = false;
			if (Controller.IsValid()) Controller->EndDialogueVoice();
			return true;
		}
	private:
		bool bVoice = false;
		TWeakObjectPtr<AAesirCombatPrototypePlayerController> Controller;
	};
}

void AAesirCombatPrototypePlayerController::BeginPlay()
{
	Super::BeginPlay();
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It)
	{
		ChatFlowDirector = *It;
		It->OnFlowStateChanged.AddUniqueDynamic(this, &AAesirCombatPrototypePlayerController::HandleFlowStateChanged);
		break;
	}
	if (UGameInstance* Instance = GetGameInstance())
	{
		if (UCompanionChatSubsystem* Chat = Instance->GetSubsystem<UCompanionChatSubsystem>())
		{
			Chat->OnConversationReset.AddUniqueDynamic(this, &AAesirCombatPrototypePlayerController::HandleConversationReset);
			Chat->OnCombatHandoffStarted.AddUniqueDynamic(this, &AAesirCombatPrototypePlayerController::HandleConversationReset);
		}
	}

	// only spawn touch controls on local player controllers
	if (IsLocalPlayerController() && ShouldUseTouchControls())
	{
		// spawn the mobile controls widget
		MobileControlsWidget = CreateWidget<UUserWidget>(this, MobileControlsWidgetClass);

		if (MobileControlsWidget)
		{
			// add the controls to the player screen
			MobileControlsWidget->AddToPlayerScreen(0);

		} else {

			UE_LOG(LogAesirWarden, Error, TEXT("Could not spawn mobile controls widget."));

		}

	}
}

void AAesirCombatPrototypePlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	if (IsLocalPlayerController())
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = 
			ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
		{
			for (UInputMappingContext* CurrentContext : DefaultMappingContexts)
			{
				Subsystem->AddMappingContext(CurrentContext, 0);
			}
			
			if (!ShouldUseTouchControls())
			{
				for (UInputMappingContext* CurrentContext : MobileExcludedMappingContexts)
				{
					Subsystem->AddMappingContext(CurrentContext, 0);
				}
			}
		}
		if (UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(InputComponent))
		{
			if (ToggleCompanionChatAction)
			{
				EnhancedInputComponent->BindAction(
					ToggleCompanionChatAction,
					ETriggerEvent::Started,
					this,
					&AAesirCombatPrototypePlayerController::
						ToggleCompanionChat);
			}
		}
		if (!ToggleCompanionChatAction && InputComponent)
		{
			InputComponent->BindKey(EKeys::T, IE_Pressed, this,
				&AAesirCombatPrototypePlayerController::ToggleCompanionChat);
		}
		FString PoiseBurstKeyName;
		if (GConfig && GConfig->GetString(TEXT("Aesir.Companion"), TEXT("PoiseBurstKey"), PoiseBurstKeyName, GGameIni))
		{
			const FKey ConfiguredKey{FName(*PoiseBurstKeyName)};
			if (ConfiguredKey.IsValid()) { CompanionPoiseBurstKey = ConfiguredKey; }
		}
		if (InputComponent)
		{
			InputComponent->BindKey(EKeys::Escape, IE_Pressed, this, &ThisClass::OpenPauseMenu);
			InputComponent->BindKey(EKeys::Gamepad_Special_Right, IE_Pressed, this, &ThisClass::OpenPauseMenu);
			if (CompanionPoiseBurstKey != EKeys::E)
				InputComponent->BindKey(EKeys::E, IE_Pressed, this,
					&ThisClass::TalkToNearbyAlice).bConsumeInput = false;
			if (CompanionPoiseBurstKey != EKeys::H)
				InputComponent->BindKey(EKeys::H, IE_Pressed, this,
					&AAesirCombatPrototypePlayerController::GreetCompanion);
			InputComponent->BindKey(EKeys::F, IE_Pressed, this,
				&AAesirCombatPrototypePlayerController::InspectCompanionDiscovery).bConsumeInput = false;
			if (CompanionPoiseBurstKey != EKeys::B)
			{
				InputComponent->BindKey(EKeys::B, IE_Pressed, this, &ThisClass::BeginBattleVoice);
				InputComponent->BindKey(EKeys::B, IE_Released, this, &ThisClass::EndBattleVoice);
			}
			InputComponent->BindKey(EKeys::V, IE_Pressed, this, &ThisClass::BeginGameplayVoice);
			InputComponent->BindKey(EKeys::V, IE_Released, this, &ThisClass::EndGameplayVoice);
			if (CompanionPoiseBurstKey != EKeys::V)
				InputComponent->BindKey(CompanionPoiseBurstKey, IE_Pressed, this, &ThisClass::ToggleCompanionPoiseBurst);
		}
	}
}

void AAesirCombatPrototypePlayerController::TalkToNearbyAlice()
{
	auto* Hero = Cast<AAesirPlayerCharacter>(GetCharacter());
	if (!Hero || !CanOpenGameplayOverlay() || IsCompanionChatOpen() || IsMoveInputIgnored() ||
		!PlayerCameraManager || GetViewTarget() != Hero || !Hero->GetCharacterMovement()->IsMovingOnGround() ||
		Hero->IsEvading() || IsLookInputIgnored() || (ChatFlowDirector.IsValid() &&
		ChatFlowDirector->GetFlowState() != EAesirLevelFlowState::Exploration)) return;
	if (const auto* Combat = Hero->FindComponentByClass<UAesirCombatComponent>(); Combat && Combat->IsAttacking()) return;
	for (TActorIterator<AAesirCompanionCharacter> It(GetWorld()); It; ++It)
	{
		if (It->GetCompanionId() != TEXT("companion.alice") || It->IsHidden()) continue;
		const auto* Health = It->FindComponentByClass<UAesirHealthComponent>();
		const FVector Delta = It->GetActorLocation() - Hero->GetActorLocation();
		if (!Health || Health->IsDead() || Delta.SizeSquared() > FMath::Square(350.) || FMath::Abs(Delta.Z) > 125.) continue;
		FCollisionQueryParams Trace(SCENE_QUERY_STAT(AliceConversation), false, Hero);
		Trace.AddIgnoredActor(*It);
		if (GetWorld()->LineTraceTestByChannel(Hero->GetPawnViewLocation(), It->GetPawnViewLocation(),
			ECC_Visibility, Trace)) continue;

		if (auto* Chat = UGameInstance::GetSubsystem<UCompanionChatSubsystem>(GetGameInstance()))
			Chat->SetSelectedCompanionId(TEXT("companion.alice"));
		ToggleCompanionChat();
		if (!IsCompanionChatOpen()) return;
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		auto* Camera = GetWorld()->SpawnActor<ACameraActor>(PlayerCameraManager->GetCameraLocation(),
			PlayerCameraManager->GetCameraRotation(), Params);
		if (!Camera) return;
		SpeakingAlice = *It;
		ConversationCamera = Camera;
		ViewBeforeChat = GetControlRotation();
		Camera->GetCameraComponent()->SetConstraintAspectRatio(false);
		Camera->GetCameraComponent()->SetFieldOfView(57.f);
		// A small warm bounce for backlit caves, owned by the temporary camera.
		auto* Fill = NewObject<UPointLightComponent>(Camera);
		Fill->SetupAttachment(Camera->GetRootComponent());
		Fill->SetRelativeLocation(FVector(91., -14., 58.));
		Fill->SetCastShadows(false);
		Fill->SetAttenuationRadius(220.f);
		Fill->SetLightColor(FLinearColor(1.f, .80f, .62f));
		Fill->SetIntensityUnits(ELightUnits::Candelas);
		Fill->SetIntensity(1750.f);
		Fill->RegisterComponent();
		UpdateConversationCamera();
		if (!ConversationCamera.IsValid()) return;
		SetViewTargetWithBlend(Camera, .42f, VTBlend_EaseInOut, 2.f, true);
		GetWorldTimerManager().SetTimer(ConversationTimer, this, &ThisClass::UpdateConversationCamera, 1.f/60.f, true);
		return;
	}
}

void AAesirCombatPrototypePlayerController::UpdateConversationCamera()
{
	auto* Alice = SpeakingAlice.Get();
	auto* Camera = ConversationCamera.Get();
	const auto* Health = Alice ? Alice->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	if (!GetPawn() || !Camera || !Health || Health->IsDead() || Alice->IsHidden() ||
		Alice->GetDistanceTo(GetPawn()) > 490.f || !IsCompanionChatOpen())
	{
		CloseCompanionChat();
		return;
	}
	// Keep Alice to the left of the lower-right conversation panel.
	const FVector Face = Alice->GetActorLocation() + FVector(0,0,56);
	const FVector Toward = (GetPawn()->GetActorLocation() - Alice->GetActorLocation()).GetSafeNormal2D();
	const FVector Side = FVector::CrossProduct(FVector::UpVector, Toward);
	FCollisionQueryParams Query(SCENE_QUERY_STAT(AliceTalkCamera), false, Alice);
	Query.AddIgnoredActor(GetPawn());
	FVector Eye = Face;
	for (double Sign : {1., -1.})
	{
		FHitResult Hit;
		const FVector Candidate = Face + Toward * 174. + Side * (Sign * 85.) + FVector(0,0,6);
		const bool bBlocked = GetWorld()->SweepSingleByChannel(Hit, Face, Candidate, FQuat::Identity,
			ECC_Camera, FCollisionShape::MakeSphere(12.f), Query);
		const FVector Clear = bBlocked ? Hit.Location : Candidate;
		if (FVector::DistSquared(Clear, Face) > FVector::DistSquared(Eye, Face)) Eye = Clear;
		if (!bBlocked) break;
	}
	if (FVector::DistSquared(Eye, Face) < FMath::Square(50.)) { CloseCompanionChat(); return; }
	if (ConversationTimer.IsValid())
		Eye = FMath::VInterpTo(Camera->GetActorLocation(), Eye, 1.f/60.f, 8.f);
	FRotator Aim = (Face - Eye).Rotation();
	Aim.Yaw += 6.f;
	Aim.Pitch -= 2.f;
	Camera->SetActorLocationAndRotation(Eye, Aim);
}

void AAesirCombatPrototypePlayerController::ReleaseConversationCamera(bool bRestore)
{
	if (GetWorld()) GetWorldTimerManager().ClearTimer(ConversationTimer);
	if (auto* Camera = ConversationCamera.Get())
	{
		if (GetPawn() && (GetViewTarget() == Camera || (bRestore && GetViewTarget() == GetPawn())))
		{
			if (bRestore) SetControlRotation(ViewBeforeChat);
			SetViewTargetWithBlend(GetPawn(), bRestore ? .3f : 0.f, VTBlend_EaseInOut, 2.f, true);
		}
		if (auto* Fill = Camera->FindComponentByClass<UPointLightComponent>()) Fill->SetVisibility(false);
		Camera->SetLifeSpan(.45f);
	}
	ConversationCamera.Reset();
	SpeakingAlice.Reset();
}

void AAesirCombatPrototypePlayerController::GreetCompanion()
{
	if (IsCompanionChatOpen() || bOwnsResultInputLocks || IsMoveInputIgnored()) return;
	for (TActorIterator<AAesirCompanionAIController> It(GetWorld()); It; ++It)
		if (It->GreetAlice()) return;
}

void AAesirCombatPrototypePlayerController::InspectCompanionDiscovery()
{
	if (IsCompanionChatOpen() || bOwnsResultInputLocks || IsMoveInputIgnored()) return;
	for (TActorIterator<AAesirCompanionAIController> It(GetWorld()); It; ++It)
		if (It->InspectDiscovery()) return;
}

void AAesirCombatPrototypePlayerController::BeginGameplayVoice()
{
	if (IsCompanionChatOpen() || !CanOpenGameplayOverlay() || IsMoveInputIgnored() || bOwnsResultInputLocks) return;
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>())
		Voice->Begin(UAliceVoiceSubsystem::EInput::Gameplay);
}

void AAesirCombatPrototypePlayerController::EndGameplayVoice()
{
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>())
		Voice->Release(UAliceVoiceSubsystem::EInput::Gameplay);
}

void AAesirCombatPrototypePlayerController::BeginBattleVoice()
{
	if (IsCompanionChatOpen() || !CanOpenGameplayOverlay() || IsMoveInputIgnored()) return;
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Begin(UAliceVoiceSubsystem::EInput::BattleOrder);
}

void AAesirCombatPrototypePlayerController::EndBattleVoice()
{
	if (!IsCompanionChatOpen())
		if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Release(UAliceVoiceSubsystem::EInput::BattleOrder);
}

void AAesirCombatPrototypePlayerController::ToggleCompanionPoiseBurst()
{
	if (IsCompanionChatOpen() || bOwnsResultInputLocks)
	{
		return;
	}
	if (UGameInstance* Instance = GetGameInstance())
	{
		if (UCompanionCombatSubsystem* Combat = Instance->GetSubsystem<UCompanionCombatSubsystem>())
		{
			Combat->TogglePoiseBurst();
		}
	}
}

bool AAesirCombatPrototypePlayerController::ShouldUseTouchControls() const
{
	return SVirtualJoystick::ShouldDisplayTouchInterface() || bForceTouchControls;
}

void AAesirCombatPrototypePlayerController::OpenPauseMenu()
{
	if (PauseMenu || IsCompanionChatOpen() || !CanOpenGameplayOverlay() ||
		IsMoveInputIgnored() || UGameplayStatics::IsGamePaused(this)) return;

	auto* Page = CreateWidget<UAesirPauseMenuWidget>(this);
	if (!Page || !UGameplayStatics::SetGamePaused(this, true)) return;
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Cancel();
	PauseMenu = Page;
	SetIgnoreMoveInput(true);
	SetIgnoreLookInput(true);
	FlushPressedKeys();
	Page->AddToViewport(300);
	FInputModeUIOnly Mode;
	Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	Mode.SetWidgetToFocus(Page->TakeWidget());
	SetInputMode(Mode);
	SetShowMouseCursor(true);
	Page->FocusResume();
}

void AAesirCombatPrototypePlayerController::ResumeGameplay()
{
	ClosePauseMenu(true);
}

void AAesirCombatPrototypePlayerController::ClosePauseMenu(bool bRestoreGameplay)
{
	if (!PauseMenu) return;
	if (UGameplayStatics::IsGamePaused(this))
		UGameplayStatics::SetGamePaused(this, false);
	PauseMenu->RemoveFromParent();
	PauseMenu = nullptr;
	FlushPressedKeys();
	SetIgnoreMoveInput(false);
	SetIgnoreLookInput(false);
	if (bRestoreGameplay)
	{
		SetInputMode(FInputModeGameOnly());
		SetShowMouseCursor(false);
	}
}

bool AAesirCombatPrototypePlayerController::IsCompanionChatOpen() const
{
	return IsValid(CompanionChatWidget) && CompanionChatWidget->IsVisible();
}

bool AAesirCombatPrototypePlayerController::BeginDialogueVoice()
{
	auto* Widget = Cast<UAesirCompanionChatWidget>(CompanionChatWidget);
	return Widget && IsCompanionChatOpen() && Widget->BeginVoice();
}

void AAesirCombatPrototypePlayerController::EndDialogueVoice()
{
	if (auto* Widget = Cast<UAesirCompanionChatWidget>(CompanionChatWidget)) Widget->EndVoice();
}

void AAesirCombatPrototypePlayerController::ToggleCompanionChat()
{
	if (!IsCompanionChatOpen() && !CanOpenGameplayOverlay())
	{
		return;
	}
	if (!IsValid(CompanionChatWidget))
	{
		TSubclassOf<UUserWidget> WidgetClass = CompanionChatWidgetClass;
		if (!WidgetClass)
			WidgetClass = UAesirCompanionChatWidget::StaticClass();
		CompanionChatWidget = CreateWidget<UUserWidget>(this, WidgetClass);
		
		if (!IsValid(CompanionChatWidget)) 
			return;
		
		CompanionChatWidget->AddToViewport(10);
		SetCompanionChatOpen(true);
		return;
	}
	
	SetCompanionChatOpen(!CompanionChatWidget->IsVisible());
}

void AAesirCombatPrototypePlayerController::SetCompanionChatOpen(bool bOpen, bool bRestoreGameplay)
{
	if (bOpen && !IsValid(CompanionChatWidget))
		return;
	if (bOpen && !CanOpenGameplayOverlay())
		return;
	const bool bWasOpen = IsCompanionChatOpen();

	if (IsValid(CompanionChatWidget))
	{
		CompanionChatWidget->SetVisibility(bOpen
			? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}

	if (bOpen)
	{
		if (!bOwnsChatInputLocks)
		{
			SetIgnoreMoveInput(true);
			SetIgnoreLookInput(true);
			bOwnsChatInputLocks = true;
		}
		// UI-only routing also prevents attack/GAS actions while typing.
		CompanionChatWidget->SetIsFocusable(true);
		FInputModeUIOnly InputMode;
		InputMode.SetWidgetToFocus(CompanionChatWidget->TakeWidget());
		InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		SetInputMode(InputMode);
		FlushPressedKeys();
		bShowMouseCursor = true;
		if (!ChatInputProcessor.IsValid() && FSlateApplication::IsInitialized())
		{
			ChatInputProcessor = MakeShared<FCompanionChatInputProcessor>(this);
			FSlateApplication::Get().RegisterInputPreProcessor(ChatInputProcessor, 0);
		}
		if (UAesirCompanionChatWidget* NativeChat = Cast<UAesirCompanionChatWidget>(CompanionChatWidget))
		{
			NativeChat->ActivateChat();
		}
		else if (CompanionChatWidget->WidgetTree)
		{
			TArray<UWidget*> Controls;
			CompanionChatWidget->WidgetTree->GetAllWidgets(Controls);
			for (UWidget* Control : Controls)
			{
				if (UEditableTextBox* Input = Cast<UEditableTextBox>(Control))
				{
					Input->SetUserFocus(this);
					break;
				}
			}
		}
		return;
	}
	ReleaseConversationCamera(bRestoreGameplay);
	if (ChatInputProcessor.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().UnregisterInputPreProcessor(ChatInputProcessor);
	}
	ChatInputProcessor.Reset();
	if (UAesirCompanionChatWidget* NativeChat = Cast<UAesirCompanionChatWidget>(CompanionChatWidget))
	{
		NativeChat->DeactivateChat();
	}
	if (bOwnsChatInputLocks)
	{
		// Ignore-input APIs use counters; preserve locks held by cinematics and menus.
		SetIgnoreMoveInput(false);
		SetIgnoreLookInput(false);
		bOwnsChatInputLocks = false;
	}
	if (bWasOpen)
	{
		FlushPressedKeys();
		if (bRestoreGameplay && CanOpenGameplayOverlay())
		{
			SetInputMode(FInputModeGameOnly());
			bShowMouseCursor = false;
		}
	}
}


void AAesirCombatPrototypePlayerController::CloseCompanionChat()
{
	SetCompanionChatOpen(false);
}

bool AAesirCombatPrototypePlayerController::CanOpenGameplayOverlay() const
{
	if (PauseMenu || !IsLocalPlayerController() || !IsValid(GetPawn()))
	{
		return false;
	}
	if (const AAesirCombatPrototypeGameMode* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		Mode && Mode->GetMatchResult() != EAesirMatchResult::None)
	{
		return false;
	}
	if (const AAesirPlayerCharacter* PlayerCharacter = Cast<AAesirPlayerCharacter>(GetPawn());
		PlayerCharacter && PlayerCharacter->GetGASHealth() <= 0.0f)
	{
		return false;
	}
	if (const AAesirLevelFlowDirector* Flow = ChatFlowDirector.Get())
	{
		if (Flow->GetFlowState() != EAesirLevelFlowState::Exploration &&
			Flow->GetFlowState() != EAesirLevelFlowState::BossCombat)
			return false;
	}
	const UAesirHealthComponent* Health = GetPawn()->FindComponentByClass<UAesirHealthComponent>();
	return !Health || !Health->IsDead();
}

void AAesirCombatPrototypePlayerController::HandleFlowStateChanged(
	EAesirLevelFlowState, EAesirLevelFlowState NewState)
{
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Cancel();
	if (NewState != EAesirLevelFlowState::Exploration && NewState != EAesirLevelFlowState::BossCombat)
	{
		// The next phase owns input and cursor state.
		ClosePauseMenu(false);
		SetCompanionChatOpen(false, false);
	}
}

void AAesirCombatPrototypePlayerController::OnPossess(APawn* InPawn)
{
	SetCompanionChatOpen(false, false);
	UnbindPawnHealth();
	Super::OnPossess(InPawn);
	if (IsLocalPlayerController())
	{
		if (auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>())
		{
			Mode->RegisterMatchPlayer(InPawn);
		}
	}
	if (InPawn)
	{
		ChatPawnHealth = InPawn->FindComponentByClass<UAesirHealthComponent>();
		if (UAesirHealthComponent* Health = ChatPawnHealth.Get())
		{
			Health->OnDeath.AddUniqueDynamic(this, &AAesirCombatPrototypePlayerController::HandlePlayerDeath);
		}
	}
}

void AAesirCombatPrototypePlayerController::UnbindPawnHealth()
{
	if (UAesirHealthComponent* Health = ChatPawnHealth.Get())
	{
		Health->OnDeath.RemoveDynamic(this, &AAesirCombatPrototypePlayerController::HandlePlayerDeath);
	}
	ChatPawnHealth.Reset();
}

void AAesirCombatPrototypePlayerController::OnUnPossess()
{
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Cancel();
	SetCompanionChatOpen(false, false);
	UnbindPawnHealth();
	Super::OnUnPossess();
}

void AAesirCombatPrototypePlayerController::HandlePlayerDeath(AController*, AActor*)
{
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Cancel();
	SetCompanionChatOpen(false, false);
}

void AAesirCombatPrototypePlayerController::HandleConversationReset()
{
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Cancel();
	// Session polling also discovers GAS death and a terminal match in maps without a phase transition.
	if (!CanOpenGameplayOverlay())
	{
		SetCompanionChatOpen(false, false);
	}
}

void AAesirCombatPrototypePlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ClosePauseMenu(false);
	SetCompanionChatOpen(false, false);
	if (CombatResultWidget)
	{
		CombatResultWidget->OnRetryRequested.RemoveDynamic(this, &AAesirCombatPrototypePlayerController::HandleResultRetry);
		CombatResultWidget->OnReturnToMenuRequested.RemoveDynamic(this, &AAesirCombatPrototypePlayerController::HandleResultReturnToMenu);
		CombatResultWidget->OnQuitRequested.RemoveDynamic(this, &AAesirCombatPrototypePlayerController::HandleResultQuit);
		CombatResultWidget->RemoveFromParent();
		CombatResultWidget = nullptr;
	}
	if (bOwnsResultInputLocks)
	{
		SetIgnoreMoveInput(false);
		SetIgnoreLookInput(false);
		bOwnsResultInputLocks = false;
	}
	UnbindPawnHealth();
	if (UGameInstance* Instance = GetGameInstance())
	{
		if (UCompanionChatSubsystem* Chat = Instance->GetSubsystem<UCompanionChatSubsystem>())
		{
			Chat->OnConversationReset.RemoveDynamic(this, &AAesirCombatPrototypePlayerController::HandleConversationReset);
			Chat->OnCombatHandoffStarted.RemoveDynamic(this, &AAesirCombatPrototypePlayerController::HandleConversationReset);
		}
	}
	if (AAesirLevelFlowDirector* Flow = ChatFlowDirector.Get())
	{
		Flow->OnFlowStateChanged.RemoveDynamic(this, &AAesirCombatPrototypePlayerController::HandleFlowStateChanged);
	}
	ChatFlowDirector.Reset();
	if (CompanionChatWidget)
	{
		CompanionChatWidget->RemoveFromParent();
		CompanionChatWidget = nullptr;
	}
	Super::EndPlay(EndPlayReason);
}

bool AAesirCombatPrototypePlayerController::PresentCombatResult(EAesirMatchResult Result)
{
	if (!IsLocalPlayerController() || Result == EAesirMatchResult::None) { return false; }
	if (CombatResultWidget) { return CombatResultWidget->GetDisplayedResult() == Result; }
	ClosePauseMenu(false);
	SetCompanionChatOpen(false, false);
	TArray<UUserWidget*> Existing;
	UWidgetBlueprintLibrary::GetAllWidgetsOfClass(this, Existing, UAesirCombatResultWidget::StaticClass(), true);
	for (UUserWidget* Widget : Existing)
	{
		if (Widget && Widget->GetOwningPlayer() == this)
		{
			CombatResultWidget = Cast<UAesirCombatResultWidget>(Widget);
			break;
		}
	}
	if (!CombatResultWidget)
	{
		UClass* WidgetClass = CombatResultWidgetClass.LoadSynchronous();
		if (!WidgetClass || !WidgetClass->IsChildOf(UAesirCombatResultWidget::StaticClass()))
		{
			WidgetClass = UAesirCombatResultWidget::StaticClass();
		}
		CombatResultWidget = CreateWidget<UAesirCombatResultWidget>(this, WidgetClass);
	}
	if (!CombatResultWidget) { return false; }
	CombatResultWidget->SetMatchResult(Result);
	CombatResultWidget->OnRetryRequested.AddUniqueDynamic(this, &AAesirCombatPrototypePlayerController::HandleResultRetry);
	CombatResultWidget->OnReturnToMenuRequested.AddUniqueDynamic(this, &AAesirCombatPrototypePlayerController::HandleResultReturnToMenu);
	CombatResultWidget->OnQuitRequested.AddUniqueDynamic(this, &AAesirCombatPrototypePlayerController::HandleResultQuit);
	if (!CombatResultWidget->IsInViewport()) { CombatResultWidget->AddToViewport(200); }
	if (!bOwnsResultInputLocks)
	{
		SetIgnoreMoveInput(true);
		SetIgnoreLookInput(true);
		bOwnsResultInputLocks = true;
	}
	FInputModeUIOnly InputMode;
	InputMode.SetWidgetToFocus(CombatResultWidget->TakeWidget());
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(InputMode);
	FlushPressedKeys();
	SetShowMouseCursor(false);
	CombatResultWidget->FocusDefaultAction();
	UE_LOG(LogAesirWarden, Display, TEXT("Match result UI: %s widget=%s"), *UEnum::GetValueAsString(Result), *CombatResultWidget->GetPathName());
	return true;
}

void AAesirCombatPrototypePlayerController::HandleResultRetry()
{
	if (AAesirCombatPrototypeGameMode* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>()) { Mode->RequestRetryMatch(); }
}

void AAesirCombatPrototypePlayerController::HandleResultReturnToMenu()
{
	if (AAesirCombatPrototypeGameMode* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>()) { Mode->RequestReturnToMenu(); }
}

void AAesirCombatPrototypePlayerController::HandleResultQuit()
{
	if (AAesirCombatPrototypeGameMode* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>()) { Mode->RequestQuitMatch(); }
}

