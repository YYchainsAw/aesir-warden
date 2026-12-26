// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/AesirCombatPrototypeGameMode.h"
#include "AesirWarden.h"
#include "UI/AesirLoadingScreenSubsystem.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/SkeletalMeshComponent.h"
#include "AIController.h"
#include "Camera/PlayerCameraManager.h"
#include "Camera/CameraActor.h"
#include "Components/TimelineComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Font.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Framework/AesirVictoryShot.h"
#include "BrainComponent.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirExecutionCamera.h"
#include "Combat/AesirHealthComponent.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirBossEntrance.h"
#include "Framework/Flow/AesirBossDropGate.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "Abilities/AesirAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/PackageName.h"
#include "TimerManager.h"

AAesirCombatPrototypeGameMode::AAesirCombatPrototypeGameMode() {}

void AAesirCombatPrototypeGameMode::BeginPlay()
{
	Super::BeginPlay();
	RegisterMatchPlayer(UGameplayStatics::GetPlayerPawn(this, 0));
	if (UGameplayStatics::GetCurrentLevelName(this) == TEXT("Main"))
		GetWorldTimerManager().SetTimer(BridgeTimer, this, &ThisClass::CheckBridgeFall, 1.f / 60.f, true);
	DiscoverTaggedBoss();
	GetWorldTimerManager().SetTimer(BossEncounterTimer, this,
		&AAesirCombatPrototypeGameMode::MonitorBossEncounter, 0.2f, true);
}

bool AAesirCombatPrototypeGameMode::RegisterMatchPlayer(APawn* Player)
{
	if (MatchResult != EAesirMatchResult::None || bResultResolutionQueued || !IsValid(Player) || Player->GetWorld() != GetWorld()) return false;
	auto* Health = Player->FindComponentByClass<UAesirHealthComponent>();
	if (!IsValid(Health)) return false;
	if (MatchPlayer.Get() == Player && PlayerHealth.Get() == Health) return true;
	if (auto* Old = PlayerHealth.Get()) Old->OnDeath.RemoveDynamic(this, &ThisClass::HandlePlayerDeath);
	MatchPlayer = Player;
	PlayerHealth = Health;
	Health->OnDeath.AddUniqueDynamic(this, &ThisClass::HandlePlayerDeath);
	return true;
}

bool AAesirCombatPrototypeGameMode::RegisterMatchBoss(AActor* Boss)
{
	if (MatchResult != EAesirMatchResult::None || bResultResolutionQueued ||
		!IsValid(Cast<AAesirEnemyCharacter>(Boss)) || Boss->GetWorld() != GetWorld()) return false;
	auto* Health = Boss->FindComponentByClass<UAesirHealthComponent>();
	if (!IsValid(Health) || Health->IsDead()) return false;
	if (MatchBoss.Get() == Boss && BossHealth.Get() == Health) return true;
	if (MatchBoss.IsValid()) return false;
	MatchBoss = Boss;
	BossHealth = Health;
	Health->OnDeath.AddUniqueDynamic(this, &ThisClass::HandleEnemyDeath);
	LastBossHealth = Health->GetCurrentHealth();
	RemainingEnemies = 1; // Retained for existing Blueprint diagnostics, never an enemy counter.
	UE_LOG(LogAesirWarden, Display, TEXT("Match objective registered: boss=%s"), *Boss->GetPathName());
	return true;
}

bool AAesirCombatPrototypeGameMode::UnregisterMatchBoss(AActor* Boss)
{
	if (MatchResult != EAesirMatchResult::None || bResultResolutionQueued || !Boss || MatchBoss.Get() != Boss) return false;
	if (auto* Health = BossHealth.Get()) Health->OnDeath.RemoveDynamic(this, &ThisClass::HandleEnemyDeath);
	MatchBoss.Reset(); BossHealth.Reset(); RemainingEnemies = 0;
	return true;
}

void AAesirCombatPrototypeGameMode::DiscoverTaggedBoss()
{
	if (MatchBoss.IsValid() || MatchResult != EAesirMatchResult::None) return;
	AAesirEnemyCharacter* Candidate = nullptr;
	for (TActorIterator<AAesirEnemyCharacter> It(GetWorld()); It; ++It)
	{
		if (!It->ActorHasTag(TEXT("Aesir.MatchBoss"))) continue;
		if (Candidate) return; // Ambiguous authoring must not select an arbitrary actor.
		Candidate = *It;
	}
	if (Candidate) RegisterMatchBoss(Candidate);
}

