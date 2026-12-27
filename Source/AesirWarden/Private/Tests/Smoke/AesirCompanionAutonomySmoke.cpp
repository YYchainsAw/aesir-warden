// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "AIController.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "BrainComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Services/Companion/CompanionRecoverySubsystem.h"
#include "Tests/Smoke/AesirCompanionSmokeHelpers.h"
#include "UI/AesirMainMenuWidget.h"
#include "UObject/Package.h"

namespace AesirCompanionAutonomySmoke
{
using AesirCompanionSmoke::FindNavLocationAround;
using AesirCompanionSmoke::KeepPlayerAlive;
using AesirCompanionSmoke::ReadActorGasHealth;

class FRun;
TSharedPtr<FRun> ActiveRun;

class FRun final : public TSharedFromThis<FRun>
{
public:
	explicit FRun(UWorld* InWorld)
		: World(InWorld), StartedAt(FPlatformTime::Seconds())
	{
	}

	void Begin()
	{
		UE_LOG(LogAesirWarden, Display, TEXT("COMPANION_AUTONOMY_SMOKE_BEGIN"));
		SetStage(EStage::Menu);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(AsShared(), &FRun::Tick));
	}

private:
	enum class EStage : uint8
	{
		Menu,
		Exploration,
		Support,
		FirstAttack,
		PoiseBurstArmed,
		ResumedAttack,
		SecondArrow,
		Shift,
		Evade,
		Cleanup
	};

	void SetStage(EStage NextStage)
	{
		Stage = NextStage;
		StageStartedAt = FPlatformTime::Seconds();
		StageWorldTime = World.IsValid() ? World->GetTimeSeconds() : 0.0;
	}

