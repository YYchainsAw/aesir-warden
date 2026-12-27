#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "AesirEnemyAIController.generated.h"

/**
 *
 */
UCLASS()
class AESIRWARDEN_API AAesirEnemyAIController : public AAIController
{
	GENERATED_BODY()

protected:
	virtual void OnPossess(APawn* InPawn) override;

	virtual void OnUnPossess() override;

private:
	void UpdateChase();

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|AI")
	float AttackRange = 200.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|AI", meta = (ClampMin = "0.0"))
	float AttackCooldown = 2.0f;

	double NextAttackTime = 0.0;
	FTimerHandle ChaseUpdateTimerHandle;
};
