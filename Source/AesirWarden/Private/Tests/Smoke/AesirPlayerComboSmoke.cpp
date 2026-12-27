// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "AbilitySystemComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "InputKeyEventArgs.h"
#include "Tags/AesirGameplayTags.h"
#include "UObject/Package.h"
#include "UnrealClient.h"

namespace AesirPlayerComboSmoke
{
using EAttack = EAesirAttackType;
constexpr EAttack Heavy = EAttack::Heavy;
constexpr EAttack Light = EAttack::Light;
const FVector TutorialFloor(6250.0, -1030.0, 2538.0);

enum class ECheck : uint8 { Timing, Guard, Evade, Contact };

struct FCase
{
	const TCHAR* Name;
	EAttack First;
	EAttack Next;
	double Delay;
	bool bChain;
	ECheck Check = ECheck::Timing;
	EAttack Third = EAttack::None;
	const TCHAR* SecondClip = nullptr;
	const TCHAR* ThirdClip = nullptr;
	int32 WindowsPerClip = 1;

	int32 ExpectedSteps() const { return Third != EAttack::None ? 3 : bChain ? 2 : 1; }
};

// Run at a fixed 60 Hz for comparable press times. All inputs go through the actual pawn.
// A heavy chain can defeat the trainer. Land the light hit first and use the real retry shortcut.
constexpr FCase Cases[] =
{
	{TEXT("HH100"), Heavy, Heavy, 0.10, false},
	{TEXT("HL100"), Heavy, Light, 0.10, false},
	{TEXT("HH200"), Heavy, Heavy, 0.20, true},
	{TEXT("HL200"), Heavy, Light, 0.20, true},
	{TEXT("HH300"), Heavy, Heavy, 0.30, true},
	{TEXT("HL300"), Heavy, Light, 0.30, true},
	{TEXT("HH400"), Heavy, Heavy, 0.40, true},
	{TEXT("HL400"), Heavy, Light, 0.40, true},
	{TEXT("LL033"), Light, Light, 1.0 / 30.0, false},
	{TEXT("LL100"), Light, Light, 0.10, true},
	{TEXT("LH200"), Light, Heavy, 0.20, true},
	{TEXT("LHH_DoubleSweep"), Light, Heavy, 0.20, true, ECheck::Timing, Heavy, TEXT("Attack_C_01"), TEXT("Attack_C_02"), 2},
	{TEXT("HLL_Rising"), Heavy, Light, 0.20, true, ECheck::Timing, Light, TEXT("Attack_D_01"), TEXT("Attack_D_02")},
	{TEXT("LLH_Finisher"), Light, Light, 0.20, true, ECheck::Timing, Heavy, nullptr, TEXT("Attack_B_03_C")},
	{TEXT("HH200_Guard"), Heavy, Heavy, 0.20, false, ECheck::Guard},
	{TEXT("HH200_Evade"), Heavy, Heavy, 0.20, false, ECheck::Evade},
	{TEXT("Light_HitStop"), Light, EAttack::None, 0.0, false, ECheck::Contact},
	{TEXT("HH200_HitStop"), Heavy, Heavy, 0.20, true, ECheck::Contact}
};

class FRun final : public TSharedFromThis<FRun>
{
public:
	explicit FRun(UWorld* InWorld) : World(InWorld) {}

	void Begin()
	{
		UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_COMBO_SMOKE_BEGIN: cases=%d map=/Game/Main"), int32(UE_ARRAY_COUNT(Cases)));
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(AsShared(), &FRun::Tick));
	}

private:
	enum class EStage : uint8 { Menu, Opening, Ready, Swing, Streaming, Lesson, Facing };

