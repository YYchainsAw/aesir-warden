#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/HUD.h"
#include "AesirAnimationPreview.generated.h"

class UAnimSequence;
class USkeletalMeshComponent;
class UNiagaraComponent;
class ACameraActor;

// Used exclusively by the generated animation review map.
UCLASS(NotBlueprintable, Transient)
class AAesirAnimationPreviewMode : public AGameModeBase
{
    GENERATED_BODY()
public:
    AAesirAnimationPreviewMode();

#if WITH_EDITOR
    UFUNCTION(BlueprintCallable, Category="Animation Preview")
    static bool BindSparrowPreview(UAnimSequence* Copy, USkeletalMesh* Mesh, UAnimSequence* BasePose);
#endif
};

UCLASS(NotBlueprintable, Transient)
class AAesirAnimationPreviewHUD : public AHUD
{
    GENERATED_BODY()
public:
    AAesirAnimationPreviewHUD();
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual void DrawHUD() override;

private:
    void ChooseRole(int32 Index);
    void PlayClip(int32 Index);
    void Seek(float Time);
    void UpdateCamera();
    void UpdateEffect();
    void ClearEffect();
    void JumpGroup(int32 Direction);
    void PairMotion();
    void CollectAssets();

    struct FEntry
    {
        FString Name;
        FString Path;
        FString Group;
    };
    TArray<FEntry> Library[3];
    TArray<FEntry> Effects;
    TWeakObjectPtr<USkeletalMeshComponent> Actors[3];
    TWeakObjectPtr<ACameraActor> Camera;
    TWeakObjectPtr<UAnimSequence> Clip;
    TWeakObjectPtr<UNiagaraComponent> Effect;
    FTransform Origin;
    void FindByName();
    FString Query;
    bool bSearching = false;
    bool bFindEffect = false;
    int32 Match = INDEX_NONE;
    FString Error;
    FString Socket;
    int32 Role = 0;
    int32 Selection[3] = {0,0,0};
    int32 FX = 0;
    float Position = 0;
    float Speed = 1;
    float Angle = 24;
    float Distance = 565;
    float Elevation = 0.13f;
    bool bPaused = false;
    bool bShowUI = true;
    bool bFollow = true;
    bool bDrawSockets = false;
    bool bReady = false;
};
