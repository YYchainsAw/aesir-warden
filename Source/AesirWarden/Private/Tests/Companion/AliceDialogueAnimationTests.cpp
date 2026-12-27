#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "AI/Companion/AesirCompanionAIController.h"
#include "AI/Companion/AliceDialogue.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "AssetCompilingManager.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Services/Companion/CompanionChatSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAliceDialoguePlaybackTest,
	"Aesir.Companion.AliceDialogue.Playback", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAliceDialoguePlaybackTest::RunTest(const FString&)
{
	// Use Alice's real mesh and animation blueprint without loading Main or opening a save.
	UClass* AliceClass = LoadClass<AAesirCompanionCharacter>(nullptr,
		TEXT("/Game/Aesir/Characters/Companions/BP_AliceCompanion.BP_AliceCompanion_C"));
	if (!TestNotNull(TEXT("Alice blueprint"), AliceClass)) return false;
	auto* Defaults = AliceClass->GetDefaultObject<AAesirCompanionCharacter>()->GetMesh();
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* Instance = NewObject<UGameInstance>(GEngine);
	Instance->AddToRoot();
	Instance->InitializeStandalone(MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AliceDialogueTest")));
	UWorld* World = Instance->GetWorld();
	ON_SCOPE_EXIT
	{
		Instance->Shutdown();
		if (World) { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); }
		Instance->RemoveFromRoot();
	};
	if (!TestNotNull(TEXT("Dialogue world"), World)) return false;
	World->CreateAISystem();
	World->InitializeActorsForPlay(FURL());
	auto* Alice = World->SpawnActor<AAesirCompanionCharacter>();
	auto* Controller = World->SpawnActor<AAesirCompanionAIController>();
	auto* Chat = Instance->GetSubsystem<UCompanionChatSubsystem>();
	if (!TestNotNull(TEXT("Alice"), Alice) || !TestNotNull(TEXT("AI controller"), Controller) ||
		!TestNotNull(TEXT("Chat subsystem"), Chat)) return false;
	auto* Mesh = Alice->GetMesh();
	Mesh->SetSkeletalMesh(Defaults->GetSkeletalMeshAsset());
	Mesh->SetAnimInstanceClass(Defaults->GetAnimClass());
	Mesh->InitAnim(true);
	auto* Anim = Mesh->GetAnimInstance();
	if (!TestNotNull(TEXT("Alice animation instance"), Anim)) return false;
	Alice->DispatchBeginPlay();
	Alice->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	Controller->Possess(Alice);

	FCompanionChatReply Reply;
	Reply.CompanionId = TEXT("companion.alice");
	Reply.ReplyText = TEXT("Thanks.");
	for (const auto& Body : AliceDialogue::Bodies)
	{
		Reply.GestureId = Body.Gesture;
		for (const auto& Expression : AliceDialogue::Expressions)
		{
			Reply.EmotionId = Expression.Emotion;
			Chat->OnReplyReceived.Broadcast(Reply);
			const auto* Montage = Anim->GetCurrentActiveMontage();
			const auto* Clip = Montage ? Montage->GetFirstAnimReference() : nullptr;
			// The logical key also exists when missing assets fall back to a plain gesture.
			const FString Expected = AliceDialogue::Package(Body, Expression);
			TestEqual(*Expected, Clip ? Clip->GetOutermost()->GetName() : FString(), Expected);
			Alice->StopExplorationGesture(0.f);
		}
	}
	return true;
}

#endif
