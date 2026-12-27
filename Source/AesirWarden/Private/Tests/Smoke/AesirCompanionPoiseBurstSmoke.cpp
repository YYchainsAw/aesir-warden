// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "AIController.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "BrainComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirPoiseComponent.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "InputKeyEventArgs.h"
#include "Internationalization/TextKey.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Services/Companion/CompanionRecoverySubsystem.h"
#include "Tests/Smoke/AesirCompanionSmokeHelpers.h"
#include "UI/AesirCombatHUDWidget.h"
#include "UI/AesirMainMenuWidget.h"
#include "UObject/Package.h"

namespace AesirCompanionPoiseBurstSmoke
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
		: World(InWorld), StartedAt(FPlatformTime::Seconds()), StageStartedAt(InWorld->GetTimeSeconds())
	{
	}

	void Begin()
	{
		UE_LOG(LogAesirWarden, Display, TEXT("COMPANION_POISE_BURST_SMOKE_BEGIN"));
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(AsShared(), &FRun::Tick));
	}

private:
	enum class EStage : uint8
	{
		Menu,
		Exploration,
		Arm,
		ReleaseKey,
		AwaitTap,
		WaitBeforeBreak,
		WaitAfterCancel,
		WaitForHit,
		CheckSingleUse,
		Cleanup
	};

	void SetStage(EStage NextStage)
	{
		Stage = NextStage;
		StageStartedAt = World->GetTimeSeconds();
	}

	bool Finish(const TCHAR* Error = nullptr)
	{
		if (Executor.IsValid()) { Executor->OnExecutionReported.Remove(ExecutionHandle); }
		if (Error)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("COMPANION_POISE_BURST_SMOKE_FAIL: stage=%d detail=%s"),
				static_cast<int32>(Stage), Error);
		}
		else
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("COMPANION_POISE_BURST_SMOKE_PASS: offline=true no_early_hit=true cancel=true actual_breaks=3 accepted=%d executed=%d damage=%.1f resource_spent=%.1f cleared=true pending_receipts=0"),
				Accepted, Executed, Damage, ResourceSpent);
		}
		ActiveRun.Reset();
		FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
		return false;
	}

	void OnExecutionReported(const CompanionCombat::FDirective& Directive, const FString& Result, const FString&)
	{
		if (!Directive.bLocalPoiseBurst || Directive.AbilityId != TEXT("ability.alice.explosion")) { return; }
		if (Result == TEXT("accepted"))
		{
			++Accepted;
			ExecutionId = Directive.DirectiveId;
		}
		else if (Result == TEXT("executed") && !ExecutionId.IsEmpty() && ExecutionId == Directive.DirectiveId)
		{
			++Executed;
		}
		else
		{
			++FailedExecutions;
		}
	}

	bool PlaceFighter(ACharacter& Fighter, const AActor& Target, const FVector& Direction,
		float MinRadius, float MaxRadius, const AActor& OtherFighter) const
	{
		const FVector Origin = Target.GetActorLocation();
		const float HalfHeight = Fighter.GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		FVector Location;
		return FindNavLocationAround(World.Get(), Origin, MinRadius, MaxRadius, Direction, HalfHeight,
			{&Fighter, &Target, &OtherFighter}, Location) && Fighter.TeleportTo(Location, (Origin - Location).Rotation());
	}

	bool HasCleanBossHUD(bool bOrderPending) const
	{
		TArray<UUserWidget*> Widgets;
		UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World.Get(), Widgets, UAesirCombatHUDWidget::StaticClass(), true);
		const auto* HUD = Widgets.Num() == 1 ? Cast<UAesirCombatHUDWidget>(Widgets[0]) : nullptr;
		if (!HUD || !HUD->IsInViewport() || !HUD->IsVisible() || HUD->GetDisplayedBoss() != Boss.Get()) { return false; }
		const UWidget* Panel = HUD->GetWidgetFromName(TEXT("AliceCombatPanel"));
		const UWidget* Label = HUD->GetWidgetFromName(TEXT("Txt_AlicePoiseBurst"));
		const UWidget* Icon = HUD->GetWidgetFromName(TEXT("Img_AliceOrder"));
		return Icon && Icon->IsVisible() == bOrderPending && (!Panel || !Panel->IsVisible()) && (!Label || !Label->IsVisible());
	}

	bool HasNoHit() const
	{
		return Accepted == 0 && Executed == 0 && FailedExecutions == 0 &&
			FMath::IsNearlyEqual(ReadActorGasHealth(Boss.Get()), HealthBefore, 0.1f) &&
			FMath::IsNearlyEqual(Executor->GetResourcePercent(), ResourceBefore, 0.1f) &&
			!Executor->HasPendingCombatDirective() && !Executor->IsExecutingCombatAbility();
	}

	bool Tick(float)
	{
		if (!World.IsValid() || FPlatformTime::Seconds() - StartedAt > 75.0) { return Finish(TEXT("Timed out on /Game/Main.")); }
		// Use the same clock as poise recovery and autonomous attacks. In fixed-step
		// runs one wall second can outlast the entire five-second command priority window.
		const double Now = World->GetTimeSeconds();
		const double Elapsed = Now - StageStartedAt;

		UGameInstance* Instance = World->GetGameInstance();
		auto* Combat = Instance ? Instance->GetSubsystem<UCompanionCombatSubsystem>() : nullptr;
		auto* Recovery = Instance ? Instance->GetSubsystem<UCompanionRecoverySubsystem>() : nullptr;
		auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		auto* Controller = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
		if (!Combat || !Recovery || !Mode || !Controller) { return true; }
		if (Combat->IsEncounterActive()) { return Finish(TEXT("A scoped companion encounter bound in the offline fixture.")); }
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
			if (Combat->CanShowPoiseBurst() || !Director->RequestStartGame())
			{
				return Finish(TEXT("Poise burst was offered in the menu or Start was rejected."));
			}
			SetStage(EStage::Exploration);
			return true;
		}

		if (Phase == EAesirLevelFlowState::OpeningCinematic && !bSkippedOpening)
		{
			bSkippedOpening = Director->SkipOpeningCinematic();
			return true;
		}
		if (Stage == EStage::Exploration)
		{
			if (Phase != EAesirLevelFlowState::Exploration) { return true; }
			auto* Player = Cast<ACharacter>(Controller->GetPawn());
			Boss = Mode->GetMatchBoss();
			AAesirCompanionCharacter* Alice = nullptr;
			for (TActorIterator<AAesirCompanionCharacter> It(World.Get()); It; ++It)
			{
				if (It->GetCompanionId() == FName(TEXT("companion.alice"))) { Alice = *It; break; }
			}
			if (!Player || !Boss.IsValid() || !Alice || !Alice->GetController()) { return true; }
			Executor = Alice->GetCompanionCombatComponent();
			Poise = Boss->FindComponentByClass<UAesirPoiseComponent>();
			if (!Executor.IsValid() || !Poise.IsValid() || Poise->GetCurrentPoise() <= 0.0f)
			{
				return Finish(TEXT("The real Alice executor or Boss poise component is unavailable."));
			}

			if (Combat->CanShowPoiseBurst()) { return Finish(TEXT("Poise burst was offered during exploration.")); }
			const FVector Facing = Boss->GetActorForwardVector().GetSafeNormal2D();
			if (!PlaceFighter(*Player, *Boss.Get(), Facing, 180.0f, 260.0f, *Alice) ||
				!PlaceFighter(*Alice, *Boss.Get(), -Facing, 430.0f, 560.0f, *Player))
			{
				return Finish(TEXT("Could not position the player and Alice on navigation around the Boss."));
			}
			KeepPlayerAlive(Player);
			if (!Director->BeginBossCombat(Boss.Get())) { return Finish(TEXT("Could not start the local Boss encounter.")); }
			const APawn* BossPawn = Cast<APawn>(Boss.Get());
			if (const AAIController* BossController = BossPawn ? Cast<AAIController>(BossPawn->GetController()) : nullptr)
			{
				if (UBrainComponent* Brain = BossController->GetBrainComponent()) { Brain->StopLogic(TEXT("Poise burst smoke fixture")); }
			}
			ExecutionHandle = Executor->OnExecutionReported.AddSP(AsShared(), &FRun::OnExecutionReported);
			HealthBefore = ReadActorGasHealth(Boss.Get());
			ResourceBefore = Executor->GetResourcePercent();
			SetStage(EStage::Arm);
			return true;
		}

		if (Stage == EStage::Cleanup)
		{
			if (Phase != EAesirLevelFlowState::Exploration || Combat->CanShowPoiseBurst() ||
				!Combat->GetPoiseBurstStatus().IsEmpty() || Recovery->GetPendingReceiptCount() != 0)
			{
				return Finish(TEXT("The local command state or cloud receipt survived encounter cleanup."));
			}
			return Finish();
		}
		if (Phase != EAesirLevelFlowState::BossCombat || !Executor.IsValid() || !Boss.IsValid() ||
			!Poise.IsValid() || !Combat->CanShowPoiseBurst() || FailedExecutions != 0)
		{
			return Finish(TEXT("Lost the local combat context or received a failed execution."));
		}

		KeepPlayerAlive(Cast<ACharacter>(Controller->GetPawn()));
		switch (Stage)
		{
		case EStage::Arm:
			if (!Executor->IsBehaviorTreeRoutingEnabled())
			{
				return Elapsed < 8.0 ? true : Finish(TEXT("Alice combat BT never became ready."));
			}
			if (Controller->GetCompanionPoiseBurstKey() != EKeys::V)
			{
				return Finish(TEXT("The default poise-burst key is not V."));
			}
			Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::V, IE_Pressed, 0));
			SetStage(EStage::ReleaseKey);
			return true;

		case EStage::ReleaseKey:
			Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::V, IE_Released, 0));
			SetStage(EStage::AwaitTap);
			return true;

		case EStage::AwaitTap:
			ArmedStatus = Combat->GetPoiseBurstStatus();
			if (ArmedStatus.IsEmpty())
			{
				return Elapsed < 3.0 ? true : Finish(TEXT("The V key did not arm the command."));
			}
			SetStage(EStage::WaitBeforeBreak);
			return true;

		case EStage::WaitBeforeBreak:
			if (!HasNoHit()) { return Finish(TEXT("Alice acted before Boss poise broke.")); }
			if (Elapsed < 0.7) { return true; }
			if (!HasCleanBossHUD(true))
			{
				return Elapsed < 4.0 ? true : Finish(TEXT("Expected the standby icon without a persistent V command label."));
			}
			Combat->IssueVoiceOrder(TEXT("取消爆发"));
			if (Combat->GetPoiseBurstStatus().EqualTo(ArmedStatus) || !Poise->ApplyPoiseDamage(Poise->GetCurrentPoise()))
			{
				return Finish(TEXT("Could not cancel the command and produce a real Boss break."));
			}
			SetStage(EStage::WaitAfterCancel);
			return true;

		case EStage::WaitAfterCancel:
			if (!HasNoHit()) { return Finish(TEXT("A cancelled command fired on a real Boss break.")); }
			if (Elapsed < 1.0 || Poise->IsBroken())
			{
				return Elapsed < 8.0 ? true : Finish(TEXT("Boss did not naturally recover poise."));
			}
			if (!HasCleanBossHUD(false)) return Finish(TEXT("Cancelled order left a stale standby icon."));
			Combat->IssueVoiceOrder(TEXT("不要攻击他"));
			if (Combat->IsPoiseBurstPending() || Executor->HasPendingCombatDirective())
				return Finish(TEXT("Negative voice order dispatched a directive."));
			Combat->IssueVoiceOrder(TEXT("艾莉准备爆发"));
			Combat->IssueVoiceOrder(TEXT("准备爆发"));
			if (!Combat->GetPoiseBurstStatus().EqualTo(ArmedStatus) || !Poise->ApplyPoiseDamage(Poise->GetCurrentPoise()))
			{
				return Finish(TEXT("Could not rearm and break the Boss again."));
			}
			UE_LOG(LogAesirWarden, Display, TEXT("COMPANION_POISE_BURST_SMOKE_TRIGGER: cancelled_break_no_hit=true"));
			SetStage(EStage::WaitForHit);
			return true;

		case EStage::WaitForHit:
			if (Accepted > 1 || Executed > 1) { return Finish(TEXT("The command dispatched more than once.")); }
			if (Executed == 0 || Executor->HasPendingCombatDirective())
			{
				return Elapsed < 10.0 ? true : Finish(TEXT("The armed break did not complete its real combat ability."));
			}
			Damage = HealthBefore - ReadActorGasHealth(Boss.Get());
			ResourceSpent = ResourceBefore - Executor->GetResourcePercent();
			if (Accepted != 1 || !FMath::IsNearlyEqual(Damage, 35.0f, 0.5f) ||
				!FMath::IsNearlyEqual(ResourceSpent, 20.0f, 0.5f) ||
				FTextInspector::GetTextId(Combat->GetPoiseBurstStatus()) !=
					FTextId(FTextKey(TEXT("AesirCompanionCombat")), FTextKey(TEXT("BurstHit"))))
			{
				return Finish(TEXT("Expected one local blast with 35 damage and 20 resource spent."));
			}
			SetStage(EStage::CheckSingleUse);
			return true;

		case EStage::CheckSingleUse:
			if (!bExtraBreak)
			{
				if (Poise->IsBroken()) { return Elapsed < 8.0 ? true : Finish(TEXT("Boss did not recover for the repeat-break check.")); }
				if (!Poise->ApplyPoiseDamage(Poise->GetCurrentPoise())) { return Finish(TEXT("Could not produce the third real Boss break.")); }
				bExtraBreak = true;
				StageStartedAt = Now;
			}
			if (Accepted != 1 || Executed != 1 || !FMath::IsNearlyEqual(HealthBefore - ReadActorGasHealth(Boss.Get()), Damage, 0.1f) ||
				!FMath::IsNearlyEqual(ResourceBefore - Executor->GetResourcePercent(), ResourceSpent, 0.1f))
			{
				return Finish(TEXT("A later break re-used the consumed local command."));
			}
			if (Elapsed < 1.0 || StageStartedAt == Now) { return true; }
			if (!HasCleanBossHUD(false)) return Finish(TEXT("Consumed order left a stale standby icon."));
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
	TWeakObjectPtr<UAesirPoiseComponent> Poise;
	TWeakObjectPtr<UAesirCompanionCombatComponent> Executor;
	FDelegateHandle ExecutionHandle;
	const double StartedAt;
	double StageStartedAt;
	EStage Stage = EStage::Menu;
	FText ArmedStatus;
	FString ExecutionId;
	float HealthBefore = 0.0f;
	float ResourceBefore = 0.0f;
	float Damage = 0.0f;
	float ResourceSpent = 0.0f;
	int32 Accepted = 0;
	int32 Executed = 0;
	int32 FailedExecutions = 0;
	bool bSkippedOpening = false;
	bool bExtraBreak = false;
};

FAutoConsoleCommandWithWorld RunCommand(
	TEXT("Aesir.Companion.PoiseBurstSmoke"),
	TEXT("Verify Alice's local poise-break burst without an NPC service on /Game/Main."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Standalone ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main") || !World->GetGameInstance())
		{
			UE_LOG(LogAesirWarden, Error, TEXT("COMPANION_POISE_BURST_SMOKE_FAIL: requires standalone /Game/Main."));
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
