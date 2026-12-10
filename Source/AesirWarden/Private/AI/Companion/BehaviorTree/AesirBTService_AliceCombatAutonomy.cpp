#include "AI/Companion/BehaviorTree/AesirBTService_AliceCombatAutonomy.h"

#include "AI/Companion/AesirCompanionAIController.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Services/Companion/CompanionCombatSubsystem.h"

UAesirBTService_AliceCombatAutonomy::UAesirBTService_AliceCombatAutonomy()
{
	NodeName = TEXT("Alice Autonomous Combat");
	Interval = 0.35f;
	RandomDeviation = 0.05f;
	INIT_SERVICE_NODE_NOTIFY_FLAGS();
}

void UAesirBTService_AliceCombatAutonomy::TickNode(
	UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds)
{
	Super::TickNode(OwnerComp, NodeMemory, DeltaSeconds);

	const auto* Controller = Cast<AAesirCompanionAIController>(OwnerComp.GetAIOwner());
	const auto* Companion = Controller ? Cast<AAesirCompanionCharacter>(Controller->GetPawn()) : nullptr;
	static const FName AliceId(TEXT("companion.alice"));
	if (!IsValid(Companion) || !Companion->HasAuthority() || Companion->GetCompanionId() != AliceId)
	{
		return;
	}

	const UWorld* World = Companion->GetWorld();
	const UGameInstance* Instance = World && World->IsGameWorld() ? World->GetGameInstance() : nullptr;
	if (auto* Combat = Instance ? Instance->GetSubsystem<UCompanionCombatSubsystem>() : nullptr)
	{
		Combat->TryAutonomousBasicAttack(Companion->GetCompanionCombatComponent());
	}
}
