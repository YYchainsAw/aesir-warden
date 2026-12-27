// Copyright (c) 2026 YYchainsAw. All rights reserved.
#include "Services/Companion/AliceVoiceSubsystem.h"

#include "Async/Async.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Components/AudioComponent.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Settings/AesirGameUserSettings.h"
#include "Sound/SoundWaveProcedural.h"
#include "UI/AesirCompanionChatWidget.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#include "AliceSpeechWindows.inl"
THIRD_PARTY_INCLUDES_END
#include "Windows/HideWindowsPlatformTypes.h"
#endif

struct FAliceCapture
{
#if PLATFORM_WINDOWS
	AliceWindows::FMicrophone Device;
#endif
};

namespace AliceVoice
{
static bool InputEnabled()
{
	const auto* Settings = UAesirGameUserSettings::Get();
	return !Settings || Settings->IsVoiceInputEnabled();
}

static float Gain()
{
	const auto* Settings = UAesirGameUserSettings::Get();
	return !Settings ? 1.f : Settings->IsAliceSpeechEnabled() ? Settings->GetAliceVolume() : 0.f;
}

#if PLATFORM_WINDOWS
static std::vector<std::wstring> Commands()
{
	std::vector<std::wstring> Words;
	for (const auto* Phrase : {L"攻击他", L"攻击", L"集火", L"掩护我", L"保护我", L"跟我来", L"跟上我",
		L"准备爆发", L"取消爆发", L"不要攻击他", L"不要攻击", L"别攻击", L"不要跟我来", L"别跟我来", L"不要掩护我"})
	{
		Words.emplace_back(Phrase);
		Words.emplace_back(std::wstring(L"艾莉") + Phrase);
	}
	return Words;
}
#endif
}

void UAliceVoiceSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	bActive = true;
	if (FSlateApplication::IsInitialized())
		FSlateApplication::Get().OnApplicationActivationStateChanged().AddUObject(this, &ThisClass::OnFocus);
}

void UAliceVoiceSubsystem::Deinitialize()
{
	bActive = false;
	Cancel();
	if (FSlateApplication::IsInitialized())
		FSlateApplication::Get().OnApplicationActivationStateChanged().RemoveAll(this);
	Super::Deinitialize();
}

TStatId UAliceVoiceSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UAliceVoiceSubsystem, STATGROUP_Tickables);
}

void UAliceVoiceSubsystem::OnFocus(bool bFocused)
{
	if (!bFocused) Cancel();
}

bool UAliceVoiceSubsystem::IsCurrent() const
{
	UWorld* World = GetWorld();
	if (!bActive || !World || World->bIsTearingDown || UGameplayStatics::IsGamePaused(World)) return false;
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
	if (!PC || !PC->IsLocalController() || !PC->GetPawn()) return false;
	if (!bBattleMode) return PC->IsCompanionChatOpen() && Panel.IsValid() && Panel->IsVisible();
	auto* Battle = World->GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>();
	return !PC->IsCompanionChatOpen() && Battle && Battle->CanShowPoiseBurst();
}

void UAliceVoiceSubsystem::Tick(float Delta)
{
	if (!Capture && !bBusy && !Playing.IsValid()) return;
	if (!IsCurrent() || ((Capture || bBusy) && !AliceVoice::InputEnabled())) { Cancel(); return; }
	if (Capture && FPlatformTime::Seconds() - Started >= 12.)
	{
		Cancel();
		Notice(TEXT("录音已超时，请重试"));
	}
	if (Playing.IsValid() && (GetWorld()->GetTimeSeconds() >= StopAt || AliceVoice::Gain() <= 0.f)) StopPlayback();
}

void UAliceVoiceSubsystem::Notice(const FString& Text)
{
	Message = Text;
	Until = FPlatformTime::Seconds() + 3.;
	if (bBattleMode)
		if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
			Feedback->OnAliceSpeech.Broadcast(FText::FromString(Text), Capture ? 12.f : 2.6f);
}

