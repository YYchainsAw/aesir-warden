#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BTService.h"
#include "AesirBTService_AliceCombatAutonomy.generated.h"

/** Polls for an opportunity to enqueue Alice's local autonomous basic attack. */
UCLASS()
class AESIRWARDEN_API UAesirBTService_AliceCombatAutonomy : public UBTService
{
	GENERATED_BODY()

public:
	UAesirBTService_AliceCombatAutonomy();

protected:
	void TickNode(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds) override;
};
