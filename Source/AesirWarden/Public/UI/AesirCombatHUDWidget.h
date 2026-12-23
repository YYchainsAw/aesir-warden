// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "GameplayTagContainer.h"
#include "TimerManager.h"
#include "AesirCombatHUDWidget.generated.h"

class UAbilitySystemComponent;
class AAesirLevelFlowDirector;
class AAesirBossEntrance;
class AAesirCombatTutorial;
class AAesirCompanionCharacter;
class UAesirCombatComponent;
class UBorder;
class UImage;
struct FCompanionChatReply;
class UAesirDialoguePanel;
class UHorizontalBox;
class UProgressBar;
class UTextBlock;
class UTexture2D;
class UWidgetTree;
struct FOnAttributeChangeData;
enum class EAesirAttackType : uint8;
enum class EAesirGuardInteraction : uint8;

/** Only configured, implemented abilities get a visible slot. No placeholder mana/stamina. */
USTRUCT(BlueprintType)
struct FAesirHUDAbilityEntry
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
	FText Label;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
	FText InputHint;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
	TObjectPtr<UTexture2D> Icon = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD", meta = (Categories = "Cooldown"))
	FGameplayTag CooldownTag;
};

/** Transparent combat HUD. The persisted Widget Blueprint owns the editable Designer layout. */
UCLASS(Blueprintable)
class AESIRWARDEN_API UAesirCombatHUDWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** Pin a boss independently of lock-on, e.g. when an encounter starts. Null clears the pin. */
	UFUNCTION(BlueprintCallable, Category = "Aesir|HUD")
	void SetBossTarget(AActor* Target, FText DisplayName);

	/** Remove the encounter pin; automatic lock-on tracking may take over on the next refresh. */
	UFUNCTION(BlueprintCallable, Category = "Aesir|HUD")
	void ClearBossTarget();

	/** Rebind after possession changes. Also called automatically at 10 Hz. */
	UFUNCTION(BlueprintCallable, Category = "Aesir|HUD")
	void RefreshHUDSources();

	UFUNCTION(BlueprintPure, Category = "Aesir|HUD")
	AActor* GetDisplayedBoss() const { return DisplayedBoss.Get(); }

	/** Builds only an empty tree; never overwrites an authored Blueprint layout. */
	static void BuildDefaultHUDTree(UWidgetTree* Tree);

	/** Health/max ratios used by both the live HUD and Designer preview. */
	static float SafeRatio(float Value, float Maximum);

	/** Slots stay hidden until real abilities are configured in Class Defaults. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Aesir|HUD|Abilities")
	TArray<FAesirHUDAbilityEntry> AbilityEntries;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Aesir|HUD|Boss")
	bool bFollowLockedBoss = true;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Aesir|HUD|Style")
	FLinearColor HealthColor = FLinearColor(0.53f, 0.055f, 0.065f, 1.0f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Aesir|HUD|Style")
	FLinearColor GuardColor = FLinearColor(0.83f, 0.52f, 0.16f, 1.0f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Aesir|HUD|Style")
	FLinearColor BrokenGuardColor = FLinearColor(1.0f, 0.18f, 0.10f, 1.0f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Aesir|HUD|Preview", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PreviewHealthRatio = 0.72f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Aesir|HUD|Preview", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PreviewGuardRatio = 0.28f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Aesir|HUD|Preview")
	bool bPreviewBoss = true;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativePreConstruct() override;
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float DeltaSeconds) override;

private:
	void ResolveWidgets();
	void EnsureCombatReadouts();
	void BindPlayer(APawn* Pawn);
	void BindBoss(AActor* Boss);
	void UnbindPlayer();
	void UnbindBoss();
	void RefreshPlayerVitals();
	void RefreshBossVitals();
	void RefreshBossPoise();
	enum class EBossCue : uint8 { None, Parry, Dodge, Execute };
	void RefreshBossCue();
	void SetBossCue(EBossCue Cue);
	void RefreshRouteHint();
	void RefreshBurstIndicator();
	void RebuildAbilitySlots();
	void RefreshAbilitySlots();
	void HandlePlayerAttributeChanged(const FOnAttributeChangeData& Data);
	void HandleBossAttributeChanged(const FOnAttributeChangeData& Data);
	void HandleBossTelegraphStarted(EAesirAttackType AttackType, EAesirGuardInteraction GuardInteraction);
	void HandleBossTelegraphEnded();
	void HandleCombatCallout(const FText& CalloutText, FLinearColor Color, float Duration);

	TWeakObjectPtr<APawn> BoundPlayer;
	TWeakObjectPtr<UAbilitySystemComponent> PlayerASC;
	TWeakObjectPtr<UAbilitySystemComponent> BossASC;
	TWeakObjectPtr<UAesirCombatComponent> BossCombat;
	TWeakObjectPtr<AActor> PinnedBoss;
	TWeakObjectPtr<AActor> DisplayedBoss;
	TWeakObjectPtr<AAesirLevelFlowDirector> FlowDirector;
	TArray<TWeakObjectPtr<AAesirBossEntrance>> RouteMarkers;
	TWeakObjectPtr<AAesirCombatTutorial> RouteLesson;
	TWeakPtr<class SAesirSkillGuide> SkillGuide;
	TWeakObjectPtr<UBorder> MessageStrip;
	TWeakObjectPtr<UAesirDialoguePanel> Dialogue;
	TWeakObjectPtr<UTextBlock> DialogueLine;
	TWeakObjectPtr<UTextBlock> DialoguePrompt;
	FText SpokenLine;
	float SpeechRemaining = 0.f;
	bool bCaptionRequested = false;
	FString RemainingReply;
	void ShowReplyPage();
	FText RouteSpeech;
	void HandleAliceSpeech(const FText& Line, float Duration);
	void RefreshDialogue();
	UFUNCTION()
	void HandleLateReply(const FCompanionChatReply& Reply);
	TWeakObjectPtr<UWidget> RoutePanel;
	TWeakObjectPtr<UTextBlock> RouteText;
	TWeakObjectPtr<AActor> CurrentMarker;
	TWeakObjectPtr<AAesirCompanionCharacter> RouteCompanion;
	TSet<TWeakObjectPtr<AAesirBossEntrance>> AnnouncedMarkers;
	double MarkerEnteredAt = 0.0;
	FText PinnedBossName;
	bool bBossPinned = false;
	TOptional<EAesirGuardInteraction> Telegraph;
	EBossCue ActiveCue = EBossCue::None;
	TOptional<bool> LastPoiseBroken;
	bool bHealthInitialized = false;
	bool bAbilitySlotsBuilt = false;
	float LastHealth = -1.0f;
	float LastMaxHealth = -1.0f;
	float LastHealthRatio = 0.0f;
	float HealthTrailRatio = 0.0f;
	float HealthTrailDelay = 0.0f;
	float CombatCalloutTimeRemaining = 0.0f;
	TArray<FDelegateHandle> PlayerAttributeHandles;
	TArray<FDelegateHandle> BossAttributeHandles;
	FDelegateHandle BossTelegraphStartedHandle;
	FDelegateHandle BossTelegraphEndedHandle;
	FDelegateHandle CombatCalloutHandle;
	FTimerHandle RefreshTimer;

	// Resolved by name instead of generated variables so existing BP health graphs remain compatible.
	UPROPERTY(Transient)
	TObjectPtr<UProgressBar> PlayerHealthBar;

	UPROPERTY(Transient)
	TObjectPtr<UProgressBar> PlayerHealthTrail;

	UPROPERTY(Transient)
	TObjectPtr<UProgressBar> GuardPressureBar;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> HealthValueText;

	UPROPERTY(Transient)
	TObjectPtr<UImage> GuardIcon;

	UPROPERTY(Transient)
	TObjectPtr<UWidget> CachedBossPanel;

	UPROPERTY(Transient)
	TObjectPtr<UProgressBar> BossHealthBar;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> BossNameText;

	UPROPERTY(Transient)
	TObjectPtr<UHorizontalBox> AbilityPanel;

	struct FAbilitySlot
	{
		TWeakObjectPtr<UProgressBar> Shade;
		TWeakObjectPtr<UTextBlock> Time;
		int32 DisplayedSeconds = 0;
	};
	TArray<FAbilitySlot> AbilitySlots;

	TWeakObjectPtr<UWidget> BossDivider;
	TWeakObjectPtr<UProgressBar> BossPoiseBar;
	TWeakObjectPtr<UImage> ParryIcon;
	TWeakObjectPtr<UImage> DodgeIcon;
	TWeakObjectPtr<UImage> ExecutionIcon;
	TWeakObjectPtr<UImage> BurstIndicator;
	TWeakObjectPtr<UTextBlock> CombatCalloutText;
};
