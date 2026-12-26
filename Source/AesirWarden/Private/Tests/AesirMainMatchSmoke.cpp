// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "InputKeyEventArgs.h"
#include "Abilities/AesirAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "AI/Boss/AesirBossActionComponent.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AI/Boss/AesirBossPolicyClientComponent.h"
#include "AI/Boss/AesirBossTelemetryComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "AnimNotifies/AnimNotify_PlayMontageNotify.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "BrainComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Tests/AesirCompanionSmokeHelpers.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/Button.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/TextBlock.h"
#include "Combat/AesirPoiseComponent.h"
#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "GameplayEffect.h"
#include "GameplayEffectExtension.h"
#include "GameplayTagContainer.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Guid.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/MiscTrace.h"
#include "Services/Boss/AesirBossProcessSubsystem.h"
#include "Tags/AesirGameplayTags.h"
#include "Tests/AesirMainSparringPlayer.h"
#include "Tests/AesirSmokeFrameTimes.h"
#include "UI/AesirCombatResultWidget.h"
#include "UI/AesirMainMenuWidget.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "UnrealClient.h"

namespace AesirMainMatchSmoke
{
class FRun final : public TSharedFromThis<FRun>
{
public:
	FRun(UWorld* InWorld, EAesirMatchResult InExpected, const FString& InCase)
		: World(InWorld), RunCase(InCase), Expected(InExpected), StartedAt(FPlatformTime::Seconds())
	{
	}

	void Begin()
	{
		if (World->GetOutermost()->GetName() != TEXT("/Game/Main"))
		{
			Finish(TEXT("Load /Game/Main for this verification."));
			return;
		}

		const FString RunName = FString::Printf(TEXT("%s-%s"), CaseName(),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits));
		const FString Directory = FPaths::ConvertRelativePathToFull(
			FPaths::ProjectSavedDir() / TEXT("Verification/MainMatch") / RunName);
		if (!IFileManager::Get().MakeDirectory(*Directory, true))
		{
			Finish(TEXT("Cannot create a verification screenshot directory."));
			return;
		}
		Screenshot = Directory / TEXT("Result.png");
		UE_LOG(LogAesirWarden, Display, TEXT("MATCH_MAIN_SMOKE_BEGIN: case=%s screenshot=%s"), CaseName(), *Screenshot);

		FCoreDelegates::OnBeginFrame.AddSP(AsShared(), &FRun::BeginFrame);
		FWorldDelegates::OnWorldTickStart.AddSP(AsShared(), &FRun::BeginWorldTick);
		FWorldDelegates::OnWorldTickEnd.AddSP(AsShared(), &FRun::EndWorldTick);
		FCoreUObjectDelegates::GetPreGarbageCollectDelegate().AddSP(AsShared(), &FRun::BeginGC);
		FCoreUObjectDelegates::GetGarbageCollectStartedDelegate().AddSP(AsShared(), &FRun::BeginMark);
		FCoreUObjectDelegates::PostReachabilityAnalysis.AddSP(AsShared(), &FRun::EndMark);
		FCoreUObjectDelegates::GetPostGarbageCollect().AddSP(AsShared(), &FRun::EndGC);
		FCoreDelegates::OnSyncLoadPackage.AddSP(AsShared(), &FRun::SyncPackage);

		// Match presentation can pause the world. Core ticker still runs and
		// lets us verify the Slate frame and screenshot after the transition.
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(AsShared(), &FRun::Tick));
	}

	bool IsFinished() const { return bFinished; }

