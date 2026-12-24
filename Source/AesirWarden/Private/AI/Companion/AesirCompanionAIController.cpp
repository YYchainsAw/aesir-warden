#include "AI/Companion/AesirCompanionAIController.h"
#include "AI/Companion/AliceDialogue.h"

#include "AI/Companion/TacticalOrderComponent.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "AI/Companion/BehaviorTree/AesirBTTask_ExecuteCompanionDirective.h"
#include "AesirWarden.h"
#include "BrainComponent.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Bool.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_String.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Object.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "Framework/Flow/AesirBossEntrance.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationSystem.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Services/Companion/CompanionChatSubsystem.h"

namespace
{
	constexpr float FollowAcceptanceRadius = 140.0f;
	constexpr int32 MaxRememberedDirectiveIds = 256;
	const FName CombatPendingKey(TEXT("ScopedCombatHasDirective"));
	const FName CombatDirectiveKey(TEXT("ScopedCombatDirectiveId"));
	const FName CombatTargetKey(TEXT("ScopedCombatTarget"));

	// Select a glance within the visible side of the body, without overriding path steering.
	double RelativeBearing(const AActor& Observer, const AActor* Target)
	{
		if (!IsValid(Target)) return 0.0;
		const FVector ToTarget = Target->GetActorLocation() - Observer.GetActorLocation();
		const double Angle = FMath::FindDeltaAngleDegrees(Observer.GetActorRotation().Yaw, ToTarget.Rotation().Yaw);
		return FMath::Abs(Angle) <= 110.0 ? Angle : 0.0;
	}

	// The behavior tree follows the controller, explicit orders follow its pawn.
	bool IsPlayerMove(const UPathFollowingComponent* Path, const ACharacter* Player)
	{
		const AActor* Goal = Path ? Path->GetMoveGoal() : nullptr;
		return Goal && Player && (Goal == Player || Goal == Player->GetController());
	}

	bool ContainsCombatTask(const UBTCompositeNode* Composite)
	{
		if (!Composite) { return false; }
		for (const FBTCompositeChild& Child : Composite->Children)
		{
			if ((Child.ChildTask && Child.ChildTask->IsA<UAesirBTTask_ExecuteCompanionDirective>()) ||
				ContainsCombatTask(Child.ChildComposite)) { return true; }
		}
		return false;
	}
}

void AAesirCompanionAIController::UpdateControlRotation(float DeltaTime, bool bUpdatePawn)
{
	auto* Combat = ScopedCombatComponent.Get();
	APawn* Alice = GetPawn();
	if (Alice && Combat && (Combat->IsExecutingCombatAbility() || Combat->GetStepTarget()))
	{
		if (const AActor* Target = Combat->GetStepTarget() ? Combat->GetStepTarget() : Combat->GetCombatTarget(); IsValid(Target))
		{
			const FVector Direction = (Target->GetActorLocation() - Alice->GetActorLocation()).GetSafeNormal2D();
			if (!Direction.IsNearlyZero())
			{
				const FRotator Aim = FMath::RInterpConstantTo(Alice->GetActorRotation(), Direction.Rotation(), DeltaTime, 420.f);
				SetControlRotation(Aim);
				if (bUpdatePawn) Alice->SetActorRotation(Aim);
				return;
			}
		}
	}
	Super::UpdateControlRotation(DeltaTime, bUpdatePawn);
}

void AAesirCompanionAIController::OnPossess(APawn* InPawn)
{
	ReleaseBindings();
	ResetExplorationCommand(false);
	Super::OnPossess(InPawn);

	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It)
	{
		LevelFlowDirector = *It;
		const EAesirLevelFlowState State = It->GetFlowState();
		bWaitingForLevelStart = State == EAesirLevelFlowState::Uninitialized ||
			State == EAesirLevelFlowState::MainMenu || State == EAesirLevelFlowState::OpeningCinematic;
		It->OnFlowStateChanged.AddUniqueDynamic(this, &AAesirCompanionAIController::HandleFlowStateChanged);
		break;
	}
	if (IsValid(InPawn))
	{
		ScopedCombatComponent = InPawn->FindComponentByClass<UAesirCompanionCombatComponent>();
		if (UAesirCompanionCombatComponent* Combat = ScopedCombatComponent.Get())
		{
			Combat->OnPendingDirectiveChanged.AddUObject(this, &AAesirCompanionAIController::UpdateCombatBlackboard);
		}
		CompanionHealth = InPawn->FindComponentByClass<UAesirHealthComponent>();
		if (UAesirHealthComponent* Health = CompanionHealth.Get())
		{
			Health->OnDeath.AddUniqueDynamic(this, &AAesirCompanionAIController::HandleCompanionDeath);
		}
	}
	if (UGameInstance* Instance = GetGameInstance())
	{
		if (UCompanionChatSubsystem* Chat = Instance->GetSubsystem<UCompanionChatSubsystem>())
		{
			Chat->OnReplyReceived.AddUniqueDynamic(this, &AAesirCompanionAIController::HandleExplorationReply);
			Chat->OnDirectiveReceived.AddUniqueDynamic(this, &AAesirCompanionAIController::HandleAgentDirective);
			Chat->OnConversationReset.AddUniqueDynamic(this, &AAesirCompanionAIController::HandleConversationReset);
			Chat->OnCombatHandoffStarted.AddUniqueDynamic(this, &AAesirCompanionAIController::HandleConversationReset);
		}
	}
	StartDefaultBehavior();
	StartFollowTrail();
	RefreshGestureTimer();
}

bool AAesirCompanionAIController::IsExplorationAllowed() const
{
	const UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || bWaitingForLevelStart || !IsValid(GetPawn()))
		return false;
	if (const AAesirCombatPrototypeGameMode* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		Mode && Mode->GetMatchResult() != EAesirMatchResult::None)
		return false;
	if (const UAesirHealthComponent* Health = CompanionHealth.Get(); Health && Health->HasBegunPlay() && Health->IsDead())
		return false;
	if (const APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0))
	{
		if (const AAesirPlayerCharacter* AesirPlayer = Cast<AAesirPlayerCharacter>(Player);
			AesirPlayer && AesirPlayer->HasActorBegunPlay() && AesirPlayer->GetGASHealth() <= 0.0f)
			return false;
		const UAesirHealthComponent* Health = Player->FindComponentByClass<UAesirHealthComponent>();
		if (Health && Health->HasBegunPlay() && Health->IsDead())
			return false;
	}
	const AAesirLevelFlowDirector* Flow = LevelFlowDirector.Get();
	return !Flow || Flow->GetFlowState() == EAesirLevelFlowState::Exploration;
}

void AAesirCompanionAIController::StartDefaultBehavior()
{
	const UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || bWaitingForLevelStart)
		return;
	if (const AAesirCombatPrototypeGameMode* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		Mode && Mode->GetMatchResult() != EAesirMatchResult::None)
		return;
	const AAesirLevelFlowDirector* Flow = LevelFlowDirector.Get();
	const bool bGameplayPhase = !Flow || Flow->GetFlowState() == EAesirLevelFlowState::Exploration ||
		Flow->GetFlowState() == EAesirLevelFlowState::BossCombat;
	if (!bGameplayPhase || !IsValid(GetPawn()) || !BehaviorTreeAsset)
		return;
	if (const UAesirHealthComponent* Health = CompanionHealth.Get(); Health && Health->HasBegunPlay() && Health->IsDead())
		return;
	if (const APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0))
	{
		if (const AAesirPlayerCharacter* AesirPlayer = Cast<AAesirPlayerCharacter>(Player);
			AesirPlayer && AesirPlayer->HasActorBegunPlay() && AesirPlayer->GetGASHealth() <= 0.0f)
			return;
		const UAesirHealthComponent* Health = Player->FindComponentByClass<UAesirHealthComponent>();
		if (Health && Health->HasBegunPlay() && Health->IsDead())
			return;
	}
	UBrainComponent* Brain = GetBrainComponent();
	const UBehaviorTreeComponent* BehaviorTree = Cast<UBehaviorTreeComponent>(Brain);
	const bool bTreePaused = BehaviorTree && BehaviorTree->TreeHasBeenStarted() && BehaviorTree->IsPaused();
	if (!Brain || (!Brain->IsRunning() && !bTreePaused))
	{
		RunBehaviorTree(BehaviorTreeAsset);
	}
	ConfigureCombatBehaviorTree();
}

