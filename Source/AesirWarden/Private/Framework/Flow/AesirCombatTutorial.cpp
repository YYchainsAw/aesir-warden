// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirCombatTutorial.h"

#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "AesirWarden.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Enemy/AesirFengMaoGuard.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "EnhancedActionKeyMapping.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputCoreTypes.h"
#include "Tags/AesirGameplayTags.h"
#include "UObject/ConstructorHelpers.h"

#define LOCTEXT_NAMESPACE "AesirCombatTutorial"

namespace
{
const FName TutorialOpponentTag(TEXT("Aesir.TutorialOpponent"));
const FName MatchBossTag(TEXT("Aesir.MatchBoss"));
constexpr float FirstCounterDelay = 1.5f;
constexpr float ShortcutHoldTime = 0.75f;
constexpr float TutorialTipDuration = 5.0f;
constexpr float GuardHealth = 100.0f;
constexpr float GuardInterval = 1.85f;
const FLinearColor TutorialTipColor(1.0f, 0.84f, 0.58f);

FText TutorialKeyLabel(const FKey& Key)
{
	if (Key == EKeys::LeftMouseButton) return LOCTEXT("MouseLeft", "鼠标左键");
	if (Key == EKeys::RightMouseButton) return LOCTEXT("MouseRight", "鼠标右键");
	if (Key == EKeys::MiddleMouseButton) return LOCTEXT("MouseMiddle", "鼠标中键");
	if (Key == EKeys::LeftShift || Key == EKeys::RightShift) return LOCTEXT("Shift", "Shift");
	if (Key == EKeys::SpaceBar) return LOCTEXT("Space", "空格");
	return Key.GetDisplayName();
}

bool TutorialKeyAvailable(const APlayerController& PC, const FKey& Key)
{
	const UEnhancedPlayerInput* Input = Cast<UEnhancedPlayerInput>(PC.PlayerInput);
	if (!Input || Input->GetEnhancedActionMappingsView().ContainsByPredicate(
		[&Key](const FEnhancedActionKeyMapping& Mapping) { return Mapping.Key == Key; }))
	{
		return false;
	}
	const auto Bound = [&Key](const UInputComponent* Component)
	{
		return Component && Component->KeyBindings.ContainsByPredicate(
			[&Key](const FInputKeyBinding& Binding) { return Binding.Chord.Key == Key; });
	};
	return !Bound(PC.InputComponent) && PC.GetPawn() && !Bound(PC.GetPawn()->InputComponent);
}
}

AAesirCombatTutorial::AAesirCombatTutorial()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
#if WITH_EDITOR
	SetIsSpatiallyLoaded(false);
#endif

	USceneComponent* SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SceneRoot->SetMobility(EComponentMobility::Static);
	SetRootComponent(SceneRoot);

	EntryTrigger = CreateDefaultSubobject<UBoxComponent>(TEXT("EntryTrigger"));
	EntryTrigger->SetupAttachment(SceneRoot);
	EntryTrigger->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	EntryTrigger->SetCollisionResponseToAllChannels(ECR_Ignore);
	EntryTrigger->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	EntryTrigger->SetGenerateOverlapEvents(true);
	EntryTrigger->SetCanEverAffectNavigation(false);

	ExitBlocker = CreateDefaultSubobject<UBoxComponent>(TEXT("ExitBlocker"));
	ExitBlocker->SetupAttachment(SceneRoot);
	ExitBlocker->SetCollisionObjectType(ECC_WorldStatic);
	ExitBlocker->SetCollisionResponseToAllChannels(ECR_Ignore);
	ExitBlocker->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	ExitBlocker->SetGenerateOverlapEvents(false);
	ExitBlocker->SetCanEverAffectNavigation(false);

	static ConstructorHelpers::FObjectFinder<UInputAction> LightAction(
		TEXT("/Game/Aesir/Input/Actions/IA_LightAttack.IA_LightAttack"));
	static ConstructorHelpers::FObjectFinder<UInputAction> BlockAction(
		TEXT("/Game/Aesir/Input/Actions/IA_Guard.IA_Guard"));
	static ConstructorHelpers::FObjectFinder<UInputAction> DodgeAction(
		TEXT("/Game/Aesir/Input/Actions/IA_Evade.IA_Evade"));
	LightAttackAction = LightAction.Object;
	GuardAction = BlockAction.Object;
	EvadeAction = DodgeAction.Object;
	UpdateVolumes();
}

void AAesirCombatTutorial::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	UpdateVolumes();
}

