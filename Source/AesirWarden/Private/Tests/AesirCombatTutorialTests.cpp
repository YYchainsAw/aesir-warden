// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "AbilitySystemComponent.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Misc/ScopeExit.h"
#include "Tags/AesirGameplayTags.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirCombatTutorialDefenseTest,
	"Aesir.Flow.CombatTutorial.Defense",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAesirCombatTutorialDefenseTest::RunTest(const FString& Parameters)
{
	UGameInstance* Instance = NewObject<UGameInstance>(GEngine);
	Instance->AddToRoot();
	Instance->InitializeStandalone(MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirCombatTutorialTest")));
	UWorld* World = Instance->GetWorld();
	ON_SCOPE_EXIT
	{
		if (World)
		{
			for (AActor* Actor : FActorRange(World)) Actor->RouteEndPlay(EEndPlayReason::LevelTransition);
		}
		Instance->Shutdown();
		if (World)
		{
			World->DestroyWorld(false);
			GEngine->DestroyWorldContext(World);
		}
		Instance->RemoveFromRoot();
	};
	if (!TestNotNull(TEXT("Test world"), World)) return false;
	// AActor::ProcessEvent only dispatches the health/death delegates after world initialization.
	World->InitializeActorsForPlay(FURL());
	auto SpawnOpponent = [World](double X)
	{
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Spawn.bDeferConstruction = true;
		AAesirEnemyCharacter* Actor = World->SpawnActor<AAesirEnemyCharacter>(FVector(X, 0, 0), FRotator::ZeroRotator, Spawn);
		if (Actor)
		{
			Actor->AutoPossessAI = EAutoPossessAI::Disabled;
			Actor->Tags.Add(FName(TEXT("Aesir.TutorialOpponent")));
			Actor->FinishSpawning(Actor->GetActorTransform());
			Actor->DispatchBeginPlay();
		}
		return Actor;
	};

	AAesirCombatTutorial* Tutorial = World->SpawnActor<AAesirCombatTutorial>();
	AAesirPlayerCharacter* Player = World->SpawnActor<AAesirPlayerCharacter>();
	AAesirEnemyCharacter* Enemy = SpawnOpponent(150.0);
	if (!TestNotNull(TEXT("Tutorial"), Tutorial) || !TestNotNull(TEXT("Player"), Player) ||
		!TestNotNull(TEXT("Training opponent"), Enemy)) return false;

	UAesirHealthComponent* PlayerHealth = Player->FindComponentByClass<UAesirHealthComponent>();
	UAbilitySystemComponent* ASC = Player->GetAbilitySystemComponent();
	if (!TestNotNull(TEXT("Player health"), PlayerHealth) || !TestNotNull(TEXT("Player ASC"), ASC)) return false;
	ASC->InitAbilityActorInfo(Player, Player);
	PlayerHealth->SynchronizeHealthFromGAS(100.0f, 100.0f);
	Tutorial->TrainingOpponent = Enemy;
	if (!TestTrue(TEXT("Prepare designated opponent"), Tutorial->PrepareOpponent())) return false;
	UAbilitySystemComponent* EnemyASC = Enemy->GetAbilitySystemComponent();
	Tutorial->StartLesson(*Player);
	auto Guard = [ASC](FGameplayTag Tag, AActor* Attacker, AActor* Target)
	{
		FGameplayEventData Event;
		Event.EventTag = Tag;
		Event.Instigator = Attacker;
		Event.Target = Target;
		ASC->HandleGameplayEvent(Tag, &Event);
	};

	Guard(AesirGameplayTags::Event_Player_Guard_Blocked, Enemy, Player);
	TestFalse(TEXT("First prompt still requires a hit"), Tutorial->bPracticedDefense);
	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 40.0f);
	TestTrue(TEXT("Nonfatal hit starts defense practice"), Tutorial->bLandedHit);
	TestTrue(TEXT("First counter has readable delay"), Tutorial->NextAttackAt >= World->GetTimeSeconds() + 1.4);
	Guard(AesirGameplayTags::Event_Player_Guard_Blocked, Tutorial, Player);
	Guard(AesirGameplayTags::Event_Player_Guard_Perfect, Enemy, Tutorial);
	TestFalse(TEXT("Unrelated attacker or target does not advance"), Tutorial->bPracticedDefense);
	Guard(AesirGameplayTags::Event_Player_Guard_Blocked, Enemy, Player);
	TestTrue(TEXT("Real block event advances"), Tutorial->bPracticedDefense);
	Tutorial->bPracticedDefense = false;
	Guard(AesirGameplayTags::Event_Player_Guard_Perfect, Enemy, Player);
	TestTrue(TEXT("Perfect guard event advances"), Tutorial->bPracticedDefense);

	// Sample the same opening, active and closing frames that Tick observes.
	Tutorial->bPracticedDefense = false;
	Tutorial->HealthAtSwingStart = 100.0f;
	Tutorial->ObserveEvade(true, false, true, 100.0f);
	Tutorial->ObserveEvade(true, true, false, 100.0f);
	Tutorial->ObserveEvade(false, false, false, 100.0f);
	TestFalse(TEXT("Early dodge without overlap does not count"), Tutorial->bPracticedDefense);
	Tutorial->HealthAtSwingStart = 100.0f;
	Tutorial->ObserveEvade(true, true, true, 100.0f);
	TestFalse(TEXT("Await the final sweep"), Tutorial->bPracticedDefense);
	Tutorial->ObserveEvade(false, false, false, 85.0f);
	TestFalse(TEXT("Taking damage negates the dodge"), Tutorial->bPracticedDefense);
	Tutorial->HealthAtSwingStart = 85.0f;
	Tutorial->ObserveEvade(true, true, true, 85.0f);
	Tutorial->ObserveEvade(true, false, false, 85.0f);
	TestTrue(TEXT("Damage-free overlap advances in recovery"), Tutorial->bPracticedDefense);

	Tutorial->ExitBlockerHalfExtents = FVector(50.0);
	Tutorial->UpdateVolumes();
	TestTrue(TEXT("Exit starts blocked"), Tutorial->ExitBlocker->IsCollisionEnabled());
	ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 45.0f);
	ASC->SetNumericAttributeBase(UAesirPlayerAttributeSet::GetGuardPressureAttribute(), 40.0f);
	TestTrue(TEXT("Manual retry succeeds"), Tutorial->ApplyShortcut(false));
	TestTrue(TEXT("Retry stays in active lesson"), Tutorial->IsActive());
	TestFalse(TEXT("Retry starts at light attack"), Tutorial->bLandedHit || Tutorial->bPracticedDefense);
	TestEqual(TEXT("Retry restores player health"), Player->GetGASHealth(), Player->GetGASMaxHealth());
	TestEqual(TEXT("Retry clears guard pressure"), Player->GetGASGuardPressure(), 0.0f);
	TestEqual(TEXT("Retry restores opponent"), Enemy->GetGASHealth(), Tutorial->OpponentHealth);
	TestTrue(TEXT("Retry keeps exit blocked"), Tutorial->ExitBlocker->IsCollisionEnabled());
	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 40.0f);
	TestTrue(TEXT("Can repeat the first hit"), Tutorial->bLandedHit);
	EnemyASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 0.0f);
	TestTrue(TEXT("Defeating opponent can skip defense"), Tutorial->IsComplete());
	TestFalse(TEXT("Exit opens even after skipping"), Tutorial->ExitBlocker->IsCollisionEnabled());
	Guard(AesirGameplayTags::Event_Player_Guard_Blocked, Enemy, Player);
	TestFalse(TEXT("Late events cannot change a finished lesson"), Tutorial->bPracticedDefense);
	TestFalse(TEXT("No retry after completion"), Tutorial->ApplyShortcut(false));

	AAesirCombatTutorial* SkipLesson = World->SpawnActor<AAesirCombatTutorial>();
	AAesirEnemyCharacter* SecondEnemy = SpawnOpponent(400.0);
	if (!TestNotNull(TEXT("Second lesson"), SkipLesson) || !TestNotNull(TEXT("Second opponent"), SecondEnemy)) return false;
	SkipLesson->TrainingOpponent = SecondEnemy;
	SkipLesson->ExitBlockerHalfExtents = FVector(50.0);
	SkipLesson->UpdateVolumes();
	if (!TestTrue(TEXT("Prepare second lesson"), SkipLesson->PrepareOpponent())) return false;
	SkipLesson->StartLesson(*Player);
	const FName BossTag(TEXT("Aesir.MatchBoss"));
	SecondEnemy->Tags.Add(BossTag);
	TestFalse(TEXT("A match boss cannot be skipped"), SkipLesson->ApplyShortcut(true));
	TestTrue(TEXT("Boss stays alive"), IsValid(SecondEnemy) && !SecondEnemy->IsDead());
	SecondEnemy->Tags.Remove(BossTag);
	TestTrue(TEXT("Manual skip succeeds"), SkipLesson->ApplyShortcut(true));
	TestTrue(TEXT("Skip completes the lesson"), SkipLesson->IsComplete());
	TestFalse(TEXT("Skip opens exit"), SkipLesson->ExitBlocker->IsCollisionEnabled());
	TestFalse(TEXT("Skipped opponent is no longer targetable"), IsValid(SecondEnemy));
	TestFalse(TEXT("Repeated skip is ignored"), SkipLesson->ApplyShortcut(true));
	return true;
}

#endif