bool AAesirCombatPrototypeGameMode::HasBossEntrance() const
{
	return BossEntrance.IsValid();
}

bool AAesirCombatPrototypeGameMode::RegisterBossEntrance(AAesirBossEntrance& Entrance)
{
	if (BossEntrance.IsValid() && BossEntrance.Get() != &Entrance)
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Ignoring duplicate boss entrance: %s"), *Entrance.GetPathName());
		return false;
	}
	BossEntrance = &Entrance;
	return true;
}

void AAesirCombatPrototypeGameMode::UnregisterBossEntrance(const AAesirBossEntrance& Entrance)
{
	if (BossEntrance.Get() == &Entrance)
	{
		BossEntrance.Reset();
	}
}

void AAesirCombatPrototypeGameMode::HandleBossEntranceOverlap(const AAesirBossEntrance& Entrance, const APawn& Player)
{
	if (BossEntrance.Get() == &Entrance && UGameplayStatics::GetPlayerPawn(this, 0) == &Player)
	{
		MonitorBossEncounter();
	}
}

void AAesirCombatPrototypeGameMode::CheckBridgeFall()
{
	// Check at movement cadence, independently of the much slower Boss monitor.
	APawn* Player = MatchPlayer.Get();
	if (!Player || !AesirEncounter::BelowBridge(Player->GetActorLocation()) ||
		!PlayerHealth.IsValid() || PlayerHealth->IsDead() || MatchResult != EAesirMatchResult::None) return;
	for (TActorIterator<AAesirLevelFlowDirector> Flow(GetWorld()); Flow; ++Flow)
	{
		if (Flow->GetFlowState() != EAesirLevelFlowState::Exploration) return;
		if (auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player))
		{
			for (TActorIterator<AAesirCombatTutorial> Lesson(GetWorld()); Lesson; ++Lesson)
				if (Lesson->IsComplete()) { RetryBridgeLesson = Lesson->GetFName(); break; }
			UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_FALL: %s"), *Player->GetActorLocation().ToCompactString());
			ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 0.f);
		}
		break;
	}
}

void AAesirCombatPrototypeGameMode::MonitorBossEncounter()
{
	if (MatchResult != EAesirMatchResult::None) return;
	APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
	if (Player && MatchPlayer.Get() != Player) RegisterMatchPlayer(Player);
	DiscoverTaggedBoss();
	AAesirLevelFlowDirector* Flow = nullptr;
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It) { Flow = *It; break; }
	if (!Flow) return;
	AActor* Boss = MatchBoss.Get();
	const auto* TargetHealth = BossHealth.Get();
	if (!Boss || !TargetHealth || TargetHealth->IsDead()) return;
	const bool bBossDamaged = TargetHealth->GetCurrentHealth() < LastBossHealth;
	LastBossHealth = TargetHealth->GetCurrentHealth();
	if (Flow->GetFlowState() != EAesirLevelFlowState::Exploration) return;

	for (TActorIterator<AAesirBossDropGate> It(GetWorld()); It; ++It)
	{
		if (It->IsConfigured()) return;
	}

	if (AAesirBossEntrance* Entrance = BossEntrance.Get())
	{
		// The monitor also catches a player already inside when Exploration or the objective becomes ready.
		// Authored encounters always wait for the registered player's body to cross the entrance.
		const UAesirHealthComponent* CurrentPlayerHealth = PlayerHealth.Get();
		if (IsMatchPlayer(Player) && CurrentPlayerHealth && !CurrentPlayerHealth->IsDead())
		{
			Entrance->TryOpen(*Flow, *Player, *Boss);
		}
	}
	else if (bBossDamaged)
	{
		Flow->BeginBossCombat(Boss);
	}
}

