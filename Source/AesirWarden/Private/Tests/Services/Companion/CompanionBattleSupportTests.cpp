// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimMontage.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "Services/Companion/CompanionCombatSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCompanionLinkCueTest,
	"Aesir.Companion.Combat.TeamworkLinkCues",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCompanionLinkCueTest::RunTest(const FString&)
{
	auto* Support = NewObject<UCompanionCombatSubsystem>(NewObject<UGameInstance>());
	TestEqual(TEXT("No cue without a shot id"), Support->PrimeTeamMark(TEXT(""), 1.), 0.f);
	const float ShortCue = Support->PrimeTeamMark(TEXT("cover"), 1.);
	TestEqual(TEXT("First arrow briefly shows the rune"), ShortCue, 0.9f);
	TestTrue(TEXT("The final visible instant can link"), Support->CanLinkRecentArrow(1. + ShortCue));
	TestFalse(TEXT("Hidden cue has expired"), Support->CanLinkRecentArrow(1. + ShortCue + .01));
	TestTrue(TEXT("Cover fire alone does not spend the cooldown"), Support->NextTeamStrikeAt <= 1.);
	Support->ClearTeamMark();
	TestFalse(TEXT("Clearing the rune cancels its short link"), Support->CanLinkRecentArrow(1.5));

	Support->TeamStrikeUntil = 5.;
	const float LongCue = Support->PrimeTeamMark(TEXT("in-flight"), 3.);
	TestEqual(TEXT("A sword opener upgrades an arriving arrow"), LongCue, 6.25f);
	TestEqual(TEXT("Full visual duration matches the gameplay deadline"), Support->MarkUntil, 3. + LongCue);
	TestFalse(TEXT("No second short link exists under the rune"), Support->CanLinkRecentArrow(3.5));
	TestEqual(TEXT("A volley cannot refresh the active rune"), Support->PrimeTeamMark(TEXT("extra"), 5.), 0.f);
	TestEqual(TEXT("Existing expiry did not move"), Support->MarkUntil, 3. + LongCue);
	Support->ClearTeamMark();
	TestEqual(TEXT("Consuming the rune does not refund its cooldown"), Support->PrimeTeamMark(TEXT("extra"), 9.99), 0.f);

	Support->TeamDirectiveId = TEXT("answer");
	TestEqual(TEXT("A committed answering shot still marks on release"),
		Support->PrimeTeamMark(TEXT("answer"), 10.), LongCue);
	TestTrue(TEXT("Shot id consumed once"), Support->TeamDirectiveId.IsEmpty());
	auto* Shot = NewObject<UAnimMontage>();
	Support->RescueInstance = 122;
	Support->RescueShot = Shot;
	Support->OnRescueBlendOut(Shot, true, 121);
	TestEqual(TEXT("An older draw cannot cancel the new one"), Support->RescueInstance, 122);
	Support->OnRescueBlendOut(Shot, true, 122);
	TestTrue(TEXT("An interrupted draw releases the archer without spending rescue"),
		Support->RescueInstance == INDEX_NONE && !Support->RescueShot.IsValid() && !Support->bRescueSpent);
	Support->RescueInstance = 123;
	Support->EndLocalBossEncounter();
	TestTrue(TEXT("No cue or pending release survives encounter teardown"),
		Support->MarkUntil < 0. && Support->RecentArrowUntil < 0. && Support->RescueInstance == INDEX_NONE);
	return true;
}

#endif
