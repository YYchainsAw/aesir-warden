#include "Characters/Companion/AesirCompanionCharacter.h"

#include "Abilities/AesirAbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/Companion/AesirCompanionAttributeSet.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Tags/AesirGameplayTags.h"

AAesirCompanionCharacter::AAesirCompanionCharacter()
{
	PrimaryActorTick.bCanEverTick = false;
	CompanionAbilitySystem = CreateDefaultSubobject<UAesirAbilitySystemComponent>(TEXT("CompanionAbilitySystem"));
	CoreAttributes = CreateDefaultSubobject<UAesirAttributeSet>(TEXT("CompanionCoreAttributes"));
	CompanionAttributes = CreateDefaultSubobject<UAesirCompanionAttributeSet>(TEXT("CompanionResourceAttributes"));
	CompanionCombat = CreateDefaultSubobject<UAesirCompanionCombatComponent>(TEXT("ScopedCompanionCombat"));
}

UAbilitySystemComponent* AAesirCompanionCharacter::GetAbilitySystemComponent() const
{
	return CompanionAbilitySystem;
}

bool AAesirCompanionCharacter::GetCombatAnimation(const FString& AbilityId, UAnimMontage*& OutMontage, float& OutPlayRate) const
{
	OutMontage = nullptr;
	OutPlayRate = 1.0f;
	if (AbilityId == TEXT("ability.alice.basic_attack"))
	{
		OutMontage = BasicAttackMontage;
		OutPlayRate = BasicAttackPlayRate;
	}
	else if (AbilityId == TEXT("ability.alice.explosion"))
	{
		OutMontage = ExplosionMontage;
		OutPlayRate = ExplosionPlayRate;
	}
	return IsValid(OutMontage) && FMath::IsFinite(OutPlayRate) && OutPlayRate > 0.0f;
}

void AAesirCompanionCharacter::ReadLocomotionAnimationState(
	float& Speed, float& TurnLean, float& SlopePitch, bool& bMoving, bool& bInAir) const
{
	const FVector Velocity = GetVelocity();
	Speed = Velocity.Size2D();
	bMoving = Speed >= 10.0f;
	if (!bMoving)
	{
		Speed = 0.0f;
	}

	const UCharacterMovementComponent* Movement = GetCharacterMovement();
	bInAir = Movement && Movement->IsFalling();
	TurnLean = bMoving
		? FMath::Clamp(FMath::FindDeltaAngleDegrees(Velocity.Rotation().Yaw, GetActorRotation().Yaw), -45.0f, 45.0f)
		: 0.0f;
	SlopePitch = 0.0f;
	if (bMoving && Movement && Movement->IsMovingOnGround() && Movement->CurrentFloor.IsWalkableFloor())
	{
		const FVector Normal = Movement->CurrentFloor.HitResult.ImpactNormal;
		const double Grade = -FVector::DotProduct(Normal, Velocity.GetSafeNormal2D());
		SlopePitch = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan2(Grade, Normal.Z)), -25.0, 25.0);
	}
}

void AAesirCompanionCharacter::BeginPlay()
{
	Super::BeginPlay();
	// Preserve the existing Blueprint health component rather than introducing a duplicate native one.
	LinkedHealth = FindComponentByClass<UAesirHealthComponent>();
	if (!LinkedHealth.IsValid())
	{
		UAesirHealthComponent* Health = NewObject<UAesirHealthComponent>(this, TEXT("CompanionHealthRuntime"));
		AddInstanceComponent(Health);
		Health->RegisterComponent();
		Health->SynchronizeHealthFromGAS(Health->GetMaxHealth(), Health->GetMaxHealth());
		LinkedHealth = Health;
	}
	CompanionAbilitySystem->InitAbilityActorInfo(this, this);
	CoreAttributes->SetMaxHealth(LinkedHealth->GetMaxHealth());
	CoreAttributes->SetHealth(LinkedHealth->GetCurrentHealth());
	CompanionAbilitySystem->GetGameplayAttributeValueChangeDelegate(UAesirAttributeSet::GetHealthAttribute())
		.AddUObject(this, &AAesirCompanionCharacter::HandleGASHealthChanged);
	LinkedHealth->OnHealthChanged.AddUniqueDynamic(this, &AAesirCompanionCharacter::HandleLegacyHealthChanged);
	LinkedHealth->OnDeath.AddUniqueDynamic(this, &AAesirCompanionCharacter::HandleCompanionDeath);
	CompanionCombat->InitializeAbilities();

	TInlineComponentArray<UPrimitiveComponent*> PrimitiveComponents;
	GetComponents(PrimitiveComponents);
	for (UPrimitiveComponent* PrimitiveComponent : PrimitiveComponents)
	{
		if (IsValid(PrimitiveComponent))
		{
			PrimitiveComponent->SetCollisionResponseToChannel(
				ECC_Camera,
				ECR_Ignore);
		}
	}
	
}

void AAesirCompanionCharacter::Landed(const FHitResult& Hit)
{
	const bool bPlayLanding = GetVelocity().Z <= -180.0f;
	Super::Landed(Hit);
	if (bPlayLanding)
	{
		PlayCosmeticAnimation(LandingMontage);
	}
}

void AAesirCompanionCharacter::PlayCosmeticAnimation(UAnimMontage* Montage)
{
	UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (IsValid(Montage) && Anim && LinkedHealth.IsValid() && !LinkedHealth->IsDead() &&
		!CompanionCombat->IsExecutingCombatAbility() && !Anim->GetCurrentActiveMontage())
	{
		PlayAnimMontage(Montage);
	}
}

void AAesirCompanionCharacter::StopCosmeticAnimationForAttack()
{
	if (UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		UAnimMontage* Active = Anim->GetCurrentActiveMontage();
		if (Active && (Active == LandingMontage || Active == HitReactionMontage))
		{
			Anim->Montage_Stop(0.0f, Active);
		}
	}
}

void AAesirCompanionCharacter::HandleGASHealthChanged(const FOnAttributeChangeData& Data)
{
	if (bSynchronizingHealth || !LinkedHealth.IsValid()) { return; }
	TGuardValue<bool> Guard(bSynchronizingHealth, true);
	LinkedHealth->SynchronizeHealthFromGAS(Data.NewValue, CoreAttributes->GetMaxHealth());
}

void AAesirCompanionCharacter::HandleLegacyHealthChanged(float CurrentHealth, float MaxHealth, float Delta)
{
	if (CurrentHealth > 0.0f && Delta < 0.0f)
	{
		PlayCosmeticAnimation(HitReactionMontage);
	}

	if (bSynchronizingHealth) { return; }
	TGuardValue<bool> Guard(bSynchronizingHealth, true);
	CompanionAbilitySystem->SetNumericAttributeBase(UAesirAttributeSet::GetMaxHealthAttribute(), MaxHealth);
	CompanionAbilitySystem->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), CurrentHealth);
}

void AAesirCompanionCharacter::HandleCompanionDeath(AController*, AActor*)
{
	CompanionAbilitySystem->AddLooseGameplayTag(AesirGameplayTags::State_Dead);
	CompanionCombat->ResetCombatContext(TEXT("COMPANION_DEAD"));
	CompanionAbilitySystem->CancelAllAbilities();
	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		Movement->StopMovementImmediately();
		Movement->DisableMovement();
	}
	if (IsValid(DeathMontage.Get()))
	{
		PlayAnimMontage(DeathMontage);
	}
}

void AAesirCompanionCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

}

