// Copyright (c) 2026 YYchainsAw. All rights reserved.
#if WITH_DEV_AUTOMATION_TESTS
#include "Characters/Player/AesirMeleeCamera.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirMeleeCameraTest,
	"Aesir.Player.CombatFeel.Camera.WallAndShoulder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirMeleeCameraTest::RunTest(const FString&)
{
	using namespace AesirMeleeCamera;
	TestEqual(TEXT("No shift while focusing the sword"), Shoulder(135.f, 1.f, 1.f), 0.f);
	TestEqual(TEXT("Reduced motion disables extra orbit"), Shoulder(135.f, 0.f, 0.f), 0.f);
	TestEqual(TEXT("Distant lock uses the spring arm"), Shoulder(500.f, 0.f, 1.f), 0.f);
	TestTrue(TEXT("Smooth transition into melee"), Shoulder(150.f, 0.f, 1.f) > Shoulder(300.f, 0.f, 1.f));

	auto* Instance = NewObject<UGameInstance>(GEngine);
	Instance->AddToRoot();
	Instance->InitializeStandalone(MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirMeleeCameraTest")));
	UWorld* World = Instance->GetWorld();
	ON_SCOPE_EXIT
	{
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
	const FVector Desired(-450., 195., 130.);
	const FVector Pivot(0., 0., 36.);
	auto Sample = [&](FVector OldOffset)
	{
		return Resolve(*World, Pivot, Desired, FCollisionQueryParams::DefaultQueryParam, ECC_Camera, 16.f, OldOffset, 1.f/60.f);
	};
	auto Block = [World](FVector Location, FVector Extent)
	{
		auto* Wall = World->SpawnActor<AActor>();
		auto* Box = NewObject<UBoxComponent>(Wall);
		Wall->SetRootComponent(Box);
		Box->SetBoxExtent(Extent);
		Box->SetWorldLocation(Location);
		Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		Box->RegisterComponent();
		return Box;
	};
	TestTrue(TEXT("Unobstructed view unchanged"), Sample(FVector::ZeroVector).Equals(Desired));
	auto* Rear = Block(FVector(-100,0,0), FVector(15,500,500));
	const FVector AlongWall = Sample(FVector::ZeroVector);
	TestTrue(TEXT("Wall preserves lateral separation and height"), AlongWall.X >= -70. && AlongWall.Y > 185. && AlongWall.Z > 125.);
	auto* Side = Block(FVector(0,100,0), FVector(500,15,500));
	const FVector Corner = Sample(AlongWall - Desired);
	TestTrue(TEXT("Second wall clamps the shoulder while keeping elevation"), Corner.X >= -70. && Corner.Y <= 70. && Corner.Z > 125.);
	Rear->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Side->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FVector Released = Sample(Corner - Desired);
	TestTrue(TEXT("The first clear frame eases out"), Released.X < Corner.X && Released.X > -180.);
	for (int I = 0; I < 80; ++I) Released = Sample(Released - Desired);
	TestTrue(TEXT("Returns exactly to the normal shot"), Released.Equals(Desired));
	// Player origin is 96 cm above ground. Match the 158 cm arena wall
	// plus its non-colliding, overhanging stone cap.
	Block(FVector(-100,0,-17), FVector(15,500,79));
	const FVector Arena = Resolve(*World, Pivot, Desired, FCollisionQueryParams::DefaultQueryParam,
		ECC_Camera, 32.f, FVector::ZeroVector, 1.f/60.f);
	TestTrue(TEXT("Lens stays above and inside the parapet"), Arena.X > -64. && Arena.Z > 90.);
	return true;
}
#endif
