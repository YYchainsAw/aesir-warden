#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Abilities/AesirAbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "GameplayEffect.h"
#include "Tags/AesirGameplayTags.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "TimerManager.h"
#include "UObject/Package.h"

namespace AesirPlayerCombatFeelTests
{
	const FName ComboNotifyName(TEXT("ComboWindow"));
	const FName DamageNotifyName(TEXT("AttackWindow"));

	class FCombatWorld
	{
	public:
		FCombatWorld()
		{
			const UWorld::InitializationValues Initialization = UWorld::InitializationValues()
				.InitializeScenes(false).AllowAudioPlayback(false).CreateNavigation(false)
				.CreateAISystem(false).ShouldSimulatePhysics(false).SetTransactional(false);
			World = UWorld::CreateWorld(EWorldType::Game, false,
				MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirCombatFeelTest")),
				GetTransientPackage(), true, ERHIFeatureLevel::Num, &Initialization);
			if (World)
			{
				GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
			}
		}

		~FCombatWorld()
		{
			if (World)
			{
				World->DestroyWorld(false);
				GEngine->DestroyWorldContext(World);
			}
		}

		UAesirCombatComponent* SpawnCombatComponent()
		{
			ACharacter* Character = World ? World->SpawnActor<ACharacter>() : nullptr;
			USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr,
				TEXT("/Game/ThirdParty/Epic/ParagonGreystone/Characters/Heroes/Greystone/Skins/Tough/Meshes/Greystone_Tough.Greystone_Tough"));
			TemplateMontage = LoadObject<UAnimMontage>(nullptr,
				TEXT("/Game/Aesir/Animations/Player/Combat/Montages/Attack/AM_Player_Attack_B_01.AM_Player_Attack_B_01"));
			if (!Character || !Character->GetMesh() || !Mesh || !TemplateMontage)
				return nullptr;

			Character->GetMesh()->SetSkeletalMesh(Mesh);
			Character->GetMesh()->SetAnimInstanceClass(UAnimInstance::StaticClass());
			Character->GetMesh()->InitAnim(true);
			AnimInstance = Character->GetMesh()->GetAnimInstance();

			UAesirCombatComponent* Combat = NewObject<UAesirCombatComponent>(Character);
			Character->GetMesh()->ComponentTags.AddUnique(FName(TEXT("Weapon")));
			Character->AddInstanceComponent(Combat);
			Combat->RegisterComponent();
			return Combat;
		}

		UAnimMontage* MakeAttackMontage() const
		{
			return TemplateMontage
				? DuplicateObject<UAnimMontage>(TemplateMontage, GetTransientPackage())
				: nullptr;
		}

		FBranchingPointNotifyPayload MakeNotify(UAnimMontage* Montage) const
		{
			const FAnimMontageInstance* Instance = AnimInstance->GetActiveInstanceForMontage(Montage);
			return FBranchingPointNotifyPayload(AnimInstance->GetSkelMeshComponent(), Montage, nullptr,
				Instance ? Instance->GetInstanceID() : INDEX_NONE);
		}

		void AdvanceWorldTime(float Seconds) const
		{
			// The world clock advances while the synthetic animation stays at its initial pose.
			World->Tick(LEVELTICK_TimeOnly, Seconds);
		}

		UWorld* World = nullptr;
		UAnimInstance* AnimInstance = nullptr;

	private:
		UAnimMontage* TemplateMontage = nullptr;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirMeleeStepTest,
	"Aesir.Player.CombatFeel.MeleeStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirMeleeStepTest::RunTest(const FString&)
{
	const auto Step = &AAesirPlayerCharacter::MeleeStepDistance;
	TestEqual(TEXT("Do not push into a close target"), Step(130.f, 1.f, false), 0.f);
	TestEqual(TEXT("Only close the missing distance"), Step(165.f, 1.f, false), 15.f);
	TestEqual(TEXT("Normal windup is bounded"), Step(215.f, 1.f, false), 40.f);
	TestEqual(TEXT("No ordinary chase"), Step(240.f, 1.f, false), 0.f);
	TestEqual(TEXT("Punish can reach farther"), Step(240.f, 1.f, true), 82.f);
	TestEqual(TEXT("Do not chase a distant opening"), Step(280.f, 1.f, true), 0.f);
	TestEqual(TEXT("No sideways correction"), Step(220.f, .5f, true), 0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirCrossComboAndBufferTTLTest,
	"Aesir.Player.CombatFeel.CrossComboAndBufferTTL",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirCrossComboAndBufferTTLTest::RunTest(const FString& Parameters)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	UAesirCombatComponent* Combat = Fixture.SpawnCombatComponent();
	if (!TestNotNull(TEXT("Combat component"), Combat) ||
		!TestNotNull(TEXT("Native anim instance"), Fixture.AnimInstance))
	{
		return false;
	}

	UAnimMontage* Light = Fixture.MakeAttackMontage();
	UAnimMontage* LightFollowUp = Fixture.MakeAttackMontage();
	UAnimMontage* HeavyFollowUp = Fixture.MakeAttackMontage();
	Combat->LightAttackMontages = {Light, LightFollowUp};
	Combat->HeavyAttackMontages = {nullptr, HeavyFollowUp};

	EAesirAttackType LastStartedType = EAesirAttackType::None;
	int32 LastStartedIndex = INDEX_NONE;
	const FDelegateHandle StepHandle = Combat->OnComboStepStarted.AddLambda(
		[&LastStartedType, &LastStartedIndex](EAesirAttackType Type, int32 Index)
		{
			LastStartedType = Type;
			LastStartedIndex = Index;
		});

	TestFalse(TEXT("A default component does not opt into cross-type combos"), Combat->bAllowCrossTypeComboBranching);
	Combat->TryLightAttack();
	if (!TestTrue(TEXT("A real montage starts the light attack"), Combat->IsAttacking()))
	{
		Combat->OnComboStepStarted.Remove(StepHandle);
		return false;
	}
	Combat->TryHeavyAttack();
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Light));
	TestEqual(TEXT("The default component rejects the heavy input"), Combat->GetCurrentAttackType(), EAesirAttackType::Light);
	TestEqual(TEXT("The cross-type input did not advance"), Combat->GetCurrentComboIndex(), 0);
	Combat->HandleMontageNotifyEnd(ComboNotifyName, Fixture.MakeNotify(Light));