void AAesirCombatPrototypeGameMode::HandlePlayerDeath(AController*, AActor*)
{
	if (!PlayerHealth.IsValid() || !PlayerHealth->IsDead()) return;
	// Capture the current encounter before deferred resolution clears its actors.
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It)
	{
		if (It->GetActiveEncounterBoss() && It->GetActiveEncounterBoss() == MatchBoss.Get())
		{
			RetryGate = It->GetEncounterGateName();
		}
		else if (It->GetFlowState() == EAesirLevelFlowState::Exploration)
		{
			for (TActorIterator<AAesirCombatTutorial> Lesson(GetWorld()); Lesson; ++Lesson)
			{
				if (Lesson->IsActive())
				{
					RetryTutorial = Lesson->GetFName();
					break;
				}
			}
		}
		break;
	}
	QueueMatchResult(true);
}

void AAesirCombatPrototypeGameMode::HandleEnemyDeath(AController*, AActor*)
{
	if (BossHealth.IsValid() && BossHealth->IsDead()) QueueMatchResult(false);
}

void AAesirCombatPrototypeGameMode::QueueMatchResult(bool bPlayerDied)
{
	if (MatchResult != EAesirMatchResult::None || (bResultResolutionQueued && GFrameCounter != PendingResultFrame)) return;
	if (bPlayerDied) bPendingPlayerDeath = true; else bPendingBossDeath = true;
	if (bResultResolutionQueued) return;
	bResultResolutionQueued = true;
	PendingResultFrame = GFrameCounter;
	ResultResolutionTimer = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::ResolvePendingMatchResult);
}

void AAesirCombatPrototypeGameMode::ResolvePendingMatchResult()
{
	if (!bResultResolutionQueued || MatchResult != EAesirMatchResult::None) return;
	// TimerManager can still tick later in the death frame. Wait until all
	// callbacks from that frame have arrived, regardless of their order.
	if (GFrameCounter <= PendingResultFrame)
	{
		ResultResolutionTimer = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::ResolvePendingMatchResult);
		return;
	}
	bResultResolutionQueued = false;
	if (bPendingPlayerDeath)
	{
		FinishCombat(EAesirMatchResult::Defeat);
	}
	else if (bPendingBossDeath)
	{
		FinishCombat(EAesirMatchResult::Victory);
	}
}

void AAesirCombatPrototypeGameMode::StopMatchCombat()
{
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		APawn* Pawn = *It;
		if (auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Pawn)) ASC->CancelAllAbilities();
		if (auto* Combat = Pawn->FindComponentByClass<UAesirCombatComponent>()) Combat->CancelAttack();
		if (auto* Health = Pawn->FindComponentByClass<UAesirHealthComponent>()) Health->SetInvulnerable(true);
		if (auto* Character = Cast<ACharacter>(Pawn))
		{
			Character->GetCharacterMovement()->StopMovementImmediately();
			if (MatchResult != EAesirMatchResult::Victory || Character != MatchPlayer.Get())
				Character->GetCharacterMovement()->DisableMovement();
		}
		if (auto* Boss = Cast<AAesirBossAIController>(Pawn->GetController()))
		{
			const auto Result = Pawn == MatchBoss.Get()
				? (MatchResult == EAesirMatchResult::Victory ? EAesirBossEpisodeResult::BossDefeat : EAesirBossEpisodeResult::BossVictory)
				: EAesirBossEpisodeResult::Aborted;
			Boss->StopBossForMatchResult(Result);
		}
		else if (auto* AI = Cast<AAIController>(Pawn->GetController()))
		{
			AI->StopMovement();
			if (AI->GetBrainComponent()) AI->GetBrainComponent()->StopLogic(TEXT("Match ended"));
		}
	}
}

