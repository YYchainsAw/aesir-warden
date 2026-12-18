#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraActor.h"
#include "AesirExecutionCamera.generated.h"

class ACharacter;
class APlayerController;

struct FAesirExecutionCamera
{
	static void Begin(ACharacter* Player, AActor* Boss, float Duration);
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
	void Finish();
	bool IsClear(const FVector& From, const FVector& To) const;

	TWeakObjectPtr<APlayerController> Viewer;
	TWeakObjectPtr<AActor> Previous;
	TWeakObjectPtr<AActor> Opponent;
	FVector Start;
	FVector Destination;
	FVector Focus;
	float DurationSeconds = 0.f;
	float Elapsed = 0.f;
};
