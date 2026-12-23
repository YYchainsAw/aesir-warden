#if WITH_DEV_AUTOMATION_TESTS

#include "Framework/AesirVictoryShot.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirVictoryShotTest, "Aesir.Match.Victory.SwordLift",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirVictoryShotTest::RunTest(const FString&)
{
	using namespace AesirVictory;
	const FVector Focus(16900., 13200., 9380.);
	TestTrue(TEXT("Allows a supporting archer at range"), InArena(Focus, Focus + FVector(1280., 220., 4.)));
	TestFalse(TEXT("Never cut back to camp"), InArena(Focus, FVector::ZeroVector));
	TestFalse(TEXT("Never cut through to a lower floor"), InArena(Focus, Focus - FVector(0., 0., 440.)));
	TestEqual(TEXT("Slow draw"), PlayRate(0.f), .5f);
	TestEqual(TEXT("Normal speed through contact"), PlayRate(7.f / 60.f), 1.f);
	TestEqual(TEXT("Hold the lift"), PlayRate(35.f / 60.f), .5f);
	TestEqual(TEXT("Normal speed on release"), PlayRate(44.f / 60.f), 1.f);
	TestEqual(TEXT("Final tenth speed"), PlayRate(FadeAt), .1f);
	TestTrue(TEXT("The fade covers the last pose before blend-out"),
		FadeAt > SlowAt && FadeAt * 2.4f + (FadeDuration + .08f) * PlayRate(FadeAt) < 2.4f - .04f);
	return true;
}

#endif