void AAesirCombatPrototypeGameMode::FinishCombat(EAesirMatchResult NewResult)
{
	if (MatchResult != EAesirMatchResult::None || NewResult == EAesirMatchResult::None) return;
	MatchResult = NewResult; // Set the terminal guard before cancellation can dispatch callbacks.
	GetWorldTimerManager().ClearTimer(BossEncounterTimer);
	GetWorldTimerManager().ClearTimer(BridgeTimer);
	UnbindMatchDeaths();
	StopMatchCombat();

	if (MatchResult != EAesirMatchResult::Victory) { FinishBossFall(); return; }

	auto* Player = Cast<ACharacter>(MatchPlayer.Get());
	auto* PC = Player ? Cast<APlayerController>(Player->GetController()) : nullptr;
	auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get());
	if (!PC || !PC->IsLocalPlayerController() || !Boss ||
		!AesirVictory::InArena(Player->GetActorLocation(), Boss->GetActorLocation()))
	{
		FinishBossFall();
		return;
	}

	if (auto* Local = Cast<AAesirCombatPrototypePlayerController>(PC))
		Local->CloseCompanionChat();
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It) { It->HideGameplayHUD(); break; }
	if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		Feedback->ClearActorHitStop(Player);

	// Resolve combat and the RL episode once, even if the final hit was an arrow.
	// Leave movement available so the player can approach a distant target.
	if (!Boss->BeginExecutionKneel()) { BeginFallbackFall(); return; }
	bAwaitingExecution = true;
	StageStarted = GetWorld()->GetTimeSeconds();
	VictoryTick = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::AdvanceVictory);
}

void AAesirCombatPrototypeGameMode::ShowExecutionPrompt(bool bInReach)
{
	RemoveExecutionPrompt();
	auto* Viewport = GetWorld()->GetGameViewport();
	if (!Viewport) return;
	const auto* White = FCoreStyle::Get().GetBrush("WhiteBrush");
	const FLinearColor Gold(.91f, .66f, .30f);
	auto Face = FCoreStyle::GetDefaultFontStyle("Regular", 19);
	if (auto* Font = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn))
		Face.FontObject = Font;
	ExecutionPrompt = SNew(SVerticalBox).Visibility(EVisibility::HitTestInvisible)
		+ SVerticalBox::Slot().FillHeight(1.f).VAlign(VAlign_Bottom).HAlign(HAlign_Center).Padding(0, 0, 0, 78)
		[
			SNew(SBorder).BorderImage(White).BorderBackgroundColor(FLinearColor(.009f, .016f, .024f, .76f))
			.Padding(FMargin(18, 8))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBorder).Visibility(bInReach ? EVisibility::Visible : EVisibility::Collapsed)
					.BorderImage(White).BorderBackgroundColor(Gold).Padding(FMargin(1))
					[
						SNew(SBorder).BorderImage(White).BorderBackgroundColor(FLinearColor(.022f,.028f,.033f))
						.Padding(FMargin(9, 2))
						[
							SNew(STextBlock).Text(FText::AsNumber(1)).ColorAndOpacity(Gold)
							.Font(FCoreStyle::GetDefaultFontStyle("Bold", 17))
						]
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(bInReach ? 12.f : 0.f, 0, 0, 0)
				[
					SNew(STextBlock).Text(bInReach ? NSLOCTEXT("Aesir", "ExecuteBoss", "处决")
						: NSLOCTEXT("Aesir", "ApproachBoss", "靠近首领"))
					.ColorAndOpacity(FLinearColor(1.f, .92f, .76f))
					.Font(Face)
				]
			]
		];
	Viewport->AddViewportWidgetContent(ExecutionPrompt.ToSharedRef(), 50);
}

void AAesirCombatPrototypeGameMode::RemoveExecutionPrompt()
{
	if (!ExecutionPrompt) return;
	if (auto* Viewport = GetWorld()->GetGameViewport())
		Viewport->RemoveViewportWidgetContent(ExecutionPrompt.ToSharedRef());
	ExecutionPrompt.Reset();
}

