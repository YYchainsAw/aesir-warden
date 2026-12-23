#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraActor.h"
#include "AesirExecutionCamera.generated.h"

class ACharacter;
class APlayerController;

struct FAesirExecutionCamera
{
	static void Begin(ACharacter* Player, AActor* Boss, float Duration, bool bKneeling = false);
	/** Drive the paired take by montage position. Duration remains the recovery timeout. */
	static void Update(ACharacter* Player, float NormalizedPosition);
	static void End(ACharacter* Player);
};

/** Owns only a transient view target. No gameplay or match state depends on this shot. */
UCLASS(Transient, NotPlaceable)
class AAesirExecutionShot final : public ACameraActor
{
	GENERATED_BODY()

public:
	AAesirExecutionShot(const FObjectInitializer& ObjectInitializer);
	virtual void Tick(float DeltaSeconds) override;

private:
	friend struct FAesirExecutionCamera;
	struct FShotKey
	{
		float Position;
		FVector Eye;
		FVector Aim;
		float FOV;
	};
	bool Compose(bool bPaired, float Motion);
	void FrameAt(float Position, bool bCut);
	void Finish();
	bool IsClear(const FVector& From, const FVector& To) const;

	TWeakObjectPtr<APlayerController> Viewer;
	TWeakObjectPtr<AActor> Previous;
	TWeakObjectPtr<AActor> Opponent;
	TArray<FShotKey, TInlineAllocator<5>> Frames;
	TArray<TWeakObjectPtr<AActor>> ExcludedFromShot;
	bool bWaitingForInput = false;
	float MontagePosition = -1.f;
	float DurationSeconds = 0.f;
	float Elapsed = 0.f;
};
