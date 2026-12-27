#pragma once

#include "CoreMinimal.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Containers/Ticker.h"
#include "HttpFwd.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionCombatProtocol.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TimerManager.h"
#include "CompanionCombatSubsystem.generated.h"

class APawn;
class UAesirCombatComponent;
class UAnimInstance;
class UAnimMontage;
struct FBranchingPointNotifyPayload;
enum class EAesirAttackType : uint8;
enum class EAesirGuardInteraction : uint8;
class AAesirCompanionCharacter;
class UAbilitySystemComponent;
struct FOnAttributeChangeData;
class UAesirCompanionCombatComponent;

DECLARE_MULTICAST_DELEGATE_OneParam(FOnCompanionEncounterBindingChanged, const CompanionScoped::FBinding&);
DECLARE_MULTICAST_DELEGATE(FOnCompanionEncounterClosed);

/** Combat owns only an encounter lease; the chat subsystem remains the save/run owner. */
UCLASS()
class AESIRWARDEN_API UCompanionCombatSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	bool BeginCombatEncounter(const CompanionScoped::FBinding& ExistingBinding, const FString& BaseUrl,
		AAesirCompanionCharacter* Companion, AActor* PrimaryHostile);

	UFUNCTION(BlueprintCallable, Category = "Aesir|Companion Combat")
	void EndCombatEncounter();

	/** Invalidates execution immediately; detached best-effort feedback never delays travel or a new save. */
	void AbortCombatEncounter(const FString& Reason = TEXT("CONTEXT_INVALIDATED"));

	UFUNCTION(BlueprintCallable, Category = "Aesir|Companion Combat")
	bool SendCombatMessage(const FString& Text);

	/** Retries the exact pending control/request/receipt, never a new logical operation. */
	UFUNCTION(BlueprintCallable, Category = "Aesir|Companion Combat")
	bool RetryLastCombatRequest();

	UFUNCTION(BlueprintCallable, Category = "Aesir|Companion Combat")
	void CancelPendingRequests();

	UFUNCTION(BlueprintPure, Category = "Aesir|Companion Combat")
	bool IsEncounterActive() const { return bHasLease; }

	/** Read-only view of the executor for the confirmed encounter in the current world. */
	const UAesirCompanionCombatComponent* GetActiveCombatComponent() const;

	void BeginLocalBossEncounter(AActor* Boss);
	void EndLocalBossEncounter();
	void TogglePoiseBurst();
	FString IssueVoiceOrder(FString Order);
	bool CanShowPoiseBurst() const;
	bool IsPoiseBurstPending() const { return (bPoiseBurstArmed || !PoiseBurstDirectiveId.IsEmpty()) && CanShowPoiseBurst(); }
	FText GetPoiseBurstStatus() const;
	float AutonomousArrowScale(double Now) const;
	bool YieldToPlayerExecution(AActor* Target);
	void TryAutonomousBasicAttack(UAesirCompanionCombatComponent* Executor);

	UPROPERTY(BlueprintAssignable, Category = "Aesir|Companion Combat")
	FOnCompanionChatReply OnReplyReceived;

	UPROPERTY(BlueprintAssignable, Category = "Aesir|Companion Combat")
	FOnCompanionChatError OnRequestFailed;

	FOnCompanionEncounterBindingChanged OnEncounterBindingChanged;
	FOnCompanionEncounterClosed OnEncounterClosed;