void AAesirCombatTutorial::UpdateVolumes()
{
	EntryTrigger->SetBoxExtent(TriggerHalfExtents.ComponentMax(FVector::OneVector));
	EntryTrigger->SetRelativeLocation(FVector(0.0, 0.0, 110.0));
	ExitBlocker->SetRelativeLocation(ExitBlockerOffset);
	ExitBlocker->SetBoxExtent(ExitBlockerHalfExtents.ComponentMax(FVector::OneVector));
	ExitBlocker->SetCollisionEnabled(!bComplete && ExitBlockerHalfExtents.GetMin() > 0.0
		? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
}

void AAesirCombatTutorial::BeginPlay()
{
	Super::BeginPlay();

	if (HasAuthority())
	{
		GetWorldTimerManager().SetTimer(AwaitPlayerTimer, this, &ThisClass::CheckForPlayer, 0.2f, true, 0.0f);
	}
}

void AAesirCombatTutorial::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(AwaitPlayerTimer);
	ReleaseOpponentProtection();
	UnbindLesson();
	if (auto* Guard = GetChallengeOpponent(); Guard && !GetWorld()->bIsTearingDown)
	{
		Guard->Destroy();
	}
	Super::EndPlay(EndPlayReason);
}

void AAesirCombatTutorial::UnbindLesson()
{
	if (UAbilitySystemComponent* ASC = LessonPlayer.IsValid() ? LessonPlayer->GetAbilitySystemComponent() : nullptr)
	{
		const FGameplayTag GuardEvents[] = {
			AesirGameplayTags::Event_Player_Guard_Blocked, AesirGameplayTags::Event_Player_Guard_Perfect
		};
		for (const FGameplayTag& Tag : GuardEvents)
		{
			if (FGameplayEventMulticastDelegate* Delegate = ASC->GenericGameplayEventCallbacks.Find(Tag))
			{
				Delegate->RemoveAll(this);
			}
		}
	}
	if (AAesirEnemyCharacter* Enemy = Opponent.Get())
	{
		if (auto* Combat = Enemy->FindComponentByClass<UAesirCombatComponent>())
			Combat->SetDuelTarget(nullptr);
		if (UAesirHealthComponent* Health = Enemy->FindComponentByClass<UAesirHealthComponent>())
		{
			Health->OnHealthChanged.RemoveAll(this);
			Health->OnDeath.RemoveAll(this);
		}
	}
	LessonPlayer.Reset();
}

bool AAesirCombatTutorial::PrepareOpponent()
{
	if (Opponent.IsValid())
	{
		return true;
	}

	AAesirEnemyCharacter* Enemy = TrainingOpponent.Get();
	if (!IsValid(Enemy) || Enemy->GetWorld() != GetWorld())
	{
		Enemy = nullptr;
		for (TActorIterator<AAesirEnemyCharacter> It(GetWorld()); It; ++It)
		{
			if (It->ActorHasTag(TutorialOpponentTag))
			{
				if (Enemy)
				{
					return false;
				}
				Enemy = *It;
			}
		}
	}

	if (!ConfigureOpponent(Enemy)) return false;
	if (Enemy->IsA<AAesirFengMaoGuard>()) Challenge = EChallenge::Queued;
	return true;
}

float AAesirCombatTutorial::GetRoundHealth() const
{
	return Challenge == EChallenge::Fighting ? GuardHealth : OpponentHealth;
}

AAesirEnemyCharacter* AAesirCombatTutorial::GetChallengeOpponent() const
{
	return Challenge == EChallenge::Fighting ? Opponent.Get() : nullptr;
}

