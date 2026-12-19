#include "Services/Companion/CompanionCombatSubsystem.h"

#include "AesirWarden.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Kismet/GameplayStatics.h"

#define LOCTEXT_NAMESPACE "AliceBattleSupport"

namespace
{
// A three-cut greatsword montage plus the player's return to melee
// took nearly six seconds in the balanced encounter.
constexpr float MarkSeconds = 6.25f;
constexpr float TeamPoiseDamage = 18.f;

void AliceBattleLine(UWorld* World, const FText& Line, float Duration)
{
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(World, 0));
	if (!PC || PC->IsCompanionChatOpen()) return;
	if (auto* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		Feedback->OnCombatCallout.Broadcast(Line, FLinearColor(0.44f, 0.94f, 1.f), Duration);
}
}

void UCompanionCombatSubsystem::BindBattleSupport(AActor* Boss)
{
	ArrowHitHandle = PoiseBurstExecutor->OnArrowLanded.AddUObject(this, &ThisClass::ObserveArrowHit);
	EncounterWeapon = Boss->FindComponentByClass<UAesirCombatComponent>();
	if (auto* Weapon = EncounterWeapon.Get())
	{
		TellStartedHandle = Weapon->OnAttackTelegraphStarted.AddUObject(this, &ThisClass::HandleBossTell);
		TellEndedHandle = Weapon->OnAttackTelegraphEnded.AddUObject(this, &ThisClass::EndBossTell);
	}
}

void UCompanionCombatSubsystem::UnbindBattleSupport()
{
	if (auto* Weapon = EncounterWeapon.Get())
	{
		Weapon->OnAttackTelegraphStarted.Remove(TellStartedHandle);
		Weapon->OnAttackTelegraphEnded.Remove(TellEndedHandle);
	}
	if (auto* Executor = PoiseBurstExecutor.Get()) Executor->OnArrowLanded.Remove(ArrowHitHandle);
	EndBossTell();
	ClearTeamMark();
	if (auto* World = PoiseBurstWorld.Get()) World->GetTimerManager().ClearTimer(TeamHitTimer);
	EncounterWeapon.Reset();
	TeamDirectiveId.Reset();
	PlayerPressureUntil = -1.;
	ExecutionHoldUntil = RecentArrowUntil = -1.;
	NextTacticalLineAt = 0.;
}

bool UCompanionCombatSubsystem::HasPlayerOrder() const
{
	return bPoiseBurstArmed || !PoiseBurstDirectiveId.IsEmpty() || (ActiveStep.IsValid() && ActiveStep->bPlayerCommand) ||
		PendingSteps.ContainsByPredicate([](const TSharedPtr<FStep>& Step) { return Step->bPlayerCommand; });
}

float UCompanionCombatSubsystem::AutonomousArrowScale(double Now) const
{
	// Keep cover fire useful without rewarding indefinite kiting.
	return Now < PlayerPressureUntil ? 2.f / 3.f : 1.f / 3.f;
}

bool UCompanionCombatSubsystem::YieldToPlayerExecution(AActor* Target)
{
	if (!CanShowPoiseBurst() || Target != PoiseBurstBossState->GetOwner() ||
		!UAesirCombatComponent::IsExecutionTarget(Target)) return false;
	const double Now = PoiseBurstWorld->GetTimeSeconds();
	if (ExecutionHoldUntil < 0.)
	{
		// One bounded opening. Do not make the boss immortal if the
		// player cannot reach it or chooses to stay on the defensive.
		ExecutionHoldUntil = Now + 5.;
		FollowShotUntil = 0.;
		TeamStrikeUntil = RecentArrowUntil = -1.;
		ClearTeamMark();
		AliceBattleLine(PoiseBurstWorld.Get(), LOCTEXT("Finish", "艾莉　交给你了，重击处决！"), 2.f);
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_EXECUTION_HOLD: seconds=5"));
	}
	return Now < ExecutionHoldUntil;
}

