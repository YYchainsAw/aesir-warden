#if WITH_DEV_AUTOMATION_TESTS

#include "Abilities/Boss/AesirBossAttackTiming.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Misc/PackageName.h"
#include "AI/Boss/AesirBossPolicyClientComponent.h"
#include "AI/Boss/AesirBossTelemetryComponent.h"
#include "AI/Boss/AesirBossActionComponent.h"
#include "Misc/AutomationTest.h"
#include "Combat/AesirPoiseComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirPhaseTwoPacingTest,
	"Aesir.Boss.AttackTiming.PhaseTwoPacing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirPhaseTwoPacingTest::RunTest(const FString&)
{
	FAesirBossObservation Base;
	Base.WorldTimeSeconds = 10.f;
	Base.DistanceToTarget = 170.f;
	Base.bDodgeAvailable = Base.bDisengageAvailable = Base.bUnblockableAreaSkillAvailable = true;
	auto Sample = Base;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, true, 11.f, 12.f);
	TestTrue(TEXT("No approach or attack leaves original choices intact"), Sample.bDodgeAvailable && Sample.bUnblockableAreaSkillAvailable);
	Base.bLightAttackAvailable = true;
	Sample = Base;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, true, 11.f, 12.f);
	TestTrue(TEXT("Retreats share recovery"), !Sample.bDodgeAvailable && !Sample.bDisengageAvailable);
	TestTrue(TEXT("Area recovery preserves valid attacks only"), !Sample.bUnblockableAreaSkillAvailable &&
		Sample.bLightAttackAvailable && !Sample.bHeavyAttackAvailable);
	Sample = Base;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, true, 10.f, 10.f);
	TestTrue(TEXT("Cooldown boundary reopens choices"), Sample.bDodgeAvailable && Sample.bUnblockableAreaSkillAvailable);
	Sample.DistanceToTarget = 650.f;
	Sample.bPursueAvailable = true;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, true, 0.f, 0.f);
	TestTrue(TEXT("Close distance instead of retreating or slamming empty ground"),
		Sample.bPursueAvailable && !Sample.bDodgeAvailable && !Sample.bDisengageAvailable && !Sample.bUnblockableAreaSkillAvailable);
	TestFalse(TEXT("A distant second-phase target is outside stationary sword reach"), Sample.bLightAttackAvailable);

	Base.bPursueAvailable = Base.bHeavyAttackAvailable = Base.bGapCloserSkillAvailable = Base.bDefendAvailable = true;
	Base.DistanceToTarget = 465.f;
	Sample = Base;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, false, 11.f, 12.f);
	TestTrue(TEXT("An opening retreat cannot immediately chain into a distant dodge"),
		!Sample.bDodgeAvailable && !Sample.bDisengageAvailable && Sample.bPursueAvailable);
	TestTrue(TEXT("Phase one keeps midrange cuts and defense during area cooldown"),
		Sample.bLightAttackAvailable && Sample.bHeavyAttackAvailable && Sample.bDefendAvailable && !Sample.bUnblockableAreaSkillAvailable);
	Sample = Base;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, false, 11.f, 10.f);
	TestTrue(TEXT("Phase one can slam again at expiry"), Sample.bUnblockableAreaSkillAvailable);
	Sample = Base;
	Sample.DistanceToTarget = 330.f;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, false, 11.f, 12.f);
	TestTrue(TEXT("Re-entry after a retreat gives a melee exchange"), !Sample.bDodgeAvailable && !Sample.bDisengageAvailable);
	Sample = Base;
	Sample.DistanceToTarget = 170.f;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, false, 10.f, 12.f);
	TestTrue(TEXT("At cooldown expiry the boss can evade at point blank"), Sample.bDodgeAvailable && Sample.bDisengageAvailable);
	Sample = Base;
	Sample.DistanceToTarget = 937.f;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, false, 10.f, 12.f);
	TestTrue(TEXT("Outside stationary reach keep the warped strike, pursuit and recovered evasion"),
		!Sample.bLightAttackAvailable && !Sample.bHeavyAttackAvailable && Sample.bGapCloserSkillAvailable &&
		Sample.bPursueAvailable && Sample.bDodgeAvailable && Sample.bDisengageAvailable);
	Sample = Base;
	Sample.DistanceToTarget = 937.f;
	Sample.bPursueAvailable = false;
	UAesirBossPolicyClientComponent::ApplyDecisionPacing(Sample, false, 11.f, 12.f);
	TestTrue(TEXT("Unavailable pursuit cannot force a gap closer"), Sample.bDodgeAvailable && Sample.bLightAttackAvailable);

	using Client = UAesirBossPolicyClientComponent;
	float LastExchange = -1.f;
	Base.bValid = true;
	Base.BossHealth = 850.f;
	Base.TargetHealth = 120.f;
	TestFalse(TEXT("Start the clock at the first live sample"), Client::UpdateExchangeClock({}, Base, LastExchange));
	Sample = Base;
	Sample.WorldTimeSeconds += 9.9f;
	TestFalse(TEXT("Ordinary spacing is unaffected"), Client::UpdateExchangeClock(Base, Sample, LastExchange));
	Base = Sample;
	TestFalse(TEXT("A paused world cannot advance the clock"), Client::UpdateExchangeClock(Base, Sample, LastExchange));
	Sample.WorldTimeSeconds = 20.f;
	TestTrue(TEXT("Ten seconds without health changes permits re-entry"), Client::UpdateExchangeClock(Base, Sample, LastExchange));
	LastExchange = -1.f;
	TestFalse(TEXT("A replacement target with identical health starts fresh"), Client::UpdateExchangeClock(Base, Sample, LastExchange));
	TestEqual(TEXT("Start at the target's first observation"), LastExchange, 20.f);
	Client::ApplyDecisionPacing(Sample, false, 0.f, 0.f, true);
	TestTrue(TEXT("A stale midrange exchange offers the model pursuit and a legal dash"),
		Sample.bPursueAvailable && Sample.bGapCloserSkillAvailable && !Sample.bDodgeAvailable &&
		!Sample.bDisengageAvailable && !Sample.bDefendAvailable && !Sample.bLightAttackAvailable &&
		!Sample.bHeavyAttackAvailable && !Sample.bUnblockableAreaSkillAvailable);
	Sample = Base;
	Sample.DistanceToTarget = 195.f;
	Sample.bLightAttackAvailable = Sample.bHeavyAttackAvailable = Sample.bPursueAvailable = false;
	Sample.bGapCloserSkillAvailable = Sample.bUnblockableAreaSkillAvailable = false;
	Client::ApplyDecisionPacing(Sample, false, 0.f, 0.f, true);
	TestTrue(TEXT("Return to guard at the end of pursuit while the sword cools down"),
		Sample.bDefendAvailable && !Sample.bDodgeAvailable && !Sample.bDisengageAvailable);
	Sample = Base;
	Sample.DistanceToTarget = 175.f;
	Sample.bTargetAttacking = true;
	Client::ApplyDecisionPacing(Sample, false, 0.f, 0.f, true);
	TestTrue(TEXT("A live player attack still allows a defensive answer"), Sample.bDodgeAvailable && Sample.bDisengageAvailable);
	Sample = Base;
	Sample.WorldTimeSeconds = 31.f;
	Sample.TargetHealth -= 5.f;
	TestFalse(TEXT("Player damage ends the rush"), Client::UpdateExchangeClock(Base, Sample, LastExchange));
	Base = Sample;
	Sample.WorldTimeSeconds += 12.f;
	Sample.BossHealth -= 8.f;
	TestFalse(TEXT("An arrow also ends the rush"), Client::UpdateExchangeClock(Base, Sample, LastExchange));
	Base = Sample;
	Sample.WorldTimeSeconds = 1.f;
	TestFalse(TEXT("A fresh world resets the exchange clock"), Client::UpdateExchangeClock(Base, Sample, LastExchange));
	TestEqual(TEXT("Retry uses the new clock"), LastExchange, 1.f);

	// Exercise the eight usable actions in every combination, including GAS busy.
	Base.WorldTimeSeconds = 10.f;
	for (int32 Mask = 0; Mask < 256; ++Mask)
	{
		Base.bLightAttackAvailable = (Mask & 1) != 0;
		Base.bHeavyAttackAvailable = (Mask & 2) != 0;
		Base.bDefendAvailable = (Mask & 4) != 0;
		Base.bDodgeAvailable = (Mask & 8) != 0;
		Base.bPursueAvailable = (Mask & 16) != 0;
		Base.bDisengageAvailable = (Mask & 32) != 0;
		Base.bGapCloserSkillAvailable = (Mask & 64) != 0;
		Base.bUnblockableAreaSkillAvailable = (Mask & 128) != 0;
		for (bool bPhaseTwo : {false, true})
		{
			for (float Distance : {170.f, 460.f, 750.f})
			{
				for (bool bStalled : {false, true})
				{
					Sample = Base;
					Sample.DistanceToTarget = Distance;
					Client::ApplyDecisionPacing(Sample, bPhaseTwo, 11.f, 12.f, bStalled);
					const int32 Remaining = int32(Sample.bLightAttackAvailable) | Sample.bHeavyAttackAvailable << 1 |
						Sample.bDefendAvailable << 2 | Sample.bDodgeAvailable << 3 | Sample.bPursueAvailable << 4 |
						Sample.bDisengageAvailable << 5 | Sample.bGapCloserSkillAvailable << 6 |
						Sample.bUnblockableAreaSkillAvailable << 7;
					if ((Remaining & ~Mask) != 0 || Sample.bUseAbilityAvailable || (Remaining == 0) != (Mask == 0))
					{
						AddError(FString::Printf(TEXT("Invalid options %d -> %d at %.0f cm, phase two %d stalled %d"),
							Mask, Remaining, Distance, int32(bPhaseTwo), int32(bStalled)));
						return false;
					}
				}
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossAttackTimingTest,
	"Aesir.Boss.AttackTiming.Playback", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossAttackTimingTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
	using Action = EAesirBossAction;
	TestTrue(TEXT("Phase one heavy is punishable"), OpeningDuration(Action::HeavyAttack, false, false, false) > 1.f);
	const float LightOpening = OpeningDuration(Action::LightAttack, false, false, false);
	TestTrue(TEXT("The final light cut offers one short punish"),
		LightOpening > 1.f && LightOpening < OpeningDuration(Action::LightAttack, true, false, true));
	TestEqual(TEXT("A possible phase two light link has no early opening"), OpeningDuration(Action::LightAttack, true, false, false), 0.f);
	TestEqual(TEXT("No fake opening before the link decision"), OpeningDuration(Action::HeavyAttack, true, false, false), 0.f);
	TestTrue(TEXT("A declined phase two chain exposes the boss"), OpeningDuration(Action::LightAttack, true, false, true) > 1.f);
	TestTrue(TEXT("A full follow through leaves the longest opening"),
		OpeningDuration(Action::LightAttack, true, true, false) > OpeningDuration(Action::HeavyAttack, true, false, true));
	TestTrue(TEXT("Dash recovery is punishable"), OpeningDuration(Action::GapCloserSkill, false, false, false) > 1.5f);
	TestEqual(TEXT("No opening before a possible dash link"), OpeningDuration(Action::GapCloserSkill, true, false, false), 0.f);
	TestTrue(TEXT("Reward a two-second return after the chain"), OpeningDuration(Action::HeavyAttack, true, true, false) > 2.f);
	TestEqual(TEXT("First landed contact, including a delayed return"), ContactDamageScale(0), 0.70f);
	TestTrue(TEXT("Two heavy contacts cost 28.5 HP"), FMath::IsNearlyEqual(
		30.f * (ContactDamageScale(0) + ContactDamageScale(1)), 28.5f, KINDA_SMALL_NUMBER));
	TestTrue(TEXT("Three light contacts cost 22.0 HP"), FMath::IsNearlyEqual(
		20.f * (ContactDamageScale(0) + ContactDamageScale(1) + ContactDamageScale(2)), 22.0f, KINDA_SMALL_NUMBER));
	TestTrue(TEXT("Leave 140ms to evade"), FMath::IsNearlyEqual(LockPosition(0.75f, 0.14f), 0.61f));
	TestEqual(TEXT("Preserve short windup"), LockPosition(0.1f, 0.14f), 0.05f);
	TestEqual(TEXT("No window falls back to actual notify"), LockPosition(-1.0f, 0.14f), -1.0f);
	TestEqual(TEXT("Zero lead keeps original tracking"), LockPosition(0.8f, 0.0f), -1.0f);

	float Furthest = 0.0f;
	double LastProgress = 10.0;
	TestFalse(TEXT("Forward motion"), IsStalled(0.2f, 10.5, Furthest, LastProgress));
	TestFalse(TEXT("Brief hit stop"), IsStalled(0.2f, 10.65, Furthest, LastProgress));
	TestFalse(TEXT("Slow advance"), IsStalled(0.21f, 11.0, Furthest, LastProgress));
	TestFalse(TEXT("Brief section rewind"), IsStalled(0.1f, 11.5, Furthest, LastProgress));
	TestTrue(TEXT("Loop cannot hold the ability forever"), IsStalled(0.2f, 12.0, Furthest, LastProgress));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossAttackAssetsTest,
	"Aesir.Boss.AttackTiming.Montages", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossAttackAssetsTest::RunTest(const FString& Parameters)
{
	for (const TCHAR* Clip : {TEXT("LightAttack"), TEXT("HeavyAttack"), TEXT("Dash_Fw"), TEXT("AreaAttack")})
	{
		const FString Path = FString::Printf(
			TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Montages/Attack/AM_Boss_%s.AM_Boss_%s"),
			Clip, Clip);
		const UAnimMontage* Montage = LoadObject<UAnimMontage>(nullptr, *Path);
		if (!TestNotNull(Clip, Montage))
			continue;

#if WITH_EDITOR
		if (FCString::Strcmp(Clip, TEXT("AreaAttack")) == 0)
		{
			// The opener uses a deliberate trim of Recall. Refreshing the source
			// length must never stretch the attack or its damage windows.
			TestTrue(TEXT("Area trim stays at 2.5 seconds"), FMath::IsNearlyEqual(Montage->GetPlayLength(), 2.5f));
			for (const auto& Slot : Montage->SlotAnimTracks)
				for (const FAnimSegment& Segment : Slot.AnimTrack.AnimSegments)
					TestFalse(TEXT("Area segment matches its source metadata"), Segment.IsPlayLengthOutOfDate());
		}
#endif
		const float Window = AesirBossAttackTiming::FirstWindowPosition(*Montage);
		const float End = AesirBossAttackTiming::LastWindowEnd(*Montage);
		AddInfo(FString::Printf(TEXT("%s first window %.3fs of %.3fs last end %.3fs"),
			Clip, Window, Montage->GetPlayLength(), End));
		TestTrue(FString::Printf(TEXT("%s ends its final damage window"), Clip),
			End > Window && End <= Montage->GetPlayLength() + KINDA_SMALL_NUMBER);
		const auto Opener = FCString::Strcmp(Clip, TEXT("HeavyAttack")) == 0
			? EAesirBossAction::HeavyAttack : EAesirBossAction::LightAttack;
		TestTrue(FString::Printf(TEXT("%s leaves time to link"), Clip),
			End + AesirBossAttackTiming::LinkDelay(Opener) < Montage->GetPlayLength());
		TestTrue(FString::Printf(TEXT("%s has windup and attack window"), Clip),
			Window > 0.0f && Window < Montage->GetPlayLength());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossBladeTest,
	"Aesir.Boss.AttackTiming.Blade", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossBladeTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
	for (const bool bLight : {true, false})
	{
		const FString Root = TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/");
		const FString Name = bLight ? TEXT("AM_Boss_LightAttack") : TEXT("AM_Boss_HeavyAttack");
		const FString Path = Root + TEXT("Montages/Attack/") + Name + TEXT(".") + Name;
		const auto* Opener = LoadObject<UAnimMontage>(nullptr, *Path);
		if (!TestNotNull(TEXT("Base attack"), Opener)) continue;
		if (bLight)
			TestTrue(TEXT("Reversal skips at least the first window"),
				ReversalStart(*Opener) > FirstWindowPosition(*Opener));

		const auto Action = bLight ? EAesirBossAction::LightAttack : EAesirBossAction::HeavyAttack;
		TestNull(TEXT("Phase one cannot follow"), SelectBladeMove(Action, false, true));
	}
	TestNull(TEXT("Preserve dash warp"), SelectBladeMove(EAesirBossAction::GapCloserSkill, true, false));
	struct FCase { EAesirBossAction Action; bool PhaseTwo; bool Follow; int32 Count; const TCHAR* Opener; bool Alternate = false; };
	using EAction = EAesirBossAction;
	const FCase Cases[] = {
		{EAction::LightAttack, false, false, 3, TEXT("LightAttack")},
		{EAction::LightAttack, true, false, 3, TEXT("LightAttack")},
		{EAction::LightAttack, false, false, 3, TEXT("LightAttack"), true},
		{EAction::HeavyAttack, true, false, 2, TEXT("HeavyAttack"), true},
		{EAction::HeavyAttack, false, false, 2, TEXT("HeavyAttack")},
		{EAction::UnblockableAreaSkill, false, false, 1, TEXT("AreaAttack")},
		{EAction::LightAttack, true, true, 1, TEXT("LightAttack")},
		{EAction::HeavyAttack, true, true, 1, TEXT("HeavyAttack")}
	};
	const auto Preloaded = BladePaths();
	TestEqual(TEXT("Distinct combat clips including phase brace"), Preloaded.Num(), static_cast<int32>(UE_ARRAY_COUNT(Cases)) + 1);
	TestTrue(TEXT("Brace streams with attack variants"), Preloaded.Contains(PhaseBracePath()));
	const auto* Brace = Cast<UAnimSequence>(PhaseBracePath().TryLoad());
	if (TestNotNull(TEXT("Playable phase brace"), Brace))
		TestTrue(TEXT("Combat lookup finds the brace"), PhaseBracePath().ResolveObject() == Brace && Brace->GetPlayLength() > 0.f);
	for (const auto& Case : Cases)
	{
		const auto* Move = SelectBladeMove(Case.Action, Case.PhaseTwo, Case.Follow, Case.Alternate);
		if (!TestNotNull(TEXT("Assigned move"), Move)) continue;
		const FString Path = FString::Printf(TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Montages/Attack/AM_Boss_%s.AM_Boss_%s"), Case.Opener, Case.Opener);
		const auto* Opener = LoadObject<UAnimMontage>(nullptr, *Path);
		const auto Clip = BladePath(*Move);
		TestTrue(TEXT("Preload includes this variant"), Preloaded.Contains(Clip));
		auto* Sequence = Cast<UAnimSequence>(Clip.TryLoad());
		TestTrue(TEXT("Combat lookup finds resident clip"), Clip.ResolveObject() == Sequence);
		if (!TestNotNull(TEXT("Attack slot"), Opener) || !TestNotNull(Move->Clip, Sequence)) continue;
		if (Brace) TestTrue(TEXT("Brace and attack use the same skeleton"), Brace->GetSkeleton() == Sequence->GetSkeleton());
		const FContact NoRecovery[] = {{.4f, Sequence->GetPlayLength()}};
		const FContact Overlap[] = {{.4f, .6f}, {.58f, .80f}};
		TestNull(TEXT("Require recovery frames"), BladeMontage(*Opener, Sequence, NoRecovery));
		TestNull(TEXT("No overlapping contacts"), BladeMontage(*Opener, Sequence, Overlap));
		const auto* Montage = BladeMontage(*Opener, Sequence, Move->Contacts);
		if (!TestNotNull(TEXT("Playable greatsword montage"), Montage)) continue;
		TestEqual(TEXT("Swing count"), Montage->Notifies.Num(), Case.Count);
		TestTrue(TEXT("Windup"), FMath::IsNearlyEqual(FirstWindowPosition(*Montage), Move->Contacts[0].Start));
		TestTrue(TEXT("Last contact"), FMath::IsNearlyEqual(LastWindowEnd(*Montage), Move->Contacts.Last().End));
		const float BlendAt = Montage->GetPlayLength() - Montage->BlendOutTriggerTime;
		TestTrue(TEXT("All contacts complete before blend"), LastWindowEnd(*Montage) < BlendAt);
		if (!Case.Follow)
			TestTrue(TEXT("Link before blend out"), LastWindowEnd(*Montage) + LinkDelay(Case.Action) < BlendAt);
		for (int32 Index = 0; Index < Move->Contacts.Num(); ++Index)
		{
			const auto& Hit = Move->Contacts[Index];
			TestEqual(TEXT("Only return strikes re-arm the telegraph"),
				IsReturnWindup(*Montage, Hit.Start - .2f, .32f), Index > 0);
			TestFalse(TEXT("No cue during damage"), IsReturnWindup(*Montage, Hit.Start + .05f, .48f));
		}
		TestFalse(TEXT("No late cue"), IsReturnWindup(*Montage, LastWindowEnd(*Montage) + .1f, .48f));
		AddInfo(FString::Printf(TEXT("%s %d contacts"), *Sequence->GetName(), Montage->Notifies.Num()));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossBladeRotationTest,
	"Aesir.Boss.AttackTiming.Rotation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossBladeRotationTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
	using EAction = EAesirBossAction;
	auto* Actions = NewObject<UAesirBossActionComponent>();
	for (auto Action : {EAction::LightAttack, EAction::HeavyAttack})
	{
		TestFalse(TEXT("Start with normal opener"), Actions->UseAlternateOpener(Action));
		Actions->RecordBladeOpener(Action);
		TestTrue(TEXT("Alternate after successful opener"), Actions->UseAlternateOpener(Action));
		TestTrue(TEXT("Distinct attack"), SelectBladeMove(Action, false, false, true) != SelectBladeMove(Action, false, false));
		TestTrue(TEXT("Keep phase follow-up"), SelectBladeMove(Action, true, true, true) == SelectBladeMove(Action, true, true));
		Actions->RecordBladeOpener(Action);
		TestFalse(TEXT("Return to original"), Actions->UseAlternateOpener(Action));
		Actions->RecordBladeOpener(Action);
	}
	Actions->EndEncounter();
	TestFalse(TEXT("Reset light on retry"), Actions->UseAlternateOpener(EAction::LightAttack));
	TestFalse(TEXT("Reset heavy on retry"), Actions->UseAlternateOpener(EAction::HeavyAttack));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossPhaseTwoTest,
	"Aesir.Boss.AttackTiming.PhaseTwo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossPhaseTwoTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
	TestFalse(TEXT("Tutorial is excluded"), ShouldEnterPhaseTwo(false, 10.f, 100.f));
	TestFalse(TEXT("Above half"), ShouldEnterPhaseTwo(true, 50.1f, 100.f));
	TestTrue(TEXT("Exactly half"), ShouldEnterPhaseTwo(true, 50.f, 100.f));
	TestFalse(TEXT("Lethal damage"), ShouldEnterPhaseTwo(true, 0.f, 100.f));
	TestFalse(TEXT("Uninitialized health"), ShouldEnterPhaseTwo(true, 1.f, 0.f));
	TestTrue(TEXT("A stagger leads into the shorter brace"), BraceDuration(1.5) < BraceDuration(PhaseBraceDelay));
	TestTrue(TEXT("Normal brace ends before attacks resume"), PhaseBraceDelay + BraceDuration(PhaseBraceDelay) < PhaseBreather);
	TestTrue(TEXT("A combo cannot follow immediately after the brace"), PhaseFirstLinkDelay > PhaseBreather + 1.f);
	TestFalse(TEXT("Phase one unchanged"), CanLink(false, 3., 0., 190.f, 1.f));
	TestFalse(TEXT("Player escaped"), CanLink(true, 3., 0., 340.f, 1.f));
	TestFalse(TEXT("Side roll escapes"), CanLink(true, 3., 0., 190.f, 0.f));
	TestFalse(TEXT("Chain cooling down"), CanLink(true, 9.99, 10., 190.f, 1.f));
	TestTrue(TEXT("Ready in front"), CanLink(true, 10., 10., 190.f, 1.f));
	const double Resume = BraceResumeAt(0., PhaseBraceDelay);
	TestTrue(TEXT("Normal transition leaves a full approach and strike"), Resume >= 2.0);
	TestTrue(TEXT("Late brace preserves a short punish after stagger"), BraceResumeAt(0., 1.5) > 1.5 + 1.4);
	// A heavy started at 2.1s can still be swinging at 4.6s, past the first link gate.
	TestFalse(TEXT("A committed single strike cannot turn into a chain mid-swing"),
		CanLink(true, Resume + .05, PhaseFirstLinkDelay, 190.f, 1.f));
	TestTrue(TEXT("Next opener can chain when the gate expires"),
		CanLink(true, PhaseFirstLinkDelay, PhaseFirstLinkDelay, 190.f, 1.f));
	TestTrue(TEXT("Phase two offers a longer dodge window"),
		LockPosition(0.994f, PhaseLockLead) < LockPosition(0.994f, 0.14f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossCounterWindowTest,
	"Aesir.Boss.AttackTiming.CounterWindow", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossCounterWindowTest::RunTest(const FString& Parameters)
{
	const UWorld::InitializationValues Init = UWorld::InitializationValues()
		.InitializeScenes(false).AllowAudioPlayback(false).CreateNavigation(false)
		.CreateAISystem(false).ShouldSimulatePhysics(false).SetTransactional(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("AesirBossCounterTest")),
		GetTransientPackage(), true, ERHIFeatureLevel::Num, &Init);
	if (!TestNotNull(TEXT("Counter test world"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	AActor* Owner = World->SpawnActor<AActor>();
	if (TestNotNull(TEXT("Poise owner"), Owner))
	{
		auto* Poise = NewObject<UAesirPoiseComponent>(Owner);
		Owner->AddInstanceComponent(Poise);
		Poise->RegisterComponent();
		const float Max = Poise->GetMaxPoise();
		TestFalse(TEXT("No initial exposure"), Poise->IsCounterWindowOpen());
		TestTrue(TEXT("Open after swing"), Poise->OpenCounterWindow(1.2f));
		TestTrue(TEXT("The boss cannot start a new dodge at recovery start"), Poise->IsInCounterRecovery());
		Poise->ApplyPoiseDamage(0.f);
		TestTrue(TEXT("Zero cannot consume bonus"), Poise->IsCounterWindowOpen());
		Poise->ApplyPoiseDamage(10.f);
		TestFalse(TEXT("Successful punish releases the action gate"), Poise->IsInCounterRecovery());
		TestEqual(TEXT("First strike doubles poise damage"), Poise->GetCurrentPoise(), Max - 20.f);
		Poise->ApplyPoiseDamage(10.f);
		TestEqual(TEXT("Second strike is normal"), Poise->GetCurrentPoise(), Max - 30.f);
		Poise->OpenCounterWindow(AesirBossAttackTiming::OpeningDuration(EAesirBossAction::HeavyAttack, false, false, false));
		for (int32 Frame = 0; Frame < 13; ++Frame) World->Tick(LEVELTICK_TimeOnly, 0.1f);
		TestTrue(TEXT("Heavy recovery holds through a delayed approach"), Poise->IsInCounterRecovery());
		for (int32 Frame = 0; Frame < 7; ++Frame) World->Tick(LEVELTICK_TimeOnly, 0.1f);
		TestTrue(TEXT("The bonus outlasts forced recovery"), !Poise->IsInCounterRecovery() && Poise->IsCounterWindowOpen());
		const double BraceAt = AesirBossAttackTiming::PhaseBraceDelay;
		const float BraceOpening = static_cast<float>(AesirBossAttackTiming::BraceResumeAt(0., BraceAt) - BraceAt);
		Poise->ResetPoise();
		TestTrue(TEXT("Brace permits a single punish"), Poise->OpenCounterWindow(BraceOpening));
		for (int32 Frame = 0; Frame < 15; ++Frame) World->Tick(LEVELTICK_TimeOnly, 0.1f);
		TestTrue(TEXT("A delayed heavy can still connect during the brace"), Poise->IsCounterWindowOpen());
		Poise->ApplyPoiseDamage(10.f);
		Poise->ApplyPoiseDamage(10.f);
		TestEqual(TEXT("The brace bonus is consumed once"), Poise->GetCurrentPoise(), Max - 30.f);
		Poise->OpenCounterWindow(0.05f);
		World->Tick(LEVELTICK_TimeOnly, 0.1f);
		TestFalse(TEXT("Missed opportunity expires"), Poise->IsCounterWindowOpen());
		Poise->OpenCounterWindow(1.2f);
		Poise->ResetPoise();
		TestFalse(TEXT("Reset clears exposure"), Poise->IsCounterWindowOpen());
		Poise->OpenCounterWindow(1.2f);
		TestTrue(TEXT("Bonus can trigger break"), Poise->ApplyPoiseDamage(Max / 2.f));
		TestFalse(TEXT("No opening on broken poise"), Poise->OpenCounterWindow(1.2f));
	}
	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossComboChoiceTest,
	"Aesir.Boss.AttackTiming.ComboChoice", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossComboChoiceTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
	using Action = EAesirBossAction;
	for (const auto Opener : {Action::LightAttack, Action::GapCloserSkill, Action::UnblockableAreaSkill,
		Action::HeavyAttack})
	{
		const auto Next = FollowUp(Opener, false);
		if (TestTrue(TEXT("Has a follow-up"), Next.IsSet()))
		{
			TestEqual(TEXT("Complement the opener"), Next.GetValue(),
				Opener == Action::HeavyAttack ? Action::LightAttack : Action::HeavyAttack);
			TestFalse(TEXT("No third strike even after cooldown"), FollowUp(Next.GetValue(), true).IsSet());
		}
	}
	TestTrue(TEXT("Leave extra time before the fast light swing"), LinkDelay(Action::HeavyAttack) > ComboPause);
	TestFalse(TEXT("Do not override a defensive choice"), FollowUp(Action::Defend, false).IsSet());
	TestFalse(TEXT("Do not override movement"), FollowUp(Action::Pursue, false).IsSet());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossComboTelemetryTest,
	"Aesir.Boss.Telemetry.Combo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossComboTelemetryTest::RunTest(const FString& Parameters)
{
	auto* Telemetry = NewObject<UAesirBossTelemetryComponent>();
	Telemetry->StartEpisode(EAesirBossPolicySource::ReinforcementLearning, TEXT("Combo"));
	FAesirBossDecisionRecord Opener;
	Opener.Outcome.Action = EAesirBossAction::HeavyAttack;
	Opener.Outcome.WorldTimeSeconds = 2.f;
	Opener.Outcome.Result = EAesirBossActionResult::Accepted;
	Telemetry->RecordDecision(Opener);
	auto Rejected = Opener;
	Rejected.Outcome.Result = EAesirBossActionResult::Busy;
	Rejected.Outcome.WorldTimeSeconds = 3.f;
	Telemetry->RecordDecision(Rejected);
	FAesirBossComboSample Sample;
	Sample.Result = TEXT("Started");
	Sample.Variant = TEXT("AS_Boss_Reversal");
	Sample.Candidate = EAesirBossAction::LightAttack;
	Sample.WorldTimeSeconds = 4.5f;
	Telemetry->RecordPhaseCombo(Opener.Outcome.Action, 2.f, Sample);
	Sample.Result = TEXT("Cooldown");
	Telemetry->RecordPhaseCombo(Opener.Outcome.Action, 2.f, Sample);
	auto Records = Telemetry->GetDecisionRecords();
	if (!TestEqual(TEXT("Follow-up is not a policy step"), Records.Num(), 2))
		return false;
	TestFalse(TEXT("Rejection does not steal sample"), Records[1].PhaseCombo.IsSet());
	if (TestTrue(TEXT("Opener retains sample"), Records[0].PhaseCombo.IsSet()))
	{
		TestEqual(TEXT("First outcome retained"), Records[0].PhaseCombo.GetValue().Result, FString(TEXT("Started")));
		TestEqual(TEXT("Follow-up variant preserved"), Records[0].PhaseCombo.GetValue().Variant, Sample.Variant);
		TestEqual(TEXT("Policy action preserved"), Records[0].Outcome.Action, EAesirBossAction::HeavyAttack);
	}
	Telemetry->StartEpisode(EAesirBossPolicySource::Fallback, TEXT("Fallback"));
	Telemetry->RecordPhaseCombo(Opener.Outcome.Action, 2.f, Sample);
	TestTrue(TEXT("No sample carried over to fallback"), Telemetry->GetDecisionRecords().IsEmpty());
	return true;
}

#endif
