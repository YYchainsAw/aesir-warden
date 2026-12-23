#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "Framework/Flow/AesirLevelFlowTypes.h"
#include "TimerManager.h"
#include "AesirCompanionAIController.generated.h"

struct FCompanionAgentDirective;
struct FCompanionChatReply;
class UPointLightComponent;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class AAesirCombatTutorial;
class AAesirCompanionCharacter;
class AAesirBossEntrance;
class AAesirLevelFlowDirector;
class UAesirHealthComponent;
class UAesirCompanionCombatComponent;

struct FAesirVictoryExchange
{
	FText Opening;
	FText PlayerReply;
	FText Response;
};

UCLASS()
class AESIRWARDEN_API AAesirCompanionAIController : public AAIController
{
	GENERATED_BODY()
	
public:
	const FText& GetDiscoveryHint() const { return DiscoveryPrompt.IsEmpty() ? DiscoveryHint : DiscoveryPrompt; }
	const FText& GetDiscoveryLine() const { return DiscoveryHint; }
	const FText& GetDiscoveryPrompt() const { return DiscoveryPrompt; }
	bool CanInspectDiscovery() const;
	bool IsGuidingToClue() const { return Discovery == EDiscovery::Guiding; }
	bool CanGreetAlice() const;
	bool GreetAlice();
	bool InspectDiscovery();
	void AppendDiscoveryCheckpoint(FString& Options) const;
	void RestoreDiscoveryCheckpoint(const FString& Options);
	bool HeardCampStory() const { return bHeardCampStory; }
	int32 GetDiscoveryCount() const { return Discovered.Num(); }
	bool HasRavenCoin() const;
	float SpendRavenCoin(float RemainingPoise);
	FAesirVictoryExchange GetVictoryExchange() const;
	FText GetVictoryLine() const { return GetVictoryExchange().Opening; }

	virtual void UpdateControlRotation(float DeltaTime, bool bUpdatePawn = true) override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;
	virtual FPathFollowingRequestResult MoveTo(const FAIMoveRequest& MoveRequest, FNavPathSharedPtr* OutPath = nullptr) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UFUNCTION(BlueprintPure, Category = "Aesir|Companion AI")
	bool IsWaitingForLevelStart() const { return bWaitingForLevelStart; }

	UFUNCTION(BlueprintPure, Category = "Aesir|Companion AI")
	bool IsWaitingForPlayerCommand() const { return bWaitingForPlayerCommand; }

	UFUNCTION(BlueprintPure, Category = "Aesir|Companion AI")
	bool IsFollowingPlayerCommand() const { return bFollowingPlayerCommand; }

	UFUNCTION(BlueprintPure, Category = "Aesir|Companion AI")
	FString GetActiveExplorationDirectiveId() const { return ActiveExplorationDirectiveId; }

protected:
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Aesir|Companion AI")
	TObjectPtr<UBehaviorTree> BehaviorTreeAsset;

private:
	friend class FCompanionExplorationExecutionTest;
	friend class FCompanionCombatBehaviorTreeTest;

	UFUNCTION()
	void HandleAgentDirective(const FCompanionAgentDirective& Directive);

	UFUNCTION()
	void HandleConversationReset();

	UFUNCTION()
	void HandleExplorationReply(const FCompanionChatReply& Reply);

