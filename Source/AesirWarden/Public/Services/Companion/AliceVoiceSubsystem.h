// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "HttpFwd.h"
#include "AliceVoiceSubsystem.generated.h"

class UAesirCompanionChatWidget;
class UCompanionChatSubsystem;
struct FAliceCapture;

/** One push-to-talk turn per world. V uses scoped cloud recognition. B stays local. */
UCLASS()
class AESIRWARDEN_API UAliceVoiceSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float Delta) override;
	virtual TStatId GetStatId() const override;
	enum class EInput : uint8 { ChatPanel, Gameplay, BattleOrder };
	void Begin(EInput Input, UAesirCompanionChatWidget* Dialogue = nullptr);
	void Release(EInput Input);
	void Cancel();
	static FString NormalizeDialogue(const FString& Text);
	FString DialogueStatus() const;
	bool IsListening() const { return Capture.IsValid(); }
private:
	void Notice(const FString& Text);
	void OnFocus(bool bActive);
	void StartCapture(EInput Input, UAesirCompanionChatWidget* Dialogue);
	void StopWatchingRequest();
	UFUNCTION()
	void HandleVoiceFailure(const FString& Error);
	void Transcribed(const FString& Text, const FString& Error);
	bool IsCurrent() const;
	TWeakObjectPtr<UAesirCompanionChatWidget> Panel;
	TWeakObjectPtr<UCompanionChatSubsystem> PendingChat;
	FHttpRequestPtr VoiceRequest;
	TSharedPtr<FAliceCapture> Capture;
	FString Message;
	uint64 Turn = 0;
	double Started = 0.;
	double Until = 0.;
	double BurstPressedAt = -1.;
	bool bBusy = false;
	EInput Mode = EInput::Gameplay;
	bool bActive = false;
};