bool UCompanionCombatSubsystem::CanLinkRecentArrow(double Now) const
{
	return Now >= NextTeamStrikeAt && Now <= RecentArrowUntil;
}

void UCompanionCombatSubsystem::ObserveArrowHit(const FString& Id, AActor* Target)
{
	if (!CanShowPoiseBurst() || HasPlayerOrder() || !IsValid(Target) || PoiseBurstBossState->GetOwner() != Target) return;
	UWorld* World = PoiseBurstWorld.Get();
	const double Now = World->GetTimeSeconds();
	// A volley already in flight can answer a player hit. Only actual damage
	// starts the cooldown, never a blocked, cancelled or unreachable shot.
	if (YieldToPlayerExecution(Target) || Now < NextTeamStrikeAt) return;
	const auto* HP = Target->FindComponentByClass<UAesirHealthComponent>();
	const auto* Poise = Target->FindComponentByClass<UAesirPoiseComponent>();
	if (!HP || HP->IsDead() || !Poise || Poise->IsBroken() || UAesirCombatComponent::IsExecutionTarget(Target)) return;
	if (Id != TeamDirectiveId && !HasTeamStrikeWindow(Now))
	{
		// The archer may hit just before the sword. Only a confirmed
		// contact, never the start of a draw, can prime this short link.
		RecentArrowUntil = Now + 0.9;
		return;
	}
	TeamDirectiveId.Reset();
	TeamStrikeUntil = RecentArrowUntil = -1.;
	NextTeamStrikeAt = Now + 7.;
	MarkUntil = Now + MarkSeconds;
	if (auto* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>()) VFX->ShowTeamMark(Target, MarkSeconds);
	AliceBattleLine(World, LOCTEXT("Marked", "艾莉　瞄准蓝色印记！"), 1.5f);
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_TEAM_MARK: seconds=%.2f"), MarkSeconds);
}

void UCompanionCombatSubsystem::ClearTeamMark()
{
	if (MarkUntil < 0.) return;
	MarkUntil = -1.;
	if (PoiseBurstWorld.IsValid() && PoiseBurstBossState.IsValid())
		if (auto* VFX = PoiseBurstWorld->GetSubsystem<UAesirCombatVFXSubsystem>())
			VFX->HideTeamMark(PoiseBurstBossState->GetOwner());
}

