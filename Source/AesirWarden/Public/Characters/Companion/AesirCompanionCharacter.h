#pragma once

#include "CoreMinimal.h"
#include "AbilitySystemInterface.h"
#include "UObject/StrongObjectPtrTemplates.h"
#include "GameFramework/Character.h"
#include "AesirCompanionCharacter.generated.h"

class UAesirAbilitySystemComponent;
class UAesirAttributeSet;
class UAesirCompanionAttributeSet;
class UAesirCompanionCombatComponent;
class UAesirHealthComponent;
class UAbilitySystemComponent;
class UAnimMontage;
class UAnimSequence;
struct FOnAttributeChangeData;

UCLASS()
class AESIRWARDEN_API AAesirCompanionCharacter : public ACharacter, public IAbilitySystemInterface
{
	GENERATED_BODY()

public:
	AAesirCompanionCharacter();
	virtual UAbilitySystemComponent* GetAbilitySystemComponent() const override;
	UAesirCompanionCombatComponent* GetCompanionCombatComponent() const { return CompanionCombat; }
	bool GetCombatAnimation(const FString& AbilityId, UAnimMontage*& OutMontage, float& OutPlayRate) const;
	void AdvanceShot(bool bExplosion);
	void PlayCombatStep(const TCHAR* ClipId, float Speed);
	void StopCombatStep();
	UAnimMontage* GetRescueShot() const;
	void StopCosmeticAnimationForAttack();
	bool PlayExplorationGesture(const FString& GestureId, bool bReply = false, bool bInterruptible = true);
	void StopExplorationGesture(float BlendOut = 0.15f);
	bool IsPlayingExplorationGesture(bool bIncludeIdle = true) const;
	bool IsPlayingExplorationClip(const TCHAR* Id) const { return ExplorationClip == Id && IsPlayingExplorationGesture(); }
	bool UpdateExplorationGait();
	bool UpdateCampPose();
	void BeginCampRise(float PlayRate, float StartPhase);

	UFUNCTION(BlueprintCallable, BlueprintPure = false, Category = "Aesir|Companion|Combat Animation")
	void ReadLocomotionAnimationState(float& Speed, float& TurnLean, float& SlopePitch, bool& bMoving, bool& bInAir) const;

	UFUNCTION(BlueprintPure, Category = "Aesir|Companion")
	FName GetCompanionId() const
	{
		return CompanionId;
	}
protected:
	virtual void BeginPlay() override;
	virtual void Landed(const FHitResult& Hit) override;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly,
	Category = "Aesir|Companion",
	meta = (AllowPrivateAccess = "true"))
	FName CompanionId = TEXT("companion.alice");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Aesir|Companion|Combat Animation")
	TObjectPtr<UAnimMontage> BasicAttackMontage;
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Aesir|Companion|Combat Animation")
	TObjectPtr<UAnimMontage> ExplosionMontage;
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Aesir|Companion|Combat Animation", meta = (ClampMin = "0.1"))
	float BasicAttackPlayRate = 1.0f;
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Aesir|Companion|Combat Animation", meta = (ClampMin = "0.1"))
	float ExplosionPlayRate = 1.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat Animation")
	TObjectPtr<UAnimMontage> HitReactionMontage;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat Animation")
	TObjectPtr<UAnimMontage> LandingMontage;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat Animation")
	TObjectPtr<UAnimMontage> DeathMontage;
public:	
	virtual void SetupPlayerInputComponent(class UInputComponent* PlayerInputComponent) override;

private:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aesir|Companion|Abilities", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UAesirAbilitySystemComponent> CompanionAbilitySystem;
	UPROPERTY(VisibleAnywhere, Category = "Aesir|Companion|Attributes")
	TObjectPtr<UAesirAttributeSet> CoreAttributes;
	UPROPERTY(VisibleAnywhere, Category = "Aesir|Companion|Attributes")
	TObjectPtr<UAesirCompanionAttributeSet> CompanionAttributes;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aesir|Companion|Combat", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UAesirCompanionCombatComponent> CompanionCombat;

	void LoadSparrowAnimations();
	TArray<TStrongObjectPtr<UAnimMontage>> BasicShots;
	TArray<TStrongObjectPtr<UAnimMontage>> PowerShots;
	int32 BasicIndex = 0;
	int32 PowerIndex = 0;
	void LoadExplorationGestures();
	TMap<FString, TStrongObjectPtr<UAnimSequence>> ExplorationGestures;
	bool PlayExplorationClip(const FString& Id, float Rate, bool bLoop, float Phase = 0.f);
	FString ExplorationClip;
	TWeakObjectPtr<UAnimMontage> ExplorationMontage;
	bool bGestureInterruptible = true;
	TWeakObjectPtr<UAesirHealthComponent> LinkedHealth;
	bool bSynchronizingHealth = false;
	void PlayCosmeticAnimation(UAnimMontage* Montage);
	void HandleGASHealthChanged(const FOnAttributeChangeData& Data);
	UFUNCTION()
	void HandleLegacyHealthChanged(float CurrentHealth, float MaxHealth, float Delta);
	UFUNCTION()
	void HandleCompanionDeath(AController* InstigatorController, AActor* DamageCauser);
};
