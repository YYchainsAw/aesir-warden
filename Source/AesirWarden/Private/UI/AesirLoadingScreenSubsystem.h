// Copyright (c) 2026 YYchainsaw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "AesirLoadingScreenSubsystem.generated.h"

class UFont;
class UStaticMesh;
class UGameViewportClient;
struct FWorldContext;

/** Lives across OpenLevel, including checkpoint retries which destroy the old game mode. */
UCLASS()
class UAesirLoadingScreenSubsystem final : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	void BeginReload();
	void ClearOverlay();
	bool IsShowing() const { return bLoading || Overlay.IsValid(); }

private:
	void BeforeMap(const FWorldContext& Context, const FString& Name);
	void AfterMap(UWorld* Loaded);
	TSharedRef<SWidget> BuildScreen();

	UPROPERTY(Transient)
	TObjectPtr<UFont> MenuFont;

	// Retain only reusable assets during a same-map restart, never actors or the outgoing world.
	UPROPERTY(Transient)
	TSet<TObjectPtr<UStaticMesh>> ReloadMeshes;

	TWeakObjectPtr<UGameViewportClient> Viewport;
	TSharedPtr<SWidget> Overlay;
	int32 TipIndex = INDEX_NONE;
	bool bLoading = false;
};
