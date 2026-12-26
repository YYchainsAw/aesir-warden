// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirCombatTutorial.h"
#include "Audio/AesirEncounterAudioSubsystem.h"

#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "AesirWarden.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Enemy/AesirFengMaoGuard.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "EnhancedActionKeyMapping.h"
#include "EnhancedPlayerInput.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Tags/AesirGameplayTags.h"

namespace
{
const FName TutorialOpponentTag(TEXT("Aesir.TutorialOpponent"));
const FName MatchBossTag(TEXT("Aesir.MatchBoss"));
constexpr float FirstCounterDelay = 1.5f;
constexpr float ShortcutHoldTime = 0.75f;
constexpr float GuardHealth = 100.0f;
constexpr float GuardInterval = 1.85f;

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

	if (HasAuthority() && !bComplete)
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

void AAesirCombatTutorial::RestoreCompletedLesson()
{
	if (bComplete || !HasAuthority()) return;
	bComplete = true;
	GetWorldTimerManager().ClearTimer(AwaitPlayerTimer);
	SetActorTickEnabled(false);
	EntryTrigger->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ExitBlocker->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ReleaseOpponentProtection();
	UnbindLesson();
	AAesirEnemyCharacter* Enemy = Opponent.IsValid() ? Opponent.Get() : FindTrainingOpponent();
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (IsValid(Enemy) && !Enemy->ActorHasTag(MatchBossTag) && (!Mode || Mode->GetMatchBoss() != Enemy))
	{
		Enemy->Destroy();
	}
	Opponent.Reset();
	Challenge = EChallenge::Off;
}

AAesirEnemyCharacter* AAesirCombatTutorial::FindTrainingOpponent() const
{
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
					return nullptr;
				}
				Enemy = *It;
			}
		}
	}

	return Enemy;
}

bool AAesirCombatTutorial::PrepareOpponent()
{
	if (Opponent.IsValid()) return true;
	AAesirEnemyCharacter* Enemy = FindTrainingOpponent();
	if (!ConfigureOpponent(Enemy)) return false;
	if (Enemy->IsA<AAesirFengMaoGuard>()) Challenge = EChallenge::Queued;
	return true;
}

float AAesirCombatTutorial::GetRoundHealth() const
{
	return Challenge == EChallenge::Fighting ? GuardHealth : OpponentHealth;
}

AAesirEnemyCharacter* AAesirCombatTutorial::GetActiveOpponent() const
{
	return IsActive() ? Opponent.Get() : nullptr;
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
	bInLessonArea = true;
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
	RefreshShortcutKeys();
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
	bInLessonArea = EntryTrigger->IsOverlappingComponent(LessonPlayer->GetCapsuleComponent()) ||
		FVector::DistSquared(LessonPlayer->GetActorLocation(), OpponentHome) <= FMath::Square(OpponentLeashRadius);
	if (bInLessonArea && GetWorld()->GetTimeSeconds() >= NextShortcutRefresh) RefreshShortcutKeys();
	if (UpdateShortcuts(bInLessonArea)) return;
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
	}
	if (!bAttacking || bEvadedDuringSwing)
	{
		HealthAtSwingStart = 0.0f;
	}
}

AAesirCombatTutorial::EFocus AAesirCombatTutorial::GetGuideFocus() const
{
	if (!IsActive() || !bInLessonArea) return EFocus::None;
	if (Challenge == EChallenge::Incoming) return EFocus::Incoming;
	if (Challenge == EChallenge::Fighting) return EFocus::Duel;
	if (!bLandedHit) return EFocus::Strike;
	return bPracticedDefense ? EFocus::Finish : EFocus::Defend;
}

void AAesirCombatTutorial::RefreshShortcutKeys()
{
	if (!IsActive()) return;
	NextShortcutRefresh = GetWorld()->GetTimeSeconds() + 1.0;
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
}

void AAesirCombatTutorial::HandleOpponentHealthChanged(float CurrentHealth, float MaxHealth, float HealthDelta)
{
	if (Challenge == EChallenge::Fighting) return;
	if (HealthDelta < 0.0f && CurrentHealth > 0.0f && !bLandedHit)
	{
		bLandedHit = true;
		NextAttackAt = GetWorld()->GetTimeSeconds() + FirstCounterDelay;
		if (auto* Guard = Cast<AAesirFengMaoGuard>(Opponent.Get())) Guard->AllowCounter(FirstCounterDelay);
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
		return;
	}
	if (Challenge == EChallenge::Fighting)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("GUARD_CHALLENGE_DEFEATED"));
		Opponent->SetActorEnableCollision(false);
		if (!Opponent->IsA<AAesirFengMaoGuard>()) Opponent->SetLifeSpan(3.0f);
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
	// The guard owns its death animation and lingering particles, even as round two starts.
	if (!First->IsA<AAesirFengMaoGuard>()) First->Destroy();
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

	if (!bSkipped) UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIReady);
	UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_TUTORIAL_COMPLETED: defense=%s outcome=%s"),
		bPracticedDefense ? TEXT("success") : TEXT("skipped"), bSkipped ? TEXT("skipped") : TEXT("defeated"));
	Challenge = EChallenge::Off;
	OnTutorialCompleted.Broadcast();
}