void UCompanionCombatSubsystem::ResolveTeamHit()
{
	if (!CanShowPoiseBurst()) return;
	AActor* Boss = PoiseBurstBossState->GetOwner();
	if (!IsValid(Boss)) return;
	const auto* HP = Boss->FindComponentByClass<UAesirHealthComponent>();
	auto* Poise = Boss->FindComponentByClass<UAesirPoiseComponent>();
	// Never consume the player's perfect-counter multiplier.
	if (!HP || HP->IsDead() || !Poise || Poise->IsBroken() || Poise->IsCounterWindowOpen()) return;
	UWorld* World = PoiseBurstWorld.Get();
	const bool bBroken = Poise->ApplyPoiseDamage(TeamPoiseDamage);
	if (!bBroken && CanShowPoiseBurst())
	{
		if (auto* FX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
			FX->SpawnGuardImpact(Boss->GetActorLocation() + FVector(0,0,43), Boss->GetActorForwardVector(), true);
		AliceBattleLine(World, LOCTEXT("Linked", "合击命中 · 削韧"), 1.f);
	}
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_TEAM_HIT: poise=%.0f break=%d"), TeamPoiseDamage, bBroken);
}

bool UCompanionCombatSubsystem::IsThreatToPlayer(EAesirAttackType Type, const APawn& Player) const
{
	const auto* Weapon = EncounterWeapon.Get();
	const AActor* Boss = Weapon ? Weapon->GetOwner() : nullptr;
	if (!IsValid(Boss) || !Weapon->CanTraceDuelTarget(&Player) || Weapon->IsDamageWindowActive()) return false;
	const FVector ToPlayer = Player.GetActorLocation() - Boss->GetActorLocation();
	if (FMath::Abs(ToPlayer.Z) > 170.) return false;
	if (Type == EAesirAttackType::UnblockableArea) return ToPlayer.SizeSquared2D() <= FMath::Square(530.);
	const double Reach = Type == EAesirAttackType::GapCloser ? 900. : 390.;
	return ToPlayer.SizeSquared2D() <= FMath::Square(Reach) &&
		FVector::DotProduct(Boss->GetActorForwardVector(), ToPlayer.GetSafeNormal2D()) >= 0.3;
}

void UCompanionCombatSubsystem::HandleBossTell(EAesirAttackType, EAesirGuardInteraction)
{
	EndBossTell();
	if (!CanShowPoiseBurst()) return;
	// Attack startup is still broadcasting callbacks. Never interrupt it inline.
	TellTimer = PoiseBurstWorld->GetTimerManager().SetTimerForNextTick(this, &ThisClass::RespondToTell);
}

void UCompanionCombatSubsystem::EndBossTell()
{
	if (auto* World = PoiseBurstWorld.Get()) World->GetTimerManager().ClearTimer(TellTimer);
	CancelRescue();
}

void UCompanionCombatSubsystem::RespondToTell()
{
	if (!CanShowPoiseBurst() || !EncounterWeapon.IsValid()) return;
	UWorld* World = PoiseBurstWorld.Get();
	const auto* Player = Cast<AAesirPlayerCharacter>(UGameplayStatics::GetPlayerPawn(World, 0));
	auto* Executor = PoiseBurstExecutor.Get();
	auto* Alice = Cast<AAesirCompanionCharacter>(Executor->GetOwner());
	const auto* Health = Alice ? Alice->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	EAesirAttackType Type;
	EAesirGuardInteraction Guard;
	if (!Health || Health->IsDead() || !Player || Player->GetGASHealth() <= 0.f ||
		!EncounterWeapon->GetActiveTelegraph(Type, Guard)) return;

	// The RL boss can begin a windup while turning out of a dodge or
	// outside blade reach. Recheck only until this telegraph ends.
	if (!IsThreatToPlayer(Type, *Player) || Executor->ShouldHoldArrow(EncounterWeapon->GetOwner()))
	{
		if (!HasPlayerOrder() && CanRescue(Player->GetGASHealth(), Player->GetGASMaxHealth()))
			World->GetTimerManager().SetTimer(TellTimer, this, &ThisClass::RespondToTell, 0.06f, false);
		return;
	}

	const double Now = World->GetTimeSeconds();
	AActor* Boss = EncounterWeapon->GetOwner();
	if (CanRescue(Player->GetGASHealth(), Player->GetGASMaxHealth()) && !HasPlayerOrder() &&
		(!Executor->HasPendingCombatDirective() || Executor->HasPendingAutonomousBasicAttack()))
	{
		UAnimInstance* Anim = Alice->GetMesh()->GetAnimInstance();
		UAnimMontage* Shot = Alice->GetRescueShot();
		if (Anim && Shot && Shot->Notifies.Num() == 1 && Shot->Notifies[0].NotifyName == TEXT("CompanionCombatHit"))
		{
			Executor->YieldAutonomousBasicAttack(true);
			if (!CanShowPoiseBurst() || HasPlayerOrder()) return;
			if (Executor->CanShootRescue(Boss))
			{
				World->GetTimerManager().ClearTimer(EvadeTimer);
				Executor->StopArcherStep();
				Alice->StopCosmeticAnimationForAttack();
				Alice->SetActorRotation((Boss->GetActorLocation() - Alice->GetActorLocation()).GetSafeNormal2D().Rotation());
				const float Start = FMath::Max(0.f, Shot->Notifies[0].GetTime() - 0.16f);
				if (!Anim->GetCurrentActiveMontage() && Anim->Montage_Play(Shot, 1.f, EMontagePlayReturnType::Duration, Start) > 0.f)
				{
					if (auto* Instance = Anim->GetActiveInstanceForMontage(Shot))
					{
						RescueInstance = Instance->GetInstanceID();
						RescueShot = Shot;
						RescueAnim = Anim;
						Anim->OnPlayMontageNotifyBegin.AddUniqueDynamic(this, &ThisClass::OnRescueRelease);
						DeferAutonomousBasicAttack();
						UE_LOG(LogAesirWarden, Display, TEXT("ALICE_RESCUE_DRAW: instance=%d"), RescueInstance);
						return;
					}
				}
			}
		}
	}
	if (Now < NextTacticalLineAt || Now < MarkUntil || HasPlayerOrder()) return;
	FText Line;
	if (Type == EAesirAttackType::UnblockableArea) Line = LOCTEXT("Area", "艾莉　离开红圈！");
	else if (Type == EAesirAttackType::GapCloser) Line = LOCTEXT("Rush", "艾莉　他冲过来了，往侧面躲！");
	else if (Guard == EAesirGuardInteraction::Unblockable) Line = LOCTEXT("Dodge", "艾莉　这招挡不住，快躲！");
	else if (Type == EAesirAttackType::Heavy) Line = LOCTEXT("Heavy", "艾莉　小心重斩！");
	if (Line.IsEmpty()) return;
	NextTacticalLineAt = Now + 8.;
	AliceBattleLine(World, Line, 1.2f);
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_BOSS_TELL: type=%d"), int32(Type));
}

void UCompanionCombatSubsystem::CancelRescue()
{
	if (UAnimInstance* Anim = RescueAnim.Get())
	{
		Anim->OnPlayMontageNotifyBegin.RemoveDynamic(this, &ThisClass::OnRescueRelease);
		if (auto* Instance = Anim->GetMontageInstanceForID(RescueInstance);
			Instance && Instance->IsActive() && Instance->Montage == RescueShot.Get() &&
			Anim->GetActiveInstanceForMontage(Instance->Montage) == Instance)
			Anim->Montage_Stop(0.12f, Instance->Montage);
	}
	RescueInstance = INDEX_NONE;
	RescueShot.Reset();
	RescueAnim.Reset();
}

void UCompanionCombatSubsystem::OnRescueRelease(FName Name, const FBranchingPointNotifyPayload& Payload)
{
	if (Name != TEXT("CompanionCombatHit") || RescueInstance == INDEX_NONE || Payload.MontageInstanceID != RescueInstance ||
		!RescueAnim.IsValid() || Payload.SequenceAsset != RescueShot.Get() ||
		Payload.SkelMeshComponent != RescueAnim->GetSkelMeshComponent()) return;

	const auto* Instance = RescueAnim->GetMontageInstanceForID(RescueInstance);
	if (!Instance || !Instance->IsActive() || Instance->Montage != RescueShot.Get()) return;
	CancelRescue();
	if (!CanShowPoiseBurst() || HasPlayerOrder() || !EncounterWeapon.IsValid()) return;
	const auto* Player = Cast<AAesirPlayerCharacter>(UGameplayStatics::GetPlayerPawn(PoiseBurstWorld.Get(), 0));
	EAesirAttackType Type;
	EAesirGuardInteraction Guard;
	if (!Player || !CanRescue(Player->GetGASHealth(), Player->GetGASMaxHealth()) ||
		!EncounterWeapon->GetActiveTelegraph(Type, Guard) || !IsThreatToPlayer(Type, *Player)) return;
	if (PoiseBurstExecutor->TryInterruptForRescue(EncounterWeapon->GetOwner()) && CanShowPoiseBurst())
	{
		bRescueSpent = true;
		NextTacticalLineAt = PoiseBurstWorld->GetTimeSeconds() + 3.;
	}
}

#undef LOCTEXT_NAMESPACE
