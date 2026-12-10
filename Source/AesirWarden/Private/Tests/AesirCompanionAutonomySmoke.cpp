// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "AIController.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "BrainComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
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
#include "Tests/AesirCompanionSmokeHelpers.h"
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
		FirstAttack,
		PoiseBurstArmed,
		ResumedAttack,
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
		if (!FindNavLocationAround(World.Get(), BossLocation, 780.0f, 900.0f, Facing,
			Player.GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), {&Player, &InBoss, &Alice}, PlayerLocation) ||
			!Player.TeleportTo(PlayerLocation, (BossLocation - PlayerLocation).Rotation()))
		{
			return false;
		}

		FVector AliceLocation;
		if (!FindNavLocationAround(World.Get(), BossLocation, 420.0f, 510.0f, Facing,
			Alice.GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), {&Alice, &InBoss, &Player}, AliceLocation) ||
			!Alice.TeleportTo(AliceLocation, (BossLocation - AliceLocation).Rotation()))
		{
			return false;
		}

		KeepPlayerAlive(&Player);
		InitialBossHealth = ReadActorGasHealth(&InBoss);
		InitialResource = Executor->GetResourcePercent();
		ExecutionHandle = Executor->OnExecutionReported.AddSP(AsShared(), &FRun::OnExecutionReported);
		if (InitialBossHealth <= 24.0f || !Director->BeginBossCombat(&InBoss)) { return false; }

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
				if (!StartBossCombat(*Player, *Boss.Get(), **It)) { return Finish(TEXT("Could not set up the local Boss encounter.")); }
				SetStage(EStage::FirstAttack);
				break;
			}
			return true;
		}

		if (Stage == EStage::Cleanup)
		{
			if (Phase != EAesirLevelFlowState::Exploration || Combat->CanShowPoiseBurst() ||
				!Combat->GetPoiseBurstStatus().IsEmpty() || !Executor.IsValid() || Executor->HasPendingCombatDirective() ||
				Accepted != 2 || Executed != 2 || bUnexpectedExecution)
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
				!FMath::IsNearlyEqual(FirstDamage, 12.0f, 0.5f) || !FMath::IsNearlyEqual(Resource, InitialResource, 0.1f))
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
			if (Accepted != 2 || Executed != 2 || !FMath::IsNearlyEqual(Damage, 24.0f, 0.5f))
			{
				return Finish(TEXT("Expected a second autonomous basic hit."));
			}
			Director->EndBossCombat(true);
			SetStage(EStage::Cleanup);
			return true;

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