void AAesirCompanionAIController::ConfigureCombatBehaviorTree()
{
	UAesirCompanionCombatComponent* Combat = ScopedCombatComponent.Get();
	if (!Combat) { return; }
	const UBehaviorTreeComponent* Tree = Cast<UBehaviorTreeComponent>(GetBrainComponent());
	const UBlackboardComponent* CombatBlackboard = GetBlackboardComponent();
	const bool bSchemaMatches = CombatBlackboard &&
		CombatBlackboard->GetKeyType(CombatBlackboard->GetKeyID(CombatPendingKey)) == UBlackboardKeyType_Bool::StaticClass() &&
		CombatBlackboard->GetKeyType(CombatBlackboard->GetKeyID(CombatDirectiveKey)) == UBlackboardKeyType_String::StaticClass() &&
		CombatBlackboard->GetKeyType(CombatBlackboard->GetKeyID(CombatTargetKey)) == UBlackboardKeyType_Object::StaticClass();
	const bool bReady = Tree && Tree->TreeHasBeenStarted() && Tree->GetRootTree() == BehaviorTreeAsset && BehaviorTreeAsset &&
		ContainsCombatTask(BehaviorTreeAsset->RootNode) && bSchemaMatches;
	Combat->SetBehaviorTreeRoutingEnabled(bReady);
	if (bReady)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Companion BT combat routing ready: controller=%s tree=%s"),
			*GetName(), *GetNameSafe(BehaviorTreeAsset));
	}
	UpdateCombatBlackboard();
}

void AAesirCompanionAIController::UpdateCombatBlackboard()
{
	UBlackboardComponent* CombatBlackboard = GetBlackboardComponent();
	UAesirCompanionCombatComponent* Combat = ScopedCombatComponent.Get();
	if (!CombatBlackboard || CombatBlackboard->GetKeyID(CombatPendingKey) == FBlackboard::InvalidKey) { return; }
	const bool bPending = Combat && Combat->IsBehaviorTreeRoutingEnabled() && Combat->HasPendingCombatDirective();
	if (bPending)
	{
		// Publish the identity and target before the decorator observes its wake-up key.
		CombatBlackboard->SetValueAsString(CombatDirectiveKey, Combat->GetPendingCombatDirectiveId());
		CombatBlackboard->SetValueAsObject(CombatTargetKey, Combat->GetCombatTarget());
		CombatBlackboard->SetValueAsBool(CombatPendingKey, true);
	}
	else
	{
		CombatBlackboard->SetValueAsBool(CombatPendingKey, false);
		CombatBlackboard->ClearValue(CombatDirectiveKey);
		CombatBlackboard->ClearValue(CombatTargetKey);
	}
}

FPathFollowingRequestResult AAesirCompanionAIController::MoveTo(const FAIMoveRequest& MoveRequest, FNavPathSharedPtr* OutPath)
{
	// Keep the behavior tree's tracked actor and path options, but stop as close
	// as an explicit follow. A wide arrival radius can straddle two stair flights.
	const APlayerController* Target = Cast<APlayerController>(MoveRequest.GetGoalActor());
	if (Target && Target->GetPawn() && Target == UGameplayStatics::GetPlayerController(this, 0) &&
		LevelFlowDirector.IsValid() && IsExplorationAllowed())
	{
		FAIMoveRequest Follow = MoveRequest;
		Follow.SetAcceptanceRadius(FollowAcceptanceRadius);
		return Super::MoveTo(Follow, OutPath);
	}
	return Super::MoveTo(MoveRequest, OutPath);
}

void AAesirCompanionAIController::StartFollowTrail()
{
	UPathFollowingComponent* Path = GetPathFollowingComponent();
	if (!Path || Path->PostProcessMove.IsBound() || !LevelFlowDirector.IsValid() || !IsExplorationAllowed()) return;

	Path->PostProcessMove.BindUObject(this, &AAesirCompanionAIController::SteerAlongTrail);
	GetWorldTimerManager().SetTimer(FollowTrailTimer, this, &AAesirCompanionAIController::SampleFollowTrail, 0.05f, true);
}

void AAesirCompanionAIController::StopFollowTrail()
{
	GetWorldTimerManager().ClearTimer(FollowTrailTimer);
	if (UPathFollowingComponent* Path = GetPathFollowingComponent(); Path && Path->PostProcessMove.IsBoundToObject(this))
		Path->PostProcessMove.Unbind();
	FollowTrail.Reset();
	SeparatedSince = -1.;
	NextYieldAt = 0.;
	FollowProgressAt = -1.;
	TrailPlayer.Reset();
	RestoreFollowMovement();
}

void AAesirCompanionAIController::RestoreFollowMovement()
{
	BlockedSince = -1.0;
	if (NormalWalkSpeed.IsSet() && GetCharacter())
		GetCharacter()->GetCharacterMovement()->MaxWalkSpeed = NormalWalkSpeed.GetValue();
	NormalWalkSpeed.Reset();
}

FVector AAesirCompanionAIController::YieldSide(const FVector& Offset, const FVector& Input, double Clearance)
{
	// Use intended movement, since velocity is often already zero against a capsule.
	const FVector Forward = Input.GetSafeNormal2D();
	const double Ahead = FVector::DotProduct(Forward, Offset);
	if (Ahead <= 0. || Ahead > Clearance + 65. || FMath::Abs(Offset.Z) > 65.) return FVector::ZeroVector;
	const FVector Side = FVector::CrossProduct(FVector::UpVector, Forward);
	const double Lateral = FVector::DotProduct(Side, Offset);
	if (FMath::Abs(Lateral) >= Clearance) return FVector::ZeroVector;
	return Lateral < 0. ? -Side : Side;
}

void AAesirCompanionAIController::YieldToPlayer(ACharacter& Player)
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetCharacter());
	const double Now = GetWorld()->GetTimeSeconds();
	if (!Alice || Now < NextYieldAt || bWaitingForPlayerCommand || bFollowingPlayerCommand ||
		Discovery != EDiscovery::None || ApproachId.IsValid() || GetMoveStatus() != EPathFollowingStatus::Idle ||
		(CombatLesson.IsValid() && CombatLesson->IsActive()) || !Alice->GetCharacterMovement()->IsMovingOnGround() ||
		!Player.GetCharacterMovement()->IsMovingOnGround()) return;

	const FVector Start = Alice->GetCharacterMovement()->GetActorFeetLocation();
	const FVector Feet = Player.GetCharacterMovement()->GetActorFeetLocation();
	const double Clearance = Player.GetCapsuleComponent()->GetScaledCapsuleRadius() +
		Alice->GetCapsuleComponent()->GetScaledCapsuleRadius() + 8.;
	const FVector Side = YieldSide(Start - Feet, Player.GetLastMovementInputVector(), Clearance);
	if (Side.IsNearlyZero()) return;
	auto* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	if (!Nav) return;
	NextYieldAt = Now + .35;
	const double Offset = FVector::DotProduct(Start - Feet, Side);
	for (const double Sign : {1., -1.})
	{
		const FVector Spot = Start + Side * (Sign * (Clearance + 45.) - Offset);
		FNavLocation Goal;
		FVector Hit;
		if (!Nav->ProjectPointToNavigation(Spot, Goal, FVector(35,35,55), &Alice->GetNavAgentPropertiesRef()) ||
			FMath::Abs(FVector::DotProduct(Goal.Location - Feet, Side)) < Clearance + 12. ||
			FMath::PointDistToSegment(Feet, Start, Goal.Location) < Clearance - 12. ||
			UNavigationSystemV1::NavigationRaycast(this, Start, Goal.Location, Hit, nullptr, this)) continue;
		FAIMoveRequest Request(Goal.Location);
		Request.SetAllowPartialPath(false);
		Request.SetReachTestIncludesAgentRadius(false);
		Request.SetAcceptanceRadius(10.f);
		Request.SetProjectGoalLocation(false);
		if (Super::MoveTo(Request).Code != EPathFollowingRequestResult::RequestSuccessful) continue;
		Alice->StopExplorationGesture();
		UE_LOG(LogAesirWarden, Verbose, TEXT("ALICE_YIELD: move=%.0f"), FVector::Dist2D(Start, Goal.Location));
		return;
	}
}

