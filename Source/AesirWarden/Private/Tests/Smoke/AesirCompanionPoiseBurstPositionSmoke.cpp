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
#include "Navigation/PathFollowingComponent.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Services/Companion/CompanionRecoverySubsystem.h"
#include "Tests/Smoke/AesirCompanionSmokeHelpers.h"
#include "UI/AesirMainMenuWidget.h"
#include "UObject/Package.h"

namespace AesirCompanionPoiseBurstPositionSmoke
{
using AesirCompanionSmoke::FindNavLocationAround;
using AesirCompanionSmoke::KeepPlayerAlive;
using AesirCompanionSmoke::ReadActorGasHealth;
constexpr float BurstRange = 1200.0f;

class FRun;
TSharedPtr<FRun> ActiveRun;

class FRun final : public TSharedFromThis<FRun>
{
public:
	explicit FRun(UWorld* InWorld)
		: World(InWorld), StartedAt(FPlatformTime::Seconds()), StageStartedAt(StartedAt)
	{
	}

	void Begin()
	{
		UE_LOG(LogAesirWarden, Display, TEXT("COMPANION_POISE_BURST_POSITION_SMOKE_BEGIN"));
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(AsShared(), &FRun::Tick));
	}

private:
	enum class EStage : uint8 { Menu, Exploration, Arm, Moving, Cancelled, Positioning, Holding, Hit, Cleanup };

	void SetStage(EStage Next)
	{
		Stage = Next;
		StageStartedAt = FPlatformTime::Seconds();
	}

