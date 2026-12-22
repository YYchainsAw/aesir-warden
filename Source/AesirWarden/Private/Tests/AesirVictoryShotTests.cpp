#if WITH_DEV_AUTOMATION_TESTS

#include "Framework/AesirVictoryShot.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirVictoryShotTest, "Aesir.Match.Victory.Portrait",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirVictoryShotTest::RunTest(const FString&)
{
	using namespace AesirVictory;
	const FVector Focus(16900., 13200., 9380.);
	TestTrue(TEXT("Allows a supporting archer at range"), InArena(Focus, Focus + FVector(1280., 220., 4.)));
	TestFalse(TEXT("Never cut back to camp"), InArena(Focus, FVector::ZeroVector));
	TestFalse(TEXT("Never cut through to a lower floor"), InArena(Focus, Focus - FVector(0., 0., 440.)));
	for (const double Angle : {-32., 32., -58., 58.})
	{
		const FVector Camera = Eye(Focus, FVector::ForwardVector, Angle);
		const FRotator Rotation = Aim(Focus, Camera, Angle);
		const FVector Local = Rotation.UnrotateVector(Focus - Camera);
		const double Margin = FMath::Abs(Local.Y) / (Local.X * FMath::Tan(FMath::DegreesToRadians(.5f * FOV)));
		TestTrue(TEXT("Keep Alice to the side of the centered action panel"), Margin > .43 && Margin < .73);
		const FVector Facing = Rotation.UnrotateVector(FVector::ForwardVector);
		TestTrue(TEXT("Alice faces inward toward the dialogue"), Facing.Y * Local.Y < 0.);
		const FVector Crown = Rotation.UnrotateVector(Focus + FVector(0, 0, 48) - Camera);
		TestTrue(TEXT("Keep head in frame at 16:9"), Crown.Z < Crown.X * FMath::Tan(FMath::DegreesToRadians(.5f * FOV)) * 9. / 16.);
	}
	return true;
}

#endif
