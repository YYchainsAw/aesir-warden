#if WITH_DEV_AUTOMATION_TESTS

#include "Characters/Enemy/AesirBossAnimInstance.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Animation/AnimMontage.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossStrideTest, "Aesir.Boss.Gait.Direction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossStrideTest::RunTest(const FString& Parameters)
{
	using AesirBossGait::Resolve;
	TestEqual(TEXT("No shuffle while standing"), Resolve(FVector(2, 2, 0)).Travel, 0.f);
	TestEqual(TEXT("Ignore vertical speed"), Resolve(FVector(0, 0, 500)).CyclesPerSecond, 0.f);
	TestEqual(TEXT("Slow retreat"), Resolve(FVector(-140, 0, 0)).Run, 0.f);
	TestEqual(TEXT("Chase"), Resolve(FVector(520, 0, 0)).Run, 1.f);
	TestEqual(TEXT("Retreat"), Resolve(FVector(-380, 0, 0)).Run, 1.f);
	TestTrue(TEXT("Forward step matches captured distance"), FMath::IsNearlyEqual(
		Resolve(FVector(517, 0, 0)).CyclesPerSecond, 30.f / 41.f, .002f));
	for (int32 I = 0; I < 8; ++I)
	{
		const FVector V = FRotator(0, I * 45.f + 22.5f, 0).Vector() * 380.f;
		const auto Stride = Resolve(V);
		TestEqual(TEXT("Local direction"), Stride.Direction, I);
		TestTrue(TEXT("Halfway to next clip"), FMath::IsNearlyEqual(Stride.DirectionBlend, .5f, .001f));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossPoseTest, "Aesir.Boss.Gait.Pose",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossPoseTest::RunTest(const FString& Parameters)
{
	const UWorld::InitializationValues Init = UWorld::InitializationValues()
		.InitializeScenes(false).AllowAudioPlayback(false).CreateNavigation(false)
		.CreateAISystem(false).ShouldSimulatePhysics(false).SetTransactional(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirBossPoseTest")),
		GetTransientPackage(), true, ERHIFeatureLevel::Num, &Init);
	if (!TestNotNull(TEXT("Pose test world"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Boss = World->SpawnActor<AAesirEnemyCharacter>();
	auto* Asset = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/ThirdParty/Epic/ParagonKwang/Characters/Heroes/Kwang/Skins/Tier2/Kwang_Manbun_Zombie/Meshes/KwangFrostwalker.KwangFrostwalker"));
	if (!TestNotNull(TEXT("Enemy"), Boss) || !TestNotNull(TEXT("Kwang"), Asset)) return false;
	auto* Health = Boss->FindComponentByClass<UAesirHealthComponent>();
	if (!TestNotNull(TEXT("Health before BeginPlay"), Health)) return false;
	Health->SynchronizeHealthFromGAS(100.f, 100.f);
	TestFalse(TEXT("Live defender"), Boss->IsDead());
	auto* Mesh = Boss->GetMesh();
	Mesh->SetSkeletalMesh(Asset);
	if (!TestTrue(TEXT("All 19 clips installed"), UAesirBossAnimInstance::Install(*Mesh))) return false;
	auto* Anim = CastChecked<UAesirBossAnimInstance>(Mesh->GetAnimInstance());
	auto Advance = [&](int32 Frames)
	{
		for (int32 I = 0; I < Frames; ++I)
		{
			Mesh->TickAnimation(1.f / 60.f, false);
			Mesh->RefreshBoneTransforms();
		}
		return Mesh->GetSocketTransform(TEXT("weapon_r"), RTS_Component).GetLocation();
	};
	const FVector Idle = Advance(3);
	TestTrue(TEXT("Greatsword rests at shoulder"), Idle.Z > 125 && Idle.Z < 165);
	auto* State = Boss->FindComponentByClass<UAesirCombatStateComponent>();
	if (!TestNotNull(TEXT("Combat state"), State)) return false;
	State->SetCombatState(EAesirCombatState::Stunned);
	const FVector Stagger = Advance(42);
	TestTrue(TEXT("Break displaces the weapon"), FVector::Dist(Idle, Stagger) > 15.);
	TestTrue(TEXT("Break does not drag the capsule or the root"),
		Mesh->GetSocketTransform(TEXT("root"), RTS_Component).GetLocation().IsNearlyZero(.01));
	State->SetCombatState(EAesirCombatState::Combat);
	Advance(20);
	Anim->ReactToContact(true);
	TestTrue(TEXT("Blocked impact lowers the sword"), Advance(7).Z < 120);
	Advance(30);
	Anim->ReactToContact(false);
	const FVector Hurt = Advance(8);
	AddInfo(FString::Printf(TEXT("Weapon positions idle=%s stagger=%s hurt=%s"),
		*Idle.ToString(), *Stagger.ToString(), *Hurt.ToString()));
	TestTrue(TEXT("Ordinary flinch"), FVector::Dist(Hurt, Idle) > 3.);
	Advance(25);
	Boss->GetCharacterMovement()->Velocity = FVector(520,0,0);
	const FVector Run = Advance(15);
	TestTrue(TEXT("Chase evaluates a moving pose"), FVector::Dist(Run, Advance(14)) > 2.);
	TestNull(TEXT("Base poses do not take the attack slot"), Anim->GetCurrentActiveMontage());
	auto* Guard = LoadObject<UAnimMontage>(nullptr,
		TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Montages/Evade/AM_Boss_Defent_Idle.AM_Boss_Defent_Idle"));
	if (!TestNotNull(TEXT("Guard montage"), Guard)) return false;
	TestTrue(TEXT("Guard enters slot"), Anim->Montage_Play(Guard) > 0.f);
	const FVector GuardPose = Advance(18);
	TestTrue(TEXT("Guard overrides locomotion"), GuardPose.Z < 117);
	Anim->ReactToContact(true);
	const FVector Parry = Advance(8);
	TestTrue(TEXT("Guard stays active through impact"), Anim->Montage_IsPlaying(Guard));
	TestTrue(TEXT("Parry changes blade pose"), FVector::Dist(GuardPose, Parry) > 3.);
	Anim->Montage_Stop(.12f, Guard);
	TestTrue(TEXT("Locomotion resumes"), Advance(18).Z > GuardPose.Z + 8.);
	return true;
}

#endif