private:
	enum class EStage : uint8
	{
		Menu,
		Exploration,
		Combat,
		Result,
		Screenshot
	};

	const TCHAR* CaseName() const { return *RunCase; }

	// FApp's clock advances just after OnBeginFrame, but this test runs in
	// the core ticker after rendering. Report the previous interval, not
	// the world tick that's already finished when the delta becomes visible.
	struct FFrameSample
	{
		uint64 Number = 0;
		uint64 BeginCycles = 0;
		double Start = 0.;
		double WorldStart = 0.;
		double WorldEnd = 0.;
		double GcSeconds = 0.;
		double PreGcSeconds = 0.;
		double MarkSeconds = 0.;
		int32 SyncLoads = 0;
		FString LastPackage;
	};

	FFrameSample CurrentFrame;
	FFrameSample PreviousFrame;
	double GcStartedAt = 0.;
	double MarkStartedAt = 0.;
	uint64 GcStartFrame = 0;
	int32 CombatSyncLoads = 0;

	void StopFrameTracking()
	{
		FCoreDelegates::OnBeginFrame.RemoveAll(this);
		FWorldDelegates::OnWorldTickStart.RemoveAll(this);
		FWorldDelegates::OnWorldTickEnd.RemoveAll(this);
		FCoreUObjectDelegates::GetPreGarbageCollectDelegate().RemoveAll(this);
		FCoreUObjectDelegates::GetGarbageCollectStartedDelegate().RemoveAll(this);
		FCoreUObjectDelegates::PostReachabilityAnalysis.RemoveAll(this);
		FCoreUObjectDelegates::GetPostGarbageCollect().RemoveAll(this);
		FCoreDelegates::OnSyncLoadPackage.RemoveAll(this);
	}

	void BeginFrame()
	{
		PreviousFrame = MoveTemp(CurrentFrame);
		CurrentFrame = {};
		CurrentFrame.Number = GFrameCounter;
		CurrentFrame.BeginCycles = FPlatformTime::Cycles64();
		CurrentFrame.Start = FPlatformTime::Seconds();
	}

	void BeginWorldTick(UWorld* InWorld, ELevelTick, float)
	{
		if (InWorld == World.Get()) CurrentFrame.WorldStart = FPlatformTime::Seconds();
	}

	void EndWorldTick(UWorld* InWorld, ELevelTick, float)
	{
		if (InWorld == World.Get()) CurrentFrame.WorldEnd = FPlatformTime::Seconds();
	}

	void BeginGC()
	{
		GcStartFrame = GFrameCounter;
		GcStartedAt = FPlatformTime::Seconds();
	}
	void BeginMark()
	{
		MarkStartedAt = FPlatformTime::Seconds();
		if (GcStartedAt > 0. && GcStartFrame == GFrameCounter) CurrentFrame.PreGcSeconds += MarkStartedAt - GcStartedAt;
	}
	void EndMark()
	{
		if (MarkStartedAt > 0. && GcStartFrame == GFrameCounter) CurrentFrame.MarkSeconds += FPlatformTime::Seconds() - MarkStartedAt;
		MarkStartedAt = 0.;
	}
	void EndGC()
	{
		// An incremental collection can span frames. Never charge its elapsed wall
		// time (including unrelated ticks) to the frame in which it completed.
		if (GcStartedAt > 0. && GcStartFrame == GFrameCounter) CurrentFrame.GcSeconds += FPlatformTime::Seconds() - GcStartedAt;
		GcStartedAt = 0.;
		MarkStartedAt = 0.;
	}

	void SyncPackage(const FString& Package)
	{
		++CurrentFrame.SyncLoads;
		CurrentFrame.LastPackage = Package;
	}

	void RecordCombatFrame()
	{
		// FApp reports the preceding frame. Keep all samples, including readbacks,
		// and log the frame numbers so a capture can be correlated after the run.
		const double Delta = FApp::GetDeltaTime();
		CombatFrameTimes.Add(Delta);
		if (PreviousFrame.Start > 0. && PreviousFrame.Number + 1 == GFrameCounter)
		{
			CombatSyncLoads += PreviousFrame.SyncLoads;
			if (PreviousFrame.GcSeconds > 0.)
			{
				// Callback intervals include engine bookkeeping. Use Insights for exact event durations.
				UE_LOG(LogAesirWarden, Display,
					TEXT("MATCH_MAIN_SMOKE_GC: frame=%llu gc_ms=%.2f pre_to_start_ms=%.2f start_to_post_reachability_ms=%.2f"),
					PreviousFrame.Number, PreviousFrame.GcSeconds * 1000., PreviousFrame.PreGcSeconds * 1000.,
					PreviousFrame.MarkSeconds * 1000.);
			}
		}
		const auto* Actions = BossController.IsValid() ? BossController->GetBossActionComponent() : nullptr;
		const bool bPhaseTwo = Actions && Actions->IsPhaseTwo();
		if (bPhaseTwo)
		{
			PhaseTwoFrameTimes.Add(Delta);
		}
		if (Delta >= 0.050)
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("MATCH_MAIN_SMOKE_HITCH: case=%s sample_frame=%llu delta_ms=%.2f phase=%d last_capture_request=%llu last_capture_processed=%llu"),
				CaseName(), GFrameCounter, Delta * 1000., bPhaseTwo ? 2 : 1, CaptureRequestFrame, CaptureProcessedFrame);
			const auto& Frame = PreviousFrame;
			if (Frame.Start > 0. && Frame.Number + 1 == GFrameCounter)
			{
				// Wall segments include the previous cap wait. FApp delta instead
				// includes the current wait (sample_wait_ms). Post-world
				// includes viewport rendering, frame sync and the core ticker.
				const bool bTicked = Frame.WorldStart >= Frame.Start && Frame.WorldEnd >= Frame.WorldStart;
				TRACE_BOOKMARK_CYCLES(Frame.BeginCycles, TEXT("Aesir hitch frame %llu (%.2f ms)"), Frame.Number, Delta * 1000.);
				UE_LOG(LogAesirWarden, Display,
					TEXT("MATCH_MAIN_SMOKE_HITCH_TIMING: frame=%llu wall_ms=%.2f sample_wait_ms=%.2f pre_world_ms=%.2f world_ms=%.2f post_world_ms=%.2f gc_ms=%.2f sync_loads=%d last_package=%s"),
					Frame.Number, (CurrentFrame.Start - Frame.Start) * 1000., FApp::GetIdleTime() * 1000.,
					bTicked ? (Frame.WorldStart - Frame.Start) * 1000. : -1.,
					bTicked ? (Frame.WorldEnd - Frame.WorldStart) * 1000. : -1.,
					bTicked ? (CurrentFrame.Start - Frame.WorldEnd) * 1000. : -1.,
					Frame.GcSeconds * 1000., Frame.SyncLoads, Frame.SyncLoads ? *Frame.LastPackage : TEXT("none"));
			}
		}
	}

	void RequestCombatScreenshot(const FString& Path)
	{
		CaptureRequestFrame = GFrameCounter;
		CaptureProcessedFrame = 0;
		CaptureStartedAt = FPlatformTime::Seconds();
		// UE has one pending screenshot slot even when two probes request the same frame.
		if (!CaptureHandle.IsValid())
		{
			CaptureHandle = FScreenshotRequest::OnScreenshotRequestProcessed().AddSP(AsShared(), &FRun::OnCaptureProcessed);
		}
		FScreenshotRequest::RequestScreenshot(Path, true, false);
	}

	void OnCaptureProcessed()
	{
		CaptureProcessedFrame = GFrameCounter;
		FScreenshotRequest::OnScreenshotRequestProcessed().Remove(CaptureHandle);
		CaptureHandle.Reset();
		UE_LOG(LogAesirWarden, Display,
			TEXT("MATCH_MAIN_SMOKE_CAPTURE: case=%s request_frame=%llu processed_frame=%llu request_to_processed_ms=%.2f"),
			CaseName(), CaptureRequestFrame, CaptureProcessedFrame, (FPlatformTime::Seconds() - CaptureStartedAt) * 1000.);
	}

	void ReportCombatPerformance()
	{
		const auto Perf = CombatFrameTimes.Summarize();
		UE_LOG(LogAesirWarden, Display,
			TEXT("MATCH_MAIN_SMOKE_PERF: case=%s frames=%d avg_fps=%.1f avg_frame_ms=%.2f p95_frame_ms=%.2f max_frame_ms=%.2f sync_loads=%d"),
			CaseName(), Perf.Frames, Perf.AverageFps, Perf.AverageMs, Perf.P95Ms, Perf.MaxMs, CombatSyncLoads);
		const auto Phase = PhaseTwoFrameTimes.Summarize();
		if (Phase.Frames > 0)
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("MATCH_MAIN_SMOKE_PHASE_TWO: case=%s frames=%d avg_frame_ms=%.2f p95_frame_ms=%.2f max_frame_ms=%.2f phase_capture=%d"),
				CaseName(), Phase.Frames, Phase.AverageMs, Phase.P95Ms, Phase.MaxMs, bCapturedPhase ? 1 : 0);
		}
	}

	bool IsSparRun() const
	{
		return AesirMainSparring::IsProfile(RunCase);
	}

	bool IsCombatRun() const
	{
		return RunCase == TEXT("BTCombat") ||
			RunCase == TEXT("RLCombat") ||
			RunCase == TEXT("RLFallback") ||
			RunCase == TEXT("RLReengage") ||
			IsSparRun();
	}

	static FString TelemetryEpisodeFile(const FString& InEpisodeId)
	{
		return FPaths::ConvertRelativePathToFull(
			FPaths::ProjectSavedDir() / TEXT("AesirTelemetry/BossEpisodes") /
			(FPaths::MakeValidFileName(InEpisodeId) + TEXT(".json")));
	}

	bool DispatchQuit(UButton* Button, AAesirCombatPrototypeGameMode* GameMode)
	{
		const FWorldContext* Context = GEngine->GetWorldContextFromWorld(World.Get());
		if (IsEngineExitRequested() || !Context || !Context->TravelURL.IsEmpty())
		{
			return Finish(TEXT("Quit verification needs a running game without pending travel."));
		}
		const EAesirLevelFlowState PhaseBefore = Director->GetFlowState();
		const int32 EventsBefore = ResultEvents;
		UE_LOG(LogAesirWarden, Display, TEXT("MATCH_MAIN_SMOKE_QUIT_CLICK: case=%s button=%s"),
			CaseName(), *Button->GetName());
		Button->OnClicked.Broadcast();
		if (!IsEngineExitRequested() || !Context->TravelURL.IsEmpty() ||
			Director->GetFlowState() != PhaseBefore || GameMode->GetMatchResult() != Expected ||
			ResultEvents != EventsBefore)
		{
			return Finish(TEXT("The Quit button did not request engine exit without travel or another result."));
		}
		UE_LOG(LogAesirWarden, Display,
			TEXT("MATCH_MAIN_SMOKE_QUIT: case=%s button=%s result_events=%d engine_exit_requested=true screenshot=%s"),
			CaseName(), *Button->GetName(), ResultEvents, *Screenshot);
		bFinished = true;
		StopFrameTracking();
		GameMode->OnMatchFinished.Remove(MatchFinishedHandle);
		// The button's production handler owns shutdown. Returning stops only our ticker.
		return false;
	}

	bool Finish(const TCHAR* Error = nullptr)
	{
		bFinished = true;
		StopFrameTracking();
		if (CaptureHandle.IsValid())
		{
			FScreenshotRequest::OnScreenshotRequestProcessed().Remove(CaptureHandle);
			CaptureHandle.Reset();
		}
		SparringPlayer.ReleaseGuard();
		if (UAbilitySystemComponent* ASC = ObservedPlayerASC.Get())
		{
			ASC->GetGameplayAttributeValueChangeDelegate(UAesirAttributeSet::GetDamageAttribute()).Remove(DamageSourceHandle);
			ASC->GetGameplayAttributeValueChangeDelegate(UAesirAttributeSet::GetHealthAttribute()).Remove(HealthSourceHandle);
			ASC->OnGameplayEffectAppliedDelegateToSelf.Remove(EffectAppliedHandle);
			if (GuardProbeHandle.IsValid())
			{
				if (auto* Events = ASC->GenericGameplayEventCallbacks.Find(AesirGameplayTags::Event_Player_Guard_Perfect))
					Events->Remove(GuardProbeHandle);
			}
		}
		ObservedPlayerASC.Reset();
		if (AAesirCombatPrototypeGameMode* GameMode = Mode.Get())
		{
			GameMode->OnMatchFinished.Remove(MatchFinishedHandle);
		}
		if (Error)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("MATCH_MAIN_SMOKE_FAIL: case=%s stage=%d detail=%s"),
				CaseName(), static_cast<int32>(Stage), Error);
		}
		else
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("MATCH_MAIN_SMOKE_PASS: case=%s boss=%s episode=%s viewport_count=1 result_events=%d default_focused=true screenshot=%s"),
				CaseName(), *BossName, *EpisodeId, ResultEvents, *Screenshot);
		}
		FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
		return false;
	}


	void OnMatchFinished(EAesirMatchResult Result)
	{
		++ResultEvents;
		ReportedResult = Result;
	}

	void ObserveDamageSource(const FOnAttributeChangeData& Data)
	{
		if (Data.NewValue <= Data.OldValue || Data.NewValue <= 0.0f) return;
		PendingDamage = Data.NewValue;
		PendingDamageContext = Data.GEModData ? Data.GEModData->EffectSpec.GetContext() : FGameplayEffectContextHandle();
		PendingEffect = Data.GEModData ? GetNameSafe(Data.GEModData->EffectSpec.Def.Get()) : TEXT("None");
	}

	void ObserveHealthSource(const FOnAttributeChangeData& Data)
	{
		if (Data.NewValue >= Data.OldValue) return;
		AActor* Boss = Mode.IsValid() ? Mode->GetMatchBoss() : nullptr;
		const float LostHealth = Data.OldValue - Data.NewValue;
		const bool bFromBoss = Boss && PendingDamageContext.GetInstigator() == Boss && PendingDamageContext.GetEffectCauser() == Boss;
		// Fractional preset damage rounds when subtracted from the float health attribute.
		const bool bAttributed = bFromBoss && PendingDamage > 0.0f &&
			FMath::IsNearlyEqual(LostHealth, FMath::Min(PendingDamage, Data.OldValue), 1.e-4f);
		bDamageSourceFailed |= !bAttributed;
		if (bAttributed) VerifiedBossDamage += LostHealth;
		UE_LOG(LogAesirWarden, Display,
			TEXT("MATCH_MAIN_SMOKE_DAMAGE_SOURCE: before=%.1f after=%.1f raw_damage=%.1f instigator=%s causer=%s effect=%s attributed=%s verified_total=%.1f"),
			Data.OldValue, Data.NewValue, PendingDamage, *GetPathNameSafe(PendingDamageContext.GetInstigator()),
			*GetPathNameSafe(PendingDamageContext.GetEffectCauser()), *PendingEffect, bAttributed ? TEXT("true") : TEXT("false"), VerifiedBossDamage);
		PendingDamage = 0.0f;
	}

	void ClearPendingDamage(UAbilitySystemComponent*, const FGameplayEffectSpec& Spec, FActiveGameplayEffectHandle)
	{
		if (Spec.GetContext() == PendingDamageContext && GetNameSafe(Spec.Def.Get()) == PendingEffect) PendingDamage = 0.0f;
	}

	bool BeginMatch(AAesirCombatPrototypeGameMode* GameMode, AAesirCombatPrototypePlayerController* Controller)
	{
		AActor* Boss = GameMode->GetMatchBoss();
		if (!IsValid(Boss)) { return true; }
		APawn* BossPawn = Cast<APawn>(Boss);
		AAesirBossAIController* BossAI = BossPawn ? Cast<AAesirBossAIController>(BossPawn->GetController()) : nullptr;
		if (!IsValid(BossAI)) { return true; }
		const UAesirBossTelemetryComponent* Telemetry = BossAI->GetBossTelemetryComponent();
		if (!Telemetry || Telemetry->IsEpisodeActive())
		{
			return Finish(TEXT("Boss telemetry must remain dormant until the encounter starts."));
		}

		AActor* Loser = Expected == EAesirMatchResult::Victory ? Boss : static_cast<AActor*>(Controller->GetPawn());
		UAbilitySystemComponent* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Loser);
		const FGameplayAttribute HealthAttribute = UAesirAttributeSet::GetHealthAttribute();
		const UAesirHealthComponent* Health = Loser ? Loser->FindComponentByClass<UAesirHealthComponent>() : nullptr;
		if (!ASC || !ASC->HasAttributeSetForAttribute(HealthAttribute) || !Health ||
			Health->IsDead() || ASC->GetNumericAttribute(HealthAttribute) <= 0.0f)
		{
			return Finish(TEXT("The selected actor needs a living initialized GAS health component."));
		}
		if (IsCombatRun())
		{
			auto* Player = Cast<AAesirPlayerCharacter>(Controller->GetPawn());
			const auto* BossCharacter = Cast<ACharacter>(Boss);
			const auto* BossHealth = Boss->FindComponentByClass<UAesirHealthComponent>();
			const UAbilitySystemComponent* BossASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Boss);
			if (!Player || !BossCharacter || !BossHealth || BossHealth->IsDead() ||
				!BossASC || !BossASC->HasAttributeSetForAttribute(HealthAttribute) ||
				!FMath::IsNearlyEqual(ASC->GetNumericAttribute(HealthAttribute), 150.0f))
			{
				return Finish(TEXT("Combat smoke requires live Player (150 HP) and Boss GAS health components."));
			}
			const FVector Forward = Boss->GetActorForwardVector().GetSafeNormal2D();
			bool bPlaced = false;
			float PlacementDistance = FParse::Param(FCommandLine::Get(), TEXT("AesirExecutionProbe")) ? 145.f : 180.f;
			if (IsSparRun())
			{
				bPlaced = AesirMainSparring::PlacePlayer(Player, BossCharacter, PlacementDistance);
			}
			else if (RunCase == TEXT("RLReengage"))
			{
				const float PlayerHalfHeight = Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
				const float BossHalfHeight = BossCharacter->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
				FCollisionQueryParams GroundTraceParams(SCENE_QUERY_STAT(AesirReengageGround), false);
				GroundTraceParams.AddIgnoredActor(Boss);
				GroundTraceParams.AddIgnoredActor(Player);

				for (const float CandidateDistance : { 960.0f, 980.0f, 1000.0f, 950.0f })
				{
					for (const float YawDeg : { 0.0f, 15.0f, -15.0f, 30.0f, -30.0f, 45.0f, -45.0f, 60.0f, -60.0f, 90.0f, -90.0f, 120.0f, -120.0f, 150.0f, -150.0f, 180.0f })
					{
						const FVector Dir = Forward.RotateAngleAxis(YawDeg, FVector::UpVector).GetSafeNormal2D();
						FVector Candidate = Boss->GetActorLocation() + Dir * CandidateDistance;
						FHitResult GroundHit;
						if (World->LineTraceSingleByChannel(
							GroundHit,
							Candidate + FVector(0.0f, 0.0f, 600.0f),
							Candidate - FVector(0.0f, 0.0f, 600.0f),
							ECC_WorldStatic,
							GroundTraceParams))
						{
							Candidate.Z = GroundHit.ImpactPoint.Z + PlayerHalfHeight + 2.0f;
						}
						else
						{
							Candidate.Z += PlayerHalfHeight - BossHalfHeight;
						}
						if (!Player->TeleportTo(Candidate, (-Dir).Rotation()))
						{
							continue;
						}
						const float Dist3D = FVector::Dist(Boss->GetActorLocation(), Player->GetActorLocation());
						if (Dist3D > 920.0f && BossAI->LineOfSightTo(Player))
						{
							bPlaced = true;
							PlacementDistance = Dist3D;
							break;
						}
					}
					if (bPlaced)
					{
						break;
					}
				}
			}
			else
			{
				FVector CombatStart = Boss->GetActorLocation() + Forward * PlacementDistance;
				CombatStart.Z += Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
					- BossCharacter->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
				bPlaced = Player->TeleportTo(CombatStart, (-Forward).Rotation());
			}
			if (!bPlaced)
			{
				return Finish(TEXT("Collision or missing line of sight prevented placement at the Boss encounter test position."));
			}
			if (RunCase == TEXT("RLReengage"))
			{
				ReengageInitialBossLocation = Boss->GetActorLocation();
				ReengageInitialDistance = FVector::Dist(Boss->GetActorLocation(), Player->GetActorLocation());
				ReengageMinDistance = ReengageInitialDistance;
				ReengageMaxBossDisplacement = 0.0f;
				bObservedCrossedBelow900 = false;
				bObservedCloseAreaSkill = false;
			}
			Controller->SetControlRotation((-Forward).Rotation());
			InitialPlayerHealth = ASC->GetNumericAttribute(HealthAttribute);
			InitialBossHealth = BossASC->GetNumericAttribute(HealthAttribute);
			if (!FMath::IsNearlyEqual(InitialPlayerHealth, 150.0f) || InitialBossHealth <= 0.0f)
			{
				return Finish(TEXT("The combat placement changed the fighters' initial GAS health."));
			}
			ObservedPlayerASC = ASC;
			// Direct combat fixtures bypass the arena gate which normally moves both fighters.
			if (FParse::Param(FCommandLine::Get(), TEXT("AesirTeamProbe")))
			{
				bool bPlacedAlice = false;
				for (TActorIterator<AAesirCompanionCharacter> It(World.Get()); It; ++It)
				{
					if (It->GetCompanionId() != FName(TEXT("companion.alice")) || !It->GetController()) continue;
					FVector Spawn;
					bPlacedAlice = AesirCompanionSmoke::FindNavLocationAround(World.Get(), Boss->GetActorLocation(),
						420.f, 510.f, Boss->GetActorRightVector(), It->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(),
						{*It, Boss, Player}, Spawn) && It->TeleportTo(Spawn, (Boss->GetActorLocation() - Spawn).Rotation());
					break;
				}
				if (!bPlacedAlice) return Finish(TEXT("Failed to place Alice near the encounter."));
				UE_LOG(LogAesirWarden, Display, TEXT("TEAM_PROBE_READY: placed Alice near Boss"));
			}
			DamageSourceHandle = ASC->GetGameplayAttributeValueChangeDelegate(UAesirAttributeSet::GetDamageAttribute())
				.AddSP(AsShared(), &FRun::ObserveDamageSource);
			HealthSourceHandle = ASC->GetGameplayAttributeValueChangeDelegate(HealthAttribute)
				.AddSP(AsShared(), &FRun::ObserveHealthSource);
			EffectAppliedHandle = ASC->OnGameplayEffectAppliedDelegateToSelf.AddSP(AsShared(), &FRun::ClearPendingDamage);
			UE_LOG(LogAesirWarden, Display,
				TEXT("MATCH_MAIN_SMOKE_COMBAT_SETUP: case=%s player=%s boss=%s distance=%.1f player_hp=%.1f boss_hp=%.1f test_placement=true"),
				CaseName(), *Player->GetActorLocation().ToCompactString(), *Boss->GetActorLocation().ToCompactString(),
				PlacementDistance, ASC->GetNumericAttribute(HealthAttribute), BossHealth->GetCurrentHealth());
		}
		if (!Director->BeginBossCombat(Boss) || Director->GetFlowState() != EAesirLevelFlowState::BossCombat)
		{
			return Finish(TEXT("Main cannot begin the designated Boss encounter."));
		}
		if (FParse::Param(FCommandLine::Get(), TEXT("AesirGuardFeedbackProbe")))
		{
			UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>();
			APawn* Defender = Controller->GetPawn();
			if (!Feedback || !Defender)
			{
				return Finish(TEXT("Guard feedback requires the local pawn and combat feedback subsystem."));
			}

			// Exercise all resolved guard outcomes independently of which attacks the live Boss selects.
			FAesirCombatImpactEvent Event;
			Event.Attacker = Boss;
			Event.Target = Defender;
			Event.ImpactLocation = Defender->GetActorLocation() + FVector(0.0, 0.0, 70.0);
			Event.ImpactNormal = (Boss->GetActorLocation() - Defender->GetActorLocation()).GetSafeNormal();
			Event.ImpactType = EAesirCombatImpactType::Blocked;
			Feedback->TriggerCombatImpact(Event);
			Event.ImpactType = EAesirCombatImpactType::PerfectGuard;
			Feedback->TriggerCombatImpact(Event);
			Event.ImpactType = EAesirCombatImpactType::GuardBroken;
			Feedback->TriggerCombatImpact(Event);
		}
		BossController = BossAI;
		CombatFrameTimes.Reset();
		CombatSyncLoads = 0;
		PhaseTwoFrameTimes.Reset();
		RecordCombatFrame();
		BossName = Boss->GetPathName();
		EpisodeId = Telemetry->GetEpisodeSummary().EpisodeId;
		InitialEpisodeId = EpisodeId;
		if (!Telemetry->IsEpisodeActive() || EpisodeId.IsEmpty())
		{
			return Finish(TEXT("The active Boss episode has no identity."));
		}
		UE_LOG(LogAesirWarden, Display, TEXT("MATCH_MAIN_SMOKE_ENCOUNTER: case=%s boss=%s loser=%s episode=%s"),
			CaseName(), *BossName, *Loser->GetPathName(), *EpisodeId);
		if (IsCombatRun())
		{
			const EAesirBossPolicySource StartedSource = Telemetry->GetEpisodeSummary().PolicySource;
			const UBrainComponent* Brain = BossAI->GetBrainComponent();
			const UAesirBossPolicyClientComponent* Policy = BossAI->GetBossPolicyClientComponent();
			if (RunCase == TEXT("BTCombat"))
			{
				if (StartedSource != EAesirBossPolicySource::BehaviorTree || !Brain || !Brain->IsRunning())
				{
					return Finish(TEXT("BTCombat requires the authored Behavior Tree policy."));
				}
			}
			else if (RunCase == TEXT("RLCombat") || RunCase == TEXT("RLFallback") || RunCase == TEXT("RLReengage"))
			{
				if (StartedSource != EAesirBossPolicySource::ReinforcementLearning || !Policy || !Policy->IsRunning())
				{
					return Finish(TEXT("RL smoke requires an active Reinforcement Learning Boss policy client."));
				}
			}
			else
			{
				const bool bValidSparPolicy =
					(StartedSource == EAesirBossPolicySource::BehaviorTree && Brain && Brain->IsRunning()) ||
					(StartedSource == EAesirBossPolicySource::ReinforcementLearning && Policy && Policy->IsRunning());
				if (!bValidSparPolicy)
				{
					return Finish(TEXT("Spar combat requires either a running Behavior Tree or RL policy client."));
				}
			}
			InitialPolicySource = StartedSource;
			// Only the half-health fixture can be combined with the sparring player.
			// Defense and execution probes would compete with its own inputs.
			const bool bHalfHealth = FParse::Param(FCommandLine::Get(), TEXT("AesirHalfHealthProbe"));
			if (RunCase == TEXT("BTCombat") || RunCase == TEXT("RLCombat") || (IsSparRun() && bHalfHealth))
			{
				bProbeReturnCounter = FParse::Param(FCommandLine::Get(), TEXT("AesirCounterReturnProbe"));
				bProbeCounter = bProbeReturnCounter || FParse::Param(FCommandLine::Get(), TEXT("AesirCounterProbe"));
				bProbeHalfHealth = bHalfHealth;
				bProbeEvade = FParse::Param(FCommandLine::Get(), TEXT("AesirEvadeProbe"));
				bProbeExecution = FParse::Param(FCommandLine::Get(), TEXT("AesirExecutionProbe"));
				if (int(bProbeCounter) + int(bProbeHalfHealth) + int(bProbeEvade) + int(bProbeExecution) > 1)
					return Finish(TEXT("Use one encounter fixture per run."));
				if (bProbeExecution)
				{
					ExecutionFraction = FParse::Param(FCommandLine::Get(), TEXT("AesirExecutionAlternate")) ? 0.12f : 0.20f;
					Expected = EAesirMatchResult::Victory;
				}
				if (bProbeHalfHealth)
				{
					auto* BossASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Boss);
					const float Half = InitialBossHealth * 0.5f;
					BossASC->SetNumericAttributeBase(HealthAttribute, Half);
					if (!FMath::IsNearlyEqual(BossASC->GetNumericAttribute(HealthAttribute), Half))
						return Finish(TEXT("Could not set up the half-health encounter."));
					UE_LOG(LogAesirWarden, Display, TEXT("BOSS_HALF_HEALTH_FIXTURE: hp=%.1f"), Half);
				}
			}
			CombatStartedAt = FPlatformTime::Seconds();
			if (IsSparRun())
			{
				bCaptureFinisher = FParse::Param(FCommandLine::Get(), TEXT("AesirCaptureFinisher"));
				int32 Seed = 1001;
				FParse::Value(FCommandLine::Get(), TEXT("AesirSparSeed="), Seed);
				SparringPlayer.Begin(RunCase, Seed, CombatStartedAt);
			}
			DeathFrame = GFrameCounter;
			Stage = EStage::Combat;
			return true;
		}

		// Exercise the actual character GAS delegate and match adjudication. A
		// direct match/Flow setter would bypass the death path being verified.
		DeathFrame = GFrameCounter;
		ASC->SetNumericAttributeBase(HealthAttribute, 0.0f);
		if (!Health->IsDead() || ASC->GetNumericAttribute(HealthAttribute) > 0.0f)
		{
			return Finish(TEXT("The GAS health change did not reach the character health component."));
		}
		if (GameMode->GetMatchResult() != EAesirMatchResult::None || ResultEvents != 0)
		{
			return Finish(TEXT("The result was published before the death frame ended."));
		}
		Stage = EStage::Result;
		return true;
	}

	void CountPerfectGuard(const FGameplayEventData*)
	{
		++GuardEvents;
	}

	// Exercise guard or forward evade followed by light against the first heavy attack.
	// Read the montage notify so this also works if its windup changes.
	void ProbeCounter(AAesirPlayerCharacter& Player, const ACharacter& Boss, float BossHP)
	{
		if (bCounterHit) return;
		const bool bReady = bProbeEvade ? Player.HasEvadeCounterWindow() : Player.HasGuardCounterWindow();
		if (!bDefensePressed)
		{
			const auto* Combat = Boss.FindComponentByClass<UAesirCombatComponent>();
			if (!Combat || Combat->GetCurrentAttackType() != EAesirAttackType::Heavy) return;
			UAnimInstance* Anim = Boss.GetMesh()->GetAnimInstance();
			const auto* Instance = Anim ? Anim->GetActiveMontageInstance() : nullptr;
			if (!Instance || !Instance->Montage) return;
			int32 Swing = 0;
			for (const auto& Event : Instance->Montage->Notifies)
			{
				const auto* Window = Cast<UAnimNotify_PlayMontageNotifyWindow>(Event.NotifyStateClass.Get());
				if (!Window || Window->GetNotifyName() != TEXT("AttackWindow")) continue;
				// Combo5's first guard keeps the attack alive. Only the return
				// strike exercises cancellation from inside the contact callback.
				if (bProbeReturnCounter && Swing++ == 0) continue;
				const float Lead = Event.GetTriggerTime() - Instance->GetPosition();
				// The contact window starts at the edge of the sweep. Aim for
				// 120 ms before its centre so the 200 ms guard spans blade contact.
				const float GuardLead = FMath::Max(.04f, .12f - .5f * Event.GetDuration());
				if (Lead > 0.f && Lead <= (bProbeEvade ? 0.09f : GuardLead))
				{
					bDefensePressed = true;
					if (bProbeEvade)
					{
						Player.AddMovementInput(Player.GetActorForwardVector(), 1.f, true);
						Player.DoEvade();
						UE_LOG(LogAesirWarden, Display, TEXT("COUNTER_PROBE_EVADE: lead=%.3f"), Lead);
					}
					else
					{
						if (auto* ASC = ObservedPlayerASC.Get())
						{
							GuardProbeHandle = ASC->GenericGameplayEventCallbacks.FindOrAdd(
								AesirGameplayTags::Event_Player_Guard_Perfect).AddSP(AsShared(), &FRun::CountPerfectGuard);
						}
						Player.HandleGuardPressed();
						UE_LOG(LogAesirWarden, Display, TEXT("COUNTER_PROBE_GUARD: lead=%.3f"), Lead);
					}
				}
				return;
			}
		}
		else if (!bCounterPressed && bReady)
		{
			if (CounterReadyAt < 0.0)
			{
				if (bProbeReturnCounter)
				{
					const auto* Enemy = Cast<AAesirEnemyCharacter>(&Boss);
					bGuardInterrupted = Enemy && Enemy->IsStunned() && !Enemy->IsAttacking();
				}
				CounterReadyAt = World->GetTimeSeconds();
				RequestCombatScreenshot(bProbeEvade ? TEXT("EvadeCounter") : TEXT("GuardCounter"));
			}
			if (World->GetTimeSeconds() - CounterReadyAt < (bProbeEvade ? 0.1 : 0.24)) return;
			CounterStartHP = BossHP;
			bCounterPressed = true;
			Player.DoLightAttack();
			if (!bProbeEvade) Player.HandleGuardReleased();
			CounterStartTime = World->GetTimeSeconds();
		}
		else if (bCounterPressed && !bReady && World->GetTimeSeconds() - CounterStartTime < 1.0 &&
			BossHP < CounterStartHP)
		{
			bCounterHit = true;
			UE_LOG(LogAesirWarden, Display, TEXT("COUNTER_PROBE_CONTACT: hp=%.1f->%.1f window=consumed"), CounterStartHP, BossHP);
		}
	}

	bool ObserveCombat(AAesirCombatPrototypeGameMode* GameMode, AAesirCombatPrototypePlayerController* Controller)
	{
		if (GameMode->GetMatchResult() != EAesirMatchResult::None)
		{
			if ((bProbeCounter || bProbeEvade) && !bCounterHit)
				return Finish(TEXT("Defense followed by light did not land a counter."));
			if (bProbeReturnCounter && !bGuardInterrupted)
				return Finish(TEXT("Guarding the second heavy strike did not interrupt the boss."));
			if (bProbeCounter && GuardEvents != 1)
				return Finish(TEXT("One guarded heavy strike must send exactly one perfect guard event."));
			if (bProbeExecution && !bExecutionPressed)
				return Finish(TEXT("Fight ended before heavy input."));
			SparringPlayer.ReleaseGuard();
			Stage = EStage::Result;
			return VerifyResult(GameMode, Controller);
		}
		const auto* BossAI = BossController.Get();
		const auto* Telemetry = BossAI ? BossAI->GetBossTelemetryComponent() : nullptr;
		const auto* Policy = BossAI ? BossAI->GetBossPolicyClientComponent() : nullptr;
		const APawn* Player = Controller->GetPawn();
		const auto* PlayerHealth = Player ? Player->FindComponentByClass<UAesirHealthComponent>() : nullptr;
		const auto* Boss = GameMode->GetMatchBoss();
		const auto* BossHealth = Boss ? Boss->FindComponentByClass<UAesirHealthComponent>() : nullptr;
		if (!Telemetry || !Telemetry->IsEpisodeActive() || !Policy || !PlayerHealth || !BossHealth ||
			Director->GetFlowState() != EAesirLevelFlowState::BossCombat)
		{
			return Finish(TEXT("The live encounter lost a fighter, telemetry or its combat phase."));
		}
		if (bProbeExecution && ExecutionReadyAt < 0.0 && Telemetry->GetEpisodeSummary().AcceptedActionCount > 0)
		{
			// Reproduce an opening after a stagger. A single real heavy hit must finish the encounter.
			auto* BossASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GameMode->GetMatchBoss());
			auto* Combat = Boss->FindComponentByClass<UAesirCombatComponent>();
			if (!BossASC || !Combat) return Finish(TEXT("Missing execution target components."));
			// Let the first streamed frames settle before the weapon sweep.
			Combat->ApplyCounterStagger(3.f);
			BossASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), InitialBossHealth * ExecutionFraction);
			ExecutionReadyAt = World->GetTimeSeconds();
			UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_PROBE_READY: hp=%.1f"), BossHealth->GetCurrentHealth());
		}
		if (bProbeExecution && !bExecutionPressed && ExecutionReadyAt >= 0.0 && World->GetTimeSeconds() - ExecutionReadyAt >= 1.35)
		{
			if (!FMath::IsNearlyEqual(BossHealth->GetCurrentHealth(), InitialBossHealth * ExecutionFraction))
				return Finish(TEXT("Boss took damage before execution input."));
			bExecutionPressed = true;
			CastChecked<AAesirPlayerCharacter>(Controller->GetPawn())->DoHeavyAttack();
			UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_PROBE_HEAVY: hp=%.1f"), BossHealth->GetCurrentHealth());
		}
		if (bProbeCounter || bProbeEvade)
		{
			ProbeCounter(*CastChecked<AAesirPlayerCharacter>(Controller->GetPawn()),
				*CastChecked<ACharacter>(Boss), BossHealth->GetCurrentHealth());
		}
		if (bCapturePhase && !bCapturedPhase && BossAI->GetBossActionComponent() &&
			BossAI->GetBossActionComponent()->IsPhaseTwo())
		{
			if (PhaseCaptureAt < 0.) PhaseCaptureAt = World->GetTimeSeconds() + .6;
			else if (World->GetTimeSeconds() >= PhaseCaptureAt)
			{
				const auto* Enemy = Cast<AAesirEnemyCharacter>(Boss);
				if (Enemy && (Enemy->IsStunned() || Enemy->IsDodging() || Enemy->IsDefending() || Enemy->IsExecutingMovementAction()))
					PhaseCaptureAt = World->GetTimeSeconds() + .38;
				else
				{
					RequestCombatScreenshot(FPaths::GetPath(Screenshot) / TEXT("PhaseTwo.png"));
					bCapturedPhase = true;
				}
			}
		}
		// Preserve the dedicated half-health probe's low-HP image when run on its own.
		if (bProbeHalfHealth && !bCapturePhase && PlayerHealth->GetCurrentHealth() > 0.f &&
			PlayerHealth->GetCurrentHealth() <= InitialPlayerHealth * 0.30f)
		{
			if (LowHealthAt < 0.0) LowHealthAt = World->GetTimeSeconds();
			if (World->GetTimeSeconds() - LowHealthAt > 0.35)
			{
				RequestCombatScreenshot(TEXT("PhaseTwo"));
				bCapturedPhase = true;
				bProbeHalfHealth = false;
			}
		}
		const FAesirBossEpisodeSummary Summary = Telemetry->GetEpisodeSummary();
		const bool bBrainRunning = BossAI->GetBrainComponent() && BossAI->GetBrainComponent()->IsRunning();
		if (RunCase == TEXT("RLFallback"))
		{
			if (Summary.PolicySource == EAesirBossPolicySource::Fallback)
			{
				if (!bObservedFallback)
				{
					if (Summary.EpisodeId.IsEmpty() || Summary.EpisodeId == InitialEpisodeId || !bBrainRunning || Policy->IsRunning())
					{
						return Finish(TEXT("RLFallback transitioned without a fresh BT fallback episode or still left RL polling running."));
					}
					if (auto* Host = World->GetGameInstance()->GetSubsystem<UAesirBossProcessSubsystem>();
						Host && Host->bHoldReadinessForSmoke)
					{
						const double Delay = FPlatformTime::Seconds() - CombatStartedAt;
						if (Delay < 1.9 || Delay > 5.0 || Host->GetState() != EAesirBossProcessState::Starting)
							return Finish(TEXT("Expected bounded startup wait before BT takeover."));
						Host->bHoldReadinessForSmoke = false;
						UE_LOG(LogAesirWarden, Display, TEXT("MATCH_MAIN_SMOKE_EARLY_BT: elapsed_ms=%.1f"), Delay * 1000.0);
					}
					bObservedFallback = true;
					EpisodeId = Summary.EpisodeId;
					UE_LOG(LogAesirWarden, Display, TEXT("MATCH_MAIN_SMOKE_FALLBACK: initial_episode=%s fallback_episode=%s"),
						*InitialEpisodeId, *EpisodeId);
				}
			}
			else if (bObservedFallback || Summary.PolicySource != EAesirBossPolicySource::ReinforcementLearning)
			{
				return Finish(TEXT("RLFallback observed an invalid policy source transition."));
			}
		}
		else if (InitialPolicySource == EAesirBossPolicySource::ReinforcementLearning)
		{
			if (Policy->IsWaitingForStartup())
			{
				if (auto* Host = World->GetGameInstance()->GetSubsystem<UAesirBossProcessSubsystem>();
					Host && Host->bHoldReadinessForSmoke)
				{
					Host->bHoldReadinessForSmoke = false;
					UE_LOG(LogAesirWarden, Display, TEXT("MATCH_MAIN_SMOKE_EARLY_RL: releasing readiness"));
				}
			}
			if (Summary.PolicySource != EAesirBossPolicySource::ReinforcementLearning || !Policy->IsRunning())
			{
				return Finish(TEXT("Unexpected fallback or policy stop occurred while verifying live RL combat."));
			}
		}
		else if (Summary.PolicySource != EAesirBossPolicySource::BehaviorTree || !bBrainRunning)
		{
			return Finish(TEXT("Behavior Tree stopped unexpectedly during live BT combat."));
		}

		if (RunCase == TEXT("RLReengage"))
		{
			const float CurrentDistance = FVector::Dist(Boss->GetActorLocation(), Player->GetActorLocation());
			ReengageMinDistance = FMath::Min(ReengageMinDistance, CurrentDistance);
			ReengageMaxBossDisplacement = FMath::Max(
				ReengageMaxBossDisplacement,
				static_cast<float>(FVector::Dist2D(Boss->GetActorLocation(), ReengageInitialBossLocation)));
			if (CurrentDistance < 900.0f)
			{
				bObservedCrossedBelow900 = true;
			}
			const UAesirBossActionComponent* ActionComp = BossAI->GetBossActionComponent();
			if (bObservedCrossedBelow900 && CurrentDistance <= 900.0f && ActionComp &&
				ActionComp->IsActionActive(EAesirBossAction::UnblockableAreaSkill))
			{
				bObservedCloseAreaSkill = true;
			}
			if (bObservedCrossedBelow900 && ReengageMaxBossDisplacement >= 100.0f && bObservedCloseAreaSkill)
			{
				BossController->StopBossForMatchResult(EAesirBossEpisodeResult::Aborted);
				const FAesirBossEpisodeSummary FinalSummary = Telemetry->GetEpisodeSummary();
				const FString EpisodeFile = TelemetryEpisodeFile(EpisodeId);
				if (FinalSummary.DecisionCount <= 0 || FinalSummary.AcceptedActionCount <= 0 ||
					bDamageSourceFailed || IFileManager::Get().FileSize(*EpisodeFile) <= 0)
				{
					return Finish(TEXT("RLReengage completed without exported telemetry or accepted decisions."));
				}
				UE_LOG(LogAesirWarden, Display,
					TEXT("MATCH_MAIN_SMOKE_REENGAGE: initial_distance=%.1f min_distance=%.1f boss_moved=%.1f decisions=%d accepted=%d rejected=%d episode=%s"),
					ReengageInitialDistance, ReengageMinDistance, ReengageMaxBossDisplacement,
					FinalSummary.DecisionCount, FinalSummary.AcceptedActionCount, FinalSummary.RejectedActionCount, *EpisodeId);
				UE_LOG(LogAesirWarden, Display,
					TEXT("MATCH_MAIN_SMOKE_COMBAT_END: case=RLReengage episode=%s policy_source=%d policy_id=%s decisions=%d accepted=%d rejected=%d damage_dealt=%.1f damage_received=%.1f verified_boss_damage=%.1f telemetry=%s"),
					*EpisodeId, static_cast<int32>(FinalSummary.PolicySource), *FinalSummary.PolicyIdentifier,
					FinalSummary.DecisionCount, FinalSummary.AcceptedActionCount, FinalSummary.RejectedActionCount,
					FinalSummary.DamageDealt, FinalSummary.DamageReceived, VerifiedBossDamage, *EpisodeFile);
				ReportCombatPerformance();
				return Finish();
			}
		}

		if (!bPunishLanded && FParse::Param(FCommandLine::Get(), TEXT("AesirPunishProbe")))
		{
			const auto* Poise = Boss->FindComponentByClass<UAesirPoiseComponent>();
			if (!Poise) return Finish(TEXT("Boss is missing poise for the follow-up test."));
			if (PunishPressedAt < 0.0 && Poise->IsCounterWindowOpen())
			{
				RequestCombatScreenshot(TEXT("BladeOpening"));
				PunishPressedAt = World->GetTimeSeconds();
				PunishHealth = BossHealth->GetCurrentHealth();
				CastChecked<AAesirPlayerCharacter>(Controller->GetPawn())->DoLightAttack();
				UE_LOG(LogAesirWarden, Display, TEXT("PUNISH_PROBE_LIGHT: hp=%.1f"), PunishHealth);
			}
			else if (PunishPressedAt >= 0.0)
			{
				if (World->GetTimeSeconds() - PunishPressedAt >= 1.2)
					return Finish(TEXT("Light attack missed the opening."));
				if (!Poise->IsCounterWindowOpen() && BossHealth->GetCurrentHealth() < PunishHealth)
				{
					bPunishLanded = true;
					UE_LOG(LogAesirWarden, Display, TEXT("PUNISH_PROBE_HIT: hp=%.1f"), BossHealth->GetCurrentHealth());
				}
			}
		}

		if (IsSparRun())
			SparringPlayer.Tick(GameMode->GetMatchBoss(), Controller);

		const double Now = FPlatformTime::Seconds();
		if (Now - LastCombatReportAt >= 10.0)
		{
			LastCombatReportAt = Now;
			UE_LOG(LogAesirWarden, Display,
				TEXT("MATCH_MAIN_SMOKE_COMBAT: case=%s elapsed=%.1f player_hp=%.1f boss_hp=%.1f distance=%.1f decisions=%d accepted=%d rejected=%d damage_dealt=%.1f damage_received=%.1f policy_source=%d brain_running=%d policy_running=%d"),
				CaseName(), Now - CombatStartedAt, PlayerHealth->GetCurrentHealth(), BossHealth->GetCurrentHealth(),
				Boss->GetDistanceTo(Player), Summary.DecisionCount, Summary.AcceptedActionCount,
				Summary.RejectedActionCount, Summary.DamageDealt, Summary.DamageReceived,
				static_cast<int32>(Summary.PolicySource), bBrainRunning ? 1 : 0, Policy->IsRunning() ? 1 : 0);
		}
		const double CombatLimitSeconds = (RunCase == TEXT("RLReengage")) ? 45.0 : 180.0;
		return Now - CombatStartedAt > CombatLimitSeconds
			? Finish(TEXT("Combat smoke did not reach a natural terminal result within the combat time limit; inspect combat progress and telemetry."))
			: true;
	}

	void CaptureFinisherFrame(const TCHAR* Name) const
	{
		const FString Path = bCaptureFinisher ? FPaths::GetPath(Screenshot) / (FString(Name) + TEXT(".png")) : FString(Name);
		FScreenshotRequest::RequestScreenshot(Path, true, false);
	}

	bool VerifyResult(AAesirCombatPrototypeGameMode* GameMode, AAesirCombatPrototypePlayerController* Controller)
	{
		if (GameMode->IsPresentingVictory() && !GameMode->IsPresentingExecution())
		{
			if (GameMode->GetMatchResult() != EAesirMatchResult::Victory || ResultEvents ||
				Controller->GetCombatResultWidget())
				return Finish(TEXT("Victory shot overlapped a result page or a non-victory state."));
			if (GameMode->IsAwaitingExecution())
			{
				APawn* Pawn = Controller->GetPawn();
				if (!GameMode->IsExecutionReady())
				{
					if (GameMode->ConfirmExecution()) return Finish(TEXT("Finisher accepted before the prompt."));
					const FVector Delta = GameMode->GetMatchBoss()->GetActorLocation() - Pawn->GetActorLocation();
					if (Delta.Size2D() > 165.) Pawn->AddMovementInput(Delta.GetSafeNormal2D(), 1.f, true);
				}
				else if (PromptAt < 0.)
				{
					PromptAt = World->GetTimeSeconds();
					if (bProbeExecution || bProbeVictory || bCaptureFinisher)
						CaptureFinisherFrame(TEXT("ExecutionReady"));
				}
				else if (!bPressedOne && World->GetTimeSeconds() - PromptAt >= (bWaitForKneel ? 5.5 : .55))
				{
					bPressedOne = true;
					UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_PROBE_CONFIRM key=1"));
					Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::One, IE_Pressed, 1.f));
				}
			}
			return true;
		}
		if (GameMode->IsPresentingExecution())
		{
			if (ResultEvents != 0) return Finish(TEXT("Results appeared before the execution ended."));
			if (ExecutionStartedAt < 0.0)
			{
				if (!bPressedOne || GameMode->ConfirmExecution()) return Finish(TEXT("Expected exactly one confirmed execution."));
				Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::One, IE_Released, 0.f));
				ExecutionStartedAt = World->GetTimeSeconds();
			}
			if ((bProbeExecution || bCaptureFinisher) && !bCapturedLift && World->GetTimeSeconds() - ExecutionStartedAt >= 2.5)
			{
				CaptureFinisherFrame(TEXT("ExecutionLift"));
				bCapturedLift = true;
			}
			if ((bProbeExecution || bCaptureFinisher) && !bCapturedFall && World->GetTimeSeconds() - ExecutionStartedAt >= 3.56)
			{
				CaptureFinisherFrame(TEXT("ExecutionFall"));
				bCapturedFall = true;
			}
			if ((bProbeExecution || bCaptureFinisher) && !bCapturedExecution && World->GetTimeSeconds() - ExecutionStartedAt >= 0.65)
			{
				CaptureFinisherFrame(TEXT("Execution"));
				bCapturedExecution = true;
			}
			return true;
		}
		if (bProbeExecution && !bCapturedExecution) return Finish(TEXT("Missing execution presentation."));
		if (GameMode->GetMatchResult() == EAesirMatchResult::None) { return true; }
		const bool bSparVictory = IsSparRun() && GameMode->GetMatchResult() == EAesirMatchResult::Victory;
		if ((bSparVictory || bProbeVictory || bProbeExecution) && (!bPressedOne || ExecutionStartedAt < 0. ||
			World->GetTimeSeconds() - ExecutionStartedAt < 4.2))
			return Finish(TEXT("Missing kneel, confirmed finisher or slow ending."));
		SparringPlayer.ReleaseGuard();
		if (IsSparRun() && Expected == EAesirMatchResult::None)
		{
			Expected = GameMode->GetMatchResult();
		}
		if (GameMode->GetMatchResult() != Expected || ReportedResult != Expected || ResultEvents != 1 ||
			GFrameCounter <= DeathFrame || Director->GetFlowState() != EAesirLevelFlowState::Results)
		{
			return Finish(TEXT("The expected result, one finish event and the Results phase must agree after the death frame."));
		}

		UAesirCombatResultWidget* Widget = Controller->GetCombatResultWidget();
		if (!Widget || Widget->GetClass()->GetPathName() != TEXT("/Game/Aesir/UI/Results/WBP_CombatResult.WBP_CombatResult_C") ||
			Widget->GetDisplayedResult() != Expected || Widget->GetOwningPlayer() != Controller ||
			!Widget->IsInViewport() || !Widget->IsVisible())
		{
			return Finish(TEXT("The local controller must display the authored WBP_CombatResult with the matching result."));
		}
		TArray<UUserWidget*> Widgets;
		UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World.Get(), Widgets, UAesirCombatResultWidget::StaticClass(), true);
		if (Widgets.Num() != 1 || Widgets[0] != Widget)
		{
			return Finish(TEXT("Expected exactly one result page in the viewport."));
		}
		if (!Controller->IsMoveInputIgnored() || !Controller->IsLookInputIgnored() || Controller->IsCompanionChatOpen())
		{
			return Finish(TEXT("Results must lock gameplay input and close chat."));
		}
		const UButton* Retry = Cast<UButton>(Widget->GetWidgetFromName(TEXT("BTN_Restart")));
		const UButton* Return = Cast<UButton>(Widget->GetWidgetFromName(TEXT("BTN_ReturnToMenu")));
		UButton* Quit = Cast<UButton>(Widget->GetWidgetFromName(TEXT("BTN_Quit")));
		const UTextBlock* Label = Cast<UTextBlock>(Widget->GetWidgetFromName(TEXT("TXT_Result")));
		if (!Retry || !Label || !Return || !Return->IsVisible() || !Quit || !Quit->IsVisible() ||
			Return->GetParent() != Retry->GetParent() || Quit->GetParent() != Retry->GetParent())
		{
			return Finish(TEXT("The result page is missing a control or its action group."));
		}
		const bool bVictoryPage = Expected == EAesirMatchResult::Victory;
		if (!bVictoryPage)
		{
			const bool bBlack = Widget->HasReachedBlackout();
			if (!bBlack && (Label->GetRenderOpacity() > 0.f || Retry->GetRenderOpacity() > 0.f))
				return Finish(TEXT("Defeat was visible before blackout."));
			if (!Widget->IsDefeatReady())
			{
				if (Controller->bShowMouseCursor || Retry->GetIsEnabled() || Return->GetIsEnabled() || Quit->GetIsEnabled())
					return Finish(TEXT("Invisible defeat actions can receive input."));
				if (FParse::Param(FCommandLine::Get(), TEXT("AesirDefeatFrames")))
				{
					if (!bBlack && !bCapturedShot)
					{
						FScreenshotRequest::RequestScreenshot(TEXT("DeathCamera"), true, false);
						bCapturedShot = true;
					}
					else if (bBlack && !bCapturedBlack)
					{
						FScreenshotRequest::RequestScreenshot(TEXT("DeathBlack"), true, false);
						bCapturedBlack = true;
					}
					else if (bBlack && Label->GetRenderOpacity() > .3f && !bCapturedTitle)
					{
						FScreenshotRequest::RequestScreenshot(TEXT("DeathTitle"), true, false);
						bCapturedTitle = true;
					}
				}
				return true;
			}
			if (!bBlack || !Controller->bShowMouseCursor || Retry->GetRenderOpacity() < 1.f)
				return Finish(TEXT("Expected a visible and interactive defeat page after blackout."));
		}
		if (bVictoryPage)
		{
			const UWidget* Logo = Widget->GetWidgetFromName(TEXT("VictoryLogo"));
			const UWidget* Restart = Widget->GetWidgetFromName(TEXT("BTN_RestartFromBeginning"));
			if (!Logo || !Logo->IsVisible() || !Widget->GetWidgetFromName(TEXT("Img_VictoryLogo")) ||
				Label->IsVisible() || Retry->IsVisible() || Retry->GetIsEnabled() || (Restart && Restart->IsVisible()) ||
				Widget->GetWidgetFromName(TEXT("BTN_AliceReply")) || Widget->GetWidgetFromName(TEXT("TXT_AliceVictory")))
				return Finish(TEXT("Victory must show the game logo and only the menu and quit actions."));
			if (Logo->GetRenderOpacity() < 1.f || Return->GetRenderOpacity() < 1.f || Quit->GetRenderOpacity() < 1.f)
			{
				if (Return->GetIsEnabled() || Quit->GetIsEnabled() || Controller->bShowMouseCursor)
					return Finish(TEXT("Victory must finish fading in before accepting input."));
				return true;
			}
			const auto* MenuLabel = Cast<UTextBlock>(Return->GetContent());
			if (!Controller->bShowMouseCursor || !MenuLabel ||
				!MenuLabel->GetText().EqualTo(NSLOCTEXT("AesirResult", "BackToMain", "返回主菜单")))
				return Finish(TEXT("Victory must show the cursor and the standard return action."));
		}
		else if (!Retry->IsVisible() || !Retry->GetIsEnabled() || !Label->IsVisible() ||
			!Label->GetText().EqualTo(NSLOCTEXT("AesirResult", "LostInValhalla", "迷失于英灵殿")))
		{
			return Finish(TEXT("Defeat must show the title and the retry action."));
		}
		if (!Return->GetIsEnabled() || !Quit->GetIsEnabled())
			return Finish(TEXT("Menu and quit must unlock as the buttons fade in."));

		const AAesirBossAIController* BossAI = BossController.Get();
		if (!BossAI) { return Finish(TEXT("The designated Boss controller disappeared before its result was verified.")); }
		const UBrainComponent* Brain = BossAI->GetBrainComponent();
		const UAesirBossTelemetryComponent* Telemetry = BossAI->GetBossTelemetryComponent();
		const UAesirBossPolicyClientComponent* Policy = BossAI->GetBossPolicyClientComponent();
		const EAesirBossEpisodeResult EpisodeResult = Expected == EAesirMatchResult::Victory
			? EAesirBossEpisodeResult::BossDefeat : EAesirBossEpisodeResult::BossVictory;
		if (RunCase == TEXT("RLFallback") && !bObservedFallback && Telemetry && !Telemetry->IsEpisodeActive() &&
			Telemetry->GetEpisodeSummary().PolicySource == EAesirBossPolicySource::Fallback &&
			!Telemetry->GetEpisodeSummary().EpisodeId.IsEmpty() &&
			Telemetry->GetEpisodeSummary().EpisodeId != InitialEpisodeId)
		{
			bObservedFallback = true;
			EpisodeId = Telemetry->GetEpisodeSummary().EpisodeId;
			UE_LOG(LogAesirWarden, Display, TEXT("MATCH_MAIN_SMOKE_FALLBACK: initial_episode=%s fallback_episode=%s"),
				*InitialEpisodeId, *EpisodeId);
		}
		if ((Brain && Brain->IsRunning()) || !Policy || Policy->IsRunning() ||
			!Telemetry || Telemetry->IsEpisodeActive() || Telemetry->GetEpisodeSummary().Result != EpisodeResult ||
			Telemetry->GetEpisodeSummary().EpisodeId != EpisodeId)
		{
			return Finish(TEXT("Boss decisions must stop and the original episode must record the correct terminal result."));
		}

		// Let Slate consume the focus request after the result page is attached.
		if (!(bVictoryPage ? Return : Retry)->HasUserFocus(Controller)) { return true; }
		// Keep checking the single page and focus through the delayed death-camera callback.
		if (Stage == EStage::Result && FParse::Param(FCommandLine::Get(), TEXT("AesirResultCapture")))
		{
			if (FocusedAt < 0.0) FocusedAt = FPlatformTime::Seconds();
			if (FPlatformTime::Seconds() - FocusedAt < (bVictoryPage ? 0.8 : 6.0)) return true;
		}
		if (Stage == EStage::Result)
		{
			if (IsCombatRun())
			{
				if (!bPunishLanded && FParse::Param(FCommandLine::Get(), TEXT("AesirPunishProbe")))
					return Finish(TEXT("No counter landed during a blade opening."));
				const FAesirBossEpisodeSummary Summary = Telemetry->GetEpisodeSummary();
				const FString EpisodeFile = TelemetryEpisodeFile(EpisodeId);
				if (Summary.DecisionCount <= 0 || Summary.AcceptedActionCount <= 0 ||
					bDamageSourceFailed || IFileManager::Get().FileSize(*EpisodeFile) <= 0)
				{
					return Finish(TEXT("The completed combat Episode needs accepted decisions, valid Boss damage attribution and exported telemetry."));
				}
				if (Expected == EAesirMatchResult::Defeat &&
					(Summary.DamageDealt <= 0.0f || !FMath::IsNearlyEqual(VerifiedBossDamage, InitialPlayerHealth, 0.5f)))
				{
					return Finish(TEXT("Defeat combat smoke requires all original player HP attributed to Boss damage."));
				}
				if (RunCase == TEXT("BTCombat"))
				{
					if (Summary.PolicySource != EAesirBossPolicySource::BehaviorTree)
					{
						return Finish(TEXT("BTCombat requires PolicySource == BehaviorTree."));
					}
				}
				else if (RunCase == TEXT("RLCombat"))
				{
					if (Summary.PolicySource != EAesirBossPolicySource::ReinforcementLearning ||
						Summary.PolicyIdentifier.IsEmpty() ||
						Summary.PolicyIdentifier == TEXT("bt_baseline_v1"))
					{
						return Finish(TEXT("RLCombat requires a non-BT PolicyIdentifier and ReinforcementLearning policy source."));
					}
				}
				else if (RunCase == TEXT("RLFallback"))
				{
					const FString InitialEpisodeFile = TelemetryEpisodeFile(InitialEpisodeId);
					if (!bObservedFallback || EpisodeId == InitialEpisodeId ||
						Summary.PolicySource != EAesirBossPolicySource::Fallback ||
						Summary.PolicyIdentifier != TEXT("bt_baseline_v1") ||
						IFileManager::Get().FileSize(*InitialEpisodeFile) <= 0)
					{
						return Finish(TEXT("RLFallback requires an exported aborted RL episode followed by an exported BT fallback episode."));
					}
				}
				else
				{
					if (Summary.PolicySource != InitialPolicySource)
					{
						return Finish(TEXT("Spar run experienced an unexpected policy source change or fallback."));
					}
					if (InitialPolicySource == EAesirBossPolicySource::ReinforcementLearning &&
						(Summary.PolicyIdentifier.IsEmpty() || Summary.PolicyIdentifier == TEXT("bt_baseline_v1")))
					{
						return Finish(TEXT("RL Spar run must record its non-BT PolicyIdentifier."));
					}
					if (Expected == EAesirMatchResult::Victory)
					{
						const auto* BossHealth = GameMode->GetMatchBoss()
							? GameMode->GetMatchBoss()->FindComponentByClass<UAesirHealthComponent>() : nullptr;
						if (!BossHealth || !BossHealth->IsDead() || Summary.DamageReceived <= 0.0f)
						{
							return Finish(TEXT("Spar Victory must confirm Boss death and recorded damage received."));
						}
					}
					UE_LOG(LogAesirWarden, Display,
						TEXT("MATCH_MAIN_SMOKE_SPAR_END: case=%s policy_source=%d policy_id=%s match_result=%s episode=%s duration=%.2f decisions=%d accepted=%d rejected=%d boss_damage_dealt=%.1f boss_damage_received=%.1f player_attacks=%d player_guards=%d player_evades=%d telemetry=%s"),
						CaseName(), static_cast<int32>(Summary.PolicySource), *Summary.PolicyIdentifier,
						Expected == EAesirMatchResult::Victory ? TEXT("Victory") : TEXT("Defeat"),
						*EpisodeId, Summary.DurationSeconds, Summary.DecisionCount, Summary.AcceptedActionCount,
						Summary.RejectedActionCount, Summary.DamageDealt, Summary.DamageReceived,
						SparringPlayer.GetAttacks(), SparringPlayer.GetGuards(), SparringPlayer.GetEvades(), *EpisodeFile);
				}
				UE_LOG(LogAesirWarden, Display,
					TEXT("MATCH_MAIN_SMOKE_COMBAT_END: case=%s episode=%s policy_source=%d policy_id=%s decisions=%d accepted=%d rejected=%d damage_dealt=%.1f damage_received=%.1f verified_boss_damage=%.1f telemetry=%s"),
					CaseName(), *EpisodeId, static_cast<int32>(Summary.PolicySource), *Summary.PolicyIdentifier,
					Summary.DecisionCount, Summary.AcceptedActionCount, Summary.RejectedActionCount,
					Summary.DamageDealt, Summary.DamageReceived, VerifiedBossDamage, *EpisodeFile);
			}
			else
			{
				AActor* Survivor = Expected == EAesirMatchResult::Victory
					? static_cast<AActor*>(Controller->GetPawn()) : GameMode->GetMatchBoss();
				auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Survivor);
				if (!ASC) { return Finish(TEXT("Cannot verify late damage on the surviving fighter.")); }
				const FGameplayAttribute Health = UAesirAttributeSet::GetHealthAttribute();
				const float Before = ASC->GetNumericAttribute(Health);
				auto* LateDamage = NewObject<UGameplayEffect>();
				LateDamage->DurationPolicy = EGameplayEffectDurationType::Instant;
				FGameplayModifierInfo& Modifier = LateDamage->Modifiers.AddDefaulted_GetRef();
				Modifier.Attribute = UAesirAttributeSet::GetDamageAttribute();
				Modifier.ModifierOp = EGameplayModOp::Additive;
				Modifier.ModifierMagnitude = FScalableFloat(25.0f);
				ASC->ApplyGameplayEffectToSelf(LateDamage, 1.0f, ASC->MakeEffectContext());
				if (Before <= 0.0f || ASC->GetNumericAttribute(Health) != Before || ResultEvents != 1)
				{
					return Finish(TEXT("A late GAS damage effect changed health or duplicated the terminal result."));
				}
			}
			ReportCombatPerformance();
			FScreenshotRequest::RequestScreenshot(Screenshot, true, false);
			Stage = EStage::Screenshot;
			return true;
		}
		if (IFileManager::Get().FileSize(*Screenshot) <= 0) { return true; }
		return RunCase.EndsWith(TEXT("Quit")) ? DispatchQuit(Quit, GameMode) : Finish();
	}

	bool Tick(float)
	{
		if (bDamageSourceFailed) return Finish(TEXT("Player health loss was not fully attributed to the designated Boss Damage effect."));
		const UGameInstance* GameInstance = World.IsValid() ? World->GetGameInstance() : nullptr;
		const UAesirBossProcessSubsystem* ManagedHost = GameInstance
			? GameInstance->GetSubsystem<UAesirBossProcessSubsystem>() : nullptr;
		const bool bManagedHost = ManagedHost && ManagedHost->IsEnabled();
		const double TotalTimeoutSeconds = IsCombatRun() ? (bManagedHost ? 420.0 : 270.0) : 90.0;
		if (!World.IsValid() || FPlatformTime::Seconds() - StartedAt > TotalTimeoutSeconds)
		{
			return Finish(TEXT("Timed out waiting for Main, the result page/default focus or a rendered screenshot."));
		}
		AAesirCombatPrototypeGameMode* GameMode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		auto* Controller = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
		if (!GameMode || !Controller) { return true; }
		if (!Director.IsValid())
		{
			for (TActorIterator<AAesirLevelFlowDirector> It(World.Get()); It; ++It) { Director = *It; break; }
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
			int32 Clicks = 0;
			if (FParse::Value(FCommandLine::Get(), TEXT("AesirPresetClicks="), Clicks))
			{
				auto* Preset = Cast<UButton>(Menus[0]->GetWidgetFromName(TEXT("Btn_BossPreset")));
				if (!Preset || !Preset->IsVisible() || !Preset->GetIsEnabled() || Clicks < 0 || Clicks > 3)
					return Finish(TEXT("Boss preset is not available on the main menu."));
				if (PresetShownAt < 0.0)
				{
					for (int32 Index = 0; Index < Clicks; ++Index) Preset->OnClicked.Broadcast();
					PresetShownAt = FPlatformTime::Seconds();
					return true;
				}
				if (FPlatformTime::Seconds() - PresetShownAt < 1.0) return true;
				if (!bCapturedPreset)
				{
					FScreenshotRequest::RequestScreenshot(TEXT("BossPreset"), true, false);
					bCapturedPreset = true;
				}
				if (FPlatformTime::Seconds() - PresetShownAt < 1.5) return true;
			}
			Mode = GameMode;
			MatchFinishedHandle = GameMode->OnMatchFinished.AddSP(AsShared(), &FRun::OnMatchFinished);
			if (RunCase == TEXT("MenuQuit"))
			{
				UButton* Quit = Cast<UButton>(Menus[0]->GetWidgetFromName(TEXT("Btn_Quit")));
				if (!Menus[0]->IsInViewport() || !Menus[0]->IsVisible() || !Quit ||
					!Quit->IsVisible() || !Quit->GetIsEnabled() || !Controller->bShowMouseCursor ||
					!Controller->IsMoveInputIgnored() || !Controller->IsLookInputIgnored() ||
					GameMode->GetMatchResult() != EAesirMatchResult::None || ResultEvents != 0)
				{
					return Finish(TEXT("The prepared Main menu must expose Quit with gameplay input locked."));
				}
				return DispatchQuit(Quit, GameMode);
			}
			if (!Director->RequestStartGame()) { return Finish(TEXT("The prepared Main menu rejected Start.")); }
			Stage = EStage::Exploration;
			return true;
		}

		if (Stage == EStage::Exploration)
		{
			if (Phase == EAesirLevelFlowState::OpeningCinematic && !bSkippedOpening)
			{
				bSkippedOpening = Director->SkipOpeningCinematic();
			}
			return Phase == EAesirLevelFlowState::Exploration && Controller->GetPawn()
				? BeginMatch(GameMode, Controller) : true;
		}
		if (Stage == EStage::Combat)
		{
			if (Phase == EAesirLevelFlowState::BossCombat)
			{
				RecordCombatFrame();
			}
			return ObserveCombat(GameMode, Controller);
		}
		return VerifyResult(GameMode, Controller);
	}

	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AAesirCombatPrototypeGameMode> Mode;
	TWeakObjectPtr<AAesirLevelFlowDirector> Director;
	TWeakObjectPtr<AAesirBossAIController> BossController;
	TWeakObjectPtr<UAbilitySystemComponent> ObservedPlayerASC;
	FDelegateHandle MatchFinishedHandle;
	FDelegateHandle DamageSourceHandle;
	FDelegateHandle HealthSourceHandle;
	FDelegateHandle EffectAppliedHandle;
	FDelegateHandle GuardProbeHandle;
	int32 GuardEvents = 0;
	bool bGuardInterrupted = false;
	FGameplayEffectContextHandle PendingDamageContext;
	FString PendingEffect;
	float PendingDamage = 0.0f;
	double PresetShownAt = -1.0;
	bool bCapturedPreset = false;
	double PunishPressedAt = -1.0;
	float PunishHealth = 0.0f;
	bool bPunishLanded = false;
	float InitialPlayerHealth = 0.0f;
	float InitialBossHealth = 0.0f;
	float VerifiedBossDamage = 0.0f;
	bool bProbeCounter = false;
	bool bProbeReturnCounter = false;
	bool bProbeHalfHealth = false;
	bool bCapturedShot = false;
	bool bCapturedBlack = false;
	bool bCapturedTitle = false;
	double FocusedAt = -1.0;
	double LowHealthAt = -1.0;
	double CounterReadyAt = -1.0;
	bool bDefensePressed = false;
	bool bCounterPressed = false;
	bool bProbeEvade = false;
	const bool bProbeVictory = FParse::Param(FCommandLine::Get(), TEXT("AesirVictoryProbe"));
	const bool bWaitForKneel = FParse::Param(FCommandLine::Get(), TEXT("AesirWaitForKneel"));
	bool bPressedOne = false;
	bool bCapturedLift = false;
	double PromptAt = -1.;
	bool bProbeExecution = false;
	bool bCaptureFinisher = false;
	// The finisher is post-combat. Its capture must not add a GPU readback to the fight.
	const bool bCapturePhase = FParse::Param(FCommandLine::Get(), TEXT("AesirCapturePhase"));
	bool bCapturedPhase = false;
	double PhaseCaptureAt = -1.;
	bool bExecutionPressed = false;
	float ExecutionFraction = 0.20f;
	double ExecutionStartedAt = -1.0;
	bool bCapturedFall = false;
	bool bCapturedExecution = false;
	double ExecutionReadyAt = -1.0;
	bool bCounterHit = false;
	float CounterStartHP = 0.f;
	double CounterStartTime = 0.0;
	bool bDamageSourceFailed = false;
	bool bObservedFallback = false;
	FString Screenshot;
	FString BossName;
	FString EpisodeId;
	FString InitialEpisodeId;
	FString RunCase;
	EAesirMatchResult Expected;
	EAesirMatchResult ReportedResult = EAesirMatchResult::None;
	EAesirBossPolicySource InitialPolicySource = EAesirBossPolicySource::BehaviorTree;
	EStage Stage = EStage::Menu;
	AesirMainSparring::FPlayer SparringPlayer;
	FAesirSmokeFrameTimes CombatFrameTimes;
	FAesirSmokeFrameTimes PhaseTwoFrameTimes;
	FDelegateHandle CaptureHandle;
	double CaptureStartedAt = 0.;
	uint64 CaptureRequestFrame = 0;
	uint64 CaptureProcessedFrame = 0;
	double StartedAt;
	double CombatStartedAt = 0.0;
	double LastCombatReportAt = 0.0;
	uint64 DeathFrame = 0;
	int32 ResultEvents = 0;
	FVector ReengageInitialBossLocation = FVector::ZeroVector;
	float ReengageInitialDistance = 0.0f;
	float ReengageMinDistance = 0.0f;
	float ReengageMaxBossDisplacement = 0.0f;
	bool bObservedCrossedBelow900 = false;
	bool bObservedCloseAreaSkill = false;
	bool bSkippedOpening = false;
	bool bFinished = false;
};