void AAesirCombatPrototypeGameMode::AdvanceVictory()
{
	auto* Player = Cast<ACharacter>(MatchPlayer.Get());
	auto* PC = Player ? Cast<APlayerController>(Player->GetController()) : nullptr;
	auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get());
	if (!PC || !Boss) { FadeVictory(); return; }
	const double Elapsed = GetWorld()->GetTimeSeconds() - StageStarted;
	if (bAwaitingExecution)
	{
		bool bInLoop = false;
		if (!Boss->UpdateExecutionKneel(bInLoop) || (!bInLoop && Elapsed > 4.))
		{
			BeginFallbackFall();
			return;
		}
		const bool bInReach = Player->GetDistanceTo(Boss) <= AesirVictory::ExecutionReach &&
			Player->GetCharacterMovement()->IsMovingOnGround();
		if (!bFramedKneel && bInReach)
		{
			// At sword range the normal shoulder view can hide the entire kneel.
			Player->GetCharacterMovement()->StopMovementImmediately();
			Player->DisableInput(PC);
			bFramedKneel = true;
			FAesirExecutionCamera::Begin(Player, Boss, AesirVictory::ShotTimeout, true);
		}
		else if (bFramedKneel && !bInReach)
		{
			FAesirExecutionCamera::End(Player);
			Player->EnableInput(PC);
			bFramedKneel = false;
		}
		if (bInLoop)
		{
			if (!ExecutionPrompt || bExecutionReady != bInReach)
			{
				bExecutionReady = bInReach;
				ShowExecutionPrompt(bInReach);
				if (!ExecutionPrompt) { BeginFallbackFall(); return; }
				UE_LOG(LogAesirWarden, Display, TEXT("BOSS_KNEEL_PROMPT ready=%d elapsed=%.3f"), bInReach, Elapsed);
			}
			else if (bExecutionReady && (PC->WasInputKeyJustPressed(EKeys::One) ||
				PC->WasInputKeyJustPressed(EKeys::NumPadOne) || PC->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Top)))
			{
				if (ConfirmExecution()) return;
			}
		}
	}
	else if (bPresentingExecution)
	{
		auto* Anim = Player->GetMesh() ? Player->GetMesh()->GetAnimInstance() : nullptr;
		auto* Montage = ExecutionMontage.Get();
		if (!Anim || !Montage || !Anim->Montage_IsPlaying(Montage) || Elapsed >= AesirVictory::ShotTimeout - 1.)
		{
			FadeVictory();
			return;
		}
		const float Time = Anim->Montage_GetPosition(Montage);
		const float Position = Time / Montage->GetPlayLength();
		const float Rate = AesirVictory::PlayRate(Position);
		if (Rate != Anim->Montage_GetPlayRate(Montage))
		{
			Anim->Montage_SetPlayRate(Montage, Rate);
			UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_RATE time=%.3f rate=%.2f"), Time, Rate);
		}
		if (!Boss->SyncExecutionReaction(Position, Rate)) { FadeVictory(); return; }
		FAesirExecutionCamera::Update(Player, Position);
		if (!bSampledExecution && Position >= .5f)
		{
			bSampledExecution = true;
			UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_EXECUTION_SAMPLE playing=1 position=%.3f"), Time);
		}
		if (Position >= AesirVictory::FadeAt) { FadeVictory(); return; }
	}
	else return;
	VictoryTick = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::AdvanceVictory);
}

bool AAesirCombatPrototypeGameMode::ConfirmExecution()
{
	auto* Player = Cast<ACharacter>(MatchPlayer.Get());
	auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get());
	auto* PC = Player ? Cast<APlayerController>(Player->GetController()) : nullptr;
	if (!bAwaitingExecution || !bExecutionReady || !PC || !Boss ||
		Player->GetDistanceTo(Boss) > AesirVictory::ExecutionReach || !Player->GetCharacterMovement()->IsMovingOnGround())
		return false;

	bExecutionReady = bAwaitingExecution = false;
	GetWorldTimerManager().ClearTimer(VictoryTick);
	RemoveExecutionPrompt();
	Player->DisableInput(PC);
	Player->GetCharacterMovement()->StopMovementImmediately();
	Player->GetCharacterMovement()->DisableMovement();
	auto* Combat = Player->FindComponentByClass<UAesirCombatComponent>();
	auto* Montage = Combat ? Combat->PlayConfirmedExecution() : nullptr;
	if (!Montage) { BeginFallbackFall(); return true; }

	bPresentingExecution = true;
	StageStarted = GetWorld()->GetTimeSeconds();
	ExecutionMontage = Montage;
	if (!Boss->BeginExecutionReaction(Player, 1, Montage->GetPlayLength()) || !Boss->SyncExecutionReaction(0.f, .5f))
	{
		FadeVictory();
		return true;
	}
	FAesirExecutionCamera::Begin(Player, Boss, AesirVictory::ShotTimeout);
	FAesirExecutionCamera::Update(Player, 0.f);
	VictoryTick = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::AdvanceVictory);
	return true;
}