bool AAesirCombatTutorial::ConfigureOpponent(AAesirEnemyCharacter* Enemy)
{
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (!IsValid(Enemy) || !Enemy->HasActorBegunPlay() || Enemy->IsDead() ||
		Enemy->ActorHasTag(MatchBossTag) || (Mode && Mode->GetMatchBoss() == Enemy) ||
		(Enemy->GetController() && !Cast<AAIController>(Enemy->GetController())))
	{
		return false;
	}

	UAbilitySystemComponent* EnemyASC = Enemy->GetAbilitySystemComponent();
	UAesirHealthComponent* Health = Enemy->FindComponentByClass<UAesirHealthComponent>();
	UAesirCombatComponent* Combat = Enemy->FindComponentByClass<UAesirCombatComponent>();
	if (!EnemyASC || !Health || !Combat)
	{
		return false;
	}

	// The original trainer is driven by the lesson. Feng Mao retains his behavior tree.
	if (auto* Guard = Cast<AAesirFengMaoGuard>(Enemy))
	{
		if (!Guard->IsReady()) return false;
		Guard->LeashRadius = OpponentLeashRadius;
	}
	else
	{
		Enemy->AutoPossessAI = EAutoPossessAI::Disabled;
		if (AAIController* ExistingController = Cast<AAIController>(Enemy->GetController()))
		{
			ExistingController->StopMovement();
			ExistingController->UnPossess();
			ExistingController->Destroy();
		}
		EnemyASC->CancelAllAbilities();
		Combat->CancelAttack();

		UCharacterMovementComponent* Movement = Enemy->GetCharacterMovement();
		Movement->StopMovementImmediately();
		Movement->bRunPhysicsWithNoController = true;
		// A pawn spawned without an AI controller may have skipped its initial movement mode.
		if (Movement->MovementMode == MOVE_None)
		{
			Movement->SetDefaultMovementMode();
		}
		Movement->bUseControllerDesiredRotation = false;
		Movement->bOrientRotationToMovement = false;
		Movement->MaxWalkSpeed = Challenge == EChallenge::Fighting ? OpponentWalkSpeed * 1.4f : OpponentWalkSpeed;
	}

	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetMaxHealthAttribute(), GetRoundHealth());
	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), GetRoundHealth());
	Health->SynchronizeHealthFromGAS(Enemy->GetGASHealth(), Enemy->GetGASMaxHealth());
	EnemyASC->AddLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	ProtectedOpponentASC = EnemyASC;
	Opponent = Enemy;
	OpponentHome = Enemy->GetActorLocation();
	return true;
}

void AAesirCombatTutorial::ReleaseOpponentProtection()
{
	if (UAbilitySystemComponent* EnemyASC = ProtectedOpponentASC.Get())
	{
		EnemyASC->RemoveLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	}
	ProtectedOpponentASC.Reset();
}

void AAesirCombatTutorial::CheckForPlayer()
{
	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || bComplete)
	{
		return;
	}
	if (!Flow.IsValid())
	{
		for (TActorIterator<AAesirLevelFlowDirector> It(World); It; ++It)
		{
			Flow = *It;
			break;
		}
	}

	// Keep the authored enemy idle and intact even if it loads before the player arrives.
	const bool bOpponentReady = PrepareOpponent();
	if (!Flow.IsValid() || Flow->GetFlowState() != EAesirLevelFlowState::Exploration)
	{
		return;
	}

	const APlayerController* Controller = World->GetFirstPlayerController();
	AAesirPlayerCharacter* Player = Controller && Controller->IsLocalPlayerController()
		? Cast<AAesirPlayerCharacter>(Controller->GetPawn()) : nullptr;
	if (IsValid(Player) && EntryTrigger->IsOverlappingComponent(Player->GetCapsuleComponent()))
	{
		if (bOpponentReady)
		{
			StartLesson(*Player);
		}
		else if (!bLoggedUnavailable)
		{
			bLoggedUnavailable = true;
			UE_LOG(LogAesirWarden, Warning, TEXT("COMBAT_TUTORIAL_UNAVAILABLE: no ready designated opponent for %s"), *GetPathName());
		}
	}
}

void AAesirCombatTutorial::StartLesson(AAesirPlayerCharacter& Player)
{
	UAesirHealthComponent* Health = Opponent->FindComponentByClass<UAesirHealthComponent>();
	if (!Health || Health->IsDead())
	{
		return;
	}

	ReleaseOpponentProtection();
	LessonPlayer = &Player;
	// Alice follows the player through this arena and must survive to open the drop gate.
	if (auto* Combat = Opponent->FindComponentByClass<UAesirCombatComponent>())
		Combat->SetDuelTarget(&Player);
	if (UAbilitySystemComponent* ASC = Player.GetAbilitySystemComponent())
	{
		ASC->GenericGameplayEventCallbacks.FindOrAdd(AesirGameplayTags::Event_Player_Guard_Blocked)
			.AddUObject(this, &ThisClass::HandleGuard);
		ASC->GenericGameplayEventCallbacks.FindOrAdd(AesirGameplayTags::Event_Player_Guard_Perfect)
			.AddUObject(this, &ThisClass::HandleGuard);
	}
	Health->OnHealthChanged.AddUniqueDynamic(this, &ThisClass::HandleOpponentHealthChanged);
	Health->OnDeath.AddUniqueDynamic(this, &ThisClass::HandleOpponentDefeated);
	GetWorldTimerManager().ClearTimer(AwaitPlayerTimer);
	SetActorTickEnabled(true);
	ResetPractice();

	UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_TUTORIAL_STARTED: opponent=%s"), *Opponent->GetPathName());
}