bool AAesirCompanionAIController::NeedsFollowRepath(const FVector& Here, const FVector& Leader, double Now)
{
	// A failed BT move can alternate between moving and idle at a broken stair.
	// Measure displacement across requests rather than their individual lifetimes.
	if (bWaitingForPlayerCommand || Discovery != EDiscovery::None || ApproachId.IsValid() ||
		FVector::DistSquared(Here, Leader) < FMath::Square(620.))
	{
		FollowProgressAt = -1.;
		return false;
	}
	if (FollowProgressAt < 0. || FVector::DistSquared(Here, FollowProgressPoint) > FMath::Square(38.))
	{
		FollowProgressPoint = Here;
		FollowProgressAt = Now;
		return false;
	}
	if (Now - FollowProgressAt < 1.35) return false;
	FollowProgressAt = Now;
	return true;
}

void AAesirCompanionAIController::RecoverFollow(ACharacter& Player)
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetCharacter());
	const auto* Path = GetPathFollowingComponent();
	if (!Alice || !Path || !Alice->GetCharacterMovement()->IsMovingOnGround() ||
		(CombatLesson.IsValid() && CombatLesson->IsActive()) ||
		(Path->GetStatus() != EPathFollowingStatus::Idle && !IsPlayerMove(Path, &Player))) return;

	const FVector Here = Alice->GetCharacterMovement()->GetActorFeetLocation();
	const FVector Feet = Player.GetCharacterMovement()->GetActorFeetLocation();
	auto* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	if (!Nav || !NeedsFollowRepath(Here, Feet, GetWorld()->GetTimeSeconds())) return;

	// Rejoin a nearby point the player actually crossed. For nearby separations avoid resetting
	// the behavior tree or replacing a player-issued wait with autonomous movement.
	// Bound navigation work even if the whole sample trail is off the current navmesh.
	int32 Requests = 0;
	for (const FVector& Point : FollowTrail)
	{
		const double Gap = FVector::DistSquared2D(Here, Point);
		if (Gap < FMath::Square(175.) || Gap > FMath::Square(820.) ||
			FVector::DistSquared(Point, Feet) >= FVector::DistSquared(Here, Feet)) continue;
		FNavLocation Projected;
		if (!Nav->ProjectPointToNavigation(Point, Projected, FVector(65,65,85), &Alice->GetNavAgentPropertiesRef())) continue;
		if (++Requests > 3) break;
		FAIMoveRequest Request(Projected.Location);
		Request.SetAllowPartialPath(false);
		Request.SetProjectGoalLocation(false);
		Request.SetAcceptanceRadius(24.f);
		if (Super::MoveTo(Request).Code != EPathFollowingRequestResult::RequestSuccessful) continue;
		Alice->StopExplorationGesture();
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_FOLLOW_REJOIN: from=%s goal=%s"),
			*Here.ToCompactString(), *Projected.Location.ToCompactString());
		return;
	}
	if (MoveToActor(&Player, FollowAcceptanceRadius, true, true, true, nullptr, false) == EPathFollowingRequestResult::RequestSuccessful)
	{
		Alice->StopExplorationGesture();
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_FOLLOW_REPATH: gap=%.1f"), FVector::Dist(Here, Feet));
	}
}

bool AAesirCompanionAIController::TryCatchUpTeleport(ACharacter& Player)
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetCharacter());
	const double Now = GetWorld()->GetTimeSeconds();
	if (!Alice || Alice->GetCompanionId() != TEXT("companion.alice") || bWaitingForPlayerCommand ||
		!Player.GetCharacterMovement()->IsMovingOnGround() || !Player.GetController() || Player.GetController()->IsMoveInputIgnored() ||
		FVector::DistSquared(Player.GetActorLocation(), Alice->GetActorLocation()) < FMath::Square(2500.))
	{
		SeparatedSince = -1.;
		return false;
	}
	if (SeparatedSince < 0.) SeparatedSince = Now;
	if (Now - SeparatedSince < 2. || Now < NextCatchUpAt) return false;
	NextCatchUpAt = Now + .5; // Bound retries while the navmesh streams in.
	auto* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	if (!Nav) return false;
	const FVector Feet = Player.GetCharacterMovement()->GetActorFeetLocation();
	const FVector Back = -Player.GetActorForwardVector().GetSafeNormal2D();
	const auto* Capsule = Alice->GetCapsuleComponent();
	const double HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(AliceCatchUp), false, Alice);
	// Prefer three metres directly behind. Try adjacent angles on narrow stairs.
	const auto* PC = Cast<APlayerController>(Player.GetController());
	int32 Width = 0, Height = 0;
	if (PC) PC->GetViewportSize(Width, Height);
	TOptional<FVector> VisibleFallback;
	TOptional<FVector> Landing;
	for (double Angle : {0., 24., -24., 48., -48.})
	{
		const FVector Spot = Feet + Back.RotateAngleAxis(Angle, FVector::UpVector) * 300.;
		FNavLocation Goal;
		FVector Block;
		if (!Nav->ProjectPointToNavigation(Spot, Goal, FVector(45,45,140), &Alice->GetNavAgentPropertiesRef()) ||
			UNavigationSystemV1::NavigationRaycast(this, Feet, Goal.Location, Block, nullptr, this)) continue;
		FHitResult Floor;
		if (!GetWorld()->LineTraceSingleByChannel(Floor, Goal.Location + FVector(0,0,60),
			Goal.Location - FVector(0,0,65), ECC_Pawn, Query) ||
			!Alice->GetCharacterMovement()->IsWalkable(Floor)) continue;
		const FVector Center = Floor.ImpactPoint + FVector(0,0,HalfHeight + 3.);
		if (GetWorld()->OverlapBlockingTestByProfile(Center, FQuat::Identity,
			Capsule->GetCollisionProfileName(), Capsule->GetCollisionShape(), Query)) continue;
		FVector2D Screen;
		if (Width > 0 && Height > 0 && PC && PC->ProjectWorldLocationToScreen(Center, Screen) &&
			Screen.X >= 0 && Screen.X <= Width && Screen.Y >= 0 && Screen.Y <= Height)
		{
			if (!VisibleFallback) VisibleFallback = Center;
			continue;
		}
		Landing = Center;
		break;
	}
	if (!Landing) Landing = VisibleFallback;
	if (Landing && Alice->TeleportTo(Landing.GetValue(), Player.GetActorRotation(), false, true))
	{
		StopMovement();
		Alice->StopExplorationGesture();
		Alice->GetCharacterMovement()->StopMovementImmediately();
		Alice->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		FollowTrail.Reset();
		FollowProgressAt = SeparatedSince = -1.;
		NextCatchUpAt = Now + 5.;
		RestoreFollowMovement();
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CATCH_UP: distance=%.0f"), FVector::Dist2D(Landing.GetValue(), Feet));
		return true;
	}
	return false;
}