void AAesirCombatPrototypeGameMode::BeginFallbackFall()
{
	RemoveExecutionPrompt();
	bExecutionReady = bAwaitingExecution = false;
	auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get());
	bPresentingFall = Boss && Boss->BeginUnpairedFall(AesirVictory::FallTime);
	if (bPresentingFall)
		GetWorldTimerManager().SetTimer(ResultResolutionTimer, this, &ThisClass::FadeVictory, AesirVictory::FallTime, false);
	else FadeVictory();
}

void AAesirCombatPrototypeGameMode::FadeVictory()
{
	if (bFadingVictory) return;
	bFadingVictory = true;
	bExecutionReady = bAwaitingExecution = false;
	RemoveExecutionPrompt();
	if (auto* PC = GetWorld()->GetFirstPlayerController(); PC && PC->PlayerCameraManager)
		PC->PlayerCameraManager->StartCameraFade(0.f, 1.f, AesirVictory::FadeDuration, FLinearColor::Black, false, true);
	UE_LOG(LogAesirWarden, Display, TEXT("VICTORY_FADE paired=%d"), bPresentingExecution);
	GetWorldTimerManager().SetTimer(ResultResolutionTimer, this, &ThisClass::FinishBossFall,
		AesirVictory::FadeDuration + .08f, false);
}

void AAesirCombatPrototypeGameMode::FinishBossFall()
{
	if (bPresentingExecution || bFramedKneel)
	{
		FAesirExecutionCamera::End(Cast<ACharacter>(MatchPlayer.Get()));
		ExecutionMontage.Reset();
		if (MatchPlayer.IsValid())
			if (auto* PC = Cast<APlayerController>(MatchPlayer->GetController())) MatchPlayer->EnableInput(PC);
		UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_EXECUTION_END"));
	}
	if (bPresentingExecution || bPresentingFall)
		if (auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get())) Boss->FinishExecutionReaction();
	bFramedKneel = bPresentingExecution = bPresentingFall = bFadingVictory = false;
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It) { It->EndBossCombat(false); break; }
	PresentMatchResult();
}

void AAesirCombatPrototypeGameMode::PresentMatchResult()
{
	UE_LOG(LogAesirWarden, Display, TEXT("Match ended once: result=%s boss=%s frame=%llu"),
		*UEnum::GetValueAsString(MatchResult), *GetNameSafe(MatchBoss.Get()), GFrameCounter);
	OnCombatEnded(MatchResult);
	if (MatchResult == EAesirMatchResult::Defeat)
	{
		// The camera Blueprint drives both the shot and FadeAlpha from one unscaled timeline.
		// Keep its end callback (pause and restore dilation) in sync with the faster fade.
		for (TActorIterator<ACameraActor> It(GetWorld()); It; ++It)
		{
			if (It->GetClass()->GetFName() != TEXT("BP_AesirDeathCamera_C")) continue;
			if (auto* Track = It->FindComponentByClass<UTimelineComponent>())
			{
				Track->SetPlayRate(2.f);
				UE_LOG(LogAesirWarden, Display, TEXT("Death camera: timeline=%.2fs rate=%.1f"),
					Track->GetTimelineLength(), Track->GetPlayRate());
			}
		}
	}
	if (auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0)))
		PC->PresentCombatResult(MatchResult);
	OnMatchFinished.Broadcast(MatchResult);
}

bool AAesirCombatPrototypeGameMode::CanLeaveFromPause() const
{
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0));
	return PC && PC->IsPauseMenuOpen() && UGameplayStatics::IsGamePaused(this);
}

bool AAesirCombatPrototypeGameMode::RequestReload(const FString& Options, bool bRetry)
{
	if (bTravelRequested || (MatchResult == EAesirMatchResult::None && (!Options.IsEmpty() || !CanLeaveFromPause()))) return false;
	UWorld* World = GetWorld();
	if (!World || !GEngine) return false;
	const FString Level = UWorld::RemovePIEPrefix(World->GetOutermost()->GetName());
	if (!FPackageName::IsValidLongPackageName(Level) || !FPackageName::DoesPackageExist(Level))
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Match reload: current map package %s is unavailable."), *Level);
		return false;
	}
	bTravelRequested = true;
	TravelFailureHandle = GEngine->OnTravelFailure().AddUObject(this, &ThisClass::HandleMatchTravelFailure);
	UGameplayStatics::SetGamePaused(this, false);
	if (auto* Loading = UGameInstance::GetSubsystem<UAesirLoadingScreenSubsystem>(GetGameInstance()))
		Loading->BeginReload(bRetry);
	UGameplayStatics::OpenLevel(this, FName(*Level), true, Options);
	return true;
}

