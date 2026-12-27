#if WITH_DEV_AUTOMATION_TESTS

#include "Characters/Enemy/AesirFengMaoGuard.h"
#include "Animation/AnimSequence.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "TimerManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirFengMaoReactionTest, "Aesir.Enemy.FengMao.Reactions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirFengMaoReactionTest::RunTest(const FString& Parameters)
{
	const UWorld::InitializationValues Init = UWorld::InitializationValues()
		.InitializeScenes(false).AllowAudioPlayback(false).CreateNavigation(false)
		.CreateAISystem(false).ShouldSimulatePhysics(false).SetTransactional(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirGuardPoseTest")),
		GetTransientPackage(), true, ERHIFeatureLevel::Num, &Init);
	if (!TestNotNull(TEXT("Guard pose test world"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	UClass* Class = LoadClass<AAesirFengMaoGuard>(nullptr,
		TEXT("/Game/Aesir/Characters/Enemies/FengMao/BP_FengMaoGuard.BP_FengMaoGuard_C"));
	if (!TestNotNull(TEXT("Guard Blueprint"), Class)) return false;
	auto* Guard = World->SpawnActor<AAesirFengMaoGuard>(Class);
	if (!TestNotNull(TEXT("Guard"), Guard)) return false;
	auto* Health = Guard->FindComponentByClass<UAesirHealthComponent>();
	auto* Mesh = Guard->GetMesh();
	if (!TestNotNull(TEXT("Health"), Health) ||
		!TestNotNull(TEXT("Native animation"), Cast<UAesirFengMaoAnim>(Mesh->GetAnimInstance())) ||
		!TestTrue(TEXT("Hit animation contains additive deltas"), Guard->Hit && Guard->Hit->IsValidAdditive()) ||
		!TestNotNull(TEXT("Death animation"), Guard->Death.Get())) return false;

	Health->SynchronizeHealthFromGAS(100.f, 100.f);
	constexpr float Step = 1.f / 60.f;
	auto Advance = [Mesh](float Delta)
	{
		Mesh->TickAnimation(Delta, false);
		Mesh->RefreshBoneTransforms();
		return Mesh->GetSocketTransform(TEXT("head"), RTS_Component);
	};
	const FTransform Idle = Advance(Step);
	if (!TestTrue(TEXT("Standing head height"), Idle.GetLocation().Z > 100.)) return false;
	Guard->OnWounded(90.f, 100.f, -10.f);
	const double Impact = Guard->HitAt;
	if (!TestTrue(TEXT("Damage registered at current time"), FMath::IsNearlyEqual(Impact, double(World->GetTimeSeconds()))))
		return false;
	// Drive hit age explicitly in the isolated world without ticking AI or movement.
	for (int32 Frame = 1; Frame <= 24; ++Frame)
	{
		Guard->HitAt = Impact - Frame * Step;
		const FTransform Hurt = Advance(Step);
		if (!TestTrue(TEXT("Hit never collapses the skeleton"), !Hurt.ContainsNaN() &&
			Hurt.GetScale3D().Equals(Idle.GetScale3D(), .1) &&
			Hurt.GetLocation().Z > Idle.GetLocation().Z * .6)) return false;
	}

	Guard->OnDefeated(nullptr, nullptr);
	TestFalse(TEXT("Corpse cannot block movement"), Guard->GetActorEnableCollision());
	const float Length = Guard->Death->GetPlayLength();
	const int32 Frames = FMath::CeilToInt(Length / Step);
	for (int32 Index = 1; Index < Frames; ++Index)
	{
		Advance(Step);
		if (Index * Step < Length - .001f && Guard->DissolveTimer.IsValid())
		{
			AddError(TEXT("Guard started dissolving before its last death pose"));
			return false;
		}
	}
	Advance(Step);
	const FTransform Fallen = Advance(Step);
	TestTrue(TEXT("Death pose brings the head down"), Fallen.GetLocation().Z < Idle.GetLocation().Z * .5);
	TestTrue(TEXT("Dissolve starts only after the death clip"), Guard->DissolveTimer.IsValid());
	const auto InitialTimer = Guard->DissolveTimer;
	TestTrue(TEXT("Death pose holds during dissolution"), Advance(Step).Equals(Fallen, .01));
	TestTrue(TEXT("Re-evaluation does not restart the fade"), Guard->DissolveTimer == InitialTimer);
	return true;
}

#endif