void AAesirCompanionAIController::SampleFollowTrail()
{
	ACharacter* Player = UGameplayStatics::GetPlayerCharacter(this, 0);
	if (!Player || !GetCharacter() || !LevelFlowDirector.IsValid() || !IsExplorationAllowed())
	{
		FollowTrail.Reset();
		SeparatedSince = -1.;
		TrailPlayer.Reset();
		RestoreFollowMovement();
		return;
	}

	if (TryCatchUpTeleport(*Player)) return;
	YieldToPlayer(*Player);

	// Retain a short trail even during wait, so a subsequent follow can retrace the turn.
	const UCharacterMovementComponent* Leader = Player->GetCharacterMovement();
	const FVector Feet = Leader->GetActorFeetLocation();
	if (Player != TrailPlayer.Get() ||
		(!FollowTrail.IsEmpty() && FVector::DistSquared(Feet, FollowTrail.Last()) > FMath::Square(140.0)))
	{
		FollowTrail.Reset();
		TrailPlayer = Player;
		FollowProgressAt = -1.;
	}
	if (Leader->IsMovingOnGround() &&
		(FollowTrail.IsEmpty() || FVector::DistSquared(Feet, FollowTrail.Last()) >= FMath::Square(22.0)))
	{
		constexpr int32 MaxSamples = 128;
		if (FollowTrail.Num() == MaxSamples) FollowTrail.RemoveAt(0, 1, EAllowShrinking::No);
		FollowTrail.Add(Feet);
	}
	RecoverFollow(*Player);

	const UPathFollowingComponent* Path = GetPathFollowingComponent();
	if (bWaitingForPlayerCommand || !IsPlayerMove(Path, Player) ||
		Path->GetStatus() != EPathFollowingStatus::Moving)
	{
		RestoreFollowMovement();
		return;
	}

	UCharacterMovementComponent* Movement = GetCharacter()->GetCharacterMovement();
	// Respect disabled movement and authored speeds above the catch-up cap.
	constexpr float CatchUpSpeed = 550.0f;
	if (Movement->MaxWalkSpeed <= 0.0f)
	{
		NormalWalkSpeed.Reset();
		RestoreFollowMovement();
		return;
	}

	// Broken paving can trap the smaller capsule against a steep lip. Only hop
	// onto ground the player crossed, directly ahead on an active follow path.
	const FVector Here = Movement->GetActorFeetLocation();
	const double Distance = FVector::Dist(Feet, Here);
	const double Now = GetWorld()->GetTimeSeconds();
	if (Distance < 400.0 || Movement->Velocity.SizeSquared2D() > 400.0 ||
		!Movement->IsMovingOnGround() || Now < NextStepAttempt || Movement->GetGravityZ() >= 0.0f)
		BlockedSince = -1.0;
	else if (BlockedSince < 0.0)
		BlockedSince = Now;
	else if (Now - BlockedSince > 0.3)
	{
		const FVector Ahead = (Path->GetCurrentTargetLocation() - Here).GetSafeNormal2D();
		for (const FVector& Point : FollowTrail)
		{
			const FVector Step = Point - Here;
			if (Step.Z < 18.0 || Step.Z > 60.0 || Step.Size2D() < 90.0 || Step.Size2D() > 165.0 ||
				FVector::DotProduct(Step.GetSafeNormal2D(), Ahead) < 0.9) continue;
			const double Gravity = -Movement->GetGravityZ();
			const double Up = FMath::Sqrt(2.0 * Gravity * (Step.Z + 30.0));
			const double Flight = (Up + FMath::Sqrt(60.0 * Gravity)) / Gravity;
			GetCharacter()->LaunchCharacter(FVector(Step.X / Flight, Step.Y / Flight, Up), true, true);
			NextStepAttempt = Now + 3.0;
			UE_LOG(LogAesirWarden, Verbose, TEXT("ALICE_FOLLOW_STEP: rise=%.1f distance=%.1f"), Step.Z, Step.Size2D());
			break;
		}
		BlockedSince = -1.0;
	}
	if (!NormalWalkSpeed.IsSet()) NormalWalkSpeed = Movement->MaxWalkSpeed;
	const float CatchUp = FMath::GetMappedRangeValueClamped(FVector2D(250.0, 650.0), FVector2D(0.0, 1.0), Distance);
	Movement->MaxWalkSpeed = FMath::Lerp(NormalWalkSpeed.GetValue(), FMath::Max(NormalWalkSpeed.GetValue(), CatchUpSpeed), CatchUp);
}

void AAesirCompanionAIController::SteerAlongTrail(UPathFollowingComponent* Path, FVector& Move)
{
	// Both BT MoveTo and the explicit follow command still own their path, arrival and
	// abort handling. Only adjust local steering near a path actually walked by the player.
	if (bWaitingForPlayerCommand || !IsPlayerMove(Path, TrailPlayer.Get()) ||
		FollowTrail.Num() < 2 || !GetCharacter()) return;
	const UCharacterMovementComponent* Movement = GetCharacter()->GetCharacterMovement();
	if (!Movement->IsMovingOnGround()) return;

	const FVector Feet = Movement->GetActorFeetLocation();
	// Search in 3D to distinguish stacked flights. Prefer recent samples on ties.
	int32 Nearest = INDEX_NONE;
	double Best = FMath::Square(135.0);
	for (int32 Index = FollowTrail.Num() - 1; Index >= 0; --Index)
	{
		const double Distance = FVector::DistSquared(Feet, FollowTrail[Index]);
		if (Distance < Best)
		{
			Best = Distance;
			Nearest = Index;
		}
	}
	if (Nearest == INDEX_NONE) return;
	int32 Ahead = Nearest;
	while (Ahead + 1 < FollowTrail.Num() &&
		FVector::DistSquared2D(FollowTrail[Ahead], FollowTrail[Nearest]) < FMath::Square(45.0))
		++Ahead;

	const FVector Direction = (FollowTrail[Ahead] - Feet).GetSafeNormal2D();
	if (Ahead > Nearest && !Direction.IsNearlyZero()) Move = Direction * Move.Size();
}

void AAesirCompanionAIController::PauseDefaultBehavior()
{
	UBrainComponent* Brain = GetBrainComponent();
	if (Brain && Brain->IsRunning() && !Brain->IsPaused())
	{
		Brain->PauseLogic(TEXT("Player exploration command"));
		bOwnsExplorationBrainPause = true;
	}
}

void AAesirCompanionAIController::HandleAgentDirective(const FCompanionAgentDirective& Directive)
{
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetPawn());
	UGameInstance* Instance = GetGameInstance();
	const UCompanionChatSubsystem* Chat = Instance ? Instance->GetSubsystem<UCompanionChatSubsystem>() : nullptr;
	if (!Companion || !Chat || !IsExplorationAllowed() ||
		Directive.DirectiveId.IsEmpty() || Directive.AgentId != Companion->GetCompanionId().ToString() ||
		Directive.AgentId != Chat->GetSelectedCompanionId() ||
		Directive.Source != TEXT("player_command") || Directive.Domain != TEXT("exploration") ||
		(Directive.ActionType != TEXT("follow") && Directive.ActionType != TEXT("wait")) ||
		!Chat->IsDirectiveCurrent(Directive, Companion))
	{
		return;
	}
	if (AppliedDirectiveIds.Contains(Directive.DirectiveId))
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Companion directive duplicate ignored: request=%s directive=%s agent=%s"),
			*Directive.RequestId, *Directive.DirectiveId, *Directive.AgentId);
		return;
	}
	const UTacticalOrderComponent* Orders = Companion->FindComponentByClass<UTacticalOrderComponent>();
	APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
	const UAesirHealthComponent* PlayerHealth = Player ? Player->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	if ((Orders && Orders->IsEncounterActive()) || !IsValid(Player) || (PlayerHealth && PlayerHealth->IsDead()))
	{
		return;
	}
	if (Directive.ActionType == TEXT("follow") && Directive.TargetId != TEXT("party.player"))
	{
		return;
	}

	ResetAttention();
	const bool bAlreadyCommanded = bWaitingForPlayerCommand || bFollowingPlayerCommand;
	PauseDefaultBehavior();
	if (Directive.ActionType == TEXT("follow"))
	{
		const EPathFollowingRequestResult::Type Result = MoveToActor(Player, FollowAcceptanceRadius);
		if (Result == EPathFollowingRequestResult::Failed)
		{
			if (!bAlreadyCommanded)
				ResetExplorationCommand(true);
			UE_LOG(LogAesirWarden, Warning, TEXT("Companion follow failed: request=%s directive=%s agent=%s reason=no_navigation_path"),
				*Directive.RequestId, *Directive.DirectiveId, *Directive.AgentId);
			return;
		}
		bFollowingPlayerCommand = true;
		bWaitingForPlayerCommand = false;
	}
	else
	{
		StopMovement();
		RestoreFollowMovement();
		Companion->GetCharacterMovement()->StopMovementImmediately();
		bWaitingForPlayerCommand = true;
		bFollowingPlayerCommand = false;
		NextGestureTime = GetWorld()->GetTimeSeconds() + 2.0;
	}
	CommandPlayer = Player;
	ActiveExplorationDirectiveId = Directive.DirectiveId;
	AppliedDirectiveIds.Add(Directive.DirectiveId);
	if (AppliedDirectiveIds.Num() > MaxRememberedDirectiveIds)
		AppliedDirectiveIds.RemoveAt(0, AppliedDirectiveIds.Num() - MaxRememberedDirectiveIds);
	// valid_for_ms governs accepting the response, not the duration of the resulting follow/wait state.
	GetWorldTimerManager().SetTimer(ExplorationCommandTimer, this,
		&AAesirCompanionAIController::UpdateExplorationCommand, 0.35f, true);
	UE_LOG(LogAesirWarden, Display, TEXT("Companion directive applied: request=%s directive=%s agent=%s action=%s waiting=%d following=%d"),
		*Directive.RequestId, *Directive.DirectiveId, *Directive.AgentId, *Directive.ActionType,
		bWaitingForPlayerCommand ? 1 : 0, bFollowingPlayerCommand ? 1 : 0);
}

