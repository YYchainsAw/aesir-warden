#if WITH_DEV_AUTOMATION_TESTS

#include "Combat/AesirExecutionCamera.h"
#include "Camera/CameraComponent.h"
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

	FAesirExecutionCamera::Begin(Player, Boss, 8.f);
	FAesirExecutionCamera::Update(Player, 0.f);
	Shot = Cast<AAesirExecutionShot>(PC->GetViewTarget());
	if (!TestNotNull(TEXT("Paired execution takes the view"), Shot)) return false;
	const float InitialLens = Shot->GetCameraComponent()->FieldOfView;
	const FVector Opening = Shot->GetActorLocation();
	FAesirExecutionCamera::Update(Player, 7.f / 60);
	const FVector Contact = Shot->GetActorLocation();
	TestTrue(TEXT("Thrust pushes in and tightens the lens"),
		Contact.Y < Opening.Y && Shot->GetCameraComponent()->FieldOfView < InitialLens);
	Shot->Tick(2.f);
	TestTrue(TEXT("Hit timing follows the montage, not elapsed seconds"), Shot->GetActorLocation().Equals(Contact));
	FAesirExecutionCamera::Update(Player, 35.f / 60);
	const FVector Lift = Shot->GetActorLocation();
	TestTrue(TEXT("Lift arcs around the pair to a low angle"),
		Lift.X > Contact.X && Lift.Z < Contact.Z && Shot->GetActorForwardVector().Z > .1);
	FAesirExecutionCamera::Update(Player, 48.f / 60);
	TestTrue(TEXT("Landing widens and tilts down without crossing the line"),
		Shot->GetActorLocation().Y > Lift.Y && Shot->GetActorForwardVector().Z < 0.);
	FAesirExecutionCamera::Update(Player, 57.f / 60);
	const FTransform FinalPose = Shot->GetActorTransform();
	FAesirExecutionCamera::Update(Player, 1.f);
	FAesirExecutionCamera::Update(Player, 0.f);
	Shot->Tick(2.f);
	TestTrue(TEXT("End of montage holds the view through the fade"),
		PC->GetViewTarget() == Shot && Shot->GetActorTransform().Equals(FinalPose));
	FAesirExecutionCamera::End(Player);
	TestTrue(TEXT("Paired camera releases the view after black"), PC->GetViewTarget() == Previous);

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
	// Only the low angle at the lift is obstructed. Mirror the whole take up front.
	BlockSpace(Lift, FVector(18, 18, 18));
	FAesirExecutionCamera::Begin(Player, Boss, 2.f);
	FAesirExecutionCamera::Update(Player, 0.f);
	Shot = Cast<AAesirExecutionShot>(PC->GetViewTarget());
	if (!TestNotNull(TEXT("A blocked angle falls back to the opposite side"), Shot)) return false;
	TestTrue(TEXT("The camera mirrors before reaching the obstruction"), Shot->GetActorLocation().Y < 0.0);
	FAesirExecutionCamera::Update(Player, 35.f / 60);
	TestTrue(TEXT("The mirrored lift keeps both fighters in view"), PC->GetViewTarget() == Shot && Shot->GetActorLocation().Y < 0.);
	PC->SetViewTarget(Player);
	FAesirExecutionCamera::End(Player);
	TestTrue(TEXT("A newer view owner takes priority"), PC->GetViewTarget() == Player);

	// Reproduce the wall kill where MakeRoomForFall shifted both capsules 240.3 cm
	// between the initial composition and the confirmed execution. Block both
	// low arcs (including the tighter variants) but leave the high angle clear.
	FAesirExecutionCamera::Begin(Player, Boss, 8.f);
	Shot = Cast<AAesirExecutionShot>(PC->GetViewTarget());
	if (!TestNotNull(TEXT("Pre-alignment view"), Shot)) return false;
	const FVector Shift(-240.3, 0, 0);
	const FVector Before = Player->GetActorLocation();
	const FVector TargetBefore = Boss->GetActorLocation();
	Player->SetActorLocation(Before + Shift);
	Boss->SetActorLocation(TargetBefore + Shift);
	const FVector Center = (Before + TargetBefore) * .5 + Shift;
	for (double Sign : {1., -1.})
		BlockSpace(Center + FVector(85, Sign * 414., -40), FVector(20, 75, 18));
	FAesirExecutionCamera::Update(Player, 7.f / 60);
	const FVector WallEye = Shot->GetActorLocation();
	for (float Time : {7.f / 60, 35.f / 60, 48.f / 60})
	{
		FAesirExecutionCamera::Update(Player, Time);
		TestTrue(TEXT("Obstructed rail holds a clear fixed viewpoint"),
			PC->GetViewTarget() == Shot && Shot->GetActorLocation().Equals(WallEye));
		for (const ACharacter* Subject : {Player, Boss})
		{
			const FVector Local = Shot->GetActorTransform().InverseTransformPosition(Subject->GetActorLocation());
			const double HalfWidth = Local.X * FMath::Tan(FMath::DegreesToRadians(Shot->GetCameraComponent()->FieldOfView * .5f));
			TestTrue(TEXT("Both shifted torsos fit inside the 16:9 frame"),
				FMath::Abs(Local.Y) + 40. < HalfWidth && FMath::Abs(Local.Z) + 50. < HalfWidth * 9. / 16.);
		}
	}
	FAesirExecutionCamera::End(Player);
	Boss->SetActorLocation(TargetBefore);
	Player->SetActorLocation(Before);

	BlockSpace(FVector(0, 150, 0), FVector(600, 30, 500));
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
