#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "AesirBossAnimInstance.generated.h"

class UAnimSequence;
class USkeletalMeshComponent;

namespace AesirBossGait
{
	struct FStride
	{
		int32 Direction;
		float DirectionBlend;
		float Run;
		float Travel;
		float CyclesPerSecond;
	};

	FStride Resolve(FVector LocalVelocity);
	bool LoadClips(const USkeleton* Skeleton, TArray<TObjectPtr<UAnimSequence>>& Clips);
}

/** Native base pose for the tagged match boss. Combat retains the DefaultSlot montage track. */
UCLASS(Transient)
class UAesirBossAnimInstance final : public UAnimInstance
{
	GENERATED_BODY()
public:
	static bool Install(USkeletalMeshComponent& Mesh);
	void ReactToContact(bool bBlocked);

private:
	friend struct FAesirBossAnimProxy;
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> Clips;
	bool bHit = false;
	bool bGuardHit = false;
};