void AAesirCompanionAIController::UpdateExplorationCommand()
{
	APawn* Player = CommandPlayer.Get();
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetPawn());
	UGameInstance* Instance = GetGameInstance();
	const UCompanionChatSubsystem* Chat = Instance ? Instance->GetSubsystem<UCompanionChatSubsystem>() : nullptr;
	const UAesirHealthComponent* PlayerHealth = Player ? Player->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	const UTacticalOrderComponent* Orders = Companion ? Companion->FindComponentByClass<UTacticalOrderComponent>() : nullptr;
	if (!IsExplorationAllowed() || !Companion || !Chat || !Player ||
		Player != UGameplayStatics::GetPlayerPawn(this, 0) || (PlayerHealth && PlayerHealth->IsDead()) ||
		Chat->GetSelectedCompanionId() != Companion->GetCompanionId().ToString() ||
		(Orders && Orders->IsEncounterActive()))
	{
		ResetExplorationCommand(false);
		return;
	}
	const FVector Separation = Player->GetActorLocation() - Companion->GetActorLocation();
	if (bFollowingPlayerCommand && GetMoveStatus() == EPathFollowingStatus::Idle &&
		(Separation.SizeSquared2D() > FMath::Square(FollowAcceptanceRadius + 60.0f) ||
		 FMath::Abs(Separation.Z) > 120.0))
	{
		if (MoveToActor(Player, FollowAcceptanceRadius) == EPathFollowingRequestResult::Failed)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Companion follow stopped: directive=%s reason=no_navigation_path"),
				*ActiveExplorationDirectiveId);
			ResetExplorationCommand(true);
		}
	}
}

void AAesirCompanionAIController::ResetExplorationCommand(bool bResumeDefaultBehavior)
{
	RestoreFollowMovement();
	GetWorldTimerManager().ClearTimer(ExplorationCommandTimer);
	if (bWaitingForPlayerCommand || bFollowingPlayerCommand)
		StopMovement();
	bWaitingForPlayerCommand = false;
	bFollowingPlayerCommand = false;
	CommandPlayer.Reset();
	ActiveExplorationDirectiveId.Reset();
	if (bOwnsExplorationBrainPause)
	{
		if (UBrainComponent* Brain = GetBrainComponent())
		{
			if (bResumeDefaultBehavior)
				Brain->ResumeLogic(TEXT("Player exploration command cleared"));
			else
			{
				Brain->StopLogic(TEXT("Exploration command context ended"));
				if (Brain->IsPaused())
				{
					Brain->ResumeLogic(TEXT("Exploration command pause cleared"));
				}
			}
		}
		bOwnsExplorationBrainPause = false;
	}
	if (bResumeDefaultBehavior)
		StartDefaultBehavior();
}

void AAesirCompanionAIController::CancelApproach()
{
	UPathFollowingComponent* Path = GetPathFollowingComponent();
	if (ApproachId.IsValid() && Path && Path->GetCurrentRequestId() == ApproachId)
		Path->AbortMove(*this, FPathFollowingResultFlags::ForcedScript, ApproachId);
	ApproachId = FAIRequestID::InvalidRequest;
}

void AAesirCompanionAIController::ResetAttention()
{
	EndDiscovery();
	CancelApproach();
	StationarySince = -1.0;
	AttendUntil = 0.0;
	bApproachTried = false;
	PendingGesture.Reset();
}

void AAesirCompanionAIController::TryApproach(AAesirCompanionCharacter& Alice, ACharacter& Player, double Now)
{
	// Keep the normal trail follower in charge outside this short, unobstructed step.
	UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	if (!Nav || GetMoveStatus() != EPathFollowingStatus::Idle) return;
	const FVector Start = Alice.GetCharacterMovement()->GetActorFeetLocation();
	const FVector Feet = Player.GetCharacterMovement()->GetActorFeetLocation();
	const FVector Side = Player.GetActorRightVector().GetSafeNormal2D();
	const FVector Ahead = Player.GetActorForwardVector().GetSafeNormal2D();
	const double NearSide = FVector::DotProduct(Start - Feet, Side) < 0.0 ? -1.0 : 1.0;
	const FNavAgentProperties& Agent = Alice.GetNavAgentPropertiesRef();
	for (const double ForwardOffset : { 54.0, -44.0 })
	{
		// Prefer a place by the shoulder. Never take a detour around the player.
		const FVector Spot = Feet + Side * (NearSide * 132.0) + Ahead * ForwardOffset;
		FNavLocation Goal;
		if (!Nav->ProjectPointToNavigation(Spot, Goal, FVector(36, 36, 55), &Agent) ||
			FMath::Abs(Goal.Location.Z - Feet.Z) > 36.0 ||
			FVector::DistSquared2D(Goal.Location, Start) > FMath::Square(330.0) ||
			FMath::PointDistToSegment(Feet, Start, Goal.Location) < 106.0) continue;
		FVector Hit;
		if (UNavigationSystemV1::NavigationRaycast(this, Start, Goal.Location, Hit, nullptr, this)) continue;
		FAIMoveRequest Request(Goal.Location);
		Request.SetAllowPartialPath(false);
		Request.SetAcceptanceRadius(12.f);
		Request.SetReachTestIncludesAgentRadius(false);
		Request.SetProjectGoalLocation(false);
		const auto Result = Super::MoveTo(Request);
		if (Result.Code != EPathFollowingRequestResult::RequestSuccessful) continue;
		ApproachId = Result.MoveId;
		ApproachDeadline = Now + 2.5;
		UE_LOG(LogAesirWarden, Verbose, TEXT("ALICE_APPROACH: distance=%.0f"), FVector::Dist2D(Start, Feet));
		return;
	}
}

bool AAesirCompanionAIController::CanGreetAlice() const
{
	if (!LevelFlowDirector.IsValid() || StationarySince < 0.0 || !IsExplorationAllowed() ||
		GetWorld()->GetTimeSeconds() < FMath::Max(StationarySince + 0.4, AttendUntil) ||
		(CombatLesson.IsValid() && CombatLesson->IsActive()) || Discovery != EDiscovery::None ||
		bFollowingPlayerCommand || ApproachId.IsValid() || GetMoveStatus() != EPathFollowingStatus::Idle)
		return false;

	const auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0));
	const ACharacter* Player = PC ? PC->GetCharacter() : nullptr;
	if (!Player || PC->IsCompanionChatOpen() || PC->IsMoveInputIgnored() || PC->GetCompanionPoiseBurstKey() == EKeys::H ||
		!Alice || Alice->GetCompanionId() != TEXT("companion.alice") || Alice->IsPlayingExplorationGesture(false) ||
		Alice->GetVelocity().SizeSquared2D() >= 100.0 || Player->GetVelocity().SizeSquared2D() >= 100.0 ||
		!Player->GetCharacterMovement()->IsMovingOnGround() || !Alice->GetCharacterMovement()->IsMovingOnGround())
		return false;
	const auto* Orders = Alice->FindComponentByClass<UTacticalOrderComponent>();
	const auto* Combat = Alice->GetCompanionCombatComponent();
	if ((Orders && Orders->IsEncounterActive()) || Combat->IsExecutingCombatAbility() || Combat->HasPendingCombatDirective())
		return false;
	const FVector Offset = Player->GetActorLocation() - Alice->GetActorLocation();
	return Offset.SizeSquared2D() <= FMath::Square(360.0) && FMath::Abs(Offset.Z) < 85.0 &&
		FVector::DotProduct(PC->GetControlRotation().Vector().GetSafeNormal2D(), -Offset.GetSafeNormal2D()) > 0.45 &&
		LineOfSightTo(Player);
}

bool AAesirCompanionAIController::GreetAlice()
{
	if (!CanGreetAlice()) return false;
	auto* Alice = CastChecked<AAesirCompanionCharacter>(GetPawn());
	const TCHAR* Replies[] = { TEXT("gesture.bow"), TEXT("gesture.balance"), TEXT("gesture.kick") };
	if (!Alice->PlayExplorationGesture(Replies[GreetingIndex], true) &&
		!Alice->PlayExplorationGesture(TEXT("gesture.enthusiastic_nod"), true)) return false;
	if (auto* Player = Cast<AAesirPlayerCharacter>(UGameplayStatics::GetPlayerPawn(this, 0)))
		Player->FrameGreeting(Alice);
	GreetingIndex = (GreetingIndex + 1) % UE_ARRAY_COUNT(Replies);
	const FVector Offset = UGameplayStatics::GetPlayerPawn(this, 0)->GetActorLocation() - Alice->GetActorLocation();
	Alice->SetActorRotation(FRotator(0.0, Offset.Rotation().Yaw, 0.0));
	const double Now = GetWorld()->GetTimeSeconds();
	NextCheckIn = Now + 35.0;
	LastCheckIn = Alice->GetActorLocation();
	bCheckedIn = true;
	NextGestureTime = Now + 12.0;
	NextDiscoveryAt = FMath::Max(NextDiscoveryAt, NextGestureTime);
	bApproachTried = true;
	return true;
}

