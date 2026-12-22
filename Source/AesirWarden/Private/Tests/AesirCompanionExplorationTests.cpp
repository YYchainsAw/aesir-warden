#if WITH_DEV_AUTOMATION_TESTS

#include "AI/Companion/AesirCompanionAIController.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/Engine.h"
#include "Engine/DecalActor.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionCombatSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCompanionTeamworkTest,
	"Aesir.Companion.Combat.Teamwork",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCompanionTeamworkTest::RunTest(const FString&)
{
	auto* Combat = NewObject<UCompanionCombatSubsystem>(NewObject<UGameInstance>());
	TestFalse(TEXT("No automatic opening strike"), Combat->HasTeamStrikeWindow(0.0));
	Combat->TeamStrikeUntil = 9.0;
	Combat->NextTeamStrikeAt = 8.0;
	TestFalse(TEXT("Cooldown suppresses repeated attacks"), Combat->HasTeamStrikeWindow(7.9));
	TestTrue(TEXT("Hit window usable at cooldown boundary"), Combat->HasTeamStrikeWindow(8.0));
	TestFalse(TEXT("Late attacks do not consume a stale window"), Combat->HasTeamStrikeWindow(9.1));
	TestEqual(TEXT("Unassisted volley deals cover damage"), 12.f * Combat->AutonomousArrowScale(0.), 4.f);
	Combat->PlayerPressureUntil = 11.;
	TestEqual(TEXT("Pressure empowers an answering arrow"), 12.f * Combat->AutonomousArrowScale(10.), 8.f);
	TestEqual(TEXT("Pressure expires without a new player hit"), 12.f * Combat->AutonomousArrowScale(11.), 4.f);
	Combat->RecentArrowUntil = 8.9;
	TestFalse(TEXT("Arrow-first respects teamwork cooldown"), Combat->CanLinkRecentArrow(7.9));
	TestTrue(TEXT("A sword hit can meet a recent arrow"), Combat->CanLinkRecentArrow(8.5));
	TestFalse(TEXT("Late sword cannot claim the arrow"), Combat->CanLinkRecentArrow(9.0));
	Combat->DeferAutonomousBasicAttack();
	TestFalse(TEXT("A player order supersedes queued assistance"), Combat->HasTeamStrikeWindow(8.5));
	TestFalse(TEXT("Manual orders clear a recent arrow"), Combat->CanLinkRecentArrow(8.5));
	Combat->ExecutionHoldUntil = 40.;
	TestFalse(TEXT("No resurrection"), Combat->CanRescue(0.f, 150.f));
	TestFalse(TEXT("No early rescue"), Combat->CanRescue(46.f, 150.f));
	TestTrue(TEXT("Rescue at 30 percent"), Combat->CanRescue(45.f, 150.f));
	Combat->bRescueSpent = true;
	TestFalse(TEXT("A second attack cannot be interrupted"), Combat->CanRescue(1.f, 150.f));
	Combat->TeamStrikeUntil = 20.0;
	Combat->EndLocalBossEncounter();
	TestEqual(TEXT("Retry clears pressure"), 12.f * Combat->AutonomousArrowScale(0.), 4.f);
	TestTrue(TEXT("Retry restores the execution opening"), Combat->ExecutionHoldUntil < 0.);
	TestTrue(TEXT("Retry restores the rescue"), Combat->CanRescue(1.f, 150.f));
	TestFalse(TEXT("Retry drops all old hit windows"), Combat->HasTeamStrikeWindow(10.0));
	TestEqual(TEXT("Retry clears the teamwork cooldown"), Combat->NextTeamStrikeAt, 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCompanionExplorationExecutionTest,
	"Aesir.Companion.ExplorationExecution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCompanionExplorationExecutionTest::RunTest(const FString&)
{
	const auto Yield = &AAesirCompanionAIController::YieldSide;
	const FVector Forward = FVector::ForwardVector;
	TestTrue(TEXT("Make way toward the near side"), Yield(FVector(95, -23, 0), Forward, 102).Y < 0.);
	TestTrue(TEXT("Leave a clear path alone"), Yield(FVector(95, 132, 0), Forward, 102).IsZero());
	TestTrue(TEXT("Do not sidestep behind the player"), Yield(FVector(-105, 0, 0), Forward, 102).IsZero());
	TestTrue(TEXT("No input means no forced movement"), Yield(FVector(98, 0, 0), FVector::ZeroVector, 102).IsZero());
	TestTrue(TEXT("Do not cross floor levels"), Yield(FVector(90, 0, 95), Forward, 102).IsZero());
	// InitializeStandalone creates a transient game World and its context, with no map/assets or navigation.
	UGameInstance* Instance = NewObject<UGameInstance>(GEngine);
	Instance->AddToRoot();
	Instance->InitializeStandalone(FName(*FString::Printf(TEXT("CompanionTest_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))));
	UWorld* World = Instance->GetWorld();
	if (!TestNotNull(TEXT("Transient game world"), World))
	{
		Instance->Shutdown();
		Instance->RemoveFromRoot();
		return false;
	}
	World->CreateAISystem();
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	APlayerController* PlayerController = World->SpawnActor<APlayerController>(Spawn);
	ACharacter* PlayerPawn = World->SpawnActor<ACharacter>(FVector(1000.0f, 0.0f, 100.0f), FRotator::ZeroRotator, Spawn);
	AAesirCompanionCharacter* Companion = World->SpawnActor<AAesirCompanionCharacter>(FVector(0.0f, 0.0f, 100.0f), FRotator::ZeroRotator, Spawn);
	AAesirCompanionAIController* Controller = World->SpawnActor<AAesirCompanionAIController>(Spawn);
	UCompanionChatSubsystem* Chat = Instance->GetSubsystem<UCompanionChatSubsystem>();
	const bool bSpawned = TestNotNull(TEXT("Player controller"), PlayerController) &&
		TestNotNull(TEXT("Player pawn"), PlayerPawn) && TestNotNull(TEXT("Companion pawn"), Companion) &&
		TestNotNull(TEXT("Companion controller"), Controller) && TestNotNull(TEXT("Chat subsystem"), Chat);
	if (bSpawned)
	{
		PlayerController->Possess(PlayerPawn);
		Controller->Possess(Companion);
		const FVector Far(1300., 0., 0.);
		auto Stalled = [&](double Time, double X) { return Controller->NeedsFollowRepath(FVector(X,0.,0.), Far, Time); };
		TestFalse(TEXT("First trail sample"), Stalled(0., 0.));
		TestFalse(TEXT("Progress resets the stall clock"), Stalled(1.4, 49.));
		TestTrue(TEXT("A stranded follower gets a new path"), Stalled(2.8, 50.));
		TestFalse(TEXT("Do not restart the recovery every tick"), Stalled(2.9, 50.));
		TestFalse(TEXT("No recovery at normal distance"), Stalled(4.4, 1020.));
		Controller->bWaitingForPlayerCommand = true;
		TestFalse(TEXT("Wait order suppresses path recovery"), Stalled(6., 50.) || Stalled(8., 50.));
		Controller->bWaitingForPlayerCommand = false;
		Chat->SelectedCompanionId = Companion->GetCompanionId().ToString();
		Chat->Binding.RunId = TEXT("33333333-3333-4333-8333-333333333333");
		Chat->ContextGeneration = 7;
		Chat->bBindingReady = true;
		Chat->bContextActive = true;
		Chat->SessionWorld = World;
		Chat->SessionPlayer = PlayerPawn;
		Chat->SessionCompanion = Companion;

		FCompanionAgentDirective Directive;
		Directive.RequestId = TEXT("11111111-1111-4111-8111-111111111111");
		Directive.DirectiveId = TEXT("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb");
		Directive.RunId = Chat->Binding.RunId;
		Directive.ContextGeneration = Chat->ContextGeneration;
		Directive.ValidUntilSeconds = FPlatformTime::Seconds() + 30.0;
		Directive.AgentId = Companion->GetCompanionId().ToString();
		Directive.Domain = TEXT("exploration");
		Directive.Source = TEXT("player_command");
		Directive.ActionType = TEXT("wait");
		TestEqual(TEXT("Fixture player is registered in the game world"), UGameplayStatics::GetPlayerPawn(World, 0), static_cast<APawn*>(PlayerPawn));
		TestTrue(TEXT("AI possesses the companion"), Controller->GetPawn() == Companion);
		TestTrue(TEXT("Synthetic binding passes the production scope/freshness gate"), Chat->IsDirectiveCurrent(Directive));
		TestTrue(TEXT("Fixture is an exploration sandbox"), Controller->IsExplorationAllowed());
		// No loaded gestures or streamed level. The shared reaction must still be
		// one-shot, obey the original deadline and leave the clue count untouched.
		using EDiscovery = AAesirCompanionAIController::EDiscovery;
		Controller->Discovery = EDiscovery::CampStoryReady;
		Controller->DiscoveryHint = FText::FromString(TEXT("Story invitation"));
		Controller->EndDiscovery();
		TestTrue(TEXT("Leaving camp clears the story prompt"), Controller->GetDiscoveryHint().IsEmpty());
		TestFalse(TEXT("Ignoring the invitation leaves the story unheard"), Controller->HeardCampStory());
		TestEqual(TEXT("Skipping camp cannot inspect a clue"), Controller->GetDiscoveryCount(), 0);
		const FVector OriginalPlayer = PlayerPawn->GetActorLocation();
		const FVector OriginalCompanion = Companion->GetActorLocation();
		PlayerPawn->SetActorLocation(FVector(4450, -555, 2700));
		Companion->SetActorLocation(FVector(4270, -555, 2700));
		Controller->Discovered.Add(0);
		Controller->DiscoveryIndex = 0;
		Controller->Discovery = EDiscovery::Read;
		Controller->DiscoveryTarget = PlayerPawn;
		Controller->DiscoverySince = 2.0;
		Controller->LightClue(*Companion);
		Controller->RevealClue(*Companion, *PlayerPawn);
		auto* Rune = Controller->DiscoverySeal.Get();
		if (TestNotNull(TEXT("A real wall inspection creates the rune"), Rune))
		{
			TestTrue(TEXT("The glyph is decorative"), Rune->IsRegistered() &&
				Rune->GetCollisionEnabled() == ECollisionEnabled::NoCollision && !Rune->CanEverAffectNavigation());
			Controller->RevealClue(*Companion, *PlayerPawn);
			TestTrue(TEXT("The same inspection cannot duplicate the rune"), Controller->DiscoverySeal.Get() == Rune);
			const double InitialHeight = Rune->GetComponentLocation().Z;
			Controller->AnimateClue(.9, *PlayerPawn);
			TestTrue(TEXT("The inscription rises from its source"), Rune->GetComponentLocation().Z > InitialHeight + 30.);
			TestTrue(TEXT("One rune has no wing strokes"), Rune->GetInstanceCount() > 0 && Rune->GetInstanceCount() < 15);
		}
		auto UpdateClue = [&](double Now, bool bStill = true)
		{
			return Controller->UpdateDiscovery(*Companion, *PlayerPawn, Now, bStill);
		};
		TestTrue(TEXT("Reading gives the initial nod time to finish"), UpdateClue(2.8) && Controller->Discovery == EDiscovery::Read);
		TestTrue(TEXT("A stationary player gets one shared reaction"), UpdateClue(3.5) && Controller->Discovery == EDiscovery::Reacting);
		TestFalse(TEXT("The extra reaction cannot extend the reading deadline"), UpdateClue(6.6));
		TestFalse(TEXT("Leaving an inspection clears its seal and light"),
			Controller->DiscoverySeal.IsValid() || Controller->DiscoveryLight.IsValid());
		Controller->StationarySince = 7.0;
		TestFalse(TEXT("A brief stop receives no hint"), UpdateClue(9.0));
		TestTrue(TEXT("A long pause between clues gets a lead"), UpdateClue(13.5) &&
			Controller->Discovery == EDiscovery::Suggesting && !Controller->GetDiscoveryHint().IsEmpty());
		const FText CoinsLead = Controller->GetDiscoveryHint();
		TestFalse(TEXT("The lead cannot be inspected"), Controller->InspectDiscovery());
		TestFalse(TEXT("Walking away cancels the lead"), UpdateClue(13.6, false));
		TestTrue(TEXT("Moving clears the lead text"), Controller->GetDiscoveryHint().IsEmpty());
		TestFalse(TEXT("A second pause does not repeat the lead"), UpdateClue(25.0));
		TestEqual(TEXT("Only a real inspection advances the clue count"), Controller->GetDiscoveryCount(), 1);
		Controller->Discovered.Reset();
		Controller->Discovered.Add(1);
		Controller->bSuggestedMissingClue = false;
		TestTrue(TEXT("Inspecting the chest first gives the other lead"), UpdateClue(26.0) &&
			!Controller->GetDiscoveryHint().IsEmpty() && !Controller->GetDiscoveryHint().EqualTo(CoinsLead));
		TestFalse(TEXT("Even without movement the lead expires"), UpdateClue(30.1));
		TestTrue(TEXT("Expired lead releases the HUD"), Controller->GetDiscoveryHint().IsEmpty());
		Controller->Discovered.Add(0);
		Controller->bSuggestedMissingClue = false;
		TestFalse(TEXT("No missing clue remains after both finds"), UpdateClue(40.0));
		// The second site always produces the same seal, whichever came first.
		for (int32 Last : {0, 1})
		{
			Controller->RestoreDiscoveryCheckpoint(Last == 0 ? TEXT("?AesirRavenChest=1") : TEXT("?AesirRavenWall=1"));
			TestEqual(TEXT("One clue never buys a strike"), Controller->SpendRavenCoin(50.f), 0.f);
			Controller->Discovered.Add(Last);
			TestTrue(TEXT("Either clue can unlock the coin"), Controller->HasRavenCoin());
			Controller->DiscoveryIndex = Last;
			Controller->DiscoveryTarget = PlayerPawn;
			Controller->Discovery = EDiscovery::Read;
			Controller->RevealClue(*Companion, *PlayerPawn);
			if (auto* Complete = Controller->DiscoverySeal.Get())
			{
				TestTrue(TEXT("Both clues add the coin rim and wings"), Complete->GetInstanceCount() > 36);
				FTransform Folded, Open;
				const int32 Wing = Complete->GetInstanceCount() - 4;
				const bool bFolded = Complete->GetInstanceTransform(Wing, Folded);
				Controller->AnimateClue(1.25, *PlayerPawn);
				TestTrue(TEXT("Raven spreads its wings during the reaction"), bFolded &&
					Complete->GetInstanceTransform(Wing, Open) && Open.GetLocation().Y > Folded.GetLocation().Y + 12.);
				Controller->AnimateClue(3.5, *PlayerPawn);
				const FVector Shoulder = PlayerPawn->GetActorLocation() + PlayerPawn->GetActorRightVector() * 36. + FVector::UpVector * 46.;
				TestTrue(TEXT("The folded coin arrives at the player"), Complete->GetComponentLocation().Equals(Shoulder, .1)
					&& Complete->GetComponentScale().X < .25);
			}
			else AddError(TEXT("Missing two-clue reward"));
			FString Unused;
			Controller->AppendDiscoveryCheckpoint(Unused);
			Controller->RestoreDiscoveryCheckpoint(Unused);
			TestTrue(TEXT("A carried coin survives a retry"), Controller->HasRavenCoin());
			TestTrue(TEXT("Retry restores discoveries without replaying the seal"),
				!Controller->DiscoverySeal.IsValid() && Controller->GetDiscoveryCount() == 2);
		}
		// Resolve both directions of a confirmed team hit against a real poise component.
		auto* Support = Instance->GetSubsystem<UCompanionCombatSubsystem>();
		auto* Target = World->SpawnActor<AActor>(Spawn);
		if (TestNotNull(TEXT("Combat support"), Support) && TestNotNull(TEXT("Poise target"), Target))
		{
			auto* HP = NewObject<UAesirHealthComponent>(Target);
			HP->RegisterComponent();
			HP->SynchronizeHealthFromGAS(100.f, 100.f);
			NewObject<UAesirCombatStateComponent>(Target)->RegisterComponent();
			auto* Poise = NewObject<UAesirPoiseComponent>(Target);
			Poise->RegisterComponent();
			Support->BeginLocalBossEncounter(Target);
			Poise->OpenCounterWindow(1.f);
			Support->ResolveTeamHit(false);
			TestTrue(TEXT("A reserved counter cannot spend the coin"), Controller->HasRavenCoin() && Poise->IsCounterWindowOpen());
			Poise->ResetPoise();
			Poise->ApplyPoiseDamage(Poise->GetMaxPoise() - 17.f);
			Support->ResolveTeamHit(true);
			TestTrue(TEXT("No coin lost to overkill"), Controller->HasRavenCoin() && Poise->IsBroken());
			Poise->ResetPoise();
			Support->ResolveTeamHit(false);
			TestEqual(TEXT("Raven strike earns eight bonus poise damage"), Poise->GetMaxPoise() - Poise->GetCurrentPoise(), 26.f);
			FString Spent;
			Controller->AppendDiscoveryCheckpoint(Spent);
			Controller->RestoreDiscoveryCheckpoint(FString());
			Controller->RestoreDiscoveryCheckpoint(Spent);
			TestTrue(TEXT("Retry preserves the clues but not a consumed coin"),
				!Controller->HasRavenCoin() && Controller->GetDiscoveryCount() == 2);
			Support->ResolveTeamHit(true);
			TestEqual(TEXT("Later combos return to eighteen poise damage"), Poise->GetMaxPoise() - Poise->GetCurrentPoise(), 44.f);
			Poise->ResetPoise();
			Poise->ApplyPoiseDamage(Poise->GetMaxPoise() - 22.f);
			Controller->RestoreDiscoveryCheckpoint(TEXT("?AesirRavenChest=1?AesirRavenWall=1"));
			Support->ResolveTeamHit(true);
			TestTrue(TEXT("Arrow-first can spend a coin to break the last four points"), Poise->IsBroken() && !Controller->HasRavenCoin());
			Support->EndLocalBossEncounter();
			Target->Destroy();
		}
		// Recreate the actual authored wall without depending on the Main map.
		Controller->RestoreDiscoveryCheckpoint(FString());
		auto* Wall = World->SpawnActor<ADecalActor>(FVector(3377, 24, 2719), FRotator::ZeroRotator, Spawn);
		PlayerPawn->SetActorLocation(FVector(3520, 125, 2630));
		Companion->SetActorLocation(FVector(3500, 300, 2630));
		TestTrue(TEXT("Passing a wall records a sighting without collecting it"),
			Wall && UpdateClue(41.0, false) && Controller->Discovery == EDiscovery::Noticed &&
			Controller->LastNoticedClue == 0 && Controller->GetDiscoveryCount() == 0);
		PlayerPawn->SetActorLocation(FVector(3860, 125, 2630));
		TestFalse(TEXT("Leaving the wall frees Alice before the edge of the site"), UpdateClue(41.7, false));
		TestTrue(TEXT("The old prompt is gone"), Controller->GetDiscoveryHint().IsEmpty());
		PlayerPawn->SetActorLocation(FVector(4450, -555, 2700));
		Companion->SetActorLocation(FVector(4270, -555, 2700));
		Controller->StationarySince = 42.0;
		TestTrue(TEXT("First missed site can be revisited by invitation"),
			UpdateClue(47.0) && Controller->Discovery == EDiscovery::Suggesting &&
			Controller->DiscoveryTarget.Get() == Wall && Controller->GetDiscoveryHint().ToString().Contains(TEXT("[F]")));
		TestFalse(TEXT("No navigation data means no guide movement"), Controller->StartClueGuide(*PlayerPawn));
		TestFalse(TEXT("Ignoring the offer never forces a walk"), UpdateClue(47.2, false));
		TestFalse(TEXT("Passing the same site cannot spam offers"), UpdateClue(53.0));

		// Model a completed move, with the player still a few steps behind.
		auto ArriveAtWall = [&]()
		{
			Controller->Discovery = EDiscovery::Guiding;
			Controller->DiscoveryTarget = Wall;
			Controller->DiscoveryIndex = 0;
			Controller->DiscoverySince = 54.0;
			Controller->ClosestClueDistance = 650.0;
			Companion->SetActorLocation(FVector(3490, 123, 2630));
			PlayerPawn->SetActorLocation(FVector(4100, 123, 2630));
		};
		ArriveAtWall();
		TestTrue(TEXT("Guide looks back and waits"), UpdateClue(55.0) && Controller->Discovery == EDiscovery::Guiding);
		PlayerPawn->SetActorLocation(FVector(4310, 123, 2630));
		TestFalse(TEXT("Turning away releases the guide"), UpdateClue(55.5, false));
		ArriveAtWall();
		PlayerPawn->SetActorLocation(FVector(3690, 123, 2630));
		TestTrue(TEXT("Catching up starts examination"), UpdateClue(56.0) && Controller->Discovery == EDiscovery::Studying);
		TestEqual(TEXT("A guide never completes a clue for the player"), Controller->GetDiscoveryCount(), 0);
		ArriveAtWall();
		TestFalse(TEXT("Standing still cannot strand Alice indefinitely"), UpdateClue(70.1));
		ArriveAtWall();
		Controller->RestoreDiscoveryCheckpoint(TEXT("?AesirRavenWall=1?AesirRavenChest=1"));
		TestTrue(TEXT("Restoring clears the guide, not just the text"), Controller->Discovery == EDiscovery::None &&
			!Controller->DiscoveryTarget.IsValid() && Controller->LastNoticedClue == INDEX_NONE &&
			!Controller->bSuggestedMissingClue && Controller->GetDiscoveryCount() == 2);
		PlayerPawn->SetActorLocation(OriginalPlayer);
		Companion->SetActorLocation(OriginalCompanion);

		Companion->GetCharacterMovement()->Velocity = FVector(300.0f, 0.0f, 0.0f);
		Controller->Discovery = AAesirCompanionAIController::EDiscovery::Walking;
		Controller->DiscoveryMove = FAIRequestID(50);
		Controller->DiscoveryHint = FText::FromString(TEXT("Investigate"));
		Controller->ApproachId = FAIRequestID(51);
		Controller->PendingGesture = TEXT("gesture.nod");
		Controller->AttendUntil = 12.0;
		Chat->OnDirectiveReceived.Broadcast(Directive);
		TestFalse(TEXT("Wait cancels clue movement"), Controller->DiscoveryMove.IsValid());
		TestTrue(TEXT("Wait clears the clue prompt"), Controller->GetDiscoveryHint().IsEmpty());
		TestFalse(TEXT("Wait cannot interact with the clue"), Controller->InspectDiscovery());
		TestFalse(TEXT("Wait cancels any approach"), Controller->ApproachId.IsValid());
		TestTrue(TEXT("Wait drops a prior reply"), Controller->PendingGesture.IsEmpty());
		TestEqual(TEXT("Wait clears prior attention"), Controller->AttendUntil, 0.0);
		TestTrue(TEXT("A valid wait actually stops character velocity"), Companion->GetVelocity().IsNearlyZero());
		TestTrue(TEXT("Wait becomes the active command"), Controller->IsWaitingForPlayerCommand());
		TestEqual(TEXT("Local action retains the service directive ID"), Controller->GetActiveExplorationDirectiveId(), Directive.DirectiveId);

		// If duplicate processing ran StopMovementImmediately again, this externally set velocity would be cleared.
		Companion->GetCharacterMovement()->Velocity = FVector(10.0f, 0.0f, 0.0f);
		Chat->OnDirectiveReceived.Broadcast(Directive);
		TestEqual(TEXT("A duplicate directive has no second physical side effect"), Companion->GetVelocity(), FVector(10.0f, 0.0f, 0.0f));

		FCompanionAgentDirective Old = Directive;
		Old.DirectiveId = TEXT("cccccccc-cccc-4ccc-8ccc-cccccccccccc");
		Old.ContextGeneration--;
		Chat->OnDirectiveReceived.Broadcast(Old);
		TestEqual(TEXT("Old generation cannot stop movement or replace the active command"), Companion->GetVelocity(), FVector(10.0f, 0.0f, 0.0f));
		TestEqual(TEXT("Old generation leaves current directive identity intact"), Controller->GetActiveExplorationDirectiveId(), Directive.DirectiveId);

		FCompanionAgentDirective Expired = Old;
		Expired.ContextGeneration = Chat->ContextGeneration;
		Expired.ValidUntilSeconds = FPlatformTime::Seconds() - 0.01;
		Chat->OnDirectiveReceived.Broadcast(Expired);
		TestEqual(TEXT("Expired response cannot mutate local movement"), Companion->GetVelocity(), FVector(10.0f, 0.0f, 0.0f));

		FCompanionAgentDirective Follow = Directive;
		Follow.DirectiveId = TEXT("dddddddd-dddd-4ddd-8ddd-dddddddddddd");
		Follow.ActionType = TEXT("follow");
		Follow.TargetId = TEXT("party.player");
		TestNull(TEXT("This fixture intentionally has no navigation system"), World->GetNavigationSystem());
		AddExpectedMessage(TEXT("Companion follow failed:"), ELogVerbosity::Warning);
		Chat->OnDirectiveReceived.Broadcast(Follow);
		TestFalse(TEXT("A failed navigation request is not reported as following"), Controller->IsFollowingPlayerCommand());
		TestEqual(TEXT("Failed follow does not claim its directive was applied"), Controller->GetActiveExplorationDirectiveId(), Directive.DirectiveId);

		++Chat->ContextGeneration;
		Controller->PendingGesture = TEXT("gesture.think");
		Controller->ApproachId = FAIRequestID(52);
		Chat->OnConversationReset.Broadcast();
		TestTrue(TEXT("Reset drops deferred gesture"), Controller->PendingGesture.IsEmpty());
		TestFalse(TEXT("Reset releases approach"), Controller->ApproachId.IsValid());
		TestFalse(TEXT("Context reset clears wait"), Controller->IsWaitingForPlayerCommand());
		TestTrue(TEXT("Context reset clears directive identity"), Controller->GetActiveExplorationDirectiveId().IsEmpty());
		Chat->OnDirectiveReceived.Broadcast(Directive);
		TestFalse(TEXT("A late old-generation callback cannot revive wait"), Controller->IsWaitingForPlayerCommand());

		// Simulate the Blueprint health component in this native, asset-free world.
		auto* AliceHealth = NewObject<UAesirHealthComponent>(Companion);
		Controller->CompanionHealth = AliceHealth;
		AliceHealth->SynchronizeHealthFromGAS(100.f, 100.f);
		const FText ClueLine = Controller->GetVictoryLine();
		TestFalse(TEXT("Surviving Alice remembers both clues on victory"), ClueLine.IsEmpty());
		const auto ClueExchange = Controller->GetVictoryExchange();
		TestFalse(TEXT("Bridge conversation has a reply"), ClueExchange.PlayerReply.IsEmpty());
		Controller->Discovery = EDiscovery::CampStory;
		Controller->bHeardCampStory = true;
		Controller->EndDiscovery();
		TestTrue(TEXT("The story outlasts its gesture"), Controller->HeardCampStory());
		const auto RavenExchange = Controller->GetVictoryExchange();
		TestFalse(TEXT("Hearing the story changes the bridge reply"),
			RavenExchange.PlayerReply.EqualTo(ClueExchange.PlayerReply));
		TestFalse(TEXT("Alice answers the story reply"), RavenExchange.Response.IsEmpty());
		FString RetryOptions(TEXT("?AesirRetry=1?AesirRetryGate=TestGate"));
		Controller->AppendDiscoveryCheckpoint(RetryOptions);
		Controller->RestoreDiscoveryCheckpoint(TEXT("?AesirRetry=1"));
		TestFalse(TEXT("Fresh start has no story"), Controller->HeardCampStory());
		TestEqual(TEXT("Fresh start has no clues"), Controller->GetDiscoveryCount(), 0);
		Controller->RestoreDiscoveryCheckpoint(RetryOptions);
		TestTrue(TEXT("Retry remembers the bridge ending"),
			Controller->GetVictoryExchange().Response.EqualTo(RavenExchange.Response));
		Controller->Discovered.Remove(0);
		FString LessonOptions(TEXT("?AesirRetry=1?AesirRetryLesson=TestLesson"));
		Controller->AppendDiscoveryCheckpoint(LessonOptions);
		Controller->RestoreDiscoveryCheckpoint(FString());
		Controller->RestoreDiscoveryCheckpoint(LessonOptions);
		TestTrue(TEXT("Retry preserves the exact clue"), Controller->GetDiscoveryCount() == 1 && Controller->Discovered.Contains(1));
		Controller->Discovered.Reset();
		TestFalse(TEXT("Alice answers differently after finding both clues"),
			Controller->GetVictoryExchange().Response.EqualTo(ClueExchange.Response));
		const FText NormalLine = Controller->GetVictoryLine();
		TestFalse(TEXT("The story alone cannot qualify for the bridge ending"),
			NormalLine.EqualTo(RavenExchange.Opening));
		TestFalse(TEXT("Without both clues Alice avoids the bridge callback"), NormalLine.EqualTo(ClueLine));
		Controller->ObserveCallout(FText::GetEmpty(), FLinearColor::White, 1.2f);
		auto Warn = [Controller](float HP, double Now, bool bChat = false)
		{
			return Controller->TryWarnPlayer(HP, 200.f, Now, bChat);
		};
		TestFalse(TEXT("A combat callout keeps priority"), Warn(40.f, 0.5));
		TestFalse(TEXT("An open chat delays the warning"), Warn(40.f, 2.0, true));
		TestFalse(TEXT("Zero health is too late to warn"), Warn(0.f, 2.1));
		TestFalse(TEXT("Above 30 percent stays quiet"), Warn(61.f, 2.2));
		TestTrue(TEXT("30 percent triggers one warning"), Warn(60.f, 3.0));
		TestFalse(TEXT("A near miss changes the victory response"), Controller->GetVictoryLine().EqualTo(NormalLine));
		TestFalse(TEXT("Healing to 50 percent only re-arms"), Warn(100.f, 4.0));
		TestFalse(TEXT("A second injury still respects cooldown"), Warn(35.f, 20.9));
		TestTrue(TEXT("A new low-health episode can warn after cooldown"), Warn(35.f, 21.1));
		TestFalse(TEXT("A small heal does not re-arm"), Warn(99.f, 25.0));
		TestFalse(TEXT("Continuous low health never repeats"), Warn(24.f, 60.0));
		Controller->Discovered.Add(0);
		Controller->Discovered.Add(1);
		const auto WoundedExchange = Controller->GetVictoryExchange();
		TestFalse(TEXT("Checking for wounds takes priority over the story"),
			WoundedExchange.PlayerReply.EqualTo(RavenExchange.PlayerReply));
		TestFalse(TEXT("Wounded player can answer"), WoundedExchange.PlayerReply.IsEmpty());
		TestFalse(TEXT("Alice's reply advances the dialogue"), WoundedExchange.Response.EqualTo(WoundedExchange.Opening));
		AliceHealth->SynchronizeHealthFromGAS(0.f, 100.f);
		TestTrue(TEXT("No reply for fallen Alice"), Controller->GetVictoryExchange().PlayerReply.IsEmpty());
		TestTrue(TEXT("Fallen Alice cannot speak on victory"), Controller->GetVictoryLine().IsEmpty());
		Controller->CompanionHealth.Reset();

		// Prevent shutdown from making HTTP calls for this synthetic binding.
		Chat->bBindingReady = false;
		Chat->bContextActive = false;
		Chat->Binding = CompanionScoped::FBinding{};
	}
	Instance->Shutdown();
	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	Instance->RemoveFromRoot();
	return bSpawned;
}

#endif