	bool Finish(const TCHAR* Error = nullptr)
	{
		if (Executor.IsValid()) { Executor->OnExecutionReported.Remove(ExecutionHandle); }
		if (Error)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("COMPANION_AUTONOMY_SMOKE_FAIL: stage=%d detail=%s"),
				static_cast<int32>(Stage), Error);
		}
		else if (bTeamSmoke)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_TEAM_SMOKE_PASS: mark=true consumed_once=true cancel=true rescue=true spent_once=true"));
		}
		else
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("COMPANION_AUTONOMY_SMOKE_PASS: offline=true bt=true approach=true moved_cm=%.1f first_damage=%.1f accepted=%d executed=%d priority=true resumed=true cleared=true pending_receipts=0"),
				ApproachDistance, FirstDamage, Accepted, Executed);
		}
		ActiveRun.Reset();
		FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
		return false;
	}

	void OnExecutionReported(const CompanionCombat::FDirective& Directive, const FString& Result, const FString&)
	{
		if (!Directive.bLocalAutonomousAttack || Directive.AbilityId != TEXT("ability.alice.basic_attack"))
		{
			bUnexpectedExecution = true;
			return;
		}
		if (Result == TEXT("accepted"))
		{
			++Accepted;
			AcceptedId = Directive.DirectiveId;
			if (Accepted == 1 && Executor.IsValid())
			{
				FirstAttackOrigin = Executor->GetOwner()->GetActorLocation();
			}
		}
		else if (Result == TEXT("executed") && !AcceptedId.IsEmpty() && Directive.DirectiveId == AcceptedId)
		{
			++Executed;
		}
		else
		{
			bUnexpectedExecution = true;
		}
	}

	bool StartBossCombat(ACharacter& Player, AActor& InBoss, AAesirCompanionCharacter& Alice)
	{
		Executor = Alice.GetCompanionCombatComponent();
		if (!Executor.IsValid()) { return false; }

		const FVector BossLocation = InBoss.GetActorLocation();
		const FVector Facing = InBoss.GetActorForwardVector().GetSafeNormal2D();
		FVector PlayerLocation;
		// Keep Alice's usual follow position outside her basic attack range at the start.
		if (!FindNavLocationAround(World.Get(), BossLocation, bTeamSmoke ? 210.f : 1030.f, bTeamSmoke ? 260.f : 1180.f, Facing,
			Player.GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), {&Player, &InBoss, &Alice}, PlayerLocation) ||
			!Player.TeleportTo(PlayerLocation, (BossLocation - PlayerLocation).Rotation()))
		{
			return false;
		}

		FVector AliceLocation;
		if (!FindNavLocationAround(World.Get(), BossLocation, bTeamSmoke ? 380.f : 920.f, bTeamSmoke ? 460.f : 1020.f,
			Facing.RotateAngleAxis(bTeamSmoke ? -48. : 18., FVector::UpVector),
			Alice.GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), {&Alice, &InBoss, &Player}, AliceLocation) ||
			!Alice.TeleportTo(AliceLocation, (BossLocation - AliceLocation).Rotation()))
		{
			return false;
		}

		KeepPlayerAlive(&Player);
		InitialBossHealth = ReadActorGasHealth(&InBoss);
		InitialResource = Executor->GetResourcePercent();
		ExecutionHandle = Executor->OnExecutionReported.AddSP(AsShared(), &FRun::OnExecutionReported);
		if (InitialBossHealth <= 36.0f || !Director->BeginBossCombat(&InBoss)) { return false; }

		if (const APawn* BossPawn = Cast<APawn>(&InBoss))
		{
			if (const AAIController* BossController = Cast<AAIController>(BossPawn->GetController()))
			{
				if (UBrainComponent* Brain = BossController->GetBrainComponent())
				{
					Brain->StopLogic(TEXT("Alice autonomy smoke fixture"));
				}
			}
		}
		return true;
	}

	enum class ESupport { Open, Arrow, Return, Confirm, Warn, Cancel, Interrupt, Repeat, End };
	ESupport Support = ESupport::Open;
	float BeforePoise = 0.f;
	const bool bTeamSmoke = FParse::Param(FCommandLine::Get(), TEXT("AesirTeamSmoke"));

	bool TickSupport(ACharacter& Player, UCompanionCombatSubsystem& Combat)
	{
		auto* Weapon = Boss->FindComponentByClass<UAesirCombatComponent>();
		auto* Sword = Player.FindComponentByClass<UAesirCombatComponent>();
		auto* State = Boss->FindComponentByClass<UAesirCombatStateComponent>();
		auto* Poise = Boss->FindComponentByClass<UAesirPoiseComponent>();
		auto* ASC = AesirCompanionSmoke::GetHealthAbilitySystem(&Player);
		if (!Weapon || !Sword || !State || !Poise || !ASC) return Finish(TEXT("Missing teamwork components."));
		const double Age = World->GetTimeSeconds() - StageWorldTime;
		auto Next = [&](ESupport Step)
		{
			Support = Step;
			SetStage(EStage::Support);
		};
		auto StartHeavy = [&]()
		{
			Boss->SetActorRotation((Player.GetActorLocation() - Boss->GetActorLocation()).GetSafeNormal2D().Rotation());
			Weapon->TryHeavyAttack();
			return Weapon->IsAttacking();
		};
		auto Strike = [&]() { return Sword->ApplyGuardCounterHit(Boss.Get(), 4.f, 0.f); };
		switch (Support)
		{
		case ESupport::Open:
			if (Age < 0.7) return true;
			if (!Strike()) return Finish(TEXT("Player GAS opening hit failed."));
			Next(ESupport::Arrow);
			break;
		case ESupport::Arrow:
			if (!Executed) return Age < 3.8 ? true : Finish(TEXT("No timely arrow after player hit."));
			BeforePoise = Poise->GetCurrentPoise();
			Next(ESupport::Return);
			break;
		case ESupport::Return:
			if (Age < 0.5) return true;
			if (!Strike()) return Finish(TEXT("Player GAS follow-up failed."));
			Next(ESupport::Confirm);
			break;
		case ESupport::Confirm:
			if (Age < 0.25) return true;
			if (!FMath::IsNearlyEqual(BeforePoise - Poise->GetCurrentPoise(), 18.f, 0.1f))
				return Finish(TEXT("Expected exactly 18 team poise damage."));
			if (!Strike()) return Finish(TEXT("Duplicate mark check failed."));
			Next(ESupport::Warn);
			break;
		case ESupport::Warn:
			if (Age < 0.65 || Executor->HasPendingCombatDirective()) return true;
			if (!FMath::IsNearlyEqual(BeforePoise - Poise->GetCurrentPoise(), 18.f, 0.1f))
				return Finish(TEXT("Player consumed a team mark twice."));
			if (!StartHeavy()) return Finish(TEXT("Could not start warning swing."));
			Next(ESupport::Cancel);
			break;
		case ESupport::Cancel:
			if (Age < 0.13) return true;
			Weapon->CancelAttack();
			ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(),
				ASC->GetNumericAttribute(UAesirAttributeSet::GetMaxHealthAttribute()) * 0.25f);
			if (!StartHeavy()) return Finish(TEXT("Could not start cancelled rescue swing."));
			Next(ESupport::Interrupt);
			break;
		case ESupport::Interrupt:
			if (Age < 0.08) return true;
			Combat.TogglePoiseBurst();
			if (Combat.GetPoiseBurstStatus().IsEmpty()) return Finish(TEXT("V could not take priority."));
			Next(ESupport::Repeat);
			break;
		case ESupport::Repeat:
			if (Age < 0.20) return true;
			if (!Weapon->IsAttacking() || State->IsInCombatState(EAesirCombatState::AttackRecoiled))
				return Finish(TEXT("Expected a live heavy swing after V cancelled the draw."));
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_RESCUE_CANCEL_VERIFIED"));
			Weapon->CancelAttack();
			Combat.TogglePoiseBurst();
			if (!StartHeavy()) return Finish(TEXT("Could not start live rescue swing."));
			Next(ESupport::End);
			break;
		case ESupport::End:
			if (!bConfirmedRescue)
			{
				if (Age < 0.08 && !Weapon->IsAttacking()) return Finish(TEXT("Rescue fired before release."));
				if (!State->IsInCombatState(EAesirCombatState::AttackRecoiled))
					return Age < 0.5 ? true : Finish(TEXT("No real rescue recoil."));
				if (Weapon->IsAttacking() || !FMath::IsNearlyEqual(InitialResource, Executor->GetResourcePercent(), 0.1f))
					return Finish(TEXT("Rescue consumed V or failed to stop the swing."));
				bConfirmedRescue = true;
				return true;
			}
			if (Age < 1.6) return true;
			if (!bRepeated)
			{
				if (!StartHeavy()) return Finish(TEXT("Could not retest used rescue."));
				bRepeated = true;
				return true;
			}
			if (Age < 2.25) return true;
			if (State->IsInCombatState(EAesirCombatState::AttackRecoiled))
				return Finish(TEXT("A second rescue was granted."));
			Weapon->CancelAttack();
			Director->EndBossCombat(true);
			return Finish();
		}
		return true;
	}

	bool bConfirmedRescue = false;
	bool bRepeated = false;

	bool Tick(float)
	{
		const double Now = FPlatformTime::Seconds();
		const double Elapsed = Now - StageStartedAt;
		if (!World.IsValid() || Now - StartedAt > 75.0) { return Finish(TEXT("Timed out on /Game/Main.")); }

		UGameInstance* Instance = World->GetGameInstance();
		auto* Combat = Instance ? Instance->GetSubsystem<UCompanionCombatSubsystem>() : nullptr;
		auto* Recovery = Instance ? Instance->GetSubsystem<UCompanionRecoverySubsystem>() : nullptr;
		auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		auto* Controller = World->GetFirstPlayerController();
		if (!Combat || !Recovery || !Mode || !Controller) { return true; }
		if (Combat->IsEncounterActive() || Recovery->GetPendingReceiptCount() != 0)
		{
			return Finish(TEXT("A scoped encounter or cloud receipt appeared in the offline fixture."));
		}
		if (!Director.IsValid())
		{
			for (TActorIterator<AAesirLevelFlowDirector> It(World.Get()); It; ++It)
			{
				Director = *It;
				break;
			}
			if (!Director.IsValid()) { return true; }
		}

		const EAesirLevelFlowState Phase = Director->GetFlowState();
		if (Stage == EStage::Menu)
		{
			if (Phase != EAesirLevelFlowState::MainMenu) { return true; }
			TArray<UUserWidget*> Menus;
			UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World.Get(), Menus, UAesirMainMenuWidget::StaticClass(), true);
			const UWidget* Start = Menus.Num() == 1 ? Menus[0]->GetWidgetFromName(TEXT("Btn_Start")) : nullptr;
			if (!Start || !Start->GetIsEnabled()) { return true; }
			if (!Director->RequestStartGame()) { return Finish(TEXT("Could not start the match.")); }
			SetStage(EStage::Exploration);
			return true;
		}

		if (Phase == EAesirLevelFlowState::OpeningCinematic && !bSkippedOpening)
		{
			bSkippedOpening = Director->SkipOpeningCinematic();
			return true;
		}

		auto* Player = Cast<ACharacter>(Controller->GetPawn());
		if (Stage == EStage::Exploration)
		{
			if (Phase != EAesirLevelFlowState::Exploration) { return true; }
			Boss = Mode->GetMatchBoss();
			if (!Player || !Boss.IsValid()) { return true; }

			for (TActorIterator<AAesirCompanionCharacter> It(World.Get()); It; ++It)
			{
				if (It->GetCompanionId() != FName(TEXT("companion.alice")) || !It->GetController()) { continue; }
				if (bArcherSmoke && !bCheckInSeen)
				{
					const FRotator View = (It->GetActorLocation() - Player->GetActorLocation()).Rotation();
					Controller->SetControlRotation(FRotator(-10., View.Yaw - 30., 0.));
					if (Elapsed > 26.) return Finish(TEXT("Alice did not initiate a greeting."));
					if (!It->IsPlayingExplorationClip(TEXT("gesture.enthusiastic_nod"))) return true;
					bCheckInSeen = true;
					UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CHECK_IN_VERIFIED"));
					return true;
				}
				if (bArcherSmoke && It->IsPlayingExplorationGesture(false)) return true;
				if (bCheckSparrow)
				{
					auto* AI = Cast<AAesirCompanionAIController>(It->GetController());
					const TCHAR* Expected[] = { TEXT("gesture.bow"), TEXT("gesture.balance"), TEXT("gesture.kick") };
					Controller->SetControlRotation((It->GetActorLocation() - Player->GetActorLocation()).Rotation());
					if (!AI || Elapsed > 48.0) return Finish(TEXT("Timed out waiting for Alice greetings."));
					if (bCheckResponse)
					{
						if (!It->IsPlayingExplorationClip(Expected[Greeting])) return Finish(TEXT("Incorrect H response."));
						if (AI->CanGreetAlice()) return Finish(TEXT("Greeting can be restarted while active."));
						++Greeting;
						bCheckResponse = false;
					}
					if (It->IsPlayingExplorationGesture(false)) return true;
					if (Greeting < UE_ARRAY_COUNT(Expected))
					{
						if (!AI->CanGreetAlice()) return true;
						Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::H, IE_Pressed, 0));
						Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::H, IE_Released, 0));
						bCheckResponse = true;
						return true;
					}
					UE_LOG(LogAesirWarden, Display, TEXT("ALICE_GREETINGS_PASS: bow balance kick"));
				}
				if (!StartBossCombat(*Player, *Boss.Get(), **It)) { return Finish(TEXT("Could not set up the local Boss encounter.")); }
				if (bCheckSparrow || bArcherSmoke || bTeamSmoke)
					Controller->SetControlRotation((Boss->GetActorLocation() - Player->GetActorLocation()).Rotation());
				SetStage(bTeamSmoke ? EStage::Support : EStage::FirstAttack);
				break;
			}
			return true;
		}

		if (Stage == EStage::Support)
		{
			if (!Player || !Boss.IsValid() || !Executor.IsValid() || Phase != EAesirLevelFlowState::BossCombat)
				return Finish(TEXT("Lost support fixture."));
			return TickSupport(*Player, *Combat);
		}

		if (Stage == EStage::Cleanup)
		{
			if (Phase != EAesirLevelFlowState::Exploration || Combat->CanShowPoiseBurst() ||
				!Combat->GetPoiseBurstStatus().IsEmpty() || !Executor.IsValid() || Executor->HasPendingCombatDirective() ||
				Accepted != (bArcherSmoke ? 3 : 2) || Executed != Accepted || bUnexpectedExecution)
			{
				return Finish(TEXT("Autonomous combat state survived encounter cleanup."));
			}
			if (Elapsed < 0.75) { return true; }
			return Finish();
		}

		if (Phase != EAesirLevelFlowState::BossCombat || !Player || !Boss.IsValid() || !Executor.IsValid() ||
			!Executor->IsBehaviorTreeRoutingEnabled() || bUnexpectedExecution)
		{
			return Finish(TEXT("Alice lost the local BT encounter or made an unexpected attack."));
		}
		KeepPlayerAlive(Player);
		const float Damage = InitialBossHealth - ReadActorGasHealth(Boss.Get());
		if ((bCheckSparrow || bArcherSmoke) && Damage > VerifiedDamage)
		{
			const AActor* Archer = Executor->GetOwner();
			const FVector Aim = (Boss->GetActorLocation() - Archer->GetActorLocation()).GetSafeNormal2D();
			const double Alignment = FVector::DotProduct(Archer->GetActorForwardVector(), Aim);
			const FVector ViewAxis = (Boss->GetActorLocation() - Player->GetActorLocation()).GetSafeNormal2D();
			const double Lateral = FVector::CrossProduct(ViewAxis, Archer->GetActorLocation() - Player->GetActorLocation()).Z;
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_RELEASE: aim=%.3f damage=%.1f lateral_cm=%.1f"), Alignment, Damage, Lateral);
			if (Alignment < 0.96) return Finish(TEXT("Alice faced away from the Boss at release."));
			VerifiedDamage = Damage;
		}
		const float Resource = Executor->GetResourcePercent();
		switch (Stage)
		{
		case EStage::FirstAttack:
			bObservedApproach |= Executor->IsApproachingTarget();
			if (Executed == 0 || Executor->HasPendingCombatDirective())
			{
				return Elapsed < 15.0 ? true : Finish(TEXT("No autonomous basic attack finished."));
			}
			ApproachDistance = static_cast<float>(FVector::Dist2D(FirstAttackOrigin, Executor->GetOwner()->GetActorLocation()));
			FirstDamage = Damage;
			if (Accepted != 1 || Executed != 1 || !bObservedApproach || ApproachDistance < 50.0f ||
				!FMath::IsNearlyEqual(FirstDamage, 4.0f, 0.5f) || !FMath::IsNearlyEqual(Resource, InitialResource, 0.1f))
			{
				return Finish(TEXT("Expected one autonomous approach and a 12 HP hit without resource cost."));
			}
			Combat->TogglePoiseBurst();
			ArmedStatus = Combat->GetPoiseBurstStatus();
			if (ArmedStatus.IsEmpty()) { return Finish(TEXT("Could not arm the player poise-burst command.")); }
			SetStage(EStage::PoiseBurstArmed);
			return true;

		case EStage::PoiseBurstArmed:
			if (Accepted != 1 || Executed != 1 || Executor->HasPendingCombatDirective() ||
				!FMath::IsNearlyEqual(Damage, FirstDamage, 0.1f) || !Combat->GetPoiseBurstStatus().EqualTo(ArmedStatus))
			{
				return Finish(TEXT("Autonomous combat interrupted the armed player command."));
			}
			if (World->GetTimeSeconds() - StageWorldTime < 6.5) { return true; }
			Combat->TogglePoiseBurst();
			if (Combat->GetPoiseBurstStatus().EqualTo(ArmedStatus))
			{
				return Finish(TEXT("The player poise-burst command did not cancel."));
			}
			SetStage(EStage::ResumedAttack);
			return true;

		case EStage::ResumedAttack:
			if (Executed < 2 || Executor->HasPendingCombatDirective())
			{
				return Elapsed < 15.0 ? true : Finish(TEXT("Alice did not resume autonomous combat after cancellation."));
			}
			if (Accepted != 2 || Executed != 2 || !FMath::IsNearlyEqual(Damage, 8.0f, 0.5f))
			{
				return Finish(TEXT("Expected a second autonomous basic hit."));
			}
			if (bArcherSmoke)
			{
				SetStage(EStage::SecondArrow);
				return true;
			}
			Director->EndBossCombat(true);
			SetStage(EStage::Cleanup);
			return true;

		case EStage::SecondArrow:
			if (World->GetTimeSeconds() - StageWorldTime > 2.5) return Finish(TEXT("Missed follow-up window."));
			if (Executed < 3 || Executor->HasPendingCombatDirective()) return true;
			if (Accepted != 3 || !FMath::IsNearlyEqual(Damage, 12.f, 0.5f)) return Finish(TEXT("Unexpected volley damage."));
			StepOrigin = Executor->GetOwner()->GetActorLocation();
			SetStage(EStage::Shift);
			return true;

		case EStage::Shift:
		case EStage::Evade:
		{
			AActor* Archer = Executor->GetOwner();
			if (Elapsed > 6.) return Finish(TEXT("No completed movement after volley or hit."));
			if (Executor->GetStepTarget()) { bSawStep = true; return true; }
			if (!bSawStep) return true;
			const float Moved = FVector::Dist2D(StepOrigin, Archer->GetActorLocation());
			if (Moved < 75.f || Accepted != 3) return Finish(TEXT("Archer step was blocked or fired an extra shot."));
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_STEP_VERIFIED: evade=%d moved_cm=%.1f"), Stage == EStage::Evade, Moved);
			if (Stage == EStage::Shift)
			{
				bSawStep = false;
				StepOrigin = Archer->GetActorLocation();
				auto* Health = Archer->FindComponentByClass<UAesirHealthComponent>();
				if (!Health || Health->GetCurrentHealth() <= 2.f) return Finish(TEXT("No Alice health."));
				Health->SynchronizeHealthFromGAS(Health->GetCurrentHealth() - 2.f, Health->GetMaxHealth(), Boss.Get());
				SetStage(EStage::Evade);
				return true;
			}
			Director->EndBossCombat(true);
			SetStage(EStage::Cleanup);
			return true;
		}

		default:
			return Finish(TEXT("Unexpected smoke stage."));
		}
	}

	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AAesirLevelFlowDirector> Director;
	TWeakObjectPtr<AActor> Boss;
	TWeakObjectPtr<UAesirCompanionCombatComponent> Executor;
	FDelegateHandle ExecutionHandle;
	const double StartedAt;
	double StageStartedAt = 0.0;
	double StageWorldTime = 0.0;
	EStage Stage = EStage::Menu;
	FVector FirstAttackOrigin = FVector::ZeroVector;
	FText ArmedStatus;
	FString AcceptedId;
	float InitialBossHealth = 0.0f;
	float InitialResource = 0.0f;
	float FirstDamage = 0.0f;
	float ApproachDistance = 0.0f;
	const bool bArcherSmoke = FParse::Param(FCommandLine::Get(), TEXT("AesirArcherSmoke"));
	bool bCheckInSeen = false;
	bool bSawStep = false;
	FVector StepOrigin = FVector::ZeroVector;
	const bool bCheckSparrow = FParse::Param(FCommandLine::Get(), TEXT("AesirSparrowSmoke"));
	float VerifiedDamage = 0.f;
	int32 Greeting = 0;
	bool bCheckResponse = false;
	int32 Accepted = 0;
	int32 Executed = 0;
	bool bSkippedOpening = false;
	bool bObservedApproach = false;
	bool bUnexpectedExecution = false;
};

FAutoConsoleCommandWithWorld RunCommand(
	TEXT("Aesir.Companion.AutonomySmoke"),
	TEXT("Verify Alice's offline autonomous basic attack and its player-command priority on /Game/Main."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Standalone ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main") || !World->GetGameInstance())
		{
			UE_LOG(LogAesirWarden, Error, TEXT("COMPANION_AUTONOMY_SMOKE_FAIL: requires standalone /Game/Main."));
			FPlatformMisc::RequestExitWithStatus(false, 1);
			return;
		}
		if (!ActiveRun)
		{
			ActiveRun = MakeShared<FRun>(World);
			ActiveRun->Begin();
		}
	}));
}

#endif