void AAesirCombatPrototypeGameMode::HandleMatchTravelFailure(
	UWorld* FailedWorld, ETravelFailure::Type FailureType, const FString& Error)
{
	if (FailedWorld != GetWorld() || !bTravelRequested) return;
	bTravelRequested = false;
	if (const auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0));
		PC && PC->IsPauseMenuOpen())
		UGameplayStatics::SetGamePaused(this, true);
	if (auto* Loading = UGameInstance::GetSubsystem<UAesirLoadingScreenSubsystem>(GetGameInstance()))
		Loading->ClearOverlay();
	GEngine->OnTravelFailure().Remove(TravelFailureHandle);
	TravelFailureHandle.Reset();
	UE_LOG(LogAesirWarden, Warning, TEXT("Match reload failed (%d): %s"), static_cast<int32>(FailureType), *Error);
}

bool AAesirCombatPrototypeGameMode::RequestRetryMatch()
{
	// Absolute travel makes checkpoints single-use. A fresh menu start never inherits them.
	FString Options(TEXT("AesirRetry=1"));
	if (CanRetryBoss()) Options += TEXT("?AesirRetryGate=") + RetryGate.ToString();
	else if (CanRetryBridge()) Options += TEXT("?AesirBridge=1?AesirRetryLesson=") + RetryBridgeLesson.ToString();
	else if (CanRetryTutorial()) Options += TEXT("?AesirRetryLesson=") + RetryTutorial.ToString();
	if (CanRetryBoss() || CanRetryTutorial() || CanRetryBridge())
	{
		for (TActorIterator<AAesirCompanionAIController> It(GetWorld()); It; ++It)
			It->AppendDiscoveryCheckpoint(Options);
	}
	return RequestReload(Options, true);
}

bool AAesirCombatPrototypeGameMode::RequestRestartFromBeginning() { return RequestReload(TEXT("AesirRetry=1")); }
bool AAesirCombatPrototypeGameMode::RequestReturnToMenu() { return RequestReload(FString()); }
bool AAesirCombatPrototypeGameMode::RequestQuitMatch()
{
	if (bTravelRequested || (MatchResult == EAesirMatchResult::None && !CanLeaveFromPause())) return false;
	bTravelRequested = true;
	UKismetSystemLibrary::QuitGame(this, UGameplayStatics::GetPlayerController(this, 0), EQuitPreference::Quit, false);
	return true;
}

void AAesirCombatPrototypeGameMode::UnbindMatchDeaths()
{
	if (auto* Health = PlayerHealth.Get(true)) Health->OnDeath.RemoveDynamic(this, &ThisClass::HandlePlayerDeath);
	if (auto* Health = BossHealth.Get(true)) Health->OnDeath.RemoveDynamic(this, &ThisClass::HandleEnemyDeath);
}

void AAesirCombatPrototypeGameMode::ClearMatchBindings()
{
	UnbindMatchDeaths();
	PlayerHealth.Reset(); BossHealth.Reset(); MatchPlayer.Reset(); MatchBoss.Reset();
}

void AAesirCombatPrototypeGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (GEngine && TravelFailureHandle.IsValid())
	{
		GEngine->OnTravelFailure().Remove(TravelFailureHandle);
		TravelFailureHandle.Reset();
	}
	GetWorldTimerManager().ClearTimer(BossEncounterTimer);
	GetWorldTimerManager().ClearTimer(BridgeTimer);
	GetWorldTimerManager().ClearTimer(ResultResolutionTimer);
	GetWorldTimerManager().ClearTimer(VictoryTick);
	RemoveExecutionPrompt();
	if (bPresentingExecution || bFramedKneel)
	{
		bPresentingExecution = false;
		FAesirExecutionCamera::End(Cast<ACharacter>(MatchPlayer.Get()));
	}
	ClearMatchBindings();
	OnMatchFinished.Clear();
	Super::EndPlay(EndPlayReason);
}
