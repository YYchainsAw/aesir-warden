#include "Characters/Enemy/AesirFengMaoGuard.h"

#include "AesirWarden.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BrainComponent.h"
#include "Navigation/PathFollowingComponent.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/PointLightComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"

AAesirFengMaoGuard::AAesirFengMaoGuard()
{
	AIControllerClass = AAesirFengMaoController::StaticClass();
	GetCapsuleComponent()->InitCapsuleSize(42.f, 95.f);
	GetMesh()->SetRelativeLocationAndRotation(FVector(0, 0, -97), FRotator(0, -90, 0));
	GetMesh()->ComponentTags.AddUnique(TEXT("Weapon"));
	GetMesh()->SetAnimInstanceClass(UAesirFengMaoAnim::StaticClass());
	GetCharacterMovement()->MaxWalkSpeed = 315.f;
}

void AAesirFengMaoGuard::BeginPlay()
{
	Super::BeginPlay();
	FindComponentByClass<UAesirCombatComponent>()->OnAttackStateChanged.AddUniqueDynamic(
		this, &ThisClass::OnAttackChanged);
	auto* Health = FindComponentByClass<UAesirHealthComponent>();
	Health->OnHealthChanged.AddUniqueDynamic(this, &ThisClass::OnWounded);
	Health->OnDeath.AddUniqueDynamic(this, &ThisClass::OnDefeated);
	// The cave entrance is strongly backlit. Keep the head and weapon readable at close range.
	auto* Fill = NewObject<UPointLightComponent>(this, TEXT("GuardFill"));
	Fill->SetupAttachment(GetRootComponent());
	Fill->SetRelativeLocation(FVector(86, -65, 108));
	Fill->SetCastShadows(false);
	Fill->SetAttenuationRadius(205.f);
	Fill->SetLightColor(FLinearColor(1.f, .75f, .49f));
	Fill->SetIntensity(1250.f);
	Fill->RegisterComponent();
	ResetGuard(ActorHasTag(TEXT("Aesir.TutorialOpponent")));
}

bool AAesirFengMaoGuard::IsReady() const
{
	const auto* AI = Cast<AAesirFengMaoController>(GetController());
	const auto* Combat = FindComponentByClass<UAesirCombatComponent>();
	return AI && AI->GetBrainComponent() && AI->GetBrainComponent()->IsRunning() &&
		GetMesh()->GetAnimInstance() && Idle && Jog && Stagger && Hit && Death &&
		Combat && Combat->GetAttackOpener(EAesirAttackType::Light) && Combat->GetAttackOpener(EAesirAttackType::Heavy);
}

void AAesirFengMaoGuard::AllowCounter(float Delay)
{
	bWaitingForPlayer = false;
	NextAttackAt = GetWorld()->GetTimeSeconds() + Delay;
}

void AAesirFengMaoGuard::ResetGuard(bool bWaitForPlayer)
{
	bWaitingForPlayer = bWaitForPlayer;
	NextAttackAt = GetWorld()->GetTimeSeconds() + .95;
	HitAt = -10.;
	bUltimateNext = false;
}

void AAesirFengMaoGuard::OnAttackChanged(bool bAttacking)
{
	// A combo is a single attack state, even when the player interrupts it early.
	if (!bAttacking)
		NextAttackAt = GetWorld()->GetTimeSeconds() + (bUltimateNext ? .75 : 1.15);
}

void AAesirFengMaoGuard::OnWounded(float Health, float MaxHealth, float Delta)
{
	if (Delta < 0 && Health > 0 && !IsAttacking() && !IsStunned())
		HitAt = GetWorld()->GetTimeSeconds();
}

void AAesirFengMaoGuard::OnDefeated(AController* InstigatorController, AActor* Causer)
{
	if (auto* AI = Cast<AAIController>(GetController()))
	{
		AI->StopMovement();
		AI->ClearFocus(EAIFocusPriority::Gameplay);
		if (auto* Brain = AI->GetBrainComponent()) Brain->StopLogic(TEXT("Guard defeated"));
	}
	GetCharacterMovement()->DisableMovement();
	SetActorEnableCollision(false);
	SetLifeSpan(3.f);
}

void AAesirFengMaoController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	const auto* Guard = Cast<AAesirFengMaoGuard>(InPawn);
	UBlackboardComponent* Board = nullptr;
	if (!Guard || !Guard->GuardTree || !Guard->GuardTree->BlackboardAsset ||
		!UseBlackboard(Guard->GuardTree->BlackboardAsset, Board)) return;
	Board->SetValueAsVector(TEXT("Home"), Guard->GetActorLocation());
	if (RunBehaviorTree(Guard->GuardTree))
		UE_LOG(LogAesirWarden, Display, TEXT("FENG_MAO_BT_STARTED %s"), *Guard->GetName());
}