FString UAliceVoiceSubsystem::DialogueStatus() const
{
	if (bBattleMode) return {};
	if (Capture) return TEXT("正在听  ·  松开 V 发送");
	if (bBusy) return TEXT("正在识别…");
	return FPlatformTime::Seconds() < Until ? Message : FString();
}

void UAliceVoiceSubsystem::Begin(UAesirCompanionChatWidget* Dialogue)
{
	if (!bActive || Capture || bBusy) return;
	if (FSlateApplication::IsInitialized() && !FSlateApplication::Get().IsActive()) return;
	bBattleMode = !Dialogue;
	Panel = Dialogue;
	if (!IsCurrent()) return;
	if (!AliceVoice::InputEnabled()) { Notice(TEXT("按键说话已关闭")); return; }
	auto* Chat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionChatSubsystem>();
	if (!Chat || Chat->GetSelectedCompanionId() != TEXT("companion.alice")) return;
	if (!bBattleMode && Chat->HasPendingMessage()) { Notice(TEXT("请等上一条回复")); return; }
	StopPlayback();
#if PLATFORM_WINDOWS
	auto NewCapture = MakeShared<FAliceCapture>();
	if (!NewCapture->Device.Open()) { Notice(TEXT("请检查麦克风和权限")); return; }
	++Turn;
	Started = FPlatformTime::Seconds();
	Capture = MoveTemp(NewCapture);
	Notice(bBattleMode ? TEXT("正在听  ·  松开 B 指挥") : TEXT("正在听"));
#else
	Notice(TEXT("请使用文字对话"));
#endif
}

void UAliceVoiceSubsystem::Release()
{
	if (!Capture) return;
	if (!IsCurrent() || !AliceVoice::InputEnabled()) { Cancel(); return; }
#if PLATFORM_WINDOWS
	Capture->Device.Close();
	auto Audio = MoveTemp(Capture->Device.Samples);
	Capture.Reset();
	if (Audio.size() < AliceWindows::Rate / 5) { Notice(TEXT("请按住说话")); return; }
	bBusy = true;
	Notice(TEXT("正在识别…"));
	TWeakObjectPtr<UAliceVoiceSubsystem> Weak(this);
	Async(EAsyncExecution::ThreadPool, [Weak, Audio = MoveTemp(Audio), Id = Turn, Battle = bBattleMode]() mutable
	{
		const auto Result = AliceWindows::Recognize(MoveTemp(Audio), Battle ? AliceVoice::Commands() : std::vector<std::wstring>{});
		FString Error;
		if (Result.Result == AliceWindows::EResult::Missing) Error = TEXT("请安装中文语音识别");
		else if (Result.Result == AliceWindows::EResult::Failed) Error = TEXT("语音识别不可用");
		else if (Result.Result != AliceWindows::EResult::Success) Error = TEXT("没听清，请再说一次");
		FString Text(Result.Text.c_str());
		AsyncTask(ENamedThreads::GameThread, [Weak, Id, Text, Error]()
		{
			if (auto* Self = Weak.Get(); Self && Self->Turn == Id) Self->Transcribed(Text, Error);
		});
	});
#endif
}

void UAliceVoiceSubsystem::Transcribed(const FString& Text, const FString& Error)
{
	bBusy = false;
	Until = 0.;
	if (!IsCurrent() || !AliceVoice::InputEnabled()) return;
	if (!Error.IsEmpty()) { Notice(Error); return; }
	if (bBattleMode)
	{
		auto* Combat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>();
		const FString Reply = Combat->IssueVoiceOrder(Text);
		Notice(Reply);
		Speak(Reply, true);
		return;
	}
	Panel->SubmitVoice(Text);
}

void UAliceVoiceSubsystem::StopPlayback()
{
	++Playback;
	if (auto* Output = Playing.Get()) Output->Stop();
	Playing.Reset();
}