void AAesirCombatTutorial::ResetPractice()
{
	bWaitForRelease = true;
	bLandedHit = false;
	if (auto* Guard = Cast<AAesirFengMaoGuard>(Opponent.Get()))
		Guard->ResetGuard(Challenge != EChallenge::Fighting);
	if (Challenge == EChallenge::Fighting)
	{
		NextAttackAt = GetWorld()->GetTimeSeconds() + 0.95;
	}
	bPracticedDefense = false;
	HealthAtSwingStart = 0.0f;
	bEvadedDuringSwing = false;
	ShowTip();
}

bool AAesirCombatTutorial::UpdateShortcuts(bool bInArena)
{
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(LessonPlayer->GetController());
	if (!bInArena || !PC || !PC->IsLocalPlayerController() || PC->GetPawn() != LessonPlayer.Get() ||
		!PC->PlayerInput || !LessonPlayer->InputComponent || !PC->InputEnabled() || !LessonPlayer->InputEnabled() || PC->IsPaused() ||
		PC->IsCompanionChatOpen() || PC->IsMoveInputIgnored() || PC->IsLookInputIgnored())
	{
		bWaitForRelease = true;
		return false;
	}
	const bool bToggle = ChallengeKey.IsValid() && PC->IsInputKeyDown(ChallengeKey);
	if (bToggle && !bChallengeKeyHeld && (Challenge == EChallenge::Off || Challenge == EChallenge::Queued)
		&& TutorialKeyAvailable(*PC, ChallengeKey))
	{
		Challenge = IsGuardChallengeQueued() ? EChallenge::Off : EChallenge::Queued;
		ShowTip();
		UE_LOG(LogAesirWarden, Display, TEXT("GUARD_CHALLENGE_QUEUED enabled=%d"), IsGuardChallengeQueued());
	}
	bChallengeKeyHeld = bToggle;
	const bool bRetry = RetryKey.IsValid() && PC->IsInputKeyDown(RetryKey);
	const bool bSkip = SkipKey.IsValid() && PC->IsInputKeyDown(SkipKey);
	if (bRetry == bSkip)
	{
		// Both keys together cancel. A fresh press is required after re-entry or a restart.
		bWaitForRelease = bRetry;
		return false;
	}
	const FKey& Key = bSkip ? SkipKey : RetryKey;
	if (bWaitForRelease || PC->GetInputKeyTimeDown(Key) < ShortcutHoldTime)
	{
		return false;
	}
	bWaitForRelease = true;
	return TutorialKeyAvailable(*PC, Key) && ApplyShortcut(bSkip);
}

bool AAesirCombatTutorial::ApplyShortcut(bool bSkip)
{
	if (!IsActive()) return false;
	AAesirEnemyCharacter* Enemy = Opponent.Get();
	AAesirPlayerCharacter* Player = LessonPlayer.Get();
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (Enemy->IsDead() || Enemy->ActorHasTag(MatchBossTag) || (Mode && Mode->GetMatchBoss() == Enemy) ||
		(GetChallengeOpponent() != Enemy && TrainingOpponent.Get() != Enemy && !Enemy->ActorHasTag(TutorialOpponentTag)))
	{
		return false;
	}
	UAbilitySystemComponent* EnemyASC = Enemy->GetAbilitySystemComponent();
	UAbilitySystemComponent* PlayerASC = Player->GetAbilitySystemComponent();
	UAesirHealthComponent* Health = Enemy->FindComponentByClass<UAesirHealthComponent>();
	if (!PlayerASC || !EnemyASC || !Health || Player->GetGASHealth() <= 0.0f) return false;

	// CancelAttack closes active windows with a final sweep. Protect both actors during that sweep.
	PlayerASC->AddLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	EnemyASC->AddLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	if (auto* Combat = Enemy->FindComponentByClass<UAesirCombatComponent>()) Combat->CancelAttack();
	if (auto* Combat = Player->FindComponentByClass<UAesirCombatComponent>()) Combat->CancelAttack();
	EnemyASC->RemoveLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	PlayerASC->RemoveLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	Player->HandleGuardReleased();
	Enemy->GetCharacterMovement()->StopMovementImmediately();
	if (bSkip)
	{
		if (auto* Targeting = Player->FindComponentByClass<UAesirTargetingComponent>();
			Targeting && Targeting->GetCurrentTarget() == Enemy)
		{
			Targeting->ClearTarget();
		}
		// Despawn the training actor without damage, kill credit or a death event.
		Enemy->SetActorEnableCollision(false);
		Enemy->Destroy();
		FinishLesson(true);
		return true;
	}

	AesirEncounter::RestorePlayer(*Player);
	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), GetRoundHealth());
	Health->SynchronizeHealthFromGAS(Enemy->GetGASHealth(), Enemy->GetGASMaxHealth());
	if (auto* Poise = Enemy->FindComponentByClass<UAesirPoiseComponent>()) Poise->ResetPoise();
	if (auto* State = Enemy->FindComponentByClass<UAesirCombatStateComponent>())
	{
		State->SetCombatState(EAesirCombatState::Combat);
	}
	ResetPractice();
	UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_TUTORIAL_RESTARTED"));
	return true;
}