	void RefreshGestureTimer();
	void UpdateGestures();
	void ClearGestures();
	void ObserveCombatReaction(float Duration);
	void UpdateCombatSupport();
	bool TryWarnPlayer(float Health, float Maximum, double Now, bool bListening);
	void UpdateLessonReaction(AAesirCompanionCharacter& Alice, double Now);
	FDelegateHandle CalloutHandle;
	double CalloutUntil = 0.0;
	double NextWarningAt = 0.0;
	bool bWarningArmed = true;
	bool bWarnedThisEncounter = false;
	UFUNCTION()
	void HandleLessonCompleted();
	double LessonEndedAt = -1.0;
	void UpdateAttention(AAesirCompanionCharacter& Alice, double Now);
	void TryApproach(AAesirCompanionCharacter& Alice, ACharacter& Player, double Now);
	void CancelApproach();
	bool UpdateDiscovery(AAesirCompanionCharacter& Alice, ACharacter& Player, double Now, bool bStill);
	void EndDiscovery();
	enum class EDiscovery : uint8
	{
		None, Noticed, Walking, Studying, Waiting, Read, Reacting, Suggesting, Guiding,
		CampReady, CampDepart, CampLook, CampStoryReady, CampStory
	};
	EDiscovery Discovery = EDiscovery::None;
	TWeakObjectPtr<AActor> DiscoveryTarget;
	TWeakObjectPtr<UPointLightComponent> DiscoveryLight;
	TWeakObjectPtr<UInstancedStaticMeshComponent> DiscoverySeal;
	TWeakObjectPtr<UMaterialInstanceDynamic> SealMaterial;
	void RevealClue(AAesirCompanionCharacter& Alice, const ACharacter& Player);
	void AnimateClue(double Age, const ACharacter& Player);
	bool bRavenCoinSpent = false;
	TSet<int32> Discovered;
	bool bSuggestedMissingClue = false;
	int32 LastNoticedClue = INDEX_NONE;
	double ClosestClueDistance = 0.0;
	bool StartClueGuide(ACharacter& Player);
	bool UpdateClueGuide(AAesirCompanionCharacter& Alice, ACharacter& Player, double Now);
	void LightClue(AAesirCompanionCharacter& Alice);
	bool bCampFarewell = false;
	bool bCampPromptExpired = false;
	bool bHeardCampStory = false;
	bool UpdateCampFarewell(AAesirCompanionCharacter& Alice, ACharacter& Player, double Now, bool bStill);
	int32 DiscoveryIndex = INDEX_NONE;
	FAIRequestID DiscoveryMove;
	double DiscoverySince = 0.0;
	double NextDiscoveryAt = 0.0;
	FText DiscoveryHint;
	FText DiscoveryPrompt;
	void SetDiscoveryCue(const FText& Line = FText::GetEmpty(), const FText& Prompt = FText::GetEmpty())
	{
		DiscoveryHint = Line;
		DiscoveryPrompt = Prompt;
	}
	void ResetAttention();

	FAIRequestID ApproachId;
	double ApproachDeadline = 0.0;
	double StationarySince = -1.0;
	double AttendUntil = 0.0;
	bool bApproachTried = false;
	FString PendingGesture;
	bool bPendingInterruptible = true;

	FTimerHandle GestureTimer;
	TWeakObjectPtr<AAesirCombatTutorial> CombatLesson;
	TArray<TWeakObjectPtr<AAesirBossEntrance>> RouteMarkers;
	TWeakObjectPtr<const AActor> LastGlanceTarget;
	double RelaxAt = 0.0;
	double NextGestureTime = 0.0;
	double NextCheckIn = 0.0;
	FVector LastCheckIn = FVector::ZeroVector;
	bool bCheckedIn = false;
	int32 GreetingIndex = 0;
	int32 AmbientIndex = 0;

	UFUNCTION()
	void HandleFlowStateChanged(EAesirLevelFlowState PreviousState, EAesirLevelFlowState NewState);

	UFUNCTION()
	void HandleCompanionDeath(AController* InstigatedBy, AActor* DamageCauser);

	bool IsExplorationAllowed() const;
	void UpdateExplorationCommand();
	void StartFollowTrail();
	void StopFollowTrail();
	void SampleFollowTrail();
	bool TryCatchUpTeleport(ACharacter& Player);
	double SeparatedSince = -1.;
	double NextCatchUpAt = 0.;
	bool NeedsFollowRepath(const FVector& Here, const FVector& Leader, double Now);
	void RecoverFollow(ACharacter& Player);
	double FollowProgressAt = -1.;
	FVector FollowProgressPoint = FVector::ZeroVector;
	static FVector YieldSide(const FVector& Offset, const FVector& Input, double Clearance);
	void YieldToPlayer(ACharacter& Player);
	double NextYieldAt = 0.;
	void SteerAlongTrail(UPathFollowingComponent* Path, FVector& Move);
	void RestoreFollowMovement();
	void ResetExplorationCommand(bool bResumeDefaultBehavior);
	void ReleaseBindings();
	void PauseDefaultBehavior();
	void StartDefaultBehavior();
	void ConfigureCombatBehaviorTree();
	void UpdateCombatBlackboard();

	bool bWaitingForPlayerCommand = false;
	bool bWaitingForLevelStart = false;
	bool bFollowingPlayerCommand = false;
	bool bOwnsExplorationBrainPause = false;
	FString ActiveExplorationDirectiveId;
	TArray<FString> AppliedDirectiveIds;
	TWeakObjectPtr<APawn> CommandPlayer;
	TWeakObjectPtr<AAesirLevelFlowDirector> LevelFlowDirector;
	TWeakObjectPtr<UAesirHealthComponent> CompanionHealth;
	TWeakObjectPtr<UAesirCompanionCombatComponent> ScopedCombatComponent;
	FTimerHandle ExplorationCommandTimer;
	FTimerHandle FollowTrailTimer;
	TWeakObjectPtr<ACharacter> TrailPlayer;
	TArray<FVector> FollowTrail;
	TOptional<float> NormalWalkSpeed;
	double BlockedSince = -1.0;
	double NextStepAttempt = 0.0;
};
