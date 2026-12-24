// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "AbilitySystemInterface.h"
#include "GameFramework/Character.h"
#include "AesirEnemyCharacter.generated.h"

class UAnimMontage;
class UAnimSequence;
class UAesirHealthComponent;
class UAesirCombatComponent;
class UAesirCombatStateComponent;
class UPoseableMeshComponent;
class UAesirPoiseComponent;
class UAesirAbilitySystemComponent;
class UAesirAttributeSet;
class UAbilitySystemComponent;
class UGameplayEffect;
class UMotionWarpingComponent;
class UPointLightComponent;
class AController;
struct FOnAttributeChangeData;
enum class EAesirAttackType : uint8;
enum class EAesirGuardInteraction : uint8;

UCLASS()
class AESIRWARDEN_API AAesirEnemyCharacter
	: public ACharacter,
	  public IAbilitySystemInterface
{
	GENERATED_BODY()

public:
	// Sets default values for this character's properties
	AAesirEnemyCharacter();

	virtual UAbilitySystemComponent*
	GetAbilitySystemComponent() const override;

	UFUNCTION(BlueprintPure, Category = "Aesir|Abilities")
	UAesirAbilitySystemComponent*
	GetAesirAbilitySystemComponent() const;

	UFUNCTION(BlueprintPure, Category = "Aesir|Attributes")
	float GetGASHealth() const;

	UFUNCTION(BlueprintPure, Category = "Aesir|Attributes")
	float GetGASMaxHealth() const;
	
	bool TryAttack();
	bool IsAttacking() const;
	bool IsDodging() const;
	bool IsDefending() const;
	bool IsExecutingMovementAction() const;
	bool IsDead() const;
	bool IsStunned() const;

	/** Cosmetic reaction for the already defeated objective. Never applies damage. */
	bool BeginExecutionKneel();
	bool UpdateExecutionKneel(bool& bInLoop);
	bool SyncExecutionReaction(float NormalizedPosition, float PlayerRate);
	bool BeginExecutionReaction(ACharacter* Player, int32 Variant, float PlayerDuration);
	void FinishExecutionReaction();
	bool BeginUnpairedFall(float Duration);
	static bool HasExecutionSpace(const AActor& Player, const ACharacter& Victim, int32 Variant);

	UFUNCTION(BlueprintImplementableEvent, Category="Aesir|Targeting")
	void SetLockOnIndicatorVisible(bool bVisible);
	
protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	
	UFUNCTION()
	void HandlePoiseBroken();

	UFUNCTION()
	void HandleDeath(
		AController* InstigatedBy,
		AActor* DamageCauser);

	void HandleAttackTelegraphStarted(
		EAesirAttackType AttackType,
		EAesirGuardInteraction GuardInteraction);

	void HandleAttackTelegraphEnded();
	
	void EndStun();
	void InitializeDefaultAttributes();
	void HandleGASHealthChanged(const FOnAttributeChangeData& Data);

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Poise",
		meta = (ClampMin = "0.1"))
	float StunDuration = 1.5f;

	FTimerHandle StunTimerHandle;
	
private:
#if WITH_DEV_AUTOMATION_TESTS
	friend class FAesirExecutionReactionTest;
#endif
	static float ExecutionRecoilTime(int32 Variant, float PlayerDuration);
	static float ExecutionApproach(float Gap, float CapsuleRadii);
	void AlignForExecution(ACharacter& Player, int32 PairedVariant = 0);
	void PlayExecutionFall();
	void UpdateKneelingSword(float Position);
	TWeakObjectPtr<UPoseableMeshComponent> FallenSword;
	FTransform SwordRelease;
	FVector SwordGrip;
	FVector SwordLanding;
	FQuat SwordTurn;
	float ReleasePosition = -1.f;
	bool bSwordLanded = false;
	static float ExecutionContactTime(int32 Variant, float Duration);
	void UpdateExecutionContact(TWeakObjectPtr<UAnimInstance> HeroAnim, TWeakObjectPtr<UAnimMontage> HeroShot, int32 Variant);

	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> ExecutionDeath;
	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> KneelLoop;
	TWeakObjectPtr<UAnimMontage> KneelMontage;
	bool bKneelLooping = false;
	bool bKneelSettled = false;
	TWeakObjectPtr<UAnimMontage> ExecutionFall;
	FTimerHandle ExecutionFallTimer;
	FTimerHandle SoloImpactTimer;
	float ExecutionFallTime = 0.f;
	float ExecutionSoundPosition = 0.f;
	TWeakObjectPtr<UAnimInstance> ExecutionPlayerAnim;
	uint8 PreviousPlayerRootMode = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly,
		Category = "Aesir|Abilities",
		meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UAesirAbilitySystemComponent> AbilitySystemComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly,
		Category = "Aesir|Attributes",
		meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UAesirAttributeSet> CoreAttributeSet;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Abilities|Initialization")
	TSubclassOf<UGameplayEffect> DefaultAttributesEffect;

	bool bGASDeathHandled = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly,
	Category="Aesir|Health",
	meta=(AllowPrivateAccess="true"))
	TObjectPtr<UAesirHealthComponent> HealthComponent;
	
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly,
	Category="Aesir|Combat",
	meta=(AllowPrivateAccess="true"))
	TObjectPtr<UAesirCombatComponent> CombatComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly,
		Category = "Aesir|Motion Warping",
		meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UMotionWarpingComponent> MotionWarpingComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly,
	Category = "Aesir|Combat State",
	meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UAesirCombatStateComponent> CombatStateComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly,
    Category = "Aesir|Poise",
    meta = (AllowPrivateAccess = "true"))
    TObjectPtr<UAesirPoiseComponent> PoiseComponent;

	TWeakObjectPtr<UPointLightComponent> TelegraphLight;
	FDelegateHandle TelegraphStartedHandle;
	FDelegateHandle TelegraphEndedHandle;
};