void AAesirCompanionAIController::UpdateAttention(AAesirCompanionCharacter& Alice, double Now)
{
	auto* Controller = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0));
	ACharacter* Player = Controller ? Controller->GetCharacter() : nullptr;
	if (!Player)
	{
		ResetAttention();
		return;
	}

	const FVector Offset = Player->GetActorLocation() - Alice.GetActorLocation();
	const double Distance = Offset.Size2D();
	const bool bClose = Distance < 520.0 && FMath::Abs(Offset.Z) < 115.0;
	const bool bStill = Player->GetVelocity().SizeSquared2D() < 100.0 &&
		Player->GetCharacterMovement()->IsMovingOnGround();
	if (!PendingGesture.IsEmpty() && Now > AttendUntil) PendingGesture.Reset();
	const auto* Chat = UGameInstance::GetSubsystem<UCompanionChatSubsystem>(GetGameInstance());
	const bool bListening = Controller->IsCompanionChatOpen() && Chat &&
		Chat->GetSelectedCompanionId() == Alice.GetCompanionId().ToString();
	const bool bFree = !bWaitingForPlayerCommand && !bFollowingPlayerCommand;
	if (ApproachId.IsValid())
	{
		if (!bStill || !bFree || !bClose || Now >= ApproachDeadline)
			CancelApproach();
		else if (!GetPathFollowingComponent() || GetPathFollowingComponent()->GetCurrentRequestId() != ApproachId)
			ApproachId = FAIRequestID::InvalidRequest;
	}
	if (!bFree || Controller->IsCompanionChatOpen() || Now < AttendUntil || ApproachId.IsValid())
		EndDiscovery();
	else if (UpdateDiscovery(Alice, *Player, Now, bStill))
	{
		StationarySince = -1.0;
		NextGestureTime = Now + 2.5;
		return;
	}
	if (!bStill || !bClose)
	{
		StationarySince = -1.0;
		bApproachTried = false;
		if (!bClose) PendingGesture.Reset();
		return;
	}
	if (GetMoveStatus() != EPathFollowingStatus::Idle || Alice.GetVelocity().SizeSquared2D() >= 100.0)
	{
		StationarySince = -1.0;
		return;
	}
	if (StationarySince < 0.0) StationarySince = Now;
	const double Stopped = Now - StationarySince;
	if (Stopped < 0.15) return;
	const bool bTalking = bListening || Now < AttendUntil;
	if (Stopped > 2.2 && !bTalking) return;
	if (!LineOfSightTo(Player)) return;
	if (bFree && !bApproachTried && Stopped > (bListening ? 0.3 : 1.15) && Distance > (bListening ? 162.0 : 185.0) &&
		Distance < 380.0 && FMath::Abs(Offset.Z) < 50.0 && !Alice.IsPlayingExplorationGesture(false))
	{
		bApproachTried = true;
		TryApproach(Alice, *Player, Now);
		if (ApproachId.IsValid()) return;
	}

	// One unsolicited check-in per stop. Discoveries, orders and conversation
	// take precedence. Do not move the player's camera without an H press.
	if (bFree && !bTalking && !Controller->IsCompanionChatOpen() && !Controller->IsMoveInputIgnored() &&
		Stopped > 1.5 && Distance < 340. && Now >= NextCheckIn && LessonEndedAt < 0.0 &&
		(!bCheckedIn || FVector::DistSquared2D(LastCheckIn, Player->GetActorLocation()) > FMath::Square(950.0)) &&
		FMath::Abs(RelativeBearing(Alice, Player)) < 35.0 && !Alice.IsPlayingExplorationGesture(false))
	{
		const auto* Hero = Cast<AAesirPlayerCharacter>(Player);
		const bool bWounded = Hero && Hero->GetGASMaxHealth() > 0.f && Hero->GetGASHealth() < 0.45f * Hero->GetGASMaxHealth();
		const TCHAR* Gesture = bWounded ? TEXT("gesture.think") :
			bCheckedIn ? TEXT("gesture.nod") : TEXT("gesture.enthusiastic_nod");
		if (Alice.PlayExplorationGesture(Gesture))
		{
			const FText Line = bWounded ? NSLOCTEXT("AliceTravel", "Wounds", "你伤得不轻。先歇一会儿吧。") :
				bCheckedIn ? NSLOCTEXT("AliceTravel", "Watch", "你看前面，我盯着身后。") :
				NSLOCTEXT("AliceTravel", "Bow", "想看看我拿这把弓还能做什么吗？");
			if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
				Feedback->OnAliceSpeech.Broadcast(Line, 2.6f);
			LastCheckIn = Player->GetActorLocation();
			bCheckedIn = true;
			NextCheckIn = Now + 45.0;
			NextDiscoveryAt = FMath::Max(NextDiscoveryAt, Now + 3.0);
			NextGestureTime = Now + 9.0;
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CHECK_IN: gesture=%s wounded=%d"), Gesture, bWounded);
			return;
		}
	}

	// Watch the player on arrival and throughout a conversation. Do not compete
	// with navigation or a protected reply for facing.
	if (!bTalking && Stopped < 0.4) return;
	if (!Alice.IsPlayingExplorationGesture(false) && Distance > 1.0)
	{
		const double Yaw = Alice.GetActorRotation().Yaw;
		const double Delta = FMath::FindDeltaAngleDegrees(Yaw, Offset.Rotation().Yaw);
		if (FMath::Abs(Delta) > 6.0)
			Alice.SetActorRotation(FRotator(0.0, Yaw + FMath::Clamp(Delta, -6.0, 6.0), 0.0));
	}
	if (bTalking) NextGestureTime = FMath::Max(NextGestureTime, Now + 2.5);
	if (!PendingGesture.IsEmpty() && Alice.PlayExplorationGesture(PendingGesture, true, bPendingInterruptible))
	{
		PendingGesture.Reset();
		NextGestureTime = Now + 9.0;
	}
}

void AAesirCompanionAIController::ClearGestures()
{
	ResetAttention();
	GetWorldTimerManager().ClearTimer(GestureTimer);
	if (CalloutHandle.IsValid())
	{
		if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
			Feedback->OnCombatReaction.Remove(CalloutHandle);
		CalloutHandle.Reset();
	}
	if (CombatLesson.IsValid())
		CombatLesson->OnTutorialCompleted.RemoveDynamic(this, &ThisClass::HandleLessonCompleted);
	LessonEndedAt = -1.0;
	if (auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn()))
		Alice->StopExplorationGesture();
	CombatLesson.Reset();
	RouteMarkers.Reset();
	LastGlanceTarget.Reset();
	GreetingIndex = 0;
	AmbientIndex = 0;
}

void AAesirCompanionAIController::RefreshGestureTimer()
{
	ClearGestures();
	const auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	if (!LevelFlowDirector.IsValid() || !Alice || Alice->GetCompanionId() != TEXT("companion.alice") ||
		GetNetMode() == NM_DedicatedServer) return;
	const auto Phase = LevelFlowDirector->GetFlowState();
	if (Phase == EAesirLevelFlowState::BossCombat)
	{
		bWarningArmed = true;
		bWarnedThisEncounter = false;
		NextWarningAt = CalloutUntil = 0.0;
		if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			CalloutHandle = Feedback->OnCombatReaction.AddUObject(this, &ThisClass::ObserveCombatReaction);
			GetWorldTimerManager().SetTimer(GestureTimer, this, &ThisClass::UpdateCombatSupport, 0.15f, true);
		}
		return;
	}
	if (Phase == EAesirLevelFlowState::OpeningCinematic)
	{
		GetWorldTimerManager().SetTimer(GestureTimer, this, &ThisClass::UpdateGestures, 0.05f, true);
		return;
	}
	if (Phase != EAesirLevelFlowState::MainMenu && Phase != EAesirLevelFlowState::Exploration) return;
	CombatLesson = Cast<AAesirCombatTutorial>(UGameplayStatics::GetActorOfClass(this, AAesirCombatTutorial::StaticClass()));
	if (Phase == EAesirLevelFlowState::Exploration && CombatLesson.IsValid())
		CombatLesson->OnTutorialCompleted.AddUniqueDynamic(this, &ThisClass::HandleLessonCompleted);
	for (TActorIterator<AAesirBossEntrance> It(GetWorld()); It; ++It)
		RouteMarkers.Add(*It);
	RelaxAt = GetWorld()->GetTimeSeconds() + 0.2;
	NextGestureTime = RelaxAt + 3.0;
	GetWorldTimerManager().SetTimer(GestureTimer, this, &ThisClass::UpdateGestures, 0.05f, true);
}

