// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "AliceVoiceSubsystem.generated.h"

class UAesirCompanionChatWidget;
class UAudioComponent;
struct FAliceCapture;

/** One push-to-talk turn per world. Only text crosses into the authenticated chat session. */
UCLASS()
class AESIRWARDEN_API UAliceVoiceSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float Delta) override;
	virtual TStatId GetStatId() const override;
	void Begin(UAesirCompanionChatWidget* Dialogue);
	void Release();
	void Cancel();
	void SpeakDialogue(UAesirCompanionChatWidget* Dialogue, const FString& Line);
	FString DialogueStatus() const;
	bool IsListening() const { return Capture.IsValid(); }
private:
	void Notice(const FString& Text);
	void OnFocus(bool bActive);
	void Speak(const FString& Line, bool bBattle);
	void StopPlayback();
	void Play(TArray<int16>&& PCM);
	void Transcribed(const FString& Text, const FString& Error);
	bool IsCurrent() const;
	TWeakObjectPtr<UAesirCompanionChatWidget> Panel;
	TWeakObjectPtr<UAudioComponent> Playing;
	TSharedPtr<FAliceCapture> Capture;
	FString Message;
	uint64 Turn = 0;
	uint64 Playback = 0;
	double Started = 0.;
	double Until = 0.;
	double StopAt = 0.;
	bool bBusy = false;
	bool bBattleMode = false;
	bool bActive = false;
};