void AAesirCombatTutorial::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!LessonPlayer.IsValid() || !Flow.IsValid() || Flow->GetFlowState() != EAesirLevelFlowState::Exploration)
	{
		bWaitForRelease = true;
		return;
	}
	const UAesirHealthComponent* PlayerHealth = LessonPlayer->FindComponentByClass<UAesirHealthComponent>();
	if (!PlayerHealth || PlayerHealth->IsDead())
	{
		bWaitForRelease = true;
		return;
	}

	if (!Opponent.IsValid())
	{
		if (Challenge == EChallenge::Incoming || Challenge == EChallenge::Fighting)
		{
			// The optional round must never leave the bridge locked.
			FinishLesson(true);
			return;
		}
		// World Partition can unload the opponent if the player retreats far enough.
		UnbindLesson();
		SetActorTickEnabled(false);
		GetWorldTimerManager().SetTimer(AwaitPlayerTimer, this, &ThisClass::CheckForPlayer, 0.2f, true, 0.0f);
		return;
	}

	if (Challenge == EChallenge::Incoming)
	{
		if (GetWorld()->GetTimeSeconds() >= GuardArrivalAt) SpawnGuard();
		return;
	}

	// The entry trigger reaches beyond the opponent's leash. Accept the
	// displayed shortcuts immediately, without extending its chase radius.
	const bool bInArena = EntryTrigger->IsOverlappingComponent(LessonPlayer->GetCapsuleComponent()) ||
		FVector::DistSquared(LessonPlayer->GetActorLocation(), OpponentHome) <= FMath::Square(OpponentLeashRadius);
	if (UpdateShortcuts(bInArena)) return;
	if (!bPracticedDefense && HealthAtSwingStart > 0.0f)
	{
		if (const UAesirCombatComponent* Combat = Opponent->FindComponentByClass<UAesirCombatComponent>())
		{
			ObserveEvade(Combat->IsAttacking(), Combat->IsDamageWindowActive(),
				LessonPlayer->IsEvading() && PlayerHealth->IsInvulnerable(), PlayerHealth->GetCurrentHealth());
		}
	}
	if (Opponent->IsA<AAesirFengMaoGuard>())
	{
		if (!bPracticedDefense && HealthAtSwingStart <= 0.f && Opponent->IsAttacking())
			HealthAtSwingStart = PlayerHealth->GetCurrentHealth();
	}
	else UpdateOpponent(DeltaSeconds);
	if (bInArena && GetWorld()->GetTimeSeconds() >= NextTipAt)
	{
		ShowTip();
	}
}