private:
	friend class FCompanionCombatTransportTest;
	friend class FCompanionTeamworkTest;
	friend class FCompanionExplorationExecutionTest;
	friend class FCompanionLinkCueTest;
	friend class FCompanionChatInputTest;
	friend class UCompanionChatSubsystem;

	struct FStep
	{
		FString RequestId;
		FString Text;
		FString SnapshotId;
		TSharedPtr<FJsonObject> WorldContext;
		CompanionScoped::FBinding Binding;
		double CapturedAt = 0.0;
		double FirstSentAt = 0.0;
		int64 Generation = 0;
		bool bPlayerCommand = false;
		bool bRejectedBeforeTransport = false;
	};
	struct FControl
	{
		CompanionScoped::FBinding Previous;
		FString RequestId;
		FString ExpectedEncounterId;
		double FirstSentAt = 0.0;
	};
	struct FExecutionState
	{
		CompanionCombat::FDirective Directive;
		CompanionCombat::EReceiptResult LastResult = CompanionCombat::EReceiptResult::Accepted;
		int64 Sequence = 0;
		bool bHasResult = false;
	};
	struct FPendingReceipt
	{
		CompanionScoped::FBinding Binding;
		CompanionCombat::FReceipt Receipt;
		FString HttpRequestId;
	};

	bool TickCombat(float DeltaTime);
	bool IsLocalContextUsable() const;
	bool BuildWorldContext(TSharedRef<FJsonObject>& OutWorld, FString& OutSnapshotId) const;
	FHttpRequestPtr MakeRequest(const FString& Path, const TSharedPtr<FJsonObject>& Body) const;
	static bool ReadResponse(FHttpResponsePtr Response, bool bSucceeded, TSharedPtr<FJsonObject>& OutRoot, FString& Error);
	bool CheckCredential();
	bool SendControl();
	void PumpSteps();
	void SendStep(TSharedPtr<FStep> Step);
	void CompleteStep(const TSharedPtr<FStep>& Step);
	void SendCancellation(const TSharedPtr<FStep>& Step, const FString& Reason);
	void CancelPendingWithReason(const FString& Reason);
	void HandleExecutionReported(const CompanionCombat::FDirective& Directive, const FString& Result, const FString& Reason);
	bool StageExecution(const CompanionCombat::FDirective& Directive, CompanionCombat::EReceiptResult Result, const FString& Reason);
	void PumpReceipts();
	void CompleteEndWhenReady();
	void AbortCombatEncounter(const FString& Reason, FHttpRequestPtr RunEndRequest);
	void CloseLocal();
	void HandleWorldBeginTearDown(UWorld* World);
	void ReportFailure(const FString& Error);
	void ObserveArcherShot(const CompanionCombat::FDirective& Directive, const FString& Result, const FString& Reason);
	UFUNCTION()
	void ObserveArcherHealth(float Health, float Maximum, float Delta);
	void EvadeAfterHit();
	FDelegateHandle ArcherExecutionHandle;
	FTimerHandle EvadeTimer;
	FString SecondShotId;
	double FollowShotUntil = 0.0;
	double NextStepAt = 0.0;
	double NextEvadeAt = 0.0;
	bool bShiftAfterVolley = false;
	void DeferAutonomousBasicAttack();
	void DisarmPoiseBurst();
	void UpdatePoiseBurstStandby();
	void TriggerPoiseBurst();
	void FinishPoiseBurst(const FText& Status);
	void HandlePoiseBurstExecution(const CompanionCombat::FDirective& Directive, const FString& Result, const FString& Reason);
	UFUNCTION()
	void HandlePoiseBurstBossState(EAesirCombatState PreviousState, EAesirCombatState NewState);

	TWeakObjectPtr<UWorld> PoiseBurstWorld;
	TWeakObjectPtr<UAesirCombatStateComponent> PoiseBurstBossState;
	TWeakObjectPtr<UAesirCompanionCombatComponent> PoiseBurstExecutor;
	FTimerHandle PoiseBurstTriggerTimer;
	FTimerHandle PoiseBurstStandbyTimer;
	FDelegateHandle PoiseBurstExecutionHandle;
	FString PoiseBurstDirectiveId;
	FText PoiseBurstStatus;
	bool bPoiseBurstArmed = false;
	double NextAutonomousAttackAt = 0.0;
	double VoiceFollowUntil = 0.;
	double VoiceShotReadyAt = 0.;
	void BindBattleSupport(AActor* Boss);
	void UnbindBattleSupport();
	void HandleBossTell(EAesirAttackType Type, EAesirGuardInteraction Guard);
	void EndBossTell();
	bool IsThreatToPlayer(EAesirAttackType Type, const APawn& Player) const;
	bool HasPlayerOrder() const;
	void RespondToTell();
	void EndRescueShot(bool bReleased = false);
	void OnRescueBlendOut(UAnimMontage* Shot, bool bInterrupted, int32 ShotId);
	UFUNCTION()
	void OnRescueRelease(FName Name, const FBranchingPointNotifyPayload& Payload);
	void ObserveArrowHit(const FString& Id, AActor* Target);
	float PrimeTeamMark(const FString& Id, double Now);
	void ResolveTeamHit(bool bArrowFirst);
	void ClearTeamMark();
	TWeakObjectPtr<UAesirCombatComponent> EncounterWeapon;
	FDelegateHandle TellStartedHandle;
	FDelegateHandle TellEndedHandle;
	FDelegateHandle ArrowHitHandle;
	FTimerHandle TellTimer;
	FTimerHandle TeamHitTimer;
	TWeakObjectPtr<UAnimInstance> RescueAnim;
	TWeakObjectPtr<UAnimMontage> RescueShot;
	int32 RescueInstance = INDEX_NONE;
	double PlayerPressureUntil = -1.;
	double ExecutionHoldUntil = -1.;
	double RecentArrowUntil = -1.;
	bool CanLinkRecentArrow(double Now) const;
	double MarkUntil = -1.;
	FString TeamDirectiveId;
	void ObserveBossDamage(const FOnAttributeChangeData& Data);
	bool HasTeamStrikeWindow(double Now) const;
	bool CanRescue(float Health, float MaxHealth) const;
	TWeakObjectPtr<UAbilitySystemComponent> TeamTarget;
	FDelegateHandle BossDamageHandle;
	double TeamStrikeUntil = -1.0;
	double NextTeamStrikeAt = 0.0;
	bool bRescueSpent = false;

	CompanionScoped::FBinding Binding;
	FString ServiceBaseUrl;
	FString BearerToken;
	TWeakObjectPtr<AAesirCompanionCharacter> CompanionActor;
	TWeakObjectPtr<AActor> HostileActor;
	TWeakObjectPtr<UAesirCompanionCombatComponent> CombatComponent;
	TWeakObjectPtr<UWorld> SessionWorld;
	TSharedPtr<FControl> PendingControl;
	TArray<TSharedPtr<FStep>> PendingSteps;
	TSharedPtr<FStep> ActiveStep;
	TSharedPtr<FStep> UncertainStep;
	TMap<FString, FExecutionState> Executions;
	TArray<TSharedPtr<FPendingReceipt>> PendingReceipts;
	FHttpRequestPtr ControlRequest;
	FHttpRequestPtr StepRequest;
	FHttpRequestPtr ReceiptRequest;
	FDelegateHandle ExecutionDelegateHandle;
	FDelegateHandle WorldTearDownHandle;
	FTSTicker::FDelegateHandle TickerHandle;
	int64 SessionGeneration = 0;
	int64 ContextGeneration = 0;
	double NextHeartbeatAt = 0.0;
	double EndingDeadlineAt = 0.0;
	bool bHasLease = false;
	bool bBeginning = false;
	bool bEnding = false;
	bool bAborting = false;
	bool bControlUncertain = false;
	bool bReceiptBlocked = false;
	bool bDeinitializing = false;
};