void UAliceVoiceSubsystem::Cancel()
{
	++Turn;
	StopPlayback();
	if (bBattleMode && (Capture || bBusy) && bActive) Notice(TEXT("指挥已取消"));
	Capture.Reset();
	bBusy = false;
	Until = 0.;
	Panel.Reset();
}

void UAliceVoiceSubsystem::SpeakDialogue(UAesirCompanionChatWidget* Dialogue, const FString& Line)
{
	Panel = Dialogue;
	Speak(Line, false);
}

void UAliceVoiceSubsystem::Speak(const FString& Line, bool bBattle)
{
#if PLATFORM_WINDOWS
	if (!bActive || bBusy || Capture || Line.IsEmpty() || AliceVoice::Gain() <= 0.f) return;
	bBattleMode = bBattle;
	if (!IsCurrent()) return;
	StopPlayback();
	TWeakObjectPtr<UAliceVoiceSubsystem> Weak(this);
	Async(EAsyncExecution::ThreadPool, [Weak, Id = Playback, Text = Line.Left(500)]()
	{
		auto PCM = AliceWindows::Synthesize(*Text);
		TArray<int16> Samples;
		if (!PCM.empty()) Samples.Append(PCM.data(), static_cast<int32>(PCM.size()));
		AsyncTask(ENamedThreads::GameThread, [Weak, Id, Samples = MoveTemp(Samples)]() mutable
		{
			if (auto* Self = Weak.Get(); Self && Self->Playback == Id && Self->IsCurrent())
				Self->Play(MoveTemp(Samples));
		});
	});
#endif
}

void UAliceVoiceSubsystem::Play(TArray<int16>&& PCM)
{
	if (PCM.IsEmpty()) { Notice(TEXT("中文朗读不可用")); return; }
	if (AliceVoice::Gain() <= 0.f) return;
	auto* Wave = NewObject<USoundWaveProcedural>(this);
	Wave->SetSampleRate(16000);
	Wave->NumChannels = 1;
	Wave->Duration = PCM.Num() / 16000.f;
	Wave->bLooping = false;
	Wave->QueueAudio(reinterpret_cast<const uint8*>(PCM.GetData()), PCM.Num() * sizeof(int16));
	Playing = UGameplayStatics::SpawnSound2D(this, Wave, AliceVoice::Gain());
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
	if (FParse::Param(FCommandLine::Get(), TEXT("AliceVoiceSmoke")))
		UE_LOG(LogTemp, Display, TEXT("ALICE_VOICE_OUTPUT pcm=%d playing=%d"), PCM.Num(), Playing.IsValid() && Playing->IsPlaying());
#endif
	StopAt = GetWorld()->GetTimeSeconds() + Wave->Duration + .2f;
}

#if PLATFORM_WINDOWS && WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "HAL/IConsoleManager.h"
#include "InputKeyEventArgs.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Engine/GameInstance.h"