void AAesirCombatTutorial::UpdateOpponent(float DeltaSeconds)
{
	AAesirEnemyCharacter* Enemy = Opponent.Get();
	if (Enemy->IsDead() || Enemy->IsStunned() || Enemy->IsAttacking())
	{
		return;
	}

	const FVector From = Enemy->GetActorLocation();
	const FVector PlayerLocation = LessonPlayer->GetActorLocation();
	const bool bPlayerInArena = FVector::DistSquared2D(PlayerLocation, OpponentHome) <= FMath::Square(OpponentLeashRadius);
	const FVector To = bPlayerInArena ? PlayerLocation : OpponentHome;
	const FVector Direction = (To - From).GetSafeNormal2D();
	const double Distance = FVector::Dist2D(To, From);
	if (Direction.IsNearlyZero() || (!bPlayerInArena && Distance < 75.0))
	{
		return;
	}
	const FRotator Facing = FMath::RInterpConstantTo(Enemy->GetActorRotation(), Direction.Rotation(), DeltaSeconds, 300.0f);
	Enemy->SetActorRotation(Facing);

	// The placed fighter and the player can have differently scaled capsules.
	// Measure height from their feet, and allow room for contact between capsules.
	const UCapsuleComponent* Body = Enemy->GetCapsuleComponent();
	const UCapsuleComponent* Hero = LessonPlayer->GetCapsuleComponent();
	const double Reach = FMath::Max<double>(AttackRange, Body->GetScaledCapsuleRadius() + Hero->GetScaledCapsuleRadius() + 12.f);
	const double FeetDelta = From.Z - Body->GetScaledCapsuleHalfHeight() - (PlayerLocation.Z - Hero->GetScaledCapsuleHalfHeight());
	if (!bPlayerInArena || Distance > Reach)
	{
		Enemy->AddMovementInput(Direction);
		return;
	}

	const bool bGuard = Challenge == EChallenge::Fighting;
	if ((bGuard || bLandedHit) && GetWorld()->GetTimeSeconds() >= NextAttackAt &&
		FVector::DotProduct(Facing.Vector(), Direction) > 0.9 &&
		FMath::Abs(FeetDelta) < 100.0 && Enemy->TryAttack())
	{
		Enemy->GetCharacterMovement()->StopMovementImmediately();
		NextAttackAt = GetWorld()->GetTimeSeconds() + (bGuard ? GuardInterval : AttackInterval);
		if (bGuard)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("GUARD_CHALLENGE_ATTACK range=%.1f"), Distance);
		}
		// Only arm a dodge check for a close, facing attack actually started against this player.
		if (!bPracticedDefense)
		{
			HealthAtSwingStart = LessonPlayer->GetGASHealth();
			bEvadedDuringSwing = false;
		}
	}
}

void AAesirCombatTutorial::HandleGuard(const FGameplayEventData* Event)
{
	if (!IsActive() || !bLandedHit || bPracticedDefense || !Event ||
		Event->Instigator.Get() != Opponent.Get() || Event->Target.Get() != LessonPlayer.Get())
	{
		return;
	}

	bPracticedDefense = true;
	// The regular block or perfect guard callout uses the same HUD slot for up to 0.85 s.
	NextTipAt = GetWorld()->GetTimeSeconds() + 0.9;
}

void AAesirCombatTutorial::ObserveEvade(bool bAttacking, bool bDamageWindow, bool bEvadingWithImmunity, float PlayerHealth)
{
	// Invulnerability suppresses the hit before GAS emits an event. Wait for the window's
	// final sweep before crediting an overlap, since a late hit can still land in this swing.
	if (PlayerHealth < HealthAtSwingStart)
	{
		HealthAtSwingStart = 0.0f;
		bEvadedDuringSwing = false;
		return;
	}
	if (bDamageWindow)
	{
		bEvadedDuringSwing |= bEvadingWithImmunity;
		return;
	}
	if (bEvadedDuringSwing)
	{
		bPracticedDefense = true;
		NextTipAt = 0.0;
	}
	if (!bAttacking || bEvadedDuringSwing)
	{
		HealthAtSwingStart = 0.0f;
	}
}

FText AAesirCombatTutorial::FormatAction(const UInputAction* Action, const FText& ActionName) const
{
	const APlayerController* PC = LessonPlayer.IsValid() ? Cast<APlayerController>(LessonPlayer->GetController()) : nullptr;
	const ULocalPlayer* LocalPlayer = PC ? PC->GetLocalPlayer() : nullptr;
	const UEnhancedInputLocalPlayerSubsystem* Input =
		LocalPlayer ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	if (Input && Action)
	{
		const TArray<FKey> Mappings = Input->QueryKeysMappedToAction(Action);
		const FKey* Key = Mappings.FindByPredicate([](const FKey& Candidate)
		{
			return Candidate.IsValid() && !Candidate.IsGamepadKey();
		});
		if (!Key)
		{
			Key = Mappings.FindByPredicate([](const FKey& Candidate) { return Candidate.IsValid(); });
		}
		if (Key)
		{
			return FText::Format(LOCTEXT("ActionWithKey", "[{0}] {1}"), TutorialKeyLabel(*Key), ActionName);
		}
	}
	return ActionName;
}

