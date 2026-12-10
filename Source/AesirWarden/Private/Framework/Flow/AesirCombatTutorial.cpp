// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirCombatTutorial.h"

#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "AesirWarden.h"
#include "Abilities/AesirAttributeSet.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "EnhancedInputSubsystems.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "Tags/AesirGameplayTags.h"
#include "UObject/ConstructorHelpers.h"

#define LOCTEXT_NAMESPACE "AesirCombatTutorial"

namespace
{
const FName TutorialOpponentTag(TEXT("Aesir.TutorialOpponent"));
const FName MatchBossTag(TEXT("Aesir.MatchBoss"));
constexpr float IntroDelay = 1.0f;
constexpr float TutorialTipDuration = 5.0f;
const FLinearColor TutorialTipColor(1.0f, 0.84f, 0.58f);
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
	if (AAesirEnemyCharacter* Enemy = Opponent.Get())
	{
		if (UAesirHealthComponent* Health = Enemy->FindComponentByClass<UAesirHealthComponent>())
		{
			Health->OnHealthChanged.RemoveAll(this);
			Health->OnDeath.RemoveAll(this);
		}
	}
	Super::EndPlay(EndPlayReason);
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
	Movement->bUseControllerDesiredRotation = false;
	Movement->bOrientRotationToMovement = false;
	Movement->MaxWalkSpeed = OpponentWalkSpeed;

	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetMaxHealthAttribute(), OpponentHealth);
	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), OpponentHealth);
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
	Health->OnHealthChanged.AddUniqueDynamic(this, &ThisClass::HandleOpponentHealthChanged);
	Health->OnDeath.AddUniqueDynamic(this, &ThisClass::HandleOpponentDefeated);
	GetWorldTimerManager().ClearTimer(AwaitPlayerTimer);
	NextAttackAt = GetWorld()->GetTimeSeconds() + IntroDelay;
	SetActorTickEnabled(true);
	ShowTip();

	UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_TUTORIAL_STARTED: opponent=%s"), *Opponent->GetPathName());
}

void AAesirCombatTutorial::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!LessonPlayer.IsValid() || !Flow.IsValid() || Flow->GetFlowState() != EAesirLevelFlowState::Exploration)
	{
		return;
	}
	if (const UAesirHealthComponent* PlayerHealth = LessonPlayer->FindComponentByClass<UAesirHealthComponent>();
		!PlayerHealth || PlayerHealth->IsDead())
	{
		return;
	}

	if (!Opponent.IsValid())
	{
		// World Partition can unload the opponent if the player retreats far enough.
		LessonPlayer.Reset();
		bLandedHit = false;
		bPracticedDefense = false;
		SetActorTickEnabled(false);
		GetWorldTimerManager().SetTimer(AwaitPlayerTimer, this, &ThisClass::CheckForPlayer, 0.2f, true, 0.0f);
		return;
	}

	UpdateOpponent(DeltaSeconds);

	if (bLandedHit && !bPracticedDefense)
	{
		const UAbilitySystemComponent* ASC = LessonPlayer->GetAbilitySystemComponent();
		if (LessonPlayer->IsEvading() || (ASC && ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Blocking)))
		{
			bPracticedDefense = true;
			ShowTip();
		}
	}
	if (FVector::DistSquared2D(LessonPlayer->GetActorLocation(), OpponentHome) <= FMath::Square(OpponentLeashRadius) &&
		GetWorld()->GetTimeSeconds() >= NextTipAt)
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

	if (!bPlayerInArena || Distance > AttackRange)
	{
		Enemy->AddMovementInput(Direction);
		return;
	}

	if (GetWorld()->GetTimeSeconds() >= NextAttackAt &&
		FVector::DotProduct(Facing.Vector(), Direction) > 0.9 &&
		FMath::Abs(PlayerLocation.Z - From.Z) < 100.0 && Enemy->TryAttack())
	{
		Enemy->GetCharacterMovement()->StopMovementImmediately();
		NextAttackAt = GetWorld()->GetTimeSeconds() + AttackInterval;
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
			return FText::Format(LOCTEXT("ActionWithKey", "[{0}] {1}"), Key->GetDisplayName(), ActionName);
		}
	}
	return ActionName;
}

void AAesirCombatTutorial::ShowTip()
{
	NextTipAt = GetWorld()->GetTimeSeconds() + TutorialTipDuration + 0.6;
	if (UAesirCombatFeedbackSubsystem* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		FText Tip;
		if (!bLandedHit)
		{
			Tip = FText::Format(LOCTEXT("LandLightAttack", "靠近对手，{0}。"),
				FormatAction(LightAttackAction, LOCTEXT("LightAttack", "轻击")));
		}
		else if (!bPracticedDefense)
		{
			Tip = FText::Format(LOCTEXT("PracticeDefense", "对手挥击时，{0}或{1}。击败对手后过桥。"),
				FormatAction(GuardAction, LOCTEXT("Guard", "按住格挡")),
				FormatAction(EvadeAction, LOCTEXT("Evade", "闪避")));
		}
		else
		{
			Tip = LOCTEXT("FinishFight", "格挡或闪避后反击。击败对手后过桥。");
		}
		Feedback->OnCombatCallout.Broadcast(Tip, TutorialTipColor, TutorialTipDuration);
	}
}

void AAesirCombatTutorial::HandleOpponentHealthChanged(float CurrentHealth, float MaxHealth, float HealthDelta)
{
	if (HealthDelta < 0.0f && CurrentHealth > 0.0f && !bLandedHit)
	{
		bLandedHit = true;
		ShowTip();
	}
}

void AAesirCombatTutorial::HandleOpponentDefeated(AController* InstigatedBy, AActor* DamageCauser)
{
	if (bComplete)
	{
		return;
	}

	bComplete = true;
	SetActorTickEnabled(false);
	EntryTrigger->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ExitBlocker->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	if (UAesirCombatFeedbackSubsystem* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		Feedback->OnCombatCallout.Broadcast(LOCTEXT("TutorialComplete", "训练完成。沿石桥继续前进。"),
			TutorialTipColor, TutorialTipDuration);
	}

	UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_TUTORIAL_COMPLETED"));
	OnTutorialCompleted.Broadcast();
}

#undef LOCTEXT_NAMESPACE