void AAesirCompanionAIController::ObserveCombatReaction(float Duration)
{
	CalloutUntil = FMath::Max(CalloutUntil, double(GetWorld()->GetTimeSeconds()) + Duration);
}

bool AAesirCompanionAIController::TryWarnPlayer(float Health, float Maximum, double Now, bool bListening)
{
	if (!FMath::IsFinite(Health) || !FMath::IsFinite(Maximum) || Health <= 0.f || Maximum <= 0.f) return false;
	// A small heal at the threshold must not retrigger the line.
	const float Ratio = Health / Maximum;
	if (Ratio >= 0.50f) bWarningArmed = true;
	if (!bWarningArmed || Ratio > 0.30f || bListening || Now < CalloutUntil || Now < NextWarningAt) return false;
	bWarningArmed = false;
	bWarnedThisEncounter = true;
	NextWarningAt = Now + 18.0;
	return true;
}

void AAesirCompanionAIController::UpdateCombatSupport()
{
	if (!LevelFlowDirector.IsValid() || LevelFlowDirector->GetFlowState() != EAesirLevelFlowState::BossCombat ||
		!CompanionHealth.IsValid() || CompanionHealth->IsDead()) return;
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0));
	const auto* Player = PC ? Cast<AAesirPlayerCharacter>(PC->GetPawn()) : nullptr;
	auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>();
	if (!Player || !Feedback) return;
	const float Health = Player->GetGASHealth();
	const float Maximum = Player->GetGASMaxHealth();
	if (!TryWarnPlayer(Health, Maximum, GetWorld()->GetTimeSeconds(), PC->IsCompanionChatOpen())) return;
	// No montage, directive, facing or ability change. Combat feedback can immediately supersede this line.
	Feedback->OnAliceSpeech.Broadcast(NSLOCTEXT("AliceSupport", "Wounded", "你受伤了，先拉开距离！"), 2.2f);
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_LOW_HEALTH: health=%.1f max=%.1f"), Health, Maximum);
}

FAesirVictoryExchange AAesirCompanionAIController::GetVictoryExchange() const
{
	const auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	if (!Alice || Alice->GetCompanionId() != TEXT("companion.alice") ||
		!CompanionHealth.IsValid() || CompanionHealth->IsDead()) return {};
	if (bWarnedThisEncounter)
		return { NSLOCTEXT("AliceSupport", "Relief", "赢了。让我看看你的伤。"),
			NSLOCTEXT("AliceSupport", "ReliefReply", "我还能走。你呢？"),
			NSLOCTEXT("AliceSupport", "ReliefAnswer", "我没事。来，扶着我。") };
	if (bHeardCampStory && Discovered.Num() == 2)
		return { NSLOCTEXT("AliceSupport", "RavenFare", "走吧，过桥的钱我带着呢。"),
			NSLOCTEXT("AliceSupport", "RavenFareReply", "渡鸦给你的那两枚？"),
			NSLOCTEXT("AliceSupport", "RavenFareAnswer", "嗯。留了这么多年，正好一人一枚。") };
	if (Discovered.Num() == 2)
		return { NSLOCTEXT("AliceSupport", "Coins", "过桥的钱，这次我替你付。"),
			NSLOCTEXT("AliceSupport", "CoinsReply", "那晚饭我请。"),
			NSLOCTEXT("AliceSupport", "CoinsAnswer", "说好了。我要两份。") };
	return { NSLOCTEXT("AliceSupport", "Together", "我们做到了。一起回去吧。"),
		NSLOCTEXT("AliceSupport", "TogetherReply", "谢谢你一直守着我的背后。"),
		NSLOCTEXT("AliceSupport", "TogetherAnswer", "下次也一样。你只管往前。") };
}

void AAesirCompanionAIController::HandleLessonCompleted()
{
	LessonEndedAt = GetWorld()->GetTimeSeconds();
}

void AAesirCompanionAIController::UpdateLessonReaction(AAesirCompanionCharacter& Alice, double Now)
{
	if (LessonEndedAt < 0.0) return;
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0));
	const APawn* Player = PC ? PC->GetPawn() : nullptr;
	if (!Player || PC->IsCompanionChatOpen() || Now < AttendUntil || bWaitingForPlayerCommand ||
		bFollowingPlayerCommand || Discovery != EDiscovery::None || Now - LessonEndedAt > 6.0)
	{
		LessonEndedAt = -1.0;
		return;
	}
	if (Now - LessonEndedAt < 0.5 || StationarySince < 0.0 || Now - StationarySince < 0.5 ||
		ApproachId.IsValid() || !LineOfSightTo(Player)) return;
	const double Bearing = RelativeBearing(Alice, Player);
	const TCHAR* Gesture = FMath::Abs(Bearing) <= 22.0 ? TEXT("gesture.enthusiastic_nod") :
		(Bearing < 0.0 ? TEXT("gesture.nod_left") : TEXT("gesture.nod_right"));
	if (!Alice.PlayExplorationGesture(Gesture)) return;
	LessonEndedAt = -1.0;
	NextGestureTime = Now + 6.0;
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_LESSON_REACTION: gesture=%s played=1"), Gesture);
}

void AAesirCompanionAIController::UpdateGestures()
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	if (!Alice || !LevelFlowDirector.IsValid()) { ClearGestures(); return; }
	const double Now = GetWorld()->GetTimeSeconds();
	const auto Phase = LevelFlowDirector->GetFlowState();
	if (Phase == EAesirLevelFlowState::OpeningCinematic)
	{
		// Remain relaxed if the camera continues past the stand-up montage.
		Alice->PlayExplorationGesture(TEXT("idle"));
		return;
	}
	const bool bCamp = Phase == EAesirLevelFlowState::MainMenu;
	const bool bLesson = CombatLesson.IsValid() && CombatLesson->IsActive();
	// A combat handoff must also suppress the ambient gesture pass after UpdateAttention.
	const auto* Orders = Alice->FindComponentByClass<UTacticalOrderComponent>();
	const bool bCombat = (Orders && Orders->IsEncounterActive()) ||
		(ScopedCombatComponent.IsValid() && (ScopedCombatComponent->IsExecutingCombatAbility() ||
			ScopedCombatComponent->HasPendingCombatDirective()));
	if ((!bCamp && (!IsExplorationAllowed() || bCombat)) || bLesson ||
		!Alice->GetCharacterMovement()->IsMovingOnGround())
	{
		ResetAttention();
		Alice->StopExplorationGesture();
		RelaxAt = Now + 0.5;
		NextGestureTime = Now + (bWaitingForPlayerCommand ? 2.0 : 4.0);
		return;
	}
	if (bCamp && LevelFlowDirector->IsA<AAesirCampfireStart>())
	{
		if (!Alice->IsPlayingExplorationGesture())
		{
			const FVector ToFire = LevelFlowDirector->GetActorLocation() - Alice->GetActorLocation();
			if (!ToFire.IsNearlyZero())
				Alice->SetActorRotation(FRotator(0.0, ToFire.Rotation().Yaw, 0.0));
		}
		if (Alice->UpdateCampPose()) return;
	}
	if (!bCamp)
	{
		UpdateAttention(*Alice, Now);
		UpdateLessonReaction(*Alice, Now);
	}
	if (!bCamp && Alice->UpdateExplorationGait())
	{
		RelaxAt = Now;
		NextGestureTime = Now + (bWaitingForPlayerCommand ? 2.0 : 4.0);
		return;
	}
	if (Now < NextGestureTime)
	{
		if (Now >= RelaxAt)
			Alice->PlayExplorationGesture(TEXT("idle"));
		return;
	}
	const TCHAR* Idle[] = { TEXT("gesture.look_around"), TEXT("gesture.think"), TEXT("gesture.look_away") };
	const int32 First = bCamp ? 1 : 0;
	FString Gesture = Idle[(First + AmbientIndex) % UE_ARRAY_COUNT(Idle)];
	const APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
	const AActor* Target = nullptr;
	if (!bCamp && Player)
	{
		if (bWaitingForPlayerCommand)
			Target = Player;
		else
		{
			for (const auto& Marker : RouteMarkers)
				if (Marker.IsValid() && Marker->IsOnApproach(Player->GetActorLocation()))
				{
					Target = Marker.Get();
					break;
				}
			auto* Camp = Cast<AAesirCampfireStart>(LevelFlowDirector.Get());
			if (!Target && Camp && FVector::DistSquared(Player->GetActorLocation(), Camp->GetActorLocation()) < FMath::Square(750.0))
				Target = Camp->GetExitLandmark();
		}
	}
	const double Bearing = RelativeBearing(*Alice, Target);
	if (Target != LastGlanceTarget.Get() && FMath::Abs(Bearing) > 22.0)
		Gesture = Bearing < 0 ? TEXT("gesture.glance_left") : TEXT("gesture.glance_right");
	if (Alice->PlayExplorationGesture(Gesture))
	{
		LastGlanceTarget = Target;
		AmbientIndex = (AmbientIndex + 1) % UE_ARRAY_COUNT(Idle);
		NextGestureTime = Now + (bWaitingForPlayerCommand ? 9.0 : 13.0) + AmbientIndex * 1.4;
	}
	else NextGestureTime = Now + 1.0;
}