void AAesirCombatTutorial::ShowTip()
{
	if (!IsActive()) return;
	NextTipAt = GetWorld()->GetTimeSeconds() + TutorialTipDuration + 0.6;
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(LessonPlayer->GetController());
	const auto PickKey = [PC](const FKey& Preferred, const FKey& Alternate)
	{
		if (PC && TutorialKeyAvailable(*PC, Preferred)) return Preferred;
		if (PC && TutorialKeyAvailable(*PC, Alternate)) return Alternate;
		return FKey();
	};
	ChallengeKey = Challenge == EChallenge::Fighting ? FKey() : PickKey(EKeys::G, EKeys::J);
	const FKey NewRetryKey = PickKey(EKeys::R, EKeys::Y);
	const FKey NewSkipKey = PickKey(EKeys::K, EKeys::L);
	if (NewRetryKey != RetryKey || NewSkipKey != SkipKey)
	{
		bWaitForRelease = true;
		RetryKey = NewRetryKey;
		SkipKey = NewSkipKey;
	}
	if (UAesirCombatFeedbackSubsystem* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		FText Tip;
		if (Challenge == EChallenge::Fighting)
		{
			Tip = FText::Format(LOCTEXT("GuardFight", "桥头守卫  2/2　{0} / {1}　躲开挥击，趁收招反击。"),
				FText::AsNumber(FMath::CeilToInt(Opponent->GetGASHealth())), FText::AsNumber(FMath::RoundToInt(GuardHealth)));
		}
		else if (!bLandedHit)
		{
			Tip = FText::Format(LOCTEXT("LandLightAttack", "靠近对手，用{0}命中一次。"),
				FormatAction(LightAttackAction, LOCTEXT("LightAttack", "轻击")));
		}
		else if (!bPracticedDefense)
		{
			Tip = FText::Format(LOCTEXT("PracticeDefense", "对手挥击时，按住{0}或{1}。"),
				FormatAction(GuardAction, LOCTEXT("Guard", "格挡")),
				FormatAction(EvadeAction, LOCTEXT("Evade", "闪避")));
		}
		else
		{
			Tip = FText::Format(LOCTEXT("FinishFight", "防守成功！用{0}反击，击败对手。"),
				FormatAction(LightAttackAction, LOCTEXT("LightAttack", "轻击")));
		}
		if (ChallengeKey.IsValid())
		{
			Tip = FText::Format(IsGuardChallengeQueued()
				? LOCTEXT("GuardCancel", "{0}　[{1}] 跳过第二轮")
				: LOCTEXT("GuardEnable", "{0}　[{1}] 开启第二轮"),
				Tip, TutorialKeyLabel(ChallengeKey));
		}
		if (RetryKey.IsValid() || SkipKey.IsValid())
		{
			const FText Retry = RetryKey.IsValid()
				? FText::Format(LOCTEXT("Retry", "[{0}] 重练"), TutorialKeyLabel(RetryKey)) : FText::GetEmpty();
			const FText Skip = SkipKey.IsValid()
				? FText::Format(LOCTEXT("Skip", "[{0}] 跳过"), TutorialKeyLabel(SkipKey)) : FText::GetEmpty();
			Tip = FText::Format(LOCTEXT("Shortcuts", "{0}\n长按 0.75 秒  {1}  {2}"), Tip, Retry, Skip);
		}
		Feedback->OnCombatCallout.Broadcast(Tip, TutorialTipColor, TutorialTipDuration);
	}
}

void AAesirCombatTutorial::HandleOpponentHealthChanged(float CurrentHealth, float MaxHealth, float HealthDelta)
{
	if (Challenge == EChallenge::Fighting)
	{
		if (HealthDelta < 0.0f && CurrentHealth > 0.0f)
		{
			NextTipAt = GetWorld()->GetTimeSeconds() + 0.25;
		}
		return;
	}
	if (HealthDelta < 0.0f && CurrentHealth > 0.0f && !bLandedHit)
	{
		bLandedHit = true;
		NextAttackAt = GetWorld()->GetTimeSeconds() + FirstCounterDelay;
		if (auto* Guard = Cast<AAesirFengMaoGuard>(Opponent.Get())) Guard->AllowCounter(FirstCounterDelay);
		ShowTip();
	}
}

void AAesirCombatTutorial::HandleOpponentDefeated(AController* InstigatedBy, AActor* DamageCauser)
{
	if (IsGuardChallengeQueued() && IsActive())
	{
		// Let the fatal sweep and its animation finish before spawning a new target.
		Challenge = EChallenge::Incoming;
		GuardArrivalAt = GetWorld()->GetTimeSeconds() + 1.0;
		Opponent->SetActorEnableCollision(false);
		if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			Feedback->OnCombatCallout.Broadcast(LOCTEXT("GuardArrival", "桥头守卫来了，准备迎战！"), TutorialTipColor, 1.0f);
		}
		return;
	}
	if (Challenge == EChallenge::Fighting)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("GUARD_CHALLENGE_DEFEATED"));
		Opponent->SetActorEnableCollision(false);
		Opponent->SetLifeSpan(3.0f);
	}
	FinishLesson(false);
}

