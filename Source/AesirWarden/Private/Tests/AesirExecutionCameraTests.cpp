#if WITH_DEV_AUTOMATION_TESTS

#include "Combat/AesirExecutionCamera.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirExecutionCameraTest,
	"Aesir.Player.CombatFeel.ExecutionCamera",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirExecutionCameraTest::RunTest(const FString&)
{
	auto* Setting = IConsoleManager::Get().FindConsoleVariable(TEXT("aesir.Combat.ImpactShake"));
	if (!TestNotNull(TEXT("Combat feedback control"), Setting)) return false;
	const float SavedMotion = Setting->GetFloat();
	auto* Instance = NewObject<UGameInstance>(GEngine);
	Instance->AddToRoot();
	Instance->InitializeStandalone(MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirExecutionCameraTest")));
	UWorld* World = Instance->GetWorld();
	ON_SCOPE_EXIT
	{
		Setting->SetWithCurrentPriority(SavedMotion);
		Instance->Shutdown();
		if (World)
		{
			World->DestroyWorld(false);
			GEngine->DestroyWorldContext(World);
		}
		Instance->RemoveFromRoot();
	};
	if (!TestNotNull(TEXT("Camera test world"), World)) return false;
	World->InitializeActorsForPlay(FURL());
	APlayerController* PC = World->SpawnActor<APlayerController>();
	ACharacter* Player = World->SpawnActor<ACharacter>();
	ACharacter* Boss = World->SpawnActor<ACharacter>(FVector(160, 0, 0), FRotator::ZeroRotator);
	ACameraActor* Previous = World->SpawnActor<ACameraActor>();
	if (!PC || !Player || !Boss || !Previous) return false;
	PC->Possess(Player);
	PC->SetViewTarget(Previous);

	Setting->SetWithCurrentPriority(0.f);
	FAesirExecutionCamera::Begin(Player, Boss, 2.f);
	TestTrue(TEXT("Disabled motion preserves the existing camera"), PC->GetViewTarget() == Previous);
	Setting->SetWithCurrentPriority(1.f);
	FAesirExecutionCamera::Begin(Player, Boss, 2.f);
	auto* Shot = Cast<AAesirExecutionShot>(PC->GetViewTarget());
	if (!TestNotNull(TEXT("A clear two-shot takes the view"), Shot)) return false;
	const FVector First = Shot->GetActorLocation();
	FAesirExecutionCamera::Begin(Player, Boss, 2.f);
	TestTrue(TEXT("Duplicate Begin retains the first shot"), PC->GetViewTarget() == Shot);
	Shot->Tick(1.f);
	const FVector Middle = Shot->GetActorLocation();
	const FVector Focus(80, 0, 15);
	TestTrue(TEXT("Dolly moves toward both fighters"), FVector::Dist(Middle, Focus) < FVector::Dist(First, Focus));
	TestTrue(TEXT("Two-shot stays centered"), FVector::DotProduct(Shot->GetActorForwardVector(), (Focus - Middle).GetSafeNormal()) > 0.999);
	FAesirExecutionCamera::End(Player);
	FAesirExecutionCamera::End(Player);
	TestTrue(TEXT("End restores the original view once"), PC->GetViewTarget() == Previous);

	auto BlockSpace = [World](const FVector& Location, const FVector& Extent)
	{
		auto* Wall = World->SpawnActor<AActor>();
		auto* Box = NewObject<UBoxComponent>(Wall);
		Wall->SetRootComponent(Box);
		Box->SetBoxExtent(Extent);
		Box->SetWorldLocation(Location);
		Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		Box->RegisterComponent();
	};
	BlockSpace(FVector(0, 150, 0), FVector(600, 30, 500));
	FAesirExecutionCamera::Begin(Player, Boss, 2.f);
	Shot = Cast<AAesirExecutionShot>(PC->GetViewTarget());
	if (!TestNotNull(TEXT("A blocked angle falls back to the opposite side"), Shot)) return false;
	TestTrue(TEXT("The camera mirrored the angle"), Shot->GetActorLocation().Y < 0.0);
	PC->SetViewTarget(Player);
	FAesirExecutionCamera::End(Player);
	TestTrue(TEXT("A newer view owner takes priority"), PC->GetViewTarget() == Player);

	FAesirExecutionCamera::Begin(Player, Boss, 0.1f);
	Shot = Cast<AAesirExecutionShot>(PC->GetViewTarget());
	if (!TestNotNull(TEXT("A second shot can begin"), Shot)) return false;
	Shot->Tick(0.2f);
	TestTrue(TEXT("Duration guard recovers even without an End call"), PC->GetViewTarget() == Player);
	BlockSpace(FVector(0, -150, 0), FVector(600, 30, 500));
	FAesirExecutionCamera::Begin(Player, Boss, 2.f);
	TestTrue(TEXT("Blocked viewpoints leave the player camera alone"), PC->GetViewTarget() == Player);
	const float Feet = Boss->GetActorLocation().Z - Boss->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	BlockSpace(FVector(180, 0, Feet - 10), FVector(260, 100, 10));
	TestTrue(TEXT("Open ground supports the long fall"), AAesirEnemyCharacter::HasExecutionSpace(*Player, *Boss, 1));
	BlockSpace(FVector(270, 0, Feet + 48), FVector(10, 100, 48));
	TestFalse(TEXT("A low wall blocks the long fall"), AAesirEnemyCharacter::HasExecutionSpace(*Player, *Boss, 1));
	TestTrue(TEXT("Short take fits in front of the wall"), AAesirEnemyCharacter::HasExecutionSpace(*Player, *Boss, 2));
	return true;
}

#endif