void AAesirCompanionAIController::HandleExplorationReply(const FCompanionChatReply& Reply)
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	if (!Alice || Reply.GestureId == TEXT("idle") ||
		Reply.CompanionId != Alice->GetCompanionId().ToString() || !IsExplorationAllowed() ||
		(CombatLesson.IsValid() && CombatLesson->IsActive())) return;
	if (Reply.ReplyText.IsEmpty() && Reply.GestureId.IsEmpty()) return;
	FString Gesture = Reply.CompanionId == TEXT("companion.alice")
		? AliceDialogue::Resolve(Reply.EmotionId, Reply.FacialExpressionId, Reply.GestureId)
		: (Reply.GestureId.IsEmpty() ? TEXT("gesture.nod") : Reply.GestureId);
	if (Gesture == TEXT("gesture.nod"))
	{
		const double Bearing = RelativeBearing(*Alice, UGameplayStatics::GetPlayerPawn(this, 0));
		if (FMath::Abs(Bearing) > 22.0)
			Gesture = Bearing < 0 ? TEXT("gesture.nod_left") : TEXT("gesture.nod_right");
	}
	const double Now = GetWorld()->GetTimeSeconds();
	EndDiscovery();
	AttendUntil = Now + 3.0;
	PendingGesture.Reset();
	if (Alice->PlayExplorationGesture(Gesture, true, Reply.bInterruptible))
		NextGestureTime = Now + 9.0;
	else if (Alice->GetVelocity().SizeSquared2D() >= 100.0 || ApproachId.IsValid())
	{
		PendingGesture = Gesture;
		bPendingInterruptible = Reply.bInterruptible;
	}
}

void AAesirCompanionAIController::HandleConversationReset()
{
	ResetAttention();
	if (auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn())) Alice->StopExplorationGesture();
	ResetExplorationCommand(IsExplorationAllowed());
	AppliedDirectiveIds.Reset();
}

void AAesirCompanionAIController::HandleFlowStateChanged(EAesirLevelFlowState, EAesirLevelFlowState NewState)
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	const auto* Camp = Cast<AAesirCampfireStart>(LevelFlowDirector.Get());
	const bool bRise = NewState == EAesirLevelFlowState::OpeningCinematic && Camp && Alice &&
		(Alice->IsPlayingExplorationClip(TEXT("rest")) || Alice->IsPlayingExplorationClip(TEXT("sit")));
	// When the player starts early, match the current height instead of snapping
	// down to the beginning of a fully seated rise.
	float RisePhase = 0.f;
	if (bRise && Alice->IsPlayingExplorationClip(TEXT("sit")))
	{
		const auto* Mesh = Alice->GetMesh();
		const double Height = Mesh->GetComponentTransform().InverseTransformPosition(
			Mesh->GetSocketLocation(TEXT("pelvis"))).Z;
		RisePhase = FMath::GetMappedRangeValueClamped(FVector2D(18, 105), FVector2D(0.30, 0.92), Height);
	}
	if (NewState == EAesirLevelFlowState::MainMenu)
	{
		Discovered.Reset();
		bRavenCoinSpent = false;
		LastNoticedClue = INDEX_NONE;
		NextDiscoveryAt = 0.0;
		bSuggestedMissingClue = false;
		bCampFarewell = bCampPromptExpired = bHeardCampStory = false;
	}
	RefreshGestureTimer();
	if (bRise) Alice->BeginCampRise(Camp->StandUpPlayRate, RisePhase);
	if (Alice && NewState == EAesirLevelFlowState::Exploration)
		Alice->PlayExplorationGesture(TEXT("idle"));
	if (NewState != EAesirLevelFlowState::BossCombat)
	{
		if (UAesirCompanionCombatComponent* Combat = ScopedCombatComponent.Get())
		{
			Combat->ResetCombatContext(TEXT("PHASE_ENDED"));
		}
	}
	StopFollowTrail();
	ResetExplorationCommand(false);
	AppliedDirectiveIds.Reset();
	bWaitingForLevelStart = NewState == EAesirLevelFlowState::Uninitialized ||
		NewState == EAesirLevelFlowState::MainMenu || NewState == EAesirLevelFlowState::OpeningCinematic;
	if (NewState == EAesirLevelFlowState::Exploration || NewState == EAesirLevelFlowState::BossCombat)
	{
		// StopLogic does not clear UBehaviorTreeComponent::bIsPaused or Blackboard observer pause state.
		if (UBrainComponent* Brain = GetBrainComponent())
		{
			Brain->StopLogic(TEXT("Level phase changed"));
			if (Brain->IsPaused())
			{
				Brain->ResumeLogic(TEXT("Level phase pause cleared"));
			}
		}
		StartDefaultBehavior();
		StartFollowTrail();
	}
	else
	{
		StopMovement();
		if (UBrainComponent* Brain = GetBrainComponent())
			Brain->StopLogic(TEXT("Waiting for gameplay phase"));
	}
}

void AAesirCompanionAIController::HandleCompanionDeath(AController*, AActor*)
{
	ClearGestures();
	if (UAesirCompanionCombatComponent* Combat = ScopedCombatComponent.Get())
	{
		Combat->ResetCombatContext(TEXT("COMPANION_DEAD"));
	}
	StopFollowTrail();
	ResetExplorationCommand(false);
	StopMovement();
	if (UBrainComponent* Brain = GetBrainComponent())
		Brain->StopLogic(TEXT("Companion died"));
}

void AAesirCompanionAIController::ReleaseBindings()
{
	ClearGestures();
	Discovered.Reset();
	bRavenCoinSpent = false;
	bSuggestedMissingClue = false;
	bCampFarewell = bCampPromptExpired = bHeardCampStory = false;
	StopFollowTrail();
	if (UAesirCompanionCombatComponent* Combat = ScopedCombatComponent.Get())
	{
		Combat->OnPendingDirectiveChanged.RemoveAll(this);
		Combat->SetBehaviorTreeRoutingEnabled(false);
		Combat->ResetCombatContext(TEXT("CONTROLLER_RELEASED"));
	}
	ScopedCombatComponent.Reset();
	UpdateCombatBlackboard();
	if (UGameInstance* Instance = GetGameInstance())
	{
		if (UCompanionChatSubsystem* Chat = Instance->GetSubsystem<UCompanionChatSubsystem>())
		{
			Chat->OnReplyReceived.RemoveDynamic(this, &AAesirCompanionAIController::HandleExplorationReply);
			Chat->OnDirectiveReceived.RemoveDynamic(this, &AAesirCompanionAIController::HandleAgentDirective);
			Chat->OnConversationReset.RemoveDynamic(this, &AAesirCompanionAIController::HandleConversationReset);
			Chat->OnCombatHandoffStarted.RemoveDynamic(this, &AAesirCompanionAIController::HandleConversationReset);
		}
	}
	if (AAesirLevelFlowDirector* Flow = LevelFlowDirector.Get())
		Flow->OnFlowStateChanged.RemoveDynamic(this, &AAesirCompanionAIController::HandleFlowStateChanged);
	if (UAesirHealthComponent* Health = CompanionHealth.Get())
		Health->OnDeath.RemoveDynamic(this, &AAesirCompanionAIController::HandleCompanionDeath);
	LevelFlowDirector.Reset();
	bWaitingForLevelStart = false;
	CompanionHealth.Reset();
	AppliedDirectiveIds.Reset();
}

void AAesirCompanionAIController::OnUnPossess()
{
	ResetExplorationCommand(false);
	ReleaseBindings();
	Super::OnUnPossess();
}

void AAesirCompanionAIController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ResetExplorationCommand(false);
	ReleaseBindings();
	Super::EndPlay(EndPlayReason);
}
