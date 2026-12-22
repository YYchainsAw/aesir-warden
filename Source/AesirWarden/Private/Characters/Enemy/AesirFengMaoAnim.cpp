#include "Characters/Enemy/AesirFengMaoGuard.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "AnimationRuntime.h"

struct FFengMaoAnimProxy final : FAnimInstanceProxy
{
	explicit FFengMaoAnimProxy(UAnimInstance* Anim) : FAnimInstanceProxy(Anim) {}

	virtual void Initialize(UAnimInstance* Anim) override
	{
		FAnimInstanceProxy::Initialize(Anim);
		RegisterSlotNodeWithAnimInstance(Slot);
	}

	virtual void PreUpdate(UAnimInstance* Anim, float Delta) override
	{
		FAnimInstanceProxy::PreUpdate(Anim, Delta);
		const auto* Guard = Cast<AAesirFengMaoGuard>(Anim->TryGetPawnOwner());
		if (!Guard) return;
		Idle = Guard->Idle;
		Jog = Guard->Jog;
		const float Speed = Guard->GetVelocity().Size2D();
		MoveWeight = FMath::FInterpTo(MoveWeight, FMath::SmoothStep(5.f, 100.f, Speed), Delta, 14.f);
		IdleTime += Delta;
		JogTime += Delta * Speed / 330.f;

		const double SinceHit = Guard->GetWorld()->GetTimeSeconds() - Guard->HitAt;
		UAnimSequence* Next = nullptr;
		if (Guard->bDefeated) Next = Guard->Death;
		else if (Guard->IsStunned()) Next = Guard->Stagger;
		else if (SinceHit < .38 && !Guard->IsAttacking()) Next = Guard->Hit;
		if (Next != Reaction) ReactionTime = 0.f;
		Reaction = Next;
		ReactionTime += Delta;
		ReactionWeight = FMath::Min(1.f, ReactionTime * 12.f);
		if (Reaction && Reaction == Guard->Hit)
		{
			ReactionTime = SinceHit;
			ReactionWeight *= .7f * (1.f - FMath::SmoothStep(.14f, .38f, ReactionTime));
		}
	}

	virtual void UpdateAnimationNode(const FAnimationUpdateContext& Context) override
	{
		GetSlotWeight(Slot, SlotWeight, SourceWeight, TotalWeight);
		UpdateSlotNodeWeight(Slot, SlotWeight, Context.GetFinalBlendWeight());
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		if (!Idle || !Jog) { Output.ResetToRefPose(); return true; }
		auto Sample = [](UAnimSequence* Clip, float Time, FPoseContext& Pose)
		{
			FAnimationPoseData Data(Pose);
			Clip->GetAnimationPose(Data, FAnimExtractContext(double(Time)));
		};
		FPoseContext Stand(Output), JogPose(Output), Base(Output);
		Sample(Idle, FMath::Fmod(IdleTime, Idle->GetPlayLength()), Stand);
		Sample(Jog, FMath::Fmod(JogTime, Jog->GetPlayLength()), JogPose);
		FAnimationPoseData A(Stand), B(JogPose), Source(Base), Result(Output);
		FAnimationRuntime::BlendTwoPosesTogether(A, B, 1.f - MoveWeight, Source);
		if (SlotWeight > ZERO_ANIMWEIGHT_THRESH)
			SlotEvaluatePose(Slot, Source, SourceWeight, Result, SlotWeight, TotalWeight);
		else Output = Base;
		if (Reaction)
		{
			FPoseContext React(Output);
			Sample(Reaction, FMath::Min(ReactionTime, Reaction->GetPlayLength()), React);
			FAnimationPoseData Other(React);
			if (Reaction->IsValidAdditive())
			{
				// HitReact_Fwd stores deltas. Blending its zero scale as an absolute
				// pose shrinks every child bone again at each level of the skeleton.
				FAnimationRuntime::AccumulateAdditivePose(Result, Other, ReactionWeight, Reaction->GetAdditiveAnimType());
			}
			else
			{
				FPoseContext Blended(Output);
				FAnimationPoseData Final(Blended);
				FAnimationRuntime::BlendTwoPosesTogether(Result, Other, 1.f - ReactionWeight, Final);
				Output = Blended;
			}
		}
		Output.Pose[FCompactPoseBoneIndex(0)].SetTranslation(FVector::ZeroVector);
		return true;
	}

	virtual void PostEvaluate(UAnimInstance* Anim) override
	{
		FAnimInstanceProxy::PostEvaluate(Anim);
		if (!Reaction || ReactionTime < Reaction->GetPlayLength()) return;
		auto* Guard = Cast<AAesirFengMaoGuard>(Anim->TryGetPawnOwner());
		if (Guard && Guard->bDefeated && Reaction == Guard->Death)
			Guard->BeginDissolve();
	}

private:
	const FName Slot = TEXT("DefaultSlot");
	UAnimSequence* Idle = nullptr;
	UAnimSequence* Jog = nullptr;
	UAnimSequence* Reaction = nullptr;
	float MoveWeight = 0.f, IdleTime = 0.f, JogTime = 0.f;
	float ReactionTime = 0.f, ReactionWeight = 0.f;
	float SlotWeight = 0.f, SourceWeight = 1.f, TotalWeight = 0.f;
};

FAnimInstanceProxy* UAesirFengMaoAnim::CreateAnimInstanceProxy()
{
	return new FFengMaoAnimProxy(this);
}