	bool Finish(const TCHAR* Error = nullptr)
	{
		if (Executor.IsValid()) { Executor->OnExecutionReported.Remove(ExecutionHandle); }
		if (Error)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("COMPANION_POISE_BURST_POSITION_SMOKE_FAIL: stage=%d detail=%s"),
				static_cast<int32>(Stage), Error);
		}
		else
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("COMPANION_POISE_BURST_POSITION_SMOKE_PASS: cancelled_move=true reached=true damage=%.1f resource_spent=%.1f cleared=true pending_receipts=0"),
				Damage, ResourceSpent);
		}
		ActiveRun.Reset();
		FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
		return false;
	}

	void OnExecutionReported(const CompanionCombat::FDirective& Directive, const FString& Result, const FString& Reason)
	{
		if (Directive.bLocalPoiseBurst && Directive.AbilityId == TEXT("ability.alice.explosion"))
		{
			if (Result == TEXT("accepted"))
			{
				++Accepted;
				BurstId = Directive.DirectiveId;
				return;
			}
			if (Result == TEXT("executed") && Directive.DirectiveId == BurstId)
			{
				++Executed;
				return;
			}
		}
		UE_LOG(LogAesirWarden, Error,
			TEXT("COMPANION_POISE_BURST_POSITION_SMOKE_UNEXPECTED: ability=%s result=%s reason=%s"),
			*Directive.AbilityId, *Result, *Reason);
		bUnexpectedExecution = true;
	}

	bool StartEncounter(ACharacter& Player, AAesirCompanionCharacter& Companion)
	{
		Executor = Companion.GetCompanionCombatComponent();
		Poise = Boss->FindComponentByClass<UAesirPoiseComponent>();
		if (!Executor.IsValid() || !Poise.IsValid() || Poise->GetCurrentPoise() <= 0.0f) { return false; }

		const FVector BossPosition = Boss->GetActorLocation();
		FVector AlicePosition;
		if (!FindNavLocationAround(World.Get(), BossPosition, 1550.0f, 2200.0f, Boss->GetActorForwardVector(),
			Companion.GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), {&Companion, Boss.Get(), &Player}, AlicePosition) ||
			!Companion.TeleportTo(AlicePosition, (BossPosition - AlicePosition).Rotation()))
		{
			return false;
		}
		const FVector Away = (Companion.GetActorLocation() - BossPosition).GetSafeNormal2D();
		FVector PlayerPosition;
		if (!FindNavLocationAround(World.Get(), AlicePosition, 145.0f, 225.0f, Away,
			Player.GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), {&Companion, Boss.Get(), &Player}, PlayerPosition) ||
			!Player.TeleportTo(PlayerPosition, (BossPosition - PlayerPosition).Rotation()))
		{
			return false;
		}
		KeepPlayerAlive(&Player);
		HealthBefore = ReadActorGasHealth(Boss.Get());
		ResourceBefore = Executor->GetResourcePercent();
		ExecutionHandle = Executor->OnExecutionReported.AddSP(AsShared(), &FRun::OnExecutionReported);
		if (HealthBefore <= 35.0f || !Director->BeginBossCombat(Boss.Get())) { return false; }
		if (const APawn* BossPawn = Cast<APawn>(Boss.Get()))
		{
			if (const auto* AI = Cast<AAIController>(BossPawn->GetController()))
			{
				if (UBrainComponent* Brain = AI->GetBrainComponent()) { Brain->StopLogic(TEXT("Alice standby smoke fixture")); }
			}
		}
		return true;
	}

	void TapV(AAesirCombatPrototypePlayerController& Controller)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::V, IE_Pressed, 0));
		bReleaseNextTick = true;
	}

	bool HasBurstGeometry(const AActor& Alice) const
	{
		const FVector From = Alice.GetActorLocation();
		const FVector To = Boss->GetActorLocation();
		if (FVector::DistSquared(From, To) > FMath::Square(BurstRange)) { return false; }
		const FVector Offset(0.0f, 0.0f, 50.0f);
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(AliceStandbySmokeVisibility), false, &Alice);
		FHitResult Hit;
		return !World->LineTraceSingleByChannel(Hit, From + Offset, To + Offset, ECC_Visibility, Params) ||
			Hit.GetActor() == Boss.Get();
	}

	bool HasNoExecution() const
	{
		return Accepted == 0 && Executed == 0 && !bUnexpectedExecution &&
			FMath::IsNearlyEqual(ReadActorGasHealth(Boss.Get()), HealthBefore, 0.1f) &&
			FMath::IsNearlyEqual(Executor->GetResourcePercent(), ResourceBefore, 0.1f);
	}

	bool Tick(float)
	{
		const double Now = FPlatformTime::Seconds();
		const double Elapsed = Now - StageStartedAt;
		if (!World.IsValid() || Now - StartedAt > 75.0) { return Finish(TEXT("Timed out in the offline Main scenario.")); }

		UGameInstance* Instance = World->GetGameInstance();
		auto* Combat = Instance ? Instance->GetSubsystem<UCompanionCombatSubsystem>() : nullptr;
		auto* Recovery = Instance ? Instance->GetSubsystem<UCompanionRecoverySubsystem>() : nullptr;
		auto* Controller = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
		auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		if (!Combat || !Recovery || !Controller || !Mode) { return true; }
		// Keep key down and key up on distinct input frames, as for a physical tap.
		if (bReleaseNextTick)
		{
			Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::V, IE_Released, 0));
			bReleaseNextTick = false;
			return true;
		}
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
			if (!Director->RequestStartGame()) { return Finish(TEXT("The Main menu rejected Start.")); }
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
				if (!StartEncounter(*Player, **It)) { return Finish(TEXT("Could not find an out-of-range NavMesh start.")); }
				ArmLocation = It->GetActorLocation();
				if (FVector::Dist(ArmLocation, Boss->GetActorLocation()) <= BurstRange || Controller->GetCompanionPoiseBurstKey() != EKeys::V)
				{
					return Finish(TEXT("The fixture requires the V binding and an initial position outside burst range."));
				}
				SetStage(EStage::Arm);
				break;
			}
			return true;
		}

		if (Stage == EStage::Cleanup)
		{
			if (Phase != EAesirLevelFlowState::Exploration || Combat->CanShowPoiseBurst() ||
				!Combat->GetPoiseBurstStatus().IsEmpty() || !Executor.IsValid() || Executor->HasPendingCombatDirective())
			{
				return Finish(TEXT("Standby or a directive survived local encounter cleanup."));
			}
			return Finish();
		}
		auto* Alice = Executor.IsValid() ? Cast<AAesirCompanionCharacter>(Executor->GetOwner()) : nullptr;
		const auto* AliceController = Alice ? Cast<AAIController>(Alice->GetController()) : nullptr;
		const auto* Path = AliceController ? AliceController->GetPathFollowingComponent() : nullptr;
		if (Phase != EAesirLevelFlowState::BossCombat || !Alice || !Boss.IsValid() || !Poise.IsValid() || !Path ||
			!Combat->CanShowPoiseBurst() || !Executor->IsBehaviorTreeRoutingEnabled() || bUnexpectedExecution)
		{
			return Finish(TEXT("Lost the local Boss encounter, navigation, or Alice BT."));
		}
		KeepPlayerAlive(Player);
		const FString Status = Combat->GetPoiseBurstStatus().ToString();
		if (Stage != EStage::Hit && !HasNoExecution()) { return Finish(TEXT("Standby moved with an attack or resource spend before poise broke.")); }
		switch (Stage)
		{
		case EStage::Arm:
			if (Controller->IsMoveInputIgnored()) return Elapsed < 3.0 ? true : Finish(TEXT("Boss encounter input stayed locked."));
			TapV(*Controller);
			SetStage(EStage::Moving);
			return true;

		case EStage::Moving:
			if (!Status.Contains(TEXT("走位中")) || FVector::Dist2D(Alice->GetActorLocation(), ArmLocation) < 25.0f)
			{
				if (Elapsed < 6.0) return true;
				UE_LOG(LogAesirWarden, Error, TEXT("Standby status=%s moved=%.1f"), *Status, FVector::Dist2D(Alice->GetActorLocation(), ArmLocation));
				return Finish(TEXT("V did not start a real standby move from outside burst range."));
			}
			CancelledMove = Path->GetCurrentRequestId();
			if (!CancelledMove.IsValid() || HasBurstGeometry(*Alice))
			{
				return Finish(TEXT("The first standby route was already complete before it could be cancelled."));
			}
			SetStage(EStage::Cancelled);
			return true;

		case EStage::Cancelled:
			if (!bSentCancel)
			{
				if (Elapsed < 0.08) { return true; }
				bSentCancel = true;
				TapV(*Controller);
				return true;
			}
			if (!Status.Contains(TEXT("取消")))
			{
				return Elapsed < 2.0 ? true : Finish(TEXT("The second V did not cancel standby."));
			}
			if (Path->GetCurrentRequestId() == CancelledMove)
			{
				return Finish(TEXT("The exact standby navigation request remained active after cancellation."));
			}
			if (!bBrokeWhileCancelled)
			{
				bBrokeWhileCancelled = true;
				if (!Poise->ApplyPoiseDamage(Poise->GetCurrentPoise()))
				{
					return Finish(TEXT("Could not break Boss poise after cancelling standby."));
				}
				return true;
			}
			if (Poise->IsBroken()) { return Elapsed < 6.0 ? true : Finish(TEXT("Boss did not recover poise.")); }
			ArmLocation = Alice->GetActorLocation();
			if (HasBurstGeometry(*Alice)) { return Finish(TEXT("Alice did not need to reposition at the second arm.")); }
			TapV(*Controller);
			SetStage(EStage::Positioning);
			return true;

		case EStage::Positioning:
			if (!Status.Contains(TEXT("等待 Boss 破韧")) || Status.Contains(TEXT("走位中")) ||
				FVector::Dist2D(Alice->GetActorLocation(), ArmLocation) < 50.0f || !HasBurstGeometry(*Alice))
			{
				return Elapsed < 12.0 ? true : Finish(TEXT("Re-armed Alice did not reach an in-range position with clear sight."));
			}
			HoldLocation = Alice->GetActorLocation();
			SetStage(EStage::Holding);
			return true;

		case EStage::Holding:
			if (!HasBurstGeometry(*Alice) || FVector::Dist2D(Alice->GetActorLocation(), HoldLocation) > 70.0f)
			{
				return Finish(TEXT("Alice did not retain her standby position while waiting for the break."));
			}
			if (Elapsed < 0.55) { return true; }
			if (!Poise->ApplyPoiseDamage(Poise->GetCurrentPoise())) { return Finish(TEXT("Could not trigger the real poise break.")); }
			SetStage(EStage::Hit);
			return true;

		case EStage::Hit:
			if (Executed == 0 || Executor->HasPendingCombatDirective())
			{
				return Elapsed < 8.0 ? true : Finish(TEXT("The in-range standby did not execute after the real break."));
			}
			Damage = HealthBefore - ReadActorGasHealth(Boss.Get());
			ResourceSpent = ResourceBefore - Executor->GetResourcePercent();
			if (Accepted != 1 || Executed != 1 || !FMath::IsNearlyEqual(Damage, 35.0f, 0.5f) ||
				!FMath::IsNearlyEqual(ResourceSpent, 20.0f, 0.5f) || !Status.Contains(TEXT("已命中")))
			{
				return Finish(TEXT("Expected exactly one real 35 HP explosion and its 20 resource cost."));
			}
			Director->EndBossCombat(true);
			SetStage(EStage::Cleanup);
			return true;

		default:
			return Finish(TEXT("Unexpected standby smoke stage."));
		}
	}

	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AAesirLevelFlowDirector> Director;
	TWeakObjectPtr<AActor> Boss;
	TWeakObjectPtr<UAesirPoiseComponent> Poise;
	TWeakObjectPtr<UAesirCompanionCombatComponent> Executor;
	FDelegateHandle ExecutionHandle;
	FAIRequestID CancelledMove = FAIRequestID::InvalidRequest;
	FVector ArmLocation = FVector::ZeroVector;
	FVector HoldLocation = FVector::ZeroVector;
	FString BurstId;
	const double StartedAt;
	double StageStartedAt;
	EStage Stage = EStage::Menu;
	float HealthBefore = 0.0f;
	float ResourceBefore = 0.0f;
	float Damage = 0.0f;
	float ResourceSpent = 0.0f;
	int32 Accepted = 0;
	int32 Executed = 0;
	bool bSkippedOpening = false;
	bool bUnexpectedExecution = false;
	bool bReleaseNextTick = false;
	bool bSentCancel = false;
	bool bBrokeWhileCancelled = false;
};

FAutoConsoleCommandWithWorld RunCommand(
	TEXT("Aesir.Companion.PoiseBurstPositionSmoke"),
	TEXT("Verify Alice's offline poise-burst standby navigation and its cancellation in /Game/Main."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Standalone ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main") || !World->GetGameInstance())
		{
			UE_LOG(LogAesirWarden, Error, TEXT("COMPANION_POISE_BURST_POSITION_SMOKE_FAIL: requires standalone /Game/Main."));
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