EBTNodeResult::Type UAesirBTTask_FengMao::ExecuteTask(UBehaviorTreeComponent& Owner, uint8* Memory)
{
	auto* AI = Cast<AAesirFengMaoController>(Owner.GetAIOwner());
	auto* Guard = AI ? Cast<AAesirFengMaoGuard>(AI->GetPawn()) : nullptr;
	auto* Board = Owner.GetBlackboardComponent();
	if (!Guard || !Board || Guard->IsDead()) return EBTNodeResult::Failed;

	const FVector Home = Board->GetValueAsVector(TEXT("Home"));
	const FVector Here = Guard->GetActorLocation();
	const double Now = Guard->GetWorld()->GetTimeSeconds();
	if (Action == EFengMaoAction::Observe)
	{
		auto* Player = Cast<AAesirPlayerCharacter>(UGameplayStatics::GetPlayerPawn(Guard, 0));
		if (Player && Player->GetGASHealth() > 0.f &&
			FVector::DistSquared2D(Player->GetActorLocation(), Home) <= FMath::Square(Guard->LeashRadius) &&
			AI->LineOfSightTo(Player))
			Board->SetValueAsObject(TEXT("Target"), Player);
		else
			Board->ClearValue(TEXT("Target"));
		return EBTNodeResult::Succeeded;
	}
	auto* Target = Cast<AAesirPlayerCharacter>(Board->GetValueAsObject(TEXT("Target")));
	if (Action == EFengMaoAction::Recover)
	{
		if (!Guard->bWaitingForPlayer && !Guard->IsStunned() && !Guard->IsAttacking() && Now - Guard->HitAt > .24)
			return EBTNodeResult::Failed;
		AI->StopMovement();
		AI->ClearFocus(EAIFocusPriority::Gameplay);
		// Only the first three Primary montages open a link. Never queue past a lost target.
		if (Target && Guard->IsAttacking() && !Guard->IsStunned() && !Guard->bWaitingForPlayer)
		{
			auto* Combat = Guard->FindComponentByClass<UAesirCombatComponent>();
			const FVector ToPlayer = Target->GetActorLocation() - Here;
			if (Combat->GetCurrentAttackType() == EAesirAttackType::Light && Combat->IsComboWindowOpen() &&
				ToPlayer.Size2D() <= 205.f && FMath::Abs(ToPlayer.Z) <= 100.f &&
				FVector::DotProduct(ToPlayer.GetSafeNormal2D(), Guard->GetActorForwardVector()) > .75)
				Combat->TryLightAttack();
		}
		return EBTNodeResult::Succeeded;
	}
	if (Action == EFengMaoAction::Return)
	{
		AI->ClearFocus(EAIFocusPriority::Gameplay);
		if (FVector::Dist2D(Here, Home) < 65.) AI->StopMovement();
		else if (AI->GetMoveStatus() != EPathFollowingStatus::Moving || AI->GetPathFollowingComponent()->GetMoveGoal())
		{
			if (AI->MoveToLocation(Home, 55.f, false) == EPathFollowingRequestResult::Failed)
				AI->MoveToLocation(Home, 55.f, false, false, false);
		}
		return EBTNodeResult::Succeeded;
	}
	if (!Target) return EBTNodeResult::Failed;
	const FVector Offset = Target->GetActorLocation() - Here;
	AI->SetFocus(Target);
	if (Action == EFengMaoAction::Pursue)
	{
		if (AI->GetMoveStatus() != EPathFollowingStatus::Moving || AI->GetPathFollowingComponent()->GetMoveGoal() != Target)
		{
			// The bridge can be outside the baked navmesh. Direct steering is limited to visible targets.
			if (AI->MoveToActor(Target, 65.f, false) == EPathFollowingRequestResult::Failed)
				AI->MoveToActor(Target, 65.f, false, false);
		}
		return EBTNodeResult::Succeeded;
	}
	if (Offset.Size2D() > 169.f || FMath::Abs(Offset.Z) > 100.f) return EBTNodeResult::Failed;
	AI->StopMovement();
	if (Now >= Guard->NextAttackAt && FVector::DotProduct(Offset.GetSafeNormal2D(), Guard->GetActorForwardVector()) > .93)
	{
		const bool bHeavy = Guard->bUltimateNext;
		if (bHeavy) Guard->FindComponentByClass<UAesirCombatComponent>()->TryHeavyAttack();
		else Guard->TryAttack();
		if (Guard->IsAttacking())
		{
			AI->ClearFocus(EAIFocusPriority::Gameplay);
			Guard->bUltimateNext = !bHeavy;
			UE_LOG(LogAesirWarden, Display, TEXT("FENG_MAO_ATTACK heavy=%d range=%.1f"), bHeavy, Offset.Size2D());
		}
	}
	return EBTNodeResult::Succeeded;
}
