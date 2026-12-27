#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/EditableTextBox.h"
#include "AesirCompanionChatWidget.generated.h"

class UCompanionChatSubsystem;
class UCompanionRecoverySubsystem;
class UButton;
class UScrollBox;
class UTextBlock;
struct FCompanionChatReply;

/** Native fallback chat panel. Authored widgets may inherit it and bind the optional controls. */
UCLASS()
class AESIRWARDEN_API UAesirCompanionChatWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	void ActivateChat();
	void DeactivateChat();
	void FocusChatInput();
	bool BeginVoice();
	void EndVoice();
	void SubmitVoice(const FString& Text);

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeDestruct() override;
	virtual void NativeTick(const FGeometry& Geometry, float DeltaTime) override;
	virtual FReply NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;

	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UEditableTextBox> ChatInput;

	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> Transcript;

	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> CompanionName;

	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> RecoveryStatus;

	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UButton> SynchronizationRetry;

	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UScrollBox> TranscriptScroll;

private:
	friend class FCompanionChatInputTest;
	UPROPERTY(Transient)
	TObjectPtr<class UFont> MenuFont;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> ConnectionLabel;
	UPROPERTY(Transient)
	TObjectPtr<UButton> RetryButton;
	UPROPERTY(Transient)
	TObjectPtr<UButton> CancelButton;

	void BuildFallbackPanel();
	void AppendLine(const FString& Speaker, const FString& Message);
	void SubmitMessage(const FString& Text, const TCHAR* Source);

	UFUNCTION()
	void SendMessage();

	UFUNCTION()
	void RequestClose();

	UFUNCTION()
	void RetryMessage();

	UFUNCTION()
	void CancelMessage();

	UFUNCTION()
	void HandleTextCommitted(const FText& Text, ETextCommit::Type CommitMethod);

	UFUNCTION()
	void HandleReply(const FCompanionChatReply& Reply);

	UFUNCTION()
	void HandleFailure(const FString& Error);

	UFUNCTION()
	void ResetConversation();

	UFUNCTION()
	void HandleCombatHandoff();

	UFUNCTION()
	void UpdateRecoveryStatus();

	UFUNCTION()
	void RetrySynchronization();

	TWeakObjectPtr<UCompanionChatSubsystem> BoundChat;
	TWeakObjectPtr<UCompanionRecoverySubsystem> BoundRecovery;
	TArray<FString> TranscriptLines;
	float StatusRefreshIn = 0.f;
	FString LastChatStatus;
	bool bSubmittingMessage = false;
};