	bool Finish(const TCHAR* Error = nullptr)
	{
		if (Combat.IsValid())
		{
			Combat->OnComboStepStarted.RemoveAll(this);
			Combat->OnRecoveryCancelWindowOpened.RemoveAll(this);
		}
		if (Player.IsValid() && Player->GetMesh())
		{
			Player->GetMesh()->VisibilityBasedAnimTickOption = OriginalTickOption;
			if (bDefensePressed && Cases[Index].Check == ECheck::Guard) Player->HandleGuardReleased();
			if (bRetryHeld) HoldRetry(false);
		}
		if (Host.IsValid()) Host->Destroy();
		if (Error)
		{
			UE_LOG(LogAesirWarden, Error,
				TEXT("PLAYER_COMBO_SMOKE_FAIL: case=%s stage=%d t=%.4f press=%.4f steps=%d combo=%.4f player=%s detail=%s"),
				Cases[Index].Name, int32(Stage), Elapsed(), PressAt, Steps, ComboAt,
				Player.IsValid() ? *Player->GetActorLocation().ToCompactString() : TEXT("none"), Error);
		}
		else
		{
			UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_COMBO_SMOKE_PASS: cases=%d guard=cancelled evade=cancelled hitstop=light,heavy"),
				int32(UE_ARRAY_COUNT(Cases)));
		}
		FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
		return false;
	}

	double Elapsed() const { return World.IsValid() ? World->GetTimeSeconds() - StartedSwing : -1.0; }

	bool Guarding() const
	{
		const UAbilitySystemComponent* ASC = Player->GetAbilitySystemComponent();
		return ASC && ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Blocking);
	}

	void Trace(const TCHAR* Event) const
	{
		const UAnimInstance* Anim = Player->GetMesh()->GetAnimInstance();
		const UAnimMontage* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr;
		UE_LOG(LogAesirWarden, Display,
			TEXT("PLAYER_COMBO_SMOKE_EVENT: case=%s event=%s t=%.4f montage=%s pos=%.4f step=%d damage=%d combo=%d cancel=%d guard=%d evade=%d dilation=%.3f"),
			Cases[Index].Name, Event, Elapsed(), *GetNameSafe(Montage), Montage ? Anim->Montage_GetPosition(Montage) : -1.0f,
			Combat->GetCurrentComboIndex(), int32(Combat->IsDamageWindowActive()), int32(Combat->IsComboWindowOpen()),
			int32(Combat->CanCancelRecovery()), int32(Guarding()), int32(Player->IsEvading()), Player->CustomTimeDilation);
	}

	void OnStep(EAttack Type, int32 Step)
	{
		if (Stage != EStage::Swing) return;
		Trace(TEXT("step"));
		const FCase& Test = Cases[Index];
		const EAttack Expected = Steps == 0 ? Test.First : Steps == 1 ? Test.Next : Test.Third;
		if (Step != Steps || Type != Expected)
		{
			bWrongStep = true;
		}
		const TCHAR* Clip = Step == 1 ? Test.SecondClip : Step == 2 ? Test.ThirdClip : nullptr;
		if (Clip)
		{
			const UAnimInstance* Anim = Player->GetMesh()->GetAnimInstance();
			const UAnimMontage* Move = Combat->GetPlayerMove(Clip);
			if (!Move || !Anim || !Anim->Montage_IsPlaying(Move))
			{
				UE_LOG(LogAesirWarden, Error, TEXT("Expected player clip %s at step %d."), Clip, Step);
				bWrongStep = true;
			}
		}
		++Steps;
	}

	void OnRecoveryWindow()
	{
		if (Stage != EStage::Swing) return;
		// Buffered attacks can consume the entire combo window inside this notification.
		if (Steps == 1 && Combat->IsComboWindowOpen()) ComboAt = Elapsed();
		Trace(TEXT("recovery"));
	}

	void Press(EAttack Type) const
	{
		if (Type == Heavy) Player->DoHeavyAttack();
		else Player->DoLightAttack();
	}

	void HoldRetry(bool bHeld)
	{
		if (APlayerController* PC = World.IsValid() ? World->GetFirstPlayerController() : nullptr)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::R, bHeld ? IE_Pressed : IE_Released, 0));
			bRetryHeld = bHeld;
		}
	}

	bool StartSwing()
	{
		if (Combat->IsAttacking() || Player->IsEvading() || Guarding()) return Finish(TEXT("Previous action did not clear."));
		Stage = EStage::Swing;
		StartedSwing = World->GetTimeSeconds();
		Steps = 0;
		SecondWindows = ThirdWindows = 0;
		bThirdPressed = false;
		PressAt = ComboAt = -1.0;
		bWrongStep = bDamage = bCombo = bSawDamage = bDefensePressed = bSawDefense = bHitStop = false;
		Press(Cases[Index].First);
		if (Steps != 1 || bWrongStep || !Combat->IsAttacking()) return Finish(TEXT("First attack did not start with the requested type and step 0."));
		return true;
	}

	bool Swing()
	{
		const FCase& Test = Cases[Index];
		const double T = Elapsed();
		const bool bEvade = Test.Check == ECheck::Evade;
		const bool bDefense = Test.Check == ECheck::Guard || bEvade;
		const bool bContact = Test.Check == ECheck::Contact;
		if (T > 4.0) return Finish(TEXT("Attack never recovered."));
		if (bWrongStep || Steps > Test.ExpectedSteps()) return Finish(TEXT("Unexpected step count, index or attack type."));
		if (Combat->IsDamageWindowActive() != bDamage || Combat->IsComboWindowOpen() != bCombo)
		{
			if (bDamage && !Combat->IsDamageWindowActive() && Steps == 1)
			{
				// Compare with the first uninterrupted heavy swing, allowing one frame of sampling jitter.
				if (Index == 0) HeavyWindowEnd = T;
				if (bDefense && (HeavyWindowEnd <= 0.0 || T + 0.025 < HeavyWindowEnd))
					return Finish(TEXT("Buffered defense shortened the first damage window."));
			}
			// Count rising edges on the live weapon trace, not the authored notify count.
			if (!bDamage && Combat->IsDamageWindowActive())
			{
				if (Steps == 2) ++SecondWindows;
				if (Steps == 3) ++ThirdWindows;
			}
			bDamage = Combat->IsDamageWindowActive();
			bCombo = Combat->IsComboWindowOpen();
			bSawDamage |= bDamage && Steps == 1;
			Trace(TEXT("window"));
		}
		if (Test.Next != EAttack::None && PressAt < 0.0 && T + 0.00001 >= Test.Delay)
		{
			PressAt = T;
			Trace(TEXT("follow_input"));
			if (T > Test.Delay + 0.025) return Finish(TEXT("Input missed its timing tolerance. Run -UseFixedTimeStep -FPS=60."));
			if (!Combat->IsAttacking() || Steps != 1) return Finish(TEXT("The first attack ended before the follow-up input."));
			Press(Test.Next);
		}
		if (Test.WindowsPerClip == 2 && Steps >= 2 && (Steps == 2 ? SecondWindows : ThirdWindows) == 1 &&
			(Combat->CanCancelRecovery() || Combat->IsComboWindowOpen()))
			return Finish(TEXT("Recovery opened between the two contacts of a double sweep."));
		// Buffer the finisher during C01's second contact. Other routes use the open combo window.
		if (Test.Third != EAttack::None && Steps == 2 && !bThirdPressed &&
			(Test.WindowsPerClip == 2 ? (SecondWindows == 2 && bDamage) : bCombo))
		{
			bThirdPressed = true;
			Trace(TEXT("third_input"));
			Press(Test.Third);
		}
		if (bContact && !bHitStop)
		{
			if (!Enemy.IsValid()) return Finish(TEXT("Lost the tutorial opponent before contact."));
			if (Steps > 1) return Finish(TEXT("First attack did not produce both opponent damage and player hitstop."));
			if (Enemy->GetGASHealth() < InitialHealth && Player->CustomTimeDilation < 0.99f)
			{
				bHitStop = true;
				Trace(TEXT("hitstop"));
				UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_COMBO_SMOKE_CONTACT: case=%s target=%s health=%.1f->%.1f t=%.4f"),
					Test.Name, *Enemy->GetName(), InitialHealth, Enemy->GetGASHealth(), T);
				if (Test.First == Light) HoldRetry(true);
			}
		}
		if (bRetryHeld)
		{
			if (!Enemy.IsValid() || Enemy->IsDead() || !Tutorial.IsValid() || !Tutorial->IsActive())
				return Finish(TEXT("Trainer unavailable after the light hit."));
			if (Enemy->GetGASHealth() >= InitialHealth)
			{
				HoldRetry(false);
				Trace(TEXT("trainer_reset"));
			}
			else if (T > 1.60) return Finish(TEXT("Holding R did not restore the trainer before its counter."));
		}
		if (bDefense && !bSawDefense)
		{
			// Press late enough in the active window for the pawn's short evade buffer to
			// reach recovery, but while cancelling the swing is still forbidden.
			if (!bDefensePressed && bDamage && PressAt >= 0.0 && T >= 0.34)
			{
				bDefensePressed = true;
				Trace(bEvade ? TEXT("evade_input") : TEXT("guard_input"));
				if (bEvade) Player->DoEvade();
				else Player->HandleGuardPressed();
				if (!Combat->IsAttacking() || !Combat->IsDamageWindowActive() || Player->IsEvading() || Guarding())
					return Finish(TEXT("Defensive input interrupted the active damage window."));
			}
			if (bDefensePressed && (bEvade ? Player->IsEvading() : Guarding()))
			{
				if (Combat->IsAttacking() || bDamage) return Finish(TEXT("Defense did not cancel recovery cleanly."));
				Trace(bEvade ? TEXT("evade_cancel") : TEXT("guard_cancel"));
				bSawDefense = true;
				bDefensePressed = false;
				if (!bEvade) Player->HandleGuardReleased();
			}
			if (T > 0.90 && !bSawDefense) return Finish(TEXT("Buffered defense did not replace the queued follow-up."));
		}
		if (Test.bChain && ComboAt >= 0.0 && Steps < 2) return Finish(TEXT("Combo window opened without consuming the buffered input."));
		if (Combat->IsAttacking() || bRetryHeld || (bDefense && (!bSawDefense || T < 0.90 || Guarding() || Player->IsEvading()))) return true;
		if (bContact && !bHitStop) return Finish(TEXT("No real damage and hitstop observed."));
		if (!bSawDamage || (Test.Next != EAttack::None && PressAt < 0.0)) return Finish(TEXT("Missing first damage window or follow-up input."));
		if (!bDefense && ComboAt < 0.0) return Finish(TEXT("First combo window did not fire."));
		if (Steps != Test.ExpectedSteps()) return Finish(TEXT("Final step count does not match expected chain."));
		if (Test.Third != EAttack::None)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_COMBO_SMOKE_BRANCH: case=%s second=%d third=%d"),
				Test.Name, SecondWindows, ThirdWindows);
			if (!bThirdPressed || (Test.SecondClip && SecondWindows != Test.WindowsPerClip) || ThirdWindows != Test.WindowsPerClip)
				return Finish(TEXT("Missing finisher input or incorrect number of distinct damage windows."));
		}
		UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_COMBO_SMOKE_CASE_PASS: case=%s desired=%.4f press=%.4f combo=%.4f steps=%d end=%.4f"),
			Test.Name, Test.Delay, PressAt, ComboAt, Steps, T);
		if (Index + 1 == int32(UE_ARRAY_COUNT(Cases))) return Finish();
		++Index;
		if (Cases[Index].Check == ECheck::Contact)
		{
			if (!Host.IsValid()) return StreamLesson();
			Enemy.Reset();
			Stage = EStage::Lesson;
			return true;
		}

		Stage = EStage::Ready;
		if (!Player->TeleportTo(StartPose.GetLocation(), StartPose.Rotator())) return Finish(TEXT("Could not reset the campfire position."));
		Player->GetCharacterMovement()->StopMovementImmediately();
		Player->GetController()->SetControlRotation(StartPose.Rotator());
		return true;
	}

	bool StreamLesson()
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Host = World->SpawnActor<AActor>(Params);
		if (!Host.IsValid()) return Finish(TEXT("Cannot create a temporary streaming source."));
		USceneComponent* Root = NewObject<USceneComponent>(Host.Get());
		Host->SetRootComponent(Root);
		Root->RegisterComponent();
		Host->SetActorLocation(TutorialFloor);
		Source = NewObject<UWorldPartitionStreamingSourceComponent>(Host.Get());
		Source->RegisterComponent();
		Source->EnableStreamingSource();
		Stage = EStage::Streaming;
		return true;
	}

	bool StandOnFloor(const FVector& Floor, const FRotator& Facing)
	{
		FCollisionQueryParams Query(SCENE_QUERY_STAT(PlayerComboFloor), false, Player.Get());
		if (Enemy.IsValid()) Query.AddIgnoredActor(Enemy.Get());
		FHitResult Hit;
		if (!World->LineTraceSingleByChannel(Hit, Floor + FVector::UpVector * 120.0,
			Floor - FVector::UpVector * 160.0, ECC_Pawn, Query) || !Player->GetCharacterMovement()->IsWalkable(Hit))
		{
			return false;
		}
		const double Height = Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		Player->GetCharacterMovement()->StopMovementImmediately();
		Player->GetController()->SetControlRotation(Facing);
		return Player->TeleportTo(Hit.ImpactPoint + FVector::UpVector * (Height + 3.0), Facing);
	}

	bool Lesson()
	{
		if (Stage == EStage::Streaming)
		{
			if (!Source.IsValid()) return Finish(TEXT("Lost the streaming source."));
			if (!Source->IsStreamingCompleted()) return true;
			for (TActorIterator<AAesirCombatTutorial> It(World.Get()); It; ++It) { Tutorial = *It; break; }
			if (!Tutorial.IsValid() || !Tutorial->IsReadyForRetry()) return true;
			if (!StandOnFloor(TutorialFloor, FRotator(0, 30, 0))) return Finish(TEXT("No playable floor at tutorial entrance."));
			Stage = EStage::Lesson;
			return true;
		}
		if (!Tutorial.IsValid() || Tutorial->IsComplete()) return Finish(TEXT("Tutorial unavailable or completed before the contact test."));
		if (!Tutorial->IsActive()) return true;
		if (Stage == EStage::Lesson)
		{
			for (TActorIterator<AAesirEnemyCharacter> It(World.Get()); It; ++It)
			{
				if (!It->ActorHasTag(TEXT("Aesir.TutorialOpponent"))) continue;
				if (Enemy.IsValid()) return Finish(TEXT("Multiple tutorial opponents are active."));
				Enemy = *It;
			}
			const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
			if (!Enemy.IsValid() || !Mode || Mode->GetMatchBoss() == Enemy.Get() || Enemy->ActorHasTag(TEXT("Aesir.MatchBoss")))
			{
				return Finish(TEXT("No unambiguous non-Boss training opponent."));
			}
			const FVector ToTarget = (Enemy->GetActorLocation() - Player->GetActorLocation()).GetSafeNormal2D();
			const double Gap = FMath::Max(110.0, double(Enemy->GetCapsuleComponent()->GetScaledCapsuleRadius()
				+ Player->GetCapsuleComponent()->GetScaledCapsuleRadius()) + 8.0);
			const FVector Feet = Enemy->GetActorLocation() - FVector::UpVector * Enemy->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
			if (ToTarget.IsNearlyZero() || !StandOnFloor(Feet - ToTarget * Gap, ToTarget.Rotation()))
			{
				return Finish(TEXT("Could not face the tutorial opponent on walkable ground."));
			}
			Stage = EStage::Facing;
			return true;
		}
		if (!Enemy.IsValid() || Enemy->IsDead()) return Finish(TEXT("Training opponent was lost before the strike."));
		if (!Player->GetCharacterMovement()->IsMovingOnGround()) return true;
		const FVector Delta = Enemy->GetActorLocation() - Player->GetActorLocation();
		if (Delta.Size2D() > 155.0 || FMath::Abs(Delta.Z) > 85.0) return Finish(TEXT("Training opponent outside contact distance."));
		const FRotator Facing = Delta.GetSafeNormal2D().Rotation();
		Player->SetActorRotation(Facing);
		Player->GetController()->SetControlRotation(Facing);
		InitialHealth = Enemy->GetGASHealth();
		UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_COMBO_SMOKE_TARGET: target=%s delta=%s health=%.1f"),
			*Enemy->GetName(), *Delta.ToCompactString(), InitialHealth);
		return StartSwing();
	}

	bool Tick(float)
	{
		if (!World.IsValid() || World->bIsTearingDown) return Finish(TEXT("Lost Main world."));
		if (FPlatformTime::Seconds() - StartedAt > 110.0) return Finish(TEXT("Timed out in the reported stage."));
		if (!Flow.IsValid())
		{
			for (TActorIterator<AAesirCampfireStart> It(World.Get()); It; ++It) { Flow = *It; break; }
			if (!Flow.IsValid()) return true;
		}
		const EAesirLevelFlowState Phase = Flow->GetFlowState();
		APlayerController* PC = World->GetFirstPlayerController();
		if (Stage == EStage::Menu)
		{
			if (Phase == EAesirLevelFlowState::Uninitialized) return true;
			if (Phase != EAesirLevelFlowState::MainMenu) return Finish(TEXT("Expected a fresh Main menu."));
			if (!PC || !PC->GetPawn()) return true;
			SeatedLocation = PC->GetPawn()->GetActorLocation();
			if (Flow->RequestStartGame()) Stage = EStage::Opening;
			return true;
		}
		if (Stage == EStage::Opening)
		{
			if (Phase == EAesirLevelFlowState::OpeningCinematic) { Flow->SkipOpeningCinematic(); return true; }
			if (!PC || PC->IsMoveInputIgnored() || Phase == EAesirLevelFlowState::MainMenu) return true;
			auto* Pawn = Cast<AAesirPlayerCharacter>(PC->GetPawn());
			if (!Pawn || !Pawn->GetMesh() || !Pawn->GetMesh()->GetAnimInstance()) return Finish(TEXT("Missing real player or animation instance."));
			if (Pawn->GetClass() == AAesirPlayerCharacter::StaticClass() ||
				FVector::DistSquared2D(SeatedLocation, Flow->GetActorLocation()) > FMath::Square(275.0) ||
				FVector::DistSquared2D(Pawn->GetActorLocation(), SeatedLocation) > FMath::Square(5.0))
			{
				return Finish(TEXT("Expected the Main character Blueprint to stay at its campfire seat after skipping."));
			}
			Player = Pawn;
			OriginalTickOption = Pawn->GetMesh()->VisibilityBasedAnimTickOption;
			// A headless run still needs current socket poses for real hit sweeps.
			Pawn->GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			Combat = Pawn->FindComponentByClass<UAesirCombatComponent>();
			if (!Combat.IsValid()) return Finish(TEXT("Player has no combat component."));
			Combat->OnComboStepStarted.AddSP(AsShared(), &FRun::OnStep);
			Combat->OnRecoveryCancelWindowOpened.AddSP(AsShared(), &FRun::OnRecoveryWindow);
			UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_COMBO_SMOKE_PAWN: class=%s"), *Pawn->GetClass()->GetPathName());
			Stage = EStage::Ready;
		}
		if (!Player.IsValid() || !Combat.IsValid() || !PC || PC->GetPawn() != Player.Get() ||
			Phase != EAesirLevelFlowState::Exploration || Flow->GetActiveEncounterBoss())
		{
			return Finish(TEXT("Lost the player or left exploration."));
		}
		if (Stage == EStage::Swing) return Swing();
		if (Stage == EStage::Ready)
		{
			if (!Player->GetCharacterMovement()->IsMovingOnGround()) return true;
			if (Index == 0) StartPose = Player->GetActorTransform();
			return StartSwing();
		}
		return Lesson();
	}

	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AAesirCampfireStart> Flow;
	TWeakObjectPtr<AAesirPlayerCharacter> Player;
	TWeakObjectPtr<UAesirCombatComponent> Combat;
	TWeakObjectPtr<AActor> Host;
	TWeakObjectPtr<UWorldPartitionStreamingSourceComponent> Source;
	TWeakObjectPtr<AAesirCombatTutorial> Tutorial;
	TWeakObjectPtr<AAesirEnemyCharacter> Enemy;
	FVector SeatedLocation = FVector::ZeroVector;
	FTransform StartPose = FTransform::Identity;
	EVisibilityBasedAnimTickOption OriginalTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPose;
	EStage Stage = EStage::Menu;
	const double StartedAt = FPlatformTime::Seconds();
	double StartedSwing = 0.0;
	double PressAt = -1.0;
	double ComboAt = -1.0;
	double HeavyWindowEnd = -1.0;
	float InitialHealth = 0.0f;
	int32 Index = 0;
	int32 Steps = 0;
	int32 SecondWindows = 0;
	int32 ThirdWindows = 0;
	bool bThirdPressed = false;
	bool bWrongStep = false;
	bool bDamage = false;
	bool bCombo = false;
	bool bSawDamage = false;
	bool bDefensePressed = false;
	bool bSawDefense = false;
	bool bRetryHeld = false;
	bool bHitStop = false;
};

TSharedPtr<FRun> ActiveRun;
FAutoConsoleCommandWithWorld RunCommand(
	TEXT("Aesir.Player.ComboSmoke"),
	TEXT("Exercise real Main attack timing, defensive cancels and contact. Use -UseFixedTimeStep -FPS=60."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Standalone ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main"))
		{
			UE_LOG(LogAesirWarden, Error, TEXT("PLAYER_COMBO_SMOKE_FAIL: use standalone /Game/Main."));
			if (!GIsEditor) FPlatformMisc::RequestExitWithStatus(false, 1);
			return;
		}
		if (!ActiveRun.IsValid())
		{
			ActiveRun = MakeShared<FRun>(World);
			ActiveRun->Begin();
		}
	}));
}

#endif
