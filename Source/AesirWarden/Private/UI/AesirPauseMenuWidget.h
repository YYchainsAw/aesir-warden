// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "AesirPauseMenuWidget.generated.h"

class UButton;
class UAesirSettingsMenuWidget;

UCLASS()
class UAesirPauseMenuWidget final : public UUserWidget
{
	GENERATED_BODY()

public:
	void FocusResume();

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeDestruct() override;
	virtual FReply NativeOnPreviewKeyDown(const FGeometry& Geometry, const FKeyEvent& Key) override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;

private:
	UFUNCTION() void Resume();
	UFUNCTION() void Settings();
	UFUNCTION() void CloseSettings();
	UFUNCTION() void ReturnToMenu();
	UFUNCTION() void Quit();

	UPROPERTY(Transient)
	TObjectPtr<UAesirSettingsMenuWidget> SettingsPage;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UButton>> Actions;
	TWeakObjectPtr<UButton> Selected;
	TWeakObjectPtr<UButton> LastHover;
};