TSharedPtr<FRun> ActiveRun;

FAutoConsoleCommandWithWorldAndArgs RunCommand(
	TEXT("Aesir.Match.Smoke"),
	TEXT("Aesir.Match.Smoke Victory|Defeat|MenuQuit|VictoryQuit|DefeatQuit|BTCombat|RLCombat|RLFallback|RLReengage|SparAggressive|SparBalanced|SparCounter|SparDefensive. Verify Main results, Quit buttons or Boss combat. ")
	TEXT("Add -AesirCapturePhase to include a phase-two screenshot, or -AesirCaptureFinisher for the post-combat execution."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("MATCH_MAIN_SMOKE_FAIL: use standalone Main in an Editor -game process or a Development package."));
			return;
		}
		if (ActiveRun && !ActiveRun->IsFinished())
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("A Main match smoke test is already running."));
			return;
		}
		const TArray<FString> Cases = {
			TEXT("Victory"), TEXT("Defeat"), TEXT("MenuQuit"), TEXT("VictoryQuit"), TEXT("DefeatQuit"),
			TEXT("BTCombat"), TEXT("RLCombat"), TEXT("RLFallback"), TEXT("RLReengage"),
			TEXT("SparAggressive"), TEXT("SparBalanced"), TEXT("SparCounter"), TEXT("SparDefensive")
		};
		const FString* RunCase = Args.Num() == 1 ? Cases.FindByPredicate([&Args](const FString& Candidate)
		{
			return Candidate.Equals(Args[0], ESearchCase::IgnoreCase);
		}) : nullptr;
		if (!RunCase)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("MATCH_MAIN_SMOKE_FAIL: expected Victory, Defeat, MenuQuit, VictoryQuit, DefeatQuit, BTCombat, RLCombat, RLFallback, RLReengage, SparAggressive, SparBalanced, SparCounter or SparDefensive."));
			FPlatformMisc::RequestExitWithStatus(false, 1);
			return;
		}
		EAesirMatchResult Expected = EAesirMatchResult::None;
		if (RunCase->StartsWith(TEXT("Victory")))
		{
			Expected = EAesirMatchResult::Victory;
		}
		else if (RunCase->StartsWith(TEXT("Defeat")) || *RunCase == TEXT("BTCombat") ||
			*RunCase == TEXT("RLCombat") || *RunCase == TEXT("RLFallback"))
		{
			Expected = EAesirMatchResult::Defeat;
		}
		ActiveRun = MakeShared<FRun>(World, Expected, *RunCase);
		ActiveRun->Begin();
	}));
}

#endif
