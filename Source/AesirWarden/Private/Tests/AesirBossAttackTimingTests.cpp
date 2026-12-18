#if WITH_DEV_AUTOMATION_TESTS

#include "Abilities/Boss/AesirBossAttackTiming.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Misc/PackageName.h"
#include "AI/Boss/AesirBossTelemetryComponent.h"
#include "Misc/AutomationTest.h"
#include "Combat/AesirPoiseComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossAttackTimingTest,
	"Aesir.Boss.AttackTiming.Playback", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossAttackTimingTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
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

		const FString Asset = bLight ? TEXT("AS_Boss_Reversal") : TEXT("AS_Boss_Cleave");
		const FString Package = Root + TEXT("Attack/") + Asset;
		const bool bInstalled = FPackageName::DoesPackageExist(Package);
		const FString Fallback = bLight ? TEXT("A_GreatSwordCombatAnimationV1_AttackCombo1_IP")
			: TEXT("A_GreatSwordCombatAnimationV1_AttackCombo8_IP");
		const FString ClipName = bInstalled ? Asset : Fallback;
		const FString SequencePath = Root + TEXT("Attack/") + ClipName + TEXT(".") + ClipName;
		auto* Sequence = LoadObject<UAnimSequence>(nullptr, *SequencePath);
		if (!TestNotNull(TEXT("Great sword clip"), Sequence)) continue;
		const float Start = bLight ? ReversalWindowStart : CleaveWindowStart;
		const float End = bLight ? ReversalWindowEnd : CleaveWindowEnd;
		TestNull(TEXT("Clips must retain recovery frames"), BladeMontage(*Opener, Sequence, Start, Sequence->GetPlayLength()));
		const auto* Montage = BladeMontage(*Opener, Sequence, Start, End);
		if (!TestNotNull(TEXT("Dynamic attack montage"), Montage)) continue;
		TestEqual(TEXT("One swing only"), Montage->Notifies.Num(), 1);
		TestTrue(TEXT("Aligned attack start"), FMath::IsNearlyEqual(FirstWindowPosition(*Montage), Start));
		TestTrue(TEXT("Aligned attack end"), FMath::IsNearlyEqual(LastWindowEnd(*Montage), End));
		AddInfo(FString::Printf(TEXT("%s window %.3f to %.3f of %.3f"), *ClipName, Start, End, Montage->GetPlayLength()));
	}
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
	TestFalse(TEXT("Phase one unchanged"), CanLink(false, 3., 0., 190.f, 1.f));
	TestFalse(TEXT("Player escaped"), CanLink(true, 3., 0., 340.f, 1.f));
	TestFalse(TEXT("Side roll escapes"), CanLink(true, 3., 0., 190.f, 0.f));
	TestFalse(TEXT("Chain cooling down"), CanLink(true, 9.99, 10., 190.f, 1.f));
	TestTrue(TEXT("Ready in front"), CanLink(true, 10., 10., 190.f, 1.f));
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
		Poise->ApplyPoiseDamage(0.f);
		TestTrue(TEXT("Zero cannot consume bonus"), Poise->IsCounterWindowOpen());
		Poise->ApplyPoiseDamage(10.f);
		TestEqual(TEXT("First strike doubles poise damage"), Poise->GetCurrentPoise(), Max - 20.f);
		Poise->ApplyPoiseDamage(10.f);
		TestEqual(TEXT("Second strike is normal"), Poise->GetCurrentPoise(), Max - 30.f);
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
