// Copyright (c) 2026 YYchainsAw. All rights reserved.
#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "Framework/Flow/AesirBossArenaPlatform.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Components/PostProcessComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "NiagaraComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossArenaTest, "Aesir.Boss.Arena.DecorationAndCollision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossArenaTest::RunTest(const FString&)
{
	// The volume asks the physics scene for the distance to its query-only sphere.
	const auto Init = UWorld::InitializationValues().InitializeScenes(true).AllowAudioPlayback(false)
		.CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false).SetTransactional(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirArenaTest")),
		GetTransientPackage(), true, ERHIFeatureLevel::Num, &Init);
	if (!TestNotNull(TEXT("Arena test world"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Platform = World->SpawnActor<AAesirBossArenaPlatform>();
	if (!TestNotNull(TEXT("Arena"), Platform)) return false;

	TInlineComponentArray<UInstancedStaticMeshComponent*> Groups(Platform);
	TestEqual(TEXT("Stonework, cliffs and suspended chains"), Groups.Num(), 11);
	TInlineComponentArray<UNiagaraComponent*> Hearths(Platform);
	TestEqual(TEXT("Four arch fires"), Hearths.Num(), 4);
	auto* Grade = Platform->FindComponentByClass<UPostProcessComponent>();
	if (!TestNotNull(TEXT("Local arena grade"), Grade)) return false;
	float Distance = 0.f;
	TestTrue(TEXT("Arena camera receives a darker grade"), Grade->bEnabled && !Grade->bUnbound &&
		Grade->Settings.bOverride_SceneColorTint && Grade->Settings.SceneColorTint.B < 1.f);
	TestTrue(TEXT("Camera inside arena volume"), Grade->EncompassesPoint(Platform->GetActorLocation() + FVector(680, 770, 340), 0.f, &Distance));
	TestFalse(TEXT("Approach is outside the grade"),
		Grade->EncompassesPoint(Platform->GetActorLocation() - FVector(0, 0, 3000), Grade->BlendRadius, &Distance));
	for (const auto* Fire : Hearths)
		TestTrue(TEXT("Each fire has a sampling disk and waits for arena entry"),
			!Fire->GetAsset() && Cast<UStaticMeshComponent>(Fire->GetAttachParent()) && !Fire->IsActive());
	int32 Pieces = 0;
	for (auto* Group : Groups)
	{
		TestTrue(Group->GetName(), Group->GetStaticMesh() != nullptr);
		TestTrue(TEXT("Visible batch has geometry"), Group->GetInstanceCount() > 0);
		TestTrue(TEXT("Art never changes pathfinding or camera collisions"),
			!Group->CanEverAffectNavigation() && Group->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
		Pieces += Group->GetInstanceCount();
	}
	Platform->ReregisterAllComponents();
	for (auto* Group : Groups) Pieces -= Group->GetInstanceCount();
	TestEqual(TEXT("Re-registration keeps a single set of decorations"), Pieces, 0);
	TInlineComponentArray<UBoxComponent*> Rails(Platform);
	TestEqual(TEXT("All four upper camera limits present"), Rails.Num(), 4);
	for (const auto* Rail : Rails)
		TestTrue(TEXT("Elevated eye stays inside while arrows and pawns pass"),
			!Rail->CanEverAffectNavigation() && Rail->GetCollisionResponseToChannel(ECC_Camera) == ECR_Block &&
			Rail->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Ignore &&
			Rail->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Ignore);
	int32 Walls = 0;
	for (auto* Shape : TInlineComponentArray<UStaticMeshComponent*>(Platform))
	{
		if (!Shape->GetName().EndsWith(TEXT("Wall"))) continue;
		++Walls;
		TestTrue(TEXT("Solid parapet blocks player and spring arm"), Shape->IsCollisionEnabled() &&
			Shape->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block &&
			Shape->GetCollisionResponseToChannel(ECC_Camera) == ECR_Block);
	}
	TestEqual(TEXT("All four wall hulls present"), Walls, 4);
	return true;
}
#endif