void AAesirCombatTutorial::SpawnGuard()
{
	AAesirEnemyCharacter* First = Opponent.Get();
	AAesirPlayerCharacter* Player = LessonPlayer.Get();
	FVector SpawnPoint = OpponentHome;
	if (First->IsA<AAesirFengMaoGuard>())
	{
		// Bring the reinforcement in from the side, clear of the player's previous swing.
		const auto* Capsule = First->GetCapsuleComponent();
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(GuardArrival), false, First);
		for (float Side : {1.f, -1.f})
		{
			const FVector Offset = OpponentHome + GetActorRightVector() * (Side * 260.f);
			FHitResult Floor;
			if (!GetWorld()->LineTraceSingleByChannel(Floor, Offset, Offset - FVector::UpVector * 185.f, ECC_Pawn, Query) ||
				Floor.ImpactNormal.Z < .72f) continue;
			const FVector Point = Floor.ImpactPoint + FVector::UpVector * (Capsule->GetScaledCapsuleHalfHeight() + 5.f);
			if (FVector::Dist2D(Point, Player->GetActorLocation()) < 220.f ||
				GetWorld()->OverlapBlockingTestByChannel(Point, FQuat::Identity, ECC_Pawn, Capsule->GetCollisionShape(), Query)) continue;
			SpawnPoint = Point;
			break;
		}
	}
	const FRotator Facing = (Player->GetActorLocation() - SpawnPoint).GetSafeNormal2D().Rotation();
	const FTransform SpawnTransform(Facing, SpawnPoint, First->GetActorScale3D());
	// Reuse the class, not the dead actor's ASC, status tags or delegates.
	auto* Guard = GetWorld()->SpawnActorDeferred<AAesirEnemyCharacter>(
		First->GetClass(), SpawnTransform, this, nullptr,
		ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding,
		ESpawnActorScaleMethod::OverrideRootScale);
	if (Guard)
	{
		if (!Guard->IsA<AAesirFengMaoGuard>()) Guard->AutoPossessAI = EAutoPossessAI::Disabled;
		Guard->FinishSpawning(SpawnTransform);
	}
	UnbindLesson();
	First->Destroy();
	Challenge = EChallenge::Fighting;
	if (!ConfigureOpponent(Guard))
	{
		if (IsValid(Guard)) Guard->Destroy();
		UE_LOG(LogAesirWarden, Warning, TEXT("GUARD_CHALLENGE_UNAVAILABLE: opening the bridge"));
		Challenge = EChallenge::Off;
		LessonPlayer = Player;
		FinishLesson(true);
		return;
	}
	StartLesson(*Player);
	UE_LOG(LogAesirWarden, Display, TEXT("GUARD_CHALLENGE_START hp=%.1f distance=%.1f mode=%d scale=%.2f radius=%.1f halfHeight=%.1f"),
		Guard->GetGASHealth(), Guard->GetDistanceTo(Player), int32(Guard->GetCharacterMovement()->MovementMode),
		Guard->GetActorScale3D().Z, Guard->GetCapsuleComponent()->GetScaledCapsuleRadius(),
		Guard->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

void AAesirCombatTutorial::FinishLesson(bool bSkipped)
{
	if (bComplete)
	{
		return;
	}

	bComplete = true;
	SetActorTickEnabled(false);
	EntryTrigger->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ExitBlocker->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	if (AAesirPlayerCharacter* Player = LessonPlayer.Get())
	{
		AesirEncounter::RestorePlayer(*Player);
	}
	UnbindLesson();

	if (UAesirCombatFeedbackSubsystem* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		const FText Tip = bSkipped ? LOCTEXT("TutorialSkipped", "已跳过练习。沿石桥继续前进。")
			: Challenge == EChallenge::Fighting ? LOCTEXT("GuardDefeated", "守卫已倒下，体力已恢复。沿石桥继续前进。")
			: bPracticedDefense
			? LOCTEXT("TutorialComplete", "攻防练习完成。沿石桥继续前进。")
			: LOCTEXT("TutorialSkippedDefense", "已击败对手。沿石桥继续前进。");
		// Leave room for the bridge sign just beyond the lesson exit.
		Feedback->OnCombatCallout.Broadcast(Tip, TutorialTipColor, 2.25f);
	}

	UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_TUTORIAL_COMPLETED: defense=%s outcome=%s"),
		bPracticedDefense ? TEXT("success") : TEXT("skipped"), bSkipped ? TEXT("skipped") : TEXT("defeated"));
	Challenge = EChallenge::Off;
	OnTutorialCompleted.Broadcast();
}

#undef LOCTEXT_NAMESPACE