// Explicit opt-in on the bridge test checkpoint. Exercise a real chat request without opening the microphone.
static FAutoConsoleCommandWithWorld AliceVoiceSmokeCommand(
	TEXT("Aesir.Companion.VoiceSmoke"), TEXT("Run a synthetic Chinese voice turn in an isolated game session."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (!World || !World->IsGameWorld() || !FApp::IsUnattended() ||
			!FParse::Param(FCommandLine::Get(), TEXT("AliceVoiceSmoke")) ||
			FPlatformMisc::GetEnvironmentVariable(TEXT("AESIR_NPC_SAVE_ID")).IsEmpty()) return;
		const TWeakObjectPtr<UWorld> WeakWorld(World);
		const double Start = FPlatformTime::Seconds();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
			[WeakWorld, Start, Sent = false, LastKey = -2., FinishedAt = -1.](float) mutable
			{
				const double Now = FPlatformTime::Seconds();
				UWorld* Game = WeakWorld.Get();
				if (!Game || Now - Start > 55.)
				{
					UE_LOG(LogTemp, Error, TEXT("ALICE_VOICE_TIMEOUT sent=%d"), Sent);
					FPlatformMisc::RequestExitWithStatus(false, 1);
					return false;
				}
				auto* PC = Cast<AAesirCombatPrototypePlayerController>(Game->GetFirstPlayerController());
				auto* Chat = Game->GetGameInstance()->GetSubsystem<UCompanionChatSubsystem>();
				if (!PC || !Chat || !PC->GetPawn()) return true;
				if (Sent)
				{
					if (Chat->HasPendingMessage()) return true;
					if (FinishedAt < 0.) FinishedAt = Now;
					if (Now - FinishedAt < 5.) return true;
					PC->CloseCompanionChat();
					FPlatformMisc::RequestExitWithStatus(false, 0);
					return false;
				}
				if (!PC->IsCompanionChatOpen())
				{
					if (Now - LastKey < 1.) return true;
					LastKey = Now;
					PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::E, IE_Pressed, 0));
					PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::E, IE_Released, 0));
					return true;
				}
				TArray<UUserWidget*> Panels;
				UWidgetBlueprintLibrary::GetAllWidgetsOfClass(Game, Panels, UAesirCompanionChatWidget::StaticClass(), true);
				if (Panels.Num() != 1 || Chat->HasPendingMessage()) return true;
				auto* Widget = CastChecked<UAesirCompanionChatWidget>(Panels[0]);
				const auto Result = AliceWindows::Recognize(AliceWindows::Synthesize(L"艾莉，你今天怎么样"), {});
				if (Result.Result != AliceWindows::EResult::Success)
				{
					UE_LOG(LogTemp, Error, TEXT("ALICE_VOICE_RECOGNITION_FAILED"));
					FPlatformMisc::RequestExitWithStatus(false, 1);
					return false;
				}
				Sent = true;
				Widget->SubmitVoice(FString(Result.Text.c_str()));
				UE_LOG(LogTemp, Display, TEXT("ALICE_VOICE_SUBMITTED pending=%d"), Chat->HasPendingMessage());
				return true;
			}), .2f);
	}));

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAliceSpeechRoundTrip, "Aesir.Companion.Voice.MandarinRoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAliceSpeechRoundTrip::RunTest(const FString&)
{
	using namespace AliceWindows;
	const auto Grammar = AliceVoice::Commands();
	TestTrue(TEXT("Empty capture is ignored"), Recognize({}, {}).Result == EResult::Unclear);
	TestTrue(TEXT("Silence cannot trigger a command"), Recognize(FAudio(Rate), Grammar).Result == EResult::Unclear);
	const auto Sample = Synthesize(L"艾莉，你今天怎么样");
	if (Sample.empty()) { AddWarning(TEXT("Chinese SAPI voice missing. Skipping speech round trip.")); return true; }
	TestTrue(TEXT("Chinese voice produces PCM"), Sample.size() > Rate / 2);
	const auto Dictation = Recognize(Sample, {});
	if (Dictation.Result == EResult::Missing) { AddWarning(TEXT("Chinese SAPI recognizer missing.")); return true; }
	TestTrue(TEXT("Free speech produces a transcript"), Dictation.Result == EResult::Success && !Dictation.Text.empty());
	TestTrue(TEXT("Casual speech cannot fire an order"), Recognize(Sample, Grammar).Result != EResult::Success);
	for (const auto* Phrase : {L"攻击他", L"掩护我", L"跟我来", L"准备爆发", L"取消爆发"})
	{
		const auto Order = Recognize(Synthesize(Phrase), Grammar);
		TestTrue(Phrase, Order.Result == EResult::Success && Order.Text == Phrase);
	}
	const auto Negative = Recognize(Synthesize(L"不要攻击他"), Grammar);
	TestFalse(TEXT("Negative order must not become an attack"), Negative.Result == EResult::Success && Negative.Text == L"攻击他");
	return true;
}
#endif
