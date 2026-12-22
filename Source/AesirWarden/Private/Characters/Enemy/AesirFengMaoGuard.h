#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "Animation/AnimInstance.h"
#include "BehaviorTree/BTTaskNode.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "AesirFengMaoGuard.generated.h"

class UBehaviorTree;

UCLASS(Abstract)
class AAesirFengMaoGuard : public AAesirEnemyCharacter
{
	GENERATED_BODY()
public:
	AAesirFengMaoGuard();
	void ResetGuard(bool bWaitForPlayer = false);
	void AllowCounter(float Delay);
	bool IsReady() const;

	UPROPERTY(EditDefaultsOnly, Category="Guard")
	TObjectPtr<UBehaviorTree> GuardTree;

	UPROPERTY(EditAnywhere, Category="Guard", meta=(ClampMin="200"))
	float LeashRadius = 850.f;

private:
	friend struct FFengMaoAnimProxy;
#if WITH_DEV_AUTOMATION_TESTS
	friend class FAesirFengMaoReactionTest;
#endif
	friend class UAesirBTTask_FengMao;
	virtual void BeginPlay() override;

	UFUNCTION()
	void OnAttackChanged(bool bAttacking);

	UFUNCTION()
	void OnWounded(float Health, float MaxHealth, float Delta);

	UFUNCTION()
	void OnDefeated(AController* InstigatorController, AActor* Causer);

	void BeginDissolve();
	void UpdateDissolve();

	UPROPERTY(EditDefaultsOnly, Category="Guard")
	TObjectPtr<UAnimSequence> Idle;
	UPROPERTY(EditDefaultsOnly, Category="Guard")
	TObjectPtr<UAnimSequence> Jog;
	UPROPERTY(EditDefaultsOnly, Category="Guard")
	TObjectPtr<UAnimSequence> Hit;
	UPROPERTY(EditDefaultsOnly, Category="Guard")
	TObjectPtr<UAnimSequence> Stagger;
	UPROPERTY(EditDefaultsOnly, Category="Guard")
	TObjectPtr<UAnimSequence> Death;

	double HitAt = -10.;
	double NextAttackAt = 0.;
	bool bUltimateNext = false;
	bool bWaitingForPlayer = false;
	bool bDefeated = false;
	FTimerHandle DissolveTimer;
	double DissolveAt = 0.;
	int32 NextEmber = 0;
	TWeakObjectPtr<class UPointLightComponent> GuardFill;
};

UCLASS()
class AAesirFengMaoController final : public AAIController
{
	GENERATED_BODY()
	virtual void OnPossess(APawn* InPawn) override;
};

UENUM()
enum class EFengMaoAction : uint8 { Observe, Recover, Strike, Pursue, Return };

UCLASS()
class UAesirBTTask_FengMao final : public UBTTaskNode
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category="Guard")
	EFengMaoAction Action = EFengMaoAction::Observe;

	virtual EBTNodeResult::Type ExecuteTask(UBehaviorTreeComponent& Owner, uint8* Memory) override;
};

UCLASS(Transient)
class UAesirFengMaoAnim final : public UAnimInstance
{
	GENERATED_BODY()
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
};