	Combat->TryLightAttack();
	Fixture.AdvanceWorldTime(Combat->ComboInputBufferDuration + 0.05f);
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Light));
	TestEqual(TEXT("The default component retains its original same-type buffer"), Combat->GetCurrentComboIndex(), 1);
	Combat->CancelAttack();

	Combat->SetAllowCrossTypeComboBranching(true);
	Combat->TryLightAttack();
	Combat->TryHeavyAttack();
	Fixture.AdvanceWorldTime(Combat->ComboInputBufferDuration * 0.5f);
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Light));
	TestEqual(TEXT("Fresh input branches into heavy"), Combat->GetCurrentAttackType(), EAesirAttackType::Heavy);
	TestEqual(TEXT("The new type advances at the same chain index"), Combat->GetCurrentComboIndex(), 1);
	TestTrue(TEXT("The heavy follow-up montage is playing"), Fixture.AnimInstance->Montage_IsPlaying(HeavyFollowUp));
	TestEqual(TEXT("The step delegate reports the branch type"), LastStartedType, EAesirAttackType::Heavy);
	TestEqual(TEXT("The step delegate reports the branch index"), LastStartedIndex, 1);
	Combat->CancelAttack();

	Combat->TryLightAttack();
	Combat->TryHeavyAttack();
	Fixture.AdvanceWorldTime(Combat->ComboInputBufferDuration + 0.05f);
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Light));
	TestEqual(TEXT("Expired input leaves the light attack playing"), Combat->GetCurrentAttackType(), EAesirAttackType::Light);
	TestEqual(TEXT("Expired input does not advance the combo"), Combat->GetCurrentComboIndex(), 0);
	TestFalse(TEXT("The expired buffer is cleared"), Combat->bAttackInputBuffered);

	Combat->TryHeavyAttack();
	TestEqual(TEXT("Fresh input can still use the open combo window"), Combat->GetCurrentAttackType(), EAesirAttackType::Heavy);
	Combat->OnComboStepStarted.Remove(StepHandle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirHeavyOpenerBufferTest,
	"Aesir.Player.CombatFeel.HeavyOpenerBuffer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirHeavyOpenerBufferTest::RunTest(const FString& Parameters)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	UAesirCombatComponent* Combat = Fixture.SpawnCombatComponent();
	if (!TestNotNull(TEXT("Combat"), Combat) || !TestNotNull(TEXT("Anim instance"), Fixture.AnimInstance))
		return false;

	UAnimMontage* Opener = Fixture.MakeAttackMontage();
	UAnimMontage* HeavySecond = Fixture.MakeAttackMontage();
	Combat->HeavyAttackMontages = {Opener, HeavySecond, Fixture.MakeAttackMontage()};
	Combat->LightAttackMontages = {Fixture.MakeAttackMontage(), Fixture.MakeAttackMontage()};
	Combat->SetAllowCrossTypeComboBranching(true);

	for (const float PressAt : {0.10f, 0.20f, 0.30f, 0.40f})
	{
		Combat->TryHeavyAttack();
		Fixture.AnimInstance->Montage_SetPosition(Opener, PressAt);
		Combat->TryHeavyAttack();
		// Include an extra 65 ms of elapsed world time to exercise hit stop.
		Fixture.AdvanceWorldTime(0.580f - PressAt + 0.065f);
		Fixture.AnimInstance->Montage_SetPosition(Opener, 0.580f);
		Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Opener));
		TestEqual(FString::Printf(TEXT("Heavy follow-up at %.2f"), PressAt),
			Combat->GetCurrentComboIndex(), PressAt < 0.18f ? 0 : 1);
		TestFalse(TEXT("No pending input after the window"), Combat->bAttackInputBuffered);
		Combat->CancelAttack(0.0f);
	}

	Combat->TryHeavyAttack();
	Fixture.AnimInstance->Montage_SetPosition(Opener, 0.20f);
	Combat->TryHeavyAttack();
	Combat->TryLightAttack();
	Fixture.AnimInstance->Montage_SetPosition(Opener, 0.58f);
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Opener));
	TestEqual(TEXT("The most recent input can switch to light"), Combat->GetCurrentAttackType(), EAesirAttackType::Light);
	TestEqual(TEXT("Two inputs advance just one step"), Combat->GetCurrentComboIndex(), 1);
	Combat->CancelAttack(0.0f);

	Combat->TryHeavyAttack();
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Opener));
	Combat->TryHeavyAttack();
	Combat->TryHeavyAttack();
	Fixture.AdvanceWorldTime(0.32f);
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(HeavySecond));
	TestEqual(TEXT("The second heavy keeps the normal duration"), Combat->GetCurrentComboIndex(), 1);
	Combat->CancelAttack(0.0f);

	Combat->TryHeavyAttack();
	Fixture.AnimInstance->Montage_SetPosition(Opener, 0.24f);
	Combat->TryLightAttack();
	Combat->CancelAttack(0.0f);
	TestTrue(TEXT("Interrupt clears both clocks"), Combat->BufferedOpenerEndPosition < 0.0f &&
		Combat->BufferedAttackExpireTime < 0.0 && !Combat->bAttackInputBuffered);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirRecoveryCancelGatingTest,
	"Aesir.Player.CombatFeel.RecoveryCancelGating",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirRecoveryCancelGatingTest::RunTest(const FString& Parameters)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	UAesirCombatComponent* Combat = Fixture.SpawnCombatComponent();
	if (Combat)
	{
		Combat->CacheWeaponMesh();
	}
	if (!TestNotNull(TEXT("Combat component"), Combat) ||
		!TestNotNull(TEXT("Native anim instance"), Fixture.AnimInstance) ||
		!TestNotNull(TEXT("Cached weapon mesh"), Combat->WeaponMesh.Get()))
	{
		return false;
	}

	UAnimMontage* Montage = Fixture.MakeAttackMontage();
	Combat->SetAllowCrossTypeComboBranching(true);
	Combat->LightAttackMontages = {Montage};
	Combat->TryLightAttack();
	if (!TestTrue(TEXT("A real montage starts the attack"), Combat->IsAttacking()))
		return false;

	const FBranchingPointNotifyPayload Notify = Fixture.MakeNotify(Montage);
	TestFalse(TEXT("Windup cannot be canceled"), Combat->CanCancelRecovery());
	Combat->HandleMontageNotifyBegin(DamageNotifyName, Notify);
	TestTrue(TEXT("The attack notify starts the damage window"), Combat->IsDamageWindowActive());
	TestFalse(TEXT("The active attack window cannot be canceled"), Combat->CanCancelRecovery());
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Notify);
	TestFalse(TEXT("An overlapping combo window cannot bypass active damage"), Combat->CanCancelRecovery());
	Combat->HandleMontageNotifyEnd(ComboNotifyName, Notify);
	Combat->HandleMontageNotifyEnd(DamageNotifyName, Notify);

	TestFalse(TEXT("The post-hit delay gates recovery"), Combat->CanCancelRecovery());
	FTimerManager& Timers = Fixture.World->GetTimerManager();
	TestTrue(TEXT("Closing the damage window schedules a recovery notification"),
		Timers.TimerExists(Combat->RecoveryCancelTimerHandle));
	Fixture.AdvanceWorldTime(Combat->RecoveryCancelPostAttackWindowDelay + 0.01f);
	TestTrue(TEXT("Recovery is cancelable after the delay"), Combat->CanCancelRecovery());

	Combat->CancelAttack(0.08f);
	TestFalse(TEXT("Cancel clears the current attack"), Combat->IsAttacking());
	TestFalse(TEXT("Cancel stops montage playback"), Fixture.AnimInstance->Montage_IsPlaying(Montage));
	TestFalse(TEXT("Cancel clears the recovery timer"), Timers.TimerExists(Combat->RecoveryCancelTimerHandle));
	TestFalse(TEXT("Idle is not a recovery window"), Combat->CanCancelRecovery());

	Combat->TryLightAttack();
	TestFalse(TEXT("A new step starts with a closed recovery window"), Combat->CanCancelRecovery());
	Combat->HandleMontageNotifyBegin(ComboNotifyName, Fixture.MakeNotify(Montage));
	TestTrue(TEXT("ComboWindow allows cancellation immediately"), Combat->CanCancelRecovery());
	Combat->CancelAttack();
	TestFalse(TEXT("Cancel closes the combo window"), Combat->IsComboWindowOpen());
	TestEqual(TEXT("Cancel resets the combo index"), Combat->GetCurrentComboIndex(), INDEX_NONE);

	Combat->TryLightAttack();
	const FBranchingPointNotifyPayload OverlapNotify = Fixture.MakeNotify(Montage);
	const FDelegateHandle RecoveryHandle = Combat->OnRecoveryCancelWindowOpened.AddLambda([Combat]()
	{
		if (Combat->CanCancelRecovery())
		{
			Combat->CancelAttack(0.08f);
		}
	});
	Combat->HandleMontageNotifyBegin(DamageNotifyName, OverlapNotify);
	Combat->HandleMontageNotifyBegin(ComboNotifyName, OverlapNotify);
	TestTrue(TEXT("Buffered defense waits while the damage window is active"), Combat->IsAttacking());
	Combat->HandleMontageNotifyEnd(DamageNotifyName, OverlapNotify);
	TestFalse(TEXT("The open combo window accepts buffered defense as soon as damage ends"), Combat->IsAttacking());
	Combat->OnRecoveryCancelWindowOpened.Remove(RecoveryHandle);

	UAnimMontage* FollowUp = Fixture.MakeAttackMontage();
	Combat->LightAttackMontages.Add(Fixture.MakeAttackMontage());
	Combat->HeavyAttackMontages = {nullptr, FollowUp};
	Combat->TryLightAttack();
	const FBranchingPointNotifyPayload ChainNotify = Fixture.MakeNotify(Montage);
	Combat->HandleMontageNotifyBegin(DamageNotifyName, ChainNotify);
	Combat->TryLightAttack();
	Combat->HandleMontageNotifyBegin(ComboNotifyName, ChainNotify);
	Combat->TryHeavyAttack();
	TestTrue(TEXT("Even a direct follow-up preserves the active trace"), Combat->IsDamageWindowActive());
	TestEqual(TEXT("No premature montage change"), Combat->GetCurrentComboIndex(), 0);
	Combat->HandleMontageNotifyEnd(ComboNotifyName, ChainNotify);
	Combat->TryLightAttack();
	Combat->HandleMontageNotifyEnd(DamageNotifyName, ChainNotify);
	TestEqual(TEXT("Last in-window input wins after the trace"), Combat->GetCurrentAttackType(), EAesirAttackType::Heavy);
	TestEqual(TEXT("Only a single follow-up starts"), Combat->GetCurrentComboIndex(), 1);
	Combat->CancelAttack();

	Combat->TryLightAttack();
	const FBranchingPointNotifyPayload ReplacedNotify = Fixture.MakeNotify(Montage);
	Combat->HandleMontageNotifyBegin(DamageNotifyName, ReplacedNotify);
	Combat->HandleMontageNotifyBegin(ComboNotifyName, ReplacedNotify);
	Combat->TryHeavyAttack();
	Combat->ClearBufferedAttack(); // Guard and evade replace a pending attack.
	Combat->HandleMontageNotifyEnd(DamageNotifyName, ReplacedNotify);
	TestFalse(TEXT("A miss keeps normal recovery"), Combat->bLandedPlayerHit);
	TestEqual(TEXT("Defense can supersede a deferred follow-up"), Combat->GetCurrentComboIndex(), 0);
	Combat->CancelAttack();

	auto HitThenClose = [&]()
	{
		Combat->TryLightAttack();
		Combat->HandleMontageNotifyBegin(DamageNotifyName, ChainNotify);
		Combat->bLandedPlayerHit = true;
		TestFalse(TEXT("A hit does not permit cancel during damage"), Combat->CanCancelRecovery());
		Combat->HandleMontageNotifyEnd(DamageNotifyName, ChainNotify);
		Fixture.AdvanceWorldTime(.04f);
		TestTrue(TEXT("A landed swing recovers for defense sooner"), Combat->CanCancelRecovery());
		Combat->HandleMontageNotifyBegin(ComboNotifyName, ChainNotify);
		Combat->HandleMontageNotifyEnd(ComboNotifyName, ChainNotify);
	};
	HitThenClose();
	Fixture.AdvanceWorldTime(.10f);
	Combat->TryHeavyAttack();
	TestEqual(TEXT("A fresh late press can branch on hit"), Combat->GetCurrentComboIndex(), 1);
	TestFalse(TEXT("The next swing must connect again"), Combat->bLandedPlayerHit);
	Combat->CancelAttack();
	HitThenClose();
	Fixture.AdvanceWorldTime(.16f);
	Combat->TryHeavyAttack();
	TestEqual(TEXT("Late grace cannot outlive the move"), Combat->GetCurrentComboIndex(), 0);
	Combat->CancelAttack();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBufferedEvadeDirectionTest,
	"Aesir.Player.CombatFeel.BufferedEvadeDirection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirBufferedEvadeDirectionTest::RunTest(const FString& Parameters)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	if (!TestNotNull(TEXT("Animation fixture"), Fixture.SpawnCombatComponent()) ||
		!TestNotNull(TEXT("Animation instance"), Fixture.AnimInstance))
		return false;

	AAesirPlayerCharacter* Player = Fixture.World->SpawnActor<AAesirPlayerCharacter>(
		FVector(500.0, 0.0, 0.0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Player"), Player))
		return false;

	Player->GetMesh()->SetSkeletalMesh(Fixture.AnimInstance->GetSkelMeshComponent()->GetSkeletalMeshAsset());
	Player->GetMesh()->SetAnimInstanceClass(UAnimInstance::StaticClass());
	Player->GetMesh()->InitAnim(true);
	Player->DashMontages.Add(EAesirEvadeDirection::Right, Fixture.MakeAttackMontage());
	Player->HealthComponent->SynchronizeHealthFromGAS(Player->GetGASHealth(), Player->GetGASMaxHealth());
	Player->GetCharacterMovement()->SetMovementMode(MOVE_None);
	Player->bIsHitStunned = true;
	Player->HandleEvadeInput();
	TestTrue(TEXT("Hitstun queues the dodge"),
		Player->BufferedPlayerAction == AAesirPlayerCharacter::EAesirBufferedPlayerAction::Evade);
	Fixture.AdvanceWorldTime(Player->ActionInputBufferDuration + 0.05f);
	TestFalse(TEXT("An old dodge cannot fire after hitstun"), Player->TryConsumeBufferedPlayerAction());

	Player->AddMovementInput(Player->GetActorRightVector(), 1.0f, true);
	Player->HandleEvadeInput();
	Player->ConsumeMovementInputVector();
	Player->ConsumeMovementInputVector();
	Player->bIsHitStunned = false;
	TestEqual(TEXT("Released stick is neutral"), Player->DetermineEvadeDirection(), EAesirEvadeDirection::Backward);
	TestTrue(TEXT("The buffered tap is consumed"), Player->TryConsumeBufferedPlayerAction());
	TestTrue(TEXT("The dash starts"), Player->IsEvading());
	TestEqual(TEXT("The dash retains the original input"), Player->ActiveEvadeDirection, EAesirEvadeDirection::Right);
	TestFalse(TEXT("One tap causes one dash"), Player->TryConsumeBufferedPlayerAction());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirGuardCounterTest,
	"Aesir.Player.CombatFeel.GuardCounter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirGuardCounterTest::RunTest(const FString& Parameters)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	if (!TestNotNull(TEXT("Animation fixture"), Fixture.SpawnCombatComponent()) ||
		!TestNotNull(TEXT("Animation instance"), Fixture.AnimInstance))
		return false;

	auto SpawnFighter = [&Fixture](double X)
	{
		AAesirPlayerCharacter* Fighter = Fixture.World->SpawnActor<AAesirPlayerCharacter>(
			FVector(X, 0.0, 0.0), FRotator::ZeroRotator);
		if (Fighter)
		{
			Fighter->AbilitySystemComponent->InitAbilityActorInfo(Fighter, Fighter);
			Fighter->AbilitySystemComponent->AddAttributeSetSubobject(Fighter->CoreAttributeSet.Get());
			Fighter->HealthComponent->SynchronizeHealthFromGAS(Fighter->GetGASHealth(), Fighter->GetGASMaxHealth());
		}
		return Fighter;
	};
	AAesirPlayerCharacter* Player = SpawnFighter(500.0);
	AAesirPlayerCharacter* Opponent = SpawnFighter(1000.0);
	if (!TestNotNull(TEXT("Player"), Player) || !TestNotNull(TEXT("Opponent"), Opponent))
		return false;
	Player->GetMesh()->SetSkeletalMesh(Fixture.AnimInstance->GetSkelMeshComponent()->GetSkeletalMeshAsset());
	Player->GetMesh()->SetAnimInstanceClass(UAnimInstance::StaticClass());
	Player->GetMesh()->InitAnim(true);
	Player->BindGuardCounterEvents();
	UAesirCombatComponent* Combat = Player->CombatComponent;
	Combat->LightAttackMontages = {Fixture.MakeAttackMontage()};
	Combat->GameplayDamageEffect = LoadClass<UGameplayEffect>(nullptr,
		TEXT("/Game/Aesir/Abilities/Effects/Damage/GE_Damage_NormalAttack.GE_Damage_NormalAttack_C"));
	if (!TestNotNull(TEXT("Damage effect"), Combat->GameplayDamageEffect.Get()))
		return false;

	auto Parry = [Player, Opponent]()
	{
		FGameplayEventData Event;
		Event.EventTag = AesirGameplayTags::Event_Player_Guard_Perfect;
		Event.Instigator = Opponent;
		Event.Target = Player;
		Player->AbilitySystemComponent->HandleGameplayEvent(Event.EventTag, &Event);
	};
	Parry();
	TestTrue(TEXT("Perfect guard opens the counter window"), Player->HasGuardCounterWindow());
	Player->HandleGuardReleased();
	TestTrue(TEXT("Releasing guard does not discard the opportunity"), Player->HasGuardCounterWindow());
	// WorldSettings clamps long frame deltas. Cross the deadline in small ticks.
	const double Deadline = Fixture.World->GetTimeSeconds() + Player->GuardCounterWindowDuration;
	for (int32 Frame = 0; Frame < 120 && Fixture.World->GetTimeSeconds() <= Deadline; ++Frame)
		Fixture.AdvanceWorldTime(1.0f / 60.0f);
	TestTrue(TEXT("The fixture progressed beyond the counter deadline"), Fixture.World->GetTimeSeconds() > Deadline);
	AActor* ExpiredTarget = nullptr;
	TestFalse(TEXT("An expired counter cannot be consumed"), Player->TryConsumeGuardCounter(ExpiredTarget));
	Parry();
	Player->AbilitySystemComponent->AddLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	Player->AbilitySystemComponent->RemoveLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
	TestFalse(TEXT("Lesson reset clears the old window"), Player->HasGuardCounterWindow());

	Parry();
	Player->DoLightAttack();
	TestFalse(TEXT("A light opener consumes the window"), Player->HasGuardCounterWindow());
	TestTrue(TEXT("Only the parried actor is marked"), Combat->PendingCounterTarget.Get() == Opponent);
	Combat->CancelAttack(0.0f);
	TestFalse(TEXT("Interrupted counter cannot spill into the next swing"), Combat->PendingCounterTarget.IsValid());

	Parry();
	Player->DoLightAttack();
	auto Strike = [Combat, Opponent]()
	{
		bool bNegated = false;
		Combat->TryApplyGameplayDamage(Opponent, Combat->LightAttackDamage, 0.0f,
			EAesirGuardInteraction::Blockable, Opponent->GetActorLocation(), FVector::UpVector, bNegated);
	};
	const float Initial = Opponent->GetGASHealth();
	Strike();
	const float AfterCounter = Opponent->GetGASHealth();
	TestEqual(TEXT("The counter replaces the normal hit"), Initial - AfterCounter,
		FMath::Max(Combat->HeavyAttackDamage, Combat->LightAttackDamage * 2.0f));
	Strike();
	TestEqual(TEXT("Another contact only deals ordinary damage"), AfterCounter - Opponent->GetGASHealth(),
		Combat->LightAttackDamage);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirEvadeChainTest,
	"Aesir.Player.CombatFeel.EvadeChain",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirEvadeChainTest::RunTest(const FString&)
{
	using namespace AesirPlayerCombatFeelTests;
	using EDir = EAesirEvadeDirection;
	FCombatWorld Fixture;
	if (!Fixture.SpawnCombatComponent() || !Fixture.AnimInstance) return false;
	auto* Player = Fixture.World->SpawnActor<AAesirPlayerCharacter>(FVector(500, 0, 0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Player"), Player)) return false;
	Player->GetMesh()->SetSkeletalMesh(Fixture.AnimInstance->GetSkelMeshComponent()->GetSkeletalMeshAsset());
	Player->GetMesh()->SetAnimInstanceClass(UAnimInstance::StaticClass());
	Player->GetMesh()->InitAnim(true);
	Player->HealthComponent->SynchronizeHealthFromGAS(Player->GetGASHealth(), Player->GetGASMaxHealth());
	Player->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	auto* Dash = Fixture.MakeAttackMontage();
	auto* Roll = Fixture.MakeAttackMontage();
	Dash->Notifies.Reset();
	Roll->Notifies.Reset();
	Player->DashMontages.Add(EDir::Backward, Dash);
	Player->DashMontages.Add(EDir::Right, Dash);
	Player->RollMontages.Add(EDir::Right, Roll);

	Player->DoEvade();
	TestTrue(TEXT("Neutral tap starts a backward dodge"), Player->ActiveEvadeMontage == Dash &&
		Player->ActiveEvadeDirection == EDir::Backward && Player->CanChainRoll());
	Fixture.AdvanceWorldTime(.12f);
	Player->AddMovementInput(Player->GetActorRightVector(), 1.f, true);
	Player->DoEvade();
	TestTrue(TEXT("Second tap redirects the roll"), Player->ActiveEvadeMontage == Roll &&
		Player->ActiveEvadeDirection == EDir::Right && !Player->CanChainRoll());
	const int32 Instance = Player->EvadeInstanceId;
	const double Deadline = Player->FallbackEvadeDeadline;
	Player->HandleEvadeMontageEnded(Dash, true);
	Player->DoEvade();
	TestTrue(TEXT("Old dash completion and third tap cannot restart the roll or refresh protection"),
		Player->ActiveEvadeMontage == Roll && Player->EvadeInstanceId == Instance &&
		Player->FallbackEvadeDeadline == Deadline && Player->HealthComponent->IsInvulnerable());
	Player->HandleEvadeMontageEnded(Roll, false);
	TestFalse(TEXT("Normal roll exit removes protection"), Player->HealthComponent->IsInvulnerable());

	Player->ConsumeMovementInputVector();
	Player->ConsumeMovementInputVector();
	Player->RequestEvade(EDir::Right);
	TestEqual(TEXT("Release after a directional dash keeps the original heading"),
		Player->DetermineEvadeDirection(), EDir::Right);
	Player->HandleEvadeMontageEnded(Dash, false);
	// A single long Tick is clamped by WorldSettings. Cross the real gameplay deadline.
	const double RollDeadline = Fixture.World->GetTimeSeconds() + Player->RollDoubleTapWindow;
	for (int32 Frame = 0; Frame < 120 && Fixture.World->GetTimeSeconds() <= RollDeadline; ++Frame)
		Fixture.AdvanceWorldTime(1.f / 60.f);
	TestTrue(TEXT("The fixture advanced past the roll window"), Fixture.World->GetTimeSeconds() > RollDeadline);
	TestFalse(TEXT("The expired dodge cannot chain"), Player->CanChainRoll());
	Player->DoEvade();
	TestTrue(TEXT("A late press starts another dodge"), Player->ActiveEvadeMontage == Dash &&
		Player->ActiveEvadeDirection == EDir::Backward);
	Player->HandleEvadeMontageEnded(Dash, true);
	TestFalse(TEXT("Interrupt invalidates the chain"), Player->CanChainRoll());

	// Exercise the real sparse montage maps as well as the synthetic input fixture.
	auto* Class = LoadClass<AAesirPlayerCharacter>(nullptr,
		TEXT("/Game/Aesir/Characters/Player/BP_AesirPlayerCharacter.BP_AesirPlayerCharacter_C"));
	if (!TestNotNull(TEXT("Playable Blueprint"), Class)) return false;
	auto* Hero = Fixture.World->SpawnActor<AAesirPlayerCharacter>(Class, FVector(1000,0,0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Playable character"), Hero)) return false;
	for (int32 Index = 0; Index < 8; ++Index)
	{
		const auto Direction = static_cast<EDir>(Index);
		const FVector Expected = FRotator(0., Index * 45., 0.).Vector();
		for (const bool bRolling : {false, true})
		{
			const auto& Map = bRolling ? Hero->RollMontages : Hero->DashMontages;
			if (!TestTrue(TEXT("Each octant resolves a playable montage"),
				Hero->TryPlayEvadeMontage(Map, Direction, bRolling ? EAesirEvadeState::Rolling : EAesirEvadeState::Dashing))) return false;
			UAnimMontage* Clip = Hero->ActiveEvadeMontage;
			const FTransform Local = Clip->ExtractRootMotionFromTrackRange(0.f, Clip->GetPlayLength(), FAnimExtractContext());
			FTransform Motion = Hero->GetMesh()->ConvertLocalRootMotionToWorld(Local);
			auto* Move = Hero->GetCharacterMovement();
			if (Move->ProcessRootMotionPostConvertToWorld.IsBound())
				Motion = Move->ProcessRootMotionPostConvertToWorld.Execute(Motion, Move, Clip->GetPlayLength());
			TestTrue(FString::Printf(TEXT("Octant %d travel follows input for %s"), Index, *Clip->GetName()),
				FVector::DotProduct(Motion.GetTranslation().GetSafeNormal2D(), Expected) > .99);
			Hero->HandleEvadeMontageEnded(Clip, false);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirEvadeFollowUpTest,
	"Aesir.Player.CombatFeel.RollFollowUp",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirEvadeFollowUpTest::RunTest(const FString&)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	if (!Fixture.SpawnCombatComponent() || !Fixture.AnimInstance) return false;
	auto* Player = Fixture.World->SpawnActor<AAesirPlayerCharacter>(FVector(500, 0, 0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Player"), Player)) return false;
	Player->GetMesh()->SetSkeletalMesh(Fixture.AnimInstance->GetSkelMeshComponent()->GetSkeletalMeshAsset());
	Player->GetMesh()->SetAnimInstanceClass(UAnimInstance::StaticClass());
	Player->GetMesh()->InitAnim(true);
	Player->HealthComponent->SynchronizeHealthFromGAS(Player->GetGASHealth(), Player->GetGASMaxHealth());
	Player->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	auto* Roll = Fixture.MakeAttackMontage();
	Player->RollMontages.Add(EAesirEvadeDirection::Right, Roll);
	Player->CombatComponent->LightAttackMontages = {Fixture.MakeAttackMontage()};
	Player->CombatComponent->HeavyAttackMontages = {Fixture.MakeAttackMontage()};
	Player->DashMontages.Add(EAesirEvadeDirection::Right, Fixture.MakeAttackMontage());
	Player->RequestEvade(EAesirEvadeDirection::Right);
	Player->RequestEvade(EAesirEvadeDirection::Right);
	TestTrue(TEXT("The second tap uses the roll clip"), Player->ActiveEvadeMontage == Roll);
	if (!TestTrue(TEXT("Directional roll starts"), Player->IsEvading())) return false;
	auto* Anim = Player->GetMesh()->GetAnimInstance();
	Player->DoLightAttack();
	Player->TryLinkEvadeRecovery();
	TestTrue(TEXT("Early input does not truncate travel"), Player->IsEvading());
	Fixture.AdvanceWorldTime(Player->ActionInputBufferDuration + .03f);
	Anim->Montage_SetPosition(Roll, Roll->GetPlayLength() - .04f);
	Player->TryLinkEvadeRecovery();
	TestTrue(TEXT("Stale taps do not cut the recovery"), Player->IsEvading());
	Player->SetDamageInvulnerable(true);
	Player->DoHeavyAttack();
	Player->TryLinkEvadeRecovery();
	TestTrue(TEXT("Ordinary heavy cannot cut protection"), Player->IsEvading());
	Player->SetDamageInvulnerable(false);
	Player->TryLinkEvadeRecovery();
	TestFalse(TEXT("Recent attack releases the roll"), Player->IsEvading());
	TestTrue(TEXT("The last input starts a heavy"), Player->CombatComponent->IsAttacking() &&
		Player->CombatComponent->CurrentAttackType == EAesirAttackType::Heavy);
	TestFalse(TEXT("Only one attack starts"), Player->TryConsumeBufferedPlayerAction());
	TestFalse(TEXT("No perfect dodge bonus on an ordinary roll"), Player->HasEvadeCounterWindow());
	Player->CombatComponent->CancelAttack(0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirPerfectEvadeTest,
	"Aesir.Player.CombatFeel.PerfectEvade",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirPerfectEvadeTest::RunTest(const FString& Parameters)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	UAesirCombatComponent* Incoming = Fixture.SpawnCombatComponent();
	if (!TestNotNull(TEXT("Attacking combat component"), Incoming) ||
		!TestNotNull(TEXT("Animation instance"), Fixture.AnimInstance))
		return false;

	AAesirPlayerCharacter* Player = Fixture.World->SpawnActor<AAesirPlayerCharacter>(
		FVector(500.0, 0.0, 0.0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Player"), Player))
		return false;

	Player->AbilitySystemComponent->InitAbilityActorInfo(Player, Player);
	Player->AbilitySystemComponent->AddAttributeSetSubobject(Player->CoreAttributeSet.Get());
	Player->HealthComponent->SynchronizeHealthFromGAS(Player->GetGASHealth(), Player->GetGASMaxHealth());
	Player->GetMesh()->SetSkeletalMesh(Fixture.AnimInstance->GetSkelMeshComponent()->GetSkeletalMeshAsset());
	Player->GetMesh()->SetAnimInstanceClass(UAnimInstance::StaticClass());
	Player->GetMesh()->InitAnim(true);
	Player->GetCharacterMovement()->SetMovementMode(MOVE_None);
	UAesirCombatComponent* Combat = Player->CombatComponent;
	Combat->LightAttackMontages = {Fixture.MakeAttackMontage()};
	UAnimMontage* Dash = Fixture.MakeAttackMontage();
	Player->DashMontages.Add(EAesirEvadeDirection::Backward, Dash);
	const FName Window(TEXT("InvulnerabilityWindow"));
	auto Strike = [Incoming, Player]()
	{
		bool bNegated = false;
		Incoming->TryApplyGameplayDamage(Player, 25.0f, 0.0f, EAesirGuardInteraction::Unblockable,
			Player->GetActorLocation(), FVector::UpVector, bNegated);
		return bNegated;
	};

	Player->DoEvade();
	if (!TestTrue(TEXT("Dash starts"), Player->IsEvading()))
		return false;
	Player->HandleEvadeNotifyBegin(Window, Fixture.MakeNotify(Dash));
	TestFalse(TEXT("An empty dash cannot counter"), Player->HasEvadeCounterWindow());
	for (int32 Frame = 0; Frame < 15; ++Frame)
		Fixture.AdvanceWorldTime(1.0f / 60.0f);
	TestTrue(TEXT("Late contact still avoids damage"), Strike());
	TestFalse(TEXT("Late contact is not perfect"), Player->HasEvadeCounterWindow());
	Player->HandleEvadeMontageEnded(Dash, true);

	// The live Greystone dodge montages have no notify tracks. The same
	// contact must be recognized without injecting a synthetic notify.
	Dash = Fixture.MakeAttackMontage();
	Dash->Notifies.Reset();
	Player->DashMontages.Add(EAesirEvadeDirection::Backward, Dash);
	Player->DoEvade();
	TestTrue(TEXT("Unannotated dash starts protected"), Player->HealthComponent->IsInvulnerable());
	const FName TutorialTag(TEXT("Aesir.TutorialOpponent"));
	Incoming->GetOwner()->Tags.Add(TutorialTag);
	TestTrue(TEXT("Tutorial damage remains negated"), Strike());
	TestFalse(TEXT("No extra prompt during the lesson"), Player->HasEvadeCounterWindow());
	Incoming->GetOwner()->Tags.Remove(TutorialTag);
	TestTrue(TEXT("An early trace is negated"), Strike());
	TestTrue(TEXT("An early trace unlocks a light counter"), Player->HasEvadeCounterWindow());
	TestFalse(TEXT("No guard counter tag granted"), Player->HasGuardCounterWindow());
	TestFalse(TEXT("Extra contacts cannot extend the offer"), Player->TryOpenEvadeCounter(Incoming->GetOwner()));
	Player->DoLightAttack();
	for (int32 Frame = 0; Frame < 24; ++Frame)
		Fixture.AdvanceWorldTime(1.0f / 60.0f);
	Player->HandleEvadeMontageEnded(Dash, false);
	TestFalse(TEXT("Dodge cannot leave protection active"), Player->HealthComponent->IsInvulnerable());
	TestFalse(TEXT("Buffered light consumes the offer"), Player->HasEvadeCounterWindow());
	TestTrue(TEXT("The opener counters only the original attacker"),
		Combat->bPendingEvadeCounter && Combat->PendingCounterTarget.Get() == Incoming->GetOwner());
	Combat->CancelAttack(0.0f);
	TestFalse(TEXT("Interrupted swing loses its counter"), Combat->PendingCounterTarget.IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirExecutionReactionTest,
	"Aesir.Player.CombatFeel.ExecutionReaction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirExecutionReactionTest::RunTest(const FString& Parameters)
{
	using FBoss = AAesirEnemyCharacter;
	TestTrue(TEXT("Thrust lands as the boss starts recoiling"),
		FMath::IsNearlyEqual(FBoss::ExecutionContactTime(1, 2.4f), 0.28f, 0.02f));
	TestTrue(TEXT("Downstroke lands after the boss falls"),
		FMath::IsNearlyEqual(FBoss::ExecutionContactTime(2, 1.817f), 0.757f, 0.02f));
	TestEqual(TEXT("No adjustment through a nearby capsule"), FBoss::ExecutionApproach(132.f, 130.f), 0.f);
	TestEqual(TEXT("Alignment preserves minimum separation"), FBoss::ExecutionApproach(145.f, 100.f), 9.f);
	TestEqual(TEXT("Gap correction is capped"), FBoss::ExecutionApproach(200.f, 100.f), 36.f);
	TestEqual(TEXT("No forced movement at long range"), FBoss::ExecutionApproach(260.f, 100.f), 0.f);
	TestTrue(TEXT("Short player montage reserves more time for the longer death"),
		FBoss::ExecutionRecoilTime(2, 1.817f) < FBoss::ExecutionRecoilTime(1, 2.4f));
	TestTrue(TEXT("First clip reserves enough time for the death"),
		2.4f - FBoss::ExecutionRecoilTime(1, 2.4f) - 0.08f >= 1.417f);
	TestTrue(TEXT("Second death plays at less than 1.3x"),
		1.667f / (1.817f - FBoss::ExecutionRecoilTime(2, 1.817f) - 0.08f) < 1.3f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirExecutionTest,
	"Aesir.Player.CombatFeel.Execution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirExecutionTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("A boss at twenty percent is eligible"), UAesirCombatComponent::IsInExecutionRange(100.f, 500.f));
	TestFalse(TEXT("A boss above the threshold is safe"), UAesirCombatComponent::IsInExecutionRange(101.f, 500.f));
	TestFalse(TEXT("No second finisher on a dead target"), UAesirCombatComponent::IsInExecutionRange(0.f, 500.f));
	TestFalse(TEXT("No finisher before objective registration"), UAesirCombatComponent::IsExecutionTarget(nullptr));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirImpactShakeTest,
	"Aesir.Player.CombatFeel.ImpactShake",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirImpactShakeTest::RunTest(const FString& Parameters)
{
	const auto* Light = GetDefault<UAesirLightHitCameraShake>();
	const auto* Heavy = GetDefault<UAesirHeavyHitCameraShake>();
	TestTrue(TEXT("Rapid contacts cannot stack shakes of the same weight"),
		Light->bSingleInstance && Heavy->bSingleInstance);
	const auto* LightPattern = Cast<UAesirCombatCameraShakePattern>(Light->GetRootShakePattern());
	const auto* HeavyPattern = Cast<UAesirCombatCameraShakePattern>(Heavy->GetRootShakePattern());
	if (!TestNotNull(TEXT("Light pattern"), LightPattern) || !TestNotNull(TEXT("Heavy pattern"), HeavyPattern))
		return false;
	TestTrue(TEXT("Only heavy impacts add the camera push-in"),
		LightPattern->FOVPull == 0.0f && HeavyPattern->FOVPull > 0.0f);
	TestTrue(TEXT("Light recoil resolves faster"), LightPattern->Duration < HeavyPattern->Duration);
	TestTrue(TEXT("Heavy recoil has the larger displacement"),
		LightPattern->LocationAmplitude < HeavyPattern->LocationAmplitude);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirHitReactDirectionalSelectionTest,
	"Aesir.Player.CombatFeel.HitReactDirectionalSelection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirHitReactDirectionalSelectionTest::RunTest(const FString& Parameters)
{
	using namespace AesirPlayerCombatFeelTests;
	FCombatWorld Fixture;
	if (!TestNotNull(TEXT("Private world"), Fixture.World))
		return false;

	AAesirPlayerCharacter* Player = Fixture.World->SpawnActor<AAesirPlayerCharacter>(
		FVector(200.0, 300.0, 100.0), FRotator(0.0, 90.0, 0.0));
	ACharacter* DamageCauser = Fixture.World->SpawnActor<ACharacter>(FVector(-400.0, 0.0, 100.0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Player"), Player) || !TestNotNull(TEXT("Damage causer"), DamageCauser))
		return false;

	UAnimMontage* Front = NewObject<UAnimMontage>(GetTransientPackage());
	UAnimMontage* Back = NewObject<UAnimMontage>(GetTransientPackage());
	UAnimMontage* Left = NewObject<UAnimMontage>(GetTransientPackage());
	UAnimMontage* Right = NewObject<UAnimMontage>(GetTransientPackage());
	Player->HitReactFrontMontage = Front;
	Player->HitReactBackMontage = Back;
	Player->HitReactLeftMontage = Left;
	Player->HitReactRightMontage = Right;

	const FVector Origin = Player->GetActorLocation();
	const FVector Forward = Player->GetActorForwardVector() * 300.0;
	const FVector Side = Player->GetActorRightVector() * 300.0;
	TestEqual(TEXT("Front hit"), Player->ResolveHitReactMontage(Origin + Forward, nullptr), Front);
	TestEqual(TEXT("Back hit"), Player->ResolveHitReactMontage(Origin - Forward, nullptr), Back);
	TestEqual(TEXT("Left hit"), Player->ResolveHitReactMontage(Origin - Side, nullptr), Left);
	TestEqual(TEXT("Right hit"), Player->ResolveHitReactMontage(Origin + Side, nullptr), Right);
	TestEqual(TEXT("A vertical-only hit falls back to front"),
		Player->ResolveHitReactMontage(Origin + FVector(0.0, 0.0, 300.0), nullptr), Front);

	DamageCauser->SetActorLocation(Origin - Forward);
	TestEqual(TEXT("Damage causer location takes precedence over hit location"),
		Player->ResolveHitReactMontage(Origin + Side, DamageCauser), Back);

	Player->HitReactBackMontage = nullptr;
	TestEqual(TEXT("Missing direction falls back to front"), Player->ResolveHitReactMontage(Origin - Forward, nullptr), Front);
	Player->HitReactFrontMontage = nullptr;
	TestEqual(TEXT("Missing front falls back to another montage"), Player->ResolveHitReactMontage(Origin + Forward, nullptr), Left);
	Player->HitReactLeftMontage = nullptr;
	Player->HitReactRightMontage = nullptr;
	TestNull(TEXT("No configured montage returns null"), Player->ResolveHitReactMontage(Origin, nullptr));

	Player->HandleHitReceived(Origin, DamageCauser, true);
	TestTrue(TEXT("The fatal hit is left to the death handler"), Player->CombatStateComponent->IsInCombatState(EAesirCombatState::Idle));
	TestFalse(TEXT("A fatal hit does not start a stun timer"), Fixture.World->GetTimerManager().TimerExists(Player->HitStunTimerHandle));

	Player->HandleHitReceived(Origin, DamageCauser, false);
	TestTrue(TEXT("A non-fatal hit enters HitReact"), Player->CombatStateComponent->IsInCombatState(EAesirCombatState::HitReact));
	TestTrue(TEXT("A non-fatal hit starts hitstun"), Player->bIsHitStunned);
	TestEqual(TEXT("Hitstun disables movement"), Player->GetCharacterMovement()->MovementMode.GetValue(), MOVE_None);
	TestTrue(TEXT("A non-fatal hit schedules recovery"), Fixture.World->GetTimerManager().TimerExists(Player->HitStunTimerHandle));
	return true;
}

#endif
